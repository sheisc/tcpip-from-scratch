// SPDX-License-Identifier: GPL-2.0-only
/*
 * Congestion control (RFC 5681 Reno) in the TCPSender, plus an experiment: the same transfer
 * through a simulated bottleneck link, with congestion control on and off.
 */

#include "tcp_peer.h"
#include "tcp_sender.h"
#include "test.h"
#include "util.h"

#include <stdlib.h>

enum
{
    ISN = 1000,
    RTO = 1000,
    MSS = TCP_MAX_PAYLOAD_SIZE,
};

/* ---- capture what a sender transmits ---- */

typedef struct
{
    uint32_t seqno[256];
    size_t len[256];
    int n;
} capture;

static void cap_fn( void* ctx, const tcp_sender_message* m )
{
    capture* c = ctx;
    if ( c->n < 256 ) {
        c->seqno[c->n] = m->seqno;
        c->len[c->n] = m->payload.len;
    }
    ++c->n;
}

static tcp_sender_transmit_fn tx( capture* c )
{
    return (tcp_sender_transmit_fn){ cap_fn, c };
}

static void ack( tcp_sender* s, uint64_t abs_ackno, uint16_t window )
{
    const tcp_receiver_message m
      = { .has_ackno = true, .ackno = (uint32_t)( ISN + abs_ackno ), .window_size = window };
    tcp_sender_receive( s, &m );
}

static void write_bytes( tcp_sender* s, size_t n )
{
    static uint8_t junk[200000];
    bs_push( tcp_sender_stream( s ), junk, n );
}

/* a sender past its handshake (SYN sent and acknowledged), with `window` from the receiver */
static void open_sender( tcp_sender* s, capture* c, uint16_t window )
{
    tcp_sender_init( s, 200000, ISN, RTO );
    tcp_sender_push( s, tx( c ) ); /* SYN */
    ack( s, 1, window );
    c->n = 0;
}

TEST( initial_window_is_ten_segments )
{
    tcp_sender s;
    capture c = { 0 };
    open_sender( &s, &c, 60000 );
    CHECK_EQ( s.cwnd, 10 * MSS );
    write_bytes( &s, 30000 );
    tcp_sender_push( &s, tx( &c ) );
    CHECK_EQ( c.n, 10 ); /* limited by cwnd, not by the receiver's 60000 */
    CHECK_EQ( tcp_sender_sequence_numbers_in_flight( &s ), 10 * MSS );
    tcp_sender_free( &s );

    capture d = { 0 }; /* the same with congestion control off: the receiver's window rules */
    open_sender( &s, &d, 60000 );
    tcp_sender_set_congestion_control( &s, false );
    write_bytes( &s, 30000 );
    tcp_sender_push( &s, tx( &d ) );
    CHECK_EQ( d.n, 30 );
    tcp_sender_free( &s );
}

TEST( window_is_min_of_receiver_and_congestion )
{
    tcp_sender s;
    capture c = { 0 };
    open_sender( &s, &c, 3000 );
    CHECK_EQ( tcp_sender_window( &s ), 3000 ); /* receiver's window is smaller */
    ack( &s, 1, 60000 );
    CHECK_EQ( tcp_sender_window( &s ), 10 * MSS ); /* cwnd is smaller */
    ack( &s, 1, 0 );
    CHECK_EQ( tcp_sender_window( &s ), 1 ); /* zero window: one-byte probes */
    tcp_sender_free( &s );
}

TEST( slow_start_grows_one_segment_per_ack )
{
    tcp_sender s;
    capture c = { 0 };
    open_sender( &s, &c, 60000 );
    write_bytes( &s, 100000 );
    tcp_sender_push( &s, tx( &c ) );
    CHECK_EQ( c.n, 10 );
    for ( int i = 1; i <= 10; ++i ) {
        ack( &s, 1 + (uint64_t)i * MSS, 60000 ); /* one ACK per segment */
    }
    CHECK_EQ( s.cwnd, 20 * MSS ); /* doubled in one round trip */
    c.n = 0;
    tcp_sender_push( &s, tx( &c ) );
    CHECK_EQ( c.n, 20 );
    tcp_sender_free( &s );
}

