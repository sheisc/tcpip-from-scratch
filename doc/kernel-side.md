# The kernel side: tap144, forwarding and NAT

[Back to README](../README.md)

The bottom box of the [architecture diagram](../README.md#protocol-stack-layers) says:

    Linux kernel side: tap144 169.254.244.1/24 (scripts/tap.sh start)
    an Ethernet host on the segment + our default router (ip_forward=1)
    NAT: CONNMARK traffic from 169.254.244.0/24, MASQUERADE marked conns
    out through the kernel's default route -> Internet

This page explains each line: what the kernel does with the frames our stack writes to the TAP
device, and how they reach the Internet. Everything here is set up by
[`scripts/tap.sh`](../scripts/tap.sh).

**On this page**

* [tap144: the kernel's end of the cable](#tap144-the-kernels-end-of-the-cable)
* [An Ethernet host and our default router](#an-ethernet-host-and-our-default-router)
* [NAT: CONNMARK, then MASQUERADE](#nat-connmark-then-masquerade)
* [Out through the kernel's default route](#out-through-the-kernels-default-route)
* [One ping, end to end](#one-ping-end-to-end)
* [Checking the setup](#checking-the-setup)

## tap144: the kernel's end of the cable

A TAP device is a virtual Ethernet cable with two ends:

* **Our end** is a file descriptor: our program opens `/dev/net/tun` in TAP mode, and each
  `read()` or `write()` is one whole Ethernet frame (see
  [The TAP device in code](architecture.md#the-tap-device-in-code)).
* **The kernel's end** is an ordinary network interface named `tap144`, visible in `ip a`.

`scripts/tap.sh start` (default N = 144) creates the device and gives the kernel's end an
address:

    ip tuntap add mode tap user "$SUDO_USER" name tap144
    ip addr add 169.254.244.1/24 dev tap144
    ip link set dev tap144 up

The address is `169.254.(N+100).1`, so tap144 gets 169.254.244.1. The `/24` makes
169.254.244.0 - 169.254.244.255 one subnet, the segment both sides are on. Our stack uses
169.254.244.9 on it (`TAP_DFLT_ADDRESS` in [`tap_host.h`](../src/tap_host.h)).

## An Ethernet host and our default router

On this segment the kernel plays two roles at once.

**An Ethernet host.** The kernel is a neighbour on the same link, like a second computer on the
same switch. Our stack and the kernel learn each other's MAC addresses with real ARP; see
[Two hosts on a virtual Ethernet segment](architecture.md#two-hosts-on-a-virtual-ethernet-segment).

**Our default router.** Our stack's gateway is 169.254.244.1 (`TAP_DFLT_GATEWAY`). When
`tap_host` sends to an address outside 169.254.244.0/24, such as 8.8.8.8, it picks the gateway
as the next hop, so the frame goes to tap144's MAC address while the IP destination stays
8.8.8.8.

**`ip_forward=1`.** By default Linux drops IP packets that are not addressed to one of its own
addresses. The script turns forwarding on:

    echo 1 > /proc/sys/net/ipv4/ip_forward

Now a packet that comes in on tap144 for 8.8.8.8 is routed out of another interface instead of
being dropped. This is what makes the kernel a router and not just a host.

This setting is system-wide, and `scripts/tap.sh stop` leaves it on.

## NAT: CONNMARK, then MASQUERADE

Forwarding alone is not enough. 169.254.0.0/16 is a link-local range: no router on the Internet
knows how to reach 169.254.244.9, so replies would never come back. NAT (network address
translation) fixes this by giving our packets the machine's own address as they leave.

The script adds two rules to the `nat` table:

    iptables -t nat -A PREROUTING  -s 169.254.244.0/24 -j CONNMARK --set-mark 244
    iptables -t nat -A POSTROUTING -j MASQUERADE -m connmark --mark 244

**CONNMARK in PREROUTING.** PREROUTING sees packets as they arrive, before the routing
decision. When a packet from 169.254.244.0/24 starts a new connection, the kernel puts the
mark 244 (`N + 100`) on that connection in its connection-tracking table (conntrack). The mark
belongs to the connection, not to one packet, so every later packet of it carries the mark too.

**MASQUERADE in POSTROUTING.** POSTROUTING sees packets just before they leave an interface.
For connections with mark 244, MASQUERADE replaces the source address 169.254.244.9 with the
address of the outgoing interface (changing the source port too if needed). Conntrack remembers
this mapping, and when a reply arrives it reverses it: the destination goes back to
169.254.244.9, and the reply is routed out of tap144 to our stack.

"Connection" here is conntrack's idea of one: a TCP connection, a UDP exchange between two
address/port pairs, or a ping's echo requests and replies. The `nat` table is only consulted
for the first packet of each connection; the rest follow the recorded mapping.

Because only marked connections are masqueraded, only traffic from our segment is NATed, and
the machine's other traffic is left alone. Each `tapN` gets its own subnet and its own mark,
so several devices can coexist, and `scripts/tap.sh stop` removes exactly its own two rules.

## Out through the kernel's default route

After NAT, the kernel sends the packet the same way it sends its own traffic: through the
interface its default route points to. `ip route` shows it; on the test container:

    default via 10.132.36.1 dev eth0 proto dhcp src 10.132.36.2 metric 100

So our packets leave through `eth0` with source address 10.132.36.2. On a laptop the default
route would be the Wi-Fi or Ethernet card. In a container, `eth0` is itself virtual, and the
host usually NATs the traffic once more before it reaches the Internet. That is why the diagram
says "the kernel's default route" rather than "the network card".

## One ping, end to end

`build/ping 8.8.8.8`, step by step:

1. `tap_host` sees that 8.8.8.8 is not on 169.254.244.0/24 and picks the gateway
   169.254.244.1 as the next hop.
2. `network_interface` finds tap144's MAC with ARP (or in its cache) and writes an Ethernet
   frame carrying `169.254.244.9 > 8.8.8.8: ICMP echo request` to the TAP fd.
3. The kernel receives the frame on tap144. PREROUTING marks the new connection with 244.
4. With `ip_forward=1` the kernel routes the packet towards its default route.
5. POSTROUTING masquerades it: it leaves `eth0` as `10.132.36.2 > 8.8.8.8`.
6. The reply `8.8.8.8 > 10.132.36.2` arrives on `eth0`. Conntrack matches it to the
   connection and rewrites the destination back to 169.254.244.9.
7. The kernel routes the reply out of tap144, finding our MAC with ARP if needed, and our
   program `read()`s the frame. `ping` prints the reply.

## Checking the setup

    scripts/tap.sh status

shows the device, its address, the two NAT rules and `ip_forward`. `iptables -S` prints the
rules in its own canonical form, with the mark in hex (244 = `0xf4`):

    -A PREROUTING -s 169.254.244.0/24 -j CONNMARK --set-xmark 0xf4/0xffffffff
    -A POSTROUTING -m connmark --mark 0xf4 -j MASQUERADE
    ip_forward = 1

If ARP works but no replies come back from the Internet, one of these is missing; see
[Troubleshooting](troubleshooting.md). `scripts/tap.sh start` is safe to run again and adds
anything missing.
