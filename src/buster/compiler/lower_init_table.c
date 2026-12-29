// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Static arrays of integer records (#6506). Included by compiler/lower.c.
//
// Read the layout once. Each column maps one token to the bits it supplies in a record. The
// order of the fields and their widths come from the C type, including bit-fields and padding.
// For flat records a pair of token masks maps up to 64 terms into 32 bytes. For a matrix
// each closing brace also ends a record, possibly with omitted fields. The ordinary initializer
// records the leaves and union choices of other nested records as it reads them.
//
// A plan borrows one row of this tile. Reuse it only within this array, on untouched storage,
// with the same token kinds, separators and designators. An unsupported row, including a reference
// that needs a relocation, goes back to the ordinary reader at its opening brace.

typedef struct WfTableColumn WfTableColumn;
struct WfTableColumn
{
    uint8_t token;
    uint8_t kind; // WF_TOK_MINUS denotes a negated WF_TOK_INT at 'token'.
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
    WfTableColumn columns[64];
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

// Pack up to eight records in parallel. Inactive lanes read the first record. A bad binding rejects
// the group before any store. Variable shifts by 64 or more give zero. Each field contributes to
// its starting word and, when it straddles a boundary, to the following word.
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
    __m512i third = _mm512_setzero_si512();
    __m512i fourth = _mm512_setzero_si512();
    if (stride <= 16u && rows <= 4u && n >= 4u)
    {
        // Fill idle lanes with other columns. For three rows, for example, lanes 0..3
        // supply one column and 4..7 the next. The two unused lanes copy row zero.
        const uint32_t shift = rows >= 3u ? 2u : rows - 1u;
        const uint32_t group = 8u >> shift;
        const __m256i r = _mm256_and_si256(lanes, _mm256_set1_epi32((1 << shift) - 1));
        const __m256i ro = _mm256_and_si256(_mm256_mullo_epi32(_mm256_set1_epi32((int)step), r),
                                            _mm256_cmpgt_epi32(_mm256_set1_epi32((int)rows), r));
        const __m256i pick = _mm256_srlv_epi32(lanes, _mm256_set1_epi32((int)shift));
        const __m256i byte = _mm256_set1_epi32(255);
        const __m512i mid = _mm512_set1_epi64(64);
        for (uint32_t j = 0u; j < n; j += group)
        {
            const __mmask16 m = (__mmask16)_bzhi_u32(255u, n - j);
            const __m256i src = _mm512_castsi512_si256(_mm512_maskz_loadu_epi32(m, columns + j));
            const __m256i terms = _mm256_permutevar8x32_epi32(src, pick);
            const __m256i token = _mm256_and_si256(terms, byte);
            const __m256i kind = _mm256_and_si256(_mm256_srli_epi32(terms, 8), byte);
            const __m256i raw = _mm256_i32gather_epi32((const int*)data, _mm256_add_epi32(ro, token), 4);
            const __m512i pos = _mm512_cvtepu32_epi64(_mm256_and_si256(_mm256_srli_epi32(terms, 16), byte));
            const __m512i width = _mm512_cvtepu32_epi64(_mm256_srli_epi32(terms, 24));
            const __m256i names = _mm256_cmpeq_epi32(kind, _mm256_set1_epi32(WF_TOK_IDENT));
            const __m256i wide = _mm256_cmpeq_epi32(kind, _mm256_set1_epi32(WF_TOK_INT64));
            const __mmask8 id = (__mmask8)_mm256_movemask_ps(_mm256_castsi256_ps(names));
            const __mmask8 pool = (__mmask8)_mm256_movemask_ps(_mm256_castsi256_ps(wide));
            const __m512i b = _mm512_mask_i32gather_epi64(imm, id, raw, eng->binds, 8);
            flags = _mm512_and_si512(flags, b);
            const __m512i i32 = _mm512_slli_epi64(_mm512_cvtepu32_epi64(raw), 32);
            const __m512i v = _mm512_srai_epi64(_mm512_mask_blend_epi64(id, i32, b), 32);
            const __m512i sign = _mm512_mask_i32gather_epi64(v, pool, raw, eng->i64_pool, 8);
            const __m256i minus = _mm256_cmpeq_epi32(kind, _mm256_set1_epi32(WF_TOK_MINUS));
            const __mmask8 negate = (__mmask8)_mm256_movemask_ps(_mm256_castsi256_ps(minus));
            const __m512i values = _mm512_mask_blend_epi64(negate, sign, _mm512_sub_epi64(_mm512_setzero_si512(), sign));
            const __m512i bits = _mm512_andnot_si512(_mm512_sllv_epi64(_mm512_set1_epi64(-1), width), values);
            lo = _mm512_or_si512(lo, _mm512_sllv_epi64(bits, pos));
            hi = _mm512_or_si512(hi, _mm512_sllv_epi64(bits, _mm512_sub_epi64(pos, mid)));
            hi = _mm512_or_si512(hi, _mm512_srlv_epi64(bits, _mm512_sub_epi64(mid, pos)));
        }
        // Combine columns belonging to the same row, leaving the rows in the low lanes.
        for (uint32_t s = 4u; s >= (1u << shift); s >>= 1)
        {
            const __m512i index = _mm512_xor_si512(_mm512_setr_epi64(0, 1, 2, 3, 4, 5, 6, 7), _mm512_set1_epi64(s));
            lo = _mm512_or_si512(lo, _mm512_permutex2var_epi64(lo, index, lo));
            hi = _mm512_or_si512(hi, _mm512_permutex2var_epi64(hi, index, hi));
        }
    }
    else
    {
        // One column across all active records. Only the data varies between lanes.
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
                if (c.kind == WF_TOK_MINUS)
                {
                    values = _mm512_sub_epi64(_mm512_setzero_si512(), values);
                }
            }
            const __m512i bits = _mm512_and_si512(values, _mm512_set1_epi64((long long)_bzhi_u64(~UINT64_C(0), c.width)));
            const uint32_t pos = c.bit;
            lo = _mm512_or_si512(lo, _mm512_sllv_epi64(bits, _mm512_set1_epi64(pos)));
            hi = _mm512_or_si512(hi, _mm512_sllv_epi64(bits, _mm512_set1_epi64(pos - 64u)));
            hi = _mm512_or_si512(hi, _mm512_srlv_epi64(bits, _mm512_set1_epi64(64u - pos)));
            if (stride > 16u)
            {
                third = _mm512_or_si512(third, _mm512_sllv_epi64(bits, _mm512_set1_epi64(pos - 128u)));
                third = _mm512_or_si512(third, _mm512_srlv_epi64(bits, _mm512_set1_epi64(128u - pos)));
                fourth = _mm512_or_si512(fourth, _mm512_sllv_epi64(bits, _mm512_set1_epi64(pos - 192u)));
                fourth = _mm512_or_si512(fourth, _mm512_srlv_epi64(bits, _mm512_set1_epi64(192u - pos)));
            }
        }
    }
    const bool ok = _mm512_cmpeq_epi64_mask(flags, imm) == 255u;
    if (ok && stride > 16u)
    {
        // Zip two records at a time, then compress away the bytes beyond each stride.
        const uint64_t take = _bzhi_u64(UINT64_MAX, stride) * UINT64_C(0x100000001);
        const __m512i pair = _mm512_setr_epi64(0, 8, 1, 9, 0, 8, 1, 9);
        const __m512i idx = _mm512_setr_epi64(0, 1, 8, 9, 2, 3, 10, 11);
        for (uint32_t j = 0u; j < rows; j += 2u)
        {
            const __m512i pick = _mm512_add_epi64(pair, _mm512_set1_epi64(j));
            const __m512i a = _mm512_permutex2var_epi64(lo, pick, hi);
            const __m512i b = _mm512_permutex2var_epi64(third, pick, fourth);
            const __m512i v = _mm512_permutex2var_epi64(a, idx, b);
            const uint32_t live = (rows - j >= 2u ? 2u : 1u) * stride;
            _mm512_mask_storeu_epi8(dst + j * stride, _bzhi_u64(UINT64_MAX, live), _mm512_maskz_compress_epi8(take, v));
        }
    }
    else if (ok)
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
            value = c.kind == WF_TOK_MINUS ? 0u - value : value;
            base |= (unsigned __int128)_bzhi_u64(value, c.width) << c.bit;
        }
    }
    *count = n;
    *lo = (uint64_t)base;
    *hi = (uint64_t)(base >> 64);
    return wf_bind_is_imm(flags);
}

