// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Regression fixture for #5322: exercises wf_pp_intern_baked_zmm56 (25..56B token pastes ##,
// directive identifiers, include guards), T1L define/undef/redefine and __LINE__ eviction,
// within-batch repeat patterns (1-back, 4-back, 8-back, 12-back), and >56B identifiers.

#include "t1l_pp_guard.h"
#include "t1l_pp_guard.h"

#define T1L_CAT2(a, b) a##b
#define T1L_CAT(a, b) T1L_CAT2(a, b)

// 1. 40+ distinct 25..56B directive-interned macros spanning lengths 25..56 and #ifdef/#ifndef/#undef.
#define BUSTER_T1L_DIR_MACRO_L25A 11
#define BUSTER_T1L_DIR_MACRO_L26AB 12
#define BUSTER_T1L_DIR_MACRO_L27ABC 13
#define BUSTER_T1L_DIR_MACRO_L28ABCD 14
#define BUSTER_T1L_DIR_MACRO_L29ABCDE 15
#define BUSTER_T1L_DIR_MACRO_L30ABCDEF 16
#define BUSTER_T1L_DIR_MACRO_L31ABCDEFG 17
#define BUSTER_T1L_DIR_MACRO_L32ABCDEFGH 18
#define BUSTER_T1L_DIR_MACRO_L33ABCDEFGHI 19
#define BUSTER_T1L_DIR_MACRO_L34ABCDEFGHIJ 20
#define BUSTER_T1L_DIR_MACRO_L35ABCDEFGHIJK 21
#define BUSTER_T1L_DIR_MACRO_L36ABCDEFGHIJKL 22
#define BUSTER_T1L_DIR_MACRO_L37ABCDEFGHIJKLM 23
#define BUSTER_T1L_DIR_MACRO_L38ABCDEFGHIJKLMN 24
#define BUSTER_T1L_DIR_MACRO_L39ABCDEFGHIJKLMNO 25
#define BUSTER_T1L_DIR_MACRO_L40ABCDEFGHIJKLMNOP 26
#define BUSTER_T1L_DIR_MACRO_L41ABCDEFGHIJKLMNOPQ 27
#define BUSTER_T1L_DIR_MACRO_L42ABCDEFGHIJKLMNOPQR 28
#define BUSTER_T1L_DIR_MACRO_L43ABCDEFGHIJKLMNOPQRS 29
#define BUSTER_T1L_DIR_MACRO_L44ABCDEFGHIJKLMNOPQRST 30
#define BUSTER_T1L_DIR_MACRO_L45ABCDEFGHIJKLMNOPQRSTU 31
#define BUSTER_T1L_DIR_MACRO_L46ABCDEFGHIJKLMNOPQRSTUV 32
#define BUSTER_T1L_DIR_MACRO_L47ABCDEFGHIJKLMNOPQRSTUVW 33
#define BUSTER_T1L_DIR_MACRO_L48ABCDEFGHIJKLMNOPQRSTUVWX 34
#define BUSTER_T1L_DIR_MACRO_L49ABCDEFGHIJKLMNOPQRSTUVWXY 35
#define BUSTER_T1L_DIR_MACRO_L50ABCDEFGHIJKLMNOPQRSTUVWXYZ 36
#define BUSTER_T1L_DIR_MACRO_L51ABCDEFGHIJKLMNOPQRSTUVWXYZ0 37
#define BUSTER_T1L_DIR_MACRO_L52ABCDEFGHIJKLMNOPQRSTUVWXYZ01 38
#define BUSTER_T1L_DIR_MACRO_L53ABCDEFGHIJKLMNOPQRSTUVWXYZ012 39
#define BUSTER_T1L_DIR_MACRO_L54ABCDEFGHIJKLMNOPQRSTUVWXYZ0123 40
#define BUSTER_T1L_DIR_MACRO_L55ABCDEFGHIJKLMNOPQRSTUVWXYZ01234 41
#define BUSTER_T1L_DIR_MACRO_L56ABCDEFGHIJKLMNOPQRSTUVWXYZ012345 42

