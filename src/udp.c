// SPDX-License-Identifier: GPL-2.0-only
#include "udp.h"
#include "wire.h"

void udp_datagram_init( udp_datagram* u )
{
    u->src_port = u->dst_port = u->length = u->cksum = 0;
    bytes_init( &u->payload );
}

void udp_datagram_free( udp_datagram* u )
{
    bytes_free( &u->payload );
}

bool udp_datagram_parse( udp_datagram* u, const void* data, size_t len, uint32_t pseudo )
{
    parser r = parser_make( data, len );
    u->src_port = parse_u16( &r );
    u->dst_port = parse_u16( &r );
    u->length = parse_u16( &r );
    u->cksum = parse_u16( &r );
    if ( r.error || u->length < UDP_HEADER_LENGTH || u->length > len ) {
        return false;
    }

    /* checksum 0 means "not computed" (allowed in IPv4); otherwise it must verify */
    if ( u->cksum != 0 ) {
        inet_checksum c = checksum_make( pseudo );
        checksum_add( &c, data, u->length );
        if ( checksum_value( &c ) != 0 ) {
            return false;
        }
    }
    bytes_assign( &u->payload, r.p, u->length - UDP_HEADER_LENGTH );
    return true;
}

void udp_datagram_serialize( const udp_datagram* u, bytes* out )
{
    put_u16( out, u->src_port );
    put_u16( out, u->dst_port );
    put_u16( out, u->length );
    put_u16( out, u->cksum );
    bytes_append( out, u->payload.data, u->payload.len );
}

void udp_datagram_finalize( udp_datagram* u, uint32_t pseudo )
{
    u->length = (uint16_t)( UDP_HEADER_LENGTH + u->payload.len );
    u->cksum = 0;

    inet_checksum c = checksum_make( pseudo );
    uint8_t hdr[UDP_HEADER_LENGTH];
    bytes h = { hdr, 0, sizeof hdr };
    put_u16( &h, u->src_port );
    put_u16( &h, u->dst_port );
    put_u16( &h, u->length );
    put_u16( &h, 0 );
    checksum_add( &c, h.data, h.len );
    checksum_add( &c, u->payload.data, u->payload.len );

    const uint16_t sum = checksum_value( &c );
    u->cksum = sum ? sum : 0xffff; /* a computed 0 is sent as 0xffff, since 0 means "none" */
}

void udp_wrap_in_ip( uint32_t src_ip,
                     uint16_t src_port,
                     uint32_t dst_ip,
                     uint16_t dst_port,
                     const void* payload,
                     size_t len,
                     ipv4_datagram* d )
{
    udp_datagram u;
    udp_datagram_init( &u );
    u.src_port = src_port;
    u.dst_port = dst_port;
    bytes_assign( &u.payload, payload, len );

    d->header = ipv4_header_default();
    d->header.proto = IPV4_PROTO_UDP;
    d->header.src = src_ip;
    d->header.dst = dst_ip;
    d->header.len = (uint16_t)( IPV4_HEADER_LENGTH + UDP_HEADER_LENGTH + len );

    udp_datagram_finalize( &u, ipv4_pseudo_checksum( &d->header ) );
    ipv4_compute_checksum( &d->header );

    bytes_clear( &d->payload );
    udp_datagram_serialize( &u, &d->payload );
    udp_datagram_free( &u );
}
