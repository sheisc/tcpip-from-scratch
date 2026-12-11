/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * A UDP socket built on our own UDP, IPv4, Ethernet and ARP code, over a TAP device.
 *
 * Compare with tcp_socket.h: there is no connection, no handshake, no retransmission,
 * no ordering. sendto() sends one datagram; recvfrom() waits for one addressed to our port.
 * If a datagram is lost it is simply gone -- the application has to notice and retry.
 * (While waiting, the socket still answers ARP and ping through its tap_host.)
 */

#include "tap_host.h"

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct
{
    tap_host host;
    uint16_t local_port;
} udp_socket;

/* Open TAP device `dev` with our ip/prefix_len and default gateway. Port 0 = pick a random one. */
void udp_socket_open( udp_socket* s,
                      const char* dev,
                      uint32_t ip,
                      uint8_t prefix_len,
                      uint32_t gateway,
                      uint16_t local_port );
void udp_socket_close( udp_socket* s );

/* Send one datagram. dst_ip may be unicast, broadcast (255.255.255.255 or the subnet's
 * broadcast address) or a multicast group; tap_host picks the Ethernet address. */
void udp_socket_sendto( udp_socket* s, uint32_t dst_ip, uint16_t dst_port, const void* data, size_t len );

/* Receive datagrams sent to a multicast group (224.0.0.0/4), or stop. Sends IGMP. */
bool udp_socket_join_group( udp_socket* s, uint32_t group );
bool udp_socket_leave_group( udp_socket* s, uint32_t group );

/* Wait up to timeout_ms for a datagram to our port, sent to our IP, to a broadcast address,
 * or to a group we joined. Returns its payload length (truncated to cap) and fills
 * *src_ip, *src_port and *dst_ip (the address it was sent TO; any may be NULL), or -1 on
 * timeout. Other traffic (TCP, other ports, bad checksums) is silently dropped. */
ssize_t udp_socket_recvfrom( udp_socket* s,
                             void* buf,
                             size_t cap,
                             uint32_t* src_ip,
                             uint16_t* src_port,
                             uint32_t* dst_ip,
                             int timeout_ms );
