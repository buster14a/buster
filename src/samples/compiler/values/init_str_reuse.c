// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Static-initializer string-literal storage reuse (#6591): verifies macro expansion, boundary sizes
// (0, 1, 62, 63, 64, 65, 1023, 1024), embedded NULs, wide literals (u/U/L/u8) and alignment,
// pointer arithmetic and relocations, flat-struct rows and 2-field string sub-structs, named-array
// identity, unselected-expression and dead-code rollback, static locals, and >8 distinct literals.
// init_str_reuse_main.c prints every value and checks all invariants against clang.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SR_STR(x) #x
#define SR_XSTR(x) SR_STR(x)
#define SR_PA "hello_"
#define SR_PB "world"
#define SR_PAB "hello_world"
#define SR_62 "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcd"
#define SR_63 "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcde"
#define SR_64 "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define SR_65 "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdefG"
#define SR_16 "0123456789abcdef"
#define SR_64X SR_16 SR_16 SR_16 SR_16
#define SR_256X SR_64X SR_64X SR_64X SR_64X
#define SR_1023 SR_256X SR_256X SR_256X SR_64X SR_64X SR_64X SR_16 SR_16 SR_16 "0123456789abcde"
#define SR_1024 SR_256X SR_256X SR_256X SR_256X
#define SR_WIDE_L L"wide_macro_\x7f\u00e9"
#define SR_WIDE_U U"wide_macro_\x7f\u00e9"
#define SR_WIDE_U16 u"wide_u16_\u00e9"

typedef const char* SrCStr;

struct SrSlice
{
    const char* ptr;
    size_t len;
};

struct SrRow
{
    const char* name;
    struct SrSlice slice;
    int tag;
};

struct SrNamedHolder
{
    char buf[16];
    const char* ptr;
};

// 1. Named arrays must keep distinct storage from each other and from string literals.
static const char sr_named_a[] = "distinct_payload";
static const char sr_named_b[] = "distinct_payload";
static const char* sr_lit_same = "distinct_payload";
static const struct SrNamedHolder sr_holder = { "distinct_payload", "distinct_payload" };
static const char* sr_comp_lit = (const char[]){ "distinct_payload" };

// 2. Boundary sizes (0, 1, 62, 63, 64, 65, 1023, 1024) and macro/concatenation/escape forms.
static const char* sr_bounds[] = {
    "",
    "" "",
    u8"",
    "a",
    "\x61",
    SR_62,
    SR_62 "",
    SR_63,
    (SrCStr)SR_63,
    SR_64,
    SR_64 "",
    SR_65,
    SR_1023,
    SR_1023,
    SR_1024,
    SR_1024,
    SR_PA SR_PB,
    SR_PAB,
    SR_XSTR(hello_world),
    SR_STR(hello_world),
};

// 3. Embedded NUL discrimination: same prefix before NUL, different tails/lengths.
static const char* sr_nuls[] = {
    "a\0b",
    "a\0c",
    "a\0",
    "a",
    "a\0b",
    "a\0c",
    "\0\0\0",
    "\0\0",
    "\0",
};

// 4. Flat-struct pointer fields and 2-field { ptr, len } sub-structs (fast burst path).
static const struct SrRow sr_rows[] = {
    { "row_alpha", { "slice_one", sizeof("slice_one") - 1 }, 1 },
    { "row_alpha", { "slice_one", sizeof("slice_one") - 1 }, 2 },
    { SR_63, { SR_63, sizeof(SR_63) - 1 }, 3 },
    { SR_63, { SR_63, sizeof(SR_63) - 1 }, 4 },
    { "", { "", 0 }, 5 },
    { "", { "", 0 }, 6 },
    { "row_beta", { "slice_two", 9 }, 7 },
    { "row_beta", { "slice_two", 9 }, 8 },
};

// 5. Wide literals (u / U / L), alignment, embedded NULs, signedness, and pointer arithmetic.
static const uint16_t* sr_u16[] = {
    u"",
    u"",
    u"a\0b",
    u"a\0c",
    u"a\0b",
    SR_WIDE_U16,
    u"wide_u16_" "\u00e9",
    u"hello" + 2,
};

static const uint32_t* sr_u32[] = {
    U"",
    U"",
    U"a\0b",
    U"a\0c",
    U"a\0b",
    SR_WIDE_U,
    U"wide_macro_" "\x7f\u00e9",
    U"hello" + 3,
};

static const int* sr_wchar[] = {
    L"",
    L"",
    L"a\0b",
    L"a\0c",
    L"a\0b",
    SR_WIDE_L,
    L"wide_macro_" "\x7f\u00e9",
    L"hello" + 1,
};

