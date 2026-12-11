// SPDX-License-Identifier: GPL-2.0-only
/*
 * ip_raw: build an IPv4 + UDP datagram with this project's own code, and hand it to the
 * kernel through a raw socket, which sends it exactly as built.
 *
 *   sudo ip_raw [-s SRC_IP] [-p SRC_PORT] [-x] DST_IP DST_PORT MESSAGE
 *
 * Three ways to put a packet on the network:
 *
 *                        builds the IP header     handles Ethernet and ARP
 *   our stack (TAP)      our code                 our code
 *   ip_raw (raw socket)  our code                 the kernel
 *   normal sockets       the kernel               the kernel
 *
 * socket(AF_INET, SOCK_RAW, IPPROTO_RAW) means "the data I send already starts with an IP
 * header" (IP_HDRINCL). The kernel routes it, does ARP and Ethernet, and changes almost
 * nothing (see raw(7)): it always fills in the IP checksum and total length (both already
 * right here), and fills in the source address and IP ID only if they are 0 (we set both).
 *
 * Needs CAP_NET_RAW (sudo). A raw socket can claim any source address; by default ip_raw
 * uses the address the kernel itself would use for that destination.
 */

#include "address.h"
#include "ipv4.h"
#include "udp.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void usage( const char* argv0 )
{
    fprintf( stderr,
             "Usage: sudo %s [-s SRC_IP] [-p SRC_PORT] [-x] DST_IP DST_PORT MESSAGE\n\n"
             "   -s SRC_IP    source address (default: the one the kernel would use for DST_IP)\n"
             "   -p SRC_PORT  source UDP port (default: random)\n"
             "   -x           print the datagram in hex, as tcpdump -x shows it\n",
             argv0 );
    exit( 2 );
}

/* The local address the kernel would pick to reach dst: "connect" a UDP socket (which sends
 * nothing) and ask which address it was bound to. */
static uint32_t source_for( uint32_t dst )
{
    const int fd = socket( AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0 );
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons( 9 ), .sin_addr.s_addr = htonl( dst ) };
    socklen_t len = sizeof a;
    if ( fd < 0 || connect( fd, (struct sockaddr*)&a, sizeof a ) < 0
         || getsockname( fd, (struct sockaddr*)&a, &len ) < 0 ) {
        die( "no route to %s", ip_to_string( dst ) );
    }
    close( fd );
    return ntohl( a.sin_addr.s_addr );
}

/* tcpdump -x layout: "\t0x0000:  4500 0021 ..." */
static void hex( const uint8_t* p, size_t n )
{
    for ( size_t i = 0; i < n; i += 16 ) {
        printf( "\t0x%04zx: ", i );
        for ( size_t j = i; j < i + 16 && j < n; j += 2 ) {
            if ( j + 1 < n ) {
                printf( " %02x%02x", p[j], p[j + 1] );
            } else {
                printf( " %02x", p[j] );
            }
        }
        printf( "\n" );
    }
}

int main( int argc, char* argv[] )
{
    const char* src_str = NULL;
    uint16_t sport = (uint16_t)( 32768 + random_u32() % 28232 );
    bool show_hex = false;
    int i = 1;
    for ( ; i < argc && argv[i][0] == '-'; ++i ) {
        if ( !strcmp( argv[i], "-s" ) && i + 1 < argc ) {
            src_str = argv[++i];
        } else if ( !strcmp( argv[i], "-p" ) && i + 1 < argc ) {
            sport = (uint16_t)strtoul( argv[++i], NULL, 10 );
        } else if ( !strcmp( argv[i], "-x" ) ) {
            show_hex = true;
        } else {
            usage( argv[0] );
        }
    }
    if ( argc - i != 3 ) {
        usage( argv[0] );
    }
    uint32_t dst, src;
    uint16_t dport;
    if ( !resolve_address( argv[i], argv[i + 1], &dst, &dport ) ) {
        return 1;
    }
    if ( src_str ) {
        if ( !resolve_address( src_str, NULL, &src, NULL ) ) {
            return 1;
        }
    } else {
        src = source_for( dst );
    }
    const char* msg = argv[i + 2];

    /* our code builds every byte: UDP header and checksum, IPv4 header and checksum */
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    udp_wrap_in_ip( src, sport, dst, dport, msg, strlen( msg ), &d );
    d.header.ttl = 64;
    d.header.id = (uint16_t)( 1 + random_u32() % 65535 ); /* nonzero, so the kernel keeps it */
    ipv4_compute_checksum( &d.header );
    bytes wire;
    bytes_init( &wire );
    ipv4_datagram_serialize( &d, &wire );

    const int fd = socket( AF_INET, SOCK_RAW | SOCK_CLOEXEC, IPPROTO_RAW );
    if ( fd < 0 ) {
        die( "socket(SOCK_RAW)%s", errno == EPERM ? " -- run with sudo" : "" );
    }
    const struct sockaddr_in to = { .sin_family = AF_INET, .sin_addr.s_addr = htonl( dst ) };
    if ( sendto( fd, wire.data, wire.len, 0, (const struct sockaddr*)&to, sizeof to ) != (ssize_t)wire.len ) {
        die( "sendto" );
    }
    char src_s[16];
    snprintf( src_s, sizeof src_s, "%s", ip_to_string( src ) );
    printf( "sent %zu-byte IPv4 datagram: %s.%u > %s.%u: UDP, length %zu (id %u, ttl %u)\n",
            wire.len,
            src_s,
            sport,
            ip_to_string( dst ),
            dport,
            strlen( msg ),
            d.header.id,
            d.header.ttl );
    if ( show_hex ) {
        hex( wire.data, wire.len );
    }

    close( fd );
    bytes_free( &wire );
    ipv4_datagram_free( &d );
    return 0;
}