// Additional distinct 25..56B macros tested in #ifdef / #if defined(...) / #undef / redefine.
#define BUSTER_T1L_COND_CHECK_ALPHA_30B 101
#define BUSTER_T1L_COND_CHECK_BRAVO_30B 102
#define BUSTER_T1L_COND_CHECK_CHARLIE_32 103
#define BUSTER_T1L_COND_CHECK_DELTA_30B 104
#define BUSTER_T1L_COND_CHECK_ECHO_29BB 105
#define BUSTER_T1L_COND_CHECK_FOXTROT_32 106
#define BUSTER_T1L_COND_CHECK_GOLF_29BB 107
#define BUSTER_T1L_COND_CHECK_HOTEL_30B 108

int t1l_pp_directives(void)
{
    int s = 0;
#ifdef BUSTER_T1L_COND_CHECK_ALPHA_30B
    s += BUSTER_T1L_COND_CHECK_ALPHA_30B;
#endif
#if defined(BUSTER_T1L_COND_CHECK_BRAVO_30B) && defined(BUSTER_T1L_COND_CHECK_CHARLIE_32)
    s += BUSTER_T1L_COND_CHECK_BRAVO_30B + BUSTER_T1L_COND_CHECK_CHARLIE_32;
#endif
#ifndef BUSTER_T1L_UNDEFINED_LONG_SYMBOL_34B
    s += BUSTER_T1L_COND_CHECK_DELTA_30B;
#endif
#if defined(BUSTER_T1L_COND_CHECK_ECHO_29BB) && !defined(BUSTER_T1L_ABSENT_LONG_IDENT_31B)
    s += BUSTER_T1L_COND_CHECK_ECHO_29BB + BUSTER_T1L_COND_CHECK_FOXTROT_32;
#endif
    s += BUSTER_T1L_DIR_MACRO_L25A + BUSTER_T1L_DIR_MACRO_L26AB + BUSTER_T1L_DIR_MACRO_L27ABC +
         BUSTER_T1L_DIR_MACRO_L28ABCD + BUSTER_T1L_DIR_MACRO_L29ABCDE + BUSTER_T1L_DIR_MACRO_L30ABCDEF +
         BUSTER_T1L_DIR_MACRO_L31ABCDEFG + BUSTER_T1L_DIR_MACRO_L32ABCDEFGH + BUSTER_T1L_DIR_MACRO_L33ABCDEFGHI +
         BUSTER_T1L_DIR_MACRO_L34ABCDEFGHIJ + BUSTER_T1L_DIR_MACRO_L35ABCDEFGHIJK + BUSTER_T1L_DIR_MACRO_L36ABCDEFGHIJKL +
         BUSTER_T1L_DIR_MACRO_L37ABCDEFGHIJKLM + BUSTER_T1L_DIR_MACRO_L38ABCDEFGHIJKLMN + BUSTER_T1L_DIR_MACRO_L39ABCDEFGHIJKLMNO +
         BUSTER_T1L_DIR_MACRO_L40ABCDEFGHIJKLMNOP + BUSTER_T1L_DIR_MACRO_L41ABCDEFGHIJKLMNOPQ + BUSTER_T1L_DIR_MACRO_L42ABCDEFGHIJKLMNOPQR +
         BUSTER_T1L_DIR_MACRO_L43ABCDEFGHIJKLMNOPQRS + BUSTER_T1L_DIR_MACRO_L44ABCDEFGHIJKLMNOPQRST + BUSTER_T1L_DIR_MACRO_L45ABCDEFGHIJKLMNOPQRSTU +
         BUSTER_T1L_DIR_MACRO_L46ABCDEFGHIJKLMNOPQRSTUV + BUSTER_T1L_DIR_MACRO_L47ABCDEFGHIJKLMNOPQRSTUVW + BUSTER_T1L_DIR_MACRO_L48ABCDEFGHIJKLMNOPQRSTUVWX +
         BUSTER_T1L_DIR_MACRO_L49ABCDEFGHIJKLMNOPQRSTUVWXY + BUSTER_T1L_DIR_MACRO_L50ABCDEFGHIJKLMNOPQRSTUVWXYZ + BUSTER_T1L_DIR_MACRO_L51ABCDEFGHIJKLMNOPQRSTUVWXYZ0 +
         BUSTER_T1L_DIR_MACRO_L52ABCDEFGHIJKLMNOPQRSTUVWXYZ01 + BUSTER_T1L_DIR_MACRO_L53ABCDEFGHIJKLMNOPQRSTUVWXYZ012 + BUSTER_T1L_DIR_MACRO_L54ABCDEFGHIJKLMNOPQRSTUVWXYZ0123 +
         BUSTER_T1L_DIR_MACRO_L55ABCDEFGHIJKLMNOPQRSTUVWXYZ01234 + BUSTER_T1L_DIR_MACRO_L56ABCDEFGHIJKLMNOPQRSTUVWXYZ012345;
    s += buster_t1l_guarded_helper_func_34b(BUSTER_T1L_COND_CHECK_GOLF_29BB + BUSTER_T1L_COND_CHECK_HOTEL_30B);
    return s;
}

