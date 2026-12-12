// SPDX-License-Identifier: GPL-2.0-only
/*
 * tcp_mux: two of our stacks connected back to back through a SOCK_SEQPACKET socketpair
 * (one Ethernet "cable"), so ARP, handshakes, data and resets all run for real, in-process.
 */

#include "tcp_mux.h"
#include "test.h"
#include "util.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define IP_A 0xa9fef409u /* 169.254.244.9 */
#define IP_B 0xa9fef401u /* 169.254.244.1 */

static void pair( tcp_mux* a, tcp_mux* b, uint16_t rto_ms )
{
    int sv[2];
    if ( socketpair( AF_UNIX, SOCK_SEQPACKET, 0, sv ) < 0 ) {
        perror( "socketpair" );
        exit( 1 );
    }
    /* non-blocking, like a TAP device: a full queue drops frames instead of blocking the writer
     * (both stacks run in this one thread, so a blocking write would deadlock) */
    fcntl( sv[0], F_SETFL, O_NONBLOCK );
    fcntl( sv[1], F_SETFL, O_NONBLOCK );
    mux_init_fd( a, sv[0], IP_A, 24, IP_B );
    mux_init_fd( b, sv[1], IP_B, 24, IP_A );
    a->cfg.rt_timeout = b->cfg.rt_timeout = rto_ms; /* short, so lingering ends quickly */
}

/* run both stacks until cond() or the deadline */
#define RUN_UNTIL( a, b, cond, ms )                                                                                \
    do {                                                                                                           \
        const uint64_t deadline_ = timestamp_ms() + ( ms );                                                        \
        while ( !( cond ) && timestamp_ms() < deadline_ ) {                                                        \
            mux_step( ( a ), 1 );                                                                                  \
            mux_step( ( b ), 1 );                                                                                  \
        }                                                                                                          \
    } while ( 0 )

static size_t read_str( mux_conn* c, char* buf, size_t cap )
{
    const size_t n = mux_read( c, buf, cap - 1 );
    buf[n] = '\0';
    return n;
}

TEST( three_concurrent_connections )
{
    tcp_mux a, b;
    pair( &a, &b, 100 );
    CHECK( mux_listen( &b, 3128 ) );
    CHECK( !mux_listen( &b, 3128 ) ); /* already listening */

    mux_conn* cli[3];
    for ( int i = 0; i < 3; ++i ) {
        cli[i] = mux_connect( &a, IP_B, 3128 );
    }
    CHECK( cli[0]->cfg.src_port != cli[1]->cfg.src_port && cli[1]->cfg.src_port != cli[2]->cfg.src_port );
    RUN_UNTIL( &a, &b, mux_connected( cli[0] ) && mux_connected( cli[1] ) && mux_connected( cli[2] ), 3000 );
    CHECK( mux_connected( cli[0] ) && mux_connected( cli[1] ) && mux_connected( cli[2] ) );

    mux_conn* srv[3] = { mux_accept( &b ), mux_accept( &b ), mux_accept( &b ) };
    CHECK( srv[0] && srv[1] && srv[2] && !mux_accept( &b ) );
    if ( !srv[0] || !srv[1] || !srv[2] ) {
        return;
    }

    /* each client says its own number; the server must see each on the matching connection */
    for ( int i = 0; i < 3; ++i ) {
        char msg[16];
        snprintf( msg, sizeof msg, "client %d", i );
        CHECK_EQ( mux_write( cli[i], msg, strlen( msg ) ), strlen( msg ) );
    }
    RUN_UNTIL( &a, &b, mux_readable( srv[0] ) && mux_readable( srv[1] ) && mux_readable( srv[2] ), 3000 );
    for ( int i = 0; i < 3; ++i ) {
        char buf[64], expect[16];
        read_str( srv[i], buf, sizeof buf );
        /* match the server side to its client by port */
        int k = 0;
        while ( k < 3 && cli[k]->cfg.src_port != srv[i]->cfg.dst_port ) {
            ++k;
        }
        snprintf( expect, sizeof expect, "client %d", k );
        CHECK_BYTES( buf, strlen( buf ), expect );
        mux_write( srv[i], "ok", 2 ); /* reply, then close both ways */
        mux_shutdown_write( srv[i] );
        mux_shutdown_write( cli[k] );
    }
    RUN_UNTIL( &a, &b, mux_eof( cli[0] ) && mux_eof( cli[1] ) && mux_eof( cli[2] ), 3000 );
    for ( int i = 0; i < 3; ++i ) {
        char buf[16];
        read_str( cli[i], buf, sizeof buf );
        CHECK_BYTES( buf, strlen( buf ), "ok" );
        CHECK( mux_eof( cli[i] ) && !mux_failed( cli[i] ) );
        mux_release( cli[i] );
        mux_release( srv[i] );
    }
    /* once FINs are acknowledged (and the lingering side has waited), everything is freed */
    RUN_UNTIL( &a, &b, a.n_conns == 0 && b.n_conns == 0, 5000 );
    CHECK_EQ( a.n_conns, 0 );
    CHECK_EQ( b.n_conns, 0 );
    mux_close( &a );
    mux_close( &b );
}

