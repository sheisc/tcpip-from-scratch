// SPDX-License-Identifier: GPL-2.0-only
/*
 * TCP options in the SYN: MSS (RFC 9293) and window scaling (RFC 7323) -- the wire format,
 * and how two tcp_peers negotiate them.
 */

#include "tcp_adapter.h"
#include "tcp_peer.h"
#include "tcp_segment.h"
#include "test.h"
#include "util.h"
#include "wire.h"

#include <string.h>

#define A_IP 0x0a000001u
#define B_IP 0x0a000002u

/* ---- the wire format ---- */

TEST( syn_options_on_the_wire )
{
    const tcp_ip_config cfg = { A_IP, 5000, B_IP, 80, false };
    tcp_message m;
    tcp_message_init( &m );
    m.sender.SYN = true;
    m.sender.opt_mss = 1460;
    m.sender.opt_has_wscale = true;
    m.sender.opt_wscale = 3;
    m.receiver.window_size = 65535;

    ipv4_datagram d;
    ipv4_datagram_init( &d );
    tcp_wrap_in_ip( &cfg, &m, &d );
    CHECK_EQ( d.header.len, 20 + 28 );                        /* IP + TCP header with 8 bytes of options */
    CHECK_EQ( d.payload.data[12] >> 4, 7 );                   /* data offset: 7 x 4 = 28 bytes */
    const uint8_t opts[8] = { 2, 4, 0x05, 0xb4, 1, 3, 3, 3 }; /* MSS 1460, NOP, wscale 3 */
    CHECK( memcmp( d.payload.data + 20, opts, 8 ) == 0 );

    const tcp_ip_config peer = { B_IP, 80, A_IP, 5000, false };
    tcp_message out;
    tcp_message_init( &out );
    CHECK( tcp_unwrap_from_ip( (tcp_ip_config*)&peer, &d, &out ) );
    CHECK_EQ( out.sender.opt_mss, 1460 );
    CHECK( out.sender.opt_has_wscale );
    CHECK_EQ( out.sender.opt_wscale, 3 );

    m.sender.SYN = false; /* options are only ever sent on SYNs */
    tcp_wrap_in_ip( &cfg, &m, &d );
    CHECK_EQ( d.header.len, 20 + 20 );

    tcp_message_free( &m );
    tcp_message_free( &out );
    ipv4_datagram_free( &d );
}

/* a raw TCP SYN with the given options, wrapped in IPv4 with valid checksums */
static void raw_syn( const uint8_t* opts, size_t optlen, ipv4_datagram* d )
{
    d->header = ipv4_header_default();
    d->header.src = A_IP;
    d->header.dst = B_IP;
    d->header.len = (uint16_t)( 20 + 20 + optlen );
    bytes_clear( &d->payload );
    put_u16( &d->payload, 5000 );
    put_u16( &d->payload, 80 );
    put_u32( &d->payload, 12345 );
    put_u32( &d->payload, 0 );
    put_u8( &d->payload, (uint8_t)( ( ( 20 + optlen ) / 4 ) << 4 ) );
    put_u8( &d->payload, 0x02 ); /* SYN */
    put_u16( &d->payload, 64240 );
    put_u16( &d->payload, 0 ); /* checksum, below */
    put_u16( &d->payload, 0 );
    bytes_append( &d->payload, opts, optlen );
    inet_checksum c = checksum_make( ipv4_pseudo_checksum( &d->header ) );
    checksum_add( &c, d->payload.data, d->payload.len );
    const uint16_t sum = checksum_value( &c );
    d->payload.data[16] = (uint8_t)( sum >> 8 );
    d->payload.data[17] = (uint8_t)sum;
    ipv4_compute_checksum( &d->header );
}

TEST( parses_linux_style_syn_options )
{
    /* what Linux sends: MSS, SACK-permitted, timestamps, NOP, window scale 7 */
    const uint8_t linux_opts[20] = { 2, 4, 0x05, 0xb4, 4, 2, 8, 10, 1, 2, 3, 4, 0, 0, 0, 0, 1, 3, 3, 7 };
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    tcp_message out;
    tcp_message_init( &out );
    tcp_ip_config listener = { 0, 80, 0, 0, true };

    raw_syn( linux_opts, sizeof linux_opts, &d );
    CHECK( tcp_unwrap_from_ip( &listener, &d, &out ) );
    CHECK_EQ( out.sender.opt_mss, 1460 );
    CHECK( out.sender.opt_has_wscale );
    CHECK_EQ( out.sender.opt_wscale, 7 ); /* SACK and timestamps are skipped */

    const uint8_t too_big[4] = { 1, 3, 3, 15 }; /* shift 15: RFC 7323 says use 14 */
    listener.listening = true;
    raw_syn( too_big, sizeof too_big, &d );
    CHECK( tcp_unwrap_from_ip( &listener, &d, &out ) );
    CHECK_EQ( out.sender.opt_wscale, 14 );

    const uint8_t broken[4] = { 2, 1, 0, 0 }; /* an option whose length is impossible */
    listener.listening = true;
    raw_syn( broken, sizeof broken, &d );
    CHECK( !tcp_unwrap_from_ip( &listener, &d, &out ) );

    tcp_message_free( &out );
    ipv4_datagram_free( &d );
}

