// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An `_Atomic` scalar is accessed atomically by whatever expression leads to it (#6229): a member of a nested or an anonymous
// struct, of a union or of a struct that a body declares, an arm of `?:`, `*&x` or a cast to `__typeof__(x)*`. Threads show a
// missing lock only by luck, so wf_gates reads them from the object (wf_opt_atomic): a function locked_* has a `lock`, an
// `xchg` with memory or an `mfence`, and a function plain_* has none, neither for a load nor for an initializer.
// The harness prints what each function returns and leaves behind. On a `_Bool`, `+=` and `++` have to store 0 or 1 (#6186).
#include "atomic_paths.h"

#define DEFINE(T, n, path, e)                                                                   \
    T locked_set_##n##_##path ARGUMENTS(T, n) { (void)s, (void)p, (void)v, (void)one; return (e) = x; }  \
    T locked_add_##n##_##path ARGUMENTS(T, n) { (void)s, (void)p, (void)v, (void)one; return (e) += x; } \
    T locked_post_##n##_##path ARGUMENTS(T, n) { (void)s, (void)p, (void)v, (void)one, (void)x; return (e)++; } \
    T plain_get_##n##_##path ARGUMENTS(T, n) { (void)s, (void)p, (void)v, (void)one, (void)x; return (e); }
#define DEFINE_INTEGER(T, n, path, e) \
    T locked_or_##n##_##path ARGUMENTS(T, n) { (void)s, (void)p, (void)v, (void)one; return (e) |= x; }
#define DEFINE_ALL(T, n)                                                  \
    _Atomic T object_##n;                                                 \
    PATHS(DEFINE, T, n)                                                   \
    void plain_start_##n(T x, void (*use)(struct Outer_##n*, _Atomic T*)) \
    {                                                                     \
        struct Outer_##n s = { 1, { 2, x }, { x }, { x, x } };            \
        _Atomic T y = x;                                                  \
        use(&s, &y);                                                      \
    }
#define DEFINE_INTEGERS(T, n) PATHS(DEFINE_INTEGER, T, n)
TYPES(DEFINE_ALL)
INTEGERS(DEFINE_INTEGERS)
