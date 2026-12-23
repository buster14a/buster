// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs bitfield_bounds.c's functions on structs that end where a page without access begins (#6006), so an access past a
// struct faults, and prints each value and the struct's bytes. The values suite builds this with clang.

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define BB_CASES(X) X(One) X(Two) X(Three) X(Four) X(Five) X(Six) X(Seven) X(Whole) X(Pack2) \
    X(UnionOne) X(UnionThree) X(UnionSeven) X(UnionPack2)

#define BB_DECLARE(NAME) \
    unsigned long bb_size_##NAME(void); \
    long bb_get_##NAME(const void* p); \
    long bb_set_##NAME(void* p, long v); \
    void bb_set_constant_##NAME(void* p); \
    long bb_update_##NAME(void* p, long v); \
    long bb_local_##NAME(long v);
BB_CASES(BB_DECLARE)

static void bb_show(const char* name, long value, const unsigned char* bytes, size_t size)
{
    printf("%s %ld:", name, value);
    for (size_t i = 0u; i < size; i += 1u)
    {
        printf(" %02x", bytes[i]);
    }
    printf("\n");
}

#define BB_RUN(NAME) \
    for (unsigned fill = 0u; fill < 3u; fill += 1u) \
    { \
        const size_t size = bb_size_##NAME(); \
        unsigned char* const p = end - size; \
        memset(p, (int)(fill * 0x7fu + fill / 2u), size); \
        bb_show(#NAME, bb_get_##NAME(p), p, size); \
        bb_show(#NAME, bb_set_##NAME(p, -0x123456789abcdefL), p, size); \
        bb_set_constant_##NAME(p); \
        bb_show(#NAME, bb_get_##NAME(p), p, size); \
        bb_show(#NAME, bb_update_##NAME(p, 0x1fedcba987654321L), p, size); \
        bb_show(#NAME, bb_local_##NAME(0x5555aaaa5555aaaaL), p, size); \
    }

int main(void)
{
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    unsigned char* const map = mmap(NULL, 2u * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    int result = 1;
    if (map != MAP_FAILED && mprotect(map + page, page, PROT_NONE) == 0)
    {
        unsigned char* const end = map + page;
        BB_CASES(BB_RUN)
        result = 0;
    }
    return result;
}
