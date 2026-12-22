// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Valid C17 numeric constants adjacent to the malformed rows of #5719, and malformed pp-numbers that preprocessing
// only spells, skips or leaves in unused macro bodies. numeric_literals_main.c prints every value; the values suite compares
// the wavefront build's output with clang's.
#define NL_STR2(x) #x
#define NL_STR(x) NL_STR2(x)
#define NL_HEX 0x1f
#define NL_OCT 077
#define NL_BIN 0b101
#define NL_SUFFIX 12ULL
#define NL_EXP 078e1
#define NL_HEX_FLOAT 0x1.8p1
#define NL_LONG_SUFFIX 2.500000000000000000000000000000000000000000000000000000000000000L
#define NL_DORMANT 0x1g

#if 0
int nl_skipped = 08 + 0x1g;
#endif

#if NL_HEX != 31 || NL_OCT != 63 || NL_BIN != 5 || NL_SUFFIX != 12
#error "valid numeric macro body"
#endif

_Static_assert(NL_HEX == 31, "valid numeric literal in a static assertion");

const char *const nl_spellings[] = {
    NL_STR(1.5x),
    NL_STR(0x1g),
    NL_STR(08),
    NL_STR(0b12),
    NL_STR(1e),
    NL_STR(0789),
    NL_STR(0x),
};

unsigned long long nl_decimal(void)
{
    return 12345678901234567890ULL + 18446744073709551615ULL - 18446744073709551615ULL;
}

unsigned long long nl_radix(void)
{
    return 0xffffffffffffffffULL + 0x00000000000000000001ULL + 0b1111111111111111111111111111111111111111111111111111111111111111ULL;
}

unsigned long long nl_suffixes(void)
{
    return 1u + 1U + 1l + 1L + 1ll + 1LL + 1ul + 1lu + 1ull + 1llu + NL_SUFFIX;
}

double nl_suffix_floats(void)
{
    return 1.5f + 2.5F + 3.5l + 4.5L + 1e3f + 2E-2 + .5e2 + 1.e2;
}

double nl_legacy_decimal(void)
{
    return 08.0 + 078e1 + 0789e1 + 00.1 + 077.1;
}

double nl_hex_floats(void)
{
    return 0x1p2 + 0x1.8p1 + 0x.8p1 + 0x1.p2 + 0x1p-3 + NL_HEX_FLOAT;
}

double nl_long_exponent(void)
{
    return 1.00000000000000000000000000000000000000000000000000000000000000e2;
}

double nl_long_no_dot(void)
{
    return 10000000000000000000000000000000000000000000000000000000000000000000000e-70;
}

long double nl_long_suffix(void)
{
    return 1.2500000000000000000000000000000000000000000000000000000000000000L;
}

long double nl_long_macro(void)
{
    return NL_LONG_SUFFIX;
}

int nl_long_types(void)
{
    return _Generic(1.00000000000000000000000000000000000000000000000000000000000000e2, double: 1, default: 0) +
           _Generic(10000000000000000000000000000000000000000000000000000000000000000000000e-70, double: 2, default: 0) +
           _Generic(1.2500000000000000000000000000000000000000000000000000000000000000L, long double: 4, default: 0) +
           _Generic(NL_LONG_SUFFIX, long double: 8, default: 0);
}

double nl_macro_exp(void)
{
    return NL_EXP;
}

int nl_after_skipped(void)
{
    return 7;
}
