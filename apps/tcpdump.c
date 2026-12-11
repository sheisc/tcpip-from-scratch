// SPDX-License-Identifier: GPL-2.0-only
/*
 * tcpdump: capture and decode network traffic, using this project's own parsers.
 *
 *   tcpdump [-i iface] [-c count] [-e] [-n] [-S] [-t | -tt] [-x | -xx] [-p] [-U]
 *           [-w file | -r file] [expression]
 *
 * Live capture uses an AF_PACKET raw socket bound to one interface -- the same kernel
 * mechanism libpcap uses -- so it needs root (CAP_NET_RAW): run it with sudo. It sees
 * frames in both directions. Files are classic pcap, readable and writable by the real
 * tcpdump and by Wireshark.
 */

#include "dissect.h"
#include "filter.h"
#include "pcap.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <linux/if_packet.h>
#include <linux/sockios.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t stop = 0;

static void on_signal( int sig )
{
    (void)sig;
    stop = 1;
}

typedef struct
{
    const char* iface;
    long count;
    bool show_eth, absolute_seq, promisc, flush;
    int tstamp; /* 0 = time of day, 1 = none (-t), 2 = epoch (-tt) */
    int hex;    /* 0, 1 = -x, 2 = -xx */
    const char* wfile;
    const char* rfile;
} options;

static void usage( void )
{
    fprintf( stderr,
             "Usage: tcpdump [-i iface] [-c count] [-e] [-n] [-S] [-t | -tt] [-x | -xx] [-p] [-U]\n"
             "               [-w file | -r file] [expression]\n\n"
             "   -i iface   capture on this interface (default tap144); needs root\n"
             "   -c count   exit after this many packets\n"
             "   -e         print the Ethernet header (MAC addresses, ethertype)\n"
             "   -n         don't resolve names (always the case here; accepted for habit)\n"
             "   -S         absolute TCP sequence numbers (default: relative to each side's ISN)\n"
             "   -t / -tt   no timestamp / seconds since the epoch\n"
             "   -x / -xx   hex dump from the network header / of the whole frame\n"
             "   -p         don't put the interface into promiscuous mode\n"
             "   -U         with -w: flush each packet to the file as it arrives\n"
             "   -w file    write raw packets to a pcap file (\"-\" = stdout) instead of printing\n"
             "   -r file    read packets from a pcap file (\"-\" = stdin) instead of capturing\n\n"
             "expression: arp rarp ip ip6 icmp igmp tcp udp broadcast multicast\n"
             "            [src|dst] host ADDR   [src|dst] port N   ether [src|dst] host MAC\n"
             "            combined with and/&&, or/||, not/!, ( )\n" );
    exit( 2 );
}

/* Print (or write) one packet. Returns true if it passed the filter. */
static bool handle( const options* o,
                    print_state* st,
                    const filter_node* f,
                    FILE* wf,
                    pcap_time ts,
                    const uint8_t* frame,
                    size_t caplen,
                    size_t origlen )
{
    packet_info p;
    dissect( frame, caplen, origlen, &p );
    if ( !filter_match( f, &p ) ) {
        return false;
    }
    if ( wf ) {
        pcap_write_packet( wf, ts, frame, caplen, origlen );
        if ( o->flush ) {
            fflush( wf );
        }
        return true;
    }

    char line[4096];
    dissect_print( st, &p, line, sizeof line );
    if ( o->tstamp == 0 ) {
        const time_t secs = (time_t)ts.sec;
        struct tm tm;
        localtime_r( &secs, &tm );
        printf( "%02d:%02d:%02d.%06u ", tm.tm_hour, tm.tm_min, tm.tm_sec, ts.usec );
    } else if ( o->tstamp == 2 ) {
        printf( "%llu.%06u ", (unsigned long long)ts.sec, ts.usec );
    }
    printf( "%s\n", line );
    if ( o->hex ) {
        static char hex[65536 * 4];
        hex_dump( &p, o->hex == 2, hex, sizeof hex );
        fputs( hex, stdout );
    }
    return true;
}

static int read_file( const options* o, print_state* st, const filter_node* f, FILE* wf )
{
    pcap_reader r;
    if ( !pcap_open( &r, o->rfile ) ) {
        return 1;
    }
    if ( r.linktype != PCAP_LINKTYPE_ETHERNET ) {
        fprintf( stderr, "tcpdump: %s: link type %u is not supported (only Ethernet)\n", o->rfile, r.linktype );
        return 1;
    }
    fprintf(
      stderr, "reading from file %s, link-type EN10MB (Ethernet), snapshot length %u\n", o->rfile, r.snaplen );
    static uint8_t buf[PCAP_SNAPLEN];
    long shown = 0;
    int rc;
    pcap_time ts;
    size_t caplen, origlen;
    while ( !stop && ( o->count < 0 || shown < o->count )
            && ( rc = pcap_read_packet( &r, &ts, buf, sizeof buf, &caplen, &origlen ) ) == 1 ) {
        shown += handle( o, st, f, wf, ts, buf, caplen, origlen );
    }
    pcap_close( &r );
    if ( rc < 0 ) {
        fprintf( stderr, "tcpdump: %s: truncated or corrupt file\n", o->rfile );
        return 1;
    }
    return 0;
}

