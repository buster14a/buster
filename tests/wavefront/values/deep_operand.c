// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Operands and the addresses of pending assignment targets with up to 12 others waiting to their left (#5852). From the
// sixth on they have rdx, rcx and rax, which a shift, a division, a conversion and the code of a subscript write; the
// fourth and fifth have rsi and rdi, which the operations on __int128 write. deep_operand_main.c prints each value.

typedef struct { unsigned long w : 40; int x : 7; } Bits;
typedef struct { long a; int b; } Pair;
typedef struct { int c[9]; } Nine;
typedef int V4 __attribute__((vector_size(16)));

void do_report(const char* text, double value, double object);

int a, b, c, d, e, f;
int vi = 17, vj = 5, k = 1, n;
unsigned vu = 77;
long vl = 1234567;
double vd = 2.5;
long double vld = 3.25L;
__int128 q, vq, wq, gq;
int ga[8] = {1, 2, 4, 8, 16, 32, 64, 128};
Bits bits;
Pair pair, pairs[2] = {{9, 4}, {70, 5}}, *pp = pairs;
Nine nine, nines = {{1, 2, 3, 4, 5, 6, 7, 8, 9}}, *pn = &nines;
V4 v, vv = {3, 5, 7, 9};
_Complex double z = 1.5;
int g_i, *p_i = &g_i;
unsigned char g_c, *p_c = &g_c;
long g_l, *p_l = &g_l;
_Bool g_b, *p_b = &g_b;
double g_d, *p_d = &g_d;
float g_f, *p_f = &g_f;
long double g_ld, *p_ld = &g_ld;
__int128 g_q, *p_q = &g_q;
_Atomic int g_a, *p_a = &g_a;
int e_i[2];
double value;

int call(int x, long y) { return x * 5 - (int)y; }

static void set(void)
{
    g_i = g_c = g_l = g_d = g_f = g_ld = g_q = g_a = e_i[1] = 9;
    g_b = 1;
    n = 4;
    bits.w = 5;
    bits.x = 6;
    pair = pairs[0];
    nine = nines;
    v = vv;
    gq = 7;
}

// E with 0 to 12 operands waiting.
#define W4(E) ((vj | 1) * ((vi & 2) + ((vu ^ 3) - ((vj + 4) ^ (E)))))
#define R(L, E) (set(), value = (double)(E), do_report(#E, value, (double)(L)))
#define DEPTHS(L, E)                                                                                                   \
    R(L, E);                                                                                                           \
    R(L, vj * (E));                                                                                                    \
    R(L, vj * (vi + (E)));                                                                                             \
    R(L, vj * (vi + (vu - (E))));                                                                                      \
    R(L, W4(E));                                                                                                       \
    R(L, W4(vj * (E)));                                                                                                \
    R(L, W4(vj * (vi + (E))));                                                                                         \
    R(L, W4(vj * (vi + (vu - (E)))));                                                                                  \
    R(L, W4(W4(E)));                                                                                                   \
    R(L, W4(W4(vj * (E))));                                                                                            \
    R(L, W4(W4(vj * (vi + (E)))));                                                                                     \
    R(L, W4(W4(W4(E))));                                                                                               \
    R(L, (vl | 1) - ((vq + 2) ^ ((vu ^ 3) + ((wq | 4) & (long)(E)))));                                                 \
    R(L, (vd + 1) - ((vld * 2) + ((vi + 3) * (E))))

#define RIGHT(L, OP)                                                                                                   \
    DEPTHS(L, (long)(L OP vi / vj)); DEPTHS(L, (long)(L OP vi << vj)); DEPTHS(L, (long)(L OP (int)(vq / wq)));         \
    DEPTHS(L, (long)(L OP call(vi, vj))); DEPTHS(L, (long)(L OP ga[vi / vj])); DEPTHS(L, (long)(L OP n++))
#define FLOATS(L) RIGHT(L, =); RIGHT(L, +=); RIGHT(L, *=); DEPTHS(L, (long)(L -= vd * 0.5)); DEPTHS(L, (long)(L /= vld)); \
    DEPTHS(L, (long)++L); DEPTHS(L, (long)(L)--)
#define INTEGERS(L)                                                                                                    \
    RIGHT(L, =); RIGHT(L, +=); RIGHT(L, ^=); DEPTHS(L, (long)(L *= vi % vj)); DEPTHS(L, (long)(L /= vj));             \
    DEPTHS(L, (long)(L %= vj)); DEPTHS(L, (long)(L <<= vj - 2)); DEPTHS(L, (long)(L >>= vi - 15));                     \
    DEPTHS(L, (long)++L); DEPTHS(L, (long)(L)--)

