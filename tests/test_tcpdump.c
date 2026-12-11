// SPDX-License-Identifier: GPL-2.0-only
/*
 * The tcpdump pieces without capturing: dissect + print, filters, hex dump, pcap files.
 * The expected lines are what the system tcpdump (4.99) prints for the same frames; set
 * TCPDUMP_TEST_PCAP=file to save the frames and check with `tcpdump -n -t -r file | cat`.
 * (On Ubuntu, tcpdump's AppArmor profile can silently cut off output that isn't a pipe.)
 */

#include "dissect.h"
#include "dns.h"
#include "filter.h"
#include "icmp.h"
#include "igmp.h"
#include "pcap.h"
#include "rarp.h"
#include "tcp_adapter.h"
#include "test.h"
#include "udp.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const ethernet_address US = { { 0x92, 0x26, 0xc6, 0x05, 0x43, 0x7c } };
static const ethernet_address KERNEL = { { 0xba, 0xa3, 0x64, 0xfd, 0x7c, 0xfd } };
#define OUR_IP 0xa9fef409u /* 169.254.244.9 */
#define GW_IP 0xa9fef401u  /* 169.254.244.1 */
#define WEB_IP 0xab40410eu /* 171.64.65.14 */

static FILE* save; /* optional pcap of every frame, for checking against the real tcpdump */
static uint64_t save_time = 1700000000;

/* ---- frame builders ---- */

static void eth( bytes* out,
                 const ethernet_address* src,
                 const ethernet_address* dst,
                 uint16_t type,
                 const bytes* payload )
{
    ethernet_frame f;
    ethernet_frame_init( &f );
    f.header = (ethernet_header){ .dst = *dst, .src = *src, .type = type };
    bytes_copy( &f.payload, payload );
    bytes_clear( out );
    ethernet_frame_serialize( &f, out );
    ethernet_frame_free( &f );
}

static void ip_frame( bytes* out, const ethernet_address* src, const ethernet_address* dst, const ipv4_datagram* d )
{
    bytes b;
    bytes_init( &b );
    ipv4_datagram_serialize( d, &b );
    eth( out, src, dst, ETHERTYPE_IPV4, &b );
    bytes_free( &b );
}

static void arp_frame( bytes* out,
                       uint16_t op,
                       const ethernet_address* smac,
                       uint32_t sip,
                       const ethernet_address* tmac,
                       uint32_t tip,
                       const ethernet_address* dst )
{
    arp_message a = arp_message_make( op );
    a.sender_ethernet_address = *smac;
    a.sender_ip_address = sip;
    a.target_ethernet_address = *tmac;
    a.target_ip_address = tip;
    bytes b;
    bytes_init( &b );
    arp_message_serialize( &a, &b );
    eth( out, smac, dst, ETHERTYPE_ARP, &b );
    bytes_free( &b );
}

/* a TCP segment, built the way our stack builds them (plus optional raw options) */
static void tcp_frame( bytes* out,
                       bool from_us,
                       uint32_t seq,
                       bool syn,
                       bool fin,
                       bool has_ack,
                       uint32_t ack,
                       uint16_t win,
                       const char* data,
                       const uint8_t* opts,
                       size_t optlen )
{
    tcp_ip_config cfg = from_us ? (tcp_ip_config){ OUR_IP, 53071, WEB_IP, 80, false }
                                : (tcp_ip_config){ WEB_IP, 80, OUR_IP, 53071, false };
    tcp_message m;
    tcp_message_init( &m );
    m.sender.seqno = seq;
    m.sender.SYN = syn;
    m.sender.FIN = fin;
    bytes_assign( &m.sender.payload, data, strlen( data ) );
    m.receiver.has_ackno = has_ack;
    m.receiver.ackno = ack;
    m.receiver.window_size = win;
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    tcp_wrap_in_ip( &cfg, &m, &d );
    if ( optlen ) { /* splice options in after the 20-byte TCP header */
        bytes t;
        bytes_init( &t );
        bytes_append( &t, d.payload.data, 20 );
        bytes_append( &t, opts, optlen );
        bytes_append( &t, d.payload.data + 20, d.payload.len - 20 );
        t.data[12] = (uint8_t)( ( ( 20 + optlen ) / 4 ) << 4 );
        bytes_move( &d.payload, &t );
        d.header.len = (uint16_t)( 20 + d.payload.len );
        ipv4_compute_checksum( &d.header );
    }
    ip_frame( out, from_us ? &US : &KERNEL, from_us ? &KERNEL : &US, &d );
    ipv4_datagram_free( &d );
    tcp_message_free( &m );
}

