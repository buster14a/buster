// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for open_array_len.c (#6716, #6727); the values suite builds this with clang.
void oal_run(void);

int main(void)
{
    oal_run();
    return 0;
}
