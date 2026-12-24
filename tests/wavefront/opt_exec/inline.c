// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls that take their callee's body (#6090): what the optimizing driver's code must keep where a function's body stands inside
// another. The functions are C17 inline ones that nothing else defines, so that each call has to be expanded, but for the ones
// that stay calls. clang's code prints the same.
#include <emmintrin.h>
#include <fenv.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AI inline __attribute__((always_inline))
#define CALLED static __attribute__((noinline))

typedef struct Pair Pair;
struct Pair { int x, y; };
typedef struct Large Large;
struct Large { long v[5]; };
typedef struct Empty Empty;
struct Empty {};

int evaluated; // depends on which steps ran and how often, but not on their order, which C leaves open
CALLED int step(int at, int value) { evaluated += at * at * at; return value; }
CALLED Large opaque_large(Large l, int k) { l.v[k & 3] += k; return l; }

// Arguments: each is evaluated once, also where the body doesn't use it, and is the parameter's type.
AI int first(int a, int b) { (void)b; return a; }
AI int as_char(signed char c) { return c; }
AI unsigned as_short(unsigned short s) { return s + 1u; }
AI _Bool as_bool(_Bool b) { return b; }
AI int assigned(int a) { a += 5; return a * a; }
AI int twice(int a) { return a + a; }

int arguments(int x)
{
    evaluated = 0;
    int r = first(step(1, x), step(2, 9)) + twice(step(3, x)) * 3;
    r += as_char(x * 100) + (int)as_short(x * 70000) + as_bool(x & 4) * 7;
    const int kept = x;
    r += assigned(x) + (x == kept ? 1000 : 0);
    return r + evaluated;
}

// Structures by value: the body has a copy of its own.
AI int through(Large l, Large* p) { p->v[0] = 50; p->v[4] = 60; return (int)(l.v[0] + l.v[4]); }
AI int changes(Pair p, const Pair* q) { p.x = 7; return p.x * 10 + q->x; }
AI __m128i vector_through(__m128i v, __m128i* p) { *p = _mm_setzero_si128(); return v; }
AI Large made(int k) { Large l = { { k, k + 1, k + 2, k + 3, k + 4 } }; return l; }
AI Large passed(Large l) { l.v[1] = -l.v[1]; return l; }
AI Pair chosen(int k, Pair a, Pair b) { if (k) return a; return b; }
AI Empty nothing(Empty e) { return e; }
AI long both(Large a, Large b) { return a.v[0] * 10 + b.v[0] - a.v[4]; }
CALLED long called_both(Large a, Large b) { return a.v[1] * 10 + b.v[1] - a.v[3]; }

Large global_large;
AI Large from_global(void) { return global_large; }
CALLED int poke(void) { global_large.v[2] += 100; return 0; }

long structures(int x)
{
    Large a = { { x, 1, 2, 3, x * 2 } };
    long r = through(a, &a);
    r += a.v[0] + a.v[4];
    Pair p = { x, 2 };
    r += changes(p, &p) + p.x;
    __m128i v = _mm_set1_epi32(x);
    r += _mm_cvtsi128_si32(vector_through(v, &v)) + _mm_cvtsi128_si32(v);
    r += made(x).v[3] + passed(made(x + 1)).v[1] + opaque_large(passed(a), x).v[1];
    const Pair c = chosen(x & 1, p, (Pair){ 11, 12 });
    r += c.x * 3 + c.y;
    global_large = made(x);
    const Large before = from_global();
    poke();
    r += before.v[2] * 10 + from_global().v[2];
    (void)nothing((Empty){});
    // Two results wait for one call.
    r += both(made(x), made(x + 5)) + called_both(passed(made(x)), made(x * 3)) * 3 + both(from_global(), passed(made(7)));
    // Two results at once, and one that a later statement changes.
    Large two[2] = { made(1), made(2) };
    two[0] = passed(two[1]);
    return r + two[0].v[1] * 7 + two[1].v[1];
}

