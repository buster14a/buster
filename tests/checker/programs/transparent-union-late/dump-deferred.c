// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin.
union U { struct { float x, y; } p; struct { int a, b; } q; };
union __attribute__((aligned(32))) A { struct { float x, y; } p; struct { int a, b; } q; };
int external_late_dump_new(union U, const char*, ...);
int external_late_dump_new_own(union A, const char*, ...);
void external_late_dump_reset(void);
unsigned external_late_dump_result(void);
static void deferred(union U u, union A a)
{
    struct S { int value; } s = { u.q.a + a.q.b };
    __builtin_dump_struct(&s, external_late_dump_new, u);
    __builtin_dump_struct(&s, external_late_dump_new_own, a);
}
void never(union U u)
{
    struct E {} e;
    if (0) __builtin_dump_struct(&e, external_late_dump_new, u);
}
typedef union U T __attribute__((transparent_union));
typedef union A AT __attribute__((transparent_union));
int tested(int n)
{
    union U u = { .q = { n, n + 1 } };
    union A a = { .q = { n + 2, n + 3 } };
    external_late_dump_reset();
    deferred(u, a);
    return (int)(external_late_dump_result() & 0x7fffffff);
}
