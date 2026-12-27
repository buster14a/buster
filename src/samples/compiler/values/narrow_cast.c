// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Narrowing integer casts in static initializers (#5449). A cast to an integer type narrower than the object converts
// its operand first (C17 6.3.1.3): to a signed type the value keeps its low bits as two's complement and is then
// sign-extended to the object, to an unsigned type it keeps its low bits, and to _Bool it tests against zero.
// Global arrays, static local arrays, scalars, struct members and casts inside larger constant expressions must hold
// clang's bytes. A floating object takes the cast's converted value too: a cast to an integer type truncates a
// floating operand toward zero and keeps the type's bits, `_Bool` tests against zero.

long nc_long[] = {(int)0xffffffff, 1, (short)0xffff, (signed char)0xff, (int)0x80000000u, (int)-1};
long long nc_llong[] = {(int)-1, (short)0xffff, (signed char)0xff, (short)0x18000, (signed char)0x17f};
unsigned long nc_ulong[] = {(int)-2, (unsigned)-1, (unsigned short)-1, (unsigned char)-1, (unsigned char)0x1234,
                            (short)0x8000, (unsigned)0x123456789};
short nc_short[] = {(signed char)0x80, (signed char)0xff, (unsigned char)-1, (short)0x12345, (unsigned short)-2};
int nc_int[] = {(signed char)200, (unsigned char)-56, (short)70000, (unsigned short)-70000, (_Bool)256, (_Bool)0};
unsigned long long nc_ull[] = {(unsigned)-1, (int)0xfffffffffull, (char)0x80, (unsigned long)(unsigned)-1};

long nc_g1 = (int)0xffffffff;
long nc_g2 = (short)0xffff;
long long nc_g3 = (signed char)0xff;
unsigned long nc_g4 = (unsigned)-1;
unsigned long nc_g5 = (unsigned short)-1;
short nc_g6 = (signed char)0x80;
long nc_g7 = (long)(int)0xffffffff;
long nc_g8 = (unsigned char)0x1ff + 1;
long nc_g9 = (unsigned)-1 >> 1;
long nc_g10 = -(short)0x8000;
long nc_g11 = (int)(0xffffffffu + 2u) * 3;
long nc_g12 = (unsigned char)(signed char)-1;
long nc_g13 = (signed char)(unsigned char)255;
long nc_g14 = ((int)0xffffffff);
long nc_g15 = (int)(0xffffffff);
long nc_g16 = (_Bool)0x100000000;
long nc_g17 = (int)0x100000000 ? 7 : 9;
unsigned long nc_g18 = (unsigned long)-1;
long nc_g19 = (long)0xffffffffu;
int nc_g20 = (unsigned char)0x1ff == 255;
long nc_g21 = (int)0xffffffff + 1L;
int nc_g22 = (char)300 * 2;
long nc_g23 = (_Bool)-1 + (_Bool)0 + (_Bool)0x200;
unsigned nc_g24 = (unsigned short)(short)-3;

double nc_d[] = {(unsigned char)300, (signed char)200, (int)0xffffffff, (unsigned)-1, (short)0x18000, (unsigned short)-1,
                 (char)0x1ff, (_Bool)256, (_Bool)0, (int)1.75, (int)-1.75, (unsigned char)200.5, (_Bool)0.25};
float nc_f[] = {(signed char)200, (unsigned char)300, (short)70000, (_Bool)-7, (int)2.5f};
long double nc_ld[] = {(unsigned char)300, (signed char)-129, (unsigned)-2, (_Bool)3};
double nc_d1 = (unsigned char)300;
double nc_d2 = (double)(unsigned char)300;
double nc_d3 = (unsigned char)300 + 0.5;
double nc_d4 = 1.5 + (signed char)200;
double nc_d5 = -(unsigned char)300;
double nc_d6 = (short)70000 * 0.5;
double nc_d7 = (unsigned char)(300 + 1);
double nc_d8 = (int)(0.5 * 5.0);
double nc_d9 = (signed char)(unsigned char)0x1ff;
double nc_d10 = (double)1 / 4;
float nc_f1 = (signed char)200;
float nc_f2 = (unsigned short)-1 / 2.0f;
long double nc_ld1 = (signed char)200;
long double nc_ld2 = (unsigned)-1;

struct NcRec
{
    long a;
    unsigned long b;
    short c;
    long long d;
};

struct NcRec nc_rec = {(int)0xffffffff, (unsigned)-1, (signed char)0x80, (short)0xffff};
struct NcRec nc_recs[] = {{(int)0xfffffffe, (unsigned short)-1, (signed char)0xff, (int)0x80000000u},
                          {.d = (signed char)0x80, .a = (short)0x8001}};

enum
{
    NC_E1 = (signed char)0xff,
    NC_E2 = (unsigned char)-1,
    NC_E3 = (short)0x18000 + 1,
    NC_E4 = (_Bool)NC_E1,
};
long nc_enum[] = {NC_E1, NC_E2, NC_E3, NC_E4};

const long* nc_static_long(void)
{
    static long s[] = {(int)0xfffffffe, (short)0xffff, (unsigned short)0xffff, (signed char)0xff};
    return s;
}

const unsigned long* nc_static_ulong(void)
{
    static unsigned long s[] = {(unsigned)-1, (unsigned char)-1, (int)-1};
    return s;
}

const short* nc_static_short(void)
{
    static short s[] = {(signed char)0x80, (unsigned char)0x80};
    return s;
}

long nc_static_scalar(void)
{
    static long s = (int)0xffffffff;
    static long long t = (short)0xffff;
    return s + t;
}

double nc_static_double(void)
{
    static double s = (unsigned char)300;
    static float t = (signed char)200;
    return s + t;
}

int nc_case(int x)
{
    int r = 0;
    switch (x)
    {
        case (signed char)0xff:
            r = 1;
            break;
        case (unsigned char)-2:
            r = 2;
            break;
        default:
            r = 3;
            break;
    }
    return r;
}
