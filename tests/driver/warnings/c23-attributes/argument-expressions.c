// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int callable(int), object;
const int qualified_object;
[[maybe_unused(object(1))]] int wrong_callee;
[[maybe_unused(qualified_object(1))]] int wrong_qualified_callee;
[[maybe_unused(callable(object ? 0, 1 : 2))]] int conditional_argument;
[[maybe_unused(callable(sizeof(object ? 0, 1 : 2)))]] int unevaluated_argument;
[[maybe_unused(missing())]] int undeclared_callee;

int run(void)
{
    __attribute__((unused)) __builtin_expect;
    return 0;
}

int* pointer_after = 1;
