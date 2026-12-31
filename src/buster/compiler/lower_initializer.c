// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The initializer of an object (C17 6.7.9): one walk, wf_init_next, finds where each value goes, and static objects, automatic ones and the
// count of an unsized array's elements do their part with it (docs/c-types-and-constants.md, "Where an initializer's values go").

// ---------------------------------------------------------------------------
// The walk
// ---------------------------------------------------------------------------

// Starts a walk for the object of type TY at BASE. Its frames go on top of those of a walk that is in progress.
BUSTER_WF_COLD
static WfInitWalk wf_init_begin_cold(WfEngine* eng, WfInitUse use, int32_t base, uint32_t ty)
{
    return (WfInitWalk){
        .first = eng->init_frame_top,
        .reps = eng->init_rep_count,
        .ty = ty,
        .base = base,
        .use = (uint8_t)use,
        .fresh = true,
        .left_at = BUSTER_WF_INIT_NOTHING_LEFT,
    };
}

// Whether the walk W is for an object that is made. Only that one has notes of its unions' members.
static inline bool wf_init_makes(const WfInitWalk* w)
{
    return w->use != WF_INIT_COUNT && w->use != WF_INIT_TYPES;
}

// Opens the aggregate, or the scalar in braces, TY at OFF.
BUSTER_WF_COLD
static WfInitFrame* wf_init_open_cold(WfEngine* eng, int32_t off, uint32_t ty, bool has_brace)
{
    const uint32_t top = eng->init_frame_top;
    WfInitFrame* const fr = &eng->init_stack->frames[top < BUSTER_WF_INIT_FRAMES ? top : BUSTER_WF_INIT_FRAMES - 1u];
    if (top < BUSTER_WF_INIT_FRAMES)
    {
        *fr = wf_make_init_frame_cold(eng, off, ty, has_brace);
        eng->init_frame_top = top + 1u;
    }
    else
    {
        wf_fail_cold(eng, "initializers have more than 4096 aggregates open at once");
    }
    return fr;
}

// Finds the member behind the one that the last designator of the frame FR named, if that hasn't been done: most designators are followed by
// another one.
static inline void wf_init_settle(WfEngine* eng, WfInitFrame* fr)
{
    if (fr->is_struct && fr->cur_fi == BUSTER_WF_INIT_BEHIND)
    {
        fr->cur_fi = wf_init_field_after(eng, wf_init_frame_sid(fr), fr->last_fi);
    }
}

// Whether each place in the frame FR has had its value.
static inline bool wf_init_is_full(const WfInitFrame* fr)
{
    return fr->is_array ? fr->count != 0u && fr->idx >= fr->count : fr->is_struct && fr->cur_fi == 0u;
}

// Takes back what earlier values left in the SIZE bytes at OFF.
BUSTER_WF_COLD
static void wf_init_zero_cold(WfEngine* eng, uint8_t use, int32_t off, uint32_t size)
{
    if (use == WF_INIT_STATIC)
    {
        wf_init_global_clear_cold(eng, (uint32_t)off, size, false);
    }
    else if (use == WF_INIT_AUTO)
    {
        wf_emit_zero_member_cold(eng, off, size);
    }
    else if (use == WF_INIT_IR)
    {
        wf_b1_init_zero_cold(eng, off, size);
    }
}

// Takes back what an earlier value left in the subobject TY at OFF, of a bit-field only its own bits.
BUSTER_WF_COLD
static void wf_init_take_back_cold(WfEngine* eng, uint8_t use, int32_t off, uint32_t ty)
{
    if (use == WF_INIT_IR)
    {
        wf_b1_init_take_back_cold(eng, off, ty);
    }
    else if (!wf_ty_is_bitfield(ty))
    {
        wf_init_zero_cold(eng, use, off, wf_type_byte_size(eng, ty));
    }
    else if (use == WF_INIT_STATIC)
    {
        wf_store_global_int_inline(eng, (uint32_t)off, ty, 0);
    }
    else if (use == WF_INIT_AUTO)
    {
        wf_maybe_flush_mops(eng);
        wf_emit_load_warm(eng, wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0), WF_REG_RAX);
        wf_emit_bitfield_store_cold(eng, wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, off), WF_REG_RAX);
    }
}

// Ends the innermost aggregate of W. One that stands for a range's elements is copied to the others.
BUSTER_WF_COLD
static void wf_init_close_cold(WfEngine* eng, WfInitWalk* w)
{
    const WfInitFrame* const fr = &eng->init_stack->frames[eng->init_frame_top - 1u];
    w->most = eng->init_frame_top == w->first + 1u && fr->idx > w->most ? fr->idx : w->most;
    if (BUSTER_UNLIKELY(fr->rep != 0u))
    {
        const WfInitRep rep = wf_init_rep_take(eng, fr->rep);
        const uint32_t size = wf_type_byte_size(eng, fr->ty);
        if (w->use == WF_INIT_STATIC && !fr->each)
        {
            eng->data_reloc_from = fr[-1].relocs; // the other elements may be older than this one
            wf_init_global_rep_cold(eng, (uint32_t)fr->base_off, size, &rep);
            wf_init_note_rep_cold(eng, fr->base_off, size, &rep);
        }
        else if (w->use == WF_INIT_AUTO && !fr->each)
        {
            wf_emit_init_rep_cold(eng, fr->base_off, size, &rep);
            wf_init_note_rep_cold(eng, fr->base_off, size, &rep);
        }
        else if (w->use == WF_INIT_IR && !fr->each)
        {
            wf_b1_init_copy_cold(eng, fr->base_off, size, &rep);
            wf_init_note_rep_cold(eng, fr->base_off, size, &rep);
        }
    }
    eng->init_frame_top -= 1u;
}

// The static object of W has a value in the SIZE bytes at OFF. In an array without a size, the ones that no value has reached are cleared.
static inline void wf_init_reach(WfEngine* eng, WfInitWalk* w, int32_t off, uint32_t size)
{
    const uint32_t end = (uint32_t)(off - w->base) + size;
    if (end > w->end)
    {
        if (BUSTER_UNLIKELY(w->open))
        {
            if ((uint64_t)(uint32_t)w->base + end <= eng->data_cap)
            {
                memset(eng->data_sec + (uint32_t)w->base + w->end, 0, end - w->end);
            }
            else
            {
                wf_fail_cold(eng, "data section capacity exceeded");
            }
        }
        w->end = end;
    }
}

// A designator is about to move the frame FR: what it has filled since the last one may be given values again.
static inline void wf_init_note_run(const WfEngine* eng, WfInitFrame* fr)
{
    const uint32_t at = fr->is_struct && fr->cur_fi == BUSTER_WF_INIT_BEHIND ? fr->run_hi : wf_init_frame_pos(eng, fr);
    if (at > fr->run_lo)
    {
        fr->seen_lo = fr->seen_hi == 0u || fr->run_lo < fr->seen_lo ? fr->run_lo : fr->seen_lo;
        fr->seen_hi = at > fr->seen_hi ? at : fr->seen_hi;
    }
}

// Field FI of the struct frame FR, which is in a union, is about to get a value, in each element of the ranges REP: a union that changes its
// member for it is taken back. Each element goes by its own history. *SOME and *ALL say whether one was, and whether every one was.
BUSTER_WF_COLD
static void wf_init_union_member_cold(WfEngine* eng, const WfInitWalk* w, const WfInitFrame* fr, uint32_t fi, const WfInitRep* rep, bool* some, bool* all)
{
    WfInitFrame at = *fr;
    const uint32_t total = wf_init_rep_total(rep);
    uint32_t taken = 0u;
    for (uint32_t k = total; k > 0u && !eng->failed; k -= 1u)
    {
        uint32_t off = 0u;
        uint32_t size = 0u;
        at.base_off = fr->base_off - (int32_t)wf_init_rep_back(rep, k - 1u);
        if (fr->seen_hi != 0u && wf_init_union_switch_cold(eng, &at, fi, &off, &size))
        {
            taken += 1u;
            wf_init_zero_cold(eng, w->use, at.base_off + (int32_t)off, size);
        }
        wf_init_note(eng, at.base_off, wf_init_frame_sid(fr), fi);
    }
    *some = *some || taken != 0u;
    *all = taken == total;
}

// W gets a value for its member TY, an array without a size: true for `[0]`, which drops it, as in clang and gcc. `[]` has room only as the last
// member of a static object, which grows (C17 6.7.2.1p18). OWN says that it is one of the object's own members.
BUSTER_WF_COLD
static bool wf_init_open_member_cold(WfEngine* eng, const WfInitWalk* w, uint32_t ty, bool own)
{
    const bool none = wf_type_array_has_none(eng, wf_type_make(ty, 0u));
    if (!none && w->use != WF_INIT_COUNT && !(own && w->use == WF_INIT_STATIC) && wf_checks_on(eng))
    {
        wf_fail_cold(eng, "a flexible array member has a value that there is no room for");
    }
    return none;
}

