// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU __auto_type (#5576): each object takes its initializer's type after lvalue, array and function conversions,
// at file scope, in blocks, in for-init clauses and in the temporaries of a type-generic statement-expression macro.
// Block-local arrays (sized, unsized with braces or a string, two-dimensional) in a statement expression's last
// expression decay as outside one; values are read through static arrays, so every pointer stays valid.
// The values suite compares the sizes and values printed by auto_type_main.c with clang's.
struct AtPair
{
    int a;
    double b;
};

static int at_add1(int x)
{
    return x + 1;
}

#define AT_MAX(a, b) ({ __auto_type at_a_ = (a); __auto_type at_b_ = (b); at_a_ > at_b_ ? at_a_ : at_b_; })

__auto_type at_g_double = 2.25;
__auto_type at_g_long = 5L << 33;
static __auto_type at_g_short = (short)7;
const __auto_type at_g_const = 9u;

int at_sizes(long* out)
{
    int arr[5] = { 1, 2, 3, 4, 5 };
    const char* s = "hello";
    const int ci = 3;
    unsigned char uc = 200;
    float f = 1.5f;
    long double ld = 1.25L;
    __int128 big = 1;
    struct AtPair pair = { 1, 2.0 };
    __auto_type d = 3.5;
    __auto_type l = 1L << 40;
    __auto_type p = s;
    __auto_type pa = arr;
    __auto_type pf = at_add1;
    __auto_type nc = ci;
    __auto_type u2 = uc;
    __auto_type up = uc + 1;
    __auto_type f2 = f;
    __auto_type ld2 = ld;
    __auto_type big2 = big;
    __auto_type str = "abcdef";
    __auto_type pair2 = pair;
    __auto_type lit = (struct AtPair){ 7, 8.5 };
    __auto_type b = (_Bool)5;
    __auto_type ch = 'x';
    __auto_type ull = 42ULL;
    __auto_type m = AT_MAX(1L, 2);
    __auto_type se = ({ short t = 4; t; });
    int n = 0;
    out[n++] = (long)sizeof(d);
    out[n++] = (long)sizeof(l);
    out[n++] = (long)sizeof(p);
    out[n++] = (long)sizeof(pa);
    out[n++] = (long)sizeof(pf);
    out[n++] = (long)sizeof(nc);
    out[n++] = (long)sizeof(u2);
    out[n++] = (long)sizeof(up);
    out[n++] = (long)sizeof(f2);
    out[n++] = (long)sizeof(ld2);
    out[n++] = (long)sizeof(big2);
    out[n++] = (long)sizeof(str);
    out[n++] = (long)sizeof(pair2);
    out[n++] = (long)sizeof(lit);
    out[n++] = (long)sizeof(b);
    out[n++] = (long)sizeof(ch);
    out[n++] = (long)sizeof(ull);
    out[n++] = (long)sizeof(m);
    out[n++] = (long)sizeof(se);
    out[n++] = (long)sizeof(at_g_double);
    out[n++] = (long)sizeof(at_g_long);
    out[n++] = (long)sizeof(at_g_short);
    out[n++] = (long)sizeof(at_g_const);
    out[n++] = _Generic(nc, int: 1, default: 0);
    out[n++] = _Generic(u2, unsigned char: 1, default: 0);
    out[n++] = _Generic(up, int: 1, default: 0);
    out[n++] = _Generic(p, const char*: 1, default: 0);
    out[n++] = _Generic(pa, int*: 1, default: 0);
    out[n++] = _Generic(pf, int (*)(int): 1, default: 0);
    out[n++] = _Generic(str, char*: 1, default: 0);
    out[n++] = _Generic(ull, unsigned long long: 1, default: 0);
    out[n++] = _Generic(m, long: 1, default: 0);
    out[n++] = _Generic(se, short: 1, default: 0);
    return n;
}

int at_arrays(long* out)
{
    __auto_type a1 = ({ int arr[3] = { 4, 5, 6 }; arr; });
    __auto_type a2 = ({ static int arr[] = { 7, 8, 9, 10 }; arr; });
    __auto_type a3 = ({ static const char text[] = "wxyz"; text; });
    __auto_type a4 = ({ static short grid[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } }; grid; });
    __auto_type a5 = ({ static long row[5] = { 11, 12, 13, 14, 15 }; &row; });
    __auto_type a6 = ({ double arr[4] = { 0.5, 1.5, 2.5, 3.5 }; arr[2]; });
    __auto_type a7 = ({ static struct AtPair pairs[2] = { { 1, 1.0 }, { 2, 2.0 } }; pairs; });
    __auto_type a8 = ({ unsigned char bytes[6] = { 1, 2, 3, 4, 5, 6 }; int sum = 0; for (int i = 0; i < 6; i++) sum += bytes[i]; bytes[sum % 6] + sum; });
    int n = 0;
    out[n++] = (long)sizeof(a1);
    out[n++] = _Generic(a1, int*: 1, default: 0);
    out[n++] = _Generic(a2, int*: 1, default: 0);
    out[n++] = _Generic(a3, const char*: 1, default: 0);
    out[n++] = _Generic(a4, short (*)[3]: 1, default: 0);
    out[n++] = _Generic(a5, long (*)[5]: 1, default: 0);
    out[n++] = (long)sizeof(*a5);
    out[n++] = _Generic(a6, double: 1, default: 0);
    out[n++] = _Generic(a7, struct AtPair*: 1, default: 0);
    out[n++] = _Generic(a8, int: 1, default: 0);
    out[n++] = a2[3];
    out[n++] = a3[2];
    out[n++] = a4[1][2];
    out[n++] = (*a5)[4];
    out[n++] = (long)(a6 * 10);
    out[n++] = a7[1].a;
    out[n++] = a8;
    return n;
}

int at_values(long* longs, double* doubles)
{
    int arr[5] = { 10, 20, 30, 40, 50 };
    const char* s = "hello";
    __auto_type d = 3.5;
    __auto_type l = 1L << 40;
    __auto_type p = s;
    __auto_type pa = arr;
    __auto_type pf = at_add1;
    __auto_type uc = (unsigned char)250;
    __auto_type big = (__int128)1 << 100;
    __auto_type lit = (struct AtPair){ 7, 8.5 };
    __auto_type m1 = AT_MAX(1.5, 2.5);
    __auto_type m2 = AT_MAX(1L << 33, 5L);
    __auto_type m3 = AT_MAX(AT_MAX(1, 2), AT_MAX(3, 0));
    __auto_type x = 1;
    __auto_type y = 2;
    const __auto_type c = 11;
    long sum = 0;
    for (__auto_type i = 0L; i < 5; i++)
    {
        sum += pa[i];
    }
    uc += 10;
    int n = 0;
    longs[n++] = l;
    longs[n++] = p[1];
    longs[n++] = pa[3];
    longs[n++] = pf(41);
    longs[n++] = uc;
    longs[n++] = (long)(big >> 100);
    longs[n++] = lit.a;
    longs[n++] = m2;
    longs[n++] = m3;
    longs[n++] = x + y;
    longs[n++] = c;
    longs[n++] = sum;
    longs[n++] = at_g_long;
    longs[n++] = at_g_short;
    longs[n++] = at_g_const;
    doubles[0] = d * 2;
    doubles[1] = lit.b;
    doubles[2] = m1;
    doubles[3] = at_g_double;
    return n;
}
