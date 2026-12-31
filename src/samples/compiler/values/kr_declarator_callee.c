// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The definitions of the old-style parameter declarator fixture (#5859): each parameter declared after an identifier
// list has a full declarator (pointers to functions and arrays, arrays and functions adjusted to pointers, lists of
// declarators, an order other than the identifier list's), and char, short and float parameters arrive promoted.
// kr_declarator_caller.c calls them without a prototype and defines the functions they call back; the values suite links
// every pairing of the two files built by wavefront, clang and gcc.

struct KrPair
{
    double x;
    long n;
};

typedef int KrFn(int);
typedef int KrRow[3];

float krd_half(float x);

int krd_fn(fp, k) int (*fp)(int); int k; { return (*fp)(k) * 100 + fp(k + 1); }

int krd_fn_noproto(fp, k, x, c)
int (*fp)();
int k;
float x;
signed char c;
{
    return fp(k, x, c) + (*fp)(k, x, c);
}

int krd_fn_variadic(fp, out, k, x)
int (*fp)(char*, const char*, ...);
char* out;
int k;
float x;
{
    return (*fp)(out, "%d %g %s|", k, x, "first") + fp(out, "%s %d|", "second", k + 1);
}

int krd_row(p) int (*p)[3]; { return (*p)[2] * 1000 + p[1][0] * 10 + (int)sizeof(*p); }

int krd_plane(p, i) int (*p)[2][3]; int i; { return p[i][1][2] * 1000 + (int)sizeof(*p) + (int)sizeof(**p); }

int krd_fn_array(t, n)
int (*t[3])(int);
int n;
{
    return t[0](n) + (*t[1])(n) * 10 + (*(t + 2))(n) * 100 + (int)sizeof(t) * 10000;
}

int krd_fn_array_unsized(n, t)
int (*t[])(int), n;
{
    int sum = 0;
    while (*t)
    {
        sum = sum * 10 + (*t++)(n);
    }
    return sum;
}

int krd_fn_type(f, n) int f(int), n; { return f(n) + (*f)(n) * 100 + (int)sizeof(f) * 10000; }

int krd_typedefs(f, row, rows, n)
KrRow row, *rows;
KrFn f, *n;
{
    return f(row[1]) + n(rows[1][2]) * 100 + (int)sizeof(row) * 10000 + (int)sizeof(*rows) * 100000;
}

int krd_arrays(a, m, n, q)
register int a[static 2], m[][3];
int n, q[n];
{
    return a[1] + m[1][2] * 10 + q[n - 1] * 100 + (int)sizeof(a) * 1000;
}

int krd_list(f, k, p) int (*f)(int), k, *p; { return f(k) * 10 + *p; }

int krd_order(a, b, c, d)
double d;
int (*c)(int), *b;
char a;
{
    return c(a) * 1000 + *b * 10 + (int)(d * 2);
}

int krd_parens(k, p, s) int (k), *(p); const char* const (s); { return k * 100 + *p * 10 + s[1]; }

int (*krd_pick(f, g, second))(int) int (*f)(int), (*g)(int), second; { return second ? g : f; }

int krd_nested(f, h, k) int (*(*f)(int))(int), (*(*h)(int))[3], k; { return f(k)(k) * 100 + (*h(k))[2]; }

int krd_pointer_to_pointer(f, r, k) int (**f)(int); int *(*r)[2]; int k; { return (*f)(k) * 100 + (**f)(k) * 10 + *(*r)[k]; }

float krd_narrow(c, uc, s, us, f, g)
char c;
unsigned char uc;
short s;
unsigned short us;
float f, (*g)(float);
{
    return c * 1000 + uc * 100 + s * 10 + us + f + g(f);
}

double krd_many(i0, f0, i1, f1, i2, f2, i3, f3, i4, f4, i5, f5, i6, f6, i7, f7, fp, f8, row, f9, c, ff)
int i0, i1, i2, i3, i4, i5, i6;
long i7;
float f0, f1, f2, f3, f4, f5, f6, f7, f8;
double f9;
signed char c;
int (*fp)(int), (*row)[3];
float (*ff)(float);
{
    return i0 + i1 * 2 + i2 * 3 + i3 * 4 + i4 * 5 + i5 * 6 + i6 * 7 + i7 * 8 + f0 + f1 * 2 + f2 * 3 + f3 * 4 + f4 * 5 +
           f5 * 6 + f6 * 7 + f7 * 8 + f8 * 9 + f9 * 10 + c + fp(i6) + row[1][2] + ff(f8);
}

double krd_pair(s, f) struct KrPair s, (*f)(struct KrPair); { return f(s).x + f(s).n + s.n; }

// The caller is in this unit too: the definition gives no prototype, so the float and char arguments are promoted.
double krd_local(row, fp)
int (*row)[3], (*fp)(int);
{
    float x = 1.25f;
    char c = 3;
    return krd_many(1, x, 2, x, 3, x, 4, x, 5, x, 6, x, c, x, 8L, x, fp, x, row, 2.5, c, krd_half) +
           krd_fn(fp, c) + krd_row(row);
}

int (*krd_select_row(a, index))[3]
int (*a)[3];
char index;
{
    return a + index;
}

int (*(*krd_select_fn(pick, enabled))(int))(int)
int (*(*pick)(int))(int);
char enabled;
{
    return enabled ? pick : 0;
}

int (*(*krd_nested_rows(a))[3])[4]
int a;
{
    return 0;
}
