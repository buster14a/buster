// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Standalone x86-64 wavefront encoder replay, census, and benchmark harness (#5993).
// Replays pinned per-function machine-op streams (WFEJ0001) or a deterministic multi-function
// synthetic workload across warm, cold-flushed, per-function init, shifting-arena, and
// adaptive-slab regimes while preserving actual function boundaries and verifying output CRCs.
//
// Build (from repo root, using Zen 5 host flags):
//   clang -O3 -march=x86-64-v4 -maes -mgfni -mvaes -mavx512vbmi -mavx512vbmi2 \
//         -mavx512vpopcntdq -mavx512bitalg -mavx512vnni -mtune=znver5 \
//         -Isrc -fwrapv -funsigned-char -fno-strict-aliasing -fno-stack-protector \
//         src/buster/tools/dev/enc_replay.c -lm -o build/enc_replay
//
// Usage:
//   build/enc_replay FILE.wfej [--mode func-reuse|adapt-slab|func-init|func-arena-sim|unit]
//                    [--iters N] [--cold] [--stats] [--no-verify] [--cpu N]
//   build/enc_replay --synth [--mode ...] [--iters N] [--cold] [--stats] [--cpu N]
#define _GNU_SOURCE

#include <inttypes.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <x86intrin.h>

#include <buster/compiler/opt/x86_64/enc.c>
#include <buster/compiler/opt/ir.c>

#define BUSTER_WFEJ_MAGIC UINT64_C(0x313030304A454657)
#define BUSTER_WFEJ_VERSION 1u
#define BUSTER_ENC_REPLAY_FLUSH_BYTES ((size_t)32u << 20)
#define BUSTER_ENC_REPLAY_SLAB_MIN_OPS 128u
#define BUSTER_ENC_REPLAY_SLAB_MAX_OPS 1024u
#define BUSTER_ENC_REPLAY_SLAB_BYTES ((size_t)80u << 10)

typedef struct WfejHeader WfejHeader;
struct WfejHeader
{
    uint64_t magic;
    uint32_t version;
    uint32_t func_count;
    uint32_t total_ops;
    uint32_t total_labels;
    uint32_t total_aligns;
    uint32_t total_eh_queries;
    uint32_t total_bytes;
    uint32_t total_relocs;
    uint32_t total_label_outs;
    uint32_t total_branches;
    uint32_t total_long_branches;
    uint32_t max_func_ops;
    uint32_t max_arena_off;
    uint32_t text_crc32c;
    uint32_t relocs_crc32c;
    uint32_t labels_crc32c;
};

typedef struct WfejFunc WfejFunc;
struct WfejFunc
{
    uint32_t op_off;
    uint32_t op_count;
    uint32_t label_off;
    uint32_t label_count;
    uint32_t align_off;
    uint32_t align_count;
    uint32_t eh_off;
    uint32_t eh_count;
    uint32_t text_off;
    uint32_t expected_bytes;
    uint32_t reloc_off;
    uint32_t expected_reloc_count;
    uint32_t label_out_off;
    uint32_t text_base;
    uint32_t arena_used_before_enc;
    uint32_t expected_branch_count;
    uint32_t expected_long_branches;
    uint32_t expected_relax_rounds;
    uint32_t expected_align_pad_bytes;
    uint32_t flags;
    uint64_t isa;
};

typedef struct WfejStream WfejStream;
struct WfejStream
{
    WfejHeader hdr;
    WfejFunc* funcs;
    WfOptPhysMop* ops;
    uint32_t* label_op;
    WfOptEncAlign* aligns;
    uint32_t* eh_ops;
    uint8_t* expected_text;
    WfOptEncReloc* expected_relocs;
    uint32_t* expected_label_off;
    uint8_t* raw_buf;
    size_t raw_size;
    bool synthetic;
};

typedef enum EncReplayMode
{
    ENC_REPLAY_FUNC_REUSE = 0,
    ENC_REPLAY_ADAPT_SLAB = 1,
    ENC_REPLAY_FUNC_INIT = 2,
    ENC_REPLAY_FUNC_ARENA_SIM = 3,
    ENC_REPLAY_UNIT = 4,
} EncReplayMode;

typedef struct EncUnitStream EncUnitStream;
struct EncUnitStream
{
    WfOptPhysMop* ops;
    uint32_t op_count;
    uint32_t* label_op;
    uint32_t label_count;
};

typedef struct EncReplayOut EncReplayOut;
struct EncReplayOut
{
    uint8_t* text;
    size_t text_cap;
    WfOptEncReloc* relocs;
    uint32_t reloc_cap;
    uint32_t* label_out;
    uint32_t label_out_cap;
    uint32_t* eh_out;
    uint32_t eh_out_cap;
    uint32_t total_bytes;
    uint32_t total_relocs;
    uint32_t text_crc;
    uint32_t reloc_crc;
    uint32_t label_crc;
};

