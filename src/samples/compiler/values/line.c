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

// __LINE__ behind two or more object-like macros at a line's end (#6213):
// file scope, enum, sizeof, static/local/return, compound literal, digraph anchor, splice, comment,
// late-defined target, and EOF without a trailing semicolon.
#line 100
#define L6213_IMPL(n) n
#define L6213_LINE L6213_IMPL(__LINE__)
#define L6213_WRAP L6213_LINE
#define L6213_DIR __LINE__
#define L6213_DIR2 L6213_DIR
#define L6213_DIR3 L6213_DIR2
#define L6213_LATE2 L6213_LATE1
#define L6213_LATE1 __LINE__

int line_6213_file_wrap = L6213_WRAP
;
int line_6213_file_dir2 = L6213_DIR2
;
int line_6213_file_late = L6213_LATE2
;
enum { L6213_ENUM = L6213_DIR3
};

int line_6213_places(void)
<%
    int a = L6213_DIR2
    ;
    int b = /* comment */ L6213_WRAP
    ;
    int c = L62\
13_DIR3
    ;
    int d = (int)sizeof(char[L6213_DIR2
    ]);
    int e = (int){ L6213_WRAP
    };
    static int st = L6213_DIR2
    ;
    return a + b * 2 + c * 3 + d * 4 + e * 5 + st * 6 + L6213_ENUM * 7;
%>

#define L6213_EOF_DECL int line_6213_eof_val = L6213_DIR2;
L6213_EOF_DECL
