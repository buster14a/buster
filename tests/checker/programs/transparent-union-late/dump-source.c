// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin.
union U { struct { float x, y; } p; struct { int a, b; } q; };
union __attribute__((aligned(32))) A { struct { float x, y; } p; struct { int a, b; } q; };
struct S { int value; unsigned bits : 3; int array[3]; _Atomic long atomic; };

// Indirect calls arrange only these actual tails, without an eager function address adding another signature.
void seed(int (*f)(union U, const char*, ...), union U u)
{
    f(u, "");
    f(u, "", "tag");
    f(u, "", "", "", "", 1);
    f(u, "", "", "", "", 3UL, 1);
    f(u, "", "", "", "", (const int (*)[3])0);
    f(u, "", "", "", "", (const _Atomic long*)0);
}
void seed_own(int (*f)(union A, const char*, ...), union A a)
{
    f(a, "");
    f(a, "", "tag");
    f(a, "", "", "", "", 1);
    f(a, "", "", "", "", 3UL, 1);
    f(a, "", "", "", "", (const int (*)[3])0);
    f(a, "", "", "", "", (const _Atomic long*)0);
}
void seed_tail(int (*f)(union U, ...), union U u)
{
    f(u, 1, (const int*)0, "");
    f(u, 1, (const int*)0, "", "tag");
    f(u, 1, (const int*)0, "", "", "", "", 1);
}
typedef union U T __attribute__((transparent_union));
typedef union A AT __attribute__((transparent_union));
int external_late_dump_plain(union U, const char*, ...);
int external_late_dump_own(union A, const char*, ...);
int external_late_dump_tail(union U, ...);
void external_late_dump_reset(void);
unsigned external_late_dump_result(void);
int tested(int n)
{
    union U u = { .q = { n, n + 1 } };
    union A a = { .q = { n + 2, n + 3 } };
    const struct S s = { n, (unsigned)n & 7, { 1, 2, 3 }, n + 4 };
    struct R { int value; } r = { n };
    const int values[2] = { n + 5, n + 6 };
    external_late_dump_reset();
    __builtin_dump_struct(&s, external_late_dump_plain, u);
    __builtin_dump_struct(&s, external_late_dump_plain, u.p);
    __builtin_dump_struct(&s, external_late_dump_own, a);
    __builtin_dump_struct(&s, external_late_dump_own, a.p);
    __builtin_dump_struct(&r, external_late_dump_tail, u, s.bits, values);
    __builtin_dump_struct(&r, external_late_dump_tail, u.p, s.bits, values);
    return (int)(external_late_dump_result() & 0x7fffffff);
}