/* ---- negotiation between two peers (messages passed directly, no wire) ---- */

typedef struct
{
    tcp_message msgs[64];
    int n;
} outbox;

static void out_fn( void* ctx, const tcp_message* m )
{
    outbox* o = ctx;
    tcp_message_init( &o->msgs[o->n] );
    o->msgs[o->n].receiver = m->receiver;
    tcp_sender_message_copy( &o->msgs[o->n].sender, &m->sender );
    ++o->n;
}

static void out_clear( outbox* o )
{
    for ( int i = 0; i < o->n; ++i ) {
        tcp_message_free( &o->msgs[i] );
    }
    o->n = 0;
}

/* deliver everything in `from` to peer p (whose replies go to `replies`) */
static void deliver( outbox* from, tcp_peer* p, outbox* replies )
{
    outbox batch = *from;
    from->n = 0;
    for ( int i = 0; i < batch.n; ++i ) {
        tcp_peer_receive( p, &batch.msgs[i], (tcp_transmit_fn){ out_fn, replies } );
    }
    out_clear( &batch );
}

typedef struct
{
    tcp_peer a, b; /* a connects, b listens */
    outbox ab, ba; /* messages from a to b, and from b to a */
    tcp_message syn, synack;
} handshake;

static void do_handshake( handshake* h, const tcp_config* ca, const tcp_config* cb )
{
    memset( h, 0, sizeof *h );
    tcp_peer_init( &h->a, ca );
    tcp_peer_init( &h->b, cb );
    tcp_peer_push( &h->a, (tcp_transmit_fn){ out_fn, &h->ab } );
    h->syn = h->ab.msgs[0]; /* keep copies of the two SYNs to inspect */
    tcp_message_init( &h->ab.msgs[0] );
    tcp_sender_message_copy( &h->ab.msgs[0].sender, &h->syn.sender );
    h->ab.msgs[0].receiver = h->syn.receiver;
    deliver( &h->ab, &h->b, &h->ba );
    h->synack = h->ba.msgs[0];
    tcp_message_init( &h->ba.msgs[0] );
    tcp_sender_message_copy( &h->ba.msgs[0].sender, &h->synack.sender );
    h->ba.msgs[0].receiver = h->synack.receiver;
    deliver( &h->ba, &h->a, &h->ab ); /* a's ACK of the SYN-ACK goes to ab */
    deliver( &h->ab, &h->b, &h->ba );
}

static void end_handshake( handshake* h )
{
    out_clear( &h->ab );
    out_clear( &h->ba );
    tcp_message_free( &h->syn );
    tcp_message_free( &h->synack );
    tcp_peer_free( &h->a );
    tcp_peer_free( &h->b );
}

TEST( handshake_negotiates_mss_and_window_scaling )
{
    const tcp_config cfg = tcp_config_default(); /* 256 KiB buffers */
    handshake h;
    do_handshake( &h, &cfg, &cfg );

    CHECK( h.syn.sender.SYN && h.syn.sender.opt_mss == TCP_ADVERTISED_MSS );
    CHECK( h.syn.sender.opt_has_wscale );
    CHECK_EQ( h.syn.sender.opt_wscale, 3 );        /* 65535 << 3 >= 262144 */
    CHECK_EQ( h.syn.receiver.window_size, 65535 ); /* a SYN's window is never scaled */
    CHECK( h.synack.sender.opt_has_wscale );       /* b answers in kind */
    CHECK_EQ( h.synack.sender.opt_mss, TCP_ADVERTISED_MSS );

    CHECK( h.a.wscale_on && h.b.wscale_on );
    CHECK_EQ( h.a.sender.mss, TCP_ADVERTISED_MSS ); /* segments sized to the peer's MSS */
    CHECK_EQ( h.b.sender.mss, TCP_ADVERTISED_MSS );

    /* after the handshake b knows a's real window: 256 KiB, more than 16 bits can hold */
    CHECK_EQ( h.b.sender.window_size, 262144 );

    /* and the window on the wire is the scaled-down value */
    bs_push( tcp_peer_outbound( &h.a ), "x", 1 );
    tcp_peer_push( &h.a, (tcp_transmit_fn){ out_fn, &h.ab } );
    CHECK( h.ab.n == 1 && h.ab.msgs[0].receiver.window_size == 262144 >> 3 );
    end_handshake( &h );
}

