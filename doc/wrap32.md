# TCP sequence numbers: `wrap32` and its test

How TCP's 32-bit sequence numbers are turned into positions in the byte stream and back, and
how `test_wrap32` checks it. [Back to README](../README.md)

Code: [`wrap32.h`](../src/wrap32.h), [`wrap32.c`](../src/wrap32.c).
Test: [`test_wrap32.c`](../tests/test_wrap32.c).

## The problem

TCP numbers every byte it sends, so the receiver can put bytes in order, spot duplicates and
say what it has received (the ACK). But the number in the TCP header, the **sequence number**,
is awkward to work with:

1. **It is only 32 bits.** After 4 GiB (2^32 bytes) it wraps around to 0. On a fast link that
   takes seconds; on ours, at a few hundred KB/s, hours.
2. **It doesn't start at 0.** Each side picks a random **initial sequence number** (ISN) for
   its SYN, so that a stray segment from an old connection, or a forged one, is unlikely to
   fit the new connection.

Inside the stack we would much rather count simply. So there are three ways to number the
same byte:

| Name | Width | Starts at | Wraps? | Used by |
|---|---|---|---|---|
| **sequence number** (seqno) | 32 bits | the ISN (the SYN's number) | yes, every 2^32 | the TCP header, on the wire |
| **absolute sequence number** | 64 bits | 0 = the SYN | never (in practice) | `tcp_sender`, `tcp_receiver` |
| **stream index** | 64 bits | 0 = the first data byte | never | `byte_stream`, `reassembler` |

The SYN (and the FIN) each take up one sequence number but carry no data byte, so stream
index = absolute sequence number - 1.

For example, with ISN = 4,000,000,000, sending "cat":

| | SYN | c | a | t | FIN |
|---|---|---|---|---|---|
| sequence number | 4000000000 | 4000000001 | 4000000002 | 4000000003 | 4000000004 |
| absolute seqno | 0 | 1 | 2 | 3 | 4 |
| stream index | - | 0 | 1 | 2 | - |

## The two functions

```c
uint32_t wrap32( uint64_t n, uint32_t isn );                          /* absolute -> wire */
uint64_t unwrap32( uint32_t seqno, uint32_t isn, uint64_t checkpoint ); /* wire -> absolute */
```

### `wrap32`: absolute -> wire

Easy: add the ISN and keep the low 32 bits, `(isn + n) mod 2^32`. In C, unsigned arithmetic
wraps by itself:

```c
return isn + (uint32_t)n;
```

With ISN 4,000,000,000, absolute 300,000,000 becomes 5,032,704: the sum, 4,300,000,000, is
past 2^32 = 4,294,967,296, so it wrapped once.

### `unwrap32`: wire -> absolute

The hard direction. One 32-bit value matches infinitely many absolute numbers: if 5,032,704
is absolute 300,000,000, it is just as well 300,000,000 + 2^32, + 2 x 2^32, and so on.

`unwrap32` picks **the one closest to `checkpoint`**, a number the caller knows is near the
right answer:

* the **receiver** passes the next byte it expects (`bytes pushed + 1`, in
  [`tcp_receiver.c`](../src/tcp_receiver.c));
* the **sender** passes the next byte it will send (`next_seqno`, in
  [`tcp_sender.c`](../src/tcp_sender.c)).

That works because TCP never has anywhere near 2 GiB (half of 2^32) in flight: a real segment
or ACK is always much closer to "where we are" than 2^31, so the nearest candidate is the
right one.

The same wire value, with ISN 4,000,000,000, read at three checkpoints:

| `seqno` | `checkpoint` | Result | Why |
|---|---|---|---|
| 5,032,704 | 294,967,296 | 300,000,000 | the nearest candidate |
| 5,032,704 | 0 | 300,000,000 | still the nearest (the next one, 300,000,000 + 2^32, is much further) |
| 5,032,704 | 5,000,000,000 | 4,594,967,296 | = 300,000,000 + 2^32: we are past the first wrap |

How it computes that ([`wrap32.c`](../src/wrap32.c)):

1. **Offset from the ISN:** `offset = (seqno - isn) mod 2^32`. That is the absolute number
   modulo 2^32: here 300,000,000.
2. **First candidate:** put the offset into the checkpoint's own block of 2^32 ("epoch"):
   keep the checkpoint's upper 32 bits, replace its lower 32 bits with the offset.
3. **Correct by one epoch** if the candidate is more than 2^31 away from the checkpoint: one
   epoch down if it is too far above, one up if it is too far below.
4. **Edges:** never go below 0 or above 2^64 - 1 while correcting (the `candidate >= span`
   and `candidate <= UINT64_MAX - span` checks).

## Where the stack uses them

| Where | Call | Purpose |
|---|---|---|
| [`tcp_receiver.c`](../src/tcp_receiver.c) | `unwrap32( msg->seqno, isn, checkpoint )` | every arriving segment: where do its bytes go in the stream? |
| [`tcp_receiver.c`](../src/tcp_receiver.c) | `wrap32( abs_ackno, isn )` | the ACK number we send back |
| [`tcp_sender.c`](../src/tcp_sender.c) | `wrap32( next_seqno, isn )` | the seqno of every segment we send |
| [`tcp_sender.c`](../src/tcp_sender.c) | `unwrap32( msg->ackno, isn, next_seqno )` | every ACK: how much is acknowledged? |
| [`tcp_sender.c`](../src/tcp_sender.c) | `unwrap32( front->seqno, ... )` | which outstanding segments that ACK covers |

The receiver also uses the result to reject one impossible segment: a non-SYN segment whose
seqno equals the ISN would be absolute 0, that is, stream index -1.

A bug here would put data in the wrong place or make good ACKs look invalid -- and it might
show only after 4 GiB, or only for some ISNs, which is why this small module has its own test.

## The test: `test_wrap32`

Run it:

    make check                     # all unit tests, built with ASan and UBSan
    build/tests/test_wrap32        # just this one

Output:

    wrap                                               ok
    unwrap                                             ok
    roundtrip_random                                   ok
    test_wrap32: all 12 checks passed

| Test case | Checks |
|---|---|
| `wrap` | absolute -> wire after several wraps: 3 x 2^32 with ISN 0 is 0; 3 x 2^32 + 17 with ISN 15 is 32; 7 x 2^32 - 2 with ISN 15 is 13 |
| `unwrap` | eight edge cases (below) |
| `roundtrip_random` | 200,000 random cases: `unwrap32( wrap32( n ) )` gives back `n` |

The eight `unwrap` cases:

| Case | `seqno`, `isn`, `checkpoint` | Expected |
|---|---|---|
| first byte after the ISN | 1, 0, 0 | 1 |
| first byte after the first wrap | 1, 0, 2^32 - 1 | 2^32 + 1 |
| last byte before the third wrap | 2^32 - 2, 0, 3 x 2^32 | 3 x 2^32 - 2 |
| 10th from last before the third wrap | 2^32 - 11, 0, 3 x 2^32 | 3 x 2^32 - 11 |
| non-zero ISN | 2^32 - 1, 10, 3 x 2^32 | 3 x 2^32 - 11 |
| a big jump forward from 0 | 2^32 - 1, 0, 0 | 2^32 - 1 (not -1: there is no negative) |
| the ISN itself | 16, 16, 0 | 0 |
| checkpoint at the very top | 0, 0, 2^64 - 1 | 2^64 - 2^32 (must not overflow past 2^64) |

`roundtrip_random` uses a fixed seed (`srand( 42 )`), so every run tests the same cases. Each
case takes a random ISN, a random absolute number `n` (up to about 2^62) and a random
distance below 2^30, wraps `n`, and unwraps it with the checkpoint that distance *above* `n`
and again that distance *below* it; both must give `n`. It counts as one check in the
"12 checks": 3 in `wrap`, 8 in `unwrap`, 1 here (it stops at the first failure).

Like every unit test here it needs no root and no network, and is built with AddressSanitizer
and UndefinedBehaviorSanitizer, so an overflow in signed arithmetic would also be reported.

## In CS144

This is the first part of CS144's TCP receiver checkpoint (`Wrap32` in the C++ lab code).
See [Relation to CS144](cs144.md).
