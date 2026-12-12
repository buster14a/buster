// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #3817: vector compound literals filled whole at their `{`: every element `0` (or fewer listed, 0LL, 0.0f, 0.0, an
// int's 0 in a floating vector), or one automatic object of the element's type listed once for each element, at 16,
// 32 and 64 bytes and every element size, as the intrinsic headers' _mm512_setzero_si512 and _mm512_set1_epi32 write
// them; and the lists that aren't (a lane short, another name, a wider type's object, a volatile one, a static one, a
// zero among names), whose elements are stored one by one. Each literal is used as a value, an operand, an argument
// and an object whose address is taken. run's value is clang -O0's at each -march (x86-64-v4's has the headers' sets).

#include <stdint.h>
#if defined(__AVX512F__) && defined(__AVX512BW__)
#include <immintrin.h>
#endif

typedef int8_t v16qi __attribute__((vector_size(16)));
typedef int16_t v8hi __attribute__((vector_size(16)));
typedef int32_t v4si __attribute__((vector_size(16)));
typedef int64_t v2di __attribute__((vector_size(16)));
typedef float v4sf __attribute__((vector_size(16)));
typedef double v2df __attribute__((vector_size(16)));
typedef int8_t v32qi __attribute__((vector_size(32)));
typedef int16_t v16hi __attribute__((vector_size(32)));
typedef int32_t v8si __attribute__((vector_size(32)));
typedef int64_t v4di __attribute__((vector_size(32)));
typedef float v8sf __attribute__((vector_size(32)));
typedef double v4df __attribute__((vector_size(32)));
typedef int8_t v64qi __attribute__((vector_size(64)));
typedef int16_t v32hi __attribute__((vector_size(64)));
typedef int32_t v16si __attribute__((vector_size(64)));
typedef int64_t v8di __attribute__((vector_size(64)));
typedef float v16sf __attribute__((vector_size(64)));
typedef double v8df __attribute__((vector_size(64)));

static uint64_t hash = 1469598103934665603u;
static int32_t global_word = 9;

// The bytes of an object folded into the hash, with the place it was mixed at.
static void mix(const void* p, uint32_t size, uint32_t place)
{
    const uint8_t* bytes = (const uint8_t*)p;
    for (uint32_t i = 0; i < size; i += 1)
    {
        hash = (hash ^ bytes[i]) * 1099511628211u;
    }
    hash = (hash ^ place) * 1099511628211u;
}