// Reads the designators at *P_IO, up to the value, for the innermost frame of W, which has braces: ITEM gets the member they name, in a
// range its last element, with the others in its rep. A union that changes its member is taken back. Brace elision opens each member that
// a later designator selects inside, so that the values after this one go on there (C17 6.7.9p17).
BUSTER_WF_COLD
static void wf_init_designators_cold(WfEngine* eng, WfInitWalk* w, uint32_t* p_io, uint32_t limit, WfInitItem* item)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t start = *p_io;
    const uint32_t outer = eng->init_frame_top - 1u;
    WfInitFrame* fr = &eng->init_stack->frames[outer];
    WfInitRep* const rep = &item->rep;
    uint32_t p = start;
    uint32_t ty = fr->ty;
    int32_t off = fr->base_off;
    bool stale = false;
    bool some = false; // a union was taken back, in an element of the ranges or in all of them
    bool all = false;
    bool named = false; // the designator needs an `=` behind it
    wf_init_note_run(eng, fr);
    while (!eng->failed && p < limit && (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET || (p == start && wf_init_old_designator(kinds, p, limit))))
    {
        if (p != start)
        {
            fr = wf_init_open_cold(eng, off, ty, false);
            wf_init_frame_reopen(fr, wf_type_byte_size(eng, ty), stale);
        }
        uint32_t lo = 0u;
        uint32_t hi = 0u;
        if (kinds[p] != WF_TOK_LBRACKET)
        {
            int32_t disp = 0;
            named = kinds[p] == WF_TOK_DOT;
            const bool read = wf_init_member_designator_cold(eng, kinds, datas, &p, limit, &ty, fr, &disp);
            off += disp;
            lo = (uint32_t)disp;
            hi = lo + (read ? wf_type_byte_size(eng, ty) : 0u);
            if (!read)
            {
                wf_fail_cold(eng, "invalid initializer designator");
            }
            else if (BUSTER_UNLIKELY(wf_init_makes(w) && wf_field_in_union(&eng->struct_fields[fr->last_fi])))
            {
                wf_init_union_member_cold(eng, w, fr, fr->last_fi, rep, &some, &all);
            }
        }
        else if (BUSTER_UNLIKELY((fr->ty & BUSTER_WF_TY_ARRAY) == 0u))
        {
            wf_fail_cold(eng, "an array designator cannot initialize a type that is not an array");
        }
        else
        {
            if (w->use == WF_INIT_COUNT)
            {
                wf_declare_ahead_cold(eng, &w->declared, p, wf_group_end(kinds, p, limit));
            }
            const uint32_t index = p + 1u;
            named = named || p != start;
            const int64_t first = wf_const_count_cold(eng, index, limit, WF_CONTEXT_DESIGNATOR, &p);
            int64_t last = first;
            if (BUSTER_UNLIKELY(p == index))
            {
                wf_fail_no_operand_cold(eng, p); // `[] = 1`
            }
            if (p + 2u < limit && kinds[p] == WF_TOK_DOT && kinds[p + 1u] == WF_TOK_DOT && kinds[p + 2u] == WF_TOK_DOT)
            {
                last = wf_const_count_cold(eng, p + 3u, limit, WF_CONTEXT_DESIGNATOR, &p);
            }
            wf_expect(eng, p < limit && kinds[p] == WF_TOK_RBRACKET, p);
            p += p < limit && kinds[p] == WF_TOK_RBRACKET ? 1u : 0u;
            if ((last < first || (fr->count != 0u && last >= (fr->count != BUSTER_WF_COUNT_NONE ? (int64_t)fr->count : 0))) && wf_checks_on(eng))
            {
                wf_fail_cold(eng, "an array designator behind the array's end, or an empty range of them");
            }
            else if (BUSTER_UNLIKELY(fr->count == 0u) && eng->init_frame_top != w->first + 1u)
            {
                (void)wf_init_open_member_cold(eng, w, fr->ty, eng->init_frame_top == w->first + 2u);
            }
            const uint32_t idx_lo = first >= 0 ? (uint32_t)first : 0u;
            const uint32_t idx_hi = last >= first && last > 0 ? (uint32_t)last : idx_lo;
            const uint32_t count = idx_hi - idx_lo + 1u;
            const uint32_t stride = fr->stride;
            ty = fr->elem_ty;
            off += (int32_t)(idx_hi * stride);
            lo = idx_lo * stride;
            hi = (idx_hi + 1u) * stride;
            if (count > 1u && rep->n != 0u && rep->stride[rep->n - 1u] == count * stride)
            {
                // All of the elements of the range before: one range of theirs.
                rep->cnt[rep->n - 1u] *= count;
                rep->stride[rep->n - 1u] = stride;
            }
            else if (count > 1u && rep->n < BUSTER_WF_INIT_RANGES)
            {
                rep->cnt[rep->n] = count;
                rep->stride[rep->n] = stride;
                rep->n += 1u;
            }
            else if (count > 1u)
            {
                wf_fail_cold(eng, "more than three ranges in one designator are not supported");
            }
            fr->idx = idx_hi + 1u;
        }
        stale = !all && wf_init_seen(fr, lo, hi);
        fr->run_lo = lo;
    }
    if (p < limit && kinds[p] == WF_TOK_ASSIGN)
    {
        p += 1u;
    }
    else if (named && !eng->failed)
    {
        wf_expect(eng, false, p); // GNU C has only `[1] 5` and `x: 5` without the `=`
    }
    if (rep->n != 0u && (stale || some))
    {
        // Taking back what the range's other elements had moves relocations of its last one to the places of older ones.
        for (uint32_t i = outer + 1u; i < eng->init_frame_top; i += 1u)
        {
            eng->init_stack->frames[i].relocs = eng->init_stack->frames[outer].relocs;
        }
    }
    rep->stale = stale;
    item->off = off;
    item->ty = ty;
    item->stale = stale;
    *p_io = p;
}

// The end of the value at P, which a `,` or `}` of its list ends, or a `;` if it is the object's own.
static inline uint32_t wf_init_value_end(const WfTile* tile, uint32_t p, uint32_t limit, bool whole)
{
    uint32_t end = p;
    if (BUSTER_LIKELY(!wf_init_value_ends(tile->kind, p, limit)))
    {
        end = p + 1u;
        if (!wf_init_value_ends(tile->kind, end, limit))
        {
            end = whole ? wf_list_value_end_cold(tile->kind, p, limit) : wf_init_find_elem_end_cold(tile->kind, tile->brace_depth, tile->paren_depth, p, limit);
        }
    }
    return end;
}

// Where the walk goes on behind the value at S that ends at END: past a `,`, unless the value is the object's own.
static inline uint32_t wf_init_behind_value(WfEngine* eng, uint32_t s, uint32_t end, uint32_t limit, bool whole)
{
    wf_expect(eng, end > s, s);
    const uint32_t p = end > s ? end : s + 1u;
    return !whole && p < limit && eng->tile->kind[p] == WF_TOK_COMMA ? p + 1u : p;
}

// The type of the value at S if it has only names, calls, members, elements, `*` and `&`, in parentheses or not, as most values of
// structures do: their declarations say it, in a fraction of the typer's time. Returns the value's end then, and 0 for any other value.
#define BUSTER_WF_INIT_PARENS 8u
BUSTER_WF_END
static uint32_t wf_init_read_word(WfEngine* eng, uint32_t s, uint32_t limit, uint32_t* word)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    uint32_t ends[BUSTER_WF_INIT_PARENS]; // where each parenthesis that is open closes, and the operator inside it
    uint8_t ops[BUSTER_WF_INIT_PARENS];
    uint32_t depth = 0u;
    uint32_t p = s;
    uint32_t ty = 0u;
    bool address = false; // the value is the address of a TY
    bool ok = p < limit;
    ends[0] = limit;
    ops[0] = 0u;
    while (ok && p < limit && kinds[p] != WF_TOK_IDENT)
    {
        if (kinds[p] == WF_TOK_LPAREN && depth + 1u < BUSTER_WF_INIT_PARENS)
        {
            const uint32_t close = wf_find_rparen_depth(kinds, tile->paren_depth, p + 1u, ends[depth], tile->paren_depth[p]);
            ok = close < ends[depth];
            depth += 1u;
            ends[depth] = close;
            ops[depth] = 0u;
        }
        else
        {
            ok = (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_AMP) && ops[depth] == 0u;
            ops[depth] = kinds[p];
        }
        p += 1u;
    }
    ok = ok && p < limit;
    if (ok)
    {
        const WfBind b = eng->binds[tile->data[p]];
        const uint8_t kind = wf_bind_sym_kind(b);
        const bool call = p + 1u < ends[depth] && kinds[p + 1u] == WF_TOK_LPAREN;
        ok = kind != WF_SYM_NONE && kind != WF_SYM_TYPEDEF && (kind == WF_SYM_FUNC) == call;
        ty = wf_val_type(b);
        p = call ? wf_group_end(kinds, p + 1u, ends[depth]) : p + 1u;
    }
    for (bool more = ok; more;)
    {
        while (ok && p < ends[depth] && !(depth == 0u && wf_init_value_ends(kinds, p, limit)))
        {
            const uint8_t k = kinds[p];
            const bool pointer = (ty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK)) != 0u;
            if ((k == WF_TOK_ARROW ? address || pointer : k == WF_TOK_DOT && !address) && p + 1u < ends[depth] && kinds[p + 1u] == WF_TOK_IDENT)
            {
                ty = k == WF_TOK_ARROW && !address ? wf_ty_deref_ext(eng, ty) : ty;
                address = false;
                ok = (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
                if (ok)
                {
                    const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    ty = wf_ty_strip_bitfield(wf_val_type(wf_member_lookup(eng, sid, tile->data[p + 1u])));
                    ok = ty != 0u; // or the typer says what is wrong
                }
                p += 2u;
            }
            else if (k == WF_TOK_LBRACKET && (address || pointer))
            {
                ty = address ? ty : wf_ty_deref_ext(eng, ty);
                address = false;
                p = wf_group_end(kinds, p, ends[depth]);
            }
            else
            {
                ok = false;
            }
        }
        if (ops[depth] == WF_TOK_AMP)
        {
            ok = ok && !address;
            address = true;
        }
        else if (ops[depth] == WF_TOK_STAR)
        {
            ok = ok && (address || (ty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK)) != 0u);
            ty = ok && !address ? wf_ty_deref_ext(eng, ty) : ty;
            address = false;
        }
        more = ok && depth != 0u;
        p = more ? ends[depth] + 1u : p;
        depth -= more ? 1u : 0u;
    }
    *word = address ? 0u : ty; // an address is no structure
    return ok ? p : 0u;
}

