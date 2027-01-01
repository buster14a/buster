// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #7153. Compile the functions with buster-opt and their caller with clang. The stores between the two
// operations may alias each other, but cannot change a by-value argument.
#ifndef CALLER

#define BUSTER_DIVMOD(name, type)                                      \
    void name##_qr(type a, type b, type* q, type* r)                   \
    {                                                                 \
        *q = a / b;                                                   \
        *r = a % b;                                                   \
    }                                                                 \
    void name##_rq(type a, type b, type* q, type* r)                   \
    {                                                                 \
        *r = a % b;                                                   \
        *q = a / b;                                                   \
    }

BUSTER_DIVMOD(s32, int)
BUSTER_DIVMOD(u32, unsigned)
BUSTER_DIVMOD(s64, long)
BUSTER_DIVMOD(u64, unsigned long)

int sum(int a, int b)
{
    return a / b + a % b;
}

unsigned digits(unsigned a, unsigned b)
{
    unsigned q = a / b;
    unsigned r = a % b;
    return q * 10 + r;
}

long interleaved(long a, long b, long c)
{
    long q = a / b;
    long r = a % c;
    return (q - r) * 10 + a % b - a / c;
}

int changed(int a, int b)
{
    int q = a / b;
    b += 1;
    return q * 10 + a % b;
}

int reloaded(int a, int* divisor, int* out)
{
    *out = a / *divisor;
    return a % *divisor;
}

int saved(int a, int* divisor, int* out)
{
    int b = *divisor;
    *out = a / b;
    return a % b;
}

int new_dividend(int a, int b)
{
    int r = a % b;
    return r + (a + 1) / b;
}

unsigned mixed(int a, int b)
{
    int q = a / b;
    return (unsigned)q + (unsigned)a % (unsigned)b;
}

int separate(int a, int b, int take)
{
    int r = a % b;
    if (take)
    {
        r -= a / b;
    }
    return r;
}

#else

#include <limits.h>
#include <stdio.h>

int sum(int, int);
unsigned digits(unsigned, unsigned);
long interleaved(long, long, long);
int changed(int, int);
int reloaded(int, int*, int*);
int saved(int, int*, int*);
int new_dividend(int, int);
unsigned mixed(int, int);
int separate(int, int, int);

#define BUSTER_CHECK_PAIR(name, type, invalid)                                           \
    void name##_qr(type, type, type*, type*);                                            \
    void name##_rq(type, type, type*, type*);                                            \
    static int check_##name(type a, type b)                                             \
    {                                                                                   \
        int bad = 0;                                                                    \
        if (b != 0 && !(invalid))                                                       \
        {                                                                               \
            type q, r;                                                                  \
            name##_qr(a, b, &q, &r);                                                    \
            bad |= q != a / b || r != a % b;                                            \
            name##_rq(a, b, &q, &r);                                                    \
            bad |= q != a / b || r != a % b;                                            \
            name##_qr(a, b, &q, &q);                                                    \
            name##_rq(a, b, &r, &r);                                                    \
            bad |= q != a % b || r != a / b;                                            \
        }                                                                               \
        return bad;                                                                     \
    }

BUSTER_CHECK_PAIR(s32, int, a == INT_MIN && b == -1)
BUSTER_CHECK_PAIR(u32, unsigned, 0)
BUSTER_CHECK_PAIR(s64, long, a == LONG_MIN && b == -1)
BUSTER_CHECK_PAIR(u64, unsigned long, 0)

int main(void)
{
    static const long values[] = { LONG_MIN, LONG_MIN + 1, -4294967301L, INT_MIN, -29, -7, -1, 0, 1, 3, 6, 29, INT_MAX, 4294967301L, LONG_MAX };
    const unsigned count = sizeof(values) / sizeof(values[0]);
    int bad = 0;
    for (unsigned i = 0; i < count; i += 1)
    {
        for (unsigned j = 0; j < count; j += 1)
        {
            long a = values[i];
            long b = values[j];
            if (check_s32(a, b) || check_u32(a, b) || check_s64(a, b) || check_u64(a, b))
            {
                fprintf(stderr, "wrong quotient or remainder for %ld and %ld\n", a, b);
                bad = 1;
            }
        }
    }
    int d = 6;
    int out = 0;
    bad |= reloaded(29, &d, &out) != 5 || out != 4;
    bad |= reloaded(29, &d, &d) != 1 || d != 4;
    d = 6;
    bad |= saved(29, &d, &d) != 5 || d != 4 || new_dividend(29, 6) != 10;
    bad |= sum(-29, 6) != -9 || digits(29, 6) != 45 || changed(29, 6) != 41;
    bad |= interleaved(29, 6, 7) != 31 || mixed(-29, 6) != (unsigned)-4 + (unsigned)-29 % 6u;
    bad |= separate(29, 6, 0) != 5 || separate(29, 6, 1) != 1;
    return bad;
}
#endif
