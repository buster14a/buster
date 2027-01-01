// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Values that are there already (#7029, #7063): an integer operation that an earlier row has done, and a load of what one has read, are read from
// that row. Runs on B1's finished rows, before the other passes in front of B2. The rows that nobody reads any more go with K-LiveDCE.
//
// A table with one place for each hash finds the earlier row, so a question costs the same in a function of any size, and a value that another
// one has pushed out is computed again. Only loads and integer operations ask, which are a fifth of the rows, and 64 rows are looked at
// at once to find them. A branch that could go either way costs more than all else here, so a load and an addition are taken apart by the same code:
//   - The earlier row has to be in the same block, or in one that leads here by edges into blocks with no other way in, at most BUSTER_WF_VALUES_UP
//     of them. All its rows have run then. Beyond that there is next to nothing to find (buster#5694's census). The first block of such a path is part of
//     what is looked up, so that most matches are good.
//   - Homes keep what they hold through a block, which writes them at its end. So a row of another block that reads a home is the same
//     value only if none of the blocks between writes it.
//   - A load needs memory as it was. None of the rows between may write, but for a few stores that surely go to other bytes, behind the same
//     pointer or in another object.
//
// Equal isn't always better. An address, a shift by an index's scale, a comparison and a constant cost nothing where their one use takes them in, and
// a register where they have two uses. They don't ask. A load's address is taken apart, so that it's the same whichever rows make it.
#pragma once

#include <buster/compiler/opt/rewrite.c>

#define BUSTER_WF_VALUES_SLOTS 256 // a power of two
#define BUSTER_WF_VALUES_UP 8      // blocks that a value is looked for in
#define BUSTER_WF_VALUES_STORES 8  // stores between two loads
#define BUSTER_WF_VALUES_FEW 16     // rows that are gone, for which a filter tells more than it costs
#define BUSTER_WF_VALUES_FAR 512   // rows: a value from further up would hold a register for too long

#define BUSTER_WF_VALUES_ASKS 1
#define BUSTER_WF_VALUES_LOADS 2
#define BUSTER_WF_VALUES_WRITES 4

