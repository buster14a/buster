// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

void vm_c16_mul(const signed char*, const signed char*, signed char*);
void vm_uc16_mul(const unsigned char*, const unsigned char*, unsigned char*);
void vm_s8_mul(const short*, const short*, short*);
void vm_us8_mul(const unsigned short*, const unsigned short*, unsigned short*);
void vm_i4_mul(const int*, const int*, int*);
void vm_u4_mul(const unsigned*, const unsigned*, unsigned*);
void vm_l2_mul(const long long*, const long long*, long long*);
void vm_ul2_mul(const unsigned long long*, const unsigned long long*, unsigned long long*);
void vm_lg2_mul(const long*, const long*, long*);
void vm_s16_mul(const short*, const short*, short*);
void vm_i8_mul(const int*, const int*, int*);
void vm_u8_mul(const unsigned*, const unsigned*, unsigned*);
void vm_l4_mul(const long long*, const long long*, long long*);
void vm_i16_mul(const int*, const int*, int*);
void vm_l8_mul(const long long*, const long long*, long long*);
void vm_c32_mul(const signed char*, const signed char*, signed char*);
void vm_v2i8_mul(const int*, const int*, int*);
void vm_i4_scalar(const int*, int, int*);
void vm_s8_scalar(const short*, short, short*);
void vm_l2_scalar(const long long*, long long, long long*);
void vm_i4_compound(const int*, const int*, int*);
void vm_i4_expr(const int*, const int*, const int*, int*);

