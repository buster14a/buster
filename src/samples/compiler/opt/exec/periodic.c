// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Small cases print every result for comparison with clang. Only the accelerated binary tries the huge ranges.
// --opt-report also says which loops ran through the pass. A fallback everywhere must not pass this test.
#include <stdio.h>

typedef unsigned long Word;

__attribute__((noinline)) Word relative(Word n, Word a, Word b, const unsigned* rate)
{
    Word wait = 0;
    for (Word i = 0; i < n; i += 1)
    {
        Word slot = (a - b) & 7;
        a += rate[slot];
        b += rate[slot ^ 1] + 8;
        wait += a - b;
    }
    return (3 * a) ^ (11 * b) ^ wait;
}

__attribute__((noinline)) Word wave(int lo, int hi, Word velocity, const unsigned* rate)
{
    unsigned position = 0;
    for (int i = lo; i < hi; i += 1)
    {
        velocity += rate[(unsigned)i & 7];
        position += (unsigned)velocity * 5;
    }
    return velocity + position;
}

__attribute__((noinline)) Word descend(int lo, int hi, const unsigned* next)
{
    unsigned state = 0;
    unsigned total = 0;
    for (int i = hi; i > lo; i -= 1)
    {
        state = next[state];
        total += state + (unsigned)i;
    }
    return 17 * total + state;
}

__attribute__((noinline)) Word header(unsigned n, const unsigned* next)
{
    unsigned x = 1;
    unsigned y = 0;
    while (n--)
    {
        x = next[x];
        y += x + n;
    }
    return (y ^ x) + n;
}

// Choosing the period from y alone is wrong at the very first step. The change in x must preserve its low bits too.
__attribute__((noinline)) Word feedback(Word n, const unsigned* rate)
{
    Word x = 0;
    Word y = 0;
    for (Word i = 0; i < n; i += 1)
    {
        x += rate[y & 7];
        y += x - rate[0];
    }
    return y ^ (x << 16);
}

// A third total makes the squared difference matrix matter even though every load repeats after eight steps.
__attribute__((noinline)) Word cubic(Word n, const unsigned* rate)
{
    Word x = 0;
    Word y = 0;
    Word z = 0;
    for (Word i = 0; i < n; i += 1)
    {
        x += rate[i & 7];
        y += x;
        z += y;
    }
    return z;
}

// All three initial residues are reachable. Adding three appears to preserve the index but may wrap past UINT_MAX.
__attribute__((noinline)) unsigned residue(unsigned n, unsigned x, unsigned m, const unsigned* rate)
{
    for (unsigned i = 0; i < n; i += 1)
    {
        x += rate[x % m];
    }
    return x;
}

// The same remainder with room for 2^60 turns, and a total whose cost grows from one period to the next.
__attribute__((noinline)) Word leftover(Word n, Word x, Word m, const unsigned* rate)
{
    Word total = 0;
    for (Word i = 0; i < n; i += 1)
    {
        x += rate[x % m];
        total += x;
    }
    return x ^ total;
}

// A caller-supplied period, nonzero starting counter, non-integral repeats and an empty interval with m == 0.
__attribute__((noinline)) Word tiled(Word first, Word end, Word m, const unsigned* rate)
{
    Word x = 1;
    Word y = 0;
    for (Word i = first; i < end; i += 1)
    {
        x += rate[i % m];
        y += x;
    }
    return x ^ y;
}

__attribute__((noinline)) Word reverse(unsigned first, unsigned end, unsigned m, const unsigned* rate)
{
    Word total = 0;
    for (unsigned i = first; i > end; i -= 1)
    {
        total += rate[i % m];
    }
    return total;
}

// Unsigned != permits wrapping, including through the middle of an interval bearing the same residue.
__attribute__((noinline)) Word across(unsigned first, unsigned end, unsigned m, const unsigned* rate)
{
    Word total = 0;
    for (unsigned i = first; i != end; i += 1)
    {
        total += rate[i % m];
    }
    return total;
}

__attribute__((noinline)) Word linear(Word n, Word x)
{
    for (Word i = 0; i < n; i += 1)
    {
        x += i;
    }
    return x;
}

__attribute__((noinline)) Word writes(Word n, unsigned* table)
{
    Word total = 0;
    for (Word i = 0; i < n; i += 1)
    {
        total += table[i & 7]++;
    }
    return total;
}

__attribute__((noinline)) Word reads(Word n, const volatile unsigned* table)
{
    Word total = 0;
    for (Word i = 0; i < n; i += 1)
    {
        total += table[i & 7];
    }
    return total;
}