// Whether the value at S, without braces, is that of the whole structure or vector TARGET_TY, a member or an element (C17 6.7.9p13): one of
// that type, or for a vector any one. Returns its end then, or else 0: it is the value of its first member, whose braces were left out.
BUSTER_WF_END
static uint32_t wf_init_takes_whole(WfEngine* eng, uint32_t s, uint32_t limit, uint32_t target_ty)
{
    const WfTile* const tile = eng->tile;
    const uint8_t k = s < limit ? tile->kind[s] : (uint8_t)WF_TOK_EOF;
    const bool vector = wf_ty_is_vector(eng, target_ty);
    const bool lone = wf_init_value_ends(tile->kind, s + 1u, limit); // of one token
    const bool name = k == WF_TOK_IDENT || k == WF_TOK_LPAREN || k == WF_TOK_STAR;
    uint32_t word = 0u;
    uint32_t end = name ? wf_init_read_word(eng, s, limit, &word) : 0u;
    if (end == 0u && (name || !lone))
    {
        // Most other values are numbers, addresses and strings. What starts with one can only be a structure as a condition: `1 ? a : b`.
        // With a vector `2 * x` is one, too.
        end = wf_init_value_end(tile, s, limit, false);
        const bool may = name || vector || k == WF_TOK_KW_GENERIC || k == WF_TOK_KW_EXTENSION || wf_has_kind(tile->kind, s, end, WF_TOK_QUESTION);
        if (may && end > s && (vector || wf_expr_names_record_cold(eng, s, end)))
        {
            const WfExprInfo x = wf_peek_expr_type_cold(eng, s, end);
            word = x.category != WF_CAT_FUNCTION ? x.type.word : 0u; // a function's word has other bits there
        }
    }
    bool whole = false;
    if ((word & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT)
    {
        const uint32_t value = wf_ty_unatomic(eng, word); // the expression's value has no qualifiers
        whole = vector ? wf_ty_is_vector(eng, value) : ((value ^ target_ty) & BUSTER_WF_TY_SID_MASK) == 0u;
    }
    return whole ? end : 0u;
}

// Gives ITEM the next element or member of the frame FR, which has one.
static inline void wf_init_next_place(WfEngine* eng, const WfInitWalk* w, WfInitFrame* fr, WfInitItem* item)
{
    bool renewed = false; // a union gave up its member for this one, and with it all that it had
    if (BUSTER_UNLIKELY(fr->each))
    {
        item->rep = eng->init_reps[fr->rep - 1u];
        item->rep.stale = item->rep.stale || !fr->has_brace;
    }
    if (fr->is_struct)
    {
        const WfStructField* const f = &eng->struct_fields[fr->cur_fi];
        item->off = fr->base_off + (int32_t)f->byte_off;
        item->ty = f->field_type;
        if (BUSTER_UNLIKELY(fr->seen_hi != 0u && wf_field_in_union(f)) && wf_init_makes(w))
        {
            bool some = false;
            wf_init_union_member_cold(eng, w, fr, fr->cur_fi, &item->rep, &some, &renewed);
        }
        fr->last_fi = fr->cur_fi;
        fr->cur_fi = wf_init_field_after(eng, wf_init_frame_sid(fr), fr->cur_fi);
    }
    else
    {
        item->off = fr->base_off + (int32_t)(fr->idx * fr->stride);
        item->ty = fr->elem_ty;
        fr->idx += 1u;
    }
    if (BUSTER_UNLIKELY(fr->seen_hi != 0u) && !renewed)
    {
        const uint32_t rel = (uint32_t)(item->off - fr->base_off);
        item->stale = wf_init_seen(fr, rel, rel + wf_type_byte_size(eng, item->ty));
    }
}

// Where the flexible array that W fills now, in a static object, would run into another value: at the next member around it, or behind the last one
// at the end of what holds them. The object itself grows. A string may go that far, as in gcc: in a union with a larger member there is room
// (gcc.c-torture's pr28865).
BUSTER_WF_COLD
static uint32_t wf_init_room_cold(WfEngine* eng, const WfInitWalk* w)
{
    uint32_t room = UINT32_MAX;
    bool more = eng->init_frame_top > w->first + 1u;
    for (uint32_t k = eng->init_frame_top; more; k -= 1u)
    {
        WfInitFrame* const fr = &eng->init_stack->frames[k - 1u];
        wf_init_settle(eng, fr);
        const bool in_union = fr->is_struct && (eng->structs[wf_init_frame_sid(fr)].overlap_flags & BUSTER_WF_STRUCT_IS_UNION) != 0u;
        const bool last = fr->is_struct && (in_union || fr->cur_fi == 0u);
        room = (uint32_t)fr->base_off + (last ? fr->stride : fr->is_struct ? eng->struct_fields[fr->cur_fi].byte_off : fr->idx * fr->stride);
        more = last && !in_union && k > w->first + 1u;
    }
    return room;
}

// Opens the aggregate of ITEM, whose braces were left out: its own members take the next value and the ones after it. AT tells values apart: the token
// that this one begins at, or its place in a run of packed bytes.
BUSTER_WF_COLD
static void wf_init_elide_cold(WfEngine* eng, WfInitWalk* w, const WfInitItem* item, uint32_t at)
{
    if (BUSTER_UNLIKELY((item->ty & BUSTER_WF_TY_ARRAY) != 0u && eng->arr_info[wf_ty_arr_id(item->ty)].elem_count == 0u))
    {
        (void)wf_init_open_member_cold(eng, w, item->ty, eng->init_frame_top == w->first + 1u);
    }
    const WfInitFrame* const around = &eng->init_stack->frames[eng->init_frame_top - 1u];
    if (around->is_array && around->count == 0u)
    {
        // An array with a size drops what its elements don't take, as those with nothing but members `[0]` and unnamed bit-fields. One without a size would
        // open one element after the other for the same value: if the one before has left it, all of them will.
        if (w->left_at == at)
        {
            wf_fail_cold(eng, BUSTER_WF_NO_ELEMENTS);
        }
        w->left_at = at;
    }
    WfInitFrame* const fr = wf_init_open_cold(eng, item->off, item->ty, false);
    wf_init_frame_reopen(fr, wf_type_byte_size(eng, item->ty), item->stale);
    fr->rep = wf_init_rep_keep(eng, &item->rep, fr->relocs, fr->notes);
    fr->each = fr->rep != 0u && fr->seen_hi != 0u;
    (void)wf_elided_frame_ok_cold(eng, fr);
}

// Gives the next places of W values from the run of packed bytes: true when ITEM has some, for scalars side by side.
BUSTER_WF_COLD
static bool wf_init_take_bytes_cold(WfEngine* eng, WfInitWalk* w, WfInitItem* item)
{
    WfInitFrame* const fr = &eng->init_stack->frames[eng->init_frame_top - 1u];
    bool found = false;
    wf_init_settle(eng, fr);
    if (wf_init_is_full(fr) && fr->has_brace)
    {
        w->raw_left = 0u; // in excess
    }
    else if (wf_init_is_full(fr))
    {
        wf_init_close_cold(eng, w);
    }
    else
    {
        wf_init_next_place(eng, w, fr, item);
        item->ty = wf_ty_unatomic(eng, item->ty);
        const bool aggregate = (item->ty & BUSTER_WF_TY_ARRAY) != 0u || ((item->ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT && !wf_ty_is_complex(eng, item->ty));
        if (!aggregate)
        {
            const uint32_t left = !fr->is_array ? 0u : fr->count != 0u ? fr->count - fr->idx : UINT32_MAX;
            const uint32_t more = w->raw_left - 1u < left ? w->raw_left - 1u : left;
            fr->idx += more;
            item->count = 1u + more;
            item->kind = WF_INIT_BYTES;
            item->bytes = eng->raw_byte_buf + w->raw_at;
            w->raw_at += item->count;
            w->raw_left -= item->count;
            found = w->use != WF_INIT_COUNT;
        }
        if (w->use == WF_INIT_STATIC)
        {
            wf_init_reach(eng, w, item->off, wf_type_byte_size(eng, item->ty) * item->count);
        }
        if (aggregate)
        {
            wf_init_elide_cold(eng, w, item, w->raw_at | 0x80000000u);
        }
    }
    return found;
}

// Finds the place of the next value of W, for the token at *P_IO: true when ITEM has it. Otherwise an aggregate has ended, a run of packed
// bytes has begun or a value was in excess, and the walk looks again.
static inline bool wf_init_find_place(WfEngine* eng, WfInitWalk* w, uint32_t* p_io, uint32_t limit, WfInitItem* item)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    WfInitFrame* const fr = &eng->init_stack->frames[eng->init_frame_top - 1u];
    uint32_t p = *p_io;
    const uint8_t k = kinds[p];
    bool found = false;
    if (k == WF_TOK_DOT && fr->is_struct && fr->has_brace && p + 2u < limit && kinds[p + 1u] == WF_TOK_IDENT && kinds[p + 2u] == WF_TOK_ASSIGN)
    {
        // `.name =`: most values of automatic objects come so.
        wf_expect_init_item(eng, p);
        uint32_t fi = 0u;
        const WfVal member = wf_member_lookup_fi(eng, wf_init_frame_sid(fr), tile->data[p + 1u], &fi);
        const uint32_t lo = (uint32_t)wf_val_disp(member);
        item->ty = wf_val_type(member);
        item->off = fr->base_off + (int32_t)lo;
        item->named = true;
        const uint32_t size = wf_ty_is_bitfield(item->ty) ? (wf_ty_bf_off(item->ty) + wf_ty_bf_width(item->ty) + 7u) / 8u : wf_type_byte_size_fast(eng, item->ty);
        bool some = false;
        bool renewed = false; // a union gave up its member for this one, and with it all that it had
        wf_init_note_run(eng, fr);
        if (BUSTER_UNLIKELY(wf_field_in_union(&eng->struct_fields[fi])) && wf_init_makes(w))
        {
            wf_init_union_member_cold(eng, w, fr, fi, &item->rep, &some, &renewed);
        }
        item->stale = !renewed && wf_init_seen(fr, lo, lo + size);
        fr->run_lo = lo;
        fr->run_hi = lo + size;
        fr->last_fi = fi;
        fr->cur_fi = BUSTER_WF_INIT_BEHIND;
        p += 3u;
        found = !eng->failed;
    }
    else if (k == WF_TOK_RBRACE)
    {
        const uint32_t parens = fr->has_brace ? fr->trailing_rparen : 0u;
        p += fr->has_brace ? 1u : 0u;
        for (uint32_t i = 0u; i < parens && p < limit && kinds[p] == WF_TOK_RPAREN; i += 1u)
        {
            p += 1u;
        }
        wf_init_close_cold(eng, w);
        p += eng->init_frame_top != w->first && p < limit && kinds[p] == WF_TOK_COMMA ? 1u : 0u;
    }
    else if (!fr->has_brace && wf_init_is_full(fr))
    {
        wf_init_close_cold(eng, w);
    }
    else if (k == WF_TOK_RAW_BYTES)
    {
        // A compact run includes the comma after its last element.
        const WfRawBytes run = eng->raw_bytes[tile->data[p]];
        w->raw_at = run.offset;
        w->raw_left = run.length;
        p += 1u;
    }
    else if (k == WF_TOK_DOT || k == WF_TOK_LBRACKET || wf_init_old_designator(kinds, p, limit))
    {
        if (fr->has_brace)
        {
            wf_expect_init_item(eng, p);
            w->most = eng->init_frame_top == w->first + 1u && fr->idx > w->most ? fr->idx : w->most;
            item->named = true;
            wf_init_designators_cold(eng, w, &p, limit, item);
            found = !eng->failed;
        }
        else
        {
            // It names a member of the innermost object with braces, so the frames that brace elision opened inside it end here (C17 6.7.9p17).
            wf_init_close_cold(eng, w);
        }
    }
    else
    {
        wf_expect_init_item(eng, p);
        wf_init_settle(eng, fr);
        if (wf_init_is_full(fr))
        {
            const uint32_t excess = p;
            p = wf_init_skip_excess(eng, p, limit);
            if (w->use != WF_INIT_COUNT)
            {
                wf_type_values_cold(eng, excess, p);
            }
        }
        else if (BUSTER_UNLIKELY(fr->idx == 0u && fr->is_array && fr->has_brace && wf_ty_is_vector(eng, fr->ty)) && k != WF_TOK_LBRACE && wf_init_takes_whole(eng, p, limit, fr->ty) != 0u)
        {
            // `(V){ x }` for a vector x is x, as in clang. gcc refuses it.
            item->off = fr->base_off;
            item->ty = fr->ty;
            fr->idx = fr->count;
            found = true;
        }
        else
        {
            wf_init_next_place(eng, w, fr, item);
            found = true;
        }
    }
    *p_io = p;
    return found;
}

// Braces of the value for ITEM's place, a member of the frame FR, hold a whole anonymous structure or union whose first field that is (C17
// 6.7.2.1p13, 6.7.9p17): its fields are among those of the structure around it (wf_flatten_anon_members_cold). The place is that member
// then, and FR goes on behind it (#5474).
BUSTER_WF_COLD
static void wf_init_take_anon_cold(WfEngine* eng, const WfInitWalk* w, WfInitFrame* fr, WfInitItem* item)
{
    const uint32_t sid = wf_init_frame_sid(fr);
    const uint32_t taken = fr->last_fi;
    uint32_t base = 0u;
    const uint32_t anon = wf_init_anon_at_cold(eng, sid, taken, &base);
    if (anon != 0u)
    {
        uint32_t last = taken;
        for (uint32_t ci = eng->struct_fields[eng->structs[anon].first_field].next_field; ci != 0u; ci = eng->struct_fields[ci].next_field)
        {
            last = eng->struct_fields[last].next_field;
        }
        fr->cur_fi = wf_init_field_after(eng, sid, last);
        if (BUSTER_UNLIKELY(wf_init_makes(w) && wf_field_in_union(&eng->struct_fields[taken])))
        {
            wf_init_note(eng, fr->base_off, sid, taken); // the braces' first member, until one inside them is named
        }
        item->off = fr->base_off + (int32_t)base;
        item->ty = BUSTER_WF_TY_STRUCT | ((anon & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
        item->stale = wf_init_seen(fr, base, base + wf_type_byte_size(eng, item->ty));
    }
}

// The place of ITEM gets a new value whole, so what was noted about the structures in it holds no longer.
static inline void wf_init_forget(WfEngine* eng, const WfInitWalk* w, const WfInitItem* item)
{
    if (BUSTER_UNLIKELY(item->stale) && wf_init_makes(w))
    {
        wf_init_note_forget_rep_cold(eng, &eng->init_stack->frames[w->first], eng->init_frame_top - w->first, item->off, wf_type_byte_size(eng, item->ty), &item->rep);
    }
}

// Opens the aggregate or scalar of ITEM, whose braces are at LBRACE with PARENS closing parentheses behind their end, for the values inside.
BUSTER_WF_COLD
static void wf_init_enter_cold(WfEngine* eng, WfInitWalk* w, const WfInitItem* item, uint32_t lbrace, uint32_t limit, uint8_t parens)
{
    const uint8_t inside = lbrace + 1u < limit ? eng->tile->kind[lbrace + 1u] : (uint8_t)WF_TOK_RBRACE;
    const bool scalar = (item->ty & BUSTER_WF_TY_ARRAY) == 0u && (item->ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) != BUSTER_WF_TY_STRUCT;
    if (BUSTER_UNLIKELY(item->stale) && (!scalar || inside == WF_TOK_RBRACE || inside == WF_TOK_LBRACE))
    {
        // The values of an aggregate go to the last element of a range, which is then copied, and a scalar's to each one: no value may
        // follow in its braces.
        const uint32_t total = scalar ? wf_init_rep_total(&item->rep) : 1u;
        for (uint32_t i = 0u; i < total; i += 1u)
        {
            wf_init_take_back_cold(eng, w->use, item->off - (int32_t)wf_init_rep_back(&item->rep, i), item->ty);
        }
        wf_init_forget(eng, w, item);
    }
    WfInitFrame* const fr = wf_init_open_cold(eng, item->off, item->ty, true);
    if (!eng->failed)
    {
        fr->trailing_rparen = parens;
        fr->rep = wf_init_rep_keep(eng, &item->rep, fr->relocs, fr->notes);
        fr->each = scalar && fr->rep != 0u;
        if (BUSTER_UNLIKELY(scalar && item->stale))
        {
            wf_init_frame_reopen(fr, wf_type_byte_size(eng, item->ty), true); // its value replaces the earlier one by itself
        }
        wf_init_complex_whole(eng, fr, lbrace, limit);
        w->open = w->open || (item->whole && w->use == WF_INIT_STATIC && fr->is_array && !wf_type_array_is_counted(eng, wf_type_make(item->ty, 0u)));
    }
}

// Whether the value at P may be a compound literal: a type's name stands behind its first parentheses.
static inline bool wf_init_may_be_literal(const WfEngine* eng, uint32_t p)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t q = p;
    while (wf_starts_literal(kinds[q]))
    {
        q += 1u;
    }
    return q != p && wf_can_start_type(eng, kinds[q], eng->tile->data[q]);
}

// Reads the value at *P_IO, one in braces or for the aggregate in ITEM. A list opens a frame, and so does an aggregate whose braces were
// left out: the walk goes on inside it. Otherwise this returns true, and ITEM has a string, whose end is *P_IO then, or a structure's value.
BUSTER_WF_COLD
static bool wf_init_read_list_cold(WfEngine* eng, WfInitWalk* w, uint32_t* p_io, uint32_t limit, WfInitItem* item)
{
    const uint8_t* const kinds = eng->tile->kind;
    const bool counts = w->use == WF_INIT_COUNT;
    const bool array = (item->ty & BUSTER_WF_TY_ARRAY) != 0u;
    uint32_t p = *p_io;
    uint8_t parens = 0u; // around a literal
    bool braced = kinds[p] == WF_TOK_LBRACE;
    bool foreign = false; // a literal of another type
    if (!braced && wf_init_may_be_literal(eng, p))
    {
        uint32_t lbrace = 0u;
        uint8_t outer = 0u;
        WfType literal = { 0 };
        if (wf_match_compound_lit_cold(eng, p, limit, wf_walk_type(), &lbrace, &outer, &literal))
        {
            // The count takes an array without a size as it is: counting inside each literal would take twice as long for each level.
            const uint32_t list_ty = wf_init_literal_ty_cold(eng, counts ? literal : wf_literal_type_cold(eng, literal, lbrace, limit), item->ty);
            // For an array inside an object the literal is its first scalar's value in C (6.7.9p20), an address that a pointer or a _Bool may
            // hold. Where neither is there, GNU C reads the literal's list, as for a whole array.
            uint32_t scalar = 0u;
            const bool address = array && !item->whole && wf_init_first_scalar_cold(eng, item->ty, &scalar) && ((scalar & BUSTER_WF_TY_PTR_MASK) != 0u || wf_ty_is_bool(scalar));
            foreign = list_ty == 0u || address;
            if (BUSTER_UNLIKELY(!foreign && !counts && wf_type_runs_cold(eng, p, lbrace, literal.word)))
            {
                if (w->use == WF_INIT_STATIC)
                {
                    wf_fail_cold(eng, "a variably modified compound literal in a static initializer is not supported");
                }
                else
                {
                    wf_eval_compound_lit_vm_cold(eng, p, lbrace, limit, literal.word);
                }
            }
            braced = !foreign;
            item->ty = foreign ? item->ty : list_ty;
            p = foreign ? p : lbrace;
            parens = foreign ? 0u : outer;
        }
    }
    WfInitStr text = { .ok = false };
    if (array && wf_init_str_may_start(eng, p + (braced ? 1u : 0u), limit))
    {
        (void)wf_init_str_cold(eng, p + (braced ? 1u : 0u), limit, wf_ty_deref_ext(eng, item->ty), item->whole && !braced, &text);
    }
    const bool open = array && eng->arr_info[wf_ty_arr_id(item->ty)].elem_count == 0u;
    bool drops = false; // the string is for an array `[0]`
    if (BUSTER_UNLIKELY(open && !counts) && (text.ok || (braced && !item->whole && kinds[p + 1u] != WF_TOK_RBRACE)))
    {
        // A static object's string is measured first (wf_init_store_text_cold).
        const bool own = item->whole || eng->init_frame_top == w->first + 1u || text.ok;
        drops = wf_init_open_member_cold(eng, w, item->ty, own) && text.ok;
    }
    bool found = text.ok && !drops;
    if (braced && (text.ok || (counts && !item->whole)))
    {
        // A string in braces is alone in them (C17 6.7.9p14), and for the count all that is inside belongs to this one place.
        p = wf_group_end(kinds, p, limit);
        for (uint32_t i = 0u; i < parens && p < limit && kinds[p] == WF_TOK_RPAREN; i += 1u)
        {
            p += 1u;
        }
        p += !item->whole && p < limit && kinds[p] == WF_TOK_COMMA ? 1u : 0u;
    }
    else if (braced)
    {
        wf_init_enter_cold(eng, w, item, p, limit, parens);
        p += 1u;
    }
    else if (text.ok)
    {
        p = wf_init_behind_value(eng, p, text.end, limit, item->whole);
    }
    else if (item->whole && (array || foreign))
    {
        // No expression is an array's value, and an address is no element's.
        if (wf_checks_on(eng))
        {
            wf_fail_cold(eng, array ? BUSTER_WF_WRONG_ARRAY_INIT : BUSTER_WF_WRONG_RECORD);
        }
        p = wf_list_value_end_cold(kinds, p, limit);
    }
    else
    {
        const uint32_t end = array ? 0u : item->whole ? wf_list_value_end_cold(kinds, p, limit) : wf_init_takes_whole(eng, p, limit, item->ty);
        if (end == 0u)
        {
            wf_init_elide_cold(eng, w, item, p);
        }
        else if (counts)
        {
            p = wf_init_behind_value(eng, p, end, limit, item->whole);
        }
        else
        {
            found = true;
            item->s = p;
            item->e = end;
            if (item->stale && w->use == WF_INIT_STATIC)
            {
                wf_init_take_back_cold(eng, w->use, item->off, item->ty);
            }
            wf_init_forget(eng, w, item);
        }
    }
    if (found && text.ok)
    {
        item->kind = WF_INIT_TEXT;
        item->s = text.str_s;
        item->e = text.str_e;
        if (item->stale)
        {
            wf_init_take_back_cold(eng, w->use, item->off, item->ty);
        }
    }
    *p_io = p;
    return found && !counts;
}

// Reads the value at *P_IO for the place in ITEM: true when ITEM has it. Its user finds a scalar's end and goes on behind it.
static inline bool wf_init_read_value(WfEngine* eng, WfInitWalk* w, uint32_t* p_io, uint32_t limit, WfInitItem* item)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t p = *p_io;
    const bool braced = kinds[p] == WF_TOK_LBRACE;
    bool found = false;
    if (BUSTER_UNLIKELY(braced) && !item->named && !item->whole)
    {
        WfInitFrame* const parent = &eng->init_stack->frames[eng->init_frame_top - 1u];
        if (parent->is_struct && (parent->elem_ty & BUSTER_WF_STRUCT_HAS_ANON) != 0u)
        {
            wf_init_take_anon_cold(eng, w, parent, item);
        }
    }
    item->ty = wf_ty_unatomic(eng, item->ty); // an atomic object's initializer is its value's (C17 7.17.2.1p2)
    if (w->use == WF_INIT_STATIC && !item->whole)
    {
        wf_init_reach(eng, w, item->off, wf_type_byte_size_fast(eng, item->ty));
    }
    // A complex object is a scalar unless braces give its parts (#5562).
    const bool aggregate = (item->ty & BUSTER_WF_TY_ARRAY) != 0u || ((item->ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT && !wf_ty_is_complex(eng, item->ty));
    if (braced || aggregate)
    {
        found = wf_init_read_list_cold(eng, w, p_io, limit, item);
    }
    else if (w->use != WF_INIT_COUNT)
    {
        found = true;
        item->s = p;
        item->e = 0u;
    }
    else
    {
        *p_io = wf_init_behind_value(eng, p, wf_list_value_end_cold(kinds, p, limit), limit, false);
    }
    return found;
}

// Reads the values at P that the lanes for tables take: integers, and structures and rows of them. Returns where the next one starts.
BUSTER_WF_END
static uint32_t wf_init_lanes(WfEngine* eng, WfInitWalk* w, uint32_t p, uint32_t stop_at, uint32_t limit)
{
    const uint8_t* const kinds = eng->tile->kind;
    WfInitFrame* const fr = &eng->init_stack->frames[eng->init_frame_top - 1u];
    const uint32_t base = (uint32_t)w->base;
    const uint8_t k = kinds[p];
    const uint8_t next = p + 1u < limit ? kinds[p + 1u] : (uint8_t)WF_TOK_EOF;
    bool ok = !wf_init_is_full(fr) && !fr->each && !(k == WF_TOK_IDENT && next == WF_TOK_COLON);
    if (ok)
    {
        wf_init_settle(eng, fr);
        const uint32_t at = fr->is_array ? fr->idx * fr->stride : fr->cur_fi != 0u ? eng->struct_fields[fr->cur_fi].byte_off : 0u;
        // The lanes write without looking for elements that wait for their labels, or for earlier values.
        ok = (BUSTER_LIKELY(fr->seen_hi == 0u) || at >= fr->seen_hi) && !wf_label_data_ahead(eng, (uint32_t)fr->base_off + at);
        wf_expect_init_item(eng, p);
    }
    if (ok && fr->is_array)
    {
        const bool several = fr->count == 0u || fr->idx + 3u < fr->count;
        if (k == WF_TOK_INT && next == WF_TOK_COMMA && p + 1u < stop_at)
        {
            p = wf_init_flat_int_array_avx512(eng, fr, base, w->open, &w->end, p, stop_at);
        }
        else if (k == WF_TOK_LBRACE && several && p + 3u <= limit && (fr->elem_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
        {
            const uint32_t sid = (fr->elem_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            if (sid != 0u && sid <= eng->struct_count && (eng->structs[sid].complete & 4u) == 0u &&
                (next == WF_TOK_IDENT || next == WF_TOK_INT || next == WF_TOK_INT64 || next == WF_TOK_CHAR || next == WF_TOK_MINUS))
            {
                p = wf_init_flat_struct_array_avx512(eng, fr, base, w->open, &w->end, p, stop_at, limit);
            }
        }
        else if (k == WF_TOK_LBRACE && several && next == WF_TOK_LBRACE && p + 4u <= limit && (fr->elem_ty & BUSTER_WF_TY_ARRAY) != 0u)
        {
            p = wf_init_flat_2d_struct_array_cold(eng, fr, base, w->open, &w->end, p, stop_at, limit);
        }
    }
    else if (ok && fr->is_struct && fr->cur_fi != 0u)
    {
        const bool inside = eng->init_frame_top - w->first >= 2u;
        // The lane goes on into the next rows with this frame, so a row that is copied to a range's others has to end by itself. It enters no
        // row that a value has reached before (w->end): what waits there for its label or is replaced is the walk's.
        const bool rows = inside && fr->has_brace && fr->rep == 0u && fr->trailing_rparen == 0u && fr[-1].is_array && fr[-1].elem_ty == fr->ty && fr[-1].stride == fr->stride && fr->stride > 0u;
        const bool zeroed = !w->open || (inside && ((uint32_t)fr->base_off - base) + fr->stride <= w->end);
        if (zeroed && (rows || eng->struct_fields[fr->cur_fi].next_field != 0u))
        {
            p = wf_init_global_struct_burst_cold(eng, fr, rows ? &fr[-1] : NULL, w->open, base, &w->end, p, stop_at, limit);
        }
    }
    return p;
}

// Reads on from the token *P_IO to the next value of W: true when ITEM has it. *P_IO is behind it then, unless it is an expression, whose end
// its user finds (wf_init_behind_value). False at the object's end, after a failure and at STOP_AT, where no value has begun; there the walk
// can go on later. The lanes store a static table's values on the way.
BUSTER_WF_END
static bool wf_init_next(WfEngine* eng, WfInitWalk* w, uint32_t* p_io, uint32_t stop_at, uint32_t limit, WfInitItem* item)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t p = *p_io;
    bool found = false;
    while (!found && !eng->failed && (p < stop_at || w->raw_left != 0u) && (w->fresh || eng->init_frame_top != w->first))
    {
        uint32_t after = p; // the lanes' values
        bool place = false;
        item->rep.n = 0u;
        item->rep.stale = false;
        item->kind = WF_INIT_VALUE;
        item->stale = false;
        item->named = false;
        item->whole = false;
        item->count = 1u;
        if (w->use == WF_INIT_STATIC && !w->fresh)
        {
            const WfInitFrame* const fr = &eng->init_stack->frames[eng->init_frame_top - 1u];
            const uint8_t k = kinds[p];
            const bool table = w->raw_left == 0u && (k == WF_TOK_LBRACE || k == WF_TOK_INT || (fr->is_struct && k != WF_TOK_RBRACE && k != WF_TOK_DOT && k != WF_TOK_AMP && k != WF_TOK_LBRACKET && k != WF_TOK_RAW_BYTES));
            w->relocs = fr->relocs;
            eng->data_reloc_from = fr->relocs;
            after = table ? wf_init_lanes(eng, w, p, stop_at, limit) : p;
        }
        if (after != p)
        {
            p = after;
        }
        else if (BUSTER_UNLIKELY(w->raw_left != 0u))
        {
            found = wf_init_take_bytes_cold(eng, w, item);
        }
        else if (BUSTER_UNLIKELY(w->fresh))
        {
            w->fresh = false;
            item->whole = true;
            item->off = w->base;
            item->ty = w->ty;
            place = true;
        }
        else
        {
            place = wf_init_find_place(eng, w, &p, limit, item);
        }
        found = place ? wf_init_read_value(eng, w, &p, limit, item) : found;
    }
    *p_io = p;
    return found;
}

// ---------------------------------------------------------------------------
// The elements of an array without a size
// ---------------------------------------------------------------------------

// The number of elements that the initializer at the `{` LBRACE gives an array of ELEM_TY without a size (C17 6.7.9p22): one behind the
// highest index that a value reaches.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_count_unsized_elems_cold(WfEngine* eng, uint32_t elem_ty, uint32_t lbrace_pos, uint32_t limit)
{
    uint32_t result = 0u;
    const WfNames names = wf_names_now(eng);
    if (!wf_braced_str_elems_cold(eng, elem_ty, lbrace_pos, limit, &result))
    {
        WfInitWalk w = wf_init_begin_cold(eng, WF_INIT_COUNT, 0, elem_ty);
        uint32_t p = lbrace_pos + 1u;
        w.declared = p;
        w.fresh = false;
        if (!eng->failed)
        {
            WfInitItem item;
            WfInitFrame* const fr = wf_init_open_cold(eng, 0, elem_ty, true);
            fr->ty = BUSTER_WF_TY_ARRAY; // of ELEM_TY, which has no type of its own yet
            fr->elem_ty = elem_ty;
            fr->is_array = true;
            fr->is_struct = false;
            fr->count = 0u;
            fr->idx = 0u; // an element `[0]` is full from the start
            fr->stride = 0u;
            (void)wf_init_next(eng, &w, &p, limit, limit, &item);
        }
        wf_init_end(eng, &w);
        result = w.most;
    }
    wf_names_take_back(eng, names);
    return result;
}

// ---------------------------------------------------------------------------
// Automatic objects
// ---------------------------------------------------------------------------

// Stores IV, the value of ITEM or of one of its bytes, at rbp + OFF, and in the other elements of its range.
BUSTER_WF_END
static void wf_init_store_local(WfEngine* eng, const WfInitItem* item, int32_t off, WfVal iv)
{
    const uint32_t ty = item->ty;
    const uint32_t from = wf_val_type(iv);
    const uint32_t total = wf_init_rep_total(&item->rep);
    const bool record = (ty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT;
    bool whole = true; // the other elements are copies of this one
    if ((record && wf_ty_is_complex(eng, ty)) || (BUSTER_UNLIKELY((from & BUSTER_WF_TY_PTR_MASK) == 0u && (from & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) != 0u) && from != ty))
    {
        // Another vector's bits, or an error: neither a struct, a vector nor void is a scalar's value.
        if (!record && wf_ty_is_vector(eng, from) && wf_checks_on(eng))
        {
            wf_fail_cold(eng, BUSTER_WF_VEC_CAST_ERROR); // the cast below makes an integer of one of its size
        }
        iv = wf_emit_cast_cold(eng, iv, wf_ty_strip_bitfield(ty), WF_REG_RAX);
    }
    if (record)
    {
        wf_check_record_value(eng, wf_val_type(iv), ty);
        wf_maybe_flush_mops(eng);
        wf_emit_init_record_cold(eng, off, ty, iv);
    }
    else if (wf_ty_is_ldouble(ty))
    {
        if (!wf_ty_ldouble_same(wf_val_type(iv), ty))
        {
            iv = wf_emit_ldouble_cast_cold(eng, iv, wf_ty_is_float128(ty) ? wf_ty_float128() : wf_ty_ldouble(), WF_REG_RAX);
        }
        const uint8_t base = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
        wf_maybe_flush_mops(eng);
        wf_emit_ldouble_copy_cold(eng, WF_REG_RBP, off, base, wf_val_disp(iv));
    }
    else if (wf_ty_is_i128(ty))
    {
        if (!wf_ty_is_i128(wf_val_type(iv)))
        {
            iv = wf_emit_i128_cast_cold(eng, iv, ty, WF_REG_RAX);
        }
        const uint8_t base = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
        wf_maybe_flush_mops(eng);
        wf_emit_i128_copy_cold(eng, WF_REG_RBP, off, base, wf_val_disp(iv));
    }
    else
    {
        const uint32_t to = wf_ty_strip_bitfield(ty);
        const uint32_t now = wf_val_type(iv);
        if (wf_ty_is_float(to) || wf_ty_is_float(now) || wf_ty_is_ldouble(now) || wf_ty_is_bool(to) || wf_ty_is_i128(now) || (wf_ty_size_log2(to) == 3u && wf_ty_size_log2(now) < 3u))
        {
            iv = wf_emit_cast_cold(eng, iv, to, WF_REG_RAX);
        }
        wf_emit_load_warm(eng, iv, WF_REG_RAX);
        whole = false;
        if (wf_ty_is_bitfield(ty))
        {
            wf_emit_bitfield_store_cold(eng, wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, off), WF_REG_RAX);
            for (uint32_t k = 1u; k < total; k += 1u)
            {
                // The store changes the register, and the bits around the field stay.
                wf_maybe_flush_mops(eng);
                wf_emit_bitfield_load_cold(eng, wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, off), WF_REG_RAX);
                wf_emit_bitfield_store_cold(eng, wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, off - (int32_t)wf_init_rep_back(&item->rep, k)), WF_REG_RAX);
            }
        }
        else
        {
            uint32_t size = 2u;
            const uint32_t op = wf_store_op_for_type(ty, &size);
            for (uint32_t k = 0u; k < total; k += 1u)
            {
                wf_maybe_flush_mops(eng);
                wf_emit_mop_fast(eng, wf_mop_pack(op, size, WF_REG_RAX, WF_REG_RBP, 0u, 0u, off - (int32_t)wf_init_rep_back(&item->rep, k)));
            }
        }
    }
    if (whole && item->rep.n != 0u)
    {
        wf_emit_init_rep_cold(eng, off, wf_type_byte_size(eng, ty), &item->rep);
    }
}

// Whether the zero that starts with a token of KIND converts to the scalar TY without a cast: `0.0` to no pointer, and `(void *)0` to no number.
static inline bool wf_init_zero_converts(uint8_t kind, uint32_t ty)
{
    const bool pointer = (ty & BUSTER_WF_TY_PTR_MASK) != 0u;
    return kind == WF_TOK_FLOAT ? !pointer : kind != WF_TOK_LPAREN || pointer || wf_ty_is_bool(ty);
}

// The initializer of the automatic object TY at rbp + BASE_SLOT: a list in braces, or a string literal. Both callers
// (wf_expr_compound_lit_cold and local decl lowering) pre-zero the entire stack slot via wf_emit_zero_slot_cold.
BUSTER_WF_COLD_OZ
static void wf_init_local_mem_cold(WfEngine* eng, int32_t base_slot, uint32_t ty, uint32_t* pos_io, uint32_t limit)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t p = *pos_io;
    uint32_t zero_end = 0u;
    uint32_t scalar = 0u;
    ty = wf_ty_unatomic(eng, ty);
    if (p < limit && kinds[p] == WF_TOK_LBRACE && wf_init_match_simple_zero(eng, kinds, eng->tile->data, p + 1u, limit, &zero_end) && wf_init_first_scalar_cold(eng, ty, &scalar) &&
        wf_init_zero_converts(kinds[p + 1u], scalar))
    {
        p = zero_end; // the slot has been zeroed (#5275)
    }
    else
    {
        const uint32_t note_from = eng->init_note_from;
        const uint32_t note_count = eng->init_note_count;
        WfInitWalk w = wf_init_begin_cold(eng, WF_INIT_AUTO, base_slot, ty);
        WfInitItem item;
        eng->init_note_from = note_count;
        while (wf_init_next(eng, &w, &p, limit, limit, &item))
        {
            wf_maybe_flush_mops(eng);
            if (item.kind == WF_INIT_VALUE)
            {
                const uint32_t end = item.e != 0u ? item.e : wf_init_value_end(eng->tile, item.s, limit, item.whole);
                if (end > item.s)
                {
                    wf_init_store_local(eng, &item, item.off, wf_lower_initializer(eng, item.s, end, item.ty, WF_REG_RAX));
                }
                p = wf_init_behind_value(eng, item.s, end, limit, item.whole);
            }
            else if (item.kind == WF_INIT_TEXT)
            {
                // A wide literal's elements come as their code units' bytes (#5345), stored as a narrow one's.
                const uint32_t size = wf_type_byte_size(eng, item.ty);
                uint32_t s = item.s;
                wf_emit_local_str_init_cold(eng, &s, item.e, item.off, size, item.whole);
                if (item.rep.n != 0u)
                {
                    wf_emit_init_rep_cold(eng, item.off, size, &item.rep);
                }
            }
            else
            {
                const uint32_t size = wf_type_byte_size(eng, item.ty);
                for (uint32_t i = 0u; i < item.count; i += 1u)
                {
                    wf_maybe_flush_mops(eng);
                    wf_init_store_local(eng, &item, item.off + (int32_t)(i * size), wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)item.bytes[i]));
                }
            }
        }
        wf_init_end(eng, &w);
        eng->init_note_from = note_from;
        wf_init_note_rewind(eng, note_count);
    }
    *pos_io = p;
}