/* print a frame as tcpdump would (state carries TCP sequence bases between calls) */
static const char* show( print_state* st, const bytes* frame )
{
    static char line[4096];
    if ( save ) {
        pcap_write_packet( save, (pcap_time){ save_time++, 0 }, frame->data, frame->len, frame->len );
    }
    packet_info p;
    dissect( frame->data, frame->len, frame->len, &p );
    dissect_print( st, &p, line, sizeof line );
    return line;
}

#define CHECK_LINE( st, frame, expected )                                                                          \
    do {                                                                                                           \
        const char* got_ = show( ( st ), ( frame ) );                                                              \
        CHECK_BYTES( got_, strlen( got_ ), ( expected ) );                                                         \
    } while ( 0 )

/* ---- printing ---- */

TEST( prints_arp_and_rarp )
{
    print_state st = { 0 };
    bytes f;
    bytes_init( &f );
    const ethernet_address zero = { { 0 } };
    arp_frame( &f, ARP_OPCODE_REQUEST, &US, OUR_IP, &zero, GW_IP, &ETHERNET_BROADCAST );
    CHECK_LINE( &st, &f, "ARP, Request who-has 169.254.244.1 tell 169.254.244.9, length 28" );
    arp_frame( &f, ARP_OPCODE_REPLY, &KERNEL, GW_IP, &US, OUR_IP, &US );
    CHECK_LINE( &st, &f, "ARP, Reply 169.254.244.1 is-at ba:a3:64:fd:7c:fd, length 28" );

    st.show_eth = true;
    arp_frame( &f, ARP_OPCODE_REQUEST, &US, OUR_IP, &zero, GW_IP, &ETHERNET_BROADCAST );
    CHECK_LINE( &st,
                &f,
                "92:26:c6:05:43:7c > ff:ff:ff:ff:ff:ff, ethertype ARP (0x0806), length 42: Request who-has "
                "169.254.244.1 tell 169.254.244.9, length 28" );
    st.show_eth = false;

    ethernet_frame r;
    ethernet_frame_init( &r );
    const ethernet_address client = { { 2, 0, 0, 0, 0, 0x42 } },
                           server = { { 0x0a, 0x69, 0xf9, 0xc3, 0xda, 0xfc } };
    rarp_make_request( &client, &r );
    bytes_clear( &f );
    ethernet_frame_serialize( &r, &f );
    CHECK_LINE( &st, &f, "ARP, Reverse Request who-is 02:00:00:00:00:42 tell 02:00:00:00:00:42, length 28" );
    const rarp_entry table[] = { { client, 0x0a90002au } };
    ethernet_frame reply;
    ethernet_frame_init( &reply );
    rarp_answer( table, 1, &server, 0x0a900001u, &r, &reply );
    bytes_clear( &f );
    ethernet_frame_serialize( &reply, &f );
    CHECK_LINE( &st, &f, "ARP, Reverse Reply 02:00:00:00:00:42 at 10.144.0.42, length 28" );

    ethernet_frame_free( &r );
    ethernet_frame_free( &reply );
    bytes_free( &f );
}

TEST( prints_icmp_udp_igmp )
{
    print_state st = { 0 };
    bytes f;
    bytes_init( &f );
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    uint8_t data[56] = { 0 };

    icmp_make_echo_request( OUR_IP, 0x08080808, 30584, 1, data, sizeof data, &d );
    ip_frame( &f, &US, &KERNEL, &d );
    CHECK_LINE( &st, &f, "IP 169.254.244.9 > 8.8.8.8: ICMP echo request, id 30584, seq 1, length 64" );

    udp_wrap_in_ip( OUR_IP, 5144, 0xffffffffu, 5144, "hi", 2, &d );
    ip_frame( &f, &US, &ETHERNET_BROADCAST, &d );
    CHECK_LINE( &st, &f, "IP 169.254.244.9.5144 > 255.255.255.255.5144: UDP, length 2" );

    igmp_make_message( IGMP_V2_REPORT, OUR_IP, 0xef010203u, &d );
    ip_frame( &f, &US, &ETHERNET_BROADCAST, &d );
    CHECK_LINE( &st, &f, "IP 169.254.244.9 > 239.1.2.3: igmp v2 report 239.1.2.3" );
    igmp_make_message( IGMP_LEAVE, OUR_IP, 0xef010203u, &d );
    ip_frame( &f, &US, &ETHERNET_BROADCAST, &d );
    CHECK_LINE( &st, &f, "IP 169.254.244.9 > 224.0.0.2: igmp leave 239.1.2.3" );

    ipv4_datagram_free( &d );
    bytes_free( &f );
}

