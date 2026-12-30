// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What a name means behind more than one declaration of it at file scope (#6202, T4): the composite type of an object and of a
// function (C17 6.2.7p3-4), a function declared through a typedef anywhere in a list, and which of two bodies counts. Each value is
// computed, and redeclare_main.c, which the values suite builds with clang, reads the objects from outside, where their size shows.

#define PUT(e) (out[n] = (long)(e), n += 1)

// An array that an earlier declaration counts has that size, however many elements its initializer has.
extern int rd_four[4];
int rd_four[] = { 1, 2 };
int rd_after_four = 77;
int rd_tentative[5];
int rd_tentative[] = { 3 };
extern char rd_text[8];
char rd_text[] = "abc";
extern short rd_rows[3][2];
short rd_rows[][2] = { { 1, 2 }, { 3 } };
typedef int rd_open[];
extern int rd_named[4];
rd_open rd_named = { 9, 8 };
extern _Thread_local int rd_thread[4];
_Thread_local int rd_thread[] = { 5 };
// An attribute may come before the storage class.
__attribute__((aligned(8))) _Thread_local int rd_attr_thread = 4;
__attribute__((weak)) __thread int rd_attr_weak = 6;
static __attribute__((unused)) _Thread_local int rd_attr_static = 7;
int* rd_attr_static_place(void)
{
    return &rd_attr_static;
}
extern int rd_two[2];
int rd_counted[] = { 1, 2, 3 };
extern int rd_counted[];
int rd_two[] = { 6, 7 };

// The same behind a tile's end: an initializer that is read in parts.
#define TEN(x) x, x, x, x, x, x, x, x, x, x
#define THOUSAND(x) TEN(TEN(TEN(x)))
extern int rd_long[20016];
int rd_long[] = { THOUSAND(1), THOUSAND(2), THOUSAND(3), THOUSAND(4), THOUSAND(5), THOUSAND(6), THOUSAND(7), THOUSAND(8), THOUSAND(9), 10 };

// Objects of zero bytes that a later declaration defines, moves to a stronger alignment or leaves alone, between others. .bss and .tbss
// close the places that are left (#6587), and no object may share one with another.
_Thread_local char rd_zero_a = 0;
_Thread_local int rd_zero_b;
extern _Thread_local int rd_zero_b;
_Thread_local char rd_zero_c[3];
_Thread_local long rd_zero_d __attribute__((aligned(8)));
_Thread_local short rd_zero_e = 0;
_Thread_local int rd_zero_b = 0;
_Thread_local long rd_zero_d __attribute__((aligned(64)));
extern _Thread_local short rd_zero_e;
_Thread_local char rd_zero_c[3] = { 0 };
_Thread_local char rd_zero_f;
_Thread_local int rd_zero_g;
_Thread_local int rd_zero_g = 5;
char rd_plain_a = 0;
int rd_plain_b;
char rd_plain_c[3];
long rd_plain_d;
extern long rd_plain_d __attribute__((aligned(128)));
int rd_plain_b = 0;
char rd_plain_c[3] = { 0 };
char rd_plain_e;
long rd_plain_d = 0;

static long rd_zeros(void)
{
    // Each gets a value of its own, which has to be there when all are written.
    rd_zero_a = 1;
    rd_zero_b = 2;
    rd_zero_c[0] = rd_zero_c[1] = rd_zero_c[2] = 3;
    rd_zero_d = 4;
    rd_zero_e = 5;
    rd_zero_f = 6;
    rd_plain_a = 7;
    rd_plain_b = 8;
    rd_plain_c[0] = rd_plain_c[1] = rd_plain_c[2] = 9;
    rd_plain_d = 10;
    rd_plain_e = 11;
    return rd_zero_a + rd_zero_b * 10l + (rd_zero_c[0] + rd_zero_c[1] + rd_zero_c[2]) * 100l + rd_zero_d * 10000l + rd_zero_e * 100000l + rd_zero_f * 1000000l +
           rd_zero_g * 10000000l + rd_plain_a * 100000000l + rd_plain_b * 1000000000l + (rd_plain_c[0] + rd_plain_c[1] + rd_plain_c[2]) * 10000000000l +
           rd_plain_d * 1000000000000l + rd_plain_e * 100000000000000l;
}

