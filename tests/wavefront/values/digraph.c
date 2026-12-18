// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Digraphs (C17 6.4.6p3, #5303): <: :> <% %> %: %:%: as punctuators, as directive introducers in active and skipped
// groups, and in stringizing and pasting, which keep their spelling; '%' itself and in strings and comments.
%:include "digraph.h"
%:include "digraph.h"
%:define DG_X 5
%:  define DG_STR(x) %:x
%:define DG_XSTR(x) DG_STR(x)
%:define DG_CAT(a, b) a %:%: b
int dg_a = DG_X;
int dg_b<:2:> = <% 1, 2 %>;
int dg_get(int i) <% return dg_b<:i:>; %>
int DG_CAT(dg_go, od) = 7;
const char* dg_s1 = DG_STR(<:);
const char* dg_s2 = DG_STR(a<:b:>c <%d%>);
const char* dg_s3 = DG_XSTR(DG_CAT(<, :));
const char* dg_s4 = "%:endif <: :> %% %d";
int dg_m = 17 % 5;
int dg_mm(int v) { v %= 3; return v; }
struct dg_sd <% int x; int y<:3:>; %>;
int dg_sz = sizeof(struct dg_sd);
int dg_flags = 0
%:if 0
    | 1
%:  else
    | 2
%:endif
#if 0
%:if 1
%:endif
    | 4
#endif
#if 0
/* %:endif */
    | 8
#else
    | 16
#endif
%:ifdef DG_X
    | 32
%:elif 1
    | 64
%:endif
#if 1
%:if 0
%:elif 1
    | 128
%:endif
#endif
    ;
int dg_lt(int a, int b) { return a <b; }
int dg_cond(int c) { return c ?1:2; }
int dg_pc(int q) { return q%2; }
int dg_attr(void) { int v<:1:> = <%3%>; return v[0]; }
