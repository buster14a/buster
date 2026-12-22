// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the `__VA_OPT__` fixture's strings and values; the values suite builds this with clang.

#include <stdarg.h>
#include <stdio.h>

extern const char* const vo_strings[];
extern const int vo_string_count;
extern const char* const vo_paste_strings[];
extern const int vo_paste_count;
extern const char* const vo_space_strings[];
extern const int vo_space_count;
extern const char* const vo_mix_strings[];
extern const int vo_mix_count;
extern int vo_if_ok;
extern int vo_values[];
extern int vo_one[];
extern int vo_pred[];
extern int vo_pred_count;
extern int vo_c0;
extern int vo_c1;
extern int vo_c2;
extern int vo_c3;
extern int vo_c4;
extern int vo_pc0;
extern int vo_pc1;
extern int vo_pc2;
extern int vo_twice;
int vo_logs(void);

int vo_sink(const char* fmt, ...)
{
    char out[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out, sizeof(out), fmt, ap);
    va_end(ap);
    printf("sink [%s] %d\n", out, n);
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += (unsigned char)out[i];
    }
    return sum;
}

static void print_strings(const char* name, const char* const* s, int n)
{
    for (int i = 0; i < n; i += 1)
    {
        printf("%s %d [%s]\n", name, i, s[i]);
    }
}

int main(void)
{
    print_strings("base", vo_strings, vo_string_count);
    print_strings("paste", vo_paste_strings, vo_paste_count);
    print_strings("space", vo_space_strings, vo_space_count);
    print_strings("mix", vo_mix_strings, vo_mix_count);
    printf("logs %d\n", vo_logs());
    printf("if %d\n", vo_if_ok);
    for (int i = 0; i < 7; i += 1)
    {
        printf("value %d %d\n", i, vo_values[i]);
    }
    printf("one %d %d\n", vo_one[0], vo_one[1]);
    for (int i = 0; i < vo_pred_count; i += 1)
    {
        printf("pred %d %d\n", i, vo_pred[i]);
    }
    printf("counter %d %d %d %d %d\n", vo_c0, vo_c1, vo_c2, vo_c3, vo_c4);
    printf("predctr %d %d %d\n", vo_pc0, vo_pc1, vo_pc2);
    printf("twice %d\n", vo_twice);
    return 0;
}
