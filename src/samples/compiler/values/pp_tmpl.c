// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C17 preprocessor bytecode template, redefinition invalidation, Tag-7/8 SIMD burst/patch,
// hoisted X-list streaming, hideset disjointness, and rollback torture fixture (#5101).

// 1. Dependency invalidation across redefinitions (object, function-like, and Tag-3 single alias).
#define PP_DEP_X 11
#define PP_OBJ_DEP (PP_DEP_X * 3 + 2)
#define PP_FN_DEP(a) ((a) + PP_DEP_X * 2)
#define PP_ALIAS_DEP PP_DEP_X

int pp_redef_before(int v)
{
    return PP_OBJ_DEP + PP_FN_DEP(v) + PP_ALIAS_DEP;
}

#undef PP_DEP_X
#define PP_DEP_X 29

int pp_redef_after(int v)
{
    return PP_OBJ_DEP + PP_FN_DEP(v) + PP_ALIAS_DEP;
}

#undef PP_DEP_X
#define PP_DEP_X 7

// 2. pdep >128 occurrence deduplication (same 3 idents repeated >140 times -> stays deduped)
//    and >270 distinct identifier overflow fallback (must still invalidate on redefinition).
#define PP_DEDUP_A 3
#define PP_DEDUP_B 5
#define PP_DEDUP_C 7
#define PP_DEDUP_STEP (PP_DEDUP_A + PP_DEDUP_B + PP_DEDUP_C)
#define PP_DEDUP_10 (PP_DEDUP_STEP + PP_DEDUP_STEP + PP_DEDUP_STEP + PP_DEDUP_STEP + PP_DEDUP_STEP + \
                     PP_DEDUP_STEP + PP_DEDUP_STEP + PP_DEDUP_STEP + PP_DEDUP_STEP + PP_DEDUP_STEP)
#define PP_DEDUP_BIG (PP_DEDUP_10 + PP_DEDUP_10 + PP_DEDUP_10 + PP_DEDUP_10 + PP_DEDUP_10)

int pp_pdep_dedup(void)
{
    int a = PP_DEDUP_BIG;
#undef PP_DEDUP_B
#define PP_DEDUP_B 13
    int b = PP_DEDUP_BIG;
    return a * 1000 + b;
}

// 3. Dynamic __LINE__ paste (Glue / StaticAssert pattern) and empty-operand ## pasting.
#define PP_GLUE2(a, b) a##b
#define PP_GLUE(a, b) PP_GLUE2(a, b)
#define PP_MAKE_LINE_VAR(pfx) int PP_GLUE(pfx, __LINE__) = __LINE__
#define PP_PASTE_OPT(a, b) a##b

int pp_dyn_paste(void)
{
    int base = 100;
    PP_MAKE_LINE_VAR(lv_);
    int sum = PP_GLUE(lv_, 56);
    PP_MAKE_LINE_VAR(lv_);
    sum += PP_GLUE(lv_, 58);
    int xy = 17;
    sum += PP_PASTE_OPT(x, y);
    sum += PP_PASTE_OPT(, xy);
    sum += PP_PASTE_OPT(xy, );
    PP_PASTE_OPT(, )
    return sum + base;
}

// A string of a parameter whose macros an outer call has replaced, and the same parameter as it is behind the string.
// Once the second was copied from an unset place of the stack, so further down it came out right by chance.
#define PP_SPELLED(a, b, c, d) sizeof(#d) * 100 + d, sizeof(#b) * 100 + b, sizeof(#a) * 100 + (a), sizeof(#c) + c + c
#define PP_SPELLED_BY(a, b, c, d) PP_SPELLED(a, b, c, d)
#define PP_SPELLED_BY_BOTH(a, b, c, d) PP_SPELLED_BY(a, b, c, d)

// An argument's own `##` makes a macro's name, which is replaced before an outer `##` takes it.
#define PP_JOIN2(a, b) a##b
#define PP_JOIN(a, b) PP_JOIN2(a, b)
#define PP_NUMBER(s) PP_JOIN(pp_number_, PP_NAME_##s)
#define PP_NAME_two three
// The plan for PP_DROPS is made ahead for PP_DROPPED's, with an invalid paste in it that nothing ever makes: the argument is dropped.
#define PP_STRAY(b) @##b
#define PP_DROPS(x, y) PP_DROPPED
#define PP_DROPPED PP_DROPS(PP_STRAY(_) "", )
// Arguments are counted where the text has them first.
#define PP_MINUS(a, b) b - a

enum
{
    pp_number_three = 3,
    PP_DROPPED = 4,
};

const int pp_spelled[] = {
    PP_SPELLED_BY_BOTH(1 + 2 * 3, 1234, (5 - 6), 78),
    PP_NUMBER(two),
    PP_MINUS(__COUNTER__, __COUNTER__),
};
const unsigned pp_spelled_count = sizeof(pp_spelled) / sizeof(pp_spelled[0]);

// 4. Tag-8 1-param and 2-param fast patcher: plain args, Tag-2/3 macro args, comma guard, float arg.
#define PP_FIVE 5
#define PP_SIX_A PP_FIVE
#define PP_MASK_F 0x2a
#define PP_COMMA ,
#define PP_WRAP1(x) ((x) * 3 + (x) + 1)
#define PP_HAS_PROP(p, f) (((p) & (f)) != 0 ? ((p) + (f)) : ((p) ^ (f)))
#define PP_ADD2(a, b) ((a) + (b))
#define PP_FLT_WRAP(x) ((x) + 0.5f)
#define PP_PAIR_VAL 10, 20
#define PP_OUTER_NESTED(a) PP_ADD2(a)

int pp_tag8_cases(int x)
{
    int r = 0;
    r += PP_WRAP1(x);
    r += PP_WRAP1(4);
    r += PP_WRAP1(PP_FIVE);
    r += PP_WRAP1(PP_SIX_A);
    r += PP_WRAP1(x + 2);
    r += PP_HAS_PROP(x, PP_MASK_F);
    r += PP_HAS_PROP(PP_FIVE, PP_MASK_F);
    r += PP_HAS_PROP(x + 1, 0x0f);
    r += PP_OUTER_NESTED(PP_PAIR_VAL);
    float f = PP_FLT_WRAP(1.25f);
    return r + (int)(f * 16.0f);
}

// 5. Tag-7 4-call SIMD burst ((lit, param0) shrinking macro like ZYDIS_NOTMIN(x) -> , x):
//    plain 9x burst, Tag-2 9x burst, mixed plain + Tag-2 + Tag-3 + empty + gap + float arg.
#define PP_NOTMIN(x) , x
#define PP_Z0 0
#define PP_Z1 1
#define PP_Z2 2
#define PP_Z_ALIAS PP_Z2
#define PP_Z_EMPTY

