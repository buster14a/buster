// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int visible __attribute__((visibility("\xg")));
int joined __attribute__((visibility("\x" "suffix")));
void target_one(void) __attribute__((target("\xg")));
void clones(void) __attribute__((target_clones("default", "\xg")));
void valid_target(void) __attribute__((target("sse2")));
void valid_clones(void) __attribute__((target_clones("default", "sse2")));
