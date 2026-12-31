// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// SPMD C S2 (#6126, docs/spmd.md): clang main that links lanes.c compiled as the serial clang oracle and as the
// buster-opt SPMD subject. Every width and length 0..129, 255, 256 and 257 runs with arrays ending at PROT_NONE
// pages, so an absent lane's stray access faults; zero length passes the inaccessible page itself. Inputs are
// nonzero so the subject's shift count is in range for active lanes and 100 only for absent ones.
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

typedef struct LanesResult LanesResult;
struct LanesResult
{
    uint64_t sum;
    uint64_t product;
    uint64_t and_bits;
    uint64_t or_bits;
    uint64_t xor_bits;
    uint64_t last;
};

#define BUSTER_LANES_DECL(suffix, T) \
LanesResult lanes_##suffix(T* out, const T* in, int n); \
LanesResult lanes_##suffix##_oracle(T* out, const T* in, int n);

BUSTER_LANES_DECL(u8, uint8_t)
BUSTER_LANES_DECL(u16, uint16_t)
BUSTER_LANES_DECL(u32, uint32_t)
BUSTER_LANES_DECL(u64, uint64_t)

static uint64_t lanes_mix(uint64_t i)
{
    uint64_t v = (i + 1u) * UINT64_C(0x9e3779b97f4a7c15);
    v ^= v >> 29;
    v *= UINT64_C(0xbf58476d1ce4e5b9);
    v ^= v >> 32;
    return v;
}

static int lanes_result_equal(const LanesResult* a, const LanesResult* b)
{
    return a->sum == b->sum && a->product == b->product && a->and_bits == b->and_bits && a->or_bits == b->or_bits && a->xor_bits == b->xor_bits && a->last == b->last;
}

static void lanes_report_result(const char* name, int n, const LanesResult* got, const LanesResult* want)
{
    fprintf(stderr, "lanes %s n=%d return mismatch: got sum=%llx product=%llx and=%llx or=%llx xor=%llx last=%llx\n",
        name, n, (unsigned long long)got->sum, (unsigned long long)got->product, (unsigned long long)got->and_bits,
        (unsigned long long)got->or_bits, (unsigned long long)got->xor_bits, (unsigned long long)got->last);
    fprintf(stderr, "  want sum=%llx product=%llx and=%llx or=%llx xor=%llx last=%llx\n",
        (unsigned long long)want->sum, (unsigned long long)want->product, (unsigned long long)want->and_bits,
        (unsigned long long)want->or_bits, (unsigned long long)want->xor_bits, (unsigned long long)want->last);
}

static void lanes_report_out(const char* name, int n, int index, uint64_t got, uint64_t want)
{
    fprintf(stderr, "lanes %s n=%d out[%d] mismatch: got %#llx want %#llx\n", name, n, index, (unsigned long long)got, (unsigned long long)want);
}

#define BUSTER_LANES_CHECK(suffix, T) \
static int suffix##_check(uint8_t* in_end, uint8_t* out_end) \
{ \
    const char* const name = #suffix; \
    const int extra[3] = { 255, 256, 257 }; \
    T expected[257]; \
    int failed = 0; \
    for (int step = 0; step < 133 && !failed; step += 1) \
    { \
        const int n = step < 130 ? step : extra[step - 130]; \
        const size_t bytes = (size_t)n * sizeof(T); \
        T* const out = (T*)(out_end - bytes); \
        T* const in = (T*)(in_end - bytes); \
        for (int i = 0; i < n; i += 1) \
        { \
            const uint64_t v = lanes_mix((uint64_t)(unsigned)i); \
            const T x = (T)(v ^ (v >> 32)); \
            in[i] = x == (T)0 ? (T)0x5a : x; \
        } \
        if (n > 0) \
        { \
            memset(out, 0xa5, bytes); \
        } \
        const LanesResult oracle = lanes_##suffix##_oracle(out, in, n); \
        if (n > 0) \
        { \
            memcpy(expected, out, bytes); \
            memset(out, 0xa5, bytes); \
        } \
        const LanesResult result = lanes_##suffix(out, in, n); \
        if (!lanes_result_equal(&result, &oracle)) \
        { \
            lanes_report_result(name, n, &result, &oracle); \
            failed = 1; \
        } \
        for (int i = 0; i < n && !failed; i += 1) \
        { \
            if (out[i] != expected[i]) \
            { \
                lanes_report_out(name, n, i, (uint64_t)out[i], (uint64_t)expected[i]); \
                failed = 1; \
            } \
        } \
    } \
    return failed; \
}

BUSTER_LANES_CHECK(u8, uint8_t)
BUSTER_LANES_CHECK(u16, uint16_t)
BUSTER_LANES_CHECK(u32, uint32_t)
BUSTER_LANES_CHECK(u64, uint64_t)

int main(void)
{
    const size_t page = 4096u;
    int status = 1;
    uint8_t* const map = (uint8_t*)mmap(NULL, 4u * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED)
    {
        fprintf(stderr, "lanes: mmap failed\n");
    }
    else
    {
        if (mprotect(map + page, page, PROT_NONE) != 0 || mprotect(map + 3u * page, page, PROT_NONE) != 0)
        {
            fprintf(stderr, "lanes: mprotect failed\n");
        }
        else
        {
            uint8_t* const in_end = map + page;
            uint8_t* const out_end = map + 3u * page;
            int failed = 0;
            failed |= u8_check(in_end, out_end);
            failed |= u16_check(in_end, out_end);
            failed |= u32_check(in_end, out_end);
            failed |= u64_check(in_end, out_end);
            if (!failed)
            {
                printf("lanes: ok\n");
            }
            status = failed;
        }
        munmap(map, 4u * page);
    }
    return status;
}
