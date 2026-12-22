// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Declarators with a function inside another declarator, without a typedef: objects, members, locals, parameters, typedefs
// and type names that point to a function returning a pointer to an array or a function (#6041), functions whose result
// points to such a function, defined and declared (#5960), and `__typeof__` of a function, which is the function's type and
// not a pointer to it (#6042). Each is called through, and _Generic checks its type with its pointer levels.
// fn_declarators_main.c prints fd_results.

#define IS(e, T) _Generic((e), T: 1, default: 0)

typedef short (*Row)[5];

static short rows[3][5] = { { 1, 2, 3, 4, 5 }, { 6, 7, 8, 9, 10 }, { 11, 12, 13, 14, 15 } };
static Row row(int i) { return rows + i; }
static short (*row2(int i))[5] { return rows + (2 - i); }
static int inc(long x) { return (int)x + 1; }
static int dbl(long x) { return (int)x * 2; }
static int (*pick(int k))(long) { return k ? inc : dbl; }
static long seven(void) { return 7; }
static long eight(void) { return 8; }
static long (*num(int k))(void) { return k ? seven : eight; }

// Functions whose result points to a function that returns a pointer.
long (*(*num2(int k))(int))(void);
long (*(*num2(int k))(int))(void) { return k ? num : 0; }
static short (*(*rowfn(int k))(int))[5] { return k ? row : row2; }
static int (*(*(*pick3(int a))(char))(int))(long);
static int (*(*pick2(char c))(int))(long) { return c ? pick : 0; }
static int (*(*(*pick3(int a))(char))(int))(long) { return a ? pick2 : 0; }
static int (*(__attribute__((noinline)) *attributed(int k))(int))(long) { return k ? pick : 0; }
static inline int (*(*inlined(int k))(int))(long) { return k ? pick : 0; }
static int (*(*old_style(a, b))(int))(long) char a; long b; { return a == b ? pick : 0; }
static int (*(*variadic(int k, ...))(int))(long) { return k ? pick : 0; }
int (*(*listed(int))(int))(long), listed_n = 3, (*(*listed_p)(int))(long) = pick;
int (*(*listed(int k))(int))(long) { return k ? pick : 0; }

// Functions whose result is a pointer to a pointer.
static short (*row_slot)[5] = rows + 1;
static int (*fn_slot)(long) = dbl;
static short (**slot(int a))[5] { return a ? &row_slot : 0; }
static int (**fslot(int a))(long) { return a ? &fn_slot : 0; }
static int (*(parens)(int k))(long) { return k ? inc : dbl; }
static int (*(parens2(int k)))(long) { return k ? inc : dbl; }

// Objects.
static short (*(*o_row)(int))[5] = row;
static int (*(*o_fn)(int))(long) = pick;
static short (*(*o_rows[2])(int))[5] = { row, row2 };
static short (*(*o_unsized[])(int))[5] = { row, row2, row };
static short (*(**o_ptr)(int))[5] = &o_row;
static long (*(*(*o_deep)(int))(int))(void) = num2;
static const int o_int = 41;
static const int(*o_plain) = &o_int;
static const int* (*o_plain2) = &o_plain;
static __thread short (*(*o_tls)(int))[5] = row2;
extern short (*(*o_ext)(int))[5];
short (*(*o_ext)(int))[5] = row;

struct Members
{
    char before;
    short (*(*r)(int))[5];
    int (*(*f)(int))(long);
    short (*(*a[2])(int))[5];
    long (*(*(*deep)(int))(int))(void);
    char after;
};
static const struct Members members = { 1, row, pick, { row2, row }, num2, 2 };

typedef short (*(*RowFn)(int))[5];
typedef int (*(*FnFn)(int))(long);
typedef short (*(*RowFns[2])(int))[5];
typedef long (*(*NumFn(int))(int))(void); // a function type

static int parameters(short (*(*r)(int))[5], int (*(*f)(int))(long), long (*(*g(int))(int))(void), short (*(*const* a)(int))[5])
{
    return (*r(1))[2] * 1000 + f(0)(30) * 10 + (int)g(1)(1)() + (*a[1](0))[0] + IS(r, short (*(*)(int))[5]) + IS(r(0), short (*)[5]) +
           IS(f(0), int (*)(long)) + IS(g(1)(1), long (*)(void));
}

static int old_parameters(r, f) short (*(*r)(int))[5]; int (*(*f)(int))(long);
{
    return (*r(1))[3] + f(1)(5) + IS(f, FnFn) + IS(r, RowFn);
}