#define BUSTER_WF_VALUES_INT(op) ((op) >= WF_IR_OP_ADD && (op) <= WF_IR_OP_NOT)
#define BUSTER_WF_VALUES_EXT(op) ((op) >= WF_IR_OP_TRUNC && (op) <= WF_IR_OP_SEXT)
static const _Alignas(64) uint8_t wf_values_ops[128] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits)                                                                                 \
    [WF_IR_OP_##name] = ((traits) & (WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER)) != 0                          ? BUSTER_WF_VALUES_WRITES  \
                        : WF_IR_OP_##name == WF_IR_OP_LOAD                                                         ? BUSTER_WF_VALUES_LOADS   \
                        : BUSTER_WF_VALUES_INT(WF_IR_OP_##name) || BUSTER_WF_VALUES_EXT(WF_IR_OP_##name) ? BUSTER_WF_VALUES_ASKS    \
                                                                                                         : 0,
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
    uint64_t key;
    uint32_t with;
    uint32_t row;
};

typedef struct WfValues WfValues;
struct WfValues
{
    WfOptFunc* fn;
    uint32_t* take;   // what to read for each row
    uint64_t* asks;   // a bit for each row that may have been there
    uint64_t* writes; // and for each behind which memory may be another one
    uint64_t* starts; // and for each that is the first of a block
    uint32_t* before; // how many blocks start before each word of those
    uint32_t* root;   // the block at the top of each block's path
    uint64_t gone[8]; // a bit for each row that another one is read for, by the low bits of its number
    uint32_t first;   // the first of those rows
    uint32_t count;
    uint32_t mask;
    WfValuesSlot slots[BUSTER_WF_VALUES_SLOTS] __attribute__((aligned(64)));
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
static BUSTER_B2_OUTLINE bool wf_values_holds(const WfValues* w, uint32_t j, uint32_t i, uint32_t b, uint32_t x, uint32_t y, const WfValuesPlace* place)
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

// Whether row I can take the value of row J, which has its operation, type, flags and first operand X, and notes it if it can.
static BUSTER_B2_OUTLINE bool wf_values_match(WfValues* w, uint32_t j, uint32_t i, uint32_t x)
{
    const WfOptFunc* const fn = w->fn;
    const WfValuesRows r = wf_values_rows(w);
    const WfOptInst in = fn->insts[i];
    const WfOptInst old = fn->insts[j];
    const bool loads = in.op == WF_IR_OP_LOAD;
    WfValuesPlace place = { 0 };
    bool same = true;
    uint32_t y = 0;
    if (loads)
    {
        place = wf_values_place(r, in.op0);
        const WfValuesPlace there = wf_values_place(r, old.op0);
        y = place.index;
        same = there.base == place.base && there.at == place.at && there.index == place.index && there.scale == place.scale;
    }
    else
    {
        y = wf_values_now(r, in.op1);
        const bool constant = wf_values_op(r, in.op1) == WF_IR_OP_ICONST && wf_values_op(r, old.op1) == WF_IR_OP_ICONST;
        same = constant ? r.aux[in.op1].imm_u64 == r.aux[old.op1].imm_u64 : wf_values_now(r, old.op1) == y;
    }
    same = same && wf_values_holds(w, j, i, wf_values_block(w->starts, w->before, i), x, y, loads ? &place : NULL);
    if (same)
    {
        w->take[i] = j;
        w->gone[i >> 6 & 7] |= (uint64_t)1 << (i & 63);
        w->first = w->count == 0 ? i : w->first;
        w->count += 1;
    }
    return same;
}

// Looks for the value of each row that asks, and notes where it is or that it's here.
static BUSTER_B2_OUTLINE void wf_values_ask(WfValues* w, uint32_t words)
{
    const WfValuesRows r = wf_values_rows(w);
    const uint64_t* const restrict asks = w->asks;
    const uint64_t* const restrict starts = w->starts;
    const uint32_t* const restrict before = w->before;
    const uint32_t* const restrict root = w->root;
    WfValuesSlot* const restrict slots = w->slots;
    const uint32_t mask = w->mask;
    for (uint32_t word = 0; word < words; word += 1)
    {
        for (uint64_t some = asks[word]; some != 0; some &= some - 1)
        {
            const uint32_t i = (word << 6) + (uint32_t)_tzcnt_u64(some);
            const WfOptInst in = r.insts[i];
            const bool loads = in.op == WF_IR_OP_LOAD;
            // The sum that a load's address is stands for the operation. Row 0 is no sum and, where no row is meant, not looked at.
            const uint32_t p = loads && in.op0 < r.n ? in.op0 : 0;
            const bool adds = r.insts[p].op == WF_IR_OP_PTRADD;
            uint32_t x = adds ? r.insts[p].op0 : in.op0;
            uint32_t o = adds ? r.insts[p].op1 : in.op1;
            uint64_t at = 0;
            if (BUSTER_UNLIKELY(loads && (wf_values_op(r, x) == WF_IR_OP_PTRADD || wf_values_op(r, o) == WF_IR_OP_SHL)))
            {
                const WfValuesPlace place = wf_values_place(r, in.op0);
                x = place.base;
                o = place.index;
                at = place.at + ((uint64_t)place.scale << 32);
            }
            const uint32_t k = o < r.n ? o : 0;
            const bool constant = o < r.n && r.insts[k].op == WF_IR_OP_ICONST;
            at += constant ? r.aux[k].imm_u64 : 0;
            x = wf_values_now(r, x);
            const uint32_t y = constant ? 0 : wf_values_now(r, o);
            const uint32_t types = loads ? BUSTER_WF_VALUES_TYPES : BUSTER_WF_VALUES_INTS;
            const bool scales = in.op == WF_IR_OP_SHL && in.ty == WF_IR_TY_I64 && constant && at <= 3;
            const bool shares = (types >> in.ty & 1) != 0 && !(loads && in.flags != 0) && !scales;
            const uint64_t key = in.op | (uint32_t)in.ty << 8 | (uint32_t)in.flags << 16 | (uint64_t)x << 32;
            const uint64_t rest = (at ^ (uint64_t)y << 32 ^ (uint64_t)root[wf_values_block(starts, before, i)] << 44) * UINT64_C(0x9E3779B97F4A7C15);
            const uint32_t with = (uint32_t)(rest >> 32);
            WfValuesSlot* const slot = &slots[(key ^ rest) * UINT64_C(0xD6E8FEB86659FD93) >> 40 & mask];
            const bool same = ((slot->key ^ key) | (slot->with ^ with)) == 0 && i - slot->row < BUSTER_WF_VALUES_FAR && shares;
            uint32_t row = shares ? i : slot->row;
            if (BUSTER_UNLIKELY(same))
            {
                row = wf_values_match(w, slot->row, i, x) ? slot->row : i;
            }
            *slot = (WfValuesSlot){ shares ? key : slot->key, shares ? with : slot->with, row };
        }
    }
}

// Notes where FN's blocks start, and the paths without other ways in that they are on. Returns false if the blocks don't stand in the order of their numbers.
static bool wf_values_paths(WfValues* w, uint32_t words)
{
    const WfOptFunc* const fn = w->fn;
    memset(w->starts, 0, words * sizeof(*w->starts));
    uint32_t last = 0;
    bool sorted = fn->blocks[0].inst_off == 0;
    for (uint32_t b = 0; b < fn->block_count; b += 1)
    {
        const WfOptBlock* const blk = &fn->blocks[b];
        const uint32_t up = blk->pred_count == 1 ? fn->preds[blk->pred_off] : b;
        w->root[b] = up < b ? w->root[up] : b;
        w->starts[blk->inst_off >> 6] |= (uint64_t)1 << (blk->inst_off & 63);
        sorted = sorted && blk->inst_off >= last && blk->inst_count != 0;
        last = blk->inst_off + blk->inst_count;
    }
    uint32_t count = 0;
    for (uint32_t k = 0; k < words; k += 1)
    {
        w->before[k] = count;
        count += (uint32_t)_mm_popcnt_u64(w->starts[k]);
    }
    return sorted;
}

// Finds the rows of FN that ask and those that write. Returns how many ask.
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
            ops = _mm512_or_si512(ops, _mm512_sll_epi32(heads, _mm_cvtsi32_si128((int)(8 * k))));
        }
        const __m512i kinds = _mm512_permutex2var_epi8(low, ops, high);
        // To the order of the rows: byte K of group G is row 16 K + G.
        const __m512i order = _mm512_setr_epi32(0x0C080400, 0x1C181410, 0x2C282420, 0x3C383430, 0x0D090501, 0x1D191511, 0x2D292521, 0x3D393531,
                                                0x0E0A0602, 0x1E1A1612, 0x2E2A2622, 0x3E3A3632, 0x0F0B0703, 0x1F1B1713, 0x2F2B2723, 0x3F3B3733);
        const __m512i rows = _mm512_permutexvar_epi8(order, kinds);
        const uint64_t asks = _mm512_test_epi8_mask(rows, _mm512_set1_epi8(BUSTER_WF_VALUES_ASKS | BUSTER_WF_VALUES_LOADS));
        w->asks[at >> 6] = asks;
        w->writes[at >> 6] = _mm512_test_epi8_mask(rows, _mm512_set1_epi8(BUSTER_WF_VALUES_WRITES));
        count += (uint32_t)_mm_popcnt_u64(asks);
    }
    return count;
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

