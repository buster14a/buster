// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Twins of the generated functions that have phis (#5601). In X_homes, homes take the phis' place: each predecessor of a phi's
// block writes the phi's argument to its home, and the rows that used the phi read the home, or a copy of it where the home
// may have been written again. Every second twin keeps about a quarter of its phis. One more home is written by every block and never read. X_rebuilt is the SSA form that
// wf_opt_homes_to_ssa makes of X_homes for the vectorizers. Both must do what X does. They are printed and parsed with the other
// functions, so whatever runs those runs these too. Behind each function comes its twin with wide values
// (tests/compiler/opt/b2_exec_wide.c).
// tests/compiler/opt/b2_exec.c includes this file.
#pragma once

#define BUSTER_B2X_NONE UINT32_MAX

typedef struct B2xTwin B2xTwin;
struct B2xTwin
{
    const WfOptFunc* fn;
    uint32_t* block; // each row's
    uint32_t* home;  // each row's, if it is a phi that gets one
    uint32_t* row;   // each row's number in the twin; a phi's with a home is its copy's, if it has one
    uint8_t* copied; // whether a phi's home needs a copy, at the head of its block
    uint8_t* stale;  // for a block with phis and another block: whether the first's homes may have been written again there
    uint64_t seed;
    uint32_t homes;
    uint32_t rows;
    bool mixed;    // some phis stay
    bool counting; // the first walk only finds the copies
};

static void* b2x_twin_alloc(WfOptIrArena* arena, size_t count, size_t size, bool* ok)
{
    void* const p = wf_opt_ir_arena_zalloc(arena, (count + 1u) * size, 64u);
    *ok = *ok && p != NULL;
    return p;
}

// Marks the blocks that run after a write to block B's homes without B in between: what a predecessor's other edges reach.
static void b2x_twin_stale(B2xTwin* t, uint32_t b, uint32_t* work)
{
    const WfOptFunc* const fn = t->fn;
    uint8_t* const stale = t->stale + (size_t)b * fn->block_count;
    uint32_t top = 0u;
    for (uint32_t k = 0u; k < fn->blocks[b].pred_count; k += 1u)
    {
        work[top] = fn->preds[fn->blocks[b].pred_off + k];
        top += 1u;
    }
    while (top != 0u)
    {
        top -= 1u;
        const WfOptBlock* const from = &fn->blocks[work[top]];
        for (uint32_t k = 0u; k < from->succ_count; k += 1u)
        {
            const uint32_t to = fn->succs[from->succ_off + k];
            if (to != b && stale[to] == 0u)
            {
                stale[to] = 1u;
                work[top] = to;
                top += 1u;
            }
        }
    }
}

// Value V of the function, as its use SALT in block B reads it in the twin.
static uint32_t b2x_twin_value(B2xTwin* t, uint32_t v, uint32_t b, uint32_t salt)
{
    const WfOptFunc* const fn = t->fn;
    uint32_t result = v;
    if (v < fn->inst_count && t->home[v] != BUSTER_B2X_NONE)
    {
        const uint32_t from = t->block[v];
        const bool fresh = b == from || t->stale[(size_t)from * fn->block_count + b] == 0u;
        const uint64_t dice = (t->seed ^ ((uint64_t)salt * 8191u + v)) * UINT64_C(0x9E3779B97F4A7C15);
        const bool direct = fresh && (dice >> 61) != 0u; // seven of eight
        t->copied[v] |= direct ? 0u : 1u;
        result = direct ? t->rows + t->home[v] : t->row[v];
    }
    else if (v < fn->inst_count)
    {
        result = t->row[v];
    }
    return result;
}

