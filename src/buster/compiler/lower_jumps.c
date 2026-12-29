// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What the two readers need to know about jumps in one function (#6582, #6585). Included by lower.c.
#pragma once

#include <buster/compiler/engine.h>

#if BUSTER_WF_ENABLE_TRACE
#define BUSTER_WF_JUMP_COUNT(eng, field, n) do { if (BUSTER_UNLIKELY((eng)->census != NULL)) { (eng)->census->field += (n); } } while (0)
#else
#define BUSTER_WF_JUMP_COUNT(eng, field, n) ((void)0)
#endif

// The complete body, even while the reader's limit is the end of a statement expression or of unreachable code.
// The ordinary tile can be overwritten at the same address. Never identify its function by its address.
static inline void wf_jump_begin(WfEngine* eng, uint32_t start, uint32_t end, bool stored)
{
    WfJumpFacts* const j = &eng->jumps;
    j->expr = (WfJumpExpr){ 0 };
#if !BUSTER_WF_OPT
    (void)stored;
#else
    // Captured spans are disjoint and stable until wf_opt_reset_unit_cold. Either reader can go first.
    // A check, retry or fallback on the same body can keep its facts, but must place its labels again.
    // Both label tables check an old slot against the current count and name.
    if (stored && j->current && j->stored == eng->tile->kind && j->end == end && j->reading < UINT8_MAX)
    {
        j->reading += 1u;
        j->placed = false;
        j->back = 0u;
    }
    else
#endif
    {
        j->start = start;
        j->end = end;
        j->current = false;
        j->locals_indexed = false;
        j->local_count = 0u;
        j->origins = false;
#if BUSTER_WF_OPT
        j->stored = stored ? eng->tile->kind : NULL;
#endif
    }
}

#define BUSTER_WF_MAX_LOCAL_LABELS 1024u
#define BUSTER_WF_JUMP_LOCAL_BIT UINT32_C(0x80000000)

BUSTER_WF_PRESERVE_END_COLD_OZ
static WfJumpFacts* wf_jump_facts_cold(WfEngine* eng)
{
    WfJumpFacts* const j = &eng->jumps;
    if (!j->current)
    {
        j->current = true;
        j->reading = 1u;
        j->locals_indexed = false;
        j->used = 0u;
        j->local_count = 0u;
        j->back = 0u;
        j->computed = 0u;
        j->first = UINT32_MAX;
        j->last = 0u;
        j->placed = false;
        j->origins = false;
        j->cases = false;
        j->labeled = false;
        j->tree = false;
        j->scoped = false;
        j->count = 0u;
        j->first_addressed = 0u;
        j->last_addressed = 0u;
#if BUSTER_WF_OPT
        j->repeats_known = false;
#endif
    }
    return j;
}

static inline uint32_t wf_jump_row_idx(const WfEngine* eng, const WfJumpName* name)
{
    const WfJumpFacts* const j = &eng->jumps;
    return j->names != NULL && name >= j->names->rows && name < j->names->rows + j->used
               ? (uint32_t)(name - j->names->rows)
               : UINT32_MAX;
}

// Only the slot numbers are sparse. The full rows of a body sit together, even for identifiers
// far apart in a large unit. A stale slot either falls outside the current prefix or names a
// different identifier. Block-local label rows set BUSTER_WF_JUMP_LOCAL_BIT in row.id so they
// never alias a function-scope slot lookup. Rows never move.
BUSTER_WF_PRESERVE_END_COLD_OZ
static WfJumpName* wf_jump_name_cold(WfEngine* eng, uint32_t id)
{
    BUSTER_WF_JUMP_COUNT(eng, jump_names, 1u);
    WfJumpFacts* const j = wf_jump_facts_cold(eng);
    if (j->names == NULL)
    {
        j->names = (WfJumpNames*)wf_slab_alloc(&eng->slab, sizeof(WfJumpNames), 64u);
    }
    WfJumpName* name = &j->unavailable;
    if (j->names != NULL && id < BUSTER_WF_MAX_IDENTS)
    {
        uint32_t slot = j->names->slot[id];
        if (slot >= j->used || j->names->rows[slot].id != id)
        {
            if (j->used < BUSTER_WF_MAX_IDENTS)
            {
                slot = j->used++;
                j->names->slot[id] = slot;
                j->names->rows[slot] = (WfJumpName){ .id = id };
            }
            else
            {
                wf_fail_cold(eng, "jump fact table capacity exceeded");
                *name = (WfJumpName){ 0 };
                slot = UINT32_MAX;
            }
        }
        if (slot != UINT32_MAX)
        {
            name = &j->names->rows[slot];
        }
    }
    else
    {
        wf_fail_cold(eng, "jump fact table capacity exceeded");
        *name = (WfJumpName){ 0 };
    }
    return name;
}