// A flat row has no designators. Compare the stream with itself one row earlier,
// including the separators. The first different token ends the run. The two
// loads may reach into the tile padding, so clip the distance to the live span.
static inline uint32_t wf_table_span(const uint8_t* kinds, uint32_t room, uint32_t step, uint32_t remaining)
{
    const uint32_t cap = remaining < 64u ? remaining : 64u;
    const uint32_t bytes = room < cap * step ? room : cap * step;
    uint32_t pos = step;
    while (pos < bytes)
    {
        const __m512i a = _mm512_loadu_si512(kinds + pos - step);
        const __m512i b = _mm512_loadu_si512(kinds + pos);
        const uint64_t diff = _mm512_cmpneq_epi8_mask(a, b);
        if (diff != 0u)
        {
            pos += (uint32_t)__builtin_ctzll(diff);
            break;
        }
        pos += 64u;
    }
    uint32_t n = (pos < bytes ? pos : bytes) / step;
    // The last record can have the array's closing brace in place of its comma.
    if (pos < bytes && pos + 1u == (n + 1u) * step && kinds[pos] == WF_TOK_RBRACE)
    {
        n += 1u;
    }
    return n;
}

// Replayed layouts fit in one mask. Each '.' names a particular member even
// when the token kinds match. Only the data in the value columns may vary.
static inline uint32_t wf_table_match(const WfTile* tile, const WfTableRow* row, uint32_t p, uint32_t stop_at, uint32_t remaining)
{
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const data = tile->data;
    const uint32_t step = row->step;
    const __m512i ref = _mm512_loadu_si512(kinds + row->first);
    const uint64_t used = _bzhi_u64(UINT64_MAX, step);
    const uint64_t names = (_mm512_cmpeq_epi8_mask(ref, _mm512_set1_epi8(WF_TOK_DOT)) << 1) & used;
    const uint32_t cap = remaining < 64u ? remaining : 64u;
    uint32_t n = 0u;
    while (n < cap && p + step <= stop_at)
    {
        if (_mm512_mask_cmpneq_epi8_mask(used, ref, _mm512_loadu_si512(kinds + p)) != 0u)
        {
            break;
        }
        uint32_t diff = 0u;
        for (uint64_t ids = names; ids != 0u; ids &= ids - 1u)
        {
            const uint32_t at = (uint32_t)__builtin_ctzll(ids);
            diff |= data[row->first + at] ^ data[p + at];
        }
        if (diff != 0u)
        {
            break;
        }
        n += 1u;
        p += step;
    }
    return n;
}

