// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The scalar builtins and statements that name x86-64 instructions (#5994): bit scans, counts and byte swaps, bzhi, mask
// moves, prefetches, cpuid and xgetbv with their fixed registers, and the 16-byte compare-exchange. XB_CROWD keeps more
// values live around each than there are registers, so that its operands and its result pass through every one of them.
// x86_builtins_main.c gives them random and boundary values. wf_gates compares what it prints from buster-wf-opt's code with
// clang's. The values suite doesn't have it: buster-wf-cc takes the operands of xb_converted without converting them (#5996).
typedef unsigned int U32;
typedef unsigned long long U64;

#define XB_TARGET(features) __attribute__((target(features)))

// Fourteen values made from A and B, each through F, all alive until the end.
#define XB_CROWD(name, type, attributes, F)                                                                        \
    attributes type name(type a, type b)                                                                           \
    {                                                                                                              \
        type v[2] = { a, b };                                                                                      \
        type r0 = F(a, b), r1 = F(b, a), r2 = F(a ^ b, a), r3 = F(a + b, b), r4 = F(a - b, r0), r5 = F(~a, r1);    \
        type r6 = F(~b, r2), r7 = F(a * 3u, r3), r8 = F(b * 5u, r4), r9 = F(a >> 3, r5), r10 = F(b << 3, r6);      \
        type r11 = F(v[a & 1u], r7), r12 = F(v[b & 1u], r8), r13 = F(r0 + r5, r9);                                 \
        for (int i = 0; i < 3; i++)                                                                                \
        {                                                                                                          \
            const type t = F(r13 + (type)i, r0);                                                                   \
            r13 = r12 ^ t; r12 = r11 + r0; r11 = r10 ^ r1; r10 = r9 + r2; r9 = r8 ^ r3; r8 = r7 + r4; r7 = r6 ^ r5; \
            r6 = r5 + t; r5 = r4 ^ r7; r4 = r3 + r8; r3 = r2 ^ r9; r2 = r1 + r10; r1 = r0 ^ r11; r0 = t + r12;      \
        }                                                                                                          \
        return (r0 ^ r1 * 3u ^ r2 * 5u ^ r3 * 7u ^ r4 * 11u ^ r5 * 13u ^ r6 * 17u) +                               \
               (r7 ^ r8 * 19u ^ r9 * 23u ^ r10 * 29u ^ r11 * 31u ^ r12 * 37u ^ r13 * 41u);                         \
    }

// A zero has no first or last bit.
#define XB_CTZ32(x, y) ((U32)__builtin_ctz((x) | 0x80000000u) + (y))
#define XB_CLZ32(x, y) ((U32)__builtin_clz((x) | 1u) ^ (y))
#define XB_CTZ64(x, y) ((U64)__builtin_ctzll((x) | (1ull << 63)) + (y))
#define XB_CLZ64(x, y) ((U64)__builtin_clzll((x) | 1u) ^ (y))
#define XB_SWAP32(x, y) (__builtin_bswap32(x) - (y))
#define XB_SWAP64(x, y) (__builtin_bswap64(x) - (y))
#define XB_SWAP16(x, y) (__builtin_bswap16((unsigned short)(x)) + (y))
#define XB_COUNT32(x, y) ((U32)__builtin_popcount(x) + (y))
#define XB_COUNT64(x, y) ((U64)__builtin_popcountll(x) + (y))
#define XB_COUNTL(x, y) ((U64)__builtin_popcountl(x) ^ (y))
#define XB_TZCNT32(x, y) (__builtin_ia32_tzcnt_u32((x) & (x) << 16) + (y))
#define XB_TZCNT64(x, y) (__builtin_ia32_tzcnt_u64((x) & (x) << 32) + (y))
#define XB_BZHI32(x, y) __builtin_ia32_bzhi_si(x, y)
#define XB_BZHI64(x, y) __builtin_ia32_bzhi_di(x, y)

XB_CROWD(xb_ctz32, U32, , XB_CTZ32)
XB_CROWD(xb_clz32, U32, , XB_CLZ32)
XB_CROWD(xb_ctz64, U64, , XB_CTZ64)
XB_CROWD(xb_clz64, U64, , XB_CLZ64)
XB_CROWD(xb_swap32, U32, , XB_SWAP32)
XB_CROWD(xb_swap64, U64, , XB_SWAP64)
XB_CROWD(xb_swap16, U32, , XB_SWAP16)
XB_CROWD(xb_count32, U32, , XB_COUNT32)
XB_CROWD(xb_count64, U64, , XB_COUNT64)
XB_CROWD(xb_countl, U64, , XB_COUNTL)
XB_CROWD(xb_tzcnt32, U32, XB_TARGET("bmi"), XB_TZCNT32)
XB_CROWD(xb_tzcnt64, U64, XB_TARGET("bmi"), XB_TZCNT64)
XB_CROWD(xb_bzhi32, U32, XB_TARGET("bmi2"), XB_BZHI32)
XB_CROWD(xb_bzhi64, U64, XB_TARGET("bmi2"), XB_BZHI64)

// Narrower and signed operands convert to the builtin's parameter, and the results of the scans are ints.
long xb_converted(signed char c, short s, long l, int* out)
{
    out[0] = __builtin_ctz(c);
    out[1] = __builtin_clz(c);
    out[2] = __builtin_ctzll(s);
    out[3] = __builtin_clzll(c);
    out[4] = __builtin_popcount(c);
    out[5] = __builtin_popcountll(s);
    out[6] = __builtin_ctz(l);
    out[7] = -__builtin_popcount(c) < 0;
    out[8] = -__builtin_clz(1) < 0;
    return (long)__builtin_bswap32(c) - (long)__builtin_bswap16(s) + (long)__builtin_bswap64(l);
}

