// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// 16-byte (__int128 and unsigned __int128) and narrow (1, 2, 4, 8-byte) GNU __atomic_* builtins (#6679):
// load_n, store_n, exchange_n, compare_exchange_n, fetch_{add,sub,or,and,xor}, {add,sub}_fetch,
// with signed and unsigned types, narrower and floating operands, results used and unused, live values
// across calls, arrays/volatile/const pointers, and multithreaded contention.
#include <stdint.h>

typedef unsigned __int128 U128;
typedef __int128 I128;

void a128_report(const char* what, uint64_t lo, uint64_t hi);

#define FN __attribute__((noinline))
#define MK128(hi, lo) (((U128)(uint64_t)(hi) << 64) | (U128)(uint64_t)(lo))

// Direct 16-byte operations: every one of these calls libatomic's *_16 entry point on both drivers.
FN U128 a128_load_u(const U128* p, int mo)
{
    return __atomic_load_n(p, mo);
}

FN I128 a128_load_s(const I128* p, int mo)
{
    return __atomic_load_n(p, mo);
}

FN void a128_load_unused(const U128* p)
{
    (void)__atomic_load_n(p, __ATOMIC_SEQ_CST);
    __atomic_load_n(p, __ATOMIC_RELAXED);
}

FN void a128_store_u(U128* p, U128 v, int mo)
{
    __atomic_store_n(p, v, mo);
}

FN void a128_store_s(I128* p, I128 v, int mo)
{
    __atomic_store_n(p, v, mo);
}

FN U128 a128_xchg_u(U128* p, U128 v, int mo)
{
    return __atomic_exchange_n(p, v, mo);
}

FN I128 a128_xchg_s(I128* p, I128 v, int mo)
{
    return __atomic_exchange_n(p, v, mo);
}

FN void a128_xchg_unused(U128* p, U128 v)
{
    (void)__atomic_exchange_n(p, v, __ATOMIC_SEQ_CST);
}

FN U128 a128_fadd_u(U128* p, U128 v, int mo)
{
    return __atomic_fetch_add(p, v, mo);
}

FN I128 a128_fadd_s(I128* p, I128 v, int mo)
{
    return __atomic_fetch_add(p, v, mo);
}

FN U128 a128_addf_u(U128* p, U128 v, int mo)
{
    return __atomic_add_fetch(p, v, mo);
}

FN I128 a128_addf_s(I128* p, I128 v, int mo)
{
    return __atomic_add_fetch(p, v, mo);
}

FN U128 a128_fsub_u(U128* p, U128 v, int mo)
{
    return __atomic_fetch_sub(p, v, mo);
}

FN I128 a128_fsub_s(I128* p, I128 v, int mo)
{
    return __atomic_fetch_sub(p, v, mo);
}

FN U128 a128_subf_u(U128* p, U128 v, int mo)
{
    return __atomic_sub_fetch(p, v, mo);
}

FN I128 a128_subf_s(I128* p, I128 v, int mo)
{
    return __atomic_sub_fetch(p, v, mo);
}

FN U128 a128_for_u(U128* p, U128 v, int mo)
{
    return __atomic_fetch_or(p, v, mo);
}

FN I128 a128_for_s(I128* p, I128 v, int mo)
{
    return __atomic_fetch_or(p, v, mo);
}

FN U128 a128_fand_u(U128* p, U128 v, int mo)
{
    return __atomic_fetch_and(p, v, mo);
}

FN I128 a128_fand_s(I128* p, I128 v, int mo)
{
    return __atomic_fetch_and(p, v, mo);
}

FN U128 a128_fxor_u(U128* p, U128 v, int mo)
{
    return __atomic_fetch_xor(p, v, mo);
}

FN I128 a128_fxor_s(I128* p, I128 v, int mo)
{
    return __atomic_fetch_xor(p, v, mo);
}

FN void a128_rmw_unused(U128* p, U128 a, U128 b, U128 c)
{
    __atomic_fetch_add(p, a, __ATOMIC_RELAXED);
    (void)__atomic_add_fetch(p, b, __ATOMIC_RELEASE);
    __atomic_fetch_sub(p, c, __ATOMIC_ACQ_REL);
    (void)__atomic_sub_fetch(p, a, __ATOMIC_SEQ_CST);
    __atomic_fetch_or(p, b, __ATOMIC_RELAXED);
    __atomic_fetch_and(p, ~c, __ATOMIC_RELAXED);
    __atomic_fetch_xor(p, a, __ATOMIC_SEQ_CST);
}

