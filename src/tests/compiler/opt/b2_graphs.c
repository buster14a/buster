// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// B2's loops on control-flow graphs alone (#5620). wf_b2_sweep_loops finds a function's loops in one sweep over the block order, and
// wf_b2_loops_by_dominators, which was there before, does it for any function. Included by tests/compiler/opt/b2.c.
//   - b2g_agree: K-LiveDCE's block order, layout and depths are the ones that the dominators give, for a graph or a whole function.
//   - b2g_check: the sweep's loops are what the definition of a loop gives, worked out here with sets of blocks as bits, and it refuses the
//     graphs that have a cycle with two entries and no others.
//   - b2g_live_rows: random rows, phis and variables on such a graph, or exactly 63, 64 or 65 values between blocks. K-LiveDCE has to keep the
//     rows and writes, and have the values alive into each block, that the definitions give, whether 64 bits are enough or not (#6460).
//   - The graphs: some by hand with the answers, every one of up to four blocks with up to two successors each, larger ones at random, and
//     nests of up to 1,000 loops around one switch.
#pragma once

#define BUSTER_B2G_BLOCKS 16u
#define BUSTER_B2G_SUCCS 4u
#define BUSTER_B2G_RANDOM 60000u
#define BUSTER_B2G_FUNCS 20000u
#define BUSTER_B2G_ROWS 80u
#define BUSTER_B2G_HOMES 48u
#define BUSTER_B2G_WRITES (BUSTER_B2G_BLOCKS * 3u)
#define BUSTER_B2G_PHI_ARGS (BUSTER_B2G_BLOCKS * BUSTER_B2G_SUCCS * 2u)

// A function that is only blocks and edges, which is all that the block order reads.
typedef struct B2Graph B2Graph;
struct B2Graph
{
    WfOptFunc fn;
    WfOptBlock blocks[BUSTER_B2G_BLOCKS];
    uint32_t succs[BUSTER_B2G_BLOCKS * BUSTER_B2G_SUCCS];
    uint32_t preds[BUSTER_B2G_BLOCKS * BUSTER_B2G_SUCCS];
};

// The successors of each block of a graph before it is made one.
typedef struct B2GraphEdges B2GraphEdges;
struct B2GraphEdges
{
    uint32_t blocks;
    uint8_t count[BUSTER_B2G_BLOCKS];
    uint8_t to[BUSTER_B2G_BLOCKS][BUSTER_B2G_SUCCS];
};

// How many graphs with a loop took each way.
typedef struct B2GraphTally B2GraphTally;
struct B2GraphTally
{
    uint32_t swept;
    uint32_t flagged; // B1 calls a cycle irreducible, though the sweep would take the graph: there must be none
    uint32_t refused; // B1 doesn't, but the sweep does: a cycle with two entries inside another one
};

// Makes G the graph of EDGES, with the flags that B1's analysis gives it.
static bool b2g_make(WfOptIrArena* scratch, B2Graph* g, const B2GraphEdges* edges)
{
    memset(g, 0, sizeof(*g));
    g->fn.blocks = g->blocks;
    g->fn.succs = g->succs;
    g->fn.preds = g->preds;
    g->fn.block_count = edges->blocks;
    for (uint32_t b = 0u; b < edges->blocks; b += 1u)
    {
        g->blocks[b].succ_off = g->fn.succ_count;
        g->blocks[b].succ_count = edges->count[b];
        g->blocks[b].dom_parent = UINT32_MAX;
        for (uint32_t s = 0u; s < edges->count[b]; s += 1u)
        {
            g->succs[g->fn.succ_count] = edges->to[b][s];
            g->fn.succ_count += 1u;
        }
    }
    for (uint32_t b = 0u; b < edges->blocks; b += 1u)
    {
        g->blocks[b].pred_off = g->fn.pred_count;
        for (uint32_t from = 0u; from < edges->blocks; from += 1u)
        {
            for (uint32_t s = 0u; s < edges->count[from]; s += 1u)
            {
                if (edges->to[from][s] == b)
                {
                    g->preds[g->fn.pred_count] = from;
                    g->fn.pred_count += 1u;
                }
            }
        }
        g->blocks[b].pred_count = g->fn.pred_count - g->blocks[b].pred_off;
    }
    return wf_opt_analyze_cfg_fastpath(scratch, &g->fn);
}

// Whether FN's blocks get the order, places, depths and layout from wf_b2_compute_exact_loop_depth that the dominators give them.
static bool b2g_agree(WfOptIrArena* scratch, const WfOptFunc* fn)
{
    const size_t saved = scratch->used;
    const size_t nb = fn->block_count;
    uint32_t* const slab = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (nb + 1u) * 8u * sizeof(uint32_t), 64u);
    uint32_t count = 0u;
    bool ok = slab != NULL && wf_b2_compute_rpo(scratch, fn, slab, slab + nb, &count);
    if (ok)
    {
        // Four columns for each: order, places, depths, layout. Dead blocks have a place that is none, and no depth.
        uint32_t* const ours = slab;
        uint32_t* const theirs = slab + nb * 4u;
        memcpy(theirs, ours, nb * 2u * sizeof(uint32_t));
        memset(ours + nb * 2u, 0xAA, nb * 2u * sizeof(uint32_t));
        memset(theirs + nb * 2u, 0xAA, nb * 2u * sizeof(uint32_t));
        ok = wf_b2_compute_exact_loop_depth(scratch, fn, ours, ours + nb, count, ours + nb * 2u, ours + nb * 3u, NULL) &&
             wf_b2_loops_by_dominators(scratch, fn, theirs, theirs + nb, count, theirs + nb * 2u, theirs + nb * 3u) &&
             memcmp(ours, theirs, count * sizeof(uint32_t)) == 0 && memcmp(ours + nb, theirs + nb, nb * 2u * sizeof(uint32_t)) == 0 &&
             memcmp(ours + nb * 3u, theirs + nb * 3u, count * sizeof(uint32_t)) == 0;
    }
    scratch->used = saved;
    return ok;
}

// The blocks that can run if none may go through block WITHOUT.
static uint32_t b2g_reach(const uint32_t* succs, uint32_t without)
{
    const uint32_t closed = UINT32_C(1) << without;
    uint32_t seen = 1u & ~closed;
    for (uint32_t todo = seen; todo != 0u;)
    {
        const uint32_t next = succs[__builtin_ctz(todo)] & ~(seen | closed);
        todo = (todo & (todo - 1u)) | next;
        seen |= next;
    }
    return seen;
}

// Whether the sweep finds in G the loops that G has. *LOOPS is whether there are any, and *ENTRIES whether each has one entry.
static bool b2g_check(WfOptIrArena* scratch, const B2Graph* g, bool* loops, bool* entries)
{
    const uint32_t nb = g->fn.block_count;
    uint32_t order[BUSTER_B2G_BLOCKS];
    uint32_t place[BUSTER_B2G_BLOCKS];
    uint32_t inner[BUSTER_B2G_BLOCKS + 1u] = { 0u };
    uint32_t parent[BUSTER_B2G_BLOCKS + 2u] = { 0u };
    uint32_t count[BUSTER_B2G_BLOCKS + 2u] = { 0u };
    uint32_t succs[BUSTER_B2G_BLOCKS] = { 0u };
    uint32_t preds[BUSTER_B2G_BLOCKS] = { 0u };
    uint32_t loop[BUSTER_B2G_BLOCKS] = { 0u }; // the blocks of each header's loop, 0 for any other block
    uint32_t live = 0u;
    bool ok = wf_b2_compute_rpo(scratch, &g->fn, order, place, &live);
    for (uint32_t ri = 0u; ri < live && ok; ri += 1u)
    {
        const WfOptBlock* const blk = &g->blocks[order[ri]];
        for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
        {
            const uint32_t to = g->succs[blk->succ_off + s];
            succs[order[ri]] |= UINT32_C(1) << to;
            preds[to] |= UINT32_C(1) << order[ri];
        }
    }
    *loops = false;
    *entries = true;
    for (uint32_t h = 0u; h < nb && ok; h += 1u)
    {
        uint32_t latches = 0u;
        for (uint32_t from = preds[h]; from != 0u; from &= from - 1u)
        {
            const uint32_t b = (uint32_t)__builtin_ctz(from);
            latches |= place[h] <= place[b] ? UINT32_C(1) << b : 0u;
        }
        *loops = *loops || latches != 0u;
        *entries = *entries && (latches & b2g_reach(succs, h)) == 0u;
        loop[h] = latches != 0u ? latches | UINT32_C(1) << h : 0u;
        for (uint32_t todo = latches & ~(UINT32_C(1) << h); todo != 0u;)
        {
            const uint32_t next = preds[__builtin_ctz(todo)] & ~loop[h];
            todo = (todo & (todo - 1u)) | next;
            loop[h] |= next;
        }
    }
    if (ok && g->fn.succ_count != 0u)
    {
        ok = wf_b2_sweep_loops(&g->fn, order, place, live, inner, parent, count) == *entries;
    }
    for (uint32_t ri = 0u; ri < live && ok && *entries && g->fn.succ_count != 0u; ri += 1u)
    {
        uint32_t deepest = 0u;
        uint32_t around = 0u;
        for (uint32_t h = 0u; h < nb; h += 1u)
        {
            const uint32_t number = (loop[h] >> order[ri] & 1u) != 0u ? place[h] + 1u : 0u;
            deepest = number > deepest ? number : deepest;
            around = number > around && h != order[ri] ? number : around;
        }
        ok = inner[ri] == deepest;
        if (ok && loop[order[ri]] != 0u)
        {
            ok = parent[ri + 1u] == around && count[ri + 1u] == (uint32_t)__builtin_popcount(loop[order[ri]]);
        }
    }
    return ok;
}

// Checks the graph of EDGES both ways, counts it, and prints it if one fails.
static bool b2g_try(WfOptIrArena* scratch, const B2GraphEdges* edges, B2GraphTally* tally)
{
    B2Graph g;
    bool loops = false;
    bool entries = false;
    const bool made = b2g_make(scratch, &g, edges);
    const bool agree = made && ((g.fn.flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u || b2g_agree(scratch, &g.fn));
    const bool ok = agree && b2g_check(scratch, &g, &loops, &entries);
    if (ok && loops)
    {
        const bool flagged = (g.fn.flags & BUSTER_WF_IR_FN_HAS_IRREDUCIBLE) != 0u;
        tally->swept += !flagged && entries ? 1u : 0u;
        tally->flagged += flagged && entries ? 1u : 0u;
        tally->refused += !flagged && !entries ? 1u : 0u;
    }
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [loops of graphs]: %s:", !made ? "no memory" : !agree ? "another order or depth than by dominators" : "other loops than there are");
        for (uint32_t b = 0u; b < edges->blocks; b += 1u)
        {
            fprintf(stderr, " bb%u ->", b);
            for (uint32_t s = 0u; s < edges->count[b]; s += 1u)
            {
                fprintf(stderr, " %u", edges->to[b][s]);
            }
        }
        fprintf(stderr, "\n");
    }
    return ok;
}

static uint32_t b2g_random(uint64_t* state, uint32_t below)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return (uint32_t)((*state >> 32) % below);
}

