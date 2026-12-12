# HTTP proxy (apt, curl, Chrome)

`build/httpproxy` runs on our stack, so `apt update`, `curl` and a web browser can use our TCP. [Back to README](../README.md)

## Starting it

`apt` and `curl` use the kernel's own TCP/IP, which goes out through `eth0` -- they can't be
pointed at `tap144` directly. Instead, run a proxy *on our stack* and tell them to use it:

    build/httpproxy                     # terminal 1: listens on 169.254.244.9:3128, logs requests

    # terminal 2:
    sudo apt -o Acquire::http::Proxy=http://169.254.244.9:3128/ \
             -o Acquire::https::Proxy=http://169.254.244.9:3128/ update
    curl -x http://169.254.244.9:3128 http://cs144.keithw.org/hello
    curl -x http://169.254.244.9:3128 https://www.google.com/

Every request then makes two TCP connections, both run by our code:

    apt --(kernel TCP)--> tap144 --> our TCP :3128 --> httpproxy --> our TCP --> tap144 --> kernel NAT --> eth0 --> mirror

The proxy prints one line per request, e.g.

    169.254.244.1:46242 GET http://archive.ubuntu.com/ubuntu/dists/noble-updates/main/binary-amd64/by-hash/SHA256/862b... -> HTTP/1.1 200 OK, 1549732 bytes in 9.9 s
    169.254.244.1:46264 CONNECT apt.llvm.org:443 -> 200 tunnel, 5896 bytes in 23.3 s

## Downloading files with curl

Keep `build/httpproxy` running in one terminal, then in another:

    # -x (or --proxy) for one command; -O keeps the remote file name, -o picks one
    curl -x http://169.254.244.9:3128 -O http://archive.ubuntu.com/ubuntu/dists/noble/Release
    curl -x http://169.254.244.9:3128 -o hello.txt http://cs144.keithw.org/hello

    # HTTPS works the same way (through a CONNECT tunnel); -L follows redirects
    curl -x http://169.254.244.9:3128 -L -o page.html https://github.com/

    # or set it once for this shell -- also used by wget, pip, git (over HTTP) and others
    export http_proxy=http://169.254.244.9:3128 https_proxy=http://169.254.244.9:3128
    curl -O http://archive.ubuntu.com/ubuntu/dists/noble/Release
    unset http_proxy https_proxy          # stop using the proxy

| Want | Add to curl |
|---|---|
| a progress bar | `-#` |
| fail on HTTP errors (404, 502) instead of saving the error page | `-f` |
| size and speed afterwards | `-w '%{size_download} bytes at %{speed_download} B/s\n'` |
| resume an interrupted download (the proxy passes `Range` through) | `-C -` |
| see the proxy conversation (`CONNECT`, `200 Connection established`) | `-v` |
| skip the proxy for some hosts | `--noproxy example.com` |

Notes:

* curl reads only the **lowercase** `http_proxy` (uppercase `HTTP_PROXY` is ignored, for
  security); `https_proxy` and `HTTPS_PROXY` both work.
* Each download shows up as a line in the proxy's terminal; `sudo build/tcpdump -i tap144 -n tcp`
  shows the packets.
* Expect about 450 KB/s: a 100 MB file takes around 4 minutes.
* `curl: (7) Failed to connect to 169.254.244.9 port 3128 ... No route to host` means the proxy
  isn't running: the kernel's ARP request for 169.254.244.9 went unanswered.

## Browsing the web with Chrome

A web browser can use the proxy too, so every page it loads travels over our TCP. Use three
terminals:

    # 1. start the proxy
    ./build/httpproxy
    httpproxy: listening on 169.254.244.9:3128 (our TCP over tap144)

    # 2. watch the Ethernet frames on tap144 (the system tcpdump, or ours)
    sudo tcpdump -eni tap144
    sudo build/tcpdump -i tap144 -n -e

    # 3. start Chrome with the proxy
    google-chrome --proxy-server="http://169.254.244.9:3128" --user-data-dir=/tmp/chrome-tcpip