static void chains(void)
{
    a = b = c = d = e = f = vi / vj;
    do_report("a = b = c = d = e = f = vi / vj", a * 100000.0 + b * 10000 + c * 1000 + d * 100 + e * 10 + f, 0);
    a = b = c = d = e = f = g_i = e_i[k] = vi + vj;
    do_report("eight targets, vi + vj", (a == 22) + (b == 22) + (c == 22) + (d == 22) + (e == 22) + (f == 22) + (g_i == 22) + (e_i[1] == 22), 0);
    a = b = c = d = e = f = g_i = e_i[k] = *p_l = 3;
    do_report("nine targets, 3", a + b + c + d + e + f + g_i + e_i[1] + g_l, 0);
    g_d = a = g_l = *p_c = b = g_f = e_i[k] = c = g_q = g_a = vi << vj;
    do_report("ten targets of mixed types, vi << vj", g_d + a + g_l + g_c + b + g_f + e_i[1] + c + (double)g_q + g_a, 0);
}

static void integers(void)
{
    INTEGERS(g_i); INTEGERS(*p_c); INTEGERS(g_l); INTEGERS(e_i[k]); INTEGERS(g_q); INTEGERS(*p_q); INTEGERS(bits.w);
}

// buster-wf-opt leaves these two functions to -O0's code.
static void atomics(void)
{
    INTEGERS(g_a);
}

static void complexes(void)
{
    DEPTHS(__real__ z, (long)__real__ (z + vi / vj));
}

static void floats(void)
{
    // Values wait in rsi and rdi in the first rows, so a conversion that changes those gives a wrong value.
    R(0, W4((long)(__int128)vd)); R(0, W4((long)(__int128)g_f)); R(0, W4((vj | 1) * (long)(__int128)vd));
    DEPTHS(0, (long)(__int128)vd); DEPTHS(0, (long)(__int128)g_f);
    FLOATS(g_d); FLOATS(*p_d); FLOATS(g_f); FLOATS(g_ld);
    RIGHT(g_b, =); RIGHT(*p_b, +=); DEPTHS(g_b, (long)(g_b = vd)); DEPTHS(bits.x, (long)(bits.x = vi / vj));
    DEPTHS(g_q, (long)(g_q = vd)); DEPTHS(g_q, (long)(g_q = g_f)); DEPTHS(g_q, (long)(g_q = -vd * 9));
    DEPTHS(g_q, (long)(g_q += vd)); DEPTHS(*p_q, (long)(*p_q -= vld));
}

static void operands(void)
{
    DEPTHS(0, vi / vj); DEPTHS(0, vi % vj); DEPTHS(0, vl << vj); DEPTHS(0, vl >> vj); DEPTHS(0, vu / 3); DEPTHS(0, ga[vi / vj]);
    DEPTHS(0, (long)(vq / wq)); DEPTHS(0, (long)(vq ^ (wq ^ (gq & vq)))); DEPTHS(0, (long)(vq >> vj)); DEPTHS(0, vq < wq);
    DEPTHS(0, (long)(vld * vi)); DEPTHS(0, (vi % 3)[ga]); DEPTHS(0, vi ? vl / vj : vl << vj); DEPTHS(0, vi / vj || vl);
    DEPTHS(0, ({ int z = vi / vj; z << 1; })); DEPTHS(0, pp[vi / 9].b); DEPTHS(0, call(vi / vj, vl << 1));
    DEPTHS(pair.b, (pair = *pp).a / vj); DEPTHS(nine.c[3], (nine = *pn).c[vi / vj]); DEPTHS(v[3], (v = v * vv)[vi / vj]);
    DEPTHS(v[1], (v + (v ^ (vv & v)))[1]);
    DEPTHS(v[2], (v + v / vv)[2]); DEPTHS(v[1], (v + v * (vi / vj))[1]);
}

// A right operand that an unsequenced step left in the scratch register, with nothing waiting.
static void steps(double* x, float* y, unsigned char* s, _Bool* t)
{
    R(g_d, *x -= (*s)++); R(g_d, *x *= (*t)--); R(g_f, *y += (*s)--); R(g_f, *y /= (*y == 9) + (*s)++); R(g_ld, *p_ld -= (*s)++);
}

void do_run(void)
{
    q = 9;
    q ^= wq ^ (vq & q);
    vq = ((__int128)3 << 70) + 9;
    wq = ((__int128)1 << 66) + 5;
    chains();
    integers();
    atomics();
    complexes();
    floats();
    operands();
    steps(p_d, p_f, p_c, p_b);
}
