// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for the per-function target(...) wide vector ABI fixture (#6793).

#include "target_vec_abi.h"

int main(void)
{
    // Compilers may use all that a function's target has: AVX2 and FMA behind avx, and VBMI with the rest of v4 behind avx512f.
    tva_report(__builtin_cpu_supports("x86-64-v3") != 0,
               __builtin_cpu_supports("x86-64-v4") != 0 && __builtin_cpu_supports("avx512vbmi") != 0);
    return 0;
}
