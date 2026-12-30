// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster-wf --dump-mops and --replay-mops (#5525): a unit's -O0 machine ops as a WFO0 file (tests/compiler/opt/corpus.h),
// and the proof that the file is complete, which is encoding it again to the same .text and relocations. An encoder that
// reads the file needs nothing else of the compiler: no labels from an earlier tile, no frame size patched into .text
// afterwards. tests/compiler/driver.c includes it.
#pragma once

#include "opt/corpus.h"

static struct
{
    WfCorpusVec mops;
    WfCorpusVec tiles;
    WfCorpusVec funcs;
    WfCorpusVec raw_relocs;
    uint32_t tile_mop_first;
    const char* error;
} g_mop_rec;

static bool wf_mop_is_raw_reloc_label(uint64_t mop)
{
    return (((uint32_t)mop >> 20) & BUSTER_WF_MOP_FLAG_LABEL) != 0u && (uint32_t)(mop >> 32) >= BUSTER_WF_RAW_RELOC_LBL_BASE;
}

static void wf_mop_rec_sink(struct WfEngine* e, uint32_t event, uint32_t label, uint32_t value)
{
    if (event == BUSTER_WF_MOP_SINK_BATCH)
    {
        uint64_t* const dst = (uint64_t*)wf_corpus_vec_add(&g_mop_rec.mops, value, 8u);
        if (dst != NULL)
        {
            memcpy(dst, e->mops, (size_t)value * 8u);
        }
        for (uint32_t i = 0u; i < value; i += 1u)
        {
            if (wf_mop_is_raw_reloc_label(e->mops[i]))
            {
                const WfRawReloc r = e->raw_relocs[(uint32_t)(e->mops[i] >> 32) - BUSTER_WF_RAW_RELOC_LBL_BASE];
                WfCorpusO0RawReloc* const rr = (WfCorpusO0RawReloc*)wf_corpus_vec_add(&g_mop_rec.raw_relocs, 1u, sizeof(*rr));
                if (rr != NULL)
                {
                    *rr = (WfCorpusO0RawReloc){ .disp_off = r.disp_off, .sym_idx = r.sym_idx, .addend = r.addend, .type = r.type };
                }
            }
        }
    }
    else if (event == BUSTER_WF_MOP_SINK_FRAME)
    {
        // The function's `sub rsp, imm32` is the first one after its start label.
        uint64_t* const mops = (uint64_t*)g_mop_rec.mops.data;
        const uint32_t count = g_mop_rec.mops.count;
        uint32_t i = g_mop_rec.tile_mop_first;
        while (i < count && !((((uint32_t)mops[i] >> 20) & BUSTER_WF_MOP_FLAG_LABEL) != 0u && (uint32_t)(mops[i] >> 32) == label))
        {
            i += 1u;
        }
        while (i < count && ((uint32_t)mops[i] & 0xf3fu) != (WF_MOP_SUB_RI | ((uint32_t)WF_REG_RSP << 8)))
        {
            i += 1u;
        }
        if (i < count)
        {
            mops[i] = (uint32_t)mops[i] | ((uint64_t)value << 32);
        }
        else
        {
            g_mop_rec.error = "a flushed prologue has no `sub rsp`";
        }
    }
    else
    {
        WfCorpusO0Tile* const tile = (WfCorpusO0Tile*)wf_corpus_vec_add(&g_mop_rec.tiles, 1u, sizeof(*tile));
        WfCorpusO0Func* const funcs =
            (WfCorpusO0Func*)wf_corpus_vec_add(&g_mop_rec.funcs, e->fn_fixup_count, sizeof(*funcs));
        if (tile != NULL && funcs != NULL)
        {
            tile->mop_count = g_mop_rec.mops.count - g_mop_rec.tile_mop_first;
            tile->func_count = e->fn_fixup_count;
            tile->label_count = e->label_count;
            for (uint32_t i = 0u; i < e->fn_fixup_count; i += 1u)
            {
                const WfFnSymFixup f = *wf_fn_fixup(e, i);
                funcs[i] = (WfCorpusO0Func){ .sym_idx = f.sym_idx, .start_label = f.start_lbl, .end_label = f.end_lbl };
            }
        }
        g_mop_rec.tile_mop_first = g_mop_rec.mops.count;
    }
}

