// SPDX-License-Identifier: GPL-2.0-only
#include "wire.h"

#include <string.h>

static bool need( parser* r, size_t n )
{
    if ( r->error || r->len < n ) {
        r->error = true;
        return false;
    }
    return true;
}

uint8_t parse_u8( parser* r )
{
    if ( !need( r, 1 ) ) {
        return 0;
    }
    const uint8_t v = r->p[0];
    r->p += 1;
    r->len -= 1;
    return v;
}

uint16_t parse_u16( parser* r )
{
    if ( !need( r, 2 ) ) {
        return 0;
    }
    const uint16_t v = (uint16_t)( r->p[0] << 8 | r->p[1] );
    r->p += 2;
    r->len -= 2;
    return v;
}

uint32_t parse_u32( parser* r )
{
    if ( !need( r, 4 ) ) {
        return 0;
    }
    const uint32_t v = (uint32_t)r->p[0] << 24 | (uint32_t)r->p[1] << 16 | (uint32_t)r->p[2] << 8 | r->p[3];
    r->p += 4;
    r->len -= 4;
    return v;
}

void parse_bytes( parser* r, void* out, size_t n )
{
    if ( !need( r, n ) ) {
        memset( out, 0, n );
        return;
    }
    memcpy( out, r->p, n );
    r->p += n;
    r->len -= n;
}

void parse_skip( parser* r, size_t n )
{
    if ( need( r, n ) ) {
        r->p += n;
        r->len -= n;
    }
}

void put_u8( bytes* b, uint8_t v )
{
    bytes_append( b, &v, 1 );
}

void put_u16( bytes* b, uint16_t v )
{
    const uint8_t x[2] = { (uint8_t)( v >> 8 ), (uint8_t)v };
    bytes_append( b, x, 2 );
}

void put_u32( bytes* b, uint32_t v )
{
    const uint8_t x[4] = { (uint8_t)( v >> 24 ), (uint8_t)( v >> 16 ), (uint8_t)( v >> 8 ), (uint8_t)v };
    bytes_append( b, x, 4 );
}

void checksum_add( inet_checksum* c, const void* data, size_t len )
{
    const uint8_t* p = data;
    for ( size_t i = 0; i < len; ++i ) {
        /* bytes alternate between the high and low half of each 16-bit word */
        c->sum += c->odd ? p[i] : (uint32_t)p[i] << 8;
        c->odd = !c->odd;
    }
}

uint16_t checksum_value( const inet_checksum* c )
{
    uint32_t s = c->sum;
    while ( s > 0xffff ) {
        s = ( s >> 16 ) + ( s & 0xffff ); /* fold the carries back in */
    }
    return (uint16_t)~s;
}
