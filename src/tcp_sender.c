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
    /* Treat a zero window as one, so we keep probing the receiver. */
    const uint64_t window = MAX( s->window_size, 1 );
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
        uint64_t want = MIN( MIN( room, (uint64_t)TCP_MAX_PAYLOAD_SIZE ), bs_bytes_buffered( in ) );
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
    if ( msg->RST ) {
        bs_set_error( &s->input );
        return;
    }
    s->window_size = msg->window_size;

    if ( !msg->has_ackno ) {
        return;
    }
    const uint64_t ackno = unwrap32( msg->ackno, s->isn, s->next_seqno );
    if ( ackno > s->next_seqno || ackno <= s->acked_seqno ) {
        return; /* impossible ackno, or nothing new acknowledged */
    }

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
        ++s->consecutive_retx;
        s->rto_ms *= 2;
    }
    s->timer_ms = 0;
}