// A body whose end is reached without a `return` has no value, nor the address of one, and a caller that doesn't use it may go on.
// An empty structure has nothing to copy.
int ended;
AI Large may_end(int x) { ended += x; if (x > 3) { const Large l = { { x } }; return l; } ended *= 2; }
AI Large ends_behind_loop(int x) { while (x > 3) { ended += x; x -= 1; } ended += 9; }
AI Large ends(int x) { ended += x * 2; }
AI int ends_int(int x) { while (x > 0) { ended += 1; x -= 2; } }
AI Empty ends_empty(int x) { ended += x; }
int endings(int x)
{
    ended = 1;
    may_end(x);
    const long kept = x > 3 ? may_end(x).v[0] : 5;
    ends_behind_loop(x);
    ends(x);
    ends_int(x);
    const Empty e = ends_empty(2);
    const Empty f = nothing(e);
    (void)f;
    return ended * 10 + (int)kept;
}

// Names: the body's are its own file's, whatever the caller calls the same.
enum { LIMIT = 3 };
typedef unsigned char Word;
struct Tag { char c[9]; };
int shared = 40;
AI int names(int n)
{
    int total = 0;
    Word w = (Word)(n + 250);
    for (int i = 0; i < LIMIT; i++) total += w + shared + (int)sizeof(struct Tag);
    if (n > 2) goto done;
    total += 1;
done:
    return total;
}

int hides(int n)
{
    enum { LIMIT = 100 };
    typedef double Word;
    struct Tag { char c[77]; };
    int shared = 5, total = 6, i = 7, w = 8;
    if (n > 90) goto done;
    const int r = names(n) + names(n + 5);
done:
    return n > 90 ? -1 : r + shared + total + i + w + LIMIT + (int)sizeof(struct Tag) + (int)sizeof(Word);
}

// Control: loops, several returns, `switch`, a loop that swaps two variables, and values that wait for a body of many blocks.
AI int fibonacci(int n) { int a = 0, b = 1; while (n-- > 0) { const int t = a + b; a = b; b = t; } return a; }
AI int swaps(int n, int a, int b) { for (int i = 0; i < n; i++) { const int t = a; a = b; b = t; } return a * 100 + b; }
AI int search(const int* p, int n, int key) { for (int i = 0; i < n; i++) if (p[i] == key) return i; return -1; }
AI int classes(int k)
{
    switch (k)
    {
    case 0: return 5;
    case 1:
    case 2: k += 10; break;
    case 7: k *= 3; // falls through
    case 8: k += 1; break;
    case 100: return k;
    default: k = -k;
    }
    return k * 2;
}
AI int logic(int a, int b, int c) { return (a && b) + (b || c) * 2 + (a ? b : c) * 4 + (a > b ? a : b); }
AI void sets(int* p, int v) { if (v < 0) return; *p = v; }
AI int nested(int n) { return n > 3 ? fibonacci(n) + classes(n) : logic(n, n - 1, 2); }
AI int two_entries(int n, int late) { int s = 1, k = 0; if (late) goto middle; while (k < n) { s = s * 3 + k; middle: k += 1; s ^= k * 2; } return s; }

unsigned control(int x)
{
    static const int keys[6] = { 3, 1, 4, 1, 5, 9 };
    unsigned r = (unsigned)(x + fibonacci(x + 5) * (x - fibonacci(x & 7)));
    r += swaps(x & 3, 4, 7) + swaps(5, x, 2);
    r += search(keys, 6, x) + search(keys, 6, 5) * 3 + search(keys, 6, 77);
    for (int i = -1; i < 10; i++) r = r * 3 + classes(i) + nested(i);
    r += classes(100) + logic(x, 0, 1) + logic(0, x, 3) + logic(x, x + 1, 0);
    int t = 1;
    sets(&t, x - 3);
    sets(&t, -1);
    r += two_entries(x & 7, x & 1) + two_entries(5, 1) * 3 + two_entries(x, 0);
    // The left side waits while the right one runs a loop, twice over.
    return r + t + (x + 1) * (fibonacci(x & 3) + (x ^ 5) * search(keys, 6, 9)) + (x > 2 && fibonacci(x) > 3 ? classes(x) : swaps(1, x, x + 1));
}