// ---------------------------------------------------------------------------
// Static objects
// ---------------------------------------------------------------------------

// Stores the bytes of a run in ITEM's scalars, which lie side by side.
BUSTER_WF_COLD
static void wf_init_store_bytes_cold(WfEngine* eng, const WfInitItem* item)
{
    const uint32_t ty = item->ty;
    const uint32_t size = wf_type_byte_size(eng, ty);
    const uint32_t off = (uint32_t)item->off;
    const bool number = (ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_I128)) == 0u && !wf_ty_is_bool(ty);
    if ((uint64_t)off + (uint64_t)size * item->count > eng->data_cap)
    {
        wf_fail_cold(eng, "data section capacity exceeded");
    }
    else if (number && size <= 8u)
    {
        wf_store_raw_bytes_scalar_array(eng->data_sec + off, size, item->bytes, item->count);
    }
    else
    {
        for (uint32_t i = 0u; i < item->count; i += 1u)
        {
            wf_store_global_const_cold(eng, off + i * size, ty, wf_const_integer(item->bytes[i], wf_type_int(WF_RANK_INT, false)));
        }
    }
}

// Reads the value of the level LV's item, or reads it again after one of its compound literals has been initialized, and stores it. True if
// it names a literal that has to be initialized first: LIT has that one then, and *P_IO is its `{`.
BUSTER_WF_COLD
static bool wf_init_store_value_cold(WfEngine* eng, WfGInitLevel* lv, uint32_t* p_io, uint32_t limit, WfGlobalLit* lit)
{
    WfInitItem* const item = &lv->item;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t off = (uint32_t)item->off;
    const uint32_t ty = item->ty;
    const bool number = item->rep.n == 0u && (ty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_I128)) == 0u && !wf_ty_is_ldouble(ty) &&
                        (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) != BUSTER_WF_TY_STRUCT;
    uint32_t p = item->s;
    int64_t value = 0;
    bool pending = false;
    wf_expect(eng, !wf_init_value_ends(kinds, p, limit), p);
    if (number && (wf_try_parse_init_int_or_chain(eng, kinds, eng->tile->data, p, limit, &value, &p) ||
                   (kinds[p] == WF_TOK_KW_SIZEOF && wf_try_parse_init_sizeof_str(eng, kinds, eng->tile->data, p, limit, &value, &p))))
    {
        if (BUSTER_UNLIKELY((ty & BUSTER_WF_TY_PTR_MASK) != 0u && value != 0))
        {
            (void)wf_convert_invalid_cold(eng, ty, wf_ty_scalar(2u, false), false);
        }
        wf_store_global_int_inline(eng, off, ty, value);
    }
    else
    {
        pending = wf_eval_global_scalar_cold(eng, off, ty, &p, limit, lv->lits, lit);
    }
    if (!pending && item->rep.n != 0u && !wf_ty_is_bitfield(ty))
    {
        wf_init_global_rep_cold(eng, off, wf_type_byte_size(eng, ty), &item->rep);
    }
    else if (!pending && item->rep.n != 0u && !eng->failed)
    {
        // The bits around the field stay, so its bytes can't be copied.
        const int64_t field = wf_bitfield_value(eng->data_sec + off, ty);
        const uint32_t total = wf_init_rep_total(&item->rep);
        for (uint32_t k = 1u; k < total; k += 1u)
        {
            wf_store_global_int_inline(eng, off - wf_init_rep_back(&item->rep, k), ty, field);
        }
    }
    *p_io = pending ? p : wf_init_behind_value(eng, item->s, p, limit, item->whole);
    return pending;
}

