// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Tables of literals, integers and member offsets (#6506). Included by compiler/lower.c.
//
// Read the field layout and the expressions of one complete record. Check a group
// of rows against that plan before producing any bytes or relocations. Expand the
// integer results into the layout with a pair of byte permutations, including zero
// bytes for padding and for the pointer fields the linker will fill.
//
// The scratch state lasts only for this run. An unsupported or incomplete row goes
// to the ordinary initializer with its first token still to read.

// A quotation mark before the first escape gives the length. Otherwise the normal
// literal reader determines it (64 also covers a longer string).
static inline uint32_t wf_init_raw_string(__m512i v)
{
    const uint64_t qm = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
    const uint64_t bm = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
    return (uint32_t)_tzcnt_u64(qm & (bm ^ (bm - 1u)));
}

static inline uint32_t wf_init_size_expr(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    uint32_t np = 0u;
    if (p + 4u < limit && kinds[p] == WF_TOK_KW_SIZEOF && kinds[p + 1u] == WF_TOK_LPAREN &&
        kinds[p + 2u] == WF_TOK_STR && kinds[p + 3u] == WF_TOK_RPAREN)
    {
        const uint8_t k4 = kinds[p + 4u];
        if (k4 == WF_TOK_COMMA || k4 == WF_TOK_RBRACE)
        {
            np = p + 4u;
        }
        else if ((k4 == WF_TOK_MINUS || k4 == WF_TOK_PLUS) && p + 6u < limit &&
                 kinds[p + 5u] == WF_TOK_INT && (kinds[p + 6u] == WF_TOK_COMMA || kinds[p + 6u] == WF_TOK_RBRACE))
        {
            np = p + 6u;
        }
    }
    return np;
}

// Accept a literal or a parenthesized literal, optionally cast to a pointer to a typedef.
static inline uint32_t wf_init_pointer_expr(
    const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit,
    uint32_t* string)
{
    uint32_t sp_tok = 0u;
    uint32_t np = 0u;
    const uint8_t pk = kinds[p];
    if (pk == WF_TOK_STR && p + 1u < limit &&
        (kinds[p + 1u] == WF_TOK_COMMA || kinds[p + 1u] == WF_TOK_RBRACE))
    {
        sp_tok = p;
        np = p + 1u;
    }
    else if (pk == WF_TOK_LPAREN)
    {
        if (p + 3u < limit && kinds[p + 1u] == WF_TOK_STR && kinds[p + 2u] == WF_TOK_RPAREN &&
            (kinds[p + 3u] == WF_TOK_COMMA || kinds[p + 3u] == WF_TOK_RBRACE))
        {
            sp_tok = p + 1u;
            np = p + 3u;
        }
        else if (p + 5u < limit && kinds[p + 1u] == WF_TOK_IDENT && kinds[p + 2u] == WF_TOK_STAR &&
                 kinds[p + 3u] == WF_TOK_RPAREN &&
                 wf_bind_sym_kind(eng->binds[datas[p + 1u]]) == WF_SYM_TYPEDEF)
        {
            if (kinds[p + 4u] == WF_TOK_STR &&
                (kinds[p + 5u] == WF_TOK_COMMA || kinds[p + 5u] == WF_TOK_RBRACE))
            {
                sp_tok = p + 4u;
                np = p + 5u;
            }
            else if (p + 7u < limit && kinds[p + 4u] == WF_TOK_LPAREN &&
                     kinds[p + 5u] == WF_TOK_STR && kinds[p + 6u] == WF_TOK_RPAREN &&
                     (kinds[p + 7u] == WF_TOK_COMMA || kinds[p + 7u] == WF_TOK_RBRACE))
            {
                sp_tok = p + 5u;
                np = p + 7u;
            }
        }
    }
    *string = sp_tok;
    return np;
}

