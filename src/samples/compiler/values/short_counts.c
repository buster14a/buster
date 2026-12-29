// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Focused C-language tests for 16-bit __builtin_clzs and __builtin_ctzs (#6917).
//
// Contract (Clang 23.1.4 compatible):
//   int __builtin_clzs(unsigned short);
//   int __builtin_ctzs(unsigned short);
// Both builtins are available across all default Buster x86-64 profiles and return int.
// Note: GCC 16.2.0 disagrees by returning unsigned short and gating __builtin_clzs on
// LZCNT and __builtin_ctzs on BMI. Zero inputs are deliberately excluded because their
// value is undefined.

#ifndef __has_builtin
#error "__has_builtin must be defined"
#endif
#if !__has_builtin(__builtin_clzs) || !__has_builtin(__builtin_ctzs)
#error "__has_builtin must report __builtin_clzs and __builtin_ctzs"
#endif
#define SC_HAS(name) __has_builtin(name)
#if !SC_HAS(__builtin_clzs) || !SC_HAS(__builtin_ctzs)
#error "macro-expanded __has_builtin must report __builtin_clzs and __builtin_ctzs"
#endif
#ifdef __has_constexpr_builtin
// Clang defines __has_constexpr_builtin; Buster C tracks it separately in #6860 and GCC lacks it.
#if !__has_constexpr_builtin(__builtin_clzs) || !__has_constexpr_builtin(__builtin_ctzs)
#error "__has_constexpr_builtin must report __builtin_clzs and __builtin_ctzs when available"
#endif
#endif

// Result type is int (Clang contract; GCC returns unsigned short).
_Static_assert(sizeof(__builtin_clzs((unsigned short)0x1004)) == sizeof(int), "clzs size");
_Static_assert(sizeof(__builtin_ctzs((unsigned short)0x1004)) == sizeof(int), "ctzs size");
_Static_assert(_Alignof(__typeof__(__builtin_clzs((unsigned short)0x1004))) == _Alignof(int), "clzs align");
_Static_assert(_Alignof(__typeof__(__builtin_ctzs((unsigned short)0x1004))) == _Alignof(int), "ctzs align");
_Static_assert(_Generic(__builtin_clzs((unsigned short)0x1004), int: 1, unsigned short: 2, default: 3) == 1, "clzs type");
_Static_assert(_Generic(__builtin_ctzs((unsigned short)0x1004), int: 1, unsigned short: 2, default: 3) == 1, "ctzs type");
_Static_assert(-__builtin_clzs((unsigned short)1) < 0, "clzs signed int");
_Static_assert(-__builtin_ctzs((unsigned short)2) < 0, "ctzs signed int");

// Constant expressions with nonzero 16-bit operands and non-promoting narrow conversions.
_Static_assert(__builtin_clzs((unsigned short)0x1004) == 3, "clzs 0x1004");
_Static_assert(__builtin_ctzs((unsigned short)0x1004) == 2, "ctzs 0x1004");
_Static_assert(__builtin_clzs((unsigned short)0x0001) == 15, "clzs 1");
_Static_assert(__builtin_ctzs((unsigned short)0x0001) == 0, "ctzs 1");
_Static_assert(__builtin_clzs((unsigned short)0x8000) == 0, "clzs 0x8000");
_Static_assert(__builtin_ctzs((unsigned short)0x8000) == 15, "ctzs 0x8000");
_Static_assert(__builtin_clzs((unsigned short)0x0100) == 7, "clzs 0x0100");
_Static_assert(__builtin_ctzs((unsigned short)0x0100) == 8, "ctzs 0x0100");
_Static_assert(__builtin_clzs((unsigned short)0x00f0) == 8, "clzs 0x00f0");
_Static_assert(__builtin_ctzs((unsigned short)0x00f0) == 4, "ctzs 0x00f0");
_Static_assert(__builtin_clzs((unsigned short)0xffff) == 0, "clzs 0xffff");
_Static_assert(__builtin_ctzs((unsigned short)0xffff) == 0, "ctzs 0xffff");

