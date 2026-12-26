// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What the inliner (#6090) does and a program's output can't show: the gate reads it from the object.
// - An intrinsic costs no code. Each function comes twice, `wrapped_` with the wrappers of emmintrin.h and `written_` with the vector
//   operators and lists that they stand for. Both must have the same size; that they do the same is inline.c's affair. Lanes that are
//   constants or one value reach the wrappers as arguments. Other always_inline functions cost no code either.
// - What a call's arguments rule out isn't there: a `wrapped_` function of several blocks has the size of what is left of it.
// - No wrapper `_mm` has code of its own, and no function `gone_`: a call through a pointer to one would need it.
// - A call that has to stay one: each function `calls_` must have a call of the one named `kept_`, and each function `through_` its address.
#include <immintrin.h>
#include <setjmp.h>
#include <stddef.h>

typedef __v16qi B;
typedef __v8hi H;
typedef __v4si W;
typedef __v2di Q;
typedef __m128i V;

V wrapped_same_constant(void) { return _mm_set1_epi8('x'); }
V written_same_constant(void) { return (V)(B){ 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x' }; }
V wrapped_constants(void) { return _mm_setr_epi16(1, 2, 3, 4, 5, 6, 7, -8); }
V written_constants(void) { return (V)(H){ 1, 2, 3, 4, 5, 6, 7, -8 }; }
V wrapped_same_byte(char c) { return _mm_set1_epi8(c); }
V written_same_byte(char c) { return (V)(B){ c, c, c, c, c, c, c, c, c, c, c, c, c, c, c, c }; }
V wrapped_same_word(int c) { return _mm_set1_epi32(c); }
V written_same_word(int c) { return (V)(W){ c, c, c, c }; }
V wrapped_same_pair(long long c) { return _mm_set1_epi64x(c); }
V written_same_pair(long long c) { return (V)(Q){ c, c }; }
V wrapped_some_constants(int a, int b) { return _mm_setr_epi32(a, b, 3, 4); }
V written_some_constants(int a, int b) { return (V)(W){ a, b, 3, 4 }; }
V wrapped_zero(void) { return _mm_setzero_si128(); }
V written_zero(void) { return (V)(Q){ 0, 0 }; }
V wrapped_add(V a, V b) { return _mm_add_epi8(a, b); }
V written_add(V a, V b) { return (V)((B)a + (B)b); }
V wrapped_equal(V a, V b) { return _mm_cmpeq_epi8(a, b); }
V written_equal(V a, V b) { return (V)((B)a == (B)b); }
V wrapped_load(const V* p) { return _mm_loadu_si128(p); }
V written_load(const V* p) { return *(const __m128i_u*)p; }
V wrapped_masked(V a) { return _mm_and_si128(a, _mm_set1_epi16(0xff)); }
V written_masked(V a) { return (V)((Q)a & (Q)(H){ 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff }); }
int wrapped_mask(V a, V b) { return _mm_movemask_epi8(_mm_cmpeq_epi8(a, b)); }
int written_mask(V a, V b) { return __builtin_ia32_pmovmskb128((B)((B)a == (B)b)); }

// Functions that aren't inline: their own code is written before their callers are looked at.
static int plain(int x) __attribute__((always_inline));
static int plain(int x) { return x * 3; }
int wrapped_plain(int x) { return plain(x) + 1; }
int written_plain(int x) { return x * 3 + 1; }
__attribute__((always_inline)) int external(int x, int y) { return x - y; }
int wrapped_external(int x) { return external(x, 5); }
int written_external(int x) { return x - 5; }

// A constant argument reaches the body's arithmetic.
static inline __attribute__((always_inline)) unsigned field(unsigned x, int at, int bits) { return (x >> at) & ((1u << bits) - 1u); }
unsigned wrapped_field(unsigned x) { return field(x, 8, 4); }
unsigned written_field(unsigned x) { return (x >> 8) & 15u; }

// No body is too large, as in clang and GCC: neither one of many operations, nor one that takes several of these.
#define STEP(k) x = (x ^ (x >> 15)) * k##u;
#define STEPS STEP(0x2c1b3c6d) STEP(0x297a2d39) STEP(0x4cf5ad43) STEP(0x1b873593) STEP(0x85ebca6b) STEP(0xc2b2ae35) STEP(0xcc9e2d51) STEP(0x7ed55d16)
static inline __attribute__((always_inline)) unsigned large(unsigned x) { STEPS STEPS return x ^ (x >> 17); }
static inline __attribute__((always_inline)) unsigned larger(unsigned x) { x = large(x) + 1u; x = large(x) + 2u; return large(x) + 3u; }
unsigned wrapped_large(unsigned x) { return large(x); }
unsigned written_large(unsigned x) { STEPS STEPS return x ^ (x >> 17); }
unsigned wrapped_larger(unsigned x) { return larger(x); }
unsigned written_larger(unsigned x)
{
    STEPS STEPS x = (x ^ (x >> 17)) + 1u;
    STEPS STEPS x = (x ^ (x >> 17)) + 2u;
    STEPS STEPS return (x ^ (x >> 17)) + 3u;
}
// The wrappers of 32-byte vectors have about 40 rows, since these vectors live in memory (#6125). None may have code of its own.
__attribute__((target("avx2"))) int wide_equal(const __m256i* a, const __m256i* b) { return _mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_loadu_si256(a), _mm256_loadu_si256(b))); }
__attribute__((target("avx2"))) void wide_mix(__m256i* to, __m256i a, __m256i b) { _mm256_storeu_si256(to, _mm256_add_epi32(_mm256_xor_si256(a, b), _mm256_set1_epi32(3))); }

