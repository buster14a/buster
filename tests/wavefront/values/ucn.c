// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// String literal escapes and prefixes (#5345): a \u or \U escape is its code point's UTF-8 sequence in a narrow or
// u8 literal and its code point in a wide one (a surrogate pair above U+FFFF in u"..."); a \x or octal escape in a
// wide literal is one whole code unit, wider than a byte; a source character in a wide literal is its code point.
// u, U and L literals initialize char16_t, char32_t and wchar_t arrays (static, thread-local, local, members,
// rows, sized and unsized), point to their code units in .rodata, and give sizeof and a folded subscript their
// elements. ucn_main.c prints each object's bytes and each function's value.
#include <uchar.h>
#include <wchar.h>

char ucn_n1[] = "\u00e9";
char ucn_n2[] = u8"\U0001F600x";
char ucn_n3[] = "a\u00e9\u20ac\U0001F600\x41\101";
wchar_t ucn_w1[] = L"\u00e9";
wchar_t ucn_w2[] = L"\xc3\xa9";
wchar_t ucn_w3[] = L"\x100";
wchar_t ucn_w4[] = L"\377\xffffffff\x7fffffff\x200000é";
unsigned short ucn_u1[] = u"\xc3\xa9";
char16_t ucn_u2[] = u"a\u00e9\U0001F600\xd800";
char16_t ucn_u3[8] = u"ab";
char16_t ucn_u4[2] = u"ab";
char16_t ucn_u5[] = u"é😀";
char32_t ucn_c1[] = U"a\u00e9\U0001F600\x110000é";
char32_t ucn_c2[3] = U"ab\U0001F600";
char16_t ucn_rows[2][3] = { u"\u00e9", u"ab" };
_Thread_local char16_t ucn_tls[] = u"\u00e9q";
struct ucn_s
{
    int a;
    char16_t s[4];
    char32_t t[3];
    wchar_t w[2];
    char n[4];
};
struct ucn_s ucn_st = { 1, u"\u00e9z", U"\U0001F600", L"\x100", "\u00e9" };
const char16_t* ucn_pu = u"\U0001F600z";
const char32_t* ucn_pU = U"\xd800é";
const wchar_t* ucn_pL = L"é\x100";
const wchar_t* ucn_pcat = L"a" "\x100" L"é";
const char* ucn_pn = "\u00e9\U0001F600";
const char16_t* ucn_parr[] = { u"é", u"\x100", u"\U0001F600" };
unsigned long ucn_sizes[] = {
    sizeof("\u00e9"), sizeof(L"\x100"), sizeof(u"\U0001F600"), sizeof(U"\U0001F600"),
    sizeof(u8"\U0001F600"), sizeof(L"\xc3\xa9"), sizeof(u"a" "\xc3\xa9"), sizeof(L"é"), sizeof(ucn_w4),
};
long ucn_folds[] = { L"\x100"[0], u"\u00e9"[0], U"\U0001F600"[0], u"\U0001F600"[1], U"\xffffffff"[0], L"\xffffffff"[0] };

// Local arrays, local pointers and wide literals in expressions; each writes its elements to out.
void ucn_local_u16(char16_t* out)
{
    char16_t l[] = u"a\u00e9\U0001F600";
    for (int i = 0; i < 5; i += 1)
    {
        out[i] = l[i];
    }
}

void ucn_local_sized(char16_t* out)
{
    char16_t l[6] = u"\u00e9";
    for (int i = 0; i < 6; i += 1)
    {
        out[i] = l[i];
    }
}

void ucn_local_u32(char32_t* out)
{
    char32_t l[] = U"a\u00e9\U0001F600\x110000";
    for (int i = 0; i < 5; i += 1)
    {
        out[i] = l[i];
    }
}

void ucn_local_wide(wchar_t* out)
{
    wchar_t l[] = L"\xc3\xa9\x100";
    for (int i = 0; i < 4; i += 1)
    {
        out[i] = l[i];
    }
}

void ucn_local_narrow(char* out)
{
    char l[] = "\u00e9\U0001F600";
    for (int i = 0; i < 7; i += 1)
    {
        out[i] = l[i];
    }
}

void ucn_local_member(char16_t* out_s, wchar_t* out_w)
{
    struct { char16_t s[4]; wchar_t w[3]; } l = { u"\U0001F600", L"\x100" };
    for (int i = 0; i < 4; i += 1)
    {
        out_s[i] = l.s[i];
    }
    for (int i = 0; i < 3; i += 1)
    {
        out_w[i] = l.w[i];
    }
}

void ucn_local_static(char16_t* out)
{
    static const char16_t s[] = u"\u00e9\U0001F600";
    for (int i = 0; i < 4; i += 1)
    {
        out[i] = s[i];
    }
}

const char16_t* ucn_ptr_u16(void)
{
    return u"\U0001F600z";
}

const wchar_t* ucn_ptr_cat(void)
{
    const wchar_t* p = L"\x100" L"\xc3\xa9";
    return p;
}

unsigned ucn_index_u16(int i)
{
    return u"\U0001F600"[i];
}

unsigned ucn_index_wide(void)
{
    return (unsigned)L"\x100"[0];
}

unsigned long ucn_sizeof_expr(void)
{
    return sizeof(L"\x100\xc3\xa9") * 100u + sizeof(u"\U0001F600") * 10u + sizeof("\u00e9");
}
