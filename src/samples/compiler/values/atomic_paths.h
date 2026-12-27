// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The types and functions of atomic_paths.c, for it and its harness.

#define TYPES(X) X(signed char, sc) X(unsigned short, us) X(int, i) X(long, l) X(_Bool, b) X(float, f) X(double, d)
#define INTEGERS(X) X(signed char, sc) X(unsigned short, us) X(int, i) X(long, l) X(_Bool, b)
// The types whose += and ++ are one instruction, and those that need a loop around a compare-exchange.
#define ADDED(X) X(signed char, sc) X(unsigned short, us) X(int, i) X(long, l)
#define LOOPED(X) X(_Bool, b) X(float, f) X(double, d)

// No unit has an object of these structs at file scope, so nothing lays them out before the functions.
#define STRUCTS(T, n)           \
    struct Inner_##n            \
    {                           \
        char id;                \
        _Atomic T m;            \
    };                          \
    struct Outer_##n            \
    {                           \
        char id;                \
        struct Inner_##n in;    \
        struct                  \
        {                       \
            _Atomic T a;        \
        };                      \
        _Atomic T e[2];         \
    };                          \
    union Either_##n            \
    {                           \
        char id;                \
        _Atomic T m;            \
    };
TYPES(STRUCTS)

// Every path to an object: p points to one, s to the struct around the others. v points to the union for `either`, to an object
// for `same_type`, and to a struct Local_##n for `in_body`, which only that function's body declares here.
#define PATHS(X, T, n)                                                       \
    X(T, n, object, object_##n)                                              \
    X(T, n, pointer, *p)                                                     \
    X(T, n, inner, s->in.m)                                                  \
    X(T, n, anonymous, s->a)                                                 \
    X(T, n, element, s->e[one])                                              \
    X(T, n, either, ((union Either_##n*)v)->m)                               \
    X(T, n, arm, *(one ? p : &object_##n))                                   \
    X(T, n, gnu_arm, *(p ?: &object_##n))                                    \
    X(T, n, address, *&s->a)                                                 \
    X(T, n, same_type, *(__typeof__(object_##n)*)v)                          \
    X(T, n, in_body, ((struct Local_##n { char id; _Atomic T m; }*)v)->m)

#define ARGUMENTS(T, n) (struct Outer_##n * s, _Atomic T * p, void* v, int one, T x)

#define DECLARE(T, n, path, e)                       \
    T store_set_##n##_##path ARGUMENTS(T, n);        \
    T update_add_##n##_##path ARGUMENTS(T, n);       \
    T update_post_##n##_##path ARGUMENTS(T, n);      \
    T plain_get_##n##_##path ARGUMENTS(T, n);
#define DECLARE_INTEGER(T, n, path, e) T update_or_##n##_##path ARGUMENTS(T, n);
#define DECLARE_ALL(T, n)      \
    extern _Atomic T object_##n; \
    PATHS(DECLARE, T, n)       \
    void plain_start_##n(T x, void (*use)(struct Outer_##n*, _Atomic T*));
#define DECLARE_INTEGERS(T, n) PATHS(DECLARE_INTEGER, T, n)
TYPES(DECLARE_ALL)
INTEGERS(DECLARE_INTEGERS)

// The accesses that always_inline functions make.
#define DECLARE_COPIED(T, n)                   \
    T store_set_##n##_copied ARGUMENTS(T, n);  \
    T plain_get_##n##_copied ARGUMENTS(T, n);  \
    T plain_start_##n##_copied(T x);
#define DECLARE_ADDED(T, n)                    \
    T update_add_##n##_copied ARGUMENTS(T, n); \
    T update_post_##n##_copied ARGUMENTS(T, n);
#define DECLARE_LOOPED(T, n)                   \
    T calls_add_##n##_copied ARGUMENTS(T, n);  \
    T calls_post_##n##_copied ARGUMENTS(T, n);
#define DECLARE_OR(T, n) T update_or_##n##_copied ARGUMENTS(T, n);
TYPES(DECLARE_COPIED)
ADDED(DECLARE_ADDED)
LOOPED(DECLARE_LOOPED)
INTEGERS(DECLARE_OR)

#define DECLARE_ORDERS(T, n)                 \
    T store_n_##n ARGUMENTS(T, n);           \
    T store_n_any_##n ARGUMENTS(T, n);       \
    T plain_n_release_##n ARGUMENTS(T, n);   \
    T plain_n_relaxed_##n ARGUMENTS(T, n);
INTEGERS(DECLARE_ORDERS)

#define DECLARE_KEPT(T, n) long kept_##n(_Atomic T* p, T* q, T v, T w, long a, long b, long c, long d);
#define DECLARE_KEPT_ORDERS(T, n) long kept_n_##n(T* p, T* q, T v, long a, long b, long c, long d);
TYPES(DECLARE_KEPT)
INTEGERS(DECLARE_KEPT_ORDERS)
