// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of vector_large.c; the values suite builds this with clang.
#include <stdio.h>
#include <string.h>

static unsigned char out[65536] __attribute__((aligned(4096)));

// Prints a hash of each result, so that one that is wrong names its place.
static void show(const char* name, const unsigned char* end, unsigned bytes)
{
    printf("%s", name);
    for (const unsigned char* p = out; p < end; p += bytes)
    {
        unsigned long hash = 14695981039346656037ul;
        for (unsigned i = 0; i < bytes; i += 1)
        {
            hash = (hash ^ p[i]) * 1099511628211ul;
        }
        printf(" %08lx", (hash ^ (hash >> 32)) & 0xffffffff);
    }
    printf("\n");
}

#define COMMON(name, type, bytes, s)                                              \
    typedef type name __attribute__((vector_size(bytes)));                        \
    unsigned char* name##_common(const name*, const name*, type, unsigned char*); \
    static void show_##name##_common(const name* x, const name* y)                \
    {                                                                             \
        show(#name " common", name##_common(x, y, s, out), bytes);                \
    }
#define INTEGER(name, type, bytes)                                                             \
    COMMON(name, type, bytes, 3)                                                               \
    unsigned char* name##_integer(const name*, const name*, const name*, int, unsigned char*); \
    static void run_##name(void)                                                               \
    {                                                                                          \
        name x, y, z;                                                                          \
        for (unsigned i = 0; i < bytes / sizeof(type); i += 1)                                 \
        {                                                                                      \
            x[i] = (type)((int)(i * 7 % 11) - ((type)-1 < 0 ? 5 : 0));                         \
            y[i] = (type)((int)(i * 5 % 9) - ((type)-1 < 0 ? 4 : 0));                          \
            z[i] = (type)(i % 3 + 1);                                                          \
        }                                                                                      \
        show_##name##_common(&x, &y);                                                          \
        show(#name " integer", name##_integer(&x, &y, &z, 2, out), bytes);                     \
    }
#define FLOATING(name, type, bytes)                                           \
    COMMON(name, type, bytes, (type)1.5)                                      \
    unsigned char* name##_floating(const name*, const name*, unsigned char*); \
    static void run_##name(void)                                              \
    {                                                                         \
        name x, y;                                                            \
        for (unsigned i = 0; i < bytes / sizeof(type); i += 1)                \
        {                                                                     \
            x[i] = (type)((int)(i * 7 % 11) - 5) / 4;                         \
            y[i] = (type)((int)(i * 5 % 9) * 2 - 7) / 8;                      \
        }                                                                     \
        show_##name##_common(&x, &y);                                         \
        show(#name " floating", name##_floating(&x, &y, out), bytes);         \
    }
INTEGER(VlC128, signed char, 128)
INTEGER(VlUc256, unsigned char, 256)
INTEGER(VlS256, short, 256)
INTEGER(VlUs128, unsigned short, 128)
INTEGER(VlI128, int, 128)
INTEGER(VlU256, unsigned, 256)
INTEGER(VlL256, long, 256)
INTEGER(VlUl128, unsigned long, 128)
FLOATING(VlF128, float, 128)
FLOATING(VlF256, float, 256)
FLOATING(VlD128, double, 128)
FLOATING(VlD256, double, 256)

typedef int V128 __attribute__((vector_size(128)));
typedef double D256 __attribute__((vector_size(256)));
int vl_most(int, int);
unsigned char* vl_casts(const V128*, unsigned char*);
V128 vl_pass(int, V128, double, D256, long, V128);
int vl_calls(int);
int vl_variadic(int, ...);
int vl_objects(int);

int main(void)
{
    run_VlC128();
    run_VlUc256();
    run_VlS256();
    run_VlUs128();
    run_VlI128();
    run_VlU256();
    run_VlL256();
    run_VlUl128();
    run_VlF128();
    run_VlF256();
    run_VlD128();
    run_VlD256();
    V128 x;
    for (int i = 0; i < 32; i += 1)
    {
        x[i] = i * 1000 - 9000;
    }
    show("casts", vl_casts(&x, out), 64);
    V128 a = { 1, 2, 3, 4 };
    D256 d = { 0 };
    a[31] = 7;
    d[31] = 8;
    V128 r = vl_pass(3, a, 4.5, d, 5, a + 1);
    printf("most %d %d pass %d %d variadic %d\n", vl_most(3, 1023), vl_most(-2, 5), r[0], r[31], vl_variadic(2, 1, a, 2, r));
    for (int i = 0; i < 4; i += 1)
    {
        printf("%d: calls %d objects %d\n", i, vl_calls(i), vl_objects(i));
    }
    return 0;
}
