// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for literal_init.c (#6664), which prints its values; the values suite builds this with clang.
void li_run(void);

int main(void)
{
    li_run();
    return 0;
}