// Narrow string whose bytes match u"A" ('A', 0, 0, 0) must still preserve narrow vs wide semantics.
static const char* sr_narrow_a00 = "A\0\0";
static const uint16_t* sr_wide_a = u"A";

// Signedness of L vs U elements in constant expressions must stay distinct even if bytes match.
static const int sr_sign_l = (L"\x80000000"[0] < 0);
static const int sr_sign_u = (U"\x80000000"[0] > 0);
static const int* sr_high_l = L"\x80000000";
static const uint32_t* sr_high_u = U"\x80000000";

// 6. Pointer arithmetic, &literal, and relocations.
static const char* sr_off0 = "reloc_target";
static const char* sr_off2 = "reloc_target" + 2;
static const char* sr_off5 = &"reloc_target"[5];
static const char (*sr_arr_ptr)[13] = &"reloc_target";

// 7. Rollback of unselected / folded-to-int expressions before and after live literals.
static const int sr_rb_ch1 = "rollback_only"[3];
static const char* sr_rb_after = "rollback_only";
static const char* sr_rb_live1 = "live_then_fold";
static const int sr_rb_ch2 = "live_then_fold"[5];
static const char* sr_rb_live2 = "live_then_fold";
static const int sr_rb_tern_int = 0 ? "tern_dropped"[2] : 77;
static const char* sr_rb_tern_after = "tern_dropped";
static const char* sr_rb_tern_sel1 = 0 ? "tern_arm_a" : "tern_arm_b";
static const char* sr_rb_tern_sel2 = 1 ? "tern_arm_b" : "tern_arm_a";

// 8. > 8 distinct literals to force promotion from the 8-entry inline cache to the 64-way ZMM hash table.
static const char* sr_many[] = {
    "k00", "k01", "k02", "k03", "k04", "k05", "k06", "k07",
    "k08", "k09", "k10", "k11", "k12", "k13", "k14", "k15",
    "k16", "k17", "k18", "k19",
    "k00", "k07", "k08", "k15", "k19",
};

static char sr_exp_distinct[] = "distinct_payload";
static char sr_exp_loc1[] = "local_only_1";

int sr_check_named_identity(void)
{
    const void* volatile pa = sr_named_a;
    const void* volatile pb = sr_named_b;
    const void* volatile pl = sr_lit_same;
    const void* volatile phb = sr_holder.buf;
    const void* volatile php = sr_holder.ptr;
    const void* volatile pcl = sr_comp_lit;
    int ok = 1;
    ok = ok && (pa != pb);
    ok = ok && (pa != pl);
    ok = ok && (pb != pl);
    ok = ok && (phb != php);
    ok = ok && (phb != pa);
    ok = ok && (pcl != pa);
    ok = ok && (memcmp(sr_named_a, sr_exp_distinct, 17) == 0);
    ok = ok && (memcmp(sr_named_b, sr_exp_distinct, 17) == 0);
    ok = ok && (memcmp(sr_lit_same, sr_exp_distinct, 17) == 0);
    ok = ok && (memcmp(sr_holder.buf, sr_exp_distinct, 16) == 0);
    ok = ok && (memcmp(sr_holder.ptr, sr_exp_distinct, 17) == 0);
    ok = ok && (memcmp(sr_comp_lit, sr_exp_distinct, 17) == 0);
    return ok;
}

int sr_check_bounds(void)
{
    int ok = 1;
    ok = ok && (sr_bounds[0][0] == '\0' && sr_bounds[1][0] == '\0' && sr_bounds[2][0] == '\0');
    ok = ok && (strcmp(sr_bounds[3], "a") == 0 && strcmp(sr_bounds[4], "a") == 0);
    ok = ok && (strlen(sr_bounds[5]) == 62 && strcmp(sr_bounds[5], sr_bounds[6]) == 0);
    ok = ok && (strlen(sr_bounds[7]) == 63 && strcmp(sr_bounds[7], sr_bounds[8]) == 0);
    ok = ok && (strlen(sr_bounds[9]) == 64 && strcmp(sr_bounds[9], sr_bounds[10]) == 0);
    ok = ok && (strlen(sr_bounds[11]) == 65 && sr_bounds[11][64] == 'G');
    ok = ok && (strlen(sr_bounds[12]) == 1023 && memcmp(sr_bounds[12], sr_bounds[13], 1024) == 0);
    ok = ok && (strlen(sr_bounds[14]) == 1024 && memcmp(sr_bounds[14], sr_bounds[15], 1025) == 0);
    ok = ok && (strcmp(sr_bounds[16], "hello_world") == 0);
    ok = ok && (strcmp(sr_bounds[17], "hello_world") == 0);
    ok = ok && (strcmp(sr_bounds[18], "hello_world") == 0);
    ok = ok && (strcmp(sr_bounds[19], "hello_world") == 0);
    return ok;
}

