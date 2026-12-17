// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Local stack-slot zero-fill regression suite (#5315): 64 MiB zero-initialized local,
// deep expression live-register preservation (rdi/rcx) across compound literals and GNU
// statement-expressions, 512-byte rep stosq threshold boundaries, partial initializers,
// string-array initializers, and struct arrays.

#include <stddef.h>
#include <stdint.h>

typedef struct ZfBig
{
    uint64_t head;
    uint64_t mid[70];
    uint64_t tail;
} ZfBig;

typedef struct ZfPair
{
    int64_t a;
    int32_t b;
    int16_t c;
    int16_t d;
} ZfPair;

static volatile uint64_t zf_sink = 0u;

static uint64_t zf_opaque(uint64_t x)
{
    zf_sink ^= x;
    return x * UINT64_C(3) + UINT64_C(7);
}

static uint64_t zf_sum_bytes(const unsigned char* p, size_t n)
{
    uint64_t acc = 0u;
    size_t i = 0u;
    while (i + 8u <= n)
    {
        uint64_t w = 0u;
        const unsigned char* q = p + i;
        w = (uint64_t)q[0] | ((uint64_t)q[1] << 8) | ((uint64_t)q[2] << 16) | ((uint64_t)q[3] << 24) |
            ((uint64_t)q[4] << 32) | ((uint64_t)q[5] << 40) | ((uint64_t)q[6] << 48) | ((uint64_t)q[7] << 56);
        acc |= w;
        i += 8u;
    }
    while (i < n)
    {
        acc |= (uint64_t)p[i];
        i += 1u;
    }
    return acc;
}

// Dirty 8 KiB of caller-adjacent stack before each small/medium test so zeroing is actually tested.
void zf_dirty_stack_small(void)
{
    volatile unsigned char poison[8192];
    for (size_t i = 0u; i < sizeof(poison); i += 1u)
    {
        poison[i] = 0xa5u;
    }
    zf_sink ^= poison[0] ^ poison[sizeof(poison) - 1u];
}

// Dirty 64 MiB of stack before zf_check_64m (run on a pthread with >= 72 MiB stack).
void zf_dirty_stack_64m(void)
{
    volatile uint64_t poison[64u * 1024u * 1024u / 8u];
    const size_t n = sizeof(poison) / sizeof(poison[0]);
    for (size_t i = 0u; i < n; i += 512u)
    {
        poison[i] = UINT64_C(0xa5a5a5a5a5a5a5a5);
    }
    poison[n - 1u] = UINT64_C(0x5a5a5a5a5a5a5a5a);
    zf_sink ^= poison[0] ^ poison[n - 1u];
}

// 64 MiB zero-initialized local array: previously failed with `text section overflow`.
uint64_t zf_check_64m(void)
{
    unsigned char b[64u * 1024u * 1024u] = { 0 };
    uint64_t nz = 0u;
    const uint64_t* const w = (const uint64_t*)(const void*)b;
    const size_t nw = sizeof(b) / sizeof(uint64_t);
    for (size_t i = 0u; i < nw; i += 1u)
    {
        nz |= w[i];
    }
    return nz;
}

// Threshold boundary tests: 504 B (threshold - 8), 512 B (threshold), 520 B (threshold + 8),
// plus non-multiple-of-8 sizes (503, 505, 513).
uint64_t zf_check_boundaries(void)
{
    unsigned char b503[503] = { 0 };
    unsigned char b504[504] = { 0 };
    unsigned char b505[505] = { 0 };
    unsigned char b512[512] = { 0 };
    unsigned char b513[513] = { 0 };
    unsigned char b520[520] = { 0 };
    uint64_t res = 0u;
    res |= zf_sum_bytes(b503, sizeof(b503));
    res |= zf_sum_bytes(b504, sizeof(b504));
    res |= zf_sum_bytes(b505, sizeof(b505));
    res |= zf_sum_bytes(b512, sizeof(b512));
    res |= zf_sum_bytes(b513, sizeof(b513));
    res |= zf_sum_bytes(b520, sizeof(b520));
    return res;
}

