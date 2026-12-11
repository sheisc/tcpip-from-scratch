#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# RARP over a real (software) Ethernet switch: rarpd on one bridge port, rarp_client on
# the other. Needs: scripts/rarp_lab.sh start
#   1. a known MAC gets its IP
#   2. a second known MAC gets a different IP (the table really is per-MAC)
#   3. an unknown MAC gets no answer, and the client reports failure
set -e
cd "$(dirname "$0")/.."
B=./build
T=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$T"' EXIT
fail () { echo "FAILED: $*" >&2; exit 1; }

if ! ip link show br-rarp &>/dev/null; then
    echo "br-rarp is missing: run 'scripts/rarp_lab.sh start' first" >&2
    exit 1
fi

# the server answers exactly 2 requests, then exits
timeout 30 $B/rarpd -a 10.144.0.1 -c 2 \
    02:00:00:00:00:42=10.144.0.42 02:00:00:00:00:43=10.144.0.43 2> "$T/rarpd.log" &
server=$!
sleep 0.5

out=$(timeout 10 $B/rarp_client -m 02:00:00:00:00:42 2>/dev/null) || fail "no answer for 02:00:00:00:00:42"
[ "$out" = "02:00:00:00:00:42 is 10.144.0.42 (answered by 10.144.0.1, $(grep -o 'as [0-9a-f:]*' "$T/rarpd.log" | cut -c4-))" ] \
    || fail "unexpected answer: $out"
echo "rarp: known MAC PASSED ($out)"

out=$(timeout 10 $B/rarp_client -m 02:00:00:00:00:43 2>/dev/null) || fail "no answer for 02:00:00:00:00:43"
grep -q "^02:00:00:00:00:43 is 10.144.0.43 " <<<"$out" || fail "unexpected answer: $out"
echo "rarp: second MAC PASSED (02:00:00:00:00:43 is 10.144.0.43)"
wait $server || fail "rarpd did not exit after 2 answers"

# a server that knows nobody: the client must give up
timeout 30 $B/rarpd 02:00:00:00:00:99=10.144.0.99 2> "$T/rarpd2.log" &
sleep 0.5
if timeout 10 $B/rarp_client -m 02:00:00:00:00:77 -t 2 > "$T/unknown.out" 2>/dev/null; then
    fail "an unknown MAC got an answer: $(cat "$T/unknown.out")"
fi
grep -q "02:00:00:00:00:77" "$T/rarpd2.log" || fail "rarpd never saw the request (bridge problem?)"
grep -q "unknown MAC" "$T/rarpd2.log" || fail "rarpd did not report the unknown MAC"
echo "rarp: unknown MAC PASSED (server saw it, stayed silent, client gave up)"