TEST( reset_for_closed_port )
{
    tcp_mux a, b;
    pair( &a, &b, 100 );
    mux_conn* c = mux_connect( &a, IP_B, 9 ); /* nobody listens on 9 */
    RUN_UNTIL( &a, &b, mux_failed( c ), 3000 );
    CHECK( mux_failed( c ) && !mux_connected( c ) );
    CHECK_EQ( b.resets_sent, 1 );
    CHECK_EQ( b.n_conns, 0 );
    mux_release( c );
    RUN_UNTIL( &a, &b, a.n_conns == 0, 1000 );
    CHECK_EQ( a.n_conns, 0 );
    mux_close( &a );
    mux_close( &b );
}

TEST( gives_up_after_retransmissions )
{
    tcp_mux a, b;
    pair( &a, &b, 10 ); /* 10 ms RTO, doubling: 9 timeouts take about 5 s */
    CHECK( mux_listen( &b, 80 ) );
    mux_conn* c = mux_connect( &a, IP_B, 80 );
    const uint64_t deadline = timestamp_ms() + 10000;
    while ( !mux_failed( c ) && timestamp_ms() < deadline ) {
        mux_step( &a, 5 ); /* b is never run: it never answers */
    }
    CHECK( mux_failed( c ) );
    CHECK( tcp_sender_consecutive_retransmissions( &c->peer.sender ) > TCP_MAX_RETX_ATTEMPTS );
    mux_release( c );
    mux_close( &a );
    mux_close( &b );
}

TEST( pump_relays_data_and_fin )
{
    /* client (a) -> relay (b) -> server (a, another port), like a proxy, with 300 KB:
     * more than the windows hold, so the pump has to keep up with flow control */
    tcp_mux a, b;
    pair( &a, &b, 100 );
    CHECK( mux_listen( &b, 3128 ) );
    CHECK( mux_listen( &a, 8080 ) );
    mux_conn* client = mux_connect( &a, IP_B, 3128 );
    RUN_UNTIL( &a, &b, mux_connected( client ), 3000 );
    mux_conn* relay_in = mux_accept( &b );
    mux_conn* relay_out = mux_connect( &b, IP_A, 8080 );
    RUN_UNTIL( &a, &b, mux_connected( relay_out ), 3000 );
    mux_conn* server = mux_accept( &a );
    CHECK( relay_in && server );
    if ( !relay_in || !server ) {
        return;
    }

    enum
    {
        TOTAL = 300000
    };
    static uint8_t got[TOTAL];
    size_t sent = 0, received = 0;
    bool mismatch = false;
    const uint64_t deadline = timestamp_ms() + 20000;
    while ( !mux_eof( server ) && timestamp_ms() < deadline ) {
        uint8_t chunk[4096];
        while ( sent < TOTAL && mux_writable( client ) > 0 ) {
            const size_t n = MIN( sizeof chunk, TOTAL - sent );
            for ( size_t i = 0; i < n; ++i ) {
                chunk[i] = (uint8_t)( ( sent + i ) * 7 );
            }
            sent += mux_write( client, chunk, n );
        }
        if ( sent == TOTAL ) {
            mux_shutdown_write( client );
        }
        mux_pump( relay_in, relay_out ); /* the relay: no buffer of its own */
        mux_pump( relay_out, relay_in );
        received += mux_read( server, got + received, TOTAL - received );
        mux_step( &a, 1 );
        mux_step( &b, 1 );
    }
    for ( size_t i = 0; i < received; ++i ) {
        mismatch |= got[i] != (uint8_t)( i * 7 );
    }
    CHECK_EQ( received, TOTAL );
    CHECK( !mismatch );
    CHECK( mux_eof( server ) ); /* the client's FIN came through the relay */
    mux_close( &a );
    mux_close( &b );
}

