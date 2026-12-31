// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// <spmd.h> contract test for S2 (#6126): compile, link and run this C11 program with the
// serial header on clang and buster-cc, optionally with -DSPMD_NO_SHORT_NAMES or
// -DSPMD_ONE_LANE, and run it with buster-opt (__SPMD_C__=1) for the same answers.
// The header is included twice. -DBUSTER_REQUIRE_GANG on a serial compiler without
// SPMD_ONE_LANE is an expected compile failure, since _Gang is opt-in there.
// lane_claim is exercised on the serial header only (it is S3 under buster-opt).
#include <spmd.h>
#include <spmd.h>

#if defined(__SPMD_C__) && __SPMD_C__ != 1
#error "__SPMD_C__ must be 1"
#endif
#ifdef SPMD_NO_SHORT_NAMES
#if defined(foreach) || defined(gang) || defined(reduce) || defined(strict) || defined(ordered) || defined(uniform)
#error "SPMD_NO_SHORT_NAMES must omit the short names"
#endif
#else
#if !defined(foreach) || !defined(gang) || !defined(reduce) || !defined(strict) || !defined(ordered) || !defined(uniform)
#error "the header must provide all six short names"
#endif
#endif

#ifndef SPMD_NO_SHORT_NAMES
#define BUSTER_LOOP foreach
#define BUSTER_REDUCE reduce
#define BUSTER_STRICT strict
#define BUSTER_GANG gang
#else
#define BUSTER_LOOP _Foreach
#define BUSTER_REDUCE _Reduce
#define BUSTER_STRICT _Strict
#define BUSTER_GANG _Gang
#endif

#if defined(__SPMD_C__) || defined(SPMD_ONE_LANE) || defined(BUSTER_REQUIRE_GANG)
#define BUSTER_GANG_ON 1
#endif

int main(void)
{
    const int in[5] = { 1, 2, 3, 4, 5 };
    int out[5] = { 0, 0, 0, 0, 0 };
    const float fin[4] = { 1.0f, 2.0f, 3.0f, 4.0f };
    int sum = 0;
    int last = -7;
    int index = -1;
    float fsum = 0.0f;
    int bad = 0;

    BUSTER_LOOP (index = 0; index < 5; ++index) BUSTER_STRICT
    {
        const int v = in[index] * 2;
        out[index] = v;
        sum += v;
        last = v;
    }
    bad |= index != 5 || sum != 30 || last != 10 || out[0] != 2 || out[4] != 10;
    last = -7;
    BUSTER_LOOP (int i = 0; i < 0; ++i)
    {
        last = in[i];
    }
    BUSTER_LOOP (int i = 0; i < 4; ++i) BUSTER_REDUCE(+ : fsum)
    {
        fsum += fin[i];
    }
    bad |= last != -7 || fsum != 10.0f;
#ifdef BUSTER_GANG_ON
    sum = 0;
    BUSTER_LOOP (int i = 0; i < 5; ++i) BUSTER_GANG(4)
    {
        sum += in[i];
    }
    bad |= sum != 15;
#endif
#ifndef __SPMD_C__
    {
        const int claim_in[3] = { 3, 0, 5 };
        int claimed[3] = { 0, 0, 0 };
        int kept = 0;
        BUSTER_LOOP (int i = 0; i < 3; ++i)
        {
            if (claim_in[i] > 0)
            {
                claimed[lane_claim(&kept, 1)] = claim_in[i];
            }
        }
        bad |= kept != 2 || claimed[0] != 3 || claimed[1] != 5;
    }
#endif
#if defined(SPMD_ONE_LANE) && !defined(__SPMD_C__)
    bad |= lane_index() != 0 || lane_count() != 1 || !lane_any(1) || lane_any(0) || !lane_all(1) || lane_all(0) ||
        lane_sum(3) != 3 || lane_min(3) != 3 || lane_max(3) != 3 || lane_first(3) != 3 || lane_shuffle(3, 0) != 3 ||
        lane_shuffle_or(3, 1, 9) != 9;
#endif
    return bad;
}
