// SPDX-License-Identifier: GPL-2.0-only
#include "byte_stream.h"
#include "test.h"
#include "util.h"

#include <stdlib.h>

static uint64_t peek_all( byte_stream* s, char* out )
{
    /* peek may return only part (ring wrap); gather everything without popping */
    uint64_t total = 0, len;
    const uint8_t* p = bs_peek( s, &len );
    memcpy( out, p, len );
    total = len;
    if ( total < bs_bytes_buffered( s ) ) {
        memcpy( out + total, s->buf, bs_bytes_buffered( s ) - total );
        total = bs_bytes_buffered( s );
    }
    return total;
}

TEST( basics )
{
    byte_stream s;
    bs_init( &s, 15 );
    CHECK( !bs_is_closed( &s ) );
    CHECK( !bs_is_finished( &s ) );
    CHECK_EQ( bs_available_capacity( &s ), 15 );
    bs_close( &s );
    CHECK( bs_is_closed( &s ) );
    CHECK( bs_is_finished( &s ) );
    CHECK_EQ( bs_bytes_pushed( &s ), 0 );
    bs_free( &s );
}

TEST( one_write )
{
    byte_stream s;
    bs_init( &s, 15 );
    CHECK_EQ( bs_push( &s, "cat", 3 ), 3 );
    CHECK_EQ( bs_bytes_buffered( &s ), 3 );
    CHECK_EQ( bs_available_capacity( &s ), 12 );
    char buf[16];
    CHECK_BYTES( buf, peek_all( &s, buf ), "cat" );
    bs_pop( &s, 2 );
    CHECK_BYTES( buf, peek_all( &s, buf ), "t" );
    CHECK_EQ( bs_bytes_popped( &s ), 2 );
    bs_close( &s );
    CHECK( !bs_is_finished( &s ) );
    bs_pop( &s, 1 );
    CHECK( bs_is_finished( &s ) );
    bs_free( &s );
}

TEST( capacity_limits_push )
{
    byte_stream s;
    bs_init( &s, 2 );
    CHECK_EQ( bs_push( &s, "cat", 3 ), 2 );
    CHECK_EQ( bs_available_capacity( &s ), 0 );
    CHECK_EQ( bs_push( &s, "t", 1 ), 0 );
    char buf[4];
    CHECK_BYTES( buf, peek_all( &s, buf ), "ca" );
    bs_pop( &s, 1 );
    CHECK_EQ( bs_push( &s, "tac", 3 ), 1 );
    CHECK_BYTES( buf, peek_all( &s, buf ), "at" );
    CHECK_EQ( bs_bytes_pushed( &s ), 3 );
    bs_free( &s );
}

TEST( push_after_close_is_ignored )
{
    byte_stream s;
    bs_init( &s, 10 );
    bs_push( &s, "hi", 2 );
    bs_close( &s );
    CHECK_EQ( bs_push( &s, "more", 4 ), 0 );
    CHECK_EQ( bs_bytes_pushed( &s ), 2 );
    bs_free( &s );
}

TEST( push_after_error_still_works )
{
    /* the TCPSender must still be able to send an RST segment with payload */
    byte_stream s;
    bs_init( &s, 10 );
    bs_set_error( &s );
    CHECK( bs_has_error( &s ) );
    CHECK_EQ( bs_push( &s, "hello", 5 ), 5 );
    bs_free( &s );
}

TEST( ring_wraparound )
{
    byte_stream s;
    bs_init( &s, 4 );
    bs_push( &s, "abc", 3 );
    bs_pop( &s, 2 );
    bs_push( &s, "def", 3 ); /* wraps: ring holds c,d | e,f */
    uint64_t len;
    const uint8_t* p = bs_peek( &s, &len );
    CHECK( len >= 1 );
    CHECK_EQ( p[0], 'c' );
    char out[8];
    CHECK_EQ( bs_read( &s, out, sizeof out ), 4 );
    CHECK_BYTES( out, 4, "cdef" );
    bs_free( &s );
}

TEST( stress_random )
{
    /* push and pop random amounts and check the bytes come out in order */
    enum
    {
        CAP = 97,
        TOTAL = 200000
    };
    byte_stream s;
    bs_init( &s, CAP );
    uint64_t next_in = 0, next_out = 0;
    srand( 144 );
    while ( next_out < TOTAL ) {
        uint8_t chunk[200];
        const uint64_t n = MIN( (uint64_t)( rand() % 150 ), TOTAL - next_in );
        for ( uint64_t i = 0; i < n; ++i ) {
            chunk[i] = (uint8_t)( ( next_in + i ) * 7 );
        }
        next_in += bs_push( &s, chunk, n );
        uint8_t out[200];
        const uint64_t got = bs_read( &s, out, (uint64_t)( rand() % 150 ) );
        for ( uint64_t i = 0; i < got; ++i ) {
            if ( out[i] != (uint8_t)( ( next_out + i ) * 7 ) ) {
                CHECK( 0 && "byte mismatch" );
                bs_free( &s );
                return;
            }
        }
        next_out += got;
    }
    CHECK_EQ( bs_bytes_popped( &s ), TOTAL );
    bs_free( &s );
}

int main( void )
{
    RUN( basics );
    RUN( one_write );
    RUN( capacity_limits_push );
    RUN( push_after_close_is_ignored );
    RUN( push_after_error_still_works );
    RUN( ring_wraparound );
    RUN( stress_random );
    return test_summary( "test_byte_stream" );
}
