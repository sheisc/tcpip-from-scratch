/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/* IPv4 header + datagram (RFC 791). Addresses are kept in host byte order. */

#include "bytes.h"

#include <stdbool.h>
#include <stdint.h>

#define IPV4_HEADER_LENGTH 20
#define IPV4_DEFAULT_TTL 128
#define IPV4_PROTO_TCP 6
#define IPV4_PROTO_UDP 17

typedef struct
{
    uint8_t ver;  /* 4 */
    uint8_t hlen; /* header length in 32-bit words */
    uint8_t tos;
    uint16_t len; /* total length (header + payload) */
    uint16_t id;
    bool df, mf;
    uint16_t offset;
    uint8_t ttl;
    uint8_t proto;
    uint16_t cksum;
    uint32_t src;
    uint32_t dst;
} ipv4_header;

typedef struct
{
    ipv4_header header;
    bytes payload; /* owned */
} ipv4_datagram;

ipv4_header ipv4_header_default( void );
uint16_t ipv4_payload_length( const ipv4_header* h );
/* The part of the TCP/UDP checksum that covers the "pseudo-header" (addresses, protocol, length). */
uint32_t ipv4_pseudo_checksum( const ipv4_header* h );
void ipv4_compute_checksum( ipv4_header* h );

void ipv4_datagram_init( ipv4_datagram* d );
void ipv4_datagram_free( ipv4_datagram* d );
void ipv4_datagram_copy( ipv4_datagram* dst, const ipv4_datagram* src );

/* Parse (verifying version, header length and checksum). Returns false on any error. */
bool ipv4_datagram_parse( ipv4_datagram* d, const void* data, size_t len );
/* Append the wire format to out (the header checksum is used as-is). */
void ipv4_datagram_serialize( const ipv4_datagram* d, bytes* out );
