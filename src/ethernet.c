// SPDX-License-Identifier: GPL-2.0-only
#include "ethernet.h"
#include "ipv4.h"
#include "rarp.h"
#include "util.h"
#include "wire.h"

#include <stdio.h>
#include <string.h>

const ethernet_address ETHERNET_BROADCAST = { { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff } };

bool ethernet_address_equal( const ethernet_address* a, const ethernet_address* b )
{
    return memcmp( a->b, b->b, 6 ) == 0;
}

const char* ethernet_address_to_string( const ethernet_address* a )
{
    static char buf[2][18]; /* two buffers so a summary can print src and dst */
    static int which = 0;
    which ^= 1;
    snprintf( buf[which],
              sizeof buf[which],
              "%02x:%02x:%02x:%02x:%02x:%02x",
              a->b[0],
              a->b[1],
              a->b[2],
              a->b[3],
              a->b[4],
              a->b[5] );
    return buf[which];
}

/* Random locally-administered unicast address (bit 1 of the first byte set, bit 0 clear). */
ethernet_address random_ethernet_address( void )
{
    ethernet_address a;
    const uint32_t r1 = random_u32();
    const uint32_t r2 = random_u32();
    for ( int i = 0; i < 4; ++i ) {
        a.b[i] = (uint8_t)( r1 >> ( 8 * i ) );
    }
    a.b[4] = (uint8_t)r2;
    a.b[5] = (uint8_t)( r2 >> 8 );
    a.b[0] = (uint8_t)( ( a.b[0] | 0x02 ) & 0xfe ); /* locally administered, unicast */
    return a;
}

void ethernet_frame_init( ethernet_frame* f )
{
    memset( &f->header, 0, sizeof f->header );
    bytes_init( &f->payload );
}

void ethernet_frame_free( ethernet_frame* f )
{
    bytes_free( &f->payload );
}

bool ethernet_frame_parse( ethernet_frame* f, const void* data, size_t len )
{
    parser r = parser_make( data, len );
    parse_bytes( &r, f->header.dst.b, 6 );
    parse_bytes( &r, f->header.src.b, 6 );
    f->header.type = parse_u16( &r );
    if ( r.error ) {
        return false;
    }
    bytes_assign( &f->payload, r.p, r.len );
    return true;
}

void ethernet_frame_serialize( const ethernet_frame* f, bytes* out )
{
    bytes_append( out, f->header.dst.b, 6 );
    bytes_append( out, f->header.src.b, 6 );
    put_u16( out, f->header.type );
    bytes_append( out, f->payload.data, f->payload.len );
}

arp_message arp_message_make( uint16_t opcode )
{
    return (arp_message){
        .hardware_type = ARP_TYPE_ETHERNET,
        .protocol_type = ETHERTYPE_IPV4,
        .hardware_address_size = 6,
        .protocol_address_size = 4,
        .opcode = opcode,
    };
}

bool arp_message_supported( const arp_message* m )
{
    return m->hardware_type == ARP_TYPE_ETHERNET && m->protocol_type == ETHERTYPE_IPV4
           && m->hardware_address_size == 6 && m->protocol_address_size == 4
           && ( m->opcode == ARP_OPCODE_REQUEST || m->opcode == ARP_OPCODE_REPLY );
}

bool arp_message_parse( arp_message* m, const void* data, size_t len )
{
    parser r = parser_make( data, len );
    m->hardware_type = parse_u16( &r );
    m->protocol_type = parse_u16( &r );
    m->hardware_address_size = parse_u8( &r );
    m->protocol_address_size = parse_u8( &r );
    m->opcode = parse_u16( &r );
    if ( r.error || !arp_message_supported( m ) ) {
        return false;
    }
    parse_bytes( &r, m->sender_ethernet_address.b, 6 );
    m->sender_ip_address = parse_u32( &r );
    parse_bytes( &r, m->target_ethernet_address.b, 6 );
    m->target_ip_address = parse_u32( &r );
    return !r.error;
}

void arp_message_serialize( const arp_message* m, bytes* out )
{
    put_u16( out, m->hardware_type );
    put_u16( out, m->protocol_type );
    put_u8( out, m->hardware_address_size );
    put_u8( out, m->protocol_address_size );
    put_u16( out, m->opcode );
    bytes_append( out, m->sender_ethernet_address.b, 6 );
    put_u32( out, m->sender_ip_address );
    bytes_append( out, m->target_ethernet_address.b, 6 );
    put_u32( out, m->target_ip_address );
}

const char* ethernet_frame_summary( const ethernet_frame* f )
{
    static char buf[256];
    int n = snprintf( buf,
                      sizeof buf,
                      "dst=%s src=%s ",
                      ethernet_address_to_string( &f->header.dst ),
                      ethernet_address_to_string( &f->header.src ) );

    if ( f->header.type == ETHERTYPE_ARP ) {
        arp_message m;
        if ( arp_message_parse( &m, f->payload.data, f->payload.len ) ) {
            char sender_ip[16];
            snprintf( sender_ip, sizeof sender_ip, "%s", ip_to_string( m.sender_ip_address ) );
            snprintf( buf + n,
                      sizeof buf - (size_t)n,
                      "type=ARP %s sender=%s/%s target=%s/%s",
                      m.opcode == ARP_OPCODE_REQUEST ? "REQUEST" : "REPLY",
                      ethernet_address_to_string( &m.sender_ethernet_address ),
                      sender_ip,
                      ethernet_address_to_string( &m.target_ethernet_address ),
                      ip_to_string( m.target_ip_address ) );
        } else {
            snprintf( buf + n, sizeof buf - (size_t)n, "type=ARP (bad)" );
        }
    } else if ( f->header.type == ETHERTYPE_RARP ) {
        arp_message m;
        if ( rarp_parse( f, &m ) ) {
            char sender_ip[16];
            snprintf( sender_ip, sizeof sender_ip, "%s", ip_to_string( m.sender_ip_address ) );
            snprintf( buf + n,
                      sizeof buf - (size_t)n,
                      "type=RARP %s sender=%s/%s target=%s/%s",
                      m.opcode == RARP_OPCODE_REQUEST ? "REQUEST" : "REPLY",
                      ethernet_address_to_string( &m.sender_ethernet_address ),
                      sender_ip,
                      ethernet_address_to_string( &m.target_ethernet_address ),
                      ip_to_string( m.target_ip_address ) );
        } else {
            snprintf( buf + n, sizeof buf - (size_t)n, "type=RARP (bad)" );
        }
    } else if ( f->header.type == ETHERTYPE_IPV4 ) {
        ipv4_datagram d;
        ipv4_datagram_init( &d );
        if ( ipv4_datagram_parse( &d, f->payload.data, f->payload.len ) ) {
            char src[16];
            snprintf( src, sizeof src, "%s", ip_to_string( d.header.src ) );
            snprintf( buf + n,
                      sizeof buf - (size_t)n,
                      "type=IPv4 src=%s dst=%s ttl=%u len=%u",
                      src,
                      ip_to_string( d.header.dst ),
                      d.header.ttl,
                      d.header.len );
        } else {
            snprintf( buf + n, sizeof buf - (size_t)n, "type=IPv4 (bad)" );
        }
        ipv4_datagram_free( &d );
    } else {
        snprintf( buf + n, sizeof buf - (size_t)n, "type=0x%04x", f->header.type );
    }
    return buf;
}