// High bits above bit 15 are truncated to unsigned short before counting.
_Static_assert(__builtin_clzs(0x00010004u) == 13, "clzs truncates uint");
_Static_assert(__builtin_ctzs(0x00010004u) == 2, "ctzs truncates uint");
_Static_assert(__builtin_clzs(0x80000001u) == 15, "clzs truncates msb uint");
_Static_assert(__builtin_ctzs(0x00010080u) == 7, "ctzs truncates uint 0x80");
_Static_assert(__builtin_clzs(-1) == 0, "clzs -1");
_Static_assert(__builtin_ctzs(-1) == 0, "ctzs -1");
_Static_assert(__builtin_clzs((short)-32768) == 0, "clzs SHRT_MIN");
_Static_assert(__builtin_ctzs((short)-32768) == 15, "ctzs SHRT_MIN");
_Static_assert(__builtin_clzs((signed char)-128) == 0, "clzs SCHAR_MIN sign-extends to 0xff80");
_Static_assert(__builtin_ctzs((signed char)-128) == 7, "ctzs SCHAR_MIN");
_Static_assert(__builtin_clzs((unsigned char)0x08) == 12, "clzs uchar");
_Static_assert(__builtin_ctzs((unsigned char)0x08) == 3, "ctzs uchar");
_Static_assert(__builtin_clzs((_Bool)1) == 15, "clzs bool");
_Static_assert(__builtin_ctzs((_Bool)1) == 0, "ctzs bool");
_Static_assert(__builtin_clzs(0x123456789abc0080ull) == 8, "clzs ull narrow");
_Static_assert(__builtin_ctzs(0x123456789abc0080ull) == 7, "ctzs ull narrow");
_Static_assert(__builtin_clzs((unsigned short)16.9) == 11, "clzs cast double");
_Static_assert(__builtin_ctzs((unsigned short)16.9) == 4, "ctzs cast double");
_Static_assert(__builtin_clzs(16.9) == 11, "clzs implicit double");
_Static_assert(__builtin_ctzs(16.9) == 4, "ctzs implicit double");
_Static_assert(__builtin_constant_p(__builtin_clzs((unsigned short)0x1004)) == 1, "constant_p clzs");
_Static_assert(__builtin_constant_p(__builtin_ctzs((unsigned short)0x1004)) == 1, "constant_p ctzs");
_Static_assert(__builtin_choose_expr(__builtin_clzs((unsigned short)0x1004) == 3, 11, 22) == 11, "choose clzs");
_Static_assert(__builtin_choose_expr(__builtin_ctzs((unsigned short)0x1004) == 2, 33, 44) == 33, "choose ctzs");

// Wider forms stay intact and distinct from 16-bit forms.
_Static_assert(__builtin_clz(0x00010004u) == 15, "clz 32-bit");
_Static_assert(__builtin_ctz(0x00010004u) == 2, "ctz 32-bit");
_Static_assert(__builtin_clzl(0x00010004ul) == 47, "clzl 64-bit");
_Static_assert(__builtin_ctzl(0x00010004ul) == 2, "ctzl 64-bit");
_Static_assert(__builtin_clzll(0x00010004ull) == 47, "clzll 64-bit");
_Static_assert(__builtin_ctzll(0x00010004ull) == 2, "ctzll 64-bit");

enum ScEnum
{
    SC_E_CLZS = __builtin_clzs((unsigned short)0x0200),
    SC_E_CTZS = __builtin_ctzs((unsigned short)0x0200),
};
_Static_assert(SC_E_CLZS == 6 && SC_E_CTZS == 9, "enum constants");

struct ScBits
{
    unsigned w : __builtin_ctzs((unsigned short)0x0020);
    int s : 7;
    unsigned u : 9;
};
_Static_assert(sizeof(struct ScBits) >= 4, "bitfield width constant");

struct ScAligned
{
    _Alignas(__builtin_ctzs((unsigned short)0x0100)) int v;
};
_Static_assert(_Alignof(struct ScAligned) == 8, "alignas constant");
static struct ScAligned sc_aligned_var = { __builtin_clzs((unsigned short)0x0008) };

int sc_global_arr[__builtin_clzs((unsigned short)0x0080)];
_Static_assert(sizeof(sc_global_arr) == 8u * sizeof(int), "array bound constant");

const unsigned char sc_type_witness[4] = {
    97,
    (unsigned char)sizeof(__builtin_clzs((unsigned short)0x1004)),
    (unsigned char)_Generic(__builtin_clzs((unsigned short)0x1004), int: 1, unsigned short: 2, default: 3),
    98,
};

