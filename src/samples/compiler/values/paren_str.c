// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Character arrays initialized from a string literal in parentheses (#5892) or behind `__extension__`, `_Generic`, or
// `__builtin_choose_expr` (#6722), which C17 6.7.9p14 does not name directly but clang and gcc take as the literal
// itself: unsized and sized arrays at file scope, `static`, thread-local and automatic, in braces, in rows, members
// and compound literals, with nested wrappers, adjacent pieces and every encoding prefix, written directly and by
// macros. The wrapped values around them that are not the whole initializer (`("ab")[1]`, `('c')`,
// `_Generic(0, int: "ab")[1]`, `_Generic(0, int: 65, default: "ab")`) and pointers to a wrapped literal keep their own
// meaning. The `_plain` objects hold bare literals: an array of 1, 2 or 4-byte rows is not a character array, so each
// row takes one literal by brace elision. The `_bool` and `_enum` objects are arrays whose elements aren't characters
// (#5977): a _Bool takes a literal's address, which is true, and an enumeration is its integer type. An array of
// `_Atomic char` takes values, not a literal. paren_str_main.c prints each object's size and bytes.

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

// Longer than a small tile, so that a tile ends inside the parentheses or wrappers at some target.
struct Rec ps_table[] = {
    {("a0"), 0}, {("a1"), 1}, {(("a2")), 2}, {("a" "3"), 3}, {{("a4")}, 4}, {("a5"), 5}, {("a6"), 6}, {("a7"), 7},
    ("b0"), 8, ("b1"), 9, (("b2")), 10, ("b" "3"), 11, {("b4"), 12}, ("b5"), 13, ("b6"), 14, ("b7"), 15,
    {.name = ("c0"), .n = 16}, {.n = 17, .name = ("c1")}, {.name = (("c2"))}, {.name = {("c3"),}}, {NAME, 18},
    {__extension__ "d0", 19}, {_Generic(0, int: "d1", double: L"no"), 20}, {__builtin_choose_expr(1, "d2", 2), 21},
    {.name = __builtin_choose_expr(0, 7, _Generic(0, int: __extension__ ("d" "3"))), .n = 22},
};

// String literals behind `__extension__`, `_Generic`, and `__builtin_choose_expr`, arbitrarily nested (#6722).
static int ps_side_calls;
static int ps_side_fn(void)
{
    ps_side_calls += 1;
    return 99;
}

char ps_ext_a[8] = __extension__ "abc";
char ps_gen_b[8] = _Generic(0, int: "abc");
char ps_choose_c[8] = __builtin_choose_expr(1, "abc", 2);
char ps_ext_unsized[] = __extension__ __extension__ ("de" "f");
char ps_gen_def[] = _Generic(0.0, int: L"bad", default: __extension__ "ghi");
char ps_choose_false[] = __builtin_choose_expr(sizeof(int) == 99, ps_side_fn(), _Generic("k", char*: "jkl", default: 0));
char ps_wrap_nested[] = (__extension__ (_Generic(0, int: __builtin_choose_expr(1, ("m" "n"), __builtin_choose_expr(0, "u", "v")))));
char ps_wrap_cut[3] = _Generic(0, int: "opq");
char ps_wrap_brace[] = { __extension__ "rst", };
char ps_wrap_brace_gen[] = { _Generic(0, int: "uv"), };
char ps_wrap_brace_choose[] = { __builtin_choose_expr(1, "wx", (void)0) };
Wide ps_wrap_wide[] = _Generic(0, int: L"ab" "c");
Char16 ps_wrap_u16[] = __extension__ u"de";
Char32 ps_wrap_u32[] = __builtin_choose_expr(1, U"fg", L"bad");
char ps_wrap_u8[] = __extension__ u8"hi";
char ps_wrap_list1[] = __extension__ "l1", ps_wrap_list2[6] = _Generic(0, int: "l2"), ps_wrap_list3[] = __builtin_choose_expr(1, "l3", 0);
char ps_wrap_rows[][6] = { __extension__ "r0", { _Generic(0, int: "r1") }, __builtin_choose_expr(1, "r2", 0) };
struct Rec ps_wrap_rec = { .name = __builtin_choose_expr(1, "rc", 0), .n = 42 };
struct Tail ps_wrap_tail = { 11, _Generic(0, int: "tail") };
union Either ps_wrap_union = { __extension__ "uni" };
_Thread_local char ps_wrap_tls[] = _Generic(0, int: "wtls");
static const char ps_wrap_const[] = __builtin_choose_expr(1, "const", 0);
int ps_wrap_const_read = ps_wrap_const[2] * 100 + (int)sizeof ps_wrap_const;
char ps_wrap_cl[] = (char[]){ _Generic(0, int: "wcl") };
char ps_wrap_non_str[6] = { _Generic(0, int: 65, default: "abc") };
char ps_wrap_sub[6] = { _Generic(0, int: "abc")[1], (__extension__ "xyz")[2], __builtin_choose_expr(1, "pq", "rs")[0] };
char ps_wrap_mix[2][4] = { _Generic(0, int: "ab"), _Generic(0, int: 'x', double: "yy"), 'y' };
const char* ps_wrap_ptrs[3] = { __extension__ "wp0", _Generic(0, int: "wp1"), __builtin_choose_expr(1, "wp2", 0) };
_Bool ps_wrap_bools[3] = { __extension__ "wb0", _Generic(0, int: "wb1"), 0 };