int main(void)
{
    const signed char ca[32] = {
        -11, -10, -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4,
        5, 6, 7, 8, 9, 10, 11, -11, 10, -9, 8, -7, 6, -5, 4, -3
    };
    const signed char cb[32] = {
        11, -10, 9, -8, 7, -6, 5, -4, 3, -2, 1, -11, 2, -3, 4, -5,
        6, -7, 8, -9, 10, -11, 11, 9, -8, 7, -6, 5, -4, 3, -2, 1
    };
    signed char co[32] = { 0 };
    vm_c16_mul(ca, cb, co);
    printf("c16");
    for (int i = 0; i < 16; i++)
    {
        printf(" %d", co[i]);
    }
    printf("\n");
    vm_c32_mul(ca, cb, co);
    printf("c32");
    for (int i = 0; i < 32; i++)
    {
        printf(" %d", co[i]);
    }
    printf("\n");

    const unsigned char uca[16] = { 0, 1, 2, 3, 7, 15, 16, 31, 64, 100, 127, 128, 200, 254, 255, 173 };
    const unsigned char ucb[16] = { 0, 255, 128, 7, 13, 17, 16, 8, 31, 3, 2, 255, 200, 254, 255, 19 };
    unsigned char uco[16] = { 0 };
    vm_uc16_mul(uca, ucb, uco);
    printf("uc16");
    for (int i = 0; i < 16; i++)
    {
        printf(" %u", uco[i]);
    }
    printf("\n");

    const short sa[16] = {
        -181, -120, -37, -19, -11, -7, -3, -1, 0, 1, 2, 9, 17, 73, 127, 181
    };
    const short sb[16] = {
        180, -149, 213, -11, 17, 23, 29, -31, 37, 41, 179, 211, -229, 197, 257, 163
    };
    short so[16] = { 0 };
    vm_s8_mul(sa, sb, so);
    printf("s8");
    for (int i = 0; i < 8; i++)
    {
        printf(" %d", so[i]);
    }
    printf("\n");
    vm_s16_mul(sa, sb, so);
    printf("s16");
    for (int i = 0; i < 16; i++)
    {
        printf(" %d", so[i]);
    }
    printf("\n");

    const unsigned short usa[8] = { 0, 1, 2, 255, 256, 4095, 32768, 65535 };
    const unsigned short usb[8] = { 65535, 65535, 32769, 257, 255, 17, 3, 65535 };
    unsigned short uso[8] = { 0 };
    vm_us8_mul(usa, usb, uso);
    printf("us8");
    for (int i = 0; i < 8; i++)
    {
        printf(" %u", uso[i]);
    }
    printf("\n");

    const int ia[16] = {
        -46341, -100000, -37, -19, -11, -7, -3, -1, 0, 1, 2, 9, 17, 73, 12345, 46340
    };
    const int ib[16] = {
        46340, -21474, 7919, -11, 17, 23, 29, -31, 37, 41, 46339, 211, -229, 197, 21331, 46340
    };
    int io[16] = { 0 };
    vm_i4_mul(ia, ib, io);
    printf("i4");
    for (int i = 0; i < 4; i++)
    {
        printf(" %d", io[i]);
    }
    printf("\n");
    vm_i8_mul(ia, ib, io);
    printf("i8");
    for (int i = 0; i < 8; i++)
    {
        printf(" %d", io[i]);
    }
    printf("\n");
    vm_i16_mul(ia, ib, io);
    printf("i16");
    for (int i = 0; i < 16; i++)
    {
        printf(" %d", io[i]);
    }
    printf("\n");

    const unsigned ua[8] = { 0u, 1u, 2u, 0xffffffffu, 0x80000000u, 0x12345678u, 4000000000u, 65537u };
    const unsigned ub[8] = { 37u, 0xffffffffu, 0x80000001u, 3u, 5u, 0x9abcdef1u, 7u, 65537u };
    unsigned uo[8] = { 0 };
    vm_u4_mul(ua, ub, uo);
    printf("u4");
    for (int i = 0; i < 4; i++)
    {
        printf(" %u", uo[i]);
    }
    printf("\n");
    vm_u8_mul(ua, ub, uo);
    printf("u8");
    for (int i = 0; i < 8; i++)
    {
        printf(" %u", uo[i]);
    }
    printf("\n");

    const long long la[8] = {
        -(1LL << 40), -1234567890123LL, 0LL, 1LL, 9007199254740993LL, 3000000000LL, -3000000000LL, 1LL << 50
    };
    const long long lb[8] = {
        3LL, 7000000LL, -17LL, -1LL, 3LL, 3000000000LL, 2LL, 2048LL
    };
    long long lo[8] = { 0 };
    vm_l2_mul(la, lb, lo);
    printf("l2");
    for (int i = 0; i < 2; i++)
    {
        printf(" %lld", lo[i]);
    }
    printf("\n");
    vm_l4_mul(la, lb, lo);
    printf("l4");
    for (int i = 0; i < 4; i++)
    {
        printf(" %lld", lo[i]);
    }
    printf("\n");
    vm_l8_mul(la, lb, lo);
    printf("l8");
    for (int i = 0; i < 8; i++)
    {
        printf(" %lld", lo[i]);
    }
    printf("\n");

    const long lga[2] = { -123456789LL, 987654321LL };
    const long lgb[2] = { 654321LL, -123456789LL };
    long lgo[2] = { 0 };
    vm_lg2_mul(lga, lgb, lgo);
    printf("lg2 %ld %ld\n", lgo[0], lgo[1]);

    const unsigned long long ula[8] = {
        0ULL, 1ULL, 0xffffffffffffffffULL, 0xffffffffffffffffULL,
        0x8000000000000000ULL, 0x123456789abcdef0ULL, 0xffffffffULL, 0x100000000ULL
    };
    const unsigned long long ulb[8] = {
        0xffffffffffffffffULL, 0xffffffffffffffffULL, 3ULL, 0xffffffffffffffffULL,
        2ULL, 0x10ULL, 0x10001ULL, 0xffffffffULL
    };
    unsigned long long ulo[8] = { 0 };
    vm_ul2_mul(ula, ulb, ulo);
    printf("ul2 %llu %llu\n", ulo[0], ulo[1]);

    int v2o[2] = { 0 };
    const int v2a[2] = { -46340, 46340 };
    const int v2b[2] = { 46341, -46341 };
    vm_v2i8_mul(v2a, v2b, v2o);
    printf("v2i8 %d %d\n", v2o[0], v2o[1]);

    const int sca[4] = { -100000, -17, 0, 12345 };
    int sco[20] = { 0 };
    vm_i4_scalar(sca, 97, sco);
    printf("i4scalar");
    for (int i = 0; i < 20; i++)
    {
        printf(" %d", sco[i]);
    }
    printf("\n");

    const short ssa[8] = { -181, -120, -37, -1, 0, 1, 73, 181 };
    short sso[24] = { 0 };
    vm_s8_scalar(ssa, -173, sso);
    printf("s8scalar");
    for (int i = 0; i < 24; i++)
    {
        printf(" %d", sso[i]);
    }
    printf("\n");

    const long long sl2[2] = { -9007199254740993LL, 123456789012345LL };
    long long sl2o[6] = { 0 };
    vm_l2_scalar(sl2, -19LL, sl2o);
    printf("l2scalar");
    for (int i = 0; i < 6; i++)
    {
        printf(" %lld", sl2o[i]);
    }
    printf("\n");

    int cmpo[4] = { 0 };
    vm_i4_compound(ia, ib, cmpo);
    printf("i4compound %d %d %d %d\n", cmpo[0], cmpo[1], cmpo[2], cmpo[3]);

    const int exa[4] = { -7, 9, -15, 23 };
    const int exb[4] = { 3, -4, 7, -9 };
    const int exc[4] = { 11, 5, -2, 6 };
    int exo[12] = { 0 };
    vm_i4_expr(exa, exb, exc, exo);
    printf("i4expr");
    for (int i = 0; i < 12; i++)
    {
        printf(" %d", exo[i]);
    }
    printf("\n");
    return 0;
}
