// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Code that can't run leaves nothing in the object (#6319). Programs are configured with `if` as well as with `#if`, so what a
// constant condition rules out may call functions that don't exist. This file has the parts that every such place uses:
//   - wf_obj_mark, wf_obj_rewind: how far the object goes, and taking it back there
//   - wf_dead_begin_cold, wf_dead_end_cold: around code that is lowered for its errors and types, and then taken back
//   - wf_unreached: whether control gets to the code that comes next, by the last micro-op
//   - wf_dead_entered_cold: whether a label or a case in some statements makes them run in spite of the code before them
//   - wf_behind_jump_cold, wf_after_jump_cold: the statements behind a jump
//   - wf_known_if_cold, wf_known_for_cold, wf_switch_label_cold: statements that a constant controls
//   - wf_sc_push_known_cold and what follows it: `&&`, `||` and `?:` with a constant operand
// Only the outermost code that can't run is marked. What is nested in it is lowered as any other code is, so the readers here nest
// once at most. The optimizing driver's IR has blocks that nothing leads to instead (compiler/opt/b1_sink.c).
// compiler/lower.c includes this file between its readers of expressions and those of statements.
//
// What the walk over statements calls lies with the cold readers around it, and the rest behind all code (`_END_`), where it moves
// nothing. docs/commands/wavefront-codegen.md says what all this costs other code.
#pragma once

#include <buster/compiler/engine.h>

BUSTER_WF_COLD static uint32_t wf_whole_stmt_end_cold(WfEngine* eng, uint32_t p, uint32_t end);
BUSTER_WF_COLD static uint32_t wf_fn_body_end_cold(const WfTile* tile, uint32_t p);
BUSTER_WF_PRESERVE_COLD_OZ static uint64_t wf_close_single_stmt_ctrl_cold(WfEngine* eng, uint32_t p, uint32_t body_end, uint32_t ctrl_sp);
#if BUSTER_WF_OPT_CODEGEN
BUSTER_WF_COLD static void wf_opt_note_reference_cold(uint32_t id);
#endif

// ---------------------------------------------------------------------------
// The object, taken back
// ---------------------------------------------------------------------------

BUSTER_WF_PRESERVE_END_COLD_OZ
static WfObjMark wf_obj_mark(const WfEngine* eng)
{
    return (WfObjMark){
        .text_used = eng->text_used,
        .rodata_used = eng->rodata_used,
        .data_used = eng->data_used,
        .bss_used = eng->bss_used,
        .tdata_used = eng->tdata_used,
        .tbss_used = eng->tbss_used,
        .text_align = eng->text_align,
        .rodata_align = eng->rodata_align,
        .data_align = eng->data_align,
        .bss_align = eng->bss_align,
        .tdata_align = eng->tdata_align,
        .tbss_align = eng->tbss_align,
        .reloc_count = eng->reloc_count,
        .data_reloc_count = eng->data_reloc_count,
        .data_reloc_max_off = eng->data_reloc_max_off,
        .other_used = eng->init_other.used,
        .other_reloc_count = eng->init_other.reloc_count,
        .other_reloc_max_off = eng->init_other.reloc_max_off,
        .sym_count = eng->sym_count,
        .local_sym_count = eng->local_sym_count,
        .tls_reloc_count = eng->tls_reloc_count,
        .sec_obj_count = eng->sec_obj_count,
        .realign_fn_count = eng->realign_fn_count,
        .eh_event_count = eng->eh_event_count,
        .raw_reloc_count = eng->raw_reloc_count,
    };
}

// Function ID is named by code that the object doesn't keep. If it is held back until something names it, as only a static one is,
// its own code may have errors that nobody has looked for: wf_name_dead_fns_cold has it read.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_note_dead_name_cold(WfEngine* eng, uint32_t id)
{
    const WfBind b = eng->binds[id];
    bool notes = id != 0u && wf_bind_sym_kind(b) == WF_SYM_FUNC && wf_bind_fn_is_static(b);
#if BUSTER_WF_OPT_CODEGEN
    wf_opt_note_reference_cold(id);
#endif
#if BUSTER_WF_OPT
    notes = notes && !wf_opt_should_capture(eng);
#endif
    const uint32_t n = eng->dead_name_count;
    if (notes && eng->dead_name_cap == 0u)
    {
        eng->dead_names = eng->dead_names_first;
        eng->dead_name_cap = BUSTER_WF_DEAD_NAMES_FIRST;
    }
    if (notes && n == eng->dead_name_cap)
    {
        uint32_t* const names = (uint32_t*)wf_grow_alloc_cold(eng, 2u * (uint64_t)n * sizeof(uint32_t));
        if (names != NULL)
        {
            memcpy(names, eng->dead_names, (size_t)n * sizeof(uint32_t));
            eng->dead_names = names;
            eng->dead_name_cap = 2u * n;
        }
        else
        {
            wf_fail_cold(eng, "out of memory for the names in code that can't run");
            notes = false;
        }
    }
    if (notes)
    {
        eng->dead_names[n] = id;
        eng->dead_name_count = n + 1u;
    }
}

// Whoever writes a section next finds zeros there, as it did.
static inline void wf_clear_section(uint8_t* bytes, uint32_t from, uint32_t to)
{
    if (from != to)
    {
        memset(bytes + from, 0, to - from);
    }
}

