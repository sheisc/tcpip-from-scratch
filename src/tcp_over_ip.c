// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_adapter.h"
#include "tcp_segment.h"
#include "util.h"

#include <stdio.h>

void tcp_wrap_in_ip( const tcp_ip_config* cfg, const tcp_message* msg, ipv4_datagram* d )
{
    tcp_segment seg = { .message = *msg, .src_port = cfg->src_port, .dst_port = cfg->dst_port };

    d->header = ipv4_header_default();
    d->header.src = cfg->src_ip;
    d->header.dst = cfg->dst_ip;
    d->header.len = (uint16_t)( IPV4_HEADER_LENGTH + TCP_HEADER_LENGTH + tcp_segment_options_length( &seg )
                                + msg->sender.payload.len );

    /* The TCP checksum also covers a "pseudo-header" built from the IP header. */
    tcp_segment_compute_checksum( &seg, ipv4_pseudo_checksum( &d->header ) );
    ipv4_compute_checksum( &d->header );

    bytes_clear( &d->payload );
    tcp_segment_serialize( &seg, &d->payload );
}

void tcp_make_reset( const ipv4_datagram* d, const tcp_segment* seg, ipv4_datagram* out )
{
    const tcp_ip_config cfg = { d->header.dst, seg->dst_port, d->header.src, seg->src_port, false };
    tcp_message r;
    tcp_message_init( &r );
    r.sender.RST = true;
    if ( seg->message.receiver.has_ackno ) {
        r.sender.seqno = seg->message.receiver.ackno; /* <SEQ=SEG.ACK><CTL=RST> */
    } else {
        r.receiver.has_ackno = true; /* <SEQ=0><ACK=SEG.SEQ+SEG.LEN><CTL=RST,ACK> */
        r.receiver.ackno = seg->message.sender.seqno + (uint32_t)tcp_sequence_length( &seg->message.sender );
    }
    tcp_wrap_in_ip( &cfg, &r, out );
    tcp_message_free( &r );
}

bool tcp_unwrap_from_ip( tcp_ip_config* cfg, const ipv4_datagram* d, tcp_message* msg )
{
    /* is the datagram for us, and from our peer? (a listener accepts any address) */
    if ( !cfg->listening && ( d->header.dst != cfg->src_ip || d->header.src != cfg->dst_ip ) ) {
        return false;
    }
    if ( d->header.proto != IPV4_PROTO_TCP ) {
        return false;
    }

    tcp_segment seg = { .message = *msg }; /* reuse msg's payload buffer */
    const bool ok = tcp_segment_parse( &seg, d->payload.data, d->payload.len, ipv4_pseudo_checksum( &d->header ) );
    *msg = seg.message; /* hand the (possibly reallocated) buffer back */
    if ( !ok || seg.dst_port != cfg->src_port ) {
        return false;
    }

    if ( cfg->listening ) {
        if ( !msg->sender.SYN || msg->sender.RST ) {
            return false;
        }
        /* lock onto this peer; reply from the address it contacted */
        cfg->src_ip = d->header.dst;
        cfg->dst_ip = d->header.src;
        cfg->dst_port = seg.src_port;
        cfg->listening = false;
    }
    return seg.src_port == cfg->dst_port;
}
