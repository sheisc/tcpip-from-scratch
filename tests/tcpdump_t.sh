#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Live tests for build/tcpdump on tap144, cross-checked against the system tcpdump.
# Needs: scripts/tap.sh start, and sudo (capturing needs CAP_NET_RAW).
#
#   1. live capture: ours and the system's, side by side, print identical lines
#   2. our -w file is read by the system tcpdump with identical output
#   3. the system's -w file is read by ours with identical output
#   4. -c COUNT with a filter stops after exactly COUNT matching packets
#
# Ubuntu confines /usr/bin/tcpdump with AppArmor, which can silently cut it off from files
# it inherits or opens outside its allowed paths. So the system tcpdump only ever writes to,
# and reads from, pipes here.
set -e
cd "$(dirname "$0")/.."
B=./build
T=$(mktemp -d)
chmod 755 "$T"
trap 'sudo kill -INT $(pgrep -x tcpdump) 2>/dev/null || true; rm -rf "$T"' EXIT
fail () { echo "FAILED: $*" >&2; exit 1; }

ip link show tap144 &>/dev/null || { echo "tap144 is missing: run 'scripts/tap.sh start' first" >&2; exit 1; }
HAVE_SYS=1
command -v tcpdump >/dev/null || HAVE_SYS=0
[ -x /usr/bin/tcpdump ] || HAVE_SYS=0
SYS=/usr/bin/tcpdump

traffic () {
    timeout 10 $B/ping -c 2 -i 0.3 8.8.8.8 >/dev/null 2>&1 || true
    timeout 10 $B/dnsget cs144.keithw.org >/dev/null 2>&1 || true
    timeout 10 $B/udpcast send 169.254.244.255 hello >/dev/null 2>&1 || true
    timeout 15 $B/webget cs144.keithw.org /hello >/dev/null 2>&1 || true
}
stop_captures () { sleep 1.5; sudo kill -INT $(pgrep -x tcpdump) 2>/dev/null || true; sleep 1.5; }

# 1-3: capture the same traffic three ways at once
sudo timeout 60 $B/tcpdump -i tap144 -n -t 'not ip6' > "$T/ours.txt" 2> "$T/ours.err" &
sudo timeout 60 $B/tcpdump -i tap144 -U -w "$T/ours.pcap" 2>/dev/null &
if [ $HAVE_SYS = 1 ]; then
    ( sudo timeout 60 $SYS -i tap144 -n -t -l 'not ip6' 2>/dev/null | cat > "$T/sys.txt" ) &
    ( sudo timeout 60 $SYS -i tap144 -U -w - 2>/dev/null | cat > "$T/sys.pcap" ) &
fi
sleep 2
traffic
stop_captures
sudo chown "$(id -u)" "$T"/* 2>/dev/null || true

n=$(wc -l < "$T/ours.txt")
[ "$n" -ge 10 ] || fail "only $n packets captured live: $(cat "$T/ours.err")"
grep -q "ICMP echo request" "$T/ours.txt" || fail "no ICMP in the live capture"
grep -q "A? cs144.keithw.org." "$T/ours.txt" || fail "no DNS query in the live capture"
grep -q "HTTP: GET /hello" "$T/ours.txt" || fail "no HTTP request in the live capture"
grep -q "packets captured" "$T/ours.err" || fail "no statistics printed on Ctrl-C"
echo "tcpdump: live capture PASSED ($n packets: ARP, ICMP, DNS, UDP broadcast, TCP/HTTP)"

if [ $HAVE_SYS = 0 ]; then
    echo "tcpdump: system tcpdump not installed -- skipping the cross-checks"
else
    # (the system tcpdump also prints a blank line to stdout when interrupted: ignore it)
    diff <(grep -v '^$' "$T/sys.txt") "$T/ours.txt" > "$T/d1" || fail "live output differs from the system tcpdump: $(head -5 "$T/d1")"
    echo "tcpdump: live output identical to the system tcpdump PASSED ($n lines)"

    $B/tcpdump -n -t -r "$T/ours.pcap" 'not ip6' > "$T/ours_r.txt" 2>/dev/null
    $SYS -n -t -r - 'not ip6' < "$T/ours.pcap" 2>/dev/null | cat > "$T/sys_r.txt"
    [ -s "$T/sys_r.txt" ] || fail "the system tcpdump could not read our pcap file"
    diff "$T/sys_r.txt" "$T/ours_r.txt" > "$T/d2" || fail "decoding our pcap differs: $(head -5 "$T/d2")"
    echo "tcpdump: our -w file read by the system tcpdump PASSED ($(wc -l < "$T/ours_r.txt") packets)"

    $B/tcpdump -n -t -r "$T/sys.pcap" 'not ip6' > "$T/ours_s.txt" 2>/dev/null
    $SYS -n -t -r - 'not ip6' < "$T/sys.pcap" 2>/dev/null | cat > "$T/sys_s.txt"
    [ -s "$T/ours_s.txt" ] || fail "we could not read the system tcpdump's pcap file"
    diff "$T/sys_s.txt" "$T/ours_s.txt" > "$T/d3" || fail "decoding the system's pcap differs: $(head -5 "$T/d3")"
    echo "tcpdump: system -w file read by ours PASSED ($(wc -l < "$T/ours_s.txt") packets)"
fi

# 4: a filter plus -c: exactly 2 ICMP lines, then it exits by itself
sudo timeout 20 $B/tcpdump -i tap144 -n -t -c 2 icmp > "$T/c.txt" 2>/dev/null &
c=$!
sleep 1.5
timeout 10 $B/ping -c 3 -i 0.3 8.8.8.8 >/dev/null 2>&1 || true
wait $c || fail "tcpdump -c 2 did not exit by itself"
[ "$(wc -l < "$T/c.txt")" = 2 ] && [ "$(grep -c ICMP "$T/c.txt")" = 2 ] || fail "-c 2 icmp gave: $(cat "$T/c.txt")"
echo "tcpdump: -c 2 with filter 'icmp' PASSED"
