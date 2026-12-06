// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3): the hand-over's linkage. How code reaches a symbol (directly, or through its GOT slot) is the
// reader's decision from each symbol's linkage and visibility and from the command's -fPIC, as the emission decides it
// for the lowering's streams: a symbol the unit doesn't define goes through the GOT whatever its visibility, the
// unit's own definitions directly unless another module may preempt them.
__attribute__((visibility("hidden"))) extern int h(int);
__attribute__((visibility("internal"))) extern int in(int);
__attribute__((visibility("protected"))) extern int pr(int);
extern int ex(int);
__attribute__((weak)) extern int wk(int);
static int st(int a) { return a + 1; }
int def(int a) { return a + 2; }
__attribute__((visibility("hidden"))) extern int hv;
__attribute__((visibility("internal"))) extern int iv;
extern int ev;
int dv;
static int sv;
int f1(int a) { return h(a); }
int f2(int a) { return in(a); }
int f3(int a) { return pr(a); }
int f4(int a) { return ex(a); }
int f5(int a) { return wk(a); }
int f6(int a) { return st(a); }
int f7(int a) { return def(a); }
int f8(void) { return hv; }
int f9(void) { return iv; }
int f10(void) { return ev; }
int f11(void) { return dv; }
int f12(void) { return sv; }
int late(int a);
int f13(int a) { return late(a); }
int late(int a) { return a; }
int al1(int a) __attribute__((alias("def")));
int f14(int a) { return al1(a); }
__attribute__((weak)) int wdef(int a) { return a + 1; }
__attribute__((visibility("hidden"))) int hdef(int a) { return a; }
__attribute__((visibility("protected"))) int pdef(int a) { return a; }
int f15(int a) { return wdef(a) + hdef(a) + pdef(a); }
__attribute__((visibility("hidden"))) int hdv = 1;
__attribute__((visibility("protected"))) int pdv = 1;
__attribute__((weak)) int wdv;
__attribute__((weak)) extern int wev;
int idv = 5;
int f16(void) { return hdv + pdv + wdv + wev + idv; }
void f17(int a) { hdv = a; pdv = a; wdv = a; wev = a; idv = a; dv = a; sv = a; ev = a; hv = a; }
