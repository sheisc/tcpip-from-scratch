// SPDX-License-Identifier: GPL-2.0-only
/*
 * TCP adapter over a TAP device: TCP-in-IPv4-in-Ethernet, with real ARP.
 *
 * write: tcp_message -> IPv4 datagram -> tap_host (next hop, ARP, Ethernet) -> TAP fd
 * read:  TAP fd -> one Ethernet frame -> tap_host (MAC filter, ARP, ping) -> IPv4 -> tcp_message
 *
 * Segments to 127.0.0.0/8 or to our own IP never reach the fd: tap_host loops them back.
 */

#include "tap_host.h"
#include "tcp_adapter.h"
#include "util.h"

#include <stdlib.h>

typedef struct
{
    tcp_adapter base; /* must be first */
    tap_host host;
    ipv4_datagram dgram;
} tap_adapter;

/*
 * A segment we sent to ourselves that our one connection doesn't take (e.g. a SYN to a port
 * nobody listens on): this process is the only TCP on that host, so the port is closed.
 * Answer with an RST, as Linux does, and the connect fails at once ("connection refused").
 * Segments from the link are left alone, as before.
 */
static void reset_if_looped_back( tap_adapter* t, const ipv4_datagram* d )
{
    const bool looped = ip_is_loopback( d->header.dst ) || d->header.src == t->host.ip; /* see tap_host */
    if ( !looped || d->header.proto != IPV4_PROTO_TCP ) {
        return;
    }
    tcp_segment seg = { 0 };
    tcp_message_init( &seg.message );
    if ( tcp_segment_parse( &seg, d->payload.data, d->payload.len, ipv4_pseudo_checksum( &d->header ) )
         && !seg.message.sender.RST ) {
        ipv4_datagram rst;
        ipv4_datagram_init( &rst );
        tcp_make_reset( d, &seg, &rst );
        tap_host_send( &t->host, &rst );
        ipv4_datagram_free( &rst );
    }
    tcp_message_free( &seg.message );
}

static bool tap_read( tcp_adapter* a, tcp_message* msg )
{
    tap_adapter* t = (tap_adapter*)a;
    if ( !tap_host_receive( &t->host, &t->dgram ) ) {
        return false;
    }
    if ( tcp_unwrap_from_ip( &a->cfg, &t->dgram, msg ) ) {
        return true;
    }
    reset_if_looped_back( t, &t->dgram );
    return false;
}

static void tap_write( tcp_adapter* a, const tcp_message* msg )
{
    tap_adapter* t = (tap_adapter*)a;
    if ( ip_is_loopback( a->cfg.dst_ip ) ) {
        a->cfg.src_ip = IP_LOOPBACK; /* to localhost from 127.0.0.1, as Linux does */
    }
    tcp_wrap_in_ip( &a->cfg, msg, &t->dgram );
    tap_host_send( &t->host, &t->dgram );
}

static bool tap_pending( const tcp_adapter* a )
{
    return tap_host_pending( &( (const tap_adapter*)a )->host );
}

static void tap_tick( tcp_adapter* a, uint64_t ms )
{
    (void)ms; /* tap_host keeps its own clock */
    tap_host_tick( &( (tap_adapter*)a )->host );
}

static void tap_destroy( tcp_adapter* a )
{
    tap_adapter* t = (tap_adapter*)a;
    tap_host_close( &t->host );
    ipv4_datagram_free( &t->dgram );
    free( t );
}

tcp_adapter* tap_adapter_new( const char* dev, uint32_t ip, uint8_t prefix_len, uint32_t gateway )
{
    tap_adapter* t = xcalloc( 1, sizeof *t );
    tap_host_open( &t->host, dev, ip, prefix_len, gateway );
    t->base = (tcp_adapter){
        .fd = t->host.fd,
        .read = tap_read,
        .write = tap_write,
        .tick = tap_tick,
        .pending = tap_pending,
        .destroy = tap_destroy,
    };
    t->base.cfg.src_ip = ip;
    ipv4_datagram_init( &t->dgram );
    return &t->base;
}
