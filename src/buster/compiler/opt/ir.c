// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path provisional SSA IR core (#5520, #5523 Opt-2.1):
//   - Persistent generation-stamped mmap arena (O(1) reset, zero per-fn memset/THP churn).
//   - Iterative Tarjan SCC acyclic fast-path detector + independent leaf detector.
//   - Iterative Cooper-Harvey-Kennedy dominators + iterative O(1) Euler tour.
//   - Sound 2-tier iterative SSA builder (#4337 dominance-frontier fix across irreducible CFGs).
//   - Neutral canonical binary dump/load (with a version and a hardware CRC32C) for B1 -> B2 handoff.
// Zero recursion, single return per function, zero goto, zero extra glibc calls.
#pragma once

#include <buster/isa.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef MAP_ANONYMOUS
#include <sys/mman.h>
#endif
#include <buster/compiler/opt/ir.h>

#if defined(BUSTER_WF_OPT_TEST_METRICS) && BUSTER_WF_OPT_TEST_METRICS
typedef struct WfOptWorkMetrics WfOptWorkMetrics;
struct WfOptWorkMetrics
{
    uint64_t cfg_edges_walked;
    uint64_t dom_fixpoint_iters;
    uint64_t dom_pred_scans;
    uint64_t dom_intersect_steps;
    uint64_t df_walk_steps;
    uint64_t df_edges_emitted;
    uint64_t idf_worklist_pops;
    uint64_t idf_df_edges_scanned;
    uint64_t phi_count;
    uint64_t phi_args_total;
    uint64_t rename_blocks;
    uint64_t rename_phi_fills;
    uint64_t tarjan_steps;
    uint64_t verify_insts_checked;
    uint64_t verify_edges_checked;
    uint64_t verify_phi_args_checked;
    uint64_t home_count;
    uint64_t home_writes_emitted;
    uint64_t verify_home_writes_checked;
    uint64_t ssa_scratch_peak_bytes;
    uint64_t verify_scratch_peak_bytes;
    uint64_t statement_looks; // how often 64 tokens were searched for a statement's end (wf_sink_no_constant_cold)
    uint64_t unread_functions; // how many functions -O0's reader reads as well (WfB1FnCtx.unread)
};
static WfOptWorkMetrics wf_opt_test_metrics;
static inline void wf_opt_metric_max_u64(uint64_t* dst, uint64_t val)
{
    if (val > *dst)
    {
        *dst = val;
    }
}
#define BUSTER_WF_OPT_METRIC_ADD(field, delta) (wf_opt_test_metrics.field += (uint64_t)(delta))
#define BUSTER_WF_OPT_METRIC_MAX(field, val) wf_opt_metric_max_u64(&wf_opt_test_metrics.field, (uint64_t)(val))
#else
#define BUSTER_WF_OPT_METRIC_ADD(field, delta) ((void)0)
#define BUSTER_WF_OPT_METRIC_MAX(field, val) ((void)0)
#endif

#ifndef BUSTER_LIKELY
#define BUSTER_LIKELY(x) __builtin_expect(!!(x), 1)
#endif
#ifndef BUSTER_UNLIKELY
#define BUSTER_UNLIKELY(x) __builtin_expect(!!(x), 0)
#endif
#ifndef BUSTER_WF_COLD
#define BUSTER_WF_COLD __attribute__((noinline, cold))
#endif
#if defined(__clang__) && defined(__x86_64__)
#define BUSTER_WF_OPT_SSA_HOT __attribute__((noinline, section(".text.wf_opt_ssa")))
#define BUSTER_WF_OPT_SSA_OS __attribute__((noinline, section(".text.wf_opt_ssa"), minsize))
#define BUSTER_WF_OPT_SSA_COLD_OZ __attribute__((noinline, cold, minsize))
#if defined(__ELF__)
#define BUSTER_WF_OPT_SSA_PROMO_COLD __attribute__((noinline, cold, preserve_most, aligned(16), section(".wf_opt_agg")))
#define BUSTER_WF_OPT_SSA_SCAL_COLD __attribute__((noinline, cold, preserve_most, aligned(16), section(".wf_opt_promo_s")))
#define BUSTER_WF_OPT_SSA_SCAL_OZ __attribute__((noinline, cold, preserve_most, minsize, aligned(16), section(".wf_opt_promo_s")))
#else
#define BUSTER_WF_OPT_SSA_PROMO_COLD __attribute__((noinline, cold, preserve_most))
#define BUSTER_WF_OPT_SSA_SCAL_COLD __attribute__((noinline, cold, preserve_most))
#define BUSTER_WF_OPT_SSA_SCAL_OZ __attribute__((noinline, cold, preserve_most, minsize))
#endif
#else
#define BUSTER_WF_OPT_SSA_HOT __attribute__((noinline))
#define BUSTER_WF_OPT_SSA_OS __attribute__((noinline))
#define BUSTER_WF_OPT_SSA_COLD_OZ BUSTER_WF_COLD
#define BUSTER_WF_OPT_SSA_PROMO_COLD BUSTER_WF_COLD
#define BUSTER_WF_OPT_SSA_SCAL_COLD BUSTER_WF_COLD
#define BUSTER_WF_OPT_SSA_SCAL_OZ BUSTER_WF_COLD
#endif

// Set to 1 for wf_gates' sanitized buster-opt: each of the module's tables starts with one element, so that it moves again and again
// in any unit, and not only in the largest (#6396). With BUSTER_WF_OPT_USUAL_TABLES in the environment they start as large as in any other build (#6460).
#ifndef BUSTER_WF_OPT_SMALL_TABLES
#define BUSTER_WF_OPT_SMALL_TABLES 0
#endif

// In that build a table can be refused more room, as if the arena had none: BUSTER_WF_OPT_FAIL_GROWTH=once has unit K refused its K-th
// growth, and =on that and all behind it. A line for each says which table it was, whose size CAP is.
#if BUSTER_WF_OPT_SMALL_TABLES
static uint32_t wf_opt_growth_unit;
static uint32_t wf_opt_growth_count;
static bool wf_opt_growth_fails(const WfOptModule* mod, const uint32_t* cap)
{
    const char* const how = getenv("BUSTER_WF_OPT_FAIL_GROWTH");
    wf_opt_growth_count += 1u;
    const bool fails = how != NULL && (wf_opt_growth_count == wf_opt_growth_unit || (wf_opt_growth_count > wf_opt_growth_unit && strcmp(how, "on") == 0));
    if (fails)
    {
        fprintf(stderr, "refused growth %u of unit %u: %s\n", wf_opt_growth_count, wf_opt_growth_unit,
                cap == &mod->sym_cap     ? "symbols"
                : cap == &mod->str_cap   ? "names"
                : cap == &mod->data_cap  ? "data"
                : cap == &mod->reloc_cap ? "relocations"
                : cap == &mod->param_cap ? "parameters"
                                         : "places");
    }
    return fails;
}
#else
static inline bool wf_opt_growth_fails(const WfOptModule* mod, const uint32_t* cap)
{
    (void)mod;
    (void)cap;
    return false;
}
#endif

// Under ASan nothing may touch a table that has moved, until its arena is used anew.
#if defined(BUSTER_WF_HAS_ASAN) && BUSTER_WF_HAS_ASAN
#define BUSTER_WF_OPT_POISON(at, bytes) __asan_poison_memory_region((at), (bytes))
#define BUSTER_WF_OPT_UNPOISON(at, bytes) __asan_unpoison_memory_region((at), (bytes))
#else
#define BUSTER_WF_OPT_POISON(at, bytes) ((void)(at), (void)(bytes))
#define BUSTER_WF_OPT_UNPOISON(at, bytes) ((void)(at), (void)(bytes))
#endif

// ---------------------------------------------------------------------------
// 1. Persistent Generation-Stamped Arena
// ---------------------------------------------------------------------------

static bool wf_opt_ir_arena_init_ex(WfOptIrArena* arena, size_t cap_bytes, bool use_huge)
{
    bool ok = false;
    memset(arena, 0, sizeof(*arena));
    size_t sz = cap_bytes;
    if (sz < (size_t)65536u)
    {
        sz = (size_t)65536u;
    }
    const size_t huge = (size_t)(UINT64_C(2) << 20);
    if (sz >= huge)
    {
        sz = (sz + huge - 1u) & ~(huge - 1u);
        const size_t raw_sz = sz + huge;
        void* const p = mmap(NULL, raw_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p != MAP_FAILED && p != NULL)
        {
            const uintptr_t aligned = ((uintptr_t)p + huge - 1u) & ~(uintptr_t)(huge - 1u);
#ifdef MADV_HUGEPAGE
            if (use_huge)
            {
                (void)madvise((void*)aligned, sz, MADV_HUGEPAGE);
            }
#ifdef MADV_NOHUGEPAGE
            else
            {
                (void)madvise((void*)aligned, sz, MADV_NOHUGEPAGE);
            }
#endif
#else
            (void)use_huge;
#endif
            arena->raw_base = (uint8_t*)p;
            arena->raw_cap = raw_sz;
            arena->base = (uint8_t*)aligned;
            arena->used = 0u;
            arena->high_water = 0u;
            arena->dirty_top = sz;
            arena->cap = sz;
            arena->generation = 1u;
            arena->owned = true;
            ok = true;
        }
    }
    else
    {
        (void)use_huge;
        sz = (sz + (size_t)4095u) & ~(size_t)4095u;
        void* const p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p != MAP_FAILED && p != NULL)
        {
            arena->raw_base = (uint8_t*)p;
            arena->raw_cap = sz;
            arena->base = (uint8_t*)p;
            arena->used = 0u;
            arena->high_water = 0u;
            arena->dirty_top = sz;
            arena->cap = sz;
            arena->generation = 1u;
            arena->owned = true;
            ok = true;
        }
    }
    return ok;
}

static bool wf_opt_ir_arena_init(WfOptIrArena* arena, size_t cap_bytes)
{
    return wf_opt_ir_arena_init_ex(arena, cap_bytes, true);
}

static void wf_opt_ir_arena_reset(WfOptIrArena* arena)
{
    BUSTER_WF_OPT_UNPOISON(arena->base, arena->cap);
    arena->used = 0u;
    arena->generation += 1u;
    if (arena->generation == 0u)
    {
        arena->generation = 2u;
    }
}

static inline void wf_opt_ir_arena_note_top(WfOptIrArena* arena, size_t off)
{
    if (off < arena->dirty_top)
    {
        arena->dirty_top = off;
    }
}

static void wf_opt_ir_arena_destroy(WfOptIrArena* arena)
{
    if (arena->owned && arena->raw_base != NULL && arena->raw_cap != 0u)
    {
        BUSTER_WF_OPT_UNPOISON(arena->raw_base, arena->raw_cap);
        (void)munmap(arena->raw_base, arena->raw_cap);
    }
    memset(arena, 0, sizeof(*arena));
}

static inline __attribute__((always_inline)) void* wf_opt_ir_arena_alloc(WfOptIrArena* arena, size_t bytes, size_t align)
{
    void* out = NULL;
    const size_t a = align < 8u ? 8u : align;
    const size_t off = (arena->used + (a - 1u)) & ~(a - 1u);
    if (arena->base != NULL && bytes <= arena->cap && off <= arena->cap - bytes)
    {
        out = arena->base + off;
        const size_t end = off + bytes;
        arena->used = end;
        const size_t hw = (end + 63u) & ~(size_t)63u;
        const size_t capped = hw < arena->cap ? hw : arena->cap;
        if (capped > arena->high_water)
        {
            arena->high_water = capped;
        }
    }
    return out;
}

static void* wf_opt_ir_arena_zalloc(WfOptIrArena* arena, size_t bytes, size_t align)
{
    const size_t prev_hw = arena->high_water;
    void* const p = wf_opt_ir_arena_alloc(arena, bytes, align);
    if (p != NULL && bytes != 0u)
    {
        const size_t off = (size_t)((uint8_t*)p - arena->base);
        const size_t end = off + bytes;
        if (off < prev_hw)
        {
            const size_t dirty = (end < prev_hw ? end : prev_hw) - off;
            memset(p, 0, dirty);
        }
        if (end > arena->dirty_top)
        {
            const size_t start = off > arena->dirty_top ? off : arena->dirty_top;
            const size_t zero_start = start > prev_hw ? start : prev_hw;
            if (end > zero_start)
            {
                memset((uint8_t*)p + (zero_start - off), 0, end - zero_start);
            }
        }
    }
    return p;
}

static __attribute__((unused)) bool wf_opt_ir_arena_init_sub_top(WfOptIrArena* dst, WfOptIrArena* parent, size_t bytes, size_t align)
{
    bool ok = false;
    memset(dst, 0, sizeof(*dst));
    const size_t a = align < 64u ? 64u : align;
    const size_t sz = (bytes + (a - 1u)) & ~(a - 1u);
    if (parent->base != NULL && sz != 0u && parent->cap > parent->used + sz)
    {
        const size_t off = (parent->cap - sz) & ~(a - 1u);
        if (off > parent->used)
        {
            const size_t actual = parent->cap - off;
            const bool top_was_dirty = off + actual > parent->dirty_top;
            dst->base = parent->base + off;
            dst->used = 0u;
            dst->cap = actual;
            dst->dirty_top = actual;
            dst->high_water = top_was_dirty
                                  ? actual
                                  : (off < parent->high_water
                                         ? (off + actual < parent->high_water ? actual : parent->high_water - off)
                                         : 0u);
            dst->generation = 1u;
            dst->owned = false;
            parent->cap = off;
            wf_opt_ir_arena_note_top(parent, off);
            ok = true;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 2. Type, Opcode & Flag Metadata Tables
// ---------------------------------------------------------------------------

static const char* const wf_ir_type_names[WF_IR_TY_COUNT] = {
    "void", "i1", "i8", "i16", "i32", "i64", "i128", "ptr",
    "f32", "f64", "f80", "v128", "v256", "v512",
    "k8", "k16", "k32", "k64", "agg",
};

static const char* const wf_ir_op_names[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = text,
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

static const char* const wf_ir_x86_names[WF_X86_COUNT] = {
#define BUSTER_WF_X86(name, text) [WF_X86_##name] = text,
    BUSTER_WF_X86_LIST(BUSTER_WF_X86)
#undef BUSTER_WF_X86
};

static const char* const wf_ir_vec_names[WF_VEC_COUNT] = {
#define BUSTER_WF_VEC(name, text, shape, lane, sse, wide) [WF_VEC_##name] = text,
    BUSTER_WF_VEC_LIST(BUSTER_WF_VEC)
#undef BUSTER_WF_VEC
};

static const uint8_t wf_ir_vec_shapes[WF_VEC_COUNT] = {
#define BUSTER_WF_VEC(name, text, shape, lane, sse, wide) [WF_VEC_##name] = WF_VEC_SHAPE_##shape,
    BUSTER_WF_VEC_LIST(BUSTER_WF_VEC)
#undef BUSTER_WF_VEC
};

// The bytes of a lane, of the result's for one that changes them.
static const uint8_t wf_ir_vec_lanes[WF_VEC_COUNT] = {
#define BUSTER_WF_VEC(name, text, shape, lane, sse, wide) [WF_VEC_##name] = (lane) & 15u,
    BUSTER_WF_VEC_LIST(BUSTER_WF_VEC)
#undef BUSTER_WF_VEC
};

// Those of an operand's lane for operations of the shape CONVERT, else 0.
static const uint8_t wf_ir_vec_from_lanes[WF_VEC_COUNT] = {
#define BUSTER_WF_VEC(name, text, shape, lane, sse, wide) [WF_VEC_##name] = (lane) >> 4,
    BUSTER_WF_VEC_LIST(BUSTER_WF_VEC)
#undef BUSTER_WF_VEC
};

static const uint32_t wf_ir_vec_sse[WF_VEC_COUNT] = {
#define BUSTER_WF_VEC(name, text, shape, lane, sse, wide) [WF_VEC_##name] = sse,
    BUSTER_WF_VEC_LIST(BUSTER_WF_VEC)
#undef BUSTER_WF_VEC
};

// Whether operation WHAT has one operand, so that it is vec.un's.
static inline bool wf_ir_vec_is_unary(uint32_t what)
{
    const uint64_t one = 1u;
    const uint64_t unary = (one << WF_VEC_SHAPE_FROM) | (one << WF_VEC_SHAPE_TO) | (one << WF_VEC_SHAPE_SHUFFLE) | (one << WF_VEC_SHAPE_MASK) |
                           (one << WF_VEC_SHAPE_SHIFT_BY) | (one << WF_VEC_SHAPE_SPLAT) | (one << WF_VEC_SHAPE_HALF) | (one << WF_VEC_SHAPE_CONVERT) | (one << WF_VEC_SHAPE_KLANES) |
                           (one << WF_VEC_SHAPE_KNOT) | (one << WF_VEC_SHAPE_KSHIFT) | (one << WF_VEC_SHAPE_KFROM) | (one << WF_VEC_SHAPE_KTO) | (one << WF_VEC_SHAPE_KSIZE);
    return what < WF_VEC_COUNT && ((unary >> wf_ir_vec_shapes[what]) & 1u) != 0u;
}

// Whether operation WHAT has three vectors and writes over one of them: a fused one or a permute of two tables.
static inline bool wf_ir_vec_overwrites(uint32_t what)
{
    return what < WF_VEC_COUNT && (wf_ir_vec_shapes[what] == WF_VEC_SHAPE_FUSED || wf_ir_vec_shapes[what] == WF_VEC_SHAPE_PERM2);
}

// The opcode that has operation WHAT, or WF_IR_OP_INVALID for a number that is none.
static inline uint8_t wf_ir_vec_op(uint32_t what)
{
    const uint8_t shape = what < WF_VEC_COUNT ? wf_ir_vec_shapes[what] : 0u;
    return what >= WF_VEC_COUNT                ? (uint8_t)WF_IR_OP_INVALID
           : shape == WF_VEC_SHAPE_CMP         ? (uint8_t)WF_IR_OP_VEC_CMP
           : shape == WF_VEC_SHAPE_BLEND       ? (uint8_t)WF_IR_OP_VEC_TER
           : wf_ir_vec_overwrites(what)        ? (uint8_t)WF_IR_OP_VEC_TER
           : shape == WF_VEC_SHAPE_LOAD        ? (uint8_t)WF_IR_OP_VEC_LOAD
           : shape == WF_VEC_SHAPE_STORE       ? (uint8_t)WF_IR_OP_VEC_STORE
           : shape == WF_VEC_SHAPE_GATHER      ? (uint8_t)WF_IR_OP_VEC_GATHER
           : shape == WF_VEC_SHAPE_SCATTER     ? (uint8_t)WF_IR_OP_VEC_SCATTER
           : wf_ir_vec_is_unary(what)          ? (uint8_t)WF_IR_OP_VEC_UN
                                               : (uint8_t)WF_IR_OP_VEC_BIN;
}

// Whether operation WHAT works on masks alone, or on one and an integer.
static inline bool wf_ir_vec_is_mask_logic(uint32_t what)
{
    return what < WF_VEC_COUNT && wf_ir_vec_shapes[what] >= WF_VEC_SHAPE_KBITS && wf_ir_vec_shapes[what] <= WF_VEC_SHAPE_KTEST;
}

// Whether operation WHAT reads or writes memory.
static inline bool wf_ir_vec_is_memory(uint32_t what)
{
    return what < WF_VEC_COUNT && wf_ir_vec_shapes[what] >= WF_VEC_SHAPE_LOAD && wf_ir_vec_shapes[what] <= WF_VEC_SHAPE_SCATTER;
}

// The bytes of an index of gather or scatter WHAT.
static inline uint32_t wf_ir_vec_index_lane(uint32_t what)
{
    return what == WF_VEC_GATHERQD || what == WF_VEC_GATHERQQ || what == WF_VEC_SCATTERQD || what == WF_VEC_SCATTERQQ ? 8u : 4u;
}

// How many lanes an operation has whose one vector has FIRST bytes in lanes of FIRST_LANE and its other one SECOND in lanes of SECOND_LANE, or 0 if
// the two don't go together. The vector with the larger lanes is full. The other one has as many in its lower part: in the smallest vector that
// holds them, and none has less than 16 bytes.
static inline uint32_t wf_ir_vec_two_sizes(uint32_t first_lane, uint32_t first, uint32_t second_lane, uint32_t second)
{
    const bool by_first = first_lane >= second_lane;
    const uint32_t lanes = by_first ? first / first_lane : second / second_lane;
    const uint32_t least = lanes * (by_first ? second_lane : first_lane);
    return (by_first ? second : first) == (least < 16u ? 16u : least) ? lanes : 0u;
}

// The same for gather or scatter WHAT, if its index has INDEX bytes and what it loads or stores DATA bytes.
static inline uint32_t wf_ir_vec_gather_lanes(uint32_t what, uint32_t index, uint32_t data)
{
    return wf_ir_vec_two_sizes(wf_ir_vec_index_lane(what), index, wf_ir_vec_lanes[what], data);
}

// Whether operation WHAT on WIDTH bytes writes over an operand, which a machine operation has first: vec.bin's baseline instructions do, over their
// first one, and at any width those with three vectors, over the one that K-Match chose.
static inline bool wf_ir_vec_ties(uint32_t what, uint32_t width)
{
    return wf_ir_vec_overwrites(what) || (what < WF_VEC_COUNT && width == 16u && wf_ir_vec_sse[what] != 0u && !wf_ir_vec_is_unary(what));
}

// Where a machine operation that writes over operand FIRST of the three has operand K: that one comes first and the others keep their order.
static inline uint32_t wf_ir_vec_place(uint32_t first, uint32_t k)
{
    return k == first ? 0u : k < first ? k + 1u : k;
}

// Whether a machine operation for WHAT says in cc_scale how many bytes its first operand has: where the result may have another size, and for the
// opcodes with three operands.
static inline bool wf_ir_vec_says_size(uint32_t what)
{
    const uint8_t shape = what < WF_VEC_COUNT ? wf_ir_vec_shapes[what] : 0u;
    return wf_ir_vec_is_unary(what) || shape == WF_VEC_SHAPE_JOIN || wf_ir_vec_overwrites(what) || shape >= WF_VEC_SHAPE_CMP;
}

// The largest immediate of operation WHAT: 0 for an instruction that has none.
static inline uint32_t wf_ir_vec_last_imm(uint32_t what)
{
    const uint8_t shape = what < WF_VEC_COUNT ? wf_ir_vec_shapes[what] : 0u;
    uint32_t last = shape == WF_VEC_SHAPE_SHIFT_BY || shape == WF_VEC_SHAPE_KSHIFT ? 255u : shape == WF_VEC_SHAPE_CMP ? 7u : 0u;
    last = shape == WF_VEC_SHAPE_GATHER || shape == WF_VEC_SHAPE_SCATTER ? 3u : last;
    switch (what)
    {
        case WF_VEC_PSHUFD:
        case WF_VEC_SHUFPS:
        case WF_VEC_PALIGNR: last = 255u; break;
        case WF_VEC_CMPPS:
        case WF_VEC_CMPPD: last = 7u; break;
        case WF_VEC_CMPF32:
        case WF_VEC_CMPF64: last = 31u; break;
        case WF_VEC_SHA1RNDS4: last = 3u; break;
        case WF_VEC_HALF: last = 1u; break;
        case WF_VEC_QUARTER: last = 3u; break;
        case WF_VEC_ROUNDF32:
        case WF_VEC_ROUNDF64: last = 11u; break;
        default: break;
    }
    return last;
}

static const uint32_t wf_ir_op_traits[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = (uint32_t)(traits),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

// Operations which can affect the floating-point environment. A comparison's result is a mask,
// and a conversion may have no floating-point result. Classify the operation, never its result.
static inline bool wf_ir_fp_row(uint8_t op, uint64_t imm)
{
    bool fp = op < WF_IR_OP_COUNT && (wf_ir_op_traits[op] & WF_IR_TR_FP_FLAGS) != 0u;
    if (op == WF_IR_OP_X86_UN)
    {
        const uint32_t insn = wf_ir_vec_what((uint32_t)imm);
        fp = insn > WF_X86_LAST_ASM && insn < WF_X86_COUNT;
    }
    else if (op >= WF_IR_OP_VEC_UN && op <= WF_IR_OP_VEC_TER)
    {
        const uint32_t v = wf_ir_vec_what((uint32_t)imm);
        fp = (v >= WF_VEC_ADDPS && v <= WF_VEC_CMPPD) || v == WF_VEC_CMPF32 || v == WF_VEC_CMPF64 ||
             (v >= WF_VEC_CVTI32F32 && v <= WF_VEC_CVTF64F32) || v == WF_VEC_MINF32 || v == WF_VEC_MINF64 ||
             (v >= WF_VEC_MAXF32 && v <= WF_VEC_ROUNDF64);
    }
    return fp;
}

static const uint8_t wf_ir_op_result_tbl[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = (uint8_t)(rt),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

static const uint32_t wf_ir_op_operand_tbl[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = (uint32_t)(ot),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

static const uint8_t wf_ir_op_operand_count_tbl[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = (uint8_t)(nops),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

static const char* const wf_ir_icmp_names[WF_IR_ICMP_COUNT] = {
    "eq", "ne", "slt", "sle", "sgt", "sge", "ult", "ule", "ugt", "uge",
};

static const char* const wf_ir_fcmp_names[WF_IR_FCMP_COUNT] = {
    "oeq", "one", "olt", "ole", "ogt", "oge", "ord", "uno",
    "ueq", "une", "ult", "ule", "ugt", "uge",
};

static const char* const wf_ir_rmw_names[WF_IR_RMW_COUNT] = {
    "xchg", "add", "sub", "and", "or", "xor", "nand",
};

static const char* const wf_ir_mo_names[WF_IR_MO_COUNT] = {
    "none", "relaxed", "consume", "acquire", "release", "acq_rel", "seq_cst",
};

static uint32_t wf_ir_type_bits(uint8_t ty)
{
    uint32_t bits = 0u;
    switch (ty)
    {
        case WF_IR_TY_I1: bits = 1u; break;
        case WF_IR_TY_I8:
        case WF_IR_TY_K8: bits = 8u; break;
        case WF_IR_TY_I16:
        case WF_IR_TY_K16: bits = 16u; break;
        case WF_IR_TY_I32:
        case WF_IR_TY_F32:
        case WF_IR_TY_K32: bits = 32u; break;
        case WF_IR_TY_I64:
        case WF_IR_TY_PTR:
        case WF_IR_TY_F64:
        case WF_IR_TY_K64: bits = 64u; break;
        case WF_IR_TY_F80: bits = 80u; break;
        case WF_IR_TY_I128:
        case WF_IR_TY_V128: bits = 128u; break;
        case WF_IR_TY_V256: bits = 256u; break;
        case WF_IR_TY_V512: bits = 512u; break;
        default: bits = 0u; break;
    }
    return bits;
}

static uint32_t wf_ir_type_bytes(uint8_t ty)
{
    uint32_t bytes = 0u;
    switch (ty)
    {
        case WF_IR_TY_I1:
        case WF_IR_TY_I8:
        case WF_IR_TY_K8: bytes = 1u; break;
        case WF_IR_TY_I16:
        case WF_IR_TY_K16: bytes = 2u; break;
        case WF_IR_TY_I32:
        case WF_IR_TY_F32:
        case WF_IR_TY_K32: bytes = 4u; break;
        case WF_IR_TY_I64:
        case WF_IR_TY_PTR:
        case WF_IR_TY_F64:
        case WF_IR_TY_K64: bytes = 8u; break;
        case WF_IR_TY_I128:
        case WF_IR_TY_F80:
        case WF_IR_TY_V128: bytes = 16u; break;
        case WF_IR_TY_V256: bytes = 32u; break;
        case WF_IR_TY_V512: bytes = 64u; break;
        default: bytes = 0u; break;
    }
    return bytes;
}

static bool wf_ir_type_is_int(uint8_t ty)
{
    return ty >= WF_IR_TY_I1 && ty <= WF_IR_TY_I128;
}

static bool wf_ir_type_is_fp(uint8_t ty)
{
    return ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64 || ty == WF_IR_TY_F80;
}

static bool wf_ir_type_is_vec(uint8_t ty)
{
    return ty == WF_IR_TY_V128 || ty == WF_IR_TY_V256 || ty == WF_IR_TY_V512;
}

// A vector of 32 or 64 bytes.
static bool wf_ir_type_is_wide_vec(uint8_t ty)
{
    return ty == WF_IR_TY_V256 || ty == WF_IR_TY_V512;
}

static bool wf_ir_type_is_mask(uint8_t ty)
{
    return ty >= WF_IR_TY_K8 && ty <= WF_IR_TY_K64;
}

// The features without which no register keeps a value of type TY (docs/wavefront-vectors.md, "Types and features"). A mask asks for all that
// x86-64-v4 has, a k8 for two lanes too, though many of its instructions need less: K-RA moves, saves and spills masks of any size.
static uint64_t wf_ir_type_isa(uint8_t ty)
{
    const uint64_t half = BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_AVX2;
    const uint64_t whole = half | BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512BW | BUSTER_WF_ISA_AVX512CD | BUSTER_WF_ISA_AVX512DQ | BUSTER_WF_ISA_AVX512VL;
    return ty == WF_IR_TY_V512 || wf_ir_type_is_mask(ty) ? whole : ty == WF_IR_TY_V256 ? half : 0u;
}

// A scatter has four operands, one more than a row, so its mask has a row of its own above it. No value links the two, and these are their rules:
//   - They stand in one block, and between them only what a pass brings right before the row that uses it (wf_inl_bring): constants,
//     addresses and copies. None of these becomes a call or writes k7, which has the mask from the first row to the second.
//   - Both are roots, as a store is, so that liveness keeps both or, in a block that can't run, neither.
//   - A pass that copies, moves or deletes one does so with both.
// The verifier checks the first, and B2's checker what k7 has at the scatter.
static bool wf_ir_may_split_scatter(uint8_t op)
{
    return op == WF_IR_OP_ICONST || op == WF_IR_OP_FCONST || op == WF_IR_OP_SYMADDR || op == WF_IR_OP_UNDEF || op == WF_IR_OP_PTRADD || op == WF_IR_OP_INTTOPTR ||
           op == WF_IR_OP_BITCAST;
}

// The mask of scatter I of FN, or no value for one that has none.
static uint32_t wf_ir_scatter_mask(const WfOptFunc* fn, uint32_t i)
{
    uint32_t at = i;
    while (at != 0u && fn->insts[at].op != WF_IR_OP_VEC_MASK)
    {
        at -= 1u;
    }
    return fn->insts[at].op == WF_IR_OP_VEC_MASK ? fn->insts[at].op0 : BUSTER_WF_IR_VAL_NONE;
}

// The type of a mask with a bit for each of LANES lanes, or void for a number that no vector has.
static uint8_t wf_ir_mask_type(uint32_t lanes)
{
    return lanes == 2u || lanes == 4u || lanes == 8u ? (uint8_t)WF_IR_TY_K8
           : lanes == 16u                            ? (uint8_t)WF_IR_TY_K16
           : lanes == 32u                            ? (uint8_t)WF_IR_TY_K32
           : lanes == 64u                            ? (uint8_t)WF_IR_TY_K64
                                                     : (uint8_t)WF_IR_TY_VOID;
}

static bool wf_ir_op_is_terminator(uint8_t op)
{
    bool terminator = false;
    if (op < WF_IR_OP_COUNT && (wf_ir_op_traits[op] & WF_IR_TR_TERMINATOR) != 0u)
    {
        terminator = true;
    }
    return terminator;
}

static bool wf_ir_op_is_phi(uint8_t op)
{
    bool phi = false;
    if (op < WF_IR_OP_COUNT && (wf_ir_op_traits[op] & WF_IR_TR_PHI) != 0u)
    {
        phi = true;
    }
    return phi;
}

static bool wf_ir_op_is_divrem(uint8_t op)
{
    bool divrem = false;
    if (op < WF_IR_OP_COUNT && (wf_ir_op_traits[op] & WF_IR_TR_DIVREM) != 0u)
    {
        divrem = true;
    }
    return divrem;
}

static bool wf_ir_inst_is_nonleaf_call(const WfOptInst* inst)
{
    bool nonleaf = false;
    const uint32_t traits = inst->op < WF_IR_OP_COUNT ? wf_ir_op_traits[inst->op] : 0u;
    if ((traits & WF_IR_TR_NONLEAF_CALL) != 0u)
    {
        nonleaf = true;
    }
    else if ((inst->flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) != 0u)
    {
        nonleaf = true;
    }
    else if (inst->ty == WF_IR_TY_I128 && (traits & WF_IR_TR_I128_HELPER) != 0u)
    {
        // 128-bit division/remainder and fp -> i128 lower to __divti3/__udivti3/__modti3/__umodti3 and
        // __fix*fti/__fixuns*fti runtime calls on x86-64 (#5787). i128 -> fp carries the flag from B1.
        nonleaf = true;
    }
    return nonleaf;
}

// ---------------------------------------------------------------------------
// 3. Module Management Helpers
// ---------------------------------------------------------------------------

static bool wf_opt_mod_setup_pools(WfOptModule* mod)
{
    bool ok = false;
    mod->arena.cap = mod->arena_orig_cap;
    mod->isa = BUSTER_WF_ISA_MASK_X86_64;
    mod->insts_buf = NULL;
    mod->aux_buf = NULL;
    mod->insts_used = 0u;
    mod->insts_cap = 0u;
    mod->funcs = (WfOptFunc*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->func_cap * sizeof(WfOptFunc), 64u);
    mod->param_tys = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->param_cap, 64u);
    mod->param_agg_sizes = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->param_cap * sizeof(uint32_t), 64u);

    const size_t huge = (size_t)(UINT64_C(2) << 20);
    const size_t sym_bytes = ((size_t)mod->sym_cap * sizeof(WfOptSymbol) + 63u) & ~(size_t)63u;
    const size_t data_bytes = ((size_t)mod->data_cap + 63u) & ~(size_t)63u;
    const size_t str_bytes = ((size_t)mod->str_cap + 63u) & ~(size_t)63u;
    const size_t reloc_bytes = ((size_t)mod->reloc_cap * sizeof(WfOptGlobalReloc) + 63u) & ~(size_t)63u;
    const size_t meta_bytes = sym_bytes + str_bytes + reloc_bytes;
    const bool meta_in_front = meta_bytes <= (size_t)(UINT64_C(1) << 20) &&
                               mod->arena.cap > mod->arena.used + meta_bytes + (size_t)(UINT64_C(16) << 20);
    if (meta_in_front)
    {
        mod->str_pool = (char*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->str_cap, 64u);
        mod->relocs = (WfOptGlobalReloc*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->reloc_cap * sizeof(WfOptGlobalReloc), 64u);
        mod->syms = (WfOptSymbol*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->sym_cap * sizeof(WfOptSymbol), 64u);
    }
    const size_t sparse_bytes = meta_in_front ? data_bytes : (meta_bytes + data_bytes);
    const size_t rem0 = mod->arena.cap > mod->arena.used ? (mod->arena.cap - mod->arena.used) : 0u;
    if (rem0 >= (size_t)(UINT64_C(16) << 20) && rem0 > sparse_bytes + (size_t)(UINT64_C(14) << 20))
    {
        const size_t region = (rem0 / 4u) & ~(huge - 1u);
        const size_t aux_off = (mod->arena.cap - region) & ~(huge - 1u);
        const size_t inst_off = (aux_off - region) & ~(huge - 1u);
        if (region >= huge && inst_off > mod->arena.used + sparse_bytes + (size_t)(UINT64_C(6) << 20))
        {
            const size_t pool_base = (inst_off - sparse_bytes) & ~(huge - 1u);
            if (pool_base > mod->arena.used + (size_t)(UINT64_C(4) << 20))
            {
                mod->insts_buf = (WfOptInst*)(mod->arena.base + inst_off);
                mod->aux_buf = (WfOptInstAux*)(mod->arena.base + aux_off);
                mod->insts_cap = (uint32_t)(region / sizeof(WfOptInst));
                if (meta_in_front)
                {
                    mod->data_pool = mod->arena.base + pool_base;
                }
                else
                {
                    mod->str_pool = (char*)(mod->arena.base + pool_base);
                    mod->relocs = (WfOptGlobalReloc*)(mod->arena.base + pool_base + str_bytes);
                    mod->syms = (WfOptSymbol*)(mod->arena.base + pool_base + str_bytes + reloc_bytes);
                    mod->data_pool = mod->arena.base + pool_base + str_bytes + reloc_bytes + sym_bytes;
                }
                mod->arena.cap = pool_base;
                wf_opt_ir_arena_note_top(&mod->arena, pool_base);
            }
        }
    }
    if (mod->data_pool == NULL)
    {
        if (!meta_in_front)
        {
            mod->relocs = (WfOptGlobalReloc*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->reloc_cap * sizeof(WfOptGlobalReloc), 64u);
            mod->str_pool = (char*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->str_cap, 64u);
            mod->syms = (WfOptSymbol*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->sym_cap * sizeof(WfOptSymbol), 64u);
        }
        mod->data_pool = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->data_cap, 64u);
        const size_t rem = mod->arena.cap > mod->arena.used ? (mod->arena.cap - mod->arena.used) : 0u;
        const size_t region = (rem / 4u) & ~(size_t)63u;
        if (region >= 4096u)
        {
            const size_t aux_off = (mod->arena.cap - region) & ~(size_t)63u;
            const size_t inst_off = (aux_off - region) & ~(size_t)63u;
            if (inst_off > mod->arena.used)
            {
                mod->insts_buf = (WfOptInst*)(mod->arena.base + inst_off);
                mod->aux_buf = (WfOptInstAux*)(mod->arena.base + aux_off);
                mod->insts_cap = (uint32_t)(region / sizeof(WfOptInst));
                mod->arena.cap = inst_off;
                wf_opt_ir_arena_note_top(&mod->arena, inst_off);
            }
        }
    }
    if (mod->syms != NULL && mod->param_tys != NULL && mod->param_agg_sizes != NULL &&
        mod->str_pool != NULL && mod->data_pool != NULL && mod->relocs != NULL && mod->funcs != NULL)
    {
        ok = true;
    }
    return ok;
}

// The sizes that the tables start with. One that is full gets more (wf_opt_mod_grow_cold), but for the functions, whose number is known.
static void wf_opt_mod_set_caps(WfOptModule* mod, uint32_t sym_cap, uint32_t func_cap, uint32_t param_cap, uint32_t str_cap, uint32_t data_cap,
                                uint32_t reloc_cap)
{
#if BUSTER_WF_OPT_SMALL_TABLES
    const bool small = getenv("BUSTER_WF_OPT_USUAL_TABLES") == NULL;
#else
    const bool small = false;
#endif
    mod->sym_cap = small ? 1u : sym_cap < 64u ? 64u : sym_cap;
    mod->param_cap = small ? 1u : param_cap < 256u ? 256u : param_cap;
    mod->str_cap = small ? 1u : str_cap < 4096u ? 4096u : str_cap;
    mod->data_cap = small ? 1u : data_cap < 4096u ? 4096u : data_cap;
    mod->reloc_cap = small ? 1u : reloc_cap < 64u ? 64u : reloc_cap;
    mod->func_cap = func_cap < 64u ? 64u : func_cap;
}

static bool wf_opt_mod_init_ex(WfOptModule* mod, size_t arena_bytes, uint32_t sym_cap, uint32_t func_cap,
                               uint32_t param_cap, uint32_t str_cap, uint32_t data_cap, uint32_t reloc_cap)
{
    bool ok = false;
    memset(mod, 0, sizeof(*mod));
    if (wf_opt_ir_arena_init_ex(&mod->arena, arena_bytes, true))
    {
        mod->arena_orig_cap = mod->arena.cap;
        wf_opt_mod_set_caps(mod, sym_cap, func_cap, param_cap, str_cap, data_cap, reloc_cap);
        if (wf_opt_mod_setup_pools(mod))
        {
            ok = true;
        }
        else
        {
            wf_opt_ir_arena_destroy(&mod->arena);
        }
    }
    return ok;
}

static bool wf_opt_mod_init(WfOptModule* mod, size_t arena_bytes)
{
    return wf_opt_mod_init_ex(mod, arena_bytes, 2048u, 1024u, 8192u, 65536u, 65536u, 2048u);
}

static bool wf_opt_mod_reset(WfOptModule* mod)
{
    const WfOptIrArena saved_arena = mod->arena;
    const size_t saved_orig_cap = mod->arena_orig_cap != 0u ? mod->arena_orig_cap : saved_arena.cap;
    const uint32_t sym_cap = mod->sym_cap != 0u ? mod->sym_cap : 2048u;
    const uint32_t param_cap = mod->param_cap != 0u ? mod->param_cap : 8192u;
    const uint32_t str_cap = mod->str_cap != 0u ? mod->str_cap : 65536u;
    const uint32_t data_cap = mod->data_cap != 0u ? mod->data_cap : 65536u;
    const uint32_t reloc_cap = mod->reloc_cap != 0u ? mod->reloc_cap : 2048u;
    const uint32_t func_cap = mod->func_cap != 0u ? mod->func_cap : 1024u;
    memset(mod, 0, sizeof(*mod));
    mod->arena = saved_arena;
    mod->arena_orig_cap = saved_orig_cap;
    mod->arena.cap = saved_orig_cap;
    wf_opt_ir_arena_reset(&mod->arena);
    mod->sym_cap = sym_cap;
    mod->param_cap = param_cap;
    mod->str_cap = str_cap;
    mod->data_cap = data_cap;
    mod->reloc_cap = reloc_cap;
    mod->func_cap = func_cap;
    return wf_opt_mod_setup_pools(mod);
}

static void wf_opt_mod_destroy(WfOptModule* mod)
{
    wf_opt_ir_arena_destroy(&mod->arena);
    memset(mod, 0, sizeof(*mod));
}

static const char* wf_opt_mod_sym_name(const WfOptModule* mod, uint32_t sym_id)
{
    const char* out = "";
    if (sym_id < mod->sym_count)
    {
        out = mod->str_pool + mod->syms[sym_id].name_off;
    }
    return out;
}

static uint32_t wf_opt_mod_find_sym(const WfOptModule* mod, const char* name, uint32_t name_len)
{
    uint32_t found = BUSTER_WF_IR_SYM_NONE;
    for (uint32_t i = 0u; i < mod->sym_count; i += 1u)
    {
        const WfOptSymbol* const s = &mod->syms[i];
        if (s->name_len == name_len && memcmp(mod->str_pool + s->name_off, name, name_len) == 0)
        {
            found = i;
            break;
        }
    }
    return found;
}

// Room for a table that has CAP elements of SIZE bytes and needs NEED: for at least twice as many, and *CAP says how many. It lies at the top of
// what the arena has free, since the rows of the function that is being lowered end at the bottom and go again. NULL without the room, and nothing
// has changed. Tables that belong together are one, with SIZE for all of them, so that none grows without the others.
BUSTER_WF_COLD
static uint8_t* wf_opt_mod_carve_cold(WfOptModule* mod, uint32_t* cap, uint64_t need, size_t size)
{
    WfOptIrArena* const arena = &mod->arena;
    uint8_t* result = NULL;
    const size_t room = arena->base != NULL && arena->cap > arena->used ? arena->cap - arena->used : 0u;
    const uint64_t twice = (uint64_t)*cap * 2u;
    const uint64_t want = need > twice ? need : twice;
    if (want < (UINT64_C(1) << 31) && want * size + 128u <= room && !wf_opt_growth_fails(mod, cap))
    {
        const size_t off = (arena->cap - (size_t)want * size) & ~(size_t)63u;
        result = arena->base + off;
        arena->cap = off;
        wf_opt_ir_arena_note_top(arena, off);
        *cap = (uint32_t)want;
    }
    return result;
}

// TABLE, of which USED elements of SIZE bytes are taken, moves to a larger one with room for NEED. The old one stays where it is, so a table that
// is never full, as in nearly every unit, costs nothing. Without the room the result is TABLE, and *CAP is as it was.
BUSTER_WF_COLD
static void* wf_opt_mod_grow_cold(WfOptModule* mod, void* table, uint32_t* cap, uint32_t used, uint64_t need, size_t size)
{
    const size_t before = (size_t)*cap * size;
    uint8_t* const room = wf_opt_mod_carve_cold(mod, cap, need, size);
    if (room != NULL)
    {
        memcpy(room, table, (size_t)used * size);
        BUSTER_WF_OPT_POISON(table, before);
    }
    return room != NULL ? room : table;
}

// Room for COUNT more parameters, in both of their tables. False without it.
BUSTER_WF_COLD
static bool wf_opt_mod_grow_params_cold(WfOptModule* mod, uint32_t count)
{
    const uint32_t before = mod->param_cap;
    uint8_t* const room = wf_opt_mod_carve_cold(mod, &mod->param_cap, (uint64_t)mod->param_used + count, sizeof(uint32_t) + sizeof(uint8_t));
    if (room != NULL)
    {
        uint32_t* const sizes = (uint32_t*)(void*)room;
        uint8_t* const types = room + (size_t)mod->param_cap * sizeof(uint32_t);
        memcpy(sizes, mod->param_agg_sizes, (size_t)mod->param_used * sizeof(uint32_t));
        memcpy(types, mod->param_tys, mod->param_used);
        BUSTER_WF_OPT_POISON(mod->param_agg_sizes, (size_t)before * sizeof(uint32_t));
        BUSTER_WF_OPT_POISON(mod->param_tys, before);
        mod->param_agg_sizes = sizes;
        mod->param_tys = types;
    }
    return room != NULL;
}

static uint32_t wf_opt_mod_intern_str(WfOptModule* mod, const char* s, uint32_t len)
{
    uint32_t off = UINT32_MAX;
    const uint64_t need = (uint64_t)mod->str_used + len + 1u;
    if (BUSTER_UNLIKELY(need > mod->str_cap))
    {
        mod->str_pool = (char*)wf_opt_mod_grow_cold(mod, mod->str_pool, &mod->str_cap, mod->str_used, need, 1u);
    }
    if (need <= mod->str_cap)
    {
        off = mod->str_used;
        if (len != 0u)
        {
            memcpy(mod->str_pool + off, s, len);
        }
        mod->str_pool[off + len] = '\0';
        mod->str_used += len + 1u;
    }
    return off;
}

static uint32_t wf_opt_mod_add_sym_unique(WfOptModule* mod, const char* name, uint32_t len, uint8_t kind, uint8_t ret_ty)
{
    uint32_t sym_id = BUSTER_WF_IR_SYM_NONE;
    if (BUSTER_UNLIKELY(mod->sym_count >= mod->sym_cap))
    {
        mod->syms = (WfOptSymbol*)wf_opt_mod_grow_cold(mod, mod->syms, &mod->sym_cap, mod->sym_count, (uint64_t)mod->sym_count + 1u, sizeof(WfOptSymbol));
    }
    if (mod->sym_count < mod->sym_cap)
    {
        const uint32_t noff = wf_opt_mod_intern_str(mod, name, len);
        if (noff != UINT32_MAX)
        {
            sym_id = mod->sym_count;
            mod->sym_count += 1u;
            WfOptSymbol* const s = &mod->syms[sym_id];
            memset(s, 0, sizeof(*s));
            s->name_off = noff;
            s->name_len = len;
            s->kind = kind;
            s->ret_ty = ret_ty;
            s->func_idx = UINT32_MAX;
            s->data_off = UINT32_MAX;
            s->align = 1u;
        }
    }
    return sym_id;
}

static uint32_t wf_opt_mod_add_sym(WfOptModule* mod, const char* name, uint8_t kind, uint8_t ret_ty)
{
    uint32_t sym_id = BUSTER_WF_IR_SYM_NONE;
    const uint32_t len = (uint32_t)strlen(name);
    const uint32_t existing = wf_opt_mod_find_sym(mod, name, len);
    if (existing != BUSTER_WF_IR_SYM_NONE)
    {
        sym_id = existing;
    }
    else
    {
        sym_id = wf_opt_mod_add_sym_unique(mod, name, len, kind, ret_ty);
    }
    return sym_id;
}

// Copies COUNT bytes into the data pool. Their offset, or UINT32_MAX without room.
static uint32_t wf_opt_mod_add_data(WfOptModule* mod, const uint8_t* bytes, uint32_t count)
{
    uint32_t off = UINT32_MAX;
    const uint64_t need = (uint64_t)mod->data_used + count;
    if (BUSTER_UNLIKELY(need > mod->data_cap))
    {
        mod->data_pool = (uint8_t*)wf_opt_mod_grow_cold(mod, mod->data_pool, &mod->data_cap, mod->data_used, need, 1u);
    }
    if (need <= mod->data_cap)
    {
        off = mod->data_used;
        memcpy(mod->data_pool + off, bytes, count);
        mod->data_used += count;
    }
    return off;
}

static uint32_t wf_opt_mod_add_global_unique(WfOptModule* mod, const char* name, uint32_t name_len, uint8_t kind,
                                             uint32_t align, const uint8_t* init_bytes, uint32_t size_bytes)
{
    uint32_t sym_id = wf_opt_mod_add_sym_unique(mod, name, name_len, kind, WF_IR_TY_PTR);
    if (sym_id != BUSTER_WF_IR_SYM_NONE)
    {
        WfOptSymbol* const s = &mod->syms[sym_id];
        s->align = align == 0u ? 1u : align;
        s->data_size = size_bytes;
        if (init_bytes != NULL && size_bytes != 0u)
        {
            s->data_off = wf_opt_mod_add_data(mod, init_bytes, size_bytes);
            sym_id = s->data_off != UINT32_MAX ? sym_id : BUSTER_WF_IR_SYM_NONE;
        }
    }
    return sym_id;
}

static uint32_t wf_opt_mod_add_global(WfOptModule* mod, const char* name, uint8_t kind, uint32_t align,
                                      const uint8_t* init_bytes, uint32_t size_bytes)
{
    uint32_t sym_id = wf_opt_mod_add_sym(mod, name, kind, WF_IR_TY_PTR);
    if (sym_id != BUSTER_WF_IR_SYM_NONE)
    {
        WfOptSymbol* const s = &mod->syms[sym_id];
        s->kind = kind;
        s->align = align == 0u ? 1u : align;
        s->data_size = size_bytes;
        if (init_bytes != NULL && size_bytes != 0u)
        {
            s->data_off = wf_opt_mod_add_data(mod, init_bytes, size_bytes);
            sym_id = s->data_off != UINT32_MAX ? sym_id : BUSTER_WF_IR_SYM_NONE;
        }
        else
        {
            s->data_off = UINT32_MAX;
        }
    }
    return sym_id;
}

// Room for COUNT more relocations. False without it.
static bool wf_opt_mod_fit_relocs(WfOptModule* mod, uint32_t count)
{
    const uint64_t need = (uint64_t)mod->reloc_count + count;
    if (BUSTER_UNLIKELY(need > mod->reloc_cap))
    {
        mod->relocs = (WfOptGlobalReloc*)wf_opt_mod_grow_cold(mod, mod->relocs, &mod->reloc_cap, mod->reloc_count, need, sizeof(WfOptGlobalReloc));
    }
    return need <= mod->reloc_cap;
}

static bool wf_opt_mod_add_global_reloc(WfOptModule* mod, uint32_t global_sym, uint32_t byte_off,
                                        uint32_t target_sym, int64_t addend)
{
    bool ok = false;
    if (global_sym < mod->sym_count && wf_opt_mod_fit_relocs(mod, 1u))
    {
        WfOptSymbol* const g = &mod->syms[global_sym];
        if (g->reloc_count == 0u)
        {
            g->reloc_off = mod->reloc_count;
        }
        if (g->reloc_off + g->reloc_count == mod->reloc_count)
        {
            WfOptGlobalReloc* const r = &mod->relocs[mod->reloc_count];
            r->byte_off = byte_off;
            r->target_sym = target_sym;
            r->addend = addend;
            mod->reloc_count += 1u;
            g->reloc_count += 1u;
            ok = true;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 4. CFG Edge Enumeration, Edge-Ordinal Assignment & Fast-Path Analysis
// ---------------------------------------------------------------------------

// Enumerate outgoing target BBs of a block's terminator into out_targets (returns edge count).
static uint32_t wf_opt_term_succ_count(const WfOptFunc* fn, uint32_t bb_idx)
{
    uint32_t n = 0u;
    const WfOptBlock* const bb = &fn->blocks[bb_idx];
    if (bb->inst_count != 0u && bb->inst_off + bb->inst_count <= fn->inst_count)
    {
        const uint32_t ti = bb->inst_off + bb->inst_count - 1u;
        const WfOptInst* const term = &fn->insts[ti];
        const WfOptInstAux* const taux = &fn->aux[ti];
        if (term->op == WF_IR_OP_BR)
        {
            n = 1u;
        }
        else if (term->op == WF_IR_OP_COND_BR)
        {
            n = 2u;
        }
        else if (term->op == WF_IR_OP_BR_TABLE)
        {
            n = 1u + wf_ir_aux_hi(taux->imm_u64);
        }
        else if (term->op == WF_IR_OP_INDIRECT_BR)
        {
            n = wf_ir_aux_hi(taux->imm_u64);
        }
    }
    return n;
}

static uint32_t wf_opt_term_succ_at(const WfOptFunc* fn, uint32_t bb_idx, uint32_t slot, uint32_t* out_edge_ord)
{
    uint32_t target = BUSTER_WF_IR_BB_NONE;
    uint32_t ord = UINT32_MAX;
    const WfOptBlock* const bb = &fn->blocks[bb_idx];
    const uint32_t ti = bb->inst_off + bb->inst_count - 1u;
    const WfOptInst* const term = &fn->insts[ti];
    const WfOptInstAux* const taux = &fn->aux[ti];
    if (term->op == WF_IR_OP_BR && slot == 0u)
    {
        target = wf_ir_aux_lo(taux->imm_u64);
        ord = wf_ir_aux_hi(taux->imm_u64);
    }
    else if (term->op == WF_IR_OP_COND_BR && slot < 2u)
    {
        target = slot == 0u ? term->op1 : term->op2;
        ord = slot == 0u ? wf_ir_aux_lo(taux->imm_u64) : wf_ir_aux_hi(taux->imm_u64);
    }
    else if (term->op == WF_IR_OP_BR_TABLE)
    {
        const uint32_t off = wf_ir_aux_lo(taux->imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(taux->imm_u64);
        if (slot == 0u)
        {
            target = term->op1;
            ord = term->op2;
        }
        else if (slot - 1u < cnt && off + (slot - 1u) < fn->switch_case_count)
        {
            target = fn->switch_cases[off + (slot - 1u)].target_bb;
            ord = fn->switch_cases[off + (slot - 1u)].edge_ord;
        }
    }
    else if (term->op == WF_IR_OP_INDIRECT_BR)
    {
        const uint32_t off = wf_ir_aux_lo(taux->imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(taux->imm_u64);
        if (slot < cnt && off + slot < fn->ind_target_count)
        {
            target = fn->ind_targets[off + slot].target_bb;
            ord = fn->ind_targets[off + slot].edge_ord;
        }
    }
    if (out_edge_ord != NULL)
    {
        *out_edge_ord = ord;
    }
    return target;
}

static void wf_opt_term_set_edge_ord(WfOptFunc* fn, uint32_t bb_idx, uint32_t slot, uint32_t ord)
{
    const WfOptBlock* const bb = &fn->blocks[bb_idx];
    const uint32_t ti = bb->inst_off + bb->inst_count - 1u;
    WfOptInst* const term = &fn->insts[ti];
    WfOptInstAux* const taux = &fn->aux[ti];
    if (term->op == WF_IR_OP_BR && slot == 0u)
    {
        taux->imm_u64 = wf_ir_aux_pack(wf_ir_aux_lo(taux->imm_u64), ord);
    }
    else if (term->op == WF_IR_OP_COND_BR && slot < 2u)
    {
        if (slot == 0u)
        {
            taux->imm_u64 = wf_ir_aux_pack(ord, wf_ir_aux_hi(taux->imm_u64));
        }
        else
        {
            taux->imm_u64 = wf_ir_aux_pack(wf_ir_aux_lo(taux->imm_u64), ord);
        }
    }
    else if (term->op == WF_IR_OP_BR_TABLE)
    {
        const uint32_t off = wf_ir_aux_lo(taux->imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(taux->imm_u64);
        if (slot == 0u)
        {
            term->op2 = ord;
        }
        else if (slot - 1u < cnt && off + (slot - 1u) < fn->switch_case_count)
        {
            fn->switch_cases[off + (slot - 1u)].edge_ord = ord;
        }
    }
    else if (term->op == WF_IR_OP_INDIRECT_BR)
    {
        const uint32_t off = wf_ir_aux_lo(taux->imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(taux->imm_u64);
        if (slot < cnt && off + slot < fn->ind_target_count)
        {
            fn->ind_targets[off + slot].edge_ord = ord;
        }
    }
}

// Rebuilds preds[], succs[] and assigns compact CFG edge ordinals (#4409) in O(V + E).
static bool wf_opt_func_rebuild_cfg(WfOptIrArena* arena, WfOptFunc* fn)
{
    bool ok = true;
    const uint32_t nb = fn->block_count;
    uint32_t total_edges = 0u;
    for (uint32_t b = 0u; b < nb; b += 1u)
    {
        fn->blocks[b].pred_count = 0u;
        fn->blocks[b].succ_count = wf_opt_term_succ_count(fn, b);
        total_edges += fn->blocks[b].succ_count;
    }
    for (uint32_t b = 0u; b < nb && ok; b += 1u)
    {
        const uint32_t ns = fn->blocks[b].succ_count;
        for (uint32_t s = 0u; s < ns; s += 1u)
        {
            const uint32_t dst = wf_opt_term_succ_at(fn, b, s, NULL);
            if (dst >= nb)
            {
                ok = false;
                break;
            }
            fn->blocks[dst].pred_count += 1u;
        }
    }
    if (ok)
    {
        const uint32_t alloc_e = total_edges == 0u ? 1u : total_edges;
        fn->preds = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)alloc_e * sizeof(uint32_t), 64u);
        fn->succs = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)alloc_e * sizeof(uint32_t), 64u);
        if (fn->preds == NULL || fn->succs == NULL)
        {
            ok = false;
        }
        else
        {
            fn->pred_count = total_edges;
            fn->pred_cap = alloc_e;
            fn->succ_count = total_edges;
            fn->succ_cap = alloc_e;
            uint32_t poff = 0u;
            uint32_t soff = 0u;
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                fn->blocks[b].pred_off = poff;
                poff += fn->blocks[b].pred_count;
                fn->blocks[b].pred_count = 0u;
                fn->blocks[b].succ_off = soff;
                soff += fn->blocks[b].succ_count;
            }
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                const uint32_t ns = fn->blocks[b].succ_count;
                for (uint32_t s = 0u; s < ns; s += 1u)
                {
                    const uint32_t dst = wf_opt_term_succ_at(fn, b, s, NULL);
                    const uint32_t ord = fn->blocks[dst].pred_count;
                    fn->blocks[dst].pred_count = ord + 1u;
                    fn->preds[fn->blocks[dst].pred_off + ord] = b;
                    fn->succs[fn->blocks[b].succ_off + s] = dst;
                    wf_opt_term_set_edge_ord(fn, b, s, ord);
                }
            }
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 5. Iterative Tarjan SCC Acyclic Analysis + Separate Leaf Analysis (#5523)
// ---------------------------------------------------------------------------

typedef struct WfOptTarjanFrame WfOptTarjanFrame;
struct WfOptTarjanFrame
{
    uint32_t bb;
    uint32_t cur_e;
    uint32_t end_e;
};

typedef struct WfOptCfgAnalysis WfOptCfgAnalysis;
struct WfOptCfgAnalysis
{
    uint32_t cycle_scc_count;
    uint32_t irreducible_scc_count;
    uint32_t call_site_count;
    bool has_indirect_br;
    bool has_addr_taken_bb;
};

// How many blocks of a strongly connected component something leads to from outside. NODES has its N blocks, counted from block LO on,
// where COUNT blocks have their component in SCC_ID. DEAD, if not NULL, says of which components nothing leads there.
static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_scc_entries(const WfOptFunc* fn, uint32_t lo, uint32_t count, const uint32_t* scc_id, const uint8_t* dead, const uint32_t* nodes, uint32_t n)
{
    const uint32_t cid = scc_id[nodes[0]];
    uint32_t entries = 0u;
    for (uint32_t k = 0u; k < n; k += 1u)
    {
        const WfOptBlock* const block = &fn->blocks[lo + nodes[k]];
        bool entered = lo + nodes[k] == 0u;
        for (uint32_t p = 0u; p < block->pred_count && !entered; p += 1u)
        {
            const uint32_t pred = fn->preds[block->pred_off + p];
            const uint32_t from = pred - lo;
            entered = pred < fn->block_count && (from >= count || (scc_id[from] != cid && (dead == NULL || dead[scc_id[from]] == 0u)));
        }
        entries += entered ? 1u : 0u;
    }
    return entries;
}

// Whether such a component, which blocks from outside lead to in more than one place, does so in earnest: a loop in code that can't
// run leads nowhere, though its blocks are each other's predecessors and those of the loop around it (#6319). SCC_NODES has the COUNT
// blocks by component, each behind those that it leads to, so from the last one on the predecessors come first.
static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_scc_is_irreducible(WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t lo, uint32_t count, const uint32_t* scc_id, const uint32_t* scc_nodes, const uint32_t* nodes,
                                                                uint32_t n)
{
    const size_t used = scratch->used;
    uint8_t* const dead = (uint8_t*)wf_opt_ir_arena_alloc(scratch, count, 64u);
    if (dead != NULL)
    {
        memset(dead, 1, count);
        for (uint32_t i = count; i-- > 0u;)
        {
            const uint32_t cid = scc_id[scc_nodes[i]];
            dead[cid] = dead[cid] != 0u && wf_opt_scc_entries(fn, lo, count, scc_id, dead, &scc_nodes[i], 1u) == 0u ? 1u : 0u;
        }
    }
    const bool result = wf_opt_scc_entries(fn, lo, count, scc_id, dead, nodes, n) >= 2u;
    scratch->used = used;
    return result;
}

static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_analyze_cfg_into_ex(WfOptIrArena* scratch, const WfOptFunc* fn, WfOptCfgAnalysis* out,
                                                                 uint8_t* out_bb_in_cycle, uint8_t* out_bb_irreducible, bool scan_insts)
{
    bool ok = false;
    memset(out, 0, sizeof(*out));
    const uint32_t nb = fn->block_count;
    const size_t saved_used = scratch->used;
    if (nb == 0u)
    {
        ok = true;
    }
    else
    {
        uint32_t* const disc = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const low = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const scc_id = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const scc_nodes = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const tarjan_stk = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint8_t* const on_stk = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u);
        WfOptTarjanFrame* const dfs =
            (WfOptTarjanFrame*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(WfOptTarjanFrame), 64u);
        uint32_t* const cyc_off = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const cyc_len = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        if (disc != NULL && low != NULL && scc_id != NULL && scc_nodes != NULL &&
            tarjan_stk != NULL && on_stk != NULL && dfs != NULL && cyc_off != NULL && cyc_len != NULL)
        {
            if (out_bb_in_cycle != NULL)
            {
                memset(out_bb_in_cycle, 0, (size_t)nb);
            }
            if (out_bb_irreducible != NULL)
            {
                memset(out_bb_irreducible, 0, (size_t)nb);
            }
            const WfOptBlock* const blocks = fn->blocks;
            const uint32_t* const succs = fn->succs;
            uint32_t timer = 0u;
            uint32_t t_top = 0u;
            uint32_t next_scc = 0u;
            uint32_t scc_node_used = 0u;
            uint32_t cyc_rec_count = 0u;

            for (uint32_t root = 0u; root < nb; root += 1u)
            {
                // A static initializer can take an address without a BLOCKADDR row.
                out->has_addr_taken_bb |= (blocks[root].flags & BUSTER_WF_BB_ADDR_TAKEN) != 0u;
                if (disc[root] != 0u)
                {
                    continue;
                }
                uint32_t d_top = 0u;
                timer += 1u;
                disc[root] = timer;
                low[root] = timer;
                tarjan_stk[t_top++] = root;
                on_stk[root] = 1u;
                const uint32_t rs = blocks[root].succ_off;
                dfs[0] = (WfOptTarjanFrame){ root, rs, rs + blocks[root].succ_count };
                d_top = 1u;

                while (d_top != 0u)
                {
                    WfOptTarjanFrame* const fr = &dfs[d_top - 1u];
                    const uint32_t u = fr->bb;
                    if (fr->cur_e < fr->end_e)
                    {
                        BUSTER_WF_OPT_METRIC_ADD(tarjan_steps, 1u);
                        const uint32_t v = succs[fr->cur_e++];
                        if (BUSTER_LIKELY(v < nb))
                        {
                            if (disc[v] == 0u)
                            {
                                timer += 1u;
                                disc[v] = timer;
                                low[v] = timer;
                                tarjan_stk[t_top++] = v;
                                on_stk[v] = 1u;
                                const uint32_t vs = blocks[v].succ_off;
                                dfs[d_top++] = (WfOptTarjanFrame){ v, vs, vs + blocks[v].succ_count };
                            }
                            else if ((on_stk[v] & 1u) != 0u)
                            {
                                if (v == u)
                                {
                                    on_stk[u] |= 2u;
                                }
                                if (disc[v] < low[u])
                                {
                                    low[u] = disc[v];
                                }
                            }
                        }
                    }
                    else
                    {
                        d_top -= 1u;
                        if (d_top != 0u)
                        {
                            const uint32_t parent = dfs[d_top - 1u].bb;
                            if (low[u] < low[parent])
                            {
                                low[parent] = low[u];
                            }
                        }
                        if (low[u] == disc[u])
                        {
                            const bool self_loop = (on_stk[u] & 2u) != 0u;
                            const uint32_t cid = next_scc;
                            next_scc += 1u;
                            const uint32_t start = scc_node_used;
                            uint32_t w = UINT32_MAX;
                            while (t_top != 0u && w != u)
                            {
                                w = tarjan_stk[--t_top];
                                on_stk[w] = 0u;
                                scc_id[w] = cid;
                                scc_nodes[scc_node_used++] = w;
                            }
                            const uint32_t cnt = scc_node_used - start;
                            if (cnt > 1u || self_loop)
                            {
                                out->cycle_scc_count += 1u;
                                cyc_off[cyc_rec_count] = start;
                                cyc_len[cyc_rec_count] = cnt;
                                cyc_rec_count += 1u;
                                if (out_bb_in_cycle != NULL)
                                {
                                    for (uint32_t k = 0u; k < cnt; k += 1u)
                                    {
                                        out_bb_in_cycle[scc_nodes[start + k]] = 1u;
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Multi-entry irreducibility detection on every non-trivial SCC.
            for (uint32_t c = 0u; c < cyc_rec_count; c += 1u)
                {
                    const uint32_t start = cyc_off[c];
                    const uint32_t cnt = cyc_len[c];
                    if (cnt <= 1u)
                    {
                        continue;
                    }
                    if (wf_opt_scc_entries(fn, 0u, nb, scc_id, NULL, &scc_nodes[start], cnt) >= 2u && wf_opt_scc_is_irreducible(scratch, fn, 0u, nb, scc_id, scc_nodes, &scc_nodes[start], cnt))
                    {
                        out->irreducible_scc_count += 1u;
                        if (out_bb_irreducible != NULL)
                        {
                            for (uint32_t k = 0u; k < cnt; k += 1u)
                            {
                                out_bb_irreducible[scc_nodes[start + k]] = 1u;
                            }
                        }
                    }
                }

                // Independent flat scan for leaf check, computed goto, and address-taken blocks.
                if (scan_insts)
                {
                    for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
                    {
                        const WfOptInst* const inst = &fn->insts[i];
                        if (wf_ir_inst_is_nonleaf_call(inst))
                        {
                            out->call_site_count += 1u;
                        }
                        if (inst->op == WF_IR_OP_INDIRECT_BR)
                        {
                            out->has_indirect_br = true;
                        }
                        if (inst->op == WF_IR_OP_BLOCKADDR)
                        {
                            out->has_addr_taken_bb = true;
                        }
                    }
                }
            ok = true;
        }
    }
    scratch->used = saved_used;
    return ok;
}

static bool wf_opt_analyze_cfg_into(WfOptIrArena* scratch, const WfOptFunc* fn, WfOptCfgAnalysis* out,
                                    uint8_t* out_bb_in_cycle, uint8_t* out_bb_irreducible)
{
    return wf_opt_analyze_cfg_into_ex(scratch, fn, out, out_bb_in_cycle, out_bb_irreducible, true);
}

static bool wf_opt_analyze_cfg_fastpath(WfOptIrArena* scratch, WfOptFunc* fn)
{
    bool ok = false;
    const size_t saved_used = scratch->used;
    const uint32_t nb = fn->block_count;
    uint8_t* const in_cyc = nb != 0u ? (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u) : NULL;
    uint8_t* const irred = nb != 0u ? (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u) : NULL;
    WfOptCfgAnalysis info;
    if ((nb == 0u || (in_cyc != NULL && irred != NULL)) &&
        wf_opt_analyze_cfg_into_ex(scratch, fn, &info, in_cyc, irred, true))
    {
        fn->loop_count = info.cycle_scc_count;
        fn->irreducible_scc_count = info.irreducible_scc_count;
        fn->call_site_count = info.call_site_count;
        fn->flags &= ~(BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_LEAF | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE |
                       BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
        if (info.cycle_scc_count == 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
        }
        if (info.call_site_count == 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_LEAF;
        }
        if (info.irreducible_scc_count != 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_IRREDUCIBLE;
        }
        if (info.has_indirect_br)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_INDIRECT_BR;
        }
        if (info.has_addr_taken_bb)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
        }
        for (uint32_t b = 0u; b < nb; b += 1u)
        {
            fn->blocks[b].flags &= ~(BUSTER_WF_BB_IN_CYCLE | BUSTER_WF_BB_IRREDUCIBLE);
            if (in_cyc[b] != 0u)
            {
                fn->blocks[b].flags |= BUSTER_WF_BB_IN_CYCLE;
                fn->blocks[b].loop_depth = 1u;
            }
            else
            {
                fn->blocks[b].loop_depth = 0u;
            }
            if (irred[b] != 0u)
            {
                fn->blocks[b].flags |= BUSTER_WF_BB_IRREDUCIBLE;
            }
        }
        for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
        {
            if (fn->insts[i].op == WF_IR_OP_BLOCKADDR)
            {
                const uint32_t tbb = wf_ir_aux_lo(fn->aux[i].imm_u64);
                if (tbb < nb)
                {
                    fn->blocks[tbb].flags |= BUSTER_WF_BB_ADDR_TAKEN;
                }
            }
        }
        ok = true;
    }
    scratch->used = saved_used;
    return ok;
}

// Fast SCC-only path for wf_opt_ssa_finalize when Step 7 already gathered calls/ind_br/addr_taken!
static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_analyze_cfg_scc_only(WfOptIrArena* scratch, WfOptFunc* fn, uint32_t calls, bool has_ind_br, bool has_addr_bb)
{
    bool ok = false;
    const size_t saved_used = scratch->used;
    const uint32_t nb = fn->block_count;
    uint8_t* const in_cyc = nb != 0u ? (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb, 64u) : NULL;
    uint8_t* const irred = nb != 0u ? (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb, 64u) : NULL;
    WfOptCfgAnalysis info;
    if ((nb == 0u || (in_cyc != NULL && irred != NULL)) &&
        wf_opt_analyze_cfg_into_ex(scratch, fn, &info, in_cyc, irred, false))
    {
        fn->loop_count = info.cycle_scc_count;
        fn->irreducible_scc_count = info.irreducible_scc_count;
        fn->call_site_count = calls;
        fn->flags &= ~(BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_LEAF | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE |
                       BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
        if (info.cycle_scc_count == 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
        }
        if (calls == 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_LEAF;
        }
        if (info.irreducible_scc_count != 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_IRREDUCIBLE;
        }
        if (has_ind_br)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_INDIRECT_BR;
        }
        if (has_addr_bb)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
        }
        if (info.cycle_scc_count != 0u)
        {
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                const uint32_t cyc = (uint32_t)(in_cyc[b] != 0u);
                const uint32_t irr = (uint32_t)(irred[b] != 0u);
                fn->blocks[b].flags |= (cyc ? BUSTER_WF_BB_IN_CYCLE : 0u) | (irr ? BUSTER_WF_BB_IRREDUCIBLE : 0u);
                fn->blocks[b].loop_depth = (uint16_t)cyc;
            }
        }
        ok = true;
    }
    scratch->used = saved_used;
    return ok;
}

static inline void wf_opt_ssa_zero_bytes_avx512(void* dst, size_t nbytes)
{
    uint8_t* const p = (uint8_t*)dst;
    const __m512i vzero = _mm512_setzero_si512();
    if (BUSTER_LIKELY(nbytes <= 64u))
    {
        _mm512_storeu_si512((void*)p, vzero);
    }
    else if (BUSTER_LIKELY(nbytes <= 128u))
    {
        _mm512_storeu_si512((void*)p, vzero);
        _mm512_storeu_si512((void*)(p + 64u), vzero);
    }
    else
    {
        memset(p, 0, nbytes);
    }
}

static inline void wf_opt_cfg_set_fn_flags(WfOptFunc* fn, uint32_t cyc_cnt, uint32_t irred_cnt, uint32_t calls,
                                           bool has_ind_br, bool has_addr_bb)
{
    fn->loop_count = cyc_cnt;
    fn->irreducible_scc_count = irred_cnt;
    fn->call_site_count = calls;
    fn->flags &= ~(BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_LEAF | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE |
                   BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
    if (cyc_cnt == 0u)
    {
        fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
    }
    if (calls == 0u)
    {
        fn->flags |= BUSTER_WF_IR_FN_LEAF;
    }
    if (irred_cnt != 0u)
    {
        fn->flags |= BUSTER_WF_IR_FN_HAS_IRREDUCIBLE;
    }
    if (has_ind_br)
    {
        fn->flags |= BUSTER_WF_IR_FN_HAS_INDIRECT_BR;
    }
    if (has_addr_bb)
    {
        fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_analyze_cfg_one_irred_cold(
    WfOptFunc* fn, uint32_t header, uint32_t latch, uint32_t rnb, const uint8_t* reach, uint32_t* io_irred)
{
    const uint32_t nb = fn->block_count;
    const WfOptBlock* const blocks = fn->blocks;
    const uint32_t* const preds = fn->preds;
    uint32_t entry_count = 0u;
    for (uint32_t i = 0u; i < rnb; i += 1u)
    {
        if (reach[i] == 3u)
        {
            const uint32_t u = header + i;
            fn->blocks[u].flags |= BUSTER_WF_BB_IN_CYCLE;
            fn->blocks[u].loop_depth = 1u;
            bool is_entry = (u == 0u);
            const uint32_t po = blocks[u].pred_off;
            const uint32_t pc = blocks[u].pred_count;
            for (uint32_t p = 0u; !is_entry && p < pc; p += 1u)
            {
                const uint32_t pred = preds[po + p];
                if (pred < nb && (pred < header || pred > latch || reach[pred - header] != 3u))
                {
                    is_entry = true;
                }
            }
            entry_count += (uint32_t)is_entry;
        }
    }
    if (BUSTER_UNLIKELY(entry_count >= 2u))
    {
        *io_irred += 1u;
        for (uint32_t i = 0u; i < rnb; i += 1u)
        {
            if (reach[i] == 3u)
            {
                fn->blocks[header + i].flags |= BUSTER_WF_BB_IRREDUCIBLE;
            }
        }
    }
}

// O(latch - header) exact 2-pass linear SCC analyzer for one isolated single-header interval [header..latch].
// Every back edge inside [header..latch] targets header, so 1 forward + 1 reverse pass is exact (zero DFS!).
static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_analyze_cfg_one_fwd_rare_cold(
    const uint32_t* succs, uint32_t so, uint32_t sc, uint32_t header, uint32_t latch, uint32_t u, uint32_t i,
    uint8_t* reach, uint32_t* io_any_latch)
{
    for (uint32_t k = 0u; k < sc; k += 1u)
    {
        const uint32_t v = succs[so + k];
        if (v == header)
        {
            reach[i] |= 2u;
            *io_any_latch = 1u;
        }
        else if (v > u && v <= latch)
        {
            reach[v - header] |= 1u;
        }
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_analyze_cfg_one_bwd_rare_cold(
    const uint32_t* succs, uint32_t so, uint32_t sc, uint32_t header, uint32_t latch, uint32_t u, uint32_t idx,
    uint8_t* reach)
{
    for (uint32_t k = 0u; k < sc; k += 1u)
    {
        const uint32_t v = succs[so + k];
        if (v > u && v <= latch && (reach[v - header] & 2u) != 0u)
        {
            reach[idx] |= 2u;
            break;
        }
    }
}

static BUSTER_WF_OPT_SSA_HOT bool wf_opt_analyze_cfg_one_interval(
    WfOptIrArena* scratch, WfOptFunc* fn, uint32_t header, uint32_t latch, bool structured_cfg,
    uint32_t* io_cyc, uint32_t* io_irred)
{
    bool ok = false;
    const size_t saved_used = scratch->used;
    if (header == latch)
    {
        fn->blocks[header].flags |= BUSTER_WF_BB_IN_CYCLE;
        fn->blocks[header].loop_depth = 1u;
        *io_cyc += 1u;
        ok = true;
    }
    else
    {
        const uint32_t rnb = latch - header + 1u;
        uint8_t* const reach = (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb + 64u, 64u);
        if (reach != NULL)
        {
            wf_opt_ssa_zero_bytes_avx512(reach, (size_t)rnb + 1u);
            const WfOptBlock* const blocks = fn->blocks;
            const uint32_t* const succs = fn->succs;
            reach[0] = 1u;
            uint32_t any_latch = 0u;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
            for (uint32_t i = 0u; i < rnb; i += 1u)
            {
                const uint32_t u = header + i;
                const uint32_t so = blocks[u].succ_off;
                const uint32_t sc = blocks[u].succ_count;
                const uint8_t r = (uint8_t)(reach[i] & 1u);
                if (BUSTER_LIKELY(sc <= 2u))
                {
                    if (BUSTER_LIKELY(sc != 0u))
                    {
                        const uint32_t v0 = succs[so];
                        const uint32_t v1 = succs[so + (sc - 1u)];
                        const uint32_t d0 = (v0 > u && v0 <= latch) ? (v0 - header) : rnb;
                        const uint32_t d1 = (v1 > u && v1 <= latch) ? (v1 - header) : rnb;
                        const uint32_t h = ((uint32_t)(v0 == header) | (uint32_t)(v1 == header)) & (uint32_t)r;
                        reach[d0] |= r;
                        reach[d1] |= r;
                        reach[i] |= (uint8_t)(h << 1);
                        any_latch |= h;
                    }
                }
                else if (r != 0u)
                {
                    wf_opt_analyze_cfg_one_fwd_rare_cold(succs, so, sc, header, latch, u, i, reach, &any_latch);
                }
            }
            if (any_latch != 0u)
            {
                reach[rnb] = 0u;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                for (uint32_t i = rnb - 1u; i > 0u; i -= 1u)
                {
                    const uint32_t idx = i - 1u;
                    const uint32_t u = header + idx;
                    const uint32_t so = blocks[u].succ_off;
                    const uint32_t sc = blocks[u].succ_count;
                    if (BUSTER_LIKELY(sc <= 2u))
                    {
                        if (BUSTER_LIKELY(sc != 0u))
                        {
                            const uint32_t v0 = succs[so];
                            const uint32_t v1 = succs[so + (sc - 1u)];
                            const uint32_t d0 = (v0 > u && v0 <= latch) ? (v0 - header) : rnb;
                            const uint32_t d1 = (v1 > u && v1 <= latch) ? (v1 - header) : rnb;
                            const uint8_t b2 = (uint8_t)((reach[d0] | reach[d1]) & 2u);
                            reach[idx] |= (uint8_t)(b2 & (uint8_t)(0u - (reach[idx] & 1u)));
                        }
                    }
                    else if (reach[idx] == 1u)
                    {
                        wf_opt_analyze_cfg_one_bwd_rare_cold(succs, so, sc, header, latch, u, idx, reach);
                    }
                }
                if (BUSTER_LIKELY(structured_cfg))
                {
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                    for (uint32_t i = 0u; i < rnb; i += 1u)
                    {
                        const uint32_t in_c = (uint32_t)(reach[i] == 3u);
                        fn->blocks[header + i].flags |= in_c ? BUSTER_WF_BB_IN_CYCLE : 0u;
                        fn->blocks[header + i].loop_depth |= (uint8_t)in_c;
                    }
                }
                else
                {
                    wf_opt_analyze_cfg_one_irred_cold(fn, header, latch, rnb, reach, io_irred);
                }
                *io_cyc += 1u;
            }
            ok = true;
        }
    }
    scratch->used = saved_used;
    return ok;
}

// Bounded-range Tarjan SCC over a single merged back-edge interval [lo_bb .. hi_bb].
static BUSTER_WF_COLD bool wf_opt_analyze_cfg_scc_interval(
    WfOptIrArena* scratch, WfOptFunc* fn, uint32_t lo_bb, uint32_t hi_bb, uint32_t* io_cyc, uint32_t* io_irred)
{
    bool ok = false;
    const size_t saved_used = scratch->used;
    const uint32_t rnb = hi_bb - lo_bb + 1u;
    uint32_t* const disc = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb * sizeof(uint32_t) + 64u, 64u);
    uint32_t* const low = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb * sizeof(uint32_t), 64u);
    uint8_t* const on_stk = (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb + 64u, 64u);
    uint32_t* const tarjan_stk = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb * sizeof(uint32_t), 64u);
    uint32_t* const scc_nodes = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb * sizeof(uint32_t), 64u);
    uint32_t* const scc_id = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb * sizeof(uint32_t), 64u);
    uint32_t* const cyc_off = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb * sizeof(uint32_t), 64u);
    uint32_t* const cyc_len = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb * sizeof(uint32_t), 64u);
    WfOptTarjanFrame* const dfs =
        (WfOptTarjanFrame*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb * sizeof(WfOptTarjanFrame), 64u);
    if (disc != NULL && low != NULL && on_stk != NULL && tarjan_stk != NULL && scc_nodes != NULL &&
        scc_id != NULL && cyc_off != NULL && cyc_len != NULL && dfs != NULL)
    {
        wf_opt_ssa_zero_bytes_avx512(disc, (size_t)rnb * sizeof(uint32_t));
        wf_opt_ssa_zero_bytes_avx512(on_stk, (size_t)rnb);
        uint32_t timer = 0u;
        uint32_t t_top = 0u;
        uint32_t scc_node_used = 0u;
        uint32_t next_scc = 0u;
        uint32_t cyc_rec_count = 0u;
        uint32_t irred_cnt = 0u;
        const WfOptBlock* const blocks = fn->blocks;
        const uint32_t* const succs = fn->succs;

        for (uint32_t root_i = 0u; root_i < rnb; root_i += 1u)
        {
            if (disc[root_i] != 0u)
            {
                continue;
            }
            const uint32_t root = lo_bb + root_i;
            timer += 1u;
            disc[root_i] = timer;
            low[root_i] = timer;
            tarjan_stk[t_top++] = root_i;
            on_stk[root_i] = 1u;
            const uint32_t rs = blocks[root].succ_off;
            dfs[0] = (WfOptTarjanFrame){ root_i, rs, rs + blocks[root].succ_count };
            uint32_t d_top = 1u;

            while (d_top != 0u)
            {
                WfOptTarjanFrame* const fr = &dfs[d_top - 1u];
                const uint32_t ui = fr->bb;
                if (fr->cur_e < fr->end_e)
                {
                    const uint32_t v = succs[fr->cur_e++];
                    const uint32_t vi = v - lo_bb;
                    if (vi < rnb)
                    {
                        if (disc[vi] == 0u)
                        {
                            timer += 1u;
                            disc[vi] = timer;
                            low[vi] = timer;
                            tarjan_stk[t_top++] = vi;
                            on_stk[vi] = 1u;
                            const uint32_t vs = blocks[v].succ_off;
                            dfs[d_top++] = (WfOptTarjanFrame){ vi, vs, vs + blocks[v].succ_count };
                        }
                        else if ((on_stk[vi] & 1u) != 0u)
                        {
                            if (vi == ui)
                            {
                                on_stk[ui] |= 2u;
                            }
                            if (disc[vi] < low[ui])
                            {
                                low[ui] = disc[vi];
                            }
                        }
                    }
                }
                else
                {
                    d_top -= 1u;
                    if (d_top != 0u)
                    {
                        const uint32_t pi = dfs[d_top - 1u].bb;
                        if (low[ui] < low[pi])
                        {
                            low[pi] = low[ui];
                        }
                    }
                    if (low[ui] == disc[ui])
                    {
                        const bool self_loop = (on_stk[ui] & 2u) != 0u;
                        const uint32_t cid = next_scc++;
                        const uint32_t start = scc_node_used;
                        uint32_t wi = UINT32_MAX;
                        while (t_top != 0u && wi != ui)
                        {
                            wi = tarjan_stk[--t_top];
                            on_stk[wi] = 0u;
                            scc_id[wi] = cid;
                            scc_nodes[scc_node_used++] = wi;
                        }
                        const uint32_t cnt = scc_node_used - start;
                        if (cnt > 1u || self_loop)
                        {
                            cyc_off[cyc_rec_count] = start;
                            cyc_len[cyc_rec_count] = cnt;
                            cyc_rec_count += 1u;
                            for (uint32_t k = 0u; k < cnt; k += 1u)
                            {
                                const uint32_t b = lo_bb + scc_nodes[start + k];
                                fn->blocks[b].flags |= BUSTER_WF_BB_IN_CYCLE;
                                fn->blocks[b].loop_depth = 1u;
                            }
                        }
                    }
                }
            }
        }

        for (uint32_t c = 0u; c < cyc_rec_count; c += 1u)
        {
            const uint32_t start = cyc_off[c];
            const uint32_t cnt = cyc_len[c];
            if (cnt <= 1u)
            {
                continue;
            }
            if (wf_opt_scc_entries(fn, lo_bb, rnb, scc_id, NULL, &scc_nodes[start], cnt) >= 2u && wf_opt_scc_is_irreducible(scratch, fn, lo_bb, rnb, scc_id, scc_nodes, &scc_nodes[start], cnt))
            {
                irred_cnt += 1u;
                for (uint32_t k = 0u; k < cnt; k += 1u)
                {
                    fn->blocks[lo_bb + scc_nodes[start + k]].flags |= BUSTER_WF_BB_IRREDUCIBLE;
                }
            }
        }
        *io_cyc += cyc_rec_count;
        *io_irred += irred_cnt;
        ok = true;
    }
    scratch->used = saved_used;
    return ok;
}

static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_analyze_cfg_scc_range(
    WfOptIrArena* scratch, WfOptFunc* fn, uint32_t lo_bb, uint32_t hi_bb, uint32_t calls, bool has_ind_br,
    bool has_addr_bb)
{
    uint32_t tot_cyc = 0u;
    uint32_t tot_irred = 0u;
    const bool ok = wf_opt_analyze_cfg_scc_interval(scratch, fn, lo_bb, hi_bb, &tot_cyc, &tot_irred);
    if (ok)
    {
        wf_opt_cfg_set_fn_flags(fn, tot_cyc, tot_irred, calls, has_ind_br, has_addr_bb);
    }
    return ok;
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_analyze_cfg_struct_fwd_rare_cold(
    const uint32_t* succs, uint32_t so, uint32_t sc, uint32_t lo_bb, uint32_t hi_bb, uint32_t u, uint8_t* reach)
{
    for (uint32_t k = 0u; k < sc; k += 1u)
    {
        const uint32_t v = succs[so + k];
        if (v > u && v <= hi_bb)
        {
            reach[v - lo_bb] = 1u;
        }
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_analyze_cfg_struct_bwd_rare_cold(
    const uint32_t* succs, uint32_t so, uint32_t sc, uint32_t lo_bb, uint32_t hi_bb, uint32_t u, uint32_t nb,
    const uint32_t* min_hdr)
{
    uint32_t mh = nb;
    for (uint32_t k = 0u; k < sc; k += 1u)
    {
        const uint32_t v = succs[so + k];
        uint32_t ck = nb;
        if (v <= u && v >= lo_bb)
        {
            ck = v;
        }
        else if (v > u && v <= hi_bb)
        {
            ck = min_hdr[v - lo_bb];
        }
        if (ck < mh)
        {
            mh = ck;
        }
    }
    return mh;
}

// Linear-time branchless structured-CFG loop/SCC analyzer over merged back-edge interval [lo_bb .. hi_bb].
// Exact for structured C (no goto/computed-goto/Duff's device): forward reachability + backward min_hdr DP.
// Falls back to exact Tarjan SCC if any unreached block inside [lo_bb .. hi_bb] has predecessors.
static BUSTER_WF_OPT_SSA_OS bool wf_opt_analyze_cfg_structured_interval(
    WfOptIrArena* scratch, WfOptFunc* fn, uint32_t lo_bb, uint32_t hi_bb, uint32_t* io_cyc, uint32_t* io_irred)
{
    bool ok = false;
    const size_t saved_used = scratch->used;
    const uint32_t nb = fn->block_count;
    const uint32_t rnb = hi_bb - lo_bb + 1u;
    uint8_t* const reach = (uint8_t*)wf_opt_ir_arena_alloc(scratch, (size_t)rnb + 64u, 64u);
    uint32_t* const min_hdr = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)(rnb + 1u) * sizeof(uint32_t) + 64u, 64u);
    if (reach != NULL && min_hdr != NULL)
    {
        wf_opt_ssa_zero_bytes_avx512(reach, (size_t)rnb + 1u);
        reach[0] = 1u;
        const WfOptBlock* const blocks = fn->blocks;
        const uint32_t* const succs = fn->succs;
        uint32_t unreach_pred = 0u;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
        for (uint32_t i = 0u; i < rnb; i += 1u)
        {
            const uint32_t u = lo_bb + i;
            const uint8_t r = reach[i];
            const uint32_t so = blocks[u].succ_off;
            const uint32_t sc = blocks[u].succ_count;
            unreach_pred |= (uint32_t)(r == 0u) & (uint32_t)(blocks[u].pred_count != 0u);
            if (BUSTER_LIKELY(sc <= 2u))
            {
                if (BUSTER_LIKELY(sc != 0u))
                {
                    const uint32_t v0 = succs[so];
                    const uint32_t v1 = succs[so + (sc - 1u)];
                    const uint32_t d0 = (v0 > u && v0 <= hi_bb) ? (v0 - lo_bb) : rnb;
                    const uint32_t d1 = (v1 > u && v1 <= hi_bb) ? (v1 - lo_bb) : rnb;
                    reach[d0] |= r;
                    reach[d1] |= r;
                }
            }
            else if (r != 0u)
            {
                wf_opt_analyze_cfg_struct_fwd_rare_cold(succs, so, sc, lo_bb, hi_bb, u, reach);
            }
        }
        if (BUSTER_UNLIKELY(unreach_pred != 0u))
        {
            scratch->used = saved_used;
            ok = wf_opt_analyze_cfg_scc_interval(scratch, fn, lo_bb, hi_bb, io_cyc, io_irred);
        }
        else
        {
            min_hdr[rnb] = nb;
            uint32_t cyc_cnt = 0u;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
            for (uint32_t i = rnb; i-- > 0u;)
            {
                const uint32_t u = lo_bb + i;
                const uint32_t r = reach[i];
                const uint32_t so = blocks[u].succ_off;
                const uint32_t sc = blocks[u].succ_count;
                uint32_t mh = nb;
                if (BUSTER_LIKELY(sc <= 2u))
                {
                    if (BUSTER_LIKELY(sc != 0u))
                    {
                        const uint32_t v0 = succs[so];
                        const uint32_t v1 = succs[so + (sc - 1u)];
                        const uint32_t b0 = (uint32_t)(v0 <= u && v0 >= lo_bb);
                        const uint32_t f0 = (uint32_t)(v0 > u && v0 <= hi_bb);
                        const uint32_t c0 = b0 ? v0 : min_hdr[f0 ? (v0 - lo_bb) : rnb];
                        const uint32_t b1 = (uint32_t)(v1 <= u && v1 >= lo_bb);
                        const uint32_t f1 = (uint32_t)(v1 > u && v1 <= hi_bb);
                        const uint32_t c1 = b1 ? v1 : min_hdr[f1 ? (v1 - lo_bb) : rnb];
                        mh = c0 < c1 ? c0 : c1;
                    }
                }
                else if (r != 0u)
                {
                    mh = wf_opt_analyze_cfg_struct_bwd_rare_cold(succs, so, sc, lo_bb, hi_bb, u, nb, min_hdr);
                }
                const uint32_t in_c = r & (uint32_t)(mh <= u);
                fn->blocks[u].flags |= in_c ? BUSTER_WF_BB_IN_CYCLE : 0u;
                fn->blocks[u].loop_depth |= (uint8_t)in_c;
                cyc_cnt += in_c & (uint32_t)(mh == u);
                min_hdr[i] = r != 0u ? mh : nb;
            }
            *io_cyc += cyc_cnt;
            ok = true;
        }
    }
    scratch->used = saved_used;
    return ok;
}

static BUSTER_WF_OPT_SSA_OS bool wf_opt_analyze_cfg_disjoint_loops(
    WfOptIrArena* scratch, WfOptFunc* fn, const uint32_t* iv_dst, const uint32_t* iv_src, const uint8_t* iv_single_hdr,
    uint32_t iv_cnt, uint32_t calls, bool has_ind_br, bool has_addr_bb, bool structured_cfg)
{
    bool ok = true;
    uint32_t tot_cyc = 0u;
    uint32_t tot_irred = 0u;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
    for (uint32_t k = 0u; k < iv_cnt && ok; k += 1u)
    {
        if (BUSTER_LIKELY(iv_single_hdr[k] != 0u))
        {
            ok = wf_opt_analyze_cfg_one_interval(scratch, fn, iv_dst[k], iv_src[k], structured_cfg, &tot_cyc, &tot_irred);
        }
        else if (BUSTER_LIKELY(structured_cfg))
        {
            ok = wf_opt_analyze_cfg_structured_interval(scratch, fn, iv_dst[k], iv_src[k], &tot_cyc, &tot_irred);
        }
        else
        {
            ok = wf_opt_analyze_cfg_scc_interval(scratch, fn, iv_dst[k], iv_src[k], &tot_cyc, &tot_irred);
        }
    }
    if (ok)
    {
        wf_opt_cfg_set_fn_flags(fn, tot_cyc, tot_irred, calls, has_ind_br, has_addr_bb);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 6. Iterative Cooper-Harvey-Kennedy Dominators + O(1) Iterative Euler Tour
// ---------------------------------------------------------------------------

typedef struct WfOptDomTree WfOptDomTree;
struct WfOptDomTree
{
    uint32_t nb;
    uint32_t rpo_count;
    uint32_t* rpo_order; // rpo_idx -> bb
    uint32_t* rpo_num;   // bb -> rpo_idx (UINT32_MAX if unreachable)
    uint32_t* idom;      // bb -> idom bb (bb 0 -> 0, unreachable -> UINT32_MAX)
    uint32_t* dom_head;  // bb -> first child in dom tree
    uint32_t* dom_next;  // bb -> next sibling in dom tree
    uint32_t* tin;       // O(1) dominance Euler tour entry (0 if unreachable)
    uint32_t* tout;      // O(1) dominance Euler tour exit
};

static inline bool wf_opt_dom_dominates(const WfOptDomTree* dt, uint32_t a, uint32_t b)
{
    return a < dt->nb && b < dt->nb && dt->tin[a] != 0u && dt->tin[a] <= dt->tin[b] && dt->tout[b] <= dt->tout[a];
}

static uint32_t wf_opt_chk_intersect(const uint32_t* idom, const uint32_t* rpo_num, uint32_t b1, uint32_t b2)
{
    uint32_t f1 = b1;
    uint32_t f2 = b2;
    while (f1 != f2)
    {
        while (rpo_num[f1] > rpo_num[f2])
        {
            BUSTER_WF_OPT_METRIC_ADD(dom_intersect_steps, 1u);
            f1 = idom[f1];
        }
        while (rpo_num[f2] > rpo_num[f1])
        {
            BUSTER_WF_OPT_METRIC_ADD(dom_intersect_steps, 1u);
            f2 = idom[f2];
        }
    }
    return f1;
}

// Strictly iterative RPO + Cooper-Harvey-Kennedy idom + optional dom-tree children & Euler tour (zero recursion).
static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_compute_doms_opts(WfOptIrArena* scratch, const WfOptFunc* fn,
                                                               WfOptDomTree* dt, bool need_euler,
                                                               bool need_dom_children)
{
    bool ok = false;
    memset(dt, 0, sizeof(*dt));
    const uint32_t nb = fn->block_count;
    dt->nb = nb;
    if (nb == 0u)
    {
        ok = true;
    }
    else
    {
        dt->rpo_order = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        dt->rpo_num = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        dt->idom = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        dt->dom_head = need_dom_children
                           ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u)
                           : NULL;
        dt->dom_next = need_dom_children
                           ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u)
                           : NULL;
        dt->tin = need_euler ? (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb * sizeof(uint32_t), 64u) : NULL;
        dt->tout = need_euler ? (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb * sizeof(uint32_t), 64u) : NULL;
        const size_t tmp_mark = scratch->used;
        uint8_t* const vis = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u);
        uint32_t* const post = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        WfOptTarjanFrame* const stk =
            (WfOptTarjanFrame*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(WfOptTarjanFrame), 64u);
        if (dt->rpo_order != NULL && dt->rpo_num != NULL && dt->idom != NULL &&
            (!need_dom_children || (dt->dom_head != NULL && dt->dom_next != NULL)) &&
            (!need_euler || (dt->tin != NULL && dt->tout != NULL)) &&
            vis != NULL && post != NULL && stk != NULL)
        {
            memset(dt->rpo_num, 0xFF, (size_t)nb * sizeof(uint32_t));
            memset(dt->idom, 0xFF, (size_t)nb * sizeof(uint32_t));
            if (need_dom_children)
            {
                memset(dt->dom_head, 0xFF, (size_t)nb * sizeof(uint32_t));
                memset(dt->dom_next, 0xFF, (size_t)nb * sizeof(uint32_t));
            }
            // Iterative postorder DFS from entry block 0.
            uint32_t top = 0u;
            uint32_t post_cnt = 0u;
            vis[0] = 1u;
            stk[top].bb = 0u;
            stk[top].cur_e = fn->blocks[0].succ_off;
            stk[top].end_e = fn->blocks[0].succ_off + fn->blocks[0].succ_count;
            top += 1u;
            while (top != 0u)
            {
                WfOptTarjanFrame* const fr = &stk[top - 1u];
                const uint32_t u = fr->bb;
                if (fr->cur_e < fr->end_e)
                {
                    const uint32_t v = fn->succs[fr->cur_e];
                    fr->cur_e += 1u;
                    if (v < nb && vis[v] == 0u)
                    {
                        vis[v] = 1u;
                        stk[top].bb = v;
                        stk[top].cur_e = fn->blocks[v].succ_off;
                        stk[top].end_e = fn->blocks[v].succ_off + fn->blocks[v].succ_count;
                        top += 1u;
                    }
                }
                else
                {
                    post[post_cnt++] = u;
                    top -= 1u;
                }
            }
            dt->rpo_count = post_cnt;
            for (uint32_t i = 0u; i < post_cnt; i += 1u)
            {
                const uint32_t b = post[post_cnt - 1u - i];
                dt->rpo_order[i] = b;
                dt->rpo_num[b] = i;
            }

            // Cooper-Harvey-Kennedy iterative dominator fixpoint (1 pass exact on acyclic CFGs!).
            dt->idom[0] = 0u;
            bool has_back_edge = false;
            bool changed = true;
            bool first_pass = true;
            while (changed)
            {
                BUSTER_WF_OPT_METRIC_ADD(dom_fixpoint_iters, 1u);
                changed = false;
                for (uint32_t ri = 1u; ri < post_cnt; ri += 1u)
                {
                    const uint32_t b = dt->rpo_order[ri];
                    const uint32_t po = fn->blocks[b].pred_off;
                    const uint32_t pc = fn->blocks[b].pred_count;
                    uint32_t new_idom = UINT32_MAX;
                    if (pc == 1u)
                    {
                        BUSTER_WF_OPT_METRIC_ADD(dom_pred_scans, 1u);
                        const uint32_t pred = fn->preds[po];
                        if (pred < nb)
                        {
                            const uint32_t rpred = dt->rpo_num[pred];
                            if (rpred != UINT32_MAX)
                            {
                                if (rpred >= ri)
                                {
                                    has_back_edge = true;
                                }
                                if (dt->idom[pred] != UINT32_MAX)
                                {
                                    new_idom = pred;
                                }
                            }
                        }
                    }
                    else
                    {
                        for (uint32_t p = 0u; p < pc; p += 1u)
                        {
                            BUSTER_WF_OPT_METRIC_ADD(dom_pred_scans, 1u);
                            const uint32_t pred = fn->preds[po + p];
                            if (pred < nb)
                            {
                                const uint32_t rpred = dt->rpo_num[pred];
                                if (rpred != UINT32_MAX)
                                {
                                    if (rpred >= ri)
                                    {
                                        has_back_edge = true;
                                    }
                                    if (dt->idom[pred] != UINT32_MAX)
                                    {
                                        if (new_idom == UINT32_MAX)
                                        {
                                            new_idom = pred;
                                        }
                                        else
                                        {
                                            new_idom = wf_opt_chk_intersect(dt->idom, dt->rpo_num, pred, new_idom);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    if (new_idom != UINT32_MAX && dt->idom[b] != new_idom)
                    {
                        dt->idom[b] = new_idom;
                        changed = true;
                    }
                }
                if (first_pass && !has_back_edge)
                {
                    break;
                }
                first_pass = false;
            }

            // Build dominator-tree child adjacency lists only when requested.
            if (need_dom_children)
            {
                for (uint32_t ri = post_cnt; ri > 1u; ri -= 1u)
                {
                    const uint32_t b = dt->rpo_order[ri - 1u];
                    const uint32_t p = dt->idom[b];
                    if (p < nb && p != b)
                    {
                        dt->dom_next[b] = dt->dom_head[p];
                        dt->dom_head[p] = b;
                    }
                }
            }

            // Iterative Euler tour of the dominator tree for O(1) dominance queries (skipped by finalize!).
            if (need_euler && need_dom_children)
            {
                uint32_t timer = 0u;
                top = 0u;
                timer += 1u;
                dt->tin[0] = timer;
                stk[top].bb = 0u;
                stk[top].cur_e = dt->dom_head[0];
                top += 1u;
                while (top != 0u)
                {
                    WfOptTarjanFrame* const fr = &stk[top - 1u];
                    const uint32_t ch = fr->cur_e;
                    if (ch != UINT32_MAX)
                    {
                        fr->cur_e = dt->dom_next[ch];
                        timer += 1u;
                        dt->tin[ch] = timer;
                        stk[top].bb = ch;
                        stk[top].cur_e = dt->dom_head[ch];
                        top += 1u;
                    }
                    else
                    {
                        dt->tout[fr->bb] = timer;
                        top -= 1u;
                    }
                }
            }
            ok = true;
        }
        scratch->used = tmp_mark;
    }
    return ok;
}

static bool wf_opt_compute_doms_ex(WfOptIrArena* scratch, const WfOptFunc* fn, WfOptDomTree* dt, bool need_euler)
{
    return wf_opt_compute_doms_opts(scratch, fn, dt, need_euler, true);
}

static bool wf_opt_compute_doms(WfOptIrArena* scratch, const WfOptFunc* fn, WfOptDomTree* dt)
{
    return wf_opt_compute_doms_ex(scratch, fn, dt, true);
}

// ---------------------------------------------------------------------------
// 7. Sound 2-Tier Iterative SSA Builder (#4337 Dominance-Frontier Fix)
// ---------------------------------------------------------------------------

static bool wf_opt_ssa_init(WfOptSsaBuilder* b, size_t scratch_bytes)
{
    memset(b, 0, sizeof(*b));
    return wf_opt_ir_arena_init(&b->scratch, scratch_bytes);
}

static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_init_sub_top(WfOptSsaBuilder* b, WfOptModule* mod, size_t scratch_bytes)
{
    bool ok = false;
    memset(b, 0, sizeof(*b));
    const size_t huge = (size_t)(UINT64_C(2) << 20);
    const size_t sz = (scratch_bytes + (size_t)63u) & ~(size_t)63u;
    if (mod->arena.base != NULL && mod->arena.cap > mod->arena.used && (mod->arena.cap - mod->arena.used) > sz + (18u << 20))
    {
        const size_t off = (mod->arena.cap - sz) & ~(huge - 1u);
        if (off > mod->arena.used)
        {
            const size_t actual = mod->arena.cap - off;
            const bool top_was_dirty = off + actual > mod->arena.dirty_top;
            b->scratch.base = mod->arena.base + off;
            b->scratch.used = 0u;
            b->scratch.cap = actual;
            b->scratch.dirty_top = actual;
            b->scratch.high_water = top_was_dirty
                                        ? actual
                                        : (off < mod->arena.high_water
                                               ? (off + actual < mod->arena.high_water ? actual : mod->arena.high_water - off)
                                               : 0u);
            b->scratch.generation = 1u;
            b->scratch.owned = false;
            mod->arena.cap = off;
            wf_opt_ir_arena_note_top(&mod->arena, off);
            ok = true;
        }
    }
    if (!ok)
    {
        ok = wf_opt_ir_arena_init_ex(&b->scratch, scratch_bytes, false);
    }
    return ok;
}

static void wf_opt_ssa_bind_mod(WfOptSsaBuilder* b, WfOptModule* mod)
{
    b->direct_mod = mod;
}

static void wf_opt_ssa_destroy(WfOptSsaBuilder* b)
{
    wf_opt_ir_arena_destroy(&b->scratch);
    memset(b, 0, sizeof(*b));
}

// Non-zero for ops requiring wf_opt_ssa_note_special_cold (PARAM, CALL*, INDIRECT_BR, BLOCKADDR).
static const uint8_t wf_ir_op_special_tbl[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) \
    [WF_IR_OP_##name] = (((uint32_t)(traits) & WF_IR_TR_SPECIAL) != 0u ? 1u : 0u),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

// Shared 64-byte zero dummy backing empty per-function auxiliary arrays (zero arena waste!).
static uint64_t wf_opt_empty_tbl[8];

// bit 0: remap op0; bit 1: also remap op1 & op2 (branchless!); bit 3: nonleaf call; bit 4: blockaddr; bit 5: ind_br.
static const uint8_t wf_ir_op_remap_tbl[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits)                                                       \
    [WF_IR_OP_##name] = (uint8_t)((((uint32_t)(traits) & WF_IR_TR_REMAP_OP0) != 0u ? 0x01u : 0u) |             \
                                  (((uint32_t)(traits) & WF_IR_TR_REMAP_OP12) != 0u ? 0x02u : 0u) |            \
                                  (((uint32_t)(traits) & WF_IR_TR_NONLEAF_CALL) != 0u ? 0x08u : 0u) |         \
                                  (((uint32_t)(traits) & WF_IR_TR_BLOCKADDR) != 0u ? 0x10u : 0u) |            \
                                  (((uint32_t)(traits) & WF_IR_TR_INDIRECT_BR) != 0u ? 0x20u : 0u)),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

// Branchless unified operand remapper using id_map[0..nd-1] = draft, id_map[nd..nd+nr-1] = reads, id_map[sentinel] = NONE!
static inline __attribute__((always_inline)) uint32_t wf_opt_ssa_remap_bf(const uint32_t* id_map, uint32_t nd,
                                                                          uint32_t sentinel, uint32_t op)
{
    const uint32_t r_idx = nd + (op & ~BUSTER_WF_IR_SSA_READ_TAG);
    const uint32_t mapped_idx = (op & BUSTER_WF_IR_SSA_READ_TAG) != 0u ? r_idx : op;
    const uint32_t safe_idx = (op == BUSTER_WF_IR_VAL_NONE || mapped_idx >= sentinel) ? sentinel : mapped_idx;
    return id_map[safe_idx];
}

static inline __attribute__((always_inline)) uint8_t wf_opt_ssa_val_ty(const WfOptSsaBuilder* b, uint32_t id)
{
    const bool is_r = (id & BUSTER_WF_IR_SSA_READ_TAG) != 0u;
    const uintptr_t p_r = (uintptr_t)b->ssa_read_ty + (uintptr_t)(id & ~BUSTER_WF_IR_SSA_READ_TAG);
    const uintptr_t p_d = (uintptr_t)b->draft_inst + (uintptr_t)id * sizeof(WfOptInst) + offsetof(WfOptInst, ty);
    uintptr_t p = is_r ? p_r : p_d;
    __asm__("" : "+r"(p));
    return *(const uint8_t*)p;
}

// Fused zero-tail AVX-512 copy for inst[] + aux[] pairs + branch-free masked ramp fill (cold slow-path only!).
static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_ssa_copy_and_ramp(
    WfOptInst* dst_i, const WfOptInst* src_i, WfOptInstAux* dst_a, const WfOptInstAux* src_a,
    uint32_t* ramp_dst, uint32_t base, uint32_t cnt)
{
    const __m512i v_ramp = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    __m512i v_cur = _mm512_add_epi32(_mm512_set1_epi32((int)base), v_ramp);
    if (BUSTER_LIKELY(cnt <= 4u))
    {
        _mm512_storeu_si512((void*)dst_i, _mm512_loadu_si512((const void*)src_i));
        _mm512_storeu_si512((void*)dst_a, _mm512_loadu_si512((const void*)src_a));
        const __mmask16 km = (__mmask16)((1u << cnt) - 1u);
        _mm512_mask_storeu_epi32((void*)ramp_dst, km, v_cur);
    }
    else
    {
        uint32_t q = 0u;
        do
        {
            _mm512_storeu_si512((void*)(dst_i + q), _mm512_loadu_si512((const void*)(src_i + q)));
            _mm512_storeu_si512((void*)(dst_a + q), _mm512_loadu_si512((const void*)(src_a + q)));
            q += 4u;
        } while (q < cnt);
        const __m512i v_step = _mm512_set1_epi32(16);
        uint32_t k = 0u;
        do
        {
            const uint32_t rem = cnt - k;
            const __mmask16 km = rem >= 16u ? (__mmask16)0xFFFFu : (__mmask16)((1u << rem) - 1u);
            _mm512_mask_storeu_epi32((void*)(ramp_dst + k), km, v_cur);
            v_cur = _mm512_add_epi32(v_cur, v_step);
            k += 16u;
        } while (k < cnt);
    }
}

// 100% branchless AVX-512 SSA_READ_TAG operand patcher (vpermd for nr <= 16, vpermt2d for nr <= 32, gather for nr > 32).
static BUSTER_WF_OPT_SSA_HOT void wf_opt_ssa_patch_reads_avx512(
    WfOptInst* insts, uint32_t inst_count, const uint32_t* read_to_final, uint32_t nr, uint32_t start_inst)
{
    uint32_t* const words = (uint32_t*)insts;
    const uint32_t total_words = inst_count * 4u;
    // Signed int32 > 0x3FFFFFFF iff bits[31:30] == 01 (BUSTER_WF_IR_SSA_READ_TAG); VAL_NONE (-1) and SSA IDs (< 2^30) are <= 0x3FFFFFFF.
    const __m512i v_low30 = _mm512_set1_epi32((int)UINT32_C(0x3FFFFFFF));
    uint32_t w = start_inst < inst_count ? (start_inst * 4u) : total_words;

    if (BUSTER_LIKELY(nr <= 16u))
    {
        const __mmask16 lm0 = nr == 16u ? (__mmask16)0xFFFFu : (__mmask16)((1u << nr) - 1u);
        const __m512i lut0 = _mm512_maskz_loadu_epi32(lm0, (const void*)read_to_final);
        while (w + 32u <= total_words)
        {
            const __m512i v0 = _mm512_loadu_si512((const void*)(words + w));
            const __m512i v1 = _mm512_loadu_si512((const void*)(words + w + 16u));
            const __mmask16 m0 = _mm512_mask_cmpgt_epi32_mask(0xEEEEu, v0, v_low30);
            const __mmask16 m1 = _mm512_mask_cmpgt_epi32_mask(0xEEEEu, v1, v_low30);
            const __m512i p0 = _mm512_permutexvar_epi32(v0, lut0);
            const __m512i p1 = _mm512_permutexvar_epi32(v1, lut0);
            _mm512_mask_storeu_epi32((void*)(words + w), m0, p0);
            _mm512_mask_storeu_epi32((void*)(words + w + 16u), m1, p1);
            w += 32u;
        }
        if (w + 16u <= total_words)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(words + w));
            const __mmask16 m = _mm512_mask_cmpgt_epi32_mask(0xEEEEu, v, v_low30);
            const __m512i patched = _mm512_permutexvar_epi32(v, lut0);
            _mm512_mask_storeu_epi32((void*)(words + w), m, patched);
            w += 16u;
        }
        if (w < total_words)
        {
            const __mmask16 valid_m = (__mmask16)((1u << (total_words - w)) - 1u);
            const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(words + w));
            const __mmask16 m = _mm512_mask_cmpgt_epi32_mask((__mmask16)(valid_m & 0xEEEEu), v, v_low30);
            const __m512i patched = _mm512_permutexvar_epi32(v, lut0);
            _mm512_mask_storeu_epi32((void*)(words + w), m, patched);
        }
    }
    else if (BUSTER_LIKELY(nr <= 32u))
    {
        const uint32_t r1 = nr - 16u;
        const __mmask16 lm1 = r1 == 16u ? (__mmask16)0xFFFFu : (__mmask16)((1u << r1) - 1u);
        const __m512i lut0 = _mm512_loadu_si512((const void*)read_to_final);
        const __m512i lut1 = _mm512_maskz_loadu_epi32(lm1, (const void*)(read_to_final + 16u));
        while (w + 16u <= total_words)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(words + w));
            const __mmask16 m = _mm512_mask_cmpgt_epi32_mask(0xEEEEu, v, v_low30);
            const __m512i patched = _mm512_permutex2var_epi32(lut0, v, lut1);
            _mm512_mask_storeu_epi32((void*)(words + w), m, patched);
            w += 16u;
        }
        if (w < total_words)
        {
            const __mmask16 valid_m = (__mmask16)((1u << (total_words - w)) - 1u);
            const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(words + w));
            const __mmask16 m = _mm512_mask_cmpgt_epi32_mask((__mmask16)(valid_m & 0xEEEEu), v, v_low30);
            const __m512i patched = _mm512_permutex2var_epi32(lut0, v, lut1);
            _mm512_mask_storeu_epi32((void*)(words + w), m, patched);
        }
    }
    else
    {
        while (w + 16u <= total_words)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(words + w));
            const __mmask16 m = _mm512_mask_cmpgt_epi32_mask(0xEEEEu, v, v_low30);
            if (m != 0u)
            {
                const __m512i idx = _mm512_and_si512(v, v_low30);
                const __m512i patched = _mm512_mask_i32gather_epi32(v, m, idx, (const void*)read_to_final, 4);
                _mm512_mask_storeu_epi32((void*)(words + w), m, patched);
            }
            w += 16u;
        }
        if (w < total_words)
        {
            const __mmask16 valid_m = (__mmask16)((1u << (total_words - w)) - 1u);
            const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(words + w));
            const __mmask16 m = _mm512_mask_cmpgt_epi32_mask((__mmask16)(valid_m & 0xEEEEu), v, v_low30);
            if (m != 0u)
            {
                const __m512i idx = _mm512_and_si512(v, v_low30);
                const __m512i patched = _mm512_mask_i32gather_epi32(v, m, idx, (const void*)read_to_final, 4);
                _mm512_mask_storeu_epi32((void*)(words + w), m, patched);
            }
        }
    }
}

// 100% branchless AVX-512 copy+patch of call_args[] through read_to_final[].
static BUSTER_WF_OPT_SSA_HOT void wf_opt_ssa_patch_call_args_avx512(
    uint32_t* dst, const uint32_t* src, uint32_t cnt, const uint32_t* read_to_final, uint32_t nr)
{
    const __m512i v_low30 = _mm512_set1_epi32((int)UINT32_C(0x3FFFFFFF));
    uint32_t i = 0u;
    if (BUSTER_LIKELY(nr <= 32u))
    {
        const uint32_t r0 = nr >= 16u ? 16u : nr;
        const uint32_t r1 = nr > 16u ? (nr - 16u) : 0u;
        const __mmask16 lm0 = r0 == 16u ? (__mmask16)0xFFFFu : (__mmask16)((1u << r0) - 1u);
        const __mmask16 lm1 = r1 == 16u ? (__mmask16)0xFFFFu : (__mmask16)((1u << r1) - 1u);
        const __m512i lut0 = _mm512_maskz_loadu_epi32(lm0, (const void*)read_to_final);
        const __m512i lut1 = _mm512_maskz_loadu_epi32(lm1, (const void*)(read_to_final + 16u));
        while (i + 16u <= cnt)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(src + i));
            const __mmask16 m = _mm512_cmpgt_epi32_mask(v, v_low30);
            const __m512i p = _mm512_permutex2var_epi32(lut0, v, lut1);
            _mm512_storeu_si512((void*)(dst + i), _mm512_mask_mov_epi32(v, m, p));
            i += 16u;
        }
        if (i < cnt)
        {
            const __mmask16 valid_m = (__mmask16)((1u << (cnt - i)) - 1u);
            const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(src + i));
            const __mmask16 m = _mm512_mask_cmpgt_epi32_mask(valid_m, v, v_low30);
            const __m512i p = _mm512_permutex2var_epi32(lut0, v, lut1);
            _mm512_mask_storeu_epi32((void*)(dst + i), valid_m, _mm512_mask_mov_epi32(v, m, p));
        }
    }
    else
    {
        while (i + 16u <= cnt)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(src + i));
            const __mmask16 m = _mm512_cmpgt_epi32_mask(v, v_low30);
            const __m512i idx = _mm512_and_si512(v, v_low30);
            const __m512i out = _mm512_mask_i32gather_epi32(v, m, idx, (const void*)read_to_final, 4);
            _mm512_storeu_si512((void*)(dst + i), out);
            i += 16u;
        }
        if (i < cnt)
        {
            const __mmask16 valid_m = (__mmask16)((1u << (cnt - i)) - 1u);
            const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(src + i));
            const __mmask16 m = _mm512_mask_cmpgt_epi32_mask(valid_m, v, v_low30);
            const __m512i idx = _mm512_and_si512(v, v_low30);
            const __m512i out = _mm512_mask_i32gather_epi32(v, m, idx, (const void*)read_to_final, 4);
            _mm512_mask_storeu_epi32((void*)(dst + i), valid_m, out);
        }
    }
}

// Branchless AVX-512 full operand remap through unified id_map[0..sentinel] for wf_opt_ssa_finalize_slow_cold.
static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_ssa_remap_all_avx512(
    WfOptInst* insts, uint32_t inst_count, const uint32_t* id_map, uint32_t nd, uint32_t sentinel)
{
    uint32_t* const words = (uint32_t*)insts;
    const uint32_t total_words = inst_count * 4u;
    const __m512i v_top2 = _mm512_set1_epi32((int)UINT32_C(0xC0000000));
    const __m512i v_tag = _mm512_set1_epi32((int)BUSTER_WF_IR_SSA_READ_TAG);
    const __m512i v_low30 = _mm512_set1_epi32((int)UINT32_C(0x3FFFFFFF));
    const __m512i v_nd = _mm512_set1_epi32((int)nd);
    const __m512i v_sent = _mm512_set1_epi32((int)sentinel);
    uint32_t w = 0u;
    while (w + 16u <= total_words)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(words + w));
        const __mmask16 is_r = _mm512_mask_cmpeq_epi32_mask(0xEEEEu, _mm512_and_si512(v, v_top2), v_tag);
        const __m512i mapped = _mm512_mask_add_epi32(v, is_r, _mm512_and_si512(v, v_low30), v_nd);
        const __mmask16 in_m = _mm512_mask_cmplt_epu32_mask(0xEEEEu, mapped, v_sent);
        const __m512i out = _mm512_mask_i32gather_epi32(v, in_m, mapped, (const void*)id_map, 4);
        _mm512_mask_storeu_epi32((void*)(words + w), in_m, out);
        w += 16u;
    }
    if (w < total_words)
    {
        const uint32_t rem = total_words - w;
        const __mmask16 valid_m = (__mmask16)((1u << rem) - 1u);
        const __mmask16 op_m = (__mmask16)(valid_m & 0xEEEEu);
        const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(words + w));
        const __mmask16 is_r = _mm512_mask_cmpeq_epi32_mask(op_m, _mm512_and_si512(v, v_top2), v_tag);
        const __m512i mapped = _mm512_mask_add_epi32(v, is_r, _mm512_and_si512(v, v_low30), v_nd);
        const __mmask16 in_m = _mm512_mask_cmplt_epu32_mask(op_m, mapped, v_sent);
        const __m512i out = _mm512_mask_i32gather_epi32(v, in_m, mapped, (const void*)id_map, 4);
        _mm512_mask_storeu_epi32((void*)(words + w), in_m, out);
    }
}

// Inline AVX-512 16-byte-element copy (eliminates ~85K glibc memcpy PLT calls across sqlite3.c basic blocks!).
static inline __attribute__((always_inline)) void wf_opt_ssa_copy16_inline(void* dst, const void* src, uint32_t cnt)
{
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    uint32_t rem = cnt;
    while (rem >= 4u)
    {
        _mm512_storeu_si512((void*)d, _mm512_loadu_si512((const void*)s));
        d += 64u;
        s += 64u;
        rem -= 4u;
    }
    while (rem != 0u)
    {
        _mm_storeu_si128((__m128i*)d, _mm_loadu_si128((const __m128i*)s));
        d += 16u;
        s += 16u;
        rem -= 1u;
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_alloc_slab_try(WfOptSsaBuilder* b, uint32_t max_blocks,
                                                                uint32_t max_insts, uint32_t max_vars,
                                                                bool need_slab_draft)
{
    bool ok = false;
    wf_opt_ir_arena_reset(&b->scratch);
    b->slab_end_used = 0u;
    b->slab_block_cap = 0u;
    b->slab_draft_cap = 0u;
    b->slab_var_cap = 0u;
    b->slab_draft_inst = NULL;
    b->slab_draft_aux = NULL;

    uint32_t bcap = max_blocks < 64u ? 64u : max_blocks;
    uint32_t dcap = max_insts < 256u ? 256u : max_insts;
    uint32_t vcap = max_vars < 64u ? 64u : max_vars;
    if (b->scratch.cap >= (UINT64_C(1) << 20))
    {
        if (bcap < 512u)
        {
            bcap = 512u;
        }
        if (dcap < 8192u)
        {
            dcap = 8192u;
        }
        if (vcap < 512u)
        {
            vcap = 512u;
        }
    }
    b->block_cap = bcap;
    b->draft_cap = dcap;
    b->var_cap = vcap;
    b->ssa_read_cap = b->dedup_default ? (vcap + 16u) : dcap;
    b->write_cap = b->dedup_default ? ((dcap >> 2) + 512u) : dcap;
    b->call_arg_cap = b->dedup_default ? ((dcap >> 1) + 512u) : dcap;
    b->switch_case_cap = b->dedup_default ? (bcap + 512u) : (bcap * 4u + 128u);
    b->ind_target_cap = b->dedup_default ? (bcap + 128u) : (bcap * 4u + 128u);
    b->const_pool_cap = (dcap >> 4) + 256u;

    b->vars = (WfOptSsaVar*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->var_cap * sizeof(WfOptSsaVar), 64u);
    b->bb_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_tail = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_count = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_flags = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_contig = (uint8_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap, 64u);
    b->bb_direct_phi_cnt = (uint8_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap, 64u);
    b->bb_write_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->emit_order = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->ssa_read_ty = (uint8_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->ssa_read_cap, 64u);
    b->ssa_read_escaped = (uint8_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->ssa_read_cap, 64u);
    b->ssa_read_var = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->ssa_read_cap * sizeof(uint32_t), 64u);
    uint32_t* const sbb_raw =
        (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->ssa_read_cap + 32u) * sizeof(uint32_t), 64u);
    b->ssa_read_bb = sbb_raw != NULL ? (sbb_raw + 16u) : NULL;
    b->writes = (WfOptSsaWriteRec*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->write_cap * sizeof(WfOptSsaWriteRec), 64u);
    b->call_args = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->call_arg_cap + 8u) * sizeof(uint32_t), 64u);
    b->switch_cases =
        (WfOptSwitchCase*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->switch_case_cap * sizeof(WfOptSwitchCase), 64u);
    b->ind_targets =
        (WfOptIndTarget*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->ind_target_cap * sizeof(WfOptIndTarget), 64u);
    b->const_pool =
        (WfOptConst128*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->const_pool_cap * sizeof(WfOptConst128), 64u);
    b->draft_next = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->draft_cap * sizeof(uint32_t), 64u);
    if (need_slab_draft)
    {
        b->slab_draft_inst =
            (WfOptInst*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->draft_cap + 8u) * sizeof(WfOptInst), 64u);
        b->slab_draft_aux =
            (WfOptInstAux*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->draft_cap + 8u) * sizeof(WfOptInstAux), 64u);
    }
    const bool draft_ok = !need_slab_draft || (b->slab_draft_inst != NULL && b->slab_draft_aux != NULL);
    if (b->vars != NULL && draft_ok && b->draft_next != NULL &&
        b->bb_head != NULL && b->bb_tail != NULL && b->bb_count != NULL && b->bb_flags != NULL &&
        b->bb_contig != NULL && b->bb_direct_phi_cnt != NULL && b->bb_write_head != NULL &&
        b->emit_order != NULL && b->ssa_read_ty != NULL && b->ssa_read_escaped != NULL && b->ssa_read_var != NULL &&
        b->ssa_read_bb != NULL && b->writes != NULL && b->call_args != NULL &&
        b->switch_cases != NULL && b->ind_targets != NULL && b->const_pool != NULL)
    {
        if (b->scratch.used * 2u <= b->scratch.cap)
        {
            b->slab_end_used = b->scratch.used;
            b->slab_block_cap = bcap;
            b->slab_draft_cap = dcap;
            b->slab_var_cap = vcap;
        }
        ok = true;
    }
    return ok;
}

static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_alloc_slab_cold(WfOptSsaBuilder* b, uint32_t max_blocks,
                                                                 uint32_t max_insts, uint32_t max_vars,
                                                                 bool need_slab_draft)
{
    bool ok = wf_opt_ssa_alloc_slab_try(b, max_blocks, max_insts, max_vars, need_slab_draft);
    if ((!ok || b->scratch.used + (size_t)(UINT64_C(64) << 10) > b->scratch.cap) && b->fallback_scratch.base != NULL)
    {
        b->scratch = b->fallback_scratch;
        b->fallback_scratch.base = NULL;
        ok = wf_opt_ssa_alloc_slab_try(b, max_blocks, max_insts, max_vars, need_slab_draft);
    }
    return ok;
}

static BUSTER_WF_OPT_SSA_HOT bool wf_opt_ssa_begin_func(WfOptSsaBuilder* b, uint32_t max_blocks, uint32_t max_insts, uint32_t max_vars)
{
    bool ok = true;
    b->var_count = 0u;
    b->home_requests = NULL;
    b->draft_count = 0u;
    b->block_count = 0u;
    b->emit_order_cnt = 0u;
    b->ssa_read_count = 0u;
    b->first_ssa_read_inst = UINT32_MAX;
    b->write_count = 0u;
    b->call_arg_count = 0u;
    b->switch_case_count = 0u;
    b->ind_target_count = 0u;
    b->const_pool_count = 0u;
    b->cur_bb = 0u;
    b->cur_bb_head = 0u;
    b->cur_bb_epoch = 1u;
    b->last_emit_bb = 0u;
    b->bb0_param_count = 0u;
    b->call_site_count = 0u;
    b->total_direct_phis = 0u;
    b->direct_phi_bb_cnt = 0u;
    b->spare_bb_cnt = 0u;
    b->late_alloca_id = UINT32_MAX;
    b->late_objects = 0u;
    b->late_frame_size = 0u;
    b->late_frame_align = 1u;
    b->direct_active = false;
    b->all_bb_contig = true;
    b->all_contig_in_order = true;
    b->cur_bb_contig = false;
    b->writes_monotonic = true;
    b->has_ind_br = false;
    b->has_addr_bb = false;
    b->first_label_reloc = UINT32_MAX;
    b->has_goto = true;
    b->has_expr_bb_switch = true;
    b->any_ssa_read_escaped = false;
    b->dedup_reads = b->dedup_default;
    memset(&b->promo_flags, 0, offsetof(WfOptSsaBuilder, late_sub) - offsetof(WfOptSsaBuilder, promo_flags));

    WfOptModule* const dm = b->direct_mod;
    const bool use_direct = (dm != NULL && dm->insts_buf != NULL && dm->aux_buf != NULL &&
                             dm->insts_used + 16u < dm->insts_cap &&
                             max_insts <= dm->insts_cap - dm->insts_used - 16u);
    const bool need_slab_draft = !use_direct;

    if (BUSTER_LIKELY(b->slab_end_used != 0u && max_blocks <= b->slab_block_cap &&
                      max_insts <= b->slab_draft_cap && max_vars <= b->slab_var_cap &&
                      (!need_slab_draft || b->slab_draft_inst != NULL)))
    {
        b->scratch.used = b->slab_end_used;
    }
    else
    {
        ok = wf_opt_ssa_alloc_slab_cold(b, max_blocks, max_insts, max_vars, need_slab_draft);
    }
    if (BUSTER_LIKELY(ok))
    {
        if (use_direct)
        {
            b->draft_inst = dm->insts_buf + dm->insts_used;
            b->draft_aux = dm->aux_buf + dm->insts_used;
            const uint32_t avail = dm->insts_cap - dm->insts_used - 16u;
            const uint32_t dlim = b->slab_draft_cap != 0u ? b->slab_draft_cap : b->draft_cap;
            b->draft_cap = avail < dlim ? avail : dlim;
            b->direct_active = true;
        }
        else
        {
            b->draft_inst = b->slab_draft_inst;
            b->draft_aux = b->slab_draft_aux;
            b->draft_cap = b->slab_draft_cap != 0u ? b->slab_draft_cap : b->draft_cap;
        }
    }
    return ok;
}

static inline bool wf_opt_ssa_bb_is_contig(const WfOptSsaBuilder* b, uint32_t bb)
{
    return b->all_bb_contig || b->bb_contig[bb] != 0u;
}

static BUSTER_WF_COLD void wf_opt_ssa_mark_bb_addr_taken_cold(WfOptSsaBuilder* b, uint32_t bb)
{
    if (!b->has_addr_bb)
    {
        memset(b->bb_flags, 0, (size_t)b->block_cap * sizeof(uint32_t));
        b->has_addr_bb = true;
    }
    if (bb < b->block_count)
    {
        b->bb_flags[bb] |= BUSTER_WF_BB_ADDR_TAKEN;
    }
}

static BUSTER_WF_OPT_SSA_HOT uint32_t wf_opt_ssa_new_block(WfOptSsaBuilder* b)
{
    uint32_t bb = BUSTER_WF_IR_BB_NONE;
    if (b->block_count < b->block_cap)
    {
        bb = b->block_count;
        b->block_count += 1u;
        b->bb_head[bb] = UINT32_MAX;
        b->bb_tail[bb] = UINT32_MAX;
        b->bb_count[bb] = 0u;
        b->bb_write_head[bb] = UINT32_MAX;
    }
    return bb;
}

static BUSTER_WF_COLD void wf_opt_ssa_restore_reentered_bb_cold(WfOptSsaBuilder* b, uint32_t bb)
{
    const uint32_t ep = b->cur_bb_epoch;
    for (uint32_t wi = b->bb_write_head[bb]; wi != UINT32_MAX; wi = b->writes[wi].next_in_bb)
    {
        WfOptSsaVar* const v = &b->vars[b->writes[wi].var_id];
        v->cur_bb_gen = ep;
        v->cur_bb_val = b->writes[wi].val_inst;
        v->last_write_epoch = ep;
        v->last_write_ev = wi;
    }
}

static inline void wf_opt_ssa_flush_cur_bb(WfOptSsaBuilder* b)
{
    if (b->cur_bb_contig)
    {
        const uint32_t cbb = b->cur_bb;
        const uint32_t cnt = b->draft_count - b->cur_bb_head;
        b->bb_count[cbb] = cnt;
        b->bb_tail[cbb] = cnt != 0u ? (b->draft_count - 1u) : UINT32_MAX;
    }
}

static BUSTER_WF_COLD void wf_opt_ssa_materialize_links_cold(WfOptSsaBuilder* b, uint32_t bb)
{
    if (bb == b->cur_bb)
    {
        wf_opt_ssa_flush_cur_bb(b);
    }
    if (b->all_bb_contig)
    {
        memset(b->bb_contig, 1, (size_t)b->block_cap);
        b->all_bb_contig = false;
    }
    if (b->bb_contig[bb] != 0u)
    {
        const uint32_t cnt = b->bb_count[bb];
        if (cnt != 0u)
        {
            const uint32_t h = b->bb_head[bb];
            for (uint32_t i = 0u; i + 1u < cnt; i += 1u)
            {
                b->draft_next[h + i] = h + i + 1u;
            }
            b->draft_next[h + cnt - 1u] = UINT32_MAX;
        }
        b->bb_contig[bb] = 0u;
    }
    if (bb == b->cur_bb)
    {
        b->cur_bb_contig = false;
    }
    b->all_contig_in_order = false;
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_ssa_set_block_slow_cold(WfOptSsaBuilder* b, uint32_t bb)
{
    if (b->emit_order_cnt != 0u && b->cur_bb < b->block_count && b->bb_count[b->cur_bb] == 0u &&
        b->emit_order[b->emit_order_cnt - 1u] == b->cur_bb)
    {
        if (b->bb_write_head[b->cur_bb] != UINT32_MAX)
        {
            b->writes_monotonic = false;
        }
        b->emit_order_cnt -= 1u;
        b->bb_head[b->cur_bb] = UINT32_MAX;
    }
    b->cur_bb = bb;
    b->cur_bb_epoch += 1u;
    if (bb < b->block_count)
    {
        if (b->bb_write_head[bb] != UINT32_MAX)
        {
            b->writes_monotonic = false;
            wf_opt_ssa_restore_reentered_bb_cold(b, bb);
        }
        if (wf_opt_ssa_bb_is_contig(b, bb))
        {
            if (b->bb_count[bb] == 0u)
            {
                if (b->bb_head[bb] == UINT32_MAX && b->emit_order_cnt < b->block_cap)
                {
                    b->emit_order[b->emit_order_cnt++] = bb;
                }
                b->bb_head[bb] = b->draft_count;
                b->cur_bb_head = b->draft_count;
                if (bb < b->last_emit_bb)
                {
                    b->all_contig_in_order = false;
                }
                b->last_emit_bb = bb;
                b->cur_bb_contig = true;
            }
            else if (b->bb_tail[bb] + 1u == b->draft_count)
            {
                b->writes_monotonic = false;
                b->cur_bb_head = b->draft_count - b->bb_count[bb];
                b->cur_bb_contig = true;
            }
            else
            {
                b->writes_monotonic = false;
                b->cur_bb_contig = false;
            }
        }
        else
        {
            b->writes_monotonic = false;
            b->cur_bb_contig = false;
        }
    }
    else
    {
        b->cur_bb_contig = false;
    }
}

static BUSTER_WF_OPT_SSA_HOT void wf_opt_ssa_set_block(WfOptSsaBuilder* b, uint32_t bb)
{
    const uint32_t prev_bb = b->cur_bb;
    if (BUSTER_LIKELY(bb != prev_bb || !b->cur_bb_contig))
    {
        const uint32_t dc = b->draft_count;
        bool prev_ok = true;
        if (BUSTER_LIKELY(b->cur_bb_contig))
        {
            const uint32_t cnt = dc - b->cur_bb_head;
            b->bb_count[prev_bb] = cnt;
            b->bb_tail[prev_bb] = cnt != 0u ? (dc - 1u) : UINT32_MAX;
            if (BUSTER_UNLIKELY(cnt == 0u))
            {
                if (BUSTER_LIKELY(b->bb_write_head[prev_bb] == UINT32_MAX && b->emit_order_cnt != 0u &&
                                  b->emit_order[b->emit_order_cnt - 1u] == prev_bb))
                {
                    b->emit_order_cnt -= 1u;
                    b->bb_head[prev_bb] = UINT32_MAX;
                }
                else
                {
                    prev_ok = false;
                }
            }
        }
        else
        {
            prev_ok = (b->emit_order_cnt == 0u);
        }
        if (BUSTER_LIKELY(prev_ok && bb < b->block_count && b->bb_head[bb] == UINT32_MAX &&
                          b->bb_write_head[bb] == UINT32_MAX && wf_opt_ssa_bb_is_contig(b, bb) &&
                          b->emit_order_cnt < b->block_cap))
        {
            b->cur_bb = bb;
            b->cur_bb_head = dc;
            b->cur_bb_epoch += 1u;
            b->emit_order[b->emit_order_cnt++] = bb;
            b->bb_head[bb] = dc;
            if (BUSTER_UNLIKELY(bb < b->last_emit_bb))
            {
                b->all_contig_in_order = false;
            }
            b->last_emit_bb = bb;
            b->cur_bb_contig = true;
        }
        else
        {
            wf_opt_ssa_set_block_slow_cold(b, bb);
        }
    }
}

static BUSTER_WF_COLD void wf_opt_ssa_note_special_cold(WfOptSsaBuilder* b, uint32_t bb, uint8_t op, uint16_t flags,
                                                        uint64_t imm_u64)
{
    if (((uint32_t)(op - WF_IR_OP_CALL) <= 3u) || ((flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) != 0u))
    {
        b->call_site_count += 1u;
        if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_SYSCALL)
        {
            const uint32_t off = wf_ir_aux_lo(imm_u64);
            const uint32_t ac = wf_ir_aux_hi(imm_u64);
            const uint32_t nr = b->ssa_read_count;
            if (nr != 0u && off + ac <= b->call_arg_count)
            {
                for (uint32_t a = 0u; a < ac; a += 1u)
                {
                    const uint32_t av = b->call_args[off + a];
                    if ((av & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
                    {
                        const uint32_t r = av & ~BUSTER_WF_IR_SSA_READ_TAG;
                        if (r < nr && b->ssa_read_bb[r] != bb)
                        {
                            b->ssa_read_escaped[r] = 1u;
                            b->any_ssa_read_escaped = true;
                        }
                    }
                }
            }
        }
    }
    else if (op == WF_IR_OP_INDIRECT_BR)
    {
        b->has_ind_br = true;
    }
    else if (op == WF_IR_OP_BLOCKADDR)
    {
        wf_opt_ssa_mark_bb_addr_taken_cold(b, wf_ir_aux_lo(imm_u64));
    }
    else if (bb == 0u && op == WF_IR_OP_PARAM)
    {
        const uint32_t prev_cnt = (b->cur_bb_contig && b->cur_bb == 0u) ? ((b->draft_count - 1u) - b->cur_bb_head) : b->bb_count[0];
        if (prev_cnt != b->bb0_param_count)
        {
            if (b->cur_bb_contig && b->cur_bb == 0u)
            {
                b->bb_count[0] = prev_cnt;
                b->bb_tail[0] = prev_cnt != 0u ? (b->cur_bb_head + prev_cnt - 1u) : UINT32_MAX;
                b->cur_bb_contig = false;
            }
            wf_opt_ssa_materialize_links_cold(b, 0u);
        }
        b->bb0_param_count += 1u;
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_ssa_emit_in_bb(WfOptSsaBuilder* b, uint32_t bb, uint8_t op, uint8_t ty,
                                                                uint16_t flags, uint32_t op0, uint32_t op1, uint32_t op2,
                                                                uint64_t imm_u64, uint32_t alias_id, uint32_t meta)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    wf_opt_ssa_flush_cur_bb(b);
    if (bb < b->block_count && b->draft_count < b->draft_cap)
    {
        id = b->draft_count;
        b->draft_count += 1u;
        WfOptInst* const di = &b->draft_inst[id];
        WfOptInstAux* const da = &b->draft_aux[id];
        di->op = op;
        di->ty = ty;
        di->flags = flags;
        di->op0 = op0;
        di->op1 = op1;
        di->op2 = op2;
        da->imm_u64 = imm_u64;
        da->alias_id = alias_id;
        da->meta = meta;
        b->draft_next[id] = UINT32_MAX;
        if (BUSTER_UNLIKELY((wf_ir_op_special_tbl[op] | (flags & BUSTER_WF_IR_F_IMPLICIT_HELPER)) != 0u))
        {
            const bool saved_c = b->cur_bb_contig;
            b->cur_bb_contig = false;
            wf_opt_ssa_note_special_cold(b, bb, op, flags, imm_u64);
            if (bb != 0u || wf_opt_ssa_bb_is_contig(b, 0u))
            {
                b->cur_bb_contig = saved_c;
            }
        }
        const uint32_t tail = b->bb_tail[bb];
        if (tail == UINT32_MAX)
        {
            if (bb < b->last_emit_bb)
            {
                b->all_contig_in_order = false;
            }
            b->last_emit_bb = bb;
            if (b->bb_head[bb] == UINT32_MAX && b->emit_order_cnt < b->block_cap)
            {
                b->emit_order[b->emit_order_cnt++] = bb;
            }
            b->bb_head[bb] = id;
            b->bb_tail[bb] = id;
        }
        else if (bb == 0u && !wf_ir_op_is_terminator(op) && wf_ir_op_is_terminator(b->draft_inst[tail].op))
        {
            // Hoist non-terminators (e.g. entry-block ALLOCA) right BEFORE bb0's existing terminator!
            wf_opt_ssa_materialize_links_cold(b, 0u);
            if (b->bb_head[0] == tail)
            {
                b->draft_next[id] = tail;
                b->bb_head[0] = id;
            }
            else
            {
                uint32_t prev = b->bb_head[0];
                while (prev != UINT32_MAX && b->draft_next[prev] != tail)
                {
                    prev = b->draft_next[prev];
                }
                if (prev != UINT32_MAX)
                {
                    b->draft_next[prev] = id;
                    b->draft_next[id] = tail;
                }
                else
                {
                    b->draft_next[tail] = id;
                    b->bb_tail[0] = id;
                }
            }
        }
        else
        {
            if (id != tail + 1u)
            {
                wf_opt_ssa_materialize_links_cold(b, bb);
                b->draft_next[tail] = id;
            }
            else if (!wf_opt_ssa_bb_is_contig(b, bb))
            {
                b->draft_next[tail] = id;
            }
            b->bb_tail[bb] = id;
        }
        b->bb_count[bb] += 1u;
        if (bb != b->cur_bb && b->cur_bb < b->block_count)
        {
            if (b->bb_count[b->cur_bb] == 0u)
            {
                b->bb_head[b->cur_bb] = b->draft_count;
                b->cur_bb_head = b->draft_count;
            }
            else
            {
                b->cur_bb_contig = false;
            }
        }
        else if (bb == b->cur_bb && b->cur_bb_contig)
        {
            b->cur_bb_head = b->draft_count - b->bb_count[bb];
        }
    }
    return id;
}

static BUSTER_WF_COLD void wf_opt_ssa_emit_link_cold(WfOptSsaBuilder* b, uint32_t bb, uint32_t dc)
{
    const uint32_t tail = b->bb_tail[bb];
    b->draft_next[dc] = UINT32_MAX;
    if (tail == UINT32_MAX)
    {
        if (bb < b->last_emit_bb)
        {
            b->all_contig_in_order = false;
        }
        b->last_emit_bb = bb;
        if (b->bb_head[bb] == UINT32_MAX && b->emit_order_cnt < b->block_cap)
        {
            b->emit_order[b->emit_order_cnt++] = bb;
        }
        b->bb_head[bb] = dc;
    }
    else
    {
        if (wf_opt_ssa_bb_is_contig(b, bb))
        {
            wf_opt_ssa_materialize_links_cold(b, bb);
        }
        b->draft_next[tail] = dc;
    }
    b->bb_tail[bb] = dc;
    b->bb_count[bb] += 1u;
}

// Fast-path emitter for ops known not to be CALL/PARAM/INDIRECT_BR/BLOCKADDR/IMPLICIT_HELPER (or tracked by caller).
static inline __attribute__((always_inline)) uint32_t wf_opt_ssa_emit_fast(
    WfOptSsaBuilder* b, uint8_t op, uint8_t ty, uint16_t flags,
    uint32_t op0, uint32_t op1, uint32_t op2, uint64_t imm_u64, uint32_t alias_id, uint32_t meta)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    const uint32_t bb = b->cur_bb;
    const uint32_t dc = b->draft_count;
    if (BUSTER_LIKELY(bb < b->block_count && dc < b->draft_cap))
    {
        id = dc;
        b->draft_count = dc + 1u;
        WfOptInst* const di = &b->draft_inst[dc];
        WfOptInstAux* const da = &b->draft_aux[dc];
        di->op = op;
        di->ty = ty;
        di->flags = flags;
        di->op0 = op0;
        di->op1 = op1;
        di->op2 = op2;
        da->imm_u64 = imm_u64;
        da->alias_id = alias_id;
        da->meta = meta;
        if (BUSTER_UNLIKELY(!b->cur_bb_contig))
        {
            wf_opt_ssa_emit_link_cold(b, bb, dc);
        }
    }
    return id;
}

// Fast-path hot emitter into cur_bb: zero tail/count stores on 99.5% of blocks!
static inline uint32_t wf_opt_ssa_emit(
    WfOptSsaBuilder* b, uint8_t op, uint8_t ty, uint16_t flags,
    uint32_t op0, uint32_t op1, uint32_t op2, uint64_t imm_u64, uint32_t alias_id, uint32_t meta)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    const uint32_t bb = b->cur_bb;
    const uint32_t dc = b->draft_count;
    if (BUSTER_LIKELY(bb < b->block_count && dc < b->draft_cap))
    {
        id = dc;
        b->draft_count = dc + 1u;
        WfOptInst* const di = &b->draft_inst[dc];
        WfOptInstAux* const da = &b->draft_aux[dc];
        di->op = op;
        di->ty = ty;
        di->flags = flags;
        di->op0 = op0;
        di->op1 = op1;
        di->op2 = op2;
        da->imm_u64 = imm_u64;
        da->alias_id = alias_id;
        da->meta = meta;
        if (BUSTER_UNLIKELY((wf_ir_op_special_tbl[op] | (flags & BUSTER_WF_IR_F_IMPLICIT_HELPER)) != 0u))
        {
            wf_opt_ssa_note_special_cold(b, bb, op, flags, imm_u64);
        }
        if (BUSTER_UNLIKELY(!b->cur_bb_contig))
        {
            wf_opt_ssa_emit_link_cold(b, bb, dc);
        }
    }
    return id;
}

// Direct 2-predecessor PHI2 emitter for structured joins (&&, ||, ?:) with zero SSA variable / IDF overhead!
// Precondition: cur_bb is a fresh join block whose only two incoming edges are pred0_bb and pred1_bb (pred0_bb != pred1_bb).
static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_ssa_emit_direct_phi2(WfOptSsaBuilder* b, uint8_t ty, uint32_t pred0_bb, uint32_t val0,
                                                   uint32_t pred1_bb, uint32_t val1)
{
    if (BUSTER_UNLIKELY((val0 & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG ||
                        (val1 & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG))
    {
        b->any_ssa_read_escaped = true;
    }
    const uint32_t op0 = pred0_bb < pred1_bb ? val0 : val1;
    const uint32_t op1 = pred0_bb < pred1_bb ? val1 : val0;
    const uint32_t id = wf_opt_ssa_emit_fast(b, WF_IR_OP_PHI2, ty, 0u, op0, op1, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
    if (id != BUSTER_WF_IR_VAL_NONE && b->cur_bb < b->block_count)
    {
        if (b->total_direct_phis == 0u)
        {
            memset(b->bb_direct_phi_cnt, 0, (size_t)b->block_cap);
        }
        if (b->bb_direct_phi_cnt[b->cur_bb] == 0u && b->direct_phi_bb_cnt < 64u)
        {
            b->direct_phi_bbs[b->direct_phi_bb_cnt++] = b->cur_bb;
        }
        else if (b->bb_direct_phi_cnt[b->cur_bb] == 0u)
        {
            b->direct_phi_bb_cnt = 65u;
        }
        b->bb_direct_phi_cnt[b->cur_bb] += 1u;
        b->total_direct_phis += 1u;
    }
    return id;
}

// Whether wf_opt_ssa_go_back can open block BB again: the COUNT blocks behind it, the current one among them, are the last ones, and
// nothing was written to a variable there.
static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_can_go_back(const WfOptSsaBuilder* b, uint32_t bb, uint32_t count)
{
    const uint32_t n = b->emit_order_cnt;
    bool ok = b->all_bb_contig && b->cur_bb_contig && n > count && b->emit_order[n - 1u] == b->cur_bb && b->emit_order[n - 1u - count] == bb;
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        ok = b->bb_write_head[b->emit_order[n - 1u - i]] == UINT32_MAX;
    }
    return ok;
}

// Opens block BB again, whose last row is the one before END, and forgets all rows from there on with the COUNT blocks they are in.
static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_ssa_go_back(WfOptSsaBuilder* b, uint32_t bb, uint32_t end, uint32_t count)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        b->emit_order_cnt -= 1u;
        const uint32_t gone = b->emit_order[b->emit_order_cnt];
        if (b->total_direct_phis != 0u && b->bb_direct_phi_cnt[gone] != 0u)
        {
            b->total_direct_phis -= b->bb_direct_phi_cnt[gone];
            b->bb_direct_phi_cnt[gone] = 0u;
            b->direct_phi_bb_cnt -= b->direct_phi_bb_cnt <= 64u ? 1u : 0u;
        }
        b->bb_head[gone] = UINT32_MAX;
        b->bb_tail[gone] = UINT32_MAX;
        b->bb_count[gone] = 0u;
    }
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        // The newest number is free again. Another one waits for the next block.
        const uint32_t gone = b->emit_order[b->emit_order_cnt + i];
        if (gone + 1u == b->block_count)
        {
            b->block_count = gone;
        }
        else if (b->spare_bb_cnt < sizeof(b->spare_bbs) / sizeof(b->spare_bbs[0]))
        {
            b->spare_bbs[b->spare_bb_cnt] = gone;
            b->spare_bb_cnt += 1u;
        }
    }
    b->draft_count = end;
    b->cur_bb = bb;
    b->cur_bb_head = b->bb_head[bb];
    b->last_emit_bb = bb;
    // What it knew of its variables is forgotten: only a test of a value that it has already may follow.
    b->cur_bb_epoch += 1u;
}

// AT, a multiple of 16 with ALIGN - 16 bytes to spare behind it, moved up to the next multiple of ALIGN, in block BB.
static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_ssa_round_up(WfOptSsaBuilder* b, uint32_t bb, uint32_t at, uint32_t align)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    if (align > 16u && at != none)
    {
        const uint32_t from = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, 0u, at, none, none, 0u, 0u, 0u);
        const uint32_t room = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, none, none, none, align - 16u, 0u, 0u);
        const uint32_t end = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_ADD, WF_IR_TY_I64, 0u, from, room, none, 0u, 0u, 0u);
        const uint32_t mask = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, none, none, none, ~(uint64_t)(align - 1u), 0u, 0u);
        const uint32_t to = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_AND, WF_IR_TY_I64, 0u, end, mask, none, 0u, 0u, 0u);
        at = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, 0u, to, none, none, 0u, 0u, 0u);
    }
    return at;
}

// Reserves as many placeholders behind the last one as late_objects says. One that stays is a constant that nothing uses.
BUSTER_WF_COLD
static void wf_opt_ssa_reserve_objects_cold(WfOptSsaBuilder* b)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    uint32_t count = 0u;
    while (count < b->late_objects && wf_opt_ssa_emit(b, WF_IR_OP_ICONST, WF_IR_TY_I32, 0u, none, none, none, 0u, 0u, 0u) == b->late_alloca_id + 1u + count)
    {
        count += 1u;
    }
    b->late_objects = count;
}

// Reserves one placeholder in bb0 right before bb0's branch terminator so late cur_bb > 0 static allocas never shatter bb0.
static inline void wf_opt_ssa_ensure_late_stack(WfOptSsaBuilder* b)
{
    if (BUSTER_UNLIKELY(b->cur_bb == 0u && b->late_alloca_id == UINT32_MAX))
    {
        const uint32_t none = BUSTER_WF_IR_VAL_NONE;
        b->late_alloca_id = wf_opt_ssa_emit(b, WF_IR_OP_ICONST, WF_IR_TY_I32, 0u, none, none, none, 0u, 0u, 0u);
        if (BUSTER_UNLIKELY(b->late_objects != 0u))
        {
            wf_opt_ssa_reserve_objects_cold(b);
        }
    }
}

// Freezes a same-block SSA_READ_TAG into a plain SSA BITCAST before a block switch or PHI2 so finalize stays zero-copy!
static inline uint32_t wf_opt_ssa_freeze_read(WfOptSsaBuilder* b, uint32_t id)
{
    uint32_t out = id;
    if (BUSTER_UNLIKELY((id & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG))
    {
        const uint32_t r = id & ~BUSTER_WF_IR_SSA_READ_TAG;
        if (r < b->ssa_read_count && b->ssa_read_bb[r] == b->cur_bb)
        {
            const uint32_t none = BUSTER_WF_IR_VAL_NONE;
            out = wf_opt_ssa_emit(b, WF_IR_OP_BITCAST, b->ssa_read_ty[r], 0u, id, none, none, 0u, 0u, 0u);
        }
    }
    return out;
}

// The variable that ID is a read of in cur_bb, if it still has that value there, else UINT32_MAX.
static inline uint32_t wf_opt_ssa_var_of(const WfOptSsaBuilder* b, uint32_t id)
{
    const uint32_t r = id & ~BUSTER_WF_IR_SSA_READ_TAG;
    uint32_t var = UINT32_MAX;
    if ((id & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG && r < b->ssa_read_count && b->ssa_read_bb[r] == b->cur_bb)
    {
        const WfOptSsaVar* const v = &b->vars[b->ssa_read_var[r]];
        var = v->cur_bb_gen == b->cur_bb_epoch && v->cur_bb_val == id ? b->ssa_read_var[r] : var;
    }
    return var;
}

// Freezes a terminator condition SSA_READ_TAG if its variable was also written in cur_bb (avoids home-write clobber!).
static inline uint32_t wf_opt_ssa_freeze_clobbered_read(WfOptSsaBuilder* b, uint32_t id)
{
    uint32_t out = id;
    if (BUSTER_UNLIKELY((id & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG))
    {
        const uint32_t r = id & ~BUSTER_WF_IR_SSA_READ_TAG;
        if (r < b->ssa_read_count && b->ssa_read_bb[r] == b->cur_bb &&
            b->vars[b->ssa_read_var[r]].last_write_epoch == b->cur_bb_epoch)
        {
            const uint32_t none = BUSTER_WF_IR_VAL_NONE;
            out = wf_opt_ssa_emit(b, WF_IR_OP_BITCAST, b->ssa_read_ty[r], 0u, id, none, none, 0u, 0u, 0u);
        }
    }
    return out;
}

// Address of stack-homed variable VID in cur_bb (dominates every block since alloca_inst lives in bb0).
static inline uint32_t wf_opt_ssa_var_addr(WfOptSsaBuilder* b, uint32_t vid)
{
    const WfOptSsaVar* const v = &b->vars[vid];
    uint32_t ptr = v->alloca_inst;
    if (BUSTER_UNLIKELY(v->alloca_off != 0u && ptr != BUSTER_WF_IR_VAL_NONE))
    {
        const uint32_t none = BUSTER_WF_IR_VAL_NONE;
        const uint32_t off_id = wf_opt_ssa_emit(b, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, none, none, none,
                                                (uint64_t)v->alloca_off, 0u, 0u);
        ptr = wf_opt_ssa_emit(b, WF_IR_OP_PTRADD, WF_IR_TY_PTR, 0u, ptr, off_id, none, 0u, 0u, 0u);
    }
    return ptr;
}

static BUSTER_WF_OPT_SSA_SCAL_OZ uint32_t wf_opt_ssa_append_late_sub_cold(WfOptSsaBuilder* b, uint32_t aid,
                                                                           uint32_t sz, uint32_t al)
{
    const uint32_t prev_sz = b->late_frame_size;
    const uint32_t off = (prev_sz + al - 1u) & ~(al - 1u);
    b->late_frame_size = off + sz;
    if (al > (uint32_t)b->late_frame_align)
    {
        b->late_frame_align = (uint16_t)al;
    }
    b->draft_aux[aid].imm_u64 = wf_ir_aux_pack(b->late_frame_size, (uint32_t)b->late_frame_align);
    b->draft_aux[aid].meta = wf_ir_meta_pack(b->late_frame_align, 0u);
    if ((b->promo_flags & BUSTER_WF_SSA_PF_LATE_SUB_OVERFLOW) == 0u)
    {
        if (b->late_sub_count == 1u)
        {
            b->late_sub = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, 192u * sizeof(uint32_t), 64u);
            if (b->late_sub != NULL)
            {
                b->late_sub[0] = 0u;
                b->late_sub[64] = prev_sz;
                b->late_sub[128] = b->late_sub0_vid;
                b->late_sub[1] = off;
                b->late_sub[65] = sz;
                b->late_sub[129] = UINT32_MAX;
                b->late_sub_count = 2u;
            }
            else
            {
                b->promo_flags |= BUSTER_WF_SSA_PF_LATE_SUB_OVERFLOW;
                if (b->late_sub0_vid < b->var_count)
                {
                    const uint8_t rf = b->vars[b->late_sub0_vid].read_flags;
                    if ((rf & BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) != 0u)
                    {
                        b->unaddressed_small_scalars -= 1u;
                    }
                    if ((rf & BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL) != 0u)
                    {
                        b->addr_taken_small_scalars -= 1u;
                    }
                    b->vars[b->late_sub0_vid].read_flags =
                        (uint8_t)(rf & ~(BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL | BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL));
                }
            }
        }
        else if (b->late_sub_count >= 2u && b->late_sub_count < 64u && b->late_sub != NULL)
        {
            b->late_sub[b->late_sub_count] = off;
            b->late_sub[64u + (uint32_t)b->late_sub_count] = sz;
            b->late_sub[128u + (uint32_t)b->late_sub_count] = UINT32_MAX;
            b->late_sub_count += 1u;
        }
        else
        {
            b->promo_flags |= BUSTER_WF_SSA_PF_LATE_SUB_OVERFLOW;
            if (b->late_sub != NULL)
            {
                for (uint32_t k = 0u; k < (uint32_t)b->late_sub_count; k += 1u)
                {
                    const uint32_t v = b->late_sub[128u + k];
                    if (v < b->var_count)
                    {
                        const uint8_t rf = b->vars[v].read_flags;
                        if ((rf & BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) != 0u)
                        {
                            b->unaddressed_small_scalars -= 1u;
                        }
                        if ((rf & BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL) != 0u)
                        {
                            b->addr_taken_small_scalars -= 1u;
                        }
                        b->vars[v].read_flags =
                            (uint8_t)(rf & ~(BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL | BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL));
                    }
                }
            }
        }
    }
    return off;
}

static BUSTER_WF_OPT_SSA_PROMO_COLD uint32_t wf_opt_ssa_count_bb0_param_agg_cold(const WfOptSsaBuilder* b,
                                                                                 uint32_t first, uint32_t np,
                                                                                 uint32_t cnt, uint32_t nd)
{
    while (np < cnt && b->draft_inst[first + np].op == WF_IR_OP_AGG_GET && b->draft_inst[first + np].op0 < nd &&
           b->draft_inst[b->draft_inst[first + np].op0].op == WF_IR_OP_PARAM)
    {
        np += 1u;
    }
    return np;
}

static BUSTER_WF_OPT_SSA_PROMO_COLD uint32_t wf_opt_ssa_copy_bb0_param_agg_cold(const WfOptSsaBuilder* b, WfOptFunc* fn,
                                                                                uint32_t* draft_to_final, uint32_t out_i)
{
    const uint32_t nd = b->draft_count;
    for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
    {
        const WfOptInst din = b->draft_inst[di];
        if (din.op == WF_IR_OP_AGG_GET && din.op0 < nd && b->draft_inst[din.op0].op == WF_IR_OP_PARAM)
        {
            draft_to_final[di] = out_i;
            fn->insts[out_i] = din;
            fn->aux[out_i] = b->draft_aux[di];
            out_i += 1u;
        }
    }
    return out_i;
}

static BUSTER_WF_OPT_SSA_PROMO_COLD uint32_t wf_opt_ssa_copy_bb0_non_param_agg_cold(const WfOptSsaBuilder* b,
                                                                                    WfOptFunc* fn,
                                                                                    uint32_t* draft_to_final,
                                                                                    uint32_t out_i)
{
    const uint32_t nd = b->draft_count;
    for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
    {
        const WfOptInst din = b->draft_inst[di];
        const bool is_pag = din.op == WF_IR_OP_AGG_GET && din.op0 < nd && b->draft_inst[din.op0].op == WF_IR_OP_PARAM;
        if (din.op != WF_IR_OP_PARAM && !is_pag)
        {
            draft_to_final[di] = out_i;
            fn->insts[out_i] = din;
            fn->aux[out_i] = b->draft_aux[di];
            out_i += 1u;
        }
    }
    return out_i;
}

static BUSTER_WF_OPT_SSA_PROMO_COLD uint32_t wf_opt_ssa_copy_bb0_single_agg_cold(const WfOptSsaBuilder* b,
                                                                                 WfOptFunc* fn,
                                                                                 uint32_t* draft_to_final,
                                                                                 const uint8_t* needs_undef,
                                                                                 uint32_t* cur_val, uint32_t nv)
{
    uint32_t out_i = 0u;
    for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
    {
        if (b->draft_inst[di].op == WF_IR_OP_PARAM)
        {
            draft_to_final[di] = out_i;
            fn->insts[out_i] = b->draft_inst[di];
            fn->aux[out_i] = b->draft_aux[di];
            out_i += 1u;
        }
    }
    out_i = wf_opt_ssa_copy_bb0_param_agg_cold(b, fn, draft_to_final, out_i);
    for (uint32_t v = 0u; v < nv; v += 1u)
    {
        if (needs_undef[v] != 0u)
        {
            cur_val[v] = out_i;
            WfOptInst* const ui = &fn->insts[out_i];
            WfOptInstAux* const ua = &fn->aux[out_i];
            ui->op = WF_IR_OP_UNDEF;
            ui->ty = b->vars[v].ir_ty;
            ui->flags = 0u;
            ui->op0 = BUSTER_WF_IR_VAL_NONE;
            ui->op1 = BUSTER_WF_IR_VAL_NONE;
            ui->op2 = BUSTER_WF_IR_VAL_NONE;
            ua->imm_u64 = 0u;
            ua->alias_id = 0u;
            ua->meta = 0u;
            out_i += 1u;
        }
    }
    return wf_opt_ssa_copy_bb0_non_param_agg_cold(b, fn, draft_to_final, out_i);
}

static BUSTER_WF_OPT_SSA_SCAL_COLD uint32_t wf_opt_ssa_find_late_vid(const WfOptSsaBuilder* ssa, uint64_t off)
{
    uint32_t vid = UINT32_MAX;
    if ((ssa->promo_flags & BUSTER_WF_SSA_PF_LATE_SUB_OVERFLOW) == 0u)
    {
        if (ssa->late_sub_count == 1u)
        {
            vid = off == 0u ? ssa->late_sub0_vid : UINT32_MAX;
        }
        else if (ssa->late_sub_count >= 2u && ssa->late_sub != NULL)
        {
            uint32_t lo = 0u;
            uint32_t hi = ssa->late_sub_count;
            while (lo < hi)
            {
                const uint32_t mid = (lo + hi) >> 1;
                if ((uint64_t)ssa->late_sub[mid] < off)
                {
                    lo = mid + 1u;
                }
                else
                {
                    hi = mid;
                }
            }
            if (lo < (uint32_t)ssa->late_sub_count && (uint64_t)ssa->late_sub[lo] == off)
            {
                vid = ssa->late_sub[128u + lo];
            }
        }
    }
    return vid;
}

static BUSTER_WF_OPT_SSA_SCAL_OZ void wf_opt_ssa_note_small_scalar_cold(WfOptSsaBuilder* b, uint32_t var_id,
                                                                        uint8_t ir_ty, uint32_t size, uint16_t align)
{
    if (size >= 1u && (size & (size - 1u)) == 0u && align <= 16u && wf_ir_type_bytes(ir_ty) == size)
    {
        const bool is_late = b->vars[var_id].alloca_inst == b->late_alloca_id;
        if (is_late)
        {
            if ((b->promo_flags & BUSTER_WF_SSA_PF_LATE_SUB_OVERFLOW) == 0u)
            {
                b->promo_flags |= BUSTER_WF_SSA_PF_SMALL_ALLOCA;
                b->vars[var_id].read_flags = BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL;
                b->unaddressed_small_scalars += 1u;
                if (b->late_sub_count == 1u)
                {
                    b->late_sub0_vid = var_id;
                }
                else if (b->late_sub_count >= 2u && b->late_sub != NULL)
                {
                    b->late_sub[128u + (uint32_t)b->late_sub_count - 1u] = var_id;
                }
            }
        }
        else
        {
            b->promo_flags |= BUSTER_WF_SSA_PF_SMALL_ALLOCA;
            b->vars[var_id].read_flags = BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL;
            b->unaddressed_small_scalars += 1u;
            if (b->small_scal_count < 128u && var_id <= UINT16_MAX)
            {
                b->small_scal_vids[b->small_scal_count++] = (uint16_t)var_id;
            }
            else
            {
                b->small_scal_count = 129u;
            }
        }
    }
}

static BUSTER_WF_OPT_SSA_SCAL_OZ void wf_opt_ssa_remap_promo_cold(WfOptSsaBuilder* b, const uint32_t* draft_to_final,
                                                                  uint32_t nd)
{
    if (b->late_alloca_id < nd)
    {
        b->late_alloca_id = draft_to_final[b->late_alloca_id];
    }
    if (b->small_scal_count != 0u && b->unaddressed_small_scalars != 0u)
    {
        const bool use_list = b->small_scal_count <= 128u;
        const uint32_t nscan = use_list ? (uint32_t)b->small_scal_count : b->var_count;
        uint32_t rem = b->unaddressed_small_scalars;
        for (uint32_t k = 0u; k < nscan && rem != 0u; k += 1u)
        {
            const uint32_t v = use_list ? (uint32_t)b->small_scal_vids[k] : k;
            if ((b->vars[v].read_flags & BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) != 0u)
            {
                if (b->vars[v].alloca_inst < nd)
                {
                    b->vars[v].alloca_inst = draft_to_final[b->vars[v].alloca_inst];
                }
                rem -= 1u;
            }
        }
    }
}

// SIZE bytes of the frame for the whole call, at a multiple of ALIGN, returning base ALLOCA in bb0 and byte offset *OUT_OFF.
static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_ssa_emit_stack_off(WfOptSsaBuilder* b, uint32_t size, uint16_t align,
                                                                    uint32_t* out_off)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    uint32_t at = none;
    uint32_t off = 0u;
    if (b->cur_bb == 0u)
    {
        const uint32_t slack = align > 16u ? align - 16u : 0u;
        const uint16_t al = align > 16u ? 16u : align;
        at = wf_opt_ssa_emit(b, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, none, none, none,
                             wf_ir_aux_pack(size + slack, (uint32_t)al), 0u, wf_ir_meta_pack(al, 0u));
        at = wf_opt_ssa_round_up(b, 0u, at, align);
    }
    else if (BUSTER_LIKELY(b->late_alloca_id != UINT32_MAX && align <= 16u &&
                           size <= (UINT32_C(1) << 28) && b->late_frame_size <= (UINT32_C(1) << 28)))
    {
        const uint32_t sz = size == 0u ? 1u : size;
        const uint32_t al = align <= 1u ? 1u : (align <= 2u ? 2u : (align <= 4u ? 4u : (align <= 8u ? 8u : 16u)));
        const uint32_t aid = b->late_alloca_id + b->late_objects;
        if (b->late_objects != 0u)
        {
            b->late_objects -= 1u;
            b->draft_inst[aid].op = WF_IR_OP_ALLOCA;
            b->draft_inst[aid].ty = WF_IR_TY_PTR;
            b->draft_aux[aid].imm_u64 = wf_ir_aux_pack(sz, al);
            b->draft_aux[aid].meta = wf_ir_meta_pack((uint16_t)al, 0u);
        }
        else if (b->late_frame_size == 0u)
        {
            b->late_frame_size = sz;
            b->late_frame_align = (uint16_t)al;
            b->draft_inst[aid].op = WF_IR_OP_ALLOCA;
            b->draft_inst[aid].ty = WF_IR_TY_PTR;
            b->draft_aux[aid].imm_u64 = wf_ir_aux_pack(sz, al);
            b->draft_aux[aid].meta = wf_ir_meta_pack((uint16_t)al, 0u);
            off = 0u;
            b->late_sub_count = 1u;
            b->late_sub0_vid = UINT32_MAX;
        }
        else
        {
            off = wf_opt_ssa_append_late_sub_cold(b, aid, sz, al);
        }
        at = aid;
    }
    else
    {
        const uint32_t sz = size == 0u ? 1u : size;
        const uint32_t slack = align > 16u ? align - 16u : 0u;
        const uint16_t al = align > 16u ? 16u : (align == 0u ? 1u : align);
        at = wf_opt_ssa_emit_in_bb(b, 0u, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, none, none, none,
                                   wf_ir_aux_pack(sz + slack, (uint32_t)al), 0u, wf_ir_meta_pack(al, 0u));
        at = wf_opt_ssa_round_up(b, 0u, at, align);
    }
    *out_off = off;
    return at;
}

// SIZE bytes of the frame for the whole call, at a multiple of ALIGN. Returns their address in cur_bb, or VAL_NONE.
static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_ssa_emit_stack(WfOptSsaBuilder* b, uint32_t size, uint16_t align)
{
    uint32_t off = 0u;
    uint32_t at = wf_opt_ssa_emit_stack_off(b, size, align, &off);
    if (at != BUSTER_WF_IR_VAL_NONE && off != 0u)
    {
        const uint32_t none = BUSTER_WF_IR_VAL_NONE;
        const uint32_t off_id = wf_opt_ssa_emit(b, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, none, none, none,
                                                (uint64_t)off, 0u, 0u);
        at = wf_opt_ssa_emit(b, WF_IR_OP_PTRADD, WF_IR_TY_PTR, 0u, at, off_id, none, 0u, 0u, 0u);
    }
    return at;
}

// 2-tier local declaration: non-addr-taken non-volatile scalar -> Tier 1 SSA; addr-taken/volatile/agg -> Tier 2 ALLOCA.
static BUSTER_WF_OPT_SSA_HOT uint32_t wf_opt_ssa_decl_local(WfOptSsaBuilder* b, uint8_t ir_ty, bool is_addr_taken, bool no_promote,
                                       uint32_t size_bytes, uint16_t align)
{
    uint32_t var_id = UINT32_MAX;
    if (BUSTER_LIKELY(b->var_count < b->var_cap && b->block_count > 0u))
    {
        const bool stack_homed = is_addr_taken || no_promote || ir_ty == WF_IR_TY_AGG || ir_ty == WF_IR_TY_VOID;
        uint32_t alloca_id = BUSTER_WF_IR_VAL_NONE;
        uint32_t alloca_off = 0u;
        uint32_t sz = 0u;
        uint16_t al = 0u;
        bool ok = true;
        if (BUSTER_UNLIKELY(stack_homed))
        {
            sz = size_bytes != 0u ? size_bytes : wf_ir_type_bytes(ir_ty);
            al = align != 0u ? align : (uint16_t)(sz >= 8u ? 8u : (sz == 0u ? 1u : sz));
            alloca_id = wf_opt_ssa_emit_stack_off(b, sz, al, &alloca_off);
            ok = (alloca_id != BUSTER_WF_IR_VAL_NONE);
        }
        if (BUSTER_LIKELY(ok))
        {
            var_id = b->var_count;
            b->var_count += 1u;
            WfOptSsaVar* const v = &b->vars[var_id];
            v->ir_ty = ir_ty;
            v->is_stack_homed = stack_homed ? 1u : 0u;
            v->read_flags = 0u;
            v->def_count = 0u;
            if (BUSTER_UNLIKELY(stack_homed))
            {
                v->alloca_inst = alloca_id;
                v->alloca_off = alloca_off;
                v->align = al;
                if (BUSTER_UNLIKELY(!no_promote && ir_ty != WF_IR_TY_AGG && ir_ty != WF_IR_TY_VOID && sz <= 16u))
                {
                    wf_opt_ssa_note_small_scalar_cold(b, var_id, ir_ty, sz, al);
                }
            }
            else
            {
                v->last_def_bb = BUSTER_WF_IR_BB_NONE;
                v->shared_ridx = UINT32_MAX;
                v->last_def_val = BUSTER_WF_IR_VAL_NONE;
            }
            v->cur_bb_gen = 0u;
            v->cur_bb_val = BUSTER_WF_IR_VAL_NONE;
            v->last_write_epoch = 0u;
            v->last_write_ev = UINT32_MAX;
        }
    }
    return var_id;
}

static BUSTER_WF_OPT_SSA_HOT bool wf_opt_ssa_write_var(WfOptSsaBuilder* b, uint32_t var_id, uint32_t val_inst, uint16_t mem_flags, uint32_t alias_id)
{
    bool ok = false;
    const bool valid_val = (val_inst < b->draft_count) ||
                           ((val_inst & BUSTER_WF_IR_SSA_READ_TAG) != 0u &&
                            (val_inst & ~BUSTER_WF_IR_SSA_READ_TAG) < b->ssa_read_count);
    if (BUSTER_LIKELY(var_id < b->var_count && valid_val))
    {
        if (BUSTER_UNLIKELY((val_inst & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG))
        {
            const uint32_t r = val_inst & ~BUSTER_WF_IR_SSA_READ_TAG;
            if (b->ssa_read_bb[r] != b->cur_bb)
            {
                b->any_ssa_read_escaped = true;
            }
        }
        WfOptSsaVar* const v = &b->vars[var_id];
        if (v->is_stack_homed != 0u)
        {
            const uint32_t ptr = wf_opt_ssa_var_addr(b, var_id);
            const uint32_t st = wf_opt_ssa_emit(b, WF_IR_OP_STORE, WF_IR_TY_VOID, mem_flags,
                                                ptr, val_inst, BUSTER_WF_IR_VAL_NONE,
                                                0u, alias_id, wf_ir_meta_pack((uint16_t)v->align, 0u));
            ok = (st != BUSTER_WF_IR_VAL_NONE);
        }
        else if (v->last_write_epoch == b->cur_bb_epoch)
        {
            // Intra-block dedup: overwrite existing write record in-place (zero extra write/undo traffic!).
            b->writes[v->last_write_ev].val_inst = val_inst;
            v->last_def_val = val_inst;
            v->cur_bb_val = val_inst;
            ok = true;
        }
        else if (BUSTER_LIKELY(b->write_count < b->write_cap))
        {
            const uint32_t bb = b->cur_bb;
            const uint32_t rec_idx = b->write_count;
            b->write_count = rec_idx + 1u;
            WfOptSsaWriteRec* const wr = &b->writes[rec_idx];
            wr->bb = bb;
            wr->var_id = var_id;
            wr->val_inst = val_inst;
            wr->next_in_bb = b->bb_write_head[bb];
            b->bb_write_head[bb] = rec_idx;

            const uint8_t dc = v->def_count;
            v->def_count = dc < 2u ? (uint8_t)(dc + 1u) : 2u;
            v->last_def_bb = bb;
            v->last_def_val = val_inst;
            v->cur_bb_gen = b->cur_bb_epoch;
            v->cur_bb_val = val_inst;
            v->last_write_epoch = b->cur_bb_epoch;
            v->last_write_ev = rec_idx;
            ok = true;
        }
    }
    return ok;
}

// Variable VAR_ID's declaration has just defined it.
static inline void wf_opt_ssa_var_declared(WfOptSsaBuilder* b, uint32_t var_id)
{
    WfOptSsaVar* const v = &b->vars[var_id];
    v->read_flags |= (uint8_t)((v->read_flags & 1u) != 0u ? 0u : BUSTER_WF_SSA_VAR_DECLARED);
}

static BUSTER_WF_OPT_SSA_HOT uint32_t wf_opt_ssa_read_var(WfOptSsaBuilder* b, uint32_t var_id, uint16_t mem_flags, uint32_t alias_id)
{
    uint32_t val = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(var_id < b->var_count))
    {
        WfOptSsaVar* const v = &b->vars[var_id];
        if (v->is_stack_homed != 0u)
        {
            const uint32_t ptr = wf_opt_ssa_var_addr(b, var_id);
            val = wf_opt_ssa_emit(b, WF_IR_OP_LOAD, v->ir_ty, mem_flags,
                                  ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                  0u, alias_id, wf_ir_meta_pack((uint16_t)v->align, 0u));
        }
        else
        {
            const uint32_t epoch = b->cur_bb_epoch;
            const uint32_t ridx = v->shared_ridx;
            const bool same_bb = (v->cur_bb_gen == epoch);
            const uint32_t reuse_ok = (uint32_t)same_bb | ((uint32_t)b->dedup_reads & (uint32_t)(ridx != UINT32_MAX));
            if (BUSTER_LIKELY(reuse_ok != 0u))
            {
                uint32_t m = 0u - (uint32_t)same_bb;
                __asm__("" : "+r"(m));
                const uint32_t cur_v = v->cur_bb_val;
                const uint32_t tag_v = BUSTER_WF_IR_SSA_READ_TAG | ridx;
                val = (cur_v & m) | (tag_v & ~m);
                const intptr_t bb_idx = (intptr_t)(ridx & ~m) - (intptr_t)(m & 1u);
                b->ssa_read_bb[bb_idx] = b->cur_bb;
                v->cur_bb_gen = epoch;
                v->cur_bb_val = val;
            }
            else if (BUSTER_LIKELY(b->ssa_read_count < b->ssa_read_cap))
            {
                const uint32_t bb = b->cur_bb;
                const uint32_t nr = b->ssa_read_count;
                if (nr == 0u)
                {
                    b->first_ssa_read_inst = b->draft_count;
                }
                b->ssa_read_count = nr + 1u;
                b->ssa_read_ty[nr] = v->ir_ty;
                b->ssa_read_escaped[nr] = 0u;
                b->ssa_read_var[nr] = var_id;
                b->ssa_read_bb[nr] = bb;
                v->shared_ridx = nr;
                v->read_flags |= (uint8_t)(1u | ((bb == 0u && v->def_count == 0u) ? 2u : 0u));
                val = BUSTER_WF_IR_SSA_READ_TAG | nr;
                v->cur_bb_gen = epoch;
                v->cur_bb_val = val;
            }
        }
    }
    return val;
}

// Helper: remap one operand through draft_to_final[] or read_to_final[] in O(1).
static inline uint32_t wf_opt_ssa_remap_op(const uint32_t* dmap, uint32_t nd, const uint32_t* rmap, uint32_t nr, uint32_t op)
{
    uint32_t out = op;
    if (op != BUSTER_WF_IR_VAL_NONE)
    {
        if ((op & BUSTER_WF_IR_SSA_READ_TAG) != 0u)
        {
            const uint32_t ri = op & ~BUSTER_WF_IR_SSA_READ_TAG;
            if (ri < nr)
            {
                out = rmap[ri];
            }
        }
        else if (op < nd)
        {
            out = dmap[op];
        }
    }
    return out;
}

typedef struct WfOptDomRenameFrame WfOptDomRenameFrame;
struct WfOptDomRenameFrame
{
    uint32_t bb;
    uint32_t child_bb;
    uint32_t undo_mark;
};

typedef struct WfOptUndoRec WfOptUndoRec;
struct WfOptUndoRec
{
    uint32_t var_id;
    uint32_t prev_val;
};

typedef struct WfOptDfNode WfOptDfNode;
struct WfOptDfNode
{
    uint32_t target_bb;
    uint32_t next;
};

typedef struct WfOptPhiDraft WfOptPhiDraft;
struct WfOptPhiDraft
{
    uint32_t var_id;
    uint32_t bb;
    uint32_t next_in_bb;
    uint32_t final_id;
    uint32_t args_off;
    uint32_t pred_count;
    uint32_t in0;
    uint32_t in1;
};

typedef struct WfOptTermFix WfOptTermFix;
struct WfOptTermFix
{
    uint32_t bb;
    uint32_t op1;
    uint32_t op2;
};

// Helper: copy finalized parameter signature & symbol metadata for wf_opt_ssa_finalize.
static BUSTER_WF_OPT_SSA_OS void wf_opt_ssa_finish_sym(WfOptModule* mod, WfOptFunc* fn, uint32_t fn_idx, uint32_t sym_id, uint8_t ret_ty,
                                  uint32_t fn_flags, const uint8_t* param_tys, const uint32_t* param_agg_sizes,
                                  uint32_t param_count)
{
    for (uint32_t p = 0u; p < param_count; p += 1u)
    {
        mod->param_tys[mod->param_used + p] = param_tys != NULL ? param_tys[p] : WF_IR_TY_I64;
        mod->param_agg_sizes[mod->param_used + p] = param_agg_sizes != NULL ? param_agg_sizes[p] : 0u;
    }
    mod->param_used += param_count;
    WfOptSymbol* const fsym = &mod->syms[sym_id];
    fsym->kind = WF_IR_SYM_FUNC_DEF;
    fsym->ret_ty = ret_ty;
    fsym->func_idx = fn_idx;
    fsym->flags |= BUSTER_WF_IR_SYM_SIGNATURE_KNOWN;
    fsym->param_off = fn->param_off;
    fsym->param_count = param_count;
    fsym->is_variadic = (fn_flags & BUSTER_WF_IR_FN_VARIADIC) != 0u ? 1u : 0u;
    if ((fn_flags & BUSTER_WF_IR_FN_STATIC) != 0u)
    {
        fsym->flags |= BUSTER_WF_IR_SYM_STATIC;
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_finalize_single_bb_slow(
    WfOptSsaBuilder* b, WfOptModule* mod, WfOptFunc* fn, uint32_t fn_idx, uint32_t sym_id, uint8_t ret_ty,
    uint32_t fn_flags, const uint8_t* param_tys, const uint32_t* param_agg_sizes, uint32_t param_count)
{
    bool ok = false;
    const uint32_t nd = b->draft_count;
    const uint32_t nv = b->var_count;
    const uint32_t nr = b->ssa_read_count;
    const uint32_t real_inst_count = b->bb_count[0];
    uint32_t* const draft_to_final =
        (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nd + 1u) * sizeof(uint32_t), 64u);
    uint32_t* const read_to_final =
        (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nr + 1u) * sizeof(uint32_t), 64u);
    uint32_t* const cur_val =
        (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nv + 1u) * sizeof(uint32_t), 64u);
    uint8_t* const needs_undef =
        (uint8_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)(nv + 1u), 64u);

    if (draft_to_final != NULL && read_to_final != NULL && cur_val != NULL && needs_undef != NULL)
    {
        uint32_t undef_needed = 0u;
        // By theorem, every SSA_READ in bb0 strictly precedes any SSA_WRITE in bb0 -> needs UNDEF!
        for (uint32_t r = 0u; r < nr; r += 1u)
        {
            const uint32_t v = b->ssa_read_var[r];
            if (v < nv && needs_undef[v] == 0u)
            {
                needs_undef[v] = 1u;
                undef_needed += 1u;
            }
        }
        const uint32_t max_final = real_inst_count + undef_needed + 1u;
        fn->blocks = (WfOptBlock*)wf_opt_ir_arena_zalloc(&mod->arena, sizeof(WfOptBlock), 16u);
        fn->insts = (WfOptInst*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)max_final * sizeof(WfOptInst), 16u);
        fn->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)max_final * sizeof(WfOptInstAux), 16u);
        fn->preds = (uint32_t*)wf_opt_empty_tbl;
        fn->succs = (uint32_t*)wf_opt_empty_tbl;
        fn->phi_args = (uint32_t*)wf_opt_empty_tbl;
        fn->call_args = b->call_arg_count == 0u
                            ? (uint32_t*)wf_opt_empty_tbl
                            : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)b->call_arg_count * sizeof(uint32_t), 16u);
        fn->switch_cases = (WfOptSwitchCase*)wf_opt_empty_tbl;
        fn->ind_targets = (WfOptIndTarget*)wf_opt_empty_tbl;
        fn->const_pool = b->const_pool_count == 0u
                             ? (WfOptConst128*)wf_opt_empty_tbl
                             : (WfOptConst128*)wf_opt_ir_arena_alloc(
                                   &mod->arena, (size_t)b->const_pool_count * sizeof(WfOptConst128), 16u);
        fn->home_tys = (uint8_t*)wf_opt_empty_tbl;
        fn->home_writes = (WfOptHomeWrite*)wf_opt_empty_tbl;

        if (fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL && fn->preds != NULL && fn->succs != NULL &&
            fn->phi_args != NULL && fn->call_args != NULL && fn->switch_cases != NULL && fn->ind_targets != NULL &&
            fn->const_pool != NULL)
        {
            memset(cur_val, 0xFF, (size_t)(nv + 1u) * sizeof(uint32_t));
            if (wf_opt_ssa_bb_is_contig(b, 0u))
            {
                wf_opt_ssa_materialize_links_cold(b, 0u);
            }
            uint32_t out_i = 0u;
            if (BUSTER_UNLIKELY((b->promo_flags & BUSTER_WF_SSA_PF_HAS_AGG_OPS) != 0u))
            {
                out_i = wf_opt_ssa_copy_bb0_single_agg_cold(b, fn, draft_to_final, needs_undef, cur_val, nv);
            }
            else
            {
                for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
                {
                    if (b->draft_inst[di].op == WF_IR_OP_PARAM)
                    {
                        draft_to_final[di] = out_i;
                        fn->insts[out_i] = b->draft_inst[di];
                        fn->aux[out_i] = b->draft_aux[di];
                        out_i += 1u;
                    }
                }
                for (uint32_t v = 0u; v < nv; v += 1u)
                {
                    if (needs_undef[v] != 0u)
                    {
                        cur_val[v] = out_i;
                        WfOptInst* const ui = &fn->insts[out_i];
                        WfOptInstAux* const ua = &fn->aux[out_i];
                        ui->op = WF_IR_OP_UNDEF;
                        ui->ty = b->vars[v].ir_ty;
                        ui->flags = 0u;
                        ui->op0 = BUSTER_WF_IR_VAL_NONE;
                        ui->op1 = BUSTER_WF_IR_VAL_NONE;
                        ui->op2 = BUSTER_WF_IR_VAL_NONE;
                        ua->imm_u64 = 0u;
                        ua->alias_id = 0u;
                        ua->meta = 0u;
                        out_i += 1u;
                    }
                }
                for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
                {
                    if (b->draft_inst[di].op != WF_IR_OP_PARAM)
                    {
                        draft_to_final[di] = out_i;
                        fn->insts[out_i] = b->draft_inst[di];
                        fn->aux[out_i] = b->draft_aux[di];
                        out_i += 1u;
                    }
                }
            }
            for (uint32_t r = 0u; r < nr; r += 1u)
            {
                read_to_final[r] = cur_val[b->ssa_read_var[r]];
            }
            uint32_t calls = 0u;
            const uint32_t bb0_flags = b->has_addr_bb ? b->bb_flags[0] : 0u;
            bool has_addr_bb = (bb0_flags & BUSTER_WF_BB_ADDR_TAKEN) != 0u;
            for (uint32_t fi = 0u; fi < out_i; fi += 1u)
            {
                WfOptInst* const inst = &fn->insts[fi];
                const uint8_t rm = wf_ir_op_remap_tbl[inst->op];
                if ((rm & 0x02u) != 0u)
                {
                    inst->op0 = wf_opt_ssa_remap_op(draft_to_final, nd, read_to_final, nr, inst->op0);
                    inst->op1 = wf_opt_ssa_remap_op(draft_to_final, nd, read_to_final, nr, inst->op1);
                    inst->op2 = wf_opt_ssa_remap_op(draft_to_final, nd, read_to_final, nr, inst->op2);
                }
                else if ((rm & 0x01u) != 0u)
                {
                    inst->op0 = wf_opt_ssa_remap_op(draft_to_final, nd, read_to_final, nr, inst->op0);
                }
                if (((rm & 0x08u) != 0u) || ((inst->flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) != 0u))
                {
                    calls += 1u;
                }
                if ((rm & 0x10u) != 0u)
                {
                    has_addr_bb = true;
                    fn->blocks[0].flags |= BUSTER_WF_BB_ADDR_TAKEN;
                }
            }
            fn->blocks[0].inst_off = 0u;
            fn->blocks[0].inst_count = out_i;
            fn->blocks[0].dom_parent = 0u;
            fn->blocks[0].flags |= bb0_flags;
            fn->block_count = 1u;
            fn->block_cap = 1u;
            fn->inst_count = out_i;
            fn->inst_cap = max_final;
            if (BUSTER_UNLIKELY(b->late_alloca_id < nd || b->small_scal_count != 0u))
            {
                wf_opt_ssa_remap_promo_cold(b, draft_to_final, nd);
            }
            fn->pred_cap = 1u;
            fn->succ_cap = 1u;
            fn->phi_arg_cap = 1u;
            fn->call_arg_count = b->call_arg_count;
            fn->call_arg_cap = b->call_arg_count == 0u ? 1u : b->call_arg_count;
            for (uint32_t i = 0u; i < b->call_arg_count; i += 1u)
            {
                fn->call_args[i] = wf_opt_ssa_remap_op(draft_to_final, nd, read_to_final, nr, b->call_args[i]);
            }
            fn->switch_case_cap = 1u;
            fn->ind_target_cap = 1u;
            fn->const_pool_count = b->const_pool_count;
            fn->const_pool_cap = b->const_pool_count == 0u ? 1u : b->const_pool_count;
            fn->home_cap = 1u;
            fn->home_write_cap = 1u;
            if (b->const_pool_count != 0u)
            {
                memcpy(fn->const_pool, b->const_pool, (size_t)b->const_pool_count * sizeof(WfOptConst128));
            }
            fn->call_site_count = calls;
            fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
            fn->flags &= ~(BUSTER_WF_IR_FN_HAS_IRREDUCIBLE | BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
            if (has_addr_bb)
            {
                fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
            }
            if (calls == 0u)
            {
                fn->flags |= BUSTER_WF_IR_FN_LEAF;
            }
            else
            {
                fn->flags &= ~BUSTER_WF_IR_FN_LEAF;
            }
            wf_opt_ssa_finish_sym(mod, fn, fn_idx, sym_id, ret_ty, fn_flags, param_tys, param_agg_sizes, param_count);
            ok = true;
        }
    }
    return ok;
}

// Fast 1-pass zero-copy finalizer for single-block functions (nb == 1, RET/UNREACHABLE terminator).
static BUSTER_WF_OPT_SSA_OS bool wf_opt_ssa_finalize_single_bb(WfOptSsaBuilder* b, WfOptModule* mod, WfOptFunc* fn,
                                                                uint32_t fn_idx, uint32_t sym_id, uint8_t ret_ty,
                                                                uint32_t fn_flags, const uint8_t* param_tys,
                                                                const uint32_t* param_agg_sizes, uint32_t param_count)
{
    bool ok = false;
    const uint32_t nr = b->ssa_read_count;
    const uint32_t real_inst_count = b->bb_count[0];
    const bool zero_copy = (b->direct_active && mod == b->direct_mod && b->bb_head[0] == 0u);

    if (BUSTER_LIKELY(nr == 0u && wf_opt_ssa_bb_is_contig(b, 0u) && zero_copy && b->const_pool_count == 0u))
    {
        const uint32_t max_final = real_inst_count + 1u;
        fn->blocks = (WfOptBlock*)wf_opt_ir_arena_alloc(&mod->arena, sizeof(WfOptBlock), 16u);
        fn->insts = b->draft_inst;
        fn->aux = b->draft_aux;
        fn->preds = (uint32_t*)wf_opt_empty_tbl;
        fn->succs = (uint32_t*)wf_opt_empty_tbl;
        fn->phi_args = (uint32_t*)wf_opt_empty_tbl;
        fn->call_args = b->call_arg_count == 0u
                            ? (uint32_t*)wf_opt_empty_tbl
                            : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)b->call_arg_count * sizeof(uint32_t), 16u);
        fn->switch_cases = (WfOptSwitchCase*)wf_opt_empty_tbl;
        fn->ind_targets = (WfOptIndTarget*)wf_opt_empty_tbl;
        fn->const_pool = (WfOptConst128*)wf_opt_empty_tbl;
        fn->home_tys = (uint8_t*)wf_opt_empty_tbl;
        fn->home_writes = (WfOptHomeWrite*)wf_opt_empty_tbl;
        if (fn->blocks != NULL && fn->call_args != NULL)
        {
            mod->insts_used += real_inst_count;
            if (b->call_arg_count != 0u)
            {
                memcpy(fn->call_args, b->call_args, (size_t)b->call_arg_count * sizeof(uint32_t));
            }
            const uint32_t calls = b->call_site_count;
            const bool has_addr_bb = b->has_addr_bb;
            fn->blocks[0] = (WfOptBlock){
                .inst_off = 0u,
                .inst_count = real_inst_count,
                .phi_count = 0u,
                .pred_off = 0u,
                .pred_count = 0u,
                .succ_off = 0u,
                .succ_count = 0u,
                .dom_parent = 0u,
                .loop_depth = 0u,
                .flags = has_addr_bb ? b->bb_flags[0] : 0u,
                .hw_off = 0u,
                .hw_count = 0u,
            };
            fn->block_count = 1u;
            fn->block_cap = 1u;
            fn->inst_count = real_inst_count;
            fn->inst_cap = max_final;
            fn->pred_cap = 1u;
            fn->succ_cap = 1u;
            fn->phi_arg_cap = 1u;
            fn->call_arg_count = b->call_arg_count;
            fn->call_arg_cap = b->call_arg_count == 0u ? 1u : b->call_arg_count;
            fn->switch_case_cap = 1u;
            fn->ind_target_cap = 1u;
            fn->const_pool_count = 0u;
            fn->const_pool_cap = 1u;
            fn->home_cap = 1u;
            fn->home_write_cap = 1u;
            fn->call_site_count = calls;
            fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
            fn->flags &= ~(BUSTER_WF_IR_FN_HAS_IRREDUCIBLE | BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
            if (has_addr_bb)
            {
                fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
            }
            if (calls == 0u)
            {
                fn->flags |= BUSTER_WF_IR_FN_LEAF;
            }
            else
            {
                fn->flags &= ~BUSTER_WF_IR_FN_LEAF;
            }
            wf_opt_ssa_finish_sym(mod, fn, fn_idx, sym_id, ret_ty, fn_flags, param_tys, param_agg_sizes, param_count);
            ok = true;
        }
    }
    else
    {
        ok = wf_opt_ssa_finalize_single_bb_slow(b, mod, fn, fn_idx, sym_id, ret_ty, fn_flags, param_tys,
                                                param_agg_sizes, param_count);
    }
    return ok;
}

static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_cfg_pass1_rare_cold(
    WfOptSsaBuilder* b, WfOptFunc* fn, uint32_t bb, WfOptInst* t, const WfOptInstAux* ta,
    const uint32_t* old_to_new, uint64_t* pinfo, uint32_t* io_total_edges, uint32_t* io_back_cnt,
    uint32_t* io_min_back_dst, uint32_t* io_max_back_src)
{
    bool ok = false;
    const uint32_t nb = b->block_count;
    uint32_t te = *io_total_edges;
    uint32_t back_cnt = *io_back_cnt;
    uint32_t min_bd = *io_min_back_dst;
    uint32_t max_bs = *io_max_back_src;
    if (t->op == WF_IR_OP_BR_TABLE)
    {
        const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
        if (t->op1 < nb && off + cnt <= b->switch_case_count)
        {
            ok = true;
            uint32_t d0 = t->op1;
            if (old_to_new != NULL)
            {
                d0 = old_to_new[d0];
                t->op1 = d0;
            }
            if (d0 <= bb)
            {
                back_cnt += 1u;
                if (d0 < min_bd)
                {
                    min_bd = d0;
                }
                max_bs = bb;
            }
            pinfo[d0] += 1u;
            fn->succs[te++] = d0;
            for (uint32_t k = 0u; k < cnt; k += 1u)
            {
                uint32_t dst = b->switch_cases[off + k].target_bb;
                if (dst >= nb)
                {
                    ok = false;
                    break;
                }
                if (old_to_new != NULL)
                {
                    dst = old_to_new[dst];
                    b->switch_cases[off + k].target_bb = dst;
                }
                if (dst <= bb)
                {
                    back_cnt += 1u;
                    if (dst < min_bd)
                    {
                        min_bd = dst;
                    }
                    max_bs = bb;
                }
                pinfo[dst] += 1u;
                fn->succs[te++] = dst;
            }
            fn->blocks[bb].succ_count = 1u + cnt;
        }
    }
    else if (t->op == WF_IR_OP_INDIRECT_BR)
    {
        const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
        if (off + cnt <= b->ind_target_count)
        {
            ok = true;
            for (uint32_t k = 0u; k < cnt; k += 1u)
            {
                uint32_t dst = b->ind_targets[off + k].target_bb;
                if (dst >= nb)
                {
                    ok = false;
                    break;
                }
                if (old_to_new != NULL)
                {
                    dst = old_to_new[dst];
                    b->ind_targets[off + k].target_bb = dst;
                }
                if (dst <= bb)
                {
                    back_cnt += 1u;
                    if (dst < min_bd)
                    {
                        min_bd = dst;
                    }
                    max_bs = bb;
                }
                pinfo[dst] += 1u;
                fn->succs[te++] = dst;
            }
            fn->blocks[bb].succ_count = cnt;
        }
    }
    *io_total_edges = te;
    *io_back_cnt = back_cnt;
    *io_min_back_dst = min_bd;
    *io_max_back_src = max_bs;
    return ok;
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_ssa_cfg_pass2_rare_cold(
    WfOptSsaBuilder* b, WfOptFunc* fn, uint64_t* pinfo)
{
    const uint32_t nb = fn->block_count;
    for (uint32_t bb = 0u; bb < nb; bb += 1u)
    {
        const uint32_t ns = fn->blocks[bb].succ_count;
        if (ns == 0u)
        {
            continue;
        }
        const uint32_t so = fn->blocks[bb].succ_off;
        const uint32_t tail = fn->blocks[bb].inst_off + fn->blocks[bb].inst_count - 1u;
        WfOptInst* const t = &b->draft_inst[tail];
        WfOptInstAux* const ta = &b->draft_aux[tail];
        if (t->op == WF_IR_OP_BR)
        {
            const uint32_t dst = fn->succs[so];
            const uint64_t p = pinfo[dst];
            const uint32_t ord = (uint32_t)p;
            pinfo[dst] = p + 1u;
            fn->preds[(uint32_t)(p >> 32) + ord] = bb;
            ta->imm_u64 = wf_ir_aux_pack(dst, ord);
        }
        else if (t->op == WF_IR_OP_COND_BR)
        {
            const uint32_t d0 = fn->succs[so];
            const uint32_t d1 = fn->succs[so + 1u];
            const uint64_t p0 = pinfo[d0];
            const uint32_t o0 = (uint32_t)p0;
            pinfo[d0] = p0 + 1u;
            fn->preds[(uint32_t)(p0 >> 32) + o0] = bb;
            const uint64_t p1 = pinfo[d1];
            const uint32_t o1 = (uint32_t)p1;
            pinfo[d1] = p1 + 1u;
            fn->preds[(uint32_t)(p1 >> 32) + o1] = bb;
            ta->imm_u64 = wf_ir_aux_pack(o0, o1);
        }
        else if (t->op == WF_IR_OP_BR_TABLE)
        {
            const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
            const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
            const uint32_t d0 = fn->succs[so];
            const uint64_t p0 = pinfo[d0];
            const uint32_t o0 = (uint32_t)p0;
            pinfo[d0] = p0 + 1u;
            fn->preds[(uint32_t)(p0 >> 32) + o0] = bb;
            t->op2 = o0;
            for (uint32_t k = 0u; k < cnt; k += 1u)
            {
                const uint32_t dst = fn->succs[so + 1u + k];
                const uint64_t p = pinfo[dst];
                const uint32_t ord = (uint32_t)p;
                pinfo[dst] = p + 1u;
                fn->preds[(uint32_t)(p >> 32) + ord] = bb;
                b->switch_cases[off + k].edge_ord = ord;
            }
        }
        else if (t->op == WF_IR_OP_INDIRECT_BR)
        {
            const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
            const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
            for (uint32_t k = 0u; k < cnt; k += 1u)
            {
                const uint32_t dst = fn->succs[so + k];
                const uint64_t p = pinfo[dst];
                const uint32_t ord = (uint32_t)p;
                pinfo[dst] = p + 1u;
                fn->preds[(uint32_t)(p >> 32) + ord] = bb;
                b->ind_targets[off + k].edge_ord = ord;
            }
        }
    }
}

typedef struct WfOptCfgBackInfo WfOptCfgBackInfo;
struct WfOptCfgBackInfo
{
    uint32_t back_cnt;
    uint32_t min_back_dst;
    uint32_t max_back_src;
    uint32_t iv_cnt;
    uint32_t iv_dst[32];
    uint32_t iv_src[32];
    uint8_t iv_single_hdr[32];
    bool iv_valid;
};

// Hot Pass 1 when blocks are permuted into emission order (90%+ of multi-block functions: emit_ord != NULL).
static BUSTER_WF_OPT_SSA_HOT bool wf_opt_ssa_cfg_pass1_perm(
    WfOptSsaBuilder* b, WfOptFunc* fn, const uint32_t* restrict emit_ord, const uint32_t* restrict old_to_new,
    uint64_t* restrict pinfo, uint32_t* out_total_edges, bool* out_has_rare_term, WfOptCfgBackInfo* out_back)
{
    bool ok = true;
    const uint32_t nb = b->block_count;
    uint32_t total_edges = 0u;
    bool has_rare_term = false;
    WfOptInst* const restrict d_inst = b->draft_inst;
    WfOptInstAux* const restrict d_aux = b->draft_aux;
    WfOptBlock* const restrict blocks = fn->blocks;
    uint32_t* const restrict succs_buf = fn->succs;
    const uint32_t* const restrict bb_count = b->bb_count;
    uint32_t head = 0u;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
    for (uint32_t bb = 0u; bb < nb; bb += 1u)
    {
        const uint32_t old_bb = emit_ord[bb];
        const uint32_t cnt = bb_count[old_bb];
        const uint32_t tail = head + cnt - 1u;
        WfOptBlock* const blk = &blocks[bb];
        blk->inst_off = head;
        blk->inst_count = cnt;
        head += cnt;
        blk->phi_count = 0u;
        blk->succ_off = total_edges;
        blk->dom_parent = UINT32_MAX;
        blk->loop_depth = 0u;
        blk->flags = 0u;
        blk->hw_off = 0u;
        blk->hw_count = 0u;

        WfOptInst* const t = &d_inst[tail];
        const uint8_t top = t->op;
        if (BUSTER_LIKELY(top == WF_IR_OP_BR || top == WF_IR_OP_COND_BR ||
                          top == WF_IR_OP_RET || top == WF_IR_OP_UNREACHABLE))
        {
            const uint32_t is_br = (uint32_t)(top == WF_IR_OP_BR);
            const uint32_t is_cbr = (uint32_t)(top == WF_IR_OP_COND_BR);
            const uint32_t ns = is_br + is_cbr * 2u;
            uint32_t aux_lo = (uint32_t)d_aux[tail].imm_u64;
            uint32_t cur_o1 = t->op1;
            uint32_t cur_o2 = t->op2;
            uint32_t m_br = 0u - is_br;
            uint32_t m_cbr = 0u - is_cbr;
            __asm__("" : "+r"(aux_lo), "+r"(cur_o1), "+r"(cur_o2), "+r"(m_br), "+r"(m_cbr));
            const uint32_t raw_d0 = (aux_lo & m_br) | (cur_o1 & m_cbr);
            const uint32_t raw_d1 = cur_o2 & m_cbr;
            const uint32_t max_d = raw_d0 > raw_d1 ? raw_d0 : raw_d1;
            if (BUSTER_UNLIKELY(max_d >= nb))
            {
                ok = false;
                break;
            }
            const uint32_t d0 = old_to_new[raw_d0];
            const uint32_t d1 = old_to_new[raw_d1];
            uint32_t no1 = is_cbr != 0u ? d0 : cur_o1;
            uint32_t no2 = is_cbr != 0u ? d1 : cur_o2;
            __asm__("" : "+r"(no1), "+r"(no2));
            t->op1 = no1;
            t->op2 = no2;
            const uint32_t b0 = (uint32_t)(ns != 0u) & (uint32_t)(d0 <= bb);
            const uint32_t b1 = is_cbr & (uint32_t)(d1 <= bb);
            if (BUSTER_UNLIKELY((b0 | b1) != 0u))
            {
                const uint32_t bd0 = b0 != 0u ? d0 : nb;
                const uint32_t bd1 = b1 != 0u ? d1 : nb;
                const uint32_t bd = bd0 < bd1 ? bd0 : bd1;
                uint32_t cur_lo = bd;
                uint8_t cur_sh = (b0 != 0u && b1 != 0u && d0 != d1) ? 0u : 1u;
                uint32_t ic = out_back->iv_cnt;
                while (ic > 0u && out_back->iv_src[ic - 1u] >= cur_lo)
                {
                    const uint32_t prev_lo = out_back->iv_dst[ic - 1u];
                    if (prev_lo != cur_lo || out_back->iv_single_hdr[ic - 1u] == 0u)
                    {
                        cur_sh = 0u;
                    }
                    if (prev_lo < cur_lo)
                    {
                        cur_lo = prev_lo;
                    }
                    ic -= 1u;
                }
                if (ic < 32u)
                {
                    out_back->iv_dst[ic] = cur_lo;
                    out_back->iv_src[ic] = bb;
                    out_back->iv_single_hdr[ic] = cur_sh;
                    out_back->iv_cnt = ic + 1u;
                }
                else
                {
                    out_back->iv_valid = false;
                }
                out_back->back_cnt += b0 + b1;
                if (bd < out_back->min_back_dst)
                {
                    out_back->min_back_dst = bd;
                }
                out_back->max_back_src = bb;
            }
            succs_buf[total_edges] = d0;
            succs_buf[total_edges + 1u] = d1;
            total_edges += ns;
            blk->succ_count = ns;
            uint32_t pi0 = ns != 0u ? d0 : (nb + (bb & 3u));
            uint32_t pi1 = is_cbr != 0u ? d1 : (nb + 4u + (bb & 3u));
            __asm__("" : "+r"(pi0), "+r"(pi1));
            pinfo[pi0] += 1u;
            pinfo[pi1] += 1u;
        }
        else
        {
            has_rare_term = true;
            const uint32_t prev_bc = out_back->back_cnt;
            if (!wf_opt_ssa_cfg_pass1_rare_cold(b, fn, bb, t, &d_aux[tail], old_to_new, pinfo, &total_edges,
                                                &out_back->back_cnt, &out_back->min_back_dst,
                                                &out_back->max_back_src))
            {
                ok = false;
                break;
            }
            if (out_back->back_cnt != prev_bc)
            {
                out_back->iv_valid = false;
            }
        }
    }
    if (BUSTER_UNLIKELY(ok && (b->total_direct_phis != 0u || b->has_addr_bb)))
    {
        const bool has_dp = b->total_direct_phis != 0u;
        const bool has_af = b->has_addr_bb;
        const uint8_t* const bb_dphi = b->bb_direct_phi_cnt;
        const uint32_t* const bb_flags = b->bb_flags;
        for (uint32_t bb = 0u; bb < nb; bb += 1u)
        {
            const uint32_t old_bb = emit_ord[bb];
            blocks[bb].phi_count = has_dp ? bb_dphi[old_bb] : 0u;
            blocks[bb].flags = has_af ? bb_flags[old_bb] : 0u;
        }
    }
    *out_total_edges = total_edges;
    *out_has_rare_term = has_rare_term;
    return ok;
}

// Fast branch-free CFG builder for zero-copy contiguous layout (optionally permuting blocks into emission order!).
static BUSTER_WF_OPT_SSA_HOT bool wf_opt_ssa_build_cfg_fast(
    WfOptSsaBuilder* b, WfOptModule* mod, WfOptFunc* fn, const uint32_t* emit_ord, const uint32_t* old_to_new,
    WfOptCfgBackInfo* out_back)
{
    bool ok = false;
    const uint32_t nb = b->block_count;
    out_back->back_cnt = 0u;
    out_back->min_back_dst = nb;
    out_back->max_back_src = 0u;
    out_back->iv_cnt = 0u;
    out_back->iv_valid = true;
    bool has_rare_term = false;
    const size_t sc_mark = b->scratch.used;
    uint64_t* const restrict pinfo =
        (uint64_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nb + 8u) * sizeof(uint64_t) + 64u, 64u);
    const size_t blk_sz = (size_t)nb * sizeof(WfOptBlock);
    const uint32_t max_edges = nb * 2u + b->switch_case_count + b->ind_target_count + 4u;
    uint8_t* const cfg_buf =
        (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, blk_sz + (size_t)max_edges * sizeof(uint32_t), 16u);
    if (pinfo != NULL && cfg_buf != NULL)
    {
        WfOptBlock* const restrict blocks = (WfOptBlock*)cfg_buf;
        uint32_t* const restrict succs_buf = (uint32_t*)(cfg_buf + blk_sz);
        const size_t succs_mark = (size_t)((cfg_buf + blk_sz) - mod->arena.base);
        fn->blocks = blocks;
        wf_opt_ssa_zero_bytes_avx512(pinfo, (size_t)(nb + 8u) * sizeof(uint64_t));
        fn->succs = succs_buf;
        ok = true;
        uint32_t total_edges = 0u;
        WfOptInst* const restrict d_inst = b->draft_inst;
        WfOptInstAux* const restrict d_aux = b->draft_aux;
        if (BUSTER_LIKELY(emit_ord != NULL))
        {
            ok = wf_opt_ssa_cfg_pass1_perm(b, fn, emit_ord, old_to_new, pinfo, &total_edges, &has_rare_term, out_back);
        }
        else
        {
            const uint32_t* const restrict bb_head = b->bb_head;
            const uint32_t* const restrict bb_count = b->bb_count;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
            for (uint32_t bb = 0u; bb < nb; bb += 1u)
            {
                const uint32_t head = bb_head[bb];
                const uint32_t cnt = bb_count[bb];
                const uint32_t tail = head + cnt - 1u;
                WfOptBlock* const blk = &blocks[bb];
                blk->inst_off = head;
                blk->inst_count = cnt;
                blk->phi_count = 0u;
                blk->succ_off = total_edges;
                blk->dom_parent = UINT32_MAX;
                blk->loop_depth = 0u;
                blk->flags = 0u;
                blk->hw_off = 0u;
                blk->hw_count = 0u;

                WfOptInst* const t = &d_inst[tail];
                const uint8_t top = t->op;
                if (BUSTER_LIKELY(top == WF_IR_OP_BR || top == WF_IR_OP_COND_BR ||
                                  top == WF_IR_OP_RET || top == WF_IR_OP_UNREACHABLE))
                {
                    const uint32_t is_br = (uint32_t)(top == WF_IR_OP_BR);
                    const uint32_t is_cbr = (uint32_t)(top == WF_IR_OP_COND_BR);
                    const uint32_t ns = is_br + is_cbr * 2u;
                    uint32_t aux_lo = (uint32_t)d_aux[tail].imm_u64;
                    uint32_t m_br = 0u - is_br;
                    uint32_t m_cbr = 0u - is_cbr;
                    __asm__("" : "+r"(aux_lo), "+r"(m_br), "+r"(m_cbr));
                    const uint32_t d0 = (aux_lo & m_br) | (t->op1 & m_cbr);
                    const uint32_t d1 = t->op2 & m_cbr;
                    const uint32_t max_d = d0 > d1 ? d0 : d1;
                    if (BUSTER_UNLIKELY(max_d >= nb))
                    {
                        ok = false;
                        break;
                    }
                    const uint32_t b0 = (uint32_t)(ns != 0u) & (uint32_t)(d0 <= bb);
                    const uint32_t b1 = is_cbr & (uint32_t)(d1 <= bb);
                    if (BUSTER_UNLIKELY((b0 | b1) != 0u))
                    {
                        const uint32_t bd0 = b0 != 0u ? d0 : nb;
                        const uint32_t bd1 = b1 != 0u ? d1 : nb;
                        const uint32_t bd = bd0 < bd1 ? bd0 : bd1;
                        uint32_t cur_lo = bd;
                        uint8_t cur_sh = (b0 != 0u && b1 != 0u && d0 != d1) ? 0u : 1u;
                        uint32_t ic = out_back->iv_cnt;
                        while (ic > 0u && out_back->iv_src[ic - 1u] >= cur_lo)
                        {
                            const uint32_t prev_lo = out_back->iv_dst[ic - 1u];
                            if (prev_lo != cur_lo || out_back->iv_single_hdr[ic - 1u] == 0u)
                            {
                                cur_sh = 0u;
                            }
                            if (prev_lo < cur_lo)
                            {
                                cur_lo = prev_lo;
                            }
                            ic -= 1u;
                        }
                        if (ic < 32u)
                        {
                            out_back->iv_dst[ic] = cur_lo;
                            out_back->iv_src[ic] = bb;
                            out_back->iv_single_hdr[ic] = cur_sh;
                            out_back->iv_cnt = ic + 1u;
                        }
                        else
                        {
                            out_back->iv_valid = false;
                        }
                        out_back->back_cnt += b0 + b1;
                        if (bd < out_back->min_back_dst)
                        {
                            out_back->min_back_dst = bd;
                        }
                        out_back->max_back_src = bb;
                    }

                    succs_buf[total_edges] = d0;
                    succs_buf[total_edges + 1u] = d1;
                    total_edges += ns;
                    blk->succ_count = ns;
                    uint32_t pi0 = ns != 0u ? d0 : (nb + (bb & 3u));
                    uint32_t pi1 = is_cbr != 0u ? d1 : (nb + 4u + (bb & 3u));
                    __asm__("" : "+r"(pi0), "+r"(pi1));
                    pinfo[pi0] += 1u;
                    pinfo[pi1] += 1u;
                }
                else
                {
                    has_rare_term = true;
                    const uint32_t prev_bc = out_back->back_cnt;
                    if (!wf_opt_ssa_cfg_pass1_rare_cold(b, fn, bb, t, &d_aux[tail], NULL, pinfo, &total_edges,
                                                        &out_back->back_cnt, &out_back->min_back_dst,
                                                        &out_back->max_back_src))
                    {
                        ok = false;
                        break;
                    }
                    if (out_back->back_cnt != prev_bc)
                    {
                        out_back->iv_valid = false;
                    }
                }
            }
            if (BUSTER_UNLIKELY(ok && (b->total_direct_phis != 0u || b->has_addr_bb)))
            {
                const bool has_dp = b->total_direct_phis != 0u;
                const bool has_af = b->has_addr_bb;
                const uint8_t* const bb_dphi = b->bb_direct_phi_cnt;
                const uint32_t* const bb_flags = b->bb_flags;
                for (uint32_t bb = 0u; bb < nb; bb += 1u)
                {
                    blocks[bb].phi_count = has_dp ? bb_dphi[bb] : 0u;
                    blocks[bb].flags = has_af ? bb_flags[bb] : 0u;
                }
            }
        }
        BUSTER_WF_OPT_METRIC_ADD(cfg_edges_walked, total_edges);
        if (BUSTER_LIKELY(ok))
        {
            const uint32_t alloc_e = total_edges == 0u ? 1u : total_edges;
            if (total_edges == 0u)
            {
                mod->arena.used = succs_mark;
                fn->succs = (uint32_t*)wf_opt_empty_tbl;
                fn->preds = (uint32_t*)wf_opt_empty_tbl;
            }
            else
            {
                mod->arena.used = (size_t)((uint8_t*)(succs_buf + total_edges + 2u) - mod->arena.base);
                fn->preds = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)(total_edges + 12u) * sizeof(uint32_t), 16u);
            }
            if (fn->preds == NULL)
            {
                ok = false;
            }
            else
            {
                fn->block_count = nb;
                fn->block_cap = nb;
                fn->pred_count = total_edges;
                fn->pred_cap = alloc_e;
                fn->succ_count = total_edges;
                fn->succ_cap = alloc_e;
                uint32_t poff = 0u;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                for (uint32_t bb = 0u; bb < nb; bb += 1u)
                {
                    const uint32_t pc = (uint32_t)pinfo[bb];
                    blocks[bb].pred_off = poff;
                    blocks[bb].pred_count = pc;
                    pinfo[bb] = (uint64_t)poff << 32;
                    poff += pc;
                }
                for (uint32_t dk = 0u; dk < 8u; dk += 1u)
                {
                    pinfo[nb + dk] = (uint64_t)(total_edges + dk) << 32;
                }
                if (BUSTER_LIKELY(total_edges != 0u))
                {
                    if (BUSTER_LIKELY(!has_rare_term))
                    {
                        uint32_t* const restrict preds = fn->preds;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                        for (uint32_t bb = 0u; bb < nb; bb += 1u)
                        {
                            const WfOptBlock* const blk = &blocks[bb];
                            const uint32_t ns = blk->succ_count;
                            const uint32_t has1 = (uint32_t)(ns != 0u);
                            const uint32_t has2 = (uint32_t)(ns == 2u);
                            const uint32_t so = blk->succ_off;
                            uint32_t s0 = succs_buf[so];
                            uint32_t s1 = succs_buf[so + 1u];
                            __asm__("" : "+r"(s0), "+r"(s1));
                            uint32_t d0 = has1 != 0u ? s0 : (nb + (bb & 3u));
                            uint32_t d1 = has2 != 0u ? s1 : (nb + 4u + (bb & 3u));
                            __asm__("" : "+r"(d0), "+r"(d1));
                            const uint64_t p0 = pinfo[d0];
                            const uint32_t o0 = (uint32_t)p0;
                            pinfo[d0] = p0 + (uint64_t)has1;
                            preds[(uint32_t)(p0 >> 32) + o0] = bb;
                            const uint64_t p1 = pinfo[d1];
                            const uint32_t o1 = (uint32_t)p1;
                            pinfo[d1] = p1 + (uint64_t)has2;
                            preds[(uint32_t)(p1 >> 32) + o1] = bb;
                            if (BUSTER_LIKELY(has1 != 0u))
                            {
                                const uint32_t tail = blk->inst_off + blk->inst_count - 1u;
                                uint64_t br_imm = has2 != 0u ? wf_ir_aux_pack(o0, o1) : wf_ir_aux_pack(d0, o0);
                                __asm__("" : "+r"(br_imm));
                                d_aux[tail].imm_u64 = br_imm;
                            }
                        }
                    }
                    else
                    {
                        wf_opt_ssa_cfg_pass2_rare_cold(b, fn, pinfo);
                    }
                    mod->arena.used = (size_t)((uint8_t*)(fn->preds + total_edges) - mod->arena.base);
                }
            }
        }
    }
    BUSTER_WF_OPT_METRIC_MAX(ssa_scratch_peak_bytes, b->scratch.used);
    b->scratch.used = sc_mark;
    return ok;
}

// Cold CFG builder for the slow copy+remap path (preserves unpermuted 0..nb-1 order and records term_fix[]).
static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_build_cfg_slow_cold(
    WfOptSsaBuilder* b, WfOptModule* mod, WfOptFunc* fn, bool* out_all_forward,
    WfOptTermFix** out_term_fix, uint32_t* out_term_fix_cnt)
{
    bool ok = false;
    const uint32_t nb = b->block_count;
    bool all_fwd = true;
    WfOptTermFix* tfix = NULL;
    uint32_t tfix_cnt = 0u;
    fn->blocks = (WfOptBlock*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)nb * sizeof(WfOptBlock), 16u);
    if (fn->blocks != NULL)
    {
        ok = true;
        uint32_t total_edges = 0u;
        uint32_t cond_or_tbl_cnt = 0u;
        for (uint32_t bb = 0u; bb < nb && ok; bb += 1u)
        {
            const uint32_t tail = b->bb_tail[bb];
            if (tail == UINT32_MAX)
            {
                ok = false;
                break;
            }
            const WfOptInst* const t = &b->draft_inst[tail];
            const WfOptInstAux* const ta = &b->draft_aux[tail];
            uint32_t ns = 0u;
            if (t->op == WF_IR_OP_BR)
            {
                ns = 1u;
                const uint32_t dst = wf_ir_aux_lo(ta->imm_u64);
                if (dst >= nb)
                {
                    ok = false;
                }
                else
                {
                    if (dst <= bb)
                    {
                        all_fwd = false;
                    }
                    fn->blocks[dst].pred_count += 1u;
                }
            }
            else if (t->op == WF_IR_OP_COND_BR)
            {
                ns = 2u;
                cond_or_tbl_cnt += 1u;
                if (t->op1 >= nb || t->op2 >= nb)
                {
                    ok = false;
                }
                else
                {
                    if (t->op1 <= bb || t->op2 <= bb)
                    {
                        all_fwd = false;
                    }
                    fn->blocks[t->op1].pred_count += 1u;
                    fn->blocks[t->op2].pred_count += 1u;
                }
            }
            else if (t->op == WF_IR_OP_RET || t->op == WF_IR_OP_UNREACHABLE)
            {
                ns = 0u;
            }
            else if (t->op == WF_IR_OP_BR_TABLE)
            {
                const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
                ns = 1u + cnt;
                cond_or_tbl_cnt += 1u;
                if (t->op1 >= nb || off + cnt > b->switch_case_count)
                {
                    ok = false;
                }
                else
                {
                    if (t->op1 <= bb)
                    {
                        all_fwd = false;
                    }
                    fn->blocks[t->op1].pred_count += 1u;
                    for (uint32_t k = 0u; k < cnt; k += 1u)
                    {
                        const uint32_t dst = b->switch_cases[off + k].target_bb;
                        if (dst >= nb)
                        {
                            ok = false;
                            break;
                        }
                        if (dst <= bb)
                        {
                            all_fwd = false;
                        }
                        fn->blocks[dst].pred_count += 1u;
                    }
                }
            }
            else if (t->op == WF_IR_OP_INDIRECT_BR)
            {
                const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
                ns = cnt;
                if (off + cnt > b->ind_target_count)
                {
                    ok = false;
                }
                else
                {
                    for (uint32_t k = 0u; k < cnt; k += 1u)
                    {
                        const uint32_t dst = b->ind_targets[off + k].target_bb;
                        if (dst >= nb)
                        {
                            ok = false;
                            break;
                        }
                        if (dst <= bb)
                        {
                            all_fwd = false;
                        }
                        fn->blocks[dst].pred_count += 1u;
                    }
                }
            }
            else
            {
                ok = false;
            }
            fn->blocks[bb].succ_count = ns;
            total_edges += ns;
        }
        BUSTER_WF_OPT_METRIC_ADD(cfg_edges_walked, total_edges);
        if (ok)
        {
            const uint32_t alloc_e = total_edges == 0u ? 1u : total_edges;
            fn->preds = total_edges == 0u
                            ? (uint32_t*)wf_opt_empty_tbl
                            : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)total_edges * sizeof(uint32_t), 16u);
            fn->succs = total_edges == 0u
                            ? (uint32_t*)wf_opt_empty_tbl
                            : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)total_edges * sizeof(uint32_t), 16u);
            tfix = cond_or_tbl_cnt == 0u
                       ? NULL
                       : (WfOptTermFix*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)cond_or_tbl_cnt * sizeof(WfOptTermFix), 16u);
            if (fn->preds == NULL || fn->succs == NULL || (cond_or_tbl_cnt != 0u && tfix == NULL))
            {
                ok = false;
            }
            else
            {
                fn->block_count = nb;
                fn->block_cap = nb;
                fn->pred_count = total_edges;
                fn->pred_cap = alloc_e;
                fn->succ_count = total_edges;
                fn->succ_cap = alloc_e;
                uint32_t poff = 0u;
                uint32_t soff = 0u;
                for (uint32_t bb = 0u; bb < nb; bb += 1u)
                {
                    fn->blocks[bb].pred_off = poff;
                    poff += fn->blocks[bb].pred_count;
                    fn->blocks[bb].pred_count = 0u;
                    fn->blocks[bb].succ_off = soff;
                    soff += fn->blocks[bb].succ_count;
                }
                for (uint32_t bb = 0u; bb < nb; bb += 1u)
                {
                    const uint32_t tail = b->bb_tail[bb];
                    WfOptInst* const t = &b->draft_inst[tail];
                    WfOptInstAux* const ta = &b->draft_aux[tail];
                    const uint32_t so = fn->blocks[bb].succ_off;
                    if (t->op == WF_IR_OP_BR)
                    {
                        const uint32_t dst = wf_ir_aux_lo(ta->imm_u64);
                        const uint32_t ord = fn->blocks[dst].pred_count++;
                        fn->preds[fn->blocks[dst].pred_off + ord] = bb;
                        fn->succs[so] = dst;
                        ta->imm_u64 = wf_ir_aux_pack(dst, ord);
                    }
                    else if (t->op == WF_IR_OP_COND_BR)
                    {
                        const uint32_t d0 = t->op1;
                        const uint32_t d1 = t->op2;
                        const uint32_t o0 = fn->blocks[d0].pred_count++;
                        fn->preds[fn->blocks[d0].pred_off + o0] = bb;
                        fn->succs[so] = d0;
                        const uint32_t o1 = fn->blocks[d1].pred_count++;
                        fn->preds[fn->blocks[d1].pred_off + o1] = bb;
                        fn->succs[so + 1u] = d1;
                        ta->imm_u64 = wf_ir_aux_pack(o0, o1);
                        tfix[tfix_cnt++] = (WfOptTermFix){ bb, d0, d1 };
                    }
                    else if (t->op == WF_IR_OP_BR_TABLE)
                    {
                        const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
                        const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
                        const uint32_t d0 = t->op1;
                        const uint32_t o0 = fn->blocks[d0].pred_count++;
                        fn->preds[fn->blocks[d0].pred_off + o0] = bb;
                        fn->succs[so] = d0;
                        t->op2 = o0;
                        tfix[tfix_cnt++] = (WfOptTermFix){ bb, d0, o0 };
                        for (uint32_t k = 0u; k < cnt; k += 1u)
                        {
                            const uint32_t dst = b->switch_cases[off + k].target_bb;
                            const uint32_t ord = fn->blocks[dst].pred_count++;
                            fn->preds[fn->blocks[dst].pred_off + ord] = bb;
                            fn->succs[so + 1u + k] = dst;
                            b->switch_cases[off + k].edge_ord = ord;
                        }
                    }
                    else if (t->op == WF_IR_OP_INDIRECT_BR)
                    {
                        const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
                        const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
                        for (uint32_t k = 0u; k < cnt; k += 1u)
                        {
                            const uint32_t dst = b->ind_targets[off + k].target_bb;
                            const uint32_t ord = fn->blocks[dst].pred_count++;
                            fn->preds[fn->blocks[dst].pred_off + ord] = bb;
                            fn->succs[so + k] = dst;
                            b->ind_targets[off + k].edge_ord = ord;
                        }
                    }
                }
            }
        }
    }
    *out_all_forward = all_fwd;
    *out_term_fix = tfix;
    *out_term_fix_cnt = tfix_cnt;
    return ok;
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_ssa_emit_undefs_cold(
    const WfOptSsaBuilder* b, WfOptFunc* fn, const uint8_t* var_need_undef, uint32_t* var_undef_id, uint32_t* cur_val,
    uint32_t out_i)
{
    for (uint32_t v = 0u; v < b->var_count; v += 1u)
    {
        if (var_need_undef[v] != 0u)
        {
            var_undef_id[v] = out_i;
            if (cur_val != NULL)
            {
                cur_val[v] = out_i;
            }
            WfOptInst* const ui = &fn->insts[out_i];
            WfOptInstAux* const ua = &fn->aux[out_i];
            ui->op = WF_IR_OP_UNDEF;
            ui->ty = b->vars[v].ir_ty;
            ui->flags = 0u;
            ui->op0 = BUSTER_WF_IR_VAL_NONE;
            ui->op1 = BUSTER_WF_IR_VAL_NONE;
            ui->op2 = BUSTER_WF_IR_VAL_NONE;
            ua->imm_u64 = 0u;
            ua->alias_id = 0u;
            ua->meta = 0u;
            out_i += 1u;
        }
    }
    return out_i;
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_homes_scan_insts_cap_cold(
    WfOptSsaBuilder* b, const uint8_t* var_kind)
{
    uint32_t any_cap = 0u;
    const uint32_t nd = b->draft_count;
    const uint32_t nr = b->ssa_read_count;
    if (nd >= UINT32_C(65535))
    {
        any_cap = 1u;
    }
    else
    {
        const size_t sc_mark = b->scratch.used;
        uint32_t* const read_bounds =
            (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nr + 1u) * sizeof(uint32_t), 64u);
        if (read_bounds == NULL)
        {
            any_cap = 1u;
        }
        else
        {
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
            for (uint32_t r = 0u; r < nr; r += 1u)
            {
                const uint32_t is_home = (uint32_t)(var_kind[b->ssa_read_var[r]] == 3u);
                const uint32_t rbb = b->ssa_read_bb[r];
                const uint32_t bnds = b->bb_head[rbb] | (b->bb_count[rbb] << 16);
                read_bounds[r] = is_home ? bnds : UINT32_C(0xFFFF0000);
            }
            const uint32_t* const words = (const uint32_t*)b->draft_inst;
            const uint32_t total_words = nd * 4u;
            const __m512i v_top2 = _mm512_set1_epi32((int)UINT32_C(0xC0000000));
            const __m512i v_tag = _mm512_set1_epi32((int)BUSTER_WF_IR_SSA_READ_TAG);
            const __m512i v_low30 = _mm512_set1_epi32((int)UINT32_C(0x3FFFFFFF));
            const __m512i v_nr = _mm512_set1_epi32((int)nr);
            const __m512i v_ffff = _mm512_set1_epi32(0xFFFF);
            const __m512i v_di_step = _mm512_set1_epi32(4);
            __m512i v_di = _mm512_setr_epi32(0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3);
            __mmask16 cap_mask = 0u;
            uint32_t w = 0u;
            if (nr <= 16u)
            {
                const __mmask16 lm = nr == 16u ? (__mmask16)0xFFFFu : (__mmask16)((1u << nr) - 1u);
                const __m512i lut0 = _mm512_maskz_loadu_epi32(lm, (const void*)read_bounds);
                while (w + 16u <= total_words)
                {
                    const __m512i v = _mm512_loadu_si512((const void*)(words + w));
                    const __mmask16 m0 = _mm512_mask_cmpeq_epi32_mask(0xEEEEu, _mm512_and_si512(v, v_top2), v_tag);
                    const __m512i idx = _mm512_and_si512(v, v_low30);
                    const __mmask16 m = _mm512_mask_cmplt_epu32_mask(m0, idx, v_nr);
                    const __m512i vb = _mm512_permutexvar_epi32(idx, lut0);
                    cap_mask = (__mmask16)(cap_mask | _mm512_mask_cmpge_epu32_mask(
                                                          m, _mm512_sub_epi32(v_di, _mm512_and_si512(vb, v_ffff)),
                                                          _mm512_srli_epi32(vb, 16)));
                    v_di = _mm512_add_epi32(v_di, v_di_step);
                    w += 16u;
                }
                if (w < total_words)
                {
                    const __mmask16 valid_m = (__mmask16)((1u << (total_words - w)) - 1u);
                    const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(words + w));
                    const __mmask16 m0 = _mm512_mask_cmpeq_epi32_mask((__mmask16)(valid_m & 0xEEEEu),
                                                                      _mm512_and_si512(v, v_top2), v_tag);
                    const __m512i idx = _mm512_and_si512(v, v_low30);
                    const __mmask16 m = _mm512_mask_cmplt_epu32_mask(m0, idx, v_nr);
                    const __m512i vb = _mm512_permutexvar_epi32(idx, lut0);
                    cap_mask = (__mmask16)(cap_mask | _mm512_mask_cmpge_epu32_mask(
                                                          m, _mm512_sub_epi32(v_di, _mm512_and_si512(vb, v_ffff)),
                                                          _mm512_srli_epi32(vb, 16)));
                }
            }
            else if (nr <= 32u)
            {
                const uint32_t rem1 = nr - 16u;
                const __mmask16 lm1 = rem1 == 16u ? (__mmask16)0xFFFFu : (__mmask16)((1u << rem1) - 1u);
                const __m512i lut0 = _mm512_loadu_si512((const void*)read_bounds);
                const __m512i lut1 = _mm512_maskz_loadu_epi32(lm1, (const void*)(read_bounds + 16u));
                while (w + 16u <= total_words)
                {
                    const __m512i v = _mm512_loadu_si512((const void*)(words + w));
                    const __mmask16 m0 = _mm512_mask_cmpeq_epi32_mask(0xEEEEu, _mm512_and_si512(v, v_top2), v_tag);
                    const __m512i idx = _mm512_and_si512(v, v_low30);
                    const __mmask16 m = _mm512_mask_cmplt_epu32_mask(m0, idx, v_nr);
                    const __m512i vb = _mm512_permutex2var_epi32(lut0, idx, lut1);
                    cap_mask = (__mmask16)(cap_mask | _mm512_mask_cmpge_epu32_mask(
                                                          m, _mm512_sub_epi32(v_di, _mm512_and_si512(vb, v_ffff)),
                                                          _mm512_srli_epi32(vb, 16)));
                    v_di = _mm512_add_epi32(v_di, v_di_step);
                    w += 16u;
                }
                if (w < total_words)
                {
                    const __mmask16 valid_m = (__mmask16)((1u << (total_words - w)) - 1u);
                    const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(words + w));
                    const __mmask16 m0 = _mm512_mask_cmpeq_epi32_mask((__mmask16)(valid_m & 0xEEEEu),
                                                                      _mm512_and_si512(v, v_top2), v_tag);
                    const __m512i idx = _mm512_and_si512(v, v_low30);
                    const __mmask16 m = _mm512_mask_cmplt_epu32_mask(m0, idx, v_nr);
                    const __m512i vb = _mm512_permutex2var_epi32(lut0, idx, lut1);
                    cap_mask = (__mmask16)(cap_mask | _mm512_mask_cmpge_epu32_mask(
                                                          m, _mm512_sub_epi32(v_di, _mm512_and_si512(vb, v_ffff)),
                                                          _mm512_srli_epi32(vb, 16)));
                }
            }
            else
            {
                while (w + 16u <= total_words)
                {
                    const __m512i v = _mm512_loadu_si512((const void*)(words + w));
                    const __mmask16 m0 = _mm512_mask_cmpeq_epi32_mask(0xEEEEu, _mm512_and_si512(v, v_top2), v_tag);
                    if (m0 != 0u)
                    {
                        const __m512i idx = _mm512_and_si512(v, v_low30);
                        const __mmask16 m = _mm512_mask_cmplt_epu32_mask(m0, idx, v_nr);
                        const __m512i vb =
                            _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), m, idx, (const void*)read_bounds, 4);
                        cap_mask = (__mmask16)(cap_mask | _mm512_mask_cmpge_epu32_mask(
                                                              m, _mm512_sub_epi32(v_di, _mm512_and_si512(vb, v_ffff)),
                                                              _mm512_srli_epi32(vb, 16)));
                    }
                    v_di = _mm512_add_epi32(v_di, v_di_step);
                    w += 16u;
                }
                if (w < total_words)
                {
                    const __mmask16 valid_m = (__mmask16)((1u << (total_words - w)) - 1u);
                    const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(words + w));
                    const __mmask16 m0 = _mm512_mask_cmpeq_epi32_mask((__mmask16)(valid_m & 0xEEEEu),
                                                                      _mm512_and_si512(v, v_top2), v_tag);
                    if (m0 != 0u)
                    {
                        const __m512i idx = _mm512_and_si512(v, v_low30);
                        const __mmask16 m = _mm512_mask_cmplt_epu32_mask(m0, idx, v_nr);
                        const __m512i vb =
                            _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), m, idx, (const void*)read_bounds, 4);
                        cap_mask = (__mmask16)(cap_mask | _mm512_mask_cmpge_epu32_mask(
                                                              m, _mm512_sub_epi32(v_di, _mm512_and_si512(vb, v_ffff)),
                                                              _mm512_srli_epi32(vb, 16)));
                    }
                }
            }
            any_cap = (uint32_t)(cap_mask != 0u);
        }
        b->scratch.used = sc_mark;
    }
    return any_cap;
}

// Branchless capture + total_hw check for contiguous functions (only called when an expression switched blocks un-frozen!).
static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_homes_check_any_cap_avx512(
    WfOptSsaBuilder* b, const uint8_t* var_kind, uint32_t* out_any_cap, uint32_t* out_total_hw)
{
    const uint32_t nr = b->ssa_read_count;
    uint32_t any_cap = 0u;
    uint32_t total_hw = 0u;

#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
    for (uint32_t r = 0u; r < nr; r += 1u)
    {
        const uint32_t is_home = (uint32_t)(var_kind[b->ssa_read_var[r]] == 3u);
        any_cap |= is_home & (uint32_t)(b->ssa_read_escaped[r] != 0u);
    }
    const uint32_t wc = b->write_count;
    const WfOptSsaWriteRec* const wrs = b->writes;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
    for (uint32_t wi = 0u; wi < wc; wi += 1u)
    {
        const uint32_t var_id = wrs[wi].var_id;
        const uint32_t wbb = wrs[wi].bb;
        const uint32_t wv = wrs[wi].val_inst;
        const uint32_t is_home = (uint32_t)(var_kind[var_id] == 3u);
        total_hw += is_home;
        const uint32_t wv_is_r = is_home & (uint32_t)((wv & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG);
        const uint32_t wv_r = wv & ~BUSTER_WF_IR_SSA_READ_TAG;
        const uint32_t wv_ok = wv_is_r & (uint32_t)(wv_r < nr);
        const uint32_t wv_sr = wv_ok ? wv_r : 0u;
        any_cap |= wv_ok & (uint32_t)(var_kind[b->ssa_read_var[wv_sr]] == 3u) &
                   (uint32_t)(b->ssa_read_bb[wv_sr] != wbb);

        const WfOptInst* const t = &b->draft_inst[b->bb_tail[wbb]];
        const uint32_t top0 = t->op0;
        const uint8_t top = t->op;
        const uint32_t t_has_cond = (uint32_t)(top == WF_IR_OP_COND_BR) |
                                    (uint32_t)(top == WF_IR_OP_BR_TABLE) |
                                    (uint32_t)(top == WF_IR_OP_INDIRECT_BR);
        const uint32_t t_is_r =
            is_home & (uint32_t)((top0 & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG) & t_has_cond;
        const uint32_t tr = top0 & ~BUSTER_WF_IR_SSA_READ_TAG;
        const uint32_t tr_ok = t_is_r & (uint32_t)(tr < nr);
        const uint32_t tr_sr = tr_ok ? tr : 0u;
        any_cap |= tr_ok & (uint32_t)(b->ssa_read_var[tr_sr] == var_id);
    }
    if (BUSTER_UNLIKELY(b->total_direct_phis != 0u && any_cap == 0u))
    {
        const uint32_t nb = b->block_count;
        for (uint32_t bb = 0u; bb < nb; bb += 1u)
        {
            const uint32_t pc = b->bb_direct_phi_cnt[bb];
            if (pc != 0u)
            {
                const uint32_t head = b->bb_head[bb];
                for (uint32_t k = 0u; k < pc; k += 1u)
                {
                    const WfOptInst* const pi = &b->draft_inst[head + k];
                    const uint32_t p0 = pi->op0;
                    const uint32_t p1 = pi->op1;
                    if ((p0 & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
                    {
                        const uint32_t r = p0 & ~BUSTER_WF_IR_SSA_READ_TAG;
                        if (r < nr && var_kind[b->ssa_read_var[r]] == 3u)
                        {
                            any_cap = 1u;
                        }
                    }
                    if ((p1 & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
                    {
                        const uint32_t r = p1 & ~BUSTER_WF_IR_SSA_READ_TAG;
                        if (r < nr && var_kind[b->ssa_read_var[r]] == 3u)
                        {
                            any_cap = 1u;
                        }
                    }
                }
            }
        }
    }
    if (BUSTER_UNLIKELY(b->has_expr_bb_switch && any_cap == 0u))
    {
        any_cap = wf_opt_homes_scan_insts_cap_cold(b, var_kind);
    }
    *out_any_cap = any_cap;
    *out_total_hw = total_hw;
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_homes_emit_writes_nonmono_cold(
    const WfOptSsaBuilder* b, WfOptFunc* fn, const uint32_t* emit_ord, const uint8_t* var_kind,
    const uint32_t* var_home, const uint32_t* read_to_final, uint32_t nd)
{
    const uint32_t nb = fn->block_count;
    uint32_t hw_pos = 0u;
    for (uint32_t bb = 0u; bb < nb; bb += 1u)
    {
        const uint32_t old_bb = emit_ord != NULL ? emit_ord[bb] : bb;
        fn->blocks[bb].hw_off = hw_pos;
        for (uint32_t wi = b->bb_write_head[old_bb]; wi != UINT32_MAX; wi = b->writes[wi].next_in_bb)
        {
            const uint32_t v = b->writes[wi].var_id;
            if (var_kind[v] == 3u)
            {
                const uint32_t h = var_home[v];
                const uint32_t raw_v = b->writes[wi].val_inst;
                const uint32_t fval = ((raw_v & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
                                          ? read_to_final[raw_v & ~BUSTER_WF_IR_SSA_READ_TAG]
                                          : raw_v;
                if (fval != nd + h)
                {
                    fn->home_writes[hw_pos].home = h;
                    fn->home_writes[hw_pos].val = fval;
                    hw_pos += 1u;
                }
            }
        }
        fn->blocks[bb].hw_count = hw_pos - fn->blocks[bb].hw_off;
    }
    return hw_pos;
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_homes_find_captures_slow_cold(
    const WfOptSsaBuilder* b, const uint8_t* var_kind, uint8_t* read_needs_cap,
    uint32_t* out_cap_cnt, uint32_t* out_total_hw)
{
    const uint32_t nb = b->block_count;
    const uint32_t nr = b->ssa_read_count;
    for (uint32_t r = 0u; r < nr; r += 1u)
    {
        if (b->ssa_read_escaped[r] != 0u && var_kind[b->ssa_read_var[r]] == 3u)
        {
            read_needs_cap[r] = 1u;
        }
    }
    const __m512i v_top2 = _mm512_set1_epi32((int)UINT32_C(0xC0000000));
    const __m512i v_tag = _mm512_set1_epi32((int)BUSTER_WF_IR_SSA_READ_TAG);
    for (uint32_t bb = 0u; bb < nb; bb += 1u)
    {
        const uint32_t cnt = b->bb_count[bb];
        if (cnt == 0u)
        {
            continue;
        }
        if (wf_opt_ssa_bb_is_contig(b, bb))
        {
            const uint32_t head = b->bb_head[bb];
            const uint32_t phi_end = b->total_direct_phis != 0u ? b->bb_direct_phi_cnt[bb] : 0u;
            const uint32_t* const words = (const uint32_t*)(b->draft_inst + head);
            const uint32_t total_words = cnt * 4u;
            uint32_t w = 0u;
            while (w + 16u <= total_words)
            {
                const __m512i v = _mm512_loadu_si512((const void*)(words + w));
                uint32_t m = (uint32_t)_mm512_mask_cmpeq_epi32_mask(0xEEEEu, _mm512_and_si512(v, v_top2), v_tag);
                while (m != 0u)
                {
                    const uint32_t lane = (uint32_t)__builtin_ctz(m);
                    m &= m - 1u;
                    const uint32_t pos = w + lane;
                    const uint32_t r = words[pos] & ~BUSTER_WF_IR_SSA_READ_TAG;
                    if (r < nr && var_kind[b->ssa_read_var[r]] == 3u &&
                        (b->ssa_read_bb[r] != bb || (pos >> 2) < phi_end))
                    {
                        read_needs_cap[r] = 1u;
                    }
                }
                w += 16u;
            }
            if (w < total_words)
            {
                const uint32_t rem = total_words - w;
                const __mmask16 valid_m = (__mmask16)((1u << rem) - 1u);
                const __m512i v = _mm512_maskz_loadu_epi32(valid_m, (const void*)(words + w));
                uint32_t m = (uint32_t)_mm512_mask_cmpeq_epi32_mask((__mmask16)(valid_m & 0xEEEEu),
                                                                   _mm512_and_si512(v, v_top2), v_tag);
                while (m != 0u)
                {
                    const uint32_t lane = (uint32_t)__builtin_ctz(m);
                    m &= m - 1u;
                    const uint32_t pos = w + lane;
                    const uint32_t r = words[pos] & ~BUSTER_WF_IR_SSA_READ_TAG;
                    if (r < nr && var_kind[b->ssa_read_var[r]] == 3u &&
                        (b->ssa_read_bb[r] != bb || (pos >> 2) < phi_end))
                    {
                        read_needs_cap[r] = 1u;
                    }
                }
            }
        }
        else
        {
            for (uint32_t di = b->bb_head[bb]; di != UINT32_MAX; di = b->draft_next[di])
            {
                const WfOptInst* const inst = &b->draft_inst[di];
                const bool is_phi2 = (inst->op == WF_IR_OP_PHI2);
                const uint32_t ops[3] = { inst->op0, inst->op1, inst->op2 };
                for (uint32_t j = 0u; j < 3u; j += 1u)
                {
                    if ((ops[j] & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
                    {
                        const uint32_t r = ops[j] & ~BUSTER_WF_IR_SSA_READ_TAG;
                        if (r < nr && var_kind[b->ssa_read_var[r]] == 3u && (b->ssa_read_bb[r] != bb || is_phi2))
                        {
                            read_needs_cap[r] = 1u;
                        }
                    }
                }
            }
        }
    }
    uint32_t total_hw = 0u;
    for (uint32_t wi = 0u; wi < b->write_count; wi += 1u)
    {
        const WfOptSsaWriteRec* const wr = &b->writes[wi];
        if (var_kind[wr->var_id] == 3u)
        {
            total_hw += 1u;
            if ((wr->val_inst & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
            {
                const uint32_t r = wr->val_inst & ~BUSTER_WF_IR_SSA_READ_TAG;
                if (r < nr && var_kind[b->ssa_read_var[r]] == 3u && b->ssa_read_bb[r] != wr->bb)
                {
                    read_needs_cap[r] = 1u;
                }
            }
            const uint32_t tail = b->bb_tail[wr->bb];
            if (tail != UINT32_MAX)
            {
                const WfOptInst* const t = &b->draft_inst[tail];
                if ((t->op0 & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG &&
                    (t->op == WF_IR_OP_COND_BR || t->op == WF_IR_OP_BR_TABLE || t->op == WF_IR_OP_INDIRECT_BR))
                {
                    const uint32_t r = t->op0 & ~BUSTER_WF_IR_SSA_READ_TAG;
                    if (r < nr && b->ssa_read_var[r] == wr->var_id)
                    {
                        read_needs_cap[r] = 1u;
                    }
                }
            }
        }
    }
    uint32_t cap_cnt = 0u;
    for (uint32_t r = 0u; r < nr; r += 1u)
    {
        cap_cnt += read_needs_cap[r];
    }
    *out_cap_cnt = cap_cnt;
    *out_total_hw = total_hw;
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_homes_emit_caps_cold(
    const WfOptSsaBuilder* b, WfOptFunc* fn, const uint32_t* var_home, const uint32_t* bb_cap_head,
    const uint32_t* cap_next, uint32_t* cap_final_id, uint32_t final_ni, uint32_t bb, uint32_t out_i)
{
    for (uint32_t r = bb_cap_head[bb]; r != UINT32_MAX; r = cap_next[r])
    {
        cap_final_id[r] = out_i;
        WfOptInst* const ci = &fn->insts[out_i];
        WfOptInstAux* const ca = &fn->aux[out_i];
        ci->op = WF_IR_OP_BITCAST;
        ci->ty = b->ssa_read_ty[r];
        ci->flags = 0u;
        ci->op0 = final_ni + var_home[b->ssa_read_var[r]];
        ci->op1 = BUSTER_WF_IR_VAL_NONE;
        ci->op2 = BUSTER_WF_IR_VAL_NONE;
        ca->imm_u64 = 0u;
        ca->alias_id = 0u;
        ca->meta = 0u;
        out_i += 1u;
    }
    return out_i;
}

static BUSTER_WF_OPT_SSA_PROMO_COLD uint32_t wf_opt_homes_copy_noncontig_bb0_agg_cold(
    const WfOptSsaBuilder* b, WfOptFunc* fn, uint32_t* draft_to_final, uint32_t undef_needed,
    const uint8_t* var_need_undef, uint32_t* var_undef_id, const uint32_t* var_home, const uint32_t* bb_cap_head,
    const uint32_t* cap_next, uint32_t* cap_final_id, uint32_t final_ni, uint32_t bb0_cap_cnt, uint32_t out_i)
{
    for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
    {
        if (b->draft_inst[di].op == WF_IR_OP_PARAM)
        {
            draft_to_final[di] = out_i;
            fn->insts[out_i] = b->draft_inst[di];
            fn->aux[out_i] = b->draft_aux[di];
            out_i += 1u;
        }
    }
    out_i = wf_opt_ssa_copy_bb0_param_agg_cold(b, fn, draft_to_final, out_i);
    if (undef_needed != 0u)
    {
        out_i = wf_opt_ssa_emit_undefs_cold(b, fn, var_need_undef, var_undef_id, NULL, out_i);
    }
    if (bb0_cap_cnt != 0u)
    {
        out_i = wf_opt_homes_emit_caps_cold(b, fn, var_home, bb_cap_head, cap_next, cap_final_id, final_ni, 0u, out_i);
    }
    return wf_opt_ssa_copy_bb0_non_param_agg_cold(b, fn, draft_to_final, out_i);
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_homes_copy_noncontig_bb0_cold(
    const WfOptSsaBuilder* b, WfOptFunc* fn, uint32_t* draft_to_final, uint32_t undef_needed,
    const uint8_t* var_need_undef, uint32_t* var_undef_id, const uint32_t* var_home, const uint32_t* bb_cap_head,
    const uint32_t* cap_next, uint32_t* cap_final_id, uint32_t final_ni, uint32_t bb0_cap_cnt, uint32_t out_i)
{
    if (BUSTER_UNLIKELY((b->promo_flags & BUSTER_WF_SSA_PF_HAS_AGG_OPS) != 0u))
    {
        out_i = wf_opt_homes_copy_noncontig_bb0_agg_cold(b, fn, draft_to_final, undef_needed, var_need_undef,
                                                         var_undef_id, var_home, bb_cap_head, cap_next, cap_final_id,
                                                         final_ni, bb0_cap_cnt, out_i);
    }
    else
    {
        for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
        {
            if (b->draft_inst[di].op == WF_IR_OP_PARAM)
            {
                draft_to_final[di] = out_i;
                fn->insts[out_i] = b->draft_inst[di];
                fn->aux[out_i] = b->draft_aux[di];
                out_i += 1u;
            }
        }
        if (undef_needed != 0u)
        {
            out_i = wf_opt_ssa_emit_undefs_cold(b, fn, var_need_undef, var_undef_id, NULL, out_i);
        }
        if (bb0_cap_cnt != 0u)
        {
            out_i = wf_opt_homes_emit_caps_cold(b, fn, var_home, bb_cap_head, cap_next, cap_final_id, final_ni, 0u, out_i);
        }
        for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
        {
            if (b->draft_inst[di].op != WF_IR_OP_PARAM)
            {
                draft_to_final[di] = out_i;
                fn->insts[out_i] = b->draft_inst[di];
                fn->aux[out_i] = b->draft_aux[di];
                out_i += 1u;
            }
        }
    }
    return out_i;
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_homes_copy_noncontig_bb_cold(
    const WfOptSsaBuilder* b, WfOptFunc* fn, uint32_t* draft_to_final, const uint32_t* var_home,
    const uint32_t* bb_cap_head, const uint32_t* cap_next, uint32_t* cap_final_id, uint32_t final_ni, uint32_t bb,
    uint32_t cap_cnt, uint32_t out_i)
{
    if (cap_cnt != 0u)
    {
        for (uint32_t di = b->bb_head[bb]; di != UINT32_MAX; di = b->draft_next[di])
        {
            if (b->draft_inst[di].op == WF_IR_OP_PHI2)
            {
                draft_to_final[di] = out_i;
                fn->insts[out_i] = b->draft_inst[di];
                fn->aux[out_i] = b->draft_aux[di];
                out_i += 1u;
            }
        }
        out_i = wf_opt_homes_emit_caps_cold(b, fn, var_home, bb_cap_head, cap_next, cap_final_id, final_ni, bb, out_i);
        for (uint32_t di = b->bb_head[bb]; di != UINT32_MAX; di = b->draft_next[di])
        {
            if (b->draft_inst[di].op != WF_IR_OP_PHI2)
            {
                draft_to_final[di] = out_i;
                fn->insts[out_i] = b->draft_inst[di];
                fn->aux[out_i] = b->draft_aux[di];
                out_i += 1u;
            }
        }
    }
    else
    {
        for (uint32_t di = b->bb_head[bb]; di != UINT32_MAX; di = b->draft_next[di])
        {
            draft_to_final[di] = out_i;
            fn->insts[out_i] = b->draft_inst[di];
            fn->aux[out_i] = b->draft_aux[di];
            out_i += 1u;
        }
    }
    return out_i;
}

// Cold copy+remap finalizer (invoked only for non-contiguous blocks, late bb0 allocas, undefs, or home captures).
static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_finalize_slow_cold(
    WfOptSsaBuilder* b, WfOptModule* mod, WfOptFunc* fn, uint32_t fn_idx, uint32_t sym_id, uint8_t ret_ty,
    uint32_t fn_flags, const uint8_t* param_tys, const uint32_t* param_agg_sizes, uint32_t param_count,
    const uint8_t* var_kind, const uint32_t* var_home, uint32_t home_count, uint32_t undef_needed)
{
    bool ok = false;
    const uint32_t nb = b->block_count;
    const uint32_t nd = b->draft_count;
    const uint32_t nr = b->ssa_read_count;
    const uint32_t nv = b->var_count;

    uint8_t* var_need_undef = NULL;
    uint32_t* var_undef_id = NULL;
    bool prep_ok = true;
    if (undef_needed != 0u)
    {
        var_need_undef = (uint8_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)(nv + 1u), 64u);
        var_undef_id = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nv + 1u) * sizeof(uint32_t), 64u);
        if (var_need_undef == NULL || var_undef_id == NULL)
        {
            prep_ok = false;
        }
        else
        {
            for (uint32_t v = 0u; v < nv; v += 1u)
            {
                var_undef_id[v] = BUSTER_WF_IR_VAL_NONE;
                if (var_kind[v] == 1u)
                {
                    var_need_undef[v] = 1u;
                }
            }
        }
    }

    bool all_forward = false;
    WfOptTermFix* term_fix = NULL;
    uint32_t term_fix_cnt = 0u;
    const bool cfg_ok = prep_ok && wf_opt_ssa_build_cfg_slow_cold(b, mod, fn, &all_forward, &term_fix, &term_fix_cnt);

    uint8_t* read_needs_cap = NULL;
    uint32_t cap_count = 0u;
    uint32_t total_hw = 0u;
    uint32_t* bb_cap_head = NULL;
    uint32_t* cap_next = NULL;
    uint32_t* bb_cap_cnt = NULL;
    uint32_t* cap_final_id = NULL;
    bool tables_ok = cfg_ok;
    if (tables_ok && home_count != 0u)
    {
        if (b->has_expr_bb_switch || b->any_ssa_read_escaped)
        {
            read_needs_cap = (uint8_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)(nr + 1u), 64u);
            if (read_needs_cap == NULL)
            {
                tables_ok = false;
            }
            else
            {
                wf_opt_homes_find_captures_slow_cold(b, var_kind, read_needs_cap, &cap_count, &total_hw);
            }
        }
        else
        {
            for (uint32_t wi = 0u; wi < b->write_count; wi += 1u)
            {
                total_hw += (uint32_t)(var_kind[b->writes[wi].var_id] == 3u);
            }
        }
        if (tables_ok && cap_count != 0u)
        {
            bb_cap_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
            cap_next = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nr + 1u) * sizeof(uint32_t), 64u);
            bb_cap_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
            cap_final_id = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nr + 1u) * sizeof(uint32_t), 64u);
            if (bb_cap_head == NULL || cap_next == NULL || bb_cap_cnt == NULL || cap_final_id == NULL)
            {
                tables_ok = false;
            }
            else
            {
                memset(bb_cap_head, 0xFF, (size_t)nb * sizeof(uint32_t));
                for (uint32_t r = 0u; r < nr; r += 1u)
                {
                    if (read_needs_cap[r] != 0u)
                    {
                        const uint32_t rbb = b->ssa_read_bb[r];
                        cap_next[r] = bb_cap_head[rbb];
                        bb_cap_head[rbb] = r;
                        bb_cap_cnt[rbb] += 1u;
                    }
                }
            }
        }
    }

    if (tables_ok)
    {
        const uint32_t final_ni = nd + undef_needed + cap_count;
        const uint32_t max_final_insts = final_ni + 1u;
        fn->insts = (WfOptInst*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)(max_final_insts + 4u) * sizeof(WfOptInst), 16u);
        fn->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)(max_final_insts + 4u) * sizeof(WfOptInstAux), 16u);
        fn->phi_args = (uint32_t*)wf_opt_empty_tbl;
        fn->call_args = b->call_arg_count == 0u
                            ? (uint32_t*)wf_opt_empty_tbl
                            : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)b->call_arg_count * sizeof(uint32_t), 16u);
        fn->switch_cases = b->switch_case_count == 0u
                               ? (WfOptSwitchCase*)wf_opt_empty_tbl
                               : (WfOptSwitchCase*)wf_opt_ir_arena_alloc(
                                     &mod->arena, (size_t)b->switch_case_count * sizeof(WfOptSwitchCase), 16u);
        fn->ind_targets = b->ind_target_count == 0u
                              ? (WfOptIndTarget*)wf_opt_empty_tbl
                              : (WfOptIndTarget*)wf_opt_ir_arena_alloc(
                                    &mod->arena, (size_t)b->ind_target_count * sizeof(WfOptIndTarget), 16u);
        fn->const_pool = b->const_pool_count == 0u
                             ? (WfOptConst128*)wf_opt_empty_tbl
                             : (WfOptConst128*)wf_opt_ir_arena_alloc(
                                   &mod->arena, (size_t)b->const_pool_count * sizeof(WfOptConst128), 16u);
        fn->home_tys = home_count == 0u
                           ? (uint8_t*)wf_opt_empty_tbl
                           : (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)home_count, 16u);
        fn->home_writes = total_hw == 0u
                              ? (WfOptHomeWrite*)wf_opt_empty_tbl
                              : (WfOptHomeWrite*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)total_hw * sizeof(WfOptHomeWrite), 16u);

        const uint32_t sentinel = nd + nr;
        uint32_t* const id_map =
            (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(sentinel + 17u) * sizeof(uint32_t), 64u);
        if (fn->insts != NULL && fn->aux != NULL && fn->call_args != NULL && fn->switch_cases != NULL &&
            fn->ind_targets != NULL && fn->const_pool != NULL && fn->home_tys != NULL && fn->home_writes != NULL &&
            id_map != NULL)
        {
            uint32_t* const draft_to_final = id_map;
            uint32_t* const read_to_final = id_map + nd;
            id_map[sentinel] = BUSTER_WF_IR_VAL_NONE;

            uint32_t out_i = 0u;
            bool draft_is_identity = (undef_needed == 0u && cap_count == 0u);
            for (uint32_t bb = 0u; bb < nb; bb += 1u)
            {
                const uint32_t c_cnt = bb_cap_cnt != NULL ? bb_cap_cnt[bb] : 0u;
                fn->blocks[bb].inst_off = out_i;
                fn->blocks[bb].phi_count = b->total_direct_phis != 0u ? b->bb_direct_phi_cnt[bb] : 0u;
                fn->blocks[bb].flags = b->has_addr_bb ? b->bb_flags[bb] : 0u;
                fn->blocks[bb].dom_parent = UINT32_MAX;

                const uint32_t cnt = b->bb_count[bb];
                if (bb == 0u)
                {
                    if (wf_opt_ssa_bb_is_contig(b, 0u) && undef_needed == 0u && c_cnt == 0u)
                    {
                        const uint32_t first = b->bb_head[0];
                        if (first != out_i)
                        {
                            draft_is_identity = false;
                        }
                        if (cnt != 0u)
                        {
                            wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first,
                                                     fn->aux + out_i, b->draft_aux + first,
                                                     draft_to_final + first, out_i, cnt);
                            out_i += cnt;
                        }
                    }
                    else if (wf_opt_ssa_bb_is_contig(b, 0u))
                    {
                        const uint32_t first = b->bb_head[0];
                        uint32_t np = b->bb0_param_count;
                        if (BUSTER_UNLIKELY((b->promo_flags & BUSTER_WF_SSA_PF_HAS_AGG_OPS) != 0u))
                        {
                            np = wf_opt_ssa_count_bb0_param_agg_cold(b, first, np, cnt, nd);
                        }
                        if (np != 0u)
                        {
                            wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first,
                                                     fn->aux + out_i, b->draft_aux + first,
                                                     draft_to_final + first, out_i, np);
                            out_i += np;
                        }
                        if (undef_needed != 0u)
                        {
                            out_i = wf_opt_ssa_emit_undefs_cold(b, fn, var_need_undef, var_undef_id, NULL, out_i);
                        }
                        if (c_cnt != 0u)
                        {
                            out_i = wf_opt_homes_emit_caps_cold(b, fn, var_home, bb_cap_head, cap_next,
                                                                cap_final_id, final_ni, 0u, out_i);
                        }
                        const uint32_t rem = cnt - np;
                        if (rem != 0u)
                        {
                            wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first + np,
                                                     fn->aux + out_i, b->draft_aux + first + np,
                                                     draft_to_final + first + np, out_i, rem);
                            out_i += rem;
                        }
                    }
                    else
                    {
                        draft_is_identity = false;
                        out_i = wf_opt_homes_copy_noncontig_bb0_cold(b, fn, draft_to_final, undef_needed,
                                                                     var_need_undef, var_undef_id, var_home,
                                                                     bb_cap_head, cap_next, cap_final_id,
                                                                     final_ni, c_cnt, out_i);
                    }
                }
                else if (wf_opt_ssa_bb_is_contig(b, bb))
                {
                    if (cnt != 0u)
                    {
                        const uint32_t first = b->bb_head[bb];
                        if (first != out_i)
                        {
                            draft_is_identity = false;
                        }
                        if (c_cnt == 0u)
                        {
                            wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first,
                                                     fn->aux + out_i, b->draft_aux + first,
                                                     draft_to_final + first, out_i, cnt);
                            out_i += cnt;
                        }
                        else
                        {
                            const uint32_t dp = b->total_direct_phis != 0u ? b->bb_direct_phi_cnt[bb] : 0u;
                            if (dp != 0u)
                            {
                                wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first,
                                                         fn->aux + out_i, b->draft_aux + first,
                                                         draft_to_final + first, out_i, dp);
                                out_i += dp;
                            }
                            out_i = wf_opt_homes_emit_caps_cold(b, fn, var_home, bb_cap_head, cap_next,
                                                                cap_final_id, final_ni, bb, out_i);
                            const uint32_t rem = cnt - dp;
                            if (rem != 0u)
                            {
                                wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first + dp,
                                                         fn->aux + out_i, b->draft_aux + first + dp,
                                                         draft_to_final + first + dp, out_i, rem);
                                out_i += rem;
                            }
                        }
                    }
                }
                else
                {
                    draft_is_identity = false;
                    out_i = wf_opt_homes_copy_noncontig_bb_cold(b, fn, draft_to_final, var_home,
                                                                bb_cap_head, cap_next, cap_final_id,
                                                                final_ni, bb, c_cnt, out_i);
                }
                fn->blocks[bb].inst_count = out_i - fn->blocks[bb].inst_off;
            }

            fn->inst_count = out_i;
            fn->inst_cap = max_final_insts;
            if (BUSTER_UNLIKELY(!draft_is_identity && (b->late_alloca_id < nd || b->small_scal_count != 0u)))
            {
                wf_opt_ssa_remap_promo_cold(b, draft_to_final, nd);
            }
            fn->phi_arg_count = 0u;
            fn->phi_arg_cap = 1u;
            fn->home_count = home_count;
            fn->home_cap = home_count == 0u ? 1u : home_count;

            for (uint32_t r = 0u; r < nr; r += 1u)
            {
                const uint32_t v = b->ssa_read_var[r];
                const uint8_t vk = var_kind[v];
                if (vk == 1u)
                {
                    read_to_final[r] = var_undef_id[v];
                }
                else if (vk == 2u)
                {
                    const uint32_t dv = b->vars[v].last_def_val;
                    read_to_final[r] = draft_is_identity ? dv : draft_to_final[dv];
                }
                else
                {
                    read_to_final[r] =
                        (cap_count != 0u && read_needs_cap[r] != 0u) ? cap_final_id[r] : (out_i + var_home[v]);
                }
            }

            uint32_t hw_pos = 0u;
            if (home_count != 0u)
            {
                for (uint32_t v = 0u; v < nv; v += 1u)
                {
                    if (var_kind[v] == 3u)
                    {
                        fn->home_tys[var_home[v]] = b->vars[v].ir_ty;
                    }
                }
                for (uint32_t bb = 0u; bb < nb; bb += 1u)
                {
                    fn->blocks[bb].hw_off = hw_pos;
                    for (uint32_t wi = b->bb_write_head[bb]; wi != UINT32_MAX; wi = b->writes[wi].next_in_bb)
                    {
                        const uint32_t v = b->writes[wi].var_id;
                        if (var_kind[v] == 3u)
                        {
                            const uint32_t h = var_home[v];
                            const uint32_t raw_v = b->writes[wi].val_inst;
                            const uint32_t fval =
                                draft_is_identity
                                    ? (((raw_v & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
                                           ? read_to_final[raw_v & ~BUSTER_WF_IR_SSA_READ_TAG]
                                           : raw_v)
                                    : wf_opt_ssa_remap_bf(id_map, nd, sentinel, raw_v);
                            if (fval != out_i + h)
                            {
                                fn->home_writes[hw_pos].home = h;
                                fn->home_writes[hw_pos].val = fval;
                                hw_pos += 1u;
                            }
                        }
                    }
                    fn->blocks[bb].hw_count = hw_pos - fn->blocks[bb].hw_off;
                }
            }
            fn->home_write_count = hw_pos;
            fn->home_write_cap = total_hw == 0u ? 1u : total_hw;

            wf_opt_ssa_remap_all_avx512(fn->insts, out_i, id_map, nd, sentinel);
            for (uint32_t k = 0u; k < term_fix_cnt; k += 1u)
            {
                const uint32_t tbb = term_fix[k].bb;
                WfOptInst* const ti = &fn->insts[fn->blocks[tbb].inst_off + fn->blocks[tbb].inst_count - 1u];
                ti->op1 = term_fix[k].op1;
                ti->op2 = term_fix[k].op2;
            }
            if (cap_count != 0u)
            {
                for (uint32_t r = 0u; r < nr; r += 1u)
                {
                    if (read_needs_cap[r] != 0u)
                    {
                        fn->insts[cap_final_id[r]].op0 = out_i + var_home[b->ssa_read_var[r]];
                    }
                }
            }
            for (uint32_t i = 0u; i < b->call_arg_count; i += 1u)
            {
                fn->call_args[i] = wf_opt_ssa_remap_bf(id_map, nd, sentinel, b->call_args[i]);
            }
            if (b->has_addr_bb)
            {
                for (uint32_t fi = 0u; fi < out_i; fi += 1u)
                {
                    if (fn->insts[fi].op == WF_IR_OP_BLOCKADDR)
                    {
                        const uint32_t tbb = wf_ir_aux_lo(fn->aux[fi].imm_u64);
                        if (tbb < nb)
                        {
                            fn->blocks[tbb].flags |= BUSTER_WF_BB_ADDR_TAKEN;
                        }
                    }
                }
            }

            fn->call_arg_count = b->call_arg_count;
            fn->call_arg_cap = b->call_arg_count == 0u ? 1u : b->call_arg_count;
            fn->switch_case_count = b->switch_case_count;
            fn->switch_case_cap = b->switch_case_count == 0u ? 1u : b->switch_case_count;
            if (b->switch_case_count != 0u)
            {
                memcpy(fn->switch_cases, b->switch_cases, (size_t)b->switch_case_count * sizeof(WfOptSwitchCase));
            }
            fn->ind_target_count = b->ind_target_count;
            fn->ind_target_cap = b->ind_target_count == 0u ? 1u : b->ind_target_count;
            if (b->ind_target_count != 0u)
            {
                memcpy(fn->ind_targets, b->ind_targets, (size_t)b->ind_target_count * sizeof(WfOptIndTarget));
            }
            fn->const_pool_count = b->const_pool_count;
            fn->const_pool_cap = b->const_pool_count == 0u ? 1u : b->const_pool_count;
            if (b->const_pool_count != 0u)
            {
                memcpy(fn->const_pool, b->const_pool, (size_t)b->const_pool_count * sizeof(WfOptConst128));
            }
            wf_opt_ssa_finish_sym(mod, fn, fn_idx, sym_id, ret_ty, fn_flags, param_tys, param_agg_sizes, param_count);
            if (all_forward)
            {
                fn->loop_count = 0u;
                fn->irreducible_scc_count = 0u;
                fn->call_site_count = b->call_site_count;
                fn->flags &= ~(BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_LEAF | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE |
                               BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
                fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
                if (b->call_site_count == 0u)
                {
                    fn->flags |= BUSTER_WF_IR_FN_LEAF;
                }
                if (b->has_ind_br)
                {
                    fn->flags |= BUSTER_WF_IR_FN_HAS_INDIRECT_BR;
                }
                if (b->has_addr_bb)
                {
                    fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
                }
                ok = true;
            }
            else
            {
                ok = wf_opt_analyze_cfg_scc_only(&b->scratch, fn, b->call_site_count, b->has_ind_br, b->has_addr_bb);
            }
        }
    }
    return ok;
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_ssa_flip_direct_phis_cold(
    const WfOptSsaBuilder* b, WfOptFunc* fn, const uint32_t* emit_ord, const uint32_t* old_to_new, uint32_t nb)
{
    if (b->direct_phi_bb_cnt <= 64u)
    {
        for (uint32_t i = 0u; i < b->direct_phi_bb_cnt; i += 1u)
        {
            const uint32_t obb = b->direct_phi_bbs[i];
            const uint32_t bb = old_to_new != NULL ? old_to_new[obb] : obb;
            const uint32_t pc = bb < nb ? fn->blocks[bb].phi_count : 0u;
            if (pc != 0u && fn->blocks[bb].pred_count == 2u)
            {
                const uint32_t po = fn->blocks[bb].pred_off;
                if (emit_ord[fn->preds[po]] > emit_ord[fn->preds[po + 1u]])
                {
                    const uint32_t base = fn->blocks[bb].inst_off;
                    for (uint32_t k = 0u; k < pc; k += 1u)
                    {
                        const uint32_t tmp = fn->insts[base + k].op0;
                        fn->insts[base + k].op0 = fn->insts[base + k].op1;
                        fn->insts[base + k].op1 = tmp;
                    }
                }
            }
        }
    }
    else
    {
        for (uint32_t bb = 0u; bb < nb; bb += 1u)
        {
            const uint32_t pc = fn->blocks[bb].phi_count;
            if (pc != 0u && fn->blocks[bb].pred_count == 2u)
            {
                const uint32_t po = fn->blocks[bb].pred_off;
                if (emit_ord[fn->preds[po]] > emit_ord[fn->preds[po + 1u]])
                {
                    const uint32_t base = fn->blocks[bb].inst_off;
                    for (uint32_t k = 0u; k < pc; k += 1u)
                    {
                        const uint32_t tmp = fn->insts[base + k].op0;
                        fn->insts[base + k].op0 = fn->insts[base + k].op1;
                        fn->insts[base + k].op1 = tmp;
                    }
                }
            }
        }
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_ssa_patch_blockaddr_cold(WfOptModule* mod, uint32_t sym, uint32_t first, WfOptFunc* fn,
                                                                      const uint32_t* old_to_new, uint32_t nd, uint32_t nb)
{
    if (old_to_new != NULL)
    {
        for (uint32_t i = first; i < mod->reloc_count; i += 1u)
        {
            WfOptGlobalReloc* const r = &mod->relocs[i];
            if (r->target_sym == BUSTER_WF_IR_SYM_NONE && wf_ir_aux_lo((uint64_t)r->addend) == sym)
            {
                const uint32_t bb = wf_ir_aux_hi((uint64_t)r->addend);
                if (bb < nb)
                {
                    r->addend = (int64_t)wf_ir_aux_pack(sym, old_to_new[bb]);
                }
            }
        }
    }
    for (uint32_t fi = 0u; fi < nd; fi += 1u)
    {
        if (fn->insts[fi].op == WF_IR_OP_BLOCKADDR)
        {
            uint32_t tbb = wf_ir_aux_lo(fn->aux[fi].imm_u64);
            if (tbb < nb)
            {
                if (old_to_new != NULL)
                {
                    tbb = old_to_new[tbb];
                    fn->aux[fi].imm_u64 = wf_ir_aux_pack(tbb, wf_ir_aux_hi(fn->aux[fi].imm_u64));
                }
                fn->blocks[tbb].flags |= BUSTER_WF_BB_ADDR_TAKEN;
            }
        }
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_copy_rare_tables_cold(
    const WfOptSsaBuilder* b, WfOptModule* mod, WfOptFunc* fn, uint32_t nd, bool zero_copy)
{
    bool ok = true;
    if (!zero_copy)
    {
        fn->insts = (WfOptInst*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)(nd + 4u) * sizeof(WfOptInst), 16u);
        fn->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)(nd + 4u) * sizeof(WfOptInstAux), 16u);
        if (fn->insts == NULL || fn->aux == NULL)
        {
            ok = false;
        }
        else if (nd != 0u)
        {
            memcpy(fn->insts, b->draft_inst, (size_t)nd * sizeof(WfOptInst));
            memcpy(fn->aux, b->draft_aux, (size_t)nd * sizeof(WfOptInstAux));
        }
    }
    if (ok && b->switch_case_count != 0u)
    {
        fn->switch_cases = (WfOptSwitchCase*)wf_opt_ir_arena_alloc(
            &mod->arena, (size_t)b->switch_case_count * sizeof(WfOptSwitchCase), 16u);
        if (fn->switch_cases == NULL)
        {
            ok = false;
        }
        else
        {
            memcpy(fn->switch_cases, b->switch_cases, (size_t)b->switch_case_count * sizeof(WfOptSwitchCase));
            fn->switch_case_count = b->switch_case_count;
            fn->switch_case_cap = b->switch_case_count;
        }
    }
    if (ok && b->ind_target_count != 0u)
    {
        fn->ind_targets = (WfOptIndTarget*)wf_opt_ir_arena_alloc(
            &mod->arena, (size_t)b->ind_target_count * sizeof(WfOptIndTarget), 16u);
        if (fn->ind_targets == NULL)
        {
            ok = false;
        }
        else
        {
            memcpy(fn->ind_targets, b->ind_targets, (size_t)b->ind_target_count * sizeof(WfOptIndTarget));
            fn->ind_target_count = b->ind_target_count;
            fn->ind_target_cap = b->ind_target_count;
        }
    }
    if (ok && b->const_pool_count != 0u)
    {
        fn->const_pool = (WfOptConst128*)wf_opt_ir_arena_alloc(
            &mod->arena, (size_t)b->const_pool_count * sizeof(WfOptConst128), 16u);
        if (fn->const_pool == NULL)
        {
            ok = false;
        }
        else
        {
            memcpy(fn->const_pool, b->const_pool, (size_t)b->const_pool_count * sizeof(WfOptConst128));
            fn->const_pool_count = b->const_pool_count;
            fn->const_pool_cap = b->const_pool_count;
        }
    }
    return ok;
}

// Whether a variable is one value in every block: it has one definition, which dominates its reads, and isn't another
// variable's value, which may be a home.
static inline uint32_t wf_opt_ssa_var_is_value(const WfOptSsaVar* v)
{
    const uint32_t in_entry = (uint32_t)(v->last_def_bb == 0u) & (uint32_t)((v->read_flags & 2u) == 0u);
    const uint32_t declared = (uint32_t)((v->read_flags & BUSTER_WF_SSA_VAR_DECLARED) != 0u);
    return (uint32_t)(v->def_count == 1u) & (in_entry | declared) & (uint32_t)((v->last_def_val & BUSTER_WF_IR_SSA_READ_TAG) == 0u);
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_opt_ssa_classify_nondedup_cold(
    const WfOptSsaBuilder* b, uint32_t nd, uint32_t nr, uint8_t* var_kind, uint32_t* var_home,
    uint32_t* var_val, uint32_t* read_to_final, uint8_t* scratch_home_tys, uint32_t* out_home_count,
    uint32_t* out_undef_needed)
{
    const WfOptSsaVar* const vars = b->vars;
    const uint32_t nv = b->var_count;
    uint32_t home_count = 0u;
    uint32_t undef_needed = 0u;
    for (uint32_t v = 0u; v < nv; v += 1u)
    {
        const WfOptSsaVar* const sv = &vars[v];
        const uint32_t active = (uint32_t)(sv->is_stack_homed == 0u) & (uint32_t)(sv->read_flags & 1u);
        const uint32_t is_undef = active & (uint32_t)(sv->def_count == 0u);
        const uint32_t is_value = active & wf_opt_ssa_var_is_value(sv);
        const uint32_t is_home = active & (uint32_t)((is_undef | is_value) == 0u);
        var_kind[v] = (uint8_t)(is_undef + is_value * 2u + is_home * 3u);
        var_home[v] = home_count;
        var_val[v] = is_value != 0u ? sv->last_def_val : (nd + home_count);
        scratch_home_tys[home_count] = sv->ir_ty;
        home_count += is_home;
        undef_needed += is_undef;
    }
    const uint32_t* const rvars = b->ssa_read_var;
    for (uint32_t r = 0u; r < nr; r += 1u)
    {
        read_to_final[r] = var_val[rvars[r]];
    }
    *out_home_count = home_count;
    *out_undef_needed = undef_needed;
}

// Finalizes a drafted function into mod->funcs[fn_idx] with one rule across blocks (#5601):
// a variable that is one value (wf_opt_ssa_var_is_value) stays plain SSA; every other cross-BB variable gets one home.
// Common path writes rows once in final form (zero draft copy, emission-order block permutation, zero Cytron/Tarjan on DAGs!).
static BUSTER_WF_OPT_SSA_HOT bool wf_opt_ssa_finalize(WfOptSsaBuilder* b, WfOptModule* mod, uint32_t sym_id, uint8_t ret_ty,
                                                       uint32_t ret_agg_size, uint32_t fn_flags, const uint8_t* param_tys,
                                                       const uint32_t* param_agg_sizes, uint32_t param_count, uint32_t* out_fn_idx)
{
    bool ok = false;
    wf_opt_ssa_flush_cur_bb(b);
    const uint32_t nb = b->block_count;
    const uint32_t nd = b->draft_count;
    const size_t scratch_mark = b->scratch.used;
    if (nb != 0u && mod->func_count < mod->func_cap && sym_id < mod->sym_count &&
        (BUSTER_LIKELY(mod->param_used + param_count <= mod->param_cap) || wf_opt_mod_grow_params_cold(mod, param_count)))
    {
        const uint32_t fn_idx = mod->func_count;
        WfOptFunc* const fn = &mod->funcs[fn_idx];
        memset(fn, 0, sizeof(*fn));
        fn->sym_id = sym_id;
        fn->ret_ty = ret_ty;
        fn->ret_agg_size = ret_agg_size;
        fn->flags = fn_flags;
        fn->param_off = mod->param_used;
        fn->param_count = param_count;
        fn->isa = mod->isa;

        const uint32_t tail0 = b->bb_tail[0];
        if (nb == 1u && tail0 != UINT32_MAX &&
            (b->draft_inst[tail0].op == WF_IR_OP_RET || b->draft_inst[tail0].op == WF_IR_OP_UNREACHABLE))
        {
            if (wf_opt_ssa_finalize_single_bb(b, mod, fn, fn_idx, sym_id, ret_ty, fn_flags,
                                              param_tys, param_agg_sizes, param_count))
            {
                mod->func_count += 1u;
                if (out_fn_idx != NULL)
                {
                    *out_fn_idx = fn_idx;
                }
                ok = true;
            }
        }
        else
        {
            // Step 0: Branchlessly classify Tier-1 cross-BB variables (0=none, 1=undef, 2=bb0 single-def, 3=home).
            // When b->dedup_reads is set (always in B1), fill read_to_final[sv->shared_ridx] directly here!
            const uint32_t nr = b->ssa_read_count;
            const uint32_t nv = b->var_count;
            const WfOptIrArena saved_scratch = b->scratch;
            const size_t fin_need =
                (size_t)nb * 68u + (size_t)nd * 5u + (size_t)nv * 20u + (size_t)(UINT64_C(32) << 10);
            bool used_fallback = false;
            if (BUSTER_UNLIKELY(b->fallback_scratch.base != NULL &&
                                (b->scratch.used >= b->scratch.cap || (b->scratch.cap - b->scratch.used) < fin_need)))
            {
                b->scratch = b->fallback_scratch;
                b->scratch.used = 0u;
                used_fallback = true;
            }
            const bool dedup_r = b->dedup_reads;
            uint32_t home_count = 0u;
            uint32_t undef_needed = 0u;
            uint8_t* var_kind = NULL;
            uint32_t* var_home = NULL;
            uint32_t* read_to_final = NULL;
            uint8_t* scratch_home_tys = NULL;
            bool prep_ok = true;
            if (nr != 0u)
            {
                const size_t n1 = (size_t)nv + 1u;
                const size_t n_u32 = (n1 * sizeof(uint32_t) + 63u) & ~(size_t)63u;
                const size_t r_u32 = (((size_t)nr + 1u) * sizeof(uint32_t) + 63u) & ~(size_t)63u;
                const size_t n_u8 = (n1 + 63u) & ~(size_t)63u;
                const size_t v_extra = dedup_r ? 0u : n_u32;
                uint8_t* const vbuf =
                    (uint8_t*)wf_opt_ir_arena_alloc(&b->scratch, n_u32 + r_u32 + v_extra + n_u8 * 2u, 64u);
                if (vbuf == NULL)
                {
                    prep_ok = false;
                }
                else
                {
                    var_home = (uint32_t*)vbuf;
                    read_to_final = (uint32_t*)(vbuf + n_u32);
                    uint32_t* const var_val = dedup_r ? NULL : (uint32_t*)(vbuf + n_u32 + r_u32);
                    var_kind = vbuf + n_u32 + r_u32 + v_extra;
                    scratch_home_tys = var_kind + n_u8;
                    if (BUSTER_LIKELY(dedup_r))
                    {
                        const WfOptSsaVar* const vars = b->vars;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                        for (uint32_t v = 0u; v < nv; v += 1u)
                        {
                            const WfOptSsaVar* const sv = &vars[v];
                            const uint32_t active =
                                (uint32_t)(sv->is_stack_homed == 0u) & (uint32_t)(sv->read_flags & 1u);
                            const uint32_t is_undef = active & (uint32_t)(sv->def_count == 0u);
                            const uint32_t is_value = active & wf_opt_ssa_var_is_value(sv);
                            const uint32_t is_home = active & (uint32_t)((is_undef | is_value) == 0u);
                            const uint32_t sd_val = sv->last_def_val;
                            const uint32_t h_val = nd + home_count;
                            const uint32_t sr = sv->shared_ridx;
                            uint32_t m_act = 0u - active;
                            uint32_t m_sd = 0u - is_value;
                            __asm__("" : "+r"(m_act), "+r"(m_sd));
                            const uint32_t r_slot = (sr & m_act) | (nr & ~m_act);
                            var_kind[v] = (uint8_t)(is_undef + is_value * 2u + is_home * 3u);
                            var_home[v] = home_count;
                            read_to_final[r_slot] = (sd_val & m_sd) | (h_val & ~m_sd);
                            scratch_home_tys[home_count] = sv->ir_ty;
                            home_count += is_home;
                            undef_needed += is_undef;
                        }
                    }
                    else
                    {
                        wf_opt_ssa_classify_nondedup_cold(b, nd, nr, var_kind, var_home, var_val, read_to_final,
                                                          scratch_home_tys, &home_count, &undef_needed);
                    }
                }
            }

            // Step 1: Check contiguous zero-copy layout & build old_to_new[] block permutation if needed.
            bool layout_contig = prep_ok && undef_needed == 0u && b->all_bb_contig &&
                                 b->emit_order_cnt == nb && b->emit_order[0] == 0u;
            const uint32_t* emit_ord = NULL;
            uint32_t* old_to_new = NULL;
            if (layout_contig)
            {
                if (b->all_contig_in_order)
                {
                    uint32_t exp_off = 0u;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                    for (uint32_t bb = 0u; bb < nb; bb += 1u)
                    {
                        const uint32_t cnt = b->bb_count[bb];
                        if (cnt == 0u || b->bb_head[bb] != exp_off)
                        {
                            layout_contig = false;
                            break;
                        }
                        exp_off += cnt;
                    }
                    layout_contig = layout_contig && (exp_off == nd);
                }
                else
                {
                    old_to_new = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
                    if (old_to_new == NULL)
                    {
                        prep_ok = false;
                        layout_contig = false;
                    }
                    else
                    {
                        emit_ord = b->emit_order;
                        uint32_t exp_off = 0u;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                        for (uint32_t nbb = 0u; nbb < nb; nbb += 1u)
                        {
                            const uint32_t obb = emit_ord[nbb];
                            const uint32_t cnt = obb < nb ? b->bb_count[obb] : 0u;
                            if (cnt == 0u || b->bb_head[obb] != exp_off)
                            {
                                layout_contig = false;
                                break;
                            }
                            old_to_new[obb] = nbb;
                            exp_off += cnt;
                        }
                        layout_contig = layout_contig && (exp_off == nd);
                    }
                }
            }

            // Step 2: Skip capture check entirely when no expression switched blocks un-frozen and no read escaped!
            uint32_t any_cap = 0u;
            uint32_t total_hw = home_count != 0u ? b->write_count : 0u;
            if (BUSTER_UNLIKELY(layout_contig && home_count != 0u &&
                                (b->has_expr_bb_switch || b->any_ssa_read_escaped)))
            {
                wf_opt_homes_check_any_cap_avx512(b, var_kind, &any_cap, &total_hw);
            }

            if (prep_ok && layout_contig && any_cap == 0u)
            {
                // FAST ZERO-COPY PATH (rows written once in final form, zero draft_to_final, zero scalar remap!).
                WfOptCfgBackInfo back;
                if (wf_opt_ssa_build_cfg_fast(b, mod, fn, emit_ord, old_to_new, &back))
                {
                    const bool zero_copy = (b->direct_active && mod == b->direct_mod);
                    fn->insts = b->draft_inst;
                    fn->aux = b->draft_aux;
                    fn->phi_args = (uint32_t*)wf_opt_empty_tbl;
                    fn->switch_cases = (WfOptSwitchCase*)wf_opt_empty_tbl;
                    fn->switch_case_cap = 1u;
                    fn->ind_targets = (WfOptIndTarget*)wf_opt_empty_tbl;
                    fn->ind_target_cap = 1u;
                    fn->const_pool = (WfOptConst128*)wf_opt_empty_tbl;
                    fn->const_pool_cap = 1u;
                    bool rare_ok = true;
                    if (BUSTER_UNLIKELY(!zero_copy ||
                                        (b->switch_case_count | b->ind_target_count | b->const_pool_count) != 0u))
                    {
                        rare_ok = wf_opt_ssa_copy_rare_tables_cold(b, mod, fn, nd, zero_copy);
                    }
                    else
                    {
                        mod->insts_used += nd;
                    }
                    if (BUSTER_UNLIKELY(!rare_ok))
                    {
                        // Allocation failed in rare tables.
                    }
                    else
                    {
                        if (BUSTER_UNLIKELY(zero_copy &&
                                            (b->switch_case_count | b->ind_target_count | b->const_pool_count) != 0u))
                        {
                            mod->insts_used += nd;
                        }
                        const size_t ca_sz = ((size_t)b->call_arg_count * sizeof(uint32_t) + 15u) & ~(size_t)15u;
                        const size_t ht_sz = ((size_t)home_count + 15u) & ~(size_t)15u;
                        const size_t hw_sz =
                            total_hw == 0u ? 0u : (size_t)(total_hw + 1u) * sizeof(WfOptHomeWrite);
                        const size_t comb_sz = ca_sz + ht_sz + hw_sz;
                        uint8_t* const abuf =
                            comb_sz == 0u ? (uint8_t*)wf_opt_empty_tbl
                                          : (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, comb_sz, 16u);
                        if (BUSTER_LIKELY(abuf != NULL))
                        {
                            fn->call_args = b->call_arg_count == 0u ? (uint32_t*)wf_opt_empty_tbl : (uint32_t*)abuf;
                            fn->home_tys = home_count == 0u ? (uint8_t*)wf_opt_empty_tbl : (abuf + ca_sz);
                            const size_t hw_mark =
                                total_hw == 0u ? mod->arena.used : (size_t)((abuf + ca_sz + ht_sz) - mod->arena.base);
                            fn->home_writes =
                                total_hw == 0u ? (WfOptHomeWrite*)wf_opt_empty_tbl : (WfOptHomeWrite*)(abuf + ca_sz + ht_sz);
                            fn->inst_count = nd;
                            fn->inst_cap = nd + 1u;
                            fn->phi_arg_count = 0u;
                            fn->phi_arg_cap = 1u;
                            fn->home_count = home_count;
                            fn->home_cap = home_count == 0u ? 1u : home_count;
                            fn->call_arg_count = b->call_arg_count;
                            fn->call_arg_cap = b->call_arg_count == 0u ? 1u : b->call_arg_count;

                            if (nr != 0u)
                            {
                                wf_opt_ssa_patch_reads_avx512(fn->insts, nd, read_to_final, nr, b->first_ssa_read_inst);
                                if (b->call_arg_count != 0u)
                                {
                                    wf_opt_ssa_patch_call_args_avx512(fn->call_args, b->call_args, b->call_arg_count,
                                                                      read_to_final, nr);
                                }
                            }
                            else if (b->call_arg_count != 0u)
                            {
                                memcpy(fn->call_args, b->call_args, (size_t)b->call_arg_count * sizeof(uint32_t));
                            }

                            // Re-order direct PHI2 operands if block permutation flipped the two predecessor ordinals.
                            if (BUSTER_UNLIKELY(emit_ord != NULL && b->total_direct_phis != 0u))
                            {
                                wf_opt_ssa_flip_direct_phis_cold(b, fn, emit_ord, old_to_new, nb);
                            }

                            uint32_t hw_pos = 0u;
                            if (home_count != 0u)
                            {
                                memcpy(fn->home_tys, scratch_home_tys, (size_t)home_count);
                                if (total_hw != 0u)
                                {
                                    if (BUSTER_LIKELY(b->writes_monotonic))
                                    {
                                        static const uint32_t zero_r2f = 0u;
                                        const uint32_t* const restrict r2f = read_to_final != NULL ? read_to_final : &zero_r2f;
                                        const uint32_t wc = b->write_count;
                                        const WfOptSsaWriteRec* const restrict wrs = b->writes;
                                        WfOptHomeWrite* const restrict dst_hw = fn->home_writes;
                                        WfOptBlock* const restrict blks = fn->blocks;
                                        uint32_t prev_nbb = UINT32_MAX;
                                        uint32_t prev_cnt = 0u;
                                        uint32_t prev_off = 0u;
                                        if (BUSTER_LIKELY(old_to_new != NULL))
                                        {
                                            const uint32_t* const restrict o2n = old_to_new;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                                            for (uint32_t wi = 0u; wi < wc; wi += 1u)
                                            {
                                                const uint32_t v = wrs[wi].var_id;
                                                const uint32_t is_home = (uint32_t)(var_kind[v] == 3u);
                                                const uint32_t h = var_home[v];
                                                const uint32_t raw_v = wrs[wi].val_inst;
                                                const uint32_t is_r =
                                                    (uint32_t)((raw_v & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG);
                                                uint32_t ridx = is_r ? (raw_v & ~BUSTER_WF_IR_SSA_READ_TAG) : 0u;
                                                __asm__("" : "+r"(ridx));
                                                uint32_t rval = r2f[ridx];
                                                __asm__("" : "+r"(rval));
                                                const uint32_t fval = is_r ? rval : raw_v;
                                                const uint32_t emit = is_home & (uint32_t)(fval != nd + h);
                                                const uint32_t nbb = o2n[wrs[wi].bb];
                                                uint32_t m_same = 0u - (uint32_t)(nbb == prev_nbb);
                                                __asm__("" : "+r"(m_same));
                                                const uint32_t cur_cnt = prev_cnt & m_same;
                                                const uint32_t new_cnt = cur_cnt + emit;
                                                uint32_t m_nz = 0u - (uint32_t)(cur_cnt != 0u);
                                                __asm__("" : "+r"(m_nz));
                                                const uint32_t new_off =
                                                    (prev_off & m_nz) | ((hw_pos & (0u - emit)) & ~m_nz);
                                                blks[nbb].hw_off = new_off;
                                                blks[nbb].hw_count = new_cnt;
                                                prev_nbb = nbb;
                                                prev_cnt = new_cnt;
                                                prev_off = new_off;
                                                dst_hw[hw_pos].home = h;
                                                dst_hw[hw_pos].val = fval;
                                                hw_pos += emit;
                                            }
                                        }
                                        else
                                        {
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                                            for (uint32_t wi = 0u; wi < wc; wi += 1u)
                                            {
                                                const uint32_t v = wrs[wi].var_id;
                                                const uint32_t is_home = (uint32_t)(var_kind[v] == 3u);
                                                const uint32_t h = var_home[v];
                                                const uint32_t raw_v = wrs[wi].val_inst;
                                                const uint32_t is_r =
                                                    (uint32_t)((raw_v & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG);
                                                uint32_t ridx = is_r ? (raw_v & ~BUSTER_WF_IR_SSA_READ_TAG) : 0u;
                                                __asm__("" : "+r"(ridx));
                                                uint32_t rval = r2f[ridx];
                                                __asm__("" : "+r"(rval));
                                                const uint32_t fval = is_r ? rval : raw_v;
                                                const uint32_t emit = is_home & (uint32_t)(fval != nd + h);
                                                const uint32_t nbb = wrs[wi].bb;
                                                uint32_t m_same = 0u - (uint32_t)(nbb == prev_nbb);
                                                __asm__("" : "+r"(m_same));
                                                const uint32_t cur_cnt = prev_cnt & m_same;
                                                const uint32_t new_cnt = cur_cnt + emit;
                                                uint32_t m_nz = 0u - (uint32_t)(cur_cnt != 0u);
                                                __asm__("" : "+r"(m_nz));
                                                const uint32_t new_off =
                                                    (prev_off & m_nz) | ((hw_pos & (0u - emit)) & ~m_nz);
                                                blks[nbb].hw_off = new_off;
                                                blks[nbb].hw_count = new_cnt;
                                                prev_nbb = nbb;
                                                prev_cnt = new_cnt;
                                                prev_off = new_off;
                                                dst_hw[hw_pos].home = h;
                                                dst_hw[hw_pos].val = fval;
                                                hw_pos += emit;
                                            }
                                        }
                                    }
                                    else
                                    {
                                        hw_pos = wf_opt_homes_emit_writes_nonmono_cold(
                                            b, fn, emit_ord, var_kind, var_home, read_to_final, nd);
                                    }
                                    if (hw_pos == 0u)
                                    {
                                        mod->arena.used = hw_mark;
                                        fn->home_writes = (WfOptHomeWrite*)wf_opt_empty_tbl;
                                    }
                                    else
                                    {
                                        mod->arena.used = (size_t)((uint8_t*)(fn->home_writes + hw_pos) - mod->arena.base);
                                    }
                                }
                            }
                            fn->home_write_count = hw_pos;
                            fn->home_write_cap = hw_pos == 0u ? 1u : hw_pos;

                            if (BUSTER_UNLIKELY(b->has_addr_bb))
                            {
                                wf_opt_ssa_patch_blockaddr_cold(mod, sym_id, b->first_label_reloc, fn, old_to_new, nd, nb);
                            }

                            wf_opt_ssa_finish_sym(mod, fn, fn_idx, sym_id, ret_ty, fn_flags, param_tys, param_agg_sizes,
                                                  param_count);

                            if (back.back_cnt == 0u)
                            {
                                wf_opt_cfg_set_fn_flags(fn, 0u, 0u, b->call_site_count, b->has_ind_br, b->has_addr_bb);
                                ok = true;
                            }
                            else if (BUSTER_LIKELY(back.iv_valid))
                            {
                                const bool structured_cfg = !b->has_goto && !b->has_addr_bb && !b->has_ind_br;
                                ok = wf_opt_analyze_cfg_disjoint_loops(&b->scratch, fn, back.iv_dst, back.iv_src,
                                                                       back.iv_single_hdr, back.iv_cnt, b->call_site_count,
                                                                       b->has_ind_br, b->has_addr_bb, structured_cfg);
                            }
                            else
                            {
                                ok = wf_opt_analyze_cfg_scc_range(&b->scratch, fn, back.min_back_dst, back.max_back_src,
                                                                  b->call_site_count, b->has_ind_br, b->has_addr_bb);
                            }
                        }
                    }
                }
            }
            else if (prep_ok)
            {
                ok = wf_opt_ssa_finalize_slow_cold(b, mod, fn, fn_idx, sym_id, ret_ty, fn_flags, param_tys,
                                                   param_agg_sizes, param_count, var_kind, var_home, home_count,
                                                   undef_needed);
            }

            if (ok)
            {
                for (WfOptHomeRequest* r = b->home_requests; r != NULL; r = r->next)
                {
                    if (r->var < b->var_count && var_kind != NULL && var_kind[r->var] == 3u)
                    {
                        *r->result = var_home[r->var];
                    }
                }
                BUSTER_WF_OPT_METRIC_ADD(home_count, fn->home_count);
                BUSTER_WF_OPT_METRIC_ADD(home_writes_emitted, fn->home_write_count);
                mod->func_count += 1u;
                if (out_fn_idx != NULL)
                {
                    *out_fn_idx = fn_idx;
                }
            }
            if (BUSTER_UNLIKELY(used_fallback))
            {
                b->fallback_scratch.high_water = b->scratch.high_water;
                b->scratch = saved_scratch;
            }
        }
    }
    BUSTER_WF_OPT_METRIC_MAX(ssa_scratch_peak_bytes, b->scratch.used);
    b->scratch.used = scratch_mark;
    return ok;
}

// ---------------------------------------------------------------------------
// 8. Neutral Canonical Binary Dump & Load (Version + Hardware CRC32C)
// ---------------------------------------------------------------------------

typedef struct WfOptBinHdr WfOptBinHdr;
struct WfOptBinHdr
{
    uint32_t magic0;
    uint32_t magic1;
    uint32_t version;
    uint32_t crc32c;
    uint32_t sym_count;
    uint32_t param_used;
    uint32_t str_used;
    uint32_t data_used;
    uint32_t reloc_count;
    uint32_t func_count;
    uint32_t reserved0;
    uint32_t reserved1;
};

typedef struct WfOptBinFuncHdr WfOptBinFuncHdr;
struct WfOptBinFuncHdr
{
    uint32_t sym_id;
    uint8_t ret_ty;
    uint8_t pad0[3];
    uint32_t ret_agg_size;
    uint32_t flags;
    uint32_t param_off;
    uint32_t param_count;
    uint32_t loop_count;
    uint32_t irreducible_scc_count;
    uint32_t call_site_count;
    uint32_t block_count;
    uint32_t inst_count;
    uint32_t pred_count;
    uint32_t succ_count;
    uint32_t phi_arg_count;
    uint32_t call_arg_count;
    uint32_t switch_case_count;
    uint32_t ind_target_count;
    uint32_t const_pool_count;
    uint32_t home_count;
    uint32_t home_write_count;
    uint64_t isa;
};

// All that a dump stores as it is in memory. A structure that changes here makes another format: raise the version with it. So does an
// operation or an x86-64 instruction whose number means another one than before; new ones at the end of their list need no new version.
_Static_assert(BUSTER_WF_IR_BIN_VERSION == 6u && sizeof(WfOptBinHdr) == 48u && sizeof(WfOptBinFuncHdr) == 88u && sizeof(WfOptSymbol) == 44u &&
                   sizeof(WfOptGlobalReloc) == 16u && sizeof(WfOptBlock) == 48u && sizeof(WfOptInst) == 16u && sizeof(WfOptInstAux) == 16u &&
                   sizeof(WfOptSwitchCase) == 16u && sizeof(WfOptIndTarget) == 8u && sizeof(WfOptConst128) == 16u && sizeof(WfOptHomeWrite) == 8u,
               "a structure of the binary IR has another size: raise BUSTER_WF_IR_BIN_VERSION");
_Static_assert(BUSTER_WF_IR_BIN_VERSION == 6u && BUSTER_WF_IR_FN_FENV == 1024u && BUSTER_WF_IR_SYM_NONE == UINT32_MAX && WF_IR_OP_SYSCALL == 69 && WF_IR_OP_X86_NUL == 94 &&
                   WF_X86_LAST_UN == 5 && WF_X86_LAST_BIN == 6 &&
                   WF_X86_LAST_SYS == 18 && WF_X86_FS0 == 19,
               "a number of the binary IR means something else: raise BUSTER_WF_IR_BIN_VERSION");

static uint32_t wf_opt_crc32c(const uint8_t* data, size_t len)
{
    uint64_t crc = UINT64_C(0xFFFFFFFF);
    size_t i = 0u;
    while (i + 8u <= len)
    {
        uint64_t w = 0u;
        memcpy(&w, data + i, 8u);
        crc = _mm_crc32_u64(crc, w);
        i += 8u;
    }
    while (i < len)
    {
        crc = (uint64_t)_mm_crc32_u8((uint32_t)crc, data[i]);
        i += 1u;
    }
    return (uint32_t)(crc ^ UINT64_C(0xFFFFFFFF));
}

static bool wf_opt_bin_write(uint8_t* dst, size_t cap, size_t* pos, const void* src, size_t n)
{
    bool ok = false;
    if (n <= cap && *pos <= cap - n)
    {
        if (n != 0u)
        {
            memcpy(dst + *pos, src, n);
        }
        *pos += n;
        ok = true;
    }
    return ok;
}

static bool wf_opt_bin_read(const uint8_t* src, size_t len, size_t* pos, void* dst, size_t n)
{
    bool ok = false;
    if (n <= len && *pos <= len - n)
    {
        if (n != 0u)
        {
            memcpy(dst, src + *pos, n);
        }
        *pos += n;
        ok = true;
    }
    return ok;
}

// Neutral canonical binary dump (B1 -> B2 AoS/SoA standalone tool handoff).
static bool wf_opt_dump_bin(const WfOptModule* mod, uint8_t* out_buf, size_t out_cap, size_t* out_len)
{
    bool ok = false;
    size_t pos = 0u;
    WfOptBinHdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic0 = BUSTER_WF_IR_BIN_MAGIC0;
    hdr.magic1 = BUSTER_WF_IR_BIN_MAGIC1;
    hdr.version = BUSTER_WF_IR_BIN_VERSION;
    hdr.sym_count = mod->sym_count;
    hdr.param_used = mod->param_used;
    hdr.str_used = mod->str_used;
    hdr.data_used = mod->data_used;
    hdr.reloc_count = mod->reloc_count;
    hdr.func_count = mod->func_count;

    if (!mod->globals_in_object &&
        wf_opt_bin_write(out_buf, out_cap, &pos, &hdr, sizeof(hdr)) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->syms, (size_t)mod->sym_count * sizeof(WfOptSymbol)) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->param_tys, (size_t)mod->param_used) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->param_agg_sizes, (size_t)mod->param_used * sizeof(uint32_t)) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->str_pool, (size_t)mod->str_used) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->data_pool, (size_t)mod->data_used) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->relocs, (size_t)mod->reloc_count * sizeof(WfOptGlobalReloc)))
    {
        ok = true;
        for (uint32_t fi = 0u; fi < mod->func_count && ok; fi += 1u)
        {
            const WfOptFunc* const fn = &mod->funcs[fi];
            WfOptBinFuncHdr fh;
            memset(&fh, 0, sizeof(fh));
            fh.sym_id = fn->sym_id;
            fh.ret_ty = fn->ret_ty;
            fh.ret_agg_size = fn->ret_agg_size;
            fh.flags = fn->flags;
            fh.param_off = fn->param_off;
            fh.param_count = fn->param_count;
            fh.loop_count = fn->loop_count;
            fh.irreducible_scc_count = fn->irreducible_scc_count;
            fh.call_site_count = fn->call_site_count;
            fh.block_count = fn->block_count;
            fh.inst_count = fn->inst_count;
            fh.pred_count = fn->pred_count;
            fh.succ_count = fn->succ_count;
            fh.phi_arg_count = fn->phi_arg_count;
            fh.call_arg_count = fn->call_arg_count;
            fh.switch_case_count = fn->switch_case_count;
            fh.ind_target_count = fn->ind_target_count;
            fh.const_pool_count = fn->const_pool_count;
            fh.home_count = fn->home_count;
            fh.home_write_count = fn->home_write_count;
            fh.isa = fn->isa;
            ok = wf_opt_bin_write(out_buf, out_cap, &pos, &fh, sizeof(fh)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->blocks, (size_t)fn->block_count * sizeof(WfOptBlock)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->insts, (size_t)fn->inst_count * sizeof(WfOptInst)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->aux, (size_t)fn->inst_count * sizeof(WfOptInstAux)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->preds, (size_t)fn->pred_count * sizeof(uint32_t)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->succs, (size_t)fn->succ_count * sizeof(uint32_t)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->phi_args, (size_t)fn->phi_arg_count * sizeof(uint32_t)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->call_args, (size_t)fn->call_arg_count * sizeof(uint32_t)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->switch_cases,
                                  (size_t)fn->switch_case_count * sizeof(WfOptSwitchCase)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->ind_targets,
                                  (size_t)fn->ind_target_count * sizeof(WfOptIndTarget)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->const_pool,
                                  (size_t)fn->const_pool_count * sizeof(WfOptConst128)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->home_tys, (size_t)fn->home_count) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->home_writes,
                                  (size_t)fn->home_write_count * sizeof(WfOptHomeWrite));
        }
        if (ok)
        {
            hdr.crc32c = wf_opt_crc32c(out_buf + sizeof(hdr), pos - sizeof(hdr));
            memcpy(out_buf, &hdr, sizeof(hdr));
            if (out_len != NULL)
            {
                *out_len = pos;
            }
        }
    }
    return ok;
}

// Reads a dump into MOD, or says in ERR why it can't.
static bool wf_opt_load_bin(const uint8_t* buf, size_t len, WfOptModule* mod, char* err, size_t err_cap)
{
    bool ok = false;
    size_t pos = 0u;
    WfOptBinHdr hdr;
    if (!wf_opt_bin_read(buf, len, &pos, &hdr, sizeof(hdr)) || hdr.magic0 != BUSTER_WF_IR_BIN_MAGIC0 || hdr.magic1 != BUSTER_WF_IR_BIN_MAGIC1)
    {
        snprintf(err, err_cap, "it is no dump of the binary IR");
    }
    // Before anything else: another version may have its checksum over another place.
    else if (hdr.version != BUSTER_WF_IR_BIN_VERSION)
    {
        snprintf(err, err_cap, "it has version %u of the binary IR, and only version %u can be read: make the dump again (wf_opt_b1_test --dump-bin)",
                 hdr.version, BUSTER_WF_IR_BIN_VERSION);
    }
    else if (hdr.crc32c != wf_opt_crc32c(buf + sizeof(hdr), len - sizeof(hdr)))
    {
        snprintf(err, err_cap, "its checksum is wrong");
    }
    else if (!wf_opt_mod_reset(mod) || hdr.sym_count > mod->sym_cap || hdr.param_used > mod->param_cap || hdr.str_used > mod->str_cap ||
             hdr.data_used > mod->data_cap || hdr.reloc_count > mod->reloc_cap || hdr.func_count > mod->func_cap)
    {
        snprintf(err, err_cap, "the module has no room for it");
    }
    else
    {
        mod->sym_count = hdr.sym_count;
        mod->param_used = hdr.param_used;
        mod->str_used = hdr.str_used;
        mod->data_used = hdr.data_used;
        mod->reloc_count = hdr.reloc_count;
        mod->func_count = hdr.func_count;
        ok = wf_opt_bin_read(buf, len, &pos, mod->syms, (size_t)hdr.sym_count * sizeof(WfOptSymbol)) &&
             wf_opt_bin_read(buf, len, &pos, mod->param_tys, (size_t)hdr.param_used) &&
             wf_opt_bin_read(buf, len, &pos, mod->param_agg_sizes, (size_t)hdr.param_used * sizeof(uint32_t)) &&
             wf_opt_bin_read(buf, len, &pos, mod->str_pool, (size_t)hdr.str_used) &&
             wf_opt_bin_read(buf, len, &pos, mod->data_pool, (size_t)hdr.data_used) &&
             wf_opt_bin_read(buf, len, &pos, mod->relocs, (size_t)hdr.reloc_count * sizeof(WfOptGlobalReloc));
        for (uint32_t fi = 0u; fi < hdr.func_count && ok; fi += 1u)
        {
            WfOptBinFuncHdr fh;
            WfOptFunc* const fn = &mod->funcs[fi];
            memset(fn, 0, sizeof(*fn));
            ok = wf_opt_bin_read(buf, len, &pos, &fh, sizeof(fh));
            if (ok)
            {
                fn->sym_id = fh.sym_id;
                fn->ret_ty = fh.ret_ty;
                fn->ret_agg_size = fh.ret_agg_size;
                fn->flags = fh.flags;
                fn->param_off = fh.param_off;
                fn->param_count = fh.param_count;
                fn->loop_count = fh.loop_count;
                fn->irreducible_scc_count = fh.irreducible_scc_count;
                fn->call_site_count = fh.call_site_count;
                fn->isa = fh.isa;
                fn->block_count = fh.block_count;
                fn->block_cap = fh.block_count == 0u ? 1u : fh.block_count;
                fn->inst_count = fh.inst_count;
                fn->inst_cap = fh.inst_count == 0u ? 1u : fh.inst_count;
                fn->pred_count = fh.pred_count;
                fn->pred_cap = fh.pred_count == 0u ? 1u : fh.pred_count;
                fn->succ_count = fh.succ_count;
                fn->succ_cap = fh.succ_count == 0u ? 1u : fh.succ_count;
                fn->phi_arg_count = fh.phi_arg_count;
                fn->phi_arg_cap = fh.phi_arg_count == 0u ? 1u : fh.phi_arg_count;
                fn->call_arg_count = fh.call_arg_count;
                fn->call_arg_cap = fh.call_arg_count == 0u ? 1u : fh.call_arg_count;
                fn->switch_case_count = fh.switch_case_count;
                fn->switch_case_cap = fh.switch_case_count == 0u ? 1u : fh.switch_case_count;
                fn->ind_target_count = fh.ind_target_count;
                fn->ind_target_cap = fh.ind_target_count == 0u ? 1u : fh.ind_target_count;
                fn->const_pool_count = fh.const_pool_count;
                fn->const_pool_cap = fh.const_pool_count == 0u ? 1u : fh.const_pool_count;
                fn->home_count = fh.home_count;
                fn->home_cap = fh.home_count == 0u ? 1u : fh.home_count;
                fn->home_write_count = fh.home_write_count;
                fn->home_write_cap = fh.home_write_count == 0u ? 1u : fh.home_write_count;

                fn->blocks = (WfOptBlock*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->block_cap * sizeof(WfOptBlock), 64u);
                const uint32_t inst_adv = (fn->inst_cap + 3u) & ~3u;
                if (mod->insts_buf != NULL && mod->aux_buf != NULL && mod->insts_used + inst_adv <= mod->insts_cap)
                {
                    fn->insts = mod->insts_buf + mod->insts_used;
                    fn->aux = mod->aux_buf + mod->insts_used;
                    mod->insts_used += inst_adv;
                }
                else
                {
                    fn->insts = (WfOptInst*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->inst_cap * sizeof(WfOptInst), 64u);
                    fn->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->inst_cap * sizeof(WfOptInstAux), 64u);
                }
                fn->preds = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->pred_cap * sizeof(uint32_t), 64u);
                fn->succs = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->succ_cap * sizeof(uint32_t), 64u);
                fn->phi_args = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->phi_arg_cap * sizeof(uint32_t), 64u);
                fn->call_args = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->call_arg_cap * sizeof(uint32_t), 64u);
                fn->switch_cases = (WfOptSwitchCase*)wf_opt_ir_arena_alloc(
                    &mod->arena, (size_t)fn->switch_case_cap * sizeof(WfOptSwitchCase), 64u);
                fn->ind_targets = (WfOptIndTarget*)wf_opt_ir_arena_alloc(
                    &mod->arena, (size_t)fn->ind_target_cap * sizeof(WfOptIndTarget), 64u);
                fn->const_pool = (WfOptConst128*)wf_opt_ir_arena_alloc(
                    &mod->arena, (size_t)fn->const_pool_cap * sizeof(WfOptConst128), 64u);
                fn->home_tys = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->home_cap, 64u);
                fn->home_writes = (WfOptHomeWrite*)wf_opt_ir_arena_alloc(
                    &mod->arena, (size_t)fn->home_write_cap * sizeof(WfOptHomeWrite), 64u);

                ok = fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL && fn->preds != NULL &&
                     fn->succs != NULL && fn->phi_args != NULL && fn->call_args != NULL &&
                     fn->switch_cases != NULL && fn->ind_targets != NULL && fn->const_pool != NULL &&
                     fn->home_tys != NULL && fn->home_writes != NULL &&
                     wf_opt_bin_read(buf, len, &pos, fn->blocks, (size_t)fh.block_count * sizeof(WfOptBlock)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->insts, (size_t)fh.inst_count * sizeof(WfOptInst)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->aux, (size_t)fh.inst_count * sizeof(WfOptInstAux)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->preds, (size_t)fh.pred_count * sizeof(uint32_t)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->succs, (size_t)fh.succ_count * sizeof(uint32_t)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->phi_args, (size_t)fh.phi_arg_count * sizeof(uint32_t)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->call_args, (size_t)fh.call_arg_count * sizeof(uint32_t)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->switch_cases,
                                     (size_t)fh.switch_case_count * sizeof(WfOptSwitchCase)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->ind_targets,
                                     (size_t)fh.ind_target_count * sizeof(WfOptIndTarget)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->const_pool,
                                     (size_t)fh.const_pool_count * sizeof(WfOptConst128)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->home_tys, (size_t)fh.home_count) &&
                     wf_opt_bin_read(buf, len, &pos, fn->home_writes,
                                     (size_t)fh.home_write_count * sizeof(WfOptHomeWrite));
            }
        }
        ok = ok && (pos == len);
        if (!ok)
        {
            snprintf(err, err_cap, "its functions don't fit the module's memory or the dump's length");
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 11. Cold Homes-to-SSA Materializer (for loop analyzers T1/T3 that read classic SSA PHIs)
// ---------------------------------------------------------------------------

static inline uint32_t wf_hts_remap_val(uint32_t v, uint32_t src_ni, uint32_t src_nh, const uint32_t* old_to_new,
                                        const uint32_t* cur_val)
{
    uint32_t out = v;
    if (v < src_ni)
    {
        out = old_to_new[v];
    }
    else if (v < src_ni + src_nh)
    {
        out = cur_val[v - src_ni];
    }
    return out;
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_hts_note_read(uint32_t h, uint32_t entry, bool reach, uint32_t* rd_cnt,
                                                       const uint32_t* rd_off, uint32_t* rd_bb, uint8_t* need_undef)
{
    if (reach)
    {
        if (rd_bb != NULL)
        {
            rd_bb[rd_off[h] + rd_cnt[h]] = entry;
        }
        rd_cnt[h] += 1u;
    }
    else
    {
        need_undef[h] = 1u;
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_hts_scan_inst_reads(const WfOptFunc* src, uint32_t b, uint32_t i,
                                                             uint32_t src_ni, uint32_t src_nh, const uint32_t* rpo_num,
                                                             uint32_t* rd_cnt, const uint32_t* rd_off, uint32_t* rd_bb,
                                                             uint8_t* need_undef)
{
    const WfOptInst* const ins = &src->insts[i];
    const uint8_t op = ins->op;
    const uint32_t nvals = src_ni + src_nh;
    const bool reach_b = rpo_num[b] != UINT32_MAX;
    if (op == WF_IR_OP_PHI2 || op == WF_IR_OP_PHI)
    {
        const WfOptBlock* const blk = &src->blocks[b];
        const uint32_t cnt = op == WF_IR_OP_PHI2 ? 2u : wf_ir_aux_hi(src->aux[i].imm_u64);
        const uint32_t off = op == WF_IR_OP_PHI ? wf_ir_aux_lo(src->aux[i].imm_u64) : 0u;
        for (uint32_t k = 0u; k < cnt; k += 1u)
        {
            const uint32_t v = op == WF_IR_OP_PHI2 ? (k == 0u ? ins->op0 : ins->op1) : src->phi_args[off + k];
            if (v >= src_ni && v < nvals)
            {
                const uint32_t pr = src->preds[blk->pred_off + k];
                const bool reach_p = reach_b && pr < src->block_count && rpo_num[pr] != UINT32_MAX;
                wf_hts_note_read(v - src_ni, pr | UINT32_C(0x80000000), reach_p, rd_cnt, rd_off, rd_bb, need_undef);
            }
        }
    }
    else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_SYSCALL)
    {
        if (op == WF_IR_OP_CALL_IND && ins->op0 >= src_ni && ins->op0 < nvals)
        {
            wf_hts_note_read(ins->op0 - src_ni, b, reach_b, rd_cnt, rd_off, rd_bb, need_undef);
        }
        const uint32_t off = wf_ir_aux_lo(src->aux[i].imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(src->aux[i].imm_u64);
        for (uint32_t k = 0u; k < cnt; k += 1u)
        {
            const uint32_t v = src->call_args[off + k];
            if (v >= src_ni && v < nvals)
            {
                wf_hts_note_read(v - src_ni, b, reach_b, rd_cnt, rd_off, rd_bb, need_undef);
            }
        }
    }
    else
    {
        const uint32_t fixed = op < WF_IR_OP_COUNT ? (uint32_t)wf_ir_op_operand_count_tbl[op] : 0u;
        const uint32_t n = (op == WF_IR_OP_RET || op == WF_IR_OP_ALLOCA) ? 1u : fixed;
        const uint32_t ops[3] = { ins->op0, ins->op1, ins->op2 };
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            const uint32_t v = ops[k];
            if (v >= src_ni && v < nvals)
            {
                wf_hts_note_read(v - src_ni, b, reach_b, rd_cnt, rd_off, rd_bb, need_undef);
            }
        }
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ void wf_hts_remap_inst(WfOptFunc* dst, uint32_t di, uint32_t src_ni, uint32_t src_nh,
                                                        const uint32_t* old_to_new, const uint32_t* cur_val)
{
    WfOptInst* const ins = &dst->insts[di];
    const uint8_t op = ins->op;
    if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_SYSCALL)
    {
        if (op == WF_IR_OP_CALL_IND)
        {
            ins->op0 = wf_hts_remap_val(ins->op0, src_ni, src_nh, old_to_new, cur_val);
        }
        const uint32_t off = wf_ir_aux_lo(dst->aux[di].imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(dst->aux[di].imm_u64);
        for (uint32_t k = 0u; k < cnt; k += 1u)
        {
            dst->call_args[off + k] = wf_hts_remap_val(dst->call_args[off + k], src_ni, src_nh, old_to_new, cur_val);
        }
    }
    else if (op != WF_IR_OP_PHI && op != WF_IR_OP_PHI2)
    {
        const uint32_t fixed = op < WF_IR_OP_COUNT ? (uint32_t)wf_ir_op_operand_count_tbl[op] : 0u;
        const uint32_t n = (op == WF_IR_OP_RET || op == WF_IR_OP_ALLOCA) ? 1u : fixed;
        if (n >= 1u)
        {
            ins->op0 = wf_hts_remap_val(ins->op0, src_ni, src_nh, old_to_new, cur_val);
        }
        if (n >= 2u)
        {
            ins->op1 = wf_hts_remap_val(ins->op1, src_ni, src_nh, old_to_new, cur_val);
        }
        if (n >= 3u)
        {
            ins->op2 = wf_hts_remap_val(ins->op2, src_ni, src_nh, old_to_new, cur_val);
        }
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_hts_sparse_idf_pass(
    const WfOptFunc* src, const WfOptDomTree* dt, const uint32_t* df_off, const uint32_t* df_buf,
    const uint32_t* rd_off, const uint32_t* rd_bb, const uint32_t* wr_off, const uint32_t* wr_bb,
    uint32_t* wl, uint32_t* kill_mark, uint32_t* live_in_mark, uint32_t* def_mark, uint32_t* phi_mark,
    uint32_t* new_phi_cnt, const uint32_t* bb_np_off, uint32_t* np_home, uint8_t* need_undef, uint32_t stamp_base)
{
    const uint32_t nb = src->block_count;
    const uint32_t nh = src->home_count;
    const bool fill = np_home != NULL;
    uint32_t total_new_phis = 0u;
    for (uint32_t h = 0u; h < nh; h += 1u)
    {
        const uint32_t st = stamp_base + h + 1u;
        for (uint32_t wi = wr_off[h]; wi < wr_off[h + 1u]; wi += 1u)
        {
            kill_mark[wr_bb[wi]] = st;
        }
        uint32_t top = 0u;
        for (uint32_t ri = rd_off[h]; ri < rd_off[h + 1u]; ri += 1u)
        {
            const uint32_t raw = rd_bb[ri];
            const uint32_t b = raw & UINT32_C(0x7FFFFFFF);
            const bool live_out_only = (raw >> 31) != 0u;
            if ((!live_out_only || kill_mark[b] != st) && live_in_mark[b] != st)
            {
                live_in_mark[b] = st;
                wl[top] = b;
                top += 1u;
            }
        }
        while (top > 0u)
        {
            top -= 1u;
            const uint32_t u = wl[top];
            const WfOptBlock* const ublk = &src->blocks[u];
            for (uint32_t pk = 0u; pk < ublk->pred_count; pk += 1u)
            {
                const uint32_t p = src->preds[ublk->pred_off + pk];
                if (p < nb && dt->rpo_num[p] != UINT32_MAX && kill_mark[p] != st && live_in_mark[p] != st)
                {
                    live_in_mark[p] = st;
                    wl[top] = p;
                    top += 1u;
                }
            }
        }
        if (live_in_mark[0] == st)
        {
            need_undef[h] = 1u;
        }
        for (uint32_t wi = wr_off[h]; wi < wr_off[h + 1u]; wi += 1u)
        {
            const uint32_t b = wr_bb[wi];
            if (def_mark[b] != st)
            {
                def_mark[b] = st;
                wl[top] = b;
                top += 1u;
            }
        }
        while (top > 0u)
        {
            top -= 1u;
            const uint32_t wbb = wl[top];
            if (fill)
            {
                BUSTER_WF_OPT_METRIC_ADD(idf_worklist_pops, 1u);
            }
            for (uint32_t di = df_off[wbb]; di < df_off[wbb + 1u]; di += 1u)
            {
                const uint32_t y = df_buf[di];
                if (fill)
                {
                    BUSTER_WF_OPT_METRIC_ADD(idf_df_edges_scanned, 1u);
                }
                if (phi_mark[y] != st && live_in_mark[y] == st)
                {
                    phi_mark[y] = st;
                    if (fill)
                    {
                        np_home[bb_np_off[y] + new_phi_cnt[y]] = h;
                        const WfOptBlock* const yblk = &src->blocks[y];
                        BUSTER_WF_OPT_METRIC_ADD(phi_count, 1u);
                        BUSTER_WF_OPT_METRIC_ADD(phi_args_total, yblk->pred_count);
                        for (uint32_t pk = 0u; pk < yblk->pred_count; pk += 1u)
                        {
                            if (dt->rpo_num[src->preds[yblk->pred_off + pk]] == UINT32_MAX)
                            {
                                need_undef[h] = 1u;
                            }
                        }
                    }
                    new_phi_cnt[y] += 1u;
                    total_new_phis += 1u;
                    if (def_mark[y] != st)
                    {
                        def_mark[y] = st;
                        wl[top] = y;
                        top += 1u;
                    }
                }
            }
        }
    }
    return total_new_phis;
}

// Convert a Homes-IR function into pruned classic SSA (zero homes, zero home_writes) into *dst using arena.
static BUSTER_WF_OPT_SSA_COLD_OZ __attribute__((unused)) bool wf_opt_homes_to_ssa(WfOptIrArena* arena,
                                                                                  const WfOptFunc* src, WfOptFunc* dst)
{
    bool ok = false;
    if (src->home_count == 0u || src->block_count == 0u)
    {
        *dst = *src;
        ok = true;
    }
    else
    {
        const uint32_t nb = src->block_count;
        const uint32_t src_ni = src->inst_count;
        const uint32_t nh = src->home_count;
        WfOptDomTree dt;
        if (wf_opt_compute_doms(arena, src, &dt))
        {
            // 1. Dominance frontiers (deduplicated CSR over reachable blocks).
            uint32_t* const df_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
            uint32_t* const df_off = (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)nb + 1u) * sizeof(uint32_t), 64u);
            uint32_t* const df_stamp = (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
            uint32_t* const rd_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nh * sizeof(uint32_t), 64u);
            uint32_t* const rd_off = (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)nh + 1u) * sizeof(uint32_t), 64u);
            uint32_t* const wr_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nh * sizeof(uint32_t), 64u);
            uint32_t* const wr_off = (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)nh + 1u) * sizeof(uint32_t), 64u);
            uint8_t* const need_undef = (uint8_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nh, 64u);
            if (df_cnt != NULL && df_off != NULL && df_stamp != NULL && rd_cnt != NULL && rd_off != NULL &&
                wr_cnt != NULL && wr_off != NULL && need_undef != NULL)
            {
                for (uint32_t b = 0u; b < nb; b += 1u)
                {
                    if (dt.rpo_num[b] != UINT32_MAX && src->blocks[b].pred_count >= 2u)
                    {
                        const WfOptBlock* const blk = &src->blocks[b];
                        const uint32_t st = b + 1u;
                        for (uint32_t k = 0u; k < blk->pred_count; k += 1u)
                        {
                            const uint32_t p = src->preds[blk->pred_off + k];
                            if (p < nb && dt.rpo_num[p] != UINT32_MAX)
                            {
                                uint32_t r = p;
                                for (uint32_t step = 0u; r < nb && r != dt.idom[b] && step < nb; step += 1u)
                                {
                                    BUSTER_WF_OPT_METRIC_ADD(df_walk_steps, 1u);
                                    if (df_stamp[r] != st)
                                    {
                                        df_stamp[r] = st;
                                        df_cnt[r] += 1u;
                                    }
                                    r = dt.idom[r];
                                }
                            }
                        }
                    }
                }
                uint32_t total_df = 0u;
                for (uint32_t b = 0u; b < nb; b += 1u)
                {
                    df_off[b] = total_df;
                    total_df += df_cnt[b];
                    df_cnt[b] = 0u;
                }
                df_off[nb] = total_df;
                BUSTER_WF_OPT_METRIC_ADD(df_edges_emitted, total_df);

                // 2. Sparse per-home reader and writer CSRs (strictly O(nb + insts + hw), zero nb * nh matrix).
                uint32_t max_blk_hw = 0u;
                for (uint32_t b = 0u; b < nb; b += 1u)
                {
                    const WfOptBlock* const blk = &src->blocks[b];
                    const bool reach_b = dt.rpo_num[b] != UINT32_MAX;
                    if (blk->hw_count > max_blk_hw)
                    {
                        max_blk_hw = blk->hw_count;
                    }
                    for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
                    {
                        wf_hts_scan_inst_reads(src, b, i, src_ni, nh, dt.rpo_num, rd_cnt, NULL, NULL, need_undef);
                    }
                    for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
                    {
                        const WfOptHomeWrite hw = src->home_writes[blk->hw_off + k];
                        if (reach_b)
                        {
                            wr_cnt[hw.home] += 1u;
                        }
                        if (hw.val >= src_ni && hw.val < src_ni + nh)
                        {
                            wf_hts_note_read(hw.val - src_ni, b, reach_b, rd_cnt, NULL, NULL, need_undef);
                        }
                    }
                }
                uint32_t total_rd = 0u;
                uint32_t total_wr = 0u;
                for (uint32_t h = 0u; h < nh; h += 1u)
                {
                    rd_off[h] = total_rd;
                    total_rd += rd_cnt[h];
                    rd_cnt[h] = 0u;
                    wr_off[h] = total_wr;
                    total_wr += wr_cnt[h];
                    wr_cnt[h] = 0u;
                }
                rd_off[nh] = total_rd;
                wr_off[nh] = total_wr;

                uint32_t* const df_buf =
                    (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)total_df + 1u) * sizeof(uint32_t), 64u);
                uint32_t* const rd_bb =
                    (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)total_rd + 1u) * sizeof(uint32_t), 64u);
                uint32_t* const wr_bb =
                    (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)total_wr + 1u) * sizeof(uint32_t), 64u);
                uint32_t* const wl = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
                uint32_t* const kill_mark =
                    (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
                uint32_t* const live_in_mark =
                    (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
                uint32_t* const def_mark = (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
                uint32_t* const phi_mark = (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
                uint32_t* const new_phi_cnt =
                    (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
                if (df_buf != NULL && rd_bb != NULL && wr_bb != NULL && wl != NULL && kill_mark != NULL &&
                    live_in_mark != NULL && def_mark != NULL && phi_mark != NULL && new_phi_cnt != NULL)
                {
                    memset(df_stamp, 0, (size_t)nb * sizeof(uint32_t));
                    for (uint32_t b = 0u; b < nb; b += 1u)
                    {
                        if (dt.rpo_num[b] != UINT32_MAX && src->blocks[b].pred_count >= 2u)
                        {
                            const WfOptBlock* const blk = &src->blocks[b];
                            const uint32_t st = b + 1u;
                            for (uint32_t k = 0u; k < blk->pred_count; k += 1u)
                            {
                                const uint32_t p = src->preds[blk->pred_off + k];
                                if (p < nb && dt.rpo_num[p] != UINT32_MAX)
                                {
                                    uint32_t r = p;
                                    for (uint32_t step = 0u; r < nb && r != dt.idom[b] && step < nb; step += 1u)
                                    {
                                        if (df_stamp[r] != st)
                                        {
                                            df_stamp[r] = st;
                                            df_buf[df_off[r] + df_cnt[r]] = b;
                                            df_cnt[r] += 1u;
                                        }
                                        r = dt.idom[r];
                                    }
                                }
                            }
                        }
                    }
                    for (uint32_t b = 0u; b < nb; b += 1u)
                    {
                        const WfOptBlock* const blk = &src->blocks[b];
                        const bool reach_b = dt.rpo_num[b] != UINT32_MAX;
                        for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
                        {
                            wf_hts_scan_inst_reads(src, b, i, src_ni, nh, dt.rpo_num, rd_cnt, rd_off, rd_bb, need_undef);
                        }
                        for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
                        {
                            const WfOptHomeWrite hw = src->home_writes[blk->hw_off + k];
                            if (reach_b)
                            {
                                wr_bb[wr_off[hw.home] + wr_cnt[hw.home]] = b;
                                wr_cnt[hw.home] += 1u;
                            }
                            if (hw.val >= src_ni && hw.val < src_ni + nh)
                            {
                                wf_hts_note_read(hw.val - src_ni, b, reach_b, rd_cnt, rd_off, rd_bb, need_undef);
                            }
                        }
                    }

                    // 3. Sparse per-home backward liveness + pruned IDF PHI placement (2 passes, exact allocation).
                    const uint32_t total_new_phis = wf_hts_sparse_idf_pass(
                        src, &dt, df_off, df_buf, rd_off, rd_bb, wr_off, wr_bb, wl, kill_mark, live_in_mark,
                        def_mark, phi_mark, new_phi_cnt, NULL, NULL, need_undef, 0u);
                    uint32_t* const bb_np_off =
                        (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)nb + 1u) * sizeof(uint32_t), 64u);
                    uint32_t* const np_home =
                        (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)total_new_phis + 1u) * sizeof(uint32_t), 64u);
                    uint32_t* const np_iid =
                        (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)total_new_phis + 1u) * sizeof(uint32_t), 64u);
                    if (bb_np_off != NULL && np_home != NULL && np_iid != NULL)
                    {
                        uint32_t npos = 0u;
                        for (uint32_t b = 0u; b < nb; b += 1u)
                        {
                            bb_np_off[b] = npos;
                            npos += new_phi_cnt[b];
                            new_phi_cnt[b] = 0u;
                        }
                        bb_np_off[nb] = npos;
                        (void)wf_hts_sparse_idf_pass(src, &dt, df_off, df_buf, rd_off, rd_bb, wr_off, wr_bb, wl,
                                                     kill_mark, live_in_mark, def_mark, phi_mark, new_phi_cnt,
                                                     bb_np_off, np_home, need_undef, nh);

                        // 4. Layout new instructions, entry UNDEFs, and PHI arg buffer.
                        uint32_t undef_cnt = 0u;
                        for (uint32_t h = 0u; h < nh; h += 1u)
                        {
                            undef_cnt += need_undef[h];
                        }
                        uint32_t extra_phi_args = 0u;
                        for (uint32_t b = 0u; b < nb; b += 1u)
                        {
                            if (new_phi_cnt[b] > 0u && src->blocks[b].pred_count != 2u)
                            {
                                extra_phi_args += new_phi_cnt[b] * src->blocks[b].pred_count;
                            }
                        }
                        const uint32_t new_ni = src_ni + total_new_phis + undef_cnt;
                        const uint32_t new_phi_arg_cnt = src->phi_arg_count + extra_phi_args;
                        *dst = *src;
                        dst->blocks = (WfOptBlock*)wf_opt_ir_arena_alloc(arena, (size_t)nb * sizeof(WfOptBlock), 64u);
                        dst->insts =
                            (WfOptInst*)wf_opt_ir_arena_alloc(arena, ((size_t)new_ni + 1u) * sizeof(WfOptInst), 64u);
                        dst->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(
                            arena, ((size_t)new_ni + 1u) * sizeof(WfOptInstAux), 64u);
                        dst->phi_args = (uint32_t*)wf_opt_ir_arena_alloc(
                            arena, ((size_t)new_phi_arg_cnt + 1u) * sizeof(uint32_t), 64u);
                        dst->call_args = (uint32_t*)wf_opt_ir_arena_alloc(
                            arena, ((size_t)src->call_arg_count + 1u) * sizeof(uint32_t), 64u);
                        uint32_t* const old_to_new =
                            (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)src_ni + 1u) * sizeof(uint32_t), 64u);
                        uint32_t* const undef_id =
                            (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)nh * sizeof(uint32_t), 64u);
                        uint32_t* const cur_val =
                            (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)nh * sizeof(uint32_t), 64u);
                        const uint32_t undo_cap = total_new_phis + src->home_write_count + 1u;
                        uint32_t* const undo_h =
                            (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)undo_cap * sizeof(uint32_t), 64u);
                        uint32_t* const undo_prev =
                            (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)undo_cap * sizeof(uint32_t), 64u);
                        uint32_t* const stk_bb =
                            (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
                        uint32_t* const stk_child =
                            (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
                        uint32_t* const stk_undo =
                            (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)nb * sizeof(uint32_t), 64u);
                        uint32_t* const hw_vals =
                            (uint32_t*)wf_opt_ir_arena_alloc(arena, ((size_t)max_blk_hw + 1u) * sizeof(uint32_t), 64u);

                        if (dst->blocks != NULL && dst->insts != NULL && dst->aux != NULL && dst->phi_args != NULL &&
                            dst->call_args != NULL && old_to_new != NULL && undef_id != NULL && cur_val != NULL &&
                            undo_h != NULL && undo_prev != NULL && stk_bb != NULL && stk_child != NULL &&
                            stk_undo != NULL && hw_vals != NULL)
                        {
                            if (src->phi_arg_count > 0u)
                            {
                                memcpy(dst->phi_args, src->phi_args, (size_t)src->phi_arg_count * sizeof(uint32_t));
                            }
                            if (src->call_arg_count > 0u)
                            {
                                memcpy(dst->call_args, src->call_args, (size_t)src->call_arg_count * sizeof(uint32_t));
                            }
                            memset(undef_id, 0xFF, (size_t)nh * sizeof(uint32_t));
                            uint32_t di = 0u;
                            uint32_t pa_cur = src->phi_arg_count;
                            for (uint32_t b = 0u; b < nb; b += 1u)
                            {
                                const WfOptBlock* const sblk = &src->blocks[b];
                                WfOptBlock* const dblk = &dst->blocks[b];
                                *dblk = *sblk;
                                dblk->inst_off = di;
                                dblk->phi_count = sblk->phi_count + new_phi_cnt[b];
                                dblk->dom_parent = dt.idom[b];
                                dblk->hw_off = 0u;
                                dblk->hw_count = 0u;
                                for (uint32_t k = 0u; k < sblk->phi_count; k += 1u)
                                {
                                    const uint32_t si = sblk->inst_off + k;
                                    old_to_new[si] = di;
                                    dst->insts[di] = src->insts[si];
                                    dst->aux[di] = src->aux[si];
                                    di += 1u;
                                }
                                for (uint32_t k = 0u; k < new_phi_cnt[b]; k += 1u)
                                {
                                    const uint32_t np_idx = bb_np_off[b] + k;
                                    const uint32_t h = np_home[np_idx];
                                    np_iid[np_idx] = di;
                                    memset(&dst->insts[di], 0, sizeof(WfOptInst));
                                    memset(&dst->aux[di], 0, sizeof(WfOptInstAux));
                                    dst->insts[di].ty = src->home_tys[h];
                                    dst->insts[di].op0 = BUSTER_WF_IR_VAL_NONE;
                                    dst->insts[di].op1 = BUSTER_WF_IR_VAL_NONE;
                                    dst->insts[di].op2 = BUSTER_WF_IR_VAL_NONE;
                                    if (sblk->pred_count == 2u)
                                    {
                                        dst->insts[di].op = WF_IR_OP_PHI2;
                                    }
                                    else
                                    {
                                        dst->insts[di].op = WF_IR_OP_PHI;
                                        dst->aux[di].imm_u64 = wf_ir_aux_pack(pa_cur, sblk->pred_count);
                                        for (uint32_t pk = 0u; pk < sblk->pred_count; pk += 1u)
                                        {
                                            dst->phi_args[pa_cur + pk] = BUSTER_WF_IR_VAL_NONE;
                                        }
                                        pa_cur += sblk->pred_count;
                                    }
                                    di += 1u;
                                }
                                uint32_t k = sblk->phi_count;
                                if (b == 0u && undef_cnt > 0u)
                                {
                                    while (k < sblk->inst_count &&
                                           src->insts[sblk->inst_off + k].op == WF_IR_OP_PARAM)
                                    {
                                        const uint32_t si = sblk->inst_off + k;
                                        old_to_new[si] = di;
                                        dst->insts[di] = src->insts[si];
                                        dst->aux[di] = src->aux[si];
                                        di += 1u;
                                        k += 1u;
                                    }
                                    for (uint32_t h = 0u; h < nh; h += 1u)
                                    {
                                        if (need_undef[h] != 0u)
                                        {
                                            undef_id[h] = di;
                                            memset(&dst->insts[di], 0, sizeof(WfOptInst));
                                            memset(&dst->aux[di], 0, sizeof(WfOptInstAux));
                                            dst->insts[di].op = WF_IR_OP_UNDEF;
                                            dst->insts[di].ty = src->home_tys[h];
                                            dst->insts[di].op0 = BUSTER_WF_IR_VAL_NONE;
                                            dst->insts[di].op1 = BUSTER_WF_IR_VAL_NONE;
                                            dst->insts[di].op2 = BUSTER_WF_IR_VAL_NONE;
                                            di += 1u;
                                        }
                                    }
                                }
                                for (; k < sblk->inst_count; k += 1u)
                                {
                                    const uint32_t si = sblk->inst_off + k;
                                    old_to_new[si] = di;
                                    dst->insts[di] = src->insts[si];
                                    dst->aux[di] = src->aux[si];
                                    di += 1u;
                                }
                                dblk->inst_count = di - dblk->inst_off;
                            }
                            dst->inst_count = di;
                            dst->inst_cap = di == 0u ? 1u : di;
                            dst->phi_arg_count = pa_cur;
                            dst->phi_arg_cap = pa_cur == 0u ? 1u : pa_cur;
                            dst->home_count = 0u;
                            dst->home_cap = 1u;
                            dst->home_tys = (uint8_t*)wf_opt_empty_tbl;
                            dst->home_write_count = 0u;
                            dst->home_write_cap = 1u;
                            dst->home_writes = (WfOptHomeWrite*)wf_opt_empty_tbl;

                            // Pre-fill unreachable PHI incoming slots with undef_id / old_to_new.
                            for (uint32_t b = 0u; b < nb; b += 1u)
                            {
                                const WfOptBlock* const sblk = &src->blocks[b];
                                const WfOptBlock* const dblk = &dst->blocks[b];
                                for (uint32_t k = 0u; k < sblk->phi_count; k += 1u)
                                {
                                    const uint32_t pi = dblk->inst_off + k;
                                    WfOptInst* const pins = &dst->insts[pi];
                                    if (pins->op == WF_IR_OP_PHI2)
                                    {
                                        if (dt.rpo_num[b] == UINT32_MAX ||
                                            dt.rpo_num[src->preds[sblk->pred_off]] == UINT32_MAX)
                                        {
                                            pins->op0 = wf_hts_remap_val(pins->op0, src_ni, nh, old_to_new, undef_id);
                                        }
                                        if (dt.rpo_num[b] == UINT32_MAX ||
                                            dt.rpo_num[src->preds[sblk->pred_off + 1u]] == UINT32_MAX)
                                        {
                                            pins->op1 = wf_hts_remap_val(pins->op1, src_ni, nh, old_to_new, undef_id);
                                        }
                                    }
                                    else
                                    {
                                        const uint32_t off = wf_ir_aux_lo(dst->aux[pi].imm_u64);
                                        const uint32_t cnt = wf_ir_aux_hi(dst->aux[pi].imm_u64);
                                        for (uint32_t pk = 0u; pk < cnt; pk += 1u)
                                        {
                                            if (dt.rpo_num[b] == UINT32_MAX ||
                                                dt.rpo_num[src->preds[sblk->pred_off + pk]] == UINT32_MAX)
                                            {
                                                dst->phi_args[off + pk] = wf_hts_remap_val(
                                                    dst->phi_args[off + pk], src_ni, nh, old_to_new, undef_id);
                                            }
                                        }
                                    }
                                }
                                for (uint32_t k = 0u; k < new_phi_cnt[b]; k += 1u)
                                {
                                    const uint32_t np_idx = bb_np_off[b] + k;
                                    const uint32_t h = np_home[np_idx];
                                    const uint32_t pi = np_iid[np_idx];
                                    WfOptInst* const pins = &dst->insts[pi];
                                    if (pins->op == WF_IR_OP_PHI2)
                                    {
                                        pins->op0 = undef_id[h];
                                        pins->op1 = undef_id[h];
                                    }
                                    else
                                    {
                                        const uint32_t off = wf_ir_aux_lo(dst->aux[pi].imm_u64);
                                        for (uint32_t pk = 0u; pk < sblk->pred_count; pk += 1u)
                                        {
                                            dst->phi_args[off + pk] = undef_id[h];
                                        }
                                    }
                                }
                                if (dt.rpo_num[b] == UINT32_MAX)
                                {
                                    for (uint32_t k = dblk->phi_count; k < dblk->inst_count; k += 1u)
                                    {
                                        wf_hts_remap_inst(dst, dblk->inst_off + k, src_ni, nh, old_to_new, undef_id);
                                    }
                                }
                            }

                            // 5. Iterative dominator-tree rename (zero recursion).
                            memcpy(cur_val, undef_id, (size_t)nh * sizeof(uint32_t));
                            const uint32_t unvis = UINT32_MAX - 1u;
                            uint32_t undo_top = 0u;
                            uint32_t sp = 1u;
                            stk_bb[0] = 0u;
                            stk_child[0] = unvis;
                            stk_undo[0] = 0u;
                            while (sp > 0u)
                            {
                                const uint32_t top = sp - 1u;
                                const uint32_t b = stk_bb[top];
                                if (stk_child[top] == unvis)
                                {
                                    BUSTER_WF_OPT_METRIC_ADD(rename_blocks, 1u);
                                    stk_undo[top] = undo_top;
                                    const WfOptBlock* const sblk = &src->blocks[b];
                                    const WfOptBlock* const dblk = &dst->blocks[b];
                                    for (uint32_t k = 0u; k < new_phi_cnt[b]; k += 1u)
                                    {
                                        const uint32_t np_idx = bb_np_off[b] + k;
                                        const uint32_t h = np_home[np_idx];
                                        undo_h[undo_top] = h;
                                        undo_prev[undo_top] = cur_val[h];
                                        undo_top += 1u;
                                        cur_val[h] = np_iid[np_idx];
                                    }
                                    for (uint32_t k = dblk->phi_count; k < dblk->inst_count; k += 1u)
                                    {
                                        wf_hts_remap_inst(dst, dblk->inst_off + k, src_ni, nh, old_to_new, cur_val);
                                    }
                                    // Parallel block-exit home_write evaluation.
                                    for (uint32_t k = 0u; k < sblk->hw_count; k += 1u)
                                    {
                                        const uint32_t hwi = sblk->hw_off + k;
                                        hw_vals[k] = wf_hts_remap_val(src->home_writes[hwi].val, src_ni, nh,
                                                                      old_to_new, cur_val);
                                    }
                                    for (uint32_t k = 0u; k < sblk->hw_count; k += 1u)
                                    {
                                        const uint32_t hwi = sblk->hw_off + k;
                                        const uint32_t h = src->home_writes[hwi].home;
                                        undo_h[undo_top] = h;
                                        undo_prev[undo_top] = cur_val[h];
                                        undo_top += 1u;
                                        cur_val[h] = hw_vals[k];
                                    }
                                    // Fill outgoing edge PHI incoming slots in every successor.
                                    for (uint32_t s = 0u; s < sblk->succ_count; s += 1u)
                                    {
                                        uint32_t ord = UINT32_MAX;
                                        const uint32_t succ = wf_opt_term_succ_at(src, b, s, &ord);
                                        const WfOptBlock* const ssblk = &src->blocks[succ];
                                        const WfOptBlock* const sdblk = &dst->blocks[succ];
                                        for (uint32_t k = 0u; k < ssblk->phi_count; k += 1u)
                                        {
                                            BUSTER_WF_OPT_METRIC_ADD(rename_phi_fills, 1u);
                                            const uint32_t si = ssblk->inst_off + k;
                                            const uint32_t pi = sdblk->inst_off + k;
                                            if (src->insts[si].op == WF_IR_OP_PHI2)
                                            {
                                                const uint32_t orig =
                                                    ord == 0u ? src->insts[si].op0 : src->insts[si].op1;
                                                const uint32_t nv =
                                                    wf_hts_remap_val(orig, src_ni, nh, old_to_new, cur_val);
                                                if (ord == 0u)
                                                {
                                                    dst->insts[pi].op0 = nv;
                                                }
                                                else
                                                {
                                                    dst->insts[pi].op1 = nv;
                                                }
                                            }
                                            else
                                            {
                                                const uint32_t soff = wf_ir_aux_lo(src->aux[si].imm_u64);
                                                const uint32_t doff = wf_ir_aux_lo(dst->aux[pi].imm_u64);
                                                dst->phi_args[doff + ord] = wf_hts_remap_val(
                                                    src->phi_args[soff + ord], src_ni, nh, old_to_new, cur_val);
                                            }
                                        }
                                        for (uint32_t k = 0u; k < new_phi_cnt[succ]; k += 1u)
                                        {
                                            BUSTER_WF_OPT_METRIC_ADD(rename_phi_fills, 1u);
                                            const uint32_t np_idx = bb_np_off[succ] + k;
                                            const uint32_t h = np_home[np_idx];
                                            const uint32_t pi = np_iid[np_idx];
                                            if (dst->insts[pi].op == WF_IR_OP_PHI2)
                                            {
                                                if (ord == 0u)
                                                {
                                                    dst->insts[pi].op0 = cur_val[h];
                                                }
                                                else
                                                {
                                                    dst->insts[pi].op1 = cur_val[h];
                                                }
                                            }
                                            else
                                            {
                                                const uint32_t doff = wf_ir_aux_lo(dst->aux[pi].imm_u64);
                                                dst->phi_args[doff + ord] = cur_val[h];
                                            }
                                        }
                                    }
                                    stk_child[top] = dt.dom_head[b];
                                }
                                else if (stk_child[top] < nb)
                                {
                                    const uint32_t ch = stk_child[top];
                                    stk_child[top] = dt.dom_next[ch];
                                    stk_bb[sp] = ch;
                                    stk_child[sp] = unvis;
                                    stk_undo[sp] = 0u;
                                    sp += 1u;
                                }
                                else
                                {
                                    while (undo_top > stk_undo[top])
                                    {
                                        undo_top -= 1u;
                                        cur_val[undo_h[undo_top]] = undo_prev[undo_top];
                                    }
                                    sp -= 1u;
                                }
                            }
                            ok = true;
                        }
                    }
                }
            }
        }
    }
    return ok;
}