static inline uint64_t enc_replay_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static inline uint64_t enc_replay_rdtscp(void)
{
    unsigned aux = 0u;
    return __rdtscp(&aux);
}

static uint32_t enc_replay_crc32c(uint32_t crc, const void* data, size_t len)
{
    const uint8_t* p = (const uint8_t*)data;
    size_t i = 0u;
    uint64_t c = (uint64_t)~crc;
    while (i + 8u <= len)
    {
        uint64_t v = 0u;
        memcpy(&v, p + i, 8u);
        c = __builtin_ia32_crc32di(c, v);
        i += 8u;
    }
    while (i < len)
    {
        c = __builtin_ia32_crc32qi((uint32_t)c, p[i]);
        i += 1u;
    }
    return (uint32_t)~c;
}

static int enc_replay_cmp_u64(const void* a, const void* b)
{
    const uint64_t x = *(const uint64_t*)a;
    const uint64_t y = *(const uint64_t*)b;
    return (x > y) - (x < y);
}

static void* enc_replay_alloc64(size_t bytes)
{
    const size_t sz = bytes == 0u ? 64u : ((bytes + 63u) & ~(size_t)63u);
    void* p = aligned_alloc(64u, sz);
    if (p != NULL)
    {
        memset(p, 0, sz);
    }
    return p;
}

static bool wfej_load(const char* path, WfejStream* s)
{
    memset(s, 0, sizeof(*s));
    FILE* f = fopen(path, "rb");
    bool ok = f != NULL;
    if (ok)
    {
        (void)fseek(f, 0, SEEK_END);
        const long sz = ftell(f);
        rewind(f);
        ok = sz >= (long)sizeof(WfejHeader);
        if (ok)
        {
            s->raw_size = (size_t)sz;
            s->raw_buf = (uint8_t*)enc_replay_alloc64(s->raw_size);
            ok = s->raw_buf != NULL && fread(s->raw_buf, 1u, s->raw_size, f) == s->raw_size;
        }
        (void)fclose(f);
    }
    if (ok)
    {
        memcpy(&s->hdr, s->raw_buf, sizeof(WfejHeader));
        ok = s->hdr.magic == BUSTER_WFEJ_MAGIC && s->hdr.version == BUSTER_WFEJ_VERSION;
    }
    if (ok)
    {
        size_t pos = (sizeof(WfejHeader) + 63u) & ~(size_t)63u;
        const size_t sz_funcs = (size_t)s->hdr.func_count * sizeof(WfejFunc);
        const size_t sz_ops = (size_t)s->hdr.total_ops * sizeof(WfOptPhysMop);
        const size_t sz_labels = (size_t)s->hdr.total_labels * sizeof(uint32_t);
        const size_t sz_aligns = (size_t)s->hdr.total_aligns * sizeof(WfOptEncAlign);
        const size_t sz_eh = (size_t)s->hdr.total_eh_queries * sizeof(uint32_t);
        const size_t sz_text = (size_t)s->hdr.total_bytes;
        const size_t sz_relocs = (size_t)s->hdr.total_relocs * sizeof(WfOptEncReloc);
        const size_t sz_lout = (size_t)s->hdr.total_label_outs * sizeof(uint32_t);

        s->funcs = (WfejFunc*)(void*)(s->raw_buf + pos);
        pos = (pos + sz_funcs + 63u) & ~(size_t)63u;
        s->ops = (WfOptPhysMop*)(void*)(s->raw_buf + pos);
        pos = (pos + sz_ops + 63u) & ~(size_t)63u;
        s->label_op = (uint32_t*)(void*)(s->raw_buf + pos);
        pos = (pos + sz_labels + 63u) & ~(size_t)63u;
        s->aligns = (WfOptEncAlign*)(void*)(s->raw_buf + pos);
        pos = (pos + sz_aligns + 63u) & ~(size_t)63u;
        s->eh_ops = (uint32_t*)(void*)(s->raw_buf + pos);
        pos = (pos + sz_eh + 63u) & ~(size_t)63u;
        s->expected_text = s->raw_buf + pos;
        pos = (pos + sz_text + 63u) & ~(size_t)63u;
        s->expected_relocs = (WfOptEncReloc*)(void*)(s->raw_buf + pos);
        pos = (pos + sz_relocs + 63u) & ~(size_t)63u;
        s->expected_label_off = (uint32_t*)(void*)(s->raw_buf + pos);
        pos = (pos + sz_lout + 63u) & ~(size_t)63u;
        ok = pos <= s->raw_size;
        if (ok)
        {
            const uint32_t tc = enc_replay_crc32c(0u, s->expected_text, sz_text);
            const uint32_t rc = enc_replay_crc32c(0u, s->expected_relocs, sz_relocs);
            const uint32_t lc = enc_replay_crc32c(0u, s->expected_label_off, sz_lout);
            ok = tc == s->hdr.text_crc32c && rc == s->hdr.relocs_crc32c && lc == s->hdr.labels_crc32c;
        }
    }
    if (!ok)
    {
        free(s->raw_buf);
        memset(s, 0, sizeof(*s));
    }
    return ok;
}