TEST( abort_sends_rst )
{
    tcp_mux a, b;
    pair( &a, &b, 100 );
    mux_listen( &b, 80 );
    mux_conn* c = mux_connect( &a, IP_B, 80 );
    RUN_UNTIL( &a, &b, mux_connected( c ), 3000 );
    mux_conn* s = mux_accept( &b );
    CHECK( s != NULL );
    mux_abort( c );
    CHECK( mux_failed( c ) );
    RUN_UNTIL( &a, &b, s && mux_failed( s ), 2000 );
    CHECK( s && mux_failed( s ) ); /* the peer saw our RST */
    mux_close( &a );
    mux_close( &b );
}

/* One stack talking to itself over 127.0.0.1: the whole TCP handshake, data and close run
 * through the loopback queue, and nothing reaches the fd. */
TEST( connection_over_loopback )
{
    tcp_mux a, b; /* b is only the other end of the cable: it must see nothing */
    pair( &a, &b, 100 );
    CHECK( mux_listen( &a, 8080 ) );
    mux_conn* cli = mux_connect( &a, IP_LOOPBACK, 8080 );
    CHECK_EQ( cli->cfg.src_ip, IP_LOOPBACK );
    mux_conn* srv = NULL;
    RUN_UNTIL(
      &a, &b, mux_connected( cli ) && ( srv || ( srv = mux_accept( &a ) ) ) && mux_connected( srv ), 2000 );
    CHECK( srv && mux_connected( cli ) && mux_connected( srv ) );
    CHECK_EQ( srv->cfg.dst_ip, IP_LOOPBACK );

    CHECK_EQ( mux_write( cli, "ping", 4 ), 4 );
    mux_shutdown_write( cli );
    RUN_UNTIL( &a, &b, mux_eof( srv ) || mux_readable( srv ) == 4, 2000 );
    char buf[16];
    CHECK_EQ( read_str( srv, buf, sizeof buf ), 4 );
    CHECK( !strcmp( buf, "ping" ) );
    CHECK_EQ( mux_write( srv, "pong", 4 ), 4 );
    mux_shutdown_write( srv );
    RUN_UNTIL( &a, &b, mux_eof( cli ) || mux_readable( cli ) == 4, 2000 );
    CHECK_EQ( read_str( cli, buf, sizeof buf ), 4 );
    CHECK( !strcmp( buf, "pong" ) );

    mux_release( cli );
    mux_release( srv );
    RUN_UNTIL( &a, &b, a.n_conns == 0, 3000 );
    CHECK_EQ( a.n_conns, 0 );
    CHECK_EQ( a.host.frames_out, 0 ); /* no ARP, no IP on the "wire" */
    CHECK_EQ( b.host.frames_in, 0 );
    mux_close( &a );
    mux_close( &b );
}

/* Connecting to a closed port on 127.0.0.1 is refused at once (RST), as on Linux. */
TEST( loopback_closed_port_refused )
{
    tcp_mux a, b;
    pair( &a, &b, 100 );
    mux_conn* c = mux_connect( &a, IP_LOOPBACK, 9 );
    RUN_UNTIL( &a, &b, mux_failed( c ), 2000 );
    CHECK( mux_failed( c ) && !mux_connected( c ) );
    CHECK_EQ( a.resets_sent, 1 );
    mux_release( c );
    RUN_UNTIL( &a, &b, a.n_conns == 0, 1000 );
    CHECK_EQ( a.host.frames_out, 0 );
    mux_close( &a );
    mux_close( &b );
}

int main( void )
{
    RUN( three_concurrent_connections );
    RUN( reset_for_closed_port );
    RUN( gives_up_after_retransmissions );
    RUN( pump_relays_data_and_fin );
    RUN( abort_sends_rst );
    RUN( connection_over_loopback );
    RUN( loopback_closed_port_refused );
    return test_summary( "test_tcp_mux" );
}
