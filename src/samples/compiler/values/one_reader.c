// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What only one reader of declarators gets right everywhere (#6202, T2). A function typedef declares a function wherever it stands
// in a list, at file scope and in a block, though it is defined in another unit (#5784). A size in a type name is computed once, each
// time that the program reaches it: in `__auto_type`'s initializer, in va_arg and in a cast to a pointer to a function (#6223). GNU C's
// `__typeof__` evaluates an expression whose type has a variable size (#6227). And 63 parentheses around a name (C17 5.2.4.1).
// one_reader_main.c has the other unit's functions and prints or_results.

typedef int F(int);
typedef int A[3];

#define PUT(e) *out++ = (long)(e)
#define IS(e, T) _Generic((e), T: 1, default: 0)

// Lists whose functions come behind a pointer, an array, an initializer, another function and an object.
F *or_p, or_a;
F *or_q = 0, or_b;
F *or_r[2], or_c, *or_s = or_c;
int or_x = 5, or_d(int), *or_y = &or_x, (*or_t)(int) = or_d, or_e(int), or_z[2] = { 1, 2 };
F or_f, *or_u, or_g;
extern __typeof__(or_a) *or_v, or_h;
static F or_i, *or_w = or_i;
static int or_i(int x) { return x + 1000; }
typedef F *P, G, *Q[2];
G *or_g2, or_j;

static int through(F *f, int x) { return f(x); }

static long *lists(long *out)
{
    or_p = or_a;
    or_r[0] = or_c;
    or_r[1] = &or_c;
    or_u = or_g;
    or_g2 = or_j;
    PUT(or_a(1) + (or_p == or_a));
    PUT(through(or_b, 2) + (or_q == 0));
    PUT(or_r[0](3) + or_r[1](4) + or_s(5));
    PUT(or_d(6) + or_t(7) + *or_y + or_e(8) + or_z[1]);
    PUT(or_f(9) + or_u(10));
    PUT(or_h(11) + or_i(12) + or_w(13) + or_g2(14));
    PUT(sizeof or_r + sizeof(Q));
    PUT(IS(&or_a, F *) + IS(&or_b, F *) * 10 + IS(&or_c, P) * 100 + IS(&or_j, F *) * 1000);
    return out;
}

static long *block_lists(long *out)
{
    F *p = or_a, or_k;
    F *q = 0, or_l, *r[2] = { or_k, or_l };
    int n = 2, or_m(int), *s = &n, (*t)(int) = or_m;
    extern F *or_p, or_n;
    typedef F *LP, LF;
    LP u = or_k;
    LF *v = u, or_o;
    PUT(p(1) + or_k(2) + (q == 0));
    PUT(through(or_l, 3) + r[0](4) + r[1](5));
    PUT(or_m(6) + t(7) + *s);
    PUT(or_n(8) + or_p(9) + v(10) + or_o(11));
    PUT(({ int or_a(int), k = 3; or_a(k); }));
    PUT(sizeof(({ F or_a; or_a; })) + IS(({ F or_a; or_a; }), F *));
    PUT(sizeof(({ int or_a(int); or_a; })) + IS(({ int *q, or_a(int); or_a; }), F *) + IS(({ int (*or_never(int))(void); &or_never; }), int (*(*)(int))(void)));
    return out;
}

static int calls;
static int size(void) { calls += 1; return 3; }
static int zero(void) { calls += 100; return 0; }

static void *argument(int k, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, k);
    int(*p)[3] = __builtin_va_arg(ap, int (*)[size()]);
    __builtin_va_end(ap);
    return p;
}

// The statements of a block of its own, and how often they called: size() counts 1 and zero() 100.
#define CALLS(...)     \
    {                  \
        calls = 0;     \
        __VA_ARGS__;   \
        PUT(calls);    \
    }

static long *sizes(long *out, int n)
{
    int a[2][n];
    int (*p)[n] = a;
    int k = n;
    CALLS(__auto_type q = (int (*)[size()])a; PUT((char *)(q + 1) - (char *)q))
    CALLS(__auto_type q = n > 2 ? (int (*)[size() + 1])a : 0; PUT(sizeof *q))
    CALLS(__auto_type q = (int (*)[++k])a; PUT((char *)(q + 1) - (char *)q + k * 100))
    CALLS(PUT(argument(0, a) == (void *)a))
    CALLS(void *c = (int (*(*)(void))[size()])0; PUT(c == 0))
    CALLS(void *c = (int (*(*)(int (*)[zero()]))[size()])0; PUT(c == 0))
    CALLS(int (*(*g)(void))[size()] = 0; PUT(g == 0))
    CALLS(__typeof__(a[zero()]) b; PUT(sizeof b))
    CALLS(__typeof__(p + zero()) q = p; PUT(sizeof *q))
    CALLS(__typeof__(a[zero()]) *q = p, *r = q; __typeof__(int[size()]) b, c; PUT((q == r) + sizeof b + sizeof c))
    CALLS(PUT(sizeof(__typeof__(a[zero()]))))
    CALLS(PUT(sizeof(__typeof__(a[zero()]) *)))
    CALLS(PUT(((__typeof__(p + (n - 3)))(void *)a)[1] == a[1]))
    CALLS(__typeof__(int (*)[size()]) q = a; PUT(sizeof *q))
    CALLS(__typeof__(calls += 7) x = 1; PUT(x))
    CALLS(typedef __typeof__(a[zero()]) Row; Row b, *c = &b; PUT(sizeof b + sizeof *c))
    CALLS(__typeof__(*(int (*)[size() + sizeof(enum { K = 2 })])a) b; PUT(sizeof b + K))
    CALLS(for (int i = 0; i < 4; i++) { int (*q)[size() + i] = (void *)a; PUT(sizeof *q); })
    return out;
}

