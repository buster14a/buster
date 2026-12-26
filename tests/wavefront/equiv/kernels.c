// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Vector operations in two versions, for wf_equiv pair: what the AVX-512 instruction does, and the same for AVX2, as the engine's vector layer
// needs it (docs/hosts.md). Those with _bad at the end have a mistake that such a version could have, and must differ (kernels.tsv).
#include <immintrin.h>
#include <stdint.h>

#ifdef __AVX512BW__
#define KERNEL(name, parameters, first, ...) void name parameters { first; }
#define NUMBER(name, parameters, first, ...) uint64_t name parameters { return first; }
#else
#define KERNEL(name, parameters, first, ...) void name parameters { __VA_ARGS__ }
#define NUMBER(name, parameters, first, ...) uint64_t name parameters { __VA_ARGS__ }
#endif
#define UNROLLED _Pragma("clang loop unroll(full)")

typedef uint8_t Bytes __attribute__((vector_size(64), aligned(1), may_alias));
typedef uint16_t Words __attribute__((vector_size(64), aligned(1), may_alias));
typedef uint32_t Longs __attribute__((vector_size(64), aligned(1), may_alias));
typedef int32_t Signed __attribute__((vector_size(64), aligned(1), may_alias));
#define Z(p) _mm512_loadu_si512(p)
#define PUT(p, v) _mm512_storeu_si512(p, v)
#define AS(T, p) (*(const T*)(p))
#define LOW(p) _mm256_loadu_si256((const void*)(p))
#define HIGH(p) _mm256_loadu_si256((const void*)((const char*)(p) + 32))
#define BOTH(p, low, high) { const __m256i l_ = (__m256i)(low), h_ = (__m256i)(high); _mm256_storeu_si256((void*)(p), l_); _mm256_storeu_si256((void*)((char*)(p) + 32), h_); }
#define PART(p, k) _mm_loadu_si128((const __m128i*)(p) + (k))

// A byte of ones for each bit of a mask, and back.
static inline __m256i spread(uint64_t k)
{
    const __m256i order = _mm256_setr_epi8(0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3);
    const __m256i bits = _mm256_set1_epi64x((long long)0x8040201008040201);
    return _mm256_cmpeq_epi8(_mm256_and_si256(_mm256_shuffle_epi8(_mm256_set1_epi32((int)k), order), bits), bits);
}

static inline uint64_t join(__m256i low, __m256i high)
{
    return (uint32_t)_mm256_movemask_epi8(low) | (uint64_t)(uint32_t)_mm256_movemask_epi8(high) << 32;
}

static inline __m256i spread_longs(uint32_t k)
{
    const __m256i bits = _mm256_setr_epi32(1, 2, 4, 8, 16, 32, 64, 128);
    return _mm256_cmpeq_epi32(_mm256_and_si256(_mm256_set1_epi32((int)k), bits), bits);
}

// Comparisons
NUMBER(equal_bytes, (const uint8_t* a, const uint8_t* b), _mm512_cmpeq_epi8_mask(Z(a), Z(b)), return join(_mm256_cmpeq_epi8(LOW(a), LOW(b)), _mm256_cmpeq_epi8(HIGH(a), HIGH(b)));)
NUMBER(below_bytes, (const uint8_t* a, const uint8_t* b), _mm512_cmplt_epu8_mask(Z(a), Z(b)), const Bytes m = (Bytes)(AS(Bytes, a) < AS(Bytes, b)); return join(LOW(&m), HIGH(&m));)
NUMBER(below_bytes_bad, (const uint8_t* a, const uint8_t* b), _mm512_cmplt_epu8_mask(Z(a), Z(b)), return join(_mm256_cmpgt_epi8(LOW(b), LOW(a)), _mm256_cmpgt_epi8(HIGH(b), HIGH(a)));) // with a sign
NUMBER(greater_words, (const uint8_t* a, const uint8_t* b), _mm512_cmpgt_epi16_mask(Z(a), Z(b)),
    const __m256i m = _mm256_packs_epi16(_mm256_cmpgt_epi16(LOW(a), LOW(b)), _mm256_cmpgt_epi16(HIGH(a), HIGH(b)));
    return (uint32_t)_mm256_movemask_epi8(_mm256_permute4x64_epi64(m, 0xD8));)