TEST( congestion_avoidance_grows_slowly )
{
    tcp_sender s;
    capture c = { 0 };
    open_sender( &s, &c, 60000 );
    write_bytes( &s, 20000 );
    tcp_sender_push( &s, tx( &c ) );
    s.ssthresh = 5 * MSS; /* pretend an earlier loss set the threshold */
    s.cwnd = 2 * MSS;
    ack( &s, 1 + MSS, 60000 );
    CHECK_EQ( s.cwnd, 3 * MSS ); /* below ssthresh: slow start, +1 segment */
    s.cwnd = 5 * MSS;
    ack( &s, 1 + 2 * MSS, 60000 );
    CHECK_EQ( s.cwnd, 5 * MSS + MSS / 5 ); /* at ssthresh: + MSS*MSS/cwnd = 200 bytes */
    tcp_sender_free( &s );
}

TEST( fast_retransmit_and_recovery )
{
    tcp_sender s;
    capture c = { 0 };
    open_sender( &s, &c, 60000 );
    write_bytes( &s, 10000 );
    tcp_sender_push( &s, tx( &c ) ); /* 10 segments */
    ack( &s, 1 + MSS, 60000 );       /* segment 1 arrived; segment 2 was lost */
    c.n = 0;

    ack( &s, 1 + MSS, 60000 ); /* segments 3, 4, 5 arrive: three duplicate ACKs */
    ack( &s, 1 + MSS, 60000 );
    CHECK_EQ( s.fast_retransmits, 0 );
    ack( &s, 1 + MSS, 60000 );
    CHECK_EQ( s.fast_retransmits, 1 );
    CHECK( s.in_recovery );
    CHECK_EQ( s.ssthresh, 9 * MSS / 2 ); /* half of the 9000 in flight */
    CHECK_EQ( s.cwnd, s.ssthresh + 3 * MSS );

    tcp_sender_push( &s, tx( &c ) ); /* the missing segment goes out at once: no timeout */
    CHECK( c.n >= 1 );
    CHECK_EQ( c.seqno[0], ISN + 1 + MSS );
    CHECK_EQ( c.len[0], MSS );

    const uint64_t before = s.cwnd;
    ack( &s, 1 + MSS, 60000 ); /* another dup ACK inflates the window by a segment */
    CHECK_EQ( s.cwnd, before + MSS );

    ack( &s, 1 + 10 * MSS, 60000 ); /* the retransmission filled the hole: everything acked */
    CHECK( !s.in_recovery );
    CHECK_EQ( s.cwnd, s.ssthresh ); /* deflated to the threshold */
    CHECK_EQ( s.dup_acks, 0 );
    tcp_sender_free( &s );
}

TEST( only_pure_acks_count_as_duplicates )
{
    tcp_sender s;
    capture c = { 0 };
    open_sender( &s, &c, 60000 );
    write_bytes( &s, 5000 );
    tcp_sender_push( &s, tx( &c ) );
    const tcp_receiver_message m = { .has_ackno = true, .ackno = ISN + 1, .window_size = 60000 };
    for ( int i = 0; i < 5; ++i ) {
        tcp_sender_receive_ack( &s, &m, true ); /* the segment carried data: not a dup ACK */
    }
    CHECK_EQ( s.fast_retransmits, 0 );
    for ( int i = 0; i < 5; ++i ) {
        ack( &s, 1, (uint16_t)( 50000 + i ) ); /* the window changed each time: not dup ACKs */
    }
    CHECK_EQ( s.fast_retransmits, 0 );
    CHECK_EQ( s.dup_acks, 0 );
    tcp_sender_free( &s );
}

