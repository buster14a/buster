// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object of splice_comment.c; the values suite builds this with clang.

#include <stdio.h>

extern int sc_header_first;
extern int sc_header_second;
extern int sc_header_again;
extern int sc_before;
extern int sc_hidden;
extern int sc_after;
extern int sc_stars;
extern int sc_stars_hidden;
extern int sc_empty;
extern int sc_empty_hidden;
extern int sc_expression;
extern int sc_not_an_end;
extern int sc_real_end;
extern int sc_line;
extern int sc_line_after;
extern int sc_line_below;
extern int sc_long;
extern int sc_behind_comment;
extern int sc_arguments;
extern int sc_names[5];
extern int sc_empty_defined;
extern int sc_bodies[3];
extern int sc_slashes[3];
extern int sc_undefined;
extern int sc_condition;
extern int sc_skipped;
extern int sc_size_keyword;
extern int sc_size_operand;
extern int sc_size_push;
extern int sc_size_pop;
extern int sc_size_reset;
extern int sc_size_comment;
extern int sc_size_operator_pop;
extern int sc_size_operator_keyword;
extern int sc_size_operator_operand;
extern int sc_size_operator_escapes;
extern int sc_size_operator_escapes_pop;
extern int sc_size_operator_stringized;
extern int sc_size_operator_body;
extern int sc_size_operator_macro;
extern int sc_size_none;
extern int sc_size_header;
extern int sc_saved_inner;
extern int sc_saved_outer;
extern int sc_saved_spliced;
extern int sc_saved_restored;
extern int sc_size_directive_escapes;
extern int sc_last;
extern int sc_end_of_file;

int main(void)
{
    printf("sc_header_first %d\n", sc_header_first);
    printf("sc_header_second %d\n", sc_header_second);
    printf("sc_header_again %d\n", sc_header_again);
    printf("sc_before %d\n", sc_before);
    printf("sc_hidden %d\n", sc_hidden);
    printf("sc_after %d\n", sc_after);
    printf("sc_stars %d\n", sc_stars);
    printf("sc_stars_hidden %d\n", sc_stars_hidden);
    printf("sc_empty %d\n", sc_empty);
    printf("sc_empty_hidden %d\n", sc_empty_hidden);
    printf("sc_expression %d\n", sc_expression);
    printf("sc_not_an_end %d\n", sc_not_an_end);
    printf("sc_real_end %d\n", sc_real_end);
    printf("sc_line %d\n", sc_line);
    printf("sc_line_after %d\n", sc_line_after);
    printf("sc_line_below %d\n", sc_line_below);
    printf("sc_long %d\n", sc_long);
    printf("sc_behind_comment %d\n", sc_behind_comment);
    printf("sc_arguments %d\n", sc_arguments);
    for (int i = 0; i < 5; i += 1)
    {
        printf("sc_names %d\n", sc_names[i]);
    }
    printf("sc_empty_defined %d\n", sc_empty_defined);
    for (int i = 0; i < 3; i += 1)
    {
        printf("sc_bodies %d\n", sc_bodies[i]);
    }
    printf("sc_slashes %d %d %d\n", sc_slashes[0], sc_slashes[1], sc_slashes[2]);
    printf("sc_undefined %d\n", sc_undefined);
    printf("sc_condition %d\n", sc_condition);
    printf("sc_skipped %d\n", sc_skipped);
    printf("sc_size_keyword %d\n", sc_size_keyword);
    printf("sc_size_operand %d\n", sc_size_operand);
    printf("sc_size_push %d\n", sc_size_push);
    printf("sc_size_pop %d\n", sc_size_pop);
    printf("sc_size_reset %d\n", sc_size_reset);
    printf("sc_size_comment %d\n", sc_size_comment);
    printf("sc_size_operator_pop %d\n", sc_size_operator_pop);
    printf("sc_size_operator_keyword %d\n", sc_size_operator_keyword);
    printf("sc_size_operator_operand %d\n", sc_size_operator_operand);
    printf("sc_size_operator_escapes %d\n", sc_size_operator_escapes);
    printf("sc_size_operator_escapes_pop %d\n", sc_size_operator_escapes_pop);
    printf("sc_size_operator_stringized %d\n", sc_size_operator_stringized);
    printf("sc_size_operator_body %d\n", sc_size_operator_body);
    printf("sc_size_operator_macro %d\n", sc_size_operator_macro);
    printf("sc_size_none %d\n", sc_size_none);
    printf("sc_size_header %d\n", sc_size_header);
    printf("sc_saved_inner %d\n", sc_saved_inner);
    printf("sc_saved_outer %d\n", sc_saved_outer);
    printf("sc_saved_spliced %d\n", sc_saved_spliced);
    printf("sc_saved_restored %d\n", sc_saved_restored);
    printf("sc_size_directive_escapes %d\n", sc_size_directive_escapes);
    printf("sc_last %d\n", sc_last);
    printf("sc_end_of_file %d\n", sc_end_of_file);
    return 0;
}
