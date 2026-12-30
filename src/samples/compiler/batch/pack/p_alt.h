// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Alternate preamble header leaving different labelled pack frames open (#6809).
#ifndef PACK_PRE_ALT_H
#define PACK_PRE_ALT_H
#define PA_M01 1
#define PA_M02 2
#define PA_M03 3
#define PA_M04 4
#define PA_M05 5
#define PA_M06 6
#define PA_M07 7
#define PA_M08 8
#define PA_M09 9
#define PA_M10 10
#define PA_M11 11
#define PA_M12 12
#define PA_M13 13
#define PA_M14 14
#define PA_M15 15
#define PA_M16 16
#pragma pack(push, outer, 4)
#pragma pack(push, mid, 2)
struct PrePackedAlt
{
    char c;
    double d;
};
_Static_assert(sizeof(struct PrePackedAlt) == 10, "preamble mid pack 2");
#endif
