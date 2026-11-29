// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define RECOVERED_MESSAGE "macro\xg" "tail"
void marked(void) __attribute__((deprecated(RECOVERED_MESSAGE)));
void wide(void) __attribute__((deprecated(L"wide\xg")));
void utf8(void) __attribute__((deprecated(u8"utf8\xg")));
void utf16(void) __attribute__((deprecated(u"utf16\xg")));
void utf32(void) __attribute__((deprecated(U"utf32\xg")));
void named(void) __attribute__((deprecated("\x" "\N{LATIN SMALL LETTER A}")));
void named_before(void) __attribute__((deprecated("\N{LATIN SMALL LETTER A}" "\x")));
void use(void)
{
    marked();
    wide();
    utf8();
    utf16();
    utf32();
    named();
    named_before();
}
