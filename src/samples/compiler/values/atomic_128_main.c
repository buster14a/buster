// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for atomic_128.c: runs the single-threaded 1..16-byte matrix and a barrier-synchronized
// 4-thread contention test on 16-byte fetch_add, fetch_sub, fetch_xor, store_n, exchange_n and load_n.
#define _POSIX_C_SOURCE 200809L
#include <inttypes.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

typedef unsigned __int128 U128;

void a128_run_single(void);
void a128_race_rmw(U128* sum, U128* diff, U128* xored, int rounds);
void a128_race_write(U128* cell, uint64_t seed, int rounds);
int a128_race_read(const U128* cell, int rounds);

void a128_report(const char* what, uint64_t lo, uint64_t hi)
{
    printf("%s %016" PRIx64 " %016" PRIx64 "\n", what, hi, lo);
}

enum
{
    A128_THREADS = 4,
    A128_ROUNDS = 25000,
};

typedef struct A128RaceCtx
{
    pthread_barrier_t barrier;
    U128 sum;
    U128 diff;
    U128 xored;
    U128 cell;
    int torn[A128_THREADS];
} A128RaceCtx;

typedef struct A128WorkerArg
{
    A128RaceCtx* ctx;
    int id;
} A128WorkerArg;

static void* a128_worker(void* raw)
{
    A128WorkerArg* const arg = (A128WorkerArg*)raw;
    A128RaceCtx* const ctx = arg->ctx;
    pthread_barrier_wait(&ctx->barrier);
    a128_race_rmw(&ctx->sum, &ctx->diff, &ctx->xored, A128_ROUNDS);
    pthread_barrier_wait(&ctx->barrier);
    if ((arg->id & 1) == 0)
    {
        a128_race_write(&ctx->cell, (uint64_t)(arg->id + 1) * 0x1000003ULL, A128_ROUNDS);
    }
    else
    {
        ctx->torn[arg->id] = a128_race_read(&ctx->cell, A128_ROUNDS);
    }
    return NULL;
}

int main(void)
{
    a128_run_single();

    A128RaceCtx ctx;
    ctx.sum = 0;
    ctx.diff = (((U128)1000000ULL << 64) | 1000000ULL);
    ctx.xored = (((U128)0x1122334455667788ULL << 64) | 0x99aabbccddeeff00ULL);
    ctx.cell = (((U128)~0x123456789abcdef0ULL << 64) | 0x123456789abcdef0ULL);
    for (int i = 0; i < A128_THREADS; i += 1)
    {
        ctx.torn[i] = 0;
    }
    pthread_barrier_init(&ctx.barrier, NULL, A128_THREADS);
    pthread_t threads[A128_THREADS];
    A128WorkerArg args[A128_THREADS];
    for (int i = 0; i < A128_THREADS; i += 1)
    {
        args[i].ctx = &ctx;
        args[i].id = i;
        pthread_create(&threads[i], NULL, a128_worker, &args[i]);
    }
    for (int i = 0; i < A128_THREADS; i += 1)
    {
        pthread_join(threads[i], NULL);
    }
    pthread_barrier_destroy(&ctx.barrier);

    int total_torn = 0;
    for (int i = 0; i < A128_THREADS; i += 1)
    {
        total_torn += ctx.torn[i];
    }
    const uint64_t final_lo = (uint64_t)ctx.cell;
    const uint64_t final_hi = (uint64_t)(ctx.cell >> 64);
    a128_report("race_sum", (uint64_t)ctx.sum, (uint64_t)(ctx.sum >> 64));
    a128_report("race_diff", (uint64_t)ctx.diff, (uint64_t)(ctx.diff >> 64));
    a128_report("race_xor", (uint64_t)ctx.xored, (uint64_t)(ctx.xored >> 64));
    a128_report("race_torn", (uint64_t)(uint32_t)total_torn, (uint64_t)(final_hi != ~final_lo));
    return 0;
}
