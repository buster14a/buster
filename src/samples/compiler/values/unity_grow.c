// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Unity packed deferred-store buffer-growth fixture (#5487):
// Includes three `.c` files so wf_unit_is_unity enables BUSTER_WF_INL_DATA_PACKED, then defines 300 deferred
// static functions (~16,000 tokens, >7,000 packed dwords). When compiled in a batch (as in wf_gates san/msan
// and the values suite's batch test), eng->inl_tok_cap starts at 4,096 dwords and eng->inl_def_cap at 256, forcing
// wf_grow_inl_cold across packed bodies and expanding functions before, across, and at the very end of the
// grown buffer under ASan+UBSan+LSan and MSan (origins).

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

int un_never_defined(int x);

#include "unity_a.c"
#include "unity_b.c"
#include "unity_c.c"

// Start with a declaration, so the pending signatures also cross the growth (#6506).
#define UG_FN1(id)                                                               \
    static uint64_t ug_fn_##id(uint64_t);                                        \
    static uint64_t ug_fn_##id(uint64_t x)                                       \
    {                                                                            \
        const uint64_t k0 = UINT64_C(0x100000000) + (uint64_t)(id) * 17u + 3u;   \
        const double d0 = 1.5 + (double)((id) & 7u) * 0.25;                      \
        const char* const s0 = "ug_" #id;                                        \
        const uint64_t c0 = (uint64_t)(unsigned char)s0[3] + (uint64_t)'A';      \
        uint64_t r = (x ^ k0) + (uint64_t)(int)d0 + c0;                          \
        r = ((r + 1u) ^ (r >> 3)) + ((r + 2u) ^ (r >> 5)) + (uint64_t)(id);      \
        return r;                                                                \
    }

#define UG_FN10(g)  \
    UG_FN1(g##0)    \
    UG_FN1(g##1)    \
    UG_FN1(g##2)    \
    UG_FN1(g##3)    \
    UG_FN1(g##4)    \
    UG_FN1(g##5)    \
    UG_FN1(g##6)    \
    UG_FN1(g##7)    \
    UG_FN1(g##8)    \
    UG_FN1(g##9)

UG_FN10(10)
UG_FN10(11)
UG_FN10(12)
UG_FN10(13)
UG_FN10(14)
UG_FN10(15)
UG_FN10(16)
UG_FN10(17)
UG_FN10(18)
UG_FN10(19)
UG_FN10(20)
UG_FN10(21)
UG_FN10(22)
UG_FN10(23)
UG_FN10(24)
UG_FN10(25)
UG_FN10(26)
UG_FN10(27)
UG_FN10(28)
UG_FN10(29)
UG_FN10(30)
UG_FN10(31)
UG_FN10(32)
UG_FN10(33)
UG_FN10(34)
UG_FN10(35)
UG_FN10(36)
UG_FN10(37)
UG_FN10(38)
UG_FN10(39)

// Final deferred functions right at the end of eng->inl_data_used after growth: exercise 64-token and
// non-multiple-of-64 tail vector loads against the post-growth zero guard.
static uint64_t ug_tail_exact64(uint64_t x)
{
    uint64_t v = x + UINT64_C(0x123456789);
    v = v + 1u + 2u + 3u + 4u + 5u + 6u + 7u + 8u + 9u + 10u + 11u + 12u + 13u + 14u + 15u + 16u + 17u + 18u + 19u + 20u;
    return v;
}

static uint64_t ug_tail_final(uint64_t x)
{
    const char* const s = "tail_end";
    const double f = 2.75;
    return (x ^ UINT64_C(0x9e3779b97f4a7c15)) + (uint64_t)(unsigned char)s[4] + (uint64_t)(int)(f * 4.0) + (uint64_t)'Z';
}

#define UG_CALL10(g)                                              \
    acc ^= ug_fn_##g##0(acc + 1u);                                \
    acc ^= ug_fn_##g##5(acc + 2u);                                \
    acc ^= ug_fn_##g##9(acc + 3u);

uint64_t unity_grow_run(uint64_t seed)
{
    uint64_t acc = seed + un_check_packed_payloads(7) + (uint64_t)(unsigned)un_check_chain(7);
    UG_CALL10(10)
    UG_CALL10(15)
    UG_CALL10(20)
    UG_CALL10(22)
    UG_CALL10(23)
    UG_CALL10(24)
    UG_CALL10(25)
    UG_CALL10(26)
    UG_CALL10(30)
    UG_CALL10(35)
    UG_CALL10(39)
    acc ^= ug_tail_exact64(acc);
    acc ^= ug_tail_final(acc);
    return acc;
}
