// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang's fixed-width scalar bit-reversal builtins (__builtin_bitreverse8/16/32/64): feature queries,
// integer constant expressions, static initializers, exact LP64 types, operand conversions, single
// evaluation, deep register pressure, and coexistence with bswap and rotate builtins (#6753).
#include "builtin_bitreverse.h"

#if !defined(__has_builtin)
#error "__has_builtin must be defined"
#endif
#if !__has_builtin(__builtin_bitreverse8) || !__has_builtin(__builtin_bitreverse16) || \
    !__has_builtin(__builtin_bitreverse32) || !__has_builtin(__builtin_bitreverse64)
#error "fixed-width bitreverse builtins must report 1 from __has_builtin"
#endif
#if __has_builtin(__builtin_bitreverse) || __has_builtin(__builtin_bitreverse128)
#error "unsupported bitreverse names must report 0 from __has_builtin"
#endif
#if !__has_builtin(__builtin_bswap16) || !__has_builtin(__builtin_bswap32) || !__has_builtin(__builtin_bswap64)
#error "bswap builtins must remain reported by __has_builtin"
#endif

// Exact return types on LP64: unsigned char, unsigned short, unsigned int, unsigned long.
_Static_assert(_Generic(__builtin_bitreverse8(0), unsigned char: 1, char: 0, signed char: 0, int: 0, default: 0), "rev8 type");
_Static_assert(_Generic(__builtin_bitreverse16(0), unsigned short: 1, short: 0, int: 0, default: 0), "rev16 type");
_Static_assert(_Generic(__builtin_bitreverse32(0), unsigned int: 1, int: 0, unsigned long: 0, default: 0), "rev32 type");
_Static_assert(_Generic(__builtin_bitreverse64(0), unsigned long: 1, unsigned long long: 0, long: 0, unsigned int: 0, default: 0), "rev64 type");

// Integer constant expressions: leading/trailing zeros, asymmetric bits, conversions, nesting, signedness/promotion.
_Static_assert(__builtin_bitreverse8(0x00) == 0x00u, "rev8 0");
_Static_assert(__builtin_bitreverse8(0xff) == 0xffu, "rev8 all1");
_Static_assert(__builtin_bitreverse8(0x01) == 0x80u, "rev8 lsb");
_Static_assert(__builtin_bitreverse8(0x80) == 0x01u, "rev8 msb");
_Static_assert(__builtin_bitreverse8(0x101) == 0x80u, "rev8 trunc");
_Static_assert(__builtin_bitreverse8(-1) == 0xffu, "rev8 neg1");
_Static_assert(__builtin_bitreverse8(-2) == 0x7fu, "rev8 neg2");
_Static_assert(__builtin_bitreverse8(1.9) == 0x80u, "rev8 float");
_Static_assert(__builtin_bitreverse8(__builtin_bitreverse8(0x5au)) == 0x5au, "rev8 nested");
_Static_assert(-__builtin_bitreverse8(0x01) < 0, "rev8 promotes to int");

_Static_assert(__builtin_bitreverse16(0x0000) == 0x0000u, "rev16 0");
_Static_assert(__builtin_bitreverse16(0xffff) == 0xffffu, "rev16 all1");
_Static_assert(__builtin_bitreverse16(0x0001) == 0x8000u, "rev16 lsb");
_Static_assert(__builtin_bitreverse16(0x8000) == 0x0001u, "rev16 msb");
_Static_assert(__builtin_bitreverse16(0x1234) == 0x2c48u, "rev16 pat");
_Static_assert(__builtin_bitreverse16(-2) == 0x7fffu, "rev16 neg2");
_Static_assert(-__builtin_bitreverse16(0x0001) < 0, "rev16 promotes to int");

