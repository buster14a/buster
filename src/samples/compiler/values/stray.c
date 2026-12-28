// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Stray bytes (#5450): '@', '`', a '\' that splices nothing and non-ASCII bytes begin no C token, and the engine
// refuses them in active code (the values suite's stray refusal rows). They stay legal where clang accepts them: in string
// literals, character constants, comments, skipped groups, #pragma lines, macro bodies that are never expanded and
// the discarded arguments of a macro invocation; a '\' followed by blanks and a newline is a splice to clang.
// stray_main.c prints each value.
#define ST_UNUSED_FN(x) (x @ 1)
#define ST_UNUSED_OBJ @ ` \ é
#define ST_DROP(x)
#define ST_ID(x) x
#define ST_STR(x) #x
#define ST_XSTR(x) ST_STR(x)
#define ST_IFDROP(x) 1
#define ST_OUTER ST_DROP(@ ` \ é)
#pragma st_unknown @ `

const char st_str[] = "@`\\é";
const char st_str_at[] = ST_STR(a @ b);
const char st_str_tight[] = ST_STR(a@b);
const char st_str_tick[] = ST_STR(a`b);
const char st_str_pair[] = ST_STR(@@);
const char st_str_raw_drop[] = ST_STR(ST_DROP(@));
const char st_str_x[] = ST_XSTR(ST_ID(a @ b));
const char st_str_x_drop[] = ST_XSTR(ST_DROP(@ `));
// `#` puts a '\' before the '"' and '\' of a literal only (#5973), so any other '\' starts an escape of the string it makes.
// One in front of a string is wf_pptok's: clang's preprocessed text for it can't be read again.
#define ST_RAW \n"\n" \t
#define ST_DIGRAPH %: <: x
const char st_raw_escape[] = ST_STR(\b);
const char st_raw_newline[] = ST_STR(@ \n);
const char st_raw_number[] = ST_STR(\101 \x41);
const char st_raw_name[] = ST_STR(a\ b);
const char st_raw_pair[] = ST_STR(\\);
const char st_raw_wide[] = ST_STR(\L"a");
const char st_raw_blank[] = ST_STR(\t "\t");
const char st_raw_char[] = ST_STR(\'\'');
const char st_raw_nested[] = ST_XSTR(\n"\n"\n);
const char st_raw_body[] = ST_XSTR(ST_RAW);
const char st_raw_digraph[] = ST_XSTR(ST_DIGRAPH);
int st_str_size = sizeof("@`\\é");
int st_char_at = '@';
int st_char_tick = '`';
int st_char_bs = '\\';
// a comment with @ ` \ é
/* a block comment with @ ` \ é */
#if 0
int st_skipped @ = ` 1 \ 2 é;
#error @ in a skipped group
#elif defined(ST_NOPE)
@ `
#else
int st_live = 3;
#endif
#ifdef ST_NOPE
int x @;
#endif
#if ST_IFDROP(@ ` \)
int st_if_drop = 11;
#else
int st_if_drop = 0;
#endif
int st_drop = 5 ST_DROP(@ `) ST_DROP((` @ \ é));
int st_outer = 9 ST_OUTER;
int st_blank_splice = 7; \   
int st_after_splice = 8;

// Control bytes (#5914). A blank one (VT, FF, a CR LF end) before a '#' leaves it a directive; a stray one does not, so
// the discarded argument below opens no group. Literals, comments and skipped groups keep any of them.
#define ST_VT 1
#define ST_FF 1
 #define ST_BOTH 1
#if !ST_VT || !ST_FF || !ST_BOTH
#error a directive behind a blank control byte was not read
#endif
ST_DROP(
#if 0
)
/* #if 0 */ // #if 0
#if 0
#endif
 @
#endif
int st_control_literals = sizeof("##") + '';

int st_sum(void)
{
    // @ in a comment inside a function
    return st_live + st_drop ST_DROP(@) + st_char_at;
}