TEST( no_scaling_when_the_peer_refuses )
{
    tcp_config ca = tcp_config_default(), cb = tcp_config_default();
    cb.no_window_scaling = true; /* b doesn't do window scaling */
    handshake h;
    do_handshake( &h, &ca, &cb );

    CHECK( h.syn.sender.opt_has_wscale ); /* a offered it */
    CHECK( !h.synack.sender.opt_has_wscale );
    CHECK( !h.a.wscale_on && !h.b.wscale_on );
    CHECK_EQ( h.b.sender.window_size, 65535 ); /* a's 256 KiB is announced as 65535 */

    bs_push( tcp_peer_outbound( &h.a ), "x", 1 );
    tcp_peer_push( &h.a, (tcp_transmit_fn){ out_fn, &h.ab } );
    CHECK( h.ab.n == 1 && h.ab.msgs[0].receiver.window_size == 65535 ); /* clamped, not scaled */
    end_handshake( &h );
}

TEST( passive_side_answers_only_if_offered )
{
    /* RFC 7323: a SYN-ACK may carry the window-scale option only if the SYN did */
    tcp_config ca = tcp_config_default(), cb = tcp_config_default();
    ca.no_window_scaling = true;
    handshake h;
    do_handshake( &h, &ca, &cb );
    CHECK( !h.syn.sender.opt_has_wscale );
    CHECK( !h.synack.sender.opt_has_wscale );
    CHECK( !h.a.wscale_on && !h.b.wscale_on );
    end_handshake( &h );
}

TEST( mss_defaults_to_536_without_the_option )
{
    tcp_config cfg = tcp_config_default();
    tcp_peer a, b;
    tcp_peer_init( &a, &cfg );
    tcp_peer_init( &b, &cfg );
    outbox ab = { 0 }, ba = { 0 };
    tcp_peer_push( &a, (tcp_transmit_fn){ out_fn, &ab } );
    ab.msgs[0].sender.opt_mss = 0; /* a SYN from a host that announces no MSS */
    deliver( &ab, &b, &ba );
    CHECK_EQ( b.sender.mss, TCP_DEFAULT_MSS );
    CHECK_EQ( b.sender.cwnd, TCP_INITIAL_CWND_SEGMENTS * TCP_DEFAULT_MSS );
    out_clear( &ab );
    out_clear( &ba );
    tcp_peer_free( &a );
    tcp_peer_free( &b );
}

TEST( window_scale_fits_the_buffer )
{
    const struct
    {
        uint64_t capacity;
        uint8_t shift;
    } cases[] = { { 64000, 0 }, { 65535, 0 }, { 65536, 1 }, { 262144, 3 }, { 1ULL << 20, 5 }, { 1ULL << 31, 14 } };
    for ( size_t i = 0; i < sizeof cases / sizeof *cases; ++i ) {
        tcp_config cfg = tcp_config_default();
        cfg.recv_capacity = cases[i].capacity > ( 1ULL << 24 ) ? 1ULL << 24 : cases[i].capacity;
        tcp_peer p;
        if ( cases[i].capacity > ( 1ULL << 24 ) ) { /* don't allocate 2 GiB: compute as tcp_peer does */
            uint8_t s = 0;
            while ( s < TCP_MAX_WSCALE && ( 65535ULL << s ) < cases[i].capacity ) {
                ++s;
            }
            CHECK_EQ( s, cases[i].shift );
            continue;
        }
        tcp_peer_init( &p, &cfg );
        CHECK_EQ( p.our_wscale, cases[i].shift );
        tcp_peer_free( &p );
    }
}

int main( void )
{
    RUN( syn_options_on_the_wire );
    RUN( parses_linux_style_syn_options );
    RUN( handshake_negotiates_mss_and_window_scaling );
    RUN( no_scaling_when_the_peer_refuses );
    RUN( passive_side_answers_only_if_offered );
    RUN( mss_defaults_to_536_without_the_option );
    RUN( window_scale_fits_the_buffer );
    return test_summary( "test_tcp_options" );
}
