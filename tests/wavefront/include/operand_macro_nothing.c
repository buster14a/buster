// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A computed include that expands to nothing (#5347).
#define OPERAND_NOTHING
#include OPERAND_NOTHING
int operand_macro_nothing;
