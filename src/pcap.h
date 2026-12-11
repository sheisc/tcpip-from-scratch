/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * The classic pcap capture-file format (what `tcpdump -w` writes and Wireshark reads).
 *
 *   global header (24 bytes): magic 0xa1b2c3d4, version 2.4, timezone, accuracy,
 *                             snapshot length, link type (1 = Ethernet)
 *   then per packet:          seconds, microseconds, captured length, original length (16 bytes)
 *                             + the captured bytes
 *
 * The writer uses the host's byte order, like libpcap. The reader accepts both byte orders
 * and both the microsecond (0xa1b2c3d4) and nanosecond (0xa1b23c4d) variants.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define PCAP_LINKTYPE_ETHERNET 1
#define PCAP_SNAPLEN 262144

typedef struct
{
    uint64_t sec;
    uint32_t usec;
} pcap_time;

/* Create `path` and write the global header. Returns NULL (and prints why) on failure. */
FILE* pcap_create( const char* path );
/* Append one packet record. */
bool pcap_write_packet( FILE* f, pcap_time ts, const void* data, size_t caplen, size_t origlen );

typedef struct
{
    FILE* f;
    bool swapped; /* file byte order differs from ours */
    bool nsec;    /* timestamps are in nanoseconds */
    uint32_t linktype;
    uint32_t snaplen;
} pcap_reader;

/* Open `path` ("-" = stdin) and read the global header. */
bool pcap_open( pcap_reader* r, const char* path );
void pcap_close( pcap_reader* r );
/* Read the next packet into buf. Returns 1 = packet, 0 = end of file, -1 = corrupt file. */
int pcap_read_packet( pcap_reader* r, pcap_time* ts, uint8_t* buf, size_t cap, size_t* caplen, size_t* origlen );
