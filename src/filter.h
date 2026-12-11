/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * A small subset of tcpdump's filter language (pcap-filter):
 *
 *   expr      := and ( ("or" | "||") and )*
 *   and       := unary ( ("and" | "&&") unary )*
 *   unary     := ("not" | "!") unary | "(" expr ")" | primitive
 *   primitive := arp | rarp | ip | ip6 | icmp | igmp | tcp | udp
 *              | [src | dst] host ADDR          (IPv4 source/destination, or either)
 *              | [src | dst] port N             (TCP or UDP)
 *              | ether [src | dst] host MAC
 *              | broadcast                      (Ethernet ff:ff:ff:ff:ff:ff)
 *              | multicast                      (Ethernet group bit set, includes broadcast)
 *
 * e.g.   udp and port 53        not arp and not ip6        host 8.8.8.8 and (icmp or udp)
 */

#include "dissect.h"

#include <stdbool.h>

typedef struct filter_node filter_node;

/* Compile the words of an expression (argv-style, as tcpdump takes them; they are joined
 * with spaces). An empty expression matches everything (returns NULL with *ok = true).
 * On a syntax error prints a message and sets *ok = false. */
filter_node* filter_compile( int argc, char* const argv[], bool* ok );
bool filter_match( const filter_node* f, const packet_info* p );
void filter_free( filter_node* f );
