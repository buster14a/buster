// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An active #include "..." that finds no header fails the compile and names it (#5316).
#include "missing.h"
int marker;
