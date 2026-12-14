# File guide

Every file in the repository and what it is for. Within each group the files are listed bottom-up, which is also a good reading order. [Back to README](../README.md)

Listed bottom-up within each group, which is also a good reading order.

## `src/` — basic helpers

| File | Purpose |
|---|---|
| [`util.c`](../src/util.c)/[`.h`](../src/util.h) | `die()`, allocation wrappers that exit on failure, `timestamp_ms()`, `random_u32()`, `ip_to_string()`, `MIN`/`MAX` |
| [`bytes.c`](../src/bytes.c)/[`.h`](../src/bytes.h) | `bytes`: a growable heap buffer (the C stand-in for `std::string`); used for every payload |
| [`wire.c`](../src/wire.c)/[`.h`](../src/wire.h) | Reading/writing big-endian integers (`parser`, `put_u16`, ...) and the Internet checksum (RFC 1071) |

## `src/` — TCP

| File | Purpose |
|---|---|
| [`byte_stream.c`](../src/byte_stream.c)/[`.h`](../src/byte_stream.h) | Fixed-capacity ring buffer with a writer side (push/close) and a reader side (peek/pop); the capacity is what flow control is built on |
| [`reassembler.c`](../src/reassembler.c)/[`.h`](../src/reassembler.h) | Puts out-of-order, overlapping pieces back in order and writes them into a ByteStream |
| [`wrap32.c`](../src/wrap32.c)/[`.h`](../src/wrap32.h) | Converts 32-bit on-the-wire sequence numbers to 64-bit absolute positions and back |
| [`tcp_message.c`](../src/tcp_message.c)/[`.h`](../src/tcp_message.h) | The two halves of a segment: `tcp_sender_message` (seqno, SYN, payload, FIN, RST) and `tcp_receiver_message` (ackno, window, RST); `tcp_config`; TCP constants |
| [`tcp_receiver.c`](../src/tcp_receiver.c)/[`.h`](../src/tcp_receiver.h) | Turns incoming segments into stream bytes; computes the ackno and window to send back |
| [`tcp_sender.c`](../src/tcp_sender.c)/[`.h`](../src/tcp_sender.h) | Cuts the outbound stream into segments that fit min(receiver window, congestion window), keeps them until acknowledged, retransmits with exponential backoff; Reno congestion control (slow start, congestion avoidance, fast retransmit and recovery) |
| [`tcp_peer.c`](../src/tcp_peer.c)/[`.h`](../src/tcp_peer.h) | One TCP endpoint = sender + receiver: splits incoming segments between them, decides when to send an ACK, decides when the connection is over; negotiates MSS and window scaling in the SYNs, and scales windows |
| [`tcp_segment.c`](../src/tcp_segment.c)/[`.h`](../src/tcp_segment.h) | TCP header wire format: ports, flags, window, checksum, and the MSS and window-scale options in SYNs; converts between bytes and a `tcp_message` |
| [`tcp_over_ip.c`](../src/tcp_over_ip.c) | `tcp_wrap_in_ip()` / `tcp_unwrap_from_ip()`: TCP message ↔ IPv4 datagram, filtering by address and port, and how a listening server locks onto its first SYN |
| [`tcp_adapter.h`](../src/tcp_adapter.h) | The adapter interface (fd + read/write/tick/pending) and the four-tuple config, plus `tcp_make_reset()`, so the TCP socket doesn't care how packets travel |
| [`tcp_mux.c`](../src/tcp_mux.c)/[`.h`](../src/tcp_mux.h) | Many TCP connections over one `tap_host`: routes each segment by its four-tuple, listening ports that keep accepting, connect from a free port, non-blocking read/write, `mux_pump` (connection to connection without a buffer), window updates, RST for unknown connections, abort after 8 retransmissions |
| [`tcp_socket.c`](../src/tcp_socket.c)/[`.h`](../src/tcp_socket.h) | Single-threaded TCP socket API (connect, listen, read, write, close) and the `poll()` event loop that drives TCP; optional loss simulation |

## `src/` — UDP and ICMP

| File | Purpose |
|---|---|
| [`udp.c`](../src/udp.c)/[`.h`](../src/udp.h) | UDP header wire format: ports, length, checksum (with the IP pseudo-header; 0 = none); `udp_wrap_in_ip()` builds a complete IP+UDP packet |
| [`udp_socket.c`](../src/udp_socket.c)/[`.h`](../src/udp_socket.h) | UDP socket over a TAP device: `sendto()` sends one datagram (unicast, broadcast or multicast; multicast with TTL 1), `recvfrom()` waits (with a timeout) for one to our port and reports the address it was sent to; `join_group`/`leave_group`. No connection, no retransmission |
| [`dns.c`](../src/dns.c)/[`.h`](../src/dns.h) | Builds a DNS "A record" query and extracts the IPv4 addresses from a reply (handles name compression and CNAMEs) |
| [`igmp.c`](../src/igmp.c)/[`.h`](../src/igmp.h) | Multicast addressing (224.0.0.0/4, group -> `01:00:5e` MAC mapping) and IGMPv2 messages: membership report, leave, query |
| [`icmp.c`](../src/icmp.c)/[`.h`](../src/icmp.h) | ICMP echo: turns a valid echo request into a reply (so anyone can ping our stack), builds our own echo requests, and parses echo replies |

