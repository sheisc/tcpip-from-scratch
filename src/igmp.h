/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * IPv4 multicast addressing and IGMPv2 (RFC 2236).
 *
 * A multicast group is an IP address in 224.0.0.0/4. On Ethernet it is sent to the MAC
 * 01:00:5e:XX:XX:XX, where XX:XX:XX is the low 23 bits of the group address (so 32 groups
 * share each MAC, and the IP layer still has to check the group).
 *
 * IGMP (IP protocol 2) is how a host tells multicast routers on its link which groups it
 * wants. An IGMPv2 message is 8 bytes:
 *
 *   type | max resp time | checksum | group address
 *
 *   0x11 membership query  (router -> 224.0.0.1; group 0 = "general: who's in any group?")
 *   0x16 v2 membership report  (host -> the group itself: "I'm in this group")
 *   0x17 leave group           (host -> 224.0.0.2, all routers: "I've left")
 *
 * IGMP is sent with TTL 1 so it never leaves the link. (RFC 2236 also asks for the IP
 * "Router Alert" option; our IPv4 code doesn't support options, so it is omitted.)
 */

#include "ethernet.h"
#include "ipv4.h"

#include <stdbool.h>
#include <stdint.h>

#define IPV4_PROTO_IGMP 2
#define IGMP_QUERY 0x11
#define IGMP_V2_REPORT 0x16
#define IGMP_LEAVE 0x17
#define IGMP_LENGTH 8

#define IP_ALL_HOSTS 0xe0000001u   /* 224.0.0.1: every multicast host on the link */
#define IP_ALL_ROUTERS 0xe0000002u /* 224.0.0.2 */
#define IP_LIMITED_BROADCAST 0xffffffffu

static inline bool ip_is_multicast( uint32_t ip )
{
    return ( ip & 0xf0000000u ) == 0xe0000000u; /* 224.0.0.0/4 */
}

/* 224.1.2.3 -> 01:00:5e:01:02:03 (only the low 23 bits of the group are used). */
ethernet_address multicast_mac( uint32_t group );

/* Build an IGMPv2 message (type IGMP_V2_REPORT or IGMP_LEAVE) from src about `group`,
 * addressed as RFC 2236 says (report -> the group, leave -> 224.0.0.2), with TTL 1. */
void igmp_make_message( uint8_t type, uint32_t src, uint32_t group, ipv4_datagram* d );

/* Parse an IGMP message (any version's first 8 bytes), verifying the checksum. */
bool igmp_parse( const ipv4_datagram* d, uint8_t* type, uint32_t* group );
