// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wsign-compare (#4250): an == of an int and an unsigned constant whose sign bit the int's value could reach.
int sign_compare_full(int a) { return a == 0xffffffffu; }
