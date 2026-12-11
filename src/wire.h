/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/* Big-endian (network byte order) readers/writers and the Internet checksum. */

#include "bytes.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- reading --- */
typedef struct
{
    const uint8_t* p;
    size_t len;
    bool error; /* set if we tried to read past the end */
} parser;

static inline parser parser_make( const void* data, size_t len )
{
    return (parser){ data, len, false };
}

uint8_t parse_u8( parser* r );
uint16_t parse_u16( parser* r );
uint32_t parse_u32( parser* r );
void parse_bytes( parser* r, void* out, size_t n );
void parse_skip( parser* r, size_t n );

/* --- writing --- */
void put_u8( bytes* b, uint8_t v );
void put_u16( bytes* b, uint16_t v );
void put_u32( bytes* b, uint32_t v );

/* --- RFC 1071 Internet checksum --- */
typedef struct
{
    uint32_t sum;
    bool odd; /* has an odd number of bytes been added so far? */
} inet_checksum;

static inline inet_checksum checksum_make( uint32_t initial )
{
    return (inet_checksum){ initial, false };
}

void checksum_add( inet_checksum* c, const void* data, size_t len );
uint16_t checksum_value( const inet_checksum* c );