int pp_tag7_burst(void)
{
    static const int plain_tbl[] = {
        7 PP_NOTMIN(1) PP_NOTMIN(2) PP_NOTMIN(3) PP_NOTMIN(4)
          PP_NOTMIN(5) PP_NOTMIN(6) PP_NOTMIN(7) PP_NOTMIN(8) PP_NOTMIN(9)
    };
    static const int tag2_tbl[] = {
        3 PP_NOTMIN(PP_Z0) PP_NOTMIN(PP_Z1) PP_NOTMIN(PP_Z2) PP_NOTMIN(PP_Z1)
          PP_NOTMIN(PP_Z0) PP_NOTMIN(PP_Z2) PP_NOTMIN(PP_Z1) PP_NOTMIN(PP_Z0) PP_NOTMIN(PP_Z2)
    };
    static const int mix_tbl[] = {
        5 PP_NOTMIN(PP_Z1) PP_NOTMIN(4) PP_NOTMIN(PP_Z_ALIAS) PP_NOTMIN(PP_Z0),
        99 PP_NOTMIN(PP_Z2) PP_NOTMIN(PP_Z_EMPTY) 11 PP_NOTMIN(PP_Z1)
    };
    static const float flt_tbl[] = {
        0.5f PP_NOTMIN(1.25f) PP_NOTMIN(2.5f) PP_NOTMIN(3.75f) PP_NOTMIN(4.0f)
    };
    int s = 0;
    for (unsigned i = 0u; i < sizeof(plain_tbl) / sizeof(plain_tbl[0]); i += 1u) s += plain_tbl[i] * (int)(i + 1u);
    for (unsigned i = 0u; i < sizeof(tag2_tbl) / sizeof(tag2_tbl[0]); i += 1u) s += tag2_tbl[i] * (int)(i + 3u);
    for (unsigned i = 0u; i < sizeof(mix_tbl) / sizeof(mix_tbl[0]); i += 1u) s += mix_tbl[i] * (int)(i + 5u);
    for (unsigned i = 0u; i < sizeof(flt_tbl) / sizeof(flt_tbl[0]); i += 1u) s += (int)(flt_tbl[i] * 8.0f);
    return s;
}

// 6. Hoisted Direct-SoA X-list streaming: >32-tok WF_MAC_OBJECT X-list under 4 X definitions
//    (plain, ## paste, # stringify, empty) + 1-param WF_MAC_FUNC X-list.
#define PP_OBJ_XLIST \
    X(Alpha, 11)     \
    X(Beta, 22)      \
    X(Gamma, 33)     \
    X(Delta, 44)     \
    X(Epsilon, 55)   \
    X(Zeta, 66)      \
    X(Eta, 77)       \
    X(Theta, 88)

#define X(name, val) XTAG_##name = (val),
enum PpXEnum
{
    PP_OBJ_XLIST
    XTAG_COUNT
};
#undef X

#define X(name, val) (val) +
int pp_xlist_obj(void)
{
    int sum = PP_OBJ_XLIST 0;
#undef X
#define X(name, val) #name,
    static const char* const names[] = { PP_OBJ_XLIST };
#undef X
#define X(name, val)
    PP_OBJ_XLIST
#undef X
    int slen = 0;
    for (unsigned i = 0u; i < sizeof(names) / sizeof(names[0]); i += 1u)
    {
        for (const char* p = names[i]; *p != '\0'; p += 1) slen += (int)(unsigned char)*p;
    }
    return sum + XTAG_Alpha + XTAG_Theta + slen;
}

#define PP_FN_XLIST(F) \
    F(One, 3)          \
    F(Two, 6)          \
    F(Three, 9)        \
    F(Four, 12)        \
    F(Five, 15)        \
    F(Six, 18)

#define PP_XF_SUM(name, v) ((v) * 2) +
#define PP_XF_TAG(name, v) int xfn_##name = (v);

int pp_xlist_func(void)
{
    PP_FN_XLIST(PP_XF_TAG)
    int s = PP_FN_XLIST(PP_XF_SUM) 0;
    return s + xfn_One + xfn_Six;
}

// 7. Self-referential hidesets and mutual recursion (active_bloom / dep_bloom disjointness).
static int pp_self_fn(int x) { return x * 5 + 1; }
static int pp_mut_a(int x) { return x + 7; }
static int pp_mut_b(int x) { return x * 3; }

#define pp_self_fn(x) (10 + pp_self_fn((x) + 1))
#define pp_mut_a(x) (2 + pp_mut_b((x) + 1))
#define pp_mut_b(x) (3 + pp_mut_a((x) + 2))

int pp_hidesets(int x)
{
    return pp_self_fn(x) + pp_mut_a(x) + pp_mut_b(x);
}

// 8. #exp multi-token spacing (WF_BC_STR_EXP), variadic GNU comma elision, and __COUNTER__ exactness.
#define PP_STR1(x) #x
#define PP_STR(x) PP_STR1(x)
#define PP_EXPR_TOK a + b * 2
#define PP_CNT_ADD(x) (__COUNTER__ + (x))

static int pp_sum4(int a, int b, int c, int d)
{
    return a * 1 + b * 2 + c * 3 + d * 4;
}

#define PP_VA_CALL(a, ...) pp_sum4(a, ##__VA_ARGS__, 0, 0, 0)
#define PP_VA_EXACT(a, b, ...) pp_sum4(a, b, ##__VA_ARGS__)

int pp_str_va_counter(void)
{
    const char* s1 = PP_STR(PP_EXPR_TOK);
    const char* s2 = PP_STR1(PP_EXPR_TOK);
    int h = 0;
    for (const char* p = s1; *p != '\0'; p += 1) h = h * 31 + (int)(unsigned char)*p;
    for (const char* p = s2; *p != '\0'; p += 1) h = h * 31 + (int)(unsigned char)*p;
    int c0 = PP_CNT_ADD(10);
    int c1 = PP_CNT_ADD(20);
    int c2 = __COUNTER__;
    int v0 = PP_VA_EXACT(1, 2, 3, 4);
    return h + c0 * 7 + c1 * 11 + c2 * 13 + v0;
}

// 9. >272 distinct identifiers in one macro body (exercises pdep_ovf -> UINT32_MAX fallback invalidation).
#define PP_OVF_TAIL 17
#define PP_OVF_ROW(r) (r##0 + r##1 + r##2 + r##3 + r##4 + r##5 + r##6 + r##7 + r##8 + r##9)
#define PP_OVF_280 \
    (o00 + o01 + o02 + o03 + o04 + o05 + o06 + o07 + o08 + o09 + \
     o10 + o11 + o12 + o13 + o14 + o15 + o16 + o17 + o18 + o19 + \
     o20 + o21 + o22 + o23 + o24 + o25 + o26 + o27 + o28 + o29 + \
     o30 + o31 + o32 + o33 + o34 + o35 + o36 + o37 + o38 + o39 + \
     o40 + o41 + o42 + o43 + o44 + o45 + o46 + o47 + o48 + o49 + \
     o50 + o51 + o52 + o53 + o54 + o55 + o56 + o57 + o58 + o59 + \
     o60 + o61 + o62 + o63 + o64 + o65 + o66 + o67 + o68 + o69 + \
     o70 + o71 + o72 + o73 + o74 + o75 + o76 + o77 + o78 + o79 + \
     o80 + o81 + o82 + o83 + o84 + o85 + o86 + o87 + o88 + o89 + \
     o90 + o91 + o92 + o93 + o94 + o95 + o96 + o97 + o98 + o99 + \
     p00 + p01 + p02 + p03 + p04 + p05 + p06 + p07 + p08 + p09 + \
     p10 + p11 + p12 + p13 + p14 + p15 + p16 + p17 + p18 + p19 + \
     p20 + p21 + p22 + p23 + p24 + p25 + p26 + p27 + p28 + p29 + \
     p30 + p31 + p32 + p33 + p34 + p35 + p36 + p37 + p38 + p39 + \
     p40 + p41 + p42 + p43 + p44 + p45 + p46 + p47 + p48 + p49 + \
     p50 + p51 + p52 + p53 + p54 + p55 + p56 + p57 + p58 + p59 + \
     p60 + p61 + p62 + p63 + p64 + p65 + p66 + p67 + p68 + p69 + \
     p70 + p71 + p72 + p73 + p74 + p75 + p76 + p77 + p78 + p79 + \
     p80 + p81 + p82 + p83 + p84 + p85 + p86 + p87 + p88 + p89 + \
     p90 + p91 + p92 + p93 + p94 + p95 + p96 + p97 + p98 + p99 + \
     q00 + q01 + q02 + q03 + q04 + q05 + q06 + q07 + q08 + q09 + \
     q10 + q11 + q12 + q13 + q14 + q15 + q16 + q17 + q18 + q19 + \
     q20 + q21 + q22 + q23 + q24 + q25 + q26 + q27 + q28 + q29 + \
     q30 + q31 + q32 + q33 + q34 + q35 + q36 + q37 + q38 + q39 + \
     q40 + q41 + q42 + q43 + q44 + q45 + q46 + q47 + q48 + q49 + \
     q50 + q51 + q52 + q53 + q54 + q55 + q56 + q57 + q58 + q59 + \
     q60 + q61 + q62 + q63 + q64 + q65 + q66 + q67 + q68 + q69 + \
     q70 + q71 + q72 + q73 + q74 + q75 + q76 + q77 + q78 + q79 + PP_OVF_TAIL)