// An operand and an argument that are a variable's old value, which the same block changes before the body's own blocks begin.
int waits(int n)
{
    int r = 0, v = n, w = 1;
    for (int i = 0; i < 6; i++)
    {
        const int old = v, older = w;
        v = i * 3 + 1;
        w = old;
        r = (int)old + fibonacci(i & 3) * 5 + r;
        r += swaps(i & 1, older, old) - classes(older & 7);
    }
    return r + v + w;
}

// With the constants 0 and 1 a value comes to the variable itself, which its block changes before a later one uses the value.
AI int old_values(int n, int zero, int one)
{
    int sum = 0;
    for (int x = n; x > 0;)
    {
        const int a = x + zero, b = x * one, c = a | zero;
        x -= 1;
        if (x & 1) sum += a + b * 3 + c * 5;
    }
    return sum;
}
int olds(int x) { return old_values(x, 0, 1) + old_values(x, 1, 2) * 7; }

// Stack objects of a body in the first block, behind a branch and in a loop.
AI int through_memory(int n) { int a[4] = { n, n + 1, n + 2, n + 3 }; int* const p = a + (n & 3); *p += 10; return a[0] + a[1] * 2 + a[2] * 3 + a[3] * 4; }
AI int address(int n) { int v = n; int* const p = &v; *p += step(1, 2); return v; }
unsigned objects(int x)
{
    unsigned r = (unsigned)through_memory(x);
    if (x > 1) r += (unsigned)through_memory(x + 1) * 3;
    for (int i = 0; i < 6; i++) r = r * 5 + (unsigned)through_memory(i) + (unsigned)address(i);
    return r;
}

// Constants reach the body, and equal and constant lanes its vectors.
AI int scale(int x, int by, int plus) { return by == 1 ? x + plus : x * by + plus * 0 + (plus << 2) / by; }
AI __m128i lanes(int a, int b, int c, int d) { return (__m128i)(__v4si){ a, b, c, d }; }
unsigned constants(int x)
{
    unsigned r = (unsigned)scale(x, 1, 0) + scale(x, 8, 0) + scale(5, 7, 9) + scale(x, -1, 3);
    int out[4];
    _mm_storeu_si128((__m128i*)out, _mm_add_epi32(lanes(1, 2, 3, 4), _mm_add_epi32(lanes(x, x, x, x), lanes(x, 0, 0, x))));
    for (int i = 0; i < 4; i++) r = r * 31 + (unsigned)out[i];
    _mm_storeu_si128((__m128i*)out, _mm_add_epi8(_mm_set1_epi8((char)x), _mm_set1_epi8(3)));
    for (int i = 0; i < 4; i++) r = r * 31 + (unsigned)out[i];
    return r;
}

// Volatile objects are read and written as often as the body says.
volatile int device;
AI int reads_twice(void) { return device + device; }
AI void writes_twice(int v) { device = v; device = v + 1; }
int volatiles(int x) { writes_twice(x); const int r = reads_twice(); return r * 2 + reads_twice(); }

// Functions that call others, with structures and a variable number of arguments, and through a pointer.
CALLED int sum(int n, ...) { va_list ap; va_start(ap, n); int r = 0; while (n-- > 0) r += va_arg(ap, int); va_end(ap); return r; }
AI int calls(int x) { return sum(3, x, x + 1, step(4, x)) + (int)opaque_large(made(x), 2).v[2]; }
AI int through_pointer(int (*f)(int, int), int x) { return f(5, x) + f(6, x + 1); }
// The caller passes a smaller structure to a call of its own before the body passes a large one.
CALLED int called_pair(Pair p) { return p.x * 3 + p.y; }
int calls_too(int x) { const int r = called_pair((Pair){ x, 2 }); return r * 10 + calls(x); }
AI double mixes(float f, long double l, __int128 i) { return f * 2 + (double)(l * 3) + (double)(i >> 3); }

