// SPDX-License-Identifier: GPL-2.0-only
/*
 * TCP adapter over a TAP device: TCP-in-IPv4-in-Ethernet, with real ARP.
 *
 * write: tcp_message -> IPv4 datagram -> tap_host (next hop, ARP, Ethernet) -> TAP fd
 * read:  TAP fd -> one Ethernet frame -> tap_host (MAC filter, ARP, ping) -> IPv4 -> tcp_message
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

static bool tap_read( tcp_adapter* a, tcp_message* msg )
{
    tap_adapter* t = (tap_adapter*)a;
    return tap_host_receive( &t->host, &t->dgram ) && tcp_unwrap_from_ip( &a->cfg, &t->dgram, msg );
}

static void tap_write( tcp_adapter* a, const tcp_message* msg )
{
    tap_adapter* t = (tap_adapter*)a;
    tcp_wrap_in_ip( &a->cfg, msg, &t->dgram );
    tap_host_send( &t->host, &t->dgram );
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
        .fd = t->host.fd, .read = tap_read, .write = tap_write, .tick = tap_tick, .destroy = tap_destroy
    };
    t->base.cfg.src_ip = ip;
    ipv4_datagram_init( &t->dgram );
    return &t->base;
}
