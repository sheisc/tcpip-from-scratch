#!/bin/bash
# Create or remove TAP devices for the CS144 TAP stack.
#
#   sudo scripts/tap.sh start [N ...]   (default N = 144)
#   sudo scripts/tap.sh stop  [N ...]
#   scripts/tap.sh check [N ...]        (start only if missing; asks for sudo if needed)
#
# Device tapN gets 169.254.(N+100).1/24: the kernel's side of a virtual Ethernet segment.
# Our stack uses 169.254.(N+100).9 on the same segment, with .1 as its default gateway.
# Unlike TUN, a TAP device carries whole Ethernet frames, so the kernel and our stack
# find each other's MAC addresses with real ARP.
#
# Traffic from the segment is NATed (masqueraded) so our stack can reach the Internet.

subnet () { echo "169.254.$(( $1 + 100 ))"; }

start_tap () {
    local N="$1" DEV="tap$1" NET
    NET=$(subnet "$N")
    ip tuntap add mode tap user "${SUDO_USER}" name "$DEV"
    ip addr add "${NET}.1/24" dev "$DEV"
    ip link set dev "$DEV" up
    iptables -t nat -A PREROUTING -s "${NET}.0/24" -j CONNMARK --set-mark "$(( N + 100 ))"
    iptables -t nat -A POSTROUTING -j MASQUERADE -m connmark --mark "$(( N + 100 ))"
    echo 1 > /proc/sys/net/ipv4/ip_forward
    echo "$DEV: kernel side ${NET}.1/24, use ${NET}.9 for the stack"
}

stop_tap () {
    local N="$1" NET
    NET=$(subnet "$N")
    iptables -t nat -D PREROUTING -s "${NET}.0/24" -j CONNMARK --set-mark "$(( N + 100 ))"
    iptables -t nat -D POSTROUTING -j MASQUERADE -m connmark --mark "$(( N + 100 ))"
    ip tuntap del mode tap name "tap$N"
}

usage () {
    echo "Usage: $0 <start | stop | check> [N ...]   (default N = 144)"
    exit 1
}

[ "$1" = start ] || [ "$1" = stop ] || [ "$1" = check ] || usage
MODE=$1; shift
[ "$#" = 0 ] && set -- 144

if [ "$MODE" = check ]; then
    missing=()
    for N in "$@"; do
        ip link show "tap$N" &>/dev/null || missing+=("$N")
    done
    [ "${#missing[@]}" = 0 ] && exit 0
    MODE=start
    set -- "${missing[@]}"
fi

if [ "$(id -u)" != 0 ]; then
    exec sudo "$0" "$MODE" "$@"
fi
if [ -z "$SUDO_USER" ] || [ "$SUDO_USER" = root ]; then
    echo "please run this script as a regular user (with sudo), not as root"
    exit 1
fi

for N in "$@"; do
    "${MODE}_tap" "$N"
done
