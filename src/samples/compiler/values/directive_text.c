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

// Redefining, undefining and push/popping built-in #if queries and testing `defined` (#6418).
#define DT_DISCARD(x) 1
int dt_has_redef(void)
{
    int mask = 0;
#ifdef defined
    mask |= 1;
#endif
#ifndef defined
    mask |= 2;
#endif
#if defined(defined)
    mask |= 4;
#endif
#if DT_DISCARD(defined) && DT_DISCARD(__has_feature)
    mask |= 8;
#endif
#pragma push_macro("defined")
#pragma pop_macro("defined")

#pragma push_macro("__has_feature")
#define __has_feature(x) 1
#if __has_feature(zzz)
    mask |= 16;
#endif
#if defined(__has_feature) && !__has_feature
    mask |= 32;
#endif
#undef __has_feature
#ifdef __has_feature
    mask |= 64;
#endif
#if __has_feature
    mask |= 128;
#endif
#pragma pop_macro("__has_feature")
#if __has_feature(c_static_assert) && !__has_feature(zzz)
    mask |= 256;
#endif

#pragma push_macro("__has_extension")
#define __has_extension(x) 0
#if !__has_extension(c_static_assert)
    mask |= 512;
#endif
#pragma pop_macro("__has_extension")

#pragma push_macro("__has_attribute")
#define __has_attribute(x) 1
#if __has_attribute(zzz)
    mask |= 1024;
#endif
#pragma pop_macro("__has_attribute")

#pragma push_macro("__has_builtin")
#define __has_builtin 7
#if __has_builtin == 7
    mask |= 2048;
#endif
#pragma pop_macro("__has_builtin")

#pragma push_macro("__has_include")
#define __has_include(x) 1
#if __has_include("no/such/file_6418.h") && __has_include()
    mask |= 4096;
#endif
#pragma pop_macro("__has_include")
#if __has_include("directive_text.h") && !__has_include("no/such/file_6418.h")
    mask |= 8192;
#endif

#pragma push_macro("__has_include_next")
#define __has_include_next(x) 1
#if __has_include_next(<no/such/file_6418.h>)
    mask |= 16384;
#endif
#pragma pop_macro("__has_include_next")

#pragma push_macro("__has_c_attribute")
#define __has_c_attribute(x) 1
#if __has_c_attribute(zzz)
    mask |= 32768;
#endif
#pragma pop_macro("__has_c_attribute")
    return mask;
}