static inline WfJumpName* wf_jump_name_by_slot_cold(WfEngine* eng, uint32_t slot, uint32_t id)
{
    WfJumpFacts* const j = wf_jump_facts_cold(eng);
    return j->names != NULL && slot < j->used ? &j->names->rows[slot] : wf_jump_name_cold(eng, id);
}

// Indexes every block-head GNU `__label__` declaration in the function body (#6779) with its enclosing
// compound statement [blk_start, blk_end) and a permanent WfJumpName row. Never runs unless `__label__` appears.
BUSTER_WF_PRESERVE_END_COLD
static void wf_jump_local_index_cold(WfEngine* eng)
{
    WfJumpFacts* const j = wf_jump_facts_cold(eng);
    if (!j->locals_indexed)
    {
        j->locals_indexed = true;
        j->local_count = 0u;
        if (j->names == NULL)
        {
            j->names = (WfJumpNames*)wf_slab_alloc(&eng->slab, sizeof(WfJumpNames), 64u);
        }
        if (j->locals == NULL)
        {
            j->locals = (WfJumpLocal*)wf_slab_alloc(&eng->slab, BUSTER_WF_MAX_LOCAL_LABELS * sizeof(WfJumpLocal), 64u);
        }
        const uint8_t* const kinds = eng->tile->kind;
        const uint32_t* const datas = eng->tile->data;
        const uint32_t end = j->end;
        if (j->names == NULL || j->locals == NULL || end > BUSTER_WF_TILE_MAX)
        {
            wf_fail_cold(eng, "local label table capacity exceeded");
        }
        else if (j->start < end && kinds[j->start] == WF_TOK_LBRACE)
        {
            WfLabelScan scan = {
                .next = j->start,
                .end = end,
                .start = true,
            };
            uint32_t open_stack[257];
            uint32_t first_stack[257];
            open_stack[0] = j->start;
            first_stack[0] = 0u;
            bool cap_exceeded = false;
            while (scan.next < end && !cap_exceeded)
            {
                const uint32_t t = scan.next;
                const uint8_t k = kinds[t];
                const uint8_t prev = t > 0u ? kinds[t - 1u] : WF_TOK_EOF;
                const bool colon = t + 1u < end && kinds[t + 1u] == WF_TOK_COLON;
                const bool at_start = scan.start;
                const bool in_case = scan.in_case && scan.brace == scan.case_brace && scan.paren == scan.case_paren;
                scan.start = false;
                scan.next = t + 1u;
                if (at_start && colon && (k == WF_TOK_IDENT || k == WF_TOK_KW_DEFAULT))
                {
                    scan.start = true;
                    scan.next = t + 2u;
                }
                else if (at_start && k == WF_TOK_KW_CASE)
                {
                    scan.in_case = true;
                    scan.case_brace = scan.brace;
                    scan.case_paren = scan.paren;
                    scan.case_question = 0u;
                }
                else if (in_case && k == WF_TOK_QUESTION)
                {
                    scan.case_question += 1u;
                }
                else if (in_case && k == WF_TOK_COLON)
                {
                    scan.in_case = scan.case_question > 0u;
                    scan.start = !scan.in_case;
                    scan.case_question -= scan.in_case ? 1u : 0u;
                }
                else if (k == WF_TOK_LBRACE)
                {
                    const bool block = at_start || prev == WF_TOK_LPAREN;
                    scan.brace += 1u;
                    if (scan.brace <= 256u)
                    {
                        wf_depth_bit_set(scan.block, scan.brace, block);
                        open_stack[scan.brace] = t;
                        first_stack[scan.brace] = j->local_count;
                    }
                    scan.start = block;
                    if (block && scan.brace <= 256u)
                    {
                        uint32_t q = t + 1u;
                        while (q < end && kinds[q] == WF_TOK_KW_LABEL && !cap_exceeded)
                        {
                            q += 1u;
                            while (q < end && kinds[q] != WF_TOK_SEMI && kinds[q] != WF_TOK_RBRACE && !cap_exceeded)
                            {
                                if (kinds[q] == WF_TOK_IDENT)
                                {
                                    const uint32_t id = datas[q];
                                    const uint32_t blk_first = first_stack[scan.brace];
                                    bool dup = false;
                                    for (uint32_t d = blk_first; d < j->local_count; d += 1u)
                                    {
                                        dup = dup || j->locals[d].ident_id == id;
                                    }
                                    if (!dup)
                                    {
                                        if (j->local_count < BUSTER_WF_MAX_LOCAL_LABELS && j->used < BUSTER_WF_MAX_IDENTS)
                                        {
                                            const uint32_t row = j->used++;
                                            j->names->rows[row] = (WfJumpName){ .id = id | BUSTER_WF_JUMP_LOCAL_BIT };
                                            j->locals[j->local_count++] = (WfJumpLocal){
                                                .ident_id = id,
                                                .blk_start = t,
                                                .blk_end = end,
                                                .row_idx = row,
                                            };
                                        }
                                        else
                                        {
                                            cap_exceeded = true;
                                        }
                                    }
                                    q += 1u;
                                    if (q < end && kinds[q] == WF_TOK_COMMA)
                                    {
                                        q += 1u;
                                    }
                                    else
                                    {
                                        break;
                                    }
                                }
                                else
                                {
                                    break;
                                }
                            }
                            if (q < end && kinds[q] == WF_TOK_SEMI)
                            {
                                q += 1u;
                            }
                            else
                            {
                                break;
                            }
                        }
                        scan.next = q;
                    }
                }
                else if (k == WF_TOK_RBRACE)
                {
                    if (scan.brace <= 256u)
                    {
                        for (uint32_t d = first_stack[scan.brace];
                             d < j->local_count && j->locals[d].blk_start == open_stack[scan.brace]; d += 1u)
                        {
                            j->locals[d].blk_end = t;
                        }
                        scan.start = wf_depth_bit(scan.block, scan.brace);
                    }
                    scan.brace -= scan.brace != 0u ? 1u : 0u;
                }
                else if (k == WF_TOK_LPAREN)
                {
                    scan.paren += 1u;
                    if (scan.paren <= 256u)
                    {
                        wf_depth_bit_set(
                            scan.header, scan.paren,
                            prev == WF_TOK_KW_IF || prev == WF_TOK_KW_WHILE || prev == WF_TOK_KW_FOR || prev == WF_TOK_KW_SWITCH);
                        wf_depth_bit_set(scan.attribute, scan.paren, at_start && prev == WF_TOK_KW_ATTRIBUTE);
                    }
                }
                else if (k == WF_TOK_RPAREN)
                {
                    if (scan.paren <= 256u)
                    {
                        scan.start = wf_depth_bit(scan.header, scan.paren) || wf_depth_bit(scan.attribute, scan.paren);
                    }
                    scan.paren -= scan.paren != 0u ? 1u : 0u;
                }
                else
                {
                    scan.start = (k == WF_TOK_SEMI && scan.brace <= 256u && wf_depth_bit(scan.block, scan.brace)) ||
                                 k == WF_TOK_KW_ELSE || k == WF_TOK_KW_DO ||
                                 (at_start && (k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_PRAGMA_PACK));
                }
            }
            if (cap_exceeded)
            {
                wf_fail_cold(eng, "local label table capacity exceeded");
            }
        }
    }
}