// Loops: each vector is loaded, worked on and stored without a call.
void wrapped_loop(unsigned char* to, const unsigned char* a, const unsigned char* b, size_t n)
{
    const V one = _mm_set1_epi8(1);
    for (size_t i = 0; i < n; i += 16)
    {
        const V x = _mm_loadu_si128((const __m128i_u*)(a + i));
        const V y = _mm_loadu_si128((const __m128i_u*)(b + i));
        _mm_storeu_si128((__m128i_u*)(to + i), _mm_add_epi8(_mm_xor_si128(x, y), one));
    }
}
void written_loop(unsigned char* to, const unsigned char* a, const unsigned char* b, size_t n)
{
    const V one = (V)(B){ 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    for (size_t i = 0; i < n; i += 16)
    {
        const V x = *(const __m128i_u*)(a + i);
        const V y = *(const __m128i_u*)(b + i);
        *(__m128i_u*)(to + i) = (V)((B)((Q)x ^ (Q)y) + (B)one);
    }
}
int wrapped_count(const unsigned char* p, size_t n, unsigned char c)
{
    int r = 0;
    for (size_t i = 0; i < n; i += 16)
    {
        r += __builtin_popcount((unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128((const __m128i_u*)(p + i)), _mm_set1_epi8((char)c))));
    }
    return r;
}
int written_count(const unsigned char* p, size_t n, unsigned char c)
{
    const char k = (char)c;
    int r = 0;
    for (size_t i = 0; i < n; i += 16)
    {
        const B list = { k, k, k, k, k, k, k, k, k, k, k, k, k, k, k, k };
        r += __builtin_popcount((unsigned)__builtin_ia32_pmovmskb128((B)((B)(*(const __m128i_u*)(p + i)) == list)));
    }
    return r;
}

