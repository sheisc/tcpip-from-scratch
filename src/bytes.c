// SPDX-License-Identifier: GPL-2.0-only
#include "bytes.h"
#include "util.h"

#include <stdlib.h>
#include <string.h>

void bytes_init( bytes* b )
{
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void bytes_free( bytes* b )
{
    free( b->data );
    bytes_init( b );
}

void bytes_clear( bytes* b )
{
    b->len = 0;
}

void bytes_reserve( bytes* b, size_t cap )
{
    if ( cap <= b->cap ) {
        return;
    }
    size_t newcap = b->cap ? b->cap : 64;
    while ( newcap < cap ) {
        newcap *= 2;
    }
    b->data = xrealloc( b->data, newcap );
    b->cap = newcap;
}

void bytes_append( bytes* b, const void* data, size_t len )
{
    if ( len == 0 ) {
        return;
    }
    bytes_reserve( b, b->len + len );
    memcpy( b->data + b->len, data, len );
    b->len += len;
}

void bytes_assign( bytes* b, const void* data, size_t len )
{
    b->len = 0;
    bytes_append( b, data, len );
}

void bytes_copy( bytes* dst, const bytes* src )
{
    bytes_assign( dst, src->data, src->len );
}

void bytes_move( bytes* dst, bytes* src )
{
    if ( dst == src ) {
        return;
    }
    bytes_free( dst );
    *dst = *src;
    bytes_init( src );
}