// Resolves label name ID at token position POS to its innermost enclosing `__label__` declaration,
// or to the function-scope label if no enclosing block declares ID.
BUSTER_WF_PRESERVE_END_COLD_OZ
static WfJumpName* wf_jump_resolve_cold(WfEngine* eng, uint32_t id, uint32_t pos)
{
    WfJumpFacts* const j = wf_jump_facts_cold(eng);
    WfJumpName* name = NULL;
    if (BUSTER_UNLIKELY(j->local_count != 0u))
    {
        for (uint32_t i = j->local_count; i != 0u && name == NULL; i -= 1u)
        {
            const WfJumpLocal* const loc = &j->locals[i - 1u];
            if (loc->ident_id == id && loc->blk_start < pos && pos < loc->blk_end)
            {
                name = &j->names->rows[loc->row_idx];
            }
        }
    }
    if (name == NULL)
    {
        name = wf_jump_name_cold(eng, id);
    }
    return name;
}

// Whether jump-fact row ROW can be reached by a computed goto at GOTO_POS:
// function-scope rows are always reachable; block-local rows are reachable only if their declaring block encloses GOTO_POS.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_jump_row_reachable_cold(const WfEngine* eng, uint32_t row, uint32_t goto_pos)
{
    const WfJumpFacts* const j = &eng->jumps;
    bool reachable = true;
    if (j->names != NULL && row < j->used && (j->names->rows[row].id & BUSTER_WF_JUMP_LOCAL_BIT) != 0u)
    {
        reachable = false;
        for (uint32_t i = 0u; i < j->local_count && !reachable; i += 1u)
        {
            const WfJumpLocal* const loc = &j->locals[i];
            if (loc->row_idx == row)
            {
                reachable = loc->blk_start < goto_pos && goto_pos < loc->blk_end;
            }
        }
    }
    return reachable;
}