// Takes the object back to M.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_obj_rewind(WfEngine* eng, const WfObjMark* m)
{
    wf_clear_section(eng->rodata, m->rodata_used, eng->rodata_used);
    wf_clear_section(eng->data_sec, m->data_used, eng->data_used);
    wf_clear_section(eng->tdata, m->tdata_used, eng->tdata_used);
    bool renamed = false; // a symbol with a name of its own: an asm label's
    for (uint32_t si = m->sym_count; si < eng->sym_count; si += 1u)
    {
        const WfObjSym* const s = &eng->syms[si];
        const uint32_t id = (s->name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u ? s->name_off & ~BUSTER_WF_IDENT_SRC_BIT : 0u;
        if (id != 0u && eng->ident_sym_idx[id] == si)
        {
            // As it was: wf_set_ident_sym_idx would take the 0 for a change to a header's name, which costs the next unit of a batch
            // the headers' state.
            eng->ident_sym_idx[id] = 0u;
        }
        if (s->shndx == SHN_UNDEF)
        {
            wf_note_dead_name_cold(eng, id);
        }
        renamed = renamed || id == 0u;
    }
    if (renamed)
    {
        // Nothing leads from it to its identifier.
        const __m512i gone = _mm512_set1_epi32((int)m->sym_count);
        for (uint32_t id = 0u; id <= eng->ident_count; id += 16u)
        {
            const uint32_t left = eng->ident_count + 1u - id;
            const __mmask16 in = left >= 16u ? (__mmask16)0xFFFFu : (__mmask16)_bzhi_u32(0xFFFFu, left);
            const __mmask16 stale = _mm512_mask_cmpge_epu32_mask(in, _mm512_maskz_loadu_epi32(in, eng->ident_sym_idx + id), gone);
            _mm512_mask_storeu_epi32(eng->ident_sym_idx + id, stale, _mm512_setzero_si512());
        }
    }
    eng->text_used = m->text_used;
    eng->rodata_used = m->rodata_used;
    eng->data_used = m->data_used;
    eng->bss_used = m->bss_used;
    eng->tdata_used = m->tdata_used;
    eng->tbss_used = m->tbss_used;
    eng->text_align = m->text_align;
    eng->rodata_align = m->rodata_align;
    eng->data_align = m->data_align;
    eng->bss_align = m->bss_align;
    eng->tdata_align = m->tdata_align;
    eng->tbss_align = m->tbss_align;
    eng->reloc_count = m->reloc_count;
    eng->data_reloc_count = m->data_reloc_count;
    wf_data_reloc_index_cut(eng);
    eng->data_reloc_max_off = m->data_reloc_max_off;
    eng->init_other.used = m->other_used;
    eng->init_other.reloc_count = m->other_reloc_count;
    eng->init_other.reloc_max_off = m->other_reloc_max_off;
    eng->cur_fn_name_sym = eng->cur_fn_name_sym < m->sym_count ? eng->cur_fn_name_sym : 0u; // the function's `__func__`
    eng->sym_count = m->sym_count;
    eng->local_sym_count = m->local_sym_count;
    eng->tls_reloc_count = m->tls_reloc_count;
    eng->sec_obj_count = m->sec_obj_count;
    eng->realign_fn_count = m->realign_fn_count;
    eng->eh_event_count = m->eh_event_count;
    eng->raw_reloc_count = m->raw_reloc_count;
}

// ---------------------------------------------------------------------------
// Code that is lowered and taken back
// ---------------------------------------------------------------------------

// Marks the start of code that can't run. False inside other such code, which takes this back too.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_dead_begin_cold(WfEngine* eng)
{
    const bool outermost = !eng->dead;
    if (outermost)
    {
        eng->dead = true;
        eng->dead_mark = (WfDeadMark){
            .obj = wf_obj_mark(eng),
            .last_mop = wf_last_mop(eng),
            .mop_count = eng->mop_count,
            .flush_gen = eng->flush_gen,
            .label = eng->label_count,
            .label_data_fixup_count = eng->label_data_fixup_count,
            .eh_pending_count = eng->eh_pending_count,
            .fn_next_slot = eng->fn_next_slot,
            .fn_local_align = eng->fn_local_align,
            .fn_peak_callee = eng->fn_peak_callee,
        };
        eng->label_count += 1u;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eng->dead_mark.label));
    }
    return outermost;
}

