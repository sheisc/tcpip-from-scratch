// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_peer.h"

#include <string.h>

void tcp_peer_init( tcp_peer* p, const tcp_config* cfg )
{
    memset( p, 0, sizeof *p );
    p->cfg = *cfg;
    tcp_sender_init( &p->sender, cfg->send_capacity, cfg->isn, cfg->rt_timeout );
    tcp_sender_set_congestion_control( &p->sender, !cfg->no_congestion_control );
    tcp_receiver_init( &p->receiver, cfg->recv_capacity );
    p->linger_after_streams_finish = true;
}

void tcp_peer_free( tcp_peer* p )
{
    tcp_sender_free( &p->sender );
    tcp_receiver_free( &p->receiver );
}

/* Bridge: the sender produces only the sender half; attach the receiver half and transmit. */
typedef struct
{
    tcp_peer* peer;
    tcp_transmit_fn transmit;
} send_ctx;

static void send_full( tcp_peer* p, const tcp_sender_message* sm, tcp_transmit_fn transmit )
{
    tcp_message msg;
    msg.sender = *sm; /* shallow copy: borrowed payload, not freed here */
    msg.receiver = tcp_receiver_send( &p->receiver );
    transmit.fn( transmit.ctx, &msg );
    p->need_send = false;
}

static void send_bridge( void* ctx, const tcp_sender_message* sm )
{
    send_ctx* c = ctx;
    send_full( c->peer, sm, c->transmit );
}

void tcp_peer_push( tcp_peer* p, tcp_transmit_fn transmit )
{
    send_ctx c = { p, transmit };
    tcp_sender_push( &p->sender, (tcp_sender_transmit_fn){ send_bridge, &c } );
}

void tcp_peer_tick( tcp_peer* p, uint64_t ms, tcp_transmit_fn transmit )
{
    p->cumulative_time += ms;
    send_ctx c = { p, transmit };
    tcp_sender_tick( &p->sender, ms, (tcp_sender_transmit_fn){ send_bridge, &c } );
}

bool tcp_peer_has_ackno( const tcp_peer* p )
{
    return tcp_receiver_send( &p->receiver ).has_ackno;
}

bool tcp_peer_active( const tcp_peer* p )
{
    const byte_stream* in = &p->receiver.reasm.output;
    const byte_stream* out = &p->sender.input;

    const bool any_errors = bs_has_error( in ) || bs_has_error( out );
    const bool sender_active = tcp_sender_sequence_numbers_in_flight( &p->sender ) || !bs_is_finished( out );
    const bool receiver_active = !bs_is_closed( in );
    const bool lingering
      = p->linger_after_streams_finish && p->cumulative_time < p->time_of_last_receipt + 10ULL * p->cfg.rt_timeout;

    return !any_errors && ( sender_active || receiver_active || lingering );
}

void tcp_peer_receive( tcp_peer* p, const tcp_message* msg, tcp_transmit_fn transmit )
{
    if ( !tcp_peer_active( p ) ) {
        return;
    }

    /* Record the time in case this peer has to linger after the streams finish. */
    p->time_of_last_receipt = p->cumulative_time;

    /* If the segment occupies sequence numbers, it must be acknowledged. */
    p->need_send |= tcp_sequence_length( &msg->sender ) > 0;

    /* A "keep-alive" (seqno one below our ackno) also gets a reply. */
    const tcp_receiver_message ours = tcp_receiver_send( &p->receiver );
    p->need_send |= ours.has_ackno && msg->sender.seqno + 1 == ours.ackno;

    tcp_receiver_receive( &p->receiver, &msg->sender ); /* data half */
    /* ack/window half; whether this segment carried data decides if it can be a duplicate ACK */
    tcp_sender_receive_ack( &p->sender, &msg->receiver, tcp_sequence_length( &msg->sender ) > 0 );

    tcp_peer_push( p, transmit );
    if ( p->need_send ) {
        tcp_sender_message empty = tcp_sender_make_empty_message( &p->sender );
        send_full( p, &empty, transmit );
        tcp_sender_message_free( &empty );
    }

    /* If the inbound stream finished before the outbound one, the other side does the lingering. */
    if ( bs_is_closed( tcp_peer_inbound( p ) ) && !bs_is_finished( tcp_peer_outbound( p ) ) ) {
        p->linger_after_streams_finish = false;
    }
}
