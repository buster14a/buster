// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-function, -Wunused-variable, -Wunused-const-variable (#4800): statics a system header declares and
// nothing names; clang says none of them. Through -isystem the -Wall variant stays for them; a pragma-marked
// header's inclusion is inexact in the reporting front, so the variant leaves wider there, as it does for a
// system header's pedantic forms.
#pragma GCC system_header
static void unused_system_helper(int* p) { *p = 1; }
__attribute__((always_inline)) static void unused_system_inline(int* p) { *p = 2; }
static int unused_system_counter;
static const int unused_system_limit = 4;