enum PpOvfEnums
{
    o00 = 1, o01, o02, o03, o04, o05, o06, o07, o08, o09,
    o10, o11, o12, o13, o14, o15, o16, o17, o18, o19,
    o20, o21, o22, o23, o24, o25, o26, o27, o28, o29,
    o30, o31, o32, o33, o34, o35, o36, o37, o38, o39,
    o40, o41, o42, o43, o44, o45, o46, o47, o48, o49,
    o50, o51, o52, o53, o54, o55, o56, o57, o58, o59,
    o60, o61, o62, o63, o64, o65, o66, o67, o68, o69,
    o70, o71, o72, o73, o74, o75, o76, o77, o78, o79,
    o80, o81, o82, o83, o84, o85, o86, o87, o88, o89,
    o90, o91, o92, o93, o94, o95, o96, o97, o98, o99,
    p00, p01, p02, p03, p04, p05, p06, p07, p08, p09,
    p10, p11, p12, p13, p14, p15, p16, p17, p18, p19,
    p20, p21, p22, p23, p24, p25, p26, p27, p28, p29,
    p30, p31, p32, p33, p34, p35, p36, p37, p38, p39,
    p40, p41, p42, p43, p44, p45, p46, p47, p48, p49,
    p50, p51, p52, p53, p54, p55, p56, p57, p58, p59,
    p60, p61, p62, p63, p64, p65, p66, p67, p68, p69,
    p70, p71, p72, p73, p74, p75, p76, p77, p78, p79,
    p80, p81, p82, p83, p84, p85, p86, p87, p88, p89,
    p90, p91, p92, p93, p94, p95, p96, p97, p98, p99,
    q00, q01, q02, q03, q04, q05, q06, q07, q08, q09,
    q10, q11, q12, q13, q14, q15, q16, q17, q18, q19,
    q20, q21, q22, q23, q24, q25, q26, q27, q28, q29,
    q30, q31, q32, q33, q34, q35, q36, q37, q38, q39,
    q40, q41, q42, q43, q44, q45, q46, q47, q48, q49,
    q50, q51, q52, q53, q54, q55, q56, q57, q58, q59,
    q60, q61, q62, q63, q64, q65, q66, q67, q68, q69,
    q70, q71, q72, q73, q74, q75, q76, q77, q78, q79
};

int pp_pdep_overflow(void)
{
    int a = PP_OVF_280;
#undef PP_OVF_TAIL
#define PP_OVF_TAIL 99
    int b = PP_OVF_280;
    return (b - a) * 100000 + (a & 0x7fff);
}

// 10. C17 rescan forming a new function-like macro call from a substituted parameter (c-testsuite 00138.c).
#define PP_M_ID(x) ((x) + 19)
#define PP_M_ALIAS PP_M_ID
#define PP_APPLY(fn, arg) fn(arg)
#define PP_APPLY_ADJ(fn, arg) fn arg

static int pp_plain_cb(int v) { return v * 2 + 1; }

int pp_param_call(int v)
{
    int a = PP_APPLY(PP_M_ID, v);
    int b = PP_APPLY(PP_M_ALIAS, v + 3);
    int c = PP_APPLY(pp_plain_cb, v);
    int d = PP_APPLY_ADJ(PP_M_ID, (v + 7));
    return a + b * 3 + c * 5 + d * 7;
}

// Identifiers on either side of a 16-token group boundary. Argument
// prescan defers the outer calls. Token pasting must keep its raw operand.
#define PP_N_JOIN(a, b) a##b
#define PP_N_ADD(a, b) ((a) + (b))
#define PP_N_LAST 13
#define PP_N_PAIR(a) PP_N_ADD(PP_N_ADD((a), PP_N_LAST), PP_N_JOIN(PP_N_, LAST))
#define PP_N_ALL(a) PP_N_ADD(PP_N_PAIR(a), PP_N_PAIR(PP_N_PAIR(a))) + (a) + PP_N_LAST

int pp_name_groups(int v)
{
    int first = PP_N_ALL(v);
#undef PP_N_LAST
#define PP_N_LAST 29
    return first * 1000 + PP_N_ALL(v + 3);
}

// 11. Arity-specialized variadic cm=3 templates (#5489 M6): musl-style __SYSCALL_NARGS/DISP/CONCAT,
//     self-referential __syscallN, empty args, va_argc 1..8 & 9, comma-in-prescanned-arg, dropped args,
//     __COUNTER__ in variadic args, and dependency redefinition invalidation.
static int pp_sc0(int n) { return n * 10 + 1; }
static int pp_sc1(int n, int a) { return n * 10 + a * 2; }
static int pp_sc2(int n, int a, int b) { return n * 10 + a * 2 + b * 3; }
static int pp_sc3(int n, int a, int b, int c) { return n * 10 + a * 2 + b * 3 + c * 4; }
static int pp_sc4(int n, int a, int b, int c, int d) { return n * 10 + a * 2 + b * 3 + c * 4 + d * 5; }
static int pp_sc5(int n, int a, int b, int c, int d, int e) { return n * 10 + a * 2 + b * 3 + c * 4 + d * 5 + e * 6; }
static int pp_sc6(int n, int a, int b, int c, int d, int e, int f) { return n * 10 + a * 2 + b * 3 + c * 4 + d * 5 + e * 6 + f * 7; }
static int pp_sc7(int n, int a, int b, int c, int d, int e, int f, int g) { return n * 10 + a * 2 + b * 3 + c * 4 + d * 5 + e * 6 + f * 7 + g * 8; }
static int pp_sc8(int n, int a, int b, int c, int d, int e, int f, int g, int h) { return n * 10 + a * 2 + b * 3 + c * 4 + d * 5 + e * 6 + f * 7 + g * 8 + h * 9; }

