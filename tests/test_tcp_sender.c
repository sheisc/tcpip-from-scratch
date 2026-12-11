// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_sender.h"
#include "test.h"

/* Collects everything the sender transmits. */
typedef struct
{
    tcp_sender_message msgs[64];
    int n;
} capture;

static void cap_fn( void* ctx, const tcp_sender_message* m )
{
    capture* c = ctx;
    tcp_sender_message_init( &c->msgs[c->n] );
    tcp_sender_message_copy( &c->msgs[c->n], m );
    ++c->n;
}

static void cap_clear( capture* c )
{
    for ( int i = 0; i < c->n; ++i ) {
        tcp_sender_message_free( &c->msgs[i] );
    }
    c->n = 0;
}

static tcp_sender_transmit_fn tx( capture* c )
{
    return (tcp_sender_transmit_fn){ cap_fn, c };
}

static void ack( tcp_sender* s, uint32_t ackno, uint16_t window )
{
    const tcp_receiver_message m = { .has_ackno = true, .ackno = ackno, .window_size = window };
    tcp_sender_receive( s, &m );
}

static void write_str( tcp_sender* s, const char* str )
{
    bs_push( tcp_sender_stream( s ), str, strlen( str ) );
}

enum
{
    ISN = 1000,
    RTO = 1000,
};

TEST( connect_sends_syn )
{
    tcp_sender s;
    capture c = { 0 };
    tcp_sender_init( &s, 4000, ISN, RTO );
    tcp_sender_push( &s, tx( &c ) );
    CHECK_EQ( c.n, 1 );
    CHECK( c.msgs[0].SYN );
    CHECK_EQ( c.msgs[0].seqno, ISN );
    CHECK_EQ( tcp_sender_sequence_numbers_in_flight( &s ), 1 );
    tcp_sender_push( &s, tx( &c ) ); /* window is 1 until we hear from the receiver */
    CHECK_EQ( c.n, 1 );
    ack( &s, ISN + 1, 1000 );
    CHECK_EQ( tcp_sender_sequence_numbers_in_flight( &s ), 0 );
    cap_clear( &c );
    tcp_sender_free( &s );
}

TEST( syn_and_fin_together )
{
    tcp_sender s;
    capture c = { 0 };
    tcp_sender_init( &s, 4000, ISN, RTO );
    bs_close( tcp_sender_stream( &s ) );
    ack( &s, 0, 10 ); /* window without ackno (before SYN) */
    tcp_sender_push( &s, tx( &c ) );
    CHECK_EQ( c.n, 1 );
    CHECK( c.msgs[0].SYN && c.msgs[0].FIN );
    CHECK_EQ( tcp_sender_sequence_numbers_in_flight( &s ), 2 );
    cap_clear( &c );
    tcp_sender_free( &s );
}

TEST( payload_split_by_max_size_and_window )
{
    tcp_sender s;
    capture c = { 0 };
    tcp_sender_init( &s, 4000, ISN, RTO );
    tcp_sender_push( &s, tx( &c ) );
    ack( &s, ISN + 1, 2500 );
    cap_clear( &c );

    char big[3001];
    memset( big, 'x', 3000 );
    big[3000] = '\0';
    write_str( &s, big );
    tcp_sender_push( &s, tx( &c ) );
    CHECK_EQ( c.n, 3 ); /* 1000 + 1000 + 500 (window 2500) */
    CHECK_EQ( c.msgs[0].payload.len, 1000 );
    CHECK_EQ( c.msgs[2].payload.len, 500 );
    CHECK_EQ( c.msgs[1].seqno, ISN + 1 + 1000 );
    CHECK_EQ( tcp_sender_sequence_numbers_in_flight( &s ), 2500 );
    cap_clear( &c );
    tcp_sender_free( &s );
}

TEST( retransmit_with_backoff )
{
    tcp_sender s;
    capture c = { 0 };
    tcp_sender_init( &s, 4000, ISN, RTO );
    tcp_sender_push( &s, tx( &c ) );
    cap_clear( &c );

    tcp_sender_tick( &s, RTO - 1, tx( &c ) );
    CHECK_EQ( c.n, 0 );
    tcp_sender_tick( &s, 1, tx( &c ) ); /* RTO expires: resend SYN, double RTO */
    CHECK_EQ( c.n, 1 );
    CHECK( c.msgs[0].SYN );
    CHECK_EQ( tcp_sender_consecutive_retransmissions( &s ), 1 );
    tcp_sender_tick( &s, 2 * RTO - 1, tx( &c ) );
    CHECK_EQ( c.n, 1 );
    tcp_sender_tick( &s, 1, tx( &c ) );
    CHECK_EQ( c.n, 2 );
    CHECK_EQ( tcp_sender_consecutive_retransmissions( &s ), 2 );

    ack( &s, ISN + 1, 100 ); /* ack resets RTO and the counter */
    CHECK_EQ( tcp_sender_consecutive_retransmissions( &s ), 0 );
    CHECK( !s.timer_running );
    cap_clear( &c );
    tcp_sender_free( &s );
}

