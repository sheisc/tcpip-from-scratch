// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_receiver.h"
#include "util.h"
#include "wrap32.h"

void tcp_receiver_init( tcp_receiver* r, uint64_t capacity )
{
    reassembler_init( &r->reasm, capacity );
    r->has_isn = false;
    r->isn = 0;
}

void tcp_receiver_free( tcp_receiver* r )
{
    reassembler_free( &r->reasm );
}

void tcp_receiver_receive( tcp_receiver* r, const tcp_sender_message* msg )
{
    byte_stream* out = &r->reasm.output;

    if ( msg->RST ) {
        bs_set_error( out );
        return;
    }
    if ( msg->SYN ) {
        r->has_isn = true;
        r->isn = msg->seqno;
    }
    if ( !r->has_isn ) {
        return; /* nothing is acceptable before the SYN */
    }

    /* Absolute seqno of the next byte we expect: stream index + 1 (for the SYN). */
    const uint64_t checkpoint = bs_bytes_pushed( out ) + 1;
    const uint64_t abs_seqno = unwrap32( msg->seqno, r->isn, checkpoint );

    /* A non-SYN segment whose seqno is the ISN itself would map to stream index -1: invalid. */
    if ( !msg->SYN && abs_seqno == 0 ) {
        return;
    }
    const uint64_t stream_index = abs_seqno + ( msg->SYN ? 1 : 0 ) - 1;
    reassembler_insert( &r->reasm, stream_index, msg->payload.data, msg->payload.len, msg->FIN );
}

tcp_receiver_message tcp_receiver_send( const tcp_receiver* r )
{
    const byte_stream* out = &r->reasm.output;
    tcp_receiver_message m = { 0 };

    m.window_size = (uint32_t)MIN( bs_available_capacity( out ), TCP_MAX_WINDOW ); /* tcp_peer scales it */
    m.RST = bs_has_error( out );
    if ( r->has_isn ) {
        /* +1 for the SYN, +1 more once the FIN has been reassembled */
        const uint64_t abs_ackno = bs_bytes_pushed( out ) + 1 + ( bs_is_closed( out ) ? 1 : 0 );
        m.has_ackno = true;
        m.ackno = wrap32( abs_ackno, r->isn );
    }
    return m;
}
