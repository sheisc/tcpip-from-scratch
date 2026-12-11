// SPDX-License-Identifier: GPL-2.0-only
#include "reassembler.h"
#include "util.h"

#include <stdlib.h>

void reassembler_init( reassembler* r, uint64_t capacity )
{
    bs_init( &r->output, capacity );
    r->store = xmalloc( capacity );
    r->present = xcalloc( capacity, sizeof( bool ) );
    r->pending = 0;
    r->has_end = false;
    r->end_index = 0;
}

void reassembler_free( reassembler* r )
{
    bs_free( &r->output );
    free( r->store );
    free( r->present );
}

/* Write the contiguous run of pending bytes that starts at the next needed index. */
static void flush( reassembler* r )
{
    byte_stream* out = &r->output;
    const uint64_t cap = out->capacity;
    uint64_t next = bs_bytes_pushed( out );

    while ( cap > 0 && r->present[next % cap] ) {
        const uint64_t start = next % cap;
        uint64_t run = 0;
        /* longest run of present bytes without wrapping past the end of the ring */
        while ( start + run < cap && r->present[start + run] ) {
            r->present[start + run] = false;
            ++run;
        }
        bs_push( out, r->store + start, run );
        r->pending -= run;
        next += run;
    }

    if ( r->has_end && bs_bytes_pushed( out ) == r->end_index ) {
        bs_close( out );
    }
}

void reassembler_insert( reassembler* r, uint64_t first_index, const void* data, uint64_t len, bool is_last )
{
    const uint8_t* bytes = data;
    byte_stream* out = &r->output;

    if ( is_last ) {
        r->has_end = true;
        r->end_index = first_index + len;
    }

    /* Acceptable window: [next, limit). Anything outside it is discarded. */
    const uint64_t next = bs_bytes_pushed( out );
    const uint64_t limit = next + bs_available_capacity( out );
    const uint64_t begin = MAX( first_index, next );
    const uint64_t end = MIN( first_index + len, limit );

    for ( uint64_t i = begin; i < end; ++i ) {
        const uint64_t slot = i % out->capacity;
        if ( !r->present[slot] ) {
            r->store[slot] = bytes[i - first_index];
            r->present[slot] = true;
            ++r->pending;
        }
    }

    flush( r );
}

uint64_t reassembler_bytes_pending( const reassembler* r )
{
    return r->pending;
}
