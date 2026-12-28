// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for union_cast.c (#6241), which prints its values; the values suite builds this with clang.
void uc_run(void);

int main(void)
{
    uc_run();
    return 0;
}
