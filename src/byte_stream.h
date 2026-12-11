/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * ByteStream: a reliable, in-order, flow-controlled pipe of bytes with a fixed capacity.
 * One side writes (push/close), the other side reads (peek/pop).
 *
 * Implemented as a ring buffer of `capacity` bytes, so pushing and popping never move data.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct
{
    uint8_t* buf;
    uint64_t capacity;
    uint64_t head;     /* ring index of the first buffered byte */
    uint64_t buffered; /* number of bytes currently buffered */
    uint64_t pushed;   /* total bytes ever pushed */
    uint64_t popped;   /* total bytes ever popped */
    bool closed;
    bool error;
} byte_stream;

void bs_init( byte_stream* s, uint64_t capacity );
void bs_free( byte_stream* s );

/* --- Writer side --- */
/* Push as much of data as fits; returns the number of bytes accepted. */
uint64_t bs_push( byte_stream* s, const void* data, uint64_t len );
void bs_close( byte_stream* s );
bool bs_is_closed( const byte_stream* s );
uint64_t bs_available_capacity( const byte_stream* s );
uint64_t bs_bytes_pushed( const byte_stream* s );

/* --- Reader side --- */
/* Return a pointer to the next contiguous run of buffered bytes and store its length in *len.
 * (Because of the ring buffer this may be shorter than bs_bytes_buffered().) */
const uint8_t* bs_peek( const byte_stream* s, uint64_t* len );
void bs_pop( byte_stream* s, uint64_t len );
/* Copy up to max_len bytes out (peek + pop in a loop). Returns number of bytes copied. */
uint64_t bs_read( byte_stream* s, void* out, uint64_t max_len );
bool bs_is_finished( const byte_stream* s );
uint64_t bs_bytes_buffered( const byte_stream* s );
uint64_t bs_bytes_popped( const byte_stream* s );

/* --- Either side --- */
void bs_set_error( byte_stream* s );
bool bs_has_error( const byte_stream* s );
