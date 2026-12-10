// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An assignment in an array's size at file scope (#4714): clang says "variable length array declaration not allowed at file scope".
int y;
int a[(y = 1)];
