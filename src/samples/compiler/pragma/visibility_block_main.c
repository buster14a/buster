// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

#pragma GCC visibility push(hidden)
int vb_ord_v = 1;
int vb_ord_f(void) { return 2; }
int vb_st_v = 3;
int vb_st_un_v = 4;
int vb_si_v = 5;
int vb_si_f(void) { return 6; }
int vb_c99_v = 8;
int vb_ext_inl_v = 9;
int vb_ai_v = 10;
int vb_ai_f(void) { return 11; }
int vb_dead_v = 14;
int vb_sizeof_v = 15;
int vb_proto_f(void) { return 16; }
__thread int vb_tls_v = 18;
int vb_ma = 21;
int vb_mb = 22;
int vb_first_none = 23;
int vb_for_td_v = 24;
#pragma GCC visibility pop

#pragma GCC visibility push(protected)
int vb_mc = 26;
int vb_first_prot = 27;
#pragma GCC visibility pop

int vb_blk_def_v = 28;
int vb_blk_def_f(void) { return 29; }
int vb_md = 32;
int vb_first_def = 33;
int vb_not_hidden = 37;
int vb_not_hidden_local = 38;
int vb_not_hidden_static = 39;

int vb_ord(void);
int vb_c99_ext(void);
int vb_ext_inl(void);
int vb_dead_if0(void);
int vb_no_extern_kw(void);
int vb_tls_fn(void);
int vb_block_attr_default(void);
int vb_later_def_user(void);
int vb_use_all_after(void);
int vb_in_body_attrs(void);
int vb_check_first(void);
int vb_for_shadow_typedef(void);
int vb_shadow_param(int);
int vb_use_unshadowed(void);
#pragma GCC visibility push(hidden)
int vb_big_sum(void);
#pragma GCC visibility pop

int main(void)
{
    printf("%d %d %d %d %d\n", vb_ord(), vb_c99_ext(), vb_ext_inl(), vb_dead_if0(), vb_no_extern_kw());
    printf("%d %d %d %d %d\n", vb_tls_fn(), vb_block_attr_default(), vb_later_def_user(), vb_use_all_after(), vb_in_body_attrs());
    printf("%d %d %d %d\n", vb_check_first(), vb_for_shadow_typedef(), vb_shadow_param(3), vb_use_unshadowed());
    printf("%d\n", vb_big_sum());
    return 0;
}
