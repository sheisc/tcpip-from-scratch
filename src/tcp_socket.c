// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_socket.h"
#include "util.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static const char* peer_string( const tcp_socket* s )
{
    static char buf[32];
    snprintf( buf, sizeof buf, "%s:%u", ip_to_string( s->adapter->cfg.dst_ip ), s->adapter->cfg.dst_port );
    return buf;
}

static bool coin( double p )
{
    return p > 0 && random_u32() < p * 4294967296.0;
}

/* transmit callback handed to the TCPPeer: write to the adapter (maybe dropping, for experiments) */
static void transmit( void* ctx, const tcp_message* msg )
{
    tcp_socket* s = ctx;
    if ( !coin( s->loss_up ) ) {
        s->adapter->write( s->adapter, msg );
    }
}

static tcp_transmit_fn tx( tcp_socket* s )
{
    return (tcp_transmit_fn){ transmit, s };
}

void tcp_socket_init( tcp_socket* s, tcp_adapter* adapter )
{
    *s = (tcp_socket){ .adapter = adapter };
    tcp_message_init( &s->rx );
}

void tcp_socket_free( tcp_socket* s )
{
    if ( s->started ) {
        if ( tcp_peer_active( &s->peer ) ) {
            fprintf( stderr, "Warning: unclean shutdown of TCP socket\n" );
        }
        tcp_peer_free( &s->peer );
    }
    tcp_message_free( &s->rx );
    s->adapter->destroy( s->adapter );
}

bool tcp_socket_step( tcp_socket* s, int extra_fd )
{
    struct pollfd fds[2] = { { .fd = s->adapter->fd, .events = POLLIN }, { .fd = extra_fd, .events = POLLIN } };
    const int nfds = extra_fd >= 0 ? 2 : 1;

    const bool looped = s->adapter->pending && s->adapter->pending( s->adapter ); /* don't block */
    if ( poll( fds, (nfds_t)nfds, looped ? 0 : TCP_TICK_MS ) < 0 ) {
        if ( errno == EINTR ) {
            return false;
        }
        die( "poll" );
    }

    /* 1. a packet arrived: hand it to the TCPPeer (which may reply) */
    if ( looped || ( fds[0].revents & POLLIN ) ) {
        if ( s->adapter->read( s->adapter, &s->rx ) && !coin( s->loss_down ) ) {
            tcp_peer_receive( &s->peer, &s->rx, tx( s ) );
        }
    }

    /* 2. let time pass (retransmission timer, ARP expiry) */
    const uint64_t now = timestamp_ms();
    if ( tcp_peer_active( &s->peer ) ) {
        tcp_peer_tick( &s->peer, now - s->last_tick, tx( s ) );
        if ( s->adapter->tick ) {
            s->adapter->tick( s->adapter, now - s->last_tick );
        }
    }
    s->last_tick = now;

    return nfds == 2 && ( fds[1].revents & ( POLLIN | POLLHUP | POLLERR ) );
}

static void start( tcp_socket* s, const tcp_config* cfg )
{
    if ( s->started ) {
        die( "TCP socket already started" );
    }
    tcp_peer_init( &s->peer, cfg );
    s->started = true;
    s->last_tick = timestamp_ms();
}

bool tcp_socket_connect( tcp_socket* s, const tcp_config* cfg )
{
    start( s, cfg );
    fprintf( stderr, "DEBUG: connecting to %s...\n", peer_string( s ) );

    tcp_peer_push( &s->peer, tx( s ) ); /* sends the SYN */
    while ( tcp_peer_active( &s->peer ) && tcp_sender_sequence_numbers_in_flight( &s->peer.sender ) == 1 ) {
        tcp_socket_step( s, -1 );
    }

    const bool ok = !bs_has_error( tcp_peer_inbound( &s->peer ) ) && tcp_peer_has_ackno( &s->peer );
    fprintf(
      stderr, "DEBUG: %s %s.\n", ok ? "successfully connected to" : "error connecting to", peer_string( s ) );
    return ok;
}

bool tcp_socket_listen_and_accept( tcp_socket* s, const tcp_config* cfg )
{
    start( s, cfg );
    s->adapter->cfg.listening = true;
    fprintf( stderr, "DEBUG: listening for incoming connection...\n" );

    /* wait until we have received a SYN and our own SYN has been acknowledged */
    while ( tcp_peer_active( &s->peer )
            && ( !tcp_peer_has_ackno( &s->peer ) || tcp_sender_sequence_numbers_in_flight( &s->peer.sender ) ) ) {
        tcp_socket_step( s, -1 );
    }

    const bool ok = !bs_has_error( tcp_peer_inbound( &s->peer ) );
    fprintf( stderr, "DEBUG: new connection from %s.\n", peer_string( s ) );
    return ok;
}