// An old-style definition gets its arguments promoted, a vector parameter may be written lane by lane, and a parameter's name may
// be the caller's.
static __attribute__((always_inline)) int old_style(c, s, f) signed char c; short s; float f; { c += 1; return c * 100 + s + (int)(f * 2); }
AI int lane_written(__v4si v, int x) { v[1] = x; v[x & 3] += 4; return v[0] + v[1] * 2 + v[2] * 3 + v[3] * 4; }
AI int same_names(int x, int y) { { int x = y * 2; y += x; } return x * 10 + y; }
int parameters(int x)
{
    int y = x + 1;
    const __v4si v = { 1, x, 3, 4 };
    // Arguments of other types are undefined where they are passed, and this never is.
    y += x > 1000 ? old_style(x * 1e300, 3.0, 4L) : 0;
    return old_style(x * 90, x * 40000 & 0x7fff, (float)x) + lane_written(v, x) + v[1] + same_names(y, x) + same_names(x, y) + y;
}

// A `return` of the body in a statement expression ends the body and not its caller.
AI int leaves(int x) { const int r = ({ if (x > 2) return x * 7; x + 1; }); return r * 2; }
int statement_values(int x) { return ({ const int a = leaves(x); a + leaves(x + 2); }) + 1; }

// Vectors wider than a register, by value.
typedef int Wide __attribute__((vector_size(32)));
AI int wide_through(Wide w, Wide* p) { *p += 1; return w[0] + w[7]; }
AI Wide wide_made(int x) { return (Wide){ x, 1, 2, 3, x, 5, 6, x + 7 }; }
int wide(int x) { Wide w = wide_made(x); const int r = wide_through(w, &w); const Wide k = wide_made(4); return r * 100 + w[7] + k[0] + k[7]; }
// Their objects have the type's alignment where the program sees the address, whatever the stack's is.
AI unsigned at_parameter(Wide w) { const Wide* const p = &w; return (unsigned)(unsigned long)p % 32u; }
AI unsigned at_local(int x) { Wide w = wide_made(x), other = w + 1; w[x & 7] = other[1]; return (unsigned)(unsigned long)(void*)&w % 32u + (unsigned)(w[0] == 77); }
CALLED unsigned wide_places(int x)
{
    const Wide w = wide_made(x);
    unsigned r = at_parameter(w) + at_local(x);
    for (int i = 0; i < 2; i++) { Wide inner = w + i; const Wide* p = &inner; r += (unsigned)(unsigned long)p % 32u + (unsigned)((*p)[1] - i - 1); }
    return r;
}
CALLED unsigned places(int n) { char* const p = __builtin_alloca(16u * (unsigned)(n & 3) + 1u); p[0] = 0; return wide_places(n) + (unsigned)p[0]; }

// These stay calls: a stack that grows, with a static object, that calls itself, and one that nothing forces.
static AI int grows(int n) { char* const p = __builtin_alloca((unsigned)n + 1); memset(p, 1, (unsigned)n + 1); return p[n]; }
static AI int array_grows(int n) { int v[n + 1]; v[n] = n; v[0] += v[n] - v[0]; return v[0]; }
static AI int counts(void) { static int n; n += 1; return n; }
static AI int recursive(int n) { return n <= 0 ? 0 : n + recursive(n - 1); }
static AI const char* its_name(void) { return __func__; }
int stays(int x) { const int first = counts(); const int second = counts(); return first * 1000 + recursive(x) + (int)strlen(its_name()) + second; }
int many(int n) { int r = 0; for (int i = 0; i < n; i++) r += grows(4000) + array_grows(1000 + (i & 1)); return r / 1000; }

// The rounding direction that a body asks for is its own function's affair, which a caller without it must not lose.
#pragma STDC FENV_ACCESS ON
static AI double thirds(double x) { return x / 3; }
static AI double thirds_to(int way, double x) { const int old = fegetround(); fesetround(way); const double r = x / 3; fesetround(old); return r; }
#pragma STDC FENV_ACCESS OFF
double rounded(int x) { return thirds(x) * 3 + thirds(1); }
int directions(int x) { return (thirds_to(FE_UPWARD, x) > thirds_to(FE_DOWNWARD, x)) * 2 + (thirds_to(FE_UPWARD, 1) > thirds_to(FE_DOWNWARD, 1)); }

// A helper for a processor that this one may not be is never run without the check.
static inline __attribute__((target("avx2"))) int with_avx2(int x) { return x + 2; }
volatile int has_avx2;
int checked(int x) { return has_avx2 ? with_avx2(x) : x + 2; }

