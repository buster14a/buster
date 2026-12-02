// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int printf(const char *, ...);
int custom(const char *, ...) __attribute__((format(printf, 1, 2)));

#define FORMAT_BOUND printf("%d", 1.5)

int in_bounds(int n)
{
    int a[FORMAT_BOUND + n];
    typedef int A[printf("%d", 1.5) + n];
    A b;
    int (*p)[custom("%d", 1.5) + n] = 0;
    (void)sizeof(int[printf("%d", 1.5) + n]);
    (void)sizeof(int (*)[printf("%d", 1.5) + n]);
    (void)_Alignof(int[custom("%d", 1.5) + n]);
    typeof(int[printf("%d", 1.5) + n]) c;
    (void)sizeof(int (*)[({ printf("%d", 1.5); n; })]);
    return sizeof(a) + sizeof(b) + sizeof(*p) + sizeof(c);
}

int parameter_bound(int n, int a[printf("%d", 1.5) + n]);

#ifndef QUIET
int other_contexts(int n, int *p)
{
    int vla[n];
    (void)sizeof(printf("%d", 1.5));
    (void)sizeof(int (*)[sizeof(printf("%d", 1.5)) + n]);
    return sizeof(vla) + p[printf("%d", 1.5)] + printf("%d", 1.5);
}
#endif

#ifdef BOUND_POLICIES
int matches(const char *) __attribute__((format_matches(printf, 1, "%d")));
int custom_va(const char *, __builtin_va_list) __attribute__((format(printf, 1, 0)));

void bound_policies(int n, __builtin_va_list ap)
{
    (void)sizeof(int[printf("%d") + n]);
    (void)sizeof(int[printf(("%d"), (1.5)) + n]);
    (void)sizeof(int[custom((const char *)0) + n]);
    (void)sizeof(int[custom_va("%d", ap) + n]);
    (void)sizeof(int[matches("%d") + n]);
}
#endif

#ifdef REJECTED
int rejected(int n)
{
    return sizeof(({ int a[printf("%d", 1.5) + n]; (void)a; missing; 1; }));
}

int independent(void) { return not_declared; }
#endif
