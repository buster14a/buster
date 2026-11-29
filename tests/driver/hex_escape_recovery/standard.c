// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

[[maybe_unused, deprecated("standard\xg")]] void marked(void);
[[nodiscard("result\xg")]] int result(void);
void use(void)
{
    marked();
    result();
}