// Takes back the code since wf_dead_begin_cold, which returned OUTERMOST, with all it put in the object. With DECLARES the code
// is a declaration that later code may name something of: then its objects, what they refer to and its frame slots stay.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_dead_end_cold(WfEngine* eng, bool outermost, bool declares)
{
    if (outermost)
    {
        WfDeadMark* const d = &eng->dead_mark;
        if (eng->flush_gen == d->flush_gen)
        {
            // Whether a function's prologue is trimmed must not depend on where its tile's flushes are, which these had a part in.
            eng->fn_dead_mops += eng->mop_count - d->mop_count;
            eng->mop_count = d->mop_count;
        }
        else
        {
            // Some of it is encoded, behind code from before it. Text, branches and relocations are in one order.
            wf_encode_flush(eng);
            wf_drain_raw_relocs_cold(eng);
            const uint32_t text = eng->failed ? eng->text_used : eng->label_off[d->label];
            d->obj.text_used = text;
            while (eng->patch_count != 0u && eng->patches[eng->patch_count - 1u].text_off >= text)
            {
                eng->patch_count -= 1u;
            }
            while (eng->reloc_count != 0u && eng->relocs[eng->reloc_count - 1u].offset >= text)
            {
                eng->reloc_count -= 1u;
            }
            while (eng->tls_reloc_count != 0u && eng->tls_relocs[eng->tls_reloc_count - 1u].offset >= text)
            {
                eng->tls_reloc_count -= 1u;
            }
            while (eng->eh_event_count != 0u && eng->eh_events[eng->eh_event_count - 1u].text_off >= text)
            {
                eng->eh_event_count -= 1u;
            }
            d->obj.reloc_count = eng->reloc_count;
            d->obj.tls_reloc_count = eng->tls_reloc_count;
            d->obj.eh_event_count = eng->eh_event_count;
            d->obj.raw_reloc_count = 0u;
            eng->last_mop = d->last_mop;
        }
        eng->eh_pending_count = d->eh_pending_count;
        if (!declares)
        {
            wf_obj_rewind(eng, &d->obj);
            eng->label_data_fixup_count = d->label_data_fixup_count;
            eng->fn_next_slot = d->fn_next_slot;
            eng->fn_local_align = d->fn_local_align;
            eng->fn_peak_callee = d->fn_peak_callee;
        }
        else
        {
            eng->text_used = d->obj.text_used;
            eng->reloc_count = d->obj.reloc_count;
            eng->tls_reloc_count = d->obj.tls_reloc_count;
            eng->eh_event_count = d->obj.eh_event_count;
            eng->raw_reloc_count = d->obj.raw_reloc_count;
            // An undefined symbol that no object's value names goes too, if it is at the end of the table.
            bool last = eng->data_reloc_count == d->obj.data_reloc_count && eng->init_other.reloc_count == d->obj.other_reloc_count;
            while (last && eng->sym_count > d->obj.sym_count)
            {
                const uint32_t si = eng->sym_count - 1u;
                const WfObjSym* const sym = &eng->syms[si];
                const uint32_t id = (sym->name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u ? sym->name_off & ~BUSTER_WF_IDENT_SRC_BIT : 0u;
                last = id != 0u && sym->shndx == SHN_UNDEF && eng->ident_sym_idx[id] == si;
                if (last)
                {
                    eng->ident_sym_idx[id] = 0u;
                    eng->sym_count = si;
                    wf_note_dead_name_cold(eng, id);
                }
            }
        }
        eng->dead = false;
    }
}

// ---------------------------------------------------------------------------
// Statements that can't run
// ---------------------------------------------------------------------------

// Lowers the statements [s, e), inside ctrl_sp control frames, and takes their code back. With DECLARES they are one declaration.
BUSTER_WF_PRESERVE_COLD_OZ
static void wf_dead_statements_cold(WfEngine* eng, uint32_t s, uint32_t e, uint32_t ctrl_sp, bool declares)
{
    if (BUSTER_UNLIKELY(ctrl_sp + 1u >= BUSTER_WF_MAX_CONTROL))
    {
        wf_fail_cold(eng, "control stack capacity exceeded");
    }
    else
    {
        const bool outermost = wf_dead_begin_cold(eng);
        const uint32_t body_end = eng->fn_body_end;
        const uint32_t base = eng->walk_base;
        eng->fn_body_end = e;
        eng->walk_base = ctrl_sp + 1u;
        eng->ctrl[ctrl_sp].target_bdepth = 0u;
        eng->ctrl[ctrl_sp].kind = 0u;
        wf_lower_function_body_fast(eng, eng->tile, s, e);
        eng->fn_body_end = body_end;
        eng->walk_base = base;
        wf_dead_end_cold(eng, outermost, declares);
    }
}

// Lowers the statement [s, e) of a loop, which a `break` and a `continue` in it need, and takes its code back.
BUSTER_WF_PRESERVE_COLD_OZ
static void wf_dead_loop_cold(WfEngine* eng, uint32_t s, uint32_t e, uint32_t ctrl_sp)
{
    if (ctrl_sp < BUSTER_WF_MAX_CONTROL)
    {
        // The jumps to these labels go with the rest.
        eng->ctrl_leaves[ctrl_sp] = 0u;
        wf_ctrl_push(&eng->ctrl[ctrl_sp], WF_CTRL_ENDLESS, 255u, 0u, 0u, 0u, 0u, eng->undo_count);
    }
    wf_dead_statements_cold(eng, s, e, ctrl_sp + 1u, false);
}

// The first token in [p, end) that is of kind A, B or C, or END.
static uint32_t wf_next_of_kinds(const uint8_t* kinds, uint32_t p, uint32_t end, uint8_t a, uint8_t b, uint8_t c)
{
    uint64_t found = 0u;
    while (found == 0u && p < end)
    {
        const uint32_t n = end - p < 64u ? end - p : 64u;
        const __mmask64 in = n == 64u ? ~UINT64_C(0) : (UINT64_C(1) << n) - 1u;
        const __m512i k = _mm512_maskz_loadu_epi8(in, kinds + p);
        found = _mm512_mask_cmpeq_epi8_mask(in, k, _mm512_set1_epi8((char)a)) | _mm512_mask_cmpeq_epi8_mask(in, k, _mm512_set1_epi8((char)b)) |
                _mm512_mask_cmpeq_epi8_mask(in, k, _mm512_set1_epi8((char)c));
        p += found != 0u ? (uint32_t)__builtin_ctzll(found) : n;
    }
    return p;
}

// The first `case` or `default` in [p, end) of a switch that is open at p, or END.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_next_case_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    bool found = false;
    while (p < end && !found)
    {
        p = wf_next_of_kinds(kinds, p, end, WF_TOK_KW_CASE, WF_TOK_KW_DEFAULT, WF_TOK_KW_SWITCH);
        if (p < end && kinds[p] == WF_TOK_KW_SWITCH)
        {
            p = wf_whole_stmt_end_cold(eng, p, end);
        }
        else if (p < end)
        {
            // Behind a comma `default` is an association of a _Generic.
            found = kinds[p] == WF_TOK_KW_CASE || kinds[p - 1u] != WF_TOK_COMMA;
            p += found ? 0u : 1u;
        }
    }
    return p;
}

// The token behind the first `goto` or `&&` among the N <= 64 tokens at FROM that names the label NAME, or 0. IN_BODY gets whether
// the tokens are all in the function's body; those beyond its end aren't looked at.
static inline __attribute__((always_inline)) uint32_t wf_label_named_in(const WfTile* tile, uint32_t name, uint32_t from, uint32_t n, bool* in_body)
{
    const __mmask64 in = n == 64u ? ~UINT64_C(0) : (UINT64_C(1) << n) - 1u;
    const __m512i k = _mm512_maskz_loadu_epi8(in, tile->kind + from);
    const __mmask64 next = _mm512_mask_cmpeq_epi8_mask(in, _mm512_maskz_loadu_epi8(in, tile->kind + from + 1u), _mm512_set1_epi8((char)WF_TOK_IDENT));
    const __m512i depth = _mm512_maskz_loadu_epi8(in, tile->brace_depth + from);
    const uint64_t out = _mm512_mask_testn_epi8_mask(in, depth, depth);
    const uint64_t body = out == 0u ? ~UINT64_C(0) : (out & -out) - 1u;
    uint64_t names = (_mm512_mask_cmpeq_epi8_mask(next, k, _mm512_set1_epi8((char)WF_TOK_KW_GOTO)) |
                      _mm512_mask_cmpeq_epi8_mask(next, k, _mm512_set1_epi8((char)WF_TOK_LAND))) &
                     body;
    uint32_t result = 0u;
    while (names != 0u && result == 0u)
    {
        const uint32_t at = from + (uint32_t)__builtin_ctzll(names);
        result = tile->data[at + 1u] == name ? at + 1u : 0u;
        names = _blsr_u64(names);
    }
    *in_body = out == 0u;
    return result;
}

