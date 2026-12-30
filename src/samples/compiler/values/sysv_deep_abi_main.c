// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for sysv_deep_abi.c (#6956): tests bidirectional Clang <-> Buster calls at depths 32 and 66.

#include "sysv_deep_abi.h"
#include <stdarg.h>
#include <stdio.h>

int sd_ret_sentinel_bad = 0;

int sd_c_int32_p(int g0, double x0, struct SdInt32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && SD_A32(s).value == 42 && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

struct SdInt32 sd_c_int32_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    struct SdInt32 s = { 42 };
    return s;
}

int sd_c_int32_v(int g0, double x0, ...)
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

int sd_c_int66_p(int g0, struct SdInt66 s, int g1)
{
    return (g0 == 11 && SD_A66(s).value == 66 && g1 == 22) ? 1 : 0;
}

int sd_c_mix32_p(int g0, double x0, struct SdMix32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && SD_A32(s).a == 17 && SD_A32(s).b == 6.25 && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

struct SdMix32 sd_c_mix32_r(int g0, double x0, int g1)
{
    if (g0 != 11 || x0 != 1.5 || g1 != 22)
    {
        sd_ret_sentinel_bad = 1;
    }
    struct SdMix32 s = { 17, 6.25 };
    return s;
}

int sd_c_fc32_p(int g0, double x0, struct SdFc32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && __real__ SD_A32(s).z == 1.5f && __imag__ SD_A32(s).z == 2.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sd_c_vec32_p(int g0, double x0, struct SdVec32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && SD_A32(s).v[0] == 1.5f && SD_A32(s).v[3] == 4.5f && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sd_c_arr32_p(int g0, struct SdArr32 s, int g1)
{
    return (g0 == 11 && SD_AR32(s).value == 77 && g1 == 22) ? 1 : 0;
}

int sd_c_un32_p(int g0, double x0, union SdUn32 s, int g1, double x1)
{
    return (g0 == 11 && x0 == 1.5 && SD_A32(s).value == 7.25 && g1 == 22 && x1 == 2.5) ? 1 : 0;
}

int sd_c_unal32_p(int g0, struct SdUnal32 s, int g1)
{
    return (g0 == 11 && SD_A32(s).c == 5 && SD_A32(s).value == 99 && g1 == 22) ? 1 : 0;
}

int main(void)
{
    struct SdInt32 i32 = { 42 };
    struct SdInt66 i66 = { 66 };
    struct SdFlt32 fl32 = { 3.5f };
    struct SdMix32 m32 = { 17, 6.25 };
    struct SdFc32 fc32 = { 1.5f + 2.5fi };
    struct SdVec32 v32 = { { 1.5f, 2.5f, 3.5f, 4.5f } };
    struct SdArr32 a32 = { 77 };
    union SdUn32 u32 = { 7.25 };
    struct SdUnal32 n32 = { 5, 99 };

    sd_ret_sentinel_bad = 0;
    struct SdInt32 ri32 = sd_b_int32_r(11, 1.5, 22);
    const int ok_ri32 = sd_ret_sentinel_bad == 0 && SD_A32(ri32).value == 42;
    sd_ret_sentinel_bad = 0;
    struct SdInt66 ri66 = sd_b_int66_r(11, 22);
    const int ok_ri66 = sd_ret_sentinel_bad == 0 && SD_A66(ri66).value == 66;
    sd_ret_sentinel_bad = 0;
    struct SdFlt32 rfl32 = sd_b_flt32_r(11, 1.5, 22);
    const int ok_rfl32 = sd_ret_sentinel_bad == 0 && SD_A32(rfl32).value == 3.5f;
    sd_ret_sentinel_bad = 0;
    struct SdMix32 rm32 = sd_b_mix32_r(11, 1.5, 22);
    const int ok_rm32 = sd_ret_sentinel_bad == 0 && SD_A32(rm32).a == 17 && SD_A32(rm32).b == 6.25;
    sd_ret_sentinel_bad = 0;
    struct SdFc32 rfc32 = sd_b_fc32_r(11, 1.5, 22);
    const int ok_rfc32 = sd_ret_sentinel_bad == 0 && __real__ SD_A32(rfc32).z == 1.5f && __imag__ SD_A32(rfc32).z == 2.5f;
    sd_ret_sentinel_bad = 0;
    struct SdVec32 rv32 = sd_b_vec32_r(11, 1.5, 22);
    const int ok_rv32 = sd_ret_sentinel_bad == 0 && SD_A32(rv32).v[0] == 1.5f && SD_A32(rv32).v[3] == 4.5f;
    sd_ret_sentinel_bad = 0;
    struct SdArr32 ra32 = sd_b_arr32_r(11, 22);
    const int ok_ra32 = sd_ret_sentinel_bad == 0 && SD_AR32(ra32).value == 77;
    sd_ret_sentinel_bad = 0;
    union SdUn32 ru32 = sd_b_un32_r(11, 1.5, 22);
    const int ok_ru32 = sd_ret_sentinel_bad == 0 && SD_A32(ru32).value == 7.25;
    sd_ret_sentinel_bad = 0;
    struct SdUnal32 rn32 = sd_b_unal32_r(11, 22);
    const int ok_rn32 = sd_ret_sentinel_bad == 0 && SD_A32(rn32).c == 5 && SD_A32(rn32).value == 99;

    printf("c2b %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
           sd_b_int32_p(11, 1.5, i32, 22, 2.5), ok_ri32,
           sd_b_int32_v(11, 1.5, i32, 22, 2.5),
           sd_b_int32_s(1, 2, 3, 4, 5, 6, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, i32, 99, 10.5),
           sd_b_int66_p(11, i66, 22), ok_ri66,
           sd_b_flt32_p(11, 1.5, fl32, 22, 2.5), ok_rfl32,
           sd_b_mix32_p(11, 1.5, m32, 22, 2.5), ok_rm32,
           sd_b_mix32_v(11, 1.5, m32, 22, 2.5),
           sd_b_fc32_p(11, 1.5, fc32, 22, 2.5), ok_rfc32,
           sd_b_vec32_p(11, 1.5, v32, 22, 2.5), ok_rv32,
           sd_b_arr32_p(11, a32, 22), ok_ra32,
           sd_b_un32_p(11, 1.5, u32, 22, 2.5), ok_ru32,
           sd_b_unal32_p(11, n32, 22), ok_rn32);
    printf("b2c %d %d\n", sd_b_run_to_clang(), sd_b_deep_const_and_zero());
    return 0;
}
