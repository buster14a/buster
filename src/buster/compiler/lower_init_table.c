// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Static arrays of small records (#6506). Included by compiler/lower.c.
//
// Read the layout once. Each column maps one token to the bits it supplies in a record. The
// order of the fields and their widths come from the C type, including bit-fields and padding.
// The flat readers supply their checked field offsets. For nested types the ordinary initializer
// records the leaves and union choices of a whole record as it reads it.
//
// The plan borrows one row of this tile. Reuse it only within this array, on untouched storage,
// with the same tokens, separators and designators. An unsupported row, including a reference
// that needs a relocation, goes back to the ordinary reader at its opening brace.

typedef struct WfTableColumn WfTableColumn;
struct WfTableColumn
{
    uint8_t token;
    uint8_t kind;
    uint8_t bit;
    uint8_t width;
};
_Static_assert(sizeof(WfTableColumn) == 4u, "wf_table_columns interleaves four bytes per term");

typedef struct WfTableRow WfTableRow;
struct WfTableRow
{
    uint32_t first;
    uint32_t base;
    uint32_t count;
    uint32_t end;
    uint32_t notes;
    uint32_t note_end;
    uint32_t step;
    WfTableColumn columns[32];
};

// Only disjoint integer stores can be combined by OR. UINT32_MAX rejects the row.
static inline void wf_table_leaf(WfTableRow* row, uint32_t p, uint32_t next, uint8_t k, uint32_t byte, uint32_t ty)
{
    if (row->count < 32u)
    {
        const uint32_t bit = (byte - row->base) * 8u + (wf_ty_is_bitfield(ty) ? wf_ty_bf_off(ty) : 0u);
        const uint32_t width = wf_ty_is_bitfield(ty) ? wf_ty_bf_width(ty) : 8u << wf_ty_size_log2(ty);
        if (next != p + 1u || p - row->first >= 64u || byte - row->base >= 16u ||
            bit < row->end || width == 0u || bit + width > 128u ||
            (k != WF_TOK_INT && k != WF_TOK_IDENT && k != WF_TOK_INT64) || wf_ty_is_bool(ty))
        {
            row->count = UINT32_MAX;
        }
        else
        {
            row->columns[row->count] = (WfTableColumn){ (uint8_t)(p - row->first), k, (uint8_t)bit, (uint8_t)width };
            row->count += 1u;
            row->end = bit + width;
        }
    }
    else if (row->count == 32u)
    {
        row->count = UINT32_MAX;
    }
}

// One lane per record. Inactive lanes read the first record. A bad binding rejects the entire group before
// any store. The shifts past bit 63 give zero, including in the low word for fields placed in the high word.
BUSTER_WF_PRESERVE_UNLIKELY
static bool wf_table_pack(const WfEngine* eng, const WfTableColumn* columns, uint32_t n,
                          const uint32_t* data, uint32_t step, uint8_t* dst, uint32_t stride, uint32_t rows,
                          uint64_t initial_lo, uint64_t initial_hi)
{
    const __m256i lanes = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
    const __m256i offsets = _mm256_and_si256(_mm256_mullo_epi32(_mm256_set1_epi32((int)step), lanes),
                                              _mm256_cmpgt_epi32(_mm256_set1_epi32((int)rows), lanes));
    const __m512i imm = _mm512_set1_epi64(BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_IMM);
    __m512i flags = imm;
    __m512i lo = _mm512_set1_epi64((long long)initial_lo);
    __m512i hi = _mm512_set1_epi64((long long)initial_hi);
    for (uint32_t j = 0u; j < n; j += 1u)
    {
        const WfTableColumn c = columns[j];
        const __m256i raw = _mm256_i32gather_epi32((const int*)(data + c.token), offsets, 4);
        __m512i values;
        if (c.kind == WF_TOK_IDENT)
        {
            const __m512i b = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), 255u, raw, eng->binds, 8);
            flags = _mm512_and_si512(flags, b);
            values = _mm512_srai_epi64(b, 32);
        }
        else if (c.kind == WF_TOK_INT64)
        {
            values = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), 255u, raw, eng->i64_pool, 8);
        }
        else
        {
            values = _mm512_srai_epi64(_mm512_slli_epi64(_mm512_cvtepu32_epi64(raw), 32), 32);
        }
        const __m512i bits = _mm512_and_si512(values, _mm512_set1_epi64((long long)_bzhi_u64(~UINT64_C(0), c.width)));
        const uint32_t pos = c.bit;
        lo = _mm512_or_si512(lo, _mm512_sllv_epi64(bits, _mm512_set1_epi64(pos)));
        hi = _mm512_or_si512(hi, _mm512_sllv_epi64(bits, _mm512_set1_epi64(pos - 64u)));
        hi = _mm512_or_si512(hi, _mm512_srlv_epi64(bits, _mm512_set1_epi64(64u - pos)));
    }
    const bool ok = _mm512_cmpeq_epi64_mask(flags, imm) == 255u;
    if (ok)
    {
        const __m512i a = _mm512_permutex2var_epi64(lo, _mm512_setr_epi64(0, 8, 1, 9, 2, 10, 3, 11), hi);
        // Interleave the two words of each record, then drop the bytes beyond its size.
        const uint64_t take = _bzhi_u64(~UINT64_C(0), stride) * UINT64_C(0x0001000100010001);
        _mm512_mask_storeu_epi8(dst, _bzhi_u64(~UINT64_C(0), stride * (rows > 4u ? 4u : rows)), _mm512_maskz_compress_epi8(take, a));
        if (rows > 4u)
        {
            const __m512i b = _mm512_permutex2var_epi64(lo, _mm512_setr_epi64(4, 12, 5, 13, 6, 14, 7, 15), hi);
            _mm512_mask_storeu_epi8(dst + stride * 4u, _bzhi_u64(~UINT64_C(0), stride * (rows - 4u)), _mm512_maskz_compress_epi8(take, b));
        }
    }
    return ok;
}

