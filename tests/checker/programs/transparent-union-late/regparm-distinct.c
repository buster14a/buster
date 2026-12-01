// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin.
// The first bare signature freezes the ordinary union ABI. Written zero and three must arrange separately.
union U { struct { float x, y; } p; struct { int a, b; } q; };
unsigned long early(union U u) { return (unsigned long)(u.q.a * 3 + u.q.b * 5); }
typedef union U T __attribute__((transparent_union));
unsigned long plain(union U) __asm__("external_late_plain");
unsigned long zero(union U) __asm__("external_late_zero") __attribute__((regparm(0)));
unsigned long three(union U) __asm__("external_late_zero") __attribute__((regparm(3)));
typedef unsigned long Zero(union U) __attribute__((regparm(0)));
typedef unsigned long Three(union U) __attribute__((regparm(3)));
typedef unsigned long (* const ThreeArray[2])(union U) __attribute__((regparm(3)));
static ThreeArray saved = { three, three };
unsigned long inherited(union U) __attribute__((regparm(3)));
unsigned long inherited(union U u) { return three(u); }
_Static_assert(__builtin_types_compatible_p(__typeof__(inherited), Three), "definition inherits regparm");
_Static_assert(!__builtin_types_compatible_p(Zero, Three), "regparm counts differ");
_Static_assert(!__builtin_types_compatible_p(Zero, __typeof__(early)), "written zero differs from absence");
int tested(int n)
{
    union U u = { .q = { n, n + 2 } };
    Zero* z = zero;
    return (int)(early(u.p) + plain(u.p) + zero(u.p) + z(u.p) + three(u.p) + inherited(u.p) + saved[n & 1](u.p));
}
