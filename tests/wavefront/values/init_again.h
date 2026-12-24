// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The functions of init_again.c, by name, for init_again_main.c.

typedef struct
{
    const char* name;
    long (*run)(int x);
} IaCase;

extern const IaCase ia_cases[];
extern const int ia_case_count;
void ia_keep(void* object); // may read and write it