TEST( timeout_restarts_from_one_segment )
{
    tcp_sender s;
    capture c = { 0 };
    open_sender( &s, &c, 60000 );
    write_bytes( &s, 10000 );
    tcp_sender_push( &s, tx( &c ) );
    tcp_sender_tick( &s, RTO, tx( &c ) );
    CHECK_EQ( s.timeouts, 1 );
    CHECK_EQ( s.cwnd, MSS );
    CHECK_EQ( s.ssthresh, 10 * MSS / 2 );
    tcp_sender_tick( &s, 2 * RTO, tx( &c ) ); /* the same segment times out again */
    CHECK_EQ( s.timeouts, 2 );
    CHECK_EQ( s.cwnd, MSS );
    CHECK_EQ( s.ssthresh, 10 * MSS / 2 ); /* not halved a second time */
    tcp_sender_free( &s );
}

TEST( zero_window_probe_is_not_congestion )
{
    tcp_sender s;
    capture c = { 0 };
    open_sender( &s, &c, 0 );
    write_bytes( &s, 100 );
    tcp_sender_push( &s, tx( &c ) ); /* one-byte probe */
    tcp_sender_tick( &s, RTO, tx( &c ) );
    tcp_sender_tick( &s, RTO, tx( &c ) );
    CHECK_EQ( c.n, 3 );
    CHECK_EQ( s.timeouts, 0 );
    CHECK_EQ( s.cwnd, 10 * MSS );
    tcp_sender_free( &s );
}

/* ---- the experiment: a bottleneck link ----
 *
 *   A --[ queue of QUEUE segments, one leaves every SERVICE_MS ]-- PROP_MS --> B
 *   A <------------------------------------------------- PROP_MS -- B   (ACKs: no bottleneck)
 *
 * Without congestion control A sends a whole receiver window (64 KB = 64 segments) at once
 * into an 8-segment queue, again and again. With it, A probes the capacity and backs off. */

enum
{
    QUEUE = 8,
    SERVICE_MS = 2,
    PROP_MS = 20,
    TOTAL = 300000,
};

typedef struct
{
    tcp_message msg;
    uint64_t at; /* when it leaves the queue / arrives */
} item;

typedef struct
{
    item* q;
    size_t n, cap;
} fifo;

static void fifo_push( fifo* f, const tcp_message* m, uint64_t at )
{
    if ( f->n == f->cap ) {
        f->cap = f->cap ? 2 * f->cap : 64;
        f->q = xrealloc( f->q, f->cap * sizeof *f->q );
    }
    item* it = &f->q[f->n++];
    tcp_message_init( &it->msg );
    it->msg.receiver = m->receiver;
    tcp_sender_message_copy( &it->msg.sender, &m->sender );
    it->at = at;
}

static item fifo_pop( fifo* f )
{
    item it = f->q[0];
    memmove( f->q, f->q + 1, ( --f->n ) * sizeof *f->q );
    return it;
}

typedef struct
{
    fifo queue, wire_ab, wire_ba;
    uint64_t now, drops, sent;
} net;

static void a_send( void* ctx, const tcp_message* m ) /* A -> bottleneck queue */
{
    net* n = ctx;
    ++n->sent;
    if ( n->queue.n >= QUEUE ) {
        ++n->drops; /* the queue is full: tail drop, as an overloaded router does */
        return;
    }
    fifo_push( &n->queue, m, 0 );
}

static void b_send( void* ctx, const tcp_message* m ) /* B -> A, no bottleneck */
{
    net* n = ctx;
    fifo_push( &n->wire_ba, m, n->now + PROP_MS );
}

typedef struct
{
    uint64_t drops, sent, ms, fast_retransmits, timeouts;
    bool complete;
} result;

