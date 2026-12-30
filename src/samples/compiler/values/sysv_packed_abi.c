// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// SysV AMD64 ABI classification of packed structs with unaligned complex, vector, bit-field,
// zero-length array, nested struct/union and scalar members (#6955).

#include "sysv_packed_abi.h"
#include <stdarg.h>

extern int sp_ret_sentinel_bad;

int sp_b_fc0_p(int g0, double x0, struct SpFc0 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && __real__ s.z == 3.25f && __imag__ s.z == 4.5f && s.end == 19 && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

struct SpFc0 sp_b_fc0_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpFc0 s = { 3.25f + 4.5fi, 19 };
    return s;
}

int sp_b_fc1_p(int g0, double x0, struct SpFc1 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && s.tag == 7 && __real__ s.z == 3.25f && __imag__ s.z == 4.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sp_b_fc1_tag_o2(struct SpFc1 s, int tail)
{
    return (s.tag == 7 && tail == 11) ? 1 : 0;
}

int sp_b_fc1_tag_o2_to_c(struct SpFc1 s, int tail)
{
    return sp_c_fc1_tag_o2(s, tail);
}

struct SpFc1 sp_b_fc1_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpFc1 s = { 7, 3.25f + 4.5fi };
    return s;
}

int sp_b_fc1_v(int g0, double x0, ...)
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

int sp_b_fc1_s(int a0, int a1, int a2, int a3, int a4, double d0, double d1, double d2, double d3, double d4, double d5, double d6, struct SpFc1 s, int tail, double dtail)
{
    return (a0 == 1 && a1 == 2 && a2 == 3 && a3 == 4 && a4 == 5 &&
            d0 == 1.0 && d1 == 2.0 && d2 == 3.0 && d3 == 4.0 && d4 == 5.0 && d5 == 6.0 && d6 == 7.0 &&
            s.tag == 7 && __real__ s.z == 3.25f && __imag__ s.z == 4.5f && tail == 99 && dtail == 10.5) ? 1 : 0;
}

