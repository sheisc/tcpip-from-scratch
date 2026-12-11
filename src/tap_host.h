#pragma once

/*
 * tap_host: our machine's network connection, through a TAP device.
 *
 * A TAP device is a virtual Ethernet port: each read() returns one Ethernet frame the
 * kernel sent onto the segment, and each write() puts one frame onto it. The kernel side
 * (e.g. tap144 = 169.254.244.1) is an ordinary Ethernet host and also our default router.
 *
 *   our TCP/UDP  <->  tap_host  <->  NetworkInterface (Ethernet + ARP)  <->  TAP fd  <->  kernel
 *
 * tap_host does what a host's IP layer does:
 *   - picks the next hop: the destination itself if it is on our subnet, else the gateway
 *   - answers ARP (inside NetworkInterface) and ICMP echo (ping) on its own
 *   - passes TCP, UDP and other ICMP (e.g. echo replies) addressed to us up to the caller
 */

#include "ipv4.h"
#include "network_interface.h"

#include <stdint.h>

/* Defaults used by the apps, matching `scripts/tap.sh start 144`. */
#define TAP_DFLT_DEVICE "tap144"
#define TAP_DFLT_ADDRESS "169.254.244.9"
#define TAP_DFLT_GATEWAY "169.254.244.1"
#define TAP_DFLT_PREFIX_LEN 24

typedef struct
{
    int fd;
    network_interface nic;
    uint32_t ip;      /* our address */
    uint32_t netmask; /* e.g. 0xffffff00 for /24 */
    uint32_t gateway; /* default router */
    uint64_t last_tick_ms;
    uint64_t frames_in, frames_out, pings_answered;
} tap_host;

/* Open TAP device `dev` and return an fd carrying raw Ethernet frames (exits on failure).
 * Used directly by programs that work below IP, like the RARP client and server. */
int tap_open( const char* dev );

/* Open TAP device `dev` as our IP host (exits on failure). prefix_len: subnet size, e.g. 24. */
void tap_host_open( tap_host* h, const char* dev, uint32_t ip, uint8_t prefix_len, uint32_t gateway );
/* Same, but on an already-open fd that carries Ethernet frames (used by the tests). */
void tap_host_init_fd( tap_host* h, int fd, uint32_t ip, uint8_t prefix_len, uint32_t gateway );
void tap_host_close( tap_host* h );

/* Read ONE frame from the fd (call when it is readable). ARP and ping are handled here.
 * Returns true and fills *out if the frame carried a TCP, UDP or ICMP datagram addressed to us
 * (ICMP echo requests are answered here and not returned). */
bool tap_host_receive( tap_host* h, ipv4_datagram* out );

/* Send a datagram (takes ownership of its payload). Uses ARP if the next hop's MAC is unknown. */
void tap_host_send( tap_host* h, ipv4_datagram* d );

/* Let real time pass for the ARP cache and pending ARP requests. */
void tap_host_tick( tap_host* h );

/* The next hop for a destination: itself if on our subnet, otherwise the gateway. */
uint32_t tap_host_next_hop( const tap_host* h, uint32_t dst );