#define PP_SCC(x) ((int)((x) + 1))
#define pp_sc1(n, a) pp_sc1((n), PP_SCC(a))
#define pp_sc2(n, a, b) pp_sc2((n), PP_SCC(a), PP_SCC(b))
#define pp_sc3(n, a, b, c) pp_sc3((n), PP_SCC(a), PP_SCC(b), PP_SCC(c))
#define pp_sc4(n, a, b, c, d) pp_sc4((n), PP_SCC(a), PP_SCC(b), PP_SCC(c), PP_SCC(d))
#define pp_sc5(n, a, b, c, d, e) pp_sc5((n), PP_SCC(a), PP_SCC(b), PP_SCC(c), PP_SCC(d), PP_SCC(e))
#define pp_sc6(n, a, b, c, d, e, f) pp_sc6((n), PP_SCC(a), PP_SCC(b), PP_SCC(c), PP_SCC(d), PP_SCC(e), PP_SCC(f))
#define pp_sc7(n, a, b, c, d, e, f, g) pp_sc7((n), PP_SCC(a), PP_SCC(b), PP_SCC(c), PP_SCC(d), PP_SCC(e), PP_SCC(f), PP_SCC(g))
#define pp_sc8(n, a, b, c, d, e, f, g, h) pp_sc8((n), PP_SCC(a), PP_SCC(b), PP_SCC(c), PP_SCC(d), PP_SCC(e), PP_SCC(f), PP_SCC(g), PP_SCC(h))

#define PP_NARGS_X(a, b, c, d, e, f, g, h, i, n, ...) n
#define PP_NARGS(...) PP_NARGS_X(__VA_ARGS__, 8, 7, 6, 5, 4, 3, 2, 1, 0, )
#define PP_CAT_X(a, b) a##b
#define PP_CAT(a, b) PP_CAT_X(a, b)
#define PP_DISP(b, ...) PP_CAT(b, PP_NARGS(__VA_ARGS__))(__VA_ARGS__)
#define PP_SC(...) PP_DISP(pp_sc, __VA_ARGS__)
#define PP_SC_RET(...) (100 + PP_SC(__VA_ARGS__))

#define PP_OPEN2(x, a, b) pp_sc2(3, a, b)
#define PP_OPEN3(x, a, b, c) pp_sc3(4, a, b, c)
#define PP_OPEN(...) PP_DISP(PP_OPEN, , __VA_ARGS__)

#define PP_NINTH(a, b, c, d, e, f, g, h, i, ...) i
#define PP_COUNT(...) PP_NINTH(__VA_ARGS__, 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define PP_OFFS(...) PP_COUNT(__VA_ARGS__), { __VA_ARGS__ }
#define PP_DROP_FIRST_X(a, b, ...) (b)
#define PP_DROP_FIRST(...) PP_DROP_FIRST_X(__VA_ARGS__, 0)
#define PP_PAIR_VA 10, 20
#define PP_TRIPLE_VA 2, 3, 4
#define PP_OUTER_ID(x) (x)

int pp_va_spec(int v)
{
    int r = 0;
    // Interleaved arities 1..8 plus 9 (Prosser fallback).
    r += PP_SC(v);
    r += PP_SC(v, 2, 3, 4);
    r += PP_SC(v, 5);
    r += PP_SC(v, 1, 2, 3, 4, 5, 6);
    r += PP_SC(v, 2, 3, 4);
    r += PP_SC(v, 1, 2);
    r += PP_SC(v, 1, 2, 3, 4, 5, 6, 7);
    r += PP_SC(v, 1, 2, 3, 4, 5, 6, 7, 8);
    r += PP_SC_RET(v, 3, 4);
    r += PP_SC_RET(v, 1, 2, 3, 4, 5);
    r += PP_OPEN(v, 7);
    r += PP_OPEN(v, 7, 9);
    // Nested inside outer macro (exercises BUSTER_WF_CF_BLUE_PAINT guard -> Prosser).
    r += PP_OUTER_ID(PP_SC(v, 2, 3));
    // Prescanned top-level comma in argument + dropped-arg comma guard.
    struct { int cnt; int arr[4]; } o1 = { PP_OFFS(1, 2, 3) };
    struct { int cnt; int arr[4]; } o2 = { PP_OFFS(PP_PAIR_VA) };
    r += o1.cnt * 100 + o1.arr[0] + o1.arr[2];
    r += o2.cnt * 100 + o2.arr[0] + o2.arr[1];
    r += PP_COUNT() * 17;
    r += PP_COUNT(PP_TRIPLE_VA) * 19;
    r += PP_COUNT(PP_PAIR_VA, 99) * 23;
    r += PP_SC(PP_PAIR_VA, 30);
    // __COUNTER__ in variadic arguments (including dropped first arg and discarded args).
    int c_a = PP_DROP_FIRST(__COUNTER__, __COUNTER__);
    int c_b = PP_COUNT(__COUNTER__, __COUNTER__);
    int c_c = PP_SC(__COUNTER__, __COUNTER__);
    int c_d = __COUNTER__;
    r += c_a * 3 + c_b * 5 + c_c + c_d * 7;
    // Dependency redefinition invalidation for already-cached arities.
#undef PP_SCC
#define PP_SCC(x) ((int)((x) * 3 + 2))
    r += PP_SC(v, 5);
    r += PP_SC(v, 2, 3, 4);
    r += PP_SC_RET(v, 3, 4);
    // GNU comma elision with 0 and non-0 variadic args.
    r += PP_VA_CALL(v);
    r += PP_VA_EXACT(v, 2, 5, 6);
    return r;
}

// 12. Clean cm=3 wrappers: self-identity (#define X X like FORCE_EVAL/stderr), inert func-like
//     (lane_range/lane_idx), true blue-paint (stbi__errpuc), and WF_MAC_SINGLE -> WF_MAC_FUNC alias.
static int pp_fe_acc = 0;
static inline void pp_force_eval_i(int x) { pp_fe_acc += x * 3 + 1; }
static inline void pp_force_eval_l(long x) { pp_fe_acc += (int)x * 5 + 2; }
#define pp_force_eval_i pp_force_eval_i
#define pp_force_eval_l pp_force_eval_l
#define PP_FORCE_EVAL(x) do { \
    if (sizeof(x) == sizeof(int)) { pp_force_eval_i(x); } \
    else { pp_force_eval_l(x); } \
} while (0)

typedef struct PpLaneCtx PpLaneCtx;
struct PpLaneCtx { int lane_idx; int lane_count; };
static PpLaneCtx pp_g_lane = { 3, 8 };
static PpLaneCtx* pp_lane_sel(void) { return &pp_g_lane; }
#define pp_lane_idx() (pp_lane_sel()->lane_idx)
#define pp_lane_count() (pp_lane_sel()->lane_count)
#define PP_LANE_RANGE(cnt) (pp_lane_idx() * 100 + pp_lane_count() * 10 + (cnt))

static int pp_stbi_err(int x) { return x * 7 + 3; }
#define pp_stbi_err(x, y) pp_stbi_err(x)
#define PP_STBI_WRAP(x, y) ((int)(pp_stbi_err(x, y) + 11))

