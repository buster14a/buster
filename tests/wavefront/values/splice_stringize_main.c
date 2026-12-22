// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every string of splice_stringize.c; the values suite builds this with clang.

#include <stdio.h>

extern const char ss_string[];
extern const char ss_punct_space[];
extern const char ss_char_string[];
extern const char ss_string_chain[];
extern const char ss_string_many[];
extern const char ss_string_empty[];
extern const char ss_string_escapes[];
extern const char ss_string_cut[];
extern const char ss_prefix_L[];
extern const char ss_prefix_u[];
extern const char ss_prefix_U[];
extern const char ss_prefix_u8[];
extern const char ss_prefix_joined[];
extern const char ss_prefix_glued[];
extern const char ss_prefix_space[];
extern const char ss_prefix_space_before[];
extern const char ss_strings_glued[];
extern const char ss_strings_space[];
extern const char ss_punct_glued[];
extern const char ss_punct_space_first[];
extern const char ss_punct_space_between[];
extern const char ss_punct_tab[];
extern const char ss_punct_comment[];
extern const char ss_punct_chain[];
extern const char ss_punct_two[];
extern const char ss_punct_long[];
extern const char ss_punct_joined[];
extern const char ss_punct_parens[];
extern const char ss_punct_number[];
extern const char ss_ident_punct[];
extern const char ss_ident_punct_space[];
extern const char ss_ident_punct_chain[];
extern const char ss_ident_string[];
extern const char ss_ident_string_space[];
extern const char ss_ident_ident[];
extern const char ss_number_punct[];
extern const char ss_number_string[];
extern const char ss_comment_ident[];
extern const char ss_char_glued[];
extern const char ss_char_space[];
extern const char ss_char_cut[];
extern const char ss_char_cut_glued[];
extern const char ss_char_quote[];
extern const char ss_char_ident[];
extern const char ss_char_char[];
extern const char ss_char_number[];
extern const char ss_stray[];
extern const char ss_edges[];
extern const char ss_nothing[];
extern const char ss_blank[];
extern const char ss_blank_space[];
extern const char ss_expanded[];
extern const char ss_expanded_macro[];
extern const char ss_nested[];
extern const char ss_nested_plain[];
extern const char ss_variadic[];
extern const char ss_variadic_expanded[];
extern const char ss_variadic_split[];
extern const char ss_two[];
extern const char ss_twice[];
extern const char ss_inner[];
extern const char ss_inner_twice[];
extern const char ss_body[];
extern const char ss_body_fn[];
extern const char ss_brackets[];
extern const char ss_brackets_many[];
extern const char ss_line[];
extern const char ss_line_number[];
extern const char ss_pasted[];
extern const char* const ss_lane[71];
extern const char* const ss_lane_chain[71];

#define SHOW(x) printf("%s [%s]\n", #x, x)

int main(void)
{
    SHOW(ss_string);
    SHOW(ss_punct_space);
    SHOW(ss_char_string);
    SHOW(ss_string_chain);
    SHOW(ss_string_many);
    SHOW(ss_string_empty);
    SHOW(ss_string_escapes);
    SHOW(ss_string_cut);
    SHOW(ss_prefix_L);
    SHOW(ss_prefix_u);
    SHOW(ss_prefix_U);
    SHOW(ss_prefix_u8);
    SHOW(ss_prefix_joined);
    SHOW(ss_prefix_glued);
    SHOW(ss_prefix_space);
    SHOW(ss_prefix_space_before);
    SHOW(ss_strings_glued);
    SHOW(ss_strings_space);
    SHOW(ss_punct_glued);
    SHOW(ss_punct_space_first);
    SHOW(ss_punct_space_between);
    SHOW(ss_punct_tab);
    SHOW(ss_punct_comment);
    SHOW(ss_punct_chain);
    SHOW(ss_punct_two);
    SHOW(ss_punct_long);
    SHOW(ss_punct_joined);
    SHOW(ss_punct_parens);
    SHOW(ss_punct_number);
    SHOW(ss_ident_punct);
    SHOW(ss_ident_punct_space);
    SHOW(ss_ident_punct_chain);
    SHOW(ss_ident_string);
    SHOW(ss_ident_string_space);
    SHOW(ss_ident_ident);
    SHOW(ss_number_punct);
    SHOW(ss_number_string);
    SHOW(ss_comment_ident);
    SHOW(ss_char_glued);
    SHOW(ss_char_space);
    SHOW(ss_char_cut);
    SHOW(ss_char_cut_glued);
    SHOW(ss_char_quote);
    SHOW(ss_char_ident);
    SHOW(ss_char_char);
    SHOW(ss_char_number);
    SHOW(ss_stray);
    SHOW(ss_edges);
    SHOW(ss_nothing);
    SHOW(ss_blank);
    SHOW(ss_blank_space);
    SHOW(ss_expanded);
    SHOW(ss_expanded_macro);
    SHOW(ss_nested);
    SHOW(ss_nested_plain);
    SHOW(ss_variadic);
    SHOW(ss_variadic_expanded);
    SHOW(ss_variadic_split);
    SHOW(ss_two);
    SHOW(ss_twice);
    SHOW(ss_inner);
    SHOW(ss_inner_twice);
    SHOW(ss_body);
    SHOW(ss_body_fn);
    SHOW(ss_brackets);
    SHOW(ss_brackets_many);
    SHOW(ss_line);
    SHOW(ss_line_number);
    SHOW(ss_pasted);
    for (int i = 0; i < 71; i++)
    {
        printf("%d [%s] [%s]\n", i, ss_lane[i], ss_lane_chain[i]);
    }
    return 0;
}