// Whether a label placed at TARGET_POS can be reached by a computed goto at GOTO_POS: its address must be taken,
// and if it is a block-local label, its declaring block must enclose GOTO_POS.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_jump_target_reachable_cold(WfEngine* eng, uint32_t target_pos, uint32_t goto_pos)
{
    const uint32_t id = eng->tile->data[target_pos];
    const WfJumpName* const name = wf_jump_resolve_cold(eng, id, target_pos);
    return name->address != 0u && wf_jump_row_reachable_cold(eng, wf_jump_row_idx(eng, name), goto_pos);
}

// A token in the body is never zero. Record the first and last direct origin of each name, the last possible
// address of it (the same conservative && as for dead code) and the last computed jump. No label walk here.
BUSTER_WF_PRESERVE_END_COLD
static WfJumpFacts* wf_jump_origins_cold(WfEngine* eng)
{
    WfJumpFacts* const j = wf_jump_facts_cold(eng);
    if (!j->origins)
    {
        j->origins = true;
        const uint8_t* const kinds = eng->tile->kind;
        const uint32_t* const datas = eng->tile->data;
        const uint32_t end = j->end;
        for (uint32_t i = j->start + 1u; i < end; i += 64u)
        {
            BUSTER_WF_JUMP_COUNT(eng, jump_windows, 1u);
            const uint32_t n = end - i < 64u ? end - i : 64u;
            const __mmask64 in = _bzhi_u64(UINT64_MAX, n);
            const __m512i k = _mm512_maskz_loadu_epi8(in, kinds + i);
            const uint64_t cases = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_SWITCH)) |
                                   _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_CASE)) |
                                   _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_DEFAULT));
            j->cases |= cases != 0u;
            uint64_t hits = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_GOTO)) |
                            _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_LAND)) |
                            _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_LABEL));
            while (hits != 0u)
            {
                BUSTER_WF_JUMP_COUNT(eng, jump_origins, 1u);
                const uint32_t at = i + (uint32_t)_tzcnt_u64(hits);
                if (kinds[at] == WF_TOK_KW_LABEL)
                {
                    if (!j->locals_indexed)
                    {
                        wf_jump_local_index_cold(eng);
                    }
                }
                else if (at + 1u < end && kinds[at + 1u] == WF_TOK_IDENT)
                {
                    WfJumpName* const name = wf_jump_resolve_cold(eng, datas[at + 1u], at + 1u);
                    if (kinds[at] == WF_TOK_KW_GOTO)
                    {
                        j->first = j->first == UINT32_MAX ? at : j->first;
                        j->last = at;
                        name->first = name->first == 0u ? at : name->first;
                        name->last = at;
                        j->back = name->placed == j->reading ? at : j->back;
                    }
                    else
                    {
                        name->address = at;
                    }
                }
                else if (at + 1u < end && kinds[at] == WF_TOK_KW_GOTO && kinds[at + 1u] == WF_TOK_STAR)
                {
                    j->computed = at;
                }
                hits = _blsr_u64(hits);
            }
        }
    }
    return j;
}