static int pp_real_add_fn(int a, int b) { return a * 11 + b * 13; }
#define pp_real_add_fn(a, b) ((a) * 17 + (b) * 19)
#define PP_ALIAS_ADD pp_real_add_fn
static int pp_cyc_fn(int x) { return x + 41; }
#define PP_CYC_ALIAS pp_cyc_fn
#define pp_cyc_fn(x) (5 + PP_CYC_ALIAS((x) + 1))

#define PP_BP_A PP_BP_B
#define PP_BP_B PP_BP_A
#define PP_BP_WRAP (PP_BP_A + 1)

int pp_cm3_wrappers(int v)
{
    pp_fe_acc = 0;
    int a = v + 1;
    long b = (long)(v + 2);
    PP_FORCE_EVAL(a);
    PP_FORCE_EVAL(b);
    int r = pp_fe_acc;
    r += PP_LANE_RANGE(v);
    r += PP_OUTER_ID(PP_LANE_RANGE(v + 2));
    r += PP_STBI_WRAP(v, 999);
    r += PP_STBI_WRAP(v + 4, 888);
    r += PP_OUTER_ID(PP_STBI_WRAP(v + 1, 777));
    r += PP_ALIAS_ADD(v, 3);
    int (*fp)(int, int) = PP_ALIAS_ADD;
    r += fp(v, 3);
    r += PP_CYC_ALIAS(v);
    int PP_BP_A = 23;
    r += PP_BP_WRAP;
    r += PP_OUTER_ID(PP_BP_WRAP);
#undef pp_force_eval_i
#define pp_force_eval_i(x) (pp_fe_acc += (x) * 9)
    PP_FORCE_EVAL(a);
    r += pp_fe_acc;
    return r;
}

// 13. Symbolic composition (cm=4/5/7, including ##), precomputed param-use masks,
//     64-wide paren/comma scanning across >64-token args, and VFS SPELL/STR literals (#5270).
#define PP_C_EMPTY(a, b)
#define PP_C_CONST(a) (0x1f + 'A' + 7)
#define PP_C_OBJ_CONST (0x20 + 010)
#define PP_C_LEAF(x, y) (((x) * 3) + ((y) * 5) + PP_C_OBJ_CONST)
#define PP_C_MID(a, b) (PP_C_LEAF((a) + 1, (b) + 2) + PP_C_CONST(a))
#define PP_C_TOP(v) (PP_C_MID((v), (v) + 4) + PP_C_CONST(v) PP_C_EMPTY(v, v + 1))

#define PP_C_PASTE_INNER(a) a##_suf
#define PP_C_PASTE_WRAP(x) PP_C_PASTE_INNER(x)
#define PP_C_PASTE_OUTER(p) (PP_C_PASTE_WRAP(p) + PP_C_PASTE_INNER(v0))
#define PP_C_PASTE_EMPTY_INNER(a) a##v0_suf
#define PP_C_PASTE_EMPTY_WRAP(x) PP_C_PASTE_EMPTY_INNER(x)
#define PP_C_PASTE_EMPTY_OUTER() PP_C_PASTE_EMPTY_WRAP()
#define PP_C_VAL v1

// Paste producing a macro name (must not skip rescan or break hide-set blue-painting).
#define PP_C_PMAC_RES 43
#define PP_C_PMAC_IN(a) a##_RES
#define PP_C_PMAC_WRAP(x) PP_C_PMAC_IN(x)
#define PP_C_PMAC_OUT() PP_C_PMAC_WRAP(PP_C_PMAC)

// Self-pasting macro hide-set edge case inside composed ## chain.
static int pp_c_selfp(int x) { return x * 2 + 9; }
#define pp_c_selfp(a) a##pp_c_selfp
#define PP_C_SELFP_WRAP(x) pp_c_selfp(x)
#define PP_C_SELFP_OUT(v) PP_C_SELFP_WRAP()(v)

// Mixed raw + non-raw param use in HAS_PASTE macro (exercises wf_pp_pack_paste_pmasks_cold).
#define PP_C_MIX_RAW(a, b) ((a) + a##_suf + (b))
#define PP_C_MIX_CALL(p) PP_C_MIX_RAW(v0, (p))

// Dropped param containing comma-macro in composed cm=4/5/7.
#define PP_C_DROP_WRAP(a, b) (PP_C_CONST(a) + (b))
#define PP_C_DROP_COMMA 100, 200
#define PP_C_DROP_CALL(x) PP_C_DROP_WRAP(x, 11)

// 64-wide paren/comma scan crossing >64 tokens + flat calls + 0-arg + 16-arg.
#define PP_C_ZERO() 19
#define PP_C_FLAT(x) ((x) + 2)
#define PP_C_SUM16(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15) \
    ((a0) + (a1) + (a2) + (a3) + (a4) + (a5) + (a6) + (a7) +                            \
     (a8) + (a9) + (a10) + (a11) + (a12) + (a13) + (a14) + (a15))
#define PP_C_WIDE_ARG(v)                                                                    \
    PP_C_LEAF((((v) + 1) + ((v) + 2) + ((v) + 3) + ((v) + 4) + ((v) + 5) + ((v) + 6) +      \
               ((v) + 7) + ((v) + 8) + ((v) + 9) + ((v) + 10) + ((v) + 11) + ((v) + 12)),   \
              (((v) + 13) + ((v) + 14) + ((v) + 15) + ((v) + 16))) +                        \
        PP_C_FLAT(v) + PP_C_FLAT((v) + 1) + PP_C_ZERO() +                                   \
        PP_C_SUM16(v, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15)

// VFS string literal + spelled literal macro.
#define PP_C_TAG_STR "compose_5270"
#define PP_C_STR_WRAP(i) ((int)(unsigned char)(PP_C_TAG_STR[(i)]) + 0x0au)

// Hot composed outer macro whose transitive function-like callee is redefined,
// with a nested argument crossing 64- and 128-token boundaries (exercises
// transitive pdep invalidation together with multi-word range/paren scans).
#define PP_C_WIDE_MAC 13
#define PP_C_TRANS_LEAF(a, b) (((a) * 2) + ((b) * 3) + 5)
#define PP_C_TRANS_MID(x, y) (PP_C_TRANS_LEAF((x) + 1, (y) + 2) + 7)
#define PP_C_TRANS_OUTER(v)                                                                 \
    PP_C_TRANS_MID((((v) + 1) + ((v) + 2) + ((v) + 3) + ((v) + 4) + ((v) + 5) + ((v) + 6) + \
                    ((v) + 7) + ((v) + 8) + ((v) + 9) + ((v) + 10) + ((v) + 11) +           \
                    ((v) + PP_C_WIDE_MAC) + ((v) + 14) + ((v) + 15) + ((v) + 16) +          \
                    ((v) + 17) + ((v) + 18) + ((v) + 19) + ((v) + 20) + ((v) + 21) +        \
                    ((v) + 22) + ((v) + 23) + ((v) + PP_C_WIDE_MAC)),                       \
                   (((v) + 24) + ((v) + 25)))
#define PP_C_TRANS_OUTER_PURE(v)                                                            \
    PP_C_TRANS_MID((((v) + 1) + ((v) + 2) + ((v) + 3) + ((v) + 4) + ((v) + 5) + ((v) + 6) + \
                    ((v) + 7) + ((v) + 8) + ((v) + 9) + ((v) + 10) + ((v) + 11) +           \
                    ((v) + 12) + ((v) + 13) + ((v) + 14) + ((v) + 15) + ((v) + 16)),        \
                   (((v) + 17) + ((v) + 18)))

