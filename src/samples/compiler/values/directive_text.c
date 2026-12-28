// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Strings in the directives whose text is copied before it is lexed (#6240): `#line N "file"`, `#include MACRO`, and #if
// and #elif lines with a splice, one of them too long for the stack's buffers. A string's scan loads 64 bytes at a
// time, so the copy needs written bytes behind its text: the msan gate compiles this unit.
#define DT_HEADER "directive_text.h"
#define DT_SAME(name) name

#define DT_VALUE 11
#define dt_header dt_macro_include
#include DT_HEADER

#define DT_VALUE 22
#define dt_header dt_call_include
#include DT_SAME("directive_text.h")

int dt_if(void)
{
#if \
    __has_include("directive_text.h")
    return 1;
#else
    return 2;
#endif
}

int dt_elif(void)
{
#if __has_include("directive_text_missing.h") || \
    __has_include("directive_text_missing_too.h")
    return 1;
#elif defined(DT_HEADER) && \
    __has_include("directive_text.h")
    return 2;
#else
    return 3;
#endif
}

int dt_long_if(void)
{
#if \
    __has_include("directive_text_missing_00.h") || \
    __has_include("directive_text_missing_01.h") || \
    __has_include("directive_text_missing_02.h") || \
    __has_include("directive_text_missing_03.h") || \
    __has_include("directive_text_missing_04.h") || \
    __has_include("directive_text_missing_05.h") || \
    __has_include("directive_text_missing_06.h") || \
    __has_include("directive_text_missing_07.h") || \
    __has_include("directive_text_missing_08.h") || \
    __has_include("directive_text_missing_09.h") || \
    __has_include("directive_text_missing_10.h") || \
    __has_include("directive_text_missing_11.h") || \
    __has_include("directive_text.h")
    return 1;
#else
    return 2;
#endif
}

// The header of a __has_include behind macros (#6208): one bit for each condition that holds.
#define DT_MISSING "directive_text_missing.h"
#define DT_ANGLED <stddef.h>
#define DT_NAMES(x) <x.h>
#define DT_SPELL(x) #x
#define DT_SAME(x) x
#define DT_BEHIND DT_SAME(DT_ANGLED)
int dt_has_macro(void)
{
    int found = 0;
#if __has_include(DT_HEADER)
    found |= 1;
#endif
#if __has_include(DT_MISSING)
    found |= 2;
#endif
#if __has_include(DT_ANGLED) && !__has_include(DT_MISSING)
    found |= 4;
#endif
#if __has_include(DT_NAMES(stddef))
    found |= 8;
#endif
#if __has_include(DT_NAMES(directive_text_missing))
    found |= 16;
#endif
#if __has_include(DT_SPELL(directive_text.h))
    found |= 32;
#endif
#if 0
#elif defined(DT_HEADER) && __has_include(DT_BEHIND)
    found |= 64;
#endif
#if __has_include_next(DT_ANGLED)
    found |= 128;
#endif
    return found;
}

#line 500 "directive.c"
int dt_line(void) { return __LINE__; }
const char* dt_file(void) { return __FILE__; }
#line 70 "a_name_of_more_than_sixty_four_bytes_so_that_its_scan_takes_a_second_load.c"
int dt_long_line(void) { return __LINE__; }
const char* dt_long_file(void) { return __FILE__; }
