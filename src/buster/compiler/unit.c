// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Engine top-level driver: Stage 0 Slab + Tile-Locked Stages 1-5 Pipeline.
#pragma once

#include <sys/uio.h>
#include <time.h>
#include <buster/compiler/engine.h>
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define BUSTER_WF_HAS_ASAN 1
#else
#define BUSTER_WF_HAS_ASAN 0
#endif
#elif defined(__SANITIZE_ADDRESS__)
#define BUSTER_WF_HAS_ASAN 1
#else
#define BUSTER_WF_HAS_ASAN 0
#endif
#if BUSTER_WF_HAS_ASAN
#include <sanitizer/asan_interface.h>
#endif
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
#include <buster/compiler/predefs.h>
#endif
// Defined below; the lexer and preprocessor units included next call it. Declared here, not in
// compiler/engine.h, so that a tool including only the header sees no unused static declaration.
BUSTER_WF_PRESERVE_FE_COLD static void wf_materialize_baked_pp_cold(WfEngine* eng);

#if BUSTER_WF_ENABLE_TRACE
// Test hook: wf_driver's --short-write N makes the direct writev span path write only N bytes first.
static uint32_t wf_test_short_write;
// Test hook: --short-read N has no read of an input give more than N bytes.
static uint32_t wf_test_short_read;
#endif

#include <buster/compiler/memory.c>

BUSTER_WF_PRESERVE_FE_COLD
static void wf_grow_literals_cold(WfEngine* eng, WfTableId table, uint32_t need)
{
    (void)wf_grow_cold(eng, table, need);
}

// Room for NEED floating constants. Whoever adds one asks for it, as the most that there can be are more than some machines have memory for.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_grow_f64_pool_cold(WfEngine* eng, uint32_t need)
{
    return need <= eng->f64_cap || wf_grow_cold(eng, WF_TABLE_F64, need);
}

// One creation point for both pools of numbers. No address into the pool may be
// retained while a number is being appended. Indices always stay valid.
static inline uint32_t wf_literal_slot(WfEngine* eng, uint32_t* count)
{
    const uint32_t id = *count;
    const bool integer = count == &eng->i64_count;
    if (BUSTER_UNLIKELY(id >= (integer ? eng->i64_cap : eng->f64_cap)))
    {
        wf_grow_literals_cold(eng, integer ? WF_TABLE_I64 : WF_TABLE_F64, id + 1u);
    }
    *count = id + 1u;
    return id;
}

static inline bool wf_ensure_struct_cap(WfEngine* eng)
{
    return BUSTER_LIKELY(eng->struct_count + 1u < eng->struct_cap) || wf_grow_cold(eng, WF_TABLE_STRUCT, eng->struct_count + 1u);
}
// Defined in compiler/intern.c below: the lexer and interner give every WF_TOK_PP_NUMBER token an interned spelling
// identifier, so preprocessing and lowering never guess whether its data is an identifier or a source offset (#5562).
static inline uint32_t wf_intern_one(WfEngine* eng, const uint8_t* p, uint32_t len, uint32_t* out_hash);

#include <buster/os.c>
#include <buster/compiler/number.c>
#include <buster/compiler/integer.c>
#include <buster/compiler/lex.c>
#include <buster/compiler/demand.c>
#include <buster/compiler/intern.c>
#if BUSTER_WF_DAEMON
#include <buster/compiler/daemon_watch.c>
#endif
#include <buster/compiler/pp.c>
#if BUSTER_WF_CXX
#include <buster/compiler/cxx/text.c>
#include <buster/compiler/cxx/text_macros.c>
#endif
#include <buster/compiler/encode.c>
#include <buster/compiler/type.c>
#include <buster/compiler/constant.c>
#include <buster/compiler/lower.c>
#if BUSTER_WF_CXX
#include <buster/compiler/cxx/tape.c>
#include <buster/compiler/cxx/names.c>
#include <buster/compiler/cxx/index.c>
#endif
#if BUSTER_WF_OPT
#include <buster/compiler/opt/capture.c>
#endif
#include <buster/compiler/tables.c>

static inline uint64_t wf_now_ns(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

#ifndef BUSTER_WF_NO_BAKED_PREDEFS
BUSTER_WF_COLD
static void wf_restore_baked_scalars(WfEngine* eng)
{
    eng->ident_count = BUSTER_WF_BAKED_IDENT_COUNT;
    eng->str_pool_used = BUSTER_WF_BAKED_STR_USED;
    eng->macro_count = BUSTER_WF_BAKED_MACRO_COUNT;
    eng->pp_tok_used = BUSTER_WF_BAKED_PP_TOK_USED;
    eng->pp_param_used = BUSTER_WF_BAKED_PP_PARAM_USED;
    eng->i64_count = BUSTER_WF_BAKED_I64_COUNT;
    eng->f64_count = BUSTER_WF_BAKED_F64_COUNT;
    eng->pp_macro_gen = BUSTER_WF_BAKED_PP_MACRO_GEN;
    eng->va_list_type = BUSTER_WF_BAKED_VA_LIST_TYPE;
    eng->va_args_ident_id = BUSTER_WF_BAKED_VA_ARGS_ID;
    eng->defined_ident_id = BUSTER_WF_BAKED_DEFINED_ID;
    eng->has_builtin_id = BUSTER_WF_BAKED_HAS_BUILTIN_ID;
    eng->has_attribute_id = BUSTER_WF_BAKED_HAS_ATTRIBUTE_ID;
    eng->has_feature_id = BUSTER_WF_BAKED_HAS_FEATURE_ID;
    eng->has_extension_id = BUSTER_WF_BAKED_HAS_EXTENSION_ID;
    eng->has_include_id = BUSTER_WF_BAKED_HAS_INCLUDE_ID;
    eng->has_include_next_id = BUSTER_WF_BAKED_HAS_INCLUDE_NEXT_ID;
    eng->line_ident_id = BUSTER_WF_BAKED_LINE_ID;
    eng->file_ident_id = BUSTER_WF_BAKED_FILE_ID;
    eng->counter_ident_id = BUSTER_WF_BAKED_COUNTER_ID;
    eng->date_ident_id = BUSTER_WF_BAKED_DATE_ID;
    eng->time_ident_id = BUSTER_WF_BAKED_TIME_ID;
    eng->base_file_ident_id = BUSTER_WF_BAKED_BASE_FILE_ID;
    eng->has_macros = true;
    eng->has_defines = true;
    eng->struct_count = 1u;
    eng->arr_count = 1u;
    eng->pp_base_seeded = true;
    eng->pp_predefs_seeded = false;
}

BUSTER_WF_PRESERVE_FE_COLD
static void wf_materialize_baked_pp_cold(WfEngine* eng)
{
    if (eng->pp_baked_lazy)
    {
        eng->pp_baked_lazy = false;
        for (uint32_t i = 0u; i < BUSTER_WF_BAKED_BLOOM_COUNT; i += 1u)
        {
            eng->defined_bloom[wf_baked_bloom_idx[i]] = wf_baked_bloom_val[i];
        }
        memcpy(eng->macros, wf_baked_macros_raw, (size_t)(BUSTER_WF_BAKED_MACRO_COUNT + 1u) * sizeof(WfMacro));
        // No snapshot is there yet that would have to know of them (wf_note_mac_mut).
        memcpy(eng->macro_ident_id, wf_baked_macro_ident_id, sizeof(wf_baked_macro_ident_id));
        memcpy(eng->mac_fast, wf_baked_mac_fast, sizeof(wf_baked_mac_fast));
        memcpy(eng->mac_fast_id, wf_baked_mac_fast_id, sizeof(wf_baked_mac_fast_id));
        memcpy(eng->macro_def_hash, wf_baked_macro_def_hash, (size_t)(BUSTER_WF_BAKED_MACRO_COUNT + 1u) * sizeof(uint64_t));
        memcpy(eng->macro_of_ident, wf_baked_macro_of_ident, sizeof(wf_baked_macro_of_ident));
        memcpy(eng->is_defined_bits, wf_baked_is_defined_bits, sizeof(wf_baked_is_defined_bits));
        if (BUSTER_WF_BAKED_PP_TOK_USED > 0u)
        {
            memcpy(eng->pp_tok_kind, wf_baked_pp_tok_kind, BUSTER_WF_BAKED_PP_TOK_USED);
            memcpy(eng->pp_tok_len, wf_baked_pp_tok_len, BUSTER_WF_BAKED_PP_TOK_USED);
            memcpy(eng->pp_tok_flags, wf_baked_pp_tok_flags, BUSTER_WF_BAKED_PP_TOK_USED);
            memcpy(eng->pp_tok_data, wf_baked_pp_tok_data, (size_t)BUSTER_WF_BAKED_PP_TOK_USED * sizeof(uint32_t));
        }
        if (BUSTER_WF_BAKED_PP_PARAM_USED > 0u)
        {
            memcpy(eng->pp_param_ids, wf_baked_pp_param_ids, (size_t)BUSTER_WF_BAKED_PP_PARAM_USED * sizeof(uint32_t));
        }
        if (BUSTER_WF_BAKED_I64_COUNT > 0u)
        {
            memcpy(eng->i64_pool, wf_baked_i64_pool, (size_t)BUSTER_WF_BAKED_I64_COUNT * sizeof(uint64_t));
            memcpy(eng->i64_type, wf_baked_i64_type, (size_t)BUSTER_WF_BAKED_I64_COUNT * sizeof(uint32_t));
            memcpy(eng->i64_is_ll, wf_baked_i64_is_ll, BUSTER_WF_BAKED_I64_COUNT);
        }
        if (BUSTER_WF_BAKED_F64_COUNT > 0u)
        {
            memcpy(eng->f64_pool, wf_baked_f64_pool, (size_t)BUSTER_WF_BAKED_F64_COUNT * sizeof(uint64_t));
            memcpy(eng->f64_kind, wf_baked_f64_kind, BUSTER_WF_BAKED_F64_COUNT);
            memcpy(eng->f64_ld_hi, wf_baked_f64_ld_hi, (size_t)BUSTER_WF_BAKED_F64_COUNT * sizeof(uint16_t));
        }
    }
}

BUSTER_WF_COLD
static void wf_restore_baked_small_cold(WfEngine* eng)
{
    // Small-unit zero-scatter restore: touches only ~7 4 KB pages; T1/L2 & PP tables resolve lazily via wf_baked_id_ht!
    memcpy(eng->str_pool, wf_baked_str_pool, BUSTER_WF_BAKED_STR_USED);
    memcpy(eng->ident_str_off, wf_baked_ident_str_off, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint32_t));
    memcpy(eng->ident_str_len, wf_baked_ident_str_len, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint16_t));
    memcpy(eng->binds, wf_baked_binds, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(WfBind));
    memcpy(eng->is_macro_bits, wf_baked_is_macro_bits, sizeof(wf_baked_is_macro_bits));
    memcpy(&eng->structs[1], wf_baked_struct1_raw, sizeof(WfStructInfo));
    memcpy(&eng->arr_info[1], wf_baked_arr1_raw, sizeof(WfArrayInfo));
    wf_restore_baked_scalars(eng);
    eng->id_lazy_mode = 1u;
    eng->pp_baked_lazy = true;
}

BUSTER_WF_COLD
static void wf_restore_baked_base_cold(WfEngine* eng)
{
    memcpy(eng->str_pool, wf_baked_str_pool, BUSTER_WF_BAKED_STR_USED);
    memcpy(eng->ident_str_off, wf_baked_ident_str_off, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint32_t));
    memcpy(eng->ident_str_len, wf_baked_ident_str_len, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(uint16_t));
    memcpy(eng->binds, wf_baked_binds, (size_t)(BUSTER_WF_BAKED_IDENT_COUNT + 1u) * sizeof(WfBind));
    memcpy(eng->is_macro_bits, wf_baked_is_macro_bits, sizeof(wf_baked_is_macro_bits));
    memcpy(&eng->structs[1], wf_baked_struct1_raw, sizeof(WfStructInfo));
    memcpy(&eng->arr_info[1], wf_baked_arr1_raw, sizeof(WfArrayInfo));
    wf_restore_baked_scalars(eng);
    eng->pp_baked_lazy = true;
    wf_materialize_baked_pp_cold(eng);
    wf_populate_t1_l2_from_pool_cold(eng, BUSTER_WF_BAKED_IDENT_COUNT);
}
#else
BUSTER_WF_PRESERVE_FE_COLD
static void wf_materialize_baked_pp_cold(WfEngine* eng)
{
    eng->pp_baked_lazy = false;
}
#endif

#ifndef BUSTER_WF_M21_MODE
#define BUSTER_WF_M21_MODE 2
#endif
// The most raw tokens that are read before they are expanded.
#ifndef BUSTER_WF_PP_SUBTILE_CAP
#define BUSTER_WF_PP_SUBTILE_CAP 49152u
#endif

// Gives an engine that is still zero its static front, before anything touches the header page, the stack that the engine is
// initialized on included: with a 4 KiB page in it, it can't become a huge one. Whether the front stands right behind BELOW.
BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static bool wf_static_front_open_cold(WfStaticFront* front, WfFrontBelow* below, uint32_t init_flags)
{
    uintptr_t end = (uintptr_t)(below + 1);
    __asm__("" : "+r"(end)); // two objects are never next to each other for the compiler
    const bool together = end == (uintptr_t)front;
    if (together && (init_flags & BUSTER_WF_INIT_SMALL_UNIT) == 0u)
    {
        (void)madvise(front->stack, BUSTER_WF_HUGE_PAGE, MADV_HUGEPAGE);
    }
    return together;
}

// How the engine starts for a unit with that text: a unity unit of 56 files or more has twice as much of everything (#5279).
BUSTER_MAYBE_UNUSED
static uint32_t wf_unit_unity_flags(const uint8_t* text, uint64_t size)
{
    const uint32_t c_incs = wf_unit_c_includes(text, size, 56u);
    return c_incs < 3u ? 0u : (c_incs < 56u ? BUSTER_WF_INIT_UNITY : BUSTER_WF_INIT_UNITY | BUSTER_WF_INIT_UNITY_LARGE);
}

// How the engine starts for COUNT files.
BUSTER_MAYBE_UNUSED
static inline uint32_t wf_batch_init_flags(uint32_t count)
{
    return count <= 1u ? 0u : (count < BUSTER_WF_BATCH_LARGE ? BUSTER_WF_INIT_BATCH : BUSTER_WF_INIT_BATCH | BUSTER_WF_INIT_BATCH_LARGE);
}