// A row of integer values, member offsets and narrow string pointers. Pointer columns consume their
// relocations in source order. The size of an adjacent literal can come from exactly
// those bytes. The field type supplies where each byte of a value goes.
typedef struct WfTablePart WfTablePart;
struct WfTablePart
{
    uint32_t at;
    uint32_t type;
    uint32_t arg;
    uint32_t cast;
    uint32_t size;
    uint32_t n;
    uint64_t ids;
    uint64_t operands;
    uint32_t sid;    // nonzero for a projected member offset
    uint32_t member; // the member token relative to arg
    uint32_t last;
    uint64_t value;
};

typedef struct WfTableTemplate WfTableTemplate;
struct WfTableTemplate
{
    uint32_t step;
    uint32_t count;
    uint32_t strings;
    uint8_t select[128];
    WfTablePart parts[15];
};

static inline bool wf_table_char_pointer(uint32_t ty)
{
    return (ty & ~BUSTER_WF_TY_PUNSIGNED) == wf_ty_ptr(wf_ty_scalar(0u, false), 1u);
}

// Identify a pure integer expression by its operators and operands. The evaluator
// still checks and converts each changed expression, including integer promotions.
static bool wf_table_expr(WfTablePart* part, const uint8_t* k, uint32_t room)
{
    const __m512i vk = _mm512_loadu_si512(k);
    const uint64_t sep = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_COMMA)) |
                         _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_RBRACE));
    const uint32_t n = (uint32_t)_tzcnt_u64(sep);
    const uint64_t use = _bzhi_u64(~UINT64_C(0), n);
    const uint64_t operators = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_LPAREN)) |
                               _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_RPAREN)) |
                               _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_BITOR)) |
                               _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_PLUS)) |
                               _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_MINUS)) |
                               _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_STAR));
    part->n = n;
    part->ids = use & _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_IDENT));
    part->operands = part->ids | (use & (_mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_INT)) |
                                         _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_INT64))));
    return n < room && n < 64u && part->operands != 0u && (use & ~(operators | part->operands)) == 0u;
}