// Stores the string literal of ITEM in the character array that it initializes. The object of W may be that array, without a size.
BUSTER_WF_COLD
static void wf_init_store_text_cold(WfEngine* eng, WfInitWalk* w, WfInitItem* item)
{
    // A wide literal's elements come as their code units' bytes (#5345); the NUL is one element.
    const uint32_t unit = wf_init_str_elem_size(eng, item->ty);
    const uint32_t off = (uint32_t)item->off;
    const uint32_t cap = eng->data_cap > off ? eng->data_cap - off : 0u;
    const uint32_t size = wf_type_byte_size(eng, item->ty);
    const uint32_t most = size != 0u && size < cap ? size : cap;
    uint32_t s = item->s;
    const uint32_t bytes = wf_unescape_adj_str_cold(eng, &s, item->e, eng->data_sec + off, most);
    const bool nul = bytes + unit <= most;
    if (off + bytes > eng->data_cap || (size == 0u && off + bytes + unit > eng->data_cap))
    {
        wf_fail_cold(eng, "data section capacity exceeded");
    }
    else if (nul)
    {
        memset(eng->data_sec + off + bytes, 0, unit);
    }
    if (item->whole)
    {
        w->end = bytes + (nul ? unit : 0u);
    }
    else if (size == 0u)
    {
        if (off + bytes + unit > wf_init_room_cold(eng, w))
        {
            (void)wf_init_open_member_cold(eng, w, item->ty, false);
        }
        wf_init_reach(eng, w, item->off, bytes + unit);
    }
    if (item->rep.n != 0u && !eng->failed)
    {
        item->rep.relocs = eng->data_reloc_count; // a string has none
        wf_init_global_rep_cold(eng, off, size, &item->rep);
    }
}