// A graph of up to 12 blocks whose loops have one entry each: every such graph comes of a single block by giving a block an edge to
// itself and by splitting one in two, where the second part gets some of the edges out. Then the blocks change their numbers, and some
// graphs get one more edge, which may be a second entry, or a block that can't run.
static void b2g_grow(uint64_t* state, B2GraphEdges* edges)
{
    B2GraphEdges e;
    memset(&e, 0, sizeof(e));
    e.blocks = 1u;
    const uint32_t wanted = 5u + b2g_random(state, 7u);
    while (e.blocks < wanted)
    {
        const uint32_t b = b2g_random(state, e.blocks);
        if (b2g_random(state, 3u) == 0u)
        {
            if (e.count[b] < BUSTER_B2G_SUCCS)
            {
                e.to[b][e.count[b]] = (uint8_t)b;
                e.count[b] = (uint8_t)(e.count[b] + 1u);
            }
        }
        else
        {
            const uint32_t half = e.blocks;
            uint32_t kept = 0u;
            for (uint32_t s = 0u; s < e.count[b]; s += 1u)
            {
                const uint8_t to = e.to[b][s];
                const uint32_t way = b2g_random(state, 4u);
                const bool keep = (way == 0u || way == 3u) && kept + 1u < BUSTER_B2G_SUCCS;
                if (!keep || way == 3u)
                {
                    e.to[half][e.count[half]] = to;
                    e.count[half] = (uint8_t)(e.count[half] + 1u);
                }
                if (keep)
                {
                    e.to[b][kept] = to;
                    kept += 1u;
                }
            }
            e.to[b][kept] = (uint8_t)half;
            e.count[b] = (uint8_t)(kept + 1u);
            e.blocks += 1u;
        }
    }
    if (b2g_random(state, 2u) == 0u)
    {
        const uint32_t b = b2g_random(state, e.blocks);
        if (e.count[b] < BUSTER_B2G_SUCCS)
        {
            e.to[b][e.count[b]] = (uint8_t)b2g_random(state, e.blocks);
            e.count[b] = (uint8_t)(e.count[b] + 1u);
        }
    }
    if (b2g_random(state, 4u) == 0u)
    {
        e.count[e.blocks] = (uint8_t)(1u + b2g_random(state, 2u));
        e.to[e.blocks][0] = (uint8_t)b2g_random(state, e.blocks);
        e.to[e.blocks][1] = (uint8_t)b2g_random(state, e.blocks);
        e.blocks += 1u;
    }
    uint8_t number[BUSTER_B2G_BLOCKS];
    for (uint32_t b = 0u; b < e.blocks; b += 1u)
    {
        const uint32_t other = b > 1u ? 1u + b2g_random(state, b) : b;
        number[b] = number[other];
        number[other] = (uint8_t)b;
    }
    memset(edges, 0, sizeof(*edges));
    edges->blocks = e.blocks;
    for (uint32_t b = 0u; b < e.blocks; b += 1u)
    {
        edges->count[number[b]] = e.count[b];
        for (uint32_t s = 0u; s < e.count[b]; s += 1u)
        {
            edges->to[number[b]][s] = number[e.to[b][s]];
        }
    }
}

// The graphs by hand. EDGES has each block's successors as digits, a slash between two blocks. ORDER and DEPTHS are K-RA's order and the
// depth of each block, a digit for each, and WAY is 's' if the sweep finds the loops, 'f' if B1's flag keeps it from trying and 'r' if it refuses.
typedef struct B2GraphCase B2GraphCase;
struct B2GraphCase
{
    const char* what;
    const char* edges;
    const char* order;
    const char* depths;
    char way;
};

static const B2GraphCase b2g_cases[] = {
    { "two loops in a row", "1/23/1/45/3/", "012345", "011110", 's' },
    { "a loop straight in front of another's header", "1/12/23/", "0123", "0110", 's' },
    { "a loop in a loop, with a block in front of its header", "1/2/3/34/15/", "012345", "011210", 's' },
    { "a loop in a loop, both with their headers next to each other", "1/2/23/14/", "01234", "01210", 's' },
    { "a jump to itself", "1/12/", "012", "010", 's' },
    { "three jumps back to one header", "1/25/34/1/16/1/", "0152436", "0111110", 's' },
    { "a way out of two loops at once", "1/25/34/25/1/", "012345", "012210", 's' },
    { "a loop without an end", "1/2/1", "012", "011", 's' },
    { "a loop at the entry", "1/02/", "012", "110", 's' },
    { "the entry jumps to itself", "01/", "01", "10", 's' },
    { "a switch in a loop", "1/2345/1/1/1/", "014325", "011110", 's' },
    { "a switch from which each way is a loop's", "1/2/3/4123/", "01234", "01230", 's' },
    { "the inner loop tells of both around it, the outer one last", "1/2/3/45/31/32", "012354", "012333", 's' },
    { "the inner loop tells of both around it, the outer one first", "1/2/3/54/31/32", "012345", "012333", 's' },
    { "one block that jumps back to three headers", "1/2/3/4/3125/", "012345", "012330", 's' },
    { "a cycle with two entries", "12/2/13/", "0123", "0110", 'f' },
    { "a jump into a loop", "13/2/3/14/", "01234", "01110", 'f' },
    { "a loop around a cycle with two entries", "1/26/34/4/35/1/", "0123456", "0111110", 'r' },
    { "a loop that a dead block jumps into", "1/23/1//2", "0123", "01100", 's' },
};

// The graph and what B2 makes of it against the row, and whether it takes the way that the row says.
static bool b2g_try_case(WfOptIrArena* scratch, const B2GraphCase* c, B2GraphTally* tally)
{
    B2GraphEdges edges;
    B2Graph g;
    uint32_t order[BUSTER_B2G_BLOCKS];
    uint32_t place[BUSTER_B2G_BLOCKS];
    uint32_t depths[BUSTER_B2G_BLOCKS];
    uint32_t layout[BUSTER_B2G_BLOCKS];
    uint32_t live = 0u;
    bool loops = false;
    bool entries = false;
    memset(&edges, 0, sizeof(edges));
    edges.blocks = 1u;
    for (const char* p = c->edges; *p != '\0'; p += 1)
    {
        const uint32_t b = edges.blocks - 1u;
        if (*p == '/')
        {
            edges.blocks += 1u;
        }
        else
        {
            edges.to[b][edges.count[b]] = (uint8_t)(*p - '0');
            edges.count[b] = (uint8_t)(edges.count[b] + 1u);
        }
    }
    bool ok = b2g_try(scratch, &edges, tally) && b2g_make(scratch, &g, &edges) && b2g_check(scratch, &g, &loops, &entries) &&
              wf_b2_compute_rpo(scratch, &g.fn, order, place, &live) && wf_b2_compute_exact_loop_depth(scratch, &g.fn, order, place, live, depths, layout, NULL);
    const char way = (g.fn.flags & BUSTER_WF_IR_FN_HAS_IRREDUCIBLE) != 0u ? 'f' : entries ? 's' : 'r';
    ok = ok && way == c->way && live == strlen(c->order) && edges.blocks == strlen(c->depths);
    for (uint32_t k = 0u; k < edges.blocks && ok; k += 1u)
    {
        ok = depths[k] == (uint32_t)(c->depths[k] - '0') && (k >= live || order[k] == (uint32_t)(c->order[k] - '0'));
    }
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [loops of graphs]: %s: way '%c', order", c->what, way);
        for (uint32_t k = 0u; k < live; k += 1u)
        {
            fprintf(stderr, " %u", order[k]);
        }
        fprintf(stderr, ", depths");
        for (uint32_t k = 0u; k < edges.blocks; k += 1u)
        {
            fprintf(stderr, " %u", depths[k]);
        }
        fprintf(stderr, "\n");
    }
    return ok;
}

// Every graph of BLOCKS blocks with up to two successors each, whose numbers are FIRST, FIRST + STEP and so on.
static bool b2g_try_all(WfOptIrArena* scratch, uint32_t blocks, uint64_t first, uint64_t step, B2GraphTally* tally, uint64_t* tried)
{
    const uint32_t ways = 1u + blocks + blocks * blocks;
    uint64_t graphs = 1u;
    for (uint32_t b = 0u; b < blocks; b += 1u)
    {
        graphs *= ways;
    }
    bool ok = true;
    for (uint64_t number = first; number < graphs && ok; number += step)
    {
        B2GraphEdges edges;
        uint64_t rest = number;
        memset(&edges, 0, sizeof(edges));
        edges.blocks = blocks;
        for (uint32_t b = 0u; b < blocks; b += 1u)
        {
            const uint32_t way = (uint32_t)(rest % ways);
            const uint32_t pair = way - 1u - blocks;
            rest /= ways;
            edges.count[b] = way == 0u ? 0u : way <= blocks ? 1u : 2u;
            edges.to[b][0] = (uint8_t)(way == 0u ? 0u : way <= blocks ? way - 1u : pair / blocks);
            edges.to[b][1] = (uint8_t)(way <= blocks ? 0u : pair % blocks);
        }
        ok = b2g_try(scratch, &edges, tally);
        *tried += 1u;
    }
    return ok;
}

// A nest of NEST loops around a switch that has a way back to each of them, in a random order: to the loop's header itself, or for every
// other loop through a block of its own. So every way tells the sweep of another loop around the switch, and each of them has to find its
// place in a chain of up to NEST. The first LEFT loops can also be left at their header, for a block that goes back to the header of the loop
// around them, which tells the same. Of the others only the switch knows. The numbers say what has to come out: loop I has I - 1 loops around
// it, and its blocks stand together, from its header on.
static bool b2g_try_nest(WfOptIrArena* scratch, uint32_t nest, uint32_t left, uint64_t* state)
{
    const size_t saved = scratch->used;
    const uint32_t around = nest + 1u;           // the switch, and from there on the block behind each loop
    const uint32_t ways = around + left + 1u;    // the blocks on the way back to the loops with an odd number
    const uint32_t blocks = ways + (nest + 1u) / 2u;
    const uint32_t edges = 2u * (nest + left) + (nest + 1u) / 2u;
    WfOptFunc fn;
    memset(&fn, 0, sizeof(fn));
    fn.blocks = (WfOptBlock*)wf_opt_ir_arena_zalloc(scratch, (size_t)blocks * sizeof(WfOptBlock), 64u);
    fn.succs = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)edges * sizeof(uint32_t), 64u);
    fn.preds = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)edges * sizeof(uint32_t), 64u);
    uint32_t* const depth = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)blocks * sizeof(uint32_t), 64u);
    uint32_t* const slab = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)blocks * 4u * sizeof(uint32_t), 64u);
    uint32_t* const last = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)nest + 2u) * sizeof(uint32_t), 64u);
    uint32_t* const size = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, ((size_t)nest + 2u) * sizeof(uint32_t), 64u);
    bool ok = fn.blocks != NULL && fn.succs != NULL && fn.preds != NULL && depth != NULL && slab != NULL && last != NULL && size != NULL;
    if (ok)
    {
        fn.block_count = blocks;
        for (uint32_t b = 0u; b < blocks; b += 1u)
        {
            WfOptBlock* const blk = &fn.blocks[b];
            uint32_t* const to = fn.succs + fn.succ_count;
            const uint32_t loop = b <= nest ? b : b == around ? nest : b < ways ? b - around - 1u : 2u * (b - ways) + 1u;
            depth[b] = loop;
            blk->succ_off = fn.succ_count;
            blk->dom_parent = UINT32_MAX;
            if (b == around)
            {
                // Every loop once, in a random order.
                for (uint32_t k = 0u; k < nest; k += 1u)
                {
                    const uint32_t swap = b2g_random(state, k + 1u);
                    to[k] = to[swap];
                    to[swap] = (k + 1u) % 2u != 0u ? ways + k / 2u : k + 1u;
                }
                blk->succ_count = nest;
            }
            else if (b == 0u || b > nest)
            {
                // The entry goes to the first loop, and any other block back to its loop's header. The block behind the first loop ends the function.
                to[0] = b == 0u ? 1u : loop;
                blk->succ_count = b == 0u || loop != 0u ? 1u : 0u;
            }
            else
            {
                const bool leaves = b <= left;
                const uint32_t in = leaves ? b2g_random(state, 2u) : 0u;
                to[in] = b + 1u;
                if (leaves)
                {
                    to[1u - in] = around + b;
                }
                blk->succ_count = leaves ? 2u : 1u;
            }
            fn.succ_count += blk->succ_count;
        }
        for (uint32_t e = 0u; e < fn.succ_count; e += 1u)
        {
            fn.blocks[fn.succs[e]].pred_count += 1u;
        }
        for (uint32_t b = 0u; b < blocks; b += 1u)
        {
            fn.blocks[b].pred_off = fn.pred_count;
            fn.pred_count += fn.blocks[b].pred_count;
            fn.blocks[b].pred_count = 0u;
        }
        for (uint32_t b = 0u; b < blocks; b += 1u)
        {
            for (uint32_t s = 0u; s < fn.blocks[b].succ_count; s += 1u)
            {
                WfOptBlock* const to = &fn.blocks[fn.succs[fn.blocks[b].succ_off + s]];
                fn.preds[to->pred_off + to->pred_count] = b;
                to->pred_count += 1u;
            }
        }
    }
    uint32_t live = 0u;
    uint32_t* const place = ok ? slab + blocks : NULL;
    uint32_t* const depths = ok ? slab + blocks * 2u : NULL;
    ok = ok && fn.succ_count == edges && wf_opt_analyze_cfg_fastpath(scratch, &fn) && (fn.flags & (BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE)) == 0u && b2g_agree(scratch, &fn) &&
         wf_b2_compute_rpo(scratch, &fn, slab, place, &live) && live == blocks && wf_b2_compute_exact_loop_depth(scratch, &fn, slab, place, live, depths, slab + blocks * 3u, NULL) &&
         memcmp(depths, depth, (size_t)blocks * sizeof(uint32_t)) == 0;
    for (uint32_t b = 0u; b < blocks && ok; b += 1u)
    {
        size[depth[b]] += 1u;
        last[depth[b]] = place[b] > last[depth[b]] ? place[b] : last[depth[b]];
    }
    for (uint32_t loop = nest; loop > 0u && ok; loop -= 1u)
    {
        size[loop] += size[loop + 1u];
        last[loop] = last[loop + 1u] > last[loop] ? last[loop + 1u] : last[loop];
        ok = last[loop] + 1u == place[loop] + size[loop];
    }
    scratch->used = saved;
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [loops of graphs]: a nest of %u loops around a switch that goes back to each of them, %u of which can also be left at their header\n", nest, left);
    }
    return ok;
}

