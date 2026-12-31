// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The portable C11 spelling of SPMD C. See docs/spmd.md.
#pragma once
#ifndef __SPMD_C__
#define _Foreach for
#define _Reduce(...)
#define _Strict
#define _Ordered
#define _Uniform
#define SPMD_CLAIM_(type, name) \
    static inline type name(type* k, type n) \
    { \
        const type at = *k; \
        *k = (type)((unsigned long long)at + (unsigned long long)n); \
        return at; \
    }
SPMD_CLAIM_(int, spmd_claim_i_)
SPMD_CLAIM_(unsigned int, spmd_claim_u_)
SPMD_CLAIM_(long, spmd_claim_l_)
SPMD_CLAIM_(unsigned long, spmd_claim_ul_)
SPMD_CLAIM_(long long, spmd_claim_ll_)
SPMD_CLAIM_(unsigned long long, spmd_claim_ull_)
#define lane_claim(k, n) \
    _Generic((k), \
        int*: spmd_claim_i_, \
        unsigned int*: spmd_claim_u_, \
        long*: spmd_claim_l_, \
        unsigned long*: spmd_claim_ul_, \
        long long*: spmd_claim_ll_, \
        unsigned long long*: spmd_claim_ull_)((k), (n))
#ifdef SPMD_ONE_LANE
// Every gang has one lane: right only for code that is right at any width.
#define _Gang(lanes)
#define lane_index() 0
#define lane_count() 1
#define lane_any(c) ((c) != 0)
#define lane_all(c) ((c) != 0)
#define lane_sum(x) (x)
#define lane_min(x) (x)
#define lane_max(x) (x)
#define lane_first(x) (x)
#define lane_shuffle(x, from) ((void)(from), (x))
#define lane_shuffle_or(x, from, other) ((from) == 0 ? (x) : (other))
#endif
#endif
#ifndef SPMD_NO_SHORT_NAMES
#define foreach _Foreach
#define gang _Gang
#define reduce _Reduce
#define strict _Strict
#define ordered _Ordered
#define uniform _Uniform
#endif