// 2. 64 distinct 25..56B token pastes (##) hitting wf_pp_intern_baked_zmm56 directly
//    (guaranteed to cover both halves of t1_long and repeat-hit after self-install!).
#define T1L_DECL_PASTE(pfx, sfx, val) int T1L_CAT(pfx, sfx) = (val)
#define T1L_READ_PASTE(pfx, sfx) (T1L_CAT(pfx, sfx) + T1L_CAT(pfx, sfx))

#define BUSTER_T1L_PASTED_MACRO_TARGET_33B 777

int t1l_pp_token_pastes(void)
{
    T1L_DECL_PASTE(buster_t1l_paste_var_00_, alpha_001, 1);
    T1L_DECL_PASTE(buster_t1l_paste_var_01_, bravo_002, 2);
    T1L_DECL_PASTE(buster_t1l_paste_var_02_, charlie_3, 3);
    T1L_DECL_PASTE(buster_t1l_paste_var_03_, delta_004, 4);
    T1L_DECL_PASTE(buster_t1l_paste_var_04_, echo_0005, 5);
    T1L_DECL_PASTE(buster_t1l_paste_var_05_, foxtrot_6, 6);
    T1L_DECL_PASTE(buster_t1l_paste_var_06_, golf_0007, 7);
    T1L_DECL_PASTE(buster_t1l_paste_var_07_, hotel_008, 8);
    T1L_DECL_PASTE(buster_t1l_paste_var_08_, india_009, 9);
    T1L_DECL_PASTE(buster_t1l_paste_var_09_, juliet_10, 10);
    T1L_DECL_PASTE(buster_t1l_paste_var_10_, kilo_0011, 11);
    T1L_DECL_PASTE(buster_t1l_paste_var_11_, lima_0012, 12);
    T1L_DECL_PASTE(buster_t1l_paste_var_12_, mike_0013, 13);
    T1L_DECL_PASTE(buster_t1l_paste_var_13_, novemb_14, 14);
    T1L_DECL_PASTE(buster_t1l_paste_var_14_, oscar_015, 15);
    T1L_DECL_PASTE(buster_t1l_paste_var_15_, papa_0016, 16);
    T1L_DECL_PASTE(buster_t1l_paste_long_16_, quebec_017_extra, 17);
    T1L_DECL_PASTE(buster_t1l_paste_long_17_, romeo_0018_extra, 18);
    T1L_DECL_PASTE(buster_t1l_paste_long_18_, sierra_019_extra, 19);
    T1L_DECL_PASTE(buster_t1l_paste_long_19_, tango_0020_extra, 20);
    T1L_DECL_PASTE(buster_t1l_paste_long_20_, uniform_21_extra, 21);
    T1L_DECL_PASTE(buster_t1l_paste_long_21_, victor_022_extra, 22);
    T1L_DECL_PASTE(buster_t1l_paste_long_22_, whiskey_23_extra, 23);
    T1L_DECL_PASTE(buster_t1l_paste_long_23_, xray_00024_extra, 24);
    T1L_DECL_PASTE(buster_t1l_paste_long_24_, yankee_025_extra, 25);
    T1L_DECL_PASTE(buster_t1l_paste_long_25_, zulu_00026_extra, 26);
    T1L_DECL_PASTE(buster_t1l_paste_long_26_, a01_000027_extra, 27);
    T1L_DECL_PASTE(buster_t1l_paste_long_27_, b02_000028_extra, 28);
    T1L_DECL_PASTE(buster_t1l_paste_long_28_, c03_000029_extra, 29);
    T1L_DECL_PASTE(buster_t1l_paste_long_29_, d04_000030_extra, 30);
    T1L_DECL_PASTE(buster_t1l_paste_long_30_, e05_000031_extra, 31);
    T1L_DECL_PASTE(buster_t1l_paste_long_31_, f06_000032_extra, 32);
    T1L_DECL_PASTE(buster_t1l_paste_wide_32_, len48_suffix_000000033, 33);
    T1L_DECL_PASTE(buster_t1l_paste_wide_33_, len48_suffix_000000034, 34);
    T1L_DECL_PASTE(buster_t1l_paste_wide_34_, len48_suffix_000000035, 35);
    T1L_DECL_PASTE(buster_t1l_paste_wide_35_, len48_suffix_000000036, 36);
    T1L_DECL_PASTE(buster_t1l_paste_wide_36_, len48_suffix_000000037, 37);
    T1L_DECL_PASTE(buster_t1l_paste_wide_37_, len48_suffix_000000038, 38);
    T1L_DECL_PASTE(buster_t1l_paste_wide_38_, len48_suffix_000000039, 39);
    T1L_DECL_PASTE(buster_t1l_paste_wide_39_, len48_suffix_000000040, 40);
    T1L_DECL_PASTE(buster_t1l_paste_wide_40_, len54_suffix_0000000000041, 41);
    T1L_DECL_PASTE(buster_t1l_paste_wide_41_, len54_suffix_0000000000042, 42);
    T1L_DECL_PASTE(buster_t1l_paste_wide_42_, len54_suffix_0000000000043, 43);
    T1L_DECL_PASTE(buster_t1l_paste_wide_43_, len54_suffix_0000000000044, 44);
    T1L_DECL_PASTE(buster_t1l_paste_wide_44_, len54_suffix_0000000000045, 45);
    T1L_DECL_PASTE(buster_t1l_paste_wide_45_, len54_suffix_0000000000046, 46);
    T1L_DECL_PASTE(buster_t1l_paste_wide_46_, len54_suffix_0000000000047, 47);
    T1L_DECL_PASTE(buster_t1l_paste_wide_47_, len54_suffix_0000000000048, 48);
    T1L_DECL_PASTE(buster_t1l_paste_len56_48, _exact_fifty_six_bytes_000000049, 49);
    T1L_DECL_PASTE(buster_t1l_paste_len56_49, _exact_fifty_six_bytes_000000050, 50);
    T1L_DECL_PASTE(buster_t1l_paste_len56_50, _exact_fifty_six_bytes_000000051, 51);
    T1L_DECL_PASTE(buster_t1l_paste_len56_51, _exact_fifty_six_bytes_000000052, 52);
    T1L_DECL_PASTE(buster_t1l_paste_len56_52, _exact_fifty_six_bytes_000000053, 53);
    T1L_DECL_PASTE(buster_t1l_paste_len56_53, _exact_fifty_six_bytes_000000054, 54);
    T1L_DECL_PASTE(buster_t1l_paste_len56_54, _exact_fifty_six_bytes_000000055, 55);
    T1L_DECL_PASTE(buster_t1l_paste_len56_55, _exact_fifty_six_bytes_000000056, 56);
    T1L_DECL_PASTE(buster_t1l_paste_len25, _057, 57);
    T1L_DECL_PASTE(buster_t1l_paste_len25, _058, 58);
    T1L_DECL_PASTE(buster_t1l_paste_len25, _059, 59);
    T1L_DECL_PASTE(buster_t1l_paste_len25, _060, 60);
    T1L_DECL_PASTE(buster_t1l_paste_len25, _061, 61);
    T1L_DECL_PASTE(buster_t1l_paste_len25, _062, 62);
    T1L_DECL_PASTE(buster_t1l_paste_len25, _063, 63);
    T1L_DECL_PASTE(buster_t1l_paste_len25, _064, 64);

    int sum = 0;
    sum += T1L_READ_PASTE(buster_t1l_paste_var_00_, alpha_001);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_01_, bravo_002);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_02_, charlie_3);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_03_, delta_004);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_04_, echo_0005);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_05_, foxtrot_6);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_06_, golf_0007);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_07_, hotel_008);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_08_, india_009);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_09_, juliet_10);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_10_, kilo_0011);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_11_, lima_0012);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_12_, mike_0013);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_13_, novemb_14);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_14_, oscar_015);
    sum += T1L_READ_PASTE(buster_t1l_paste_var_15_, papa_0016);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_16_, quebec_017_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_17_, romeo_0018_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_18_, sierra_019_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_19_, tango_0020_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_20_, uniform_21_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_21_, victor_022_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_22_, whiskey_23_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_23_, xray_00024_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_24_, yankee_025_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_25_, zulu_00026_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_26_, a01_000027_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_27_, b02_000028_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_28_, c03_000029_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_29_, d04_000030_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_30_, e05_000031_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_long_31_, f06_000032_extra);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_32_, len48_suffix_000000033);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_33_, len48_suffix_000000034);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_34_, len48_suffix_000000035);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_35_, len48_suffix_000000036);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_36_, len48_suffix_000000037);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_37_, len48_suffix_000000038);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_38_, len48_suffix_000000039);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_39_, len48_suffix_000000040);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_40_, len54_suffix_0000000000041);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_41_, len54_suffix_0000000000042);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_42_, len54_suffix_0000000000043);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_43_, len54_suffix_0000000000044);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_44_, len54_suffix_0000000000045);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_45_, len54_suffix_0000000000046);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_46_, len54_suffix_0000000000047);
    sum += T1L_READ_PASTE(buster_t1l_paste_wide_47_, len54_suffix_0000000000048);
    sum += T1L_READ_PASTE(buster_t1l_paste_len56_48, _exact_fifty_six_bytes_000000049);
    sum += T1L_READ_PASTE(buster_t1l_paste_len56_49, _exact_fifty_six_bytes_000000050);
    sum += T1L_READ_PASTE(buster_t1l_paste_len56_50, _exact_fifty_six_bytes_000000051);
    sum += T1L_READ_PASTE(buster_t1l_paste_len56_51, _exact_fifty_six_bytes_000000052);
    sum += T1L_READ_PASTE(buster_t1l_paste_len56_52, _exact_fifty_six_bytes_000000053);
    sum += T1L_READ_PASTE(buster_t1l_paste_len56_53, _exact_fifty_six_bytes_000000054);
    sum += T1L_READ_PASTE(buster_t1l_paste_len56_54, _exact_fifty_six_bytes_000000055);
    sum += T1L_READ_PASTE(buster_t1l_paste_len56_55, _exact_fifty_six_bytes_000000056);
    sum += T1L_READ_PASTE(buster_t1l_paste_len25, _057);
    sum += T1L_READ_PASTE(buster_t1l_paste_len25, _058);
    sum += T1L_READ_PASTE(buster_t1l_paste_len25, _059);
    sum += T1L_READ_PASTE(buster_t1l_paste_len25, _060);
    sum += T1L_READ_PASTE(buster_t1l_paste_len25, _061);
    sum += T1L_READ_PASTE(buster_t1l_paste_len25, _062);
    sum += T1L_READ_PASTE(buster_t1l_paste_len25, _063);
    sum += T1L_READ_PASTE(buster_t1l_paste_len25, _064);
    // Paste into a 34-byte macro name and verify expansion on both first & second sight!
    sum += T1L_CAT(BUSTER_T1L_PASTED_MACRO_, TARGET_33B);
    sum += T1L_CAT(BUSTER_T1L_PASTED_MACRO_, TARGET_33B);
    return sum;
}

