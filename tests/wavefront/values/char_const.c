// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Character constants (#5419): wide \x and octal escapes are one code unit of the prefix's width, \u, \U and UTF-8
// source characters their code point, a plain constant of one character a signed char and of more its last four
// bytes, u'' is an unsigned short, U'' an unsigned int and L'' an int. Each reading in expressions, case labels,
// static initializers, macro bodies and #if, where clang's values are the oracle; char_const_main.c prints them.
// check.sh also compiles one-line units that clang refuses and that must fail with a diagnostic. A negative constant
// in a macro body is right in expressions and scalar initializers; in 8-byte array elements and in #if of a body of
// more tokens it is not yet (#5451), so those rows are left out.
#define M_WIDE_HEX L'\x12345'
#define M_UCN u'\u00e9'
#define M_NEG '\377'
#define M_NEG_PAREN ('\xff')
#define M_MINUS -'\377'
#define M_U32 U'\U0001F600'
#define M_MULTI 'abcd'
#define M_UNUSED_BAD '\x100'

long cc_expr(int i)
{
    long r = 0;
    switch (i)
    {
    case 0: r = L'\x100'; break;
    case 1: r = L'\x12345'; break;
    case 2: r = L'\777'; break;
    case 3: r = L'\u00e9'; break;
    case 4: r = u'\u00e9'; break;
    case 5: r = U'\U0001F600'; break;
    case 6: r = L'é'; break;
    case 7: r = u'é'; break;
    case 8: r = '\377'; break;
    case 9: r = '\xff'; break;
    case 10: r = 'ab'; break;
    case 11: r = 'abcd'; break;
    case 12: r = 'abcde'; break;
    case 13: r = '\377\377'; break;
    case 14: r = '\377\377\377\377'; break;
    case 15: r = U'😀'; break;
    case 16: r = L'😀'; break;
    case 17: r = U'é'; break;
    case 18: r = u'\xffff'; break;
    case 19: r = L'\xffffffff'; break;
    case 20: r = U'\xffffffff'; break;
    case 21: r = u'\777'; break;
    case 22: r = '\e'; break;
    case 23: r = '\E'; break;
    case 24: r = '\X41'; break;
    case 25: r = '\x041'; break;
    case 26: r = '\x0000041'; break;
    case 27: r = '\u0024'; break;
    case 28: r = '\u0040'; break;
    case 29: r = '\u0060'; break;
    case 30: r = '\x7f'; break;
    case 31: r = '\177'; break;
    case 32: r = '\200'; break;
    case 33: r = '\x80'; break;
    case 34: r = '\0'; break;
    case 35: r = '\''; break;
    case 36: r = '\\'; break;
    case 37: r = '\?'; break;
    case 38: r = '"'; break;
    case 39: r = 'a\0'; break;
    case 40: r = '\a\b'; break;
    case 41: r = 'ab\x80'; break;
    case 42: r = u'a'; break;
    case 43: r = U'a'; break;
    case 44: r = L'a'; break;
    case 45: r = L'\0'; break;
    case 46: r = u'\uffff'; break;
    case 47: r = U'\U0010FFFF'; break;
    case 48: r = L'\x1\
00'; break;
    case 49: r = u'\u00\
e9'; break;
    case 50: r = M_WIDE_HEX; break;
    case 51: r = M_UCN; break;
    case 52: r = M_NEG; break;
    case 53: r = M_NEG_PAREN; break;
    case 54: r = M_MINUS; break;
    case 55: r = M_U32; break;
    case 56: r = M_MULTI; break;
    case 57: r = '\n' + '\t' * 2 + '\r' * 3 + '\v' * 5 + '\f' * 7 + '\x41' * 11 + '\101' * 13; break;
    case 58: r = 'z' - 'a'; break;
    default: r = -12345; break;
    }
    return r;
}

int cc_count(void)
{
    return 60;
}

int cc_case(long v)
{
    int r = 0;
    switch (v)
    {
    case L'\x100': r = 1; break;
    case L'\x12345': r = 2; break;
    case u'\u00e9': r = 3; break;
    case U'\U0001F600': r = 4; break;
    case '\377': r = 5; break;
    case 'ab': r = 6; break;
    case M_WIDE_HEX + 1: r = 7; break;
    case '\377\377': r = 8; break;
    case L'\xfffffffe': r = 9; break;
    default: r = -1; break;
    }
    return r;
}

