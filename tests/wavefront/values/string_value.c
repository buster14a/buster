// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Two rules for a string literal in the initializer of a character array.
// - #5938: a literal completes an array of unknown size whichever way the declaration spells its type: a second or
//   later declarator of a list, whose type the declarator reader brings whole, or a typedef (`typedef char T[];`). The
//   automatic ones have neighbours, because an array sized 0 had its bytes stored over them.
// - #5939: a value that only starts with a literal (`"abc"[2]`) is a character. In a member, a row or a list of
//   elements, brace elision gives it to the array's first element and the next values to the rest.
// The same forms are file-scope, `static`, thread-local and automatic; string_value_main.c prints each object's size and
// bytes.

#include <stddef.h>

typedef int Wide;
typedef unsigned short Char16;
typedef unsigned int Char32;
typedef char Text[];
typedef Wide WideText[];

struct Rec
{
    char s[4];
    int n;
};

struct Pair
{
    struct Rec r[2];
    char last[3];
};

struct WideRec
{
    Wide w[3];
    int n;
};

union Either
{
    char text[8];
    long n;
};

void sv_report(const char* name, const void* bytes, size_t size);

#define REPORT(object) sv_report(#object, &(object), sizeof(object))

char sv_list_a[] = "j", sv_list_b[] = "kl";
char *sv_ptr_a = "a", sv_ptr_b[] = "bcd";
char sv_scalar_a = 1, sv_scalar_b[] = "e" "fg", sv_scalar_c[] = {"hi"};
char sv_paren_a[2] = "x", sv_paren_b[] = ("jkl"), sv_paren_c[] = {("mn"),};
char sv_empty_a[] = "", sv_empty_b[] = "", sv_esc_b[] = "o\0p\x41\n";
Wide sv_wide_a = 3, sv_wide_b[] = L"xyz", sv_wide_c[] = {L"w"};
Char16 sv_u16_a[] = u"a", sv_u16_b[] = u"b\u00e9c";
Char32 sv_u32_a[] = U"a", sv_u32_b[] = U"b" "cd";
char sv_long_a[] = "s", sv_long_b[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
char sv_rows_a[][4] = {"q"}, sv_rows_b[][4] = {"r", "st", {"u"}};
Text sv_text = "abcdefghijklmnopqrstu";
Text sv_text_a = "v", sv_text_b = "wxyz", sv_text_c = {"ABC"};
const Text sv_text_paren = ("DE" "F");
WideText sv_wide_text = L"GH";
struct Rec sv_rec = {"abc"[2], 'b', 3, 4, 5};
struct Rec sv_rec_braces = {{"abc"[2], 'b'}, 5};
struct Rec sv_rec_one = {{"abc"[1]}, 6};
struct Rec sv_rec_field = {.n = 7, .s = {"abc"[0], "de"[1]}};
struct Rec sv_rec_index = {.s[1] = "abc"[2], 'd', 'e', 8};
struct Rec sv_rec_pieces = {"ab" "cd"[3], "x"[0] + 1, "y"[1], 4, 9};
struct Rec sv_rec_paren = {("abc"[1]), 'b', 1, 2, 10};
struct Rec sv_rec_whole = {"ab" "c", 11};
struct Rec sv_recs[] = {"ab"[1], 1, 2, 3, 4, "ab", 5, {"cd"[1], 6}, {{"ef"[0]}, 7}, "gh"[1], 'i', 8, 9, 10};
struct Pair sv_pair = {"ab"[0], 1, 2, 3, 4, {"cd"[1]}, "ef"[1], 'g', 5};
struct Pair sv_pairs[] = {"ab"[0], 1, 2, 3, 4, "cd", 6, "ef"[1], 'g', 5, {{{"hi"}}, "jk"}};
struct WideRec sv_wide_rec = {L"ab"[1], 2, 3, 4};
struct WideRec sv_wide_recs[] = {L"ab"[1], 2, 3, 4, L"cd", 5};
char sv_grid[2][3] = {"abc"[2], 'd', 'e', "fg"};
char sv_grid_open[][3] = {"abc"[2], 'd', 'e', "fg", {"hi"[1]}, "jk"[0]};
char sv_cube[][2][2] = {"abc"[2], 'd', "e", {{"fg"[1]}, "h"}};
struct Rec sv_list_rec_a = {"a", 1}, sv_list_rec[] = {"bc"[1], 'd', 0, 0, 2, "ef", 3};
union Either sv_either = {"abc"[1], 'z'};
char sv_chars[] = {"abc"[2], 'd'};

// `sizeof` of the array being defined, and of an earlier one of the same list.
char sv_first[] = "ab", sv_second[] = "cdef", sv_sizes[] = {sizeof sv_first, sizeof sv_second};
Text sv_later;
extern Text sv_declared;
Text sv_declared = "declared", sv_later = "later";
_Thread_local char sv_tls_a[] = "t", sv_tls_b[] = "uvw";
_Thread_local Text sv_tls_text = "xyzw";
_Thread_local struct Rec sv_tls_rec = {"abc"[2], 'b', 3, 4, 5};

// Longer than a small tile, so that a tile ends after a literal and before its subscript at some target.
struct Rec sv_table[] = {
    "a0"[1], 'a', 1, 2, 0, {{"b" "0"[1], 'b'}, 1}, "c0", 2,
    "a1"[1], 'a', 1, 2, 3, {{"b" "1"[1], 'b'}, 4}, "c1", 5,
    "a2"[1], 'a', 1, 2, 6, {{"b" "2"[1], 'b'}, 7}, "c2", 8,
    "a3"[1], 'a', 1, 2, 9, {{"b" "3"[1], 'b'}, 10}, "c3", 11,
    "a4"[1], 'a', 1, 2, 12, {{"b" "4"[1], 'b'}, 13}, "c4", 14,
    "a5"[1], 'a', 1, 2, 15, {{"b" "5"[1], 'b'}, 16}, "c5", 17,
};

void sv_globals(void)
{
    REPORT(sv_list_a);
    REPORT(sv_list_b);
    REPORT(sv_ptr_b);
    REPORT(sv_scalar_b);
    REPORT(sv_scalar_c);
    REPORT(sv_paren_b);
    REPORT(sv_paren_c);
    REPORT(sv_empty_b);
    REPORT(sv_esc_b);
    REPORT(sv_wide_b);
    REPORT(sv_wide_c);
    REPORT(sv_u16_b);
    REPORT(sv_u32_b);
    REPORT(sv_long_b);
    REPORT(sv_rows_b);
    REPORT(sv_text);
    REPORT(sv_text_a);
    REPORT(sv_text_b);
    REPORT(sv_text_c);
    REPORT(sv_text_paren);
    REPORT(sv_wide_text);
    REPORT(sv_rec);
    REPORT(sv_rec_braces);
    REPORT(sv_rec_one);
    REPORT(sv_rec_field);
    REPORT(sv_rec_index);
    REPORT(sv_rec_pieces);
    REPORT(sv_rec_paren);
    REPORT(sv_rec_whole);
    REPORT(sv_recs);
    REPORT(sv_pair);
    REPORT(sv_pairs);
    REPORT(sv_wide_rec);
    REPORT(sv_wide_recs);
    REPORT(sv_grid);
    REPORT(sv_grid_open);
    REPORT(sv_cube);
    REPORT(sv_list_rec);
    REPORT(sv_either);
    REPORT(sv_chars);
    REPORT(sv_first);
    REPORT(sv_second);
    REPORT(sv_sizes);
    REPORT(sv_later);
    REPORT(sv_declared);
    REPORT(sv_tls_a);
    REPORT(sv_tls_b);
    REPORT(sv_tls_text);
    REPORT(sv_tls_rec);
    REPORT(sv_table);
}

void sv_statics(void)
{
    static char s_list_a[] = "j", s_list_b[] = "kl";
    static char *s_ptr_a = "a", s_ptr_b[] = "bcd";
    static char s_scalar_a = 1, s_scalar_b[] = "e" "fg", s_scalar_c[] = {"hi"};
    static char s_paren_a[2] = "x", s_paren_b[] = ("jkl"), s_paren_c[] = {("mn"),};
    static char s_empty_a[] = "", s_empty_b[] = "", s_esc_b[] = "o\0p\x41\n";
    static Wide s_wide_a = 3, s_wide_b[] = L"xyz", s_wide_c[] = {L"w"};
    static Char16 s_u16_a[] = u"a", s_u16_b[] = u"b\u00e9c";
    static Char32 s_u32_a[] = U"a", s_u32_b[] = U"b" "cd";
    static char s_long_a[] = "s", s_long_b[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    static char s_rows_a[][4] = {"q"}, s_rows_b[][4] = {"r", "st", {"u"}};
    static Text s_text = "abcdefghijklmnopqrstu";
    static Text s_text_a = "v", s_text_b = "wxyz", s_text_c = {"ABC"};
    static const Text s_text_paren = ("DE" "F");
    static WideText s_wide_text = L"GH";
    static struct Rec s_rec = {"abc"[2], 'b', 3, 4, 5};
    static struct Rec s_rec_braces = {{"abc"[2], 'b'}, 5};
    static struct Rec s_rec_one = {{"abc"[1]}, 6};
    static struct Rec s_rec_field = {.n = 7, .s = {"abc"[0], "de"[1]}};
    static struct Rec s_rec_index = {.s[1] = "abc"[2], 'd', 'e', 8};
    static struct Rec s_rec_pieces = {"ab" "cd"[3], "x"[0] + 1, "y"[1], 4, 9};
    static struct Rec s_rec_paren = {("abc"[1]), 'b', 1, 2, 10};
    static struct Rec s_rec_whole = {"ab" "c", 11};
    static struct Rec s_recs[] = {"ab"[1], 1, 2, 3, 4, "ab", 5, {"cd"[1], 6}, {{"ef"[0]}, 7}, "gh"[1], 'i', 8, 9, 10};
    static struct Pair s_pair = {"ab"[0], 1, 2, 3, 4, {"cd"[1]}, "ef"[1], 'g', 5};
    static struct Pair s_pairs[] = {"ab"[0], 1, 2, 3, 4, "cd", 6, "ef"[1], 'g', 5, {{{"hi"}}, "jk"}};
    static struct WideRec s_wide_rec = {L"ab"[1], 2, 3, 4};
    static struct WideRec s_wide_recs[] = {L"ab"[1], 2, 3, 4, L"cd", 5};
    static char s_grid[2][3] = {"abc"[2], 'd', 'e', "fg"};
    static char s_grid_open[][3] = {"abc"[2], 'd', 'e', "fg", {"hi"[1]}, "jk"[0]};
    static char s_cube[][2][2] = {"abc"[2], 'd', "e", {{"fg"[1]}, "h"}};
    static struct Rec s_list_rec_a = {"a", 1}, s_list_rec[] = {"bc"[1], 'd', 0, 0, 2, "ef", 3};
    static union Either s_either = {"abc"[1], 'z'};
    static char s_chars[] = {"abc"[2], 'd'};
    static _Thread_local char s_tls_a[] = "t", s_tls_b[] = "uvw";
    static _Thread_local Text s_tls_text = "xyzw";
    static _Thread_local struct Rec s_tls_rec = {"abc"[2], 'b', 3, 4, 5};
    REPORT(s_list_a);
    REPORT(s_list_b);
    REPORT(s_ptr_b);
    REPORT(s_scalar_b);
    REPORT(s_scalar_c);
    REPORT(s_paren_b);
    REPORT(s_paren_c);
    REPORT(s_empty_b);
    REPORT(s_esc_b);
    REPORT(s_wide_b);
    REPORT(s_wide_c);
    REPORT(s_u16_b);
    REPORT(s_u32_b);
    REPORT(s_long_b);
    REPORT(s_rows_b);
    REPORT(s_text);
    REPORT(s_text_a);
    REPORT(s_text_b);
    REPORT(s_text_c);
    REPORT(s_text_paren);
    REPORT(s_wide_text);
    REPORT(s_rec);
    REPORT(s_rec_braces);
    REPORT(s_rec_one);
    REPORT(s_rec_field);
    REPORT(s_rec_index);
    REPORT(s_rec_pieces);
    REPORT(s_rec_paren);
    REPORT(s_rec_whole);
    REPORT(s_recs);
    REPORT(s_pair);
    REPORT(s_pairs);
    REPORT(s_wide_rec);
    REPORT(s_wide_recs);
    REPORT(s_grid);
    REPORT(s_grid_open);
    REPORT(s_cube);
    REPORT(s_list_rec);
    REPORT(s_either);
    REPORT(s_chars);
    REPORT(s_tls_a);
    REPORT(s_tls_b);
    REPORT(s_tls_text);
    REPORT(s_tls_rec);
}

void sv_locals(void)
{
    long before = 0x1122334455667788;
    char l_list_a[] = "j", l_list_b[] = "kl";
    char *l_ptr_a = "a", l_ptr_b[] = "bcd";
    char l_scalar_a = 1, l_scalar_b[] = "e" "fg", l_scalar_c[] = {"hi"};
    char l_paren_a[2] = "x", l_paren_b[] = ("jkl"), l_paren_c[] = {("mn"),};
    char l_empty_a[] = "", l_empty_b[] = "", l_esc_b[] = "o\0p\x41\n";
    Wide l_wide_a = 3, l_wide_b[] = L"xyz", l_wide_c[] = {L"w"};
    Char16 l_u16_a[] = u"a", l_u16_b[] = u"b\u00e9c";
    Char32 l_u32_a[] = U"a", l_u32_b[] = U"b" "cd";
    char l_long_a[] = "s", l_long_b[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    char l_rows_a[][4] = {"q"}, l_rows_b[][4] = {"r", "st", {"u"}};
    Text l_text = "abcdefghijklmnopqrstu";
    Text l_text_a = "v", l_text_b = "wxyz", l_text_c = {"ABC"};
    const Text l_text_paren = ("DE" "F");
    WideText l_wide_text = L"GH";
    struct Rec l_rec = {"abc"[2], 'b', 3, 4, 5};
    struct Rec l_rec_braces = {{"abc"[2], 'b'}, 5};
    struct Rec l_rec_one = {{"abc"[1]}, 6};
    struct Rec l_rec_field = {.n = 7, .s = {"abc"[0], "de"[1]}};
    struct Rec l_rec_index = {.s[1] = "abc"[2], 'd', 'e', 8};
    struct Rec l_rec_pieces = {"ab" "cd"[3], "x"[0] + 1, "y"[1], 4, 9};
    struct Rec l_rec_paren = {("abc"[1]), 'b', 1, 2, 10};
    struct Rec l_rec_whole = {"ab" "c", 11};
    struct Rec l_recs[] = {"ab"[1], 1, 2, 3, 4, "ab", 5, {"cd"[1], 6}, {{"ef"[0]}, 7}, "gh"[1], 'i', 8, 9, 10};
    struct Pair l_pair = {"ab"[0], 1, 2, 3, 4, {"cd"[1]}, "ef"[1], 'g', 5};
    struct Pair l_pairs[] = {"ab"[0], 1, 2, 3, 4, "cd", 6, "ef"[1], 'g', 5, {{{"hi"}}, "jk"}};
    struct WideRec l_wide_rec = {L"ab"[1], 2, 3, 4};
    struct WideRec l_wide_recs[] = {L"ab"[1], 2, 3, 4, L"cd", 5};
    char l_grid[2][3] = {"abc"[2], 'd', 'e', "fg"};
    char l_grid_open[][3] = {"abc"[2], 'd', 'e', "fg", {"hi"[1]}, "jk"[0]};
    char l_cube[][2][2] = {"abc"[2], 'd', "e", {{"fg"[1]}, "h"}};
    struct Rec l_list_rec_a = {"a", 1}, l_list_rec[] = {"bc"[1], 'd', 0, 0, 2, "ef", 3};
    union Either l_either = {"abc"[1], 'z'};
    char l_chars[] = {"abc"[2], 'd'};
    long after = 0x1021324354657687;
    REPORT(before);
    REPORT(l_list_a);
    REPORT(l_list_b);
    REPORT(l_ptr_b);
    REPORT(l_scalar_b);
    REPORT(l_scalar_c);
    REPORT(l_paren_b);
    REPORT(l_paren_c);
    REPORT(l_empty_b);
    REPORT(l_esc_b);
    REPORT(l_wide_b);
    REPORT(l_wide_c);
    REPORT(l_u16_b);
    REPORT(l_u32_b);
    REPORT(l_long_b);
    REPORT(l_rows_b);
    REPORT(l_text);
    REPORT(l_text_a);
    REPORT(l_text_b);
    REPORT(l_text_c);
    REPORT(l_text_paren);
    REPORT(l_wide_text);
    REPORT(l_rec);
    REPORT(l_rec_braces);
    REPORT(l_rec_one);
    REPORT(l_rec_field);
    REPORT(l_rec_index);
    REPORT(l_rec_pieces);
    REPORT(l_rec_paren);
    REPORT(l_rec_whole);
    REPORT(l_recs);
    REPORT(l_pair);
    REPORT(l_pairs);
    REPORT(l_wide_rec);
    REPORT(l_wide_recs);
    REPORT(l_grid);
    REPORT(l_grid_open);
    REPORT(l_cube);
    REPORT(l_list_rec);
    REPORT(l_either);
    REPORT(l_chars);
    REPORT(after);
}

// Indices, elements and members that only the run knows.
void sv_run_time(int x)
{
    long before = 0x1122334455667788;
    Text text = "0123456789abcdefghijklmnopqrstuvwxyz";
    long after = 0x1021324354657687;
    struct Rec rec = {"ab"[x], 'c', x, 4, 5};
    struct Rec rec_braces = {{"abc"[x + 1], x}, x + 2};
    struct Rec rec_field = {.s = {"abc"[x], "de"[x]}, .n = x};
    struct Rec rec_paren = {("abc")[x], ("abc")[x + 1], *"def", x["gh"], 6};
    struct Rec rec_index = {.s[1] = "abc"[x], x, 'e', 8};
    struct Rec recs[] = {"ab"[x], 1, x, 3, 4, "ab", x, {"cd"[x], 6}, "gh"[x], x, 8, 9, 10};
    struct WideRec wide_rec = {L"ab"[x], x, 3, 4};
    char grid[][3] = {"abc"[x], x, 'e', "fg", {"hi"[x]}, "jk"[x]};
    REPORT(before);
    REPORT(text);
    REPORT(after);
    REPORT(rec);
    REPORT(rec_braces);
    REPORT(rec_field);
    REPORT(rec_paren);
    REPORT(rec_index);
    REPORT(recs);
    REPORT(wide_rec);
    REPORT(grid);
    sv_report("literal", &(struct Rec){"abc"[x], 'b', x, 4, 5}, sizeof(struct Rec));
    sv_report("literal array", (struct Rec[]){"abc"[x], 'b', x, 4, 5, "de", 6}, sizeof(struct Rec[]){"abc"[x], 'b', x, 4, 5, "de", 6});
    sv_report("literal text", (Text){"typed"}, sizeof(Text){"typed"});
    for (Text i = "for"; i[0] != 'h'; i[0] += 1)
    {
        REPORT(i);
    }
}
