// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An unused parameter in a header's definition (#4647): the -Wall variant that reports says it after the include stack.
#include "stub-parameter.h"
int included_parameter(int x)
{
    return stub_parameter(x, 0);
}
