// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 block order (#5520, #5523 Opt-2.3): the reverse post-order that the producer's kernels run
// in (wf_b2_compute_rpo), the natural-loop depth its weights use (wf_b2_compute_exact_loop_depth), and each loop's blocks
// together in that order (#6298), which the code's layout doesn't follow. One sweep over the order finds the loops
// (wf_b2_sweep_loops, #5620). A function that has a cycle with two entries goes through wf_b2_loops_by_dominators instead. The
// checker does not include this file: it finds the reachable blocks itself and checks the order it is given (#5834).
// Zero recursion, single return per function, zero goto.
#pragma once

#include <buster/compiler/c_wavefront_opt_b2.h>

#if defined(__clang__)
#define BUSTER_B2_ORDER_NOVEC _Pragma("clang loop vectorize(disable) unroll(disable)")
#else
#define BUSTER_B2_ORDER_NOVEC
#endif

static inline size_t wf_b2_order_align64(size_t n)
{
    return (n + 63u) & ~(size_t)63u;
}

// Compute immediate dominators from RPO using Cooper-Harvey-Kennedy when B1 leaves dom_parent unset (#5601).
static __attribute__((noinline)) void wf_b2_compute_idom(const WfOptFunc* fn, const uint32_t* restrict rpo_order,
                                                         const uint32_t* restrict rpo_num, uint32_t rpo_count,
                                                         uint32_t* restrict idom)
{
    const uint32_t nb = fn->block_count;
    const WfOptBlock* const restrict blocks = fn->blocks;
    const uint32_t* const restrict preds = fn->preds;
    memset(idom, 0xFF, (size_t)nb * sizeof(uint32_t));
    if (rpo_count > 0u)
    {
        idom[rpo_order[0]] = rpo_order[0];
        bool changed = true;
        while (changed)
        {
            changed = false;
            BUSTER_B2_ORDER_NOVEC
            for (uint32_t ri = 1u; ri < rpo_count; ri += 1u)
            {
                const uint32_t b = rpo_order[ri];
                const WfOptBlock* const blk = &blocks[b];
                const uint32_t po = blk->pred_off;
                const uint32_t pc = blk->pred_count;
                uint32_t new_idom = UINT32_MAX;
                BUSTER_B2_ORDER_NOVEC
                for (uint32_t p = 0u; p < pc; p += 1u)
                {
                    const uint32_t pr = preds[po + p];
                    if (pr < nb && idom[pr] != UINT32_MAX)
                    {
                        if (new_idom == UINT32_MAX)
                        {
                            new_idom = pr;
                        }
                        else
                        {
                            uint32_t f1 = pr;
                            uint32_t f2 = new_idom;
                            while (f1 != f2)
                            {
                                while (rpo_num[f1] > rpo_num[f2])
                                {
                                    f1 = idom[f1];
                                }
                                while (rpo_num[f2] > rpo_num[f1])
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
    }
}

// Puts the blocks of each loop next to each other (#6298). The reverse post-order alone puts the body of
// `for (...) { }` behind everything that follows the loop, because the search visits the body first. Then the loop's
// variables look alive in all of that, and loops that follow each other take each other's registers.
//
// INNER has each block's innermost loop, NEXT the number of blocks of each loop with those of the loops inside it, and
// PARENT the loop around it. Loops count from 1, outer ones before those inside them, and 0 is the function. A loop takes
// its places in its parent when its header comes, which is before its other blocks. The blocks of one loop keep the order
// they had, and only blocks outside a loop move behind it, so an edge that went forward still does. OLD has the order before.
static __attribute__((noinline)) void wf_b2_place_loops(uint32_t* restrict rpo_order, uint32_t* restrict rpo_num,
                                                        uint32_t rpo_count, const uint32_t* restrict hdrs,
                                                        const uint32_t* restrict inner, const uint32_t* restrict parent,
                                                        uint32_t* restrict next, const uint32_t* restrict old)
{
    next[0] = 0u;
    BUSTER_B2_ORDER_NOVEC
    for (uint32_t ri = 0u; ri < rpo_count; ri += 1u)
    {
        const uint32_t b = old[ri];
        const uint32_t loop = inner[b];
        if (loop != 0u && hdrs[loop - 1u] == b)
        {
            const uint32_t blocks = next[loop];
            next[loop] = next[parent[loop]];
            next[parent[loop]] += blocks;
        }
        const uint32_t place = next[loop];
        next[loop] = place + 1u;
        rpo_order[place] = b;
        rpo_num[b] = place;
    }
}

// wf_b2_compute_exact_loop_depth for any function, with dominators and a search from each jump back. In a function with a cycle
// that has two entries they tell which jumps back are loops'. sqlite3VdbeExec is one, so this isn't cold there.
static __attribute__((noinline, section(".text.unlikely."))) bool wf_b2_loops_by_dominators(
    WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t* restrict rpo_order, uint32_t* restrict rpo_num,
    uint32_t rpo_count, uint32_t* restrict out_depth, uint32_t* restrict layout)
{
    bool ok = true;
    const uint32_t nb = fn->block_count;
    const size_t saved = scratch->used;
    memset(out_depth, 0, (size_t)nb * sizeof(uint32_t));
    if (layout != NULL)
    {
        memcpy(layout, rpo_order, (size_t)rpo_count * sizeof(uint32_t));
    }
    if ((fn->flags & BUSTER_WF_IR_FN_ACYCLIC) == 0u && nb > 0u)
    {
        const WfOptBlock* const restrict blocks = fn->blocks;
        const uint32_t* const restrict succs = fn->succs;
        const uint32_t* const restrict preds = fn->preds;
        const bool need_idom = (rpo_count > 1u && blocks[rpo_order[1]].dom_parent == UINT32_MAX);
        const uint32_t max_be = fn->succ_count + 1u;
        const size_t sz_nb = wf_b2_order_align64((size_t)nb * sizeof(uint32_t));
        const size_t sz_be = wf_b2_order_align64((size_t)max_be * sizeof(uint32_t));
        const size_t sz_loops = wf_b2_order_align64(((size_t)nb + 1u) * sizeof(uint32_t));
        const size_t sz_idom = need_idom ? sz_nb : 0u;
        uint8_t* const slab = (uint8_t*)wf_opt_ir_arena_alloc(scratch, sz_nb * 4u + sz_be * 2u + sz_loops * 3u + sz_idom, 64u);
        if (slab == NULL)
        {
            ok = false;
        }
        else
        {
            uint32_t* const restrict hdr_head = (uint32_t*)(slab + 0u);
            uint32_t* const restrict hdrs = (uint32_t*)(slab + sz_nb);
            uint32_t* const restrict mark = (uint32_t*)(slab + sz_nb * 2u);
            uint32_t* const restrict wl = (uint32_t*)(slab + sz_nb * 3u);
            uint32_t* const restrict be_src = (uint32_t*)(slab + sz_nb * 4u);
            uint32_t* const restrict be_next = (uint32_t*)(slab + sz_nb * 4u + sz_be);
            uint32_t* const restrict inner = (uint32_t*)(slab + sz_nb * 4u + sz_be * 2u);
            uint32_t* const restrict parent = (uint32_t*)(slab + sz_nb * 4u + sz_be * 2u + sz_loops);
            uint32_t* const restrict members = (uint32_t*)(slab + sz_nb * 4u + sz_be * 2u + sz_loops * 2u);
            uint32_t* const restrict idom = need_idom ? (uint32_t*)(slab + sz_nb * 4u + sz_be * 2u + sz_loops * 3u) : NULL;
            if (idom != NULL)
            {
                wf_b2_compute_idom(fn, rpo_order, rpo_num, rpo_count, idom);
            }
            memset(hdr_head, 0xFF, (size_t)nb * sizeof(uint32_t));
            uint32_t be_cnt = 0u;
            uint32_t nhdr = 0u;
            for (uint32_t ri = 0u; ri < rpo_count; ri += 1u)
            {
                const uint32_t u = rpo_order[ri];
                const WfOptBlock* const blk = &blocks[u];
                const uint32_t so = blk->succ_off;
                const uint32_t sc = blk->succ_count;
                BUSTER_B2_ORDER_NOVEC
                for (uint32_t s = 0u; s < sc; s += 1u)
                {
                    const uint32_t h = succs[so + s];
                    if (h < nb && rpo_num[h] <= ri)
                    {
                        // Check if h dominates u via dom_parent (or computed idom) chain; also record back-edge for irreducible headers.
                        uint32_t cur = u;
                        uint32_t steps = 0u;
                        bool doms = (cur == h);
                        BUSTER_B2_ORDER_NOVEC
                        while (!doms && cur != 0u && cur < nb && steps < nb)
                        {
                            cur = idom != NULL ? idom[cur] : blocks[cur].dom_parent;
                            if (cur == h)
                            {
                                doms = true;
                            }
                            steps += 1u;
                        }
                        if (doms || (blocks[h].flags & BUSTER_WF_BB_IRREDUCIBLE) != 0u)
                        {
                            nhdr += hdr_head[h] == UINT32_MAX ? 1u : 0u;
                            be_src[be_cnt] = u;
                            be_next[be_cnt] = hdr_head[h];
                            hdr_head[h] = be_cnt;
                            be_cnt += 1u;
                        }
                    }
                }
            }
            if (nhdr > 0u)
            {
                // In the order of the headers, so that a loop comes before those inside it (the jumps back come the other
                // way round).
                uint32_t found = 0u;
                BUSTER_B2_ORDER_NOVEC
                for (uint32_t ri = 0u; ri < rpo_count; ri += 1u)
                {
                    const uint32_t b = rpo_order[ri];
                    hdrs[found] = b;
                    found += hdr_head[b] != UINT32_MAX ? 1u : 0u;
                }
                memset(mark, 0, (size_t)nb * sizeof(uint32_t));
                memset(inner, 0, (size_t)nb * sizeof(uint32_t));
                uint32_t stamp = 1u;
                for (uint32_t hi = 0u; hi < nhdr; hi += 1u)
                {
                    const uint32_t h = hdrs[hi];
                    stamp += 1u;
                    mark[h] = stamp;
                    out_depth[h] += 1u;
                    // A cycle that has other entries than its header isn't a loop to place: its blocks stay in the loop
                    // around it.
                    const uint32_t loop = (blocks[h].flags & BUSTER_WF_BB_IRREDUCIBLE) == 0u ? hi + 1u : 0u;
                    uint32_t count = 1u;
                    parent[hi + 1u] = inner[h];
                    inner[h] = loop != 0u ? loop : inner[h];
                    uint32_t top = 0u;
                    BUSTER_B2_ORDER_NOVEC
                    for (uint32_t ei = hdr_head[h]; ei != UINT32_MAX; ei = be_next[ei])
                    {
                        const uint32_t tail = be_src[ei];
                        if (mark[tail] != stamp)
                        {
                            mark[tail] = stamp;
                            out_depth[tail] += 1u;
                            inner[tail] = loop != 0u ? loop : inner[tail];
                            count += 1u;
                            wl[top] = tail;
                            top += 1u;
                        }
                    }
                    BUSTER_B2_ORDER_NOVEC
                    while (top > 0u)
                    {
                        top -= 1u;
                        const uint32_t cur = wl[top];
                        const WfOptBlock* const cb = &blocks[cur];
                        const uint32_t po = cb->pred_off;
                        const uint32_t pc = cb->pred_count;
                        BUSTER_B2_ORDER_NOVEC
                        for (uint32_t p = 0u; p < pc; p += 1u)
                        {
                            const uint32_t pr = preds[po + p];
                            if (pr < nb && rpo_num[pr] != UINT32_MAX && mark[pr] != stamp)
                            {
                                // For irreducible cycles without dominance, stop at entry block 0.
                                if (pr == 0u && h != 0u)
                                {
                                    continue;
                                }
                                mark[pr] = stamp;
                                out_depth[pr] += 1u;
                                inner[pr] = loop != 0u ? loop : inner[pr];
                                count += 1u;
                                wl[top] = pr;
                                top += 1u;
                            }
                        }
                    }
                    members[hi + 1u] = count;
                }
                if (layout != NULL)
                {
                    wf_b2_place_loops(rpo_order, rpo_num, rpo_count, hdrs, inner, parent, members, layout);
                }
            }
        }
    }
    scratch->used = saved;
    return ok;
}

// The sweep's number for a loop is its header's place in the order and one more. So of two loops around a block the inner one has the
// larger number, and 0 is the function.
//
// The innermost loop of the block at place RI as far as its successor at place TO knows it. A jump back is a loop's, so the block
// is in the loop that it leads to. A way into a header from in front of it enters that loop, so the block is in the one around it. Any
// other successor is in the same loops as the block.
static inline uint32_t wf_b2_loop_behind(const uint32_t* restrict inner, const uint32_t* restrict parent, uint32_t ri, uint32_t to)
{
    const uint32_t there = inner[to];
    const uint32_t ahead = there == to + 1u ? parent[to + 1u] : there;
    return to <= ri ? to + 1u : ahead;
}

// Notes that loop AROUND is around LOOP. The loops around a loop are a chain by PARENT, from the inside out. AROUND goes where its
// number belongs in it, whatever was found first, and brings the loops around itself along.
static __attribute__((noinline)) void wf_b2_nest_loop(uint32_t* restrict parent, uint32_t loop, uint32_t around)
{
    while (around != 0u && parent[loop] != around)
    {
        const uint32_t next = parent[loop];
        if (next < around)
        {
            parent[loop] = around;
            loop = around;
            around = next;
        }
        else
        {
            loop = next;
        }
    }
}

// The innermost loop of the block at place RI, whose third and later successors begin at SUCCS and whose first two say DEEPEST.
static __attribute__((noinline)) uint32_t wf_b2_loop_behind_many(const uint32_t* restrict inner, uint32_t* restrict parent, const uint32_t* restrict rpo_num,
                                                                 const uint32_t* restrict succs, uint32_t count, uint32_t ri, uint32_t deepest)
{
    BUSTER_B2_ORDER_NOVEC
    for (uint32_t s = 0u; s < count; s += 1u)
    {
        const uint32_t loop = wf_b2_loop_behind(inner, parent, ri, rpo_num[succs[s]]);
        const uint32_t around = loop < deepest ? loop : deepest;
        deepest = loop < deepest ? deepest : loop;
        if (around != deepest)
        {
            wf_b2_nest_loop(parent, deepest, around);
        }
    }
    return deepest;
}

// Finds the loops of a function that has an edge, in one sweep over the reverse post-order from the last block to the first (#5620).
// INNER gets the innermost loop of the block at each place, PARENT the loop around each loop and COUNT the number of its blocks
// with those of the loops inside it. INNER has a place behind the last block's, for a successor that a block doesn't have, and the
// other two have one more behind that. All three are zero before: a jump back reads its header's place in INNER ahead of time, and drops it.
//
// The blocks go one by one, not as vectors: a block's loop comes from its successors' loops, and 78% of the blocks of sqlite3.c's and
// radlink's functions with loops have a successor right behind them.
//
// Returns false if a loop would have a block in front of its header. That is the only sign of a second entry, and it is enough: from
// an edge past the header into the loop, every block on the way back to the function's entry is taken into the loop as well, until one
// stands in front of the header.
static bool wf_b2_sweep_loops(const WfOptFunc* fn, const uint32_t* restrict rpo_order, const uint32_t* restrict rpo_num, uint32_t rpo_count,
                              uint32_t* restrict inner, uint32_t* restrict parent, uint32_t* restrict count)
{
    const WfOptBlock* const restrict blocks = fn->blocks;
    const uint32_t* const restrict succs = fn->succs;
    bool ok = true;
    BUSTER_B2_ORDER_NOVEC
    for (uint32_t ri = rpo_count; ri > 0u && ok;)
    {
        ri -= 1u;
        const WfOptBlock* const blk = &blocks[rpo_order[ri]];
        const uint32_t so = blk->succ_off;
        const uint32_t sc = blk->succ_count;
        // Most blocks have one successor or two, in no order that a branch could learn.
        const uint32_t has0 = 0u - (uint32_t)(sc != 0u);
        const uint32_t has1 = 0u - (uint32_t)(sc > 1u);
        const uint32_t to0 = (rpo_num[succs[so & has0]] & has0) | (rpo_count & ~has0);
        const uint32_t to1 = (rpo_num[succs[(so + 1u) & has1]] & has1) | (rpo_count & ~has1);
        const uint32_t loop0 = wf_b2_loop_behind(inner, parent, ri, to0);
        const uint32_t loop1 = wf_b2_loop_behind(inner, parent, ri, to1);
        const uint32_t around = loop0 < loop1 ? loop0 : loop1;
        uint32_t deepest = loop0 < loop1 ? loop1 : loop0;
        if (around != 0u && around != deepest && parent[deepest] != around)
        {
            wf_b2_nest_loop(parent, deepest, around);
        }
        if (sc > 2u)
        {
            deepest = wf_b2_loop_behind_many(inner, parent, rpo_num, succs + so + 2u, sc - 2u, ri, deepest);
        }
        ok = deepest <= ri + 1u;
        inner[ri] = deepest;
        count[deepest] += 1u;
        // A header's loop is complete at its turn, since the loop's other blocks all stand behind it.
        const uint32_t up = deepest == ri + 1u ? parent[deepest] : rpo_count + 1u;
        count[up] += count[deepest];
    }
    return ok;
}

// Puts each loop's blocks together as wf_b2_place_loops does, and writes each block's depth. NEXT is the sweep's COUNT, DEPTH has room for
// one number for each loop, and OLD has the order before.
// Leave in INNER the block to inherit from at each place in OLD, and in PARENT a list of the headers. Each parent
// is read just once, at its header, so the list ends before the next parent that the sweep still needs.
static uint32_t wf_b2_place_swept_loops(uint32_t* restrict rpo_order, uint32_t* restrict rpo_num, uint32_t rpo_count, uint32_t* restrict inner,
                                        uint32_t* restrict parent, uint32_t* restrict next, uint32_t* restrict depth, uint32_t* restrict out_depth,
                                        const uint32_t* restrict old)
{
    uint32_t headers = 0u;
    next[0] = 0u;
    depth[0] = 0u;
    BUSTER_B2_ORDER_NOVEC
    for (uint32_t ri = 0u; ri < rpo_count; ri += 1u)
    {
        const uint32_t b = old[ri];
        const uint32_t loop = inner[ri];
        uint32_t owner = loop;
        if (loop == ri + 1u)
        {
            owner = parent[loop];
            parent[headers] = b;
            headers += 1u;
            const uint32_t blocks = next[loop];
            next[loop] = next[owner];
            next[owner] += blocks;
            depth[loop] = depth[owner] + 1u;
        }
        inner[ri] = owner == 0u ? b : old[owner - 1u];
        const uint32_t place = next[loop];
        next[loop] = place + 1u;
        rpo_order[place] = b;
        rpo_num[b] = place;
        out_depth[b] = depth[loop];
    }
    return headers;
}

// Only a successful sweep certifies single-entry loops. FROM is indexed by the original order in LAYOUT.
typedef struct WfB2LiveLoops WfB2LiveLoops;
struct WfB2LiveLoops
{
    const uint32_t* from;
    const uint32_t* headers;
    uint32_t count;
};


// Compute exact natural-loop nesting depth per reachable block (used by K-RA & the quality scorer). With LAYOUT the
// order is changed so that each loop's blocks are together, and LAYOUT gets the one before. The code is laid out in that one:
// a loop that turns no time, such as Lua's for missing arguments, then falls through to what follows it.
//
// B1's flag spares the sweep a function that it would refuse. It misses a cycle with two entries inside another one.
static __attribute__((noinline)) bool wf_b2_compute_exact_loop_depth(WfOptIrArena* scratch, const WfOptFunc* fn, uint32_t* restrict rpo_order,
                                                                     uint32_t* restrict rpo_num, uint32_t rpo_count, uint32_t* restrict out_depth,
                                                                     uint32_t* restrict layout, WfB2LiveLoops* loops)
{
    bool ok = true;
    bool swept = false;
    if (loops != NULL)
    {
        *loops = (WfB2LiveLoops){ 0 };
    }
    if (layout != NULL && (fn->flags & (BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE)) == 0u && fn->succ_count != 0u)
    {
        size_t keep = scratch->used;
        const size_t words = (wf_b2_order_align64(((size_t)rpo_count + 2u) * sizeof(uint32_t))) / sizeof(uint32_t);
        uint32_t* const slab = (uint32_t*)wf_opt_ir_arena_alloc(scratch, words * 4u * sizeof(uint32_t), 64u);
        ok = slab != NULL;
        if (ok)
        {
            uint32_t* const inner = slab;
            uint32_t* const parent = slab + words;
            uint32_t* const count = slab + words * 2u;
            memset(slab, 0, words * 3u * sizeof(uint32_t));
            swept = wf_b2_sweep_loops(fn, rpo_order, rpo_num, rpo_count, inner, parent, count);
            if (swept)
            {
                if (rpo_count < fn->block_count)
                {
                    memset(out_depth, 0, (size_t)fn->block_count * sizeof(uint32_t));
                }
                memcpy(layout, rpo_order, (size_t)rpo_count * sizeof(uint32_t));
                const uint32_t headers = wf_b2_place_swept_loops(rpo_order, rpo_num, rpo_count, inner, parent, count, slab + words * 3u, out_depth, layout);
                if (loops != NULL)
                {
                    loops->from = inner;
                    loops->headers = parent;
                    loops->count = headers;
                    keep = (size_t)((uint8_t*)(parent + headers) - scratch->base);
                }
            }
        }
        scratch->used = keep;
    }
    if (ok && !swept)
    {
        ok = wf_b2_loops_by_dominators(scratch, fn, rpo_order, rpo_num, rpo_count, out_depth, layout);
    }
    return ok;
}

// Iterative DFS RPO for >64-block functions (41% of SQLite IR rows -> hot, NOT cold!).
static __attribute__((noinline)) bool wf_b2_compute_rpo_wide(WfOptIrArena* scratch, const WfOptFunc* fn,
                                                             uint32_t* restrict rpo_order, uint32_t* restrict rpo_num,
                                                             uint32_t* out_rpo_count)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    const size_t saved = scratch->used;
    const uint32_t vwords = (nb + 63u) >> 6;
    const size_t sz_nb = wf_b2_order_align64((size_t)nb * sizeof(uint32_t));
    const size_t sz_vis = wf_b2_order_align64((size_t)vwords * sizeof(uint64_t));
    uint8_t* const slab = (uint8_t*)wf_opt_ir_arena_alloc(scratch, sz_nb * 2u + sz_vis, 64u);
    if (slab != NULL)
    {
        uint32_t* const restrict stk_b = (uint32_t*)(slab + 0u);
        uint32_t* const restrict stk_s = (uint32_t*)(slab + sz_nb);
        uint64_t* const restrict vis = (uint64_t*)(slab + sz_nb * 2u);
        memset(vis, 0, (size_t)vwords * sizeof(uint64_t));
        const WfOptBlock* const restrict blocks = fn->blocks;
        const uint32_t* const restrict succs = fn->succs;
        uint32_t cur_b = 0u;
        uint32_t cur_s = 0u;
        uint32_t top = 0u;
        uint32_t out_pos = nb;
        vis[0] = UINT64_C(1);
        for (;;)
        {
            const WfOptBlock* const blk = &blocks[cur_b];
            const uint32_t sc = blk->succ_count;
            const uint32_t so = blk->succ_off;
            bool pushed = false;
            BUSTER_B2_ORDER_NOVEC
            while (cur_s < sc)
            {
                const uint32_t nxt = succs[so + cur_s];
                cur_s += 1u;
                const uint64_t bit = UINT64_C(1) << (nxt & 63u);
                if (nxt < nb && (vis[nxt >> 6] & bit) == 0u)
                {
                    vis[nxt >> 6] |= bit;
                    stk_b[top] = cur_b;
                    stk_s[top] = cur_s;
                    top += 1u;
                    cur_b = nxt;
                    cur_s = 0u;
                    pushed = true;
                    break;
                }
            }
            if (!pushed)
            {
                out_pos -= 1u;
                rpo_order[out_pos] = cur_b;
                rpo_num[cur_b] = out_pos;
                if (top == 0u)
                {
                    break;
                }
                top -= 1u;
                cur_b = stk_b[top];
                cur_s = stk_s[top];
            }
        }
        const uint32_t po_cnt = nb - out_pos;
        if (__builtin_expect(out_pos > 0u, 0))
        {
            memset(rpo_num, 0xFF, (size_t)nb * sizeof(uint32_t));
            memmove(rpo_order, rpo_order + out_pos, (size_t)po_cnt * sizeof(uint32_t));
            BUSTER_B2_ORDER_NOVEC
            for (uint32_t i = 0u; i < po_cnt; i += 1u)
            {
                rpo_num[rpo_order[i]] = i;
            }
        }
        *out_rpo_count = po_cnt;
        ok = true;
    }
    scratch->used = saved;
    return ok;
}

// Branchless forward-acyclic fast tier + iterative DFS RPO from bb0 (zero recursion; <= 64-block register bitset).
static __attribute__((noinline)) bool wf_b2_compute_rpo(WfOptIrArena* scratch, const WfOptFunc* fn,
                                                        uint32_t* restrict rpo_order, uint32_t* restrict rpo_num,
                                                        uint32_t* out_rpo_count)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    *out_rpo_count = 0u;
    if (nb == 1u)
    {
        rpo_order[0] = 0u;
        rpo_num[0] = 0u;
        *out_rpo_count = 1u;
        ok = true;
    }
    else if (nb > 1u && nb <= 64u)
    {
        const WfOptBlock* const restrict blocks = fn->blocks;
        const uint32_t* const restrict succs = fn->succs;
        // Fast branchless forward-order check for acyclic functions (skips DFS & branch mispredicts completely!).
        if ((fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u)
        {
            uint64_t reach = UINT64_C(1);
            bool all_fwd = true;
            const bool has_succs = (fn->succ_count > 0u);
            BUSTER_B2_ORDER_NOVEC
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                const uint64_t rbit = (reach >> b) & UINT64_C(1);
                const WfOptBlock* const blk = &blocks[b];
                const uint32_t sc = blk->succ_count;
                const uint32_t so = blk->succ_off;
                if (has_succs)
                {
                    const uint32_t s0 = sc >= 1u ? succs[so] : nb;
                    const uint32_t s1 = sc >= 2u ? succs[so + 1u] : nb;
                    reach |= ((s0 < nb ? rbit : UINT64_C(0)) << (s0 & 63u)) |
                             ((s1 < nb ? rbit : UINT64_C(0)) << (s1 & 63u));
                    all_fwd = all_fwd && ((rbit == UINT64_C(0)) || (s0 > b && s1 > b));
                    if (__builtin_expect(sc > 2u && rbit != UINT64_C(0), 0))
                    {
                        BUSTER_B2_ORDER_NOVEC
                        for (uint32_t s = 2u; s < sc; s += 1u)
                        {
                            const uint32_t nxt = succs[so + s];
                            all_fwd = all_fwd && (nxt > b && nxt < nb);
                            reach |= ((nxt < nb ? UINT64_C(1) : UINT64_C(0)) << (nxt & 63u));
                        }
                    }
                }
            }
            if (__builtin_expect(all_fwd, 1))
            {
                const uint64_t all_m = nb == 64u ? UINT64_MAX : ((UINT64_C(1) << nb) - UINT64_C(1));
                if (__builtin_expect(reach == all_m, 1))
                {
                    BUSTER_B2_ORDER_NOVEC
                    for (uint32_t b = 0u; b < nb; b += 1u)
                    {
                        rpo_order[b] = b;
                        rpo_num[b] = b;
                    }
                    *out_rpo_count = nb;
                    ok = true;
                }
                else
                {
                    memset(rpo_num, 0xFF, (size_t)nb * sizeof(uint32_t));
                    uint32_t cnt = 0u;
                    uint64_t m = reach;
                    BUSTER_B2_ORDER_NOVEC
                    while (m != 0u)
                    {
                        const uint32_t b = (uint32_t)__builtin_ctzll(m);
                        m &= m - 1u;
                        rpo_order[cnt] = b;
                        rpo_num[b] = cnt;
                        cnt += 1u;
                    }
                    *out_rpo_count = cnt;
                    ok = true;
                }
            }
        }
        if (!ok)
        {
            memset(rpo_num, 0xFF, (size_t)nb * sizeof(uint32_t));
            uint64_t vis = UINT64_C(1);
            uint32_t stk_b[64];
            uint32_t stk_s[64];
            uint32_t cur_b = 0u;
            uint32_t cur_s = 0u;
            uint32_t top = 0u;
            uint32_t out_pos = nb;
            for (;;)
            {
                const WfOptBlock* const blk = &blocks[cur_b];
                const uint32_t sc = blk->succ_count;
                const uint32_t so = blk->succ_off;
                bool pushed = false;
                BUSTER_B2_ORDER_NOVEC
                while (cur_s < sc)
                {
                    const uint32_t nxt = succs[so + cur_s];
                    cur_s += 1u;
                    const uint64_t nbit = UINT64_C(1) << (nxt & 63u);
                    if (nxt < nb && (vis & nbit) == 0u)
                    {
                        vis |= nbit;
                        stk_b[top] = cur_b;
                        stk_s[top] = cur_s;
                        top += 1u;
                        cur_b = nxt;
                        cur_s = 0u;
                        pushed = true;
                        break;
                    }
                }
                if (!pushed)
                {
                    out_pos -= 1u;
                    rpo_order[out_pos] = cur_b;
                    rpo_num[cur_b] = out_pos;
                    if (top == 0u)
                    {
                        break;
                    }
                    top -= 1u;
                    cur_b = stk_b[top];
                    cur_s = stk_s[top];
                }
            }
            const uint32_t po_cnt = nb - out_pos;
            if (__builtin_expect(out_pos > 0u, 0))
            {
                memmove(rpo_order, rpo_order + out_pos, (size_t)po_cnt * sizeof(uint32_t));
                BUSTER_B2_ORDER_NOVEC
                for (uint32_t i = 0u; i < po_cnt; i += 1u)
                {
                    rpo_num[rpo_order[i]] = i;
                }
            }
            *out_rpo_count = po_cnt;
            ok = true;
        }
    }
    else if (nb > 64u)
    {
        ok = wf_b2_compute_rpo_wide(scratch, fn, rpo_order, rpo_num, out_rpo_count);
    }
    return ok;
}
