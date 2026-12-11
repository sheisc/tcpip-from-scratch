// SPDX-License-Identifier: GPL-2.0-only
#include "network_interface.h"
#include "router.h"
#include "test.h"

/* ---- capture frames sent by a NetworkInterface ---- */

typedef struct
{
    ethernet_frame frames[32];
    int n;
} frame_log;

static void log_fn( void* ctx, const network_interface* nic, const ethernet_frame* f )
{
    (void)nic;
    frame_log* l = ctx;
    ethernet_frame_init( &l->frames[l->n] );
    l->frames[l->n].header = f->header;
    bytes_copy( &l->frames[l->n].payload, &f->payload );
    ++l->n;
}

static void log_clear( frame_log* l )
{
    for ( int i = 0; i < l->n; ++i ) {
        ethernet_frame_free( &l->frames[i] );
    }
    l->n = 0;
}

static const ethernet_address MAC_US = { { 2, 0, 0, 0, 0, 1 } };
static const ethernet_address MAC_THEM = { { 2, 0, 0, 0, 0, 2 } };
#define IP_US 0x0a000001u
#define IP_THEM 0x0a000002u

static ipv4_datagram make_dgram( uint32_t src, uint32_t dst, uint8_t ttl )
{
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    d.header.src = src;
    d.header.dst = dst;
    d.header.ttl = ttl;
    bytes_assign( &d.payload, "data", 4 );
    d.header.len = IPV4_HEADER_LENGTH + 4;
    ipv4_compute_checksum( &d.header );
    return d;
}

static ethernet_frame arp_frame( uint16_t op,
                                 const ethernet_address* src_mac,
                                 uint32_t src_ip,
                                 const ethernet_address* dst_mac,
                                 uint32_t target_ip )
{
    arp_message a = arp_message_make( op );
    a.sender_ethernet_address = *src_mac;
    a.sender_ip_address = src_ip;
    if ( op == ARP_OPCODE_REPLY ) {
        a.target_ethernet_address = *dst_mac;
    }
    a.target_ip_address = target_ip;
    ethernet_frame f;
    ethernet_frame_init( &f );
    f.header = (ethernet_header){ .dst = *dst_mac, .src = *src_mac, .type = ETHERTYPE_ARP };
    arp_message_serialize( &a, &f.payload );
    return f;
}

static bool is_arp_request_for( const ethernet_frame* f, uint32_t ip )
{
    arp_message a;
    return f->header.type == ETHERTYPE_ARP && ethernet_address_equal( &f->header.dst, &ETHERNET_BROADCAST )
           && arp_message_parse( &a, f->payload.data, f->payload.len ) && a.opcode == ARP_OPCODE_REQUEST
           && a.target_ip_address == ip;
}

TEST( arp_then_send )
{
    frame_log l = { 0 };
    network_interface n;
    nic_init( &n, "eth0", (nic_output_port){ log_fn, &l }, &MAC_US, IP_US );

    ipv4_datagram d = make_dgram( IP_US, 0x08080808, 64 );
    nic_send_datagram( &n, &d, IP_THEM ); /* next hop unknown: ARP request, datagram queued */
    CHECK_EQ( l.n, 1 );
    CHECK( is_arp_request_for( &l.frames[0], IP_THEM ) );

    ipv4_datagram d2 = make_dgram( IP_US, 0x08080808, 64 );
    nic_send_datagram( &n, &d2, IP_THEM ); /* no second request within 5 s */
    CHECK_EQ( l.n, 1 );

    ethernet_frame reply = arp_frame( ARP_OPCODE_REPLY, &MAC_THEM, IP_THEM, &MAC_US, IP_US );
    nic_recv_frame( &n, &reply );
    CHECK_EQ( l.n, 3 ); /* both queued datagrams go out */
    CHECK_EQ( l.frames[1].header.type, ETHERTYPE_IPV4 );
    CHECK( ethernet_address_equal( &l.frames[1].header.dst, &MAC_THEM ) );

    ipv4_datagram d3 = make_dgram( IP_US, 0x08080808, 64 );
    nic_send_datagram( &n, &d3, IP_THEM ); /* now cached: sent immediately */
    CHECK_EQ( l.n, 4 );

    nic_tick( &n, ARP_ENTRY_TTL_MS ); /* cache entry expires */
    ipv4_datagram d4 = make_dgram( IP_US, 0x08080808, 64 );
    nic_send_datagram( &n, &d4, IP_THEM );
    CHECK_EQ( l.n, 5 );
    CHECK( is_arp_request_for( &l.frames[4], IP_THEM ) );

    ethernet_frame_free( &reply );
    log_clear( &l );
    nic_free( &n );
}

