// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Static initializers that read objects (#5983, C2 of #6202): `const` ones at file scope and in functions, compound literals, string
// literals, and what vectors, complex values and builtins fold to. gcc refuses most of them; clang's program prints the same.
// const_values_main.c runs it.

int printf(const char* format, ...);

typedef unsigned char u8;
typedef int V4i __attribute__((vector_size(16)));
typedef float V4f __attribute__((vector_size(16)));
typedef short V4s __attribute__((vector_size(8)));
typedef unsigned char V16c __attribute__((vector_size(16)));

struct Inner
{
    short x[2];
    const char* text;
};

struct Outer
{
    int a;
    unsigned low : 3;
    int high : 5;
    unsigned long wide : 40;
    struct Inner in[2];
    double d;
    int (*fn)(int);
    const int* p;
};

union Either
{
    int i;
    float f;
    struct
    {
        short lo;
        short hi;
    } s;
};

static int cv_twice(int x)
{
    return 2 * x;
}

int cv_object = 11;
const int cv_five = 5, cv_table[4] = { 1, 2, 3, 4 };
const long long cv_big = 0x123456789abcdefLL;
const __int128 cv_wide = ((__int128)1 << 100) + 7;
const long double cv_ld = 1.25L;
const float cv_float = 2.5f;
const _Complex double cv_complex = 3.0 + 4.0i;
const char cv_text[] = "ab\0cd";
const char* const cv_name = "name" "s";
const _Bool cv_true = 7;
const int* const cv_third = &cv_table[2];
const int* const cv_end = cv_table + 4;
static const struct Outer cv_outer = {
    -1, 5, -9, 0x123456789aULL, { { { 6, 7 }, "one" }, { { 8, 9 }, "two" } }, 0.5, cv_twice, &cv_outer.a,
};
const union Either cv_first = { 5 };
const union Either cv_named = { .s = { 1, 2 } };
const union Either cv_switched = { 7, .f = 1.5f };
const struct
{
    long before;
    union Either either;
    int after;
} cv_holds[2] = { { 7, { .f = 2.5f }, 3 }, { 8, { 6 }, 4 } };
const long cv_address = (long)&cv_object + 4;

// Values of objects.
int cv_a = cv_five + cv_table[3] * 10;
int cv_b = *(&cv_table[3] - 2);
int cv_c = cv_outer.low + cv_outer.high * 100;
unsigned long cv_d = cv_outer.wide + 1;
int cv_e = cv_outer.in[1].x[1] + (&cv_outer)->in[0].x[0];
double cv_f = cv_outer.d * 4 + cv_float;
long double cv_g = cv_ld + cv_five;
__int128 cv_h = cv_wide >> 98;
int cv_i = cv_text[4] + cv_name[5];
int cv_j = cv_first.i + cv_named.s.hi;
float cv_k = cv_switched.f + cv_holds[0].either.f;
int cv_held = cv_holds[1].either.i + cv_holds[1].after;
int cv_l = *cv_third + *(cv_third + 1);
int cv_m = cv_outer.in[1].text[2];
double cv_n = __real__ cv_complex * 10 + __imag__ cv_complex;
int cv_o = cv_true + (int)sizeof cv_text;
u8 cv_p = cv_big;
int cv_q = cv_third == &cv_table[2] && cv_end - cv_third == 2 && cv_third != 0;

// Addresses from objects, and structures as they are.
int (*cv_fn)(int) = cv_outer.fn;
const char* cv_s = cv_outer.in[0].text + 1;
const int* cv_t = cv_third + 1;
long cv_u = cv_address - 4;
struct Outer cv_copy = cv_outer;
struct Inner cv_inner[2] = { cv_outer.in[1], { { 1 }, cv_name } };
struct
{
    int before;
    struct Inner in;
    int after;
} cv_member = { 1, cv_outer.in[0], 3 };