TEST( prints_dns )
{
    print_state st = { 0 };
    bytes f, q;
    bytes_init( &f );
    bytes_init( &q );
    ipv4_datagram d;
    ipv4_datagram_init( &d );

    dns_build_query( 12129, "cs144.keithw.org", &q );
    udp_wrap_in_ip( OUR_IP, 50060, 0x08080808, 53, q.data, q.len, &d );
    ip_frame( &f, &US, &KERNEL, &d );
    CHECK_LINE( &st, &f, "IP 169.254.244.9.50060 > 8.8.8.8.53: 12129+ A? cs144.keithw.org. (34)" );

    /* reply with a CNAME (compressed) and an A record */
    const uint8_t r[]
      = { 0x2f, 0x61, 0x81, 0x80, 0,    1,   0, 2, 0, 0, 0, 0,    3,  'w', 'w', 'w', 6, 'g', 'i', 't', 'h',
          'u',  'b',  3,    'c',  'o',  'm', 0, 0, 1, 0, 1, 0xc0, 12, 0,   5,   0,   1, 0,   0,   0,   60,
          0,    2,    0xc0, 16,   0xc0, 16,  0, 1, 0, 1, 0, 0,    0,  60,  0,   4,   4, 195, 217, 80 };
    udp_wrap_in_ip( 0x08080808, 53, OUR_IP, 50060, r, sizeof r, &d );
    ip_frame( &f, &KERNEL, &US, &d );
    CHECK_LINE(
      &st, &f, "IP 8.8.8.8.53 > 169.254.244.9.50060: 12129 2/0/0 CNAME github.com., A 4.195.217.80 (62)" );

    const uint8_t nx[] = { 0, 7, 0x81, 0x83, 0, 1, 0, 0, 0, 0, 0, 0, 1, 'x', 0, 0, 1, 0, 1 };
    udp_wrap_in_ip( 0x08080808, 53, OUR_IP, 50060, nx, sizeof nx, &d );
    ip_frame( &f, &KERNEL, &US, &d );
    CHECK_LINE( &st, &f, "IP 8.8.8.8.53 > 169.254.244.9.50060: 7 NXDomain 0/0/0 (19)" );

    ipv4_datagram_free( &d );
    bytes_free( &f );
    bytes_free( &q );
}

TEST( prints_tcp_with_relative_sequence_numbers )
{
    print_state st = { 0 };
    bytes f;
    bytes_init( &f );
    const uint32_t c = 1451907621, s = 2366023667;
    const uint8_t mss[] = { 2, 4, 0x05, 0xb4 };

    tcp_frame( &f, true, c, true, false, false, 0, 64000, "", NULL, 0 );
    CHECK_LINE(
      &st, &f, "IP 169.254.244.9.53071 > 171.64.65.14.80: Flags [S], seq 1451907621, win 64000, length 0" );
    tcp_frame( &f, false, s, true, false, true, c + 1, 64240, "", mss, sizeof mss );
    CHECK_LINE( &st,
                &f,
                "IP 171.64.65.14.80 > 169.254.244.9.53071: Flags [S.], seq 2366023667, ack 1451907622, win 64240, "
                "options [mss 1460], length 0" );
    tcp_frame( &f, true, c + 1, false, false, true, s + 1, 64000, "", NULL, 0 );
    CHECK_LINE( &st, &f, "IP 169.254.244.9.53071 > 171.64.65.14.80: Flags [.], ack 1, win 64000, length 0" );
    tcp_frame(
      &f, true, c + 1, false, false, true, s + 1, 64000, "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n", NULL, 0 );
    CHECK_LINE( &st,
                &f,
                "IP 169.254.244.9.53071 > 171.64.65.14.80: Flags [.], seq 1:33, ack 1, win 64000, length 32: HTTP: "
                "GET /hello HTTP/1.1" );
    tcp_frame( &f, true, c + 33, false, true, true, s + 1, 64000, "", NULL, 0 );
    CHECK_LINE(
      &st, &f, "IP 169.254.244.9.53071 > 171.64.65.14.80: Flags [F.], seq 33, ack 1, win 64000, length 0" );

    print_state abs = { .absolute_seq = true }; /* -S */
    CHECK_LINE( &abs,
                &f,
                "IP 169.254.244.9.53071 > 171.64.65.14.80: Flags [F.], seq 1451907654, ack 2366023668, win 64000, "
                "length 0" );
    bytes_free( &f );
}