// Bodies of one to four rows that are lowered right before their caller, whose first rows read variables: rows go over four at a
// time, and what lies behind the callee's last one is the caller's.
AI int rows1(int a) { return a; }
AI int rows2(int a) { return -a; }
AI int rows3(int a) { return a + 3; }
AI int rows4(int a) { return a * 3 + a; }
AI int rows5(int a, int b) { return (a ^ 5) + (b & 6); }
int tail1(int n) { int s = 1, t = n; for (int i = 0; i < n; i++) { s += t; t = rows1(s) + i; } return s + t; }
int tail2(int n) { int s = 1, t = n; for (int i = 0; i < n; i++) { s += t; t = rows2(s) + i; } return s + t; }
int tail3(int n) { int s = 1, t = n; for (int i = 0; i < n; i++) { s += t; t = rows3(s) & 0xffff; } return s + t; }
unsigned tail4(int n) { unsigned s = 1, t = (unsigned)n; for (int i = 0; i < n; i++) { s += t; t = (unsigned)rows4((int)(s & 0xfff)) + (unsigned)i; } return s + t; }
int tail5(int n) { int s = 1, t = n; for (int i = 0; i < n; i++) { s = (s + t) & 0xffff; t = rows5(s, i) + i; } return s + t; }

// A caller's own tags, types and constants two blocks deep, where the body closes blocks of its own.
AI int up_to_mark(const char* s) { int n = 0; while (s[n] != 0) { if (s[n] == '!') { break; } n++; } return n; }
int scopes(int n)
{
    int r = 0;
    for (int i = 0; i < 2; i++)
    {
        if (n != 90)
        {
            struct Pair { char c[3]; short s; };
            typedef struct Pair Two[2];
            enum { SIZE = sizeof(struct Pair) };
            struct Pair p = { { 1, 2, 3 }, (short)n };
            r += up_to_mark("abc!d");
            struct Pair* const q = &p;
            r = r * 10 + q->s + q->c[2] + SIZE + (int)sizeof(Two) + (int)sizeof(struct Pair);
        }
    }
    return r;
}

// A call inside many blocks. The body has some of its own.
AI int inner(int x) { int r = 0; for (int i = 0; i < 3; i++) { if (i == 1) { while (x > 9) { x -= 7; r++; } } else { r += x; } } return r; }
#define DEEP4(a, b, c, d) for (int a = 0; a < 1; a++) { if (x != a - 50) { for (int b = 0; b < 1; b++) { switch (c) { default: { for (int d = 0; d < 2; d++) {
#define SHUT4 r++; } } } } } }
int deep(int x)
{
    int r = 0;
    const int one = 1;
    DEEP4(a0, b0, one, d0) DEEP4(a1, b1, one, d1) DEEP4(a2, b2, one, d2) DEEP4(a3, b3, one, d3) DEEP4(a4, b4, one, d4)
    r += inner(x + r % 5) + 1;
    SHUT4 SHUT4 SHUT4 SHUT4 SHUT4
    return r;
}

// Constants from the function's pool, and a string literal, which is one object wherever its function's body stands.
AI long double tenth(long double x) { return x * 0.1L + 1e-30L; }
AI __m128i mask(__m128i v) { return _mm_and_si128(v, _mm_setr_epi32(-1, 0, 255, 0x7fffffff)); }
AI const char* text(int k) { return k ? "the same object" : "another"; }
int pools(int x)
{
    int out[4];
    _mm_storeu_si128((__m128i*)out, _mm_or_si128(mask(_mm_set1_epi32(x * 0x01010101)), mask(_mm_setr_epi32(x, x, 0x1234, x))));
    const long double t = tenth(x) + tenth(tenth(x + 1));
    return (out[0] ^ out[1]) + (out[2] ^ out[3]) + (int)(t * 1000) + (text(1) == text(1)) * 3 + (text(x) == text(x)) * 5 + (int)strlen(text(x & 1));
}

