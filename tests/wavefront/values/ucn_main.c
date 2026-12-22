// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object's bytes and every function's value of ucn.c; the values suite builds this with clang.
#include <stdio.h>
#include <uchar.h>
#include <wchar.h>

extern char ucn_n1[3], ucn_n2[6], ucn_n3[12];
extern wchar_t ucn_w1[2], ucn_w2[3], ucn_w3[2], ucn_w4[6];
extern unsigned short ucn_u1[3];
extern char16_t ucn_u2[6], ucn_u3[8], ucn_u4[2], ucn_u5[4];
extern char32_t ucn_c1[6], ucn_c2[3];
extern char16_t ucn_rows[2][3];
extern _Thread_local char16_t ucn_tls[3];
struct ucn_s
{
    int a;
    char16_t s[4];
    char32_t t[3];
    wchar_t w[2];
    char n[4];
};
extern struct ucn_s ucn_st;
extern const char16_t* ucn_pu;
extern const char32_t* ucn_pU;
extern const wchar_t* ucn_pL;
extern const wchar_t* ucn_pcat;
extern const char* ucn_pn;
extern const char16_t* ucn_parr[3];
extern unsigned long ucn_sizes[9];
extern long ucn_folds[6];
void ucn_local_u16(char16_t* out);
void ucn_local_sized(char16_t* out);
void ucn_local_u32(char32_t* out);
void ucn_local_wide(wchar_t* out);
void ucn_local_narrow(char* out);
void ucn_local_member(char16_t* out_s, wchar_t* out_w);
void ucn_local_static(char16_t* out);
const char16_t* ucn_ptr_u16(void);
const wchar_t* ucn_ptr_cat(void);
unsigned ucn_index_u16(int i);
unsigned ucn_index_wide(void);
unsigned long ucn_sizeof_expr(void);

static void bytes(const char* name, const void* p, unsigned long n)
{
    const unsigned char* b = p;
    printf("%-12s", name);
    for (unsigned long i = 0; i < n; i += 1)
    {
        printf(" %02x", b[i]);
    }
    printf("\n");
}

#define B(x) bytes(#x, x, sizeof(x))

int main(void)
{
    B(ucn_n1); B(ucn_n2); B(ucn_n3); B(ucn_w1); B(ucn_w2); B(ucn_w3); B(ucn_w4); B(ucn_u1); B(ucn_u2); B(ucn_u3);
    B(ucn_u4); B(ucn_u5); B(ucn_c1); B(ucn_c2); B(ucn_rows); B(ucn_tls);
    bytes("ucn_st", &ucn_st, sizeof(ucn_st));
    bytes("ucn_pu", ucn_pu, 8);
    bytes("ucn_pU", ucn_pU, 12);
    bytes("ucn_pL", ucn_pL, 12);
    bytes("ucn_pcat", ucn_pcat, 16);
    bytes("ucn_pn", ucn_pn, 7);
    bytes("ucn_parr0", ucn_parr[0], 4);
    bytes("ucn_parr1", ucn_parr[1], 4);
    bytes("ucn_parr2", ucn_parr[2], 6);
    printf("aligned     %d %d %d\n", (int)((unsigned long)ucn_pU % 4u), (int)((unsigned long)ucn_pL % 4u), (int)((unsigned long)ucn_pu % 2u));
    for (int i = 0; i < 9; i += 1)
    {
        printf("size %d      %lu\n", i, ucn_sizes[i]);
    }
    for (int i = 0; i < 6; i += 1)
    {
        printf("fold %d      %ld\n", i, ucn_folds[i]);
    }
    char16_t s16[6];
    char32_t s32[5];
    wchar_t sw[4];
    char sn[7];
    ucn_local_u16(s16);
    bytes("local_u16", s16, 10);
    ucn_local_sized(s16);
    bytes("local_sized", s16, 12);
    ucn_local_u32(s32);
    bytes("local_u32", s32, 20);
    ucn_local_wide(sw);
    bytes("local_wide", sw, 16);
    ucn_local_narrow(sn);
    bytes("local_narrow", sn, 7);
    wchar_t mw[3];
    ucn_local_member(s16, mw);
    bytes("member_s", s16, 8);
    bytes("member_w", mw, 12);
    ucn_local_static(s16);
    bytes("local_static", s16, 8);
    bytes("ptr_u16", ucn_ptr_u16(), 8);
    bytes("ptr_cat", ucn_ptr_cat(), 16);
    printf("index       %x %x %x %x\n", ucn_index_u16(0), ucn_index_u16(1), ucn_index_u16(2), ucn_index_wide());
    printf("sizeof      %lu\n", ucn_sizeof_expr());
    return 0;
}
