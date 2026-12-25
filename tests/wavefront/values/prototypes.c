// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A function that is declared more than once has the prototype that any of its declarations gives (C17 6.2.7p3): an argument
// takes the parameter's type whichever declaration came last, an old-style definition included (#6202). The first part has
// the orders of two and three declarations, for a parameter whose conversion shows in the value; the second blocks, functions
// that wait for a later declaration, and every kind of parameter. All of it is C17 but for gnu_inline: an old-style definition's
// prototype has the promoted types (6.7.6.3p15). prototypes_gnu.c has the others. prototypes_values() writes the values;
// prototypes_main.c prints them.

#define PUT(e) (out[n] = (long)(e), n += 1)

// The declarations: with a prototype and without one, behind another function's in a list, and by a typedef.
#define P(t, f) t f(t);
#define O(t, f) t f();
#define LP(t, f) t f##_first(), f(t);
#define LO(t, f) t f##_first(), f();
#define TP(t, f) typedef t f##_proto(t); f##_proto f;
#define TO(t, f) typedef t f##_open(); f##_open f;
#define BO(t, f) void f##_block(void) { t f(); }
#define SP(t, f) static t f(t);
#define D(t, f) t f(t x) { return x * 2; }
#define K(t, f) t f(x) t x; { return x * 2; }
#define USE(t, f) t (*f##_used)(t) = f;
#define NONE(t, f)

#define CASE_OF(t, f, A, B, C, LATER) \
    A(t, f) B(t, f) C(t, f) \
    static t f##_call(int m) { return f(m); } \
    static int f##_kind(void) { return _Generic(&f, t (*)(t): 1, default: 0); } \
    LATER(t, f)
#define CASE(f, A, B, C, LATER) CASE_OF(long, f, A, B, C, LATER) CASE_OF(double, f##_d, A, B, C, LATER)

CASE(c0, P, P, NONE, D)
CASE(c1, P, O, NONE, D)
CASE(c2, P, LP, NONE, D)
CASE(c3, P, LO, NONE, D)
CASE(c4, P, TP, NONE, D)
CASE(c5, P, TO, NONE, D)
CASE(c6, O, P, NONE, D)
CASE(c7, O, LP, NONE, D)
CASE(c8, O, TP, NONE, D)
CASE(c9, LP, P, NONE, D)
CASE(c10, LP, O, NONE, D)
CASE(c11, LP, LP, NONE, D)
CASE(c12, LP, LO, NONE, D)
CASE(c13, LP, TP, NONE, D)
CASE(c14, LP, TO, NONE, D)
CASE(c15, LO, P, NONE, D)
CASE(c16, LO, LP, NONE, D)
CASE(c17, LO, TP, NONE, D)
CASE(c18, TP, P, NONE, D)
CASE(c19, TP, O, NONE, D)
CASE(c20, TP, LP, NONE, D)
CASE(c21, TP, LO, NONE, D)
CASE(c22, TP, TP, NONE, D)
CASE(c23, TP, TO, NONE, D)
CASE(c24, TO, P, NONE, D)
CASE(c25, TO, LP, NONE, D)
CASE(c26, TO, TP, NONE, D)
CASE(c27, P, K, NONE, NONE)
CASE(c28, LP, K, NONE, NONE)
CASE(c29, TP, K, NONE, NONE)
CASE(c30, SP, K, NONE, NONE)
CASE(c31, SP, D, O, NONE)
CASE(c32, SP, K, LO, NONE)
CASE(c33, K, P, NONE, NONE)
CASE(c34, K, LP, NONE, NONE)
CASE(c35, K, TP, NONE, NONE)
CASE(c36, D, O, NONE, NONE)
CASE(c37, D, LO, NONE, NONE)
CASE(c38, D, TO, NONE, NONE)
CASE(c39, O, P, O, K)
CASE(c40, P, O, K, NONE)
CASE(c41, O, K, P, NONE)
CASE(c42, LO, TP, LO, K)
CASE(c43, K, O, TP, NONE)
CASE(c44, BO, P, NONE, D)
CASE(c45, BO, TP, NONE, K)
CASE(c46, BO, O, LP, D)
CASE(c47, P, BO, NONE, K)
CASE(c48, O, USE, P, D)
CASE(c49, P, USE, O, K)
CASE(c50, K, USE, LP, NONE)
CASE(c51, TO, USE, TP, D)

struct three
{
    long a, b, c;
};

