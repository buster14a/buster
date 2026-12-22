// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the line-marker values of line_marker.c; the values suite builds this with clang.
#include <stdio.h>
int lm_hdr_call_before(void);
int lm_hdr_call_line(void);
const char* lm_hdr_call_file(void);
int lm_first(void);
const char* lm_first_file(void);
int lm_second(void);
const char* lm_second_file(void);
int lm_third(void);
const char* lm_third_file(void);
int lm_fourth(void);
const char* lm_fourth_file(void);
const char* lm_escaped_backslash_file(void);
const char* lm_escaped_quote_file(void);
const char* lm_line_escaped_file(void);
int lm_fifth(void);
const char* lm_fifth_file(void);

int main(void)
{
    printf("%d %d %s\n", lm_hdr_call_before(), lm_hdr_call_line(), lm_hdr_call_file());
    printf("%d %s\n", lm_first(), lm_first_file());
    printf("%d %s\n", lm_second(), lm_second_file());
    printf("%d %s\n", lm_third(), lm_third_file());
    printf("%d %s\n", lm_fourth(), lm_fourth_file());
    printf("%s\n", lm_escaped_backslash_file());
    printf("%s\n", lm_escaped_quote_file());
    printf("%s\n", lm_line_escaped_file());
    printf("%d %s\n", lm_fifth(), lm_fifth_file());
    return 0;
}
