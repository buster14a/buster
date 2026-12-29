// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for empty_init.c (#6388), which prints its values; the values suite builds this with clang.
void ei_run(int n);

int main(void)
{
    ei_run(6);
    return 0;
}
