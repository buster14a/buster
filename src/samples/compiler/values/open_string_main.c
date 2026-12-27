// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints open_string.c's values (#5894).
#include <stdio.h>

extern const char os_str[];
extern const char os_str_escape[];
extern const char os_str_wide[];
extern const char os_str_splice[];
extern const char os_str_body[];
extern const char os_str_wide_body[];
extern const char os_str_quote[];
extern const char os_str_blank_variadic[];
extern const char os_str_blank_space[];
extern const char os_splice[];
extern const char os_splice_blank[];
extern const char os_splice_blank_escape[];
extern const char os_splice_blank_body[];
extern const int os_splice_blank_wide[];
extern int os_live;
extern int os_second;
extern int os_body_second;
extern int os_after_edges;

static void show(const char* name, const char* text)
{
    printf("%s:", name);
    for (; *text != '\0'; text += 1)
    {
        printf(" %d", *text);
    }
    printf("\n");
}

int main(void)
{
    show("os_str", os_str);
    show("os_str_escape", os_str_escape);
    show("os_str_wide", os_str_wide);
    show("os_str_splice", os_str_splice);
    show("os_str_body", os_str_body);
    show("os_str_wide_body", os_str_wide_body);
    show("os_str_quote", os_str_quote);
    show("os_str_blank_variadic", os_str_blank_variadic);
    show("os_str_blank_space", os_str_blank_space);
    show("os_splice", os_splice);
    show("os_splice_blank", os_splice_blank);
    show("os_splice_blank_escape", os_splice_blank_escape);
    show("os_splice_blank_body", os_splice_blank_body);
    for (int i = 0; i < 5; i += 1)
    {
        printf("os_splice_blank_wide %d %d\n", i, os_splice_blank_wide[i]);
    }
    printf("%d %d %d %d\n", os_live, os_second, os_body_second, os_after_edges);
    return 0;
}
