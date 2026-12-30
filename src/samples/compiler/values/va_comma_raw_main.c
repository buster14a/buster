// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints va_comma_raw.c's stringized outputs and runtime values; built by clang.

#include <stdarg.h>
#include <stdio.h>

extern const char* const va_raw_strings[];
extern const int va_raw_string_count;
extern int va_if_ok;
int va_fast_logs(void);
int va_rec_values(void);
int va_counter_and_hazards(void);
int va_kept_comma(void);
int va_reinclude_logs(void);

static int hash_vargs(int tag, va_list ap)
{
    unsigned h = (unsigned)tag * 131u + 7u;
    for (;;)
    {
        int x = va_arg(ap, int);
        if (x == -999)
        {
            break;
        }
        h = h * 31u + (unsigned)(x + 17);
    }
    return (int)(h & 0x7fffffffu);
}

int va_log_sink(int tag, ...)
{
    va_list ap;
    va_start(ap, tag);
    int r = hash_vargs(tag, ap);
    va_end(ap);
    return r;
}

int va_str_sink(const char* text, int tag, ...)
{
    unsigned h = (unsigned)tag * 53u + 11u;
    for (const char* p = text; *p != '\0'; p += 1)
    {
        h = h * 33u + (unsigned)(unsigned char)*p;
    }
    va_list ap;
    va_start(ap, tag);
    int r = hash_vargs((int)(h & 0x7fffffffu), ap);
    va_end(ap);
    return r;
}

int va_rec_sink(int tag, ...)
{
    va_list ap;
    va_start(ap, tag);
    int r = hash_vargs(tag * 3 + 5, ap);
    va_end(ap);
    return r;
}

int main(void)
{
    for (int i = 0; i < va_raw_string_count; i += 1)
    {
        printf("str %d [%s]\n", i, va_raw_strings[i]);
    }
    printf("if %d\n", va_if_ok);
    printf("fast %d\n", va_fast_logs());
    printf("rec %d\n", va_rec_values());
    printf("ctr %d\n", va_counter_and_hazards());
    printf("kept %d\n", va_kept_comma());
    printf("reinc %d\n", va_reinclude_logs());
    return 0;
}
