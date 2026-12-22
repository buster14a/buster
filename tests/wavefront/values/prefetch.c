// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __builtin_prefetch evaluates its arguments for side effects (#5592): every argument expression is lowered in order,
// even though the prefetch hint itself emits no observable value. The harness prints the side effects so the values suite can
// compare them with clang's.
int pf_preinc(int q)
{
    __builtin_prefetch((const void*)(long)(++q));
    return q;
}

int pf_assign_index(int j)
{
    int a[4] = { 10, 11, 12, 13 };
    __builtin_prefetch(&a[j = 2]);
    return j * 100 + a[j];
}

int pf_comma(int q, int* out)
{
    __builtin_prefetch((*out = ++q, out));
    return q * 100 + *out;
}

int pf_expr_stmt(int q)
{
    int r = (__builtin_prefetch((const void*)(long)(++q)), q);
    return r;
}

int pf_ptr_next(int* p)
{
    __builtin_prefetch(++p, 1, 3);
    return p[0];
}

int pf_plain(int q)
{
    __builtin_prefetch(&q, 0, 3);
    return q;
}

int pf_loop(int* a, int n)
{
    int sum = 0;
    for (int i = 0; i < n; ++i)
    {
        __builtin_prefetch(&a[i], 0, 3);
        sum += a[i];
    }
    return sum;
}
