# The virtual Internet (no TAP)

Several of our programs on one machine form a small Internet of their own, with routers and
any IP addresses you like. No TAP device, no root, no real network. [Back to README](../README.md)

It is the second way to run the stack: the [TAP setup](architecture.md#two-hosts-on-a-virtual-ethernet-segment)
connects our stack to the real kernel; this one connects our stack to *itself*, many times over.
It follows CS144 checkpoint 7 ("the UCLA <-> Stanford Internet").

## The idea: a UDP datagram is the Ethernet cable

Over TAP, our stack writes an Ethernet frame to `tap144` and the kernel receives it as if from
a wire. Here there is no wire at all.

Instead, each program **turns the Ethernet frame into bytes and sends those bytes as the
payload of an ordinary UDP datagram**, with a normal kernel socket (`sendto()`). The program at
the other end takes them out (`recvfrom()`) and parses them back into an Ethernet frame.

So the UDP socket plays the cable, and two programs that send UDP to each other are "plugged
into the same link". The code says so at the top of [`eth_udp_adapter.c`](../src/eth_udp_adapter.c):

    Our NetworkInterface turns IP datagrams into Ethernet frames (doing ARP), and each frame
    is sent as the payload of an ordinary kernel UDP datagram to a "physical" peer.

Because every frame is a real Ethernet frame, everything above it runs for real -- ARP, IPv4,
routing, TCP -- with the same code as over TAP
([`network_interface.c`](../src/network_interface.c), [`ipv4.c`](../src/ipv4.c),
[`tcp_peer.c`](../src/tcp_peer.c)).

### Two sets of addresses

Every packet is nested, and has two sets of addresses:

    outer (the real kernel):  IP 127.0.0.1 -> 127.0.0.1, UDP 2080 -> 9080         the "physical" cable
    inner (our stack):        Ethernet MAC -> MAC | IP 80.6.5.4 -> 50.9.8.7 | TCP   the "virtual" network

* The **outer** addresses are real: all programs run on one machine, so the kernel's own
  loopback (`lo`, 127.0.0.1) carries the UDP datagrams. Each port number is one end of a cable.
* The **inner** addresses are made up. 80.6.5.4 and 50.9.8.7 exist only inside the frames;
  the kernel never sees them as addresses, only as payload bytes.

(This 127.0.0.1 is Linux's loopback. It is unrelated to the
[loopback inside our stack](architecture.md#loopback-packets-to-ourselves), which never leaves a program.)

## The programs

    ┌────────────────┐           ┌────────────────┐           ┌────────────────┐
    │ tcp_eth_udp    │           │ fun_router     │           │ tcp_eth_udp    │
    │ client         │  <-UDP->  │ router +       │  <-UDP->  │ server         │
    │ full stack     │           │ one NIC/iface  │           │ full stack     │
    └────────────────┘           └────────────────┘           └────────────────┘

**[`tcp_eth_udp`](../apps/tcp_eth_udp.c)** is a host with the full stack: one TCP connection
over an `eth_udp_adapter`, which does

    our TCP -> our IPv4 -> our NetworkInterface (Ethernet + ARP) -> kernel UDP -> peer

It has one network interface, one IP address and a default router (the "virtual default
router"), like a PC on a LAN. It copies stdin to the connection and the connection to stdout.

* `client <physical src port> <physical dest ip:port> <virtual router> <virtual local ip> <virtual peer ip:port>`
* `server <physical src port> <virtual router> <virtual local ip:port>`

The server has no physical peer argument: it learns where its cable leads from the first
datagram that arrives (`Initiating physical tunnel to 127.0.0.1:9050` in its log).

**[`fun_router`](../apps/fun_router.c)** is a router: several network interfaces and a routing
table, and no TCP of its own. It forwards IP datagrams from one interface to another.

    fun_router interface:<name>:<virtual ip>:<local udp port>:<peer ip>:<peer port> ...
               route:<prefix>:<len>:<interface name>[:<next hop ip>] ...

## A complete example

The test `make check-router` builds this network ([`router_t.sh`](../tests/router_t.sh)):

     client 80.6.5.4                       fun_router                        server 50.9.8.7
                          link "ucla"                       link "stanford"
     UDP port 2080  <------------------>  9080 [ 80.0.0.1 | 50.0.0.1 ] 9050  <------------------>  UDP port 2050

Run it by hand in three terminals:

    build/fun_router interface:stanford:50.0.0.1:9050:127.0.0.1:2050 \
                     interface:ucla:80.0.0.1:9080:127.0.0.1:2080 \
                     route:50.0.0.0:8:stanford route:80.0.0.0:8:ucla
    build/tcp_eth_udp server 2050 50.0.0.1 50.9.8.7:80
    build/tcp_eth_udp client 2080 127.0.0.1:9080 80.0.0.1 80.6.5.4 50.9.8.7:80

Type in the client or the server window; the text comes out at the other end, having crossed
the router. Ctrl-D closes your side.

Read the client's arguments as: "my cable is UDP port 2080 and it leads to 127.0.0.1:9080 (the
router's ucla port); my default router is 80.0.0.1; my address is 80.6.5.4; connect to
50.9.8.7 port 80".

## `fun_router`: one network interface and one UDP socket per interface

`interface:ucla:80.0.0.1:9080:127.0.0.1:2080` creates one router port, made of two things:

1. **A `network_interface`** -- our NIC code. It has its own MAC address and the virtual IP
   80.0.0.1; it answers ARP for 80.0.0.1 and keeps an ARP cache for that link.
2. **A UDP socket** bound to local port 9080, whose far end is 127.0.0.1:2080 (the client) --
   the cable plugged into that port.

The `stanford` interface is a second NIC and a second socket. A real two-port router has two
network cards and two cables; here each card is a `network_interface` and each cable a UDP
socket. Its output port (`udp_transmit()` in [`fun_router.c`](../apps/fun_router.c)) is where
a frame becomes a UDP datagram:

```c
ethernet_frame_serialize( frame, &b );                                       /* frame -> bytes */
sendto( p->fd, b.data, b.len, 0, (struct sockaddr*)&p->peer, sizeof p->peer ); /* bytes -> the cable */
```

Each turn of its loop:

1. `poll()` all the sockets.
2. Parse each datagram that arrived as an Ethernet frame, and give it to that interface's
   `nic_recv_frame()`: ARP is handled there, IPv4 datagrams are queued.
3. Tick every interface, so ARP entries expire. Time runs at 5x speed here, so stale entries
   go away quickly.
4. Call `router_route()`.

## `router_route()`: longest prefix match, TTL, next hop

[`router_route()`](../src/router.c) takes every datagram the interfaces received and forwards it:

```c
if ( d.header.ttl <= 1 )               continue;  /* TTL would reach 0: drop */
if ( broadcast or multicast )          continue;  /* stays on its own link */
const route* rt = match( r, d.header.dst );       /* longest prefix match */
if ( !rt )                             continue;  /* no route: drop */
--d.header.ttl;
ipv4_compute_checksum( &d.header );               /* the TTL is in the header, so its checksum changes */
next_hop = rt->has_next_hop ? rt->next_hop : d.header.dst;
nic_send_datagram( out_interface, &d, next_hop ); /* ARP for next_hop if needed, then send */
```

### Longest prefix match

A route `route:50.0.0.0:8:stanford` means: destinations whose first 8 bits are those of
50.0.0.0 (that is, 50.x.x.x) leave through the `stanford` interface.

When several routes match, the **most specific one -- the longest prefix -- wins**
(`match()` in [`router.c`](../src/router.c)). With these routes, a datagram to 50.9.8.7:

| Route | Matches 50.9.8.7? |
|---|---|
| `0.0.0.0/0` (default route) | yes: 0 bits must match |
| `50.0.0.0/8` | yes: 8 bits |
| `50.9.0.0/16` | yes: 16 bits -- **this one wins** |
| `80.0.0.0/8` | no |

This is how real Internet routers choose: a default route catches everything, and more
specific routes override it for their part of the address space.

### TTL: time to live

Every router lowers the IPv4 TTL by 1, and drops a datagram whose TTL would reach 0. Without
it, a routing loop (A sends to B, B back to A, ...) would carry a packet around forever.

Our hosts start at 128 (`IPV4_DEFAULT_TTL`), so after one router the receiver sees 127.

A real router would also send an ICMP "time exceeded" (or, with no route, "destination
unreachable") back to the sender; that is how `traceroute` works. `router_route()` drops
silently.

### Next hop

The routes above are *directly attached* (no fifth field): the destination is on that link,
so the router ARPs for the destination itself (50.9.8.7) and sends it the frame.

A route with a next hop, `route:50.0.0.0:8:mid:10.0.0.2`, means "not here: hand it to the
router 10.0.0.2 on link `mid`". The router ARPs for **10.0.0.2**, not for 50.9.8.7, and the
datagram's IP addresses stay unchanged. That is how networks of several routers are built
(see [Two routers](#try-it-two-routers-with-a-next-hop) below).

## One packet, hop by hop

The router logs every frame it *receives*. From a run of the example above (the client's SYN
and the start of the handshake):

    DEBUG: dst=ff:ff:ff:ff:ff:ff src=7a:10:a8:4c:bc:d0 type=ARP REQUEST sender=7a:10:a8:4c:bc:d0/80.6.5.4 target=00:00:00:00:00:00/80.0.0.1
    DEBUG: dst=02:00:00:e4:a7:c6 src=7a:10:a8:4c:bc:d0 type=IPv4 src=80.6.5.4 dst=50.9.8.7 ttl=128 len=48
    DEBUG: dst=02:00:00:03:8b:2a src=52:82:a6:db:5b:91 type=ARP REPLY sender=52:82:a6:db:5b:91/50.9.8.7 target=02:00:00:03:8b:2a/50.0.0.1
    DEBUG: dst=02:00:00:03:8b:2a src=52:82:a6:db:5b:91 type=IPv4 src=50.9.8.7 dst=80.6.5.4 ttl=128 len=48

1. The client wants to reach 50.9.8.7, which is not on its link, so it sends to its default
   router 80.0.0.1. It doesn't know the router's MAC yet: it broadcasts an **ARP request**.
2. The router's ucla interface answers (its reply isn't in the log: the log shows only frames
   received). The client sends its **SYN** to the router's MAC `02:00:00:e4:a7:c6`; the IP
   destination is still 50.9.8.7.
3. `router_route()` matches `50.0.0.0/8` -> stanford, directly attached, so it ARPs for
   50.9.8.7 on the stanford link; the server's **ARP reply** comes back.
4. The SYN leaves on stanford with a new Ethernet header and TTL 127. The server's SYN-ACK
   comes back the same way (`ttl=128` as it arrives at the router).

At every hop the **Ethernet header is new** (new source and destination MAC); the **IP
addresses stay the same** from end to end.

Meanwhile the kernel only sees UDP on `lo` (captured with `sudo tcpdump -nni lo udp`):

    IP 127.0.0.1.2080 > 127.0.0.1.9080: UDP, length 42      client -> router: the ARP request
    IP 127.0.0.1.9080 > 127.0.0.1.2080: UDP, length 42      router -> client: the ARP reply
    IP 127.0.0.1.2080 > 127.0.0.1.9080: UDP, length 62      client -> router: the SYN
    IP 127.0.0.1.9050 > 127.0.0.1.2050: UDP, length 42      router -> server: ARP request
    IP 127.0.0.1.2050 > 127.0.0.1.9050: UDP, length 42      server -> router: ARP reply
    IP 127.0.0.1.9050 > 127.0.0.1.2050: UDP, length 62      router -> server: the SYN

The UDP lengths are whole Ethernet frames: 42 = 14 (Ethernet header) + 28 (ARP), and
62 = 14 + 20 (IP) + 20 (TCP) + 8 (TCP options: MSS and window scale).

## Try it: two routers with a next hop

Put a second router between the two, joined by a link `mid` (10.0.0.0/8). Each router reaches
the far network through the other one:

     client 80.6.5.4 --ucla-- [80.0.0.1  R1  10.0.0.1] --mid-- [10.0.0.2  R2  50.0.0.1] --stanford-- server 50.9.8.7
        UDP 2080          9080              9100       9200              9050            2050

Four terminals:

    build/fun_router interface:ucla:80.0.0.1:9080:127.0.0.1:2080 interface:mid:10.0.0.1:9100:127.0.0.1:9200 \
                     route:80.0.0.0:8:ucla route:10.0.0.0:8:mid route:50.0.0.0:8:mid:10.0.0.2
    build/fun_router interface:stanford:50.0.0.1:9050:127.0.0.1:2050 interface:mid:10.0.0.2:9200:127.0.0.1:9100 \
                     route:50.0.0.0:8:stanford route:10.0.0.0:8:mid route:80.0.0.0:8:mid:10.0.0.1
    build/tcp_eth_udp server 2050 50.0.0.1 50.9.8.7:80
    build/tcp_eth_udp client 2080 127.0.0.1:9080 80.0.0.1 80.6.5.4 50.9.8.7:80

(Tested: 100 KB each way arrived intact and both ends closed cleanly.)

In R2's log you can see what the next hop changes:

    ... src=02:00:00:65:aa:d6 type=ARP REQUEST sender=02:00:00:65:aa:d6/10.0.0.1 target=00:00:00:00:00:00/10.0.0.2
    ... src=02:00:00:65:aa:d6 type=IPv4 src=80.6.5.4 dst=50.9.8.7 ttl=127 len=48

* R1 ARPs for its next hop **10.0.0.2**, not for 50.9.8.7.
* The SYN reaches R2 from R1's MAC with **TTL 127** (R1 took one off); R2 sends it on with 126.

Try breaking it: remove `route:50.0.0.0:8:mid:10.0.0.2` from R1. The client's SYN and its
retransmissions reach R1 and stop there (no route); R2 receives nothing, and the connection
never opens.

## Tests

**Unit tests** -- [`build/tests/test_network`](../tests/test_network.c) (no network at all)

| Test case | Checks |
|---|---|
| `router_longest_prefix_match` | With a default route, 10/8 and 10.1/16: 10.5.5.5 goes direct on 10/8's interface, 10.1.2.3 goes to 10.1/16's next hop (longest prefix wins), 8.8.8.8 to the default; a TTL-1 datagram is dropped and a forwarded one has TTL 63 (from 64) |
| `router_drops_broadcast_and_multicast` | 255.255.255.255 and multicast (239.1.2.3) are never forwarded, while a unicast datagram is |

**The whole network** -- `make check-router` ([`router_t.sh`](../tests/router_t.sh), no root)

Starts the router and both ends as in [the example](#a-complete-example), sends 100 KB of
random data each way, and checks that

* both directions arrive byte for byte (`cmp`),
* both ends report `TCP connection finished cleanly`,
* the router saw ARP requests,

then prints how many IPv4 frames the router received, e.g. `router: PASSED (299 IPv4 frames routed)`.

## What it is not

* Not connected to the real Internet: the addresses are private to these programs.
* No ICMP errors from the router (see [TTL](#ttl-time-to-live)), no fragmentation, no
  multicast routing.
* One TCP connection per `tcp_eth_udp` process.
