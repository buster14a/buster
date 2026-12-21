// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every array of long_string.c, its size and an FNV-1a hash of its bytes; check.sh builds this with clang.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

void ls_globals(void);
void ls_locals(void);

void ls_report(const char* name, const void* bytes, size_t size)
{
    const unsigned char* b = bytes;
    uint64_t h = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < size; i += 1)
    {
        h = (h ^ b[i]) * UINT64_C(1099511628211);
    }
    printf("%s %zu %016llx\n", name, size, (unsigned long long)h);
}

int main(void)
{
    ls_globals();
    ls_locals();
    return 0;
}
