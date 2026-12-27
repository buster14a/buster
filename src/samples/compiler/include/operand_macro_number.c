// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A computed include that expands to a number (#5347).
#define OPERAND_NUMBER 42
#include OPERAND_NUMBER
int operand_macro_number;
