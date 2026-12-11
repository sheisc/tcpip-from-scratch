// SPDX-License-Identifier: GPL-2.0-only
/*
 * udpcast: send or receive UDP broadcast and multicast with our own stack, over tap144.
 *
 *   udpcast send [-p port] [-n count] [-i interval] ADDRESS MESSAGE
 *   udpcast recv [-p port] [-g group ...] [-n count] [-t timeout]
 *
 * ADDRESS can be:
 *   255.255.255.255   limited broadcast: everyone on this link
 *   169.254.244.255   subnet ("directed") broadcast: everyone on 169.254.244.0/24
 *   239.1.2.3         a multicast group (224.0.0.0/4): everyone who joined it
 *   any other IP      ordinary unicast, for comparison
 *
 * `recv` joins each -g group (which sends an IGMPv2 report) and prints every datagram
 * with the address it was sent to, so you can see which kind of delivery reached us.
 */

#include "address.h"
#include "igmp.h"
#include "udp_socket.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DEFAULT_PORT 5144

static void usage( const char* argv0 )
{
    fprintf( stderr,
             "Usage: %s send [-p port] [-n count] [-i interval] ADDRESS MESSAGE\n"
             "       %s recv [-p port] [-g group ...] [-n count] [-t timeout]\n\n"
             "   -p port      UDP port                                   (default %d)\n"
             "   -n count     send: datagrams to send; recv: to wait for  (default 1)\n"
             "   -i interval  send: seconds between datagrams             (default 1)\n"
             "   -g group     recv: join this multicast group (repeatable)\n"
             "   -t timeout   recv: give up after this many seconds       (default 10)\n\n"
             "ADDRESS: 255.255.255.255 (limited broadcast), 169.254.244.255 (subnet broadcast),\n"
             "         224.0.0.0-239.255.255.255 (multicast group), or any unicast IP\n",
             argv0,
             argv0,
             DEFAULT_PORT );
    exit( 2 );
}

static const char* kind_name( tap_dst_kind k )
{
    return k == TAP_DST_BROADCAST ? "broadcast" : k == TAP_DST_MULTICAST ? "multicast" : "unicast";
}

static uint32_t ip_or_usage( const char* s, const char* argv0 )
{
    uint32_t ip;
    if ( !resolve_address( s, NULL, &ip, NULL ) ) {
        usage( argv0 );
    }
    return ip;
}

int main( int argc, char* argv[] )
{
    if ( argc < 2 || ( strcmp( argv[1], "send" ) && strcmp( argv[1], "recv" ) ) ) {
        usage( argv[0] );
    }
    const bool sending = !strcmp( argv[1], "send" );
    uint16_t port = DEFAULT_PORT;
    long count = 1;
    double interval = 1.0, timeout = 10.0;
    uint32_t groups[TAP_MAX_GROUPS];
    size_t n_groups = 0;

    int i = 2;
    for ( ; i < argc && argv[i][0] == '-' && i + 1 < argc; i += 2 ) {
        const char* opt = argv[i];
        const char* val = argv[i + 1];
        if ( !strcmp( opt, "-p" ) ) {
            port = (uint16_t)strtoul( val, NULL, 10 );
        } else if ( !strcmp( opt, "-n" ) ) {
            count = strtol( val, NULL, 10 );
        } else if ( !strcmp( opt, "-i" ) ) {
            interval = strtod( val, NULL );
        } else if ( !strcmp( opt, "-t" ) ) {
            timeout = strtod( val, NULL );
        } else if ( !strcmp( opt, "-g" ) && !sending && n_groups < TAP_MAX_GROUPS ) {
            groups[n_groups] = ip_or_usage( val, argv[0] );
            if ( !ip_is_multicast( groups[n_groups] ) ) {
                fprintf( stderr, "%s is not a multicast address (224.0.0.0/4)\n", val );
                return 2;
            }
            ++n_groups;
        } else {
            usage( argv[0] );
        }
    }
    if ( count < 1 || ( sending && argc - i != 2 ) || ( !sending && argc - i != 0 ) ) {
        usage( argv[0] );
    }

    uint32_t local, gateway;
    if ( !resolve_address( TAP_DFLT_ADDRESS, NULL, &local, NULL )
         || !resolve_address( TAP_DFLT_GATEWAY, NULL, &gateway, NULL ) ) {
        return 2;
    }
    udp_socket sock;
    udp_socket_open( &sock, TAP_DFLT_DEVICE, local, TAP_DFLT_PREFIX_LEN, gateway, port );

    int status = 0;
    if ( sending ) {
        const uint32_t dst = ip_or_usage( argv[i], argv[0] );
        const char* msg = argv[i + 1];
        char dst_str[16];
        snprintf( dst_str, sizeof dst_str, "%s", ip_to_string( dst ) );
        for ( long k = 1; k <= count; ++k ) {
            udp_socket_sendto( &sock, dst, port, msg, strlen( msg ) );
            printf( "sent %zu bytes to %s:%u (%s)\n",
                    strlen( msg ),
                    dst_str,
                    port,
                    kind_name( tap_host_classify( &sock.host, dst ) ) );
            fflush( stdout );
            if ( k < count ) {
                usleep( (useconds_t)( interval * 1e6 ) );
            }
        }
        /* A unicast datagram may still be waiting for ARP: keep processing frames until it's out. */
        const uint64_t deadline = timestamp_ms() + 2000;
        while ( sock.host.nic.pending_len > 0 && timestamp_ms() < deadline ) {
            uint8_t ignored[1];
            udp_socket_recvfrom( &sock, ignored, sizeof ignored, NULL, NULL, NULL, 50 );
        }
    } else {
        for ( size_t g = 0; g < n_groups; ++g ) {
            udp_socket_join_group( &sock, groups[g] );
            fprintf( stderr, "joined %s (IGMPv2 report sent)\n", ip_to_string( groups[g] ) );
        }
        fprintf( stderr, "listening on %s:%u ...\n", TAP_DFLT_ADDRESS, port );
        long got = 0;
        const uint64_t deadline = timestamp_ms() + (uint64_t)( timeout * 1000 );
        while ( got < count && timestamp_ms() < deadline ) {
            char buf[1500];
            uint32_t from, to;
            uint16_t from_port;
            const ssize_t n = udp_socket_recvfrom(
              &sock, buf, sizeof buf - 1, &from, &from_port, &to, (int)( deadline - timestamp_ms() ) );
            if ( n < 0 ) {
                break;
            }
            buf[n] = '\0';
            char from_str[16];
            snprintf( from_str, sizeof from_str, "%s", ip_to_string( from ) );
            printf( "from %s:%u to %s (%s): %s\n",
                    from_str,
                    from_port,
                    ip_to_string( to ),
                    kind_name( tap_host_classify( &sock.host, to ) ),
                    buf );
            fflush( stdout );
            ++got;
        }
        if ( got < count ) {
            fprintf( stderr, "received %ld of %ld datagrams before the timeout\n", got, count );
            status = 1;
        }
        for ( size_t g = 0; g < n_groups; ++g ) {
            udp_socket_leave_group( &sock, groups[g] ); /* sends an IGMPv2 leave */
        }
    }
    udp_socket_close( &sock );
    return status;
}
