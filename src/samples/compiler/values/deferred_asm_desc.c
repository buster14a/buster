// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Deferred-inline worklist fixture (descending far_store unity packed path, #6506):
// Includes three `.c` files so wf_unit_is_unity enables far_store descending emission and packed storage,
// then defines 65+ deferred functions with asm-renamed default-visibility callee dd_b between live dd_a and dd_c
// (first referenced inside dd_c -> exact descending order: dd_c, dd_b_lbl, dd_a), plus hidden-visibility
// asm-labeled direct (dd_f_hid) and transitive (dd_g_hid) deferred callees.

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

int un_never_defined(int x);

#include "unity_a.c"
#include "unity_b.c"
#include "unity_c.c"

static int dd_b(int x) __asm__("dd_b_lbl");

#pragma GCC visibility push(hidden)
static int dd_f_hid(int x) __asm__("dd_f_hid_lbl");
static int dd_g_hid(int x) __asm__("dd_g_hid_lbl");
#pragma GCC visibility pop

static inline int dd_pad_31(int x);

#define DD_PAD(n)                         \
    static inline int dd_pad_##n(int x)   \
    {                                     \
        return x + (n) * 11 + 3;          \
    }

DD_PAD(1) DD_PAD(2) DD_PAD(3) DD_PAD(4) DD_PAD(5)
DD_PAD(6) DD_PAD(7) DD_PAD(8) DD_PAD(9) DD_PAD(10)
DD_PAD(11) DD_PAD(12) DD_PAD(13) DD_PAD(14) DD_PAD(15)
DD_PAD(16) DD_PAD(17) DD_PAD(18) DD_PAD(19) DD_PAD(20)
DD_PAD(21) DD_PAD(22) DD_PAD(23) DD_PAD(24) DD_PAD(25)
DD_PAD(26) DD_PAD(27) DD_PAD(28) DD_PAD(29) DD_PAD(30)
DD_PAD(31) DD_PAD(32) DD_PAD(33) DD_PAD(34) DD_PAD(35)
DD_PAD(36) DD_PAD(37) DD_PAD(38) DD_PAD(39) DD_PAD(40)
DD_PAD(41) DD_PAD(42) DD_PAD(43) DD_PAD(44) DD_PAD(45)
DD_PAD(46) DD_PAD(47) DD_PAD(48) DD_PAD(49) DD_PAD(50)
DD_PAD(51) DD_PAD(52) DD_PAD(53) DD_PAD(54) DD_PAD(55)
DD_PAD(56) DD_PAD(57) DD_PAD(58) DD_PAD(59) DD_PAD(60)

#pragma GCC visibility push(hidden)
static inline int dd_f_hid(int x)
{
    return x * 5 + 7;
}

static inline int dd_g_hid(int x)
{
    return x * 7 + 11;
}
#pragma GCC visibility pop

static inline int dd_a(int x)
{
    return dd_pad_31(x + 2) + 17;
}

static inline int dd_b(int x)
{
    return x * 3 + 29;
}

static inline int dd_c(int x)
{
    return dd_b(x + 1) + dd_g_hid(x + 4);
}

int deferred_asm_desc_run(int seed)
{
    return dd_a(seed) + dd_c(seed) + dd_f_hid(seed) + (int)un_check_chain(seed);
}