// A block's prototype completes the function in the block, and one without a prototype takes nothing back.
long in_block();
static long block_completes(int m)
{
    long in_block(long);
    return in_block(m) + _Generic(&in_block, long (*)(long): 100, default: 0);
}
static int block_is_over(void)
{
    return _Generic(&in_block, long (*)(int): 1, default: 2) * 10 + _Generic(&in_block, long (*)(long): 1, default: 2);
}
static long block_inside(int m)
{
    {
        long in_block(long);
        m = (int)in_block(m);
    }
    return in_block((long)m);
}
double in_block_d();
static double block_between(int m)
{
    double r = in_block_d((double)m);
    {
        double in_block_d(double);
        r += in_block_d(m);
    }
    return r + in_block_d(1.0);
}
double in_file_d(double);
static double block_keeps(int m)
{
    double in_file_d();
    return in_file_d(m);
}
typedef double Doubles(double);
double by_type();
static double block_type(int m)
{
    Doubles by_type;
    return by_type(m);
}
static double block_type_is_over(double m)
{
    return by_type(m);
}

// The first call is lowered without the prototype behind it.
long waits();
static long call_before(long m)
{
    return waits(m);
}
int kind_before(void)
{
    return _Generic(&waits, long (*)(int): 1, default: 2) + (0 && waits(1, 2));
}
long waits(long);
static long call_behind(int m)
{
    return waits(m);
}
static double defined_later();
static double open_call(int m)
{
    return defined_later((double)m);
}
static double defined_later(x)
    double x;
{
    return x + 1;
}

// Its inline definition is held back, and knows a parameter that the block's declaration left out.
void declares_held_back(void)
{
    long held_back();
}
int a_list_ends(), the_queue_of_functions(); // so that the block has been read
inline long held_back(long x)
{
    return x * 6;
}
long call_held_back(int m)
{
    return held_back(m);
}
extern inline long held_back(long);

// Ten parameters, more than there are registers.
long ten(int, int, int, long, double, void*, long, long, int, int);
long ten(a, b, c, d, e, p, f, g, h, i)
    char a;
    short b;
    unsigned char c;
    long d;
    double e;
    void* p;
    long f, g;
    short h;
    signed char i;
{
    return a + b * 2 + c * 3 + d * 5 + (long)(e * 7) + (p == 0) * 11 + f * 13 + g * 17 + h * 19 + i * 23;
}
static long call_ten(int m)
{
    return ten(m + 300, m + 70000, m, m, m, 0, m, m, m + 70000, m + 300);
}

// Its prototype passes doubles, and the last three come on the stack.
float eleven(double, double, double, double, double, double, double, double, double, double, double);
float eleven(a, b, c, d, e, f, g, h, i, j, k)
    float a, b, c, d, e, f, g, h, i, k;
    double j;
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + (float)j * 10 + k * 11;
}
static float call_eleven(int m)
{
    return eleven(m, m, m, m, m, m, m, m, m, m, m);
}