// The operands of row I, whose copy in the twin is TO, and the call's or phi's arguments in ARGS and PHI_ARGS.
static void b2x_twin_operands(B2xTwin* t, uint32_t i, WfOptInst* to, uint32_t* call_args, uint32_t* phi_args)
{
    const WfOptFunc* const fn = t->fn;
    const WfOptInst* const from = &fn->insts[i];
    const uint32_t b = t->block[i];
    const uint32_t lo = wf_ir_aux_lo(fn->aux[i].imm_u64);
    const uint32_t hi = wf_ir_aux_hi(fn->aux[i].imm_u64);
    const uint32_t* const preds = fn->preds + fn->blocks[b].pred_off;
    // A phi's argument is read behind the predecessor's writes. If those change its home, only a copy has the old value, and a
    // predecessor of the home's block is stale for this.
    if (from->op == WF_IR_OP_PHI || from->op == WF_IR_OP_PHI2)
    {
        for (uint32_t k = 0u; k < (from->op == WF_IR_OP_PHI2 ? 2u : hi); k += 1u)
        {
            uint32_t* const arg = from->op == WF_IR_OP_PHI ? &phi_args[lo + k] : k == 0u ? &to->op0 : &to->op1;
            const uint32_t v = from->op == WF_IR_OP_PHI ? fn->phi_args[lo + k] : k == 0u ? from->op0 : from->op1;
            bool written = false;
            if (v < fn->inst_count && t->home[v] != BUSTER_B2X_NONE)
            {
                const WfOptBlock* const of = &fn->blocks[t->block[v]];
                for (uint32_t p = 0u; p < of->pred_count; p += 1u)
                {
                    written = written || fn->preds[of->pred_off + p] == preds[k];
                }
            }
            if (written)
            {
                t->copied[v] = 1u;
                *arg = t->row[v];
            }
            else
            {
                *arg = b2x_twin_value(t, v, preds[k], i * 4u + k);
            }
        }
    }
    else
    {
        const bool optional = from->op == WF_IR_OP_RET || from->op == WF_IR_OP_ALLOCA || from->op == WF_IR_OP_CALL_IND;
        const bool calls = from->op == WF_IR_OP_CALL || from->op == WF_IR_OP_CALL_IND || from->op == WF_IR_OP_SYSCALL;
        const uint32_t count = optional ? 1u : calls ? 0u : wf_b2_ir_std_op_count(from->op);
        to->op0 = count > 0u ? b2x_twin_value(t, from->op0, b, i * 4u) : from->op0;
        to->op1 = count > 1u ? b2x_twin_value(t, from->op1, b, i * 4u + 1u) : from->op1;
        to->op2 = count > 2u ? b2x_twin_value(t, from->op2, b, i * 4u + 2u) : from->op2;
        for (uint32_t k = 0u; calls && k < hi; k += 1u)
        {
            call_args[lo + k] = b2x_twin_value(t, fn->call_args[lo + k], b, (fn->inst_count + lo + k) * 4u);
        }
    }
}

// Phi I's argument for its block's predecessor K.
static uint32_t b2x_twin_phi_arg(const WfOptFunc* fn, uint32_t i, uint32_t k)
{
    return fn->insts[i].op == WF_IR_OP_PHI ? fn->phi_args[wf_ir_aux_lo(fn->aux[i].imm_u64) + k] : k == 0u ? fn->insts[i].op0 : fn->insts[i].op1;
}

// Block P's writes, from TO on: to each home of each block that P leads to, its phi's argument, and to the last home, which
// nothing reads, what the first one gets or has. That write comes first or last. Returns how many.
static uint32_t b2x_twin_writes(B2xTwin* t, uint32_t p, WfOptHomeWrite* to)
{
    const WfOptFunc* const fn = t->fn;
    const uint32_t unread = (p & 1u) != 0u ? 0u : UINT32_MAX;
    uint32_t first = t->rows;
    uint32_t count = unread == 0u ? 1u : 0u;
    for (uint32_t s = 0u; s < fn->blocks[p].succ_count; s += 1u)
    {
        const WfOptBlock* const b = &fn->blocks[fn->succs[fn->blocks[p].succ_off + s]];
        for (uint32_t k = 0u; k < b->pred_count; k += 1u)
        {
            for (uint32_t i = b->inst_off; i < b->inst_off + b->phi_count && fn->preds[b->pred_off + k] == p; i += 1u)
            {
                if (t->home[i] != BUSTER_B2X_NONE)
                {
                    to[count].home = t->home[i];
                    to[count].val = b2x_twin_value(t, b2x_twin_phi_arg(fn, i, k), p, i * 4u + k);
                    first = t->home[i] == 0u ? to[count].val : first;
                    count += 1u;
                }
            }
        }
    }
    to[unread == 0u ? 0u : count] = (WfOptHomeWrite){ t->homes, first };
    return count + (unread == 0u ? 0u : 1u);
}

