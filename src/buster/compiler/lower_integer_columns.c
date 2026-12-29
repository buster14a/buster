// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Integer columns in enumerations and arrays (#6506). Included by compiler/lower.c.

static inline bool wf_column_binary(uint8_t code, __mmask16 live, __m512i a, __m512i* right)
{
    const __m512i zero = _mm512_setzero_si512();
    const __m512i high = _mm512_set1_epi32(INT32_MAX);
    __m512i v = *right;
    bool ok = true;
    switch (code)
    {
    // Addition and subtraction of two nonnegative ints cannot wrap past
    // the entire unsigned range. A set sign bit rejects either overflow
    // or a negative result. Multiplication and left shift need a bound.
    case WF_TOK_PLUS: v = _mm512_add_epi32(a, v); break;
    case WF_TOK_MINUS: v = _mm512_sub_epi32(a, v); break;
    case WF_TOK_STAR:
        ok = (uint64_t)_mm512_reduce_max_epu32(a) * _mm512_reduce_max_epu32(v) <= INT32_MAX;
        v = _mm512_mullo_epi32(a, v);
        break;
    // Division and remainder by one power of two across all active lanes.
    case WF_TOK_SLASH:
    case WF_TOK_PERCENT:
    {
        const uint32_t d = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(v));
        ok = d != 0u && (d & (d - 1u)) == 0u && _mm512_mask_cmpneq_epi32_mask(live, v, _mm512_set1_epi32((int)d)) == 0u;
        v = code == WF_TOK_SLASH ? _mm512_srlv_epi32(a, _mm512_set1_epi32((int)_tzcnt_u32(d))) :
                                   _mm512_and_si512(a, _mm512_set1_epi32((int)(d - 1u)));
        break;
    }
    case WF_TOK_SHL:
        ok = _mm512_cmpgt_epu32_mask(v, _mm512_set1_epi32(31)) == 0u &&
             _mm512_cmpgt_epu32_mask(a, _mm512_srlv_epi32(high, v)) == 0u;
        v = _mm512_sllv_epi32(a, v);
        break;
    case WF_TOK_SHR:
        ok = _mm512_cmpgt_epu32_mask(v, _mm512_set1_epi32(31)) == 0u;
        v = _mm512_srlv_epi32(a, v);
        break;
    case WF_TOK_BITOR: v = _mm512_or_si512(a, v); break;
    case WF_TOK_BITXOR: v = _mm512_xor_si512(a, v); break;
    case WF_TOK_AMP: v = _mm512_and_si512(a, v); break;
    case WF_TOK_EQ: v = _mm512_mask_set1_epi32(zero, _mm512_cmpeq_epi32_mask(a, v), 1); break;
    case WF_TOK_NE: v = _mm512_mask_set1_epi32(zero, _mm512_cmpneq_epi32_mask(a, v), 1); break;
    case WF_TOK_GT: v = _mm512_mask_set1_epi32(zero, _mm512_cmpgt_epu32_mask(a, v), 1); break;
    case WF_TOK_LT: v = _mm512_mask_set1_epi32(zero, _mm512_cmpgt_epu32_mask(v, a), 1); break;
    case WF_TOK_GE: v = _mm512_mask_set1_epi32(zero, (__mmask16)~_mm512_cmpgt_epu32_mask(v, a), 1); break;
    case WF_TOK_LE: v = _mm512_mask_set1_epi32(zero, (__mmask16)~_mm512_cmpgt_epu32_mask(a, v), 1); break;
    default: ok = false; break;
    }
    *right = v;
    return ok && _mm512_movepi32_mask(v) == 0u;
}