// Compare the raw incoming bits with the old least fixed point (#5692). Only bb1 reads the limit, so
// bb2 and bb3 need it through the backedge. The phi takes its second input on bb3 -> bb1, one block
// after its definition or home write. The phi result itself must not leak into bb3.
static bool b2g_live_phi(bool home)
{
    char ir[512];
    const int len = snprintf(ir, sizeof(ir),
                             "fn @loop(i32, i32) -> i32 [auto] {\n%s"
                             "bb0:\n  %%0:i32 = param 0\n  %%1:i32 = param 1\n  br bb1\n"
                             "bb1:\n  %%2:i32 = phi2 %%0, %s\n  %%3:i1 = icmp ult %%2, %%1\n  cond_br %%3, bb2, bb4\n"
                             "bb2:\n  %%4:i32 = add %%2, %%2\n%s  br bb3\n"
                             "bb3:\n  br bb1\nbb4:\n  ret %%2\n}\n",
                             home ? "  homes [i32]\n" : "", home ? "%h0" : "%4", home ? "  home_write %h0 = %4\n" : "");
    B2xSuite s = { 0 };
    WfOptB2FuncOut out;
    WfB2SoaCtx ctx;
    WfOptB2VerifyErr err = { .ok = true };
    char why[256] = "could not build loop";
    bool ok = len > 0 && (size_t)len < sizeof(ir) && wf_opt_mod_init(&s.mod, UINT64_C(8) << 20) &&
              wf_opt_ir_arena_init(&s.scratch, UINT64_C(16) << 20) && wf_opt_parse_ir(ir, (size_t)len, &s.mod, why, sizeof(why)) &&
              wf_opt_verify_module(&s.scratch, &s.mod).ok && s.mod.func_count == 1u && b2x_compile(&s.code, &s.mod);
    const WfOptFunc* const fn = ok ? &s.mod.funcs[0] : NULL;
    if (ok)
    {
        // Without homes the small solver indexes every instruction. The phi reading a home forces
        // the general fixed point despite a successful loop sweep, with just three cross-block values.
        wf_b2_work_reset_fn(&s.code.work);
        ok = fn->block_count == 5u && fn->blocks[1].phi_count == 1u && fn->inst_count < 64u && fn->home_count == (uint32_t)home &&
             wf_b2_soa_live_dce(&s.code.work, &s.code.soa.funcs[0], 0u, &out, &ctx) &&
             wf_b2_verify_live_dce(&s.scratch, fn, 0u, &out, &err) && ctx.loops.count == 1u && ctx.loops.headers[0] == 1u &&
             ctx.home_in == NULL && out.live_in_stride_u64 == 1u && out.live_in_xbb_count == (home ? 3u : fn->inst_count);
    }
    if (ok)
    {
        // Use IR value numbers, independent of B2's packing. Phi inputs are uses in their predecessors.
        const uint64_t limit = UINT64_C(1) << 1;
        const uint64_t phi = UINT64_C(1) << fn->blocks[1].inst_off;
        const uint64_t back = UINT64_C(1) << (home ? fn->inst_count : fn->blocks[2].inst_off);
        const uint64_t gen[] = { 0u, limit, phi, back, phi };
        const uint64_t kill[] = { limit, phi, back, 0u, 0u };
        uint64_t in[5] = { 0 };
        bool changed;
        do
        {
            changed = false;
            for (uint32_t b = 0u; b < 5u; b += 1u)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                uint64_t next = gen[b];
                for (uint32_t k = 0u; k < blk->succ_count; k += 1u)
                {
                    next |= in[fn->succs[blk->succ_off + k]] & ~kill[b];
                }
                changed = changed || next != in[b];
                in[b] = next;
            }
        } while (changed);
        for (uint32_t b = 0u; b < 5u && ok; b += 1u)
        {
            uint64_t actual = 0u;
            for (uint64_t bits = out.live_in_bits[b]; bits != 0u; bits &= bits - 1u)
            {
                actual |= UINT64_C(1) << out.live_in_xbb_val[__builtin_ctzll(bits)];
            }
            ok = actual == in[b];
            if (!ok)
            {
                fprintf(stderr, "SELF-TEST FAIL [live phi]: home=%u bb%u got %lx, fixed point %lx\n",
                        (uint32_t)home, b, (unsigned long)actual, (unsigned long)in[b]);
            }
        }
    }
    else
    {
        fprintf(stderr, "SELF-TEST FAIL [live phi]: home=%u: %s\n", (uint32_t)home,
                !err.ok ? err.msg : fn == NULL ? why : "unexpected loop or liveness path");
    }
    b2x_suite_close(&s);
    return ok;
}

// The outer header 1 reads values from the entry and homes 0 and 64 (different words), or 0 and 63 with ONE_WORD, for which
// K-LiveDCE has rows of its own (#6460). Block 2 starts a loop with 3, uses a
// definition from 1, and overwrites both homes. Block 4 goes back to 1. Adding 1 -> 3 gives the inner cycle
// two entries, which B1 misses. Both graphs have the same live sets, even across the 512-bit boundary (#5692).
static bool b2g_live_strips(WfOptIrArena* scratch, bool second_entry, uint32_t width, bool one_word)
{
    enum
    {
        HIGH_HOME = 64,
        HOMES = HIGH_HOME + 1,
        VALUES = 512 + HOMES,
        WORDS = (VALUES + 63) / 64,
    };
    const uint32_t high_home = one_word ? HIGH_HOME - 1u : HIGH_HOME;
    const size_t saved = scratch->used;
    B2GraphEdges edges = {
        .blocks = 6u,
        .count = { 1u, 2u, 2u, 1u, 1u, 0u },
        .to = { { 1u }, { 2u, 5u, 3u }, { 3u, 4u }, { 2u }, { 1u } },
    };
    edges.count[1] += (uint8_t)second_entry;
    B2Graph g;
    uint32_t order[6];
    uint32_t place[6];
    uint32_t depths[6];
    uint32_t layout[6];
    uint32_t defs[VALUES] = { 0 };
    uint32_t uses[VALUES] = { 0 };
    uint8_t hw_live[4] = { 0 };
    uint32_t hw_bb[4] = { 0u, 0u, 2u, 2u };
    WfOptHomeWrite writes[] = {
        { 0u, 0u },
        { high_home, 0u },
        { 0u, 0u },
        { high_home, 0u },
    };
    uint64_t live[WORDS] = { 1u }; // row 0, the source of each write, is already live
    WfOptB2FuncOut out = {
        .live_bits = live,
        .rpo_order = order,
        .rpo_num = place,
        .layout = layout,
    };
    WfB2SoaCtx ctx = {
        .inst_bb = defs,
        .use_cnt = uses,
        .hw_live = hw_live,
        .hw_bb = hw_bb,
    };
    bool ok = b2g_make(scratch, &g, &edges) && (g.fn.flags & BUSTER_WF_IR_FN_HAS_IRREDUCIBLE) == 0u &&
              wf_b2_compute_rpo(scratch, &g.fn, order, place, &out.rpo_count) && out.rpo_count == 6u &&
              wf_b2_compute_exact_loop_depth(scratch, &g.fn, order, place, out.rpo_count, depths, layout, &ctx.loops) &&
              (ctx.loops.from == NULL) == second_entry;
    if (ok)
    {
        g.fn.inst_count = 512u;
        g.fn.home_count = high_home + 1u;
        g.fn.home_writes = writes;
        g.fn.home_write_count = 4u;
        g.blocks[0].hw_count = 2u;
        g.blocks[2].hw_off = 2u;
        g.blocks[2].hw_count = 2u;
        defs[511] = 1u;
        WfOptSoAFunc sf = {
            .base_fn = &g.fn,
            .inst_count = 512u,
            .home_count = high_home + 1u,
            .val_count = 513u + high_home,
        };
        uint64_t pairs[518];
        WfB2SoaXbbAcc xacc = { .up_pairs = pairs };
        wf_b2_soa_add_xbb(&xacc, 1u, 512u);
        for (uint32_t v = 0u; v < width - 3u; v += 1u)
        {
            wf_b2_soa_add_xbb(&xacc, 1u, v);
        }
        wf_b2_soa_add_xbb(&xacc, 1u, 512u + high_home);
        wf_b2_soa_add_xbb(&xacc, 2u, 511u);
        uint32_t wl[512];
        ok = (one_word ? wf_b2_soa_dce_homes_le64(scratch, &sf, &g.fn, &out, &ctx, &xacc, wl) : wf_b2_soa_dce_homes_fixpoint(scratch, &sf, &g.fn, &out, &ctx, &xacc, wl)) &&
             (ctx.home_in == NULL) == second_entry &&
             wf_b2_soa_live_dataflow(scratch, &g.fn, &ctx, &out, &xacc, 512u, sf.val_count, WORDS * 64u, false) &&
             out.live_in_xbb_count == width && out.live_in_stride_u64 == (width == 64u ? 1u : 16u);
    }
    for (uint32_t b = 0u; b < 6u && ok; b += 1u)
    {
        const uint64_t* const row = out.live_in_bits + b * out.live_in_stride_u64;
        for (uint32_t x = 0u; x < width && ok; x += 1u)
        {
            const uint32_t v = out.live_in_xbb_val[x];
            const bool expected = v >= 512u ? b == 1u || b == 4u : v == 511u ? b == 2u || b == 3u : b >= 1u && b <= 4u;
            ok = ((row[x >> 6] >> (x & 63u)) & 1u) == (uint64_t)expected;
        }
    }
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [live strips]: width %u, nested cycle with %u entries, %u homes\n", width, 1u + (uint32_t)second_entry, high_home + 1u);
    }
    scratch->used = saved;
    return ok;
}

// Values as bits: the rows, and behind them the variables.
typedef unsigned __int128 B2GraphSet;

// Rows and writes on the blocks of a graph, and what the definitions say is alive.
typedef struct B2GraphRows B2GraphRows;
struct B2GraphRows
{
    uint32_t rows;
    uint32_t homes;
    uint32_t writes;
    uint32_t at[BUSTER_B2G_ROWS + BUSTER_B2G_HOMES]; // the block that makes each row
    uint8_t op[BUSTER_B2G_ROWS];
    uint32_t op0[BUSTER_B2G_ROWS];
    uint32_t op1[BUSTER_B2G_ROWS];
    WfOptInstAux aux[BUSTER_B2G_ROWS];              // where a phi of other than two edges has its values
    uint32_t phi_args[BUSTER_B2G_PHI_ARGS];
    uint32_t phi_arg_count;
    uint32_t phi_blocks[BUSTER_B2G_BLOCKS];
    uint32_t phi_block_count;
    bool takes;                                 // a phi takes a variable
    WfOptHomeWrite write[BUSTER_B2G_WRITES];
    uint32_t written_in[BUSTER_B2G_WRITES];
    B2GraphSet roots;                 // the rows that are needed whatever reads them
    B2GraphSet alive;                 // the rows and variables that are needed
    B2GraphSet crossing;              // those that a block reads and doesn't make
    B2GraphSet in[BUSTER_B2G_BLOCKS]; // those that are alive into each block
    uint64_t kept;                    // the writes that somebody reads
};

