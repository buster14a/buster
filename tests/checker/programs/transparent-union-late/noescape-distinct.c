// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin.
// noescape and pass_object_size are part of clang's function type (ExtParameterInfo) and its arrangement key (#1844): a
// signature arranged before the attribute with them stays ordinary, the same canonical signature without them arranges
// afresh, and a function redeclared without noescape loses it, as every declaration must have it. Calls through a
// pointer, a typedef's declaration and typeof's type take their types' keys. A definition's key and a direct call's have
// pass_object_size's implicit size argument too and a call through a pointer's hasn't, so that call arranges afresh.
union U { struct { float x, y; } p; struct { int a, b; } q; };
unsigned long early(union U u, int *__attribute__((noescape)) p) { return (unsigned long)(u.q.a * 3 + u.q.b * 5 + *p); }
unsigned long early_sized(union U u, int *const __attribute__((pass_object_size(0))) p)
{
    return (unsigned long)(u.q.a * 7 + u.q.b * 11 + *p);
}
typedef union U T __attribute__((transparent_union));
typedef unsigned long Escaping(union U, int *__attribute__((noescape)));
unsigned long kept(union U, int *__attribute__((noescape))) __asm__("external_late_escape_plain");
unsigned long fresh(union U, int *) __asm__("external_late_escape_new");
unsigned long lost(union U, int *__attribute__((noescape))) __asm__("external_late_escape_new");
unsigned long lost(union U, int *);
Escaping typed __asm__("external_late_escape_plain");
int tested(int n)
{
    union U u = { .q = { n, n + 2 } };
    int k = n + 1;
    unsigned long (*via)(union U, int *__attribute__((noescape))) = kept;
    unsigned long (*bare)(union U, int *) = fresh;
    __typeof__(early)* same = kept;
    unsigned long (*sized)(union U, int *const __attribute__((pass_object_size(0)))) =
        (unsigned long (*)(union U, int *const __attribute__((pass_object_size(0)))))fresh;
    unsigned long total = early(u.p, &k) + kept(u.p, &k) + fresh(u.p, &k) + lost(u.p, &k) + typed(u.p, &k);
    total += via(u.p, &k) * 3 + bare(u.p, &k) * 5 + same(u.p, &k) * 7 + sized(u.p, &k) * 11 + early_sized(u.p, &k) * 13;
    return (int)total;
}
