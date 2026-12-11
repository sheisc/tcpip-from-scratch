/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * TCPSender: reads from the outbound ByteStream, cuts it into segments that fit the
 * receiver's window, and retransmits the oldest unacknowledged segment when the
 * retransmission timer expires (with exponential backoff).
 */

#include "byte_stream.h"
#include "tcp_message.h"

typedef struct
{
    byte_stream input;
    uint32_t isn;
    uint64_t initial_rto_ms;

    uint64_t rto_ms;   /* current retransmission timeout */
    uint64_t timer_ms; /* time elapsed on the running timer */
    bool timer_running;
    uint64_t consecutive_retx; /* consecutive retransmissions of the oldest segment */
    uint64_t next_seqno;       /* absolute seqno of the next byte to send */
    uint64_t acked_seqno;      /* highest absolute ackno received */
    uint16_t window_size;      /* receiver's advertised window (starts at 1) */
    bool syn_sent;
    bool fin_sent;

    /* Segments sent but not yet fully acknowledged (a FIFO queue). */
    tcp_sender_message* outstanding;
    size_t out_head;
    size_t out_len;
    size_t out_cap;
} tcp_sender;

void tcp_sender_init( tcp_sender* s, uint64_t capacity, uint32_t isn, uint64_t initial_rto_ms );
void tcp_sender_free( tcp_sender* s );

/* Send as many new segments as the window allows. */
void tcp_sender_push( tcp_sender* s, tcp_sender_transmit_fn transmit );
/* Process an ackno + window from the peer's receiver. */
void tcp_sender_receive( tcp_sender* s, const tcp_receiver_message* msg );
/* Time has passed; maybe retransmit. */
void tcp_sender_tick( tcp_sender* s, uint64_t ms_since_last_tick, tcp_sender_transmit_fn transmit );
/* A zero-length segment with the right seqno (for pure ACKs). Caller frees it. */
tcp_sender_message tcp_sender_make_empty_message( const tcp_sender* s );

uint64_t tcp_sender_sequence_numbers_in_flight( const tcp_sender* s );
uint64_t tcp_sender_consecutive_retransmissions( const tcp_sender* s );

/* The outbound byte stream (the application writes into this). */
static inline byte_stream* tcp_sender_stream( tcp_sender* s )
{
    return &s->input;
}