// Conversions of narrower integer, _Bool and floating operands to 16-byte atomic targets.
FN void a128_conversions(U128* pu, I128* ps)
{
    *pu = MK128(0x1122334455667788ULL, 0x99aabbccddeeff00ULL);
    __atomic_store_n(pu, (U128)5, __ATOMIC_RELAXED);
    a128_report("store_small_u", (uint64_t)*pu, (uint64_t)(*pu >> 64));

    *pu = MK128(0xaaaaaaaaaaaaaaaaULL, 0x5555555555555555ULL);
    __atomic_store_n(pu, -1, __ATOMIC_SEQ_CST);
    a128_report("store_neg_to_u", (uint64_t)*pu, (uint64_t)(*pu >> 64));

    *ps = (I128)MK128(0x123456789abcdef0ULL, 0x0fedcba987654321ULL);
    __atomic_store_n(ps, (signed char)-7, __ATOMIC_RELEASE);
    a128_report("store_i8_to_s", (uint64_t)(U128)*ps, (uint64_t)((U128)*ps >> 64));

    __atomic_store_n(ps, 0xffffffffu, __ATOMIC_SEQ_CST);
    a128_report("store_u32_to_s", (uint64_t)(U128)*ps, (uint64_t)((U128)*ps >> 64));

    __atomic_store_n(pu, (_Bool)1, __ATOMIC_RELAXED);
    a128_report("store_bool_to_u", (uint64_t)*pu, (uint64_t)(*pu >> 64));

    volatile float vf = 3.75f;
    __atomic_store_n(pu, vf, __ATOMIC_RELAXED);
    a128_report("store_f32_to_u", (uint64_t)*pu, (uint64_t)(*pu >> 64));

    volatile double vd = -42.5;
    __atomic_store_n(ps, vd, __ATOMIC_SEQ_CST);
    a128_report("store_f64_to_s", (uint64_t)(U128)*ps, (uint64_t)((U128)*ps >> 64));

    *pu = MK128(1ULL, 0ULL);
    const U128 o1 = __atomic_fetch_add(pu, -1, __ATOMIC_SEQ_CST);
    a128_report("fadd_neg_old", (uint64_t)o1, (uint64_t)(o1 >> 64));
    a128_report("fadd_neg_new", (uint64_t)*pu, (uint64_t)(*pu >> 64));

    const U128 o2 = __atomic_fetch_and(pu, 0x00ff00ffu, __ATOMIC_SEQ_CST);
    a128_report("fand_u32_old", (uint64_t)o2, (uint64_t)(o2 >> 64));
    a128_report("fand_u32_new", (uint64_t)*pu, (uint64_t)(*pu >> 64));

    *ps = (I128)MK128(0x0000000000000005ULL, 0x1234567800000001ULL);
    const I128 o3 = __atomic_exchange_n(ps, -99, __ATOMIC_ACQ_REL);
    a128_report("xchg_i32_old", (uint64_t)(U128)o3, (uint64_t)((U128)o3 >> 64));
    a128_report("xchg_i32_new", (uint64_t)(U128)*ps, (uint64_t)((U128)*ps >> 64));
}

