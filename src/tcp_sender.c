// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_sender.h"
#include "util.h"
#include "wrap32.h"

#include <stdlib.h>
#include <string.h>

void tcp_sender_init( tcp_sender* s, uint64_t capacity, uint32_t isn, uint64_t initial_rto_ms )
{
    memset( s, 0, sizeof *s );
    bs_init( &s->input, capacity );
    s->isn = isn;
    s->initial_rto_ms = initial_rto_ms;
    s->rto_ms = initial_rto_ms;
    s->window_size = 1;
    s->mss = TCP_MAX_PAYLOAD_SIZE;
    s->congestion_control = true;
    s->cwnd = TCP_INITIAL_CWND_SEGMENTS * s->mss;
    s->ssthresh = UINT64_MAX;
}

void tcp_sender_set_mss( tcp_sender* s, uint64_t mss )
{
    s->mss = MAX( MIN( mss, (uint64_t)TCP_ADVERTISED_MSS ), (uint64_t)64 );
    if ( s->next_seqno <= 1 ) { /* no data sent yet: the initial window counts in these segments */
        s->cwnd = TCP_INITIAL_CWND_SEGMENTS * s->mss;
    }
}

void tcp_sender_set_congestion_control( tcp_sender* s, bool enabled )
{
    s->congestion_control = enabled;
}

uint64_t tcp_sender_window( const tcp_sender* s )
{
    if ( s->window_size == 0 ) {
        return 1; /* probe a zero window */
    }
    return s->congestion_control ? MIN( (uint64_t)s->window_size, s->cwnd ) : s->window_size;
}

/* Loss: remember half of what was in flight as the new threshold. */
static void halve_ssthresh( tcp_sender* s )
{
    const uint64_t smss = s->mss;
    s->ssthresh = MAX( tcp_sender_sequence_numbers_in_flight( s ) / 2, 2 * smss );
}

void tcp_sender_free( tcp_sender* s )
{
    for ( size_t i = 0; i < s->out_len; ++i ) {
        tcp_sender_message_free( &s->outstanding[s->out_head + i] );
    }
    free( s->outstanding );
    bs_free( &s->input );
}

/* --- outstanding-segment queue --- */

static void outstanding_push( tcp_sender* s, tcp_sender_message* msg )
{
    if ( s->out_head + s->out_len == s->out_cap ) {
        if ( s->out_head > 0 ) { /* slide the live entries back to the front */
            memmove( s->outstanding, s->outstanding + s->out_head, s->out_len * sizeof *s->outstanding );
            s->out_head = 0;
        }
        if ( s->out_len == s->out_cap ) {
            s->out_cap = s->out_cap ? s->out_cap * 2 : 16;
            s->outstanding = xrealloc( s->outstanding, s->out_cap * sizeof *s->outstanding );
        }
    }
    s->outstanding[s->out_head + s->out_len] = *msg; /* take ownership of the payload */
    ++s->out_len;
    tcp_sender_message_init( msg );
}

static tcp_sender_message* outstanding_front( tcp_sender* s )
{
    return s->out_len ? &s->outstanding[s->out_head] : NULL;
}

static void outstanding_pop( tcp_sender* s )
{
    tcp_sender_message_free( &s->outstanding[s->out_head] );
    ++s->out_head;
    --s->out_len;
    if ( s->out_len == 0 ) {
        s->out_head = 0;
    }
}

/* --- public API --- */

uint64_t tcp_sender_sequence_numbers_in_flight( const tcp_sender* s )
{
    return s->next_seqno - s->acked_seqno;
}

uint64_t tcp_sender_consecutive_retransmissions( const tcp_sender* s )
{
    return s->consecutive_retx;
}

tcp_sender_message tcp_sender_make_empty_message( const tcp_sender* s )
{
    tcp_sender_message m;
    tcp_sender_message_init( &m );
    m.seqno = wrap32( s->next_seqno, s->isn );
    m.RST = bs_has_error( &s->input );
    return m;
}

void tcp_sender_push( tcp_sender* s, tcp_sender_transmit_fn transmit )
{
    /* a fast retransmit decided in receive() goes out first */
    if ( s->resend_front && outstanding_front( s ) ) {
        transmit.fn( transmit.ctx, outstanding_front( s ) );
        s->timer_ms = 0; /* give the resent segment a full RTO */
    }
    s->resend_front = false;

    const uint64_t window = tcp_sender_window( s ); /* flow and congestion control */
    byte_stream* in = &s->input;

    while ( !s->fin_sent && tcp_sender_sequence_numbers_in_flight( s ) < window ) {
        tcp_sender_message msg = tcp_sender_make_empty_message( s );
        uint64_t room = window - tcp_sender_sequence_numbers_in_flight( s );

        if ( !s->syn_sent ) {
            msg.SYN = true;
            s->syn_sent = true;
            --room;
        }

        /* payload: as much as fits in the window, up to the max segment size */
        uint64_t want = MIN( MIN( room, s->mss ), bs_bytes_buffered( in ) );
        bytes_reserve( &msg.payload, want );
        msg.payload.len = bs_read( in, msg.payload.data, want );
        room -= msg.payload.len;

        if ( bs_is_finished( in ) && room > 0 ) {
            msg.FIN = true;
            s->fin_sent = true;
        }

        if ( tcp_sequence_length( &msg ) == 0 ) {
            tcp_sender_message_free( &msg );
            break;
        }

        transmit.fn( transmit.ctx, &msg );
        s->next_seqno += tcp_sequence_length( &msg );
        outstanding_push( s, &msg );
        if ( !s->timer_running ) {
            s->timer_running = true;
            s->timer_ms = 0;
        }
    }
}

