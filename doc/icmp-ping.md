# ICMP and ping

Our stack answers pings, and `build/ping` sends them. [Back to README](../README.md)

## How it works

ICMP rides directly on IP (protocol 1), with no ports.

An echo message is: type (8 request, 0 reply), code 0, a checksum over the whole ICMP message
(no pseudo-header), an identifier, a sequence number, and data that the reply must echo
unchanged.

* **Answering** (`icmp_make_echo_reply`, called from `tap_host_receive`): validate the request,
  copy it, change the type to 0, recompute the checksum, swap the IP addresses, send it.
* **Sending** (`apps/ping.c`): every interval, `icmp_make_echo_request` builds a request whose
first 8 data bytes are the send time, and `tap_host_send` sends it (ARP for the gateway first,
if needed).

A ping to `localhost` (any 127.0.0.0/8) or to our own IP never leaves the program: it is
looped back inside `tap_host`, answered there, and its reply looped back too, as Linux does
over `lo` (see [Loopback](architecture.md#loopback-packets-to-ourselves)).

Replies come back through `tap_host_receive`; `icmp_parse_echo_reply` checks the checksum, the
identifier (random per run, so other pings are ignored) and the source address, and the RTT is
"now minus the time in the echoed data".

Like UDP there is no retransmission: a lost request or reply is just counted as loss.

## Tests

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
| `ping_localhost_loops_back` | A ping to 127.0.0.1 or 127.5.5.5 (from 127.0.0.1) is answered inside, the reply comes back to the caller, and no frame reaches the link |
| `ping_own_address_loops_back` | The same for a ping to our own 169.254.244.9 |
| `drops_loopback_martians_from_the_link` | A ping *from* 127.0.0.1 arriving on the link gets no answer |

**The real kernel and the Internet** -- `make check-tap`

| Check | Shows |
|---|---|
| `tap: our ping PASSED` | `build/ping -c 3 8.8.8.8` gets at least 2 of 3 replies (one real loss is tolerated): our requests travel tap144 -> NAT -> Internet and the replies come back |
| `tap: kernel ping PASSED` | The kernel's `ping 169.254.244.9` gets 3 replies from our ICMP code |
| `tap: loopback PASSED` | `build/ping localhost` and `build/ping 169.254.244.9` get 3/3 replies, and the system tcpdump sees nothing on tap144 |

Run them:

    build/tests/test_icmp
    build/tests/test_tap_host 2>/dev/null
    make check-tap                                 # needs scripts/tap.sh start

Try it yourself:

    build/ping -c 3 www.google.com                 # our stack pings Google
    TAP_DEBUG=1 build/ping -c 1 www.google.com     # ARP for the gateway, then the echo frames
    build/ping -c 2 -W 1 192.0.2.1                 # nobody answers: 100% loss, exit status 1
    build/ping -c 3 localhost                      # looped back: from 127.0.0.1, ttl 64, ~0.01 ms
    TAP_DEBUG=1 build/ping -c 1 localhost          # LOOP: lines, and no TAP frames at all
    ping 169.254.244.9                             # the kernel pings us (while any app runs)