// Which phis get a home: those of a block that no other leads to twice, since the two edges could need two values. In a mixed
// twin some don't, but the first one does.
static void b2x_twin_homes(B2xTwin* t, uint32_t* work)
{
    const WfOptFunc* const fn = t->fn;
    for (uint32_t b = 0u; b < fn->block_count; b += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[b];
        bool twice = false;
        for (uint32_t k = 0u; k < blk->pred_count * blk->pred_count; k += 1u)
        {
            const uint32_t x = k / blk->pred_count;
            const uint32_t y = k % blk->pred_count;
            twice = twice || (x < y && fn->preds[blk->pred_off + x] == fn->preds[blk->pred_off + y]);
        }
        for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
        {
            const uint64_t dice = (t->seed + i) * UINT64_C(0x9E3779B97F4A7C15);
            const bool stays = twice || (t->mixed && t->homes != 0u && (dice >> 62) == 0u);
            const bool homed = i < blk->inst_off + blk->phi_count && !stays;
            t->block[i] = b;
            t->home[i] = homed ? t->homes : BUSTER_B2X_NONE;
            t->homes += homed ? 1u : 0u;
        }
        if (blk->phi_count != 0u && !twice)
        {
            b2x_twin_stale(t, b, work);
        }
    }
}

// Makes TO of FN, which shares what doesn't change. False when there is no phi to replace, or no memory.
static bool b2x_twin(const WfOptFunc* fn, uint64_t seed, bool mixed, WfOptIrArena* arena, WfOptFunc* to)
{
    const uint32_t ni = fn->inst_count;
    const uint32_t nb = fn->block_count;
    bool ok = true;
    B2xTwin t = { .fn = fn, .seed = seed, .mixed = mixed, .counting = true };
    t.block = (uint32_t*)b2x_twin_alloc(arena, ni, 4u, &ok);
    t.home = (uint32_t*)b2x_twin_alloc(arena, ni, 4u, &ok);
    t.row = (uint32_t*)b2x_twin_alloc(arena, ni, 4u, &ok);
    t.copied = (uint8_t*)b2x_twin_alloc(arena, ni, 1u, &ok);
    t.stale = (uint8_t*)b2x_twin_alloc(arena, (size_t)nb * nb, 1u, &ok);
    uint32_t* const work = (uint32_t*)b2x_twin_alloc(arena, (size_t)nb + fn->pred_count, 4u, &ok);
    *to = *fn;
    to->call_args = (uint32_t*)b2x_twin_alloc(arena, fn->call_arg_count, 4u, &ok);
    to->phi_args = (uint32_t*)b2x_twin_alloc(arena, fn->phi_arg_count, 4u, &ok);
    to->blocks = (WfOptBlock*)b2x_twin_alloc(arena, nb, sizeof(WfOptBlock), &ok);
    to->insts = (WfOptInst*)b2x_twin_alloc(arena, ni, sizeof(WfOptInst), &ok);
    to->aux = (WfOptInstAux*)b2x_twin_alloc(arena, ni, sizeof(WfOptInstAux), &ok);
    if (ok)
    {
        b2x_twin_homes(&t, work);
        ok = t.homes != 0u;
    }
    to->home_count = t.homes + 1u;
    to->home_tys = (uint8_t*)b2x_twin_alloc(arena, t.homes, 1u, &ok);
    to->home_writes = (WfOptHomeWrite*)b2x_twin_alloc(arena, (size_t)t.homes * (fn->pred_count + 1u) + nb, sizeof(WfOptHomeWrite), &ok);
    // The first walk finds the copies, the second numbers the rows, and the third writes them.
    for (uint32_t pass = 0u; pass < 3u && ok; pass += 1u)
    {
        uint32_t row = 0u;
        uint32_t writes = 0u;
        for (uint32_t b = 0u; b < nb; b += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            to->blocks[b] = *blk;
            to->blocks[b].inst_off = row;
            to->blocks[b].phi_count = 0u;
            // The phis that stay, then the copies of those that don't, and the rest.
            for (uint32_t k = 0u; k < blk->phi_count + blk->inst_count; k += 1u)
            {
                WfOptInst scrap;
                const uint32_t i = blk->inst_off + k - (k < blk->phi_count ? 0u : blk->phi_count);
                const bool homed = t.home[i] != BUSTER_B2X_NONE;
                if (homed ? k < blk->phi_count : k >= blk->phi_count && k < 2u * blk->phi_count)
                {
                    continue;
                }
                const bool written = !homed || t.copied[i] != 0u;
                WfOptInst* const inst = pass == 2u && written ? &to->insts[row] : &scrap;
                *inst = fn->insts[i];
                if (homed)
                {
                    to->home_tys[t.home[i]] = fn->insts[i].ty;
                    to->home_tys[t.homes] = to->home_tys[0];
                    inst->op = WF_IR_OP_BITCAST;
                    inst->op0 = t.rows + t.home[i];
                    inst->op1 = BUSTER_WF_IR_VAL_NONE;
                    inst->op2 = BUSTER_WF_IR_VAL_NONE;
                }
                else
                {
                    b2x_twin_operands(&t, i, inst, to->call_args, to->phi_args);
                }
                if (pass == 2u && written && !homed)
                {
                    to->aux[row] = fn->aux[i];
                }
                if (pass == 1u)
                {
                    t.row[i] = row;
                }
                to->blocks[b].phi_count += !homed && i < blk->inst_off + blk->phi_count ? 1u : 0u;
                row += written ? 1u : 0u;
            }
            to->blocks[b].inst_count = row - to->blocks[b].inst_off;
            to->blocks[b].hw_off = writes;
            to->blocks[b].hw_count = b2x_twin_writes(&t, b, to->home_writes + writes);
            writes += to->blocks[b].hw_count;
        }
        t.rows = pass == 1u ? row : t.rows;
        to->inst_count = row;
        to->home_write_count = writes;
    }
    return ok;
}

