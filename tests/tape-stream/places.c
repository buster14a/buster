// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3), slice 2: places the stream sink writes as the lowering does. Loads and stores through
// pointers, members of records and unions (nested, anonymous, through pointers and of globals), indexing of pointers,
// arrays and arrays of arrays, `&` of each and of locals, address constants of globals at constant offsets, pointer
// sums and differences of every element size, casts between pointers, and arrays decaying where they are used. The
// families come from the handoff's probes (buster-performance, tape-stream-places-wip-4191-2026-12-06): `_pN` names
// probe N's types, objects and functions, kept apart here.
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
int l1_p1(int* p) { return *p; }
void l2_p1(int* p, int v) { *p = v; }
int l3_p1(int* p, int i) { return p[i]; }
void l4_p1(int* p, int i, int v) { p[i] = v; }
int l5_p1(struct S_p1* s) { return s->b; }
void l6_p1(struct S_p1* s, int v) { s->b = v; }
int l7_p1(int i) { return arr_p1[i]; }
void l8_p1(int i, int v) { arr_p1[i] = v; }
int l9_p1(void) { return gs_p1.b; }
void l10_p1(int v) { gs_p1.b = v; }
int* l11_p1(void) { return &g_p1; }
int* l12_p1(int a) { int x = a; int* p = &x; return p; }
int l18_p1(int a) { return (f_p1(a), a); }
long l21_p1(struct S_p1* s) { return s->c + s->d; }
int l22_p1(char* p) { return *p; }
int l23_p1(int** p) { return **p; }
int l24_p1(int* p) { return p[2]; }
int* l25_p1(int* p, int i) { return &p[i]; }
int* l26_p1(struct S_p1* s) { return &s->b; }
int l29_p1(long* p, int i) { return p[i] != 0; }
int m1_p2(void) { return gs_p2.a; }
void m2_p2(int v) { gs_p2.a = v; }
long m3_p2(void) { return gs_p2.c; }
void m4_p2(long v) { gs_p2.c = v; }
int m5_p2(struct S_p2* s) { return s->a; }
void m6_p2(struct S_p2* s, int v) { s->a = v; }
int m7_p2(struct S_p2* s) { return s->next->b; }
void m8_p2(struct S_p2* s, int v) { s->next->b = v; }
int m9_p2(struct T_p2* t) { return t->s.b; }
void m10_p2(struct T_p2* t, int v) { t->s.b = v; }
int m11_p2(void) { return gt_p2.s.b; }
void m12_p2(int v) { gt_p2.s.b = v; }
int m13_p2(struct S_p2* s, int i) { return s->arr[i]; }
void m14_p2(struct S_p2* s, int i, int v) { s->arr[i] = v; }
int m15_p2(struct S_p2* s) { return s->arr[2]; }
int m16_p2(struct S_p2* s, int i) { return s[i].b; }
int m17_p2(void) { return arr_p2[3]; }
void m18_p2(int v) { arr_p2[3] = v; }
int m19_p2(long i) { return arr_p2[i]; }
int m20_p2(unsigned i) { return arr_p2[i]; }
int m21_p2(char i) { return arr_p2[i]; }
int m22_p2(int* p) { return *(p + 1); }
int m23_p2(int* p, int i) { return *(p + i); }
int m24_p2(void) { return *gp_p2; }
void m25_p2(int v) { *gp_p2 = v; }
int m26_p2(void) { return gp_p2[1]; }
char m27_p2(struct S_p2* s) { return s->d; }
void m28_p2(struct S_p2* s, int v) { s->d = v; }
int m29_p2(struct S_p2* s) { return s->e + s->h; }
int* m30_p2(void) { return arr_p2; }
int* m31_p2(void) { return &arr_p2[2]; }
int* m32_p2(int i) { return &arr_p2[i]; }
long* m33_p2(struct S_p2* s) { return &s->c; }
int* m34_p2(void) { return &gs_p2.b; }
int m35_p2(int a) { int* p = &a; return *p; }
int m36_p2(int a) { int x = a; int* p = &x; *p = 3; return x; }
int a1_p3(void) { return arr_p3[0]; }
int* a2_p3(int* p) { return p - 1; }
int* a3_p3(int* p, int i) { return i + p; }
long a4_p3(int* p, int* q) { return p - q; }
long a5_p3(char* p, char* q) { return p - q; }
long a6_p3(struct S_p3* p, struct S_p3* q) { return p - q; }
int a7_p3(void) { return *&g_p3; }
void a8_p3(int v) { *&g_p3 = v; }
int a9_p3(void) { return (&gs_p3)->b; }
void a10_p3(int v) { (&gs_p3)->b = v; }
int a11_p3(void) { return *arr_p3; }
void a12_p3(int v) { *arr_p3 = v; }
int a13_p3(void) { return sarr_p3->b; }
int a14_p3(void) { return sarr_p3[1].b; }
void a15_p3(int v) { sarr_p3[1].b = v; }
int* a16_p3(void) { return &sarr_p3[1].b; }
char* a19_p3(void) { return (char*)&g_p3; }
char* a20_p3(void) { return (char*)arr_p3 + 1; }
int a21_p3(int* p) { return *(char*)p; }
int a62_p3(int a[], int i) { return a[i]; }
int a63_p3(int i, int j) { return m_p3[i][j]; }
int a64_p3(void) { return m_p3[1][2]; }
int a65_p3(int i) { return m_p3[i][2]; }
int a66_p3(int j) { return m_p3[1][j]; }
int a67_p3(int* p) { return p == &g_p3; }
int a68_p3(int x) { int* p = &x; int* q = &x; return *p + *q; }
int a69_p3(int x) { return *&x; }
void a70_p3(int* p, int* q, int v) { *p = *q = v; }
void a71_p3(int v) { gs_p3.a = gs_p3.b = v; }
int* a72_p3(int* p) { return &*p; }
int* a73_p3(int* p) { return &p[2]; }
int* a74_p3(struct S_p3* p) { return &p->arr[1]; }
int a75_p3(int* p, unsigned char i) { return p[i]; }
int a76_p3(int* p) { return p[-1]; }
void a77_p3(char c) { *gp_p3 = c; }
void a78_p3(int i, int j) { arr_p3[i] = arr_p3[j]; }
void a79_p3(struct S_p3* p, int v) { p->h = v; }
int a80_p3(int* p, int v) { if ((*p = v)) return 1; return 0; }
int a82_p3(int* p, int i) { return *(p + i + 1); }
int a83_p3(int* p) { return p[1] + p[2]; }
int a95_p3(void) { return gc_p3; }
void a96_p3(int v) { gc_p3 = v; }
int a98_p3(int* p) { return !*p; }
int a99_p3(struct S_p3* s) { return s->next && s->next->a; }
int a100_p3(struct S_p3* s, int i) { return i ? s->a : s->b; }
void c1_p5(void) { ((int*)&gs_p5)[1] = 0; }
int c2_p5(void) { return *((int*)&gs_p5 + 1); }
char c5_p5(void) { return *(char*)&g_p5; }
char c6_p5(void) { return ((char*)&g_p5)[1]; }
void c7_p5(void) { ((char*)&g_p5)[1] = 0; }
int c8_p5(void) { return ((struct S_p5*)&gs_p5)->b; }
void c9_p5(void) { *(int*)&gs_p5.c = 1; }
void* c12_p5(void) { return &g_p5; }
void* c13_p5(void) { return (void*)arr_p5; }
int c17_p5(int a, int* p) { return a + *p; }
void c19_p5(int a) { (void)a; }
void c20_p5(int* p) { (void)*p; }
int c21_p5(int* p, int* q, int c) { return *(c ? p : q); }
int c22_p5(int* p, int c) { return c ? *p : 0; }
int c23_p5(int* p, int c) { return c && *p; }
int c24_p5(int* p) { if (*p) return 1; return 0; }
int c25_p5(struct S_p5* s) { return s->a && s->b; }
int c26_p5(int* p) { return !*p; }
int c27_p5(int* p) { return -*p; }
int c28_p5(int* p) { return ~*p; }
int c29_p5(int* p) { return f_p5(*p); }
int c30_p5(int* p, int i) { return f_p5(p[i]); }
int c31_p5(void) { return f_p5(gs_p5.b); }
int c32_p5(void) { return f_p5(arr_p5[1]) + f_p5(g_p5); }
void c33_p5(int* p) { *p = f_p5(*p); }
int c34_p5(int* p) { return *p ? *p : 1; }
int c37_p5(int* p) { switch (*p) { case 1: return 5; default: return 6; } }
int c41_p5(void) { return arr_p5[g_p5]; }
int c42_p5(void) { return arr_p5[arr_p5[1]]; }
void c43_p5(void) { arr_p5[arr_p5[1]] = arr_p5[arr_p5[2]]; }
void c44_p5(int v) { arr_p5[0] = arr_p5[1] = v; }
int c45_p5(int v) { return arr_p5[0] = v; }
int c46_p5(int v) { return (arr_p5[0] = v) + 1; }
int c47_p5(int* p) { return *p = 5; }
char c48_p5(char* p, int v) { return *p = v; }
int c49_p5(char* p, int v) { return *p = v; }
int c50_p5(char* p, int v) { return (*p = v) + 1; }
int d1_p6(struct A_p6 *p) { return p->y; }
int d2_p6(struct A_p6 *p) { return p->z + p->u; }
long d3_p6(struct A_p6 *p) { return p->w; }
int d4_p6(void) { return ga_p6.z; }
void d5_p6(int v) { ga_p6.y = v; }
long d6_p6(union U_p6 *p) { return p->l + p->i; }
char d7_p6(union U_p6 *p, int i) { return p->c[i]; }
void d8_p6(long v) { gu_p6.l = v; }
int d9_p6(void) { return gu_p6.c[3]; }
int d10_p6(struct N_p6 *p) { return p->s.b; }
int d11_p6(struct N_p6 *p) { return p->p->b; }
int d12_p6(struct N_p6 *p) { return p->next->next->s.arr[2]; }
int d13_p6(struct N_p6 *p, int i, int j) { return p->m[i][j]; }
int d14_p6(int i, int j) { return m2_p6[i][j]; }
int d15_p6(int i) { return m2_p6[1][i]; }
int d16_p6(int i) { return m2_p6[i][2]; }
int d17_p6(void) { return m2_p6[1][2]; }
int *d18_p6(int i) { return m2_p6[i]; }
int *d19_p6(void) { return m2_p6[2]; }
int d20_p6(void) { return gn_p6.m[1][2]; }
int d21_p6(int i) { return gn_p6.s.arr[i]; }
int d22_p6(void) { return gn_p6.p->a; }
int d23_p6(void) { return gn_p6.next->s.b; }
void d24_p6(int v) { gn_p6.next->p->b = v; }
int d29_p6(int a, int b) { return (f_p6(a), f_p6(b)); }
int *d31_p6(int a) { return a ? &g_p6 : arr_p6; }
int *d32_p6(int a) { return a ? &arr_p6[2] : &gs_p6.b; }
int *d33_p6(int a, int *p) { return a ? p : &g_p6; }
int *d34_p6(int a, int *p) { return a ? arr_p6 : p; }
int *d35_p6(int a) { return a ? gp_p6 : 0; }
int d36_p6(int a) { return *(a ? &g_p6 : arr_p6); }
void d37_p6(int a, int v) { *(a ? &g_p6 : gp_p6) = v; }
int d38_p6(int a, int *p) { return (a ? p : arr_p6)[2]; }
void d61_p6(int *p, int *q) { *p = *q = 0; }
int d63_p6(int *p) { return *p = 5; }
char d65_p6(char *p, int v) { return *p = v; }
int d79_p6(int a) { int *p = &a; return *p; }
int d80_p6(int a) { int *p = &a; *p = 3; return a; }
long d82_p6(int a, int b) { return &a - &b; }
int d83_p6(int a) { return *&a; }
int d84_p6(int a) { return (&a)[0]; }
int d85_p6(int *p) { return *&*p; }
int *d86_p6(int *p) { return &*p; }
int *d87_p6(int *p, int i) { return &p[i]; }
int *d88_p6(struct S_p6 *p) { return &p->b; }
int *d89_p6(struct S_p6 *p, int i) { return &p->arr[i]; }
long *d90_p6(struct S_p6 *p) { return &p->c; }
int *d91_p6(struct S_p6 *p) { return p->arr; }
int *d92_p6(struct S_p6 *p) { return p->arr + 1; }
int d93_p6(struct S_p6 *p) { return *p->arr; }
int d94_p6(struct S_p6 *p) { return p->arr[0]; }
int d95_p6(struct S_p6 *p) { return (*p).b; }
int d96_p6(struct S_p6 *p) { return p[1].b; }
int d97_p6(struct S_p6 *p, int i) { return p[i].arr[1]; }
int d98_p6(struct S_p6 *p) { return (p + 1)->a; }
int d99_p6(struct S_p6 *p) { return (&p[2])->b; }
int d100_p6(struct S_p6 *p, struct S_p6 *q) { return (int)(p - q); }
void e1_p7(void) { take_p7(&g_p7); }
void e2_p7(void) { take_p7(arr_p7); }
void e3_p7(void) { take_p7(&arr_p7[3]); }
void e4_p7(void) { takes_p7(&gs_p7); }
void e5_p7(void) { takes_p7(sarr_p7); }
void e6_p7(void) { takes_p7(&sarr_p7[2]); }
void e7_p7(int a) { take_p7(&a); }
int e8_p7(int a) { take_p7(&a); return a; }
int e9_p7(int i) { return fp_p7(i)[1]; }
int e10_p7(int i) { return *fp_p7(i); }
int e11_p7(int i) { return fs_p7(i)->b; }
void e12_p7(int i) { fs_p7(i)->c = i; }
int e15_p7(int i) { return sarr_p7[i].b; }
int e16_p7(void) { return sarr_p7[2].arr[1]; }
void e17_p7(int i, int v) { sarr_p7[i].arr[i] = v; }
int e18_p7(int i) { return bytes_p7[i]; }
int e19_p7(int i) { return shorts_p7[i] + bytes_p7[i + 1]; }
void e20_p7(int i, int v) { bytes_p7[i] = v; shorts_p7[i] = v; }
int e43_p7(int a, int *p) { return a + *p; }
int e44_p7(int a, int *p) { return *p + a; }
int e45_p7(int a, int *p, int *q) { return *p + *q * a; }
int e46_p7(int *p) { return -*p; }
int e47_p7(int *p) { return ~*p; }
int e48_p7(int *p) { return !*p; }
int e49_p7(char *p) { return *p == 'a' || *p == 'b'; }
int e61_p7(int *p) { return p ? *p : 0; }
int e62_p7(int *p) { return p && *p; }
int e63_p7(int *p) { if (!p) return 0; return *p; }
int e64_p7(struct S_p7 *p) { return p && p->a && p->b; }
int e65_p7(struct S_p7 *p) { return p->a ? p->b : p->arr[0]; }
int e66_p7(struct S_p7 *p) { return p->a < p->b; }
int e67_p7(struct S_p7 *p, struct S_p7 *q) { return p->a == q->a && p->c == q->c; }
int e68_p7(int *p, int i) { switch (p[i]) { case 0: return 1; case 1: return p[0]; } return 2; }
int e70_p7(unsigned *p) { return *p > 3u; }
long e71_p7(int *p) { return (long)*p; }
char e72_p7(int *p) { return (char)*p; }
unsigned e73_p7(char *p) { return (unsigned)*p; }
unsigned long e74_p7(unsigned char *p) { return *p; }
long e75_p7(short *p) { return *p; }
int *e76_p7(long *p) { return (int *)*p; }
long e77_p7(int **p) { return (long)*p; }
void e78_p7(int *p, long v) { *p = v; }
void e79_p7(char *p, long v) { *p = v; }
void e80_p7(long *p, int v) { *p = v; }
void e81_p7(long *p, unsigned v) { *p = v; }
void e82_p7(unsigned long *p, char v) { *p = v; }
void e83_p7(int **p, int *v) { *p = v; }
void e84_p7(int **p) { *p = 0; }
void e85_p7(int **p) { *p = arr_p7; }
void e86_p7(int **p) { *p = &g_p7; }
void e87_p7(void **p, int *v) { *p = v; }
void e88_p7(char *p) { *p = 'x'; }
void e89_p7(short *p) { *p = -1; }
void e90_p7(long *p) { *p = 1; }
void e91_p7(unsigned long *p) { *p = -1; }
void e92_p7(int *p) { p[1] = p[0]; }
void e93_p7(int *p) { p[1] = p[0] + 1; }
void e94_p7(int *p, int *q) { *p = *q; }
void e95_p7(char *p, int *q) { *p = *q; }
void e96_p7(int *p, char *q) { *p = *q; }
void e97_p7(long *p, int *q) { *p = *q; }
void e98_p7(struct S_p7 *p, struct S_p7 *q) { p->a = q->b; p->c = q->a; }
void e99_p7(void) { gs_p7.a = gs_p7.b; gs_p7.c = arr_p7[1]; }
void e100_p7(void) { arr_p7[0] = arr_p7[1] = arr_p7[2]; }
char* void_step_p0(void* p) { return (char*)(p + 1); }
// A conditional or a logical operator on an object not read yet, under an operand converted late.
long cond_object_p0(int a, long b) { return arr_p1[a] + (gs_p1.d ? 1 : b); }
long cond_member_p0(int a, long b) { return a + (sarr_p3[1].a ? 1 : b); }
long cond_through_p0(int a, long b, int *p) { return p[a] + (*p ? 1 : b); }
long logic_object_p0(int a, long b) { return a + (gs_p1.d && b); }
