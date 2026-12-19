// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #pragma GCC visibility push/pop (#5303): definitions, declarations and undefined references between a push and its
// matching pop carry clang's STV_* visibility (hidden, protected, default; clang maps internal to hidden), the first
// explicit declaration wins, weak binds STB_WEAK, and push/pop nest. Symbols and the linked run must match clang's.
#define PV_HIDDEN _Pragma("GCC visibility push(hidden)")
#define PV_POP _Pragma("GCC visibility pop")
#pragma GCC visibility push(hidden)
int pv_hdata = 3;
int pv_hbss;
int pv_hfn(void) { return 1; }
extern int pv_hext;
int pv_huse(void) { return pv_hext + pv_hbss; }
#pragma GCC visibility push(default)
int pv_din = 4;
#pragma GCC visibility pop
int pv_hafter = 5;
#pragma GCC visibility push(protected)
int pv_pdata = 6;
int pv_pfn(void) { return 2; }
_Pragma("GCC visibility push(internal)")
int pv_idata = 7;
#pragma GCC visibility pop
PV_POP
#pragma GCC visibility pop
int pv_default = 8;
int pv_dfn(void) { return 3; }
int pv_pre_decl(void);
#pragma GCC visibility push(hidden)
int pv_pre_decl(void) { return 4; }
#pragma GCC visibility pop
#pragma GCC visibility push(hidden)
int pv_hdecl(void);
#pragma GCC visibility pop
int pv_hdecl_use(void) { return pv_hdecl(); }
int pv_order_fn(void);
int pv_order_use(void) { return pv_order_fn(); }
#pragma GCC visibility push(hidden)
int pv_order_fn(void);
#pragma GCC visibility pop
int pv_tentative;
#pragma GCC visibility push(hidden)
int pv_tentative;
#pragma GCC visibility pop
int pv_tentative;
#pragma weak pv_weak
#pragma GCC visibility push(hidden)
int pv_weak = 1;
#pragma GCC visibility pop
int pv_aliash(void) __attribute__((alias("pv_hfn")));
#pragma GCC visibility push(protected)
int pv_aliasp(void) __attribute__((alias("pv_dfn")));
#pragma GCC visibility pop
PV_HIDDEN
int pv_machidden = 9;
PV_POP
void pv_body_pragma(void)
{
    _Pragma("GCC visibility push(protected)")
}
int pv_after_body = 10;
_Pragma("GCC visibility pop")