// Compound literals.
int cv_v = (int){ 3 } + ((struct Inner){ { 4, 5 }, "z" }).x[1];
int cv_w = ((const int[]){ 1, 2, 30 })[2] + ((struct Outer){ .in = { [1] = { .text = "pq" } } }).in[1].text[1];
const char* cv_x = ((struct Inner){ { 0 }, "kept" }).text;
int* cv_y = &(int){ 40 } + 0;
int* cv_z = 1 ? (int[]){ 50, 51 } + 1 : 0;
_Thread_local int cv_tls = ((struct Inner){ { 60, 61 }, "t" }).x[1] + cv_five;
_Thread_local const char* cv_tls_text = ((struct Inner){ { 0 }, "thread" }).text + 2;

// Vectors, complex values in braces, builtins.
V4i cv_va = -(V4i){ 1, -2, 3, -4 };
V4i cv_vb = (V4i){ 1, 2, 3, 4 } * 3 + (V4i){ 10, 20, 30, 40 };
V4f cv_vc = 1.5f + (V4f){ 1, 2, 3, 4 };
V4i cv_vd = (V4i){ 1, 5, 3, 9 } > 3;
V4s cv_ve = ~(V4s)0x0001000200030004LL >> 1;
V16c cv_vf = (V16c)((V4i){ 0x01020304, -1, 2, 3 } ^ 0xff);
V4i cv_vg[2] = { (V4i){ 1, 2, 3, 4 } << 2, { 7 } };
const V4i cv_vh = { 9, 8, 7, 6 };
V4i cv_vi = cv_vh - 1;
int cv_vj = 1 ? 2 : ((V4i){ 1 })[0];
_Complex double cv_ca = { 2.0i };
_Complex float cv_cb[2] = { { 1.0f + 2.0fi }, { 3, 4 } };
struct
{
    int n;
    _Complex double z;
} cv_cc = { 1, { 5.0i, } };
_Complex float cv_cd[3] = { { 1, 2 }, 5.0f, { 3, 4 } }; // their parts were lost
// Arrays without a size, which have no room of their own while a literal that is only read is evaluated: the elements before it stay.
int cv_open[] = { 1, ((struct Inner){ { 2, 3 }, "a" }).x[1], 4, [6] = 7, [5] = ((const int[]){ 8, 9 })[1] };
struct Inner cv_open_records[] = { { { 5, ((struct Inner){ { 6, 7 }, "b" }).x[0] }, "first" }, { { ((const short[]){ 8, 9 })[1] }, "second" } };
// An element that starts as a structure's literal and is a number, so the braces around it were left out.
struct
{
    struct Pair
    {
        int a, b;
    } pair;
    int c;
} cv_elided[] = { (struct Pair){ 11, 12 }.b, 13, 14, (struct Pair){ 15, 16 }, 17, 1 ? (struct Pair){ 18, 19 }.a : 0, 20 };
_Complex double cv_cmplx[2] = { __builtin_complex(2.0, -0.0), 1 + __builtin_complex(-1.0, 3.0) * 2 };
struct
{
    int n;
    _Complex float z;
} cv_cmplxf = { 1, __builtin_complex(1.5f, 2.5f) };
struct
{
    int n;
    _Complex long double z;
    int after;
} cv_ce = { 1, { 2, 3 }, 4 };
double cv_nan = __builtin_nan(""), cv_huge = __builtin_huge_val();
float cv_payload = __builtin_nanf("0x123");
// Signaling NaNs (#6783): the payload below the quiet bit, never zero, with every form of the tag.
float cv_nansf_empty = __builtin_nansf("");
float cv_nansf_zero = __builtin_nansf("0");
float cv_nansf_one = __builtin_nansf("1");
float cv_nansf_hex = __builtin_nansf("0x123");
float cv_nansf_adj = __builtin_nansf("0x" "2a");
float cv_nansf_paren = __builtin_nansf(("7"));
float cv_nansf_max = __builtin_nansf("0xffffffffffffffff");
float cv_nansf_mask = __builtin_nansf("0x400000");
double cv_nans_empty = __builtin_nans("");
double cv_nans_zero = __builtin_nans("0");
double cv_nans_one = __builtin_nans("1");
double cv_nans_hex = __builtin_nans("0x12345");
double cv_nans_adj = __builtin_nans("0x" "12345");
double cv_nans_paren = __builtin_nans(("7"));
double cv_nans_max = __builtin_nans("0xffffffffffffffff");
double cv_nans_mask = __builtin_nans("0x8000000000000");
double cv_nans_neg = -__builtin_nans("");
long double cv_nansl_empty = __builtin_nansl("");
long double cv_nansl_zero = __builtin_nansl("0");
long double cv_nansl_one = __builtin_nansl("1");
long double cv_nansl_hex = __builtin_nansl("0x123");
long double cv_nansl_adj = __builtin_nansl("0x" "2a");
long double cv_nansl_paren = __builtin_nansl(("7"));
long double cv_nansl_max = __builtin_nansl("0xffffffffffffffff");
long double cv_nansl_mask = __builtin_nansl("0x4000000000000000");
long double cv_nansl_neg = -__builtin_nansl("");
// The type of an operand that isn't evaluated counts, also when another constant is read after it.
extern unsigned cv_unsigned;
int cv_typed = ((1 ? -1 : cv_unsigned) > 0) + __builtin_offsetof(struct Outer, in[1]) * 0;
int cv_typed_too = __builtin_offsetof(struct Outer, in[1]) * 0 + (int)sizeof(char[2 + 1]) * ((0 ? cv_unsigned : -1) > 0);
double cv_magnitude = __builtin_fabs(-1.5) + __builtin_copysign(4.0, -0.0); // -2.5
int cv_ba = __builtin_popcount(cv_five) + __builtin_ctz(8) * 10 + __builtin_clzll(1) * 100;
int cv_bb = __builtin_strlen(cv_text) * 100 + __builtin_strlen("four" + 1) * 10 + __builtin_abs(-cv_five);
// Its first use has declared strlen (#6555), and it is still a constant.
double cv_declared = __builtin_strlen("abcdef") + 0.5;
unsigned long cv_bc = __builtin_bswap32(1) + __builtin_expect(cv_five, 0);
int cv_bd = __builtin_types_compatible_p(int[], const int[3]) * 10 + __builtin_types_compatible_p(long, long long);
int cv_be = __builtin_choose_expr(sizeof(int) == 4, 6, cv_twice(1));
int cv_bf = __builtin_constant_p(cv_five) * 100 + __builtin_constant_p(cv_object) * 10 + __builtin_constant_p("abc");
int cv_bg = 1 ? 9 : cv_twice(cv_object++);

