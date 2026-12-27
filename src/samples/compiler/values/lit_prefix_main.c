// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function and array of lit_prefix.c; the values suite builds this with clang.
#include <stdio.h>
#include <string.h>
#include <uchar.h>
#include <wchar.h>
#define S(n) long lp_s##n(void);
#define C(n) int lp_c##n(long);
S(0) S(1) S(2) S(3) S(4) S(5) S(6) S(7) S(8) S(9) S(10) S(11)
C(0) C(1) C(2) C(3) C(4) C(5) C(6) C(7) C(8) C(9)
extern const wchar_t lp_w0[3], lp_w4[1], lp_w5[3];
extern const char16_t lp_w1[3], lp_w6[2], lp_w7[3];
extern const char32_t lp_w2[3], lp_w8[3], lp_w9[3];
extern const char lp_w3[3], lp_w10[4], lp_w11[3];
const wchar_t* lp_p0(void);
const char16_t* lp_p1(void);
const char32_t* lp_p2(void);
const char* lp_p3(void);
long lp_k0(void);
long lp_k1(void);
long lp_k2(void);
long lp_k3(void);

static void bytes(const char* name, const void* p, size_t n)
{
    const unsigned char* b = p;
    printf("%s:", name);
    for (size_t i = 0; i < n; i += 1)
    {
        printf(" %02x", b[i]);
    }
    printf("\n");
}

int main(void)
{
    long (*const s[])(void) = { lp_s0, lp_s1, lp_s2, lp_s3, lp_s4, lp_s5, lp_s6, lp_s7, lp_s8, lp_s9, lp_s10, lp_s11 };
    int (*const c[])(long) = { lp_c0, lp_c1, lp_c2, lp_c3, lp_c4, lp_c5, lp_c6, lp_c7, lp_c8, lp_c9 };
    for (size_t i = 0; i < sizeof(s) / sizeof(s[0]); i += 1)
    {
        printf("lp_s%zu %ld\n", i, s[i]());
    }
    for (size_t i = 0; i < sizeof(c) / sizeof(c[0]); i += 1)
    {
        printf("lp_c%zu", i);
        for (long v = 0; v <= 100; v += 1)
        {
            const int r = c[i](v);
            if (r != 0)
            {
                printf(" %ld:%d", v, r);
            }
        }
        printf("\n");
    }
    bytes("lp_w0", lp_w0, sizeof(lp_w0));
    bytes("lp_w1", lp_w1, sizeof(lp_w1));
    bytes("lp_w2", lp_w2, sizeof(lp_w2));
    bytes("lp_w3", lp_w3, sizeof(lp_w3));
    bytes("lp_w5", lp_w5, sizeof(lp_w5));
    bytes("lp_w7", lp_w7, sizeof(lp_w7));
    bytes("lp_w9", lp_w9, sizeof(lp_w9));
    bytes("lp_w11", lp_w11, sizeof(lp_w11));
    bytes("lp_p0", lp_p0(), 3 * sizeof(wchar_t));
    bytes("lp_p1", lp_p1(), 3 * sizeof(char16_t));
    bytes("lp_p2", lp_p2(), 3 * sizeof(char32_t));
    bytes("lp_p3", lp_p3(), 3);
    printf("lp_k %ld %ld %ld %ld\n", lp_k0(), lp_k1(), lp_k2(), lp_k3());
    return 0;
}