int sp_b_fc2_p(int g0, double x0, struct SpFc2 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && s.pad[0] == 2 && __real__ s.z == 1.25f && __imag__ s.z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sp_b_fc3_p(int g0, double x0, struct SpFc3 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && s.pad[0] == 3 && __real__ s.z == 1.25f && __imag__ s.z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sp_b_fc4_p(int g0, double x0, struct SpFc4 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && s.tag == 44 && __real__ s.z == 1.25f && __imag__ s.z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

struct SpFc4 sp_b_fc4_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpFc4 s = { 44, 1.25f + 2.5fi };
    return s;
}

int sp_b_fc4_v(int g0, double x0, ...)
{
    int ok = 0;
    if (g0 == 11 && x0 == 1.5)
    {
        va_list ap;
        va_start(ap, x0);
        struct SpFc4 s = va_arg(ap, struct SpFc4);
        int g1 = va_arg(ap, int);
        double x1 = va_arg(ap, double);
        va_end(ap);
        ok = (s.tag == 44 && __real__ s.z == 1.25f && __imag__ s.z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
    }
    return ok;
}

int sp_b_fc5_p(int g0, double x0, struct SpFc5 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && s.pad[0] == 5 && __real__ s.z == 1.25f && __imag__ s.z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sp_b_fc6_p(int g0, double x0, struct SpFc6 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && s.pad[0] == 6 && __real__ s.z == 1.25f && __imag__ s.z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sp_b_fc7_p(int g0, double x0, struct SpFc7 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && s.pad[0] == 7 && __real__ s.z == 1.25f && __imag__ s.z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sp_b_fc8_p(int g0, double x0, struct SpFc8 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && s.tag == 88 && __real__ s.z == 1.25f && __imag__ s.z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sp_b_pack_fc_p(struct SpPack1Fc s1, struct SpPack2Fc s2, struct SpPack4Fc s4, int tail)
{
    return (s1.tag == 1 && __real__ s1.z == 1.5f && __imag__ s1.z == 2.5f &&
            s2.tag == 2 && __real__ s2.z == 3.5f && __imag__ s2.z == 4.5f &&
            s4.tag == 4 && __real__ s4.z == 5.5f && __imag__ s4.z == 6.5f && tail == 77) ? 1 : 0;
}

int sp_b_wrap_fc_p(struct SpNestedFc1 a, struct SpArrFc1 b, struct SpUnionFc1 c, struct SpAnonFc1 d, int tail)
{
    return (a.tag == 11 && __real__ a.in.z == 1.5f && __imag__ a.in.z == 2.5f &&
            b.tag == 12 && __real__ b.z[0] == 3.5f && __imag__ b.z[0] == 4.5f &&
            c.tag == 13 && __real__ c.u.z == 5.5f && __imag__ c.u.z == 6.5f &&
            d.tag == 14 && __real__ d.z == 7.5f && __imag__ d.z == 8.5f && tail == 88) ? 1 : 0;
}

int sp_b_dc_p(struct SpDc0 d0, struct SpDc1 d1, struct SpLdc0 l0, int tail)
{
    return (__real__ d0.z == 1.25 && __imag__ d0.z == 2.75 &&
            d1.tag == 9 && __real__ d1.z == 3.25 && __imag__ d1.z == 4.75 &&
            __real__ l0.z == 5.25L && __imag__ l0.z == 6.75L && tail == 66) ? 1 : 0;
}

struct SpDc1 sp_b_dc1_r(int g0, int g1)
{
    if (g0 != 11 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpDc1 s = { 9, 3.25 + 4.75i };
    return s;
}

int sp_b_vec_p(int g0, double x0, struct SpVec2f1 a, struct SpVec2f4 b, struct SpVec2f8 c, struct SpVec2c1 d, struct SpVec2c2 e, struct SpVec4f0 f, int tail)
{
    return (g0 == 11 && x0 == 1.5 &&
            a.tag == 1 && a.v[0] == 1.5f && a.v[1] == 2.5f &&
            b.tag == 2 && b.v[0] == 3.5f && b.v[1] == 4.5f &&
            c.tag == 3 && c.v[0] == 5.5f && c.v[1] == 6.5f &&
            d.tag == 4 && d.v[0] == 11 && d.v[1] == 22 &&
            e.pad[0] == 5 && e.v[0] == 33 && e.v[1] == 44 &&
            f.v[0] == 1.0f && f.v[3] == 4.0f && tail == 55) ? 1 : 0;
}

struct SpVec2f1 sp_b_vec2f1_r(int g0, int g1)
{
    if (g0 != 11 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpVec2f1 s = { 1, { 1.5f, 2.5f } };
    return s;
}

int sp_b_bf64_p(int g0, struct SpBf64 s, int g1)
{
    return (g0 == 11 && s.tag == 7 && s.b == 0x1122334455667788ULL && g1 == 22) ? 1 : 0;
}

struct SpBf64 sp_b_bf64_r(int g0, int g1)
{
    if (g0 != 11 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpBf64 s = { 7, 0x1122334455667788ULL };
    return s;
}

int sp_b_bf64_v(int g0, ...)
{
    int ok = 0;
    if (g0 == 11)
    {
        va_list ap;
        va_start(ap, g0);
        struct SpBf64 s = va_arg(ap, struct SpBf64);
        int g1 = va_arg(ap, int);
        va_end(ap);
        ok = (s.tag == 7 && s.b == 0x1122334455667788ULL && g1 == 22) ? 1 : 0;
    }
    return ok;
}

int sp_b_zarr_p(int g0, struct SpZarrInt1 a, struct SpZarrInt4 b, struct SpZarrFc1 c, struct SpZarr2d1 d, struct SpZNested1 e, struct SpZNestedArr1 f, int tail)
{
    return (g0 == 11 && a.tag == 1 && b.tag == 2 && c.tag == 3 && d.tag == 4 && e.tag == 5 && f.tag == 6 && tail == 77) ? 1 : 0;
}

struct SpZarrInt1 sp_b_zarr1_r(int g0, int g1)
{
    if (g0 != 11 || g1 != 22)
    {
        sp_ret_sentinel_bad = 1;
    }
    struct SpZarrInt1 s = { 1 };
    return s;
}

int sp_b_zarr_v(int g0, ...)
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

int sp_b_scal_p(int g0, struct SpScal1 a, struct SpPtr1 b, int tail)
{
    return (g0 == 11 && a.tag == 7 && a.d == 6.25 && b.tag == 8 && b.p != 0 && tail == 99) ? 1 : 0;
}

static int sp_b_call_clang_complex(void)
{
    int ok = 1;
    struct SpFc1 s1 = { 7, 3.25f + 4.5fi };
    struct SpFc4 s4 = { 44, 1.25f + 2.5fi };
    ok &= sp_c_fc1_p(11, 1.5, s1, 22, 2.5);
    sp_ret_sentinel_bad = 0;
    struct SpFc1 r1 = sp_c_fc1_r(11, 1.5, 22);
    ok &= (sp_ret_sentinel_bad == 0 && r1.tag == 7 && __real__ r1.z == 3.25f && __imag__ r1.z == 4.5f);
    ok &= sp_c_fc1_v(11, 1.5, s1, 22, 2.5);
    ok &= sp_c_fc4_p(11, 1.5, s4, 22, 2.5);
    sp_ret_sentinel_bad = 0;
    struct SpFc4 r4 = sp_c_fc4_r(11, 1.5, 22);
    ok &= (sp_ret_sentinel_bad == 0 && r4.tag == 44 && __real__ r4.z == 1.25f && __imag__ r4.z == 2.5f);
    return ok;
}

static int sp_b_call_clang_noncomplex(const void* marker)
{
    int ok = 1;
    struct SpZarrInt1 za = { 1 };
    struct SpZarrInt4 zb = { 2 };
    struct SpZarrFc1 zc = { 3 };
    struct SpZarr2d1 zd = { 4 };
    struct SpZNested1 ze = { 5 };
    struct SpZNestedArr1 zf = { 6 };
    ok &= sp_c_zarr_p(11, za, zb, zc, zd, ze, zf, 77);
    sp_ret_sentinel_bad = 0;
    struct SpZarrInt1 rz = sp_c_zarr1_r(11, 22);
    ok &= (sp_ret_sentinel_bad == 0 && rz.tag == 1);
    ok &= sp_c_zarr_v(11, za, zb, ze, 22);
    struct SpBf64 bf = { 7, 0x1122334455667788ULL };
    ok &= sp_c_bf64_p(11, bf, 22);
    struct SpVec2f1 vf = { 1, { 1.5f, 2.5f } };
    ok &= sp_c_vec2f1_p(11, 1.5, vf, 55);
    sp_ret_sentinel_bad = 0;
    struct SpVec2f1 rvf = sp_c_vec2f1_r(11, 22);
    ok &= (sp_ret_sentinel_bad == 0 && rvf.tag == 1 && rvf.v[0] == 1.5f && rvf.v[1] == 2.5f);
    struct SpScal1 sc = { 7, 6.25 };
    struct SpPtr1 sp = { 8, marker };
    ok &= sp_c_scal_p(11, sc, sp, 99);
    return ok;
}

SP_DEFINE_ATOMIC_REP(b)

static int sp_b_call_clang_atomic_rep(void)
{
    int ok;
    SP_CALL_ATOMIC_REP(c, ok);
    return ok;
}

int sp_b_run_to_clang(const void* marker)
{
    return sp_b_call_clang_complex() + sp_b_call_clang_noncomplex(marker) * 2 + sp_b_call_clang_atomic_rep() * 4;
}
