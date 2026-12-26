// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Attributes in front of a declaration in a body are among its specifiers, and count for each of its declarators (#6423). buster-wf-cc once read them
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
