// SPDX-License-Identifier: GPL-2.0-only
#include "ethernet.h"
#include "ipv4.h"
#include "tcp_adapter.h"
#include "tcp_segment.h"
#include "test.h"
#include "wire.h"

TEST( checksum_known_ipv4_header )
{
    /* example header from RFC 1071-style references: checksum field = 0xb861 */
    const uint8_t hdr[20] = { 0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11,
                              0xb8, 0x61, 0xc0, 0xa8, 0x00, 0x01, 0xc0, 0xa8, 0x00, 0xc7 };
    inet_checksum c = checksum_make( 0 );
    checksum_add( &c, hdr, sizeof hdr );
    CHECK_EQ( checksum_value( &c ), 0 ); /* a correct header sums to zero */

    ipv4_header h = ipv4_header_default();
    h.len = 0x73;
    h.proto = 0x11;
    h.ttl = 0x40;
    h.src = 0xc0a80001;
    h.dst = 0xc0a800c7;
    ipv4_compute_checksum( &h );
    CHECK_EQ( h.cksum, 0xb861 );
}

TEST( checksum_odd_length )
{
    inet_checksum a = checksum_make( 0 ), b = checksum_make( 0 );
    checksum_add( &a, "abc", 3 );
    checksum_add( &b, "ab", 2 );
    checksum_add( &b, "c", 1 ); /* split across calls must give the same answer */
    CHECK_EQ( checksum_value( &a ), checksum_value( &b ) );
}

TEST( ipv4_roundtrip_and_corruption )
{
    ipv4_datagram d, e;
    ipv4_datagram_init( &d );
    ipv4_datagram_init( &e );
    d.header.src = 0x0a000001;
    d.header.dst = 0x0a000002;
    bytes_assign( &d.payload, "payload", 7 );
    d.header.len = (uint16_t)( IPV4_HEADER_LENGTH + 7 );
    ipv4_compute_checksum( &d.header );

    bytes wire;
    bytes_init( &wire );
    ipv4_datagram_serialize( &d, &wire );
    CHECK_EQ( wire.len, 27 );
    CHECK( ipv4_datagram_parse( &e, wire.data, wire.len ) );
    CHECK_EQ( e.header.src, 0x0a000001 );
    CHECK_BYTES( e.payload.data, e.payload.len, "payload" );

    wire.data[8] ^= 1; /* flip a TTL bit: checksum must catch it */
    CHECK( !ipv4_datagram_parse( &e, wire.data, wire.len ) );
    CHECK( !ipv4_datagram_parse( &e, wire.data, 10 ) ); /* truncated */

    bytes_free( &wire );
    ipv4_datagram_free( &d );
    ipv4_datagram_free( &e );
}

TEST( tcp_in_ip_roundtrip )
{
    tcp_ip_config cfg = { .src_ip = 0x01020304, .src_port = 1111, .dst_ip = 0x05060708, .dst_port = 80 };
    tcp_message m, out;
    tcp_message_init( &m );
    tcp_message_init( &out );
    m.sender.seqno = 12345;
    m.sender.SYN = true;
    bytes_assign( &m.sender.payload, "GET /", 5 );
    m.receiver.has_ackno = true;
    m.receiver.ackno = 999;
    m.receiver.window_size = 4321;

    ipv4_datagram d;
    ipv4_datagram_init( &d );
    tcp_wrap_in_ip( &cfg, &m, &d );
    CHECK_EQ( d.header.len, 20 + 20 + 5 );

    /* the other end sees the four-tuple reversed */
    tcp_ip_config peer = { .src_ip = 0x05060708, .src_port = 80, .dst_ip = 0x01020304, .dst_port = 1111 };
    CHECK( tcp_unwrap_from_ip( &peer, &d, &out ) );
    CHECK_EQ( out.sender.seqno, 12345 );
    CHECK( out.sender.SYN && !out.sender.FIN );
    CHECK_BYTES( out.sender.payload.data, out.sender.payload.len, "GET /" );
    CHECK( out.receiver.has_ackno );
    CHECK_EQ( out.receiver.ackno, 999 );
    CHECK_EQ( out.receiver.window_size, 4321 );

    /* wrong port, or corrupted payload, is rejected */
    peer.src_port = 81;
    CHECK( !tcp_unwrap_from_ip( &peer, &d, &out ) );
    peer.src_port = 80;
    d.payload.data[d.payload.len - 1] ^= 0x20;
    CHECK( !tcp_unwrap_from_ip( &peer, &d, &out ) );

    ipv4_datagram_free( &d );
    tcp_message_free( &m );
    tcp_message_free( &out );
}

