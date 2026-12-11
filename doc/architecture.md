# How it works

The core of the stack: the TAP device, the host layer, TCP, UDP, many connections at once, and the virtual Internet. Protocol-specific pages: [ARP and RARP](arp-rarp.md), [ICMP and ping](icmp-ping.md), [broadcast and multicast](broadcast-multicast.md), [tcpdump](tcpdump.md), [HTTP proxy](http-proxy.md). [Back to README](../README.md)

## TAP: a virtual Ethernet segment

`tap_host_open()` opens `/dev/net/tun` with `IFF_TAP | IFF_NO_PI` and attaches to `tap144`.

From then on each `read()` returns exactly one Ethernet frame that the kernel put on the
segment, and each `write()` puts one frame on it.

(With `IFF_TUN` the kernel would hand over bare IP packets and do the link layer itself.)

The segment has two hosts:

| | Kernel | Our stack |
|---|---|---|
| IP address | 169.254.244.1 (configured by `scripts/tap.sh`) | 169.254.244.9 (`TAP_DFLT_ADDRESS`) |
| MAC address | fixed for the device (`ip link show tap144`) | random, chosen by each process at start |
| Role | ordinary host, and our default gateway | ordinary host |

The kernel NATs traffic from 169.254.244.0/24 to its real interface, which is how our stack
reaches the Internet.

When our program exits the TAP link loses carrier and the kernel forgets our MAC, so each run
starts with a fresh ARP exchange.

## `tap_host`: what the host's IP layer does

**Sending** (`tap_host_send`). Pick the next hop: if the destination is on our /24 it is the
destination itself, otherwise the gateway (169.254.244.1).

Then `nic_send_datagram()`: if the next hop's MAC is in the ARP cache the frame goes out at
once; otherwise the datagram is queued, one broadcast ARP request is sent, and the datagram
leaves as soon as the reply arrives.

**Receiving** (`tap_host_receive`, once per readable frame):

    read() one frame
    nic_recv_frame:  dst MAC is ours or broadcast?            no -> drop
                     ARP?  learn sender IP -> MAC, release queued datagrams,
                           reply if it asks for our IP
                     IPv4? parse (header checksum) and queue
    for each queued datagram:
                     not for our IP?                          -> drop (we are not a router)
                     ICMP echo request?                       -> send echo reply (ping)
                     TCP or UDP?                              -> return it to the caller
                     anything else (IPv6 frames, ...)         -> ignored

ARP and ping are answered inside this function, so they work whenever an app is running
its event loop (TCP), waiting in `recvfrom` (UDP) or waiting for echo replies (`ping`).

**Opening the device** (`tap_open`) also waits, up to 2 s, until the kernel reports the link up
(and, for a bridge port, forwarding).

Without that wait, the first frame written right after attaching was lost in about 1 of 3 runs
on the RARP bridge (7 of 20; 0 of 20 with it).

## TCP

**The pieces.** A connection endpoint is a `tcp_peer` = a `tcp_sender` + a `tcp_receiver`.

Each owns a `byte_stream` (64 000 bytes by default): the sender reads the app's outbound bytes
from one, the receiver writes reassembled inbound bytes into the other.

Every segment carries both halves: the sender's data (`tcp_sender_message`: seqno, SYN,
payload, FIN, RST) and the receiver's feedback (`tcp_receiver_message`: ackno, window).

**The event loop.** There is no background thread. Every `tcp_socket_*` call (`tcp_socket.c`)
loops on `tcp_socket_step()` until it can return. One step:

1. `poll()` the TAP fd for up to 10 ms.
2. If a frame arrived: `tap_adapter` passes it through `tap_host_receive()` (ARP, ping handled
   there) and `tcp_unwrap_from_ip()`; a TCP message goes to `tcp_peer_receive()`.
3. Advance time: `tcp_peer_tick()` (retransmission timer) and `tap_host_tick()` (ARP expiry).

**Connecting** (`tcp_socket_connect`). The first `tcp_sender_push()` sends a SYN (the window is
assumed to be 1 until the peer speaks); the loop runs until the SYN is acknowledged.

A server (`tcp_socket_listen_and_accept`) sets `cfg.listening`: `tcp_unwrap_from_ip()` then
accepts the first SYN from anyone, records that peer's address and port, and filters on them
from then on.

The server's reply carries its own SYN plus the ACK.