static void cv_bytes(const char* name, const void* value, unsigned size)
{
    printf("%s", name);
    for (unsigned i = 0; i < size; i += 1)
    {
        printf("%s%02x", i % 4 == 0 ? " " : "", ((const u8*)value)[i]);
    }
    printf("\n");
}

static void cv_automatic(double x)
{
    _Complex double one = { 2.0i }, parts = { x, 2 }, list[2] = { { x + 1.0i }, { 3, x } };
    struct
    {
        int n;
        _Complex float z;
        int after;
    } in = { 1, { 5.0fi, }, 4 };
    printf("%g %g %g %g %g %g %g %g %g %g %d\n", __real__ one, __imag__ one, __real__ parts, __imag__ parts, __real__ list[0], __imag__ list[0], __real__ list[1],
           __imag__ list[1], (double)__real__ in.z, (double)__imag__ in.z, in.after);
}

// A `const` object of a function has the value that its initializer has where it stands, whatever a later scope calls the names in it.
static int cv_scopes(int unknown)
{
    enum { K = 3 };
    typedef short T;
    const int n = K + (int)sizeof(T);
    const int chain = n * n, last = chain + n;
    const struct Inner in = { { 4, 5 }, "inside" };
    const int t[] = { 6, 7, 8 };
    const char* const text = "text";
    const int runs = unknown;
    struct Late;
    enum E;
    const int early = _Generic((enum E*)0, unsigned*: 1, default: 2);
    const int with_tag = sizeof(struct Tag { int a, b; });
    static const int fixed = 90;
    const int* const to_fixed = &fixed;
    int sum = runs;
    {
        enum { K = 100 };
        enum E { E0 };
        typedef long T;
        struct Tag { char c; };
        const int chain = 1000;
        static int a = n, b = last, c = in.x[1] + t[2], d = text[2], e = early, f = with_tag, g = *to_fixed;
        static const char* h = text;
        static const char* i = in.text + 2;
        static struct Inner j = in;
        const T unused = chain + K + (T)sizeof(struct Tag);
        sum += a + b * 2 + c * 3 + d * 5 + e * 7 + f * 11 + g * 13 + (int)unused;
        printf("scopes: %d %d %d %c %d %d %d %s %s %s\n", a, b, c, d, e, f, g, h, i, j.text);
    }
    for (int i = 0; i < 2; i += 1)
    {
        const int n = 70;
        static int again = n + 1;
        again += i;
        sum += again;
    }
    {
        const int n = unknown;
        sum += n;
    }
    return sum;
}

