// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the outputs of elementwise_minmax.c for comparison against clang (#6854).
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

extern short ew_const_s;
extern unsigned char ew_const_uc;
extern __int128 ew_const_i128;
extern unsigned __int128 ew_const_u128;
extern int16_t ew_const_v8s[8];
extern uint8_t ew_const_v16uc[16];
extern uint64_t ew_const_v1i128[2];
extern int16_t ew_const_nested[8];

extern void ew_run_emmintrin(int16_t out_min16[8], int16_t out_max16[8], uint8_t out_min8[16], uint8_t out_max8[16]);
extern void ew_run_scalars(int64_t out[32], uint64_t out128[28]);
extern size_t ew_run_vectors(uint8_t* out);
extern void ew_run_eval_and_switch(int out[8]);

static void dump_hex(const char* tag, const void* p, size_t n)
{
    const uint8_t* b = (const uint8_t*)p;
    printf("%s:", tag);
    for (size_t i = 0u; i < n; i += 1u)
    {
        printf("%02x", (unsigned)b[i]);
    }
    printf("\n");
}

int main(void)
{
    int16_t min16[8], max16[8];
    uint8_t min8[16], max8[16];
    ew_run_emmintrin(min16, max16, min8, max8);
    printf("min16:");
    for (int i = 0; i < 8; i += 1)
    {
        printf(" %d", (int)min16[i]);
    }
    printf("\nmax16:");
    for (int i = 0; i < 8; i += 1)
    {
        printf(" %d", (int)max16[i]);
    }
    printf("\nmin8:");
    for (int i = 0; i < 16; i += 1)
    {
        printf(" %u", (unsigned)min8[i]);
    }
    printf("\nmax8:");
    for (int i = 0; i < 16; i += 1)
    {
        printf(" %u", (unsigned)max8[i]);
    }
    printf("\n");

    int64_t sc[32];
    uint64_t sc128[28];
    ew_run_scalars(sc, sc128);
    printf("sc:");
    for (int i = 0; i < 32; i += 1)
    {
        printf(" %lld", (long long)sc[i]);
    }
    printf("\nsc128:");
    for (int i = 0; i < 28; i += 1)
    {
        printf(" %016llx", (unsigned long long)sc128[i]);
    }
    printf("\n");

    uint8_t vec_buf[1536];
    size_t n = ew_run_vectors(vec_buf);
    printf("vec_len:%zu\n", n);
    dump_hex("vecs", vec_buf, n);

    int ev[8];
    ew_run_eval_and_switch(ev);
    printf("ev:%d %d %d %d %d %d %d %d\n", ev[0], ev[1], ev[2], ev[3], ev[4], ev[5], ev[6], ev[7]);

    printf("const_sc:%d %u\n", (int)ew_const_s, (unsigned)ew_const_uc);
    dump_hex("const_i128", &ew_const_i128, sizeof(ew_const_i128));
    dump_hex("const_u128", &ew_const_u128, sizeof(ew_const_u128));
    dump_hex("const_v8s", ew_const_v8s, sizeof(ew_const_v8s));
    dump_hex("const_v16uc", ew_const_v16uc, sizeof(ew_const_v16uc));
    dump_hex("const_v1i128", ew_const_v1i128, sizeof(ew_const_v1i128));
    dump_hex("const_nested", ew_const_nested, sizeof(ew_const_nested));
    return 0;
}