// A uniform column is resolved once for the whole run. Its contribution is a constant even when
// the other terms of the same bitwise OR differ.
BUSTER_WF_PRESERVE_UNLIKELY
static bool wf_table_fold(const WfEngine* eng, const WfTableRow* row, const uint32_t* data,
                          uint32_t rows, uint64_t* lo, uint64_t* hi, WfTableColumn* varying, uint32_t* count)
{
    const uint32_t step = row->step;
    uint64_t changes = 0u;
    for (uint32_t t = 0u; t < step && t < 64u; t += 16u)
    {
        const __m512i first = _mm512_loadu_si512(data + t);
        __m512i delta = _mm512_setzero_si512();
        for (uint32_t r = 1u; r < rows; r += 1u)
        {
            const __m512i values = _mm512_loadu_si512(data + t + r * step);
            delta = _mm512_or_si512(delta, _mm512_xor_si512(first, values));
        }
        changes |= (uint64_t)_mm512_cmpneq_epi32_mask(delta, _mm512_setzero_si512()) << t;
    }
    uint32_t n = 0u;
    uint64_t flags = UINT64_MAX;
    unsigned __int128 base = 0u;
    for (uint32_t i = 0u; i < row->count; i += 1u)
    {
        const WfTableColumn c = row->columns[i];
        if (((changes >> c.token) & 1u) != 0u)
        {
            varying[n] = c;
            n += 1u;
        }
        else
        {
            const uint32_t d = data[c.token];
            uint64_t value;
            if (c.kind == WF_TOK_IDENT)
            {
                const WfBind b = eng->binds[d];
                flags &= b;
                value = (uint64_t)(int64_t)wf_val_disp(b);
            }
            else
            {
                value = c.kind == WF_TOK_INT64 ? eng->i64_pool[d] : (uint64_t)(int64_t)(int32_t)d;
            }
            base |= (unsigned __int128)_bzhi_u64(value, c.width) << c.bit;
        }
    }
    *count = n;
    *lo = (uint64_t)base;
    *hi = (uint64_t)(base >> 64);
    return wf_bind_is_imm(flags);
}

