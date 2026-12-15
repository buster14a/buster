// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Conditional expressions whose arms differ in type (#4961): the arms take their usual arithmetic conversions
// (C17 6.5.15p5) in either arm, nested, inside larger expressions and at register-spill depths; pointer, struct,
// __int128 and long double arms; GNU `a ?: b`. cond_main.c prints every function's value for c = 0, 1 and 2.
typedef struct { int a; long b; } S;
typedef __int128 i128;
static int g_i = -5;
static long g_l = 1L << 40;
static float g_f = 0.75f;
static double g_d = -2.5;
long double g_ld = 1.5L;
unsigned long r1(int c) { return c ? -1 : 1UL; }
unsigned r2(int c) { return c ? -1 : 1u; }
long r3(int c, int x) { return c ? x : g_l; }
long r4(int c, int a, int b, long l) { return a + (c ? b : l) * 2; }
double r5(int c, int a, float f, double d) { return (c ? a : f) + (c > 1 ? f : d); }
double r6(int c) { return c ? g_f : c > 5 ? g_i : g_d; }
long r7(int c, int a, unsigned u, long l) { return c == 0 ? a : c == 1 ? u : l; }
double r8(int c, int x) { return c ? (x ? 1.5f : 2) : (x ? 3 : 4.25); }
long r9(int c, int* p, long* q) { return c ? (*p)++ : (*q)--; }
static double id(double x) { return x; }
double r10(int c, int i) { return id(c ? i : 0.5) + id(c ? 0.25f : i); }
int r11(int c, long a, int b) { return (c ? a : b) < 0; }
long r12(int c, int a, int b, int d, int e, int f, long l) { return a + (b + (d + (e + (f + (c ? a : l))))); }
long r13(int c, int a, int b, int d, int e, int f, long l) { return ((((a * 3 + b) * 5 + d) * 7 + e) * 11 + f) + (c ? b : l) + (c ? l : d); }
void* r14(int c, void* p) { return c ? p : 0; }
const char* r15(int c, const char* p, const char* q) { return c ? p : q; }
long r16(int c, S* s, S* t) { S r = c ? *s : *t; return r.a + r.b; }
long r17(int c, i128 x, int y) { i128 r = c ? x : y; return (long)(r >> 64) + (long)r; }
long r18(int c, int y, i128 x) { i128 r = c ? y : x; return (long)(r >> 64) + (long)r; }
long r19(long a, int b) { return a ?: b; }
long r20(int a, long b) { return a ?: b; }
double r21(double a, int b) { return a ?: b; }
float r22(float a, float b) { return a ?: b; }
const char* r23(const char* a, const char* b) { return a ?: b; }
long r24(int a, int b, long c) { return a ?: b ?: c; }
int r25(int a, int b) { int k = 0; k += (a ?: b) + 1; return k; }
double r26(int c, long double x) { return (double)(c ? x : 2.0); }
long double r27(int c, double x, long double y) { long double r = c ? x : y; return r * 2; }
long double r28(int c, long double x) { return c ? x : g_ld; }
double r29(int c, int x) { return c ? x : g_ld; }
long r30(int c, char ch, unsigned char uc, short s, unsigned short us) { return (c ? ch : uc) + (c ? s : us) + (c ? ch : 0L); }
int r31(int c, _Bool b, int i) { return c ? b : i; }
long r32(int c, _Bool b, long l) { return c ? b : l; }
unsigned long long r33(int c, int i, unsigned long long u) { return c ? i : u; }
double r34(int c, unsigned long long u, double d) { return c ? u : d; }
float r35(int c, long l, float f) { return c ? l : f; }
double r36(int c, unsigned u, double d) { return c ? u : d; }
int r37(int c, int a, int b) { int x; x = c ? a : b; return x; }
long r38(int c, int a, long b) { long x = 0; x += c ? a : b; return x; }
double r39(int c, float a, double b) { double x = 1.0; x *= c ? a : b; return x; }
long r40(int c, int a, long b) { long arr[3] = { c ? a : b, c ? b : a, 7 }; return arr[0] + arr[1] * 3 + arr[2]; }
