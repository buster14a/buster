// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: local arrays and compound literals without a size whose initializers have array designators with literal
// or enumerator indexes (interpreter_native_test.c's `arguments[] = { [6] = ..., [7] = ..., [8] = ... }` and
// ir_reduce's `executions[] = { [INTERPRETER_OK] = ... }` in main_unit_backend.c): the size is the highest index reached. run's value is clang -O0's.

typedef struct { unsigned long low, high; } V;
enum Status { OK, INVALID = 4, TRAPPED };

static long sum(const V* v, int n)
{
    long h = 0;
    for (int i = 0; i < n; i += 1)
    {
        h = h * 31 + (long)v[i].low * 7 + (long)v[i].high;
    }
    return h;
}

long run(long x)
{
    const char* fields[3] = { "a", "bb", "ccc" };
    const V arguments[] = { [6] = { .low = (unsigned long)(fields[0][0] + x) }, [7] = { .low = (unsigned long)x * 3 }, [8] = { .low = 5, .high = (unsigned long)x } };
    int b[] = { 1, 2, [5] = 3, 4, [8] = 9 };
    long c[] = { [3] = x, [1] = x + 1 };
    char s[] = { [2] = 'q', 'r' };
    unsigned short h[] = { [0x10] = 7, [010] = 3 };
    const long* p = (const long[]){ [3] = 4, [1] = 2 };
    const short e[] = { [INVALID] = 9, [OK] = 2, [TRAPPED] = (short)x };
    long r = sum(arguments, (int)(sizeof arguments / sizeof arguments[0])) * 1000003 + (long)sizeof b * 101 + b[1] + b[6] * 13 + b[8] * 17;
    r = r * 31 + (long)sizeof c * 7 + c[3] + c[1] * 5 + (long)sizeof s + s[3] + (long)sizeof h * 3 + h[16] + h[8] * 11;
    r = r * 31 + (long)sizeof e + e[INVALID] * 3 + e[TRAPPED] * 5;
    return r * 31 + p[x > 0 ? 1 : 3] + (long)sizeof((int[]){ [5] = 1 });
}