// Partial initializers, designated indices, string array initializer, and struct array.
uint64_t zf_check_partial_and_structs(uint64_t seed)
{
    unsigned char buf[4096] = { 1u, 2u, [4095] = 9u };
    char str[1024] = "wavefront-5315";
    ZfPair pairs[100] = {
        [0] = { (int64_t)seed, 17, -3, 5 },
        [50] = { -99, 42, 11, -7 },
        [99] = { 123456, -8, 19, 23 },
    };
    uint64_t acc = (uint64_t)buf[0] + (uint64_t)buf[1] * 10u + (uint64_t)buf[4095] * 100u;
    for (size_t i = 2u; i < 4095u; i += 1u)
    {
        if (buf[i] != 0u) acc += 1000000u;
    }
    for (size_t i = 0u; i < 14u; i += 1u)
    {
        acc = acc * 31u + (uint64_t)(unsigned char)str[i];
    }
    for (size_t i = 14u; i < sizeof(str); i += 1u)
    {
        if (str[i] != 0) acc += 2000000u;
    }
    acc += (uint64_t)(pairs[0].a + pairs[0].b + pairs[0].c + pairs[0].d);
    acc += (uint64_t)(pairs[50].a + pairs[50].b + pairs[50].c + pairs[50].d);
    acc += (uint64_t)(pairs[99].a + pairs[99].b + pairs[99].c + pairs[99].d);
    for (size_t i = 1u; i < 99u; i += 1u)
    {
        if (i != 50u)
        {
            acc |= (uint64_t)pairs[i].a | (uint64_t)(uint32_t)pairs[i].b |
                   (uint64_t)(uint16_t)pairs[i].c | (uint64_t)(uint16_t)pairs[i].d;
        }
    }
    return acc;
}

// Deep expression (depth >= 7) keeping live values across wf_sreg[] (including RDI and RCX)
// around a large compound literal (>= 512 B -> rep stosq) and a large GNU statement-expression local.
uint64_t zf_check_deep_expr_clit(uint64_t x, uint64_t sh)
{
    const uint64_t s = sh & 7u;
    const uint64_t r1 =
        (x + 1u) +
        ((x + 2u) +
         ((x + 3u) +
          ((x + 4u) +
           ((x + 5u) +
            ((x + 6u) +
             ((x + 7u) +
              (((ZfBig){ .head = x + 11u, .tail = x + 29u }).head +
               ((ZfBig){ .head = 3u, .tail = 5u }).mid[35] +
               ((ZfBig){ .head = 19u, .tail = 41u }).tail)))))));
    // Force shift (uses CL/RCX) and nested calls alongside deep compound literal.
    const uint64_t r2 =
        zf_opaque(x + 1u) +
        (zf_opaque(x + 2u) +
         (zf_opaque(x + 3u) +
          (zf_opaque(x + 4u) +
           (zf_opaque(x + 5u) +
            ((zf_opaque(x + 6u) << s) +
             (zf_opaque(x + 7u) +
              ((ZfBig){ .head = x * 5u, .tail = x * 9u }).head +
              ((ZfBig){ 0 }).mid[69]))))));
    // Force outer_live propagation through nested subscript expression alongside deep vstk.
    uint64_t tbl[8] = { 101u, 202u, 303u, 404u, 505u, 606u, 707u, 808u };
    const uint64_t r3 =
        (x + 11u) +
        ((x + 12u) +
         ((x + 13u) +
          ((x + 14u) +
           ((x + 15u) +
            tbl[((x + 16u) + (((ZfBig){ .head = x + 1u, .tail = x + 2u }).head + ((ZfBig){ 0 }).mid[10])) & 7u]))));
    return r1 ^ (r2 * UINT64_C(1315423911)) ^ (r3 * UINT64_C(2654435761));
}

uint64_t zf_check_deep_expr_stmt_expr(uint64_t x, uint64_t sh)
{
    const uint64_t s = sh & 7u;
    const uint64_t r =
        zf_opaque(x + 10u) +
        (zf_opaque(x + 20u) +
         (zf_opaque(x + 30u) +
          (zf_opaque(x + 40u) +
           (zf_opaque(x + 50u) +
            ((zf_opaque(x + 60u) << s) +
             (zf_opaque(x + 70u) +
              ({
                  unsigned char local_buf[4096] = { 3u, 5u, [4095] = 13u };
                  uint64_t mid_nz = zf_sum_bytes(local_buf + 2u, 4093u);
                  (uint64_t)local_buf[0] + (uint64_t)local_buf[1] * 10u +
                      (uint64_t)local_buf[4095] * 100u + mid_nz;
              })))))));
    return r;
}
