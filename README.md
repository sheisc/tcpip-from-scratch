<p align="center">
  <img src="doc/logo.svg" alt="AT logo" width="160">
</p>

# AT: AI-generated TCP/IP from Scratch

## Learn from AI. Grow with AI.

A userspace TCP/IP stack written from scratch in plain C11, for learning how networking works at every
layer: end to end between hosts (TCP, UDP) and hop by hop on each link (Ethernet, ARP, routing).

Its design follows the [Stanford CS144](https://cs144.github.io/) lab project (called *Minnow* in earlier offerings and
*imp* in the 2026 version this code follows; see [Credits](#credits)).

It talks to the Linux kernel through a **TAP device**, so every packet is a complete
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

> **AI assistance:** this repository was created with the assistance of **Claude Opus 5.5**
> (Anthropic), which wrote most of the code, tests and documentation under the direction and
> review of the author. See [AI assistance](#ai-assistance).

    our app
      | TCP (tcp_peer: sender + receiver)        or  UDP (udp_socket)
      | IPv4: unicast, broadcast, multicast       + ICMP echo (sends and answers ping), IGMPv2
      | Ethernet + ARP (network_interface)        + RARP (rarpd, rarp_client)
      | tap_host: next hop, demultiplexing
    TAP fd (/dev/net/tun, IFF_TAP)
    ----------------------------------------------- kernel
    tap144 169.254.244.1 (an Ethernet host + our default router) -> NAT -> Internet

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
    build/udpcast send 169.254.244.255 hello   # a UDP broadcast on tap144
    sudo build/tcpdump -i tap144 -n            # watch it all (our own tcpdump)
    build/httpproxy &                          # then: sudo apt -o Acquire::http::Proxy=http://169.254.244.9:3128/ update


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
| [Building and testing](doc/testing.md) | `make`, the unit tests, the live tests (`make check-*`), manual experiments |
| [How it works](doc/architecture.md) | two hosts on a virtual Ethernet segment, three ways to send a packet (TAP, raw socket, ordinary socket), the host layer, TCP, UDP, many connections at once, the virtual Internet |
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