// How the functions went: all values in one word, and with phis among them, too many for that from the start, too many once dead writes turned out to be
// live, or not tried, for a cycle with two entries or a phi that takes a variable.
typedef struct B2GraphWays B2GraphWays;
struct B2GraphWays
{
    uint32_t tried;
    uint32_t joined;
    uint32_t phis;
    uint32_t many;
    uint32_t late;
    uint32_t entries;
    uint32_t takes;
};

// A function by hand, for the graph 0 -> 1 -> 2 -> 1 or 3: COUNT values have a place in the rows, of which only a write that turns out to be live needs the
// last one if LATE. With PHI one of them is a phi's, in the loop's header, which TAKES a variable over the edge back or not.
typedef struct B2GraphExact B2GraphExact;
struct B2GraphExact
{
    uint32_t count;
    bool late;
    bool phi;
    bool takes;
};

// One of the values that a row or write may read which may only read rows below BELOW, of blocks in DOMINATORS, and the first HOMES variables: a
// variable, a row, or nothing.
static uint32_t b2g_operand(uint64_t* state, const B2GraphRows* r, uint32_t dominators, uint32_t below, uint32_t homes)
{
    uint32_t v = BUSTER_WF_IR_VAL_NONE;
    for (uint32_t k = 0u; k < 4u && v == BUSTER_WF_IR_VAL_NONE; k += 1u)
    {
        const uint32_t q = b2g_random(state, below + homes);
        if (q >= below)
        {
            v = r->rows + (q - below);
        }
        else if ((dominators >> r->at[q] & 1u) != 0u)
        {
            v = q;
        }
    }
    return v;
}

// The value that phi V takes over its block's edge K.
static uint32_t b2g_phi_arg(const B2GraphRows* r, uint32_t v, uint32_t k)
{
    return r->op[v] != WF_IR_OP_PHI2 ? r->phi_args[wf_ir_aux_lo(r->aux[v].imm_u64) + k] : k == 0u ? r->op0[v] : r->op1[v];
}

static void b2g_set_phi_arg(B2GraphRows* r, uint32_t v, uint32_t k, uint32_t arg)
{
    uint32_t* const place = r->op[v] != WF_IR_OP_PHI2 ? &r->phi_args[wf_ir_aux_lo(r->aux[v].imm_u64) + k] : k == 0u ? &r->op0[v] : &r->op1[v];
    *place = arg;
    r->takes = r->takes || (arg != BUSTER_WF_IR_VAL_NONE && arg >= r->rows);
}

// Rows FROM to TO - 1 become phis of block B, which take nothing yet.
static void b2g_add_phis(B2Graph* g, B2GraphRows* r, uint32_t b, uint32_t from, uint32_t to)
{
    const uint32_t edges = g->blocks[b].pred_count;
    g->blocks[b].inst_off = from;
    g->blocks[b].phi_count = to - from;
    r->phi_blocks[r->phi_block_count] = b;
    r->phi_block_count += to != from ? 1u : 0u;
    for (uint32_t v = from; v < to; v += 1u)
    {
        r->at[v] = b;
        r->op[v] = edges == 2u ? WF_IR_OP_PHI2 : WF_IR_OP_PHI;
        r->aux[v].imm_u64 = wf_ir_aux_pack(r->phi_arg_count, edges);
        r->phi_arg_count += edges != 2u ? edges : 0u;
        for (uint32_t k = 0u; k < edges; k += 1u)
        {
            b2g_set_phi_arg(r, v, k, BUSTER_WF_IR_VAL_NONE);
        }
    }
}

// G's function has the rows and writes of R.
static void b2g_take_rows(B2Graph* g, B2GraphRows* r)
{
    g->fn.inst_count = r->rows;
    g->fn.home_count = r->homes;
    g->fn.home_writes = r->write;
    g->fn.home_write_count = r->writes;
    g->fn.phi_args = r->phi_args;
    g->fn.phi_arg_count = r->phi_arg_count;
}

// Puts X's rows and writes on the blocks of G.
static void b2g_fill_exact(const B2GraphExact* x, B2Graph* g, B2GraphRows* r)
{
    enum
    {
        HOMES = 40,
    };
    const uint32_t phi = x->phi ? 1u : 0u;
    const uint32_t made = x->count - HOMES - phi; // in block 0, and read in block 2
    const uint32_t read = x->late ? made - 1u : made;
    const uint32_t readers = (read + 1u) / 2u;
    const uint32_t first = phi + made;            // the first reader
    const uint32_t written = first + readers;     // what the loop gives variable 0 for its next turn
    memset(r, 0, sizeof(*r));
    r->rows = written + 3u;
    r->homes = HOMES;
    b2g_add_phis(g, r, 1u, 0u, phi);
    for (uint32_t v = phi; v < r->rows; v += 1u)
    {
        const uint32_t k = v - first;
        const bool reader = v >= first && v < written;
        r->at[v] = v < first ? 0u : v <= written ? 2u : v == written + 1u ? 1u : 3u;
        r->op[v] = WF_IR_OP_ADD;
        r->op0[v] = reader ? phi + 2u * k : v == written ? first - 1u : v == written + 1u ? r->rows : v == written + 2u && x->phi ? 0u : BUSTER_WF_IR_VAL_NONE;
        r->op1[v] = reader && 2u * k + 1u < read ? phi + 2u * k + 1u : BUSTER_WF_IR_VAL_NONE;
        r->roots |= v >= first && (v != written || !x->late) ? (B2GraphSet)1u << v : 0u;
    }
    for (uint32_t k = 0u; k < g->blocks[1].pred_count && x->phi; k += 1u)
    {
        const bool back = g->preds[g->blocks[1].pred_off + k] == 2u;
        b2g_set_phi_arg(r, 0u, k, !back ? phi : x->takes ? r->rows + 1u : first);
    }
    r->write[0] = (WfOptHomeWrite){ .home = 0u, .val = written };
    r->write[1] = (WfOptHomeWrite){ .home = 1u, .val = first };
    r->written_in[0] = 2u;
    r->written_in[1] = 2u;
    r->writes = 2u;
    g->blocks[2].hw_count = 2u;
    b2g_take_rows(g, r);
}

// Puts random rows, phis and writes on G's blocks, where SUCCS are the successors of those that can run.
static void b2g_fill(uint64_t* state, B2Graph* g, const uint32_t* succs, B2GraphRows* r)
{
    const uint32_t nb = g->fn.block_count;
    const uint32_t reached = b2g_reach(succs, 31u);
    uint32_t dominators[BUSTER_B2G_BLOCKS] = { 0u };
    uint32_t behind[BUSTER_B2G_BLOCKS] = { 0u };
    for (uint32_t b = 0u; b < nb; b += 1u)
    {
        behind[b] = (reached >> b & 1u) != 0u ? reached & ~b2g_reach(succs, b) : 0u;
        for (uint32_t todo = behind[b]; todo != 0u; todo &= todo - 1u)
        {
            dominators[__builtin_ctz(todo)] |= UINT32_C(1) << b;
        }
    }
    memset(r, 0, sizeof(*r));
    // Half of the functions are among the largest, where a word may not be enough.
    const bool large = b2g_random(state, 2u) == 0u;
    r->rows = BUSTER_B2G_ROWS - b2g_random(state, large ? 8u : BUSTER_B2G_ROWS - 8u);
    r->homes = BUSTER_B2G_HOMES - b2g_random(state, large ? 8u : BUSTER_B2G_HOMES);
    const uint32_t roots = 1u + b2g_random(state, 8u);
    const uint32_t picks = 1u + b2g_random(state, 6u);
    // In a third of the functions phis may take variables, too, and in another there are none.
    const uint32_t phis = b2g_random(state, 3u);
    uint32_t first_row = 0u;
    for (uint32_t b = 1u; b < nb && phis != 0u; b += 1u)
    {
        const uint32_t some = (reached >> b & 1u) != 0u && first_row + 2u < r->rows ? b2g_random(state, 3u) : 0u;
        b2g_add_phis(g, r, b, first_row, first_row + some);
        first_row += some;
    }
    for (uint32_t v = first_row; v < r->rows; v += 1u)
    {
        // Of so many blocks the one that dominates most, since only blocks behind it can read the row.
        uint32_t b = 0u;
        uint32_t most = 0u;
        for (uint32_t k = 0u; k < picks || most == 0u; k += 1u)
        {
            const uint32_t other = b2g_random(state, nb);
            const uint32_t many = (uint32_t)__builtin_popcount(behind[other]);
            b = many > most ? other : b;
            most = many > most ? many : most;
        }
        r->at[v] = b;
        r->op[v] = WF_IR_OP_ADD;
        r->op0[v] = b2g_operand(state, r, dominators[b], v, r->homes);
        r->op1[v] = b2g_operand(state, r, dominators[b], v, r->homes);
        r->roots |= b2g_random(state, roots) == 0u ? (B2GraphSet)1u << v : 0u;
    }
    // What a phi takes over an edge has to be there at the end of the block that the edge comes from. That can be a row behind the phi, in a loop.
    for (uint32_t v = 0u; v < first_row; v += 1u)
    {
        const WfOptBlock* const blk = &g->blocks[r->at[v]];
        for (uint32_t k = 0u; k < blk->pred_count; k += 1u)
        {
            const uint32_t variables = phis == 2u && b2g_random(state, 4u) == 0u ? r->homes : 0u;
            b2g_set_phi_arg(r, v, k, b2g_operand(state, r, dominators[g->preds[blk->pred_off + k]], r->rows, variables));
        }
    }
    // A block's writes stand together, but the blocks can have any order. One that can't run may have some, too.
    const uint32_t first = b2g_random(state, nb);
    for (uint32_t k = 0u; k < nb; k += 1u)
    {
        const uint32_t b = (first + k) % nb;
        const uint32_t home = b2g_random(state, r->homes);
        const uint32_t some = b2g_random(state, 4u);
        g->blocks[b].hw_off = r->writes;
        for (uint32_t j = 0u; j < some && j < r->homes; j += 1u)
        {
            const uint32_t v = b2g_operand(state, r, dominators[b], r->rows, r->homes);
            if (v != BUSTER_WF_IR_VAL_NONE)
            {
                r->write[r->writes] = (WfOptHomeWrite){ .home = (home + j) % r->homes, .val = v };
                r->written_in[r->writes] = b;
                r->writes += 1u;
            }
        }
        g->blocks[b].hw_count = r->writes - g->blocks[b].hw_off;
    }
    b2g_take_rows(g, r);
}

// Block B reads value V, which is needed then. READS has what each block reads and doesn't make.
static void b2g_read(B2GraphRows* r, B2GraphSet* reads, uint32_t b, uint32_t v)
{
    if (v != BUSTER_WF_IR_VAL_NONE)
    {
        const B2GraphSet bit = (B2GraphSet)1u << v;
        r->alive |= bit;
        reads[b] |= v >= r->rows || r->at[v] != b ? bit : 0u;
    }
}

