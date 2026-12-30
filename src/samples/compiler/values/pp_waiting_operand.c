// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What an argument becomes can hold a call or a name that `##` makes, which is replaced only when the macro is used or the plan read again. It has to be
// replaced before a `##` of the callee takes it. research/wf0c-next/macros/tiny/called_operand.c, 4.229_p13.c

#define PP_W_JOIN(a, b) a##b
#define PP_W_BESIDE(x) PP_W_JOIN(PP_W_, x)
#define PP_W_FIRST(x) PP_W_JOIN(x, _1)
#define PP_W_1 10
#define PP_W_2 20
#define PP_W_3 30
#define PP_W_two 2
#define PP_W_IS(x) x
#define PP_W_GIVES(x) 3
#define PP_W_NOTHING

// A parameter is called.
#define PP_W_CALLED(f) PP_W_BESIDE(f(1))
#define PP_W_CALLED_FIRST(f) PP_W_FIRST(f(PP_W_K))
// A name that `##` makes: it stands for the 2, or for nothing.
#define PP_W_MADE PP_W_BESIDE(PP_W_JOIN(PP_W_, two))
#define PP_W_EMPTY PP_W_JOIN(PP_W_, NOTHING)
#define PP_W_LEAVES(x) PP_W_JOIN(PP_W_3, x)
#define PP_W_MADE_NOTHING PP_W_LEAVES(PP_W_JOIN(PP_W_, NOTHING))
enum
{
    PP_W_K_1 = 40
};

int pp_waiting(int which)
{
    return which == 0 ? PP_W_CALLED(PP_W_IS) : which == 1 ? PP_W_CALLED(PP_W_GIVES) : which == 2 ? PP_W_CALLED_FIRST(PP_W_IS) : which == 3 ? PP_W_MADE : PP_W_MADE_NOTHING;
}