// Deeply nested (40-level) left- and right-leaning `__builtin_choose_expr`, conditional commas (#6672),
// brace-elided structs/unions/unsized struct arrays, and valid `(void)struct` in untaken arms (#6722).
#define PS_CL5(x) __builtin_choose_expr(1, __builtin_choose_expr(1, __builtin_choose_expr(1, __builtin_choose_expr(1, __builtin_choose_expr(1, (x), 0), 0), 0), 0), 0)
#define PS_CL20(x) PS_CL5(PS_CL5(PS_CL5(PS_CL5(x))))
#define PS_CL40(x) PS_CL20(PS_CL20(x))
#define PS_CR5(x) __builtin_choose_expr(0, 0, __builtin_choose_expr(0, 0, __builtin_choose_expr(0, 0, __builtin_choose_expr(0, 0, __builtin_choose_expr(0, 0, (x))))))
#define PS_CR20(x) PS_CR5(PS_CR5(PS_CR5(PS_CR5(x))))
#define PS_CR40(x) PS_CR20(PS_CR20(x))

struct PsInner
{
    char s[8];
};
struct PsOuter
{
    struct PsInner in;
    int x;
};
struct PsOuterU
{
    union Either u;
    long x;
};

char ps_deep_untaken_l[8] = __builtin_choose_expr(1, "dl40", PS_CL40(0));
char ps_deep_untaken_r[8] = __builtin_choose_expr(1, "dr40", PS_CR40(0));
char ps_deep_taken_l[] = PS_CL40("tl40");
char ps_deep_taken_r[] = PS_CR40("tr40");
char ps_qcomma[] = __builtin_choose_expr(0 ? 1, 0 : 1, "qcm", "no");
char ps_qcomma_gen[] = _Generic(0 ? 1, 2 : 3.0, double: __builtin_choose_expr(0 ? 1, 0 : 1, "qcg", 0), default: 0);
char ps_void_cast_untaken[] = __builtin_choose_expr(1, "vcs", (void)ps_wrap_rec);
char ps_tag_in_choose[] = __builtin_choose_expr(sizeof(struct PsTagChoose { int k; }) == 4, "tag", "no");
int ps_tag_in_choose_sz = (int)sizeof(struct PsTagChoose);
struct PsOuter ps_wrap_outer = { __builtin_choose_expr(1, "abc", 0), 42 };
struct PsOuterU ps_wrap_outer_u = { __builtin_choose_expr(1, "def", 0), 43 };
struct Rec ps_wrap_elided_recs[] = { __builtin_choose_expr(1, "er0", 0), 1, __builtin_choose_expr(0, 0, "er1"), 2 };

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
    REPORT(ps_ext_a);
    REPORT(ps_gen_b);
    REPORT(ps_choose_c);
    REPORT(ps_ext_unsized);
    REPORT(ps_gen_def);
    REPORT(ps_choose_false);
    REPORT(ps_wrap_nested);
    REPORT(ps_wrap_cut);
    REPORT(ps_wrap_brace);
    REPORT(ps_wrap_brace_gen);
    REPORT(ps_wrap_brace_choose);
    REPORT(ps_wrap_wide);
    REPORT(ps_wrap_u16);
    REPORT(ps_wrap_u32);
    REPORT(ps_wrap_u8);
    REPORT(ps_wrap_list1);
    REPORT(ps_wrap_list2);
    REPORT(ps_wrap_list3);
    REPORT(ps_wrap_rows);
    REPORT(ps_wrap_rec);
    ps_report("ps_wrap_tail", &ps_wrap_tail, sizeof ps_wrap_tail + 5);
    REPORT(ps_wrap_union);
    REPORT(ps_wrap_tls);
    REPORT(ps_wrap_const);
    REPORT(ps_wrap_const_read);
    REPORT(ps_wrap_cl);
    REPORT(ps_wrap_non_str);
    REPORT(ps_wrap_sub);
    REPORT(ps_wrap_mix);
    ps_report("ps_wrap_ptrs[0]", ps_wrap_ptrs[0], 4);
    ps_report("ps_wrap_ptrs[1]", ps_wrap_ptrs[1], 4);
    ps_report("ps_wrap_ptrs[2]", ps_wrap_ptrs[2], 4);
    REPORT(ps_wrap_bools);
    REPORT(ps_deep_untaken_l);
    REPORT(ps_deep_untaken_r);
    REPORT(ps_deep_taken_l);
    REPORT(ps_deep_taken_r);
    REPORT(ps_qcomma);
    REPORT(ps_qcomma_gen);
    REPORT(ps_void_cast_untaken);
    REPORT(ps_tag_in_choose);
    REPORT(ps_tag_in_choose_sz);
    REPORT(ps_wrap_outer);
    REPORT(ps_wrap_outer_u);
    REPORT(ps_wrap_elided_recs);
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
    __auto_type w_stex_sz = ({
        char t[] = __builtin_choose_expr(1, "stex", 2);
        sizeof t;
    });
    REPORT(w_stex_sz);
    struct PsOuter l_outer = { __builtin_choose_expr(1, "abc", 0), 42 + x };
    struct PsOuterU l_outer_u = { __builtin_choose_expr(1, "def", 0), 43 + x };
    struct Rec l_elided_sized[2] = { __builtin_choose_expr(1, "ls0", 0), 1 + x, __builtin_choose_expr(0, 0, "ls1"), 2 + x };
    struct Rec l_elided_unsized[] = { __builtin_choose_expr(1, "lu0", 0), 3 + x, __builtin_choose_expr(0, 0, "lu1"), 4 + x };
    struct Rec l_mix_whole[] = { __builtin_choose_expr(1, rec, "no"), __builtin_choose_expr(0, rec, "yes"), 7 + x };
    char l_deep_l[8] = __builtin_choose_expr(1, "ldl", PS_CL40(0));
    char l_deep_r[8] = __builtin_choose_expr(1, "ldr", PS_CR40(0));
    char l_deep_taken[] = PS_CL40("ltl");
    struct PsOuter l_deep_outer = { PS_CL40("ldo"), 99 };
    char l_untaken_stex[] = __builtin_choose_expr(1, "stx", ({ int z = 9; z; }));
    char l_qcomma[] = __builtin_choose_expr(0 ? 1, 0 : 1, "lqc", "no");
    char l_void_cast[] = __builtin_choose_expr(1, "lvc", (void)rec);
    char l_fb_choose[8] = { __builtin_choose_expr(sizeof(struct PsFbChoose { int k; }) == 4, 'A', 'B'), 'C' };
    char l_fb_gen[8] = { _Generic((struct PsFbGen { int k; }){ 0 }, struct PsFbGen: 'D', default: 'E'), 'F' };
    struct PsFbChoose l_fb_c = { 11 };
    struct PsFbGen l_fb_g = { 12 };
    REPORT(l_outer);
    REPORT(l_outer_u);
    REPORT(l_elided_sized);
    REPORT(l_elided_unsized);
    REPORT(l_mix_whole);
    REPORT(l_deep_l);
    REPORT(l_deep_r);
    REPORT(l_deep_taken);
    REPORT(l_deep_outer);
    REPORT(l_untaken_stex);
    REPORT(l_qcomma);
    REPORT(l_void_cast);
    REPORT(l_fb_choose);
    REPORT(l_fb_gen);
    REPORT(l_fb_c);
    REPORT(l_fb_g);
    ps_report("l_elided_cl", &(struct Rec[2]){ __builtin_choose_expr(1, "cl0", 0), 5 + x, __builtin_choose_expr(0, 0, "cl1"), 6 + x },
              sizeof(struct Rec[2]));
}

