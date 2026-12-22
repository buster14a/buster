// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for narrow_cast.c (#5449): prints every object's bytes and values so the values suite compares them with clang's.
#include <stddef.h>
#include <stdio.h>

struct NcRec
{
    long a;
    unsigned long b;
    short c;
    long long d;
};

extern long nc_long[6];
extern long long nc_llong[5];
extern unsigned long nc_ulong[7];
extern short nc_short[5];
extern int nc_int[6];
extern unsigned long long nc_ull[4];
extern long nc_g1, nc_g2, nc_g7, nc_g8, nc_g9, nc_g10, nc_g11, nc_g12, nc_g13, nc_g14, nc_g15, nc_g16, nc_g17, nc_g19;
extern long long nc_g3;
extern unsigned long nc_g4, nc_g5, nc_g18;
extern short nc_g6;
extern int nc_g20, nc_g22;
extern long nc_g21, nc_g23;
extern unsigned nc_g24;
extern double nc_d[13];
extern float nc_f[5];
extern long double nc_ld[4];
extern double nc_d1, nc_d2, nc_d3, nc_d4, nc_d5, nc_d6, nc_d7, nc_d8, nc_d9, nc_d10;
extern float nc_f1, nc_f2;
extern long double nc_ld1, nc_ld2;
double nc_static_double(void);
extern struct NcRec nc_rec;
extern struct NcRec nc_recs[2];
extern long nc_enum[4];
const long* nc_static_long(void);
const unsigned long* nc_static_ulong(void);
const short* nc_static_short(void);
long nc_static_scalar(void);
int nc_case(int x);

static void dump(const char* name, const void* p, size_t n)
{
    const unsigned char* b = (const unsigned char*)p;
    printf("%s:", name);
    for (size_t i = 0; i < n; i += 1)
    {
        printf(" %02x", b[i]);
    }
    printf("\n");
}

#define DUMP(x) dump(#x, &(x), sizeof(x))

int main(void)
{
    DUMP(nc_long);
    DUMP(nc_llong);
    DUMP(nc_ulong);
    DUMP(nc_short);
    DUMP(nc_int);
    DUMP(nc_ull);
    DUMP(nc_g1);
    DUMP(nc_g2);
    DUMP(nc_g3);
    DUMP(nc_g4);
    DUMP(nc_g5);
    DUMP(nc_g6);
    DUMP(nc_g7);
    DUMP(nc_g8);
    DUMP(nc_g9);
    DUMP(nc_g10);
    DUMP(nc_g11);
    DUMP(nc_g12);
    DUMP(nc_g13);
    DUMP(nc_g14);
    DUMP(nc_g15);
    DUMP(nc_g16);
    DUMP(nc_g17);
    DUMP(nc_g18);
    DUMP(nc_g19);
    DUMP(nc_g20);
    DUMP(nc_g21);
    DUMP(nc_g22);
    DUMP(nc_g23);
    DUMP(nc_g24);
    DUMP(nc_d);
    DUMP(nc_f);
    for (int i = 0; i < 4; i += 1)
    {
        printf("nc_ld[%d]: %.21Lg\n", i, nc_ld[i]);
    }
    DUMP(nc_d1);
    DUMP(nc_d2);
    DUMP(nc_d3);
    DUMP(nc_d4);
    DUMP(nc_d5);
    DUMP(nc_d6);
    DUMP(nc_d7);
    DUMP(nc_d8);
    DUMP(nc_d9);
    DUMP(nc_d10);
    DUMP(nc_f1);
    DUMP(nc_f2);
    printf("nc_ld1: %.21Lg\nnc_ld2: %.21Lg\n", nc_ld1, nc_ld2);
    printf("nc_rec: %ld %lu %d %lld\n", nc_rec.a, nc_rec.b, nc_rec.c, nc_rec.d);
    for (int i = 0; i < 2; i += 1)
    {
        printf("nc_recs[%d]: %ld %lu %d %lld\n", i, nc_recs[i].a, nc_recs[i].b, nc_recs[i].c, nc_recs[i].d);
    }
    DUMP(nc_enum);
    dump("nc_static_long", nc_static_long(), 4 * sizeof(long));
    dump("nc_static_ulong", nc_static_ulong(), 3 * sizeof(unsigned long));
    dump("nc_static_short", nc_static_short(), 2 * sizeof(short));
    printf("nc_static_scalar: %ld\n", nc_static_scalar());
    printf("nc_static_double: %.17g\n", nc_static_double());
    printf("nc_case: %d %d %d %d\n", nc_case(-1), nc_case(254), nc_case(255), nc_case(-2));
    return 0;
}
