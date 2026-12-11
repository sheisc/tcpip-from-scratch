// SPDX-License-Identifier: GPL-2.0-only
#include "test.h"
#include "wrap32.h"

#include <stdlib.h>

TEST( wrap )
{
    CHECK_EQ( wrap32( 3ULL * ( 1ULL << 32 ), 0 ), 0 );
    CHECK_EQ( wrap32( 3ULL * ( 1ULL << 32 ) + 17, 15 ), 32 );
    CHECK_EQ( wrap32( 7ULL * ( 1ULL << 32 ) - 2, 15 ), 13 );
}

TEST( unwrap )
{
    /* unwrap the first byte after ISN */
    CHECK_EQ( unwrap32( 1, 0, 0 ), 1 );
    /* unwrap the first byte after the first wrap */
    CHECK_EQ( unwrap32( 1, 0, UINT32_MAX ), ( 1ULL << 32 ) + 1 );
    /* unwrap the last byte before the third wrap */
    CHECK_EQ( unwrap32( UINT32_MAX - 1, 0, 3 * ( 1ULL << 32 ) ), 3 * ( 1ULL << 32 ) - 2 );
    /* unwrap the 10th from last byte before the third wrap */
    CHECK_EQ( unwrap32( UINT32_MAX - 10, 0, 3 * ( 1ULL << 32 ) ), 3 * ( 1ULL << 32 ) - 11 );
    /* non-zero ISN */
    CHECK_EQ( unwrap32( UINT32_MAX, 10, 3 * ( 1ULL << 32 ) ), 3 * ( 1ULL << 32 ) - 11 );
    /* big unwrap */
    CHECK_EQ( unwrap32( UINT32_MAX, 0, 0 ), UINT32_MAX );
    /* unwrap a non-zero ISN at its own position */
    CHECK_EQ( unwrap32( 16, 16, 0 ), 0 );
    /* checkpoint near the top: must not overflow past 2^64 */
    CHECK_EQ( unwrap32( 0, 0, UINT64_MAX ), UINT64_MAX - UINT32_MAX );
}

TEST( roundtrip_random )
{
    srand( 42 );
    for ( int i = 0; i < 200000; ++i ) {
        const uint32_t isn = (uint32_t)rand() * 2654435761U;
        const uint64_t val = ( (uint64_t)rand() << 31 ^ (uint64_t)rand() ) & ( ( 1ULL << 63 ) - 1 );
        const uint64_t offset = (uint64_t)( rand() % ( 1 << 30 ) );
        const uint32_t w = wrap32( val, isn );
        if ( unwrap32( w, isn, val + offset ) != val
             || unwrap32( w, isn, val >= offset ? val - offset : 0 ) != val ) {
            CHECK( 0 && "roundtrip failed" );
            return;
        }
    }
    CHECK( 1 );
}

int main( void )
{
    RUN( wrap );
    RUN( unwrap );
    RUN( roundtrip_random );
    return test_summary( "test_wrap32" );
}