TEST( pending_request_expires )
{
    frame_log l = { 0 };
    network_interface n;
    nic_init( &n, "eth0", (nic_output_port){ log_fn, &l }, &MAC_US, IP_US );
    ipv4_datagram d = make_dgram( IP_US, IP_THEM, 64 );
    nic_send_datagram( &n, &d, IP_THEM );
    nic_tick( &n, ARP_REQUEST_TTL_MS - 1 );
    ipv4_datagram d2 = make_dgram( IP_US, IP_THEM, 64 );
    nic_send_datagram( &n, &d2, IP_THEM );
    CHECK_EQ( l.n, 1 );
    nic_tick( &n, 1 ); /* gave up: queued datagrams dropped */
    ipv4_datagram d3 = make_dgram( IP_US, IP_THEM, 64 );
    nic_send_datagram( &n, &d3, IP_THEM );
    CHECK_EQ( l.n, 2 ); /* new request */

    /* a late reply sends only the datagram queued after the retry */
    ethernet_frame reply = arp_frame( ARP_OPCODE_REPLY, &MAC_THEM, IP_THEM, &MAC_US, IP_US );
    nic_recv_frame( &n, &reply );
    CHECK_EQ( l.n, 3 );
    ethernet_frame_free( &reply );
    log_clear( &l );
    nic_free( &n );
}

TEST( answers_arp_requests_for_our_ip )
{
    frame_log l = { 0 };
    network_interface n;
    nic_init( &n, "eth0", (nic_output_port){ log_fn, &l }, &MAC_US, IP_US );

    ethernet_frame other = arp_frame( ARP_OPCODE_REQUEST, &MAC_THEM, IP_THEM, &ETHERNET_BROADCAST, 0x0a000009 );
    nic_recv_frame( &n, &other ); /* not our IP: learn, but don't reply */
    CHECK_EQ( l.n, 0 );

    ethernet_frame req = arp_frame( ARP_OPCODE_REQUEST, &MAC_THEM, IP_THEM, &ETHERNET_BROADCAST, IP_US );
    nic_recv_frame( &n, &req );
    CHECK_EQ( l.n, 1 );
    arp_message a;
    CHECK( arp_message_parse( &a, l.frames[0].payload.data, l.frames[0].payload.len ) );
    CHECK_EQ( a.opcode, ARP_OPCODE_REPLY );
    CHECK( ethernet_address_equal( &a.sender_ethernet_address, &MAC_US ) );
    CHECK( ethernet_address_equal( &l.frames[0].header.dst, &MAC_THEM ) );

    ipv4_datagram d = make_dgram( IP_US, IP_THEM, 64 ); /* learned from the request: no ARP needed */
    nic_send_datagram( &n, &d, IP_THEM );
    CHECK_EQ( l.n, 2 );
    CHECK_EQ( l.frames[1].header.type, ETHERTYPE_IPV4 );

    ethernet_frame_free( &other );
    ethernet_frame_free( &req );
    log_clear( &l );
    nic_free( &n );
}

