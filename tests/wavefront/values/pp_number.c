// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Preprocessing numbers that go on behind an exponent's sign (C17 6.4.8, #5913): `0x1e+1` is one token whatever its radix, so
// `#` spells it whole, `##` joins it whole and an unused argument drops it whole. The lexer makes a token of each word, dot and
// sign, which are joined later. At every tile target from 16 to 80 a tile ends inside the numbers here. pp_number_main.c
// prints every object.

#define T(x) #x
#define X(x) T(x)
#define V(...) #__VA_ARGS__
#define D(x) 1
#define J(a, b) a##b
#define XJ(a, b) J(a, b)
#define E e
#define P +

const char* const pn_text[] = {
    T(0x1e+1), T(0xE+1), T(0X1E-1), T(0x1e+), T(0x1e+x), T(0x1e+0x2), T(0x1e+1.5), T(0x1e+.5), T(0x1e+x.5), T(0x1e+x.5e+3),
    T(0x1e+e+1), T(0x1e+1+1), T(0x1e+1e+1), T(0x1e+...5), T(0x1e+1..2), T(0x1e+a.b.c.d), T(0x1e+.e+.e+.e+.e+.e+.e+.e+.e+.e),
    T(1e+x), T(1e-5x), T(1e+5e+5), T(1e+5.5), T(1e+5e+x.5e-y), T(1p+1), T(1ue+1), T(0b1e+1), T(12_e+_e-_p+_), T(1.5e+x),
    T(.5e-x), T(.5e-x.y), T(1.e+x), T(0x1p+1p+1), T(0x.1p-1p-1f), T(0x1e+if), T(0x1e+E), T(0x1e+__LINE__), T(0x1e+__COUNTER__),
    // The sign may be the first byte of an operator.
    T(0x1e++1), T(0x1e--1), T(0x1e+=1), T(0x1e-=1), T(0x1e->x), T(0x1e+++1), T(0x1e-->x), T(1.5e++x), T(1e+=1), T(0x1e+ +1),
    // No part of a number.
    T(0x1e +1), T(0x1e/**/+1), T(0x1e+ 1), T(0x1f+1), T(0x1e*1), T(a1e+1), T(e+1), T(x.e+1), T(x.e+1.5), T(_1e+1), T(E+1), T(0x1e(+1)),
    // Between other tokens.
    T((0x1e+1)), V(0x1e+1,), T(0x1e+1 0x1e-1), T([0x1e+1][1]), T(-0x1e+1), T(- 0x1e+1), T(+0x1e+1+), T(x 0x1e+1 y), T(1 0x1e+1),
    T(0x1e+1;0x1e+x;0x1e+1), T("s"0x1e+1"s"), T('c'0x1e+1 'c'), T(0x1e+1/**/0x1e+1), T({0x1e+1}),
    // A letter in front of a quote belongs to the number that reaches it, and is no prefix.
    T(1e+L"a"), T(1e+U'a'), T(1.L"a"), T(1.L'a'), T(1.5e-u8"a"), T(0x1e+u"a"), T(1..L"a"), T(1.x.L"a"), T(1L"a"), T(1e+x.L"a"), T(.5.L"a"), T(1...L"a"), T(5e+u8'b'),
    T(x.L"a"), T(x1e+L"a"), T(1e +L"a"), T(...L"a"), T(x.5+L"a"), T(1e+ L"a"),
    // A splice joins one, and the token behind it keeps its place.
    T(0x1e\
+1), T(0x1e+\
1), T(0x\
1e+x.\
5), T(0x1e+1 \
0x1e+1),
};
const unsigned pn_text_count = sizeof pn_text / sizeof *pn_text;

#define B1 0x1e+1
#define B2(x) x 0x1e+x x+0x1e+1+x
const char* const pn_body[] = {
    X(B1), X(B2(3)), X(B2(0x1e+1)), X(XJ(0x1e+, 1)), X(XJ(0x1e, 2)), X(XJ(0x1e+1, e)), X(XJ(1, e+1)), V(0x1e+1, 0x1e+x), V(0x1e+1,0x1e+x),
};
const unsigned pn_body_count = sizeof pn_body / sizeof *pn_body;

// Dropped, so valid code.
int pn_dropped[] = {
    D(0x1e+1), D(0x1e+x.5), D(0x1e+__LINE__), D(0x1e++1), D(1e+5e+5), D(D(0x1e+1)), D(1.5e+x), D(0x1e->x), D((0x1e+1, 0x1e+1)),
};
int pn_line = __LINE__; // the line counters behind a dropped __LINE__ keep theirs
#if 0
int lost = 0x1e+1;
#define LOST 0x1e+x.5
#endif
#pragma whatever 0x1e+1

// Valid constants with the same letters, alone and in runs of the lengths that are read together.
int pn_valid[] = {
    0x1e +1, 0x1e + 1, 0x1f+1, 0x1d-1, 0xe *1, 0x1e/**/+1, 0x1d+1,
};
int pn_hex4[] = {
    0x1e, 0x1f+0x10, 0x20-0x1d, 0x1e, 0x1e, 0x1e, 0x1e +0x01, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1f+0x01, 0x1e,
    0xfe,0x0e,0xee,0x1e,0x2e,0x3e,0x4e,0x5e,0x6e,0x7e,0x8e,0x9e,0xae,0xbe,0xce,0xde,0xfe,0x0e,0xee,0x1f-0x1e,0x2e,0x3e,0x4e,0x5e,0x6e,0x7e,0x8e,0x9e,0xae,0xbe,0xce,0xde,
};
double pn_float[] = {
    1e+1, 1e-1, 1e+1+1, 1e-1-1, 1.e+1, .5e-1, 1.5e+1+1, 0x1p+1, 0x1p-1+1, 0x1ep+1, 0x1ep+1+1, 0x1.ep+1, 12e+3f, 1E+2L, 0x1P-3F, 1e+01-1e-01, 5e-3*5e+3,
};
