# tcpip-from-scratch

A TCP/IP stack written from scratch in plain C11, over TAP (full Ethernet + real ARP), for
learning how networking works end to end. Its design follows the Stanford CS144 lab project
(called *Minnow* in earlier offerings and *imp* in the 2026 version this code follows; see
[Credits](#credits)). It talks to the Linux kernel through a **TAP device**, so
every packet is a complete **Ethernet frame**: our stack and the kernel are two hosts on
a virtual Ethernet segment that find each other's MAC addresses with **real ARP**.
It can also ping the Internet, answer pings, send and receive IP broadcast and multicast
(with IGMPv2), and run RARP (MAC -> IP) over a real software Ethernet switch. It also
includes its own `tcpdump`, built on the same parsers, whose output matches the real one,
and an HTTP proxy that lets `apt update` and `curl` run over our TCP.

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
| Transport | TCP: reliable byte stream, reassembly, sequence numbers, receiver, sender (retransmission, windows), the full peer | `byte_stream` `reassembler` `wrap32` `tcp_receiver` `tcp_sender` `tcp_peer` |
| Transport | UDP: header, checksum, a socket; DNS lookups as a demo | `udp` `udp_socket` `dns` |
| Network | IPv4 (unicast, broadcast, multicast), TCP/UDP-in-IP wrapping, ICMP echo (requests and replies), IGMPv2, a router with longest-prefix match | `ipv4` `tcp_segment` `tcp_over_ip` `icmp` `igmp` `router` |
| Link | Ethernet frames, ARP, a network interface with an ARP cache; RARP (RFC 903) | `ethernet` `network_interface` `rarp` |
| Host | one TAP port: next-hop choice, broadcast/multicast delivery, group membership, ARP/ping/IGMP handling, handing TCP/UDP/ICMP up | `tap_host` `tap_adapter` |
| Glue | single-threaded TCP socket API + event loop; many connections at once on one address | `tcp_socket` `tcp_mux` |
| Tools | a tcpdump: capture (AF_PACKET), decode, filter, pcap files | `pcap` `dissect` `filter` |

There is also a second, kernel-independent "wire" for building virtual Internets out of
several processes: Ethernet frames carried inside ordinary UDP datagrams (`tcp_eth_udp`,
`fun_router`), as in CS144 checkpoint 7.

## Quick start

Install what the build and the tests need (Ubuntu/Debian; tested on Ubuntu 24.04):

    sudo apt update
    sudo apt install build-essential iproute2 iptables python3 curl tcpdump netcat-openbsd iputils-ping

| Package | Used for |
|---|---|
| `build-essential` | `cc`, `make`, `ar`, and the C library and Linux headers (`libc6-dev`, `linux-libc-dev`) |
| `iproute2` | `ip` and `bridge`: creating `tap144` and the RARP bridge (`scripts/*.sh`) |
| `iptables` | the NAT rules that let `tap144` reach the Internet (`scripts/tap.sh`) |
| `python3` | the kernel-side sockets in `make check-cast` and `make check-tap` |
| `curl` | `make check-proxy` and the HTTP proxy examples |
| `tcpdump` | `make check-tcpdump`: our tcpdump is compared with the real one |
| `netcat-openbsd` | `nc`, in `make check-proxy` and the manual experiments |
| `iputils-ping` | the kernel's `ping`, in `make check-tap` and `make check-cast` |

Only `build-essential` is needed to build and run `make check`; the rest is for the live tests.
The live tests also need `sudo`, and a kernel with TUN/TAP (`/dev/net/tun`) and bridge support;
in a container that means `--cap-add=NET_ADMIN --device /dev/net/tun`.

Then:

    make                          # build everything into build/
    make check                    # unit tests (no root, no network)
    scripts/tap.sh start          # once per boot: create tap144 (asks for sudo; safe to repeat)
    make check-tap                # real kernel + real Internet over tap144
    build/webget cs144.keithw.org /hello
    build/ping -c 3 www.google.com  # ICMP from our stack, through tap144
    build/udpcast send 169.254.244.255 hello   # a UDP broadcast on tap144
    sudo build/tcpdump -i tap144 -n            # watch it all (our own tcpdump)
    build/httpproxy &                          # then: sudo apt -o Acquire::http::Proxy=http://169.254.244.9:3128/ update

## File guide

Listed bottom-up within each group, which is also a good reading order.

### `src/` — basic helpers

| File | Purpose |
|---|---|
| `util.c/.h` | `die()`, allocation wrappers that exit on failure, `timestamp_ms()`, `random_u32()`, `ip_to_string()`, `MIN`/`MAX` |
| `bytes.c/.h` | `bytes`: a growable heap buffer (the C stand-in for `std::string`); used for every payload |
| `wire.c/.h` | Reading/writing big-endian integers (`parser`, `put_u16`, ...) and the Internet checksum (RFC 1071) |

### `src/` — TCP

| File | Purpose |
|---|---|
| `byte_stream.c/.h` | Fixed-capacity ring buffer with a writer side (push/close) and a reader side (peek/pop); the capacity is what flow control is built on |
| `reassembler.c/.h` | Puts out-of-order, overlapping pieces back in order and writes them into a ByteStream |
| `wrap32.c/.h` | Converts 32-bit on-the-wire sequence numbers to 64-bit absolute positions and back |
| `tcp_message.c/.h` | The two halves of a segment: `tcp_sender_message` (seqno, SYN, payload, FIN, RST) and `tcp_receiver_message` (ackno, window, RST); `tcp_config`; TCP constants |
| `tcp_receiver.c/.h` | Turns incoming segments into stream bytes; computes the ackno and window to send back |
| `tcp_sender.c/.h` | Cuts the outbound stream into segments that fit the window, keeps them until acknowledged, retransmits with exponential backoff |
| `tcp_peer.c/.h` | One TCP endpoint = sender + receiver: splits incoming segments between them, decides when to send an ACK, decides when the connection is over |
| `tcp_segment.c/.h` | TCP header wire format: ports, flags, window, checksum; converts between bytes and a `tcp_message` |
| `tcp_over_ip.c` | `tcp_wrap_in_ip()` / `tcp_unwrap_from_ip()`: TCP message ↔ IPv4 datagram, filtering by address and port, and how a listening server locks onto its first SYN |
| `tcp_adapter.h` | The adapter interface (fd + read/write/tick) and the four-tuple config, so the TCP socket doesn't care how packets travel |
| `tcp_mux.c/.h` | Many TCP connections over one `tap_host`: routes each segment by its four-tuple, listening ports that keep accepting, connect from a free port, non-blocking read/write, `mux_pump` (connection to connection without a buffer), window updates, RST for unknown connections, abort after 8 retransmissions |
| `tcp_socket.c/.h` | Single-threaded TCP socket API (connect, listen, read, write, close) and the `poll()` event loop that drives TCP; optional loss simulation |

### `src/` — UDP and ICMP

| File | Purpose |
|---|---|
| `udp.c/.h` | UDP header wire format: ports, length, checksum (with the IP pseudo-header; 0 = none); `udp_wrap_in_ip()` builds a complete IP+UDP packet |
| `udp_socket.c/.h` | UDP socket over a TAP device: `sendto()` sends one datagram (unicast, broadcast or multicast; multicast with TTL 1), `recvfrom()` waits (with a timeout) for one to our port and reports the address it was sent to; `join_group`/`leave_group`. No connection, no retransmission |
| `dns.c/.h` | Builds a DNS "A record" query and extracts the IPv4 addresses from a reply (handles name compression and CNAMEs) |
| `igmp.c/.h` | Multicast addressing (224.0.0.0/4, group -> `01:00:5e` MAC mapping) and IGMPv2 messages: membership report, leave, query |
| `icmp.c/.h` | ICMP echo: turns a valid echo request into a reply (so anyone can ping our stack), builds our own echo requests, and parses echo replies |

### `src/` — IP, Ethernet and the host

| File | Purpose |
|---|---|
| `ipv4.c/.h` | IPv4 header and datagram: parse (with checksum check), serialize, header checksum, the TCP/UDP pseudo-header checksum |
| `ethernet.c/.h` | Ethernet addresses and frames, ARP messages (parse/serialize), random MAC addresses, a one-line frame summary for debug output |
| `rarp.c/.h` | RARP (RFC 903, EtherType 0x8035): build a request, answer one from a MAC -> IP table, parse a reply; parse `aa:bb:..` MAC strings |
| `network_interface.c/.h` | IP ↔ Ethernet: ARP cache (30 s), ARP requests (once per 5 s), queuing datagrams until the reply arrives, answering ARP for our own IP; a receive filter (our MAC, broadcast, joined multicast MACs) and sending to a fixed MAC without ARP |
| `tap_host.c/.h` | Our host's connection to a TAP device: `tap_open()` attaches (`IFF_TAP`) and waits until the link is ready; classifies destinations (unicast / broadcast / multicast) and chooses the next hop or fixed MAC, keeps joined multicast groups and speaks IGMPv2, answers ARP and (unicast) ping, passes datagrams for us up. `TAP_DEBUG=1` prints every frame |
| `tap_adapter.c` | The TCP adapter over a `tap_host` |
| `router.c/.h` | Routing table, longest-prefix match, TTL decrement and checksum update, forwarding between interfaces; never forwards limited broadcast or multicast |
| `eth_udp_adapter.c` | TCP adapter for the virtual Internet: Ethernet frames from a NetworkInterface, each sent inside a kernel UDP datagram |
| `address.c/.h` | Hostname/port lookup with `getaddrinfo()`; parses `"ip:port"` strings |

### `src/` — the tcpdump tool

| File | Purpose |
|---|---|
| `pcap.c/.h` | The classic pcap capture-file format: write (like `tcpdump -w`), read (both byte orders, micro- and nanosecond variants) |
| `dissect.c/.h` | Parse a captured frame into `packet_info` without rejecting anything (bad checksums, truncation), and print tcpdump's one-line summary: ARP/RARP, IPv4, TCP (flags, relative sequence numbers, options, HTTP first line), UDP, DNS, ICMP, IGMP, IPv6 (brief), unknown types as hex+ASCII; `-x`/`-xx` hex dumps |
| `filter.c/.h` | A subset of tcpdump's filter language: tokenizer, recursive-descent parser, evaluator |

### `apps/`

| File | Purpose |
|---|---|
| `webget.c` | HTTP GET over our TCP through `tap144` |
| `tcp_ipv4.c` | netcat-like client/server over our TCP through a TAP device; options for address, gateway, window, RTO and loss |
| `dnsget.c` | DNS lookup over our UDP through `tap144`: one query out, one reply back, with its own timeout and retries |
| `ping.c` | ICMP echo from our stack through `tap144`, with the system `ping`'s output format: `-c`, `-i`, `-W`, `-s`, RTT statistics, Ctrl-C summary |
| `udpcast.c` | Send or receive UDP broadcast and multicast: `udpcast send ADDRESS MESSAGE`, `udpcast recv [-g group ...]`; shows whether each datagram arrived as unicast, broadcast or multicast |
| `httpproxy.c` | HTTP proxy on our stack (`169.254.244.9:3128`): `GET http://...` forwarding and `CONNECT` tunnels for HTTPS, many sessions in one event loop, one log line per request |
| `tcpdump.c` | A tcpdump: live capture on any interface through an `AF_PACKET` socket (needs sudo), or `-r` a pcap file; `-c -e -n -S -t -tt -x -xx -p -U -w`; filter expressions; capture statistics on Ctrl-C |
| `rarpd.c` | RARP server: answers "what is my IP?" for the MACs in its table (`MAC=IP` arguments), working on raw Ethernet frames |
| `rarp_client.c` | RARP client: broadcasts a request for its MAC and prints the IP a server assigns, retrying once a second |
| `tcp_eth_udp.c` | Endpoint for the virtual Internet: our TCP, IP, Ethernet and ARP, with frames carried over kernel UDP |
| `fun_router.c` | A router built from our Router and NetworkInterfaces, one kernel UDP socket per interface |

### `tests/`

| File | Purpose |
|---|---|
| `test.h` | Tiny test harness: `TEST`, `RUN`, `CHECK`, `CHECK_EQ`, `CHECK_BYTES` |
| `test_byte_stream.c` | ByteStream: capacity, close, errors, ring wrap-around, random stress |
| `test_reassembler.c` | Holes, overlaps, duplicates, capacity limits, the last-piece rule, random shuffles |
| `test_wrap32.c` | Wrap/unwrap edge cases and random round trips |
| `test_tcp_receiver.c` | SYN handling, ackno/window, reordering across the 2^32 wrap, FIN, RST |
| `test_tcp_sender.c` | SYN, segment sizes, retransmission and backoff, zero-window probes, FIN timing, RST |
| `test_wire.c` | Checksums, IPv4/TCP/Ethernet/ARP round trips, corruption detection, listening mode |
| `test_udp.c` | UDP round trip through IP, checksum and pseudo-header checks, length field, DNS formats |
| `test_icmp.c` | ICMP echo request format, request -> reply -> parse round trip, rejection of corrupted, wrong-type and short messages |
| `test_cast.c` | Broadcast, multicast and IGMP in `tap_host` against a fake TAP: MAC mapping, classification, sending without ARP, receive filters, IGMP join/leave/query, no broadcast ping replies |
| `test_tcp_mux.c` | Two of our stacks back to back over a socketpair: concurrent connections, RST for a closed port, giving up after retransmissions, a 300 KB relay through `mux_pump`, abort |
| `test_tcpdump.c` | tcpdump's output for frames like our stack's (expected lines taken from the system tcpdump), hex dumps, filters and syntax errors, pcap round trips and other byte orders |
| `test_rarp.c` | RARP request byte format, server answers known MACs only, client ignores other replies, MAC string parsing |
| `test_network.c` | NetworkInterface ARP behaviour (requests, cache, expiry, learning, MAC filtering) and Router longest-prefix match and TTL |
| `test_tap_host.c` | `tap_host` against a fake TAP (a socketpair): answering ARP, next hop, ping, delivery filtering, echo replies reaching the caller |
| `test_tcp_end_to_end.c` | Two TCP peers exchanging 1 MB each way over a simulated lossy, reordering link |
| `tap_t.sh` | Script for `make check-tap`: webget, dnsget, our ping to the Internet, the kernel pinging us, the kernel's ARP table, kernel TCP client ↔ our server |
| `cast_t.sh` | Script for `make check-cast`: broadcast and multicast between our stack and the kernel in both directions, filtering, broadcast ping |
| `proxy_t.sh` | Script for `make check-proxy`: curl over HTTP and HTTPS, a 1.8 MB download compared with a direct one, parallel requests, error responses, `apt-get update` |
| `tcpdump_t.sh` | Script for `make check-tcpdump`: live capture on tap144, compared line by line with the system tcpdump, pcap files exchanged both ways, `-c` with a filter |
| `rarp_t.sh` | Script for `make check-rarp`: RARP between `rarpd` and `rarp_client` over a Linux bridge |
| `router_t.sh` | Script for `make check-router`: router + two endpoints over UDP on localhost |

### Other files

| File | Purpose |
|---|---|
| `Makefile` | Builds `build/libcs144.a`, the apps and the tests; `check`, `check-tap`, `check-cast`, `check-tcpdump`, `check-proxy`, `check-rarp` and `check-router` targets |
| `LICENSE` | The GNU General Public License, version 2 (GPL-2.0-only) -- the Linux kernel's license |
| `scripts/rarp_lab.sh` | `start` / `stop` / `status` for the RARP lab: bridge `br-rarp` with TAP ports `tap-rarp-srv` and `tap-rarp-cli` (no IP addresses) |
| `scripts/tap.sh` | `start` / `stop` / `status` for `tapN` (`169.254.(N+100).1/24`, default N = 144) with NAT and IP forwarding; `start` is safe to run again |

## Build

    make              # library, apps (build/*) and tests (build/tests/*)
    make clean        # remove build/

## Testing

Unit tests are compiled with AddressSanitizer and UndefinedBehaviorSanitizer.

### 1. Unit tests (no root, no network)

    make check

Runs every test program and prints one summary line each.

#### Listing the test cases

Each test program prints one line per test case, so run them directly to see the details:

    # every test case in every program
    for t in build/tests/test_*; do [ -x "$t" ] && "$t" 2>/dev/null; done

    # one program (2>/dev/null hides the "DEBUG: Network interface ..." lines)
    build/tests/test_tcp_sender

    # the output of the last `make check`, per program
    cat build/tests/test_tcp_sender.log

    # just the names, with line numbers, without running anything
    grep -n "^TEST(" tests/test_*.c

Example output:

    connect_sends_syn                                  ok
    syn_and_fin_together                               ok
    payload_split_by_max_size_and_window               ok
    retransmit_with_backoff                            ok
    ...
    test_tcp_sender: all 43 checks passed

`test_tcp_end_to_end` also prints what each simulated link did:

      loss=5% delay<=0ms: 178/4048 segments dropped, finished at t=5930ms
    lossy_link                                         ok

When a check fails, it prints the file, line, test case and the values, and the test case
is marked `FAILED` (the other checks still run):

      tests/test_tcp_sender.c:112: [retransmit_with_backoff] c.n == 2 failed: 1 != 2
    retransmit_with_backoff                            FAILED

#### The test programs and their cases

| Program | Test cases |
|---|---|
| `test_byte_stream` | `basics`, `one_write`, `capacity_limits_push`, `push_after_close_is_ignored`, `push_after_error_still_works`, `ring_wraparound`, `stress_random` |
| `test_reassembler` | `in_order`, `holes`, `overlapping_and_duplicates`, `capacity_discards`, `last_beyond_capacity_does_not_close`, `empty_last`, `random_shuffle` |
| `test_wrap32` | `wrap`, `unwrap`, `roundtrip_random` |
| `test_tcp_receiver` | `connect`, `data_before_syn_is_ignored`, `transmit_and_reorder`, `segment_at_isn_without_syn_is_invalid`, `window_shrinks_and_grows`, `window_is_capped_at_uint16_max`, `fin_is_acknowledged`, `rst_sets_error` |
| `test_tcp_sender` | `connect_sends_syn`, `syn_and_fin_together`, `payload_split_by_max_size_and_window`, `retransmit_with_backoff`, `only_oldest_segment_is_retransmitted`, `impossible_ackno_is_ignored`, `zero_window_probe_without_backoff`, `fin_waits_for_window`, `error_sets_rst` |
| `test_wire` | `checksum_known_ipv4_header`, `checksum_odd_length`, `ipv4_roundtrip_and_corruption`, `tcp_in_ip_roundtrip`, `listening_locks_onto_first_syn`, `ethernet_and_arp_roundtrip` |
| `test_udp` | `udp_in_ip_roundtrip`, `udp_checksum_detects_corruption`, `udp_zero_checksum_means_none`, `udp_length_field_is_checked`, `dns_query_format`, `dns_parse_cname_and_compression`, `dns_parse_errors` |
| `test_icmp` | `echo_request_format`, `request_reply_roundtrip`, `reply_parser_rejects_bad_messages`, `reply_maker_rejects_bad_requests` |
| `test_cast` | `multicast_mac_mapping`, `classify_destinations`, `send_broadcast_and_multicast_without_arp`, `receive_broadcast`, `multicast_receive_filter`, `igmp_report_and_leave`, `igmp_answers_queries`, `no_reply_to_broadcast_or_multicast_ping` |
| `test_tcp_mux` | `three_concurrent_connections`, `reset_for_closed_port`, `gives_up_after_retransmissions`, `pump_relays_data_and_fin`, `abort_sends_rst` |
| `test_tcpdump` | `prints_arp_and_rarp`, `prints_icmp_udp_igmp`, `prints_dns`, `prints_tcp_with_relative_sequence_numbers`, `prints_unknown_ethertype_as_hex`, `hex_dump_format`, `filter_primitives_and_logic`, `filter_syntax_errors`, `pcap_roundtrip_and_byte_orders` |
| `test_rarp` | `request_format`, `server_answers_known_mac`, `server_stays_silent`, `client_ignores_other_replies`, `mac_address_parsing` |
| `test_network` | `arp_then_send`, `pending_request_expires`, `answers_arp_requests_for_our_ip`, `receive_filters_by_mac`, `learns_from_request_for_other_ip`, `refreshes_changed_mac`, `ignores_arp_reply_for_other_mac`, `router_longest_prefix_match`, `router_drops_broadcast_and_multicast` |
| `test_tap_host` | `answers_kernel_arp_request`, `next_hop_uses_gateway_or_neighbor`, `answers_ping`, `delivers_tcp_udp_for_us_only`, `delivers_echo_reply_to_caller` |
| `test_tcp_end_to_end` | `perfect_link`, `lossy_link`, `lossy_reordering_link`, `tiny_transfer` |

Only failing checks are printed; there is no mode that lists every passing `CHECK`.

### 2. The real kernel and the real Internet, over TAP

Create `tap144` once per boot (the script asks for sudo):

    scripts/tap.sh start
    ip addr show tap144               # 169.254.244.1/24 with a link/ether MAC address

Then:

    make check-tap

which checks, in order:

| Check | Shows |
|---|---|
| `webget` fetches a page from cs144.keithw.org | our TCP + ARP for the gateway + NAT to the Internet |
| `dnsget` resolves cs144.keithw.org like the system resolver | our UDP over the same path |
| `ping -c 3 8.8.8.8` (ours) gets at least 2 replies | our ICMP echo requests out, replies back to the caller |
| the kernel's `ping 169.254.244.9` gets 3 replies | the kernel ARPs for us, our ICMP answers |
| `ip neigh` shows our MAC for 169.254.244.9 | the kernel learned our address through real ARP |
| a kernel TCP client talks to `tcp_ipv4 -l` | Linux's TCP and ours interoperate, data both ways, clean close |

Each check prints one `tap: ... PASSED` line, or `FAILED:` with what went wrong. To see the
individual Ethernet frames behind any of them, run that app by hand with `TAP_DEBUG=1`
(see "Manual experiments" below), e.g. `TAP_DEBUG=1 build/webget cs144.keithw.org /hello`.

`scripts/tap.sh status` shows the device, its address and NAT rules (`DOWN` just means no
program has it open). Remove everything with `scripts/tap.sh stop`.

### 3. Virtual Internet on localhost (no root)

    make check-router

Starts `fun_router` and two `tcp_eth_udp` endpoints, sends 100 KB each way through the
router, and checks the data, ARP and a clean close.

### 4. ARP tests

ARP is tested at four levels, from the byte format up to the real Linux kernel.

**Wire format** -- `build/tests/test_wire`

| Test case | Checks |
|---|---|
| `ethernet_and_arp_roundtrip` | An ARP request survives serialize -> Ethernet frame -> parse unchanged (28-byte message, broadcast destination, opcode, target IP); an invalid opcode is rejected |

**NetworkInterface logic** -- `build/tests/test_network`

| Test case | Checks |
|---|---|
| `arp_then_send` | Unknown next hop: one broadcast request, datagram queued; a 2nd datagram sends no 2nd request; the reply releases both to the learned MAC; the next datagram goes out at once from the cache; after 30 s the entry expires and a new request is sent |
| `pending_request_expires` | No reply within 5 s: the request and its queued datagrams are dropped and a new request becomes possible; a late reply sends only the datagram queued after the retry |
| `answers_arp_requests_for_our_ip` | A request for another IP gets no reply; one for our IP gets a correct reply (our MAC, sent to the asker); the asker's MAC is learned, so sending to it needs no ARP |
| `receive_filters_by_mac` | IPv4 frames addressed to another MAC are ignored |
| `learns_from_request_for_other_ip` | A broadcast request asking for *someone else* still teaches us the sender's mapping (no reply is sent) |
| `refreshes_changed_mac` | When an IP shows up with a new MAC (e.g. a restarted program), the new MAC is used, and the 30 s lifetime restarts from the refresh |
| `ignores_arp_reply_for_other_mac` | An ARP reply unicast to another host's MAC teaches us nothing and doesn't release queued datagrams; the real reply to us does |

**The host on a fake TAP device** -- `build/tests/test_tap_host` (a socketpair plays the kernel; no root)

| Test case | Checks |
|---|---|
| `answers_kernel_arp_request` | The "kernel" asks for 169.254.244.9: we reply with our MAC, to the kernel's MAC; a request for a neighbour's IP gets no reply |
| `next_hop_uses_gateway_or_neighbor` | Off-subnet traffic: ARP for the gateway, and its reply releases the datagram to the gateway's MAC; on-subnet traffic: ARP for the neighbour itself |
| `answers_ping` | After learning the kernel's MAC from its ARP request, the ping reply goes to that MAC without a new ARP |

**The real kernel** -- `make check-tap` and `make check-router`

| Check | ARP involved |
|---|---|
| `tap: ARP PASSED` | After the kernel pings us, `ip neigh show 169.254.244.9 dev tap144` must show our MAC: the kernel learned it through real ARP |
| `tap: webget` / `tap: dnsget` | Each run starts with our ARP request for the gateway and needs the kernel's real reply |
| `router: PASSED` | The router's log must contain an `ARP REQUEST` (endpoints and `fun_router` resolving each other over UDP) |

Run just the ARP-related tests:

    build/tests/test_wire       2>/dev/null | grep -E "_arp_|checks passed"
    build/tests/test_network    2>/dev/null
    build/tests/test_tap_host   2>/dev/null
    make check-tap                                    # needs scripts/tap.sh start

Watch a real exchange, including the 5 s rule and a retried request:

    TAP_DEBUG=1 build/dnsget cs144.keithw.org                     # request + reply for the gateway
    TAP_DEBUG=1 build/dnsget -s 169.254.244.77 cs144.keithw.org   # nobody answers: 2 requests, 6 s apart

**Not covered:** gratuitous ARP (a host announcing its own mapping), ARP probes for duplicate
address detection, and proxy ARP -- none of these are implemented.

### 5. ICMP and ping tests

ICMP echo is tested in both directions: our stack *answering* pings, and our stack *sending* them.

**Message format** -- `build/tests/test_icmp`

| Test case | Checks |
|---|---|
| `echo_request_format` | A request has protocol 1, type 8, code 0, our identifier, sequence and data, a valid checksum, and survives the IPv4 wire format |
| `request_reply_roundtrip` | Our request -> the far end's reply (addresses swapped, valid checksum) -> we parse back the same identifier, sequence and data |
| `reply_parser_rejects_bad_messages` | A request is not a reply; a corrupted, non-ICMP or too-short message is rejected; a non-ICMP datagram gets no echo reply |
| `reply_maker_rejects_bad_requests` | A request with a bad checksum or a nonzero code gets no reply |

**The host on a fake TAP device** -- `build/tests/test_tap_host`

| Test case | Checks |
|---|---|
| `answers_ping` | An echo request to 169.254.244.9 is answered inside `tap_host` (same sequence and data, valid checksum, sent to the asker's MAC); a corrupted one is ignored |
| `delivers_echo_reply_to_caller` | An echo *reply* (the answer to our own ping) is handed up to the caller, e.g. the `ping` app; an echo *request* is answered and not handed up |

**The real kernel and the Internet** -- `make check-tap`

| Check | Shows |
|---|---|
| `tap: our ping PASSED` | `build/ping -c 3 8.8.8.8` gets at least 2 of 3 replies (one real loss is tolerated): our requests travel tap144 -> NAT -> Internet and the replies come back |
| `tap: kernel ping PASSED` | The kernel's `ping 169.254.244.9` gets 3 replies from our ICMP code |

Run them:

    build/tests/test_icmp
    build/tests/test_tap_host 2>/dev/null
    make check-tap                                 # needs scripts/tap.sh start

Try it yourself:

    build/ping -c 3 www.google.com                 # our stack pings Google
    TAP_DEBUG=1 build/ping -c 1 www.google.com     # ARP for the gateway, then the echo frames
    build/ping -c 2 -W 1 192.0.2.1                 # nobody answers: 100% loss, exit status 1
    ping 169.254.244.9                             # the kernel pings us (while any app runs)

### 6. RARP tests

RARP (RFC 903) is the reverse of ARP: a host that knows only its MAC asks "what is my IP?",
and a RARP server with a MAC -> IP table answers. The Linux kernel no longer has a RARP
server, so both sides are ours, and they talk over a **Linux bridge** (a software Ethernet
switch) with one TAP port each:

           rarpd  <->  tap-rarp-srv  --+
                                       br-rarp   (floods the broadcast request,
     rarp_client  <->  tap-rarp-cli  --+          forwards the unicast reply)

Create it once (asks for sudo; no IP addresses are configured -- RARP works below IP):

    scripts/rarp_lab.sh start
    scripts/rarp_lab.sh status          # stop removes it

**Message format and logic** -- `build/tests/test_rarp`

| Test case | Checks |
|---|---|
| `request_format` | The exact 28 bytes of a request (ARP layout, opcode 3, client MAC as sender *and* target, IPs 0), EtherType 0x8035, broadcast destination |
| `server_answers_known_mac` | A request for a MAC in the table gets a reply (opcode 4) unicast to the client, carrying the server's MAC/IP and the assigned IP; the client accepts it |
| `server_stays_silent` | No answer for an unknown MAC (another server may know it), for a RARP reply, or for an ordinary ARP frame |
| `client_ignores_other_replies` | The client ignores replies about other MACs, its own request, invalid opcodes and truncated messages |
| `mac_address_parsing` | `aa:bb:cc:dd:ee:ff` strings: upper/lower case accepted; too short, too long, non-hex and out-of-range rejected |

**Over the real bridge** -- `make check-rarp`

| Check | Shows |
|---|---|
| `rarp: known MAC PASSED` | `rarp_client -m 02:00:00:00:00:42` learns 10.144.0.42 from `rarpd`, answered by the expected server |
| `rarp: second MAC PASSED` | A second MAC gets its own, different IP |
| `rarp: unknown MAC PASSED` | The server sees a request for an unknown MAC, stays silent, and the client gives up with an error |

Run them:

    build/tests/test_rarp
    make check-rarp                                # needs scripts/rarp_lab.sh start

Try it by hand, in two terminals:

    build/rarpd 02:00:00:00:00:42=10.144.0.42      # the server, with one entry
    build/rarp_client -m 02:00:00:00:00:42         # prints: 02:00:00:00:00:42 is 10.144.0.42 (...)

Both print every RARP frame they send and receive.

### 7. Broadcast and multicast tests

What is supported:

| Kind | Example address | Ethernet destination | Send | Receive |
|---|---|---|---|---|
| Ethernet broadcast (ARP, RARP) | -- | `ff:ff:ff:ff:ff:ff` | yes | yes |
| Limited IP broadcast | `255.255.255.255` | `ff:ff:ff:ff:ff:ff` | yes, no ARP | yes (UDP) |
| Subnet (directed) IP broadcast | `169.254.244.255` | `ff:ff:ff:ff:ff:ff` | yes, no ARP | yes (UDP) |
| IPv4 multicast | `239.1.2.3` | `01:00:5e:01:02:03` | yes, no ARP, TTL 1 | yes (UDP), after joining |
| All-hosts group | `224.0.0.1` | `01:00:5e:00:00:01` | yes | always (never reported) |
| IGMPv2 | -- | the group / `224.0.0.2` | report on join, leave on last leave, report when queried | queries answered |
| Ping to a broadcast or multicast address | -- | -- | -- | ignored, like Linux's default |
| Router forwarding | -- | -- | limited broadcast and multicast are never forwarded | -- |
| IPv6 multicast, IGMPv3, multicast routing | -- | -- | no | no (dropped by the MAC filter) |

**`tap_host` against a fake TAP device** -- `build/tests/test_cast` (no root)

| Test case | Checks |
|---|---|
| `multicast_mac_mapping` | 224.1.2.3 -> `01:00:5e:01:02:03`; 239.129.2.3 maps to the same MAC (only 23 bits are used); 224.0.0.1 -> `01:00:5e:00:00:01`; the 224.0.0.0/4 boundaries |
| `classify_destinations` | 255.255.255.255 and 169.254.244.255 are broadcast, another subnet's .255 is unicast, 239.1.2.3 is multicast, 8.8.8.8 is unicast |
| `send_broadcast_and_multicast_without_arp` | Each goes out as one IPv4 frame to `ff:ff:...` or `01:00:5e:...`, with no ARP request and nothing left waiting for ARP |
| `receive_broadcast` | UDP to either broadcast address is delivered; another subnet's broadcast, our own reflected broadcast, and TCP to a broadcast address are not |
| `multicast_receive_filter` | Not delivered before joining; delivered after; a different group sharing the MAC is still rejected; not delivered after leaving; 224.0.0.1 always delivered; joining a non-multicast address fails |
| `igmp_report_and_leave` | First join sends a report (to the group's MAC and IP, TTL 1, protocol 2, valid checksum); a second join and the first of two leaves send nothing; the last leave sends a leave to 224.0.0.2; corrupted IGMP is rejected |
| `igmp_answers_queries` | A general query with no groups gets no answer; with two groups it gets two reports; a group-specific query gets exactly one; IGMP is never handed up to the app |
| `no_reply_to_broadcast_or_multicast_ping` | Echo requests to the subnet broadcast or to a joined group get no reply |

**Router** -- `build/tests/test_network`

| Test case | Checks |
|---|---|
| `router_drops_broadcast_and_multicast` | With a default route, 255.255.255.255 and 239.1.2.3 are not forwarded; a unicast datagram is |

**Against the real kernel** -- `make check-cast` (needs `scripts/tap.sh start`)

| Check | Shows |
|---|---|
| `our broadcast to 255.255.255.255 -> kernel` | the kernel's socket on 0.0.0.0:5144 receives our limited broadcast |
| `our broadcast to 169.254.244.255 -> kernel` | ... and our subnet broadcast |
| `our multicast to 239.1.2.3 -> kernel (which joined)` | the kernel joins the group on tap144 (`IP_ADD_MEMBERSHIP`) and receives ours |
| `kernel subnet broadcast -> our stack` | `udpcast recv` gets the kernel's broadcast, reported as "to 169.254.244.255 (broadcast)" |
| `kernel limited broadcast -> our stack` | ... and 255.255.255.255 (sent with `SO_BINDTODEVICE tap144`) |
| `kernel multicast -> our stack (joined 239.1.2.3)` | after `udpcast recv -g 239.1.2.3` joins, the kernel's multicast arrives |
| `kernel multicast -> our stack (NOT joined) filtered` | without joining, the same datagram is filtered out |
| `no reply to a broadcast ping` | `ping -b 169.254.244.255` reaches our stack but gets no reply from 169.254.244.9 |

Run them:

    build/tests/test_cast 2>/dev/null
    build/tests/test_network 2>/dev/null | grep -E "broadcast|checks"
    make check-cast

Try it by hand -- every frame, including the IGMP report on join and the leave on exit:

    TAP_DEBUG=1 build/udpcast recv -g 239.1.2.3        # terminal 1: join and listen
    python3 -c "import socket; s=socket.socket(socket.AF_INET, socket.SOCK_DGRAM); \
      s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton('169.254.244.1')); \
      s.sendto(b'hi group', ('239.1.2.3', 5144))"         # terminal 2: the kernel sends to the group

    build/udpcast recv                                  # terminal 1
    python3 -c "import socket; s=socket.socket(socket.AF_INET, socket.SOCK_DGRAM); \
      s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1); \
      s.sendto(b'hi all', ('169.254.244.255', 5144))"   # terminal 2: the kernel broadcasts

    build/udpcast send 255.255.255.255 "hello everyone" # our broadcast (see it: sudo tcpdump -eni tap144)

### 8. tcpdump tests

Our `build/tcpdump` is checked against the system `/usr/bin/tcpdump` (4.99): the expected
output in the unit test was produced by the real tool, and the live test runs both side by side.

**Without root** -- `build/tests/test_tcpdump`

| Test case | Checks |
|---|---|
| `prints_arp_and_rarp` | ARP request/reply, with and without `-e`; RARP request/reply |
| `prints_icmp_udp_igmp` | ICMP echo, UDP to a broadcast address, IGMPv2 report and leave |
| `prints_dns` | A query (`12129+ A? cs144.keithw.org. (34)`), a reply with a compressed CNAME and an A record, an NXDomain reply |
| `prints_tcp_with_relative_sequence_numbers` | A full exchange: SYN (absolute), SYN-ACK with `options [mss 1460]`, then relative `ack 1`, `seq 1:33` with the HTTP first line, FIN; `-S` absolute |
| `prints_unknown_ethertype_as_hex` | An unknown EtherType: the header line plus hex+ASCII of the payload (space shown as `.`) |
| `hex_dump_format` | `-x` starts at the IP header, `-xx` at the Ethernet header; an odd last byte |
| `filter_primitives_and_logic` | Every primitive, `and` binding tighter than `or`, `not`, parentheses, the empty filter |
| `filter_syntax_errors` | Ten bad expressions are rejected (missing operands, bad port, unbalanced parentheses, byte offsets like `tcp[13]`, ...) |
| `pcap_roundtrip_and_byte_orders` | Write and read back (including a truncated capture); read a big-endian nanosecond file; reject a non-pcap file |

**Live, against the system tcpdump** -- `make check-tcpdump` (needs `scripts/tap.sh start` and sudo)

| Check | Shows |
|---|---|
| `live capture` | While ping, dnsget, a UDP broadcast and webget run, our tcpdump captures them all on tap144 and prints statistics on Ctrl-C |
| `live output identical to the system tcpdump` | The system tcpdump, capturing at the same time, prints exactly the same lines |
| `our -w file read by the system tcpdump` | Our pcap file is valid, and the real tool decodes it exactly as we do |
| `system -w file read by ours` | ... and the other way round |
| `-c 2 with filter 'icmp'` | Exactly two ICMP lines, then it exits by itself |

During development the two tools were also compared on 4 capture files x 8 output modes
(`-n`, `-t`, `-tt`, `-e`, `-S`, `-x`, `-xx`, `-e -x`) and 16 filters, including partial
captures, RARP and malformed frames; everything matches except IPv6, which we decode only briefly.

Run them:

    build/tests/test_tcpdump 2>/dev/null
    make check-tcpdump

### 9. HTTP proxy tests (apt, curl)

**Many connections at once** -- `build/tests/test_tcp_mux` (no root: two of our stacks wired
back to back through a socketpair, so ARP, handshakes, data and resets all really happen)

| Test case | Checks |
|---|---|
| `three_concurrent_connections` | Three clients connect to one listening port from different local ports; each message arrives on the matching server-side connection; replies and FINs; everything is freed afterwards |
| `reset_for_closed_port` | Connecting to a port nobody listens on gets a RST, and the connection fails at once |
| `gives_up_after_retransmissions` | With a silent peer, the connection is aborted once its SYN has been retransmitted more than 8 times |
| `pump_relays_data_and_fin` | 300 KB through a relay that only uses `mux_pump` (no buffer of its own), intact, with the FIN passed along |
| `abort_sends_rst` | `mux_abort` sends a RST and the peer's connection fails |

**The proxy on the real Internet** -- `make check-proxy` (needs `scripts/tap.sh start`; sudo for apt)

| Check | Shows |
|---|---|
| `HTTP GET` | `curl -x http://169.254.244.9:3128 http://cs144.keithw.org/hello` prints `Hello, CS144!` |
| `HTTPS CONNECT tunnel` | an HTTPS page from www.google.com through a `CONNECT` tunnel |
| `1.8 MB download identical to a direct one` | the SHA-256 of `Packages.gz` via the proxy equals a direct download |
| `4 parallel requests` | four downloads at once, all through our TCP |
| `error responses (502, 400)` | unknown host -> `502 Bad Gateway`; a request without an absolute URI -> `400 Bad Request` |
| `apt-get update` | apt fetches every source through the proxy (HTTP via `GET`, HTTPS via `CONNECT`) and succeeds |

Run them:

    build/tests/test_tcp_mux 2>/dev/null
    make check-proxy                     # SKIP_APT=1 make check-proxy skips the apt step

### 10. Manual experiments

See every Ethernet frame our stack sends and receives, including the ARP exchange:

    TAP_DEBUG=1 build/dnsget cs144.keithw.org

    TAP out: dst=ff:ff:ff:ff:ff:ff src=6a:9b:.. type=ARP REQUEST sender=6a:9b:../169.254.244.9 target=00:00:00:00:00:00/169.254.244.1
    TAP in:  dst=6a:9b:.. src=ba:a3:.. type=ARP REPLY sender=ba:a3:../169.254.244.1 target=6a:9b:../169.254.244.9
    TAP out: dst=ba:a3:.. src=6a:9b:.. type=IPv4 src=169.254.244.9 dst=8.8.8.8 ttl=128 len=62
    TAP in:  dst=6a:9b:.. src=ba:a3:.. type=IPv4 src=8.8.8.8 dst=169.254.244.9 ttl=111 len=78

Run a server on our stack and use it from the kernel (two terminals):

    build/tcp_ipv4 -l 0 9090              # our TCP server on 169.254.244.9:9090
    nc 169.254.244.9 9090                 # the kernel's TCP; type in either window
    ping 169.254.244.9                    # while the server runs, our ICMP answers
    ip neigh show dev tap144              # our MAC in the kernel's ARP table

Talk HTTP by hand, or with 20% loss in each direction:

    build/tcp_ipv4 cs144.keithw.org 80    # type a request, then press Enter twice
    printf 'GET /hello HTTP/1.1\r\nHost: cs144.keithw.org\r\nConnection: close\r\n\r\n' \
        | build/tcp_ipv4 -Lu 0.2 -Ld 0.2 cs144.keithw.org 80

UDP has no retransmission, so the app has to retry. An on-link address nobody owns shows
ARP being retried too (a new request after 5 s):

    build/dnsget no-such-host.invalid                         # rcode 3: no such name
    TAP_DEBUG=1 build/dnsget -s 169.254.244.77 cs144.keithw.org   # 4 attempts, 2 ARP requests

Watch the frames from the kernel's side (while one of the apps runs):

    sudo tcpdump -eni tap144

The virtual Internet by hand, in three terminals:

    build/fun_router interface:stanford:50.0.0.1:9050:127.0.0.1:2050 \
                     interface:ucla:80.0.0.1:9080:127.0.0.1:2080 \
                     route:50.0.0.0:8:stanford route:80.0.0.0:8:ucla
    build/tcp_eth_udp server 2050 50.0.0.1 50.9.8.7:80
    build/tcp_eth_udp client 2080 127.0.0.1:9080 80.0.0.1 80.6.5.4 50.9.8.7:80

### 11. Everything at once

    make && make check && make check-router && make check-tap && make check-cast && make check-rarp \
         && make check-tcpdump && make check-proxy

## Using tcpdump

`build/tcpdump` captures on one interface (default `tap144`) and prints one line per packet,
in the same format as the real tcpdump. Capturing needs root; reading files doesn't.

    sudo build/tcpdump -i tap144 -n                 # everything on our segment
    sudo build/tcpdump -i tap144 -n -e arp          # ARP with MAC addresses
    sudo build/tcpdump -i eth0 -n -c 10 tcp port 443   # any interface works
    sudo build/tcpdump -i tap144 -w trace.pcap      # save; open it in Wireshark, or:
    build/tcpdump -n -r trace.pcap 'udp and port 53'
    build/tcpdump -n -x -r trace.pcap icmp          # with hex dumps

| Option | Meaning |
|---|---|
| `-i iface` | interface to capture on (default `tap144`) |
| `-c count` | stop after this many matching packets |
| `-e` | show the Ethernet header: MACs, EtherType, frame length |
| `-n` | accepted for habit; names are never resolved |
| `-S` | absolute TCP sequence numbers (default: relative, like tcpdump) |
| `-t` / `-tt` | no timestamp / seconds since the epoch (default: time of day) |
| `-x` / `-xx` | hex dump from the network header / of the whole frame |
| `-p` | don't switch the interface to promiscuous mode |
| `-w file` / `-r file` | write / read a classic pcap file (`-` = stdout / stdin); `-U` flushes per packet |

Filter expressions: `arp rarp ip ip6 icmp igmp tcp udp`, `[src|dst] host ADDR`,
`[src|dst] port N`, `ether [src|dst] host MAC`, `broadcast`, `multicast`, combined with
`and`/`&&`, `or`/`||`, `not`/`!` and parentheses (`and` binds tighter than `or`).
Not supported: byte offsets (`tcp[13] & 2 != 0`), `net`, `portrange`, `less`/`greater`,
`vlan`, full IPv6 decoding, pcapng files, and other link types than Ethernet.

## Using the HTTP proxy (apt, curl)

### Starting it

`apt` and `curl` use the kernel's own TCP/IP, which goes out through `eth0` -- they can't be
pointed at `tap144` directly. Instead, run a proxy *on our stack* and tell them to use it:

    build/httpproxy                     # terminal 1: listens on 169.254.244.9:3128, logs requests

    # terminal 2:
    sudo apt -o Acquire::http::Proxy=http://169.254.244.9:3128/ \
             -o Acquire::https::Proxy=http://169.254.244.9:3128/ update
    curl -x http://169.254.244.9:3128 http://cs144.keithw.org/hello
    curl -x http://169.254.244.9:3128 https://www.google.com/

Every request then makes two TCP connections, both run by our code:

    apt --(kernel TCP)--> tap144 --> our TCP :3128 --> httpproxy --> our TCP --> tap144 --> kernel NAT --> eth0 --> mirror

The proxy prints one line per request, e.g.

    169.254.244.1:46242 GET http://archive.ubuntu.com/ubuntu/dists/noble-updates/main/binary-amd64/by-hash/SHA256/862b... -> HTTP/1.1 200 OK, 1549732 bytes in 9.9 s
    169.254.244.1:46264 CONNECT apt.llvm.org:443 -> 200 tunnel, 5896 bytes in 23.3 s

### Downloading files with curl

Keep `build/httpproxy` running in one terminal, then in another:

    # -x (or --proxy) for one command; -O keeps the remote file name, -o picks one
    curl -x http://169.254.244.9:3128 -O http://archive.ubuntu.com/ubuntu/dists/noble/Release
    curl -x http://169.254.244.9:3128 -o hello.txt http://cs144.keithw.org/hello

    # HTTPS works the same way (through a CONNECT tunnel); -L follows redirects
    curl -x http://169.254.244.9:3128 -L -o page.html https://github.com/

    # or set it once for this shell -- also used by wget, pip, git (over HTTP) and others
    export http_proxy=http://169.254.244.9:3128 https_proxy=http://169.254.244.9:3128
    curl -O http://archive.ubuntu.com/ubuntu/dists/noble/Release
    unset http_proxy https_proxy          # stop using the proxy

| Want | Add to curl |
|---|---|
| a progress bar | `-#` |
| fail on HTTP errors (404, 502) instead of saving the error page | `-f` |
| size and speed afterwards | `-w '%{size_download} bytes at %{speed_download} B/s\n'` |
| resume an interrupted download (the proxy passes `Range` through) | `-C -` |
| see the proxy conversation (`CONNECT`, `200 Connection established`) | `-v` |
| skip the proxy for some hosts | `--noproxy example.com` |

Notes:

* curl reads only the **lowercase** `http_proxy` (uppercase `HTTP_PROXY` is ignored, for
  security); `https_proxy` and `HTTPS_PROXY` both work.
* Each download shows up as a line in the proxy's terminal; `sudo build/tcpdump -i tap144 -n tcp`
  shows the packets.
* Expect about 150-200 KB/s: a 100 MB file takes around 10 minutes.
* `curl: (7) Failed to connect to 169.254.244.9 port 3128 ... No route to host` means the proxy
  isn't running: the kernel's ARP request for 169.254.244.9 went unanswered.

### How HTTPS goes through the proxy

For `http://` URLs the proxy reads and forwards the request itself. For `https://` it
can't -- the request is encrypted -- so the client asks the proxy for a raw tunnel instead
(the `CONNECT` method, RFC 9110):

    curl                                 httpproxy (our stack)                 www.google.com:443
      | CONNECT www.google.com:443 HTTP/1.1 |                                          |
      | Host: www.google.com:443            |                                          |
      |------------------------------------>| resolve, then mux_connect -------------->|  TCP handshake
      |  HTTP/1.1 200 Connection established|<------------------------------------------|
      |<------------------------------------|                                          |
      |  TLS ClientHello (server name: www.google.com) ... handshake ... encrypted HTTP |
      |<===================== relayed unchanged in both directions (mux_pump) ========>|

After the `200`, the proxy is just two `mux_pump` calls copying bytes between the two
connections until both sides close. The TLS handshake and certificate check happen between
curl and Google, end to end: the proxy never holds a key and can't read or change the
content (it would break the TLS integrity check). So HTTPS through this proxy is as secure as
without it.

What an observer on `tap144` (or the proxy itself) can still see -- checked by capturing
`curl -x ... https://www.google.com/robots.txt` with `build/tcpdump`:

| Visible | Not visible |
|---|---|
| the `CONNECT www.google.com:443` request, its `Host:` and `User-Agent:` headers | the URL path (`/robots.txt`), request headers, cookies |
| the proxy's `200 Connection established` | the response status and headers |
| the server name in the TLS ClientHello (SNI), on both TCP legs | the page content (`Disallow:`, which fills that file, appears 0 times in the capture) |
| how many bytes go each way, and when | |

The proxy's log line for a tunnel therefore says only `CONNECT host:443 -> 200 tunnel` and a
byte count. apt uses the same mechanism for its `https://` sources (e.g. `apt.llvm.org`).

### Making apt use it permanently

To make apt always use the proxy, put the two settings in `/etc/apt/apt.conf.d/99cs144-proxy`
(`Acquire::http::Proxy "http://169.254.244.9:3128/";`, same for `https`) -- but then
`apt` only works while `build/httpproxy` is running, so remove the file afterwards.

### Limits

About 150-200 KB/s per connection (530 KB/s directly from the same mirror), because
our TCP has no window scaling (at most 64 KB in flight per round trip) and advertises no MSS;
one request per client connection (`Connection: close`); host names are resolved by the
kernel's resolver; no proxy authentication.

## Troubleshooting

### `ioctl(TUNSETIFF, tap144) ...: Device or resource busy`

Another program already has `tap144` open. A TAP device accepts **one program at a time**:
each program *is* the host 169.254.244.9 with its own MAC address, so two can't share it.
Usually it's a `build/tcp_ipv4 -l ...` server still running in another terminal. To see who:

    for p in /proc/[0-9]*; do ls -l $p/fd 2>/dev/null | grep -q /dev/net/tun \
        && echo "${p#/proc/}: $(tr '\0' ' ' < $p/cmdline)"; done

Then pick one:

1. **Stop the other program** (Ctrl-C in its terminal), then run yours.
2. **Use the running server from the kernel side instead** -- that's what it is for:

       nc 169.254.244.9 9090

3. **Run both at once on a second TAP device.** `tapN` uses `169.254.(N+100).0/24`, so
   `tap145` is `169.254.245.0/24`; tell the app the device, its address and gateway:

       scripts/tap.sh start 145
       build/tcp_ipv4 -d tap145 -a 169.254.245.9 -g 169.254.245.1 cs144.keithw.org 80
       scripts/tap.sh stop 145            # when done

   (`webget` and `dnsget` always use `tap144`; only `tcp_ipv4` takes `-d`, `-a` and `-g`.)

### `ioctl(TUNSETIFF, tap144) ...: Operation not permitted`

The device doesn't exist, or belongs to another user. Run `scripts/tap.sh status`; if it is
missing, `scripts/tap.sh start` creates it owned by you.

### `open /dev/net/tun: No such file or directory`

The kernel's TUN/TAP driver isn't available (common in containers). The container needs
`/dev/net/tun` and the `NET_ADMIN` capability; this can't be fixed from inside it.

### `br-rarp is missing` or `ioctl(TUNSETIFF, tap-rarp-...)` fails

The RARP lab isn't set up: run `scripts/rarp_lab.sh start`. As with `tap144`, each of its
TAP ports can be used by one program at a time: `rarpd` on `tap-rarp-srv`, `rarp_client` on
`tap-rarp-cli`.

### `tcpdump: socket(AF_PACKET): Operation not permitted (run with sudo)`

Capturing needs the `CAP_NET_RAW` capability: `sudo build/tcpdump ...`. Reading a file
with `-r` needs no privileges.

### The system `/usr/bin/tcpdump` prints nothing, or injects text into the network

Ubuntu confines `/usr/bin/tcpdump` with AppArmor. In testing, when its output went to a
file it isn't allowed to write (for example under `/tmp/...` or a tool's capture file), it
printed nothing at all -- and once its error message even appeared *on tap144 as an Ethernet
frame*, apparently written to its own capture socket. Piping its output avoids this:

    sudo tcpdump -i tap144 -n | cat            # instead of: sudo tcpdump -i tap144 -n > file
    sudo tcpdump -i tap144 -w - | cat > x.pcap
    tcpdump -n -r - < x.pcap | cat

Our `build/tcpdump` has no such profile.

### `apt` or `curl` through the proxy: "Could not connect to 169.254.244.9:3128"

The proxy isn't running, or another program holds `tap144` (only one at a time -- see above),
so `httpproxy` exited at start. Run `build/httpproxy` in its own terminal and keep it open.

### An app hangs at "connecting..." or `dnsget` gets no reply

Run it with `TAP_DEBUG=1` to see the frames:

* no `TAP in: ... ARP REPLY` from 169.254.244.1: the device or its address is missing --
  check `scripts/tap.sh status`
* ARP works but no IPv4 replies come back: NAT or forwarding is missing -- `status` should
  show both NAT rules and `ip_forward = 1`; `scripts/tap.sh start` adds anything missing

## How it works

### TAP: a virtual Ethernet segment

`tap_host_open()` opens `/dev/net/tun` with `IFF_TAP | IFF_NO_PI` and attaches to `tap144`.
From then on each `read()` returns exactly one Ethernet frame that the kernel put on the
segment, and each `write()` puts one frame on it. (With `IFF_TUN` the kernel would hand over
bare IP packets and do the link layer itself.)

The segment has two hosts:

| | Kernel | Our stack |
|---|---|---|
| IP address | 169.254.244.1 (configured by `scripts/tap.sh`) | 169.254.244.9 (`TAP_DFLT_ADDRESS`) |
| MAC address | fixed for the device (`ip link show tap144`) | random, chosen by each process at start |
| Role | ordinary host, and our default gateway | ordinary host |

The kernel NATs traffic from 169.254.244.0/24 to its real interface, which is how our stack
reaches the Internet. When our program exits the TAP link loses carrier and the kernel
forgets our MAC, so each run starts with a fresh ARP exchange.

### `tap_host`: what the host's IP layer does

**Sending** (`tap_host_send`). Pick the next hop: if the destination is on our /24 it is the
destination itself, otherwise the gateway (169.254.244.1). Then `nic_send_datagram()`:
if the next hop's MAC is in the ARP cache the frame goes out at once; otherwise the
datagram is queued, one broadcast ARP request is sent, and the datagram leaves as soon as
the reply arrives.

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

**Opening the device** (`tap_open`) also waits, up to 2 s, until the kernel reports the link
up (and, for a bridge port, forwarding). Without that wait, the first frame written right
after attaching was lost in about 1 of 3 runs on the RARP bridge (7 of 20; 0 of 20 with it).

### A real ARP exchange, step by step

When `webget` starts, nothing knows anybody's MAC:

1. Our TCP sends a SYN to 171.64.65.14. That is off-subnet, so the next hop is 169.254.244.1.
   No ARP entry: the SYN is queued and we broadcast "who has 169.254.244.1? tell 169.254.244.9".
2. The kernel answers with its MAC. It also learns ours from our request.
3. Our NetworkInterface caches the kernel's MAC and releases the queued SYN in an Ethernet
   frame addressed to it. The kernel NATs it out to the Internet.
4. Replies come back to the kernel addressed to 169.254.244.9. If it didn't already know our
   MAC it would broadcast its own ARP request, which our NetworkInterface answers.
5. Entries expire after 30 s; both sides then ARP again.

### TCP

**The pieces.** A connection endpoint is a `tcp_peer` = a `tcp_sender` + a `tcp_receiver`.
Each owns a `byte_stream` (64 000 bytes by default): the sender reads the app's outbound
bytes from one, the receiver writes reassembled inbound bytes into the other. Every segment
carries both halves: the sender's data (`tcp_sender_message`: seqno, SYN, payload, FIN, RST)
and the receiver's feedback (`tcp_receiver_message`: ackno, window).

**The event loop.** There is no background thread. Every `tcp_socket_*` call (`tcp_socket.c`)
loops on `tcp_socket_step()` until it can return. One step:

1. `poll()` the TAP fd for up to 10 ms.
2. If a frame arrived: `tap_adapter` passes it through `tap_host_receive()` (ARP, ping handled
   there) and `tcp_unwrap_from_ip()`; a TCP message goes to `tcp_peer_receive()`.
3. Advance time: `tcp_peer_tick()` (retransmission timer) and `tap_host_tick()` (ARP expiry).

**Connecting** (`tcp_socket_connect`). The first `tcp_sender_push()` sends a SYN (the window
is assumed to be 1 until the peer speaks); the loop runs until the SYN is acknowledged.
A server (`tcp_socket_listen_and_accept`) sets `cfg.listening`: `tcp_unwrap_from_ip()` then
accepts the first SYN from anyone, records that peer's address and port, and filters on them
from then on. The server's reply carries its own SYN plus the ACK.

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

**Reliability.** Only the oldest unacknowledged segment has a timer. If no new ACK arrives
within the RTO (1 s by default), `tcp_sender_tick()` resends that one segment and doubles the
RTO (exponential backoff). A new ACK resets the RTO and the retransmission count. When the
peer's window is 0 the sender still sends one byte (a probe) and retransmits it without backoff.

**Flow control.** The window the receiver advertises is the free space in its inbound
`byte_stream` (at most 65 535). If the app stops reading, the window shrinks to 0 and the
sender stops; reading opens it again.

**Sequence numbers.** On the wire they are 32 bits and start at a random ISN; inside, every
position is a 64-bit absolute number (SYN = 0, first byte = 1). `wrap32()` / `unwrap32()`
convert, choosing the 64-bit value closest to what we expect next.

**Closing.** `tcp_socket_shutdown_write()` closes the outbound stream; the sender sends FIN once
all data is out. A peer stays active until both streams are finished and everything is
acknowledged. The side whose inbound stream ended *last* also lingers for 10 x RTO after
the last segment it received, so it can re-ACK a retransmitted FIN if its final ACK was lost.

**Not implemented:** congestion control (the sender uses the whole window), RTT measurement
(the RTO only doubles and resets), TCP options (MSS, window scaling, SACK), fast retransmit,
delayed ACKs, and explicit states like TIME_WAIT.

### UDP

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

Nothing is acknowledged or retransmitted, so a lost datagram is just gone. `dnsget` shows
what the application has to do instead: it sends one query, waits up to 2 s for a reply that
comes from the server's port 53 and carries the same random 16-bit query ID, and tries 4
times. The 4th attempt comes after the NetworkInterface's 5 s ARP timeout, so even a lost
ARP request gets retried.

### TCP vs UDP in this code

| | TCP | UDP |
|---|---|---|
| Header | 20 bytes (`tcp_segment.c`) | 8 bytes (`udp.c`) |
| State per connection | sender + receiver + two 64 KB streams + retransmission queue | a local port |
| Lost packet | retransmitted by `tcp_sender_tick` | the app notices (timeout) and retries |
| Reordering | fixed by the `reassembler` | the app sees datagrams as they arrive |
| Too fast for the receiver | window shrinks, sender waits | datagrams are dropped |
| Socket code | `tcp_socket.c`: event loop that must keep running | `udp_socket.c`: one send, or one receive |
| Checksum | same Internet checksum over the same IP pseudo-header | same |

### ICMP echo: ping in both directions

ICMP rides directly on IP (protocol 1), with no ports. An echo message is: type (8 request,
0 reply), code 0, a checksum over the whole ICMP message (no pseudo-header), an identifier,
a sequence number, and data that the reply must echo unchanged.

* **Answering** (`icmp_make_echo_reply`, called from `tap_host_receive`): validate the request,
  copy it, change the type to 0, recompute the checksum, swap the IP addresses, send it.
* **Sending** (`apps/ping.c`): every interval, `icmp_make_echo_request` builds a request whose
  first 8 data bytes are the send time, and `tap_host_send` sends it (ARP for the gateway first,
  if needed). Replies come back through `tap_host_receive`; `icmp_parse_echo_reply` checks the
  checksum, the identifier (random per run, so other pings are ignored) and the source address,
  and the RTT is "now minus the time in the echoed data". Like UDP there is no retransmission:
  a lost request or reply is just counted as loss.

### Broadcast and multicast

**Sending** (`tap_host_send`) first classifies the destination:

    255.255.255.255, or our subnet's .255   -> broadcast:  Ethernet ff:ff:ff:ff:ff:ff
    224.0.0.0 - 239.255.255.255             -> multicast:  Ethernet 01:00:5e + low 23 bits
    anything else                           -> unicast:    ARP for it, or for the gateway

Broadcast and multicast MAC addresses are fixed, so no ARP is needed
(`nic_send_datagram_to`). Multicast is sent with TTL 1, so it stays on the link.

**Receiving** is a two-stage filter, because the Ethernet mapping loses information
(32 groups share each multicast MAC):

1. `nic_recv_frame` accepts a frame if its destination MAC is ours, broadcast, or a multicast
   MAC we joined (`nic_join_multicast`, with a count per MAC).
2. `tap_host_receive` then checks the IP destination: our address; a broadcast address; or a
   multicast group we are in. Only UDP is delivered for broadcast and multicast (TCP is
   unicast-only); pings to them are ignored; anything we sent ourselves is dropped.

**Joining a group** (`tap_host_join_group`) adds its MAC to the filter and sends an IGMPv2
membership report, so that multicast routers (and switches that "snoop" IGMP) know to send
the group's traffic to this link. The last leave removes the MAC and sends an IGMPv2 leave
to 224.0.0.2. A membership query from a router gets a report for each matching group.
Simplifications: reports are sent at once (RFC 2236 spreads them over a random delay and
suppresses duplicates), and without the IP Router Alert option, which our IPv4 code doesn't
support. The Linux kernel on tap144 is a host, not a multicast router, so it never queries.

**The router** never forwards 255.255.255.255 (broadcasts stay on their link) or multicast
(that would need a multicast routing protocol).

### Many connections at once: `tcp_mux`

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

Reads and writes only touch a connection's byte streams, so nothing blocks. `mux_pump(a, b)`
moves bytes from `a`'s inbound stream straight into `b`'s outbound stream and passes the FIN
along -- the whole data path of a proxy. Because our TCP only reports its window when it
sends something, `mux_read`/`mux_pump` send a **window update** when they free up a nearly
full receive buffer, so the sender doesn't sit waiting for its persist timer.

### The HTTP proxy

Each client connection is a small state machine in one event loop:

1. **Reading the request** until the blank line ending the head.
2. `GET http://host/path`: resolve the host, `mux_connect`, and forward `GET /path` with the
   headers rewritten (`Proxy-Connection`/`Connection`/`Keep-Alive` removed, `Connection: close`
   added). `CONNECT host:443`: connect, then reply `200 Connection established`.
3. **Relaying**: `mux_pump` in both directions until all data is delivered both ways; then
   both connections are released (and finish closing on their own).

Errors become HTTP responses (`400`, `502`, `431`); a session idle for 2 minutes is dropped.

### tcpdump: how capturing works

`socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL))` gives a socket that receives a copy of every
frame on the interface it is bound to (`bind` with the interface index), in both directions,
Ethernet header included. This is what libpcap does underneath the real tcpdump. Each
`recv` returns one frame (`MSG_TRUNC` reports its real length), `ioctl(SIOCGSTAMP)` gives the
kernel's receive timestamp, `PACKET_ADD_MEMBERSHIP` with `PACKET_MR_PROMISC` turns on
promiscuous mode, and `getsockopt(PACKET_STATISTICS)` reports drops at the end.

Each frame then goes through `dissect()` (find the layers, without rejecting bad checksums --
a sniffer must show what's really on the wire), the filter, and `dissect_print()`.

**Relative TCP sequence numbers** follow tcpdump's rule exactly: only segments with the ACK
flag take part; the first one seen for a conversation (or any SYN) is printed as is and
records two base numbers; later segments print their sequence and ack numbers minus those
bases. Which base applies to which direction is decided by comparing the port numbers.
So a capture that starts mid-connection shows `ack <absolute>` once, then `seq 0:66`-style
numbers -- just as the real tool does.

### RARP: asking for your own IP

    client (knows only its MAC)                     rarpd (has a MAC -> IP table)
      RARP request, broadcast  ------------------>  is the target MAC in my table?
      "sender=me, target=me, IPs unknown"            no  -> stay silent (maybe another server knows)
                                                    yes -> RARP reply, unicast to the client:
      <------------------------------------------   "sender=server MAC/IP, target=client MAC/IP"
      client: target MAC is mine -> that's my IP

The message is byte-for-byte the ARP layout (`arp_message`), but in a frame with EtherType
0x8035 and opcodes 3 (request) and 4 (reply), so ordinary ARP code ignores it. Both programs
read and write raw frames with `tap_open()` -- there is no IP layer yet, which is the point.
The client retries once a second, since nothing guarantees delivery. DHCP replaced RARP
because RARP works only within one Ethernet segment and can't carry anything but the address
(no netmask, gateway or DNS server).

### The virtual Internet (Ethernet over UDP)

`tcp_eth_udp` and `fun_router` don't use TAP: each process carries its Ethernet frames inside
ordinary kernel UDP datagrams, so several processes on one machine can form a network with
any addresses you like. Every packet then has two sets of addresses:

    outer (kernel):  IP 127.0.0.1 -> 127.0.0.1, UDP 2080 -> 9080       "physical" cable
    inner (ours):    Ethernet MAC -> MAC, IP 80.6.5.4 -> 50.9.8.7, TCP   "virtual" network

`fun_router` has one NetworkInterface and one UDP socket per interface. Each loop iteration:
`poll()` all sockets; parse each arriving payload as an Ethernet frame and call
`nic_recv_frame()`; tick every interface (at 5x speed); then `router_route()`, which drops
datagrams whose TTL would reach 0 or that match no route, otherwise picks the longest
matching prefix, decrements the TTL, recomputes the checksum and sends the datagram out of
the chosen interface (to the route's next hop, or directly to the destination). A forwarded
packet gets a new Ethernet header at every hop; the inner IP addresses stay the same.

## Credits

The design -- ByteStream, Reassembler, Wrap32, TCPReceiver, TCPSender, TCPPeer,
NetworkInterface, Router, and the checkpoint-7 `tcp_eth_udp` / `fun_router` virtual network --
follows Stanford's **CS144: Introduction to Computer Networking** and its lab project by
Keith Winstein and the CS144 staff -- called *Minnow* in earlier offerings and *imp* in the
2026 version this code follows (`github.com/CS144/imp`, where the TCP socket is
`TCPImpSocket`; earlier versions had `TCPMinnowSocket`). This repository is an independent C rewrite and
extension: it contains no CS144 source files.

`scripts/tap.sh` began as an adaptation of CS144's `scripts/tun.sh` (the `ip tuntap` and
`iptables` NAT commands) and has since been rewritten for TAP; the CS144 repositories carry
no license file, so if you redistribute this project, check that script yourself.

### AI assistance

This repository was created with the assistance of **Claude Opus 5.5**, Anthropic's AI model,
used as a coding agent. It wrote most of the source code, tests, scripts and this README,
working step by step under the author's direction: the author chose what to build, asked the
questions, and reviewed and committed the results. Behaviour was checked by running the tests
described above -- including comparisons with the system `tcpdump` and real traffic such as
`apt update` -- rather than taken on trust; as with any code, review it before relying on it.

## Relation to the C++ CS144 project

* **TAP instead of TUN.** CS144 uses a TUN device for its real-Internet tests, so the
  kernel does the link layer and the NetworkInterface/ARP code only runs in the simulated
  checkpoint-7 network. Here our Ethernet and ARP code is on the path for every packet.
* **Added:** UDP, ICMP echo (answering and sending, with a `ping` app), IP broadcast and
  multicast with IGMPv2 (`udpcast` app), RARP (server and client over a Linux bridge), a host
  layer (`tap_host`) with next-hop selection, many TCP connections per process (`tcp_mux`),
  `dnsget`, a `tcpdump`, and an HTTP proxy that carries `apt update`.
* **One thread.** The C++ socket runs TCP in a background thread; here TCP runs inside the
  `tcp_socket_*` calls, each looping on `poll()` with a 10 ms timeout.
* **ByteStream is a ring buffer**, so `bs_peek()` may return less than everything buffered.
* **Reassembler** stores pending bytes in a ring indexed by `stream index % capacity`.
* **Ownership is explicit**: messages own their payload; `*_free()` releases memory.
* **IP options** are parsed and dropped. **Loss simulation** (`-Lu`/`-Ld`) lives in `tcp_socket`.
* Not ported: `tcp_native`, `ip_raw`, the stream-copy helpers, and the C++ test suites
  one-for-one; `tests/` has new tests covering the same behaviour.

## License

This program is free software; you can redistribute it and/or modify it under the terms of
the GNU General Public License **version 2 only** (GPL-2.0-only), the license of the Linux
kernel, as published by the Free Software Foundation. It is distributed in the hope that it
will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See [LICENSE](LICENSE) for the full text.

Every source file starts with an `SPDX-License-Identifier: GPL-2.0-only` line, as in the
kernel.