U32 xb_rotates(U32 x, U32 n) { return __builtin_rotateleft32(x, n) ^ __builtin_rotateright32(x + 1, n); }
U64 xb_rotates64(U64 x, U64 n) { return __builtin_rotateleft64(x, n) ^ __builtin_rotateright64(x + 1, n); }

// The scan's flags must not outlive it, nor a comparison's be lost to it.
int xb_flags(U32 a, U32 b, int* p)
{
    const int less = a < b;
    const int n = __builtin_ctz(a | 16u);
    int r = less ? n : -n;
    r += a - b == 0 ? 100 : 200;
    if ((*p = (int)((U32)*p + __builtin_bswap32(b))) < 0)
    {
        r += __builtin_popcount(a);
    }
    return r;
}

XB_TARGET("avx512bw")
int xb_masks(U64 a, U64 b)
{
    const U64 m = __builtin_ia32_kmovq(a & b);
    return __builtin_ia32_kortestzdi(a, b) * 2 + __builtin_ia32_kortestzdi(m, m) + (__builtin_ia32_kortestzdi(a, m) ? 10 : 20);
}

static int xb_steps;
static const char* xb_step(const char* p)
{
    xb_steps++;
    return p;
}

int xb_prefetch(const char* p, int n)
{
    int sum = 0;
    for (int i = 0; i < n; i++)
    {
        __builtin_prefetch(xb_step(p + i));
        __builtin_prefetch(p + 64 * i, 0, 0);
        __builtin_prefetch(p + 64 * i, 0, 1);
        __builtin_prefetch(p + 64 * i, 0, 2);
        __builtin_prefetch(p + 64 * i, 1, 3);
        __builtin_prefetch(p + i, 1);
        sum += p[i];
    }
    __builtin_prefetch((const void*)8);
    return sum * 100 + xb_steps;
}

#define XB_CPUID(leaf, sub, a, b, c, d) __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(sub))

// Every register is taken when cpuid runs, rbx and the ones that a call may change with them.
void xb_cpuid(U32 leaf, U32 sub, U64 x, U64 y, U32* out)
{
    U64 k0 = x + y, k1 = x ^ y, k2 = x * 3, k3 = y * 5, k4 = x - y, k5 = y >> 7, k6 = x << 9, k7 = ~x, k8 = ~y;
    U32 a, b, c, d;
    XB_CPUID(leaf, sub, a, b, c, d);
    U32 e = leaf, f = 0u, g = sub, h = 0u;
    __asm__ volatile("cpuid" : "+a"(e), "=b"(f), "+c"(g), "=d"(h));
    U32 i, j, l, m;
    __asm__("  xchgq  %%rbx,%q1\n  cpuid\n  xchgq  %%rbx,%q1" : "=a"(i), "=r"(j), "=c"(l), "=d"(m) : "0"(leaf), "2"(sub));
    out[0] = a;
    out[1] = b;
    out[2] = c;
    out[3] = d;
    U32 o, p, q = sub, r;
    __asm__ volatile("cpuid" : "=a"(o), "=b"(p), "+c"(q), "=d"(r) : "a"(leaf));
    out[4] = (a ^ e) | (b ^ f) | (c ^ g) | (d ^ h) | (a ^ i) | (b ^ j) | (c ^ l) | (d ^ m) | (a ^ o) | (b ^ p) | (c ^ q) | (d ^ r);
    out[5] = (U32)(k0 ^ k1 ^ k2 ^ k3 ^ k4 ^ k5 ^ k6 ^ k7 ^ k8) + (U32)((k0 + k1 * k2 + k3 * k4 + k5 * k6 + k7 * k8) >> 32);
}

// The outputs' objects have their own types and places.
long xb_cpuid_places(U32* a, long* b)
{
    struct
    {
        unsigned long c;
        U32 d;
    } s = { ~0ul, 0u };
    int at = 1;
    XB_CPUID(0, 0, a[at++], b[2], s.c, s.d);
    return (long)(s.c >> 32) + at + (b[2] >> 32) + (s.d != 0u) + (a[1] != 0u);
}

XB_TARGET("xsave")
int xb_xgetbv(U32 n, U64 x, U64 y)
{
    const U64 before = x * y + 1;
    U32 low, high;
    __asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(n));
    const U64 whole = __builtin_ia32_xgetbv(n);
    return (whole == ((U64)high << 32 | low)) + (whole >> 32 == 0) * 2 + ((whole & 2u) != 0u) * 4 + (before == x * y + 1) * 8;
}

typedef unsigned __int128 U128;

XB_TARGET("cx16")
int xb_exchange(U128* at, U128* expected, U128 desired, U64 x, U64 y)
{
    U64 k0 = x + y, k1 = x ^ y, k2 = x * 3, k3 = y * 5, k4 = x - y, k5 = y >> 7, k6 = x << 9;
    const _Bool done = __atomic_compare_exchange_n(at, expected, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    const U64 mixed = (k0 ^ k1 ^ k2 ^ k3) + (k4 ^ k5 ^ k6);
    return done * 2 + (mixed == (((x + y) ^ (x ^ y) ^ (x * 3) ^ (y * 5)) + ((x - y) ^ (y >> 7) ^ (x << 9))));
}

// Adds 1 to the low half and 2 to the high one, COUNT times.
XB_TARGET("cx16")
void xb_add_pairs(U128* at, int count)
{
    for (int i = 0; i < count; i++)
    {
        U128 old = 0;
        while (!__atomic_compare_exchange_n(at, &old, old + (((U128)2 << 64) | 1), 1, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        {
        }
    }
}