// What is needed and alive by the definitions, until nothing changes: what a needed row reads is needed, and what a write reads whose variable is alive behind
// its block, or taken from there by a needed phi. A value is alive into a block that reads it, or in front of another one, unless the block makes or writes
// it. What a phi takes over an edge is read by the block that the edge comes from, a variable even if that block writes it.
static void b2g_solve(const B2Graph* g, const uint32_t* succs, B2GraphRows* r)
{
    const uint32_t nb = g->fn.block_count;
    const uint32_t reached = b2g_reach(succs, 31u);
    B2GraphSet reads[BUSTER_B2G_BLOCKS] = { 0u };
    B2GraphSet makes[BUSTER_B2G_BLOCKS] = { 0u };
    for (uint32_t v = 0u; v < r->rows; v += 1u)
    {
        makes[r->at[v]] |= (B2GraphSet)1u << v;
    }
    for (uint32_t k = 0u; k < r->writes; k += 1u)
    {
        makes[r->written_in[k]] |= (B2GraphSet)1u << (r->rows + r->write[k].home);
    }
    r->alive = r->roots;
    bool changed = true;
    while (changed)
    {
        const B2GraphSet alive = r->alive;
        B2GraphSet taken[BUSTER_B2G_BLOCKS] = { 0u };
        for (uint32_t v = 0u; v < r->rows; v += 1u)
        {
            const WfOptBlock* const blk = &g->blocks[r->at[v]];
            const bool phi = r->op[v] != WF_IR_OP_ADD;
            const uint32_t from = blk->pred_off;
            for (uint32_t k = 0u; k < (phi ? blk->pred_count : 2u) && (r->alive >> v & 1u) != 0u; k += 1u)
            {
                const uint32_t b = phi ? g->preds[from + k] : r->at[v];
                const uint32_t arg = phi ? b2g_phi_arg(r, v, k) : k == 0u ? r->op0[v] : r->op1[v];
                if ((reached >> b & 1u) != 0u)
                {
                    b2g_read(r, reads, b, arg);
                    taken[b] |= phi && arg != BUSTER_WF_IR_VAL_NONE ? (B2GraphSet)1u << arg : 0u;
                }
            }
        }
        for (uint32_t k = 0u; k < r->writes; k += 1u)
        {
            B2GraphSet behind = taken[r->written_in[k]];
            for (uint32_t to = succs[r->written_in[k]]; to != 0u; to &= to - 1u)
            {
                behind |= r->in[__builtin_ctz(to)];
            }
            if ((behind >> (r->rows + r->write[k].home) & 1u) != 0u)
            {
                r->kept |= UINT64_C(1) << k;
                b2g_read(r, reads, r->written_in[k], r->write[k].val);
            }
        }
        changed = r->alive != alive;
        for (uint32_t b = 0u; b < nb; b += 1u)
        {
            B2GraphSet in = reads[b];
            for (uint32_t to = succs[b]; to != 0u; to &= to - 1u)
            {
                in |= r->in[__builtin_ctz(to)] & ~makes[b];
            }
            changed = changed || in != r->in[b];
            r->in[b] = in;
        }
    }
    for (uint32_t b = 0u; b < nb; b += 1u)
    {
        r->crossing |= reads[b];
    }
}

static uint32_t b2g_count(B2GraphSet set)
{
    return (uint32_t)(__builtin_popcountll((uint64_t)set) + __builtin_popcountll((uint64_t)(set >> 64)));
}

// Whether K-LiveDCE's solution for up to 64 variables, and the solver behind it where a word isn't enough for all values, find what the definitions give for
// random rows, phis and writes on the graph of EDGES, or for EXACT's.
static bool b2g_live_rows(WfOptIrArena* scratch, const B2GraphEdges* edges, uint64_t* state, const B2GraphExact* exact, B2GraphWays* ways)
{
    const size_t saved = scratch->used;
    B2Graph g;
    B2GraphRows r;
    uint32_t succs[BUSTER_B2G_BLOCKS] = { 0u };
    uint32_t order[BUSTER_B2G_BLOCKS];
    uint32_t place[BUSTER_B2G_BLOCKS];
    uint32_t depths[BUSTER_B2G_BLOCKS];
    uint32_t layout[BUSTER_B2G_BLOCKS];
    uint64_t live[4] = { 0u };
    uint32_t uses[BUSTER_B2G_ROWS + BUSTER_B2G_HOMES] = { 0u };
    uint8_t hw_live[BUSTER_B2G_WRITES] = { 0u };
    uint32_t hw_bb[BUSTER_B2G_WRITES] = { 0u };
    uint64_t pairs[BUSTER_B2G_ROWS * 2u + BUSTER_B2G_WRITES + BUSTER_B2G_PHI_ARGS + BUSTER_B2G_BLOCKS * 4u];
    uint32_t wl[BUSTER_B2G_ROWS];
    WfB2SoaXbbAcc xacc = { .up_pairs = pairs };
    WfOptB2FuncOut out = { .live_bits = live, .rpo_order = order, .rpo_num = place, .layout = order };
    WfB2SoaCtx ctx = { .inst_bb = r.at, .use_cnt = uses, .hw_live = hw_live, .hw_bb = hw_bb };
    bool ok = b2g_make(scratch, &g, edges) && wf_b2_compute_rpo(scratch, &g.fn, order, place, &out.rpo_count);
    const bool acyclic = (g.fn.flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
    if (ok && !acyclic)
    {
        out.layout = layout;
        ok = wf_b2_compute_exact_loop_depth(scratch, &g.fn, order, place, out.rpo_count, depths, layout, &ctx.loops);
    }
    B2GraphSet known = 0u;
    if (ok)
    {
        for (uint32_t ri = 0u; ri < out.rpo_count; ri += 1u)
        {
            const WfOptBlock* const blk = &g.blocks[order[ri]];
            for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
            {
                succs[order[ri]] |= UINT32_C(1) << g.succs[blk->succ_off + s];
            }
        }
        if (exact != NULL)
        {
            b2g_fill_exact(exact, &g, &r);
        }
        else
        {
            b2g_fill(state, &g, succs, &r);
        }
        b2g_solve(&g, succs, &r);
        ctx.phi_rpo_blocks = r.phi_blocks;
        ctx.phi_bb_count = r.phi_block_count;
        const WfOptSoAFunc sf = {
            .base_fn = &g.fn,
            .inst_count = r.rows,
            .home_count = r.homes,
            .val_count = r.rows + r.homes,
            .op = r.op,
            .op0 = r.op0,
            .op1 = r.op1,
            .aux = r.aux,
        };
        uint32_t top = 0u;
        for (uint32_t v = 0u; v < r.rows; v += 1u)
        {
            if ((r.roots >> v & 1u) != 0u)
            {
                live[v >> 6] |= UINT64_C(1) << (v & 63u);
                wl[top] = v;
                top += 1u;
            }
        }
        wf_b2_soa_dce_drain_wl(&sf, &g.fn, live, uses, r.at, place, &xacc, wl, top);
        for (uint32_t k = 0u; k < xacc.up_cnt; k += 1u)
        {
            known |= (B2GraphSet)1u << (uint32_t)pairs[k];
        }
        ok = wf_b2_soa_dce_homes_le64(scratch, &sf, &g.fn, &out, &ctx, &xacc, wl);
    }
    const B2GraphSet homes = ok ? (((B2GraphSet)1u << r.homes) - 1u) << r.rows : 0u;
    const bool entries = acyclic || ctx.loops.from != NULL;
    const uint32_t count = b2g_count((ok ? r.crossing : 0u) | homes);
    const uint32_t early = b2g_count(known | homes);
    const char* what = "no memory";
    ways->tried += 1u;
    if (ok)
    {
        const bool alone = entries && !r.takes;
        const bool joined = out.live_in_bits != NULL;
        what = "the wrong way";
        ok = joined == (alone && count <= 64u && r.crossing != 0u) && (exact == NULL || (count == exact->count && early + (exact->late ? 1u : 0u) == count && r.takes == exact->takes));
        ways->joined += joined ? 1u : 0u;
        ways->phis += joined && r.phi_block_count != 0u ? 1u : 0u;
        ways->many += alone && early > 64u ? 1u : 0u;
        ways->late += alone && count > 64u && early <= 64u ? 1u : 0u;
        ways->entries += !entries ? 1u : 0u;
        ways->takes += r.takes ? 1u : 0u;
    }
    if (ok && out.live_in_bits == NULL && xacc.up_cnt != 0u)
    {
        what = "no memory for the other solver";
        ok = wf_b2_soa_live_dataflow(scratch, &g.fn, &ctx, &out, &xacc, r.rows, r.rows + r.homes, 128u, acyclic);
    }
    for (uint32_t k = 0u; k < (ok ? r.writes : 0u) && ok; k += 1u)
    {
        what = "other writes";
        ok = (hw_live[k] != 0u) == ((r.kept >> k & 1u) != 0u);
    }
    if (ok)
    {
        what = "other rows";
        ok = (((B2GraphSet)live[1] << 64 | live[0]) & ~homes) == (r.alive & ~homes);
    }
    for (uint32_t ri = 0u; ri < out.rpo_count && ok; ri += 1u)
    {
        const uint32_t b = order[ri];
        B2GraphSet in = 0u;
        for (uint32_t w = 0u; w < out.live_in_stride_u64; w += 1u)
        {
            for (uint64_t bits = out.live_in_bits[(size_t)b * out.live_in_stride_u64 + w]; bits != 0u; bits &= bits - 1u)
            {
                const uint32_t x = w * 64u + (uint32_t)__builtin_ctzll(bits);
                const uint32_t v = out.live_in_xbb_val[x];
                what = "a value that doesn't know its bit";
                ok = ok && ctx.xbb_id[v] == x;
                in |= (B2GraphSet)1u << v;
            }
        }
        what = ok ? "other values alive into a block" : what;
        ok = ok && in == r.in[b];
    }
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [live rows of graphs]: function %u of %u values, %u from the start: %s\n", ways->tried, count, early, what);
    }
    scratch->used = saved;
    return ok;
}

#define BUSTER_B2GW_WORDS 10u
#define BUSTER_B2GW_ROWS 48u
#define BUSTER_B2GW_HOMES_MAX 528u
#define BUSTER_B2GW_WRITES (BUSTER_B2G_BLOCKS * 4u)
#define BUSTER_B2GW_RANDOM 500u

typedef struct B2WideSet B2WideSet;
struct B2WideSet
{
    uint64_t w[BUSTER_B2GW_WORDS];
};

static void b2gw_set(B2WideSet* s, uint32_t bit)
{
    s->w[bit >> 6] |= UINT64_C(1) << (bit & 63u);
}

static bool b2gw_has(const B2WideSet* s, uint32_t bit)
{
    return ((s->w[bit >> 6] >> (bit & 63u)) & 1u) != 0u;
}

static bool b2gw_eq(const B2WideSet* a, const B2WideSet* b)
{
    uint64_t diff = 0u;
    for (uint32_t i = 0u; i < BUSTER_B2GW_WORDS; i += 1u)
    {
        diff |= a->w[i] ^ b->w[i];
    }
    return diff == 0u;
}

typedef struct B2WideSpec B2WideSpec;
struct B2WideSpec
{
    uint32_t rows;
    uint32_t homes;
    uint32_t writes;
    uint32_t at[BUSTER_B2GW_ROWS + BUSTER_B2GW_HOMES_MAX];
    uint8_t op[BUSTER_B2GW_ROWS];
    uint32_t op0[BUSTER_B2GW_ROWS];
    uint32_t op1[BUSTER_B2GW_ROWS];
    WfOptInstAux aux[BUSTER_B2GW_ROWS];
    uint32_t phi_args[BUSTER_B2G_PHI_ARGS];
    uint32_t phi_arg_count;
    uint32_t phi_blocks[BUSTER_B2G_BLOCKS];
    uint32_t phi_block_count;
    bool takes;
    WfOptHomeWrite write[BUSTER_B2GW_WRITES];
    uint32_t written_in[BUSTER_B2GW_WRITES];
    B2WideSet roots;
    B2WideSet alive;
    B2WideSet in[BUSTER_B2G_BLOCKS];
    uint64_t kept;
};

static uint32_t b2gw_phi_arg(const B2WideSpec* s, uint32_t v, uint32_t k)
{
    return s->op[v] != WF_IR_OP_PHI2 ? s->phi_args[wf_ir_aux_lo(s->aux[v].imm_u64) + k] : k == 0u ? s->op0[v] : s->op1[v];
}

static void b2gw_set_phi_arg(B2WideSpec* s, uint32_t v, uint32_t k, uint32_t arg)
{
    uint32_t* const place = s->op[v] != WF_IR_OP_PHI2 ? &s->phi_args[wf_ir_aux_lo(s->aux[v].imm_u64) + k] : k == 0u ? &s->op0[v] : &s->op1[v];
    *place = arg;
    s->takes = s->takes || (arg != BUSTER_WF_IR_VAL_NONE && arg >= s->rows);
}