// The sizes in a definition's own parameters are computed at each entry, however it is declared, called, copied or put off, and
// those in every other list never (C17 6.7.6.2p5, 6.9.1p10).
typedef int Matrix[2][3];
#define ROW __typeof__(int (*)[size()])
static int row_plain(int n, ROW a) { return a[1][0] + (int)sizeof *a + n; }
static int row_later(int, ROW);
static inline int row_inline(int n, ROW a) { return a[1][0] + (int)sizeof *a + n; }
static inline __attribute__((always_inline)) int row_always(int n, ROW a) { return a[1][0] + (int)sizeof *a + n; }
static int row_old(n, a, b) int n; ROW a, b; { return a[1][0] + b[0][1] + (int)sizeof *b + n; }
static int row_lost(__typeof__(int[size()]) a, const __typeof__(int[2][size() + zero()]) b) { return a[1] + b[1][1] + (int)sizeof *b; }
static int row_twice(int n, __typeof__(ROW) a, int (*b)[size()], int c[n + size()]) { return a[1][0] + b[1][1] + c[2]; }
static int row_inner(int n, int (*f)(ROW, int[size()]), int (*(*g)(void))[size()]) { return n + (f == 0) + (g == 0); }
static int row_body(int n, int (*a)[3])
{
    ROW p = a, q = a;
    return ({ __typeof__(a[zero()]) *r = a, *s = r; s[1][1]; }) + p[1][0] + q[1][2] + n;
}

static long *parameters(long *out)
{
    static Matrix m = { { 1, 2, 3 }, { 4, 5, 6 } };
    int(*pointer)(int, ROW) = row_plain;
    CALLS(PUT(row_plain(1, m) + row_plain(2, m) * 100))
    CALLS(PUT(pointer(1, m)); PUT(sizeof pointer(1, m)))
    CALLS(PUT(row_later(1, m)))
    CALLS(for (int i = 0; i < 3; i++) PUT(row_inline(i, m)))
    CALLS(for (int i = 0; i < 3; i++) PUT(row_always(i, m)))
    CALLS(PUT(row_old(1, m, m)))
    CALLS(PUT(row_lost(m[0], m)))
    CALLS(PUT(row_twice(0, m, m, m[0])))
    CALLS(PUT(row_inner(1, 0, 0)))
    CALLS(PUT(row_body(1, m)))
    CALLS(int row_plain(int, ROW); PUT(row_plain(3, m)))
    CALLS(int z[row_plain(1, m)]; PUT(sizeof z))
    return out;
}

static int row_later(int n, ROW a) { return a[1][0] + (int)sizeof *a + n; }

// Attributes and qualifiers behind a star, and as many parentheses as a name can have.
#define P7(x) (((((((x)))))))
#define P63(x) P7(P7(P7(P7(P7(P7(P7(P7(P7(x)))))))))
struct Places
{
    int *__attribute__((aligned(16))) const a;
    int P63(b), P63(*c), P63(d)[2];
    int (*__attribute__((unused)) volatile e)[4], *const *f;
};
static struct Places places;
static int P63(parens)(int P63(x)) { return x + 1; }
static int (*(P7(parens_too))(int k))(int) { return k ? parens : 0; }

static long *shapes(long *out)
{
    int P63(x) = 4, P63(*y) = &x, P63(z)[2] = { 5, 6 };
    typedef int P63(T);
    T t = 7;
    PUT(IS(&places.a, int *const *) + IS(&places.c, int **) * 10 + IS(&places.e, int (*volatile *)[4]) * 100 + IS(&places.f, int *const **) * 1000);
    PUT(sizeof places.d + (long)(char *)&places.b - (long)(char *)&places);
    PUT(parens(x) * 1000 + parens_too(1)(*y) * 100 + z[1] * 10 + t);
    PUT(sizeof(int(*P7([2]))[3]));
    return out;
}

// Sizes whose value or operators the expression around them could take for its own, and a pointer that is atomic.
static int atomic_size(void)
{
    int array[3] = { 0 };
    int (*_Atomic p)[(int){ 3 }]; // with an initializer the size would be constant
    p = &array;                   // sizeof evaluates *p
    return (int)sizeof *p + (&p == 0); // whose address keeps it in memory
}

static long *sizes_within(long *out, int n, int *q)
{
    PUT(sizeof *(int (*)[1 ? 3 : n])q);
    PUT(sizeof *(int (*)[n ? n : 9])q);
    PUT((*(int (*)[n ? n : 9])q)[1] * 10 + -*(*(int (*)[n && q ? n : 9])q + 2));
    PUT(!(int (*)[n ? n : 9])q + 2 * sizeof *(int (*)[(n || q) + 2])q);
    PUT(atomic_size());
    return out;
}

int or_results(long *results)
{
    long *out = results;
    out = lists(out);
    out = block_lists(out);
    out = sizes(out, 3);
    out = parameters(out);
    out = shapes(out);
    out = sizes_within(out, 3, (int[]){ 5, 6, 7 });
    return (int)(out - results);
}
