// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The rules about C's types, one function each (docs/c-types-and-constants.md, "The rules, once each"). The typer, the
// constant evaluators and the lowering ask here, and none compares type words to tell whether two types match.
// Part of c_wavefront.c's unit.

// The real floating types by rank (C17 6.3.1.8). By rank and never by format: two of them can have one format.
typedef enum WfFloatRank
{
    WF_FLOAT_RANK_NONE,
    WF_FLOAT_RANK_FLOAT,
    WF_FLOAT_RANK_DOUBLE,
    WF_FLOAT_RANK_LONG_DOUBLE,
    WF_FLOAT_RANK_FLOAT128,
} WfFloatRank;

// A complex type (#5562) is a synthetic struct with no fields: size and alignment of two elements, vec_elem_ty its
// element type (float, double or long double) and is_vector false. Its values live in memory like other aggregates.
static inline bool wf_si_is_complex(const WfStructInfo* si)
{
    return !si->is_vector && si->first_field == 0u &&
           (si->vec_elem_ty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_FLOAT;
}

static inline bool wf_ty_is_complex(const WfEngine* eng, uint32_t ty)
{
    bool result = false;
    if ((ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT)
    {
        const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        result = sid > 0u && sid <= eng->struct_count && wf_si_is_complex(&eng->structs[sid]);
    }
    return result;
}

// The element type of a complex type.
static inline uint32_t wf_complex_elem_ty(const WfEngine* eng, uint32_t ty)
{
    const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    return eng->structs[sid].vec_elem_ty;
}

// The complex type of a real floating element type (float, double, long double).
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_make_complex_type_cold(WfEngine* eng, uint32_t elem_ty)
{
    uint32_t result = 0u;
    bool done = false;
    const uint32_t ety = elem_ty & (BUSTER_WF_TY_FLOAT | 3u);
    const uint32_t esz = (ety & 3u) == 1u ? 16u : ((ety & 3u) == 3u ? 8u : 4u);
    for (uint32_t i = 0u; i < eng->vec_type_count; i += 1u)
    {
        const uint32_t sid = eng->vec_type_cache[i];
        if (!eng->structs[sid].is_vector && eng->structs[sid].vec_elem_ty == ety)
        {
            result = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
            done = true;
            break;
        }
    }
    if (!done)
    {
        if (!wf_ensure_struct_cap(eng))
        {
            wf_fail_cold(eng, "struct table capacity exceeded");
            result = ety;
        }
        else
        {
            const uint32_t sid = ++eng->struct_count;
            eng->structs[sid] = (WfStructInfo){
                .size = esz * 2u,
                .align = esz,
                .first_field = 0u,
                .last_field = 0u,
                .vec_elem_ty = ety,
                .complete = true,
                .is_vector = false,
            };
            if (eng->vec_type_count < 128u)
            {
                eng->vec_type_cache[eng->vec_type_count++] = sid;
            }
            result = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
        }
    }
    return result;
}

// The rank of a real floating type, or of a complex type's element.
static WfFloatRank wf_type_float_rank(WfType t)
{
    WfFloatRank rank = WF_FLOAT_RANK_NONE;
    if (wf_ty_is_float128(t.word))
    {
        rank = WF_FLOAT_RANK_FLOAT128;
    }
    else if (wf_ty_is_ldouble(t.word))
    {
        rank = WF_FLOAT_RANK_LONG_DOUBLE;
    }
    else if (wf_ty_is_float(t.word))
    {
        rank = wf_ty_is_f64(t.word) ? WF_FLOAT_RANK_DOUBLE : WF_FLOAT_RANK_FLOAT;
    }
    return rank;
}

static WfType wf_type_of_float_rank(WfFloatRank rank)
{
    static const uint32_t words[] = {
        [WF_FLOAT_RANK_NONE] = 0u,
        [WF_FLOAT_RANK_FLOAT] = 2u | BUSTER_WF_TY_FLOAT,
        [WF_FLOAT_RANK_DOUBLE] = 3u | BUSTER_WF_TY_FLOAT,
        [WF_FLOAT_RANK_LONG_DOUBLE] = 1u | BUSTER_WF_TY_FLOAT,
        [WF_FLOAT_RANK_FLOAT128] = 1u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_FLOAT,
    };
    return (WfType){
        .word = words[rank],
        .code = 0u,
    };
}

// Whether T is an integer type of int's rank or a higher one, as the promotions give it: no other type, and no qualifiers.
static inline bool wf_type_is_promoted(WfType t)
{
    const uint32_t size_log2 = t.word & BUSTER_WF_TY_SIZE_MASK;
    return t.word == wf_ty_scalar(size_log2, (t.word & BUSTER_WF_TY_UNSIGNED) != 0u) && size_log2 >= 2u && (t.code == 0u || (size_log2 == 3u && t.code == BUSTER_WF_TYEX_BASE));
}

// The integer promotions (C17 6.3.1.1p2) of a value of type t. bit_width is the width of the bit-field that it is or keeps, or
// 0: a field that int holds becomes int, also an unsigned one, and one of more than 32 bits keeps its type, as clang has it.
static WfType wf_type_promote(const WfEngine* eng, WfType t, uint32_t bit_width)
{
    BUSTER_UNUSED(eng);
    WfType result = t;
    if (wf_type_is_int(t) && !(bit_width == 0u && wf_type_is_promoted(t)))
    {
        const bool is_unsigned = (t.word & BUSTER_WF_TY_UNSIGNED) != 0u;
        const WfRank rank = wf_type_rank(t);
        const bool narrow = bit_width != 0u && bit_width <= 32u;
        result = narrow ? wf_type_int(WF_RANK_INT, is_unsigned && bit_width == 32u)
                        : wf_type_int(rank < WF_RANK_INT ? WF_RANK_INT : rank, is_unsigned && rank >= WF_RANK_INT);
    }
    return result;
}

// The bytes of an integer type's rank, as a power of two.
static uint32_t wf_rank_size_log2(WfRank rank)
{
    return rank == WF_RANK_INT128 ? 4u : wf_type_int(rank, false).word & BUSTER_WF_TY_SIZE_MASK;
}

// The usual arithmetic conversions (C17 6.3.1.8) of two values of arithmetic types: the type that an operator computes in.
BUSTER_WF_PRESERVE_TAIL_COLD
static WfType wf_type_arithmetic(WfEngine* eng, WfType a, WfType b)
{
    WfType result;
    bool a_complex = false;
    bool b_complex = false;
    WfFloatRank rank = WF_FLOAT_RANK_NONE;
    if (!(wf_type_is_int(a) && wf_type_is_int(b)))
    {
        a_complex = wf_ty_is_complex(eng, a.word);
        b_complex = wf_ty_is_complex(eng, b.word);
        const WfFloatRank fa = wf_type_float_rank(a_complex ? (WfType){ .word = wf_complex_elem_ty(eng, a.word), .code = 0u } : a);
        const WfFloatRank fb = wf_type_float_rank(b_complex ? (WfType){ .word = wf_complex_elem_ty(eng, b.word), .code = 0u } : b);
        rank = fa > fb ? fa : fb;
    }
    if (a.word == b.word && a.code == b.code && wf_type_is_promoted(a))
    {
        result = a;
    }
    else if (rank == WF_FLOAT_RANK_NONE && !a_complex && !b_complex)
    {
        a = wf_type_promote(eng, a, 0u);
        b = wf_type_promote(eng, b, 0u);
        const WfRank ra = wf_type_rank(a);
        const WfRank rb = wf_type_rank(b);
        const bool ua = (a.word & BUSTER_WF_TY_UNSIGNED) != 0u;
        const bool ub = (b.word & BUSTER_WF_TY_UNSIGNED) != 0u;
        const WfRank higher = ra > rb ? ra : rb;
        bool is_unsigned = ua;
        if (ua != ub)
        {
            // The signed type wins only where it has the higher rank and more bytes than the unsigned one, so that it holds
            // all of its values; otherwise it is the unsigned type of the higher rank.
            const WfRank rank_unsigned = ua ? ra : rb;
            const WfRank rank_signed = ua ? rb : ra;
            is_unsigned = rank_unsigned >= rank_signed || wf_rank_size_log2(rank_signed) == wf_rank_size_log2(rank_unsigned);
        }
        result = wf_type_int(higher, is_unsigned);
    }
    else
    {
        result = wf_type_of_float_rank(rank);
        if (a_complex || b_complex)
        {
            if (BUSTER_UNLIKELY(rank == WF_FLOAT_RANK_FLOAT128))
            {
                // There is no complex binary128 type, so the operand is refused rather than rounded (#5600).
                wf_fail_cold(eng, "complex arithmetic with a __float128 operand is not supported");
                result = wf_type_of_float_rank(WF_FLOAT_RANK_LONG_DOUBLE);
            }
            result.word = wf_make_complex_type_cold(eng, result.word);
        }
    }
    return result;
}
