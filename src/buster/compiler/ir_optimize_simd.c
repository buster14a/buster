// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// SIMD SCCP (#1450), included after the scalar lattice publisher. Wide values are sparse: only vector-result rows
// have a 64-byte cell, allocated on the first vector transfer. Scalar functions do not scan or allocate a wide map.
// Integer lanes fold every lane at once (ir_optimize_simd_integer), as the floating ones do, never by
// ir_simd_evaluate (the test oracle).
//
// Floating lanes fold only where every floating environment gives the same bits. The runtime MXCSR chooses the
// rounding, may flush a subnormal result to zero (FTZ) and may read a subnormal operand as zero (DAZ), and the IR
// carries no FENV_ACCESS state, so a lane folds when its result is exact (every rounding agrees), no operand is
// subnormal and the result isn't. A NaN operand decides its lane whatever the controls: x86's rule, the first
// operand's quieted where both are NaNs; an invalid operation gives the default NaN. A comparison folds unless a
// lane without a NaN has a subnormal operand. The rewrite keeps the original row for its flags and traps. Binary
// arithmetic uses embedded rounding in both directions with suppressed exceptions. Comparisons use integer encodings.
// FMA and numeric conversions use the stricter exact-and-quiet rule: NaNs, subnormal operands, inexact results and
// invalid operations stay at run time. FMA compares the fused results rounded down and up. Numeric conversions
// compare directed results or round-trip exactly. Their original rows remain roots for their flags and traps.
// Layout: ir_optimize_simd_effect, ir_optimize_simd_storage, ir_optimize_simd_value, ir_optimize_simd_meet,
// ir_optimize_simd_float_encode, ir_optimize_simd_float_fma, ir_optimize_simd_float, ir_optimize_simd_conversion,
// ir_optimize_simd_shift_bytes, ir_optimize_simd_shift, ir_optimize_simd_integer, ir_optimize_simd_fold,
// ir_optimize_simd_transfer, ir_optimize_simd_visit.

static bool ir_optimize_simd_effect(const IrFunction* f, uint32_t i)
{
    return f->flags[i] >= IR_SIMD_LANE_F32 && (ir_optimize_effects[f->op[i]] & IROPT_SIMD_EFFECT) != 0;
}

static bool ir_optimize_simd_storage(IrOptimizeWork* work)
{
    if (work->vector_indices == NULL && work->simd_error == IR_OK)
    {
        const IrFunction* f = work->function;
        const uint32_t count = f->instruction_count;
        const uint8_t* const types = f->type;
        uint32_t vectors = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            vectors += ir_vector_type(types[i]);
        }
        bool ok = true;
        work->vector_indices = ir_allocate(work->scratch, count, sizeof(uint32_t), &ok);
        work->vector_values = ir_allocate(work->scratch, vectors, sizeof(IrSimdValue), &ok);
        if (ok)
        {
            uint32_t next = 0;
            for (uint32_t i = 0; i < count; i += 1)
            {
                work->vector_indices[i] = ir_vector_type(types[i]) ? next++ : BUSTER_IR_NONE;
            }
        }
        else
        {
            work->simd_error = IR_ERROR_MEMORY;
        }
    }
    return work->simd_error == IR_OK;
}

static IrSimdValue ir_optimize_simd_value(const IrOptimizeWork* work, uint32_t i)
{
    IrSimdValue result = { 0 };
    if (ir_vector_type(work->function->type[i]))
    {
        result = work->vector_values[work->vector_indices[i]];
    }
    else
    {
        result.words[0] = work->values[i].low;
        result.words[1] = work->values[i].high;
    }
    return result;
}

static uint8_t ir_optimize_simd_meet(uint8_t left, const IrSimdValue* a, uint8_t right, const IrSimdValue* b, IrSimdValue* value)
{
    uint8_t result = IROPT_OVERDEFINED;
    if (left == IROPT_UNKNOWN)
    {
        result = right;
        *value = *b;
    }
    else if (right == IROPT_UNKNOWN)
    {
        result = left;
        *value = *a;
    }
    else if (left == IROPT_CONSTANT && right == IROPT_CONSTANT && memcmp(a, b, sizeof(*a)) == 0)
    {
        result = IROPT_CONSTANT;
        *value = *a;
    }
    return result;
}

// sign·m·2^e for m > 0, exactly, in a float's (`width` 32) or a double's (64) encoding: refused where m has more
// significant bits than the format's precision or the value isn't normal (an overflow, a subnormal, an underflow).
static bool ir_optimize_simd_float_encode(uint64_t sign, unsigned __int128 m, int32_t e, uint32_t width, uint64_t* value)
{
    const uint32_t precision = width == 32 ? 24 : 53;
    const int32_t bias = width == 32 ? 127 : 1023;
    const uint64_t low = (uint64_t)m;
    const uint64_t high = (uint64_t)(m >> 64);
    const uint32_t trailing = low != 0 ? (uint32_t)__builtin_ctzll(low) : 64 + (uint32_t)__builtin_ctzll(high);
    const unsigned __int128 odd = m >> trailing;
    const uint64_t odd_high = (uint64_t)(odd >> 64);
    const uint32_t length = odd_high != 0 ? 128 - (uint32_t)__builtin_clzll(odd_high) : 64 - (uint32_t)__builtin_clzll((uint64_t)odd);
    const int32_t biased = e + (int32_t)trailing + (int32_t)length - 1 + bias;
    const bool result = length <= precision && biased >= 1 && biased < 2 * bias + 1;
    if (result)
    {
        const uint64_t fraction = (UINT64_C(1) << (precision - 1)) - 1;
        *value = sign | ((uint64_t)biased << (precision - 1)) | (((uint64_t)odd << (precision - length)) & fraction);
    }
    return result;
}