TEST( only_oldest_segment_is_retransmitted )
{
    tcp_sender s;
    capture c = { 0 };
    tcp_sender_init( &s, 4000, ISN, RTO );
    tcp_sender_push( &s, tx( &c ) );
    ack( &s, ISN + 1, 100 );
    write_str( &s, "abc" );
    tcp_sender_push( &s, tx( &c ) );
    write_str( &s, "def" );
    tcp_sender_push( &s, tx( &c ) );
    cap_clear( &c );

    tcp_sender_tick( &s, RTO, tx( &c ) );
    CHECK_EQ( c.n, 1 );
    CHECK_BYTES( c.msgs[0].payload.data, c.msgs[0].payload.len, "abc" );

    ack( &s, ISN + 4, 100 ); /* "abc" acked; timer restarts for "def" */
    CHECK_EQ( tcp_sender_sequence_numbers_in_flight( &s ), 3 );
    tcp_sender_tick( &s, RTO - 1, tx( &c ) );
    CHECK_EQ( c.n, 1 );
    tcp_sender_tick( &s, 1, tx( &c ) );
    CHECK_EQ( c.n, 2 );
    CHECK_BYTES( c.msgs[1].payload.data, c.msgs[1].payload.len, "def" );
    cap_clear( &c );
    tcp_sender_free( &s );
}

TEST( impossible_ackno_is_ignored )
{
    tcp_sender s;
    capture c = { 0 };
    tcp_sender_init( &s, 4000, ISN, RTO );
    tcp_sender_push( &s, tx( &c ) );
    ack( &s, ISN + 2, 1000 ); /* acks data we never sent */
    CHECK_EQ( tcp_sender_sequence_numbers_in_flight( &s ), 1 );
    cap_clear( &c );
    tcp_sender_free( &s );
}

TEST( zero_window_probe_without_backoff )
{
    tcp_sender s;
    capture c = { 0 };
    tcp_sender_init( &s, 4000, ISN, RTO );
    tcp_sender_push( &s, tx( &c ) );
    ack( &s, ISN + 1, 0 ); /* receiver has no room */
    write_str( &s, "abc" );
    cap_clear( &c );
    tcp_sender_push( &s, tx( &c ) );
    CHECK_EQ( c.n, 1 ); /* a one-byte probe */
    CHECK_EQ( c.msgs[0].payload.len, 1 );

    tcp_sender_tick( &s, RTO, tx( &c ) );
    CHECK_EQ( c.n, 2 ); /* probe resent... */
    CHECK_EQ( tcp_sender_consecutive_retransmissions( &s ), 0 );
    tcp_sender_tick( &s, RTO, tx( &c ) ); /* ...without doubling the RTO */
    CHECK_EQ( c.n, 3 );
    cap_clear( &c );
    tcp_sender_free( &s );
}

TEST( fin_waits_for_window )
{
    tcp_sender s;
    capture c = { 0 };
    tcp_sender_init( &s, 4000, ISN, RTO );
    tcp_sender_push( &s, tx( &c ) );
    ack( &s, ISN + 1, 3 );
    write_str( &s, "abc" );
    bs_close( tcp_sender_stream( &s ) );
    cap_clear( &c );
    tcp_sender_push( &s, tx( &c ) );
    CHECK_EQ( c.n, 1 );
    CHECK( !c.msgs[0].FIN ); /* window full: FIN must wait */
    ack( &s, ISN + 4, 3 );
    tcp_sender_push( &s, tx( &c ) );
    CHECK_EQ( c.n, 2 );
    CHECK( c.msgs[1].FIN );
    CHECK_EQ( c.msgs[1].payload.len, 0 );
    CHECK_EQ( c.msgs[1].seqno, ISN + 4 );
    cap_clear( &c );
    tcp_sender_free( &s );
}

TEST( error_sets_rst )
{
    tcp_sender s;
    capture c = { 0 };
    tcp_sender_init( &s, 4000, ISN, RTO );
    bs_set_error( tcp_sender_stream( &s ) );
    tcp_sender_message m = tcp_sender_make_empty_message( &s );
    CHECK( m.RST );
    tcp_sender_message_free( &m );

    const tcp_receiver_message rst = { .RST = true };
    tcp_sender_free( &s );
    tcp_sender_init( &s, 4000, ISN, RTO );
    tcp_sender_receive( &s, &rst );
    CHECK( bs_has_error( tcp_sender_stream( &s ) ) );
    cap_clear( &c );
    tcp_sender_free( &s );
}

int main( void )
{
    RUN( connect_sends_syn );
    RUN( syn_and_fin_together );
    RUN( payload_split_by_max_size_and_window );
    RUN( retransmit_with_backoff );
    RUN( only_oldest_segment_is_retransmitted );
    RUN( impossible_ackno_is_ignored );
    RUN( zero_window_probe_without_backoff );
    RUN( fin_waits_for_window );
    RUN( error_sets_rst );
    return test_summary( "test_tcp_sender" );
}
