// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls each function of atomic_paths.c on an object of its path, and prints a line for each: what the calls returned and what
// they left in the object. A path that changes another object shows as well, since all of them are printed.
#include <stdio.h>
#include <string.h>

#include "atomic_paths.h"

static unsigned hash;

static void note(const void* p, unsigned long n)
{
    for (unsigned long i = 0; i < n; i++)
    {
        hash = (hash ^ ((const unsigned char*)p)[i]) * 16777619u;
    }
}

// The operands: `one` calls `*p` or the member of s that the path names, and v is the address of the object for the path.
#define VALUES_sc { 0, 1, 100, -128 }
#define VALUES_us { 0, 1, 40000, 65535 }
#define VALUES_i { 0, 1, 1 << 30, -7 }
#define VALUES_l { 0, 1, 1L << 40, -7 }
#define VALUES_b { 0, 1, 1, 0 }
#define VALUES_f { 0, 1.5f, -2.25f, 1e10f }
#define VALUES_d { 0, 1.5, -2.25, 1e300 }

#define RUN(T, n, name, function)                                                               \
    hash = 2166136261u;                                                                         \
    for (int k = 0; k < 16; k++)                                                                \
    {                                                                                           \
        static const T values[4] = VALUES_##n;                                                  \
        const T old = values[k & 3];                                                            \
        struct Outer_##n s;                                                                     \
        struct Inner_##n other;                                                                 \
        memset(&s, 0, sizeof(s));                                                               \
        memset(&other, 0, sizeof(other));                                                       \
        object_##n = old;                                                                       \
        s.in.m = old;                                                                           \
        s.a = old;                                                                              \
        s.e[0] = old;                                                                           \
        s.e[1] = old;                                                                           \
        other.m = old;                                                                          \
        const int inner = strstr(name, "in_body") != 0;                                         \
        const T result = function(&s, &s.e[0], inner ? (void*)&other : (void*)&s.e[0], 1, values[k >> 2]); \
        const T left[] = { object_##n, s.in.m, s.a, s.e[0], s.e[1], other.m };                  \
        note(&result, sizeof(result));                                                          \
        note(left, sizeof(left));                                                               \
    }                                                                                           \
    printf("%s %08x\n", name, hash);

#define RUN_ALL(T, n, path, e)                                        \
    RUN(T, n, "set " #n " " #path, locked_set_##n##_##path)           \
    RUN(T, n, "add " #n " " #path, locked_add_##n##_##path)           \
    RUN(T, n, "post " #n " " #path, locked_post_##n##_##path)         \
    RUN(T, n, "get " #n " " #path, plain_get_##n##_##path)
#define RUN_INTEGER(T, n, path, e) RUN(T, n, "or " #n " " #path, locked_or_##n##_##path)

#define USE(T, n)                                                                  \
    static void use_##n(struct Outer_##n* s, _Atomic T* y)                         \
    {                                                                              \
        const T all[] = { s->in.m, s->a, s->e[0], s->e[1], *y };                   \
        hash = 2166136261u;                                                        \
        note(all, sizeof(all));                                                    \
        printf("start " #n " %d %d %08x\n", s->id, s->in.id, hash);                \
    }                                                                              \
    static void test_##n(void)                                                     \
    {                                                                              \
        PATHS(RUN_ALL, T, n)                                                       \
        plain_start_##n(1, use_##n);                                               \
    }
#define TEST(T, n) test_##n();
#define TEST_INTEGERS(T, n) PATHS(RUN_INTEGER, T, n)
TYPES(USE)

int main(void)
{
    TYPES(TEST)
    INTEGERS(TEST_INTEGERS)
    return 0;
}
