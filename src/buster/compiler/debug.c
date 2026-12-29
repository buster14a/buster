// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Engine DWARF 5 debug information module (M1 of #6180, #6604).
// Compiled ONLY in buster-cc's debug copy (BUSTER_WF_DBG=1). Ordinary builds omit this file completely.
#pragma once

#include <buster/compiler/engine.h>

#define BUSTER_WF_DBG_MAX_MAPS 32u
#define BUSTER_WF_DBG_SLAB_RESERVE (UINT64_C(96) << 20)
#define BUSTER_WF_DBG_NL_WIN_BLOCKS 8192u
#define BUSTER_WF_DBG_NL_WIN_MASK (BUSTER_WF_DBG_NL_WIN_BLOCKS - 1u)
#define BUSTER_WF_DBG_NL_CACHE_BLOCKS 256u
#define BUSTER_WF_DBG_NL_CHK_CAP 65536u
#define BUSTER_WF_DBG_MAX_REGIONS 16384u
#define BUSTER_WF_DBG_MAX_SEGS 65536u
#define BUSTER_WF_DBG_MAX_DIRS 4096u
#define BUSTER_WF_DBG_MAX_FILES 16384u
#define BUSTER_WF_DBG_DIR_HT_CAP 8192u
#define BUSTER_WF_DBG_FILE_HT_CAP 32768u
#define BUSTER_WF_DBG_PATH_POOL_CAP (UINT32_C(2) << 20)
#define BUSTER_WF_DBG_MAX_SPLICE_BLKS 4096u
#define BUSTER_WF_DBG_SPLICE_BITS_WORDS 512u
#define BUSTER_WF_DBG_MAX_HDR_LINES 4096u
#define BUSTER_WF_DBG_MAX_SEEN_RANGES 16384u
#define BUSTER_WF_DBG_INL_DPOS_CAP (UINT32_C(16) << 20)
#define BUSTER_WF_DBG_INL_ESC_CAP (UINT32_C(1) << 20)
#define BUSTER_WF_DBG_PP_SCR_LEVELS 16u
#define BUSTER_WF_DBG_PP_SCR_STRIDE 16384u
#define BUSTER_WF_DBG_TILE_ROW_CAP 4096u
#define BUSTER_WF_DBG_TILE_JMP_CAP 4096u
#define BUSTER_WF_DBG_MAX_PEND_LBLS 256u
#define BUSTER_WF_DBG_MAX_SHDRS 4096u
#define BUSTER_WF_DBG_MAX_SPANS 16u
#define BUSTER_WF_DBG_LINE_BASE (-3)
#define BUSTER_WF_DBG_LINE_RANGE 14u
#define BUSTER_WF_DBG_ROW_IS_STMT UINT32_C(0x10000)
#define BUSTER_WF_DBG_ROW_PROLOG UINT32_C(0x20000)
#define BUSTER_WF_DBG_ROW_EPILOG UINT32_C(0x40000)
#define BUSTER_WF_DBG_ROW_OPCODE_MASK UINT32_C(0x0000ff00)

typedef struct WfDbgPrefixMap WfDbgPrefixMap;
struct WfDbgPrefixMap
{
    const char* old_prefix;
    uint32_t old_len;
    const char* new_prefix;
    uint32_t new_len;
};

// 128 KiB L2-resident rolling newline window (512 KiB source) with 32-block mirror tail for wrap-free 32-block ZMM loads.
typedef struct WfDbgNlWin WfDbgNlWin;
struct WfDbgNlWin
{
    uint64_t mask[BUSTER_WF_DBG_NL_WIN_BLOCKS + 32u] __attribute__((aligned(64)));
    uint32_t before[BUSTER_WF_DBG_NL_WIN_BLOCKS + 32u] __attribute__((aligned(64)));
    uint32_t lstart[BUSTER_WF_DBG_NL_WIN_BLOCKS + 32u] __attribute__((aligned(64)));
};

typedef struct WfDbgRegion WfDbgRegion;
struct WfDbgRegion
{
    uint32_t src_start;
    uint32_t src_end;
    uint32_t base_blk;
    uint32_t num_blks;
    uint32_t scanned_blks;
    uint32_t cur_lines;
    uint32_t cur_lstart;
    uint32_t chk_off;
    uint32_t chk_cnt;
    uint32_t chk_ready;
    bool in_main_win;
};

typedef struct WfDbgSeg WfDbgSeg;
struct WfDbgSeg
{
    uint32_t src_start;
    uint32_t src_end;
    uint32_t region_idx;
    uint32_t file_id;
    int32_t line_bias;
};

typedef struct WfDbgDir WfDbgDir;
struct WfDbgDir
{
    uint32_t str_off;
    uint32_t str_len;
    uint32_t hash;
    uint32_t line_dir_idx;
};

typedef struct WfDbgFile WfDbgFile;
struct WfDbgFile
{
    uint32_t dir_idx;
    uint32_t name_off;
    uint32_t name_len;
    uint32_t raw_off;
    uint32_t raw_len;
    uint32_t hash;
    uint32_t line_file_idx;
};

typedef struct WfDbgSpliceBlk WfDbgSpliceBlk;
struct WfDbgSpliceBlk
{
    uint32_t abs_blk;
    uint64_t orig_mask;
};

typedef struct WfDbgDevIno WfDbgDevIno;
struct WfDbgDevIno
{
    uint64_t dev;
    uint64_t ino;
};

typedef struct WfDbgRange WfDbgRange;
struct WfDbgRange
{
    uint32_t src_start;
    uint32_t src_end;
};

typedef struct WfDbgFnRec WfDbgFnRec;
struct WfDbgFnRec
{
    uint32_t name_off;
    uint32_t decl_lfile;
    uint32_t decl_line;
    uint32_t start_val;
    uint32_t end_val;
    uint16_t name_len;
    uint8_t is_external;
    uint8_t resolved;
};

typedef struct WfDbgSpan WfDbgSpan;
struct WfDbgSpan
{
    const uint8_t* ptr;
    uint32_t file_off;
    uint32_t size;
};

typedef struct WfDbgWork WfDbgWork;
struct WfDbgWork
{
    uint32_t row_n;
    uint32_t jmp_n;
    uint32_t prev_raw_pos;
    uint32_t pend_lbl_n;
    uint32_t pend_prolog_mop;
    uint32_t lbl_gen;
    uint32_t last_marked;
    uint32_t last_nz_file;
    uint32_t last_nz_line;
    uint32_t total_rows;
    uint32_t max_labels;
    uint32_t nl_cache_lo;
    uint32_t nl_cache_hi;

    // 1-element prefix pad at index 0 holds the previous tile's final row state so [i - 1] vector loads stay in bounds.
    uint32_t row_off_buf[BUSTER_WF_DBG_TILE_ROW_CAP + 32u] __attribute__((aligned(64)));
    uint32_t row_pos_buf[BUSTER_WF_DBG_TILE_ROW_CAP + 32u] __attribute__((aligned(64)));
    uint32_t row_file_buf[BUSTER_WF_DBG_TILE_ROW_CAP + 32u] __attribute__((aligned(64)));
    uint32_t row_line_buf[BUSTER_WF_DBG_TILE_ROW_CAP + 32u] __attribute__((aligned(64)));
    uint32_t row_col_buf[BUSTER_WF_DBG_TILE_ROW_CAP + 32u] __attribute__((aligned(64)));
    uint32_t row_flags_buf[BUSTER_WF_DBG_TILE_ROW_CAP + 32u] __attribute__((aligned(64)));
    uint32_t jmp_pos[BUSTER_WF_DBG_TILE_JMP_CAP + 32u] __attribute__((aligned(64)));
    uint32_t jmp_lbl[BUSTER_WF_DBG_TILE_JMP_CAP + 32u] __attribute__((aligned(64)));
    uint32_t* lbl_row_gen;
    uint64_t cand_bits[(BUSTER_WF_DBG_TILE_ROW_CAP / 64u) + 8u] __attribute__((aligned(64)));
    uint32_t reached[2048u] __attribute__((aligned(64)));
    uint32_t reached_from[2048u] __attribute__((aligned(64)));
    uint32_t pend_lbls[BUSTER_WF_DBG_MAX_PEND_LBLS + 16u] __attribute__((aligned(64)));
    uint8_t batch_len[BUSTER_WF_MOP_RING_CAP + 16u] __attribute__((aligned(64)));
    uint16_t batch_lbl[(BUSTER_WF_MOP_RING_CAP / 16u) + 8u] __attribute__((aligned(64)));
    uint16_t batch_br[(BUSTER_WF_MOP_RING_CAP / 16u) + 8u] __attribute__((aligned(64)));
    // 4.5 KiB L1D-resident secondary newline cache (16 KiB source) for deferred static functions behind nl_win.
    uint64_t nl_cache_mask[BUSTER_WF_DBG_NL_CACHE_BLOCKS + 32u] __attribute__((aligned(64)));
    uint32_t nl_cache_before[BUSTER_WF_DBG_NL_CACHE_BLOCKS + 32u] __attribute__((aligned(64)));
    uint32_t nl_cache_lstart[BUSTER_WF_DBG_NL_CACHE_BLOCKS + 32u] __attribute__((aligned(64)));
};

typedef struct WfDbgState WfDbgState;
struct WfDbgState
{
    uint8_t* slab_raw;
    uint64_t slab_map_sz;
    uint8_t* slab_base;
    bool slab_huge;
    uint8_t level;
    bool no_column_info;
    uint32_t map_count;
    WfDbgPrefixMap maps[BUSTER_WF_DBG_MAX_MAPS];

    // Cached working directory (captured once via SYS_getcwd, prefix-mapped per configuration).
    char raw_cwd[4096];
    uint32_t raw_cwd_len;
    bool raw_cwd_ready;
    uint32_t cu_name_off;
    uint32_t cu_name_len;

    // 128 KiB L2-resident rolling newline window for the main file + 4 KiB checkpoints for cold/deferred lookups.
    WfDbgNlWin* nl_win;
    uint32_t* nl_chk_lines;
    uint32_t* nl_chk_lstart;
    uint32_t nl_chk_used;
    uint32_t nl_chk_cap;

    // Source regions, #line segments, directory/file tables, and splice/re-include tracking.
    WfDbgRegion* regions;
    uint32_t region_count;
    uint32_t region_cap;
    WfDbgSeg* segs;
    uint32_t seg_count;
    uint32_t seg_cap;
    WfDbgDir* dirs;
    uint32_t dir_count;
    uint32_t dir_cap;
    uint32_t* dir_ht;
    uint32_t dir_ht_cap;
    WfDbgFile* files;
    uint32_t file_count;
    uint32_t file_cap;
    uint32_t* file_ht;
    uint32_t file_ht_cap;
    uint32_t* line_dirs;
    uint32_t line_dir_count;
    uint32_t* line_files;
    uint32_t line_file_count;
    char* path_pool;
    uint32_t path_pool_used;
    uint32_t path_pool_cap;

    WfDbgSpliceBlk* splice_blks;
    uint32_t splice_blk_count;
    bool splice_overflow;
    uint64_t splice_1k_bits[BUSTER_WF_DBG_SPLICE_BITS_WORDS];
    WfDbgDevIno* hdr_line_inos;
    uint32_t hdr_line_count;
    uint32_t hdr_line_cap;
    WfDbgRange* seen_ranges;
    uint32_t seen_range_count;
    uint32_t seen_range_cap;
    bool inc_reused[BUSTER_WF_MAX_INC_DEPTH];

    // Preprocessor SoA scratch position levels and deferred inline delta/escape storage.
    uint32_t* pp_soa_scr_p;
    int8_t* inl_dpos;
    uint32_t inl_dpos_used;
    uint32_t* inl_pos_esc;
    uint32_t inl_pos_esc_used;
    uint32_t cur_fn_decl_pos;

    // Per-tile row work buffer, function list, DWARF 5 output sections, and direct writev spans.
    WfDbgWork* wk;
    WfDbgFnRec* fns;
    uint32_t fn_count;
    uint32_t fn_cap;
    uint32_t fn_pending_start;
    uint8_t* sec_line_hdr;
    uint32_t sec_line_hdr_used;
    uint32_t sec_line_hdr_cap;
    uint8_t* sec_line_prog;
    uint32_t sec_line_prog_used;
    uint32_t sec_line_prog_cap;
    uint8_t* sec_info;
    uint32_t sec_info_used;
    uint32_t sec_info_cap;
    uint8_t* sec_rng;
    uint32_t sec_rng_used;
    uint32_t sec_rng_cap;
    uint8_t sec_abbrev[128];
    uint32_t sec_abbrev_used;
    uint8_t sec_aranges[48];
    uint32_t sec_aranges_used;
    Elf64_Rela rela_info[4];
    uint32_t rela_info_count;
    Elf64_Rela rela_line[1];
    uint32_t rela_line_count;
    Elf64_Rela rela_aranges[2];
    uint32_t rela_aranges_count;
    Elf64_Shdr* shdrs;
    uint32_t shdr_cap;
    WfDbgSpan spans[BUSTER_WF_DBG_MAX_SPANS];
    uint32_t span_count;
    uint32_t elf_prefix_end;
    uint32_t elf_total_size;
    uint32_t owned_mmap_mask;
    uint32_t dbg_sh_count;
    uint32_t dbg_sym_count;
};

static inline WfDbgState* wf_dbg(WfEngine* eng)
{
    return (WfDbgState*)eng->dbg;
}

static inline const WfDbgState* wf_dbg_const(const WfEngine* eng)
{
    return (const WfDbgState*)eng->dbg;
}

static inline void wf_dbg_set_fn_decl_pos(WfEngine* eng, uint32_t pos)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL)
    {
        dbg->cur_fn_decl_pos = pos;
    }
}

static inline uint32_t wf_dbg_get_fn_decl_pos(const WfEngine* eng, uint32_t fallback)
{
    const WfDbgState* const dbg = wf_dbg_const(eng);
    return (dbg != NULL && dbg->cur_fn_decl_pos != BUSTER_WF_DBG_POS_NONE) ? dbg->cur_fn_decl_pos : fallback;
}

static inline void* wf_dbg_bump(uint8_t** cursor, uint64_t size, uint64_t align)
{
    const uintptr_t p = ((uintptr_t)(*cursor) + (uintptr_t)(align - 1u)) & ~(uintptr_t)(align - 1u);
    *cursor = (uint8_t*)(p + size);
    return (void*)p;
}

static inline uint32_t wf_dbg_hash_bytes(const char* p, uint32_t len, uint32_t seed)
{
    uint32_t h = seed ^ UINT32_C(2166136261);
    for (uint32_t i = 0u; i < len; i += 1u)
    {
        h = (h ^ (uint8_t)p[i]) * UINT32_C(16777619);
    }
    return h != 0u ? h : 1u;
}

static inline __m512i wf_dbg_narrow_u64_to_u32(__m512i lo, __m512i hi)
{
    return _mm512_permutex2var_epi32(lo, _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30), hi);
}

BUSTER_WF_COLD
static bool wf_dbg_init_cold(WfEngine* eng, bool is_large, bool is_unity, uint32_t lazy_tok_cap, uint32_t max_labels)
{
    bool ok = false;
    const bool use_huge = is_large || is_unity;
    const uint64_t map_sz = BUSTER_WF_DBG_SLAB_RESERVE + BUSTER_WF_HUGE_PAGE;
    void* const raw = mmap(NULL, (size_t)map_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw != MAP_FAILED)
    {
        const uintptr_t al = ((uintptr_t)raw + BUSTER_WF_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u);
        uint8_t* const base = (uint8_t*)al;
        const uint64_t huge_bytes = is_unity ? (BUSTER_WF_HUGE_PAGE * 3u) : BUSTER_WF_HUGE_PAGE;
        if (use_huge)
        {
            (void)madvise(base, (size_t)huge_bytes, MADV_HUGEPAGE);
            (void)madvise(base + huge_bytes, (size_t)(BUSTER_WF_DBG_SLAB_RESERVE - huge_bytes), MADV_NOHUGEPAGE);
        }
        else
        {
            (void)madvise(base, (size_t)BUSTER_WF_DBG_SLAB_RESERVE, MADV_NOHUGEPAGE);
        }
        uint8_t* cur = base;
        WfDbgState* const dbg = (WfDbgState*)wf_dbg_bump(&cur, sizeof(WfDbgState), 64u);
        dbg->slab_raw = (uint8_t*)raw;
        dbg->slab_map_sz = map_sz;
        dbg->slab_base = base;
        dbg->slab_huge = use_huge;

        // Pack all hot debug tables (~1.25 MiB including 128 KiB L2-resident nl_win and lazy_tok_p) plus the active
        // prefix of buf0_pos (~765 KiB) inside 1 single 2 MiB THP on large units, keeping kernel faults minimal.
        const uint64_t lbl_rg_sz = (uint64_t)(max_labels + 16u) * sizeof(uint32_t);
        uint32_t* const lbl_rg_p = (uint32_t*)wf_dbg_bump(&cur, lbl_rg_sz, 64u);

        dbg->wk = (WfDbgWork*)wf_dbg_bump(&cur, sizeof(WfDbgWork), 64u);
        dbg->wk->lbl_row_gen = lbl_rg_p;
        dbg->wk->lbl_gen = 1u;
        dbg->wk->max_labels = max_labels;

        dbg->nl_win = (WfDbgNlWin*)wf_dbg_bump(&cur, sizeof(WfDbgNlWin), 64u);
        dbg->sec_line_prog_cap = is_unity ? (1280u << 10) : (is_large ? (192u << 10) : (64u << 10));
        dbg->sec_line_prog = (uint8_t*)wf_dbg_bump(&cur, dbg->sec_line_prog_cap, 64u);
        dbg->sec_info_cap = is_unity ? (384u << 10) : (is_large ? (72u << 10) : (32u << 10));
        dbg->sec_info = (uint8_t*)wf_dbg_bump(&cur, dbg->sec_info_cap, 64u);
        dbg->sec_rng_cap = is_unity ? (192u << 10) : (is_large ? (36u << 10) : (16u << 10));
        dbg->sec_rng = (uint8_t*)wf_dbg_bump(&cur, dbg->sec_rng_cap, 64u);
        dbg->sec_line_hdr_cap = is_unity ? (128u << 10) : (8u << 10);
        dbg->sec_line_hdr = (uint8_t*)wf_dbg_bump(&cur, dbg->sec_line_hdr_cap, 64u);
        dbg->fn_cap = is_unity ? 24576u : (is_large ? 3072u : 2048u);
        dbg->fns = (WfDbgFnRec*)wf_dbg_bump(&cur, (uint64_t)dbg->fn_cap * sizeof(WfDbgFnRec), 64u);
        dbg->shdr_cap = is_unity ? 256u : 64u;
        dbg->shdrs = (Elf64_Shdr*)wf_dbg_bump(&cur, (uint64_t)dbg->shdr_cap * sizeof(Elf64_Shdr), 64u);
        dbg->dir_ht_cap = is_unity ? BUSTER_WF_DBG_DIR_HT_CAP : 1024u;
        dbg->dir_ht = (uint32_t*)wf_dbg_bump(&cur, (uint64_t)dbg->dir_ht_cap * sizeof(uint32_t), 64u);
        dbg->file_ht_cap = is_unity ? BUSTER_WF_DBG_FILE_HT_CAP : 4096u;
        dbg->file_ht = (uint32_t*)wf_dbg_bump(&cur, (uint64_t)dbg->file_ht_cap * sizeof(uint32_t), 64u);
        dbg->path_pool_cap = is_unity ? BUSTER_WF_DBG_PATH_POOL_CAP : (80u << 10);
        dbg->path_pool = (char*)wf_dbg_bump(&cur, dbg->path_pool_cap, 64u);
        dbg->nl_chk_cap = is_unity ? BUSTER_WF_DBG_NL_CHK_CAP : 4096u;
        dbg->nl_chk_lines = (uint32_t*)wf_dbg_bump(&cur, (uint64_t)dbg->nl_chk_cap * sizeof(uint32_t), 64u);
        dbg->nl_chk_lstart = (uint32_t*)wf_dbg_bump(&cur, (uint64_t)dbg->nl_chk_cap * sizeof(uint32_t), 64u);
        dbg->region_cap = is_unity ? BUSTER_WF_DBG_MAX_REGIONS : 1024u;
        dbg->regions = (WfDbgRegion*)wf_dbg_bump(&cur, (uint64_t)dbg->region_cap * sizeof(WfDbgRegion), 64u);
        dbg->seg_cap = is_unity ? BUSTER_WF_DBG_MAX_SEGS : 2048u;
        dbg->segs = (WfDbgSeg*)wf_dbg_bump(&cur, (uint64_t)dbg->seg_cap * sizeof(WfDbgSeg), 64u);
        dbg->dir_cap = is_unity ? BUSTER_WF_DBG_MAX_DIRS : 512u;
        dbg->dirs = (WfDbgDir*)wf_dbg_bump(&cur, (uint64_t)dbg->dir_cap * sizeof(WfDbgDir), 64u);
        dbg->file_cap = is_unity ? BUSTER_WF_DBG_MAX_FILES : 2048u;
        dbg->files = (WfDbgFile*)wf_dbg_bump(&cur, (uint64_t)dbg->file_cap * sizeof(WfDbgFile), 64u);
        dbg->line_dirs = (uint32_t*)wf_dbg_bump(&cur, (uint64_t)dbg->dir_cap * sizeof(uint32_t), 64u);
        dbg->line_files = (uint32_t*)wf_dbg_bump(&cur, (uint64_t)dbg->file_cap * sizeof(uint32_t), 64u);
        dbg->hdr_line_cap = is_unity ? BUSTER_WF_DBG_MAX_HDR_LINES : 512u;
        dbg->hdr_line_inos = (WfDbgDevIno*)wf_dbg_bump(&cur, (uint64_t)dbg->hdr_line_cap * sizeof(WfDbgDevIno), 64u);
        dbg->seen_range_cap = is_unity ? BUSTER_WF_DBG_MAX_SEEN_RANGES : 1024u;
        dbg->seen_ranges = (WfDbgRange*)wf_dbg_bump(&cur, (uint64_t)dbg->seen_range_cap * sizeof(WfDbgRange), 64u);

        eng->lazy_tok_p = (uint32_t*)wf_dbg_bump(&cur, (uint64_t)(lazy_tok_cap + 64u) * sizeof(uint32_t), 64u);
        const uint64_t tsz = (uint64_t)(BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD);
        if (eng->tile != NULL)
        {
            uint32_t* const p0 = (uint32_t*)wf_dbg_bump(&cur, tsz * sizeof(uint32_t), 64u);
            eng->tile->pos = p0;
            eng->tile->buf0_pos = p0;
        }

        uint8_t* tail = (use_huge && cur < base + huge_bytes) ? (base + huge_bytes) : cur;
        if (eng->tile != NULL)
        {
            uint32_t* const p1 = (uint32_t*)wf_dbg_bump(&tail, tsz * sizeof(uint32_t) + 704u, 64u);
            eng->tile->buf1_pos = (uint32_t*)((uint8_t*)p1 + 192u);
            eng->tile->alt_pos = eng->tile->buf1_pos;
        }
        dbg->splice_blks = (WfDbgSpliceBlk*)wf_dbg_bump(&tail, (uint64_t)BUSTER_WF_DBG_MAX_SPLICE_BLKS * sizeof(WfDbgSpliceBlk), 64u);
        if (eng->lazy_tile != NULL)
        {
            eng->lazy_tile->pos = (uint32_t*)wf_dbg_bump(&tail, tsz * sizeof(uint32_t), 64u);
        }
        dbg->pp_soa_scr_p = (uint32_t*)wf_dbg_bump(
            &tail, (uint64_t)BUSTER_WF_DBG_PP_SCR_LEVELS * BUSTER_WF_DBG_PP_SCR_STRIDE * sizeof(uint32_t), 64u);
        dbg->inl_dpos = (int8_t*)wf_dbg_bump(&tail, (uint64_t)BUSTER_WF_DBG_INL_DPOS_CAP + 64u, 64u);
        dbg->inl_pos_esc = (uint32_t*)wf_dbg_bump(&tail, ((uint64_t)BUSTER_WF_DBG_INL_ESC_CAP + 32u) * sizeof(uint32_t), 64u);

        eng->dbg = dbg;
        eng->cur_pos = BUSTER_WF_DBG_POS_NONE;
        eng->dbg_pos_locked = false;
        ok = true;
    }
    return ok;
}