// 3. T1L macro define -> use -> undef -> variable -> redefine as dynamic __LINE__ macro.
#define BUSTER_T1L_LIFECYCLE_IDENT_30B 314

int t1l_pp_lifecycle_and_dyn_line(void)
{
    int acc = BUSTER_T1L_LIFECYCLE_IDENT_30B;
#undef BUSTER_T1L_LIFECYCLE_IDENT_30B
    int BUSTER_T1L_LIFECYCLE_IDENT_30B = 271;
    acc += BUSTER_T1L_LIFECYCLE_IDENT_30B;
#define BUSTER_T1L_DYNAMIC_LINE_MACRO_35B (__LINE__ + 100)
    int ln1 = BUSTER_T1L_DYNAMIC_LINE_MACRO_35B;
    int ln2 = BUSTER_T1L_DYNAMIC_LINE_MACRO_35B;
    int ln3 = BUSTER_T1L_DYNAMIC_LINE_MACRO_35B + BUSTER_T1L_DYNAMIC_LINE_MACRO_35B;
    acc += (ln2 - ln1) * 1000 + (ln3 - 2 * ln2) * 10 + (ln1 > 100 ? 7 : 0);
#undef BUSTER_T1L_DYNAMIC_LINE_MACRO_35B
    return acc;
}

