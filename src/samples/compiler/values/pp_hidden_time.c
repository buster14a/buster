// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A macro is hidden while what it became is read, and a name that is met then is hidden for good (C17 6.10.3.4p2). In an argument that ends with the
// argument, so a call that is made of its pieces afterwards can use the macro again (#6635). And a macro that calls a parameter with its own `...` knows
// that the parameter can be the callee.

int PP_H_F(int n)
{
    return n + 1000;
}
int PP_H_G(int n)
{
    return n * 10;
}
int PP_H_CALLEE(void)
{
    return 7000;
}
#define PP_H_SAME(x) x
#define PP_H_TWICE(x) (x + x)
#define PP_H_ARGS (2)
#define PP_H_F(n) PP_H_G PP_H_ARGS
#define PP_H_G(a) (a + PP_H_F(0))
#define PP_H_WORD PP_H_G PP_H_ARGS
#define PP_H_CALLEE(x) x()
#define PP_H_ANY(...) PP_H_CALLEE(__VA_ARGS__)
#define PP_H_NONE(...) 5

// 2 + G(2), where F gives G (2) again; without the argument, G (2) is no call at all.
int pp_hidden_time(int which)
{
    return which == 0 ? PP_H_SAME(PP_H_F(1)) : which == 1 ? PP_H_F(1) : which == 2 ? PP_H_TWICE(PP_H_F(1)) : PP_H_SAME(PP_H_SAME(PP_H_WORD));
}
int pp_hidden_any(int which)
{
    return which == 0 ? PP_H_ANY(PP_H_CALLEE) : PP_H_ANY(PP_H_NONE);
}
