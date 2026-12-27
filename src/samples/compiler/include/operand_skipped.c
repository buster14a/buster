// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Operands that are not header names, in skipped groups, are not read (#5347).
#if 0
#include
#include ""
#include <>
#include found.h
#include "found.h
#include CONFIG_HEADER
#elif defined(NOT_DEFINED_ANYWHERE)
#include_next
#else
int operand_skipped_ok;
#endif
