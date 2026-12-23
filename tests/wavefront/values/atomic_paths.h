// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The types and functions of atomic_paths.c, for it and its harness.

#define TYPES(X) X(signed char, sc) X(unsigned short, us) X(int, i) X(long, l) X(_Bool, b) X(float, f) X(double, d)
#define INTEGERS(X) X(signed char, sc) X(unsigned short, us) X(int, i) X(long, l) X(_Bool, b)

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
