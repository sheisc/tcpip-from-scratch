<p align="center">
  <img src="doc/logo.png" alt="CAT logo" width="400">
</p>

# CAT: Compact AI-Generated TCP/IP Stack from Scratch

## Learn from AI. Grow with AI.

A userspace TCP/IP stack written from scratch in plain C11, for learning how networking works at every
layer: end to end between hosts (TCP, UDP) and hop by hop on each link (Ethernet, ARP, routing).

Its design follows the [Stanford CS144](https://cs144.github.io/) lab project (called *Minnow* in earlier offerings and
[imp](https://github.com/cs144/imp) in the 2026 version this code follows; see [Credits](#credits)).

It talks to the Linux kernel through [a **TAP device**](doc/kernel-side.md), so every packet is a complete
**Ethernet frame**.

Our stack and the kernel are two hosts on a virtual Ethernet segment, and they find each
other's MAC addresses with **real ARP**
([what this means](doc/architecture.md#two-hosts-on-a-virtual-ethernet-segment)).

It can also:

* ping the Internet, and answer pings
* send and receive IP broadcast and multicast (with IGMPv2)
* run RARP (MAC -> IP) over a real software Ethernet switch

It includes its own `tcpdump`, built on the same parsers, whose output matches the real one.

An HTTP proxy lets `apt update`, `curl` and `chrome` run over our TCP.

> **New to networking?** Start with the [Networking background tutorial](doc/networking-background-tutorial.md):
> hubs, bridges, switches, routers and gateways; collision and broadcast domains; ARP; VLANs;
> and the full journey of a packet from your PC to a website.

> **AI assistance:** this repository was created with the assistance of **Claude Opus 5.5**
> (Anthropic), which wrote most of the code, tests and documentation under the direction and
> review of the author. See [AI assistance](#ai-assistance).

## Architecture Overview

### Protocol stack layers

```
┌──────────────────────────────────────────────────────────────────────┐
│ Applications (apps/): each one exercises a part of our stack         │
│ Test TCP:  webget       fetch a web page (HTTP GET)                  │
│            tcp_ipv4     netcat-like: stdin <-> one TCP connection    │
│            httpproxy    HTTP proxy for curl/apt; many connections    │
│            tcp_eth_udp  TCP over the virtual Internet (no TAP)       │
│ Test UDP:  dnsget       look up a hostname with DNS                  │
│            udpcast      send/receive UDP broadcast and multicast     │
│ Test ICMP: ping         echo requests, reported like the system ping │
│            traceroute   TTL-limited probes; routers answer with ICMP │
│ Test RARP: rarpd        server: tells known MACs their IP            │
│            rarp_client  client: asks "what is my IP?"                │
└───────────────────────────────────┬──────────────────────────────────┘
                                    │
┌───────────────────────────────────┴──────────────────────────────────┐
│ Glue: socket API + poll() event loop                                 │
│ tcp_socket: one connection per process, over a tcp_adapter           │
│             (tap_adapter; eth_udp_adapter for the virtual Internet)  │
│ tcp_mux:    many connections on one tap_host (used by httpproxy)     │
│ udp_socket: send/receive datagrams; join multicast groups            │
└───────────────────────────────────┬──────────────────────────────────┘
                                    │
┌───────────────────────────────────┴──────────────────────────────────┐
│ Transport                                                            │
│ TCP: tcp_peer = tcp_sender + tcp_receiver                            │
│      byte_stream, reassembler, wrap32 (32-bit sequence numbers)      │
│ UDP: udp (header + checksum)                                         │
└───────────────────────────────────┬──────────────────────────────────┘
                                    │
┌───────────────────────────────────┴──────────────────────────────────┐
│ Network (IPv4)                                                       │
│ formats:  ipv4 (unicast, broadcast, multicast), icmp (echo),         │
│           igmp (IGMPv2), tcp_segment + tcp_over_ip (TCP <-> IPv4)    │
│ tap_host: the host's IP logic: next hop (subnet or gateway),         │
│           answer ping, IGMP membership, deliver datagrams for us,    │
│           loop back 127.0.0.0/8 and our own IP,                      │
│           broadcast/multicast: sent to their fixed MAC (no ARP)      │
└───────────────────────────────────┬──────────────────────────────────┘
                                    │
┌───────────────────────────────────┴──────────────────────────────────┐
│ Link: network_interface (Ethernet + ARP)                             │
│ ethernet: frame header        rarp: RARP packets (RFC 903)           │
│ ARP: answer requests, learn mappings (cached 30 s),                  │
│      queue datagrams while a request is pending (5 s)                │
│ sends to the MAC from ARP, or one given by tap_host                  │
└───────────────────────────────────┬──────────────────────────────────┘
                                    │
┌───────────────────────────────────┴──────────────────────────────────┐
│ TAP fd: /dev/net/tun, IFF_TAP (one read/write = one Ethernet frame)  │
└───────────────────────────────────┬──────────────────────────────────┘
                                    │  Ethernet frames
┌───────────────────────────────────┴──────────────────────────────────┐
│ Linux kernel side: tap144 169.254.244.1/24 (scripts/tap.sh start)    │
│ an Ethernet host on the segment + our default router (ip_forward=1)  │
│ NAT: CONNMARK traffic from 169.254.244.0/24, MASQUERADE marked conns │
│ out through the kernel's default route -> Internet                   │
└──────────────────────────────────────────────────────────────────────┘
```

What the kernel side does with our frames (tap144, `ip_forward`, CONNMARK + MASQUERADE, the
default route): see [The kernel side: tap144, forwarding and NAT](doc/kernel-side.md).

### Support tools

```
┌──────────────────────────────────────────────────────────┐
│ tcpdump (apps/tcpdump.c), shares the stack's parsers     │
│ capture with AF_PACKET, or read a pcap file (pcap)       │
│ dissect: Ethernet/ARP/RARP/IPv4/ICMP/IGMP/TCP/UDP/DNS    │
│ filter:  tcpdump-style expressions                       │
│ output matches the real tcpdump (make check-tcpdump)     │
└──────────────────────────────────────────────────────────┘

┌──────────────────────────────────────────────────────────┐
│ Utilities                                                │
│ bytes:   growable heap byte buffer                       │
│ wire:    big-endian readers/writers, Internet checksum   │
│ util:    shared helpers (die, ...)                       │
│ address: name and port lookup (getaddrinfo)              │
└──────────────────────────────────────────────────────────┘
```

### Virtual Internet (no TAP)

```
Each process carries Ethernet frames in kernel UDP datagrams (e.g. on 127.0.0.1):

┌────────────────┐           ┌────────────────┐           ┌────────────────┐
│ tcp_eth_udp    │           │ fun_router     │           │ tcp_eth_udp    │
│ client         │  <-UDP->  │ router +       │  <-UDP->  │ server         │
│ full stack     │           │ one NIC/iface  │           │ full stack     │
└────────────────┘           └────────────────┘           └────────────────┘

fun_router: per interface one network_interface + one UDP socket;
router_route() picks the longest matching prefix and decrements the TTL.
```

How this works, step by step, with a two-router example: [The virtual Internet](doc/virtual-internet.md).

### Real-world TAP integration

```
┌──────────────────────────────────────────────────────┐
│ our stack: 169.254.244.9/24, gateway 169.254.244.1   │
│ webget, ping, httpproxy, ...                         │
└───────────────────────────┬──────────────────────────┘
                            │  Ethernet frames over the TAP fd (real ARP)
┌───────────────────────────┴──────────────────────────┐
│ kernel side: tap144 169.254.244.1/24                 │
│ Ethernet host + default router (ip_forward=1)        │
└───────────────────────────┬──────────────────────────┘
                            │
┌───────────────────────────┴──────────────────────────┐
│ NAT: CONNMARK 169.254.244.0/24, MASQUERADE marked    │
│ out through the kernel's default route -> Internet   │
└──────────────────────────────────────────────────────┘

curl/apt/chrome reach the Internet through our TCP by using httpproxy as their
HTTP proxy: kernel TCP -> tap144 -> httpproxy (tcp_mux) -> our TCP -> Internet.
```

| Layer | What | Files |
|---|---|---|
| Transport | TCP: reliable byte stream, reassembly, sequence numbers, receiver, sender (retransmission, flow control, Reno congestion control), MSS and window scaling, the full peer | [`byte_stream`](src/byte_stream.c) [`reassembler`](src/reassembler.c) [`wrap32`](src/wrap32.c) [`tcp_receiver`](src/tcp_receiver.c) [`tcp_sender`](src/tcp_sender.c) [`tcp_peer`](src/tcp_peer.c) |
| Transport | UDP: header, checksum, a socket; DNS lookups as a demo | [`udp`](src/udp.c) [`udp_socket`](src/udp_socket.c) [`dns`](src/dns.c) |
| Network | IPv4 (unicast, broadcast, multicast), TCP/UDP-in-IP wrapping, ICMP echo (requests and replies), IGMPv2, a router with longest-prefix match | [`ipv4`](src/ipv4.c) [`tcp_segment`](src/tcp_segment.c) [`tcp_over_ip`](src/tcp_over_ip.c) [`icmp`](src/icmp.c) [`igmp`](src/igmp.c) [`router`](src/router.c) |
| Link | Ethernet frames, ARP, a network interface with an ARP cache; RARP (RFC 903) | [`ethernet`](src/ethernet.c) [`network_interface`](src/network_interface.c) [`rarp`](src/rarp.c) |
| Host | one TAP port: next-hop choice, broadcast/multicast delivery, group membership, ARP/ping/IGMP handling, handing TCP/UDP/ICMP up | [`tap_host`](src/tap_host.c) [`tap_adapter`](src/tap_adapter.c) |
| Glue | single-threaded TCP socket API + event loop; many connections at once on one address | [`tcp_socket`](src/tcp_socket.c) [`tcp_mux`](src/tcp_mux.c) |
| Tools | a tcpdump: capture (AF_PACKET), decode, filter, pcap files | [`pcap`](src/pcap.c) [`dissect`](src/dissect.c) [`filter`](src/filter.c) |

There is also a second, kernel-independent "wire" for building virtual Internets out of several
processes: Ethernet frames carried inside ordinary UDP datagrams ([`tcp_eth_udp`](src/eth_udp_adapter.c), [`fun_router`](apps/fun_router.c)),
as in CS144 checkpoint 7.

## Quick start

> **Tested only on Ubuntu.**
>
> Everything here was built and tested on:
>
> * Ubuntu 24.04.4 LTS, x86_64
> * Linux 7.0.0, GCC 13.3.0, GNU Make 4.3
> * inside a container with `NET_ADMIN` and `/dev/net/tun`
>
> Other distributions, versions and architectures have not been tried.
>
> The code uses Linux-only interfaces: the TUN/TAP driver (in TAP mode) and `AF_PACKET`.
>
> Some notes are Ubuntu-specific, such as the AppArmor profile for `tcpdump` in
> [Troubleshooting](doc/troubleshooting.md).

Install what the build and the tests need (Ubuntu):

    sudo apt update
    sudo apt install build-essential iproute2 iptables python3 curl tcpdump netcat-openbsd iputils-ping

| Package | Used for |
|---|---|
| `build-essential` | `cc`, `make`, `ar`, and the C library and Linux headers (`libc6-dev`, `linux-libc-dev`) |
| `iproute2` | `ip` and `bridge`: creating `tap144` and the RARP bridge (`scripts/*.sh`) |
| `iptables` | the NAT rules that let `tap144` reach the Internet (`scripts/tap.sh`) |
| `python3` | the kernel-side sockets in `make check-cast` |
| `curl` | `make check-proxy` and the HTTP proxy examples |
| `tcpdump` | `make check-tcpdump`: our tcpdump is compared with the real one |
| `netcat-openbsd` | `nc`, in `make check-proxy` and the manual experiments |
| `iputils-ping` | the kernel's `ping`, in `make check-tap` and `make check-cast` |

Only `build-essential` is needed to build and run `make check`; the rest is for the live tests.

To reformat the code after editing it, you also need `clang-format-21` from apt.llvm.org (see
[Code style](doc/testing.md#code-style)).

The live tests also need `sudo`, and a kernel with the TUN/TAP driver (`/dev/net/tun`, used in
TAP mode) and bridge support; in a container that means
`--cap-add=NET_ADMIN --device /dev/net/tun`.

Then:

    make                          # build everything into build/
    make check                    # unit tests (no root, no network)
    scripts/tap.sh start          # once per boot: create tap144 (asks for sudo; safe to repeat)
    make check-tap                # real kernel + real Internet over tap144
    scripts/rarp_lab.sh start     # once per boot, only for make check-rarp (asks for sudo)
    build/webget cs144.keithw.org /hello
    build/ping -c 3 www.google.com  # ICMP from our stack, through tap144
    build/traceroute 8.8.8.8        # the routers on the way (-U: UDP probes)
    build/udpcast send 169.254.244.255 hello   # a UDP broadcast on tap144
    sudo build/tcpdump -i tap144 -n            # watch it all (our own tcpdump)
    build/httpproxy &                          # then: sudo apt -o Acquire::http::Proxy=http://169.254.244.9:3128/ update

## Debug it in VS Code

The directory `.vscode` contains the files used for debugging in VS Code.

<p align="center">
  <img src="doc/debug-in-vs-code.png" alt="Debugging in VS Code" width="1024">
</p>

### Removing tap144

When you're done, remove the device and its NAT rules:

    scripts/tap.sh stop               # asks for sudo; safe to run more than once
    scripts/tap.sh status             # "tap144: not present"
    scripts/rarp_lab.sh stop          # the RARP lab's bridge and ports, if you created them

Stop the programs using it first (`webget`, `tcp_ipv4`, `httpproxy`, ...). While one still has
the device open, `stop` refuses and changes nothing:

    tap144: in use by a program -- stop it first (see doc/troubleshooting.md to find which)

`stop` removes exactly what `start` added: the `tap144` device and its two NAT rules. It leaves
IP forwarding (`/proc/sys/net/ipv4/ip_forward`) switched on, because other software on the
machine may rely on it; turn it off yourself with `sudo sysctl net.ipv4.ip_forward=0` if you
know nothing else needs it.

`tap144` and the RARP lab are not persistent: both are also gone after a reboot. A live test
then stops with `tap144 is missing: run 'scripts/tap.sh start' first`; run the two `start`
commands above again. To run every test at once, see
[Everything at once](doc/testing.md#6-everything-at-once).

## Documentation

| Page | What's in it |
|---|---|
| [Networking background](doc/networking-background-tutorial.md) | a primer for beginners: network devices and the OSI layer each works at, collision vs broadcast domains, how switches learn, ports and uplinks, ARP, VLANs, a packet's journey from a PC to a website |
| [Building and testing](doc/testing.md) | `make`, the unit tests, the live tests (`make check-*`), manual experiments |
| [How it works](doc/architecture.md) | two hosts on a virtual Ethernet segment, three ways to send a packet (TAP, raw socket, ordinary socket), the host layer, TCP, UDP, many connections at once, the virtual Internet |
| [TCP sequence numbers](doc/wrap32.md) | 32-bit wire seqnos vs 64-bit absolute positions, `wrap32`/`unwrap32` step by step, and what `test_wrap32` checks |
| [The kernel side](doc/kernel-side.md) | tap144 as Ethernet host and default router, `ip_forward`, NAT with CONNMARK + MASQUERADE, one ping end to end |
| [The virtual Internet](doc/virtual-internet.md) | several programs forming a network with Ethernet carried in UDP; `fun_router`, longest prefix match, TTL, next hop; one packet hop by hop; two routers |
| [ARP and RARP](doc/arp-rarp.md) | a real ARP exchange step by step; RARP server and client; their tests |
| [ICMP and ping](doc/icmp-ping.md) | answering and sending pings; tests |
| [Broadcast and multicast](doc/broadcast-multicast.md) | IP broadcast, multicast, IGMPv2, `udpcast`; tests |
| [tcpdump](doc/tcpdump.md) | using `build/tcpdump`, how capturing works, comparison with the real tcpdump |
| [HTTP proxy](doc/http-proxy.md) | `apt update`, `curl` and Chrome over our TCP; how HTTPS goes through it |
| [File guide](doc/files.md) | every file and what it is for |
| [Troubleshooting](doc/troubleshooting.md) | common errors and fixes |
| [Relation to CS144](doc/cs144.md) | how this differs from the C++ lab code |

## Credits

The design follows Stanford's **CS144: Introduction to Computer Networking** and its lab project
by Keith Winstein and the CS144 staff:

* ByteStream, Reassembler, Wrap32, TCPReceiver, TCPSender, TCPPeer, NetworkInterface, Router
* the checkpoint-7 `tcp_eth_udp` / `fun_router` virtual network

The lab project is called *Minnow* in earlier offerings and *imp* in the 2026 version this code
follows (`github.com/CS144/imp`, where the TCP socket is `TCPImpSocket`; earlier versions had
`TCPMinnowSocket`).

This repository is an independent C rewrite and extension: it contains no CS144 source files.

`scripts/tap.sh` began as an adaptation of CS144's `scripts/tun.sh` (the `ip tuntap` and
`iptables` NAT commands) and has since been rewritten for TAP; the CS144 repositories carry no
license file, so if you redistribute this project, check that script yourself.

### AI assistance

This repository was created with the assistance of **Claude Opus 5.5**, Anthropic's AI model,
used as a coding agent.

It wrote most of the source code, tests, scripts and documentation, working step by step under
the author's direction: the author chose what to build, asked the questions, and reviewed and
committed the results.

Behaviour was checked by running the tests described in [Building and testing](doc/testing.md)
-- including comparisons with the system `tcpdump` and real traffic such as `apt update` --
rather than taken on trust; as with any code, review it before relying on it.

## License

This program is free software; you can redistribute it and/or modify it under the terms of the
GNU General Public License **version 2 only** (GPL-2.0-only), the license of the Linux kernel,
as published by the Free Software Foundation.

It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even
the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See [LICENSE](LICENSE) for the full text.

Every source file starts with an `SPDX-License-Identifier: GPL-2.0-only` line, as in the
kernel.