// A `const` object that has another's string literals: they stay the other's, wherever they have a place first, and whatever is taken back
// after that. The last numbers say that the pointers are the same ones.
void cv_shared_first(void)
{
    const struct Inner one = { { 1, 2 }, "first in its own" };
    const struct Inner two = { { 3, 4 }, one.text };
    static const char* before = "padding padding";
    static const char* own = one.text;
    static const char* copy = two.text;
    static const char* tail = two.text + 6;
    printf("%s %s %s %s %d %d\n", before, own, copy, tail, own == copy, tail - own == 6);
}

void cv_shared_copy_first(void)
{
    const struct Inner one = { { 1, 2 }, "copied before" };
    const struct Inner two = { { 3, 4 }, one.text };
    static const char* copy = two.text;
    static const char* own = one.text;
    printf("%s %s %d\n", copy, own, own == copy);
}

void cv_shared_taken_back(void)
{
    const struct Inner one = { { 1, 2 }, "never lost" };
    const char* const names[3] = { "zero", one.text, "two" };
    if (0)
    {
        static const char* dead = names[1];
        printf("%s", dead);
    }
    static int size = sizeof((const char*[]){ names[2], one.text });
    static const char* other = "something in between";
    static const char* list[4] = { names[2], names[1], names[0], one.text };
    static const char* literal = ((struct Inner){ { 5, 6 }, names[0] }).text;
    static char letter = names[2][1];
    printf("%d %s %s %s %s %s %s %c %d %d\n", size, other, list[0], list[1], list[2], list[3], literal, letter, list[1] == list[3], list[2] == literal);
}

// Objects that need each other, the later ones first.
void cv_order(void)
{
    const double a = 1, b = a, c = b + a, d = c + b + a;
    const int list[3] = { d + c, d, b };
    const struct
    {
        int x, y;
    } pair = { list[0] + b, a + list[2] };
    static double values[3] = { pair.x + d, list[1] + pair.y, pair.y + a };
    printf("%g %g %g\n", values[0], values[1], values[2]);
}

// A `const` object waits to be evaluated until something needs it, or a tag is defined. One in its own initializer is no reason (#6202).
static void cv_waiting(int n)
{
    const int chosen = __builtin_choose_expr(1, sizeof(struct CvFirst { char m[3]; }), 9);
    const int typed = (__typeof__(sizeof(struct CvSecond { char m[4]; short s; })))5;
    struct CvThird
    {
        char m[typed];
    } third;
    enum
    {
        CV_CHOSEN = chosen * 10 + typed,
        CV_ASKED = sizeof(({ struct { char m[chosen + typed]; } s; s; })),
    };
    // A size that varies, with builtins in it that only the reader of other constants knows.
    char counted[n + __builtin_popcount(n)];
    char compared[sizeof(char[n]) + __builtin_types_compatible_p(int, int)];
    char measured[sizeof(char[__builtin_choose_expr(1, n, 2) + __builtin_ctz(8)])];
    printf("%d %d %d %d\n", chosen, typed, CV_CHOSEN, CV_ASKED);
    printf("%d %d %d %d\n", (int)sizeof third, (int)sizeof counted, (int)sizeof compared, (int)sizeof measured);
}

