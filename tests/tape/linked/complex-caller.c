// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4641: caller cross-linked with the other compiler's callee.

#include "complex.h"

_Static_assert(sizeof(struct ComplexBox) == 16 && _Alignof(struct ComplexBox) == 4, "struct ComplexBox ABI layout");

int main(void)
{
    long errors = 0;

    // Shared globals across TUs (static real init, then full complex init)
    errors += (CX_RE(float, shared_cf) != 1.5f) + (CX_IM(float, shared_cf) != 0.0f);
    errors += (CX_RE(double, shared_cd) != 3.25) + (CX_IM(double, shared_cd) != 0.0);
    errors += (CX_RE(long double, shared_cld) != 5.5L) + (CX_IM(long double, shared_cld) != 0.0L);
    cx_init_shared();
    errors += (CX_RE(float, shared_cf) != 1.5f) + (CX_IM(float, shared_cf) != -2.5f);
    errors += (CX_RE(double, shared_cd) != 3.25) + (CX_IM(double, shared_cd) != 4.75);
    errors += (CX_RE(long double, shared_cld) != 5.5L) + (CX_IM(long double, shared_cld) != -6.5L);

    // __mulsc3: (2 + 3i) * (4 - 5i) = 23 + 2i
    _Complex float mf = cx_mul_cf(CX_MK(float, 2.0f, 3.0f), CX_MK(float, 4.0f, -5.0f));
    errors += (CX_RE(float, mf) != 23.0f) + (CX_IM(float, mf) != 2.0f);

    // __divdc3: (10 + 14i) / (2 + 2i) = 6 + 1i
    _Complex double dd = cx_div_cd(CX_MK(double, 10.0, 14.0), CX_MK(double, 2.0, 2.0));
    errors += (CX_RE(double, dd) != 6.0) + (CX_IM(double, dd) != 1.0);

    // __mulxc3: (3 + 4i) * (5 - 2i) = 23 + 14i
    _Complex long double mld = cx_mul_cld(CX_MK(long double, 3.0L, 4.0L), CX_MK(long double, 5.0L, -2.0L));
    errors += (CX_RE(long double, mld) != 23.0L) + (CX_IM(long double, mld) != 14.0L);

    // __divxc3: (10 + 14i) / (2 + 2i) = 6 + 1i
    _Complex long double dld = cx_div_cld(CX_MK(long double, 10.0L, 14.0L), CX_MK(long double, 2.0L, 2.0L));
    errors += (CX_RE(long double, dld) != 6.0L) + (CX_IM(long double, dld) != 1.0L);

    // XMM boundary spill for float _Complex (in xmm7 + stack) and double _Complex (whole pair spills to stack)
    _Complex float scf = cx_spill_cf(
        1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0,
        CX_MK(float, 10.0f, 25.0f), CX_MK(float, 30.0f, 5.0f));
    errors += (CX_RE(float, scf) != 68.0f) + (CX_IM(float, scf) != 20.0f);

    _Complex double scd = cx_spill_cd(
        1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0,
        CX_MK(double, 100.0, -15.0));
    errors += (CX_RE(double, scd) != 128.0) + (CX_IM(double, scd) != -30.0);

    // Struct carrying _Complex float across ABI
    struct ComplexBox box = { 3, CX_MK(float, 2.5f, -4.5f), 7 };
    errors += cx_take_box(11, box, 19);
    struct ComplexBox got = cx_give_box(8);
    errors += (got.c != 8) + (CX_RE(float, got.v) != 4.0f) + (CX_IM(float, got.v) != -8.0f) + (got.d != 9);

    return errors != 0;
}
