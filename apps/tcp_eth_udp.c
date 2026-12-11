// SPDX-License-Identifier: GPL-2.0-only
/*
 * tcp_eth_udp: a full-stack endpoint for the "virtual Internet" (CS144 checkpoint 7).
 *
 *   our TCP -> our IPv4 -> our NetworkInterface (Ethernet + ARP) -> kernel UDP -> peer
 *
 * client <physical src port> <physical dest ip:port> <virtual router> <virtual local ip> <virtual peer ip:port>
 * server <physical src port> <virtual router> <virtual local ip:port>
 */

#include "address.h"
#include "tcp_socket.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage( const char* argv0 )
{
    fprintf( stderr,
             "Usage: %s ARGS\n\n"
             "      ARGS = client <physical src port> <physical dest addr:port> <virtual default router> "
             "<virtual local addr> <virtual peer addr:port>\n"
             "   or ARGS = server <physical src port> <virtual default router> <virtual local addr:port>\n\n",
             argv0 );
    exit( EXIT_FAILURE );
}

static uint16_t parse_port( const char* s )
{
    uint16_t port;
    if ( !resolve_address( "0", s, NULL, &port ) ) {
        exit( EXIT_FAILURE );
    }
    return port;
}

static uint32_t parse_ip( const char* s )
{
    uint32_t ip;
    if ( !resolve_address( s, NULL, &ip, NULL ) ) {
        exit( EXIT_FAILURE );
    }
    return ip;
}

int main( int argc, char* argv[] )
{
    tcp_adapter* adapter;
    bool is_client;

    if ( argc == 7 && !strcmp( argv[1], "client" ) ) {
        is_client = true;
        uint32_t phys_ip, virt_peer_ip;
        uint16_t phys_port, virt_peer_port;
        if ( !parse_ip_port( argv[3], &phys_ip, &phys_port )
             || !parse_ip_port( argv[6], &virt_peer_ip, &virt_peer_port ) ) {
            return EXIT_FAILURE;
        }
        adapter = eth_udp_adapter_new( parse_port( argv[2] ), parse_ip( argv[5] ), parse_ip( argv[4] ) );
        eth_udp_adapter_connect( adapter, phys_ip, phys_port );
        adapter->cfg = (tcp_ip_config){
            .src_ip = parse_ip( argv[5] ),
            .src_port = (uint16_t)( 1024 + random_u32() % 60000 ),
            .dst_ip = virt_peer_ip,
            .dst_port = virt_peer_port,
        };
        fprintf(
          stderr, "DEBUG: Connecting from %s:%u...\n", ip_to_string( adapter->cfg.src_ip ), adapter->cfg.src_port );
    } else if ( argc == 5 && !strcmp( argv[1], "server" ) ) {
        is_client = false;
        uint32_t virt_ip;
        uint16_t virt_port;
        if ( !parse_ip_port( argv[4], &virt_ip, &virt_port ) ) {
            return EXIT_FAILURE;
        }
        adapter = eth_udp_adapter_new( parse_port( argv[2] ), virt_ip, parse_ip( argv[3] ) );
        adapter->cfg = (tcp_ip_config){ .src_ip = virt_ip, .src_port = virt_port };
    } else {
        usage( argv[0] );
    }

    tcp_socket sock;
    tcp_socket_init( &sock, adapter );
    tcp_config cfg = tcp_config_default();
    cfg.isn = random_u32();

    const bool ok = is_client ? tcp_socket_connect( &sock, &cfg ) : tcp_socket_listen_and_accept( &sock, &cfg );
    if ( ok ) {
        tcp_socket_copy_stdio( &sock );
        tcp_socket_wait_until_closed( &sock );
    }
    tcp_socket_free( &sock );
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
