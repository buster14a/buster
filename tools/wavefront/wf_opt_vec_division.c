// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Division of integers in the lanes of 64 bytes as rows of the IR's text (#6125). There is no instruction for it, so it goes through floating
// point: docs/wavefront-vectors.md, "Integer division", has the steps, why each quotient is exact and what environment that needs. With
// exceptions masked a divisor of 0 gives some number, and nothing traps. The tests of the IR and of B2 include this file.
#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct WfDivisionText WfDivisionText;
struct WfDivisionText
{
    char* out;
    size_t room;
    size_t used;  // ROOM if there was too little
    uint32_t row; // the next one's number
};

// The steps for 64 bits, each with something left out: a test that can't tell one from the whole shows nothing.
enum WfDivisionMistake
{
    WF_DIVISION_RIGHT,
    WF_DIVISION_FIRST_NOT_SMALLER,  // the first quotient isn't made too small
    WF_DIVISION_SECOND_NOT_SMALLER, // nor the second one
    WF_DIVISION_ONE_ROUND,
    WF_DIVISION_NO_LAST_STEP, // what may be missing at the end isn't added
    WF_DIVISION_MISTAKES,
};

// Appends a row of type TYPE with the operation that FORMAT writes. Its number.
__attribute__((format(printf, 3, 4))) static uint32_t wf_division_row(WfDivisionText* t, const char* type, const char* format, ...)
{
    char operation[160];
    va_list args;
    va_start(args, format);
    (void)vsnprintf(operation, sizeof(operation), format, args);
    va_end(args);
    const int n = t->used < t->room ? snprintf(t->out + t->used, t->room - t->used, "  %%%u:%s = %s\n", t->row, type, operation) : 0;
    t->used = t->used < t->room && (size_t)n < t->room - t->used ? t->used + (size_t)n : t->room;
    t->row += 1u;
    return t->row - 1u;
}

// VALUE, or its negative in the lanes of 64 bits where SIGN is one, against row ZERO and with row EVERY's lanes.
static uint32_t wf_division_signed(WfDivisionText* t, uint32_t value, uint32_t sign, uint32_t zero, uint32_t every)
{
    const uint32_t negative = wf_division_row(t, "k8", "vec.cmp cmp.i64 %%%u, %%%u, %%%u imm 1", sign, zero, every);
    const uint32_t other = wf_division_row(t, "v512", "vec.bin psubq %%%u, %%%u imm 0", zero, value);
    return wf_division_row(t, "v512", "vec.ter blend.q %%%u, %%%u, %%%u imm 0", value, other, negative);
}

// Lanes of 64 bits: two rounds in double precision, each with a quotient that is a little too small, and at most 1 more.
static void wf_division_64(WfDivisionText* t, bool with_sign, enum WfDivisionMistake mistake, uint32_t a, uint32_t b, uint32_t* quotient, uint32_t* remainder)
{
    const uint32_t zero = with_sign ? wf_division_row(t, "v512", "fconst 0x0 0x0") : 0u;
    const uint32_t every = wf_division_row(t, "k8", "iconst 0xff");
    const uint32_t less = wf_division_row(t, "v512", "fconst 0x3feffffffffffff8 0x3feffffffffffff8"); // 1 - 2^-50
    uint32_t left = a;
    uint32_t by = b;
    if (with_sign)
    {
        const uint32_t minus_a = wf_division_row(t, "v512", "vec.bin psubq %%%u, %%%u imm 0", zero, a);
        const uint32_t minus_b = wf_division_row(t, "v512", "vec.bin psubq %%%u, %%%u imm 0", zero, b);
        left = wf_division_row(t, "v512", "vec.bin max.i64 %%%u, %%%u imm 0", a, minus_a);
        by = wf_division_row(t, "v512", "vec.bin max.i64 %%%u, %%%u imm 0", b, minus_b);
    }
    const uint32_t real = wf_division_row(t, "v512", "vec.un cvt.u64.f64 %%%u imm 0", by);
    uint32_t total = 0u;
    for (uint32_t round = 0u; round < (mistake == WF_DIVISION_ONE_ROUND ? 1u : 2u); round += 1u)
    {
        const bool smaller = mistake != (round == 0u ? WF_DIVISION_FIRST_NOT_SMALLER : WF_DIVISION_SECOND_NOT_SMALLER);
        const uint32_t number = wf_division_row(t, "v512", "vec.un cvt.u64.f64 %%%u imm 0", left);
        const uint32_t near = wf_division_row(t, "v512", "vec.bin divpd %%%u, %%%u imm 0", number, real);
        const uint32_t below = smaller ? wf_division_row(t, "v512", "vec.bin mulpd %%%u, %%%u imm 0", near, less) : near;
        const uint32_t whole = wf_division_row(t, "v512", "vec.un cvt.f64.u64 %%%u imm 0", below);
        const uint32_t product = wf_division_row(t, "v512", "vec.bin pmullq %%%u, %%%u imm 0", whole, by);
        left = wf_division_row(t, "v512", "vec.bin psubq %%%u, %%%u imm 0", left, product);
        total = round == 0u ? whole : wf_division_row(t, "v512", "vec.bin paddq %%%u, %%%u imm 0", total, whole);
    }
    if (mistake != WF_DIVISION_NO_LAST_STEP)
    {
        const uint32_t more = wf_division_row(t, "k8", "vec.cmp cmp.u64 %%%u, %%%u, %%%u imm 5", left, by, every);
        const uint32_t ones = wf_division_row(t, "v512", "vec.un mask.lanes.q %%%u imm 0", more);
        total = wf_division_row(t, "v512", "vec.bin psubq %%%u, %%%u imm 0", total, ones);
        const uint32_t rest = wf_division_row(t, "v512", "vec.bin psubq %%%u, %%%u imm 0", left, by);
        left = wf_division_row(t, "v512", "vec.ter blend.q %%%u, %%%u, %%%u imm 0", left, rest, more);
    }
    if (with_sign)
    {
        const uint32_t signs = wf_division_row(t, "v512", "vec.bin pxor %%%u, %%%u imm 0", a, b);
        total = wf_division_signed(t, total, signs, zero, every);
        left = wf_division_signed(t, left, a, zero, every);
    }
    *quotient = total;
    *remainder = left;
}

