/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * TCPPeer: one endpoint of a TCP connection = a TCPSender + a TCPReceiver.
 * Every outgoing segment carries the sender's data and the receiver's ackno/window;
 * every incoming segment is split between the two.
 */

#include "tcp_receiver.h"
#include "tcp_sender.h"

typedef struct
{
    tcp_config cfg;
    tcp_sender sender;
    tcp_receiver receiver;
    bool need_send;
    bool linger_after_streams_finish;

    /* TCP options negotiated in the SYNs (RFC 7323 window scaling, RFC 9293 MSS) */
    uint8_t our_wscale;  /* shift we announce: our window on the wire = window >> our_wscale */
    uint8_t peer_wscale; /* shift the peer announced */
    bool syn_received;   /* we have seen the peer's SYN */
    bool peer_offered_wscale;
    bool wscale_on; /* both SYNs carried the option: windows are scaled from now on */
    uint64_t cumulative_time;
    uint64_t time_of_last_receipt;
} tcp_peer;

void tcp_peer_init( tcp_peer* p, const tcp_config* cfg );
void tcp_peer_free( tcp_peer* p );

/* Send whatever the outbound stream and window allow. */
void tcp_peer_push( tcp_peer* p, tcp_transmit_fn transmit );
/* Time has passed. */
void tcp_peer_tick( tcp_peer* p, uint64_t ms, tcp_transmit_fn transmit );
/* A segment arrived from the other end. */
void tcp_peer_receive( tcp_peer* p, const tcp_message* msg, tcp_transmit_fn transmit );

/* Is the connection still alive (or lingering to make sure the other side got our last ACK)? */
bool tcp_peer_active( const tcp_peer* p );
bool tcp_peer_has_ackno( const tcp_peer* p );

static inline byte_stream* tcp_peer_outbound( tcp_peer* p )
{
    return tcp_sender_stream( &p->sender );
}

static inline byte_stream* tcp_peer_inbound( tcp_peer* p )
{
    return tcp_receiver_stream( &p->receiver );
}