_Static_assert(__builtin_bitreverse32(0x00000000u) == 0x00000000u, "rev32 0");
_Static_assert(__builtin_bitreverse32(0xffffffffu) == 0xffffffffu, "rev32 all1");
_Static_assert(__builtin_bitreverse32(0x00000001u) == 0x80000000u, "rev32 lsb");
_Static_assert(__builtin_bitreverse32(0x80000000u) == 0x00000001u, "rev32 msb");
_Static_assert(__builtin_bitreverse32(0x12345678u) == 0x1e6a2c48u, "rev32 pat");
_Static_assert((__builtin_bitreverse32(1) >> 31) == 1u, "rev32 unsigned shift");
_Static_assert(-__builtin_bitreverse32(1) > 0, "rev32 stays unsigned");

_Static_assert(__builtin_bitreverse64(0ULL) == 0UL, "rev64 0");
_Static_assert(__builtin_bitreverse64(~0ULL) == ~0UL, "rev64 all1");
_Static_assert(__builtin_bitreverse64(1ULL) == 0x8000000000000000UL, "rev64 lsb");
_Static_assert(__builtin_bitreverse64(0x8000000000000000UL) == 1UL, "rev64 msb");
_Static_assert(__builtin_bitreverse64(0x0123456789abcdefULL) == 0xf7b3d591e6a2c480UL, "rev64 pat");
_Static_assert((__builtin_bitreverse64(1) >> 63) == 1UL, "rev64 unsigned shift");
_Static_assert(-__builtin_bitreverse64(1) > 0, "rev64 stays unsigned");

enum
{
    BR_E8 = __builtin_bitreverse8(0x03),
    BR_E16 = __builtin_bitreverse16(0x0003),
    BR_E32 = __builtin_bitreverse32(0x00000005u),
    BR_E64 = __builtin_bitreverse64(0x0000000000000001UL),
};
_Static_assert(BR_E8 == 0xc0u && BR_E16 == 0xc000u && BR_E32 == 0xa0000000u && BR_E64 == 0x8000000000000000UL, "enum ice");

int br_arr[__builtin_bitreverse8(0x20)]; // 0x20 reversed in 8 bits = 4
_Static_assert(sizeof(br_arr) == 4u * sizeof(int), "array extent ice");

typedef struct BrBfWidth BrBfWidth;
struct BrBfWidth
{
    unsigned a : __builtin_bitreverse8(0x20);    // 4 bits
    unsigned b : __builtin_bitreverse16(0x2000); // 4 bits
};

const unsigned br_desig[8] = {
    [__builtin_bitreverse8(0x20)] = 42u,    // index 4
    [__builtin_bitreverse16(0x4000)] = 99u, // index 2
};

const unsigned char br_init8 = __builtin_bitreverse8(0x5au);
const unsigned short br_init16 = __builtin_bitreverse16(0x1234u);
const unsigned int br_init32 = __builtin_bitreverse32(0xdeadbeefu);
const unsigned long br_init64 = __builtin_bitreverse64(0x0123456789abcdefUL);
const unsigned char br_init8_conv = __builtin_bitreverse8(1.9);
const unsigned short br_init16_conv = __builtin_bitreverse16(-2);
const unsigned int br_init32_conv = __builtin_bitreverse32(0x100000001ULL);
const unsigned long br_init64_conv = __builtin_bitreverse64(-1);

#define BR_KIND(e)                                                                                                      \
    _Generic((e), char: 1, signed char: 2, unsigned char: 3, short: 4, unsigned short: 5, int: 6, unsigned int: 7,     \
        long: 8, unsigned long: 9, long long: 10, unsigned long long: 11, default: 99)
#define BR_TYPED(e) { #e, BR_KIND(e), sizeof(e), _Alignof(__typeof__(e)) }

const BrTyped br_typed[] = {
    BR_TYPED(__builtin_bitreverse8(0)),
    BR_TYPED(__builtin_bitreverse16(0)),
    BR_TYPED(__builtin_bitreverse32(0)),
    BR_TYPED(__builtin_bitreverse64(0)),
    BR_TYPED(__builtin_bitreverse8(1.5)),
    BR_TYPED(__builtin_bitreverse64(1) + 1u),
    BR_TYPED(-__builtin_bitreverse32(1)),
    BR_TYPED(-__builtin_bitreverse8(1)),
    { 0, 0, 0, 0 },
};

int br_arr_len(void)
{
    return (int)(sizeof(br_arr) / sizeof(br_arr[0]));
}

