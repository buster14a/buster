// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3), control flow: the switches the lowering dispatches by compares, which the stream sink writes
// too. The value waits in a local numbered after the function's declared ones; before the body, each case in the
// source's order compares it and branches to its entry, and a JUMP goes to the default or past the body. Cases that
// fall through and that share an entry, a default anywhere, breaks, a continue to the loop around, nested switches,
// values of each integer class, and a jump statement after a return, which the lowering drops.
int g;
extern int f(int);
extern void v(void);
int s1(int a) { switch (a) { case 1: g = 1; break; case 2: g = 2; break; default: g = 3; } return g; }
int s2(int a) { switch (a) { case 1: return 10; case 2: return 20; } return 0; }
int s3(int a) { switch (a) { case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7: return 1; default: return 0; } }
int s4(int a) { switch (a) { case 1: g = 1; case 2: g = 2; } return g; }
int s5(long a) { switch (a) { case 100: return 1; case 2000000000000L: return 2; } return 0; }
int s6(int a) { switch (a) { default: return 5; } }
int s7(int a) { switch (a) { } return 1; }
int s8(unsigned char a) { switch (a) { case 1: return 1; case 200: return 2; } return 0; }
int s9(int a) { while (a) { switch (a) { case 1: continue; case 2: break; } a = a - 1; } return a; }
int s10(int a) { switch (f(a)) { case -1: return 1; case 1: return 2; } return 0; }
int s11(int a) { int x = 1; switch (a) { case 1: { int y = 2; x = y; break; } case 2: x = 3; break; } return x; }
int s12(int a, int b) { switch (a) { case 1: switch (b) { case 1: return 11; case 2: return 12; } return 10; case 2: return 20; } return 0; }
int s13(int a) { switch (a) { case 1: return 1; break; case 2: return 2; break; default: break; } return 0; }
int s14(int a) { for (;;) { switch (a) { case 1: return 1; default: a = f(a); break; } } }
int s15(unsigned a) { switch (a) { case 1u: return 1; case 0xffffffffu: return 2; } return 0; }
int s16(int a) { switch (a) { default: g = 1; case 1: g = 2; break; case 2: g = 3; } return g; }
int s17(short a) { switch (a) { case -1: return 1; case 300: return 2; } return 0; }
int s18(int a) { switch (a + 1) { case 1: case 2: g = 1; break; case 5: case 7: g = 2; } return g; }
int s19(int a) { switch (a) { case 1: g = 1; break; case 2: g = 2; break; case 3: g = 3; break; case 400: g = 4; break; case 500: g = 5; break; } return g; }
int s20(int a) { switch (a) { case 1: case 2: case 3: case 4: g = 1; break; case 5: g = 2; break; case 6: g = 3; break; } return g; }
int s21(int a) { switch (a) { case 1: ; case 2: ; case 3: ; case 4: g = 1; } return g; }
int s22(int a) { switch (a) { case 1: if (g) break; g = 2; case 2: while (g) { if (a) break; g = g - 1; } } return g; }
int s23(int a) { int r = 0; while (a) { switch (a) { case 1: a = 0; continue; case 2: r = 2; break; default: r = 3; } a = a - 1; } return r; }
int s24(int a) { switch (a) { case 1: goto out; case 2: g = 2; } g = 3; out: return g; }
void s25(int a) { switch (a) { case 1: v(); return; case 2: v(); } }
int s26(long a) { switch (a) { case -1L: return 1; case 1L: return 2; default: return 3; } }
int s27(int a) { switch (a) { case 'a': return 1; case 'b': return 2; case 'c': return 3; } return 0; }
int s28(int a) { switch (a) { case 1: return 1; case 30: return 2; case 50: return 3; case 70: return 4; } return 0; }
int s29(int a) { switch (a) case 1: return 2; return 0; }
int s30(int a) { do { switch (a) { case 1: continue; case 2: break; } a = f(a); } while (a); return a; }
int s31(int a, int b) { int x; switch (a) { case 1: x = 1; break; default: x = 2; } int y; switch (b) { case 1: y = x; break; default: y = 3; } return y; }
int s32(unsigned long a) { switch (a) { case 0: return 1; case 0xffffffffffffffffUL: return 2; } return 0; }
int s33(int a) { switch (a) { case 1 + 2: return 1; case sizeof(int): return 2; } return 0; }