// Lanes chosen by a mask
KERNEL(blend, (uint8_t* o, const uint8_t* a, const uint8_t* b, uint64_t k), PUT(o, _mm512_mask_blend_epi8(k, Z(a), Z(b))),
    BOTH(o, _mm256_blendv_epi8(LOW(a), LOW(b), spread(k)), _mm256_blendv_epi8(HIGH(a), HIGH(b), spread(k >> 32))))
KERNEL(blend_halves_bad, (uint8_t* o, const uint8_t* a, const uint8_t* b, uint64_t k), PUT(o, _mm512_mask_blend_epi8(k, Z(a), Z(b))),
    BOTH(o, _mm256_blendv_epi8(LOW(a), LOW(b), spread(k >> 32)), _mm256_blendv_epi8(HIGH(a), HIGH(b), spread(k))))
KERNEL(keep, (uint8_t* o, const uint8_t* a, uint64_t k), PUT(o, _mm512_maskz_mov_epi8(k, Z(a))), BOTH(o, _mm256_and_si256(LOW(a), spread(k)), _mm256_and_si256(HIGH(a), spread(k >> 32))))
KERNEL(ones, (uint8_t* o, uint64_t k), PUT(o, _mm512_movm_epi8(k)), BOTH(o, spread(k), spread(k >> 32)))

// Lanes of their own
KERNEL(shift_words, (uint8_t* o, const uint8_t* a, const uint8_t* b), PUT(o, _mm512_sllv_epi16(Z(a), Z(b))),
    const Words n = AS(Words, b); *(Words*)o = (AS(Words, a) << (n & 15)) & (Words)(n < 16);)
KERNEL(shift_words_bad, (uint8_t* o, const uint8_t* a, const uint8_t* b), PUT(o, _mm512_sllv_epi16(Z(a), Z(b))), *(Words*)o = AS(Words, a) << (AS(Words, b) & 15);) // 0 from 16 on
KERNEL(shift_signed, (uint8_t* o, const uint8_t* a, uint32_t n), PUT(o, _mm512_sra_epi32(Z(a), _mm_cvtsi32_si128((int)n))), *(Signed*)o = AS(Signed, a) >> (int)(n < 32 ? n : 31);)
KERNEL(shift_signed_bad, (uint8_t* o, const uint8_t* a, uint32_t n), PUT(o, _mm512_sra_epi32(Z(a), _mm_cvtsi32_si128((int)n))), *(Signed*)o = n < 32 ? AS(Signed, a) >> (int)n : (Signed){ 0 };)
KERNEL(rotate, (uint8_t* o, const uint8_t* a, const uint8_t* b), PUT(o, _mm512_rolv_epi32(Z(a), Z(b))), const Longs x = AS(Longs, a), n = AS(Longs, b) & 31; *(Longs*)o = x << n | x >> (-n & 31);)
KERNEL(count_bits, (uint8_t* o, const uint8_t* a), PUT(o, _mm512_popcnt_epi8(Z(a))),
    const __m256i t = _mm256_setr_epi8(0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4, 0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4), four = _mm256_set1_epi8(15), x = LOW(a), y = HIGH(a);
    BOTH(o, _mm256_add_epi8(_mm256_shuffle_epi8(t, _mm256_and_si256(x, four)), _mm256_shuffle_epi8(t, _mm256_and_si256(_mm256_srli_epi16(x, 4), four))),
         _mm256_add_epi8(_mm256_shuffle_epi8(t, _mm256_and_si256(y, four)), _mm256_shuffle_epi8(t, _mm256_and_si256(_mm256_srli_epi16(y, 4), four)))))
KERNEL(subtract_clamped, (uint8_t* o, const uint8_t* a, const uint8_t* b), PUT(o, _mm512_subs_epu8(Z(a), Z(b))), BOTH(o, _mm256_subs_epu8(LOW(a), LOW(b)), _mm256_subs_epu8(HIGH(a), HIGH(b))))
KERNEL(choose_bits, (uint8_t* o, const uint8_t* a, const uint8_t* b, const uint8_t* c), PUT(o, _mm512_ternarylogic_epi32(Z(a), Z(b), Z(c), 0xCA)),
    const Bytes x = AS(Bytes, a); *(Bytes*)o = (x & AS(Bytes, b)) | (~x & AS(Bytes, c));)
