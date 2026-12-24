// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Character arrays initialized from a string literal in parentheses (#5892), which C17 6.7.9p14 does not name but clang
// and gcc take as the literal itself: unsized and sized arrays at file scope, `static`, thread-local and automatic, in
// braces, in rows, members and compound literals, with nested parentheses, adjacent pieces and every encoding prefix,
// written directly and by macros. The parenthesized values around them that are not the whole initializer
// (`("ab")[1]`, `('c')`) and pointers to a parenthesized literal keep their own meaning. The `_plain` objects hold
// bare literals: an array of 1, 2 or 4-byte rows is not a character array, so each row takes one literal by brace
// elision. The `_bool` and `_enum` objects are arrays whose elements aren't characters (#5977): a _Bool takes a literal's
// address, which is true, and an enumeration is its integer type. An array of `_Atomic char` takes values, not a literal. paren_str_main.c prints each object's size and bytes.

#include <stddef.h>

#define NAME ("name")
#define JOINED ("jo" "in" "ed")
#define PAREN(s) (s)

typedef int Wide;
typedef unsigned short Char16;
typedef unsigned int Char32;
typedef char Text[];
typedef char Text6[6];

struct Rec
{
    char name[4];
    int n;
};

struct Tail
{
    int n;
    char text[];
};

struct Deep
{
    struct
    {
        char row[2][4];
    } in;
    const char* p;
    char last[3];
};

union Either
{
    char text[8];
    long n;
};

void ps_report(const char* name, const void* bytes, size_t size);

#define REPORT(object) ps_report(#object, &(object), sizeof(object))

