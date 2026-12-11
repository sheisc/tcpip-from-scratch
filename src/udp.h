/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * UDP (RFC 768): just ports, a length and a checksum in front of the payload.
 * No connections, no ACKs, no retransmission, no ordering: each datagram stands alone.
 *
 *   0      7 8     15 16    23 24    31
 *  +--------+--------+--------+--------+
 *  |   source port   |    dest port    |
 *  +--------+--------+--------+--------+
 *  |     length      |    checksum     |   length = 8 + payload; checksum covers
 *  +--------+--------+--------+--------+   the IP pseudo-header too (like TCP)
 *  |            payload ...            |
 */

#include "bytes.h"
#include "ipv4.h"

#include <stdbool.h>
#include <stdint.h>

#define UDP_HEADER_LENGTH 8

typedef struct
{
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t length; /* header + payload */
    uint16_t cksum;  /* 0 = sender didn't compute one */
    bytes payload;   /* owned */
} udp_datagram;

void udp_datagram_init( udp_datagram* u );
void udp_datagram_free( udp_datagram* u );

/* Parse from an IP payload. pseudo = ipv4_pseudo_checksum() of the carrying datagram.
 * Checks the length field and (unless it is 0) the checksum. */
bool udp_datagram_parse( udp_datagram* u, const void* data, size_t len, uint32_t pseudo );

/* Set length and checksum for the current payload. */
void udp_datagram_finalize( udp_datagram* u, uint32_t pseudo );

/* Append the wire format to out. */
void udp_datagram_serialize( const udp_datagram* u, bytes* out );

/* Build a complete IPv4 datagram carrying UDP (sets addresses, protocol 17, lengths, both checksums). */
void udp_wrap_in_ip( uint32_t src_ip,
                     uint16_t src_port,
                     uint32_t dst_ip,
                     uint16_t dst_port,
                     const void* payload,
                     size_t len,
                     ipv4_datagram* d );
