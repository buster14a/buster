// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 quality scorer & WFMOP1 dumper (#5520, #5523 Opt-2.3):
//   1. Loop-depth-weighted (10^depth) static spill & machine-instruction quality accumulator.
//   2. Deterministic WFMOP1 + CRC32C binary exporter of the allocator's output.
// Zero recursion, single return per function, zero goto.
#pragma once

#include <buster/compiler/c_wavefront_opt_b2.h>
#include <buster/compiler/c_wavefront_opt_b2_order.c>
#include <stdio.h>
#include <stdlib.h>

// Fan-out frequency of every reachable block (#5680), in Q16: BUSTER_WF_B2_REL_ONE is one run per run of the function
// or per turn of the innermost loop around the block, whose iterations wf_b2_loop_weight prices. A block runs as often
// as its immediate dominator, except where that dominator ends in a multiway branch (a switch or an indirect jump,
// three successors or more): such a block runs the sum of its forward in-edges, an edge out of a multiway branch
// carrying its share of that block's frequency, at most as often as the dominator. A dispatch loop's handlers then
// weigh 1/fan-out of the dispatch instead of each counting as run on every turn, the blocks inside a handler as often
// as its entry, and the join that all handlers reach before the back edge as often as the dispatch. Unreachable blocks
// are left alone.
#define BUSTER_WF_B2_REL_ONE 65536u

static uint32_t wf_b2_fanout_share(uint32_t rel, uint32_t succ_count)
{
    return succ_count > 2u ? (rel + succ_count - 1u) / succ_count : rel;
}

static void wf_b2_fanout_rel(const WfOptFunc* fn, const uint32_t* rpo_order, const uint32_t* rpo_num,
                             uint32_t rpo_count, const uint32_t* idom, uint32_t* rel)
{
    const uint32_t nb = fn->block_count;
    for (uint32_t ri = 0u; ri < rpo_count; ri += 1u)
    {
        const uint32_t b = rpo_order[ri];
        const WfOptBlock* const blk = &fn->blocks[b];
        const uint32_t d = idom != NULL ? idom[b] : blk->dom_parent;
        uint32_t r = BUSTER_WF_B2_REL_ONE;
        if (ri != 0u && d < nb && d != b && rpo_num[d] < ri)
        {
            r = rel[d];
            if (fn->blocks[d].succ_count > 2u)
            {
                uint64_t sum = 0u;
                for (uint32_t p = 0u; p < blk->pred_count; p += 1u)
                {
                    const uint32_t pb = fn->preds[blk->pred_off + p];
                    if (pb < nb && rpo_num[pb] < ri)
                    {
                        sum += wf_b2_fanout_share(rel[pb], fn->blocks[pb].succ_count);
                    }
                }
                r = sum < (uint64_t)r ? (sum == 0u ? 1u : (uint32_t)sum) : r;
            }
        }
        rel[b] = r;
    }
}

