// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A computed include whose expansion has no '>' (#5347).
#define OPERAND_OPEN <found.h
#include OPERAND_OPEN
int operand_macro_angle_open;
