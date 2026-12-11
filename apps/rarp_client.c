// SPDX-License-Identifier: GPL-2.0-only
/*
 * rarp_client: ask the network "what is my IP?" with RARP (RFC 903).
 *
 *   rarp_client [-d dev] [-m MAC] [-t tries]
 *
 * Broadcasts a RARP request for our MAC (random unless -m is given) and waits for a
 * RARP server's reply, retrying once a second. Prints the assigned IP and the server.
 * Like UDP, RARP has no reliability of its own: the client times out and retries.
 */

#include "rarp.h"
#include "tap_host.h"
#include "util.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main( int argc, char* argv[] )
{
    const char* dev = "tap-rarp-cli";
    ethernet_address mac = random_ethernet_address();
    long tries = 4;

    for ( int i = 1; i < argc; ++i ) {
        if ( !strcmp( argv[i], "-d" ) && i + 1 < argc ) {
            dev = argv[++i];
        } else if ( !strcmp( argv[i], "-m" ) && i + 1 < argc ) {
            if ( !ethernet_address_parse( argv[++i], &mac ) ) {
                fprintf( stderr, "bad MAC address: %s\n", argv[i] );
                return 2;
            }
        } else if ( !strcmp( argv[i], "-t" ) && i + 1 < argc ) {
            tries = strtol( argv[++i], NULL, 10 );
        } else {
            fprintf( stderr,
                     "Usage: %s [-d dev] [-m MAC] [-t tries]\n"
                     "   -d dev    TAP device                   (default tap-rarp-cli)\n"
                     "   -m MAC    our Ethernet address         (default: random)\n"
                     "   -t tries  requests to send, 1 s apart  (default 4)\n",
                     argv[0] );
            return 2;
        }
    }

    const int fd = tap_open( dev );
    char mac_str[18];
    snprintf( mac_str, sizeof mac_str, "%s", ethernet_address_to_string( &mac ) );

    ethernet_frame req, in;
    ethernet_frame_init( &req );
    ethernet_frame_init( &in );
    rarp_make_request( &mac, &req );
    bytes wire;
    bytes_init( &wire );
    ethernet_frame_serialize( &req, &wire );
    uint8_t buf[2048];
    int status = 1;

    for ( long attempt = 1; attempt <= tries && status != 0; ++attempt ) {
        fprintf( stderr, "rarp_client: out: %s (attempt %ld)\n", ethernet_frame_summary( &req ), attempt );
        if ( write( fd, wire.data, wire.len ) != (ssize_t)wire.len ) {
            die( "write to %s", dev );
        }
        const uint64_t deadline = timestamp_ms() + 1000;
        while ( timestamp_ms() < deadline ) {
            struct pollfd pfd = { .fd = fd, .events = POLLIN };
            const int ready = poll( &pfd, 1, (int)( deadline - timestamp_ms() ) );
            if ( ready < 0 && errno != EINTR ) {
                die( "poll" );
            }
            if ( ready <= 0 ) {
                continue;
            }
            const ssize_t len = read( fd, buf, sizeof buf );
            if ( len < 0 ) {
                die( "read from %s", dev );
            }
            uint32_t ip, server;
            if ( !ethernet_frame_parse( &in, buf, (size_t)len ) || !rarp_parse_reply( &in, &mac, &ip, &server ) ) {
                continue; /* other traffic, or a reply meant for another client */
            }
            fprintf( stderr, "rarp_client: in:  %s\n", ethernet_frame_summary( &in ) );
            char server_str[16];
            snprintf( server_str, sizeof server_str, "%s", ip_to_string( server ) );
            printf( "%s is %s (answered by %s, %s)\n",
                    mac_str,
                    ip_to_string( ip ),
                    server_str,
                    ethernet_address_to_string( &in.header.src ) );
            status = 0;
            break;
        }
    }
    if ( status ) {
        fprintf( stderr, "rarp_client: no RARP server answered for %s\n", mac_str );
    }

    bytes_free( &wire );
    ethernet_frame_free( &req );
    ethernet_frame_free( &in );
    close( fd );
    return status;
}
