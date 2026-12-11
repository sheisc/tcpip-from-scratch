// SPDX-License-Identifier: GPL-2.0-only
#include "ipv4.h"
#include "wire.h"

#include <string.h>

ipv4_header ipv4_header_default( void )
{
    return (ipv4_header){
        .ver = 4,
        .hlen = IPV4_HEADER_LENGTH / 4,
        .df = true,
        .ttl = IPV4_DEFAULT_TTL,
        .proto = IPV4_PROTO_TCP,
    };
}

uint16_t ipv4_payload_length( const ipv4_header* h )
{
    return (uint16_t)( h->len - 4 * h->hlen );
}

uint32_t ipv4_pseudo_checksum( const ipv4_header* h )
{
    uint32_t sum = ( h->src >> 16 ) + ( h->src & 0xffff );
    sum += ( h->dst >> 16 ) + ( h->dst & 0xffff );
    sum += h->proto;
    sum += ipv4_payload_length( h );
    return sum;
}

static void serialize_header( const ipv4_header* h, bytes* out )
{
    put_u8( out, (uint8_t)( h->ver << 4 | ( h->hlen & 0xf ) ) );
    put_u8( out, h->tos );
    put_u16( out, h->len );
    put_u16( out, h->id );
    put_u16( out, (uint16_t)( ( h->df ? 0x4000 : 0 ) | ( h->mf ? 0x2000 : 0 ) | ( h->offset & 0x1fff ) ) );
    put_u8( out, h->ttl );
    put_u8( out, h->proto );
    put_u16( out, h->cksum );
    put_u32( out, h->src );
    put_u32( out, h->dst );
}

void ipv4_compute_checksum( ipv4_header* h )
{
    h->cksum = 0;
    uint8_t buf[IPV4_HEADER_LENGTH];
    bytes b = { buf, 0, sizeof buf }; /* serialize into a stack buffer (fits exactly, no realloc) */
    serialize_header( h, &b );
    inet_checksum c = checksum_make( 0 );
    checksum_add( &c, b.data, b.len );
    h->cksum = checksum_value( &c );
}

void ipv4_datagram_init( ipv4_datagram* d )
{
    d->header = ipv4_header_default();
    bytes_init( &d->payload );
}

void ipv4_datagram_free( ipv4_datagram* d )
{
    bytes_free( &d->payload );
}

void ipv4_datagram_copy( ipv4_datagram* dst, const ipv4_datagram* src )
{
    dst->header = src->header;
    bytes_copy( &dst->payload, &src->payload );
}

bool ipv4_datagram_parse( ipv4_datagram* d, const void* data, size_t len )
{
    parser r = parser_make( data, len );
    ipv4_header* h = &d->header;

    const uint8_t first = parse_u8( &r );
    h->ver = first >> 4;
    h->hlen = first & 0x0f;
    h->tos = parse_u8( &r );
    h->len = parse_u16( &r );
    h->id = parse_u16( &r );
    const uint16_t fo = parse_u16( &r );
    h->df = fo & 0x4000;
    h->mf = fo & 0x2000;
    h->offset = fo & 0x1fff;
    h->ttl = parse_u8( &r );
    h->proto = parse_u8( &r );
    h->cksum = parse_u16( &r );
    h->src = parse_u32( &r );
    h->dst = parse_u32( &r );

    if ( r.error || h->ver != 4 || h->hlen < 5 || h->len < 4 * h->hlen || h->len > len ) {
        return false;
    }

    /* The checksum covers the whole header including options: summing it (with the stored
     * checksum) must give 0xffff, i.e. checksum_value() == 0. */
    inet_checksum c = checksum_make( 0 );
    checksum_add( &c, data, 4 * (size_t)h->hlen );
    if ( checksum_value( &c ) != 0 ) {
        return false;
    }

    parse_skip( &r, 4 * (size_t)h->hlen - IPV4_HEADER_LENGTH ); /* options */
    bytes_assign( &d->payload, r.p, ipv4_payload_length( h ) ); /* ignore any link-layer padding */

    /* We don't keep IP options, so normalize to a 20-byte header (keeps serialize() consistent). */
    if ( h->hlen != IPV4_HEADER_LENGTH / 4 ) {
        h->len = (uint16_t)( IPV4_HEADER_LENGTH + d->payload.len );
        h->hlen = IPV4_HEADER_LENGTH / 4;
        ipv4_compute_checksum( h );
    }
    return !r.error;
}

void ipv4_datagram_serialize( const ipv4_datagram* d, bytes* out )
{
    serialize_header( &d->header, out );
    bytes_append( out, d->payload.data, d->payload.len );
}