// Placement may come before or after the one walk above. A forward reference alone does not count.
static inline void wf_jump_place(WfEngine* eng, WfJumpName* name)
{
    WfJumpFacts* const j = &eng->jumps;
    if (j->expr.end != 0u)
    {
        // A goto into a statement expression is invalid. No label already placed outside
        // can keep an object inside alive. The final operand is still inside, though.
        (void)wf_jump_origins_cold(eng);
        j->expr.placed = true;
        j->expr.back = name->last > j->expr.back ? name->last : j->expr.back;
    }
    name->placed = j->reading;
    j->placed = true;
    j->back = name->last > j->back ? name->last : j->back;
}

// On ill-formed input a jump can see several definitions at different stack depths. Preserve the earlier
// diagnostic at that jump. Group just the repeated names in the unused pos fields of the tree's leaves.
// Counted ranges are filled from the end so each name's definitions remain in token order.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_jump_duplicates_cold(WfEngine* eng, WfJumpTarget* targets, uint32_t n)
{
    const uint32_t* const datas = eng->tile->data;
    uint32_t tail = n;
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        const uint32_t t = targets[i].pos;
        WfJumpName* const name = wf_jump_resolve_cold(eng, datas[t], t);
        if (name->definitions > 1u && name->label < n)
        {
            tail += name->definitions;
            name->label = tail;
        }
    }
    for (uint32_t i = n; i != 0u; i -= 1u)
    {
        const uint32_t t = targets[i - 1u].pos;
        WfJumpName* const name = wf_jump_resolve_cold(eng, datas[t], t);
        if (name->definitions > 1u)
        {
            name->label -= 1u;
            targets[name->label].pos = t;
        }
    }
}

// Only scope and statement-expression queries need the grammar. Never mistake a bit field, a conditional's
// operand or an association of a _Generic for a label. The reader still diagnoses actual definitions in order.
BUSTER_WF_PRESERVE_END_COLD
static WfJumpFacts* wf_jump_labels_cold(WfEngine* eng)
{
    WfJumpFacts* const j = wf_jump_origins_cold(eng);
    if (!j->labeled)
    {
        j->labeled = true;
        if (j->targets == NULL)
        {
            j->targets = (WfJumpTarget*)wf_slab_alloc(&eng->slab, BUSTER_WF_TILE_MAX * sizeof(WfJumpTarget), 64u);
        }
        WfJumpTarget* const targets = j->targets;
        const uint32_t end = j->end;
        if (targets == NULL || end > BUSTER_WF_TILE_MAX)
        {
            wf_fail_cold(eng, "jump target table capacity exceeded");
        }
        else
        {
            const uint8_t* const kinds = eng->tile->kind;
            const uint32_t* const datas = eng->tile->data;
            WfLabelScan scan = {
                .next = j->start,
                .end = end,
                .start = true,
            };
            scan.block[0] = 1u;
            uint32_t n = 0u;
            bool duplicates = false;
            for (uint32_t t = wf_next_label_cold(kinds, &scan); t < end; t = wf_next_label_cold(kinds, &scan))
            {
                WfJumpName* const name = wf_jump_resolve_cold(eng, datas[t], t);
                if (name->definitions == 0u)
                {
                    name->label = n;
                    // A computed goto's cleanup check resolves only the first definition.
                    if (name->address != 0u)
                    {
                        j->first_addressed = j->first_addressed == 0u ? t : j->first_addressed;
                        j->last_addressed = t;
                    }
                }
                else
                {
                    duplicates = true;
                }
                name->definitions += 1u;
                targets[n++].pos = t;
            }
            if (duplicates)
            {
                wf_jump_duplicates_cold(eng, targets, n);
            }
            j->count = n;
            BUSTER_WF_JUMP_COUNT(eng, jump_grammar, scan.next - j->start);
        }
    }
    return j;
}

