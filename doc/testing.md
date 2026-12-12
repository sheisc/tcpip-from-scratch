# Building and testing

How to build the project and run its tests. Tests for individual protocols and tools are described on their own pages (linked below). [Back to README](../README.md)

All results on this page come from **Ubuntu 24.04.4 LTS** (x86_64, Linux 7.0.0, GCC 13.3.0,
GNU Make 4.3) in a container; nothing has been tested on other systems.

## Build

    make              # library, apps (build/*) and tests (build/tests/*)
    make clean        # remove build/

Unit tests are compiled with AddressSanitizer and UndefinedBehaviorSanitizer.

## Code style

The C sources use **4-space indentation**, spaces inside parentheses and lines of at most 116
columns, as described by `.clang-format` (based on CS144's, with a wider indent).

To reformat after editing:

    clang-format-21 -i src/*.[ch] apps/*.c tests/*.[ch]

The code was formatted with **clang-format 21** (package `clang-format-21` from the LLVM
repository, apt.llvm.org).

Other versions disagree on some constructs: Ubuntu 24.04's own `clang-format` (version 18)
would reformat 15 files slightly differently, so use version 21 to avoid unrelated changes.

`clang-format-21 --dry-run -Werror src/*.[ch] apps/*.c tests/*.[ch]` checks without changing
anything.

## 1. Unit tests (no root, no network)

    make check

Runs every test program and prints one summary line each.

### Listing the test cases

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

### The test programs and their cases

| Program | Test cases |
|---|---|
| `test_byte_stream` | `basics`, `one_write`, `capacity_limits_push`, `push_after_close_is_ignored`, `push_after_error_still_works`, `ring_wraparound`, `stress_random` |
| `test_reassembler` | `in_order`, `holes`, `overlapping_and_duplicates`, `capacity_discards`, `last_beyond_capacity_does_not_close`, `empty_last`, `random_shuffle` |
| `test_wrap32` | `wrap`, `unwrap`, `roundtrip_random` |
| `test_tcp_receiver` | `connect`, `data_before_syn_is_ignored`, `transmit_and_reorder`, `segment_at_isn_without_syn_is_invalid`, `window_shrinks_and_grows`, `window_is_the_free_space_in_bytes`, `fin_is_acknowledged`, `rst_sets_error` |
| `test_tcp_sender` | `connect_sends_syn`, `syn_and_fin_together`, `payload_split_by_max_size_and_window`, `retransmit_with_backoff`, `only_oldest_segment_is_retransmitted`, `impossible_ackno_is_ignored`, `zero_window_probe_without_backoff`, `fin_waits_for_window`, `error_sets_rst` |
| `test_wire` | `checksum_known_ipv4_header`, `checksum_odd_length`, `ipv4_roundtrip_and_corruption`, `tcp_in_ip_roundtrip`, `listening_locks_onto_first_syn`, `ethernet_and_arp_roundtrip` |
| `test_udp` | `udp_in_ip_roundtrip`, `udp_checksum_detects_corruption`, `udp_zero_checksum_means_none`, `udp_length_field_is_checked`, `dns_query_format`, `dns_parse_cname_and_compression`, `dns_parse_errors` |
| `test_icmp` | `echo_request_format`, `request_reply_roundtrip`, `reply_parser_rejects_bad_messages`, `reply_maker_rejects_bad_requests` |
| `test_cast` | `multicast_mac_mapping`, `classify_destinations`, `send_broadcast_and_multicast_without_arp`, `receive_broadcast`, `multicast_receive_filter`, `igmp_report_and_leave`, `igmp_answers_queries`, `no_reply_to_broadcast_or_multicast_ping` |
| `test_congestion` | `initial_window_is_ten_segments`, `window_is_min_of_receiver_and_congestion`, `slow_start_grows_one_segment_per_ack`, `congestion_avoidance_grows_slowly`, `fast_retransmit_and_recovery`, `only_pure_acks_count_as_duplicates`, `timeout_restarts_from_one_segment`, `zero_window_probe_is_not_congestion`, `bottleneck_congestion_control_cuts_drops` |
| `test_tcp_options` | `syn_options_on_the_wire`, `parses_linux_style_syn_options`, `handshake_negotiates_mss_and_window_scaling`, `no_scaling_when_the_peer_refuses`, `passive_side_answers_only_if_offered`, `mss_defaults_to_536_without_the_option`, `window_scale_fits_the_buffer` |
| `test_tcp_mux` | `three_concurrent_connections`, `reset_for_closed_port`, `gives_up_after_retransmissions`, `pump_relays_data_and_fin`, `abort_sends_rst`, `connection_over_loopback`, `loopback_closed_port_refused` |
| `test_tcpdump` | `prints_arp_and_rarp`, `prints_icmp_udp_igmp`, `prints_dns`, `prints_tcp_with_relative_sequence_numbers`, `prints_unknown_ethertype_as_hex`, `hex_dump_format`, `filter_primitives_and_logic`, `filter_syntax_errors`, `pcap_roundtrip_and_byte_orders` |
| `test_rarp` | `request_format`, `server_answers_known_mac`, `server_stays_silent`, `client_ignores_other_replies`, `mac_address_parsing` |
| `test_network` | `arp_then_send`, `pending_request_expires`, `answers_arp_requests_for_our_ip`, `receive_filters_by_mac`, `learns_from_request_for_other_ip`, `refreshes_changed_mac`, `ignores_arp_reply_for_other_mac`, `router_longest_prefix_match`, `router_drops_broadcast_and_multicast` |
| `test_tap_host` | `answers_kernel_arp_request`, `next_hop_uses_gateway_or_neighbor`, `answers_ping`, `delivers_tcp_udp_for_us_only`, `delivers_echo_reply_to_caller`, `source_address_for_loopback`, `ping_localhost_loops_back`, `ping_own_address_loops_back`, `udp_to_ourselves_loops_back`, `loopback_queue_full_drops`, `drops_loopback_martians_from_the_link` |
| `test_tcp_end_to_end` | `perfect_link`, `lossy_link`, `lossy_reordering_link`, `tiny_transfer` |

Only failing checks are printed; there is no mode that lists every passing `CHECK`.

## 2. The real kernel and the real Internet, over TAP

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
| the kernel's TCP client (`tcp_native`) talks to our server (`tcp_ipv4 -l`) | Linux's TCP and ours interoperate, data both ways, clean close |
| our TCP client (`tcp_ipv4`) talks to the kernel's server (`tcp_native -l`) | ... and the other way round |
| our `ping localhost` and `ping 169.254.244.9` get 3/3 replies; `tcp_ipv4 127.0.0.1 80` is refused within 2 s; the system tcpdump sees nothing on tap144 meanwhile | loopback, like Linux's `lo` (see [Loopback](architecture.md#loopback-packets-to-ourselves)) |

Each check prints one `tap: ... PASSED` line, or `FAILED:` with what went wrong.

To see the individual Ethernet frames behind any of them, run that app by hand with
`TAP_DEBUG=1` (see "Manual experiments" below), e.g.
`TAP_DEBUG=1 build/webget cs144.keithw.org /hello`.

`scripts/tap.sh status` shows the device, its address and NAT rules (`DOWN` just means no
program has it open). Remove everything with `scripts/tap.sh stop`.

## 3. Virtual Internet on localhost (no root)

    make check-router

Starts `fun_router` and two `tcp_eth_udp` endpoints, sends 100 KB each way through the
router, and checks the data, ARP and a clean close.

## 4. Tests by topic

Each of these has its own page with the test cases, how to run them, and how the feature works:

* [ARP and RARP](arp-rarp.md) -- `test_wire`, `test_network`, `test_tap_host`, `test_rarp`, `make check-rarp`
* [ICMP and ping](icmp-ping.md) -- `test_icmp`, `test_tap_host`, part of `make check-tap`
* [Broadcast and multicast](broadcast-multicast.md) -- `test_cast`, `make check-cast`
* [tcpdump](tcpdump.md) -- `test_tcpdump`, `make check-tcpdump`
* [HTTP proxy](http-proxy.md) -- `test_tcp_mux`, `make check-proxy`
* [Raw sockets (`ip_raw`)](architecture.md#three-ways-to-put-a-packet-on-the-network) -- `make check-raw`

## 5. Manual experiments

See every Ethernet frame our stack sends and receives, including the ARP exchange:

    TAP_DEBUG=1 build/dnsget cs144.keithw.org

    TAP out: dst=ff:ff:ff:ff:ff:ff src=6a:9b:.. type=ARP REQUEST sender=6a:9b:../169.254.244.9 target=00:00:00:00:00:00/169.254.244.1
    TAP in:  dst=6a:9b:.. src=ba:a3:.. type=ARP REPLY sender=ba:a3:../169.254.244.1 target=6a:9b:../169.254.244.9
    TAP out: dst=ba:a3:.. src=6a:9b:.. type=IPv4 src=169.254.244.9 dst=8.8.8.8 ttl=128 len=62
    TAP in:  dst=6a:9b:.. src=ba:a3:.. type=IPv4 src=8.8.8.8 dst=169.254.244.9 ttl=111 len=78

Run a server on our stack and use it from the kernel (two terminals):

    build/tcp_ipv4 -l 0 9090              # our TCP server on 169.254.244.9:9090
    build/tcp_native 169.254.244.9 9090   # the kernel's TCP (or: nc 169.254.244.9 9090); type in either window
    ping 169.254.244.9                    # while the server runs, our ICMP answers
    ip neigh show dev tap144              # our MAC in the kernel's ARP table

Or the other way round, our TCP as the client and the kernel's as the server:

    build/tcp_native -l 169.254.244.1 9091   # the kernel's TCP server, on its tap144 address
    build/tcp_ipv4 169.254.244.1 9091        # our TCP client; type in either window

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

## 6. Everything at once

The live tests need two sets of devices. A reboot removes both, so create them once per boot
(both scripts ask for sudo and are safe to repeat):

    scripts/tap.sh start              # tap144: check-tap, check-cast, check-tcpdump, check-proxy, check-raw
    scripts/rarp_lab.sh start         # br-rarp and its two ports: check-rarp

Without them, `make check-tap` stops at once with `tap144 is missing: run 'scripts/tap.sh start'
first` (and `make check-rarp` with `br-rarp is missing`). `make check` and `make check-router`
need neither.

Then:

    make && make check && make check-router && make check-tap && make check-cast && make check-rarp \
         && make check-tcpdump && make check-proxy && make check-raw


```sh
tcpip-from-scratch$ scripts/tap.sh start
tap144: already exists

tcpip-from-scratch$ scripts/rarp_lab.sh start
br-rarp: ready -- ports tap-rarp-srv tap-rarp-cli

tcpip-from-scratch$ make && make check && make check-router && make check-tap && make check-cast && make check-rarp \
     && make check-tcpdump && make check-proxy && make check-raw

make: Nothing to be done for 'all'.
test_byte_stream: all 30 checks passed
test_cast: all 91 checks passed
test_congestion: all 41 checks passed
test_icmp: all 26 checks passed
test_network: all 48 checks passed
test_rarp: all 37 checks passed
test_reassembler: all 27 checks passed
test_tap_host: all 117 checks passed
test_tcp_end_to_end: all 28 checks passed
test_tcp_mux: all 51 checks passed
test_tcp_options: all 42 checks passed
test_tcp_receiver: all 19 checks passed
test_tcp_sender: all 43 checks passed
test_tcpdump: all 70 checks passed
test_udp: all 36 checks passed
test_wire: all 35 checks passed
test_wrap32: all 12 checks passed
tests/router_t.sh
router: PASSED (299 IPv4 frames routed)
tests/tap_t.sh
tap: webget PASSED
tap: dnsget PASSED (cs144.keithw.org -> 171.64.65.14)
tap: our ping PASSED (3/3 replies from 8.8.8.8)
tap: kernel ping PASSED (3 received)
tap: ARP PASSED (kernel learned 169.254.244.9 is at 5e:b0:dc:a8:fa:3b)
tap: kernel TCP client <-> our TCP server PASSED
tap: our TCP client <-> kernel TCP server PASSED
tap: loopback PASSED (ping localhost and 169.254.244.9 3/3, closed 127.0.0.1:80 refused in 5 ms, nothing on tap144)
tests/cast_t.sh
cast: our broadcast to 255.255.255.255 -> kernel PASSED
cast: our broadcast to 169.254.244.255 -> kernel PASSED
cast: our multicast to 239.1.2.3 -> kernel (which joined) PASSED
cast: kernel subnet broadcast -> our stack PASSED
cast: kernel limited broadcast -> our stack PASSED
cast: kernel multicast -> our stack (joined 239.1.2.3) PASSED
cast: kernel multicast -> our stack (NOT joined) filtered PASSED
cast: no reply to a broadcast ping PASSED
tests/rarp_t.sh
rarp: known MAC PASSED (02:00:00:00:00:42 is 10.144.0.42 (answered by 10.144.0.1, de:6f:5a:d4:e6:7d))
rarp: second MAC PASSED (02:00:00:00:00:43 is 10.144.0.43)
rarp: unknown MAC PASSED (server saw it, stayed silent, client gave up)
tests/tcpdump_t.sh
tcpdump: live capture PASSED (25 packets: ARP, ICMP, DNS, UDP broadcast, TCP/HTTP)
tcpdump: live output identical to the system tcpdump PASSED (25 lines)
tcpdump: our -w file read by the system tcpdump PASSED (25 packets)
tcpdump: system -w file read by ours PASSED (25 packets)
tcpdump: -c 2 with filter 'icmp' PASSED
tests/proxy_t.sh
proxy: HTTP GET PASSED
proxy: HTTPS CONNECT tunnel PASSED
proxy: 1.8 MB download identical to a direct one PASSED
proxy: 4 parallel requests PASSED
proxy: error responses (502, 400) PASSED
proxy: apt-get update PASSED (nothing new; 9 Ubuntu requests via our TCP)
tests/ip_raw_t.sh
raw: kernel UDP socket received our datagram PASSED
raw: bytes on the wire identical to the bytes we built PASSED (45-byte)
raw: kernel routed it through tap144 to our stack PASSED

```