// Directed rounding detects inexact results, except that FTZ can make both rounded values zero. So a result below
// the smallest normal folds only where a factor is zero: the product is then an exact zero and the result the addend's
// own bits, which are a zero's (a subnormal addend is refused, and zeros of opposite signs give -0 rounding down and +0
// rounding up, which differ). Classify input bits even when DAZ would make the hardware treat a subnormal operand as
// zero.
static __attribute__((noinline)) bool ir_optimize_simd_float_fma(uint32_t width, uint32_t bits, const IrSimdValue operands[3], IrSimdValue* output)
{
    const __m512i a = _mm512_loadu_si512(operands[0].words);
    const __m512i b = _mm512_loadu_si512(operands[1].words);
    const __m512i c = _mm512_loadu_si512(operands[2].words);
    const __m512i sign = width == 32 ? _mm512_set1_epi32(INT32_MIN) : _mm512_set1_epi64(INT64_MIN);
    const __m512i minimum = width == 32 ? _mm512_set1_epi32(0x00800000) : _mm512_set1_epi64(INT64_C(0x0010000000000000));
    const __m512i infinity = width == 32 ? _mm512_set1_epi32(0x7f800000) : _mm512_set1_epi64(INT64_C(0x7ff0000000000000));
    const __m512i a_magnitude = _mm512_andnot_si512(sign, a);
    const __m512i b_magnitude = _mm512_andnot_si512(sign, b);
    const __m512i c_magnitude = _mm512_andnot_si512(sign, c);
    const __mmask16 active = (__mmask16)((UINT32_C(1) << (bits / width)) - 1);
    __m512i down;
    __mmask16 refused;
    if (width == 32)
    {
        const __m512 x = _mm512_castsi512_ps(a);
        const __m512 y = _mm512_castsi512_ps(b);
        const __m512 z = _mm512_castsi512_ps(c);
        down = _mm512_castps_si512(_mm512_maskz_fmadd_round_ps(active, x, y, z, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
        const __m512i up = _mm512_castps_si512(_mm512_maskz_fmadd_round_ps(active, x, y, z, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC));
        const __m512i magnitude = _mm512_andnot_si512(sign, down);
        const __mmask16 a_zero = _mm512_testn_epi32_mask(a_magnitude, a_magnitude);
        const __mmask16 b_zero = _mm512_testn_epi32_mask(b_magnitude, b_magnitude);
        const __mmask16 c_zero = _mm512_testn_epi32_mask(c_magnitude, c_magnitude);
        const __mmask16 subnormal = (_mm512_cmplt_epu32_mask(a_magnitude, minimum) & ~a_zero) |
                                   (_mm512_cmplt_epu32_mask(b_magnitude, minimum) & ~b_zero) |
                                   (_mm512_cmplt_epu32_mask(c_magnitude, minimum) & ~c_zero);
        const __m512i greatest = _mm512_max_epu32(_mm512_max_epu32(a_magnitude, b_magnitude), _mm512_max_epu32(c_magnitude, magnitude));
        const __mmask16 nan = _mm512_cmpgt_epu32_mask(greatest, infinity);
        refused = subnormal | nan | _mm512_cmpneq_epi32_mask(down, up) | (_mm512_cmplt_epu32_mask(magnitude, minimum) & ~(a_zero | b_zero));
    }
    else
    {
        const __mmask8 lanes = (__mmask8)active;
        const __m512d x = _mm512_castsi512_pd(a);
        const __m512d y = _mm512_castsi512_pd(b);
        const __m512d z = _mm512_castsi512_pd(c);
        down = _mm512_castpd_si512(_mm512_maskz_fmadd_round_pd(lanes, x, y, z, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
        const __m512i up = _mm512_castpd_si512(_mm512_maskz_fmadd_round_pd(lanes, x, y, z, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC));
        const __m512i magnitude = _mm512_andnot_si512(sign, down);
        const __mmask8 a_zero = _mm512_testn_epi64_mask(a_magnitude, a_magnitude);
        const __mmask8 b_zero = _mm512_testn_epi64_mask(b_magnitude, b_magnitude);
        const __mmask8 c_zero = _mm512_testn_epi64_mask(c_magnitude, c_magnitude);
        const __mmask8 subnormal = (_mm512_cmplt_epu64_mask(a_magnitude, minimum) & ~a_zero) |
                                  (_mm512_cmplt_epu64_mask(b_magnitude, minimum) & ~b_zero) |
                                  (_mm512_cmplt_epu64_mask(c_magnitude, minimum) & ~c_zero);
        const __m512i greatest = _mm512_max_epu64(_mm512_max_epu64(a_magnitude, b_magnitude), _mm512_max_epu64(c_magnitude, magnitude));
        const __mmask8 nan = _mm512_cmpgt_epu64_mask(greatest, infinity);
        refused = subnormal | nan | _mm512_cmpneq_epi64_mask(down, up) | (_mm512_cmplt_epu64_mask(magnitude, minimum) & ~(a_zero | b_zero));
    }
    const bool result = (refused & active) == 0;
    if (result)
    {
        _mm512_storeu_si512(output->words, down);
    }
    return result;
}

// Every lane at once (`bits` / `width` of them; the rest of the 512 bits stay zero). The arithmetic rounds down and up
// by embedded rounding, which ignores MXCSR's rounding control and, with exceptions suppressed, sets no flag and
// traps on none. The host's own FTZ and DAZ still apply. Refuse subnormal operands and results, including a zero
// FTZ could have made. Propagate NaNs from the original operands in source order, even if the host instruction
// swaps the inputs of a commutative operation.
static bool ir_optimize_simd_float(uint32_t op, uint32_t width, uint32_t bits, uint32_t predicate, __m512i a, __m512i b, IrSimdValue* output)
{
    const __m512i sign = width == 32 ? _mm512_set1_epi32((int32_t)UINT32_C(0x80000000)) : _mm512_set1_epi64((int64_t)UINT64_C(0x8000000000000000));
    // A magnitude above the exponent field's is a NaN.
    const __m512i exponent = width == 32 ? _mm512_set1_epi32(0x7f800000) : _mm512_set1_epi64(INT64_C(0x7ff0000000000000));
    const __m512i quiet = width == 32 ? _mm512_set1_epi32(0x00400000) : _mm512_set1_epi64(INT64_C(0x0008000000000000));
    const __m512i a_magnitude = _mm512_andnot_si512(sign, a);
    const __m512i b_magnitude = _mm512_andnot_si512(sign, b);
    const __m512i a_exponent = _mm512_and_si512(a, exponent);
    const __m512i b_exponent = _mm512_and_si512(b, exponent);
    const __mmask16 valid = (__mmask16)((UINT32_C(1) << (bits / width)) - 1);
    __mmask16 a_nan;
    __mmask16 b_nan;
    __mmask16 a_zero;
    __mmask16 b_zero;
    __mmask16 b_infinite;
    __mmask16 subnormal;
    if (width == 32)
    {
        a_nan = _mm512_cmpgt_epu32_mask(a_magnitude, exponent);
        b_nan = _mm512_cmpgt_epu32_mask(b_magnitude, exponent);
        a_zero = _mm512_testn_epi32_mask(a_magnitude, a_magnitude);
        b_zero = _mm512_testn_epi32_mask(b_magnitude, b_magnitude);
        b_infinite = _mm512_cmpeq_epi32_mask(b_magnitude, exponent);
        subnormal = (_mm512_testn_epi32_mask(a_exponent, a_exponent) & (__mmask16)~a_zero) | (_mm512_testn_epi32_mask(b_exponent, b_exponent) & (__mmask16)~b_zero);
    }
    else
    {
        a_nan = _mm512_cmpgt_epu64_mask(a_magnitude, exponent);
        b_nan = _mm512_cmpgt_epu64_mask(b_magnitude, exponent);
        a_zero = _mm512_testn_epi64_mask(a_magnitude, a_magnitude);
        b_zero = _mm512_testn_epi64_mask(b_magnitude, b_magnitude);
        b_infinite = _mm512_cmpeq_epi64_mask(b_magnitude, exponent);
        subnormal = (_mm512_testn_epi64_mask(a_exponent, a_exponent) & (__mmask8)~a_zero) | (_mm512_testn_epi64_mask(b_exponent, b_exponent) & (__mmask8)~b_zero);
    }
    const __mmask16 nan = a_nan | b_nan;
    __mmask16 refused = subnormal & (__mmask16)~nan;
    __m512i staged;
    if (op == IR_VCMP)
    {
        // Complement negative encodings and bias positive ones for unsigned ordering. Handle signed zeros as equal.
        // Integer comparisons avoid raising the compiler's invalid flag on NaNs.
        __mmask16 equal;
        __mmask16 less;
        __mmask16 greater;
        if (width == 32)
        {
            const __m512i a_key = _mm512_xor_si512(a, _mm512_or_si512(_mm512_srai_epi32(a, 31), sign));
            const __m512i b_key = _mm512_xor_si512(b, _mm512_or_si512(_mm512_srai_epi32(b, 31), sign));
            const __m512i either = _mm512_andnot_si512(sign, _mm512_or_si512(a, b));
            equal = _mm512_cmpeq_epi32_mask(a, b) | _mm512_testn_epi32_mask(either, either);
            less = _mm512_cmplt_epu32_mask(a_key, b_key);
            greater = _mm512_cmpgt_epu32_mask(a_key, b_key);
        }
        else
        {
            const __m512i a_key = _mm512_xor_si512(a, _mm512_or_si512(_mm512_srai_epi64(a, 63), sign));
            const __m512i b_key = _mm512_xor_si512(b, _mm512_or_si512(_mm512_srai_epi64(b, 63), sign));
            const __m512i either = _mm512_andnot_si512(sign, _mm512_or_si512(a, b));
            equal = _mm512_cmpeq_epi64_mask(a, b) | _mm512_testn_epi64_mask(either, either);
            less = _mm512_cmplt_epu64_mask(a_key, b_key);
            greater = _mm512_cmpgt_epu64_mask(a_key, b_key);
        }
        const __mmask16 ordered = (__mmask16)~nan;
        __mmask16 compared = 0;
        switch (predicate)
        {
            case IR_EQ: compared = ordered & equal; break;
            case IR_NE: compared = nan | (__mmask16)~equal; break;
            case IR_LT: compared = ordered & (__mmask16)~equal & less; break;
            case IR_LE: compared = ordered & (equal | less); break;
            case IR_GT: compared = ordered & (__mmask16)~equal & greater; break;
            case IR_GE: compared = ordered & (equal | greater); break;
            default: refused = valid; break;
        }
        staged = _mm512_zextsi128_si512(_mm_cvtsi32_si128((int32_t)(compared & valid)));
    }
    else
    {
        __m512i down;
        __m512i up;
        if (width == 32)
        {
            const __m512 x = _mm512_castsi512_ps(a);
            const __m512 y = _mm512_castsi512_ps(b);
            if (op == IR_FADD)
            {
                down = _mm512_castps_si512(_mm512_maskz_add_round_ps(valid, x, y, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
                up = _mm512_castps_si512(_mm512_maskz_add_round_ps(valid, x, y, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC));
            }
            else if (op == IR_FSUB)
            {
                down = _mm512_castps_si512(_mm512_maskz_sub_round_ps(valid, x, y, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
                up = _mm512_castps_si512(_mm512_maskz_sub_round_ps(valid, x, y, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC));
            }
            else if (op == IR_FMUL)
            {
                down = _mm512_castps_si512(_mm512_maskz_mul_round_ps(valid, x, y, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
                up = _mm512_castps_si512(_mm512_maskz_mul_round_ps(valid, x, y, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC));
            }
            else
            {
                down = _mm512_castps_si512(_mm512_maskz_div_round_ps(valid, x, y, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
                up = _mm512_castps_si512(_mm512_maskz_div_round_ps(valid, x, y, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC));
            }
        }
        else
        {
            const __m512d x = _mm512_castsi512_pd(a);
            const __m512d y = _mm512_castsi512_pd(b);
            const __mmask8 lanes = (__mmask8)valid;
            if (op == IR_FADD)
            {
                down = _mm512_castpd_si512(_mm512_maskz_add_round_pd(lanes, x, y, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
                up = _mm512_castpd_si512(_mm512_maskz_add_round_pd(lanes, x, y, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC));
            }
            else if (op == IR_FSUB)
            {
                down = _mm512_castpd_si512(_mm512_maskz_sub_round_pd(lanes, x, y, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
                up = _mm512_castpd_si512(_mm512_maskz_sub_round_pd(lanes, x, y, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC));
            }
            else if (op == IR_FMUL)
            {
                down = _mm512_castpd_si512(_mm512_maskz_mul_round_pd(lanes, x, y, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
                up = _mm512_castpd_si512(_mm512_maskz_mul_round_pd(lanes, x, y, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC));
            }
            else
            {
                down = _mm512_castpd_si512(_mm512_maskz_div_round_pd(lanes, x, y, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC));
                up = _mm512_castpd_si512(_mm512_maskz_div_round_pd(lanes, x, y, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC));
            }
        }
        const __m512i magnitude = _mm512_andnot_si512(sign, down);
        const __m512i down_exponent = _mm512_and_si512(down, exponent);
        // A zero is exact by an operand alone: a sum of two zeros, a product with one, 0/b or a/inf.
        const __mmask16 exact_zero = a_zero | b_zero | (op == IR_FDIV ? b_infinite : 0);
        __mmask16 inexact;
        __mmask16 tiny;
        if (width == 32)
        {
            inexact = _mm512_cmpneq_epi32_mask(down, up);
            const __mmask16 zero = _mm512_testn_epi32_mask(magnitude, magnitude);
            tiny = (_mm512_testn_epi32_mask(down_exponent, down_exponent) & (__mmask16)~zero) | (zero & (__mmask16)~exact_zero);
        }
        else
        {
            inexact = _mm512_cmpneq_epi64_mask(down, up);
            const __mmask8 zero = _mm512_testn_epi64_mask(magnitude, magnitude);
            tiny = (_mm512_testn_epi64_mask(down_exponent, down_exponent) & (__mmask8)~zero) | (zero & (__mmask8)~exact_zero);
        }
        refused |= (inexact | tiny) & (__mmask16)~nan;
        const __m512i first = width == 32 ? _mm512_mask_blend_epi32(a_nan, b, a) : _mm512_mask_blend_epi64((__mmask8)a_nan, b, a);
        const __m512i propagated = _mm512_or_si512(first, quiet);
        staged = width == 32 ? _mm512_mask_mov_epi32(down, nan & valid, propagated) : _mm512_mask_mov_epi64(down, (__mmask8)(nan & valid), propagated);
    }
    const bool result = (refused & valid) == 0;
    if (result)
    {
        _mm512_storeu_si512(output, staged);
    }
    return result;
}

// Integer-to-float is exact when both directed conversions agree. Float-to-integer must round-trip to the
// original bits (either zero is allowed). Rounding back toward zero keeps an unsigned overflow's all-ones
// indefinite integer below 2^width, so it cannot round to the out-of-range input at that boundary.
static __attribute__((noinline)) bool ir_optimize_simd_conversion(uint32_t op, uint32_t width, uint32_t bits, const IrSimdValue* operand, IrSimdValue* output)
{
    enum
    {
        down = _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC,
        up = _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC,
        truncate = _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC,
    };
    const __m512i source = _mm512_loadu_si512(operand);
    const bool to_float = op == IR_SITOFP || op == IR_UITOFP;
    const bool signed_integer = op == IR_SITOFP || op == IR_FPTOSI;
    __m512i converted;
    __mmask16 inexact;
    if (width == 32)
    {
        if (to_float)
        {
            const __m512 lower = signed_integer ? _mm512_cvt_roundepi32_ps(source, down) : _mm512_cvt_roundepu32_ps(source, down);
            const __m512 upper = signed_integer ? _mm512_cvt_roundepi32_ps(source, up) : _mm512_cvt_roundepu32_ps(source, up);
            converted = _mm512_castps_si512(lower);
            inexact = _mm512_cmpneq_epi32_mask(converted, _mm512_castps_si512(upper));
        }
        else
        {
            const __m512 floating = _mm512_castsi512_ps(source);
            converted = signed_integer ? _mm512_cvtt_roundps_epi32(floating, _MM_FROUND_NO_EXC) : _mm512_cvtt_roundps_epu32(floating, _MM_FROUND_NO_EXC);
            const __m512 round_trip = signed_integer ? _mm512_cvt_roundepi32_ps(converted, truncate) : _mm512_cvt_roundepu32_ps(converted, truncate);
            const __mmask16 nonzero = _mm512_test_epi32_mask(source, _mm512_set1_epi32(INT32_MAX));
            inexact = nonzero & _mm512_cmpneq_epi32_mask(source, _mm512_castps_si512(round_trip));
        }
    }
    else if (to_float)
    {
        const __m512d lower = signed_integer ? _mm512_cvt_roundepi64_pd(source, down) : _mm512_cvt_roundepu64_pd(source, down);
        const __m512d upper = signed_integer ? _mm512_cvt_roundepi64_pd(source, up) : _mm512_cvt_roundepu64_pd(source, up);
        converted = _mm512_castpd_si512(lower);
        inexact = _mm512_cmpneq_epi64_mask(converted, _mm512_castpd_si512(upper));
    }
    else
    {
        const __m512d floating = _mm512_castsi512_pd(source);
        converted = signed_integer ? _mm512_cvtt_roundpd_epi64(floating, _MM_FROUND_NO_EXC) : _mm512_cvtt_roundpd_epu64(floating, _MM_FROUND_NO_EXC);
        const __m512d round_trip = signed_integer ? _mm512_cvt_roundepi64_pd(converted, truncate) : _mm512_cvt_roundepu64_pd(converted, truncate);
        const __mmask8 nonzero = _mm512_test_epi64_mask(source, _mm512_set1_epi64(INT64_MAX));
        inexact = nonzero & _mm512_cmpneq_epi64_mask(source, _mm512_castpd_si512(round_trip));
    }
    const __mmask16 lanes = (__mmask16)((UINT32_C(1) << (bits / width)) - 1);
    const bool result = (inexact & lanes) == 0;
    if (result)
    {
        const __mmask8 words = (__mmask8)((UINT32_C(1) << (bits / 64)) - 1);
        _mm512_storeu_si512(output, _mm512_maskz_mov_epi64(words, converted));
    }
    return result;
}

static __m512i ir_optimize_simd_shift_bytes(uint32_t op, __m512i value, __m512i amount)
{
    const __m512i low_byte = _mm512_set1_epi16(0xff);
    const __m512i low_amount = _mm512_and_si512(amount, low_byte);
    const __m512i high_amount = _mm512_srli_epi16(amount, 8);
    __m512i low;
    __m512i high;
    // Shift each byte in a word independently. Word shifts already give zero or sign fill for every large count.
    if (op == IR_SHL)
    {
        low = _mm512_sllv_epi16(value, low_amount);
        high = _mm512_sllv_epi16(_mm512_andnot_si512(low_byte, value), high_amount);
    }
    else if (op == IR_LSHR)
    {
        low = _mm512_srlv_epi16(_mm512_and_si512(value, low_byte), low_amount);
        high = _mm512_slli_epi16(_mm512_srlv_epi16(_mm512_srli_epi16(value, 8), high_amount), 8);
    }
    else
    {
        low = _mm512_srav_epi16(_mm512_srai_epi16(_mm512_slli_epi16(value, 8), 8), low_amount);
        high = _mm512_slli_epi16(_mm512_srav_epi16(_mm512_srai_epi16(value, 8), high_amount), 8);
    }
    return _mm512_mask_blend_epi8(UINT64_C(0xaaaaaaaaaaaaaaaa), low, high);
}

static __m512i ir_optimize_simd_shift(uint32_t op, uint32_t width, __m512i value, __m512i amount)
{
    __m512i shifted;
    switch (width)
    {
        case 8: shifted = ir_optimize_simd_shift_bytes(op, value, amount); break;
        case 16:
            shifted = op == IR_SHL ? _mm512_sllv_epi16(value, amount) : op == IR_LSHR ? _mm512_srlv_epi16(value, amount) : _mm512_srav_epi16(value, amount);
            break;
        case 32:
            shifted = op == IR_SHL ? _mm512_sllv_epi32(value, amount) : op == IR_LSHR ? _mm512_srlv_epi32(value, amount) : _mm512_srav_epi32(value, amount);
            break;
        default:
            shifted = op == IR_SHL ? _mm512_sllv_epi64(value, amount) : op == IR_LSHR ? _mm512_srlv_epi64(value, amount) : _mm512_srav_epi64(value, amount);
            break;
    }
    return shifted;
}

// An integer operation's lanes, every lane at once: wrapping add, subtract and multiply, and a comparison by any of
// the ten predicates, which gives a bit a lane (`bits` / `width` of them). The operands' bytes past the vector are
// zero, so their sums, differences and products are too. Bytes multiply as the low bytes of 16-bit products, the even
// bytes and the odd ones apart. A comparison is three compares (equal, less as signed lanes, less as unsigned ones)
// and the predicate's choice among them. The IR has no vector division, so any other operation is refused.
static __attribute__((noinline)) bool ir_optimize_simd_integer(uint32_t op, uint32_t width, uint32_t bits, uint32_t predicate, const IrSimdValue* left, const IrSimdValue* right, IrSimdValue* output)
{
    const __m512i a = _mm512_loadu_si512(left->words);
    const __m512i b = _mm512_loadu_si512(right->words);
    bool result = true;
    __m512i value = _mm512_setzero_si512();
    if (op == IR_VCMP)
    {
        __mmask64 equal;
        __mmask64 less;
        __mmask64 below;
        switch (width)
        {
            case 8:
                equal = _mm512_cmpeq_epi8_mask(a, b);
                less = _mm512_cmplt_epi8_mask(a, b);
                below = _mm512_cmplt_epu8_mask(a, b);
                break;
            case 16:
                equal = _mm512_cmpeq_epi16_mask(a, b);
                less = _mm512_cmplt_epi16_mask(a, b);
                below = _mm512_cmplt_epu16_mask(a, b);
                break;
            case 32:
                equal = _mm512_cmpeq_epi32_mask(a, b);
                less = _mm512_cmplt_epi32_mask(a, b);
                below = _mm512_cmplt_epu32_mask(a, b);
                break;
            default:
                equal = _mm512_cmpeq_epi64_mask(a, b);
                less = _mm512_cmplt_epi64_mask(a, b);
                below = _mm512_cmplt_epu64_mask(a, b);
                break;
        }
        // By predicate: whether less counts, whether equal counts, and whether the lanes are the others.
        static const uint8_t takes_less[IR_PREDICATE_COUNT] = { [IR_LT] = 1, [IR_LE] = 1, [IR_GT] = 1, [IR_GE] = 1, [IR_ULT] = 1, [IR_ULE] = 1, [IR_UGT] = 1, [IR_UGE] = 1 };
        static const uint8_t takes_equal[IR_PREDICATE_COUNT] = { [IR_EQ] = 1, [IR_NE] = 1, [IR_LE] = 1, [IR_GT] = 1, [IR_ULE] = 1, [IR_UGT] = 1 };
        static const uint8_t inverts[IR_PREDICATE_COUNT] = { [IR_NE] = 1, [IR_GT] = 1, [IR_GE] = 1, [IR_UGT] = 1, [IR_UGE] = 1 };
        result = predicate < IR_PREDICATE_COUNT;
        const uint32_t row = result ? predicate : IR_EQ;
        const uint64_t ordered = row >= IR_ULT ? below : less;
        const uint64_t chosen = (ordered & (0 - (uint64_t)takes_less[row])) | (equal & (0 - (uint64_t)takes_equal[row]));
        const uint64_t lanes = _bzhi_u64(UINT64_MAX, bits / width);
        value = _mm512_zextsi128_si512(_mm_cvtsi64_si128((int64_t)((chosen ^ (0 - (uint64_t)inverts[row])) & lanes)));
    }
    else if (op == IR_ADD || op == IR_SUB)
    {
        switch (width)
        {
            case 8: value = op == IR_ADD ? _mm512_add_epi8(a, b) : _mm512_sub_epi8(a, b); break;
            case 16: value = op == IR_ADD ? _mm512_add_epi16(a, b) : _mm512_sub_epi16(a, b); break;
            case 32: value = op == IR_ADD ? _mm512_add_epi32(a, b) : _mm512_sub_epi32(a, b); break;
            default: value = op == IR_ADD ? _mm512_add_epi64(a, b) : _mm512_sub_epi64(a, b); break;
        }
    }
    else if (op == IR_MUL)
    {
        switch (width)
        {
            case 8:
            {
                const __m512i even = _mm512_mullo_epi16(a, b);
                const __m512i odd = _mm512_slli_epi16(_mm512_mullo_epi16(_mm512_srli_epi16(a, 8), _mm512_srli_epi16(b, 8)), 8);
                value = _mm512_mask_blend_epi8(UINT64_C(0xaaaaaaaaaaaaaaaa), even, odd);
                break;
            }
            case 16: value = _mm512_mullo_epi16(a, b); break;
            case 32: value = _mm512_mullo_epi32(a, b); break;
            default: value = _mm512_mullo_epi64(a, b); break;
        }
    }
    else
    {
        result = false;
    }
    if (result)
    {
        _mm512_storeu_si512(output->words, value);
    }
    return result;
}

static bool ir_optimize_simd_fold(const IrFunction* f, uint32_t i, const IrSimdValue operands[3], IrSimdValue* output)
{
    const uint32_t op = f->op[i];
    const uint32_t bits = ir_type_bits[f->type[op == IR_VCMP ? f->a[i] : i]];
    const uint32_t width = ir_simd_lane_bits((IrSimdLane)f->flags[i]);
    IrSimdValue staged = { 0 };
    bool folded = true;
    if (f->flags[i] >= IR_SIMD_LANE_F32 && (op == IR_VCMP || op == IR_FADD || op == IR_FSUB || op == IR_FMUL || op == IR_FDIV))
    {
        folded = ir_optimize_simd_float(op, width, bits, op == IR_VCMP ? f->c[i] : IR_EQ, _mm512_loadu_si512(operands[0].words), _mm512_loadu_si512(operands[1].words), &staged);
    }
    else if (op == IR_FMA)
    {
        folded = ir_optimize_simd_float_fma(width, bits, operands, &staged);
    }
    else if (op == IR_SITOFP || op == IR_UITOFP || op == IR_FPTOSI || op == IR_FPTOUI)
    {
        folded = ir_optimize_simd_conversion(op, width, bits, operands, &staged);
    }
    else if (op == IR_AND || op == IR_OR || op == IR_XOR || op == IR_NOT)
    {
        // Whatever the lanes: the vector's words at once, and zeros past them (a NOT's too).
        const __mmask8 words = (1u << (bits / 64)) - 1u;
        const __m512i left = _mm512_loadu_si512(operands[0].words);
        const __m512i right = _mm512_loadu_si512(operands[1].words);
        const __m512i value = op == IR_AND ? _mm512_and_si512(left, right) : op == IR_OR ? _mm512_or_si512(left, right) : op == IR_XOR ? _mm512_xor_si512(left, right) : _mm512_ternarylogic_epi64(left, left, left, 0x55);
        _mm512_storeu_si512(staged.words, _mm512_maskz_mov_epi64(words, value));
    }
    else if (op == IR_VSELECT)
    {
        const uint64_t mask = operands[0].words[0];
        const __mmask8 words = (1u << (bits / 64)) - 1u;
        const __m512i on = _mm512_loadu_si512(operands[1].words);
        const __m512i off = _mm512_loadu_si512(operands[2].words);
        __m512i selected;
        switch (width)
        {
            case 8: selected = _mm512_mask_blend_epi8(mask, off, on); break;
            case 16: selected = _mm512_mask_blend_epi16(mask, off, on); break;
            case 32: selected = _mm512_mask_blend_epi32(mask, off, on); break;
            default: selected = _mm512_mask_blend_epi64(mask, off, on); break;
        }
        _mm512_storeu_si512(staged.words, _mm512_maskz_mov_epi64(words, selected));
    }
    else if (op == IR_SHL || op == IR_LSHR || op == IR_ASHR)
    {
        const __mmask8 words = (1u << (bits / 64)) - 1u;
        const __m512i value = _mm512_loadu_si512(operands[0].words);
        const __m512i amount = _mm512_loadu_si512(operands[1].words);
        const __m512i shifted = ir_optimize_simd_shift(op, width, value, amount);
        _mm512_storeu_si512(staged.words, _mm512_maskz_mov_epi64(words, shifted));
    }
    else
    {
        folded = ir_optimize_simd_integer(op, width, bits, op == IR_VCMP ? f->c[i] : IR_EQ, operands, operands + 1, &staged);
    }
    if (folded)
    {
        *output = staged;
    }
    return folded;
}

static uint8_t ir_optimize_simd_transfer(const IrOptimizeWork* work, uint32_t i, IrSimdValue* value, uint64_t* examined)
{
    const IrFunction* f = work->function;
    const uint32_t op = f->op[i];
    const uint32_t a = f->a[i];
    const uint32_t b = f->b[i];
    uint8_t result = IROPT_OVERDEFINED;
    if (op == IR_VCONST)
    {
        result = IROPT_CONSTANT;
        *value = f->vector_constants[a];
    }
    else if (op == IR_INTRINSIC && f->c[i] == BUSTER_IR_INTRINSIC_SPLAT)
    {
        result = work->states[a];
        if (result == IROPT_CONSTANT && !ir_splat_value(f->type[i], f->type[a], work->values[a].low, value))
        {
            result = IROPT_OVERDEFINED;
        }
    }
    else if (op == IR_INTRINSIC && f->c[i] >= BUSTER_IR_INTRINSIC_EXTRACT && f->c[i] <= BUSTER_IR_INTRINSIC_LANE_OP)
    {
        // A width change, a permute, a conversion, a scalar shift or a lane operation (#1840): exact integer and bit moves,
        // folded by the model once every operand is constant (a shift's count a scalar, its shape none).
        static const uint8_t operations[] = { IR_SIMD_EXTRACT, IR_SIMD_WIDEN,  IR_SIMD_INSERT,   IR_SIMD_PERMUTE, IR_SIMD_SHUFFLE,
                                              IR_SIMD_ALIGN,   IR_SIMD_SHUFFLE_LANES, IR_SIMD_EXTEND, IR_SIMD_TRUNCATE, IR_SIMD_SHIFT,
                                              IR_SIMD_LANE_OP };
        const bool binary = f->c[i] != BUSTER_IR_INTRINSIC_EXTRACT && f->c[i] != BUSTER_IR_INTRINSIC_WIDEN && f->c[i] != BUSTER_IR_INTRINSIC_EXTEND &&
                            f->c[i] != BUSTER_IR_INTRINSIC_TRUNCATE;
        const uint8_t left = work->states[a];
        const uint8_t right = binary ? work->states[b] : IROPT_CONSTANT;
        result = left == IROPT_OVERDEFINED || right == IROPT_OVERDEFINED ? IROPT_OVERDEFINED : left == IROPT_UNKNOWN || right == IROPT_UNKNOWN ? IROPT_UNKNOWN : IROPT_CONSTANT;
        if (result == IROPT_CONSTANT)
        {
            const IrSimdValue operands[2] = { ir_optimize_simd_value(work, a), binary ? ir_optimize_simd_value(work, b) : (IrSimdValue){ 0 } };
            const IrSimdValue* pointers[3] = { &operands[0], binary ? &operands[1] : 0, 0 };
            const IrSimdAction action = {
                .operation = (IrSimdOperation)operations[f->c[i] - BUSTER_IR_INTRINSIC_EXTRACT],
                .result = ir_simd_shape(f->type[i]),
                .operands = { ir_simd_shape(f->type[a]), binary ? ir_simd_shape(f->type[b]) : IR_SIMD_NONE, IR_SIMD_NONE },
                .index = f->flags[i],
            };
            result = ir_simd_evaluate(&action, pointers, 0, 0, 0, value) ? IROPT_CONSTANT : IROPT_OVERDEFINED;
        }
    }
    else if (op == IR_INTRINSIC && f->c[i] == BUSTER_IR_INTRINSIC_REDUCE)
    {
        // A reduction (#1840), folded by the model once its vector is constant.
        result = work->states[a];
        if (result == IROPT_CONSTANT)
        {
            const IrSimdValue operand = ir_optimize_simd_value(work, a);
            const IrSimdValue* pointers[3] = { &operand, 0, 0 };
            const IrSimdAction action = { .operation = IR_SIMD_REDUCE, .result = ir_simd_shape(f->type[i]), .operands = { ir_simd_shape(f->type[a]), IR_SIMD_NONE, IR_SIMD_NONE }, .index = f->flags[i] };
            result = ir_simd_evaluate(&action, pointers, 0, 0, 0, value) ? IROPT_CONSTANT : IROPT_OVERDEFINED;
        }
    }
    else if (op == IR_INTRINSIC && f->c[i] == BUSTER_IR_INTRINSIC_LANE_UNARY)
    {
        // A lane's population count, leading zero count or conflicts (#1840), folded by the model once its vector is
        // constant.
        result = work->states[a];
        if (result == IROPT_CONSTANT)
        {
            const IrSimdValue operand = ir_optimize_simd_value(work, a);
            const IrSimdValue* pointers[3] = { &operand, 0, 0 };
            const IrSimdShape shape = ir_simd_shape(f->type[i]);
            const IrSimdAction action = { .operation = IR_SIMD_LANE_UNARY, .result = shape, .operands = { shape, IR_SIMD_NONE, IR_SIMD_NONE }, .index = f->flags[i] };
            result = ir_simd_evaluate(&action, pointers, 0, 0, 0, value) ? IROPT_CONSTANT : IROPT_OVERDEFINED;
        }
    }
    else if (op == IR_INTRINSIC && f->c[i] == BUSTER_IR_INTRINSIC_FROUND)
    {
        // A floating operation at its own rounding (#1840), which reads no MXCSR and sets none of its flags: folded by the
        // model once both operands are constant.
        const uint8_t left = work->states[a];
        const uint8_t right = work->states[b];
        result = left == IROPT_OVERDEFINED || right == IROPT_OVERDEFINED ? IROPT_OVERDEFINED : left == IROPT_UNKNOWN || right == IROPT_UNKNOWN ? IROPT_UNKNOWN : IROPT_CONSTANT;
        if (result == IROPT_CONSTANT)
        {
            const IrSimdValue operands[2] = { ir_optimize_simd_value(work, a), ir_optimize_simd_value(work, b) };
            const IrSimdValue* pointers[3] = { &operands[0], &operands[1], 0 };
            const IrSimdShape shape = ir_simd_shape(f->type[i]);
            const IrSimdAction action = { .operation = IR_SIMD_FROUND, .result = shape, .operands = { shape, shape, IR_SIMD_NONE }, .index = f->flags[i] };
            result = ir_simd_evaluate(&action, pointers, 0, 0, 0, value) ? IROPT_CONSTANT : IROPT_OVERDEFINED;
        }
    }
    else if (op == IR_INTRINSIC && f->c[i] == BUSTER_IR_INTRINSIC_BITSHUFFLE)
    {
        // A bit shuffle into a mask (#1840), folded by the model once both vectors are constant.
        const uint8_t left = work->states[a];
        const uint8_t right = work->states[b];
        result = left == IROPT_OVERDEFINED || right == IROPT_OVERDEFINED ? IROPT_OVERDEFINED : left == IROPT_UNKNOWN || right == IROPT_UNKNOWN ? IROPT_UNKNOWN : IROPT_CONSTANT;
        if (result == IROPT_CONSTANT)
        {
            const IrSimdValue operands[2] = { ir_optimize_simd_value(work, a), ir_optimize_simd_value(work, b) };
            const IrSimdValue* pointers[3] = { &operands[0], &operands[1], 0 };
            const IrSimdShape shape = ir_simd_shape(f->type[a]);
            const IrSimdAction action = { .operation = IR_SIMD_BITSHUFFLE, .result = ir_simd_shape(f->type[i]), .operands = { shape, shape, IR_SIMD_NONE } };
            result = ir_simd_evaluate(&action, pointers, 0, 0, 0, value) ? IROPT_CONSTANT : IROPT_OVERDEFINED;
        }
    }
    else if (op == IR_INTRINSIC && (f->c[i] == BUSTER_IR_INTRINSIC_AES || f->c[i] == BUSTER_IR_INTRINSIC_QUADWORD_OP || f->c[i] == BUSTER_IR_INTRINSIC_PAIRWISE))
    {
        // An AES round, a quadword operation (#1840) or a pairwise one (#2780), folded by the model once both operands are
        // constant.
        const uint8_t left = work->states[a];
        const uint8_t right = work->states[b];
        result = left == IROPT_OVERDEFINED || right == IROPT_OVERDEFINED ? IROPT_OVERDEFINED : left == IROPT_UNKNOWN || right == IROPT_UNKNOWN ? IROPT_UNKNOWN : IROPT_CONSTANT;
        if (result == IROPT_CONSTANT)
        {
            const IrSimdValue operands[2] = { ir_optimize_simd_value(work, a), ir_optimize_simd_value(work, b) };
            const IrSimdValue* pointers[3] = { &operands[0], &operands[1], 0 };
            const IrSimdShape shape = ir_simd_shape(f->type[i]);
            const IrSimdAction action = {
                .operation = f->c[i] == BUSTER_IR_INTRINSIC_AES ? IR_SIMD_AES : f->c[i] == BUSTER_IR_INTRINSIC_QUADWORD_OP ? IR_SIMD_QUADWORD_OP : IR_SIMD_PAIRWISE,
                .result = shape,
                .operands = { shape, shape, IR_SIMD_NONE },
                .index = f->flags[i],
            };
            result = ir_simd_evaluate(&action, pointers, 0, 0, 0, value) ? IROPT_CONSTANT : IROPT_OVERDEFINED;
        }
    }
    else if (op == IR_INTRINSIC && ir_intrinsic_ternary(f->c[i]))
    {
        // A permute of two tables, a bitwise function of three vectors, a compress, an expand, a funnel shift (#1840) or a dot
        // product (#2780), its third operand in the extra array, folded by the model as the others.
        const uint32_t third = ir_intrinsic_third(f, i);
        const uint8_t states[3] = { work->states[a], work->states[b], work->states[third] };
        const bool over = states[0] == IROPT_OVERDEFINED || states[1] == IROPT_OVERDEFINED || states[2] == IROPT_OVERDEFINED;
        const bool unknown = states[0] == IROPT_UNKNOWN || states[1] == IROPT_UNKNOWN || states[2] == IROPT_UNKNOWN;
        result = over ? IROPT_OVERDEFINED : unknown ? IROPT_UNKNOWN : IROPT_CONSTANT;
        if (result == IROPT_CONSTANT)
        {
            const IrSimdValue operands[3] = { ir_optimize_simd_value(work, a), ir_optimize_simd_value(work, b), ir_optimize_simd_value(work, third) };
            const IrSimdValue* pointers[3] = { &operands[0], &operands[1], &operands[2] };
            static const uint8_t operations[] = { IR_SIMD_PERMUTE2, IR_SIMD_TERNLOG, IR_SIMD_COMPRESS, IR_SIMD_EXPAND, IR_SIMD_FUNNEL, IR_SIMD_DOT };
            const IrSimdAction action = {
                .operation = (IrSimdOperation)operations[ir_intrinsic_kind(f->c[i]) - BUSTER_IR_INTRINSIC_TERNARY],
                .result = ir_simd_shape(f->type[i]),
                .operands = { ir_simd_shape(f->type[a]), ir_simd_shape(f->type[b]), ir_simd_shape(f->type[third]) },
                .index = f->flags[i],
            };
            result = ir_simd_evaluate(&action, pointers, 0, 0, 0, value) ? IROPT_CONSTANT : IROPT_OVERDEFINED;
        }
    }
    else if (op == IR_COPY || op == IR_BITCAST)
    {
        result = work->states[a];
        if (result == IROPT_CONSTANT)
        {
            *value = ir_optimize_simd_value(work, a);
        }
    }
    else if (op == IR_PHI)
    {
        result = IROPT_UNKNOWN;
        uint32_t incoming = 0;
        for (; incoming < b && result != IROPT_OVERDEFINED; incoming += 1)
        {
            const uint32_t predecessor = f->extra[a + incoming * 2];
            const uint32_t source = f->extra[a + incoming * 2 + 1];
            const uint32_t edge = ir_optimize_edge(&work->cfg, predecessor, work->cfg.instruction_blocks[i]);
            if (work->edges[edge] != 0)
            {
                const IrSimdValue incoming_value = ir_optimize_simd_value(work, source);
                result = ir_optimize_simd_meet(result, value, work->states[source], &incoming_value, value);
            }
        }
        *examined += incoming;
    }
    else if (op == IR_SELECT)
    {
        if (work->states[a] == IROPT_CONSTANT)
        {
            const uint32_t source = work->values[a].low != 0 ? b : f->c[i];
            result = work->states[source];
            if (result == IROPT_CONSTANT)
            {
                *value = ir_optimize_simd_value(work, source);
            }
        }
        else
        {
            const IrSimdValue left = ir_optimize_simd_value(work, b);
            const IrSimdValue right = ir_optimize_simd_value(work, f->c[i]);
            if (work->states[b] == IROPT_CONSTANT && work->states[f->c[i]] == IROPT_CONSTANT && memcmp(&left, &right, sizeof(left)) == 0)
            {
                result = IROPT_CONSTANT;
                *value = left;
            }
            else if (work->states[a] == IROPT_UNKNOWN)
            {
                result = IROPT_UNKNOWN;
            }
        }
    }
    else if (op == IR_ADD || op == IR_SUB || op == IR_MUL || op == IR_AND || op == IR_OR || op == IR_XOR || op == IR_NOT ||
             op == IR_SHL || op == IR_LSHR || op == IR_ASHR || op == IR_FADD || op == IR_FSUB || op == IR_FMUL || op == IR_FDIV ||
             op == IR_FMA || op == IR_SITOFP || op == IR_UITOFP || op == IR_FPTOSI || op == IR_FPTOUI || op == IR_VCMP || op == IR_VSELECT)
    {
        const uint32_t mask = ir_value_mask(f, i);
        const uint32_t ids[3] = { a, b, f->c[i] };
        IrSimdValue operands[3] = { 0 };
        bool unknown = false;
        bool overdefined = false;
        for (uint32_t operand = 0; operand < 3; operand += 1)
        {
            if ((mask & (1u << operand)) != 0)
            {
                const uint32_t id = ids[operand];
                unknown = unknown || work->states[id] == IROPT_UNKNOWN;
                overdefined = overdefined || work->states[id] == IROPT_OVERDEFINED;
                if (work->states[id] == IROPT_CONSTANT)
                {
                    operands[operand] = ir_optimize_simd_value(work, id);
                }
            }
        }
        if (!overdefined)
        {
            result = unknown ? IROPT_UNKNOWN : ir_optimize_simd_fold(f, i, operands, value) ? IROPT_CONSTANT : IROPT_OVERDEFINED;
        }
    }
    return result;
}

static bool ir_optimize_simd_visit(IrOptimizeWork* work, uint32_t i, bool queue)
{
    bool changed = false;
    if (ir_optimize_simd_storage(work))
    {
        IrSimdValue value = { 0 };
        const uint8_t state = ir_optimize_simd_transfer(work, i, &value, &work->statistics.sccp_phi_incoming);
        if (ir_vector_type(work->function->type[i]))
        {
            IrSimdValue* const current = work->vector_values + work->vector_indices[i];
            IrSimdValue combined = { 0 };
            const uint8_t next = ir_optimize_simd_meet(work->states[i], current, state, &value, &combined);
            changed = next != work->states[i];
            if (changed)
            {
                work->states[i] = next;
                *current = next == IROPT_CONSTANT ? combined : (IrSimdValue){ 0 };
                if (queue)
                {
                    ir_optimize_enqueue_users(work, i);
                }
            }
        }
        else
        {
            const IrConstant scalar = { .low = value.words[0], .high = value.words[1] };
            changed = ir_optimize_publish(work, i, state, scalar, queue);
        }
    }
    return changed;
}