// Accumulate exact unweighted and loop-depth-weighted (10^min(depth,4)) static code quality metrics, and the weighted
// ones again with each block's weight times its fan-out frequency (#5680).
static void wf_b2_accum_stats(WfOptIrArena* scratch, const WfOptFunc* fn, const WfOptB2FuncOut* out, WfOptB2Stats* st)
{
    const size_t saved = scratch->used;
    const uint32_t nb = fn->block_count;
    uint32_t* const depth = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    uint32_t* const rel = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb_nz * sizeof(uint32_t), 64u);
    const bool need_idom = (out->rpo_count > 1u && fn->blocks[out->rpo_order[1]].dom_parent == UINT32_MAX);
    uint32_t* const idom =
        need_idom ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb_nz * sizeof(uint32_t), 64u) : NULL;
    if (depth != NULL && rel != NULL && (!need_idom || idom != NULL) &&
        wf_b2_compute_exact_loop_depth(scratch, fn, out->rpo_order, out->rpo_num, out->rpo_count, depth, NULL, false))
    {
        if (idom != NULL)
        {
            wf_b2_compute_idom(fn, out->rpo_order, out->rpo_num, out->rpo_count, idom);
        }
        memset(rel, 0, (size_t)nb * sizeof(uint32_t));
        wf_b2_fanout_rel(fn, out->rpo_order, out->rpo_num, out->rpo_count, idom, rel);
        st->funcs += 1u;
        st->ir_insts += fn->inst_count;
        st->ir_live_insts += out->live_inst_count;
        st->total_spill_slots += out->spill_slot_count;
        if (out->spill_slot_count > st->max_spill_slots)
        {
            st->max_spill_slots = out->spill_slot_count;
        }
        if (out->folded_away != NULL)
        {
            for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
            {
                st->ir_folded_insts += out->folded_away[i];
            }
        }
        for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
        {
            const uint32_t b = out->rpo_order[ri];
            const uint64_t w = wf_b2_loop_weight(depth[b]);
            const uint64_t fw = w * rel[b];
            if (out->bb_vmop_cnt != NULL)
            {
                st->vmops += out->bb_vmop_cnt[b];
            }
            if (out->bb_pmop_cnt != NULL && out->pmops != NULL)
            {
                const uint32_t poff = out->bb_pmop_off[b];
                const uint32_t pcnt = out->bb_pmop_cnt[b];
                for (uint32_t mi = 0u; mi < pcnt; mi += 1u)
                {
                    const WfOptPhysMop* const pm = &out->pmops[poff + mi];
                    if (pm->op == WF_MOP2_MOV_UNDEF || pm->op == WF_MOP2_PARAM_IN)
                    {
                        continue; // zero-byte ABI entry / undef marker
                    }
                    st->pmops += 1u;
                    st->weighted_mops += w;
                    st->fo_weighted_mops += fw;
                    if ((pm->flags & BUSTER_WF_PMOP_F_EDGE_MOVE) != 0u)
                    {
                        st->edge_mops += 1u;
                        st->weighted_edge_moves += w;
                        st->fo_weighted_edge_moves += fw;
                    }
                    if ((pm->flags & BUSTER_WF_PMOP_F_SPILL_STORE) != 0u)
                    {
                        st->spill_stores += 1u;
                        st->weighted_spills += w;
                        st->fo_weighted_spills += fw;
                    }
                    else if ((pm->flags & BUSTER_WF_PMOP_F_RELOAD_LOAD) != 0u)
                    {
                        st->reload_loads += 1u;
                        st->weighted_spills += w;
                        st->fo_weighted_spills += fw;
                    }
                    else if ((pm->flags & BUSTER_WF_PMOP_F_FOLDED_SPILL) != 0u)
                    {
                        st->folded_spill_mem += 1u;
                        st->weighted_spill_mem += w;
                        st->fo_weighted_spill_mem += fw;
                    }
                }
            }
            if (out->edge_mop_cnt != NULL && out->edge_mops != NULL)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
                {
                    const uint32_t e = blk->succ_off + s;
                    const uint32_t ec = out->edge_mop_cnt[e];
                    if (ec > 0u)
                    {
                        const uint32_t succ = fn->succs[e];
                        const uint32_t ed = depth[b] < depth[succ] ? depth[b] : depth[succ];
                        const uint64_t ew = wf_b2_loop_weight(ed);
                        const uint64_t few = ew * wf_b2_fanout_share(rel[b], blk->succ_count);
                        const uint32_t eoff = out->edge_mop_off[e];
                        for (uint32_t mi = 0u; mi < ec; mi += 1u)
                        {
                            const WfOptPhysMop* const pm = &out->edge_mops[eoff + mi];
                            if (pm->op == WF_MOP2_MOV_UNDEF)
                            {
                                continue;
                            }
                            st->edge_mops += 1u;
                            st->weighted_edge_moves += ew;
                            st->weighted_mops += ew;
                            st->fo_weighted_edge_moves += few;
                            st->fo_weighted_mops += few;
                            if ((pm->flags & BUSTER_WF_PMOP_F_SPILL_STORE) != 0u)
                            {
                                st->spill_stores += 1u;
                                st->weighted_spills += ew;
                                st->fo_weighted_spills += few;
                            }
                            else if ((pm->flags & BUSTER_WF_PMOP_F_RELOAD_LOAD) != 0u)
                            {
                                st->reload_loads += 1u;
                                st->weighted_spills += ew;
                                st->fo_weighted_spills += few;
                            }
                        }
                        if (blk->succ_count > 1u && fn->blocks[succ].pred_count > 1u)
                        {
                            st->crit_edge_stubs += 1u;
                            st->weighted_edge_moves += ew;
                            st->weighted_mops += ew;
                            st->fo_weighted_edge_moves += few;
                            st->fo_weighted_mops += few;
                        }
                    }
                }
            }
        }
    }
    scratch->used = saved;
}

// ---------------------------------------------------------------------------
// WFMOP1 Binary Dump Writer
// ---------------------------------------------------------------------------

typedef struct WfOptMopDumpWriter WfOptMopDumpWriter;
struct WfOptMopDumpWriter
{
    uint8_t* buf;
    size_t used;
    size_t cap;
    WfOptMopBinHdr hdr;
    bool ok;
};

