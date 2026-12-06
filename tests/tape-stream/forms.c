// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3): the forms the lowering gives the first slice's operations, which the stream sink writes too.
// Divisions and remainders by a power of two (shifts and masks, with the sign's correction where the operand is signed),
// shifts (the left operand promoted, the count promoted alone), casts and the conversions an operand's use asks for,
// negations, comparisons at the common class, casts to void, constants folded at their class, calls whose arguments
// take their parameters' classes (a variadic call's extra ones promoted, the seventh and later on the stack), pointers
// as values, and locals numbered in the order of their declarations across blocks.
int ext(int a, long b);
int printf(const char*, ...);
int var(int, ...);
char cres(unsigned char a, unsigned short b, short c, char d);
long many(int a, int b, int c, int d, int e, int f, int g, char h, long i);
enum E { E0, E5 = 5 };
int d1(int a) { return a / 1; }
int d2(int a) { return a / 2; }
long d3(long a) { return a / 16; }
long d4(long a) { return a % 16; }
int d5(int a) { return a % 1; }
int d6(int a) { return a / -4; }
int d7(int a) { return a * 8; }
unsigned long d8(unsigned long a) { return a / 4 + a % 4; }
int s1(int a, char c) { return a << c; }
long s2(long a, long n) { return a >> n; }
int s3(char a) { return a << 2; }
unsigned c1(int a) { return (unsigned)a; }
int c2(unsigned a) { return (int)a; }
int c3(int a) { return (int)a; }
short c4(long a) { return (short)a; }
long c5(char a) { return a; }
unsigned long c6(int a) { return a; }
int n1(char a) { return !a; }
int n2(long a) { return !a; }
int n3(char a) { return -a; }
int n4(unsigned char a) { return ~a; }
int u1(unsigned a, unsigned b) { return a < b; }
int u2(unsigned a, int b) { return a < b; }
int u3(long a, int b) { return a == b; }
int u4(char a, char b) { return a != b; }
void v1(int a) { (void)a; }
void v2(int a) { ((void)(0)); }
void v3(int a) { (void)ext(a, 1); }
int k1(void) { return E5; }
long k2(void) { return 5000000000; }
int k3(int a) { return a + E5; }
long k4(int a) { return a + 1L; }
int va1(int a, char c) { return var(a, c, 1L); }
char cr(unsigned char a, short c) { return cres(a, a, c, c); }
long mn(int a, char c) { return many(a, a, a, a, a, a, a, c, a); }
int *p1(int *p) { return p; }
int p2(int *p, int *q) { return p == q; }
long seven(int a, int b, int c, int d, int e, int f, int g, int h) { return g + h; }
unsigned char uc(unsigned char a, signed char b) { return a + b; }
int ord(int a, int b) { int x = a, y = b; { int z = x; x = z + y; } { int w = y; x = x * w; } return x; }