// Whether a `goto` or a `&&` that has been read names the label NAME. Each has made an entry for it, also one that can't run.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_label_named_before_cold(const WfEngine* eng, uint32_t name)
{
    bool found = false;
    for (uint32_t i = 0u; i < eng->goto_label_count && !found; i += 1u)
    {
        found = eng->goto_labels[i].ident_id == name;
    }
    return found;
}

// Whether one from token AT on, in the same function, does.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_label_named_behind_cold(const WfTile* tile, uint32_t name, uint32_t at)
{
    uint32_t found = 0u;
    bool body = true;
    while (body && found == 0u && at < tile->count)
    {
        const uint32_t n = tile->count - at < 64u ? tile->count - at : 64u;
        found = wf_label_named_in(tile, name, at, n, &body);
        at += n;
    }
    return found != 0u;
}

// Whether something outside the statements [s, e) can jump into them: a switch around them, or a goto or a `&&` that names a
// label in them.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_dead_entered_cold(WfEngine* eng, uint32_t s, uint32_t e)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    bool entered = wf_next_case_cold(eng, s, e) < e;
    // Only a name in front of a `:` can be a label, which few statements have.
    uint32_t colon = entered ? e : wf_next_of_kinds(kinds, s, e, WF_TOK_COLON, WF_TOK_COLON, WF_TOK_COLON);
    while (colon < e && (colon == s || kinds[colon - 1u] != WF_TOK_IDENT))
    {
        colon = wf_next_of_kinds(kinds, colon + 1u, e, WF_TOK_COLON, WF_TOK_COLON, WF_TOK_COLON);
    }
    if (colon < e)
    {
        WfLabelScan scan = { .next = s, .end = e, .start = true };
        scan.block[0] = 1u;
        for (uint32_t l = wf_next_label_cold(kinds, &scan); l < e && !entered; l = wf_next_label_cold(kinds, &scan))
        {
            entered = wf_label_named_before_cold(eng, tile->data[l]) || wf_label_named_behind_cold(tile, tile->data[l], e);
        }
    }
    return entered;
}

// Reads the statements from p on that control doesn't get to, as nothing jumps into them. They are in a block, behind a
// statement whose end is unreached. Returns where the first one starts that may run, or where the block ends.
BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_after_jump_cold(WfEngine* eng, uint32_t p, uint32_t ctrl_sp)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t end = eng->fn_body_end;
    bool skips = !eng->dead;
    while (skips && !eng->failed && p < end && kinds[p] != WF_TOK_RBRACE && kinds[p] != WF_TOK_KW_CASE && kinds[p] != WF_TOK_KW_DEFAULT)
    {
        // Macros leave a second `;` behind a call that doesn't return: nearly all that Lua has here.
        const bool empty = kinds[p] == WF_TOK_SEMI;
        // An interpreter's `goto *to[*p]; add: { ... }` has a label in front of each long statement, which its table names, and its
        // `goto *to[*p]; { add: ... }` one inside all of them.
        const uint32_t first = p + (kinds[p] == WF_TOK_LBRACE ? 1u : 0u);
        const bool label = kinds[first] == WF_TOK_IDENT && kinds[first + 1u] == WF_TOK_COLON;
        const bool known = label && wf_label_named_before_cold(eng, tile->data[first]);
        // A pragma is read by itself: a label or a `case` may stand behind it.
        const uint32_t e = known ? p : empty || kinds[p] == WF_TOK_PRAGMA_PACK ? p + 1u : wf_whole_stmt_end_cold(eng, p, end);
        skips = empty || (!known && !wf_dead_entered_cold(eng, p, e));
        if (skips && !empty)
        {
            wf_dead_statements_cold(eng, p, e, ctrl_sp, wf_stmt_kind_cold(eng, p, e) == WF_STMT_DECLARATION);
        }
#if BUSTER_WF_ENABLE_TRACE
        if (empty)
        {
            wf_census_skip(eng, WF_CSKIP_STMT_SEMI, 1u);
        }
#endif
        p = skips ? e : p;
    }
    return p;
}

// Whether statements that can't run may stand at a token of kind K, behind a jump.
// One bit for the three that say no, as clang makes a branch of each comparison: which one stands there changes from jump to jump.
static inline __attribute__((always_inline)) bool wf_stmt_follows(uint8_t k)
{
    _Static_assert(WF_TOK_RBRACE < 64 && WF_TOK_KW_CASE >= 64 && WF_TOK_KW_DEFAULT < 128, "each in its mask");
    const uint64_t labels = (UINT64_C(1) << (WF_TOK_KW_CASE - 64)) | (UINT64_C(1) << (WF_TOK_KW_DEFAULT - 64));
    const uint64_t ends = k < 64u ? UINT64_C(1) << WF_TOK_RBRACE : k < 128u ? labels : 0u;
    return ((ends >> (k & 63u)) & 1u) == 0u;
}

// Where the walk goes on at p, which is behind a jump in a block.
BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_behind_jump_cold(WfEngine* eng, uint32_t p, uint32_t ctrl_sp)
{
    return wf_stmt_follows(eng->tile->kind[p]) ? wf_after_jump_cold(eng, p, ctrl_sp) : p;
}

// Where the walk goes on behind a statement of a block, which ends at p.
static inline __attribute__((always_inline)) uint32_t wf_behind_stmt(WfEngine* eng, uint32_t p, uint32_t ctrl_sp)
{
    return BUSTER_UNLIKELY(wf_unreached(eng)) ? wf_behind_jump_cold(eng, p, ctrl_sp) : p;
}