static uint32_t wf_mop_encoder_crc(void)
{
    uint32_t crc = wf_corpus_crc32c(0u, wf_enc_lwfmt, sizeof(wf_enc_lwfmt));
    crc = wf_corpus_crc32c(crc, wf_enc_op0, sizeof(wf_enc_op0));
    crc = wf_corpus_crc32c(crc, wf_enc_op1, sizeof(wf_enc_op1));
    return wf_corpus_crc32c(crc, wf_enc_flags, sizeof(wf_enc_flags));
}

// Writes what the sink recorded of the unit E has just compiled.
static bool wf_mop_rec_write(const char* path, WfEngine* e)
{
    WfCorpusVec syms = { 0 };
    WfCorpusVec str = { 0 };
    WfCorpusO0Sym* const out = (WfCorpusO0Sym*)wf_corpus_vec_add(&syms, e->sym_count, sizeof(WfCorpusO0Sym));
    for (uint32_t i = 0u; i < e->sym_count && out != NULL; i += 1u)
    {
        const WfObjSym s = e->syms[i];
        const char* name = "";
        uint32_t len = 0u;
        if ((s.name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u)
        {
            const uint32_t id = s.name_off & ~BUSTER_WF_IDENT_SRC_BIT;
            name = (const char*)wf_ident_ptr(e, id);
            len = e->ident_str_len[id];
        }
        else if (s.name_off != 0u)
        {
            name = (const char*)e->str_pool + s.name_off;
            len = (uint32_t)strlen(name);
        }
        out[i] = (WfCorpusO0Sym){
            .name_off = str.count,
            .name_len = len,
            .value = s.value,
            .size = s.size,
            .shndx = s.shndx,
            .bind = s.bind,
            .type = s.type,
        };
        char* const dst = (char*)wf_corpus_vec_add(&str, len, 1u);
        if (dst != NULL)
        {
            memcpy(dst, name, len);
        }
    }
    if (e->realign_fn_count != 0u)
    {
        g_mop_rec.error = "a function with over-aligned locals has its prologue rewritten in .text, which mops do not show";
    }
    else if (g_mop_rec.mops.failed || g_mop_rec.tiles.failed || g_mop_rec.funcs.failed || g_mop_rec.raw_relocs.failed ||
             syms.failed || str.failed)
    {
        g_mop_rec.error = "out of memory";
    }
    if (g_mop_rec.error == NULL)
    {
        _Static_assert(sizeof(WfObjReloc) == sizeof(WfCorpusO0Reloc) && offsetof(WfObjReloc, sym_idx) == 4u &&
                           offsetof(WfObjReloc, addend) == 8u && offsetof(WfObjReloc, type) == 12u,
                       "WfCorpusO0Reloc is WfObjReloc");
        WfCorpusO0Hdr hdr = {
            .prefix = { .magic = BUSTER_WF_CORPUS_O0_MAGIC, .version = BUSTER_WF_CORPUS_O0_VERSION },
            .mop_count = g_mop_rec.mops.count,
            .tile_count = g_mop_rec.tiles.count,
            .func_count = g_mop_rec.funcs.count,
            .raw_reloc_count = g_mop_rec.raw_relocs.count,
            .sym_count = syms.count,
            .reloc_count = e->reloc_count,
            .str_bytes = str.count,
            .text_bytes = e->text_used,
            .text_crc32c = wf_corpus_crc32c(0u, e->text, e->text_used),
            .encoder_crc32c = wf_mop_encoder_crc(),
        };
        const WfCorpusPart parts[] = {
            { g_mop_rec.mops.data, (uint64_t)hdr.mop_count * 8u },
            { g_mop_rec.tiles.data, (uint64_t)hdr.tile_count * sizeof(WfCorpusO0Tile) },
            { g_mop_rec.funcs.data, (uint64_t)hdr.func_count * sizeof(WfCorpusO0Func) },
            { g_mop_rec.raw_relocs.data, (uint64_t)hdr.raw_reloc_count * sizeof(WfCorpusO0RawReloc) },
            { syms.data, (uint64_t)hdr.sym_count * sizeof(WfCorpusO0Sym) },
            { e->relocs, (uint64_t)hdr.reloc_count * sizeof(WfCorpusO0Reloc) },
            { str.data, hdr.str_bytes },
        };
        if (!wf_corpus_write(path, &hdr, sizeof(hdr), parts, (uint32_t)(sizeof(parts) / sizeof(parts[0]))))
        {
            g_mop_rec.error = "cannot write the file";
        }
    }
    free(syms.data);
    free(str.data);
    free(g_mop_rec.mops.data);
    free(g_mop_rec.tiles.data);
    free(g_mop_rec.funcs.data);
    free(g_mop_rec.raw_relocs.data);
    if (g_mop_rec.error != NULL)
    {
        fprintf(stderr, "buster-wf: error: --dump-mops %s: %s\n", path, g_mop_rec.error);
    }
    return g_mop_rec.error == NULL;
}

// Encodes PATH's mops with E, which has compiled nothing, and compares the .text and relocations with the file's.
static bool wf_mop_replay(const char* path, WfEngine* e)
{
    const char* why = NULL;
    WfCorpusO0 o;
    if (wf_corpus_o0_load(path, &o, &why))
    {
        const WfCorpusO0Hdr* const h = o.hdr;
        bool room = true;
        while (e->sym_cap < h->sym_count && room)
        {
            room = wf_grow_cold(e, WF_TABLE_SYM, e->sym_count + 1u);
        }
        if (!room)
        {
            why = "too many symbols";
        }
        else if (h->encoder_crc32c != wf_mop_encoder_crc())
        {
            why = "it was recorded for another -O0 encoder: replay it with the buster-wf of the commit that recorded it";
        }
        else
        {
            uint32_t locals = 0u;
            for (uint32_t i = 0u; i < h->sym_count; i += 1u)
            {
                const WfCorpusO0Sym s = o.syms[i];
                e->syms[i] = (WfObjSym){ .value = s.value, .size = s.size, .shndx = s.shndx, .bind = s.bind, .type = s.type };
                locals += i != 0u && s.bind == STB_LOCAL ? 1u : 0u;
            }
            // The functions' addresses come from the replay alone.
            for (uint32_t i = 0u; i < h->func_count && why == NULL; i += 1u)
            {
                why = o.funcs[i].sym_idx >= h->sym_count ? "a function has no symbol" : why;
                e->syms[why == NULL ? o.funcs[i].sym_idx : 0u].value = 0u;
            }
            e->sym_count = h->sym_count;
            const uint64_t* mops = o.mops;
            const WfCorpusO0Func* funcs = o.funcs;
            uint32_t raw_at = 0u;
            for (uint32_t t = 0u; t < h->tile_count && why == NULL && !e->failed; t += 1u)
            {
                const WfCorpusO0Tile tile = o.tiles[t];
                for (uint32_t i = 0u; i < tile.mop_count && why == NULL; i += 1u)
                {
                    uint64_t mop = mops[i];
                    if (wf_mop_is_raw_reloc_label(mop))
                    {
                        if (e->raw_reloc_count == BUSTER_WF_MAX_RAW_RELOCS)
                        {
                            wf_encode_flush(e);
                            wf_drain_raw_relocs_cold(e);
                        }
                        const uint32_t slot = e->raw_reloc_count;
                        if (raw_at < h->raw_reloc_count)
                        {
                            const WfCorpusO0RawReloc r = o.raw_relocs[raw_at];
                            e->raw_relocs[slot] =
                                (WfRawReloc){ .disp_off = r.disp_off, .sym_idx = r.sym_idx, .addend = r.addend, .type = r.type };
                            e->raw_reloc_count = slot + 1u;
                            raw_at += 1u;
                            mop = (uint32_t)mop | ((uint64_t)(BUSTER_WF_RAW_RELOC_LBL_BASE + slot) << 32);
                        }
                        else
                        {
                            why = "a raw relocation is missing";
                        }
                    }
                    else if ((((uint32_t)mop >> 20) & (BUSTER_WF_MOP_FLAG_LABEL | BUSTER_WF_MOP_FLAG_BRANCH)) != 0u &&
                             (uint32_t)(mop >> 32) >= tile.label_count)
                    {
                        why = "a label is not one of its tile's";
                    }
                    else if ((((uint32_t)mop >> 20) & BUSTER_WF_MOP_FLAG_RELOC) != 0u && (uint32_t)(mop >> 32) >= h->sym_count &&
                             !(((uint32_t)mop & 0x3fu) == WF_MOP_LEA_RIP && (((uint32_t)mop >> 16) & 15u) != 0u))
                    {
                        // Only an address in .rodata has an offset there instead.
                        why = "a relocation has no symbol";
                    }
                    e->mops[e->mop_count] = mop;
                    e->mop_count += 1u;
                    if (e->mop_count == BUSTER_WF_MOP_MID_FLUSH_AT)
                    {
                        wf_encode_flush(e);
                    }
                }
                if (tile.func_count > BUSTER_WF_MAX_FN_FIXUPS || tile.label_count > BUSTER_WF_MAX_LABELS)
                {
                    why = "a tile has too many functions or labels";
                }
                for (uint32_t i = 0u; i < tile.func_count && why == NULL; i += 1u)
                {
                    why = funcs[i].start_label >= tile.label_count || funcs[i].end_label >= tile.label_count
                              ? "a function's label is not one of its tile's"
                              : NULL;
                }
                if (why == NULL)
                {
                    for (uint32_t i = 0u; i < tile.func_count; i += 1u)
                    {
                        *wf_fn_fixup(e, i) = (WfFnSymFixup){
                            .sym_idx = funcs[i].sym_idx,
                            .start_lbl = funcs[i].start_label,
                            .end_lbl = funcs[i].end_label,
                        };
                    }
                    e->fn_fixup_count = tile.func_count;
                    e->label_count = tile.label_count;
                    wf_flush_and_patch_tile(e);
                }
                mops += tile.mop_count;
                funcs += tile.func_count;
            }
            if (why == NULL && !e->failed)
            {
                // As wf_build_elf finishes .text.
                if (e->reloc_count != 0u && locals != 0u && e->sym_count > 1u && e->text_used >= 4u)
                {
                    wf_fold_local_text_relocs(e);
                }
                wf_outside_addresses_cold(e);
                if (e->tls_reloc_count != 0u)
                {
                    wf_append_tls_relocs_cold(e);
                }
            }
            if (e->failed)
            {
                why = e->fail_reason;
            }
            else if (why == NULL)
            {
                why = e->text_used != h->text_bytes || wf_corpus_crc32c(0u, e->text, e->text_used) != h->text_crc32c
                          ? "the replayed .text is not the recorded one"
                      : e->reloc_count != h->reloc_count ||
                              memcmp(e->relocs, o.relocs, (size_t)h->reloc_count * sizeof(WfCorpusO0Reloc)) != 0
                          ? "the replayed relocations are not the recorded ones"
                          : NULL;
            }
        }
        if (why == NULL)
        {
            printf("%s: %u mops in %u tiles, %u functions, %u relocations: replayed to the same %u bytes of .text\n", path,
                   h->mop_count, h->tile_count, h->func_count, h->reloc_count, h->text_bytes);
        }
        free(o.raw);
    }
    if (why != NULL)
    {
        fprintf(stderr, "buster-wf: error: --replay-mops %s: %s\n", path, why);
    }
    return why == NULL;
}
