// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wformat=2 (#4648): a format that is not a string literal, which clang's -Wformat-nonliteral speaks of (the full
// pipeline is quiet here); the -Wall variant leaves, wider.
int printf(const char* format, ...);
const char* pick(int value);
int nonliteral(int value) { return printf(pick(value), value); }
