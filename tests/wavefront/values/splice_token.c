// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Backslash-newline splices that fall inside a token, a comment opener or a directive name (C17 5.1.1.2 phase 2,
// #5312, #5308), and comments or horizontal whitespace between '#' and a directive name (phase 3). Each one must
// join what it cuts, as clang does, and __LINE__ must read clang's line on and after the spliced line. Splices
// between tokens and inside string literals keep their meaning. The values suite also builds a CRLF copy of this file and
// compares both with clang at every tile target from 16 to 80.
// splice_token_main.c prints every function's value. #5293's splices in skipped groups are splice_skip.c's.

#include <stdd\
ef.h>

// #5312's table.
in\
t tk_g_ident = 3;
int go\
od = 4;
int tk_number(void) { return 12\
34; }
int tk_hex(void) { return 0x1\
0; }
double tk_float(void) { return 1.\
5; }
int tk_char(void) { return '\
A'; }
struct tk_s { int a; };
static struct tk_s tk_s5 = { 5 };
int tk_arrow(void) { struct tk_s* p = &tk_s5; return p-\
>a; }
int tk_add_assign(void) { int a = 1; a +\
= 2; return a; }
int tk_shift(void) { int a = 1; return a <\
< 3; }
#define TK_ID(a) a
int tk_macro_arg(void) { return TK_ID(4\
2); }
#def\
ine TK_X 1
int tk_def_name(void) { return TK_X; }
#define TK_FO\
O 7
int tk_macro_name(void) { return TK_FOO; }
int tk_ident(void) { return tk_g_ident + good; }

// Chained splices.
in\
\
t tk_g_chain = 9;
int tk_chain(void) { struct tk_s* p = &tk_s5; return tk_g_chain * 100 + p-\
\
>a; }
int tk_chain_char(void) { return '\
\
B'; }

// Character constants and literal prefixes.
int tk_char_esc(void) { return '\\
n'; }
int tk_char_hex(void) { return '\x4\
1'; }
int tk_char_tail(void) { return 'C\
'; }
int tk_wide(void) { return (int)L\
'D'; }
int tk_u8(void) { return (int)sizeof(u8\
"abc"); }

// Numbers: exponents, hex floats, a fraction cut at the dot.
double tk_exp(void) { return 1e\
+2; }
double tk_hexfloat(void) { return 0x1p\
-1; }
double tk_frac(void) { return .\
25; }

// Punctuators: <<=, ->, ..., ##, ==, &&.
int tk_shl_assign(void) { int a = 3; a <<\
= 2; return a; }
#define TK_VA(...) (__VA_ARGS__ + 0)
#define TK_VA2(.\
..) (__VA_ARGS__ + 1)
int tk_ellipsis(void) { return TK_VA(5) + TK_VA2(6); }
#define TK_CAT(a, b) a #\
# b
int tk_paste(void) { return TK_CAT(1, 2); }
int tk_eq(void) { int a = 4; return (a =\
= 4) &\
& (a !\
= 5); }

// A splice that forms // or /*.
int tk_line_cmt(void) { return 7 /\
/ 3
; }
int tk_block_cmt(void) { return 8 /\
* 2 */ ; }

// A multi-line #define whose body has a joining splice and further continuation lines.
#define TK_MULTI (1\
0 + \
    5 + \
2\
0)
int tk_multi(void) { return TK_MULTI; }

// A function-like macro whose name is cut before its parenthesis.
#define TK_F\
(x) ((x) + 1)
int tk_fnlike(void) { return TK_F(1); }

// Directive names in active text.
#\
define TK_Y 11
int tk_hash_split(void) { return TK_Y; }
#if 1\
0 == 10
int tk_if_expr(void) { return 1; }
#else
int tk_if_expr(void) { return 0; }
#endif
#ifdef TK_FO\
O
int tk_ifdef(void) { return 1; }
#else
int tk_ifdef(void) { return 0; }
#endif
#if defined(TK_FO\
O)
int tk_defined(void) { return 1; }
#else
int tk_defined(void) { return 0; }
#endif
#if 0
#elif TK_FO\
O == 7
int tk_elif(void) { return 1; }
#else
int tk_elif(void) { return 0; }
#endif
#if 1
int tk_active_endif(void) { return 1; }
#endi\
f
#ifndef TK_UND
#define TK_UND 1
#endif
#un\
def TK_UND
#ifdef TK_UND
int tk_undef(void) { return 0; }
#else
int tk_undef(void) { return 1; }
#endif

