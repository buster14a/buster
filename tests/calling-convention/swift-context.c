// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SWIFT __attribute__((swiftcall,noinline))
#define CONTEXT __attribute__((swift_context))
#define ASYNC_CONTEXT __attribute__((swift_async_context))
#define NOINLINE __attribute__((noinline))

#include <stdarg.h>

struct result
{
    long a[4];
};

SWIFT long swift_context_probe(long a, void *b CONTEXT, long c, long d, void *e ASYNC_CONTEXT, long f, long g, long h, long i, double j);
NOINLINE long sysv_context_probe(void *a ASYNC_CONTEXT, long x, void *b ASYNC_CONTEXT);
NOINLINE struct result sysv_context_result(long x, void *context ASYNC_CONTEXT, long y);
NOINLINE long sysv_context_variadic(void *context ASYNC_CONTEXT, ...);
#ifdef CALLER
static volatile long inputs[8] = { 23, 35, 47, 51, 59, 61, 73, 87 };
static volatile int entries = 8;
static NOINLINE long busy(void)
{
    long a = inputs[0], b = inputs[1], c = inputs[2], d = inputs[3], e = inputs[4], f = inputs[5], g = inputs[6], h = inputs[7];
    __typeof__(swift_context_probe) *volatile probe = swift_context_probe;
    long result = probe(1, &a, 2, 3, &b, 4, 5, 6, 7, 1.5);
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 13 * result;
}
static inline __attribute__((always_inline)) long inline_context_probe(long *a, long *b)
{
    return sysv_context_probe(a, 9, b);
}

// The outer additions keep integer values live while the inner call places its context.
static NOINLINE long deep(long *a, long *b)
{
    return inputs[0] + (inputs[1] + (inputs[2] + (inputs[3] + (inputs[4] + (inputs[5] + (inputs[6] +
           (inputs[0] + (inputs[1] + (inputs[2] + (inputs[3] + (inputs[4] + (inputs[5] + (inputs[6] +
           inline_context_probe(a, b))))))))))))));
}

int main(void)
{
    long a = -7, b = 11;
    if (swift_context_probe(4, &a, 3, 5, &b, 2, 1, 6, 7, 2.5) != 486 || sysv_context_probe(&a, 9, &b) != 64 ||
        busy() != 14071 || deep(&a, &b) != 762)
    {
        return 1;
    }
    int values[entries];
    values[0] = 3;
    values[1] = -9;
    long context = 26;
    struct result result = sysv_context_result(values[0], &context, values[1]);
    return sysv_context_variadic(&context, result.a[0], result.a[1], result.a[2], result.a[3], 16.0) != 185;
}
#else
SWIFT long swift_context_probe(long a, void *b CONTEXT, long c, long d, void *e ASYNC_CONTEXT, long f, long g, long h, long i, double j)
{
    return 2 * a + 3 * *(long *)b + 5 * c + 7 * d + 11 * *(long *)e + 13 * f + 17 * g + 19 * h + 23 * i + (long)(4 * j);
}
NOINLINE long sysv_context_probe(void *a ASYNC_CONTEXT, long x, void *b ASYNC_CONTEXT)
{
    return 2 * *(long *)a + 5 * x + 3 * *(long *)b;
}

NOINLINE struct result sysv_context_result(long x, void *context ASYNC_CONTEXT, long y)
{
    const long value = *(long *)context;
    return (struct result){ { x, y, value, x + value + y } };
}

NOINLINE long sysv_context_variadic(void *context ASYNC_CONTEXT, ...)
{
    va_list arguments;
    va_start(arguments, context);
    long a = va_arg(arguments, long);
    long b = va_arg(arguments, long);
    long c = va_arg(arguments, long);
    long d = va_arg(arguments, long);
    double e = va_arg(arguments, double);
    va_end(arguments);
    return *(long *)context + a + 2 * b + 3 * c + 4 * d + (long)e;
}
#endif