TEST( prints_unknown_ethertype_as_hex )
{
    print_state st = { 0 };
    bytes f, payload;
    bytes_init( &f );
    bytes_init( &payload );
    bytes_assign( &payload, "hello, world", 12 );
    eth( &f, &US, &KERNEL, 0x88b5, &payload );
    CHECK_LINE( &st,
                &f,
                "92:26:c6:05:43:7c > ba:a3:64:fd:7c:fd, ethertype Unknown (0x88b5), length 26: \n"
                "\t0x0000:  6865 6c6c 6f2c 2077 6f72 6c64            hello,.world" );
    bytes_free( &f );
    bytes_free( &payload );
}

TEST( hex_dump_format )
{
    bytes f;
    bytes_init( &f );
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    udp_wrap_in_ip( OUR_IP, 1, GW_IP, 2, "abc", 3, &d ); /* 31-byte IP datagram */
    ip_frame( &f, &US, &KERNEL, &d );
    packet_info p;
    dissect( f.data, f.len, f.len, &p );
    char out[1024];
    hex_dump( &p, false, out, sizeof out ); /* -x: from the IP header */
    CHECK( strncmp( out, "\t0x0000:  4500 001f", 19 ) == 0 );
    CHECK( strstr( out, "\n\t0x0010:  " ) != NULL );
    CHECK( strstr( out, " 6162 63\n" ) != NULL ); /* odd length: "ab" then a lone "c" */
    hex_dump( &p, true, out, sizeof out );        /* -xx: from the Ethernet header */
    CHECK( strncmp( out, "\t0x0000:  baa3 64fd 7cfd 9226 c605 437c 0800 4500\n", 50 ) == 0 );
    ipv4_datagram_free( &d );
    bytes_free( &f );
}

/* ---- filters ---- */

static bool match( const char* expr, const bytes* frame )
{
    char buf[256];
    snprintf( buf, sizeof buf, "%s", expr );
    char* argv[] = { buf };
    bool ok;
    filter_node* f = filter_compile( 1, argv, &ok );
    if ( !ok ) {
        printf( "  (did not compile: %s)\n", expr );
        return false;
    }
    packet_info p;
    dissect( frame->data, frame->len, frame->len, &p );
    const bool m = filter_match( f, &p );
    filter_free( f );
    return m;
}

TEST( filter_primitives_and_logic )
{
    bytes arp, dns, tcp;
    bytes_init( &arp );
    bytes_init( &dns );
    bytes_init( &tcp );
    const ethernet_address zero = { { 0 } };
    arp_frame( &arp, ARP_OPCODE_REQUEST, &US, OUR_IP, &zero, GW_IP, &ETHERNET_BROADCAST );
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    udp_wrap_in_ip( OUR_IP, 50060, 0x08080808, 53, "q", 1, &d );
    ip_frame( &dns, &US, &KERNEL, &d );
    tcp_frame( &tcp, false, 1, true, false, true, 2, 1000, "", NULL, 0 );

    CHECK( match( "arp", &arp ) && !match( "arp", &dns ) );
    CHECK( match( "udp", &dns ) && !match( "tcp", &dns ) && match( "tcp", &tcp ) && match( "ip", &tcp ) );
    CHECK( match( "port 53", &dns ) && match( "dst port 53", &dns ) && !match( "src port 53", &dns ) );
    CHECK( match( "host 8.8.8.8", &dns ) && match( "dst host 8.8.8.8", &dns )
           && !match( "src host 8.8.8.8", &dns ) );
    CHECK( match( "host 169.254.244.1", &arp ) ); /* host also matches ARP's addresses */
    CHECK( match( "broadcast", &arp ) && match( "multicast", &arp ) && !match( "broadcast", &dns ) );
    CHECK( match( "ether src host 92:26:c6:05:43:7c", &dns )
           && !match( "ether dst host 92:26:c6:05:43:7c", &dns ) );
    CHECK( match( "not arp", &dns ) && !match( "! arp", &arp ) );
    CHECK( match( "udp and port 53", &dns ) && !match( "udp && port 80", &dns ) );
    CHECK( match( "tcp or udp", &dns ) && match( "tcp || arp", &arp ) );
    CHECK( match( "arp or udp and port 80", &arp ) ); /* and binds tighter: arp or (udp and port 80) */
    CHECK( !match( "(arp or udp) and port 80", &arp ) );
    CHECK( match( "not (tcp or arp)", &dns ) && match( "(icmp or igmp) or (udp and not tcp)", &dns ) );
    CHECK( match( "", &dns ) ); /* empty: everything */

    ipv4_datagram_free( &d );
    bytes_free( &arp );
    bytes_free( &dns );
    bytes_free( &tcp );
}

