// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls each function of atomic_paths.c on an object of its path, and prints a line for each: what the calls returned and the
// bytes that they left in the objects, since a read of a `_Bool` that holds 2 may give true (#6186). A path that changes another
// object shows as well.
#include <stdio.h>
#include <string.h>

#include "atomic_paths.h"

// The struct that a body of atomic_paths.c declares: the same tag and members make it compatible (C17 6.2.7p1).
#define LOCAL(T, n)      \
    struct Local_##n     \
    {                    \
        char id;         \
        _Atomic T m;     \
    };
TYPES(LOCAL)

static unsigned hash;

static void note(const void* p, unsigned long n)
{
    for (unsigned long i = 0; i < n; i++)
    {
        hash = (hash ^ ((const unsigned char*)p)[i]) * 16777619u;
    }
}

// The operands. Each pair of an old value and an operand runs twice: `one` is 1 and then 0, which chooses the arm of `arm` and the
// element, and p is null the second time for `gnu_arm`.
#define VALUES_sc { 0, 1, 100, -128 }
#define VALUES_us { 0, 1, 40000, 65535 }
#define VALUES_i { 0, 1, 1 << 30, -7 }
#define VALUES_l { 0, 1, 1L << 40, -7 }
#define VALUES_b { 0, 1, 1, 0 }
#define VALUES_f { 0, 1.5f, -2.25f, 1e10f }
#define VALUES_d { 0, 1.5, -2.25, 1e300 }

#define RUN(T, n, name, function)                                                                        \
    hash = 2166136261u;                                                                                  \
    for (int k = 0; k < 32; k++)                                                                         \
    {                                                                                                    \
        static const T values[4] = VALUES_##n;                                                           \
        const T old = values[k & 3];                                                                     \
        const int one = k < 16;                                                                          \
        struct Outer_##n s = { 1, { 2, old }, { old }, { old, old } };                                   \
        union Either_##n either = { .m = old };                                                          \
        struct Local_##n local = { 3, old };                                                             \
        object_##n = old;                                                                                \
        void* const v = strstr(name, "either") != 0 ? (void*)&either : strstr(name, "in_body") != 0 ? (void*)&local : (void*)&s.e[0]; \
        _Atomic T* const p = one || strstr(name, "gnu_arm") == 0 ? &s.e[0] : 0;                          \
        const T result = function(&s, p, v, one, values[(k >> 2) & 3]);                                  \
        const void* const left[] = { &object_##n, &s.in.m, &s.a, &s.e[0], &s.e[1], &either.m, &local.m }; \
        note(&result, sizeof(result));                                                                   \
        for (int i = 0; i < 7; i++)                                                                      \
        {                                                                                                \
            note(left[i], sizeof(T));                                                                    \
        }                                                                                                \
    }                                                                                                    \
    printf("%s %08x\n", name, hash);

#define RUN_ALL(T, n, path, e)                                        \
    RUN(T, n, "set " #n " " #path, store_set_##n##_##path)           \
    RUN(T, n, "add " #n " " #path, update_add_##n##_##path)           \
    RUN(T, n, "post " #n " " #path, update_post_##n##_##path)         \
    RUN(T, n, "get " #n " " #path, plain_get_##n##_##path)
#define RUN_INTEGER(T, n, path, e) RUN(T, n, "or " #n " " #path, update_or_##n##_##path)

#define USE(T, n)                                                                  \
    static void use_##n(struct Outer_##n* s, _Atomic T* y)                         \
    {                                                                              \
        const void* const all[] = { &s->in.m, &s->a, &s->e[0], &s->e[1], y };      \
        hash = 2166136261u;                                                        \
        for (int i = 0; i < 5; i++)                                                \
        {                                                                          \
            note(all[i], sizeof(T));                                               \
        }                                                                          \
        printf("start " #n " %d %d %08x\n", s->id, s->in.id, hash);                \
    }                                                                              \
    static void test_##n(void)                                                     \
    {                                                                              \
        PATHS(RUN_ALL, T, n)                                                       \
        plain_start_##n(1, use_##n);                                               \
    }
#define TEST(T, n) test_##n();
#define TEST_INTEGERS(T, n) PATHS(RUN_INTEGER, T, n)
#define TEST_COPIED(T, n)                                                          \
    {                                                                              \
        RUN(T, n, "set " #n " copied", store_set_##n##_copied)                     \
        RUN(T, n, "get " #n " copied", plain_get_##n##_copied)                     \
        const T started = plain_start_##n##_copied(1);                             \
        hash = 2166136261u;                                                        \
        note(&started, sizeof(started));                                           \
        printf("start " #n " copied %08x\n", hash);                                \
    }
#define TEST_ADDED(T, n)                                                           \
    RUN(T, n, "add " #n " copied", update_add_##n##_copied)                        \
    RUN(T, n, "post " #n " copied", update_post_##n##_copied)
#define TEST_LOOPED(T, n)                                                          \
    RUN(T, n, "add " #n " copied", calls_add_##n##_copied)                         \
    RUN(T, n, "post " #n " copied", calls_post_##n##_copied)
#define TEST_OR(T, n) RUN(T, n, "or " #n " copied", update_or_##n##_copied)
#define TEST_ORDERS(T, n)                                                          \
    RUN(T, n, "store " #n, store_n_##n)                                            \
    RUN(T, n, "store " #n " any", store_n_any_##n)                                 \
    RUN(T, n, "store " #n " release", plain_n_release_##n)                         \
    RUN(T, n, "store " #n " relaxed", plain_n_relaxed_##n)
#define TEST_KEPT(T, n)                                                            \
    for (long i = 0; i < 3; i++)                                                   \
    {                                                                              \
        _Atomic T p[3] = { 0 };                                                    \
        T q[2] = { 0 };                                                            \
        const long r = kept_##n(p, q, (T)(i + 1), (T)(5 - i), i * 7 - 3, 11 - i, i * 1000, 5 - i * i); \
        hash = 2166136261u;                                                        \
        note(p, sizeof(p)), note(q, sizeof(q));                                    \
        printf("kept " #n " %ld %08x\n", r, hash);                                 \
    }
#define TEST_KEPT_ORDERS(T, n)                                                     \
    for (long i = 0; i < 3; i++)                                                   \
    {                                                                              \
        T p[4] = { 0 };                                                            \
        T q[2] = { 0 };                                                            \
        const long r = kept_n_##n(p, q, (T)(i + 1), i * 7 - 3, 11 - i, i * 1000, 5 - i * i); \
        hash = 2166136261u;                                                        \
        note(p, sizeof(p)), note(q, sizeof(q));                                    \
        printf("kept " #n " by orders %ld %08x\n", r, hash);                       \
    }
TYPES(USE)

int main(void)
{
    TYPES(TEST)
    INTEGERS(TEST_INTEGERS)
    TYPES(TEST_COPIED)
    ADDED(TEST_ADDED)
    LOOPED(TEST_LOOPED)
    INTEGERS(TEST_OR)
    INTEGERS(TEST_ORDERS)
    TYPES(TEST_KEPT)
    INTEGERS(TEST_KEPT_ORDERS)
    return 0;
}
