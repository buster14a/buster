// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Each builtin has its result's type where nothing evaluates it (#6341), and a shuffle has any number of lanes (#6083).
// builtin_types_main.c prints the types and what the shuffles give.
#include "builtin_types.h"

#define VECTOR(name, lane, size) typedef lane name __attribute__((vector_size(size)))
VECTOR(I4, int, 16);
VECTOR(L2, long long, 16);
VECTOR(B16, char, 16);
VECTOR(L4, long long, 32);
VECTOR(B32, char, 32);
VECTOR(B64, char, 64);
VECTOR(B128, char, 128);
VECTOR(X2, __int128, 32);

// The type of an expression that isn't evaluated, by _Generic, sizeof, __typeof__ and __auto_type.
#define KIND(e)                                                                                                                 \
    _Generic((e), char: 1, short: 2, unsigned short: 3, int: 4, unsigned: 5, long: 6, unsigned long: 7, long long: 8,           \
        unsigned long long: 9, float: 10, double: 11, long double: 12, _Complex float: 13, _Complex long double: 14, void*: 15, \
        I4: 16, L2: 17, B16: 18, L4: 19, B64: 20, B32: 21, default: 99)
#define TYPED(e) { #e, KIND(e), sizeof(e), sizeof(__typeof__(e)[3]), _Alignof(__typeof__(e)) }
#define UNEVALUATED (*(bt_evaluated++, &bt_int))
int bt_evaluated;
int bt_int = 1;
static struct
{
    unsigned a : 3;
    char c;
} bits;
static I4 i4;
static L2 l2;
static B16 b16;
static B32 b32;
static L4 l4;
static B64 b64;
static X2 x2;
static float f;
static long double ld;
const BtTyped bt_typed[] = {
    TYPED(__builtin_popcount(UNEVALUATED)),
    TYPED(__builtin_popcountl(1.5)),
    TYPED(__builtin_popcountll(__builtin_popcountl(1))),
    TYPED(__builtin_popcount(1) + 1L),
    TYPED((char)__builtin_popcount(1)),
    TYPED(__builtin_parityl(UNEVALUATED)),
    TYPED(__builtin_clzl(3)),
    TYPED(__builtin_ctzl(1.5)),
    TYPED(__builtin_ffsll(0)),
    TYPED(-__builtin_rotateleft32(1, 1)),
    TYPED(bt_int ? __builtin_rotateleft32(1, 1) : 1),
    TYPED(__builtin_rotateleft64(1, 1)),
    TYPED(__builtin_rotateright32(1, 1)),
    TYPED(__builtin_rotateright64(1, 1)),
    TYPED(__builtin_clz(1)),
    TYPED(__builtin_bswap16(1)),
    TYPED(__builtin_bswap64(1)),
    TYPED(__builtin_expect(1, 1)),
    TYPED(__builtin_floor(f)),
    TYPED(__builtin_inff()),
    TYPED(__builtin_inf()),
    TYPED(__builtin_infl()),
    TYPED(__builtin_huge_valf()),
    TYPED(__builtin_huge_val()),
    TYPED(__builtin_huge_vall()),
    TYPED(__builtin_nanf("")),
    TYPED(__builtin_nanf("0x123")),
    TYPED(__builtin_nan("")),
    TYPED(__builtin_nan("0x123")),
    TYPED(__builtin_nanl("")),
    TYPED(__builtin_nanl("0x123")),
    TYPED(__builtin_nan(0)),
    TYPED(__builtin_nan((void*)0)),
    TYPED(-__builtin_nanl("0x5")),
    TYPED(__builtin_signbitf(f)),
    TYPED(__builtin_complex(f, f)),
    TYPED(__builtin_complex(ld, ld)),
    TYPED(__builtin_nondeterministic_value(f)),
    TYPED(__builtin_nondeterministic_value(b16)),
    TYPED(__builtin_nondeterministic_value(bits.c)),
    TYPED(__builtin_nondeterministic_value(__builtin_shufflevector(i4, i4, 0, 1, 2, 3))[1]),
    TYPED(__builtin_ia32_xgetbv(0)),
    TYPED(__builtin_ia32_bzhi_si(1, 1)),
    TYPED(__builtin_ia32_bzhi_di(1, 1)),
    TYPED(__builtin_ia32_tzcnt_u32(1)),
    TYPED(__builtin_ia32_tzcnt_u64(1)),
    TYPED(__builtin_ia32_kmovq(1)),
    TYPED(__builtin_ia32_kortestzdi(1, 1)),
    TYPED(__builtin_ia32_pmovmskb128(b16)),
    TYPED(__builtin_ia32_pmovmskb256(b32)),
    TYPED(__builtin_ia32_ptestz256(l4, l4)),
    TYPED(__builtin_ia32_pshufd(i4, 1)),
    TYPED(__builtin_ia32_pshufd(l2, 1)),
    TYPED(__builtin_ia32_pshufd(l2, 1)[0]),
    TYPED(__builtin_ia32_palignr128(b16, b16, 1)),
    TYPED(__builtin_ia32_pshufb128(b16, b16)),
    TYPED(__builtin_ia32_pmuludq128(i4, i4)),
    TYPED(__builtin_ia32_psllqi128(l2, 1)),
    TYPED(__builtin_ia32_psrlqi128(l2, 1)),
    TYPED(__builtin_ia32_sha1msg1(i4, i4)),
    TYPED(__builtin_ia32_sha1msg2(i4, i4)),
    TYPED(__builtin_ia32_sha1nexte(i4, i4)),
    TYPED(__builtin_ia32_sha1rnds4(i4, i4, 1)),
    TYPED(__builtin_ia32_sha256msg1(i4, i4)),
    TYPED(__builtin_ia32_sha256msg2(i4, i4)),
    TYPED(__builtin_ia32_sha256rnds2(i4, i4, i4)),
    TYPED(__builtin_ia32_insert128i256(l4, l2, 1)),
    TYPED(__builtin_ia32_ucmpb512_mask(b64, b64, 1, 1)),
    TYPED(__builtin_ia32_vpermi2varqi512(b64, b64, b64)),
    TYPED(__builtin_ia32_selectb_512(1, b64, b64)),
    TYPED(__builtin_ia32_loaddquqi512_mask((const B64*)&b64, b64, 1)),
    TYPED(__builtin_shufflevector(l2, l2, 0, 1)),
    TYPED(__builtin_shufflevector(l2, l2, 0, 1, 2, 3)),
    TYPED(__builtin_shufflevector((i4), i4 + i4, 0, 1, 2, 3)),
    TYPED(__builtin_shufflevector(i4, i4, 0, 1)[1]),
    TYPED(__builtin_shufflevector(__builtin_shufflevector(b16, b16, 0, 1, 2, 3, 4, 5, 6, 7), __builtin_shufflevector(b16, b16, 0, 1, 2, 3, 4, 5, 6, 7), 0, 1, 2, 3)),
    TYPED(__builtin_shufflevector(x2, x2, 0)),
    { 0, 0, 0, 0, 0 },
};

