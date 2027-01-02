// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Sums and products that are one lea, and bytes in the other order as one bswap (#7032).
#include "pairs.h"

// CODE add lea==1 moves==2
long F(add)(int* p, int* q, long n, long k)
{
    return n + k;
}

// CODE three lea==1 imul==0 moves==1
long F(three)(int* p, int* q, long n, long k)
{
    return k * 3;
}

// CODE five lea==1 imul==0 moves==1
long F(five)(int* p, int* q, long n, long k)
{
    return 5 * k;
}

// CODE nine lea<=2 imul==0
long F(nine)(int* p, int* q, long n, long k)
{
    return (int)((unsigned)k * 9);
}

// CODE odd lea==1 imul==0 moves==1
long F(odd)(int* p, int* q, long n, long k)
{
    return k * 3 + 1;
}

// CODE sum lea==1 moves==2
long F(sum)(int* p, int* q, long n, long k)
{
    return n + k - 100;
}

// CODE forty imul==0
long F(forty)(int* p, int* q, long n, long k)
{
    return k * 40 + n * 24 + (int)((unsigned)k * 72);
}

// CODE seven imul==1
long F(seven)(int* p, int* q, long n, long k)
{
    return k * 7;
}

// CODE element imul==0 loads==1
long F(element)(int* p, int* q, long n, long k)
{
    struct Six
    {
        int a[6];
    };
    return ((struct Six*)p)[n & 1].a[k & 3];
}

// CODE wraps imul==0
long F(wraps)(int* p, int* q, long n, long k)
{
    const unsigned x = (unsigned)k * 5u + 7u;
    return (long)x * 2 + (unsigned)n * 3u;
}

// CODE swap bswap==1
long F(swap)(int* p, int* q, long n, long k)
{
    const unsigned x = (unsigned)k;
    return (x >> 24) | ((x >> 8) & 0xff00) | ((x << 8) & 0xff0000) | (x << 24);
}

// CODE swap_masked bswap==1
long F(swap_masked)(int* p, int* q, long n, long k)
{
    const unsigned x = (unsigned)k;
    return ((x & 0xff) << 24) | ((x & 0xff00) << 8) | ((x >> 8) & 0xff00) | (x >> 24);
}

// CODE swap_long bswap==1
long F(swap_long)(int* p, int* q, long n, long k)
{
    const unsigned long x = (unsigned long)k * 0x10001;
    return (long)((x >> 56) | ((x >> 40) & 0xff00) | ((x >> 24) & 0xff0000) | ((x >> 8) & 0xff000000) | ((x << 8) & 0xff00000000) | ((x << 24) & 0xff0000000000) | ((x << 40) & 0xff000000000000) |
                  (x << 56));
}

// One shift, one mask and one value that aren't a swap's, and a number with a sign.
// CODE not_shift bswap==0
long F(not_shift)(int* p, int* q, long n, long k)
{
    const unsigned x = (unsigned)k;
    return (x >> 24) | ((x >> 8) & 0xff00) | ((x << 8) & 0xff0000) | (x << 16);
}

// CODE not_mask bswap==0
long F(not_mask)(int* p, int* q, long n, long k)
{
    const unsigned x = (unsigned)k;
    return (x >> 24) | ((x >> 8) & 0xfe00) | ((x << 8) & 0xff0000) | (x << 24);
}

// CODE not_one bswap==0
long F(not_one)(int* p, int* q, long n, long k)
{
    const unsigned x = (unsigned)k;
    const unsigned y = (unsigned)n;
    return (x >> 24) | ((y >> 8) & 0xff00) | ((x << 8) & 0xff0000) | (x << 24);
}

// CODE not_unsigned bswap==0
long F(not_unsigned)(int* p, int* q, long n, long k)
{
    const int x = (int)k;
    return (x >> 24) | ((x >> 8) & 0xff00) | (int)(((unsigned)x << 8) & 0xff0000) | (int)((unsigned)x << 24);
}

// One byte of the whole gets two bytes of the value, whose numbers together are the number of the right one.
// CODE not_apart bswap==0
long F(not_apart)(int* p, int* q, long n, long k)
{
    const unsigned x = (unsigned)k;
    return (x >> 24) | ((x << 8) & 0xffff00) | (x << 24) | (x & 0xff00);
}

// CODE not_apart_long bswap==0
long F(not_apart_long)(int* p, int* q, long n, long k)
{
    const unsigned long x = (unsigned long)k;
    return (long)(((x >> 56) | ((x >> 40) & 0xff00) | ((x >> 24) & 0xff0000) | ((x >> 8) & 0xff000000) | ((x << 40) & 0xff0000000000)) |
                  (((x << 8) & 0xff00000000) | ((x << 32) & 0xff0000000000) | ((x << 40) & 0xff000000000000) | (x << 56)));
}

// More values than registers that a call leaves alone: one that the last sum adds stands in the frame, and a lea can't read it there.
long F(pressed)(int* p, int* q, long n, long k)
{
    const long a = outside(n);
    const long b = outside(k);
    const long c = outside(a);
    const long d = outside(b);
    const long e = outside(c);
    const long f = outside(d);
    const long g = outside(e ^ 1);
    return a * 2 + b * 7 + c * 11 + d * 13 + e * 17 + f * 19 + g * 1000 + n + k + a;
}

// The same with a sum that ends in one addition.
long F(pressed_sum)(int* p, int* q, long n, long k)
{
    const long a = outside(n);
    const long b = outside(k);
    const long c = outside(a);
    const long d = outside(b);
    const long e = outside(c);
    const long f = outside(d);
    const long g = outside(e);
    return (b ^ c ^ d ^ e ^ f ^ g ^ n ^ k) + a;
}

// Constant-operand MUL folded to LEA after a dead if (0) (#7260): same constant, distinct {3,5,9},
// non-{3,5,9} partner, and >32-bit 64-bit partner.
// CODE dead_branch_lea lea==1 imul==0
long F(dead_branch_lea)(int* p, int* q, long n, long k)
{
    int base = 3;
    if (0)
    {
        (void)(base + 1);
    }
    return base * 3 + 2;
}

// CODE dead_branch_lea_comm lea==1 imul==0
long F(dead_branch_lea_comm)(int* p, int* q, long n, long k)
{
    int base = 5;
    if (0)
    {
        (void)(base + 1);
    }
    return 3 * base - 2;
}

// CODE dead_branch_lea_non359 lea==1 imul==0
long F(dead_branch_lea_non359)(int* p, int* q, long n, long k)
{
    int base = 3;
    if (0)
    {
        (void)(base + 1);
    }
    return base * 7 + 2;
}

// CODE dead_branch_lea_big lea==1 imul==0
long F(dead_branch_lea_big)(int* p, int* q, long n, long k)
{
    long base = 3;
    if (0)
    {
        (void)(base + 1);
    }
    return base * 0x100000003L;
}

#define ALL(X) \
    X(add) X(three) X(five) X(nine) X(odd) X(sum) X(forty) X(seven) X(element) X(wraps) X(swap) X(swap_masked) X(swap_long) X(not_shift) X(not_mask) X(not_one) X(not_unsigned) X(not_apart) X(not_apart_long) X(pressed) X(pressed_sum) X(dead_branch_lea) X(dead_branch_lea_comm) X(dead_branch_lea_non359) X(dead_branch_lea_big)

ALL(EACH)

#ifdef CALLER
#define PAIR(name) { #name, name, clang_##name, 0 },
int main(void)
{
    static const Pair pairs[] = { ALL(PAIR) };
    return pairs_run(pairs, sizeof(pairs) / sizeof(pairs[0]));
}
#endif
