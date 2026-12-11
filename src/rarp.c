// SPDX-License-Identifier: GPL-2.0-only
#include "rarp.h"
#include "wire.h"

#include <stdio.h>
#include <string.h>

static arp_message rarp_message( uint16_t opcode )
{
    arp_message m = arp_message_make( 0 ); /* the ARP layout, Ethernet + IPv4 */
    m.opcode = opcode;
    return m;
}

static void put_in_frame( const arp_message* m,
                          const ethernet_address* dst,
                          const ethernet_address* src,
                          ethernet_frame* f )
{
    f->header = (ethernet_header){ .dst = *dst, .src = *src, .type = ETHERTYPE_RARP };
    bytes_clear( &f->payload );
    arp_message_serialize( m, &f->payload );
}

void rarp_make_request( const ethernet_address* client, ethernet_frame* f )
{
    arp_message m = rarp_message( RARP_OPCODE_REQUEST );
    m.sender_ethernet_address = *client;
    m.target_ethernet_address = *client; /* "this is the MAC whose IP I want" */
    put_in_frame( &m, &ETHERNET_BROADCAST, client, f );
}

bool rarp_parse( const ethernet_frame* f, arp_message* m )
{
    if ( f->header.type != ETHERTYPE_RARP ) {
        return false;
    }
    parser r = parser_make( f->payload.data, f->payload.len );
    m->hardware_type = parse_u16( &r );
    m->protocol_type = parse_u16( &r );
    m->hardware_address_size = parse_u8( &r );
    m->protocol_address_size = parse_u8( &r );
    m->opcode = parse_u16( &r );
    parse_bytes( &r, m->sender_ethernet_address.b, 6 );
    m->sender_ip_address = parse_u32( &r );
    parse_bytes( &r, m->target_ethernet_address.b, 6 );
    m->target_ip_address = parse_u32( &r );
    return !r.error && m->hardware_type == ARP_TYPE_ETHERNET && m->protocol_type == ETHERTYPE_IPV4
           && m->hardware_address_size == 6 && m->protocol_address_size == 4
           && ( m->opcode == RARP_OPCODE_REQUEST || m->opcode == RARP_OPCODE_REPLY );
}

bool rarp_answer( const rarp_entry* table,
                  size_t n,
                  const ethernet_address* server_mac,
                  uint32_t server_ip,
                  const ethernet_frame* request,
                  ethernet_frame* reply )
{
    arp_message req;
    if ( !rarp_parse( request, &req ) || req.opcode != RARP_OPCODE_REQUEST ) {
        return false;
    }
    for ( size_t i = 0; i < n; ++i ) {
        if ( ethernet_address_equal( &table[i].mac, &req.target_ethernet_address ) ) {
            arp_message m = rarp_message( RARP_OPCODE_REPLY );
            m.sender_ethernet_address = *server_mac;
            m.sender_ip_address = server_ip;
            m.target_ethernet_address = req.target_ethernet_address;
            m.target_ip_address = table[i].ip; /* the answer */
            put_in_frame( &m, &req.sender_ethernet_address, server_mac, reply );
            return true;
        }
    }
    return false; /* not ours to answer: another server may know it */
}

bool rarp_parse_reply( const ethernet_frame* f, const ethernet_address* client, uint32_t* ip, uint32_t* server_ip )
{
    arp_message m;
    if ( !rarp_parse( f, &m ) || m.opcode != RARP_OPCODE_REPLY
         || !ethernet_address_equal( &m.target_ethernet_address, client ) ) {
        return false;
    }
    *ip = m.target_ip_address;
    if ( server_ip ) {
        *server_ip = m.sender_ip_address;
    }
    return true;
}

bool ethernet_address_parse( const char* str, ethernet_address* out )
{
    unsigned v[6];
    char extra;
    if ( sscanf( str, "%x:%x:%x:%x:%x:%x%c", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &extra ) != 6 ) {
        return false;
    }
    for ( int i = 0; i < 6; ++i ) {
        if ( v[i] > 0xff ) {
            return false;
        }
        out->b[i] = (uint8_t)v[i];
    }
    return true;
}
