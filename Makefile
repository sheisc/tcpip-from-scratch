# SPDX-License-Identifier: GPL-2.0-only
CC      ?= cc
CFLAGS  ?= -std=c11 -D_GNU_SOURCE -O0 -g -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion -Werror
SAN     := -fsanitize=address,undefined -fno-omit-frame-pointer
B       := build

LIB_SRCS := $(wildcard src/*.c)
APPS     := webget tcp_ipv4 tcp_native tcp_eth_udp fun_router dnsget ping rarpd rarp_client udpcast tcpdump httpproxy ip_raw traceroute
TESTS    := $(patsubst tests/%.c,%,$(filter-out tests/test.c,$(wildcard tests/test_*.c)))

LIB_OBJS := $(LIB_SRCS:src/%.c=$(B)/obj/%.o)
SAN_OBJS := $(LIB_SRCS:src/%.c=$(B)/san/%.o)

.PHONY: all apps tests check check-tap check-cast check-tcpdump check-proxy check-raw check-router check-rarp clean
all: apps tests

apps:  $(APPS:%=$(B)/%)
tests: $(TESTS:%=$(B)/tests/%)

$(B)/obj/%.o: src/%.c $(wildcard src/*.h) | $(B)/obj
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/san/%.o: src/%.c $(wildcard src/*.h) | $(B)/san
	$(CC) $(CFLAGS) $(SAN) -c $< -o $@

$(B)/libcs144.a: $(LIB_OBJS)
	ar rcs $@ $^

$(B)/libcs144_san.a: $(SAN_OBJS)
	ar rcs $@ $^

$(B)/%: apps/%.c $(B)/libcs144.a
	$(CC) $(CFLAGS) -Isrc $< $(B)/libcs144.a -o $@

# Tests are built with AddressSanitizer + UBSan to catch memory bugs.
$(B)/tests/%: tests/%.c tests/test.h $(B)/libcs144_san.a | $(B)/tests
	$(CC) $(CFLAGS) $(SAN) -Isrc $< $(B)/libcs144_san.a -o $@

$(B)/obj $(B)/san $(B)/tests:
	mkdir -p $@

# Unit tests + in-memory end-to-end TCP test (no network needed).
check: tests
	@fail=0; for t in $(TESTS); do \
	  if $(B)/tests/$$t > $(B)/tests/$$t.log 2>&1; then tail -n1 $(B)/tests/$$t.log; \
	  else echo "FAILED: $$t (see $(B)/tests/$$t.log)"; tail -n 20 $(B)/tests/$$t.log; fail=1; fi; \
	done; exit $$fail

# Real devices through tap144 (needs: scripts/tap.sh start): webget, dnsget, ping,
# the kernel's ARP table, and a kernel TCP client talking to our TCP server.
check-tap: apps
	tests/tap_t.sh

# Broadcast and multicast with the kernel over tap144 (needs: scripts/tap.sh start).
check-cast: apps
	tests/cast_t.sh

# Our tcpdump live on tap144, cross-checked with the system tcpdump (needs sudo and tap144).
check-tcpdump: apps
	tests/tcpdump_t.sh

# The HTTP proxy on our stack: curl, HTTPS tunnels, and apt-get update (needs tap144; sudo for apt).
check-proxy: apps
	tests/proxy_t.sh

# ip_raw: our hand-built datagram through a raw socket, byte-checked with our tcpdump (needs sudo).
check-raw: apps
	tests/ip_raw_t.sh

# RARP over a Linux bridge with two TAP ports (needs: scripts/rarp_lab.sh start).
check-rarp: apps
	tests/rarp_t.sh

# Two endpoints and a router talking over UDP on localhost.
check-router: apps
	tests/router_t.sh

clean:
	rm -rf $(B)
