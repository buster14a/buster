// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Defines the external functions fn_typedef_decl.c declares through function typedefs and prints its values;
// The values suite builds this with clang.
#include <stdarg.h>
#include <stdio.h>

struct ftd_pair
{
    long a;
    long b;
};

unsigned char ftd_ext_uc(int x) { return (unsigned char)(x + 1); }
unsigned char ftd_ext_uc2(int x) { return (unsigned char)(x + 3); }
int ftd_ext_a(int x) { return x + 1; }
int ftd_ext_b(int x) { return x + 2; }
double ftd_ext_dbl(double d, int i) { return d * i; }
int ftd_ext_narrow(signed char c, unsigned short s) { return c + s; }
struct ftd_pair ftd_ext_pair(long a, long b) { struct ftd_pair r = { a, b }; return r; }
int ftd_ext_var(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += va_arg(ap, int);
    }
    va_end(ap);
    return s;
}
int ftd_ext_old(int x) { return x * 2; }
int ftd_ext_void(void) { return 7; }
long ftd_ext_td(long* p, long k) { return *p * k; }
float ftd_ext_flt(float f) { return f * 4.0f; }
_Bool ftd_ext_bool(int x) { return x != 0; }
int ftd_ext_attr(int x) { return x + 4; }
int ftd_ext_label(int x) { return x - 5; }
int ftd_ext_blk(int x) { return x * 5; }
int ftd_ext_shadow(int x) { return x * 7; }
int ftd_ext_blk2(int x) { return x + 8; }
short ftd_ext_short(short x) { return (short)(x * 2); }
double ftd_ext_alias(double d, int i) { return d * i; }
int ftd_ext_balias(int x) { return x + 1; }
int ftd_ext_par(short x) { return x; }
int ftd_ext_al(int x) { return x * 3; }
int ftd_ext_bp(unsigned char x) { return x; }

int ftd_file(void);
int ftd_sig(void);
int ftd_misc(void);
int ftd_static(void);
int ftd_block(void);
int ftd_hide(void);
int ftd_member(void);
int ftd_shadow_param(void);
int ftd_shadow_block_param(void);
int ftd_addr(void);

int main(void)
{
    printf("file %d sig %d misc %d\n", ftd_file(), ftd_sig(), ftd_misc());
    printf("static %d block %d hide %d addr %d\n", ftd_static(), ftd_block(), ftd_hide(), ftd_addr());
    printf("member %d shadow %d %d\n", ftd_member(), ftd_shadow_param(), ftd_shadow_block_param());
    return 0;
}