static uint32_t enc_replay_prng(uint64_t* state)
{
    uint64_t x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return (uint32_t)((x * UINT64_C(2685821657736338717)) >> 32);
}

static bool wfej_build_synth(WfejStream* s)
{
    memset(s, 0, sizeof(*s));
    s->synthetic = true;
    const uint32_t fn_count = 512u;
    uint64_t rng = UINT64_C(0x5993C0DE12345678);
    uint32_t* fn_ops = (uint32_t*)calloc(fn_count, sizeof(uint32_t));
    uint32_t* fn_lbls = (uint32_t*)calloc(fn_count, sizeof(uint32_t));
    bool ok = fn_ops != NULL && fn_lbls != NULL;
    uint32_t total_ops = 0u;
    uint32_t total_lbls = 0u;
    uint32_t max_ops = 0u;
    if (ok)
    {
        static const uint32_t sizes[16] = { 12u, 22u, 36u, 48u, 60u, 78u, 96u, 118u, 144u, 192u, 240u, 320u, 480u, 720u, 960u, 1600u };
        for (uint32_t fi = 0u; fi < fn_count; fi += 1u)
        {
            const uint32_t r = enc_replay_prng(&rng) & 15u;
            const uint32_t n = sizes[r] + (enc_replay_prng(&rng) & 15u);
            const uint32_t nl = n / 12u + 2u;
            fn_ops[fi] = n;
            fn_lbls[fi] = nl;
            total_ops += n;
            total_lbls += nl;
            if (n > max_ops)
            {
                max_ops = n;
            }
        }
        s->funcs = (WfejFunc*)enc_replay_alloc64((size_t)fn_count * sizeof(WfejFunc));
        s->ops = (WfOptPhysMop*)enc_replay_alloc64((size_t)total_ops * sizeof(WfOptPhysMop));
        s->label_op = (uint32_t*)enc_replay_alloc64((size_t)total_lbls * sizeof(uint32_t));
        ok = s->funcs != NULL && s->ops != NULL && s->label_op != NULL;
    }
    if (ok)
    {
        uint32_t op_pos = 0u;
        uint32_t lbl_pos = 0u;
        uint32_t max_arena = 0u;
        for (uint32_t fi = 0u; fi < fn_count; fi += 1u)
        {
            const uint32_t n = fn_ops[fi];
            const uint32_t nl = fn_lbls[fi];
            const uint32_t arena_off = (n * 96u + 4096u) & ~63u;
            if (arena_off > max_arena)
            {
                max_arena = arena_off;
            }
            s->funcs[fi] = (WfejFunc){
                .op_off = op_pos,
                .op_count = n,
                .label_off = lbl_pos,
                .label_count = nl,
                .arena_used_before_enc = arena_off,
                .isa = 0u,
            };
            for (uint32_t li = 0u; li < nl; li += 1u)
            {
                s->label_op[lbl_pos + li] = (li * (n - 1u)) / nl;
            }
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                const uint32_t k = enc_replay_prng(&rng);
                const uint8_t dreg = (uint8_t)(k & 7u);
                const uint8_t sreg = (uint8_t)((k >> 3) & 7u);
                WfOptPhysMop m = { 0 };
                m.dst_reg = BUSTER_WF_B2_REG_NONE;
                m.src0_reg = BUSTER_WF_B2_REG_NONE;
                m.src1_reg = BUSTER_WF_B2_REG_NONE;
                m.idx_reg = BUSTER_WF_B2_REG_NONE;
                if (i + 1u == n)
                {
                    m.op = WF_MOP2_RET;
                    m.width = 8u;
                }
                else if ((k & 7u) == 0u)
                {
                    const bool is_jcc = ((k >> 8) & 3u) != 0u;
                    const uint32_t tgt_lbl = (k >> 10) % nl;
                    m.op = is_jcc ? WF_MOP2_JCC : WF_MOP2_JMP;
                    m.width = 8u;
                    m.cc_scale = is_jcc ? (uint8_t)((k >> 16) & 15u) : 0u;
                    m.disp = (int32_t)tgt_lbl;
                }
                else if ((k & 15u) == 1u)
                {
                    m.op = WF_MOP2_CALL_REL;
                    m.width = 8u;
                    m.imm32 = (int32_t)(1u + (k & 63u));
                }
                else if ((k & 3u) == 1u)
                {
                    m.op = WF_MOP2_LOAD;
                    m.width = (k & 32u) != 0u ? 8u : 4u;
                    m.flags = BUSTER_WF_PMOP_F_HAS_MEM;
                    m.dst_reg = dreg;
                    m.src0_reg = sreg;
                    m.disp = (int32_t)((int8_t)(k >> 8));
                }
                else if ((k & 3u) == 2u)
                {
                    m.op = WF_MOP2_ADD_RR;
                    m.width = (k & 64u) != 0u ? 8u : 4u;
                    m.dst_reg = dreg;
                    m.src0_reg = dreg;
                    m.src1_reg = sreg;
                }
                else
                {
                    m.op = WF_MOP2_MOV_RI32;
                    m.width = 4u;
                    m.flags = BUSTER_WF_PMOP_F_HAS_IMM;
                    m.dst_reg = dreg;
                    m.disp = (int32_t)(k >> 4);
                }
                s->ops[op_pos + i] = m;
            }
            op_pos += n;
            lbl_pos += nl;
        }
        s->hdr = (WfejHeader){
            .magic = BUSTER_WFEJ_MAGIC,
            .version = BUSTER_WFEJ_VERSION,
            .func_count = fn_count,
            .total_ops = total_ops,
            .total_labels = total_lbls,
            .total_bytes = total_ops * 15u,
            .total_relocs = total_ops,
            .max_func_ops = max_ops,
            .max_arena_off = max_arena,
        };
    }
    free(fn_ops);
    free(fn_lbls);
    if (!ok)
    {
        free(s->funcs);
        free(s->ops);
        free(s->label_op);
        memset(s, 0, sizeof(*s));
    }
    return ok;
}

