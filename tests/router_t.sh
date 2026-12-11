#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# The checkpoint-7 "UCLA <-> Stanford" Internet on localhost:
#   client 80.6.5.4 --(UDP 2080<->9080)-- fun_router --(UDP 9050<->2050)-- server 50.9.8.7:80
# Sends 100 KB each way through the router and checks it arrives intact.
set -e
cd "$(dirname "$0")/.."
B=./build
T=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$T"' EXIT

head -c 100000 /dev/urandom > "$T/to_server"
head -c 100000 /dev/urandom > "$T/to_client"

$B/fun_router interface:stanford:50.0.0.1:9050:127.0.0.1:2050 \
              interface:ucla:80.0.0.1:9080:127.0.0.1:2080 \
              route:50.0.0.0:8:stanford route:80.0.0.0:8:ucla 2> "$T/router.log" &
sleep 0.5
timeout 60 $B/tcp_eth_udp server 2050 50.0.0.1 50.9.8.7:80 < "$T/to_client" > "$T/at_server" 2> "$T/server.log" &
server=$!
sleep 0.5
timeout 60 $B/tcp_eth_udp client 2080 127.0.0.1:9080 80.0.0.1 80.6.5.4 50.9.8.7:80 \
    < "$T/to_server" > "$T/at_client" 2> "$T/client.log"
wait $server

ok=1
cmp -s "$T/to_server" "$T/at_server" || { echo "client -> server data mismatch"; ok=0; }
cmp -s "$T/to_client" "$T/at_client" || { echo "server -> client data mismatch"; ok=0; }
grep -q "finished cleanly" "$T/client.log" || { echo "client did not finish cleanly"; ok=0; }
grep -q "finished cleanly" "$T/server.log" || { echo "server did not finish cleanly"; ok=0; }
grep -q "type=ARP REQUEST" "$T/router.log" || { echo "no ARP seen at router"; ok=0; }

if [ $ok = 1 ]; then
    echo "router: PASSED ($(grep -c 'type=IPv4' "$T/router.log") IPv4 frames routed)"
else
    tail -5 "$T/client.log" "$T/server.log" "$T/router.log"
    exit 1
fi
