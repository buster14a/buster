// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Same-width and cross-width operand conversions (#6676) and exact-once evaluation of memory-order and weak arguments
// (#6675) for GNU __atomic_* value builtins across widths 1 to 16 bytes, signed and unsigned, results used and unused.
#include <stdint.h>

void aba_report(const char* name, uint64_t a, uint64_t b);

#define FN __attribute__((noinline))

typedef __int128 I128;
typedef unsigned __int128 U128;
#define MK128(hi, lo) (((U128)(uint64_t)(hi) << 64) | (U128)(uint64_t)(lo))

static int aba_calls;
static int aba_seen;

volatile int aba_vol_mo = __ATOMIC_RELAXED;
volatile unsigned char aba_vol_weak = 0u;
static _Atomic int aba_atomic_mo = __ATOMIC_ACQUIRE;

FN static int aba_order(int bit, int mo)
{
    aba_calls += 1;
    aba_seen |= bit;
    return mo;
}

FN static int aba_flag(int bit, int val)
{
    aba_calls += 1;
    aba_seen |= bit;
    return val;
}

FN static int* aba_ptr(int* p, int bit)
{
    aba_calls += 1;
    aba_seen |= bit;
    return p;
}

FN static int aba_val(int v, int bit)
{
    aba_calls += 1;
    aba_seen |= bit;
    return v;
}

FN static long aba_live(long x)
{
    return x * 17L + 3L;
}