static void wfej_free(WfejStream* s)
{
    if (s->synthetic)
    {
        free(s->funcs);
        free(s->ops);
        free(s->label_op);
    }
    else
    {
        free(s->raw_buf);
    }
    memset(s, 0, sizeof(*s));
}

static void enc_replay_print_stats(const WfejStream* s)
{
    const WfejHeader* const h = &s->hdr;
    static const uint32_t bounds[10] = { 8u, 16u, 32u, 64u, 128u, 256u, 512u, 1024u, 4096u, UINT32_MAX };
    uint32_t b_fns[10] = { 0 };
    uint64_t b_ops[10] = { 0 };
    uint64_t total_batches64 = 0u;
    uint64_t sum_base_bytes = 0u;
    uint64_t sum_adapt_overflow_bytes = 0u;
    uint32_t fns_le_128 = 0u;
    uint32_t fns_le_1024 = 0u;
    uint32_t fns_gt_1024 = 0u;
    uint32_t fns_zero_br = 0u;
    uint32_t fns_all_short = 0u;
    uint32_t fns_has_long = 0u;
    uint32_t fns_long_le_63 = 0u;

    for (uint32_t fi = 0u; fi < h->func_count; fi += 1u)
    {
        const WfejFunc* const fn = &s->funcs[fi];
        for (uint32_t bi = 0u; bi < 10u; bi += 1u)
        {
            if (fn->op_count <= bounds[bi])
            {
                b_fns[bi] += 1u;
                b_ops[bi] += fn->op_count;
                break;
            }
        }
        const uint32_t batches64 = (fn->op_count + 63u) / 64u;
        total_batches64 += batches64;
        const size_t init_batches = (size_t)fn->op_count / 64u + 2u;
        const size_t init_n = init_batches * 64u;
        const size_t init_bstride = (init_batches + 8u) & ~(size_t)7u;
        const uint64_t base_work = (uint64_t)(init_batches * BUSTER_WF_ENC_LANE_BYTES + (7u * init_n + init_batches) * 4u + 5u * init_bstride * 8u);
        const uint64_t reloc_bytes = (uint64_t)(((size_t)fn->op_count + 1u) * sizeof(WfOptEncReloc));
        sum_base_bytes += base_work + reloc_bytes;
        if (fn->op_count <= BUSTER_ENC_REPLAY_SLAB_MIN_OPS)
        {
            fns_le_128 += 1u;
        }
        if (fn->op_count <= BUSTER_ENC_REPLAY_SLAB_MAX_OPS)
        {
            fns_le_1024 += 1u;
        }
        else
        {
            const uint64_t head_work = (uint64_t)(init_batches * BUSTER_WF_ENC_LANE_BYTES + (6u * init_n + init_batches) * 4u + init_n + 5u * init_bstride * 8u);
            sum_adapt_overflow_bytes += head_work + reloc_bytes;
            fns_gt_1024 += 1u;
        }
        if (!s->synthetic)
        {
            if (fn->expected_branch_count == 0u)
            {
                fns_zero_br += 1u;
            }
            else if (fn->expected_long_branches == 0u)
            {
                fns_all_short += 1u;
            }
            else
            {
                fns_has_long += 1u;
                if (fn->expected_branch_count <= 63u)
                {
                    fns_long_le_63 += 1u;
                }
            }
        }
    }

    printf("=== Encoder Stream Statistics ===\n");
    printf("Functions:           %u (<=128 ops: %u = %.1f%%, <=1024 ops: %u = %.1f%%, >1024: %u)\n",
           h->func_count, fns_le_128, 100.0 * (double)fns_le_128 / (double)h->func_count,
           fns_le_1024, 100.0 * (double)fns_le_1024 / (double)h->func_count, fns_gt_1024);
    printf("Total ops:           %u (avg %.2f ops/fn, max %u)\n",
           h->total_ops, (double)h->total_ops / (double)h->func_count, h->max_func_ops);
    printf("64-wide batches:     %" PRIu64 " (active occupancy=%.1f%%)\n",
           total_batches64, 100.0 * (double)h->total_ops / (double)(total_batches64 * 64u));
    printf("Arena churn (work+reloc): Base=%.2f MiB (%.1f B/op) vs AdaptSlab overflow=%.2f MiB (%.1f%% reduction)\n",
           (double)sum_base_bytes / 1048576.0, (double)sum_base_bytes / (double)h->total_ops,
           (double)sum_adapt_overflow_bytes / 1048576.0,
           100.0 * (1.0 - (double)sum_adapt_overflow_bytes / (double)sum_base_bytes));
    if (!s->synthetic)
    {
        printf("Total bytes/relocs:  %u B (%.2f B/op), %u relocs, %u branches (%u long)\n",
               h->total_bytes, (double)h->total_bytes / (double)h->total_ops,
               h->total_relocs, h->total_branches, h->total_long_branches);
        printf("Branch regimes:      zero=%u, all-short=%u, has-long=%u (long with nbr<=63: %u = %.1f%%)\n",
               fns_zero_br, fns_all_short, fns_has_long, fns_long_le_63,
               fns_has_long != 0u ? 100.0 * (double)fns_long_le_63 / (double)fns_has_long : 0.0);
    }
    for (uint32_t bi = 0u; bi < 10u; bi += 1u)
    {
        const uint32_t lo = bi == 0u ? 0u : bounds[bi - 1u] + 1u;
        if (bounds[bi] == UINT32_MAX)
        {
            printf("  > 4096 ops:        %5u fns (%5.1f%%), %7" PRIu64 " ops (%5.1f%%)\n",
                   b_fns[bi], 100.0 * (double)b_fns[bi] / (double)h->func_count,
                   b_ops[bi], 100.0 * (double)b_ops[bi] / (double)h->total_ops);
        }
        else
        {
            printf("  %4u..%-4u ops:    %5u fns (%5.1f%%), %7" PRIu64 " ops (%5.1f%%)\n",
                   lo, bounds[bi], b_fns[bi], 100.0 * (double)b_fns[bi] / (double)h->func_count,
                   b_ops[bi], 100.0 * (double)b_ops[bi] / (double)h->total_ops);
        }
    }
}