long long bt_deduced(int x, const int* p)
{
    __auto_type n = __builtin_popcountll(x);
    __auto_type r = __builtin_rotateleft64(x, 60);
    __auto_type v = __builtin_shufflevector(*(const I4*)p, *(const I4*)p, 7, 0, 5, 2);
    struct
    {
        long a;
        I4 b;
    } s = { __builtin_rotateright32(x, 4), __builtin_ia32_pshufd(v, 0x1b) };
    const L2 wide = *(const L2*)p;
    const unsigned long long lanes = (unsigned)v[0] * 3u + (unsigned)v[3] + (unsigned)s.b[1] * 7u + (unsigned)__builtin_ia32_pshufd(wide, 1)[0];
    return (long long)((unsigned long long)n * 1000u + (r >> 3) + (unsigned long long)s.a + lanes);
}

#define TO_7(n) n, n + 1, n + 2, n + 3, n + 4, n + 5, n + 6
#define TO_8(n) TO_7(n), n + 7
#define TO_31(n) TO_8(n), TO_8(n + 8), TO_8(n + 16), TO_7(n + 24)
#define TO_32(n) TO_31(n), n + 31
#define PAIRS(n) n, n + 64, n + 1, n + 65, n + 2, n + 66, n + 3, n + 67, n + 4, n + 68, n + 5, n + 69, n + 6, n + 70, n + 7, n + 71

// The shuffle of _mm512_unpacklo_epi8, whose lanes and vectors are 66 arguments, and shuffles to as many as 128 lanes.
void bt_shuffles(const B64* a, const B64* b, char* out)
{
    *(B64*)out = __builtin_shufflevector(*a, *b, PAIRS(0), PAIRS(16), PAIRS(32), PAIRS(48));
    *(B64*)(out + 256) = __builtin_shufflevector(*a, *b, 0, (1 ? 127 : 0), 'a', 3, 3, 3, 3, 3, TO_8(8), TO_8(100), TO_8(40), TO_32(20));
    *(X2*)(out + 320) = __builtin_shufflevector(*(const X2*)a, *(const X2*)b, 3, 0);
}

void bt_odd_shuffles(const B64* a, const B64* b, char* out)
{
    __auto_type less = __builtin_shufflevector(*a, *b, TO_32(64), TO_31(32));
    for (int i = 0; i < 63; i += 1)
    {
        out[64 + i] = less[i];
    }
    __auto_type most = __builtin_shufflevector(*a, *b, TO_32(96), TO_32(64), TO_32(32), TO_32(0));
    for (int i = 0; i < 128; i += 1)
    {
        out[128 + i] = most[i];
    }
    out[352] = (char)sizeof(__builtin_shufflevector(*a, *b, TO_32(0), TO_32(0), TO_32(0), TO_32(0)));
}