// Goes on with the level LV from the token P: to its object's end, to STOP_AT, or to a compound literal that has to be initialized before the
// value that names it. LIT has that one then, whose `{` this returns, and the level is in the state WF_GINIT_VALUE.
BUSTER_WF_COLD
static uint32_t wf_init_level_cold(WfEngine* eng, WfGInitLevel* lv, uint32_t p, uint32_t stop_at, uint32_t limit, WfGlobalLit* lit)
{
    WfInitWalk* const w = &lv->walk;
    bool pending = false;
    bool more = true;
    if (lv->state == WF_GINIT_VALUE && !eng->failed)
    {
        eng->data_reloc_from = w->relocs;
        pending = wf_init_store_value_cold(eng, lv, &p, limit, lit);
    }
    while (more && !pending)
    {
        more = wf_init_next(eng, w, &p, stop_at, limit, &lv->item);
        if (more)
        {
            WfInitItem* const item = &lv->item;
            if (BUSTER_UNLIKELY(wf_label_data_ahead(eng, (uint32_t)item->off)))
            {
                wf_label_data_drop_cold(eng, (uint32_t)item->off, wf_type_byte_size(eng, item->ty) * item->count); // what this value replaces no longer waits for its labels
            }
            if (item->kind == WF_INIT_VALUE)
            {
                w->end = item->whole ? wf_type_byte_size(eng, item->ty) : w->end;
                item->rep.relocs = item->stale ? w->relocs : eng->data_reloc_count;
                lv->lits = eng->const_lit_count;
                pending = wf_init_store_value_cold(eng, lv, &p, limit, lit);
            }
            else if (item->kind == WF_INIT_TEXT)
            {
                wf_init_store_text_cold(eng, w, item);
            }
            else
            {
                wf_init_store_bytes_cold(eng, item);
            }
        }
    }
    lv->state = pending ? WF_GINIT_VALUE : WF_GINIT_ITEMS;
    return p;
}

