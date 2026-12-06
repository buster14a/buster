// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3), slice 2: the comma operator as the lowering writes it. Its value finished where its
// parentheses close or at the next comma, as an operand, a condition, an argument, an initializer and a stored value;
// a logical operator or a conditional there carried to its join; for loops' commas; and a constant after an operand
// with an effect (a call or a store), which the lowering writes as a value nothing folds with. `_pN` names the handoff
// probe N's declarations (buster-performance, tape-stream-places-wip-4191-2026-12-06), `_c` this file's own.
int g_p8;
extern int f_p8(int);
int g_p9;
extern int f_p9(int);
int g_p10;
int arr_p10[8];
extern int f_p10(int);
int g_p11;
int arr_p11[8];
struct S_p11 { int a; int b; };
struct S_p11 gs_p11;
extern int f_p11(int);
__attribute__((const)) extern int cf_p11(int);
__attribute__((pure)) extern int pf_p11(int);
int g_c;
int arr_c[8];
struct S_c { int a; int b; long c; };
struct S_c gs_c;
extern int f_c(int);
extern long fl_c(long);
int h13_p8(int a, int b, int c) { while ((f_p8(a), b || c)) b = f_p8(b); return a; }
int h15_p8(int a, int b, int c) { if ((b && c)) return 1; return 2; }
int h17_p8(int a, int b, int c) { if (a && (f_p8(b), (b || c))) return 1; return 2; }
int h18_p8(int a, int b, int c) { if (a || (f_p8(b), (b && c))) return 1; return 2; }
int h19_p8(int a, int b, int c) { return a && (f_p8(b), (b || c)); }
int h32_p8(int a, int b, int c) { return ((void)a, b && c); }
int h33_p8(int a, int b, int c) { if (((void)(a = b), (void)(b = c), (a || b))) return 1; return 2; }
int k3_p9(int a, int b, int c) { while (f_p9(a), b || c) b = f_p9(b); return a; }
long k20_p9(int a, int b, int c) { return (long)(b && c); }
long k21_p9(int a, int b, int c) { return (long)((b && c)); }
int m2_p10(int a) { return (f_p10(a), 5); }
int *m3_p10(int a) { return (f_p10(a), &g_p10); }
int m6_p10(int a) { return (g_p10 = a, 5); }
int *m7_p10(int a) { return (g_p10 = a, &g_p10); }
int m23_p10(int a) { return ((void)f_p10(a), 5); }
int m26_p10(int a) { return (a++, 5); }
int n1_p11(int a) { return (f_p11(a), 5) + 1; }
int n3_p11(int a) { if ((f_p11(a), 5)) return 1; return 2; }
int n4_p11(int a) { return -(f_p11(a), 5); }
long n5_p11(int a) { return (long)(f_p11(a), 5); }
int n6_p11(int a) { return arr_p11[(f_p11(a), 2)]; }
int n7_p11(int a) { return *(f_p11(a), &g_p11); }
int n8_p11(int a) { return (f_p11(a), &g_p11)[1]; }
int n13_p11(int a) { return (g_p11 = a, 0); }
long n14_p11(int a) { return (g_p11 = a, 0); }
int *n15_p11(int a) { return (g_p11 = a, (int *)0); }
int n18_p11(int a) { return a + (f_p11(a), 5); }
int n19_p11(int a) { return (f_p11(a), 5) == a; }
int n20_p11(int a) { return (f_p11(a), 2) * (f_p11(a), 3); }
int n22_p11(int a) { return !(f_p11(a), 5); }
void n23_p11(int a) { g_p11 = (f_p11(a), 5); }
int n24_p11(int a) { int x = (f_p11(a), 5); return x; }
long n25_p11(int a) { long x = (f_p11(a), 5); return x; }
int n26_p11(int a) { return f_p11((f_p11(a), 5)); }
int n29_p11(int a) { return ((void)0, a); }
int n32_p11(int a) { return (f_p11(a), (void)0, a); }
int n33_p11(int a) { return (f_p11(a), 5) << 1; }
int n34_p11(int a) { return (f_p11(a), &g_p11) == &g_p11; }
int n35_p11(int a) { return (f_p11(a), &g_p11) != 0; }
long n36_p11(int a) { return (f_p11(a), &arr_p11[4]) - arr_p11; }
int *n38_p11(int a) { return (f_p11(a), &g_p11) + a; }
int n39_p11(int a) { return (f_p11(a), gs_p11).b; }
int n40_p11(int a) { return (f_p11(a), &gs_p11)->b; }
int n41_p11(int a) { switch ((f_p11(a), 5)) { case 5: return 1; } return 2; }
int n42_p11(int a) { return (f_p11(a), sizeof(int)) + a; }
int n43_p11(int a) { return (f_p11(a), 5) + (f_p11(a), 6); }
int n44_p11(int a) { return ~(f_p11(a), 5); }
unsigned n45_p11(int a) { return (f_p11(a), 5u) / 2; }
int n46_p11(int a) { return (f_p11(a), 8) / 4; }
int n47_p11(int a) { return a / (f_p11(a), 4); }
int n48_p11(int a) { return a % (f_p11(a), 4); }
int n49_p11(int a) { return a << (f_p11(a), 4); }
int n50_p11(int a) { return a * (f_p11(a), 4); }
int c1_c(int a) { return (f_c(a), g_c); }
int c2_c(int a, int b) { return (g_c = a, b); }
int c3_c(int a, int i) { return (f_c(a), arr_c[i]); }
int *c4_c(int a, int *p, int *q) { return (*p = a, q); }
int c5_c(int a, int b) { return (f_c(a), g_c = b, a + b); }
long c6_c(int a, long b) { return (f_c(a), b) + 1; }
long c7_c(int a, int b) { return (f_c(a), b); }
int c8_c(int a, int b) { int x; x = (g_c = a, b); return x; }
int c9_c(int a, struct S_c *s) { return (s->a = a, s->b); }
int c10_c(int a, int *p) { return (++*p, *p + a); }
int c11_c(int a, int b) { for (a = 0, b = 1; a < 10; a++, b += 2) g_c += b; return b; }
int c12_c(int *p, int n) { int s = 0; for (int i = 0, j = n; i < j; i++, j--) s += p[i] - p[j]; return s; }
int c13_c(int a, int b) { if ((f_c(a), b)) return 1; return 2; }
int c14_c(int a, int b) { return (f_c(a), b) ? a : b; }
int c15_c(int a, int b, int c) { return (f_c(a), b) && c; }
long c16_c(int a, int b, int c) { return (long)(f_c(a), b || c); }
int c17_c(int a) { while ((a = f_c(a)), a > 3) g_c++; return a; }
int c18_c(int a, int b) { return a ? (f_c(b), b) : (g_c = b, a); }
void c19_c(int a) { gs_c.c = (f_c(a), gs_c.a); }
long c20_c(long a) { return (fl_c(a), a) * 2; }
long c21_c(int a, long b) { return a - (f_c(a), b); }
long c22_c(int a) { return a + (f_c(a), gs_c.c); }
long c23_c(int a, int *p) { return p[a] * (g_c = a, gs_c.c); }
long c24_c(int a, long *p) { return a + (f_c(a), *p); }
