// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3), slice 2: updates the stream sink writes as the lowering does. Compound assignment of every
// operator to locals, globals, members and elements through memory (DUP, LOAD, the operation, STORE), prefix and
// postfix `++` and `--` on integers and pointers of each size (a postfix through memory keeps two hidden locals),
// `/=` and `%=` by powers of two in their normal forms, and updates used as values. `_pN` names the handoff probe N's
// declarations (buster-performance, tape-stream-places-wip-4191-2026-12-06), kept apart here.
struct S_p1 { int a; int b; long c; char d; };
extern int g_p1;
extern int arr_p1[8];
extern struct S_p1 gs_p1;
extern int f_p1(int);
struct S_p2 { int a; int b; long c; char d; unsigned char e; short h; struct S_p2* next; int arr[4]; };
struct T_p2 { struct S_p2 s; int z; };
extern int g_p2;
extern long gl_p2;
extern char gc_p2;
extern int arr_p2[8];
extern long larr_p2[8];
extern struct S_p2 gs_p2;
extern struct T_p2 gt_p2;
extern int* gp_p2;
extern int f_p2(int);
struct S_p3 { int a; int b; long c; char d; unsigned char e; short h; struct S_p3* next; int arr[4]; };
extern int g_p3;
extern char gc_p3;
extern int arr_p3[8];
extern struct S_p3 gs_p3;
extern struct S_p3 sarr_p3[4];
extern int* gp_p3;
extern int m_p3[4][4];
extern int f_p3(int);
int g_p5;
int arr_p5[8];
struct S_p5 { int a; int b; long c; int arr[4]; };
struct S_p5 gs_p5;
extern int f_p5(int);
int g_p6;
int arr_p6[8];
long larr_p6[4];
struct S_p6 { int a; int b; long c; int arr[4]; };
struct A_p6 { int x; struct { int y; int z; }; union { int u; long w; }; };
union U_p6 { int i; long l; char c[8]; };
struct N_p6 { struct S_p6 s; struct S_p6 *p; struct N_p6 *next; int m[2][3]; };
struct S_p6 gs_p6;
struct A_p6 ga_p6;
union U_p6 gu_p6;
struct N_p6 gn_p6;
int m2_p6[3][4];
int *gp_p6;
extern int f_p6(int);
extern int *fp_p6(int);
int g_p7;
int arr_p7[8];
struct S_p7 { int a; int b; long c; int arr[4]; };
struct S_p7 gs_p7;
struct S_p7 sarr_p7[4];
int *gp_p7;
unsigned char bytes_p7[16];
short shorts_p7[8];
unsigned long ul_p7;
extern int f_p7(int);
extern void take_p7(int *);
extern void takes_p7(struct S_p7 *);
extern int *fp_p7(int);
extern struct S_p7 *fs_p7(int);
int l13_p1(int a) { a += 2; return a; }
int l14_p1(int a) { a++; return a; }
int l15_p1(int a) { return a++; }
int l16_p1(int a) { return ++a; }
int l17_p1(int a) { return --a; }
int l19_p1(int* p) { return (*p)++; }
int l20_p1(int* p) { *p += 3; return *p; }
int l27_p1(int a) { for (int i = 0; i < a; i++) g_p1 += i; return g_p1; }
int l28_p1(int a) { g_p1++; return g_p1; }
int l30_p1(int a) { int x; x = a, x += 1; return x; }
int a23_p3(int a, int b) { return (a++, b); }
int a30_p3(char c) { return c++; }
int a31_p3(char c) { return --c; }
int* a32_p3(int* p) { return p++; }
int* a33_p3(int* p) { return --p; }
int a34_p3(int* p) { return ++*p; }
int a35_p3(int* p) { return (*p)--; }
int a36_p3(void) { return gs_p3.b++; }
int a37_p3(void) { return arr_p3[1]++; }
int a38_p3(struct S_p3* p) { return p->b++; }
int a39_p3(struct S_p3* p) { return ++p->b; }
int* a40_p3(void) { return gp_p3++; }
int a41_p3(int* p) { return *p++; }
void a42_p3(int* p, int v) { *p++ = v; }
int a43_p3(int* p) { return *++p; }
int a44_p3(int a, int b) { a += b; return a; }
int a45_p3(char c, long l) { c += l; return c; }
int a46_p3(int a, int b) { a <<= b; return a; }
int a47_p3(int a) { a /= 4; return a; }
int a48_p3(int a) { a %= 8; return a; }
unsigned a49_p3(unsigned a) { a /= 4; return a; }
int a50_p3(int a, int b) { a *= b; return a; }
int* a51_p3(int* p, int i) { p += i; return p; }
int* a52_p3(int* p, int i) { p -= i; return p; }
int* a53_p3(int* p) { p += 2; return p; }
void a54_p3(int* p, int v) { *p += v; }
void a55_p3(int v) { gs_p3.b -= v; }
void a56_p3(int i, int v) { arr_p3[i] |= v; }
void a57_p3(int v) { g_p3 ^= v; }
void a58_p3(struct S_p3* p, int a) { p->b += f_p3(a); }
int a59_p3(int* p) { switch ((*p)++) { case 1: return 2; } return 0; }
int a60_p3(int** pp) { return (*(*pp)++)++; }
int a61_p3(int* a, int* p) { return a[(*p)++]++; }
int a81_p3(char* p) { int n = 0; while (*p++) n++; return n; }
void a84_p3(int a) { a++; }
void a85_p3(int a) { ++a; }
void a86_p3(void) { g_p3++; }
void a87_p3(int* p) { (*p)++; }
void a88_p3(int* p) { ++*p; }
void a89_p3(int* p) { p++; }
int a90_p3(short s) { s -= 1; return s; }
long a91_p3(long l, int i) { l += i; return l; }
int a92_p3(int a, long l) { a += l; return a; }
int a93_p3(unsigned char u) { u >>= 1; return u; }
int a94_p3(int a, int b) { return a++ + b++; }
void a97_p3(void) { gc_p3++; }
int c35_p5(int* p) { return (*p)++ ? 1 : 2; }
void c36_p5(int a, int* p) { a ? (*p)++ : (*p)--; }
int c38_p5(int* p) { int n = 0; for (; *p; p++) n += *p; return n; }
int c39_p5(int* p) { int n = 0; do { n += *p++; } while (*p); return n; }
int c51_p5(char* p) { return ++*p; }
int c52_p5(char* p) { return (*p)++; }
int c53_p5(char* p, int v) { return *p += v; }
int c54_p5(short* p, long v) { return *p -= v; }
void c55_p5(int** pp) { (*pp)++; }
void c56_p5(int** pp) { ++*pp; }
void c57_p5(int** pp, int i) { *pp += i; }
void c58_p5(int** pp, int i) { *pp -= i; }
void c59_p5(unsigned* p) { *p /= 4; }
void c60_p5(int* p) { *p /= 4; }
void c61_p5(int* p) { *p %= 8; }
void c62_p5(int* p, int s) { *p <<= s; }
void c63_p5(long* p, int s) { *p >>= s; }
void c64_p5(int* p, long s) { *p >>= s; }
void c65_p5(char* p, char s) { *p <<= s; }
void c66_p5(int a, int b) { a *= b; g_p5 = a; }
void c67_p5(unsigned a, int b) { a /= b; g_p5 = a; }
void c68_p5(int a, unsigned b) { a %= b; g_p5 = a; }
void c69_p5(int a, long b) { a &= b; g_p5 = a; }
void c70_p5(char a, char b) { a += b; g_p5 = a; }
void c71_p5(unsigned char a) { a++; g_p5 = a; }
void c72_p5(short a) { --a; g_p5 = a; }
void c73_p5(long a) { a++; g_p5 = a; }
void c74_p5(unsigned long a) { a--; g_p5 = a; }
void c75_p5(int a) { a /= 1; g_p5 = a; }
void c76_p5(int a) { a *= 2; g_p5 = a; }
void c77_p5(int a) { a /= -4; g_p5 = a; }
void c78_p5(int a) { a %= 1; g_p5 = a; }
void c79_p5(long a) { a /= 8; g_p5 = a; }
void c80_p5(int a) { a /= 3; g_p5 = a; }
void c81_p5(int a) { a += 0; g_p5 = a; }
void c82_p5(int a) { a <<= 2; g_p5 = a; }
void c83_p5(int a, int b) { a = b += 1; g_p5 = a; }
void c84_p5(int a, int b) { a += b += 1; g_p5 = a; }
void c85_p5(int a, int b) { a += b++; g_p5 = a; }
void c86_p5(int a) { a += a; g_p5 = a; }
void c87_p5(int a) { a += f_p5(a); g_p5 = a; }
void c88_p5(int a, int b) { a += b && a; g_p5 = a; }
void c89_p5(int a, int b) { a += b ? 1 : 2; g_p5 = a; }
void c90_p5(char a, int b) { a += b ? 1 : 2; g_p5 = a; }
void c91_p5(char a, int b) { a += f_p5(b); g_p5 = a; }
void c92_p5(char a, long b) { a += f_p5(b) + b; g_p5 = a; }
void c93_p5(char* p, long b) { *p += f_p5(b) + b; }
void c94_p5(int* p) { *p += *p; }
void c95_p5(int* p, int* q) { *p++ += *q++; }
void c96_p5(void) { g_p5 += g_p5; }
void c97_p5(void) { g_p5++; ++g_p5; g_p5--; --g_p5; }
void c98_p5(void) { gs_p5.c++; ++gs_p5.c; }
void c99_p5(int i) { arr_p5[i]++; --arr_p5[i]; }
void c100_p5(void) { arr_p5[2] += 3; arr_p5[3]++; }
int d39_p6(int *p) { return p[0]++ + p[1]++; }
int d40_p6(int *p) { return p[p[0]++]++; }
int d41_p6(int *p, int *q) { return (*p)++ + (*q)--; }
int d42_p6(int *p) { int x = (*p)++; switch (x) { case 1: return 2; case 2: return (*p)--; } return 0; }
int d43_p6(int *p, int a) { switch (a) { case 1: return (*p)++; default: return 0; } }
int d44_p6(int *p, int a) { switch ((*p)++) { case 1: return a; default: return 0; } }
int d45_p6(int *p, int a) { return a ? (*p)++ : 0; }
int d46_p6(int *p, int a) { return a && (*p)++; }
int d47_p6(int *p, int a) { if ((*p)++) return a; return 0; }
int d48_p6(int *p, int a) { while ((*p)-- > a) f_p6(a); return 0; }
int d49_p6(int **pp) { return *(*pp)++; }
int d50_p6(int **pp) { return (**pp)++; }
int d51_p6(char **pp) { return *++*pp; }
int d52_p6(struct S_p6 *p) { return p->arr[p->a++]; }
void d53_p6(struct S_p6 *p) { p->a += p->b; p->c -= p->a; }
void d54_p6(struct S_p6 *p, int i) { p->arr[i] <<= 2; p->arr[i + 1] >>= 1; }
void d55_p6(struct S_p6 *p) { p->c *= p->a; p->a /= 2; p->b %= 4; }
void d56_p6(struct S_p6 *p) { p->a |= 1; p->b &= ~2; p->c ^= 3; }
void d57_p6(char *p, int v) { *p += v; *p -= 1; *p *= v; }
void d58_p6(unsigned short *p, long v) { *p += v; *p <<= v; }
void d59_p6(long *p, char v) { *p += v; *p >>= v; }
void d60_p6(int **pp, long n) { *pp += n; *pp -= 1; }
void d62_p6(int *p, int *q) { *p += *q += 1; }
long d64_p6(int *p) { return *p += 5; }
int d66_p6(char *p, int v) { return *p += v; }
int d67_p6(void) { return g_p6 += 2; }
int d68_p6(void) { return arr_p6[1] -= 2; }
int d69_p6(int i) { return arr_p6[i] *= 2; }
int d70_p6(void) { return gs_p6.b++; }
int d71_p6(void) { return ++gs_p6.b; }
long d72_p6(void) { return gs_p6.c--; }
int d73_p6(void) { return arr_p6[3]++; }
int d74_p6(int i) { return --arr_p6[i]; }
int *d75_p6(void) { return gp_p6++; }
int *d76_p6(void) { return ++gp_p6; }
int d77_p6(void) { return *gp_p6++; }
void d78_p6(int v) { *gp_p6++ = v; }
int d81_p6(int a) { int b = a; int *p = &b; (*p)++; return b; }
void e13_p7(int i) { fs_p7(i)->arr[i] += f_p7(i); }
int e14_p7(int i) { return fs_p7(i)->arr[f_p7(i)]++; }
void e21_p7(int i) { bytes_p7[i]++; shorts_p7[i]--; }
void e22_p7(int i) { bytes_p7[i] += 3; shorts_p7[i] *= 3; }
unsigned long e23_p7(void) { return ul_p7++; }
unsigned long e24_p7(void) { return ul_p7 += 2; }
unsigned long e25_p7(void) { return ul_p7 >>= 2; }
unsigned long e26_p7(unsigned long *p) { return *p /= 4; }
unsigned long e27_p7(unsigned long *p) { return *p %= 8; }
long e28_p7(long *p) { return *p /= 4; }
long e29_p7(long *p) { return *p %= 8; }
int e30_p7(int *p) { return *p /= 2; }
int e31_p7(int *p, int d) { return *p /= d; }
unsigned e32_p7(unsigned *p, unsigned d) { return *p %= d; }
char e33_p7(char *p) { return *p /= 2; }
unsigned char e34_p7(unsigned char *p) { return *p >>= 1; }
short e35_p7(short *p, int n) { return *p <<= n; }
int e36_p7(int *p, long n) { return *p <<= n; }
long e37_p7(long *p, int n) { return *p >>= n; }
int e38_p7(int *p, unsigned long n) { return *p += n; }
int e39_p7(int *p, long n) { return *p *= n; }
char e40_p7(char *p, long n) { return *p -= n; }
unsigned e41_p7(unsigned *p, int n) { return *p += n; }
long e42_p7(long *p, unsigned n) { return *p += n; }
int e50_p7(char *p) { while (*p) p++; return *p; }
int e51_p7(char *p) { int n = 0; while (*p++) n++; return n; }
void e52_p7(char *d, char *s) { while ((*d++ = *s++)) ; }
int e53_p7(int *p, int n) { int s = 0; for (int i = 0; i < n; i++) s += p[i]; return s; }
void e54_p7(int *p, int n) { for (int i = 0; i < n; ++i) p[i] = i; }
int e55_p7(int *p, int n) { int s = 0; while (n--) s += *p++; return s; }
int e56_p7(int *p, int n) { int s = 0; do { s += p[--n]; } while (n); return s; }
int e57_p7(struct S_p7 *p) { int s = 0; for (int i = 0; i < 4; i++) s += p->arr[i]; return s; }
long e58_p7(struct S_p7 *p, int n) { long s = 0; for (; n; n--, p++) s += p->c; return s; }
int e59_p7(int *p, int *e) { int s = 0; for (; p != e; p++) s += *p; return s; }
int e60_p7(int *p, int *e) { int s = 0; while (p < e) s += *p++; return s; }
void e69_p7(int *p, int i) { switch (i) { case 0: p[0] = 1; break; case 1: p[1]++; break; default: *p += i; } }
