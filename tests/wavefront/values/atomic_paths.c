// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An `_Atomic` scalar is accessed atomically by whatever expression leads to it (#6229): a member of a nested or an anonymous
// struct, of a union or of a struct that a body declares, an arm of `?:`, `*&x` or a cast to `__typeof__(x)*`. Threads show a
// missing lock only by luck, so wf_gates reads them from the object (wf_opt_atomic). A function update_* has an instruction
// with a `lock`, for which a load and a store don't stand in, fenced or not. A function store_* has an `xchg` with memory or an
// `mfence`. A function plain_* has none of them, neither for a load nor for an initializer, nor for a release or relaxed store of
// __atomic_store_n, which x86 does without one (#6301).
// The harness prints what each function returns and leaves behind. On a `_Bool`, `+=` and `++` have to store 0 or 1 (#6186).
// The functions *_copied reach the object in an always_inline function, whose body goes into them (#6090). buster-wf-opt doesn't
// compile the updates that need a loop, so it calls the copied_update_* functions that have them, with -O0's code. A function
// calls_* calls such a one, or has the `lock` itself, as from buster-wf-cc.
#include "atomic_paths.h"

#define DEFINE(T, n, path, e)                                                                   \
    T store_set_##n##_##path ARGUMENTS(T, n) { (void)s, (void)p, (void)v, (void)one; return (e) = x; }   \
    T update_add_##n##_##path ARGUMENTS(T, n) { (void)s, (void)p, (void)v, (void)one; return (e) += x; } \
    T update_post_##n##_##path ARGUMENTS(T, n) { (void)s, (void)p, (void)v, (void)one, (void)x; return (e)++; } \
    T plain_get_##n##_##path ARGUMENTS(T, n) { (void)s, (void)p, (void)v, (void)one, (void)x; return (e); }
#define DEFINE_INTEGER(T, n, path, e) \
    T update_or_##n##_##path ARGUMENTS(T, n) { (void)s, (void)p, (void)v, (void)one; return (e) |= x; }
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

#define COPIED static inline __attribute__((always_inline))
#define UNUSED (void)s, (void)v, (void)one, (void)x
#define DEFINE_COPIED(T, n)                                                                   \
    COPIED T copied_set_##n(_Atomic T* q, T x) { return *q = x; }                             \
    COPIED T copied_get_##n(_Atomic T* q) { return *q; }                                      \
    COPIED T copied_start_##n(T x) { _Atomic T y = x; return y; }                             \
    COPIED T copied_update_add_##n(_Atomic T* q, T x) { return *q += x; }                     \
    COPIED T copied_update_post_##n(_Atomic T* q) { return (*q)++; }                          \
    T store_set_##n##_copied ARGUMENTS(T, n) { UNUSED; return copied_set_##n(p, x); }         \
    T plain_get_##n##_copied ARGUMENTS(T, n) { UNUSED; return copied_get_##n(p); }            \
    T plain_start_##n##_copied(T x) { return copied_start_##n(x); }
#define DEFINE_ADDED(T, n)                                                                    \
    T update_add_##n##_copied ARGUMENTS(T, n) { UNUSED; return copied_update_add_##n(p, x); } \
    T update_post_##n##_copied ARGUMENTS(T, n) { UNUSED; return copied_update_post_##n(p); }
#define DEFINE_LOOPED(T, n)                                                                   \
    T calls_add_##n##_copied ARGUMENTS(T, n) { UNUSED; return copied_update_add_##n(p, x); }  \
    T calls_post_##n##_copied ARGUMENTS(T, n) { UNUSED; return copied_update_post_##n(p); }
#define DEFINE_OR(T, n)                                                                       \
    COPIED T copied_update_or_##n(_Atomic T* q, T x) { return *q |= x; }                      \
    T update_or_##n##_copied ARGUMENTS(T, n) { UNUSED; return copied_update_or_##n(p, x); }
TYPES(DEFINE_COPIED)
ADDED(DEFINE_ADDED)
LOOPED(DEFINE_LOOPED)
INTEGERS(DEFINE_OR)

// __atomic_store_n with each order for a store, and with one that isn't constant.
#define DEFINE_ORDERS(T, n)                                                                                                       \
    T store_n_##n ARGUMENTS(T, n) { UNUSED; __atomic_store_n((T*)p, x, __ATOMIC_SEQ_CST); return x; }                             \
    T store_n_any_##n ARGUMENTS(T, n) { UNUSED; __atomic_store_n((T*)p, x, one ? __ATOMIC_SEQ_CST : __ATOMIC_RELEASE); return x; } \
    T plain_n_release_##n ARGUMENTS(T, n) { UNUSED; __atomic_store_n((T*)p, x, __ATOMIC_RELEASE); return x; }                     \
    T plain_n_relaxed_##n ARGUMENTS(T, n) { UNUSED; __atomic_store_n((T*)p, x, __ATOMIC_RELAXED); return x; }
INTEGERS(DEFINE_ORDERS)

// A seq_cst store is an exchange, which leaves the old value in a register. What the function still needs must be somewhere else,
// also where it needs more than there are registers.
#define KEEP const long e = a * b, f = c - d, g = a ^ c, h = b + d, i = a + 7, j = b ^ 5, k = c * 3, l = d - 9
#define KEPT (e + f * 2 + g * 3 + h * 5 + i * 7 + j * 11 + k * 13 + l * 17)
#define DEFINE_KEPT(T, n)                                                                       \
    long kept_##n(_Atomic T* p, T* q, T v, T w, long a, long b, long c, long d)                 \
    {                                                                                           \
        KEEP;                                                                                   \
        p[0] = v, p[1] = w, q[0] = v, p[2] = v, q[1] = w;                                       \
        return KEPT;                                                                            \
    }
#define DEFINE_KEPT_ORDERS(T, n)                                                                \
    long kept_n_##n(T* p, T* q, T v, long a, long b, long c, long d)                            \
    {                                                                                           \
        KEEP;                                                                                   \
        __atomic_store_n(p, v, __ATOMIC_SEQ_CST), __atomic_store_n(p + 1, v, __ATOMIC_RELEASE); \
        q[0] = v;                                                                               \
        __atomic_store_n(p + 2, v, __ATOMIC_SEQ_CST), __atomic_store_n(p + 3, v, __ATOMIC_RELAXED); \
        q[1] = v;                                                                               \
        return KEPT;                                                                            \
    }
TYPES(DEFINE_KEPT)
INTEGERS(DEFINE_KEPT_ORDERS)
