// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Deeply nested structs/unions/arrays past 32 levels: SysV ABI classification,
// constant object designation (depth 66), and deep zero initializers (#6956).

#include "sysv_deep_abi.h"
#include <stdarg.h>

extern int sd_ret_sentinel_bad;

static const struct SdInt32 sd_val_int32 = { 42 };
static const struct SdInt66 sd_val_int66 = { 66 };
static const struct SdFlt32 sd_val_flt32 = { 3.5f };
static const struct SdMix32 sd_val_mix32 = { 17, 6.25 };
static const struct SdVec32 sd_val_vec32 = { { 1.5f, 2.5f, 3.5f, 4.5f } };
static const struct SdArr32 sd_val_arr32 = { 77 };
static const union SdUn32 sd_val_un32 = { 7.25 };
static const struct SdUnal32 sd_val_unal32 = { 5, 99 };

int sd_b_int32_p(int g0, double x0, struct SdInt32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && SD_A32(s).value == 42 && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

struct SdInt32 sd_b_int32_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    return sd_val_int32;
}

int sd_b_int32_v(int g0, double x0, ...)
{
    int ok = 0;
    if (g0 == 11 && x0 == 1.5)
    {
        va_list ap;
        va_start(ap, x0);
        struct SdInt32 s = va_arg(ap, struct SdInt32);
        int g1 = va_arg(ap, int);
        double x1 = va_arg(ap, double);
        va_end(ap);
        ok = (SD_A32(s).value == 42 && g1 == 22 && x1 == 2.5) ? 1 : 0;
    }
    return ok;
}

int sd_b_int32_s(int a0, int a1, int a2, int a3, int a4, int a5, double d0, double d1, double d2, double d3, double d4, double d5, double d6, double d7, struct SdInt32 s, int tail, double dtail)
{
    return (a0 == 1 && a1 == 2 && a2 == 3 && a3 == 4 && a4 == 5 && a5 == 6 &&
            d0 == 1.0 && d1 == 2.0 && d2 == 3.0 && d3 == 4.0 && d4 == 5.0 && d5 == 6.0 && d6 == 7.0 && d7 == 8.0 &&
            SD_A32(s).value == 42 && tail == 99 && dtail == 10.5) ? 1 : 0;
}

int sd_b_int66_p(int g0, struct SdInt66 s, int g1)
{
    return (g0 == 11 && SD_A66(s).value == 66 && g1 == 22) ? 1 : 0;
}

struct SdInt66 sd_b_int66_r(int g0, int g1)
{
    if (g0 != 11 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    return sd_val_int66;
}

int sd_b_flt32_p(int g0, double x0, struct SdFlt32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && SD_A32(s).value == 3.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

struct SdFlt32 sd_b_flt32_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    return sd_val_flt32;
}

int sd_b_mix32_p(int g0, double x0, struct SdMix32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && SD_A32(s).a == 17 && SD_A32(s).b == 6.25 && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

struct SdMix32 sd_b_mix32_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    return sd_val_mix32;
}

int sd_b_mix32_v(int g0, double x0, ...)
{
    int ok = 0;
    if (g0 == 11 && x0 == 1.5)
    {
        va_list ap;
        va_start(ap, x0);
        struct SdMix32 s = va_arg(ap, struct SdMix32);
        int g1 = va_arg(ap, int);
        double x1 = va_arg(ap, double);
        va_end(ap);
        ok = (SD_A32(s).a == 17 && SD_A32(s).b == 6.25 && g1 == 22 && x1 == 2.5) ? 1 : 0;
    }
    return ok;
}

int sd_b_fc32_p(int g0, double x0, struct SdFc32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && __real__ SD_A32(s).z == 1.5f && __imag__ SD_A32(s).z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

struct SdFc32 sd_b_fc32_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    struct SdFc32 s = { 1.5f + 2.5fi };
    return s;
}

int sd_b_vec32_p(int g0, double x0, struct SdVec32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && SD_A32(s).v[0] == 1.5f && SD_A32(s).v[3] == 4.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

struct SdVec32 sd_b_vec32_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    return sd_val_vec32;
}

int sd_b_arr32_p(int g0, struct SdArr32 s, int g1)
{
    return (g0 == 11 && SD_AR32(s).value == 77 && g1 == 22) ? 1 : 0;
}

struct SdArr32 sd_b_arr32_r(int g0, int g1)
{
    if (g0 != 11 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    return sd_val_arr32;
}

int sd_b_un32_p(int g0, double x0, union SdUn32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && SD_A32(s).value == 7.25 && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

union SdUn32 sd_b_un32_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    return sd_val_un32;
}

int sd_b_unal32_p(int g0, struct SdUnal32 s, int g1)
{
    return (g0 == 11 && SD_A32(s).c == 5 && SD_A32(s).value == 99 && g1 == 22) ? 1 : 0;
}

struct SdUnal32 sd_b_unal32_r(int g0, int g1)
{
    if (g0 != 11 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    return sd_val_unal32;
}

static int sd_b_call_clang_complex(void)
{
    struct SdFc32 fc = { 1.5f + 2.5fi };
    return sd_c_fc32_p(11, 1.5, fc, 22, 2.5);
}

static int sd_b_call_clang_plain(void)
{
    int ok = 1;
    ok &= sd_c_int32_p(11, 1.5, sd_val_int32, 22, 2.5);
    sd_ret_sentinel_bad = 0;
    struct SdInt32 ri = sd_c_int32_r(11, 1.5, 22);
    ok &= (sd_ret_sentinel_bad == 0 && SD_A32(ri).value == 42);
    ok &= sd_c_int32_v(11, 1.5, sd_val_int32, 22, 2.5);
    ok &= sd_c_int66_p(11, sd_val_int66, 22);
    ok &= sd_c_mix32_p(11, 1.5, sd_val_mix32, 22, 2.5);
    sd_ret_sentinel_bad = 0;
    struct SdMix32 rm = sd_c_mix32_r(11, 1.5, 22);
    ok &= (sd_ret_sentinel_bad == 0 && SD_A32(rm).a == 17 && SD_A32(rm).b == 6.25);
    ok &= sd_c_vec32_p(11, 1.5, sd_val_vec32, 22, 2.5);
    ok &= sd_c_arr32_p(11, sd_val_arr32, 22);
    ok &= sd_c_un32_p(11, 1.5, sd_val_un32, 22, 2.5);
    ok &= sd_c_unal32_p(11, sd_val_unal32, 22);
    return ok;
}

int sd_b_run_to_clang(void)
{
    return sd_b_call_clang_complex() + sd_b_call_clang_plain() * 2;
}

static const struct SdInt66 sd_const_deep = { 123 };
static const int* const sd_const_deep_ptr = &SD_A66(sd_const_deep).value;
static int sd_const_folded = *sd_const_deep_ptr;
static struct SdInt18 sd_zero_deep = { { { { { { { { { { { { { { { { { { { 0 } } } } } } } } } } } } } } } } } } };

int sd_b_deep_const_and_zero(void)
{
    return (sd_const_folded == 123 && SD_A8(SD_A8(sd_zero_deep)).a.a.value == 0) ? 1 : 0;
}