// The lane for each expression reads the same token position in another
// row of the table or term of the sum. The caller checked every token kind.
// Only nonnegative int literals and enumerators of type int are operands.
// Check each result before applying the next operator. Staying in [0, INT_MAX]
// makes casts to int, long and their unsigned counterparts value preserving,
// and gives the same result for the signed and unsigned arithmetic here.
// Anything else, including a logical operator, goes to the ordinary evaluator.
BUSTER_WF_PRESERVE_UNLIKELY
static bool wf_integer_column(const WfEngine* eng, uint32_t start, uint32_t width, uint32_t step,
                              uint32_t lanes, __m512i* result)
{
    const uint8_t* const k = eng->tile->kind + start;
    const uint32_t* const data = eng->tile->data + start;
    const __m512i seq = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    const __m512i offsets = _mm512_mullo_epi32(_mm512_set1_epi32((int)step), seq);
    const __mmask16 live = (__mmask16)((1u << lanes) - 1u);
    const __m512i zero = _mm512_setzero_si512();
    __m512i left[8];
    uint32_t op[8];
    uint32_t sp = 0u;
    uint32_t depth = 0u;
    __m512i v = zero;
    bool need_value = true;
    bool ok = eng->const_waiting == 0u && !eng->failed;
    for (uint32_t i = 0u; ok && i <= width; i += 1u)
    {
        const uint8_t kind = i < width ? k[i] : WF_TOK_EOF;
        if (need_value && kind == WF_TOK_LPAREN)
        {
            // A cast needs both its closing parenthesis and an operand.
            const uint8_t t = k[i + 1u];
            const bool sign = t == WF_TOK_KW_SIGNED || t == WF_TOK_KW_UNSIGNED;
            const bool rank = t == WF_TOK_KW_INT || t == WF_TOK_KW_LONG;
            const uint32_t skip = sign && (k[i + 2u] == WF_TOK_KW_INT || k[i + 2u] == WF_TOK_KW_LONG) ? 3u : 2u;
            if ((sign || rank) && i + skip + 1u < width && k[i + skip] == WF_TOK_RPAREN)
            {
                i += skip;
            }
            else
            {
                depth += 1u;
            }
        }
        else if (need_value && (kind == WF_TOK_IDENT || kind == WF_TOK_INT))
        {
            v = _mm512_mask_i32gather_epi32(zero, live, offsets, data + i, 4);
            if (kind == WF_TOK_IDENT)
            {
                const WfBind tag = wf_enum_int_bind(0);
                const __m512i tags = _mm512_mask_i32gather_epi32(zero, live, v, eng->binds, 8);
                ok = _mm512_cmpeq_epi32_mask(tags, _mm512_set1_epi32((int)tag)) == live;
                v = _mm512_mask_i32gather_epi32(zero, live, v, (const uint8_t*)eng->binds + 4u, 8);
            }
            ok = ok && _mm512_movepi32_mask(v) == 0u;
            need_value = false;
        }
        else if (!need_value && depth != 0u && kind == WF_TOK_RPAREN)
        {
            depth -= 1u;
        }
        else if (!need_value && (i == width || (kind >= WF_TOK_BITOR && kind <= WF_TOK_PERCENT)))
        {
            // Match wf_eval_const_expr_named_cold's precedence and grouping.
            const uint32_t push = i == width ? 0u : (depth << 20) | wf_op_lut32[kind];
            const uint32_t threshold = push & UINT32_C(0xffff8000);
            while (ok && sp != 0u && op[sp - 1u] > threshold)
            {
                sp -= 1u;
                const uint8_t code = (uint8_t)((op[sp] >> 9) & 63u);
                ok = wf_column_binary(code, live, left[sp], &v);
            }
            if (push != 0u && sp < 8u)
            {
                left[sp] = v;
                op[sp++] = push;
                need_value = true;
            }
            else if (i != width)
            {
                ok = false;
            }
        }
        else
        {
            ok = false;
        }
    }
    *result = _mm512_maskz_mov_epi32(live, v);
    return ok && !need_value && depth == 0u && sp == 0u;
}

