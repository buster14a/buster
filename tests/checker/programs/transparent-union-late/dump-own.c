// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin.
typedef union __attribute__((transparent_union, aligned(32)))
{
    struct { float x, y; } p;
    struct { int a, b; } q;
} U;
typedef union __attribute__((transparent_union, aligned(32))) { int value; unsigned bits; } I;
int external_late_dump_many(U, U, U, U, U, U, U, U, U, const char*, ...);
int external_late_dump_scalar(I, I, I, I, I, I, I, const char*, ...);
void external_late_dump_reset(void);
unsigned external_late_dump_result(void);
int tested(int n)
{
    U u = { .q = { n, n + 1 } };
    I i = { .value = n + 2 };
    struct S { int value; } s = { n + 3 };
    external_late_dump_reset();
    // Member values need a union-sized temporary when their argument spills past the register bank.
    __builtin_dump_struct(&s, external_late_dump_many, u.p, u, u.p, u, u.p, u, u.p, u, u.p);
    __builtin_dump_struct(&s, external_late_dump_scalar, i.value, i, i.value, i, i.value, i, i.value);
    return (int)(external_late_dump_result() & 0x7fffffff);
}
