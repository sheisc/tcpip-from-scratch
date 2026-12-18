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

TEST( error_roundtrip_time_exceeded )
{
    /* a probe from A to B dies at router R; R quotes it back to A */
    const uint32_t R = 0xc0a80101u;
    ipv4_datagram probe, err;
    ipv4_datagram_init( &probe );
    ipv4_datagram_init( &err );
    icmp_make_echo_request( A, B, 0x4242, 9, "0123456789abcdef", 16, &probe );
    probe.header.ttl = 1;
    ipv4_compute_checksum( &probe.header );
    icmp_make_error( R, ICMP_TIME_EXCEEDED, 0, &probe, &err );
    CHECK_EQ( err.header.src, R );
    CHECK_EQ( err.header.dst, A );
    CHECK_EQ( err.payload.len, 8 + 20 + 8 ); /* only the first 8 payload bytes are quoted */
    CHECK( icmp_checksum_ok( &err ) );

    icmp_error e;
    CHECK( icmp_parse_error( &err, &e ) );
    CHECK_EQ( e.type, ICMP_TIME_EXCEEDED );
    CHECK_EQ( e.code, 0 );
    CHECK_EQ( e.orig.src, A );
    CHECK_EQ( e.orig.dst, B );
    CHECK_EQ( e.orig.proto, IPV4_PROTO_ICMP );
    CHECK_EQ( e.orig.ttl, 1 );
    CHECK_EQ( e.orig.len, 20 + 8 + 16 ); /* the original length, not the quoted one */
    CHECK_EQ( e.orig_len, 8 );
    CHECK_EQ( e.orig_data[0], ICMP_ECHO_REQUEST );
    CHECK_EQ( e.orig_data[4] << 8 | e.orig_data[5], 0x4242 );
    CHECK_EQ( e.orig_data[6] << 8 | e.orig_data[7], 9 );

    /* an echo reply is not an error, and an error is not an echo reply */
    CHECK( !icmp_parse_echo_reply( &err, NULL, NULL, NULL, NULL ) );
    ipv4_datagram rep;
    ipv4_datagram_init( &rep );
    CHECK( icmp_make_echo_reply( &probe, &rep ) );
    CHECK( !icmp_parse_error( &rep, &e ) );

    ipv4_datagram_free( &rep );
    ipv4_datagram_free( &err );
    ipv4_datagram_free( &probe );
}

TEST( error_parser_rejects_bad_messages )
{
    ipv4_datagram probe, err;
    ipv4_datagram_init( &probe );
    ipv4_datagram_init( &err );
    icmp_make_echo_request( A, B, 1, 1, "xxxxxxxx", 8, &probe );
    icmp_make_error( B, ICMP_DEST_UNREACHABLE, ICMP_UNREACH_PORT, &probe, &err );
    icmp_error e;
    CHECK( icmp_parse_error( &err, &e ) );
    CHECK_EQ( e.type, ICMP_DEST_UNREACHABLE );
    CHECK_EQ( e.code, ICMP_UNREACH_PORT );

    err.payload.data[10] ^= 1; /* corrupt: checksum fails */
    CHECK( !icmp_parse_error( &err, &e ) );
    err.payload.data[10] ^= 1;

    err.payload.len -= 1; /* fewer than 8 quoted payload bytes */
    CHECK( !icmp_parse_error( &err, &e ) );
    err.payload.len += 1;

    err.header.proto = IPV4_PROTO_UDP;
    CHECK( !icmp_parse_error( &err, &e ) );

    ipv4_datagram_free( &err );
    ipv4_datagram_free( &probe );
}

int main( void )
{
    RUN( echo_request_format );
    RUN( request_reply_roundtrip );
    RUN( reply_parser_rejects_bad_messages );
    RUN( reply_maker_rejects_bad_requests );
    RUN( error_roundtrip_time_exceeded );
    RUN( error_parser_rejects_bad_messages );
    return test_summary( "test_icmp" );
}