__attribute__((noinline)) Word atomic_reads(Word n, const unsigned* table)
{
    Word total = 0;
    for (Word i = 0; i < n; i += 1)
    {
        total += __atomic_load_n(table + (i & 7), __ATOMIC_RELAXED);
    }
    return total;
}

__attribute__((noinline)) Word stride(Word n, const unsigned* table)
{
    Word total = 0;
    for (Word i = 0; i < n; i += 2)
    {
        total += table[i & 7];
    }
    return total;
}

__attribute__((noinline)) Word stop(Word n, const unsigned* table)
{
    Word total = 0;
    for (Word i = 0; i < n; i += 1)
    {
        total += table[i & 7];
        if (total > 10000)
        {
            break;
        }
    }
    return total;
}

int main(void)
{
    const unsigned rate[] = { 3, 8, 2, 5, 6, 9, 0, 7 };
    const unsigned next[] = { 2, 7, 5, 1, 3, 5, 0, 4 };
    unsigned changed[] = { 3, 8, 2, 5, 6, 9, 0, 7 };
    const unsigned lengths[] = { 0, 1, 2, 7, 15, 16, 17, 127, 128, 129, 511, 4096, 65539 };
    // One orbit through all 8192 states. The search must give up on 8000 turns, since no state comes back, and finds
    // the period of the longer run only in its last windows.
    static unsigned orbit[8192];
    for (unsigned i = 0; i < 8192; i += 1)
    {
        orbit[i] = (5 * i + 3) & 8191;
    }
    printf("%lu %lu %lu\n", header(8000, orbit), header(1u << 20, orbit), descend(-4000, 4000, orbit));
    printf("%lu %u\n", leftover(0, 11, 0, NULL), residue(4096, ~3000u, 7, rate));
    printf("%lu %u\n", leftover(4096, ~9000ul, 7, rate), residue(4096, ~9000u, 5, rate));
    // From 0 to 1, where the second search window starts, down to -2 and up to 4. The window's ends differ by m, but the
    // turn between them wrapped, so the next period differs.
    const unsigned dip[] = { 1, -3u, 6 };
    printf("%u\n", residue(4096, 0, 3, dip));
    printf("%lu %lu %u\n", wave(9, -5, 8, NULL), descend(4, -15, NULL), residue(0, 11, 0, NULL));
    printf("%lu %lu\n", tiled(12, 4, 0, NULL), reverse(0, 0, 0, NULL));
    for (unsigned j = 0; j < sizeof(lengths) / sizeof(lengths[0]); j += 1)
    {
        const unsigned n = lengths[j];
        const int hi = (int)n - 13;
        printf("%lu %lu %lu %lu %lu %lu %lu\n", relative(n, ~7ul, 12, rate), wave(-13, hi, ~9ul, rate), descend(-13, hi, next),
               header(n, next), feedback(n, rate), cubic(n, rate), linear(n, ~0ul));
        printf("%u %u %u %u\n", residue(n, 0, 3, rate), residue(n, ~0u, 3, rate), residue(n, ~300u, 3, rate), residue(n, ~99u, 7, rate));
        printf("%lu %lu %lu %lu\n", tiled(71, 71ul + n, 7, rate), tiled(~0ul - n, ~0ul, 1, rate), reverse(91 + n, 91, 3, rate), across(~99u, n - 100, 3, rate));
        printf("%lu %lu\n", leftover(n, 11, 7, rate), leftover(n, 0, 5, rate));
        printf("%lu %lu %lu %lu %lu\n", reads(n, rate), atomic_reads(n, rate), stride(n, rate), stop(n, rate), writes(n, changed));
    }
    int failed = 0;
#ifdef BUSTER_TEST_LONG
    // Sum 0..n-1 modulo 2^64. The product needs a 65th bit before dividing by two.
    failed |= linear(~0ul, 0) != 0x8000000000000001ul || linear(0x8000000000000002ul, 0) != 0xc000000000000001ul;
    // No turn-by-turn run ends in time, so these results show that the jumps happened: found by the search with a second
    // difference, found by it with a remainder and its guard, and taken at once from the divisor. The constants come from
    // composing the maps of 1, 2, 4, ... turns for each residue, which looks for no period.
    const Word turns = (1ul << 60) + 12345;
    failed |= (relative(turns, ~7ul, 12, rate) != 0xa7ffffffdbb350c8ul) << 1;
    failed |= (leftover(turns, 11, 7, rate) != 0xf400000017dbf9aeul) << 2;
    failed |= (tiled(71, 71 + turns, 7, rate) != 0x68000000ee96fe80ul) << 3;
#endif
    return failed;
}
