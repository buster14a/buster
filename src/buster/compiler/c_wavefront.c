// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Engine top-level driver: Stage 0 Slab + Tile-Locked Stages 1-5 Pipeline.
#ifndef BUSTER_C_WAVEFRONT_C
#define BUSTER_C_WAVEFRONT_C

#include <time.h>
#include "buster/compiler/c_wavefront_base.h"
#include "buster/compiler/c_wavefront_lex.c"
#include "buster/compiler/c_wavefront_intern.c"
#include "buster/compiler/c_wavefront_encode.c"
#include "buster/compiler/c_wavefront_lower.c"

static inline uint64_t wf_now_ns(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

BUSTER_WF_COLD
static bool wf_engine_init(WfEngine* eng, uint64_t slab_bytes)
{
    memset(eng, 0, sizeof(*eng));
    bool ok = wf_slab_init(&eng->slab, slab_bytes);
    if (ok)
    {
        WfSlab* const s = &eng->slab;
        eng->t0 = (uint64_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_T0_SIZE * (sizeof(uint64_t) + sizeof(uint32_t)), 64u);
        eng->t1 = (WfT1Entry*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_T1_SIZE * sizeof(WfT1Entry), 64u);
        eng->l2_idents = (WfL2Set*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_L2_SETS * sizeof(WfL2Set), 64u);
        eng->member_l1 = (WfMemberCache*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MEMB_L1_SIZE * sizeof(WfMemberCache), 64u);
        eng->members = (WfMemberSet*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MEMB_SETS * sizeof(WfMemberSet), 64u);
        eng->binds = (WfBind*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(WfBind), 64u);
        eng->ident_str_off = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t), 64u);
        eng->ident_str_len = (uint16_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint16_t), 64u);
        eng->ident_sym_idx = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t), 64u);
        eng->ident_asm_off = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t), 64u);
        eng->tag_struct_id = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t), 64u);
        eng->structs = (WfStructInfo*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_STRUCTS * sizeof(WfStructInfo), 64u);
        eng->struct_field_cap = 32768u;
        eng->struct_fields = (WfStructField*)wf_slab_alloc(s, (uint64_t)eng->struct_field_cap * sizeof(WfStructField), 64u);
        eng->arr_info = (WfArrayInfo*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_ARRAYS * sizeof(WfArrayInfo), 64u);
        eng->fn_sigs = (WfFnSig*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_FN_SIGS * sizeof(WfFnSig), 64u);
        eng->i64_pool = (uint64_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_I64_POOL * sizeof(uint64_t), 64u);
        eng->i64_type = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_I64_POOL * sizeof(uint32_t), 64u);
        eng->f64_pool = (uint64_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_F64_POOL * sizeof(uint64_t), 64u);
        eng->f64_is_f32 = (uint8_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_F64_POOL * sizeof(uint8_t), 64u);
        eng->macros = (WfMacro*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_MACROS * sizeof(WfMacro), 64u);
        eng->macro_of_ident = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_IDENTS * sizeof(uint32_t), 64u);
        eng->str_pool_cap = 2u << 20;
        eng->str_pool = (uint8_t*)wf_slab_alloc(s, eng->str_pool_cap, 64u);
        eng->tile = (WfTile*)wf_slab_alloc(s, sizeof(WfTile), 64u);

        eng->elf_out_cap = 16u << 20;
        eng->elf_out = (uint8_t*)wf_slab_alloc(s, eng->elf_out_cap, 64u);
        // .text is emitted IN-PLACE at elf_out + 64 (zero .text memcpy in wf_build_elf!).
        eng->text = eng->elf_out != NULL ? (eng->elf_out + 64u) : NULL;
        eng->text_cap = 12u << 20;
        eng->rodata_cap = 2u << 20;
        eng->rodata = (uint8_t*)wf_slab_alloc(s, eng->rodata_cap, 64u);
        eng->data_cap = 4u << 20;
        eng->data_sec = (uint8_t*)wf_slab_alloc(s, eng->data_cap, 64u);
        eng->syms = (WfObjSym*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_SYMS * sizeof(WfObjSym), 64u);
        eng->sym_remap = (uint32_t*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_SYMS * sizeof(uint32_t), 64u);
        eng->relocs = (WfObjReloc*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_RELOCS * sizeof(WfObjReloc), 64u);
        eng->data_relocs = (WfObjReloc*)wf_slab_alloc(s, (uint64_t)BUSTER_WF_MAX_DATA_RELOCS * sizeof(WfObjReloc), 64u);
        eng->slab.persistent_end = eng->slab.used;

        ok = eng->t0 != NULL && eng->t1 != NULL && eng->l2_idents != NULL &&
             eng->member_l1 != NULL && eng->members != NULL && eng->binds != NULL && eng->tile != NULL &&
             eng->ident_asm_off != NULL && eng->struct_fields != NULL && eng->arr_info != NULL && eng->fn_sigs != NULL &&
             eng->i64_pool != NULL && eng->i64_type != NULL && eng->f64_pool != NULL && eng->f64_is_f32 != NULL &&
             eng->text != NULL && eng->rodata != NULL && eng->data_sec != NULL &&
             eng->syms != NULL && eng->sym_remap != NULL && eng->relocs != NULL && eng->data_relocs != NULL &&
             eng->elf_out != NULL;
        if (ok)
        {
            memset(eng->t1, 0xff, (size_t)BUSTER_WF_T1_SIZE * sizeof(WfT1Entry));
            eng->str_pool[0] = 0;
            eng->str_pool_used = 1u;
            eng->sym_count = 1u;
            wf_seed_keywords(eng);
        }
    }
    return ok;
}

