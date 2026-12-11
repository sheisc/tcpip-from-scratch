/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * ICMP echo (RFC 792): answering `ping`, and sending pings ourselves.
 *
 *   type (8 = request, 0 = reply) | code (0) | checksum | identifier | sequence | data...
 *
 * The checksum covers the whole ICMP message (no pseudo-header, unlike TCP/UDP).
 * A reply echoes the request's identifier, sequence number and data unchanged.
 */

#include "ipv4.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IPV4_PROTO_ICMP 1
#define ICMP_ECHO_REPLY 0
#define ICMP_ECHO_REQUEST 8
#define ICMP_HEADER_LENGTH 8

/* If `request` is a valid ICMP echo request, build the echo reply into *reply
 * (swapped addresses, same identifier/sequence/data) and return true. */
bool icmp_make_echo_reply( const ipv4_datagram* request, ipv4_datagram* reply );

/* Build an echo request from src to dst into *d (IPv4 header included). */
void icmp_make_echo_request( uint32_t src,
                             uint32_t dst,
                             uint16_t id,
                             uint16_t seq,
                             const void* data,
                             size_t len,
                             ipv4_datagram* d );

/* If `d` is a valid ICMP echo reply, fill in its identifier, sequence number and data
 * (pointing into d's payload) and return true. Any pointer may be NULL. */
bool icmp_parse_echo_reply( const ipv4_datagram* d,
                            uint16_t* id,
                            uint16_t* seq,
                            const uint8_t** data,
                            size_t* len );
