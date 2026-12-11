// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_mux.h"
#include "tcp_segment.h"
#include "util.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ sending */

/* Every connection's segments go out through here: wrap in IP, hand to tap_host. */
static void conn_transmit( void* ctx, const tcp_message* msg )
{
    mux_conn* c = ctx;
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    tcp_wrap_in_ip( &c->cfg, msg, &d );
    tap_host_send( &c->mux->host, &d );
    ipv4_datagram_free( &d );
}

static tcp_transmit_fn tx( mux_conn* c )
{
    return (tcp_transmit_fn){ conn_transmit, c };
}

/* Send a segment with no data: just our current ackno and window (or RST, after an error). */
static void send_empty( mux_conn* c )
{
    tcp_message m;
    m.sender = tcp_sender_make_empty_message( &c->peer.sender );
    m.receiver = tcp_receiver_send( &c->peer.receiver );
    conn_transmit( c, &m );
    tcp_sender_message_free( &m.sender );
}

/* Reply to a segment that belongs to no connection (RFC 9293, "reset generation"). */
static void send_reset( tcp_mux* m, const ipv4_datagram* d, const tcp_segment* seg )
{
    const tcp_ip_config cfg = { d->header.dst, seg->dst_port, d->header.src, seg->src_port, false };
    tcp_message r;
    tcp_message_init( &r );
    r.sender.RST = true;
    if ( seg->message.receiver.has_ackno ) {
        r.sender.seqno = seg->message.receiver.ackno; /* <SEQ=SEG.ACK><CTL=RST> */
    } else {
        r.receiver.has_ackno = true; /* <SEQ=0><ACK=SEG.SEQ+SEG.LEN><CTL=RST,ACK> */
        r.receiver.ackno = seg->message.sender.seqno + (uint32_t)tcp_sequence_length( &seg->message.sender );
    }
    ipv4_datagram out;
    ipv4_datagram_init( &out );
    tcp_wrap_in_ip( &cfg, &r, &out );
    tap_host_send( &m->host, &out );
    ipv4_datagram_free( &out );
    tcp_message_free( &r );
    ++m->resets_sent;
}

/* ------------------------------------------------------------------ connection table */

static mux_conn* conn_new( tcp_mux* m, const tcp_ip_config* cfg )
{
    mux_conn* c = xcalloc( 1, sizeof *c );
    c->mux = m;
    c->cfg = *cfg;
    tcp_config tc = m->cfg;
    tc.isn = random_u32();
    tcp_peer_init( &c->peer, &tc );
    if ( m->n_conns == m->cap_conns ) {
        m->cap_conns = m->cap_conns ? 2 * m->cap_conns : 16;
        m->conns = xrealloc( m->conns, m->cap_conns * sizeof *m->conns );
    }
    m->conns[m->n_conns++] = c;
    return c;
}

static void conn_free( mux_conn* c )
{
    tcp_peer_free( &c->peer );
    free( c );
}

static mux_conn* conn_find( tcp_mux* m,
                            uint32_t local_ip,
                            uint16_t local_port,
                            uint32_t remote_ip,
                            uint16_t remote_port )
{
    for ( size_t i = 0; i < m->n_conns; ++i ) {
        const tcp_ip_config* k = &m->conns[i]->cfg;
        if ( k->src_port == local_port && k->dst_port == remote_port && k->dst_ip == remote_ip
             && k->src_ip == local_ip ) {
            return m->conns[i];
        }
    }
    return NULL;
}

