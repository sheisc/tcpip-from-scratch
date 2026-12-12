/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * TCPSender: reads from the outbound ByteStream, cuts it into segments that fit the
 * receiver's window, and retransmits the oldest unacknowledged segment when the
 * retransmission timer expires (with exponential backoff).
 *
 * Congestion control (RFC 5681, "Reno"): besides the receiver's window (flow control:
 * don't overflow the receiver) the sender keeps a congestion window, cwnd (don't
 * overflow the network). At most min(receiver window, cwnd) is in flight.
 *
 *   slow start            cwnd < ssthresh: cwnd += 1 segment per ACK (doubles per round trip)
 *   congestion avoidance  cwnd >= ssthresh: cwnd += ~1 segment per round trip
 *   3 duplicate ACKs      fast retransmit of the missing segment; ssthresh = flight / 2;
 *                         fast recovery: cwnd = ssthresh + 3 segments, +1 per further dup ACK,
 *                         back to ssthresh when new data is acknowledged
 *   timeout               ssthresh = flight / 2; cwnd = 1 segment (slow start again)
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
    uint32_t window_size;      /* receiver's advertised window in bytes (starts at 1) */
    uint64_t mss;              /* largest payload per segment (the peer's MSS) */
    bool syn_sent;
    bool fin_sent;

    /* congestion control (all in sequence numbers, i.e. bytes) */
    bool congestion_control;             /* false: send whatever the receiver's window allows */
    uint64_t cwnd;                       /* congestion window */
    uint64_t ssthresh;                   /* slow-start threshold (UINT64_MAX until the first loss) */
    unsigned dup_acks;                   /* consecutive duplicate ACKs */
    bool in_recovery;                    /* in fast recovery (after a fast retransmit) */
    bool resend_front;                   /* fast retransmit: push() resends the oldest segment first */
    uint64_t fast_retransmits, timeouts; /* statistics */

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
/* The same, saying whether the segment that carried it also carried data (or SYN/FIN):
 * only segments without data can be duplicate ACKs (RFC 5681). tcp_sender_receive()
 * assumes no data. */
void tcp_sender_receive_ack( tcp_sender* s, const tcp_receiver_message* msg, bool segment_had_data );
/* Time has passed; maybe retransmit. */
void tcp_sender_tick( tcp_sender* s, uint64_t ms_since_last_tick, tcp_sender_transmit_fn transmit );
/* A zero-length segment with the right seqno (for pure ACKs). Caller frees it. */
tcp_sender_message tcp_sender_make_empty_message( const tcp_sender* s );

uint64_t tcp_sender_sequence_numbers_in_flight( const tcp_sender* s );
uint64_t tcp_sender_consecutive_retransmissions( const tcp_sender* s );

/* The peer's maximum segment size, from its SYN (or TCP_DEFAULT_MSS if it sent none). */
void tcp_sender_set_mss( tcp_sender* s, uint64_t mss );

/* Turn congestion control off (send up to the receiver's window) or on (the default). */
void tcp_sender_set_congestion_control( tcp_sender* s, bool enabled );
/* How much may be in flight right now: min(receiver window, cwnd), or 1 to probe a zero window. */
uint64_t tcp_sender_window( const tcp_sender* s );

/* The outbound byte stream (the application writes into this). */
static inline byte_stream* tcp_sender_stream( tcp_sender* s )
{
    return &s->input;
}
