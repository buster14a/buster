// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: the compiler's units declare a module's entry points as `inline __attribute__((noinline))` in each unit
// that isn't the module's home (main.c's BUSTER_ELSEWHERE): every file-scope declaration of the name has `inline` and
// no storage class, so its definition is a C99 inline one (C99 6.7.4p7). clang emits nothing for it, and the unit's
// calls are to the home's external definition; the tape path compiles the body under a local symbol of its own.
#define ELSEWHERE inline __attribute__((noinline))

ELSEWHERE __attribute__((unused)) long count_spaces(const char* text, long length);
ELSEWHERE __attribute__((unused)) int column_width(unsigned code_point);
ELSEWHERE int unused_entry(int x);

long measure(const char* text, long length)
{
    return count_spaces(text, length) + column_width(65u);
}

ELSEWHERE long count_spaces(const char* text, long length)
{
    long spaces = 0;
    for (long i = 0; i < length; i += 1)
    {
        spaces += text[i] == ' ';
    }
    return spaces;
}

int wide(unsigned code_point)
{
    // A block's declaration isn't one of those the rule counts: the definition below stays an inline one.
    extern int column_width(unsigned code_point);
    return column_width(code_point) > 1;
}

ELSEWHERE int column_width(unsigned code_point)
{
    return code_point < 0x1100u ? 1 : 2;
}
