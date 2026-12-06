// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3), the first slice of the tape generator's stream sink: straight-line functions of integers,
// which test-tape-stream compiles by the tape path's stream variant and by the lowering, and whose streams must be the
// same. Loads of parameters, locals and globals, arithmetic at the operands' common class, conversions, stores and
// initializers, calls and returns. Compiled with -w: `a;` warns.
int g;
long gl;
unsigned char gc;
int ext(int a, long b);
void sink(void);
int add(int a, int b) { return a + b; }
long mix(int a, long b) { return a + b; }
int narrow(char c, short s) { return c + s; }
void set(int v) { g = v; }
int locals(int a) { int x = a * 2; int y; y = x + 1; return y - a; }
int call1(int a) { return ext(a, 5); }
void call2(char c) { ext(c, c); sink(); }
int cmp(int a, int b) { return a < b; }
int neg(int a) { return -a; }
int not(int a) { return !a; }
int inv(int a) { return ~a; }
long cast(int a) { return (long)a; }
char narrowed(int a) { return (char)a; }
unsigned shifts(unsigned a, int n) { return a << n | a >> 3; }
int divs(int a, int b) { return a / b + a % 4 + a / 8; }
unsigned udivs(unsigned a) { return a / 8 + a % 4; }
int main(void) { return 0; }
void empty(void) { }
void ret(void) { return; }
int konst(void) { return 3 * 4 + 1; }
int gread(void) { return g + gc; }
void gwrite(long v) { gl = v; gc = v; }
int nested(int a) { return ext(ext(a, 1), 2); }
int statement(int a) { a; ext(a, 0); return a; }
int assignval(int a) { int b; int c; b = c = a; return b; }
int late(int a) { return a + ext(a, 1); }
long late2(int a) { return a + gl * ext(a, 1); }