// The walk's state, (ctrl_sp << 8 | the innermost frame's brace depth) << 32 | p, behind a statement that ends at p.
BUSTER_WF_PRESERVE_COLD_OZ
static uint64_t wf_stmt_done_cold(WfEngine* eng, uint32_t p, uint32_t ctrl_sp)
{
    uint64_t result;
    const uint32_t top_bd = eng->ctrl[ctrl_sp - 1u].target_bdepth;
    if (top_bd == 255u)
    {
        result = wf_close_single_stmt_ctrl_cold(eng, p, eng->fn_body_end, ctrl_sp);
    }
    else
    {
        result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)wf_behind_stmt(eng, p, ctrl_sp);
    }
    return result;
}

// Opens a frame of KIND for the statement at p, and returns the walk's state.
BUSTER_WF_PRESERVE_COLD_OZ
static uint64_t wf_ctrl_open_cold(WfEngine* eng, uint32_t p, uint32_t ctrl_sp, uint8_t kind, uint32_t lbl_head, uint32_t lbl_end)
{
    const WfTile* const tile = eng->tile;
    const bool braced = p < eng->fn_body_end && tile->kind[p] == WF_TOK_LBRACE;
    const uint8_t depth = braced ? tile->brace_depth[p] : 255u;
    if (ctrl_sp < BUSTER_WF_MAX_CONTROL)
    {
        eng->ctrl_leaves[ctrl_sp] = 0u;
        wf_ctrl_push(&eng->ctrl[ctrl_sp], kind, depth, lbl_head, lbl_end, 0u, 0u, eng->undo_count);
        ctrl_sp += 1u;
    }
    else
    {
        wf_fail_cold(eng, "control stack capacity exceeded");
    }
    return ((uint64_t)((ctrl_sp << 8) | (uint32_t)depth) << 32) | (uint64_t)(p + (braced ? 1u : 0u));
}

// Goes on at p, behind the condition of an `if` or a `while`, which is known: COND is what wf_emit_cond returned. LBL_END is what a
// condition that doesn't hold would have jumped to, and a loop's head is the label before it.
BUSTER_WF_PRESERVE_COLD_OZ
static uint64_t wf_known_if_cold(WfEngine* eng, uint32_t p, uint32_t ctrl_st, uint32_t lbl_end, bool is_while, uint64_t cond)
{
    const uint32_t ctrl_sp = ctrl_st >> 8;
    const bool holds = (cond >> 32) == BUSTER_WF_COND_ALWAYS;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t end = eng->fn_body_end;
    uint64_t result;
    if (holds)
    {
        // The statement runs. An `else` is met at its end.
        result = is_while ? wf_ctrl_open_cold(eng, p, ctrl_sp, WF_CTRL_ENDLESS, lbl_end - 1u, lbl_end)
                          : wf_ctrl_open_cold(eng, p, ctrl_sp, WF_CTRL_KNOWN_IF, 0u, 0u);
    }
    else
    {
        const uint32_t e = wf_whole_stmt_end_cold(eng, p, end);
        if (wf_dead_entered_cold(eng, p, e))
        {
            wf_em_raw(eng, WF_MOP_JMP_REL32 | (2u << 6) | (BUSTER_WF_MOP_FLAG_BRANCH << 20), lbl_end);
            result = wf_ctrl_open_cold(eng, p, ctrl_sp, is_while ? WF_CTRL_WHILE : WF_CTRL_IF, lbl_end - (is_while ? 1u : 0u), lbl_end);
        }
        else
        {
            if (is_while)
            {
                wf_dead_loop_cold(eng, p, e, ctrl_sp);
            }
            else
            {
                wf_dead_statements_cold(eng, p, e, ctrl_sp, false);
            }
            // What an `else` controls is the next statement, wherever this one stands.
            result = !is_while && e < end && kinds[e] == WF_TOK_KW_ELSE
                         ? ((uint64_t)((ctrl_sp << 8) | (uint32_t)eng->ctrl[ctrl_sp - 1u].target_bdepth) << 32) | (uint64_t)(e + 1u)
                         : wf_stmt_done_cold(eng, e, ctrl_sp);
        }
    }
    return result;
}

// Behind the statement of the `for` in control frame IDX, whose end control doesn't get to: its step can't run either, unless a
// `continue` gets there. Returns wf_dead_begin_cold's OUTERMOST for it.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_dead_step_begin_cold(WfEngine* eng, uint32_t idx)
{
    return (eng->ctrl_leaves[idx] & BUSTER_WF_LEAVES_ROUND) == 0u && wf_dead_begin_cold(eng);
}

// Reads the statement at p of a `for` whose condition is known not to hold, and then its step [step_s, step_e). Returns where
// the statement ends, or 0, having read nothing, when something jumps into it.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_known_for_cold(WfEngine* eng, uint32_t p, uint32_t step_s, uint32_t step_e, uint32_t ctrl_sp)
{
    uint32_t e = wf_whole_stmt_end_cold(eng, p, eng->fn_body_end);
    if (wf_dead_entered_cold(eng, p, e))
    {
        e = 0u;
    }
    else
    {
        const bool outermost = wf_dead_begin_cold(eng);
        wf_dead_loop_cold(eng, p, e, ctrl_sp);
        if (step_s < step_e)
        {
            wf_lower_expr_unused(eng, step_s, step_e);
        }
        wf_dead_end_cold(eng, outermost, false);
    }
    return e;
}

// ---------------------------------------------------------------------------
// A switch on a constant
// ---------------------------------------------------------------------------

// Whether VAL .. HI, a case's values, have the one that the innermost open switch is on.
static bool wf_switch_chooses(const WfEngine* eng, int64_t val, int64_t hi)
{
    const uint32_t cond_ty = eng->switch_stack[eng->switch_depth - 1u].cond_ty;
    const uint32_t csz = wf_ty_size_log2(cond_ty);
    const bool is_unsigned = wf_switch_case_unsigned(cond_ty);
    const int64_t lo = wf_switch_case_norm(val, cond_ty);
    const int64_t up = wf_switch_case_norm(hi, cond_ty);
    const int64_t at = wf_switch_case_norm(eng->switch_known[eng->switch_depth - 1u].value, cond_ty);
    const uint32_t rsz = csz < 2u ? 2u : csz;
    // A range from `at` to a value below it is empty.
    return !wf_switch_range_empty(lo, at, rsz, is_unsigned) && !wf_switch_range_empty(at, up, rsz, is_unsigned);
}

