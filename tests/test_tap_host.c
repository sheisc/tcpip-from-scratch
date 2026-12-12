// SPDX-License-Identifier: GPL-2.0-only
/*
 * tap_host without a real TAP device: a SOCK_SEQPACKET socketpair keeps frame boundaries
 * exactly like a TAP fd, so the test plays "the kernel" on the other end. No root needed.
 */

#include "icmp.h"
#include "tap_host.h"
#include "test.h"
#include "udp.h"
#include "wire.h"

#include <sys/socket.h>
#include <unistd.h>

#define OUR_IP 0xa9fef409u  /* 169.254.244.9 */
#define GATEWAY 0xa9fef401u /* 169.254.244.1 */
#define NEIGHBOR 0xa9fef405u
static const ethernet_address KERNEL_MAC = { { 0xba, 0xa3, 0x64, 0xfd, 0x7c, 0xfd } };

typedef struct
{
    tap_host h;
    int kernel; /* our end of the socketpair */
} rig;

static void rig_open( rig* r )
{
    int sv[2];
    if ( socketpair( AF_UNIX, SOCK_SEQPACKET, 0, sv ) < 0 ) {
        perror( "socketpair" );
        _exit( 1 );
    }
    tap_host_init_fd( &r->h, sv[0], OUR_IP, 24, GATEWAY );
    r->kernel = sv[1];
}

static void rig_close( rig* r )
{
    tap_host_close( &r->h );
    close( r->kernel );
}

/* "kernel" sends a frame to the stack, and the stack processes it */
static bool kernel_send( rig* r, const ethernet_frame* f, ipv4_datagram* out )
{
    bytes b;
    bytes_init( &b );
    ethernet_frame_serialize( f, &b );
    CHECK( write( r->kernel, b.data, b.len ) == (ssize_t)b.len );
    bytes_free( &b );
    return tap_host_receive( &r->h, out );
}

/* read the next frame the stack sent; false if there is none */
static bool kernel_recv( rig* r, ethernet_frame* f )
{
    uint8_t buf[2048];
    const ssize_t n = recv( r->kernel, buf, sizeof buf, MSG_DONTWAIT );
    return n > 0 && ethernet_frame_parse( f, buf, (size_t)n );
}

static ethernet_frame arp_from_kernel( uint16_t op, const ethernet_address* dst, uint32_t target_ip )
{
    arp_message a = arp_message_make( op );
    a.sender_ethernet_address = KERNEL_MAC;
    a.sender_ip_address = GATEWAY;
    if ( op == ARP_OPCODE_REPLY ) {
        a.target_ethernet_address = *dst;
    }
    a.target_ip_address = target_ip;
    ethernet_frame f;
    ethernet_frame_init( &f );
    f.header = (ethernet_header){ .dst = *dst, .src = KERNEL_MAC, .type = ETHERTYPE_ARP };
    arp_message_serialize( &a, &f.payload );
    return f;
}

static ethernet_frame ip_from_kernel( const ethernet_address* dst, ipv4_datagram* d )
{
    ethernet_frame f;
    ethernet_frame_init( &f );
    f.header = (ethernet_header){ .dst = *dst, .src = KERNEL_MAC, .type = ETHERTYPE_IPV4 };
    ipv4_datagram_serialize( d, &f.payload );
    return f;
}

static bool is_arp( const ethernet_frame* f, uint16_t op, uint32_t target_ip, arp_message* out )
{
    return f->header.type == ETHERTYPE_ARP && arp_message_parse( out, f->payload.data, f->payload.len )
           && out->opcode == op && out->target_ip_address == target_ip;
}

