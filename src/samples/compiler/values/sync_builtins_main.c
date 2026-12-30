// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for sync_builtins.c: runs the single-threaded 1..8-byte + _Bool + pointer matrix and a
// 4-thread barrier-synchronized contention test on fetch_and_add, sub_and_fetch, fetch_and_xor,
// bool_compare_and_swap, val_compare_and_swap and a lock_test_and_set/lock_release spinlock.
#define _POSIX_C_SOURCE 200809L
#include <inttypes.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

void sb_run_single(void);
void sb_race_worker_ops(uint64_t* sum, int64_t* diff, uint64_t* xored, uint32_t* cas_cnt,
                        uint32_t* vcas_cnt, volatile int* spin, uint64_t* guarded, int rounds);

void sb_report(const char* what, uint64_t a, uint64_t b)
{
    printf("%s %016" PRIx64 " %016" PRIx64 "\n", what, a, b);
}

enum
{
    SB_THREADS = 4,
    SB_ROUNDS = 20000,
};

typedef struct SbRaceCtx
{
    pthread_barrier_t barrier;
    uint64_t sum;
    int64_t diff;
    uint64_t xored;
    uint32_t cas_cnt;
    uint32_t vcas_cnt;
    volatile int spin;
    uint64_t guarded;
} SbRaceCtx;

static void* sb_worker(void* raw)
{
    SbRaceCtx* const ctx = (SbRaceCtx*)raw;
    pthread_barrier_wait(&ctx->barrier);
    sb_race_worker_ops(&ctx->sum, &ctx->diff, &ctx->xored, &ctx->cas_cnt, &ctx->vcas_cnt, &ctx->spin, &ctx->guarded, SB_ROUNDS);
    return NULL;
}

int main(void)
{
    sb_run_single();

    SbRaceCtx ctx = {
        .sum = 0u,
        .diff = 1000000LL,
        .xored = 0x123456789abcdef0ULL,
        .cas_cnt = 0u,
        .vcas_cnt = 0u,
        .spin = 0,
        .guarded = 0u,
    };
    pthread_barrier_init(&ctx.barrier, NULL, SB_THREADS);
    pthread_t threads[SB_THREADS];
    for (int i = 0; i < SB_THREADS; i += 1)
    {
        pthread_create(&threads[i], NULL, sb_worker, &ctx);
    }
    for (int i = 0; i < SB_THREADS; i += 1)
    {
        pthread_join(threads[i], NULL);
    }
    pthread_barrier_destroy(&ctx.barrier);

    sb_report("race_sum_diff", ctx.sum, (uint64_t)ctx.diff);
    sb_report("race_xor_cas", ctx.xored, ((uint64_t)ctx.cas_cnt) | ((uint64_t)ctx.vcas_cnt << 32));
    sb_report("race_spin", ctx.guarded, (uint64_t)(uint32_t)ctx.spin);
    return 0;
}
