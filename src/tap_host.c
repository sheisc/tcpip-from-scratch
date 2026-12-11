#include "tap_host.h"
#include "icmp.h"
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
    if ( write( h->fd, b.data, b.len ) != (ssize_t)b.len ) {
        die( "write to TAP device" );
    }
    ++h->frames_out;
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
        die( "ioctl(TUNSETIFF, %s) -- see Troubleshooting in README.md", dev );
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

void tap_host_send( tap_host* h, ipv4_datagram* d )
{
    nic_send_datagram( &h->nic, d, tap_host_next_hop( h, d->header.dst ) );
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
        if ( d.header.dst != h->ip ) {
            continue; /* we are a host, not a router */
        }
        ipv4_datagram reply;
        ipv4_datagram_init( &reply );
        if ( icmp_make_echo_reply( &d, &reply ) ) {
            ++h->pings_answered;
            tap_host_send( h, &reply );
        } else if ( !got
                    && ( d.header.proto == IPV4_PROTO_TCP || d.header.proto == IPV4_PROTO_UDP
                         || d.header.proto == IPV4_PROTO_ICMP ) ) {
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
