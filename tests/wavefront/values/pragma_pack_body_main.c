// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for pragma_pack_body.c (#5430): prints every layout value and stored byte so the values suite compares wavefront
// against clang.
#include <stdio.h>

extern const unsigned long pk_layout[];
unsigned long pk_layout_count(void);
unsigned long pk_store_a(unsigned char* out);
unsigned long pk_store_outer(unsigned char* out);
unsigned long pk_store_outer2(unsigned char* out);
unsigned long pk_store_bf(unsigned char* out);
unsigned long pk_local(unsigned char* out);

static void pk_print_bytes(const char* name, unsigned long (*fn)(unsigned char*))
{
    unsigned char buf[256];
    const unsigned long r = fn(buf);
    const unsigned long n = r >= 100u ? r / 100u : r;
    printf("%s %lu:", name, r);
    for (unsigned long i = 0; i < n && i < sizeof(buf); i += 1)
    {
        printf(" %02x", buf[i]);
    }
    printf("\n");
}

int main(void)
{
    const unsigned long n = pk_layout_count();
    for (unsigned long i = 0; i < n; i += 4)
    {
        printf("layout %lu: size %lu align %lu off %lu %lu\n", i / 4, pk_layout[i], pk_layout[i + 1], pk_layout[i + 2], pk_layout[i + 3]);
    }
    pk_print_bytes("store_a", pk_store_a);
    pk_print_bytes("store_outer", pk_store_outer);
    pk_print_bytes("store_outer2", pk_store_outer2);
    pk_print_bytes("store_bf", pk_store_bf);
    pk_print_bytes("local", pk_local);
    return 0;
}