// 4. Within-batch repeat stress (1-back, 4-period, 8-period, 12-period) + >56B identifiers.
enum
{
    BUSTER_T1L_ENUM_REPEATED_ITEM_01 = 3,
    BUSTER_T1L_ENUM_REPEATED_ITEM_02 = 5,
    BUSTER_T1L_ENUM_REPEATED_ITEM_03 = 7,
    BUSTER_T1L_ENUM_REPEATED_ITEM_04 = 11,
    BUSTER_T1L_ENUM_REPEATED_ITEM_05 = 13,
    BUSTER_T1L_ENUM_REPEATED_ITEM_06 = 17,
    BUSTER_T1L_ENUM_REPEATED_ITEM_07 = 19,
    BUSTER_T1L_ENUM_REPEATED_ITEM_08 = 23,
    BUSTER_T1L_ENUM_REPEATED_ITEM_09 = 29,
    BUSTER_T1L_ENUM_REPEATED_ITEM_10 = 31,
    BUSTER_T1L_ENUM_REPEATED_ITEM_11 = 37,
    BUSTER_T1L_ENUM_REPEATED_ITEM_12 = 41
};

int t1l_batch_repeats_and_gt56(int x)
{
    int buster_t1l_gt56_identifier_exceeding_fifty_six_bytes_alpha_64b = x + 5;
    int buster_t1l_gt56_identifier_exceeding_fifty_six_bytes_bravo_extra_70b = x * 2 + 9;
    static const int rep_tbl[] = {
        // 1-back consecutive repeats
        BUSTER_T1L_ENUM_REPEATED_ITEM_01, BUSTER_T1L_ENUM_REPEATED_ITEM_01,
        BUSTER_T1L_ENUM_REPEATED_ITEM_01, BUSTER_T1L_ENUM_REPEATED_ITEM_02,
        BUSTER_T1L_ENUM_REPEATED_ITEM_02, BUSTER_T1L_ENUM_REPEATED_ITEM_02,
        // 4-period repeats
        BUSTER_T1L_ENUM_REPEATED_ITEM_01, BUSTER_T1L_ENUM_REPEATED_ITEM_02,
        BUSTER_T1L_ENUM_REPEATED_ITEM_03, BUSTER_T1L_ENUM_REPEATED_ITEM_04,
        BUSTER_T1L_ENUM_REPEATED_ITEM_01, BUSTER_T1L_ENUM_REPEATED_ITEM_02,
        BUSTER_T1L_ENUM_REPEATED_ITEM_03, BUSTER_T1L_ENUM_REPEATED_ITEM_04,
        // 8-period repeats (Zydis row pattern)
        BUSTER_T1L_ENUM_REPEATED_ITEM_01, BUSTER_T1L_ENUM_REPEATED_ITEM_02,
        BUSTER_T1L_ENUM_REPEATED_ITEM_03, BUSTER_T1L_ENUM_REPEATED_ITEM_04,
        BUSTER_T1L_ENUM_REPEATED_ITEM_05, BUSTER_T1L_ENUM_REPEATED_ITEM_06,
        BUSTER_T1L_ENUM_REPEATED_ITEM_07, BUSTER_T1L_ENUM_REPEATED_ITEM_08,
        BUSTER_T1L_ENUM_REPEATED_ITEM_01, BUSTER_T1L_ENUM_REPEATED_ITEM_02,
        BUSTER_T1L_ENUM_REPEATED_ITEM_03, BUSTER_T1L_ENUM_REPEATED_ITEM_04,
        BUSTER_T1L_ENUM_REPEATED_ITEM_05, BUSTER_T1L_ENUM_REPEATED_ITEM_06,
        BUSTER_T1L_ENUM_REPEATED_ITEM_07, BUSTER_T1L_ENUM_REPEATED_ITEM_08,
        // 12-period repeats (evicts 8-entry MRU and hits T1L)
        BUSTER_T1L_ENUM_REPEATED_ITEM_01, BUSTER_T1L_ENUM_REPEATED_ITEM_02,
        BUSTER_T1L_ENUM_REPEATED_ITEM_03, BUSTER_T1L_ENUM_REPEATED_ITEM_04,
        BUSTER_T1L_ENUM_REPEATED_ITEM_05, BUSTER_T1L_ENUM_REPEATED_ITEM_06,
        BUSTER_T1L_ENUM_REPEATED_ITEM_07, BUSTER_T1L_ENUM_REPEATED_ITEM_08,
        BUSTER_T1L_ENUM_REPEATED_ITEM_09, BUSTER_T1L_ENUM_REPEATED_ITEM_10,
        BUSTER_T1L_ENUM_REPEATED_ITEM_11, BUSTER_T1L_ENUM_REPEATED_ITEM_12,
        BUSTER_T1L_ENUM_REPEATED_ITEM_01, BUSTER_T1L_ENUM_REPEATED_ITEM_02,
        BUSTER_T1L_ENUM_REPEATED_ITEM_03, BUSTER_T1L_ENUM_REPEATED_ITEM_04,
        BUSTER_T1L_ENUM_REPEATED_ITEM_05, BUSTER_T1L_ENUM_REPEATED_ITEM_06,
        BUSTER_T1L_ENUM_REPEATED_ITEM_07, BUSTER_T1L_ENUM_REPEATED_ITEM_08,
        BUSTER_T1L_ENUM_REPEATED_ITEM_09, BUSTER_T1L_ENUM_REPEATED_ITEM_10,
        BUSTER_T1L_ENUM_REPEATED_ITEM_11, BUSTER_T1L_ENUM_REPEATED_ITEM_12
    };
    int s = buster_t1l_gt56_identifier_exceeding_fifty_six_bytes_alpha_64b +
            buster_t1l_gt56_identifier_exceeding_fifty_six_bytes_bravo_extra_70b +
            buster_t1l_gt56_identifier_exceeding_fifty_six_bytes_alpha_64b;
    for (int i = 0; i < (int)(sizeof(rep_tbl) / sizeof(rep_tbl[0])); i += 1)
    {
        s += rep_tbl[i] * (i + 1);
    }
    return s;
}
