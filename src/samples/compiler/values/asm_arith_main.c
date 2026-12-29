// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Driver for asm_arith.c (#6801); prints every computed value and flag bit for comparison with clang.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct AaFlags AaFlags;
struct AaFlags
{
    unsigned o;
    unsigned no;
    unsigned c;
    unsigned b;
    unsigned nae;
    unsigned nc;
    unsigned ae;
    unsigned nb;
    unsigned z;
    unsigned e;
    unsigned nz;
    unsigned ne;
    unsigned be;
    unsigned na;
    unsigned a;
    unsigned nbe;
    unsigned s;
    unsigned ns;
    unsigned p;
    unsigned np;
    unsigned l;
    unsigned nge;
    unsigned ge;
    unsigned nl;
    unsigned le;
    unsigned ng;
    unsigned g;
    unsigned nle;
};

typedef struct AaBits AaBits;
struct AaBits
{
    unsigned f0 : 1;
    unsigned f1 : 3;
    int f2 : 4;
};

extern int aa_eval_log[32];
extern int aa_eval_count;
extern unsigned aa_repro_addl(unsigned a, unsigned b);
extern unsigned aa_basic_ops32(unsigned a, unsigned b, int which);
extern uint64_t aa_basic_ops64(uint64_t a, uint64_t b, int which);
extern int32_t aa_signed_add32(int32_t a, int32_t b);
extern int64_t aa_signed_sub64(int64_t a, int64_t b);
extern ptrdiff_t aa_ptr_step(const char* base, uint64_t off);
extern uint64_t aa_constraints(uint32_t a32, uint32_t b32, uint64_t a64, uint64_t b64, uint64_t* out);
extern void aa_widths_and_self(int32_t neg32, uint64_t hi64, uint64_t rhs64, uint64_t* out);
extern void aa_immediates(uint32_t a32, uint64_t a64, uint32_t rt32, uint64_t rt64, uint64_t* out);
extern uint32_t aa_all_flags32(uint32_t a, uint32_t b, int is_sub, AaFlags* f);
extern uint64_t aa_all_flags64(uint64_t a, uint64_t b, int is_sub, AaFlags* f);
extern uint64_t aa_flag_shapes(uint32_t a, uint32_t b, AaBits* bits);
extern uint64_t aa_live_and_pressure(uint32_t a, uint32_t b);
extern uint64_t aa_storage_and_spellings(uint32_t x, uint64_t y);

static uint32_t pack_flags(const AaFlags* f)
{
    uint32_t m = 0u;
    const unsigned* p = &f->o;
    for (unsigned i = 0u; i < 28u; i += 1u)
    {
        m |= (p[i] & 1u) << i;
    }
    return m;
}