static int objects(int* out)
{
    int n = 0;
    out[n++] = (*o_row(1))[2] + (int)sizeof(*o_row(1)) + IS(o_row, RowFn) + IS(o_row(0), Row);
    out[n++] = o_fn(1)(5) + o_fn(0)(5) + IS(o_fn, FnFn) + IS(o_fn(1), int (*)(long));
    out[n++] = (*o_rows[1](0))[1] + (*o_rows[0](0))[1] + (int)(sizeof(o_unsized) / sizeof(o_unsized[0])) + (*o_unsized[2](2))[4];
    out[n++] = (*(*o_ptr)(1))[3] + IS(o_ptr, RowFn*) + 10 * IS(o_ptr, RowFn);
    out[n++] = (int)o_deep(1)(0)() + IS(o_deep(1), long (*(*)(int))(void)) + *o_plain + **o_plain2 + IS(o_plain, const int*) + IS(o_plain2, const int**);
    out[n++] = (*o_tls(0))[4] + (*o_ext(2))[4];
    out[n++] = (*members.r(1))[1] + members.f(1)(9) + (*members.a[0](0))[2] + (int)members.deep(1)(1)() + members.before + members.after;
    out[n++] = IS(members.r, RowFn) + IS(members.f(1), int (*)(long)) + (int)sizeof(*members.a[1](0)) + (int)sizeof(members);
    out[n++] = listed(1)(1)(1) + listed_n + listed_p(0)(8) + IS(listed_p, FnFn);
    return n;
}

static int functions(int* out)
{
    int n = 0;
    out[n++] = (int)num2(1)(1)() + (int)num2(1)(0)() + IS(num2(1), long (*(*)(int))(void)) + IS(num2, long (*(*(*)(int))(int))(void));
    out[n++] = (*rowfn(1)(1))[0] + (*rowfn(0)(0))[0] + (int)sizeof(*rowfn(1)(0));
    out[n++] = pick3(1)(1)(1)(50) + IS(pick3(1)(1), FnFn) + IS(pick3, int (*(*(*(*)(int))(char))(int))(long));
    out[n++] = attributed(1)(0)(4) + inlined(1)(1)(4) + old_style(3, 3L)(1)(1) + variadic(1, 2.0, 3)(0)(1);
    out[n++] = (*slot(1))[1][0] + (int)sizeof(**slot(1)) + (*fslot(1))(21) + IS(fslot(1), int (**)(long)) + 100 * IS(fslot(1), int (*)(long));
    out[n++] = parens(1)(1) + parens2(0)(1);
    out[n++] = parameters(row, pick, num2, o_rows) + old_parameters(row, pick);
    return n;
}

static int locals(int* out, void* any)
{
    int n = 0;
    int (*(*block_listed(int))(int))(long); // hidden by nothing: declared at file scope below
    int (*block_plain(int))(long);
    short (*(*l)(int))[5] = row, (*(*m)(int))[5], x = 4;
    static short (*(*s)(int))[5] = row2;
    static int (*(*sa[])(int))(long) = { pick, pick };
    extern short (*(*o_ext)(int))[5];
    int (*(*a[2])(int))(long) = { pick, pick };
    typedef short (*(*LocalRow)(int))[5];
    typedef long (*(*LocalNum(int))(int))(void);
    LocalRow t = (short (*(*)(int))[5])any;
    LocalNum* u = num2;
    NumFn* v = num2;
    RowFns w = { row, row2 };
    short(*plain) = &x;
    m = row2;
    out[n++] = (*l(1))[2] + (*m(0))[3] + x + (int)sizeof(*l(1)) + IS(l, RowFn) + IS(m(0), Row);
    out[n++] = (*s(0))[2] + sa[1](1)(2) + (int)(sizeof(sa) / sizeof(sa[0])) + (*o_ext(1))[0] + a[1](0)(3) + IS(a[1](0), int (*)(long));
    out[n++] = (*t(2))[2] + (int)u(1)(1)() + (int)v(1)(0)() + (*w[1](1))[1] + *plain;
    out[n++] = block_listed(1)(0)(6) + block_plain(1)(6) + IS(block_plain(1), int (*)(long));
    for (short (*(*i)(int))[5] = row; i; i = 0)
    {
        out[n++] = (*i(2))[0];
    }
    out[n++] = (*((short (*(*[2])(int))[5]){ row, row2 })[1](0))[0] + (*((short (*(*)(int))[5])any)(1))[4];
    out[n++] = (int)sizeof(*({ short (*(*q)(int))[5] = row; q; })(0)) + IS(({ int (*(*q)(int))(long) = pick; q(1); }), int (*)(long)) +
               (int)sizeof(({ int (*(*q[])(int))(long) = { pick, pick, pick }; (char(*)[sizeof(q)])0; })[0]);
    return n;
}

