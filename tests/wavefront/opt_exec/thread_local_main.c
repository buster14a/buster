// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs thread_local.c in the main thread, twice, and in two others: each thread starts from the initial values and keeps its
// own. The objects that thread_local.c knows as another unit's are here.
#include <pthread.h>
#include <stdio.h>

#include "thread_local.h"

#define DEFINE(T, name, value) _Thread_local T name = value;
#define DECLARE(T, name, value) extern _Thread_local T name;
SCALARS(other, DEFINE)
SCALARS(own, DECLARE)
SCALARS(lib, DECLARE)
_Thread_local struct Large other_large = { 11, { 12, 13, 14, 15, 16, 17 }, 0.75, "other" };
_Thread_local long double other_f80 = -3.5L;
_Thread_local __int128 other_i128 = ((__int128)-9 * ((__int128)1 << 66)) + 1;
_Thread_local _Atomic long other_atomic = 0x21;
_Thread_local int block_only = 900;
_Thread_local int other_block = 5000000;
extern _Thread_local int own_weak;

void thread_local_run(void (*emit)(const char* what, long value), int k);

static void emit(const char* what, long value)
{
    printf("%s %ld\n", what, value);
}

static void* run(void* arg)
{
    const int k = *(const int*)arg;
    printf("thread %d\n", k);
    thread_local_run(emit, k);
#define PRINT(T, name, value) printf("%s %.17g\n", #name, (double)name);
    SCALARS(own, PRINT)
    SCALARS(other, PRINT)
    SCALARS(lib, PRINT)
    printf("%d %d %ld %s\n", block_only, own_weak, other_large.a, other_large.c);
    return NULL;
}

int main(void)
{
    int k[3] = { 3, 4, 5 };
    run(&k[0]);
    for (int i = 1; i < 3; i += 1)
    {
        pthread_t thread = 0;
        if (pthread_create(&thread, NULL, run, &k[i]) != 0 || pthread_join(thread, NULL) != 0)
        {
            return 1;
        }
    }
    run(&k[0]);
    return 0;
}
