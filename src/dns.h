/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * A minimal DNS client message format (RFC 1035): build an "A record" query and pull the
 * IPv4 addresses out of the reply. Used by apps/dnsget.c to demonstrate UDP.
 */

#include "bytes.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DNS_PORT 53
#define DNS_TYPE_A 1
#define DNS_TYPE_CNAME 5
#define DNS_CLASS_IN 1

/* Append a query for `name`'s A records (recursion desired) to out. Returns false if the name is invalid. */
bool dns_build_query( uint16_t id, const char* name, bytes* out );

typedef struct
{
    uint16_t id;
    uint8_t rcode;      /* 0 = no error, 3 = no such name, ... */
    bool truncated;     /* TC bit: the answer didn't fit in one UDP datagram */
    uint32_t addrs[16]; /* A records found (host byte order) */
    size_t n_addrs;
    uint32_t ttls[16];
} dns_answer;

/* Parse a reply. Returns false if it is malformed or not a response. */
bool dns_parse_response( const void* data, size_t len, dns_answer* ans );