int (*(*block_listed(int k))(int))(long) { return k ? pick : 0; }
int (*block_plain(int k))(long) { return k ? inc : dbl; }

// `__typeof__` of a function.
static int plus(int x) { return x + 1; }
static int (*plus_p)(int) = plus;
static __typeof__(plus)* t_ptr = plus;
static __typeof__(*plus_p)* t_deref = plus;
static __typeof__(plus)** t_ptr2 = &plus_p;
static __typeof__(int(int))* t_name = plus;
static __typeof__(int (*(int))(long))* t_name2 = pick;
static __typeof__(&plus) t_addr = plus;
static __typeof__(plus_p) t_obj = plus;
static __typeof__(plus)* t_arr[2] = { plus, plus };
extern __typeof__(plus) t_later, t_later2, *t_later_p;
static __typeof__(plus) t_static;
typedef __typeof__(plus) Plus;
static Plus* t_td = plus;
Plus t_td_fn;
extern __typeof__(t_later) t_alias __attribute__((alias("t_later")));
struct Typed
{
    __typeof__(plus)* m;
    __typeof__(*plus_p)* a[2];
};
static const struct Typed typed = { plus, { plus, plus } };

static int typed_parameter(__typeof__(plus) f, __typeof__(plus)* g) { return (*f)(1) * 100 + (*g)(2) * 10 + IS(f, int (*)(int)) + IS(g, int (*)(int)); }
static __typeof__(plus)* typed_result(void) { return plus; }

// Functions declared in a block, which the optimizing path leaves to -O0.
static int typed_block(void)
{
    __typeof__(plus) *a[2] = { plus, plus }, t_block;
    extern __typeof__(plus) t_later2;
    return (*a[1])(6) + t_block(7) + t_later2(8);
}

static int types(int* out)
{
    int n = 0;
    __typeof__(plus)* p = plus;
    __typeof__(*plus_p)*q = plus, *r = plus;
    __typeof__(*typed.m)* m = plus;
    out[n++] = (*p)(1) + p(2) + (*q)(3) + r(4) + (*m)(5) + typed_block();
    out[n++] = (*t_ptr)(1) + (*t_deref)(1) + (**t_ptr2)(1) + (*t_name)(1) + t_name2(0)(1) + t_addr(1) + t_obj(1) + (*t_arr[1])(1);
    out[n++] = t_later(1) * 100 + t_static(1) * 10 + (*t_later_p)(1) + (*t_td)(1) + t_td_fn(1) + t_alias(1) * 1000;
    out[n++] = (*typed.m)(1) + typed.a[1](3) + typed_parameter(plus, plus) + typed_result()(5) + (*typed_result())(6);
    out[n++] = IS(p, int (*)(int)) + IS(t_ptr, int (*)(int)) + IS(t_ptr2, int (**)(int)) + IS(t_name, int (*)(int)) + IS(typed.m, int (*)(int)) +
               IS(t_name2, int (*(*)(int))(long)) + IS(t_later, int (*)(int)) + IS(plus, __typeof__(plus)*) + IS(plus, __typeof__(int(int))*);
    out[n++] = IS(&plus_p, int (**)(int)) + 10 * IS(&plus_p, int (*)(int)) + 10 * IS(plus_p, int (**)(int)) + IS(&t_ptr2, int (***)(int)) +
               10 * IS(&t_ptr2, int (**)(int)) + IS(*t_ptr2, int (*)(int)) + 10 * IS(p, int (**)(int));
    out[n++] = (int)sizeof(__typeof__(plus)) + (int)_Alignof(__typeof__(plus)) + (int)sizeof(Plus) + (int)sizeof(int(int)) + (int)sizeof(__typeof__(plus)*);
    out[n++] = (int)sizeof(({ extern __typeof__(plus) t_later; t_later(1); })) + ({ __typeof__(plus)* z = plus; (*z)(8); });
    return n;
}

static int t_static(int x) { return x + 2; }
int t_block(int x) { return x + 3; }
int t_later(int x) { return x + 4; }
int t_later2(int x) { return x + 5; }
int t_td_fn(int x) { return x + 6; }
__typeof__(plus)* t_later_p = t_later;

int fd_results(int* out)
{
    int n = objects(out);
    n += functions(out + n);
    n += locals(out + n, (void*)row);
    n += types(out + n);
    return n;
}