const long cc_init_long[] = { L'\x100', L'\x12345', L'\777', u'\u00e9', U'\U0001F600', L'é', '\377', '\xff', 'ab', 'abcd', '\377\377\377\377', L'\xffffffff', U'\xffffffff', M_UCN, M_WIDE_HEX, M_U32, 0 };
const int cc_init_int[] = { '\377', '\x80', u'\xffff', U'\xffffffff', L'\x80000000', 'abcde' };
const short cc_init_short[] = { '\377', u'\xffff', L'é', U'😀' };
const unsigned short cc_init_ushort[] = { u'\u00e9', u'\xffff', '\377' };
const signed char cc_init_schar[] = { '\377', '\x80', L'\x17f' };
const long cc_scalar_a = '\377';
const unsigned long cc_scalar_b = '\377';
const long cc_scalar_c = U'\xffffffff';
const long cc_scalar_d = u'\xffff' * 2;
const long cc_scalar_e = -L'\xffffffff';
const struct
{
    long x;
    unsigned short y;
    char z;
    unsigned int w;
} cc_init_struct = { '\377', u'\xfffe', '\xfe', U'\x80000000' };
const long cc_init_long_run[] = { '\377', '\x80', '\x81', '\x82', '\x83', '\x84', '\x85', '\x86', '\x87', '\x88', '\x89', '\x8a', '\x8b', '\x8c', '\x8d', '\x8e', '\x8f', 1, 2 };
const long cc_init_enum[] = { sizeof(char[u'\x10']), sizeof(char[L'\x100']) };
enum
{
    CC_E_NEG = '\377',
    CC_E_WIDE = L'\x12345',
    CC_E_U16 = u'\uffff',
};
const int cc_init_enums[] = { CC_E_NEG, CC_E_WIDE, CC_E_U16 };

// Types: u'' is char16_t (unsigned short), U'' char32_t (unsigned int), L'' and plain ones int. A prefixed constant
// of one character without an escape keeps the lexer's hot path, which leaves its type int (#5451), so
// these are spelled with an escape.
int cc_types(int i)
{
    int r = 0;
    switch (i)
    {
    case 0: r = (int)sizeof u'\x61'; break;
    case 1: r = (int)sizeof U'\x61'; break;
    case 2: r = (int)sizeof L'a'; break;
    case 3: r = (int)sizeof 'a'; break;
    case 4: r = (int)sizeof u'\u00e9'; break;
    case 5: r = (int)sizeof(u'é'); break;
    case 6: r = _Generic(u'\x61', unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 7: r = _Generic(U'\x61', unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 8: r = _Generic(L'a', unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 9: r = _Generic('a', unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 10: r = _Generic(u'\xffff', unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 11: r = _Generic(U'\U0001F600', unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 12: r = U'\x61' - 98 < 0; break;
    case 13: r = u'\x61' - 98 < 0; break;
    case 14: r = L'a' - 98 < 0; break;
    case 15: r = U'\xffffffff' > 0; break;
    case 16: r = L'\xffffffff' > 0; break;
    case 17: r = '\377' < 0; break;
    case 18: r = (int)sizeof M_UCN; break;
    case 19: r = (int)sizeof M_U32; break;
    case 20: r = _Generic(M_UCN, unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 21: r = (int)sizeof(U'\x61' + 0L); break;
    case 22: r = (int)(U'\x61' - 98 > 1000u); break;
    default: r = -1; break;
    }
    return r;
}

int cc_types_count(void)
{
    return 23;
}

// #if: each condition is true under clang and sets a bit.
unsigned cc_pp(void)
{
    unsigned r = 0;
#if L'\x100' == 256
    r |= 1u << 0;
#endif
#if u'\u00e9' == 0xe9
    r |= 1u << 1;
#endif
#if '\377' < 0
    r |= 1u << 2;
#endif
#if '\xff' == -1
    r |= 1u << 3;
#endif
#if U'\xffffffff' > 0
    r |= 1u << 4;
#endif
#if L'\xffffffff' < 0
    r |= 1u << 5;
#endif
#if 'ab' == 24930 && 'abcd' == 0x61626364
    r |= 1u << 6;
#endif
#if '\377\377\377\377' == -1
    r |= 1u << 7;
#endif
#if L'é' == 233 && u'é' == 233 && U'😀' == 0x1F600
    r |= 1u << 8;
#endif
#if u'a' - 98 > 0
    r |= 1u << 9;
#endif
#if L'a' - 98 < 0
    r |= 1u << 10;
#endif
#if M_NEG < 0 && M_NEG == -1
    r |= 1u << 11;
#endif
#if M_NEG_PAREN
    r |= 1u << 12;
#endif
#if M_MINUS
    r |= 1u << 13;
#endif
#if M_WIDE_HEX == 0x12345 && M_UCN == 0xe9 && M_U32 == 0x1F600
    r |= 1u << 14;
#endif
#if M_UCN - 0xea > 0
    r |= 1u << 15;
#endif
#if '\e' == 27 && '\X41' == 0x583431 && '\x041' == 'A'
    r |= 1u << 16;
#endif
#if '\x80' < 0 && '\200' < 0 && '\x7f' > 0
    r |= 1u << 17;
#endif
#if U'\U0010FFFF' == 0x10FFFF && u'\uffff' == 0xffff
    r |= 1u << 18;
#endif
    return r;
}