size_t tcp_socket_write( tcp_socket* s, const void* data, size_t len )
{
    const uint8_t* p = data;
    size_t done = 0;
    byte_stream* out = tcp_peer_outbound( &s->peer );

    while ( done < len && tcp_peer_active( &s->peer ) && !bs_is_closed( out ) ) {
        done += bs_push( out, p + done, len - done );
        tcp_peer_push( &s->peer, tx( s ) );
        if ( done < len ) {
            tcp_socket_step( s, -1 ); /* buffer full: wait for ACKs to make room */
        }
    }
    return done;
}

void tcp_socket_shutdown_write( tcp_socket* s )
{
    bs_close( tcp_peer_outbound( &s->peer ) );
    tcp_peer_push( &s->peer, tx( s ) );
}

bool tcp_socket_eof( tcp_socket* s )
{
    const byte_stream* in = tcp_peer_inbound( &s->peer );
    return bs_is_finished( in ) || bs_has_error( in )
           || ( !tcp_peer_active( &s->peer ) && bs_bytes_buffered( in ) == 0 );
}

size_t tcp_socket_read( tcp_socket* s, void* buf, size_t cap )
{
    byte_stream* in = tcp_peer_inbound( &s->peer );
    while ( bs_bytes_buffered( in ) == 0 && !tcp_socket_eof( s ) ) {
        tcp_socket_step( s, -1 );
    }
    const size_t n = bs_read( in, buf, cap );
    if ( n > 0 ) {
        tcp_peer_push( &s->peer, tx( s ) ); /* reading opened the window; tell the peer */
    }
    return n;
}

void tcp_socket_wait_until_closed( tcp_socket* s )
{
    byte_stream* in = tcp_peer_inbound( &s->peer );
    if ( !bs_is_closed( tcp_peer_outbound( &s->peer ) ) ) {
        tcp_socket_shutdown_write( s );
    }
    fprintf( stderr, "DEBUG: waiting for clean shutdown... " );
    while ( tcp_peer_active( &s->peer ) ) {
        bs_pop( in, bs_bytes_buffered( in ) ); /* the app is done reading: discard */
        tcp_socket_step( s, -1 );
    }
    fprintf( stderr, "done.\n" );
    fprintf( stderr, "DEBUG: TCP connection finished %s.\n", bs_has_error( in ) ? "uncleanly" : "cleanly" );
}

void tcp_socket_copy_stdio( tcp_socket* s )
{
    byte_stream* in = tcp_peer_inbound( &s->peer );
    byte_stream* out = tcp_peer_outbound( &s->peer );
    bool stdin_done = false;
    bool stdout_done = false;
    uint8_t buf[4096];

    while ( !( stdin_done && stdout_done ) && tcp_peer_active( &s->peer ) ) {
        /* only poll stdin when there is room to put what we read */
        const int extra = ( !stdin_done && bs_available_capacity( out ) > 0 ) ? STDIN_FILENO : -1;

        if ( tcp_socket_step( s, extra ) ) {
            const ssize_t n = read( STDIN_FILENO, buf, MIN( sizeof buf, bs_available_capacity( out ) ) );
            if ( n <= 0 ) {
                stdin_done = true;
                tcp_socket_shutdown_write( s );
                fprintf( stderr, "DEBUG: Outbound stream to %s finished.\n", peer_string( s ) );
            } else {
                bs_push( out, buf, (uint64_t)n );
                tcp_peer_push( &s->peer, tx( s ) );
            }
        }

        /* deliver whatever has arrived */
        if ( bs_bytes_buffered( in ) > 0 ) {
            while ( bs_bytes_buffered( in ) > 0 ) {
                uint64_t len;
                const uint8_t* p = bs_peek( in, &len );
                const ssize_t w = write( STDOUT_FILENO, p, len );
                if ( w <= 0 ) {
                    die( "write to stdout" );
                }
                bs_pop( in, (uint64_t)w );
            }
            tcp_peer_push( &s->peer, tx( s ) ); /* window opened */
        }
        if ( !stdout_done && tcp_socket_eof( s ) ) {
            stdout_done = true;
            fprintf( stderr, "DEBUG: Inbound stream from %s finished.\n", peer_string( s ) );
        }
    }
}