// The only varying operand of a projection is the name of a direct
// member. A cast to an unsigned integer at least as wide as the field and
// additions of invariant amounts preserve the low bits of the offset plus
// a constant. Obtain that constant from the ordinary evaluator once.
BUSTER_WF_PRESERVE_UNLIKELY
static bool wf_table_projection(const WfEngine* eng, WfTablePart* part, uint32_t start, uint32_t stop)
{
    const uint8_t* const k = eng->tile->kind + start;
    const uint32_t* const d = eng->tile->data + start;
    const uint32_t at = k[0] == WF_TOK_LPAREN ? 3u : 0u;
    bool ok = start + at + 6u < stop && k[at] == WF_TOK_KW_BUILTIN_OFFSETOF && k[at + 1u] == WF_TOK_LPAREN &&
              k[at + 2u] == WF_TOK_IDENT && k[at + 3u] == WF_TOK_COMMA && k[at + 4u] == WF_TOK_IDENT && k[at + 5u] == WF_TOK_RPAREN;
    if (ok && at != 0u)
    {
        ok = k[1] == WF_TOK_IDENT && k[2] == WF_TOK_RPAREN;
        if (ok)
        {
            const WfBind b = eng->binds[d[1]];
            const uint32_t ty = wf_val_type(b);
            ok = wf_bind_sym_kind(b) == WF_SYM_TYPEDEF && (ty & ~BUSTER_WF_TY_SIZE_MASK) == BUSTER_WF_TY_UNSIGNED &&
                 wf_ty_size_log2(ty) >= wf_ty_size_log2(part->type);
        }
    }
    if (ok)
    {
        const WfBind rec = eng->binds[d[at + 2u]];
        const uint32_t word = wf_val_type(rec);
        const uint32_t sid = (word & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        ok = wf_bind_sym_kind(rec) == WF_SYM_TYPEDEF && (word & ~BUSTER_WF_TY_SID_MASK) == BUSTER_WF_TY_STRUCT &&
             wf_type_record_complete(eng, word) && !wf_si_is_lazy(&eng->structs[sid]);
        part->sid = sid;
        part->member = at + 4u;
    }
    uint32_t n = at + 6u;
    while (ok && n < 59u && start + n + 1u < stop && (k[n] == WF_TOK_PLUS || k[n] == WF_TOK_MINUS))
    {
        if (k[n + 1u] == WF_TOK_INT && d[n + 1u] <= 65535u)
        {
            // Even after integer promotion of an unsigned short, the sum fits int.
            n += 2u;
        }
        else if (start + n + 5u < stop && k[n + 1u] == WF_TOK_KW_SIZEOF && k[n + 2u] == WF_TOK_LPAREN &&
                 k[n + 3u] == WF_TOK_IDENT && k[n + 4u] == WF_TOK_RPAREN)
        {
            const WfBind b = eng->binds[d[n + 3u]];
            const uint32_t t = wf_val_type(b);
            ok = wf_bind_sym_kind(b) == WF_SYM_TYPEDEF &&
                 ((t & ~(BUSTER_WF_TY_SIZE_MASK | BUSTER_WF_TY_UNSIGNED)) == 0u ||
                  ((t & ~BUSTER_WF_TY_SID_MASK) == BUSTER_WF_TY_STRUCT && wf_type_record_complete(eng, t) &&
                   !wf_si_is_lazy(&eng->structs[(t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT])));
            n += 5u;
        }
        else
        {
            ok = false;
        }
    }
    ok = ok && start + n < stop && (k[n] == WF_TOK_RBRACE || k[n] == WF_TOK_COMMA);
    if (ok)
    {
        const __m512i vk = _mm512_loadu_si512(k);
        const uint64_t terms = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_IDENT)) |
                               _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_INT));
        part->operands = _bzhi_u64(terms, n) & ~(UINT64_C(1) << part->member);
        part->n = n;
    }
    return ok;
}

typedef struct WfTableDepth WfTableDepth;
struct WfTableDepth
{
    uint32_t at;
    uint32_t field;
};

