// SPDX-License-Identifier: GPL-2.0-only
/*
 * tcp_ipv4: a netcat-like tool using our TCP/IP/Ethernet/ARP over a TAP device.
 * Copies stdin to the connection and the connection to stdout.
 */

#include "address.h"
#include "tap_host.h"
#include "tcp_socket.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage( const char* argv0 )
{
    fprintf( stderr,
             "Usage: %s [options] <host> <port>\n\n"
             "   -l              Server (listen) mode; <host> <port> is the address to bind\n"
             "   -a <addr>       Our IP address on the TAP segment        default " TAP_DFLT_ADDRESS "\n"
             "   -g <addr>       Default gateway                          default " TAP_DFLT_GATEWAY "\n"
             "   -s <port>       Source port (client mode)               default random\n"
             "   -w <bytes>      Receive window / capacity               default %d\n"
             "   -t <ms>         Initial retransmission timeout          default %d\n"
             "   -d <tapdev>     TAP device                              default " TAP_DFLT_DEVICE "\n"
             "   -Lu <rate>      Drop outgoing segments with this probability (0..1)\n"
             "   -Ld <rate>      Drop incoming segments with this probability (0..1)\n",
             argv0,
             TCP_DEFAULT_CAPACITY,
             TCP_TIMEOUT_DFLT );
    exit( EXIT_FAILURE );
}

int main( int argc, char* argv[] )
{
    bool listen = false;
    const char* src_addr = TAP_DFLT_ADDRESS;
    const char* gateway_addr = TAP_DFLT_GATEWAY;
    const char* src_port = NULL;
    const char* tapdev = TAP_DFLT_DEVICE;
    double loss_up = 0, loss_down = 0;
    tcp_config cfg = tcp_config_default();
    cfg.isn = random_u32();

    int i = 1;
    for ( ; i < argc - 2; ++i ) {
        const char* opt = argv[i];
        if ( !strcmp( opt, "-l" ) ) {
            listen = true;
        } else if ( !strcmp( opt, "-a" ) ) {
            src_addr = argv[++i];
        } else if ( !strcmp( opt, "-g" ) ) {
            gateway_addr = argv[++i];
        } else if ( !strcmp( opt, "-s" ) ) {
            src_port = argv[++i];
        } else if ( !strcmp( opt, "-w" ) ) {
            cfg.recv_capacity = strtoull( argv[++i], NULL, 0 );
        } else if ( !strcmp( opt, "-t" ) ) {
            cfg.rt_timeout = (uint16_t)strtoul( argv[++i], NULL, 0 );
        } else if ( !strcmp( opt, "-d" ) ) {
            tapdev = argv[++i];
        } else if ( !strcmp( opt, "-Lu" ) ) {
            loss_up = strtod( argv[++i], NULL );
        } else if ( !strcmp( opt, "-Ld" ) ) {
            loss_down = strtod( argv[++i], NULL );
        } else {
            usage( argv[0] );
        }
    }
    if ( argc - i != 2 ) {
        usage( argv[0] );
    }
    const char* host = argv[i];
    const char* port = argv[i + 1];

    uint32_t local, gateway;
    if ( !resolve_address( src_addr, NULL, &local, NULL )
         || !resolve_address( gateway_addr, NULL, &gateway, NULL ) ) {
        return EXIT_FAILURE;
    }
    tcp_adapter* adapter = tap_adapter_new( tapdev, local, TAP_DFLT_PREFIX_LEN, gateway );
    tcp_ip_config* c = &adapter->cfg;
    if ( listen ) {
        (void)host; /* we listen on our own TAP address */
        if ( !resolve_address( "0", port, NULL, &c->src_port ) || c->src_port == 0 ) {
            usage( argv[0] );
        }
    } else {
        if ( !resolve_address( host, port, &c->dst_ip, &c->dst_port ) ) {
            return EXIT_FAILURE;
        }
        if ( src_port ) {
            c->src_port = (uint16_t)strtoul( src_port, NULL, 0 );
        } else {
            c->src_port = (uint16_t)( 1024 + random_u32() % 60000 );
        }
    }

    tcp_socket sock;
    tcp_socket_init( &sock, adapter );
    sock.loss_up = loss_up;
    sock.loss_down = loss_down;

    const bool ok = listen ? tcp_socket_listen_and_accept( &sock, &cfg ) : tcp_socket_connect( &sock, &cfg );
    if ( ok ) {
        tcp_socket_copy_stdio( &sock );
        tcp_socket_wait_until_closed( &sock );
    }
    tcp_socket_free( &sock );
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