KERNEL(encrypt, (uint8_t* o, const uint8_t* a, const uint8_t* b), PUT(o, _mm512_aesenc_epi128(Z(a), Z(b))),
    __m128i r[4]; for (int i = 0; i < 4; i++) r[i] = _mm_aesenc_si128(PART(a, i), PART(b, i)); __builtin_memcpy(o, r, 64);)
KERNEL(encrypt_bad, (uint8_t* o, const uint8_t* a, const uint8_t* b), PUT(o, _mm512_aesenc_epi128(Z(a), Z(b))), // the last round for the last part
    __m128i r[4]; for (int i = 0; i < 4; i++) r[i] = i < 3 ? _mm_aesenc_si128(PART(a, i), PART(b, i)) : _mm_aesenclast_si128(PART(a, i), PART(b, i)); __builtin_memcpy(o, r, 64);)

// Lanes that move
#define PICK(a, i) _mm256_blendv_ps(_mm256_permutevar8x32_ps((__m256)LOW(a), i), _mm256_permutevar8x32_ps((__m256)HIGH(a), i), (__m256)_mm256_slli_epi32(i, 28))
KERNEL(permute_longs, (uint8_t* o, const uint8_t* a, const uint8_t* b), PUT(o, _mm512_permutexvar_epi32(Z(b), Z(a))), BOTH(o, PICK(a, LOW(b)), PICK(a, HIGH(b))))
KERNEL(permute_longs_bad, (uint8_t* o, const uint8_t* a, const uint8_t* b), PUT(o, _mm512_permutexvar_epi32(Z(b), Z(a))), // without the index's bit 3
    BOTH(o, _mm256_permutevar8x32_epi32(LOW(a), LOW(b)), _mm256_permutevar8x32_epi32(LOW(a), HIGH(b))))
static inline void permute(const uint8_t* a, const uint8_t* b, __m256i r[2])
{
    __m256i t[4];
    for (int i = 0; i < 4; i++) t[i] = _mm256_broadcastsi128_si256(PART(a, i));
    for (int h = 0; h < 2; h++)
    {
        const __m256i i = h == 0 ? LOW(b) : HIGH(b), in = _mm256_and_si256(i, _mm256_set1_epi8(15)), four = _mm256_slli_epi16(i, 3);
        const __m256i x = _mm256_blendv_epi8(_mm256_shuffle_epi8(t[0], in), _mm256_shuffle_epi8(t[1], in), four), y = _mm256_blendv_epi8(_mm256_shuffle_epi8(t[2], in), _mm256_shuffle_epi8(t[3], in), four);
        r[h] = _mm256_blendv_epi8(x, y, _mm256_slli_epi16(i, 2));
    }
}
KERNEL(permute_bytes, (uint8_t* o, const uint8_t* a, const uint8_t* b), PUT(o, _mm512_permutexvar_epi8(Z(b), Z(a))), __m256i r[2]; permute(a, b, r); BOTH(o, r[0], r[1]))
KERNEL(permute_masked, (uint8_t* o, const uint8_t* a, const uint8_t* b, uint64_t k), PUT(o, _mm512_maskz_permutexvar_epi8(k, Z(b), Z(a))),
    __m256i r[2]; permute(a, b, r); BOTH(o, _mm256_and_si256(r[0], spread(k)), _mm256_and_si256(r[1], spread(k >> 32))))
KERNEL(narrow, (uint8_t* o, const uint8_t* a), _mm256_storeu_si256((void*)o, _mm512_cvtepi16_epi8(Z(a))),
    const __m256i low = _mm256_set1_epi16(255); _mm256_storeu_si256((void*)o, _mm256_permute4x64_epi64(_mm256_packus_epi16(_mm256_and_si256(LOW(a), low), _mm256_and_si256(HIGH(a), low)), 0xD8));)
KERNEL(narrow_bad, (uint8_t* o, const uint8_t* a), _mm256_storeu_si256((void*)o, _mm512_cvtepi16_epi8(Z(a))), // packs in halves of 128 bits
    const __m256i low = _mm256_set1_epi16(255); _mm256_storeu_si256((void*)o, _mm256_packus_epi16(_mm256_and_si256(LOW(a), low), _mm256_and_si256(HIGH(a), low)));)
