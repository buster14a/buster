// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Assignments, compound assignments, ++ and -- as operands (#5751): the operand has the object's type and its value after
// the conversion (C17 6.5.16p3, 6.5.16.2p3, 6.5.2.4p2, 6.5.3.1p2). An object whose address was in the result's register
// kept its value in r11, which the conversion of the right side, the 1.0 of a step or the other operand then overwrote.
// The objects are double, float and _Bool, by name, through a pointer, as a member, an element and a local; the right
// sides have every arithmetic type, and the operand has up to three others waiting to its left.
// assign_operand_main.c prints each value.

typedef struct { unsigned long w : 40; unsigned long h : 24; } Bits;
typedef struct { int pad; double d; float f; _Bool b; } Objects;

void ao_report(const char* text, double value, double object);

double d, d4[4], d2;
float f, f4[4], f2;
_Bool b, b4[4];
signed char c, c2;
unsigned short s, s2;
int i, i2;
long l, l2;
Objects o;
Bits bits = {0x9000000001, 5};
int vi = -7, k = 1;
unsigned vu = 4000000001u;
long vl = -9000000000000000001;
unsigned long vul = 0xc000000000000401;
signed char vc = -3;
_Bool vb = 1;
float vf = 0.75f;
double vd = 2.5;
long double vld = 1.25L;
volatile double zero;
double value;

int call(int x) { return x; }

static void set(void)
{
    d = d4[1] = o.d = 0.5;
    f = f4[1] = o.f = 1.5f;
    b = b4[1] = o.b = 0;
    d2 = 2.25;
    f2 = 3.5f;
    c = c2 = 4;
    s = s2 = 5;
    i = i2 = 6;
    l = l2 = 7;
}

// Each E alone on either side, beside operands that are computed, assigned and stepped, and below two and three others.
#define R(L, INIT, X) (set(), INIT, value = (double)(X), ao_report(#X, value, (double)(L)))
#define USE(L, INIT, E)                                                                                                \
    R(L, INIT, 1 + (E));                                                                                               \
    R(L, INIT, (E) + 1);                                                                                               \
    R(L, INIT, vd * 2 - (E));                                                                                          \
    R(L, INIT, (l2 = 3) - (E));                                                                                        \
    R(L, INIT, (E) - (d2 += 2));                                                                                       \
    R(L, INIT, f2++ + (E));                                                                                            \
    R(L, INIT, i2++ * 2 + (E));                                                                                        \
    R(L, INIT, (E) < vd);                                                                                              \
    R(L, INIT, (vi | 1) * ((c2 | 1) - (E)));                                                                           \
    R(L, INIT, (vi | 1) * ((c2 | 1) + ((i2 | 1) - (E))))

#define STEPS(L, INIT) USE(L, INIT, ++L); USE(L, INIT, (L)++); USE(L, INIT, --L); USE(L, INIT, (L)--)
#define RIGHT(L, INIT, OP)                                                                                             \
    USE(L, INIT, L OP vi); USE(L, INIT, L OP vu); USE(L, INIT, L OP vul); USE(L, INIT, L OP vc); USE(L, INIT, L OP vf); \
    USE(L, INIT, L OP vd); USE(L, INIT, L OP 2); USE(L, INIT, L OP 0.5); USE(L, INIT, L OP call(3)); USE(L, INIT, L OP vld)
#define ARITH(L, INIT) RIGHT(L, INIT, =); RIGHT(L, INIT, +=); RIGHT(L, INIT, *=); USE(L, INIT, L -= vl); USE(L, INIT, L /= vb); \
    USE(L, INIT, L = bits.w); USE(L, INIT, L += bits.w); USE(L, INIT, L -= bits.h); STEPS(L, INIT)
