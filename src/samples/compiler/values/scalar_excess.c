// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Braced scalars that hold excess values (#5422): `{2, 3}` or `{2, 3, 4}` for one scalar breaks C17 6.7.9p2's
// constraint, and clang keeps the first value, discards the rest with a warning and goes on with the next subobject.
// Each function gives the size and bytes of such objects: globals, static locals and locals, in 1-D and 2-D arrays,
// struct members and bit-fields, unsized arrays, among elided braces, with nested braces, strings, floating values
// and expressions among the discarded values, and runs long enough for the lexer to pack them. A braced scalar's
// first value can be braced again, at several levels and in lone scalars too: clang keeps the innermost first value
// (#5494). Braced arrays drop their excess values instead of storing them past their ends, which is over the next member
// if the array is inside an object: locals since #5501, and static objects since #6423.

#include <stdint.h>

typedef struct SeRec
{
    int32_t a;
    int32_t b;
    int16_t c;
    int16_t d;
} SeRec;

typedef struct SeArr
{
    int32_t x[3];
    int32_t y;
} SeArr;

typedef struct SeBits
{
    uint32_t a : 3;
    uint32_t b : 5;
    int32_t c;
} SeBits;

static uint64_t se_hash(const void* p, uint64_t n)
{
    const uint8_t* b = (const uint8_t*)p;
    uint64_t h = 1469598103934665603ull;
    for (uint64_t i = 0u; i < n; i += 1u)
    {
        h = (h ^ b[i]) * 1099511628211ull;
    }
    return h;
}

#define SE_PUT(obj) (out[n] = sizeof(obj), out[n + 1u] = se_hash(&(obj), sizeof(obj)), n += 2u)

int32_t se_g2d[5][3] = { 1, { 2, 3 }, 4, 5, 6, 7 };
int32_t se_g1d[4] = { { 1, 2 }, 3, 4 };
int32_t se_g3[5] = { { 1, 2, 3 }, 4, { 5, 6, 7 }, 8 };
int32_t se_g2d3[3][2] = { { { 1, 2, 3 }, 4 }, 5, { 6, 7 }, { { 8, 9 }, { 10, 11, 12 } } };
SeRec se_grec = { { 1, 2 }, 3, { 4, 5, 6 }, 7 };
SeRec se_grecs[3] = { { 1, 2, 3, 4 }, { { 5, 6 }, 7, 8, 9 }, 10, { 11, 12 } };
SeArr se_garr = { { { 1, 2 }, 3, 4 }, 5 };
SeArr se_garr_elided[2] = { { 1, 2, 3 }, 4, { 5, 6 }, 7, 8, 9 };
SeBits se_gbits = { { 1, 2 }, { 3, 4, 5 }, 6 };
int32_t se_gnested[3] = { { 1, { 2, 3 } }, 4, 5 };
int32_t se_gnested2[3] = { { 1, { 2, { 3 } }, 9 }, 4, 5 };
int32_t se_gexpr[3] = { { 1 + 1, 2 * 3, sizeof(int) }, { 7, -8 }, 10 };
char se_gchar[4] = { { 'a', 'b' }, 'c', { 'd', 'e', 'f' } };
double se_gdbl[3] = { { 1.5, 2.5 }, 3.5, { 4.5, 5.5, 6.5 } };
const char* se_gstr[3] = { { "x", "y" }, "z", 0 };
int32_t se_gpacked[4] = { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 }, 21, 22 };
uint8_t se_gpacked8[4] = { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24 }, 31, 32, 33 };
int32_t se_gunsized[] = { { 1, 2 }, 3, { 4, 5, 6 } };
SeRec se_gunsized_rec[] = { { { 1, 2 }, 3, 4, 5 }, 6, { 7, 8, 9 } };
int32_t se_gdes[4] = { [1] = { 1, 2 }, 3, [0] = { 4, 5, 6 } };
int32_t se_gbb = { { 5, 6 }, 7 };
int32_t se_gbb1 = { { 5 }, 7 };
int32_t se_gbb3 = { { { 5, 6 }, 7 }, 8 };
int32_t se_gbbarr[3] = { 4, { { 5, 6 }, 7 }, 8 };
int32_t se_gbbarr3[3] = { 4, { { { 5 }, 6 }, 7 }, 8 };
SeRec se_gbbrec = { 1, { { 2, 3 }, 4 }, 5, 6 };
double se_gbbdbl = { { 1.5, 2.5 }, 3.5 };
char se_gbbchar[2] = { { { 'x', 'y' } }, 'z' };
int32_t se_gbbdes[3] = { [1] = { { 5, 6 }, 7 }, 8 };

