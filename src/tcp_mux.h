/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * tcp_mux: many TCP connections at once over one tap_host (one TAP device, one IP address).
 *
 * tcp_socket.c runs exactly one connection per process. Servers and proxies need more: a
 * listening port that keeps accepting, several outgoing connections, all at the same time.
 * tcp_mux keeps a table of connections and routes ("demultiplexes") every incoming TCP
 * segment to the one whose four-tuple (local ip:port, remote ip:port) matches:
 *
 *   TAP fd -> tap_host (Ethernet, ARP, IP) -> TCP segment -> find connection -> tcp_peer
 *
 * Everything is non-blocking: call mux_step() in a loop; it waits up to timeout_ms for a
 * frame, processes everything that arrived, and lets time pass for every connection.
 * Reads and writes only touch the connection's byte streams and never block.
 *
 * Like a real TCP: a segment for no connection gets a RST, and a connection whose oldest
 * segment has been retransmitted TCP_MAX_RETX_ATTEMPTS times in a row is aborted.
 */

#include "tap_host.h"
#include "tcp_adapter.h"
#include "tcp_peer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MUX_MAX_LISTEN 8

typedef struct tcp_mux tcp_mux;

typedef struct mux_conn
{
    tcp_mux* mux;
    tcp_ip_config cfg; /* src = us, dst = the peer */
    tcp_peer peer;
    bool released; /* the application is done with it: free once TCP has finished */
    bool aborted;  /* reset by us (retransmission limit) or by the peer (RST) */
    bool accepted; /* handed out by mux_accept */
    bool incoming; /* created by a SYN to a listening port */
} mux_conn;

struct tcp_mux
{
    tap_host host;
    mux_conn** conns;
    size_t n_conns, cap_conns;
    uint16_t listen_ports[MUX_MAX_LISTEN];
    size_t n_listen;
    uint64_t last_tick;
    tcp_config cfg; /* capacities and RTO for new connections */
    uint64_t resets_sent;
};

/* Open TAP device `dev` as ip/prefix_len with the given gateway. */
void mux_open( tcp_mux* m, const char* dev, uint32_t ip, uint8_t prefix_len, uint32_t gateway );
/* Same, on an already-open fd carrying Ethernet frames (used by the tests). */
void mux_init_fd( tcp_mux* m, int fd, uint32_t ip, uint8_t prefix_len, uint32_t gateway );
void mux_close( tcp_mux* m );

/* Accept connections to this local port from now on. */
bool mux_listen( tcp_mux* m, uint16_t port );
/* A new incoming connection (on any listening port) not yet handed out, or NULL. */
mux_conn* mux_accept( tcp_mux* m );
/* Start connecting to ip:port from a free local port (sends the SYN). */
mux_conn* mux_connect( tcp_mux* m, uint32_t ip, uint16_t port );

/* Wait up to timeout_ms for frames, process all that arrived, tick every connection,
 * and free released connections that have finished. */
void mux_step( tcp_mux* m, int timeout_ms );

/* --- one connection --- */
bool mux_connected( const mux_conn* c ); /* handshake complete */
bool mux_failed( const mux_conn* c );    /* reset or aborted */
bool mux_finished( const mux_conn* c );  /* TCP has nothing left to do (closed, or failed) */

size_t mux_readable( const mux_conn* c ); /* bytes waiting in the inbound stream */
size_t mux_read( mux_conn* c, void* buf, size_t cap );
bool mux_eof( const mux_conn* c );        /* the peer closed its side, and everything was read */
size_t mux_writable( const mux_conn* c ); /* free space in the outbound stream */
size_t mux_write( mux_conn* c, const void* data, size_t len ); /* as much as fits */
void mux_shutdown_write( mux_conn* c );                        /* send FIN after the buffered data */

/* Move bytes from src's inbound stream straight into dst's outbound stream, as many as fit;
 * when src's inbound stream ends, shut down dst's outbound side. Returns bytes moved. */
size_t mux_pump( mux_conn* src, mux_conn* dst );

/* Abort: send RST and stop. */
void mux_abort( mux_conn* c );
/* The application is done with c (call exactly once). It keeps running until TCP finishes
 * (FINs exchanged and acknowledged), then mux_step frees it. */
void mux_release( mux_conn* c );

/* "a.b.c.d:port" of the remote side, in a static buffer (not reentrant). */
const char* mux_peer_name( const mux_conn* c );
