#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# A tiny Ethernet LAN for RARP: a Linux bridge (a software Ethernet switch) with two TAP
# ports, one for our RARP server and one for our RARP client.
#
#   scripts/rarp_lab.sh start | stop | status
#
#        rarpd  <->  tap-rarp-srv  --+
#                                    br-rarp  (switch: floods broadcasts, forwards unicast)
#  rarp_client  <->  tap-rarp-cli  --+
#
# No IP addresses are configured: RARP works below IP. (The kernel itself has no RARP
# server any more, so only our programs answer.) The script asks for sudo itself.

set -e
BR=br-rarp
PORTS="tap-rarp-srv tap-rarp-cli"

start () {
    ip link show $BR &>/dev/null || ip link add $BR type bridge
    for p in $PORTS; do
        ip link show "$p" &>/dev/null || ip tuntap add mode tap user "$SUDO_USER" name "$p"
        ip link set "$p" master $BR
        ip link set "$p" up
    done
    ip link set $BR up
    echo "$BR: ready -- ports $PORTS"
}

stop () {
    for p in $PORTS; do   # refuse while rarpd or rarp_client still has a port open
        if ip link show "$p" &>/dev/null && ! ip link show "$p" | grep -q NO-CARRIER; then
            echo "$p: in use by a program -- stop it first" >&2
            exit 1
        fi
    done
    for p in $PORTS; do
        ip link show "$p" &>/dev/null && ip tuntap del mode tap name "$p"
    done
    ip link show $BR &>/dev/null && ip link del $BR
    echo "$BR: removed"
}

status () {
    if ! ip link show $BR &>/dev/null; then
        echo "$BR: not present (run: $0 start)"
        return
    fi
    ip -br link show master $BR
}

case "$1" in
    start|stop|status) ;;
    *) echo "Usage: $0 start | stop | status"; exit 1 ;;
esac
if [ "$(id -u)" != 0 ]; then
    exec sudo "$0" "$1"
fi
if [ "$1" = start ] && { [ -z "$SUDO_USER" ] || [ "$SUDO_USER" = root ]; }; then
    echo "please run this script as your normal user; it uses sudo itself" >&2
    exit 1
fi
"$1"
