#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Create or remove TAP devices for the CS144 TAP stack.
#
#   scripts/tap.sh start  [N ...]   create tapN (default N = 144); safe to run again
#   scripts/tap.sh stop   [N ...]   remove it and its NAT rules
#   scripts/tap.sh status [N ...]   show the device, its address and NAT rules
#
# The script asks for sudo itself; run it as your normal user.
#
# Device tapN gets 169.254.(N+100).1/24: the kernel's side of a virtual Ethernet segment.
# Our stack uses 169.254.(N+100).9 on the same segment, with .1 as its default gateway.
# Unlike TUN, a TAP device carries whole Ethernet frames, so the kernel and our stack
# find each other's MAC addresses with real ARP.
#
# Traffic from the segment is NATed (masqueraded) so our stack can reach the Internet.

set -e

subnet () { echo "169.254.$(( $1 + 100 ))"; }
mark () { echo "$(( $1 + 100 ))"; }

# The two NAT rules, as iptables arguments after the chain name.
prerouting_rule () { echo "-s $(subnet "$1").0/24 -j CONNMARK --set-mark $(mark "$1")"; }
postrouting_rule () { echo "-j MASQUERADE -m connmark --mark $(mark "$1")"; }

# Add a rule unless an identical one exists (-C checks for it).
add_rule () {
    local chain="$1"; shift
    # shellcheck disable=SC2068
    iptables -t nat -C "$chain" $@ 2>/dev/null || iptables -t nat -A "$chain" $@
}

# Delete every copy of a rule (older versions of this script could add duplicates).
del_rule () {
    local chain="$1"; shift
    # shellcheck disable=SC2068
    while iptables -t nat -C "$chain" $@ 2>/dev/null; do
        iptables -t nat -D "$chain" $@
    done
}

start_tap () {
    local N="$1" DEV="tap$1" NET
    NET=$(subnet "$N")

    if ip link show "$DEV" &>/dev/null; then
        echo "$DEV: already exists"
    else
        ip tuntap add mode tap user "$SUDO_USER" name "$DEV"
        echo "$DEV: created"
    fi
    if ! ip -4 addr show dev "$DEV" | grep -q "inet ${NET}.1/24"; then
        ip addr add "${NET}.1/24" dev "$DEV"
    fi
    ip link set dev "$DEV" up
    add_rule PREROUTING "$(prerouting_rule "$N")"
    add_rule POSTROUTING "$(postrouting_rule "$N")"
    echo 1 > /proc/sys/net/ipv4/ip_forward
    echo "$DEV: ready -- kernel side ${NET}.1/24, our stack uses ${NET}.9"
}

stop_tap () {
    local N="$1" DEV="tap$1"
    # refuse while a program has the device open (it has carrier then): removing it would fail
    # halfway, after the NAT rules were already gone
    if ip link show "$DEV" &>/dev/null && ! ip link show "$DEV" | grep -q NO-CARRIER; then
        echo "$DEV: in use by a program -- stop it first (see doc/troubleshooting.md to find which)" >&2
        exit 1
    fi
    del_rule PREROUTING "$(prerouting_rule "$N")"
    del_rule POSTROUTING "$(postrouting_rule "$N")"
    if ip link show "$DEV" &>/dev/null; then
        ip tuntap del mode tap name "$DEV"
        echo "$DEV: removed"
    else
        echo "$DEV: not present"
    fi
}

status_tap () {
    local N="$1" DEV="tap$1" NET
    NET=$(subnet "$N")
    if ! ip link show "$DEV" &>/dev/null; then
        echo "$DEV: not present (run: $0 start $N)"
        return
    fi
    ip -br addr show dev "$DEV"
    echo "NAT rules for ${NET}.0/24:"
    iptables -t nat -S | grep -E -- "-s ${NET}.0/24 |--mark $(printf '0x%x' "$(mark "$N")")( |$)" | sed 's/^/  /' || echo "  (none)"
    echo "ip_forward = $(cat /proc/sys/net/ipv4/ip_forward)"
}

usage () {
    echo "Usage: $0 <start | stop | status> [N ...]   (default N = 144)"
    exit 1
}

[ "$1" = start ] || [ "$1" = stop ] || [ "$1" = status ] || usage
MODE=$1; shift
[ "$#" = 0 ] && set -- 144

if [ "$(id -u)" != 0 ]; then
    exec sudo "$0" "$MODE" "$@"
fi
if [ "$MODE" = start ] && { [ -z "$SUDO_USER" ] || [ "$SUDO_USER" = root ]; }; then
    echo "please run this script as your normal user; it uses sudo itself" >&2
    exit 1
fi

for N in "$@"; do
    "${MODE}_tap" "$N"
done
