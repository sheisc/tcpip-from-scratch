/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * TCP-over-IPv4 "adapters": how a TCP connection's messages get to and from the network.
 *
 *   tcp_message  --wrap-->  IPv4 datagram  --(adapter)-->  TAP device, or Ethernet-in-UDP
 *   tcp_message  <-unwrap-  IPv4 datagram  <-(adapter)---  ...
 *
 * An adapter exposes one file descriptor to poll, plus read/write/tick operations,
 * so the socket code doesn't care how packets actually travel.
 */

#include "ipv4.h"
#include "tcp_message.h"
#include "tcp_segment.h"

/* Which connection this is (the "four-tuple"), in host byte order. */
typedef struct
{
    uint32_t src_ip;
    uint16_t src_port;
    uint32_t dst_ip;
    uint16_t dst_port;
    bool listening; /* server waiting for a SYN: accept any peer, then lock onto it */
} tcp_ip_config;

/* TCP message -> IPv4 datagram (sets ports, lengths and both checksums). d must be initialized. */
void tcp_wrap_in_ip( const tcp_ip_config* cfg, const tcp_message* msg, ipv4_datagram* d );

/* IPv4 datagram -> TCP message, if it is a valid segment for this connection.
 * In listening mode, a SYN fills in cfg's peer address and leaves listening mode.
 * msg must be initialized. */
bool tcp_unwrap_from_ip( tcp_ip_config* cfg, const ipv4_datagram* d, tcp_message* msg );

/* The reply to a segment (seg, carried in d) that belongs to no connection: an RST from the
 * address and port it was sent to (RFC 9293, "reset generation"). out must be initialized. */
void tcp_make_reset( const ipv4_datagram* d, const tcp_segment* seg, ipv4_datagram* out );

typedef struct tcp_adapter tcp_adapter;
struct tcp_adapter
{
    int fd; /* poll this for readability */
    /* Called when fd is readable. Returns true and fills msg if a segment for us arrived. */
    bool ( *read )( tcp_adapter* a, tcp_message* msg );
    void ( *write )( tcp_adapter* a, const tcp_message* msg );
    void ( *tick )( tcp_adapter* a, uint64_t ms ); /* may be NULL */
    /* May be NULL. True if read() has input that poll() on fd can't see (looped-back datagrams). */
    bool ( *pending )( const tcp_adapter* a );
    void ( *destroy )( tcp_adapter* a );
    tcp_ip_config cfg;
};

/* TCP in IPv4 in Ethernet over a TAP device (e.g. "tap144"), with real ARP.
 *   ip/prefix_len: our address and subnet (e.g. 169.254.244.9/24); gateway: default router.
 * Also answers ARP and ping while TCP is running. Sets cfg.src_ip = ip. */
tcp_adapter* tap_adapter_new( const char* dev, uint32_t ip, uint8_t prefix_len, uint32_t gateway );

/* TCP in IPv4 in Ethernet (through a NetworkInterface, with ARP) in UDP.
 *   physical_port: local UDP port to bind
 *   virtual_ip:    this host's IP address on the virtual network
 *   next_hop:      virtual IP of the default router (all traffic goes there)
 * The physical peer is set with eth_udp_adapter_connect(), or learned from the first datagram. */
tcp_adapter* eth_udp_adapter_new( uint16_t physical_port, uint32_t virtual_ip, uint32_t next_hop );
void eth_udp_adapter_connect( tcp_adapter* a, uint32_t physical_ip, uint16_t physical_port );
