// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>
extern int pv_hdata;
extern int pv_hbss;
extern int pv_din;
extern int pv_hafter;
extern int pv_pdata;
extern int pv_idata;
extern int pv_default;
extern int pv_tentative;
extern int pv_weak;
extern int pv_machidden;
extern int pv_after_body;
int pv_hfn(void);
int pv_huse(void);
int pv_pfn(void);
int pv_dfn(void);
int pv_pre_decl(void);
int pv_hdecl_use(void);
int pv_order_use(void);
int pv_order_fn(void) { return 6; }
#pragma GCC visibility push(hidden)
int pv_hext = 11;
int pv_hdecl(void) { return 5; }
#pragma GCC visibility pop
int main(void)
{
    pv_hbss = 2;
    printf("%d %d %d %d %d %d %d %d %d %d %d\n", pv_hdata, pv_hbss, pv_hfn(), pv_huse(), pv_din, pv_hafter,
           pv_pdata, pv_pfn(), pv_idata, pv_default, pv_dfn());
    printf("%d %d %d %d %d %d\n", pv_pre_decl(), pv_hdecl_use(), pv_tentative, pv_weak, pv_machidden, pv_after_body);
    printf("%d\n", pv_order_use());
    return 0;
}
