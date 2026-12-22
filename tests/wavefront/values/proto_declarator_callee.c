// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The definitions of the prototype parameter declarator fixture (#5880, #5881): each parameter of a prototype has a
// full declarator (pointers to functions and arrays, arrays and functions adjusted to pointers, names in parentheses).
// proto_declarator_caller.c declares them with other spellings of the same types, most without names, and defines the
// functions they call back; the values suite links every pairing of the two files built by wavefront, clang and gcc.

struct PdPair
{
    double x;
    long n;
};

typedef int T;
typedef int PdFn(int);
typedef int PdRow[3];

int pd_fn_array(int (*t[])(int), int k) { return t[1](k) * 10 + (*t[0])(k) + (int)sizeof(t) * 1000; }

int pd_fn_array_sized(int k, int (*const t[3])(int)) { return t[1](k) * 10 + (**(t + 2))(k); }

int pd_fn_table(int (*t[][2])(int), int k) { return t[1][0](k) * 100 + (*t)[1](k) + (int)sizeof(*t) * 1000; }

int pd_pointer_to_function_pointer(int (**p)(int), int (*(*q))(int), int k) { return p[1](k) * 100 + (*q)(k); }

int pd_returns_row(int (*(*f)(int))[3], int k) { return (*f(k))[2] * 100 + f(0)[k][0]; }

int pd_returns_fn(int (*(*f)(int))(int), int (*g(int))(int), int k) { return f(k)(k) * 100 + (*g(0))(k); }

int pd_qualified(int (*volatile f)(int), int (*const volatile g)(int), int (*restrict p), int k)
{
    return f(k) * 100 + g(k) * 10 + *p;
}

int pd_fn_type(int g(int), int k) { return g(k) + (*g)(k) * 100 + (int)sizeof(g) * 10000; }

double pd_fn_type_double(double g(double), float (h)(float), double x) { return g(x) * 100 + h((float)x); }

int pd_fn_type_unnamed_list(int g(T), int h(int (T), int), int k) { return h(g, k) * 100 + g(k); }

int pd_fn_type_void(int g(void), void (h)(int*), int k) { h(&k); return g() * 100 + k; }

int pd_fn_type_variadic(int g(char*, const char*, ...), char* out, float x) { return g(out, "%g %d|", x, 7); }

int pd_fn_type_noproto(int g(), int (*h)(), int k) { return g(k, 0.5, 1) * 100 + h(k, 1.5, 2); }

int pd_parens(int (k), int *(p), int ((n)), const char* const (s)) { return k * 1000 + *p * 100 + n * 10 + (s[1] - 'a'); }

int pd_pointer_in_parens(int (*p), int k) { return k + *p + p[1] * 100; }

int pd_pointers_in_parens(int (**p), int *(*q), int k) { return **p * 100 + *q[1] * 10 + k; }

int pd_arrays_in_parens(int (a[3]), int (b)[3], int ((*c))[3], int (*(d))[3], int k)
{
    return a[k] * 1000 + b[k] * 100 + c[1][k] * 10 + (*d)[k] + (int)(sizeof(a) + sizeof(b)) * 10000;
}

int pd_arrays(const int (*p)[2][3], int *(*r)[2], int m[][3], int a[static 2], int n, int q[const n])
{
    return p[1][1][2] * 1000 + *(*r)[1] * 100 + m[1][2] * 10 + a[1] + q[n - 1] + (int)sizeof(*p) * 10000;
}

int pd_typedefs(PdFn f, PdFn (g), PdFn (*h), PdFn *t[], PdRow (a), PdRow (*b), PdRow c[2], int k)
{
    return f(k) + g(k) * 10 + (*h)(k) * 100 + t[1](k) * 1000 + a[1] + b[1][2] + c[1][0] + (int)(sizeof(a) + sizeof(*b)) * 10000;
}

// T after `*` or directly after the type is the parameter's name; `(T)` alone is a list that takes a T.
int pd_name_hides_typedef(int (*T)(int), int k) { return T(k); }

int pd_name_hides_typedef_pointer(int (*T), int k) { return *T + k; }

int pd_nested(int (*f)(int (*)(int), int (*[])(int), int [3], int), int g(int h(int), int), int (*t[])(int), int* a, int k)
{
    return f(t[1], t, a, k) * 100 + g(t[0], k);
}

int pd_attributes(int (k) __attribute__((unused)), int (*f)(int) __attribute__((unused)), int (__attribute__((unused)) n),
                  int j __attribute__((unused)))
{
    return f(n) * 10 + j;
}

double pd_narrow(signed char (c), unsigned char (*uc), short (s), _Bool (b), float (x), long double (l), long long (n))
{
    return c * 1000 + *uc * 100 + s * 10 + b + x + (double)l + (double)n;
}

double pd_struct(struct PdPair (s), struct PdPair f(struct PdPair), struct PdPair (*g)(struct PdPair), struct PdPair (*p))
{
    return f(s).x + g(s).n + s.n + p[1].x;
}

double pd_many(int (i0), float (f0), int g(int), float (f1), int (*t[])(int), float (f2), int (*row)[3], float (f3),
               int (i4), float (f4), int (*p), float (f5), int (i6), float (f6), long (i7), float (f7), signed char (c),
               float (f8), int (h)(int), double (f9), float (*ff)(float))
{
    return i0 + f0 + g(2) * 2 + f1 * 2 + t[1](4) * 3 + f2 * 3 + row[1][2] * 4 + f3 * 4 + i4 * 5 + f4 * 5 + *p * 6 +
           f5 * 6 + i6 * 7 + f6 * 7 + i7 * 8 + f7 * 8 + c * 9 + f8 * 9 + h(6) * 10 + f9 * 10 + ff(f8);
}

int (*pd_pick(int f(int), int (*t[])(int), int (second)))(int) { return second ? t[1] : f; }

static inline int pd_inline(int g(int), int (*t[])(int), int (k)) { return g(k) * 10 + t[1](k); }

static int pd_static(int (*t[])(int), int g(int), int k) { return pd_inline(g, t, k) * 100 + pd_inline(t[1], t, k); }

// Lists in a body: block-scope prototypes, members, casts and arrays of pointers to functions, all without names.
int pd_block(int (*t[])(int), int k)
{
    int pd_fn_type(int (T), int);
    int pd_pointer_in_parens(int [], int);
    struct
    {
        int (*m)(int (int), int);
        int (*n)(int ([3]), int);
    } s = { pd_fn_type, pd_pointer_in_parens };
    int (*v[2])(int (T), int (*[])(int), int) = { pd_inline, pd_inline };
    int (*w)(int (**)(int), int (int), int) = pd_static;
    int row[3] = { k, 2, 3 };
    return s.m(t[0], k) + s.n(row, k) + w(t, t[0], k) + v[1](t[1], t, k) * 10 + pd_fn_type(t[1], k) +
           ((int (*)(int (*)(int (int), int), int (int)))(void*)pd_attributes == 0);
}