int pp_compose_soa(int v)
{
    int v0 = v + 1;
    int v0_suf = v * 3 + 7;
    int v1_suf = v * 5 + 11;
    // Pre-warm callees so outer macros compose them from compiled cm=4/5/7 plans.
    PP_C_EMPTY(1, 2);
    int r = PP_C_CONST(v) + PP_C_OBJ_CONST + PP_C_LEAF(v, v + 1) + PP_C_MID(v, v + 2);
    r += PP_C_TRANS_LEAF(v, v + 1) + PP_C_TRANS_MID(v, v + 2);
    r += PP_C_PASTE_WRAP(v0);
    r += PP_C_PASTE_EMPTY_WRAP();
    r += PP_C_PMAC_WRAP(PP_C_PMAC);
    r += PP_C_SELFP_WRAP()(v);
    // Now compile and invoke outer composing macros.
    r += PP_C_TOP(v);
    r += PP_C_PASTE_OUTER(PP_C_VAL);
    r += PP_C_PASTE_EMPTY_OUTER();
    r += PP_C_PMAC_OUT();
    r += PP_C_SELFP_OUT(v + 3);
    r += PP_C_MIX_CALL(v + 5);
    r += PP_C_DROP_CALL(v);
    r += PP_C_WIDE_ARG(v);
    r += PP_C_STR_WRAP(0) + PP_C_STR_WRAP(7);
    // Hot composed outer macros with >64- and >128-token nested arguments before redefinition.
    r += PP_C_TRANS_OUTER(v) + PP_C_TRANS_OUTER_PURE(v);
    r += PP_C_TRANS_OUTER(v + 1) + PP_C_TRANS_OUTER_PURE(v + 1);
    r += PP_C_TRANS_OUTER(v + 2) + PP_C_TRANS_OUTER_PURE(v + 2);
    // Verify transitive pdep invalidation when leaf object and function callees are redefined.
#undef PP_C_OBJ_CONST
#define PP_C_OBJ_CONST (0x40 + 020)
    r += PP_C_TOP(v + 1);
#undef PP_C_TRANS_LEAF
#define PP_C_TRANS_LEAF(a, b) (((a) * 5) - ((b) * 2) + 19)
    r += PP_C_TRANS_OUTER(v) + PP_C_TRANS_OUTER_PURE(v);
    r += PP_C_TRANS_OUTER(v + 3) + PP_C_TRANS_OUTER_PURE(v + 3);
#undef PP_C_WIDE_MAC
#define PP_C_WIDE_MAC 29
    r += PP_C_TRANS_OUTER(v + 4);
    return r;
}

// 17. A name that # or ## takes out of a macro's plan (#6326): the plan of PP_NAMED or PP_JOINED, made while PP_UNSET is no
//     macro, must not outlive the definition of PP_UNSET, nor of the name it stands for. PP_DROPPED's parameter goes unused.
#define PP_STR1(x) #x
#define PP_STR(x) PP_STR1(x)
#define PP_VIA PP_UNSET
#define PP_NAMED PP_STR(PP_VIA)
#define PP_JOINED PP_GLUE(PP_VIA, 7)
#define PP_DROP(a, b) b
#define PP_DROPPED PP_DROP(PP_VIA, PP_STR(PP_VIA))
#define PP_NAMED_ARG(x) PP_STR(PP_VIA x)

static int PP_UNSET7 = 1000;
const char pp_plan_before[] = PP_NAMED "|" PP_DROPPED "|" PP_NAMED_ARG(1);

int pp_joined_before(void)
{
    return PP_JOINED;
}

#define PP_UNSET 5
const char pp_plan_after[] = PP_NAMED "|" PP_DROPPED "|" PP_NAMED_ARG(2);

int pp_joined_after(void)
{
    return PP_JOINED;
}

#undef PP_UNSET
#define PP_UNSET PP_NEXT
const char pp_plan_next[] = PP_NAMED "|" PP_DROPPED "|" PP_NAMED_ARG(3);

// 18. The blank before a macro's name or a parameter goes before the first token that replaces it, in a plan too (#6326):
//     each PP_B* makes its string while its plan is made.
#define PP_INNER ( 1 + 2 )
#define PP_OUTER ( 3 + PP_INNER -PP_INNER )
#define PP_CALL(x) ( x * 2 ) [x] (x )
#define PP_ID(x) x
#define PP_CALLS(x) - PP_ID(x) + PP_ID( x ) -PP_ID(x)
#define PP_SIX PP_GLUE(6, L)
#define PP_B1 PP_STR(PP_OUTER)
#define PP_B2 PP_STR(PP_CALL(1) PP_CALL(PP_INNER))
#define PP_B3 PP_STR(PP_CALLS(4))
#define PP_B4 PP_STR(- PP_SIX -PP_SIX)
#define PP_B5 PP_STR(a PP_CALL(b)PP_CALL(c) d)

const char pp_plan_blanks[] = PP_B1 "|" PP_B2 "|" PP_B3 "|" PP_B4 "|" PP_B5;
int pp_plan_sum(void)
{
    return PP_OUTER PP_CALLS(9);
}
const char pp_plan_blanks_again[] = PP_B1 "|" PP_STR(PP_OUTER) "|" PP_B3 "|" PP_STR(PP_CALLS(4));

// 19. Two macros that are a parenthesis each can enclose a comma that a plan takes for the call's (#6207). They stand in front of the
//     other macros whose parentheses don't match: the first one that is read has all plans look for them.
#define PP_O_LEFT (
#define PP_O_RIGHT )
#define PP_O_FIRST(a, ...) a
#define PP_O_GROUPED(p, q) PP_O_FIRST(p 1, 2 q)

int pp_grouped(void)
{
    return PP_O_GROUPED(PP_O_LEFT, PP_O_RIGHT);
}

// 20. A pasted name that a macro hands to another one is replaced before that call (C17 6.10.3.1p1), so a plan with the call written
//     out can't use it (#6207). A row for each place that the name can have, and one where it names no macro.
enum
{
    pp_h_value = 40,
    pp_h_value_1 = 7,
    PP_H_NAME_char_1 = 8,
    PP_H_PART_char = 9,
    PP_H_DECL_sinf = 6,
    _1 = 60,
    prprprprprprprprprprprprprprpr_1 = 50,
    prprprprprprprprprprprprprprprp_1 = 52,
    prprprprprprprprprprprprprprprpr_1 = 54,
};
#define PP_H_CAT(a, b) PP_GLUE2(a, b)
// One less, as many and one more than the 32 operands that a plan's `##` can have, with the _1 of PP_H_CAT.
#define PP_H_30(x, y) \
    PP_H_CAT(x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y, _1)
#define PP_H_31(x, y) \
    PP_H_CAT(x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x, _1)