// More than 64 rows, with rows behind the 64th that need more than a copy, and constants that reach them.
AI unsigned long_body(unsigned a, unsigned b, int k)
{
    unsigned v[4] = { a, b, a ^ b, 7u };
#define ROUND(i) a = a * 33u + (b >> (i)); b ^= a + (i); v[(i) & 3] += a - b;
    ROUND(1) ROUND(2) ROUND(3) ROUND(4) ROUND(5) ROUND(6) ROUND(7) ROUND(8) ROUND(9) ROUND(10) ROUND(11) ROUND(12)
    if (k == 3) { a += 1000u; } else if (k > 3) { a -= b * (unsigned)k; }
    ROUND(13) ROUND(14) ROUND(15) ROUND(16) ROUND(17) ROUND(18)
#undef ROUND
    return a + b + v[0] * 3u + v[1] * 5u + v[k & 3] + (k ? 1u : 2u);
}
unsigned longer(int x) { return long_body((unsigned)x, 5u, 3) + long_body(1u, 2u, x) * 3u + long_body(0u, 0u, 0); }

// Many variables change in the body's loop at once.
AI unsigned rotates(unsigned n)
{
    unsigned a = n, b = n + 1u, c = n + 2u, d = n + 3u, e = n + 4u, f = n + 5u, g = n + 6u, h = n + 7u, i = 0u, sum = 0u;
    do
    {
        const unsigned t = a; a = b; b = c; c = d; d = e; e = f; f = g; g = h; h = t + i;
        sum = sum * 3u + a - h;
        if (sum & 1u) { const unsigned u = c; c = f; f = u; }
    } while (++i < 20u);
    return sum + a * 2u + b * 3u + c * 5u + d * 7u + e * 11u + f * 13u + g * 17u + h * 19u;
}
unsigned homes(int x) { unsigned r = 0u; for (int i = 0; i < 3; i++) { r = r * 7u + rotates((unsigned)(x + i)) + rotates(r & 15u); } return r; }

// Atomic objects, and a function that doesn't return on one path.
_Atomic int counter;
AI int bump(int by) { counter += by; const int old = counter++; return old * 2 + counter; }
CALLED _Noreturn void stop(int code) { printf("stopped %d\n", code); exit(code); }
AI int checks(int x) { if (x < -100) { stop(3); } return x + 1; }
typedef struct { _Atomic long l; _Atomic unsigned char c; _Atomic(double) d; _Atomic(int*) p; } Cells;
AI long cells(Cells* a, int by)
{
    const long old = a->l;
    _Atomic short s = (short)by;
    a->l -= by;
    a->c += (unsigned char)(by * 3);
    a->d = a->d * 2 + by;
    a->p = a->p + 1;
    s ^= 5;
    return old + a->l + a->c + (long)a->d + s + *a->p;
}
int atomics(int x)
{
    int v[3] = { x, x + 1, 7 };
    Cells a = { .l = x, .c = 250, .d = 1.5, .p = v };
    const long first = cells(&a, x);
    const long second = cells(&a, 9);
    const int by_x = bump(x);
    const int by_2 = bump(2);
    return by_x + by_2 * 3 + checks(x) + (int)(first * 3 + second * 5 + a.l + a.c + *a.p);
}

int main(void)
{
    for (int x = -2; x < 12; x++)
    {
        evaluated = 0;
        printf("%d: %d %ld %d %u %d %u ", x, arguments(x), structures(x), hides(x), control(x), waits(x), objects(x));
        evaluated = 0;
        printf("%u %d %d %d %d %g\n", constants(x), volatiles(x), calls(x), calls_too(x), through_pointer(step, x), mixes((float)x, x, x * ((__int128)1 << 40)));
    }
    printf("%d\n", hides(95));
    for (int x = -1; x < 6; x++) printf("%d %d %d %d %g %d ", parameters(x), statement_values(x), wide(x), stays(x), rounded(x), directions(x));
    printf("\n%d %d\n", many(100000), checked(5));
    for (int x = -1; x < 14; x += 3)
    {
        printf("%d %d %d %u %d %d %u ", tail1(x), tail2(x), tail3(x), tail4(x), tail5(x), endings(x), places(x + 1));
        printf("%d %d %d %u %u %d %d\n", scopes(x), deep(x), pools(x), longer(x), homes(x), atomics(x), olds(x));
    }
    return 0;
}
