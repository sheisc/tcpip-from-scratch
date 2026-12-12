// SPDX-License-Identifier: GPL-2.0-only
/*
 * ping: send ICMP echo requests with OUR OWN IP, Ethernet and ARP, through tap144,
 * and report the replies like the system `ping`.
 *
 *   ping [-c count] [-i interval_s] [-W timeout_s] [-s size] HOST
 *
 *   our stack 169.254.244.9 -> tap144 -> kernel NAT -> eth0 -> HOST
 *
 * Each request carries its send time in the first 8 bytes of its data, so the reply
 * (which echoes the data) tells us the round-trip time. Ctrl-C stops and prints the summary.
 */

#include "address.h"
#include "icmp.h"
#include "tap_host.h"
#include "util.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static volatile sig_atomic_t interrupted = 0;

static void on_sigint( int sig )
{
    (void)sig;
    interrupted = 1;
}

static uint64_t now_us( void )
{
    struct timespec ts;
    clock_gettime( CLOCK_MONOTONIC, &ts );
    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

static void usage( const char* argv0 )
{
    fprintf( stderr,
             "Usage: %s [-c count] [-i interval] [-W timeout] [-s size] HOST\n"
             "   -c count     stop after sending count requests     (default: until Ctrl-C)\n"
             "   -i interval  seconds between requests               (default 1)\n"
             "   -W timeout   seconds to wait for the last reply      (default 2)\n"
             "   -s size      bytes of data per request, 8..1400      (default 56)\n",
             argv0 );
    exit( 2 );
}

int main( int argc, char* argv[] )
{
    long count = -1;
    double interval = 1.0, timeout = 2.0;
    size_t size = 56;

    int i = 1;
    for ( ; i < argc - 1; i += 2 ) {
        if ( !strcmp( argv[i], "-c" ) ) {
            count = strtol( argv[i + 1], NULL, 10 );
        } else if ( !strcmp( argv[i], "-i" ) ) {
            interval = strtod( argv[i + 1], NULL );
        } else if ( !strcmp( argv[i], "-W" ) ) {
            timeout = strtod( argv[i + 1], NULL );
        } else if ( !strcmp( argv[i], "-s" ) ) {
            size = strtoul( argv[i + 1], NULL, 10 );
        } else {
            usage( argv[0] );
        }
    }
    if ( i != argc - 1 || count == 0 || interval < 0.01 || timeout < 0 || size < 8 || size > 1400 ) {
        usage( argv[0] );
    }
    const char* host = argv[i];

    uint32_t dst, local, gateway;
    if ( !resolve_address( host, NULL, &dst, NULL ) || !resolve_address( TAP_DFLT_ADDRESS, NULL, &local, NULL )
         || !resolve_address( TAP_DFLT_GATEWAY, NULL, &gateway, NULL ) ) {
        return 2;
    }
    char dst_str[16];
    snprintf( dst_str, sizeof dst_str, "%s", ip_to_string( dst ) );

    tap_host h;
    tap_host_open( &h, TAP_DFLT_DEVICE, local, TAP_DFLT_PREFIX_LEN, gateway );
    signal( SIGINT, on_sigint );
    const uint32_t src = tap_host_source_for( &h, dst ); /* 127.0.0.1 for localhost, like Linux */

    const uint16_t id = (uint16_t)random_u32();
    printf( "PING %s (%s) from %s: %zu(%zu) bytes of data.\n",
            host,
            dst_str,
            ip_to_string( src ),
            size,
            size + ICMP_HEADER_LENGTH + IPV4_HEADER_LENGTH );
    fflush( stdout );

    uint8_t data[1400];
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    long sent = 0, received = 0;
    double rtt_min = 0, rtt_max = 0, rtt_sum = 0;
    const uint64_t start = now_us();
    uint64_t next_send = start;
    uint64_t stop_at = UINT64_MAX; /* set once the last request has gone out */

    while ( !interrupted && now_us() < stop_at ) {
        /* time to send the next request? */
        uint64_t now = now_us();
        if ( ( count < 0 || sent < count ) && now >= next_send ) {
            ++sent;
            memcpy( data, &now, sizeof now ); /* send time, echoed back in the reply */
            for ( size_t k = sizeof now; k < size; ++k ) {
                data[k] = (uint8_t)k;
            }
            icmp_make_echo_request( src, dst, id, (uint16_t)sent, data, size, &d );
            tap_host_send( &h, &d ); /* ARP for the gateway first, if needed; or looped back */
            next_send = now + (uint64_t)( interval * 1e6 );
            if ( count > 0 && sent == count ) {
                stop_at = now + (uint64_t)( timeout * 1e6 );
            }
        }

        /* wait for a frame, or until the next request is due */
        now = now_us();
        uint64_t wake = MIN( stop_at, ( count < 0 || sent < count ) ? next_send : stop_at );
        int wait_ms = wake > now ? (int)MIN( ( wake - now + 999 ) / 1000, 100 ) : 0;
        struct pollfd pfd = { .fd = h.fd, .events = POLLIN };
        const bool looped = tap_host_pending( &h ); /* a datagram to ourselves is waiting */
        const int ready = poll( &pfd, 1, looped ? 0 : wait_ms );
        if ( ready < 0 && errno != EINTR ) {
            die( "poll" );
        }
        tap_host_tick( &h );
        if ( ready <= 0 && !looped ) {
            continue;
        }

        /* one frame: ARP (and pings TO us) are handled inside; ICMP for us comes out */
        uint16_t rid, rseq;
        const uint8_t* rdata;
        size_t rlen;
        if ( !tap_host_receive( &h, &d ) || !icmp_parse_echo_reply( &d, &rid, &rseq, &rdata, &rlen ) || rid != id
             || d.header.src != dst || rlen < sizeof( uint64_t ) ) {
            continue;
        }
        uint64_t sent_at;
        memcpy( &sent_at, rdata, sizeof sent_at );
        const double rtt = (double)( now_us() - sent_at ) / 1000.0;
        ++received;
        rtt_sum += rtt;
        rtt_min = received == 1 ? rtt : MIN( rtt_min, rtt );
        rtt_max = MAX( rtt_max, rtt );
        printf( "%zu bytes from %s: icmp_seq=%u ttl=%u time=%.2f ms\n",
                rlen + ICMP_HEADER_LENGTH,
                dst_str,
                rseq,
                d.header.ttl,
                rtt );
        fflush( stdout );
        if ( count > 0 && received == count ) {
            break; /* every reply is in: no need to wait for the timeout */
        }
    }

    printf( "\n--- %s ping statistics ---\n", host );
    printf( "%ld packets transmitted, %ld received, %.0f%% packet loss, time %.0fms\n",
            sent,
            received,
            sent ? 100.0 * (double)( sent - received ) / (double)sent : 0.0,
            (double)( now_us() - start ) / 1000.0 );
    if ( received ) {
        printf( "rtt min/avg/max = %.2f/%.2f/%.2f ms\n", rtt_min, rtt_sum / (double)received, rtt_max );
    }

    ipv4_datagram_free( &d );
    tap_host_close( &h );
    return received ? 0 : 1;
}
