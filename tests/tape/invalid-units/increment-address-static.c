// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A static initializer's address of a prefix ++'s value (#4719): clang says "cannot take the address of an rvalue".
int x;
int *p = &++x;
