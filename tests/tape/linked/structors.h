// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct StructorItem
{
    long id;
    const char* name;
};

// What the constructors and destructors did, in order: a letter each.
extern char structor_log[16];
extern unsigned structor_count;
extern int structor_destructed;

void structor_note(char letter);
