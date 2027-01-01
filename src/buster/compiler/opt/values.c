// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Values that are there already (#7029, #7063): an integer operation that an earlier row has done, and a load of what one has read, are read from
// that row. Runs on B1's finished rows, before the other passes in front of B2. The rows that nobody reads any more go with K-LiveDCE.
//
// First a guess, 16 rows at a time (wf_values_hash): each row gets a hash of its operation, its constant and the hashes of its operands, since B1 writes each use of an
// address or a constant anew. Equal hashes on one path make a pair. Then each pair is looked at closely (wf_values_match). A pair in twenty rows is what the scalar part has to
// do.
//   - The earlier row has to be in the same block, or in one that leads here by edges into blocks with no other way in, at most BUSTER_WF_VALUES_UP
//     of them. All its rows have run then. Beyond that there is next to nothing to find (buster#5694's census). The first block of such a path is part of
//     what is looked up, so that most pairs are good.
//   - Homes keep what they hold through a block, which writes them at its end. So a row of another block that reads a home is the same
//     value only if none of the blocks between writes it.
//   - A load needs memory as it was. None of the rows between may write, but for a few stores that surely go to other bytes, behind the same
//     pointer or in another object.
//
// Equal isn't always better. An address, a shift by an index's scale, a comparison and a constant cost nothing where their one use takes them in, and
// a register where they have two uses. They don't ask. A load's address is taken apart, so that it's the same whichever rows make it.
#pragma once

#include <buster/compiler/opt/rewrite.c>

#define BUSTER_WF_VALUES_SLOTS 2048 // the most, a power of two
#define BUSTER_WF_VALUES_ROUNDS 6   // operations behind each other in 16 rows that a hash knows
#define BUSTER_WF_VALUES_UP 8      // blocks that a value is looked for in
#define BUSTER_WF_VALUES_STORES 8  // stores between two loads
#define BUSTER_WF_VALUES_FEW 16     // rows that are gone, for which a filter tells more than it costs
#define BUSTER_WF_VALUES_ARM 16    // rows of an arm
#define BUSTER_WF_VALUES_FAR 512   // rows: a value from further up would hold a register for too long

#define BUSTER_WF_VALUES_ASKS 1
#define BUSTER_WF_VALUES_WRITES 2
#define BUSTER_WF_VALUES_CALLS 4
#define BUSTER_WF_VALUES_HASHED 8 // its hash says what it computes, and not which row it is

#define BUSTER_WF_VALUES_INT(op) ((op) >= WF_IR_OP_ADD && (op) <= WF_IR_OP_NOT)
#define BUSTER_WF_VALUES_EXT(op) ((op) >= WF_IR_OP_TRUNC && (op) <= WF_IR_OP_SEXT)
#define BUSTER_WF_VALUES_SHARED(op) \
    (BUSTER_WF_VALUES_INT(op) || BUSTER_WF_VALUES_EXT(op) || (op) == WF_IR_OP_SMULH || (op) == WF_IR_OP_UMULH || (op) == WF_IR_OP_LOAD)
