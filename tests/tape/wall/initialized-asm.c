// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An asm statement's memory output writes its local (#4250): written.
long initialized_asm(long double x) { long r; __asm__("fistpll %0" : "=m"(r) : "t"(x) : "st"); return r; }
