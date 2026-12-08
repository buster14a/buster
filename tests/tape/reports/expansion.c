// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A warning the reporting variant can't say exactly (#4403): its tokens are a macro's expansion's, whose notes it
// doesn't write, so the unit is the full pipeline's.
#define REPORTS_SCALE(a, b) a + b << 2

unsigned long expansion_use(unsigned long a, unsigned long b)
{
    return REPORTS_SCALE(a, b);
}