// Whether a case behind a switch's `default` has the value that the switch is on.
typedef enum WfLaterCase WfLaterCase;
enum WfLaterCase
{
    WF_LATER_CASE_NONE,
    WF_LATER_CASE_HAS_IT,
    WF_LATER_CASE_UNSURE, // one names something that may be declared only between here and there
};

BUSTER_WF_PRESERVE_END_COLD_OZ
static WfLaterCase wf_later_case_cold(WfEngine* eng, uint32_t p)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t end = wf_whole_stmt_end_cold(eng, eng->switch_known[eng->switch_depth - 1u].body, eng->fn_body_end);
    WfLaterCase result = WF_LATER_CASE_NONE;
    uint32_t q = wf_next_case_cold(eng, p, end);
    while (q < end && result == WF_LATER_CASE_NONE)
    {
        q += 1u;
        if (kinds[q - 1u] == WF_TOK_KW_CASE)
        {
            bool clear = true;
            for (uint32_t t = q; t < end && clear && kinds[t] != WF_TOK_COLON; t += 1u)
            {
                const WfBind b = kinds[t] == WF_TOK_IDENT ? eng->binds[datas[t]] : 0u;
                clear = kinds[t] != WF_TOK_IDENT || wf_bind_is_imm(b) || wf_bind_is_enum_const(b) ||
                        wf_bind_sym_kind(b) == WF_SYM_TYPEDEF;
            }
            result = clear ? WF_LATER_CASE_NONE : WF_LATER_CASE_UNSURE;
            if (clear)
            {
                const int64_t val = wf_eval_const_expr_cold(eng, q, end, &q);
                int64_t hi = val;
                if (q + 3u < end && kinds[q] == WF_TOK_DOT)
                {
                    hi = wf_eval_const_expr_cold(eng, q + 3u, end, &q);
                }
                result = wf_switch_chooses(eng, val, hi) ? WF_LATER_CASE_HAS_IT : WF_LATER_CASE_NONE;
            }
        }
        q = wf_next_case_cold(eng, q, end);
    }
    return result;
}

// Places the label LBL of a `case` with the values VAL .. HI, or of a `default`, whose `:` is before p, and returns the walk's
// state. In a switch on a known value only the label that the value chooses starts code.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint64_t wf_switch_label_cold(WfEngine* eng, uint32_t p, uint32_t ctrl_sp, uint32_t lbl, bool is_default, int64_t val, int64_t hi)
{
    WfSwitchKnown* const on = eng->switch_depth != 0u ? &eng->switch_known[eng->switch_depth - 1u] : NULL;
    const uint32_t top_bd = eng->ctrl[ctrl_sp - 1u].target_bdepth;
    uint64_t result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
    bool jumped_to = true;
    if (BUSTER_UNLIKELY(on != NULL && on->known))
    {
        const WfLaterCase later = is_default && !on->placed ? wf_later_case_cold(eng, p) : WF_LATER_CASE_NONE;
        const bool chosen = is_default ? !on->placed && later == WF_LATER_CASE_NONE : wf_switch_chooses(eng, val, hi);
        lbl = chosen ? eng->switch_stack[eng->switch_depth - 1u].dispatch_lbl : lbl;
        on->placed = on->placed || chosen;
        jumped_to = chosen || later == WF_LATER_CASE_UNSURE;
    }
    if (jumped_to)
    {
        wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), lbl);
    }
    else if (top_bd != 255u)
    {
        result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)wf_behind_stmt(eng, p, ctrl_sp);
    }
    else if (wf_unreached(eng) && !eng->dead)
    {
        const uint32_t e = wf_whole_stmt_end_cold(eng, p, eng->fn_body_end);
        if (!wf_dead_entered_cold(eng, p, e))
        {
            wf_dead_statements_cold(eng, p, e, ctrl_sp, false);
            result = wf_stmt_done_cold(eng, e, ctrl_sp);
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// `&&`, `||` and `?:` with a constant operand
// ---------------------------------------------------------------------------

// Whether V, an operand of `&&`, `||` or `!` or a condition, is a constant whose truth is known here, *HOLDS.
static inline __attribute__((always_inline)) bool wf_val_known(WfVal v, bool* holds)
{
    const uint32_t ty = wf_val_type(v);
    *holds = wf_val_disp(v) != 0;
    return (v & (BUSTER_WF_VAL_IMM | BUSTER_WF_VAL_LVAL)) == BUSTER_WF_VAL_IMM &&
           ((ty & BUSTER_WF_TY_PTR_MASK) != 0u || (ty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_I128 | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) == 0u);
}

// Pushes an operator whose left operand is known, with META and the value WAITS, which stands for it: the end of
// wf_expr_sc_push_io_cold and wf_expr_tern_push_cold.
static void wf_push_known(WfEngine* eng, uint64_t meta, WfVal waits)
{
    const uint32_t vsp = (uint32_t)eng->expr_io[1];
    const uint32_t otop = (uint32_t)eng->expr_io[3];
    uint32_t d_osp = (uint32_t)eng->expr_io[2];
    eng->expr_sc_meta[eng->expr_stk_top + vsp] = meta;
    eng->expr_vstk[eng->expr_stk_top + vsp] = waits;
    if (otop != 0u)
    {
        eng->expr_ostk[eng->expr_stk_top + (d_osp & 0x3fu)] = otop;
        d_osp += 1u;
    }
    eng->expr_io[1] = vsp + 1u;
    eng->expr_io[2] = d_osp;
    eng->expr_io[3] = (uint32_t)eng->expr_io[5] & ~UINT32_C(0x8000);
}

// Whether wf_expr_sc_push_io_cold's or wf_expr_tern_push_cold's left operand is a constant whose truth is known here, *HOLDS.
static bool wf_push_is_known(const WfEngine* eng, bool* holds)
{
    return (((uint32_t)eng->expr_io[2] >> 12) & 15u) == 0u && wf_val_known(eng->expr_io[4], holds);
}

// wf_expr_sc_push_io_cold for a constant left operand of `&&` (1) or `||` (2): either the right operand can't run, and is taken
// back, or the left one has no part in the value. Returns false, having done nothing, if it isn't known or there is no room.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_sc_push_known_cold(WfEngine* eng)
{
    bool holds = false;
    const uint32_t push_op = (uint32_t)eng->expr_io[5];
    const uint32_t vsp = (uint32_t)eng->expr_io[1];
    const bool known = wf_push_is_known(eng, &holds);
    const bool chain = vsp > 0u && (uint32_t)eng->expr_io[3] == (push_op & ~UINT32_C(0x8000));
    const bool done = known && (chain || wf_expr_push_room(eng, vsp, (uint32_t)eng->expr_io[2]));
    if (done)
    {
        uint64_t* const meta = &eng->expr_sc_meta[eng->expr_stk_top + vsp - (chain ? 1u : 0u)];
        if (!chain)
        {
            const uint32_t lbl = eng->label_count++;
            const uint64_t first = ((uint64_t)(eng->flush_gen & 0xffffu) << 48) | ((uint64_t)(eng->mop_count & 0xffffu) << 32) | (uint64_t)lbl;
            wf_push_known(eng, first, wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0));
        }
        if ((*meta & BUSTER_WF_SC_DECIDED) == 0u && ((push_op & 7u) == 1u) != holds)
        {
            *meta |= BUSTER_WF_SC_DECIDED | (wf_dead_begin_cold(eng) ? BUSTER_WF_SC_OUTERMOST : 0u);
        }
    }
    return done;
}

// The value of `&&` or `||`, whose entry is SAVED, if it is known: that of a left operand, or that of the last one, V. It goes to
// expr_io[1]. Returns false, having emitted nothing, if it isn't.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_sc_reduce_known_cold(WfEngine* eng, uint64_t saved, uint32_t sc, WfVal v, uint32_t cc)
{
    bool holds = false;
    const bool last_known = cc == 0u && wf_val_known(v, &holds);
    const bool decided = (saved & BUSTER_WF_SC_DECIDED) != 0u;
    const bool decides = decided || (last_known && (sc == 1u) != holds);
    const bool known = decides || (last_known && (saved & BUSTER_WF_SC_BRANCHES) == 0u);
    if (known)
    {
        if (decided)
        {
            if ((wf_val_type(v) & BUSTER_WF_TY_PTR_MASK) == 0u && (wf_val_type(v) & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) != 0u)
            {
                // It can't run, but like any operand it has to convert to a truth value (C17 6.5.13p2, 6.5.14p2).
                (void)wf_emit_cast_cold(eng, v, wf_ty_bool(), WF_REG_RAX);
            }
            wf_dead_end_cold(eng, (saved & BUSTER_WF_SC_OUTERMOST) != 0u, false);
        }
        if ((saved & BUSTER_WF_SC_BRANCHES) != 0u)
        {
            // The operands before the one that decides are still evaluated, up to one that decides by itself.
            wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), (uint32_t)saved & BUSTER_WF_SC_LABEL_MASK);
        }
        eng->expr_io[1] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), decides == (sc == 2u) ? 1 : 0);
    }
    return known;
}