void tcp_sender_receive( tcp_sender* s, const tcp_receiver_message* msg )
{
    tcp_sender_receive_ack( s, msg, false );
}

void tcp_sender_receive_ack( tcp_sender* s, const tcp_receiver_message* msg, bool segment_had_data )
{
    const uint64_t smss = s->mss;
    if ( msg->RST ) {
        bs_set_error( &s->input );
        return;
    }
    const uint32_t previous_window = s->window_size;
    s->window_size = msg->window_size;

    if ( !msg->has_ackno ) {
        return;
    }
    const uint64_t ackno = unwrap32( msg->ackno, s->isn, s->next_seqno );
    if ( ackno > s->next_seqno ) {
        return; /* impossible ackno */
    }

    if ( ackno == s->acked_seqno ) {
        /* A duplicate ACK (RFC 5681): same ackno, data outstanding, no data in the segment,
         * same window. The receiver got something out of order: a segment may be lost. */
        if ( s->congestion_control && s->out_len > 0 && !segment_had_data && msg->window_size == previous_window ) {
            ++s->dup_acks;
            if ( s->dup_acks == 3 && !s->in_recovery ) {
                halve_ssthresh( s ); /* fast retransmit, then fast recovery */
                s->cwnd = s->ssthresh + 3 * smss;
                s->in_recovery = true;
                s->resend_front = true;
                ++s->fast_retransmits;
            } else if ( s->in_recovery ) {
                s->cwnd += smss; /* each dup ACK means a segment left the network */
            }
        }
        return;
    }
    if ( ackno < s->acked_seqno ) {
        return; /* old ACK */
    }

    /* new data acknowledged: grow the congestion window */
    /* data acknowledged; the SYN takes a sequence number but isn't data, so it doesn't count */
    const uint64_t newly_acked = ackno - s->acked_seqno - ( s->acked_seqno == 0 ? 1 : 0 );
    if ( s->congestion_control ) {
        if ( s->in_recovery ) {
            s->cwnd = s->ssthresh; /* leave fast recovery: deflate the window */
            s->in_recovery = false;
        } else if ( s->cwnd < s->ssthresh ) {
            s->cwnd += MIN( newly_acked, smss ); /* slow start */
        } else {
            s->cwnd += MAX( smss * smss / s->cwnd, 1 ); /* congestion avoidance */
        }
    }
    s->dup_acks = 0;

    bool acked_segment = false;
    tcp_sender_message* front;
    while ( ( front = outstanding_front( s ) ) != NULL ) {
        const uint64_t seg_end = unwrap32( front->seqno, s->isn, s->next_seqno ) + tcp_sequence_length( front );
        if ( seg_end > ackno ) {
            break;
        }
        outstanding_pop( s );
        acked_segment = true;
    }
    s->acked_seqno = ackno;

    if ( acked_segment ) {
        s->rto_ms = s->initial_rto_ms;
        s->consecutive_retx = 0;
        s->timer_ms = 0;
        s->timer_running = s->out_len > 0;
    }
}

void tcp_sender_tick( tcp_sender* s, uint64_t ms_since_last_tick, tcp_sender_transmit_fn transmit )
{
    if ( !s->timer_running ) {
        return;
    }
    s->timer_ms += ms_since_last_tick;
    tcp_sender_message* front = outstanding_front( s );
    if ( s->timer_ms < s->rto_ms || front == NULL ) {
        return;
    }

    transmit.fn( transmit.ctx, front );
    if ( s->window_size > 0 ) { /* don't back off when merely probing a zero window */
        if ( s->congestion_control ) {
            /* a timeout is the strongest sign of congestion: start over from 1 segment
             * (the threshold is set only for the first timeout of this segment) */
            if ( s->consecutive_retx == 0 ) {
                halve_ssthresh( s );
            }
            s->cwnd = s->mss;
            s->dup_acks = 0;
            s->in_recovery = false;
            ++s->timeouts;
        }
        ++s->consecutive_retx;
        s->rto_ms *= 2;
    }
    s->timer_ms = 0;
}