BUSTER_WF_COLD
static void wf_dbg_configure_cold(WfEngine* eng, uint8_t level, bool no_column_info, uint32_t map_count,
    const char* const* old_p, const uint32_t* old_len, const char* const* new_p, const uint32_t* new_len)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL)
    {
        dbg->level = level;
        dbg->no_column_info = no_column_info;
        dbg->map_count = map_count <= BUSTER_WF_DBG_MAX_MAPS ? map_count : BUSTER_WF_DBG_MAX_MAPS;
        for (uint32_t i = 0u; i < dbg->map_count; i += 1u)
        {
            dbg->maps[i].old_prefix = old_p[i];
            dbg->maps[i].old_len = old_len[i];
            dbg->maps[i].new_prefix = new_p[i];
            dbg->maps[i].new_len = new_len[i];
        }
    }
}

BUSTER_WF_COLD
static void wf_dbg_reset_unit_cold(WfEngine* eng)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL)
    {
        if (dbg->dir_count != 0u)
        {
            memset(dbg->dir_ht, 0, (size_t)dbg->dir_ht_cap * sizeof(uint32_t));
        }
        if (dbg->file_count != 0u)
        {
            memset(dbg->file_ht, 0, (size_t)dbg->file_ht_cap * sizeof(uint32_t));
        }
        if (dbg->splice_blk_count != 0u)
        {
            memset(dbg->splice_1k_bits, 0, sizeof(dbg->splice_1k_bits));
            dbg->splice_overflow = false;
        }
        dbg->nl_chk_used = 0u;
        dbg->region_count = 0u;
        dbg->seg_count = 0u;
        dbg->dir_count = 0u;
        dbg->file_count = 0u;
        dbg->line_dir_count = 0u;
        dbg->line_file_count = 0u;
        dbg->path_pool_used = 0u;
        dbg->cu_name_off = 0u;
        dbg->cu_name_len = 0u;
        dbg->splice_blk_count = 0u;
        dbg->hdr_line_count = 0u;
        dbg->seen_range_count = 0u;
        dbg->inl_dpos_used = 0u;
        dbg->inl_pos_esc_used = 0u;
        dbg->inc_reused[0] = false;
        dbg->cur_fn_decl_pos = BUSTER_WF_DBG_POS_NONE;
        dbg->fn_count = 0u;
        dbg->fn_pending_start = 0u;
        dbg->sec_line_hdr_used = 0u;
        dbg->sec_info_used = 0u;
        dbg->sec_rng_used = 0u;
        dbg->sec_abbrev_used = 0u;
        dbg->sec_aranges_used = 0u;
        dbg->rela_info_count = 0u;
        dbg->rela_line_count = 0u;
        dbg->rela_aranges_count = 0u;
        dbg->span_count = 0u;
        dbg->elf_prefix_end = 0u;
        dbg->elf_total_size = 0u;
        dbg->dbg_sh_count = 0u;
        dbg->dbg_sym_count = 0u;
        // Pre-write DW_LNS_set_file(0) + DW_LNE_set_address (13 bytes, relocated against .text+0 at finalize time).
        dbg->sec_line_prog[0] = 4u;
        dbg->sec_line_prog[1] = 0u;
        dbg->sec_line_prog[2] = 0u;
        dbg->sec_line_prog[3] = 9u;
        dbg->sec_line_prog[4] = 2u;
        memset(dbg->sec_line_prog + 5u, 0, 8u);
        dbg->sec_line_prog_used = 13u;
        if (dbg->wk != NULL)
        {
            WfDbgWork* const wk = dbg->wk;
            wk->row_n = 0u;
            wk->jmp_n = 0u;
            wk->prev_raw_pos = UINT32_MAX;
            wk->pend_lbl_n = 0u;
            wk->pend_prolog_mop = UINT32_MAX;
            wk->lbl_gen = (wk->lbl_gen + 1u) & 0xffffu;
            if (wk->lbl_gen == 0u)
            {
                wk->lbl_gen = 1u;
                memset(wk->lbl_row_gen, 0, (size_t)(wk->max_labels + 16u) * sizeof(uint32_t));
            }
            wk->last_marked = 1u;
            wk->last_nz_file = 0u;
            wk->last_nz_line = 1u;
            wk->total_rows = 0u;
            wk->nl_cache_lo = 0u;
            wk->nl_cache_hi = 0u;
            wk->row_off_buf[0] = 0u;
            wk->row_pos_buf[0] = 0u;
            wk->row_file_buf[0] = 0u;
            wk->row_line_buf[0] = 1u;
            wk->row_col_buf[0] = 0u;
            wk->row_flags_buf[0] = 0u;
        }
        eng->cur_pos = BUSTER_WF_DBG_POS_NONE;
        eng->dbg_pos_locked = false;
    }
}

BUSTER_WF_COLD
static bool wf_dbg_grow_buf_cold(WfDbgState* dbg, uint32_t bit, void** ptr_io, uint32_t* cap_io, uint32_t elem_sz, uint32_t used_elems, uint32_t need_elems)
{
    bool ok = false;
    uint64_t ncap = *cap_io != 0u ? (uint64_t)(*cap_io) : 256u;
    while (ncap < (uint64_t)need_elems)
    {
        ncap *= 2u;
    }
    const uint64_t nbytes = ncap * (uint64_t)elem_sz;
    if (ncap <= UINT32_C(0x3fffffff) && nbytes <= (UINT64_C(256) << 20))
    {
        void* const p = mmap(NULL, (size_t)nbytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p != MAP_FAILED)
        {
            if (used_elems != 0u && *ptr_io != NULL)
            {
                memcpy(p, *ptr_io, (size_t)((uint64_t)used_elems * (uint64_t)elem_sz));
            }
            if ((dbg->owned_mmap_mask & (UINT32_C(1) << bit)) != 0u && *ptr_io != NULL)
            {
                (void)munmap(*ptr_io, (size_t)((uint64_t)(*cap_io) * (uint64_t)elem_sz));
            }
            *ptr_io = p;
            *cap_io = (uint32_t)ncap;
            dbg->owned_mmap_mask |= UINT32_C(1) << bit;
            ok = true;
        }
    }
    return ok;
}

BUSTER_WF_COLD
static void wf_dbg_destroy_cold(WfEngine* eng)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL && dbg->slab_raw != NULL)
    {
        const uint32_t mask = dbg->owned_mmap_mask;
        if ((mask & (UINT32_C(1) << 0)) != 0u)
        {
            (void)munmap(dbg->fns, (size_t)((uint64_t)dbg->fn_cap * sizeof(WfDbgFnRec)));
        }
        if ((mask & (UINT32_C(1) << 1)) != 0u)
        {
            (void)munmap(dbg->path_pool, (size_t)dbg->path_pool_cap);
        }
        if ((mask & (UINT32_C(1) << 2)) != 0u)
        {
            (void)munmap(dbg->sec_line_hdr, (size_t)dbg->sec_line_hdr_cap);
        }
        if ((mask & (UINT32_C(1) << 3)) != 0u)
        {
            (void)munmap(dbg->sec_line_prog, (size_t)dbg->sec_line_prog_cap);
        }
        if ((mask & (UINT32_C(1) << 4)) != 0u)
        {
            (void)munmap(dbg->sec_info, (size_t)dbg->sec_info_cap);
        }
        if ((mask & (UINT32_C(1) << 5)) != 0u)
        {
            (void)munmap(dbg->sec_rng, (size_t)dbg->sec_rng_cap);
        }
        if ((mask & (UINT32_C(1) << 6)) != 0u)
        {
            (void)munmap(dbg->shdrs, (size_t)((uint64_t)dbg->shdr_cap * sizeof(Elf64_Shdr)));
        }
        uint8_t* const raw = dbg->slab_raw;
        const uint64_t sz = dbg->slab_map_sz;
        eng->dbg = NULL;
        (void)munmap(raw, (size_t)sz);
    }
}

BUSTER_WF_COLD
static uint32_t wf_dbg_pool_copy_cold(WfDbgState* dbg, const char* src, uint32_t len)
{
    uint32_t off = 0u;
    const uint64_t need = (uint64_t)dbg->path_pool_used + (uint64_t)len + 1u;
    if (BUSTER_UNLIKELY(need > (uint64_t)dbg->path_pool_cap) && need <= UINT32_C(0x3fffffff))
    {
        void* p = dbg->path_pool;
        (void)wf_dbg_grow_buf_cold(dbg, 1u, &p, &dbg->path_pool_cap, 1u, dbg->path_pool_used, (uint32_t)need);
        dbg->path_pool = (char*)p;
    }
    if (need <= (uint64_t)dbg->path_pool_cap)
    {
        off = dbg->path_pool_used;
        if (len != 0u)
        {
            memcpy(dbg->path_pool + off, src, len);
        }
        dbg->path_pool[off + len] = '\0';
        dbg->path_pool_used = off + len + 1u;
    }
    return off;
}

// Applies -fdebug-prefix-map=OLD=NEW (last matching rule wins, matching clang).
BUSTER_WF_COLD
static uint32_t wf_dbg_apply_prefix_map_cold(const WfDbgState* dbg, const char* in, uint32_t in_len, char* out, uint32_t out_cap)
{
    uint32_t out_len = 0u;
    bool matched = false;
    for (uint32_t ri = dbg->map_count; ri > 0u && !matched; ri -= 1u)
    {
        const WfDbgPrefixMap* const m = &dbg->maps[ri - 1u];
        if (m->old_len != 0u && in_len >= m->old_len && memcmp(in, m->old_prefix, m->old_len) == 0)
        {
            const uint32_t tail_len = in_len - m->old_len;
            const uint32_t tot = m->new_len + tail_len;
            if (tot < out_cap)
            {
                if (m->new_len != 0u)
                {
                    memcpy(out, m->new_prefix, m->new_len);
                }
                if (tail_len != 0u)
                {
                    memcpy(out + m->new_len, in + m->old_len, tail_len);
                }
                out[tot] = '\0';
                out_len = tot;
                matched = true;
            }
        }
    }
    if (!matched)
    {
        const uint32_t copy_len = in_len < out_cap ? in_len : (out_cap - 1u);
        if (copy_len != 0u)
        {
            memcpy(out, in, copy_len);
        }
        out[copy_len] = '\0';
        out_len = copy_len;
    }
    return out_len;
}

BUSTER_WF_COLD
static uint32_t wf_dbg_intern_dir_cold(WfDbgState* dbg, const char* dir, uint32_t len)
{
    const uint32_t h = wf_dbg_hash_bytes(dir, len, 0x13579bdfu);
    const uint32_t ht_cap = dbg->dir_ht_cap;
    const uint32_t ht_mask = ht_cap - 1u;
    uint32_t slot = h & ht_mask;
    uint32_t result = 0u;
    bool found = false;
    for (uint32_t probe = 0u; probe < ht_cap; probe += 1u)
    {
        const uint32_t ent = dbg->dir_ht[slot];
        if (ent == 0u)
        {
            break;
        }
        const WfDbgDir* const d = &dbg->dirs[ent - 1u];
        if (d->hash == h && d->str_len == len && (len == 0u || memcmp(dbg->path_pool + d->str_off, dir, len) == 0))
        {
            result = ent - 1u;
            found = true;
            break;
        }
        slot = (slot + 1u) & ht_mask;
    }
    if (!found && dbg->dir_count < dbg->dir_cap)
    {
        const uint32_t idx = dbg->dir_count++;
        dbg->dirs[idx] = (WfDbgDir){
            .str_off = wf_dbg_pool_copy_cold(dbg, dir, len),
            .str_len = len,
            .hash = h,
            .line_dir_idx = idx == 0u ? 0u : UINT32_MAX,
        };
        dbg->dir_ht[slot] = idx + 1u;
        if (idx == 0u)
        {
            dbg->line_dirs[0] = 0u;
            dbg->line_dir_count = 1u;
        }
        result = idx;
    }
    return result;
}

BUSTER_WF_COLD
static void wf_dbg_ensure_comp_dir_cold(WfDbgState* dbg)
{
    if (!dbg->raw_cwd_ready)
    {
        const long r = syscall(SYS_getcwd, dbg->raw_cwd, sizeof(dbg->raw_cwd));
        if (r > 1)
        {
            dbg->raw_cwd_len = (uint32_t)(r - 1);
            dbg->raw_cwd[dbg->raw_cwd_len] = '\0';
        }
        else
        {
            dbg->raw_cwd[0] = '.';
            dbg->raw_cwd[1] = '\0';
            dbg->raw_cwd_len = 1u;
        }
        dbg->raw_cwd_ready = true;
    }
    if (dbg->dir_count == 0u)
    {
        char mapped[4096];
        const uint32_t mlen = wf_dbg_apply_prefix_map_cold(dbg, dbg->raw_cwd, dbg->raw_cwd_len, mapped, (uint32_t)sizeof(mapped));
        (void)wf_dbg_intern_dir_cold(dbg, mapped, mlen);
    }
}

BUSTER_WF_COLD
static uint32_t wf_dbg_intern_file_cold(WfDbgState* dbg, const char* raw_path, uint32_t raw_len, bool is_main)
{
    wf_dbg_ensure_comp_dir_cold(dbg);
    char mapped[4096];
    const uint32_t mlen = wf_dbg_apply_prefix_map_cold(dbg, raw_path, raw_len, mapped, (uint32_t)sizeof(mapped));
    uint32_t slash = UINT32_MAX;
    for (uint32_t i = mlen; i > 0u; i -= 1u)
    {
        if (mapped[i - 1u] == '/')
        {
            slash = i - 1u;
            break;
        }
    }
    uint32_t dir_idx = 0u;
    const char* base = mapped;
    uint32_t base_len = mlen;
    if (slash != UINT32_MAX)
    {
        const uint32_t dlen = slash == 0u ? 1u : slash;
        dir_idx = wf_dbg_intern_dir_cold(dbg, mapped, dlen);
        base = mapped + slash + 1u;
        base_len = mlen - slash - 1u;
    }
    const uint32_t h = wf_dbg_hash_bytes(base, base_len, dir_idx * UINT32_C(2654435761) + 7u);
    const uint32_t ht_cap = dbg->file_ht_cap;
    const uint32_t ht_mask = ht_cap - 1u;
    uint32_t result = 0u;
    bool found = false;
    uint32_t slot = h & ht_mask;
    if (!is_main)
    {
        for (uint32_t probe = 0u; probe < ht_cap; probe += 1u)
        {
            const uint32_t ent = dbg->file_ht[slot];
            if (ent == 0u)
            {
                break;
            }
            const WfDbgFile* const f = &dbg->files[ent - 1u];
            if (f->hash == h && f->dir_idx == dir_idx && f->name_len == base_len &&
                (base_len == 0u || memcmp(dbg->path_pool + f->name_off, base, base_len) == 0))
            {
                result = ent - 1u;
                found = true;
                break;
            }
            slot = (slot + 1u) & ht_mask;
        }
    }
    if (!found && dbg->file_count < dbg->file_cap)
    {
        const uint32_t noff = wf_dbg_pool_copy_cold(dbg, base, base_len);
        const uint32_t roff = wf_dbg_pool_copy_cold(dbg, raw_path, raw_len);
        if (is_main && dbg->file_count == 0u)
        {
            dbg->cu_name_off = wf_dbg_pool_copy_cold(dbg, mapped, mlen);
            dbg->cu_name_len = mlen;
            // DWARF 5 0-based file table: file[0] is the primary compilation unit source (no duplicate entry).
            dbg->files[0] = (WfDbgFile){
                .dir_idx = dir_idx,
                .name_off = noff,
                .name_len = base_len,
                .raw_off = roff,
                .raw_len = raw_len,
                .hash = h,
                .line_file_idx = 0u,
            };
            dbg->file_count = 1u;
            dbg->file_ht[slot] = 1u;
            if (dbg->dirs[dir_idx].line_dir_idx == UINT32_MAX && dbg->line_dir_count < dbg->dir_cap)
            {
                dbg->dirs[dir_idx].line_dir_idx = dbg->line_dir_count;
                dbg->line_dirs[dbg->line_dir_count++] = dir_idx;
            }
            dbg->line_files[0] = 0u;
            dbg->line_file_count = 1u;
            result = 0u;
        }
        else
        {
            const uint32_t idx = dbg->file_count++;
            dbg->files[idx] = (WfDbgFile){
                .dir_idx = dir_idx,
                .name_off = noff,
                .name_len = base_len,
                .raw_off = roff,
                .raw_len = raw_len,
                .hash = h,
                .line_file_idx = UINT32_MAX,
            };
            if (dbg->file_ht[slot] == 0u)
            {
                dbg->file_ht[slot] = idx + 1u;
            }
            result = idx;
        }
    }
    return result;
}

// Assigns a final DWARF 5 .debug_line file index lazily on first use by a row or subprogram.
BUSTER_WF_COLD
static uint32_t wf_dbg_use_line_file_cold(WfDbgState* dbg, uint32_t file_id)
{
    uint32_t result = 0u;
    if (file_id < dbg->file_count)
    {
        WfDbgFile* const f = &dbg->files[file_id];
        if (f->line_file_idx == UINT32_MAX && dbg->line_file_count < dbg->file_cap)
        {
            if (f->dir_idx < dbg->dir_count && dbg->dirs[f->dir_idx].line_dir_idx == UINT32_MAX &&
                dbg->line_dir_count < dbg->dir_cap)
            {
                dbg->dirs[f->dir_idx].line_dir_idx = dbg->line_dir_count;
                dbg->line_dirs[dbg->line_dir_count++] = f->dir_idx;
            }
            f->line_file_idx = dbg->line_file_count;
            dbg->line_files[dbg->line_file_count++] = file_id;
        }
        result = f->line_file_idx != UINT32_MAX ? f->line_file_idx : 0u;
    }
    return result;
}

static inline bool wf_dbg_splice_1k_has(const WfDbgState* dbg, uint32_t abs_blk)
{
    const uint32_t k = abs_blk >> 4;
    const uint32_t word = k >> 6;
    return dbg->splice_overflow ||
           (word < BUSTER_WF_DBG_SPLICE_BITS_WORDS && ((dbg->splice_1k_bits[word] >> (k & 63u)) & UINT64_C(1)) != 0u);
}

static inline uint64_t wf_dbg_block_nl_mask(const WfDbgState* dbg, const uint8_t* src_arena, uint32_t abs_blk, const WfDbgRegion* reg)
{
    uint64_t m = 0u;
    bool overridden = false;
    if (BUSTER_UNLIKELY(dbg->splice_blk_count != 0u && wf_dbg_splice_1k_has(dbg, abs_blk)))
    {
        uint32_t lo = 0u;
        uint32_t hi = dbg->splice_blk_count;
        while (lo < hi)
        {
            const uint32_t mid = lo + ((hi - lo) >> 1);
            const uint32_t mb = dbg->splice_blks[mid].abs_blk;
            if (mb < abs_blk)
            {
                lo = mid + 1u;
            }
            else if (mb > abs_blk)
            {
                hi = mid;
            }
            else
            {
                m = dbg->splice_blks[mid].orig_mask;
                overridden = true;
                break;
            }
        }
    }
    if (!overridden)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src_arena + (size_t)abs_blk * 64u));
        m = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
    }
    const uint32_t blk_lo = abs_blk << 6;
    if (BUSTER_UNLIKELY(blk_lo < reg->src_start))
    {
        const uint32_t skip = reg->src_start - blk_lo;
        m &= skip < 64u ? (~UINT64_C(0) << skip) : UINT64_C(0);
    }
    if (BUSTER_UNLIKELY(blk_lo + 64u > reg->src_end))
    {
        const uint32_t keep = reg->src_end > blk_lo ? (reg->src_end - blk_lo) : 0u;
        m &= keep < 64u ? ((UINT64_C(1) << keep) - 1u) : ~UINT64_C(0);
    }
    return m;
}

// Snapshots original physical newline masks before wf_splice_rewrite_cold / wf_blank_splices_move_cold mutates eng->src.
BUSTER_WF_PRESERVE_FE_COLD
static void wf_dbg_note_pre_splice_cold(WfEngine* eng, uint64_t start, uint64_t end)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL && start < (uint64_t)eng->cur_src_end)
    {
        const uint64_t lim = end < (uint64_t)eng->cur_src_end ? end : (uint64_t)eng->cur_src_end;
        const uint32_t first_blk = (uint32_t)(start >> 6);
        const uint32_t last_blk = (uint32_t)((lim > 0u ? (lim - 1u) : 0u) >> 6);
        const __m512i vnl = _mm512_set1_epi8('\n');
        for (uint32_t blk = first_blk; blk <= last_blk; blk += 1u)
        {
            uint32_t lo = 0u;
            uint32_t hi = dbg->splice_blk_count;
            bool exists = false;
            while (lo < hi)
            {
                const uint32_t mid = lo + ((hi - lo) >> 1);
                const uint32_t mb = dbg->splice_blks[mid].abs_blk;
                if (mb < blk)
                {
                    lo = mid + 1u;
                }
                else if (mb > blk)
                {
                    hi = mid;
                }
                else
                {
                    exists = true;
                    break;
                }
            }
            if (!exists && dbg->splice_blk_count < BUSTER_WF_DBG_MAX_SPLICE_BLKS)
            {
                const __m512i v = _mm512_loadu_si512((const void*)(eng->src + (size_t)blk * 64u));
                const uint64_t orig_m = (uint64_t)_mm512_cmpeq_epi8_mask(v, vnl);
                const uint32_t sc = dbg->splice_blk_count;
                if (lo < sc)
                {
                    memmove(dbg->splice_blks + lo + 1u, dbg->splice_blks + lo, (size_t)(sc - lo) * sizeof(WfDbgSpliceBlk));
                }
                dbg->splice_blks[lo] = (WfDbgSpliceBlk){
                    .abs_blk = blk,
                    .orig_mask = orig_m,
                };
                dbg->splice_blk_count = sc + 1u;
                const uint32_t k = blk >> 4;
                const uint32_t word = k >> 6;
                if (word < BUSTER_WF_DBG_SPLICE_BITS_WORDS)
                {
                    dbg->splice_1k_bits[word] |= UINT64_C(1) << (k & 63u);
                }
                else
                {
                    dbg->splice_overflow = true;
                }
            }
        }
    }
}

