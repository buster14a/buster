// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object's bytes and every function's value of esc_range.c; check.sh builds this with clang.
#include <stdio.h>

extern char esc_hex[2], esc_oct[2], esc_pair[3], esc_u8[4], esc_zeros[3], esc_octs[7], esc_mix[8];
extern const char* esc_ptr;
extern const char* esc_cat;
extern unsigned long esc_sizes[3];
void esc_local(char* out);
const char* esc_ret(void);
unsigned long esc_sizeof_expr(void);

static void bytes(const char* name, const void* p, unsigned long n)
{
    const unsigned char* b = p;
    printf("%-10s", name);
    for (unsigned long i = 0; i < n; i += 1)
    {
        printf(" %02x", b[i]);
    }
    printf("\n");
}

#define B(x) bytes(#x, x, sizeof(x))

int main(void)
{
    B(esc_hex); B(esc_oct); B(esc_pair); B(esc_u8); B(esc_zeros); B(esc_octs); B(esc_mix);
    bytes("esc_ptr", esc_ptr, 3);
    bytes("esc_cat", esc_cat, 4);
    printf("sizes      %lu %lu %lu\n", esc_sizes[0], esc_sizes[1], esc_sizes[2]);
    char s[4];
    esc_local(s);
    bytes("local", s, 4);
    bytes("ret", esc_ret(), 4);
    printf("sizeof     %lu\n", esc_sizeof_expr());
    return 0;
}
