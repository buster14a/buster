// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SWIFT_ASYNC __attribute__((swiftasynccall, noinline))
#define CONTEXT __attribute__((swift_async_context))

SWIFT_ASYNC long zero(void);
SWIFT_ASYNC long seven(long a, long b, long c, long d, long e, long f, long g);
SWIFT_ASYNC long eight(long a, long b, long c, long d, long e, long f, long g, long h);
SWIFT_ASYNC double mix(void *context CONTEXT, double a, double b, double c, double d, double e, double f, double g, double h, double i);

#ifdef CALLER
static volatile int entries = 8;
static volatile long inputs[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };

static __attribute__((noinline)) long busy(void)
{
    long a = inputs[0], b = inputs[1], c = inputs[2], d = inputs[3], e = inputs[4], f = inputs[5], g = inputs[6], h = inputs[7];
    __typeof__(eight) *volatile probe = eight;
    long result = zero() + seven(a, b, c, d, e, f, g) + probe(a, b, c, d, e, f, g, h);
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + result;
}

int main(void)
{
    int values[entries];
    values[0] = 17;
    long context = values[0];
    return busy() != 1015 || mix(&context, 1, 2, 3, 4, 5, 6, 7, 8, 9) != 62;
}
#else
SWIFT_ASYNC long zero(void)
{
    // Both registers are volatile across this convention, even where it has no context parameter.
    __asm__ volatile("xorl %%r13d, %%r13d\n\txorl %%r14d, %%r14d" ::: "r13", "r14");
    return 53;
}

SWIFT_ASYNC long seven(long a, long b, long c, long d, long e, long f, long g)
{
    return 2 * a + 3 * b + 5 * c + 7 * d + 11 * e + 13 * f + 17 * g;
}

SWIFT_ASYNC long eight(long a, long b, long c, long d, long e, long f, long g, long h)
{
    return 2 * a + 3 * b + 5 * c + 7 * d + 11 * e + 13 * f + 17 * g + 19 * h;
}

SWIFT_ASYNC double mix(void *context CONTEXT, double a, double b, double c, double d, double e, double f, double g, double h, double i)
{
    return *(long *)context + a + b + c + d + e + f + g + h + i;
}
#endif