// #6676: exact issue repro (float -> int and unsigned char -> _Bool) plus all 4-byte RMW ops, signed and unsigned.
FN void aba_conv_i32(void)
{
    volatile float vf = 3.75f;
    volatile float vfn = -3.75f;
    volatile double vd = -42.9;
    volatile long double vld = 17.8L;
    volatile signed char vsc = -5;
    volatile unsigned char vuc = 200u;
    volatile short vsh = -12;
    volatile unsigned short vus = 60000u;
    volatile long vl = 0x100000007L;
    volatile I128 v128 = (I128)MK128(5ULL, 9ULL);

    int i = 1, j = 1, k = 1, expected = 1;
    const int old = __atomic_exchange_n(&i, vf, __ATOMIC_RELAXED);
    const int ok = __atomic_compare_exchange_n(&j, &expected, vf, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    const int fa = __atomic_fetch_add(&k, vf, __ATOMIC_RELAXED);
    aba_report("i32_repro",
               (uint64_t)(uint32_t)old | ((uint64_t)(uint32_t)i << 16) | ((uint64_t)(uint32_t)ok << 32) | ((uint64_t)(uint32_t)j << 40),
               (uint64_t)(uint32_t)fa | ((uint64_t)(uint32_t)k << 32));

    int s = 10;
    __atomic_store_n(&s, vfn, __ATOMIC_RELEASE);
    const int s0 = __atomic_load_n(&s, __ATOMIC_ACQUIRE);
    const int s1 = __atomic_add_fetch(&s, vf, __ATOMIC_SEQ_CST);
    const int s2 = __atomic_sub_fetch(&s, vf, __ATOMIC_SEQ_CST);
    const int s3 = __atomic_fetch_sub(&s, vfn, __ATOMIC_RELAXED);
    const int s4 = __atomic_fetch_or(&s, vf, __ATOMIC_RELAXED);
    const int s5 = __atomic_fetch_and(&s, vf, __ATOMIC_RELAXED);
    const int s6 = __atomic_fetch_xor(&s, vf, __ATOMIC_RELAXED);
    (void)__atomic_exchange_n(&s, vd, __ATOMIC_SEQ_CST);
    const int s7 = __atomic_load_n(&s, __ATOMIC_ACQUIRE);
    (void)__atomic_fetch_add(&s, vld, __ATOMIC_RELAXED);
    const int s8 = __atomic_exchange_n(&s, vsc, __ATOMIC_RELAXED);
    const int s9 = __atomic_fetch_add(&s, vuc, __ATOMIC_RELAXED);
    const int s10 = __atomic_fetch_add(&s, vsh, __ATOMIC_RELAXED);
    const int s11 = __atomic_fetch_add(&s, vus, __ATOMIC_RELAXED);
    const int s12 = __atomic_fetch_add(&s, vl, __ATOMIC_RELAXED);
    const int s13 = __atomic_fetch_add(&s, v128, __ATOMIC_RELAXED);
    struct { int bf : 5; } bf = { -3 };
    __atomic_store_n(&s, bf.bf, __ATOMIC_RELEASE);
    const int s14 = __atomic_exchange_n(&s, bf.bf, __ATOMIC_SEQ_CST);
    aba_report("i32_all",
               (uint64_t)(int64_t)(s0 + s1 * 3 + s2 * 5 + s3 * 7 + s4 * 11 + s5 * 13 + s6 * 17),
               (uint64_t)(int64_t)(s7 + s8 * 3 + s9 * 5 + s10 * 7 + s11 * 11 + s12 * 13 + s13 * 17 + s14 * 19 + s * 23));

    volatile float vfu = 3000000000.0f;
    unsigned int u = 1u, ue = 1u;
    const unsigned int u0 = __atomic_exchange_n(&u, vfu, __ATOMIC_SEQ_CST);
    const _Bool uok = __atomic_compare_exchange_n(&u, &ue, vf, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    const _Bool uok2 = __atomic_compare_exchange_n(&u, &ue, vf, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    const unsigned int u1 = __atomic_fetch_add(&u, vf, __ATOMIC_RELAXED);
    const unsigned int u2 = __atomic_fetch_or(&u, vf, __ATOMIC_RELAXED);
    const unsigned int u3 = __atomic_load_n(&u, __ATOMIC_ACQUIRE);
    aba_report("u32_all", (uint64_t)u0 ^ ((uint64_t)u1 << 32),
               (uint64_t)u2 ^ ((uint64_t)u3 << 32) ^ ((uint64_t)uok << 60) ^ ((uint64_t)uok2 << 61));
}

// #6676: 8-byte long / unsigned long from same-width double plus float, long double, narrow ints and __int128.
FN void aba_conv_i64(void)
{
    volatile double vd = 3.75;
    volatile double vdn = -42.9;
    volatile double vdu = 1000000000000.75;
    volatile float vf = -7.5f;
    volatile long double vld = -999.9L;
    volatile int vi = -5;
    volatile unsigned int vu = 0x80000001u;
    volatile signed char vsc = -1;
    volatile unsigned char vuc = 200u;
    volatile I128 v128 = (I128)MK128(3ULL, 11ULL);

    long s = 10L, se = 10L;
    const long s0 = __atomic_exchange_n(&s, vd, __ATOMIC_SEQ_CST);
    const _Bool ok0 = __atomic_compare_exchange_n(&s, &se, vdn, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    const _Bool ok1 = __atomic_compare_exchange_n(&s, &se, vdn, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    const long s1 = __atomic_fetch_add(&s, vd, __ATOMIC_RELAXED);
    const long s2 = __atomic_add_fetch(&s, vf, __ATOMIC_SEQ_CST);
    const long s3 = __atomic_sub_fetch(&s, vd, __ATOMIC_SEQ_CST);
    const long s4 = __atomic_fetch_sub(&s, vdn, __ATOMIC_RELAXED);
    const long s5 = __atomic_fetch_or(&s, vd, __ATOMIC_RELAXED);
    const long s6 = __atomic_fetch_and(&s, vdn, __ATOMIC_RELAXED);
    const long s7 = __atomic_fetch_xor(&s, vd, __ATOMIC_RELAXED);
    __atomic_store_n(&s, vld, __ATOMIC_RELEASE);
    const long s8 = __atomic_fetch_add(&s, vi, __ATOMIC_RELAXED);
    const long s9 = __atomic_fetch_add(&s, vu, __ATOMIC_RELAXED);
    const long s10 = __atomic_fetch_add(&s, vsc, __ATOMIC_RELAXED);
    const long s11 = __atomic_fetch_add(&s, vuc, __ATOMIC_RELAXED);
    const long s12 = __atomic_fetch_add(&s, v128, __ATOMIC_RELAXED);
    aba_report("i64_all",
               (uint64_t)(s0 + s1 * 3L + s2 * 5L + s3 * 7L + s4 * 11L + s5 * 13L + s6 * 17L + s7 * 19L) ^ ((uint64_t)ok0 << 62) ^ ((uint64_t)ok1 << 63),
               (uint64_t)(s8 + s9 * 3L + s10 * 5L + s11 * 7L + s12 * 11L + s * 13L));

    unsigned long u = 5UL, ue = 5UL;
    const unsigned long u0 = __atomic_exchange_n(&u, vdu, __ATOMIC_SEQ_CST);
    const _Bool uok = __atomic_compare_exchange_n(&u, &ue, vd, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    const unsigned long u1 = __atomic_fetch_add(&u, vdu, __ATOMIC_RELAXED);
    const unsigned long u2 = __atomic_fetch_sub(&u, vd, __ATOMIC_RELAXED);
    __atomic_store_n(&u, vu, __ATOMIC_RELEASE);
    const unsigned long u3 = __atomic_load_n(&u, __ATOMIC_ACQUIRE);
    aba_report("u64_all", u0 ^ u1 ^ (uint64_t)uok, u2 ^ (u3 * 3UL) ^ u);
}

// #6676: 1-byte _Bool, signed char, unsigned char and 2-byte short, unsigned short conversions.
FN void aba_conv_narrow_and_bool(void)
{
    volatile unsigned char vuc2 = 2u;
    volatile unsigned char vuc0 = 0u;
    volatile signed char vscn = -2;
    volatile int vi256 = 256;
    volatile long vlhi = 0x100000000L;
    volatile float vf_half = 0.5f;
    volatile float vf_nzero = -0.0f;
    volatile double vd_q = 0.25;
    volatile double vd_zero = 0.0;
    volatile long double vld_e = 0.125L;
    void* volatile vp_nz = (void*)(uintptr_t)0x100u;
    void* volatile vp_z = (void*)0;

    _Bool b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, b7 = 0, b8 = 0, b9 = 0, b10 = 0, b11 = 0;
    _Bool be = 0;
    __atomic_store_n(&b0, vuc2, __ATOMIC_RELEASE);
    const _Bool ex1 = __atomic_exchange_n(&b1, vuc2, __ATOMIC_SEQ_CST);
    const _Bool cx2 = __atomic_compare_exchange_n(&b2, &be, vuc2, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    const _Bool ex3 = __atomic_exchange_n(&b3, vscn, __ATOMIC_SEQ_CST);
    const _Bool ex4 = __atomic_exchange_n(&b4, vi256, __ATOMIC_SEQ_CST);
    const _Bool ex5 = __atomic_exchange_n(&b5, vlhi, __ATOMIC_SEQ_CST);
    const _Bool ex6 = __atomic_exchange_n(&b6, vf_half, __ATOMIC_SEQ_CST);
    __atomic_store_n(&b7, vf_nzero, __ATOMIC_RELEASE);
    const _Bool ex8 = __atomic_exchange_n(&b8, vd_q, __ATOMIC_SEQ_CST);
    __atomic_store_n(&b9, vd_zero, __ATOMIC_RELEASE);
    const _Bool ex10 = __atomic_exchange_n(&b10, vld_e, __ATOMIC_SEQ_CST);
    const _Bool ex11 = __atomic_exchange_n(&b11, vp_nz, __ATOMIC_SEQ_CST);
    _Bool b12 = 1;
    const _Bool ex12 = __atomic_exchange_n(&b12, vp_z, __ATOMIC_SEQ_CST);
    _Bool b13 = 1;
    __atomic_store_n(&b13, vuc0, __ATOMIC_RELEASE);
    // Inspect the raw stored bytes so a bug storing 2 instead of 1 is caught directly.
    const uint64_t raw_a = (uint64_t)*(unsigned char*)&b0 | ((uint64_t)*(unsigned char*)&b1 << 4) |
                           ((uint64_t)*(unsigned char*)&b2 << 8) | ((uint64_t)*(unsigned char*)&b3 << 12) |
                           ((uint64_t)*(unsigned char*)&b4 << 16) | ((uint64_t)*(unsigned char*)&b5 << 20) |
                           ((uint64_t)*(unsigned char*)&b6 << 24) | ((uint64_t)*(unsigned char*)&b7 << 28);
    const uint64_t raw_b = (uint64_t)*(unsigned char*)&b8 | ((uint64_t)*(unsigned char*)&b9 << 4) |
                           ((uint64_t)*(unsigned char*)&b10 << 8) | ((uint64_t)*(unsigned char*)&b11 << 12) |
                           ((uint64_t)*(unsigned char*)&b12 << 16) | ((uint64_t)*(unsigned char*)&b13 << 20) |
                           ((uint64_t)(ex1 + ex3 * 2 + ex4 * 4 + ex5 * 8 + ex6 * 16 + ex8 * 32 + ex10 * 64 + ex11 * 128 + ex12 * 256 + cx2 * 512) << 24);
    aba_report("bool_raw", raw_a, raw_b);

    volatile float vf = -3.75f;
    volatile double vd = 42.9;
    volatile long double vld = 19.9L;
    volatile I128 v128 = (I128)MK128(1ULL, 7ULL);

    signed char sc = 10, sce = 10;
    const signed char sc0 = __atomic_exchange_n(&sc, vf, __ATOMIC_SEQ_CST);
    const _Bool scok = __atomic_compare_exchange_n(&sc, &sce, vd, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    const signed char sc1 = __atomic_fetch_add(&sc, vd, __ATOMIC_RELAXED);
    const signed char sc2 = __atomic_sub_fetch(&sc, vf, __ATOMIC_SEQ_CST);
    __atomic_store_n(&sc, vld, __ATOMIC_RELEASE);
    const signed char sc3 = __atomic_fetch_xor(&sc, v128, __ATOMIC_RELAXED);

    unsigned char uc = 200u, uce = 200u;
    const unsigned char uc0 = __atomic_exchange_n(&uc, vd, __ATOMIC_SEQ_CST);
    const _Bool ucok = __atomic_compare_exchange_n(&uc, &uce, vld, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    const unsigned char uc1 = __atomic_fetch_add(&uc, vd, __ATOMIC_RELAXED);
    const unsigned char uc2 = __atomic_fetch_and(&uc, v128, __ATOMIC_RELAXED);
    aba_report("i8_u8",
               (uint64_t)(int64_t)(sc0 + sc1 * 3 + sc2 * 5 + sc3 * 7 + sc * 11 + scok * 13),
               (uint64_t)(uc0 + uc1 * 3u + uc2 * 5u + uc * 7u + ucok * 11u));

    short sh = -100, she = -100;
    const short sh0 = __atomic_exchange_n(&sh, vf, __ATOMIC_SEQ_CST);
    const _Bool shok = __atomic_compare_exchange_n(&sh, &she, vd, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    const short sh1 = __atomic_fetch_add(&sh, vd, __ATOMIC_RELAXED);
    const short sh2 = __atomic_add_fetch(&sh, vld, __ATOMIC_SEQ_CST);
    const short sh3 = __atomic_fetch_sub(&sh, v128, __ATOMIC_RELAXED);

    unsigned short us = 50000u, use = 50000u;
    const unsigned short us0 = __atomic_exchange_n(&us, vd, __ATOMIC_SEQ_CST);
    const _Bool usok = __atomic_compare_exchange_n(&us, &use, vld, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    const unsigned short us1 = __atomic_fetch_add(&us, vd, __ATOMIC_RELAXED);
    const unsigned short us2 = __atomic_fetch_or(&us, v128, __ATOMIC_RELAXED);
    aba_report("i16_u16",
               (uint64_t)(int64_t)(sh0 + sh1 * 3 + sh2 * 5 + sh3 * 7 + sh * 11 + shok * 13),
               (uint64_t)(us0 + us1 * 3u + us2 * 5u + us * 7u + usok * 11u));
}

// #6676 + #6675 on volatile-qualified pointees and float/double conversions with non-constant order.
FN void aba_volatile_pointee(void)
{
    volatile int vi = 1;
    volatile _Bool vb = 0;
    volatile float vf = 3.75f;
    volatile unsigned char vuc = 2u;
    aba_calls = 0;
    aba_seen = 0;
    const int old_i = __atomic_exchange_n(&vi, vf, aba_order(1, __ATOMIC_SEQ_CST));
    const _Bool old_b = __atomic_exchange_n(&vb, vuc, aba_order(2, __ATOMIC_SEQ_CST));
    const int cur_i = __atomic_load_n(&vi, aba_order(4, __ATOMIC_ACQUIRE));
    const unsigned char raw_b = *(const volatile unsigned char*)&vb;
    aba_report("vol_ptee",
               (uint64_t)(old_i + cur_i * 10 + old_b * 100 + raw_b * 1000),
               (uint64_t)(aba_calls * 16 + aba_seen));
}

// #6675: side effects in every memory-order and weak argument (calls, fnptr calls, increments, commas, stmt-exprs,
// volatile and _Atomic reads, live caller-saved registers across calls, results used and unused, widths 1..8 bytes).
FN void aba_eval_args_1_to_8(void)
{
    int (*fp)(int, int) = aba_order;
    int x = 1;
    aba_calls = 0;
    aba_seen = 0;
    __atomic_store_n(&x, 7, aba_order(1, __ATOMIC_RELAXED));
    const int y = __atomic_load_n(&x, aba_order(2, __ATOMIC_RELAXED));
    const int old = __atomic_fetch_add(&x, 1, aba_order(4, __ATOMIC_RELAXED));
    const int prev = __atomic_exchange_n(&x, 9, aba_order(8, __ATOMIC_RELAXED));
    aba_report("eval_repro4",
               (uint64_t)(y + old * 16 + prev * 256 + x * 4096),
               (uint64_t)(aba_calls * 256 + aba_seen));

    int z = 1, ze = 1;
    aba_calls = 0;
    aba_seen = 0;
    const int ok = __atomic_compare_exchange_n(&z, &ze, 9, aba_flag(1, 0), aba_order(2, __ATOMIC_RELAXED), aba_order(4, __ATOMIC_RELAXED));
    const int fail_ok = __atomic_compare_exchange_n(&z, &ze, 12, aba_flag(8, 1), aba_order(16, __ATOMIC_ACQ_REL), aba_order(32, __ATOMIC_ACQUIRE));
    // Pointer as weak argument (converts to _Bool).
    void* wp = (void*)0;
    const int ptr_ok = __atomic_compare_exchange_n(&z, &ze, 15, wp, aba_order(64, __ATOMIC_SEQ_CST), aba_order(128, __ATOMIC_RELAXED));
    aba_report("eval_cmpxchg",
               (uint64_t)(ok + fail_ok * 2 + ptr_ok * 4 + z * 16 + ze * 256),
               (uint64_t)(aba_calls * 1024 + aba_seen));

    // All remaining ops (add_fetch, sub_fetch, fetch_sub, fetch_or, fetch_and, fetch_xor), used and unused,
    // plus indirect calls, increments, comma expressions, statement expressions, and _Atomic/volatile order args.
    int a = 10, inc = 0;
    aba_calls = 0;
    aba_seen = 0;
    const int r0 = __atomic_add_fetch(aba_ptr(&a, 1), aba_val(5, 2), fp(4, __ATOMIC_SEQ_CST));
    (void)__atomic_sub_fetch(&a, 2, (inc += 1, __ATOMIC_RELEASE));
    const int r1 = __atomic_fetch_sub(&a, 3, ({ aba_seen |= 8; aba_calls += 1; __ATOMIC_ACQUIRE; }));
    (void)__atomic_fetch_or(&a, 0x20, (++inc, __ATOMIC_RELAXED));
    const int r2 = __atomic_fetch_and(&a, 0x3f, aba_order(16, __ATOMIC_RELAXED));
    (void)__atomic_fetch_xor(&a, 0x05, aba_order(32, __ATOMIC_RELAXED));
    (void)__atomic_load_n(&a, aba_order(64, __ATOMIC_ACQUIRE));
    __atomic_load_n(&a, aba_order(128, __ATOMIC_RELAXED));
    const int r3 = __atomic_load_n(&a, aba_atomic_mo);
    const int r4 = __atomic_load_n(&a, aba_vol_mo);
    __atomic_store_n(&a, r3 + 1, aba_vol_mo);
    const int r5 = __atomic_exchange_n(&a, r4 + 2, aba_vol_mo);
    int ae = r4 + 2;
    const int r6 = __atomic_compare_exchange_n(&a, &ae, r5 + 3, aba_vol_weak, aba_vol_mo, aba_vol_mo);
    aba_report("eval_all_ops",
               (uint64_t)(r0 + r1 * 3 + r2 * 5 + r3 * 7 + r4 * 11 + r5 * 13 + r6 * 17 + a * 19),
               (uint64_t)(aba_calls * 1024 + aba_seen * 4 + inc));

    // Narrow 1, 2, 8 byte side effects in memorder & weak, plus live outer registers across calls.
    volatile float vf1 = 3.75f, vf2 = 12.5f, vf3 = 55.9f;
    volatile double vd1 = 70.2, vd2 = 10.75, vd3 = 500.5;
    signed char c8 = 4, ce8 = 4;
    short c16 = 40, ce16 = 40;
    long c64 = 400L, ce64 = 400L;
    aba_calls = 0;
    aba_seen = 0;
    __atomic_store_n(&c8, 6, aba_order(1, __ATOMIC_RELEASE));
    long live_sum = aba_live(1) + (long)__atomic_load_n(&c8, aba_order(2, __ATOMIC_ACQUIRE));
    live_sum += aba_live(2) + (long)__atomic_fetch_add(&c8, vf1, aba_order(4, __ATOMIC_RELAXED));
    live_sum += aba_live(3) + (long)__atomic_compare_exchange_n(&c8, &ce8, vf2, aba_flag(8, 0), aba_order(16, __ATOMIC_SEQ_CST), aba_order(32, __ATOMIC_RELAXED));
    live_sum += aba_live(4) + (long)__atomic_exchange_n(&c16, vf3, aba_order(64, __ATOMIC_SEQ_CST));
    live_sum += aba_live(5) + (long)__atomic_compare_exchange_n(&c16, &ce16, vd1, aba_flag(128, 0), aba_order(256, __ATOMIC_ACQ_REL), aba_order(512, __ATOMIC_RELAXED));
    live_sum += aba_live(6) + __atomic_fetch_add(&c64, vd2, aba_order(1024, __ATOMIC_RELAXED));
    live_sum += aba_live(7) + (long)__atomic_compare_exchange_n(&c64, &ce64, vd3, aba_flag(2048, 0), aba_order(4096, __ATOMIC_SEQ_CST), aba_order(8192, __ATOMIC_RELAXED));
    aba_report("eval_widths_live", (uint64_t)(live_sum + c8 + c16 + c64 + ce8 + ce16 + ce64),
               (uint64_t)(aba_calls * 65536 + aba_seen));
}

// #6676 + #6675 on 16-byte __atomic_compare_exchange_n (with target("cx16")).
__attribute__((noinline, target("cx16")))
void aba_cmpxchg_16(void)
{
    volatile float vf = 3.75f;
    volatile double vd = -42.5;
    volatile long double vld = 123.75L;
    volatile int vi = -5;
    volatile unsigned char vuc = 2u;

    U128 u = MK128(0ULL, 10ULL), ue = MK128(0ULL, 10ULL);
    I128 s = (I128)MK128(0ULL, 10ULL), se = (I128)MK128(0ULL, 10ULL);
    aba_calls = 0;
    aba_seen = 0;
    const _Bool ok0 = __atomic_compare_exchange_n(&u, &ue, vf, aba_flag(1, 0), aba_order(2, __ATOMIC_SEQ_CST), aba_order(4, __ATOMIC_ACQUIRE));
    const _Bool ok1 = __atomic_compare_exchange_n(&u, &ue, vuc, aba_flag(8, 1), aba_order(16, __ATOMIC_ACQ_REL), aba_order(32, __ATOMIC_RELAXED));
    const _Bool ok2 = __atomic_compare_exchange_n(&u, &ue, vld, aba_vol_weak, aba_vol_mo, aba_vol_mo);
    const _Bool ok3 = __atomic_compare_exchange_n(&s, &se, vd, aba_flag(64, 0), aba_order(128, __ATOMIC_SEQ_CST), aba_order(256, __ATOMIC_ACQUIRE));
    const _Bool ok4 = __atomic_compare_exchange_n(&s, &se, vi, aba_flag(512, 0), aba_order(1024, __ATOMIC_SEQ_CST), aba_order(2048, __ATOMIC_RELAXED));
    const _Bool ok5 = __atomic_compare_exchange_n(&s, &se, vi, aba_flag(4096, 0), aba_order(8192, __ATOMIC_SEQ_CST), aba_order(16384, __ATOMIC_RELAXED));
    aba_report("cx16_u", (uint64_t)u ^ ((uint64_t)(u >> 64) * 3ULL) ^ (uint64_t)ue,
               (uint64_t)(ok0 + ok1 * 2 + ok2 * 4 + ok3 * 8 + ok4 * 16 + ok5 * 32));
    aba_report("cx16_s", (uint64_t)(U128)s ^ ((uint64_t)((U128)s >> 64) * 5ULL) ^ (uint64_t)(U128)se,
               (uint64_t)(aba_calls * 65536 + aba_seen));
}

// Standalone volatile memory-order/weak functions whose relocations gates_opt.c checks on both drivers.
FN int aba_vol_load(int* p)
{
    return __atomic_load_n(p, aba_vol_mo);
}

FN void aba_vol_store(int* p, int v)
{
    __atomic_store_n(p, v, aba_vol_mo);
}

FN int aba_vol_rmw(int* p, int v)
{
    return __atomic_fetch_add(p, v, aba_vol_mo);
}

FN _Bool aba_vol_cmpxchg(int* p, int* e, int d)
{
    return __atomic_compare_exchange_n(p, e, d, aba_vol_weak, aba_vol_mo, aba_vol_mo);
}