// Fast warm reset between compilations (zero mmap/munmap, zero page faults!).
BUSTER_WF_COLD
static void wf_engine_reset_warm(WfEngine* eng)
{
    memset(eng->t0, 0, (size_t)BUSTER_WF_T0_SIZE * sizeof(uint64_t));
    memset(eng->t1, 0xff, (size_t)BUSTER_WF_T1_SIZE * sizeof(WfT1Entry));
    memset(eng->l2_idents, 0, (size_t)BUSTER_WF_L2_SETS * sizeof(WfL2Set));
    if (eng->has_macros)
    {
        memset(eng->is_macro_bits, 0, sizeof(eng->is_macro_bits));
        memset(eng->macro_of_ident, 0, (size_t)(eng->ident_count + 1u) * sizeof(uint32_t));
    }
    if (eng->has_defines)
    {
        memset(eng->is_defined_bits, 0, sizeof(eng->is_defined_bits));
        memset(eng->defined_bloom, 0, sizeof(eng->defined_bloom));
    }
    memset(eng->member_l1, 0, (size_t)BUSTER_WF_MEMB_L1_SIZE * sizeof(WfMemberCache));
    memset(eng->members, 0, (size_t)BUSTER_WF_MEMB_SETS * sizeof(WfMemberSet));
    const uint32_t nclear = eng->ident_count + 1u;
    memset(eng->binds, 0, (size_t)nclear * sizeof(WfBind));
    memset(eng->ident_sym_idx, 0, (size_t)nclear * sizeof(uint32_t));
    memset(eng->ident_asm_off, 0, (size_t)nclear * sizeof(uint32_t));
    memset(eng->tag_struct_id, 0, (size_t)nclear * sizeof(uint32_t));

    eng->ident_count = 0u;
    eng->struct_count = 0u;
    eng->struct_field_count = 0u;
    eng->arr_count = 0u;
    eng->fn_sig_count = 0u;
    eng->i64_count = 0u;
    eng->f64_count = 0u;
    eng->macro_count = 0u;
    eng->has_macros = false;
    eng->has_defines = false;
    eng->pp_if_depth = 0u;
    eng->str_pool[0] = 0;
    eng->str_pool_used = 1u;
    eng->mop_count = 0u;
    eng->flush_gen = 0u;
    eng->expr_depth = 0u;
    eng->label_count = 0u;
    eng->patch_count = 0u;
    eng->fn_fixup_count = 0u;
    eng->undo_count = 0u;
    eng->text_used = 0u;
    eng->rodata_used = 0u;
    eng->data_used = 0u;
    eng->bss_used = 0u;
    eng->sym_count = 1u;
    eng->local_sym_count = 0u;
    eng->reloc_count = 0u;
    eng->data_reloc_count = 0u;
    eng->elf_out_size = 0u;
    eng->lex_pos = 0u;
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    eng->main_ident_id = 0u;
    eng->failed = false;
    eng->fail_reason = NULL;
    memset(&eng->stats, 0, sizeof(eng->stats));
    wf_seed_keywords(eng);
}