## `src/` — IP, Ethernet and the host

| File | Purpose |
|---|---|
| [`ipv4.c`](../src/ipv4.c)/[`.h`](../src/ipv4.h) | IPv4 header and datagram: parse (with checksum check), serialize, header checksum, the TCP/UDP pseudo-header checksum |
| [`ethernet.c`](../src/ethernet.c)/[`.h`](../src/ethernet.h) | Ethernet addresses and frames, ARP messages (parse/serialize), random MAC addresses, a one-line frame summary for debug output |
| [`rarp.c`](../src/rarp.c)/[`.h`](../src/rarp.h) | RARP (RFC 903, EtherType 0x8035): build a request, answer one from a MAC -> IP table, parse a reply; parse `aa:bb:..` MAC strings |
| [`network_interface.c`](../src/network_interface.c)/[`.h`](../src/network_interface.h) | IP ↔ Ethernet: ARP cache (30 s), ARP requests (once per 5 s), queuing datagrams until the reply arrives, answering ARP for our own IP; a receive filter (our MAC, broadcast, joined multicast MACs) and sending to a fixed MAC without ARP |
| [`tap_host.c`](../src/tap_host.c)/[`.h`](../src/tap_host.h) | Our host's connection to a TAP device: `tap_open()` attaches (`IFF_TAP`) and waits until the link is ready; classifies destinations (unicast / broadcast / multicast) and chooses the next hop or fixed MAC, keeps joined multicast groups and speaks IGMPv2, answers ARP and (unicast) ping, passes datagrams for us up, loops back datagrams to 127.0.0.0/8 or our own IP (like `lo`). `TAP_DEBUG=1` prints every frame |
| [`tap_adapter.c`](../src/tap_adapter.c) | The TCP adapter over a `tap_host`; answers an RST to looped-back segments no connection takes (a closed port on 127.0.0.1) |
| [`router.c`](../src/router.c)/[`.h`](../src/router.h) | Routing table, longest-prefix match, TTL decrement and checksum update, forwarding between interfaces; never forwards limited broadcast or multicast |
| [`eth_udp_adapter.c`](../src/eth_udp_adapter.c) | TCP adapter for the virtual Internet: Ethernet frames from a NetworkInterface, each sent inside a kernel UDP datagram |
| [`address.c`](../src/address.c)/[`.h`](../src/address.h) | Hostname/port lookup with `getaddrinfo()`; parses `"ip:port"` strings |

## `src/` — the tcpdump tool

| File | Purpose |
|---|---|
| [`pcap.c`](../src/pcap.c)/[`.h`](../src/pcap.h) | The classic pcap capture-file format: write (like `tcpdump -w`), read (both byte orders, micro- and nanosecond variants) |
| [`dissect.c`](../src/dissect.c)/[`.h`](../src/dissect.h) | Parse a captured frame into `packet_info` without rejecting anything (bad checksums, truncation), and print tcpdump's one-line summary: ARP/RARP, IPv4, TCP (flags, relative sequence numbers, options, HTTP first line), UDP, DNS, ICMP, IGMP, IPv6 (brief), unknown types as hex+ASCII; `-x`/`-xx` hex dumps |
| [`filter.c`](../src/filter.c)/[`.h`](../src/filter.h) | A subset of tcpdump's filter language: tokenizer, recursive-descent parser, evaluator |

## `apps/`

