/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * TCPReceiver: turns incoming TCPSenderMessages into stream bytes (through the Reassembler)
 * and reports back an ackno + window size (as a TCPReceiverMessage).
 */

#include "reassembler.h"
#include "tcp_message.h"

typedef struct
{
    reassembler reasm;
    bool has_isn;
    uint32_t isn;
} tcp_receiver;

void tcp_receiver_init( tcp_receiver* r, uint64_t capacity );
void tcp_receiver_free( tcp_receiver* r );

void tcp_receiver_receive( tcp_receiver* r, const tcp_sender_message* msg );
tcp_receiver_message tcp_receiver_send( const tcp_receiver* r );

/* The reassembled, inbound byte stream (read the application's data from here). */
static inline byte_stream* tcp_receiver_stream( tcp_receiver* r )
{
    return &r->reasm.output;
}
