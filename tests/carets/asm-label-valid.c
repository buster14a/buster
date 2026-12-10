// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
int x __asm__("a");
int y __asm__("b") __attribute__((unused));
int f(void) __asm__("g");
int g(void) __attribute__((unused)) __asm__("h");