static void wf_unmap_source(WfEngine* eng)
{
    if (eng->src_mapped_len != 0u && eng->src != NULL)
    {
        (void)munmap(eng->src, eng->src_mapped_len);
        eng->src = NULL;
        eng->src_mapped_len = 0u;
    }
}

#ifndef BUSTER_WF_USE_MMAP
#define BUSTER_WF_USE_MMAP 1
#endif

BUSTER_WF_COLD
static bool wf_read_source_into_slab(WfEngine* eng, const char* path)
{
    bool ok = false;
    wf_unmap_source(eng);
    const int fd = open(path, O_RDONLY);
    if (fd >= 0)
    {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_size >= 0)
        {
            const uint64_t sz = (uint64_t)st.st_size;
#if BUSTER_WF_USE_MMAP != 0
            if (sz > 0u)
            {
                const int mflags = MAP_PRIVATE
#if BUSTER_WF_USE_MMAP == 2
                                   | MAP_POPULATE
#endif
                    ;
                const uint64_t tail_pad = (4096u - (sz & 4095u)) & 4095u;
                if (tail_pad >= BUSTER_WF_SRC_PAD)
                {
                    void* const m = mmap(NULL, sz, PROT_READ, mflags, fd, 0);
                    if (m != MAP_FAILED)
                    {
                        eng->src = (uint8_t*)m;
                        eng->src_len = sz;
                        eng->src_mapped_len = sz;
                        ok = true;
                    }
                }
                else
                {
                    const uint64_t map_len = ((sz + 4095u) & ~UINT64_C(4095)) + 4096u;
                    void* const base = mmap(NULL, map_len, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                    if (base != MAP_FAILED)
                    {
                        void* const m = mmap(base, sz, PROT_READ, mflags | MAP_FIXED, fd, 0);
                        if (m != MAP_FAILED)
                        {
                            eng->src = (uint8_t*)base;
                            eng->src_len = sz;
                            eng->src_mapped_len = map_len;
                            ok = true;
                        }
                        else
                        {
                            (void)munmap(base, map_len);
                        }
                    }
                }
            }
#endif
            if (!ok)
            {
                eng->slab.used = eng->slab.persistent_end;
                uint8_t* const buf = (uint8_t*)wf_slab_alloc(&eng->slab, sz + BUSTER_WF_SRC_PAD, 64u);
                if (buf != NULL)
                {
                    uint64_t got = 0u;
                    ok = true;
                    while (got < sz)
                    {
                        const ssize_t r = read(fd, buf + got, (size_t)(sz - got));
                        if (r <= 0)
                        {
                            ok = false;
                            break;
                        }
                        got += (uint64_t)r;
                    }
                    if (ok)
                    {
                        memset(buf + sz, 0, BUSTER_WF_SRC_PAD);
                        eng->src = buf;
                        eng->src_len = sz;
                    }
                }
            }
        }
        (void)close(fd);
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_write_elf_file(const WfEngine* eng, const char* out_path)
{
    bool ok = false;
    const int fd = open(out_path, O_WRONLY | O_CREAT, 0644);
    if (fd >= 0)
    {
        uint32_t sent = 0u;
        ok = true;
        while (sent < eng->elf_out_size)
        {
            const ssize_t w = write(fd, eng->elf_out + sent, (size_t)(eng->elf_out_size - sent));
            if (w <= 0)
            {
                ok = false;
                break;
            }
            sent += (uint32_t)w;
        }
        if (ok && ftruncate(fd, (off_t)eng->elf_out_size) != 0)
        {
            ok = false;
        }
        if (close(fd) != 0)
        {
            ok = false;
        }
    }
    return ok;
}

// Run Stages 1-3 (Front-end: Lex + Intern + Structure) only — useful for measuring real sqlite3.c front-end ceiling!
static bool wf_run_frontend_only(WfEngine* eng, bool timed)
{
    eng->lex_pos = 0u;
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    eng->pp_if_depth = 0u;
    while (eng->lex_pos < eng->src_len && !eng->failed)
    {
        const uint64_t t0 = timed ? wf_now_ns() : 0u;
        const uint32_t n = wf_lex_tile(eng, 0u);
        const uint64_t t1 = timed ? wf_now_ns() : 0u;
        if (n == 0u) break;
        wf_intern_tile(eng, 0u);
        const uint64_t t2 = timed ? wf_now_ns() : 0u;
        wf_structure_tile(eng);
        const uint64_t t3 = timed ? wf_now_ns() : 0u;
        if (timed)
        {
            eng->stats.lex_ns += t1 - t0;
            eng->stats.intern_ns += t2 - t1;
            eng->stats.struct_ns += t3 - t2;
        }
    }
    return !eng->failed;
}

// Run the full end-to-end Stages 1-5 pipeline from eng->src into eng->elf_out!
static bool wf_compile_memory(WfEngine* eng, bool timed)
{
    eng->lex_pos = 0u;
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    eng->pp_if_depth = 0u;
    uint32_t carry = 0u;

    while ((eng->lex_pos < eng->src_len || carry > 0u) && !eng->failed)
    {
        const uint64_t t0 = timed ? wf_now_ns() : 0u;
        const uint32_t n = wf_lex_tile(eng, carry);
        const uint64_t t1 = timed ? wf_now_ns() : 0u;
        if (n == 0u)
        {
            break;
        }
        wf_intern_tile(eng, carry);
        const uint32_t n_cur = eng->tile->count;
        const uint64_t t2 = timed ? wf_now_ns() : 0u;
        const bool is_eof = eng->lex_pos >= eng->src_len;
        eng->carry_brace = 0u;
        eng->carry_paren = 0u;
        wf_structure_tile(eng);
        const uint64_t t3 = timed ? wf_now_ns() : 0u;
        const uint32_t consumed = wf_lower_tile(eng, is_eof);
        const uint64_t t4 = timed ? wf_now_ns() : 0u;

        if (timed)
        {
            eng->stats.lex_ns += t1 - t0;
            eng->stats.intern_ns += t2 - t1;
            eng->stats.struct_ns += t3 - t2;
            eng->stats.lower_ns += t4 - t3;
        }

        if (consumed < n_cur && !is_eof)
        {
            if (consumed == 0u)
            {
                eng->failed = true;
                eng->fail_reason = "top-level item exceeds tile capacity";
                break;
            }
            // Zero-rewind L1D carry-forward: every source byte is lexed & interned exactly once!
            const uint32_t rem = n_cur - consumed;
            WfTile* const tile = eng->tile;
            memmove(tile->kind, tile->kind + consumed, rem);
            memmove(tile->tok_len, tile->tok_len + consumed, rem);
            memmove(tile->data, tile->data + consumed, (size_t)rem * sizeof(uint32_t));
            carry = rem;
        }
        else
        {
            carry = 0u;
        }
    }

    const uint64_t te0 = timed ? wf_now_ns() : 0u;
    const bool built = !eng->failed && wf_build_elf(eng);
    const uint64_t te1 = timed ? wf_now_ns() : 0u;
    if (timed)
    {
        eng->stats.elf_write_ns += te1 - te0;
    }
    return built;
}

#endif
