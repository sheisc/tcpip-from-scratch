#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# The HTTP proxy, with every TCP connection on our own stack over tap144.
# Needs: scripts/tap.sh start. The apt check also needs sudo (set SKIP_APT=1 to skip it).
#
#   1. HTTP through the proxy (GET forwarding)
#   2. HTTPS through the proxy (CONNECT tunnel)
#   3. a 1.8 MB file arrives byte-for-byte identical to a direct download
#   4. four requests at the same time
#   5. errors: unknown host -> 502, non-proxy request -> 400
#   6. apt-get update through the proxy (HTTP and HTTPS sources)
set -e
cd "$(dirname "$0")/.."
B=./build
P=http://169.254.244.9:3128
T=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$T"' EXIT
fail () { echo "FAILED: $*" >&2; echo "--- proxy log:" >&2; tail -20 "$T/proxy.log" >&2; exit 1; }

ip link show tap144 &>/dev/null || { echo "tap144 is missing: run 'scripts/tap.sh start' first" >&2; exit 1; }

$B/httpproxy > "$T/proxy.log" 2>&1 &
proxy=$!
sleep 1
kill -0 $proxy 2>/dev/null || fail "httpproxy did not start (is another program using tap144?)"

out=$(curl -s -m 30 -x $P http://cs144.keithw.org/hello) || true
[ "$out" = "Hello, CS144!" ] || fail "HTTP via proxy gave: '$out'"
echo "proxy: HTTP GET PASSED"

code=$(curl -s -m 30 -o /dev/null -w "%{http_code}" -x $P https://www.google.com/) || true
[ "$code" = 200 ] || fail "HTTPS via proxy gave status '$code'"
# a tunnel is logged once both ends have closed it, which can take a moment
for _ in $(seq 30); do grep -q "CONNECT www.google.com:443 -> 200 tunnel" "$T/proxy.log" && break; sleep 0.5; done
grep -q "CONNECT www.google.com:443 -> 200 tunnel" "$T/proxy.log" || fail "no CONNECT tunnel in the log"
echo "proxy: HTTPS CONNECT tunnel PASSED"

U=http://archive.ubuntu.com/ubuntu/dists/noble/main/binary-amd64/Packages.gz
a=$(curl -s -m 120 -x $P $U | sha256sum | cut -d' ' -f1)
b=$(curl -s -m 120 $U | sha256sum | cut -d' ' -f1)
[ -n "$a" ] && [ "$a" = "$b" ] || fail "download through the proxy differs from the direct one"
echo "proxy: 1.8 MB download identical to a direct one PASSED"

for i in 1 2 3 4; do
    curl -s -m 60 -o /dev/null -w "%{http_code}\n" -x $P http://archive.ubuntu.com/ubuntu/dists/noble/Release > "$T/par$i" &
done
wait $(jobs -p | grep -v "^$proxy$") 2>/dev/null || true
[ "$(cat "$T"/par* | grep -c '^200$')" = 4 ] || fail "parallel requests: $(cat "$T"/par* | tr '\n' ' ')"
echo "proxy: 4 parallel requests PASSED"

code=$(curl -s -m 30 -o /dev/null -w "%{http_code}" -x $P http://no-such-host.invalid/) || true
[ "$code" = 502 ] || fail "unknown host gave '$code', expected 502"
first=$(printf 'GET /hello HTTP/1.1\r\nHost: x\r\n\r\n' | timeout 10 nc -q 5 169.254.244.9 3128 | head -1 | tr -d '\r') || true
[ "$first" = "HTTP/1.1 400 Bad Request" ] || fail "non-proxy request gave '$first'"
echo "proxy: error responses (502, 400) PASSED"

if [ "${SKIP_APT:-0}" = 1 ]; then
    echo "proxy: apt-get update SKIPPED (SKIP_APT=1)"
else
    sudo timeout 600 apt-get -o Acquire::http::Proxy=$P/ -o Acquire::https::Proxy=$P/ update > "$T/apt.out" 2>&1 \
        || fail "apt-get update failed: $(tail -5 "$T/apt.out")"
    n=$(grep -c "GET http://[a-z.]*ubuntu.com/" "$T/proxy.log" || true)
    [ "$n" -ge 1 ] || fail "apt's requests did not go through the proxy"
    echo "proxy: apt-get update PASSED ($(grep -o 'Fetched.*' "$T/apt.out" || echo 'nothing new'); $n Ubuntu requests via our TCP)"
fi