__attribute__((noinline, target("cx16")))
void a128_cmpxchg_conv(U128* pu)
{
    *pu = MK128(2ULL, 5ULL);
    U128 exp = *pu;
    const _Bool ok1 = __atomic_compare_exchange_n(pu, &exp, 99, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    a128_report("cmpxchg_i32_ok", ok1, (uint64_t)*pu);
    a128_report("cmpxchg_i32_hi", (uint64_t)(*pu >> 64), (uint64_t)exp);
}

// Live values in caller-saved registers across 16-byte libatomic calls, plus array and volatile pointers.
FN uint64_t a128_live_regs(U128* p, volatile U128* vp, uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    U128 arr[2] = { MK128(a, b), MK128(c, d) };
    uint64_t k0 = a + b * 3u;
    uint64_t k1 = c ^ (d * 5u);
    uint64_t k2 = (a * 7u) - c;
    uint64_t k3 = (b * 11u) + d;
    uint64_t k4 = k0 ^ k2;
    uint64_t k5 = k1 + k3;
    const U128 v0 = __atomic_load_n(arr, __ATOMIC_SEQ_CST);
    const U128 v1 = __atomic_load_n(vp, __ATOMIC_ACQUIRE);
    __atomic_store_n(arr + 1, v0 + v1, __ATOMIC_RELEASE);
    const U128 v2 = __atomic_exchange_n(p, arr[1], __ATOMIC_ACQ_REL);
    const U128 v3 = __atomic_add_fetch(p, MK128(k0, k1), __ATOMIC_SEQ_CST);
    const U128 v4 = __atomic_sub_fetch(arr, MK128(k2, k3), __ATOMIC_RELAXED);
    const U128 v5 = __atomic_fetch_xor(p, v2 ^ v4, __ATOMIC_SEQ_CST);
    const uint64_t mix = (uint64_t)(v0 ^ v1 ^ v2 ^ v3 ^ v4 ^ v5) ^ (uint64_t)((v0 + v1 + v2 + v3 + v4 + v5) >> 64);
    return mix ^ (k0 + k1 * 3u + k2 * 5u + k3 * 7u + k4 * 11u + k5 * 13u);
}

// Signedness preservation of 16-byte return values (< 0 distinguishes signed vs unsigned).
FN int a128_signedness(I128* ps, U128* pu)
{
    *ps = (I128)MK128(0xffffffffffffffffULL, 0xfffffffffffffff0ULL);
    *pu = MK128(0xffffffffffffffffULL, 0xfffffffffffffff0ULL);
    int bits = 0;
    bits |= (__atomic_load_n(ps, 0) < 0) << 0;
    bits |= (__atomic_load_n(pu, 0) < 0) << 1;
    bits |= (__atomic_fetch_add(ps, 5, 0) < 0) << 2;
    bits |= (__atomic_fetch_add(pu, 5, 0) < 0) << 3;
    bits |= (__atomic_add_fetch(ps, 5, 0) < 0) << 4;
    bits |= (__atomic_add_fetch(pu, 5, 0) < 0) << 5;
    bits |= (__atomic_exchange_n(ps, -3, 0) < 0) << 6;
    bits |= (__atomic_exchange_n(pu, (U128)3, 0) < 0) << 7;
    bits |= (__atomic_sub_fetch(ps, 10, 0) < 0) << 8;
    bits |= (__atomic_fetch_or(ps, (I128)1, 0) < 0) << 9;
    return bits;
}

// All narrow widths (1, 2, 4, 8 bytes), signed and unsigned, results used and unused.
#define NARROW_FN(NAME, T, A, B, C)                                                                           \
    FN void a128_narrow_##NAME(void)                                                                          \
    {                                                                                                         \
        T x = (T)(A);                                                                                         \
        T e = (T)(A);                                                                                         \
        const T l0 = __atomic_load_n(&x, __ATOMIC_ACQUIRE);                                                   \
        (void)__atomic_load_n(&x, __ATOMIC_RELAXED);                                                          \
        __atomic_store_n(&x, (T)(B), __ATOMIC_RELEASE);                                                       \
        const T x0 = __atomic_exchange_n(&x, (T)(A), __ATOMIC_SEQ_CST);                                       \
        (void)__atomic_exchange_n(&x, (T)(B), __ATOMIC_RELAXED);                                              \
        e = (T)(B);                                                                                           \
        const _Bool c0 = __atomic_compare_exchange_n(&x, &e, (T)(C), 0, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE);  \
        const T fa = __atomic_fetch_add(&x, (T)3, __ATOMIC_RELAXED);                                          \
        (void)__atomic_fetch_add(&x, (T)2, __ATOMIC_RELAXED);                                                 \
        const T af = __atomic_add_fetch(&x, (T)4, __ATOMIC_ACQ_REL);                                          \
        const T fs = __atomic_fetch_sub(&x, (T)1, __ATOMIC_RELAXED);                                          \
        const T sf = __atomic_sub_fetch(&x, (T)2, __ATOMIC_SEQ_CST);                                          \
        const T fo = __atomic_fetch_or(&x, (T)0x15, __ATOMIC_RELAXED);                                        \
        const T fn = __atomic_fetch_and(&x, (T)~(T)0x4, __ATOMIC_RELAXED);                                    \
        const T fx = __atomic_fetch_xor(&x, (T)0x33, __ATOMIC_SEQ_CST);                                       \
        const int neg = (l0 < 0) + ((x0 < 0) << 1) + ((fa < 0) << 2) + ((af < 0) << 3) +                      \
                        ((fs < 0) << 4) + ((sf < 0) << 5) + ((fo < 0) << 6) + ((fn < 0) << 7) +               \
                        ((fx < 0) << 8) + ((x < 0) << 9) + (c0 << 10);                                        \
        const uint64_t sum = (uint64_t)(l0) + (uint64_t)(x0) * 3u + (uint64_t)(fa) * 5u +                     \
                             (uint64_t)(af) * 7u + (uint64_t)(fs) * 11u + (uint64_t)(sf) * 13u +              \
                             (uint64_t)(fo) * 17u + (uint64_t)(fn) * 19u + (uint64_t)(fx) * 23u +             \
                             (uint64_t)(x) * 29u;                                                             \
        a128_report("narrow_" #NAME, sum, (uint64_t)(uint32_t)neg);                                           \
    }

NARROW_FN(i8, signed char, -50, 40, -120)
NARROW_FN(u8, unsigned char, 200u, 40u, 15u)
NARROW_FN(i16, short, -1200, 4000, -30000)
NARROW_FN(u16, unsigned short, 50000u, 4000u, 1234u)
NARROW_FN(i32, int, -100000, 200000, -500000)
NARROW_FN(u32, unsigned int, 3000000000u, 200000u, 500000u)
NARROW_FN(i64, long, -1000000000000L, 2000000000000L, -5000000000000L)
NARROW_FN(u64, unsigned long, 12000000000000000000UL, 2000000000000UL, 5000000000000UL)

FN void a128_bool_and_ptr(void)
{
    _Bool b = 0;
    const _Bool b0 = __atomic_load_n(&b, __ATOMIC_ACQUIRE);
    __atomic_store_n(&b, 1, __ATOMIC_RELEASE);
    const _Bool b1 = __atomic_exchange_n(&b, 0, __ATOMIC_SEQ_CST);
    _Bool be = 0;
    const _Bool b2 = __atomic_compare_exchange_n(&b, &be, 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE);
    a128_report("bool", (uint64_t)(b0 + b1 * 2 + b2 * 4 + b * 8 + be * 16), 0u);

    int buf[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    int* p = &buf[1];
    int* p0 = __atomic_load_n(&p, __ATOMIC_ACQUIRE);
    __atomic_store_n(&p, &buf[3], __ATOMIC_RELEASE);
    int* p1 = __atomic_exchange_n(&p, &buf[2], __ATOMIC_SEQ_CST);
    int* pe = &buf[2];
    const _Bool p2 = __atomic_compare_exchange_n(&p, &pe, &buf[4], 0, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE);
    int* p3 = __atomic_fetch_add(&p, (long)sizeof(int), __ATOMIC_RELAXED);
    int* p4 = __atomic_add_fetch(&p, (long)sizeof(int), __ATOMIC_SEQ_CST);
    int* p5 = __atomic_sub_fetch(&p, (long)(2u * sizeof(int)), __ATOMIC_SEQ_CST);
    a128_report("ptr",
                (uint64_t)((p0 - buf) + (p1 - buf) * 10 + p2 * 100 + (p3 - buf) * 1000 +
                           (p4 - buf) * 10000 + (p5 - buf) * 100000 + (p - buf) * 1000000),
                0u);
}

// Worker loops for multithreaded contention in atomic_128_main.c.
FN void a128_race_rmw(U128* sum, U128* diff, U128* xored, int rounds)
{
    const U128 step_add = MK128(1ULL, 1ULL);
    const U128 step_sub = MK128(2ULL, 3ULL);
    const U128 mask_xor = MK128(0x0123456789abcdefULL, 0xfedcba9876543210ULL);
    for (int i = 0; i < rounds; i += 1)
    {
        (void)__atomic_fetch_add(sum, step_add, __ATOMIC_RELAXED);
        (void)__atomic_fetch_sub(diff, step_sub, __ATOMIC_RELAXED);
        (void)__atomic_fetch_xor(xored, mask_xor, __ATOMIC_RELAXED);
    }
}

FN void a128_race_write(U128* cell, uint64_t seed, int rounds)
{
    for (int i = 0; i < rounds; i += 1)
    {
        const uint64_t v = seed + (uint64_t)i * 0x9e3779b97f4a7c15ULL;
        const U128 word = MK128(~v, v);
        if ((i & 1) == 0)
        {
            __atomic_store_n(cell, word, __ATOMIC_RELEASE);
        }
        else
        {
            const U128 old = __atomic_exchange_n(cell, word, __ATOMIC_ACQ_REL);
            const uint64_t lo = (uint64_t)old;
            const uint64_t hi = (uint64_t)(old >> 64);
            if (hi != ~lo)
            {
                __atomic_store_n(cell, MK128(0ULL, 0ULL), __ATOMIC_SEQ_CST);
            }
        }
    }
}

FN int a128_race_read(const U128* cell, int rounds)
{
    int torn = 0;
    for (int i = 0; i < rounds; i += 1)
    {
        const U128 v = __atomic_load_n(cell, __ATOMIC_ACQUIRE);
        const uint64_t lo = (uint64_t)v;
        const uint64_t hi = (uint64_t)(v >> 64);
        if (hi != ~lo)
        {
            torn += 1;
        }
    }
    return torn;
}

void a128_run_single(void)
{
    U128 u = MK128(3ULL, 7ULL);
    I128 s = (I128)MK128(0xffffffffffffffffULL, 0xfffffffffffffff9ULL);

    // Exact #6679 reproducer cases: load, store, fetch_add.
    const U128 l0 = a128_load_u(&u, __ATOMIC_RELAXED);
    a128_report("load_u", (uint64_t)l0, (uint64_t)(l0 >> 64));
    const I128 l1 = a128_load_s(&s, __ATOMIC_SEQ_CST);
    a128_report("load_s", (uint64_t)(U128)l1, (uint64_t)((U128)l1 >> 64));
    a128_load_unused(&u);

    a128_store_u(&u, (U128)5, __ATOMIC_RELAXED);
    a128_report("store_u", (uint64_t)u, (uint64_t)(u >> 64));
    a128_store_s(&s, (I128)MK128(0x8000000000000000ULL, 1ULL), __ATOMIC_SEQ_CST);
    a128_report("store_s", (uint64_t)(U128)s, (uint64_t)((U128)s >> 64));

    const U128 x0 = a128_xchg_u(&u, MK128(1ULL, 0xfffffffffffffffeULL), __ATOMIC_ACQ_REL);
    a128_report("xchg_u_old", (uint64_t)x0, (uint64_t)(x0 >> 64));
    a128_report("xchg_u_new", (uint64_t)u, (uint64_t)(u >> 64));
    const I128 x1 = a128_xchg_s(&s, (I128)-5, __ATOMIC_SEQ_CST);
    a128_report("xchg_s_old", (uint64_t)(U128)x1, (uint64_t)((U128)x1 >> 64));
    a128_report("xchg_s_new", (uint64_t)(U128)s, (uint64_t)((U128)s >> 64));
    a128_xchg_unused(&u, MK128(1ULL, 0ULL));
    a128_report("xchg_unused", (uint64_t)u, (uint64_t)(u >> 64));

    // Fetch/op-fetch with carries across bit 63->64 and borrows across bit 64->63.
    const U128 fa0 = a128_fadd_u(&u, MK128(2ULL, 3ULL), __ATOMIC_RELAXED);
    a128_report("fadd_u_old", (uint64_t)fa0, (uint64_t)(fa0 >> 64));
    a128_report("fadd_u_new", (uint64_t)u, (uint64_t)(u >> 64));

    u = MK128(0x10ULL, 0xfffffffffffffff0ULL);
    const U128 af0 = a128_addf_u(&u, MK128(0x5ULL, 0x20ULL), __ATOMIC_SEQ_CST);
    a128_report("addf_carry", (uint64_t)af0, (uint64_t)(af0 >> 64));
    a128_report("addf_mem", (uint64_t)u, (uint64_t)(u >> 64));

    const U128 fs0 = a128_fsub_u(&u, MK128(0x1ULL, 0x30ULL), __ATOMIC_ACQ_REL);
    a128_report("fsub_borrow_old", (uint64_t)fs0, (uint64_t)(fs0 >> 64));
    a128_report("fsub_borrow_new", (uint64_t)u, (uint64_t)(u >> 64));

    const U128 sf0 = a128_subf_u(&u, MK128(0x14ULL, 0xffffffffffffffffULL), __ATOMIC_SEQ_CST);
    a128_report("subf_u", (uint64_t)sf0, (uint64_t)(sf0 >> 64));

    s = (I128)-10;
    const I128 fas = a128_fadd_s(&s, (I128)-20, __ATOMIC_SEQ_CST);
    const I128 afs = a128_addf_s(&s, (I128)100, __ATOMIC_SEQ_CST);
    const I128 fss = a128_fsub_s(&s, (I128)200, __ATOMIC_SEQ_CST);
    const I128 sfs = a128_subf_s(&s, (I128)-50, __ATOMIC_SEQ_CST);
    a128_report("signed_rmw1", (uint64_t)(U128)fas, (uint64_t)(U128)afs);
    a128_report("signed_rmw2", (uint64_t)(U128)fss, (uint64_t)(U128)sfs);
    a128_report("signed_rmw_hi", (uint64_t)((U128)s >> 64), (uint64_t)(U128)s);

    u = MK128(0x0f0f000011112222ULL, 0x3333444455556666ULL);
    const U128 fo0 = a128_for_u(&u, MK128(0xf000000000000001ULL, 0x8000000000000001ULL), __ATOMIC_RELAXED);
    a128_report("for_old", (uint64_t)fo0, (uint64_t)(fo0 >> 64));
    a128_report("for_new", (uint64_t)u, (uint64_t)(u >> 64));

    const U128 fn0 = a128_fand_u(&u, MK128(0x00ff0000ffff00ffULL, 0xffff00000000ffffULL), __ATOMIC_ACQ_REL);
    a128_report("fand_old", (uint64_t)fn0, (uint64_t)(fn0 >> 64));
    a128_report("fand_new", (uint64_t)u, (uint64_t)(u >> 64));

    const U128 fx0 = a128_fxor_u(&u, MK128(0xaaaaaaaaaaaaaaaaULL, 0x5555555555555555ULL), __ATOMIC_SEQ_CST);
    a128_report("fxor_old", (uint64_t)fx0, (uint64_t)(fx0 >> 64));
    a128_report("fxor_new", (uint64_t)u, (uint64_t)(u >> 64));

    s = (I128)MK128(0x8000000000000000ULL, 1ULL);
    const I128 fos = a128_for_s(&s, (I128)MK128(0x0000000000000002ULL, 4ULL), __ATOMIC_RELAXED);
    const I128 fns = a128_fand_s(&s, (I128)MK128(0x8000000000000002ULL, 5ULL), __ATOMIC_RELAXED);
    const I128 fxs = a128_fxor_s(&s, (I128)MK128(0xffffffffffffffffULL, 0xffffffffffffffffULL), __ATOMIC_SEQ_CST);
    a128_report("bit_s_1", (uint64_t)(U128)fos, (uint64_t)((U128)fns >> 64));
    a128_report("bit_s_2", (uint64_t)(U128)fxs, (uint64_t)((U128)s >> 64));

    u = MK128(0x7ULL, 0x9ULL);
    a128_rmw_unused(&u, MK128(0x10ULL, 0x20ULL), MK128(0x3ULL, 0x4ULL), MK128(0x1ULL, 0x2ULL));
    a128_report("rmw_unused", (uint64_t)u, (uint64_t)(u >> 64));

    a128_conversions(&u, &s);
    a128_cmpxchg_conv(&u);

    volatile U128 vu = MK128(0xdeadbeefcafebabeULL, 0x0123456789abcdefULL);
    u = MK128(0x1111222233334444ULL, 0x5555666677778888ULL);
    const uint64_t live = a128_live_regs(&u, &vu, 0x101ULL, 0x202ULL, 0x303ULL, 0x404ULL);
    a128_report("live_regs", live, (uint64_t)u ^ (uint64_t)(u >> 64));

    a128_report("signedness", (uint64_t)(uint32_t)a128_signedness(&s, &u), 0u);

    a128_narrow_i8();
    a128_narrow_u8();
    a128_narrow_i16();
    a128_narrow_u16();
    a128_narrow_i32();
    a128_narrow_u32();
    a128_narrow_i64();
    a128_narrow_u64();
    a128_bool_and_ptr();
}