// Bodies of several blocks. A size that counts down is known on the way, so of this one, which is RAD's, two copies are left.
typedef struct { char c[64]; } C64;
typedef struct { char c[32]; } C32;
typedef struct { char c[16]; } C16;
typedef struct { char c[8]; } C8;
typedef struct { char c[4]; } C4;
static inline __attribute__((always_inline)) void move(void* a, const void* b, size_t n)
{
#define MOVE(word, type) word (n >= sizeof(type)) { *(type*)a = *(const type*)b; a = (char*)a + sizeof(type); b = (const char*)b + sizeof(type); n -= sizeof(type); }
    MOVE(while, C64) MOVE(if, C32) MOVE(if, C16) MOVE(if, C8) MOVE(if, int) MOVE(if, short) MOVE(if, char)
}
void wrapped_move(void* a, const void* b) { move(a, b, 24); }
void written_move(void* a, const void* b) { *(C16*)a = *(const C16*)b; *(C8*)((char*)a + 16) = *(const C8*)((const char*)b + 16); }
void wrapped_move152(void* a, const void* b) { move(a, b, 152); }
void written_move152(void* a, const void* b)
{
    char* t = a;
    const char* f = b;
    *(C64*)t = *(const C64*)f; t += 64; f += 64;
    *(C64*)t = *(const C64*)f; t += 64; f += 64;
    *(C16*)t = *(const C16*)f; t += 16; f += 16;
    *(C8*)t = *(const C8*)f;
}
// Loops that run a known number of times unroll into straight-line code (#6293), including inline_sort's copy, while large loops stay loops.
static inline __attribute__((always_inline)) void copy_loop(void* to, const void* from, size_t size)
{
    char* t = to;
    const char* f = from;
    while (size >= 16u) { *(C16*)t = *(const C16*)f; t += 16; f += 16; size -= 16u; }
    if (size >= 8u) { *(C8*)t = *(const C8*)f; t += 8; f += 8; size -= 8u; }
    if (size >= 4u) { *(C4*)t = *(const C4*)f; t += 4; f += 4; size -= 4u; }
    while (size != 0u) { *t++ = *f++; size -= 1u; }
}
void wrapped_copy24(void* a, const void* b) { copy_loop(a, b, 24u); }
void written_copy24(void* a, const void* b)
{
    char* t = a;
    const char* f = b;
    *(C16*)t = *(const C16*)f; t += 16; f += 16;
    *(C8*)t = *(const C8*)f;
}
void wrapped_copy48(void* a, const void* b) { copy_loop(a, b, 48u); }
void written_copy48(void* a, const void* b)
{
    char* t = a;
    const char* f = b;
    *(C16*)t = *(const C16*)f; t += 16; f += 16;
    *(C16*)t = *(const C16*)f; t += 16; f += 16;
    *(C16*)t = *(const C16*)f;
}
void wrapped_copy27(void* a, const void* b) { copy_loop(a, b, 27u); }
void written_copy27(void* a, const void* b)
{
    char* t = a;
    const char* f = b;
    *(C16*)t = *(const C16*)f; t += 16; f += 16;
    *(C8*)t = *(const C8*)f; t += 8; f += 8;
    *t++ = *f++; *t++ = *f++; *t++ = *f++;
}
#define BIG_TURN { unsigned r = x; for (unsigned i = 0u; i < n; i++) { r = r * 3u + i; } return r; }
static inline __attribute__((always_inline)) unsigned big_turn(unsigned x, unsigned n) BIG_TURN
unsigned wrapped_unroll_for(unsigned x) { return big_turn(x, 4u); }
unsigned written_unroll_for(unsigned x) { unsigned r = x; r = r * 3u + 0u; r = r * 3u + 1u; r = r * 3u + 2u; r = r * 3u + 3u; return r; }
#define TURN4(a) r = r * 3u + (a); r = r * 3u + ((a) + 1u); r = r * 3u + ((a) + 2u); r = r * 3u + ((a) + 3u);
unsigned wrapped_unroll_for16(unsigned x) { return big_turn(x, 16u); }
unsigned written_unroll_for16(unsigned x) { unsigned r = x; TURN4(0u) TURN4(4u) TURN4(8u) TURN4(12u) return r; }
// Aligned to 64 B so paired identical loop bodies sit at the same cache-line offset under loop alignment (#5525, #6293).
__attribute__((aligned(64))) unsigned wrapped_unroll_for17(unsigned x) { return big_turn(x, 17u); }
__attribute__((aligned(64))) unsigned written_unroll_for17(unsigned x) { const unsigned n = 17u; BIG_TURN }
__attribute__((aligned(64))) unsigned wrapped_unroll_cap(unsigned x) { return big_turn(x, 50u); }
__attribute__((aligned(64))) unsigned written_unroll_cap(unsigned x) { const unsigned n = 50u; BIG_TURN }
#define DO_STEPS { do { x = x * 3u + n; n -= 1u; } while (n != 0u); return x; }
static inline __attribute__((always_inline)) unsigned do_steps(unsigned x, unsigned n) DO_STEPS
unsigned wrapped_unroll_do(unsigned x) { return do_steps(x, 3u); }
unsigned written_unroll_do(unsigned x) { x = x * 3u + 3u; x = x * 3u + 2u; x = x * 3u + 1u; return x; }
#define DO4(a) x = x * 3u + (a); x = x * 3u + ((a) - 1u); x = x * 3u + ((a) - 2u); x = x * 3u + ((a) - 3u);
unsigned wrapped_unroll_do16(unsigned x) { return do_steps(x, 16u); }
unsigned written_unroll_do16(unsigned x) { DO4(16u) DO4(12u) DO4(8u) DO4(4u) return x; }
__attribute__((aligned(64))) unsigned wrapped_unroll_do17(unsigned x) { return do_steps(x, 17u); }
__attribute__((aligned(64))) unsigned written_unroll_do17(unsigned x) { unsigned n = 17u; DO_STEPS }
#define DO_MB { do { x += n; goto latch; latch: n -= 1u; } while (n != 0u); return x; }
static inline __attribute__((always_inline)) unsigned do_mb(unsigned x, unsigned n) DO_MB
#define DOMB4(a) x += (a); x += (a) - 1u; x += (a) - 2u; x += (a) - 3u;
unsigned wrapped_unroll_do_mb16(unsigned x) { return do_mb(x, 16u); }
unsigned written_unroll_do_mb16(unsigned x) { DOMB4(16u) DOMB4(12u) DOMB4(8u) DOMB4(4u) return x; }
__attribute__((aligned(64))) unsigned wrapped_unroll_do_mb17(unsigned x) { return do_mb(x, 17u); }
__attribute__((aligned(64))) unsigned written_unroll_do_mb17(unsigned x) { unsigned n = 17u; DO_MB }
#define HEAVY1 r = (r * 3u + 1u) ^ (r >> 5); r = (r * 5u + 7u) ^ (r >> 3); r = (r * 11u + 13u) ^ (r >> 7); r = (r * 17u + 19u) ^ (r >> 2); r = (r * 23u + 29u) ^ (r >> 4);
#define HEAVY_LOOP { unsigned r = x; for (unsigned i = 0u; i < n; i++) { HEAVY1 r += i; } return r; }
static inline __attribute__((always_inline)) unsigned heavy_loop(unsigned x, unsigned n) HEAVY_LOOP
unsigned wrapped_unroll_rows_in(unsigned x) { return heavy_loop(x, 3u); }
unsigned written_unroll_rows_in(unsigned x) { unsigned r = x; HEAVY1 r += 0u; HEAVY1 r += 1u; HEAVY1 r += 2u; return r; }
__attribute__((aligned(64))) unsigned wrapped_unroll_rows_over(unsigned x) { return heavy_loop(x, 4u); }
__attribute__((aligned(64))) unsigned written_unroll_rows_over(unsigned x) { const unsigned n = 4u; HEAVY_LOOP }
#define RAW1(iv) c = (c + (iv)) ^ (c + c); c = (c ^ (iv)) + (c + c); c = (c + (iv)) ^ (c + c); c = (c ^ (iv)) + (c + c);
#define RAW_STEP(iv) { unsigned c = (iv); RAW1(iv) RAW1(iv) RAW1(iv) RAW1(iv) RAW1(iv) RAW1(iv) RAW1(iv) RAW1(iv) r = r * 3u + c; }
#define RAW_LOOP { unsigned r = x; for (unsigned i = 0u; i < n; i++) RAW_STEP(i) return r; }
static inline __attribute__((always_inline)) unsigned raw_loop(unsigned x, unsigned n) RAW_LOOP
unsigned wrapped_unroll_raw_in(unsigned x) { return raw_loop(x, 4u); }
unsigned written_unroll_raw_in(unsigned x) { unsigned r = x; RAW_STEP(0u) RAW_STEP(1u) RAW_STEP(2u) RAW_STEP(3u) return r; }
__attribute__((aligned(64))) unsigned wrapped_unroll_raw_over(unsigned x) { return raw_loop(x, 5u); }
__attribute__((aligned(64))) unsigned written_unroll_raw_over(unsigned x) { const unsigned n = 5u; RAW_LOOP }
#define NEST_STEP { unsigned r = x; for (unsigned i = 0u; i < on; i++) { for (unsigned j = 0u; j < in; j++) { r = r * 3u + i + j; } } return r; }
static inline __attribute__((always_inline)) unsigned nest_step(unsigned x, unsigned on, unsigned in) NEST_STEP
unsigned wrapped_unroll_nest_in(unsigned x) { return nest_step(x, 2u, 5u); }
unsigned written_unroll_nest_in(unsigned x)
{
    unsigned r = x;
    r = r * 3u + 0u + 0u; r = r * 3u + 0u + 1u; r = r * 3u + 0u + 2u; r = r * 3u + 0u + 3u; r = r * 3u + 0u + 4u;
    r = r * 3u + 1u + 0u; r = r * 3u + 1u + 1u; r = r * 3u + 1u + 2u; r = r * 3u + 1u + 3u; r = r * 3u + 1u + 4u;
    return r;
}
__attribute__((aligned(64))) unsigned wrapped_unroll_nest_outer_over(unsigned x) { return nest_step(x, 3u, 5u); }
__attribute__((aligned(64))) unsigned written_unroll_nest_outer_over(unsigned x)
{
    unsigned r = x;
    for (unsigned i = 0u; i < 3u; i++)
    {
        r = r * 3u + i + 0u; r = r * 3u + i + 1u; r = r * 3u + i + 2u; r = r * 3u + i + 3u; r = r * 3u + i + 4u;
    }
    return r;
}
// One case of a `switch`, one of several returns, a loop that never runs, and the side of `&&`, `||` and `?:` that is left.
static inline __attribute__((always_inline)) unsigned choose(unsigned x, int k)
{
    switch (k)
    {
    case 0: return x;
    case 1: x += 7u; break;
    case 2: x ^= 7u; // falls through
    default: x *= 9u;
    }
    return x >> 3;
}
unsigned wrapped_case(unsigned x) { return choose(x, 1); }
unsigned written_case(unsigned x) { return (x + 7u) >> 3; }
unsigned wrapped_through(unsigned x) { return choose(x, 2); }
unsigned written_through(unsigned x) { return ((x ^ 7u) * 9u) >> 3; }
unsigned wrapped_first_return(unsigned x) { return choose(x, 0) + 1u; }
unsigned written_first_return(unsigned x) { return x + 1u; }
static inline __attribute__((always_inline)) int sum(const int* p, int n, int on) { int s = 0; for (int i = 0; on && i < n; i++) { s += p[i]; } return s; }
int wrapped_no_turn(const int* p) { return p[0] + sum(p, 0, 1); }
int written_no_turn(const int* p) { return p[0]; }
int wrapped_off(const int* p, int n) { return p[1] + sum(p, n, 0); }
int written_off(const int* p, int n) { return p[1]; }
static inline __attribute__((always_inline)) int sides(int x, int k) { return (k && x > 3) || k == 2 ? x + k : x - k; }
int wrapped_sides(int x) { return sides(x, 0); }
int written_sides(int x) { return x; }
// Arguments that say nothing: the body's blocks follow each other as they would in a function of their own, and its variables have as many moves.
#define STEPS_BACK { int r = a; while (r > b) { r -= b; if (r & 1) { b += 3; } } { const int c = r * 3; if (c > a) { r ^= c; } } return r + b; }
static inline __attribute__((always_inline)) int steps_back(int a, int b) STEPS_BACK
int wrapped_nothing_told(int a, int b) { return steps_back(a, b); }
int written_nothing_told(int a, int b) STEPS_BACK
#define LARGEST { if (a < b) { a = b; } if (a < c) { a = c; } return a; }
static inline __attribute__((always_inline)) int largest(int a, int b, int c) LARGEST
int wrapped_largest(int a, int b, int c) { return largest(a, b, c); }
int written_largest(int a, int b, int c) LARGEST
static inline __attribute__((always_inline)) int steps(int a, int b) { int r = a * 2; if (a > 3) { r += b; } if (b > a) { r ^= b; } return r; }
int wrapped_both_ways(int a, int b) { int r = steps(a, b); int s = steps(b, a); return r + s; }
int written_both_ways(int a, int b) { int r = a * 2; if (a > 3) { r += b; } if (b > a) { r ^= b; } int s = b * 2; if (b > 3) { s += a; } if (a > b) { s ^= a; } return r + s; }