// Optimized by buster-opt -O2 (no __auto_type), exercising B1/B2 wrapped string array initializers (#6722).
void ps_wrapped_locals(int x)
{
    char w_ext[] = __extension__ "abc";
    char w_gen[] = _Generic(x, int: "def", double: L"no");
    char w_choose[] = __builtin_choose_expr(1, "ghi", ps_side_fn());
    char w_nest[] = (__extension__ (_Generic(ps_side_fn(), int: __builtin_choose_expr(0, 7, ("j" "kl")), double: 0)));
    char w_braced[] = { _Generic(0, int: "mno"), };
    char w_list1[] = __extension__ "a1", w_list2[6] = _Generic(0, int: "a2"), w_list3[] = __builtin_choose_expr(1, "a3", 0);
    Wide w_wide[] = __builtin_choose_expr(1, L"xy", 0);
    Char16 w_u16[] = _Generic(0, int: u"z");
    Char32 w_u32[] = __extension__ U"q";
    char w_rows[][6] = { __extension__ "lr0", { _Generic(0, int: "lr1") }, __builtin_choose_expr(1, "lr2", 0) };
    struct Rec w_rec = { .name = _Generic(0, int: "lrc"), .n = x + 9 };
    struct
    {
        int a[4];
        char s[16];
        int b[4];
    } w_big = { { 1, 2, 3, 4 }, _Generic(0, int: __extension__ "bigrun"), { 5, 6, 7, 8 } };
    char w_non_str[6] = { _Generic(0, int: 66, default: "abc") };
    char w_sub[6] = { _Generic(0, int: "abc")[x], (__extension__ "xyz")[2] };
    char w_mix[2][4] = { _Generic(0, int: "ab"), _Generic(0, int: 'x', double: "yy"), 'y' };
    const char* w_ptrs[2] = { __extension__ "lp0", _Generic(0, int: "lp1") };
    _Bool w_bools[2] = { __extension__ "lb0", _Generic(0, int: "lb1") };
    static char ws_ext[] = __extension__ "sext";
    static char ws_gen[] = _Generic(0, int: "sgen");
    static char ws_choose[] = __builtin_choose_expr(1, "schoose", 2);
    REPORT(w_ext);
    REPORT(w_gen);
    REPORT(w_choose);
    REPORT(w_nest);
    REPORT(w_braced);
    REPORT(w_list1);
    REPORT(w_list2);
    REPORT(w_list3);
    REPORT(w_wide);
    REPORT(w_u16);
    REPORT(w_u32);
    REPORT(w_rows);
    REPORT(w_rec);
    REPORT(w_big);
    REPORT(w_non_str);
    REPORT(w_sub);
    REPORT(w_mix);
    ps_report("w_ptrs[0]", w_ptrs[0], 4);
    ps_report("w_ptrs[1]", w_ptrs[1], 4);
    REPORT(w_bools);
    REPORT(ws_ext);
    REPORT(ws_gen);
    REPORT(ws_choose);
    ps_report("w_lit", (char[]){ _Generic(0, int: "wlit") }, sizeof(char[]){ _Generic(0, int: "wlit") });
    ps_report("w_lit_choose", (char[]){ __builtin_choose_expr(1, "wlc", 0) }, sizeof(char[]){ __builtin_choose_expr(1, "wlc", 0) });
    for (char fi[] = __extension__ "for"; fi[0] != 'h'; fi[0] += 1)
    {
        REPORT(fi);
    }
    struct PsOuter w_outer = { __builtin_choose_expr(1, "abc", 0), 42 + x };
    struct PsOuterU w_outer_u = { __builtin_choose_expr(1, "def", 0), 43 + x };
    struct Rec w_elided_sized[2] = { __builtin_choose_expr(1, "ws0", 0), 1 + x, __builtin_choose_expr(0, 0, "ws1"), 2 + x };
    struct Rec w_elided_unsized[] = { __builtin_choose_expr(1, "wu0", 0), 3 + x, __builtin_choose_expr(0, 0, "wu1"), 4 + x };
    char w_deep_l[8] = __builtin_choose_expr(1, "wdl", PS_CL40(0));
    char w_deep_r[8] = __builtin_choose_expr(1, "wdr", PS_CR40(0));
    char w_deep_taken[] = PS_CR40("wtr");
    struct PsOuter w_deep_outer = { PS_CL40("wdo"), 88 };
    char w_untaken_stex[] = __builtin_choose_expr(1, "wst", ({ int z = 9; z; }));
    char w_qcomma[] = __builtin_choose_expr(0 ? 1, 0 : 1, "wqc", "no");
    char w_void_cast[] = __builtin_choose_expr(1, "wvc", (void)w_rec);
    char w_tag[] = __builtin_choose_expr(sizeof(struct PsLocalTag { int k; }) == 4, "wlg", "no");
    int w_tag_sz = (int)sizeof(struct PsLocalTag);
    char w_fb_gen[8] = { _Generic((struct PsWFbGen { int k; }){ 0 }, struct PsWFbGen: 'G', default: 'H'), 'I' };
    int w_fb_gen_sz = (int)sizeof(struct PsWFbGen);
    REPORT(w_outer);
    REPORT(w_outer_u);
    REPORT(w_elided_sized);
    REPORT(w_elided_unsized);
    REPORT(w_deep_l);
    REPORT(w_deep_r);
    REPORT(w_deep_taken);
    REPORT(w_deep_outer);
    REPORT(w_untaken_stex);
    REPORT(w_qcomma);
    REPORT(w_void_cast);
    REPORT(w_tag);
    REPORT(w_tag_sz);
    REPORT(w_fb_gen);
    REPORT(w_fb_gen_sz);
    ps_report("w_elided_cl", &(struct Rec[2]){ __builtin_choose_expr(1, "wc0", 0), 5 + x, __builtin_choose_expr(0, 0, "wc1"), 6 + x },
              sizeof(struct Rec[2]));
    REPORT(ps_side_calls);
}