TEST( filter_syntax_errors )
{
    static const char* bad[] = { "udp and",          "port",       "port 70000",       "host",   "(udp", "udp)",
                                 "ether host 1:2:3", "frobnicate", "tcp[13] & 2 != 0", "and udp" };
    for ( size_t i = 0; i < sizeof bad / sizeof *bad; ++i ) {
        char buf[64];
        snprintf( buf, sizeof buf, "%s", bad[i] );
        char* argv[] = { buf };
        bool ok = true;
        filter_node* f = filter_compile( 1, argv, &ok );
        CHECK( !ok && f == NULL );
    }
}

/* ---- pcap files ---- */

TEST( pcap_roundtrip_and_byte_orders )
{
    char path[] = "/tmp/test_tcpdump_XXXXXX";
    const int fd = mkstemp( path );
    CHECK( fd >= 0 );
    FILE* w = pcap_create( path );
    CHECK( w != NULL );
    const uint8_t a[] = { 1, 2, 3, 4, 5 }, b[60] = { 9 };
    CHECK( pcap_write_packet( w, (pcap_time){ 1700000000, 123456 }, a, sizeof a, 5 ) );
    CHECK( pcap_write_packet( w, (pcap_time){ 1700000001, 7 }, b, 40, 60 ) ); /* truncated capture */
    fclose( w );

    pcap_reader r;
    CHECK( pcap_open( &r, path ) );
    CHECK_EQ( r.linktype, 1 );
    uint8_t buf[100];
    pcap_time ts;
    size_t cl, ol;
    CHECK_EQ( pcap_read_packet( &r, &ts, buf, sizeof buf, &cl, &ol ), 1 );
    CHECK_EQ( ts.sec, 1700000000 );
    CHECK_EQ( ts.usec, 123456 );
    CHECK_EQ( cl, 5 );
    CHECK( memcmp( buf, a, 5 ) == 0 );
    CHECK_EQ( pcap_read_packet( &r, &ts, buf, sizeof buf, &cl, &ol ), 1 );
    CHECK_EQ( cl, 40 );
    CHECK_EQ( ol, 60 );
    CHECK_EQ( pcap_read_packet( &r, &ts, buf, sizeof buf, &cl, &ol ), 0 ); /* end of file */
    pcap_close( &r );

    /* a big-endian, nanosecond-resolution file, as written on other systems */
    FILE* be = fopen( path, "wb" );
    const uint8_t hdr[]
      = { 0xa1, 0xb2, 0x3c, 0x4d, 0,    2,    0,    4,    0,    0,    0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0, 0,
          0,    1,    0x65, 0x53, 0xf1, 0x00, 0x07, 0x5b, 0xcd, 0x15, 0, 0, 0, 3, 0, 0, 0, 3, 7,    8,    9 };
    fwrite( hdr, 1, sizeof hdr, be );
    fclose( be );
    CHECK( pcap_open( &r, path ) );
    CHECK( r.swapped && r.nsec );
    CHECK_EQ( pcap_read_packet( &r, &ts, buf, sizeof buf, &cl, &ol ), 1 );
    CHECK_EQ( ts.sec, 0x6553f100 );
    CHECK_EQ( ts.usec, 123456789 / 1000 ); /* nanoseconds -> microseconds */
    CHECK_EQ( cl, 3 );
    CHECK_EQ( buf[2], 9 );
    pcap_close( &r );

    be = fopen( path, "wb" ); /* not a pcap file at all */
    fputs( "this is not a capture file", be );
    fclose( be );
    CHECK( !pcap_open( &r, path ) );
    unlink( path );
}

int main( void )
{
    const char* out = getenv( "TCPDUMP_TEST_PCAP" );
    if ( out ) {
        save = pcap_create( out );
    }
    RUN( prints_arp_and_rarp );
    RUN( prints_icmp_udp_igmp );
    RUN( prints_dns );
    RUN( prints_tcp_with_relative_sequence_numbers );
    RUN( prints_unknown_ethertype_as_hex );
    RUN( hex_dump_format );
    RUN( filter_primitives_and_logic );
    RUN( filter_syntax_errors );
    RUN( pcap_roundtrip_and_byte_orders );
    if ( save ) {
        fclose( save );
    }
    return test_summary( "test_tcpdump" );
}
