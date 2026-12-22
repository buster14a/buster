// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Character constants left by #5419 (#5451): a prefixed constant of one character without an escape, u'a' and U'a',
// which the lexer's 3-byte path read as an int, takes its prefix's type: u'' is char16_t (unsigned short) and U''
// char32_t (unsigned int). Each sits in expressions, sizeof, _Generic, case labels, static initializers, enumerators
// and #if, after a token and at the start of a line, where clang's values are the oracle; char_residual_main.c prints
// them. Static initializers and case labels fold unsigned int arithmetic as signed whatever its operands (97u - 98
// is -1), so they hold no U'' arithmetic. A negative constant in a macro body (CR_NEG) is read sign-extended in long
// array elements, packed or not, and in #if, with bodies of one token and more. The values suite also compiles u8'a' and prefixed constants holding a byte that is
// not UTF-8, which clang refuses and which must fail, and a generated unit whose plain constants hold such a byte,
// which is a negative char.
#define CR_U16 u'a'
#define CR_U32 U'z'
// A negative plain constant in a macro body is a negative INT token there; a long array element and #if read it
// sign-extended.
#define CR_NEG '\377'
#define CR_NEG_PAREN ('\377')
#define CR_NEG_MINUS -'\377'
#define CR_NEG_SUM (1 + '\200')
#define CR_NEG_TAIL '\377' + 0

int cr_types(int i)
{
    int r = 0;
    switch (i)
    {
    case 0: r = (int)sizeof u'a'; break;
    case 1: r = (int)sizeof U'a'; break;
    case 2: r = (int)sizeof L'a'; break;
    case 3: r = (int)sizeof(u'b'); break;
    case 4: r = (int)(sizeof U'~' + sizeof u'~'); break;
    case 5: r = _Generic(u'a', unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 6: r = _Generic(U'a', unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 7: r = _Generic(L'a', unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 8: r = U'a' - 98 < 0; break;
    case 9: r = u'a' - 98 < 0; break;
    case 10: r = L'a' - 98 < 0; break;
    case 11: r = (int)(U'a' - 98 > 1000u); break;
    case 12: r = (int)sizeof(U'a' + 0L); break;
    case 13: r = (int)sizeof CR_U16; break;
    case 14: r = _Generic(CR_U32, unsigned short: 1, int: 2, unsigned int: 3, default: 4); break;
    case 15: r = (int)sizeof(-u'a'); break;
    case 16: r = -U'a' > 0; break;
    case 17: r = (int)sizeof(u'a' ? U'b' : 0); break;
    default: r = -1; break;
    }
    return r;
}

int cr_types_count(void)
{
    return 18;
}

long cr_expr(int i)
{
    long r = 0;
    switch (i)
    {
    case 0: r = u'a'; break;
    case 1: r = U'a'; break;
    case 2: r = L'a'; break;
    case 3: r = -u'a'; break;
    case 4: r = -U'a'; break;
    case 5: r = U'a' - 98; break;
    case 6: r = u'a' - 98; break;
    case 7: r=u'z'; break;
    case 8: r=(U'0'); break;
    case 9: r = 1,U'1'; break;
    case 10: r = CR_U16 + CR_U32; break;
    case 11: r = u' '; break;
    case 12: r = U'"' + u'?'; break;
    default: r = -12345; break;
    }
    return r;
}

int cr_expr_count(void)
{
    return 13;
}

int cr_case(long v)
{
    int r = 0;
    switch (v)
    {
    case u'a': r = 1; break;
    case U'b': r = 2; break;
    case L'c': r = 3; break;
    default: r = -1; break;
    }
    return r;
}

const long cr_init_long[] = { u'a', U'b', L'c', u'a' - 98, U'~', 0 };
const unsigned short cr_init_ushort[] = { u'a', u'~', U'b' };
enum
{
    CR_E_U = u'a',
    CR_E_N = u'a' - 98,
};
const int cr_init_enums[] = { CR_E_U, CR_E_N };

const long cr_neg_long[] = { CR_NEG, 1, CR_NEG_PAREN, CR_NEG_MINUS, CR_NEG_SUM, CR_NEG_TAIL, 2 };
const long cr_neg_run[] = {
    CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG, CR_NEG,
    CR_NEG, CR_NEG, CR_NEG, 3, CR_NEG, 4,
};
const unsigned long cr_neg_ulong[] = { CR_NEG, 5 };
const long long cr_neg_llong[] = { 6, CR_NEG, 7 };
const int cr_neg_int[] = { CR_NEG, 8 };
const short cr_neg_short[] = { CR_NEG, 9 };
const long cr_neg_scalar = CR_NEG;

long cr_neg_local(int i)
{
    const long l[] = { CR_NEG, 10, CR_NEG };
    return l[i];
}

// #if reads the same constants through the preprocessor: each condition is true under clang and sets a bit.
unsigned cr_pp(void)
{
    unsigned r = 0;
#if u'a' == 97 && U'a' == 97
    r |= 1u << 0;
#endif
#if U'a' - 98 > 0
    r |= 1u << 1;
#endif
#if CR_U32 - 123 > 0
    r |= 1u << 2;
#endif
#if CR_NEG < 0 && CR_NEG == -1
    r |= 1u << 3;
#endif
#if CR_NEG_PAREN < 0
    r |= 1u << 4;
#endif
#if CR_NEG_MINUS == 1
    r |= 1u << 5;
#endif
#if CR_NEG_SUM == -127
    r |= 1u << 6;
#endif
#if CR_NEG_TAIL < 0 && (CR_NEG_TAIL) * 2 == -2
    r |= 1u << 7;
#endif
#if CR_NEG_PAREN + CR_NEG_MINUS == 0
    r |= 1u << 8;
#endif
    return r;
}
