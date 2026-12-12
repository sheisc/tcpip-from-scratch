// SPDX-License-Identifier: GPL-2.0-only
#include "tap_host.h"
#include "icmp.h"
#include "igmp.h"
#include "udp.h"
#include "util.h"

#include <errno.h>
#include <stdlib.h>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* Set TAP_DEBUG=1 in the environment to print every frame in and out. */
static bool debug_frames( void )
{
    static int on = -1;
    if ( on < 0 ) {
        const char* v = getenv( "TAP_DEBUG" );
        on = v && *v && strcmp( v, "0" ) != 0;
    }
    return on;
}

/* NetworkInterface output port: one Ethernet frame = one write() to the TAP fd. */
static void tap_transmit( void* ctx, const network_interface* nic, const ethernet_frame* frame )
{
    (void)nic;
    tap_host* h = ctx;
    if ( debug_frames() ) {
        fprintf( stderr, "TAP out: %s\n", ethernet_frame_summary( frame ) );
    }
    bytes b;
    bytes_init( &b );
    ethernet_frame_serialize( frame, &b );
    if ( write( h->fd, b.data, b.len ) == (ssize_t)b.len ) {
        ++h->frames_out;
    } else if ( errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS ) {
        ++h->frames_dropped; /* the link's queue is full: drop it, as a busy network does (TCP resends) */
    } else {
        die( "write to TAP device" );
    }
    bytes_free( &b );
}

void tap_host_init_fd( tap_host* h, int fd, uint32_t ip, uint8_t prefix_len, uint32_t gateway )
{
    memset( h, 0, sizeof *h );
    h->fd = fd;
    h->ip = ip;
    h->netmask = prefix_len == 0 ? 0 : UINT32_MAX << ( 32 - prefix_len );
    h->gateway = gateway;
    h->last_tick_ms = timestamp_ms();
    const ethernet_address mac = random_ethernet_address();
    nic_init( &h->nic, "tap", (nic_output_port){ tap_transmit, h }, &mac, ip );
    /* every multicast-capable host is in 224.0.0.1 ("all hosts"), without reporting it */
    const ethernet_address all_hosts = multicast_mac( IP_ALL_HOSTS );
    nic_join_multicast( &h->nic, &all_hosts );
}

/* Read a one-line value from /sys/class/net/<dev>/<file>; "" if it doesn't exist. */
static void read_sysfs( const char* dev, const char* file, char* out, size_t cap )
{
    char path[128];
    snprintf( path, sizeof path, "/sys/class/net/%s/%s", dev, file );
    out[0] = '\0';
    FILE* f = fopen( path, "r" );
    if ( f ) {
        if ( fgets( out, (int)cap, f ) ) {
            out[strcspn( out, "\n" )] = '\0';
        }
        fclose( f );
    }
}

/*
 * Opening the fd turns the TAP device's carrier on, but the kernel finishes bringing the
 * link up asynchronously. Frames written immediately after attaching can be dropped: with
 * a bridge, about 1 in 3 first frames was lost in testing (7 of 20 runs), and 0 of 20 after
 * adding this wait. So before returning, wait (up to 2 s) until the link reports "up" and,
 * if the device is a bridge port, until the port is forwarding (state 3). Usually that is
 * true at the first check; the check itself is enough of a pause to avoid the race.
 */
static bool debug_frames( void );

static void wait_until_link_ready( const char* dev )
{
    const uint64_t start = timestamp_ms();
    const uint64_t deadline = start + 2000;
    char oper[32], brstate[8];
    while ( timestamp_ms() < deadline ) {
        read_sysfs( dev, "operstate", oper, sizeof oper );
        read_sysfs( dev, "brport/state", brstate, sizeof brstate );
        if ( ( !strcmp( oper, "up" ) || !strcmp( oper, "unknown" ) )
             && ( brstate[0] == '\0' || !strcmp( brstate, "3" ) ) ) {
            if ( debug_frames() ) {
                fprintf( stderr,
                         "TAP: %s link ready after %llu ms\n",
                         dev,
                         (unsigned long long)( timestamp_ms() - start ) );
            }
            return;
        }
        usleep( 2000 );
    }
    fprintf( stderr, "warning: %s did not come up within 2 s; continuing anyway\n", dev );
}

