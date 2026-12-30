// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Macros whose results are called, by a `(` behind them that the text has or that another macro leaves: which names are replaced there? Where a name
// isn't, it is a function's here, with another value. A plan or the reader of rows got each of these uses wrong; in the argument of a macro that makes a
// string another way of expansion is taken, so these are no strings. research/wf0c-next/macros/callfuzz.py makes such programs.

#define PP_C_JOIN(a, b) a##b
#define PP_C_SAME(x) x
#define PP_C_NOTHING
#define PP_C_DROPS(x)
#define PP_C_COMMA ,

int PP_C_TEN(int x)
{
    return x + 100;
}
int PP_C_BODY(int n)
{
    return n + 200;
}
int PP_C_CALLS(int f)
{
    return f + 300;
}
int pp_c_own(int a, int b)
{
    return a * 10 + b;
}
#define PP_C_TEN(x) (x * 10)
#define PP_C_BODY(n) n
#define PP_C_CALLS(f) f(1)
#define pp_c_own(x) pp_c_own

// A `##` makes a word for the macro that it is an argument of: the callee's name comes out of its own text and isn't replaced again.
#define PP_C_OUTER(n) PP_C_BODY(n)
#define PP_C_W1 PP_C_BODY
#define PP_C_W2 PP_C_W1
#define PP_C_W3 PP_C_CALLS
#define PP_C_WORD PP_C_BODY(PP_C_JOIN(PP_C_W, 1))(1)
#define PP_C_WORDS(z) PP_C_BODY(PP_C_JOIN(PP_C_W, 2))(z)
#define PP_C_DEEPER PP_C_OUTER(PP_C_JOIN(PP_C_W, 1))(3)
#define PP_C_ITSELF PP_C_CALLS(PP_C_JOIN(PP_C_W, 3))
int pp_called_word(int which)
{
    return which == 0 ? PP_C_WORD : which == 1 ? PP_C_WORDS(2) : which == 2 ? PP_C_DEEPER : PP_C_ITSELF;
}

// Where an argument ends with a function-like macro's name in front of a `(` that a macro leaves, the text that it goes to calls it: behind a row of
// calls of one macro, between two rows, and behind a call that left nothing.
#define PP_C_ROWS PP_C_JOIN(PP_C_, TEN) PP_C_SAME((1))
#define PP_C_BETWEEN PP_C_SAME(1 +) PP_C_JOIN(PP_C_, TEN) PP_C_SAME((2))
#define PP_C_LAST(x) PP_C_DROPS(x()) PP_C_JOIN(PP_C_, TEN) PP_C_SAME((3))
#define PP_C_TWICE(x) x x()
#define PP_C_BEHIND(x) PP_C_SAME(PP_C_TWICE(x))()
int pp_called_rows(int which)
{
    return which == 0 ? PP_C_SAME(PP_C_ROWS) : which == 1 ? PP_C_SAME(PP_C_BETWEEN) : which == 2 ? PP_C_SAME(PP_C_LAST()) : PP_C_BEHIND(PP_C_DROPS) 4;
}

// What left nothing keeps a `(` away from the name in front of it if it was in the same text. An argument that is empty doesn't.
#define PP_C_ENDS(x, y) x PP_C_DROPS()
#define PP_C_APART PP_C_ENDS(PP_C_TEN, )(5)
#define PP_C_LEAVES(x, y) y PP_C_NOTHING
#define PP_C_APART2 PP_C_LEAVES(, PP_C_TEN)(6)
#define PP_C_MIDDLE(x, y) x PP_C_NOTHING y(7)
#define PP_C_APART3 PP_C_MIDDLE(PP_C_TEN, )
#define PP_C_BESIDE(x, y) x y(8)
#define PP_C_CALLED(x) PP_C_BODY(PP_C_BESIDE(PP_C_BODY, ))
int pp_called_apart(int which)
{
    return which == 0 ? PP_C_APART : which == 1 ? PP_C_APART2 : which == 2 ? PP_C_APART3 : PP_C_CALLED();
}

// A call that is complete in an argument is replaced there, where the callee's name isn't hidden yet.
#define PP_C_FIRST(f, x) f(x)
#define PP_C_INSIDE(x) PP_C_BODY(PP_C_FIRST(PP_C_CALLS, PP_C_BODY))
int pp_called_inside(void)
{
    return PP_C_INSIDE();
}

// The only parameter of a macro without a plan gets a name that its own macro left: it isn't called.
#define PP_C_OWN pp_c_own()
#define PP_C_SPLIT(x) x(1 PP_C_COMMA 2)
int pp_called_own(void)
{
    return PP_C_SPLIT(PP_C_OWN);
}
