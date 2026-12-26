// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Code that can't run is read and then taken back, with what it put in the object (#6319). The code around it must not notice. FIRST has each body
// first in code that can't run, which then makes the strings, constants, static objects and tables that the same body uses for real; AROUND has it
// between two that run. The LONG ones are longer than the buffer of micro-ops, so a part of them is encoded before it is known where they end.
// dead_code_main.c prints what the bodies note.
#include <stdarg.h>

struct Big
{
    int a[6];
    char text[8];
    double d;
};
struct Pair
{
    long a, b;
};
typedef int Four __attribute__((vector_size(16)));

void dc_int(long v);
void dc_double(double v);
void dc_long_double(long double v);
void dc_text(const char* s);
void dc_big(struct Big b);
void dc_format(const char* format, ...);
struct Big dc_make_big(int x);
struct Pair dc_make_pair(int x);
extern int dc_global;
extern _Thread_local int dc_thread;

static void done(int* p)
{
    dc_int(*p + 1000);
}
static int plain(int x)
{
    return x * 5 + 1;
}
static inline int held(int x)
{
    return x + 2;
}
static inline int held_too(int x)
{
    return x - 2;
}

#define FIRST(name, ...) \
    int name##_first(int x) \
    { \
        if (0) \
        { \
            __VA_ARGS__ \
        } \
        __VA_ARGS__ \
        return x; \
    }
#define AROUND(name, ...) \
    int name##_around(int x) \
    { \
        { \
            __VA_ARGS__ \
        } \
        if (1) \
        { \
        } \
        else \
        { \
            dc_text("only here"); \
            __VA_ARGS__ \
        } \
        { \
            __VA_ARGS__ \
        } \
        return x; \
    }
#define BOTH(name, ...) \
    FIRST(name, __VA_ARGS__) \
    AROUND(name, __VA_ARGS__)

BOTH(dc_strings, dc_text("one"); dc_text("two" + 1);)
BOTH(dc_function, dc_text(__func__);)
BOTH(dc_function_static, { static const char* p = __func__; dc_text(p); })
BOTH(dc_text_table, { static const char* const t[] = { "aa", "bb", "one" }; dc_text(t[x & 1]); })
BOTH(dc_doubles, dc_double(3.25 * x); dc_double(1e300 / (x + 2)); { float f = 1.375f * x; dc_double(-f); })
BOTH(dc_long_doubles, dc_long_double(2.5L * x); dc_long_double(-(x + 0.1L));)
BOTH(dc_wide, dc_int((long)((__int128)x << 40 >> 3)); { long l = 0x123456789abcdef; dc_int(l ^ x); })
BOTH(dc_static, { static int count = 5; count += x; dc_int(count); } { static int zero; zero += x; dc_int(zero); })
BOTH(dc_threads, { static _Thread_local int own = 9; own += x; dc_int(own); } dc_thread += x; dc_int(dc_thread);)
BOTH(dc_objects, dc_global += x; dc_int(dc_global); { static int* const p[] = { &dc_global, 0 }; dc_int(*p[0]); })
BOTH(dc_arrays, { int a[6] = { 1, 2, 3, x, 5, 6 }; dc_int(a[x & 3] + a[5]); } dc_int((int[]){ 4, 5, 6, x }[x & 3]);)
BOTH(dc_structures, { const struct Big b = { { 9, 8, 7, 6, 5, 4 }, "text", 2.75 }; dc_big(b); } dc_big(dc_make_big(x)); { struct Pair p = dc_make_pair(x); dc_int(p.a - p.b); })
BOTH(dc_variable_length, { int n = (x & 7) + 1; int v[n]; for (int i = 0; i < n; i++) v[i] = i * x; dc_int(v[n - 1]); })
BOTH(dc_cleanup, { __attribute__((cleanup(done))) int guard = x + 40; dc_int(guard); })
BOTH(dc_switches, switch (x & 7) { case 0: dc_int(10); break; case 1: dc_int(11); break; case 2: dc_int(12); case 3: dc_int(13); break; case 4: dc_int(14); break; default: dc_int(16); })
BOTH(dc_loops, for (int i = 0; i < 3; i++) { if (i == x) continue; if (i > x + 1) break; dc_int(i); } do { x += 3; } while (x < 5); while (1) { if (x > 7) break; x++; } dc_int(x);)
BOTH(dc_calls, dc_int(held(x) + plain(x)); { int (*f)(int) = x > 2 ? plain : held_too; dc_int(f(x)); } dc_format("%d %s %g\n", x, "one", 0.625);)
BOTH(dc_operators, dc_int((x > 2 && plain(x) > 4) || held(x) == 3); dc_int(x > 5 ? plain(x) : held(x)); dc_int(({ int q = x * 3; if (q > 7) q -= 5; q; }));)
BOTH(dc_vectors, { Four v = { x, 2, 3, 4 }; v += v; dc_int(v[0] + v[3]); })
BOTH(dc_types, { enum { LOCAL = 6 }; typedef struct { int z[LOCAL]; } T; T t = { { x } }; dc_int(t.z[0] + (long)sizeof(T)); })
BOTH(dc_bits, { struct { unsigned a : 3, b : 7; int c : 5; } b = { x, x * 3, -x }; b.b += 1; dc_int(b.a + b.b + b.c); })
BOTH(dc_nested, if (0) { dc_text("inner"); while (0) dc_text("one"); } else if (x > 1) { dc_text("inner"); } else if (0) dc_text("two");)

