// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A pointer where an integer constant expression is required (#4714): clang says "size of array has non-integer type".
int a[(char*)1];
