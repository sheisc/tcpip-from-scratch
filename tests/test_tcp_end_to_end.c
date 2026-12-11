// SPDX-License-Identifier: GPL-2.0-only
/*
 * End-to-end: two TCPPeers connected by a simulated link that drops, delays and reorders
 * segments. Both sides send 1 MB to each other, then close; we check every byte and that
 * both connections finish cleanly. Time is simulated, so this runs fast.
 */

#include "tcp_peer.h"
#include "test.h"
#include "util.h"

#include <stdlib.h>

typedef struct
{
    tcp_message msg;
    uint64_t deliver_at;
} in_flight;

typedef struct
{
    in_flight* q;
    size_t n, cap;
    double loss;
    uint64_t max_delay;
    uint64_t* now;
    uint64_t sent, dropped;
} link;

static void link_send( void* ctx, const tcp_message* m )
{
    link* l = ctx;
    ++l->sent;
    if ( (double)rand() / RAND_MAX < l->loss ) {
        ++l->dropped;
        return;
    }
    if ( l->n == l->cap ) {
        l->cap = l->cap ? 2 * l->cap : 64;
        l->q = xrealloc( l->q, l->cap * sizeof *l->q );
    }
    in_flight* f = &l->q[l->n++];
    tcp_message_init( &f->msg );
    f->msg.receiver = m->receiver;
    tcp_sender_message_copy( &f->msg.sender, &m->sender );
    f->deliver_at
      = *l->now + ( l->max_delay ? (uint64_t)rand() % l->max_delay : 0 ); /* random delay => reordering */
}

/* deliver every segment whose time has come */
static void link_deliver( link* l, tcp_peer* to, tcp_transmit_fn reply )
{
    for ( size_t i = 0; i < l->n; ) {
        if ( l->q[i].deliver_at <= *l->now ) {
            tcp_message m = l->q[i].msg;
            l->q[i] = l->q[--l->n];
            tcp_peer_receive( to, &m, reply );
            tcp_message_free( &m );
        } else {
            ++i;
        }
    }
}

static void link_free( link* l )
{
    for ( size_t i = 0; i < l->n; ++i ) {
        tcp_message_free( &l->q[i].msg );
    }
    free( l->q );
}

static uint8_t pattern( uint64_t i, uint8_t seed )
{
    return (uint8_t)( ( i * 131 + seed ) ^ ( i >> 8 ) );
}

typedef struct
{
    uint64_t written, read;
    bool closed, mismatch;
} app_state;

/* the "application": write the pattern into outbound, read and verify inbound */
static void app_step( tcp_peer* p, app_state* s, uint64_t total, uint8_t out_seed, uint8_t in_seed )
{
    byte_stream* out = tcp_peer_outbound( p );
    uint8_t buf[2000];
    while ( s->written < total && bs_available_capacity( out ) > 0 ) {
        const uint64_t n = MIN( MIN( (uint64_t)sizeof buf, total - s->written ), bs_available_capacity( out ) );
        for ( uint64_t i = 0; i < n; ++i ) {
            buf[i] = pattern( s->written + i, out_seed );
        }
        s->written += bs_push( out, buf, n );
    }
    if ( s->written == total && !s->closed ) {
        bs_close( out );
        s->closed = true;
    }
    byte_stream* in = tcp_peer_inbound( p );
    uint64_t got;
    while ( ( got = bs_read( in, buf, sizeof buf ) ) > 0 ) {
        for ( uint64_t i = 0; i < got; ++i ) {
            if ( buf[i] != pattern( s->read + i, in_seed ) ) {
                s->mismatch = true;
            }
        }
        s->read += got;
    }
}

static void run_transfer( double loss, uint64_t max_delay, uint64_t total, unsigned seed )
{
    srand( seed );
    uint64_t now = 0;
    link a_to_b = { .loss = loss, .max_delay = max_delay, .now = &now };
    link b_to_a = { .loss = loss, .max_delay = max_delay, .now = &now };

    tcp_config ca = tcp_config_default(), cb = tcp_config_default();
    ca.isn = 0xfffff000u; /* wraps around 2^32 during the transfer */
    cb.isn = 12345;
    ca.rt_timeout = cb.rt_timeout = 100;
    tcp_peer a, b;
    tcp_peer_init( &a, &ca );
    tcp_peer_init( &b, &cb );
    const tcp_transmit_fn a_tx = { link_send, &a_to_b }, b_tx = { link_send, &b_to_a };

    app_state sa = { 0 }, sb = { 0 };
    tcp_peer_push( &a, a_tx ); /* a connects (SYN); b answers when it gets it */

    const uint64_t step = 5;
    while ( ( tcp_peer_active( &a ) || tcp_peer_active( &b ) ) && now < 600000 ) {
        app_step( &a, &sa, total, 1, 2 );
        app_step( &b, &sb, total, 2, 1 );
        if ( tcp_peer_has_ackno( &a ) ) {
            tcp_peer_push( &a, a_tx );
        }
        if ( tcp_peer_has_ackno( &b ) ) {
            tcp_peer_push( &b, b_tx );
        }
        link_deliver( &a_to_b, &b, b_tx );
        link_deliver( &b_to_a, &a, a_tx );
        now += step;
        tcp_peer_tick( &a, step, a_tx );
        tcp_peer_tick( &b, step, b_tx );
    }
    app_step( &a, &sa, total, 1, 2 );
    app_step( &b, &sb, total, 2, 1 );

    printf( "  loss=%.0f%% delay<=%llums: %llu/%llu segments dropped, finished at t=%llums\n",
            loss * 100,
            (unsigned long long)max_delay,
            (unsigned long long)( a_to_b.dropped + b_to_a.dropped ),
            (unsigned long long)( a_to_b.sent + b_to_a.sent ),
            (unsigned long long)now );

    CHECK_EQ( sa.read, total );
    CHECK_EQ( sb.read, total );
    CHECK( !sa.mismatch && !sb.mismatch );
    CHECK( bs_is_finished( tcp_peer_inbound( &a ) ) );
    CHECK( bs_is_finished( tcp_peer_inbound( &b ) ) );
    CHECK( !tcp_peer_active( &a ) && !tcp_peer_active( &b ) );
    CHECK( !bs_has_error( tcp_peer_inbound( &a ) ) && !bs_has_error( tcp_peer_inbound( &b ) ) );

    tcp_peer_free( &a );
    tcp_peer_free( &b );
    link_free( &a_to_b );
    link_free( &b_to_a );
}

TEST( perfect_link )
{
    run_transfer( 0.0, 0, 1000000, 1 );
}

TEST( lossy_link )
{
    run_transfer( 0.05, 0, 1000000, 2 );
}

TEST( lossy_reordering_link )
{
    run_transfer( 0.10, 40, 300000, 3 );
}

TEST( tiny_transfer )
{
    run_transfer( 0.2, 20, 1, 4 );
}

int main( void )
{
    RUN( perfect_link );
    RUN( lossy_link );
    RUN( lossy_reordering_link );
    RUN( tiny_transfer );
    return test_summary( "test_tcp_end_to_end" );
}
