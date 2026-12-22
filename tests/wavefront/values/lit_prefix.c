// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// String literals and character constants whose encoding prefix (L, u, U, u8) ends a lexer tile (#5452): a tile
// that fills up right after the prefix must leave it to the next tile with its literal. The prefixed literals sit at
// staggered token counts, so that each prefix, with and without escapes, ends a tile at some target from 16 to 80;
// The values suite compares the values with clang's at the default target and the objects of every target from 16 to 80.
// lit_prefix_main.c prints sizeof, the stored code units and the case label each literal selects.
#include <stddef.h>
#include <uchar.h>
#include <wchar.h>

int lp_c0(long v) { int r = 0; switch (v) { case sizeof(L"\x41"): r = 1; break; case 2: r = 2; break; } return r; }
int lp_c1(long v) { int r = 0; switch (v) { case sizeof(u"\x41"): r = 1; break; case 2 + 8: r = 2; break; } return r; }
int lp_c2(long v) { int r = 0; switch (v) { case sizeof(U"\x41"): r = 1; break; case 2: r = 2; break; } return r; }
int lp_c3(long v) { int r = 0; switch (v) { case sizeof(u8"\x41\x41"): r = 1; break; case 2: r = 2; break; } return r; }
int lp_c4(long v) { int r = 0; switch (v) { case sizeof(L"a"): r = 1; break; } return r; }
int lp_c5(long v) { int r = 0; switch (v) { case sizeof(u"a"): r = 1; break; } return r; }
int lp_c6(long v) { int r = 0; switch (v) { case sizeof(U"a"): r = 1; break; } return r; }
int lp_c7(long v) { int r = 0; switch (v) { case sizeof(u8"a"): r = 1; break; } return r; }
int lp_c8(long v) { int r = 0; switch (v) { case L'\x41': r = 1; break; case u'\x42': r = 2; break; case U'\x43': r = 3; break; } return r; }
int lp_c9(long v) { int r = 0; switch (v) { case L'a': r = 1; break; case u'b': r = 2; break; case U'c': r = 3; break; } return r; }

long lp_s0(void) { return sizeof(L"\x41"); }
long lp_s1(void) { return sizeof(u"\x41"); }
long lp_s2(void) { return sizeof(U"\x41"); }
long lp_s3(void) { return sizeof(u8"\x41"); }
long lp_s4(void) { return sizeof(L"ab"); }
long lp_s5(void) { return sizeof(u"ab") + 0; }
long lp_s6(void) { return sizeof(U"ab") + 0 + 0; }
long lp_s7(void) { return sizeof(u8"ab") + 0 + 0 + 0; }
long lp_s8(void) { return (sizeof(L"\x41\x42")); }
long lp_s9(void) { return ((sizeof(u"\x41\x42"))); }
long lp_s10(void) { return (((sizeof(U"\x41\x42")))); }
long lp_s11(void) { return ((((sizeof(u8"\x41\x42"))))); }

const wchar_t lp_w0[] = L"\x41\x42";
const char16_t lp_w1[] = u"\x41\x42";
const char32_t lp_w2[] = U"\x41\x42";
const char lp_w3[] = u8"\x41\x42";
const wchar_t lp_w4[] = { 0 }, lp_w5[] = L"xy";
const char16_t lp_w6[] = { 0, 0 }, lp_w7[] = u"xy";
const char32_t lp_w8[] = { 0, 0, 0 }, lp_w9[] = U"xy";
const char lp_w10[] = { 0, 0, 0, 0 }, lp_w11[] = u8"xy";
const wchar_t* lp_p0(void) { return L"\x41" L"\x42"; }
const char16_t* lp_p1(void) { return u"\x41" u"\x42"; }
const char32_t* lp_p2(void) { return U"\x41" U"\x42"; }
const char* lp_p3(void) { return u8"\x41" u8"\x42"; }
long lp_k0(void) { return L'\x41' + 0L; }
long lp_k1(void) { return u'\x41' + 0L + 0L; }
long lp_k2(void) { return U'\x41' + 0L + 0L + 0L; }
long lp_k3(void) { return sizeof(L'\x41') + sizeof(U'a'); }
