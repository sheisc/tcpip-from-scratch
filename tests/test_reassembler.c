// SPDX-License-Identifier: GPL-2.0-only
#include "reassembler.h"
#include "test.h"
#include "util.h"

#include <stdlib.h>

/* Insert a C string. */
static void ins( reassembler* r, uint64_t idx, const char* s, bool last )
{
    reassembler_insert( r, idx, s, strlen( s ), last );
}

/* Pop everything available from the output and compare. */
#define CHECK_OUTPUT( r, expected )                                                                                \
    do {                                                                                                           \
        char out_[256];                                                                                            \
        const uint64_t n_ = bs_read( &( r )->output, out_, sizeof out_ );                                          \
        CHECK_BYTES( out_, n_, expected );                                                                         \
    } while ( 0 )

TEST( in_order )
{
    reassembler r;
    reassembler_init( &r, 65000 );
    ins( &r, 0, "abcd", false );
    CHECK_OUTPUT( &r, "abcd" );
    ins( &r, 4, "efgh", true );
    CHECK_OUTPUT( &r, "efgh" );
    CHECK( bs_is_finished( &r.output ) );
    reassembler_free( &r );
}

TEST( holes )
{
    reassembler r;
    reassembler_init( &r, 65000 );
    ins( &r, 1, "b", false );
    CHECK_OUTPUT( &r, "" );
    CHECK_EQ( reassembler_bytes_pending( &r ), 1 );
    ins( &r, 0, "a", false );
    CHECK_OUTPUT( &r, "ab" );
    CHECK_EQ( reassembler_bytes_pending( &r ), 0 );

    ins( &r, 4, "e", true ); /* last substring arrives first */
    ins( &r, 3, "d", false );
    CHECK_OUTPUT( &r, "" );
    CHECK( !bs_is_closed( &r.output ) );
    ins( &r, 2, "c", false );
    CHECK_OUTPUT( &r, "cde" );
    CHECK( bs_is_finished( &r.output ) );
    reassembler_free( &r );
}

TEST( overlapping_and_duplicates )
{
    reassembler r;
    reassembler_init( &r, 65000 );
    ins( &r, 2, "cdef", false );
    ins( &r, 4, "efgh", false ); /* overlaps the stored piece */
    CHECK_EQ( reassembler_bytes_pending( &r ), 6 );
    ins( &r, 0, "abc", false );
    CHECK_OUTPUT( &r, "abcdefgh" );
    ins( &r, 3, "dxf", false ); /* already written: ignored */
    ins( &r, 8, "i", false );
    CHECK_OUTPUT( &r, "i" );
    reassembler_free( &r );
}

TEST( capacity_discards )
{
    reassembler r;
    reassembler_init( &r, 2 );
    ins( &r, 0, "ab", false );
    CHECK_EQ( bs_bytes_buffered( &r.output ), 2 );
    ins( &r, 2, "cd", false ); /* no room: discarded */
    CHECK_OUTPUT( &r, "ab" );
    ins( &r, 2, "cd", false );
    CHECK_OUTPUT( &r, "cd" );
    ins( &r, 1, "bcdefg", false ); /* only "ef" fits */
    CHECK_OUTPUT( &r, "ef" );
    CHECK_EQ( reassembler_bytes_pending( &r ), 0 );
    reassembler_free( &r );
}

TEST( last_beyond_capacity_does_not_close )
{
    reassembler r;
    reassembler_init( &r, 3 );
    ins( &r, 0, "abcde", true ); /* only "abc" fits, so the stream can't be finished yet */
    CHECK_OUTPUT( &r, "abc" );
    CHECK( !bs_is_closed( &r.output ) );
    ins( &r, 3, "de", false );
    CHECK_OUTPUT( &r, "de" );
    CHECK( bs_is_finished( &r.output ) );
    reassembler_free( &r );
}

TEST( empty_last )
{
    reassembler r;
    reassembler_init( &r, 10 );
    ins( &r, 0, "", true );
    CHECK( bs_is_closed( &r.output ) );
    reassembler_free( &r );
}

TEST( random_shuffle )
{
    /* split a long stream into random overlapping pieces, insert in random order */
    enum
    {
        LEN = 20000,
        PIECES = 4000,
        CAP = LEN
    };
    static uint8_t data[LEN];
    for ( int i = 0; i < LEN; ++i ) {
        data[i] = (uint8_t)rand();
    }
    struct
    {
        uint64_t start, len;
    } pieces[PIECES];
    srand( 7 );
    for ( int i = 0; i < PIECES; ++i ) {
        pieces[i].start = (uint64_t)( i * ( LEN / PIECES ) );
        pieces[i].len = MIN( (uint64_t)( LEN / PIECES + rand() % 10 ), LEN - pieces[i].start );
    }
    for ( int i = PIECES - 1; i > 0; --i ) { /* shuffle */
        const int j = rand() % ( i + 1 );
        const uint64_t s = pieces[i].start, l = pieces[i].len;
        pieces[i] = pieces[j];
        pieces[j].start = s;
        pieces[j].len = l;
    }
    reassembler r;
    reassembler_init( &r, CAP );
    for ( int i = 0; i < PIECES; ++i ) {
        reassembler_insert(
          &r, pieces[i].start, data + pieces[i].start, pieces[i].len, pieces[i].start + pieces[i].len == LEN );
    }
    static uint8_t out[LEN];
    CHECK_EQ( bs_read( &r.output, out, LEN ), LEN );
    CHECK( memcmp( out, data, LEN ) == 0 );
    CHECK( bs_is_finished( &r.output ) );
    reassembler_free( &r );
}

int main( void )
{
    RUN( in_order );
    RUN( holes );
    RUN( overlapping_and_duplicates );
    RUN( capacity_discards );
    RUN( last_beyond_capacity_does_not_close );
    RUN( empty_last );
    RUN( random_shuffle );
    return test_summary( "test_reassembler" );
}
