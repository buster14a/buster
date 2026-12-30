// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Cross-TU ABI, frame layout and unwind fixture for #6314 (most-used static locals closest to rbp).
// Compile twice, with and without -DBUSTER_FRAME_BODY, and cross-link across compilers.
// Optional -DBUSTER_TEST_VEC32 (with -march=x86-64-v3) also tests 32-byte vector spills.
#include <setjmp.h>
#include <stdalign.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned __int128 Pair;
typedef long Vec16 __attribute__((vector_size(16)));
#ifdef BUSTER_TEST_VEC32
typedef long Vec32 __attribute__((vector_size(32)));
#endif

typedef struct Packet Packet;
struct Packet
{
    uint64_t data[5];
};

typedef struct Small Small;
struct Small
{
    uint64_t value;
    double factor;
};

extern void* escaped_ptrs[4];

uint64_t touch_hot(unsigned char* cold, uint64_t* h0, uint64_t* h1, uint64_t* h2,
                   uint64_t* h3, uint64_t* h4, uint64_t* h5);
uint64_t touch_aligned(unsigned char* a64, unsigned char* b32, unsigned char* c128, Small* s16,
                       unsigned char* e, uint64_t* u0, uint64_t* u1, uint64_t* u2, uint64_t* u3, uint64_t* u4);
uint64_t touch_eight(unsigned char* a, unsigned char* a_end, uint64_t* b, Small* c, uint64_t* d,
                     unsigned char* e, unsigned char* e_end, unsigned char* f, uint64_t* g, uint64_t* h,
                     uint64_t x, uint64_t y, uint64_t z);
uint64_t touch_large(unsigned char* big, uint64_t* h0, uint64_t* h1, uint64_t* h2, uint64_t* h3,
                     uint64_t* h4, uint64_t* h5, uint64_t* h6, uint64_t* h7, unsigned char* tail);
uint64_t touch_batch(uint64_t** ptrs, unsigned count, unsigned char* big);
uint64_t sum_stack_args(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                        uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11,
                        double d0, double d1, double d2, double d3, double d4, double d5,
                        double d6, double d7, double d8, double d9, Packet pkt);
uint64_t check_unwind(uint64_t tag);
void do_longjmp(jmp_buf env);

uint64_t fn_hot_ranked(uint64_t seed);
uint64_t fn_overaligned(uint64_t seed);
uint64_t fn_vla(uint64_t seed, unsigned n);
uint64_t fn_alloca(uint64_t seed, unsigned n);
uint64_t fn_large_frame(uint64_t seed);
uint64_t fn_many_locals(uint64_t seed);
uint64_t fn_stack_args(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                       uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9,
                       double d0, double d1, double d2, double d3, double d4, double d5,
                       double d6, double d7, double d8, double d9, Packet pkt);
uint64_t fn_callee_saved(const volatile uint64_t* in, Pair wide);
Packet fn_varargs(Packet input, Small mixed, Pair wide, uint64_t seed, ...);
uint64_t fn_setjmp(uint64_t seed);
uint64_t fn_vec16_spills(const volatile uint64_t* in, uint64_t seed);
#ifdef BUSTER_TEST_VEC32
uint64_t fn_vec32_spills(const volatile uint64_t* in, uint64_t seed);
uint64_t fn_vec32_vla_spills(const volatile uint64_t* in, uint64_t seed, unsigned n);
#endif

#ifdef BUSTER_FRAME_BODY

uint64_t fn_hot_ranked(uint64_t seed)
{
    unsigned char cold[256];
    uint64_t h0 = seed + 1u;
    uint64_t h1 = seed + 2u;
    uint64_t h2 = seed + 3u;
    uint64_t h3 = seed + 4u;
    uint64_t h4 = seed + 5u;
    uint64_t h5 = seed + 6u;
    cold[0] = (unsigned char)seed;
    cold[255] = (unsigned char)(seed >> 8);
    uint64_t acc = touch_hot(cold, &h0, &h1, &h2, &h3, &h4, &h5);
    for (unsigned i = 0u; i < 4u; i += 1u)
    {
        h0 += h1 ^ acc;
        h1 += h2 ^ h0;
        h2 += h3 ^ h1;
        h3 += h4 ^ h2;
        h4 += h5 ^ h3;
        h5 += h0 ^ h4;
        acc ^= touch_hot(cold, &h0, &h1, &h2, &h3, &h4, &h5);
    }
    return acc + h0 + h1 + h2 + h3 + h4 + h5 + (uint64_t)cold[0] + (uint64_t)cold[255];
}