// Number of labels strictly before token p.
static inline uint32_t wf_jump_before(const WfEngine* eng, const WfJumpTarget* labels, uint32_t n, uint32_t p)
{
    (void)eng; // only the trace build counts the comparisons
    uint32_t lo = 0u;
    uint32_t hi = n;
    while (lo < hi)
    {
        BUSTER_WF_JUMP_COUNT(eng, jump_steps, 1u);
        const uint32_t mid = (lo + hi) >> 1;
        if (labels[mid].pos < p)
        {
            lo = mid + 1u;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

// At most two boundary nodes per level. A declaration's scope begins after pos and excludes end.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_jump_enters_cold(WfEngine* eng, uint32_t pos, uint32_t end)
{
    WfJumpFacts* const j = wf_jump_labels_cold(eng);
    WfJumpTarget* const targets = j->targets;
    const uint32_t n = j->count;
    if (!j->tree)
    {
        j->tree = true;
        const uint32_t* const datas = eng->tile->data;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            const uint32_t t = targets[i].pos;
            const WfJumpName* const name = wf_jump_resolve_cold(eng, datas[t], t);
            targets[n + i].first = name->first == 0u ? UINT32_MAX : name->first;
            targets[n + i].last = name->last;
        }
        for (uint32_t i = n; i > 1u;)
        {
            BUSTER_WF_JUMP_COUNT(eng, jump_steps, 1u);
            i -= 1u;
            const WfJumpTarget* const pair = &targets[2u * i];
            targets[i].first = pair[0].first < pair[1].first ? pair[0].first : pair[1].first;
            targets[i].last = pair[0].last > pair[1].last ? pair[0].last : pair[1].last;
        }
    }
    uint32_t lo = n + wf_jump_before(eng, targets, n, pos + 1u);
    uint32_t hi = n + (end == j->end ? n : wf_jump_before(eng, targets, n, end));
    bool into = false;
    while (!into && lo < hi)
    {
        BUSTER_WF_JUMP_COUNT(eng, jump_steps, 1u);
        if ((lo & 1u) != 0u)
        {
            into = targets[lo].first < pos || targets[lo].last >= end;
            lo += 1u;
        }
        if ((hi & 1u) != 0u)
        {
            hi -= 1u;
            into |= targets[hi].first < pos || targets[hi].last >= end;
        }
        lo >>= 1;
        hi >>= 1;
    }
    return into;
}

BUSTER_WF_COLD static uint32_t wf_whole_stmt_indexed_cold(WfEngine* eng, uint32_t p, uint32_t end, WfJumpScope* scopes);

BUSTER_WF_PRESERVE_END_COLD
static WfJumpScope* wf_jump_scopes_cold(WfEngine* eng)
{
    WfJumpFacts* const j = wf_jump_origins_cold(eng);
    if (!j->scoped)
    {
        j->scoped = true;
        if (j->scopes == NULL)
        {
            j->scopes = (WfJumpScope*)wf_slab_alloc(&eng->slab, BUSTER_WF_TILE_MAX * sizeof(WfJumpScope), 64u);
        }
        WfJumpScope* const scopes = j->scopes;
        const uint32_t start = j->start;
        const uint32_t end = j->end;
        if (scopes == NULL || end > BUSTER_WF_TILE_MAX)
        {
            wf_fail_cold(eng, "jump scope table capacity exceeded");
        }
        else
        {
            const WfTile* const tile = eng->tile;
            const uint8_t* const kinds = tile->kind;
            uint32_t blocks[257] = { 0 };
            uint32_t parens[257] = { 0 };
            uint32_t bracket = 0u;
            uint32_t next = end;
            uint32_t computed = end;
            for (uint32_t t = end; t > start + 1u;)
            {
                BUSTER_WF_JUMP_COUNT(eng, jump_scope_tokens, 1u);
                t -= 1u;
                const uint32_t bd = tile->brace_depth[t];
                const uint32_t pd = tile->paren_depth[t];
                const uint8_t k = kinds[t];
                const uint32_t block = blocks[bd] > t ? blocks[bd] : end;
                WfJumpScope* const s = &scopes[t];
                s->end = block;
                s->past = 0u;
                s->close = parens[pd];
                if (k == WF_TOK_RBRACE)
                {
                    blocks[bd + 1u] = t;
                }
                else if (k == WF_TOK_LBRACE)
                {
                    s->past = block < end ? block + 1u : end;
                    s->computed = computed;
                }
                else if (k == WF_TOK_KW_GOTO && kinds[t + 1u] == WF_TOK_STAR)
                {
                    computed = t;
                }
                else if (k == WF_TOK_RPAREN)
                {
                    parens[pd + 1u] = t;
                    s->loop = 0u;
                }
                else if (k == WF_TOK_LPAREN && parens[pd] > t)
                {
                    s->past = parens[pd] + 1u;
                    if (kinds[t - 1u] == WF_TOK_KW_FOR)
                    {
                        scopes[parens[pd]].loop = t - 1u;
                    }
                }
                else if (k == WF_TOK_RBRACKET)
                {
                    s->past = bracket;
                    bracket = t;
                }
                else if (k == WF_TOK_LBRACKET && bracket != 0u)
                {
                    s->past = bracket + 1u;
                    bracket = scopes[bracket].past;
                }
                else if (k == WF_TOK_KW_FOR || k == WF_TOK_KW_SWITCH)
                {
                    // Inner statements have already been seen. Skip a whole nested switch when
                    // looking for cases. An over-deep statement is reported only if queried.
                    s->past = wf_whole_stmt_indexed_cold(eng, t, end, scopes);
                    if (k == WF_TOK_KW_SWITCH)
                    {
                        next = s->peak > BUSTER_WF_MAX_CONTROL ? t : s->past < end ? scopes[s->past].next_case : end;
                    }
                }
                else if (k == WF_TOK_KW_CASE || (k == WF_TOK_KW_DEFAULT && kinds[t - 1u] != WF_TOK_COMMA))
                {
                    next = t;
                }
                s->next_case = next;
            }
        }
    }
    return j->end <= BUSTER_WF_TILE_MAX ? j->scopes : NULL;
}

// Only a later jump to a label already placed can make a list run again (#6323).
// An indirect jump can reach any such label. If the last one is outside the expression,
// use the same reverse index as the scope checks to find the next one after this brace.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_jump_back_cold(WfEngine* eng, uint32_t p)
{
    BUSTER_WF_JUMP_COUNT(eng, jump_lists, 1u);
    WfJumpFacts* const j = &eng->jumps;
    bool back = false;
    if (j->current && j->placed && p < j->end)
    {
        if (j->expr.end == 0u)
        {
            (void)wf_jump_origins_cold(eng);
            back = j->back >= p || j->computed >= p;
        }
        else if (j->expr.placed)
        {
            back = j->expr.back >= p || j->computed >= p;
            if (j->expr.back < p && j->computed >= j->expr.end)
            {
                const WfJumpScope* const scopes = wf_jump_scopes_cold(eng);
                back = scopes == NULL || scopes[p].computed < j->expr.end;
            }
        }
    }
    return back;
}

// A later declarator or operand can have a name even if this list has none. Test for
// the first identifier and the drop below the opening brace's depth in the same pass.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_jump_copy_cold(WfEngine* eng, uint32_t p, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    uint64_t names = 0u;
    uint64_t closed = 0u;
    if (p < limit && tile->kind[p] == WF_TOK_LBRACE && wf_jump_back_cold(eng, p))
    {
        const __m512i depth = _mm512_set1_epi8((char)tile->brace_depth[p]);
        for (uint32_t t = p + 1u; t < limit && (names | closed) == 0u; t += 64u)
        {
            BUSTER_WF_JUMP_COUNT(eng, jump_steps, 1u);
            const __mmask64 in = _bzhi_u64(UINT64_MAX, limit - t < 64u ? limit - t : 64u);
            names = _mm512_mask_cmpeq_epi8_mask(in, _mm512_maskz_loadu_epi8(in, tile->kind + t), _mm512_set1_epi8(WF_TOK_IDENT));
            closed = _mm512_mask_cmplt_epu8_mask(in, _mm512_maskz_loadu_epi8(in, tile->brace_depth + t), depth);
        }
    }
    const bool copy = _tzcnt_u64(names) < _tzcnt_u64(closed);
    BUSTER_WF_JUMP_COUNT(eng, jump_copies, copy ? 1u : 0u);
    return copy;
}

// For the outermost block the function end is already known, even in a clipped reader.
static inline uint32_t wf_jump_block_end(WfEngine* eng, uint32_t p)
{
    const WfJumpFacts* const j = &eng->jumps;
    const uint8_t* const depths = eng->tile->brace_depth;
    uint32_t end = j->end;
    if (depths[p] != depths[j->start])
    {
        const WfJumpScope* const scopes = j->scoped ? j->scopes : wf_jump_scopes_cold(eng);
        if (scopes != NULL)
        {
            end = scopes[p].end;
        }
    }
    return end;
}
