// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for array_static.c (#6388), which prints its values; the values suite builds this with clang.
void as_run(void);

int main(void)
{
    as_run();
    return 0;
}
