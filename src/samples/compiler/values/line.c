// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #line takes a decimal digit sequence, including leading zeros, not a C octal constant or pp-number (#5448):
// direct and macro-expanded 0007, 0010 and 0009 give line numbers 7, 10 and 9, as clang does.
#define LN7 0007
#define LN10 0010
#define LN9 0009
#define LN70 00000000000000000000000000000000000000000000000000000000000000000000007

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

int line_direct_9(void)
{
#line 0009
    return __LINE__;
}

int line_macro_9(void)
{
#line LN9
    return __LINE__;
}

int line_direct_long(void)
{
#line 00000000000000000000000000000000000000000000000000000000000000000000007
    return __LINE__;
}

int line_macro_long(void)
{
#line LN70
    return __LINE__;
}
