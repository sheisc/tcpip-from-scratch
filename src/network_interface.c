// SPDX-License-Identifier: GPL-2.0-only
#include "network_interface.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void nic_init( network_interface* n,
               const char* name,
               nic_output_port port,
               const ethernet_address* eth,
               uint32_t ip )
{
    memset( n, 0, sizeof *n );
    snprintf( n->name, sizeof n->name, "%s", name );
    n->port = port;
    n->ethernet_address = *eth;
    n->ip_address = ip;
    fprintf( stderr,
             "DEBUG: Network interface has Ethernet address %s and IP address %s\n",
             ethernet_address_to_string( eth ),
             ip_to_string( ip ) );
}

static void free_pending( arp_pending* p )
{
    for ( size_t i = 0; i < p->count; ++i ) {
        ipv4_datagram_free( &p->datagrams[i] );
    }
    free( p->datagrams );
}

void nic_free( network_interface* n )
{
    for ( size_t i = 0; i < n->pending_len; ++i ) {
        free_pending( &n->pending[i] );
    }
    for ( size_t i = 0; i < n->rx_len; ++i ) {
        ipv4_datagram_free( &n->received[n->rx_head + i] );
    }
    free( n->cache );
    free( n->pending );
    free( n->received );
}

/* --- sending helpers --- */

static void transmit( const network_interface* n, const ethernet_frame* f )
{
    n->port.transmit( n->port.ctx, n, f );
}

static void send_ipv4( const network_interface* n, const ipv4_datagram* d, const ethernet_address* dst )
{
    ethernet_frame f;
    ethernet_frame_init( &f );
    f.header = (ethernet_header){ .dst = *dst, .src = n->ethernet_address, .type = ETHERTYPE_IPV4 };
    ipv4_datagram_serialize( d, &f.payload );
    transmit( n, &f );
    ethernet_frame_free( &f );
}

static void send_arp( const network_interface* n, uint16_t opcode, const ethernet_address* dst, uint32_t target_ip )
{
    arp_message m = arp_message_make( opcode );
    m.sender_ethernet_address = n->ethernet_address;
    m.sender_ip_address = n->ip_address;
    if ( opcode == ARP_OPCODE_REPLY ) {
        m.target_ethernet_address = *dst; /* in a request the target's Ethernet address is unknown (zero) */
    }
    m.target_ip_address = target_ip;

    ethernet_frame f;
    ethernet_frame_init( &f );
    f.header = (ethernet_header){ .dst = *dst, .src = n->ethernet_address, .type = ETHERTYPE_ARP };
    arp_message_serialize( &m, &f.payload );
    transmit( n, &f );
    ethernet_frame_free( &f );
}

/* --- small tables (linear scans: the tables are tiny) --- */

static arp_entry* cache_find( network_interface* n, uint32_t ip )
{
    for ( size_t i = 0; i < n->cache_len; ++i ) {
        if ( n->cache[i].ip == ip ) {
            return &n->cache[i];
        }
    }
    return NULL;
}

static void cache_learn( network_interface* n, uint32_t ip, const ethernet_address* eth )
{
    arp_entry* e = cache_find( n, ip );
    if ( !e ) {
        if ( n->cache_len == n->cache_cap ) {
            n->cache_cap = n->cache_cap ? 2 * n->cache_cap : 8;
            n->cache = xrealloc( n->cache, n->cache_cap * sizeof *n->cache );
        }
        e = &n->cache[n->cache_len++];
        e->ip = ip;
    }
    e->eth = *eth;
    e->learned_at_ms = n->now_ms;
}

static arp_pending* pending_find( network_interface* n, uint32_t ip )
{
    for ( size_t i = 0; i < n->pending_len; ++i ) {
        if ( n->pending[i].ip == ip ) {
            return &n->pending[i];
        }
    }
    return NULL;
}

static void pending_remove( network_interface* n, arp_pending* p )
{
    free_pending( p );
    *p = n->pending[--n->pending_len]; /* order doesn't matter */
}

/* --- public API --- */

void nic_send_datagram( network_interface* n, ipv4_datagram* dgram, uint32_t next_hop )
{
    const arp_entry* e = cache_find( n, next_hop );
    if ( e ) {
        send_ipv4( n, dgram, &e->eth );
        ipv4_datagram_free( dgram );
        return;
    }

    arp_pending* p = pending_find( n, next_hop );
    if ( !p ) {
        if ( n->pending_len == n->pending_cap ) {
            n->pending_cap = n->pending_cap ? 2 * n->pending_cap : 8;
            n->pending = xrealloc( n->pending, n->pending_cap * sizeof *n->pending );
        }
        p = &n->pending[n->pending_len++];
        *p = (arp_pending){ .ip = next_hop, .sent_at_ms = n->now_ms };
        send_arp( n, ARP_OPCODE_REQUEST, &ETHERNET_BROADCAST, next_hop ); /* only one request per 5 s */
    }
    p->datagrams = xrealloc( p->datagrams, ( p->count + 1 ) * sizeof *p->datagrams );
    p->datagrams[p->count++] = *dgram; /* take ownership */
    ipv4_datagram_init( dgram );
}

