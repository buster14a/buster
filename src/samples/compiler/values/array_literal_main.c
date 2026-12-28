// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for array_literal.c (#6192), which prints its values; the values suite builds this with clang.
void al_run(void);

int main(void)
{
    al_run();
    return 0;
}
