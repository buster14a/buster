// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// In a process that compiles one small file a #define only waits, noted by its name's hash, until something names it (docs/commands/wavefront-preprocessor.md).
// So everything that names a macro for the first time is here, and what happened to the macro before. clang and gcc agree on each value.
#include <limits.h>

// Defined again with the same text, removed before its first use, and defined with another text then.
#define PP_L_SAME 1 + 2
#define PP_L_SAME 1 + 2
#define PP_L_GONE 11
#undef PP_L_GONE
#define PP_L_OTHER 12
#undef PP_L_OTHER
#define PP_L_OTHER 13
#define PP_L_TWICE 14
#undef PP_L_TWICE
#undef PP_L_TWICE
enum { PP_L_GONE = 21 };
const int pp_late_again[] = { PP_L_SAME, PP_L_GONE, PP_L_OTHER, sizeof(int) == 4 ? PP_L_SAME * 3 : 0 };

// The first to name them is a condition.
#define PP_L_IFDEF
#define PP_L_IF 7
#define PP_L_IF_CALL(x) ((x) > 3)
#define PP_L_NOT 0
#define PP_L_CHAIN PP_L_CHAIN_1
#define PP_L_CHAIN_1 PP_L_CHAIN_2
#define PP_L_CHAIN_2 5
const int pp_late_conditions[] = {
#ifdef PP_L_IFDEF
    1,
#endif
#if PP_L_IF == 7 && PP_L_IF_CALL(4) && !PP_L_IF_CALL(3)
    2,
#endif
#if PP_L_NOT || PP_L_CHAIN != 5
    3,
#elif defined PP_L_CHAIN_2 && !defined PP_L_CHAIN_3
    4,
#endif
#if PP_L_UNKNOWN
    5,
#endif
#ifndef PP_L_GONE
    6,
#endif
    INT_MAX == 2147483647,
};

// The first to name them is a text, an argument, a name that ## makes, # that spells one, or a macro's own text.
#define PP_L_IN_TEXT 31
#define PP_L_TEXT(x) (x + PP_L_IN_TEXT)
#define PP_L_IN_ARGUMENT 32
#define PP_L_JOIN(a, b) a##b
#define PP_L_MADE_NAME 33
#define PP_L_SPELL(x) #x
#define PP_L_SPELL_ALL(x) PP_L_SPELL(x)
#define PP_L_SPELLED 34
#define PP_L_ITSELF PP_L_ITSELF
#define PP_L_CALLED(x) ((x) * 2)
#define PP_L_LIST(...) __VA_ARGS__
#define PP_L_FIRST(a, ...) a
static int PP_L_ITSELF = 35;
static int PP_L_CALLED_later(int x)
{
    return x + 1;
}
int pp_late_texts(int k)
{
    int (*PP_L_CALLED)(int) = PP_L_CALLED_later; // without a list behind it that is no call
    int values[] = { PP_L_TEXT(1), PP_L_JOIN(PP_L_MADE, _NAME), PP_L_FIRST(PP_L_LIST(PP_L_IN_ARGUMENT, 0), 1), PP_L_ITSELF, PP_L_CALLED(4), (PP_L_CALLED)(4) };
    return k < (int)(sizeof(values) / sizeof(values[0])) ? values[k] : -1;
}
const char* const pp_late_spelled[] = { PP_L_SPELL(PP_L_SPELLED), PP_L_SPELL_ALL(PP_L_SPELLED), PP_L_SPELL_ALL(PP_L_LIST(PP_L_SAME + PP_L_UNKNOWN)) };

// Pushed and popped before anything else names them.
#define PP_L_PUSHED 41
#pragma push_macro("PP_L_PUSHED")
#undef PP_L_PUSHED
#define PP_L_PUSHED 42
const int pp_late_pushed = PP_L_PUSHED;
#pragma pop_macro("PP_L_PUSHED")
const int pp_late_popped = PP_L_PUSHED;
#define PP_L_KEPT 43
#pragma push_macro("PP_L_KEPT")
#pragma push_macro("PP_L_NONE")
#undef PP_L_KEPT
#define PP_L_NONE 44
#pragma pop_macro("PP_L_KEPT")
#pragma pop_macro("PP_L_NONE")
#ifndef PP_L_NONE
enum { PP_L_NONE = 45 };
#endif
const int pp_late_kept[] = { PP_L_KEPT, PP_L_NONE };

// A keyword's, a builtin's and a predefined macro's name, a line and a count, whose values are those of the use, and a text over several lines.
#define PP_L_LINE __LINE__
#define PP_L_COUNT __COUNTER__
#define PP_L_LONG \
    50 + \
    1 /* and
    more */ + 2
#define inline
#define short long
#undef __STDC_VERSION__
#define __STDC_VERSION__ 1
static inline short pp_late_long(void)
{
    return (short)sizeof(short);
}
const int pp_late_own[] = {
    PP_L_LINE,
    PP_L_LINE - __LINE__,
    PP_L_COUNT, PP_L_COUNT, __STDC_VERSION__, PP_L_LONG,
};
long pp_late_keyword(void)
{
    return (long)pp_late_long();
}

// Names of all lengths, whose hashes come from different loops, and one that only starts like another.
#define A 60
#define AB 61
#define PP_L_1234567 62
#define PP_L_12345678 63
#define PP_L_A_NAME_OF_MORE_THAN_THIRTY_TWO_BYTES 64
#define PP_L_A_NAME_OF_MORE_THAN_THIRTY_TWO_BYTES_AND_OF_MORE_THAN_SIXTY_FOUR_BYTES 65
const int pp_late_lengths[] = { A, AB, PP_L_1234567, PP_L_12345678, PP_L_A_NAME_OF_MORE_THAN_THIRTY_TWO_BYTES, PP_L_A_NAME_OF_MORE_THAN_THIRTY_TWO_BYTES_AND_OF_MORE_THAN_SIXTY_FOUR_BYTES };