static bool is_listening( const tcp_mux* m, uint16_t port )
{
    for ( size_t i = 0; i < m->n_listen; ++i ) {
        if ( m->listen_ports[i] == port ) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ setup */

void mux_init_fd( tcp_mux* m, int fd, uint32_t ip, uint8_t prefix_len, uint32_t gateway )
{
    memset( m, 0, sizeof *m );
    tap_host_init_fd( &m->host, fd, ip, prefix_len, gateway );
    m->cfg = tcp_config_default();
    m->last_tick = timestamp_ms();
}

void mux_open( tcp_mux* m, const char* dev, uint32_t ip, uint8_t prefix_len, uint32_t gateway )
{
    mux_init_fd( m, tap_open( dev ), ip, prefix_len, gateway );
}

void mux_close( tcp_mux* m )
{
    for ( size_t i = 0; i < m->n_conns; ++i ) {
        conn_free( m->conns[i] );
    }
    free( m->conns );
    tap_host_close( &m->host );
}

bool mux_listen( tcp_mux* m, uint16_t port )
{
    if ( m->n_listen == MUX_MAX_LISTEN || is_listening( m, port ) ) {
        return false;
    }
    m->listen_ports[m->n_listen++] = port;
    return true;
}

mux_conn* mux_accept( tcp_mux* m )
{
    for ( size_t i = 0; i < m->n_conns; ++i ) {
        mux_conn* c = m->conns[i];
        if ( c->incoming && !c->accepted ) {
            c->accepted = true;
            return c;
        }
    }
    return NULL;
}

mux_conn* mux_connect( tcp_mux* m, uint32_t ip, uint16_t port )
{
    uint16_t local;
    do { /* an ephemeral port nobody here uses */
        local = (uint16_t)( 32768 + random_u32() % 28232 );
    } while ( is_listening( m, local ) || conn_find( m, m->host.ip, local, ip, port ) );
    const tcp_ip_config cfg = { m->host.ip, local, ip, port, false };
    mux_conn* c = conn_new( m, &cfg );
    c->accepted = true;
    tcp_peer_push( &c->peer, tx( c ) ); /* SYN */
    return c;
}

/* ------------------------------------------------------------------ receiving */

static void handle_tcp( tcp_mux* m, const ipv4_datagram* d )
{
    tcp_segment seg = { 0 };
    tcp_message_init( &seg.message );
    if ( !tcp_segment_parse( &seg, d->payload.data, d->payload.len, ipv4_pseudo_checksum( &d->header ) ) ) {
        tcp_message_free( &seg.message );
        return; /* bad checksum or malformed */
    }
    const tcp_sender_message* s = &seg.message.sender;
    mux_conn* c = conn_find( m, d->header.dst, seg.dst_port, d->header.src, seg.src_port );

    if ( !c && s->SYN && !s->RST && !seg.message.receiver.has_ackno && is_listening( m, seg.dst_port ) ) {
        const tcp_ip_config cfg = { d->header.dst, seg.dst_port, d->header.src, seg.src_port, false };
        c = conn_new( m, &cfg ); /* a new incoming connection: our SYN goes out in reply */
        c->incoming = true;
    }

    if ( c ) {
        if ( s->RST ) {
            c->aborted = true;
        }
        tcp_peer_receive( &c->peer, &seg.message, tx( c ) );
    } else if ( !s->RST ) {
        send_reset( m, d, &seg ); /* nobody here: tell the sender to stop */
    }
    tcp_message_free( &seg.message );
}

void mux_step( tcp_mux* m, int timeout_ms )
{
    struct pollfd pfd = { .fd = m->host.fd, .events = POLLIN };
    int ready = poll( &pfd, 1, timeout_ms );
    if ( ready < 0 && errno != EINTR ) {
        die( "poll" );
    }

    /* drain every frame that is already waiting (up to a limit, so timers still run) */
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    for ( int n = 0; ready > 0 && n < 512; ++n ) {
        if ( tap_host_receive( &m->host, &d ) && d.header.proto == IPV4_PROTO_TCP ) {
            handle_tcp( m, &d );
        }
        ready = poll( &pfd, 1, 0 );
    }
    ipv4_datagram_free( &d );

    /* let time pass: retransmissions, lingering, ARP */
    const uint64_t now = timestamp_ms();
    const uint64_t elapsed = now - m->last_tick;
    m->last_tick = now;
    tap_host_tick( &m->host );
    for ( size_t i = 0; i < m->n_conns; ++i ) {
        mux_conn* c = m->conns[i];
        if ( !c->aborted && tcp_peer_active( &c->peer ) ) {
            tcp_peer_tick( &c->peer, elapsed, tx( c ) );
            if ( tcp_sender_consecutive_retransmissions( &c->peer.sender ) > TCP_MAX_RETX_ATTEMPTS ) {
                mux_abort( c ); /* the peer is gone */
            }
        }
    }

    /* free connections the application released once TCP is done with them */
    for ( size_t i = 0; i < m->n_conns; ) {
        if ( m->conns[i]->released && mux_finished( m->conns[i] ) ) {
            conn_free( m->conns[i] );
            m->conns[i] = m->conns[--m->n_conns];
        } else {
            ++i;
        }
    }
}

/* ------------------------------------------------------------------ one connection */

bool mux_connected( const mux_conn* c )
{
    return tcp_peer_has_ackno( &c->peer ) && c->peer.sender.acked_seqno >= 1; /* SYN received, ours acked */
}

bool mux_failed( const mux_conn* c )
{
    return c->aborted || bs_has_error( &c->peer.receiver.reasm.output ) || bs_has_error( &c->peer.sender.input );
}

bool mux_finished( const mux_conn* c )
{
    return mux_failed( c ) || !tcp_peer_active( &c->peer );
}

size_t mux_readable( const mux_conn* c )
{
    return bs_bytes_buffered( &c->peer.receiver.reasm.output );
}

/* After the application took bytes out of the inbound stream the window grew. Our TCP only
 * mentions the window when it sends something, so if the peer was nearly blocked, tell it
 * now (a "window update") instead of leaving it waiting for its persist timer. */
static void maybe_window_update( mux_conn* c, uint64_t window_before )
{
    const uint64_t now = MIN( bs_available_capacity( &c->peer.receiver.reasm.output ), UINT16_MAX );
    if ( window_before < 2 * TCP_MAX_PAYLOAD_SIZE && now >= window_before + 4 * TCP_MAX_PAYLOAD_SIZE
         && tcp_peer_has_ackno( &c->peer ) && !mux_failed( c ) ) {
        send_empty( c );
    }
}

size_t mux_read( mux_conn* c, void* buf, size_t cap )
{
    byte_stream* in = &c->peer.receiver.reasm.output;
    const uint64_t before = bs_available_capacity( in );
    const size_t n = bs_read( in, buf, cap );
    maybe_window_update( c, before );
    return n;
}

bool mux_eof( const mux_conn* c )
{
    return bs_is_finished( &c->peer.receiver.reasm.output ) || mux_failed( c );
}

size_t mux_writable( const mux_conn* c )
{
    const byte_stream* out = &c->peer.sender.input;
    return bs_is_closed( out ) || mux_failed( c ) ? 0 : bs_available_capacity( out );
}

size_t mux_write( mux_conn* c, const void* data, size_t len )
{
    if ( mux_writable( c ) == 0 ) {
        return 0;
    }
    const size_t n = bs_push( &c->peer.sender.input, data, len );
    tcp_peer_push( &c->peer, tx( c ) );
    return n;
}

void mux_shutdown_write( mux_conn* c )
{
    if ( !bs_is_closed( &c->peer.sender.input ) ) {
        bs_close( &c->peer.sender.input );
        tcp_peer_push( &c->peer, tx( c ) ); /* FIN, once the data before it is out */
    }
}

size_t mux_pump( mux_conn* src, mux_conn* dst )
{
    byte_stream* in = &src->peer.receiver.reasm.output;
    const uint64_t before = bs_available_capacity( in );
    size_t moved = 0;
    while ( bs_bytes_buffered( in ) > 0 && mux_writable( dst ) > 0 ) {
        uint64_t len;
        const uint8_t* p = bs_peek( in, &len );
        const size_t n = bs_push( &dst->peer.sender.input, p, MIN( len, mux_writable( dst ) ) );
        bs_pop( in, n );
        moved += n;
    }
    if ( moved ) {
        tcp_peer_push( &dst->peer, tx( dst ) );
        maybe_window_update( src, before );
    }
    if ( bs_is_finished( in ) ) {
        mux_shutdown_write( dst ); /* src's sender is done: pass the FIN along */
    }
    return moved;
}

void mux_abort( mux_conn* c )
{
    if ( c->aborted ) {
        return;
    }
    bs_set_error( &c->peer.sender.input ); /* makes our next segment carry RST */
    bs_set_error( &c->peer.receiver.reasm.output );
    if ( tcp_peer_has_ackno( &c->peer ) || c->peer.sender.syn_sent ) {
        send_empty( c );
    }
    c->aborted = true;
}

void mux_release( mux_conn* c )
{
    c->released = true;
    c->accepted = true;
}

const char* mux_peer_name( const mux_conn* c )
{
    static char buf[32];
    snprintf( buf, sizeof buf, "%s:%u", ip_to_string( c->cfg.dst_ip ), c->cfg.dst_port );
    return buf;
}