// Labels, whose addresses a table has, in code that can't run otherwise.
int dc_labels(int x)
{
    const void* const to[] = { &&in, &&out, &&behind };
    dc_text("labels");
    goto *to[x % 3];
    if (0)
    {
        dc_text("not here");
    in:
        dc_text("in");
        x += 10;
    }
    dc_int(x);
    return x;
    dc_text("nor here");
out:
    dc_text("out");
    return x + 100;
behind:
    dc_text("behind");
    return x + 200;
}

// A pragma is no statement: a label or a `case` behind it is one that something leads to.
int dc_pragmas(int x)
{
    switch (x)
    {
        case 0:
            return 1;
#pragma pack(push, 1)
        case 1:
            x += 10;
            break;
#pragma pack(pop)
#pragma pack(2)
        default:
            if (x == 2)
            {
                goto in;
            }
            return 3;
#pragma pack()
        in:
            x += 20;
    }
    return x;
#pragma pack()
    dc_text("not here");
}

// What is waiting for the arm that can't run, or behind it.
int dc_waiting(int x)
{
    int r = plain(x) * (0 ? plain(x + 1) * plain(x + 2) : held(x)) + (1 ? plain(x) : plain(x + 3)) * 3;
    r += plain(x) - (x > 2 && 0 && plain(x)) - (x > 2 || 1 || plain(x)) * plain(x);
    r += (plain(x), 0) ? plain(1) : plain(2);
    double d = plain(x) * (1 ? 0.5 : dc_make_big(x).d) + (0 ? dc_make_big(x).d : x) * 1.5;
    dc_double(d);
    struct Pair p = 1 ? dc_make_pair(x) : (struct Pair){ x, 7 };
    return r + (int)p.a;
}

#define TIMES4(...) __VA_ARGS__ __VA_ARGS__ __VA_ARGS__ __VA_ARGS__
#define TIMES1024(...) TIMES4(TIMES4(TIMES4(TIMES4(TIMES4(__VA_ARGS__)))))
#define LONG TIMES1024(x += plain(x) * dc_global; dc_thread ^= x; if (x > 5) x -= held(x); dc_text("long");)

int dc_long_if(int x)
{
    int r = plain(x);
    if (0)
    {
        LONG
    }
    else
    {
        r += held(x);
    }
    dc_text("long");
    return r;
}

// The last thing there is a jump, which isn't what is before the code behind it.
int dc_long_returns(int x)
{
    int r = plain(x);
    if (0)
    {
        LONG
        return r;
    }
    dc_text("still here");
    return r + held(x);
}

int dc_long_waiting(int x)
{
    return plain(x) + (0 ? ({ LONG x; }) : held(x)) * (x > 1 && 0 && ({ LONG x; })) + plain(x + 1) * (1 || ({ LONG x; }));
}

int dc_long_behind(int x)
{
    while (x < 40)
    {
        x += 7;
        if (x > 30)
        {
            return x;
            LONG
        }
        continue;
        LONG
    }
    switch (3)
    {
        case 1:
            LONG break;
        case 3:
            x += 5;
            break;
        default:
            LONG
    }
    return x;
}

// A `?:` has the type and value with a condition that is known that it has with one that isn't, whatever the types of its operands. Returns how
// many times it has not. KIND is the type that `_Generic` finds, and a value's size and a pointer's step show the one that its code has. The
// operand that is chosen isn't null, which has no step, and is the second one, then the third.
#define SAME(known, unknown) wrong += (known) != (unknown);
#define KIND(e) _Generic((e), char: 1, signed char: 2, unsigned char: 3, short: 4, unsigned short: 5, int: 6, unsigned: 7, long: 8, unsigned long: 9, \
    float: 10, double: 11, long double: 12, void*: 13, const void*: 14, int*: 15, const int*: 16, char*: 17, struct Big*: 18, int**: 19, int*(*)[3]: 20, \
    struct Big(*)[2]: 21, default: 0)
