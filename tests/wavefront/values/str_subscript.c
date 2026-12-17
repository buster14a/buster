// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A subscript of a string literal by an integer constant in a constant expression (#5343): C17 6.6 does not make it
// an arithmetic constant expression, but clang and gcc fold it, and so does the wavefront engine, the terminating NUL
// included. Narrow, L, u, U and u8 literals; a stringized macro argument, as #5332's fixture used it; adjacent
// pieces, which concatenate before the subscript; signed char; arithmetic around it; an index that is itself a
// constant expression; static initializers of int, char, long, double and arrays; an enumerator, a case label and
// an array size. check.sh also checks that an index outside the array, among others, fails the unit.
#define STR(a) #a
#define XSTR(a) STR(a)
#define SEVEN 7

int ss_counter[] = { XSTR(__COUNTER__)[0] };
int ss_seven[] = { "7"[0] };
int ss_abc = "abc"[2];
int ss_wide = L"ab"[1];
int ss_xstr = XSTR(SEVEN)[0];
int ss_xstr_long = XSTR(12345)[3];
int ss_concat = "ab" "cd"[2];
int ss_nul = "abc"[3];
int ss_empty_nul = ""[0];
int ss_signed = "\xff"[0];
int ss_octal = "\101\102"[1];
int ss_escape = "a\tb"[1];
int ss_const_index = "abcdef"[SEVEN - 3];
int ss_arith = "abc"[1] * 2 - -"A"[0];
int ss_u16 = u"\tx"[1];
int ss_u16_hi = u"é😀"[1];
int ss_u16_lo = u"é😀"[2];
int ss_u32 = U"é😀"[1];
int ss_wide_utf8 = L"é"[0];
int ss_u8 = u8"é"[1];
char ss_chars[] = { "7"[0], "89"[1], "x"[1] };
long ss_long = "z"[0] + 1000000000000L;
double ss_double = "7"[0];
unsigned char ss_uchar = "\xfe"[0];
int ss_list[] = { "a"[0], 1, "bc"[1], L"de"[0], 2 };
struct ss_pair { int k; char c; };
struct ss_pair ss_pairs[] = { { "k"[0], "c"[0] }, { 2, "dd"[1] } };
enum { SS_ENUM = "Q"[0], SS_NEXT };
int ss_enum = SS_NEXT;
int ss_sized["abcd"[1] - 'a' + 2];
int ss_sized_count = (int)(sizeof(ss_sized) / sizeof(ss_sized[0]));

int ss_case(int c)
{
    int r = 0;
    switch (c)
    {
    case "x"[0]:
        r = 1;
        break;
    case "yz"[1]:
        r = 2;
        break;
    default:
        r = 3;
        break;
    }
    return r;
}

int ss_static_local(void)
{
    static int v = "local"[4];
    return v;
}

int ss_runtime(int i)
{
    return "runtime"[i];
}