#define BOOL(L, INIT) RIGHT(L, INIT, =); USE(L, INIT, L = bits.w); USE(L, INIT, L += vf); USE(L, INIT, L -= 0.5);      \
    USE(L, INIT, L *= vd); USE(L, INIT, L /= vld); USE(L, INIT, L += vi); USE(L, INIT, L = zero / zero); STEPS(L, INIT)

static void d_name(void) { ARITH(d, (void)0); }
static void d_pointer(double* p) { ARITH(*p, (void)0); }
static void d_member(Objects* p) { ARITH(p->d, (void)0); }
static void d_element(int n) { ARITH(d4[n], (void)0); }
static void d_local(void) { double x; ARITH(x, x = 0.5); }
static void f_name(void) { ARITH(f, (void)0); }
static void f_pointer(float* p) { ARITH(*p, (void)0); }
static void f_member(Objects* p) { ARITH(p->f, (void)0); }
static void f_element(int n) { ARITH(f4[n], (void)0); }
static void f_local(void) { float x; ARITH(x, x = 1.5f); }
static void b_name(void) { BOOL(b, (void)0); }
static void b_pointer(_Bool* p) { BOOL(*p, (void)0); }
static void b_member(Objects* p) { BOOL(p->b, (void)0); }
static void b_element(int n) { BOOL(b4[n], (void)0); }
static void b_local(void) { _Bool x; BOOL(x, x = 0); }

// The helper that converts an __int128 may write every register the caller doesn't save, and both halves count for _Bool.
static void wide(__int128 q, unsigned __int128 uq)
{
    USE(d, (void)0, d = q); USE(d, (void)0, d += uq); USE(f, (void)0, f = uq); USE(f, (void)0, f *= q);
    USE(b, (void)0, b = q); USE(b, (void)0, b = uq); USE(*&o.d, (void)0, *&o.d -= q); USE(b4[k], (void)0, b4[k] = q);
    R(d, (void)0, (vi | 1) * ((c2 | 1) + ((i2 | 1) - (double)q)));
}

// Two assignments of one operator, each a conversion, and unsigned long results from floating values past LONG_MAX.
static void pairs(int x, int y, unsigned long u)
{
#define PAIR(A, B) R(A, (void)0, (A = x) - (B = y)); R(B, (void)0, (A = x) ^ (B = y)); R(A, (void)0, (A += x) | (B -= y)); \
    R(A, (void)0, A++ - (B = y)); R(B, (void)0, (A = x) + --B)
#define PAIRS(A) PAIR(A, c); PAIR(A, s); PAIR(A, i); PAIR(A, l); PAIR(A, b)
    PAIRS(c2); PAIRS(s2); PAIRS(i2); PAIRS(l2);
    R(s, (void)0, (s = 0) < ((x | 0) == i));
    R(u, u = 1, 1 + (u = vd * 5e18)); R(u, u = 1, 1 + (u = vf * 4)); R(u, u = 1, (l = x) + (u += vd * 5e18) / 2);
    R(d, (void)0, 1 + !(d -= 0.5)); R(d, (void)0, !(d = zero / zero) + 1); R(f, (void)0, 1 + !(f -= 1.5f));
    R(f, (void)0, (l = x) - !(f = zero / zero)); R(f, (void)0, (l = x) - !(f *= 0)); R(d, (void)0, 1 + !(d -= x));
    R(d, (void)0, (d = x) - (f = y)); R(f, (void)0, (d *= x) - (f /= y)); R(d, (void)0, d++ * f--); R(f, (void)0, ++d / --f);
}

void ao_run(void)
{
    __int128 q = 5;
    d_name(); d_pointer(&d); d_member(&o); d_element(k); d_local();
    f_name(); f_pointer(&f); f_member(&o); f_element(k); f_local();
    b_name(); b_pointer(&b); b_member(&o); b_element(k); b_local();
    q <<= 64;
    wide(q, (unsigned __int128)q << 60);
    wide(-3, 9);
    pairs(3, 1, 1);
    pairs(-300, 70000, 2);
}