#define N __attribute__((noinline))
#define A __attribute__((always_inline)) inline
#define OLD_STYLE(f, S) \
    S int f##_char(int); \
    S int f##_char(x) char x; { return x + 1; } \
    S int f##_none(x) char x; { return x + 1; } \
    S long f##_three(int, int, int); \
    S long f##_three(x, c, y) short x; char c; unsigned char y; { return x * 3 + c + y; } \
    S float f##_both(double, double); \
    S float f##_both(x, y) float x; double y; { return x + (float)y; } \
    S double f##_float(double); \
    S double f##_float(x) float x; { return x; } \
    S float f##_floats(x, c) float x; char c; { return x * c; } \
    static long f##_call(int m) \
    { \
        return f##_char(m) * 3L + f##_none(m) * 7L + f##_three(m, m, m) * 11L + (long)f##_both(m, m) * 13L + \
               ((long)f##_float(16777217 + m) - 16777216) * 17L + (long)f##_floats((double)m, 3) * 19L; \
    }
OLD_STYLE(plain, )
OLD_STYLE(internal, static)
OLD_STYLE(apart, static N)
OLD_STYLE(always, static A)
OLD_STYLE(maybe, static inline)

int truth(int);
int truth(x)
    _Bool x;
{
    return x;
}
__int128 wide(__int128);
__int128 wide();
__int128 wide(x)
    __int128 x;
{
    return x;
}
long double extended();
long double extended(long double), extended_too();
long double extended();
struct three whole(struct three, int*);
struct three whole();
struct three whole(s, p)
    struct three s;
    int* p;
{
    s.a += *p;
    return s;
}
int many(const char*, ...);
void* as_pointer(unsigned long);
void* as_pointer();
long (in_parentheses)();
long (in_parentheses)(long);
long* moved();
long* moved(long*, long);
int (*chosen())(int);
int (*chosen(long))(int);
static inline long thrice(long);
static inline long thrice(x)
    long x;
{
    return x * 3;
}
extern inline __attribute__((always_inline, gnu_inline)) long always(long x)
{
    return x * 5;
}
long always();

// `(void)` is a prototype, too, and a definition with `()` gives none, whatever the function returns.
int nothing(void);
int nothing();
static int nothing_kind(void)
{
    return nothing() + _Generic(&nothing, int (*)(void): 10, default: 0) + _Generic(&nothing, int (*)(int): 100, default: 0);
}
int nothing()
{
    return 3;
}
int closed_later()
{
    return 4;
}
int kind_while_open(void)
{
    return _Generic(&closed_later, int (*)(int): 1, default: 2) + (0 && closed_later(1, 2));
}
int closed_later(void);
int kind_when_closed(void)
{
    return _Generic(&closed_later, int (*)(int): 1, default: 2) + closed_later();
}
double open_d()
{
    return 2.5;
}
double closed_d(void);
double closed_d()
{
    return 2.5;
}
static inline double open_inline()
{
    return 4.5;
}
static int open_kinds(int m)
{
    return (int)(open_d() * 2) + (m == 0 ? (int)open_d(m) : 0) + _Generic(&open_d, double (*)(int): 10, default: 0) + _Generic(&closed_d, double (*)(int): 100, default: 0) +
           (int)closed_d() * 1000 + _Generic(&open_inline, double (*)(int): 10000, default: 0) + (int)(open_inline() * 2) * 100000;
}

int prototypes_values(long* out)
{
    static const int v[] = { -3, 0, 250, 300, 65535, -70001 };
    int n = 0;
#define CALL(f) PUT(f##_call(-3)), PUT(f##_kind()), PUT(f##_d_call(7)), PUT(f##_d_kind())
    CALL(c0); CALL(c1); CALL(c2); CALL(c3); CALL(c4); CALL(c5);
    CALL(c6); CALL(c7); CALL(c8); CALL(c9); CALL(c10); CALL(c11);
    CALL(c12); CALL(c13); CALL(c14); CALL(c15); CALL(c16); CALL(c17);
    CALL(c18); CALL(c19); CALL(c20); CALL(c21); CALL(c22); CALL(c23);
    CALL(c24); CALL(c25); CALL(c26); CALL(c27); CALL(c28); CALL(c29);
    CALL(c30); CALL(c31); CALL(c32); CALL(c33); CALL(c34); CALL(c35);
    CALL(c36); CALL(c37); CALL(c38); CALL(c39); CALL(c40); CALL(c41);
    CALL(c42); CALL(c43); CALL(c44); CALL(c45); CALL(c46); CALL(c47);
    CALL(c48); CALL(c49); CALL(c50); CALL(c51);
    for (int i = 0; i < (int)(sizeof v / sizeof *v); i += 1)
    {
        const int m = v[i];
        long items[4] = { 1, 2, 3, 4 };
        struct three s = { m, 2, 3 };
        PUT(block_completes(m)), PUT(block_inside(m)), PUT(block_between(m)), PUT(block_keeps(m)), PUT(block_type(m)), PUT(block_type_is_over(m));
        PUT(call_before(m)), PUT(call_behind(m)), PUT(open_call(m)), PUT(call_held_back(m)), PUT(call_ten(m)), PUT(call_eleven(m));
        PUT(plain_call(m)), PUT(internal_call(m)), PUT(apart_call(m)), PUT(always_call(m)), PUT(maybe_call(m));
        PUT(truth(m != 0)), PUT(truth(0)), PUT(wide(m) >> 64), PUT(extended(m)), PUT(whole(s, &m).a + whole(s, &m).c);
        PUT(many("%", m, 2.5, 3L)), PUT((long)as_pointer(m)), PUT(in_parentheses(m)), PUT(*moved(items + 3, (char)m % 4)), PUT(chosen(m)(m));
        PUT(thrice(m)), PUT(always(m)), PUT(open_kinds(m));
    }
    PUT(block_is_over()), PUT(nothing_kind()), PUT(kind_before()), PUT(kind_while_open()), PUT(kind_when_closed());
    return n;
}

long in_block(long x)
{
    return x * 2;
}
double in_block_d(double x)
{
    return x * 2;
}
double in_file_d(double x)
{
    return x * 2;
}
double by_type(double x)
{
    return x * 2;
}
long waits(long x)
{
    return x * 2;
}
long double extended(long double x)
{
    return x * 2;
}
void* as_pointer(unsigned long x)
{
    return (void*)(x >> 8);
}
long in_parentheses(long x)
{
    return x * 9;
}
long* moved(long* p, long m)
{
    return p + (m > 0 ? -m : m);
}
static int plus_one(int x)
{
    return x + 1;
}
static int minus_one(int x)
{
    return x - 1;
}
int (*chosen(long x))(int)
{
    return x < 0 ? minus_one : plus_one;
}
int many(const char* format, ...)
{
    __builtin_va_list list;
    __builtin_va_start(list, format);
    const int i = __builtin_va_arg(list, int);
    const double d = __builtin_va_arg(list, double);
    const long l = __builtin_va_arg(list, long);
    __builtin_va_end(list);
    return (int)(i + d * 2 + l);
}
