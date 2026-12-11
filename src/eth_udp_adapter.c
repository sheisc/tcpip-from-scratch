// SPDX-License-Identifier: GPL-2.0-only
/*
 * Adapter 2: TCP-in-IPv4-in-Ethernet-in-UDP.
 *
 * Our NetworkInterface turns IP datagrams into Ethernet frames (doing ARP), and each frame
 * is sent as the payload of an ordinary kernel UDP datagram to a "physical" peer.
 * So the UDP socket plays the role of the Ethernet cable.
 */

#include "network_interface.h"
#include "tcp_adapter.h"
#include "util.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct
{
    tcp_adapter base; /* must be first */
    network_interface nic;
    uint32_t next_hop;
    bool connected; /* do we know the physical peer yet? */
    struct sockaddr_in peer;
    ipv4_datagram dgram;
    ethernet_frame frame;
    bytes buf;
} eth_udp_adapter;

/* NetworkInterface output port: one frame = one UDP datagram. */
static void udp_transmit( void* ctx, const network_interface* nic, const ethernet_frame* frame )
{
    (void)nic;
    eth_udp_adapter* e = ctx;
    if ( !e->connected ) {
        fprintf( stderr, "DEBUG: dropping frame: physical peer not known yet\n" );
        return;
    }
    bytes_clear( &e->buf );
    ethernet_frame_serialize( frame, &e->buf );
    if ( sendto( e->base.fd, e->buf.data, e->buf.len, 0, (struct sockaddr*)&e->peer, sizeof e->peer ) < 0 ) {
        perror( "sendto" );
    }
}

void eth_udp_adapter_connect( tcp_adapter* a, uint32_t physical_ip, uint16_t physical_port )
{
    eth_udp_adapter* e = (eth_udp_adapter*)a;
    e->peer = (struct sockaddr_in){
        .sin_family = AF_INET,
        .sin_port = htons( physical_port ),
        .sin_addr.s_addr = htonl( physical_ip ),
    };
    e->connected = true;
    fprintf( stderr, "DEBUG: Initiating physical tunnel to %s:%u.\n", ip_to_string( physical_ip ), physical_port );
}

static bool eu_read( tcp_adapter* a, tcp_message* msg )
{
    eth_udp_adapter* e = (eth_udp_adapter*)a;
    uint8_t packet[65536];
    struct sockaddr_in from;
    socklen_t fromlen = sizeof from;

    /* 1. UDP payload -> Ethernet frame */
    const ssize_t n = recvfrom( a->fd, packet, sizeof packet, 0, (struct sockaddr*)&from, &fromlen );
    if ( n < 0 ) {
        die( "recvfrom" );
    }
    if ( !ethernet_frame_parse( &e->frame, packet, (size_t)n ) ) {
        return false;
    }
    if ( !e->connected ) { /* a server learns its physical peer from the first datagram */
        eth_udp_adapter_connect( a, ntohl( from.sin_addr.s_addr ), ntohs( from.sin_port ) );
    }

    /* 2. Ethernet frame -> NetworkInterface (MAC filter, ARP) -> maybe an IP datagram */
    nic_recv_frame( &e->nic, &e->frame );
    bool got = false;
    while ( nic_pop_received( &e->nic, &e->dgram ) ) {
        /* 3. IP datagram -> TCP message */
        if ( !got && tcp_unwrap_from_ip( &a->cfg, &e->dgram, msg ) ) {
            got = true;
        }
    }
    return got;
}

static void eu_write( tcp_adapter* a, const tcp_message* msg )
{
    eth_udp_adapter* e = (eth_udp_adapter*)a;
    tcp_wrap_in_ip( &a->cfg, msg, &e->dgram );
    nic_send_datagram( &e->nic, &e->dgram, e->next_hop ); /* everything goes via the default router */
}

static void eu_tick( tcp_adapter* a, uint64_t ms )
{
    eth_udp_adapter* e = (eth_udp_adapter*)a;
    nic_tick( &e->nic, ms * 5 ); /* 5x speed, so stale ARP entries expire quickly */
}

static void eu_destroy( tcp_adapter* a )
{
    eth_udp_adapter* e = (eth_udp_adapter*)a;
    close( a->fd );
    nic_free( &e->nic );
    ipv4_datagram_free( &e->dgram );
    ethernet_frame_free( &e->frame );
    bytes_free( &e->buf );
    free( e );
}

tcp_adapter* eth_udp_adapter_new( uint16_t physical_port, uint32_t virtual_ip, uint32_t next_hop )
{
    const int fd = socket( AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0 );
    if ( fd < 0 ) {
        die( "socket" );
    }
    const struct sockaddr_in local = { .sin_family = AF_INET, .sin_port = htons( physical_port ) };
    if ( bind( fd, (const struct sockaddr*)&local, sizeof local ) < 0 ) {
        die( "bind UDP port %u", physical_port );
    }

    eth_udp_adapter* e = xcalloc( 1, sizeof *e );
    e->base = (tcp_adapter){ .fd = fd, .read = eu_read, .write = eu_write, .tick = eu_tick, .destroy = eu_destroy };
    e->next_hop = next_hop;
    const ethernet_address mac = random_ethernet_address();
    nic_init(
      &e->nic, "TCP over IP over Ethernet over UDP", (nic_output_port){ udp_transmit, e }, &mac, virtual_ip );
    ipv4_datagram_init( &e->dgram );
    ethernet_frame_init( &e->frame );
    bytes_init( &e->buf );
    return &e->base;
}