static int capture( const options* o, print_state* st, const filter_node* f, FILE* wf )
{
    const unsigned ifindex = if_nametoindex( o->iface );
    if ( ifindex == 0 ) {
        fprintf( stderr, "tcpdump: %s: no such interface\n", o->iface );
        return 1;
    }
    /* AF_PACKET + SOCK_RAW: whole frames, Ethernet header included; ETH_P_ALL: every protocol */
    const int fd = socket( AF_PACKET, SOCK_RAW | SOCK_CLOEXEC, htons( ETH_P_ALL ) );
    if ( fd < 0 ) {
        fprintf( stderr,
                 "tcpdump: socket(AF_PACKET): %s%s\n",
                 strerror( errno ),
                 errno == EPERM ? " (run with sudo)" : "" );
        return 1;
    }
    const struct sockaddr_ll sll
      = { .sll_family = AF_PACKET, .sll_protocol = htons( ETH_P_ALL ), .sll_ifindex = (int)ifindex };
    if ( bind( fd, (const struct sockaddr*)&sll, sizeof sll ) < 0 ) {
        die( "bind to %s", o->iface );
    }
    if ( o->promisc ) { /* also frames addressed to other MACs (matters on shared media) */
        struct packet_mreq mr = { .mr_ifindex = (int)ifindex, .mr_type = PACKET_MR_PROMISC };
        setsockopt( fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mr, sizeof mr );
    }
    fprintf( stderr,
             "tcpdump: listening on %s, link-type EN10MB (Ethernet), snapshot length %d bytes\n",
             o->iface,
             PCAP_SNAPLEN );

    static uint8_t buf[PCAP_SNAPLEN];
    long captured = 0, received = 0;
    while ( !stop && ( o->count < 0 || captured < o->count ) ) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        if ( poll( &pfd, 1, 200 ) <= 0 ) {
            continue; /* timeout, or EINTR from Ctrl-C */
        }
        /* MSG_TRUNC: return the frame's real length even if it didn't fit */
        const ssize_t n = recv( fd, buf, sizeof buf, MSG_TRUNC );
        if ( n < 0 ) {
            if ( errno == EINTR ) {
                continue;
            }
            die( "recv" );
        }
        struct timeval tv;
        if ( ioctl( fd, SIOCGSTAMP, &tv ) < 0 ) { /* the kernel's receive timestamp */
            gettimeofday( &tv, NULL );
        }
        const pcap_time ts = { (uint64_t)tv.tv_sec, (uint32_t)tv.tv_usec };
        ++received;
        captured += handle( o, st, f, wf, ts, buf, MIN( (size_t)n, sizeof buf ), (size_t)n );
    }

    struct tpacket_stats stats = { 0 };
    socklen_t sl = sizeof stats;
    getsockopt( fd, SOL_PACKET, PACKET_STATISTICS, &stats, &sl );
    fprintf( stderr,
             "\n%ld packet%s captured\n%ld packet%s received by filter\n%u packet%s dropped by kernel\n",
             captured,
             captured == 1 ? "" : "s",
             received,
             received == 1 ? "" : "s",
             stats.tp_drops,
             stats.tp_drops == 1 ? "" : "s" );
    close( fd );
    return 0;
}

int main( int argc, char* argv[] )
{
    options o = { .iface = "tap144", .count = -1, .promisc = true };
    int i = 1;
    for ( ; i < argc && argv[i][0] == '-' && argv[i][1]; ++i ) {
        const char* a = argv[i];
        const bool has_val = i + 1 < argc;
        if ( !strcmp( a, "-i" ) && has_val ) {
            o.iface = argv[++i];
        } else if ( !strcmp( a, "-c" ) && has_val ) {
            o.count = strtol( argv[++i], NULL, 10 );
        } else if ( !strcmp( a, "-w" ) && has_val ) {
            o.wfile = argv[++i];
        } else if ( !strcmp( a, "-r" ) && has_val ) {
            o.rfile = argv[++i];
        } else if ( !strcmp( a, "-e" ) ) {
            o.show_eth = true;
        } else if ( !strcmp( a, "-n" ) || !strcmp( a, "-nn" ) ) {
            /* names are never resolved */
        } else if ( !strcmp( a, "-S" ) ) {
            o.absolute_seq = true;
        } else if ( !strcmp( a, "-t" ) ) {
            o.tstamp = 1;
        } else if ( !strcmp( a, "-tt" ) ) {
            o.tstamp = 2;
        } else if ( !strcmp( a, "-x" ) ) {
            o.hex = 1;
        } else if ( !strcmp( a, "-xx" ) ) {
            o.hex = 2;
        } else if ( !strcmp( a, "-p" ) ) {
            o.promisc = false;
        } else if ( !strcmp( a, "-U" ) ) {
            o.flush = true;
        } else {
            usage();
        }
    }
    if ( o.wfile && o.rfile && !strcmp( o.wfile, o.rfile ) ) {
        usage();
    }

    bool ok;
    filter_node* f = filter_compile( argc - i, argv + i, &ok );
    if ( !ok ) {
        return 1;
    }
    FILE* wf = NULL;
    if ( o.wfile && !( wf = pcap_create( o.wfile ) ) ) {
        return 1;
    }

    signal( SIGINT, on_signal );
    signal( SIGTERM, on_signal );
    setvbuf( stdout, NULL, _IOLBF, 0 ); /* one line at a time, like tcpdump -l */
    static print_state st;
    st.show_eth = o.show_eth;
    st.absolute_seq = o.absolute_seq;
    st.hex_requested = o.hex != 0;

    const int rc = o.rfile ? read_file( &o, &st, f, wf ) : capture( &o, &st, f, wf );
    if ( wf && wf != stdout ) {
        fclose( wf );
    }
    filter_free( f );
    return rc;
}
