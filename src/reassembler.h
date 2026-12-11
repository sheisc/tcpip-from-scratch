/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * Reassembler: accepts possibly out-of-order, overlapping substrings of a byte stream
 * (each tagged with the stream index of its first byte) and writes them, in order,
 * into its output ByteStream as soon as they become contiguous.
 *
 * Bytes beyond the output's available capacity are discarded. Bytes that fit but
 * can't be written yet (because of a gap) are stored until the gap is filled.
 *
 * Storage: a ring of `capacity` bytes addressed by (stream index % capacity) plus a
 * "present" flag per slot. Every byte the Reassembler may store lies in the window
 * [next index, next index + available capacity), which is never wider than the
 * capacity, so slots never collide.
 */

#include "byte_stream.h"

typedef struct
{
    byte_stream output;
    uint8_t* store;   /* ring of pending bytes */
    bool* present;    /* present[i]: store[i] holds a pending byte */
    uint64_t pending; /* number of pending bytes */
    bool has_end;     /* do we know where the stream ends? */
    uint64_t end_index;
} reassembler;

void reassembler_init( reassembler* r, uint64_t capacity );
void reassembler_free( reassembler* r );

void reassembler_insert( reassembler* r, uint64_t first_index, const void* data, uint64_t len, bool is_last );

/* Bytes stored in the Reassembler itself (for testing). */
uint64_t reassembler_bytes_pending( const reassembler* r );
