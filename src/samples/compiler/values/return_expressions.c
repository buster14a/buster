// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Return conversions (#5556), assignment values used as operands (#5552), and compound / and % usual
// arithmetic conversions (#5587): a return converts its operand to the function's return type, an
// assignment yields its converted value even when the right operand uses scratch registers, and
// `lhs /= rhs` / `lhs %= rhs` convert both operands to their common integer type before dividing.

unsigned char re_ret_uc_const(void) { return 0x1234; }
unsigned char re_ret_uc_int(int v) { return v; }
signed char re_ret_sc_const(void) { return 0x1ff; }
signed char re_ret_sc_int(int v) { return v; }
unsigned short re_ret_us_const(void) { return -1; }
unsigned short re_ret_us_long(long v) { return v; }
short re_ret_s_const(void) { return 0x18000; }
short re_ret_s_int(int v) { return v; }
int re_ret_int_long(long v) { return v; }
unsigned int re_ret_uint_long(long v) { return v; }
unsigned char re_ret_uc_plus_one(void) { return re_ret_uc_const() + 1; }
int re_ret_uc_as_int(void) { return re_ret_uc_const(); }

static int re_global_value = 123;
static int re_global_x;
static int *re_global_ptr;

static int re_bump(void) { return 7; }
static int *re_null_ptr(void) { return 0; }
static int re_array[4] = { 10, 20, 30, 40 };
static int *re_array_ptr(void) { return re_array; }
static int re_index = 2;

int re_assign_global_add(void)
{
    re_global_x = 0;
    return (re_global_x = re_bump()) + re_global_value;
}

int re_assign_local_add(void)
{
    int x;
    int *px = &x;
    *px = 0;
    return (x = re_bump()) + re_global_value;
}

int re_assign_ptr_global_eq(void)
{
    re_global_ptr = &re_global_value;
    return (re_global_ptr = re_null_ptr()) == &re_global_value;
}

int re_assign_ptr_local_eq(void)
{
    int *p;
    int **pp = &p;
    *pp = &re_global_value;
    return (p = re_null_ptr()) == &re_global_value;
}

int re_assign_ptr_local_add(void)
{
    int *p;
    int **pp = &p;
    *pp = re_array;
    return ((p = re_array_ptr()) + re_index) == &re_array[2];
}

unsigned char re_div_uc_neg(void) { unsigned char x = 50; x /= -5; return x; }
unsigned char re_mod_uc_neg(void) { unsigned char x = 53; x %= -5; return x; }
unsigned char re_div_uc_var(unsigned char x, int d) { x /= d; return x; }
unsigned char re_mod_uc_var(unsigned char x, int d) { x %= d; return x; }
short re_div_sh_u(void) { short sh = -100; sh /= 3u; return sh; }
short re_mod_sh_u(void) { short sh = -101; sh %= 3u; return sh; }
short re_div_sh_u_var(short sh, unsigned d) { sh /= d; return sh; }
short re_mod_sh_u_var(short sh, unsigned d) { sh %= d; return sh; }
unsigned short re_div_us_neg(void) { unsigned short x = 0xfffe; x /= -1; return x; }
int re_div_i_u(void) { int x = -8; x /= 3u; return x; }
int re_mod_i_u(void) { int x = -8; x %= 3u; return x; }
short re_div_sh_neg(void) { short x = -100; x /= -5; return x; }
long re_div_long_u(void) { long x = -100; x /= 3u; return x; }

static unsigned char re_global_uc = 50;
static short re_global_sh = -100;

unsigned char re_div_global_uc(void)
{
    re_global_uc = 50;
    re_global_uc /= -5;
    return re_global_uc;
}

short re_div_global_sh(void)
{
    re_global_sh = -100;
    re_global_sh /= 3u;
    return re_global_sh;
}
