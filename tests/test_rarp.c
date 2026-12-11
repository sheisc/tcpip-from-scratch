// SPDX-License-Identifier: GPL-2.0-only
#include "rarp.h"
#include "test.h"
#include "wire.h"

static const ethernet_address CLIENT = { { 2, 0, 0, 0, 0, 0x42 } };
static const ethernet_address OTHER = { { 2, 0, 0, 0, 0, 0x43 } };
static const ethernet_address SERVER = { { 2, 0, 0, 0, 0, 0x01 } };
#define SERVER_IP 0x0a900001u /* 10.144.0.1 */

static const rarp_entry TABLE[] = {
    { { { 2, 0, 0, 0, 0, 0x42 } }, 0x0a90002au }, /* 10.144.0.42 */
    { { { 2, 0, 0, 0, 0, 0x44 } }, 0x0a90002cu },
};

TEST( request_format )
{
    ethernet_frame f;
    ethernet_frame_init( &f );
    rarp_make_request( &CLIENT, &f );

    CHECK_EQ( f.header.type, 0x8035 );
    CHECK( ethernet_address_equal( &f.header.dst, &ETHERNET_BROADCAST ) );
    CHECK( ethernet_address_equal( &f.header.src, &CLIENT ) );
    CHECK_EQ( f.payload.len, 28 ); /* exactly the ARP layout */

    const uint8_t expected[] = {
        0, 1, 0x08, 0x00, 6, 4,    0, 3,       /* Ethernet, IPv4, sizes, opcode 3 = request reverse */
        2, 0, 0,    0,    0, 0x42, 0, 0, 0, 0, /* sender MAC = client, sender IP unknown */
        2, 0, 0,    0,    0, 0x42, 0, 0, 0, 0, /* target MAC = client ("whose IP I want") */
    };
    CHECK( f.payload.len == sizeof expected && memcmp( f.payload.data, expected, sizeof expected ) == 0 );

    arp_message m;
    CHECK( rarp_parse( &f, &m ) );
    CHECK_EQ( m.opcode, RARP_OPCODE_REQUEST );
    ethernet_frame_free( &f );
}

TEST( server_answers_known_mac )
{
    ethernet_frame req, rep;
    ethernet_frame_init( &req );
    ethernet_frame_init( &rep );
    rarp_make_request( &CLIENT, &req );
    CHECK( rarp_answer( TABLE, 2, &SERVER, SERVER_IP, &req, &rep ) );

    CHECK_EQ( rep.header.type, ETHERTYPE_RARP );
    CHECK( ethernet_address_equal( &rep.header.dst, &CLIENT ) ); /* unicast back to the asker */
    CHECK( ethernet_address_equal( &rep.header.src, &SERVER ) );
    arp_message m;
    CHECK( rarp_parse( &rep, &m ) );
    CHECK_EQ( m.opcode, RARP_OPCODE_REPLY );
    CHECK( ethernet_address_equal( &m.sender_ethernet_address, &SERVER ) );
    CHECK_EQ( m.sender_ip_address, SERVER_IP );
    CHECK( ethernet_address_equal( &m.target_ethernet_address, &CLIENT ) );
    CHECK_EQ( m.target_ip_address, 0x0a90002au ); /* the answer */

    /* the client accepts it */
    uint32_t ip = 0, server = 0;
    CHECK( rarp_parse_reply( &rep, &CLIENT, &ip, &server ) );
    CHECK_EQ( ip, 0x0a90002au );
    CHECK_EQ( server, SERVER_IP );

    ethernet_frame_free( &req );
    ethernet_frame_free( &rep );
}

TEST( server_stays_silent )
{
    ethernet_frame req, rep;
    ethernet_frame_init( &req );
    ethernet_frame_init( &rep );

    rarp_make_request( &OTHER, &req ); /* MAC not in the table: another server may know it */
    CHECK( !rarp_answer( TABLE, 2, &SERVER, SERVER_IP, &req, &rep ) );

    rarp_make_request( &CLIENT, &req );
    CHECK( rarp_answer( TABLE, 2, &SERVER, SERVER_IP, &req, &rep ) );
    CHECK( !rarp_answer( TABLE, 2, &SERVER, SERVER_IP, &rep, &req ) ); /* a reply is not a request */

    ethernet_frame arp;
    ethernet_frame_init( &arp );
    arp.header = (ethernet_header){ .dst = ETHERNET_BROADCAST, .src = CLIENT, .type = ETHERTYPE_ARP };
    arp_message a = arp_message_make( ARP_OPCODE_REQUEST );
    a.sender_ethernet_address = CLIENT;
    a.target_ethernet_address = CLIENT;
    arp_message_serialize( &a, &arp.payload );
    CHECK( !rarp_answer( TABLE, 2, &SERVER, SERVER_IP, &arp, &rep ) ); /* ARP (0x0806) is not RARP */

    ethernet_frame_free( &arp );
    ethernet_frame_free( &req );
    ethernet_frame_free( &rep );
}

TEST( client_ignores_other_replies )
{
    ethernet_frame req, rep;
    ethernet_frame_init( &req );
    ethernet_frame_init( &rep );
    rarp_make_request( &CLIENT, &req );
    rarp_answer( TABLE, 2, &SERVER, SERVER_IP, &req, &rep );

    uint32_t ip;
    CHECK( !rarp_parse_reply( &rep, &OTHER, &ip, NULL ) );  /* a reply about someone else */
    CHECK( !rarp_parse_reply( &req, &CLIENT, &ip, NULL ) ); /* our own request echoed back */

    rep.payload.data[7] = 9; /* invalid opcode */
    CHECK( !rarp_parse_reply( &rep, &CLIENT, &ip, NULL ) );
    rep.payload.data[7] = RARP_OPCODE_REPLY;
    rep.payload.len = 20; /* truncated */
    CHECK( !rarp_parse_reply( &rep, &CLIENT, &ip, NULL ) );

    ethernet_frame_free( &req );
    ethernet_frame_free( &rep );
}

TEST( mac_address_parsing )
{
    ethernet_address a;
    CHECK( ethernet_address_parse( "02:00:00:00:00:42", &a ) );
    CHECK( ethernet_address_equal( &a, &CLIENT ) );
    CHECK( ethernet_address_parse( "AA:bb:Cc:01:02:ff", &a ) );
    CHECK_EQ( a.b[0], 0xaa );
    CHECK_EQ( a.b[5], 0xff );
    CHECK( !ethernet_address_parse( "02:00:00:00:42", &a ) );       /* too short */
    CHECK( !ethernet_address_parse( "02:00:00:00:00:42:01", &a ) ); /* too long */
    CHECK( !ethernet_address_parse( "02:00:00:00:00:4g", &a ) );    /* not hex */
    CHECK( !ethernet_address_parse( "02:00:00:00:00:420", &a ) );   /* byte > 0xff */
}

int main( void )
{
    RUN( request_format );
    RUN( server_answers_known_mac );
    RUN( server_stays_silent );
    RUN( client_ignores_other_replies );
    RUN( mac_address_parsing );
    return test_summary( "test_rarp" );
}