int sr_check_nuls_and_rows(void)
{
    int ok = 1;
    ok = ok && (memcmp(sr_nuls[0], "a\0b", 4) == 0);
    ok = ok && (memcmp(sr_nuls[1], "a\0c", 4) == 0);
    ok = ok && (memcmp(sr_nuls[2], "a\0", 3) == 0);
    ok = ok && (memcmp(sr_nuls[3], "a", 2) == 0);
    ok = ok && (memcmp(sr_nuls[4], "a\0b", 4) == 0);
    ok = ok && (memcmp(sr_nuls[5], "a\0c", 4) == 0);
    ok = ok && (sr_nuls[0][2] == 'b' && sr_nuls[1][2] == 'c');
    ok = ok && (memcmp(sr_nuls[6], "\0\0\0", 4) == 0);
    ok = ok && (memcmp(sr_nuls[7], "\0\0", 3) == 0);
    ok = ok && (memcmp(sr_nuls[8], "\0", 2) == 0);

    ok = ok && (strcmp(sr_rows[0].name, "row_alpha") == 0 && strcmp(sr_rows[1].name, "row_alpha") == 0);
    ok = ok && (strcmp(sr_rows[0].slice.ptr, "slice_one") == 0 && sr_rows[0].slice.len == 9);
    ok = ok && (strcmp(sr_rows[1].slice.ptr, "slice_one") == 0 && sr_rows[1].slice.len == 9);
    ok = ok && (strlen(sr_rows[2].name) == 63 && strcmp(sr_rows[2].name, sr_rows[3].name) == 0);
    ok = ok && (sr_rows[2].slice.len == 63 && strcmp(sr_rows[2].slice.ptr, sr_rows[3].slice.ptr) == 0);
    ok = ok && (sr_rows[4].name[0] == '\0' && sr_rows[5].name[0] == '\0' && sr_rows[4].slice.len == 0);
    ok = ok && (strcmp(sr_rows[6].name, "row_beta") == 0 && strcmp(sr_rows[7].name, "row_beta") == 0);
    ok = ok && (sr_rows[0].tag == 1 && sr_rows[7].tag == 8);
    return ok;
}

int sr_check_wide(void)
{
    int ok = 1;
    for (unsigned i = 0; i < sizeof(sr_u16) / sizeof(sr_u16[0]); i += 1)
    {
        ok = ok && (((uintptr_t)sr_u16[i] & 1u) == 0u);
    }
    for (unsigned i = 0; i < sizeof(sr_u32) / sizeof(sr_u32[0]); i += 1)
    {
        ok = ok && (((uintptr_t)sr_u32[i] & 3u) == 0u);
    }
    for (unsigned i = 0; i < sizeof(sr_wchar) / sizeof(sr_wchar[0]); i += 1)
    {
        ok = ok && (((uintptr_t)sr_wchar[i] & 3u) == 0u);
    }
    ok = ok && (sr_u16[0][0] == 0 && sr_u16[1][0] == 0);
    ok = ok && (sr_u16[2][0] == 'a' && sr_u16[2][1] == 0 && sr_u16[2][2] == 'b' && sr_u16[2][3] == 0);
    ok = ok && (sr_u16[3][0] == 'a' && sr_u16[3][1] == 0 && sr_u16[3][2] == 'c' && sr_u16[3][3] == 0);
    ok = ok && (sr_u16[4][2] == 'b' && sr_u16[5][9] == 0x00e9u && sr_u16[6][9] == 0x00e9u);
    ok = ok && (sr_u16[7][0] == 'l' && sr_u16[7][1] == 'l' && sr_u16[7][2] == 'o' && sr_u16[7][3] == 0);

    ok = ok && (sr_u32[0][0] == 0 && sr_u32[1][0] == 0);
    ok = ok && (sr_u32[2][0] == 'a' && sr_u32[2][1] == 0 && sr_u32[2][2] == 'b' && sr_u32[2][3] == 0);
    ok = ok && (sr_u32[3][2] == 'c' && sr_u32[4][2] == 'b');
    ok = ok && (sr_u32[5][11] == 0x7fu && sr_u32[5][12] == 0x00e9u && sr_u32[6][12] == 0x00e9u);
    ok = ok && (sr_u32[7][0] == 'l' && sr_u32[7][1] == 'o' && sr_u32[7][2] == 0);

    ok = ok && (sr_wchar[0][0] == 0 && sr_wchar[1][0] == 0);
    ok = ok && (sr_wchar[2][0] == 'a' && sr_wchar[2][1] == 0 && sr_wchar[2][2] == 'b' && sr_wchar[2][3] == 0);
    ok = ok && (sr_wchar[3][2] == 'c' && sr_wchar[4][2] == 'b');
    ok = ok && (sr_wchar[5][11] == 0x7f && sr_wchar[5][12] == 0x00e9 && sr_wchar[6][12] == 0x00e9);
    ok = ok && (sr_wchar[7][0] == 'e' && sr_wchar[7][3] == 'o' && sr_wchar[7][4] == 0);

    ok = ok && (sr_narrow_a00[0] == 'A' && sr_narrow_a00[1] == 0 && sr_narrow_a00[2] == 0 && sr_narrow_a00[3] == 0);
    ok = ok && (sr_wide_a[0] == 'A' && sr_wide_a[1] == 0 && (((uintptr_t)sr_wide_a & 1u) == 0u));
    ok = ok && (sr_sign_l == 1 && sr_sign_u == 1);
    ok = ok && ((uint32_t)sr_high_l[0] == 0x80000000u && sr_high_u[0] == 0x80000000u);
    return ok;
}