BUSTER_WF_PRESERVE_UNLIKELY
static bool wf_table_template(WfEngine* eng, const WfInitFrame* fr, uint32_t p, uint32_t stop, WfTableTemplate* plan)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const data = eng->tile->data;
    WfTableDepth stack[4] = { 0 };
    uint32_t depth = 0u;
    uint32_t at = 0u;
    uint32_t ty = fr->elem_ty;
    uint32_t q = p;
    bool ok = false;
    plan->strings = 0u;
    bool projects = false;
    uint32_t overlap = 0u;
    uint32_t used = 0u;
    plan->count = 0u;
    memset(plan->select, 0, sizeof(plan->select));
    while (q < stop && q - p < 192u && plan->count < 15u)
    {
        if ((ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT)
        {
            const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            if (kinds[q] != WF_TOK_LBRACE || depth == 3u || sid == 0u || sid > eng->struct_count)
            {
                break;
            }
            const WfStructInfo* const si = &eng->structs[sid];
            // An unbraced first member of a union can be an anonymous
            // struct. Allow only its scalar fields, in initializer order.
            if (depth == 0u && (si->overlap_flags & BUSTER_WF_STRUCT_IS_UNION) != 0u &&
                eng->init_note_from == eng->init_note_count)
            {
                overlap = sid;
            }
            if (wf_si_is_lazy(si) || si->is_vector || (overlap == 0u && (si->overlap_flags & ~BUSTER_WF_STRUCT_MEMBERS_INDEXED) != 0u) ||
                (overlap != 0u && depth != 0u) || si->first_field == 0u ||
                at > fr->stride || si->size == 0u || si->size > fr->stride - at)
            {
                break;
            }
            depth += 1u;
            stack[depth] = (WfTableDepth){ at, si->first_field };
            q += 1u;
        }
        else
        {
            WfTablePart part = { .at = at, .arg = q - p, .type = ty };
            uint32_t width = 0u;
            uint32_t pos = at;
            if (overlap == 0u && wf_table_char_pointer(ty) && at + 8u <= fr->stride)
            {
                uint32_t arg;
                const uint32_t end = wf_init_pointer_expr(eng, kinds, data, q, stop, &arg);
                if (end == 0u || (arg >= q + 4u && (wf_val_type(eng->binds[data[q + 1u]]) & ~BUSTER_WF_TY_UNSIGNED) != 0u))
                {
                    break;
                }
                part.arg = arg - p;
                part.cast = arg >= q + 4u ? q + 1u - p : 0u;
                plan->strings |= 1u << plan->count;
                q = end;
                const uint32_t fi = stack[depth].field;
                if (fi != 0u && q + 1u < stop && kinds[q] == WF_TOK_COMMA && kinds[q + 1u] == WF_TOK_KW_SIZEOF)
                {
                    const WfStructField f = eng->struct_fields[fi];
                    const uint32_t after = wf_init_size_expr(kinds, q + 1u, stop);
                    if (after == 0u || (f.field_type & ~(BUSTER_WF_TY_SIZE_MASK | BUSTER_WF_TY_UNSIGNED)) != 0u)
                    {
                        break;
                    }
                    part.size = q + 1u - p;
                    part.n = after - (q + 1u);
                    width = 1u << wf_ty_size_log2(f.field_type);
                    if (f.byte_off >= fr->stride - stack[depth].at)
                    {
                        break;
                    }
                    pos = stack[depth].at + f.byte_off;
                    if (pos < at + 8u)
                    {
                        break;
                    }
                    stack[depth].field = f.next_field;
                    q = after;
                }
            }
            else if ((ty & ~(BUSTER_WF_TY_SIZE_MASK | BUSTER_WF_TY_UNSIGNED)) == 0u)
            {
                if (!wf_table_expr(&part, kinds + q, stop - q))
                {
                    if (!wf_table_projection(eng, &part, q, stop))
                    {
                        break;
                    }
                    projects = true;
                }
                width = 1u << wf_ty_size_log2(ty);
                q += part.n;
            }
            else
            {
                break;
            }
            if (at < used || pos > fr->stride || width > fr->stride - pos)
            {
                break;
            }
            used = width == 0u ? at + 8u : pos + width;
            plan->parts[plan->count++] = part;
            for (uint32_t j = 0u; j < width; j += 1u)
            {
                plan->select[pos + j] = (uint8_t)(plan->count * 8u + j);
            }
            while (depth != 0u && stack[depth].field == 0u)
            {
                if (q < stop && kinds[q] == WF_TOK_COMMA)
                {
                    q += 1u;
                }
                if (q >= stop || kinds[q] != WF_TOK_RBRACE)
                {
                    break;
                }
                q += 1u;
                depth -= 1u;
            }
            if (q >= stop || kinds[q] != WF_TOK_COMMA)
            {
                break;
            }
            q += 1u;
            if (depth == 0u)
            {
                plan->step = q - p;
                ok = (projects || plan->strings != 0u) && q - p <= 192u;
                break;
            }
        }
        if (stack[depth].field == 0u)
        {
            break;
        }
        const WfStructField f = eng->struct_fields[stack[depth].field];
        if (f.byte_off >= fr->stride - stack[depth].at)
        {
            break;
        }
        if (overlap != 0u && (f.field_type & ~(BUSTER_WF_TY_SIZE_MASK | BUSTER_WF_TY_UNSIGNED)) != 0u)
        {
            break;
        }
        at = stack[depth].at + f.byte_off;
        ty = f.field_type;
        stack[depth].field = overlap == 0u ? f.next_field : wf_init_field_after_cold(eng, overlap, stack[depth].field);
    }
    return ok;
}

