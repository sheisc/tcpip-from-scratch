/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * RARP, Reverse ARP (RFC 903): "here is my MAC address -- what is my IP address?"
 *
 * ARP maps IP -> MAC; RARP maps MAC -> IP. A host that knows only its own Ethernet
 * address (e.g. a diskless machine booting) broadcasts a request, and a RARP server
 * that has a table of MAC -> IP assignments answers. (DHCP replaced it long ago, and
 * Linux no longer includes a RARP server, so our stack provides both sides: apps/rarpd.c
 * and apps/rarp_client.c.)
 *
 * The message has exactly the ARP layout (`arp_message`), carried in a frame with its own
 * EtherType, 0x8035, and two new opcodes:
 *
 *   request (3): sender MAC = client, target MAC = client, both IPs unknown (0); broadcast
 *   reply   (4): sender MAC/IP = server, target MAC = client, target IP = the ANSWER;
 *                sent straight to the client's MAC
 */

#include "ethernet.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ETHERTYPE_RARP 0x8035
#define RARP_OPCODE_REQUEST 3
#define RARP_OPCODE_REPLY 4

typedef struct
{
    ethernet_address mac;
    uint32_t ip;
} rarp_entry;

/* Client: build the broadcast request "what is the IP of `client`?" into *f. */
void rarp_make_request( const ethernet_address* client, ethernet_frame* f );

/* Parse a RARP frame (EtherType 0x8035, Ethernet/IPv4, opcode 3 or 4). */
bool rarp_parse( const ethernet_frame* f, arp_message* m );

/* Server: if `request` is a RARP request for a MAC in `table`, build the reply into *reply.
 * Returns false for anything else (not RARP, a reply, or an unknown MAC: stay silent). */
bool rarp_answer( const rarp_entry* table,
                  size_t n,
                  const ethernet_address* server_mac,
                  uint32_t server_ip,
                  const ethernet_frame* request,
                  ethernet_frame* reply );

/* Client: if `f` is a RARP reply about `client`, store the assigned IP (and the server's IP
 * if server_ip isn't NULL) and return true. */
bool rarp_parse_reply( const ethernet_frame* f, const ethernet_address* client, uint32_t* ip, uint32_t* server_ip );

/* Parse "aa:bb:cc:dd:ee:ff". */
bool ethernet_address_parse( const char* str, ethernet_address* out );