BUSTER_WF_COLD
static uint32_t wf_dbg_register_region_cold(WfDbgState* dbg, uint32_t src_start, uint32_t src_end, bool is_main)
{
    uint32_t idx = 0u;
    bool found = false;
    for (uint32_t i = 0u; i < dbg->region_count; i += 1u)
    {
        if (dbg->regions[i].src_start == src_start && dbg->regions[i].src_end == src_end)
        {
            idx = i;
            found = true;
            break;
        }
    }
    if (!found && dbg->region_count < dbg->region_cap)
    {
        const uint32_t base_blk = src_start >> 6;
        const uint32_t end_blk = src_end > src_start ? ((src_end + 63u) >> 6) : (base_blk + 1u);
        const uint32_t num_blks = end_blk > base_blk ? (end_blk - base_blk) : 1u;
        const uint32_t chk_cnt = (num_blks + 63u) >> 6;
        uint32_t chk_off = dbg->nl_chk_used;
        if (chk_off + chk_cnt <= dbg->nl_chk_cap)
        {
            dbg->nl_chk_used = chk_off + chk_cnt;
            dbg->nl_chk_lines[chk_off] = 0u;
            dbg->nl_chk_lstart[chk_off] = src_start;
        }
        else
        {
            chk_off = 0u;
        }
        idx = dbg->region_count++;
        dbg->regions[idx] = (WfDbgRegion){
            .src_start = src_start,
            .src_end = src_end,
            .base_blk = base_blk,
            .num_blks = num_blks,
            .scanned_blks = 0u,
            .cur_lines = 0u,
            .cur_lstart = src_start,
            .chk_off = chk_off,
            .chk_cnt = chk_cnt,
            .chk_ready = 1u,
            .in_main_win = is_main,
        };
    }
    return idx;
}

BUSTER_WF_COLD
static void wf_dbg_insert_seg_cold(WfDbgState* dbg, WfDbgSeg seg)
{
    if (dbg->seg_count < dbg->seg_cap)
    {
        uint32_t pos = dbg->seg_count;
        while (pos > 0u && dbg->segs[pos - 1u].src_start > seg.src_start)
        {
            dbg->segs[pos] = dbg->segs[pos - 1u];
            pos -= 1u;
        }
        dbg->segs[pos] = seg;
        dbg->seg_count += 1u;
    }
}

// Streams AVX-512 newline masks + prefix counts + line-start offsets for region 0 (main file) while L1/L2 warm.
static __attribute__((noinline)) void wf_dbg_nl_scan_main(WfEngine* eng, uint32_t target_byte)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL && dbg->region_count != 0u && dbg->regions[0].in_main_win)
    {
        WfDbgRegion* const reg = &dbg->regions[0];
        const uint32_t clamped = target_byte < reg->src_end ? target_byte : reg->src_end;
        const uint32_t target_abs = clamped > reg->src_start ? ((clamped + 63u) >> 6) : (reg->base_blk + 1u);
        const uint32_t target_rel = target_abs > reg->base_blk ? (target_abs - reg->base_blk) : 1u;
        uint32_t rb = reg->scanned_blks;
        if (target_rel > rb)
        {
            WfDbgNlWin* const win = dbg->nl_win;
            const uint8_t* const src = eng->src_arena;
            const uint32_t base_blk = reg->base_blk;
            const uint32_t max_rel = (reg->num_blks + 15u) & ~15u;
            uint32_t end_rel = (target_rel + 15u) & ~15u;
            if (end_rel > max_rel)
            {
                end_rel = max_rel;
            }
            const __m512i zero = _mm512_setzero_si512();
            const __m512i vnl = _mm512_set1_epi8('\n');
            const __m512i last = _mm512_set1_epi32(15);
            const __m512i none = _mm512_set1_epi32(64);
            const __m512i v1_16 = _mm512_setr_epi32(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
            __m512i count_in = _mm512_set1_epi32((int)reg->cur_lines);
            __m512i start_in = _mm512_set1_epi32((int)reg->cur_lstart);
            const bool has_splices = dbg->splice_blk_count != 0u;
            const bool unaligned_start = (reg->src_start & 63u) != 0u;

            for (; rb < end_rel; rb += 16u)
            {
                const uint32_t w = rb & BUSTER_WF_DBG_NL_WIN_MASK;
                const uint32_t abs_b = base_blk + rb;
                if ((rb & 63u) == 0u && (rb >> 6) < reg->chk_cnt)
                {
                    const uint32_t ci = reg->chk_off + (rb >> 6);
                    dbg->nl_chk_lines[ci] = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(count_in));
                    dbg->nl_chk_lstart[ci] = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(start_in));
                    if ((rb >> 6) + 1u > reg->chk_ready)
                    {
                        reg->chk_ready = (rb >> 6) + 1u;
                    }
                }
                uint64_t* const mp = win->mask + w;
                const bool chunk_splice = has_splices && (wf_dbg_splice_1k_has(dbg, abs_b) || wf_dbg_splice_1k_has(dbg, abs_b + 15u));
                const bool need_edge = chunk_splice || (rb == 0u && unaligned_start) || (rb + 16u >= reg->num_blks);
                __m512i m0;
                __m512i m1;
                if (BUSTER_LIKELY(!need_edge))
                {
                    const uint8_t* const p = src + (size_t)abs_b * 64u;
                    const uint64_t k0 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 0u * 64u)), vnl);
                    const uint64_t k1 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 1u * 64u)), vnl);
                    const uint64_t k2 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 2u * 64u)), vnl);
                    const uint64_t k3 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 3u * 64u)), vnl);
                    const uint64_t k4 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 4u * 64u)), vnl);
                    const uint64_t k5 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 5u * 64u)), vnl);
                    const uint64_t k6 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 6u * 64u)), vnl);
                    const uint64_t k7 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 7u * 64u)), vnl);
                    m0 = _mm512_set_epi64((long long)k7, (long long)k6, (long long)k5, (long long)k4,
                                          (long long)k3, (long long)k2, (long long)k1, (long long)k0);
                    _mm512_store_si512((void*)mp, m0);
                    const uint64_t k8 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 8u * 64u)), vnl);
                    const uint64_t k9 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 9u * 64u)), vnl);
                    const uint64_t k10 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 10u * 64u)), vnl);
                    const uint64_t k11 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 11u * 64u)), vnl);
                    const uint64_t k12 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 12u * 64u)), vnl);
                    const uint64_t k13 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 13u * 64u)), vnl);
                    const uint64_t k14 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 14u * 64u)), vnl);
                    const uint64_t k15 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 15u * 64u)), vnl);
                    m1 = _mm512_set_epi64((long long)k15, (long long)k14, (long long)k13, (long long)k12,
                                          (long long)k11, (long long)k10, (long long)k9, (long long)k8);
                    _mm512_store_si512((void*)(mp + 8u), m1);
                }
                else
                {
                    for (uint32_t j = 0u; j < 16u; j += 1u)
                    {
                        mp[j] = (rb + j < reg->num_blks) ? wf_dbg_block_nl_mask(dbg, src, abs_b + j, reg) : UINT64_C(0);
                    }
                    m0 = _mm512_load_si512((const void*)mp);
                    m1 = _mm512_load_si512((const void*)(mp + 8u));
                }
                const __m512i za = wf_dbg_narrow_u64_to_u32(_mm512_lzcnt_epi64(m0), _mm512_lzcnt_epi64(m1));
                __m512i cnt = wf_dbg_narrow_u64_to_u32(_mm512_popcnt_epi64(m0), _mm512_popcnt_epi64(m1));
                const __m512i block_end = _mm512_slli_epi32(_mm512_add_epi32(_mm512_set1_epi32((int)abs_b), v1_16), 6);
                __m512i st = _mm512_maskz_sub_epi32(_mm512_cmpneq_epi32_mask(za, none), block_end, za);
                cnt = _mm512_add_epi32(cnt, _mm512_alignr_epi32(cnt, zero, 15));
                st = _mm512_max_epu32(st, _mm512_alignr_epi32(st, zero, 15));
                cnt = _mm512_add_epi32(cnt, _mm512_alignr_epi32(cnt, zero, 14));
                st = _mm512_max_epu32(st, _mm512_alignr_epi32(st, zero, 14));
                cnt = _mm512_add_epi32(cnt, _mm512_alignr_epi32(cnt, zero, 12));
                st = _mm512_max_epu32(st, _mm512_alignr_epi32(st, zero, 12));
                cnt = _mm512_add_epi32(cnt, _mm512_alignr_epi32(cnt, zero, 8));
                st = _mm512_max_epu32(st, _mm512_alignr_epi32(st, zero, 8));
                cnt = _mm512_add_epi32(cnt, count_in);
                st = _mm512_max_epu32(st, start_in);
                const __m512i nb_out = _mm512_alignr_epi32(cnt, count_in, 15);
                const __m512i ls_out = _mm512_alignr_epi32(st, start_in, 15);
                _mm512_store_si512((void*)(win->before + w), nb_out);
                _mm512_store_si512((void*)(win->lstart + w), ls_out);
                if (BUSTER_UNLIKELY(w < 32u))
                {
                    _mm512_store_si512((void*)(win->mask + BUSTER_WF_DBG_NL_WIN_BLOCKS + w), m0);
                    _mm512_store_si512((void*)(win->mask + BUSTER_WF_DBG_NL_WIN_BLOCKS + w + 8u), m1);
                    _mm512_store_si512((void*)(win->before + BUSTER_WF_DBG_NL_WIN_BLOCKS + w), nb_out);
                    _mm512_store_si512((void*)(win->lstart + BUSTER_WF_DBG_NL_WIN_BLOCKS + w), ls_out);
                }
                count_in = _mm512_permutexvar_epi32(last, cnt);
                start_in = _mm512_permutexvar_epi32(last, st);
            }
            reg->scanned_blks = end_rel;
            reg->cur_lines = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(count_in));
            reg->cur_lstart = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(start_in));
        }
    }
}

// Refills the 256-block (16 KiB source, 4.5 KiB L1D) secondary newline cache from the nearest 4 KiB checkpoint via AVX-512.
static __attribute__((noinline)) void wf_dbg_nl_refill_cache_cold(
    WfDbgState* dbg, const uint8_t* src_arena, const WfDbgRegion* reg, uint32_t target_rel)
{
    WfDbgWork* const wk = dbg->wk;
    if (wk != NULL && reg->scanned_blks != 0u)
    {
        const uint32_t cache_lo = target_rel & ~63u;
        uint32_t cache_hi = cache_lo + BUSTER_WF_DBG_NL_CACHE_BLOCKS;
        if (cache_hi > reg->scanned_blks)
        {
            cache_hi = reg->scanned_blks;
        }
        const uint32_t chk_idx = cache_lo >> 6;
        const uint32_t max_chk = reg->chk_ready > 0u ? (reg->chk_ready - 1u) : 0u;
        const uint32_t use_chk = chk_idx <= max_chk ? chk_idx : max_chk;
        const uint32_t chk_slot = reg->chk_off + use_chk;
        uint32_t b = use_chk << 6;
        const __m512i zero = _mm512_setzero_si512();
        const __m512i vnl = _mm512_set1_epi8('\n');
        const __m512i last = _mm512_set1_epi32(15);
        const __m512i none = _mm512_set1_epi32(64);
        const __m512i v1_16 = _mm512_setr_epi32(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
        __m512i count_in = _mm512_set1_epi32((int)dbg->nl_chk_lines[chk_slot]);
        __m512i start_in = _mm512_set1_epi32((int)dbg->nl_chk_lstart[chk_slot]);
        const uint32_t base_blk = reg->base_blk;
        const bool has_splices = dbg->splice_blk_count != 0u;
        const bool unaligned_start = (reg->src_start & 63u) != 0u;
        uint64_t spill_m[16] __attribute__((aligned(64)));

        for (; b < cache_hi; b += 16u)
        {
            const uint32_t abs_b = base_blk + b;
            const bool store = b >= cache_lo;
            const uint32_t d = store ? (b - cache_lo) : 0u;
            uint64_t* const mp = store ? (wk->nl_cache_mask + d) : spill_m;
            const bool chunk_splice = has_splices && (wf_dbg_splice_1k_has(dbg, abs_b) || wf_dbg_splice_1k_has(dbg, abs_b + 15u));
            const bool need_edge = chunk_splice || (b == 0u && unaligned_start) || (b + 16u >= reg->num_blks);
            __m512i m0;
            __m512i m1;
            if (BUSTER_LIKELY(!need_edge))
            {
                const uint8_t* const p = src_arena + (size_t)abs_b * 64u;
                const uint64_t k0 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 0u * 64u)), vnl);
                const uint64_t k1 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 1u * 64u)), vnl);
                const uint64_t k2 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 2u * 64u)), vnl);
                const uint64_t k3 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 3u * 64u)), vnl);
                const uint64_t k4 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 4u * 64u)), vnl);
                const uint64_t k5 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 5u * 64u)), vnl);
                const uint64_t k6 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 6u * 64u)), vnl);
                const uint64_t k7 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 7u * 64u)), vnl);
                m0 = _mm512_set_epi64((long long)k7, (long long)k6, (long long)k5, (long long)k4,
                                      (long long)k3, (long long)k2, (long long)k1, (long long)k0);
                _mm512_store_si512((void*)mp, m0);
                const uint64_t k8 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 8u * 64u)), vnl);
                const uint64_t k9 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 9u * 64u)), vnl);
                const uint64_t k10 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 10u * 64u)), vnl);
                const uint64_t k11 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 11u * 64u)), vnl);
                const uint64_t k12 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 12u * 64u)), vnl);
                const uint64_t k13 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 13u * 64u)), vnl);
                const uint64_t k14 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 14u * 64u)), vnl);
                const uint64_t k15 = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(p + 15u * 64u)), vnl);
                m1 = _mm512_set_epi64((long long)k15, (long long)k14, (long long)k13, (long long)k12,
                                      (long long)k11, (long long)k10, (long long)k9, (long long)k8);
                _mm512_store_si512((void*)(mp + 8u), m1);
            }
            else
            {
                for (uint32_t j = 0u; j < 16u; j += 1u)
                {
                    mp[j] = (b + j < reg->num_blks) ? wf_dbg_block_nl_mask(dbg, src_arena, abs_b + j, reg) : UINT64_C(0);
                }
                m0 = _mm512_load_si512((const void*)mp);
                m1 = _mm512_load_si512((const void*)(mp + 8u));
            }
            const __m512i za = wf_dbg_narrow_u64_to_u32(_mm512_lzcnt_epi64(m0), _mm512_lzcnt_epi64(m1));
            __m512i cnt = wf_dbg_narrow_u64_to_u32(_mm512_popcnt_epi64(m0), _mm512_popcnt_epi64(m1));
            const __m512i block_end = _mm512_slli_epi32(_mm512_add_epi32(_mm512_set1_epi32((int)abs_b), v1_16), 6);
            __m512i st = _mm512_maskz_sub_epi32(_mm512_cmpneq_epi32_mask(za, none), block_end, za);
            cnt = _mm512_add_epi32(cnt, _mm512_alignr_epi32(cnt, zero, 15));
            st = _mm512_max_epu32(st, _mm512_alignr_epi32(st, zero, 15));
            cnt = _mm512_add_epi32(cnt, _mm512_alignr_epi32(cnt, zero, 14));
            st = _mm512_max_epu32(st, _mm512_alignr_epi32(st, zero, 14));
            cnt = _mm512_add_epi32(cnt, _mm512_alignr_epi32(cnt, zero, 12));
            st = _mm512_max_epu32(st, _mm512_alignr_epi32(st, zero, 12));
            cnt = _mm512_add_epi32(cnt, _mm512_alignr_epi32(cnt, zero, 8));
            st = _mm512_max_epu32(st, _mm512_alignr_epi32(st, zero, 8));
            cnt = _mm512_add_epi32(cnt, count_in);
            st = _mm512_max_epu32(st, start_in);
            if (BUSTER_LIKELY(store))
            {
                _mm512_store_si512((void*)(wk->nl_cache_before + d), _mm512_alignr_epi32(cnt, count_in, 15));
                _mm512_store_si512((void*)(wk->nl_cache_lstart + d), _mm512_alignr_epi32(st, start_in, 15));
            }
            count_in = _mm512_permutexvar_epi32(last, cnt);
            start_in = _mm512_permutexvar_epi32(last, st);
        }
        wk->nl_cache_lo = cache_lo;
        wk->nl_cache_hi = cache_hi;
    }
}

// Lazily populates 4 KiB checkpoints for a non-main region (included header or #line-relocated slice).
BUSTER_WF_COLD
static void wf_dbg_region_fill_chk_cold(const WfDbgState* dbg, const uint8_t* src_arena, WfDbgRegion* reg, uint32_t target_chk)
{
    const uint32_t lim_chk = target_chk < reg->chk_cnt ? target_chk : (reg->chk_cnt - 1u);
    while (reg->chk_ready <= lim_chk)
    {
        const uint32_t prev_chk = reg->chk_ready - 1u;
        uint32_t lines = dbg->nl_chk_lines[reg->chk_off + prev_chk];
        uint32_t lstart = dbg->nl_chk_lstart[reg->chk_off + prev_chk];
        const uint32_t rb_start = prev_chk << 6;
        uint32_t rb_end = rb_start + 64u;
        if (rb_end > reg->num_blks)
        {
            rb_end = reg->num_blks;
        }
        for (uint32_t rb = rb_start; rb < rb_end; rb += 1u)
        {
            const uint32_t abs_b = reg->base_blk + rb;
            const uint64_t m = wf_dbg_block_nl_mask(dbg, src_arena, abs_b, reg);
            if (m != 0u)
            {
                lines += (uint32_t)_mm_popcnt_u64(m);
                const uint32_t top = 63u - (uint32_t)_lzcnt_u64(m);
                lstart = (abs_b << 6) + top + 1u;
            }
        }
        dbg->nl_chk_lines[reg->chk_off + reg->chk_ready] = lines;
        dbg->nl_chk_lstart[reg->chk_off + reg->chk_ready] = lstart;
        reg->chk_ready += 1u;
    }
}

// Resolves physical 1-based (line, col) for any byte offset `pos` inside `reg`.
BUSTER_WF_COLD
static void wf_dbg_region_phys_cold(WfEngine* eng, WfDbgRegion* reg, uint32_t pos, uint32_t* out_line, uint32_t* out_col)
{
    WfDbgState* const dbg = wf_dbg(eng);
    uint32_t p = pos;
    if (p < reg->src_start)
    {
        p = reg->src_start;
    }
    if (p > reg->src_end)
    {
        p = reg->src_end;
    }
    const uint32_t abs_blk = p >> 6;
    const uint32_t rel_blk = abs_blk >= reg->base_blk ? (abs_blk - reg->base_blk) : 0u;
    const uint32_t lane = p & 63u;
    uint32_t lines_before = 0u;
    uint32_t lstart = reg->src_start;
    uint64_t blk_mask = 0u;
    bool hit_win = false;

    if (reg->in_main_win)
    {
        if (rel_blk >= reg->scanned_blks)
        {
            wf_dbg_nl_scan_main(eng, p + 1u);
        }
        const uint32_t win_end = reg->scanned_blks;
        const uint32_t win_lo = win_end > BUSTER_WF_DBG_NL_WIN_BLOCKS ? (win_end - BUSTER_WF_DBG_NL_WIN_BLOCKS) : 0u;
        if (rel_blk >= win_lo && rel_blk < win_end)
        {
            const uint32_t w = rel_blk & BUSTER_WF_DBG_NL_WIN_MASK;
            blk_mask = dbg->nl_win->mask[w];
            lines_before = dbg->nl_win->before[w];
            lstart = dbg->nl_win->lstart[w];
            hit_win = true;
        }
        else if (rel_blk < win_end && dbg->wk != NULL)
        {
            WfDbgWork* const wk = dbg->wk;
            if (rel_blk < wk->nl_cache_lo || rel_blk >= wk->nl_cache_hi)
            {
                wf_dbg_nl_refill_cache_cold(dbg, eng->src_arena, reg, rel_blk);
            }
            if (rel_blk >= wk->nl_cache_lo && rel_blk < wk->nl_cache_hi)
            {
                const uint32_t d = rel_blk - wk->nl_cache_lo;
                blk_mask = wk->nl_cache_mask[d];
                lines_before = wk->nl_cache_before[d];
                lstart = wk->nl_cache_lstart[d];
                hit_win = true;
            }
        }
    }
    if (!hit_win)
    {
        const uint32_t chk_i = rel_blk >> 6;
        if (chk_i >= reg->chk_ready)
        {
            wf_dbg_region_fill_chk_cold(dbg, eng->src_arena, reg, chk_i);
        }
        const uint32_t use_chk = chk_i < reg->chk_ready ? chk_i : (reg->chk_ready - 1u);
        lines_before = dbg->nl_chk_lines[reg->chk_off + use_chk];
        lstart = dbg->nl_chk_lstart[reg->chk_off + use_chk];
        const uint32_t walk_lo = use_chk << 6;
        for (uint32_t rb = walk_lo; rb < rel_blk; rb += 1u)
        {
            const uint32_t ab = reg->base_blk + rb;
            const uint64_t m = wf_dbg_block_nl_mask(dbg, eng->src_arena, ab, reg);
            if (m != 0u)
            {
                lines_before += (uint32_t)_mm_popcnt_u64(m);
                const uint32_t top = 63u - (uint32_t)_lzcnt_u64(m);
                lstart = (ab << 6) + top + 1u;
            }
        }
        blk_mask = wf_dbg_block_nl_mask(dbg, eng->src_arena, abs_blk, reg);
    }
    const uint64_t before_m = _bzhi_u64(blk_mask, lane);
    const uint32_t in_blk_lines = (uint32_t)_mm_popcnt_u64(before_m);
    if (before_m != 0u)
    {
        const uint32_t top = 63u - (uint32_t)_lzcnt_u64(before_m);
        lstart = (abs_blk << 6) + top + 1u;
    }
    *out_line = lines_before + in_blk_lines + 1u;
    *out_col = p >= lstart ? (p - lstart + 1u) : 1u;
}