// Appends function FI of MOD to G's text as case C's name and SUFFIX, a case of its own.
static void b2x_twin_put(B2xGen* g, const WfOptModule* mod, uint32_t fi, uint32_t c, const char* suffix, char* text, size_t room)
{
    size_t len = 0u;
    char head[96];
    const int n = snprintf(head, sizeof(head), "\nfn @%s(", g->cases[c].name);
    if (g->count < BUSTER_B2X_CASE_CAP && wf_opt_print_func_ir(mod, fi, text, room - 1u, &len) && strncmp(text, head, (size_t)n) == 0)
    {
        const uint32_t at = g->count;
        B2xCase* const twin = &g->cases[at];
        g->count += 1u;
        const int named = snprintf(twin->name, sizeof(twin->name), "%s%s", g->cases[c].name, suffix);
        twin->inputs = g->cases[c].inputs;
        twin->most = g->cases[c].most;
        twin->of = c + 1u;
        g->failed = g->failed || named < 0 || (size_t)named >= sizeof(twin->name);
        b2x_put(g, "fn @%s(", twin->name);
        const size_t body = len - (size_t)n;
        if (g->used + body + 1u < BUSTER_B2X_TEXT_CAP)
        {
            memcpy(g->text + g->used, text + n, body);
            g->used += body;
            g->failed = !b2x_add_beside(g, mod, fi, at, text, len) || g->failed;
        }
        else
        {
            g->failed = true;
        }
    }
    else
    {
        g->failed = true;
    }
}

// Adds the twins of MOD's functions, which G generated. ERR says what went wrong.
static bool b2x_add_twins(B2xGen* g, WfOptModule* mod, char* err, size_t err_cap)
{
    WfOptIrArena arena;
    const size_t room = (size_t)1u << 20;
    char* const text = (char*)malloc(room);
    bool ok = text != NULL && b2x_find_cases(g, mod) && wf_opt_ir_arena_init(&arena, UINT64_C(64) << 20);
    const uint32_t count = g->count;
    if (ok)
    {
        g->used -= 1u; // the text's end
        for (uint32_t c = 0u; c < count && ok; c += 1u)
        {
            const uint32_t fi = mod->syms[g->cases[c].sym].func_idx;
            const WfOptFunc was = mod->funcs[fi];
            size_t len = 0u;
            g->failed = !(wf_opt_print_func_ir(mod, fi, text, room - 1u, &len) && b2x_add_beside(g, mod, fi, c, text, len)) || g->failed;
            const bool has = was.home_count != 0u; // written with homes
            WfOptFunc homes = was;
            WfOptFunc rebuilt;
            wf_opt_ir_arena_reset(&arena);
            if (has || b2x_twin(&was, (c + 1u) * UINT64_C(0xD1B54A32D192ED03), c % 2u != 0u, &arena, &homes))
            {
                if (!has)
                {
                    mod->funcs[fi] = homes;
                    b2x_twin_put(g, mod, fi, c, "_homes", text, room);
                }
                ok = wf_opt_homes_to_ssa(&arena, &homes, &rebuilt);
                if (ok)
                {
                    mod->funcs[fi] = rebuilt;
                    b2x_twin_put(g, mod, fi, c, "_rebuilt", text, room);
                }
                else
                {
                    snprintf(err, err_cap, "wf_opt_homes_to_ssa fails on %s's homes", g->cases[c].name);
                }
                mod->funcs[fi] = was;
            }
        }
        b2x_char(g, '\0');
        wf_opt_ir_arena_destroy(&arena);
    }
    free(text);
    return ok && !g->failed;
}