| File | Purpose |
|---|---|
| [`webget.c`](../apps/webget.c) | HTTP GET over our TCP through `tap144` |
| [`tcp_ipv4.c`](../apps/tcp_ipv4.c) | netcat-like client/server over our TCP through a TAP device; options for address, gateway, window, RTO and loss |
| [`ip_raw.c`](../apps/ip_raw.c) | Builds an IPv4 + UDP datagram with our code and sends it through a raw socket (`SOCK_RAW`, `IPPROTO_RAW`): the kernel routes it unchanged; needs sudo |
| [`tcp_native.c`](../apps/tcp_native.c) | The same netcat, but on the kernel's own TCP (ordinary sockets): the reference peer for `tcp_ipv4`, in either direction |
| [`dnsget.c`](../apps/dnsget.c) | DNS lookup over our UDP through `tap144`: one query out, one reply back, with its own timeout and retries |
| [`ping.c`](../apps/ping.c) | ICMP echo from our stack through `tap144`, with the system `ping`'s output format: `-c`, `-i`, `-W`, `-s`, RTT statistics, Ctrl-C summary |
| [`udpcast.c`](../apps/udpcast.c) | Send or receive UDP broadcast and multicast: `udpcast send ADDRESS MESSAGE`, `udpcast recv [-g group ...]`; shows whether each datagram arrived as unicast, broadcast or multicast |
| [`httpproxy.c`](../apps/httpproxy.c) | HTTP proxy on our stack (`169.254.244.9:3128`): `GET http://...` forwarding and `CONNECT` tunnels for HTTPS, many sessions in one event loop, one log line per request |
| [`tcpdump.c`](../apps/tcpdump.c) | A tcpdump: live capture on any interface through an `AF_PACKET` socket (needs sudo), or `-r` a pcap file; `-c -e -n -S -t -tt -x -xx -p -U -w`; filter expressions; capture statistics on Ctrl-C |
| [`rarpd.c`](../apps/rarpd.c) | RARP server: answers "what is my IP?" for the MACs in its table (`MAC=IP` arguments), working on raw Ethernet frames |
| [`rarp_client.c`](../apps/rarp_client.c) | RARP client: broadcasts a request for its MAC and prints the IP a server assigns, retrying once a second |
| [`tcp_eth_udp.c`](../apps/tcp_eth_udp.c) | Endpoint for the virtual Internet: our TCP, IP, Ethernet and ARP, with frames carried over kernel UDP |
| [`fun_router.c`](../apps/fun_router.c) | A router built from our Router and NetworkInterfaces, one kernel UDP socket per interface |

## `tests/`

| File | Purpose |
|---|---|
| [`test.h`](../tests/test.h) | Tiny test harness: `TEST`, `RUN`, `CHECK`, `CHECK_EQ`, `CHECK_BYTES` |
| [`test_byte_stream.c`](../tests/test_byte_stream.c) | ByteStream: capacity, close, errors, ring wrap-around, random stress |
| [`test_reassembler.c`](../tests/test_reassembler.c) | Holes, overlaps, duplicates, capacity limits, the last-piece rule, random shuffles |
| [`test_wrap32.c`](../tests/test_wrap32.c) | Wrap/unwrap edge cases and random round trips |
| [`test_tcp_receiver.c`](../tests/test_tcp_receiver.c) | SYN handling, ackno/window, reordering across the 2^32 wrap, FIN, RST |
| [`test_tcp_sender.c`](../tests/test_tcp_sender.c) | SYN, segment sizes, retransmission and backoff, zero-window probes, FIN timing, RST |
| [`test_wire.c`](../tests/test_wire.c) | Checksums, IPv4/TCP/Ethernet/ARP round trips, corruption detection, listening mode |
| [`test_udp.c`](../tests/test_udp.c) | UDP round trip through IP, checksum and pseudo-header checks, length field, DNS formats |
| [`test_icmp.c`](../tests/test_icmp.c) | ICMP echo request format, request -> reply -> parse round trip, rejection of corrupted, wrong-type and short messages |
| [`test_cast.c`](../tests/test_cast.c) | Broadcast, multicast and IGMP in `tap_host` against a fake TAP: MAC mapping, classification, sending without ARP, receive filters, IGMP join/leave/query, no broadcast ping replies |
| [`test_tcp_options.c`](../tests/test_tcp_options.c) | MSS and window-scale options: the bytes on the wire, parsing Linux's SYN options, negotiation between two peers (both, one refusing, passive side not offered), the 536 default, the shift for each buffer size |
| [`test_tcp_mux.c`](../tests/test_tcp_mux.c) | Two of our stacks back to back over a socketpair: concurrent connections, RST for a closed port, giving up after retransmissions, a 300 KB relay through `mux_pump`, abort, a connection over 127.0.0.1 and a refused one |
| [`test_tcpdump.c`](../tests/test_tcpdump.c) | tcpdump's output for frames like our stack's (expected lines taken from the system tcpdump), hex dumps, filters and syntax errors, pcap round trips and other byte orders |
| [`test_rarp.c`](../tests/test_rarp.c) | RARP request byte format, server answers known MACs only, client ignores other replies, MAC string parsing |
| [`test_network.c`](../tests/test_network.c) | NetworkInterface ARP behaviour (requests, cache, expiry, learning, MAC filtering) and Router longest-prefix match and TTL |
| [`test_tap_host.c`](../tests/test_tap_host.c) | `tap_host` against a fake TAP (a socketpair): answering ARP, next hop, ping, delivery filtering, echo replies reaching the caller, loopback (127.0.0.0/8 and our own IP) |
| [`test_congestion.c`](../tests/test_congestion.c) | Congestion control: initial window, slow start, congestion avoidance, fast retransmit and recovery, which ACKs count as duplicates, timeouts, zero-window probes, and a bottleneck link with congestion control on and off |
| [`test_tcp_end_to_end.c`](../tests/test_tcp_end_to_end.c) | Two TCP peers exchanging 1 MB each way over a simulated lossy, reordering link |
| [`tap_t.sh`](../tests/tap_t.sh) | Script for `make check-tap`: webget, dnsget, our ping to the Internet, the kernel pinging us, the kernel's ARP table, kernel TCP ↔ our TCP in both directions (with `tcp_native`), loopback |
| [`cast_t.sh`](../tests/cast_t.sh) | Script for `make check-cast`: broadcast and multicast between our stack and the kernel in both directions, filtering, broadcast ping |
| [`proxy_t.sh`](../tests/proxy_t.sh) | Script for `make check-proxy`: curl over HTTP and HTTPS, a 1.8 MB download compared with a direct one, parallel requests, error responses, `apt-get update` |
| [`ip_raw_t.sh`](../tests/ip_raw_t.sh) | Script for `make check-raw`: a kernel UDP socket receives `ip_raw`'s datagram, the bytes on the wire match the bytes built, and it reaches our stack through tap144 |
| [`tcpdump_t.sh`](../tests/tcpdump_t.sh) | Script for `make check-tcpdump`: live capture on tap144, compared line by line with the system tcpdump, pcap files exchanged both ways, `-c` with a filter |
| [`rarp_t.sh`](../tests/rarp_t.sh) | Script for `make check-rarp`: RARP between `rarpd` and `rarp_client` over a Linux bridge |
| [`router_t.sh`](../tests/router_t.sh) | Script for `make check-router`: router + two endpoints over UDP on localhost |

