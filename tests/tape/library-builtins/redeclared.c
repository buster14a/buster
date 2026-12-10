// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A builtin declared again with another type (#4721): clang says "conflicting types".
int __builtin_popcount(int);
