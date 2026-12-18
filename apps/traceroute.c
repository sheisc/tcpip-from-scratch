// SPDX-License-Identifier: GPL-2.0-only
/*
 * traceroute: find the routers on the path to HOST, with OUR OWN IP, ICMP, Ethernet and ARP,
 * through tap144, and report them like the system `traceroute`.
 *
 *   traceroute [-I | -U] [-f first_ttl] [-m max_ttl] [-q nqueries] [-w wait_s] [-p port] HOST
 *
 * How it works: we send probes with TTL = 1, 2, 3, ... Each router decrements the TTL, and
 * the one that brings it to 0 drops the probe and sends us an ICMP Time Exceeded, quoting
 * our probe's IP header and first 8 bytes. That tells us the router's address and which
 * probe it was. When a probe reaches HOST itself, HOST answers:
 *
 *   -I (default): ICMP echo request  -> echo reply                    (like `traceroute -I`)
 *   -U:           UDP to port 33434+ -> ICMP port unreachable          (classic traceroute)
 *
 * Note: the first hop is tap144 (the kernel), which NATs us out of the host.
 */

#include "address.h"
#include "icmp.h"
#include "tap_host.h"
#include "udp.h"
#include "util.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_QUERIES 10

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
             "Usage: %s [-I | -U] [-f first_ttl] [-m max_ttl] [-q nqueries] [-w wait] [-p port] HOST\n"
             "   -I           probe with ICMP echo requests          (default)\n"
             "   -U           probe with UDP datagrams to high ports\n"
             "   -f first_ttl TTL of the first hop                    (default 1)\n"
             "   -m max_ttl   maximum number of hops                  (default 30)\n"
             "   -q nqueries  probes per hop, 1..%d                   (default 3)\n"
             "   -w wait      seconds to wait for each probe's answer (default 3)\n"
             "   -p port      UDP base destination port               (default 33434)\n",
             argv0,
             MAX_QUERIES );
    exit( 2 );
}

typedef enum
{
    ANSWER_NONE,
    ANSWER_TIME_EXCEEDED, /* a router on the way */
    ANSWER_REACHED,       /* the destination answered (echo reply or port unreachable) */
    ANSWER_UNREACHABLE,   /* some other Destination Unreachable: stop, like traceroute's !H, !N... */
} answer_kind;

typedef struct
{
    answer_kind kind;
    uint32_t from;
    double rtt_ms;
    uint8_t code;
} answer;

/* Does datagram `d` answer the probe identified by (id, seq) / (sport, dport)? */
static answer match( const ipv4_datagram* d, bool udp, uint32_t src, uint32_t dst, uint16_t id, uint16_t seq,
                     uint16_t sport, uint16_t dport )
{
    answer a = { .kind = ANSWER_NONE };
    uint16_t rid, rseq;
    if ( !udp && icmp_parse_echo_reply( d, &rid, &rseq, NULL, NULL ) ) {
        if ( rid == id && rseq == seq && d->header.src == dst ) {
            a.kind = ANSWER_REACHED;
            a.from = d->header.src;
        }
        return a;
    }

    icmp_error e;
    if ( !icmp_parse_error( d, &e ) || e.orig.src != src || e.orig.dst != dst ) {
        return a;
    }
    const uint8_t* q = e.orig_data; /* the first 8 bytes of our probe's payload */
    if ( udp ) {
        if ( e.orig.proto != IPV4_PROTO_UDP || ( q[0] << 8 | q[1] ) != sport || ( q[2] << 8 | q[3] ) != dport ) {
            return a;
        }
    } else {
        if ( e.orig.proto != IPV4_PROTO_ICMP || q[0] != ICMP_ECHO_REQUEST || ( q[4] << 8 | q[5] ) != id
             || ( q[6] << 8 | q[7] ) != seq ) {
            return a;
        }
    }

    a.from = d->header.src;
    a.code = e.code;
    if ( e.type == ICMP_TIME_EXCEEDED ) {
        a.kind = ANSWER_TIME_EXCEEDED;
    } else if ( e.code == ICMP_UNREACH_PORT && udp ) {
        a.kind = ANSWER_REACHED;
    } else {
        a.kind = ANSWER_UNREACHABLE;
    }
    return a;
}

/* The traceroute annotation for a Destination Unreachable code. */
static const char* unreach_tag( uint8_t code )
{
    switch ( code ) {
        case 0: return " !N";
        case 1: return " !H";
        case 2: return " !P";
        case 3: return "";
        case 4: return " !F";
        case 5: return " !S";
        case 9:
        case 10:
        case 13: return " !X";
        default: return " !<?>";
    }
}