// The operand that __builtin_choose_expr doesn't take defines its tag, too, and all of it is read twice for the floating constant.
enum
{
    CV_TAKEN = 1.5 > 1 && __builtin_choose_expr(3, sizeof(struct CvTaken { char m[3]; }), sizeof(struct CvOther { char m[6]; })),
    CV_BOTH = sizeof(struct CvTaken) * 10 + sizeof(struct CvOther),
};

// A `const` object's value goes with its scope. The parameters of the lists here have the name and the place of one from before, and no value.
static inline int cv_first_in_function(void)
{
    const int k = 5;
    static int s = k;
    return s;
}

static inline int cv_list_of_next(const int k, int (*a)[__builtin_constant_p(k) ? 1 : 2])
{
    return (int)sizeof *a + k;
}

static int cv_list_of_block(int x)
{
    {
        const int k = 5;
        static int s = k;
        x += s;
    }
    int (*reads)(const int k, int (*a)[__builtin_constant_p(k) ? 1 : 2]) = cv_list_of_next;
    static int rows[2][2];
    return x + reads(6, rows);
}

static __attribute__((always_inline)) inline int cv_first_of_inlined(int x)
{
    const int k = 6;
    static int s = k;
    return s + x;
}

// The scopes of a statement expression, and of a function that is expanded in place, end in other ways than a block's.
static int cv_list_of_expression(int x)
{
    static int rows[2][2];
    x += ({
        const int k = 5;
        static int s = k;
        s;
    });
    {
        int (*reads)(const int k, int (*a)[__builtin_constant_p(k) ? 1 : 2]) = cv_list_of_next;
        x += reads(6, rows);
    }
    x += cv_first_of_inlined(x);
    int (*again)(const int k, int (*a)[__builtin_constant_p(k) ? 1 : 2]) = cv_list_of_next;
    return x + again(7, rows);
}