int tap_open( const char* dev )
{
    const int fd = open( "/dev/net/tun", O_RDWR | O_CLOEXEC );
    if ( fd < 0 ) {
        die( "open /dev/net/tun" );
    }
    /* IFF_TAP: whole Ethernet frames (IFF_TUN would give bare IP packets).
     * IFF_NO_PI: no extra 4-byte packet-info header in front of each frame. */
    struct ifreq req;
    memset( &req, 0, sizeof req );
    req.ifr_flags = IFF_TAP | IFF_NO_PI;
    snprintf( req.ifr_name, IFNAMSIZ, "%s", dev );
    if ( ioctl( fd, TUNSETIFF, &req ) < 0 ) {
        die( "ioctl(TUNSETIFF, %s) -- see doc/troubleshooting.md", dev );
    }
    wait_until_link_ready( dev );
    return fd;
}

void tap_host_open( tap_host* h, const char* dev, uint32_t ip, uint8_t prefix_len, uint32_t gateway )
{
    tap_host_init_fd( h, tap_open( dev ), ip, prefix_len, gateway );
}

void tap_host_close( tap_host* h )
{
    nic_free( &h->nic );
    close( h->fd );
    h->fd = -1;
}

uint32_t tap_host_next_hop( const tap_host* h, uint32_t dst )
{
    return ( dst & h->netmask ) == ( h->ip & h->netmask ) ? dst : h->gateway;
}

uint32_t tap_host_subnet_broadcast( const tap_host* h )
{
    return h->ip | ~h->netmask;
}

tap_dst_kind tap_host_classify( const tap_host* h, uint32_t dst )
{
    if ( dst == IP_LIMITED_BROADCAST || ( h->netmask != 0 && dst == tap_host_subnet_broadcast( h ) ) ) {
        return TAP_DST_BROADCAST;
    }
    return ip_is_multicast( dst ) ? TAP_DST_MULTICAST : TAP_DST_UNICAST;
}

void tap_host_send( tap_host* h, ipv4_datagram* d )
{
    switch ( tap_host_classify( h, d->header.dst ) ) {
        case TAP_DST_BROADCAST: /* everyone on the link: no ARP needed */
            nic_send_datagram_to( &h->nic, d, &ETHERNET_BROADCAST );
            break;
        case TAP_DST_MULTICAST: { /* the group's fixed MAC: no ARP needed */
            const ethernet_address mac = multicast_mac( d->header.dst );
            nic_send_datagram_to( &h->nic, d, &mac );
            break;
        }
        case TAP_DST_UNICAST:
            nic_send_datagram( &h->nic, d, tap_host_next_hop( h, d->header.dst ) );
            break;
    }
}

static int group_index( const tap_host* h, uint32_t group )
{
    for ( size_t i = 0; i < h->n_groups; ++i ) {
        if ( h->groups[i] == group ) {
            return (int)i;
        }
    }
    return -1;
}

bool tap_host_in_group( const tap_host* h, uint32_t group )
{
    return group == IP_ALL_HOSTS || group_index( h, group ) >= 0;
}

static void send_igmp( tap_host* h, uint8_t type, uint32_t group )
{
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    igmp_make_message( type, h->ip, group, &d );
    tap_host_send( h, &d );
    ipv4_datagram_free( &d );
    ++h->igmp_sent;
}

bool tap_host_join_group( tap_host* h, uint32_t group )
{
    if ( !ip_is_multicast( group ) ) {
        return false;
    }
    const int i = group_index( h, group );
    if ( i >= 0 ) {
        ++h->group_refs[i];
        return true;
    }
    if ( group == IP_ALL_HOSTS ) {
        return true; /* always a member; never reported */
    }
    if ( h->n_groups == TAP_MAX_GROUPS ) {
        return false;
    }
    h->groups[h->n_groups] = group;
    h->group_refs[h->n_groups++] = 1;
    const ethernet_address mac = multicast_mac( group );
    nic_join_multicast( &h->nic, &mac );
    send_igmp( h, IGMP_V2_REPORT, group ); /* tell multicast routers on the link */
    return true;
}