// The parts of a selection declare enumerators that the ones behind them name, and a look at the value for an array's size must leave no name behind.
enum
{
    PS_K = 0,
    PS_L = 1,
};
static char ps_part_size[] = _Generic((char (*)[PS_L + 1])0, float: sizeof(enum { PS_F = 0 }), char (*)[PS_L + 1]: "sized", default: PS_F);
static char ps_part_row[2][4] = { __builtin_choose_expr(0, sizeof(enum { PS_G = 1 }), __builtin_choose_expr(PS_G, "abc", "x")), "q" };

void ps_parts(void)
{
    REPORT(ps_part_size);
    REPORT(ps_part_row);
    {
        char a[4] = { __builtin_choose_expr(0, sizeof(enum { PS_K = 1 }), __builtin_choose_expr(PS_K, "abc", "x")) };
        REPORT(a);
    }
    {
        char a[4] = { _Generic(0, char: sizeof(enum { PS_K = 1 }), int: __builtin_choose_expr(PS_K, "gen", "x")) };
        REPORT(a);
    }
    {
        char a[4] = { __builtin_choose_expr(1, __builtin_choose_expr(PS_K, "abc", "xy"), sizeof(enum { PS_K = 1 })) };
        REPORT(a);
    }
    {
        char a[] = _Generic((char (*)[PS_L + 1])0, float: sizeof(enum { PS_L = 0 }), default: PS_L, char (*)[2]: "outside");
        REPORT(a);
    }
    {
        char a[] = { _Generic((char (*)[PS_L + 1])0, float: sizeof(enum { PS_L = 0 }), char (*)[2]: "braced") };
        REPORT(a);
    }
    {
        static char a[] = __builtin_choose_expr(PS_L, _Generic(0, char: sizeof(enum { PS_L = 0 }), int: "static"), "z");
        REPORT(a);
    }
    {
        int a[2] = { _Generic(0, int: sizeof(enum { PS_L = 5 }), default: PS_L), PS_L };
        REPORT(a);
    }
}
