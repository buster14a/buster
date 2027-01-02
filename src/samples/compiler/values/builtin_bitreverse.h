// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared declarations for builtin_bitreverse.c and builtin_bitreverse_main.c (#6753).
#pragma once

typedef struct BrFields BrFields;
struct BrFields
{
    unsigned u3 : 3;
    int s5 : 5;
    unsigned u11 : 11;
    unsigned u20 : 20;
};

typedef struct BrTyped BrTyped;
struct BrTyped
{
    const char* text;
    int kind;
    unsigned long size;
    unsigned long alignment;
};

extern const BrTyped br_typed[];
extern const unsigned char br_init8;
extern const unsigned short br_init16;
extern const unsigned int br_init32;
extern const unsigned long br_init64;
extern const unsigned char br_init8_conv;
extern const unsigned short br_init16_conv;
extern const unsigned int br_init32_conv;
extern const unsigned long br_init64_conv;
extern const unsigned br_desig[8];
extern int br_arr_len(void);
extern int br_bf_width_sum(unsigned a, unsigned b);
extern int br_enum_check(void);

extern unsigned char br_rev8(unsigned char x);
extern unsigned short br_rev16(unsigned short x);
extern unsigned int br_rev32(unsigned int x);
extern unsigned long br_rev64(unsigned long x);
extern unsigned char br_const8(void);
extern unsigned short br_const16(void);
extern unsigned int br_const32(void);
extern unsigned long br_const64(void);
extern int br_switch(unsigned long x);
extern unsigned long br_conversions(
    signed char sc, short ss, int si, long sl, long long sll, unsigned long long ull, _Bool b, unsigned int seed, const BrFields* f);
extern unsigned long br_once(unsigned long* p, volatile unsigned long* vp, unsigned* calls);
extern unsigned long br_uneval_once(unsigned* counter);
extern unsigned long br_deep(unsigned long a, unsigned long b, unsigned long c, unsigned long d);
extern unsigned long br_inline_mix(unsigned long x, unsigned n);