static inline uint32_t wf_dbg_find_seg_idx(const WfDbgState* dbg, uint32_t pos)
{
    uint32_t lo = 0u;
    uint32_t hi = dbg->seg_count;
    uint32_t result = UINT32_MAX;
    while (lo < hi)
    {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        const WfDbgSeg* const s = &dbg->segs[mid];
        if (pos < s->src_start)
        {
            hi = mid;
        }
        else if (pos >= s->src_end && !(pos == s->src_start && s->src_start == s->src_end))
        {
            lo = mid + 1u;
        }
        else
        {
            result = mid;
            break;
        }
    }
    return result;
}

BUSTER_WF_COLD
static bool wf_dbg_resolve_pos_cold(WfEngine* eng, uint32_t src_off, uint32_t* out_file_id, uint32_t* out_line, uint32_t* out_col)
{
    WfDbgState* const dbg = wf_dbg(eng);
    bool ok = false;
    uint32_t fid = 0u;
    uint32_t line = 0u;
    uint32_t col = 0u;
    if (dbg != NULL && src_off != BUSTER_WF_DBG_POS_NONE && dbg->seg_count != 0u)
    {
        const uint32_t si = wf_dbg_find_seg_idx(dbg, src_off);
        if (si != UINT32_MAX)
        {
            const WfDbgSeg seg = dbg->segs[si];
            if (seg.region_idx < dbg->region_count)
            {
                uint32_t phys_line = 1u;
                uint32_t phys_col = 1u;
                wf_dbg_region_phys_cold(eng, &dbg->regions[seg.region_idx], src_off, &phys_line, &phys_col);
                const int64_t adj = (int64_t)phys_line + (int64_t)seg.line_bias;
                fid = seg.file_id;
                line = adj > 0 ? (uint32_t)adj : 1u;
                col = phys_col;
                ok = true;
            }
        }
    }
    *out_file_id = fid;
    *out_line = line;
    *out_col = col;
    return ok;
}

BUSTER_WF_COLD
static void wf_dbg_on_unit_start_cold(WfEngine* eng, uint32_t src_start, uint32_t src_end, const char* path, uint32_t path_len)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL)
    {
        const uint32_t fid = wf_dbg_intern_file_cold(dbg, path, path_len, true);
        (void)wf_dbg_use_line_file_cold(dbg, fid);
        const uint32_t rid = wf_dbg_register_region_cold(dbg, src_start, src_end, true);
        wf_dbg_insert_seg_cold(dbg, (WfDbgSeg){
            .src_start = src_start,
            .src_end = src_end,
            .region_idx = rid,
            .file_id = fid,
            .line_bias = 0,
        });
        if (dbg->seen_range_count < dbg->seen_range_cap)
        {
            dbg->seen_ranges[dbg->seen_range_count++] = (WfDbgRange){ .src_start = src_start, .src_end = src_end };
        }
        dbg->inc_reused[0] = false;
    }
}

BUSTER_WF_COLD
static bool wf_dbg_hdr_has_line_cold(WfEngine* eng, uint64_t dev, uint64_t ino)
{
    const WfDbgState* const dbg = wf_dbg_const(eng);
    bool found = false;
    if (dbg != NULL && dbg->hdr_line_count != 0u)
    {
        for (uint32_t i = 0u; i < dbg->hdr_line_count; i += 1u)
        {
            if (dbg->hdr_line_inos[i].dev == dev && dbg->hdr_line_inos[i].ino == ino)
            {
                found = true;
                break;
            }
        }
    }
    return found;
}

BUSTER_WF_COLD
static void wf_dbg_hdr_mark_line_cold(WfDbgState* dbg, uint64_t dev, uint64_t ino)
{
    bool exists = false;
    for (uint32_t i = 0u; i < dbg->hdr_line_count; i += 1u)
    {
        if (dbg->hdr_line_inos[i].dev == dev && dbg->hdr_line_inos[i].ino == ino)
        {
            exists = true;
            break;
        }
    }
    if (!exists && dbg->hdr_line_count < dbg->hdr_line_cap)
    {
        dbg->hdr_line_inos[dbg->hdr_line_count++] = (WfDbgDevIno){ .dev = dev, .ino = ino };
    }
}

BUSTER_WF_COLD
static void wf_dbg_on_include_enter_cold(WfEngine* eng, uint32_t depth, uint32_t src_start, uint32_t src_end,
    const char* path, uint32_t path_len)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL && depth < BUSTER_WF_MAX_INC_DEPTH)
    {
        bool seen = false;
        for (uint32_t i = 0u; i < dbg->seen_range_count; i += 1u)
        {
            if (dbg->seen_ranges[i].src_start == src_start && dbg->seen_ranges[i].src_end == src_end)
            {
                seen = true;
                break;
            }
        }
        dbg->inc_reused[depth] = seen;
        if (!seen)
        {
            if (dbg->seen_range_count < dbg->seen_range_cap)
            {
                dbg->seen_ranges[dbg->seen_range_count++] = (WfDbgRange){ .src_start = src_start, .src_end = src_end };
            }
            const uint32_t fid = wf_dbg_intern_file_cold(dbg, path, path_len, false);
            const uint32_t rid = wf_dbg_register_region_cold(dbg, src_start, src_end, false);
            wf_dbg_insert_seg_cold(dbg, (WfDbgSeg){
                .src_start = src_start,
                .src_end = src_end,
                .region_idx = rid,
                .file_id = fid,
                .line_bias = 0,
            });
        }
    }
}

// Handles `#line N ["file"]`. Returns true if the current frame's range was reused from an earlier inclusion
// so the caller must copy [next_pos..cur_end) to a fresh arena slice and call wf_dbg_on_line_relocated_cold.
BUSTER_WF_COLD
static bool wf_dbg_on_line_cold(WfEngine* eng, uint32_t depth, uint32_t cur_end, uint32_t next_pos,
    int32_t line_num, const char* virt_path, uint32_t virt_len, uint64_t dev, uint64_t ino)
{
    WfDbgState* const dbg = wf_dbg(eng);
    bool need_reloc = false;
    if (dbg != NULL && depth < BUSTER_WF_MAX_INC_DEPTH)
    {
        if (depth > 0u && (dev != 0u || ino != 0u))
        {
            wf_dbg_hdr_mark_line_cold(dbg, dev, ino);
        }
        if (depth > 0u && dbg->inc_reused[depth])
        {
            need_reloc = true;
        }
        else if (next_pos < cur_end)
        {
            const uint32_t si = wf_dbg_find_seg_idx(dbg, next_pos);
            if (si != UINT32_MAX)
            {
                const uint32_t rid = dbg->segs[si].region_idx;
                const uint32_t fid = wf_dbg_intern_file_cold(dbg, virt_path, virt_len, false);
                uint32_t phys_line = 1u;
                uint32_t phys_col = 1u;
                wf_dbg_region_phys_cold(eng, &dbg->regions[rid], next_pos, &phys_line, &phys_col);
                const int32_t bias = line_num - (int32_t)phys_line;
                const uint32_t old_end = dbg->segs[si].src_end;
                if (dbg->segs[si].src_start == next_pos)
                {
                    dbg->segs[si].file_id = fid;
                    dbg->segs[si].line_bias = bias;
                }
                else
                {
                    dbg->segs[si].src_end = next_pos;
                    wf_dbg_insert_seg_cold(dbg, (WfDbgSeg){
                        .src_start = next_pos,
                        .src_end = old_end,
                        .region_idx = rid,
                        .file_id = fid,
                        .line_bias = bias,
                    });
                }
            }
        }
    }
    return need_reloc;
}

BUSTER_WF_COLD
static void wf_dbg_on_line_relocated_cold(WfEngine* eng, uint32_t depth, uint32_t new_start, uint32_t new_end,
    int32_t line_num, const char* virt_path, uint32_t virt_len)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL && depth < BUSTER_WF_MAX_INC_DEPTH)
    {
        dbg->inc_reused[depth] = false;
        if (dbg->seen_range_count < dbg->seen_range_cap)
        {
            dbg->seen_ranges[dbg->seen_range_count++] = (WfDbgRange){ .src_start = new_start, .src_end = new_end };
        }
        const uint32_t fid = wf_dbg_intern_file_cold(dbg, virt_path, virt_len, false);
        const uint32_t rid = wf_dbg_register_region_cold(dbg, new_start, new_end, false);
        wf_dbg_insert_seg_cold(dbg, (WfDbgSeg){
            .src_start = new_start,
            .src_end = new_end,
            .region_idx = rid,
            .file_id = fid,
            .line_bias = line_num - 1,
        });
    }
}

// AVX-512 1-byte signed-delta + exact growable escape encoder for deferred function bodies (zero collisions, zero wrap).
static __attribute__((noinline)) void wf_dbg_inl_encode_pos(WfEngine* eng, const uint32_t* src_p, uint32_t n, uint32_t* out_pos_off, uint32_t* out_esc_off)
{
    WfDbgState* const dbg = wf_dbg(eng);
    uint32_t poff = 0u;
    uint32_t eoff = 0u;
    if (dbg != NULL && n != 0u && dbg->inl_dpos_used + n + 16u <= BUSTER_WF_DBG_INL_DPOS_CAP)
    {
        poff = dbg->inl_dpos_used;
        eoff = dbg->inl_pos_esc_used;
        int8_t* const dst_d = dbg->inl_dpos + poff;
        uint32_t* const dst_esc = dbg->inl_pos_esc;
        uint32_t esc_n = eoff;
        dst_d[0] = (int8_t)-128;
        if (esc_n < BUSTER_WF_DBG_INL_ESC_CAP)
        {
            dst_esc[esc_n] = src_p[0];
        }
        esc_n += 1u;
        uint32_t i = 1u;
        const __m512i v127 = _mm512_set1_epi32(127);
        const __m512i v254 = _mm512_set1_epi32(254);
        const __m512i vm128 = _mm512_set1_epi32(-128);
        const __m512i v15 = _mm512_set1_epi32(15);
        __m512i prev_v = _mm512_set1_epi32((int)src_p[0]);
        for (; i + 16u <= n; i += 16u)
        {
            const __m512i vp = _mm512_loadu_si512((const void*)(src_p + i));
            const __m512i vprev = _mm512_alignr_epi32(vp, prev_v, 15);
            const __m512i vd = _mm512_sub_epi32(vp, vprev);
            const __mmask16 ok = _mm512_cmple_epu32_mask(_mm512_add_epi32(vd, v127), v254);
            const __m512i vout = _mm512_mask_mov_epi32(vm128, ok, vd);
            _mm_storeu_si128((__m128i*)(dst_d + i), _mm512_cvtepi32_epi8(vout));
            const __mmask16 esc = (__mmask16)(~ok);
            if (BUSTER_UNLIKELY(esc != 0u))
            {
                const uint32_t cnt = (uint32_t)_mm_popcnt_u32((uint32_t)esc);
                if (esc_n + 16u <= BUSTER_WF_DBG_INL_ESC_CAP)
                {
                    _mm512_storeu_si512((void*)(dst_esc + esc_n), _mm512_maskz_compress_epi32(esc, vp));
                }
                esc_n += cnt;
            }
            prev_v = _mm512_permutexvar_epi32(v15, vp);
        }
        uint32_t prev = src_p[i - 1u];
        for (; i < n; i += 1u)
        {
            const uint32_t p = src_p[i];
            const int32_t d = (int32_t)(p - prev);
            if ((uint32_t)(d + 127) <= 254u)
            {
                dst_d[i] = (int8_t)d;
            }
            else
            {
                dst_d[i] = (int8_t)-128;
                if (esc_n < BUSTER_WF_DBG_INL_ESC_CAP)
                {
                    dst_esc[esc_n] = p;
                }
                esc_n += 1u;
            }
            prev = p;
        }
        dbg->inl_dpos_used = poff + n;
        dbg->inl_pos_esc_used = esc_n;
    }
    *out_pos_off = poff;
    *out_esc_off = eoff;
}

static __attribute__((noinline)) void wf_dbg_inl_decode_pos(WfEngine* eng, uint32_t* dst_p, uint32_t pos_off, uint32_t esc_off, uint32_t n)
{
    const WfDbgState* const dbg = wf_dbg_const(eng);
    if (dbg != NULL && n != 0u && pos_off + n <= dbg->inl_dpos_used)
    {
        const int8_t* const src_d = dbg->inl_dpos + pos_off;
        const uint32_t* const src_esc = dbg->inl_pos_esc;
        uint32_t ei = esc_off;
        uint32_t prev = 0u;
        uint32_t i = 0u;
        const __m512i zero = _mm512_setzero_si512();
        const __m128i vm128 = _mm_set1_epi8((char)-128);
        for (; i + 16u <= n; i += 16u)
        {
            const __m128i d8 = _mm_loadu_si128((const __m128i*)(src_d + i));
            const __mmask16 esc = _mm_cmpeq_epi8_mask(d8, vm128);
            if (BUSTER_LIKELY(esc == 0u))
            {
                __m512i d = _mm512_cvtepi8_epi32(d8);
                d = _mm512_add_epi32(d, _mm512_alignr_epi32(d, zero, 15));
                d = _mm512_add_epi32(d, _mm512_alignr_epi32(d, zero, 14));
                d = _mm512_add_epi32(d, _mm512_alignr_epi32(d, zero, 12));
                d = _mm512_add_epi32(d, _mm512_alignr_epi32(d, zero, 8));
                d = _mm512_add_epi32(d, _mm512_set1_epi32((int)prev));
                _mm512_storeu_si512((void*)(dst_p + i), d);
                prev = dst_p[i + 15u];
            }
            else
            {
                for (uint32_t j = 0u; j < 16u; j += 1u)
                {
                    const int8_t dj = src_d[i + j];
                    if (dj != (int8_t)-128)
                    {
                        prev = (uint32_t)((int32_t)prev + (int32_t)dj);
                    }
                    else
                    {
                        prev = ei < BUSTER_WF_DBG_INL_ESC_CAP ? src_esc[ei] : BUSTER_WF_DBG_POS_NONE;
                        ei += 1u;
                    }
                    dst_p[i + j] = prev;
                }
            }
        }
        for (; i < n; i += 1u)
        {
            const int8_t d = src_d[i];
            if (d != (int8_t)-128)
            {
                prev = (uint32_t)((int32_t)prev + (int32_t)d);
            }
            else
            {
                prev = ei < BUSTER_WF_DBG_INL_ESC_CAP ? src_esc[ei] : BUSTER_WF_DBG_POS_NONE;
                ei += 1u;
            }
            dst_p[i] = prev;
        }
    }
}

static inline void wf_dbg_fill_u32(uint32_t* dst, uint32_t val, uint32_t count)
{
    const __m512i v = _mm512_set1_epi32((int)val);
    if (BUSTER_LIKELY(count <= 16u))
    {
        const __mmask16 km = (__mmask16)((1u << count) - 1u);
        _mm512_mask_storeu_epi32((void*)dst, km, v);
    }
    else
    {
        uint32_t i = 0u;
        for (; i + 16u <= count; i += 16u)
        {
            _mm512_storeu_si512((void*)(dst + i), v);
        }
        if (i < count)
        {
            const __mmask16 km = (__mmask16)((1u << (count - i)) - 1u);
            _mm512_mask_storeu_epi32((void*)(dst + i), km, v);
        }
    }
}

static inline void wf_dbg_copy_u32(uint32_t* dst, const uint32_t* src, uint32_t count)
{
    if (BUSTER_LIKELY(count <= 16u))
    {
        const __mmask16 km = (__mmask16)((1u << count) - 1u);
        _mm512_mask_storeu_epi32((void*)dst, km, _mm512_maskz_loadu_epi32(km, (const void*)src));
    }
    else
    {
        uint32_t i = 0u;
        for (; i + 16u <= count; i += 16u)
        {
            _mm512_storeu_si512((void*)(dst + i), _mm512_loadu_si512((const void*)(src + i)));
        }
        if (i < count)
        {
            const __mmask16 km = (__mmask16)((1u << (count - i)) - 1u);
            _mm512_mask_storeu_epi32((void*)(dst + i), km, _mm512_maskz_loadu_epi32(km, (const void*)(src + i)));
        }
    }
}

// Writes resolved token positions for [0..count) to stdout when --wf-dump-positions is active (for clang -dump-tokens verification).
BUSTER_WF_COLD
static void wf_dbg_dump_positions_cold(WfEngine* eng, const uint8_t* kinds, const uint32_t* poss, uint32_t count)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL && count != 0u)
    {
        char buf[4096];
        uint32_t used = 0u;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const uint8_t k = kinds[i];
            if (k == WF_TOK_PRAGMA_PACK || k == WF_TOK_RAW_BYTES)
            {
                if (k == WF_TOK_PRAGMA_PACK)
                {
                    continue;
                }
            }
            uint32_t fid = 0u;
            uint32_t line = 0u;
            uint32_t col = 0u;
            (void)wf_dbg_resolve_pos_cold(eng, poss[i], &fid, &line, &col);
            const char* fname = "";
            uint32_t flen = 0u;
            if (fid < dbg->file_count)
            {
                fname = dbg->path_pool + dbg->files[fid].raw_off;
                flen = dbg->files[fid].raw_len;
            }
            if (used + flen + 64u > sizeof(buf))
            {
                if (used != 0u)
                {
                    (void)wf_sys_write_raw(STDOUT_FILENO, buf, used);
                    used = 0u;
                }
            }
            if (flen + 64u <= sizeof(buf))
            {
                memcpy(buf + used, fname, flen);
                used += flen;
                buf[used++] = ':';
                used += wf_str_u32(buf + used, line);
                buf[used++] = ':';
                used += wf_str_u32(buf + used, col);
                buf[used++] = '\t';
                used += wf_str_u32(buf + used, (uint32_t)k);
                buf[used++] = '\n';
            }
        }
        if (used != 0u)
        {
            (void)wf_sys_write_raw(STDOUT_FILENO, buf, used);
        }
    }
}

// ---------------------------------------------------------------------------
// Step 3: Micro-op row recording, AVX-512 line resolution/packing, -g1 DWARF 5 emission
// ---------------------------------------------------------------------------

static inline __m512i wf_dbg_all32(uint32_t x)
{
    return _mm512_set1_epi32((int)x);
}

static inline __mmask16 wf_dbg_first_n(uint32_t n)
{
    return (__mmask16)(n < 16u ? ((UINT32_C(1) << n) - 1u) : 0xffffu);
}

static inline uint8_t* wf_dbg_put_uleb(uint8_t* w, uint32_t v)
{
    while (v > 127u)
    {
        *w++ = (uint8_t)(v | 128u);
        v >>= 7;
    }
    *w++ = (uint8_t)v;
    return w;
}

static inline uint8_t* wf_dbg_put_sleb(uint8_t* w, int32_t v)
{
    while (v < -64 || v > 63)
    {
        *w++ = (uint8_t)(v | 128);
        v >>= 7;
    }
    *w++ = (uint8_t)(v & 127);
    return w;
}

static inline void wf_dbg_put_u16(uint8_t* w, uint16_t v)
{
    memcpy(w, &v, 2u);
}

static inline void wf_dbg_put_u32(uint8_t* w, uint32_t v)
{
    memcpy(w, &v, 4u);
}

static inline void wf_dbg_put_u64(uint8_t* w, uint64_t v)
{
    memcpy(w, &v, 8u);
}

static inline bool wf_dbg_ensure_line_prog(WfDbgState* dbg, uint32_t extra)
{
    bool ok = true;
    const uint32_t need = dbg->sec_line_prog_used + extra;
    if (BUSTER_UNLIKELY(need > dbg->sec_line_prog_cap))
    {
        void* p = dbg->sec_line_prog;
        ok = wf_dbg_grow_buf_cold(dbg, 3u, &p, &dbg->sec_line_prog_cap, 1u, dbg->sec_line_prog_used, need);
        dbg->sec_line_prog = (uint8_t*)p;
    }
    return ok;
}

static inline bool wf_dbg_ensure_line_hdr(WfDbgState* dbg, uint32_t extra)
{
    bool ok = true;
    const uint32_t need = dbg->sec_line_hdr_used + extra;
    if (BUSTER_UNLIKELY(need > dbg->sec_line_hdr_cap))
    {
        void* p = dbg->sec_line_hdr;
        ok = wf_dbg_grow_buf_cold(dbg, 2u, &p, &dbg->sec_line_hdr_cap, 1u, dbg->sec_line_hdr_used, need);
        dbg->sec_line_hdr = (uint8_t*)p;
    }
    return ok;
}

static inline bool wf_dbg_ensure_info(WfDbgState* dbg, uint32_t extra)
{
    bool ok = true;
    const uint32_t need = dbg->sec_info_used + extra;
    if (BUSTER_UNLIKELY(need > dbg->sec_info_cap))
    {
        void* p = dbg->sec_info;
        ok = wf_dbg_grow_buf_cold(dbg, 4u, &p, &dbg->sec_info_cap, 1u, dbg->sec_info_used, need);
        dbg->sec_info = (uint8_t*)p;
    }
    return ok;
}

static inline bool wf_dbg_ensure_rng(WfDbgState* dbg, uint32_t extra)
{
    bool ok = true;
    const uint32_t need = dbg->sec_rng_used + extra;
    if (BUSTER_UNLIKELY(need > dbg->sec_rng_cap))
    {
        void* p = dbg->sec_rng;
        ok = wf_dbg_grow_buf_cold(dbg, 5u, &p, &dbg->sec_rng_cap, 1u, dbg->sec_rng_used, need);
        dbg->sec_rng = (uint8_t*)p;
    }
    return ok;
}

static inline void wf_dbg_set_pending_prolog_end(WfEngine* eng, uint32_t mop_idx)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL && dbg->wk != NULL)
    {
        dbg->wk->pend_prolog_mop = mop_idx;
    }
}

// Tags the first real (non-NOP, non-LABEL) instruction mop at or after pend_prolog_mop with PROLOG_END | FORCE_ROW.
static __attribute__((noinline)) void wf_dbg_tag_pending_prolog_end(
    WfEngine* eng, const uint64_t* mops, uint32_t total, uint32_t mop_nop, uint32_t flag_lbl, uint32_t flag_raw)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL && dbg->wk != NULL)
    {
        const uint32_t start = dbg->wk->pend_prolog_mop;
        if (start != UINT32_MAX && start < total)
        {
            for (uint32_t k = start; k < total; k += 1u)
            {
                const uint32_t lo = (uint32_t)mops[k];
                const uint32_t op = lo & 0x3fu;
                const uint32_t fl = (lo >> 20) & 0xfu;
                const bool is_zero = (fl & flag_lbl) != 0u || (op == mop_nop && (fl & flag_raw) == 0u);
                if (!is_zero)
                {
                    eng->mop_pos[k] |= BUSTER_WF_DBG_POS_PROLOG_END | BUSTER_WF_DBG_POS_FORCE_ROW;
                    dbg->wk->pend_prolog_mop = UINT32_MAX;
                    break;
                }
            }
        }
    }
}

