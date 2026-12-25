// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What builtin_types.c and builtin_types_main.c share.
typedef struct BtTyped BtTyped;
struct BtTyped
{
    const char* text;
    int kind;
    unsigned long size;
    unsigned long three;
    unsigned long alignment;
};
