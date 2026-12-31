// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Guarded helper header for pragma_pack_label.c (#6809): second inclusion is skipped and does not push again.
#ifndef PRAGMA_PACK_LABEL_GUARDED_H
#define PRAGMA_PACK_LABEL_GUARDED_H
#pragma pack(push, guarded_lbl, 2)
struct PplGuarded
{
    char c;
    double d;
};
#endif
