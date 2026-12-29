// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs const_contexts.c.
int const_contexts_run(void);

int cx_call(void)
{
    return 1;
}

int main(void)
{
    return const_contexts_run();
}