int br_bf_width_sum(unsigned a, unsigned b)
{
    BrBfWidth w = { a, b };
    return (int)(w.a * 16u + w.b);
}

int br_enum_check(void)
{
    const unsigned long v = (unsigned long)BR_E8 + (unsigned long)BR_E16 + (unsigned long)BR_E32 + (unsigned long)(BR_E64 >> 60);
    return (int)(v ^ 0xa000c0c8u);
}

unsigned char br_rev8(unsigned char x)
{
    return __builtin_bitreverse8(x);
}

unsigned short br_rev16(unsigned short x)
{
    return __builtin_bitreverse16(x);
}

unsigned int br_rev32(unsigned int x)
{
    return __builtin_bitreverse32(x);
}

unsigned long br_rev64(unsigned long x)
{
    return __builtin_bitreverse64(x);
}

unsigned char br_const8(void)
{
    return __builtin_bitreverse8(0x1du);
}

unsigned short br_const16(void)
{
    return __builtin_bitreverse16(0x9a3cu);
}

unsigned int br_const32(void)
{
    return __builtin_bitreverse32(0x12345678u);
}

unsigned long br_const64(void)
{
    return __builtin_bitreverse64(0x0123456789abcdefUL);
}

int br_switch(unsigned long x)
{
    int r = 0;
    switch (x)
    {
        case __builtin_bitreverse8(0x01): r = 11; break;
        case __builtin_bitreverse16(0x0001): r = 22; break;
        case __builtin_bitreverse32(0x12345678u): r = 33; break;
        case __builtin_bitreverse64(0x0123456789abcdefUL): r = 44; break;
        default: r = 55; break;
    }
    return r;
}

unsigned long br_conversions(
    signed char sc, short ss, int si, long sl, long long sll, unsigned long long ull, _Bool b, unsigned int seed, const BrFields* f)
{
    // Safe bounded floating values so conversions to unsigned integers are defined for every input.
    const float fv = (float)(seed & 0xffu) + 0.75f;
    const double dv = (double)(seed & 0xffffu) + 0.25;
    unsigned long acc = 0UL;
    acc = acc * 131UL + __builtin_bitreverse8(sc);
    acc = acc * 131UL + __builtin_bitreverse8(ss);
    acc = acc * 131UL + __builtin_bitreverse8(si);
    acc = acc * 131UL + __builtin_bitreverse8(sl);
    acc = acc * 131UL + __builtin_bitreverse8(b);
    acc = acc * 131UL + __builtin_bitreverse8(fv);
    acc = acc * 131UL + __builtin_bitreverse8(f->u3);
    acc = acc * 131UL + __builtin_bitreverse8(f->s5);

    acc = acc * 131UL + __builtin_bitreverse16(sc);
    acc = acc * 131UL + __builtin_bitreverse16(ss);
    acc = acc * 131UL + __builtin_bitreverse16(si);
    acc = acc * 131UL + __builtin_bitreverse16(sll);
    acc = acc * 131UL + __builtin_bitreverse16(dv);
    acc = acc * 131UL + __builtin_bitreverse16(f->u11);

    acc = acc * 131UL + __builtin_bitreverse32(sc);
    acc = acc * 131UL + __builtin_bitreverse32(si);
    acc = acc * 131UL + __builtin_bitreverse32(ull);
    acc = acc * 131UL + __builtin_bitreverse32(dv);
    acc = acc * 131UL + __builtin_bitreverse32(f->u20);

    acc = acc * 131UL + __builtin_bitreverse64(sc);
    acc = acc * 131UL + __builtin_bitreverse64(si);
    acc = acc * 131UL + __builtin_bitreverse64(sl);
    acc = acc * 131UL + __builtin_bitreverse64(ull);
    acc = acc * 131UL + __builtin_bitreverse64(dv);
    acc = acc * 131UL + __builtin_bitreverse64(f->s5);
    return acc;
}

static unsigned long br_bump(unsigned long* p, unsigned* calls)
{
    *calls += 1u;
    const unsigned long v = *p;
    *p = v + 0x101010101010101UL;
    return v;
}