KERNEL(widen, (uint8_t* o, const uint8_t* a), PUT(o, _mm512_cvtepu8_epi16(LOW(a))), BOTH(o, _mm256_cvtepu8_epi16(PART(a, 0)), _mm256_cvtepu8_epi16(PART(a, 1))))
KERNEL(align, (uint8_t* o, const uint8_t* a, const uint8_t* b), PUT(o, _mm512_alignr_epi8(Z(a), Z(b), 5)), BOTH(o, _mm256_alignr_epi8(LOW(a), LOW(b), 5), _mm256_alignr_epi8(HIGH(a), HIGH(b), 5)))
KERNEL(compress, (uint8_t* o, const uint8_t* a, uint32_t k), PUT(o, _mm512_maskz_compress_epi32((__mmask16)k, Z(a))),
    const uint64_t which = _pext_u64(0xFEDCBA9876543210, _pdep_u64(k & 0xFFFF, 0x1111111111111111) * 15); const uint32_t n = (uint32_t)__builtin_popcount(k & 0xFFFF);
    uint32_t t[16]; uint32_t r[16]; __builtin_memcpy(t, a, 64);
    UNROLLED for (uint32_t i = 0; i < 16; i++) r[i] = i < n ? t[which >> (4 * i) & 15] : 0;
    __builtin_memcpy(o, r, 64);)
KERNEL(expand, (uint8_t* o, const uint8_t* a, uint32_t k), PUT(o, _mm512_maskz_expand_epi64((__mmask8)k, Z(a))),
    uint64_t t[8]; uint64_t r[8]; __builtin_memcpy(t, a, 64);
    UNROLLED for (uint32_t i = 0; i < 8; i++) r[i] = (k >> i & 1) != 0 ? t[__builtin_popcount(k & ((1u << i) - 1))] : 0;
    __builtin_memcpy(o, r, 64);)
KERNEL(expand_bad, (uint8_t* o, const uint8_t* a, uint32_t k), PUT(o, _mm512_maskz_expand_epi64((__mmask8)k, Z(a))), // the first lane for one pair of bits
    uint64_t t[8]; uint64_t r[8]; __builtin_memcpy(t, a, 64);
    UNROLLED for (uint32_t i = 0; i < 8; i++) r[i] = (k >> i & 1) != 0 ? t[__builtin_popcount(k & ((1u << i) - 1)) + (i == 0 && (k & 0x81) == 0x81)] : 0;
    __builtin_memcpy(o, r, 64);)

// Memory: a load may use no page that the instruction wouldn't, and a store writes the chosen bytes alone.
KERNEL(gather, (uint8_t* o, const uint8_t* i, const int* p), PUT(o, _mm512_i32gather_epi32(Z(i), p, 4)), BOTH(o, _mm256_i32gather_epi32(p, LOW(i), 4), _mm256_i32gather_epi32(p, HIGH(i), 4)))
KERNEL(load_longs, (uint8_t* o, const uint8_t* p, uint32_t k), PUT(o, _mm512_maskz_loadu_epi32((__mmask16)k, p)),
    BOTH(o, _mm256_maskload_epi32((const int*)p, spread_longs(k)), _mm256_maskload_epi32((const int*)p + 8, spread_longs(k >> 8))))
KERNEL(store_longs, (uint8_t* p, const uint8_t* a, uint32_t k), _mm512_mask_storeu_epi32(p, (__mmask16)k, Z(a)),
    const __m256i x = LOW(a), y = HIGH(a); _mm256_maskstore_epi32((int*)p, spread_longs(k), x); _mm256_maskstore_epi32((int*)p + 8, spread_longs(k >> 8), y);)
KERNEL(store_back_bad, (uint8_t* p, const uint8_t* a, uint64_t k), _mm512_mask_storeu_epi8(p, k, Z(a)), // writes back what was there
    BOTH(p, _mm256_blendv_epi8(LOW(p), LOW(a), spread(k)), _mm256_blendv_epi8(HIGH(p), HIGH(a), spread(k >> 32))))
