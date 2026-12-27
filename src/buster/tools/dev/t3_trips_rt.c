// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// T3.1 trip counts (#4969): the runtime that units rewritten by src/buster/tools/dev/t3_trips.c link against.
// __t3_enter(g) starts an execution of scan g (and files the previous one's count); __t3_tick(g) counts one test of
// its condition. At exit the counts go to the file WF_T3_OUT names (appended), one row per scan that ran:
//   id  executions  tests  zero-test executions  bucket 0 .. BUSTER_T3RT_BUCKETS-1
// where bucket b holds executions of 2^(b-1) < tests <= 2^b (b = 0: one test).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define BUSTER_T3RT_MAX_IDS 65536u
#define BUSTER_T3RT_BUCKETS 24u

static uint64_t t3rt_current[BUSTER_T3RT_MAX_IDS];
static uint64_t t3rt_execs[BUSTER_T3RT_MAX_IDS];
static uint64_t t3rt_tests[BUSTER_T3RT_MAX_IDS];
static uint64_t t3rt_zero[BUSTER_T3RT_MAX_IDS];
static uint64_t t3rt_hist[BUSTER_T3RT_MAX_IDS][BUSTER_T3RT_BUCKETS];
static uint8_t t3rt_open[BUSTER_T3RT_MAX_IDS];

static void t3rt_file(unsigned g)
{
    if (t3rt_open[g] != 0u)
    {
        const uint64_t n = t3rt_current[g];
        t3rt_execs[g] += 1u;
        t3rt_tests[g] += n;
        if (n == 0u)
        {
            t3rt_zero[g] += 1u;
        }
        else
        {
            uint32_t b = 0u;
            while (b + 1u < BUSTER_T3RT_BUCKETS && (UINT64_C(1) << b) < n)
            {
                b += 1u;
            }
            t3rt_hist[g][b] += 1u;
        }
        t3rt_current[g] = 0u;
        t3rt_open[g] = 0u;
    }
}

int __t3_enter(unsigned g)
{
    const unsigned id = g < BUSTER_T3RT_MAX_IDS ? g : 0u;
    t3rt_file(id);
    t3rt_open[id] = 1u;
    return 0;
}

int __t3_tick(unsigned g)
{
    const unsigned id = g < BUSTER_T3RT_MAX_IDS ? g : 0u;
    t3rt_current[id] += 1u;
    return 1;
}

__attribute__((destructor)) static void t3rt_dump(void)
{
    const char* const path = getenv("WF_T3_OUT");
    FILE* const out = path != NULL ? fopen(path, "a") : NULL;
    for (unsigned g = 0u; g < BUSTER_T3RT_MAX_IDS && out != NULL; g += 1u)
    {
        t3rt_file(g);
        if (t3rt_execs[g] != 0u)
        {
            fprintf(out, "%u\t%llu\t%llu\t%llu", g, (unsigned long long)t3rt_execs[g], (unsigned long long)t3rt_tests[g],
                    (unsigned long long)t3rt_zero[g]);
            for (uint32_t b = 0u; b < BUSTER_T3RT_BUCKETS; b += 1u)
            {
                fprintf(out, "\t%llu", (unsigned long long)t3rt_hist[g][b]);
            }
            fprintf(out, "\n");
        }
    }
    if (out != NULL)
    {
        fclose(out);
    }
}