typedef struct SeInner
{
    int32_t a[2];
    int32_t b;
    int32_t c;
} SeInner;

typedef struct SeText
{
    char n[4];
    char m[4];
    int32_t k;
} SeText;

typedef struct SePtrs
{
    const char* p[1];
    const char* q;
} SePtrs;

typedef struct SeRecIn
{
    SeRec x[1];
    SeRec y;
} SeRecIn;

SeInner se_ginner = { { 1, 2, 3 } };
SeInner se_ginner2 = { { 1, 2, 3, 4 }, 5 };
SeInner se_ginners[2] = { { { 1, 2, 3, 4, 5, 6 } } };
SeInner se_ginnerdes = { .c = 9, .a = { 1, 2, 3, 4 } };
SeText se_gtext = { { 'a', 'b', 'c', 'd', 'e' } };
SeText se_gtextdes = { .m = "xyz", .n = { 'a', 'b', 'c', 'd', 'e', 'f' } };
SePtrs se_gptrs = { { "a", "b" } };
SeRecIn se_grecin = { { { 1, 2 }, { 3, 4 }, 5 } };
int32_t se_grows[3][2] = { [0] = { 1, 2, 3, 4, 5 } };
int32_t se_growsback[2][2] = { [1] = { 7 }, [0] = { 1, 2, 3 } };
int32_t se_glong[2][4] = { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24 } };

uint32_t se_globals(uint64_t* out)
{
    uint32_t n = 0u;
    SE_PUT(se_ginner);
    SE_PUT(se_ginner2);
    SE_PUT(se_ginners);
    SE_PUT(se_ginnerdes);
    SE_PUT(se_gtext);
    SE_PUT(se_gtextdes);
    out[n] = (uint64_t)(se_gptrs.p[0][0] + (se_gptrs.q == 0));
    n += 1u;
    SE_PUT(se_grecin);
    SE_PUT(se_grows);
    SE_PUT(se_growsback);
    SE_PUT(se_glong);
    SE_PUT(se_g2d);
    SE_PUT(se_g1d);
    SE_PUT(se_g3);
    SE_PUT(se_g2d3);
    SE_PUT(se_grec);
    SE_PUT(se_grecs);
    SE_PUT(se_garr);
    SE_PUT(se_garr_elided);
    SE_PUT(se_gbits);
    SE_PUT(se_gnested);
    SE_PUT(se_gnested2);
    SE_PUT(se_gexpr);
    SE_PUT(se_gchar);
    SE_PUT(se_gdbl);
    out[n] = (uint64_t)(se_gstr[0][0] * 65536 + se_gstr[1][0] * 256 + (se_gstr[2] == 0));
    n += 1u;
    SE_PUT(se_gpacked);
    SE_PUT(se_gpacked8);
    SE_PUT(se_gunsized);
    SE_PUT(se_gunsized_rec);
    SE_PUT(se_gdes);
    SE_PUT(se_gbb);
    SE_PUT(se_gbb1);
    SE_PUT(se_gbb3);
    SE_PUT(se_gbbarr);
    SE_PUT(se_gbbarr3);
    SE_PUT(se_gbbrec);
    SE_PUT(se_gbbdbl);
    SE_PUT(se_gbbchar);
    SE_PUT(se_gbbdes);
    return n;
}

uint32_t se_static_locals(uint64_t* out)
{
    static int32_t l2d[5][3] = { 1, { 2, 3 }, 4, 5, 6, 7 };
    static int32_t l1d[4] = { { 1, 2 }, 3, 4 };
    static SeRec lrecs[3] = { { 1, 2, 3, 4 }, { { 5, 6 }, 7, 8, 9 }, 10, { 11, 12 } };
    static SeArr larr = { { { 1, 2 }, 3, 4 }, 5 };
    static int32_t lunsized[] = { { 1, 2 }, 3, { 4, 5, 6 } };
    static int32_t lbb = { { 5, 6 }, 7 };
    static int32_t lbbarr[3] = { 4, { { 5, 6 }, 7 }, 8 };
    static SeInner linner = { { 1, 2, 3 } };
    static SeRecIn lrecin = { { { 1, 2 }, { 3, 4 } } };
    static int32_t lrows[2][2] = { { 1, 2, 3 } };
    uint32_t n = 0u;
    SE_PUT(linner);
    SE_PUT(lrecin);
    SE_PUT(lrows);
    SE_PUT(l2d);
    SE_PUT(l1d);
    SE_PUT(lrecs);
    SE_PUT(larr);
    SE_PUT(lunsized);
    SE_PUT(lbb);
    SE_PUT(lbbarr);
    return n;
}

