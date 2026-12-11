/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/* A growable, heap-allocated byte buffer (the C stand-in for std::string). */

#include <stddef.h>
#include <stdint.h>

typedef struct
{
    uint8_t* data;
    size_t len;
    size_t cap;
} bytes;

void bytes_init( bytes* b );
void bytes_free( bytes* b );
void bytes_clear( bytes* b );
void bytes_reserve( bytes* b, size_t cap );
void bytes_append( bytes* b, const void* data, size_t len );
void bytes_assign( bytes* b, const void* data, size_t len );
void bytes_copy( bytes* dst, const bytes* src );
/* Transfer ownership of src's storage to dst (dst is freed first, src becomes empty). */
void bytes_move( bytes* dst, bytes* src );
