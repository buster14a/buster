// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for sysv_packed_abi.c (#6955): tests both Clang->Buster and Buster->Clang calls.

#include "sysv_packed_abi.h"
#include <stdarg.h>
#include <stdio.h>

int sp_ret_sentinel_bad = 0;

int sp_c_fc1_p(int g0, double x0, struct SpFc1 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && s.tag == 7 && __real__ s.z == 3.25f && __imag__ s.z == 4.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sp_c_fc1_tag_o2(struct SpFc1 s, int tail)
{
    return (s.tag == 7 && tail == 11) ? 1 : 0;
}

struct SpFc1 sp_c_fc1_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpFc1 s = { 7, 3.25f + 4.5fi };
    return s;
}

int sp_c_fc1_v(int g0, double x0, ...)
{
    int ok = 0;
    if (g0 == 11 && x0 == 1.5)
    {
        va_list ap;
        va_start(ap, x0);
        struct SpFc1 s = va_arg(ap, struct SpFc1);
        int g1 = va_arg(ap, int);
        double x1 = va_arg(ap, double);
        va_end(ap);
        ok = (s.tag == 7 && __real__ s.z == 3.25f && __imag__ s.z == 4.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
    }
    return ok;
}

int sp_c_fc4_p(int g0, double x0, struct SpFc4 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && s.tag == 44 && __real__ s.z == 1.25f && __imag__ s.z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

struct SpFc4 sp_c_fc4_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpFc4 s = { 44, 1.25f + 2.5fi };
    return s;
}

int sp_c_zarr_p(int g0, struct SpZarrInt1 a, struct SpZarrInt4 b, struct SpZarrFc1 c, struct SpZarr2d1 d, struct SpZNested1 e, struct SpZNestedArr1 f, int tail)
{
    return (g0 == 11 && a.tag == 1 && b.tag == 2 && c.tag == 3 && d.tag == 4 && e.tag == 5 && f.tag == 6 && tail == 77) ? 1 : 0;
}

struct SpZarrInt1 sp_c_zarr1_r(int g0, int g1)
{
    if (g0 != 11 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpZarrInt1 s = { 1 };
    return s;
}

int sp_c_zarr_v(int g0, ...)
{
    int ok = 0;
    if (g0 == 11)
    {
        va_list ap;
        va_start(ap, g0);
        struct SpZarrInt1 a = va_arg(ap, struct SpZarrInt1);
        struct SpZarrInt4 b = va_arg(ap, struct SpZarrInt4);
        struct SpZNested1 e = va_arg(ap, struct SpZNested1);
        int g1 = va_arg(ap, int);
        va_end(ap);
        ok = (a.tag == 1 && b.tag == 2 && e.tag == 5 && g1 == 22) ? 1 : 0;
    }
    return ok;
}

int sp_c_bf64_p(int g0, struct SpBf64 s, int g1)
{
    return (g0 == 11 && s.tag == 7 && s.b == 0x1122334455667788ULL && g1 == 22) ? 1 : 0;
}

int sp_c_vec2f1_p(int g0, double x0, struct SpVec2f1 a, int tail)
{
    return (g0 == 11 && x0 == 1.5 && a.tag == 1 && a.v[0] == 1.5f && a.v[1] == 2.5f && tail == 55) ? 1 : 0;
}

struct SpVec2f1 sp_c_vec2f1_r(int g0, int g1)
{
    if (g0 != 11 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpVec2f1 s = { 1, { 1.5f, 2.5f } };
    return s;
}

int sp_c_scal_p(int g0, struct SpScal1 a, struct SpPtr1 b, int tail)
{
    return (g0 == 11 && a.tag == 7 && a.d == 6.25 && b.tag == 8 && b.p != 0 && tail == 99) ? 1 : 0;
}

SP_DEFINE_ATOMIC_REP(c)

int main(void)
{
    int marker = 1;
    struct SpFc0 f0 = { 3.25f + 4.5fi, 19 };
    struct SpFc1 f1 = { 7, 3.25f + 4.5fi };
    struct SpFc2 f2 = { { 2, 0 }, 1.25f + 2.5fi };
    struct SpFc3 f3 = { { 3, 0, 0 }, 1.25f + 2.5fi };
    struct SpFc4 f4 = { 44, 1.25f + 2.5fi };
    struct SpFc5 f5 = { { 5, 0, 0, 0, 0 }, 1.25f + 2.5fi };
    struct SpFc6 f6 = { { 6, 0, 0, 0, 0, 0 }, 1.25f + 2.5fi };
    struct SpFc7 f7 = { { 7, 0, 0, 0, 0, 0, 0 }, 1.25f + 2.5fi };
    struct SpFc8 f8 = { 88, 1.25f + 2.5fi };
    struct SpPack1Fc p1 = { 1, 1.5f + 2.5fi };
    struct SpPack2Fc p2 = { 2, 3.5f + 4.5fi };
    struct SpPack4Fc p4 = { 4, 5.5f + 6.5fi };
    struct SpNestedFc1 wn = { 11, { 1.5f + 2.5fi } };
    struct SpArrFc1 wa = { 12, { 3.5f + 4.5fi } };
    struct SpUnionFc1 wu = { 13, { .z = 5.5f + 6.5fi } };
    struct SpAnonFc1 wan = { 14, { 7.5f + 8.5fi } };
    struct SpDc0 dc0 = { 1.25 + 2.75i };
    struct SpDc1 dc1 = { 9, 3.25 + 4.75i };
    struct SpLdc0 ldc0 = { 5.25L + 6.75Li };

    struct SpVec2f1 v2f1 = { 1, { 1.5f, 2.5f } };
    struct SpVec2f4 v2f4 = { 2, { 3.5f, 4.5f } };
    struct SpVec2f8 v2f8 = { 3, { 5.5f, 6.5f } };
    struct SpVec2c1 v2c1 = { 4, { 11, 22 } };
    struct SpVec2c2 v2c2 = { { 5, 0 }, { 33, 44 } };
    struct SpVec4f0 v4f0 = { { 1.0f, 2.0f, 3.0f, 4.0f } };
    struct SpBf64 bf64 = { 7, 0x1122334455667788ULL };
    struct SpZarrInt1 za = { 1 };
    struct SpZarrInt4 zb = { 2 };
    struct SpZarrFc1 zc = { 3 };
    struct SpZarr2d1 zd = { 4 };
    struct SpZNested1 ze = { 5 };
    struct SpZNestedArr1 zf = { 6 };
    struct SpScal1 sc = { 7, 6.25 };
    struct SpPtr1 sp = { 8, &marker };

    sp_ret_sentinel_bad = 0;
    struct SpFc0 rf0 = sp_b_fc0_r(11, 1.5, 22);
    const int ok_rf0 = sp_ret_sentinel_bad == 0 && __real__ rf0.z == 3.25f && __imag__ rf0.z == 4.5f && rf0.end == 19;
    sp_ret_sentinel_bad = 0;
    struct SpFc1 rf1 = sp_b_fc1_r(11, 1.5, 22);
    const int ok_rf1 = sp_ret_sentinel_bad == 0 && rf1.tag == 7 && __real__ rf1.z == 3.25f && __imag__ rf1.z == 4.5f;
    sp_ret_sentinel_bad = 0;
    struct SpFc4 rf4 = sp_b_fc4_r(11, 1.5, 22);
    const int ok_rf4 = sp_ret_sentinel_bad == 0 && rf4.tag == 44 && __real__ rf4.z == 1.25f && __imag__ rf4.z == 2.5f;
    sp_ret_sentinel_bad = 0;
    struct SpDc1 rdc1 = sp_b_dc1_r(11, 22);
    const int ok_rdc1 = sp_ret_sentinel_bad == 0 && rdc1.tag == 9 && __real__ rdc1.z == 3.25 && __imag__ rdc1.z == 4.75;
    sp_ret_sentinel_bad = 0;
    struct SpVec2f1 rvf1 = sp_b_vec2f1_r(11, 22);
    const int ok_rvf1 = sp_ret_sentinel_bad == 0 && rvf1.tag == 1 && rvf1.v[0] == 1.5f && rvf1.v[1] == 2.5f;
    sp_ret_sentinel_bad = 0;
    struct SpBf64 rbf = sp_b_bf64_r(11, 22);
    const int ok_rbf = sp_ret_sentinel_bad == 0 && rbf.tag == 7 && rbf.b == 0x1122334455667788ULL;
    sp_ret_sentinel_bad = 0;
    struct SpZarrInt1 rz = sp_b_zarr1_r(11, 22);
    const int ok_rz = sp_ret_sentinel_bad == 0 && rz.tag == 1;

    printf("fc %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
           sp_b_fc0_p(11, 1.5, f0, 22, 2.5), ok_rf0,
           sp_b_fc1_p(11, 1.5, f1, 22, 2.5), ok_rf1,
           sp_b_fc1_v(11, 1.5, f1, 22, 2.5),
           sp_b_fc1_s(1, 2, 3, 4, 5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, f1, 99, 10.5),
           sp_b_fc2_p(11, 1.5, f2, 22, 2.5), sp_b_fc3_p(11, 1.5, f3, 22, 2.5),
           sp_b_fc4_p(11, 1.5, f4, 22, 2.5), ok_rf4, sp_b_fc4_v(11, 1.5, f4, 22, 2.5),
           sp_b_fc5_p(11, 1.5, f5, 22, 2.5), sp_b_fc6_p(11, 1.5, f6, 22, 2.5),
           sp_b_fc7_p(11, 1.5, f7, 22, 2.5), sp_b_fc8_p(11, 1.5, f8, 22, 2.5),
           sp_b_pack_fc_p(p1, p2, p4, 77), sp_b_wrap_fc_p(wn, wa, wu, wan, 88),
           sp_b_dc_p(dc0, dc1, ldc0, 66) && ok_rdc1);
    printf("other %d %d %d %d %d %d %d %d %d\n",
           sp_b_vec_p(11, 1.5, v2f1, v2f4, v2f8, v2c1, v2c2, v4f0, 55), ok_rvf1,
           sp_b_bf64_p(11, bf64, 22), ok_rbf, sp_b_bf64_v(11, bf64, 22),
           sp_b_zarr_p(11, za, zb, zc, zd, ze, zf, 77), ok_rz, sp_b_zarr_v(11, za, zb, ze, 22),
           sp_b_scal_p(11, sc, sp, 99));
    int ok_atomic_rep;
    SP_CALL_ATOMIC_REP(b, ok_atomic_rep);
    printf("atomic and repeated %d\n", ok_atomic_rep);
    printf("b2c %d %d %d\n", sp_b_run_to_clang(&marker), sp_b_fc1_tag_o2(f1, 11), sp_b_fc1_tag_o2_to_c(f1, 11));
    return 0;
}
