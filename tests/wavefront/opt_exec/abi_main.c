// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs both sides of abi.c.
int run_a(void);
int run_b(void);

int main(void)
{
    const int a = run_a();
    const int b = run_b();
    return a | b;
}
