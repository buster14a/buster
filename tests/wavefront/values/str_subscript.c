// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A subscript of a string literal by an integer constant in a constant expression (#5343): C17 6.6 does not make it
// an arithmetic constant expression, but clang and gcc fold it, and so does the wavefront engine, the terminating NUL
// included. Narrow, L, u, U and u8 literals; a stringized macro argument, as #5332's fixture used it; adjacent
// pieces, which concatenate before the subscript; signed char; arithmetic around it; an index that is itself a
// constant expression; static initializers of int, char, long, double and arrays; an enumerator, a case label and
// an array size. The values suite also checks that an index outside the array, among others, fails the unit.
// The ss_form objects write the element in every other way (#5979): the literal in parentheses, the operands swapped,
// `*` and an offset. Floating initializers take them too, and integer constants computed from addresses; they used to
// store 0, or an object's address, for an operand they could not evaluate.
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

int ss_form[] = {
    ("abc")[2], (("abc"))[1], ("ab" "c")[2], (("abc")[0]), 2["abc"], (1)["abc"], 1[("abc")], (1 + 1)["abc"],
    (1 ? 2 : 0)[(("a" "bc"))], SS_NEXT["\1\2" "abc" "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"],
    *"abc", *("abc"), *("abc" + 1), *(2 + "abc"), ("abc")[3], 3["abc"], ("\xff")[0], -1["abc"], ~("abc")[1], !3["abc"],
    ("abc")[1] == 1["abc"], ("abc")[2] ? 5 : 6, 0 ? 7 : ("abc")[1], "abc"[("\1")[0]], ("abc")["\2"[0]], &("abc")[2] != 0,
    ((const char*)"abc")[1], (char)1["abc"] + 1, (L"abc")[1], 1[u"a\xffff"], (u8"abc")[1], sizeof(("abc")[2]), sizeof("abc")[2],
};
long ss_form_long[] = {(U"\xffffffff")[0], (U"a")[0] - 98, 0[U"a"] - 98, (L"\xffffffff")[0], ("a")[0] - 98};
char ss_form_char = ("abc")[2];
_Bool ss_form_bool = ("abc")[2];
struct { int f : 5; unsigned char c[2]; } ss_form_bits = {("\3")[0], {0["a"], ("b")[0]}};
double ss_form_double[] = {
    ("abc")[2], 2["abc"], *"abc", *("abc" + 1), (1 + 1)["abc"], (("abc"))[1] * 0.5, 0.25 + 1["abc"], -("abc")[0],
    (double)("abc")[2], (int)2.75 + ("abc")[1], (("abc")[1] + 1) / 2.0, 1 ? 2.5 : ("abc")[1], 0 ? 2.5 : ("abc")[1],
    [15] = ("abc")[2], 4,
};
float ss_form_float[2] = {("abc")[2], 1["abc"]};
long double ss_form_ldouble = ("abc")[2];
_Complex double ss_form_complex = ("abc")[2];
struct { float x; int n; double y; } ss_form_struct[] = {{("abc")[0], 2, 1["abc"]}, {3, ("abc")[2], 4}};
int ss_form_from_double = ("abc")[1] * 0.5;

// Integer constants whose operands are addresses, in floating objects.
struct ss_member { int a; int b; };
int ss_ints[4];
int ss_func(void);
double ss_form_addr[] = {
    &ss_ints[3] - &ss_ints[0], (int)(long)&((struct ss_member*)0)->b, &ss_ints[1] != 0, !&ss_ints[1], !ss_func,
    (&ss_ints[3] - &ss_ints[0]) * 0.5, 1 ? 2.0 : ss_ints[0], 0 && ss_ints[0], 1 || ss_ints[0],
};

