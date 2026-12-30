// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for stdatomic_c11.c (#5565).
#define _CLANG_DISABLE_CRT_DEPRECATION_WARNINGS 1
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>

void c11_integers_1_to_8(void);
void c11_integers_16(_Atomic(__int128)* s128, _Atomic(unsigned __int128)* u128);
void c11_conv_float_bool_ptr(void);
void c11_flag_fence_lockfree(void);
void c11_packed_and_eval(void);
void c11_struct_and_wide(void);
void c11_mt_step(atomic_int* cnt32, atomic_ullong* cnt64, _Atomic(unsigned __int128)* cnt128,
                 atomic_flag* lock, uint64_t* guarded, int iters);

void c11_report(const char* name, uint64_t a, uint64_t b)
{
    printf("%s %016llx %016llx\n", name, (unsigned long long)a, (unsigned long long)b);
}

typedef struct C11MtArg
{
    pthread_barrier_t* bar;
    atomic_int* cnt32;
    atomic_ullong* cnt64;
    _Atomic(unsigned __int128)* cnt128;
    atomic_flag* lock;
    uint64_t* guarded;
} C11MtArg;

static void* c11_mt_worker(void* raw)
{
    C11MtArg* a = (C11MtArg*)raw;
    (void)pthread_barrier_wait(a->bar);
    c11_mt_step(a->cnt32, a->cnt64, a->cnt128, a->lock, a->guarded, 2000);
    return NULL;
}

int main(void)
{
    _Atomic(__int128) s128 = 0;
    _Atomic(unsigned __int128) u128 = 0;
    c11_integers_1_to_8();
    c11_integers_16(&s128, &u128);
    c11_conv_float_bool_ptr();
    c11_flag_fence_lockfree();
    c11_packed_and_eval();
    c11_struct_and_wide();

    pthread_barrier_t bar;
    (void)pthread_barrier_init(&bar, NULL, 4u);
    atomic_int cnt32 = ATOMIC_VAR_INIT(0);
    atomic_ullong cnt64 = ATOMIC_VAR_INIT(0);
    _Atomic(unsigned __int128) cnt128 = 0;
    atomic_flag lock = ATOMIC_FLAG_INIT;
    uint64_t guarded = 0u;
    C11MtArg arg = { &bar, &cnt32, &cnt64, &cnt128, &lock, &guarded };
    pthread_t th[4];
    for (int i = 0; i < 4; i += 1)
    {
        (void)pthread_create(&th[i], NULL, c11_mt_worker, &arg);
    }
    for (int i = 0; i < 4; i += 1)
    {
        (void)pthread_join(th[i], NULL);
    }
    (void)pthread_barrier_destroy(&bar);
    const unsigned __int128 v128 = atomic_load(&cnt128);
    c11_report("mt_4th", ((uint64_t)(uint32_t)atomic_load(&cnt32)) | (atomic_load(&cnt64) << 16) | (guarded << 40),
               ((uint64_t)(v128 >> 64) << 32) | (uint64_t)v128);
    return 0;
}