bool tap_host_leave_group( tap_host* h, uint32_t group )
{
    const int i = group_index( h, group );
    if ( i < 0 ) {
        return false;
    }
    if ( --h->group_refs[i] > 0 ) {
        return true;
    }
    h->groups[i] = h->groups[h->n_groups - 1];
    h->group_refs[i] = h->group_refs[h->n_groups - 1];
    --h->n_groups;
    const ethernet_address mac = multicast_mac( group );
    nic_leave_multicast( &h->nic, &mac );
    send_igmp( h, IGMP_LEAVE, group );
    return true;
}

/* A multicast router asked who is listening: report every group we are in that matches. */
static void answer_igmp_query( tap_host* h, uint32_t queried_group )
{
    for ( size_t i = 0; i < h->n_groups; ++i ) {
        if ( queried_group == 0 || queried_group == h->groups[i] ) {
            send_igmp( h, IGMP_V2_REPORT, h->groups[i] );
        }
    }
}

void tap_host_tick( tap_host* h )
{
    const uint64_t now = timestamp_ms();
    nic_tick( &h->nic, now - h->last_tick_ms );
    h->last_tick_ms = now;
}

bool tap_host_receive( tap_host* h, ipv4_datagram* out )
{
    uint8_t buf[65536];
    const ssize_t n = read( h->fd, buf, sizeof buf );
    if ( n < 0 ) {
        if ( errno == EAGAIN || errno == EINTR ) {
            return false;
        }
        die( "read from TAP device" );
    }
    ++h->frames_in;

    ethernet_frame frame;
    ethernet_frame_init( &frame );
    if ( ethernet_frame_parse( &frame, buf, (size_t)n ) ) {
        if ( debug_frames() ) {
            fprintf( stderr, "TAP in:  %s\n", ethernet_frame_summary( &frame ) );
        }
        nic_recv_frame( &h->nic, &frame ); /* MAC filter; ARP handled inside (learn + reply) */
    }
    ethernet_frame_free( &frame );

    bool got = false;
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    while ( nic_pop_received( &h->nic, &d ) ) {
        const tap_dst_kind kind = tap_host_classify( h, d.header.dst );
        const bool unicast_to_us = kind == TAP_DST_UNICAST && d.header.dst == h->ip;
        if ( !unicast_to_us && kind == TAP_DST_UNICAST ) {
            continue; /* someone else's unicast: we are a host, not a router */
        }
        if ( kind == TAP_DST_MULTICAST && !tap_host_in_group( h, d.header.dst ) ) {
            continue; /* a group we didn't join that happens to share a MAC with one we did */
        }
        if ( d.header.src == h->ip ) {
            continue; /* our own broadcast/multicast reflected back */
        }

        uint8_t igmp_type;
        uint32_t igmp_group;
        if ( igmp_parse( &d, &igmp_type, &igmp_group ) ) {
            if ( igmp_type == IGMP_QUERY ) {
                answer_igmp_query( h, igmp_group );
            }
            continue; /* other hosts' reports and leaves: nothing to do */
        }

        ipv4_datagram reply;
        ipv4_datagram_init( &reply );
        /* Ping replies only for pings to our own address (like Linux's default
         * icmp_echo_ignore_broadcasts=1: broadcast pings are a classic amplification attack). */
        if ( unicast_to_us && icmp_make_echo_reply( &d, &reply ) ) {
            ++h->pings_answered;
            tap_host_send( h, &reply );
        } else if ( !got
                    && ( d.header.proto == IPV4_PROTO_UDP
                         || ( unicast_to_us
                              && ( d.header.proto == IPV4_PROTO_TCP || d.header.proto == IPV4_PROTO_ICMP ) ) ) ) {
            ipv4_datagram_free( out );
            *out = d; /* hand ownership to the caller */
            ipv4_datagram_init( &d );
            got = true;
        }
        ipv4_datagram_free( &reply );
    }
    ipv4_datagram_free( &d );
    return got;
}
