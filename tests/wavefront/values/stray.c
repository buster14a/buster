// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Stray bytes (#5450): '@', '`', a '\' that splices nothing and non-ASCII bytes begin no C token, and the engine
// refuses them in active code (check.sh's stray refusal rows). They stay legal where clang accepts them: in string
// literals, character constants, comments, skipped groups, #pragma lines, macro bodies that are never expanded and
// the discarded arguments of a macro invocation; a '\' followed by blanks and a newline is a splice to clang.
// stray_main.c prints each value.
#define ST_UNUSED_FN(x) (x @ 1)
#define ST_UNUSED_OBJ @ ` \ é
#define ST_DROP(x)
#pragma st_unknown @ `

const char st_str[] = "@`\\é";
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
int st_drop = 5 ST_DROP(@ `) ST_DROP((` @ \ é));
int st_blank_splice = 7; \   
int st_after_splice = 8;

int st_sum(void)
{
    // @ in a comment inside a function
    return st_live + st_drop ST_DROP(@) + st_char_at;
}
