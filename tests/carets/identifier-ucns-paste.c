// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#define CAT(a, b) a ## b
int paste;
int value = CAT(paste, \u2603tail);
int after_paste(void) { return missing_after_paste; }