// Directive names in skipped groups (#5308).
#if 0
#endi\
f
int tk_skip_endif(void) { return 1; }
#if 0
int tk_skip_else(void) { return 0; }
#el\
se
int tk_skip_else(void) { return 1; }
#endif
#if 0
int tk_skip_elif(void) { return 0; }
#e\
lif 1
int tk_skip_elif(void) { return 1; }
#endif
#if 0
int tk_skip_hash(void) { return 0; }
#\
endif
int tk_skip_hash(void) { return 1; }
#if 0
int tk_skip_spaced(void) { return 0; }
  #  endi\
f
int tk_skip_spaced(void) { return 1; }
#if 0
#if 1
int tk_skip_nested(void) { return 0; }
#endi\
f
int tk_skip_nested(void) { return 0; }
#el\
\
se
int tk_skip_nested(void) { return 1; }
#endif
#if 0
#ifd\
ef X
int tk_skip_ifdef(void) { return 0; }
#endif
int tk_skip_ifdef(void) { return 0; }
#else
int tk_skip_ifdef(void) { return 1; }
#endif

// Comments between a skipped group's '#' and directive name, and comments around a splice in the name (#5308).
#if 0
#/* c */endif
int tk_gap_comment(void) { return 1; }
#if 0
int tk_gap_else(void) { return 0; }
#/* c */el\
se
int tk_gap_else(void) { return 1; }
#endif
#if 0
int tk_gap_nested(void) { return 0; }
#/* multi
line */if 1
int tk_gap_nested(void) { return 0; }
#/* c */en\
dif
int tk_gap_nested(void) { return 0; }
#/* c */el\
se
int tk_gap_nested(void) { return 1; }
#endif
// Comments between '#' and a directive name in active text.
#/*c*/if 1
int tk_gap_active(void) { return 1; }
#/*c*/else
int tk_gap_active(void) { return 0; }
#/*c*/endif
#/*c*/def\
ine TK_GAP_DEF 7
int tk_gap_define(void) { return TK_GAP_DEF; }

// Splices between tokens and inside string literals keep their meaning.
int tk_between(void) { int a = 2; return a + \
3; }
int tk_string(void) { return (int)sizeof("ab\
cd"); }
int tk_string_chars(void) { const char* s = "x\
yz"; return s[1] * 256 + s[2]; }

// __LINE__ on and after each kind of joining splice.
int tk_line_ident(void) { in\
t v = __LINE__; return v; }
int tk_line_number(void) { int v = 12\
34 + __LINE__; return v; }
int tk_line_punct(void) { int v = 1; v +\
= __LINE__; return v; }
int tk_line_char(void) { int v = '\
A' + __LINE__; return v; }
int tk_line_block(void) { int v = 1 /\
* c */ + __LINE__; return v; }
int tk_line_token(void) { return __LI\
NE__; }
int tk_line_after(void)
{
    return __LINE__;
}
#def\
ine TK_L1 __LINE__
int tk_line_dir(void) { return TK_L1; }
#if 0
#endi\
f
int tk_line_skip(void) { return __LINE__; }
int tk_line_multi(void) { return TK_MULTI + __LINE__; }
#define TK_LINE_FN(x) (x + __LI\
NE__)
int tk_line_fn(void) { return TK_LINE_FN(1); }
int tk_line_end(void) { return __LINE__; }

