// SPDX-License-Identifier: GPL-2.0-only
/*
 * dnsget: look up a hostname's IPv4 addresses with OUR OWN UDP, IP, Ethernet and ARP, over tap144.
 *
 *   dnsget [-s server] HOSTNAME        default server 8.8.8.8
 *
 * One request datagram out, one reply back. UDP gives no guarantee either arrives,
 * so (like a real resolver) we time out and retry ourselves.
 */

#include "address.h"
#include "dns.h"
#include "udp_socket.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 4 attempts 2 s apart: the last one is sent after the NetworkInterface's 5 s ARP
 * request timeout, so even a lost first ARP request is retried. */
#define ATTEMPTS 4
#define TIMEOUT_MS 2000

int main( int argc, char* argv[] )
{
    const char* server_str = "8.8.8.8";
    int i = 1;
    if ( argc == 4 && !strcmp( argv[1], "-s" ) ) {
        server_str = argv[2];
        i = 3;
    }
    if ( argc - i != 1 ) {
        fprintf( stderr, "Usage: %s [-s server] HOSTNAME\n\tExample: %s cs144.keithw.org\n", argv[0], argv[0] );
        return EXIT_FAILURE;
    }
    const char* name = argv[i];

    uint32_t server, local, gateway;
    if ( !resolve_address( server_str, NULL, &server, NULL )
         || !resolve_address( TAP_DFLT_ADDRESS, NULL, &local, NULL )
         || !resolve_address( TAP_DFLT_GATEWAY, NULL, &gateway, NULL ) ) {
        return EXIT_FAILURE;
    }

    udp_socket sock;
    udp_socket_open( &sock, TAP_DFLT_DEVICE, local, TAP_DFLT_PREFIX_LEN, gateway, 0 );

    const uint16_t id = (uint16_t)random_u32();
    bytes query;
    bytes_init( &query );
    if ( !dns_build_query( id, name, &query ) ) {
        fprintf( stderr, "invalid hostname: %s\n", name );
        return EXIT_FAILURE;
    }

    int status = EXIT_FAILURE;
    for ( int attempt = 1; attempt <= ATTEMPTS && status == EXIT_FAILURE; ++attempt ) {
        fprintf( stderr,
                 "DEBUG: sending %zu-byte query for %s to %s:%u from port %u (attempt %d)\n",
                 query.len,
                 name,
                 server_str,
                 DNS_PORT,
                 sock.local_port,
                 attempt );
        udp_socket_sendto( &sock, server, DNS_PORT, query.data, query.len );

        uint8_t reply[1500];
        uint32_t from_ip;
        uint16_t from_port;
        const uint64_t deadline = timestamp_ms() + TIMEOUT_MS;
        while ( timestamp_ms() < deadline ) {
            const ssize_t n = udp_socket_recvfrom(
              &sock, reply, sizeof reply, &from_ip, &from_port, NULL, (int)( deadline - timestamp_ms() ) );
            if ( n < 0 ) {
                break; /* timed out */
            }
            dns_answer ans;
            /* ignore stray datagrams: must come from the server and match our id */
            if ( from_ip != server || from_port != DNS_PORT || !dns_parse_response( reply, (size_t)n, &ans )
                 || ans.id != id ) {
                fprintf( stderr, "DEBUG: ignoring unrelated datagram\n" );
                continue;
            }
            fprintf( stderr, "DEBUG: got %zd-byte reply, rcode=%u\n", n, ans.rcode );
            if ( ans.rcode != 0 ) {
                fprintf( stderr,
                         "%s: lookup failed (rcode %u%s)\n",
                         name,
                         ans.rcode,
                         ans.rcode == 3 ? ", no such name" : "" );
                status = 2; /* a definite answer: don't retry */
                break;
            }
            for ( size_t k = 0; k < ans.n_addrs; ++k ) {
                printf( "%s\t%s\tttl=%u\n", name, ip_to_string( ans.addrs[k] ), ans.ttls[k] );
            }
            if ( ans.n_addrs == 0 ) {
                fprintf( stderr, "%s: no A records\n", name );
            }
            status = ans.n_addrs ? EXIT_SUCCESS : 2;
            break;
        }
        if ( status == EXIT_FAILURE ) {
            fprintf( stderr, "DEBUG: no reply within %d ms\n", TIMEOUT_MS );
        }
    }

    bytes_free( &query );
    udp_socket_close( &sock );
    return status == 2 ? EXIT_FAILURE : status;
}