int main(void)
{
    printf("repro %08x %08x %08x\n", aa_repro_addl(1u, 2u), aa_repro_addl(0xffffffffu, 5u), aa_repro_addl(0x7fffffffu, 1u));

    const uint32_t pairs32[][2] = {
        { 0u, 0u },
        { 0u, 1u },
        { 1u, 0u },
        { 1u, 1u },
        { 1u, 2u },
        { 0x7fffffffu, 1u },
        { 0x80000000u, 1u },
        { 0x80000000u, 0x80000000u },
        { 0xffffffffu, 1u },
        { 0xffffffffu, 0xffffffffu },
        { 0x100u, 0x01u },
        { 0x100u, 0x03u },
        { 0x12345678u, 0x87654321u },
    };
    const size_t n32 = sizeof(pairs32) / sizeof(pairs32[0]);
    for (int w = 0; w < 6; w += 1)
    {
        printf("ops32[%d]", w);
        for (size_t i = 0u; i < n32; i += 1u)
        {
            printf(" %08x", aa_basic_ops32(pairs32[i][0], pairs32[i][1], w));
        }
        printf("\n");
    }

    const uint64_t pairs64[][2] = {
        { 0ULL, 0ULL },
        { 0ULL, 1ULL },
        { 1ULL, 2ULL },
        { 0x7fffffffffffffffULL, 1ULL },
        { 0x8000000000000000ULL, 1ULL },
        { 0x8000000000000000ULL, 0x8000000000000000ULL },
        { 0xffffffffffffffffULL, 1ULL },
        { 0xffffffffffffffffULL, 0xffffffffffffffffULL },
        { 0x0100000000000100ULL, 0x01ULL },
        { 0x0100000000000100ULL, 0x03ULL },
        { 0x1122334455667788ULL, 0x8877665544332211ULL },
    };
    const size_t n64 = sizeof(pairs64) / sizeof(pairs64[0]);
    for (int w = 0; w < 6; w += 1)
    {
        printf("ops64[%d]", w);
        for (size_t i = 0u; i < n64; i += 1u)
        {
            printf(" %016llx", (unsigned long long)aa_basic_ops64(pairs64[i][0], pairs64[i][1], w));
        }
        printf("\n");
    }

    char buf[64] = { 0 };
    printf("signed %d %lld ptr %td\n", aa_signed_add32(2147483647, 1),
           (long long)aa_signed_sub64(-9223372036854775807LL - 1LL, 1LL), aa_ptr_step(buf, 17u));

    uint64_t out[16] = { 0 };
    uint64_t live = aa_constraints(0xfedcba98u, 0x13579bdfu, 0xf0e1d2c3b4a59687ULL, 0x0123456789abcdefULL, out);
    printf("constraints %016llx", (unsigned long long)live);
    for (int i = 0; i < 12; i += 1)
    {
        printf(" %016llx", (unsigned long long)out[i]);
    }
    printf("\n");

    aa_widths_and_self(-1, 0xdeadbeef80000001ULL, 0x0000000100000005ULL, out);
    printf("widths");
    for (int i = 0; i < 12; i += 1)
    {
        printf(" %016llx", (unsigned long long)out[i]);
    }
    printf("\n");

    aa_eval_count = 0;
    aa_immediates(0x12345678u, 0x0000000500000001ULL, 0x00abcdefu, 0x0000000200000003ULL, out);
    printf("imms %016llx %016llx %016llx %016llx %016llx\n", (unsigned long long)out[0], (unsigned long long)out[1],
           (unsigned long long)out[2], (unsigned long long)out[3], (unsigned long long)out[4]);

    for (int sub = 0; sub <= 1; sub += 1)
    {
        printf("flags32[%d]", sub);
        for (size_t i = 0u; i < n32; i += 1u)
        {
            AaFlags f = { 0 };
            uint32_t r = aa_all_flags32(pairs32[i][0], pairs32[i][1], sub, &f);
            printf(" %08x:%08x", r, pack_flags(&f));
        }
        printf("\n");
    }
    for (int sub = 0; sub <= 1; sub += 1)
    {
        printf("flags64[%d]", sub);
        for (size_t i = 0u; i < n64; i += 1u)
        {
            AaFlags f = { 0 };
            uint64_t r = aa_all_flags64(pairs64[i][0], pairs64[i][1], sub, &f);
            printf(" %016llx:%08x", (unsigned long long)r, pack_flags(&f));
        }
        printf("\n");
    }

    AaBits bits = { 0 };
    uint64_t fs0 = aa_flag_shapes(0x7fffffffu, 1u, &bits);
    printf("fshapes0 %016llx %u %u %d\n", (unsigned long long)fs0, bits.f0, bits.f1, bits.f2);
    uint64_t fs1 = aa_flag_shapes(0x80000000u, 0x80000000u, &bits);
    printf("fshapes1 %016llx %u %u %d\n", (unsigned long long)fs1, bits.f0, bits.f1, bits.f2);

    printf("live %016llx %016llx\n", (unsigned long long)aa_live_and_pressure(0x11223344u, 0x55667788u),
           (unsigned long long)aa_live_and_pressure(0xffffffffu, 0x80000001u));

    uint64_t st = aa_storage_and_spellings(0x80000005u, 0x0000000100000007ULL);
    printf("storage %016llx evals=%d", (unsigned long long)st, aa_eval_count);
    for (int i = 0; i < aa_eval_count; i += 1)
    {
        printf(" %d", aa_eval_log[i]);
    }
    printf("\n");
    return 0;
}