static void zeros(void)
{
    v16qi a = (v16qi){ 0 };
    v4si b = (v4si){ 0, 0, 0, 0 };
    v2di c = (v2di){ 0LL, 0LL };
    v4sf d = (v4sf){ 0.0f, 0.0f, 0.0f, 0.0f };
    v8si e = (v8si){ 0, 0, 0, 0, 0, 0, 0, 0 };
    v4df f = (v4df){ 0.0, 0.0, 0.0, 0.0, };
    v8sf g = (v8sf){ 0, 0 };
    v16si h = (v16si){ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    v8di i = (v8di){ 0LL, 0LL, 0LL, 0LL, 0LL, 0LL, 0LL, 0LL };
    v16sf j = (v16sf){ 0.0f };
    v8df k = (v8df){ 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
    v64qi l = (v64qi){ '\0', 0 };
    mix(&a, sizeof(a), 1);
    mix(&b, sizeof(b), 2);
    mix(&c, sizeof(c), 3);
    mix(&d, sizeof(d), 4);
    mix(&e, sizeof(e), 5);
    mix(&f, sizeof(f), 6);
    mix(&g, sizeof(g), 7);
    mix(&h, sizeof(h), 8);
    mix(&i, sizeof(i), 9);
    mix(&j, sizeof(j), 10);
    mix(&k, sizeof(k), 11);
    mix(&l, sizeof(l), 12);
}

static void narrow(int8_t c, int16_t s, int32_t w, int64_t q, float f, double d)
{
    const int32_t kept = w * 3;
    v16qi a = (v16qi){ c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c };
    v8hi b = (v8hi){ s, s, s, s, s, s, s, s };
    v4si e = (v4si){ w, w, w, w, };
    v2di g = (v2di){ q, q };
    v4sf h = (v4sf){ f, f, f, f };
    v2df i = (v2df){ d, d };
    v4si j = (v4si){ kept, kept, kept, kept };
    mix(&a, sizeof(a), 20);
    mix(&b, sizeof(b), 21);
    mix(&e, sizeof(e), 22);
    mix(&g, sizeof(g), 23);
    mix(&h, sizeof(h), 24);
    mix(&i, sizeof(i), 25);
    mix(&j, sizeof(j), 26);
}

static void middle(int8_t c, int16_t s, int32_t w, int64_t q, float f, double d)
{
    v32qi a = (v32qi){ c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c };
    v16hi b = (v16hi){ s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s };
    v8si e = (v8si){ w, w, w, w, w, w, w, w };
    v4di g = (v4di){ q, q, q, q };
    v8sf h = (v8sf){ f, f, f, f, f, f, f, f };
    v4df i = (v4df){ d, d, d, d };
    mix(&a, sizeof(a), 30);
    mix(&b, sizeof(b), 31);
    mix(&e, sizeof(e), 32);
    mix(&g, sizeof(g), 33);
    mix(&h, sizeof(h), 34);
    mix(&i, sizeof(i), 35);
}

static void wide(int8_t c, int16_t s, int32_t w, int64_t q, float f, double d)
{
    v64qi a = (v64qi){ c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c,
                       c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c };
    v32hi b = (v32hi){ s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s };
    v16si e = (v16si){ w, w, w, w, w, w, w, w, w, w, w, w, w, w, w, w };
    v8di g = (v8di){ q, q, q, q, q, q, q, q };
    v16sf h = (v16sf){ f, f, f, f, f, f, f, f, f, f, f, f, f, f, f, f };
    v8df i = (v8df){ d, d, d, d, d, d, d, d };
    mix(&a, sizeof(a), 40);
    mix(&b, sizeof(b), 41);
    mix(&e, sizeof(e), 42);
    mix(&g, sizeof(g), 43);
    mix(&h, sizeof(h), 44);
    mix(&i, sizeof(i), 45);
}

// Lists that aren't one name's, or whose name isn't one an element reads alone: their elements stored one by one.
static void others(int32_t w, int32_t y, int64_t q)
{
    volatile int32_t moving = w + 1;
    static int32_t kept = 5;
    v4si a = (v4si){ w, w, w };
    v4si b = (v4si){ w, y, w, w };
    v4si c = (v4si){ (int32_t)q, (int32_t)q, (int32_t)q, (int32_t)q };
    v4si d = (v4si){ moving, moving, moving, moving };
    v4si e = (v4si){ kept, kept, kept, kept };
    v4si f = (v4si){ global_word, global_word, global_word, global_word };
    v4si g = (v4si){ 0, w, 0, 0 };
    v4si h = (v4si){ w, w, w, (w) };
    v4si i = (v4si){ 1, 1, 1, 1 };
    mix(&a, sizeof(a), 50);
    mix(&b, sizeof(b), 51);
    mix(&c, sizeof(c), 52);
    mix(&d, sizeof(d), 53);
    mix(&e, sizeof(e), 54);
    mix(&f, sizeof(f), 55);
    mix(&g, sizeof(g), 56);
    mix(&h, sizeof(h), 57);
    mix(&i, sizeof(i), 58);
}

static int32_t lane_sum(const v4si* v)
{
    return (*v)[0] + (*v)[1] + (*v)[2] + (*v)[3];
}

// A literal as an operand, an argument, and an object written through its address.
static void uses(int32_t w, int32_t y)
{
    int32_t* const p = (int32_t*)&(v4si){ w, w, w, w };
    p[2] += 7;
    mix(p, 16, 60);
    const v4si sum = (v4si){ w, w, w, w } + (v4si){ y, y, y, y } * (v4si){ 0 };
    mix(&sum, sizeof(sum), 61);
    const int32_t lanes = lane_sum(&(v4si){ y, y, y, y });
    mix(&lanes, sizeof(lanes), 62);
    const int32_t size = (int32_t)sizeof((v8si){ w, w, w, w, w, w, w, w });
    mix(&size, sizeof(size), 64);
}

#if defined(__AVX512F__) && defined(__AVX512BW__)
// The headers' sets, with the operations of the compiler's own sources.
static void intrinsics(int32_t w, int64_t q, int8_t c, int16_t s)
{
    uint8_t out[64];
    const __m512i a = _mm512_add_epi32(_mm512_set1_epi32(w), _mm512_setzero_si512());
    const __m512i b = _mm512_xor_si512(_mm512_set1_epi64(q), _mm512_set1_epi8(c));
    const __m512i d = _mm512_sub_epi16(_mm512_set1_epi16(s), b);
    _mm512_storeu_si512(out, a);
    mix(out, 64, 70);
    _mm512_storeu_si512(out, d);
    mix(out, 64, 71);
    const __mmask64 m = _mm512_cmpeq_epi8_mask(_mm512_set1_epi8(c), _mm512_setzero_si512());
    mix(&m, sizeof(m), 72);
    _mm256_storeu_si256((__m256i*)out, _mm256_setzero_si256());
    _mm_storeu_si128((__m128i*)(out + 32), _mm_setzero_si128());
    mix(out, 48, 73);
}
#endif

long run(long x)
{
    const int32_t w = (int32_t)(x * 2654435761);
    const int64_t q = x * INT64_C(-7046029254386353131);
    zeros();
    narrow((int8_t)(x * 37), (int16_t)(x * 4099), w, q, (float)x * 1.5f, (double)x / 3.0);
    middle((int8_t)(x * 41), (int16_t)(x * 4111), w + 1, q + 1, (float)x * -2.25f, (double)x / 7.0);
    wide((int8_t)(x * 43), (int16_t)(x * 4127), w + 2, q + 2, (float)x * 0.75f, (double)x / 11.0);
    others(w, w ^ 5, q);
    uses(w, (int32_t)x);
#if defined(__AVX512F__) && defined(__AVX512BW__)
    intrinsics(w, q, (int8_t)x, (int16_t)(x * 3));
#endif
    return (long)hash;
}
