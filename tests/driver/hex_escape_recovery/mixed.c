// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

[[deprecated("\x41"), deprecated("kept\xg")]] void kept_after_dropped(void);
[[deprecated("\x41"), nodiscard("\x41")]] int both_dropped(void);
__attribute__((deprecated("\q"))) int shared_first, shared_second;
void use(void)
{
    kept_after_dropped();
    both_dropped();
    shared_first = shared_second;
}