// An operand that is not evaluated still has a type, and the arms of `?:` give the whole its own: a float arm rounds
// 16777217, an unsigned one makes -1 4294967295, and a double one makes 1 / 2 0.5.
float ss_f;
float ss_fs[2];
float* ss_fp = ss_fs;
double ss_d;
long double ss_ld;
unsigned ss_u;
unsigned ss_us[2];
unsigned* ss_up = ss_us;
unsigned char ss_uc;
unsigned long ss_ul;
struct ss_mixed { unsigned u; float f; unsigned narrow : 5; unsigned full : 32; } ss_mix;
struct ss_mixed* ss_mixp = &ss_mix;
double ss_form_typed[] = {
    1 ? 16777217 : ss_f, 0 ? ss_f : 16777217, 1 ? 16777217 : -ss_f, 1 ? 16777217 : ss_f + 1, 1 ? 16777217 : (ss_f),
    1 ? 16777217 : ss_fs[1], 1 ? 16777217 : *ss_fp, 1 ? 16777217 : ss_mix.f, 1 ? 16777217 : ss_mixp->f,
    1 ? 16777217 : (0 ? 2 : ss_f), 1 ? 16777217 : (int)ss_f, 1 ? 16777217 : ss_f > 1, 1 ? 16777217 : !ss_f,
    1 ? 0.1 : ss_f, 1 ? 0.1f : ss_d, (1 ? 0.1f : ss_ld) * 3, (1 ? 1 : ss_d) / 2, (1 ? 1 : ss_u) / 2,
    1 ? -1 : ss_u, 1 ? -1 : ~ss_u, 1 ? -1 : ss_us[1], 1 ? -1 : *ss_up, 1 ? -1 : ss_mix.u, 1 ? -1 : ss_mixp->full,
    1 ? -1 : ss_mix.narrow, 1 ? -1 : ss_uc, 1 ? -1 : ss_ul, 1 ? -1.0 : ss_u, 1 ? -1 : (0 && ss_f), 0 ? ss_u : -1,
};
long ss_form_typed_long[] = {
    1 ? -1 : ss_u, 0 ? ss_u : -1, 1 ? -1 : (ss_u + 1), 1 ? -1 : (ss_us[1] + 1), 1 ? -1 : (*ss_up + 1), 1 ? -1 : (ss_mix.u + 1),
    1 ? -1 : (ss_mix.narrow + 1), 1 ? -1 : (ss_uc + 1), 1 ? 3 : ss_ints[1], 0 && ss_f, 1 || ss_f > 2, (0 && ss_f) ? 4 : 5,
    1 ? -1 : (int)(ss_f + 1), 1.0 ? 16777217 : ss_f,
};

enum { SS_FORM_A = ("abc")[2], SS_FORM_B, SS_FORM_C = 2["abc"], SS_FORM_D = *"abc", SS_FORM_E = (1 + 1)["abc"] - 1 };
int ss_form_enum[] = {SS_FORM_A, SS_FORM_B, SS_FORM_C, SS_FORM_D, SS_FORM_E};
int ss_form_index[] = {[("\2")[0]] = 7, [4["\1\1\1\1\5"]] = 8, 9};
char ss_form_sized[("abc")[2]];
char ss_form_swapped[-(1 + 1)["abc"] + 101];
unsigned long ss_form_sizes[] = {
    sizeof ss_form, sizeof ss_form_index, sizeof ss_form_sized, sizeof ss_form_swapped, sizeof("abc"),
};
_Static_assert(("abc")[2] == 'c' && 1["abc"] == 'b' && (U"a")[0] - 98 > 0, "a string literal's elements");

int ss_form_case(int c)
{
    int r = 0;
    switch (c)
    {
        case ("abc")[2]: r = 1; break;
        case 1["abc"]: r = 2; break;
        case *"abc": r = 3; break;
        default: r = 4; break;
    }
    return r;
}

unsigned long ss_form_local(void)
{
    int a[("abc")[2]];
    int b[2["abc"]];
    static double d = ("abc")[2];
    static int i = 1["abc"];
    return sizeof a + sizeof b * 1000 + sizeof(int[("abc")[1]]) * 1000000 + (unsigned long)d + (unsigned long)i;
}