uint32_t se_locals(int32_t s, uint64_t* out)
{
    int32_t l2d[5][3] = { s, { s + 1, s + 2 }, s + 3, s + 4, s + 5, s + 6 };
    int32_t l1d[4] = { { s, s + 1 }, s + 2, s + 3 };
    int32_t l3[5] = { { s, s + 1, s + 2 }, s + 3, { s + 4, s + 5, s + 6 }, s + 7 };
    int32_t l2d3[3][2] = { { { s, 2, 3 }, 4 }, s + 5, { 6, 7 }, { { s + 8, 9 }, { s + 10, 11, 12 } } };
    SeRec lrec = { { s, 2 }, 3, { s + 4, 5, 6 }, 7 };
    SeRec lrecs[3] = { { s, 2, 3, 4 }, { { s + 5, 6 }, 7, 8, 9 }, s + 10, { s + 11, 12 } };
    SeArr larr = { { { s, 2 }, s + 3, 4 }, s + 5 };
    SeArr larr_elided[2] = { { s, 2, 3 }, 4, { s + 5, 6 }, 7, 8, s + 9 };
    SeBits lbits = { { s & 7, 2 }, { (s + 3) & 31, 4, 5 }, s + 6 };
    int32_t lnested[3] = { { s, { 2, 3 } }, s + 4, 5 };
    int32_t lexpr[3] = { { s * 2, s * 3, s * 4 }, { s - 7, -8 }, s + 10 };
    char lchar[4] = { { (char)s, 'b' }, 'c', { (char)(s + 1), 'e', 'f' } };
    double ldbl[3] = { { s + 1.5, 2.5 }, 3.5, { s + 4.5, 5.5, 6.5 } };
    int32_t lpacked[4] = { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 }, 21, s };
    uint8_t lpacked8[4] = { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24 }, 31, 32, (uint8_t)s };
    int32_t lunsized[] = { { s, 2 }, 3, { s + 4, 5, 6 } };
    SeRec lunsized_rec[] = { { { s, 2 }, 3, 4, 5 }, s + 6, { 7, 8, 9 } };
    int32_t ldes[4] = { [1] = { s, 2 }, 3, [0] = { s + 4, 5, 6 } };
    int32_t lbb = { { s, 6 }, 7 };
    int32_t lbb1 = { { s }, 7 };
    int32_t lbb3 = { { { s, 6 }, 7 }, 8 };
    int32_t lbbarr[3] = { 4, { { s, 6 }, 7 }, 8 };
    int32_t lbbarr3[3] = { 4, { { { s }, 6 }, 7 }, 8 };
    SeRec lbbrec = { 1, { { s, 3 }, 4 }, 5, 6 };
    double lbbdbl = { { s + 0.5, 2.5 }, 3.5 };
    char lbbchar[2] = { { { (char)s, 'y' } }, 'z' };
    int32_t lbbdes[3] = { [1] = { { s, 6 }, 7 }, 8 };
    SeArr lover_arr = { { s, 2, 3, 4, 5 }, 6 };
    int32_t lover1[1] = { s, 99, 98, 97, 96 };
    int32_t lover_after[2] = { s + 1, s + 2 };
    SeInner linner = { { s, 2, 3 } };
    SeRecIn lrecin = { { { s, 2 }, { 3, 4 } } };
    int32_t lrows[2][2] = { { s, 2, 3 } };
    uint32_t n = 0u;
    SE_PUT(linner);
    SE_PUT(lrecin);
    SE_PUT(lrows);
    SE_PUT(l2d);
    SE_PUT(l1d);
    SE_PUT(l3);
    SE_PUT(l2d3);
    SE_PUT(lrec);
    SE_PUT(lrecs);
    SE_PUT(larr);
    SE_PUT(larr_elided);
    SE_PUT(lbits);
    SE_PUT(lnested);
    SE_PUT(lexpr);
    SE_PUT(lchar);
    SE_PUT(ldbl);
    SE_PUT(lpacked);
    SE_PUT(lpacked8);
    SE_PUT(lunsized);
    SE_PUT(lunsized_rec);
    SE_PUT(ldes);
    SE_PUT(lbb);
    SE_PUT(lbb1);
    SE_PUT(lbb3);
    SE_PUT(lbbarr);
    SE_PUT(lbbarr3);
    SE_PUT(lbbrec);
    SE_PUT(lbbdbl);
    SE_PUT(lbbchar);
    SE_PUT(lbbdes);
    SE_PUT(lover_arr);
    SE_PUT(lover1);
    SE_PUT(lover_after);
    return n;
}
