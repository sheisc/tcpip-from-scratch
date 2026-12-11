/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * Dissecting captured Ethernet frames and printing them the way tcpdump does.
 *
 *   dissect()        frame bytes -> packet_info (which layers are present, addresses, ports)
 *   dissect_print()  packet_info -> one tcpdump-style line, e.g.
 *       IP 169.254.244.9.53071 > 171.64.65.14.80: Flags [S], seq 1451907621, win 64000, length 0
 *   hex_dump()       tcpdump's -x / -xx layout ("\t0x0000:  4500 0054 ...")
 *
 * Unlike the stack's own parsers, nothing here rejects a packet for a bad checksum or
 * truncation: a sniffer must show whatever is on the wire.
 */

#include "ethernet.h"
#include "ipv4.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct
{
    const uint8_t* frame;
    size_t caplen;  /* bytes captured */
    size_t origlen; /* bytes on the wire */

    ethernet_header eth;
    bool has_eth;

    bool is_arp, is_rarp; /* arp holds either */
    arp_message arp;

    bool is_ipv4;
    ipv4_header ip;
    const uint8_t* l4; /* the IP payload (TCP/UDP/ICMP/IGMP header onwards) */
    size_t l4_len;     /* bytes of it that were captured, bounded by the IP length */

    bool is_ipv6;
    uint8_t ip6_src[16], ip6_dst[16];
    uint8_t ip6_next;

    bool has_ports; /* TCP or UDP */
    uint16_t sport, dport;
} packet_info;

void dissect( const uint8_t* frame, size_t caplen, size_t origlen, packet_info* p );

/* Remembers, per TCP connection, the base numbers for printing sequence and ack numbers
 * relative to the start of the conversation (tcpdump's default; -S prints absolute ones).
 * Keyed like tcpdump: the endpoint with the lower port is "forward". */
#define TCP_SEQ_TABLE_SIZE 256
typedef struct
{
    uint32_t src_ip, dst_ip; /* forward direction */
    uint16_t sport, dport;
    uint32_t seq_base, ack_base;
    bool used;
} tcp_conn;

typedef struct
{
    bool show_eth;      /* -e */
    bool absolute_seq;  /* -S */
    bool hex_requested; /* -x/-xx: skip the automatic hex+ASCII of undecoded payloads */
    tcp_conn conns[TCP_SEQ_TABLE_SIZE];
} print_state;

/* Append the tcpdump-style summary line (without timestamp or newline) to out. */
void dissect_print( print_state* st, const packet_info* p, char* out, size_t cap );

/* -x: from the network-layer header (Ethernet header skipped for IP/IPv6), -xx: whole frame. */
void hex_dump( const packet_info* p, bool whole_frame, char* out, size_t cap );
