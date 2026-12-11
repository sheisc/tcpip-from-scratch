// SPDX-License-Identifier: GPL-2.0-only
#include "byte_stream.h"
#include "util.h"

#include <stdlib.h>
#include <string.h>

void bs_init( byte_stream* s, uint64_t capacity )
{
    memset( s, 0, sizeof *s );
    s->capacity = capacity;
    s->buf = xmalloc( capacity );
}

void bs_free( byte_stream* s )
{
    free( s->buf );
    s->buf = NULL;
}

uint64_t bs_push( byte_stream* s, const void* data, uint64_t len )
{
    if ( s->closed ) {
        return 0;
    }
    len = MIN( len, bs_available_capacity( s ) );
    const uint8_t* src = data;
    uint64_t tail = ( s->head + s->buffered ) % ( s->capacity ? s->capacity : 1 );
    uint64_t done = 0;
    while ( done < len ) {
        /* copy up to the end of the ring, then wrap around */
        const uint64_t chunk = MIN( len - done, s->capacity - tail );
        memcpy( s->buf + tail, src + done, chunk );
        done += chunk;
        tail = ( tail + chunk ) % s->capacity;
    }
    s->buffered += len;
    s->pushed += len;
    return len;
}

void bs_close( byte_stream* s )
{
    s->closed = true;
}

bool bs_is_closed( const byte_stream* s )
{
    return s->closed;
}

uint64_t bs_available_capacity( const byte_stream* s )
{
    return s->capacity - s->buffered;
}

uint64_t bs_bytes_pushed( const byte_stream* s )
{
    return s->pushed;
}

const uint8_t* bs_peek( const byte_stream* s, uint64_t* len )
{
    *len = MIN( s->buffered, s->capacity - s->head );
    return s->buf + s->head;
}

void bs_pop( byte_stream* s, uint64_t len )
{
    len = MIN( len, s->buffered );
    if ( len == 0 ) {
        return;
    }
    s->head = ( s->head + len ) % s->capacity;
    s->buffered -= len;
    s->popped += len;
}

uint64_t bs_read( byte_stream* s, void* out, uint64_t max_len )
{
    uint8_t* dst = out;
    uint64_t done = 0;
    while ( done < max_len && s->buffered > 0 ) {
        uint64_t avail;
        const uint8_t* p = bs_peek( s, &avail );
        const uint64_t chunk = MIN( avail, max_len - done );
        memcpy( dst + done, p, chunk );
        bs_pop( s, chunk );
        done += chunk;
    }
    return done;
}

bool bs_is_finished( const byte_stream* s )
{
    return s->closed && s->buffered == 0;
}

uint64_t bs_bytes_buffered( const byte_stream* s )
{
    return s->buffered;
}

uint64_t bs_bytes_popped( const byte_stream* s )
{
    return s->popped;
}

void bs_set_error( byte_stream* s )
{
    s->error = true;
}

bool bs_has_error( const byte_stream* s )
{
    return s->error;
}