`--proxy-server` sends all of Chrome's web traffic to the proxy: `http://` pages through `GET`
forwarding, `https://` pages through `CONNECT` tunnels (see below).

`--user-data-dir` starts a separate Chrome with its own profile. Without it, if Chrome is already
running, the command only opens a new window in the running browser, which ignores
`--proxy-server`.

What you will see:

* **The proxy's terminal** prints one line per request. `https://` sites appear only as
  `CONNECT host:443`, because the rest is encrypted.
* **tcpdump** shows both legs of every request on tap144: Chrome (through the kernel's TCP) talking
  to our stack on port 3128, and our stack talking to the web server. To see one leg at a time,
  add a filter: `tcp port 3128` for Chrome's side, `not port 3128` for the server's side.

Notes:

* Pages load, though more slowly than directly: about 450 KB/s per connection. Chrome opens several connections at
  once, which the proxy handles in parallel.
* Chrome sends the host name to the proxy, so the proxy, not Chrome, looks up the address.
* Chrome does not use QUIC (HTTP/3 over UDP) through an HTTP proxy, so everything goes over TCP.
  You can check this in tcpdump: there should be no UDP traffic to port 443.
* To stop, close that Chrome window. Your normal Chrome profile is not affected.

This was tried with Chrome on a machine with a display (the build machine has none): pages load
through the proxy, as the capture below shows. The automated tests (`make check-proxy`) use
`curl` and `apt`.

### Reading a capture

A few lines of `sudo tcpdump -eni tap144` while Chrome downloaded a large file over HTTPS
(shortened here: `...` stands for repeated lines).

This capture was taken **before** our TCP sent the MSS and window-scale options. Today the
server would send segments of up to 1460 bytes, our segments to Chrome could be up to 1460
bytes, and both windows would be scaled (see
[TCP options](architecture.md#tcp)). The rest still applies:

    10:13:11.201445 66:90:18:d4:4c:1a > 36:f8:7b:63:27:fd, ethertype IPv4 (0x0800), length 590: 203.37.15.144.443 > 169.254.244.9.41147: Flags [.], seq 4918421:4918957, ack 22154, win 65535, length 536
    10:13:11.201446 66:90:18:d4:4c:1a > 36:f8:7b:63:27:fd, ethertype IPv4 (0x0800), length 590: 203.37.15.144.443 > 169.254.244.9.41147: Flags [.], seq 4918957:4919493, ack 22154, win 65535, length 536
    10:13:11.201447 66:90:18:d4:4c:1a > 36:f8:7b:63:27:fd, ethertype IPv4 (0x0800), length 590: 203.37.15.144.443 > 169.254.244.9.41147: Flags [P.], seq 4919493:4920029, ack 22154, win 65535, length 536
    10:13:11.201457 36:f8:7b:63:27:fd > 66:90:18:d4:4c:1a, ethertype IPv4 (0x0800), length 54: 169.254.244.9.41147 > 203.37.15.144.443: Flags [.], ack 4916277, win 63464, length 0
    10:13:11.201472 36:f8:7b:63:27:fd > 66:90:18:d4:4c:1a, ethertype IPv4 (0x0800), length 54: 169.254.244.9.41147 > 203.37.15.144.443: Flags [.], ack 4916813, win 62928, length 0
    ...
    10:13:11.201536 36:f8:7b:63:27:fd > 66:90:18:d4:4c:1a, ethertype IPv4 (0x0800), length 54: 169.254.244.9.41147 > 203.37.15.144.443: Flags [.], ack 4920029, win 59712, length 0
    10:13:11.201550 36:f8:7b:63:27:fd > 66:90:18:d4:4c:1a, ethertype IPv4 (0x0800), length 1054: 169.254.244.9.3128 > 169.254.244.1.51456: Flags [.], seq 4915780:4916780, ack 22412, win 64000, length 1000
    10:13:11.201558 36:f8:7b:63:27:fd > 66:90:18:d4:4c:1a, ethertype IPv4 (0x0800), length 1054: 169.254.244.9.3128 > 169.254.244.1.51456: Flags [.], seq 4916780:4917780, ack 22412, win 64000, length 1000
    ...
    10:13:11.201572 66:90:18:d4:4c:1a > 36:f8:7b:63:27:fd, ethertype IPv4 (0x0800), length 54: 169.254.244.1.51456 > 169.254.244.9.3128: Flags [.], ack 4917780, win 65535, length 0
    10:13:11.201575 36:f8:7b:63:27:fd > 66:90:18:d4:4c:1a, ethertype IPv4 (0x0800), length 342: 169.254.244.9.3128 > 169.254.244.1.51456: Flags [.], seq 4919780:4920068, ack 22412, win 64000, length 288
    10:13:11.201584 66:90:18:d4:4c:1a > 36:f8:7b:63:27:fd, ethertype IPv4 (0x0800), length 54: 169.254.244.1.51456 > 169.254.244.9.3128: Flags [.], ack 4920068, win 65535, length 0

**Two TCP connections share the link.** Every frame is between the same two MAC addresses:
`36:f8:7b:63:27:fd` is our stack (random each run), `66:90:18:d4:4c:1a` is the kernel's side of
`tap144`.

| Connection | What it is |
|---|---|
| `203.37.15.144.443` <-> `169.254.244.9.41147` | the upstream leg: our TCP talking to the HTTPS server, through the kernel's NAT |
| `169.254.244.9.3128` <-> `169.254.244.1.51456` | the client leg: our TCP (the proxy) talking to Chrome, through the kernel's TCP |

**The upstream leg:**

* The server sends **536-byte segments** (`length 536`). That is TCP's default maximum segment
  size, used when the other side announces none -- and our SYNs carry no MSS option.
* Our stack **ACKs every segment** (`ack 4916277`, `4916813`, ..., 536 apart): there are no
  delayed ACKs.
* The **window shrinks** with each ACK (`win 63464`, `62928`, ..., `59712`). Each segment waits
  in our 64 000-byte receive buffer until the proxy pumps it on to Chrome, and the window is that
  buffer's free space: flow control at work. (`63464` = 64 000 - 536.)
* `seq 4918421`: about 4.9 MB has already come down this connection.

**The client leg:**

* Our stack sends Chrome **1000-byte segments** (`length 1000`), our own maximum payload size: the
  bytes are re-cut into our segment size, not forwarded packet by packet.
* Several segments are in flight before the kernel ACKs: the congestion window isn't holding it
  back on this fast local link.
* The kernel's window shows as `win 65535`: our SYN offered no window scaling, so Linux can't
  announce more than 65 535 bytes.

**The two legs carry the same bytes.** Upstream, the last byte acknowledged is `4920029`; towards
Chrome, the last byte sent is `4920068`. The difference, 39 bytes, is exactly the proxy's own
reply that opened the tunnel, `HTTP/1.1 200 Connection established\r\n\r\n`. Apart from that,
every byte from the server reached Chrome unchanged.

## How HTTPS goes through the proxy

For `http://` URLs the proxy reads and forwards the request itself.

For `https://` it can't -- the request is encrypted -- so the client asks the proxy for a raw
tunnel instead (the `CONNECT` method, RFC 9110):

    curl                                 httpproxy (our stack)                 www.google.com:443
      | CONNECT www.google.com:443 HTTP/1.1 |                                          |
      | Host: www.google.com:443            |                                          |
      |------------------------------------>| resolve, then mux_connect -------------->|  TCP handshake
      |  HTTP/1.1 200 Connection established|<------------------------------------------|
      |<------------------------------------|                                          |
      |  TLS ClientHello (server name: www.google.com) ... handshake ... encrypted HTTP |
      |<===================== relayed unchanged in both directions (mux_pump) ========>|

After the `200`, the proxy is just two `mux_pump` calls copying bytes between the two
connections until both sides close.

The TLS handshake and certificate check happen between curl and Google, end to end: the proxy
never holds a key and can't read or change the content (it would break the TLS integrity
check).

So HTTPS through this proxy is as secure as without it.

What an observer on `tap144` (or the proxy itself) can still see -- checked by capturing
`curl -x ... https://www.google.com/robots.txt` with `build/tcpdump`:

| Visible | Not visible |
|---|---|
| the `CONNECT www.google.com:443` request, its `Host:` and `User-Agent:` headers | the URL path (`/robots.txt`), request headers, cookies |
| the proxy's `200 Connection established` | the response status and headers |
| the server name in the TLS ClientHello (SNI), on both TCP legs | the page content (`Disallow:`, which fills that file, appears 0 times in the capture) |
| how many bytes go each way, and when | |

The proxy's log line for a tunnel therefore says only `CONNECT host:443 -> 200 tunnel` and a
byte count. apt uses the same mechanism for its `https://` sources (e.g. `apt.llvm.org`).

## Making apt use it permanently

To make apt always use the proxy, put the two settings in `/etc/apt/apt.conf.d/99cs144-proxy`
(`Acquire::http::Proxy "http://169.254.244.9:3128/";`, same for `https`) -- but then `apt` only
works while `build/httpproxy` is running, so remove the file afterwards.

## Limits

* **Speed:** about 435-480 KB/s per connection, against 390-630 KB/s for the kernel's own TCP
  from the same mirror. The rest of the gap: no SACK, no RTT measurement, and loss-based
  congestion control (see [How it works](architecture.md#tcp)).
* **One request per client connection** (`Connection: close`).
* **Names** are resolved by the kernel's resolver.
* **No proxy authentication.**

## How it works

Each client connection is a small state machine in one event loop:

1. **Reading the request** until the blank line ending the head.
2. `GET http://host/path`: resolve the host, `mux_connect`, and forward `GET /path` with the
   headers rewritten (`Proxy-Connection`/`Connection`/`Keep-Alive` removed, `Connection: close`
   added). `CONNECT host:443`: connect, then reply `200 Connection established`.
3. **Relaying**: `mux_pump` in both directions until all data is delivered both ways; then
   both connections are released (and finish closing on their own).

Errors become HTTP responses (`400`, `502`, `431`); a session idle for 2 minutes is dropped.

## Tests

**Many connections at once** -- `build/tests/test_tcp_mux` (no root: two of our stacks wired
back to back through a socketpair, so ARP, handshakes, data and resets all really happen)

| Test case | Checks |
|---|---|
| `three_concurrent_connections` | Three clients connect to one listening port from different local ports; each message arrives on the matching server-side connection; replies and FINs; everything is freed afterwards |
| `reset_for_closed_port` | Connecting to a port nobody listens on gets a RST, and the connection fails at once |
| `gives_up_after_retransmissions` | With a silent peer, the connection is aborted once its SYN has been retransmitted more than 8 times |
| `pump_relays_data_and_fin` | 300 KB through a relay that only uses `mux_pump` (no buffer of its own), intact, with the FIN passed along |
| `abort_sends_rst` | `mux_abort` sends a RST and the peer's connection fails |

**The proxy on the real Internet** -- `make check-proxy` (needs `scripts/tap.sh start`; sudo for apt)

| Check | Shows |
|---|---|
| `HTTP GET` | `curl -x http://169.254.244.9:3128 http://cs144.keithw.org/hello` prints `Hello, CS144!` |
| `HTTPS CONNECT tunnel` | an HTTPS page from www.google.com through a `CONNECT` tunnel |
| `1.8 MB download identical to a direct one` | the SHA-256 of `Packages.gz` via the proxy equals a direct download |
| `4 parallel requests` | four downloads at once, all through our TCP |
| `error responses (502, 400)` | unknown host -> `502 Bad Gateway`; a request without an absolute URI -> `400 Bad Request` |
| `apt-get update` | apt fetches every source through the proxy (HTTP via `GET`, HTTPS via `CONNECT`) and succeeds |

Run them:

    build/tests/test_tcp_mux 2>/dev/null
    make check-proxy                     # SKIP_APT=1 make check-proxy skips the apt step
