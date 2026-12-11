#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Real-device tests over tap144: the kernel and our stack as two Ethernet hosts.
#   1. webget: our TCP to a real web server (through the kernel's NAT)
#   2. dnsget: our UDP to a real DNS server
#   3. our ping: our ICMP echo requests to a real Internet host
#   4. ping:   the kernel pings our stack; our ICMP answers
#   5. ARP:    the kernel's neighbor table learned our MAC address
#   6. TCP:    the kernel's TCP connects to our TCP server; data both ways
set -e
cd "$(dirname "$0")/.."
B=./build
OUR_IP=169.254.244.9
T=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$T"' EXIT

if ! ip link show tap144 &>/dev/null; then
    echo "tap144 is missing: run 'scripts/tap.sh start' first" >&2
    exit 1
fi
fail () { echo "FAILED: $*" >&2; exit 1; }

# 1. webget
out=$(timeout 30 $B/webget cs144.keithw.org /nph-hasher/xyzzy 2>/dev/null)
grep -q '7SmXqWkrLKzVBCEalbSPqBcvs11Pw263K7x4Wv3JckI' <<<"$out" || fail "webget; got: $out"
echo "tap: webget PASSED"

# 2. dnsget
expected=$(getent ahostsv4 cs144.keithw.org | awk '{print $1; exit}')
got=$(timeout 30 $B/dnsget cs144.keithw.org 2>/dev/null | awk '{print $2}')
grep -qxF "$expected" <<<"$got" || fail "dnsget; expected $expected, got: $got"
echo "tap: dnsget PASSED (cs144.keithw.org -> $expected)"

# 3. our ping to the Internet (at least 2 of 3 replies, to tolerate one real loss)
out=$(timeout 30 $B/ping -c 3 -i 0.3 -W 2 8.8.8.8 2>/dev/null) || true
n=$(grep -c "bytes from 8.8.8.8: icmp_seq=" <<<"$out" || true)
[ "$n" -ge 2 ] || fail "our ping to 8.8.8.8 got $n replies; output: $out"
echo "tap: our ping PASSED ($n/3 replies from 8.8.8.8)"

# 4-6 need our stack running: a TCP server on port 9090 that replies after a moment
(sleep 3; echo "reply from our stack") | timeout 20 $B/tcp_ipv4 -l 0 9090 > "$T/server.out" 2> "$T/server.err" &
server=$!
sleep 1

ping -c 3 -i 0.3 -W 2 $OUR_IP > "$T/ping.out" || fail "ping: $(cat "$T/ping.out")"
echo "tap: kernel ping PASSED ($(grep -o '[0-9]* received' "$T/ping.out"))"

mac=$(ip neigh show $OUR_IP dev tap144 | awk '/lladdr/ {print $3}')
[ -n "$mac" ] || fail "kernel has no ARP entry for $OUR_IP"
echo "tap: ARP PASSED (kernel learned $OUR_IP is at $mac)"

reply=$(python3 - "$OUR_IP" <<'EOF'
import socket, sys
s = socket.create_connection((sys.argv[1], 9090), timeout=10)
s.sendall(b"hello from the kernel\n")
s.shutdown(socket.SHUT_WR)
data = b""
while chunk := s.recv(4096):
    data += chunk
print(data.decode().strip())
EOF
)
wait $server || true
[ "$reply" = "reply from our stack" ] || fail "kernel client got: '$reply'"
grep -qx "hello from the kernel" "$T/server.out" || fail "our server got: '$(cat "$T/server.out")'"
grep -q "finished cleanly" "$T/server.err" || fail "our server did not close cleanly"
echo "tap: kernel TCP client <-> our TCP server PASSED"