// Fast O(1) (line_file_idx, line) lookup hitting L2 nl_win or L1D nl_cache, falling back to exact cold resolution.
static inline bool wf_dbg_resolve_lfile_line_fast(WfEngine* eng, uint32_t src_off, uint32_t* out_lfile, uint32_t* out_line)
{
    WfDbgState* const dbg = wf_dbg(eng);
    bool ok = false;
    uint32_t lfile = 0u;
    uint32_t line = 1u;
    if (BUSTER_LIKELY(dbg != NULL && src_off != BUSTER_WF_DBG_POS_NONE && dbg->seg_count != 0u && dbg->region_count != 0u))
    {
        const WfDbgSeg s0 = dbg->segs[0];
        const WfDbgRegion* const r0 = &dbg->regions[0];
        if (BUSTER_LIKELY(s0.region_idx == 0u && r0->in_main_win && src_off >= s0.src_start && src_off < s0.src_end &&
                          s0.file_id < dbg->file_count && dbg->files[s0.file_id].line_file_idx != UINT32_MAX))
        {
            const uint32_t abs_blk = src_off >> 6;
            const uint32_t rel_blk = abs_blk - r0->base_blk;
            if (BUSTER_UNLIKELY(rel_blk >= r0->scanned_blks))
            {
                wf_dbg_nl_scan_main(eng, src_off + 1u);
            }
            const uint32_t win_end = r0->scanned_blks;
            const uint32_t win_lo = win_end > BUSTER_WF_DBG_NL_WIN_BLOCKS ? (win_end - BUSTER_WF_DBG_NL_WIN_BLOCKS) : 0u;
            if (BUSTER_LIKELY(rel_blk >= win_lo && rel_blk < win_end))
            {
                const uint32_t w = rel_blk & BUSTER_WF_DBG_NL_WIN_MASK;
                const uint64_t bm = _bzhi_u64(dbg->nl_win->mask[w], src_off & 63u);
                const int64_t adj = (int64_t)(dbg->nl_win->before[w] + (uint32_t)_mm_popcnt_u64(bm) + 1u) + (int64_t)s0.line_bias;
                lfile = dbg->files[s0.file_id].line_file_idx;
                line = adj > 0 ? (uint32_t)adj : 1u;
                ok = true;
            }
            else if (rel_blk < win_end && dbg->wk != NULL)
            {
                WfDbgWork* const wk = dbg->wk;
                if (rel_blk < wk->nl_cache_lo || rel_blk >= wk->nl_cache_hi)
                {
                    wf_dbg_nl_refill_cache_cold(dbg, eng->src_arena, r0, rel_blk);
                }
                if (rel_blk >= wk->nl_cache_lo && rel_blk < wk->nl_cache_hi)
                {
                    const uint32_t d = rel_blk - wk->nl_cache_lo;
                    const uint64_t bm = _bzhi_u64(wk->nl_cache_mask[d], src_off & 63u);
                    const int64_t adj = (int64_t)(wk->nl_cache_before[d] + (uint32_t)_mm_popcnt_u64(bm) + 1u) + (int64_t)s0.line_bias;
                    lfile = dbg->files[s0.file_id].line_file_idx;
                    line = adj > 0 ? (uint32_t)adj : 1u;
                    ok = true;
                }
            }
        }
        if (BUSTER_UNLIKELY(!ok))
        {
            uint32_t fid = 0u;
            uint32_t col = 0u;
            if (wf_dbg_resolve_pos_cold(eng, src_off, &fid, &line, &col))
            {
                lfile = wf_dbg_use_line_file_cold(dbg, fid);
                ok = true;
            }
        }
    }
    *out_lfile = lfile;
    *out_line = line;
    return ok;
}

// 16-wide 32-block cached AVX-512 line/column resolver with L2 nl_win + L1D nl_cache and exact multi-file/#line fallback.
static __attribute__((noinline)) void wf_dbg_resolve_rows_simd(WfEngine* eng, uint32_t rn)
{
    WfDbgState* const dbg = wf_dbg(eng);
    WfDbgWork* const wk = dbg->wk;
    if (rn != 0u && dbg->region_count != 0u && dbg->seg_count != 0u)
    {
        const WfDbgRegion* const reg0 = &dbg->regions[0];
        const WfDbgNlWin* const win = dbg->nl_win;
        const uint32_t* const row_pos = wk->row_pos_buf + 1u;
        uint32_t* const row_file = wk->row_file_buf + 1u;
        uint32_t* const row_line = wk->row_line_buf + 1u;
        uint32_t* const row_col = wk->row_col_buf + 1u;

        // Track an active main-region segment [seg_lo, seg_hi) for the 16-wide SIMD fast path.
        uint32_t seg_lo = 0u;
        uint32_t seg_hi = 0u;
        uint32_t seg_lfile = 0u;
        int32_t seg_bias = 0;
        for (uint32_t si = 0u; si < dbg->seg_count; si += 1u)
        {
            if (dbg->segs[si].region_idx == 0u && reg0->in_main_win)
            {
                seg_lo = dbg->segs[si].src_start;
                seg_hi = dbg->segs[si].src_end;
                seg_lfile = wf_dbg_use_line_file_cold(dbg, dbg->segs[si].file_id);
                seg_bias = dbg->segs[si].line_bias;
                break;
            }
        }
        if (reg0->in_main_win)
        {
            const uint32_t last_rp = row_pos[rn - 1u] & BUSTER_WF_DBG_POS_MASK;
            if (last_rp != BUSTER_WF_DBG_POS_NONE && last_rp >= reg0->src_start && last_rp < reg0->src_end)
            {
                wf_dbg_nl_scan_main(eng, last_rp + 1u);
            }
        }

        const __m512i one64 = _mm512_set1_epi64(1);
        const __m512i minus64 = _mm512_set1_epi64(-1);
        const __m512i one = wf_dbg_all32(1u);
        const __m512i v_pos_mask = wf_dbg_all32(BUSTER_WF_DBG_POS_MASK);
        const __m512i v_pos_none = wf_dbg_all32(BUSTER_WF_DBG_POS_NONE);
        const __m512i v_base_blk = wf_dbg_all32(reg0->base_blk);
        uint32_t win_end = reg0->scanned_blks;
        uint32_t win_lo = win_end > BUSTER_WF_DBG_NL_WIN_BLOCKS ? (win_end - BUSTER_WF_DBG_NL_WIN_BLOCKS) : 0u;
        uint32_t max_rel = win_end > 32u ? (win_end - 32u) : 0u;
        uint32_t cur_base = UINT32_MAX - 64u;
        __m512i m0 = _mm512_setzero_si512();
        __m512i m1 = m0;
        __m512i m2 = m0;
        __m512i m3 = m0;
        __m512i nb0 = m0;
        __m512i nb1 = m0;
        __m512i ls0 = m0;
        __m512i ls1 = m0;
        const bool no_col = dbg->no_column_info;

        for (uint32_t i = 0u; i < rn; i += 16u)
        {
            const __mmask16 active = wf_dbg_first_n(rn - i);
            const __m512i raw = _mm512_and_si512(_mm512_loadu_si512((const void*)(row_pos + i)), v_pos_mask);
            const __mmask16 is_none = _mm512_mask_cmpeq_epi32_mask(active, raw, v_pos_none);
            const __mmask16 real_active = (__mmask16)(active & ~is_none);
            const __mmask16 in_seg = _kand_mask16(
                _mm512_mask_cmpge_epu32_mask(real_active, raw, wf_dbg_all32(seg_lo)),
                _mm512_mask_cmplt_epu32_mask(real_active, raw, wf_dbg_all32(seg_hi)));
            if (BUSTER_LIKELY(in_seg == real_active && win_end != 0u))
            {
                const __m512i rblock = _mm512_sub_epi32(_mm512_srli_epi32(raw, 6), v_base_blk);
                __mmask16 left = real_active;
                while (left != 0)
                {
                    __m512i index = _mm512_sub_epi32(rblock, wf_dbg_all32(cur_base));
                    __mmask16 in = _mm512_mask_cmplt_epu32_mask(left, index, wf_dbg_all32(32u));
                    if (BUSTER_UNLIKELY(in != left))
                    {
                        const uint32_t lowest = (uint32_t)_mm_cvtsi128_si32(
                            _mm512_castsi512_si128(_mm512_maskz_compress_epi32(left, rblock)));
                        if (BUSTER_UNLIKELY(lowest >= win_end))
                        {
                            wf_dbg_nl_scan_main(eng, (reg0->base_blk + lowest + 1u) << 6);
                            win_end = reg0->scanned_blks;
                            win_lo = win_end > BUSTER_WF_DBG_NL_WIN_BLOCKS ? (win_end - BUSTER_WF_DBG_NL_WIN_BLOCKS) : 0u;
                            max_rel = win_end > 32u ? (win_end - 32u) : 0u;
                        }
                        if (BUSTER_LIKELY(lowest >= win_lo))
                        {
                            cur_base = lowest < win_lo + 4u ? win_lo : (lowest - 4u);
                            if (cur_base > max_rel)
                            {
                                cur_base = max_rel;
                            }
                            const uint32_t w = cur_base & BUSTER_WF_DBG_NL_WIN_MASK;
                            m0 = _mm512_loadu_si512((const void*)(win->mask + w));
                            m1 = _mm512_loadu_si512((const void*)(win->mask + w + 8u));
                            m2 = _mm512_loadu_si512((const void*)(win->mask + w + 16u));
                            m3 = _mm512_loadu_si512((const void*)(win->mask + w + 24u));
                            nb0 = _mm512_loadu_si512((const void*)(win->before + w));
                            nb1 = _mm512_loadu_si512((const void*)(win->before + w + 16u));
                            ls0 = _mm512_loadu_si512((const void*)(win->lstart + w));
                            ls1 = _mm512_loadu_si512((const void*)(win->lstart + w + 16u));
                        }
                        else
                        {
                            if (lowest < wk->nl_cache_lo || lowest >= wk->nl_cache_hi)
                            {
                                wf_dbg_nl_refill_cache_cold(dbg, eng->src_arena, reg0, lowest);
                            }
                            cur_base = lowest < wk->nl_cache_lo + 4u ? wk->nl_cache_lo : (lowest - 4u);
                            if (cur_base + 32u > wk->nl_cache_hi)
                            {
                                cur_base = wk->nl_cache_hi > 32u ? (wk->nl_cache_hi - 32u) : wk->nl_cache_lo;
                            }
                            const uint32_t off = cur_base - wk->nl_cache_lo;
                            m0 = _mm512_loadu_si512((const void*)(wk->nl_cache_mask + off));
                            m1 = _mm512_loadu_si512((const void*)(wk->nl_cache_mask + off + 8u));
                            m2 = _mm512_loadu_si512((const void*)(wk->nl_cache_mask + off + 16u));
                            m3 = _mm512_loadu_si512((const void*)(wk->nl_cache_mask + off + 24u));
                            nb0 = _mm512_loadu_si512((const void*)(wk->nl_cache_before + off));
                            nb1 = _mm512_loadu_si512((const void*)(wk->nl_cache_before + off + 16u));
                            ls0 = _mm512_loadu_si512((const void*)(wk->nl_cache_lstart + off));
                            ls1 = _mm512_loadu_si512((const void*)(wk->nl_cache_lstart + off + 16u));
                        }
                        index = _mm512_sub_epi32(rblock, wf_dbg_all32(cur_base));
                        in = _mm512_mask_cmplt_epu32_mask(left, index, wf_dbg_all32(32u));
                        if (BUSTER_UNLIKELY(in == 0))
                        {
                            break;
                        }
                    }
                    const uint32_t up = (uint32_t)_mm512_cmpge_epu32_mask(index, wf_dbg_all32(16u));
                    const __m512i i0 = _mm512_cvtepu32_epi64(_mm512_castsi512_si256(index));
                    const __m512i i1 = _mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(index, 1));
                    const __m512i lk0 = _mm512_mask_mov_epi64(_mm512_permutex2var_epi64(m0, i0, m1), (__mmask8)up, _mm512_permutex2var_epi64(m2, i0, m3));
                    const __m512i lk1 = _mm512_mask_mov_epi64(_mm512_permutex2var_epi64(m0, i1, m1), (__mmask8)(up >> 8), _mm512_permutex2var_epi64(m2, i1, m3));
                    const __m512i b0 = _mm512_and_si512(lk0, _mm512_add_epi64(_mm512_rolv_epi64(one64, _mm512_cvtepu32_epi64(_mm512_castsi512_si256(raw))), minus64));
                    const __m512i b1 = _mm512_and_si512(lk1, _mm512_add_epi64(_mm512_rolv_epi64(one64, _mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(raw, 1))), minus64));
                    const __m512i cnt = wf_dbg_narrow_u64_to_u32(_mm512_popcnt_epi64(b0), _mm512_popcnt_epi64(b1));
                    const __m512i za = wf_dbg_narrow_u64_to_u32(_mm512_lzcnt_epi64(b0), _mm512_lzcnt_epi64(b1));
                    const __m512i bend = _mm512_add_epi32(_mm512_or_si512(raw, wf_dbg_all32(63u)), one);
                    const __m512i st = _mm512_mask_sub_epi32(_mm512_permutex2var_epi32(ls0, index, ls1), _mm512_cmpneq_epi32_mask(za, wf_dbg_all32(64u)), bend, za);
                    const __m512i vln = _mm512_add_epi32(_mm512_add_epi32(_mm512_permutex2var_epi32(nb0, index, nb1), cnt), wf_dbg_all32((uint32_t)(1 + seg_bias)));
                    const __m512i vcl = no_col ? _mm512_setzero_si512() : _mm512_add_epi32(_mm512_sub_epi32(raw, st), one);
                    _mm512_mask_storeu_epi32((void*)(row_file + i), in, wf_dbg_all32(seg_lfile));
                    _mm512_mask_storeu_epi32((void*)(row_line + i), in, vln);
                    _mm512_mask_storeu_epi32((void*)(row_col + i), in, vcl);
                    left = (__mmask16)(left & ~in);
                }
                if (BUSTER_UNLIKELY(is_none != 0))
                {
                    _mm512_mask_storeu_epi32((void*)(row_line + i), is_none, _mm512_setzero_si512());
                    _mm512_mask_storeu_epi32((void*)(row_col + i), is_none, _mm512_setzero_si512());
                    for (uint32_t nm = (uint32_t)is_none; nm != 0u; nm &= nm - 1u)
                    {
                        const uint32_t idx = i + (uint32_t)__builtin_ctz(nm);
                        row_file[idx] = wk->row_file_buf[idx];
                    }
                }
            }
            else
            {
                const uint32_t lim = rn - i < 16u ? (rn - i) : 16u;
                for (uint32_t j = 0u; j < lim; j += 1u)
                {
                    const uint32_t idx = i + j;
                    const uint32_t rp = row_pos[idx] & BUSTER_WF_DBG_POS_MASK;
                    if (rp == BUSTER_WF_DBG_POS_NONE)
                    {
                        row_file[idx] = wk->row_file_buf[idx];
                        row_line[idx] = 0u;
                        row_col[idx] = 0u;
                    }
                    else
                    {
                        uint32_t fid = 0u;
                        uint32_t ln = 0u;
                        uint32_t cl = 0u;
                        const bool resolved = wf_dbg_resolve_pos_cold(eng, rp, &fid, &ln, &cl);
                        row_file[idx] = resolved ? wf_dbg_use_line_file_cold(dbg, fid) : wk->row_file_buf[idx];
                        row_line[idx] = resolved ? ln : 0u;
                        row_col[idx] = (resolved && !no_col) ? cl : 0u;
                    }
                }
                // Update fast main-region segment cache if the last lane entered a new main segment (e.g. #line).
                const uint32_t last_rp = row_pos[i + lim - 1u] & BUSTER_WF_DBG_POS_MASK;
                if (last_rp != BUSTER_WF_DBG_POS_NONE && reg0->in_main_win && last_rp >= reg0->src_start && last_rp < reg0->src_end)
                {
                    uint32_t lo = 0u;
                    uint32_t hi = dbg->seg_count;
                    while (lo + 1u < hi)
                    {
                        const uint32_t mid = lo + ((hi - lo) >> 1);
                        if (dbg->segs[mid].src_start <= last_rp)
                        {
                            lo = mid;
                        }
                        else
                        {
                            hi = mid;
                        }
                    }
                    if (dbg->segs[lo].region_idx == 0u && last_rp >= dbg->segs[lo].src_start && last_rp < dbg->segs[lo].src_end)
                    {
                        seg_lo = dbg->segs[lo].src_start;
                        seg_hi = dbg->segs[lo].src_end;
                        seg_lfile = wf_dbg_use_line_file_cold(dbg, dbg->segs[lo].file_id);
                        seg_bias = dbg->segs[lo].line_bias;
                    }
                }
            }
        }
    }
}

// Computes exact Clang 4-rule statement marks (BUSTER_WF_DBG_ROW_IS_STMT) and prologue_end/epilogue_begin flags.
static __attribute__((noinline)) void wf_dbg_mark_jump_targets(WfEngine* eng, uint32_t rn)
{
    WfDbgState* const dbg = wf_dbg(eng);
    WfDbgWork* const wk = dbg->wk;
    if (rn != 0u)
    {
        const uint32_t* const pos = wk->row_pos_buf + 1u;
        const uint32_t* const file = wk->row_file_buf + 1u;
        const uint32_t* const line = wk->row_line_buf + 1u;
        uint32_t* const flags = wk->row_flags_buf + 1u;
        const __m512i v_prolog_in = wf_dbg_all32(BUSTER_WF_DBG_POS_PROLOG_END);
        const __m512i v_epilog_in = wf_dbg_all32(BUSTER_WF_DBG_POS_EPILOG_BEG);
        const __m512i v_op_prolog = wf_dbg_all32(BUSTER_WF_DBG_ROW_PROLOG | BUSTER_WF_DBG_ROW_IS_STMT | (10u << 8));
        const __m512i v_op_epilog = wf_dbg_all32(BUSTER_WF_DBG_ROW_EPILOG | (11u << 8));
        const __m512i v_is_stmt = wf_dbg_all32(BUSTER_WF_DBG_ROW_IS_STMT);
        const __m512i zero = _mm512_setzero_si512();

        uint32_t lnz_f = wk->last_nz_file;
        uint32_t lnz_l = wk->last_nz_line;
        bool prev_was_zero = (wk->row_line_buf[0] == 0u && wk->total_rows != 0u);
        for (uint32_t i = 0u; i < rn; i += 16u)
        {
            const uint32_t rem = rn - i;
            const __mmask16 active = wf_dbg_first_n(rem);
            const __m512i vl = _mm512_loadu_si512((const void*)(line + i));
            const __mmask16 km_zero = _mm512_mask_cmpeq_epi32_mask(active, vl, zero);
            if (BUSTER_LIKELY(km_zero == 0 && !prev_was_zero))
            {
                const __m512i vp = _mm512_loadu_si512((const void*)(pos + i));
                const __m512i vlp = _mm512_loadu_si512((const void*)(line + i - 1));
                const __m512i vf_cur = _mm512_loadu_si512((const void*)(file + i));
                const __m512i vf_prev = _mm512_loadu_si512((const void*)(file + i - 1));
                const __mmask16 eq = (__mmask16)(_mm512_mask_cmpeq_epi32_mask(active, vl, vlp) &
                                                 _mm512_mask_cmpeq_epi32_mask(active, vf_cur, vf_prev));
                const __mmask16 is_p = _mm512_mask_test_epi32_mask(active, vp, v_prolog_in);
                const __mmask16 is_e = _mm512_mask_test_epi32_mask(active, vp, v_epilog_in);
                __m512i vfl = _mm512_maskz_mov_epi32((__mmask16)(active & ~eq), v_is_stmt);
                vfl = _mm512_mask_or_epi32(vfl, is_p, vfl, v_op_prolog);
                vfl = _mm512_mask_or_epi32(vfl, is_e, vfl, v_op_epilog);
                _mm512_mask_storeu_epi32((void*)(flags + i), active, vfl);
                ((uint16_t*)wk->cand_bits)[i >> 4] = (uint16_t)(eq & ~is_p);
                const uint32_t last_idx = i + (rem < 16u ? (rem - 1u) : 15u);
                lnz_f = file[last_idx];
                lnz_l = line[last_idx];
            }
            else
            {
                // Exact scalar fallback only for the rare 16-row chunk containing a line == 0 row (Rules 1, 2, 4).
                const uint32_t lim = rem < 16u ? rem : 16u;
                uint16_t cb = 0u;
                for (uint32_t j = 0u; j < lim; j += 1u)
                {
                    const uint32_t idx = i + j;
                    const uint32_t vp = pos[idx];
                    const uint32_t ln = line[idx];
                    const uint32_t fl = file[idx];
                    uint32_t f = 0u;
                    if ((vp & BUSTER_WF_DBG_POS_PROLOG_END) != 0u)
                    {
                        f |= BUSTER_WF_DBG_ROW_PROLOG | (10u << 8);
                        if (ln != 0u)
                        {
                            f |= BUSTER_WF_DBG_ROW_IS_STMT;
                        }
                    }
                    if ((vp & BUSTER_WF_DBG_POS_EPILOG_BEG) != 0u)
                    {
                        f |= BUSTER_WF_DBG_ROW_EPILOG | (11u << 8);
                    }
                    if (ln != 0u)
                    {
                        const bool first_row = (wk->total_rows == 0u && idx == 0u);
                        if (first_row || ln != lnz_l || fl != lnz_f)
                        {
                            f |= BUSTER_WF_DBG_ROW_IS_STMT;
                        }
                        else if (prev_was_zero && (vp & BUSTER_WF_DBG_POS_CONT) != 0u)
                        {
                            f |= BUSTER_WF_DBG_ROW_IS_STMT;
                        }
                        else if ((f & BUSTER_WF_DBG_ROW_IS_STMT) == 0u)
                        {
                            cb |= (uint16_t)(1u << j);
                        }
                        lnz_f = fl;
                        lnz_l = ln;
                        prev_was_zero = false;
                    }
                    else
                    {
                        prev_was_zero = true;
                    }
                    flags[idx] = f;
                }
                ((uint16_t*)wk->cand_bits)[i >> 4] = cb;
            }
        }
        if (wk->total_rows == 0u && line[0] != 0u)
        {
            flags[0] |= BUSTER_WF_DBG_ROW_IS_STMT;
            ((uint16_t*)wk->cand_bits)[0] &= (uint16_t)~1u;
        }
        wk->last_nz_file = lnz_f;
        wk->last_nz_line = lnz_l;

        // Rule 3: branch-free single-gather AVX-512 jump-target statement marking (zero backward walk!).
        const uint32_t jn = wk->jmp_n;
        if (jn != 0u)
        {
            const __m512i v_gen = wf_dbg_all32(wk->lbl_gen & 0xffffu);
            const __m512i v_row_mask = wf_dbg_all32(0xffffu);
            const __m512i v_lbl_mask = wf_dbg_all32(wk->max_labels - 1u);
            const __m512i v_rn = wf_dbg_all32(rn);
            uint32_t hits = 0u;
            for (uint32_t i = 0u; i < jn; i += 16u)
            {
                const __mmask16 active = wf_dbg_first_n(jn - i);
                const __m512i lbl = _mm512_and_si512(_mm512_loadu_si512((const void*)(wk->jmp_lbl + i)), v_lbl_mask);
                const __m512i packed = _mm512_mask_i32gather_epi32(zero, active, lbl, wk->lbl_row_gen, 4);
                const __mmask16 live = _mm512_mask_cmpeq_epi32_mask(active, _mm512_srli_epi32(packed, 16), v_gen);
                const __m512i row = _mm512_and_si512(packed, v_row_mask);
                const __mmask16 valid = _mm512_mask_cmplt_epu32_mask(live, row, v_rn);
                const __m512i widx = _mm512_srli_epi32(row, 5);
                const __m512i word = _mm512_mask_i32gather_epi32(zero, valid, widx, (const uint32_t*)wk->cand_bits, 4);
                const __m512i bit = _mm512_sllv_epi32(wf_dbg_all32(1u), _mm512_and_si512(row, wf_dbg_all32(31u)));
                const __mmask16 hit = _mm512_mask_test_epi32_mask(valid, word, bit);
                if (BUSTER_LIKELY(hits + 16u <= 2048u))
                {
                    _mm512_storeu_si512((void*)(wk->reached + hits), _mm512_maskz_compress_epi32(hit, row));
                    _mm512_storeu_si512((void*)(wk->reached_from + hits),
                                        _mm512_maskz_compress_epi32(hit, _mm512_loadu_si512((const void*)(wk->jmp_pos + i))));
                    hits += (uint32_t)_mm_popcnt_u32((uint32_t)hit);
                }
            }
            for (uint32_t j = 0u; j < hits; j += 1u)
            {
                const uint32_t from_pos = wk->reached_from[j] & BUSTER_WF_DBG_POS_MASK;
                const uint32_t row = wk->reached[j];
                if (BUSTER_UNLIKELY(from_pos == BUSTER_WF_DBG_POS_NONE))
                {
                    flags[row] |= BUSTER_WF_DBG_ROW_IS_STMT;
                }
                else
                {
                    uint32_t lf = 0u;
                    uint32_t fln = 0u;
                    const bool ok = wf_dbg_resolve_lfile_line_fast(eng, from_pos, &lf, &fln);
                    flags[row] |= (!ok || fln != line[row] || lf != file[row]) ? BUSTER_WF_DBG_ROW_IS_STMT : 0u;
                }
            }
        }
    }
}

