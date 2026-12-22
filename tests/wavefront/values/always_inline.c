// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls of always_inline functions, which are expanded where they stand (#5830): parameters and results of every kind of
// type, the names that the caller and the body share, and arguments the body changes or takes the address of. R gives each
// call three places: alone, right of a call whose result is live, and as an argument beside another. always_inline_main.c
// prints each line. AI functions are static here, and those of one statement are expanded. always_inline_needed.c makes
// them C17 inline definitions without an external one, so that every one of them is. KEPT functions are always called.
#include <stdarg.h>
#include <stddef.h>
#include <string.h>

#define KEPT static inline __attribute__((always_inline))
#ifdef AI_NEEDED
#define AI inline __attribute__((always_inline))
#else
#define AI KEPT
#endif

typedef struct { char c[3]; } S3;
typedef struct { int a, b; } S8;
typedef struct { long a; double d; } S16;
typedef struct { float x, y, z; } F12;
typedef struct { long a[5]; short z; } S48;
typedef struct { long double l; } SL;
typedef int V4 __attribute__((vector_size(16)));
typedef double D4 __attribute__((vector_size(32)));
typedef unsigned char B64 __attribute__((vector_size(64)));
typedef enum { E0, E1 = 7, E2 = -3 } En;
typedef unsigned int Word;

void ai_report(const char* text, double alone, double after_call, double beside);
int ai_id(int x);
V4 ai_change(V4* p);
int ai_change_struct(S48* p);
double ai_pair(double x, double y);
void ai_store(int* p, int v);

int (*ai_pick(int (*f)(int)))(int);
int ai_g = 11;
_Complex double ai_z;
int ai_seq;
volatile int ai_vol = 5;
static int ai_reads;