int main( int argc, char* argv[] )
{
    bool udp = false;
    long first_ttl = 1, max_ttl = 30, nqueries = 3, port = 33434;
    double wait_s = 3.0;

    int i = 1;
    while ( i < argc - 1 ) {
        if ( !strcmp( argv[i], "-I" ) ) {
            udp = false;
            ++i;
            continue;
        }
        if ( !strcmp( argv[i], "-U" ) ) {
            udp = true;
            ++i;
            continue;
        }
        if ( i + 1 >= argc - 1 ) {
            usage( argv[0] );
        }
        if ( !strcmp( argv[i], "-f" ) ) {
            first_ttl = strtol( argv[i + 1], NULL, 10 );
        } else if ( !strcmp( argv[i], "-m" ) ) {
            max_ttl = strtol( argv[i + 1], NULL, 10 );
        } else if ( !strcmp( argv[i], "-q" ) ) {
            nqueries = strtol( argv[i + 1], NULL, 10 );
        } else if ( !strcmp( argv[i], "-w" ) ) {
            wait_s = strtod( argv[i + 1], NULL );
        } else if ( !strcmp( argv[i], "-p" ) ) {
            port = strtol( argv[i + 1], NULL, 10 );
        } else {
            usage( argv[0] );
        }
        i += 2;
    }
    if ( i != argc - 1 || max_ttl < 1 || max_ttl > 255 || first_ttl < 1 || first_ttl > max_ttl || nqueries < 1
         || nqueries > MAX_QUERIES || wait_s <= 0 || port < 1 || port > 65535 - 255 * MAX_QUERIES ) {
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
    const uint32_t src = tap_host_source_for( &h, dst );

    const size_t probe_data = 32; /* 20 IP + 8 ICMP/UDP + 32 = 60 bytes, like traceroute */
    printf( "traceroute to %s (%s), %ld hops max, %zu byte packets\n",
            host,
            dst_str,
            max_ttl,
            IPV4_HEADER_LENGTH + 8 + probe_data );
    fflush( stdout );

    const uint16_t id = (uint16_t)random_u32();
    const uint16_t sport = (uint16_t)( 32768 + ( random_u32() % 28000 ) );
    uint16_t seq = 0;
    uint8_t data[64];
    memset( data, 0x40, sizeof data );
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    bool reached = false;

    for ( long ttl = first_ttl; ttl <= max_ttl && !reached && !interrupted; ++ttl ) {
        printf( "%2ld ", ttl );
        fflush( stdout );
        uint32_t last_from = 0;
        bool stop = false;

        for ( long q = 0; q < nqueries && !interrupted; ++q ) {
            ++seq;
            const uint16_t dport = (uint16_t)( port + seq - 1 );
            if ( udp ) {
                udp_wrap_in_ip( src, sport, dst, dport, data, probe_data, &d );
            } else {
                icmp_make_echo_request( src, dst, id, seq, data, probe_data, &d );
            }
            d.header.ttl = (uint8_t)ttl; /* the whole point: expire after `ttl` hops */
            ipv4_compute_checksum( &d.header );
            const uint64_t sent_at = now_us();
            tap_host_send( &h, &d );

            /* wait for this probe's answer, or the timeout */
            const uint64_t deadline = sent_at + (uint64_t)( wait_s * 1e6 );
            answer a = { .kind = ANSWER_NONE };
            while ( a.kind == ANSWER_NONE && !interrupted ) {
                const uint64_t now = now_us();
                if ( now >= deadline ) {
                    break;
                }
                const int wait_ms = (int)MIN( ( deadline - now + 999 ) / 1000, 100 );
                struct pollfd pfd = { .fd = h.fd, .events = POLLIN };
                const bool looped = tap_host_pending( &h );
                const int ready = poll( &pfd, 1, looped ? 0 : wait_ms );
                if ( ready < 0 && errno != EINTR ) {
                    die( "poll" );
                }
                tap_host_tick( &h );
                if ( ( ready <= 0 && !looped ) || !tap_host_receive( &h, &d ) ) {
                    continue;
                }
                a = match( &d, udp, src, dst, id, seq, sport, dport );
                a.rtt_ms = (double)( now_us() - sent_at ) / 1000.0;
            }

            if ( a.kind == ANSWER_NONE ) {
                printf( " *" );
            } else {
                if ( a.from != last_from ) {
                    printf( " %s", ip_to_string( a.from ) ); /* numeric, like traceroute -n */
                    last_from = a.from;
                }
                printf( "  %.3f ms%s", a.rtt_ms, a.kind == ANSWER_UNREACHABLE ? unreach_tag( a.code ) : "" );
                if ( a.kind == ANSWER_REACHED ) {
                    reached = true;
                } else if ( a.kind == ANSWER_UNREACHABLE ) {
                    stop = true;
                }
            }
            fflush( stdout );
        }
        printf( "\n" );
        if ( stop ) {
            break;
        }
    }

    ipv4_datagram_free( &d );
    tap_host_close( &h );
    return reached ? 0 : 1;
}
