// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Header included twice (guard + header-replay + -MD) containing a 20-define burst
// with duplicate-in-burst overrides across T1S, T1M, and T1L tiers.
#ifndef BUSTER_DEF_BURST_HDR_H
#define BUSTER_DEF_BURST_HDR_H

#define DB_H_S1 1
#define DB_H_S2 2
#define DB_H_S1 11
#define DB_H_MED_ALPHA_01 101
#define DB_H_MED_BRAVO_02 102
#define DB_H_MED_CHARLIE3 103
#define DB_H_MED_DELTA_04 104
#define DB_H_MED_ECHO_005 105
#define DB_H_MED_BRAVO_02 202
// Banner comment separating consecutive header #define entries across >80 columns ------------------------------------------
#define DB_H_EMPTY_FLAG
#define DB_H_LONG_HEADER_CONSTANT_NAME_29B 301
#define DB_H_LONG_HEADER_CONSTANT_NAME_30BB 302
#define DB_H_LONG_HEADER_CONSTANT_NAME_29B 401
#define DB_H_FULL_EXPR (DB_H_S1 + DB_H_MED_BRAVO_02)
#define DB_H_FUNC_ADD(a, b) ((a) + (b))
#define DB_H_FUNC_ADD(a, b) ((a) * 2 + (b))
#define DB_H_INT_GT64_COMMENT 505 /* trailing comment pushing this define well past 64 bytes */
#define DB_H_MULTILINE_SUM \
    (DB_H_S2 + DB_H_MED_ALPHA_01)

static inline int db_hdr_helper(int v)
{
    int acc = v + DB_H_S1 + DB_H_S2 + DB_H_MED_ALPHA_01 + DB_H_MED_BRAVO_02 +
              DB_H_MED_CHARLIE3 + DB_H_MED_DELTA_04 + DB_H_MED_ECHO_005 +
              DB_H_LONG_HEADER_CONSTANT_NAME_29B + DB_H_LONG_HEADER_CONSTANT_NAME_30BB +
              DB_H_FULL_EXPR + DB_H_FUNC_ADD(3, 5) + DB_H_INT_GT64_COMMENT + DB_H_MULTILINE_SUM;
#ifdef DB_H_EMPTY_FLAG
    acc += 7;
#endif
    return acc;
}

#endif