#define R(...) \
    do \
    { \
        int i = 1; \
        const double alone = (double)(__VA_ARGS__); \
        i = 1; \
        const double after_call = ai_id(3) + (__VA_ARGS__) * 2; \
        i = 1; \
        const double beside = ai_pair(4.5, (double)(__VA_ARGS__)); \
        ai_report(#__VA_ARGS__, alone, after_call, beside + i); \
    } while (0)

AI signed char r_sc(int x) { return x; }
AI unsigned char r_uc(int x) { return x; }
AI short r_s(int x) { return x; }
AI unsigned short r_us(int x) { return x; }
AI int r_i(long x) { return x; }
AI unsigned r_u(long x) { return x; }
AI long r_l(int x) { return x; }
AI unsigned long r_ul(int x) { return x; }
AI _Bool r_b(int x) { return x; }
AI _Bool r_bp(const void* x) { return x; }
AI float r_f(double x) { return x; }
AI double r_d(float x) { return x; }
AI int r_fi(double x) { return x; }
KEPT long double r_ld(double x) { return x; }
KEPT __int128 r_128(long x) { return (__int128)x << 60; }
AI En r_e(int x) { return x; }
AI const char* r_str(void) { return "expanded"; }
AI int r_const(void) { return 42; }
AI long p_mix(signed char a, unsigned char b, short c, unsigned short d, unsigned e, long f, _Bool g, float h, double k)
{
    return a + b * 3L + c * 5L + d * 7L + e * 11L + f * 13L + g * 17L + (long)(h * 4) + (long)(k * 8);
}
AI double p_wide(__int128 a, long double b, _Complex double c) { return (double)(a >> 60) + (double)b + __real__ c * __imag__ c; }

void ai_scalars(void)
{
    R(r_sc(200 + i)); R(r_uc(-3 + i)); R(r_s(40000 + i)); R(r_us(-9 + i)); R(r_i((1L << 32) + 5 + i)); R(r_u(-(long)i));
    R(r_l(-i)); R(r_ul(-i) / 3); R(r_b(256 * i)); R(r_b(i - 1)); R(r_bp(&i)); R(r_f(0.1 * i)); R(r_d(0.1f * i)); R(r_fi(-2.9 * i));
    R(r_ld(1.5 * i)); R((double)(r_128(3 * i) >> 58)); R(r_e(E2 * i)); R(r_str()[3] + i); R(r_const() + i); R(r_uc(r_sc(r_us(70000 + i))));
    R(p_mix(300 * i, -1, 70000, -2, -3, -4, 8, 0.75, 0.125)); R(p_mix(i, i + 1, i + 2, i + 3, i + 4, i + 5, i + 6, i + 7, i + 8));
    __real__ ai_z = 3;
    __imag__ ai_z = 2;
    R(p_wide((__int128)i << 62, 2.5L, ai_z)); R(p_wide(i, i, i)); R(r_i(i++) * 10 + i); R(r_i((i += 4, i * 3)));
}

AI S3 m3(int x) { return (S3){ { x, x + 1, x + 2 } }; }
AI S8 m8(int x) { S8 s = { x, x * 2 }; s.b += 1; return s; }
AI S16 m16(long x) { return (S16){ x, x / 4.0 }; }
AI F12 m12(float x) { F12 f; f.x = x; f.y = x * 2; f.z = x * 3; return f; }
AI S48 m48(long x) { return (S48){ { x, x + 1, x + 2, x + 3, x + 4 }, 9 }; }
AI SL ml(double x) { return (SL){ x }; }
AI int u3(S3 s) { return s.c[0] * 100 + s.c[1] * 10 + s.c[2]; }
AI int u8(S8 s) { return s.a * 100 + s.b; }
AI double u16(S16 s) { return s.a + s.d; }
AI float u12(F12 s) { return s.x + s.y * s.z; }
AI long u48(S48 s) { return s.a[0] + s.a[4] * s.z; }
AI double ul(SL s) { return s.l * 2; }
AI S48 same48(S48 s) { return s; }
AI S8 same8(S8 s) { return s; }
AI long spoil48(S48 s) { s.a[0] = -1000; s.a[4] = 1; return s.a[0] + s.a[4] + s.z; }
AI long* first48(S48* s) { return s->a; }

void ai_structs(void)
{
    S48 b = m48(20);
    S8 t = { 4, 5 };
    const S48* bp = &b;
    R(u3(m3(i))); R(u8(m8(i))); R(u16(m16(i))); R(u12(m12(i))); R(u48(m48(i))); R(ul(ml(i))); R(m3(i + 1).c[2]); R(m48(i).a[3]);
    R(u48(b)); R(u48(same48(b))); R(u48(*bp)); R(spoil48(b) + b.a[0]); R(spoil48(same48(b)) + b.a[0] + b.a[4]); R(u8(same8(same8(t))));
    R((b = same48(b), b.a[2])); R(*first48(&b) + i); R(u48(i ? same48(b) : m48(3))); R(u8(i > 1 ? t : same8(t)));
}

AI V4 vadd(V4 a, V4 b) { return a + b; }
AI V4 vsame(V4 a) { return a; }
AI V4 vset(int x) { return (V4){ x, x + 1, x + 2, x + 3 }; }
AI D4 dmul(D4 a, D4 b) { return a * b; }
AI D4 dset(double x) { return (D4){ x, x, x, x }; }
AI B64 bset(int x) { B64 r = { 0 }; for (int k = 0; k < 64; k++) r[k] = x + k; return r; }
AI B64 bzero64(void) { return (B64){ 0 }; }
AI B64 bxor(B64 a, B64 b) { return a ^ b; }
AI B64 bsame(B64 a) { return a; }
AI int bsum(B64 a) { int s = 0; for (int k = 0; k < 64; k++) s += a[k]; return s; }
AI int bpoke(B64 a, int at) { a[at] = 200; return a[at] + a[0]; }
AI int vfirst(V4 v) { return v[0]; }
AI int vthrough(V4 v, int* p) { *p = 77; return v[1]; }
AI V4 vloadu(const void* p) { struct load { V4 v; } __attribute__((packed, may_alias)); return ((const struct load*)p)->v; }
AI void vstoreu(void* p, V4 v) { struct load { V4 v; } __attribute__((packed, may_alias)); ((struct load*)p)->v = v; }

void ai_vectors(void)
{
    V4 a = { 1, 2, 3, 4 };
    int words[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    char* const raw = (char*)words;
    R(vfirst(vadd(a, vset(i)))); R(vadd(vadd(a, a), vadd(a, vset(i)))[3]); R(dmul(dset(i), dset(2.5))[2]);
    R(vthrough(a, &((int*)&a)[1]) + i);
    a[1] = 2;
    R(vloadu(raw + i)[2]); R((vstoreu(raw + 3, vadd(vloadu(raw + 5), a)), raw[7])); R(vloadu(raw + 3)[1]);
}

void ai_bytes(void)
{
    B64 z = bset(3);
    R(bsum(bxor(z, bset(i)))); R(bsum(bzero64()) + i); R(bsum(bsame(z)));
}

void ai_pokes(void)
{
    B64 z = bset(3);
    R(bpoke(z, 9) + z[9]); R(bpoke(bsame(z), 0) + z[0]);
}

// A returned object is its value at the return, whatever a later operand does to the object. Either operand may come
// first, so each check asks whether the value and what the other call saw fit one order.
int ai_order;
AI V4 vsnap(V4* p) { ai_order++; return *p; }
AI S48 snap48(S48* p) { ai_order++; return *p; }
AI S48 again48(S48* p) { return snap48(p); }

int ai_snapshots(void)
{
    V4 v = { 1 };
    S48 s = { { 1 }, 0 };
    int r = 0;
    V4 t = vsnap(&v) + ai_change(&v);
    r = r * 2 + (t[0] == (t[1] ? 1 : 101));
    ai_order = 0; v[0] = 1; t = ai_change(&v) + vsnap(&v);
    r = r * 2 + (t[0] == (t[1] ? 1 : 101));
    ai_order = 0; v[0] = 1; t = vadd(vsnap(&v), ai_change(&v));
    r = r * 2 + (t[0] == (t[1] ? 1 : 101));
    ai_order = 0; v[0] = 1; t = (ai_id(1) ? vsnap(&v) : t) + ({ ai_change(&v); });
    r = r * 2 + (t[0] == (t[1] ? 1 : 101));
    ai_order = 0;
    struct { S48 s; int saw; } a = { snap48(&s), ai_change_struct(&s) };
    r = r * 2 + (a.s.a[0] == (a.saw ? 1 : 101));
    s.a[0] = 1;
    const S48 kept = again48(&s);
    s.a[0] = 5;
    return r * 2 + (kept.a[0] == 1 && same48(s).a[0] == 5);
}

// Parameters of nested and qualified declarators: each body asks for its parameter's type, which is right only if the
// qualifiers of every level come with it. IS prefers the exact type to the one without a qualifier.
#define IS(e, type, other) _Generic((e), type: 1, other: 2, default: 3)
AI int k_ptr(int* const a) { return IS(a, int*, const int*) + *a; }
AI int k_const(const int* a) { return IS(a, const int*, int*) + *a; }
AI int k_level(int* const* a) { return IS(a, int* const*, int**) + **a; }
AI int k_both(const int* const* const a) { return IS(a, const int* const*, const int**) + **a; }
AI int k_volatile(volatile int* a) { return IS(a, volatile int*, int*) + *a; }
AI int k_deep(const int** const* a) { return IS(a, const int** const*, const int***) + ***a; }
AI int k_array(const int a[3]) { return IS(a, const int*, int*) + a[2]; }
AI int k_rows(const int (*a)[3]) { return IS(a, const int (*)[3], int (*)[3]) + (*a)[1]; }
AI int k_function(int a(int)) { return IS(a, int (*)(int), int (*)(long)) + a(3); }
AI int k_pointers(int (*const* a)(int)) { return IS(a, int (*const*)(int), int (**)(int)) + (*a)(4); }
AI int k_returns(int (*(*a)(int (*)(int)))(int)) { return IS(a, int (*(*)(int (*)(int)))(int), int*) + a(ai_id)(5); }
static int (*const ai_ids[1])(int) = { ai_id };
AI int k_nested(int* const p, const int* q) { const int** r = &q; return k_ptr(p) + k_const(q) * 7 + k_level(&p) * 49 + k_both(&q) * 343 + k_deep(&r) * 5; }
int ai_declarators(int x)
{
    const char a = 3, q = 4;
    int v[3] = { x, 8, 9 };
    int r = k_nested(v, v + 1) + k_ptr(v) + k_const(v + 1) * 5 + k_volatile(v) * 25 + k_array(v) * 125 + k_rows((const int (*)[3])v) * 3;
    r += k_function(ai_id) * 11 + k_pointers(ai_ids) * 121 + k_returns(ai_pick) * 1331;
    return r + a + q + (int)sizeof a;
}

// A vector variable that is the parameter itself, and comes back as the result, is still a value of its own: what is kept
// of it doesn't change with the variable. Beside a call that changes the variable, it is the value before or after.
AI V4 vtwice(V4 a) { return vadd(vsame(a), vsame(a)); }

int ai_borrowed(void)
{
    V4 v = { 1, 2, 3, 4 };
    const V4 w = { 10 };
    int r = 0;
    const V4 kept = vsame(v);
    V4 last = { 0 };
    v[0] = 5;
    r = r * 2 + (kept[0] == 1 && vsame(v)[0] == 5);
    r = r * 2 + ((last = vsame(vsame(v)), v[0] = 6, last)[0] == 5 && v[0] == 6);
    v = vadd(vsame(v), vsame(v));
    r = r * 2 + (v[0] == 12 && v[3] == 8);
    v = vsame(v);
    r = r * 2 + (vtwice(v)[0] == 24 && v[0] == 12);
    for (int i = 0; i < 3; i++) { last = vsame(v); v = vadd(last, w); r += last[0] == 12 + i * 10 && v[0] == 22 + i * 10; }
    V4 t = vsame(v) + ai_change(&v);
    r = r * 2 + (t[0] == 42 || t[0] == 142);
    t = ({ V4 u = vsame(v); v[0] = 7; u; });
    return r * 2 + (t[0] == 142 && v[0] == 7);
}

// The body's names are the file's, whatever the caller calls its own.
enum { Color = 40 };
struct tag { int t; char pad[12]; };
AI int uses_g(int a) { return a + ai_g; }
AI int uses_types(int a) { Word w = a; struct tag t = { a }; return (int)(w + sizeof(struct tag) + t.t + Color); }
AI int swap_sub(int a, int b) { return a - b; }
AI int own_locals(int x) { int t = x * 2; { int x = 5; t += x; } return t + x; }
AI int nested(int x) { return own_locals(swap_sub(x, uses_g(x))) + uses_types(x); }
AI int inner_tag(int x) { struct tag { long a, b; }; struct tag t = { x, 2 }; return (int)(t.a + t.b + sizeof t); }

int ai_names(int a, int b)
{
    int ai_g = 1000;
    typedef char Word;
    struct tag { char one; } mine = { 3 };
    enum { Color = 5 };
    int t = 6, x = 7;
    int r = uses_g(a) + uses_types(b) * 3 + swap_sub(b, a) * 5 + own_locals(t) * 7 + nested(x) * 11;
    {
        long swap_sub = 2, w = 9;
        r += uses_types((int)w) + (int)swap_sub + inner_tag(x) + (int)sizeof(struct tag) + (int)sizeof(Word) + Color + mine.one + ai_g;
    }
    return r + t + x;
}

// A parameter is the callee's own object.
AI int changes(int x) { x += 10; return x; }
AI int through(int* p, int x) { *p = 50; return x; }
AI int addressed(int x) { int* p = &x; *p += 3; return x; }
AI int calls_out(int x) { ai_store(&ai_g, x + 1); return x + ai_g; }
AI int twice(int x) { return x + x; }
AI int unused_param(int x, int) { return x; }
AI void bump(int* p, int by) { *p += by; }
AI void nothing(void) { }
AI void discard(int x) { (void)x; }
AI int count(int x) { ai_seq = ai_seq * 10 + x; return x; }
AI int conditional(int x) { int r = 1; if (x > 2) { r = x * 3; } else if (x == 1) r = 9; return r; }
AI int logic(int x, int y) { return (x && y) || (x > y ? count(1) : count(2)); }
AI int in_expression(int x) { return ({ int y = x; y += 2; y * 2; }); }

int ai_parameters(int x)
{
    int y = 4, r = 0;
    const int saved = ai_g;
    r += changes(x) + x; r = r * 3 + through(&y, y) + y; r = r * 3 + addressed(x) + x; r = r * 3 + calls_out(ai_g); r = r * 3 + twice(ai_vol);
    ai_g = saved;
    r = r * 3 + twice((ai_reads++, x)) + ai_reads; r = r * 3 + unused_param(x, ai_reads++) + ai_reads;
    bump(&y, twice(x)); nothing(); discard(y++);
    ai_seq = 0;
    r = r * 3 + y + twice(count(1)) + (count(2), count(3)) + (x > 100 && count(4)) + (x ? count(5) : count(6)) + logic(x, 0) + ai_seq;
    for (int i = changes(-10); i < twice(3); bump(&i, 1)) { r += conditional(i) * in_expression(i); }
    while (swap_sub(y, 40) > 0) { bump(&y, -7); if (conditional(y) == 9) break; }
    switch (changes(x)) { case 13: r += twice(y); break; default: r -= twice(y); }
    return r + y;
}

// Bodies that stay calls.
KEPT int statics(int x) { static int n; n += x; return n; }
KEPT int labels(int x) { if (x > 3) goto out; x *= 2; out: return x + 1; }
KEPT int switches(int x) { int r = 0; switch (x) { case 1: r = 5; break; case 2: r = 6; default: r += 7; } return r; }
AI int early(int x) { if (x < 3) return -x; return x * 2; }
AI int loops(int x) { int r = 0; for (int i = 0; i < x; i++) r += i; return r; }
KEPT int fact(int n) { return n < 2 ? 1 : n * fact(n - 1); }
KEPT int odd(int n);
KEPT int even(int n) { return n == 0 ? 1 : odd(n - 1); }
KEPT int odd(int n) { return n == 0 ? 0 : even(n - 1); }
KEPT int named(void) { return (int)strlen(__func__) + __func__[0]; }
KEPT int variadic(int n, ...) { va_list ap; va_start(ap, n); const int r = va_arg(ap, int) * n; va_end(ap); return r; }
KEPT int by_address(int x) { return x ^ 85; }

int ai_calls(int x)
{
    int (*const f)(int) = by_address;
    return statics(x) + statics(x) * 2 + labels(x) * 3 + labels(x + 5) * 5 + switches(x) * 7 + switches(1) + early(x) * 11 + early(9) +
           loops(x + 4) * 13 + fact(x + 2) + even(x) * 17 + odd(x) * 19 + named() + variadic(3, x) + f(x) + by_address(x);
}

// Callers whose frame can't be realigned, and one that realigns it.
int ai_variadic_caller(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    V4 v = vset(n);
    const int r = va_arg(ap, int) + twice(va_arg(ap, int)) + vfirst(vadd(v, v)) + own_locals(n);
    va_end(ap);
    return r;
}
long ai_many_parameters(long a, long b, long c, long d, long e, long f, long g, long h, long i, long j, long k, long l, long m, long n,
                        long o, long p, long q, long r, long s, long t)
{
    return twice((int)a) + twice((int)t) + own_locals((int)g) + u48(m48(s)) + b + c + d + e + f + h + i + j + k + l + m + n + o + p + q + r;
}
int ai_aligned_caller(int x)
{
    _Alignas(64) char a[64] = { 1 };
    B64 z = bsame(bset(x));
    return (int)((size_t)a % 64) + a[0] + bsum(z) + twice(x);
}

// Values that are live in every register an expression uses.
int ai_deep(int a, int b)
{
    return (a | 1) * ((b | 2) + ((a | 4) * ((b | 8) - ((a | 3) * ((b | 5) + ((a | 6) * twice(changes(a) - conditional(b)))))))) + uses_g(a);
}

// Defined behind a caller, declared before it with and without the attribute.
KEPT int late(int x);
static int late_attribute(int x) __attribute__((always_inline));
int ai_early_caller(int x) { return late(x) + late_attribute(x); }
KEPT int late(int x) { return x * 2 + 1; }
static int late_attribute(int x) { return x * 5; }
int ai_late_caller(int x) { return late(x) + late_attribute(x); }
static int __attribute__((always_inline)) between(int x) { return x - 2; }
extern __inline __attribute__((__gnu_inline__, __always_inline__)) int ai_gnu(int x) { return x + 5; }
int ai_spellings(int x) { return between(x) * ai_gnu(x); }

// Only `inline` takes the external definition away.
__attribute__((always_inline)) int ai_external(int x) { return x + 1; }
extern inline __attribute__((always_inline)) int ai_extern_inline(int x) { return x + 2; }
