// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Attributes whose arguments and subjects clang takes (#4351): the path keeps the unit, warnings enabled.
typedef unsigned long size_t;
__attribute__((alloc_size(1), malloc)) void *make(size_t n);
__attribute__((alloc_size(1, 2))) void *make_array(size_t count, size_t size);
__attribute__((alloc_align(2))) void *make_aligned(size_t n, size_t align);
__attribute__((format_arg(1))) const char *translate(const char *text);
extern char *gettext(const char *msgid) __attribute__((__format_arg__(1)));
__attribute__((cold, noreturn)) void fail(void);
__attribute__((sentinel)) void list(int first, ...);
__attribute__((sentinel(0, 1))) void list_too(int first, ...);
__attribute__((format(printf, 1, 2))) int say(const char *format, ...);
__attribute__((format(strftime, 1, 0))) size_t when(const char *format);
__attribute__((error("never called"))) void never(void);
typedef unsigned int narrow __attribute__((mode(HI)));
static int quiet __attribute__((unused));

__attribute__((hot)) static long twice(long x)
{
    return 2 * x;
}

__attribute__((no_sanitize("address", "undefined"))) static long plain(long x)
{
    return x + 1;
}

__attribute__((const)) static long square(long x)
{
    return x * x;
}

long run(long x)
{
    narrow n = (narrow)x;
    return twice(x) + plain(x) + square(x) + n;
}
