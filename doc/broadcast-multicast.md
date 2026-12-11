# Broadcast and multicast

IP broadcast, IPv4 multicast and IGMPv2, with the `udpcast` tool. [Back to README](../README.md)

## How it works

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
membership report, so that multicast routers (and switches that "snoop" IGMP) know to send the
group's traffic to this link.

The last leave removes the MAC and sends an IGMPv2 leave to 224.0.0.2.

A membership query from a router gets a report for each matching group.

Simplifications: reports are sent at once (RFC 2236 spreads them over a random delay and
suppresses duplicates), and without the IP Router Alert option, which our IPv4 code doesn't
support.

The Linux kernel on tap144 is a host, not a multicast router, so it never queries.

**The router** never forwards 255.255.255.255 (broadcasts stay on their link) or multicast
(that would need a multicast routing protocol).

## Tests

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
