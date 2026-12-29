// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Splices that cut a block comment's end or opener, stand before a #define's name, or in a pragma (#5968, #5969, #5970).
// Phase 2 deletes a backslash-newline before comments and directives are read (C17 5.1.1.2), so none of them may lose
// what follows. The comments: between tokens, in expressions and macro arguments, on directive lines, over several
// lines, in skipped groups and in a header included twice. Text that only looks like a spliced end stays in its comment.
// The values suite also builds a CRLF copy, and compares both with clang at every tile target from 16 to 80; its sweep
// moves the splices over the edges of a 64-byte block. splice_comment_main.c prints every object.

#include "splice_comment.h"
#include "splice_comment.h"

int sc_before = 1; /* x *\
/ int sc_hidden = 2;
/* y */ int sc_after = 3;
int sc_stars = 4; /* x ***\
\
/ int sc_stars_hidden = 5; /**/ int sc_empty = 6; /***\
/ int sc_empty_hidden = 7;
int sc_expression = 1 /* a *\
/ + 2 /* b *\
/* 10 /* c */ + 100 /* d *\
// 10 /* e */;
int sc_not_an_end = 1; /* x \
/ int lost = 1; *
/ int lost = 2; \
/ *\ / */
/*\
/ int lost = 3; */ int sc_real_end = 2;
int sc_line = __LINE__; /* x *\
/ int sc_line_after = __LINE__;
int sc_line_below = __LINE__;
/* a comment of more than two hundred and fifty-six bytes, so that its end lies behind the block that opened it and
   behind the two that the lexer reads at once; ......................................................................
/ a line that starts with a slash
   ......................................................................................................... *\
/ int sc_long = 8;
/* z *\
/#define SC_BEHIND_COMMENT 9
#ifdef SC_BEHIND_COMMENT
int sc_behind_comment = 1;
#endif

#define SC_ADD(a, b) ((a) * 100 + (b))
int sc_arguments = SC_ADD(1 /* , *\
/ + 1, /* ) *\
/ 5);

#define \
SC_NAME 5
#define\
 SC_NAME_FIRST 6
#define   \
\
	SC_NAME_TWICE 7
#define \
SC_FUNCTION(a, b) ((a) - (b))
#define \
SC_EMPTY
#define /* c */ \
SC_NAME_COMMENT /* d *\
/ 8
int sc_names[] = { SC_NAME, SC_NAME_FIRST, SC_NAME_TWICE, SC_FUNCTION(9, 1), SC_NAME_COMMENT };
#ifdef SC_EMPTY
int sc_empty_defined = 1;
#endif

#define SC_BODY 1 /* x *\
/ + 2
#define SC_BODY_LINES 1 /* x
 y *\
/ + 3 /\
* z
 w */ + 4
#define SC_BODY_LINE_COMMENT 1 /\
/ x /* ' "
int sc_bodies[] = { SC_BODY, SC_BODY_LINES, SC_BODY_LINE_COMMENT };

// The `//` stands in a string or a character, so it starts no comment, and the one behind it goes on over the line.
#define SC_SLASHES "//" /* x
 y */ "z"
#define SC_SLASHES_IN_CHARACTERS ('/' + '//') /* x
 y */ + 1
#define SC_SLASHES_BEHIND "a" // " /* x
int sc_slashes[] = { sizeof(SC_SLASHES), SC_SLASHES_IN_CHARACTERS, sizeof(SC_SLASHES_BEHIND) };
#undef SC_BODY /* x *\
/
#ifndef SC_BODY /* x *\
/
int sc_undefined = 1;
#else /* x *\
/
int sc_undefined = 0;
#endif /* x *\
/
#if 1 /* x *\
/ - 1
int sc_condition = 0;
#elif 0 /* x *\
/ + 1
int sc_condition = 1;
#endif
#if 0
/* x *\
/
#else
int sc_skipped = 1;
#endif /* y */

#define SC_PACKED(NAME) \
    struct sc_##NAME { char a; int b; }; \
    int sc_size_##NAME = (int)sizeof(struct sc_##NAME)
#pragma pa\
ck(1)
SC_PACKED(keyword);
#pragma pack()
#pragma pack(\
2)
SC_PACKED(operand);
#pragma pack(pu\
sh, 1\
)
SC_PACKED(push);
#pragma \
\
pack(pop)
SC_PACKED(pop);
#pragma pack(\
)
SC_PACKED(reset);
#pragma pack(push, 1) /* x *\
/
SC_PACKED(comment);
_Pragma("pack(\
pop)")
SC_PACKED(operator_pop);
_Pragma("pa\
ck(1)")
SC_PACKED(operator_keyword);
_Pragma("pack()")
_Pragma(L"\
pack(push, \
\
1)\
")
SC_PACKED(operator_operand);
_Pragma("pack()")
// An escape that a splice cuts between its two characters is still one escape: the operand is read behind phase 2.
_Pragma("pack(push, 1) /\
* \\
" \\\
\ \\
\
" *\
/")
SC_PACKED(operator_escapes);
_Pragma("pack(\
pop) // \\
" pack(2) \\
\")
SC_PACKED(operator_escapes_pop);
#define SC_PRAGMA(x) _Pragma(#x)
SC_PRAGMA(pack(push, 1) /\
* "a\\
"b" *\
/)
SC_PACKED(operator_stringized);
SC_PRAGMA(pack(\
pop))
#define SC_BODY_ESCAPES _Pragma("pack(push, 1) /* \\
" \\\
\ */")
SC_BODY_ESCAPES
SC_PACKED(operator_body);
_Pragma("pack(push, 1)")
#define SC_POP _Pragma("pack(p\
op)")
SC_POP
SC_PACKED(operator_macro);
SC_PACKED(none);
int sc_size_header = (int)sizeof(struct sc_header_packed);

#define SC_SAVED 1
#pragma push_macro("SC_\
SAVED")
#undef SC_SAVED
#define SC_SAVED 2
int sc_saved_inner = SC_SAVED;
#pragma pop_macro(\
"SC_SAVED")
int sc_saved_outer = SC_SAVED;

// The same pragmas with splices beside the quotes, in the names, and beside escapes in what follows them.
#pragma push_macro(\
"SC_SAVED"\
) /* "\\
"" */
#undef SC_SAVED
#define SC_SAVED 3
int sc_saved_spliced = SC_SAVED;
#pragma pop_macro("\
SC_SAVED\
") // "\\
"
int sc_saved_restored = SC_SAVED;
#pragma pack(1) // "\\
"
SC_PACKED(directive_escapes);
#pragma pack()

int sc_last = 1; /* x *\
/ int sc_end_of_file = 2;
