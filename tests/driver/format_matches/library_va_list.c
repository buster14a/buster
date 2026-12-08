// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The C library's va_list printfs (#4491): each is a builtin whose format clang checks with no data argument.
typedef struct _IO_FILE FILE;
typedef __builtin_va_list va_list;
typedef __SIZE_TYPE__ size_t;
int vprintf(const char* restrict, va_list);
int vfprintf(FILE* restrict, const char* restrict, va_list) __attribute__((nonnull(1)));
int vsprintf(char* restrict, const char* restrict, va_list);
int vsnprintf(char* restrict, size_t, const char* restrict, va_list);

int conversion(FILE* f, va_list ap)
{
    return vfprintf(f, "%y", ap);
}

int conversions(char* buffer, va_list ap)
{
    return vprintf("%d %y\n", ap) + vsprintf(buffer, "%q", ap) + vsnprintf(buffer, 8, "%k %s", ap);
}

int unchecked(FILE* f, const char* format, va_list ap)
{
    return vfprintf(f, "%d %s %d", ap) + vprintf(format, ap) + vfprintf(f, "%s %%", ap);
}

int explicit(char* buffer, va_list ap)
{
    return __builtin_vsprintf(buffer, "%w", ap) + __builtin_vprintf("%1$d %d", ap);
}
