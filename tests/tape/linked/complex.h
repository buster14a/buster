// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4641: cross-linked SysV ABI checks for _Complex float, double, and long double.

#define CX_MK(t, re, im) ((union { _Complex t z; t xy[2]; }){ .xy = { (re), (im) } }.z)
#define CX_RE(t, v) ((union { _Complex t z; t xy[2]; }){ .z = (v) }.xy[0])
#define CX_IM(t, v) ((union { _Complex t z; t xy[2]; }){ .z = (v) }.xy[1])

struct ComplexBox
{
    char c;
    _Complex float v;
    char d;
};

extern _Complex float shared_cf;
extern _Complex double shared_cd;
extern _Complex long double shared_cld;

void cx_init_shared(void);
_Complex float cx_mul_cf(_Complex float a, _Complex float b);
_Complex double cx_div_cd(_Complex double a, _Complex double b);
_Complex long double cx_mul_cld(_Complex long double a, _Complex long double b);
_Complex long double cx_div_cld(_Complex long double a, _Complex long double b);
_Complex float cx_spill_cf(
    double d0, double d1, double d2, double d3, double d4, double d5, double d6,
    _Complex float in_xmm7, _Complex float on_stack);
_Complex double cx_spill_cd(
    double d0, double d1, double d2, double d3, double d4, double d5, double d6,
    _Complex double on_stack);
long cx_take_box(long before, struct ComplexBox box, long after);
struct ComplexBox cx_give_box(long seed);
