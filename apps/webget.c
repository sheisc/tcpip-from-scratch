// SPDX-License-Identifier: GPL-2.0-only
/*
 * webget: fetch a URL over HTTP using OUR OWN TCP, IP, Ethernet and ARP, through the
 * TAP device tap144 (create it first with `scripts/tap.sh start`).
 *
 * Usage: webget HOST PATH        e.g. webget cs144.keithw.org /hello
 */

#include "address.h"
#include "tap_host.h"
#include "tcp_socket.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main( int argc, char* argv[] )
{
    if ( argc != 3 ) {
        fprintf( stderr, "Usage: %s HOST PATH\n\tExample: %s stanford.edu /class/cs144\n", argv[0], argv[0] );
        return EXIT_FAILURE;
    }
    const char* host = argv[1];
    const char* path = argv[2];

    uint32_t local, gateway, dst_ip;
    uint16_t dst_port;
    if ( !resolve_address( host, "http", &dst_ip, &dst_port )
         || !resolve_address( TAP_DFLT_ADDRESS, NULL, &local, NULL )
         || !resolve_address( TAP_DFLT_GATEWAY, NULL, &gateway, NULL ) ) {
        return EXIT_FAILURE;
    }
    tcp_adapter* adapter = tap_adapter_new( TAP_DFLT_DEVICE, local, TAP_DFLT_PREFIX_LEN, gateway );
    adapter->cfg.dst_ip = dst_ip;
    adapter->cfg.dst_port = dst_port;
    adapter->cfg.src_port = (uint16_t)( 1024 + random_u32() % 60000 );

    tcp_socket sock;
    tcp_socket_init( &sock, adapter );

    tcp_config cfg = tcp_config_default();
    cfg.isn = random_u32();
    if ( !tcp_socket_connect( &sock, &cfg ) ) {
        tcp_socket_free( &sock );
        return EXIT_FAILURE;
    }

    char request[1024];
    const int n
      = snprintf( request, sizeof request, "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host );
    tcp_socket_write( &sock, request, (size_t)n );
    tcp_socket_shutdown_write( &sock );

    char buf[4096];
    size_t got;
    while ( ( got = tcp_socket_read( &sock, buf, sizeof buf ) ) > 0 ) {
        fwrite( buf, 1, got, stdout );
    }
    fflush( stdout );

    tcp_socket_wait_until_closed( &sock );
    tcp_socket_free( &sock );
    return EXIT_SUCCESS;
}