// For a sum of parenthesized terms, consume only the whole initializer,
// including its final parenthesis. Every term must have exactly the first
// one's grammar. The integer result of the sum is all the enumerator needs.
BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_enum_sum(const WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* value)
{
    const WfTile* const t = eng->tile;
    const uint8_t* const k = t->kind;
    const uint32_t s = p + 1u;
    const uint32_t cap = limit - s > 63u ? s + 63u : limit;
    const uint32_t q = wf_find_rparen_depth(t->rparen_mask, t->paren_depth, s + 1u, cap, t->paren_depth[s]);
    const uint32_t width = q + 1u - s;
    const uint32_t step = width + 1u;
    uint32_t next = 0u;
    if (q < cap && s + step * 8u < limit && k[q + 1u] == WF_TOK_PLUS)
    {
        const __m512i first = _mm512_loadu_si512(k + s);
        const uint64_t use = _bzhi_u64(~UINT64_C(0), width);
        uint32_t a = s;
        uint32_t total = 0u;
        bool ok = true;
        while (ok)
        {
            uint32_t n = 0u;
            uint32_t r = a;
            while (n < 16u && r + step <= limit && _mm512_mask_cmpneq_epi8_mask(use, first, _mm512_loadu_si512(k + r)) == 0u)
            {
                n += 1u;
                r += step;
                if (k[r - 1u] != WF_TOK_PLUS)
                {
                    break;
                }
            }
            __m512i v;
            ok = n != 0u && (a != s || n >= 8u) && wf_integer_column(eng, a, width, step, n, &v) &&
                 _mm512_reduce_max_epu32(v) <= (INT32_MAX - total) / n;
            if (ok)
            {
                total += (uint32_t)_mm512_reduce_add_epi32(v);
                if (k[r - 1u] != WF_TOK_PLUS)
                {
                    if (k[r - 1u] == WF_TOK_RPAREN && r < limit && (k[r] == WF_TOK_COMMA || k[r] == WF_TOK_RBRACE))
                    {
                        next = r;
                        *value = total;
                    }
                    break;
                }
                a = r;
            }
        }
    }
    return next;
}

// For a column of parenthesized expressions the first comma supplies the
// element width in tokens. Check the whole token sequence, terminal comma
// included, and commit only to fresh storage.
BUSTER_WF_PRESERVE_UNLIKELY
static uint32_t wf_table_int_column(WfEngine* eng, WfInitFrame* fr, uint32_t data_off, bool root_unbounded,
                                    uint32_t* written, uint32_t p, uint32_t stop, uint32_t room)
{
    const uint8_t* const k = eng->tile->kind;
    const __m512i first = _mm512_loadu_si512(k + p);
    const uint32_t width = (uint32_t)_tzcnt_u64(_mm512_cmpeq_epi8_mask(first, _mm512_set1_epi8(WF_TOK_COMMA)));
    const uint32_t step = width + 1u;
    const uint32_t stride = fr->stride;
    const uint32_t base = (uint32_t)fr->base_off;
    const uint32_t from = base + fr->idx * stride;
    const bool fresh = (eng->data_reloc_count == 0u || from > eng->data_reloc_max_off) && from - data_off >= *written;
    uint32_t next = p;
    const bool plain = (fr->elem_ty & ~(BUSTER_WF_TY_SIZE_MASK | BUSTER_WF_TY_UNSIGNED)) == 0u;
    if (fresh && plain && stride == (1u << wf_ty_size_log2(fr->elem_ty)) && step <= 64u && 8u * step <= stop - p)
    {
        const uint64_t used = _bzhi_u64(~UINT64_C(0), step);
        while (fr->idx < room)
        {
            uint32_t n = 0u;
            uint32_t end = next;
            while (n < 16u && n < room - fr->idx && step <= stop - end &&
                   _mm512_mask_cmpneq_epi8_mask(used, first, _mm512_loadu_si512(k + end)) == 0u)
            {
                n += 1u;
                end += step;
            }
            __m512i v;
            if (n < 8u || !wf_integer_column(eng, next, width, step, n, &v))
            {
                break;
            }
            if (root_unbounded && next == p && from - data_off > *written)
            {
                memset(eng->data_sec + data_off + *written, 0, from - data_off - *written);
            }
            uint8_t* const dst = eng->data_sec + base + fr->idx * stride;
            if (stride == 8u)
            {
                _mm512_storeu_si512(dst, _mm512_cvtepu32_epi64(_mm512_castsi512_si256(v)));
                if (n > 8u)
                {
                    const __mmask8 rest = (__mmask8)((1u << (n - 8u)) - 1u);
                    _mm512_mask_storeu_epi64(dst + 64u, rest, _mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(v, 1)));
                }
            }
            else
            {
                const uint64_t take = _bzhi_u64(~UINT64_C(0), stride) * UINT64_C(0x1111111111111111);
                _mm512_mask_storeu_epi8(dst, _bzhi_u64(~UINT64_C(0), n * stride), _mm512_maskz_compress_epi8(take, v));
            }
            next = end;
            fr->idx += n;
            *written = base - data_off + fr->idx * stride;
        }
    }
    return next;
}

