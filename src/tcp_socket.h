/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * A TCP socket built on our own TCP implementation, single-threaded.
 *
 * There is no background thread: TCP only makes progress while the application is inside
 * one of these calls. Each call runs the event loop (poll() on the adapter's fd, with a
 * 10 ms timeout so the retransmission timer keeps ticking) until it can return.
 *
 *   app --tcp_socket_write--> outbound ByteStream --TCPSender--> adapter --> network
 *   app <--tcp_socket_read--- inbound ByteStream <--TCPReceiver-- adapter <-- network
 */

#include "tcp_adapter.h"
#include "tcp_peer.h"

#include <stdint.h>
#include <sys/types.h>

#define TCP_TICK_MS 10

typedef struct
{
    tcp_adapter* adapter; /* owned */
    tcp_peer peer;
    bool started;       /* peer initialized (connect or listen called) */
    uint64_t last_tick; /* timestamp of the last tick */
    double loss_up;     /* probability of dropping an outgoing segment (for experiments) */
    double loss_down;   /* probability of dropping an incoming segment */
    tcp_message rx;     /* scratch message for reads */
} tcp_socket;

void tcp_socket_init( tcp_socket* s, tcp_adapter* adapter );
void tcp_socket_free( tcp_socket* s );

/* Active open: send SYN, wait for SYN+ACK. adapter->cfg must have the four-tuple. */
bool tcp_socket_connect( tcp_socket* s, const tcp_config* cfg );
/* Passive open: wait for a SYN on adapter->cfg.src_port and complete the handshake. */
bool tcp_socket_listen_and_accept( tcp_socket* s, const tcp_config* cfg );

/* Blocking write: returns once all bytes are in the outbound stream (or on error). */
size_t tcp_socket_write( tcp_socket* s, const void* data, size_t len );
/* We're done sending (sends FIN once the buffered data is out). */
void tcp_socket_shutdown_write( tcp_socket* s );
/* Blocking read: waits for at least one byte; returns 0 at end of stream or on error. */
size_t tcp_socket_read( tcp_socket* s, void* buf, size_t cap );
bool tcp_socket_eof( tcp_socket* s );
/* Close our side and run the loop until the connection is fully finished. */
void tcp_socket_wait_until_closed( tcp_socket* s );

/* Copy stdin -> socket and socket -> stdout until both directions are finished. */
void tcp_socket_copy_stdio( tcp_socket* s );

/* One iteration of the event loop. If extra_fd >= 0 it is polled too (for POLLIN);
 * returns true if extra_fd became readable. */
bool tcp_socket_step( tcp_socket* s, int extra_fd );