// A new level for the static object TY at OFF on top of eng->init_stack, or NULL (the compile failed) when the levels are full.
BUSTER_WF_COLD_OZ
static WfGInitLevel* wf_ginit_push_cold(WfEngine* eng, uint32_t off, uint32_t ty)
{
    WfGInitLevel* result = NULL;
    if (eng->ginit_top < BUSTER_WF_GINIT_MAX_LEVELS)
    {
        result = &eng->init_stack->levels[eng->ginit_top];
        result->walk = wf_init_begin_cold(eng, WF_INIT_STATIC, (int32_t)off, ty); // the rest is set when it is needed
        result->state = WF_GINIT_START;
        result->started = false;
        result->restarted = false;
        result->overlaid = false;
        result->lit_align = 0u;
        eng->ginit_top += 1u;
    }
    else
    {
        wf_fail_cold(eng, "initializer nesting depth exceeded");
    }
    return result;
}

// An array of unknown size and a flexible array member have no size until their initializer ends, so the literals that
// it names were placed right after what was reserved, where the object's later elements then went (#5851). When the
// level lv, which has just ended, wrote past its reserved bytes and something was placed there, this takes it back to its
// start with everything it wrote reserved, and returns true: the walk reads the same tokens again and writes as much.
//
// Only what grows with each reading goes back: the sections' bytes, the relocations and the label fix-ups. The rest is
// left as the first reading made it, since finding it again changes nothing: a tag keeps its type and an enumerator its
// value, a name its symbol, an array type its number. A struct without a tag becomes a new type each time, which
// nothing after the literal can name; the walk reads a literal's type name more than once anyway. No function is lowered
// meanwhile, as the queue is empty before an object starts. open_array_types.c checks this.
BUSTER_WF_COLD
static bool wf_ginit_restart_cold(WfEngine* eng, WfGInitLevel* lv)
{
    const uint32_t off = (uint32_t)lv->walk.base;
    const uint32_t unit = lv->walk.open ? wf_type_byte_size(eng, wf_ty_deref_ext(eng, lv->walk.ty)) : 1u;
    const uint32_t stride = unit != 0u ? unit : 1u;
    const uint64_t written = ((uint64_t)lv->walk.end + stride - 1u) / stride * stride;
    // The optimizing path keeps some bytes free after the object.
    const uint64_t gap = lv->restarted ? 0u : lv->reserved_end - off - wf_type_byte_size(eng, lv->walk.ty);
    const uint64_t object_end = off + written + gap;
    const bool over = object_end > lv->reserved_end && !eng->failed;
    const uint64_t end = over ? lv->reserved_end + wf_init_lit_shift(lv->lit_align, object_end - lv->reserved_end) : lv->reserved_end;
    if (over && (lv->restarted || end > eng->data_cap))
    {
        wf_fail_cold(eng, lv->restarted ? "a static initializer's size changed when it was read again" : "data section capacity exceeded");
    }
    const bool restart = over && !eng->failed;
    if (restart)
    {
        const uint32_t dirty = eng->data_used > (uint32_t)end ? eng->data_used : (uint32_t)end;
        const WfInitRep none = { .n = 0u };
        memset(eng->data_sec + off, 0, dirty - off);
        wf_init_note_drop_cold(eng, eng->init_note_from, (int32_t)off, dirty - off, NULL, 0u, &none, 0u);
        wf_rodata_rewind(eng, lv->start_rodata);
        eng->data_used = (uint32_t)end;
        eng->data_reloc_count = lv->start_relocs;
        wf_data_reloc_index_cut(eng);
        eng->data_reloc_max_off = lv->start_reloc_max;
        eng->label_data_fixup_count = lv->start_labels;
        lv->walk = wf_init_begin_cold(eng, WF_INIT_STATIC, (int32_t)off, lv->walk.ty);
        lv->reserved_end = (uint32_t)end;
        lv->lit_align = 0u;
        lv->restarted = true;
        lv->overlaid = false;
        lv->state = WF_GINIT_ITEMS;
    }
    return restart;
}

