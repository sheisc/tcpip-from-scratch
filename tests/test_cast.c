// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcast, multicast and IGMP in tap_host, against a fake TAP device (a socketpair that
 * keeps frame boundaries, with the test playing the kernel). No root needed.
 */

#include "icmp.h"
#include "igmp.h"
#include "tap_host.h"
#include "test.h"
#include "udp.h"
#include "wire.h"

#include <sys/socket.h>
#include <unistd.h>

#define OUR_IP 0xa9fef409u       /* 169.254.244.9 */
#define GATEWAY 0xa9fef401u      /* 169.254.244.1 */
#define SUBNET_BCAST 0xa9fef4ffu /* 169.254.244.255 */
#define GROUP 0xef010203u        /* 239.1.2.3 */
#define GROUP_TWIN 0xef810203u   /* 239.129.2.3: same MAC as GROUP (only 23 bits are mapped) */
#define GROUP2 0xe00000fbu       /* 224.0.0.251 */
static const ethernet_address KERNEL_MAC = { { 0xba, 0xa3, 0x64, 0xfd, 0x7c, 0xfd } };
static const ethernet_address GROUP_MAC = { { 0x01, 0x00, 0x5e, 0x01, 0x02, 0x03 } };

typedef struct
{
    tap_host h;
    int kernel;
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

/* the next frame the stack sent, if any */
static bool kernel_recv( rig* r, ethernet_frame* f )
{
    uint8_t buf[2048];
    const ssize_t n = recv( r->kernel, buf, sizeof buf, MSG_DONTWAIT );
    return n > 0 && ethernet_frame_parse( f, buf, (size_t)n );
}

static int frames_pending( rig* r )
{
    ethernet_frame f;
    ethernet_frame_init( &f );
    int n = 0;
    while ( kernel_recv( r, &f ) ) {
        ++n;
    }
    ethernet_frame_free( &f );
    return n;
}

/* the kernel sends datagram d in a frame to dst_mac; does the stack hand something up? */
static bool kernel_send( rig* r, const ethernet_address* dst_mac, const ipv4_datagram* d, ipv4_datagram* out )
{
    ethernet_frame f;
    ethernet_frame_init( &f );
    f.header = (ethernet_header){ .dst = *dst_mac, .src = KERNEL_MAC, .type = ETHERTYPE_IPV4 };
    ipv4_datagram_serialize( d, &f.payload );
    bytes b;
    bytes_init( &b );
    ethernet_frame_serialize( &f, &b );
    CHECK( write( r->kernel, b.data, b.len ) == (ssize_t)b.len );
    bytes_free( &b );
    ethernet_frame_free( &f );
    return tap_host_receive( &r->h, out );
}

static bool kernel_sends_udp( rig* r,
                              const ethernet_address* dst_mac,
                              uint32_t src,
                              uint32_t dst,
                              ipv4_datagram* out )
{
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    udp_wrap_in_ip( src, 4000, dst, 5144, "hi", 2, &d );
    const bool got = kernel_send( r, dst_mac, &d, out );
    ipv4_datagram_free( &d );
    return got;
}

/* parse the IGMP message in frame f */
static bool frame_igmp( const ethernet_frame* f, ipv4_datagram* d, uint8_t* type, uint32_t* group )
{
    return f->header.type == ETHERTYPE_IPV4 && ipv4_datagram_parse( d, f->payload.data, f->payload.len )
           && igmp_parse( d, type, group );
}

TEST( multicast_mac_mapping )
{
    const ethernet_address a = multicast_mac( 0xe0010203u ); /* 224.1.2.3 */
    CHECK( ethernet_address_equal( &a, &GROUP_MAC ) );
    const ethernet_address b = multicast_mac( GROUP_TWIN ); /* bit 23 of the group is dropped */
    CHECK( ethernet_address_equal( &b, &GROUP_MAC ) );
    const ethernet_address c = multicast_mac( IP_ALL_HOSTS );
    const ethernet_address all_hosts = { { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x01 } };
    CHECK( ethernet_address_equal( &c, &all_hosts ) );
    CHECK( ip_is_multicast( 0xe0000000u ) && ip_is_multicast( 0xefffffffu ) );
    CHECK( !ip_is_multicast( 0xdfffffffu ) && !ip_is_multicast( 0xf0000000u ) );
}

TEST( classify_destinations )
{
    rig r;
    rig_open( &r );
    CHECK_EQ( tap_host_subnet_broadcast( &r.h ), SUBNET_BCAST );
    CHECK_EQ( tap_host_classify( &r.h, IP_LIMITED_BROADCAST ), TAP_DST_BROADCAST );
    CHECK_EQ( tap_host_classify( &r.h, SUBNET_BCAST ), TAP_DST_BROADCAST );
    CHECK_EQ( tap_host_classify( &r.h, 0xa9fef5ffu ), TAP_DST_UNICAST ); /* another subnet's broadcast */
    CHECK_EQ( tap_host_classify( &r.h, GROUP ), TAP_DST_MULTICAST );
    CHECK_EQ( tap_host_classify( &r.h, 0x08080808u ), TAP_DST_UNICAST );
    rig_close( &r );
}

TEST( send_broadcast_and_multicast_without_arp )
{
    rig r;
    rig_open( &r );
    ethernet_frame f;
    ethernet_frame_init( &f );
    ipv4_datagram d;
    ipv4_datagram_init( &d );

    const uint32_t dsts[3] = { IP_LIMITED_BROADCAST, SUBNET_BCAST, GROUP };
    const ethernet_address* macs[3] = { &ETHERNET_BROADCAST, &ETHERNET_BROADCAST, &GROUP_MAC };
    for ( int i = 0; i < 3; ++i ) {
        udp_wrap_in_ip( OUR_IP, 5144, dsts[i], 5144, "x", 1, &d );
        tap_host_send( &r.h, &d );
        CHECK( kernel_recv( &r, &f ) );
        CHECK_EQ( f.header.type, ETHERTYPE_IPV4 ); /* the datagram itself, not an ARP request */
        CHECK( ethernet_address_equal( &f.header.dst, macs[i] ) );
        CHECK_EQ( frames_pending( &r ), 0 );
    }
    CHECK_EQ( r.h.nic.pending_len, 0 ); /* nothing waiting for ARP */

    ethernet_frame_free( &f );
    ipv4_datagram_free( &d );
    rig_close( &r );
}

TEST( receive_broadcast )
{
    rig r;
    rig_open( &r );
    ipv4_datagram out;
    ipv4_datagram_init( &out );

    CHECK( kernel_sends_udp( &r, &ETHERNET_BROADCAST, GATEWAY, IP_LIMITED_BROADCAST, &out ) );
    CHECK_EQ( out.header.dst, IP_LIMITED_BROADCAST );
    CHECK( kernel_sends_udp( &r, &ETHERNET_BROADCAST, GATEWAY, SUBNET_BCAST, &out ) );
    CHECK_EQ( out.header.dst, SUBNET_BCAST );
    CHECK( !kernel_sends_udp( &r, &ETHERNET_BROADCAST, GATEWAY, 0xa9fef5ffu, &out ) ); /* other subnet */
    CHECK( !kernel_sends_udp( &r, &ETHERNET_BROADCAST, OUR_IP, SUBNET_BCAST, &out ) ); /* our own echo */

    ipv4_datagram tcp; /* TCP is unicast only */
    ipv4_datagram_init( &tcp );
    tcp.header.dst = SUBNET_BCAST;
    tcp.header.src = GATEWAY;
    bytes_assign( &tcp.payload, "01234567890123456789", 20 );
    tcp.header.len = 40;
    ipv4_compute_checksum( &tcp.header );
    CHECK( !kernel_send( &r, &ETHERNET_BROADCAST, &tcp, &out ) );

    ipv4_datagram_free( &tcp );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

TEST( multicast_receive_filter )
{
    rig r;
    rig_open( &r );
    ipv4_datagram out;
    ipv4_datagram_init( &out );

    CHECK( !kernel_sends_udp( &r, &GROUP_MAC, GATEWAY, GROUP, &out ) ); /* not joined: MAC filter */
    CHECK( tap_host_join_group( &r.h, GROUP ) );
    CHECK( kernel_sends_udp( &r, &GROUP_MAC, GATEWAY, GROUP, &out ) );
    CHECK_EQ( out.header.dst, GROUP );
    CHECK( !kernel_sends_udp( &r, &GROUP_MAC, GATEWAY, GROUP_TWIN, &out ) ); /* same MAC, other group */
    CHECK( tap_host_leave_group( &r.h, GROUP ) );
    CHECK( !kernel_sends_udp( &r, &GROUP_MAC, GATEWAY, GROUP, &out ) );

    const ethernet_address all_hosts = multicast_mac( IP_ALL_HOSTS ); /* always a member */
    CHECK( kernel_sends_udp( &r, &all_hosts, GATEWAY, IP_ALL_HOSTS, &out ) );
    CHECK( !tap_host_join_group( &r.h, 0x08080808u ) ); /* not a multicast address */

    ipv4_datagram_free( &out );
    rig_close( &r );
}

TEST( igmp_report_and_leave )
{
    rig r;
    rig_open( &r );
    ethernet_frame f;
    ethernet_frame_init( &f );
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    uint8_t type;
    uint32_t group;

    CHECK( tap_host_join_group( &r.h, GROUP ) ); /* first join: membership report */
    CHECK( kernel_recv( &r, &f ) );
    CHECK( ethernet_address_equal( &f.header.dst, &GROUP_MAC ) );
    CHECK( frame_igmp( &f, &d, &type, &group ) );
    CHECK_EQ( type, IGMP_V2_REPORT );
    CHECK_EQ( group, GROUP );
    CHECK_EQ( d.header.dst, GROUP ); /* a report is sent to the group itself */
    CHECK_EQ( d.header.ttl, 1 );
    CHECK_EQ( d.header.proto, IPV4_PROTO_IGMP );

    CHECK( tap_host_join_group( &r.h, GROUP ) ); /* second join: counted, no new report */
    CHECK_EQ( frames_pending( &r ), 0 );
    CHECK( tap_host_leave_group( &r.h, GROUP ) ); /* still one member left: no leave yet */
    CHECK_EQ( frames_pending( &r ), 0 );

    CHECK( tap_host_leave_group( &r.h, GROUP ) ); /* last leave: leave message to all routers */
    CHECK( kernel_recv( &r, &f ) );
    const ethernet_address all_routers = multicast_mac( IP_ALL_ROUTERS );
    CHECK( ethernet_address_equal( &f.header.dst, &all_routers ) );
    CHECK( frame_igmp( &f, &d, &type, &group ) );
    CHECK_EQ( type, IGMP_LEAVE );
    CHECK_EQ( group, GROUP );
    CHECK_EQ( d.header.dst, IP_ALL_ROUTERS );
    CHECK( !tap_host_leave_group( &r.h, GROUP ) ); /* not a member any more */

    d.payload.data[5] ^= 1; /* corrupted IGMP: checksum fails */
    CHECK( !igmp_parse( &d, &type, &group ) );

    ethernet_frame_free( &f );
    ipv4_datagram_free( &d );
    rig_close( &r );
}

TEST( igmp_answers_queries )
{
    rig r;
    rig_open( &r );
    ipv4_datagram q, out;
    ipv4_datagram_init( &q );
    ipv4_datagram_init( &out );
    const ethernet_address all_hosts = multicast_mac( IP_ALL_HOSTS );

    /* a general query with no groups joined: nothing to report */
    igmp_make_message( IGMP_QUERY, GATEWAY, 0, &q );
    q.header.dst = IP_ALL_HOSTS;
    ipv4_compute_checksum( &q.header );
    CHECK( !kernel_send( &r, &all_hosts, &q, &out ) ); /* IGMP is never handed up */
    CHECK_EQ( frames_pending( &r ), 0 );

    tap_host_join_group( &r.h, GROUP );
    tap_host_join_group( &r.h, GROUP2 );
    CHECK_EQ( frames_pending( &r ), 2 ); /* the two join reports */

    CHECK( !kernel_send( &r, &all_hosts, &q, &out ) ); /* general query: a report per group */
    CHECK_EQ( frames_pending( &r ), 2 );

    igmp_make_message( IGMP_QUERY, GATEWAY, GROUP, &q ); /* group-specific query */
    q.header.dst = GROUP;
    ipv4_compute_checksum( &q.header );
    CHECK( !kernel_send( &r, &GROUP_MAC, &q, &out ) );
    ethernet_frame f;
    ethernet_frame_init( &f );
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    uint8_t type;
    uint32_t group;
    CHECK( kernel_recv( &r, &f ) && frame_igmp( &f, &d, &type, &group ) );
    CHECK_EQ( type, IGMP_V2_REPORT );
    CHECK_EQ( group, GROUP );
    CHECK_EQ( frames_pending( &r ), 0 ); /* only that group */

    ethernet_frame_free( &f );
    ipv4_datagram_free( &d );
    ipv4_datagram_free( &q );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

TEST( no_reply_to_broadcast_or_multicast_ping )
{
    rig r;
    rig_open( &r );
    ipv4_datagram ping, out;
    ipv4_datagram_init( &ping );
    ipv4_datagram_init( &out );
    tap_host_join_group( &r.h, GROUP );
    frames_pending( &r );

    icmp_make_echo_request( GATEWAY, SUBNET_BCAST, 1, 1, "x", 1, &ping );
    CHECK( !kernel_send( &r, &ETHERNET_BROADCAST, &ping, &out ) );
    icmp_make_echo_request( GATEWAY, GROUP, 1, 2, "x", 1, &ping );
    CHECK( !kernel_send( &r, &GROUP_MAC, &ping, &out ) );
    CHECK_EQ( frames_pending( &r ), 0 );
    CHECK_EQ( r.h.pings_answered, 0 );

    ipv4_datagram_free( &ping );
    ipv4_datagram_free( &out );
    rig_close( &r );
}

int main( void )
{
    RUN( multicast_mac_mapping );
    RUN( classify_destinations );
    RUN( send_broadcast_and_multicast_without_arp );
    RUN( receive_broadcast );
    RUN( multicast_receive_filter );
    RUN( igmp_report_and_leave );
    RUN( igmp_answers_queries );
    RUN( no_reply_to_broadcast_or_multicast_ping );
    return test_summary( "test_cast" );
}
