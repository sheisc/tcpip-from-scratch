/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/* Ethernet frames and ARP messages (RFC 826). IP addresses are in host byte order. */

#include "bytes.h"

#include <stdbool.h>
#include <stdint.h>

#define ETHERNET_HEADER_LENGTH 14
#define ETHERTYPE_IPV4 0x0800
#define ETHERTYPE_ARP 0x0806

typedef struct
{
    uint8_t b[6];
} ethernet_address;

extern const ethernet_address ETHERNET_BROADCAST;

bool ethernet_address_equal( const ethernet_address* a, const ethernet_address* b );
/* "xx:xx:xx:xx:xx:xx" into a static buffer (not reentrant). */
const char* ethernet_address_to_string( const ethernet_address* a );
ethernet_address random_ethernet_address( void );

typedef struct
{
    ethernet_address dst;
    ethernet_address src;
    uint16_t type;
} ethernet_header;

typedef struct
{
    ethernet_header header;
    bytes payload; /* owned */
} ethernet_frame;

void ethernet_frame_init( ethernet_frame* f );
void ethernet_frame_free( ethernet_frame* f );
bool ethernet_frame_parse( ethernet_frame* f, const void* data, size_t len );
void ethernet_frame_serialize( const ethernet_frame* f, bytes* out );

/* --- ARP --- */
#define ARP_LENGTH 28
#define ARP_TYPE_ETHERNET 1
#define ARP_OPCODE_REQUEST 1
#define ARP_OPCODE_REPLY 2

typedef struct
{
    uint16_t hardware_type;
    uint16_t protocol_type;
    uint8_t hardware_address_size;
    uint8_t protocol_address_size;
    uint16_t opcode;
    ethernet_address sender_ethernet_address;
    uint32_t sender_ip_address;
    ethernet_address target_ethernet_address;
    uint32_t target_ip_address;
} arp_message;

/* An Ethernet/IPv4 ARP message with the given opcode (other fields zero). */
arp_message arp_message_make( uint16_t opcode );
/* Ethernet/IPv4, and a request or reply? */
bool arp_message_supported( const arp_message* m );
bool arp_message_parse( arp_message* m, const void* data, size_t len );
void arp_message_serialize( const arp_message* m, bytes* out );

/* One-line human-readable summary of a frame (for debug output). Not reentrant. */
const char* ethernet_frame_summary( const ethernet_frame* f );