KERNEL(load_bytes, (uint8_t* o, const uint8_t* p, uint64_t k), PUT(o, _mm512_maskz_loadu_epi8(k, p)),
    __m256i low = _mm256_setzero_si256(); __m256i high = low;
    if (k != 0)
    {
        const uintptr_t at = (uintptr_t)p, first = at + (uint32_t)__builtin_ctzll(k), last = at + 63 - (uint32_t)__builtin_clzll(k);
        if (at >> 12 == first >> 12 && (at + 63) >> 12 == last >> 12)
        {
            low = _mm256_and_si256(LOW(p), spread(k));
            high = _mm256_and_si256(HIGH(p), spread(k >> 32));
        }
        else
        {
            uint8_t t[64] = { 0 };
            for (; k != 0; k &= k - 1) t[__builtin_ctzll(k)] = p[__builtin_ctzll(k)];
            low = LOW(t);
            high = HIGH(t);
        }
    }
    BOTH(o, low, high))
KERNEL(load_whole_bad, (uint8_t* o, const uint8_t* p, uint64_t k), PUT(o, _mm512_maskz_loadu_epi8(k, p)), // the mask may choose none of the second page
    BOTH(o, _mm256_and_si256(LOW(p), spread(k)), _mm256_and_si256(HIGH(p), spread(k >> 32))))
KERNEL(load_empty_bad, (uint8_t* o, const uint8_t* p, uint64_t k), PUT(o, _mm512_maskz_loadu_epi8(k, p)), // and none at all
    __m256i low = _mm256_setzero_si256(); __m256i high = low;
    if (((uintptr_t)p & 4095) <= 4096 - 64) { low = _mm256_and_si256(LOW(p), spread(k)); high = _mm256_and_si256(HIGH(p), spread(k >> 32)); }
    BOTH(o, low, high))
KERNEL(load_edge_bad, (uint8_t* o, const uint8_t* p, uint64_t k), PUT(o, _mm512_maskz_loadu_epi8(k | 1, p)), // one byte may be on the next page
    __m256i low = _mm256_setzero_si256(); __m256i high = low; k |= 1;
    if (((uintptr_t)p & 4095) <= 4096 - 63) { low = _mm256_and_si256(LOW(p), spread(k)); high = _mm256_and_si256(HIGH(p), spread(k >> 32)); }
    BOTH(o, low, high))
KERNEL(copy, (uint8_t* o, const uint8_t* a), PUT(o, Z(a)), BOTH(o, LOW(a), HIGH(a)))
KERNEL(copy_bad, (uint8_t* o, const uint8_t* a), PUT(o, Z(a)), // the output may overlap the second half
    _mm256_storeu_si256((void*)o, LOW(a)); __asm__ volatile("" ::: "memory"); _mm256_storeu_si256((void*)(o + 32), HIGH(a));)

// A table and loops
NUMBER(count_table, (uint32_t x), (uint32_t)__builtin_popcount(x & 255), static const uint8_t t[16] = { 0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4 }; return (uint32_t)(t[x & 15] + t[x >> 4 & 15]);)
NUMBER(count_table_bad, (uint32_t x), (uint32_t)__builtin_popcount(x & 255), static const uint8_t t[16] = { 0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 2, 4 }; return (uint32_t)(t[x & 15] + t[x >> 4 & 15]);)
#define LINES(p) join(_mm256_cmpeq_epi8(LOW(p), _mm256_set1_epi8('\n')), _mm256_cmpeq_epi8(HIGH(p), _mm256_set1_epi8('\n')))
NUMBER(count_lines, (const uint8_t* p, uint64_t n), ({ uint64_t c = 0; for (uint64_t i = 0; i < n; i += 64) c += (uint64_t)__builtin_popcountll(_mm512_cmpeq_epi8_mask(Z(p + i), _mm512_set1_epi8('\n'))); c; }),
    uint64_t c = 0; for (uint64_t i = 0; i < n; i += 64) c += (uint64_t)__builtin_popcountll(LINES(p + i)); return c;)
NUMBER(count_lines_bad, (const uint8_t* p, uint64_t n), ({ uint64_t c = 0; for (uint64_t i = 0; i < n; i += 64) c += (uint64_t)__builtin_popcountll(_mm512_cmpeq_epi8_mask(Z(p + i), _mm512_set1_epi8('\n'))); c; }),
    uint64_t c = 0; for (uint64_t i = 0; i < n; i += 64) c += (uint64_t)__builtin_popcountll(LINES(p + i)) + (i == 128 && *p == 'x'); return c;) // one more in the third turn
