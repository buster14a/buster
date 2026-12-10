// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Beside the refusals of #4719 and #4720 under tests/tape/invalid-units/: the values of assignments, of prefix ++ and
// --, of statement expressions and of va_arg read as values and through as pointers, live logical operands, a
// record's cast to its own type, and noreturn function pointers made from noreturn functions or made plain pointers.
struct S
{
    int a;
    int arr[2];
};
typedef void (*NR)(void) __attribute__((noreturn));
typedef void (*FP)(void);
static void __attribute__((noreturn)) stop(void)
{
    for (;;)
    {
    }
}
static long sum(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    long total = __builtin_va_arg(ap, int);
    *__builtin_va_arg(ap, int*) += n;
    total += __builtin_va_arg(ap, int);
    __builtin_va_end(ap);
    return total;
}
long run(long x)
{
    int a = 0;
    int b = 0;
    int c = (int)x;
    int k[2] = { 0, 0 };
    int* p = 0;
    a = b = c;
    long r = a + b;
    if ((a = c + 1))
    {
        r += (a = c) + 1;
    }
    r += ++a + 1;
    r += --b * 2;
    *(p = k) = 3;
    (p = k)[1] = 4;
    r += *&*(p = k + 1);
    r += ({ a; }) + *({ p; });
    r += ({ struct S s = { 1, { 2, 3 } }; s; }).arr[1];
    struct S t = { 5, { 6, 7 } };
    r += ((struct S)t).a;
    r += (1 || x) + (0 && x) + (x || 0) + (x && 1);
    r += sum(2, 10, &k[0], 20) + k[0];
    NR n = stop;
    FP f = n;
    r += (n != 0) + (f == (FP)n);
    return r;
}
