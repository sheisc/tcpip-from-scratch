// SPDX-License-Identifier: GPL-2.0-only
#include "dns.h"
#include "ipv4.h"
#include "test.h"
#include "udp.h"

TEST( udp_in_ip_roundtrip )
{
    ipv4_datagram d, e;
    ipv4_datagram_init( &d );
    ipv4_datagram_init( &e );
    udp_wrap_in_ip( 0x0a000001, 5353, 0x08080808, 53, "hello", 5, &d );
    CHECK_EQ( d.header.proto, IPV4_PROTO_UDP );
    CHECK_EQ( d.header.len, 20 + 8 + 5 );

    /* through the wire format and back, as the receiver would see it */
    bytes wire;
    bytes_init( &wire );
    ipv4_datagram_serialize( &d, &wire );
    CHECK( ipv4_datagram_parse( &e, wire.data, wire.len ) );

    udp_datagram u;
    udp_datagram_init( &u );
    CHECK( udp_datagram_parse( &u, e.payload.data, e.payload.len, ipv4_pseudo_checksum( &e.header ) ) );
    CHECK_EQ( u.src_port, 5353 );
    CHECK_EQ( u.dst_port, 53 );
    CHECK_EQ( u.length, 13 );
    CHECK( u.cksum != 0 );
    CHECK_BYTES( u.payload.data, u.payload.len, "hello" );

    udp_datagram_free( &u );
    bytes_free( &wire );
    ipv4_datagram_free( &d );
    ipv4_datagram_free( &e );
}

TEST( udp_checksum_detects_corruption )
{
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    udp_wrap_in_ip( 0x0a000001, 1000, 0x0a000002, 2000, "payload", 7, &d );
    const uint32_t pseudo = ipv4_pseudo_checksum( &d.header );
    udp_datagram u;
    udp_datagram_init( &u );

    d.payload.data[10] ^= 0x01; /* flip a payload bit */
    CHECK( !udp_datagram_parse( &u, d.payload.data, d.payload.len, pseudo ) );
    d.payload.data[10] ^= 0x01;
    CHECK( udp_datagram_parse( &u, d.payload.data, d.payload.len, pseudo ) );

    /* the pseudo-header matters: same bytes, different destination IP => rejected */
    ipv4_header other = d.header;
    other.dst = 0x0a000003;
    CHECK( !udp_datagram_parse( &u, d.payload.data, d.payload.len, ipv4_pseudo_checksum( &other ) ) );

    udp_datagram_free( &u );
    ipv4_datagram_free( &d );
}

TEST( udp_zero_checksum_means_none )
{
    /* IPv4 allows a sender to skip the checksum by sending 0 */
    const uint8_t raw[] = { 0x03, 0xe8, 0x07, 0xd0, 0x00, 0x0a, 0x00, 0x00, 'h', 'i' };
    udp_datagram u;
    udp_datagram_init( &u );
    CHECK( udp_datagram_parse( &u, raw, sizeof raw, 12345 /* any pseudo sum */ ) );
    CHECK_BYTES( u.payload.data, u.payload.len, "hi" );
    udp_datagram_free( &u );
}

TEST( udp_length_field_is_checked )
{
    uint8_t raw[] = { 0, 1, 0, 2, 0x00, 0x0c, 0, 0, 'a', 'b' }; /* claims 12 bytes, has 10 */
    udp_datagram u;
    udp_datagram_init( &u );
    CHECK( !udp_datagram_parse( &u, raw, sizeof raw, 0 ) );
    raw[5] = 7; /* shorter than the header itself */
    CHECK( !udp_datagram_parse( &u, raw, sizeof raw, 0 ) );
    raw[5] = 9; /* trailing bytes beyond the length are ignored */
    CHECK( udp_datagram_parse( &u, raw, sizeof raw, 0 ) );
    CHECK_EQ( u.payload.len, 1 );
    CHECK( !udp_datagram_parse( &u, raw, 5, 0 ) ); /* truncated header */
    udp_datagram_free( &u );
}

/* ---- DNS ---- */

TEST( dns_query_format )
{
    bytes q;
    bytes_init( &q );
    CHECK( dns_build_query( 0xabcd, "ab.c", &q ) );
    const uint8_t expected[] = {
        0xab, 0xcd, 0x01, 0x00, 0,   1, 0, 0, 0, 0, 0, 0, /* header: id, RD, 1 question */
        2,    'a',  'b',  1,    'c', 0,                   /* name */
        0,    1,    0,    1,                              /* type A, class IN */
    };
    CHECK_EQ( q.len, sizeof expected );
    CHECK( q.len == sizeof expected && memcmp( q.data, expected, q.len ) == 0 );

    bytes_clear( &q );
    CHECK( !dns_build_query( 1, "a..b", &q ) ); /* empty label */
    bytes_free( &q );
}

TEST( dns_parse_cname_and_compression )
{
    /* reply to "www.x.org": CNAME -> x.org (compressed), then A 1.2.3.4 and A 5.6.7.8 */
    const uint8_t r[] = {
        0x12, 0x34, 0x81, 0x80, 0, 1,   0, 3,   0,   0,   0, 0, /* id, response+RD+RA, 1 q, 3 answers */
        3,    'w',  'w',  'w',  1, 'x', 3, 'o', 'r', 'g', 0, 0, 1,    0,  1,    /* question at offset 12 */
        0xc0, 12,   0,    5,    0, 1,   0, 0,   0,   60,  0, 2, 0xc0, 16,       /* CNAME -> pointer to "x.org" */
        0xc0, 16,   0,    1,    0, 1,   0, 0,   1,   0,   0, 4, 1,    2,  3, 4, /* A 1.2.3.4 ttl 256 */
        0xc0, 16,   0,    1,    0, 1,   0, 0,   1,   0,   0, 4, 5,    6,  7, 8, /* A 5.6.7.8 */
    };
    dns_answer a;
    CHECK( dns_parse_response( r, sizeof r, &a ) );
    CHECK_EQ( a.id, 0x1234 );
    CHECK_EQ( a.rcode, 0 );
    CHECK_EQ( a.n_addrs, 2 );
    CHECK_EQ( a.addrs[0], 0x01020304 );
    CHECK_EQ( a.addrs[1], 0x05060708 );
    CHECK_EQ( a.ttls[0], 256 );

    CHECK( !dns_parse_response( r, sizeof r - 3, &a ) ); /* truncated rdata */
}

TEST( dns_parse_errors )
{
    const uint8_t nxdomain[] = { 0, 1, 0x81, 0x83, 0, 0, 0, 0, 0, 0, 0, 0 };
    dns_answer a;
    CHECK( dns_parse_response( nxdomain, sizeof nxdomain, &a ) );
    CHECK_EQ( a.rcode, 3 );
    CHECK_EQ( a.n_addrs, 0 );

    const uint8_t query[] = { 0, 1, 0x01, 0x00, 0, 0, 0, 0, 0, 0, 0, 0 }; /* QR bit clear */
    CHECK( !dns_parse_response( query, sizeof query, &a ) );
    CHECK( !dns_parse_response( query, 5, &a ) );
}

int main( void )
{
    RUN( udp_in_ip_roundtrip );
    RUN( udp_checksum_detects_corruption );
    RUN( udp_zero_checksum_means_none );
    RUN( udp_length_field_is_checked );
    RUN( dns_query_format );
    RUN( dns_parse_cname_and_compression );
    RUN( dns_parse_errors );
    return test_summary( "test_udp" );
}