## Other files

| File | Purpose |
|---|---|
| [`Makefile`](../Makefile) | Builds `build/libcs144.a`, the apps and the tests; `check`, `check-tap`, `check-cast`, `check-tcpdump`, `check-proxy`, `check-raw`, `check-rarp` and `check-router` targets |
| [`README.md`](../README.md) | Overview, quick start, links to these pages, credits, license |
| [`doc/testing.md`](testing.md) | Building and testing: unit tests, live tests, manual experiments |
| [`doc/architecture.md`](architecture.md) | How it works: TAP, the host layer, TCP, UDP, `tcp_mux`, the virtual Internet |
| [`doc/wrap32.md`](wrap32.md) | TCP sequence numbers: wrapping and unwrapping, and the `test_wrap32` cases |
| [`doc/kernel-side.md`](kernel-side.md) | The kernel side of tap144: forwarding, NAT, the default route |
| [`doc/virtual-internet.md`](virtual-internet.md) | The virtual Internet: Ethernet in UDP, `fun_router`, longest prefix match, TTL, next hop, a two-router example, tests |
| [`doc/arp-rarp.md`](arp-rarp.md) | ARP and RARP: how they work and their tests |
| [`doc/icmp-ping.md`](icmp-ping.md) | ICMP echo and `ping`: how they work and their tests |
| [`doc/broadcast-multicast.md`](broadcast-multicast.md) | Broadcast, multicast and IGMPv2: how they work and their tests |
| [`doc/tcpdump.md`](tcpdump.md) | The tcpdump tool: usage, how capturing works, tests |
| [`doc/http-proxy.md`](http-proxy.md) | The HTTP proxy: curl, HTTPS, apt, how it works, tests |
| [`doc/files.md`](files.md) | This file guide |
| [`doc/troubleshooting.md`](troubleshooting.md) | Common errors and fixes |
| [`doc/cs144.md`](cs144.md) | Differences from the C++ CS144 lab code |
| [`.clang-format`](../.clang-format) | The C code style (4-space indentation, spaces inside parentheses, 116 columns) for `clang-format` |
| [`doc/logo.png`](logo.png) | The CAT logo (cropped and resized from `doc/cute-cat.png`) |
| [`LICENSE`](../LICENSE) | The GNU General Public License, version 2 (GPL-2.0-only) -- the Linux kernel's license |
| [`scripts/rarp_lab.sh`](../scripts/rarp_lab.sh) | `start` / `stop` / `status` for the RARP lab: bridge `br-rarp` with TAP ports `tap-rarp-srv` and `tap-rarp-cli` (no IP addresses) |
| [`scripts/tap.sh`](../scripts/tap.sh) | `start` / `stop` / `status` for `tapN` (`169.254.(N+100).1/24`, default N = 144) with NAT and IP forwarding; `start` is safe to run again |