TEST( receive_filters_by_mac )
{
    frame_log l = { 0 };
    network_interface n;
    nic_init( &n, "eth0", (nic_output_port){ log_fn, &l }, &MAC_US, IP_US );

    ipv4_datagram d = make_dgram( IP_THEM, IP_US, 64 );
    ethernet_frame f;
    ethernet_frame_init( &f );
    f.header = (ethernet_header){ .dst = MAC_THEM, .src = MAC_THEM, .type = ETHERTYPE_IPV4 };
    ipv4_datagram_serialize( &d, &f.payload );
    nic_recv_frame( &n, &f ); /* addressed to someone else */
    CHECK_EQ( nic_received_count( &n ), 0 );

    f.header.dst = MAC_US;
    nic_recv_frame( &n, &f );
    CHECK_EQ( nic_received_count( &n ), 1 );
    ipv4_datagram got;
    ipv4_datagram_init( &got );
    CHECK( nic_pop_received( &n, &got ) );
    CHECK_EQ( got.header.src, IP_THEM );

    ipv4_datagram_free( &got );
    ipv4_datagram_free( &d );
    ethernet_frame_free( &f );
    log_clear( &l );
    nic_free( &n );
}

/* Has the interface sent an IPv4 frame to `dst` as frame number `i`? */
static bool sent_ipv4_to( const frame_log* l, int i, const ethernet_address* dst )
{
    return i < l->n && l->frames[i].header.type == ETHERTYPE_IPV4
           && ethernet_address_equal( &l->frames[i].header.dst, dst );
}

TEST( learns_from_request_for_other_ip )
{
    /* A broadcast ARP request asking for someone else still tells us the sender's mapping. */
    frame_log l = { 0 };
    network_interface n;
    nic_init( &n, "eth0", (nic_output_port){ log_fn, &l }, &MAC_US, IP_US );

    ethernet_frame req = arp_frame( ARP_OPCODE_REQUEST, &MAC_THEM, IP_THEM, &ETHERNET_BROADCAST, 0x0a000009 );
    nic_recv_frame( &n, &req );
    CHECK_EQ( l.n, 0 ); /* not for our IP: no reply */

    ipv4_datagram d = make_dgram( IP_US, IP_THEM, 64 );
    nic_send_datagram( &n, &d, IP_THEM );
    CHECK_EQ( l.n, 1 ); /* sent straight away: no ARP request needed */
    CHECK( sent_ipv4_to( &l, 0, &MAC_THEM ) );

    ethernet_frame_free( &req );
    log_clear( &l );
    nic_free( &n );
}

TEST( refreshes_changed_mac )
{
    /* The same IP shows up with a new MAC (e.g. the program restarted): use the new one,
     * and restart the 30 s lifetime of the entry. */
    static const ethernet_address MAC_NEW = { { 2, 0, 0, 0, 0, 3 } };
    frame_log l = { 0 };
    network_interface n;
    nic_init( &n, "eth0", (nic_output_port){ log_fn, &l }, &MAC_US, IP_US );

    ethernet_frame old_reply = arp_frame( ARP_OPCODE_REPLY, &MAC_THEM, IP_THEM, &MAC_US, IP_US );
    nic_recv_frame( &n, &old_reply );
    nic_tick( &n, 20000 );

    ethernet_frame new_reply = arp_frame( ARP_OPCODE_REPLY, &MAC_NEW, IP_THEM, &MAC_US, IP_US );
    nic_recv_frame( &n, &new_reply );
    ipv4_datagram d = make_dgram( IP_US, IP_THEM, 64 );
    nic_send_datagram( &n, &d, IP_THEM );
    CHECK_EQ( l.n, 1 );
    CHECK( sent_ipv4_to( &l, 0, &MAC_NEW ) );

    nic_tick( &n, 20000 ); /* 40 s after the first reply, but only 20 s after the refresh */
    ipv4_datagram d2 = make_dgram( IP_US, IP_THEM, 64 );
    nic_send_datagram( &n, &d2, IP_THEM );
    CHECK_EQ( l.n, 2 ); /* still cached: no ARP request */
    CHECK( sent_ipv4_to( &l, 1, &MAC_NEW ) );

    ethernet_frame_free( &old_reply );
    ethernet_frame_free( &new_reply );
    log_clear( &l );
    nic_free( &n );
}