unsigned long br_once(unsigned long* p, volatile unsigned long* vp, unsigned* calls)
{
    // Verify each operand (post-increment, function call, and volatile read) is evaluated exactly once.
    const unsigned char a = __builtin_bitreverse8((*p)++);
    const unsigned short b = __builtin_bitreverse16((*p)++);
    const unsigned int c = __builtin_bitreverse32((*p)++);
    const unsigned long d = __builtin_bitreverse64((*p)++);
    const unsigned char e = __builtin_bitreverse8(br_bump(p, calls));
    const unsigned short f = __builtin_bitreverse16(br_bump(p, calls));
    const unsigned int g = __builtin_bitreverse32(br_bump(p, calls));
    const unsigned long h = __builtin_bitreverse64(br_bump(p, calls));
    const unsigned long va = __builtin_bitreverse8(*vp);
    const unsigned long vb = __builtin_bitreverse16(*vp);
    const unsigned long vc = __builtin_bitreverse32(*vp);
    const unsigned long vd = __builtin_bitreverse64(*vp);
    return (unsigned long)a + ((unsigned long)b << 8) + ((unsigned long)c << 16) + d +
           (unsigned long)e + ((unsigned long)f << 8) + ((unsigned long)g << 16) + h +
           va + vb + vc + vd;
}

unsigned br_uneval_bump(unsigned* counter)
{
    *counter += 1u;
    return *counter;
}

unsigned long br_uneval_once(unsigned* counter)
{
    unsigned long s = 0UL;
    s += sizeof(__builtin_bitreverse8(br_uneval_bump(counter)));
    s += sizeof(__builtin_bitreverse16(br_uneval_bump(counter)));
    s += sizeof(__builtin_bitreverse32(br_uneval_bump(counter)));
    s += sizeof(__builtin_bitreverse64(br_uneval_bump(counter)));
    s += (unsigned long)_Generic(__builtin_bitreverse64(br_uneval_bump(counter)), unsigned long: 100u, default: 0u);
    unsigned long ul = 7UL;
    __typeof__(__builtin_bitreverse64(br_uneval_bump(counter)))* ptr = &ul;
    return s + *ptr + (unsigned long)*counter;
}

unsigned long br_deep(unsigned long a, unsigned long b, unsigned long c, unsigned long d)
{
    // Live values across every width's bitreverse so scratch registers in -O0 and RA in -O2 preserve all live state.
    return (a | 1UL) * ((b | 2UL) + ((c | 3UL) ^ ((d | 4UL) *
           (__builtin_bitreverse64(a ^ b) + (__builtin_bitreverse32((unsigned)(b ^ c)) ^
           (__builtin_bitreverse16((unsigned short)(c ^ d)) + __builtin_bitreverse8((unsigned char)(d ^ a)))))))) +
           __builtin_bitreverse64(d) + __builtin_bitreverse32((unsigned)c) +
           __builtin_bitreverse16((unsigned short)b) + __builtin_bitreverse8((unsigned char)a);
}

static inline __attribute__((always_inline)) unsigned long br_inline_step(unsigned long x, unsigned n)
{
    const unsigned long r = __builtin_bitreverse64(x) ^ __builtin_bswap64(x) ^ __builtin_rotateleft64(x, n) ^ __builtin_rotateright64(x, n);
    const unsigned int r32 = __builtin_bitreverse32((unsigned)x) ^ __builtin_bswap32((unsigned)x) ^
                             __builtin_rotateleft32((unsigned)x, n) ^ __builtin_rotateright32((unsigned)x, n);
    const unsigned short r16 = (unsigned short)(__builtin_bitreverse16((unsigned short)x) ^ __builtin_bswap16((unsigned short)x));
    const unsigned char r8 = __builtin_bitreverse8((unsigned char)x);
    return r ^ ((unsigned long)r32 << 16) ^ ((unsigned long)r16 << 8) ^ (unsigned long)r8;
}

unsigned long br_inline_mix(unsigned long x, unsigned n)
{
    return br_inline_step(x, n) ^ br_inline_step(__builtin_bitreverse64(x), n + 7u);
}
