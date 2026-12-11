// SPDX-License-Identifier: GPL-2.0-only
#include "igmp.h"
#include "wire.h"

ethernet_address multicast_mac( uint32_t group )
{
    return (ethernet_address){
        { 0x01, 0x00, 0x5e, (uint8_t)( ( group >> 16 ) & 0x7f ), (uint8_t)( group >> 8 ), (uint8_t)group }
    };
}

void igmp_make_message( uint8_t type, uint32_t src, uint32_t group, ipv4_datagram* d )
{
    bytes_clear( &d->payload );
    put_u8( &d->payload, type );
    put_u8( &d->payload, 0 );  /* max response time: only used in queries */
    put_u16( &d->payload, 0 ); /* checksum, filled in below */
    put_u32( &d->payload, group );
    inet_checksum c = checksum_make( 0 );
    checksum_add( &c, d->payload.data, d->payload.len );
    const uint16_t sum = checksum_value( &c );
    d->payload.data[2] = (uint8_t)( sum >> 8 );
    d->payload.data[3] = (uint8_t)sum;

    d->header = ipv4_header_default();
    d->header.proto = IPV4_PROTO_IGMP;
    d->header.ttl = 1; /* never leaves the link */
    d->header.src = src;
    d->header.dst = type == IGMP_LEAVE ? IP_ALL_ROUTERS : group;
    d->header.len = (uint16_t)( IPV4_HEADER_LENGTH + d->payload.len );
    ipv4_compute_checksum( &d->header );
}

bool igmp_parse( const ipv4_datagram* d, uint8_t* type, uint32_t* group )
{
    const bytes* p = &d->payload;
    if ( d->header.proto != IPV4_PROTO_IGMP || p->len < IGMP_LENGTH ) {
        return false;
    }
    inet_checksum c = checksum_make( 0 );
    checksum_add( &c, p->data, p->len ); /* IGMPv3 queries are longer; the checksum covers all */
    if ( checksum_value( &c ) != 0 ) {
        return false;
    }
    *type = p->data[0];
    *group = (uint32_t)p->data[4] << 24 | (uint32_t)p->data[5] << 16 | (uint32_t)p->data[6] << 8 | p->data[7];
    return true;
}
