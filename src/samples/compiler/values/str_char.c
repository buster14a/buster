// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `#` on a character constant gives its exact spelling, prefix and escapes included, with a `\` before each `\` and
// `"` (C17 6.10.3.2), not its value (#5448): plain, escaped (simple, octal, hex, UCN), L, u and U prefixed,
// multi-character, after a comment or a line break, inside a larger operand, as the second of two parameters, as a
// global initializer, in a function, through one more macro level and through an identity macro argument. Numbers keep
// their spelling as before.
#define STR(a) #a
#define XSTR(a) STR(a)
#define ID(a) a
#define STR2(a, b) #a "|" #b
#define RC 'q'
#define RN '\n'
#define RCW u'\x41'
#define RCL L'x'
#define RCM 'ab'
#define RCNEG '\377'
#define RCBIG L'\xffffffff'
#define RCESC '\''
#define RCHEX '\xff'

const char* sc_strs[] = {
    STR('a'),
    STR('\n'),
    STR(L'x'),
    STR(u'y'),
    STR(U'\x41'),
    STR('\\'),
    STR('"'),
    STR('\''),
    STR('\0'),
    STR('\377'),
    STR('\xff'),
    STR('\?'),
    STR('ab'),
    STR(u'\u00e9'),
    STR(U'\U0001F600'),
    STR( /* c */ 'c'),
    STR(
        'n'),
    STR(-'a'),
    STR(('a')),
    STR(1 + 'c'),
    STR([' ']),
    STR({'\t'}),
    STR('\'' + 'b'),
    STR(f('"', 1)),
    STR2('a', L'b'),
    XSTR('z'),
    STR(97),
    STR(c == 'q' ? 1 : 0),
    XSTR(RC),
    XSTR(RN),
    XSTR(RCW),
    XSTR(RCL),
    XSTR(RCM),
    XSTR(RCNEG),
    XSTR(RCBIG),
    XSTR(RCESC),
    XSTR(RCHEX),
    XSTR(ID(RC)),
    XSTR(ID(RCW)),
    XSTR(ID('z')),
    XSTR(ID('\n')),
    XSTR(ID(L'x')),
    XSTR(ID('ab')),
    XSTR(ID(ID('z'))),
    XSTR(ID(ID(L'\x41'))),
};
unsigned long sc_count = sizeof(sc_strs) / sizeof(sc_strs[0]);

const char* sc_local(int i)
{
    const char* r = STR('\t');
    if (i == 1)
    {
        r = STR(L'\\' != '"');
    }
    return r;
}