char ps_a[] = ("ab");
char ps_b[] = ("cd");
static char ps_c[] = ("ef");
char ps_d[4] = ("gh");
unsigned long ps_n = sizeof ps_a;
const char ps_const[] = ("ij");
char ps_cut[3] = ("klm");
char ps_empty[] = ("");
char ps_nest[] = ((("nop")));
char ps_join[] = (("q" "rs" "t"));
char ps_esc[] = ("u\0v\x41\n");
char ps_name[] = NAME;
char ps_joined[] = JOINED;
char ps_twice[] = PAREN(PAREN("w"));
char ps_long[] = ("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
Wide ps_wide[] = (L"xy");
Char16 ps_u16[] = (u"z\u00e9");
Char32 ps_u32[] = (U"a" "b");
char ps_u8[] = (u8"\u00e9");
Wide ps_wide_sized[5] = ((L"c"));
char ps_brace[] = {("de")};
char ps_brace_comma[] = {("fg"),};
char ps_brace_nest[8] = {(("h" "i"))};
Wide ps_brace_wide[] = {(L"jk")};
char ps_rows[][4] = {("lm"), {("no")}, "pq", {("rs"),}};
char ps_cube[][2][4] = {("a"), ("b"), {("c"), {("d")}}, {{("e")}}};
char ps_cube_plain[][2][4] = {"a", "b", {"c", {"d"}}, {{"e"}}, "f"};
char ps_index[4][3] = {[2] = ("tu"), ("v"), [0] = ("w")};
struct Rec ps_rec = {("xy"), 5};
struct Rec ps_rec_field = {.n = 6, .name = ("z")};
struct Rec ps_rec_braces = {.name = {("ab")}, .n = 7};
struct Rec ps_recs[] = {("cd"), 1, {("ef"), 2}, {{("gh")}, 3}};
struct Tail ps_tail = {9, ("ijklm")};
struct Deep ps_deep = {("no"), ("pq"), ("pointer"), ("rst")};
struct Deep ps_deep_plain = {"no", "pq", 0, "rst"};
struct Deep ps_deep_field = {.in.row[1] = ("uv"), .last = ("w")};
union Either ps_either = {("xyz")};
Text ps_typedef = {("abcd")};
Text6 ps_typedef_sized = ("ef");
_Thread_local char ps_tls[] = ("ghi");
char ps_list[] = ("j"), *ps_list_p = ("mn"), ps_list2[2] = ("o");
char* ps_lit = (char[]){("pqr")};
struct Rec* ps_lit_rec = &(struct Rec){("st"), 8};
const char* ps_ptrs[] = {("uvw"), (("x")), NAME};
unsigned long ps_sizes[] = {sizeof("abc"), sizeof(char[]){("abcd")}, sizeof NAME, sizeof ps_joined};
char ps_values[] = {('a'), ('b' + 1), (3)};
char ps_values_in[2][4] = {('c'), (1 + 1) * 2, ('d'), ('e'), ("fg")};

// Longer than a small tile, so that a tile ends inside the parentheses at some target.
struct Rec ps_table[] = {
    {("a0"), 0}, {("a1"), 1}, {(("a2")), 2}, {("a" "3"), 3}, {{("a4")}, 4}, {("a5"), 5}, {("a6"), 6}, {("a7"), 7},
    ("b0"), 8, ("b1"), 9, (("b2")), 10, ("b" "3"), 11, {("b4"), 12}, ("b5"), 13, ("b6"), 14, ("b7"), 15,
    {.name = ("c0"), .n = 16}, {.n = 17, .name = ("c1")}, {.name = (("c2"))}, {.name = {("c3"),}}, {NAME, 18},
};

enum PsEnum
{
    PS_ONE = 1
};
struct Flags
{
    _Bool f[3];
    int n;
};
_Atomic char ps_atomic = 'a';
_Atomic char ps_atomics[4] = {'a', "bc"[1], 3};
_Bool ps_bool[3] = {"ab"};
_Bool ps_bool_unsized[] = {"ab"};
_Bool ps_bool_paren[] = {("ab"), 0, L"c"};
_Bool ps_bool_rows[2][2] = {"a", "b", {"c"}};
struct Flags ps_bool_member = {{"ab"}, 5};
struct Flags ps_bool_elided = {"ab", 0, u"c", 6};
_Thread_local _Bool ps_bool_tls[3] = {"ab"};
enum PsEnum ps_enum[] = U"ab";
enum PsEnum ps_enum_brace[4] = {U"cd"};

void ps_globals(void)
{
    REPORT(ps_atomic);
    REPORT(ps_atomics);
    REPORT(ps_bool);
    REPORT(ps_bool_unsized);
    REPORT(ps_bool_paren);
    REPORT(ps_bool_rows);
    REPORT(ps_bool_member.f);
    REPORT(ps_bool_elided.f);
    REPORT(ps_bool_elided.n);
    REPORT(ps_bool_tls);
    REPORT(ps_enum);
    REPORT(ps_enum_brace);
    REPORT(ps_a);
    REPORT(ps_b);
    REPORT(ps_c);
    REPORT(ps_d);
    REPORT(ps_n);
    REPORT(ps_const);
    REPORT(ps_cut);
    REPORT(ps_empty);
    REPORT(ps_nest);
    REPORT(ps_join);
    REPORT(ps_esc);
    REPORT(ps_name);
    REPORT(ps_joined);
    REPORT(ps_twice);
    REPORT(ps_long);
    REPORT(ps_wide);
    REPORT(ps_u16);
    REPORT(ps_u32);
    REPORT(ps_u8);
    REPORT(ps_wide_sized);
    REPORT(ps_brace);
    REPORT(ps_brace_comma);
    REPORT(ps_brace_nest);
    REPORT(ps_brace_wide);
    REPORT(ps_rows);
    REPORT(ps_cube);
    REPORT(ps_cube_plain);
    REPORT(ps_index);
    REPORT(ps_rec);
    REPORT(ps_rec_field);
    REPORT(ps_rec_braces);
    REPORT(ps_recs);
    ps_report("ps_tail", &ps_tail, sizeof ps_tail + 6);
    REPORT(ps_deep.in);
    REPORT(ps_deep.last);
    ps_report("ps_deep.p", ps_deep.p, 8);
    REPORT(ps_deep_plain);
    REPORT(ps_deep_field);
    REPORT(ps_either);
    REPORT(ps_typedef);
    REPORT(ps_typedef_sized);
    REPORT(ps_tls);
    REPORT(ps_list);
    REPORT(ps_list2);
    ps_report("ps_list_p", ps_list_p, 3);
    ps_report("ps_lit", ps_lit, 4);
    REPORT(*ps_lit_rec);
    ps_report("ps_ptrs[0]", ps_ptrs[0], 4);
    ps_report("ps_ptrs[1]", ps_ptrs[1], 2);
    ps_report("ps_ptrs[2]", ps_ptrs[2], 5);
    REPORT(ps_sizes);
    REPORT(ps_values);
    REPORT(ps_values_in);
    REPORT(ps_table);
}

unsigned long ps_sum(void)
{
    char l[] = ("xyz");
    return sizeof l + ps_c[0];
}

void ps_locals(int x)
{
    char a[] = ("ab");
    char b[8] = ("cd"), c[] = (("e" "fg")), *p = ("hi"), d[2] = ("jk");
    char e[] = NAME;
    char f[] = {("lm")};
    char g[6] = {(("n")),};
    Wide wide[] = (L"op");
    Char16 u16[] = {(u"q")};
    Char32 u32[] = (U"r" "s");
    char rows[][4] = {("t"), {("u")}, "v", ("w")};
    char index[3][4] = {[1] = ("x"), ("y")};
    struct Rec rec = {("z"), x};
    struct Rec rec_field = {.n = x + 1, .name = ("ab")};
    struct Rec rec_braces = {.name = {("cd")}, .n = x + 2};
    struct Rec recs[] = {("ef"), x, {("gh"), x + 3}, {{("ij")}, 4}};
    struct Deep deep = {("kl"), ("mn"), 0, ("opq")};
    struct Deep deep_plain = {"kl", "mn", 0, "opq"};
    char cube[][2][2] = {("a"), ("b"), {("c"), {("d")}}, {{("e")}}};
    char cube_plain[][2][2] = {"a", "b", {"c", {"d"}}, {{"e"}}, "f"};
    union Either either = {("rstuvwx")};
    Text6 sized = ("yz");
    Text text = {("abcde")};
    char values[] = {('a'), (char)(x + 'b'), ("cde")[x], *("f")};
    char values_in[2][4] = {("gh")[x], ('i'), (1 + 1) * 2, 5, ("jk")};
    static char s[] = ("static");
    static char s2[] = {("st" "2")};
    static const char s_sized[8] = (("s3"));
    static char s_rows[][4] = {("s4"), ("s5"), {("s6")}};
    static struct Rec s_recs[] = {("s7"), 7, {("s8"), 8}};
    static _Thread_local char s_tls[] = ("tls");
    _Atomic char atomic = (char)(x + 'a');
    _Atomic signed char atomic_signed = -5;
    _Atomic unsigned char atomic_unsigned = 250;
    _Atomic char atomics[] = {'a', (char)(x + 'b'), "cde"[x], 0};
    static _Atomic char s_atomics[3] = {'f', "gh"[1]};
    const int before = atomic++;
    const int after = atomic += 2;
    const int loads[] = {before, after, atomic, atomic_signed, atomic_unsigned, atomics[1], atomics[2], s_atomics[x]};
    REPORT(atomic);
    REPORT(atomics);
    REPORT(s_atomics);
    REPORT(loads);
    _Bool bools[3] = {"ab"};
    _Bool bools_unsized[] = {"ab"};
    _Bool bools_rows[2][2] = {"a", "b", {("c")}};
    struct Flags flags = {"ab", x == 0, L"c", x};
    struct Flags flags_braces = {{"ab"}, x};
    static _Bool s_bools[] = {"ab"};
    static struct Flags s_flags = {"ab"};
    enum PsEnum enums[] = U"ab";
    REPORT(bools);
    REPORT(bools_unsized);
    REPORT(bools_rows);
    REPORT(flags.f);
    REPORT(flags.n);
    REPORT(flags_braces.f);
    REPORT(s_bools);
    REPORT(s_flags.f);
    REPORT(enums);
    ps_report("literal bool", (_Bool[]){"ab"}, sizeof(_Bool[]){"ab"});
    REPORT(a);
    REPORT(b);
    REPORT(c);
    ps_report("p", p, 3);
    REPORT(d);
    REPORT(e);
    REPORT(f);
    REPORT(g);
    REPORT(wide);
    REPORT(u16);
    REPORT(u32);
    REPORT(rows);
    REPORT(index);
    REPORT(rec);
    REPORT(rec_field);
    REPORT(rec_braces);
    REPORT(recs);
    REPORT(deep.in);
    REPORT(deep.last);
    REPORT(deep_plain.in);
    REPORT(deep_plain.last);
    REPORT(cube);
    REPORT(cube_plain);
    REPORT(either);
    REPORT(sized);
    REPORT(text);
    REPORT(values);
    REPORT(values_in);
    REPORT(s);
    REPORT(s2);
    REPORT(s_sized);
    REPORT(s_rows);
    REPORT(s_recs);
    REPORT(s_tls);
    ps_report("literal", (char[]){("lit")}, sizeof(char[]){("lit")});
    ps_report("literal comma", (char[]){("li" "t2"),}, 5);
    ps_report("literal rows", (char[][3]){("a"), ("bc")}, sizeof(char[][3]){("a"), ("bc")});
    ps_report("literal rec", &(struct Rec){("de"), x}, sizeof(struct Rec));
    for (char i[] = ("for"); i[0] != 'h'; i[0] += 1)
    {
        REPORT(i);
    }
    __auto_type size = ({
        char t[] = ("auto");
        sizeof t;
    });
    REPORT(size);
    __auto_type size_braces = ({
        char t[] = {("autos")};
        sizeof t;
    });
    REPORT(size_braces);
    switch (x)
    {
        case 1:
        {
            char t[] = ("case");
            REPORT(t);
            break;
        }
        default: break;
    }
}