static bool wf_b2_mop_writer_reserve(WfOptMopDumpWriter* wr, size_t add)
{
    bool ok = wr->ok;
    if (ok && wr->used + add > wr->cap)
    {
        size_t ncap = wr->cap == 0u ? (1u << 20) : wr->cap * 2u;
        while (ncap < wr->used + add)
        {
            ncap *= 2u;
        }
        uint8_t* const nb = (uint8_t*)realloc(wr->buf, ncap);
        if (nb != NULL)
        {
            wr->buf = nb;
            wr->cap = ncap;
        }
        else
        {
            ok = false;
            wr->ok = false;
        }
    }
    return ok;
}

static void wf_b2_mop_writer_append(WfOptMopDumpWriter* wr, const void* src, size_t len)
{
    if (len > 0u && wf_b2_mop_writer_reserve(wr, len))
    {
        memcpy(wr->buf + wr->used, src, len);
        wr->used += len;
    }
}

static bool wf_b2_mop_writer_begin(WfOptMopDumpWriter* wr, const WfOptModule* mod)
{
    memset(wr, 0, sizeof(*wr));
    wr->ok = true;
    wr->hdr.magic0 = BUSTER_WF_MOP_BIN_MAGIC0;
    wr->hdr.magic1 = BUSTER_WF_MOP_BIN_MAGIC1;
    wr->hdr.version = BUSTER_WF_MOP_BIN_VERSION;
    wr->hdr.func_count = 0u;
    wr->hdr.sym_count = mod->sym_count;
    wr->hdr.str_used = mod->str_used;
    wf_b2_mop_writer_append(wr, &wr->hdr, sizeof(wr->hdr));
    wf_b2_mop_writer_append(wr, mod->syms, (size_t)mod->sym_count * sizeof(WfOptSymbol));
    wf_b2_mop_writer_append(wr, mod->str_pool, (size_t)mod->str_used);
    if (!wr->ok)
    {
        free(wr->buf);
        memset(wr, 0, sizeof(*wr));
    }
    return wr->ok;
}

static void wf_b2_mop_writer_add_func(WfOptMopDumpWriter* wr, const WfOptFunc* fn, const WfOptB2FuncOut* out)
{
    if (wr->ok)
    {
        WfOptMopBinFuncHdr fh;
        fh.sym_id = fn->sym_id;
        fh.block_count = fn->block_count;
        fh.succ_count = fn->succ_count;
        fh.pmop_count = out->pmop_count;
        fh.edge_mop_count = out->edge_mop_count;
        fh.spill_slot_count = out->spill_slot_count;
        fh.frame_bytes = out->frame_bytes;
        fh.flags = fn->flags;
        wr->hdr.func_count += 1u;
        wr->hdr.total_blocks += fn->block_count;
        wr->hdr.total_pmops += out->pmop_count;
        wr->hdr.total_edge_mops += out->edge_mop_count;
        wf_b2_mop_writer_append(wr, &fh, sizeof(fh));
        wf_b2_mop_writer_append(wr, out->bb_pmop_off, (size_t)fn->block_count * sizeof(uint32_t));
        wf_b2_mop_writer_append(wr, out->bb_pmop_cnt, (size_t)fn->block_count * sizeof(uint32_t));
        wf_b2_mop_writer_append(wr, fn->succs, (size_t)fn->succ_count * sizeof(uint32_t));
        wf_b2_mop_writer_append(wr, out->edge_mop_off, (size_t)fn->succ_count * sizeof(uint32_t));
        wf_b2_mop_writer_append(wr, out->edge_mop_cnt, (size_t)fn->succ_count * sizeof(uint32_t));
        wf_b2_mop_writer_append(wr, out->pmops, (size_t)out->pmop_count * sizeof(WfOptPhysMop));
        wf_b2_mop_writer_append(wr, out->edge_mops, (size_t)out->edge_mop_count * sizeof(WfOptPhysMop));
    }
}

static bool wf_b2_mop_writer_finish(WfOptMopDumpWriter* wr, const char* path, size_t* out_bytes)
{
    bool ok = false;
    *out_bytes = 0u;
    if (wr->ok && wr->used >= sizeof(WfOptMopBinHdr))
    {
        wr->hdr.crc32c = wf_opt_crc32c(wr->buf + sizeof(WfOptMopBinHdr), wr->used - sizeof(WfOptMopBinHdr));
        memcpy(wr->buf, &wr->hdr, sizeof(wr->hdr));
        FILE* const fp = fopen(path, "wb");
        if (fp != NULL)
        {
            const size_t n = fwrite(wr->buf, 1u, wr->used, fp);
            const bool write_ok = (n == wr->used) && (ferror(fp) == 0);
            const int close_rc = fclose(fp);
            if (write_ok && close_rc == 0)
            {
                *out_bytes = wr->used;
                ok = true;
            }
        }
    }
    free(wr->buf);
    memset(wr, 0, sizeof(*wr));
    return ok;
}