static void b2gw_add_phis(B2Graph* g, B2WideSpec* s, uint32_t b, uint32_t from, uint32_t to)
{
    const uint32_t edges = g->blocks[b].pred_count;
    g->blocks[b].inst_off = from;
    g->blocks[b].phi_count = to - from;
    s->phi_blocks[s->phi_block_count] = b;
    s->phi_block_count += to != from ? 1u : 0u;
    for (uint32_t v = from; v < to; v += 1u)
    {
        s->at[v] = b;
        s->op[v] = edges == 2u ? WF_IR_OP_PHI2 : WF_IR_OP_PHI;
        s->aux[v].imm_u64 = wf_ir_aux_pack(s->phi_arg_count, edges);
        s->phi_arg_count += edges != 2u ? edges : 0u;
        for (uint32_t k = 0u; k < edges; k += 1u)
        {
            b2gw_set_phi_arg(s, v, k, BUSTER_WF_IR_VAL_NONE);
        }
    }
}

static void b2gw_add_row(B2WideSpec* s, uint32_t b, uint32_t op0, uint32_t op1, bool root)
{
    const uint32_t v = s->rows;
    s->at[v] = b;
    s->op[v] = WF_IR_OP_ADD;
    s->op0[v] = op0;
    s->op1[v] = op1;
    if (root)
    {
        b2gw_set(&s->roots, v);
    }
    s->rows += 1u;
}

static void b2gw_add_write(B2Graph* g, B2WideSpec* s, uint32_t b, uint32_t home, uint32_t val)
{
    if (g->blocks[b].hw_count == 0u)
    {
        g->blocks[b].hw_off = s->writes;
    }
    s->write[s->writes] = (WfOptHomeWrite){ .home = home, .val = val };
    s->written_in[s->writes] = b;
    s->writes += 1u;
    g->blocks[b].hw_count += 1u;
}

static void b2gw_take_rows(B2Graph* g, B2WideSpec* s)
{
    g->fn.inst_count = s->rows;
    g->fn.home_count = s->homes;
    g->fn.home_writes = s->write;
    g->fn.home_write_count = s->writes;
    g->fn.phi_args = s->phi_args;
    g->fn.phi_arg_count = s->phi_arg_count;
}

static void b2gw_read(B2WideSpec* s, B2WideSet* reads, uint32_t b, uint32_t v)
{
    if (v != BUSTER_WF_IR_VAL_NONE)
    {
        b2gw_set(&s->alive, v);
        if (v >= s->rows || s->at[v] != b)
        {
            b2gw_set(&reads[b], v);
        }
    }
}

// Independent multi-word least fixed point for up to 640 values (rows + wide homes).
static void b2gw_solve(const B2Graph* g, const uint32_t* succs, B2WideSpec* s)
{
    const uint32_t nb = g->fn.block_count;
    const uint32_t reached = b2g_reach(succs, 31u);
    B2WideSet reads[BUSTER_B2G_BLOCKS];
    B2WideSet makes[BUSTER_B2G_BLOCKS];
    memset(reads, 0, sizeof(reads));
    memset(makes, 0, sizeof(makes));
    memset(s->in, 0, sizeof(s->in));
    s->kept = 0u;
    for (uint32_t v = 0u; v < s->rows; v += 1u)
    {
        b2gw_set(&makes[s->at[v]], v);
    }
    for (uint32_t k = 0u; k < s->writes; k += 1u)
    {
        b2gw_set(&makes[s->written_in[k]], s->rows + s->write[k].home);
    }
    s->alive = s->roots;
    bool changed = true;
    while (changed)
    {
        const B2WideSet prev_alive = s->alive;
        B2WideSet taken[BUSTER_B2G_BLOCKS];
        memset(taken, 0, sizeof(taken));
        for (uint32_t v = 0u; v < s->rows; v += 1u)
        {
            if (b2gw_has(&s->alive, v))
            {
                const WfOptBlock* const blk = &g->blocks[s->at[v]];
                const bool phi = s->op[v] != WF_IR_OP_ADD;
                const uint32_t from = blk->pred_off;
                for (uint32_t k = 0u; k < (phi ? blk->pred_count : 2u); k += 1u)
                {
                    const uint32_t b = phi ? g->preds[from + k] : s->at[v];
                    const uint32_t arg = phi ? b2gw_phi_arg(s, v, k) : k == 0u ? s->op0[v] : s->op1[v];
                    if ((reached >> b & 1u) != 0u)
                    {
                        b2gw_read(s, reads, b, arg);
                        if (phi && arg != BUSTER_WF_IR_VAL_NONE)
                        {
                            b2gw_set(&taken[b], arg);
                        }
                    }
                }
            }
        }
        for (uint32_t k = 0u; k < s->writes; k += 1u)
        {
            const uint32_t wb = s->written_in[k];
            const uint32_t hv = s->rows + s->write[k].home;
            bool need = b2gw_has(&taken[wb], hv);
            for (uint32_t to = succs[wb]; to != 0u && !need; to &= to - 1u)
            {
                need = b2gw_has(&s->in[__builtin_ctz(to)], hv);
            }
            if (need)
            {
                s->kept |= UINT64_C(1) << k;
                b2gw_read(s, reads, wb, s->write[k].val);
            }
        }
        changed = !b2gw_eq(&s->alive, &prev_alive);
        for (uint32_t b = 0u; b < nb; b += 1u)
        {
            B2WideSet next = reads[b];
            for (uint32_t to = succs[b]; to != 0u; to &= to - 1u)
            {
                const uint32_t sb = (uint32_t)__builtin_ctz(to);
                for (uint32_t wi = 0u; wi < BUSTER_B2GW_WORDS; wi += 1u)
                {
                    next.w[wi] |= s->in[sb].w[wi] & ~makes[b].w[wi];
                }
            }
            changed = changed || !b2gw_eq(&next, &s->in[b]);
            s->in[b] = next;
        }
    }
}