BUSTER_WF_COLD
static uint8_t* wf_dbg_pack_alone_cold(
    uint8_t* w, const uint32_t* row_off, const uint32_t* file, const uint32_t* line, const uint32_t* col,
    const uint32_t* flags, uint64_t row, uint32_t marked)
{
    const int32_t lb = (int32_t)BUSTER_WF_DBG_LINE_BASE;
    const uint32_t lr = BUSTER_WF_DBG_LINE_RANGE;
    const uint32_t cur_file = file[row];
    const uint32_t prev_file = file[(int64_t)row - 1];
    const int32_t ls = (int32_t)(line[row] - line[(int64_t)row - 1]);
    const uint32_t as = row_off[row] - row_off[(int64_t)row - 1];
    const uint32_t want_mark = (flags[row] & BUSTER_WF_DBG_ROW_IS_STMT) != 0u ? 1u : 0u;
    const bool near = (uint32_t)(ls - lb) < lr;
    if (cur_file != prev_file)
    {
        *w++ = 4u; // DW_LNS_set_file
        w = wf_dbg_put_uleb(w, cur_file);
    }
    if (want_mark != marked)
    {
        *w++ = 6u; // DW_LNS_negate_stmt
    }
    if ((flags[row] & BUSTER_WF_DBG_ROW_PROLOG) != 0u)
    {
        *w++ = 10u; // DW_LNS_set_prologue_end
    }
    if ((flags[row] & BUSTER_WF_DBG_ROW_EPILOG) != 0u)
    {
        *w++ = 11u; // DW_LNS_set_epilogue_begin
    }
    if (col[row] != col[(int64_t)row - 1])
    {
        *w++ = 5u; // DW_LNS_set_column
        w = wf_dbg_put_uleb(w, col[row]);
    }
    if (!near)
    {
        *w++ = 3u; // DW_LNS_advance_line
        w = wf_dbg_put_sleb(w, ls);
    }
    const uint32_t sp = (near ? (uint32_t)(ls - lb) : (uint32_t)(-lb)) + 13u;
    if (as > (255u - sp) / lr)
    {
        *w++ = 2u; // DW_LNS_advance_pc
        w = wf_dbg_put_uleb(w, as);
        *w++ = (uint8_t)sp;
    }
    else
    {
        *w++ = (uint8_t)(sp + lr * as);
    }
    return w;
}

// 16-wide AVX-512 DWARF 5 line program packer (line_base = -3, line_range = 14, opcode_base = 13).
static __attribute__((noinline)) void wf_dbg_pack_lines(WfEngine* eng, uint32_t rn)
{
    WfDbgState* const dbg = wf_dbg(eng);
    WfDbgWork* const wk = dbg->wk;
    if (rn != 0u)
    {
        // Worst case per row in cold path is ~28 bytes; reserve generous room so the vector loop never checks bounds.
        if (BUSTER_LIKELY(wf_dbg_ensure_line_prog(dbg, rn * 28u + 256u)))
        {
            const uint32_t* const row_off = wk->row_off_buf + 1u;
            const uint32_t* const file = wk->row_file_buf + 1u;
            const uint32_t* const line = wk->row_line_buf + 1u;
            const uint32_t* const col = wk->row_col_buf + 1u;
            const uint32_t* const flags = wk->row_flags_buf + 1u;
            const int32_t lb = (int32_t)BUSTER_WF_DBG_LINE_BASE;
            const uint32_t lr = BUSTER_WF_DBG_LINE_RANGE;
            const __m512i pairs0 = _mm512_setr_epi32(0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
            const __m512i pairs1 = _mm512_setr_epi32(8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31);
            const uint32_t const_add_sub = ((255u - 13u) / lr) * lr;
            const __m512i v_is_stmt = wf_dbg_all32(BUSTER_WF_DBG_ROW_IS_STMT);
            const __m512i v_op_mask = wf_dbg_all32(BUSTER_WF_DBG_ROW_OPCODE_MASK);
            const __m512i v_both_pe = wf_dbg_all32(BUSTER_WF_DBG_ROW_PROLOG | BUSTER_WF_DBG_ROW_EPILOG);
            uint8_t* w = dbg->sec_line_prog + dbg->sec_line_prog_used;
            uint32_t marked = wk->last_marked;
            uint64_t i = 0u;
            while (i < rn)
            {
                const uint32_t left = (uint32_t)(rn - i);
                const __m512i vcol = _mm512_loadu_si512((const void*)(col + i));
                const __m512i vflag = _mm512_loadu_si512((const void*)(flags + i));
                const __m512i astep = _mm512_sub_epi32(_mm512_loadu_si512((const void*)(row_off + i)),
                                                       _mm512_loadu_si512((const void*)(row_off + i - 1)));
                const __m512i lstep = _mm512_sub_epi32(_mm512_loadu_si512((const void*)(line + i)),
                                                       _mm512_loadu_si512((const void*)(line + i - 1)));
                const __mmask16 new_file = _mm512_cmpneq_epi32_mask(_mm512_loadu_si512((const void*)(file + i)),
                                                                    _mm512_loadu_si512((const void*)(file + i - 1)));
                const __mmask16 dual_pe = _mm512_cmpeq_epi32_mask(_mm512_and_si512(vflag, v_both_pe), v_both_pe);
                const uint32_t marks = (uint32_t)_mm512_test_epi32_mask(vflag, v_is_stmt);
                const uint32_t toggles = (marks ^ ((marks << 1) | marked)) & 0xffffu;
                const __mmask16 new_col = _mm512_cmpneq_epi32_mask(vcol, _mm512_loadu_si512((const void*)(col + i - 1)));
                const __mmask16 far_line = _mm512_cmpge_epu32_mask(_mm512_add_epi32(lstep, wf_dbg_all32((uint32_t)(-lb))), wf_dbg_all32(lr));
                const __m512i sp_base = _mm512_mask_mov_epi32(_mm512_add_epi32(lstep, wf_dbg_all32((uint32_t)(-lb) + 13u)),
                                                              far_line, wf_dbg_all32((uint32_t)(-lb) + 13u));
                __m512i sp = _mm512_add_epi32(sp_base, _mm512_mullo_epi32(astep, wf_dbg_all32(lr)));
                const __mmask16 far_addr = _mm512_cmpgt_epu32_mask(sp, wf_dbg_all32(255u));
                sp = _mm512_mask_sub_epi32(sp, far_addr, sp, wf_dbg_all32(const_add_sub));
                const __mmask16 still_far = _mm512_cmpgt_epu32_mask(sp, wf_dbg_all32(255u));
                const __mmask16 astep_gt127 = _mm512_cmpgt_epu32_mask(astep, wf_dbg_all32(127u));
                const __mmask16 med_addr = (__mmask16)(still_far & ~far_line & ~astep_gt127);
                sp = _mm512_mask_mov_epi32(sp, med_addr, sp_base);
                const __mmask16 both_far = (__mmask16)(far_line & far_addr);
                const uint32_t alone = (uint32_t)((still_far & ~med_addr) | astep_gt127 |
                                                  _mm512_cmpgt_epu32_mask(vcol, wf_dbg_all32(127u)) |
                                                  _mm512_mask_cmpgt_epu32_mask(far_line, astep, wf_dbg_all32(34u)) |
                                                  _mm512_mask_cmpgt_epu32_mask(far_line, _mm512_add_epi32(lstep, wf_dbg_all32(8192u)),
                                                                               wf_dbg_all32(16383u)) |
                                                  (both_far & toggles) | new_file | dual_pe);
                uint32_t take = (uint32_t)__builtin_ctz(alone | 0x10000u);
                if (take > left)
                {
                    take = left;
                }
                const __mmask16 taken = wf_dbg_first_n(take);
                const __m512i vop = _mm512_and_si512(vflag, v_op_mask);
                const __m512i lo = _mm512_ternarylogic_epi32(
                    vop, _mm512_slli_epi32(vcol, 24),
                    _mm512_mask_mov_epi32(wf_dbg_all32(0x00050006u), both_far, wf_dbg_all32(0x00050008u)), 0xfe);
                __m512i keep = _mm512_maskz_set1_epi32(taken, 0x80);
                keep = _mm512_mask_or_epi32(keep, (__mmask16)(toggles | both_far), keep, wf_dbg_all32(0x01u));
                keep = _mm512_mask_or_epi32(keep, _mm512_test_epi32_mask(vop, v_op_mask), keep, wf_dbg_all32(0x02u));
                keep = _mm512_mask_or_epi32(keep, new_col, keep, wf_dbg_all32(0x0cu));
                keep = _mm512_mask_or_epi32(keep, (__mmask16)(far_addr & ~far_line & ~med_addr), keep, wf_dbg_all32(0x10u));
                const __mmask16 sleb1 = _mm512_mask_cmple_epu32_mask(far_line, _mm512_add_epi32(lstep, wf_dbg_all32(64u)), wf_dbg_all32(127u));
                const __mmask16 sleb2 = (__mmask16)(far_line & ~sleb1);
                const __m512i two_b = _mm512_ternarylogic_epi32(
                    _mm512_and_si512(_mm512_slli_epi32(lstep, 8), wf_dbg_all32(0x7f00u)),
                    _mm512_slli_epi32(lstep, 9), wf_dbg_all32(0x7f0000u), 0xf8);
                const __m512i one_b = _mm512_or_si512(_mm512_and_si512(_mm512_slli_epi32(lstep, 8), wf_dbg_all32(0x7f00u)), wf_dbg_all32(0x03u));
                const __m512i pc_b = _mm512_or_si512(_mm512_slli_epi32(astep, 8), wf_dbg_all32(0x02u));
                __m512i adv = _mm512_mask_or_epi32(wf_dbg_all32(8u), sleb2, two_b, wf_dbg_all32(0x8003u));
                adv = _mm512_mask_mov_epi32(adv, sleb1, one_b);
                adv = _mm512_mask_mov_epi32(adv, med_addr, pc_b);
                const __m512i hi = _mm512_or_si512(adv, _mm512_slli_epi32(sp, 24));
                keep = _mm512_mask_or_epi32(keep, (__mmask16)(sleb1 | med_addr), keep, wf_dbg_all32(0x30u));
                keep = _mm512_mask_or_epi32(keep, sleb2, keep, wf_dbg_all32(0x70u));
                const __m128i bytes = _mm512_maskz_cvtepi32_epi8(taken, keep);
                const uint64_t k0 = (uint64_t)_mm_cvtsi128_si64(bytes);
                const uint64_t k1 = (uint64_t)_mm_extract_epi64(bytes, 1);
                _mm512_storeu_si512((void*)w, _mm512_maskz_compress_epi8((__mmask64)k0, _mm512_permutex2var_epi32(lo, pairs0, hi)));
                w += (uint32_t)_mm_popcnt_u64(k0);
                _mm512_storeu_si512((void*)w, _mm512_maskz_compress_epi8((__mmask64)k1, _mm512_permutex2var_epi32(lo, pairs1, hi)));
                w += (uint32_t)_mm_popcnt_u64(k1);
                marked = (((marks << 1) | marked) >> take) & 1u;
                i += take;
                if (BUSTER_UNLIKELY(take < left && ((alone >> take) & 1u) != 0u))
                {
                    w = wf_dbg_pack_alone_cold(w, row_off, file, line, col, flags, i, marked);
                    marked = (flags[i] & BUSTER_WF_DBG_ROW_IS_STMT) != 0u ? 1u : 0u;
                    i += 1u;
                }
            }
            dbg->sec_line_prog_used = (uint32_t)(w - dbg->sec_line_prog);
            wk->last_marked = marked;
        }
    }
}

static __attribute__((noinline)) void wf_dbg_flush_rows_to_prog(WfEngine* eng)
{
    WfDbgState* const dbg = wf_dbg(eng);
    WfDbgWork* const wk = dbg != NULL ? dbg->wk : NULL;
    if (wk != NULL && wk->row_n != 0u)
    {
        const uint32_t rn = wk->row_n;
        wf_dbg_resolve_rows_simd(eng, rn);
        wf_dbg_mark_jump_targets(eng, rn);
        wf_dbg_pack_lines(eng, rn);
        wk->row_off_buf[0] = wk->row_off_buf[rn];
        wk->row_pos_buf[0] = wk->row_pos_buf[rn];
        wk->row_file_buf[0] = wk->row_file_buf[rn];
        wk->row_line_buf[0] = wk->row_line_buf[rn];
        wk->row_col_buf[0] = wk->row_col_buf[rn];
        wk->row_flags_buf[0] = wk->row_flags_buf[rn];
        wk->total_rows += rn;
        wk->row_n = 0u;
        wk->jmp_n = 0u;
        wk->lbl_gen = (wk->lbl_gen + 1u) & 0xffffu;
        if (wk->lbl_gen == 0u)
        {
            wk->lbl_gen = 1u;
            memset(wk->lbl_row_gen, 0, (size_t)(wk->max_labels + 16u) * sizeof(uint32_t));
        }
    }
    else if (wk != NULL)
    {
        wk->jmp_n = 0u;
    }
}

static inline __attribute__((always_inline)) WfDbgWork* wf_dbg_get_wk(WfEngine* eng)
{
    WfDbgState* const dbg = wf_dbg(eng);
    return dbg != NULL ? dbg->wk : NULL;
}

static inline __attribute__((always_inline)) void wf_dbg_note_batch_wk(
    WfDbgWork* wk, uint32_t b, __m128i len_b16, uint16_t km_lbl, uint16_t km_br)
{
    if (BUSTER_LIKELY(wk != NULL))
    {
        _mm_store_si128((__m128i*)(void*)(wk->batch_len + b), len_b16);
        wk->batch_lbl[b >> 4] = km_lbl;
        wk->batch_br[b >> 4] = km_br;
    }
}

// Post-flush 16-wide AVX-512 + BMI2 debug recorder: runs once per wf_encode_flush with all 32 ZMMs free,
// keeping wf_encode_flush (.text.wf_hot_enc) spill-free while mops/mop_pos/batch_len stay hot in L1D.
static __attribute__((noinline)) void wf_dbg_record_flush(WfEngine* eng, uint32_t total, uint32_t text_pos, uint32_t lea_rip_op)
{
    WfDbgState* const dbg = wf_dbg(eng);
    WfDbgWork* const wk = dbg != NULL ? dbg->wk : NULL;
    if (BUSTER_LIKELY(wk != NULL))
    {
        const uint64_t* const mops = eng->mops;
        const uint32_t* const mop_pos_base = eng->mop_pos;
        const uint32_t dummy_lbl = wk->max_labels;
        uint32_t* const lrg = wk->lbl_row_gen;
        const __m512i zero512 = _mm512_setzero_si512();
        const __m512i v_pos_cont = wf_dbg_all32(BUSTER_WF_DBG_POS_CONT);
        const __m512i v_pos_mask = wf_dbg_all32(BUSTER_WF_DBG_POS_MASK);
        const __m512i v_pos_frc = wf_dbg_all32(BUSTER_WF_DBG_POS_FORCE_ROW);
        const __m512i v_dummy_lbl = wf_dbg_all32(dummy_lbl);
        const __m512i v_op63 = wf_dbg_all32(0x3fu);
        const __m512i v_lea_rip = wf_dbg_all32(lea_rip_op);
        const __m512i v_row_mask = wf_dbg_all32(0xffffu);
        const __m512i v_dlo_idx = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
        const __m512i v_dhi_idx = _mm512_setr_epi32(1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31);
        const __m128i zero128 = _mm_setzero_si128();

        for (uint32_t b = 0u; b < total; b += 16u)
        {
            if (BUSTER_UNLIKELY(wk->row_n + 32u >= BUSTER_WF_DBG_TILE_ROW_CAP || wk->jmp_n + 16u >= BUSTER_WF_DBG_TILE_JMP_CAP))
            {
                wf_dbg_flush_rows_to_prog(eng);
            }
            const uint32_t bi = b >> 4;
            const __m128i len_b16 = _mm_load_si128((const __m128i*)(const void*)(wk->batch_len + b));
            const __m128i ps1 = _mm_add_epi8(len_b16, _mm_slli_si128(len_b16, 1));
            const __m128i ps2 = _mm_add_epi8(ps1, _mm_slli_si128(ps1, 2));
            const __m128i ps3 = _mm_add_epi8(ps2, _mm_slli_si128(ps2, 4));
            const __m128i inc_b16 = _mm_add_epi8(ps3, _mm_slli_si128(ps3, 8));
            const __m128i exc_b16 = _mm_slli_si128(inc_b16, 1);
            const __m512i v_off = _mm512_add_epi32(_mm512_set1_epi32((int)text_pos), _mm512_cvtepu8_epi32(exc_b16));
            text_pos += (uint32_t)(uint8_t)_mm_extract_epi8(inc_b16, 15);

            // Load 16 L1D-hot mops and deinterleave low words (opcodes) and high words (label IDs).
            const __m512i m_lo = _mm512_load_si512((const void*)(mops + b));
            const __m512i m_hi = _mm512_load_si512((const void*)(mops + b + 8u));
            const __m512i v_lo = _mm512_permutex2var_epi32(m_lo, v_dlo_idx, m_hi);
            const __m512i v_imm = _mm512_permutex2var_epi32(m_lo, v_dhi_idx, m_hi);
            const __m512i v_pos = _mm512_load_si512((const void*)(mop_pos_base + b));

            // 1. Branch-free AVX-512 0..16 jump capture (zero scalar loop, zero mispredicts).
            const uint32_t jn = wk->jmp_n;
            const __mmask16 km_jmp = _mm512_mask_cmpneq_epi32_mask(
                (__mmask16)wk->batch_br[bi], _mm512_and_si512(v_lo, v_op63), v_lea_rip);
            _mm512_storeu_si512((void*)(wk->jmp_pos + jn), _mm512_maskz_compress_epi32(km_jmp, v_pos));
            _mm512_storeu_si512((void*)(wk->jmp_lbl + jn), _mm512_maskz_compress_epi32(km_jmp, v_imm));
            wk->jmp_n = jn + (uint32_t)_mm_popcnt_u32((uint32_t)km_jmp);

            // 2. Identify real instructions and compute km_after_lbl via 4-op carry + PEXT.
            const __mmask16 km_nonzero = (__mmask16)(~_mm_cmpeq_epi8_mask(len_b16, zero128));
            const __mmask16 km_cont = _mm512_test_epi32_mask(v_pos, v_pos_cont);
            const __mmask16 km_insn = (__mmask16)(km_nonzero & ~km_cont);
            const uint32_t m_ins = (uint32_t)km_insn;
            const uint32_t n_ins = (uint32_t)_mm_popcnt_u32(m_ins);
            const uint32_t valid_ins_mask = (1u << n_ins) - 1u;
            const uint32_t m_lbl = (uint32_t)wk->batch_lbl[bi];
            const uint32_t pn = wk->pend_lbl_n;
            const uint32_t cin = pn != 0u ? 1u : 0u;
            const uint32_t after_uncomp = (m_lbl + (~m_ins & 0xffffu) + cin) & m_ins;
            const __mmask16 km_after_lbl = (__mmask16)_pext_u32(after_uncomp, m_ins);

            // 3. Branch-free row emission (bit 31 POS_CONT reused to tag AFTER_LBL in row_pos_buf).
            const __m512i c_pos = _mm512_maskz_compress_epi32(km_insn, v_pos);
            const __m512i c_raw = _mm512_and_si512(c_pos, v_pos_mask);
            const __m512i c_prev = _mm512_alignr_epi32(c_raw, wf_dbg_all32(wk->prev_raw_pos), 15);
            const __mmask16 km_chg = _mm512_cmpneq_epi32_mask(c_raw, c_prev);
            const __mmask16 km_frc = _mm512_test_epi32_mask(c_pos, v_pos_frc);
            const __mmask16 km_emit = (__mmask16)((km_chg | km_frc | km_after_lbl) & valid_ins_mask);
            const uint32_t emit_uncomp = _pdep_u32((uint32_t)km_emit, m_ins);
            const uint32_t rn = wk->row_n;
            const __m512i c_pos_tag = _mm512_mask_or_epi32(c_pos, km_after_lbl, c_pos, v_pos_cont);
            _mm512_storeu_si512((void*)(wk->row_off_buf + 1u + rn), _mm512_maskz_compress_epi32((__mmask16)emit_uncomp, v_off));
            _mm512_storeu_si512((void*)(wk->row_pos_buf + 1u + rn), _mm512_maskz_compress_epi32(km_emit, c_pos_tag));
            wk->row_n = rn + (uint32_t)_mm_popcnt_u32((uint32_t)km_emit);
            const uint32_t hi_ins_bit = 31u - (uint32_t)_lzcnt_u32(m_ins | 1u);
            const uint32_t hi_ins_pos = mop_pos_base[b + hi_ins_bit] & BUSTER_WF_DBG_POS_MASK;
            wk->prev_raw_pos = m_ins != 0u ? hi_ins_pos : wk->prev_raw_pos;

            // 4a. Branch-free 0/1/2 pending-label flush (hoisted loads -> cmov; >2 rare loop <0.3%).
            const uint32_t gen_hi = (wk->lbl_gen & 0xffffu) << 16;
            const bool flush_p = (pn != 0u) && (n_ins != 0u);
            const uint32_t packed0 = gen_hi | (rn & 0xffffu);
            const uint32_t pend0 = wk->pend_lbls[0];
            const uint32_t pend1 = wk->pend_lbls[1];
            const uint32_t pl0 = flush_p ? pend0 : dummy_lbl;
            const uint32_t pl1 = (flush_p && pn > 1u) ? pend1 : dummy_lbl;
            lrg[pl0] = packed0;
            lrg[pl1] = packed0;
            if (BUSTER_UNLIKELY(pn > 2u && n_ins != 0u))
            {
                for (uint32_t li = 2u; li < pn; li += 1u)
                {
                    lrg[wk->pend_lbls[li]] = packed0;
                }
            }
            uint32_t pcur = flush_p ? 0u : pn;

            // 4b. Branch-free AVX-512 0..6 label mapping via VPCOMPRESSD + dummy trash slot.
            const uint32_t before_last_ins = (1u << hi_ins_bit) - 1u;
            const uint32_t ml0 = m_lbl & before_last_ins;
            const __m512i v_e1 = _mm512_maskz_set1_epi32((__mmask16)emit_uncomp, 1);
            __m512i v_ps = _mm512_add_epi32(v_e1, _mm512_alignr_epi32(v_e1, zero512, 15));
            v_ps = _mm512_add_epi32(v_ps, _mm512_alignr_epi32(v_ps, zero512, 14));
            v_ps = _mm512_add_epi32(v_ps, _mm512_alignr_epi32(v_ps, zero512, 12));
            v_ps = _mm512_add_epi32(v_ps, _mm512_alignr_epi32(v_ps, zero512, 8));
            const __m512i v_rval = _mm512_or_si512(
                wf_dbg_all32(gen_hi),
                _mm512_and_si512(_mm512_add_epi32(wf_dbg_all32(rn), _mm512_alignr_epi32(v_ps, zero512, 15)), v_row_mask));
            const __mmask16 km_ml = _mm512_mask_cmplt_epu32_mask((__mmask16)ml0, v_imm, v_dummy_lbl);
            const __m512i c_lid = _mm512_mask_compress_epi32(v_dummy_lbl, km_ml, v_imm);
            const __m512i c_rval = _mm512_maskz_compress_epi32(km_ml, v_rval);
            const __m128i lid_x0 = _mm512_castsi512_si128(c_lid);
            const __m128i rv_x0 = _mm512_castsi512_si128(c_rval);
            const uint64_t lid01 = (uint64_t)_mm_cvtsi128_si64(lid_x0);
            const uint64_t rv01 = (uint64_t)_mm_cvtsi128_si64(rv_x0);
            const uint64_t lid23 = (uint64_t)_mm_extract_epi64(lid_x0, 1);
            const uint64_t rv23 = (uint64_t)_mm_extract_epi64(rv_x0, 1);
            const __m128i lid_x1 = _mm256_extracti128_si256(_mm512_castsi512_si256(c_lid), 1);
            const __m128i rv_x1 = _mm256_extracti128_si256(_mm512_castsi512_si256(c_rval), 1);
            const uint64_t lid45 = (uint64_t)_mm_cvtsi128_si64(lid_x1);
            const uint64_t rv45 = (uint64_t)_mm_cvtsi128_si64(rv_x1);
            lrg[(uint32_t)lid01] = (uint32_t)rv01;
            lrg[(uint32_t)(lid01 >> 32)] = (uint32_t)(rv01 >> 32);
            lrg[(uint32_t)lid23] = (uint32_t)rv23;
            lrg[(uint32_t)(lid23 >> 32)] = (uint32_t)(rv23 >> 32);
            lrg[(uint32_t)lid45] = (uint32_t)rv45;
            lrg[(uint32_t)(lid45 >> 32)] = (uint32_t)(rv45 >> 32);
            const uint32_t n_ml = (uint32_t)_mm_popcnt_u32((uint32_t)km_ml);
            if (BUSTER_UNLIKELY(n_ml > 6u))
            {
                uint32_t lids[16] __attribute__((aligned(64)));
                uint32_t rvs[16] __attribute__((aligned(64)));
                _mm512_store_si512((void*)lids, c_lid);
                _mm512_store_si512((void*)rvs, c_rval);
                for (uint32_t li = 6u; li < n_ml; li += 1u)
                {
                    lrg[lids[li]] = rvs[li];
                }
            }

            // 4c. Branch-free AVX-512 0..16 tail pending-label capture.
            const uint32_t m_lbl_tail = m_lbl & ~before_last_ins;
            const __mmask16 km_tail = _mm512_mask_cmplt_epu32_mask((__mmask16)m_lbl_tail, v_imm, v_dummy_lbl);
            const uint32_t n_tail = (uint32_t)_mm_popcnt_u32((uint32_t)km_tail);
            if (BUSTER_LIKELY(pcur + n_tail <= BUSTER_WF_DBG_MAX_PEND_LBLS))
            {
                _mm512_storeu_si512((void*)(wk->pend_lbls + pcur), _mm512_maskz_compress_epi32(km_tail, v_imm));
                pcur += n_tail;
            }
            wk->pend_lbl_n = pcur;
        }
    }
}

BUSTER_WF_COLD
static void wf_dbg_record_fn_cold(
    WfEngine* eng, const char* name, uint32_t name_len, uint32_t decl_pos,
    uint32_t start_lbl, uint32_t end_lbl, bool is_external)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL)
    {
        bool ok = true;
        if (BUSTER_UNLIKELY(dbg->fn_count >= dbg->fn_cap))
        {
            void* p = dbg->fns;
            ok = wf_dbg_grow_buf_cold(dbg, 0u, &p, &dbg->fn_cap, (uint32_t)sizeof(WfDbgFnRec), dbg->fn_count, dbg->fn_count + 1u);
            dbg->fns = (WfDbgFnRec*)p;
        }
        if (ok)
        {
            const uint32_t nlen = name_len <= UINT16_MAX ? name_len : (uint32_t)UINT16_MAX;
            const uint32_t noff = nlen != 0u ? wf_dbg_pool_copy_cold(dbg, name, nlen) : 0u;
            const uint32_t stored_len = (nlen == 0u || (noff + nlen <= dbg->path_pool_used)) ? nlen : 0u;
            uint32_t lfile = 0u;
            uint32_t dline = 1u;
            const uint32_t dpos = decl_pos & BUSTER_WF_DBG_POS_MASK;
            if (dpos != BUSTER_WF_DBG_POS_NONE)
            {
                (void)wf_dbg_resolve_lfile_line_fast(eng, dpos, &lfile, &dline);
            }
            dbg->fns[dbg->fn_count++] = (WfDbgFnRec){
                .name_off = noff,
                .decl_lfile = lfile,
                .decl_line = dline,
                .start_val = start_lbl,
                .end_val = end_lbl,
                .name_len = (uint16_t)stored_len,
                .is_external = is_external ? 1u : 0u,
                .resolved = 0u,
            };
        }
    }
}

