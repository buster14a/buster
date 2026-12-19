// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #line takes a decimal digit sequence, including leading zeros, not a C octal constant (#5448): direct and
// macro-expanded 0007 and 0010 give line numbers 7 and 10, as clang does.
#define LN7 0007
#define LN10 0010

int line_direct_7(void)
{
#line 0007
    return __LINE__;
}

int line_direct_10(void)
{
#line 0010
    return __LINE__;
}

int line_macro_7(void)
{
#line LN7
    return __LINE__;
}

int line_macro_10(void)
{
#line LN10
    return __LINE__;
}
