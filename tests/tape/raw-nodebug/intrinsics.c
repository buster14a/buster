// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A piped compile (--tape-pipe) numbers identifiers apart from a plain -c, and the tape front kept which of the
// headers' DEFAULT_FN_ATTRS* macros name nodebug by them, a no found while a #define was still unread included: the
// two deferred different intrinsics and wrote their symbols and code in different orders (#4748).
#include <immintrin.h>
#include <stdint.h>

static float twice(float x)
{
    return x * 2.0f;
}

float scalar(float x)
{
    const __m128 v = _mm_set_ss(twice(x));
    return _mm_cvtss_f32(_mm_add_ss(v, _mm_set1_ps(1.0f)));
}

static uint64_t special(const char* text, uint32_t count)
{
    const __mmask64 live = _bzhi_u64(~UINT64_C(0), count);
    const __m512i bytes = _mm512_maskz_loadu_epi8(live, text);
    const __m512i table = _mm512_set_epi64(0, 0, 0, INT64_C(0x0000000101000001), 0, 0, INT64_C(0x0000010000010100), INT64_C(0x01));
    const __mmask64 low = _mm512_cmplt_epu8_mask(bytes, _mm512_set1_epi8(64));
    const __mmask64 hit = _mm512_mask_test_epi8_mask(low, _mm512_permutexvar_epi8(bytes, table), _mm512_set1_epi8(1));
    return (uint64_t)((hit | _mm512_cmpeq_epi8_mask(bytes, _mm512_set1_epi8('\\'))) & live);
}

uint64_t vector(const char* text, uint32_t count)
{
    return special(text, count);
}
