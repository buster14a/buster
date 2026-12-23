// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Maps the pages that const_ptr.c accesses and prints its values; the values suite builds this with clang.
#define _GNU_SOURCE
#include <stdio.h>
#include <sys/mman.h>

void cp_run(int n, long v);

void cp_report(const char* text, long value)
{
    printf("%s = %ld\n", text, value);
}

int main(void)
{
    static const unsigned long pages[] = {0x10000000, 0x90000000, 0x123400000000};
    int result = 0;
    for (unsigned i = 0; i < sizeof pages / sizeof pages[0]; i += 1)
    {
        void* const want = (void*)pages[i];
        void* const page = mmap(want, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (page != want)
        {
            printf("no page at %p\n", want);
            result = 1;
        }
    }
    if (result == 0)
    {
        cp_run(3, 6);
    }
    return result;
}
