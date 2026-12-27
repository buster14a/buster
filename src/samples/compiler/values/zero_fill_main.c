// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

void zf_dirty_stack_small(void);
void zf_dirty_stack_64m(void);
uint64_t zf_check_64m(void);
uint64_t zf_check_boundaries(void);
uint64_t zf_check_partial_and_structs(uint64_t seed);
uint64_t zf_check_deep_expr_clit(uint64_t x, uint64_t sh);
uint64_t zf_check_deep_expr_stmt_expr(uint64_t x, uint64_t sh);

static void* zf_thread_64m(void* arg)
{
    uint64_t* const out = (uint64_t*)arg;
    zf_dirty_stack_64m();
    *out = zf_check_64m();
    return NULL;
}

int main(void)
{
    uint64_t r64m = 1u;
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 72u * 1024u * 1024u);
    const int rc = pthread_create(&th, &attr, zf_thread_64m, &r64m);
    pthread_attr_destroy(&attr);
    if (rc == 0)
    {
        pthread_join(th, NULL);
    }

    zf_dirty_stack_small();
    const uint64_t rb = zf_check_boundaries();
    zf_dirty_stack_small();
    const uint64_t rp = zf_check_partial_and_structs(42u);
    zf_dirty_stack_small();
    const uint64_t rc1 = zf_check_deep_expr_clit(13u, 3u);
    zf_dirty_stack_small();
    const uint64_t rc2 = zf_check_deep_expr_clit(99u, 5u);
    zf_dirty_stack_small();
    const uint64_t rs1 = zf_check_deep_expr_stmt_expr(17u, 2u);
    zf_dirty_stack_small();
    const uint64_t rs2 = zf_check_deep_expr_stmt_expr(73u, 6u);

    printf("%d %llu %llu %llu %llu %llu %llu %llu\n",
           rc,
           (unsigned long long)r64m,
           (unsigned long long)rb,
           (unsigned long long)rp,
           (unsigned long long)rc1,
           (unsigned long long)rc2,
           (unsigned long long)rs1,
           (unsigned long long)rs2);
    return 0;
}
