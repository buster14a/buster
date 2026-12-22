// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of return_expressions.c; the values suite builds this with clang.

#include <stdio.h>

unsigned char re_ret_uc_const(void);
unsigned char re_ret_uc_int(int);
signed char re_ret_sc_const(void);
signed char re_ret_sc_int(int);
unsigned short re_ret_us_const(void);
unsigned short re_ret_us_long(long);
short re_ret_s_const(void);
short re_ret_s_int(int);
int re_ret_int_long(long);
unsigned int re_ret_uint_long(long);
unsigned char re_ret_uc_plus_one(void);
int re_ret_uc_as_int(void);
int re_assign_global_add(void);
int re_assign_local_add(void);
int re_assign_ptr_global_eq(void);
int re_assign_ptr_local_eq(void);
int re_assign_ptr_local_add(void);
unsigned char re_div_uc_neg(void);
unsigned char re_mod_uc_neg(void);
unsigned char re_div_uc_var(unsigned char, int);
unsigned char re_mod_uc_var(unsigned char, int);
short re_div_sh_u(void);
short re_mod_sh_u(void);
short re_div_sh_u_var(short, unsigned);
short re_mod_sh_u_var(short, unsigned);
unsigned short re_div_us_neg(void);
int re_div_i_u(void);
int re_mod_i_u(void);
short re_div_sh_neg(void);
long re_div_long_u(void);
unsigned char re_div_global_uc(void);
short re_div_global_sh(void);

int main(void)
{
    printf("ret %d %d %d %d %u %u %d %d %d %u %d %d\n",
           (int)re_ret_uc_const(), (int)re_ret_uc_int(0x1234), (int)re_ret_sc_const(), (int)re_ret_sc_int(-300),
           (unsigned)re_ret_us_const(), (unsigned)re_ret_us_long(0x123456L), (int)re_ret_s_const(), (int)re_ret_s_int(0x12345),
           re_ret_int_long(0x100000001L), re_ret_uint_long(-1L), (int)re_ret_uc_plus_one(), re_ret_uc_as_int());
    printf("assign %d %d %d %d %d\n",
           re_assign_global_add(), re_assign_local_add(), re_assign_ptr_global_eq(), re_assign_ptr_local_eq(),
           re_assign_ptr_local_add());
    printf("div %d %d %d %d %d %d %d %d %u %d %d %d %ld %d %d\n",
           (int)re_div_uc_neg(), (int)re_mod_uc_neg(), (int)re_div_uc_var(50, -5), (int)re_mod_uc_var(53, -5),
           (int)re_div_sh_u(), (int)re_mod_sh_u(), (int)re_div_sh_u_var(-100, 3u), (int)re_mod_sh_u_var(-101, 3u),
           (unsigned)re_div_us_neg(), re_div_i_u(), re_mod_i_u(), (int)re_div_sh_neg(), re_div_long_u(),
           (int)re_div_global_uc(), (int)re_div_global_sh());
    return 0;
}
