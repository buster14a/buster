// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin.
union U { struct { float x, y; } p; struct { int a, b; } q; };
union __attribute__((aligned(32))) A { struct { float x, y; } p; struct { int a, b; } q; };
struct S { int value; };
int external_late_dump_plain(union U, const char*, ...);
int external_late_dump_own(union A, const char*, ...);
void external_late_dump_reset(void);
unsigned external_late_dump_result(void);
void seed(union U u, union A a)
{
    struct S s = { u.q.a + a.q.b };
    __builtin_dump_struct(&s, external_late_dump_plain, u);
    __builtin_dump_struct(&s, external_late_dump_own, a);
}
typedef union U T __attribute__((transparent_union));
typedef union A AT __attribute__((transparent_union));
int tested(int n)
{
    union U u = { .q = { n, n + 1 } };
    union A a = { .q = { n + 2, n + 3 } };
    struct S s = { n + 4 };
    external_late_dump_reset();
    seed(u, a);
    external_late_dump_plain(u.p, "%s", "tag");
    external_late_dump_plain(u, "%s%s%s%d", "", "int", "value", n);
    external_late_dump_own(a.p, "%s", "tag");
    external_late_dump_own(a, "%s%s%s%d", "", "int", "value", n);
    __builtin_dump_struct(&s, external_late_dump_plain, u.p);
    __builtin_dump_struct(&s, external_late_dump_own, a.p);
    return (int)(external_late_dump_result() & 0x7fffffff);
}