// Gives FN's rows values that are there already. They are changed in place, in a copy if SHARED. Returns FN as it was if it has a copy now, or NULL.
static WfOptFunc* wf_values_run(WfOptIrArena* arena, WfOptFunc* fn, bool shared, bool* changed)
{
    WfOptFunc* saved = NULL;
    const size_t mark = arena->used;
    const uint32_t n = fn->inst_count;
    const uint32_t words = (n + 63) / 64 + 1;
    WfValues* const w = wf_opt_ir_arena_alloc(arena, sizeof(*w), 64);
    uint64_t* const bits = wf_opt_ir_arena_alloc(arena, (size_t)words * 28 + ((size_t)n + 16 + fn->block_count) * sizeof(*w->take), 64);
    *changed = false;
    if (w != NULL && bits != NULL)
    {
        w->fn = fn;
        w->asks = bits;
        w->writes = bits + words;
        w->starts = bits + 2 * (size_t)words;
        w->before = (uint32_t*)(void*)(bits + 3 * (size_t)words);
        w->root = w->before + words;
        w->take = w->root + fn->block_count;
        w->count = 0;
        if (wf_values_find(w) > 1 && wf_values_paths(w, words))
        {
            const uint32_t slots = n < 64 ? 16 : n < 256 ? 64 : BUSTER_WF_VALUES_SLOTS;
            w->mask = slots - 1;
            memset(w->slots, 0, slots * sizeof(w->slots[0])); // no row has operation 0
            memset(w->gone, 0, sizeof(w->gone));
            __m512i v = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
            for (uint32_t i = 0; i < n; i += 16)
            {
                _mm512_storeu_si512((void*)(w->take + i), v);
                v = _mm512_add_epi32(v, _mm512_set1_epi32(16));
            }
            wf_values_ask(w, words - 1);
        }
        if (w->count != 0)
        {
            bool ok = true;
            if (shared)
            {
                WfCopy c = { .src = fn };
                ok = wf_copy_room(arena, &c, 0, 0, 0);
                if (ok)
                {
                    c.out.fn.inst_count = n;
                    memcpy(c.out.fn.insts, fn->insts, (size_t)n * sizeof(*fn->insts));
                    c.out.fn.aux = fn->aux;
                    saved = wf_opt_ir_arena_alloc(arena, sizeof(*saved), 64);
                    ok = saved != NULL;
                }
                if (ok)
                {
                    *saved = *fn;
                    *fn = c.out.fn;
                }
            }
            if (ok)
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
                *changed = true;
            }
        }
    }
    arena->used = saved == NULL ? mark : arena->used;
    return saved;
}