TEST( listening_locks_onto_first_syn )
{
    tcp_ip_config client = { .src_ip = 0x0a000001, .src_port = 5000, .dst_ip = 0x0a000002, .dst_port = 80 };
    tcp_ip_config server = { .src_port = 80, .listening = true };
    tcp_message m, out;
    tcp_message_init( &m );
    tcp_message_init( &out );
    ipv4_datagram d;
    ipv4_datagram_init( &d );

    tcp_wrap_in_ip( &client, &m, &d ); /* not a SYN: ignored while listening */
    CHECK( !tcp_unwrap_from_ip( &server, &d, &out ) );
    CHECK( server.listening );

    m.sender.SYN = true;
    tcp_wrap_in_ip( &client, &m, &d );
    CHECK( tcp_unwrap_from_ip( &server, &d, &out ) );
    CHECK( !server.listening );
    CHECK_EQ( server.dst_ip, 0x0a000001 );
    CHECK_EQ( server.dst_port, 5000 );
    CHECK_EQ( server.src_ip, 0x0a000002 );

    ipv4_datagram_free( &d );
    tcp_message_free( &m );
    tcp_message_free( &out );
}

TEST( ethernet_and_arp_roundtrip )
{
    arp_message a = arp_message_make( ARP_OPCODE_REQUEST ), b;
    a.sender_ethernet_address = (ethernet_address){ { 2, 0, 0, 0, 0, 1 } };
    a.sender_ip_address = 0x0a000001;
    a.target_ip_address = 0x0a000002;

    ethernet_frame f, g;
    ethernet_frame_init( &f );
    ethernet_frame_init( &g );
    f.header
      = (ethernet_header){ .dst = ETHERNET_BROADCAST, .src = a.sender_ethernet_address, .type = ETHERTYPE_ARP };
    arp_message_serialize( &a, &f.payload );
    CHECK_EQ( f.payload.len, ARP_LENGTH );

    bytes wire;
    bytes_init( &wire );
    ethernet_frame_serialize( &f, &wire );
    CHECK_EQ( wire.len, ETHERNET_HEADER_LENGTH + ARP_LENGTH );
    CHECK( ethernet_frame_parse( &g, wire.data, wire.len ) );
    CHECK_EQ( g.header.type, ETHERTYPE_ARP );
    CHECK( ethernet_address_equal( &g.header.dst, &ETHERNET_BROADCAST ) );
    CHECK( arp_message_parse( &b, g.payload.data, g.payload.len ) );
    CHECK_EQ( b.opcode, ARP_OPCODE_REQUEST );
    CHECK_EQ( b.target_ip_address, 0x0a000002 );

    g.payload.data[7] = 9; /* invalid opcode */
    CHECK( !arp_message_parse( &b, g.payload.data, g.payload.len ) );

    bytes_free( &wire );
    ethernet_frame_free( &f );
    ethernet_frame_free( &g );
}

int main( void )
{
    RUN( checksum_known_ipv4_header );
    RUN( checksum_odd_length );
    RUN( ipv4_roundtrip_and_corruption );
    RUN( tcp_in_ip_roundtrip );
    RUN( listening_locks_onto_first_syn );
    RUN( ethernet_and_arp_roundtrip );
    return test_summary( "test_wire" );
}
