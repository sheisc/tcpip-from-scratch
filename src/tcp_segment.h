/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/* TCP segment wire format (RFC 9293): a tcp_message plus ports and checksum. */

#include "tcp_message.h"

#include <stdbool.h>
#include <stdint.h>

#define TCP_HEADER_LENGTH 20

typedef struct
{
    tcp_message message;
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t cksum;
} tcp_segment;

/* Parse a TCP segment from an IP payload. `pseudo` = ipv4_pseudo_checksum() of the carrying datagram.
 * Verifies the checksum. Returns false on any error. seg->message must be initialized. */
bool tcp_segment_parse( tcp_segment* seg, const void* data, size_t len, uint32_t pseudo );

/* Fill in seg->cksum for the given pseudo-header checksum. */
void tcp_segment_compute_checksum( tcp_segment* seg, uint32_t pseudo );

/* Bytes of TCP options this segment carries (MSS and window scale on SYNs). */
size_t tcp_segment_options_length( const tcp_segment* seg );

/* Append the wire format to out. */
void tcp_segment_serialize( const tcp_segment* seg, bytes* out );