// Functions through a typedef, behind another declarator, in parentheses, and with an alignment of the type's.
typedef int rd_fn(int);
typedef int rd_far_fn(int) __attribute__((aligned(64)));
rd_fn *rd_pointer, rd_listed;
static rd_fn rd_static_a, *rd_static_pointer, rd_static_b;
rd_fn(rd_in_parentheses);
rd_far_fn rd_far;
extern rd_fn *rd_unused, rd_alias __attribute__((alias("rd_listed")));
typedef __typeof__(rd_far(1)) rd_far_result;

int rd_listed(int a)
{
    return a + 1;
}

static int rd_static_a(int a)
{
    return a + 2;
}

static int rd_static_b(int a)
{
    return a + 3;
}

int rd_in_parentheses(int a)
{
    return a + 4;
}

int rd_far(int a)
{
    return a + 5;
}

// A pointer to an array that one declaration counts, as a parameter and as a result: a call before and a call behind the definition.
int rd_sizes(int (*a)[], int (*b)[4]);
int rd_sizes(int (*a)[3], int (*b)[]);
static int (*rd_row(int i))[];
static int (*rd_row(int i))[3];
static int rd_grid[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };

static int rd_before(void)
{
    return (int)sizeof *rd_row(0) + rd_row(1)[0][2] + rd_row(0)[1][1];
}

static int (*rd_row(int i))[]
{
    return &rd_grid[i];
}

static int rd_behind(void)
{
    return (int)sizeof *rd_row(0) + rd_row(1)[0][2] + rd_row(0)[1][1];
}

int rd_sizes(int (*a)[3], int (*b)[4])
{
    return (int)(sizeof *a + sizeof *b);
}

// No prototype, then one: a call takes what is visible where it stands.
double rd_half();

static double rd_half_promoted(float a)
{
    return rd_half(a);
}

double rd_half(double);

static double rd_half_converted(int a)
{
    return rd_half(a);
}

double rd_half(a)
    float a;
{
    return a / 2;
}

double rd_half(double);

// An old-style definition behind a prototype, and in front of one.
int rd_old(int, double);

int rd_old(a, b)
    int a;
    float b;
{
    return a * 100 + (int)b;
}

int rd_old(int a, double b);

int rd_many(a, b, c, d, e, f, g, h, i)
    int a, b, c, d, e, f, g, h, i;
{
    return a + b + c + d + e + f + g + h + i * 10;
}

int rd_many(int, int, int, int, int, int, int, int, int);

// GNU C's definitions for inlining alone don't count.
extern inline __attribute__((gnu_inline)) int rd_real(void)
{
    return 1;
}

int rd_real(void)
{
    return 1;
}

extern inline __attribute__((gnu_inline)) int rd_replaced(void)
{
    return 1;
}

static int rd_replaced(void)
{
    return 2;
}

// What a list's own text defines is defined once, though a constant is read more than once.
int rd_read_twice = sizeof(struct rd_inner { int a; long b; }) + sizeof(enum { RD_P = 3, RD_Q });
struct rd_inner rd_inner_object = { RD_P, RD_Q };

// A function that a block declares ends with the block.
static int rd_block_function(int a)
{
    int result = a;
    {
        int rd_name(int);
        result = result > 5 ? rd_name(result) : result;
    }
    return result;
}

static int rd_uses_type(int a)
{
    typedef char rd_name;
    return (int)sizeof(rd_name) + a;
}

// The same words but for the parameters' names, in every form in which a name can stand.
typedef struct rd_inner rd_pair;
long rd_words(int a, const char *b, void (*c)(int d, char *e), rd_pair, struct rd_inner *f, unsigned g[], int *restrict h);
long rd_words(int, const char *, void (*)(int, char *), rd_pair one, struct rd_inner *, unsigned two[], int *restrict three);