static bool enc_replay_build_unit(const WfejStream* s, EncUnitStream* u)
{
    memset(u, 0, sizeof(*u));
    u->op_count = s->hdr.total_ops;
    u->label_count = s->hdr.total_labels;
    u->ops = (WfOptPhysMop*)enc_replay_alloc64((size_t)u->op_count * sizeof(WfOptPhysMop));
    u->label_op = (uint32_t*)enc_replay_alloc64(((size_t)u->label_count + 1u) * sizeof(uint32_t));
    const bool ok = u->ops != NULL && u->label_op != NULL;
    if (ok)
    {
        memcpy(u->ops, s->ops, (size_t)u->op_count * sizeof(WfOptPhysMop));
        for (uint32_t fi = 0u; fi < s->hdr.func_count; fi += 1u)
        {
            const WfejFunc* const fn = &s->funcs[fi];
            for (uint32_t li = 0u; li < fn->label_count; li += 1u)
            {
                u->label_op[fn->label_off + li] = fn->op_off + s->label_op[fn->label_off + li];
            }
            for (uint32_t i = 0u; i < fn->op_count; i += 1u)
            {
                WfOptPhysMop* const m = &u->ops[fn->op_off + i];
                if (m->op == WF_MOP2_JMP || m->op == WF_MOP2_JCC || m->op == WF_MACH_LEA_LABEL)
                {
                    m->disp += (int32_t)fn->label_off;
                }
            }
        }
    }
    else
    {
        free(u->ops);
        free(u->label_op);
        memset(u, 0, sizeof(*u));
    }
    return ok;
}

