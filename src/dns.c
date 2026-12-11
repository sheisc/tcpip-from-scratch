// SPDX-License-Identifier: GPL-2.0-only
#include "dns.h"
#include "wire.h"

#include <string.h>

/*
 * Message layout:
 *   header: id, flags, #questions, #answers, #authority, #additional   (6 x 16 bits)
 *   question: name (length-prefixed labels, ending in 0), type, class
 *   answer:   name, type, class, ttl (32 bits), rdlength, rdata
 * Names in replies may be "compressed": a 2-byte pointer (top bits 11) to an earlier name.
 */

bool dns_build_query( uint16_t id, const char* name, bytes* out )
{
    put_u16( out, id );
    put_u16( out, 0x0100 ); /* standard query, recursion desired */
    put_u16( out, 1 );      /* one question */
    put_u16( out, 0 );
    put_u16( out, 0 );
    put_u16( out, 0 );

    /* "cs144.keithw.org" -> 5 c s 1 4 4 6 k e i t h w 3 o r g 0 */
    const char* p = name;
    while ( *p ) {
        const char* dot = strchr( p, '.' );
        const size_t len = dot ? (size_t)( dot - p ) : strlen( p );
        if ( len == 0 || len > 63 ) {
            return false;
        }
        put_u8( out, (uint8_t)len );
        bytes_append( out, p, len );
        p += len;
        if ( *p == '.' ) {
            ++p;
        }
    }
    put_u8( out, 0 );
    put_u16( out, DNS_TYPE_A );
    put_u16( out, DNS_CLASS_IN );
    return true;
}

/* Skip over a (possibly compressed) name. */
static void skip_name( parser* r )
{
    for ( int labels = 0; labels < 128 && !r->error; ++labels ) {
        const uint8_t len = parse_u8( r );
        if ( len == 0 ) {
            return;
        }
        if ( ( len & 0xc0 ) == 0xc0 ) { /* compression pointer: 2 bytes, ends the name */
            parse_u8( r );
            return;
        }
        if ( len & 0xc0 ) { /* reserved label types */
            r->error = true;
            return;
        }
        parse_skip( r, len );
    }
    r->error = true; /* too many labels */
}

bool dns_parse_response( const void* data, size_t len, dns_answer* ans )
{
    memset( ans, 0, sizeof *ans );
    parser r = parser_make( data, len );

    ans->id = parse_u16( &r );
    const uint16_t flags = parse_u16( &r );
    const uint16_t qdcount = parse_u16( &r );
    const uint16_t ancount = parse_u16( &r );
    parse_u16( &r ); /* authority */
    parse_u16( &r ); /* additional */
    if ( r.error || !( flags & 0x8000 ) ) {
        return false; /* not a response */
    }
    ans->truncated = flags & 0x0200;
    ans->rcode = flags & 0x000f;

    for ( uint16_t i = 0; i < qdcount; ++i ) {
        skip_name( &r );
        parse_skip( &r, 4 ); /* type, class */
    }

    for ( uint16_t i = 0; i < ancount && !r.error; ++i ) {
        skip_name( &r );
        const uint16_t type = parse_u16( &r );
        const uint16_t cls = parse_u16( &r );
        const uint32_t ttl = parse_u32( &r );
        const uint16_t rdlength = parse_u16( &r );
        if ( r.error || r.len < rdlength ) {
            return false;
        }
        if ( type == DNS_TYPE_A && cls == DNS_CLASS_IN && rdlength == 4 && ans->n_addrs < 16 ) {
            ans->ttls[ans->n_addrs] = ttl;
            ans->addrs[ans->n_addrs++] = parse_u32( &r );
        } else {
            parse_skip( &r, rdlength ); /* CNAME and others: skip */
        }
    }
    return !r.error;
}