#define TWIN(a, b) kinds = kinds * 31u + KIND(1 ? a : b); SAME(KIND(1 ? a : b), KIND(yes ? a : b)) SAME(KIND(0 ? b : a), KIND(no ? b : a)) \
    SAME((long double)(1 ? a : b), (long double)(yes ? a : b)) SAME((1 ? a : b) - 2 < 0, (yes ? a : b) - 2 < 0) \
    SAME((long double)((1 ? a : b) / 2), (long double)((yes ? a : b) / 2)) SAME(sizeof(1 ? a : b), sizeof(yes ? a : b)) \
    SAME((long double)(0 ? b : a), (long double)(no ? b : a)) SAME((0 ? b : a) - 2 < 0, (no ? b : a) - 2 < 0) \
    SAME((long double)((0 ? b : a) / 2), (long double)((no ? b : a) / 2))
#define TWINS(a) TWIN(a, c) TWIN(a, uc) TWIN(a, s) TWIN(a, i) TWIN(a, u) TWIN(a, l) TWIN(a, ul) TWIN(a, f) TWIN(a, d) TWIN(a, ld) \
    TWIN(a, bits.narrow) TWIN(a, bits.wide) TWIN(a, 3) TWIN(a, 3u) TWIN(a, (char)3) TWIN(a, 2.5f)
#define STEP(p) ((char*)((p) + 1) - (char*)(p))
#define POINTER(p, q) SAME(KIND(1 ? p : q), KIND(yes ? p : q)) SAME(KIND(0 ? q : p), KIND(no ? q : p)) SAME(STEP(1 ? p : q), STEP(yes ? p : q)) SAME((void*)(1 ? p : q), (void*)(yes ? p : q)) \
    SAME(STEP(0 ? q : p), STEP(no ? q : p)) SAME((void*)(0 ? q : p), (void*)(no ? q : p))
#define POINTERS(p) POINTER(p, 0) POINTER(p, (void*)0) POINTER(p, vp) POINTER(p, (void*)ip) POINTER(p, (const void*)0) POINTER(p, (1 ? 0 : 5)) \
    POINTER(p, (void*)(0 && x)) POINTER(p, (void*)!(1 || x)) POINTER(p, (void*)(1 ? 0 : x)) POINTER(p, (void*)(0 ? 1 : 0)) POINTER(p, (void*)(int)0.0) POINTER(p, (void*)(x, 0)) \
    SAME(STEP(1 ? p : (1 ? (void*)0 : (void*)0)), STEP(yes ? p : (yes ? (void*)0 : (void*)0))) \
    SAME(STEP(0 ? (0 ? vp : (void*)0) : p), STEP(no ? (no ? vp : (void*)0) : p))

int dc_twins_scalars(int x)
{
    const int yes = x >= 0, no = x < 0;
    int wrong = 0;
    unsigned kinds = 0u; // of all pairs, as clang has them: gcc gives bits.wide a type of its own
    signed char c = (signed char)(-3 - x);
    unsigned char uc = (unsigned char)(250 + x);
    short s = (short)(-300 + x);
    int i = -70001;
    unsigned u = 4000000001u;
    long l = -5000000001;
    unsigned long ul = 18000000000000000001u;
    float f = 1.5f;
    double d = -2.25;
    long double ld = 3.5L;
    struct
    {
        int narrow : 5;
        unsigned long wide : 40;
    } bits = { -7, 1000000000001 };
    TWINS(c) TWINS(uc) TWINS(s) TWINS(i) TWINS(u) TWINS(l) TWINS(ul) TWINS(f) TWINS(d) TWINS(ld) TWINS(bits.narrow) TWINS(bits.wide) TWINS(7)
    dc_int(kinds);
    return wrong * 10 + x;
}

int dc_twins_pointers(int x)
{
    const int yes = x >= 0, no = x < 0;
    int wrong = 0;
    int ints[4];
    char chars[4];
    struct Big bigs[2];
    int* ip = ints + 1;
    const int* cip = ints;
    char* cp = chars;
    struct Big* bp = bigs;
    int** ipp = &ip;
    void* vp = ints + 2;
    int* names[2][3];
    int*(*rows)[3] = names;
    struct Big(*groups)[2] = &bigs;
    POINTERS(ip) POINTERS(cip) POINTERS(cp) POINTERS(bp) POINTERS(ipp) POINTERS(vp) POINTERS(ints) POINTERS((&ints[1]))
    POINTERS(rows) POINTERS(groups)
    return wrong * 10 + x;
}
