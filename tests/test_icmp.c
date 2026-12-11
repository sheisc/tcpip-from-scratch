// SPDX-License-Identifier: GPL-2.0-only
#include "icmp.h"
#include "test.h"
#include "wire.h"

#define A 0x0a000001u
#define B 0x08080808u

static bool icmp_checksum_ok( const ipv4_datagram* d )
{
    inet_checksum c = checksum_make( 0 );
    checksum_add( &c, d->payload.data, d->payload.len );
    return checksum_value( &c ) == 0;
}

TEST( echo_request_format )
{
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    icmp_make_echo_request( A, B, 0x1234, 7, "abcd", 4, &d );

    CHECK_EQ( d.header.proto, IPV4_PROTO_ICMP );
    CHECK_EQ( d.header.src, A );
    CHECK_EQ( d.header.dst, B );
    CHECK_EQ( d.header.len, 20 + 8 + 4 );
    const uint8_t expected[] = { ICMP_ECHO_REQUEST, 0, 0, 0, 0x12, 0x34, 0, 7, 'a', 'b', 'c', 'd' };
    CHECK_EQ( d.payload.len, sizeof expected );
    CHECK( memcmp( d.payload.data, expected, 2 ) == 0 );         /* type, code */
    CHECK( memcmp( d.payload.data + 4, expected + 4, 8 ) == 0 ); /* id, seq, data */
    CHECK( icmp_checksum_ok( &d ) );

    /* survives the IPv4 wire format */
    bytes wire;
    bytes_init( &wire );
    ipv4_datagram_serialize( &d, &wire );
    ipv4_datagram e;
    ipv4_datagram_init( &e );
    CHECK( ipv4_datagram_parse( &e, wire.data, wire.len ) );
    CHECK_EQ( e.payload.len, 12 );

    ipv4_datagram_free( &e );
    bytes_free( &wire );
    ipv4_datagram_free( &d );
}

TEST( request_reply_roundtrip )
{
    /* our request -> (the far end's) reply -> we parse it */
    ipv4_datagram req, rep;
    ipv4_datagram_init( &req );
    ipv4_datagram_init( &rep );
    icmp_make_echo_request( A, B, 0xbeef, 42, "payload!", 8, &req );
    CHECK( icmp_make_echo_reply( &req, &rep ) );
    CHECK_EQ( rep.header.src, B ); /* addresses swapped */
    CHECK_EQ( rep.header.dst, A );
    CHECK( icmp_checksum_ok( &rep ) );

    uint16_t id = 0, seq = 0;
    const uint8_t* data = NULL;
    size_t len = 0;
    CHECK( icmp_parse_echo_reply( &rep, &id, &seq, &data, &len ) );
    CHECK_EQ( id, 0xbeef );
    CHECK_EQ( seq, 42 );
    CHECK_BYTES( data, len, "payload!" );

    ipv4_datagram_free( &req );
    ipv4_datagram_free( &rep );
}

TEST( reply_parser_rejects_bad_messages )
{
    ipv4_datagram req, rep;
    ipv4_datagram_init( &req );
    ipv4_datagram_init( &rep );
    icmp_make_echo_request( A, B, 1, 1, "x", 1, &req );
    CHECK( !icmp_parse_echo_reply( &req, NULL, NULL, NULL, NULL ) ); /* a request is not a reply */
    ipv4_datagram empty;
    ipv4_datagram_init( &empty ); /* default protocol is TCP, no payload */
    CHECK( !icmp_make_echo_reply( &empty, &rep ) );
    ipv4_datagram_free( &empty );

    icmp_make_echo_reply( &req, &rep );
    rep.payload.data[8] ^= 1; /* corrupt the data: checksum fails */
    CHECK( !icmp_parse_echo_reply( &rep, NULL, NULL, NULL, NULL ) );
    rep.payload.data[8] ^= 1;
    CHECK( icmp_parse_echo_reply( &rep, NULL, NULL, NULL, NULL ) );

    rep.header.proto = IPV4_PROTO_UDP; /* not ICMP at all */
    CHECK( !icmp_parse_echo_reply( &rep, NULL, NULL, NULL, NULL ) );
    rep.header.proto = IPV4_PROTO_ICMP;
    rep.payload.len = 7; /* shorter than the ICMP header */
    CHECK( !icmp_parse_echo_reply( &rep, NULL, NULL, NULL, NULL ) );

    ipv4_datagram_free( &req );
    ipv4_datagram_free( &rep );
}

TEST( reply_maker_rejects_bad_requests )
{
    ipv4_datagram req, rep;
    ipv4_datagram_init( &req );
    ipv4_datagram_init( &rep );
    icmp_make_echo_request( A, B, 1, 1, "ping", 4, &req );

    req.payload.data[10] ^= 1; /* bad checksum */
    CHECK( !icmp_make_echo_reply( &req, &rep ) );
    req.payload.data[10] ^= 1;
    req.payload.data[1] = 1; /* nonzero code */
    CHECK( !icmp_make_echo_reply( &req, &rep ) );

    ipv4_datagram_free( &req );
    ipv4_datagram_free( &rep );
}

int main( void )
{
    RUN( echo_request_format );
    RUN( request_reply_roundtrip );
    RUN( reply_parser_rejects_bad_messages );
    RUN( reply_maker_rejects_bad_requests );
    return test_summary( "test_icmp" );
}
