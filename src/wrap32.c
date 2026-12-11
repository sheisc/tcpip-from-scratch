// SPDX-License-Identifier: GPL-2.0-only
#include "wrap32.h"

uint32_t wrap32( uint64_t n, uint32_t isn )
{
    return isn + (uint32_t)n;
}

uint64_t unwrap32( uint32_t seqno, uint32_t isn, uint64_t checkpoint )
{
    const uint64_t span = 1ULL << 32;
    const uint64_t offset = (uint32_t)( seqno - isn );

    /* Candidate in the same 2^32 "epoch" as the checkpoint, then move one epoch if that is closer. */
    uint64_t candidate = ( checkpoint & ~( span - 1 ) ) | offset;
    if ( candidate > checkpoint && candidate - checkpoint > span / 2 && candidate >= span ) {
        candidate -= span;
    } else if ( candidate < checkpoint && checkpoint - candidate > span / 2 && candidate <= UINT64_MAX - span ) {
        candidate += span;
    }
    return candidate;
}
