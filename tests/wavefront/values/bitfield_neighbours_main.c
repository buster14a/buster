// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs bitfield_neighbours.c's functions on structs whose bit-field `f` has a run that begins where a page without access
// ends, and on ones whose run ends where another begins (#6255), so that an access of a neighbour faults. Prints each value
// and the bytes. The values suite builds this with clang.

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

// Each struct, and the bytes at which the run begins and at which the next member does.
#define BN_CASES(X) \
    X(Both, 1, 2) \
    X(Behind, 0, 2) \
    X(Three, 1, 4) \
    X(FirstPart, 1, 4) \
    X(LastPart, 1, 6) \
    X(Padding, 1, 8) \
    X(Five, 1, 6) \
    X(Six, 2, 8) \
    X(Seven, 1, 8) \
    X(Short, 1, 2) \
    X(ZeroWidth, 1, 2) \
    X(Flexible, 0, 1) \
    X(Anonymous, 1, 2) \
    X(Inner, 5, 7) \
    X(Unnamed, 1, 3) \
    X(Mixed, 1, 3) \
    X(Union, 4, 8) \
    X(Pack4, 1, 2) \
    X(Unit, 4, 8)

#define BN_DECLARE(NAME, BEGIN, END) \
    unsigned long bn_size_##NAME(void); \
    long bn_get_##NAME(const void* p); \
    long bn_set_##NAME(void* p, long v); \
    void bn_set_constant_##NAME(void* p); \
    long bn_update_##NAME(void* p, long v); \
    int bn_is_set_##NAME(const void* p);
BN_CASES(BN_DECLARE)

extern const unsigned char bn_both[], bn_short[], bn_seven[], bn_packed[], bn_ninth[];
extern const unsigned long bn_counts[5];
long bn_local(long v);

static void bn_show(const char* name, long value, const unsigned char* bytes, size_t size)
{
    printf("%s %ld:", name, value);
    for (size_t i = 0u; i < size; i += 1u)
    {
        printf(" %02x", bytes[i]);
    }
    printf("\n");
}

// All that the functions do to P's field, with the bytes from BEGIN to END.
#define BN_RUN(NAME, P, BEGIN, END) \
    { \
        unsigned char* const p = (P); \
        const unsigned char* const from = p + (BEGIN); \
        const size_t size = (END) - (BEGIN); \
        bn_show(#NAME, bn_get_##NAME(p), from, size); \
        bn_show(#NAME, bn_set_##NAME(p, -0x123456789abcdefL), from, size); \
        bn_set_constant_##NAME(p); \
        bn_show(#NAME, bn_get_##NAME(p), from, size); \
        bn_show(#NAME, bn_update_##NAME(p, 0x1fedcba987654321L), from, size); \
        bn_set_##NAME(p, 1L << 35); \
        bn_show(#NAME, bn_is_set_##NAME(p), from, size); \
    }

#define BN_CASE(NAME, BEGIN, END) \
    for (unsigned fill = 0u; fill < 3u; fill += 1u) \
    { \
        memset(open, (int)(fill * 0x7fu + fill / 2u), page); \
        BN_RUN(NAME, open + 64u, 0u, bn_size_##NAME()) \
        BN_RUN(NAME, open - (BEGIN), (BEGIN), (END)) \
        BN_RUN(NAME, open + page - (END), (BEGIN), (END)) \
    }

int main(void)
{
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    unsigned char* const map = mmap(NULL, 3u * page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    int result = 1;
    setvbuf(stdout, NULL, _IOLBF, 0u); // after a fault, the last line says where
    if (map != MAP_FAILED && mprotect(map + page, page, PROT_READ | PROT_WRITE) == 0)
    {
        unsigned char* const open = map + page;
        BN_CASES(BN_CASE)
        bn_show("both", (long)bn_counts[0], bn_both, bn_counts[0] * 4u);
        bn_show("short", (long)bn_counts[1], bn_short, bn_counts[1] * 2u);
        bn_show("seven", (long)bn_counts[2], bn_seven, bn_counts[2] * 8u);
        bn_show("packed", (long)bn_counts[3], bn_packed, bn_counts[3] * 3u);
        bn_show("ninth", (long)bn_counts[4], bn_ninth, bn_counts[4] * 9u);
        printf("local %ld %ld\n", bn_local(0x1234567), bn_local(-0x7654321));
        result = 0;
    }
    return result;
}