// Runs the static initializers of the levels above `base` from `p` (#5443). The top level reads its initializer; a value that names a
// compound literal pushes the literal's level, and when that level ends it is popped and its value goes on. The level at `base` stops at
// `stop_at` or at its end and stays on the stack, for its caller to read and pop; the literals' levels run to `limit`. Returns the
// position after the last token read.
BUSTER_WF_COLD_OZ
static uint32_t wf_init_global_run_cold(WfEngine* eng, uint32_t base, uint32_t p, uint32_t stop_at, uint32_t limit)
{
    const uint32_t relocs = eng->data_reloc_from;
    bool running = eng->ginit_top > base;
    while (running)
    {
        WfGInitLevel* const lv = &eng->init_stack->levels[eng->ginit_top - 1u];
        const bool outer = eng->ginit_top - 1u == base;
        WfGlobalLit lit = { 0 };
        if (lv->state == WF_GINIT_START)
        {
            lv->started = true;
            lv->start_p = p;
            lv->reserved_end = eng->data_used;
            lv->start_rodata = eng->rodata_used;
            lv->start_relocs = eng->data_reloc_count;
            lv->start_reloc_max = eng->data_reloc_max_off;
            lv->start_labels = eng->label_data_fixup_count;
        }
        p = wf_init_level_cold(eng, lv, p, outer ? stop_at : limit, limit, &lit);
        if (lv->state == WF_GINIT_VALUE)
        {
            // An object without a size yet has no room of its own, so the literal can lie on what it has so far, its value's place included. If
            // the literal is only read, it is taken back, and those bytes with it.
            lv->overlaid = lv->overlaid || (!lit.in_tls && (uint32_t)lv->walk.base + lv->walk.end > eng->constants->const_lits[lit.number].data_used);
            WfGInitLevel* const child = wf_ginit_push_cold(eng, lit.aoff, lit.cty);
            if (child != NULL)
            {
                child->lit = lit;
            }
            else
            {
                wf_end_global_lit_cold(eng, &lit, 0u, p);
            }
        }
        else if (BUSTER_UNLIKELY(lv->started && (eng->data_used != lv->reserved_end || lv->overlaid)) && wf_ginit_restart_cold(eng, lv))
        {
            p = lv->start_p;
        }
        else if (outer)
        {
            running = false;
        }
        else
        {
            wf_init_end(eng, &lv->walk);
            eng->ginit_top -= 1u;
            wf_end_global_lit_cold(eng, &lv->lit, lv->walk.end, p);
        }
    }
    eng->data_reloc_from = relocs;
    return p;
}

// The initializer at *POS_IO of the static object TY at DATA_OFF. Returns the bytes written, from there on.
BUSTER_WF_COLD_OZ
static uint32_t wf_init_global_mem_cold(WfEngine* eng, uint32_t data_off, uint32_t ty, uint32_t* pos_io, uint32_t limit)
{
    const uint32_t note_from = eng->init_note_from;
    const uint32_t note_count = eng->init_note_count;
    const bool keeps_notes = eng->init_keeps_notes && !wf_tls_init_active(eng);
    const uint32_t base = eng->ginit_top;
    eng->init_note_from = note_count;
    eng->init_keeps_notes = false; // of an initializer inside this one
    WfGInitLevel* const root = wf_ginit_push_cold(eng, data_off, wf_ty_unatomic(eng, ty));
    uint32_t written = 0u;
    if (root != NULL)
    {
        *pos_io = wf_init_global_run_cold(eng, base, *pos_io, limit, limit);
        written = root->walk.end;
        wf_init_end(eng, &root->walk);
    }
    eng->ginit_top = base;
    eng->init_note_from = note_from;
    if (!keeps_notes)
    {
        wf_init_note_rewind(eng, note_count);
    }
    return written;
}

// Evaluates the initializer of the thread-local object at toff in .tdata, already zeroed and size bytes long before an
// open array's elements are counted. Its address constants are relocations against .tdata, and the compound literals
// it names, which have static storage duration, go to .data (#5850). Returns the bytes written; *has_reloc says
// whether the object has a relocation, and so belongs in .tdata although its bytes are all zero.
BUSTER_WF_COLD
static uint32_t wf_init_tls_mem_cold(WfEngine* eng, uint32_t toff, uint32_t size, uint32_t ty, uint32_t* pos_io, uint32_t limit,
                                     bool* has_reloc)
{
    const uint32_t relocs_before = eng->init_other.reloc_count;
    eng->init_other.used = toff + size;
    wf_tls_init_swap_cold(eng);
    const uint32_t written = wf_init_global_mem_cold(eng, toff, ty, pos_io, limit);
    if (wf_tls_init_active(eng)) // a failed compile may have stopped inside a compound literal
    {
        wf_tls_init_swap_cold(eng);
    }
    *has_reloc = eng->init_other.reloc_count != relocs_before;
    return written;
}