// Limit lookahead to 64 rows even if every group needs a full-width enum binding.
// Each group is committed only after checking every live binding.
BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_table_repeat(WfEngine* eng, const WfTableRow* row, uint32_t first, uint32_t total, uint8_t* dst, uint32_t stride)
{
    const uint32_t* const data = eng->tile->data + first;
    const uint32_t step = row->step;
    uint64_t initial_lo = 0u;
    uint64_t initial_hi = 0u;
    WfTableColumn varying[32];
    const WfTableColumn* columns = row->columns;
    uint32_t count = row->count;
    // Amortize the data pass over two or more vectors. Fold only terms in the
    // first token mask, with destinations that fit the two-word constant.
    if (total >= 16u && stride <= 16u && row->count <= 32u && row->columns[row->count - 1u].token < 64u)
    {
        if (!wf_table_fold(eng, row, data, total, &initial_lo, &initial_hi, varying, &count))
        {
            total = 0u;
        }
        columns = varying;
    }
    uint32_t n = 0u;
    while (n < total)
    {
        uint8_t* const target = dst + n * stride;
        const uint32_t rows = total - n >= 8u ? 8u : total - n;
        if (!wf_table_pack(eng, columns, count, data + n * step, step, target, stride, rows, initial_lo, initial_hi))
        {
            break;
        }
        if (row->notes != row->note_end)
        {
            const uint32_t start = (uint32_t)(target - eng->data_sec);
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
        const uint32_t total = wf_table_match(eng->tile, row, p, stop_at, cap - n);
        const uint32_t run = total != 0u ? wf_table_repeat(eng, row, p, total, eng->data_sec + base + n * stride, stride) : 0u;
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
BUSTER_WF_PRESERVE_UNLIKELY
static bool wf_table_columns(WfTableRow* row, __m512i k, uint32_t start, uint64_t values, uint64_t ends,
                             const uint16_t* fields, uint32_t nf)
{
    bool valid = true;
    const __m512i order = _mm512_load_si512(wf_iota64);
    const __m512i pairs = _mm512_and_si512(_mm512_srli_epi16(order, 1), _mm512_set1_epi8(31));
    const __m512i pos = _mm512_maskz_compress_epi8(values, _mm512_add_epi8(order, _mm512_set1_epi8((char)start)));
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
    WfTableColumn* const dst = row->columns + row->count;
    _mm512_storeu_si512(dst, _mm512_permutex2var_epi8(source, pick, target));
    _mm512_storeu_si512(dst + 16u, _mm512_permutex2var_epi8(source, _mm512_add_epi8(pick, _mm512_set1_epi8(32)), target));
    row->count += (uint32_t)__builtin_popcountll(values);
    return valid;
}

// Closing braces identify which fields were omitted. Compress only the initialized
// destinations so that a short record cannot shift the next record into its holes.
BUSTER_WF_PRESERVE_UNLIKELY
static bool wf_table_omitted(const uint16_t* fields, uint16_t* packed, uint32_t nf, uint32_t last, uint32_t actual)
{
    const uint32_t each = (uint32_t)__builtin_ctz(last) + 1u;
    uint32_t at = 0u;
    uint32_t prev = 0u;
    uint32_t mask = 0u;
    bool ok = true;
    for (uint32_t bits = actual; bits != 0u; bits &= bits - 1u)
    {
        const uint32_t end = (uint32_t)__builtin_ctz(bits) + 1u;
        if (at >= nf || end - prev > each)
        {
            ok = false;
            break;
        }
        mask |= _bzhi_u32(UINT32_MAX, end - prev) << at;
        prev = end;
        at += each;
    }
    const __m512i data = _mm512_maskz_loadu_epi8(_bzhi_u64(UINT64_MAX, 2u * nf), fields);
    const uint64_t take = _pdep_u64(mask, UINT64_C(0x5555555555555555)) * 3u;
    _mm512_storeu_si512(packed, _mm512_maskz_compress_epi8(take, data));
    return ok;
}

// 'last_fields' is zero for a flat row. In a row of records its bits mark the
// last field of each record. Missing fields or braces must not shift later values.
BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_table_array(WfEngine* eng, uint8_t* dst, uint32_t stride, const uint16_t* fields, uint32_t nf,
                               uint32_t p, uint32_t last_fields, uint32_t stop_at, uint32_t remaining, uint32_t* next, WfTableRow* row)
{
    row->first = p;
    row->base = 0u;
    row->notes = 0u;
    row->note_end = 0u;
    row->count = 0u;
    uint32_t n = 0u;
    uint32_t start = 0u;
    uint32_t field = 0u;
    for (uint32_t block = 0u; block < 2u; block += 1u)
    {
        const uint8_t* const kinds = eng->tile->kind + p + start;
        const __m512i k = _mm512_loadu_si512(kinds);
        const uint64_t rb = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_RBRACE));
        const uint64_t commas = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_COMMA));
        // A matrix ends in two closing braces with an optional comma between.
        const uint64_t closing = last_fields == 0u ? rb : rb & ((rb << 1) | ((rb << 2) & (commas << 1)));
        uint32_t close = (uint32_t)_tzcnt_u64(closing);
        if (p + start + close + 2u > stop_at)
        {
            break;
        }
        // Split a long row at a field boundary. No single term straddles the two masks.
        const bool last = kinds[close] == WF_TOK_RBRACE;
        if (!last)
        {
            if (last_fields != 0u || block != 0u)
            {
                break;
            }
            close = 63u - (uint32_t)__builtin_clzll(commas | UINT64_C(1));
        }
        if (close < 2u || (last && kinds[close + 1u] != WF_TOK_COMMA && kinds[close + 1u] != WF_TOK_RBRACE))
        {
            break;
        }
        const uint64_t before = _bzhi_u64(~UINT64_C(0), close);
        const uint64_t atoms = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_INT)) |
                               _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_IDENT)) |
                               _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_INT64)) |
                               _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_CHAR));
        const uint64_t values = atoms & before;
        const uint64_t ors = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_BITOR)) & before;
        const uint64_t ends = values & ~(ors >> 1);
        const uint32_t count = (uint32_t)__builtin_popcountll(ends);
        const uint64_t minus = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_MINUS)) & before;
        const uint64_t top = before ^ (before >> 1);
        uint64_t skip = minus | (last ? commas & top : 0u);
        const uint16_t* dest = fields + field;
        uint16_t packed[32];
        if (last_fields != 0u)
        {
            // The first record starts at 1. Each following record must start two
            // tokens after the previous '}', with a comma in between. The last
            // term of each record must actually end a field, even before ', }'.
            const uint64_t left = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_LBRACE)) & before & ~UINT64_C(1);
            const uint64_t right = rb & before;
            const uint64_t trailing = (right >> 1) & commas;
            const uint64_t final = ((right >> 1) & ~commas) | (trailing >> 1);
            if ((right & (top | ((commas & top) >> 1))) == 0u || left != (2u | ((right << 2) & before)) ||
                ((right << 1) & before & ~commas) != 0u || (final & ~ends) != 0u)
            {
                break;
            }
            const uint32_t actual = (uint32_t)_pext_u64(final, ends);
            if (actual != last_fields)
            {
                if (!wf_table_omitted(fields, packed, nf, last_fields, actual))
                {
                    break;
                }
                dest = packed;
            }
            skip |= left | right | trailing;
        }
        // Removing the validated braces, trailing commas and unary signs must
        // leave alternating terms and separators. Only signed int literals may
        // carry a minus here. Pooled literals need their original type for '-'.
        const uint64_t keep = before & ~skip;
        const uint32_t terms = (uint32_t)__builtin_popcountll(values);
        const uint64_t used = _bzhi_u64(UINT64_MAX, 2u * terms);
        const uint64_t small = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_INT));
        const bool valid = (minus & top) == 0u && field + count <= nf && terms > 0u && terms <= 32u &&
                           __builtin_popcountll(keep) == (int)(2u * terms) && ((minus << 1) & ~small) == 0u &&
                           _pext_u64(values, keep) == (used & UINT64_C(0xaaaaaaaaaaaaaaaa)) &&
                           _pext_u64((commas | ors) & ~UINT64_C(1), keep) == (used & UINT64_C(0x5555555555555554));
        const __m512i tags = _mm512_mask_mov_epi8(k, minus << 1, _mm512_set1_epi8(WF_TOK_MINUS));
        if (!valid || !wf_table_columns(row, tags, start, values, ends, dest, count))
        {
            break;
        }
        if (last)
        {
            const bool more = kinds[close + 1u] == WF_TOK_COMMA;
            row->step = start + close + 2u;
            const uint32_t total = more ? wf_table_span(eng->tile->kind + p, stop_at - p, row->step, remaining) : 1u;
            n = wf_table_repeat(eng, row, p, total, dst, stride);
            const uint32_t end = p + n * row->step;
            *next = end - (uint32_t)(n != 0u && eng->tile->kind[end - 1u] == WF_TOK_RBRACE);
            break;
        }
        field += count;
        start += close;
    }
    return n;
}

