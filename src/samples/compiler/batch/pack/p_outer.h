// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Preamble header leaving labelled pack frames open on the stack (#6809).
#ifndef PACK_PRE_OUTER_H
#define PACK_PRE_OUTER_H
#define PP_M01 1
#define PP_M02 2
#define PP_M03 3
#define PP_M04 4
#define PP_M05 5
#define PP_M06 6
#define PP_M07 7
#define PP_M08 8
#define PP_M09 9
#define PP_M10 10
#define PP_M11 11
#define PP_M12 12
#define PP_M13 13
#define PP_M14 14
#define PP_M15 15
#define PP_M16 16
#pragma pack(push, outer, 2)
#pragma pack(push, inner, 1)
struct PrePackedOuter
{
    char c;
    int i;
};
_Static_assert(sizeof(struct PrePackedOuter) == 5, "preamble inner pack 1");
#endif
