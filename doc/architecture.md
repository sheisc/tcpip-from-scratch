# How it works

[Back to README](../README.md)

This page explains the core of the stack: the parts every program and protocol here builds on.

**On this page**

* [Two hosts on a virtual Ethernet segment](#two-hosts-on-a-virtual-ethernet-segment) --
  the kernel and our stack act like two computers on one LAN, joined by `tap144`
* [Three ways to put a packet on the network](#three-ways-to-put-a-packet-on-the-network) --
  our stack over TAP, a raw socket (`ip_raw`), or an ordinary socket (`tcp_native`)
* [The TAP device in code](#the-tap-device-in-code) --
  how a program attaches to `tap144` and reads and writes Ethernet frames
* [`tap_host`: the host layer](#tap_host-what-the-hosts-ip-layer-does) --
  choosing where each packet goes, answering ARP and ping, handing TCP and UDP up, and
  looping back packets to ourselves (`localhost`)
* [TCP](#tcp) -- sending, receiving, retransmission, flow control, congestion control, closing
* [UDP](#udp) -- the connectionless socket, and why applications must retry themselves
* [TCP vs UDP in this code](#tcp-vs-udp-in-this-code) -- the two side by side
* [Many connections at once: `tcp_mux`](#many-connections-at-once-tcp_mux) --
  how one program, such as the HTTP proxy, runs many TCP connections
* [The virtual Internet](#the-virtual-internet-ethernet-over-udp) --
  several processes forming a network, with Ethernet frames carried inside UDP

**Specific protocols and tools** have their own pages:
[ARP and RARP](arp-rarp.md), [ICMP and ping](icmp-ping.md),
[broadcast and multicast](broadcast-multicast.md), [tcpdump](tcpdump.md),
[HTTP proxy](http-proxy.md).

## Two hosts on a virtual Ethernet segment

The README says: *our stack and the kernel are two hosts on a virtual Ethernet segment, and they
find each other's MAC addresses with real ARP.* This section explains what that means.

### Two hosts

Inside one machine there are two separate TCP/IP stacks, and each behaves like an independent
computer:

| | The kernel | Our stack |
|---|---|---|
| What it is | Linux's own TCP/IP | our C program (`webget`, `ping`, `httpproxy`, ...) |
| IP address | 169.254.244.1 | 169.254.244.9 |
| MAC address | `ba:a3:64:fd:7c:fd` in the example below (fixed for `tap144`) | random, chosen when the program starts |

### A virtual Ethernet segment

An Ethernet segment is a piece of network where hosts reach each other directly, like computers
plugged into the same switch.

Here there is no cable: the TAP device `tap144` plays its part.

* An Ethernet frame our program `write()`s to the TAP device arrives at the kernel, as if it had
  come in through a network card.
* A frame the kernel sends out on `tap144` comes out of our program's `read()`.

So the two hosts exchange complete Ethernet frames, with source and destination MAC addresses,
exactly as two machines on a LAN would.

### Real ARP

To send an Ethernet frame you need the receiver's MAC address, but programs only know IP
addresses. ARP translates one into the other.

Neither side is told the other's MAC in advance; they ask, as on a real network. With
`TAP_DEBUG=1` you can watch our stack ask for the kernel's MAC:

    TAP out: dst=ff:ff:ff:ff:ff:ff ... ARP REQUEST ... target=00:00:00:00:00:00/169.254.244.1
    TAP in:  dst=4e:a1:... src=ba:a3:64:fd:7c:fd  ARP REPLY sender=ba:a3:64:fd:7c:fd/169.254.244.1

1. Our stack broadcasts to everyone on the segment: "Who has 169.254.244.1? Tell 169.254.244.9."
2. The kernel answers: "169.254.244.1 is at `ba:a3:64:fd:7c:fd`."

It also works the other way round: when the kernel needs to reach us, it sends its own ARP
request and our code answers. The result is in the kernel's ARP table while one of our programs
runs:

    $ ip neigh show dev tap144
    169.254.244.9 lladdr ee:2e:04:31:39:32 REACHABLE

"Real" means:

* **The kernel's side is Linux's ordinary ARP code**, the same that runs on any network card,
  so our implementation has to interoperate with it -- a real test of correctness.
* **With a TUN device** (what the original CS144 code uses for its Internet tests) there is no
  Ethernet and no ARP at all: TUN carries bare IP packets, and the kernel does the link layer
  itself.
* **In the CS144 checkpoint-7 setup**, ARP runs only between copies of our own code, inside UDP,
  never against a real Linux stack.

### What it looks like in `ip a`

On the test machine, `ip a` showed this (interface numbers and some addresses will differ on
yours):

    1: lo: <LOOPBACK,UP,LOWER_UP> mtu 65536 qdisc noqueue state UNKNOWN group default qlen 1000
        link/loopback 00:00:00:00:00:00 brd 00:00:00:00:00:00
        inet 127.0.0.1/8 scope host lo
           valid_lft forever preferred_lft forever
        inet6 ::1/128 scope host
           valid_lft forever preferred_lft forever
    4: tun144: <NO-CARRIER,POINTOPOINT,MULTICAST,NOARP,UP> mtu 1500 qdisc fq_codel state DOWN group default qlen 500
        link/none
        inet 169.254.144.1/24 scope global tun144
           valid_lft forever preferred_lft forever
        inet6 fe80::850a:e3a4:7af9:a5cb/64 scope link stable-privacy
           valid_lft forever preferred_lft forever
    6: tap144: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500 qdisc fq_codel state DOWN group default qlen 1000
        link/ether ba:a3:64:fd:7c:fd brd ff:ff:ff:ff:ff:ff
        inet 169.254.244.1/24 scope global tap144
           valid_lft forever preferred_lft forever
        inet6 fe80::b8a3:64ff:fefd:7cfd/64 scope link
           valid_lft forever preferred_lft forever
    11: br-rarp: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500 qdisc noqueue state DOWN group default qlen 1000
        link/ether fa:7b:df:4c:f2:5c brd ff:ff:ff:ff:ff:ff
        inet6 fe80::f87b:dfff:fe4c:f25c/64 scope link
           valid_lft forever preferred_lft forever
    12: tap-rarp-srv: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500 qdisc fq_codel master br-rarp state DOWN group default qlen 1000
        link/ether d6:fd:30:b5:79:03 brd ff:ff:ff:ff:ff:ff
        inet6 fe80::d4fd:30ff:feb5:7903/64 scope link
           valid_lft forever preferred_lft forever
    13: eth0@if14: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500 qdisc noqueue state UP group default qlen 1000
        link/ether 00:16:3e:11:88:59 brd ff:ff:ff:ff:ff:ff link-netnsid 0
        inet 10.132.36.2/24 metric 100 brd 10.132.36.255 scope global dynamic eth0
           valid_lft 2351sec preferred_lft 2351sec
        inet6 fd42:74b:2c37:1fd:216:3eff:fe11:8859/64 scope global mngtmpaddr noprefixroute
           valid_lft forever preferred_lft forever
        inet6 fe80::216:3eff:fe11:8859/64 scope link
           valid_lft forever preferred_lft forever
    14: tap-rarp-cli: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500 qdisc fq_codel master br-rarp state DOWN group default qlen 1000
        link/ether 8a:e3:8d:4e:84:a7 brd ff:ff:ff:ff:ff:ff
        inet6 fe80::88e3:8dff:fe4e:84a7/64 scope link
           valid_lft forever preferred_lft forever

What each interface is:

| Interface | Created by | What it is |
|---|---|---|
| `lo` | the system | loopback (127.0.0.1); the `make check-router` virtual network runs over it |
| `tun144` | CS144's `tun.sh` (not this project) | a **TUN** device for the original C++ labs; this project doesn't use it |
| `tap144` | `scripts/tap.sh start` | the **TAP** device: the kernel's side of our virtual Ethernet segment |
| `br-rarp` | `scripts/rarp_lab.sh start` | a Linux bridge (software Ethernet switch) for the RARP lab |
| `tap-rarp-srv`, `tap-rarp-cli` | `scripts/rarp_lab.sh start` | the bridge's two ports (`master br-rarp`), for `rarpd` and `rarp_client` |
| `eth0` | the container | the real network interface; the kernel NATs `tap144` traffic out through it |

`tun144` and `tap144` side by side show the difference between TUN and TAP:

| | `tun144` (TUN) | `tap144` (TAP) |
|---|---|---|
| Link layer | `link/none`: no MAC address at all | `link/ether ba:a3:64:fd:7c:fd`: a real MAC |
| Flags | `POINTOPOINT`, `NOARP`: a direct line to one peer, no ARP | `BROADCAST`, `MULTICAST`: an Ethernet segment, ARP works |
| A `read()` returns | an IP packet | an Ethernet frame |
| `ip -d link show` | `tun type tun` | `tun type tap` |

Both are made by the same kernel driver (`/dev/net/tun`), which is why the "TUN/TAP" name covers
both.

`NO-CARRIER` and `state DOWN` mean that no program has the device open: it is a cable with
nothing plugged into the other end. While one of our programs runs, the same line reads:

    6: tap144: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500 qdisc fq_codel state UP mode DEFAULT group default qlen 1000

and when it exits it goes back to `NO-CARRIER` / `DOWN`, and the kernel forgets our MAC
(`ip neigh show dev tap144` is empty again).

`br-rarp` and its ports have no IPv4 address on purpose: RARP works below IP.

## Three ways to put a packet on the network

| | Builds the IP header | Handles Ethernet and ARP | Example |
|---|---|---|---|
| Our stack, over TAP | our code | our code | `webget`, `ping`, `httpproxy` |
| A raw socket | our code | the kernel | `ip_raw` |
| An ordinary socket | the kernel | the kernel | `tcp_native`, `curl` |

`ip_raw` is the middle row. It builds an IPv4 + UDP datagram with this project's code
(`udp_wrap_in_ip`, `ipv4_datagram_serialize`) and sends it through
`socket(AF_INET, SOCK_RAW, IPPROTO_RAW)`, which means "my data already starts with an IP header".

    sudo build/ip_raw -x 127.0.0.1 9300 "hello from ip_raw"
    sent 45-byte IPv4 datagram: 127.0.0.1.48579 > 127.0.0.1.9300: UDP, length 17 (id 19792, ttl 64)
    	0x0000:  4500 002d 4d50 4000 4011 ef6d 7f00 0001
    	0x0010:  7f00 0001 bdc3 2454 0019 8ba5 6865 6c6c
    	0x0020:  6f20 6672 6f6d 2069 705f 7261 77

The kernel routes the datagram and does ARP and Ethernet, but leaves it almost untouched. From
`raw(7)`, the fields it changes:

| IP header field | Changed by the kernel |
|---|---|
| checksum | always filled in |
| source address | filled in when zero |
| packet ID | filled in when zero |
| total length | always filled in |

`ip_raw` sets all four itself, correctly, so the datagram on the wire is exactly the one it built
(`make check-raw` checks this byte for byte).

By default the source address is the one the kernel would use for that destination (found by
"connecting" a UDP socket, which sends nothing). A raw socket could claim any address; `-s`
overrides it, so use it only on networks you control.

Raw sockets need `CAP_NET_RAW`: run `ip_raw` with sudo.

**Tests** -- `make check-raw`

| Check | Shows |
|---|---|
| `kernel UDP socket received our datagram` | `nc -u -l 127.0.0.1 9300` gets the message: the kernel accepted our IP and UDP checksums |
| `bytes on the wire identical to the bytes we built` | our `tcpdump -x` on `lo` shows exactly the bytes `ip_raw -x` printed |
| `kernel routed it through tap144 to our stack` | sent to 169.254.244.9, it leaves the kernel through tap144 and `udpcast recv` on our stack receives it |

## The TAP device in code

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

**Receiving** (`tap_host_receive`, once per readable frame, or per looped-back datagram; see
[Loopback](#loopback-packets-to-ourselves)):

    read() one frame
    nic_recv_frame:  dst MAC is ours or broadcast?            no -> drop
                     ARP?  learn sender IP -> MAC, release queued datagrams,
                           reply if it asks for our IP
                     IPv4? parse (header checksum) and queue
    for each queued datagram:
                     to or from 127.0.0.0/8?                  -> drop (loopback never comes from a link)
                     not for our IP?                          -> drop (we are not a router)
                     ICMP echo request?                       -> send echo reply (ping)
                     TCP or UDP?                              -> return it to the caller
                     anything else (IPv6 frames, ...)         -> ignored

ARP and ping are answered inside this function, so they work whenever an app is running
its event loop (TCP), waiting in `recvfrom` (UDP) or waiting for echo replies (`ping`).

### Loopback: packets to ourselves

On Linux, `ping localhost` never touches a network card: the kernel sends it over `lo`, its
loopback interface, and answers it itself. Our stack does the same.

`tap_host_send` checks the destination first. A datagram to **127.0.0.0/8** or to **our own
IP** (169.254.244.9) goes onto a small queue (64 datagrams) instead of the link: no ARP, no
Ethernet frame, nothing on `tap144`. `tap_host_receive` takes from that queue before reading
the TAP fd, and handles a looped datagram like one from the wire: a ping is answered (and the
reply loops back too), TCP and UDP go up to the caller.

What follows Linux:

| Behaviour | Linux | Our stack |
|---|---|---|
| `ping localhost`, `ping 127.5.5.5` | answered, source 127.0.0.1 | the same (`tap_host_source_for()` picks 127.0.0.1 for any 127/8 destination) |
| `ping` our own IP | answered locally, nothing on the wire | the same |
| TCP connect to a closed port on 127.0.0.1 | refused at once (RST) | the same: `tcp_mux` and `tap_adapter` both send an RST |
| A packet *from the link* to or from 127/8 | dropped ("martian") | dropped |
| Queue full | dropped | dropped (counted in `loopback_dropped`) |

One difference comes from the design, not the code. On Linux, every program shares one
`localhost`. Here **each program is its own host**, so `127.0.0.1` reaches only the program
itself: a `tcp_ipv4 -l` server in one terminal can't be reached from a client in another.
Loopback TCP works inside one `tcp_mux` program (a server and a client on 127.0.0.1); a
one-connection `tcp_ipv4` to 127.0.0.1 is simply refused.

Because looped datagrams never touch the fd, `poll()` can't see them. So every event loop
(`ping`, `udp_socket`, `tcp_socket`, `tcp_mux`) asks `tap_host_pending()` first and doesn't
block while the queue has work. With `TAP_DEBUG=1`, each one prints a `LOOP:` line.

**Opening the device** (`tap_open`) also waits, up to 2 s, until the kernel reports the link up
(and, for a bridge port, forwarding).

Without that wait, the first frame written right after attaching was lost in about 1 of 3 runs
on the RARP bridge (7 of 20; 0 of 20 with it).

## TCP

**The pieces.** A connection endpoint is a `tcp_peer` = a `tcp_sender` + a `tcp_receiver`.

Each owns a `byte_stream` (256 KiB by default): the sender reads the app's outbound bytes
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
`byte_stream` -- up to 256 KiB, or at most 65 535 bytes if the peer doesn't do window scaling
(see "TCP options" below).

If the app stops reading, the window shrinks to 0 and the sender stops; reading opens it again.

Flow control protects the **receiver**. Congestion control, below, protects the **network**.

**Congestion control** (RFC 5681, "Reno"). The sender also keeps a congestion window, `cwnd`,
and never has more than min(receiver window, `cwnd`) in flight (`tcp_sender_window()`).

| Event | Reaction |
|---|---|
| Connection start | `cwnd` = 10 segments (RFC 6928, as Linux); `ssthresh` = unlimited |
| New data acknowledged, `cwnd` < `ssthresh` | **slow start**: `cwnd` += 1 segment per ACK, so it doubles every round trip |
| New data acknowledged, `cwnd` >= `ssthresh` | **congestion avoidance**: `cwnd` += MSS x MSS / `cwnd` per ACK, about 1 segment per round trip |
| 3 duplicate ACKs | **fast retransmit** of the missing segment at once (no waiting for the timer); `ssthresh` = flight / 2; **fast recovery**: `cwnd` = `ssthresh` + 3 segments |
| Each further duplicate ACK in recovery | `cwnd` += 1 segment (a segment has left the network) |
| New data acknowledged in recovery | leave recovery: `cwnd` = `ssthresh` |
| Retransmission timeout | `ssthresh` = flight / 2 (only on the first timeout of that segment); `cwnd` = 1 segment |
| Timeout while probing a zero window | nothing: that is the receiver, not congestion |

A duplicate ACK is an ACK that repeats the last ackno while data is outstanding, in a segment
that carries no data and doesn't change the window (RFC 5681). Only `tcp_peer` knows whether
the segment carried data, so it passes that to `tcp_sender_receive_ack()`.

A fast retransmit is decided in `receive()` but sent by the next `push()`, which `tcp_peer`
calls right after every received segment.

`tcp_config.no_congestion_control = true` turns it off (the sender then fills the receiver's
window), which `test_congestion` uses to compare.

On a simulated bottleneck link (one segment every 2 ms, a queue of 8 segments, 20 ms each way),
sending 300 KB:

| | Dropped at the bottleneck | Segments sent | Time |
|---|---|---|---|
| Congestion control on | 17 | 319 | 5.2 s |
| Congestion control off | 164 | 381 | 41.4 s |

Without it the sender pushes a whole receiver window (256 KiB) into an 8-segment queue, again and again, and
spends most of its time waiting for retransmission timeouts.

With it, the sender finds the link's capacity and repairs most losses with fast retransmit.

The price: a loss-based congestion control treats *every* loss as congestion. On a link that
drops packets at random, regardless of load (like `test_tcp_end_to_end`'s lossy links), it
halves its window for nothing and so slows down.

**Sequence numbers.** On the wire they are 32 bits and start at a random ISN; inside, every
position is a 64-bit absolute number (SYN = 0, first byte = 1).

`wrap32()` / `unwrap32()` convert, choosing the 64-bit value closest to what we expect next
([step by step](wrap32.md)).

**Closing.** `tcp_socket_shutdown_write()` closes the outbound stream; the sender sends FIN
once all data is out.

A peer stays active until both streams are finished and everything is acknowledged.

The side whose inbound stream ended *last* also lingers for 10 x RTO after the last segment it
received, so it can re-ACK a retransmitted FIN if its final ACK was lost.

**TCP options** (in SYN segments only, `tcp_peer.c` and `tcp_segment.c`):

| Option | What we send | What we do with the peer's |
|---|---|---|
| **MSS** (maximum segment size, RFC 9293) | 1460 = Ethernet MTU 1500 - 20 (IP) - 20 (TCP) | our segments carry at most that much (capped at 1460); without the option, 536 |
| **Window scale** (RFC 7323) | the smallest shift that fits our buffer: 3 for 256 KiB | scale its windows up by its shift |

Window scaling exists because the window field in the TCP header has 16 bits, so without it no
more than 65 535 bytes can be in flight. At a 340 ms round trip that limits a connection to
about 190 KB/s, whatever the link speed.

The rules (RFC 7323):

* It is on only if **both** SYNs carry the option. The connecting side always offers it; the
  listening side answers with it only if the connecting side offered it.
* The window in a SYN is never scaled.
* After the handshake, every window on the wire is `window >> shift`; the receiver of it
  computes `wire value << shift`.

`tcp_config.no_window_scaling` turns it off. Options we don't use (SACK, timestamps) are
skipped when parsing, so we never offer them and peers don't use them.

On the wire, against a real server:

    IP 169.254.244.9.29710 > 171.64.65.14.80: Flags [S], seq 252959273, win 65535, options [mss 1460,nop,wscale 3], length 0
    IP 171.64.65.14.80 > 169.254.244.9.29710: Flags [S.], seq 1210926050, ack 252959274, win 64240, options [mss 1460,nop,wscale 10], length 0
    IP 169.254.244.9.29710 > 171.64.65.14.80: Flags [.], ack 1, win 32768, length 0

`win 32768` in the last line means 32768 << 3 = 262 144 bytes: our whole buffer.

Through the HTTP proxy this raised a 1.8 MB download from about 172-187 KB/s to 435-480 KB/s
(the kernel's own TCP got 390-630 KB/s from the same mirror at the same time).

**Not implemented:** RTT measurement (the RTO only doubles and resets), SACK and timestamps,
NewReno's handling of several losses in one window, delayed ACKs, and explicit states like
TIME_WAIT.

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
| State per connection | sender + receiver + two 256 KiB streams + retransmission queue | a local port |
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

More detail, a packet followed hop by hop and a two-router network: [The virtual Internet](virtual-internet.md).