static inline bool wf_ty_is_plain_void(uint32_t ty)
{
    return (ty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID;
}

// V, the operand of `?:` that a constant condition chooses, as the operator's value: converted to the type that it has with the
// other operand's, OTHER, and in TREG unless it is a constant. The types are in the order of the source when V is the second operand.
// SAVED has what is known about the operands, and F_NULL says whether the third is a null pointer constant.
BUSTER_WF_PRESERVE_END_COLD_OZ
static WfVal wf_cond_chosen_cold(WfEngine* eng, WfVal v, uint32_t other, bool second, uint64_t saved, bool f_null)
{
    const uint8_t treg = (uint8_t)(saved & 15u);
    WfVal result;
    const uint32_t vty = wf_val_type(v);
    const uint32_t tty = second ? vty : other;
    const uint32_t fty = second ? other : vty;
    // GNU C has one of type void beside a scalar.
    if (wf_ty_is_plain_void(vty) || wf_ty_is_plain_void(other))
    {
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, BUSTER_WF_TY_VOID, 0);
    }
    else if (BUSTER_UNLIKELY(wf_arms_are_odd(tty, fty)) && wf_arms_invalid_cold(eng, wf_ty_promote_bitfield(tty), wf_ty_promote_bitfield(fty)))
    {
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
    }
    else if (wf_ty_tern_in_memory(tty) || wf_ty_tern_in_memory(fty))
    {
        const uint32_t rty = wf_tern_mem_type_cold(eng, tty, fty);
        const bool same = vty == rty || (wf_ty_is_ldouble(rty) && wf_ty_ldouble_same(vty, rty));
        const bool converts = !same && ((rty & BUSTER_WF_TY_STRUCT) == 0u || wf_ty_is_complex(eng, rty));
        const WfVal cv = converts ? wf_emit_cast_cold(eng, v, rty, WF_REG_RAX) : v;
        if (wf_ty_tern_in_memory(rty))
        {
            wf_emit_tern_addr(eng, cv, treg);
            result = wf_val_pack(treg, BUSTER_WF_VAL_LVAL, rty, 0);
        }
        else
        {
            wf_emit_load_lval(eng, cv, treg);
            result = wf_val_pack(treg, 0u, rty, 0);
        }
    }
    else
    {
        const bool pointers = (tty & BUSTER_WF_TY_PTR_MASK) != 0u && (fty & BUSTER_WF_TY_PTR_MASK) != 0u;
        const uint32_t pt = wf_ty_promote_bitfield(tty);
        const uint32_t pf = wf_ty_promote_bitfield(fty);
        // As in wf_expr_tern_reduce_cold and wf_lower_cond_join_cold.
        const bool plain = ((tty | fty) & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_FLOAT)) == 0u && (tty == fty || pointers);
        const bool pointer = ((pt | pf) & BUSTER_WF_TY_PTR_MASK) != 0u;
        const uint32_t rty = plain && tty == fty ? tty
                             : pointer           ? wf_tern_pointer_type_cold(eng, pt, (saved & BUSTER_WF_COND_NULL) != 0u, pf, f_null)
                                                 : wf_ty_common(pt, pf);
        const bool converts = !plain && wf_ty_is_arith(pt) && wf_ty_is_arith(pf) && wf_cond_arm_converts(vty, rty);
        const WfVal cv = converts ? wf_emit_cast_cold(eng, v, rty, treg) : v;
        if ((cv & (BUSTER_WF_VAL_IMM | BUSTER_WF_VAL_LVAL)) == BUSTER_WF_VAL_IMM && !wf_ty_is_float(rty))
        {
            // A `void *` that `?:` gives is no null pointer constant.
            result = wf_val_pack(wf_ty_is_void_pointer(rty) ? BUSTER_WF_NOT_NULL_CONSTANT : 0u, BUSTER_WF_VAL_IMM, rty, wf_val_disp(cv));
        }
        else
        {
            wf_emit_load_lval(eng, cv, treg);
            result = wf_val_pack(treg, 0u, rty, 0);
        }
    }
    return result;
}

