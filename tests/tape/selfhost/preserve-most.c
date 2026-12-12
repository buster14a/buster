// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: functions of clang's preserve_most convention, as c_tape.c's and c_tape_front.c's are (tape_test_preserve_most
// runs each under a probe that sets every general register and reads them back; run's value is clang's). Each saves
// the registers the convention keeps past System V's callee-saved ones, rax but where it returns there, and loads
// them before each of its returns.

typedef long long Pair __attribute__((vector_size(16)));

static long preserve_state;
static unsigned char preserve_buffer[16];

static __attribute__((noinline)) long preserve_churn(long a, long b, long c, long d, long e, long f)
{
    long t = a * b + c;
    for (long i = 0; i < (d & 7); i += 1)
    {
        t = t * 31 + e - f;
    }
    preserve_state = preserve_state * 3 + t;
    return t;
}

__attribute__((preserve_most)) void preserve_void(void)
{
    preserve_churn(1, 2, 3, 4, 5, 6);
}

// A value kept across the calls (a home) and three returns.
__attribute__((preserve_most)) long preserve_long(long a, long b)
{
    const long kept = a ^ b;
    const long t = preserve_churn(a, b, a, b, a, b);
    if ((t & 3) == 1)
    {
        return kept + t;
    }
    if ((t & 3) == 2)
    {
        return kept * 5;
    }
    return kept - preserve_churn(b, a, 7, 8, 9, 10);
}

__attribute__((preserve_most)) unsigned char* preserve_pointer(unsigned char* p, unsigned n)
{
    preserve_churn(n, n, n, n, n, n);
    return p + (n & 15u);
}

__attribute__((preserve_most)) double preserve_double(double x, long n)
{
    return x * (double)preserve_churn(n, n, n, n, n, n);
}

__attribute__((preserve_most)) Pair preserve_pair(Pair x, long n)
{
    const long t = preserve_churn(n, 1, 2, 3, 4, 5);
    const Pair add = { t, -t };
    return x + add;
}

// A static one, declared before its definition with the attribute, as c_tape_front.c's is.
static __attribute__((noinline)) __attribute__((preserve_most)) long preserve_static(long a);

static __attribute__((noinline)) __attribute__((preserve_most)) long preserve_static(long a)
{
    return a + preserve_churn(a, a, a, a, a, a);
}

long run(long x)
{
    preserve_state = 0;
    preserve_void();
    long r = preserve_long(x, 3) + preserve_long(x + 1, 2) + preserve_long(x + 2, 1);
    r += (long)(preserve_pointer(preserve_buffer, 5) - preserve_buffer);
    r += (long)preserve_double(1.5, x);
    const Pair one = { 1, 2 };
    const Pair v = preserve_pair(one, x);
    return r + v[0] * 7 + v[1] * 11 + preserve_static(x) * 13 + preserve_state;
}
