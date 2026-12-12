// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_receiver.h"
#include "test.h"

static tcp_sender_message seg( uint32_t seqno, bool syn, const char* payload, bool fin )
{
    tcp_sender_message m;
    tcp_sender_message_init( &m );
    m.seqno = seqno;
    m.SYN = syn;
    m.FIN = fin;
    bytes_assign( &m.payload, payload, strlen( payload ) );
    return m;
}

static void recv_seg( tcp_receiver* r, uint32_t seqno, bool syn, const char* payload, bool fin )
{
    tcp_sender_message m = seg( seqno, syn, payload, fin );
    tcp_receiver_receive( r, &m );
    tcp_sender_message_free( &m );
}

#define CHECK_READ( r, expected )                                                                                  \
    do {                                                                                                           \
        char out_[256];                                                                                            \
        const uint64_t n_ = bs_read( tcp_receiver_stream( r ), out_, sizeof out_ );                                \
        CHECK_BYTES( out_, n_, expected );                                                                         \
    } while ( 0 )

TEST( connect )
{
    tcp_receiver r;
    tcp_receiver_init( &r, 4000 );
    CHECK( !tcp_receiver_send( &r ).has_ackno );
    CHECK_EQ( tcp_receiver_send( &r ).window_size, 4000 );

    recv_seg( &r, 0, true, "", false );
    CHECK( tcp_receiver_send( &r ).has_ackno );
    CHECK_EQ( tcp_receiver_send( &r ).ackno, 1 );
    tcp_receiver_free( &r );
}

TEST( data_before_syn_is_ignored )
{
    tcp_receiver r;
    tcp_receiver_init( &r, 4000 );
    recv_seg( &r, 893475, false, "hello", false );
    CHECK( !tcp_receiver_send( &r ).has_ackno );
    CHECK_EQ( bs_bytes_pushed( tcp_receiver_stream( &r ) ), 0 );
    tcp_receiver_free( &r );
}

TEST( transmit_and_reorder )
{
    tcp_receiver r;
    tcp_receiver_init( &r, 4000 );
    const uint32_t isn = 0xfffffff0u; /* close to wrapping */
    recv_seg( &r, isn, true, "", false );
    recv_seg( &r, isn + 5, false, "efgh", false ); /* out of order */
    CHECK_EQ( tcp_receiver_send( &r ).ackno, isn + 1 );
    recv_seg( &r, isn + 1, false, "abcd", false );
    CHECK_EQ( tcp_receiver_send( &r ).ackno, isn + 9 ); /* wraps past 2^32 */
    CHECK_READ( &r, "abcdefgh" );
    tcp_receiver_free( &r );
}

TEST( segment_at_isn_without_syn_is_invalid )
{
    tcp_receiver r;
    tcp_receiver_init( &r, 4000 );
    recv_seg( &r, 100, true, "", false );
    recv_seg( &r, 100, false, "x", false ); /* would be stream index -1 */
    CHECK_EQ( bs_bytes_pushed( tcp_receiver_stream( &r ) ), 0 );
    tcp_receiver_free( &r );
}

TEST( window_shrinks_and_grows )
{
    tcp_receiver r;
    tcp_receiver_init( &r, 10 );
    recv_seg( &r, 0, true, "abcd", false ); /* SYN with payload */
    CHECK_EQ( tcp_receiver_send( &r ).ackno, 5 );
    CHECK_EQ( tcp_receiver_send( &r ).window_size, 6 );
    CHECK_READ( &r, "abcd" );
    CHECK_EQ( tcp_receiver_send( &r ).window_size, 10 );
    tcp_receiver_free( &r );
}

TEST( window_is_the_free_space_in_bytes )
{
    /* the receiver reports its real free space; fitting it into the 16-bit header field (with
     * window scaling) is tcp_peer's job, tested in test_tcp_options */
    tcp_receiver r;
    tcp_receiver_init( &r, 1000000 );
    CHECK_EQ( tcp_receiver_send( &r ).window_size, 1000000 );
    tcp_receiver_free( &r );
}

TEST( fin_is_acknowledged )
{
    tcp_receiver r;
    tcp_receiver_init( &r, 4000 );
    recv_seg( &r, 5, true, "", false );
    recv_seg( &r, 6, false, "hi", true );
    CHECK_EQ( tcp_receiver_send( &r ).ackno, 5 + 1 + 2 + 1 ); /* SYN + 2 bytes + FIN */
    CHECK( bs_is_closed( tcp_receiver_stream( &r ) ) );
    tcp_receiver_free( &r );
}

TEST( rst_sets_error )
{
    tcp_receiver r;
    tcp_receiver_init( &r, 4000 );
    tcp_sender_message m = seg( 0, false, "", false );
    m.RST = true;
    tcp_receiver_receive( &r, &m );
    tcp_sender_message_free( &m );
    CHECK( bs_has_error( tcp_receiver_stream( &r ) ) );
    CHECK( tcp_receiver_send( &r ).RST );
    tcp_receiver_free( &r );
}

int main( void )
{
    RUN( connect );
    RUN( data_before_syn_is_ignored );
    RUN( transmit_and_reorder );
    RUN( segment_at_isn_without_syn_is_invalid );
    RUN( window_shrinks_and_grows );
    RUN( window_is_the_free_space_in_bytes );
    RUN( fin_is_acknowledged );
    RUN( rst_sets_error );
    return test_summary( "test_tcp_receiver" );
}