static bool enc_replay_run_pass(const WfejStream* s, const EncUnitStream* unit, EncReplayMode mode,
                                WfOptIrArena* arena, WfOptEncWork* work, uint8_t* slab_base,
                                EncReplayOut* out, bool do_verify)
{
    bool ok = true;
    uint32_t total_bytes = 0u;
    uint32_t total_relocs = 0u;
    uint32_t text_crc = 0u;
    uint32_t reloc_crc = 0u;
    uint32_t label_crc = 0u;

    if (mode == ENC_REPLAY_UNIT)
    {
        const WfOptEncJob job = {
            .ops = unit->ops,
            .op_count = unit->op_count,
            .label_count = unit->label_count,
            .label_op = unit->label_op,
            .out = out->text,
            .out_cap = (uint32_t)out->text_cap,
            .relocs = out->relocs,
            .reloc_cap = out->reloc_cap,
            .isa = s->hdr.func_count != 0u ? s->funcs[0].isa : 0u,
        };
        const WfOptEncResult r = wf_opt_enc_job(&job, work);
        ok = r.status == WF_ENC_OK;
        total_bytes = r.bytes;
        total_relocs = r.reloc_count;
    }
    else
    {
        uint32_t slab_cap = 0u;
        WfOptEncWork slab_work;
        memset(&slab_work, 0, sizeof(slab_work));
        slab_work.arena = arena;
        uint32_t text_pos = 0u;
        uint32_t reloc_pos = 0u;
        for (uint32_t fi = 0u; fi < s->hdr.func_count && ok; fi += 1u)
        {
            const WfejFunc* const fn = &s->funcs[fi];
            WfOptEncWork local_work;
            WfOptEncWork* w = work;
            if (mode == ENC_REPLAY_ADAPT_SLAB)
            {
                if (fn->op_count <= BUSTER_ENC_REPLAY_SLAB_MAX_OPS)
                {
                    if (fn->op_count > slab_cap)
                    {
                        uint32_t cap = BUSTER_ENC_REPLAY_SLAB_MIN_OPS;
                        while (cap < fn->op_count && cap < BUSTER_ENC_REPLAY_SLAB_MAX_OPS)
                        {
                            cap <<= 1;
                        }
                        WfOptIrArena sub = {
                            .base = slab_base,
                            .cap = BUSTER_ENC_REPLAY_SLAB_BYTES,
                            .used = 0u,
                            .high_water = 0u,
                            .owned = false,
                        };
                        ok = wf_opt_enc_work_init(&slab_work, &sub, cap);
                        slab_work.arena = arena;
                        slab_cap = ok ? cap : 0u;
                    }
                    w = &slab_work;
                }
                else
                {
                    arena->used = (size_t)fn->arena_used_before_enc;
                    ok = wf_opt_enc_work_init(&local_work, arena, fn->op_count);
                    w = &local_work;
                }
            }
            else if (mode == ENC_REPLAY_FUNC_INIT)
            {
                arena->used = 0u;
                ok = wf_opt_enc_work_init(&local_work, arena, fn->op_count);
                w = &local_work;
            }
            else if (mode == ENC_REPLAY_FUNC_ARENA_SIM)
            {
                arena->used = (size_t)fn->arena_used_before_enc;
                ok = wf_opt_enc_work_init(&local_work, arena, fn->op_count);
                w = &local_work;
            }
            if (ok)
            {
                const bool need_lout = (fn->flags & 1u) != 0u;
                const uint32_t t_off = s->synthetic ? text_pos : fn->text_off;
                const uint32_t r_off = s->synthetic ? reloc_pos : fn->reloc_off;
                const WfOptEncJob job = {
                    .ops = s->ops + fn->op_off,
                    .op_count = fn->op_count,
                    .label_count = fn->label_count,
                    .label_op = fn->label_count != 0u ? (s->label_op + fn->label_off) : NULL,
                    .label_off = need_lout ? (out->label_out + fn->label_out_off) : NULL,
                    .out = out->text + t_off,
                    .out_cap = (uint32_t)(out->text_cap - t_off),
                    .text_base = fn->text_base,
                    .relocs = out->relocs + r_off,
                    .reloc_cap = out->reloc_cap - r_off,
                    .aligns = fn->align_count != 0u ? (s->aligns + fn->align_off) : NULL,
                    .align_count = fn->align_count,
                    .isa = fn->isa,
                };
                const WfOptEncResult r = wf_opt_enc_job(&job, w);
                ok = r.status == WF_ENC_OK;
                if (ok && do_verify && !s->synthetic)
                {
                    ok = r.bytes == fn->expected_bytes && r.reloc_count == fn->expected_reloc_count;
                }
                if (ok && do_verify)
                {
                    text_crc = enc_replay_crc32c(text_crc, out->text + t_off, r.bytes);
                    reloc_crc = enc_replay_crc32c(reloc_crc, out->relocs + r_off, (size_t)r.reloc_count * sizeof(WfOptEncReloc));
                    if (need_lout)
                    {
                        label_crc = enc_replay_crc32c(label_crc, out->label_out + fn->label_out_off, (size_t)fn->label_count * sizeof(uint32_t));
                    }
                }
                total_bytes += r.bytes;
                total_relocs += r.reloc_count;
                text_pos += r.bytes;
                reloc_pos += r.reloc_count;
            }
        }
        if (ok && do_verify && !s->synthetic)
        {
            ok = total_bytes == s->hdr.total_bytes && total_relocs == s->hdr.total_relocs &&
                 memcmp(out->text, s->expected_text, s->hdr.total_bytes) == 0 &&
                 memcmp(out->relocs, s->expected_relocs, (size_t)s->hdr.total_relocs * sizeof(WfOptEncReloc)) == 0 &&
                 memcmp(out->label_out, s->expected_label_off, (size_t)s->hdr.total_label_outs * sizeof(uint32_t)) == 0;
        }
    }
    out->total_bytes = total_bytes;
    out->total_relocs = total_relocs;
    out->text_crc = text_crc;
    out->reloc_crc = reloc_crc;
    out->label_crc = label_crc;
    return ok;
}