int sr_check_relocs_rollback_and_locals(void)
{
    int ok = 1;
    ok = ok && (strcmp(sr_off0, "reloc_target") == 0);
    ok = ok && (strcmp(sr_off2, "loc_target") == 0);
    ok = ok && (strcmp(sr_off5, "_target") == 0);
    ok = ok && (strcmp(*sr_arr_ptr, "reloc_target") == 0);

    ok = ok && (sr_rb_ch1 == 'l' && strcmp(sr_rb_after, "rollback_only") == 0);
    ok = ok && (sr_rb_ch2 == 't' && strcmp(sr_rb_live1, "live_then_fold") == 0 && strcmp(sr_rb_live2, "live_then_fold") == 0);
    ok = ok && (sr_rb_tern_int == 77 && strcmp(sr_rb_tern_after, "tern_dropped") == 0);
    ok = ok && (strcmp(sr_rb_tern_sel1, "tern_arm_b") == 0 && strcmp(sr_rb_tern_sel2, "tern_arm_b") == 0);

    ok = ok && (strcmp(sr_many[0], "k00") == 0 && strcmp(sr_many[20], "k00") == 0);
    ok = ok && (strcmp(sr_many[7], "k07") == 0 && strcmp(sr_many[21], "k07") == 0);
    ok = ok && (strcmp(sr_many[8], "k08") == 0 && strcmp(sr_many[22], "k08") == 0);
    ok = ok && (strcmp(sr_many[15], "k15") == 0 && strcmp(sr_many[23], "k15") == 0);
    ok = ok && (strcmp(sr_many[19], "k19") == 0 && strcmp(sr_many[24], "k19") == 0);

    if (0)
    {
        static const char* dead_str = "dead_branch_literal";
        ok = ok && (dead_str[0] == 'd');
    }
    static const char* live_after_dead = "dead_branch_literal";
    ok = ok && (strcmp(live_after_dead, "dead_branch_literal") == 0);

    // Function-scope static locals reusing both file-scope and local-only literals (tests B1 min_off scoping too).
    static const char* loc_tbl[] = {
        SR_PAB,
        SR_PA SR_PB,
        "local_only_1",
        "local_only_1",
        "a\0b",
        "a\0c",
        SR_63,
        SR_63,
    };
    static const uint16_t* loc_w16[] = { SR_WIDE_U16, SR_WIDE_U16, u"local_w16", u"local_w16" };
    static const char loc_arr1[] = "local_only_1";
    static const char loc_arr2[] = "local_only_1";

    ok = ok && (strcmp(loc_tbl[0], "hello_world") == 0 && strcmp(loc_tbl[1], "hello_world") == 0);
    ok = ok && (strcmp(loc_tbl[2], sr_exp_loc1) == 0 && strcmp(loc_tbl[3], sr_exp_loc1) == 0);
    ok = ok && (memcmp(loc_tbl[4], "a\0b", 4) == 0 && memcmp(loc_tbl[5], "a\0c", 4) == 0);
    ok = ok && (strlen(loc_tbl[6]) == 63 && strcmp(loc_tbl[6], loc_tbl[7]) == 0);
    ok = ok && (loc_w16[0][9] == 0x00e9u && loc_w16[1][9] == 0x00e9u && loc_w16[2][0] == 'l' && loc_w16[3][8] == '6');
    ok = ok && (((uintptr_t)loc_w16[0] & 1u) == 0u && ((uintptr_t)loc_w16[2] & 1u) == 0u);
    const void* volatile la1 = loc_arr1;
    const void* volatile la2 = loc_arr2;
    const void* volatile lt2 = loc_tbl[2];
    ok = ok && (la1 != la2 && la1 != lt2 && la2 != lt2);
    return ok;
}

