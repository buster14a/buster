// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A computed include that expands to <> (#5347).
#define OPERAND_EMPTY <>
#include OPERAND_EMPTY
int operand_macro_angled_empty;
