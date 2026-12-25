// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the types that builtin_types.c finds, and what its shuffles give.
#include "builtin_types.h"
#include <stdio.h>

extern const BtTyped bt_typed[];
extern int bt_evaluated;
extern long long bt_deduced(int x, const int* p);
extern void bt_shuffles(const void* a, const void* b, char* out);
extern void bt_odd_shuffles(const void* a, const void* b, char* out);

int main(void)
{
    for (const BtTyped* t = bt_typed; t->text != 0; t += 1)
    {
        printf("%s %d %lu %lu %lu\n", t->text, t->kind, t->size, t->three, t->alignment);
    }
    printf("%d\n", bt_evaluated);
    _Alignas(64) char a[64];
    _Alignas(64) char b[64];
    _Alignas(64) char out[384] = { 0 };
    for (int i = 0; i < 64; i += 1)
    {
        a[i] = (char)(i * 7 + 3);
        b[i] = (char)(i * 13 + 101);
    }
    for (int k = 0; k < 3; k += 1)
    {
        printf("%llx\n", (unsigned long long)bt_deduced(k + 1, (const int*)(const void*)(a + 16 * k)));
    }
    bt_shuffles(a, b, out);
    bt_odd_shuffles(a, b, out);
    for (int i = 0; i < 384; i += 1)
    {
        printf("%02x%s", (unsigned char)out[i], i % 64 == 63 ? "\n" : "");
    }
    return 0;
}
