// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #3817: vector literals whose lists tape_cc_vector_fill reads ahead, compiled by test-tape at its window sizes, piped
// and by the -Wall variant, with no -march: lists of 64 zeros and of 64 names (129 tokens, across the windows' edges),
// a list whose last name is another, and shorter ones. Without AVX the zeros are filled by zero stores and the names'
// elements stored one by one (tests/tape/selfhost/vector-fills.c has the broadcasts, at x86-64-v4 and -v3). run's value
// is clang -O0's.

typedef signed char v64qi __attribute__((vector_size(64)));
typedef int v16si __attribute__((vector_size(64)));
typedef long long v4di __attribute__((vector_size(32)));
typedef int v4si __attribute__((vector_size(16)));

static unsigned long long hash = 1469598103934665603u;

static void mix(const void* p, unsigned int size, unsigned int place)
{
    const unsigned char* bytes = (const unsigned char*)p;
    for (unsigned int i = 0; i < size; i += 1)
    {
        hash = (hash ^ bytes[i]) * 1099511628211u;
    }
    hash = (hash ^ place) * 1099511628211u;
}

static void lists(signed char c, signed char d, int w)
{
    v64qi a = (v64qi){ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    v64qi b = (v64qi){ c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c,
                       c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c };
    v64qi e = (v64qi){ c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c,
                       c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, d };
    v16si f = (v16si){ 0 };
    v4di g = (v4di){ 0LL, 0LL, 0LL, 0LL, };
    v4si h = (v4si){ w, w, w, w };
    mix(&a, sizeof(a), 1);
    mix(&b, sizeof(b), 2);
    mix(&e, sizeof(e), 3);
    mix(&f, sizeof(f), 4);
    mix(&g, sizeof(g), 5);
    mix(&h, sizeof(h), 6);
}

long run(long x)
{
    lists((signed char)(x * 43), (signed char)(x * 7), (int)(x * 2654435761));
    return (long)hash;
}
