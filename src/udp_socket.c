// SPDX-License-Identifier: GPL-2.0-only
#include "udp_socket.h"
#include "igmp.h"
#include "ipv4.h"
#include "udp.h"
#include "util.h"

#include <errno.h>
#include <poll.h>
#include <string.h>

void udp_socket_open( udp_socket* s,
                      const char* dev,
                      uint32_t ip,
                      uint8_t prefix_len,
                      uint32_t gateway,
                      uint16_t local_port )
{
    tap_host_open( &s->host, dev, ip, prefix_len, gateway );
    s->local_port = local_port ? local_port : (uint16_t)( 1024 + random_u32() % 60000 );
}

void udp_socket_close( udp_socket* s )
{
    tap_host_close( &s->host );
}

void udp_socket_sendto( udp_socket* s, uint32_t dst_ip, uint16_t dst_port, const void* data, size_t len )
{
    /* payload -> UDP header -> IPv4 header -> tap_host (ARP if needed, Ethernet) -> TAP fd.
     * If the next hop's MAC is unknown the datagram waits in the NetworkInterface until the
     * ARP reply arrives -- which happens while we are in recvfrom(). */
    ipv4_datagram d;
    ipv4_datagram_init( &d );
    udp_wrap_in_ip( tap_host_source_for( &s->host, dst_ip ), s->local_port, dst_ip, dst_port, data, len, &d );
    if ( ip_is_multicast( dst_ip ) ) {
        d.header.ttl = 1; /* like Linux's default IP_MULTICAST_TTL: stay on the local link */
        ipv4_compute_checksum( &d.header );
    }
    tap_host_send( &s->host, &d );
    ipv4_datagram_free( &d );
}

bool udp_socket_join_group( udp_socket* s, uint32_t group )
{
    return tap_host_join_group( &s->host, group );
}

bool udp_socket_leave_group( udp_socket* s, uint32_t group )
{
    return tap_host_leave_group( &s->host, group );
}

ssize_t udp_socket_recvfrom( udp_socket* s,
                             void* buf,
                             size_t cap,
                             uint32_t* src_ip,
                             uint16_t* src_port,
                             uint32_t* dst_ip,
                             int timeout_ms )
{
    const uint64_t deadline = timestamp_ms() + (uint64_t)timeout_ms;
    ipv4_datagram d;
    udp_datagram u;
    ipv4_datagram_init( &d );
    udp_datagram_init( &u );
    ssize_t result = -1;

    for ( ;; ) {
        tap_host_tick( &s->host );
        const uint64_t now = timestamp_ms();
        if ( now >= deadline ) {
            break;
        }
        struct pollfd pfd = { .fd = s->host.fd, .events = POLLIN };
        const bool looped = tap_host_pending( &s->host ); /* sent to ourselves: don't block */
        const int ready
          = poll( &pfd, 1, looped ? 0 : (int)MIN( deadline - now, 100 ) ); /* wake up to tick ARP timers */
        if ( ready < 0 && errno != EINTR ) {
            die( "poll" );
        }
        if ( ready <= 0 && !looped ) {
            continue;
        }

        /* one Ethernet frame: ARP, ping and IGMP are handled inside; datagrams for us come out
         * (to our IP, a broadcast address, or a joined group -- tap_host has checked which) */
        if ( !tap_host_receive( &s->host, &d ) || d.header.proto != IPV4_PROTO_UDP ) {
            continue;
        }
        if ( !udp_datagram_parse( &u, d.payload.data, d.payload.len, ipv4_pseudo_checksum( &d.header ) )
             || u.dst_port != s->local_port ) {
            continue;
        }

        const size_t len = MIN( cap, u.payload.len );
        memcpy( buf, u.payload.data, len );
        if ( src_ip ) {
            *src_ip = d.header.src;
        }
        if ( src_port ) {
            *src_port = u.src_port;
        }
        if ( dst_ip ) {
            *dst_ip = d.header.dst;
        }
        result = (ssize_t)len;
        break;
    }

    udp_datagram_free( &u );
    ipv4_datagram_free( &d );
    return result;
}
