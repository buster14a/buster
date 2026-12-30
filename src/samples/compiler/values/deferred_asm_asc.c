// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Deferred-inline worklist fixture (ascending pass, single-tile and tiled, #6506):
// 65 unique deferred static inline definitions (>= 64 hash-table threshold and crossing word 0 -> word 1),
// including an asm-renamed default-visibility callee (da_b) positioned between live da_a and da_c and first
// referenced inside da_a (exact ascending order: da_a, da_b_lbl, da_c), plus hidden-visibility asm-labeled
// deferred definitions referenced both directly (da_f_hid) and transitively from another deferred body (da_g_hid).

#include <stdint.h>

static int da_b(int x) __asm__("da_b_lbl");

#pragma GCC visibility push(hidden)
static int da_f_hid(int x) __asm__("da_f_hid_lbl");
static int da_g_hid(int x) __asm__("da_g_hid_lbl");
#pragma GCC visibility pop

static inline int da_tail64(int x);
static inline int da_pad_31(int x);

static inline int da_a(int x)
{
    return da_b(x + 1) + da_g_hid(x + 2);
}

static inline int da_b(int x)
{
    return x * 3 + 23;
}

static inline int da_c(int x)
{
    return da_tail64(x + 5) + 17;
}

#pragma GCC visibility push(hidden)
static inline int da_f_hid(int x)
{
    return x * 5 + 7;
}

static inline int da_g_hid(int x)
{
    return x * 7 + 11;
}
#pragma GCC visibility pop

#define DA_PAD(n)                         \
    static inline int da_pad_##n(int x)   \
    {                                     \
        return x + (n) * 13 + 1;          \
    }

DA_PAD(5) DA_PAD(6) DA_PAD(7) DA_PAD(8) DA_PAD(9)
DA_PAD(10) DA_PAD(11) DA_PAD(12) DA_PAD(13) DA_PAD(14)
DA_PAD(15) DA_PAD(16) DA_PAD(17) DA_PAD(18) DA_PAD(19)
DA_PAD(20) DA_PAD(21) DA_PAD(22) DA_PAD(23) DA_PAD(24)
DA_PAD(25) DA_PAD(26) DA_PAD(27) DA_PAD(28) DA_PAD(29)
DA_PAD(30) DA_PAD(31) DA_PAD(32) DA_PAD(33) DA_PAD(34)
DA_PAD(35) DA_PAD(36) DA_PAD(37) DA_PAD(38) DA_PAD(39)
DA_PAD(40) DA_PAD(41) DA_PAD(42) DA_PAD(43) DA_PAD(44)
DA_PAD(45) DA_PAD(46) DA_PAD(47) DA_PAD(48) DA_PAD(49)
DA_PAD(50) DA_PAD(51) DA_PAD(52) DA_PAD(53) DA_PAD(54)
DA_PAD(55) DA_PAD(56) DA_PAD(57) DA_PAD(58) DA_PAD(59)
DA_PAD(60) DA_PAD(61) DA_PAD(62) DA_PAD(63)

static inline int da_tail64(int x)
{
    return da_pad_31(x) + 19;
}

int deferred_asm_asc_run(int seed)
{
    return da_a(seed) + da_c(seed) + da_f_hid(seed);
}
