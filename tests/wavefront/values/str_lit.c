// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `#` on a literal keeps its exact spelling (C17 6.10.3.2), at every macro level (#5448): suffixed and wide integers,
// floating constants and character constants that the engine keeps in its literal pools (u, U, negative), written in
// an argument, in a replacement list, through an expanded operand and through a suffix token paste, in a global
// initializer and in a function.
#define STR(a) #a
#define XSTR(a) STR(a)
#define ID(a) a
#define BIG 100000000000
#define HEXUL 0x10ul
#define FLT 1.5e-3f
#define FHEX 0x1p-3
#define UWIDE u'\x41'
#define CAT(a, b) a##b

const char* sl_strs[] = {
    STR(1u),
    STR(100000000000),
    STR(10ULL),
    STR(0x7fffffffffffffffLL),
    STR(1.5f),
    STR(1e-3f),
    STR(0x1p-3),
    STR(3.14159265358979),
    STR(.5L),
    STR(u'\x41'),
    STR('\377'),
    STR(U'\U0001F600'),
    STR(L'\xffffffff'),
    STR(f(1u, 2.0f)),
    XSTR(BIG),
    XSTR(HEXUL),
    XSTR(FLT),
    XSTR(ID(1u)),
    XSTR(ID(2.5e+3)),
    XSTR(ID(u'\x41')),
    XSTR(FHEX),
    XSTR(UWIDE),
    XSTR(ID(HEXUL)),
    XSTR(ID(FLT)),
    XSTR(ID(UWIDE)),
    XSTR(CAT(1, u)),
    XSTR(CAT(1, LL)),
    XSTR(CAT(0x10, ul)),
};
unsigned long sl_count = sizeof(sl_strs) / sizeof(sl_strs[0]);

const char* sl_local(void)
{
    return XSTR(ID(0xffffffffu) + FLT);
}
