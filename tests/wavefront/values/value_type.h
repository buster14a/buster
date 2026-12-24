// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The functions of value_type.c, by name, for value_type_main.c.

typedef struct
{
    const char* name;
    long (*run)(int x);
} VtCase;

extern const VtCase vt_cases[];
extern const int vt_case_count;
void vt_keep(void* object); // may read and write it