uint64_t fn_overaligned(uint64_t seed)
{
    alignas(64) unsigned char a64[193];
    alignas(32) unsigned char b32[97];
    alignas(128) unsigned char c128[140];
    alignas(16) Small s16 = {
        .value = seed + 11u,
        .factor = 3.5,
    };
    unsigned char e[17];
    uint64_t u0 = seed + 1u;
    uint64_t u1 = seed + 2u;
    uint64_t u2 = seed + 3u;
    uint64_t u3 = seed + 4u;
    uint64_t u4 = seed + 5u;
    memset(a64, (int)(seed & 255u), sizeof(a64));
    memset(b32, (int)((seed + 1u) & 255u), sizeof(b32));
    memset(c128, (int)((seed + 2u) & 255u), sizeof(c128));
    memset(e, (int)((seed + 3u) & 255u), sizeof(e));
    uint64_t acc = touch_aligned(a64, b32, c128, &s16, e, &u0, &u1, &u2, &u3, &u4);
    u0 += u1;
    u1 += u2;
    u2 += u3;
    u3 += u4;
    u4 += u0;
    acc += touch_aligned(a64, b32, c128, &s16, e, &u0, &u1, &u2, &u3, &u4);
    return acc + s16.value + (uint64_t)s16.factor + u0 + u1 + u2 + u3 + u4 + a64[192] + b32[96] + c128[139] + e[16];
}

uint64_t fn_vla(uint64_t seed, unsigned n)
{
    unsigned char v[n];
    unsigned char a[193];
    uint64_t b = seed + 1u;
    alignas(16) Small c = {
        .value = 3u,
        .factor = 4.0,
    };
    uint64_t d = seed + 2u;
    unsigned char e[17];
    alignas(16) unsigned char f[24];
    uint64_t g = seed + 3u;
    uint64_t h = seed + 4u;
    memset(v, (int)(seed & 255u), n);
    memset(a, 13, sizeof(a));
    memset(e, 19, sizeof(e));
    memcpy(f, a + 40, sizeof(f));
    const uint64_t k = touch_eight(a, a + sizeof(a), &b, &c, &d, e, e + sizeof(e), f, &g, &h, n, seed, n + 4u);
    const uint64_t uw = check_unwind(1u);
    return k + uw + c.value + b + d + v[0] + v[n - 1u] + a[192] + e[16] + f[23] + g + h;
}

uint64_t fn_alloca(uint64_t seed, unsigned n)
{
    unsigned char* const dyn = (unsigned char*)__builtin_alloca(n);
    unsigned char a[193];
    uint64_t b = seed + 5u;
    alignas(16) Small c = {
        .value = 9u,
        .factor = 2.0,
    };
    uint64_t d = seed + 6u;
    unsigned char e[17];
    alignas(16) unsigned char f[24];
    uint64_t g = seed + 7u;
    uint64_t h = seed + 8u;
    memset(dyn, (int)((seed + 7u) & 255u), n);
    memset(a, 29, sizeof(a));
    memset(e, 37, sizeof(e));
    memcpy(f, a + 17, sizeof(f));
    const uint64_t k = touch_eight(a, a + sizeof(a), &b, &c, &d, e, e + sizeof(e), f, &g, &h, seed, n, seed ^ n);
    return k + c.value + b + d + dyn[0] + dyn[n - 1u] + a[192] + e[16] + f[23] + g + h;
}

uint64_t fn_large_frame(uint64_t seed)
{
    unsigned char big[65536];
    uint64_t h0 = seed + 1u;
    uint64_t h1 = seed + 2u;
    uint64_t h2 = seed + 3u;
    uint64_t h3 = seed + 4u;
    uint64_t h4 = seed + 5u;
    uint64_t h5 = seed + 6u;
    uint64_t h6 = seed + 7u;
    uint64_t h7 = seed + 8u;
    alignas(16) unsigned char tail[24];
    big[0] = (unsigned char)seed;
    big[32768] = (unsigned char)(seed >> 8);
    big[65535] = (unsigned char)(seed >> 16);
    memset(tail, (int)(seed & 255u), sizeof(tail));
    uint64_t acc = touch_large(big, &h0, &h1, &h2, &h3, &h4, &h5, &h6, &h7, tail);
    for (unsigned i = 0u; i < 3u; i += 1u)
    {
        h0 ^= h1 + acc;
        h1 ^= h2 + h0;
        h2 ^= h3 + h1;
        h3 ^= h4 + h2;
        h4 ^= h5 + h3;
        h5 ^= h6 + h4;
        h6 ^= h7 + h5;
        h7 ^= h0 + h6;
        acc += touch_large(big, &h0, &h1, &h2, &h3, &h4, &h5, &h6, &h7, tail);
    }
    const uint64_t uw = check_unwind(2u);
    return acc + uw + h0 + h1 + h2 + h3 + h4 + h5 + h6 + h7 + big[0] + big[32768] + big[65535] + tail[23];
}

