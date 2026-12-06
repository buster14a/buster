// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3), control flow: the statements whose jumps the stream sink writes as the lowering does. An if
// with and without an else (a JUMP over the else even after a return), conditions of each class tested against zero,
// while, do and for loops with their continue points, break and continue, goto to labels before and after it, returns
// anywhere, loops whose condition is a constant (written, not folded), loops that nothing leaves, void functions and
// main (which the lowering ends itself), and jump statements after a jump, which it drops.
int g;
extern int f(int);
extern void v(void);
int if1(int a) { if (a) g = 1; return g; }
int if2(int a, int b) { if (a < b) g = 1; else g = 2; return g; }
int if3(long a) { if (a) return 1; return 0; }
int if4(int* p) { if (p) return 1; return 0; }
int if5(unsigned char a) { if (a) return 1; return 0; }
int if6(int a) { if (a == 3) { g = 1; } else if (a == 4) { g = 2; } else { g = 3; } return g; }
int if7(int a) { if (a) { return 1; } else { return 2; } }
void if8(int a) { if (a) v(); }
void if9(int a) { if (a) return; v(); }
int if10(int a) { if (f(a)) return 1; return 0; }
int if11(int a) { if (a & 4) return 1; return 0; }
int if12(int a) { if ((a = f(a))) return 1; return 0; }
int if13(int a, long b) { if (a > b) return 1; return 0; }
int if14(int a) { if (a) {} return 0; }
int if15(int a) { if (a) ; else g = 1; return 0; }
int if16(int a, int b) { if (a) { if (b) return 1; } else { return 2; } return 3; }
int if17(short a, unsigned long b) { if (a) if (b) return 1; return 0; }
int w1(int a) { while (a) a = a - 1; return a; }
int w2(int a) { while (a < 10) { a = a + 1; } return a; }
int w3(int a) { do { a = a - 1; } while (a); return a; }
int w4(int a) { int i; for (i = 0; i < a; i = i + 1) g = g + i; return g; }
int w5(int a) { for (int i = 0; i < a; i = i + 1) { g = g + i; } return g; }
int w6(int a) { for (;;) { if (a) break; a = f(a); } return a; }
int w7(int a) { while (1) { if (a) break; a = f(a); } return a; }
int w8(int a) { while (a) { if (a == 3) continue; a = a - 1; } return a; }
int w9(int a) { do { if (a == 3) continue; a = a - 1; } while (a > 0); return a; }
int w10(int a) { for (int i = 0; i < a; i = i + 1) { if (i == 3) continue; if (i == 5) break; g = i; } return g; }
int w11(int a) { for (; a; ) a = a - 1; return a; }
int w12(int a) { for (a = 0; ; a = a + 1) if (a > 5) return a; }
int w13(int a) { while (a) { while (g) g = g - 1; a = a - 1; } return a; }
void w14(int a) { while (a) a = a - 1; }
int w15(int a) { for (int i = 0, j = 1; i < a; i = i + j) g = i; return g; }
int w16(int a) { do { a = f(a); } while (0); return a; }
int w17(int a) { for (int i = 0; i < 4; i = i + 1) for (int j = 0; j < 4; j = j + 1) g = g + i * j; return g; }
int w18(int a) { for (; a < 9; a = f(a)) v(); return a; }
int w19(long a) { do a = a - 1; while (a); return 0; }
int k1(int a) { while (2) { if (a) return a; a = f(a); } }
int k2(int a) { for (; 0; ) a = f(a); return a; }
int k3(int a) { for (; 1; ) { if (a) return a; a = f(a); } return 3; }
int k4(int a) { while (1) { if (a) return a; a = f(a); } }
int k5(int a) { do { return 1; } while (0); }
int k6(int a) { do { a = f(a); } while (1); }
int k7(int a) { while (0) a = f(a); return a; }
int k8(int a) { while (3L) { if (a) return a; a = f(a); } }
int j1(int a, int b) { L: if (a) { a = f(a); goto L; } return a; }
int j2(int a, int b) { if (a) goto out; a = f(b); out: return a; }
int j3(int a, int b) { goto x; y: return a; x: a = f(b); goto y; }
int j4(int a) { goto out; out: return a; }
int j5(int a) { again: a = f(a); if (a) goto again; return a; }
void r1(int a) { if (a) { v(); return; } v(); }
void r2(int a) { v(); return; }
int r3(int a) { if (a) return 1; else return 2; }
int r4(int a) { for (;;) { return 1; break; } return 2; }
int r5(int a) { while (1) { if (a) return 1; else break; } return 2; }
int r6(int a) { while (a) { a = f(a); continue; } return a; }
int r7(int a) { while (a) { if (a == 1) { break; continue; } a = f(a); } return a; }
void r8(int a) { if (a) { return; return; } v(); }
int r9(int a) { end: return a; goto end; }
int main(void) { if (g) return 1; v(); }