// File-scope enumerators (#6506). Install up to eight consecutive new names in
// one store. Only implicit increments or bare int constants, each followed
// by a comma, qualify. No expression in the run can observe a partial update.
// All the provisional bindings have type int. The usual second pass still
// converts them if another value forces the enumeration outside int.
typedef struct WfEnumRows WfEnumRows;
struct WfEnumRows
{
    uint32_t tokens;
    bool negative;
    int32_t last;
};

BUSTER_WF_PRESERVE_UNLIKELY
static WfEnumRows wf_enum_rows(WfEngine* eng, uint32_t p, uint32_t limit, __int128 next)
{
    const uint8_t* const kinds = eng->tile->kind + p;
    const uint32_t* const data = eng->tile->data + p;
    const __m256i inc = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
    const bool given = kinds[1] == WF_TOK_ASSIGN;
    const uint32_t pair = WF_TOK_IDENT | (WF_TOK_COMMA << 8);
    const uint32_t word = WF_TOK_IDENT | (WF_TOK_ASSIGN << 8) | (WF_TOK_INT << 16) | (WF_TOK_COMMA << 24);
    // The tile has 64 tokens of padding. Count only complete items inside limit.
    const __m512i k = _mm512_loadu_si512(kinds);
    const uint32_t bad = given ? _mm512_cmpneq_epi32_mask(k, _mm512_set1_epi32((int)word)) :
                                  _mm512_cmpneq_epi16_mask(k, _mm512_set1_epi16((short)pair));
    const uint32_t available = (limit - p) >> (given ? 2u : 1u);
    const uint32_t first = data[0];
    WfEnumRows r = { 0 };
    if (first != 0u && (bad & 3u) == 0u)
    {
        const __m512i a = _mm512_loadu_si512(data);
        const __m512i order = _mm512_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28, 2, 6, 10, 14, 18, 22, 26, 30);
        const __m512i pairs = given ? _mm512_permutex2var_epi32(a, order, _mm512_loadu_si512(data + 16u)) :
                                      _mm512_maskz_compress_epi32(0x5555u, a);
        const __m256i ids = _mm512_castsi512_si256(pairs);
        const __m256i seq = _mm256_add_epi32(_mm256_set1_epi32((int)first), inc);
        const uint32_t equal = _mm256_cmpeq_epi32_mask(seq, ids);
        const uint32_t n = _tzcnt_u32(bad | ~_bzhi_u32(equal, available < 8u ? available : 8u));
        const uint32_t live = (1u << n) - 1u;
        const __m512i old = _mm512_maskz_loadu_epi64((__mmask8)live, eng->binds + first);
        if (n >= 2u && (given || (next >= INT32_MIN && next + (n - 1u) <= INT32_MAX)) &&
            _mm512_cmpeq_epi64_mask(old, _mm512_setzero_si512()) == 255u)
        {
            const __m256i values = given ? _mm512_extracti64x4_epi64(pairs, 1) :
                                          _mm256_add_epi32(_mm256_set1_epi32((int)next), inc);
            r.tokens = n << (given ? 2u : 1u);
            r.last = given ? (int32_t)data[r.tokens - 2u] : (int32_t)(next + (n - 1u));
            r.negative = ((uint32_t)_mm256_movemask_ps(_mm256_castsi256_ps(values)) & live) != 0u;
            const WfBind tag = wf_enum_int_bind(0);
            const __m512i high = _mm512_slli_epi64(_mm512_cvtepu32_epi64(values), 32);
            _mm512_mask_storeu_epi64(eng->binds + first, (__mmask8)live, _mm512_or_si512(_mm512_set1_epi64((long long)tag), high));
            // As in wf_set_bind for new names only. No previous value needs
            // undo or a queue flush. Crossing the log limit forces a full reset.
            const uint32_t dirty = eng->bind_dirty_count;
            if (dirty <= 4096u)
            {
                const __mmask16 keep = (__mmask16)(dirty + n <= 4096u ? live : _bzhi_u32(live, 4096u - dirty));
                _mm512_mask_storeu_epi32(eng->bind_dirty_ids + dirty, keep, _mm512_castsi256_si512(ids));
                eng->bind_dirty_count = dirty + n <= 4096u ? dirty + n : 4097u;
            }
        }
    }
    return r;
}
