// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
int f(int x){ __asm__ volatile("" : "+r"(x) : : "memory", "notareg"); return x; }
