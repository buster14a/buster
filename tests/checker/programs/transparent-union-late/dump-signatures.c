// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin.
union U { struct { float x, y; } p; struct { int a, b; } q; };
struct S { int value; unsigned bits : 3; int array[3]; _Atomic long atomic; };

// Each tail has the same argument count as a generated line, but a different canonical type: a string's pointee,
// a scalar's promotion, the size_t bit width, and the qualified field address. None freezes the generated signature.
void seed(int (*f)(union U, const char*, ...), union U u)
{
    f(u, "", (const char*)"tag");
    f(u, "", "", "", "", 1L);
    f(u, "", "", "", "", 3U, 1);
    f(u, "", "", "", "", (int (*)[3])0);
    f(u, "", "", "", "", (_Atomic long*)0);
}
typedef union U T __attribute__((transparent_union));
int external_late_dump_new(union U, const char*, ...);
void external_late_dump_reset(void);
unsigned external_late_dump_result(void);
int tested(int n)
{
    union U u = { .q = { n, n + 1 } };
    const struct S s = { n, (unsigned)n & 7, { 1, 2, 3 }, n + 2 };
    external_late_dump_reset();
    __builtin_dump_struct(&s, external_late_dump_new, u);
    __builtin_dump_struct(&s, external_late_dump_new, u.p);
    external_late_dump_new(u, "%s", "tag");
    external_late_dump_new(u.p, "%s%s%s%d", "", "int", "value", n);
    return (int)(external_late_dump_result() & 0x7fffffff);
}