#define PP_H_32(x, y) \
    PP_H_CAT(x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y##x##y, _1)
#define pqpqpqpqpqpqpqpqpqpqpqpqpqpqpq pp_h_value
#define pqpqpqpqpqpqpqpqpqpqpqpqpqpqpqp pp_h_value
#define pqpqpqpqpqpqpqpqpqpqpqpqpqpqpqpq pp_h_value
// Nothing is left of any operand, or one.
#define PP_H_NONE(x, y) (3 PP_H_KEEP(x##y))
#define PP_H_NONE_NESTED(x, y) (4 PP_H_KEEP(PP_H_CAT(x##y, y##x) PP_H_CAT(x##x, PP_H_CAT(y##y, x##y))))
#define PP_H_KEEP(x) x
#define PP_H_SECOND(a, b, ...) b
#define PP_H_PROBE(x) PP_H_SECOND(x 1, 0)
#define PP_H_COMMA_int ,
#define PP_H_HAS_COMMA(x) PP_H_PROBE(PP_H_COMMA_##x)
#define PP_H_SEQ_int 1)(
#define PP_H_ONE(_) PP_H_TWO
#define PP_H_TWO(_) PP_H_THREE
#define PP_H_P_PP_H_TWO 12
#define PP_H_P_PP_H_THREE 13
#define PP_H_COUNT(seq) PP_H_CAT(PP_H_P_, PP_H_ONE seq)
#define PP_H_COUNT_OF(x) PP_H_COUNT((PP_H_SEQ_##x))
#define PP_H_NAME_int pp_h_value
#define PP_H_FIELD(x) PP_H_CAT(PP_H_NAME_##x, _1)
#define PP_H_OPS_int (3, 4)
#define PP_H_SUB(a, b) ((a) - (b))
#define PP_H_SUB_int(a, b) ((a) * (b))
#define PP_H_CALL(f, args) f args
#define PP_H_USE(x) PP_H_CALL(PP_H_SUB, PP_H_OPS_##x)
#define PP_H_USE_BOTH(x) PP_H_CALL(PP_H_SUB_##x, PP_H_OPS_##x)
#define PP_H_USE_ARGS(x, args) PP_H_CALL(PP_H_SUB_##x, args)
#define PP_H_APPLY(x, args) PP_H_SUB_##x args
// glibc's math.h: the paste is the second operand of another one.
#define PP_H_DECL_sin 5
#define PP_H_DECL_cosq 9
#define PP_H_sinq PP_H_cosq
#define PP_H_DECL(name) PP_H_CAT(PP_H_DECL_, name)
#define PP_H_VEC(name, suffix) PP_H_DECL(PP_H_CAT(name, suffix))
#define PP_H_DECL_PP_H_cosq 10
#define PP_H_BOTH(x, y) PP_H_CAT(PP_H_LEFT_##x, PP_H_RIGHT_##y)
#define PP_H_LEFT_1 pp_h_
#define PP_H_RIGHT_2 value
#define PP_H_LEFT_3 pp_h_value
#define PP_H_RIGHT_4 _1
#define PP_H_THREE(a, b) PP_H_CAT(PP_H_CAT(PP_H_WHOLE_, PP_H_CAT(a, b)), _1)
#define PP_H_WHOLE_xy pp_h_value
#define PP_H_PLAIN pp_h_value
#define PP_H_ALONE(x, y) PP_H_CAT(x##y, _1)
#define PP_H_SUFFIXED(x) PP_H_CAT(x##_t, _1)
#define pp_h_x_t pp_h_value
#define PP_H_FN_int 10 - PP_H_SUB
#define PP_H_CALLED(x) PP_H_FN_##x(9, 4)
// The same through a macro whose plan is there already, which is put into this one's.
#define PP_H_HAS_AGAIN(x) PP_H_PROBE(PP_H_COMMA_##x)
#define PP_H_FIELD_AGAIN(x) PP_H_FIELD(x)
#define PP_H_PART_int 3, 4
#define PP_H_PICK(a, ...) (a)
#define PP_H_MID(a) PP_H_PICK(a)
#define PP_H_PART(x) PP_H_MID(PP_H_PART_##x)
#define PP_H_PART_AGAIN(x) (PP_H_PART(x) + 5)
// An empty parameter beside other tokens leaves them to the paste.
#define PP_H_PREFIXED(p) PP_H_CAT(pp_h_, p value)
// A name behind that of a function-like macro, on the next line, leads to a __LINE__ for the first time.
#define PP_H_NO_CALL(x) x
#define PP_H_PLACED = PP_H_PLACE
#define PP_H_PLACE __LINE__

enum
{
    PP_H_NO_CALL
    PP_H_PLACED,
    PP_H_PLACE_BEHIND = __LINE__,
};

const int pp_handed[] = {
    PP_H_HAS_COMMA(int),
    PP_H_HAS_COMMA(char),
    PP_H_HAS_COMMA(later),
    PP_H_COUNT_OF(int),
    PP_H_COUNT_OF(char),
    PP_H_FIELD(int),
    PP_H_FIELD(char),
    PP_H_USE(int),
    PP_H_USE_BOTH(int),
    PP_H_USE_ARGS(int, (5, 6)),
    PP_H_APPLY(int, (7, 8)),
    PP_H_VEC(sin, ),
    PP_H_VEC(sin, f),
    PP_H_VEC(PP_H_sin, q),
    PP_H_BOTH(1, 2),
    PP_H_BOTH(3, 4),
    PP_H_THREE(x, y),
    PP_H_ALONE(PP_H_PLAIN, ),
    PP_H_SUFFIXED(pp_h_x),
    PP_H_CALLED(int),
    PP_H_PROBE(5),
    PP_H_HAS_AGAIN(int),
    PP_H_FIELD_AGAIN(int),
    PP_H_PART(int),
    PP_H_PART_AGAIN(int),
    PP_H_PART_AGAIN(char),
    PP_H_PREFIXED(),
    PP_H_30(p, q),
    PP_H_30(p, r),
    PP_H_30(, ),
    PP_H_31(p, q),
    PP_H_31(p, r),
    PP_H_31(, ),
    PP_H_32(p, q),
    PP_H_32(p, r),
    PP_H_32(, ),
    PP_H_NONE(, ),
    PP_H_NONE(, +1),
    PP_H_NONE_NESTED(, ),
#define PP_H_COMMA_later ,
    PP_H_HAS_COMMA(later),
#undef PP_H_COMMA_int
    PP_H_HAS_COMMA(int),
    PP_H_PLACE_BEHIND - PP_H_NO_CALL,
};
const unsigned pp_handed_count = sizeof(pp_handed) / sizeof(pp_handed[0]);

// A plan that ends at the pasted name has taken its __COUNTER__ and made its strings already. The call that replaces it does so again.
#define PP_H_NUMBERED(n, x) (n + PP_H_CAT(PP_H_NAME_##x, _1) - n)
#define PP_H_SPELLED(n, x) ((int)sizeof(#n #x PP_STR1(n)) * 100 + PP_H_CAT(PP_H_NAME_##x, _1))

int pp_counted_paste(void)
{
    int before = __COUNTER__;
    PP_H_CAT(int pp_h_counted, __COUNTER__) = 0; // beside an operand of several tokens
    int pp_h_counted_value = PP_H_NUMBERED(__COUNTER__, int) + PP_H_NUMBERED(__COUNTER__, char) + PP_H_SPELLED(__COUNTER__, int);
    return (__COUNTER__ - before) * 10000 + pp_h_counted_value;
}

// 21. The other ways in which a call written out in a plan can be another call than the one of the rescan (#6207).
enum
{
    PP_R_TAKE = 21,
};
#define PP_R_PAIR 1, +5
#define PP_R_REST(a, ...) (0 __VA_ARGS__)
#define PP_R_WRAP(p) PP_R_REST(p)
#define PP_R_SPLIT 3) + (4
#define PP_R_DOUBLE(p) (p * 2)
#define PP_R_HAND(p) PP_R_DOUBLE(p)
#define PP_R_FIXED() PP_R_DOUBLE(PP_R_SPLIT)
#define PP_R_OPEN (1 +
#define PP_R_CLOSED(p) PP_R_DOUBLE(p 2))
// The same `3) + (4` from each kind of macro, before it has a plan of its own and with one.
#define PP_R_FRESH 3) + (4
#define PP_R_FRESH_FIXED() PP_R_DOUBLE(PP_R_FRESH)
#define PP_R_SPLITS() 3) + (4
#define PP_R_CALL_FIXED() PP_R_DOUBLE(PP_R_SPLITS())
#define PP_R_CALL_AGAIN() PP_R_DOUBLE(PP_R_SPLITS())
#define PP_R_LEFT (
#define PP_R_RIGHT )
#define PP_R_TOKEN_FIXED() PP_R_DOUBLE(3 PP_R_RIGHT + PP_R_LEFT 4)
#define PP_R_ID(x) x
#define PP_R_FOO 1
#define PP_R_ALIAS PP_STR1
#define PP_R_ALIASED() PP_R_ALIAS(PP_R_FOO)
#define PP_R_FIRST(a, ...) a
#define PP_R_PICK() PP_R_FIRST
#define PP_R_PICKED() PP_R_PICK()(PP_R_PAIR, 9)
#define PP_R_ALL(...) (__VA_ARGS__)
#define PP_R_GOT_1(a, b) ((a) * 10 + (b))
#define PP_R_GET(p) PP_R_GOT_##p
#define PP_R_ARGS (6, 7)
#define PP_R_LATE(x) PP_H_SUB PP_H_OPS_##x
#define PP_R_BEFORE(f, x) f PP_H_OPS_##x
#define PP_R_GIVE() PP_R_TAKE
#define PP_R_TAKE(p) (p + PP_R_GIVE())
#define PP_R_OUT(p) PP_R_GIVE()(p)
// In an argument the next macro may bring the parenthesis for the name that one leaves.
#define PP_R_LEAVES(x) PP_H_SUB
#define PP_R_CALLS PP_R_ID(PP_H_SUB)
#define PP_R_LEAVES_TOO PP_H_SUB

const int pp_rescanned[] = {
    PP_R_WRAP(PP_R_PAIR),
    PP_R_HAND(PP_R_SPLIT),
    PP_R_FIXED(),
    PP_R_CLOSED(PP_R_OPEN),
    PP_R_FRESH_FIXED(),
    PP_R_CALL_FIXED(),
    (PP_R_SPLITS()),
    PP_R_CALL_AGAIN(),
    PP_R_TOKEN_FIXED(),
    sizeof(PP_R_ALIASED()),
    PP_R_PICKED(),
    PP_R_ALL(PP_R_GET(1) PP_R_ARGS),
    PP_R_ID(PP_R_LATE(int)),
    PP_R_OUT(2),
    PP_R_ID(PP_R_LEAVES(1) PP_R_ARGS),
    PP_R_ID(PP_R_CALLS PP_R_ARGS),
    PP_R_ID(PP_R_LEAVES_TOO PP_R_ARGS),
    PP_R_ID(PP_R_ID(PP_R_CALLS) PP_R_ARGS),
};
const unsigned pp_rescanned_count = sizeof(pp_rescanned) / sizeof(pp_rescanned[0]);

// The macros around a paste stay hidden in what the pasted name stands for.
static int PP_R_LOOP_1(int a)
{
    return a + 40;
}
#define PP_R_OBJ_1 PP_R_LOOP_1(1) + 1
#define PP_R_LOOP_1(a) PP_R_OBJ_##a
#define PP_R_START(x) PP_R_LOOP_1(x)

// The second plan would take over the first one's, whose hidden names aren't in its tokens.
#define PP_R_STARTS(...) PP_R_START(__VA_ARGS__)
#define PP_R_STARTED(x) (PP_R_START(x) + 100)

int pp_hidden_paste(int v)
{
    return PP_R_START(1) + PP_R_STARTS(1) + PP_R_STARTED(1) + v;
}

// Only here, where the file ends, does an argument that is a function-like macro's name alone stay in the plan: before, a `(`
// could follow it.
int pp_name_before_paste(int v)
{
    return PP_R_ID(PP_R_BEFORE(PP_H_SUB, int)) * v;
}

// `##` beside `#x` stringization (#6213): wide/UTF string prefixes, chained `u ## 8 ## #x`,
// indirect paste, empty argument, variadic `#__VA_ARGS__`, concatenation, and compound literal.
#define PP_W_STR(x) L ## #x
#define PP_U8_STR(x) u8 ## #x
#define PP_U16_STR(x) u ## #x
#define PP_U32_STR(x) U ## #x
#define PP_U8_CHAIN(x) u ## 8 ## #x
#define PP_STR1(x) #x
#define PP_PASTE1(a, b) a ## b
#define PP_PASTE2(a, b) PP_PASTE1(a, b)
#define PP_W_VAR(...) L ## #__VA_ARGS__

int pp_paste_str_prefix(void)
{
    const __WCHAR_TYPE__ w[] = PP_W_STR(abc);
    const char u8s[] = PP_U8_STR(hi);
    const unsigned short u16s[] = PP_U16_STR(xy);
    const unsigned int u32s[] = PP_U32_STR(z);
    const char u8c[] = PP_U8_CHAIN(ok);
    const __WCHAR_TYPE__ ind[] = PP_PASTE2(L, PP_STR1(ind));
    const __WCHAR_TYPE__ emp[] = PP_W_STR();
    const __WCHAR_TYPE__ cat[] = PP_W_STR(ab) PP_W_STR(cd);
    const __WCHAR_TYPE__ var[] = PP_W_VAR(1, 2);
    const __WCHAR_TYPE__* cl = (const __WCHAR_TYPE__[]){ PP_W_STR(cl) };
    int sum = (int)(sizeof(w) / sizeof(w[0])) * 1000 + (int)w[0] + (int)w[1] + (int)w[2];
    sum += (int)sizeof(u8s) * 10 + (int)u8s[0] + (int)u8s[1];
    sum += (int)(sizeof(u16s) / sizeof(u16s[0])) * 10 + (int)u16s[0] + (int)u16s[1];
    sum += (int)(sizeof(u32s) / sizeof(u32s[0])) * 10 + (int)u32s[0];
    sum += (int)sizeof(u8c) * 10 + (int)u8c[0] + (int)u8c[1];
    sum += (int)(sizeof(ind) / sizeof(ind[0])) * 10 + (int)ind[0];
    sum += (int)(sizeof(emp) / sizeof(emp[0])) * 10 + (int)emp[0];
    sum += (int)(sizeof(cat) / sizeof(cat[0])) * 10 + (int)cat[0] + (int)cat[2];
    sum += (int)(sizeof(var) / sizeof(var[0])) * 10 + (int)var[0];
    sum += (int)cl[0] + (int)cl[1];
    return sum;
}