// At the `:` of a `?:` with a known condition, or behind GNU C's `a ?:`: V is the second operand, WAITS the entry of the value
// stack that has it while the third is read, and SAVED the operator's entry of expr_sc_meta. Returns the new one.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint64_t wf_cond_colon_known_cold(WfEngine* eng, uint64_t saved, WfVal v, WfVal* waits, uint8_t treg)
{
    const uint32_t ty = wf_val_type(v);
    uint64_t kept = (saved & (BUSTER_WF_COND_KNOWN | BUSTER_WF_COND_HOLDS)) | ((uint64_t)(ty & BUSTER_WF_TY_MASK) << 8) | (uint64_t)treg;
    kept |= wf_val_is_null_constant(v) ? BUSTER_WF_COND_NULL : 0u;
    if ((saved & BUSTER_WF_COND_HOLDS) != 0u)
    {
        if (wf_ty_is_plain_void(ty))
        {
            v = wf_val_pack(0u, BUSTER_WF_VAL_IMM, BUSTER_WF_TY_VOID, 0);
        }
        else if (wf_ty_tern_in_memory(ty))
        {
            wf_emit_tern_addr(eng, v, treg);
            v = wf_val_pack(treg, BUSTER_WF_VAL_LVAL, ty, 0);
        }
        else if ((v & (BUSTER_WF_VAL_IMM | BUSTER_WF_VAL_LVAL)) != BUSTER_WF_VAL_IMM)
        {
            wf_emit_load_lval(eng, v, treg);
            v = wf_val_pack(treg, 0u, wf_ty_promote_bitfield(ty), 0);
        }
        *waits = v;
        kept |= wf_dead_begin_cold(eng) ? BUSTER_WF_COND_OUTERMOST : 0u;
    }
    else
    {
        wf_dead_end_cold(eng, (saved & BUSTER_WF_COND_OUTERMOST) != 0u, false);
        *waits = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    }
    return kept;
}

// wf_expr_tern_push_cold for a constant condition. Returns false, having done nothing, if it isn't known or there is no room.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_cond_push_known_cold(WfEngine* eng)
{
    bool holds = false;
    const uint32_t p = (uint32_t)eng->expr_io[0];
    const uint32_t vsp = (uint32_t)eng->expr_io[1];
    const uint32_t d_osp = (uint32_t)eng->expr_io[2];
    const bool done = wf_push_is_known(eng, &holds) && wf_expr_push_room(eng, vsp, d_osp);
    if (done && p < eng->expr_end && eng->tile->kind[p] == WF_TOK_COLON)
    {
        const bool alone = (uint32_t)eng->expr_io[3] == 0u && (d_osp & 0xff000000u) == 0u;
        const uint8_t treg = alone ? (uint8_t)((d_osp >> 8) & 15u) : wf_sreg[((d_osp >> 16) & 7u) + vsp];
        WfVal waits = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
        const uint64_t meta = wf_cond_colon_known_cold(eng, BUSTER_WF_COND_KNOWN | (holds ? BUSTER_WF_COND_HOLDS : 0u), eng->expr_io[4], &waits, treg);
        wf_push_known(eng, meta, waits);
        eng->expr_io[0] = p + 1u;
        eng->expr_io[3] = (eng->expr_io[2] & 0xff000000u) | (3u << 16) | 0x84u;
    }
    else if (done)
    {
        // The second operand can't run, or the third, behind the `:`.
        const uint64_t meta = BUSTER_WF_COND_KNOWN | (holds ? BUSTER_WF_COND_HOLDS : wf_dead_begin_cold(eng) ? BUSTER_WF_COND_OUTERMOST : 0u);
        wf_push_known(eng, meta, wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0));
        eng->expr_io[2] = (uint32_t)eng->expr_io[2] + 0x01000000u;
    }
    return done;
}

// The value of a `?:` with a known condition, whose second operand waited in WAITS and whose third is V.
BUSTER_WF_PRESERVE_END_COLD_OZ
static WfVal wf_cond_reduce_known_cold(WfEngine* eng, uint64_t saved, WfVal waits, WfVal v)
{
    const bool holds = (saved & BUSTER_WF_COND_HOLDS) != 0u;
    const bool f_null = wf_val_is_null_constant(v);
    wf_dead_end_cold(eng, (saved & BUSTER_WF_COND_OUTERMOST) != 0u, false);
    return holds ? wf_cond_chosen_cold(eng, waits, wf_val_type(v), true, saved, f_null)
                 : wf_cond_chosen_cold(eng, v, (uint32_t)(saved >> 8) & BUSTER_WF_TY_MASK, false, saved, f_null);
}
