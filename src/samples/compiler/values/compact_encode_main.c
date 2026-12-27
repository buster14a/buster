// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for compact_encode.c (#5239): prints every result so the values suite compares wavefront against clang.

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct CeWide
{
    uint8_t pad0[120];
    int64_t at_120;
    int32_t at_128;
    int16_t at_132;
    uint16_t at_134;
    int8_t at_136;
    uint8_t at_137;
    uint8_t pad1[126];
    int64_t at_264;
} CeWide;

extern int32_t ce_glob32;
extern int64_t ce_glob64;

int64_t ce_disp_bounds(uint8_t* mid, CeWide* w);
int64_t ce_r13_r12_bases(int64_t* p0, int64_t* p1, int64_t* p2, int64_t* p3, int64_t* p4);
int64_t ce_imm8_alu(int32_t a, int64_t b);
uint32_t ce_cmp_zero_ccs(int32_t s32, uint32_t u32, int64_t s64, uint64_t u64);
uint64_t ce_mov_imm_forms(uint64_t dirty, int sel);
uint64_t ce_byte_regs_rex40(int32_t a, int32_t b, int32_t c, int32_t d, int32_t e, int32_t f, uint8_t* out);
int64_t ce_rip_relocs(int32_t x, int64_t y);
int64_t ce_flushed_large_frame(int64_t seed);

int64_t ce_ext_mix(int64_t a, int64_t b)
{
    return (a * 1315423911LL) ^ (b + 0x9E3779B97F4A7C15ULL);
}

int64_t ce_ext_mix8(int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7)
{
    return ce_ext_mix(a0 + a2 * 3 + a4 * 5 + a6 * 7, a1 + a3 * 11 + a5 * 13 + a7 * 17);
}

int main(void)
{
    uint8_t buf[1024];
    CeWide w;
    memset(buf, 0x5A, sizeof(buf));
    memset(&w, 0x3C, sizeof(w));
    printf("disp_bounds %lld\n", (long long)ce_disp_bounds(buf + 512, &w));
    printf("disp_buf %02x %02x %02x %02x %02x %02x %02x %02x\n",
           buf[512], buf[511], buf[512 - 128], buf[512 - 129],
           buf[512 + 127], buf[512 + 128], buf[512 - 260], buf[512 + 260]);

    int64_t a0[40];
    int64_t a1[40];
    int64_t a2[40];
    int64_t a3[40];
    int64_t a4[40];
    for (int i = 0; i < 40; i += 1)
    {
        a0[i] = 100 + i * 3;
        a1[i] = -200 + i * 5;
        a2[i] = 300 + i * 7;
        a3[i] = -400 + i * 11;
        a4[i] = 500 + i * 13;
    }
    printf("r13_r12 %lld\n", (long long)ce_r13_r12_bases(a0, a1, a2, a3, a4));
    printf("r13_r12_mut %lld %lld %lld %lld\n", (long long)a1[0], (long long)a1[16], (long long)a4[0], (long long)a4[16]);

    static const int32_t i32s[] = { INT32_MIN, -129, -128, -1, 0, 1, 127, 128, 256, INT32_MAX };
    static const int64_t i64s[] = { INT64_MIN, -129, -128, -1, 0, 1, 127, 128, 256, INT64_MAX };
    for (int i = 0; i < 10; i += 1)
    {
        printf("imm8 %d %lld\n", i, (long long)ce_imm8_alu(i32s[i], i64s[i]));
    }

    static const uint32_t u32s[] = { 0u, 1u, 127u, 128u, 0x7fffffffu, 0x80000000u, 0xffffffffu };
    static const uint64_t u64s[] = { 0ULL, 1ULL, 127ULL, 128ULL, 0x7fffffffffffffffULL, 0x8000000000000000ULL, 0xffffffffffffffffULL };
    for (int i = 0; i < 7; i += 1)
    {
        printf("cmp0 %d %06x\n", i, ce_cmp_zero_ccs((int32_t)u32s[i], u32s[i], (int64_t)u64s[i], u64s[i]));
    }

    for (int sel = 0; sel <= 10; sel += 1)
    {
        printf("mov_imm %d %016llx\n", sel, (unsigned long long)ce_mov_imm_forms(0xDEADBEEFCAFEBABEULL, sel));
    }

    uint8_t bout[8];
    memset(bout, 0, sizeof(bout));
    uint64_t bret = ce_byte_regs_rex40(0x1234, 0x5678, 0x9ABC, 0xDEF0, 0x2468, 0x1357, bout);
    printf("byte_rex40 %016llx %02x %02x %02x %02x %02x %02x %02x %02x\n",
           (unsigned long long)bret,
           bout[0], bout[1], bout[2], bout[3], bout[4], bout[5], bout[6], bout[7]);

    printf("rip0 %lld %d %lld\n", (long long)ce_rip_relocs(19, 0x1000200030004000LL), ce_glob32, (long long)ce_glob64);
    printf("rip1 %lld %d %lld\n", (long long)ce_rip_relocs(-43, -987654321LL), ce_glob32, (long long)ce_glob64);

    printf("flushed %lld %lld\n",
           (long long)ce_flushed_large_frame(12345LL),
           (long long)ce_flushed_large_frame(-987654321LL));
    return 0;
}
