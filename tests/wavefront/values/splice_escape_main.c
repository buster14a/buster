// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object of splice_escape.c; the values suite builds this with clang.

#include <stdio.h>

static void bytes(const char* name, const void* at, unsigned long size)
{
    const unsigned char* const p = at;
    printf("%s", name);
    for (unsigned long i = 0; i < size; i++)
    {
        printf(" %02x", p[i]);
    }
    puts("");
}

extern const char se_b[];
extern const char se_n[];
extern const char se_backslash[];
extern const char se_quote[];
extern const char se_three[];
extern const char se_four[];
extern const char se_octal[];
extern const char se_hex[];
extern const char se_digits[];
extern const char se_digits_u[];
extern const char se_chain[];
extern const char se_plain[];
extern const char se_both[];
extern const char se_adjacent[];
extern const char se_u8[];
extern const unsigned short se_u[];
extern const __CHAR32_TYPE__ se_U[];
extern const __WCHAR_TYPE__ se_L[];
extern const int se_char[];
extern const char se_define[];
extern const char se_define_quote[];
extern const char se_define_fn[];
extern const char se_arg[];
extern const char se_stringize[];
extern const char se_stringize_space[];
extern const char se_stringize_glued[];
extern const char se_file[];
extern const char se_file_quote[];
extern const char se_same[];
extern const int se_header;
extern const int se_line;
extern const int se_line_same;
extern const int se_line_after;
extern const int se_define_char;
extern const int se_if;
extern const int se_skip;
extern const int se_pragma;
extern const char* const se_lane[71];
extern const __WCHAR_TYPE__* const se_lane_wide[71];
extern const char* const se_lane_quote[71];
extern const char* const se_lane_define[71];

#define NARROW(x) bytes(#x, x, __builtin_strlen((const char*)x) + 1)
#define WIDE(x) wide(#x, x, sizeof x[0])

static void wide(const char* name, const void* at, unsigned long unit)
{
    static const unsigned char zero[4];
    const unsigned char* const p = at;
    unsigned long n = 0;
    while (__builtin_memcmp(p + n, zero, unit) != 0)
    {
        n += unit;
    }
    bytes(name, at, n + unit);
}

int main(void)
{
    NARROW(se_b);
    NARROW(se_n);
    NARROW(se_backslash);
    NARROW(se_quote);
    NARROW(se_three);
    NARROW(se_four);
    NARROW(se_octal);
    NARROW(se_hex);
    NARROW(se_digits);
    NARROW(se_digits_u);
    NARROW(se_chain);
    NARROW(se_plain);
    NARROW(se_both);
    NARROW(se_adjacent);
    NARROW(se_u8);
    WIDE(se_u);
    WIDE(se_U);
    WIDE(se_L);
    bytes("se_char", se_char, 7 * sizeof(int));
    NARROW(se_define);
    NARROW(se_define_quote);
    NARROW(se_define_fn);
    NARROW(se_arg);
    NARROW(se_stringize);
    NARROW(se_stringize_space);
    NARROW(se_stringize_glued);
    NARROW(se_file);
    NARROW(se_file_quote);
    NARROW(se_same);
    printf("se_header %d\n", se_header);
    printf("se_line %d\n", se_line);
    printf("se_line_same %d\n", se_line_same);
    printf("se_line_after %d\n", se_line_after);
    printf("se_define_char %d\n", se_define_char);
    printf("se_if %d\n", se_if);
    printf("se_skip %d\n", se_skip);
    printf("se_pragma %d\n", se_pragma);
    for (int k = 0; k < 71; k++)
    {
        NARROW(se_lane[k]);
        WIDE(se_lane_wide[k]);
        NARROW(se_lane_quote[k]);
        NARROW(se_lane_define[k]);
    }
    return 0;
}
