// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `#` on a string literal keeps its encoding prefix (C17 6.10.3.2), with the operand's spacing (#5448): L, u, U and u8,
// with escapes, after `(`, an identifier, a space or another piece, through one more macro level, from a replacement
// list and an expanded operand, in a global initializer and in a function.
#define STR(a) #a
#define XSTR(a) STR(a)
#define ID(a) a
#define WIDE L"w"
#define U8STR u8"y"
#define USTR u"x"
#define USTR2 U"z"
#define CALL STR(L"c")

const char* sp_strs[] = {
    STR(L"w"),
    STR(u8"s"),
    STR(u"a\"b"),
    STR(U"\\x"),
    STR("plain"),
    STR(f(L"x", "y")),
    STR(f( u"x" )),
    STR(x L"y"),
    STR(ML"y"),
    STR(L"a" "b"),
    STR("a" U"b"),
    XSTR(L"z"),
    XSTR(WIDE),
    XSTR(ID(u"k")),
    XSTR(u8"q"),
    CALL,
    XSTR(U8STR),
    XSTR(USTR),
    XSTR(USTR2),
    XSTR(ID(U8STR)),
};
unsigned long sp_count = sizeof(sp_strs) / sizeof(sp_strs[0]);

const char* sp_local(void)
{
    return STR(g(U"\t", 1));
}
