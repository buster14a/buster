// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values and bytes of packed_bitfield.c, giving it the end of a page followed by a PROT_NONE page, so an
// access past a field's last byte faults; the values suite builds this with clang.

#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

unsigned pb_values(long long* vals, unsigned char* bytes, unsigned char* page_end);

int main(void)
{
    const long page = sysconf(_SC_PAGESIZE);
    unsigned char* map = mmap(NULL, (size_t)(2 * page), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    int result = 1;
    if (map != MAP_FAILED && mprotect(map + page, (size_t)page, PROT_NONE) == 0)
    {
        long long vals[64];
        unsigned char bytes[256];
        const unsigned n = pb_values(vals, bytes, map + page);
        for (unsigned i = 0u; i < n; i += 1u)
        {
            printf("v %u %lld\n", i, vals[i]);
        }
        const unsigned b = (unsigned)vals[n - 1u];
        for (unsigned i = 0u; i < b; i += 1u)
        {
            printf("%02x%c", bytes[i], (i % 16u == 15u || i + 1u == b) ? '\n' : ' ');
        }
        result = 0;
    }
    return result;
}