long rd_words(int x, const char *y, void (*z)(int, char *), rd_pair p, struct rd_inner *q, unsigned r[], int *restrict s)
{
    char c = 0;
    z(x, &c);
    return x + y[0] + p.a + q->b + (long)r[1] + *s + c;
}

static void rd_set(int a, char *b)
{
    *b = (char)(a + 1);
}

// A tag or an enumerator that a list declares in an array's size is no part of the parameter's type, which is a pointer. The body has it.
static int rd_sized(int *a);
static int rd_sized_before(int *a)
{
    return rd_sized(a);
}

static int rd_sized(int a[sizeof(struct rd_own { char c[3]; })])
{
    return a[1] * 10 + (int)sizeof(struct rd_own);
}

int rd_sized_varies(int n, int *a);
int rd_sized_varies(int n, int a[n + sizeof(struct rd_own { char c[5]; })])
{
    return a[n] * 10 + (int)sizeof(struct rd_own);
}

static inline int rd_sized_inline(int *a, unsigned long b);
static inline int rd_sized_inline(int a[sizeof(enum { rd_own_k = 4 }) + sizeof(struct rd_own { char c[7]; })], __typeof__(sizeof(int)) b)
{
    return (a[rd_own_k - 3] * 10 + (int)sizeof(struct rd_own)) * 10 + (int)b;
}

static int rd_sized_row(int (*a)[2], ...);
static int rd_sized_row(int a[sizeof(struct rd_own *)][sizeof(struct rd_own { char c[2]; })], ...)
{
    return (int)sizeof *a * 10 + (int)sizeof(struct rd_own);
}

int redeclare_values(long *out);
int redeclare_values(long *out)
{
    int n = 0;
    int a[3];
    int b[4];
    unsigned two[2] = { 100, 200 };
    int thousand = 1000;
    struct rd_inner pair = { 10000, 100000 };
    PUT(sizeof rd_four), PUT(rd_four[3]), PUT(rd_after_four), PUT(sizeof rd_tentative), PUT(sizeof rd_text), PUT(sizeof rd_rows);
    PUT(sizeof rd_named), PUT(rd_named[1] + rd_named[3]), PUT(sizeof rd_thread), PUT(rd_thread[0] + rd_thread[3]), PUT(sizeof rd_counted);
    PUT(sizeof rd_two), PUT(sizeof rd_long), PUT(rd_long[8999]), PUT(rd_long[9000]), PUT(rd_long[20015]);
    rd_pointer = rd_listed;
    rd_static_pointer = rd_static_b;
    PUT(rd_pointer(10)), PUT(rd_static_a(20)), PUT(rd_static_pointer(30)), PUT(rd_in_parentheses(40)), PUT(rd_far(50)), PUT(rd_alias(60));
    PUT(_Generic(rd_far(1), int: 1, default: 2)), PUT(sizeof(rd_far_result)), PUT(_Generic((rd_far_result *)0, int *: 1, default: 2));
    PUT(rd_before()), PUT(rd_behind()), PUT(rd_sizes(&a, &b));
    PUT(rd_half_promoted(3.0f) * 10), PUT(rd_half_converted(5) * 10), PUT(rd_old(4, 7.5)), PUT(rd_many(1, 2, 3, 4, 5, 6, 7, 8, 9));
    PUT(rd_real()), PUT(rd_replaced()), PUT(rd_read_twice), PUT(rd_inner_object.b), PUT(rd_block_function(5)), PUT(rd_block_function(6)), PUT(rd_uses_type(3));
    PUT(rd_words(1, "0", rd_set, rd_inner_object, &pair, two, &thousand));
    PUT(rd_zeros());
    PUT((unsigned long)&rd_zero_d % 64u);
    PUT((unsigned long)&rd_plain_d % 128u);
    int sized[2] = { 0, thousand / 200 };
    PUT(rd_sized_before(sized)), PUT(rd_sized_varies(1, sized)), PUT(rd_sized_inline(sized, 6)), PUT(rd_sized_row(0, 1));
    return n;
}