const unsigned char sc_type_witness_ctz[4] = {
    97,
    (unsigned char)sizeof(__builtin_ctzs((unsigned short)0x1004)),
    (unsigned char)_Generic(__builtin_ctzs((unsigned short)0x1004), int: 1, unsigned short: 2, default: 3),
    98,
};

int sc_global_init_clzs = __builtin_clzs(0x00010004u);
int sc_global_init_ctzs = __builtin_ctzs(0x00010080u);

// Isolated lowering targets for disassembly inspection across x86-64 profiles.
int sc_leading(unsigned short x)
{
    return __builtin_clzs(x);
}

int sc_trailing(unsigned short x)
{
    return __builtin_ctzs(x);
}

// Single volatile load checks.
int sc_vol_clzs(volatile unsigned short* p)
{
    return __builtin_clzs(*p);
}

int sc_vol_ctzs(volatile unsigned short* p)
{
    return __builtin_ctzs(*p);
}

int sc_vol_clzl(volatile unsigned long* p)
{
    return __builtin_clzl(*p);
}

int sc_vol_ctzl(volatile unsigned long* p)
{
    return __builtin_ctzl(*p);
}

// Single evaluation checks (side-effect counter and volatile post-incrementing subscript).
int sc_eval_count = 0;

static unsigned int sc_bump_u32(unsigned int x)
{
    sc_eval_count += 1;
    return x;
}

static unsigned short sc_uneval_bump(void)
{
    sc_eval_count += 100;
    return 1u;
}

int sc_single_eval(void)
{
    sc_eval_count = 0;
    const int s1 = (int)sizeof(__builtin_clzs(sc_uneval_bump()));
    const int s2 = (int)sizeof(__builtin_ctzs(sc_uneval_bump()));
    const int g1 = _Generic(__builtin_clzs(sc_uneval_bump()), int: 1, unsigned short: 2, default: 3);
    const int g2 = _Generic(__builtin_ctzs(sc_uneval_bump()), int: 1, unsigned short: 2, default: 3);
    const int a = __builtin_clzs(sc_bump_u32(0x00030008u));
    const int b = __builtin_ctzs(sc_bump_u32(0x00030040u));
    if (s1 != (int)sizeof(int) || s2 != (int)sizeof(int) || g1 != 1 || g2 != 1)
    {
        return -1;
    }
    if (a != 12 || b != 6 || sc_eval_count != 2)
    {
        return -2;
    }

    static volatile unsigned short values[6] = { 0x1004u, 1u, 0x8000u, 0x0100u, 0x00f0u, 0xffffu };
    static const int expect_clz[6] = { 3, 15, 0, 7, 8, 0 };
    static const int expect_ctz[6] = { 2, 0, 15, 8, 4, 0 };
    int i = 0;
    while (i < 6)
    {
        const int c = __builtin_clzs(values[i++]);
        if (c != expect_clz[i - 1])
        {
            return 10 + i;
        }
    }
    if (i != 6)
    {
        return 19;
    }
    i = 0;
    while (i < 6)
    {
        const int c = __builtin_ctzs(values[i++]);
        if (c != expect_ctz[i - 1])
        {
            return 20 + i;
        }
    }
    if (i != 6)
    {
        return 29;
    }
    return 0;
}

__extension__ typedef __int128 ScI128;
__extension__ typedef unsigned __int128 ScU128;

