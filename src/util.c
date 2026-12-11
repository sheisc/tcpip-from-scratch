// SPDX-License-Identifier: GPL-2.0-only
#include "util.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>

void die( const char* fmt, ... )
{
    const int saved_errno = errno;
    va_list ap;
    va_start( ap, fmt );
    vfprintf( stderr, fmt, ap );
    va_end( ap );
    if ( saved_errno ) {
        fprintf( stderr, ": %s", strerror( saved_errno ) );
    }
    fputc( '\n', stderr );
    exit( 1 );
}

void* xmalloc( size_t n )
{
    void* p = malloc( n ? n : 1 );
    if ( !p ) {
        die( "malloc" );
    }
    return p;
}

void* xcalloc( size_t count, size_t n )
{
    void* p = calloc( count ? count : 1, n ? n : 1 );
    if ( !p ) {
        die( "calloc" );
    }
    return p;
}

void* xrealloc( void* p, size_t n )
{
    p = realloc( p, n ? n : 1 );
    if ( !p ) {
        die( "realloc" );
    }
    return p;
}

uint64_t timestamp_ms( void )
{
    struct timespec ts;
    clock_gettime( CLOCK_MONOTONIC, &ts );
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

uint32_t random_u32( void )
{
    uint32_t v;
    if ( getrandom( &v, sizeof v, 0 ) != sizeof v ) {
        die( "getrandom" );
    }
    return v;
}

const char* ip_to_string( uint32_t ip )
{
    static char buf[16];
    snprintf( buf, sizeof buf, "%u.%u.%u.%u", ip >> 24, ( ip >> 16 ) & 0xff, ( ip >> 8 ) & 0xff, ip & 0xff );
    return buf;
}