// Lanes of 8, 16 or 32 bits: one division in lanes that are at least twice as large, as float or as double, and truncated.
static void wf_division_narrow(WfDivisionText* t, uint32_t lane, bool with_sign, uint32_t a, uint32_t b, uint32_t* quotient, uint32_t* remainder)
{
    const uint32_t parts = lane == 1u ? 4u : 2u;
    const char* const kind = with_sign ? "i32" : "u32";
    const char* const extend = with_sign ? "sext" : "zext";
    uint32_t whole[4];
    uint32_t rest[4];
    for (uint32_t k = 0u; k < parts; k += 1u)
    {
        uint32_t x[2];
        uint32_t real[2];
        for (uint32_t o = 0u; o < 2u; o += 1u)
        {
            const uint32_t part = wf_division_row(t, lane == 1u ? "v128" : "v256", "vec.un %s %%%u imm %u", lane == 1u ? "quarter" : "half", o == 0u ? a : b, k);
            x[o] = lane == 4u ? part : wf_division_row(t, "v512", "vec.un %s.%s %%%u imm 0", extend, lane == 1u ? "bd" : "wd", part);
            real[o] = lane == 4u ? wf_division_row(t, "v512", "vec.un cvt.%s.f64 %%%u imm 0", kind, x[o]) : wf_division_row(t, "v512", "vec.un cvt.i32.f32 %%%u imm 0", x[o]);
        }
        const uint32_t near = wf_division_row(t, "v512", "vec.bin %s %%%u, %%%u imm 0", lane == 4u ? "divpd" : "divps", real[0], real[1]);
        const uint32_t made = lane == 4u ? wf_division_row(t, "v256", "vec.un cvt.f64.%s %%%u imm 0", kind, near) : wf_division_row(t, "v512", "vec.un cvt.f32.i32 %%%u imm 0", near);
        whole[k] = lane == 4u ? made : wf_division_row(t, lane == 1u ? "v128" : "v256", "vec.un trunc.%s %%%u imm 0", lane == 1u ? "db" : "dw", made);
        if (lane == 1u)
        {
            // There is no product of bytes, so the rest is taken here.
            const uint32_t product = wf_division_row(t, "v512", "vec.bin pmulld %%%u, %%%u imm 0", made, x[1]);
            const uint32_t left = wf_division_row(t, "v512", "vec.bin psubd %%%u, %%%u imm 0", x[0], product);
            rest[k] = wf_division_row(t, "v128", "vec.un trunc.db %%%u imm 0", left);
        }
    }
    for (uint32_t k = 0u; k < 2u && lane == 1u; k += 1u)
    {
        whole[k] = wf_division_row(t, "v256", "vec.bin join %%%u, %%%u imm 0", whole[2u * k], whole[2u * k + 1u]);
        rest[k] = wf_division_row(t, "v256", "vec.bin join %%%u, %%%u imm 0", rest[2u * k], rest[2u * k + 1u]);
    }
    *quotient = wf_division_row(t, "v512", "vec.bin join %%%u, %%%u imm 0", whole[0], whole[1]);
    if (lane == 1u)
    {
        *remainder = wf_division_row(t, "v512", "vec.bin join %%%u, %%%u imm 0", rest[0], rest[1]);
    }
    else
    {
        const char* const letter = lane == 2u ? "w" : "d";
        const uint32_t product = wf_division_row(t, "v512", "vec.bin pmull%s %%%u, %%%u imm 0", letter, *quotient, b);
        *remainder = wf_division_row(t, "v512", "vec.bin psub%s %%%u, %%%u imm 0", letter, a, product);
    }
}

// Appends the rows that divide the lanes of row A, LANE bytes each, by those of row B. *QUOTIENT and *REMAINDER are the rows that C's / and %
// give. MISTAKE is for 64 bits alone.
static void wf_put_division(WfDivisionText* t, uint32_t lane, bool with_sign, enum WfDivisionMistake mistake, uint32_t a, uint32_t b, uint32_t* quotient, uint32_t* remainder)
{
    if (lane == 8u)
    {
        wf_division_64(t, with_sign, mistake, a, b, quotient, remainder);
    }
    else
    {
        wf_division_narrow(t, lane, with_sign, a, b, quotient, remainder);
    }
}