// Narrow non-promoting runtime conversions across arithmetic types and bitfields (all nonzero after conversion).
void sc_conversions(
    signed char sc,
    unsigned char uc,
    short sh,
    unsigned short us,
    int si,
    unsigned int ui,
    long sl,
    unsigned long ul,
    long long sll,
    unsigned long long ull,
    _Bool b,
    float f,
    double d,
    long double ld,
    ScI128 s128,
    ScU128 u128,
    struct ScBits bf,
    int* out_clz,
    int* out_ctz)
{
    out_clz[0] = __builtin_clzs(sc);
    out_ctz[0] = __builtin_ctzs(sc);
    out_clz[1] = __builtin_clzs(uc);
    out_ctz[1] = __builtin_ctzs(uc);
    out_clz[2] = __builtin_clzs(sh);
    out_ctz[2] = __builtin_ctzs(sh);
    out_clz[3] = __builtin_clzs(us);
    out_ctz[3] = __builtin_ctzs(us);
    out_clz[4] = __builtin_clzs(si);
    out_ctz[4] = __builtin_ctzs(si);
    out_clz[5] = __builtin_clzs(ui);
    out_ctz[5] = __builtin_ctzs(ui);
    out_clz[6] = __builtin_clzs(sl);
    out_ctz[6] = __builtin_ctzs(sl);
    out_clz[7] = __builtin_clzs(ul);
    out_ctz[7] = __builtin_ctzs(ul);
    out_clz[8] = __builtin_clzs(sll);
    out_ctz[8] = __builtin_ctzs(sll);
    out_clz[9] = __builtin_clzs(ull);
    out_ctz[9] = __builtin_ctzs(ull);
    out_clz[10] = __builtin_clzs(b);
    out_ctz[10] = __builtin_ctzs(b);
    out_clz[11] = __builtin_clzs(f);
    out_ctz[11] = __builtin_ctzs(f);
    out_clz[12] = __builtin_clzs(d);
    out_ctz[12] = __builtin_ctzs(d);
    out_clz[13] = __builtin_clzs(ld);
    out_ctz[13] = __builtin_ctzs(ld);
    out_clz[14] = __builtin_clzs(s128);
    out_ctz[14] = __builtin_ctzs(s128);
    out_clz[15] = __builtin_clzs(u128);
    out_ctz[15] = __builtin_ctzs(u128);
    out_clz[16] = __builtin_clzs(bf.s);
    out_ctz[16] = __builtin_ctzs(bf.s);
    out_clz[17] = __builtin_clzs(bf.u);
    out_ctz[17] = __builtin_ctzs(bf.u);
}

// Switch cases using constant short-count values plus runtime __typeof__.
int sc_switch_and_deduce(unsigned short x)
{
    __typeof__(__builtin_clzs(x)) l = __builtin_clzs(x);
    __typeof__(__builtin_ctzs(x)) t = __builtin_ctzs(x);
    int tag = 0;
    switch (l)
    {
        case __builtin_clzs((unsigned short)0x8000): tag = 100; break;
        case __builtin_clzs((unsigned short)0x1004): tag = 200; break;
        case __builtin_clzs((unsigned short)0x0001): tag = 300; break;
        default: tag = 400; break;
    }
    return tag + l * 10 + t + sc_aligned_var.v;
}

// High register pressure and flag preservation around 16-bit scans.
unsigned int sc_crowd(unsigned int a, unsigned int b)
{
    unsigned int r0 = (unsigned int)__builtin_clzs((unsigned short)(a | 1u)) + b;
    unsigned int r1 = (unsigned int)__builtin_ctzs((unsigned short)(b | 0x8000u)) ^ a;
    unsigned int r2 = (unsigned int)__builtin_clzs((a ^ b) | 0x0004u) + r0;
    unsigned int r3 = (unsigned int)__builtin_ctzs((a + b) | 0x0010u) ^ r1;
    unsigned int r4 = (unsigned int)__builtin_clzs((a - b) | 0x0100u) + r2;
    unsigned int r5 = (unsigned int)__builtin_ctzs((~a) | 0x0400u) ^ r3;
    unsigned int r6 = (unsigned int)__builtin_clzs((~b) | 0x2000u) + r4;
    unsigned int r7 = (unsigned int)__builtin_ctzs((a * 3u) | 0x0002u) ^ r5;
    const int less = a < b;
    const int c = __builtin_clzs((unsigned short)(a | 0x0020u));
    const int d = __builtin_ctzs((unsigned short)(b | 0x0040u));
    const unsigned int pick = (unsigned int)(less ? c - d : d - c);
    return (r0 ^ r1 * 3u ^ r2 * 5u ^ r3 * 7u) + (r4 ^ r5 * 11u ^ r6 * 13u ^ r7 * 17u) + pick;
}

// Preserve wider forms alongside 16-bit forms.
void sc_wider(unsigned int u32, unsigned long u64, unsigned long long ull, int* out)
{
    out[0] = __builtin_clzs(u32);
    out[1] = __builtin_ctzs(u32);
    out[2] = __builtin_clz(u32);
    out[3] = __builtin_ctz(u32);
    out[4] = __builtin_clzl(u64);
    out[5] = __builtin_ctzl(u64);
    out[6] = __builtin_clzll(ull);
    out[7] = __builtin_ctzll(ull);
}