#define BUSTER_WF_VALUES_COPIES(op) ((op) == WF_IR_OP_MEMCPY || (op) == WF_IR_OP_MEMMOVE || (op) == WF_IR_OP_MEMSET)
static const _Alignas(64) uint8_t wf_values_ops[128] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits)                                                                                                  \
    [WF_IR_OP_##name] = (((traits) & (WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER)) != 0 ? BUSTER_WF_VALUES_WRITES : 0) |                                    \
                        (((traits) & WF_IR_TR_NONLEAF_CALL) != 0 || BUSTER_WF_VALUES_COPIES(WF_IR_OP_##name) ? BUSTER_WF_VALUES_CALLS : 0) |               \
                        (BUSTER_WF_VALUES_SHARED(WF_IR_OP_##name) ? BUSTER_WF_VALUES_ASKS | BUSTER_WF_VALUES_HASHED : 0) |                                \
                        (WF_IR_OP_##name == WF_IR_OP_ICONST || WF_IR_OP_##name == WF_IR_OP_SYMADDR || WF_IR_OP_##name == WF_IR_OP_PTRADD ? BUSTER_WF_VALUES_HASHED : 0),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};
_Static_assert(WF_IR_OP_NOT - WF_IR_OP_ADD == 14 && WF_IR_OP_SEXT - WF_IR_OP_TRUNC == 2, "the integer operations and the conversions between integers stand together");

// The types of the values that are shared, a bit for each: integers and pointers in one register, and for loads floating point.
#define BUSTER_WF_VALUES_INTS \
    ((uint32_t)1 << WF_IR_TY_I1 | (uint32_t)1 << WF_IR_TY_I8 | (uint32_t)1 << WF_IR_TY_I16 | (uint32_t)1 << WF_IR_TY_I32 | (uint32_t)1 << WF_IR_TY_I64 | (uint32_t)1 << WF_IR_TY_PTR)
#define BUSTER_WF_VALUES_TYPES (BUSTER_WF_VALUES_INTS | (uint32_t)1 << WF_IR_TY_F32 | (uint32_t)1 << WF_IR_TY_F64)

// A pointer, taken apart: AT bytes behind BASE, and INDEX times two to the power of SCALE, unless it is WF_VAL_NONE.
typedef struct WfValuesPlace WfValuesPlace;
struct WfValuesPlace
{
    uint64_t at;
    uint32_t base;
    uint32_t index;
    uint32_t scale;
};

typedef struct WfValuesSlot WfValuesSlot;
struct WfValuesSlot
{
    uint32_t hash;
    uint32_t row;
};

// What the passes in front of B2 know about the rows of FN: bits for 64 rows in each word.
typedef struct WfValues WfValues;
struct WfValues
{
    WfOptFunc* fn;
    uint32_t* take;   // what to read for each row
    uint64_t* asks;   // the rows that may have been there
    uint64_t* writes; // those behind which memory may be another one
    uint64_t* calls;  // those that leave few registers
    uint64_t* starts; // the first of each block
    uint32_t* before; // how many blocks start before each word of those
    uint32_t* root;   // the block at the top of each block's path
    uint64_t* arms;   // a bit for each short block that writes nothing, and that one block above with two ways on leads to, and that has one itself
    uint64_t* heads;  // and for each that a block below leads to, if there are loops
    bool taken;       // TAKE is there
    uint32_t* hash;   // of each row
    uint32_t* pairs;  // rows with equal hashes, two and two
    uint64_t gone[8]; // a bit for each row that another one is read for, by the low bits of its number
    uint32_t first;   // the first of those rows
    uint32_t count;
};

// What the questions read, by value: then no write to the table can change it, and it stays in registers.
typedef struct WfValuesRows WfValuesRows;
struct WfValuesRows
{
    const WfOptInst* insts;
    const WfOptInstAux* aux;
    const uint32_t* take;
    uint32_t n;
};

static inline WfValuesRows wf_values_rows(const WfValues* w)
{
    return (WfValuesRows){ w->fn->insts, w->fn->aux, w->take, w->fn->inst_count };
}

static inline __attribute__((always_inline)) uint8_t wf_values_op(WfValuesRows r, uint32_t v)
{
    return v < r.n ? r.insts[v].op : WF_IR_OP_INVALID;
}

static inline __attribute__((always_inline)) uint32_t wf_values_now(WfValuesRows r, uint32_t v)
{
    return v < r.n ? r.take[v] : v;
}

// Takes P apart, which adds no more than an index and a constant to its base: B1 has made one distance of several.
static inline __attribute__((always_inline)) WfValuesPlace wf_values_place(WfValuesRows r, uint32_t p)
{
    WfValuesPlace place = { 0, p, BUSTER_WF_IR_VAL_NONE, 0 };
    if (BUSTER_LIKELY(wf_values_op(r, p) == WF_IR_OP_PTRADD))
    {
        place.base = r.insts[p].op0;
        place.index = r.insts[p].op1;
        if (BUSTER_LIKELY(wf_values_op(r, place.index) == WF_IR_OP_ICONST))
        {
            place.at = r.aux[place.index].imm_u64;
            place.index = BUSTER_WF_IR_VAL_NONE;
        }
        if (BUSTER_UNLIKELY(wf_values_op(r, place.base) == WF_IR_OP_PTRADD))
        {
            const WfOptInst in = r.insts[place.base];
            const bool constant = wf_values_op(r, in.op1) == WF_IR_OP_ICONST;
            if (constant || place.index == BUSTER_WF_IR_VAL_NONE)
            {
                place.at += constant ? r.aux[in.op1].imm_u64 : 0;
                place.index = constant ? place.index : in.op1;
                place.base = in.op0;
            }
        }
        if (place.index < r.n)
        {
            const WfOptInst by = r.insts[place.index];
            const bool scaled = by.op == WF_IR_OP_SHL && wf_values_op(r, by.op1) == WF_IR_OP_ICONST;
            place.scale = scaled ? (uint32_t)r.aux[by.op1].imm_u64 : 0;
            place.index = wf_values_now(r, scaled ? by.op0 : place.index);
        }
    }
    place.base = wf_values_now(r, place.base);
    return place;
}

// Whether MASK has a bit for one of the rows [FROM, TO).
static inline bool wf_values_any(const uint64_t* mask, uint32_t from, uint32_t to)
{
    uint64_t any = 0;
    for (uint32_t word = from >> 6; word < (to + 63) >> 6; word += 1)
    {
        const uint64_t low = word == from >> 6 ? ~(uint64_t)0 << (from & 63) : ~(uint64_t)0;
        const uint64_t high = word == to >> 6 ? ((uint64_t)1 << (to & 63)) - 1 : ~(uint64_t)0;
        any |= mask[word] & low & high;
    }
    return any != 0;
}

static uint32_t wf_values_bytes(const WfOptFunc* fn, uint32_t v)
{
    return (wf_ir_type_bits(v < fn->inst_count ? fn->insts[v].ty : fn->home_tys[v - fn->inst_count]) + 7) / 8;
}

// Whether the store of row S surely leaves the bytes alone that row L loads from PLACE. Both are in one block if NEAR. Otherwise a home may have
// changed between them.
static bool wf_values_apart(const WfValues* w, uint32_t s, uint32_t l, WfValuesPlace place, bool near)
{
    const WfOptFunc* const fn = w->fn;
    const uint32_t n = fn->inst_count;
    const WfValuesPlace to = wf_values_place(wf_values_rows(w), fn->insts[s].op0);
    bool apart = false;
    if (to.base == place.base && to.index == place.index && to.scale == place.scale)
    {
        const int64_t d = (int64_t)(place.at - to.at);
        const bool fixed = near || (to.base < n && (to.index < n || to.index == BUSTER_WF_IR_VAL_NONE));
        apart = fixed && (d >= (int64_t)wf_values_bytes(fn, fn->insts[s].op1) || d <= -(int64_t)wf_values_bytes(fn, l));
    }
    else if (to.base < n && place.base < n && to.base != place.base)
    {
        const uint8_t a = fn->insts[to.base].op;
        const uint8_t b = fn->insts[place.base].op;
        // Two symbols may be names of one object.
        apart = (a == WF_IR_OP_ALLOCA && (b == WF_IR_OP_ALLOCA || b == WF_IR_OP_SYMADDR)) || (a == WF_IR_OP_SYMADDR && b == WF_IR_OP_ALLOCA);
    }
    return apart;
}

// Whether one of the rows [FROM, TO) may write what load L reads from PLACE. STORES counts those that don't.
static bool wf_values_written(const WfValues* w, uint32_t from, uint32_t to, uint32_t l, WfValuesPlace place, bool near, uint32_t* stores)
{
    bool written = false;
    for (uint32_t word = from >> 6; word < (to + 63) >> 6 && !written; word += 1)
    {
        uint64_t some = w->writes[word];
        some &= word == from >> 6 ? ~(uint64_t)0 << (from & 63) : ~(uint64_t)0;
        some &= word == to >> 6 ? ((uint64_t)1 << (to & 63)) - 1 : ~(uint64_t)0;
        for (; some != 0 && !written; some &= some - 1)
        {
            const uint32_t i = (word << 6) + (uint32_t)_tzcnt_u64(some);
            *stores += 1;
            written = w->fn->insts[i].op != WF_IR_OP_STORE || *stores > BUSTER_WF_VALUES_STORES || !wf_values_apart(w, i, l, place, near);
        }
    }
    return written;
}

// Whether row I of block B, which reads X, Y or behind PLACE for a load, can take what row J has.
static BUSTER_WF_PASS_OUTLINE bool wf_values_holds(const WfValues* w, uint32_t j, uint32_t i, uint32_t b, uint32_t x, uint32_t y, const WfValuesPlace* place)
{
    const WfOptFunc* const fn = w->fn;
    const uint32_t n = fn->inst_count;
    const uint32_t homes = fn->home_count;
    uint32_t path[BUSTER_WF_VALUES_UP];
    uint32_t up = 0;
    path[0] = b;
    // The blocks above have lower numbers, and their rows too. So the first one that starts above J has it, or none does.
    while (j < fn->blocks[b].inst_off && up + 1 < BUSTER_WF_VALUES_UP)
    {
        const WfOptBlock* const blk = &fn->blocks[b];
        const uint32_t from = blk->pred_count == 1 ? fn->preds[blk->pred_off] : b;
        if (from >= b)
        {
            break;
        }
        b = from;
        up += 1;
        path[up] = b;
    }
    bool holds = j - fn->blocks[b].inst_off < fn->blocks[b].inst_count;
    // What a block writes at its end isn't what its rows have read.
    for (uint32_t k = 1; k <= up && holds && (x - n < homes || y - n < homes); k += 1)
    {
        const WfOptBlock* const from = &fn->blocks[path[k]];
        for (uint32_t h = from->hw_off; h < from->hw_off + from->hw_count; h += 1)
        {
            const uint32_t v = n + fn->home_writes[h].home;
            holds = holds && v != x && v != y;
        }
    }
    uint32_t stores = 0;
    for (uint32_t k = 0; k <= up && holds && place != NULL; k += 1)
    {
        const WfOptBlock* const blk = &fn->blocks[path[k]];
        holds = !wf_values_written(w, k == up ? j + 1 : blk->inst_off, k == 0 ? i : blk->inst_off + blk->inst_count, i, *place, up == 0, &stores);
    }
    return holds;
}

static inline __attribute__((always_inline)) uint32_t wf_values_block(const uint64_t* starts, const uint32_t* before, uint32_t i)
{
    return before[i >> 6] + (uint32_t)_mm_popcnt_u64(_bzhi_u64(starts[i >> 6], (i & 63) + 1)) - 1;
}

// Looks closely at row I, whose hash is that of row J, and notes J's value for it if it's the same. Returns whether it is.
static BUSTER_WF_PASS_OUTLINE bool wf_values_match(WfValues* w, uint32_t j, uint32_t i)
{
    const WfOptFunc* const fn = w->fn;
    const WfValuesRows r = wf_values_rows(w);
    const WfOptInst in = fn->insts[i];
    const WfOptInst old = fn->insts[j];
    const bool loads = in.op == WF_IR_OP_LOAD;
    WfValuesPlace place = { 0 };
    bool same = i - j < BUSTER_WF_VALUES_FAR && in.op == old.op && in.ty == old.ty && in.flags == old.flags;
    uint32_t x = 0;
    uint32_t y = 0;
    if (loads)
    {
        place = wf_values_place(r, in.op0);
        const WfValuesPlace there = wf_values_place(r, old.op0);
        x = place.base;
        y = place.index;
        same = same && there.base == x && there.at == place.at && there.index == y && there.scale == place.scale && in.flags == 0 && (BUSTER_WF_VALUES_TYPES >> in.ty & 1) != 0;
    }
    else
    {
        x = wf_values_now(r, in.op0);
        y = wf_values_now(r, in.op1);
        // Each use of a constant has a row of its own.
        const bool constant = wf_values_op(r, in.op1) == WF_IR_OP_ICONST && wf_values_op(r, old.op1) == WF_IR_OP_ICONST;
        const bool scales = constant && in.op == WF_IR_OP_SHL && in.ty == WF_IR_TY_I64 && r.aux[in.op1].imm_u64 <= 3;
        same = same && wf_values_now(r, old.op0) == x && (constant ? r.aux[in.op1].imm_u64 == r.aux[old.op1].imm_u64 : wf_values_now(r, old.op1) == y) && !scales &&
               (BUSTER_WF_VALUES_INTS >> in.ty & 1) != 0;
    }
    same = same && wf_values_holds(w, j, i, wf_values_block(w->starts, w->before, i), x, y, loads ? &place : NULL);
    if (same)
    {
        w->take[i] = w->take[j];
        w->gone[i >> 6 & 7] |= (uint64_t)1 << (i & 63);
        w->first = w->count == 0 ? i : w->first;
        w->count += 1;
    }
    return same;
}

// Notes which rows have the hash of an earlier one on their path, the last of those each time. Returns how many there are.
static BUSTER_WF_PASS_OUTLINE uint32_t wf_values_pairs(const WfValues* w, uint32_t words, WfValuesSlot* restrict slots, uint32_t shift)
{
    const uint64_t* const restrict asks = w->asks;
    const uint64_t* const restrict starts = w->starts;
    const uint32_t* const restrict before = w->before;
    const uint32_t* const restrict root = w->root;
    const uint32_t* const restrict hash = w->hash;
    uint32_t* const restrict pairs = w->pairs;
    uint32_t count = 0;
    for (uint32_t word = 0; word < words; word += 1)
    {
        for (uint64_t some = asks[word]; some != 0; some &= some - 1)
        {
            const uint32_t i = (word << 6) + (uint32_t)_tzcnt_u64(some);
            const uint32_t h = (hash[i] ^ root[wf_values_block(starts, before, i)]) * 0x9E3779B1;
            WfValuesSlot* const slot = &slots[h >> shift];
            pairs[2 * count] = slot->row;
            pairs[2 * count + 1] = i;
            count += slot->hash == h ? 1 : 0;
            *slot = (WfValuesSlot){ h, i };
        }
    }
    return count;
}

// One of two values that nobody can foresee, without a branch.
static inline __attribute__((always_inline)) uint32_t wf_values_either(bool test, uint32_t yes, uint32_t no)
{
    return __builtin_unpredictable(test) ? yes : no;
}

// Notes where FN's blocks start, the paths without other ways in that they are on, the arms and the loops' headers. Returns false if the blocks don't stand in the order
// of their numbers. What is asked of a block is asked of every one, since a branch would go wrong for many of them.
static bool wf_values_paths(WfValues* w, uint32_t words)
{
    const WfOptFunc* const fn = w->fn;
    const uint32_t nb = fn->block_count;
    const size_t sets = ((size_t)nb + 63) / 64 * sizeof(*w->arms);
    memset(w->starts, 0, words * sizeof(*w->starts));
    memset(w->arms, 0, sets);
    memset(w->heads, 0, sets);
    const uint32_t last_pred = fn->pred_count - (fn->pred_count != 0 ? 1 : 0);
    const uint32_t last_succ = fn->succ_count - (fn->succ_count != 0 ? 1 : 0);
    uint32_t last = 0;
    uint32_t wrong = fn->blocks[0].inst_off;
    for (uint32_t b = 0; b < nb; b += 1)
    {
        const WfOptBlock* const blk = &fn->blocks[b];
        const uint32_t from = fn->preds[wf_values_either(blk->pred_off < last_pred, blk->pred_off, last_pred)];
        const bool alone = (blk->pred_count == 1) & (from < b);
        const uint32_t up = wf_values_either(alone, from, b);
        w->root[b] = b;
        w->root[b] = w->root[up];
        w->starts[blk->inst_off >> 6] |= (uint64_t)1 << (blk->inst_off & 63);
        wrong |= (uint32_t)(blk->inst_off < last) | (uint32_t)(blk->inst_count == 0);
        last = blk->inst_off + blk->inst_count;
        // The rows of an arm are in one word or two.
        const uint32_t word = blk->inst_off >> 6;
        const uint32_t bit = blk->inst_off & 63;
        const uint64_t writes = w->writes[word] >> bit | (w->writes[word + 1] << 1) << (63 - bit);
        const bool arm = alone & (blk->succ_count == 1) & (blk->phi_count == 0) & ((blk->flags & BUSTER_WF_BB_ADDR_TAKEN) == 0) & (blk->inst_count <= BUSTER_WF_VALUES_ARM) &
                         (fn->blocks[up].succ_count == 2) & (_bzhi_u64(writes, blk->inst_count) == 0);
        w->arms[b >> 6] |= (uint64_t)arm << (b & 63);
        // Most blocks have one or two ways on, and then the second one is looked at twice.
        const uint32_t s0 = wf_values_either(blk->succ_off < last_succ, blk->succ_off, last_succ);
        const uint32_t to = fn->succs[s0];
        const uint32_t too = fn->succs[wf_values_either(blk->succ_count > 1, s0 + 1, s0)];
        w->heads[to >> 6] |= (uint64_t)((to <= b) & (blk->succ_count != 0)) << (to & 63);
        w->heads[too >> 6] |= (uint64_t)((too <= b) & (blk->succ_count != 0)) << (too & 63);
        for (uint32_t s = 2; BUSTER_UNLIKELY(s < blk->succ_count); s += 1)
        {
            const uint32_t other = fn->succs[blk->succ_off + s];
            w->heads[other >> 6] |= (uint64_t)(other <= b) << (other & 63);
        }
    }
    uint32_t count = 0;
    for (uint32_t k = 0; k < words; k += 1)
    {
        w->before[k] = count;
        count += (uint32_t)_mm_popcnt_u64(w->starts[k]);
    }
    return wrong == 0;
}

// The masks of FN's rows. Returns how many ask.
static uint32_t wf_values_find(WfValues* w)
{
    const WfOptFunc* const fn = w->fn;
    const __m512i low = _mm512_load_si512((const void*)wf_values_ops);
    const __m512i high = _mm512_load_si512((const void*)(wf_values_ops + 64));
    uint32_t count = 0;
    for (uint32_t at = 0; at < fn->inst_count; at += 64)
    {
        __m512i ops = _mm512_setzero_si512();
        for (uint32_t k = 0; k < 4 && at + 16 * k < fn->inst_count; k += 1)
        {
            // Byte K of each group of four is the operation of a row.
            const __m512i heads = _mm512_and_si512(wf_ir_heads16(fn, at + 16 * k), _mm512_set1_epi32(0xFF));
            ops = _mm512_or_si512(ops, _mm512_sllv_epi32(heads, _mm512_set1_epi32((int)(8 * k))));
        }
        const __m512i kinds = _mm512_permutex2var_epi8(low, ops, high);
        // To the order of the rows: byte K of group G is row 16 K + G.
        const __m512i order = _mm512_setr_epi32(0x0C080400, 0x1C181410, 0x2C282420, 0x3C383430, 0x0D090501, 0x1D191511, 0x2D292521, 0x3D393531,
                                                0x0E0A0602, 0x1E1A1612, 0x2E2A2622, 0x3E3A3632, 0x0F0B0703, 0x1F1B1713, 0x2F2B2723, 0x3F3B3733);
        const __m512i rows = _mm512_permutexvar_epi8(order, kinds);
        const uint64_t asks = _mm512_test_epi8_mask(rows, _mm512_set1_epi8(BUSTER_WF_VALUES_ASKS));
        w->asks[at >> 6] = asks;
        w->writes[at >> 6] = _mm512_test_epi8_mask(rows, _mm512_set1_epi8(BUSTER_WF_VALUES_WRITES));
        w->calls[at >> 6] = _mm512_test_epi8_mask(rows, _mm512_set1_epi8(BUSTER_WF_VALUES_CALLS));
        count += (uint32_t)_mm_popcnt_u64(asks);
    }
    return count;
}

// Word PLACE of each of the 16 rows at IN, of which the last ones are made up where the function ends.
static inline __attribute__((always_inline)) __m512i wf_values_column(const __m512i* in, uint32_t place)
{
    const __m512i picks = _mm512_add_epi32(_mm512_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28, 0, 4, 8, 12, 16, 20, 24, 28), _mm512_set1_epi32((int)place));
    return _mm512_mask_mov_epi64(_mm512_permutex2var_epi32(in[0], picks, in[1]), 0xF0, _mm512_permutex2var_epi32(in[2], picks, in[3]));
}

// The hashes of the rows that the operands V of 16 rows name, of which FAR stand above these 16, and for what isn't a row its number. HASH has those of all rows above.
static inline __attribute__((always_inline)) __m512i wf_values_above(__m512i v, __mmask16 far, const uint32_t* hash)
{
    return _mm512_mask_i32gather_epi32(v, far, v, (const void*)hash, 4);
}

// Gives each row of FN a hash of what it computes, by the hashes of its operands, or its number if it isn't known by that. So rows that compute the same by rows that do get the
// same, wherever these stand.
static BUSTER_WF_PASS_OUTLINE void wf_values_hash(const WfValues* w)
{
    const WfOptFunc* const fn = w->fn;
    const __m512i low = _mm512_load_si512((const void*)wf_values_ops);
    const __m512i high = _mm512_load_si512((const void*)(wf_values_ops + 64));
    __m512i index = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    for (uint32_t i = 0; i < fn->inst_count; i += 16)
    {
        const uint32_t left = 4 * (fn->inst_count - i);
        __m512i in[4];
        __m512i aux[4];
        for (uint32_t k = 0; k < 4; k += 1)
        {
            const __mmask16 live = left > 16 * k ? wf_copy_lanes(left - 16 * k) : 0;
            in[k] = _mm512_maskz_loadu_epi32(live, (const void*)(fn->insts + i + 4 * k));
            aux[k] = _mm512_maskz_loadu_epi32(live, (const void*)(fn->aux + i + 4 * k));
        }
        const __m512i head = wf_values_column(in, 0);
        const __m512i x = wf_values_column(in, 1);
        const __m512i y = wf_values_column(in, 2);
        const __m512i kinds = _mm512_permutex2var_epi8(low, head, high);
        const __mmask16 hashed = _mm512_test_epi32_mask(kinds, _mm512_set1_epi32(BUSTER_WF_VALUES_HASHED));
        const __m512i start = _mm512_set1_epi32((int)i);
        const __m512i fx = wf_values_above(x, _mm512_mask_cmplt_epu32_mask(hashed, x, start), w->hash);
        const __m512i fy = wf_values_above(y, _mm512_mask_cmplt_epu32_mask(hashed, y, start), w->hash);
        // Which operands are of these 16 rows. Their places there are the low bits of their numbers.
        const __mmask16 nx = _mm512_cmplt_epu32_mask(_mm512_sub_epi32(x, start), _mm512_set1_epi32(16));
        const __mmask16 ny = _mm512_cmplt_epu32_mask(_mm512_sub_epi32(y, start), _mm512_set1_epi32(16));
        const __m512i own = _mm512_add_epi32(_mm512_mullo_epi32(head, _mm512_set1_epi32((int)0x85EBCA77)), _mm512_mullo_epi32(wf_values_column(aux, 0), _mm512_set1_epi32((int)0xC2B2AE3D)));
        // A conversion, its extension to an index, the shift of that by a constant, the sum with a pointer and the load behind that are five rounds, and what is done with it the
        // sixth. What is further up in these rows counts as an operation alone.
        __m512i now = _mm512_mask_mov_epi32(index, hashed, own);
        for (uint32_t round = 0; round < BUSTER_WF_VALUES_ROUNDS; round += 1)
        {
            const __m512i hx = _mm512_mullo_epi32(_mm512_mask_permutexvar_epi32(fx, nx, x, now), _mm512_set1_epi32((int)0x9E3779B1));
            const __m512i hy = _mm512_mullo_epi32(_mm512_mask_permutexvar_epi32(fy, ny, y, now), _mm512_set1_epi32((int)0x27D4EB2F));
            now = _mm512_mask_mov_epi32(index, hashed, _mm512_xor_si512(_mm512_add_epi32(own, hx), _mm512_rol_epi32(hy, 13)));
        }
        _mm512_storeu_si512((void*)(w->hash + i), now);
        index = _mm512_add_epi32(index, _mm512_set1_epi32(16));
    }
}

// Lets COUNT words at V, of which those at the places KINDS of each row are values, or all if that is NULL, read what TAKE says. Where few rows are gone, a
// filter with a bit for the low nine bits of each one's number finds the groups of 16 that may read one.
static inline void wf_values_words(const WfValues* w, uint32_t* v, uint32_t count, const __m512i* kinds)
{
    const uint32_t n = w->fn->inst_count;
    const __m512i gone = _mm512_loadu_si512((const void*)w->gone);
    const __m512i low = _mm512_load_si512((const void*)wf_copy_operands);
    const __m512i high = _mm512_load_si512((const void*)(wf_copy_operands + 64));
    for (uint32_t k = 0; k < count; k += 16)
    {
        const __mmask16 live = wf_copy_lanes(count - k);
        const __m512i words = _mm512_maskz_loadu_epi32(live, (const void*)(v + k));
        const __m512i bits = _mm512_permutexvar_epi32(_mm512_srli_epi32(words, 5), gone);
        __mmask16 some = _mm512_mask_test_epi32_mask(live, bits, _mm512_sllv_epi32(_mm512_set1_epi32(1), _mm512_and_si512(words, _mm512_set1_epi32(31))));
        if (kinds != NULL && some != 0)
        {
            const __m512i which = _mm512_shuffle_epi8(_mm512_permutex2var_epi8(low, words, high), _mm512_setzero_si512());
            some = _mm512_mask_test_epi32_mask(some, which, *kinds);
        }
        if (w->count > BUSTER_WF_VALUES_FEW)
        {
            const __mmask16 rows = _mm512_mask_cmplt_epu32_mask(some, words, _mm512_set1_epi32((int)n));
            _mm512_mask_storeu_epi32((void*)(v + k), rows, _mm512_mask_i32gather_epi32(words, rows, words, (const void*)w->take, 4));
            some = 0;
        }
        for (uint32_t left = some; left != 0; left &= left - 1)
        {
            uint32_t* const at = v + k + (uint32_t)__builtin_ctz(left);
            *at = *at < n ? w->take[*at] : *at;
        }
    }
}

// Makes W for FN: its masks and where its blocks are. Returns how many rows ask, or 0 if there is no room or the blocks don't stand in the order of their numbers.
static uint32_t wf_values_begin(WfOptIrArena* arena, WfValues* w, WfOptFunc* fn)
{
    const size_t n = fn->inst_count;
    const size_t words = (n + 63) / 64 + 1;
    uint32_t count = 0;
    uint64_t* const bits = wf_opt_ir_arena_alloc(arena, (words + 1) * 36 + (4 * n + 64 + fn->block_count) * sizeof(*w->take) + 2 * (((size_t)fn->block_count + 127) / 64) * 8 + 8, 64);
    w->fn = fn;
    w->count = 0;
    w->first = 0;
    w->calls = NULL;
    w->taken = false;
    if (bits != NULL)
    {
        w->asks = bits;
        w->writes = bits + words;
        w->calls = bits + 2 * words;
        w->starts = bits + 3 * words;
        w->arms = bits + 4 * words;
        w->heads = w->arms + ((size_t)fn->block_count + 127) / 64;
        w->before = (uint32_t*)(void*)(w->heads + ((size_t)fn->block_count + 127) / 64);
        w->root = w->before + words;
        w->take = w->root + fn->block_count;
        w->hash = w->take + n + 16;
        w->pairs = w->hash + n + 16;
        w->asks[words - 1] = 0;
        w->writes[words - 1] = 0;
        w->calls[words - 1] = 0;
        count = wf_values_find(w);
        w->calls = wf_values_paths(w, (uint32_t)words) ? w->calls : NULL;
        count = w->calls != NULL ? count : 0;
    }
    return count;
}

// Lets each row be read as it is, before the first one that isn't.
static void wf_values_take(WfValues* w)
{
    __m512i v = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    for (uint32_t i = 0; i < w->fn->inst_count && !w->taken; i += 16)
    {
        _mm512_storeu_si512((void*)(w->take + i), v);
        v = _mm512_add_epi32(v, _mm512_set1_epi32(16));
    }
    w->taken = true;
}

// Gives the rows of W's function, of which COUNT ask, values that are there already. They are changed in place, in a copy if *SHARED (wf_private).
// Returns whether anything changed.
static bool wf_values_run(WfOptIrArena* arena, WfValues* w, uint32_t asks, WfOptFunc** saved, bool* shared)
{
    WfOptFunc* fn = w->fn;
    const uint32_t n = fn->inst_count;
    bool full = false;
    if (asks > 1)
    {
        // A later row takes the slot of an earlier one, so there are some more than rows that ask.
        const uint32_t bits = n < 64 ? 7 : n < 1024 ? 9 : 11;
        WfValuesSlot slots[BUSTER_WF_VALUES_SLOTS];
        memset(slots, 0, ((size_t)1 << bits) * sizeof(slots[0]));
        memset(w->gone, 0, sizeof(w->gone));
        wf_values_hash(w);
        const uint32_t count = wf_values_pairs(w, (n + 63) / 64, slots, 32 - bits);
        if (count != 0)
        {
            wf_values_take(w);
        }
        for (uint32_t k = 0; k < count; k += 1)
        {
            const uint32_t j = w->pairs[2 * k];
            const uint32_t i = w->pairs[2 * k + 1];
            // J may be in the other arm of a branch, where I can't use it, and the row that J takes its value from in front of both.
            if (!wf_values_match(w, j, i) && w->take[j] != j)
            {
                wf_values_match(w, w->take[j], i);
            }
        }
    }
    if (w->count != 0)
    {
        fn = wf_private(arena, fn, saved, shared, &full);
        if (!full)
        {
            const uint32_t from = w->first & ~(uint32_t)3;
            const __m512i operands = _mm512_broadcast_i32x4(_mm_setr_epi32(1, 2, 4, 8));
            wf_values_words(w, (uint32_t*)(void*)(fn->insts + from), 4 * (n - from), &operands);
            wf_values_words(w, fn->phi_args, fn->phi_arg_count, NULL);
            wf_values_words(w, fn->call_args, fn->call_arg_count, NULL);
            for (uint32_t h = 0; h < fn->home_write_count; h += 1)
            {
                const uint32_t val = fn->home_writes[h].val;
                fn->home_writes[h].val = val < n ? w->take[val] : val;
            }
        }
    }
    return w->count != 0 && !full;
}
