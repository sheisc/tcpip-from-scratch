/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/* Small helpers shared by the whole project. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MIN( a, b ) ( ( a ) < ( b ) ? ( a ) : ( b ) )
#define MAX( a, b ) ( ( a ) > ( b ) ? ( a ) : ( b ) )

/* Print a message (printf-style) plus strerror(errno) if errno is set, then exit(1). */
_Noreturn void die( const char* fmt, ... ) __attribute__( ( format( printf, 1, 2 ) ) );

/* malloc/calloc/realloc that exit on failure. */
void* xmalloc( size_t n );
void* xcalloc( size_t count, size_t n );
void* xrealloc( void* p, size_t n );

/* Monotonic time in milliseconds. */
uint64_t timestamp_ms( void );

/* Random 32-bit value from the kernel (used for ISNs, ports, MAC addresses). */
uint32_t random_u32( void );

/* Format an IPv4 address (host byte order) as dotted-quad into a static buffer. Not reentrant. */
const char* ip_to_string( uint32_t ip );
