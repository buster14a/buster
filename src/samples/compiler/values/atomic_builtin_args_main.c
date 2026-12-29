// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for atomic_builtin_args.c (#6676, #6675).
#include <stdint.h>
#include <stdio.h>

void aba_conv_i32(void);
void aba_conv_i64(void);
void aba_conv_narrow_and_bool(void);
void aba_volatile_pointee(void);
void aba_eval_args_1_to_8(void);
void aba_cmpxchg_16(void);
int aba_vol_load(int* p);
void aba_vol_store(int* p, int v);
int aba_vol_rmw(int* p, int v);
_Bool aba_vol_cmpxchg(int* p, int* e, int d);

void aba_report(const char* name, uint64_t a, uint64_t b)
{
    printf("%s %016llx %016llx\n", name, (unsigned long long)a, (unsigned long long)b);
}

int main(void)
{
    aba_conv_i32();
    aba_conv_i64();
    aba_conv_narrow_and_bool();
    aba_volatile_pointee();
    aba_eval_args_1_to_8();
    aba_cmpxchg_16();
    int x = 10, e = 15;
    aba_vol_store(&x, 15);
    const int l = aba_vol_load(&x);
    const int r = aba_vol_rmw(&x, 5);
    const _Bool c = aba_vol_cmpxchg(&x, &e, 30);
    aba_report("vol_wrap", (uint64_t)(l + r * 32 + c * 1024), (uint64_t)(x + e * 64));
    return 0;
}
