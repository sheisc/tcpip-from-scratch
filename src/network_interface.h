/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * NetworkInterface: connects IP (network layer) with Ethernet (link layer).
 *
 * Outgoing: wraps IPv4 datagrams in Ethernet frames, using ARP to find the next hop's
 * Ethernet address (queuing datagrams while waiting for the reply).
 * Incoming: accepts frames addressed to us (or broadcast); IPv4 datagrams are queued for
 * the caller, ARP messages are learned from (and requests for our IP are answered).
 */

#include "ethernet.h"
#include "ipv4.h"

#include <stddef.h>

#define ARP_ENTRY_TTL_MS 30000  /* how long a learned mapping is remembered */
#define ARP_REQUEST_TTL_MS 5000 /* how long to wait for a reply before giving up */

struct network_interface;

/* Where frames go out (the "physical output port"). */
typedef struct
{
    void ( *transmit )( void* ctx, const struct network_interface* iface, const ethernet_frame* frame );
    void* ctx;
} nic_output_port;

typedef struct
{
    uint32_t ip;
    ethernet_address eth;
    uint64_t learned_at_ms;
} arp_entry;

typedef struct
{
    uint32_t ip;
    uint64_t sent_at_ms;
    ipv4_datagram* datagrams; /* waiting for this IP's Ethernet address */
    size_t count;
} arp_pending;

typedef struct network_interface
{
    char name[32];
    nic_output_port port;
    ethernet_address ethernet_address;
    uint32_t ip_address;

    uint64_t now_ms;
    arp_entry* cache;
    size_t cache_len, cache_cap;
    arp_pending* pending;
    size_t pending_len, pending_cap;

    /* datagrams received (a FIFO queue) */
    ipv4_datagram* received;
    size_t rx_head, rx_len, rx_cap;

    /* multicast MAC addresses we accept, besides our own and broadcast (with a join count,
     * since two IP groups can map to the same MAC) */
    ethernet_address mcast[32];
    unsigned mcast_refs[32];
    size_t mcast_len;
} network_interface;

void nic_init( network_interface* n,
               const char* name,
               nic_output_port port,
               const ethernet_address* eth,
               uint32_t ip );
void nic_free( network_interface* n );

/* Send an IPv4 datagram to next_hop (an IP on the same link). Takes ownership of dgram's payload. */
void nic_send_datagram( network_interface* n, ipv4_datagram* dgram, uint32_t next_hop );
/* Send an IPv4 datagram to a known Ethernet address, without ARP (used for broadcast and
 * multicast, whose MAC addresses are fixed). Takes ownership of dgram's payload. */
void nic_send_datagram_to( network_interface* n, ipv4_datagram* dgram, const ethernet_address* dst );

/* Accept (join) or stop accepting (leave) frames sent to this multicast MAC address.
 * Joins are counted: the address is dropped from the filter after as many leaves. */
void nic_join_multicast( network_interface* n, const ethernet_address* mac );
void nic_leave_multicast( network_interface* n, const ethernet_address* mac );
/* Would this frame destination pass our filter? (our MAC, broadcast, or a joined multicast MAC) */
bool nic_accepts( const network_interface* n, const ethernet_address* dst );

/* A frame arrived from the link. */
void nic_recv_frame( network_interface* n, const ethernet_frame* frame );
/* Time has passed. */
void nic_tick( network_interface* n, uint64_t ms_since_last_tick );

/* Pop the oldest received datagram into *out (caller frees). Returns false if none. */
bool nic_pop_received( network_interface* n, ipv4_datagram* out );
size_t nic_received_count( const network_interface* n );