#define BUSTER_DECL10(P)                                                                                 \
    uint64_t P##0 = seed + 1u; uint64_t P##1 = seed + 2u; uint64_t P##2 = seed + 3u;                     \
    uint64_t P##3 = seed + 4u; uint64_t P##4 = seed + 5u; uint64_t P##5 = seed + 6u;                     \
    uint64_t P##6 = seed + 7u; uint64_t P##7 = seed + 8u; uint64_t P##8 = seed + 9u;                     \
    uint64_t P##9 = seed + 10u
#define BUSTER_ADDR10(P)                                                                                 \
    &P##0, &P##1, &P##2, &P##3, &P##4, &P##5, &P##6, &P##7, &P##8, &P##9
#define BUSTER_SUM10(P)                                                                                  \
    (P##0 + P##1 + P##2 + P##3 + P##4 + P##5 + P##6 + P##7 + P##8 + P##9)

uint64_t fn_many_locals(uint64_t seed)
{
    unsigned char big[160];
    BUSTER_DECL10(a0_); BUSTER_DECL10(a1_); BUSTER_DECL10(a2_); BUSTER_DECL10(a3_); BUSTER_DECL10(a4_);
    BUSTER_DECL10(a5_); BUSTER_DECL10(a6_); BUSTER_DECL10(a7_); BUSTER_DECL10(a8_); BUSTER_DECL10(a9_);
    BUSTER_DECL10(b0_); BUSTER_DECL10(b1_); BUSTER_DECL10(b2_); BUSTER_DECL10(b3_); BUSTER_DECL10(b4_);
    BUSTER_DECL10(b5_); BUSTER_DECL10(b6_); BUSTER_DECL10(b7_); BUSTER_DECL10(b8_); BUSTER_DECL10(b9_);
    BUSTER_DECL10(c0_); BUSTER_DECL10(c1_); BUSTER_DECL10(c2_); BUSTER_DECL10(c3_); BUSTER_DECL10(c4_);
    BUSTER_DECL10(c5_); BUSTER_DECL10(c6_);
    big[0] = (unsigned char)seed;
    big[159] = (unsigned char)(seed >> 8);
    uint64_t* ptrs[270] = {
        BUSTER_ADDR10(a0_), BUSTER_ADDR10(a1_), BUSTER_ADDR10(a2_), BUSTER_ADDR10(a3_), BUSTER_ADDR10(a4_),
        BUSTER_ADDR10(a5_), BUSTER_ADDR10(a6_), BUSTER_ADDR10(a7_), BUSTER_ADDR10(a8_), BUSTER_ADDR10(a9_),
        BUSTER_ADDR10(b0_), BUSTER_ADDR10(b1_), BUSTER_ADDR10(b2_), BUSTER_ADDR10(b3_), BUSTER_ADDR10(b4_),
        BUSTER_ADDR10(b5_), BUSTER_ADDR10(b6_), BUSTER_ADDR10(b7_), BUSTER_ADDR10(b8_), BUSTER_ADDR10(b9_),
        BUSTER_ADDR10(c0_), BUSTER_ADDR10(c1_), BUSTER_ADDR10(c2_), BUSTER_ADDR10(c3_), BUSTER_ADDR10(c4_),
        BUSTER_ADDR10(c5_), BUSTER_ADDR10(c6_),
    };
    uint64_t acc = touch_batch(ptrs, 270u, big);
    // Make rows near 255 (inside window) and past 256 (outside window) hot.
    for (unsigned i = 0u; i < 4u; i += 1u)
    {
        c5_0 += c5_1 ^ acc;
        c5_1 += c5_2 ^ c5_0;
        c5_2 += c5_3 ^ c5_1;
        c6_0 += c6_1 ^ acc;
        c6_1 += c6_2 ^ c6_0;
        c6_2 += c6_3 ^ c6_1;
    }
    acc += BUSTER_SUM10(a0_) + BUSTER_SUM10(a1_) + BUSTER_SUM10(a2_) + BUSTER_SUM10(a3_) + BUSTER_SUM10(a4_);
    acc += BUSTER_SUM10(a5_) + BUSTER_SUM10(a6_) + BUSTER_SUM10(a7_) + BUSTER_SUM10(a8_) + BUSTER_SUM10(a9_);
    acc += BUSTER_SUM10(b0_) + BUSTER_SUM10(b1_) + BUSTER_SUM10(b2_) + BUSTER_SUM10(b3_) + BUSTER_SUM10(b4_);
    acc += BUSTER_SUM10(b5_) + BUSTER_SUM10(b6_) + BUSTER_SUM10(b7_) + BUSTER_SUM10(b8_) + BUSTER_SUM10(b9_);
    acc += BUSTER_SUM10(c0_) + BUSTER_SUM10(c1_) + BUSTER_SUM10(c2_) + BUSTER_SUM10(c3_) + BUSTER_SUM10(c4_);
    acc += BUSTER_SUM10(c5_) + BUSTER_SUM10(c6_) + big[0] + big[159];
    return acc;
}

uint64_t fn_stack_args(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                       uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9,
                       double d0, double d1, double d2, double d3, double d4, double d5,
                       double d6, double d7, double d8, double d9, Packet pkt)
{
    unsigned char a[193];
    uint64_t b = a6 + a7;
    alignas(16) Small c = {
        .value = a8 + pkt.data[0],
        .factor = d8 + d9,
    };
    uint64_t d = a9 ^ pkt.data[1];
    unsigned char e[17];
    alignas(16) unsigned char f[24];
    uint64_t g = a0 + a5 + pkt.data[2];
    uint64_t h = a1 + a4 + pkt.data[3];
    memset(a, (int)(a0 & 255u), sizeof(a));
    memset(e, (int)(a9 & 255u), sizeof(e));
    memcpy(f, a + 31, sizeof(f));
    const uint64_t k = touch_eight(a, a + sizeof(a), &b, &c, &d, e, e + sizeof(e), f, &g, &h, a6, a7, a8);
    Packet out = pkt;
    out.data[0] += b;
    out.data[4] ^= d + k;
    const uint64_t s = sum_stack_args(a0 + k, a1 + b, a2 + d, a3 + g, a4 + h, a5, a6, a7, a8, a9,
                                      c.value, (uint64_t)a[192],
                                      d0, d1, d2, d3, d4, d5, d6, d7, d8 + c.factor, d9, out);
    return s + k + b + d + g + h + e[16] + f[23];
}

uint64_t fn_callee_saved(const volatile uint64_t* in, Pair wide)
{
    unsigned char a[193];
    uint64_t b = in[3];
    alignas(16) Small c = {
        .value = in[7],
        .factor = 31.0,
    };
    uint64_t d = in[6];
    unsigned char e[17];
    alignas(16) unsigned char f[24];
    uint64_t g = in[2];
    uint64_t h = in[0];
    memset(a, 47, sizeof(a));
    memset(e, 89, sizeof(e));
    memcpy(f, a + 99, sizeof(f));
    const uint64_t r0 = in[0];
    const uint64_t r1 = in[1];
    const uint64_t r2 = in[2];
    const uint64_t r3 = in[3];
    const uint64_t r4 = in[4];
    const uint64_t r5 = in[5];
    const uint64_t r6 = in[6];
    const uint64_t r7 = in[7];
    const uint64_t r8 = in[8];
    const uint64_t r9 = in[9];
    const uint64_t r10 = in[10];
    const uint64_t r11 = in[11];
    const uint64_t r12 = in[12];
    const uint64_t r13 = in[13];
    const uint64_t r14 = in[14];
    const uint64_t r15 = in[15];
    const uint64_t k = touch_eight(a, a + sizeof(a), &b, &c, &d, e, e + sizeof(e), f, &g, &h, r4, r5, r6);
    const uint64_t uw = check_unwind(3u);
    uint64_t sum = ((r0 + k) ^ (r1 + b)) * ((r2 + d) ^ (r3 + h));
    sum += ((r4 + g) ^ (r5 + c.value)) * ((r6 + a[192]) ^ (r7 + e[16]));
    sum += ((r8 + f[23]) ^ (r9 + sum)) * ((r10 + d) ^ (r11 + k));
    sum += ((r12 + g) ^ (r13 + b)) * ((r14 + h) ^ (r15 + c.value));
    sum += uw + ((uint64_t)wide ^ (uint64_t)(wide >> 64));
    return sum;
}

Packet fn_varargs(Packet input, Small mixed, Pair wide, uint64_t seed, ...)
{
    unsigned char a[193];
    uint64_t b = input.data[0] + seed;
    alignas(16) Small c = mixed;
    uint64_t d = input.data[1] ^ (uint64_t)(wide >> 64);
    unsigned char e[17];
    alignas(16) unsigned char f[24];
    uint64_t g = input.data[2];
    uint64_t h = (uint64_t)wide;
    va_list ap;
    va_list saved;
    va_start(ap, seed);
    const uint64_t word = va_arg(ap, uint64_t);
    const double value = va_arg(ap, double);
    va_copy(saved, ap);
    const uint64_t next = va_arg(ap, uint64_t);
    va_end(ap);
    memset(a, (int)(seed & 255u), sizeof(a));
    memset(e, (int)(next & 255u), sizeof(e));
    memcpy(f, a + 63, sizeof(f));
    const uint64_t k = touch_eight(a, a + sizeof(a), &b, &c, &d, e, e + sizeof(e), f, &g, &h, seed, word, next);
    const uint64_t uw = check_unwind(4u);
    const uint64_t copy = va_arg(saved, uint64_t);
    const double rest = va_arg(saved, double);
    va_end(saved);
    Packet out;
    out.data[0] = b + d + input.data[3];
    out.data[1] = g ^ (h + input.data[4]);
    out.data[2] = c.value + (uint64_t)(c.factor + value + rest);
    out.data[3] = k + uw + next - copy + a[192];
    out.data[4] = k ^ (((uint64_t)e[16] << 16) | f[23]);
    return out;
}

uint64_t fn_setjmp(uint64_t seed)
{
    jmp_buf env;
    unsigned char a[193];
    uint64_t b = seed + 1u;
    alignas(16) Small c = {
        .value = 7u,
        .factor = 6.0,
    };
    uint64_t d = seed + 2u;
    unsigned char e[17];
    alignas(16) unsigned char f[24];
    uint64_t g = seed + 3u;
    uint64_t h = seed + 4u;
    memset(a, 31, sizeof(a));
    memset(e, 47, sizeof(e));
    memcpy(f, a + 9, sizeof(f));
    const uint64_t k = touch_eight(a, a + sizeof(a), &b, &c, &d, e, e + sizeof(e), f, &g, &h, 11u, 12u, 13u);
    if (setjmp(env) == 0)
    {
        do_longjmp(env);
    }
    return k + c.value + b + d + a[192] + e[16] + f[23] + g + h;
}

uint64_t fn_vec16_spills(const volatile uint64_t* in, uint64_t seed)
{
    unsigned char a[193];
    uint64_t b = seed + 1u;
    alignas(16) Small c = {
        .value = in[0],
        .factor = 5.0,
    };
    uint64_t d = seed + 2u;
    unsigned char e[17];
    alignas(16) unsigned char f[24];
    uint64_t g = seed + 3u;
    uint64_t h = seed + 4u;
    memset(a, 53, sizeof(a));
    memset(e, 61, sizeof(e));
    memcpy(f, a + 11, sizeof(f));
    Vec16 v[18];
    for (unsigned i = 0u; i < 18u; i += 1u)
    {
        v[i] = (Vec16){
            (long)(in[i & 15u] + i),
            (long)(in[(i + 5u) & 15u] ^ seed),
        };
    }
    const Vec16 s0 = v[0] + v[1];
    const Vec16 s1 = v[2] ^ v[3];
    const Vec16 s2 = v[4] + v[5];
    const Vec16 s3 = v[6] ^ v[7];
    const Vec16 s4 = v[8] + v[9];
    const Vec16 s5 = v[10] ^ v[11];
    const Vec16 s6 = v[12] + v[13];
    const Vec16 s7 = v[14] ^ v[15];
    const Vec16 s8 = v[16] + v[17];
    const uint64_t k = touch_eight(a, a + sizeof(a), &b, &c, &d, e, e + sizeof(e), f, &g, &h, seed, b, d);
    const Vec16 total = (s0 ^ s1) + (s2 ^ s3) + (s4 ^ s5) + (s6 ^ s7) + s8;
    return k + b + d + g + h + c.value + a[192] + e[16] + f[23] + (uint64_t)total[0] + (uint64_t)total[1];
}

#ifdef BUSTER_TEST_VEC32
uint64_t fn_vec32_spills(const volatile uint64_t* in, uint64_t seed)
{
    unsigned char a[193];
    uint64_t b = seed + 1u;
    alignas(16) Small c = {
        .value = in[1],
        .factor = 9.0,
    };
    uint64_t d = seed + 2u;
    unsigned char e[17];
    alignas(16) unsigned char f[24];
    uint64_t g = seed + 3u;
    uint64_t h = seed + 4u;
    memset(a, 71, sizeof(a));
    memset(e, 73, sizeof(e));
    memcpy(f, a + 13, sizeof(f));
    const Vec32 w0 = { (long)in[0], (long)in[1], (long)in[2], (long)in[3] };
    const Vec32 w1 = { (long)in[4], (long)in[5], (long)in[6], (long)in[7] };
    const Vec32 w2 = { (long)in[8], (long)in[9], (long)in[10], (long)in[11] };
    const Vec32 w3 = { (long)in[12], (long)in[13], (long)in[14], (long)in[15] };
    const Vec32 w4 = w0 + w1;
    const Vec32 w5 = w2 ^ w3;
    const Vec32 w6 = w0 ^ w2;
    const Vec32 w7 = w1 + w3;
    const Vec32 w8 = w4 ^ w5;
    const Vec32 w9 = w6 + w7;
    const uint64_t k = touch_eight(a, a + sizeof(a), &b, &c, &d, e, e + sizeof(e), f, &g, &h, seed, g, h);
    const Vec32 total = (w0 ^ w1) + (w2 ^ w3) + (w4 ^ w5) + (w6 ^ w7) + (w8 ^ w9);
    return k + b + d + g + h + c.value + a[192] + e[16] + f[23] +
           (uint64_t)total[0] + (uint64_t)total[1] + (uint64_t)total[2] + (uint64_t)total[3];
}

uint64_t fn_vec32_vla_spills(const volatile uint64_t* in, uint64_t seed, unsigned n)
{
    unsigned char vla[n];
    unsigned char a[193];
    uint64_t b = seed + 1u;
    alignas(16) Small c = {
        .value = in[2],
        .factor = 11.0,
    };
    uint64_t d = seed + 2u;
    unsigned char e[17];
    alignas(16) unsigned char f[24];
    uint64_t g = seed + 3u;
    uint64_t h = seed + 4u;
    memset(vla, (int)(seed & 255u), n);
    memset(a, 79, sizeof(a));
    memset(e, 83, sizeof(e));
    memcpy(f, a + 15, sizeof(f));
    const Vec32 w0 = { (long)in[0], (long)in[1], (long)in[2], (long)in[3] };
    const Vec32 w1 = { (long)in[4], (long)in[5], (long)in[6], (long)in[7] };
    const Vec32 w2 = { (long)in[8], (long)in[9], (long)in[10], (long)in[11] };
    const Vec32 w3 = { (long)in[12], (long)in[13], (long)in[14], (long)in[15] };
    const Vec32 w4 = w0 + w2;
    const Vec32 w5 = w1 ^ w3;
    const uint64_t k = touch_eight(a, a + sizeof(a), &b, &c, &d, e, e + sizeof(e), f, &g, &h, n, seed, b);
    const Vec32 total = (w0 ^ w1) + (w2 ^ w3) + (w4 ^ w5);
    return k + b + d + g + h + c.value + vla[0] + vla[n - 1u] + a[192] + e[16] + f[23] +
           (uint64_t)total[0] + (uint64_t)total[1] + (uint64_t)total[2] + (uint64_t)total[3];
}
#endif

#else

void* escaped_ptrs[4];

typedef int (*UnwindCallback)(void*, void*);
extern int _Unwind_Backtrace(UnwindCallback callback, void* arg);

static int unwind_count_cb(void* ctx, void* arg)
{
    (void)ctx;
    unsigned* const count = (unsigned*)arg;
    *count += 1u;
    return 0;
}

static void verify_disjoint(const uintptr_t* ptrs, const size_t* bytes, unsigned count)
{
    for (unsigned i = 0u; i < count; i += 1u)
    {
        for (unsigned j = 0u; j < i; j += 1u)
        {
            if (ptrs[i] + bytes[i] > ptrs[j] && ptrs[j] + bytes[j] > ptrs[i])
            {
                abort();
            }
        }
    }
}

uint64_t check_unwind(uint64_t tag)
{
    unsigned frames = 0u;
    (void)_Unwind_Backtrace(unwind_count_cb, &frames);
    if (frames < 3u)
    {
        abort();
    }
    return tag * 17u + 3u;
}

void do_longjmp(jmp_buf env)
{
    longjmp(env, 1);
}

uint64_t touch_hot(unsigned char* cold, uint64_t* h0, uint64_t* h1, uint64_t* h2,
                   uint64_t* h3, uint64_t* h4, uint64_t* h5)
{
    const uintptr_t p[7] = {
        (uintptr_t)cold,
        (uintptr_t)h0,
        (uintptr_t)h1,
        (uintptr_t)h2,
        (uintptr_t)h3,
        (uintptr_t)h4,
        (uintptr_t)h5,
    };
    const size_t b[7] = {
        256u,
        8u,
        8u,
        8u,
        8u,
        8u,
        8u,
    };
    for (unsigned i = 1u; i < 7u; i += 1u)
    {
        if ((p[i] & 7u) != 0u)
        {
            abort();
        }
    }
    verify_disjoint(p, b, 7u);
    escaped_ptrs[0] = h0;
    escaped_ptrs[1] = cold;
    const uint64_t k = *h0 ^ *h1 ^ *h2 ^ *h3 ^ *h4 ^ *h5 ^ cold[0] ^ cold[255];
    *h0 += 3u;
    *h5 ^= k;
    return k;
}

uint64_t touch_aligned(unsigned char* a64, unsigned char* b32, unsigned char* c128, Small* s16,
                       unsigned char* e, uint64_t* u0, uint64_t* u1, uint64_t* u2, uint64_t* u3, uint64_t* u4)
{
    const uintptr_t p[10] = {
        (uintptr_t)a64,
        (uintptr_t)b32,
        (uintptr_t)c128,
        (uintptr_t)s16,
        (uintptr_t)e,
        (uintptr_t)u0,
        (uintptr_t)u1,
        (uintptr_t)u2,
        (uintptr_t)u3,
        (uintptr_t)u4,
    };
    const size_t b[10] = {
        193u,
        97u,
        140u,
        16u,
        17u,
        8u,
        8u,
        8u,
        8u,
        8u,
    };
    if ((p[0] & 63u) != 0u || (p[1] & 31u) != 0u || (p[2] & 127u) != 0u || (p[3] & 15u) != 0u ||
        ((p[5] | p[6] | p[7] | p[8] | p[9]) & 7u) != 0u)
    {
        abort();
    }
    verify_disjoint(p, b, 10u);
    const uint64_t k = a64[0] + a64[192] + b32[0] + b32[96] + c128[0] + c128[139] + s16->value + *u0 + *u4;
    a64[192] ^= (unsigned char)k;
    b32[96] += (unsigned char)(k >> 8);
    c128[139] ^= (unsigned char)(k >> 16);
    e[16] += 5u;
    s16->value += 7u;
    *u2 ^= k;
    return k;
}

uint64_t touch_eight(unsigned char* a, unsigned char* a_end, uint64_t* b, Small* c, uint64_t* d,
                     unsigned char* e, unsigned char* e_end, unsigned char* f, uint64_t* g, uint64_t* h,
                     uint64_t x, uint64_t y, uint64_t z)
{
    if (a_end != a + 193 || e_end != e + 17)
    {
        abort();
    }
    const uintptr_t p[8] = {
        (uintptr_t)a,
        (uintptr_t)b,
        (uintptr_t)c,
        (uintptr_t)d,
        (uintptr_t)e,
        (uintptr_t)f,
        (uintptr_t)g,
        (uintptr_t)h,
    };
    const size_t bytes[8] = {
        193u,
        8u,
        16u,
        8u,
        17u,
        24u,
        8u,
        8u,
    };
    if (((p[2] | p[5]) & 15u) != 0u || ((p[1] | p[3] | p[6] | p[7]) & 7u) != 0u)
    {
        abort();
    }
    verify_disjoint(p, bytes, 8u);
    escaped_ptrs[2] = a;
    escaped_ptrs[3] = c;
    const uint64_t k = (a[0] + a[192] + *b + *d + e[0] + e[16] + *g + *h) ^ x ^ y ^ z;
    *b += k;
    *d ^= k;
    c->value += x;
    c->factor += 2.0;
    *g *= k | 1u;
    *h += k + z;
    memcpy(a + 159, e, 17u);
    memmove(f + 1, f, 23u);
    a[192] ^= (unsigned char)k;
    e[16] += (unsigned char)y;
    f[23] += (unsigned char)x;
    return k;
}

uint64_t touch_large(unsigned char* big, uint64_t* h0, uint64_t* h1, uint64_t* h2, uint64_t* h3,
                     uint64_t* h4, uint64_t* h5, uint64_t* h6, uint64_t* h7, unsigned char* tail)
{
    const uintptr_t p[10] = {
        (uintptr_t)big,
        (uintptr_t)h0,
        (uintptr_t)h1,
        (uintptr_t)h2,
        (uintptr_t)h3,
        (uintptr_t)h4,
        (uintptr_t)h5,
        (uintptr_t)h6,
        (uintptr_t)h7,
        (uintptr_t)tail,
    };
    const size_t b[10] = {
        65536u,
        8u,
        8u,
        8u,
        8u,
        8u,
        8u,
        8u,
        8u,
        24u,
    };
    if ((p[9] & 15u) != 0u || ((p[1] | p[2] | p[3] | p[4] | p[5] | p[6] | p[7] | p[8]) & 7u) != 0u)
    {
        abort();
    }
    verify_disjoint(p, b, 10u);
    const uint64_t k = big[0] + big[32768] + big[65535] + *h0 + *h3 + *h7 + tail[23];
    big[32768] ^= (unsigned char)k;
    tail[23] += 3u;
    *h4 += k;
    return k;
}

uint64_t touch_batch(uint64_t** ptrs, unsigned count, unsigned char* big)
{
    const uintptr_t big_lo = (uintptr_t)big;
    const uintptr_t big_hi = big_lo + 160u;
    uint64_t sum = 0u;
    for (unsigned i = 0u; i < count; i += 1u)
    {
        const uintptr_t pi = (uintptr_t)ptrs[i];
        if ((pi & 7u) != 0u || (pi + 8u > big_lo && big_hi > pi))
        {
            abort();
        }
        for (unsigned j = 0u; j < i; j += 1u)
        {
            const uintptr_t pj = (uintptr_t)ptrs[j];
            if (pi + 8u > pj && pj + 8u > pi)
            {
                abort();
            }
        }
        *ptrs[i] ^= (uint64_t)(i + 1u) * UINT64_C(0x9E3779B97F4A7C15);
        sum += *ptrs[i];
    }
    return sum + big[0] + big[159];
}

uint64_t sum_stack_args(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                        uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11,
                        double d0, double d1, double d2, double d3, double d4, double d5,
                        double d6, double d7, double d8, double d9, Packet pkt)
{
    const double ds = d0 + d1 + d2 + d3 + d4 + d5 + d6 + d7 + d8 + d9;
    return (a0 + a1 * 3u + a2 * 5u + a3 * 7u + a4 * 11u + a5 * 13u +
            a6 * 17u + a7 * 19u + a8 * 23u + a9 * 29u + a10 * 31u + a11 * 37u) ^
           (pkt.data[0] + pkt.data[1] + pkt.data[2] + pkt.data[3] + pkt.data[4]) ^ (uint64_t)(int64_t)ds;
}

int main(void)
{
    uint64_t seed = 15571u;
    for (unsigned j = 0u; j < 64u; j += 1u)
    {
        uint64_t input[16];
        for (unsigned k = 0u; k < 16u; k += 1u)
        {
            seed = seed * UINT64_C(6364136223846793005) + 1u;
            input[k] = seed;
        }
        const Pair w = ((Pair)input[0] << 64) | input[1];
        const Small c = {
            .value = input[2],
            .factor = (double)j + 0.25,
        };
        Packet p;
        memcpy(&p, input + 3, sizeof(p));
        const uint64_t r0 = fn_hot_ranked(seed);
        const uint64_t r1 = fn_overaligned(seed);
        const uint64_t r2 = fn_vla(seed, 193u + j);
        const uint64_t r3 = fn_alloca(seed, 193u + j);
        const uint64_t r4 = fn_large_frame(seed);
        const uint64_t r5 = fn_many_locals(seed);
        const uint64_t r6 = fn_stack_args(input[0], input[1], input[2], input[3], input[4], input[5],
                                          input[6], input[7], input[8], input[9],
                                          1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0 + (double)j, 10.5, p);
        const uint64_t r7 = fn_callee_saved(input, w);
        const Packet r8 = fn_varargs(p, c, w, seed, input[11], (double)j + 0.25, input[13], 7.25);
        const uint64_t r9 = fn_setjmp(seed);
        const uint64_t r10 = fn_vec16_spills(input, seed);
#ifdef BUSTER_TEST_VEC32
        const uint64_t r11 = fn_vec32_spills(input, seed);
        const uint64_t r12 = fn_vec32_vla_spills(input, seed, 193u + j);
#else
        const uint64_t r11 = 0u;
        const uint64_t r12 = 0u;
#endif
        printf("%u %016lx %016lx %016lx %016lx %016lx %016lx %016lx %016lx %016lx %016lx %016lx %016lx %016lx\n",
               j, r0, r1, r2, r3, r4, r5, r6, r7,
               r8.data[0] ^ r8.data[1] ^ r8.data[2] ^ r8.data[3] ^ r8.data[4],
               r9, r10, r11, r12);
    }
    return 0;
}
#endif
