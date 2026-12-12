# Troubleshooting

Common errors and what to do about them. [Back to README](../README.md)

## `ioctl(TUNSETIFF, tap144) ...: Device or resource busy`

Another program already has `tap144` open.

The same cause is behind `scripts/tap.sh stop` saying `tap144: in use by a program -- stop it
first`: it refuses to remove the device while a program has it open.

A TAP device accepts **one program at a time**: each program *is* the host 169.254.244.9 with
its own MAC address, so two can't share it.

Usually it's a `build/tcp_ipv4 -l ...` server still running in another terminal. To see who:

    for p in /proc/[0-9]*; do ls -l $p/fd 2>/dev/null | grep -q /dev/net/tun \
        && echo "${p#/proc/}: $(tr '\0' ' ' < $p/cmdline)"; done

Then pick one:

1. **Stop the other program** (Ctrl-C in its terminal), then run yours.
2. **Use the running server from the kernel side instead** -- that's what it is for:

       nc 169.254.244.9 9090

3. **Run both at once on a second TAP device.** `tapN` uses `169.254.(N+100).0/24`, so
   `tap145` is `169.254.245.0/24`; tell the app the device, its address and gateway:

       scripts/tap.sh start 145
       build/tcp_ipv4 -d tap145 -a 169.254.245.9 -g 169.254.245.1 cs144.keithw.org 80
       scripts/tap.sh stop 145            # when done

   (`webget` and `dnsget` always use `tap144`; only `tcp_ipv4` takes `-d`, `-a` and `-g`.)

## `tap144 is missing: run 'scripts/tap.sh start' first`

A live test (`make check-tap`, `check-cast`, ...) found no `tap144`, usually because the machine
was rebooted. Run `scripts/tap.sh start` (and `scripts/rarp_lab.sh start` for `make
check-rarp`), then the test again. Nothing in the code needs fixing.

## `ioctl(TUNSETIFF, tap144) ...: Operation not permitted`

The device doesn't exist, or belongs to another user. Run `scripts/tap.sh status`; if it is
missing, `scripts/tap.sh start` creates it owned by you.

## `open /dev/net/tun: No such file or directory`

The kernel's TUN/TAP driver isn't available (common in containers). The container needs
`/dev/net/tun` and the `NET_ADMIN` capability; this can't be fixed from inside it.

## `br-rarp is missing` or `ioctl(TUNSETIFF, tap-rarp-...)` fails

The RARP lab isn't set up: run `scripts/rarp_lab.sh start`.

As with `tap144`, each of its TAP ports can be used by one program at a time: `rarpd` on
`tap-rarp-srv`, `rarp_client` on `tap-rarp-cli`.

## `tcpdump: socket(AF_PACKET): Operation not permitted (run with sudo)`

Capturing needs the `CAP_NET_RAW` capability: `sudo build/tcpdump ...`. Reading a file
with `-r` needs no privileges.

## The system `/usr/bin/tcpdump` prints nothing, or injects text into the network

Ubuntu confines `/usr/bin/tcpdump` with AppArmor.

In testing, when its output went to a file it isn't allowed to write (for example under
`/tmp/...` or a tool's capture file), it printed nothing at all -- and once its error message
even appeared *on tap144 as an Ethernet frame*, apparently written to its own capture socket.

Piping its output avoids this:

    sudo tcpdump -i tap144 -n | cat            # instead of: sudo tcpdump -i tap144 -n > file
    sudo tcpdump -i tap144 -w - | cat > x.pcap
    tcpdump -n -r - < x.pcap | cat

Our `build/tcpdump` has no such profile.

## `apt` or `curl` through the proxy: "Could not connect to 169.254.244.9:3128"

The proxy isn't running, or another program holds `tap144` (only one at a time -- see above),
so `httpproxy` exited at start. Run `build/httpproxy` in its own terminal and keep it open.

## An app hangs at "connecting..." or `dnsget` gets no reply

Run it with `TAP_DEBUG=1` to see the frames:

* no `TAP in: ... ARP REPLY` from 169.254.244.1: the device or its address is missing --
  check `scripts/tap.sh status`
* ARP works but no IPv4 replies come back: NAT or forwarding is missing -- `status` should
  show both NAT rules and `ip_forward = 1`; `scripts/tap.sh start` adds anything missing