// Called from wf_flush_and_patch_tile before label_count is reset.
static __attribute__((noinline)) void wf_dbg_flush_tile(WfEngine* eng, const uint32_t* label_off)
{
    WfDbgState* const dbg = wf_dbg(eng);
    WfDbgWork* const wk = dbg != NULL ? dbg->wk : NULL;
    if (wk != NULL)
    {
        for (uint32_t i = dbg->fn_pending_start; i < dbg->fn_count; i += 1u)
        {
            WfDbgFnRec* const f = &dbg->fns[i];
            if (f->resolved == 0u)
            {
                f->start_val = label_off[f->start_val];
                f->end_val = label_off[f->end_val];
                f->resolved = 1u;
            }
        }
        dbg->fn_pending_start = dbg->fn_count;
        wf_dbg_flush_rows_to_prog(eng);
        wk->pend_lbl_n = 0u;
    }
}

// Dead-code and dead-function mark/rewind hooks.
BUSTER_WF_COLD
static void wf_dbg_obj_mark_fill(const WfEngine* eng, WfObjMark* m)
{
    const WfDbgState* const dbg = wf_dbg_const(eng);
    if (dbg != NULL && dbg->wk != NULL)
    {
        const WfDbgWork* const wk = dbg->wk;
        m->dbg_fn_count = dbg->fn_count;
        m->dbg_fn_pending_start = dbg->fn_pending_start;
        m->dbg_line_prog_used = dbg->sec_line_prog_used;
        m->dbg_last_marked = wk->last_marked;
        m->dbg_last_row_off = wk->row_off_buf[0];
        m->dbg_last_row_pos = wk->row_pos_buf[0];
        m->dbg_last_row_file = wk->row_file_buf[0];
        m->dbg_last_row_line = wk->row_line_buf[0];
        m->dbg_last_row_col = wk->row_col_buf[0];
        m->dbg_last_row_flags = wk->row_flags_buf[0];
        m->dbg_last_nz_file = wk->last_nz_file;
        m->dbg_last_nz_line = wk->last_nz_line;
        m->dbg_prev_raw_pos = wk->prev_raw_pos;
        m->dbg_total_rows = wk->total_rows;
    }
}

BUSTER_WF_COLD
static void wf_dbg_obj_rewind_apply(WfEngine* eng, const WfObjMark* m)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL && dbg->wk != NULL)
    {
        WfDbgWork* const wk = dbg->wk;
        dbg->fn_count = m->dbg_fn_count;
        dbg->fn_pending_start = m->dbg_fn_pending_start;
        dbg->sec_line_prog_used = m->dbg_line_prog_used;
        wk->last_marked = m->dbg_last_marked;
        wk->row_off_buf[0] = m->dbg_last_row_off;
        wk->row_pos_buf[0] = m->dbg_last_row_pos;
        wk->row_file_buf[0] = m->dbg_last_row_file;
        wk->row_line_buf[0] = m->dbg_last_row_line;
        wk->row_col_buf[0] = m->dbg_last_row_col;
        wk->row_flags_buf[0] = m->dbg_last_row_flags;
        wk->last_nz_file = m->dbg_last_nz_file;
        wk->last_nz_line = m->dbg_last_nz_line;
        wk->prev_raw_pos = m->dbg_prev_raw_pos;
        wk->total_rows = m->dbg_total_rows;
    }
}

BUSTER_WF_COLD
static void wf_dbg_dead_begin_fill(const WfEngine* eng, WfDeadMark* d)
{
    const WfDbgState* const dbg = wf_dbg_const(eng);
    if (dbg != NULL && dbg->wk != NULL)
    {
        const WfDbgWork* const wk = dbg->wk;
        d->dbg_row_n = wk->row_n;
        d->dbg_jmp_n = wk->jmp_n;
        d->dbg_pend_prolog_mop = wk->pend_prolog_mop;
        d->dbg_prev_raw_pos = wk->prev_raw_pos;
        d->dbg_pend_lbl_n = wk->pend_lbl_n;
        d->dbg_cur_pos = eng->cur_pos;
    }
}

BUSTER_WF_COLD
static void wf_dbg_dead_end_rewind(WfEngine* eng, const WfDeadMark* d, bool same_flush, uint32_t text_cut)
{
    WfDbgState* const dbg = wf_dbg(eng);
    if (dbg != NULL && dbg->wk != NULL)
    {
        WfDbgWork* const wk = dbg->wk;
        eng->cur_pos = d->dbg_cur_pos;
        if (same_flush)
        {
            wk->pend_prolog_mop = d->dbg_pend_prolog_mop;
        }
        else
        {
            while (wk->row_n > d->dbg_row_n && wk->row_off_buf[wk->row_n] >= text_cut)
            {
                wk->row_n -= 1u;
            }
            if (wk->jmp_n > d->dbg_jmp_n)
            {
                wk->jmp_n = d->dbg_jmp_n;
            }
            wk->prev_raw_pos = wk->row_n != 0u ? (wk->row_pos_buf[wk->row_n] & BUSTER_WF_DBG_POS_MASK) : d->dbg_prev_raw_pos;
            wk->pend_lbl_n = 0u;
            wk->pend_prolog_mop = d->dbg_pend_prolog_mop;
        }
    }
}

// Section name tail appended strictly after non-debug .shstrtab entries.
static const char wf_dbg_shstrtab_full[] =
    ".debug_abbrev\0.debug_info\0.rela.debug_info\0.debug_line\0.rela.debug_line\0.debug_rnglists\0.debug_aranges\0.rela.debug_aranges\0";

static inline bool wf_dbg_has_code(const WfEngine* eng, uint32_t text_used)
{
    const WfDbgState* const dbg = wf_dbg_const(eng);
    return dbg != NULL && text_used != 0u && dbg->fn_count != 0u;
}

BUSTER_WF_COLD
static void wf_dbg_plan_elf_cold(
    const WfEngine* eng, uint32_t text_used, uint32_t* out_sh_add, uint32_t* out_sym_add, uint32_t* out_shstr_add)
{
    if (wf_dbg_has_code(eng, text_used))
    {
        *out_sh_add = 8u;
        *out_sym_add = 4u;
        *out_shstr_add = 123u;
    }
    else
    {
        *out_sh_add = 4u;
        *out_sym_add = 3u;
        *out_shstr_add = 55u;
    }
}

BUSTER_WF_COLD
static void wf_dbg_write_shstrtab_tail(uint8_t* dst, bool has_code)
{
    memcpy(dst, wf_dbg_shstrtab_full, has_code ? 123u : 55u);
}

BUSTER_WF_COLD
static void wf_dbg_write_sec_syms(Elf64_Sym* esyms, uint32_t dbg_sym_base, uint32_t sh_dbg, bool has_code)
{
    const uint16_t shs[4] = {
        (uint16_t)(sh_dbg + 0u), // .debug_abbrev
        (uint16_t)(sh_dbg + 1u), // .debug_info
        (uint16_t)(sh_dbg + 3u), // .debug_line
        (uint16_t)(sh_dbg + 5u), // .debug_rnglists
    };
    const uint32_t cnt = has_code ? 4u : 3u;
    for (uint32_t i = 0u; i < cnt; i += 1u)
    {
        esyms[dbg_sym_base + i] = (Elf64_Sym){
            .st_name = 0u,
            .st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION),
            .st_other = STV_DEFAULT,
            .st_shndx = shs[i],
            .st_value = 0u,
            .st_size = 0u,
        };
    }
}