// Functions that are arguments: called directly or by a function that is one itself, chosen by a size, and defined later. The
// condition of the choice is constant, so the other function needn't exist.
typedef unsigned Step(unsigned);
static inline __attribute__((always_inline)) unsigned gone_step(unsigned x) { return x * 5u; }
static inline __attribute__((always_inline)) unsigned gone_other(unsigned x) { return x * 6u; }
static inline __attribute__((always_inline)) unsigned gone_later(unsigned x);
static inline __attribute__((always_inline)) unsigned apply(Step* f, unsigned x) { return f(x) + 1u; }
typedef unsigned Apply(Step*, unsigned);
static inline __attribute__((always_inline)) unsigned gone_apply(Step* f, unsigned x) { return f(x) + 1u; }
static inline __attribute__((always_inline)) unsigned pass(Apply* g, Step* f, unsigned x) { return g(f, x) ^ 3u; }
unsigned wrapped_argument(unsigned x) { return apply(gone_step, x); }
unsigned written_argument(unsigned x) { return x * 5u + 1u; }
unsigned wrapped_two_deep(unsigned x) { return pass(gone_apply, gone_step, x); }
unsigned written_two_deep(unsigned x) { return (x * 5u + 1u) ^ 3u; }
unsigned wrapped_defined_later(unsigned x) { return apply(gone_later, x); }
unsigned written_defined_later(unsigned x) { return x * 7u + 1u; }
unsigned chosen(unsigned x) { return apply(sizeof(x) == 4 ? gone_step : gone_other, x) + apply(sizeof(x) == 8 ? gone_step : gone_other, x); }
static inline __attribute__((always_inline)) unsigned gone_later(unsigned x) { return x * 7u; }