static bool wf_engine_init_ex(WfEngine* eng, uint64_t slab_bytes, uint32_t init_flags)
{
    const WfPlan plan = wf_plan_of(init_flags);
    const bool alone = plan <= WF_PLAN_MEDIUM; // one file, whose tables start small
    const bool own_front = (init_flags & BUSTER_WF_INIT_STATIC_FRONT) != 0u;
    const bool front = alone && own_front;
    const bool first = !alone && own_front; // its first 2 MiB have the stack, the engine and the tables that every name asks for
    if ((init_flags & BUSTER_WF_INIT_ALREADY_ZERO) == 0u)
    {
        memset(eng, 0, sizeof(*eng));
    }
    eng->walk_base = 1u;
    eng->ctrl_sp = 1u;
    eng->ctrl_floor = 0u;
    eng->stack_base = (uintptr_t)__builtin_frame_address(0);
    eng->stack_room = BUSTER_WF_STACK_ROOM;
    const bool is_large_single = plan == WF_PLAN_LARGE || plan == WF_PLAN_LARGE_4M;
    const bool is_unity = plan == WF_PLAN_UNITY || plan == WF_PLAN_UNITY_LARGE;
    const bool is_batch = plan == WF_PLAN_BATCH || plan == WF_PLAN_BATCH_LARGE;
    const uint32_t* const caps = wf_plan_caps[plan];
    eng->memory_map = &wf_memory_map;
    eng->intern_block = plan == WF_PLAN_SMALL ? BUSTER_WF_INTERN_SMALL_BLK : BUSTER_WF_INTERN_BLK;
    _Static_assert(sizeof(WfElfScratch) <= sizeof(eng->mops) && _Alignof(WfElfScratch) <= 64u, "it fits into their place");
    _Static_assert(sizeof(WfTileWork) <= sizeof(eng->mops), "and so do the queues");
    eng->elf_scratch = eng->mops;
    eng->is_unity = is_unity;
    eng->use_dense_huge = !alone;
    eng->grow_in_front = true;
    eng->batch_large = plan == WF_PLAN_BATCH_LARGE;
    eng->static_front = front;
    // Without a front, what stands in its first huge page has one of its own.
    const uint64_t hot_slab_bytes = alone || first ? 0u : (wf_region_bytes(plan, WF_REGION_FIRST) + 4096u + BUSTER_WF_HUGE_PAGE - 1u) & ~(BUSTER_WF_HUGE_PAGE - 1u);
    // What the raw tokens of a tile take that is read in one piece: a batch's files are small, and those of a unit alone have eng->raw_payload.
    const uint32_t raw_tokens = is_batch ? (eng->batch_large ? 32768u : 16384u) : BUSTER_WF_PP_SUBTILE_CAP + 1024u;
    const uint64_t raw_bytes = (raw_tokens + BUSTER_WF_TILE_SLACK) * sizeof(uint32_t);
    // The tables in front of the headers' text, in whole huge pages. In a batch the last one has the start of each object at its end.
    const uint64_t object_bytes = !is_batch ? 0u : (eng->batch_large ? UINT64_C(160) << 10 : UINT64_C(96) << 10);
    uint64_t shared_bytes = BUSTER_WF_HUGE_PAGE;
    if (!alone)
    {
        const uint64_t tables = wf_region_bytes(plan, WF_REGION_SHARED) + 8192u + raw_bytes + sizeof(WfTileWork);
        shared_bytes = (tables + object_bytes + BUSTER_WF_HUGE_PAGE - 1u) & ~(BUSTER_WF_HUGE_PAGE - 1u);
    }
    // Whether that is a huge page: a small unit wouldn't fill enough of it.
    const uint64_t shared_huge = plan == WF_PLAN_SMALL ? 0u : shared_bytes;
    eng->vfs_base = BUSTER_WF_VFS_ARENA_BASE;
    eng->src_head_end = BUSTER_WF_VFS_ARENA_BASE;
    eng->front_huge = UINT32_MAX;
    if (front)
    {
        // The offsets start with the main file's text, which has room for more behind it, and go on with the tables.
        WfStaticFront* const f = wf_static_front_of(eng);
        const bool own_text = plan != WF_PLAN_SMALL;
        eng->src_arena = own_text ? f->low : wf_front_below(f);
        eng->vfs_base = (uint32_t)(f->low - eng->src_arena) + (own_text ? BUSTER_WF_FRONT_TEXT_ROOM(eng->src_len) : 0u);
        eng->src_arena_cap = (uint64_t)((uint8_t*)&f->reserve - eng->src_arena);
        eng->vfs_hole_start = wf_front_offset(eng, &f->eng);
        eng->vfs_hole_end = wf_front_offset(eng, f->rest);
        eng->front_behind = eng->vfs_hole_end;
        eng->front_huge = wf_front_offset(eng, (const uint8_t*)f + 2u * BUSTER_WF_HUGE_PAGE);
        eng->front_end = wf_front_offset(eng, f + 1);
        eng->src_map_limit = (uint32_t)eng->src_arena_cap;
        eng->vfs_populate = plan != WF_PLAN_SMALL;
    }
    else
    {
        // The headers have as much room behind the tables as they would have without them.
        eng->src_arena_cap = BUSTER_WF_SRC_ARENA_BYTES + shared_bytes + (is_batch ? BUSTER_WF_ELF_OUT_BYTES : 0u);
        eng->src_arena_map_sz = eng->src_arena_cap + BUSTER_WF_HUGE_PAGE;
        void* const sa = mmap(NULL, eng->src_arena_map_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (sa != MAP_FAILED)
        {
            // Never the mapping's own start: a string literal's prefix is read back from the bytes before its quote.
            const uintptr_t aligned = ((uintptr_t)sa + BUSTER_WF_HUGE_PAGE) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u);
            eng->src_arena_raw = (uint8_t*)sa;
            eng->src_arena = (uint8_t*)aligned;
            eng->src_map_limit = (uint32_t)eng->src_arena_cap;
            (void)madvise(eng->src_arena, eng->src_arena_cap, MADV_NOHUGEPAGE);
            // A unity or large unit's header text lies in huge pages; any other's is mapped ahead of its reads where it
            // lies in 4 KiB pages (wf_vfs_arena_alloc_cold).
            eng->vfs_populate = !is_unity;
        }
        else
        {
            eng->src_arena_raw = NULL;
            eng->src_arena = NULL;
        }
    }
    eng->src = eng->src_arena;

    // The tables stand in front of the headers' text, which goes on behind them in the same huge page. In a batch its end has the first bytes
    // of each object, and most need no more, so header text skips it. The source arena owns the mapping, also when huge pages are
    // unavailable.
    WfSlab shared = { 0 };
    if (eng->src_arena != NULL)
    {
        shared.base = eng->src_arena + BUSTER_WF_VFS_BASE(eng);
        shared.size = shared_bytes - object_bytes;
        if (!front && shared_huge != 0u)
        {
            (void)madvise(shared.base, is_batch ? BUSTER_WF_ELF_OUT_BYTES : (is_unity ? shared_bytes + (UINT64_C(40) << 20) : shared_bytes), MADV_HUGEPAGE);
        }
    }
    if (is_batch && slab_bytes >= BUSTER_WF_SLAB_BYTES)
    {
        slab_bytes -= BUSTER_WF_ELF_OUT_BYTES;
    }
    bool ok = eng->src_arena != NULL &&
              (hot_slab_bytes == 0u || wf_slab_init_ex(&eng->hot_slab, hot_slab_bytes, true)) &&
              (front || wf_slab_init_ex(&eng->slab, slab_bytes, false));
    // A smaller unit's queues of names have the place of the micro-ops, which come later. A larger one has both at a time.
    uint32_t* raw = eng->raw_payload;
    WfTileWork* work = &eng->tile_queues;
    if (ok)
    {
        if (alone)
        {
            uint8_t* const reserve = front ? (uint8_t*)&wf_static_front_of(eng)->reserve : (uint8_t*)wf_slab_alloc(&eng->slab, sizeof(WfReserve), 4096u);
            ok = reserve != NULL;
            if (ok)
            {
                shared.used += wf_place_front(eng, plan, shared.base + shared.used, reserve);
            }
            if (front)
            {
                WfStaticFront* const f = wf_static_front_of(eng);
                eng->slab = (WfSlab){
                    .base = f->slab,
                    .size = BUSTER_WF_FRONT_SLAB_BYTES,
                };
                eng->rodata = plan == WF_PLAN_SMALL ? eng->rodata : wf_front_below(f);
            }
        }
        else
        {
            WfSlab low = { 0 };
            if (first)
            {
                low.base = wf_static_front_of(eng)->low;
                low.size = sizeof(wf_static_front_of(eng)->low);
            }
            WfSlab* const regions[WF_REGION_COUNT] = {
                [WF_REGION_SLAB] = &eng->slab,
                [WF_REGION_SHARED] = &shared,
                [WF_REGION_FIRST] = first ? &low : &eng->hot_slab,
            };
            raw = (uint32_t*)wf_slab_alloc(&shared, raw_bytes, 64u);
            work = (WfTileWork*)wf_slab_alloc(&shared, sizeof(WfTileWork), 64u);
            ok = raw != NULL && work != NULL && wf_allocate_columns(eng, plan, regions);
        }
    }
    if (ok)
    {
        eng->t1s_shift = (uint32_t)_tzcnt_u32(caps[WF_TABLE_T1S]);
        eng->t1s_mask = caps[WF_TABLE_T1S] - 1u;
        eng->t1s_grow_limit = caps[WF_TABLE_T1S] * 3u; // three quarters of four ways
        eng->t1_shift = (uint32_t)_tzcnt_u32(caps[WF_TABLE_T1]);
        eng->t1_mask = caps[WF_TABLE_T1] - 1u;
        eng->t1_grow_limit = (uint32_t)(((uint64_t)caps[WF_TABLE_T1] * 2u * BUSTER_WF_T1_GROW_PCT) / 100u);
        eng->l2_mask = caps[WF_TABLE_L2] - 1u;
        eng->vfs_ht_mask = caps[WF_TABLE_VFS_HT] - 1u;
        eng->cur_dir_mask = caps[WF_TABLE_CUR_DIR] - 1u;
        eng->memb_rshift = 32u - (uint32_t)_tzcnt_u32(caps[WF_TABLE_MEMBERS]);
        eng->memb_mask = caps[WF_TABLE_MEMBERS] - 1u;
        eng->member_l1_shift = 32u - (uint32_t)_tzcnt_u32(caps[WF_TABLE_MEMBER_L1]);
        eng->tu_target_mask = wf_target_x86_64_base;
        eng->memb_grow_limit = caps[WF_TABLE_MEMBERS] < BUSTER_WF_MEMB_SETS ? caps[WF_TABLE_MEMBERS] * 3u : UINT32_MAX;
#if BUSTER_WF_CHECK_LABELS
        memset(eng->label_off, 0xff, (size_t)(eng->label_off_cap + 1u) * sizeof(uint32_t));
#endif
        eng->t1l_mask = caps[WF_TABLE_T1_LONG] - 1u;
#if BUSTER_WF_HAS_ASAN
        const uint64_t t1l_bytes = (uint64_t)caps[WF_TABLE_T1_LONG] * sizeof(WfT1LongEntry);
        eng->t1_long = (WfT1LongEntry*)wf_slab_alloc(&eng->slab, t1l_bytes * 2u, 64u);
        ok = eng->t1_long != NULL;
        if (ok)
        {
            ASAN_POISON_MEMORY_REGION((uint8_t*)eng->t1_long + t1l_bytes, t1l_bytes);
        }
#endif
        eng->late_cap = plan == WF_PLAN_MEDIUM ? caps[WF_TABLE_LATE] : 0u;
        eng->late_row_mask = eng->late_cap != 0u ? eng->late_cap / 8u - 1u : 0u;
        eng->pp_tmpl_used = 1u;
        eng->asm_str_top = BUSTER_WF_STR_POOL_MOST + BUSTER_WF_STR_POOL_LABELS - 64u;
        eng->asm_rename_gen = 0u;
        eng->ro_str.slab_ctrl = eng->ro_str_memory;
        eng->init_other = (WfInitSection){
            .sec = eng->tdata,
            .cap = eng->tdata_cap,
        };
        // The tile's columns stand among the tables, and get longer when they have to. The pipe has a producer and tiles of its own.
        eng->tile = &eng->own_tile;
        wf_tile_point(eng->tile, eng->tile_memory);
        eng->tile->cap = 0u;
        eng->tile->buf1_data = raw;
        wf_tile_move(eng->tile, wf_plan_tile_tokens(plan), eng->tile_block, NULL);
#if BUSTER_WF_CHECK_TABLES
        wf_check_tables(eng, true);
#endif
        eng->tile->raw_cap = alone ? BUSTER_WF_RAW_WINDOW : raw_tokens;
        eng->tile->work = work;
        eng->lazy_tile = &eng->own_lazy_tile;
        wf_tile_point(eng->lazy_tile, eng->lazy_tile_memory);
        eng->lazy_tile->slices = eng->lazy_slices;
        eng->lazy_tile->kind_buf0 = NULL; // no columns for long slices yet
        eng->lazy_tile->cap = 0u;
        if (front)
        {
            // Its lists of names to clear stay full, behind which wf_fs_note_dirty writes: no other unit comes, or only the same one
            // again, for its errors.
            eng->bind_dirty_ids = (uint32_t*)((uintptr_t)&eng->dirty_sink - 4097u * sizeof(uint32_t));
            eng->ty_extra_dirty_ids = eng->bind_dirty_ids;
            // Only a second look needs the snapshot (wf_engine_reset_warm), and a look at whether it is valid costs a page.
            eng->predef_snap = NULL;
        }
        eng->tile->alt_data = eng->tile->buf1_data;
        eng->main_tile = eng->tile;
        eng->lazy_tile->kind = eng->lazy_tile->slices->kind;
        eng->lazy_tile->brace_depth = eng->lazy_tile->slices->brace;
        eng->lazy_tile->paren_depth = eng->lazy_tile->slices->paren;
        eng->lazy_tile->data = eng->lazy_tile->slices->data;
        eng->lazy_tile->semi_mask = eng->lazy_tile->slices->semis;
        eng->lazy_tile->top_end_mask = eng->lazy_tile->slices->ends;

        if (is_batch)
        {
            eng->elf_out_cap = BUSTER_WF_ELF_OUT_BYTES;
            eng->vfs_hole_start = (uint32_t)shared.size;
            eng->vfs_hole_end = eng->vfs_hole_start + eng->elf_out_cap;
            eng->elf_slab_out = shared.base + eng->vfs_hole_start;
        }
        else if (!alone && (init_flags & BUSTER_WF_INIT_DIRECT_ELF) == 0u)
        {
            (void)madvise(eng->elf_slab_out, is_large_single ? BUSTER_WF_HUGE_PAGE : (is_unity ? (UINT64_C(24) << 20) : eng->elf_out_cap), MADV_HUGEPAGE);
        }
        eng->elf_map_fd = -1;
        wf_elf_start(eng);

        // All tables are placed: the headers' text and what grows start after them.
        eng->hot_slab.persistent_end = eng->hot_slab.used;
        eng->slab.persistent_end = eng->slab.used;
        eng->vfs_floor = (uint32_t)shared.used;
        eng->vfs_used = eng->vfs_floor;
        wf_type_log_start(eng);
        // The shared huge page needs no mapping ahead: a medium unit's 4 KiB pages start after it or after the engine at its end, a batch's
        // after the ELF scratch.
        eng->vfs_populated = is_batch || front ? eng->vfs_hole_end : (uint32_t)(shared_huge != 0u ? shared_huge : (shared.used + 4095u) & ~UINT64_C(4095));
        if (!alone && !is_unity)
        {
            // More headers than the tables' last huge page has room for go on in huge ones: a batch's behind its object at once, another unit's
            // after some small pages.
            if (!is_batch)
            {
                eng->vfs_hole_start = (uint32_t)shared_bytes + BUSTER_WF_FRONT_SMALL_BYTES;
                eng->vfs_hole_end = (uint32_t)(shared_bytes + BUSTER_WF_HUGE_PAGE);
            }
            eng->front_huge = eng->vfs_hole_end;
            (void)madvise(shared.base + eng->front_huge, UINT64_C(32) << 20, MADV_HUGEPAGE);
        }
        if (is_unity)
        {
            (void)madvise(eng->raw_byte_buf, eng->raw_byte_buf_cap, MADV_HUGEPAGE);
            // The first 2 MiB of .data too in a unit of many files. Others get them when they have written 64 KiB (wf_pop_unity_data_cold).
            const uint32_t small_data = plan == WF_PLAN_UNITY_LARGE ? 0u : BUSTER_WF_HUGE_PAGE;
            (void)madvise(eng->data_sec + small_data, eng->data_cap - small_data, MADV_HUGEPAGE);
        }
        if (ok)
        {
#if BUSTER_WF_M21_MODE == 2 || BUSTER_WF_M21_MODE == 3
            if (is_large_single)
            {
                const uintptr_t pgm = ~(uintptr_t)4095u;
                // The tables are in huge pages: map the start of the sections ahead.
                const bool of_4m = plan == WF_PLAN_LARGE_4M;
                (void)madvise((void*)((uintptr_t)eng->rodata & pgm), of_4m ? 32768u : 65536u, BUSTER_WF_MADV_POPULATE_WRITE);
                (void)madvise((void*)((uintptr_t)eng->data_sec & pgm), of_4m ? 45056u : 16384u, BUSTER_WF_MADV_POPULATE_WRITE);
            }
            else if (is_unity)
            {
                (void)madvise((void*)((uintptr_t)eng->rodata & ~(uintptr_t)4095u), 53248u, BUSTER_WF_MADV_POPULATE_WRITE);
                eng->unity_rodata_populated = 53248u;
                eng->unity_pop_stage = plan == WF_PLAN_UNITY_LARGE ? 1u : 3u;
            }
#endif
            eng->t1_gen = 1u;
            eng->str_pool[0] = 0;
            eng->str_pool_used = 1u;
            eng->sym_count = 1u;
            eng->pp_macro_gen = 1u;
            eng->cond_active_cidx = 255u;
            eng->ptr_assign_cold = BUSTER_WF_TY_ARRAY;
            if (!is_batch)
            {
                // Non-batch single-TU compiles skip dirty-ID tracking; any later wf_engine_reset_warm sees the overflow sentinel, falls back to memset, and resets to 0.
                eng->sym_dirty_count = 2049u;
                eng->tag_dirty_count = 1025u;
                eng->bind_dirty_count = 4097u;
                eng->ty_extra_dirty_count = 4097u;
                eng->asm_dirty_count = 1025u;
                eng->t1s_dirty_count = 2049u;
            }
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
            if (alone)
            {
                wf_restore_baked_small_cold(eng);
            }
            else
            {
                wf_restore_baked_base_cold(eng);
            }
#else
            wf_seed_keywords(eng);
#endif
        }
    }
    if (!ok && eng->src_arena_raw != NULL)
    {
        (void)munmap(eng->src_arena_raw, eng->src_arena_map_sz);
        eng->src_arena_raw = NULL;
        eng->src_arena = NULL;
        eng->src = NULL;
    }
    return ok;
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static bool wf_engine_init(WfEngine* eng, uint64_t slab_bytes)
{
    return wf_engine_init_ex(eng, slab_bytes, 0u);
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static void wf_engine_destroy(WfEngine* eng)
{
#if BUSTER_WF_OPT
    wf_opt_destroy_cold(eng);
#endif
    wf_diag_destroy(eng);
    if (eng->elf_map != NULL || eng->elf_map_fd >= 0)
    {
        wf_elf_map_abort_cold(eng, false);
    }
    free(eng->f128_lit_pool);
    eng->f128_lit_pool = NULL;
    eng->f128_lit_cap = 0u;
    if (eng->pp_sys_dirs_inited)
    {
        for (uint32_t d = 0u; d < eng->inc_dir_count; d += 1u)
        {
            if (eng->inc_dir_fds[d] >= 0)
            {
                (void)close(eng->inc_dir_fds[d]);
                eng->inc_dir_fds[d] = -1;
            }
        }
        eng->pp_sys_dirs_inited = false;
    }
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        if (eng->src_dir_fd[i] > 0)
        {
            (void)close(eng->src_dir_fd[i]);
            eng->src_dir_fd[i] = 0;
        }
        if (eng->out_dir_fd[i] > 0)
        {
            (void)close(eng->out_dir_fd[i]);
            eng->out_dir_fd[i] = 0;
        }
    }
    if (eng->cur_dir_blooms != NULL)
    {
        for (uint32_t i = 0u; i <= eng->cur_dir_mask; i += 1u)
        {
            if (eng->cur_dir_blooms[i].state != 0u && eng->cur_dir_blooms[i].dfd >= 0)
            {
                (void)close(eng->cur_dir_blooms[i].dfd);
                eng->cur_dir_blooms[i].dfd = -1;
            }
        }
    }
    if (eng->in_ids != NULL)
    {
        (void)munmap(eng->in_ids, ((size_t)eng->in_file_count + 7u) / 8u * sizeof(__m512i));
        eng->in_ids = NULL;
    }
    if (eng->src_arena_raw != NULL)
    {
        (void)munmap(eng->src_arena_raw, eng->src_arena_map_sz);
        eng->src_arena_raw = NULL;
        eng->src_arena = NULL;
        eng->src = NULL;
        eng->src_mapped_len = 0u;
    }
    if (eng->t1s_heap && eng->t1s_sets != NULL)
    {
        (void)munmap(eng->t1s_sets, eng->t1s_heap_bytes);
        eng->t1s_sets = NULL;
        eng->t1s_heap = false;
        eng->t1s_heap_bytes = 0u;
    }
    if (eng->t1_heap && eng->t1_sets != NULL)
    {
        (void)munmap(eng->t1_sets, eng->t1_heap_bytes);
        eng->t1_sets = NULL;
        eng->t1_heap = false;
        eng->t1_heap_bytes = 0u;
    }
    if (eng->memb_heap_raw != NULL)
    {
        (void)munmap(eng->memb_heap_raw, eng->memb_heap_sz);
        eng->memb_heap_raw = NULL;
        eng->memb_heap_sz = 0u;
    }
    if (eng->list_names != NULL)
    {
        (void)munmap(eng->list_names, BUSTER_WF_MAX_LIST_NAMES * sizeof(WfListName));
        eng->list_names = NULL;
    }
    if (eng->linked != NULL)
    {
        (void)munmap(eng->linked, sizeof(WfLinkedNames));
        eng->linked = NULL;
    }
    if (eng->places != NULL)
    {
        (void)munmap(eng->places, sizeof(WfPlaces));
        eng->places = NULL;
    }
    if (eng->fn_target_bits != NULL)
    {
        (void)munmap(eng->fn_target_bits, BUSTER_WF_MAX_IDENTS);
        eng->fn_target_bits = NULL;
    }
    if (eng->fn_target_idx != NULL)
    {
        (void)munmap(eng->fn_target_idx, BUSTER_WF_MAX_IDENTS * sizeof(uint16_t));
        eng->fn_target_idx = NULL;
    }
    if (eng->target_specs != NULL && eng->target_spec_cap != 0u)
    {
        (void)munmap(eng->target_specs, (size_t)eng->target_spec_cap * sizeof(WfTargetSpec));
        eng->target_specs = NULL;
        eng->target_spec_count = 0u;
        eng->target_spec_cap = 0u;
    }
    if (eng->overloads != NULL)
    {
        wf_overload_destroy_cold(eng);
    }
    wf_type_log_destroy_cold(eng);
    if (eng->init_notes != NULL)
    {
        (void)munmap(eng->init_notes, sizeof(*eng->init_notes));
        eng->init_notes = NULL;
    }
    if (eng->data_reloc_index != NULL)
    {
        (void)munmap(eng->data_reloc_index, BUSTER_WF_DATA_RELOC_WORDS * sizeof(uint32_t));
        eng->data_reloc_index = NULL;
    }
    if (eng->ro_str.ht_mapped && eng->ro_str.ht_ctrl != NULL)
    {
        (void)munmap(eng->ro_str.ht_ctrl, eng->ro_str.map_bytes);
    }
    eng->ro_str.ht_ctrl = NULL;
    eng->ro_str.ht_slot16 = NULL;
    eng->ro_str.ht_slot32 = NULL;
    eng->ro_str.entries = NULL;
    eng->ro_str.slab_ctrl = NULL;
    eng->ro_str.ht_cap = 0u;
    eng->ro_str.ent_cap = 0u;
    eng->ro_str.map_bytes = 0u;
    eng->ro_str.ht_mapped = false;
    eng->ro_str.use_ht = false;
    if (eng->always_inline != NULL)
    {
        (void)munmap(eng->always_inline, sizeof(WfAlwaysInline));
        eng->always_inline = NULL;
    }
    eng->inl_defs = NULL;
    eng->inl_names = NULL;
    eng->inl_param_ids = NULL;
    eng->inl_param_types = NULL;
    eng->inl_data = NULL;
    eng->inl_kind = NULL;
    if (eng->hdr_pool != NULL)
    {
        (void)munmap(eng->hdr_pool->map_raw, eng->hdr_pool->map_sz);
        eng->hdr_pool = NULL;
        eng->dm = NULL; // its state lies there
    }
    if (eng->pp_exp_frames != NULL)
    {
        (void)munmap(eng->pp_exp_frames, (size_t)BUSTER_WF_PP_EXP_FRAMES_CAP * sizeof(struct WfPpExpFrame));
        eng->pp_exp_frames = NULL;
    }
    if (eng->place_register_cap != 0u)
    {
        (void)munmap(eng->place_register_set, (size_t)eng->place_register_cap * sizeof(*eng->place_register_set));
        eng->place_register_set = NULL;
        eng->place_register_cap = 0u;
        eng->place_register_count = 0u;
    }
    eng->eh_events = NULL;
    eng->eh_event_count = 0u;
    eng->eh_event_cap = 0u;
    eng->eh_pending = NULL;
    eng->eh_pending_count = 0u;
    eng->eh_pending_cap = 0u;
#if BUSTER_WF_HAS_ASAN
    if (eng->t1_long != NULL)
    {
        const uint64_t t1l_bytes = (uint64_t)(eng->t1l_mask + 1u) * sizeof(WfT1LongEntry);
        ASAN_UNPOISON_MEMORY_REGION((uint8_t*)eng->t1_long + t1l_bytes, t1l_bytes);
    }
#endif
    wf_slab_destroy(&eng->grow_slab);
    while (eng->own_memory != NULL)
    {
        WfOwnMemory* const last = eng->own_memory;
        eng->own_memory = last->before;
        (void)munmap(last, (size_t)last->bytes);
    }
    wf_slab_destroy(&eng->slab);
    wf_slab_destroy(&eng->hot_slab);
}

BUSTER_WF_COLD
static uint64_t wf_predef_cfg_hash_cold(const WfEngine* eng)
{
    const uint8_t c_std = wf_c_std_effective(eng->pp_c_std);
    uint64_t h = UINT64_C(0xcbf29ce484222325) ^ ((uint64_t)c_std << 2) ^ (eng->pp_strict_ansi ? UINT64_C(1) : UINT64_C(0)) ^
                 (eng->target_cx16 ? UINT64_C(2) : UINT64_C(0));
    h *= UINT64_C(0x100000001b3);
#if BUSTER_WF_OPT
    if (eng->opt != NULL && eng->opt->cfg.opt_active)
    {
        const WfOptPredefKey key = wf_opt_predef_key(&eng->opt->cfg);
        const uint64_t bits = (uint64_t)key.opt_level | ((uint64_t)key.arch << 8) | ((uint64_t)(key.no_inline ? 1u : 0u) << 16) | ((uint64_t)(key.fast_math ? 1u : 0u) << 17) | ((uint64_t)(key.no_math_errno ? 1u : 0u) << 18) | ((uint64_t)(key.pic ? 1u : 0u) << 19) | ((uint64_t)(key.pie ? 1u : 0u) << 20) | (UINT64_C(1) << 24);
        h = (h ^ bits) * UINT64_C(0x100000001b3);
        h = (h ^ key.isa_mask) * UINT64_C(0x100000001b3);
    }
#endif
    const uint32_t dcnt = eng->cli_define_count;
    const uint32_t ucnt = eng->cli_undef_count;
    if (BUSTER_UNLIKELY((dcnt | ucnt) != 0u))
    {
        h = (h ^ (uint64_t)dcnt) * UINT64_C(0x100000001b3);
        for (uint32_t i = 0u; i < dcnt; i += 1u)
        {
            const char* const s = eng->cli_defines[i];
            if (s != NULL)
            {
                for (const uint8_t* p = (const uint8_t*)s; *p != 0u; p += 1u)
                {
                    h = (h ^ (uint64_t)*p) * UINT64_C(0x100000001b3);
                }
            }
            h = (h ^ UINT64_C(0xfe)) * UINT64_C(0x100000001b3);
        }
        h = (h ^ (uint64_t)ucnt) * UINT64_C(0x100000001b3);
        for (uint32_t i = 0u; i < ucnt; i += 1u)
        {
            const char* const s = eng->cli_undefs[i];
            if (s != NULL)
            {
                for (const uint8_t* p = (const uint8_t*)s; *p != 0u; p += 1u)
                {
                    h = (h ^ (uint64_t)*p) * UINT64_C(0x100000001b3);
                }
            }
            h = (h ^ UINT64_C(0xfd)) * UINT64_C(0x100000001b3);
        }
    }
    return h;
}

BUSTER_WF_COLD
static void wf_predef_snap_capture_cold(WfEngine* eng, uint64_t cfg_hash)
{
    bool done = false;
    WfPredefSnap* const snap = eng->predef_snap;
    if (snap != NULL)
    {
        if (eng->pp_baked_lazy)
        {
            wf_materialize_baked_pp_cold(eng);
        }
        if (!(eng->ident_count + 1u >= BUSTER_WF_PSNAP_MAX_IDENTS || eng->macro_count + 1u >= BUSTER_WF_PSNAP_MAX_MACROS || eng->str_pool_used > BUSTER_WF_PSNAP_MAX_STR || eng->pp_tok_used > BUSTER_WF_PSNAP_MAX_TOKS || eng->pp_param_used > BUSTER_WF_PSNAP_MAX_PARAMS || eng->i64_count > BUSTER_WF_PSNAP_MAX_LITS || eng->f64_count > BUSTER_WF_PSNAP_MAX_LITS || eng->struct_count != 1u || eng->arr_count != 1u))
        {
            for (uint32_t m = 1u; m <= eng->macro_count; m += 1u)
            {
                if (eng->macros[m].mac_kind == WF_MAC_LAZY && eng->macros[m].tok_start < BUSTER_WF_VFS_BASE(eng))
                {
                    done = true;
                    break;
                }
            }
            if (!done)
            {
                snap->cfg_hash = cfg_hash;
                snap->ident_count = eng->ident_count;
                snap->str_pool_used = eng->str_pool_used;
                snap->macro_count = eng->macro_count;
                snap->pp_tok_used = eng->pp_tok_used;
                snap->pp_param_used = eng->pp_param_used;
                snap->i64_count = eng->i64_count;
                snap->f64_count = eng->f64_count;
                snap->pp_macro_gen = eng->pp_macro_gen;
                snap->va_list_type = eng->va_list_type;
                snap->va_args_ident_id = eng->va_args_ident_id;
                snap->defined_ident_id = eng->defined_ident_id;
                snap->has_builtin_id = eng->has_builtin_id;
                snap->has_attribute_id = eng->has_attribute_id;
                snap->has_feature_id = eng->has_feature_id;
                snap->has_extension_id = eng->has_extension_id;
                snap->has_include_id = eng->has_include_id;
                snap->has_include_next_id = eng->has_include_next_id;
                snap->line_ident_id = eng->line_ident_id;
                snap->file_ident_id = eng->file_ident_id;
                snap->counter_ident_id = eng->counter_ident_id;
                snap->date_ident_id = eng->date_ident_id;
                snap->time_ident_id = eng->time_ident_id;
                snap->base_file_ident_id = eng->base_file_ident_id;
                snap->has_macros = eng->has_macros;
                snap->has_defines = eng->has_defines;

                memset(snap->id_ht, 0, sizeof(snap->id_ht));
                for (uint32_t id = 1u; id <= eng->ident_count; id += 1u)
                {
                    const uint8_t* const p = wf_ident_ptr(eng, id);
                    const uint32_t len = (uint32_t)eng->ident_str_len[id];
                    const uint32_t hlo = len <= 24u ? wf_hash_24_u32(p, len) : wf_hash_long(p, len);
                    uint32_t slot = hlo & 2047u;
                    while (snap->id_ht[slot] != 0u)
                    {
                        slot = (slot + 1u) & 2047u;
                    }
                    snap->id_ht[slot] = (uint16_t)id;
                }

                memcpy(snap->str_pool, eng->str_pool, eng->str_pool_used);
                const uint32_t nid = eng->ident_count + 1u;
                memcpy(snap->ident_str_off, eng->ident_str_off, (size_t)nid * sizeof(uint32_t));
                memcpy(snap->ident_str_len, eng->ident_str_len, (size_t)nid * sizeof(uint16_t));
                memcpy(snap->binds, eng->binds, (size_t)nid * sizeof(WfBind));
                memcpy(snap->macros, eng->macros, (size_t)(eng->macro_count + 1u) * sizeof(WfMacro));
                memcpy(snap->mac_fast, eng->mac_fast, (size_t)(eng->macro_count + 1u) * sizeof(WfMacFast));
                memcpy(snap->macro_def_hash, eng->macro_def_hash, (size_t)(eng->macro_count + 1u) * sizeof(uint64_t));
                memcpy(snap->macro_ident_id, eng->macro_ident_id, (size_t)(eng->macro_count + 1u) * sizeof(uint32_t));
                memcpy(snap->macro_of_ident, eng->macro_of_ident, (size_t)nid * sizeof(uint16_t));
                memcpy(snap->mac_fast_id, eng->mac_fast_id, (size_t)nid * sizeof(WfMacFast));
                const size_t bw = (size_t)((nid + 63u) >> 6) * sizeof(uint64_t);
                memcpy(snap->is_macro_bits, eng->is_macro_bits, bw);
                memcpy(snap->is_defined_bits, eng->is_defined_bits, bw);
                memcpy(snap->defined_bloom, eng->defined_bloom, sizeof(snap->defined_bloom));
                if (eng->pp_tok_used > 0u)
                {
                    memcpy(snap->pp_tok_kind, eng->pp_tok_kind, eng->pp_tok_used);
                    memcpy(snap->pp_tok_len, eng->pp_tok_len, eng->pp_tok_used);
                    memcpy(snap->pp_tok_flags, eng->pp_tok_flags, eng->pp_tok_used);
                    memcpy(snap->pp_tok_data, eng->pp_tok_data, (size_t)eng->pp_tok_used * sizeof(uint32_t));
                }
                if (eng->pp_param_used > 0u)
                {
                    memcpy(snap->pp_param_ids, eng->pp_param_ids, (size_t)eng->pp_param_used * sizeof(uint32_t));
                }
                if (eng->i64_count > 0u)
                {
                    memcpy(snap->i64_pool, eng->i64_pool, (size_t)eng->i64_count * sizeof(uint64_t));
                    memcpy(snap->i64_type, eng->i64_type, (size_t)eng->i64_count * sizeof(uint32_t));
                    memcpy(snap->i64_is_ll, eng->i64_is_ll, eng->i64_count);
                }
                if (eng->f64_count > 0u)
                {
                    memcpy(snap->f64_pool, eng->f64_pool, (size_t)eng->f64_count * sizeof(uint64_t));
                    memcpy(snap->f64_kind, eng->f64_kind, eng->f64_count);
                    memcpy(snap->f64_ld_hi, eng->f64_ld_hi, (size_t)eng->f64_count * sizeof(uint16_t));
                }
                snap->struct1 = eng->structs[1];
                snap->arr1 = eng->arr_info[1];
                uint32_t nz = 0u;
                for (uint32_t bi = 0u; bi < nid; bi += 1u)
                {
                    if (eng->binds[bi] != 0u)
                    {
                        if (nz < 64u)
                        {
                            snap->nz_bind_ids[nz] = bi;
                            snap->nz_bind_vals[nz] = eng->binds[bi];
                            nz += 1u;
                        }
                        else
                        {
                            nz = 65u;
                            break;
                        }
                    }
                }
                snap->nz_bind_cnt = nz;
                eng->snap_mac_hwm = eng->macro_count;
                eng->snap_id_hwm = eng->ident_count;
                eng->snap_mac_dirty = false;
                eng->snap_dirty_id_cnt = 0u;
                eng->snap_dirty_mid_cnt = 0u;
                snap->valid = true;
            }
        }
    }
}

// Whether the identifiers of a batch's units so far leave too little room for those of another one: then they lose their numbers.
static inline bool wf_idents_full(const WfEngine* eng)
{
    return eng->ident_count >= BUSTER_WF_MAX_IDENTS / 4u * 3u || eng->str_pool_used >= (5u << 20) || eng->t1_gen >= 0x7ff0u;
}

// Fast warm reset between compilations (zero mmap/munmap, zero page faults!).
BUSTER_WF_COLD
static void wf_engine_reset_warm(WfEngine* eng)
{
#if BUSTER_WF_OPT
    wf_opt_reset_unit_cold(eng);
#endif
    wf_diag_reset(eng);
    eng->warm_reset_count += 1u;
#if BUSTER_WF_CHECK_LABELS
    memset(eng->label_off, 0xff, (size_t)(eng->label_off_cap + 1u) * sizeof(uint32_t));
#endif
    eng->id_lazy_mode = 0u;
    eng->pp_baked_lazy = false;
    eng->hdr_rec_active = false;
    eng->hdr_rec = NULL;
    eng->hdr_replay_var = NULL;
    if (eng->hdr_pool != NULL)
    {
        eng->hdr_pool->rec_depth = 0u;
    }
    if (eng->static_front)
    {
        eng->predef_snap = (WfPredefSnap*)(void*)wf_static_front_of(eng)->reserve.predef_snap;
    }
    WfPredefSnap* const snap = eng->predef_snap;
    const bool use_snap = snap != NULL && snap->valid && snap->cfg_hash == wf_predef_cfg_hash_cold(eng);
    const bool persist_idents = eng->batch_mode && eng->batch_ident_persist && use_snap && !wf_idents_full(eng);
    if (!persist_idents)
    {
        eng->attr_memo_gen[0] += 1u;
    }
    // The texts and the plans of a batch's macros stay for its next units (wf_pp_keep_macro), while there is room.
    const bool keep_plans = persist_idents && eng->hdr_pool != NULL && eng->snap_arenas_ptr == snap && eng->pp_tok_used >= snap->pp_tok_used &&
                            eng->pp_tok_used <= 262144u && eng->pp_plan_dep_used <= 262144u && eng->pp_bc_used <= 262144u && eng->pp_tmpl_used <= 32768u;
    if (!keep_plans && eng->hdr_pool != NULL)
    {
        eng->hdr_pool->kept_count = 0u;
        eng->hdr_pool->kept_defs_used = 0u;
    }
    const bool snap_mac_clean = persist_idents && use_snap && eng->snap_arenas_ptr == snap &&
                                !eng->failed && !eng->snap_mac_dirty;

    const uint32_t nclear = eng->ident_count + 1u;
    const size_t bit_words = (size_t)((nclear + 63u) >> 6) * sizeof(uint64_t);

    if (persist_idents)
    {
        // M2.6a: Keep T1S/T1M/T1L/L2/str_pool persistent & read-only for macros across batch TUs!
        // Only touch T1 caches on the rare (<0.5%) unit that defined a __LINE__-using macro.
        const uint32_t old_mac_cnt = eng->macro_count;
        const bool had_dyn_override = eng->batch_has_dyn_line_override;
        eng->pp_has_line_macros = false;
        eng->batch_has_dyn_line_override = false;
        if (eng->has_macros && old_mac_cnt > 0u)
        {
            if (BUSTER_UNLIKELY(had_dyn_override))
            {
                for (uint32_t m = 1u; m <= old_mac_cnt; m += 1u)
                {
                    const uint32_t mid_id = eng->macros[m].ident_id;
                    if (mid_id == 0u || mid_id >= BUSTER_WF_MAX_IDENTS || mid_id == eng->line_ident_id)
                    {
                        continue;
                    }
                    if ((eng->macros[m].flags & BUSTER_WF_MAC_HAS_LINE) != 0u)
                    {
                        const uint8_t rk = wf_kw_kind_for_eng(eng, mid_id);
                        wf_caches_install_baked(eng, wf_ident_ptr(eng, mid_id), (uint32_t)eng->ident_str_len[mid_id], mid_id, rk);
                    }
                }
            }
            const uint32_t snap_mc = use_snap ? snap->macro_count : 0u;
            const uint32_t m_start = snap_mc + 1u;
            const bool need_imv = (eng->pp_plans_noted || eng->hdr_pool == NULL);
            if (use_snap && need_imv)
            {
                memset(eng->ident_mac_ver, 0, (size_t)(snap->ident_count + 1u) * sizeof(uint32_t));
            }
            const uint32_t* const restrict mac_ids = eng->macro_ident_id;
            uint16_t* const restrict moi = eng->macro_of_ident;
            uint32_t* const restrict imv = eng->ident_mac_ver;
            uint64_t* const restrict imb = eng->is_macro_bits;
            uint64_t* const restrict idb = eng->is_defined_bits;
            if (old_mac_cnt >= m_start)
            {
                // Each macro has an identifier. No identifier is 0, whose entries stay 0.
                _Static_assert((BUSTER_WF_MAX_IDENTS & (BUSTER_WF_MAX_IDENTS - 1u)) == 0u, "a mask keeps an identifier in range");
                WfMacFast* const restrict mfid = eng->mac_fast_id;
                if (BUSTER_UNLIKELY(need_imv))
                {
                    for (uint32_t m = m_start; m <= old_mac_cnt; m += 1u)
                    {
                        const uint32_t mid_id = mac_ids[m] & (BUSTER_WF_MAX_IDENTS - 1u);
                        moi[mid_id] = 0u;
                        imv[mid_id] = 0u;
                        memset(&mfid[mid_id], 0, sizeof(WfMacFast));
                    }
                }
                else
                {
                    for (uint32_t m = m_start; m <= old_mac_cnt; m += 1u)
                    {
                        const uint32_t mid_id = mac_ids[m] & (BUSTER_WF_MAX_IDENTS - 1u);
                        moi[mid_id] = 0u;
                        memset(&mfid[mid_id], 0, sizeof(WfMacFast));
                    }
                }
            }
            memset(imb, 0, bit_words);
            if (eng->has_defines)
            {
                memset(idb, 0, bit_words);
            }
            if (old_mac_cnt >= m_start)
            {
                memset(eng->mac_fast + m_start, 0, (size_t)(old_mac_cnt - m_start + 1u) * sizeof(WfMacFast));
            }
            else if (!use_snap)
            {
                memset(eng->mac_fast, 0, (size_t)(old_mac_cnt + 1u) * sizeof(WfMacFast));
            }
            if (eng->pp_plans_noted)
            {
                memset(eng->macro_pdep, 0, (size_t)(old_mac_cnt + 1u) * sizeof(uint32_t));
                memset(eng->pp_plan_dep_bits, 0, bit_words);
            }
            if (eng->macro_raw_span_max != 0u)
            {
                const uint32_t rclear = eng->macro_raw_span_max < BUSTER_WF_MAX_MACROS ? eng->macro_raw_span_max : (BUSTER_WF_MAX_MACROS - 1u);
                memset(eng->macro_raw_span, 0, (size_t)(rclear + 1u) * sizeof(uint64_t));
                eng->macro_raw_span_max = 0u;
            }
        }
        else if (eng->has_defines)
        {
            memset(eng->is_defined_bits, 0, bit_words);
        }
    }
    else
    {
        if (eng->batch_ident_epoch != 0u)
        {
            eng->batch_ident_epoch += 1u;
        }
        eng->batch_ident_persist = false;
        wf_hdr_pool_reset_cold(eng);
        if (eng->t1s_dirty_count <= 2048u)
        {
            WfT1Set8* const t1s = eng->t1s_sets;
            const uint32_t nd = eng->t1s_dirty_count;
            for (uint32_t i = 0u; i < nd; i += 1u)
            {
                memset(t1s + eng->t1s_dirty_sets[i], 0, sizeof(WfT1Set8));
            }
        }
        else
        {
            memset(eng->t1s_sets, 0, ((size_t)1u << eng->t1s_shift) * sizeof(WfT1Set8));
        }
        eng->t1s_dirty_count = eng->t1s_shift <= 16u ? 0u : 2049u; // a table that has grown further has sets whose number the list can't hold
        eng->t1s_used = 0u;


        eng->t1_gen += 1u;
        eng->t1_used = 0u;
        if (BUSTER_UNLIKELY(eng->t1_gen >= 0x8000u))
        {
            memset(eng->t1_sets, 0, ((size_t)1u << eng->t1_shift) * sizeof(WfT1Set));
            memset(eng->t1_long, 0, (size_t)(eng->t1l_mask + 1u) * sizeof(WfT1LongEntry));
            eng->t1_gen = 1u;
        }
        if (eng->l2_dirty_count <= 4096u)
        {
            WfL2Set* const l2 = eng->l2_idents;
            const uint32_t nd = eng->l2_dirty_count;
            for (uint32_t i = 0u; i < nd; i += 1u)
            {
                memset(l2 + eng->l2_dirty_sets[i], 0, sizeof(WfL2Set));
            }
        }
        else
        {
            memset(eng->l2_idents, 0, (size_t)(eng->l2_mask + 1u) * sizeof(WfL2Set));
        }
        eng->l2_dirty_count = 0u;
        eng->l2_used = 0u;
        if (eng->has_macros)
        {
            memset(eng->is_macro_bits, 0, bit_words);
            memset(eng->macro_of_ident, 0, (size_t)nclear * sizeof(uint16_t));
            if (eng->pp_plans_noted || eng->hdr_pool == NULL)
            {
                memset(eng->ident_mac_ver, 0, (size_t)nclear * sizeof(uint32_t));
            }
            memset(eng->mac_fast, 0, (size_t)(eng->macro_count + 1u) * sizeof(WfMacFast));
            memset(eng->mac_fast_id, 0, (size_t)nclear * sizeof(WfMacFast));
            memset(eng->macro_pdep, 0, (size_t)(eng->macro_count + 1u) * sizeof(uint32_t));
            if (eng->macro_raw_span_max != 0u)
            {
                const uint32_t rclear = eng->macro_raw_span_max < BUSTER_WF_MAX_MACROS ? eng->macro_raw_span_max : (BUSTER_WF_MAX_MACROS - 1u);
                memset(eng->macro_raw_span, 0, (size_t)(rclear + 1u) * sizeof(uint64_t));
                eng->macro_raw_span_max = 0u;
            }
            if (eng->pp_plans_noted)
            {
                memset(eng->pp_plan_dep_bits, 0, bit_words);
            }
        }
        if (eng->has_defines)
        {
            memset(eng->is_defined_bits, 0, bit_words);
            if (!use_snap)
            {
                memset(eng->defined_bloom, 0, sizeof(eng->defined_bloom));
                eng->dm_bloom_full = false;
            }
        }
    }
    if (eng->struct_field_count != 0u || eng->memb_dirty_count != 0u)
    {
        WfMemberCache* const ml1 = eng->member_l1;
        uint64_t* const md = eng->member_l1_dirty;
        const __m512i vz = _mm512_setzero_si512();
        for (uint32_t w = 0u; w < (BUSTER_WF_MEMB_L1_SIZE / 64u); w += 8u)
        {
            const __m512i vw = _mm512_loadu_si512((const void*)(md + w));
            uint32_t nz = (uint32_t)_mm512_test_epi64_mask(vw, vw);
            if (BUSTER_UNLIKELY(nz != 0u))
            {
                uint64_t tmp[8] __attribute__((aligned(64)));
                _mm512_store_si512((void*)tmp, vw);
                _mm512_storeu_si512((void*)(md + w), vz);
                while (nz != 0u)
                {
                    const uint32_t j = (uint32_t)__builtin_ctz(nz);
                    nz &= nz - 1u;
                    uint64_t bits = tmp[j];
                    const uint32_t base = (w + j) << 6;
                    while (bits != 0u)
                    {
                        ml1[base + (uint32_t)__builtin_ctzll(bits)].full_key = 0u;
                        bits &= bits - 1u;
                    }
                }
            }
        }
        if (eng->memb_dirty_count <= 2048u)
        {
            WfMemberSet* const ms = eng->members;
            const uint32_t nm = eng->memb_dirty_count;
            for (uint32_t i = 0u; i < nm; i += 1u)
            {
                memset(ms + eng->memb_dirty_sets[i], 0, sizeof(WfMemberSet));
            }
        }
        else
        {
            memset(eng->members, 0, (size_t)(eng->memb_mask + 1u) * sizeof(WfMemberSet));
        }
        eng->memb_dirty_count = 0u;
        eng->memb_used = 0u;
    }
    if (!eng->failed && eng->bind_dirty_count <= 4096u)
    {
        WfBind* const restrict bs = eng->binds;
        const uint32_t nb = eng->bind_dirty_count;
        const uint32_t* const restrict bids = eng->bind_dirty_ids;
        for (uint32_t i = 0u; i < nb; i += 1u)
        {
            bs[bids[i]] = 0u;
        }
    }
    else
    {
        memset(eng->binds, 0, (size_t)nclear * sizeof(WfBind));
    }
    eng->bind_dirty_count = 0u;
    if (eng->sym_dirty_count <= 2048u)
    {
        uint32_t* const restrict isi = eng->ident_sym_idx;
        const uint32_t* const restrict sids = eng->sym_dirty_ids;
        const uint32_t ns = eng->sym_dirty_count;
        for (uint32_t i = 0u; i < ns; i += 1u)
        {
            isi[sids[i]] = 0u;
        }
    }
    else
    {
        memset(eng->ident_sym_idx, 0, (size_t)nclear * sizeof(uint32_t));
    }
    eng->sym_dirty_count = 0u;
    if (eng->has_asm_renames)
    {
        if (!eng->failed && eng->asm_dirty_count <= 1024u)
        {
            uint32_t* const restrict iao = eng->ident_asm_off;
            const uint32_t na = eng->asm_dirty_count;
            const uint32_t* const restrict aids = eng->asm_dirty_ids;
            for (uint32_t i = 0u; i < na; i += 1u)
            {
                iao[aids[i]] = 0u;
            }
        }
        else
        {
            memset(eng->ident_asm_off, 0, (size_t)nclear * sizeof(uint32_t));
        }
        eng->has_asm_renames = false;
        eng->asm_str_top = (8u << 20) - 64u;
        eng->asm_rename_gen = 0u;
    }
    eng->asm_dirty_count = 0u;
    if (!eng->failed && eng->ty_extra_dirty_count <= 4096u)
    {
        uint16_t* const restrict te = eng->ident_ty_extra;
        const uint32_t nte = eng->ty_extra_dirty_count;
        const uint32_t* const restrict tids = eng->ty_extra_dirty_ids;
        for (uint32_t i = 0u; i < nte; i += 1u)
        {
            te[tids[i]] = 0u;
        }
    }
    else
    {
        memset(eng->ident_ty_extra, 0, (size_t)nclear * sizeof(uint16_t));
    }
    eng->ty_extra_dirty_count = 0u;
    if (eng->tag_dirty_count <= 1024u)
    {
        uint32_t* const restrict tsi = eng->tag_struct_id;
        const uint32_t* const restrict tids = eng->tag_dirty_ids;
        const uint32_t nt = eng->tag_dirty_count;
        for (uint32_t i = 0u; i < nt; i += 1u)
        {
            tsi[tids[i]] = 0u;
        }
    }
    else
    {
        memset(eng->tag_struct_id, 0, (size_t)nclear * sizeof(uint32_t));
    }
    eng->tag_dirty_count = 0u;
    if (eng->static_front)
    {
        eng->bind_dirty_count = 4097u;
        eng->ty_extra_dirty_count = 4097u;
    }

    wf_type_rows_drop(eng, 0u);
    eng->stand_in_count = 0u;
    eng->ptr_assign_cold = BUSTER_WF_TY_ARRAY;
    eng->late_clock = 0u;
    eng->tags_known = 0u;
    eng->late_proto = 0u;
    eng->protos_known = 0u;
    eng->places_known = 0u;
    if (eng->place_count != 0u)
    {
        wf_forget_places_cold(eng);
    }
    eng->link_log_count = 0u;
    eng->redeclared_count = 0u;
    eng->const_lit_count = 0u;
    eng->const_object_count = 0u;
    eng->const_not_null_count = 0u;
    eng->const_leaf_count = 0u;
    eng->init_keeps_notes = false;
    eng->const_image_open = false;
    eng->const_resolving = false;
    eng->const_local_first = 0u;
    eng->const_local_level = 0u;
    eng->const_local_count = 0u;
    eng->const_strings = (WfConstStrings){ 0 };
    eng->const_locals_wait = false;
    wf_const_images_drop(eng);
    eng->struct_field_count = 0u;
    wf_place_members_drop(eng);
    eng->fn_sig_count = 0u;
    eng->fn_sig_ext_used = 0u;
    eng->pp_if_depth = 0u;
    memset(eng->pp_if_calls, 0, sizeof(eng->pp_if_calls));
    // No continuation frame survives a unit, even one that failed part way through a compositional replay.
    memset(eng->inc_cont, 0, (size_t)(eng->inc_cont_top + 1u) * sizeof(eng->inc_cont[0]));
    eng->inc_cont_top = 0u;
    eng->mop_count = 0u;
    eng->flush_gen = 0u;
    eng->expr_stk_top = 0u;
    eng->expr_waits = 0u;
    eng->expr_cast_top = 0u;
    eng->expr_outer_live = 0u;
    eng->expr_ol_top = 0u;
    eng->call_leaf_top = 0u;
    eng->call_log.count = 0u;
    eng->expr_cond_false_lbl = 0u;
    eng->qfn_count = 0u;
    eng->qfn_pused = 0u;
    eng->late_name_count = 0u;
    eng->late_name_moves += 1u;
    eng->held_ident = 0u;
    eng->late_watch = 0u;
    eng->label_count = 0u;
    eng->patch_count = 0u;
    eng->fn_fixup_count = 0u;
    eng->label_data_fixup_count = 0u;
    eng->sym_alias_count = 0u;
    eng->decl_is_weak = false;
    eng->decl_is_inline = false;
    eng->decl_is_gnu_inline = false;
    eng->decl_keep_fn = false;
    eng->keep_fn_count = 0u;
    eng->emitting_deferred = false;
    wf_reset_dead_code(eng);
    eng->decl_attr_align = 0u;
    eng->decl_req_align = 0u;
    eng->decl_spec_req = 0u;
    eng->decl_alignas = 0u;
    eng->decl_spec_alignas = 0u;
    eng->decl_spec_words = 0u;
    eng->decl_has_alignas = false;
    eng->decl_alias_target_id = 0u;
    eng->inl_def_count = 0u;
    wf_reset_decl_link_attrs(eng);
    eng->attr_weak_count = 0u;
    eng->init_fn_count = 0u;
    eng->sec_obj_count = 0u;
    eng->fn_align_count = 0u;
    if (BUSTER_UNLIKELY(eng->fn_target_max != 0u))
    {
        memset(eng->fn_target_bits, 0, (size_t)eng->fn_target_max + 1u);
        memset(eng->fn_target_idx, 0, ((size_t)eng->fn_target_max + 1u) * sizeof(uint16_t));
        eng->fn_target_max = 0u;
    }
    eng->cur_fn_target_bits = 0u;
    eng->cur_fn_target_idx = 0u;
    eng->cur_fn_target_name_id = 0u;
    if (BUSTER_UNLIKELY(eng->has_overloads))
    {
        wf_overload_reset_cold(eng);
    }
    eng->ov_named_at = 0u;
    eng->cleanup_count = 0u;
    eng->push_bytes = 0u;
    eng->stmt_expr = NULL;
    eng->lane_checks = 0u; // an expression that isn't a whole statement, as in a `return`, leaves its marks
    eng->cleanup_save_slot = 0;
    eng->cleanup_fn_active = false;
    eng->cleanup_base = 0u;
    eng->inl_param_used = 0u;
    eng->inl_tok_used = 0u;
    eng->inl_data_used = 0u;
    eng->in_tile_lazy = false;
    eng->has_in_tile_lazy = false;
    eng->multi_tile = false;
    eng->inl_has_nonstatic = false;
    eng->inl_has_c99 = false;
    eng->fn_defined_again = false;
    eng->has_half_float_typedef = false;
    eng->half_float_first = 0u;
    eng->half_float_span = 0u;
    eng->vec_type_count = 0u;
    eng->pragma_pack = (uint8_t)(eng->allowed_conversions << BUSTER_WF_PRAGMA_ALLOW_SHIFT);
    eng->pragma_pack_sp = 0u;
    eng->pragma_visibility = STV_DEFAULT;
    eng->pragma_visibility_sp = 0u;
    eng->pragma_fenv_access = 0u;
    eng->undo_count = 0u;
    eng->undo_base = 0u;
    if (BUSTER_UNLIKELY((eng->linked_count | eng->linked_noted | eng->linked_readings) != 0u))
    {
        wf_forget_linked_cold(eng);
    }
    eng->tag_undo_count = 0u;
    eng->hidden_name_count = 0u;
    eng->hidden_tag_count = 0u;
    eng->constants->text_types.count = 0u;
    eng->list_names_kept = 0u;
    eng->list_scope = 0u;
    eng->statement_base = 0u;
    eng->statement_count = 0u;
    eng->list_name_count = 0u;
    eng->local_scope_depth = 0u;
    eng->cur_fn_name_id = 0u;
    eng->cur_fn_name_sym = 0u;
    eng->cur_fn_name_ty = 0u;
    eng->enum_const_count = 0u;
    if (eng->rodata_used != 0u)
    {
        memset(eng->rodata, 0, eng->rodata_used < eng->rodata_cap ? eng->rodata_used : eng->rodata_cap);
    }
    // An object that didn't fit is counted too: only as much as there is was written.
    const uint32_t data_used = eng->data_used < eng->data_cap ? eng->data_used : eng->data_cap;
    const uint32_t data_end = data_used > eng->data_left ? data_used : eng->data_left;
    if (data_end != 0u)
    {
        memset(eng->data_sec, 0, data_end);
    }
    if (eng->tdata_used != 0u)
    {
        memset(eng->tdata, 0, eng->tdata_used < eng->tdata_cap ? eng->tdata_used : eng->tdata_cap);
    }
    eng->text_used = 0u;
    eng->rodata_used = 0u;
    wf_ro_str_reset(eng);
    eng->data_used = 0u;
    eng->data_left = 0u;
    eng->bss_used = 0u;
    eng->tdata_used = 0u;
    eng->tbss_used = 0u;
    eng->text_align = 0u;
    eng->rodata_align = 0u;
    eng->data_align = 0u;
    eng->bss_align = 0u;
    eng->tdata_align = 0u;
    eng->tbss_align = 0u;
    eng->realign_fn_count = 0u;
    eng->eh_event_count = 0u;
    eng->eh_pending_count = 0u;
    eng->fn_local_align = 0u;
    eng->decl_is_tls = false;
    eng->stream_init.active = false;
    eng->stream_init.state = WF_STREAM_NONE;
    eng->stream_init_lead = 0u;
    eng->sym_count = 1u;
    eng->local_sym_count = 0u;
    eng->reloc_count = 0u;
    eng->outside_fns = 0u;
    eng->outside_fns_seen = 0u;
    eng->null_tests = 0u;
    eng->raw_reloc_count = 0u;
    eng->late_object_count = 0u;
    eng->param_align_count = 0u;
    eng->bss_has_gaps = false;
    eng->tls_reloc_count = 0u;
    eng->data_reloc_count = 0u;
    wf_data_reloc_index_cut(eng);
    eng->data_reloc_looks = 0u;
    eng->data_reloc_max_off = 0u;
    eng->data_reloc_from = 0u;
    eng->init_other.reloc_count = 0u;
    eng->init_other.reloc_max_off = 0u;
    wf_init_note_rewind(eng, 0u);
    eng->init_rep_count = 0u;
    eng->init_frame_top = 0u;
    eng->init_note_from = 0u;
    eng->elf_out_size = 0u;
    if (eng->elf_map != NULL || eng->elf_map_fd >= 0)
    {
        wf_elf_map_abort_cold(eng, false);
    }
    else if (eng->elf_window_cap != 0u)
    {
        wf_elf_start(eng); // it can have the tile's place now
    }
    eng->lex_pos = 0u;
    eng->raw_bytes_count = 0u;
    eng->raw_byte_buf_used = 0u;
    eng->lex_in_raw_init = false;
    eng->lex_raw_need_comma = false;
    if (eng->lazy_proto_count != 0u)
    {
        uint16_t* const restrict fpi = eng->fn_proto_idx;
        const WfLazyProto* const restrict lps = eng->lazy_protos;
        const uint32_t lpc = eng->lazy_proto_count;
        for (uint32_t i = 1u; i <= lpc; i += 1u)
        {
            fpi[lps[i].name_id] = 0u;
        }
        eng->lazy_proto_count = 0u;
        eng->protos_checked = 0u;
    }
    if (eng->arr_count > 1u)
    {
        uint16_t* const restrict aht = eng->arr_ht;
        const uint16_t* const restrict aslots = eng->arr_ht_slots;
        const uint32_t ac = eng->arr_count;
        for (uint32_t i = 2u; i <= ac; i += 1u)
        {
            aht[aslots[i] % BUSTER_WF_ARRAY_SLOTS] = 0u;
        }
    }
    eng->lazy_tok_used = 0u;
    wf_slice_cursor(eng, 0u);
    eng->always_inline_unit += 1u;
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    eng->failed = false;
    eng->fail_stays = false;
    eng->fail_limit = false;
    eng->fail_reason = NULL;
    eng->saw_stray = false;
    eng->lex_hash_pos = 0u;
    memset(&eng->stats, 0, sizeof(eng->stats));

    eng->pp_hs_used = 0u;
    eng->pp_macro_sp = 0u;
    eng->pp_counter = 0u;
    eng->inc_depth = 0u;
    wf_hdr_ht_clear(eng);
    eng->hdr_cache_count = 0u;
    eng->dep_extra_count = 0u;
    eng->dep_seen_epoch += 1u;
    {
        const uint32_t vc = eng->vfs_count < 1024u ? eng->vfs_count : 1024u;
        const size_t vfs_bw = (size_t)((vc + 63u) >> 6) * sizeof(uint64_t);
        if (vfs_bw != 0u)
        {
            memset(eng->hdr_vfs_seen, 0, vfs_bw);
            memset(eng->hdr_vfs_po, 0, vfs_bw);
        }
    }
    eng->cond_ran_mask = 0u;
    eng->cond_active_cidx = 255u;
    eng->cond_active_inc_depth = 0u;
    eng->pp_deferred_macro = false;
    eng->pp_deferred_pos = 0u;
    eng->pp_has_line_macros = false;
    eng->tile->dyn_line_count = 0u;
    eng->lex_stopped_at_dir = false;
    eng->pp_if_counter_stop = false;
    eng->pp_elif_resume = false;
    const uint32_t src_start = wf_source_bom_len(eng->src_arena, eng->src_len);
    eng->cur_src_start = src_start;
    eng->cur_src_end = (uint32_t)eng->src_len;
    eng->cur_cr_end = 0u;
    eng->inc_stack[0].src_start = src_start;
    eng->inc_stack[0].src_end = (uint32_t)eng->src_len;
    eng->inc_stack[0].cr_end = 0u;
    eng->inc_stack[0].saved_pos = src_start;
    eng->inc_stack[0].line_off = src_start;
    eng->inc_stack[0].line_num = 1;
    eng->inc_stack[0].virt_file_off = eng->inc_stack[0].file_path_off;
    eng->inc_stack[0].virt_file_len = eng->inc_stack[0].file_path_len;
    eng->inc_stack[0].quoted_file_len = 0u;
    eng->inc_stack[0].quoted_fname_len = 0u;
    eng->inc_stack[0].ts_off = 0u;
    eng->inc_stack[0].ts_len = 0u;
    eng->inc_stack[0].include_level = 0u;
    eng->inc_stack[0].marker_depth = 0u;
    eng->inc_stack[0].marker_class = 0u;
    eng->sde_state = BUSTER_WF_SDE_UNCHECKED;
    eng->pp_has_unit_time = false;
    {
        const uint32_t base_keep = eng->src_mapped_len != 0u ? (uint32_t)(eng->src_mapped_len + 4096u) : (eng->static_front ? 0u : 4096u);
        const uint32_t path_keep = eng->inc_stack[0].file_path_off + eng->inc_stack[0].file_path_len + 16u;
        eng->src_arena_used = path_keep > base_keep ? path_keep : base_keep;
    }
    eng->src = eng->src_arena;

    if (use_snap)
    {
        const uint32_t nid = snap->ident_count + 1u;
        const size_t sbw = (size_t)((nid + 63u) >> 6) * sizeof(uint64_t);
        if (!persist_idents)
        {
            eng->id_lazy_mode = 2u;
            memcpy(eng->str_pool, snap->str_pool, snap->str_pool_used);
            memcpy(eng->ident_str_off, snap->ident_str_off, (size_t)nid * sizeof(uint32_t));
            memcpy(eng->ident_str_len, snap->ident_str_len, (size_t)nid * sizeof(uint16_t));
            eng->ident_count = snap->ident_count;
            eng->str_pool_used = snap->str_pool_used;
        }
        if (persist_idents && snap->nz_bind_cnt <= 64u)
        {
            WfBind* const restrict bs = eng->binds;
            const uint32_t nz = snap->nz_bind_cnt;
            for (uint32_t i = 0u; i < nz; i += 1u)
            {
                bs[snap->nz_bind_ids[i]] = snap->nz_bind_vals[i];
            }
        }
        else
        {
            memcpy(eng->binds, snap->binds, (size_t)nid * sizeof(WfBind));
        }
        if (!snap_mac_clean)
        {
            memcpy(eng->macros, snap->macros, (size_t)(snap->macro_count + 1u) * sizeof(WfMacro));
            memcpy(eng->mac_fast, snap->mac_fast, (size_t)(snap->macro_count + 1u) * sizeof(WfMacFast));
            memcpy(eng->macro_def_hash, snap->macro_def_hash, (size_t)(snap->macro_count + 1u) * sizeof(uint64_t));
            memcpy(eng->macro_of_ident, snap->macro_of_ident, (size_t)nid * sizeof(uint16_t));
            memcpy(eng->mac_fast_id, snap->mac_fast_id, (size_t)nid * sizeof(WfMacFast));
            memcpy(eng->is_macro_bits, snap->is_macro_bits, sbw);
            memcpy(eng->is_defined_bits, snap->is_defined_bits, sbw);
        }
        else
        {
            const uint32_t ndm = eng->snap_dirty_mid_cnt;
            for (uint32_t i = 0u; i < ndm; i += 1u)
            {
                const uint32_t m = eng->snap_dirty_mids[i];
                eng->macros[m] = snap->macros[m];
                eng->mac_fast[m] = snap->mac_fast[m];
                eng->macro_def_hash[m] = snap->macro_def_hash[m];
                const uint32_t mid_id = snap->macro_ident_id[m];
                if (mid_id != 0u && mid_id < nid)
                {
                    eng->mac_fast_id[mid_id] = snap->mac_fast_id[mid_id];
                }
            }
            const uint32_t ndi = eng->snap_dirty_id_cnt;
            for (uint32_t i = 0u; i < ndi; i += 1u)
            {
                const uint32_t id = eng->snap_dirty_ids[i];
                eng->macro_of_ident[id] = snap->macro_of_ident[id];
                eng->mac_fast_id[id] = snap->mac_fast_id[id];
            }
            memcpy(eng->is_macro_bits, snap->is_macro_bits, sbw);
            memcpy(eng->is_defined_bits, snap->is_defined_bits, sbw);
        }
        if (!eng->dm_bloom_full)
        {
            memcpy(eng->defined_bloom, snap->defined_bloom, sizeof(snap->defined_bloom));
        }
        if (eng->snap_arenas_ptr != snap)
        {
            memcpy(eng->macro_ident_id, snap->macro_ident_id, (size_t)(snap->macro_count + 1u) * sizeof(uint32_t));
            if (snap->pp_tok_used > 0u)
            {
                memcpy(eng->pp_tok_kind, snap->pp_tok_kind, snap->pp_tok_used);
                memcpy(eng->pp_tok_len, snap->pp_tok_len, snap->pp_tok_used);
                memcpy(eng->pp_tok_flags, snap->pp_tok_flags, snap->pp_tok_used);
                memcpy(eng->pp_tok_data, snap->pp_tok_data, (size_t)snap->pp_tok_used * sizeof(uint32_t));
            }
            if (snap->pp_param_used > 0u)
            {
                memcpy(eng->pp_param_ids, snap->pp_param_ids, (size_t)snap->pp_param_used * sizeof(uint32_t));
            }
            if (snap->i64_count > 0u)
            {
                memcpy(eng->i64_pool, snap->i64_pool, (size_t)snap->i64_count * sizeof(uint64_t));
                memcpy(eng->i64_type, snap->i64_type, (size_t)snap->i64_count * sizeof(uint32_t));
                memcpy(eng->i64_is_ll, snap->i64_is_ll, snap->i64_count);
            }
            if (snap->f64_count > 0u)
            {
                memcpy(eng->f64_pool, snap->f64_pool, (size_t)snap->f64_count * sizeof(uint64_t));
                memcpy(eng->f64_kind, snap->f64_kind, snap->f64_count);
                memcpy(eng->f64_ld_hi, snap->f64_ld_hi, (size_t)snap->f64_count * sizeof(uint16_t));
            }
            eng->snap_arenas_ptr = snap;
        }
        eng->snap_mac_hwm = snap->macro_count;
        eng->snap_id_hwm = snap->ident_count;
        eng->snap_mac_dirty = false;
        eng->snap_dirty_id_cnt = 0u;
        eng->snap_dirty_mid_cnt = 0u;
        eng->macro_count = snap->macro_count;
        eng->pp_tok_used = keep_plans ? eng->pp_tok_used : snap->pp_tok_used;
        eng->pp_param_used = snap->pp_param_used;
        eng->i64_count = snap->i64_count;
        eng->f64_count = snap->f64_count;
        eng->pp_macro_gen = snap->pp_macro_gen;
        eng->va_list_type = snap->va_list_type;
        eng->va_args_ident_id = snap->va_args_ident_id;
        eng->defined_ident_id = snap->defined_ident_id;
        eng->has_builtin_id = snap->has_builtin_id;
        eng->has_attribute_id = snap->has_attribute_id;
        eng->has_feature_id = snap->has_feature_id;
        eng->has_extension_id = snap->has_extension_id;
        eng->has_include_id = snap->has_include_id;
        eng->has_include_next_id = snap->has_include_next_id;
        eng->line_ident_id = snap->line_ident_id;
        eng->file_ident_id = snap->file_ident_id;
        eng->counter_ident_id = snap->counter_ident_id;
        eng->date_ident_id = snap->date_ident_id;
        eng->time_ident_id = snap->time_ident_id;
        eng->base_file_ident_id = snap->base_file_ident_id;
        eng->has_macros = snap->has_macros;
        eng->has_defines = snap->has_defines;
        eng->struct_count = 1u;
        eng->arr_count = 1u;
        eng->structs[1] = snap->struct1;
        eng->arr_info[1] = snap->arr1;
        eng->pp_base_seeded = true;
        eng->pp_predefs_seeded = true;
    }
    else
    {
        if (snap != NULL)
        {
            snap->valid = false;
        }
        eng->snap_arenas_ptr = NULL;
        eng->snap_mac_hwm = 0u;
        eng->snap_id_hwm = 0u;
        eng->snap_mac_dirty = true;
        eng->snap_dirty_id_cnt = 0u;
        eng->snap_dirty_mid_cnt = 0u;
        eng->ident_count = 0u;
        eng->struct_count = 0u;
        eng->arr_count = 0u;
        eng->i64_count = 0u;
        eng->f64_count = 0u;
        eng->macro_count = 0u;
        eng->has_macros = false;
        eng->has_defines = false;
        eng->str_pool[0] = 0;
        eng->str_pool_used = 1u;
        eng->pp_tok_used = 0u;
        eng->pp_param_used = 0u;
        eng->pp_macro_gen = 1u;
        eng->pp_base_seeded = false;
        eng->pp_predefs_seeded = false;
        eng->line_ident_id = 0u;
        eng->file_ident_id = 0u;
        eng->counter_ident_id = 0u;
        eng->date_ident_id = 0u;
        eng->time_ident_id = 0u;
        eng->base_file_ident_id = 0u;
#ifndef BUSTER_WF_NO_BAKED_PREDEFS
        wf_restore_baked_base_cold(eng);
#else
        wf_seed_keywords(eng);
#endif
    }
    eng->pp_plans_noted = false;
    if (!keep_plans)
    {
        eng->pp_plan_dep_used = 0u;
        eng->pp_tmpl_used = 1u;
        eng->pp_bc_used = 0u;
    }
    eng->pp_dep_capture_cnt = 0u;
    eng->pp_dep_capture_on = 0u;
    eng->tile->kind = eng->tile->kind_buf0;
    eng->tile->tok_len = eng->tile->tok_len_buf0;
    eng->tile->data = eng->tile->base_data;
    eng->tile->alt_kind = eng->tile->buf1_kind;
    eng->tile->alt_data = eng->tile->buf1_data;
}

static void wf_unmap_source(WfEngine* eng)
{
    if (eng->src_mapped_len != 0u && eng->src_arena != NULL)
    {
        (void)mmap(eng->src_arena, eng->src_mapped_len, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
        // A new mapping does not keep the arena's MADV_NOHUGEPAGE: without it the next unit's first 64 KiB read
        // faults a 2 MiB page, cleared by the kernel, which a mapped source replaces at once (#5709).
        (void)madvise(eng->src_arena, eng->src_mapped_len, MADV_NOHUGEPAGE);
        eng->src_mapped_len = 0u;
    }
    eng->src = eng->src_arena;
}

#ifndef BUSTER_WF_USE_MMAP
#define BUSTER_WF_USE_MMAP 3
#endif
#ifndef BUSTER_WF_SRC_TOUCH_STRIDE
#define BUSTER_WF_SRC_TOUCH_STRIDE 65536u
#endif

static inline bool wf_path_is_special_input(const char* path)
{
    bool special = (path == NULL) || (path[0] == '-' && path[1] == '\0');
    if (!special && path[0] == '/')
    {
        const char c1 = path[1];
        if (c1 == 'd')
        {
            special = (path[2] == 'e' && path[3] == 'v' && path[4] == '/' &&
                       !(path[5] == 's' && path[6] == 'h' && path[7] == 'm' && path[8] == '/'));
        }
        else if (c1 == 'p')
        {
            special = (path[2] == 'r' && path[3] == 'o' && path[4] == 'c' && path[5] == '/');
        }
        else if (c1 == 's')
        {
            special = (path[2] == 'y' && path[3] == 's' && path[4] == '/');
        }
    }
    return special;
}

BUSTER_WF_COLD
static void wf_init_src_frame_0(WfEngine* eng, const char* path, uint64_t sz)
{
#if BUSTER_WF_CXX
    uint32_t start = wf_source_bom_len(eng->src_arena, sz);
    uint32_t length = (uint32_t)sz - start;
    wf_normalize_lone_cr(eng, eng->src_arena + start, length, eng->src_mapped_len != 0u);
    cxx_normalise(eng, &start, &length);
    sz = (uint64_t)start + length;
#else
    const uint32_t start = wf_source_bom_len(eng->src_arena, sz);
    if (BUSTER_UNLIKELY(wf_pp_trigraphs_enabled(eng)))
    {
        const uint64_t length = (uint64_t)start + wf_replace_trigraphs_cold(eng, eng->src_arena + start, (uint32_t)sz - start);
        if (length != sz)
        {
            // The file's own size no longer tells it from an output (wf_may_write_over).
            eng->in_doubt |= BUSTER_WF_IN_DOUBT;
            eng->src_len = length;
            sz = length;
        }
    }
#endif
    eng->cur_src_start = start;
    eng->cur_src_end = (uint32_t)sz;
    eng->cur_cr_end = BUSTER_WF_CXX ? BUSTER_WF_CR_DONE : 0u;
    eng->inc_depth = 0u;
    const uint32_t plen = (uint32_t)strlen(path);
    const uint32_t poff = wf_src_arena_copy_str_cold(eng, (const uint8_t*)path, plen);
    WfIncFrame* const f0 = &eng->inc_stack[0];
    memset(f0, 0, sizeof(*f0));
    f0->cr_end = eng->cur_cr_end;
    f0->src_start = start;
    f0->src_end = (uint32_t)sz;
    f0->saved_pos = start;
    f0->line_off = start;
    f0->line_num = 1;
    f0->dir_idx = UINT32_MAX;
    f0->file_path_off = poff;
    f0->file_path_len = plen;
    f0->virt_file_off = poff;
    f0->virt_file_len = plen;
    f0->if_depth_base = 0u;
    f0->hdr_idx = -1;
    eng->in_file = path;
}

// The bytes of the input FD from OFFSET on, up to CAP: how many there are, or an error. Fewer than CAP mean that it ends there. A short
// read alone doesn't say so, in a file system that answers in pieces or where a disk fails. The file's size does, and to ask for it takes
// two thirds of a read that gives nothing, which has the last word where there is another size or none. A pipe, a socket or a terminal
// has no offsets. It gives -ESPIPE and keeps what is in it, for wf_read_fd_until_eof_cold (#6517).
static inline long wf_read_input_at(int fd, uint8_t* dst, uint64_t cap, uint64_t offset)
{
    uint64_t got = 0u;
    long r = 1;
    while (r != 0 && got < cap)
    {
        uint64_t want = cap - got;
#if BUSTER_WF_ENABLE_TRACE
        want = wf_test_short_read != 0u && want > wf_test_short_read ? wf_test_short_read : want;
#endif
        r = wf_sys_pread_raw(fd, dst + got, (size_t)want, (off_t)(offset + got));
        if (r > 0)
        {
            got += (uint64_t)r;
            r = got < cap && wf_sys_call6(SYS_lseek, fd, 0, SEEK_END, 0, 0, 0) == (long)(offset + got) ? 0 : r;
        }
        else if (r != 0 && r != -EINTR)
        {
            break;
        }
    }
    return r < 0 ? r : (long)got;
}

// Reads the input FD, which has no size to go by, to its end.
BUSTER_WF_COLD
static bool wf_read_stream_into_slab_cold(WfEngine* eng, const char* path, int fd)
{
    uint64_t got = 0u;
    const uint64_t cap = (uint64_t)eng->src_head_end - 8192u;
    const bool ok = wf_read_fd_until_eof_cold(fd, eng->src_arena, cap, &got);
    if (ok)
    {
        const uint64_t map_len = (got + 4095u) & ~UINT64_C(4095);
        memset(eng->src_arena + got, 0, BUSTER_WF_SRC_PAD);
        eng->src = eng->src_arena;
        eng->src_len = got;
        eng->src_mapped_len = 0u;
        eng->src_arena_used = (uint32_t)(map_len + 4096u);
        eng->in_stream = true;
        wf_init_src_frame_0(eng, path, got);
    }
    return ok;
}

// SZ is UINT64_MAX for an input that isn't a regular file. PRE_BUF has a regular one's first PRE_GOT bytes.
BUSTER_WF_COLD
static bool wf_read_source_fd_into_slab_ex(
    WfEngine* eng, const char* path, int fd, uint64_t sz, const uint8_t* pre_buf, uint64_t pre_got)
{
    bool result;
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_READ);
    bool ok = false;
    if (eng->src_arena == NULL)
    {
        if (fd >= 0)
        {
            (void)close(fd);
        }
        wf_perf_pop(eng, prev_stg);
        result = false;
    }
    else
    {
        if (pre_got == 0u || pre_buf != eng->src_arena)
        {
            wf_unmap_source(eng);
        }
        if (fd >= 0)
        {
            if (sz == UINT64_MAX)
            {
                ok = wf_read_stream_into_slab_cold(eng, path, fd);
            }
            else
            {
                const uint64_t map_len = (sz + 4095u) & ~UINT64_C(4095);
                if (map_len + 8192u <= (uint64_t)eng->src_head_end)
                {
#if BUSTER_WF_USE_MMAP != 0
                    if (sz >= 65536u && (pre_got < sz || pre_buf != eng->src_arena))
                    {
                        const int mflags = MAP_PRIVATE | MAP_FIXED
#if BUSTER_WF_USE_MMAP == 2
                                           | MAP_POPULATE
#endif
                            ;
                        void* const m = mmap(eng->src_arena, sz, PROT_READ, mflags, fd, 0);
                        if (m != MAP_FAILED)
                        {
#if BUSTER_WF_USE_MMAP == 3
                            // Map the cached file before lexing with one touch a fault-around window (64 KB by default): the
                            // fault maps the window's 16 pages under one page-table lock, where MAP_POPULATE locks once a page.
                            const volatile uint8_t* const touch = (const volatile uint8_t*)m;
                            for (uint64_t off = 0u; off < sz; off += BUSTER_WF_SRC_TOUCH_STRIDE)
                            {
                                (void)touch[off];
                            }
#endif
                            // Ensure 256 zero pad bytes past sz (kernel zeroes [sz, map_len); zero start of next page too!).
                            memset(eng->src_arena + map_len, 0, BUSTER_WF_SRC_PAD);
                            eng->src = eng->src_arena;
                            eng->src_len = sz;
                            eng->src_mapped_len = map_len;
                            eng->src_arena_used = (uint32_t)(map_len + 4096u);
                            ok = true;
                        }
                    }
                    else if (sz == 0u)
                    {
                        memset(eng->src_arena, 0, BUSTER_WF_SRC_PAD);
                        eng->src = eng->src_arena;
                        eng->src_len = 0u;
                        eng->src_mapped_len = 0u;
                        eng->src_arena_used = 4096u;
                        ok = true;
                    }
#endif
                    if (!ok)
                    {
                        uint8_t* const arena = eng->src_arena; // wf_unmap_source keeps it
                        const uint64_t got = pre_got < sz ? pre_got : sz;
                        if (pre_buf != NULL && pre_buf != arena && got > 0u)
                        {
                            memcpy(arena, pre_buf, (size_t)got);
                        }
                        ok = arena != NULL && wf_read_input_at(fd, arena + got, sz - got, got) == (long)(sz - got);
                        if (ok)
                        {
                            memset(arena + sz, 0, BUSTER_WF_SRC_PAD);
                            eng->src = arena;
                            eng->src_len = sz;
                            eng->src_mapped_len = 0u;
                            eng->src_arena_used = (uint32_t)(map_len + 4096u);
                        }
                    }
                    if (ok)
                    {
                        wf_init_src_frame_0(eng, path, sz);
                    }
                }
            }
            (void)close(fd);
        }
        if (!ok && eng->fail_reason == NULL)
        {
            eng->fail_reason = "cannot open or read source file";
        }
        wf_perf_pop(eng, prev_stg);
        result = ok;
    }
    return result;
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static bool wf_read_source_fd_into_slab(WfEngine* eng, const char* path, int fd, uint64_t sz)
{
    return wf_read_source_fd_into_slab_ex(eng, path, fd, sz, NULL, 0u);
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static bool wf_load_source_buf_into_slab(WfEngine* eng, const char* path, const uint8_t* buf, uint64_t sz)
{
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_READ);
    bool ok = false;
    if (eng->src_arena != NULL)
    {
        wf_unmap_source(eng);
        const uint64_t map_len = (sz + 4095u) & ~UINT64_C(4095);
        eng->src_head_end = eng->static_front ? eng->vfs_base : eng->src_head_end;
        eng->src_piece = 0u;
        if ((eng->static_front ? sz + BUSTER_WF_FRONT_TEXT_BEHIND : map_len + 8192u) <= (uint64_t)eng->src_head_end)
        {
            // On 4 KiB pages the copy faults on each: two pages or more are mapped in one call first, as the header
            // arena is (wf_vfs_arena_alloc_cold).
            if (buf != eng->src_arena && eng->vfs_populate && sz >= 8192u)
            {
                (void)madvise(eng->src_arena, (size_t)map_len, BUSTER_WF_MADV_POPULATE_WRITE);
            }
            if (sz > 0u && buf != eng->src_arena)
            {
                memcpy(eng->src_arena, buf, (size_t)sz);
            }
            memset(eng->src_arena + sz, 0, 2u * BUSTER_WF_SRC_PAD);
            eng->src = eng->src_arena;
            eng->src_len = sz;
            eng->src_mapped_len = 0u;
            // The file's name comes right behind the text, mostly in its last page.
            eng->src_arena_used = (uint32_t)sz + 2u * BUSTER_WF_SRC_PAD;
            wf_init_src_frame_0(eng, path, sz);
            if (eng->static_front && eng->src_arena == wf_front_below(wf_static_front_of(eng)))
            {
                // A unit without headers makes its object right behind them.
                eng->src_head_end = (eng->src_arena_used + 16u + 63u) & ~63u;
                eng->elf_window = eng->src_arena + eng->src_head_end;
                eng->elf_window_cap = (uint32_t)sizeof(((WfFrontBelow*)0)->first) - eng->src_head_end;
                wf_elf_start(eng);
            }
            ok = true;
        }
    }
    wf_perf_pop(eng, prev_stg);
    return ok;
}

// NAME is a symbolic link: opens what it leads to.
BUSTER_WF_COLD_END
static long wf_open_link_cold(int dir_fd, const char* name, int flags, int mode, uint8_t* link)
{
    *link |= BUSTER_WF_IN_DOUBT;
    return wf_sys_openat_raw(dir_fd, name, flags, mode);
}

// Opens NAME with FLAGS. *LINK gets BUSTER_WF_IN_DOUBT if NAME is a symbolic link, which is followed. It takes no other call to
// learn that it isn't.
static inline __attribute__((always_inline)) int wf_open_noting_link(int dir_fd, const char* name, int flags, int mode, uint8_t* link)
{
    long raw = wf_sys_openat_raw(dir_fd, name, flags | O_NOFOLLOW, mode);
    if (BUSTER_UNLIKELY(raw == -ELOOP))
    {
        raw = wf_open_link_cold(dir_fd, name, flags, mode, link);
    }
    return raw >= 0 ? (int)raw : -1;
}

// A batch's sources come directory by directory: each opens through a cached descriptor of its directory, so the
// kernel walks one path component instead of the whole path. On musl's 1,336-unit batch this is 0.5% faster and on
// c-testsuite's 1.2% (#4961). Returns that descriptor and has *NAME at the name in it, or AT_FDCWD and leaves *NAME.
static inline __attribute__((always_inline)) int wf_source_dir(WfEngine* eng, const char* path, const char** name)
{
    int dfd = -1;
    const char* const slash = strrchr(path, '/');
    if (eng->batch_mode && slash != NULL && slash != path && slash[1] != '\0' && (size_t)(slash - path) < sizeof(eng->src_dir_path[0]))
    {
        const uint32_t dlen = (uint32_t)(slash - path);
        for (uint32_t i = 0u; i < 8u && dfd < 0; i += 1u)
        {
            if (eng->src_dir_fd[i] > 0 && eng->src_dir_len[i] == dlen && memcmp(eng->src_dir_path[i], path, dlen) == 0)
            {
                dfd = eng->src_dir_fd[i];
            }
        }
        if (dfd < 0)
        {
            char dir[sizeof(eng->src_dir_path[0]) + 1u];
            memcpy(dir, path, dlen);
            dir[dlen] = '\0';
            dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dfd == 0)
            {
                // Descriptor 0 marks an empty slot: give it back and open the source by its path.
                (void)close(dfd);
                dfd = -1;
            }
            if (dfd > 0)
            {
                const uint32_t slot = eng->src_dir_next & 7u;
                eng->src_dir_next += 1u;
                if (eng->src_dir_fd[slot] > 0)
                {
                    (void)close(eng->src_dir_fd[slot]);
                }
                eng->src_dir_fd[slot] = dfd;
                eng->src_dir_len[slot] = (uint16_t)dlen;
                memcpy(eng->src_dir_path[slot], path, dlen);
            }
        }
        *name = dfd > 0 ? slash + 1 : *name;
    }
    return dfd > 0 ? dfd : AT_FDCWD;
}

// Opens a unit's source, and notes whether its name may be another file's.
BUSTER_WF_COLD
static int wf_open_source_cold(WfEngine* eng, const char* path)
{
    const char* name = path;
    const int dfd = wf_source_dir(eng, path, &name);
    int fd = wf_open_noting_link(dfd, name, O_RDONLY, 0, &eng->in_doubt);
    eng->in_stream = false;
    if (fd < 0 && dfd != AT_FDCWD)
    {
        fd = wf_open_noting_link(AT_FDCWD, path, O_RDONLY, 0, &eng->in_doubt);
    }
    // One that didn't open has not shown that it is no link.
    eng->in_doubt |= fd < 0 ? BUSTER_WF_IN_DOUBT : 0u;
    return fd;
}

BUSTER_WF_COLD
static bool wf_read_source_into_slab(WfEngine* eng, const char* path)
{
    bool result = false;
    bool done = false;
    if (eng->src_arena != NULL)
    {
        const int fd = wf_open_source_cold(eng, path);
        if (fd >= 0)
        {
            if (!wf_path_is_special_input(path))
            {
                const uint32_t prev_stg = wf_perf_push(eng, WF_STG_READ);
                wf_unmap_source(eng);
                // #5247 Part 1: read up to 64 KiB directly without fstat; >99% of musl/Lua TUs finish in one call.
                const long raw = wf_read_input_at(fd, eng->src_arena, 65536u, 0u);
                if (raw >= 0 && raw < 65536)
                {
                    const uint64_t sz = (uint64_t)raw;
                    const uint64_t map_len = (sz + 4095u) & ~UINT64_C(4095);
                    memset(eng->src_arena + sz, 0, BUSTER_WF_SRC_PAD);
                    eng->src = eng->src_arena;
                    eng->src_len = sz;
                    eng->src_mapped_len = 0u;
                    eng->src_arena_used = (uint32_t)(map_len + 4096u);
                    wf_init_src_frame_0(eng, path, sz);
                    (void)close(fd);
                    wf_perf_pop(eng, prev_stg);
                    result = true;
                    done = true;
                }
                else if (raw == 65536)
                {
                    struct stat st;
                    const bool st_ok = (fstat(fd, &st) == 0);
                    wf_perf_pop(eng, prev_stg);
                    if (st_ok && S_ISREG(st.st_mode) && st.st_size >= 65536)
                    {
                        result = wf_read_source_fd_into_slab_ex(eng, path, fd, (uint64_t)st.st_size, eng->src_arena, 65536u);
                        done = true;
                    }
                    else if (st_ok)
                    {
                        const uint32_t stg2 = wf_perf_push(eng, WF_STG_READ);
                        result = wf_read_stream_into_slab_cold(eng, path, fd);
                        (void)close(fd);
                        wf_perf_pop(eng, stg2);
                        done = true;
                    }
                    else
                    {
                        (void)close(fd);
                    }
                }
                else
                {
                    result = raw == -ESPIPE && wf_read_stream_into_slab_cold(eng, path, fd);
                    done = result;
                    (void)close(fd);
                    wf_perf_pop(eng, prev_stg);
                }
            }
            else
            {
                struct stat st;
                if (fstat(fd, &st) == 0)
                {
                    if (S_ISREG(st.st_mode) && st.st_size > 0) // a file of /proc has none, whatever is in it
                    {
                        result = wf_read_source_fd_into_slab_ex(eng, path, fd, (uint64_t)st.st_size, NULL, 0u);
                        done = true;
                    }
                    else
                    {
                        const uint32_t prev_stg = wf_perf_push(eng, WF_STG_READ);
                        wf_unmap_source(eng);
                        result = wf_read_stream_into_slab_cold(eng, path, fd);
                        (void)close(fd);
                        wf_perf_pop(eng, prev_stg);
                        done = true;
                    }
                }
                else
                {
                    (void)close(fd);
                }
            }
        }
    }
    if (!done || !result)
    {
        if (eng->fail_reason == NULL)
        {
            eng->fail_reason = "cannot open or read source file";
        }
        result = false;
    }
    return result;
}

// Whether a name of N characters ends as those that outputs get in a run over several files, *.o and *.d: in any case, since
// a directory may not tell them apart.
static inline bool wf_is_like_output(const char* name, size_t n)
{
    const char last = n > 2u && name[n - 2u] == '.' ? (char)(name[n - 1u] | 0x20) : '\0';
    return last == 'o' || last == 'd';
}

// Notes who every input is, by a stat relative to its directory. None is opened for this before its turn: it may be a pipe
// whose writer waits for an earlier unit's object. One that can't be had, like all without memory, is asked again later.
BUSTER_WF_COLD_END
static void wf_note_inputs_cold(WfEngine* eng)
{
    const uint32_t count = eng->in_file_count;
    void* const map = mmap(NULL, ((size_t)count + 7u) / 8u * sizeof(__m512i), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    eng->in_ids = map != MAP_FAILED ? (uint64_t*)map : NULL;
    for (uint32_t i = 0u; i < count && eng->in_ids != NULL; i += 1u)
    {
        struct stat st;
        const char* name = eng->in_files[i];
        const int dfd = wf_source_dir(eng, name, &name);
        const bool known = wf_sys_call6(SYS_newfstatat, dfd, (long)name, (long)&st, 0, 0, 0) == 0;
        eng->in_ids[i] = known ? wf_file_id(&st) : 0u;
    }
}

// Reads the inputs' names: whether one is called like an output or is no ordinary path, so that it can't be told from one. A
// batch that reads its inputs ahead does this then.
BUSTER_WF_COLD_END
static void wf_read_input_names_cold(WfEngine* eng)
{
    eng->in_doubt = eng->in_doubt & (uint8_t)~BUSTER_WF_IN_NAMES_UNREAD;
    for (uint32_t i = 0u; i < eng->in_file_count; i += 1u)
    {
        const char* const path = eng->in_files[i];
        eng->in_doubt |= wf_is_like_output(path, strlen(path)) || wf_path_is_special_input(path) ? BUSTER_WF_IN_DOUBT : 0u;
    }
}

// Whether the file ST, which is at PATH, is an ELF file: an object of an earlier run then, and no source, which can't begin with
// those bytes. It is opened again, since outputs are opened to write. A depfile's bytes are text and prove nothing.
BUSTER_WF_COLD_END
static bool wf_is_elf_file_cold(const char* path, const struct stat* st)
{
    static const uint8_t elf[8] = { 0x7f, 'E', 'L', 'F', 2u, 1u, 1u, 0u };
    uint8_t old[8];
    const long fd = wf_sys_openat_raw(AT_FDCWD, path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK, 0);
    bool result = false;
    if (fd >= 0)
    {
        struct stat other;
        const bool same = fstat((int)fd, &other) == 0 && other.st_dev == st->st_dev && other.st_ino == st->st_ino;
        result = same && wf_read_input_at((int)fd, old, sizeof(old), 0u) == (long)sizeof(old) && memcmp(old, elf, sizeof(old)) == 0;
        (void)close((int)fd);
    }
    return result;
}

// wf_may_write_over's answer when it isn't plain. ST is NULL if fstat failed.
BUSTER_WF_COLD_END
static bool wf_ask_inputs_cold(WfEngine* eng, const struct stat* st, bool link, const WfOutput* output, const char* is_input, const char* may_be_input)
{
    WfSameFile result = WF_FILE_UNKNOWN;
    if (st != NULL)
    {
        result = WF_FILE_OTHER;
        if (S_ISREG(st->st_mode))
        {
            if ((eng->in_doubt & BUSTER_WF_IN_NAMES_UNREAD) != 0u)
            {
                wf_read_input_names_cold(eng);
            }
            const bool doubt = (eng->in_doubt & BUSTER_WF_IN_DOUBT) != 0u;
            bool later = (eng->in_doubt & BUSTER_WF_IN_LINKS_UNKNOWN) != 0u && (uint64_t)st->st_size != output->size;
            if (later && eng->in_ids == NULL && eng->in_looks < BUSTER_WF_IN_LOOKS)
            {
                // To look at one file is cheaper than to ask all inputs, unless many files have another length now.
                eng->in_looks += 1u;
                later = !wf_is_elf_file_cold(output->path, st);
            }
            const bool others = eng->in_file_count > 1u && (doubt || later || link || st->st_nlink > 1u);
            const bool own = eng->in_file != NULL && (doubt || (uint64_t)st->st_size == eng->src_len);
            result = own ? wf_is_file_cold(eng->in_file, st) : result;
            if (others && result == WF_FILE_OTHER)
            {
                if (eng->in_ids == NULL)
                {
                    wf_note_inputs_cold(eng);
                }
                result = wf_is_input_cold(eng, st);
            }
        }
    }
    if (result != WF_FILE_OTHER)
    {
        eng->fail_reason = result == WF_FILE_SAME ? is_input : may_be_input;
    }
    return result == WF_FILE_OTHER;
}

// Whether an output may be written over the existing file FD, which then doesn't take the place of a file to compile. LINK says
// that the output's own name is a symbolic link. Gives the file's status in ST, and the reason if it may not.
//
// What is known already rules nearly all out. The unit's own source has the size that was read. Another unit's source has this
// file's one name only if it is called like an output, or its name or the output's is a link; in_doubt has the first two, for
// the inputs opened so far. A later input can be a link to this output (#6541), and a pipe must not be opened early to find out.
// To ask them all takes 0.27 us each on the 9700X, 2.4% of c-testsuite's 220 files. So that waits for a file that isn't as long
// as OUTPUT, what will be written, and is no ELF file. The output of the same source and options is as long. A source that is
// exactly as long as the output that replaces it is still lost.
static inline __attribute__((always_inline)) bool wf_may_write_over(
    WfEngine* eng, int fd, bool link, struct stat* st, const WfOutput* output, const char* is_input, const char* may_be_input)
{
    const bool known = fstat(fd, st) == 0;
    const bool plain = known && (eng->in_doubt == 0u || (eng->in_doubt == BUSTER_WF_IN_LINKS_UNKNOWN && (uint64_t)st->st_size == output->size)) && !link && st->st_nlink == 1u && (uint64_t)st->st_size != eng->src_len;
    return BUSTER_LIKELY(plain) || wf_ask_inputs_cold(eng, known ? st : NULL, link, output, is_input, may_be_input);
}

// How the outputs of a directory are opened, by its count of files that were there. The first ones are tried as new (O_EXCL).
#define BUSTER_WF_OUT_OLD 2u    // two in a row were there: this one is asked for, or made
#define BUSTER_WF_OUT_THERE 3u  // ... and the directory isn't sticky: it is opened without O_CREAT
#define BUSTER_WF_OUT_STICKY 4u // it is, and the kernel may refuse another user's file to O_CREAT alone

// #5247 Part 2: open .o output via cached out_dir_fd and O_CREAT|O_EXCL fast path, switching to direct O_CREAT
// after two consecutive EEXIST hits in a directory so overwrite builds pay no wasted EEXIST probes. Without O_CREAT
// the kernel opens a file that is there in about 250 cycles less.
// A process that compiles one file has no hits to count. It opens the output with O_CREAT alone, as it does its depfile: the status of a new file
// costs 440 cycles more, and a probe for one that is there 2,000 (#4961).
BUSTER_WF_COLD
static int wf_open_elf_out_cold(WfEngine* eng, const char* out_path, bool* out_is_fresh, uint8_t* out_is_link)
{
    int dir_fd = AT_FDCWD;
    const char* rel_name = out_path;
    uint8_t* eexist_cnt = &eng->out_cwd_eexist;
    const char* const slash = strrchr(out_path, '/');
    if (eng->batch_mode && slash != NULL && slash != out_path && slash[1] != '\0' && (size_t)(slash - out_path) < sizeof(eng->out_dir_path[0]))
    {
        const uint32_t dlen = (uint32_t)(slash - out_path);
        int32_t slot = -1;
        for (uint32_t i = 0u; i < 8u && slot < 0; i += 1u)
        {
            if (eng->out_dir_fd[i] > 0 && eng->out_dir_len[i] == dlen && memcmp(eng->out_dir_path[i], out_path, dlen) == 0)
            {
                slot = (int32_t)i;
            }
        }
        if (slot < 0)
        {
            char dir[sizeof(eng->out_dir_path[0]) + 1u];
            memcpy(dir, out_path, dlen);
            dir[dlen] = '\0';
            int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dfd == 0)
            {
                (void)close(dfd);
                dfd = -1;
            }
            if (dfd > 0)
            {
                const uint32_t s = eng->out_dir_next & 7u;
                eng->out_dir_next += 1u;
                if (eng->out_dir_fd[s] > 0)
                {
                    (void)close(eng->out_dir_fd[s]);
                }
                eng->out_dir_fd[s] = dfd;
                eng->out_dir_len[s] = (uint16_t)dlen;
                eng->out_dir_eexist[s] = 0u;
                memcpy(eng->out_dir_path[s], out_path, dlen);
                slot = (int32_t)s;
            }
        }
        if (slot >= 0)
        {
            dir_fd = eng->out_dir_fd[slot];
            rel_name = slash + 1;
            eexist_cnt = &eng->out_dir_eexist[slot];
        }
        else
        {
            eexist_cnt = NULL;
        }
    }
    const bool skip_excl = !eng->batch_mode || (eexist_cnt != NULL && *eexist_cnt >= BUSTER_WF_OUT_OLD);
    int fd = -1;
    bool is_fresh = false;
    *out_is_link = 0u;
    if (!skip_excl)
    {
        const long raw = wf_sys_openat_raw(dir_fd, rel_name, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (raw >= 0)
        {
            fd = (int)raw;
            is_fresh = true;
            if (eexist_cnt != NULL)
            {
                *eexist_cnt = 0u;
            }
        }
        else if (raw == -EEXIST)
        {
            if (eexist_cnt != NULL && *eexist_cnt < BUSTER_WF_OUT_OLD)
            {
                *eexist_cnt += 1u;
            }
            fd = wf_open_noting_link(dir_fd, rel_name, O_WRONLY | O_CREAT, 0644, out_is_link);
        }
    }
    else
    {
        if (BUSTER_UNLIKELY(*eexist_cnt == BUSTER_WF_OUT_OLD))
        {
            struct stat dir;
            const bool known = (dir_fd == AT_FDCWD ? stat(".", &dir) : fstat(dir_fd, &dir)) == 0;
            *eexist_cnt = known && (dir.st_mode & S_ISVTX) == 0u ? BUSTER_WF_OUT_THERE : BUSTER_WF_OUT_STICKY;
        }
        const long raw = *eexist_cnt == BUSTER_WF_OUT_THERE ? wf_sys_openat_raw(dir_fd, rel_name, O_WRONLY | O_NOFOLLOW, 0) : -1;
        *eexist_cnt = raw == -ENOENT ? 0u : *eexist_cnt;
        fd = raw >= 0 ? (int)raw : wf_open_noting_link(dir_fd, rel_name, O_WRONLY | O_CREAT, 0644, out_is_link);
    }
    *out_is_fresh = is_fresh;
    return fd;
}

#if BUSTER_WF_ENABLE_TRACE
// Test hook: write exactly LIMIT bytes across the direct spans so short-write recovery runs deterministically.
static long wf_test_short_writev_cold(int fd, const struct iovec* vec, uint32_t nvec, uint32_t limit)
{
    uint32_t left = limit;
    long total = 0;
    for (uint32_t vi = 0u; vi < nvec && left != 0u; vi += 1u)
    {
        const uint32_t len = vec[vi].iov_len < (size_t)left ? (uint32_t)vec[vi].iov_len : left;
        long w = 0;
        do
        {
            w = wf_sys_write_raw(fd, vec[vi].iov_base, (size_t)len);
        }
        while (w == -EINTR);
        if (w <= 0)
        {
            break;
        }
        total += w;
        left -= (uint32_t)w;
        if ((uint32_t)w < len)
        {
            break;
        }
    }
    return total;
}
#endif

BUSTER_WF_COLD
static bool wf_write_elf_file(WfEngine* eng, const char* out_path)
{
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_ELF_WRITE);
    bool ok = false;
    bool done = eng->failed;
    if (!done && eng->elf_map != NULL && eng->elf_map_built && eng->elf_map_path != NULL && out_path != NULL &&
        strcmp(eng->elf_map_path, out_path) == 0)
    {
        ok = true;
        done = true;
        if (eng->elf_map_keep_alive)
        {
            if (eng->elf_map_fd >= 0)
            {
                if (close(eng->elf_map_fd) != 0)
                {
                    ok = false;
                }
                eng->elf_map_fd = -1;
            }
        }
        else
        {
            if (munmap(eng->elf_map, (size_t)eng->elf_map_cap) != 0)
            {
                ok = false;
            }
            eng->elf_map = NULL;
            if (eng->elf_map_fd >= 0)
            {
                if (close(eng->elf_map_fd) != 0)
                {
                    ok = false;
                }
                eng->elf_map_fd = -1;
            }
            eng->elf_map_path = NULL;
            eng->elf_map_cap = 0u;
            eng->elf_map_mapped_end = 0u;
            eng->elf_map_file_size = 0u;
            eng->elf_map_pop_end = 0u;
            eng->elf_map_built = false;
            eng->elf_map_keep_alive = false;
            eng->elf_map_oversized = false;
            if (eng->elf_slab_out != NULL)
            {
                eng->elf_out = eng->elf_slab_out;
                eng->text = eng->elf_slab_out + 64u;
                eng->text_cap = BUSTER_WF_TEXT_MOST;
            }
        }
    }
    const bool is_stdout = (out_path != NULL && strcmp(out_path, "-") == 0);
    if (!done && out_path != NULL)
    {
        bool is_fresh = false;
        uint8_t is_link = 0u;
        const int fd = is_stdout ? STDOUT_FILENO : wf_open_elf_out_cold(eng, out_path, &is_fresh, &is_link);
        if (fd >= 0)
        {
            // Fresh O_EXCL files start at size 0 (zero fstat, zero ftruncate). Existing files are written over in
            // place and cut only if longer: ftruncate to a regular file's own size still walks its pages (#4961).
            bool cut = false;
            ok = true;
            if (!is_stdout && !is_fresh)
            {
                struct stat before;
                const WfOutput output = { .path = out_path, .size = eng->elf_out_size };
                ok = wf_may_write_over(eng, fd, is_link != 0u, &before, &output, "the output file is an input file", "cannot tell whether the output file is an input file");
                cut = ok && S_ISREG(before.st_mode) && (uint64_t)before.st_size > eng->elf_out_size;
            }
            uint32_t sent = 0u;
            const bool mapped = eng->elf_map != NULL;
            const bool direct_rodata = wf_elf_section_direct(eng, mapped, eng->rodata_used);
            const bool direct_tdata = wf_elf_section_direct(eng, mapped, eng->tdata_used);
            if (ok && (eng->elf_data_off != 0u || direct_rodata || direct_tdata))
            {
                // Up to three section slabs replace spans of elf_out; each can add a prefix and the slab, plus the
                // final suffix: 2 * 3 + 1 spans. Large sections stay in their slabs until the writev (#5238).
                const uint32_t sec_off[3] = {
                    wf_elf_rodata_offset(eng),
                    eng->elf_data_off != 0u ? eng->elf_data_off : wf_elf_data_offset(eng),
                    wf_elf_tdata_offset(eng),
                };
                const uint32_t sec_len[3] = {
                    direct_rodata ? eng->rodata_used : 0u,
                    eng->elf_data_off != 0u ? eng->data_used : 0u,
                    direct_tdata ? eng->tdata_used : 0u,
                };
                uint8_t* const sec_src[3] = { eng->rodata, eng->data_sec, eng->tdata };
                struct iovec vec[7];
                uint32_t nvec = 0u;
                uint32_t cursor = 0u;
                for (uint32_t si = 0u; si < 3u; si += 1u)
                {
                    const uint32_t len = sec_len[si];
                    if (len != 0u)
                    {
                        const uint32_t off = sec_off[si];
                        if (off > cursor)
                        {
                            vec[nvec].iov_base = eng->elf_out + cursor;
                            vec[nvec].iov_len = off - cursor;
                            nvec += 1u;
                        }
                        vec[nvec].iov_base = sec_src[si];
                        vec[nvec].iov_len = len;
                        nvec += 1u;
                        cursor = off + len;
                    }
                }
                if (cursor < eng->elf_out_size)
                {
                    vec[nvec].iov_base = eng->elf_out + cursor;
                    vec[nvec].iov_len = eng->elf_out_size - cursor;
                    nvec += 1u;
                }
                long w = 0;
#if BUSTER_WF_ENABLE_TRACE
                if (wf_test_short_write != 0u)
                {
                    w = wf_test_short_writev_cold(fd, vec, nvec, wf_test_short_write);
                }
                else
#endif
                {
                    do
                    {
                        w = wf_sys_writev_raw(fd, vec, (int)nvec);
                    }
                    while (w == -EINTR);
                }
                ok = w > 0;
                if (ok)
                {
                    sent = (uint32_t)w;
                    // A short write can end in any span: materialize every direct slab in elf_out and write the rest
                    // from the contiguous image.
                    if (sent < cursor)
                    {
                        for (uint32_t si = 0u; si < 3u; si += 1u)
                        {
                            if (sec_len[si] != 0u)
                            {
                                memcpy(eng->elf_out + sec_off[si], sec_src[si], sec_len[si]);
                            }
                        }
                    }
                }
            }
            while (ok && sent < eng->elf_out_size)
            {
                const long w = wf_sys_write_raw(fd, eng->elf_out + sent, (size_t)(eng->elf_out_size - sent));
                if (w == -EINTR)
                {
                    continue;
                }
                if (w <= 0)
                {
                    ok = false;
                    break;
                }
                sent += (uint32_t)w;
            }
            if (cut && ok && ftruncate(fd, (off_t)eng->elf_out_size) != 0)
            {
                struct stat st;
                if (fstat(fd, &st) != 0 || S_ISREG(st.st_mode))
                {
                    ok = false;
                }
            }
            if (!is_stdout && close(fd) != 0)
            {
                ok = false;
            }
        }
    }
    wf_perf_pop(eng, prev_stg);
    return ok;
}

// Pushes a `-include` file. As clang and gcc, a relative name is looked for in the working directory and then in the
// include directories, not beside the unit, and a file that can't be found or opened fails the unit (#6303).
BUSTER_WF_COLD
static void wf_push_cli_include_cold(WfEngine* eng, const char* name)
{
    char resolved[4096]; // the longest path that opens: a cut one could name another file
    uint32_t dir_idx = UINT32_MAX;
    const char* path = name;
#if BUSTER_WF_DAEMON
    if (eng->daemon_watch != NULL)
    {
        wf_daemon_watch_note_path(eng->daemon_watch, name);
    }
#endif
    bool found = access(name, R_OK) == 0 && !wf_pp_is_directory_cold(name);
    if (!found && name[0] != '/')
    {
        // Without a current file's path, the search starts at the include directories.
        WfIncFrame* const cur = &eng->inc_stack[eng->inc_depth];
        const uint32_t path_len = cur->file_path_len;
        cur->file_path_len = 0u;
        found = wf_pp_resolve_include_cold(eng, name, false, false, resolved, (uint32_t)sizeof(resolved), &dir_idx);
        cur->file_path_len = path_len;
        path = resolved;
    }
    if (found)
    {
        const uint32_t prev_depth = eng->inc_depth;
        eng->lex_pos = wf_pp_push_file_by_path_cold(eng, path, dir_idx, eng->lex_pos);
        if (!eng->failed && eng->inc_depth > prev_depth)
        {
            // Each -include file is included directly at level 1, even when several are queued on inc_stack.
            eng->inc_stack[eng->inc_depth].include_level = 1u;
        }
    }
    else
    {
        wf_fail_named_cold(eng, name, " file not found");
    }
}

BUSTER_WF_COLD
static void wf_prepare_unit_cold(WfEngine* eng)
{
    if (BUSTER_UNLIKELY(eng->dep_track))
    {
        (void)wf_dep_ensure_cold(eng);
    }
    {
        // wf_unit_resolve_unity_cold reads the unit's own text at its first lowered tile, after lexing has.
        const uint64_t unit_len = (uint64_t)eng->cur_src_end - (uint64_t)eng->cur_src_start;
        eng->unit_text_start = eng->cur_src_start;
        eng->unit_text_len = (uint32_t)(unit_len < 65536u ? unit_len : 65536u);
        eng->unity_checked = false;
        eng->lazy_static_fns = false;
        eng->tile_data_packed = false;
    }
    if (eng->batch_mode)
    {
        wf_pp_init_sys_dirs_cold(eng);
    }
    {
        // The directory kinds and C edition/strictness change header lookup and trigraph replacement, so they key the VFS too (#5301, #6740).
        const uint64_t dir_kinds = (uint64_t)eng->inc_quote_count | ((uint64_t)eng->inc_isystem_count << 16) |
                                   ((uint64_t)eng->inc_after_count << 32) | ((uint64_t)wf_c_std_effective(eng->pp_c_std) << 48) |
                                   ((uint64_t)eng->pp_strict_ansi << 56);
        uint64_t vprint = (((uint64_t)eng->inc_dir_count << 1) | UINT64_C(1)) ^ (dir_kinds * UINT64_C(0x9e3779b97f4a7c15));
        for (uint32_t d = 0u; d < eng->inc_dir_count; d += 1u)
        {
            vprint = (vprint ^ (uint64_t)(uintptr_t)eng->inc_dirs[d]) * UINT64_C(0x9e3779b97f4a7c15);
        }
        vprint |= UINT64_C(1);
        if (BUSTER_UNLIKELY(vprint != eng->vfs_inc_print || eng->vfs_inc_hash == 0u))
        {
            uint64_t vh = (UINT64_C(0xcbf29ce484222325) ^ (uint64_t)eng->inc_dir_count) ^ (dir_kinds * UINT64_C(0x100000001b3));
            for (uint32_t d = 0u; d < eng->inc_dir_count; d += 1u)
            {
                const char* const ds = eng->inc_dirs[d];
                if (ds != NULL)
                {
                    for (const uint8_t* p = (const uint8_t*)ds; *p != 0u; p += 1u)
                    {
                        vh = (vh ^ (uint64_t)*p) * UINT64_C(0x100000001b3);
                    }
                }
                vh = (vh ^ UINT64_C(0xff)) * UINT64_C(0x100000001b3);
            }
            eng->vfs_inc_print = vprint;
            if (vh != eng->vfs_inc_hash)
            {
                if (eng->vfs_count != 0u)
                {
                    eng->vfs_count = 0u;
                    memset(eng->vfs_cr_done, 0, sizeof(eng->vfs_cr_done));
                    // A batch starts again behind its tables, of which some may stand between the headers. What is there is text, not
                    // zeros. A file alone comes here for a second look (wf_diag_compile), and what the first one made stays.
                    if (eng->batch_mode)
                    {
                        eng->vfs_dirty = eng->vfs_used > eng->vfs_dirty ? eng->vfs_used : eng->vfs_dirty;
                        eng->vfs_used = eng->vfs_floor;
                    }
                    memset(eng->vfs_ht, 0, ((size_t)eng->vfs_ht_mask + 1u) * sizeof(uint16_t));
                    memset(eng->vfs_ino_ht, 0, ((size_t)eng->vfs_ht_mask + 1u) * sizeof(uint16_t));
                }
                if (eng->src_arena != NULL && eng->src_map_limit < (uint32_t)eng->src_arena_cap)
                {
                    (void)mmap(eng->src_arena + eng->src_map_limit, (size_t)(eng->src_arena_cap - eng->src_map_limit),
                               PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
                    eng->src_map_limit = (uint32_t)eng->src_arena_cap;
                }
                eng->vfs_inc_hash = vh;
                wf_hdr_pool_reset_cold(eng);
                if (eng->predef_snap != NULL && eng->predef_snap->valid)
                {
                    eng->predef_snap->valid = false;
                    if (eng->pp_predefs_seeded)
                    {
                        wf_engine_reset_warm(eng);
                    }
                }
            }
        }
    }
    if (BUSTER_UNLIKELY(eng->pp_predefs_seeded && eng->predef_snap != NULL && eng->predef_snap->valid &&
                        eng->predef_snap->cfg_hash != wf_predef_cfg_hash_cold(eng)))
    {
        eng->predef_snap->valid = false;
        wf_engine_reset_warm(eng);
    }
    if (!eng->pp_predefs_seeded)
    {
        wf_pp_seed_predefines_cold(eng);
        eng->pp_predefs_seeded = true;
        if ((eng->batch_mode || eng->warm_reset_count >= 1u) && eng->predef_snap != NULL && !eng->predef_snap->valid)
        {
            wf_predef_snap_capture_cold(eng, wf_predef_cfg_hash_cold(eng));
        }
    }
    if (eng->batch_mode && !eng->batch_ident_persist && eng->predef_snap != NULL && eng->predef_snap->valid)
    {
        eng->batch_ident_persist = true;
        eng->batch_ident_epoch += 1u;
        if (eng->id_lazy_mode == 0u)
        {
            for (uint32_t m = 1u; m <= eng->macro_count; m += 1u)
            {
                const uint32_t mid_id = eng->macro_ident_id[m];
                if (mid_id >= 1u && mid_id < BUSTER_WF_MAX_IDENTS)
                {
                    wf_caches_install_baked(eng, wf_ident_ptr(eng, mid_id), (uint32_t)eng->ident_str_len[mid_id],
                                            mid_id, WF_TOK_MACRO_IDENT);
                }
            }
        }
    }
    if (eng->id_lazy_mode != 0u && (eng->batch_mode || eng->is_unity || eng->src_len >= 16384u))
    {
        if (eng->pp_baked_lazy)
        {
            wf_materialize_baked_pp_cold(eng);
        }
        wf_populate_t1_l2_from_pool_cold(eng, eng->ident_count);
    }
    eng->lex_pos = (uint64_t)eng->cur_src_start;
    eng->pp_has_unit_time = false;
    eng->sde_state = BUSTER_WF_SDE_UNCHECKED;
    eng->pp_pragma_pending = false;
    eng->pp_allowed = eng->allowed_conversions;
    eng->pp_allowed_sp = 0u;
    eng->own_text.known = false;
    eng->saw_stray = false;
    eng->lex_hash_pos = 0u;
    eng->pragma_weak_count = 0u;
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    eng->pp_if_depth = 0u;
    eng->pp_deferred_macro = false;
    eng->pp_deferred_pos = 0u;
    eng->pp_spill_head = 0u;
    eng->pp_spill_tail = 0u;
    eng->pp_spill_defer_off = UINT32_MAX;
    eng->hdr_rec_active = false;
    eng->hdr_rec = NULL;
    eng->hdr_replay_var = NULL;
    eng->late_on = eng->late_cap != 0u && !eng->batch_mode && !eng->batch_ident_persist && !eng->pipe_mode;
    if (eng->late_count != 0u)
    {
        memset(eng->late_rows, 0, ((size_t)eng->late_row_mask + 1u) * 64u);
        eng->late_count = 0u;
        eng->late_live = 0u;
    }
    eng->tile->dyn_line_count = 0u;
    eng->names_in_src = !eng->batch_mode && !eng->batch_ident_persist && eng->src_arena_cap <= BUSTER_WF_IDENT_SRC_BIT;
    if (eng->names_in_src)
    {
        eng->t1s_dirty_count = 2049u; // no unit follows as a rule: the sets in use need no list
    }
#if BUSTER_WF_ENABLE_TRACE
    eng->trace_on = (eng->census != NULL || eng->rec != NULL) ? 1u : 0u;
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        eng->census->units += 1u;
        eng->census->src_bytes += eng->src_len;
    }
    if (BUSTER_UNLIKELY(eng->rec != NULL))
    {
        eng->rec->cur_i64_base = eng->rec->i64_count;
        eng->rec->cur_f64_base = eng->rec->f64_count;
    }
#endif
    if (eng->cli_include_count != 0u && eng->pp_baked_lazy)
    {
        wf_materialize_baked_pp_cold(eng);
    }
    for (int32_t ci = (int32_t)eng->cli_include_count - 1; ci >= 0; ci -= 1)
    {
        wf_push_cli_include_cold(eng, eng->cli_includes[ci]);
    }
#if BUSTER_WF_CXX
    cxx_push_command_text(eng);
#endif
}

static inline uint32_t wf_drain_pp_spill(WfEngine* eng, uint32_t fill, uint32_t max_fill, uint32_t* pending_exp_io)
{
    WfTile* const tile = eng->tile;
    while (eng->pp_spill_head < eng->pp_spill_tail && fill < max_fill)
    {
        if (eng->pp_spill_head == eng->pp_spill_defer_off)
        {
            eng->pp_deferred_macro = true;
            eng->pp_deferred_pos = fill;
            *pending_exp_io = fill;
            eng->pp_spill_defer_off = UINT32_MAX;
        }
        const WfPpTok t = eng->pp_spill[eng->pp_spill_head++];
        if (BUSTER_UNLIKELY(eng->pp_deferred_macro && t.src_off != 0u))
        {
            wf_tile_record_dyn_line_cold(eng, fill, t.src_off);
        }
        tile->kind[fill] = t.kind;
        tile->data[fill] = t.data;
        if (t.kind == WF_TOK_FLOAT)
        {
            tile->saw_float = true;
        }
        fill += 1u;
    }
    if (eng->pp_spill_head == eng->pp_spill_tail)
    {
        eng->pp_spill_head = 0u;
        eng->pp_spill_tail = 0u;
        eng->pp_spill_defer_off = UINT32_MAX;
    }
    if (!eng->pp_deferred_macro)
    {
        *pending_exp_io = fill;
    }
    tile->count = fill;
    return fill;
}

// Run Stages 1-3 (Front-end: Lex + Intern + PP + Structure) only — useful for measuring real sqlite3.c front-end ceiling!
BUSTER_MAYBE_UNUSED
static bool wf_run_frontend_only(WfEngine* eng, bool timed)
{
    wf_prepare_unit_cold(eng);
    uint32_t fill = 0u;
    uint32_t pending_exp = 0u;
    while (!eng->failed)
    {
        if (eng->pp_spill_head < eng->pp_spill_tail)
        {
            fill = wf_drain_pp_spill(eng, fill, 22528u, &pending_exp);
            if (!eng->pp_deferred_macro && fill > 0u)
            {
                eng->tile->count = fill;
                wf_structure_tile(eng);
                fill = 0u;
                pending_exp = 0u;
            }
            continue;
        }
        while (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth > 0u)
        {
            (void)wf_pp_pop_include_cold(eng);
        }
        if (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u)
        {
            wf_cond_check_eof(eng);
            break;
        }

        const uint32_t prev_fill = fill;
        const uint64_t t0 = timed ? wf_now_ns() : 0u;
        const uint32_t n = wf_lex_tile(eng, fill, 22528u);
        const uint64_t t1 = timed ? wf_now_ns() : 0u;
        if (timed)
        {
            eng->stats.lex_ns += t1 - t0;
        }
        if (BUSTER_UNLIKELY(eng->hdr_replay_var != NULL))
        {
            const WfHdrVariant* const rv = eng->hdr_replay_var;
            eng->hdr_replay_var = NULL;
            const uint64_t tr0 = timed ? wf_now_ns() : 0u;
            fill = wf_hdr_apply_replay_cold(eng, rv, fill);
            const uint64_t tr1 = timed ? wf_now_ns() : 0u;
            if (timed)
            {
                eng->stats.pp_ns += tr1 - tr0;
            }
            if (fill > 0u)
            {
                eng->tile->count = fill;
                wf_structure_tile(eng);
                if (timed)
                {
                    eng->stats.struct_ns += wf_now_ns() - tr1;
                }
                fill = 0u;
            }
            pending_exp = 0u;
            eng->tile->dyn_line_count = 0u;
            continue;
        }
        if (n > fill)
        {
            wf_intern_tile(eng, fill);
            const uint64_t t2 = timed ? wf_now_ns() : 0u;
            if (timed)
            {
                eng->stats.intern_ns += t2 - t1;
            }
            const bool chunk_eof = (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);
            fill = wf_pp_expand_tile(eng, pending_exp, chunk_eof);
            const uint64_t t2b = timed ? wf_now_ns() : 0u;
            if (timed)
            {
                eng->stats.pp_ns += t2b - t2;
            }
            if (BUSTER_UNLIKELY(eng->hdr_rec_active))
            {
                if (eng->pp_deferred_macro || eng->pp_spill_head < eng->pp_spill_tail)
                {
                    wf_hdr_rec_abort_cold(eng);
                }
                else
                {
                    wf_hdr_rec_capture_tokens_cold(eng, prev_fill, fill);
                }
            }
            if (eng->pp_deferred_macro)
            {
                pending_exp = eng->pp_deferred_pos;
            }
            else
            {
                eng->tile->count = fill;
                wf_structure_tile(eng);
                const uint64_t t3 = timed ? wf_now_ns() : 0u;
                if (timed)
                {
                    eng->stats.struct_ns += t3 - t2b;
                }
                fill = 0u;
                pending_exp = 0u;
                eng->tile->dyn_line_count = 0u;
            }
        }
    }
    return !eng->failed;
}

#if BUSTER_WF_ENABLE_TRACE
BUSTER_WF_COLD static void wf_rec_unit_finalize_cold(WfEngine* eng);
#endif

// ---------------------------------------------------------------------------
// Optional 2-thread tile pipeline (--wf-pipe, #5066):
// Tile 0 runs on the main thread (single-tile TUs never spawn a thread).
// For multi-tile TUs on >= 2 CPUs, a dedicated frontend thread runs
// LEX + INTERN + PP ahead of the main backend thread through a 4-slot ring.
// ---------------------------------------------------------------------------

#define BUSTER_WF_PIPE_SLOTS 4u
#define BUSTER_WF_PIPE_SPINS 128u

typedef struct WfPipeSlot WfPipeSlot;
struct WfPipeSlot
{
    uint8_t* kind;
    uint32_t* data;
    uint64_t* f64_pool;
    uint64_t* f64_src;
    uint8_t* f64_kind;
    uint16_t* f64_ld_hi;
    uint32_t count;
    uint32_t i64_count;
    uint32_t f64_count;
    uint32_t f128_count;
    uint32_t ident_count;
    bool saw_float;
    bool failed;
    bool last;
    const char* fail_reason;
};

typedef struct WfPipe WfPipe;
struct WfPipe
{
    _Alignas(128) uint32_t published;
    _Alignas(128) uint32_t consumed;
    _Alignas(128) uint32_t be_abort;
    pthread_mutex_t lock; // who holds it has the tables of names
    uint32_t chunk_target;
    uint32_t init_defer_n;
    bool timed;
    WfPipeSlot slots[BUSTER_WF_PIPE_SLOTS];
    uint8_t* fe_alt_kind;
    uint32_t* fe_alt_data;
    WfEngine fe_eng;
    WfTileMemory fe_tile;
    uint8_t slot_kind[BUSTER_WF_PIPE_SLOTS][BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint32_t slot_data[BUSTER_WF_PIPE_SLOTS][BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
};

static inline void wf_pipe_wait_for(uint32_t* word, uint32_t need)
{
    bool done = false;
    for (uint32_t spin = 0u; spin < BUSTER_WF_PIPE_SPINS; spin += 1u)
    {
        const uint32_t v = __atomic_load_n(word, __ATOMIC_ACQUIRE);
        if ((v >> 1) >= need)
        {
            done = true;
            break;
        }
        _mm_pause();
    }
    if (!done)
    {
        for (;;)
        {
            uint32_t v = __atomic_load_n(word, __ATOMIC_ACQUIRE);
            if ((v >> 1) >= need)
            {
                break;
            }
            if ((v & 1u) == 0u)
            {
                if (!__atomic_compare_exchange_n(word, &v, v | 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                {
                    continue;
                }
                v |= 1u;
            }
            (void)syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, v, NULL, NULL, 0);
        }
    }
}

static inline void wf_pipe_advance(uint32_t* word, uint32_t next_count)
{
    const uint32_t old = __atomic_exchange_n(word, next_count << 1, __ATOMIC_RELEASE);
    if (BUSTER_UNLIKELY((old & 1u) != 0u))
    {
        (void)syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
    }
}

static inline void wf_pipe_pad_arenas(WfEngine* fe)
{
    // >=64B gap + 64B cache-line alignment between consecutive published tiles (zero false sharing & TSan-safe 64B SIMD reads).
    const uint32_t sa = (fe->src_arena_used + 127u) & ~63u;
    if (sa <= fe->src_map_limit)
    {
        fe->src_arena_used = sa;
    }
    const uint32_t rb = (fe->raw_byte_buf_used + 127u) & ~63u;
    if (rb <= fe->raw_byte_buf_cap)
    {
        fe->raw_byte_buf_used = rb;
    }
}

static bool wf_pipe_has_two_cpus(void)
{
    bool result;
    uint64_t bits[16];
    memset(bits, 0, sizeof(bits));
    const long n = syscall(SYS_sched_getaffinity, 0, (size_t)sizeof(bits), bits);
    if (n <= 0)
    {
        result = false;
    }
    else
    {
        uint32_t cnt = 0u;
        const uint32_t words = (uint32_t)((size_t)n / sizeof(uint64_t));
        for (uint32_t i = 0u; i < words && i < 16u; i += 1u)
        {
            cnt += (uint32_t)__builtin_popcountll(bits[i]);
        }
        result = cnt >= 2u;
    }
    return result;
}

BUSTER_WF_COLD
static void* wf_pipe_fe_thread(void* arg)
{
    WfPipe* const pipe = (WfPipe*)arg;
    WfEngine* const fe = &pipe->fe_eng;
    WfTile* const tile = &pipe->fe_tile.tile;
    const uint32_t cur_target = pipe->chunk_target;
    const uint32_t defer_cap = BUSTER_WF_TILE_MAX - 4096u;
    const bool timed = pipe->timed;

    uint32_t seq = 0u;
    uint32_t carry_defer_n = pipe->init_defer_n;
    for (;;)
    {
        if (seq >= BUSTER_WF_PIPE_SLOTS)
        {
            wf_pipe_wait_for(&pipe->consumed, seq + 1u - BUSTER_WF_PIPE_SLOTS);
        }
        if (__atomic_load_n(&pipe->be_abort, __ATOMIC_ACQUIRE) != 0u)
        {
            break;
        }

        (void)pthread_mutex_lock(&pipe->lock);
        WfPipeSlot* const s = &pipe->slots[seq & (BUSTER_WF_PIPE_SLOTS - 1u)];
        tile->kind = s->kind;
        tile->data = s->data;
        tile->alt_kind = pipe->fe_alt_kind;
        tile->alt_data = pipe->fe_alt_data;
        tile->saw_float = false;

        uint32_t fill = 0u;
        uint32_t pending_exp = 0u;
        if (carry_defer_n > 0u)
        {
            for (uint32_t di = 0u; di < carry_defer_n; di += 1u)
            {
                tile->kind[di] = fe->pp_work_out[di].kind;
                tile->data[di] = fe->pp_work_out[di].data;
            }
            fill = carry_defer_n;
            pending_exp = 0u;
            fe->pp_deferred_macro = true;
            fe->pp_deferred_pos = 0u;
            carry_defer_n = 0u;
        }
        else
        {
            fe->pp_deferred_macro = false;
            fe->pp_deferred_pos = 0u;
            tile->dyn_line_count = 0u;
        }

        while (!fe->failed)
        {
            if (fe->pp_spill_head < fe->pp_spill_tail)
            {
                const uint32_t cap = fe->pp_deferred_macro ? defer_cap : cur_target;
                if (fill >= cap)
                {
                    break;
                }
                fill = wf_drain_pp_spill(fe, fill, cap, &pending_exp);
                if (fe->pp_spill_head < fe->pp_spill_tail)
                {
                    break;
                }
            }
            while (fe->lex_pos >= (uint64_t)fe->cur_src_end && fe->inc_depth > 0u && fe->inc_cont[fe->inc_depth].var_plus1 == 0u)
            {
                (void)wf_pp_pop_include_cold(fe);
            }
            const bool at_eof = (fe->lex_pos >= (uint64_t)fe->cur_src_end && fe->inc_depth == 0u);
            if (at_eof)
            {
                wf_cond_check_eof(fe);
                break;
            }
            if (!fe->pp_deferred_macro && fill >= cur_target)
            {
                break;
            }
            if (fill >= defer_cap)
            {
                break;
            }

            const uint32_t lex_cap = fe->pp_deferred_macro ? defer_cap : cur_target;
            const bool use_raw = (BUSTER_WF_PP_SUBTILE_CAP != 0u && fe->has_macros && !fe->pp_deferred_macro &&
                                  ((uint64_t)fe->cur_src_end - fe->lex_pos >= 4096u || fe->inc_depth != 0u));
            uint8_t* const out_k = tile->kind;
            uint32_t* const out_d = tile->data;
            uint32_t raw_end = 0u;
            uint32_t n = fill;
            const uint64_t t0 = timed ? wf_now_ns() : 0u;
            if (use_raw)
            {
                const uint32_t room = lex_cap - fill;
                const uint32_t raw_cap = room < BUSTER_WF_PP_SUBTILE_CAP ? room : BUSTER_WF_PP_SUBTILE_CAP;
                tile->kind = tile->alt_kind;
                tile->data = tile->alt_data;
                raw_end = wf_lex_tile(fe, 0u, raw_cap);
            }
            else
            {
                const uint32_t sub_cap = (BUSTER_WF_PP_SUBTILE_CAP != 0u && fe->has_macros && fill + BUSTER_WF_PP_SUBTILE_CAP < lex_cap)
                                             ? (fill + BUSTER_WF_PP_SUBTILE_CAP) : lex_cap;
                n = wf_lex_tile(fe, fill, sub_cap);
            }
            const uint64_t t1 = timed ? wf_now_ns() : 0u;
            if (timed)
            {
                fe->stats.lex_ns += t1 - t0;
            }

            if (use_raw ? (raw_end > 0u) : (n > fill))
            {
                if (use_raw)
                {
                    wf_intern_tile(fe, 0u);
                    raw_end = tile->count;
                    tile->kind = out_k;
                    tile->data = out_d;
                }
                else
                {
                    wf_intern_tile(fe, fill);
                }
                const uint64_t t2 = timed ? wf_now_ns() : 0u;
                if (timed)
                {
                    fe->stats.intern_ns += t2 - t1;
                }

                const bool chunk_eof = (fe->lex_pos >= (uint64_t)fe->cur_src_end && fe->inc_depth == 0u);
                if (use_raw)
                {
                    fill = wf_pp_expand_raw_to_tile(fe, tile->alt_kind, tile->alt_data, raw_end, 0u, fill, fill, chunk_eof);
                }
                else
                {
                    fill = wf_pp_expand_tile(fe, pending_exp, chunk_eof);
                }
                const uint64_t t2b = timed ? wf_now_ns() : 0u;
                if (timed)
                {
                    fe->stats.pp_ns += t2b - t2;
                }

                if (fe->pp_deferred_macro)
                {
                    pending_exp = fe->pp_deferred_pos;
                }
                else
                {
                    pending_exp = fill;
                    tile->dyn_line_count = 0u;
                }
            }
            else
            {
                if (use_raw)
                {
                    tile->kind = out_k;
                    tile->data = out_d;
                    tile->count = fill;
                }
                if (fe->lex_stopped_at_dir)
                {
                    break;
                }
            }
        }

        // A spill can still hold the header's final macro name. Drain it before popping the header (#5717).
        if (!fe->failed && fe->pp_spill_head == fe->pp_spill_tail)
        {
            while (fe->lex_pos >= (uint64_t)fe->cur_src_end && fe->inc_depth > 0u && fe->inc_cont[fe->inc_depth].var_plus1 == 0u)
            {
                (void)wf_pp_pop_include_cold(fe);
            }
        }
        const bool true_eof = !fe->failed && (fe->pp_spill_head == fe->pp_spill_tail) &&
                              (fe->lex_pos >= (uint64_t)fe->cur_src_end && fe->inc_depth == 0u);

        if (true_eof && fe->pp_deferred_macro && pending_exp < fill)
        {
            const uint64_t t0 = timed ? wf_now_ns() : 0u;
            tile->count = fill;
            fill = wf_pp_expand_tile(fe, pending_exp, true);
            if (timed)
            {
                fe->stats.pp_ns += wf_now_ns() - t0;
            }
            pending_exp = fill;
            tile->dyn_line_count = 0u;
        }

        const bool has_defer = !fe->failed && fe->pp_deferred_macro && fe->pp_deferred_pos < fill;
        const uint32_t lower_end = has_defer ? fe->pp_deferred_pos : fill;
        const uint32_t defer_n = fill - lower_end;
        if (BUSTER_UNLIKELY(fe->saw_stray && lower_end > 0u))
        {
            wf_reject_stray_tile_cold(fe, tile, lower_end);
        }

        if (!fe->failed && fill > 0u && lower_end == 0u && !true_eof)
        {
            wf_fail_cold(fe, "deferred macro invocation exceeds tile capacity");
        }
        if (!fe->failed && defer_n > 0u)
        {
            for (uint32_t di = 0u; di < defer_n; di += 1u)
            {
                fe->pp_work_out[di].kind = tile->kind[lower_end + di];
                fe->pp_work_out[di].data = tile->data[lower_end + di];
            }
            if (tile->dyn_line_count > 0u)
            {
                uint32_t dw = 0u;
                for (uint32_t dk = 0u; dk < tile->dyn_line_count; dk += 1u)
                {
                    if (tile->dyn_line_idx[dk] >= lower_end)
                    {
                        tile->dyn_line_idx[dw] = tile->dyn_line_idx[dk] - lower_end;
                        tile->dyn_line_off[dw] = tile->dyn_line_off[dk];
                        dw += 1u;
                    }
                }
                tile->dyn_line_count = dw;
            }
            carry_defer_n = defer_n;
        }
        else if (!fe->failed)
        {
            tile->dyn_line_count = 0u;
        }

        // If Phase 2 swapped tile->kind <-> tile->alt_kind, swap pointers zero-copy!
        if (tile->kind != s->kind)
        {
            s->kind = tile->kind;
            s->data = tile->data;
            pipe->fe_alt_kind = tile->alt_kind;
            pipe->fe_alt_data = tile->alt_data;
        }
        if (!fe->failed)
        {
            memset(s->kind + lower_end, 0, BUSTER_WF_TILE_PAD);
        }
        wf_pipe_pad_arenas(fe);

        const bool is_last = fe->failed || (true_eof && !has_defer);
        s->count = fe->failed ? 0u : lower_end;
        s->saw_float = tile->saw_float;
        s->i64_count = fe->i64_count;
        s->f64_pool = fe->f64_pool;
        s->f64_src = fe->f64_src;
        s->f64_kind = fe->f64_kind;
        s->f64_ld_hi = fe->f64_ld_hi;
        s->f64_count = fe->f64_count;
        s->f128_count = fe->f128_lit_count;
        s->ident_count = fe->ident_count;
        s->failed = fe->failed;
        s->fail_reason = fe->fail_reason;
        s->last = is_last;
        (void)pthread_mutex_unlock(&pipe->lock);

        seq += 1u;
        wf_pipe_advance(&pipe->published, seq);
        if (is_last)
        {
            break;
        }
    }
    return NULL;
}

// How much of the front end's tables the tokens of S may name.
static inline void wf_pipe_take_counts(WfEngine* eng, const WfPipeSlot* s)
{
    eng->i64_count = s->i64_count;
    eng->f64_count = s->f64_count;
    eng->f128_lit_count = s->f128_count;
    // There may be more names already, for this thread (wf_lower_name_cold).
    eng->ident_count = s->ident_count > eng->ident_count ? s->ident_count : eng->ident_count;
}

BUSTER_WF_COLD
static void wf_pipe_sync_fe_back(WfEngine* eng, const WfEngine* fe)
{
    eng->t1s_sets = fe->t1s_sets;
    eng->t1s_shift = fe->t1s_shift;
    eng->t1s_mask = fe->t1s_mask;
    eng->t1s_used = fe->t1s_used;
    eng->t1s_grow_limit = fe->t1s_grow_limit;
    eng->t1s_heap = fe->t1s_heap;
    eng->t1s_heap_bytes = fe->t1s_heap_bytes;
    eng->t1s_dirty_count = 2049u;
    eng->t1_sets = fe->t1_sets;
    eng->t1_shift = fe->t1_shift;
    eng->t1_mask = fe->t1_mask;
    eng->t1_used = fe->t1_used;
    eng->t1_grow_limit = fe->t1_grow_limit;
    eng->t1_heap = fe->t1_heap;
    eng->t1_heap_bytes = fe->t1_heap_bytes;
    eng->t1_gen = fe->t1_gen;
    eng->l2_idents = fe->l2_idents;
    eng->l2_mask = fe->l2_mask;
    eng->l2_used = fe->l2_used;
    eng->l2_dirty_count = 4097u;
    eng->ident_count = fe->ident_count;
    eng->str_pool_used = fe->str_pool_used;
    eng->macro_count = fe->macro_count;
    eng->has_macros = fe->has_macros;
    eng->has_defines = fe->has_defines;
    eng->i64_count = fe->i64_count;
    eng->f64_pool = fe->f64_pool;
    eng->f64_src = fe->f64_src;
    eng->f64_kind = fe->f64_kind;
    eng->f64_ld_hi = fe->f64_ld_hi;
    eng->f64_count = fe->f64_count;
    eng->f128_lit_count = fe->f128_lit_count;
    eng->raw_bytes_count = fe->raw_bytes_count;
    eng->raw_byte_buf_used = fe->raw_byte_buf_used;
    eng->src_arena_used = fe->src_arena_used;
    // The headers' text, and what the front end's tables took of its memory.
    eng->src_map_limit = fe->src_map_limit;
    eng->src_arena_raw = fe->src_arena_raw;
    eng->src_arena_map_sz = fe->src_arena_map_sz;
    eng->src_arena_cap = fe->src_arena_cap;
    eng->src_head_end = fe->src_head_end;
    eng->src_piece = fe->src_piece;
    eng->src_spare = fe->src_spare;
    eng->src_spare_bytes = fe->src_spare_bytes;
    eng->vfs_used = fe->vfs_used;
    eng->vfs_populated = fe->vfs_populated;
    eng->vfs_populate = fe->vfs_populate;
    eng->vfs_hole_start = fe->vfs_hole_start;
    eng->vfs_hole_end = fe->vfs_hole_end;
    eng->vfs_ht = fe->vfs_ht;
    eng->vfs_ino_ht = fe->vfs_ino_ht;
    eng->vfs_ht_mask = fe->vfs_ht_mask;
    eng->cur_dir_blooms = fe->cur_dir_blooms;
    eng->cur_dir_paths = fe->cur_dir_paths;
    eng->cur_dir_mask = fe->cur_dir_mask;
    eng->cur_dir_count = fe->cur_dir_count;
    eng->vfs_count = fe->vfs_count;
    eng->cur_dir_canon_next = fe->cur_dir_canon_next;
    eng->cur_dir_has_dotdot = fe->cur_dir_has_dotdot;
    eng->hdr_cache_count = fe->hdr_cache_count;
    eng->hdr_ang_count = fe->hdr_ang_count;
    eng->pp_tok_used = fe->pp_tok_used;
    eng->pp_param_used = fe->pp_param_used;
    eng->pp_hs_used = fe->pp_hs_used;
    eng->pp_plan_dep_used = fe->pp_plan_dep_used;
    eng->pp_plans_noted = fe->pp_plans_noted;
    eng->pp_tmpl_used = fe->pp_tmpl_used;
    eng->pp_bc_used = fe->pp_bc_used;
    eng->pp_macro_gen = fe->pp_macro_gen;
    eng->pp_counter = fe->pp_counter;
    eng->pp_exp_frames = fe->pp_exp_frames; // mapped by the front end's deep expansion (#5378), unmapped by eng
    eng->pp_has_line_macros = fe->pp_has_line_macros;
    eng->pp_has_split_parens = eng->pp_has_split_parens || fe->pp_has_split_parens;
    eng->pp_unit_time = fe->pp_unit_time;
    eng->pp_has_unit_time = fe->pp_has_unit_time;
    eng->sde_epoch = fe->sde_epoch;
    eng->sde_state = fe->sde_state;
    eng->pp_baked_lazy = fe->pp_baked_lazy;
    eng->inc_depth = fe->inc_depth;
    eng->lex_pos = fe->lex_pos;
    eng->cur_src_start = fe->cur_src_start;
    eng->cur_src_end = fe->cur_src_end;
    eng->cur_cr_end = eng->inc_stack[eng->inc_depth].cr_end;
    memcpy(eng->is_macro_bits, fe->is_macro_bits, sizeof(eng->is_macro_bits));
    memcpy(eng->is_defined_bits, fe->is_defined_bits, sizeof(eng->is_defined_bits));
    memcpy(eng->defined_bloom, fe->defined_bloom, sizeof(eng->defined_bloom));
    eng->stats.l1_hits = fe->stats.l1_hits;
    eng->stats.total_idents = fe->stats.total_idents;
    eng->stats.lex_ns = fe->stats.lex_ns;
    eng->stats.intern_ns = fe->stats.intern_ns;
    eng->stats.pp_ns = fe->stats.pp_ns;
    if (!eng->failed && fe->failed)
    {
        eng->failed = true;
        wf_fail_adopt_cold(eng, fe, fe->fail_reason);
    }
}

BUSTER_WF_COLD
static bool wf_compile_memory_pipe_cold(
    WfEngine* eng, uint32_t rem_lower, uint32_t lower_end, uint32_t defer_n, bool timed)
{
    bool result;
    eng->own_text = (WfOwnText){ .known = false }; // the pipeline's tiles don't say it
    const bool promoted = wf_promote_all_for_pipe_cold(eng);
    const size_t pipe_bytes = (sizeof(WfPipe) + 4095u) & ~(size_t)4095u;
    WfPipe* const pipe = promoted ? (WfPipe*)mmap(NULL, pipe_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
    if (pipe == MAP_FAILED)
    {
        result = false;
    }
    else
    {
        pipe->published = 0u;
        pipe->consumed = 0u;
        pipe->be_abort = 0u;
        const uint32_t pipe_target = eng->tile_target != 0u ? eng->tile_target : 24576u;
        pipe->chunk_target = pipe_target;
        pipe->init_defer_n = defer_n;
        pipe->timed = timed;
        for (uint32_t i = 0u; i < BUSTER_WF_PIPE_SLOTS; i += 1u)
        {
            pipe->slots[i].kind = pipe->slot_kind[i];
            pipe->slots[i].data = pipe->slot_data[i];
        }
        WfTile* const fe_tile = wf_tile_of(&pipe->fe_tile);
        pipe->fe_alt_kind = fe_tile->kind_buf0;
        pipe->fe_alt_data = fe_tile->base_data;
        fe_tile->tok_len = fe_tile->tok_len_buf0;
        fe_tile->paren_depth = fe_tile->paren_buf0;
        fe_tile->work = &fe_tile->backing->queues;
        fe_tile->semi_mask = fe_tile->backing->semis;
        fe_tile->top_end_mask = fe_tile->backing->ends;

        pipe->fe_eng = *eng;
        pipe->fe_eng.tile = fe_tile;
        if (defer_n > 0u && eng->tile->dyn_line_count > 0u)
        {
            uint32_t dw = 0u;
            for (uint32_t dk = 0u; dk < eng->tile->dyn_line_count; dk += 1u)
            {
                if (eng->tile->dyn_line_idx[dk] >= lower_end)
                {
                    fe_tile->dyn_line_idx[dw] = eng->tile->dyn_line_idx[dk] - lower_end;
                    fe_tile->dyn_line_off[dw] = eng->tile->dyn_line_off[dk];
                    dw += 1u;
                }
            }
            fe_tile->dyn_line_count = dw;
        }
        wf_pipe_pad_arenas(&pipe->fe_eng);
        pipe->lock = (pthread_mutex_t)PTHREAD_MUTEX_INITIALIZER; // no call: glibc may start only with the thread (cc_start.c)

        pthread_t fe_tid;
        if (pthread_create(&fe_tid, NULL, wf_pipe_fe_thread, pipe) != 0)
        {
            (void)munmap(pipe, pipe_bytes);
            result = false;
        }
        else
        {
            eng->pipe_active = true;
            eng->pipe_front = &pipe->fe_eng;
            eng->pipe_lock = &pipe->lock;
            // Until wf_pipe_sync_fe_back this thread has no tables of names: a look-up without wf_lower_name_cold ends the process, instead of writing over the
            // front end's names.
            eng->t1s_sets = NULL;
            eng->t1_sets = NULL;
            eng->l2_idents = NULL;
            // The front end's copy has the memory of the headers' text to itself, until the two are one again.
            const bool grow_in_front = eng->grow_in_front;
            eng->grow_in_front = false;

            WfTile* const tile = eng->tile;
            uint8_t* const be_k = tile->kind;
            uint32_t* const be_d = tile->data;
            const uint32_t defer_cap = BUSTER_WF_TILE_MAX - 4096u;
            uint32_t be_fill = rem_lower;
            uint32_t cur_target = pipe_target;
            uint32_t be_seq = 0u;
            uint32_t slot_off = 0u;
            bool fe_done = false;

            while (!eng->failed)
            {
                // Zero-copy fast path: when Backend has no leftover tokens, lower published slot directly in-place!
                if (be_fill == 0u && !fe_done && slot_off == 0u)
                {
                    wf_pipe_wait_for(&pipe->published, be_seq + 1u);
                    WfPipeSlot* const s = &pipe->slots[be_seq & (BUSTER_WF_PIPE_SLOTS - 1u)];
                    wf_pipe_take_counts(eng, s);
                    if (s->failed)
                    {
                        eng->failed = true;
                        wf_fail_adopt_cold(eng, &pipe->fe_eng, s->fail_reason);
                        fe_done = true;
                        be_seq += 1u;
                        wf_pipe_advance(&pipe->consumed, be_seq);
                        break;
                    }
                    if (s->count == 0u)
                    {
                        const bool was_last = s->last;
                        be_seq += 1u;
                        wf_pipe_advance(&pipe->consumed, be_seq);
                        if (was_last)
                        {
                            fe_done = true;
                            break;
                        }
                        continue;
                    }
                    if (s->count >= pipe->chunk_target || s->last)
                    {
                        tile->kind = s->kind;
                        tile->data = s->data;
                        tile->count = s->count;
                        tile->saw_float = s->saw_float;
                        const uint64_t t2 = timed ? wf_now_ns() : 0u;
                        eng->carry_brace = 0u;
                        eng->carry_paren = 0u;
                        wf_structure_tile(eng);
                        const uint64_t t3 = timed ? wf_now_ns() : 0u;
                        const uint32_t consumed = wf_lower_tile(eng, s->last);
                        const uint64_t t4 = timed ? wf_now_ns() : 0u;
                        if (timed)
                        {
                            eng->stats.struct_ns += t3 - t2;
                            eng->stats.lower_ns += t4 - t3;
                        }

                        const uint32_t scnt = s->count;
                        const bool was_last = s->last;
                        const bool had_flt = s->saw_float;
                        if (consumed < scnt)
                        {
                            if (consumed != 0u || !was_last)
                            {
                                const uint32_t rem = scnt - consumed;
                                memcpy(be_k, s->kind + consumed, rem);
                                memcpy(be_d, s->data + consumed, (size_t)rem * sizeof(uint32_t));
                                be_fill = rem;
                                tile->saw_float = had_flt;
                                if (consumed == 0u)
                                {
                                    cur_target = (be_fill + 16384u < defer_cap) ? (be_fill + 16384u) : defer_cap;
                                }
                                else
                                {
                                    cur_target = pipe_target;
                                }
                            }
                        }
                        else
                        {
                            cur_target = pipe_target;
                        }
                        tile->kind = be_k;
                        tile->data = be_d;
                        be_seq += 1u;
                        wf_pipe_advance(&pipe->consumed, be_seq);
                        if (was_last)
                        {
                            fe_done = true;
                            break;
                        }
                        continue;
                    }
                }

                // General path: append published tokens into Backend's own tile buffer until cur_target / EOF.
                tile->kind = be_k;
                tile->data = be_d;
                while (!fe_done && be_fill < cur_target && be_fill < defer_cap)
                {
                    wf_pipe_wait_for(&pipe->published, be_seq + 1u);
                    WfPipeSlot* const s = &pipe->slots[be_seq & (BUSTER_WF_PIPE_SLOTS - 1u)];
                    wf_pipe_take_counts(eng, s);
                    if (s->failed)
                    {
                        eng->failed = true;
                        wf_fail_adopt_cold(eng, &pipe->fe_eng, s->fail_reason);
                        fe_done = true;
                        be_seq += 1u;
                        wf_pipe_advance(&pipe->consumed, be_seq);
                        break;
                    }
                    const uint32_t avail = s->count - slot_off;
                    const uint32_t room = defer_cap - be_fill;
                    const uint32_t take = avail < room ? avail : room;
                    if (take > 0u)
                    {
                        memcpy(be_k + be_fill, s->kind + slot_off, take);
                        memcpy(be_d + be_fill, s->data + slot_off, (size_t)take * sizeof(uint32_t));
                        be_fill += take;
                        slot_off += take;
                        tile->saw_float |= s->saw_float;
                    }
                    if (slot_off == s->count)
                    {
                        const bool was_last = s->last;
                        slot_off = 0u;
                        be_seq += 1u;
                        wf_pipe_advance(&pipe->consumed, be_seq);
                        if (was_last)
                        {
                            fe_done = true;
                            break;
                        }
                    }
                }
                if (eng->failed)
                {
                    break;
                }
                if (be_fill == 0u)
                {
                    if (fe_done)
                    {
                        break;
                    }
                    continue;
                }

                const uint64_t t2 = timed ? wf_now_ns() : 0u;
                tile->count = be_fill;
                memset(be_k + be_fill, 0, BUSTER_WF_TILE_PAD);
                eng->carry_brace = 0u;
                eng->carry_paren = 0u;
                wf_structure_tile(eng);
                const uint64_t t3 = timed ? wf_now_ns() : 0u;
                const uint32_t consumed = wf_lower_tile(eng, fe_done && slot_off == 0u);
                const uint64_t t4 = timed ? wf_now_ns() : 0u;
                if (timed)
                {
                    eng->stats.struct_ns += t3 - t2;
                    eng->stats.lower_ns += t4 - t3;
                }

                if (consumed < be_fill)
                {
                    if (consumed == 0u)
                    {
                        if (fe_done && slot_off == 0u)
                        {
                            break;
                        }
                        if (be_fill < defer_cap)
                        {
                            cur_target = (be_fill + 16384u < defer_cap) ? (be_fill + 16384u) : defer_cap;
                            continue;
                        }
                        wf_fail_cold(eng, "top-level item exceeds tile capacity");
                        break;
                    }
                    cur_target = pipe_target;
                    const uint32_t rem = be_fill - consumed;
                    memmove(be_k, be_k + consumed, rem);
                    memmove(be_d, be_d + consumed, (size_t)rem * sizeof(uint32_t));
                    be_fill = rem;
                }
                else
                {
                    cur_target = pipe_target;
                    be_fill = 0u;
                    tile->saw_float = false;
                }
            }

            tile->kind = be_k;
            tile->data = be_d;
            if (!fe_done)
            {
                __atomic_store_n(&pipe->be_abort, 1u, __ATOMIC_RELEASE);
                wf_pipe_advance(&pipe->consumed, be_seq + BUSTER_WF_PIPE_SLOTS + 1u);
            }
            (void)pthread_join(fe_tid, NULL);
            eng->pipe_active = false;
            eng->grow_in_front = grow_in_front;
            wf_pipe_sync_fe_back(eng, &pipe->fe_eng);
            (void)munmap(pipe, pipe_bytes);
            result = true;
        }
    }
    return result;
}

#if BUSTER_WF_M21_MODE == 2 || BUSTER_WF_M21_MODE == 3
// Maps the next stretch of .rodata ahead of what a unity unit fills it with.
#define BUSTER_WF_UNITY_RODATA_STEP 65536u
BUSTER_WF_COLD
static void wf_pop_unity_rodata_cold(WfEngine* eng)
{
    const uintptr_t start = ((uintptr_t)eng->rodata & ~(uintptr_t)4095u) + eng->unity_rodata_populated;
    if ((uint64_t)eng->unity_rodata_populated + BUSTER_WF_UNITY_RODATA_STEP <= eng->rodata_cap)
    {
        (void)madvise((void*)start, BUSTER_WF_UNITY_RODATA_STEP, BUSTER_WF_MADV_POPULATE_WRITE);
        eng->unity_rodata_populated += BUSTER_WF_UNITY_RODATA_STEP;
    }
}

#ifndef BUSTER_WF_MADV_COLLAPSE
#define BUSTER_WF_MADV_COLLAPSE 25
#endif

BUSTER_WF_COLD
static void wf_pop_unity_data_cold(WfEngine* eng)
{
    eng->unity_pop_stage &= (uint8_t)~2u;
    (void)madvise(eng->data_sec, BUSTER_WF_HUGE_PAGE, MADV_HUGEPAGE);
    if (madvise(eng->data_sec, BUSTER_WF_HUGE_PAGE, BUSTER_WF_MADV_COLLAPSE) != 0)
    {
        const uintptr_t pgm = ~(uintptr_t)4095u;
        (void)madvise((void*)(((uintptr_t)eng->data_sec + 65536u) & pgm), 1802240u, BUSTER_WF_MADV_POPULATE_WRITE);
    }
}
#endif

// Run Stages 1-5. With elf_direct_data the result is consumed by wf_write_elf_file.
static bool wf_compile_memory(WfEngine* eng, bool timed)
{
    wf_prepare_unit_cold(eng);
    wf_dm_begin_unit(eng);
#if BUSTER_WF_OPT
    wf_opt_begin_unit_cold(eng);
#endif
    uint32_t fill = 0u;
    uint32_t pending_exp = 0u;
    // The default tile holds 49,152 expanded tokens. Each tile runs lexing, interning and preprocessing before the
    // lowering stages, and every switch costs the body stage its warm front-end state. Against 24,576, it compiles
    // sqlite3.c 1.2% faster cold (mean of three code placements), shell.c 0.8% and RAD's raddbg_main.c 0.5%. Lua's
    // one-process batch loses 0.3 to 0.6% (#4961, measured on the 9700X).
    const uint32_t base_target = eng->tile_target != 0u ? eng->tile_target : (eng->pipe_mode ? 16384u : 49152u);
    uint32_t cur_target = base_target;
    const uint32_t defer_cap = BUSTER_WF_TILE_MAX - 4096u;
    bool pipe_checked = false;
    eng->own_text.known = true;
    eng->own_text.count = 0u;

    while (!eng->failed)
    {
        if (fill == 0u)
        {
            eng->tile->saw_float = false;
        }
        // Interner queues are dead before lowering. Use only an empty
        // micro-op buffer, including at a continuation of a large unit.
        if (BUSTER_UNLIKELY(eng->mop_count != 0u && eng->tile->work == &eng->tile_queues))
        {
            eng->tile->work = &eng->tile->backing->queues;
        }
        // Phase A: Fill tile up to cur_target expanded tokens (draining pp_spill first and stepping cleanly across directives/#include!).
        while (!eng->failed)
        {
            if (eng->pp_spill_head < eng->pp_spill_tail)
            {
                const uint32_t cap = eng->pp_deferred_macro ? defer_cap : cur_target;
                if (fill >= cap)
                {
                    break;
                }
                const uint32_t spilled = eng->pp_spill_tail - eng->pp_spill_head;
                wf_tile_need(eng, spilled < cap - fill ? fill + spilled : cap);
                const uint32_t had = fill;
                fill = wf_drain_pp_spill(eng, fill, cap, &pending_exp);
                if (eng->inc_depth == 0u && fill > had)
                {
                    wf_note_own_text(eng, had, fill);
                }
                if (eng->pp_spill_head < eng->pp_spill_tail)
                {
                    break;
                }
            }
            while (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth > 0u && eng->inc_cont[eng->inc_depth].var_plus1 == 0u)
            {
                (void)wf_pp_pop_include_cold(eng);
            }
            if (BUSTER_UNLIKELY(eng->inc_depth > 0u && eng->inc_cont[eng->inc_depth].var_plus1 != 0u &&
                                 eng->lex_pos >= (uint64_t)eng->cur_src_end))
            {
                // A compositional replay's continuation frame is back on top: its next segment and include point.
                const uint32_t ps_pp = wf_perf_push(eng, WF_STG_PP);
                fill = wf_hdr_cont_advance_cold(eng, fill);
                wf_perf_pop(eng, ps_pp);
                pending_exp = fill;
                eng->tile->dyn_line_count = 0u;
                continue;
            }
            const bool at_eof = (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);
            if (at_eof)
            {
                wf_cond_check_eof(eng);
                break;
            }
            if (!eng->pp_deferred_macro && fill >= cur_target)
            {
                break;
            }
            if (fill >= defer_cap)
            {
                break;
            }

            const uint32_t prev_fill = fill;
            const uint32_t lex_cap = eng->pp_deferred_macro ? defer_cap : cur_target;
            const bool use_raw = (BUSTER_WF_PP_SUBTILE_CAP != 0u && eng->has_macros && !eng->pp_deferred_macro && !eng->hdr_rec_active &&
                                  ((uint64_t)eng->cur_src_end - eng->lex_pos >= 4096u || eng->inc_depth != 0u));
            WfTile* const ltile = eng->tile;
            uint32_t raw_end = 0u;
            uint32_t n = fill;
            eng->dm_fill = fill;
            const uint32_t ps_lex = wf_perf_push(eng, WF_STG_LEX);
            const uint64_t t0 = timed ? wf_now_ns() : 0u;
            if (use_raw)
            {
                const uint32_t room = lex_cap - fill;
                const uint32_t raw_cap = room < BUSTER_WF_PP_SUBTILE_CAP ? room : BUSTER_WF_PP_SUBTILE_CAP;
                ltile->kind = ltile->alt_kind;
                ltile->data = ltile->alt_data;
                raw_end = wf_lex_tile(eng, 0u, raw_cap);
            }
            else
            {
                const uint32_t sub_cap = (BUSTER_WF_PP_SUBTILE_CAP != 0u && !eng->hdr_rec_active && eng->has_macros &&
                                          fill + BUSTER_WF_PP_SUBTILE_CAP < lex_cap)
                                             ? (fill + BUSTER_WF_PP_SUBTILE_CAP) : lex_cap;
                n = wf_lex_tile(eng, fill, sub_cap);
            }
            const uint64_t t1 = timed ? wf_now_ns() : 0u;
            wf_perf_pop(eng, ps_lex);
            if (timed)
            {
                eng->stats.lex_ns += t1 - t0;
            }

            if (BUSTER_UNLIKELY(eng->hdr_replay_var != NULL))
            {
                if (use_raw)
                {
                    ltile->kind = ltile->kind_buf0;
                    ltile->data = ltile->base_data;
                    ltile->count = fill;
                }
                const WfHdrVariant* const rv = eng->hdr_replay_var;
                eng->hdr_replay_var = NULL;
                const uint32_t ps_pp = wf_perf_push(eng, WF_STG_PP);
                const uint64_t tr0 = timed ? wf_now_ns() : 0u;
                fill = wf_hdr_apply_replay_cold(eng, rv, fill);
                wf_hdr_rec_resume_check(eng);
                wf_perf_pop(eng, ps_pp);
                if (timed)
                {
                    eng->stats.pp_ns += wf_now_ns() - tr0;
                }
                wf_census_mac_stop(eng, WF_CMAC_HDR_REPLAY, fill > prev_fill ? (fill - prev_fill) : 0u);
                pending_exp = fill;
                eng->tile->dyn_line_count = 0u;
                continue;
            }

            if (use_raw ? (raw_end > 0u) : (n > fill))
            {
                const uint32_t ps_int = wf_perf_push(eng, WF_STG_INTERN);
                if (use_raw)
                {
                    wf_intern_tile(eng, 0u);
                    raw_end = ltile->count;
                    ltile->kind = ltile->kind_buf0;
                    ltile->data = ltile->base_data;
                }
                else
                {
                    wf_intern_tile(eng, fill);
                }
                const uint64_t t2 = timed ? wf_now_ns() : 0u;
                wf_perf_pop(eng, ps_int);
                if (timed)
                {
                    eng->stats.intern_ns += t2 - t1;
                }

                const uint32_t ps_pp = wf_perf_push(eng, WF_STG_PP);
                const bool chunk_eof = (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);
                if (use_raw)
                {
                    // Few macros make more of them on the whole. If they do, the tile gets longer on the way.
                    wf_tile_need(eng, fill + raw_end);
                    fill = wf_pp_expand_raw_to_tile(eng, ltile->alt_kind, ltile->alt_data, raw_end, 0u, fill, fill, chunk_eof);
                }
                else
                {
                    fill = wf_pp_expand_tile(eng, pending_exp, chunk_eof);
                }
                // The lexer stops in front of an `#include` and at a file's end, so all of it is from one file.
                if (eng->inc_depth == 0u && fill > prev_fill)
                {
                    wf_note_own_text(eng, prev_fill, fill);
                }
                const uint64_t t2b = timed ? wf_now_ns() : 0u;
                wf_perf_pop(eng, ps_pp);
                if (timed)
                {
                    eng->stats.pp_ns += t2b - t2;
                }

                if (BUSTER_UNLIKELY(eng->hdr_rec_active))
                {
                    if (eng->pp_deferred_macro || eng->pp_spill_head < eng->pp_spill_tail)
                    {
                        wf_hdr_rec_abort_cold(eng);
                    }
                    else
                    {
                        wf_hdr_rec_capture_tokens_cold(eng, prev_fill, fill);
                    }
                }

                if (eng->pp_deferred_macro)
                {
                    pending_exp = eng->pp_deferred_pos;
                }
                else
                {
                    pending_exp = fill;
                    eng->tile->dyn_line_count = 0u;
                }
            }
            else
            {
                if (use_raw)
                {
                    ltile->kind = ltile->kind_buf0;
                    ltile->data = ltile->base_data;
                    ltile->count = fill;
                }
                if (eng->lex_stopped_at_dir)
                {
                    break;
                }
            }
        }

        if (eng->failed)
        {
            break;
        }

        // Only wf_drain_pp_spill turns a deferred spill tail back into a tile carry. Keep the header open
        // until its last name is visible to wf_pp_end_name_cold, as it is before a directive (#5717).
        while (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth > 0u && eng->inc_cont[eng->inc_depth].var_plus1 == 0u &&
               eng->pp_spill_head == eng->pp_spill_tail)
        {
            (void)wf_pp_pop_include_cold(eng);
        }
        const bool true_eof = (eng->pp_spill_head == eng->pp_spill_tail) &&
                              (eng->lex_pos >= (uint64_t)eng->cur_src_end && eng->inc_depth == 0u);

        if (true_eof && eng->pp_deferred_macro && pending_exp < fill)
        {
            const uint32_t ps_pp = wf_perf_push(eng, WF_STG_PP);
            const uint64_t t0 = timed ? wf_now_ns() : 0u;
            eng->tile->count = fill;
            const uint32_t had = pending_exp;
            fill = wf_pp_expand_tile(eng, pending_exp, true);
            wf_note_own_text(eng, had, fill);
            wf_perf_pop(eng, ps_pp);
            if (timed)
            {
                eng->stats.pp_ns += wf_now_ns() - t0;
            }
            pending_exp = fill;
            eng->tile->dyn_line_count = 0u;
        }

        // A unit without a token of its own can have declarations of its headers that wait (demand.c), definitions among them.
        const bool only_headers = fill == 0u && true_eof && eng->dm != NULL && eng->dm->act_count != 0u;
        if (fill == 0u && !only_headers)
        {
            if (true_eof)
            {
                break;
            }
            continue;
        }

        WfTile* const tile = eng->tile;
        const bool has_defer = eng->pp_deferred_macro && eng->pp_deferred_pos < fill;
        uint32_t lower_end = has_defer ? eng->pp_deferred_pos : fill;
        const uint32_t defer_n = fill - lower_end;
        if (lower_end == 0u && !only_headers)
        {
            if (true_eof)
            {
                break;
            }
            wf_fail_cold(eng, "deferred macro invocation exceeds tile capacity");
            break;
        }

        // Preserve any deferred unclosed macro tail before zero-padding tile->kind[lower_end..]!
        if (BUSTER_UNLIKELY(defer_n > 0u))
        {
            for (uint32_t di = 0u; di < defer_n; di += 1u)
            {
                eng->pp_work_out[di].kind = tile->kind[lower_end + di];
                eng->pp_work_out[di].data = tile->data[lower_end + di];
            }
        }


        // The header declarations that this tile's tokens name join it before it is lowered (demand.c).
        if (eng->dm != NULL && eng->dm->act_count != 0u)
        {
            const uint32_t added = wf_dm_fill_cold(eng, lower_end, !true_eof || has_defer);
            for (uint32_t dk = 0u; dk < tile->dyn_line_count; dk += 1u)
            {
                tile->dyn_line_idx[dk] += added;
            }
            lower_end += added;
            fill += added;
            eng->pp_deferred_pos += has_defer ? added : 0u;
            pending_exp += added;
            wf_move_own_text_cold(eng, added, 0u);
            if (eng->failed || lower_end == 0u)
            {
                break;
            }
        }
        else if (eng->dm != NULL)
        {
            eng->dm->filled = true;
            eng->dm->whole = true; // nothing was left out
        }

        const uint32_t ps_st = wf_perf_push(eng, WF_STG_STRUCT);
        const uint64_t t2 = timed ? wf_now_ns() : 0u;
        tile->count = lower_end;
        memset(tile->kind + lower_end, 0, BUSTER_WF_TILE_PAD);
#if BUSTER_WF_CXX
        const uint64_t t3 = t2;
        const uint32_t consumed = cxx_take_tile(eng, true_eof && !has_defer);
        wf_perf_pop(eng, ps_st);
#else
        eng->carry_brace = 0u;
        eng->carry_paren = 0u;
        wf_structure_tile(eng);
        const uint64_t t3 = timed ? wf_now_ns() : 0u;
        wf_perf_pop(eng, ps_st);
        const uint32_t consumed = wf_lower_tile(eng, true_eof && !has_defer);
#endif
        const uint64_t t4 = timed ? wf_now_ns() : 0u;
#if BUSTER_WF_M21_MODE == 2 || BUSTER_WF_M21_MODE == 3
        if (BUSTER_UNLIKELY(eng->unity_pop_stage != 0u))
        {
            if ((eng->unity_pop_stage & 1u) != 0u && (uint64_t)eng->rodata_used + 8192u > eng->unity_rodata_populated)
            {
                wf_pop_unity_rodata_cold(eng);
            }
            if ((eng->unity_pop_stage & 2u) != 0u && eng->data_used >= 65536u)
            {
                wf_pop_unity_data_cold(eng);
            }
        }
#endif

#if BUSTER_WF_ENABLE_TRACE
        if (BUSTER_UNLIKELY(eng->census != NULL))
        {
            eng->census->toks_expanded += consumed;
        }
#endif

        if (timed)
        {
            eng->stats.struct_ns += t3 - t2;
            eng->stats.lower_ns += t4 - t3;
        }

        if (consumed < lower_end || (defer_n > 0u && !true_eof))
        {
            if (consumed == 0u)
            {
                if (true_eof)
                {
                    break;
                }
                if (fill < defer_cap)
                {
                    // Giant top-level item (e.g. sqlite3VdbeExec): restore deferred tail and grow cur_target!
                    for (uint32_t di = 0u; di < defer_n; di += 1u)
                    {
                        tile->kind[lower_end + di] = eng->pp_work_out[di].kind;
                        tile->data[lower_end + di] = eng->pp_work_out[di].data;
                    }
                    cur_target = (fill + 16384u < defer_cap) ? (fill + 16384u) : defer_cap;
                    continue;
                }
                wf_fail_cold(eng, "top-level item exceeds tile capacity");
                break;
            }
            cur_target = base_target;
            // Zero-rewind L1D carry-forward: every source byte is lexed & interned exactly once!
            const uint32_t rem_lower = lower_end - consumed;
            wf_move_own_text_cold(eng, 0u, consumed);
            if (rem_lower > 0u)
            {
                memmove(tile->kind, tile->kind + consumed, rem_lower);
                memmove(tile->data, tile->data + consumed, (size_t)rem_lower * sizeof(uint32_t));
            }
            if (!BUSTER_WF_CXX && BUSTER_UNLIKELY(eng->pipe_mode && !pipe_checked))
            {
                pipe_checked = true;
                if (!eng->failed && !true_eof && !eng->batch_mode && !eng->hdr_rec_active && eng->diag_pedantic == 0u
#if BUSTER_WF_ENABLE_TRACE
                    && eng->census == NULL && eng->perf_stages == NULL && eng->trace_on == 0u
#endif
#if BUSTER_WF_OPT
                    && !wf_opt_should_capture(eng)
#endif
                    && wf_pipe_has_two_cpus() && wf_compile_memory_pipe_cold(eng, rem_lower, lower_end, defer_n, timed))
                {
                    break;
                }
            }
            for (uint32_t di = 0u; di < defer_n; di += 1u)
            {
                tile->kind[rem_lower + di] = eng->pp_work_out[di].kind;
                tile->data[rem_lower + di] = eng->pp_work_out[di].data;
            }
            if (BUSTER_UNLIKELY(defer_n > 0u && tile->dyn_line_count > 0u))
            {
                uint32_t dw = 0u;
                for (uint32_t dk = 0u; dk < tile->dyn_line_count; dk += 1u)
                {
                    if (tile->dyn_line_idx[dk] >= lower_end)
                    {
                        tile->dyn_line_idx[dw] = tile->dyn_line_idx[dk] - consumed;
                        tile->dyn_line_off[dw] = tile->dyn_line_off[dk];
                        dw += 1u;
                    }
                }
                tile->dyn_line_count = dw;
            }
            else if (defer_n == 0u)
            {
                tile->dyn_line_count = 0u;
            }
            fill = rem_lower + defer_n;
            pending_exp = rem_lower;
            eng->pp_deferred_macro = defer_n > 0u;
            eng->pp_deferred_pos = rem_lower;
        }
        else
        {
            cur_target = base_target;
            fill = 0u;
            pending_exp = 0u;
            eng->own_text.count = 0u;
            eng->pp_deferred_macro = false;
            eng->pp_deferred_pos = 0u;
            tile->dyn_line_count = 0u;
            if (!BUSTER_WF_CXX && BUSTER_UNLIKELY(eng->pipe_mode && !pipe_checked))
            {
                pipe_checked = true;
                if (!eng->failed && !true_eof && !eng->batch_mode && !eng->hdr_rec_active && eng->diag_pedantic == 0u
#if BUSTER_WF_ENABLE_TRACE
                    && eng->census == NULL && eng->perf_stages == NULL && eng->trace_on == 0u
#endif
#if BUSTER_WF_OPT
                    && !wf_opt_should_capture(eng)
#endif
                    && wf_pipe_has_two_cpus() && wf_compile_memory_pipe_cold(eng, 0u, 0u, 0u, timed))
                {
                    break;
                }
            }
        }
    }

    if (BUSTER_UNLIKELY(eng->late_object_count != 0u) && !eng->failed)
    {
        wf_place_late_objects_cold(eng);
    }
    // Before the optimizer's code, which names constants by their place in .bss.
    if (BUSTER_UNLIKELY(eng->bss_has_gaps) && !eng->failed)
    {
        wf_close_bss_gaps_cold(eng, BUSTER_WF_SH_BSS);
        wf_close_bss_gaps_cold(eng, BUSTER_WF_SH_TBSS);
    }

#if BUSTER_WF_OPT
    if (!eng->failed && wf_opt_should_capture(eng))
    {
        const uint64_t to0 = timed ? wf_now_ns() : 0u;
        wf_opt_finish_unit_cold(eng);
        if (timed)
        {
            eng->stats.lower_ns += wf_now_ns() - to0;
        }
    }
#endif

    if (!BUSTER_WF_CXX && !eng->failed && eng->inl_def_count > 0u)
    {
        const uint64_t ti0 = timed ? wf_now_ns() : 0u;
        wf_emit_referenced_inlines_cold(eng);
        if (timed)
        {
            eng->stats.lower_ns += wf_now_ns() - ti0;
        }
    }
    if (BUSTER_UNLIKELY(eng->linked_count != 0u) && !eng->failed)
    {
        wf_check_linked_cold(eng);
    }

    const uint64_t te0 = timed ? wf_now_ns() : 0u;
#if BUSTER_WF_CXX
    const bool built = cxx_end_tape(eng); // no object yet (#6135)
#else
    const bool built = !eng->failed && wf_build_elf(eng);
#endif
    const uint64_t te1 = timed ? wf_now_ns() : 0u;
    if (timed)
    {
        eng->stats.elf_write_ns += te1 - te0;
    }
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(built && eng->census != NULL))
    {
        WfCensus* const c = eng->census;
        c->fs_struct_def += eng->struct_count > 1u ? (eng->struct_count - 1u) : 0u;
        for (uint32_t si = 1u; si < eng->sym_count; si += 1u)
        {
            const uint8_t st = wf_sym_type(&eng->syms[si]);
            if (st == STT_FUNC)
            {
                c->fs_fn_used += 1u;
            }
            else if (st == STT_OBJECT || st == STT_TLS)
            {
                c->fs_var_used += 1u;
            }
        }
        for (uint32_t id = 1u; id <= eng->ident_count; id += 1u)
        {
            const uint32_t sk = wf_bind_sym_kind(eng->binds[id]);
            if (sk == WF_SYM_ENUM_CONST)
            {
                c->fs_enum_const += 1u;
            }
        }
        c->toks_file_scope = c->toks_expanded >= c->toks_func_body ? (c->toks_expanded - c->toks_func_body) : 0u;
    }
    if (BUSTER_UNLIKELY(built && eng->rec != NULL))
    {
        wf_rec_unit_finalize_cold(eng);
    }
#endif
#if BUSTER_WF_CHECK_TABLES
    wf_check_tables(eng, false);
#endif
    return built;
}

// Compiles the unit at PATH. A driver calls this for each of its inputs, and wf_engine_reset_warm between two of them.
//
// In a batch the headers come on demand (demand.c): their macros always, their declarations unless the C++ front end reads
// the tokens. A unit that fails is compiled again with its headers in full, for its diagnostic, and so is one
// whose implicit symbols need a declaration that was left out. The text of a pipe can't be read again (#6517), so that unit
// has them in full at once. One that fails when the units before it have used most identifiers gets the table for itself.
BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static bool wf_compile_unit(WfEngine* eng, const char* path, bool timed)
{
#if BUSTER_WF_CXX
    eng->dm_items = false;
#else
    eng->dm_items = eng->batch_mode;
#endif
    bool ok = false;
    bool again = false;
    if (eng->dm != NULL)
    {
        eng->dm->pending_n = 0u;
    }
    do
    {
        const uint64_t start = timed ? wf_now_ns() : 0u;
        const bool read = wf_read_source_into_slab(eng, path);
        eng->stats.io_read_ns += timed ? wf_now_ns() - start : 0u;
        eng->dm_full = again || !eng->dm_items || eng->demand_off || eng->in_stream;
        ok = read && wf_compile_memory(eng, timed);
        const bool left_out = !eng->dm_full && (!ok || wf_dm_implicit_cold(eng));
        const bool crowded = !ok && eng->batch_ident_persist && wf_idents_full(eng);
        again = !again && read && !eng->in_stream && (left_out || crowded);
        if (BUSTER_UNLIKELY(again))
        {
            wf_engine_reset_warm(eng);
        }
    }
    while (again);
    if (ok && eng->dm != NULL)
    {
        wf_dm_checked_cold(eng->dm);
        if (!eng->dm->rest && !eng->dm_full && eng->dm->text_n < eng->dm->text_count)
        {
            eng->dm->rest = true;
            eng->dm->rest_unit = eng->dm->unit;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// M0 Cold Instrumentation: Per-Stage Non-Multiplexed Perf, Census, and .wfr
// ---------------------------------------------------------------------------
#if BUSTER_WF_ENABLE_TRACE

BUSTER_WF_PRESERVE_COLD
static void wf_perf_switch_cold(WfEngine* eng, uint32_t new_stage)
{
    WfPerfStages* const ps = eng->perf_stages;
    if (!(ps == NULL || !ps->active || ps->fds[0] < 0))
    {
        uint64_t buf[3u + BUSTER_WF_PERF_MAX_EVENTS];
        const size_t want = (size_t)(3u + ps->num_events) * sizeof(uint64_t);
        const ssize_t got = read(ps->fds[0], buf, want);
        if ((size_t)got == want)
        {
            const uint32_t cur = ps->cur_stage;
            if (cur < WF_STG_COUNT)
            {
                ps->stage_enabled[cur] += buf[1] - ps->prev_enabled;
                ps->stage_running[cur] += buf[2] - ps->prev_running;
                for (uint32_t i = 0u; i < ps->num_events; i += 1u)
                {
                    ps->stage_val[cur][i] += buf[3u + i] - ps->prev_val[i];
                }
            }
            ps->prev_enabled = buf[1];
            ps->prev_running = buf[2];
            for (uint32_t i = 0u; i < ps->num_events; i += 1u)
            {
                ps->prev_val[i] = buf[3u + i];
            }
            ps->transitions += 1u;
        }
        ps->cur_stage = new_stage;
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_bind_local_cold(WfEngine* eng, uint64_t prev, uint64_t nb)
{
    if (eng->census != NULL)
    {
        eng->census->locals_total += 1u;
        if (prev != 0u)
        {
            eng->census->locals_shadow += 1u;
        }
        if (wf_bind_is_local_reg(nb))
        {
            eng->census->locals_home += 1u;
        }
        else if (wf_bind_is_local_stack(nb))
        {
            eng->census->locals_frame += 1u;
        }
    }
}

BUSTER_WF_COLD
static uint8_t wf_census_ty_cls_cold(WfEngine* eng, uint32_t ty)
{
    uint8_t result;
    const uint32_t base = wf_ty_strip_bitfield(ty);
    if ((base & BUSTER_WF_TY_PTR_MASK) != 0u || (base & BUSTER_WF_TY_ARRAY) != 0u)
    {
        result = WF_CTY_PTR;
    }
    else
    {
        if (wf_ty_is_vector(eng, base))
        {
            result = WF_CTY_VEC;
        }
        else
        {
            if (wf_ty_is_ldouble(base))
            {
                result = WF_CTY_LDOUBLE;
            }
            else
            {
                if (wf_ty_is_i128(base))
                {
                    result = WF_CTY_I128;
                }
                else
                {
                    if (wf_ty_is_float(base))
                    {
                        result = wf_ty_is_f64(base) ? WF_CTY_F64 : WF_CTY_F32;
                    }
                    else
                    {
                        if ((base & BUSTER_WF_TY_STRUCT) != 0u)
                        {
                            result = WF_CTY_STRUCT;
                        }
                        else
                        {
                            if ((base & BUSTER_WF_TY_VOID) != 0u)
                            {
                                result = WF_CTY_VOID_OTHER;
                            }
                            else
                            {
                                const uint32_t sz = base & 3u;
                                const uint32_t uns = (base & BUSTER_WF_TY_UNSIGNED) != 0u ? 1u : 0u;
                                result = (uint8_t)(sz * 2u + uns);
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static uint8_t wf_census_val_form_cold(WfVal v)
{
    uint8_t result;
    if (v == 0u)
    {
        result = WF_CFORM_NONE;
    }
    else
    {
        if (wf_val_is_imm(v))
        {
            result = WF_CFORM_IMM;
        }
        else
        {
            if (wf_val_is_stack(v))
            {
                result = WF_CFORM_FRAME;
            }
            else
            {
                if (wf_val_is_lval(v))
                {
                    result = WF_CFORM_MEM;
                }
                else
                {
                    const uint8_t r = wf_val_reg(v);
                    if (r == WF_REG_RBX || r >= WF_REG_R12)
                    {
                        result = WF_CFORM_HOME;
                    }
                    else
                    {
                        result = WF_CFORM_TEMP;
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static bool wf_rec_grow_cold(void** ptr, uint32_t* cap, uint32_t need, size_t elem_sz)
{
    bool result;
    bool done = false;
    if (need <= *cap)
    {
        result = true;
    }
    else
    {
        uint32_t ncap = *cap != 0u ? *cap : 1024u;
        while (ncap < need)
        {
            if (ncap > UINT32_MAX / 2u)
            {
                result = false;
                done = true;
                break;
            }
            ncap *= 2u;
        }
        if (!done)
        {
            void* const np = realloc(*ptr, (size_t)ncap * elem_sz);
            if (np == NULL)
            {
                result = false;
            }
            else
            {
                *ptr = np;
                *cap = ncap;
                result = true;
            }
        }
    }
    return result;
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static void wf_rec_destroy_cold(WfRecorder* rec)
{
    if (rec != NULL)
    {
        free(rec->syms);
        free(rec->structs);
        free(rec->fields);
        free(rec->types);
        free(rec->funcs);
        free(rec->toks);
        free(rec->events);
        free(rec->i64s);
        free(rec->f64s);
        memset(rec, 0, sizeof(*rec));
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_rec_event_cold(
    WfEngine* eng, uint8_t ev_kind, uint8_t op_tok, uint32_t res_ty,
    uint64_t lhs_val, uint64_t rhs_val, uint8_t flags, uint32_t tok_pos, uint32_t aux)
{
    const uint8_t rcls = wf_census_ty_cls_cold(eng, res_ty);
    const uint8_t lf = wf_census_val_form_cold(lhs_val);
    const uint8_t rf = wf_census_val_form_cold(rhs_val);
    const uint8_t lt = lhs_val != 0u ? wf_census_ty_cls_cold(eng, wf_val_type(lhs_val)) : WF_CTY_VOID_OTHER;
    const uint8_t rt = rhs_val != 0u ? wf_census_ty_cls_cold(eng, wf_val_type(rhs_val)) : WF_CTY_VOID_OTHER;

    if (eng->census != NULL)
    {
        WfCensus* const c = eng->census;
        c->rec_total += 1u;
        if ((flags & 1u) != 0u)
        {
            c->rec_cold += 1u;
        }
        if (ev_kind < WF_REV_COUNT)
        {
            c->rec_by_ev[ev_kind] += 1u;
        }
        if (op_tok < 160u)
        {
            c->rec_by_tok_op[op_tok] += 1u;
        }
        c->rec_by_forms[lf][rf] += 1u;
        c->rec_by_ty[rcls] += 1u;
        if (rcls == WF_CTY_I128 || lt == WF_CTY_I128 || rt == WF_CTY_I128)
        {
            c->idiom_i128 += 1u;
        }
        if (rcls == WF_CTY_LDOUBLE || lt == WF_CTY_LDOUBLE || rt == WF_CTY_LDOUBLE)
        {
            c->idiom_ldouble += 1u;
        }
        if (rcls == WF_CTY_VEC || lt == WF_CTY_VEC || rt == WF_CTY_VEC)
        {
            c->idiom_vec += 1u;
        }
        if (ev_kind == WF_REV_CALL)
        {
            c->call_by_arity[aux < 7u ? aux : 7u] += 1u;
            if ((flags & 4u) != 0u)
            {
                c->call_indirect += 1u;
            }
            else
            {
                c->call_direct += 1u;
            }
            if ((flags & 8u) != 0u)
            {
                c->call_sret += 1u;
            }
        }
        else if (ev_kind == WF_REV_MEMBER)
        {
            if (op_tok == WF_TOK_DOT)
            {
                c->memb_dot += 1u;
            }
            else
            {
                c->memb_arrow += 1u;
            }
            const int32_t moff = (int32_t)aux;
            if (moff == 0)
            {
                c->memb_off_zero += 1u;
            }
            else if (moff >= -128 && moff <= 127)
            {
                c->memb_off_disp8 += 1u;
            }
            else
            {
                c->memb_off_disp32 += 1u;
            }
        }
    }

    WfRecorder* const rec = eng->rec;
    if (rec != NULL && rec->in_func)
    {
        if (wf_rec_grow_cold((void**)&rec->events, &rec->ev_cap, rec->ev_count + 1u, sizeof(WfRecEvent)))
        {
            const uint32_t rel = tok_pos >= eng->cur_fn_body_start ? (tok_pos - eng->cur_fn_body_start) : 0u;
            rec->events[rec->ev_count++] = (WfRecEvent){
                .ev_kind = ev_kind,
                .op_tok = op_tok,
                .res_ty_cls = rcls,
                .lhs_form = lf,
                .rhs_form = rf,
                .lhs_ty_cls = lt,
                .rhs_ty_cls = rt,
                .flags = flags,
                .tok_rel = rel,
                .aux = aux,
            };
            if ((flags & 1u) != 0u)
            {
                rec->funcs[rec->cur_func_idx].flags |= 4u;
            }
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_rec_func_begin_cold(
    WfEngine* eng, uint32_t fn_id, uint32_t ret_ty, uint32_t body_start, uint32_t body_end,
    uint32_t nparams, const uint32_t* param_ids, const uint32_t* param_tys, bool is_var, bool is_sret)
{
    WfRecorder* const rec = eng->rec;
    if (!(rec == NULL || body_end < body_start))
    {
        const uint32_t tcnt = body_end - body_start;
        if (wf_rec_grow_cold((void**)&rec->funcs, &rec->func_cap, rec->func_count + 1u, sizeof(WfRecFunc)))
        {
            if (wf_rec_grow_cold((void**)&rec->toks, &rec->tok_cap, rec->tok_count + tcnt, sizeof(WfRecTok)))
            {
                const WfTile* const tile = eng->tile;
                const uint32_t tstart = rec->tok_count;
                for (uint32_t i = 0u; i < tcnt; i += 1u)
                {
                    const uint32_t p = body_start + i;
                    rec->toks[tstart + i] = (WfRecTok){
                        .kind = tile->kind[p],
                        .tok_len = 0u,
                        .bdepth = tile->brace_depth[p],
                        .pdepth = tile->paren_depth[p],
                        .data = tile->data[p],
                    };
                }
                rec->tok_count = tstart + tcnt;

                const uint32_t fidx = rec->func_count++;
                WfRecFunc* const fn = &rec->funcs[fidx];
                memset(fn, 0, sizeof(*fn));
                fn->unit_id = rec->cur_unit;
                fn->fn_id = fn_id;
                fn->ret_ty = ret_ty;
                fn->tok_start = tstart;
                fn->tok_count = tcnt;
                fn->ev_start = rec->ev_count;
                fn->i64_base = rec->cur_i64_base;
                fn->f64_base = rec->cur_f64_base;
                fn->nparams = (uint16_t)(nparams < BUSTER_WF_MAX_PARAMS ? nparams : BUSTER_WF_MAX_PARAMS);
                fn->flags = (is_var ? 1u : 0u) | (is_sret ? 2u : 0u);
                for (uint32_t a = 0u; a < fn->nparams; a += 1u)
                {
                    fn->param_ids[a] = param_ids[a] & BUSTER_WF_PARAM_ID_MASK;
                    fn->param_tys[a] = param_tys[a];
                    fn->param_codes[a] = (uint16_t)(param_ids[a] >> BUSTER_WF_PARAM_CODE_SHIFT);
                }
                rec->cur_func_idx = fidx;
                rec->in_func = true;
            }
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_rec_func_end_cold(WfEngine* eng, uint32_t nlocals, uint32_t frame_size, uint32_t mop_delta)
{
    WfRecorder* const rec = eng->rec;
    if (!(rec == NULL || !rec->in_func))
    {
        WfRecFunc* const fn = &rec->funcs[rec->cur_func_idx];
        fn->ev_count = rec->ev_count - fn->ev_start;
        fn->mop_count = mop_delta;
        fn->frame_size = frame_size;
        fn->nlocals = (uint16_t)(nlocals < 65535u ? nlocals : 65535u);
        rec->in_func = false;
    }
}

BUSTER_WF_COLD
static void wf_rec_unit_finalize_cold(WfEngine* eng)
{
    WfRecorder* const rec = eng->rec;
    if (rec != NULL)
    {
        const uint32_t uid = rec->cur_unit;
        if (eng->ident_count > rec->max_ident_id)
        {
            rec->max_ident_id = eng->ident_count;
        }

        // Append unit's i64 and f64 literal pools:
        if (eng->i64_count > 0u && wf_rec_grow_cold((void**)&rec->i64s, &rec->i64_cap, rec->i64_count + eng->i64_count, sizeof(int64_t)))
        {
            memcpy(rec->i64s + rec->i64_count, eng->i64_pool, (size_t)eng->i64_count * sizeof(int64_t));
            rec->i64_count += eng->i64_count;
        }
        if (eng->f64_count > 0u && wf_rec_grow_cold((void**)&rec->f64s, &rec->f64_cap, rec->f64_count + eng->f64_count, sizeof(double)))
        {
            memcpy(rec->f64s + rec->f64_count, eng->f64_pool, (size_t)eng->f64_count * sizeof(double));
            rec->f64_count += eng->f64_count;
        }

        // Append unit's file-scope bindings (globals, functions, typedefs, enum constants):
        for (uint32_t id = 1u; id <= eng->ident_count; id += 1u)
        {
            const WfBind b = eng->binds[id];
            if (b == 0u)
            {
                continue;
            }
            const uint8_t kind = (uint8_t)wf_bind_sym_kind(b);
            if (kind == WF_SYM_NONE)
            {
                continue;
            }
            if (!wf_rec_grow_cold((void**)&rec->syms, &rec->sym_cap, rec->sym_count + 1u, sizeof(WfRecSym)))
            {
                break;
            }
            const uint32_t ty = wf_val_type(b);
            const uint32_t sig = wf_bind_fn_call_sig(b);
            const uint32_t aux = kind == WF_SYM_FUNC ? (sig < BUSTER_WF_FUNC_OVERLOAD_SIG ? sig : 0u) : eng->ident_sym_idx[id];
            const int64_t val = wf_bind_is_imm(b) ? (int64_t)wf_val_disp(b) : 0;
            rec->syms[rec->sym_count++] = (WfRecSym){
                .unit_id = uid,
                .ident_id = id,
                .ty = ty,
                .aux = aux,
                .val = val,
                .kind = kind,
                .code = wf_ident_code(eng, id),
            };
        }

        // Append unit's struct/union layouts and field lists:
        for (uint32_t sid = 1u; sid <= eng->struct_count; sid += 1u)
        {
            const WfStructInfo* const si = &eng->structs[sid];
            if (!wf_rec_grow_cold((void**)&rec->structs, &rec->struct_cap, rec->struct_count + 1u, sizeof(WfRecStruct)))
            {
                break;
            }
            const uint32_t fstart = rec->field_count;
            uint32_t fcnt = 0u;
            uint32_t fi = si->first_field;
            uint32_t guard = 0u;
            while (fi != 0u && fi < eng->struct_field_count && guard < 4096u)
            {
                const WfStructField* const sf = &eng->struct_fields[fi];
                if (!wf_rec_grow_cold((void**)&rec->fields, &rec->field_cap, rec->field_count + 1u, sizeof(WfRecField)))
                {
                    break;
                }
                rec->fields[rec->field_count++] = (WfRecField){
                    .ident_id = sf->field_id,
                    .byte_off = sf->byte_off,
                    .ty = sf->field_type,
                    .bf_pos = wf_ty_is_bitfield(sf->field_type) ? (uint8_t)wf_field_bit_off(sf) : 0u,
                    .bf_width = (uint8_t)((sf->bf_meta >> 8) & 0xffu),
                    .code = (uint16_t)wf_field_code(sf),
                };
                fcnt += 1u;
                fi = sf->next_field;
                guard += 1u;
            }
            rec->structs[rec->struct_count++] = (WfRecStruct){
                .unit_id = uid,
                .sid = sid,
                .size = si->size,
                .align = si->align,
                .first_field = fstart,
                .field_count = fcnt,
                .is_union = 0u,
                .is_vector = si->is_vector ? 1u : 0u,
                .pad = 0u,
            };
        }
        // And the unit's types that have rows, which the codes above number:
        const uint32_t nt = eng->type_row_count;
        if (nt != 0u && wf_rec_grow_cold((void**)&rec->types, &rec->type_cap, rec->type_count + nt, sizeof(WfRecType)))
        {
            for (uint32_t n = 1u; n <= nt; n += 1u)
            {
                rec->types[rec->type_count++] = (WfRecType){
                    .unit_id = uid,
                    .number = n,
                    .row = eng->types->slots[n].row,
                    .enum_word = eng->types->slots[n].row.kind == WF_ROW_ENUM ? eng->types->slots[n].info.word : 0u,
                };
            }
        }
        rec->cur_unit += 1u;
    }
}

BUSTER_WF_COLD
static bool wf_rec_write_all_cold(int fd, const void* buf, size_t nbytes)
{
    bool result;
    bool done = false;
    const uint8_t* p = (const uint8_t*)buf;
    size_t sent = 0u;
    while (sent < nbytes)
    {
        const ssize_t w = write(fd, p + sent, nbytes - sent);
        if (w <= 0)
        {
            result = false;
            done = true;
            break;
        }
        sent += (size_t)w;
    }
    if (!done)
    {
        result = true;
    }
    return result;
}

BUSTER_WF_COLD BUSTER_MAYBE_UNUSED
static bool wf_rec_write_file_cold(const WfRecorder* rec, const char* path)
{
    bool result;
    if (rec == NULL || path == NULL)
    {
        result = false;
    }
    else
    {
        const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0)
        {
            result = false;
        }
        else
        {
            const WfRecFileHeader hdr = {
                .magic = BUSTER_WF_REC_MAGIC,
                .version = BUSTER_WF_REC_VERSION,
                .n_units = rec->cur_unit,
                .n_funcs = rec->func_count,
                .n_syms = rec->sym_count,
                .n_structs = rec->struct_count,
                .n_fields = rec->field_count,
                .n_toks = rec->tok_count,
                .n_events = rec->ev_count,
                .n_i64s = rec->i64_count,
                .n_f64s = rec->f64_count,
                .n_idents = rec->max_ident_id,
                .n_types = rec->type_count,
            };
            bool ok = wf_rec_write_all_cold(fd, &hdr, sizeof(hdr)) &&
                      wf_rec_write_all_cold(fd, rec->funcs, (size_t)rec->func_count * sizeof(WfRecFunc)) &&
                      wf_rec_write_all_cold(fd, rec->syms, (size_t)rec->sym_count * sizeof(WfRecSym)) &&
                      wf_rec_write_all_cold(fd, rec->structs, (size_t)rec->struct_count * sizeof(WfRecStruct)) &&
                      wf_rec_write_all_cold(fd, rec->fields, (size_t)rec->field_count * sizeof(WfRecField)) &&
                      wf_rec_write_all_cold(fd, rec->toks, (size_t)rec->tok_count * sizeof(WfRecTok)) &&
                      wf_rec_write_all_cold(fd, rec->events, (size_t)rec->ev_count * sizeof(WfRecEvent)) &&
                      wf_rec_write_all_cold(fd, rec->i64s, (size_t)rec->i64_count * sizeof(int64_t)) &&
                      wf_rec_write_all_cold(fd, rec->f64s, (size_t)rec->f64_count * sizeof(double)) &&
                      wf_rec_write_all_cold(fd, rec->types, (size_t)rec->type_count * sizeof(WfRecType));
            if (close(fd) != 0)
            {
                ok = false;
            }
            result = ok;
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_call_args_cold(WfEngine* eng, const uint32_t* arg_s, const uint32_t* arg_e, uint32_t nargs)
{
    WfCensus* const c = eng->census;
    if (c != NULL)
    {
        const WfTile* const tile = eng->tile;
        const uint8_t* const kinds = tile->kind;
        const uint32_t* const datas = tile->data;
        const uint32_t lim = nargs < BUSTER_WF_MAX_PARAMS ? nargs : BUSTER_WF_MAX_PARAMS;
        for (uint32_t a = 0u; a < lim; a += 1u)
        {
            const uint32_t as = arg_s[a];
            const uint32_t ae = arg_e[a];
            uint32_t form = WF_CFORM_TEMP;
            if (ae <= as)
            {
                form = WF_CFORM_NONE;
            }
            else if (ae == as + 1u)
            {
                const uint8_t k = kinds[as];
                if (k == WF_TOK_INT || k == WF_TOK_CHAR || k == WF_TOK_INT64 || k == WF_TOK_FLOAT)
                {
                    form = WF_CFORM_IMM;
                }
                else if (k == WF_TOK_STR)
                {
                    form = WF_CFORM_GLOBAL;
                }
                else if (k == WF_TOK_IDENT)
                {
                    const WfBind b = eng->binds[datas[as]];
                    if (wf_bind_is_local_reg(b))
                    {
                        form = WF_CFORM_HOME;
                    }
                    else if (wf_bind_is_local_stack(b))
                    {
                        form = WF_CFORM_FRAME;
                    }
                    else if (wf_bind_is_imm(b))
                    {
                        form = WF_CFORM_IMM;
                    }
                    else
                    {
                        form = WF_CFORM_GLOBAL;
                    }
                }
            }
            else if (ae == as + 3u && (kinds[as + 1u] == WF_TOK_ARROW || kinds[as + 1u] == WF_TOK_DOT))
            {
                form = WF_CFORM_MEM;
            }
            c->call_arg_forms[form] += 1u;
        }
    }
}

// #5521 M0.3 / #5535 review fix: Exact lowered-CFG acyclicity & Hecht-Ullman dominator-back-edge
// reducibility analyzer over emitted control-flow micro-ops (trace-only; excluded from buster-cc).
typedef struct WfCfgLblMap WfCfgLblMap;
struct WfCfgLblMap
{
    uint32_t lbl;
    uint32_t bb;
};

typedef struct WfCfgEdge WfCfgEdge;
struct WfCfgEdge
{
    uint32_t src;
    uint32_t dst;
};

typedef struct WfCfgLblPos WfCfgLblPos;
struct WfCfgLblPos
{
    uint32_t id;
    uint32_t pos;
};

typedef struct WfCfgGotoPos WfCfgGotoPos;
struct WfCfgGotoPos
{
    uint32_t target_id;
    uint32_t pos;
};

typedef struct WfCfgSummary WfCfgSummary;
struct WfCfgSummary
{
    uint32_t struct_loops;
    uint32_t fwd_gotos;
    uint32_t bwd_gotos;
    uint32_t computed_gotos;
    bool exact_acyclic;
    bool exact_irreducible;
    bool unresolved_ind;
    bool incomplete;
};

BUSTER_WF_PRESERVE_COLD
static void wf_census_push_cfg_ev_cold(WfCensus* c, uint8_t op, uint32_t lbl)
{
    if (c != NULL)
    {
        if (c->cfg_ev_count == c->cfg_ev_cap)
        {
            const uint32_t ncap = c->cfg_ev_cap != 0u ? (c->cfg_ev_cap * 2u) : 256u;
            if (ncap > c->cfg_ev_cap)
            {
                WfCfgEv* const nev = (WfCfgEv*)realloc(c->cfg_evs, (size_t)ncap * sizeof(WfCfgEv));
                if (nev != NULL)
                {
                    c->cfg_evs = nev;
                    c->cfg_ev_cap = ncap;
                }
                else
                {
                    c->cfg_oom = 1u;
                }
            }
            else
            {
                c->cfg_oom = 1u;
            }
        }
        if (c->cfg_ev_count < c->cfg_ev_cap)
        {
            c->cfg_evs[c->cfg_ev_count++] = (WfCfgEv){
                .lbl = lbl,
                .op = op,
                .pad = { 0u, 0u, 0u },
            };
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_drain_mops_cold(WfEngine* eng)
{
    WfCensus* const c = eng->census;
    if (c != NULL && c->cfg_in_func != 0u)
    {
        const uint32_t start = c->cfg_mop_cursor;
        const uint32_t end = eng->mop_count;
        for (uint32_t i = start; i < end; i += 1u)
        {
            const uint64_t mop = eng->mops[i];
            const uint32_t flags = (uint32_t)((mop >> 20) & 0xffu);
            if ((flags & (BUSTER_WF_MOP_FLAG_RAW | BUSTER_WF_MOP_FLAG_BRANCH)) == (BUSTER_WF_MOP_FLAG_RAW | BUSTER_WF_MOP_FLAG_BRANCH))
            {
                // A jump-table entry (#5744) is an edge to its label, as the compare chain's `je` was.
                wf_census_push_cfg_ev_cold(c, (uint8_t)WF_CFG_EV_JCC, (uint32_t)(mop >> 32));
                c->cfg_had_non_label = 0u;
                continue;
            }
            if ((flags & BUSTER_WF_MOP_FLAG_RAW) != 0u)
            {
                c->cfg_had_non_label = 1u;
                continue;
            }
            const uint32_t op = (uint32_t)(mop & 0x3fu);
            const uint32_t hi = (uint32_t)(mop >> 32);
            if (op == WF_MOP_LABEL)
            {
                const uint8_t ev = c->cfg_had_non_label != 0u ? (uint8_t)WF_CFG_EV_LABEL_SPLIT : (uint8_t)WF_CFG_EV_LABEL_ALIAS;
                wf_census_push_cfg_ev_cold(c, ev, hi);
                c->cfg_had_non_label = 0u;
            }
            else if (op == WF_MOP_JMP_REL32)
            {
                wf_census_push_cfg_ev_cold(c, (uint8_t)WF_CFG_EV_JMP, hi);
                c->cfg_had_non_label = 0u;
            }
            else if (op == WF_MOP_JCC_REL32)
            {
                wf_census_push_cfg_ev_cold(c, (uint8_t)WF_CFG_EV_JCC, hi);
                c->cfg_had_non_label = 0u;
            }
            else if (op == WF_MOP_RET || op == WF_MOP_LEAVE_RET)
            {
                wf_census_push_cfg_ev_cold(c, (uint8_t)WF_CFG_EV_RET, 0u);
                c->cfg_had_non_label = 0u;
            }
            else if (op != WF_MOP_NOP)
            {
                c->cfg_had_non_label = 1u;
            }
        }
        c->cfg_mop_cursor = end;
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_note_ind_jmp_cold(WfEngine* eng)
{
    WfCensus* const c = eng->census;
    if (c != NULL && c->cfg_in_func != 0u)
    {
        wf_census_drain_mops_cold(eng);
        wf_census_push_cfg_ev_cold(c, (uint8_t)WF_CFG_EV_IND_JMP, 0u);
        c->cfg_had_non_label = 0u;
    }
}

// After a jump table (#5744): its entries were drained as conditional edges; the last one ends the dispatch as the
// chain's `jmp default` did, with no edge into the code after the table.
BUSTER_WF_PRESERVE_COLD
static void wf_census_note_switch_table_cold(WfEngine* eng)
{
    WfCensus* const c = eng->census;
    if (c != NULL && c->cfg_in_func != 0u)
    {
        wf_census_drain_mops_cold(eng);
        if (c->cfg_ev_count != 0u && c->cfg_evs[c->cfg_ev_count - 1u].op == WF_CFG_EV_JCC)
        {
            c->cfg_evs[c->cfg_ev_count - 1u].op = (uint8_t)WF_CFG_EV_JMP;
        }
        c->cfg_had_non_label = 0u;
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_release_cold(WfCensus* c)
{
    if (c != NULL)
    {
        free(c->cfg_evs);
        c->cfg_evs = NULL;
        c->cfg_ev_count = 0u;
        c->cfg_ev_cap = 0u;
    }
}

BUSTER_WF_COLD
static uint32_t wf_cfg_find_lbl_bb(const WfCfgLblMap* map, uint32_t n, uint32_t lbl)
{
    uint32_t found = UINT32_MAX;
    uint32_t lo = 0u;
    uint32_t hi = n;
    while (lo < hi)
    {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        if (map[mid].lbl < lbl)
        {
            lo = mid + 1u;
        }
        else if (map[mid].lbl > lbl)
        {
            hi = mid;
        }
        else
        {
            found = map[mid].bb;
            break;
        }
    }
    return found;
}

BUSTER_WF_COLD
static bool wf_cfg_dom_dominates(const uint32_t* idom, uint32_t dom, uint32_t node)
{
    uint32_t cur = node;
    while (cur > dom)
    {
        cur = idom[cur];
    }
    return cur == dom;
}

// Exact CFG analysis over actual lowered direct-branch control-flow events:
//   0. Functions with missing events/OOM or unresolved branch labels are reported as `incomplete` (never classified).
//      Functions with computed-goto indirect jumps (WF_CFG_EV_IND_JMP) are reported separately as `unresolved_indirect`
//      rather than fabricating conservative cross-edges across disjoint jump targets (#5536 review fix).
//   1. Builds basic blocks directly from WF_MOP_LABEL / JMP / JCC / RET events (zero token heuristics).
//   2. Computes reachability + Reverse Post-Order (RPO) from entry block 0 via iterative DFS (zero recursion).
//   3. Exact acyclicity via Kahn's topological sort over the reachable CFG.
//   4. Exact reducibility via iterative Cooper-Harvey-Kennedy immediate dominators + Hecht-Ullman theorem:
//      a reachable CFG is reducible iff deleting all dominator back-edges (u -> w where w dom u) yields a DAG.
BUSTER_WF_COLD
static void wf_census_analyze_lowered_cfg_cold(
    const WfCensus* c, bool* out_acyclic, bool* out_irreducible, bool* out_unresolved_ind, bool* out_incomplete)
{
    bool acyclic = false;
    bool irreducible = false;
    bool unresolved_ind = false;
    bool incomplete = false;
    if (c == NULL || c->cfg_oom != 0u)
    {
        incomplete = true;
    }
    else if (c->cfg_ev_count == 0u)
    {
        acyclic = true;
    }
    else
    {
        const uint32_t nev = c->cfg_ev_count;
        for (uint32_t i = 0u; i < nev; i += 1u)
        {
            if (c->cfg_evs[i].op == WF_CFG_EV_IND_JMP)
            {
                unresolved_ind = true;
                break;
            }
        }
        if (!unresolved_ind)
        {
            const uint32_t cap = nev + 1u;
            WfCfgLblMap* const lbl_map = (WfCfgLblMap*)malloc((size_t)cap * sizeof(WfCfgLblMap));
            WfCfgEdge* const fall_edges = (WfCfgEdge*)malloc((size_t)cap * sizeof(WfCfgEdge));
            WfCfgEdge* const br_edges = (WfCfgEdge*)malloc((size_t)cap * sizeof(WfCfgEdge));
            uint32_t nlbl = 0u;
            uint32_t nfall = 0u;
            uint32_t nbr = 0u;

            if (lbl_map == NULL || fall_edges == NULL || br_edges == NULL)
            {
                incomplete = true;
            }
            else
            {
                uint32_t nb = 1u;
                uint32_t cur = 0u;
                bool prev_was_term = false;
                bool at_empty_start = true;
                for (uint32_t i = 0u; i < nev; i += 1u)
                {
                    const WfCfgEv ev = c->cfg_evs[i];
                    if (ev.op == WF_CFG_EV_LABEL_ALIAS)
                    {
                        if (prev_was_term)
                        {
                            cur = nb++;
                            prev_was_term = false;
                            at_empty_start = true;
                        }
                        else if (!at_empty_start)
                        {
                            const uint32_t nxt = nb++;
                            fall_edges[nfall++] = (WfCfgEdge){ .src = cur, .dst = nxt };
                            cur = nxt;
                            at_empty_start = true;
                        }
                        lbl_map[nlbl++] = (WfCfgLblMap){ .lbl = ev.lbl, .bb = cur };
                    }
                    else if (ev.op == WF_CFG_EV_LABEL_SPLIT)
                    {
                        const uint32_t nxt = nb++;
                        if (!prev_was_term)
                        {
                            fall_edges[nfall++] = (WfCfgEdge){ .src = cur, .dst = nxt };
                        }
                        cur = nxt;
                        prev_was_term = false;
                        at_empty_start = true;
                        lbl_map[nlbl++] = (WfCfgLblMap){ .lbl = ev.lbl, .bb = cur };
                    }
                    else if (ev.op == WF_CFG_EV_JMP)
                    {
                        if (prev_was_term)
                        {
                            cur = nb++;
                        }
                        br_edges[nbr++] = (WfCfgEdge){ .src = cur, .dst = ev.lbl };
                        prev_was_term = true;
                        at_empty_start = false;
                    }
                    else if (ev.op == WF_CFG_EV_JCC)
                    {
                        if (prev_was_term)
                        {
                            cur = nb++;
                        }
                        br_edges[nbr++] = (WfCfgEdge){ .src = cur, .dst = ev.lbl };
                        const uint32_t nxt = nb++;
                        fall_edges[nfall++] = (WfCfgEdge){ .src = cur, .dst = nxt };
                        cur = nxt;
                        prev_was_term = false;
                        at_empty_start = true;
                    }
                    else if (ev.op == WF_CFG_EV_RET)
                    {
                        if (prev_was_term)
                        {
                            cur = nb++;
                        }
                        prev_was_term = true;
                        at_empty_start = false;
                    }
                }

                // Shell-sort label map by label ID for O(log nlbl) resolution.
                for (uint32_t gap = nlbl >> 1; gap > 0u; gap >>= 1)
                {
                    for (uint32_t i = gap; i < nlbl; i += 1u)
                    {
                        const WfCfgLblMap tmp = lbl_map[i];
                        uint32_t j = i;
                        while (j >= gap && lbl_map[j - gap].lbl > tmp.lbl)
                        {
                            lbl_map[j] = lbl_map[j - gap];
                            j -= gap;
                        }
                        lbl_map[j] = tmp;
                    }
                }

                // Resolve direct-branch target blocks and count degrees.
                uint32_t* const deg = (uint32_t*)calloc(nb + 1u, sizeof(uint32_t));
                uint32_t* const br_dst_bb = (uint32_t*)malloc((size_t)(nbr > 0u ? nbr : 1u) * sizeof(uint32_t));
                if (deg == NULL || br_dst_bb == NULL)
                {
                    incomplete = true;
                }
                else
                {
                    uint32_t total_edges = 0u;
                    for (uint32_t i = 0u; i < nfall; i += 1u)
                    {
                        deg[fall_edges[i].src] += 1u;
                        total_edges += 1u;
                    }
                    for (uint32_t i = 0u; i < nbr; i += 1u)
                    {
                        const uint32_t dst = wf_cfg_find_lbl_bb(lbl_map, nlbl, br_edges[i].dst);
                        br_dst_bb[i] = dst;
                        if (dst < nb)
                        {
                            deg[br_edges[i].src] += 1u;
                            total_edges += 1u;
                        }
                        else
                        {
                            incomplete = true;
                        }
                    }

                    if (!incomplete)
                    {
                        uint32_t* const head = (uint32_t*)calloc(nb + 1u, sizeof(uint32_t));
                        uint32_t* const to = (uint32_t*)malloc((size_t)(total_edges > 0u ? total_edges : 1u) * sizeof(uint32_t));
                        uint32_t* const fill = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                        if (head == NULL || to == NULL || fill == NULL)
                        {
                            incomplete = true;
                        }
                        else
                        {
                            for (uint32_t u = 0u; u < nb; u += 1u)
                            {
                                head[u + 1u] = head[u] + deg[u];
                            }
                            memcpy(fill, head, (size_t)nb * sizeof(uint32_t));
                            for (uint32_t i = 0u; i < nfall; i += 1u)
                            {
                                to[fill[fall_edges[i].src]++] = fall_edges[i].dst;
                            }
                            for (uint32_t i = 0u; i < nbr; i += 1u)
                            {
                                to[fill[br_edges[i].src]++] = br_dst_bb[i];
                            }

                            // Iterative DFS from entry 0 -> reachable set + Reverse Post-Order (RPO).
                            uint8_t* const vis = (uint8_t*)calloc(nb, 1u);
                            uint32_t* const dfs_u = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                            uint32_t* const dfs_e = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                            uint32_t* const po = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                            uint32_t* const rpo = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                            uint32_t* const rpo_id = (uint32_t*)malloc((size_t)nb * sizeof(uint32_t));
                            if (vis == NULL || dfs_u == NULL || dfs_e == NULL || po == NULL || rpo == NULL || rpo_id == NULL)
                            {
                                incomplete = true;
                            }
                            else
                            {
                                for (uint32_t u = 0u; u < nb; u += 1u)
                                {
                                    rpo_id[u] = UINT32_MAX;
                                }
                                uint32_t dtop = 0u;
                                uint32_t nr = 0u;
                                vis[0] = 1u;
                                dfs_u[dtop] = 0u;
                                dfs_e[dtop] = head[0];
                                dtop += 1u;
                                while (dtop > 0u)
                                {
                                    const uint32_t u = dfs_u[dtop - 1u];
                                    const uint32_t e = dfs_e[dtop - 1u];
                                    if (e < head[u + 1u])
                                    {
                                        dfs_e[dtop - 1u] = e + 1u;
                                        const uint32_t w = to[e];
                                        if (vis[w] == 0u)
                                        {
                                            vis[w] = 1u;
                                            dfs_u[dtop] = w;
                                            dfs_e[dtop] = head[w];
                                            dtop += 1u;
                                        }
                                    }
                                    else
                                    {
                                        dtop -= 1u;
                                        po[nr++] = u;
                                    }
                                }
                                for (uint32_t i = 0u; i < nr; i += 1u)
                                {
                                    const uint32_t u = po[nr - 1u - i];
                                    rpo[i] = u;
                                    rpo_id[u] = i;
                                }

                                // Build reachable CSR graph in RPO index space (0 .. nr-1).
                                uint32_t* const rdeg = (uint32_t*)calloc(nr + 1u, sizeof(uint32_t));
                                uint32_t* const pdeg = (uint32_t*)calloc(nr + 1u, sizeof(uint32_t));
                                uint32_t* const indeg = (uint32_t*)calloc(nr, sizeof(uint32_t));
                                uint32_t* const q = (uint32_t*)malloc((size_t)nr * sizeof(uint32_t));
                                if (rdeg == NULL || pdeg == NULL || indeg == NULL || q == NULL)
                                {
                                    incomplete = true;
                                }
                                else
                                {
                                    uint32_t nre = 0u;
                                    for (uint32_t iu = 0u; iu < nr; iu += 1u)
                                    {
                                        const uint32_t u = rpo[iu];
                                        for (uint32_t e = head[u]; e < head[u + 1u]; e += 1u)
                                        {
                                            const uint32_t iw = rpo_id[to[e]];
                                            if (iw < nr)
                                            {
                                                rdeg[iu] += 1u;
                                                pdeg[iw] += 1u;
                                                indeg[iw] += 1u;
                                                nre += 1u;
                                            }
                                        }
                                    }
                                    uint32_t* const rhead = (uint32_t*)calloc(nr + 1u, sizeof(uint32_t));
                                    uint32_t* const rto = (uint32_t*)malloc((size_t)(nre > 0u ? nre : 1u) * sizeof(uint32_t));
                                    uint32_t* const phead = (uint32_t*)calloc(nr + 1u, sizeof(uint32_t));
                                    uint32_t* const pred = (uint32_t*)malloc((size_t)(nre > 0u ? nre : 1u) * sizeof(uint32_t));
                                    uint32_t* const rfill = (uint32_t*)malloc((size_t)nr * sizeof(uint32_t));
                                    uint32_t* const pfill = (uint32_t*)malloc((size_t)nr * sizeof(uint32_t));
                                    if (rhead == NULL || rto == NULL || phead == NULL || pred == NULL || rfill == NULL || pfill == NULL)
                                    {
                                        incomplete = true;
                                    }
                                    else
                                    {
                                        for (uint32_t i = 0u; i < nr; i += 1u)
                                        {
                                            rhead[i + 1u] = rhead[i] + rdeg[i];
                                            phead[i + 1u] = phead[i] + pdeg[i];
                                        }
                                        memcpy(rfill, rhead, (size_t)nr * sizeof(uint32_t));
                                        memcpy(pfill, phead, (size_t)nr * sizeof(uint32_t));
                                        for (uint32_t iu = 0u; iu < nr; iu += 1u)
                                        {
                                            const uint32_t u = rpo[iu];
                                            for (uint32_t e = head[u]; e < head[u + 1u]; e += 1u)
                                            {
                                                const uint32_t iw = rpo_id[to[e]];
                                                if (iw < nr)
                                                {
                                                    rto[rfill[iu]++] = iw;
                                                    pred[pfill[iw]++] = iu;
                                                }
                                            }
                                        }

                                        // Exact acyclicity check via Kahn's topological sort over full reachable CFG.
                                        uint32_t qh = 0u;
                                        uint32_t qt = 0u;
                                        for (uint32_t i = 0u; i < nr; i += 1u)
                                        {
                                            if (indeg[i] == 0u)
                                            {
                                                q[qt++] = i;
                                            }
                                        }
                                        while (qh < qt)
                                        {
                                            const uint32_t iu = q[qh++];
                                            for (uint32_t e = rhead[iu]; e < rhead[iu + 1u]; e += 1u)
                                            {
                                                const uint32_t iw = rto[e];
                                                indeg[iw] -= 1u;
                                                if (indeg[iw] == 0u)
                                                {
                                                    q[qt++] = iw;
                                                }
                                            }
                                        }
                                        acyclic = (qt == nr);

                                        // Exact reducibility check (Hecht & Ullman 1974): only cyclic CFGs can be irreducible.
                                        if (!acyclic)
                                        {
                                            uint32_t* const idom = (uint32_t*)malloc((size_t)nr * sizeof(uint32_t));
                                            if (idom == NULL)
                                            {
                                                incomplete = true;
                                            }
                                            else
                                            {
                                                idom[0] = 0u;
                                                for (uint32_t i = 1u; i < nr; i += 1u)
                                                {
                                                    idom[i] = UINT32_MAX;
                                                }
                                                bool changed = true;
                                                while (changed)
                                                {
                                                    changed = false;
                                                    for (uint32_t b = 1u; b < nr; b += 1u)
                                                    {
                                                        uint32_t new_idom = UINT32_MAX;
                                                        for (uint32_t e = phead[b]; e < phead[b + 1u]; e += 1u)
                                                        {
                                                            const uint32_t p = pred[e];
                                                            if (idom[p] != UINT32_MAX)
                                                            {
                                                                if (new_idom == UINT32_MAX)
                                                                {
                                                                    new_idom = p;
                                                                }
                                                                else
                                                                {
                                                                    uint32_t f1 = p;
                                                                    uint32_t f2 = new_idom;
                                                                    while (f1 != f2)
                                                                    {
                                                                        while (f1 > f2)
                                                                        {
                                                                            f1 = idom[f1];
                                                                        }
                                                                        while (f2 > f1)
                                                                        {
                                                                            f2 = idom[f2];
                                                                        }
                                                                    }
                                                                    new_idom = f1;
                                                                }
                                                            }
                                                        }
                                                        if (new_idom != UINT32_MAX && idom[b] != new_idom)
                                                        {
                                                            idom[b] = new_idom;
                                                            changed = true;
                                                        }
                                                    }
                                                }
                                                // Delete all dominator back-edges (iu -> iw where iw dom iu); check remaining DAG.
                                                memset(indeg, 0, (size_t)nr * sizeof(uint32_t));
                                                for (uint32_t iu = 0u; iu < nr; iu += 1u)
                                                {
                                                    for (uint32_t e = rhead[iu]; e < rhead[iu + 1u]; e += 1u)
                                                    {
                                                        const uint32_t iw = rto[e];
                                                        if (!wf_cfg_dom_dominates(idom, iw, iu))
                                                        {
                                                            indeg[iw] += 1u;
                                                        }
                                                    }
                                                }
                                                qh = 0u;
                                                qt = 0u;
                                                for (uint32_t i = 0u; i < nr; i += 1u)
                                                {
                                                    if (indeg[i] == 0u)
                                                    {
                                                        q[qt++] = i;
                                                    }
                                                }
                                                while (qh < qt)
                                                {
                                                    const uint32_t iu = q[qh++];
                                                    for (uint32_t e = rhead[iu]; e < rhead[iu + 1u]; e += 1u)
                                                    {
                                                        const uint32_t iw = rto[e];
                                                        if (!wf_cfg_dom_dominates(idom, iw, iu))
                                                        {
                                                            indeg[iw] -= 1u;
                                                            if (indeg[iw] == 0u)
                                                            {
                                                                q[qt++] = iw;
                                                            }
                                                        }
                                                    }
                                                }
                                                irreducible = (qt < nr);
                                                free(idom);
                                            }
                                        }
                                    }
                                    free(rhead);
                                    free(rto);
                                    free(phead);
                                    free(pred);
                                    free(rfill);
                                    free(pfill);
                                }
                                free(rdeg);
                                free(pdeg);
                                free(indeg);
                                free(q);
                            }
                            free(vis);
                            free(dfs_u);
                            free(dfs_e);
                            free(po);
                            free(rpo);
                            free(rpo_id);
                        }
                        free(head);
                        free(to);
                        free(fill);
                    }
                }
                free(deg);
                free(br_dst_bb);
            }
            free(lbl_map);
            free(fall_edges);
            free(br_edges);
        }
    }
    if (incomplete || unresolved_ind)
    {
        acyclic = false;
        irreducible = false;
    }
    *out_acyclic = acyclic;
    *out_irreducible = irreducible;
    *out_unresolved_ind = unresolved_ind;
    *out_incomplete = incomplete;
}

// Syntactic structured-loop and goto-direction summary counts paired with exact lowered-CFG acyclicity/irreducibility.
BUSTER_WF_COLD
static void wf_census_analyze_cfg_cold(
    const WfCensus* c, const WfTile* tile, uint32_t body_start, uint32_t body_end, WfCfgSummary* out)
{
    memset(out, 0, sizeof(*out));
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;

    uint32_t lbl_cap = 64u;
    uint32_t goto_cap = 64u;
    uint32_t nlbls = 0u;
    uint32_t ngotos = 0u;
    WfCfgLblPos* lbls = (WfCfgLblPos*)malloc((size_t)lbl_cap * sizeof(WfCfgLblPos));
    WfCfgGotoPos* gotos = (WfCfgGotoPos*)malloc((size_t)goto_cap * sizeof(WfCfgGotoPos));

    // Track `do` loops only to avoid double-counting the trailing `while (cond);`.
    uint8_t do_bdepths[128];
    uint8_t do_single[128];
    uint32_t ndo = 0u;
    bool stmt_start = true;
    bool syntax_oom = (lbls == NULL || gotos == NULL);

    if (!syntax_oom)
    {
        for (uint32_t i = body_start; i < body_end; i += 1u)
        {
            const uint8_t k = kinds[i];
            const uint8_t bd = bdepths[i];
            const uint8_t pd = pdepths[i];

            if (k == WF_TOK_RBRACE)
            {
                while (ndo > 0u && do_single[ndo - 1u] == 0u && bd < do_bdepths[ndo - 1u])
                {
                    ndo -= 1u;
                    if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_KW_WHILE)
                    {
                        uint32_t q = i + 2u;
                        if (q < body_end && kinds[q] == WF_TOK_LPAREN)
                        {
                            const uint8_t target_pd = pdepths[q];
                            q += 1u;
                            while (q < body_end && !(kinds[q] == WF_TOK_RPAREN && pdepths[q] == target_pd - 1u))
                            {
                                q += 1u;
                            }
                            if (q < body_end)
                            {
                                q += 1u;
                            }
                            if (q < body_end && kinds[q] == WF_TOK_SEMI)
                            {
                                i = q;
                            }
                        }
                    }
                }
                while (ndo > 0u && do_single[ndo - 1u] != 0u && bd <= do_bdepths[ndo - 1u])
                {
                    ndo -= 1u;
                }
                stmt_start = true;
                continue;
            }

            if (stmt_start && k == WF_TOK_IDENT && i + 1u < body_end && kinds[i + 1u] == WF_TOK_COLON)
            {
                if (nlbls == lbl_cap)
                {
                    const uint32_t ncap = lbl_cap * 2u;
                    if (ncap > lbl_cap)
                    {
                        WfCfgLblPos* const nl = (WfCfgLblPos*)realloc(lbls, (size_t)ncap * sizeof(WfCfgLblPos));
                        if (nl != NULL)
                        {
                            lbls = nl;
                            lbl_cap = ncap;
                        }
                        else
                        {
                            syntax_oom = true;
                        }
                    }
                    else
                    {
                        syntax_oom = true;
                    }
                }
                if (nlbls < lbl_cap)
                {
                    lbls[nlbls++] = (WfCfgLblPos){ .id = datas[i], .pos = i };
                }
                i += 1u;
                stmt_start = true;
                continue;
            }

            if (k == WF_TOK_KW_FOR || k == WF_TOK_KW_WHILE || k == WF_TOK_KW_DO)
            {
                out->struct_loops += 1u;
                if (k == WF_TOK_KW_DO)
                {
                    if (ndo < 128u && i + 1u < body_end)
                    {
                        const bool braced = (kinds[i + 1u] == WF_TOK_LBRACE);
                        do_bdepths[ndo] = braced ? bdepths[i + 1u] : bd;
                        do_single[ndo] = braced ? 0u : 1u;
                        ndo += 1u;
                    }
                }
                else if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_LPAREN)
                {
                    uint32_t q = i + 1u;
                    const uint8_t lp_pd = pdepths[q];
                    q += 1u;
                    while (q < body_end && !(kinds[q] == WF_TOK_RPAREN && pdepths[q] == lp_pd - 1u))
                    {
                        q += 1u;
                    }
                    if (q < body_end)
                    {
                        i = q;
                    }
                }
                stmt_start = true;
                continue;
            }
            if (k == WF_TOK_KW_IF && i + 1u < body_end && kinds[i + 1u] == WF_TOK_LPAREN)
            {
                uint32_t q = i + 1u;
                const uint8_t lp_pd = pdepths[q];
                q += 1u;
                while (q < body_end && !(kinds[q] == WF_TOK_RPAREN && pdepths[q] == lp_pd - 1u))
                {
                    q += 1u;
                }
                if (q < body_end)
                {
                    i = q;
                }
                stmt_start = true;
                continue;
            }
            if (k == WF_TOK_KW_ELSE)
            {
                stmt_start = true;
                continue;
            }
            if (k == WF_TOK_KW_GOTO)
            {
                if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_STAR)
                {
                    out->computed_gotos += 1u;
                }
                else if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_IDENT)
                {
                    if (ngotos == goto_cap)
                    {
                        const uint32_t ncap = goto_cap * 2u;
                        if (ncap > goto_cap)
                        {
                            WfCfgGotoPos* const ng = (WfCfgGotoPos*)realloc(gotos, (size_t)ncap * sizeof(WfCfgGotoPos));
                            if (ng != NULL)
                            {
                                gotos = ng;
                                goto_cap = ncap;
                            }
                            else
                            {
                                syntax_oom = true;
                            }
                        }
                        else
                        {
                            syntax_oom = true;
                        }
                    }
                    if (ngotos < goto_cap)
                    {
                        gotos[ngotos++] = (WfCfgGotoPos){ .target_id = datas[i + 1u], .pos = i };
                    }
                }
            }

            if (k == WF_TOK_SEMI && pd == 0u)
            {
                while (ndo > 0u && do_single[ndo - 1u] != 0u && bd <= do_bdepths[ndo - 1u])
                {
                    ndo -= 1u;
                    if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_KW_WHILE)
                    {
                        uint32_t q = i + 2u;
                        if (q < body_end && kinds[q] == WF_TOK_LPAREN)
                        {
                            const uint8_t target_pd = pdepths[q];
                            q += 1u;
                            while (q < body_end && !(kinds[q] == WF_TOK_RPAREN && pdepths[q] == target_pd - 1u))
                            {
                                q += 1u;
                            }
                            if (q < body_end)
                            {
                                q += 1u;
                            }
                            if (q < body_end && kinds[q] == WF_TOK_SEMI)
                            {
                                i = q;
                            }
                        }
                    }
                }
                stmt_start = true;
            }
            else if (k == WF_TOK_LBRACE || k == WF_TOK_COLON)
            {
                stmt_start = true;
            }
            else
            {
                stmt_start = false;
            }
        }

        for (uint32_t gi = 0u; gi < ngotos; gi += 1u)
        {
            for (uint32_t li = 0u; li < nlbls; li += 1u)
            {
                if (lbls[li].id == gotos[gi].target_id)
                {
                    if (lbls[li].pos < gotos[gi].pos)
                    {
                        out->bwd_gotos += 1u;
                    }
                    else
                    {
                        out->fwd_gotos += 1u;
                    }
                    break;
                }
            }
        }
    }
    free(lbls);
    free(gotos);
    wf_census_analyze_lowered_cfg_cold(c, &out->exact_acyclic, &out->exact_irreducible, &out->unresolved_ind, &out->incomplete);
    if (syntax_oom)
    {
        out->incomplete = true;
        out->exact_acyclic = false;
        out->exact_irreducible = false;
        out->unresolved_ind = false;
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_census_func_scan_cold(
    WfEngine* eng, uint32_t fn_id, uint32_t body_start, uint32_t body_end,
    uint32_t nlocals, uint32_t nparams, uint32_t mop_delta)
{
    WfCensus* const c = eng->census;
    if (!(c == NULL || body_end < body_start))
    {
        const WfTile* const tile = eng->tile;
        const uint8_t* const kinds = tile->kind;
        const uint32_t* const datas = tile->data;
        const uint8_t* const pdepths = tile->paren_depth;
        const uint32_t blen = body_end - body_start;

        c->funcs_total += 1u;
        c->toks_func_body += blen;
        c->params_total += nparams;
        c->fn_total_mops += mop_delta;

        WfCfgSummary cfg;
        wf_census_analyze_cfg_cold(c, tile, body_start, body_end, &cfg);
        const bool exact_cfg = !cfg.incomplete && !cfg.unresolved_ind;
        const bool irred = exact_cfg && cfg.exact_irreducible;
        const bool is_acyclic = exact_cfg && cfg.exact_acyclic;
        const uint64_t exp_calls = c->cur_fn_explicit_calls;
        const uint64_t imp_calls = c->cur_fn_implicit_calls;
        const bool is_leaf = (exp_calls == 0u && imp_calls == 0u);
        if (cfg.struct_loops > 0u)
        {
            c->fn_with_struct_loop += 1u;
        }
        if (cfg.fwd_gotos > 0u)
        {
            c->fn_with_fwd_goto += 1u;
        }
        if (cfg.bwd_gotos > 0u)
        {
            c->fn_with_bwd_goto += 1u;
            if (cfg.struct_loops == 0u)
            {
                c->fn_bwd_goto_no_struct_loop += 1u;
            }
        }
        if (cfg.computed_gotos > 0u)
        {
            c->fn_with_computed_goto += 1u;
        }
        if (cfg.incomplete)
        {
            c->fn_cfg_incomplete += 1u;
        }
        else if (cfg.unresolved_ind)
        {
            c->fn_cfg_unresolved_ind += 1u;
        }
        else
        {
            if (irred)
            {
                c->fn_irreducible_goto_duff += 1u;
            }
            if (is_acyclic)
            {
                c->fn_acyclic += 1u;
            }
        }
        if (is_leaf)
        {
            c->fn_leaf_true += 1u;
        }
        else if (exp_calls == 0u && imp_calls > 0u)
        {
            c->fn_leaf_explicit_only += 1u;
        }
        if (is_acyclic && is_leaf)
        {
            c->fn_acyclic_leaf += 1u;
        }
        if (c->fn_tsv_fp != NULL)
        {
            const uint8_t* const fn_str = wf_ident_ptr(eng, fn_id);
            const uint32_t fn_len = eng->ident_str_len[fn_id];
            const char* const unit = c->cur_unit_name != NULL ? c->cur_unit_name : "";
            const char* const cfg_status = cfg.incomplete ? "incomplete" : (cfg.unresolved_ind ? "unresolved_indirect" : "exact");
            const int irred_col = exact_cfg ? (irred ? 1 : 0) : -1;
            const int acyclic_col = exact_cfg ? (is_acyclic ? 1 : 0) : -1;
            fprintf((FILE*)c->fn_tsv_fp,
                    "%s\t%.*s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%d\t%llu\t%llu\t%u\t%s\n",
                    unit, (int)fn_len, (const char*)fn_str,
                    blen, nparams, nlocals, mop_delta,
                    cfg.struct_loops, cfg.fwd_gotos, cfg.bwd_gotos, cfg.computed_gotos,
                    irred_col, acyclic_col,
                    (unsigned long long)exp_calls, (unsigned long long)imp_calls,
                    is_leaf ? 1u : 0u, cfg_status);
        }

        uint32_t fb = 7u;
        if (blen <= 32u)
        {
            fb = 0u;
        }
        else if (blen <= 64u)
        {
            fb = 1u;
        }
        else if (blen <= 128u)
        {
            fb = 2u;
        }
        else if (blen <= 256u)
        {
            fb = 3u;
        }
        else if (blen <= 512u)
        {
            fb = 4u;
        }
        else if (blen <= 1024u)
        {
            fb = 5u;
        }
        else if (blen <= 4096u)
        {
            fb = 6u;
        }
        c->fn_len_hist[fb] += 1u;

        uint32_t lb = 7u;
        if (nlocals == 0u)
        {
            lb = 0u;
        }
        else if (nlocals <= 5u)
        {
            lb = 1u;
        }
        else if (nlocals <= 10u)
        {
            lb = 2u;
        }
        else if (nlocals <= 20u)
        {
            lb = 3u;
        }
        else if (nlocals <= 50u)
        {
            lb = 4u;
        }
        else if (nlocals <= 100u)
        {
            lb = 5u;
        }
        else if (nlocals <= 256u)
        {
            lb = 6u;
        }
        c->fn_locals_hist[lb] += 1u;

        // Scan body slices delimited by `;`, `{`, `}` (C1-V slice boundaries) and classify statements + idioms!
        uint32_t slice_start = body_start;
        for (uint32_t i = body_start; i < body_end; i += 1u)
        {
            const uint8_t k = kinds[i];
            if (k == WF_TOK_LPAREN && i + 1u < body_end && kinds[i + 1u] == WF_TOK_LBRACE)
            {
                c->idiom_stmt_expr += 1u;
            }
            else if (k == WF_TOK_RPAREN && i + 1u < body_end && kinds[i + 1u] == WF_TOK_LBRACE && i > body_start)
            {
                const uint8_t pk = kinds[slice_start];
                if (pk != WF_TOK_KW_IF && pk != WF_TOK_KW_WHILE && pk != WF_TOK_KW_FOR && pk != WF_TOK_KW_SWITCH)
                {
                    c->idiom_comp_lit += 1u;
                }
            }
            else if (k == WF_TOK_KW_SWITCH)
            {
                c->idiom_switch += 1u;
            }
            else if (k == WF_TOK_KW_GOTO)
            {
                c->idiom_goto += 1u;
                if (i + 1u < body_end && kinds[i + 1u] == WF_TOK_STAR)
                {
                    c->idiom_computed_goto += 1u;
                }
            }
            else if (k == WF_TOK_KW_ASM)
            {
                c->idiom_inline_asm += 1u;
            }
            else if (k == WF_TOK_KW_BUILTIN_VA_ARG)
            {
                c->idiom_va_arg += 1u;
            }
            else if (k == WF_TOK_KW_STATIC || k == WF_TOK_KW_THREAD_LOCAL)
            {
                c->idiom_static_local += 1u;
            }
            else if (k == WF_TOK_KW_TYPEDEF || ((k == WF_TOK_KW_STRUCT || k == WF_TOK_KW_UNION || k == WF_TOK_KW_ENUM) &&
                                                i + 2u < body_end && (kinds[i + 1u] == WF_TOK_LBRACE || kinds[i + 2u] == WF_TOK_LBRACE)))
            {
                c->idiom_local_type += 1u;
            }
            else if (k >= WF_TOK_KW_ATOMIC_LOAD_N && k <= WF_TOK_KW_ATOMIC_FETCH_XOR)
            {
                c->idiom_atomic += 1u;
            }
            else if (k == WF_TOK_KW_CASE)
            {
                for (uint32_t q = i + 1u; q + 2u < body_end && kinds[q] != WF_TOK_COLON && q < i + 16u; q += 1u)
                {
                    if (kinds[q] == WF_TOK_DOT && kinds[q + 1u] == WF_TOK_DOT && kinds[q + 2u] == WF_TOK_DOT)
                    {
                        c->idiom_case_range += 1u;
                        break;
                    }
                }
            }

            const bool is_delim = (k == WF_TOK_SEMI && pdepths[i] == 0u) || k == WF_TOK_LBRACE || k == WF_TOK_RBRACE;
            if (is_delim)
            {
                const uint32_t slen = (i + 1u) - slice_start;
                if (slen > 0u)
                {
                    const uint8_t sk0 = kinds[slice_start];
                    uint32_t skind = WF_CSTMT_EXPR;
                    if (slen == 1u && sk0 == WF_TOK_SEMI)
                    {
                        skind = WF_CSTMT_EMPTY;
                    }
                    else if (sk0 == WF_TOK_LBRACE || sk0 == WF_TOK_RBRACE)
                    {
                        skind = WF_CSTMT_BLOCK;
                    }
                    else if (sk0 == WF_TOK_KW_IF)
                    {
                        skind = WF_CSTMT_IF;
                    }
                    else if (sk0 == WF_TOK_KW_ELSE)
                    {
                        skind = WF_CSTMT_ELSE;
                    }
                    else if (sk0 == WF_TOK_KW_WHILE)
                    {
                        skind = WF_CSTMT_WHILE;
                    }
                    else if (sk0 == WF_TOK_KW_FOR)
                    {
                        skind = WF_CSTMT_FOR;
                    }
                    else if (sk0 == WF_TOK_KW_DO)
                    {
                        skind = WF_CSTMT_DO;
                    }
                    else if (sk0 == WF_TOK_KW_SWITCH)
                    {
                        skind = WF_CSTMT_SWITCH;
                    }
                    else if (sk0 == WF_TOK_KW_CASE || sk0 == WF_TOK_KW_DEFAULT)
                    {
                        skind = WF_CSTMT_CASE;
                    }
                    else if (sk0 == WF_TOK_KW_RETURN)
                    {
                        skind = WF_CSTMT_RETURN;
                    }
                    else if (sk0 == WF_TOK_KW_BREAK)
                    {
                        skind = WF_CSTMT_BREAK;
                    }
                    else if (sk0 == WF_TOK_KW_CONTINUE)
                    {
                        skind = WF_CSTMT_CONTINUE;
                    }
                    else if (sk0 == WF_TOK_KW_GOTO)
                    {
                        skind = WF_CSTMT_GOTO;
                    }
                    else if (sk0 == WF_TOK_KW_ASM)
                    {
                        skind = WF_CSTMT_ASM;
                    }
                    else if (sk0 == WF_TOK_IDENT && slice_start + 1u < body_end && kinds[slice_start + 1u] == WF_TOK_COLON)
                    {
                        skind = WF_CSTMT_LABEL;
                    }
                    else if ((sk0 >= WF_TOK_KW_VOID && sk0 <= WF_TOK_KW_RESTRICT) ||
                             sk0 == WF_TOK_KW_BOOL || sk0 == WF_TOK_KW_FLOAT || sk0 == WF_TOK_KW_DOUBLE ||
                             sk0 == WF_TOK_KW_AUTO || sk0 == WF_TOK_KW_REGISTER || sk0 == WF_TOK_KW_INT128 || sk0 == WF_TOK_KW_FLOAT128 ||
                             sk0 == WF_TOK_KW_THREAD_LOCAL ||
                             (sk0 == WF_TOK_IDENT && wf_bind_sym_kind(eng->binds[datas[slice_start]]) == WF_SYM_TYPEDEF))
                    {
                        skind = WF_CSTMT_DECL;
                    }
                    c->stmt_by_kind[skind] += 1u;
                    uint32_t sb = 7u;
                    if (slen <= 4u)
                    {
                        sb = 0u;
                    }
                    else if (slen <= 8u)
                    {
                        sb = 1u;
                    }
                    else if (slen <= 16u)
                    {
                        sb = 2u;
                    }
                    else if (slen <= 32u)
                    {
                        sb = 3u;
                    }
                    else if (slen <= 64u)
                    {
                        sb = 4u;
                    }
                    else if (slen <= 128u)
                    {
                        sb = 5u;
                    }
                    else if (slen <= 256u)
                    {
                        sb = 6u;
                    }
                    c->stmt_len_hist[sb] += 1u;
                    c->stmt_all_toks += slen;
                    if (slen <= 64u)
                    {
                        c->stmt_le64_count += 1u;
                        c->stmt_le64_toks += slen;
                    }
                }
                slice_start = i + 1u;
            }
        }
    }
}
#endif