int const_values_run(void)
{
    static double cv_nans_local = __builtin_nans("0x2a");
    printf("%d %d %d %lu %d %g %Lg %d\n", cv_a, cv_b, cv_c, cv_d, cv_e, cv_f, cv_g, (int)cv_h);
    printf("%d %d %g %d %d %c %g %d %d %d\n", cv_i, cv_j, (double)cv_k, cv_held, cv_l, cv_m, cv_n, cv_o, cv_p, cv_q);
    printf("%d %s %d %d\n", cv_fn(21), cv_s, *cv_t, cv_u == (long)&cv_object);
    printf("%d %d %s %d %d\n", cv_copy.a, cv_copy.in[1].x[1], cv_copy.in[1].text, cv_copy.fn(4), cv_copy.p == &cv_outer.a);
    printf("%d %s %d %s\n", cv_inner[0].x[0], cv_inner[0].text, cv_inner[1].x[0], cv_inner[1].text);
    printf("%d %d %s %d\n", cv_member.before, cv_member.in.x[1], cv_member.in.text, cv_member.after);
    printf("%d %d %s %d %d %d %s\n", cv_v, cv_w, cv_x, *cv_y, *cv_z, cv_tls, cv_tls_text);
    cv_bytes("va", &cv_va, sizeof cv_va);
    cv_bytes("vb", &cv_vb, sizeof cv_vb);
    cv_bytes("vc", &cv_vc, sizeof cv_vc);
    cv_bytes("vd", &cv_vd, sizeof cv_vd);
    cv_bytes("ve", &cv_ve, sizeof cv_ve);
    cv_bytes("vf", &cv_vf, sizeof cv_vf);
    cv_bytes("vg", &cv_vg, sizeof cv_vg);
    cv_bytes("vi", &cv_vi, sizeof cv_vi);
    cv_bytes("ca", &cv_ca, sizeof cv_ca);
    cv_bytes("cb", &cv_cb, sizeof cv_cb);
    cv_bytes("cc", &cv_cc.z, sizeof cv_cc.z);
    cv_bytes("cd", &cv_cd, sizeof cv_cd);
    cv_bytes("declared", &cv_declared, sizeof cv_declared);
    cv_bytes("open", cv_open, sizeof cv_open);
    printf("%d %d %d %s %d %s\n", (int)(sizeof cv_open_records / sizeof cv_open_records[0]), cv_open_records[0].x[0], cv_open_records[0].x[1], cv_open_records[0].text,
           cv_open_records[1].x[0], cv_open_records[1].text);
    cv_bytes("elided", cv_elided, sizeof cv_elided);
    cv_bytes("cmplx", &cv_cmplx, sizeof cv_cmplx);
    cv_bytes("cmplxf", &cv_cmplxf.z, sizeof cv_cmplxf.z);
    printf("%Lg %Lg %d\n", __real__ cv_ce.z, __imag__ cv_ce.z, cv_ce.after);
    cv_automatic(6);
    cv_bytes("nan", &cv_nan, sizeof cv_nan);
    cv_bytes("huge", &cv_huge, sizeof cv_huge);
    cv_bytes("payload", &cv_payload, sizeof cv_payload);
    cv_bytes("nansf_empty", &cv_nansf_empty, sizeof cv_nansf_empty);
    cv_bytes("nansf_zero", &cv_nansf_zero, sizeof cv_nansf_zero);
    cv_bytes("nansf_one", &cv_nansf_one, sizeof cv_nansf_one);
    cv_bytes("nansf_hex", &cv_nansf_hex, sizeof cv_nansf_hex);
    cv_bytes("nansf_adj", &cv_nansf_adj, sizeof cv_nansf_adj);
    cv_bytes("nansf_paren", &cv_nansf_paren, sizeof cv_nansf_paren);
    cv_bytes("nansf_max", &cv_nansf_max, sizeof cv_nansf_max);
    cv_bytes("nansf_mask", &cv_nansf_mask, sizeof cv_nansf_mask);
    cv_bytes("nans_empty", &cv_nans_empty, sizeof cv_nans_empty);
    cv_bytes("nans_zero", &cv_nans_zero, sizeof cv_nans_zero);
    cv_bytes("nans_one", &cv_nans_one, sizeof cv_nans_one);
    cv_bytes("nans_hex", &cv_nans_hex, sizeof cv_nans_hex);
    cv_bytes("nans_adj", &cv_nans_adj, sizeof cv_nans_adj);
    cv_bytes("nans_paren", &cv_nans_paren, sizeof cv_nans_paren);
    cv_bytes("nans_max", &cv_nans_max, sizeof cv_nans_max);
    cv_bytes("nans_mask", &cv_nans_mask, sizeof cv_nans_mask);
    cv_bytes("nans_neg", &cv_nans_neg, sizeof cv_nans_neg);
    cv_bytes("nans_local", &cv_nans_local, sizeof cv_nans_local);
    cv_bytes("nansl_empty", &cv_nansl_empty, sizeof cv_nansl_empty);
    cv_bytes("nansl_zero", &cv_nansl_zero, sizeof cv_nansl_zero);
    cv_bytes("nansl_one", &cv_nansl_one, sizeof cv_nansl_one);
    cv_bytes("nansl_hex", &cv_nansl_hex, sizeof cv_nansl_hex);
    cv_bytes("nansl_adj", &cv_nansl_adj, sizeof cv_nansl_adj);
    cv_bytes("nansl_paren", &cv_nansl_paren, sizeof cv_nansl_paren);
    cv_bytes("nansl_max", &cv_nansl_max, sizeof cv_nansl_max);
    cv_bytes("nansl_mask", &cv_nansl_mask, sizeof cv_nansl_mask);
    cv_bytes("nansl_neg", &cv_nansl_neg, sizeof cv_nansl_neg);
    printf("%g %d %d\n", cv_magnitude, cv_typed, cv_typed_too);
    printf("%d %d %d %lu %d %d %d %d\n", cv_vj, cv_ba, cv_bb, cv_bc, cv_bd, cv_be, cv_bf, cv_bg);
    printf("%d %d\n", cv_scopes(3), cv_scopes(4));
    cv_shared_first();
    cv_shared_copy_first();
    cv_shared_taken_back();
    cv_order();
    cv_waiting(7);
    printf("%d %d\n", CV_TAKEN, CV_BOTH);
    static int rows[2][2];
    printf("%d %d %d %d\n", cv_first_in_function(), cv_list_of_next(7, rows), cv_list_of_block(1), cv_list_of_expression(1));
    return 0;
}