TEST( ignores_arp_reply_for_other_mac )
{
    /* An ARP reply sent (unicast) to another host's MAC is not for us: don't learn from it. */
    static const ethernet_address MAC_OTHER = { { 2, 0, 0, 0, 0, 4 } };
    frame_log l = { 0 };
    network_interface n;
    nic_init( &n, "eth0", (nic_output_port){ log_fn, &l }, &MAC_US, IP_US );

    ipv4_datagram d = make_dgram( IP_US, IP_THEM, 64 );
    nic_send_datagram( &n, &d, IP_THEM ); /* queued, ARP request sent */
    CHECK_EQ( l.n, 1 );
    CHECK( is_arp_request_for( &l.frames[0], IP_THEM ) );

    ethernet_frame stray = arp_frame( ARP_OPCODE_REPLY, &MAC_THEM, IP_THEM, &MAC_OTHER, 0x0a000004 );
    nic_recv_frame( &n, &stray );
    CHECK_EQ( l.n, 1 );           /* the queued datagram was NOT released */
    CHECK_EQ( n.pending_len, 1 ); /* still waiting for a reply to us */
    CHECK_EQ( n.cache_len, 0 );   /* nothing learned */

    ethernet_frame reply = arp_frame( ARP_OPCODE_REPLY, &MAC_THEM, IP_THEM, &MAC_US, IP_US );
    nic_recv_frame( &n, &reply ); /* the real reply, addressed to us, does release it */
    CHECK_EQ( l.n, 2 );
    CHECK( sent_ipv4_to( &l, 1, &MAC_THEM ) );

    ethernet_frame_free( &stray );
    ethernet_frame_free( &reply );
    log_clear( &l );
    nic_free( &n );
}

/* ---- router ---- */

/* Deliver a datagram to a router interface as if it came off the wire. */
static void deliver( network_interface* n, uint32_t src, uint32_t dst, uint8_t ttl )
{
    ipv4_datagram d = make_dgram( src, dst, ttl );
    ethernet_frame f;
    ethernet_frame_init( &f );
    f.header = (ethernet_header){ .dst = n->ethernet_address, .src = MAC_THEM, .type = ETHERTYPE_IPV4 };
    ipv4_datagram_serialize( &d, &f.payload );
    nic_recv_frame( n, &f );
    ethernet_frame_free( &f );
    ipv4_datagram_free( &d );
}

/* Which (logged) interface sent an ARP request for `ip`? */
static int who_arped( frame_log* logs, int n_logs, uint32_t ip )
{
    for ( int i = 0; i < n_logs; ++i ) {
        for ( int k = 0; k < logs[i].n; ++k ) {
            if ( is_arp_request_for( &logs[i].frames[k], ip ) ) {
                return i;
            }
        }
    }
    return -1;
}