// Verify wf_b2_soa_dce_homes_fixpoint + wf_b2_soa_live_dataflow against the exact multi-word oracle.
// When INJECT_OOM is set, tighten the arena before every allocation inside the solver to verify clean failure without mutation.
static bool b2gw_check(WfOptIrArena* scratch, const char* name, B2Graph* g, B2WideSpec* s, bool inject_oom)
{
    const size_t saved = scratch->used;
    uint32_t succs[BUSTER_B2G_BLOCKS] = { 0u };
    uint32_t order[BUSTER_B2G_BLOCKS];
    uint32_t place[BUSTER_B2G_BLOCKS];
    uint32_t depths[BUSTER_B2G_BLOCKS];
    uint32_t layout[BUSTER_B2G_BLOCKS];
    uint64_t live[BUSTER_B2GW_WORDS] = { 0u };
    uint32_t uses[BUSTER_B2GW_ROWS + BUSTER_B2GW_HOMES_MAX] = { 0u };
    uint8_t hw_live[BUSTER_B2GW_WRITES] = { 0u };
    uint64_t pairs[BUSTER_B2GW_ROWS * 2u + BUSTER_B2GW_WRITES + BUSTER_B2G_PHI_ARGS + BUSTER_B2G_BLOCKS * 4u];
    uint32_t wl[BUSTER_B2GW_ROWS];
    WfB2SoaXbbAcc xacc = { .up_pairs = pairs };
    WfOptB2FuncOut out = { .live_bits = live, .rpo_order = order, .rpo_num = place, .layout = order };
    WfB2SoaCtx ctx = { .inst_bb = s->at, .use_cnt = uses, .hw_live = hw_live };
    b2gw_take_rows(g, s);
    bool ok = wf_b2_compute_rpo(scratch, &g->fn, order, place, &out.rpo_count);
    const bool acyclic = (g->fn.flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
    if (ok && !acyclic)
    {
        out.layout = layout;
        ok = wf_b2_compute_exact_loop_depth(scratch, &g->fn, order, place, out.rpo_count, depths, layout, &ctx.loops);
    }
    const char* what = "rpo or loops";
    if (ok)
    {
        for (uint32_t ri = 0u; ri < out.rpo_count; ri += 1u)
        {
            const WfOptBlock* const blk = &g->blocks[order[ri]];
            for (uint32_t si = 0u; si < blk->succ_count; si += 1u)
            {
                succs[order[ri]] |= UINT32_C(1) << g->succs[blk->succ_off + si];
            }
        }
        b2gw_solve(g, succs, s);
        ctx.phi_rpo_blocks = s->phi_blocks;
        ctx.phi_bb_count = s->phi_block_count;
        const WfOptSoAFunc sf = {
            .base_fn = &g->fn,
            .inst_count = s->rows,
            .home_count = s->homes,
            .val_count = s->rows + s->homes,
            .op = s->op,
            .op0 = s->op0,
            .op1 = s->op1,
            .aux = s->aux,
        };
        uint32_t top = 0u;
        for (uint32_t v = 0u; v < s->rows; v += 1u)
        {
            if (b2gw_has(&s->roots, v))
            {
                live[v >> 6] |= UINT64_C(1) << (v & 63u);
                wl[top] = v;
                top += 1u;
            }
        }
        wf_b2_soa_dce_drain_wl(&sf, &g->fn, live, uses, s->at, place, &xacc, wl, top);
        if (inject_oom)
        {
            const size_t full_cap = scratch->cap;
            const size_t base_used = scratch->used;
            const uint32_t base_up = xacc.up_cnt;
            uint64_t live_copy[BUSTER_B2GW_WORDS];
            uint32_t uses_copy[BUSTER_B2GW_ROWS + BUSTER_B2GW_HOMES_MAX];
            memcpy(live_copy, live, sizeof(live_copy));
            memcpy(uses_copy, uses, sizeof(uses_copy));
            uint32_t failed = 0u;
            uint32_t passed = 0u;
            for (size_t slack = 0u; slack <= 65536u && ok && passed == 0u; slack += 128u)
            {
                scratch->used = base_used;
                scratch->cap = base_used + slack < full_cap ? base_used + slack : full_cap;
                ctx.home_in = NULL;
                xacc.up_cnt = base_up;
                memset(hw_live, 0, sizeof(hw_live));
                memcpy(live, live_copy, sizeof(live_copy));
                memcpy(uses, uses_copy, sizeof(uses_copy));
                if (wf_b2_soa_dce_homes_fixpoint(scratch, &sf, &g->fn, &out, &ctx, &xacc, wl))
                {
                    passed += 1u;
                }
                else
                {
                    failed += 1u;
                    what = "oom left state mutated";
                    ok = scratch->used == base_used && ctx.home_in == NULL && xacc.up_cnt == base_up;
                    for (uint32_t k = 0u; k < s->writes && ok; k += 1u)
                    {
                        ok = hw_live[k] == 0u;
                    }
                }
            }
            scratch->cap = full_cap;
            scratch->used = base_used;
            ctx.home_in = NULL;
            xacc.up_cnt = base_up;
            memset(hw_live, 0, sizeof(hw_live));
            memcpy(live, live_copy, sizeof(live_copy));
            memcpy(uses, uses_copy, sizeof(uses_copy));
            what = ok ? "oom did not trigger or did not recover" : what;
            ok = ok && failed > 0u && passed > 0u;
        }
        if (ok)
        {
            what = "dce_homes_fixpoint failed";
            ok = wf_b2_soa_dce_homes_fixpoint(scratch, &sf, &g->fn, &out, &ctx, &xacc, wl);
        }
        if (ok)
        {
            const bool want_home_in = ctx.loops.from != NULL && xacc.up_cnt != 0u && !s->takes;
            what = "home_in presence mismatch";
            ok = (ctx.home_in != NULL) == want_home_in;
        }
        if (ok && xacc.up_cnt != 0u)
        {
            const uint32_t vp = (sf.val_count + 63u) & ~63u;
            what = "live_dataflow failed";
            ok = wf_b2_soa_live_dataflow(scratch, &g->fn, &ctx, &out, &xacc, s->rows, sf.val_count, vp, acyclic);
        }
        for (uint32_t k = 0u; k < s->writes && ok; k += 1u)
        {
            what = "live writes differ";
            ok = (hw_live[k] != 0u) == ((s->kept >> k & 1u) != 0u);
        }
        for (uint32_t v = 0u; v < s->rows && ok; v += 1u)
        {
            what = "live rows differ";
            ok = (((live[v >> 6] >> (v & 63u)) & 1u) != 0u) == b2gw_has(&s->alive, v);
        }
        for (uint32_t ri = 0u; ri < out.rpo_count && ok; ri += 1u)
        {
            const uint32_t b = order[ri];
            B2WideSet actual;
            memset(&actual, 0, sizeof(actual));
            if (xacc.up_cnt != 0u)
            {
                for (uint32_t wi = 0u; wi < out.live_in_stride_u64; wi += 1u)
                {
                    for (uint64_t bits = out.live_in_bits[(size_t)b * out.live_in_stride_u64 + wi]; bits != 0u; bits &= bits - 1u)
                    {
                        const uint32_t x = wi * 64u + (uint32_t)__builtin_ctzll(bits);
                        const uint32_t v = out.live_in_xbb_val[x];
                        what = "xbb_id mismatch";
                        ok = ok && ctx.xbb_id[v] == x;
                        b2gw_set(&actual, v);
                    }
                }
            }
            what = ok ? "live-in set differs" : what;
            ok = ok && b2gw_eq(&actual, &s->in[b]);
        }
    }
    if (!ok)
    {
        fprintf(stderr, "SELF-TEST FAIL [wide homes]: %s (homes=%u): %s\n", name, s->homes, what);
    }
    scratch->used = saved;
    return ok;
}

static bool b2gw_parse_edges(const char* text, B2GraphEdges* edges)
{
    memset(edges, 0, sizeof(*edges));
    edges->blocks = 1u;
    for (const char* p = text; *p != '\0'; p += 1)
    {
        const uint32_t b = edges->blocks - 1u;
        if (*p == '/')
        {
            edges->blocks += 1u;
        }
        else
        {
            edges->to[b][edges->count[b]] = (uint8_t)(*p - '0');
            edges->count[b] = (uint8_t)(edges->count[b] + 1u);
        }
    }
    return edges->blocks <= BUSTER_B2G_BLOCKS;
}

// Hand-crafted wide-home graph topologies testing transparent routing, late reads, loops, unreachable preds,
// irreducible cycles, direct home phis, and allocation failure across 64/65/512/513 homes (#5620 W9).
static bool b2gw_run_case(WfOptIrArena* scratch, uint32_t kind, uint32_t homes)
{
    static const char* const names[] = {
        "transparent fork and join with equal writer",
        "transparent join with unequal writers",
        "late reads in bypassed and retained blocks",
        "direct self-loop with written and invariant homes",
        "bypassed-tail loop with backedge routed to header",
        "3-level nested loops with outer/mid/inner writes and invariants",
        "unreachable predecessor first in pred list",
        "irreducible cycle with two entries",
        "direct home phi input fallback",
        "zero-loop acyclic diamond",
    };
    static const char* const cfgs[] = {
        "12/3/3/4/",
        "12/3/3/4/",
        "1/2/3/4/",
        "1/12/",
        "1/23/1/",
        "1/2/35/42/3/16/",
        "2/23/34/2/",
        "12/2/13/",
        "1/23/1/",
        "12/3/3/",
    };
    B2GraphEdges edges;
    B2Graph g;
    B2WideSpec s;
    memset(&s, 0, sizeof(s));
    s.homes = homes;
    const uint32_t h_hi = homes - 1u;
    const uint32_t h_mid = homes > 64u ? 64u : 63u;
    const uint32_t h_lo = 0u;
    const uint32_t h_dead = 1u;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    bool ok = b2gw_parse_edges(cfgs[kind], &edges) && b2g_make(scratch, &g, &edges);
    if (ok)
    {
        if (kind == 0u)
        {
            // Equal writer fork/join: bb0 writes h_lo, h_hi, h_dead; bb0 itself reads h_dead (must not wake its own write);
            // bypassed join bb3 reads h_lo and h_hi (must go to needed[route[0]] and wake bb0's writes).
            b2gw_add_row(&s, 0u, none, none, false);
            b2gw_add_row(&s, 0u, s.rows + 1u + h_dead, none, true);
            b2gw_add_row(&s, 3u, s.rows + h_lo, s.rows + h_hi, true);
            s.op0[1] = s.rows + h_dead;
            s.op0[2] = s.rows + h_lo;
            s.op1[2] = s.rows + h_hi;
            b2gw_add_write(&g, &s, 0u, h_lo, 0u);
            b2gw_add_write(&g, &s, 0u, h_hi, 0u);
            b2gw_add_write(&g, &s, 0u, h_dead, 0u);
        }
        else if (kind == 1u)
        {
            // Unequal writers at join bb3: bb0 writes h_lo, h_hi; bb1 writes h_lo, h_mid; bb2 writes none.
            // Reading h_lo in bb3 wakes both bb1's write and bb0's write via bb2.
            b2gw_add_row(&s, 0u, none, none, false);
            b2gw_add_row(&s, 1u, none, none, false);
            b2gw_add_row(&s, 3u, 0u, 0u, true);
            b2gw_add_row(&s, 3u, 0u, none, true);
            s.op0[2] = s.rows + h_lo;
            s.op1[2] = s.rows + h_mid;
            s.op0[3] = s.rows + h_hi;
            b2gw_add_write(&g, &s, 0u, h_lo, 0u);
            b2gw_add_write(&g, &s, 0u, h_hi, 0u);
            b2gw_add_write(&g, &s, 1u, h_lo, 1u);
            b2gw_add_write(&g, &s, 1u, h_mid, 1u);
        }
        else if (kind == 2u)
        {
            // Chain 0 -> 1 -> 2 -> 3 -> 4 where bb2 is bypassed to bb1.
            // Root in bb4 reads h_lo -> wakes bb3's write -> drains row in bb2 reading h_hi (late read in bypassed block)
            // -> wakes bb1's write of h_hi -> drains row in bb1 reading h_mid (late read in retained block) -> wakes bb0's write.
            b2gw_add_row(&s, 0u, none, none, false); // r0: value for bb0 write of h_mid
            b2gw_add_row(&s, 1u, 0u, none, false);   // r1: reads h_mid in retained bb1
            b2gw_add_row(&s, 2u, 0u, none, false);   // r2: reads h_hi in bypassed bb2
            b2gw_add_row(&s, 3u, 2u, none, false);   // r3: value for bb3 write of h_lo
            b2gw_add_row(&s, 4u, 0u, none, true);    // r4: root reading h_lo
            b2gw_add_row(&s, 1u, 0u, none, false);   // r5: dead value for bb1 dead write
            s.op0[1] = s.rows + h_mid;
            s.op0[2] = s.rows + h_hi;
            s.op0[4] = s.rows + h_lo;
            s.op0[5] = s.rows + h_dead;
            b2gw_add_write(&g, &s, 0u, h_mid, 0u);
            b2gw_add_write(&g, &s, 1u, h_hi, 1u);
            b2gw_add_write(&g, &s, 1u, h_dead, 5u);
            b2gw_add_write(&g, &s, 3u, h_lo, 3u);
        }
        else if (kind == 3u)
        {
            // Self-loop 0 -> 1, 1 -> 1, 2: h_lo written in 0 and 1, h_hi written only in 0, both read in 1.
            b2gw_add_row(&s, 0u, none, none, false);
            b2gw_add_row(&s, 1u, 0u, 0u, true);
            b2gw_add_row(&s, 1u, none, none, false);
            s.op0[1] = s.rows + h_lo;
            s.op1[1] = s.rows + h_hi;
            b2gw_add_write(&g, &s, 0u, h_lo, 0u);
            b2gw_add_write(&g, &s, 0u, h_hi, 0u);
            b2gw_add_write(&g, &s, 1u, h_lo, 2u);
            b2gw_add_write(&g, &s, 1u, h_dead, 2u);
        }
        else if (kind == 4u)
        {
            // Bypassed-tail loop 0 -> 1 -> 2 -> 1, 1 -> 3: bb2 has no writes (route[2] == route[1], backedge has dst == rid).
            b2gw_add_row(&s, 0u, none, none, false);
            b2gw_add_row(&s, 1u, 0u, 0u, true);
            b2gw_add_row(&s, 2u, 0u, none, true);
            s.op0[1] = s.rows + h_lo;
            s.op1[1] = s.rows + h_hi;
            s.op0[2] = s.rows + h_mid;
            b2gw_add_write(&g, &s, 0u, h_lo, 0u);
            b2gw_add_write(&g, &s, 0u, h_hi, 0u);
            b2gw_add_write(&g, &s, 0u, h_mid, 0u);
            b2gw_add_write(&g, &s, 1u, h_lo, 0u);
            b2gw_add_write(&g, &s, 1u, h_mid, 0u);
        }
        else if (kind == 5u)
        {
            // 3-level nested loops with header exits: 0 -> 1 -> 2 -> 3 -> 4 -> 3; 3 -> 2; 2 -> 5 -> 1, 6.
            // Inner latch bb4 exits only via backedge to bb3, so h_outer_inv (bb1) and h_mid_inv (bb2)
            // reach bb4 strictly through header inheritance while h_outer_killed (written in bb5) is masked out.
            const uint32_t h_outer_inv = h_hi;
            const uint32_t h_outer_killed = homes - 2u;
            const uint32_t h_mid_inv = 63u;
            const uint32_t h_inner_wr = 0u;
            b2gw_add_row(&s, 0u, none, none, false);
            b2gw_add_row(&s, 1u, 0u, 0u, true);
            b2gw_add_row(&s, 2u, 0u, none, true);
            b2gw_add_row(&s, 3u, 0u, none, true);
            s.op0[1] = s.rows + h_outer_inv;
            s.op1[1] = s.rows + h_outer_killed;
            s.op0[2] = s.rows + h_mid_inv;
            s.op0[3] = s.rows + h_inner_wr;
            b2gw_add_write(&g, &s, 0u, h_outer_inv, 0u);
            b2gw_add_write(&g, &s, 0u, h_outer_killed, 0u);
            b2gw_add_write(&g, &s, 0u, h_mid_inv, 0u);
            b2gw_add_write(&g, &s, 0u, h_inner_wr, 0u);
            b2gw_add_write(&g, &s, 0u, h_dead, 0u);
            b2gw_add_write(&g, &s, 1u, h_dead, 0u);
            b2gw_add_write(&g, &s, 4u, h_inner_wr, 0u);
            b2gw_add_write(&g, &s, 5u, h_outer_killed, 0u);
            b2gw_add_write(&g, &s, 5u, h_mid_inv, 0u);
            b2gw_add_write(&g, &s, 5u, h_dead, 0u);
        }
        else if (kind == 6u)
        {
            // Unreachable block 1 is the first pred of block 3 (bypassable) and second pred of loop header 2.
            b2gw_add_row(&s, 0u, none, none, false);
            b2gw_add_row(&s, 2u, 0u, 0u, true);
            b2gw_add_row(&s, 3u, 0u, none, true);
            s.op0[1] = s.rows + h_lo;
            s.op1[1] = s.rows + h_hi;
            s.op0[2] = s.rows + h_mid;
            b2gw_add_write(&g, &s, 0u, h_lo, 0u);
            b2gw_add_write(&g, &s, 0u, h_hi, 0u);
            b2gw_add_write(&g, &s, 0u, h_mid, 0u);
            b2gw_add_write(&g, &s, 1u, h_hi, 0u);
            b2gw_add_write(&g, &s, 2u, h_lo, 0u);
        }
        else if (kind == 7u)
        {
            // Irreducible cycle 0 -> 1, 2; 1 -> 2; 2 -> 1, 3.
            b2gw_add_row(&s, 0u, none, none, false);
            b2gw_add_row(&s, 1u, 0u, none, true);
            b2gw_add_row(&s, 2u, 0u, none, true);
            b2gw_add_row(&s, 3u, 0u, none, true);
            s.op0[1] = s.rows + h_lo;
            s.op0[2] = s.rows + h_hi;
            s.op0[3] = s.rows + h_mid;
            b2gw_add_write(&g, &s, 0u, h_lo, 0u);
            b2gw_add_write(&g, &s, 0u, h_hi, 0u);
            b2gw_add_write(&g, &s, 1u, h_mid, 0u);
            b2gw_add_write(&g, &s, 2u, h_lo, 0u);
        }
        else if (kind == 8u)
        {
            // Direct home phi input in loop header 1 (forces fallback to stock solver).
            b2gw_add_phis(&g, &s, 1u, 0u, 1u);
            s.rows = 1u;
            b2gw_add_row(&s, 0u, none, none, false);
            b2gw_add_row(&s, 3u, 0u, none, true);
            for (uint32_t k = 0u; k < g.blocks[1].pred_count; k += 1u)
            {
                const bool back = g.preds[g.blocks[1].pred_off + k] == 2u;
                b2gw_set_phi_arg(&s, 0u, k, back ? s.rows + h_hi : 1u);
            }
            b2gw_add_write(&g, &s, 2u, h_hi, 1u);
            b2gw_add_write(&g, &s, 2u, h_dead, 1u);
        }
        else
        {
            // Zero-loop acyclic diamond 0 -> 1, 2; 1 -> 3; 2 -> 3.
            b2gw_add_row(&s, 0u, none, none, false);
            b2gw_add_row(&s, 3u, 0u, 0u, true);
            s.op0[1] = s.rows + h_lo;
            s.op1[1] = s.rows + h_hi;
            b2gw_add_write(&g, &s, 0u, h_lo, 0u);
            b2gw_add_write(&g, &s, 0u, h_hi, 0u);
            b2gw_add_write(&g, &s, 1u, h_hi, 0u);
        }
        const bool inject_oom = kind == 5u && homes == 513u;
        ok = b2gw_check(scratch, names[kind], &g, &s, inject_oom);
    }
    return ok;
}

// Random wide-home graph exercising >64 and >512 homes with sparse active indices across all ZMM lanes.
static bool b2gw_run_random(WfOptIrArena* scratch, uint64_t* state, uint32_t homes)
{
    B2GraphEdges edges;
    B2Graph g;
    B2WideSpec s;
    b2g_grow(state, &edges);
    memset(&s, 0, sizeof(s));
    s.homes = homes;
    bool ok = b2g_make(scratch, &g, &edges);
    if (ok)
    {
        const uint32_t nb = g.fn.block_count;
        uint32_t succs[BUSTER_B2G_BLOCKS] = { 0u };
        for (uint32_t b = 0u; b < nb; b += 1u)
        {
            for (uint32_t k = 0u; k < g.blocks[b].succ_count; k += 1u)
            {
                succs[b] |= UINT32_C(1) << g.succs[g.blocks[b].succ_off + k];
            }
        }
        const uint32_t reached = b2g_reach(succs, 31u);
        uint32_t dom[BUSTER_B2G_BLOCKS] = { 0u };
        for (uint32_t b = 0u; b < nb; b += 1u)
        {
            const uint32_t behind = (reached >> b & 1u) != 0u ? reached & ~b2g_reach(succs, b) : 0u;
            for (uint32_t todo = behind; todo != 0u; todo &= todo - 1u)
            {
                dom[__builtin_ctz(todo)] |= UINT32_C(1) << b;
            }
        }
        // Pick 12 active home indices spanning low, 63/64, and high (511/512) words.
        uint32_t active[12];
        active[0] = 0u;
        active[1] = 1u;
        active[2] = 63u;
        active[3] = homes > 64u ? 64u : 62u;
        active[4] = homes - 1u;
        active[5] = homes - 2u;
        for (uint32_t i = 6u; i < 12u; i += 1u)
        {
            active[i] = b2g_random(state, homes);
        }
        const uint32_t nrows = 16u + b2g_random(state, BUSTER_B2GW_ROWS - 16u);
        s.rows = nrows;
        const uint32_t phi_mode = b2g_random(state, 5u);
        uint32_t first_row = 0u;
        for (uint32_t b = 1u; b < nb && phi_mode != 0u; b += 1u)
        {
            const uint32_t some = (reached >> b & 1u) != 0u && g.blocks[b].pred_count > 0u && first_row + 2u < nrows ? b2g_random(state, 2u) : 0u;
            if (some != 0u)
            {
                b2gw_add_phis(&g, &s, b, first_row, first_row + some);
                first_row += some;
            }
        }
        for (uint32_t v = first_row; v < nrows; v += 1u)
        {
            uint32_t b = b2g_random(state, nb);
            if ((reached >> b & 1u) == 0u)
            {
                b = 0u;
            }
            s.at[v] = b;
            s.op[v] = WF_IR_OP_ADD;
            uint32_t ops[2] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
            for (uint32_t j = 0u; j < 2u; j += 1u)
            {
                const uint32_t pick = b2g_random(state, 3u);
                if (pick == 0u)
                {
                    ops[j] = nrows + active[b2g_random(state, 12u)];
                }
                else if (pick == 1u && v > 0u)
                {
                    const uint32_t cand = b2g_random(state, v);
                    if ((dom[b] >> s.at[cand] & 1u) != 0u)
                    {
                        ops[j] = cand;
                    }
                }
            }
            s.op0[v] = ops[0];
            s.op1[v] = ops[1];
            if (b2g_random(state, 5u) == 0u)
            {
                b2gw_set(&s.roots, v);
            }
        }
        for (uint32_t v = 0u; v < first_row; v += 1u)
        {
            const WfOptBlock* const blk = &g.blocks[s.at[v]];
            for (uint32_t k = 0u; k < blk->pred_count; k += 1u)
            {
                const uint32_t pr = g.preds[blk->pred_off + k];
                uint32_t arg = BUSTER_WF_IR_VAL_NONE;
                if (phi_mode == 4u && b2g_random(state, 3u) == 0u)
                {
                    arg = nrows + active[b2g_random(state, 12u)];
                }
                else
                {
                    const uint32_t cand = b2g_random(state, nrows);
                    if ((dom[pr] >> s.at[cand] & 1u) != 0u)
                    {
                        arg = cand;
                    }
                }
                b2gw_set_phi_arg(&s, v, k, arg);
            }
        }
        for (uint32_t b = 0u; b < nb; b += 1u)
        {
            // Leave roughly half of blocks write-free so transparent routing runs often.
            const uint32_t some = b2g_random(state, 2u) == 0u ? 0u : 1u + b2g_random(state, 3u);
            uint32_t used_mask = 0u;
            for (uint32_t j = 0u; j < some && s.writes < BUSTER_B2GW_WRITES; j += 1u)
            {
                const uint32_t slot = b2g_random(state, 12u);
                if ((used_mask >> slot & 1u) == 0u)
                {
                    used_mask |= UINT32_C(1) << slot;
                    uint32_t val = nrows + active[b2g_random(state, 12u)];
                    if (b2g_random(state, 2u) == 0u)
                    {
                        const uint32_t cand = b2g_random(state, nrows);
                        if ((dom[b] >> s.at[cand] & 1u) != 0u)
                        {
                            val = cand;
                        }
                    }
                    b2gw_add_write(&g, &s, b, active[slot], val);
                }
            }
        }
        ok = b2gw_check(scratch, "random wide graph", &g, &s, false);
    }
    return ok;
}

static bool b2g_run_wide_homes(WfOptIrArena* scratch, bool quiet)
{
    static const uint32_t boundaries[] = { 64u, 65u, 512u, 513u };
    static const uint32_t rand_homes[] = { 64u, 65u, 70u, 512u, 513u, 520u };
    bool ok = true;
    for (uint32_t kind = 0u; kind < 10u && ok; kind += 1u)
    {
        for (uint32_t bi = 0u; bi < sizeof(boundaries) / sizeof(boundaries[0]) && ok; bi += 1u)
        {
            ok = b2gw_run_case(scratch, kind, boundaries[bi]);
        }
    }
    uint64_t state = UINT64_C(0x5620000956200009);
    for (uint32_t k = 0u; k < BUSTER_B2GW_RANDOM && ok; k += 1u)
    {
        ok = b2gw_run_random(scratch, &state, rand_homes[k % (sizeof(rand_homes) / sizeof(rand_homes[0]))]);
    }
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: wide-home solver matches fixed point on 40 boundary cases (64/65/512/513 homes, joins, late reads, nested loops, OOM) and %u random graphs\n",
               BUSTER_B2GW_RANDOM);
    }
    return ok;
}

