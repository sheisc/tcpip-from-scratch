# ARP and RARP

ARP finds the MAC address for an IP address; RARP does the reverse. [Back to README](../README.md)

## How ARP works here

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

## ARP tests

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

## How RARP works

    client (knows only its MAC)                     rarpd (has a MAC -> IP table)
      RARP request, broadcast  ------------------>  is the target MAC in my table?
      "sender=me, target=me, IPs unknown"            no  -> stay silent (maybe another server knows)
                                                    yes -> RARP reply, unicast to the client:
      <------------------------------------------   "sender=server MAC/IP, target=client MAC/IP"
      client: target MAC is mine -> that's my IP

The message is byte-for-byte the ARP layout (`arp_message`), but in a frame with EtherType
0x8035 and opcodes 3 (request) and 4 (reply), so ordinary ARP code ignores it.

Both programs read and write raw frames with `tap_open()` -- there is no IP layer yet, which is
the point.

The client retries once a second, since nothing guarantees delivery.

DHCP replaced RARP because RARP works only within one Ethernet segment and can't carry anything
but the address (no netmask, gateway or DNS server).

## RARP tests

RARP (RFC 903) is the reverse of ARP: a host that knows only its MAC asks "what is my IP?", and
a RARP server with a MAC -> IP table answers.

The Linux kernel no longer has a RARP server, so both sides are ours, and they talk over a
**Linux bridge** (a software Ethernet switch) with one TAP port each:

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
