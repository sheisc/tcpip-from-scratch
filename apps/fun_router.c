// SPDX-License-Identifier: GPL-2.0-only
/*
 * fun_router: an IP router made of our Router + NetworkInterfaces, where each interface's
 * "cable" is a UDP socket (Ethernet frames travel as UDP payloads).
 *
 *   fun_router interface:<name>:<virtual ip>:<local udp port>:<peer ip>:<peer port> ...
 *              route:<prefix>:<len>:<interface name>[:<next hop ip>] ...
 */

#include "address.h"
#include "router.h"
#include "util.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#define MAX_INTERFACES 32
#define MAX_FIELDS 6

typedef struct
{
    int fd;
    struct sockaddr_in peer;
    network_interface nic;
} port;

static port ports[MAX_INTERFACES];
static size_t n_ports;

static void usage( const char* argv0 )
{
    fprintf( stderr,
             "Usage: %s <config> [<config>...]\n\n"
             "      <config> = interface:<name>:<virtual interface addr>:<physical local port>:<physical peer "
             "addr>:<physical peer port>\n"
             "   or <config> = route:<prefix addr>:<prefix len>:<interface_name> (directly attached)\n"
             "   or <config> = route:<prefix addr>:<prefix len>:<interface_name>:<next-hop addr>\n\n",
             argv0 );
    exit( EXIT_FAILURE );
}

/* NetworkInterface output port: send the frame as a UDP datagram to the configured peer. */
static void udp_transmit( void* ctx, const network_interface* nic, const ethernet_frame* frame )
{
    (void)nic;
    port* p = ctx;
    bytes b;
    bytes_init( &b );
    ethernet_frame_serialize( frame, &b );
    if ( sendto( p->fd, b.data, b.len, 0, (struct sockaddr*)&p->peer, sizeof p->peer ) < 0 ) {
        perror( "sendto" );
    }
    bytes_free( &b );
}

/* Split "a:b:c" in place into at most MAX_FIELDS fields. Returns the count. */
static int split( char* s, char* fields[MAX_FIELDS] )
{
    int n = 0;
    fields[n++] = s;
    for ( char* p = s; *p; ++p ) {
        if ( *p == ':' ) {
            if ( n == MAX_FIELDS ) {
                return MAX_FIELDS + 1;
            }
            *p = '\0';
            fields[n++] = p + 1;
        }
    }
    return n;
}

static uint32_t ip_or_die( const char* s )
{
    uint32_t ip;
    if ( !resolve_address( s, NULL, &ip, NULL ) ) {
        exit( EXIT_FAILURE );
    }
    return ip;
}

static size_t find_interface( const char* name )
{
    for ( size_t i = 0; i < n_ports; ++i ) {
        if ( !strcmp( ports[i].nic.name, name ) ) {
            return i;
        }
    }
    die( "interface not found: %s", name );
}

static ethernet_address router_ethernet_address( void )
{
    ethernet_address a = random_ethernet_address();
    a.b[0] = 0x02; /* 02:00:00:xx:xx:xx makes router interfaces easy to spot */
    a.b[1] = 0;
    a.b[2] = 0;
    return a;
}

static void apply_configs( int argc, char* argv[], router* r )
{
    if ( argc < 2 ) {
        usage( argv[0] );
    }
    for ( int i = 1; i < argc; ++i ) {
        char* f[MAX_FIELDS];
        const int n = split( argv[i], f );

        if ( !strcmp( f[0], "interface" ) && n == 6 ) {
            if ( n_ports == MAX_INTERFACES ) {
                die( "too many interfaces" );
            }
            for ( size_t k = 0; k < n_ports; ++k ) {
                if ( !strcmp( ports[k].nic.name, f[1] ) ) {
                    die( "duplicate interface name: %s", f[1] );
                }
            }
            port* p = &ports[n_ports];
            uint32_t peer_ip;
            uint16_t local_port, peer_port;
            if ( !resolve_address( "0", f[3], NULL, &local_port )
                 || !resolve_address( f[4], f[5], &peer_ip, &peer_port ) ) {
                exit( EXIT_FAILURE );
            }
            p->peer = (struct sockaddr_in){ .sin_family = AF_INET,
                                            .sin_port = htons( peer_port ),
                                            .sin_addr.s_addr = htonl( peer_ip ) };
            p->fd = socket( AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0 );
            const struct sockaddr_in local = { .sin_family = AF_INET, .sin_port = htons( local_port ) };
            if ( p->fd < 0 || bind( p->fd, (const struct sockaddr*)&local, sizeof local ) < 0 ) {
                die( "bind UDP port %u", local_port );
            }
            const ethernet_address mac = router_ethernet_address();
            nic_init( &p->nic, f[1], (nic_output_port){ udp_transmit, p }, &mac, ip_or_die( f[2] ) );
            router_add_interface( r, &p->nic );
            ++n_ports;
        } else if ( !strcmp( f[0], "route" ) && ( n == 4 || n == 5 ) ) {
            const size_t iface = find_interface( f[3] );
            router_add_route(
              r, ip_or_die( f[1] ), (uint8_t)atoi( f[2] ), n == 5, n == 5 ? ip_or_die( f[4] ) : 0, iface );
        } else {
            fprintf( stderr, "could not parse config \"%s\"\n", argv[i] );
            usage( argv[0] );
        }
    }
}

int main( int argc, char* argv[] )
{
    router r;
    router_init( &r );
    apply_configs( argc, argv, &r );

    struct pollfd fds[MAX_INTERFACES];
    for ( size_t i = 0; i < n_ports; ++i ) {
        fds[i] = (struct pollfd){ .fd = ports[i].fd, .events = POLLIN };
    }

    ethernet_frame frame;
    ethernet_frame_init( &frame );
    uint8_t buf[65536];
    uint64_t last_tick = timestamp_ms();

    for ( ;; ) {
        if ( poll( fds, (nfds_t)n_ports, 100 ) < 0 ) {
            die( "poll" );
        }

        /* frames in: UDP payload -> Ethernet frame -> that interface's NetworkInterface */
        for ( size_t i = 0; i < n_ports; ++i ) {
            if ( !( fds[i].revents & POLLIN ) ) {
                continue;
            }
            const ssize_t n = recv( ports[i].fd, buf, sizeof buf, 0 );
            if ( n < 0 ) {
                die( "recv" );
            }
            if ( !ethernet_frame_parse( &frame, buf, (size_t)n ) ) {
                fprintf( stderr, "Could not parse user datagram payload as an Ethernet frame\n" );
                continue;
            }
            fprintf( stderr, "DEBUG: %s\n", ethernet_frame_summary( &frame ) );
            nic_recv_frame( &ports[i].nic, &frame );
        }

        /* time passes at 5x speed, so stale ARP entries go away quickly */
        const uint64_t now = timestamp_ms();
        for ( size_t i = 0; i < n_ports; ++i ) {
            nic_tick( &ports[i].nic, ( now - last_tick ) * 5 );
        }
        last_tick = now;

        /* forward everything that arrived */
        router_route( &r );
    }
}
