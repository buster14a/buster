// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of high_fn_arg.c, giving it two functions above 4 GiB; the values suite builds this with clang.

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

unsigned hf_values(int* out, int (*high)(int), int (*high_long)(long), int x);

int main(void)
{
    // lea eax, [rdi + 1000]; ret, and mov rax, rdi; shr rax, 38; add eax, edi; ret
    static const unsigned char code[] = { 0x8d, 0x87, 0xe8, 0x03, 0x00, 0x00, 0xc3, 0x90, 0x48, 0x89, 0xf8, 0x48, 0xc1, 0xe8, 0x26, 0x01, 0xf8, 0xc3 };
    unsigned char* const map = mmap((void*)(uintptr_t)(UINT64_C(0x5a5) << 32), sizeof(code), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    int result = 1;
    if (map != MAP_FAILED && (uintptr_t)map >> 32 != 0u)
    {
        int out[64];
        memcpy(map, code, sizeof(code));
        if (mprotect(map, sizeof(code), PROT_READ | PROT_EXEC) == 0)
        {
            const unsigned n = hf_values(out, (int (*)(int))(uintptr_t)map, (int (*)(long))(uintptr_t)(map + 8), 7);
            for (unsigned i = 0u; i < n; i += 1u)
            {
                printf("%u %d\n", i, out[i]);
            }
            result = 0;
        }
    }
    return result;
}
