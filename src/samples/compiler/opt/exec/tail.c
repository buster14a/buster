// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Self recursion (#6538). wf_gates also counts the calls in these functions.
#include <limits.h>
#include <setjmp.h>
#include <stdio.h>

long count(long n, long sum)
{
    return n == 0 ? sum : count(n - 1, sum + n);
}

long total(long n)
{
    return n == 0 ? 0 : n + total(n - 1);
}

long fib(long n)
{
    return n < 2 ? n : fib(n - 1) + fib(n - 2);
}

// The two back edges exchange different pairs. Neither assignment may see the other's new value.
long turn(long n, long a, long b, long c)
{
    return n == 0 ? 100 * a + 10 * b + c : n & 1 ? turn(n - 1, b, a, c) : turn(n - 1, a, c, b);
}

// Stack arguments, a mutable local and a return written as an if.
long stack(long n, long a, long b, long c, long d, long e, long x, long y)
{
    if (!n) return a + b + c + d + e + 10 * x + y;
    long step = 1;
    if (n > 1 && (n & 1)) step = 2;
    return stack(n - step, a, b, c, d, e, y, x);
}

void fill(int n, int *out)
{
    if (n)
    {
        *out += n;
        fill(n - 1, out);
    }
}

// INT_MAX + (1 + -1) is defined even though adding from the left overflows.
int cancel(int n)
{
    if (n == 0) return -1;
    if (n == 1) return cancel(n - 1) + 1;
    return INT_MAX + cancel(n - 1);
}

unsigned product(unsigned n)
{
    return n == 0 ? 3u : product(n - 1) * n;
}

unsigned bits(unsigned n)
{
    return n == 0 ? 63u : (n | 60u) & bits(n - 1);
}

long both(long n)
{
    if (n <= 0) return 7;
    if (n & 1) return both(n - 1);
    return n + both(n - 1);
}

// Each table entry and the default must still reach its own argument and accumulator updates.
unsigned route(unsigned n, unsigned x)
{
    if (!n) return x;
    switch (n & 7u)
    {
        case 0: return route(n - 1, x + 3);
        case 1: return x + route(n - 1, x ^ n);
        case 2: return route(n - 1, x * 5);
        case 3: return n + route(n - 1, x + 7);
        case 4: return route(n - 1, x >> 1);
        case 5: return route(n - 1, x - n);
        default: return route(n - 1, x + n) + 1;
    }
}

// No parameters and no accumulator, so the loop header has no phis.
static volatile int remaining = 1000000;
int drain(void)
{
    if (!remaining) return 17;
    remaining -= 1;
    return drain();
}

// These must keep calls. The preceding invocation's local, parameter or dynamic object is still live.
int local(int n, int *p)
{
    int x = n + 4;
    return n ? local(n - 1, &x) : *p;
}

int parameter(int n, int *p)
{
    return n ? parameter(n - 1, &n) : *p;
}

int dynamic(int n, int *p)
{
    int *a = __builtin_alloca((n + 1) * sizeof(int));
    *a = n;
    return n ? dynamic(n - 1, a) : *p;
}

int vla(int n, int *p)
{
    int a[n + 1];
    a[n] = n;
    return n ? vla(n - 1, &a[n]) : *p;
}

int aligned(int n, int *p)
{
    _Alignas(64) int a[2];
    a[0] = n;
    return n ? aligned(n - 1, a) : *p;
}

static jmp_buf env;
int twice(int n)
{
    if (setjmp(env)) return -1;
    return n ? twice(n - 1) : 1;
}

__attribute__((weak)) int replaceable(int n)
{
    return n ? replaceable(n - 1) : 1;
}

int variadic(int n, ...)
{
    return n ? variadic(n - 1, n) : 1;
}

int mixed(int n)
{
    if (!n) return 1;
    if (n & 1) return n + mixed(n - 1);
    return n * mixed(n - 1);
}

int duplicate(int n)
{
    if (!n) return 1;
    int x = duplicate(n - 1);
    return x + x;
}

static volatile int visits;
int after(int n)
{
    if (!n) return 2;
    int x = after(n - 1);
    visits += n;
    return x + n;
}

double rounded(int n)
{
    return n ? 0.1 + rounded(n - 1) : 1.0;
}

__attribute__((noinline)) int even(int n);
__attribute__((noinline)) int odd(int n) { return n ? even(n - 1) : 0; }
__attribute__((noinline)) int even(int n) { return n ? odd(n - 1) : 1; }

int main(void)
{
    int x = 0;
    fill(1000, &x);
    printf("%ld %ld %ld %ld %ld %d\n", count(40000000, 0), total(40000000), fib(20),
           turn(1000001, 1, 2, 3), stack(100001, 1, 2, 3, 4, 5, 6, 7), x);
    printf("%d %u %u %ld\n", cancel(2), product(13), bits(5), both(1000000));
    int drained = drain();
    printf("%u %d %d\n", route(1000000u, 42u), drained, remaining);
    printf("%d %d %d %d %d %d\n", local(3, &x), parameter(3, &x), dynamic(3, &x), vla(3, &x), aligned(3, &x), twice(2));
    int value = after(8);
    printf("%d %d %d %d %d %d %.17g %d\n", replaceable(3), variadic(3), mixed(6), duplicate(5), value, visits, rounded(13), even(12));
    return 0;
}