// Try a span of records belonging to one layout. Even a partial last vector is committed only
// after checking every live binding. Any differing designator or operation ends the span.
BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_table_repeat(WfEngine* eng, const WfTableRow* row, uint32_t first,
                                uint32_t stop_at, uint32_t base, uint32_t stride, uint32_t remaining)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const data = eng->tile->data;
    const uint32_t step = row->step;
    const __m512i vk = _mm512_loadu_si512(kinds + row->first);
    const uint64_t used = _bzhi_u64(~UINT64_C(0), step);
    // Values vary, but the identifier after each '.' selected a particular member.
    const uint64_t names = ((_mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_DOT)) & used) << 1) & used;
    // Bound lookahead even if the first group must go back to the reader. A whole table of
    // same-kind identifiers might need the full-width enum representation in every row.
    const uint32_t cap = remaining < 64u ? remaining : 64u;
    uint32_t total = 0u;
    uint32_t q = first;
    while (total < cap && q + step <= stop_at)
    {
        if (_mm512_mask_cmpneq_epi8_mask(used, vk, _mm512_loadu_si512(kinds + q)) != 0u ||
            (step > 64u && (kinds[q + step - 2u] != WF_TOK_RBRACE || kinds[q + step - 1u] != WF_TOK_COMMA)))
        {
            break;
        }
        uint32_t diff = 0u;
        for (uint64_t ids = names; ids != 0u; ids &= ids - 1u)
        {
            const uint32_t at = (uint32_t)__builtin_ctzll(ids);
            diff |= data[row->first + at] ^ data[q + at];
        }
        if (diff != 0u)
        {
            break;
        }
        total += 1u;
        q += step;
    }
    uint64_t initial_lo = 0u;
    uint64_t initial_hi = 0u;
    WfTableColumn varying[32];
    const WfTableColumn* columns = row->columns;
    uint32_t count = row->count;
    // Amortize the data pass over at least two vectors.
    if (total >= 16u)
    {
        if (!wf_table_fold(eng, row, data + first, total, &initial_lo, &initial_hi, varying, &count))
        {
            total = 0u;
        }
        columns = varying;
    }
    uint32_t n = 0u;
    while (n < total)
    {
        const uint32_t start = base + n * stride;
        const uint32_t rows = total - n >= 8u ? 8u : total - n;
        if (!wf_table_pack(eng, columns, count, data + first + n * step, step, eng->data_sec + start, stride, rows, initial_lo, initial_hi))
        {
            break;
        }
        if (row->notes != row->note_end)
        {
            for (uint32_t i = 0u; i < rows; i += 1u)
            {
                for (uint32_t k = row->notes; k < row->note_end; k += 1u)
                {
                    const WfInitNote note = eng->init_notes->at[k];
                    wf_init_note(eng, (int32_t)(start + i * stride + (uint32_t)note.base - row->base), note.sid, note.fi);
                }
            }
        }
        n += rows;
    }
    return n;
}

// Several shapes of the same element type may alternate, e.g. records that select a different
// member of a nested union. Keep these plans only for this invocation of the array reader.
typedef struct WfTableLayouts WfTableLayouts;
struct WfTableLayouts
{
    uint32_t count;
    WfTableRow saved[4];
};

BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_table_mixed(WfEngine* eng, WfTableLayouts* layouts, uint32_t* at, uint32_t stop_at,
                               uint32_t base, uint32_t stride, uint32_t remaining)
{
    const uint32_t count = layouts->count;
    const uint32_t valid = count < 4u ? count : 4u;
    const uint32_t room = (eng->data_cap - base) / stride;
    const uint32_t cap = remaining < room ? remaining : room;
    uint32_t n = 0u;
    uint32_t p = *at;
    uint32_t i = 0u;
    while (i < valid && n < cap && p < stop_at && eng->tile->kind[p] == WF_TOK_LBRACE)
    {
        const WfTableRow* const row = &layouts->saved[(count - 1u - i) & 3u];
        const uint32_t run = wf_table_repeat(eng, row, p, stop_at, base + n * stride, stride, cap - n);
        if (run != 0u)
        {
            n += run;
            p += run * row->step;
            i = 0u;
        }
        else
        {
            i += 1u;
        }
    }
    *at = p;
    return n;
}

// The field of a term is the number of fields that end before it. Each popcount covers
// the earlier groups of eight tokens. Multiplication adds the prefix within the group.
static inline __m512i wf_table_ranks(uint64_t ends)
{
    const __m512i earlier = _mm512_setr_epi64(0, 0xff, 0xffff, 0xffffff, 0xffffffff,
                                              0xffffffffff, 0xffffffffffff, 0xffffffffffffff);
    const __m512i base = _mm512_popcnt_epi64(_mm512_and_si512(_mm512_set1_epi64((long long)ends), earlier));
    const __m512i local = _mm512_slli_epi64(_mm512_maskz_set1_epi8(ends, 1), 8);
    return _mm512_mullo_epi64(_mm512_or_si512(base, local), _mm512_set1_epi8(1));
}