static ipv4_datagram ping_request( uint16_t seq )
{
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    const uint8_t icmp[12]
      = { ICMP_ECHO_REQUEST, 0, 0, 0, 0x12, 0x34, (uint8_t)( seq >> 8 ), (uint8_t)seq, 'p', 'i', 'n', 'g' };
    bytes_assign( &d.payload, icmp, sizeof icmp );
    inet_checksum c = checksum_make( 0 );
    checksum_add( &c, icmp, sizeof icmp );
    const uint16_t sum = checksum_value( &c );
    d.payload.data[2] = (uint8_t)( sum >> 8 );
    d.payload.data[3] = (uint8_t)sum;
    d.header.proto = IPV4_PROTO_ICMP;
    d.header.src = GATEWAY;
    d.header.dst = OUR_IP;
    d.header.len = (uint16_t)( IPV4_HEADER_LENGTH + sizeof icmp );
    ipv4_compute_checksum( &d.header );
    return d;
}

TEST( answers_kernel_arp_request )
{
    rig r;
    rig_open( &r );
    ipv4_datagram out;
    ipv4_datagram_init( &out );
    ethernet_frame req = arp_from_kernel( ARP_OPCODE_REQUEST, &ETHERNET_BROADCAST, OUR_IP );
    CHECK( !kernel_send( &r, &req, &out ) ); /* nothing for the app */

    ethernet_frame f;
    ethernet_frame_init( &f );
    arp_message a;
    CHECK( kernel_recv( &r, &f ) );
    CHECK( is_arp( &f, ARP_OPCODE_REPLY, GATEWAY, &a ) );
    CHECK( ethernet_address_equal( &a.sender_ethernet_address, &r.h.nic.ethernet_address ) );
    CHECK( ethernet_address_equal( &f.header.dst, &KERNEL_MAC ) );

    ethernet_frame other = arp_from_kernel( ARP_OPCODE_REQUEST, &ETHERNET_BROADCAST, NEIGHBOR );
    kernel_send( &r, &other, &out ); /* not our IP: no reply */
    CHECK( !kernel_recv( &r, &f ) );

    ethernet_frame_free( &other );
    ethernet_frame_free( &f );
    ethernet_frame_free( &req );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

TEST( next_hop_uses_gateway_or_neighbor )
{
    rig r;
    rig_open( &r );
    CHECK_EQ( tap_host_next_hop( &r.h, 0x08080808 ), GATEWAY );
    CHECK_EQ( tap_host_next_hop( &r.h, NEIGHBOR ), NEIGHBOR );

    ethernet_frame f;
    ethernet_frame_init( &f );
    arp_message a;
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    udp_wrap_in_ip( OUR_IP, 5000, 0x08080808, 53, "q", 1, &d );
    tap_host_send( &r.h, &d ); /* off-subnet: ARP for the gateway, datagram waits */
    CHECK( kernel_recv( &r, &f ) );
    CHECK( is_arp( &f, ARP_OPCODE_REQUEST, GATEWAY, &a ) );
    CHECK( !kernel_recv( &r, &f ) );

    ipv4_datagram out;
    ipv4_datagram_init( &out );
    ethernet_frame reply = arp_from_kernel( ARP_OPCODE_REPLY, &r.h.nic.ethernet_address, OUR_IP );
    kernel_send( &r, &reply, &out ); /* ARP reply releases the waiting datagram */
    CHECK( kernel_recv( &r, &f ) );
    CHECK_EQ( f.header.type, ETHERTYPE_IPV4 );
    CHECK( ethernet_address_equal( &f.header.dst, &KERNEL_MAC ) );

    udp_wrap_in_ip( OUR_IP, 5000, NEIGHBOR, 53, "q", 1, &d );
    tap_host_send( &r.h, &d ); /* on-subnet: ARP for the neighbor itself */
    CHECK( kernel_recv( &r, &f ) );
    CHECK( is_arp( &f, ARP_OPCODE_REQUEST, NEIGHBOR, &a ) );

    ethernet_frame_free( &reply );
    ethernet_frame_free( &f );
    ipv4_datagram_free( &d );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

TEST( answers_ping )
{
    rig r;
    rig_open( &r );
    ipv4_datagram out;
    ipv4_datagram_init( &out );
    ethernet_frame f;
    ethernet_frame_init( &f );
    arp_message a;

    /* learn the kernel's MAC first (as a real exchange would) */
    ethernet_frame req = arp_from_kernel( ARP_OPCODE_REQUEST, &ETHERNET_BROADCAST, OUR_IP );
    kernel_send( &r, &req, &out );
    CHECK( kernel_recv( &r, &f ) ); /* our ARP reply */

    ipv4_datagram ping = ping_request( 7 );
    ethernet_frame pf = ip_from_kernel( &r.h.nic.ethernet_address, &ping );
    CHECK( !kernel_send( &r, &pf, &out ) ); /* handled inside, not given to the app */
    CHECK( kernel_recv( &r, &f ) );
    CHECK_EQ( f.header.type, ETHERTYPE_IPV4 );
    ipv4_datagram rep;
    ipv4_datagram_init( &rep );
    CHECK( ipv4_datagram_parse( &rep, f.payload.data, f.payload.len ) );
    CHECK_EQ( rep.header.proto, IPV4_PROTO_ICMP );
    CHECK_EQ( rep.header.dst, GATEWAY );
    CHECK_EQ( rep.payload.data[0], ICMP_ECHO_REPLY );
    CHECK_EQ( rep.payload.data[7], 7 ); /* same sequence number */
    CHECK_BYTES( rep.payload.data + 8, rep.payload.len - 8, "ping" );
    inet_checksum c = checksum_make( 0 );
    checksum_add( &c, rep.payload.data, rep.payload.len );
    CHECK_EQ( checksum_value( &c ), 0 );
    CHECK_EQ( r.h.pings_answered, 1 );

    ping.payload.data[9] ^= 1; /* corrupted ICMP checksum: ignored */
    ethernet_frame bad = ip_from_kernel( &r.h.nic.ethernet_address, &ping );
    kernel_send( &r, &bad, &out );
    CHECK( !kernel_recv( &r, &f ) );
    (void)a;

    ethernet_frame_free( &bad );
    ethernet_frame_free( &req );
    ethernet_frame_free( &pf );
    ethernet_frame_free( &f );
    ipv4_datagram_free( &ping );
    ipv4_datagram_free( &rep );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

TEST( delivers_tcp_udp_for_us_only )
{
    rig r;
    rig_open( &r );
    ipv4_datagram d, out;
    ipv4_datagram_init( &d );
    ipv4_datagram_init( &out );

    udp_wrap_in_ip( 0x08080808, 53, OUR_IP, 5000, "answer", 6, &d );
    ethernet_frame f = ip_from_kernel( &r.h.nic.ethernet_address, &d );
    CHECK( kernel_send( &r, &f, &out ) );
    CHECK_EQ( out.header.proto, IPV4_PROTO_UDP );
    CHECK_EQ( out.header.src, 0x08080808 );
    ethernet_frame_free( &f );

    udp_wrap_in_ip( 0x08080808, 53, NEIGHBOR, 5000, "answer", 6, &d ); /* another IP */
    f = ip_from_kernel( &r.h.nic.ethernet_address, &d );
    CHECK( !kernel_send( &r, &f, &out ) );
    ethernet_frame_free( &f );

    const ethernet_address someone_else = { { 2, 9, 9, 9, 9, 9 } }; /* another MAC */
    udp_wrap_in_ip( 0x08080808, 53, OUR_IP, 5000, "answer", 6, &d );
    f = ip_from_kernel( &someone_else, &d );
    CHECK( !kernel_send( &r, &f, &out ) );
    ethernet_frame_free( &f );

    ethernet_frame v6;
    ethernet_frame_init( &v6 );
    v6.header = (ethernet_header){ .dst = ETHERNET_BROADCAST, .src = KERNEL_MAC, .type = 0x86dd };
    bytes_assign( &v6.payload, "ipv6", 4 );
    CHECK( !kernel_send( &r, &v6, &out ) ); /* IPv6 and other types are ignored */
    ethernet_frame_free( &v6 );

    ipv4_datagram_free( &d );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

TEST( delivers_echo_reply_to_caller )
{
    /* Echo REPLIES (answers to our own pings) go up to the caller; echo REQUESTS are
     * answered inside tap_host and never returned. */
    rig r;
    rig_open( &r );
    ipv4_datagram d, out;
    ipv4_datagram_init( &d );
    ipv4_datagram_init( &out );

    ipv4_datagram req;
    ipv4_datagram_init( &req );
    icmp_make_echo_request( OUR_IP, 0x08080808, 0x55aa, 3, "hello", 5, &req );
    icmp_make_echo_reply( &req, &d ); /* what 8.8.8.8 would send back */
    ethernet_frame f = ip_from_kernel( &r.h.nic.ethernet_address, &d );
    CHECK( kernel_send( &r, &f, &out ) );
    uint16_t id = 0, seq = 0;
    CHECK( icmp_parse_echo_reply( &out, &id, &seq, NULL, NULL ) );
    CHECK_EQ( id, 0x55aa );
    CHECK_EQ( seq, 3 );
    CHECK_EQ( r.h.pings_answered, 0 );
    ethernet_frame_free( &f );

    ipv4_datagram ping = ping_request( 9 ); /* a request TO us is not returned */
    f = ip_from_kernel( &r.h.nic.ethernet_address, &ping );
    CHECK( !kernel_send( &r, &f, &out ) );
    CHECK_EQ( r.h.pings_answered, 1 );

    ethernet_frame_free( &f );
    ipv4_datagram_free( &ping );
    ipv4_datagram_free( &req );
    ipv4_datagram_free( &d );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

/* ------------------------------------------------------------------ loopback */

TEST( source_address_for_loopback )
{
    rig r;
    rig_open( &r );
    CHECK( ip_is_loopback( IP_LOOPBACK ) && ip_is_loopback( 0x7fffffffu ) && !ip_is_loopback( OUR_IP ) );
    CHECK_EQ( tap_host_source_for( &r.h, IP_LOOPBACK ), IP_LOOPBACK );
    CHECK_EQ( tap_host_source_for( &r.h, 0x7f050505u ), IP_LOOPBACK ); /* any 127/8: from 127.0.0.1 */
    CHECK_EQ( tap_host_source_for( &r.h, OUR_IP ), OUR_IP );
    CHECK_EQ( tap_host_source_for( &r.h, 0x08080808 ), OUR_IP );
    rig_close( &r );
}

/* ping 127.0.0.1 (or our own IP): answered inside, the reply comes back out; no frame at all */
static void check_ping_self( uint32_t dst )
{
    rig r;
    rig_open( &r );
    ipv4_datagram d, out;
    ipv4_datagram_init( &d );
    ipv4_datagram_init( &out );

    CHECK( !tap_host_pending( &r.h ) );
    icmp_make_echo_request( tap_host_source_for( &r.h, dst ), dst, 0x1234, 1, "self", 4, &d );
    tap_host_send( &r.h, &d );
    CHECK( tap_host_pending( &r.h ) );
    CHECK( !tap_host_receive( &r.h, &out ) ); /* the request: answered here, not returned */
    CHECK_EQ( r.h.pings_answered, 1 );
    CHECK( tap_host_pending( &r.h ) ); /* ... and the reply looped back too */
    CHECK( tap_host_receive( &r.h, &out ) );
    uint16_t id = 0, seq = 0;
    CHECK( icmp_parse_echo_reply( &out, &id, &seq, NULL, NULL ) );
    CHECK_EQ( id, 0x1234 );
    CHECK_EQ( out.header.src, dst );
    CHECK_EQ( out.header.dst, tap_host_source_for( &r.h, dst ) );
    CHECK( !tap_host_pending( &r.h ) );
    CHECK_EQ( r.h.loopback_sent, 2 );

    ethernet_frame f;
    ethernet_frame_init( &f );
    CHECK( !kernel_recv( &r, &f ) ); /* nothing on the link: no ARP, no IP */
    CHECK_EQ( r.h.frames_out, 0 );
    ethernet_frame_free( &f );
    ipv4_datagram_free( &d );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

TEST( ping_localhost_loops_back )
{
    check_ping_self( IP_LOOPBACK );
    check_ping_self( 0x7f050505u ); /* 127.5.5.5 answers too, like Linux */
}

TEST( ping_own_address_loops_back )
{
    check_ping_self( OUR_IP );
}

TEST( udp_to_ourselves_loops_back )
{
    rig r;
    rig_open( &r );
    ipv4_datagram d, out;
    ipv4_datagram_init( &d );
    ipv4_datagram_init( &out );

    udp_wrap_in_ip( IP_LOOPBACK, 4000, IP_LOOPBACK, 5000, "to lo", 5, &d );
    tap_host_send( &r.h, &d );
    udp_wrap_in_ip( OUR_IP, 4000, OUR_IP, 5000, "to me", 5, &d );
    tap_host_send( &r.h, &d );

    CHECK( tap_host_receive( &r.h, &out ) ); /* in the order sent */
    CHECK_EQ( out.header.proto, IPV4_PROTO_UDP );
    CHECK_EQ( out.header.dst, IP_LOOPBACK );
    CHECK( tap_host_receive( &r.h, &out ) );
    CHECK_EQ( out.header.dst, OUR_IP );
    CHECK( !tap_host_pending( &r.h ) );

    ethernet_frame f;
    ethernet_frame_init( &f );
    CHECK( !kernel_recv( &r, &f ) );
    ethernet_frame_free( &f );
    ipv4_datagram_free( &d );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

TEST( loopback_queue_full_drops )
{
    rig r;
    rig_open( &r );
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    for ( int i = 0; i < TAP_LOOPBACK_QUEUE + 3; ++i ) {
        udp_wrap_in_ip( IP_LOOPBACK, 4000, IP_LOOPBACK, 5000, "x", 1, &d );
        tap_host_send( &r.h, &d );
    }
    CHECK_EQ( r.h.loopback_len, TAP_LOOPBACK_QUEUE );
    CHECK_EQ( r.h.loopback_dropped, 3 );
    ipv4_datagram_free( &d );
    rig_close( &r ); /* frees the queued datagrams (ASan would report a leak) */
}

TEST( drops_loopback_martians_from_the_link )
{
    rig r;
    rig_open( &r );
    ipv4_datagram d, out;
    ipv4_datagram_init( &d );
    ipv4_datagram_init( &out );

    /* to 127.0.0.1 but on the wire, to our MAC: Linux drops it, and so do we */
    udp_wrap_in_ip( GATEWAY, 53, IP_LOOPBACK, 5000, "martian", 7, &d );
    ethernet_frame f = ip_from_kernel( &r.h.nic.ethernet_address, &d );
    CHECK( !kernel_send( &r, &f, &out ) );
    ethernet_frame_free( &f );

    /* from 127.0.0.1, on the wire */
    udp_wrap_in_ip( IP_LOOPBACK, 53, OUR_IP, 5000, "martian", 7, &d );
    f = ip_from_kernel( &r.h.nic.ethernet_address, &d );
    CHECK( !kernel_send( &r, &f, &out ) );
    ethernet_frame_free( &f );

    /* a ping from 127.0.0.1 on the wire gets no answer */
    ipv4_datagram ping;
    ipv4_datagram_init( &ping );
    icmp_make_echo_request( IP_LOOPBACK, OUR_IP, 1, 1, "x", 1, &ping );
    f = ip_from_kernel( &r.h.nic.ethernet_address, &ping );
    CHECK( !kernel_send( &r, &f, &out ) );
    CHECK_EQ( r.h.pings_answered, 0 );
    ethernet_frame_free( &f );

    ipv4_datagram_free( &ping );
    ipv4_datagram_free( &d );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

int main( void )
{
    RUN( answers_kernel_arp_request );
    RUN( next_hop_uses_gateway_or_neighbor );
    RUN( answers_ping );
    RUN( delivers_tcp_udp_for_us_only );
    RUN( delivers_echo_reply_to_caller );
    RUN( source_address_for_loopback );
    RUN( ping_localhost_loops_back );
    RUN( ping_own_address_loops_back );
    RUN( udp_to_ourselves_loops_back );
    RUN( loopback_queue_full_drops );
    RUN( drops_loopback_martians_from_the_link );
    return test_summary( "test_tap_host" );
}
