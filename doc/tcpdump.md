# tcpdump

`build/tcpdump`: capture and decode traffic with this project's own parsers; its output matches the real tcpdump. [Back to README](../README.md)

## Usage

`build/tcpdump` captures on one interface (default `tap144`) and prints one line per packet,
in the same format as the real tcpdump. Capturing needs root; reading files doesn't.

    sudo build/tcpdump -i tap144 -n                 # everything on our segment
    sudo build/tcpdump -i tap144 -n -e arp          # ARP with MAC addresses
    sudo build/tcpdump -i eth0 -n -c 10 tcp port 443   # any interface works
    sudo build/tcpdump -i tap144 -w trace.pcap      # save; open it in Wireshark, or:
    build/tcpdump -n -r trace.pcap 'udp and port 53'
    build/tcpdump -n -x -r trace.pcap icmp          # with hex dumps

| Option | Meaning |
|---|---|
| `-i iface` | interface to capture on (default `tap144`) |
| `-c count` | stop after this many matching packets |
| `-e` | show the Ethernet header: MACs, EtherType, frame length |
| `-n` | accepted for habit; names are never resolved |
| `-S` | absolute TCP sequence numbers (default: relative, like tcpdump) |
| `-t` / `-tt` | no timestamp / seconds since the epoch (default: time of day) |
| `-x` / `-xx` | hex dump from the network header / of the whole frame |
| `-p` | don't switch the interface to promiscuous mode |
| `-w file` / `-r file` | write / read a classic pcap file (`-` = stdout / stdin); `-U` flushes per packet |

Filter expressions: `arp rarp ip ip6 icmp igmp tcp udp`, `[src|dst] host ADDR`,
`[src|dst] port N`, `ether [src|dst] host MAC`, `broadcast`, `multicast`, combined with
`and`/`&&`, `or`/`||`, `not`/`!` and parentheses (`and` binds tighter than `or`).

Not supported: byte offsets (`tcp[13] & 2 != 0`), `net`, `portrange`, `less`/`greater`, `vlan`,
full IPv6 decoding, pcapng files, and other link types than Ethernet.

## How capturing works

`socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL))` gives a socket that receives a copy of every
frame on the interface it is bound to (`bind` with the interface index), in both directions,
Ethernet header included.

This is what libpcap does underneath the real tcpdump.

Each `recv` returns one frame (`MSG_TRUNC` reports its real length), `ioctl(SIOCGSTAMP)` gives
the kernel's receive timestamp, `PACKET_ADD_MEMBERSHIP` with `PACKET_MR_PROMISC` turns on
promiscuous mode, and `getsockopt(PACKET_STATISTICS)` reports drops at the end.

Each frame then goes through `dissect()` (find the layers, without rejecting bad checksums --
a sniffer must show what's really on the wire), the filter, and `dissect_print()`.

**Relative TCP sequence numbers** follow tcpdump's rule exactly: only segments with the ACK
flag take part; the first one seen for a conversation (or any SYN) is printed as is and records
two base numbers; later segments print their sequence and ack numbers minus those bases.

Which base applies to which direction is decided by comparing the port numbers.

So a capture that starts mid-connection shows `ack <absolute>` once, then `seq 0:66`-style
numbers -- just as the real tool does.

## Tests

Our `build/tcpdump` is checked against the system `/usr/bin/tcpdump` (4.99): the expected
output in the unit test was produced by the real tool, and the live test runs both side by side.

**Without root** -- `build/tests/test_tcpdump`

| Test case | Checks |
|---|---|
| `prints_arp_and_rarp` | ARP request/reply, with and without `-e`; RARP request/reply |
| `prints_icmp_udp_igmp` | ICMP echo, UDP to a broadcast address, IGMPv2 report and leave |
| `prints_dns` | A query (`12129+ A? cs144.keithw.org. (34)`), a reply with a compressed CNAME and an A record, an NXDomain reply |
| `prints_tcp_with_relative_sequence_numbers` | A full exchange: SYN (absolute), SYN-ACK with `options [mss 1460]`, then relative `ack 1`, `seq 1:33` with the HTTP first line, FIN; `-S` absolute |
| `prints_unknown_ethertype_as_hex` | An unknown EtherType: the header line plus hex+ASCII of the payload (space shown as `.`) |
| `hex_dump_format` | `-x` starts at the IP header, `-xx` at the Ethernet header; an odd last byte |
| `filter_primitives_and_logic` | Every primitive, `and` binding tighter than `or`, `not`, parentheses, the empty filter |
| `filter_syntax_errors` | Ten bad expressions are rejected (missing operands, bad port, unbalanced parentheses, byte offsets like `tcp[13]`, ...) |
| `pcap_roundtrip_and_byte_orders` | Write and read back (including a truncated capture); read a big-endian nanosecond file; reject a non-pcap file |

**Live, against the system tcpdump** -- `make check-tcpdump` (needs `scripts/tap.sh start` and sudo)

| Check | Shows |
|---|---|
| `live capture` | While ping, dnsget, a UDP broadcast and webget run, our tcpdump captures them all on tap144 and prints statistics on Ctrl-C |
| `live output identical to the system tcpdump` | The system tcpdump, capturing at the same time, prints exactly the same lines |
| `our -w file read by the system tcpdump` | Our pcap file is valid, and the real tool decodes it exactly as we do |
| `system -w file read by ours` | ... and the other way round |
| `-c 2 with filter 'icmp'` | Exactly two ICMP lines, then it exits by itself |

During development the two tools were also compared on 4 capture files x 8 output modes (`-n`,
`-t`, `-tt`, `-e`, `-S`, `-x`, `-xx`, `-e -x`) and 16 filters, including partial captures, RARP
and malformed frames; everything matches except IPv6, which we decode only briefly.

Run them:

    build/tests/test_tcpdump 2>/dev/null
    make check-tcpdump