// Preserve the pool's source order and use the exact offset it returns, including
// for repeated literals. Escapes and longer strings use the constant reader.
static inline uint32_t wf_table_put_string(WfEngine* eng, uint32_t arg, uint32_t target, uint32_t index)
{
    uint32_t off;
    const uint32_t src_off = eng->tile->data[arg];
    const __m512i v = _mm512_loadu_si512(eng->src + src_off + 1u);
    uint32_t bytes = wf_init_raw_string(v);
    if (BUSTER_LIKELY(bytes < 64u && eng->rodata_used + 64u <= eng->rodata_cap))
    {
        off = wf_ro_str_emit_narrow_fast(eng, src_off, v, bytes);
    }
    else
    {
        WfCe c = { .p = arg, .limit = arg + 1u };
        off = wf_ce_put_string_cold(eng, &c, &bytes, NULL);
    }
    eng->data_relocs[index] = (WfObjReloc){
        .offset = target,
        .sym_idx = BUSTER_WF_CE_SYM_RODATA,
        .addend = (int32_t)off,
        .type = R_X86_64_64,
    };
    return bytes;
}

// A column can reuse its last result only if every operand has the same spelling and
// every operator is in the same position. An expression the integer reader declines
// leaves the whole record, including its relocations, to the ordinary initializer.
static bool wf_table_integer(WfEngine* eng, WfTablePart* part, uint32_t arg, uint64_t* value)
{
    const uint32_t* const data = eng->tile->data;
    bool same = part->last != 0u;
    for (uint32_t j = 0u; same && j < part->n; j += 16u)
    {
        same = _mm512_mask_cmpneq_epi32_mask((__mmask16)(part->operands >> j), _mm512_loadu_si512(data + arg + j),
                                             _mm512_loadu_si512(data + part->last + j)) == 0u;
    }
    bool ok = true;
    uint64_t offset = 0u;
    if (part->sid != 0u)
    {
        ok = same || part->last == 0u;
        if (ok)
        {
            const WfVal field = wf_member_lookup(eng, part->sid, data[arg + part->member]);
            offset = (uint64_t)wf_val_disp(field);
            ok = !wf_ty_is_bitfield(wf_val_type(field)) && !eng->failed;
            if (ok && !same)
            {
                uint32_t end;
                bool typed;
                const WfConst result = wf_const_by_integers_cold(eng, arg, arg + part->n + 1u, &end, &typed);
                ok = typed && wf_const_is_integer(&result) && end == arg + part->n && !eng->failed;
                if (ok)
                {
                    part->value = (uint64_t)result.integer - offset;
                    part->last = arg;
                }
            }
        }
    }
    else if (!same)
    {
        for (uint64_t ids = part->ids; ids != 0u; ids &= ids - 1u)
        {
            ok = ok && wf_bind_is_imm(eng->binds[data[arg + _tzcnt_u64(ids)]]);
        }
        WfCe c = { .p = arg, .limit = arg + part->n + 1u };
        WfConst result;
        ok = ok && wf_ce_is_integer_cold(eng, &c, part->type, &result) && c.p == arg + part->n;
        if (ok)
        {
            part->value = (uint64_t)result.integer;
            part->last = arg;
        }
    }
    *value = part->value + offset;
    return ok;
}

