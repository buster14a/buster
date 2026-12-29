// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for init_walk.c (#6114): prints the bytes of each case's two objects, then the sizes.

#include <stdint.h>
#include <stdio.h>

uint32_t iw_count(void);
uint32_t iw_bytes(uint32_t index, uint8_t* out);
uint32_t iw_sizes(uint64_t* out);
uint32_t iw_histories(uint64_t* out);
uint32_t iw_inner(uint64_t* out, int32_t v);
int32_t iw_mixed(int32_t n);
uint32_t iw_replaced(uint64_t* out, int32_t v);
uint32_t iw_whole(uint64_t* out, int32_t v);
uint32_t iw_ranged_calls(uint64_t* out);
uint32_t iw_ranged_text(uint64_t* out);
uint32_t iw_alike(uint64_t* out);

int main(void)
{
    uint8_t bytes[512];
    uint64_t sizes[16];
    uint64_t alike_values[52];
    for (uint32_t i = 0u; i < iw_count(); i += 1u)
    {
        const uint32_t size = iw_bytes(i, bytes);
        printf("case %u:", i + 1u);
        for (uint32_t b = 0u; b < 2u * size; b += 1u)
        {
            printf("%s%02x", b == size ? " | " : " ", bytes[b]);
        }
        printf("\n");
    }
    const uint32_t count = iw_sizes(sizes);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        printf("size %u: %llu\n", i, (unsigned long long)sizes[i]);
    }
    const uint32_t histories = iw_histories(sizes);
    for (uint32_t i = 0u; i < histories; i += 1u)
    {
        printf("history %u: %llx\n", i, (unsigned long long)sizes[i]);
    }
    const uint32_t inner = iw_inner(sizes, 7);
    for (uint32_t i = 0u; i < inner; i += 1u)
    {
        printf("inner %u: %llu\n", i, (unsigned long long)sizes[i]);
    }
    for (int32_t n = 2; n < 7; n += 1)
    {
        printf("mixed %d: %d\n", n, iw_mixed(n));
    }
    const uint32_t replaced = iw_replaced(sizes, 5);
    for (uint32_t i = 0u; i < replaced; i += 1u)
    {
        printf("replaced %u: %llu\n", i, (unsigned long long)sizes[i]);
    }
    const uint32_t whole = iw_whole(sizes, 7);
    for (uint32_t i = 0u; i < whole; i += 1u)
    {
        printf("whole %u: %llu\n", i, (unsigned long long)sizes[i]);
    }
    const uint32_t calls = iw_ranged_calls(sizes);
    for (uint32_t i = 0u; i < calls; i += 1u)
    {
        printf("ranged calls %u: %llu\n", i, (unsigned long long)sizes[i]);
    }
    const uint32_t texts = iw_ranged_text(sizes);
    for (uint32_t i = 0u; i < texts; i += 1u)
    {
        printf("ranged text %u: %llu\n", i, (unsigned long long)sizes[i]);
    }
    const uint32_t alike = iw_alike(alike_values);
    for (uint32_t i = 0u; i < alike; i += 1u)
    {
        printf("alike %u: %llu\n", i, (unsigned long long)alike_values[i]);
    }
    return 0;
}
