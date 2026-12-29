// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for the per-function target(...) wide vector ABI fixture (#6793).

#include "target_vec_abi.h"

int main(void)
{
    tva_report(__builtin_cpu_supports("avx") != 0, __builtin_cpu_supports("avx512f") != 0);
    return 0;
}