// Splices at every offset in a 64-byte block. Each group's records are 65 bytes long and two or four lines (67 or 69
// bytes with CRLF), so the backslash moves one byte (three, five) a record and 64 records reach every lane.
int tk_boundary(void)
{
    int s = 0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    s +=                                                   1\
0;
    return s;
}
#def\
ine TK_B00 1 /*.........................................*/
#def\
ine TK_B01 2 /*.........................................*/
#def\
ine TK_B02 3 /*.........................................*/
#def\
ine TK_B03 4 /*.........................................*/
#def\
ine TK_B04 5 /*.........................................*/
#def\
ine TK_B05 6 /*.........................................*/
#def\
ine TK_B06 7 /*.........................................*/
#def\
ine TK_B07 8 /*.........................................*/
#def\
ine TK_B08 9 /*.........................................*/
#def\
ine TK_B09 10 /*........................................*/
#def\
ine TK_B10 11 /*........................................*/
#def\
ine TK_B11 12 /*........................................*/
#def\
ine TK_B12 13 /*........................................*/
#def\
ine TK_B13 14 /*........................................*/
#def\
ine TK_B14 15 /*........................................*/
#def\
ine TK_B15 16 /*........................................*/
#def\
ine TK_B16 17 /*........................................*/
#def\
ine TK_B17 18 /*........................................*/
#def\
ine TK_B18 19 /*........................................*/
#def\
ine TK_B19 20 /*........................................*/
#def\
ine TK_B20 21 /*........................................*/
#def\
ine TK_B21 22 /*........................................*/
#def\
ine TK_B22 23 /*........................................*/
#def\
ine TK_B23 24 /*........................................*/
#def\
ine TK_B24 25 /*........................................*/
#def\
ine TK_B25 26 /*........................................*/
#def\
ine TK_B26 27 /*........................................*/
#def\
ine TK_B27 28 /*........................................*/
#def\
ine TK_B28 29 /*........................................*/
#def\
ine TK_B29 30 /*........................................*/
#def\
ine TK_B30 31 /*........................................*/
#def\
ine TK_B31 32 /*........................................*/
#def\
ine TK_B32 33 /*........................................*/
#def\
ine TK_B33 34 /*........................................*/
#def\
ine TK_B34 35 /*........................................*/
#def\
ine TK_B35 36 /*........................................*/
#def\
ine TK_B36 37 /*........................................*/
#def\
ine TK_B37 38 /*........................................*/
#def\
ine TK_B38 39 /*........................................*/
#def\
ine TK_B39 40 /*........................................*/
#def\
ine TK_B40 41 /*........................................*/
#def\
ine TK_B41 42 /*........................................*/
#def\
ine TK_B42 43 /*........................................*/
#def\
ine TK_B43 44 /*........................................*/
#def\
ine TK_B44 45 /*........................................*/
#def\
ine TK_B45 46 /*........................................*/
#def\
ine TK_B46 47 /*........................................*/
#def\
ine TK_B47 48 /*........................................*/
#def\
ine TK_B48 49 /*........................................*/
#def\
ine TK_B49 50 /*........................................*/
#def\
ine TK_B50 51 /*........................................*/
#def\
ine TK_B51 52 /*........................................*/
#def\
ine TK_B52 53 /*........................................*/
#def\
ine TK_B53 54 /*........................................*/
#def\
ine TK_B54 55 /*........................................*/
#def\
ine TK_B55 56 /*........................................*/
#def\
ine TK_B56 57 /*........................................*/
#def\
ine TK_B57 58 /*........................................*/
#def\
ine TK_B58 59 /*........................................*/
#def\
ine TK_B59 60 /*........................................*/
#def\
ine TK_B60 61 /*........................................*/
#def\
ine TK_B61 62 /*........................................*/
#def\
ine TK_B62 63 /*........................................*/
#def\
ine TK_B63 64 /*........................................*/
int tk_boundary_dir(void)
{
    return TK_B00 + TK_B01 + TK_B02 + TK_B03 + TK_B04 + TK_B05 + TK_B06 + TK_B07 +
           TK_B08 + TK_B09 + TK_B10 + TK_B11 + TK_B12 + TK_B13 + TK_B14 + TK_B15 +
           TK_B16 + TK_B17 + TK_B18 + TK_B19 + TK_B20 + TK_B21 + TK_B22 + TK_B23 +
           TK_B24 + TK_B25 + TK_B26 + TK_B27 + TK_B28 + TK_B29 + TK_B30 + TK_B31 +
           TK_B32 + TK_B33 + TK_B34 + TK_B35 + TK_B36 + TK_B37 + TK_B38 + TK_B39 +
           TK_B40 + TK_B41 + TK_B42 + TK_B43 + TK_B44 + TK_B45 + TK_B46 + TK_B47 +
           TK_B48 + TK_B49 + TK_B50 + TK_B51 + TK_B52 + TK_B53 + TK_B54 + TK_B55 +
           TK_B56 + TK_B57 + TK_B58 + TK_B59 + TK_B60 + TK_B61 + TK_B62 + TK_B63;
}
#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

