// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A pointer cast inside an array's size (#4714): clang folds it with -Wgnu-folding-constant.
int a[(long)(char*)8];
