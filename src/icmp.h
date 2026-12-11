#pragma once

/*
 * ICMP echo (RFC 792): just enough to answer `ping`.
 *
 *   type (8 = request, 0 = reply) | code | checksum | identifier | sequence | data...
 */

#include "ipv4.h"

#include <stdbool.h>

#define IPV4_PROTO_ICMP 1
#define ICMP_ECHO_REPLY 0
#define ICMP_ECHO_REQUEST 8

/* If `request` is a valid ICMP echo request, build the echo reply into *reply
 * (swapped addresses, same identifier/sequence/data) and return true. */
bool icmp_make_echo_reply( const ipv4_datagram* request, ipv4_datagram* reply );