// A sort gets its comparison and its element's size as arguments, as RAD's does.
static inline __attribute__((always_inline)) int gone_before(const void* a, const void* b) { return *(const long*)a < *(const long*)b; }
static inline __attribute__((always_inline)) void gone_move(void* a, const void* b, size_t n) { move(a, b, n); }
static inline __attribute__((always_inline)) void insertion(void* start, size_t n, size_t size, int (*before)(const void*, const void*), void (*mover)(void*, const void*, size_t), void* tmp)
{
    char* const first = start;
    for (size_t i = 1; i < n; i++)
    {
        char* at = first + i * size;
        if (!before(at, at - size)) { continue; }
        mover(tmp, at, size);
        do { mover(at, at - size, size); at -= size; } while (at != first && before(tmp, at - size));
        mover(at, tmp, size);
    }
}
void sorts(long* v, size_t n) { long tmp; insertion(v, n, sizeof(*v), gone_before, gone_move, &tmp); }

// A function for a processor that has less than its caller's. The other way round clang and GCC refuse the unit.
static __attribute__((always_inline, target("sse4.1"))) __m128i less_target(__m128i a, __m128i b) { return (__m128i)((__v4su)a * (__v4su)b); }
__attribute__((target("avx2,bmi"))) __m128i wrapped_target(__m128i a, __m128i b) { return less_target(a, b); }
__attribute__((target("avx2,bmi"))) __m128i written_target(__m128i a, __m128i b) { return (__m128i)((__v4su)a * (__v4su)b); }