static result run_bottleneck( bool congestion_control )
{
    net n = { 0 };
    uint64_t next_service = 0;
    tcp_config ca = tcp_config_default(), cb = tcp_config_default();
    ca.no_congestion_control = !congestion_control;
    ca.rt_timeout = cb.rt_timeout = 200;
    tcp_peer a, b;
    tcp_peer_init( &a, &ca );
    tcp_peer_init( &b, &cb );
    const tcp_transmit_fn atx = { a_send, &n }, btx = { b_send, &n };
    static uint8_t chunk[4096];
    uint64_t written = 0, got = 0;

    tcp_peer_push( &a, atx );
    while ( n.now < 120000 && ( tcp_peer_active( &a ) || tcp_peer_active( &b ) ) ) {
        /* the application: A writes, B reads */
        while ( written < TOTAL && bs_available_capacity( tcp_peer_outbound( &a ) ) ) {
            written += bs_push( tcp_peer_outbound( &a ), chunk, MIN( sizeof chunk, TOTAL - written ) );
        }
        if ( written == TOTAL ) {
            bs_close( tcp_peer_outbound( &a ) );
        }
        uint64_t r;
        while ( ( r = bs_read( tcp_peer_inbound( &b ), chunk, sizeof chunk ) ) > 0 ) {
            got += r;
        }
        if ( bs_is_finished( tcp_peer_inbound( &b ) ) ) {
            bs_close( tcp_peer_outbound( &b ) );
        }
        if ( tcp_peer_has_ackno( &a ) ) {
            tcp_peer_push( &a, atx );
        }
        tcp_peer_push( &b, btx );

        /* the bottleneck forwards one segment every SERVICE_MS onto the wire */
        if ( n.queue.n && n.now >= next_service ) {
            item it = fifo_pop( &n.queue );
            fifo_push( &n.wire_ab, &it.msg, n.now + PROP_MS );
            tcp_message_free( &it.msg );
            next_service = n.now + SERVICE_MS;
        }
        while ( n.wire_ab.n && n.wire_ab.q[0].at <= n.now ) {
            item it = fifo_pop( &n.wire_ab );
            tcp_peer_receive( &b, &it.msg, btx );
            tcp_message_free( &it.msg );
        }
        while ( n.wire_ba.n && n.wire_ba.q[0].at <= n.now ) {
            item it = fifo_pop( &n.wire_ba );
            tcp_peer_receive( &a, &it.msg, atx );
            tcp_message_free( &it.msg );
        }
        ++n.now;
        tcp_peer_tick( &a, 1, atx );
        tcp_peer_tick( &b, 1, btx );
    }
    result res = { n.drops, n.sent, n.now, a.sender.fast_retransmits, a.sender.timeouts, got == TOTAL };
    for ( fifo* f = &n.queue; f <= &n.wire_ba; ++f ) {
        while ( f->n ) {
            item it = fifo_pop( f );
            tcp_message_free( &it.msg );
        }
        free( f->q );
    }
    tcp_peer_free( &a );
    tcp_peer_free( &b );
    return res;
}

TEST( bottleneck_congestion_control_cuts_drops )
{
    const result on = run_bottleneck( true );
    const result off = run_bottleneck( false );
    printf( "  congestion control ON:  %3llu of %4llu segments dropped, done in %5llu ms"
            " (%llu fast retransmits, %llu timeouts)\n",
            (unsigned long long)on.drops,
            (unsigned long long)on.sent,
            (unsigned long long)on.ms,
            (unsigned long long)on.fast_retransmits,
            (unsigned long long)on.timeouts );
    printf( "  congestion control OFF: %3llu of %4llu segments dropped, done in %5llu ms\n",
            (unsigned long long)off.drops,
            (unsigned long long)off.sent,
            (unsigned long long)off.ms );
    CHECK( on.complete );
    CHECK( off.complete );
    CHECK( on.drops < off.drops );    /* fewer packets thrown away at the bottleneck */
    CHECK( on.sent < off.sent );      /* and fewer sent in total (less retransmission) */
    CHECK( on.fast_retransmits > 0 ); /* losses were repaired without waiting for timeouts */
}

int main( void )
{
    RUN( initial_window_is_ten_segments );
    RUN( window_is_min_of_receiver_and_congestion );
    RUN( slow_start_grows_one_segment_per_ack );
    RUN( congestion_avoidance_grows_slowly );
    RUN( fast_retransmit_and_recovery );
    RUN( only_pure_acks_count_as_duplicates );
    RUN( timeout_restarts_from_one_segment );
    RUN( zero_window_probe_is_not_congestion );
    RUN( bottleneck_congestion_control_cuts_drops );
    return test_summary( "test_congestion" );
}
