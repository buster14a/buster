// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A configure probe (AC_CHECK_HEADER, check_include_file) for a header that does not exist must fail (#5316).
#include <nonexistent_xyz.h>
int main(void)
{
    return 0;
}