#if 0 /*............................................*/
#endi\
f

int tk_boundary_skip(void) { return 1; }
in\
t tk_bi00 = 0; /*.........................................*/
in\
t tk_bi01 = 1; /*.........................................*/
in\
t tk_bi02 = 2; /*.........................................*/
in\
t tk_bi03 = 3; /*.........................................*/
in\
t tk_bi04 = 4; /*.........................................*/
in\
t tk_bi05 = 5; /*.........................................*/
in\
t tk_bi06 = 6; /*.........................................*/
in\
t tk_bi07 = 7; /*.........................................*/
in\
t tk_bi08 = 8; /*.........................................*/
in\
t tk_bi09 = 9; /*.........................................*/
in\
t tk_bi10 = 10; /*........................................*/
in\
t tk_bi11 = 11; /*........................................*/
in\
t tk_bi12 = 12; /*........................................*/
in\
t tk_bi13 = 13; /*........................................*/
in\
t tk_bi14 = 14; /*........................................*/
in\
t tk_bi15 = 15; /*........................................*/
in\
t tk_bi16 = 16; /*........................................*/
in\
t tk_bi17 = 17; /*........................................*/
in\
t tk_bi18 = 18; /*........................................*/
in\
t tk_bi19 = 19; /*........................................*/
in\
t tk_bi20 = 20; /*........................................*/
in\
t tk_bi21 = 21; /*........................................*/
in\
t tk_bi22 = 22; /*........................................*/
in\
t tk_bi23 = 23; /*........................................*/
in\
t tk_bi24 = 24; /*........................................*/
in\
t tk_bi25 = 25; /*........................................*/
in\
t tk_bi26 = 26; /*........................................*/
in\
t tk_bi27 = 27; /*........................................*/
in\
t tk_bi28 = 28; /*........................................*/
in\
t tk_bi29 = 29; /*........................................*/
in\
t tk_bi30 = 30; /*........................................*/
in\
t tk_bi31 = 31; /*........................................*/
in\
t tk_bi32 = 32; /*........................................*/
in\
t tk_bi33 = 33; /*........................................*/
in\
t tk_bi34 = 34; /*........................................*/
in\
t tk_bi35 = 35; /*........................................*/
in\
t tk_bi36 = 36; /*........................................*/
in\
t tk_bi37 = 37; /*........................................*/
in\
t tk_bi38 = 38; /*........................................*/
in\
t tk_bi39 = 39; /*........................................*/
in\
t tk_bi40 = 40; /*........................................*/
in\
t tk_bi41 = 41; /*........................................*/
in\
t tk_bi42 = 42; /*........................................*/
in\
t tk_bi43 = 43; /*........................................*/
in\
t tk_bi44 = 44; /*........................................*/
in\
t tk_bi45 = 45; /*........................................*/
in\
t tk_bi46 = 46; /*........................................*/
in\
t tk_bi47 = 47; /*........................................*/
in\
t tk_bi48 = 48; /*........................................*/
in\
t tk_bi49 = 49; /*........................................*/
in\
t tk_bi50 = 50; /*........................................*/
in\
t tk_bi51 = 51; /*........................................*/
in\
t tk_bi52 = 52; /*........................................*/
in\
t tk_bi53 = 53; /*........................................*/
in\
t tk_bi54 = 54; /*........................................*/
in\
t tk_bi55 = 55; /*........................................*/
in\
t tk_bi56 = 56; /*........................................*/
in\
t tk_bi57 = 57; /*........................................*/
in\
t tk_bi58 = 58; /*........................................*/
in\
t tk_bi59 = 59; /*........................................*/
in\
t tk_bi60 = 60; /*........................................*/
in\
t tk_bi61 = 61; /*........................................*/
in\
t tk_bi62 = 62; /*........................................*/
in\
t tk_bi63 = 63; /*........................................*/
int tk_boundary_ident(void) { return tk_bi00 + tk_bi31 + tk_bi63; }
