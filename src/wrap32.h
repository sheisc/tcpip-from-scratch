/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * 32-bit TCP sequence numbers that start at an arbitrary "zero point" (the ISN) and wrap around.
 *
 *   absolute seqno (64-bit, starts at 0 = SYN)  <->  seqno on the wire (32-bit, starts at ISN)
 */

#include <stdint.h>

/* Absolute sequence number n -> wire seqno. */
uint32_t wrap32( uint64_t n, uint32_t isn );

/* Wire seqno -> the absolute sequence number closest to `checkpoint` that wraps to it. */
uint64_t unwrap32( uint32_t seqno, uint32_t isn, uint64_t checkpoint );