**Sending** (`tcp_socket_write` -> `tcp_sender_push`):

    app bytes -> outbound byte_stream (blocks while full)
    tcp_sender_push: while (bytes in flight < peer's window):
        take up to 1000 bytes (TCP_MAX_PAYLOAD_SIZE) that fit the window
        add SYN on the first segment, FIN once the stream is closed and there is room
        transmit, keep a copy in the `outstanding` queue, start the timer if stopped
    tcp_peer: attach our receiver's ackno + window
    tcp_wrap_in_ip: TCP header + checksum (over the IP pseudo-header), IPv4 header + checksum
    tap_host_send: next hop, ARP if needed, Ethernet header -> write() to the TAP fd

**Receiving** (`tcp_peer_receive`), for each valid segment:

    sender half   -> tcp_receiver_receive: unwrap32(seqno) -> stream index
                     -> reassembler_insert: store out-of-order bytes, write contiguous ones
                     -> inbound byte_stream (the app reads it with tcp_socket_read)
    receiver half -> tcp_sender_receive: drop fully acknowledged segments from `outstanding`,
                     reset the RTO, remember the new window
    then: push more data if the window opened, and send an empty ACK if the segment used
          sequence numbers

**Reliability.** Only the oldest unacknowledged segment has a timer.

If no new ACK arrives within the RTO (1 s by default), `tcp_sender_tick()` resends that one
segment and doubles the RTO (exponential backoff).

A new ACK resets the RTO and the retransmission count.

When the peer's window is 0 the sender still sends one byte (a probe) and retransmits it
without backoff.

**Flow control.** The window the receiver advertises is the free space in its inbound
`byte_stream` (at most 65 535).

If the app stops reading, the window shrinks to 0 and the sender stops; reading opens it again.

**Sequence numbers.** On the wire they are 32 bits and start at a random ISN; inside, every
position is a 64-bit absolute number (SYN = 0, first byte = 1).

`wrap32()` / `unwrap32()` convert, choosing the 64-bit value closest to what we expect next.

**Closing.** `tcp_socket_shutdown_write()` closes the outbound stream; the sender sends FIN
once all data is out.

A peer stays active until both streams are finished and everything is acknowledged.

The side whose inbound stream ended *last* also lingers for 10 x RTO after the last segment it
received, so it can re-ACK a retransmitted FIN if its final ACK was lost.

**Not implemented:** congestion control (the sender uses the whole window), RTT measurement
(the RTO only doubles and resets), TCP options (MSS, window scaling, SACK), fast retransmit,
delayed ACKs, and explicit states like TIME_WAIT.

## UDP

UDP keeps no state between datagrams, so `udp_socket.c` has no timers or buffers:

    udp_socket_sendto:   payload -> udp_wrap_in_ip (8-byte UDP header: ports, length,
                         checksum over the pseudo-header; IPv4 header with protocol 17)
                         -> tap_host_send (next hop, ARP, Ethernet) -> TAP fd
    udp_socket_recvfrom: poll() + tap_host_receive() frame by frame until a datagram passes
                         every check, or the timeout expires:
                         protocol 17? valid UDP length and checksum (0 = none)? our port?
                         Anything else is dropped (ARP and ping are still answered).

A datagram sent before the gateway's MAC is known waits in the NetworkInterface; the ARP
reply that releases it is processed inside `recvfrom()`.

Nothing is acknowledged or retransmitted, so a lost datagram is just gone.

`dnsget` shows what the application has to do instead: it sends one query, waits up to 2 s for
a reply that comes from the server's port 53 and carries the same random 16-bit query ID, and
tries 4 times.

The 4th attempt comes after the NetworkInterface's 5 s ARP timeout, so even a lost ARP request
gets retried.

## TCP vs UDP in this code

| | TCP | UDP |
|---|---|---|
| Header | 20 bytes (`tcp_segment.c`) | 8 bytes (`udp.c`) |
| State per connection | sender + receiver + two 64 KB streams + retransmission queue | a local port |
| Lost packet | retransmitted by `tcp_sender_tick` | the app notices (timeout) and retries |
| Reordering | fixed by the `reassembler` | the app sees datagrams as they arrive |
| Too fast for the receiver | window shrinks, sender waits | datagrams are dropped |
| Socket code | `tcp_socket.c`: event loop that must keep running | `udp_socket.c`: one send, or one receive |
| Checksum | same Internet checksum over the same IP pseudo-header | same |

## Many connections at once: `tcp_mux`

`tcp_socket.c` gives one process one connection. `tcp_mux` keeps a table of `mux_conn`s on a
single `tap_host`, each with its own four-tuple and `tcp_peer`:

    mux_step():  poll the TAP fd, then for each frame:
                   tap_host_receive -> IPv4 -> TCP segment (checksum checked)
                   find the connection with (our ip:port, their ip:port)
                     found                          -> tcp_peer_receive
                     SYN to a listening port        -> new connection (mux_accept hands it out)
                     anything else (not RST)        -> reply with RST
                 tick every connection (retransmissions; abort after 8 in a row)
                 free connections the app released once TCP has finished (FINs, lingering)

Reads and writes only touch a connection's byte streams, so nothing blocks.

`mux_pump(a, b)` moves bytes from `a`'s inbound stream straight into `b`'s outbound stream and
passes the FIN along -- the whole data path of a proxy.

Because our TCP only reports its window when it sends something, `mux_read`/`mux_pump` send a
**window update** when they free up a nearly full receive buffer, so the sender doesn't sit
waiting for its persist timer.

## The virtual Internet (Ethernet over UDP)

`tcp_eth_udp` and `fun_router` don't use TAP: each process carries its Ethernet frames inside
ordinary kernel UDP datagrams, so several processes on one machine can form a network with any
addresses you like.

Every packet then has two sets of addresses:

    outer (kernel):  IP 127.0.0.1 -> 127.0.0.1, UDP 2080 -> 9080       "physical" cable
    inner (ours):    Ethernet MAC -> MAC, IP 80.6.5.4 -> 50.9.8.7, TCP   "virtual" network

`fun_router` has one NetworkInterface and one UDP socket per interface.

Each loop iteration:

1. `poll()` all sockets.
2. Parse each arriving payload as an Ethernet frame and call `nic_recv_frame()`.
3. Tick every interface (at 5x speed).
4. `router_route()`:
   * drop datagrams whose TTL would reach 0, or that match no route;
   * otherwise pick the longest matching prefix, decrement the TTL and recompute the checksum;
   * send the datagram out of the chosen interface (to the route's next hop, or directly to
     the destination).

A forwarded packet gets a new Ethernet header at every hop; the inner IP addresses stay the
same.