static bool b2_run_graphs(bool quiet)
{
    static const uint32_t nests[] = { 1u, 2u, 3u, 7u, 25u, 26u, 64u, 65u, 200u, 1000u };
    WfOptIrArena scratch;
    B2GraphTally tally;
    memset(&scratch, 0, sizeof(scratch));
    memset(&tally, 0, sizeof(tally));
    uint64_t tried = 0u;
    bool ok = wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20) && b2g_live_phi(false) && b2g_live_phi(true);
    for (uint32_t k = 0u; k < 8u && ok; k += 1u)
    {
        ok = b2g_live_strips(&scratch, (k & 1u) != 0u, (k & 2u) != 0u ? 514u : 64u, (k & 4u) != 0u);
    }
    if (ok)
    {
        ok = b2g_run_wide_homes(&scratch, quiet);
    }
    for (uint32_t c = 0u; c < sizeof(b2g_cases) / sizeof(b2g_cases[0]) && ok; c += 1u)
    {
        ok = b2g_try_case(&scratch, &b2g_cases[c], &tally);
        tried += 1u;
    }
    for (uint32_t blocks = 1u; blocks <= 4u && ok; blocks += 1u)
    {
        ok = b2g_try_all(&scratch, blocks, 0u, 1u, &tally, &tried);
    }
    uint64_t state = UINT64_C(0x5620562056205620);
    for (uint32_t k = 0u; k < BUSTER_B2G_RANDOM && ok; k += 1u)
    {
        B2GraphEdges edges;
        b2g_grow(&state, &edges);
        ok = b2g_try(&scratch, &edges, &tally);
        tried += 1u;
    }
    for (uint32_t k = 0u; k < 8u * sizeof(nests) / sizeof(nests[0]) && ok; k += 1u)
    {
        const uint32_t nest = nests[k / 8u];
        ok = b2g_try_nest(&scratch, nest, k % 2u == 0u ? 1u : nest, &state);
    }
    B2GraphWays ways = { 0u };
    for (uint32_t k = 0u; k < 18u && ok; k += 1u)
    {
        const B2GraphEdges loop = { .blocks = 4u, .count = { 1u, 1u, 2u, 0u }, .to = { { 1u }, { 2u }, { 1u, 3u } } };
        const B2GraphExact exact = { .count = 63u + k % 3u, .late = (k / 3u & 1u) != 0u, .phi = k >= 6u, .takes = k >= 12u };
        ok = b2g_live_rows(&scratch, &loop, NULL, &exact, &ways);
    }
    for (uint32_t k = 0u; k < BUSTER_B2G_FUNCS && ok; k += 1u)
    {
        B2GraphEdges edges;
        b2g_grow(&state, &edges);
        ok = b2g_live_rows(&scratch, &edges, &state, NULL, &ways);
    }
    if (ok && (ways.phis < 5000u || ways.joined - ways.phis < 5000u || ways.many < 200u || ways.late < 100u || ways.entries < 1000u || ways.takes < 1000u))
    {
        fprintf(stderr, "SELF-TEST FAIL [live rows of graphs]: %u functions in one word, %u of them with phis, %u with too many values, %u only later, %u with two entries, and %u whose phis take variables\n",
                ways.joined, ways.phis, ways.many, ways.late, ways.entries, ways.takes);
        ok = false;
    }
    // Without graphs of both kinds the comparison would show nothing. B1's flag only spares the sweep a function that it would refuse.
    if (ok && (tally.swept < 50000u || tally.refused < 1000u || tally.flagged != 0u))
    {
        fprintf(stderr, "SELF-TEST FAIL [loops of graphs]: %u graphs were swept, %u only refused, and %u flagged that could be swept\n", tally.swept, tally.refused, tally.flagged);
        ok = false;
    }
    wf_opt_ir_arena_destroy(&scratch);
    if (ok && !quiet)
    {
        printf("[SELF-TEST B2-SoA] PASS: live-ins match the fixed point for SSA and home phi inputs, and homes 0 and 64 survive at widths 64 and 514\n");
        printf("[SELF-TEST B2-SoA] PASS: what is needed and alive of random rows and variables on graphs: %u functions in one word, %u of them with phis, %u with too many values, %u only later, %u with two entries, and %u whose phis take variables\n",
               ways.joined, ways.phis, ways.many, ways.late, ways.entries, ways.takes);
        printf("[SELF-TEST B2-SoA] PASS: the loops of %lu graphs: %u found in one sweep, %u that the sweep refuses though B1 doesn't flag them, and nests of up to 1,000 loops\n",
               (unsigned long)tried, tally.swept, tally.refused);
    }
    return ok;
}
