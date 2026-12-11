#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Broadcast and multicast between our stack (169.254.244.9) and the Linux kernel
# (169.254.244.1) on tap144. Needs: scripts/tap.sh start
#
#   our stack -> kernel: limited broadcast, subnet broadcast, multicast (kernel joined)
#   kernel -> our stack: subnet broadcast, limited broadcast, multicast (we joined)
#   filtering:           multicast to a group we did NOT join is not delivered
#   ping:                we don't answer a broadcast ping
set -e
cd "$(dirname "$0")/.."
B=./build
PORT=5144
GROUP=239.1.2.3
T=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$T"' EXIT
fail () { echo "FAILED: $*" >&2; exit 1; }

if ! ip link show tap144 &>/dev/null; then
    echo "tap144 is missing: run 'scripts/tap.sh start' first" >&2
    exit 1
fi

# --- kernel-side helpers (Python sockets on the kernel's own stack) ---
kernel_recv () {   # kernel_recv BIND_ADDR [GROUP]: print one datagram, or "timeout"
    python3 - "$@" <<'EOF'
import socket, struct, sys
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind((sys.argv[1], 5144))
if len(sys.argv) > 2:   # join the group on tap144's address
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                 struct.pack("4s4s", socket.inet_aton(sys.argv[2]), socket.inet_aton("169.254.244.1")))
s.settimeout(8)
try:
    data, src = s.recvfrom(1500)
    print(f"{data.decode()} from {src[0]}")
except socket.timeout:
    print("timeout")
EOF
}
kernel_send () {   # kernel_send DST MESSAGE
    python3 - "$@" <<'EOF'
import socket, sys
dst, msg = sys.argv[1], sys.argv[2].encode()
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton("169.254.244.1"))
if dst == "255.255.255.255":   # the limited broadcast needs to be told which link
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b"tap144")
s.sendto(msg, (dst, 5144))
EOF
}

# --- our stack -> kernel ---
for dst in 255.255.255.255 169.254.244.255; do
    kernel_recv 0.0.0.0 > "$T/k.out" & k=$!; sleep 0.5
    timeout 10 $B/udpcast send $dst "to $dst" > /dev/null 2>&1
    wait $k
    [ "$(cat "$T/k.out")" = "to $dst from 169.254.244.9" ] || fail "kernel got: $(cat "$T/k.out")"
    echo "cast: our broadcast to $dst -> kernel PASSED"
done

kernel_recv $GROUP $GROUP > "$T/k.out" & k=$!; sleep 0.5
timeout 10 $B/udpcast send $GROUP "to the group" > /dev/null 2>&1
wait $k
[ "$(cat "$T/k.out")" = "to the group from 169.254.244.9" ] || fail "kernel got: $(cat "$T/k.out")"
echo "cast: our multicast to $GROUP -> kernel (which joined) PASSED"

# --- kernel -> our stack ---
check_we_got () {   # check_we_got DST [udpcast recv options]
    local dst=$1; shift
    timeout 12 $B/udpcast recv "$@" -n 1 -t 6 > "$T/us.out" 2>/dev/null & u=$!; sleep 1
    kernel_send "$dst" "from the kernel to $dst"
    wait $u || true
    grep -q "^from 169.254.244.1:[0-9]* to $dst (.*): from the kernel to $dst$" "$T/us.out" \
        || fail "our stack got: '$(cat "$T/us.out")' for $dst"
}
check_we_got 169.254.244.255
echo "cast: kernel subnet broadcast -> our stack PASSED"
check_we_got 255.255.255.255
echo "cast: kernel limited broadcast -> our stack PASSED"
check_we_got $GROUP -g $GROUP
echo "cast: kernel multicast -> our stack (joined $GROUP) PASSED"

timeout 12 $B/udpcast recv -n 1 -t 3 > "$T/us.out" 2>/dev/null & u=$!; sleep 1
kernel_send $GROUP "nobody here joined"
if wait $u; then fail "a datagram to a group we didn't join was delivered: $(cat "$T/us.out")"; fi
echo "cast: kernel multicast -> our stack (NOT joined) filtered PASSED"

# --- broadcast ping: our stack must stay quiet ---
timeout 12 $B/udpcast recv -n 1 -t 5 > /dev/null 2>&1 & u=$!; sleep 1
ping -b -c 2 -i 0.3 -W 1 169.254.244.255 > "$T/ping.out" 2>&1 || true
kill $u 2>/dev/null || true
if grep -q "from 169.254.244.9" "$T/ping.out"; then fail "our stack answered a broadcast ping"; fi
echo "cast: no reply to a broadcast ping PASSED"
