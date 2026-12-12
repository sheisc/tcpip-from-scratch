/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/* The two halves of every TCP segment, as seen by the TCP state machines (no ports or checksum). */

#include "bytes.h"

#include <stdbool.h>
#include <stdint.h>

#define TCP_DEFAULT_CAPACITY 262144 /* 256 KiB per stream (with window scaling) */
#define TCP_MAX_PAYLOAD_SIZE 1000   /* conservative max payload size for the real Internet */
#define TCP_TIMEOUT_DFLT 1000       /* initial retransmission timeout (ms) */
#define TCP_MAX_RETX_ATTEMPTS 8     /* give up after this many consecutive retransmissions */
#define TCP_INITIAL_CWND_SEGMENTS 10
#define TCP_ADVERTISED_MSS 1460                      /* MSS we announce: Ethernet MTU 1500 - 20 (IP) - 20 (TCP) */
#define TCP_DEFAULT_MSS 536                          /* what to assume when the peer announces none (RFC 9293) */
#define TCP_MAX_WSCALE 14                            /* largest window-scale shift (RFC 7323) */
#define TCP_MAX_WINDOW ( 65535UL << TCP_MAX_WSCALE ) /* initial congestion window (RFC 6928, as Linux) */

/* Sent from a TCPSender to the peer's TCPReceiver. */
typedef struct
{
    uint32_t seqno; /* seqno of the SYN if set, else of the first payload byte */
    bool SYN;
    bytes payload; /* owned */
    bool FIN;
    bool RST;

    /* TCP options, sent only on SYN segments (tcp_peer fills them in) */
    uint16_t opt_mss;    /* maximum segment size we can receive; 0 = no MSS option */
    bool opt_has_wscale; /* window-scale option present */
    uint8_t opt_wscale;  /* its shift count */
} tcp_sender_message;

/* Sent from a TCPReceiver to the peer's TCPSender. */
typedef struct
{
    bool has_ackno; /* false until the ISN (SYN) has been received */
    uint32_t ackno;
    uint32_t window_size; /* bytes; on the wire a 16-bit field, scaled by tcp_peer (RFC 7323) */
    bool RST;
} tcp_receiver_message;

/* A full TCP message: both halves together (what one segment carries). */
typedef struct
{
    tcp_sender_message sender;
    tcp_receiver_message receiver;
} tcp_message;

static inline uint64_t tcp_sequence_length( const tcp_sender_message* m )
{
    return (uint64_t)m->SYN + m->payload.len + (uint64_t)m->FIN;
}

void tcp_sender_message_init( tcp_sender_message* m );
void tcp_sender_message_free( tcp_sender_message* m );
void tcp_sender_message_copy( tcp_sender_message* dst, const tcp_sender_message* src );
void tcp_message_init( tcp_message* m );
void tcp_message_free( tcp_message* m );

/* Callback used by the state machines to send a message. The callee must not keep the pointer. */
typedef struct
{
    void ( *fn )( void* ctx, const tcp_message* msg );
    void* ctx;
} tcp_transmit_fn;

/* Callback used by the TCPSender alone (it only produces the sender half). */
typedef struct
{
    void ( *fn )( void* ctx, const tcp_sender_message* msg );
    void* ctx;
} tcp_sender_transmit_fn;

typedef struct
{
    uint16_t rt_timeout;        /* initial RTO (ms) */
    uint64_t recv_capacity;     /* bytes */
    uint64_t send_capacity;     /* bytes */
    uint32_t isn;               /* initial sequence number */
    bool no_congestion_control; /* true: send whatever the receiver's window allows */
    bool no_window_scaling;     /* true: never offer the window-scale option */
} tcp_config;

tcp_config tcp_config_default( void );