// Fill the integer columns first. A changed cast, type name or addend ends a projection.
// A paired sizeof must have the exact same source literal as the pointer of this row.
static bool wf_table_read_row(WfEngine* eng, WfTableTemplate* plan, uint32_t p, uint32_t q, uint64_t* values)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const data = eng->tile->data;
    bool ok = true;
    for (uint32_t j = 0u; ok && j < plan->count; j += 1u)
    {
        WfTablePart* const part = &plan->parts[j];
        const uint32_t arg = q + part->arg;
        if (part->operands == 0u)
        {
            const uint32_t token = data[arg];
            const uint8_t prev = token > 0u ? eng->src[token - 1u] : 0u;
            ok = (part->cast == 0u || data[p + part->cast] == data[q + part->cast]) &&
                 (part->size == 0u || token == data[q + part->size + 2u]) &&
                 prev != 'L' && prev != 'U' && prev != 'u' && prev != '8';
        }
        else if (part->n == 1u)
        {
            int64_t value = 0;
            ok = wf_init_term(eng, kinds[arg], data[arg], &value);
            values[j] = (uint64_t)value;
        }
        else
        {
            ok = wf_table_integer(eng, part, arg, values + j);
        }
    }
    return ok;
}

// Map up to eight records from two vectors into two vectors. Word zero supplies zeros
// for padding and for the pointer bytes the linker fills.
static uint32_t wf_table_group(WfTableTemplate* plan, uint32_t stride)
{
    uint32_t n = 1u;
    while (n < 8u && stride * n <= 64u && plan->count * n < 8u)
    {
        const uint32_t size = stride * n;
        const __m512i sel = _mm512_loadu_si512(plan->select);
        const uint64_t use = _bzhi_u64(~UINT64_C(0), size);
        const uint64_t fields = _mm512_cmpneq_epi8_mask(sel, _mm512_setzero_si512());
        const __m512i delta = _mm512_set1_epi8((char)(8u * n * plan->count));
        _mm512_mask_storeu_epi8(plan->select + size, use, _mm512_mask_add_epi8(sel, fields, sel, delta));
        n *= 2u;
    }
    return n;
}

// Integer columns can precede a literal or an offset. Only the template
// reader decides whether the tokens belong to the same complete record.
static inline bool wf_table_may_have_columns(const WfInitFrame* fr, const uint8_t* k)
{
    bool possible = k[0] == WF_TOK_STR && fr->stride == 8u;
    possible = possible || (k[0] == WF_TOK_LPAREN && k[1] == WF_TOK_LPAREN && fr->stride != 0u && fr->stride <= 8u);
    if (k[0] == WF_TOK_LBRACE && fr->stride != 0u && fr->stride <= 128u)
    {
        const __m128i first = _mm_loadu_si128((const void*)(k + 1u));
        possible = (_mm_cmpeq_epi8_mask(first, _mm_set1_epi8(WF_TOK_STR)) |
                    _mm_cmpeq_epi8_mask(first, _mm_set1_epi8(WF_TOK_KW_BUILTIN_OFFSETOF))) != 0u;
    }
    return possible;
}

BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_init_columns(WfEngine* eng, WfInitFrame* fr, uint32_t data_off,
                                 bool root_unbounded, uint32_t* written, uint32_t p, uint32_t stop)
{
    const uint32_t stride = fr->stride;
    const uint32_t base = (uint32_t)fr->base_off;
    const uint32_t cap = base < eng->data_cap ? (eng->data_cap - base) / stride : 0u;
    const uint32_t room = fr->count != 0u && fr->count < cap ? fr->count : cap;
    WfTableTemplate plan;
    uint32_t next = p;
    if (eng->tile->kind[p] == WF_TOK_LPAREN)
    {
        if (base >= data_off && fr->idx < room && room - fr->idx >= 8u)
        {
            next = wf_table_int_column(eng, fr, data_off, root_unbounded, written, p, stop, room);
        }
    }
    // The ordinary pointer and struct readers switch from appending to pooling at
    // different byte thresholds. Let them choose that boundary before batching.
    else if (base >= data_off && fr->idx < room && room - fr->idx >= 2u && wf_table_template(eng, fr, p, stop, &plan) &&
             2u * plan.step <= stop - p && (plan.strings == 0u || eng->ro_str.use_ht))
    {
        const uint32_t from = base + fr->idx * stride;
        const bool fresh = (eng->data_reloc_count == 0u || from > eng->data_reloc_max_off) && from - data_off >= *written;
        const uint32_t group = wf_table_group(&plan, stride);
        const uint32_t shift = (uint32_t)__builtin_ctz(group);
        uint64_t values[8][16] = { { 0u } };
        // Check the kinds of whole rows in one pass, including each comma.
        // The per-row checks below can still stop at any mismatched operand.
        uint32_t span = wf_table_span(eng->tile->kind + p, stop - p, plan.step, room - fr->idx, false);
        while (fresh && span >= 2u)
        {
            uint32_t rows = 0u;
            uint32_t q = next;
            while (rows < 8u && rows < span)
            {
                uint64_t* const words = values[rows >> shift] + 1u + (rows & (group - 1u)) * plan.count;
                if (!wf_table_read_row(eng, &plan, p, q, words))
                {
                    break;
                }
                rows += 1u;
                q += plan.step;
            }
            // These rows start after all prior writes and the template checks
            // increasing, disjoint destinations. Reserve the entire run here.
            // Growth can include the first allocation for thread-local data.
            uint32_t index = eng->data_reloc_count;
            const uint32_t relocations = rows * (uint32_t)__builtin_popcount(plan.strings);
            if (rows < 2u || (relocations > eng->data_reloc_cap - index &&
                              (!wf_grow_data_relocs_cold(eng) || relocations > eng->data_reloc_cap - index)))
            {
                break;
            }
            if (root_unbounded && next == p && from - data_off > *written)
            {
                memset(eng->data_sec + data_off + *written, 0, from - data_off - *written);
            }
            const uint32_t start = base + fr->idx * stride;
            for (uint32_t i = 0u; i < rows && !eng->failed; i += group)
            {
                uint64_t* const block = values[i >> shift];
                const uint32_t nr = rows - i < group ? rows - i : group;
                const uint32_t pos = start + i * stride;
                for (uint32_t r = 0u; r < nr && !eng->failed; r += 1u)
                {
                    const uint32_t row = next + (i + r) * plan.step;
                    for (uint32_t fields = plan.strings; fields != 0u && !eng->failed; fields &= fields - 1u)
                    {
                        const uint32_t j = (uint32_t)_tzcnt_u32(fields);
                        const WfTablePart* const part = &plan.parts[j];
                        const uint32_t len = wf_table_put_string(eng, row + part->arg, pos + r * stride + part->at, index);
                        index += 1u;
                        const uint32_t op = row + part->size;
                        const int64_t rhs = part->n == 6u ? (int64_t)(int32_t)eng->tile->data[op + 5u] : 0;
                        const int64_t delta = part->n == 6u && eng->tile->kind[op + 4u] == WF_TOK_MINUS ? -rhs : rhs;
                        block[1u + r * plan.count + j] = len + 1u + (uint64_t)delta;
                    }
                }
                const __m512i lo = _mm512_loadu_si512(block);
                const __m512i hi = _mm512_loadu_si512(block + 8u);
                for (uint32_t t = 0u; t < nr * stride; t += 64u)
                {
                    const __m512i bytes = _mm512_permutex2var_epi8(lo, _mm512_loadu_si512(plan.select + t), hi);
                    _mm512_mask_storeu_epi8(eng->data_sec + pos + t, _bzhi_u64(~UINT64_C(0), nr * stride - t), bytes);
                }
            }
            // String pooling changes only rodata. Publish all the new entries
            // together. The relocation index catches up at the next lookup.
            if (relocations != 0u && !eng->failed)
            {
                eng->data_reloc_count = index;
                const uint32_t last = eng->data_relocs[index - 1u].offset;
                if (last > eng->data_reloc_max_off)
                {
                    eng->data_reloc_max_off = last;
                }
            }
            next = q;
            span -= rows;
            fr->idx += rows;
            *written = start - data_off + rows * stride;
            if (rows < 8u || eng->failed)
            {
                break;
            }
        }
    }
    return next;
}