// Zip the selected token positions and kinds with the low bit and width of their destinations.
// In a chain of ORs every term picks the same field.
static inline bool wf_table_columns(WfTableRow* row, __m512i k, uint64_t values, uint64_t ends, const uint16_t* fields, uint32_t nf)
{
    bool valid = true;
    const __m512i order = _mm512_load_si512(wf_iota64);
    const __m512i pairs = _mm512_and_si512(_mm512_srli_epi16(order, 1), _mm512_set1_epi8(31));
    const __m512i pos = _mm512_maskz_compress_epi8(values, order);
    const __m512i kind = _mm512_maskz_compress_epi8(values, k);
    const __m512i source = _mm512_permutex2var_epi8(pos, _mm512_add_epi8(pairs, _mm512_set1_epi16(0x4000)), kind);
    __m512i target = _mm512_maskz_loadu_epi8(_bzhi_u64(~UINT64_C(0), nf * 2u), fields);
    if (values != ends)
    {
        // Each 16-bit field number f supplies the byte indices 2*f and 2*f+1.
        const __m512i index = _mm512_maskz_compress_epi8(values, wf_table_ranks(ends));
        const __m512i idx = _mm512_cvtepu8_epi16(_mm512_castsi512_si256(index));
        const __m512i twice = _mm512_or_si512(_mm512_slli_epi16(idx, 1), _mm512_slli_epi16(idx, 9));
        target = _mm512_permutexvar_epi8(_mm512_add_epi8(twice, _mm512_set1_epi16(0x0100)), target);
        // A wide | needs the usual arithmetic conversions before extension.
        const uint64_t widths = _mm512_cmpgt_epu8_mask(target, _mm512_set1_epi8(32));
        const uint64_t wide = _pext_u64(widths, UINT64_C(0xaaaaaaaaaaaaaaaa));
        valid = (wide & _pext_u64(values ^ ends, values)) == 0u;
    }
    // Pick bytes 0 and 1 from source, then 0 and 1 from target (64 and 65), and so on.
    const __m512i even = _mm512_and_si512(pairs, _mm512_set1_epi8(30));
    const __m512i pick = _mm512_add_epi8(even, _mm512_set1_epi32(0x41400100));
    _mm512_storeu_si512(row->columns, _mm512_permutex2var_epi8(source, pick, target));
    _mm512_storeu_si512(row->columns + 16u, _mm512_permutex2var_epi8(source, _mm512_add_epi8(pick, _mm512_set1_epi8(32)), target));
    row->count = (uint32_t)__builtin_popcountll(values);
    return valid;
}

// A flat array, or an array of short arrays of flat records. The field positions are
// already checked by the type walk. In two dimensions the ordinary reader has just
// accepted the first row. Require all its fields so an omission cannot shift a later value.
BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_table_array(WfEngine* eng, uint32_t base, uint32_t stride, const uint16_t* fields, uint32_t nf,
                               uint32_t p, uint32_t first_len, uint32_t stop_at, uint32_t remaining, uint32_t* next)
{
    const uint8_t* const kinds = eng->tile->kind + p;
    const __m512i k = _mm512_loadu_si512(kinds);
    const uint64_t rb = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_RBRACE));
    // With 32 terms the closing brace is at 64. Check both trailing tokens separately
    // when the first vector cannot hold them.
    const uint32_t close = first_len == 0u ? (uint32_t)_tzcnt_u64(rb) : first_len - 2u;
    const uint32_t step = close + 2u;
    const uint64_t used = _bzhi_u64(~UINT64_C(0), step);
    uint32_t n = 0u;
    if (close <= 64u && close >= 2u && p + 2u * step <= stop_at &&
        kinds[close] == WF_TOK_RBRACE && kinds[close + 1u] == WF_TOK_COMMA &&
        _mm512_mask_cmpneq_epi8_mask(used, k, _mm512_loadu_si512(kinds + step)) == 0u)
    {
        const uint64_t before = _bzhi_u64(~UINT64_C(0), close);
        const uint64_t atoms = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_INT)) |
                               _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_IDENT)) |
                               _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_INT64));
        const uint64_t values = atoms & before;
        const uint64_t commas = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_COMMA));
        const uint64_t ors = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_BITOR));
        const uint64_t ends = values & ~(ors >> 1);
        const uint32_t count = (uint32_t)__builtin_popcountll(ends);
        bool valid;
        if (first_len == 0u)
        {
            // Alternating terms and separators. A | continues the current field.
            valid = (close & 1u) == 0u && count <= nf &&
                    values == (before & UINT64_C(0xaaaaaaaaaaaaaaaa)) &&
                    ((commas | ors) & before) == (before & UINT64_C(0x5555555555555554));
        }
        else
        {
            const uint64_t braces = rb | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_LBRACE));
            valid = count == nf && (before & ~(atoms | ors | commas | braces)) == 0u;
        }
        if (valid && __builtin_popcountll(values) <= 32)
        {
            WfTableRow row;
            row.first = p;
            row.step = step;
            row.base = base;
            row.notes = 0u;
            row.note_end = 0u;
            if (wf_table_columns(&row, k, values, ends, fields, nf))
            {
                n = wf_table_repeat(eng, &row, p + first_len, stop_at, base, stride, remaining);
                *next = p + first_len + n * step;
            }
        }
    }
    return n;
}
