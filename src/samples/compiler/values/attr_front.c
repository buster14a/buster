// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Attributes in front of a declaration in a body are among its specifiers, and count for each of its declarators (#6423). buster-cc once read them
// as a statement of their own, and so lost all but `cleanup`: a buffer for vector instructions wasn't aligned. An attribute in front of a statement, or
// behind a label, still belongs to that.
#define AF_REST(pointer, align) ((int)((unsigned long)(pointer) & ((align) - 1)))

typedef unsigned long AfWord;
struct AfPair
{
    int a;
    char b;
};
int af_cleaned;

static void af_clean(int* p)
{
    af_cleaned = af_cleaned * 10 + *p;
}

int af_buffer(void)
{
    char x = 1;
    __attribute__((aligned(64))) char b[4] = { 1, 2 };
    char* volatile p = b;
    char* volatile q = &x;
    return AF_REST(p, 64) * 100 + b[1] + *q;
}

int af_two(void)
{
    __attribute__((aligned(32))) int a = 1, b = 2;
    int* volatile p = &a;
    int* volatile q = &b;
    return (AF_REST(p, 32) + AF_REST(q, 32)) * 100 + a + b;
}

// Behind a name it is that declarator's alone: neither the ones before it nor those behind it have it.
int af_each(void)
{
    int a __attribute__((aligned(32))) = 1, b = 2;
    char c = 3, d __attribute__((aligned(64))) = 4, e = 5;
    __attribute__((aligned(16))) char f = 6, g __attribute__((aligned(128))) = 7, h = 8;
    int *i __attribute__((aligned(16))) = &a, j = 9, k[2] __attribute__((aligned(32))) = { 10, 11 }, *l = &b;
    int* volatile places[] = { &a, k };
    char* volatile bytes[] = { &d, &f, &g, &h };
    int** volatile pointer = &i;
    const int rest = AF_REST(places[0], 32) + AF_REST(places[1], 32) + AF_REST(bytes[0], 64) + AF_REST(bytes[1], 16) + AF_REST(bytes[2], 128) +
                     AF_REST(bytes[3], 16) + AF_REST(pointer, 16);
    const int own = _Alignof(a) + _Alignof(d) + _Alignof(f) + _Alignof(g) + _Alignof(h) + _Alignof(i) + _Alignof(k);
    const int natural = _Alignof(b) + _Alignof(c) + _Alignof(e) + _Alignof(j) + _Alignof(l);
    return rest * 1000000 + own * 1000 + natural * 10 + *i + *l + c + d + e + f + g + h + j + k[1];
}

int af_lists(void)
{
    __attribute__((unused)) __attribute__((aligned(128), unused)) struct AfPair s = { 3, 4 };
    struct AfPair* volatile p = &s;
    return AF_REST(p, 128) * 100 + p->a + p->b;
}

int af_static(void)
{
    __attribute__((aligned(64))) static char s[3] = { 5, 6, 7 };
    char* volatile p = s;
    return AF_REST(p, 64) * 100 + p[2];
}

int af_named_type(void)
{
    __attribute__((aligned(64))) AfWord w = 9;
    AfWord* volatile p = &w;
    return AF_REST(p, 64) * 100 + (int)*p;
}

int af_of_type(void)
{
    __attribute__((aligned(64))) __typeof__(char[3]) t = { 1, 2, 3 };
    char* volatile p = t;
    return AF_REST(p, 64) * 100 + t[2];
}

int af_case(int n)
{
    int result = 0;
    switch (n)
    {
        case 1:;
            __attribute__((aligned(32))) char c[2] = { 8, 9 };
            char* volatile p = c;
            result = AF_REST(p, 32) * 100 + p[1];
    }
    return result;
}

int af_const(int n)
{
    if (n)
    {
        __attribute__((aligned(32))) const char c[2] = { 8, 9 };
        const char* volatile p = c;
        return AF_REST(p, 32) * 100 + p[1];
    }
    return 1;
}

int af_typedef(void)
{
    __attribute__((aligned(32))) typedef int Big;
    Big b = 3;
    Big* volatile p = &b;
    return AF_REST(p, 32) * 100 + *p + (int)_Alignof(Big);
}

int af_cleanup(void)
{
    af_cleaned = 0;
    {
        __attribute__((cleanup(af_clean))) int c = 5;
        __attribute__((unused)) __attribute__((cleanup(af_clean))) int d = 6, e = 7;
        c += d - e;
    }
    return af_cleaned;
}

int af_statements(int n)
{
    __attribute__((unused)) register int a = n;
    __attribute__((__unused__)) enum
    {
        AF_FIVE = 5
    } e = AF_FIVE;
again:
    __attribute__((unused));
    a += 1;
    if (a < 5)
    {
        goto again;
    }
    switch (n)
    {
        case 0:
            a += 1;
            __attribute__((fallthrough));
        case 1:
            a += 2;
            break;
        default:
            a = 9;
    }
    return a * 10 + (int)e;
}

int af_functions(void)
{
    __attribute__((noinline)) int af_case(int);
    __attribute__((const)) extern int af_const(int), af_static(void);
    return af_case(1) + af_const(0) + af_static();
}
