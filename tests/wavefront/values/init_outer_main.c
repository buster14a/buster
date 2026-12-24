// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for init_outer.c (#6254): prints what each element ends with.

#include <stdint.h>
#include <stdio.h>

uint32_t io_static(uint32_t which, int32_t* out);
uint32_t io_auto_pointers(int32_t* out);
uint32_t io_auto_pairs(int32_t* out);
uint32_t io_auto_unions(uint32_t which, int32_t* out);
uint32_t io_auto_change(int32_t* out);

static void io_print(const char* name, uint32_t which, const int32_t* values, uint32_t count)
{
    printf("%s %u:", name, which);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        printf(" %d", values[i]);
    }
    printf("\n");
}

int main(void)
{
    int32_t out[512];
    for (uint32_t i = 0u; i < 13u; i += 1u)
    {
        io_print("static", i, out, io_static(i, out));
    }
    io_print("auto pointers", 0u, out, io_auto_pointers(out));
    io_print("auto pairs", 0u, out, io_auto_pairs(out));
    io_print("auto unions", 0u, out, io_auto_unions(0u, out));
    io_print("auto unions", 1u, out, io_auto_unions(1u, out));
    io_print("auto unions", 2u, out, io_auto_change(out));
    return 0;
}