// Emits .debug_abbrev, .debug_info, .debug_line, .debug_rnglists, .debug_aranges, .rela.debug_*, and final Elf64_Shdr table.
BUSTER_WF_COLD
static bool wf_dbg_finalize_unit_cold(
    WfEngine* eng, uint32_t text_used, uint32_t sh_dbg, uint32_t dbg_sym_base, uint32_t shstrtab_dbg_off,
    uint32_t prefix_end, uint32_t base_sh_count, const Elf64_Shdr* base_shdrs,
    uint32_t sh_symtab, uint32_t sh_gnustack, uint32_t* out_shdr_off, uint32_t* out_total_size)
{
    WfDbgState* const dbg = wf_dbg(eng);
    bool ok = dbg != NULL && dbg->wk != NULL;
    if (ok)
    {
        WfDbgWork* const wk = dbg->wk;
        const bool has_code = (text_used != 0u && dbg->fn_count != 0u);
        wf_dbg_ensure_comp_dir_cold(dbg);

        // 1. .debug_abbrev (fixed 99-byte DWARF 5 table: fixed CU attributes before strings for readelf 2.42).
        static const uint8_t abbrev_bytes[] = {
            // Abbrev 1: DW_TAG_compile_unit (with code & children)
            1u, 0x11u, 1u,
            0x10u, 0x17u, // DW_AT_stmt_list, DW_FORM_sec_offset
            0x74u, 0x17u, // DW_AT_rnglists_base, DW_FORM_sec_offset
            0x11u, 0x01u, // DW_AT_low_pc, DW_FORM_addr
            0x12u, 0x06u, // DW_AT_high_pc, DW_FORM_data4
            0x13u, 0x05u, // DW_AT_language, DW_FORM_data2
            0x25u, 0x08u, // DW_AT_producer, DW_FORM_string
            0x03u, 0x08u, // DW_AT_name, DW_FORM_string
            0x1bu, 0x08u, // DW_AT_comp_dir, DW_FORM_string
            0u, 0u,
            // Abbrev 2: DW_TAG_compile_unit (no code, no children)
            2u, 0x11u, 0u,
            0x10u, 0x17u, // DW_AT_stmt_list, DW_FORM_sec_offset
            0x13u, 0x05u, // DW_AT_language, DW_FORM_data2
            0x25u, 0x08u, // DW_AT_producer, DW_FORM_string
            0x03u, 0x08u, // DW_AT_name, DW_FORM_string
            0x1bu, 0x08u, // DW_AT_comp_dir, DW_FORM_string
            0u, 0u,
            // Abbrev 3: DW_TAG_subprogram (internal, decl_file == 0 implicit)
            3u, 0x2eu, 0u,
            0x3au, 0x21u, 0u, // DW_AT_decl_file, DW_FORM_implicit_const 0
            0x3bu, 0x0fu,     // DW_AT_decl_line, DW_FORM_udata
            0x55u, 0x23u,     // DW_AT_ranges, DW_FORM_rnglistx
            0x03u, 0x08u,     // DW_AT_name, DW_FORM_string
            0u, 0u,
            // Abbrev 4: DW_TAG_subprogram (external, decl_file == 0 implicit)
            4u, 0x2eu, 0u,
            0x3au, 0x21u, 0u, // DW_AT_decl_file, DW_FORM_implicit_const 0
            0x3bu, 0x0fu,     // DW_AT_decl_line, DW_FORM_udata
            0x55u, 0x23u,     // DW_AT_ranges, DW_FORM_rnglistx
            0x3fu, 0x19u,     // DW_AT_external, DW_FORM_flag_present
            0x03u, 0x08u,     // DW_AT_name, DW_FORM_string
            0u, 0u,
            // Abbrev 5: DW_TAG_subprogram (internal, explicit decl_file)
            5u, 0x2eu, 0u,
            0x3au, 0x0fu,     // DW_AT_decl_file, DW_FORM_udata
            0x3bu, 0x0fu,     // DW_AT_decl_line, DW_FORM_udata
            0x55u, 0x23u,     // DW_AT_ranges, DW_FORM_rnglistx
            0x03u, 0x08u,     // DW_AT_name, DW_FORM_string
            0u, 0u,
            // Abbrev 6: DW_TAG_subprogram (external, explicit decl_file)
            6u, 0x2eu, 0u,
            0x3au, 0x0fu,     // DW_AT_decl_file, DW_FORM_udata
            0x3bu, 0x0fu,     // DW_AT_decl_line, DW_FORM_udata
            0x55u, 0x23u,     // DW_AT_ranges, DW_FORM_rnglistx
            0x3fu, 0x19u,     // DW_AT_external, DW_FORM_flag_present
            0x03u, 0x08u,     // DW_AT_name, DW_FORM_string
            0u, 0u,
            // End of abbreviation table
            0u,
        };
        memcpy(dbg->sec_abbrev, abbrev_bytes, sizeof(abbrev_bytes));
        dbg->sec_abbrev_used = (uint32_t)sizeof(abbrev_bytes);

        // 2. Finalize .debug_line program tail (DW_LNE_end_sequence) when code exists.
        if (has_code)
        {
            ok = wf_dbg_ensure_line_prog(dbg, 32u);
            if (ok)
            {
                uint8_t* lw = dbg->sec_line_prog + dbg->sec_line_prog_used;
                const uint32_t last_off = wk->row_off_buf[0];
                if (text_used > last_off)
                {
                    *lw++ = 2u; // DW_LNS_advance_pc
                    lw = wf_dbg_put_uleb(lw, text_used - last_off);
                }
                *lw++ = 0u;
                *lw++ = 1u;
                *lw++ = 1u; // DW_LNE_end_sequence
                dbg->sec_line_prog_used = (uint32_t)(lw - dbg->sec_line_prog);
            }
        }
        else
        {
            dbg->sec_line_prog_used = 0u;
        }

        // 3. Emit .debug_rnglists (one DW_RLE_offset_pair per function, minimal ULEB128 for any .text size).
        dbg->sec_rng_used = 0u;
        if (ok && has_code)
        {
            const uint32_t nf = dbg->fn_count;
            const uint32_t rng_hdr = 12u + nf * 4u;
            ok = wf_dbg_ensure_rng(dbg, rng_hdr + nf * 14u + 16u);
            if (ok)
            {
                uint8_t* const rb = dbg->sec_rng;
                wf_dbg_put_u32(rb + 0u, 0u); // patched below
                wf_dbg_put_u16(rb + 4u, 5u); // DWARF version 5
                rb[6u] = 8u;                 // address_size
                rb[7u] = 0u;                 // segment_selector_size
                wf_dbg_put_u32(rb + 8u, nf); // offset_entry_count
                uint8_t* rw = rb + rng_hdr;
                for (uint32_t i = 0u; i < nf; i += 1u)
                {
                    const uint32_t rel_off = (uint32_t)(rw - (rb + 12u));
                    wf_dbg_put_u32(rb + 12u + i * 4u, rel_off);
                    *rw++ = 4u; // DW_RLE_offset_pair
                    rw = wf_dbg_put_uleb(rw, dbg->fns[i].start_val);
                    rw = wf_dbg_put_uleb(rw, dbg->fns[i].end_val);
                    *rw++ = 0u; // DW_RLE_end_of_list
                }
                dbg->sec_rng_used = (uint32_t)(rw - rb);
                wf_dbg_put_u32(rb + 0u, dbg->sec_rng_used - 4u);
            }
        }

        // 4. Emit .debug_info (CU + DW_TAG_subprogram for each function; resolves decl_file BEFORE building .debug_line header!).
        dbg->sec_info_used = 0u;
        if (ok)
        {
            static const char producer[] = "buster wavefront";
            const char* const cu_name = dbg->cu_name_len != 0u ? (dbg->path_pool + dbg->cu_name_off) : "";
            const uint32_t cu_name_len = dbg->cu_name_len;
            const char* const comp_dir = dbg->dir_count != 0u ? (dbg->path_pool + dbg->dirs[0].str_off) : ".";
            const uint32_t comp_dir_len = dbg->dir_count != 0u ? dbg->dirs[0].str_len : 1u;
            ok = wf_dbg_ensure_info(dbg, 64u + (uint32_t)sizeof(producer) + cu_name_len + comp_dir_len + 16u);
            if (ok)
            {
                uint8_t* iw = dbg->sec_info;
                wf_dbg_put_u32(iw + 0u, 0u); // unit_length patched at end
                wf_dbg_put_u16(iw + 4u, 5u); // version 5
                iw[6u] = 1u;                 // DW_UT_compile
                iw[7u] = 8u;                 // address_size
                wf_dbg_put_u32(iw + 8u, 0u); // debug_abbrev_offset (reloc 0 at offset 8)
                iw += 12u;
                if (has_code)
                {
                    *iw++ = 1u;                      // Abbrev 1
                    wf_dbg_put_u32(iw, 0u);          // DW_AT_stmt_list (reloc 1 at offset 13)
                    iw += 4u;
                    wf_dbg_put_u32(iw, 0u);          // DW_AT_rnglists_base (reloc 2 at offset 17, addend 12)
                    iw += 4u;
                    wf_dbg_put_u64(iw, 0u);          // DW_AT_low_pc (reloc 3 at offset 21)
                    iw += 8u;
                    wf_dbg_put_u32(iw, text_used);   // DW_AT_high_pc (offset from low_pc)
                    iw += 4u;
                    wf_dbg_put_u16(iw, 0x001du);     // DW_LANG_C11
                    iw += 2u;
                }
                else
                {
                    *iw++ = 2u;                      // Abbrev 2
                    wf_dbg_put_u32(iw, 0u);          // DW_AT_stmt_list (reloc 1 at offset 13)
                    iw += 4u;
                    wf_dbg_put_u16(iw, 0x001du);     // DW_LANG_C11
                    iw += 2u;
                }
                memcpy(iw, producer, sizeof(producer));
                iw += sizeof(producer);
                if (cu_name_len != 0u)
                {
                    memcpy(iw, cu_name, cu_name_len);
                }
                iw[cu_name_len] = 0u;
                iw += cu_name_len + 1u;
                memcpy(iw, comp_dir, comp_dir_len);
                iw[comp_dir_len] = 0u;
                iw += comp_dir_len + 1u;
                dbg->sec_info_used = (uint32_t)(iw - dbg->sec_info);

                if (has_code)
                {
                    const uint32_t nf = dbg->fn_count;
                    for (uint32_t i = 0u; i < nf && ok; i += 1u)
                    {
                        const WfDbgFnRec f = dbg->fns[i];
                        const uint32_t lfile = f.decl_lfile;
                        const uint32_t dline = f.decl_line;
                        const uint32_t name_len = (uint32_t)f.name_len;
                        ok = wf_dbg_ensure_info(dbg, 24u + name_len + 2u);
                        if (ok)
                        {
                            uint8_t* w = dbg->sec_info + dbg->sec_info_used;
                            const bool main_file = (lfile == 0u);
                            const uint8_t ab = main_file ? (f.is_external != 0u ? 4u : 3u) : (f.is_external != 0u ? 6u : 5u);
                            *w++ = ab;
                            if (!main_file)
                            {
                                w = wf_dbg_put_uleb(w, lfile);
                            }
                            w = wf_dbg_put_uleb(w, dline);
                            w = wf_dbg_put_uleb(w, i); // DW_AT_ranges (DW_FORM_rnglistx)
                            if (name_len != 0u)
                            {
                                memcpy(w, dbg->path_pool + f.name_off, name_len);
                            }
                            w[name_len] = 0u;
                            w += name_len + 1u;
                            dbg->sec_info_used = (uint32_t)(w - dbg->sec_info);
                        }
                    }
                    if (ok && wf_dbg_ensure_info(dbg, 4u))
                    {
                        dbg->sec_info[dbg->sec_info_used++] = 0u; // End of CU children
                    }
                }
                if (ok)
                {
                    wf_dbg_put_u32(dbg->sec_info, dbg->sec_info_used - 4u);
                }
            }
        }

        // 5. Build .debug_line DWARF 5 header (after all line_dirs/line_files are registered!).
        dbg->sec_line_hdr_used = 0u;
        if (ok)
        {
            static const uint8_t std_op_lens[12] = { 0u, 1u, 1u, 1u, 1u, 0u, 0u, 0u, 1u, 0u, 0u, 1u };
            uint32_t est = 64u;
            for (uint32_t di = 0u; di < dbg->line_dir_count; di += 1u)
            {
                est += dbg->dirs[dbg->line_dirs[di]].str_len + 2u;
            }
            for (uint32_t fi = 0u; fi < dbg->line_file_count; fi += 1u)
            {
                est += dbg->files[dbg->line_files[fi]].name_len + 8u;
            }
            ok = wf_dbg_ensure_line_hdr(dbg, est + 64u);
            if (ok)
            {
                uint8_t* hw = dbg->sec_line_hdr;
                wf_dbg_put_u32(hw + 0u, 0u);  // unit_length patched below
                wf_dbg_put_u16(hw + 4u, 5u);  // version 5
                hw[6u] = 8u;                  // address_size
                hw[7u] = 0u;                  // segment_selector_size
                wf_dbg_put_u32(hw + 8u, 0u);  // header_length patched below
                hw += 12u;
                *hw++ = 1u;                   // minimum_instruction_length
                *hw++ = 1u;                   // maximum_operations_per_instruction
                *hw++ = 1u;                   // default_is_stmt
                *hw++ = (uint8_t)(int8_t)BUSTER_WF_DBG_LINE_BASE;
                *hw++ = (uint8_t)BUSTER_WF_DBG_LINE_RANGE;
                *hw++ = 13u;                  // opcode_base
                memcpy(hw, std_op_lens, sizeof(std_op_lens));
                hw += sizeof(std_op_lens);
                // Directory entry format: 1 entry (DW_LNCT_path, DW_FORM_string)
                *hw++ = 1u;
                *hw++ = 1u;
                *hw++ = 8u;
                hw = wf_dbg_put_uleb(hw, dbg->line_dir_count);
                for (uint32_t di = 0u; di < dbg->line_dir_count; di += 1u)
                {
                    const WfDbgDir* const d = &dbg->dirs[dbg->line_dirs[di]];
                    if (d->str_len != 0u)
                    {
                        memcpy(hw, dbg->path_pool + d->str_off, d->str_len);
                    }
                    hw[d->str_len] = 0u;
                    hw += d->str_len + 1u;
                }
                // File name entry format: 2 entries (DW_LNCT_path DW_FORM_string, DW_LNCT_directory_index DW_FORM_udata)
                *hw++ = 2u;
                *hw++ = 1u;
                *hw++ = 8u;
                *hw++ = 2u;
                *hw++ = 0x0fu;
                hw = wf_dbg_put_uleb(hw, dbg->line_file_count);
                for (uint32_t fi = 0u; fi < dbg->line_file_count; fi += 1u)
                {
                    const WfDbgFile* const f = &dbg->files[dbg->line_files[fi]];
                    if (f->name_len != 0u)
                    {
                        memcpy(hw, dbg->path_pool + f->name_off, f->name_len);
                    }
                    hw[f->name_len] = 0u;
                    hw += f->name_len + 1u;
                    const uint32_t ldir = (f->dir_idx < dbg->dir_count && dbg->dirs[f->dir_idx].line_dir_idx != UINT32_MAX)
                                              ? dbg->dirs[f->dir_idx].line_dir_idx
                                              : 0u;
                    hw = wf_dbg_put_uleb(hw, ldir);
                }
                dbg->sec_line_hdr_used = (uint32_t)(hw - dbg->sec_line_hdr);
                wf_dbg_put_u32(dbg->sec_line_hdr + 8u, dbg->sec_line_hdr_used - 12u);
                wf_dbg_put_u32(dbg->sec_line_hdr + 0u, dbg->sec_line_hdr_used - 4u + dbg->sec_line_prog_used);
            }
        }

        // 6. Emit .debug_aranges (48 bytes when code exists; omitted when text_used == 0 to satisfy readelf).
        dbg->sec_aranges_used = 0u;
        if (ok && has_code)
        {
            memset(dbg->sec_aranges, 0, 48u);
            wf_dbg_put_u32(dbg->sec_aranges + 0u, 44u); // unit_length
            wf_dbg_put_u16(dbg->sec_aranges + 4u, 2u);  // version 2
            dbg->sec_aranges[10u] = 8u;                 // address_size
            dbg->sec_aranges[11u] = 0u;                 // segment_selector_size
            wf_dbg_put_u64(dbg->sec_aranges + 24u, (uint64_t)text_used);
            dbg->sec_aranges_used = 48u;
        }

        // 7. Build minimal .rela.debug_* tables.
        if (ok)
        {
            dbg->rela_info[0] = (Elf64_Rela){ .r_offset = 8u, .r_info = ELF64_R_INFO(dbg_sym_base + 0u, R_X86_64_32), .r_addend = 0 };
            dbg->rela_info[1] = (Elf64_Rela){ .r_offset = 13u, .r_info = ELF64_R_INFO(dbg_sym_base + 2u, R_X86_64_32), .r_addend = 0 };
            if (has_code)
            {
                dbg->rela_info[2] = (Elf64_Rela){ .r_offset = 17u, .r_info = ELF64_R_INFO(dbg_sym_base + 3u, R_X86_64_32), .r_addend = 12 };
                dbg->rela_info[3] = (Elf64_Rela){ .r_offset = 21u, .r_info = ELF64_R_INFO(1u, R_X86_64_64), .r_addend = 0 };
                dbg->rela_info_count = 4u;
                dbg->rela_line[0] = (Elf64_Rela){ .r_offset = (uint64_t)dbg->sec_line_hdr_used + 5u, .r_info = ELF64_R_INFO(1u, R_X86_64_64), .r_addend = 0 };
                dbg->rela_line_count = 1u;
                dbg->rela_aranges[0] = (Elf64_Rela){ .r_offset = 6u, .r_info = ELF64_R_INFO(dbg_sym_base + 1u, R_X86_64_32), .r_addend = 0 };
                dbg->rela_aranges[1] = (Elf64_Rela){ .r_offset = 16u, .r_info = ELF64_R_INFO(1u, R_X86_64_64), .r_addend = 0 };
                dbg->rela_aranges_count = 2u;
            }
            else
            {
                dbg->rela_info_count = 2u;
                dbg->rela_line_count = 0u;
                dbg->rela_aranges_count = 0u;
            }

            // 8. Lay out debug spans + final section header table right after prefix_end.
            const uint32_t dbg_sh_add = has_code ? 8u : 4u;
            const uint32_t total_sh = base_sh_count + dbg_sh_add;
            if (BUSTER_UNLIKELY(total_sh > dbg->shdr_cap))
            {
                void* p = dbg->shdrs;
                ok = wf_dbg_grow_buf_cold(dbg, 6u, &p, &dbg->shdr_cap, (uint32_t)sizeof(Elf64_Shdr), 0u, total_sh);
                dbg->shdrs = (Elf64_Shdr*)p;
            }
            if (ok)
            {
                memcpy(dbg->shdrs, base_shdrs, (size_t)base_sh_count * sizeof(Elf64_Shdr));
                memset(dbg->shdrs + base_sh_count, 0, (size_t)dbg_sh_add * sizeof(Elf64_Shdr));
                uint32_t off = prefix_end;
                uint32_t sp = 0u;

                // .debug_abbrev (align 1)
                const uint32_t abbrev_off = off;
                dbg->spans[sp++] = (WfDbgSpan){ .ptr = dbg->sec_abbrev, .file_off = abbrev_off, .size = dbg->sec_abbrev_used };
                off += dbg->sec_abbrev_used;
                dbg->shdrs[sh_dbg + 0u] = (Elf64_Shdr){ .sh_name = shstrtab_dbg_off + 0u, .sh_type = SHT_PROGBITS, .sh_offset = abbrev_off, .sh_size = dbg->sec_abbrev_used, .sh_addralign = 1 };

                // .debug_info (align 1)
                const uint32_t info_off = off;
                dbg->spans[sp++] = (WfDbgSpan){ .ptr = dbg->sec_info, .file_off = info_off, .size = dbg->sec_info_used };
                off += dbg->sec_info_used;
                dbg->shdrs[sh_dbg + 1u] = (Elf64_Shdr){ .sh_name = shstrtab_dbg_off + 14u, .sh_type = SHT_PROGBITS, .sh_offset = info_off, .sh_size = dbg->sec_info_used, .sh_addralign = 1 };

                // .rela.debug_info (align 8)
                off = (off + 7u) & ~7u;
                const uint32_t rinfo_off = off;
                const uint32_t rinfo_sz = dbg->rela_info_count * (uint32_t)sizeof(Elf64_Rela);
                dbg->spans[sp++] = (WfDbgSpan){ .ptr = (const uint8_t*)dbg->rela_info, .file_off = rinfo_off, .size = rinfo_sz };
                off += rinfo_sz;
                dbg->shdrs[sh_dbg + 2u] = (Elf64_Shdr){ .sh_name = shstrtab_dbg_off + 26u, .sh_type = SHT_RELA, .sh_flags = SHF_INFO_LINK, .sh_offset = rinfo_off, .sh_size = rinfo_sz, .sh_link = sh_symtab, .sh_info = sh_dbg + 1u, .sh_addralign = 8, .sh_entsize = sizeof(Elf64_Rela) };

                // .debug_line (align 1, two zero-copy spans: hdr + prog)
                const uint32_t line_off = off;
                dbg->spans[sp++] = (WfDbgSpan){ .ptr = dbg->sec_line_hdr, .file_off = line_off, .size = dbg->sec_line_hdr_used };
                off += dbg->sec_line_hdr_used;
                if (dbg->sec_line_prog_used != 0u)
                {
                    dbg->spans[sp++] = (WfDbgSpan){ .ptr = dbg->sec_line_prog, .file_off = off, .size = dbg->sec_line_prog_used };
                    off += dbg->sec_line_prog_used;
                }
                dbg->shdrs[sh_dbg + 3u] = (Elf64_Shdr){ .sh_name = shstrtab_dbg_off + 43u, .sh_type = SHT_PROGBITS, .sh_offset = line_off, .sh_size = dbg->sec_line_hdr_used + dbg->sec_line_prog_used, .sh_addralign = 1 };

                if (has_code)
                {
                    // .rela.debug_line (align 8)
                    off = (off + 7u) & ~7u;
                    const uint32_t rline_off = off;
                    const uint32_t rline_sz = dbg->rela_line_count * (uint32_t)sizeof(Elf64_Rela);
                    dbg->spans[sp++] = (WfDbgSpan){ .ptr = (const uint8_t*)dbg->rela_line, .file_off = rline_off, .size = rline_sz };
                    off += rline_sz;
                    dbg->shdrs[sh_dbg + 4u] = (Elf64_Shdr){ .sh_name = shstrtab_dbg_off + 55u, .sh_type = SHT_RELA, .sh_flags = SHF_INFO_LINK, .sh_offset = rline_off, .sh_size = rline_sz, .sh_link = sh_symtab, .sh_info = sh_dbg + 3u, .sh_addralign = 8, .sh_entsize = sizeof(Elf64_Rela) };

                    // .debug_rnglists (align 1)
                    const uint32_t rng_off = off;
                    dbg->spans[sp++] = (WfDbgSpan){ .ptr = dbg->sec_rng, .file_off = rng_off, .size = dbg->sec_rng_used };
                    off += dbg->sec_rng_used;
                    dbg->shdrs[sh_dbg + 5u] = (Elf64_Shdr){ .sh_name = shstrtab_dbg_off + 72u, .sh_type = SHT_PROGBITS, .sh_offset = rng_off, .sh_size = dbg->sec_rng_used, .sh_addralign = 1 };

                    // .debug_aranges (align 1)
                    const uint32_t ar_off = off;
                    dbg->spans[sp++] = (WfDbgSpan){ .ptr = dbg->sec_aranges, .file_off = ar_off, .size = dbg->sec_aranges_used };
                    off += dbg->sec_aranges_used;
                    dbg->shdrs[sh_dbg + 6u] = (Elf64_Shdr){ .sh_name = shstrtab_dbg_off + 88u, .sh_type = SHT_PROGBITS, .sh_offset = ar_off, .sh_size = dbg->sec_aranges_used, .sh_addralign = 1 };

                    // .rela.debug_aranges (align 8)
                    off = (off + 7u) & ~7u;
                    const uint32_t rar_off = off;
                    const uint32_t rar_sz = dbg->rela_aranges_count * (uint32_t)sizeof(Elf64_Rela);
                    dbg->spans[sp++] = (WfDbgSpan){ .ptr = (const uint8_t*)dbg->rela_aranges, .file_off = rar_off, .size = rar_sz };
                    off += rar_sz;
                    dbg->shdrs[sh_dbg + 7u] = (Elf64_Shdr){ .sh_name = shstrtab_dbg_off + 103u, .sh_type = SHT_RELA, .sh_flags = SHF_INFO_LINK, .sh_offset = rar_off, .sh_size = rar_sz, .sh_link = sh_symtab, .sh_info = sh_dbg + 6u, .sh_addralign = 8, .sh_entsize = sizeof(Elf64_Rela) };
                }

                // Final section header table span (align 8)
                off = (off + 7u) & ~7u;
                const uint32_t shdr_off = off;
                const uint32_t shdr_sz = total_sh * (uint32_t)sizeof(Elf64_Shdr);
                dbg->shdrs[sh_gnustack].sh_offset = shdr_off;
                dbg->spans[sp++] = (WfDbgSpan){ .ptr = (const uint8_t*)dbg->shdrs, .file_off = shdr_off, .size = shdr_sz };
                off += shdr_sz;

                dbg->span_count = sp;
                dbg->elf_prefix_end = prefix_end;
                dbg->elf_total_size = off;
                *out_shdr_off = shdr_off;
                *out_total_size = off;
            }
        }
    }
    return ok;
}

BUSTER_WF_COLD
static void wf_dbg_copy_to_map_cold(const WfEngine* eng, uint8_t* elf_out)
{
    const WfDbgState* const dbg = wf_dbg_const(eng);
    if (dbg != NULL && dbg->span_count != 0u)
    {
        uint32_t cur = dbg->elf_prefix_end;
        for (uint32_t i = 0u; i < dbg->span_count; i += 1u)
        {
            const WfDbgSpan sp = dbg->spans[i];
            if (sp.file_off > cur)
            {
                memset(elf_out + cur, 0, sp.file_off - cur);
            }
            if (sp.size != 0u)
            {
                memcpy(elf_out + sp.file_off, sp.ptr, sp.size);
            }
            cur = sp.file_off + sp.size;
        }
    }
}

// Multi-span direct writev emitter for -g objects with full short-write retry loop (never copies debug sections into elf_out).
BUSTER_WF_COLD
static bool wf_dbg_writev_all_cold(
    int fd, const WfEngine* eng, uint8_t* elf_out,
    const uint32_t sec_off[3], const uint32_t sec_len[3], uint8_t* const sec_src[3], uint32_t short_write_lim)
{
    const WfDbgState* const dbg = wf_dbg_const(eng);
    bool ok = dbg != NULL && dbg->span_count != 0u;
    if (ok)
    {
        static const uint8_t zero_pad[8] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
        struct iovec vec[32];
        uint32_t nvec = 0u;
        uint32_t cursor = 0u;
        const uint32_t prefix_end = dbg->elf_prefix_end;
        for (uint32_t si = 0u; si < 3u; si += 1u)
        {
            const uint32_t len = sec_len[si];
            if (len != 0u)
            {
                const uint32_t off = sec_off[si];
                if (off > cursor)
                {
                    vec[nvec++] = (struct iovec){ .iov_base = elf_out + cursor, .iov_len = off - cursor };
                }
                vec[nvec++] = (struct iovec){ .iov_base = sec_src[si], .iov_len = len };
                cursor = off + len;
            }
        }
        if (cursor < prefix_end)
        {
            vec[nvec++] = (struct iovec){ .iov_base = elf_out + cursor, .iov_len = prefix_end - cursor };
            cursor = prefix_end;
        }
        for (uint32_t i = 0u; i < dbg->span_count; i += 1u)
        {
            const WfDbgSpan sp = dbg->spans[i];
            if (sp.file_off > cursor)
            {
                vec[nvec++] = (struct iovec){ .iov_base = (void*)(uintptr_t)zero_pad, .iov_len = sp.file_off - cursor };
            }
            if (sp.size != 0u)
            {
                vec[nvec++] = (struct iovec){ .iov_base = (void*)(uintptr_t)sp.ptr, .iov_len = sp.size };
            }
            cursor = sp.file_off + sp.size;
        }

        uint32_t vi = 0u;
        bool first_call = true;
        while (ok && vi < nvec)
        {
            long w = 0;
            if (BUSTER_UNLIKELY(first_call && short_write_lim != 0u))
            {
                first_call = false;
                struct iovec lim_vec[32];
                uint32_t ln = 0u;
                size_t rem = (size_t)short_write_lim;
                for (uint32_t j = vi; j < nvec && rem != 0u; j += 1u)
                {
                    const size_t take = vec[j].iov_len < rem ? vec[j].iov_len : rem;
                    lim_vec[ln++] = (struct iovec){ .iov_base = vec[j].iov_base, .iov_len = take };
                    rem -= take;
                }
                do
                {
                    w = wf_sys_writev_raw(fd, lim_vec, (int)ln);
                }
                while (w == -EINTR);
            }
            else
            {
                first_call = false;
                do
                {
                    w = wf_sys_writev_raw(fd, vec + vi, (int)(nvec - vi));
                }
                while (w == -EINTR);
            }
            if (w <= 0)
            {
                ok = false;
            }
            else
            {
                size_t adv = (size_t)w;
                while (vi < nvec && adv >= vec[vi].iov_len)
                {
                    adv -= vec[vi].iov_len;
                    vi += 1u;
                }
                if (vi < nvec && adv != 0u)
                {
                    vec[vi].iov_base = (uint8_t*)vec[vi].iov_base + adv;
                    vec[vi].iov_len -= adv;
                }
            }
        }
    }
    return ok;
}