static const char* enc_replay_mode_name(EncReplayMode mode)
{
    const char* name = "func-reuse";
    if (mode == ENC_REPLAY_ADAPT_SLAB)
    {
        name = "adapt-slab";
    }
    else if (mode == ENC_REPLAY_FUNC_INIT)
    {
        name = "func-init";
    }
    else if (mode == ENC_REPLAY_FUNC_ARENA_SIM)
    {
        name = "func-arena-sim";
    }
    else if (mode == ENC_REPLAY_UNIT)
    {
        name = "unit";
    }
    return name;
}

int main(int argc, char** argv)
{
    int rc = 0;
    const char* path = NULL;
    bool use_synth = false;
    EncReplayMode mode = ENC_REPLAY_FUNC_REUSE;
    uint32_t iters = 15u;
    bool cold = false;
    bool do_stats = false;
    bool do_verify = true;
    int pin_cpu = 0;
    bool bad_args = false;

    for (int i = 1; i < argc && !bad_args; i += 1)
    {
        if (strcmp(argv[i], "--stats") == 0)
        {
            do_stats = true;
        }
        else if (strcmp(argv[i], "--synth") == 0)
        {
            use_synth = true;
        }
        else if (strcmp(argv[i], "--cold") == 0)
        {
            cold = true;
            iters = 1u;
        }
        else if (strcmp(argv[i], "--no-verify") == 0)
        {
            do_verify = false;
        }
        else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc)
        {
            i += 1;
            if (strcmp(argv[i], "func-reuse") == 0)
            {
                mode = ENC_REPLAY_FUNC_REUSE;
            }
            else if (strcmp(argv[i], "adapt-slab") == 0)
            {
                mode = ENC_REPLAY_ADAPT_SLAB;
            }
            else if (strcmp(argv[i], "func-init") == 0)
            {
                mode = ENC_REPLAY_FUNC_INIT;
            }
            else if (strcmp(argv[i], "func-arena-sim") == 0)
            {
                mode = ENC_REPLAY_FUNC_ARENA_SIM;
            }
            else if (strcmp(argv[i], "unit") == 0)
            {
                mode = ENC_REPLAY_UNIT;
            }
            else
            {
                fprintf(stderr, "enc_replay: unknown mode: %s\n", argv[i]);
                bad_args = true;
            }
        }
        else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc)
        {
            iters = (uint32_t)strtoul(argv[++i], NULL, 10);
        }
        else if (strcmp(argv[i], "--cpu") == 0 && i + 1 < argc)
        {
            pin_cpu = atoi(argv[++i]);
        }
        else if (argv[i][0] != '-')
        {
            path = argv[i];
        }
        else
        {
            fprintf(stderr, "enc_replay: unknown arg: %s\n", argv[i]);
            bad_args = true;
        }
    }

    if (bad_args || (!use_synth && path == NULL))
    {
        fprintf(stderr,
                "usage: enc_replay FILE.wfej|--synth [--mode func-reuse|adapt-slab|func-init|func-arena-sim|unit]\n"
                "                  [--iters N] [--cold] [--stats] [--no-verify] [--cpu N]\n");
        rc = 2;
    }
    else
    {
        if (pin_cpu >= 0)
        {
            cpu_set_t set;
            CPU_ZERO(&set);
            CPU_SET(pin_cpu, &set);
            (void)sched_setaffinity(0, sizeof(set), &set);
        }
        WfejStream s;
        const bool loaded = use_synth ? wfej_build_synth(&s) : wfej_load(path, &s);
        if (!loaded)
        {
            fprintf(stderr, "enc_replay: failed to load stream\n");
            rc = 1;
        }
        else
        {
            if (do_stats)
            {
                enc_replay_print_stats(&s);
            }
            if (iters > 0u)
            {
                EncUnitStream unit;
                memset(&unit, 0, sizeof(unit));
                bool ok = mode != ENC_REPLAY_UNIT || enc_replay_build_unit(&s, &unit);
                const size_t arena_sz =
                    (size_t)s.hdr.max_arena_off + (size_t)(mode == ENC_REPLAY_UNIT ? s.hdr.total_ops : s.hdr.max_func_ops) * 80u + ((size_t)16u << 20);
                WfOptIrArena arena;
                WfOptEncWork work;
                memset(&arena, 0, sizeof(arena));
                memset(&work, 0, sizeof(work));
                uint8_t* slab_base = (uint8_t*)enc_replay_alloc64(BUSTER_ENC_REPLAY_SLAB_BYTES);
                ok = ok && slab_base != NULL && wf_opt_ir_arena_init_ex(&arena, arena_sz, false);
                if (ok && (mode == ENC_REPLAY_FUNC_REUSE || mode == ENC_REPLAY_UNIT))
                {
                    ok = wf_opt_enc_work_init(&work, &arena, mode == ENC_REPLAY_UNIT ? s.hdr.total_ops : s.hdr.max_func_ops);
                }
                EncReplayOut out;
                memset(&out, 0, sizeof(out));
                out.text_cap = (size_t)s.hdr.total_bytes + 4096u;
                out.reloc_cap = s.hdr.total_relocs + 256u;
                out.label_out_cap = s.hdr.total_label_outs + 256u;
                out.eh_out_cap = s.hdr.total_eh_queries + 64u;
                out.text = (uint8_t*)enc_replay_alloc64(out.text_cap);
                out.relocs = (WfOptEncReloc*)enc_replay_alloc64((size_t)out.reloc_cap * sizeof(WfOptEncReloc));
                out.label_out = (uint32_t*)enc_replay_alloc64((size_t)out.label_out_cap * sizeof(uint32_t));
                out.eh_out = (uint32_t*)enc_replay_alloc64((size_t)out.eh_out_cap * sizeof(uint32_t));
                uint64_t* t_ns = (uint64_t*)calloc(iters, sizeof(uint64_t));
                uint64_t* t_tsc = (uint64_t*)calloc(iters, sizeof(uint64_t));
                uint8_t* flush_buf = cold ? (uint8_t*)enc_replay_alloc64(BUSTER_ENC_REPLAY_FLUSH_BYTES) : NULL;
                ok = ok && out.text != NULL && out.relocs != NULL && out.label_out != NULL && out.eh_out != NULL &&
                     t_ns != NULL && t_tsc != NULL && (!cold || flush_buf != NULL);

                uint32_t ref_text_crc = 0u;
                uint32_t ref_reloc_crc = 0u;
                if (ok && !cold)
                {
                    ok = enc_replay_run_pass(&s, &unit, mode, &arena, &work, slab_base, &out, do_verify);
                    ref_text_crc = out.text_crc;
                    ref_reloc_crc = out.reloc_crc;
                }
                for (uint32_t it = 0u; it < iters && ok; it += 1u)
                {
                    if (cold)
                    {
                        memset(flush_buf, (int)(it + 1u), BUSTER_ENC_REPLAY_FLUSH_BYTES);
                    }
                    const uint64_t c0 = enc_replay_rdtscp();
                    const uint64_t n0 = enc_replay_now_ns();
                    ok = enc_replay_run_pass(&s, &unit, mode, &arena, &work, slab_base, &out, false);
                    const uint64_t n1 = enc_replay_now_ns();
                    const uint64_t c1 = enc_replay_rdtscp();
                    t_ns[it] = n1 - n0;
                    t_tsc[it] = c1 - c0;
                }
                if (ok && do_verify)
                {
                    ok = enc_replay_run_pass(&s, &unit, mode, &arena, &work, slab_base, &out, true);
                    if (ok && !cold && s.synthetic)
                    {
                        ok = out.text_crc == ref_text_crc && out.reloc_crc == ref_reloc_crc;
                    }
                }
                if (ok)
                {
                    qsort(t_ns, iters, sizeof(uint64_t), enc_replay_cmp_u64);
                    qsort(t_tsc, iters, sizeof(uint64_t), enc_replay_cmp_u64);
                    const double ops = (double)s.hdr.total_ops;
                    const uint64_t med_ns = t_ns[iters / 2u];
                    const uint64_t min_ns = t_ns[0];
                    const uint64_t med_tsc = t_tsc[iters / 2u];
                    const uint64_t min_tsc = t_tsc[0];
                    printf("[replay] mode=%-14s state=%-4s ops=%u fns=%u bytes=%u relocs=%u | "
                           "med=%.1f us (min=%.1f us) %.2f ns/op | tsc_med=%.3f M (%.2f tsc/op, min=%.2f) | verify=%s\n",
                           enc_replay_mode_name(mode), cold ? "cold" : "warm",
                           s.hdr.total_ops, s.hdr.func_count, out.total_bytes, out.total_relocs,
                           (double)med_ns / 1e3, (double)min_ns / 1e3, (double)med_ns / ops,
                           (double)med_tsc / 1e6, (double)med_tsc / ops, (double)min_tsc / ops,
                           do_verify ? "PASS" : "SKIP");
                }
                else
                {
                    fprintf(stderr, "enc_replay: encode or verify FAILED\n");
                    rc = 1;
                }
                free(flush_buf);
                free(t_tsc);
                free(t_ns);
                free(out.eh_out);
                free(out.label_out);
                free(out.relocs);
                free(out.text);
                free(slab_base);
                wf_opt_ir_arena_destroy(&arena);
                free(unit.ops);
                free(unit.label_op);
            }
            wfej_free(&s);
        }
    }
    return rc;
}
