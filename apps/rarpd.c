// SPDX-License-Identifier: GPL-2.0-only
/*
 * rarpd: a RARP server (RFC 903). Answers "what is my IP?" for the MAC addresses it knows.
 *
 *   rarpd [-d dev] [-a server_ip] [-c count] MAC=IP [MAC=IP ...]
 *
 * Works directly on Ethernet frames from a TAP device (no IP layer needed). Requests for
 * MACs not in the table are ignored, as RFC 903 says, so several servers can share a
 * network. -c makes it exit after answering that many requests (for tests).
 */

#include "address.h"
#include "rarp.h"
#include "tap_host.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_ENTRIES 64

static void usage( const char* argv0 )
{
    fprintf( stderr,
             "Usage: %s [-d dev] [-a server_ip] [-c count] MAC=IP [MAC=IP ...]\n"
             "   -d dev        TAP device to serve on             (default tap-rarp-srv)\n"
             "   -a server_ip  our IP, sent in every reply        (default 10.144.0.1)\n"
             "   -c count      exit after answering count requests (default: run forever)\n"
             "   Example: %s 02:00:00:00:00:42=10.144.0.42\n",
             argv0,
             argv0 );
    exit( 2 );
}

int main( int argc, char* argv[] )
{
    const char* dev = "tap-rarp-srv";
    const char* server_ip_str = "10.144.0.1";
    long count = -1;
    rarp_entry table[MAX_ENTRIES];
    size_t n = 0;

    for ( int i = 1; i < argc; ++i ) {
        if ( !strcmp( argv[i], "-d" ) && i + 1 < argc ) {
            dev = argv[++i];
        } else if ( !strcmp( argv[i], "-a" ) && i + 1 < argc ) {
            server_ip_str = argv[++i];
        } else if ( !strcmp( argv[i], "-c" ) && i + 1 < argc ) {
            count = strtol( argv[++i], NULL, 10 );
        } else {
            char* eq = strchr( argv[i], '=' );
            if ( !eq || n == MAX_ENTRIES ) {
                usage( argv[0] );
            }
            *eq = '\0';
            if ( !ethernet_address_parse( argv[i], &table[n].mac )
                 || !resolve_address( eq + 1, NULL, &table[n].ip, NULL ) ) {
                fprintf( stderr, "bad entry: %s=%s\n", argv[i], eq + 1 );
                usage( argv[0] );
            }
            ++n;
        }
    }
    uint32_t server_ip;
    if ( n == 0 || !resolve_address( server_ip_str, NULL, &server_ip, NULL ) ) {
        usage( argv[0] );
    }

    const int fd = tap_open( dev );
    const ethernet_address mac = random_ethernet_address();
    fprintf( stderr,
             "rarpd: serving on %s as %s/%s with %zu entr%s\n",
             dev,
             ethernet_address_to_string( &mac ),
             server_ip_str,
             n,
             n == 1 ? "y" : "ies" );
    for ( size_t i = 0; i < n; ++i ) {
        fprintf(
          stderr, "rarpd:   %s -> %s\n", ethernet_address_to_string( &table[i].mac ), ip_to_string( table[i].ip ) );
    }

    uint8_t buf[2048];
    ethernet_frame in, out;
    ethernet_frame_init( &in );
    ethernet_frame_init( &out );
    bytes wire;
    bytes_init( &wire );
    long answered = 0;

    while ( count < 0 || answered < count ) {
        const ssize_t len = read( fd, buf, sizeof buf );
        if ( len < 0 ) {
            die( "read from %s", dev );
        }
        if ( !ethernet_frame_parse( &in, buf, (size_t)len ) || in.header.type != ETHERTYPE_RARP ) {
            continue; /* ARP, IPv4, IPv6 ...: not our business */
        }
        fprintf( stderr, "rarpd: in:  %s\n", ethernet_frame_summary( &in ) );
        if ( !rarp_answer( table, n, &mac, server_ip, &in, &out ) ) {
            fprintf( stderr, "rarpd: (unknown MAC or not a request: no answer)\n" );
            continue;
        }
        bytes_clear( &wire );
        ethernet_frame_serialize( &out, &wire );
        if ( write( fd, wire.data, wire.len ) != (ssize_t)wire.len ) {
            die( "write to %s", dev );
        }
        fprintf( stderr, "rarpd: out: %s\n", ethernet_frame_summary( &out ) );
        ++answered;
    }

    bytes_free( &wire );
    ethernet_frame_free( &in );
    ethernet_frame_free( &out );
    close( fd );
    return 0;
}
