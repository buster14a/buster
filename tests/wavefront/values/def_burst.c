// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Regression fixture for #5271: exercises 16-wide batched #define bursts, duplicate-in-burst
// last-write-wins (INT->INT, INT->EMPTY, EMPTY->INT, __LINE__->INT, INT->__LINE__, FULL->FULL,
// FUNC->FUNC), mixed T1S/T1M/T1L/>56B tiers, >64B int/full lines, unspliced & spliced // gaps,
// name-splice mid-burst, unclosed /* mid-burst, keyword define/undef, and header bursts.

#include "def_burst_hdr.h"
#include "def_burst_hdr.h"

// 1. Duplicate-in-burst transitions across T1S, T1M, and T1L within a single 16-wide batch.
#define D_I 1
#define D_I 2
#define D_I 17
#define DUP_T1M_INT_NAME 10
#define DUP_T1M_INT_NAME 20
#define DUP_T1M_INT_NAME 35
#define DUP_T1L_LONG_MACRO_IDENTIFIER_31B 100
#define DUP_T1L_LONG_MACRO_IDENTIFIER_31B 250
#define DUP_I2E_MED_NAME 99
#define DUP_I2E_MED_NAME
#define DUP_E2I_MED_NAME
#define DUP_E2I_MED_NAME 77
#define DUP_L2I_MED_NAME __LINE__
#define DUP_L2I_MED_NAME 123
#define DUP_I2L_MED_NAME 456
#define DUP_I2L_MED_NAME __LINE__
#define DUP_F2F_MED_NAME (1 + 2)
#define DUP_F2F_MED_NAME (30 + 12)
#define DUP_FN_MED(x) ((x) + 1)
#define DUP_FN_MED(x) ((x) * 3 + 2)

int def_burst_duplicates(void)
{
    int r = D_I + DUP_T1M_INT_NAME + DUP_T1L_LONG_MACRO_IDENTIFIER_31B +
            DUP_E2I_MED_NAME + DUP_L2I_MED_NAME + DUP_F2F_MED_NAME + DUP_FN_MED(6);
    int line_val = DUP_I2L_MED_NAME;
    int line_ref = __LINE__ - 1;
    r += (line_val == line_ref) ? 1000 : -9999;
#ifdef DUP_I2E_MED_NAME
    int empty_check = 1 DUP_I2E_MED_NAME + 2;
    r += empty_check;
#else
    r -= 9999;
#endif
    return r;
}

// 2. Burst of 35 consecutive #defines spanning >2 full 16-wide batches, all length tiers
//    (including >56B), // comment gaps, spliced // comment, name splice, and multi-line /* comment.
#define DB_B01 1
#define DB_B02 2
#define DB_B03 3
#define DB_B04 4
#define DB_MED_ITEM_0005 5
#define DB_MED_ITEM_0006 6
#define DB_MED_ITEM_0007 7
#define DB_MED_ITEM_0008 8
#define DB_MED_ITEM_0009 9
#define DB_MED_ITEM_0010 10
// Short comment gap inside burst
#define DB_MED_ITEM_0011 11
//////////////////////////////////////////////////////////////////////////////////////////
// Long >80-byte banner comment gap inside burst to exercise multi-chunk // skipping
#define DB_MED_ITEM_0012 12
#define DB_MED_ITEM_0013 13 /* inline comment */
#define DB_MED_ITEM_0014 14 // trailing line comment
#define DB_MED_ITEM_0015 15 /* very long trailing comment forcing this >64B integer define path to stage cleanly */
#define DB_MED_ITEM_0016 16
#define DB_MED_ITEM_0017 17
#define DB_MED_ITEM_0018 18
#define DB_MED_ITEM_0019 19
#define DB_MED_ITEM_0020 20
// Spliced comment MUST swallow the next line and NOT define DB_SWALLOWED_BY_COMMENT! \
#define DB_SWALLOWED_BY_COMMENT 9999
#define DB_AFTER_SPLICED_CMT 21
#define DB_SPL_NA\
ME_22 22
#define DB_AFTER_NAME_SPLICE 23
#define DB_MULTILINE_BC_24 /* block comment
   spanning two lines */ 24
#define DB_AFTER_BC_25 25
#define DB_LONG_IDENT_OVER_24_BYTES_26 26
#define DB_LONG_IDENT_OVER_24_BYTES_27 27
#define DB_VERY_LONG_MACRO_IDENTIFIER_EXCEEDING_FIFTY_SIX_BYTES_LENGTH_28 28
#define DB_VERY_LONG_MACRO_IDENTIFIER_EXCEEDING_SIXTY_FOUR_BYTES_EXACT_LENGTH_29 29
#define DB_AFTER_GT64_NAME_30 30
#define DB_AFTER_GT64_NAME_31 31
#define DB_AFTER_GT64_NAME_32 32
#define DB_AFTER_GT64_NAME_33 33

int def_burst_mixed_tiers_and_gaps(void)
{
    int s = DB_B01 + DB_B02 + DB_B03 + DB_B04 +
            DB_MED_ITEM_0005 + DB_MED_ITEM_0006 + DB_MED_ITEM_0007 + DB_MED_ITEM_0008 +
            DB_MED_ITEM_0009 + DB_MED_ITEM_0010 + DB_MED_ITEM_0011 + DB_MED_ITEM_0012 +
            DB_MED_ITEM_0013 + DB_MED_ITEM_0014 + DB_MED_ITEM_0015 + DB_MED_ITEM_0016 +
            DB_MED_ITEM_0017 + DB_MED_ITEM_0018 + DB_MED_ITEM_0019 + DB_MED_ITEM_0020 +
            DB_AFTER_SPLICED_CMT + DB_SPL_NAME_22 + DB_AFTER_NAME_SPLICE +
            DB_MULTILINE_BC_24 + DB_AFTER_BC_25 +
            DB_LONG_IDENT_OVER_24_BYTES_26 + DB_LONG_IDENT_OVER_24_BYTES_27 +
            DB_VERY_LONG_MACRO_IDENTIFIER_EXCEEDING_FIFTY_SIX_BYTES_LENGTH_28 +
            DB_VERY_LONG_MACRO_IDENTIFIER_EXCEEDING_SIXTY_FOUR_BYTES_EXACT_LENGTH_29 +
            DB_AFTER_GT64_NAME_30 + DB_AFTER_GT64_NAME_31 +
            DB_AFTER_GT64_NAME_32 + DB_AFTER_GT64_NAME_33;
#ifdef DB_SWALLOWED_BY_COMMENT
    s -= 100000;
#else
    s += 500;
#endif
    return s;
}

// 3. Keyword redefine + #undef + re-burst + header helper.
#define inline
#define DB_KW_PARTNER_01 11
#define DB_KW_PARTNER_02 22
#define DB_KW_PARTNER_03 33
#undef inline
#undef DB_KW_PARTNER_02
#define DB_KW_PARTNER_02 220
#define DB_KW_PARTNER_04 44

static inline int def_burst_kw_fn(int x)
{
    return x + DB_KW_PARTNER_01 + DB_KW_PARTNER_02 + DB_KW_PARTNER_03 + DB_KW_PARTNER_04;
}

int def_burst_header_and_kw(int x)
{
    return db_hdr_helper(x) + def_burst_kw_fn(x);
}