// These stay calls: with an object or a name that there is once, that call themselves, whose stack grows, that return twice, that
// another definition may replace, with a variable number of arguments, and that ask for the rounding direction.
#define KEPT static __attribute__((always_inline))
KEPT int kept_static(void) { static int n; n += 1; return n; }
KEPT const char* kept_name(void) { return __func__; }
KEPT int kept_recursive(int n) { return n + kept_recursive(n - 1); }
__attribute__((always_inline)) int kept_outside(int n) { return n < 0 ? 0 : n + kept_outside(n - 1); }
KEPT void kept_stack(char** p, int n) { *p = __builtin_alloca((unsigned)n); }
KEPT int kept_twice(jmp_buf b) { return _setjmp(b); }
extern int returns(jmp_buf b) __attribute__((returns_twice));
KEPT int kept_declared_twice(jmp_buf b) { return returns(b); }
__attribute__((always_inline, weak)) int kept_weak(int x) { return x + 1; }
KEPT int kept_variadic(int n, ...) { return n + 1; }
#pragma STDC FENV_ACCESS ON
KEPT double kept_rounding(double x) { return x / 3; }
KEPT double kept_applied(double x) { return x / 3; }
#pragma STDC FENV_ACCESS OFF
KEPT int kept_count(int a, int b) { return a + b; }
KEPT int kept_type(double x) { return x > 1; }
int calls_static(void) { return kept_static() + kept_static(); }
int calls_name(void) { return kept_name()[0]; }
int calls_recursive(int n) { return kept_recursive(n); }
int calls_stack(char** p) { kept_stack(p, 40); return 1; }
int calls_twice(jmp_buf b) { return kept_twice(b) + 1; }
int calls_declared_twice(jmp_buf b) { return kept_declared_twice(b) + 1; }
int calls_variadic(int x) { return kept_variadic(x, 1, 2.0); }
double calls_rounding(void) { return kept_rounding(1); }
static inline __attribute__((always_inline)) double applies(double (*f)(double), double x) { return f(x); }
double calls_applied(void) { return applies(kept_applied, 1); }
// Through a pointer to a function of another type, which a program may have where it never gets to.
static inline __attribute__((always_inline)) int passes(int (*f)(int), int x) { return f(x); }
int through_count(int x) { return passes((int (*)(int))kept_count, x); }
int through_type(int x) { return passes((int (*)(int))kept_type, x); }
// Other units may call these two, so they have code whatever becomes of the calls here.
#ifndef PLANTED
int calls_weak(int x) { return kept_weak(x); }
int calls_outside(int n) { return kept_outside(n); }
#else
int calls_weak(int x) { return x + 1; }
int calls_outside(int n) { return n < 0 ? 0 : n; }
#endif