// A row may exceed four words. Use the same planner on spans of its inner
// records, leaving the outer object untouched until the closing brace.
BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_table_inner(WfEngine* eng, uint32_t off, uint32_t size, uint32_t inner, const uint16_t* fields,
                                 uint32_t nf, uint32_t p, uint32_t stop_at)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint8_t buf[128];
    WfTableRow row;
    uint32_t q = p + 1u;
    uint32_t i = 0u;
    while (i < inner && q < stop_at && kinds[q] == WF_TOK_LBRACE)
    {
        const uint32_t n = wf_table_array(eng, buf + i * size, size, fields, nf, q, 0u, stop_at, inner - i, &q, &row);
        if (n == 0u)
        {
            break;
        }
        i += n;
    }
    if (q + 1u < stop_at && kinds[q] == WF_TOK_RBRACE &&
        (kinds[q + 1u] == WF_TOK_RBRACE || kinds[q + 1u] == WF_TOK_COMMA))
    {
        memset(buf + i * size, 0, (inner - i) * size);
        memcpy(eng->data_sec + off, buf, inner * size);
        p = q + 1u + (uint32_t)(kinds[q + 1u] == WF_TOK_COMMA);
    }
    return p;
}

BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_init_record_array(
    WfEngine* eng, WfInitFrame* fr, uint32_t data_off, bool root_unbounded, uint32_t* written_io,
    uint32_t p, uint32_t stop_at, uint32_t sid, uint32_t inner)
{
    wf_ensure_struct_parsed(eng, sid);
    WfStructInfo* const si = &eng->structs[sid];
    const uint32_t stride = fr->stride;
    const uint32_t size = si->size;
    const uint32_t base = (uint32_t)fr->base_off;
    const uint32_t start = base + fr->idx * stride;
    const uint8_t* const kinds = eng->tile->kind;
    // In a matrix 'size' is the record size and 'stride' is the size of all inner records.
    uint16_t fields[48];
    uint32_t nf = 0u;
    uint32_t end = 0u;
    bool ok = !si->is_vector && si->first_field != 0u && size != 0u && size <= (inner > 1u ? 8u : 32u) &&
              stride == size * inner;
    for (uint32_t fi = si->first_field; ok && fi != 0u; fi = eng->struct_fields[fi].next_field)
    {
        const WfStructField f = eng->struct_fields[fi];
        const uint32_t ty = f.field_type;
        // A bit-field width can set the raw I128 bit. Ask about the type before
        // excluding it, then use its actual offset in the packed record.
        const uint32_t bit = f.byte_off * 8u + (wf_ty_is_bitfield(ty) ? wf_ty_bf_off(ty) : 0u);
        const uint32_t width = wf_ty_is_bitfield(ty) ? wf_ty_bf_width(ty) : 8u << (ty & 3u);
        ok = nf < 48u && (ty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK |
                                BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID)) == 0u &&
             !wf_ty_is_i128(ty) && !wf_ty_is_bool(ty) && width != 0u && bit >= end && bit + width <= size * 8u;
        if (ok)
        {
            fields[nf++] = (uint16_t)((width << 8) | bit);
            end = bit + width;
        }
    }
    if (!ok)
    {
        // A size limit on a matrix must not rule out the same type in a flat array.
        if (inner == 1u && si->complete != 0u)
        {
            if (sid <= eng->pre_hwm_struct)
            {
                wf_pre_undo_struct_cold(eng, sid);
            }
            si->complete |= 4u;
        }
    }
    else if (base < eng->data_cap && (eng->data_reloc_count == 0u || start > eng->data_reloc_max_off))
    {
        const uint32_t room = (eng->data_cap - base) / stride;
        const uint32_t cap = fr->count != 0u && fr->count < room ? fr->count : room;
        const uint32_t first = fr->idx;
        const uint32_t nfields = nf * inner;
        uint32_t last_fields = 0u;
        if (inner > 1u && stride <= 32u && nfields <= 32u)
        {
            // The quotient has a set bit at the start of each group of nf fields.
            last_fields = (_bzhi_u32(UINT32_MAX, nfields) / _bzhi_u32(UINT32_MAX, nf)) << (nf - 1u);
            for (uint32_t f = nf; f < nfields; f += 1u)
            {
                fields[f] = (uint16_t)(fields[f - nf] + size * 8u);
            }
        }
        WfTableLayouts layouts;
        layouts.count = 0u;
        while (p < stop_at && fr->idx < cap && kinds[p] == WF_TOK_LBRACE)
        {
            const uint32_t off = base + fr->idx * stride;
            uint32_t n = 0u;
            if (inner == 1u || last_fields != 0u)
            {
                if (layouts.count != 0u)
                {
                    n = wf_table_mixed(eng, &layouts, &p, stop_at, off, stride, cap - fr->idx);
                }
                if (n == 0u)
                {
                    WfTableRow* const row = &layouts.saved[layouts.count & 3u];
                    n = wf_table_array(eng, eng->data_sec + off, stride, fields, nfields, p, last_fields, stop_at, cap - fr->idx, &p, row);
                    // Long rows can span two masks. Only cache rows that wf_table_match
                    // can check in full, and drop the overwritten slot on failure.
                    layouts.count = n != 0u && row->step <= 64u ? layouts.count + 1u : 0u;
                }
            }
            if (n == 0u && inner > 1u)
            {
                const uint32_t next = wf_table_inner(eng, off, size, inner, fields, nf, p, stop_at);
                n = (uint32_t)(next != p);
                p = next;
            }
            if (n == 0u)
            {
                break;
            }
            fr->idx += n;
        }
        if (fr->idx != first)
        {
            const uint32_t written = *written_io;
            if (root_unbounded && start - data_off > written)
            {
                memset(eng->data_sec + data_off + written, 0, start - data_off - written);
            }
            const uint32_t used = base - data_off + fr->idx * stride;
            *written_io = used > written ? used : written;
        }
    }
    return p;
}