TEST( router_longest_prefix_match )
{
    enum
    {
        N = 3
    };
    frame_log logs[N] = { 0 };
    network_interface nics[N];
    router r;
    router_init( &r );
    for ( int i = 0; i < N; ++i ) {
        ethernet_address mac = { { 2, 0, 0, 0, 1, (uint8_t)i } };
        nic_init( &nics[i], "if", (nic_output_port){ log_fn, &logs[i] }, &mac, 0xc0a80001u + (uint32_t)( i << 8 ) );
        router_add_interface( &r, &nics[i] );
    }
    router_add_route( &r, 0, 0, true, 0xc0a80002u, 0 );            /* default via 192.168.0.2 on if0 */
    router_add_route( &r, 0x0a000000u, 8, false, 0, 1 );           /* 10/8 direct on if1 */
    router_add_route( &r, 0x0a010000u, 16, true, 0xc0a80202u, 2 ); /* 10.1/16 via 192.168.2.2 on if2 */

    deliver( &nics[0], 0x01010101, 0x0a050505, 64 ); /* 10.5.5.5 -> 10/8, direct */
    router_route( &r );
    CHECK_EQ( who_arped( logs, N, 0x0a050505 ), 1 );

    deliver( &nics[0], 0x01010101, 0x0a010203, 64 ); /* 10.1.2.3 -> 10.1/16 wins over 10/8 */
    router_route( &r );
    CHECK_EQ( who_arped( logs, N, 0xc0a80202u ), 2 );

    deliver( &nics[1], 0x01010101, 0x08080808, 64 ); /* 8.8.8.8 -> default route */
    router_route( &r );
    CHECK_EQ( who_arped( logs, N, 0xc0a80002u ), 0 );

    for ( int i = 0; i < N; ++i ) {
        log_clear( &logs[i] );
    }
    deliver( &nics[0], 0x01010101, 0x0a050505, 1 ); /* TTL 1: dropped */
    router_route( &r );
    /* (10.5.5.5 is still pending ARP, so a forwarded datagram would only be queued, not sent;
     * check the queue instead) */
    CHECK_EQ( nics[1].pending_len, 1 );
    CHECK_EQ( nics[1].pending[0].count, 1 ); /* only the first one, TTL-1 datagram was dropped */
    CHECK_EQ( nics[1].pending[0].datagrams[0].header.ttl, 63 );

    router_free( &r );
    for ( int i = 0; i < N; ++i ) {
        log_clear( &logs[i] );
        nic_free( &nics[i] );
    }
}

TEST( router_drops_broadcast_and_multicast )
{
    /* Broadcasts stay on their own link, and we don't do multicast routing: even with a
     * default route, neither is forwarded. A unicast datagram is, as a control. */
    frame_log logs[2] = { 0 };
    network_interface nics[2];
    router r;
    router_init( &r );
    for ( int i = 0; i < 2; ++i ) {
        ethernet_address mac = { { 2, 0, 0, 0, 2, (uint8_t)i } };
        nic_init( &nics[i], "if", (nic_output_port){ log_fn, &logs[i] }, &mac, 0x0a000001u + (uint32_t)( i << 8 ) );
        router_add_interface( &r, &nics[i] );
    }
    router_add_route( &r, 0, 0, false, 0, 1 ); /* everything -> if1, directly attached */

    deliver( &nics[0], 0x0a000005u, 0xffffffffu, 64 ); /* limited broadcast */
    deliver( &nics[0], 0x0a000005u, 0xef010203u, 64 ); /* multicast 239.1.2.3 */
    router_route( &r );
    CHECK_EQ( logs[1].n, 0 );
    CHECK_EQ( nics[1].pending_len, 0 );

    deliver( &nics[0], 0x0a000005u, 0x08080808u, 64 ); /* unicast: forwarded (ARP for it) */
    router_route( &r );
    CHECK_EQ( logs[1].n, 1 );
    CHECK( is_arp_request_for( &logs[1].frames[0], 0x08080808u ) );

    router_free( &r );
    for ( int i = 0; i < 2; ++i ) {
        log_clear( &logs[i] );
        nic_free( &nics[i] );
    }
}

int main( void )
{
    RUN( arp_then_send );
    RUN( pending_request_expires );
    RUN( answers_arp_requests_for_our_ip );
    RUN( receive_filters_by_mac );
    RUN( learns_from_request_for_other_ip );
    RUN( refreshes_changed_mac );
    RUN( ignores_arp_reply_for_other_mac );
    RUN( router_longest_prefix_match );
    RUN( router_drops_broadcast_and_multicast );
    return test_summary( "test_network" );
}