// 9. #6657 (C2) integration: temporary constant-local image minimum offset, materialization of an image
// containing an identical earlier pooled literal, and C2 .rodata rollbacks while the pool is active.
static const char* sr_c2_early_lit = "c2_shared_early_literal";
static const char* sr_c2_early_big = SR_1023;
static const int sr_c2_drop_str_ch = "c2_drop_str_only"[3];
static const char* sr_c2_over_str = "c2_overwrite_str_slot";
static const char* sr_c2_live_after_str = "c2_drop_str_only";
static const int sr_c2_drop_clit_ch = ((const char* const[]){ "c2_drop_clit_only" })[0][3];
static const char* sr_c2_over_clit = "c2_overwrite_clit_slot";
static const char* sr_c2_live_after_clit = "c2_drop_clit_only";

int sr_check_c2_images_and_rollbacks(void)
{
    int ok = 1;
    // File-scope literal already in active pool, followed by the same literal inside a const-local image,
    // repeated inside that image, and materialized into static storage.
    const char* const img_p = "c2_shared_early_literal";
    const char* const img_big = SR_1023;
    const struct
    {
        const char* a;
        const char* b;
        const char* c;
    } img_st = { "c2_shared_early_literal", "c2_shared_early_literal", SR_1023 };
    static const int img_ch0 = img_p[3];
    static const int img_ch1 = img_big[1022];
    static const int img_ch2 = img_st.b[10];
    static const char* mat_p = img_p;
    static const char* mat_big = img_big;
    static const char* mat_a = img_st.a;
    static const char* mat_b = img_st.b;
    static const char* mat_c = img_st.c;

    // Temporary image whose string is only folded to an integer (rewound by wf_ce_evaluate_local_cold),
    // followed by an overwrite literal and then a live use of the rolled-back literal.
    const char* const img_rb = "c2_img_rb_only";
    static const int img_rb_ch = img_rb[3];
    static const char* img_rb_over = "c2_overwrite_img_slot";
    static const char* img_rb_live = "c2_img_rb_only";

    // Dead-code rollback of a static local holding a literal while the pool is active, followed by overwrite + live use.
    if (0)
    {
        static const char* dead_c2 = "c2_dead_rb_only";
        ok = ok && (dead_c2[0] == 'c');
    }
    static const char* dead_c2_over = "c2_overwrite_dead_slot";
    static const char* dead_c2_live = "c2_dead_rb_only";

    ok = ok && (strcmp(sr_c2_early_lit, "c2_shared_early_literal") == 0);
    ok = ok && (strlen(sr_c2_early_big) == 1023 && sr_c2_early_big[1022] == 'e');
    ok = ok && (sr_c2_drop_str_ch == 'd' && strcmp(sr_c2_over_str, "c2_overwrite_str_slot") == 0);
    ok = ok && (strcmp(sr_c2_live_after_str, "c2_drop_str_only") == 0);
    ok = ok && (sr_c2_drop_clit_ch == 'd' && strcmp(sr_c2_over_clit, "c2_overwrite_clit_slot") == 0);
    ok = ok && (strcmp(sr_c2_live_after_clit, "c2_drop_clit_only") == 0);

    ok = ok && (img_ch0 == 's' && img_ch1 == 'e' && img_ch2 == 'e');
    ok = ok && (strcmp(mat_p, "c2_shared_early_literal") == 0);
    ok = ok && (strlen(mat_big) == 1023 && memcmp(mat_big, sr_c2_early_big, 1024) == 0);
    ok = ok && (strcmp(mat_a, "c2_shared_early_literal") == 0 && strcmp(mat_b, "c2_shared_early_literal") == 0);
    ok = ok && (strlen(mat_c) == 1023 && memcmp(mat_c, sr_c2_early_big, 1024) == 0);

    ok = ok && (img_rb_ch == 'i' && strcmp(img_rb_over, "c2_overwrite_img_slot") == 0);
    ok = ok && (strcmp(img_rb_live, "c2_img_rb_only") == 0);
    ok = ok && (strcmp(dead_c2_over, "c2_overwrite_dead_slot") == 0 && strcmp(dead_c2_live, "c2_dead_rb_only") == 0);
    return ok;
}
