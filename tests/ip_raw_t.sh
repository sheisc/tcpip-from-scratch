#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# ip_raw: a datagram built by our code, sent through the kernel by a raw socket.
# Needs sudo (raw sockets and capturing); check 3 also needs scripts/tap.sh start.
#
#   1. a kernel UDP socket on 127.0.0.1 receives it
#   2. the bytes on the wire (our tcpdump -x on lo) are exactly the bytes ip_raw built
#   3. sent to 169.254.244.9, the kernel routes it out of tap144 and our stack receives it
set -e
cd "$(dirname "$0")/.."
B=./build
T=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; sudo kill -INT $(pgrep -x tcpdump) 2>/dev/null || true; rm -rf "$T"' EXIT
fail () { echo "FAILED: $*" >&2; exit 1; }

# 1 + 2: to a kernel UDP socket on localhost, captured at the same time
timeout 10 nc -u -l -W 1 127.0.0.1 9300 > "$T/nc.out" &
receiver=$!
sudo timeout 10 $B/tcpdump -i lo -n -t -x -c 1 'udp and port 9300' > "$T/cap.txt" 2>/dev/null &
capture=$!
sleep 1
sudo $B/ip_raw -x 127.0.0.1 9300 "hello from ip_raw" > "$T/raw.txt" || fail "ip_raw failed"
wait $receiver || true
wait $capture || true

[ "$(cat "$T/nc.out")" = "hello from ip_raw" ] || fail "the kernel's UDP socket got: '$(cat "$T/nc.out")'"
echo "raw: kernel UDP socket received our datagram PASSED"

built=$(grep $'^\t0x' "$T/raw.txt")
seen=$(grep $'^\t0x' "$T/cap.txt")
[ -n "$built" ] && [ "$built" = "$seen" ] || fail "bytes differ; built:
$built
seen:
$seen"
echo "raw: bytes on the wire identical to the bytes we built PASSED ($(head -1 "$T/raw.txt" | grep -o '[0-9]*-byte'))"

# 3: through the kernel and tap144 to our own stack
if ! ip link show tap144 &>/dev/null; then
    echo "raw: to our stack over tap144 SKIPPED (run 'scripts/tap.sh start')"
    exit 0
fi
timeout 12 $B/udpcast recv -p 9301 -n 1 -t 8 > "$T/us.out" 2>/dev/null &
us=$!
sleep 1.5
sudo $B/ip_raw 169.254.244.9 9301 "built by ip_raw, routed by the kernel" > /dev/null
wait $us || true
grep -q "^from 169.254.244.1:[0-9]* to 169.254.244.9 (unicast): built by ip_raw, routed by the kernel$" "$T/us.out" \
    || fail "our stack got: '$(cat "$T/us.out")'"
echo "raw: kernel routed it through tap144 to our stack PASSED"