static void push_received( network_interface* n, ipv4_datagram* d )
{
    if ( n->rx_head + n->rx_len == n->rx_cap ) {
        if ( n->rx_head > 0 ) {
            memmove( n->received, n->received + n->rx_head, n->rx_len * sizeof *n->received );
            n->rx_head = 0;
        }
        if ( n->rx_len == n->rx_cap ) {
            n->rx_cap = n->rx_cap ? 2 * n->rx_cap : 8;
            n->received = xrealloc( n->received, n->rx_cap * sizeof *n->received );
        }
    }
    n->received[n->rx_head + n->rx_len++] = *d;
    ipv4_datagram_init( d );
}

void nic_send_datagram_to( network_interface* n, ipv4_datagram* dgram, const ethernet_address* dst )
{
    send_ipv4( n, dgram, dst );
    ipv4_datagram_free( dgram );
}

static int mcast_find( const network_interface* n, const ethernet_address* mac )
{
    for ( size_t i = 0; i < n->mcast_len; ++i ) {
        if ( ethernet_address_equal( &n->mcast[i], mac ) ) {
            return (int)i;
        }
    }
    return -1;
}

void nic_join_multicast( network_interface* n, const ethernet_address* mac )
{
    const int i = mcast_find( n, mac );
    if ( i >= 0 ) {
        ++n->mcast_refs[i];
    } else if ( n->mcast_len < sizeof n->mcast / sizeof n->mcast[0] ) {
        n->mcast[n->mcast_len] = *mac;
        n->mcast_refs[n->mcast_len++] = 1;
    }
}

void nic_leave_multicast( network_interface* n, const ethernet_address* mac )
{
    const int i = mcast_find( n, mac );
    if ( i >= 0 && --n->mcast_refs[i] == 0 ) {
        n->mcast[i] = n->mcast[n->mcast_len - 1];
        n->mcast_refs[i] = n->mcast_refs[n->mcast_len - 1];
        --n->mcast_len;
    }
}

bool nic_accepts( const network_interface* n, const ethernet_address* dst )
{
    return ethernet_address_equal( dst, &n->ethernet_address ) || ethernet_address_equal( dst, &ETHERNET_BROADCAST )
           || mcast_find( n, dst ) >= 0;
}

void nic_recv_frame( network_interface* n, const ethernet_frame* frame )
{
    if ( !nic_accepts( n, &frame->header.dst ) ) {
        return; /* not for us */
    }

    if ( frame->header.type == ETHERTYPE_IPV4 ) {
        ipv4_datagram d;
        ipv4_datagram_init( &d );
        if ( ipv4_datagram_parse( &d, frame->payload.data, frame->payload.len ) ) {
            push_received( n, &d );
        }
        ipv4_datagram_free( &d );
        return;
    }

    if ( frame->header.type != ETHERTYPE_ARP ) {
        return;
    }
    arp_message m;
    if ( !arp_message_parse( &m, frame->payload.data, frame->payload.len ) ) {
        return;
    }

    /* Learn the sender's mapping from any ARP message, then flush datagrams waiting for it. */
    cache_learn( n, m.sender_ip_address, &m.sender_ethernet_address );
    arp_pending* p = pending_find( n, m.sender_ip_address );
    if ( p ) {
        for ( size_t i = 0; i < p->count; ++i ) {
            send_ipv4( n, &p->datagrams[i], &m.sender_ethernet_address );
        }
        pending_remove( n, p );
    }

    if ( m.opcode == ARP_OPCODE_REQUEST && m.target_ip_address == n->ip_address ) {
        send_arp( n, ARP_OPCODE_REPLY, &m.sender_ethernet_address, m.sender_ip_address );
    }
}

void nic_tick( network_interface* n, uint64_t ms_since_last_tick )
{
    n->now_ms += ms_since_last_tick;

    for ( size_t i = 0; i < n->cache_len; ) {
        if ( n->now_ms - n->cache[i].learned_at_ms >= ARP_ENTRY_TTL_MS ) {
            n->cache[i] = n->cache[--n->cache_len];
        } else {
            ++i;
        }
    }
    /* Give up on unanswered requests (dropping their datagrams) so a new request can be sent later. */
    for ( size_t i = 0; i < n->pending_len; ) {
        if ( n->now_ms - n->pending[i].sent_at_ms >= ARP_REQUEST_TTL_MS ) {
            pending_remove( n, &n->pending[i] );
        } else {
            ++i;
        }
    }
}

bool nic_pop_received( network_interface* n, ipv4_datagram* out )
{
    if ( n->rx_len == 0 ) {
        return false;
    }
    ipv4_datagram_free( out );
    *out = n->received[n->rx_head];
    ++n->rx_head;
    if ( --n->rx_len == 0 ) {
        n->rx_head = 0;
    }
    return true;
}

size_t nic_received_count( const network_interface* n )
{
    return n->rx_len;
}
