// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Entry-rooted dominators, frontiers and natural loops for a borrowed CSR CFG. Include after lane.c.
// dominators_analyze validates both CSR views with AVX-512 bounds/monotonicity checks and a branchless single-pass
// multiset verifier (falling back to a degree-specialized transpose verifier only when predecessor lists are
// unsorted), runs DFS/RPO directly into rpo while folding forward non-tree edges into semidominators and recording
// back/cross targets, resolves remaining semidominators and immediate dominators via sparse SEMI-NCA with AVX-512
// link packing, stackless path-halving evaluation, and AVX-512 diff scans, builds the dominator tree and dominance
// intervals branch-free via AVX-512 prefix sums and fused reverse-scatter + RPO subtree offsets, computes frontiers
// via AVX-512 join scanning and unrolled 3-hop direct walks with branchless change-gated 512-bit propagation, and
// finds natural loops innermost first with AVX-512VL back-edge classification, subtree-size early exit, lazy body
// zeroing, 512-bit body merges, and AVX-512 depth lookup.
// All input-dependent walks use explicit stacks. No external compiler code is copied.
//
// The caller owns the input arrays throughout the call; each offsets array has block_count + 1 u32 elements,
// each edge array has edge_count u32 elements, and no padding or vector alignment is required. Duplicate edges
// are accepted when their multiplicities match in both views. Unreachable blocks have no dominance relation.
// Output columns belong to arena; scratch must be a distinct, nonoverlapping arena. Neither input nor result
// may overlap either arena's unused space. Failure preserves *result and arena.length; scratch is always restored.
// Matrices have 64-byte-aligned rows of row_words u64s, padded to 512 bits, with zero inactive bits. Every load
// stays inside its allocated row. Recompute after any CFG mutation. See docs/dominators.md for the stage contract.
//
// Layout: fill/copy helpers; dominators_validate; dominators_order; dominators_semi_nca; dominators_tree;
// dominators_frontiers; dominators_components; dominators_outermost/discover/loops; dominators_analyze; query helpers.

#include <immintrin.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define BUSTER_DOMINATOR_NONE UINT32_MAX
#define BUSTER_DOMINATOR_ACTIVE UINT32_C(0x80000000)
#define BUSTER_DOMINATOR_VECTOR_WORDS 8
#define BUSTER_DOMINATOR_VECTOR_BITS 512
#define BUSTER_DOMINATOR_VECTOR_BYTES 64
#define BUSTER_DOMINATOR_DEFAULT_MATRIX_BYTES (64ull << 20)
#define BUSTER_DOMINATOR_FRONTIERS 1u
#define BUSTER_DOMINATOR_LOOPS 2u

typedef enum DominatorStatus
{
    DOMINATOR_OK,
    DOMINATOR_INVALID,
    DOMINATOR_NO_MEMORY,
    DOMINATOR_MATRIX_LIMIT,
} DominatorStatus;

typedef struct DominatorCfg DominatorCfg;
struct DominatorCfg
{
    uint32_t block_count;
    uint32_t edge_count;
    uint32_t entry;
    const uint32_t* successor_offsets;
    const uint32_t* successors;
    const uint32_t* predecessor_offsets;
    const uint32_t* predecessors;
};

typedef struct DominatorOptions DominatorOptions;
struct DominatorOptions
{
    uint32_t outputs;
    // Peak bytes of simultaneously live bitset matrices: the frontiers and the loop bodies. Zero permits none.
    uint64_t max_matrix_bytes;
};

typedef struct Dominators Dominators;
struct Dominators
{
    uint32_t block_count;
    uint32_t entry;
    uint32_t reachable_count;
    uint32_t loop_count;
    uint32_t outputs;
    uint64_t row_words;
    uint64_t matrix_peak_bytes;
    uint64_t output_bytes;
    uint64_t scratch_peak_bytes;
    uint32_t* idom;
    uint32_t* rpo;
    uint32_t* rpo_index;
    uint32_t* tree_offsets;
    uint32_t* tree_children;
    uint32_t* preorder;
    uint32_t* subtree_end;
    uint64_t* frontiers;
    // Loop ids are assigned by ascending header block id. Several latches at one header share one body.
    uint32_t* loop_header;
    uint32_t* loop_parent;
    uint32_t* loop_size;
    uint64_t* loop_bodies;
    uint32_t* loop_depth;
    uint32_t* block_loop;
    // Conservative SCC flag: hoisting must skip any loop whose loop_irreducible flag is set.
    uint8_t* irreducible;
    uint8_t* loop_irreducible;
};

typedef struct DominatorFrame DominatorFrame;
struct DominatorFrame
{
    uint32_t block;
    uint32_t cur_dfs;
    uint32_t next;
    uint32_t end;
};

// SEMI-NCA's virtual forest, indexed by DFS preorder number: a processed vertex's ancestor link, compressed toward
// its tree's unprocessed root, and the least semidominator number on the path up to, excluding, that root.
typedef struct DominatorLink DominatorLink;
struct DominatorLink
{
    uint32_t ancestor;
    uint32_t least;
};

typedef struct DominatorScratch DominatorScratch;
struct DominatorScratch
{
    uint64_t* has_gt;
    uint64_t* back_edge_sources;
    DominatorFrame* frames;
    uint32_t* dfs_begin;
    uint32_t* semi;
    uint32_t* vertices;
    uint32_t* parents;
};

typedef struct DominatorOrderInfo DominatorOrderInfo;
struct DominatorOrderInfo
{
    bool has_alternate_entry;
    bool has_gt_edges;
    bool has_back_edges;
};

static __attribute__((unused)) DominatorOptions dominators_options(void);
static __attribute__((unused)) DominatorStatus dominators_analyze(Arena* arena, Arena* scratch, const DominatorCfg* cfg, DominatorOptions options, Dominators* result);
static __attribute__((unused)) bool dominators_dominates(const Dominators* dominators, uint32_t dominator, uint32_t block);
static __attribute__((unused)) bool dominators_frontier_contains(const Dominators* dominators, uint32_t block, uint32_t member);
static __attribute__((unused)) bool dominators_loop_contains(const Dominators* dominators, uint32_t loop, uint32_t block);

static DominatorOptions dominators_options(void)
{
    const DominatorOptions result = {
        .outputs = BUSTER_DOMINATOR_FRONTIERS | BUSTER_DOMINATOR_LOOPS,
        .max_matrix_bytes = BUSTER_DOMINATOR_DEFAULT_MATRIX_BYTES,
    };
    return result;
}

static void dominators_record_scratch(Dominators* result, const Arena* scratch, uint64_t start)
{
    const uint64_t bytes = scratch->length - start;
    if (bytes > result->scratch_peak_bytes)
    {
        result->scratch_peak_bytes = bytes;
    }
}

// Straight-line full-width stores for <= 32 u32s avoid both libc memset overhead and Zen 5 partial-masked-store
// forwarding stalls; larger repeated-byte fills use memset directly.
static void dominators_fill_u32(uint32_t* dst, uint64_t count, uint32_t value)
{
    if (count == 0)
    {
    }
    else if (count == 1)
    {
        dst[0] = value;
    }
    else if (count < 4)
    {
        const uint64_t pair = (uint64_t)value | ((uint64_t)value << 32);
        memcpy(dst, &pair, sizeof(pair));
        memcpy(dst + count - 2, &pair, sizeof(pair));
    }
    else if (count < 8)
    {
        const __m128i vec = _mm_set1_epi32((int)value);
        _mm_storeu_si128((__m128i*)dst, vec);
        _mm_storeu_si128((__m128i*)(dst + count - 4), vec);
    }
    else if (count <= 16)
    {
        const __m256i vec = _mm256_set1_epi32((int)value);
        _mm256_storeu_si256((__m256i*)dst, vec);
        _mm256_storeu_si256((__m256i*)(dst + count - 8), vec);
    }
    else if (count <= 32)
    {
        const __m256i vec = _mm256_set1_epi32((int)value);
        _mm256_storeu_si256((__m256i*)dst, vec);
        _mm256_storeu_si256((__m256i*)(dst + 8), vec);
        _mm256_storeu_si256((__m256i*)(dst + count - 16), vec);
        _mm256_storeu_si256((__m256i*)(dst + count - 8), vec);
    }
    else if (value == 0 || value == UINT32_MAX)
    {
        memset(dst, value == 0 ? 0 : 0xff, count * sizeof(uint32_t));
    }
    else
    {
        const __m256i vec = _mm256_set1_epi32((int)value);
        for (uint64_t i = 0; i + 8 < count; i += 8)
        {
            _mm256_storeu_si256((__m256i*)(dst + i), vec);
        }
        _mm256_storeu_si256((__m256i*)(dst + count - 8), vec);
    }
}

static void dominators_fill_u64(uint64_t* dst, uint64_t count, uint64_t value)
{
    if (count == 0)
    {
    }
    else if (count == 1)
    {
        dst[0] = value;
    }
    else if (count < 4)
    {
        const __m128i vec = _mm_set1_epi64x((long long)value);
        _mm_storeu_si128((__m128i*)dst, vec);
        _mm_storeu_si128((__m128i*)(dst + count - 2), vec);
    }
    else if (count <= 8)
    {
        const __m256i vec = _mm256_set1_epi64x((long long)value);
        _mm256_storeu_si256((__m256i*)dst, vec);
        _mm256_storeu_si256((__m256i*)(dst + count - 4), vec);
    }
    else if (count <= 16)
    {
        const __m256i vec = _mm256_set1_epi64x((long long)value);
        _mm256_storeu_si256((__m256i*)dst, vec);
        _mm256_storeu_si256((__m256i*)(dst + 4), vec);
        _mm256_storeu_si256((__m256i*)(dst + count - 8), vec);
        _mm256_storeu_si256((__m256i*)(dst + count - 4), vec);
    }
    else
    {
        memset(dst, value == 0 ? 0 : 0xff, count * sizeof(uint64_t));
    }
}

static void dominators_zero_u8(uint8_t* dst, uint64_t count)
{
    if (count == 0)
    {
    }
    else if (count < 4)
    {
        dst[0] = 0;
        dst[count - 1] = 0;
        dst[count >> 1] = 0;
    }
    else if (count < 8)
    {
        const uint32_t zero = 0;
        memcpy(dst, &zero, sizeof(zero));
        memcpy(dst + count - 4, &zero, sizeof(zero));
    }
    else if (count < 16)
    {
        const uint64_t zero = 0;
        memcpy(dst, &zero, sizeof(zero));
        memcpy(dst + count - 8, &zero, sizeof(zero));
    }
    else if (count < 32)
    {
        const __m128i zero = _mm_setzero_si128();
        _mm_storeu_si128((__m128i*)dst, zero);
        _mm_storeu_si128((__m128i*)(dst + count - 16), zero);
    }
    else if (count <= 64)
    {
        const __m256i zero = _mm256_setzero_si256();
        _mm256_storeu_si256((__m256i*)dst, zero);
        _mm256_storeu_si256((__m256i*)(dst + count - 32), zero);
    }
    else if (count <= 128)
    {
        const __m256i zero = _mm256_setzero_si256();
        _mm256_storeu_si256((__m256i*)dst, zero);
        _mm256_storeu_si256((__m256i*)(dst + 32), zero);
        _mm256_storeu_si256((__m256i*)(dst + count - 64), zero);
        _mm256_storeu_si256((__m256i*)(dst + count - 32), zero);
    }
    else
    {
        memset(dst, 0, count);
    }
}

static void dominators_copy_u32(uint32_t* dst, const uint32_t* src, uint64_t count)
{
    if (count == 0)
    {
    }
    else if (count == 1)
    {
        dst[0] = src[0];
    }
    else if (count < 4)
    {
        uint64_t a;
        uint64_t b;
        memcpy(&a, src, sizeof(a));
        memcpy(&b, src + count - 2, sizeof(b));
        memcpy(dst, &a, sizeof(a));
        memcpy(dst + count - 2, &b, sizeof(b));
    }
    else if (count < 8)
    {
        const __m128i a = _mm_loadu_si128((const __m128i*)src);
        const __m128i b = _mm_loadu_si128((const __m128i*)(src + count - 4));
        _mm_storeu_si128((__m128i*)dst, a);
        _mm_storeu_si128((__m128i*)(dst + count - 4), b);
    }
    else if (count <= 16)
    {
        const __m256i a = _mm256_loadu_si256((const __m256i*)src);
        const __m256i b = _mm256_loadu_si256((const __m256i*)(src + count - 8));
        _mm256_storeu_si256((__m256i*)dst, a);
        _mm256_storeu_si256((__m256i*)(dst + count - 8), b);
    }
    else if (count <= 32)
    {
        const __m256i a = _mm256_loadu_si256((const __m256i*)src);
        const __m256i b = _mm256_loadu_si256((const __m256i*)(src + 8));
        const __m256i c = _mm256_loadu_si256((const __m256i*)(src + count - 16));
        const __m256i d = _mm256_loadu_si256((const __m256i*)(src + count - 8));
        _mm256_storeu_si256((__m256i*)dst, a);
        _mm256_storeu_si256((__m256i*)(dst + 8), b);
        _mm256_storeu_si256((__m256i*)(dst + count - 16), c);
        _mm256_storeu_si256((__m256i*)(dst + count - 8), d);
    }
    else
    {
        memcpy(dst, src, count * sizeof(uint32_t));
    }
}

// Initialize a 64-byte-aligned bitset row with only `header`'s bit set, completely inline (no memset call)
// so callers inside hot loops avoid caller-saved register spills around libc calls.
static void dominators_init_body_row(uint64_t* body, uint64_t row_words, uint32_t header)
{
    const uint64_t h_word = header >> 6;
    const uint64_t h_bit = UINT64_C(1) << (header & 63);
    if (row_words == BUSTER_DOMINATOR_VECTOR_WORDS)
    {
        const __mmask8 lane = (__mmask8)(1u << h_word);
        _mm512_store_si512(body, _mm512_maskz_set1_epi64(lane, (long long)h_bit));
    }
    else
    {
        const __m512i target_word = _mm512_set1_epi64((long long)h_word);
        const __m512i bit_vec = _mm512_set1_epi64((long long)h_bit);
        const __m512i step = _mm512_set1_epi64(BUSTER_DOMINATOR_VECTOR_WORDS);
        __m512i idx = _mm512_setr_epi64(0, 1, 2, 3, 4, 5, 6, 7);
        for (uint64_t word = 0; word < row_words; word += BUSTER_DOMINATOR_VECTOR_WORDS)
        {
            const __mmask8 hit = _mm512_cmpeq_epi64_mask(idx, target_word);
            _mm512_store_si512(body + word, _mm512_maskz_mov_epi64(hit, bit_vec));
            idx = _mm512_add_epi64(idx, step);
        }
    }
}

// Exact multiset fallback when predecessor lists are not sorted in ascending source order, or when the CSR views
// disagree. Scatters a sorted transpose directly into caller scratch, verifies exact in-degrees with AVX-512, then
// compares small buckets (degree <= 4) with branchless register sorting networks and larger buckets via counters.
static __attribute__((noinline)) bool dominators_validate_unsorted(const DominatorCfg* cfg, uint32_t* cursor, uint32_t* transpose)
{
    const uint32_t count = cfg->block_count;
    const uint32_t edge_count = cfg->edge_count;
    const uint32_t* const s_off = cfg->successor_offsets;
    const uint32_t* const succ = cfg->successors;
    const uint32_t* const p_off = cfg->predecessor_offsets;
    const uint32_t* const pred = cfg->predecessors;

    dominators_copy_u32(cursor, p_off, count);
    bool overflow = false;
    for (uint32_t block = 0; block < count; block += 1)
    {
        const uint32_t s_end = s_off[(uint64_t)block + 1];
        for (uint32_t edge = s_off[block]; edge < s_end; edge += 1)
        {
            const uint32_t target = succ[edge];
            const uint32_t pos = cursor[target];
            cursor[target] = pos + 1;
            if (pos < edge_count)
            {
                transpose[pos] = block;
            }
            else
            {
                overflow = true;
            }
        }
    }

    uint32_t mismatch = overflow ? 1u : 0u;
    if (mismatch == 0)
    {
        for (uint64_t i = 0; i < count; i += 16)
        {
            const uint32_t width = count - i >= 16 ? 16 : (uint32_t)(count - i);
            const __mmask16 active = (__mmask16)_bzhi_u32(UINT16_MAX, width);
            const __m512i c = _mm512_maskz_loadu_epi32(active, cursor + i);
            const __m512i pe = _mm512_maskz_loadu_epi32(active, p_off + i + 1);
            mismatch |= (uint32_t)_mm512_cmpneq_epu32_mask(c, pe);
        }
    }

    bool valid = mismatch == 0;
    if (valid)
    {
        bool counters_ready = false;
        for (uint32_t block = 0; valid && block < count; block += 1)
        {
            const uint32_t first = p_off[block];
            const uint32_t end = p_off[(uint64_t)block + 1];
            const uint32_t deg = end - first;
            if (deg == 0)
            {
            }
            else if (deg == 1)
            {
                valid = transpose[first] == pred[first];
            }
            else if (deg == 2)
            {
                const uint32_t a = pred[first];
                const uint32_t b = pred[first + 1];
                const uint32_t lo = a < b ? a : b;
                const uint32_t hi = a < b ? b : a;
                valid = transpose[first] == lo && transpose[first + 1] == hi;
            }
            else if (deg == 3)
            {
                uint32_t a = pred[first];
                uint32_t b = pred[first + 1];
                uint32_t c = pred[first + 2];
                const uint32_t t0 = a < b ? a : b;
                b = a < b ? b : a;
                a = t0;
                const uint32_t t1 = b < c ? b : c;
                c = b < c ? c : b;
                b = t1;
                const uint32_t t2 = a < b ? a : b;
                b = a < b ? b : a;
                a = t2;
                valid = transpose[first] == a && transpose[first + 1] == b && transpose[first + 2] == c;
            }
            else if (deg == 4)
            {
                uint32_t a = pred[first];
                uint32_t b = pred[first + 1];
                uint32_t c = pred[first + 2];
                uint32_t d = pred[first + 3];
                const uint32_t ab_lo = a < b ? a : b;
                b = a < b ? b : a;
                a = ab_lo;
                const uint32_t cd_lo = c < d ? c : d;
                d = c < d ? d : c;
                c = cd_lo;
                const uint32_t ac_lo = a < c ? a : c;
                c = a < c ? c : a;
                a = ac_lo;
                const uint32_t bd_lo = b < d ? b : d;
                d = b < d ? d : b;
                b = bd_lo;
                const uint32_t bc_lo = b < c ? b : c;
                c = b < c ? c : b;
                b = bc_lo;
                valid = transpose[first] == a && transpose[first + 1] == b && transpose[first + 2] == c && transpose[first + 3] == d;
            }
            else
            {
                if (!counters_ready)
                {
                    dominators_fill_u32(cursor, count, 0);
                    counters_ready = true;
                }
                for (uint32_t edge = first; edge < end; edge += 1)
                {
                    cursor[transpose[edge]] += 1;
                }
                for (uint32_t edge = first; valid && edge < end; edge += 1)
                {
                    const uint32_t source = pred[edge];
                    valid = source < count && cursor[source] != 0;
                    if (valid)
                    {
                        cursor[source] -= 1;
                    }
                }
            }
        }
    }
    return valid;
}

// Validate pointers, offset monotonicity, and successor bounds in AVX-512 before allocating scratch.
static bool dominators_validate_bounds(const DominatorCfg* cfg)
{
    const uint32_t count = cfg->block_count;
    const uint32_t edge_count = cfg->edge_count;
    bool valid = count == 0 ? edge_count == 0 && cfg->entry == BUSTER_DOMINATOR_NONE : cfg->entry < count;
    if (valid && count != 0)
    {
        const uint32_t* const s_off = cfg->successor_offsets;
        const uint32_t* const p_off = cfg->predecessor_offsets;
        const uint32_t* const succ = cfg->successors;
        const uint32_t* const pred = cfg->predecessors;
        valid = s_off != 0 && p_off != 0 && (edge_count == 0 || (succ != 0 && pred != 0));
        if (valid)
        {
            valid = s_off[0] == 0 && p_off[0] == 0 && s_off[count] == edge_count && p_off[count] == edge_count;
        }
        if (valid)
        {
            uint32_t bad = 0;
            for (uint64_t i = 0; i < count; i += 16)
            {
                const uint32_t width = count - i >= 16 ? 16 : (uint32_t)(count - i);
                const __mmask16 active = (__mmask16)_bzhi_u32(UINT16_MAX, width);
                const __m512i s0 = _mm512_maskz_loadu_epi32(active, s_off + i);
                const __m512i s1 = _mm512_maskz_loadu_epi32(active, s_off + i + 1);
                const __m512i p0 = _mm512_maskz_loadu_epi32(active, p_off + i);
                const __m512i p1 = _mm512_maskz_loadu_epi32(active, p_off + i + 1);
                bad |= (uint32_t)_mm512_cmpgt_epu32_mask(s0, s1);
                bad |= (uint32_t)_mm512_cmpgt_epu32_mask(p0, p1);
            }
            if (bad == 0 && edge_count != 0)
            {
                // Only succ needs an explicit < count check here: the multiset pass proves every pred[pos] == u < count
                // when mismatch == 0, and dominators_validate_unsorted checks every pred against transpose < count.
                __m512i max_id = _mm512_setzero_si512();
                for (uint64_t e = 0; e < edge_count; e += 16)
                {
                    const uint32_t width = edge_count - e >= 16 ? 16 : (uint32_t)(edge_count - e);
                    const __mmask16 active = (__mmask16)_bzhi_u32(UINT16_MAX, width);
                    const __m512i sv = _mm512_maskz_loadu_epi32(active, succ + e);
                    max_id = _mm512_max_epu32(max_id, sv);
                }
                bad |= (uint32_t)_mm512_cmpge_epu32_mask(max_id, _mm512_set1_epi32((int)count));
            }
            valid = bad == 0;
        }
    }
    return valid;
}

// Branchless single-pass exact multiset verifier with 4-way parallel prefix-max reduction on edge sources.
// Checks for early exit once every 16 edges so unsorted predecessor lists hand off immediately to the fallback.
static __attribute__((noinline)) bool dominators_validate_multiset(const DominatorCfg* cfg, uint32_t* buf)
{
    const uint32_t count = cfg->block_count;
    const uint32_t edge_count = cfg->edge_count;
    const uint32_t* const s_off = cfg->successor_offsets;
    const uint32_t* const p_off = cfg->predecessor_offsets;
    const uint32_t* const succ = cfg->successors;
    const uint32_t* const pred = cfg->predecessors;
    uint32_t* const cursor = buf;
    uint32_t* const edge_src = buf + count;

    dominators_copy_u32(cursor, p_off, count);
    dominators_fill_u32(edge_src, (uint64_t)edge_count + 1, 0);
    for (uint32_t u = 1; u < count; u += 1)
    {
        edge_src[s_off[u]] = u;
    }

    uint32_t u = 0;
    uint32_t mismatch = 0;
    uint32_t e = 0;
    for (; e + 4 <= edge_count; e += 4)
    {
        const uint32_t m0 = edge_src[e];
        const uint32_t m1 = edge_src[e + 1];
        const uint32_t m2 = edge_src[e + 2];
        const uint32_t m3 = edge_src[e + 3];
        const uint32_t m01 = m1 > m0 ? m1 : m0;
        const uint32_t m23 = m3 > m2 ? m3 : m2;
        const uint32_t m012 = m2 > m01 ? m2 : m01;
        const uint32_t m0123 = m23 > m01 ? m23 : m01;
        const uint32_t u0 = m0 > u ? m0 : u;
        const uint32_t u1 = m01 > u ? m01 : u;
        const uint32_t u2 = m012 > u ? m012 : u;
        const uint32_t u3 = m0123 > u ? m0123 : u;
        u = u3;

        const uint32_t v0 = succ[e];
        const uint32_t p0 = cursor[v0];
        const bool ok0 = p0 < edge_count;
        cursor[v0] = p0 + 1;
        const uint32_t mm0 = (uint32_t)(!ok0) | (pred[ok0 ? p0 : 0] ^ u0);

        const uint32_t v1 = succ[e + 1];
        const uint32_t p1 = cursor[v1];
        const bool ok1 = p1 < edge_count;
        cursor[v1] = p1 + 1;
        const uint32_t mm1 = (uint32_t)(!ok1) | (pred[ok1 ? p1 : 0] ^ u1);

        const uint32_t v2 = succ[e + 2];
        const uint32_t p2 = cursor[v2];
        const bool ok2 = p2 < edge_count;
        cursor[v2] = p2 + 1;
        const uint32_t mm2 = (uint32_t)(!ok2) | (pred[ok2 ? p2 : 0] ^ u2);

        const uint32_t v3 = succ[e + 3];
        const uint32_t p3 = cursor[v3];
        const bool ok3 = p3 < edge_count;
        cursor[v3] = p3 + 1;
        const uint32_t mm3 = (uint32_t)(!ok3) | (pred[ok3 ? p3 : 0] ^ u3);

        mismatch |= (mm0 | mm1) | (mm2 | mm3);
        if (((e + 4) & 15) == 0 && mismatch != 0)
        {
            break;
        }
    }
    if (mismatch == 0)
    {
        for (; e < edge_count; e += 1)
        {
            const uint32_t mark = edge_src[e];
            u = mark > u ? mark : u;
            const uint32_t v = succ[e];
            const uint32_t pos = cursor[v];
            const bool in_bounds = pos < edge_count;
            cursor[v] = pos + 1;
            mismatch |= (uint32_t)(!in_bounds) | (pred[in_bounds ? pos : 0] ^ u);
        }
    }
    if (mismatch == 0)
    {
        uint64_t i = 0;
        for (; i + 16 <= count; i += 16)
        {
            const __m512i c = _mm512_loadu_si512(cursor + i);
            const __m512i pe = _mm512_loadu_si512(p_off + i + 1);
            mismatch |= (uint32_t)_mm512_cmpneq_epu32_mask(c, pe);
        }
        #pragma clang loop vectorize(disable)
        for (; i < count; i += 1)
        {
            mismatch |= cursor[i] ^ p_off[i + 1];
        }
    }
    const bool valid = mismatch == 0 || dominators_validate_unsorted(cfg, cursor, edge_src);
    return valid;
}

// Iterative DFS with active frame in registers, 16-byte stack frames, packed flags, and branchless non-tree edge
// classification. Writes RPO directly backwards into result->rpo and folds forward non-tree edges into semi[].
static __attribute__((noinline)) DominatorOrderInfo dominators_order(const DominatorCfg* cfg, Dominators* result, const DominatorScratch* ws)
{
    const uint32_t count = cfg->block_count;
    const uint32_t entry = cfg->entry;
    const uint32_t* const s_off = cfg->successor_offsets;
    const uint32_t* const succ = cfg->successors;
    uint32_t* const idom = result->idom;
    uint32_t* const rpo_end = result->rpo + count;
    DominatorFrame* const stack = ws->frames;
    uint32_t* const dfs_begin = ws->dfs_begin;
    uint32_t* const semi = ws->semi;
    uint32_t* const vertices = ws->vertices;
    uint32_t* const parents = ws->parents;
    uint64_t* const has_gt = ws->has_gt;
    uint64_t* const back_edge_sources = ws->back_edge_sources;
    const uint64_t bit_words = ((uint64_t)count + 63) / 64;

    dominators_fill_u32(dfs_begin, count, BUSTER_DOMINATOR_NONE);
    dominators_fill_u64(has_gt, back_edge_sources != NULL ? bit_words * 2 : bit_words, 0);
    idom[entry] = entry;
    vertices[0] = entry;
    parents[0] = 0;
    semi[0] = 0;

    // Bit 0: has_alternate_entry, Bit 1: has_gt_edges, Bit 2: has_back_edges.
    uint32_t flags = 0;
    uint32_t entered = 1;
    uint32_t* rpo_write = rpo_end;
    DominatorFrame* sp = stack;

    uint32_t block = entry;
    uint32_t next = s_off[entry];
    uint32_t end = s_off[(uint64_t)entry + 1];
    uint32_t cur_dfs = 0;
    dfs_begin[entry] = BUSTER_DOMINATOR_ACTIVE;

    for (;;)
    {
        if (next < end)
        {
            const uint32_t target = succ[next];
            next += 1;
            const uint32_t tb = dfs_begin[target];
            if (tb == BUSTER_DOMINATOR_NONE)
            {
                const uint32_t target_dfs = entered;
                entered += 1;
                idom[target] = block;
                vertices[target_dfs] = target;
                parents[target_dfs] = cur_dfs;
                semi[target_dfs] = cur_dfs;
                const uint32_t t_begin = s_off[target];
                const uint32_t t_end = s_off[(uint64_t)target + 1];
                if (t_begin == t_end)
                {
                    dfs_begin[target] = target_dfs;
                    rpo_write -= 1;
                    *rpo_write = target;
                }
                else
                {
                    dfs_begin[target] = target_dfs | BUSTER_DOMINATOR_ACTIVE;
                    *sp = (DominatorFrame){
                        .block = block,
                        .cur_dfs = cur_dfs,
                        .next = next,
                        .end = end,
                    };
                    sp += 1;
                    block = target;
                    cur_dfs = target_dfs;
                    next = t_begin;
                    end = t_end;
                }
            }
            else
            {
                const uint32_t active = tb >> 31;
                const uint32_t target_dfs = tb & ~BUSTER_DOMINATOR_ACTIVE;
                flags |= active ^ 1u;
                if (cur_dfs < target_dfs)
                {
                    const uint32_t prev = semi[target_dfs];
                    semi[target_dfs] = cur_dfs < prev ? cur_dfs : prev;
                }
                else
                {
                    const uint64_t is_gt = (uint64_t)(cur_dfs > target_dfs && target_dfs != 0);
                    flags |= (uint32_t)(is_gt << 1);
                    has_gt[target_dfs >> 6] |= is_gt << (target_dfs & 63);
                    if (back_edge_sources != NULL)
                    {
                        flags |= active << 2;
                        back_edge_sources[block >> 6] |= (uint64_t)active << (block & 63);
                    }
                }
            }
        }
        else
        {
            for (;;)
            {
                dfs_begin[block] = cur_dfs;
                rpo_write -= 1;
                *rpo_write = block;
                if (sp == stack)
                {
                    break;
                }
                sp -= 1;
                block = sp->block;
                cur_dfs = sp->cur_dfs;
                next = sp->next;
                end = sp->end;
                if (next < end)
                {
                    break;
                }
            }
            if (sp == stack && next >= end)
            {
                break;
            }
        }
    }

    uint32_t* const rpo = result->rpo;
    uint32_t* const rpo_index = result->rpo_index;
    const uint32_t finished = (uint32_t)(rpo_end - rpo_write);
    result->reachable_count = finished;
    if (finished == count)
    {
        for (uint32_t i = 0; i < count; i += 1)
        {
            rpo_index[rpo[i]] = i;
        }
    }
    else
    {
        const uint32_t shift = count - finished;
        for (uint32_t i = 0; i < finished; i += 1)
        {
            const uint32_t b = rpo[shift + i];
            rpo[i] = b;
            rpo_index[b] = i;
        }
        uint32_t* const preorder = result->preorder;
        dominators_fill_u32(rpo + finished, shift, BUSTER_DOMINATOR_NONE);
        // Set unreachable dfs_begin entries to 0 so dominators_semi_nca's `source > number` check skips them cleanly.
        const __m512i none = _mm512_set1_epi32((int)BUSTER_DOMINATOR_NONE);
        uint64_t i = 0;
        for (; i + 16 <= count; i += 16)
        {
            const __m512i d = _mm512_loadu_si512(dfs_begin + i);
            uint32_t unreach = (uint32_t)_mm512_cmpeq_epu32_mask(d, none);
            while (unreach != 0)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(unreach);
                unreach &= unreach - 1;
                dfs_begin[i + lane] = 0;
                idom[i + lane] = BUSTER_DOMINATOR_NONE;
                rpo_index[i + lane] = BUSTER_DOMINATOR_NONE;
                preorder[i + lane] = 0;
            }
        }
        #pragma clang loop vectorize(disable)
        for (; i < count; i += 1)
        {
            if (dfs_begin[i] == BUSTER_DOMINATOR_NONE)
            {
                dfs_begin[i] = 0;
                idom[i] = BUSTER_DOMINATOR_NONE;
                rpo_index[i] = BUSTER_DOMINATOR_NONE;
                preorder[i] = 0;
            }
        }
    }
    const DominatorOrderInfo info = {
        .has_alternate_entry = (flags & 1u) != 0,
        .has_gt_edges = (flags & 2u) != 0,
        .has_back_edges = (flags & 4u) != 0,
    };
    return info;
}

// Single-pass path-halving evaluation of the least semidominator on number's processed path up to, excluding, the
// first ancestor numbered below processed. Preserves links[x].least == min(semi) on [x, links[x].ancestor) with
// zero stack traffic and the same O(m log n) worst-case bound as full path compression.
static uint32_t dominators_evaluate(DominatorLink* links, uint32_t number, uint32_t processed)
{
    uint32_t x = number;
    uint32_t x_least = links[x].least;
    uint32_t best = x_least;
    uint32_t a = links[x].ancestor;
    while (a >= processed)
    {
        const uint32_t a_least = links[a].least;
        const uint32_t b = links[a].ancestor;
        links[x].ancestor = b;
        links[x].least = a_least < x_least ? a_least : x_least;
        best = a_least < best ? a_least : best;
        if (b < processed)
        {
            break;
        }
        x = b;
        x_least = links[b].least;
        best = x_least < best ? x_least : best;
        a = links[b].ancestor;
    }
    return best;
}

// Populate a compressed ancestor path on first use. A larger jump combines two equal-length
// jumps below the parent. Once populated, each vertex can service weighted-ancestor queries
// without climbing each contributing dominator-tree level.
static __attribute__((noinline)) uint32_t dominators_cached_ancestor(uint32_t candidate, uint32_t limit, const uint32_t* parents, DominatorLink* links, uint32_t* stack, uint32_t* ready, uint32_t reachable, bool* initialized)
{
    if (!*initialized)
    {
        *initialized = true;
        dominators_fill_u32(ready, ((uint64_t)reachable + 31) / 32, 0);
        ready[0] = 1;
        links[0] = (DominatorLink){0};
    }
    uint32_t length = 0;
    uint32_t top = candidate;
    while (!(ready[top >> 5] & (1u << (top & 31))))
    {
        stack[length] = top;
        length += 1;
        top = parents[top];
    }
    while (length != 0)
    {
        length -= 1;
        const uint32_t node = stack[length];
        const uint32_t parent = parents[node];
        const uint32_t skip = links[parent].ancestor;
        const uint32_t twice = links[skip].ancestor;
        const uint32_t above = links[parent].least - links[skip].least;
        const uint32_t further = links[skip].least - links[twice].least;
        links[node].ancestor = above == further ? twice : parent;
        links[node].least = links[parent].least + 1;
        ready[node >> 5] |= 1u << (node & 31);
    }
    while (candidate > limit)
    {
        const uint32_t skip = links[candidate].ancestor;
        candidate = skip > limit ? skip : parents[candidate];
    }
    return candidate;
}

// Sparse SEMI-NCA in DFS preorder numbers, reusing ws->frames (16*count bytes) for links (8*reachable) + stack
// (4*reachable) with zero extra scratch allocation. Packs links starting from min_gt + 1 with AVX-512 vpermt2d,
// evaluates with stackless path halving, and scans semi[i] < parents[i] 16 vertices per cycle.
static __attribute__((noinline)) void dominators_semi_nca(const DominatorCfg* cfg, Dominators* result, const DominatorScratch* ws, bool has_gt_edges)
{
    const uint32_t reachable = result->reachable_count;
    uint32_t* const idom = result->idom;
    const uint32_t* const dfs_begin = ws->dfs_begin;
    const uint64_t* const has_gt = ws->has_gt;
    const uint32_t* const vertices = ws->vertices;
    uint32_t* const parents = ws->parents;
    uint32_t* const semi = ws->semi;
    DominatorLink* const links = (DominatorLink*)ws->frames;
    uint32_t* const stack = (uint32_t*)(links + reachable);

    if (has_gt_edges)
    {
        const uint32_t* const p_off = cfg->predecessor_offsets;
        const uint32_t* const pred = cfg->predecessors;
        const uint64_t words = ((uint64_t)reachable + 63) / 64;
        uint64_t first_word = 0;
        while (first_word < words && has_gt[first_word] == 0)
        {
            first_word += 1;
        }
        const uint32_t min_gt = first_word < words ? (uint32_t)(first_word << 6) + (uint32_t)__builtin_ctzll(has_gt[first_word]) : reachable;

        // Every evaluation uses processed = number + 1 >= min_gt + 1, so links[0..min_gt] are never read.
        uint64_t i = (uint64_t)min_gt + 1;
        if (reachable - i >= 16)
        {
            const __m512i idx_lo = _mm512_setr_epi32(0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
            const __m512i idx_hi = _mm512_setr_epi32(8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31);
            for (; i + 16 <= reachable; i += 16)
            {
                const __m512i p = _mm512_loadu_si512(parents + i);
                const __m512i s = _mm512_loadu_si512(semi + i);
                _mm512_storeu_si512(links + i, _mm512_permutex2var_epi32(p, idx_lo, s));
                _mm512_storeu_si512(links + i + 8, _mm512_permutex2var_epi32(p, idx_hi, s));
            }
        }
        for (; i + 4 <= reachable; i += 4)
        {
            const __m128i p = _mm_loadu_si128((const __m128i*)(parents + i));
            const __m128i s = _mm_loadu_si128((const __m128i*)(semi + i));
            const __m256i pw = _mm256_cvtepu32_epi64(p);
            const __m256i sw = _mm256_cvtepu32_epi64(s);
            _mm256_storeu_si256((__m256i*)(links + i), _mm256_or_si256(pw, _mm256_slli_epi64(sw, 32)));
        }
        for (; i < reachable; i += 1)
        {
            links[i].ancestor = parents[i];
            links[i].least = semi[i];
        }

        for (uint64_t w = words; w > first_word;)
        {
            w -= 1;
            uint64_t bits = has_gt[w];
            const uint32_t base = (uint32_t)(w << 6);
            while (bits != 0)
            {
                const uint32_t bit = 63u - (uint32_t)__builtin_clzll(bits);
                bits ^= UINT64_C(1) << bit;
                const uint32_t number = base + bit;
                uint32_t least = semi[number];
                if (least != 0)
                {
                    const uint32_t block = vertices[number];
                    const uint32_t e_end = p_off[(uint64_t)block + 1];
                    for (uint32_t edge = p_off[block]; edge < e_end; edge += 1)
                    {
                        const uint32_t source = dfs_begin[pred[edge]];
                        if (source > number)
                        {
                            const uint32_t candidate = dominators_evaluate(links, source, number + 1);
                            least = candidate < least ? candidate : least;
                            if (least == 0)
                            {
                                break;
                            }
                        }
                    }
                    semi[number] = least;
                    links[number].least = least;
                }
            }
        }
    }

    bool initialized = false;
    uint32_t* const ready = result->preorder;
    uint64_t base = 0;
    for (; base + 16 <= reachable; base += 16)
    {
        const __m512i sv = _mm512_loadu_si512(semi + base);
        const __m512i pv = _mm512_loadu_si512(parents + base);
        uint32_t diff = (uint32_t)_mm512_cmplt_epu32_mask(sv, pv);
        while (diff != 0)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(diff);
            diff &= diff - 1;
            const uint32_t number = (uint32_t)base + lane;
            const uint32_t limit = semi[number];
            uint32_t candidate = 0;
            if (limit != 0)
            {
                candidate = parents[parents[number]];
                if (candidate > limit)
                {
                    candidate = parents[candidate];
                    if (candidate > limit)
                    {
                        candidate = parents[candidate];
                        if (candidate > limit)
                        {
                            candidate = parents[candidate];
                            if (candidate > limit)
                            {
                                candidate = dominators_cached_ancestor(candidate, limit, parents, links, stack, ready, reachable, &initialized);
                            }
                        }
                    }
                }
            }
            parents[number] = candidate;
            idom[vertices[number]] = vertices[candidate];
        }
    }
    for (; base < reachable; base += 1)
    {
        const uint32_t number = (uint32_t)base;
        const uint32_t limit = semi[number];
        if (limit < parents[number])
        {
            uint32_t candidate = 0;
            if (limit != 0)
            {
                candidate = parents[parents[number]];
                if (candidate > limit)
                {
                    candidate = parents[candidate];
                    if (candidate > limit)
                    {
                        candidate = parents[candidate];
                        if (candidate > limit)
                        {
                            candidate = parents[candidate];
                            if (candidate > limit)
                            {
                                candidate = dominators_cached_ancestor(candidate, limit, parents, links, stack, ready, reachable, &initialized);
                            }
                        }
                    }
                }
            }
            parents[number] = candidate;
            idom[vertices[number]] = vertices[candidate];
        }
    }
    // If cached_ancestor borrowed preorder for its ready bitset on a graph with unreachable blocks, restore zeros.
    if (initialized && reachable < result->block_count)
    {
        dominators_fill_u32(ready, ((uint64_t)reachable + 31) / 32, 0);
    }
}

static bool dominators_bit(const uint64_t* row, uint32_t bit)
{
    return ((row[bit >> 6] >> (bit & 63)) & 1) != 0;
}

static void dominators_set(uint64_t* row, uint32_t bit)
{
    row[bit >> 6] |= UINT64_C(1) << (bit & 63);
}

// Branch-free, stackless 3-pass dominator tree & interval builder:
// 1) Fused reverse RPO child counting + subtree-size aggregation, then AVX-512 prefix sum for tree_offsets.
// 2) Fused descending scatter of tree_children AND relative sibling preorder offsets (zero nested loops).
// 3) Fused forward RPO accumulation of absolute preorder numbers and subtree_end intervals.
static __attribute__((noinline)) void dominators_tree(Dominators* result, uint32_t* rem)
{
    const uint32_t count = result->block_count;
    const uint32_t entry = result->entry;
    const uint32_t reachable = result->reachable_count;
    const uint32_t* const idom = result->idom;
    const uint32_t* const rpo = result->rpo;
    uint32_t* const offsets = result->tree_offsets;
    uint32_t* const children = result->tree_children;
    uint32_t* const preorder = result->preorder;
    uint32_t* const subtree_end = result->subtree_end;

    dominators_fill_u32(offsets, count, 0);
    if (reachable == count)
    {
        dominators_fill_u32(subtree_end, count, 1);
    }
    else
    {
        dominators_fill_u32(subtree_end, count, 0);
        for (uint32_t i = 0; i < reachable; i += 1)
        {
            subtree_end[rpo[i]] = 1;
        }
    }

    for (uint32_t i = reachable; i > 1;)
    {
        i -= 1;
        const uint32_t b = rpo[i];
        const uint32_t p = idom[b];
        offsets[p] += 1;
        subtree_end[p] += subtree_end[b];
    }

    uint32_t end = 0;
    uint64_t idx = 0;
    if (count >= 16)
    {
        const __m512i idx_3_11 = _mm512_setr_epi32(0, 0, 0, 0, 3, 3, 3, 3, 0, 0, 0, 0, 11, 11, 11, 11);
        const __m512i idx_7 = _mm512_set1_epi32(7);
        for (; idx + 16 <= count; idx += 16)
        {
            __m512i v = _mm512_loadu_si512(offsets + idx);
            v = _mm512_add_epi32(v, _mm512_bslli_epi128(v, 4));
            v = _mm512_add_epi32(v, _mm512_bslli_epi128(v, 8));
            v = _mm512_add_epi32(v, _mm512_maskz_permutexvar_epi32(0xf0f0, idx_3_11, v));
            v = _mm512_add_epi32(v, _mm512_maskz_permutexvar_epi32(0xff00, idx_7, v));
            v = _mm512_add_epi32(v, _mm512_set1_epi32((int)end));
            _mm512_storeu_si512(offsets + idx, v);
            end = (uint32_t)_mm_extract_epi32(_mm512_extracti32x4_epi32(v, 3), 3);
        }
    }
    for (; idx < count; idx += 1)
    {
        end += offsets[idx];
        offsets[idx] = end;
    }
    offsets[count] = end;

    if (count < 16)
    {
        // Element-width copy avoids Zen 5 4B->16B STLF stalls on tiny CFGs right after scalar subtree_end writes.
        #pragma clang loop vectorize(disable)
        for (uint32_t k = 0; k < count; k += 1)
        {
            rem[k] = subtree_end[k];
        }
    }
    else
    {
        dominators_copy_u32(rem, subtree_end, count);
    }

    // Filling each parent's interval backwards restores offsets[] to interval starts, leaves tree_children in
    // ascending block order, and assigns each child its exact relative preorder offset within its parent's subtree.
    if (reachable == count)
    {
        for (uint32_t block = count; block > entry + 1;)
        {
            block -= 1;
            const uint32_t parent = idom[block];
            const uint32_t pos = offsets[parent] - 1;
            offsets[parent] = pos;
            children[pos] = block;
            const uint32_t start_off = rem[parent] - subtree_end[block];
            rem[parent] = start_off;
            preorder[block] = start_off;
        }
        for (uint32_t block = entry; block != 0;)
        {
            block -= 1;
            const uint32_t parent = idom[block];
            const uint32_t pos = offsets[parent] - 1;
            offsets[parent] = pos;
            children[pos] = block;
            const uint32_t start_off = rem[parent] - subtree_end[block];
            rem[parent] = start_off;
            preorder[block] = start_off;
        }
    }
    else
    {
        for (uint32_t block = count; block > entry + 1;)
        {
            block -= 1;
            const uint32_t parent = idom[block];
            if (parent != BUSTER_DOMINATOR_NONE)
            {
                const uint32_t pos = offsets[parent] - 1;
                offsets[parent] = pos;
                children[pos] = block;
                const uint32_t start_off = rem[parent] - subtree_end[block];
                rem[parent] = start_off;
                preorder[block] = start_off;
            }
        }
        for (uint32_t block = entry; block != 0;)
        {
            block -= 1;
            const uint32_t parent = idom[block];
            if (parent != BUSTER_DOMINATOR_NONE)
            {
                const uint32_t pos = offsets[parent] - 1;
                offsets[parent] = pos;
                children[pos] = block;
                const uint32_t start_off = rem[parent] - subtree_end[block];
                rem[parent] = start_off;
                preorder[block] = start_off;
            }
        }
    }

    preorder[entry] = 0;
    for (uint32_t i = 1; i < reachable; i += 1)
    {
        const uint32_t b = rpo[i];
        const uint32_t pre = preorder[b] + preorder[idom[b]];
        preorder[b] = pre;
        subtree_end[b] += pre;
    }
}

static bool dominators_dominates(const Dominators* dominators, uint32_t dominator, uint32_t block)
{
    bool result = dominator < dominators->block_count && block < dominators->block_count;
    if (result)
    {
        result = dominators->idom[dominator] != BUSTER_DOMINATOR_NONE && dominators->idom[block] != BUSTER_DOMINATOR_NONE;
        result = result && dominators->preorder[dominator] <= dominators->preorder[block];
        result = result && dominators->preorder[block] < dominators->subtree_end[dominator];
    }
    return result;
}

// Propagate pending 512-bit frontier packets up the dominator tree in reverse RPO.
// Branchless 512-bit OR loop tracks whether any bit changed; stops propagation cleanly when parent already holds all
// bits (e.g. fan-in) without branching per packet. Entry strictly dominates every other reachable block, so nothing
// ever propagates to entry.
static __attribute__((noinline)) void dominators_frontiers_propagate(Dominators* result, uint32_t* low, uint32_t* high)
{
    const uint32_t entry = result->entry;
    const uint32_t reachable = result->reachable_count;
    const uint64_t row_words = result->row_words;
    const uint32_t* const idom = result->idom;
    const uint32_t* const rpo = result->rpo;
    const uint32_t* const tree_offsets = result->tree_offsets;
    const uint32_t* const tree_children = result->tree_children;
    uint64_t* const frontiers = result->frontiers;

    for (uint32_t order = reachable; order > 1;)
    {
        order -= 1;
        const uint32_t block = rpo[order];
        const uint32_t raw_high = high[block];
        if (raw_high == 0)
        {
            continue;
        }
        const uint32_t limit = raw_high & ~BUSTER_DOMINATOR_ACTIVE;
        const uint32_t first_pkt = low[block];
        uint64_t* const row = frontiers + (uint64_t)block * row_words;
        if ((raw_high & BUSTER_DOMINATOR_ACTIVE) != 0)
        {
            const uint32_t c_end = tree_offsets[(uint64_t)block + 1];
            for (uint32_t c = tree_offsets[block]; c < c_end; c += 1)
            {
                const uint32_t child = tree_children[c];
                const uint32_t pkt = child >> 9;
                if (pkt >= first_pkt && pkt < limit)
                {
                    row[child >> 6] &= ~(UINT64_C(1) << (child & 63));
                }
            }
        }
        const uint32_t parent = idom[block];
        if (parent != entry)
        {
            uint64_t* const dest = frontiers + (uint64_t)parent * row_words;
            uint32_t changed = 0;
            for (uint32_t packet = first_pkt; packet < limit; packet += 1)
            {
                const uint64_t word = (uint64_t)packet * BUSTER_DOMINATOR_VECTOR_WORDS;
                const __m512i d = _mm512_load_si512(dest + word);
                const __m512i merged = _mm512_or_si512(d, _mm512_load_si512(row + word));
                _mm512_store_si512(dest + word, merged);
                changed |= (uint32_t)_mm512_cmpneq_epi64_mask(merged, d);
            }
            if (changed != 0)
            {
                const uint32_t p_raw = high[parent];
                const uint32_t p_limit = p_raw & ~BUSTER_DOMINATOR_ACTIVE;
                low[parent] = p_limit == 0 || first_pkt < low[parent] ? first_pkt : low[parent];
                high[parent] = BUSTER_DOMINATOR_ACTIVE | (limit > p_limit ? limit : p_limit);
            }
        }
    }
}

static void dominators_mark_pending(uint32_t* low, uint32_t* high, uint32_t runner, uint32_t packet)
{
    const uint32_t raw = high[runner];
    low[runner] = raw == 0 || packet < low[runner] ? packet : low[runner];
    high[runner] = packet + 1 > raw ? packet + 1 : raw;
}

// Rare cold helper when entry itself has incoming predecessors (e.g. a loop headed at entry).
// Marks bit entry in frontiers[entry] and walks up to 3 hops per incoming edge, marking pending entries if needed.
static __attribute__((noinline)) bool dominators_frontiers_entry(const DominatorCfg* cfg, Dominators* result, uint32_t* low, uint32_t* high)
{
    const uint32_t count = cfg->block_count;
    const uint32_t entry = cfg->entry;
    const bool all_reachable = result->reachable_count == count;
    const uint64_t row_words = result->row_words;
    const uint32_t* const p_off = cfg->predecessor_offsets;
    const uint32_t* const pred = cfg->predecessors;
    const uint32_t* const idom = result->idom;
    const uint32_t* const rpo_index = result->rpo_index;
    uint64_t* const frontiers = result->frontiers;
    const uint64_t word = entry >> 6;
    const uint64_t bit = UINT64_C(1) << (entry & 63);
    const uint32_t packet = entry >> 9;
    const uint32_t entry_end = p_off[(uint64_t)entry + 1];
    bool entry_marked = false;
    bool pending = false;

    for (uint32_t edge = p_off[entry]; edge < entry_end; edge += 1)
    {
        uint32_t runner = pred[edge];
        if (!all_reachable && rpo_index[runner] == BUSTER_DOMINATOR_NONE)
        {
            continue;
        }
        if (!entry_marked)
        {
            frontiers[(uint64_t)entry * row_words + word] |= bit;
            entry_marked = true;
        }
        if (runner == entry)
        {
            continue;
        }
        for (uint32_t step = 0; step < 3; step += 1)
        {
            uint64_t* const slot = frontiers + (uint64_t)runner * row_words + word;
            if ((*slot & bit) != 0)
            {
                break;
            }
            *slot |= bit;
            const uint32_t parent = idom[runner];
            if (parent == entry)
            {
                break;
            }
            if (step == 2)
            {
                pending = true;
                dominators_mark_pending(low, high, runner, packet);
                break;
            }
            runner = parent;
        }
    }
    return pending;
}

// Dominance frontiers: AVX-512 join scan with 3 unrolled direct ancestor hops and zero calls inside the hot loop.
// Only paths strictly longer than 3 hops mark low/high for reverse-RPO 512-bit propagation, keeping DF_up sparse on
// real functions while bounding deep ladders and chains to O(B * row_words).
static __attribute__((noinline)) void dominators_frontiers(const DominatorCfg* cfg, Dominators* result, uint32_t* low, uint32_t* high)
{
    const uint32_t count = cfg->block_count;
    const uint32_t entry = cfg->entry;
    const bool all_reachable = result->reachable_count == count;
    const uint64_t row_words = result->row_words;
    const uint32_t* const p_off = cfg->predecessor_offsets;
    const uint32_t* const pred = cfg->predecessors;
    const uint32_t* const idom = result->idom;
    const uint32_t* const rpo_index = result->rpo_index;
    uint64_t* const frontiers = result->frontiers;

    dominators_fill_u64(frontiers, (uint64_t)count * row_words, 0);
    if (result->reachable_count > 4)
    {
        dominators_fill_u32(high, count, 0);
    }
    bool pending = false;

    if (p_off[entry] < p_off[(uint64_t)entry + 1])
    {
        pending = dominators_frontiers_entry(cfg, result, low, high);
    }

    const __m512i one = _mm512_set1_epi32(1);
    for (uint64_t first = 0; first < count; first += 16)
    {
        const uint32_t width = count - first >= 16 ? 16 : (uint32_t)(count - first);
        const __mmask16 active = (__mmask16)_bzhi_u32(UINT16_MAX, width);
        const __m512i p0 = _mm512_maskz_loadu_epi32(active, p_off + first);
        const __m512i p1 = _mm512_maskz_loadu_epi32(active, p_off + first + 1);
        uint32_t mask = (uint32_t)_mm512_mask_cmpgt_epu32_mask(active, _mm512_sub_epi32(p1, p0), one);
        while (mask != 0)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(mask);
            mask &= mask - 1;
            const uint32_t block = (uint32_t)first + lane;
            if (block == entry || (!all_reachable && rpo_index[block] == BUSTER_DOMINATOR_NONE))
            {
                continue;
            }
            const uint32_t stop = idom[block];
            const uint64_t word = block >> 6;
            const uint64_t bit = UINT64_C(1) << (block & 63);
            const uint32_t end = p_off[(uint64_t)block + 1];
            for (uint32_t edge = p_off[block]; edge < end; edge += 1)
            {
                uint32_t runner = pred[edge];
                if (runner == stop || (!all_reachable && rpo_index[runner] == BUSTER_DOMINATOR_NONE))
                {
                    continue;
                }
                uint64_t* slot = frontiers + (uint64_t)runner * row_words + word;
                if ((*slot & bit) != 0)
                {
                    continue;
                }
                *slot |= bit;
                uint32_t parent = idom[runner];
                if (parent == stop)
                {
                    continue;
                }
                runner = parent;
                slot = frontiers + (uint64_t)runner * row_words + word;
                if ((*slot & bit) != 0)
                {
                    continue;
                }
                *slot |= bit;
                parent = idom[runner];
                if (parent == stop)
                {
                    continue;
                }
                runner = parent;
                slot = frontiers + (uint64_t)runner * row_words + word;
                if ((*slot & bit) != 0)
                {
                    continue;
                }
                *slot |= bit;
                parent = idom[runner];
                if (parent == stop)
                {
                    continue;
                }
                pending = true;
                dominators_mark_pending(low, high, runner, block >> 9);
            }
        }
    }

    if (pending)
    {
        dominators_frontiers_propagate(result, low, high);
    }
}

// Cold SCC pass (Kosaraju reverse BFS) invoked only when a non-dominating DFS back edge exists.
// Uses a single BFS queue (queue[0..tail) holds the SCC members directly) and exits immediately once all reachable
// blocks have been visited, avoiding O(E) redundant edge scans on large SCCs.
static __attribute__((noinline)) void dominators_components_scc(const DominatorCfg* cfg, Dominators* result, uint32_t* queue, const uint32_t* witnesses, uint32_t witness_count, uint64_t* visited, uint64_t* is_witness)
{
    const uint32_t count = cfg->block_count;
    const uint32_t reachable = result->reachable_count;
    const bool all_reachable = reachable == count;
    const uint32_t* const p_off = cfg->predecessor_offsets;
    const uint32_t* const pred = cfg->predecessors;
    const uint32_t* const rpo = result->rpo;
    const uint32_t* const rpo_index = result->rpo_index;
    uint8_t* const irreducible = result->irreducible;
    const uint64_t words = ((uint64_t)count + 63) / 64;

    dominators_zero_u8(irreducible, count);
    dominators_fill_u64(visited, words * 2, 0);
    for (uint32_t i = 0; i < witness_count; i += 1)
    {
        dominators_set(is_witness, witnesses[i]);
    }

    uint32_t remaining = witness_count;
    uint32_t unvisited = reachable;
    for (uint32_t order = 0; remaining != 0 && order < reachable; order += 1)
    {
        const uint32_t root = rpo[order];
        uint64_t* const root_slot = visited + (root >> 6);
        const uint64_t root_bit = UINT64_C(1) << (root & 63);
        if ((*root_slot & root_bit) != 0)
        {
            continue;
        }
        *root_slot |= root_bit;
        unvisited -= 1;
        queue[0] = root;
        uint64_t head = 0;
        uint64_t tail = 1;
        uint32_t found = (uint32_t)((is_witness[root >> 6] >> (root & 63)) & 1);
        if (all_reachable)
        {
            while (head < tail && unvisited != 0)
            {
                const uint32_t block = queue[head];
                head += 1;
                const uint32_t e_end = p_off[(uint64_t)block + 1];
                for (uint32_t edge = p_off[block]; edge < e_end; edge += 1)
                {
                    const uint32_t source = pred[edge];
                    uint64_t* const slot = visited + (source >> 6);
                    const uint64_t bit = UINT64_C(1) << (source & 63);
                    if ((*slot & bit) == 0)
                    {
                        *slot |= bit;
                        queue[tail] = source;
                        tail += 1;
                        found += (uint32_t)((is_witness[source >> 6] >> (source & 63)) & 1);
                        unvisited -= 1;
                        if (unvisited == 0)
                        {
                            break;
                        }
                    }
                }
            }
        }
        else
        {
            while (head < tail && unvisited != 0)
            {
                const uint32_t block = queue[head];
                head += 1;
                const uint32_t e_end = p_off[(uint64_t)block + 1];
                for (uint32_t edge = p_off[block]; edge < e_end; edge += 1)
                {
                    const uint32_t source = pred[edge];
                    uint64_t* const slot = visited + (source >> 6);
                    const uint64_t bit = UINT64_C(1) << (source & 63);
                    if ((*slot & bit) == 0 && rpo_index[source] != BUSTER_DOMINATOR_NONE)
                    {
                        *slot |= bit;
                        queue[tail] = source;
                        tail += 1;
                        found += (uint32_t)((is_witness[source >> 6] >> (source & 63)) & 1);
                        unvisited -= 1;
                        if (unvisited == 0)
                        {
                            break;
                        }
                    }
                }
            }
        }
        if (found != 0)
        {
            remaining -= found;
            if (tail == count)
            {
                memset(irreducible, 1, count);
            }
            else
            {
                for (uint64_t i = 0; i < tail; i += 1)
                {
                    irreducible[queue[i]] = 1;
                }
            }
        }
    }
}

// Classify DFS-ancestor edges from marked back-edge sources into natural loop headers and irreducibility witnesses.
// For any reachable edge block -> target, rpo_index[target] <= rpo_index[block] iff target is on block's DFS stack
// (all tree, forward, and cross edges finish target strictly before block), avoiding dfs_begin reads completely.
static __attribute__((noinline)) uint32_t dominators_components(const DominatorCfg* cfg, Dominators* result, const uint64_t* back_edge_sources, uint32_t* queue, uint64_t* header_bits, uint64_t* scc_bits, bool* any_irreducible)
{
    const uint32_t count = cfg->block_count;
    const uint32_t* const s_off = cfg->successor_offsets;
    const uint32_t* const succ = cfg->successors;
    const uint32_t* const rpo_index = result->rpo_index;
    const uint32_t* const preorder = result->preorder;
    const uint32_t* const subtree_end = result->subtree_end;
    uint32_t* const witnesses = result->loop_depth;
    uint32_t witness_count = 0;
    uint32_t loop_count = 0;
    const uint64_t words = ((uint64_t)count + 63) / 64;

    dominators_fill_u64(header_bits, words, 0);
    for (uint64_t w = 0; w < words; w += 1)
    {
        uint64_t bits = back_edge_sources[w];
        const uint32_t base = (uint32_t)(w << 6);
        while (bits != 0)
        {
            const uint32_t block = base + (uint32_t)__builtin_ctzll(bits);
            bits &= bits - 1;
            const uint32_t b_rpo = rpo_index[block];
            const uint32_t b_pre = preorder[block];
            bool irregular = false;
            uint32_t edge = s_off[block];
            const uint32_t e_end = s_off[(uint64_t)block + 1];
            if (e_end - edge >= 8)
            {
                const __m256i b_rpo_v = _mm256_set1_epi32((int)b_rpo);
                for (; edge + 8 <= e_end; edge += 8)
                {
                    const __m256i targets = _mm256_loadu_si256((const __m256i*)(succ + edge));
                    const __m256i trpo = _mm256_i32gather_epi32((const int*)rpo_index, targets, 4);
                    uint32_t back_mask = (uint32_t)_mm256_cmple_epu32_mask(trpo, b_rpo_v);
                    while (back_mask != 0)
                    {
                        const uint32_t lane = (uint32_t)__builtin_ctz(back_mask);
                        back_mask &= back_mask - 1;
                        const uint32_t target = succ[edge + lane];
                        if (preorder[target] <= b_pre && b_pre < subtree_end[target])
                        {
                            uint64_t* const h_slot = header_bits + (target >> 6);
                            const uint64_t h_bit = UINT64_C(1) << (target & 63);
                            const uint64_t prev = *h_slot;
                            *h_slot = prev | h_bit;
                            loop_count += (uint32_t)((prev & h_bit) == 0);
                        }
                        else
                        {
                            irregular = true;
                        }
                    }
                }
            }
            for (; edge < e_end; edge += 1)
            {
                const uint32_t target = succ[edge];
                if (rpo_index[target] <= b_rpo)
                {
                    if (preorder[target] <= b_pre && b_pre < subtree_end[target])
                    {
                        uint64_t* const h_slot = header_bits + (target >> 6);
                        const uint64_t h_bit = UINT64_C(1) << (target & 63);
                        const uint64_t prev = *h_slot;
                        *h_slot = prev | h_bit;
                        loop_count += (uint32_t)((prev & h_bit) == 0);
                    }
                    else
                    {
                        irregular = true;
                    }
                }
            }
            if (irregular)
            {
                witnesses[witness_count] = block;
                witness_count += 1;
            }
        }
    }
    *any_irreducible = witness_count != 0;
    if (witness_count == 0)
    {
        dominators_zero_u8(result->irreducible, count);
    }
    else
    {
        dominators_components_scc(cfg, result, queue, witnesses, witness_count, scc_bits, scc_bits + words);
    }
    return loop_count;
}

// The outermost discovered loop containing loop, by union-find with path compression.
static uint32_t dominators_outermost(uint32_t* outer, uint32_t loop)
{
    uint32_t root = loop;
    while (outer[root] != root)
    {
        root = outer[root];
    }
    uint32_t step = loop;
    while (outer[step] != root)
    {
        const uint32_t next = outer[step];
        outer[step] = root;
        step = next;
    }
    return root;
}

// Single-loop / innermost-loop reverse walk with zero inner-loop spills and subtree-size early exit:
// every block in header's natural loop lies in header's dominator subtree (size <= h_end - h_pre), so once
// size == max_size every reachable block dominated by header is already in body.
static __attribute__((noinline)) void dominators_discover_innermost(const DominatorCfg* cfg, Dominators* result, uint32_t loop, uint32_t* stack, bool any_irreducible)
{
    const bool all_reachable = result->reachable_count == cfg->block_count;
    const uint32_t* const offsets = cfg->predecessor_offsets;
    const uint32_t* const predecessors = cfg->predecessors;
    const uint32_t* const rpo_index = result->rpo_index;
    const uint32_t* const preorder = result->preorder;
    const uint32_t* const subtree_end = result->subtree_end;
    uint32_t* const block_loop = result->block_loop;
    const uint64_t row_words = result->row_words;
    const uint32_t header = result->loop_header[loop];
    const uint32_t h_pre = preorder[header];
    const uint32_t h_end = subtree_end[header];
    const uint32_t max_size = h_end - h_pre;
    uint64_t* const body = result->loop_bodies + (uint64_t)loop * row_words;

    dominators_init_body_row(body, row_words, header);

    uint32_t size = 1;
    uint8_t irreducible = any_irreducible ? result->irreducible[header] : 0;
    const bool check_irred = any_irreducible && irreducible == 0;
    block_loop[header] = loop;
    uint64_t depth = 0;

    if (max_size > 1)
    {
        const uint32_t h_off_end = offsets[(uint64_t)header + 1];
        for (uint32_t edge = offsets[header]; edge < h_off_end; edge += 1)
        {
            const uint32_t source = predecessors[edge];
            if (source == header || (!all_reachable && rpo_index[source] == BUSTER_DOMINATOR_NONE))
            {
                continue;
            }
            const uint32_t s_pre = preorder[source];
            if (h_pre <= s_pre && s_pre < h_end)
            {
                uint64_t* const slot = body + (source >> 6);
                const uint64_t bit = UINT64_C(1) << (source & 63);
                if ((*slot & bit) == 0)
                {
                    *slot |= bit;
                    block_loop[source] = loop;
                    size += 1;
                    if (check_irred)
                    {
                        irreducible |= result->irreducible[source];
                    }
                    stack[depth] = source;
                    depth += 1;
                    if (size == max_size)
                    {
                        break;
                    }
                }
            }
        }
    }

    if (depth != 0 && size < max_size)
    {
        if (all_reachable && (!check_irred || irreducible != 0))
        {
            while (depth != 0 && size < max_size)
            {
                depth -= 1;
                const uint32_t walked = stack[depth];
                const uint32_t e_end = offsets[(uint64_t)walked + 1];
                for (uint32_t edge = offsets[walked]; edge < e_end; edge += 1)
                {
                    const uint32_t source = predecessors[edge];
                    uint64_t* const slot = body + (source >> 6);
                    const uint64_t bit = UINT64_C(1) << (source & 63);
                    if ((*slot & bit) == 0)
                    {
                        *slot |= bit;
                        block_loop[source] = loop;
                        size += 1;
                        stack[depth] = source;
                        depth += 1;
                        if (size == max_size)
                        {
                            break;
                        }
                    }
                }
            }
        }
        else
        {
            const uint8_t* const blk_irred = result->irreducible;
            const bool need_irred = check_irred && irreducible == 0;
            while (depth != 0 && size < max_size)
            {
                depth -= 1;
                const uint32_t walked = stack[depth];
                const uint32_t e_end = offsets[(uint64_t)walked + 1];
                for (uint32_t edge = offsets[walked]; edge < e_end; edge += 1)
                {
                    const uint32_t source = predecessors[edge];
                    uint64_t* const slot = body + (source >> 6);
                    const uint64_t bit = UINT64_C(1) << (source & 63);
                    if ((*slot & bit) == 0 && (all_reachable || rpo_index[source] != BUSTER_DOMINATOR_NONE))
                    {
                        *slot |= bit;
                        block_loop[source] = loop;
                        size += 1;
                        if (need_irred)
                        {
                            irreducible |= blk_irred[source];
                        }
                        stack[depth] = source;
                        depth += 1;
                        if (size == max_size)
                        {
                            break;
                        }
                    }
                }
            }
        }
    }

    result->loop_size[loop] = size;
    result->loop_irreducible[loop] = irreducible;
}

// Cold helper for absorbing an already-discovered inner natural loop during the reverse walk.
// Returns the absorbed outermost inner loop id, or BUSTER_DOMINATOR_NONE if claimed already belongs to loop.
static __attribute__((noinline)) uint32_t dominators_absorb_inner(Dominators* result, uint32_t loop, uint32_t claimed, uint32_t* outer, uint64_t* body)
{
    uint32_t absorbed = BUSTER_DOMINATOR_NONE;
    const uint32_t inner = dominators_outermost(outer, claimed);
    if (inner != loop)
    {
        outer[inner] = loop;
        result->loop_parent[inner] = loop;
        const uint64_t row_words = result->row_words;
        const uint64_t* const inner_body = result->loop_bodies + (uint64_t)inner * row_words;
        for (uint64_t word = 0; word < row_words; word += BUSTER_DOMINATOR_VECTOR_WORDS)
        {
            const __m512i merged = _mm512_or_si512(_mm512_load_si512(body + word), _mm512_load_si512(inner_body + word));
            _mm512_store_si512(body + word, merged);
        }
        absorbed = inner;
    }
    return absorbed;
}

// Reverse worklist walk for an outer natural loop with header/tree state kept out of live registers.
static __attribute__((noinline)) void dominators_discover_walk(const DominatorCfg* cfg, Dominators* result, uint32_t loop, uint32_t size, uint32_t max_size, uint8_t irreducible, bool check_irred, uint64_t* body, uint32_t* outer, uint32_t* stack, uint64_t depth)
{
    const bool all_reachable = result->reachable_count == cfg->block_count;
    const uint32_t* const offsets = cfg->predecessor_offsets;
    const uint32_t* const predecessors = cfg->predecessors;
    uint32_t* const block_loop = result->block_loop;

    if (all_reachable && (!check_irred || irreducible != 0))
    {
        while (depth != 0 && size < max_size)
        {
            depth -= 1;
            const uint32_t walked = stack[depth];
            const uint32_t e_end = offsets[(uint64_t)walked + 1];
            for (uint32_t edge = offsets[walked]; edge < e_end; edge += 1)
            {
                const uint32_t source = predecessors[edge];
                uint64_t* const slot = body + (source >> 6);
                const uint64_t bit = UINT64_C(1) << (source & 63);
                if ((*slot & bit) == 0)
                {
                    const uint32_t claimed = block_loop[source];
                    if (claimed == BUSTER_DOMINATOR_NONE)
                    {
                        *slot |= bit;
                        block_loop[source] = loop;
                        size += 1;
                        stack[depth] = source;
                        depth += 1;
                    }
                    else
                    {
                        const uint32_t inner = dominators_absorb_inner(result, loop, claimed, outer, body);
                        if (inner != BUSTER_DOMINATOR_NONE)
                        {
                            size += result->loop_size[inner];
                            stack[depth] = result->loop_header[inner];
                            depth += 1;
                        }
                    }
                    if (size == max_size)
                    {
                        break;
                    }
                }
            }
        }
    }
    else
    {
        const uint32_t* const rpo_index = result->rpo_index;
        const uint8_t* const blk_irred = result->irreducible;
        const bool need_irred = check_irred && irreducible == 0;
        while (depth != 0 && size < max_size)
        {
            depth -= 1;
            const uint32_t walked = stack[depth];
            const uint32_t e_end = offsets[(uint64_t)walked + 1];
            for (uint32_t edge = offsets[walked]; edge < e_end; edge += 1)
            {
                const uint32_t source = predecessors[edge];
                uint64_t* const slot = body + (source >> 6);
                const uint64_t bit = UINT64_C(1) << (source & 63);
                if ((*slot & bit) == 0 && (all_reachable || rpo_index[source] != BUSTER_DOMINATOR_NONE))
                {
                    const uint32_t claimed = block_loop[source];
                    if (claimed == BUSTER_DOMINATOR_NONE)
                    {
                        *slot |= bit;
                        block_loop[source] = loop;
                        size += 1;
                        if (need_irred)
                        {
                            irreducible |= blk_irred[source];
                        }
                        stack[depth] = source;
                        depth += 1;
                    }
                    else
                    {
                        const uint32_t inner = dominators_absorb_inner(result, loop, claimed, outer, body);
                        if (inner != BUSTER_DOMINATOR_NONE)
                        {
                            size += result->loop_size[inner];
                            if (need_irred)
                            {
                                irreducible |= result->loop_irreducible[inner];
                            }
                            stack[depth] = result->loop_header[inner];
                            depth += 1;
                        }
                    }
                    if (size == max_size)
                    {
                        break;
                    }
                }
            }
        }
    }

    result->loop_size[loop] = size;
    result->loop_irreducible[loop] = irreducible;
}

// Call-free single-vector (<= 512 blocks) reducible loop discovery for all-reachable CFGs.
// Uses compile-time constant 64-byte row stride (no imul) and single-ZMM body init/merge with subtree-size exit.
static __attribute__((noinline)) void dominators_discover_compact(const DominatorCfg* cfg, Dominators* result, const uint32_t* ordered_loops, uint32_t* outer, uint32_t* stack)
{
    const uint32_t loop_count = result->loop_count;
    const uint32_t* const offsets = cfg->predecessor_offsets;
    const uint32_t* const predecessors = cfg->predecessors;
    const uint32_t* const preorder = result->preorder;
    const uint32_t* const subtree_end = result->subtree_end;
    uint32_t* const block_loop = result->block_loop;
    uint64_t* const bodies = result->loop_bodies;

    for (uint32_t idx = loop_count - 1; idx != 0;)
    {
        idx -= 1;
        const uint32_t loop = ordered_loops[idx];
        const uint32_t header = result->loop_header[loop];
        const uint32_t h_pre = preorder[header];
        const uint32_t h_end = subtree_end[header];
        const uint32_t max_size = h_end - h_pre;
        uint64_t* const body = bodies + (uint64_t)loop * BUSTER_DOMINATOR_VECTOR_WORDS;
        uint32_t size = 1;
        outer[loop] = loop;
        block_loop[header] = loop;
        bool body_written = false;
        uint64_t depth = 0;

        if (max_size > 1)
        {
            const uint32_t h_off_end = offsets[(uint64_t)header + 1];
            for (uint32_t edge = offsets[header]; edge < h_off_end; edge += 1)
            {
                const uint32_t source = predecessors[edge];
                if (source == header)
                {
                    continue;
                }
                const uint32_t s_pre = preorder[source];
                if (h_pre <= s_pre && s_pre < h_end)
                {
                    if (body_written && dominators_bit(body, source))
                    {
                        continue;
                    }
                    const uint32_t claimed = block_loop[source];
                    if (claimed == BUSTER_DOMINATOR_NONE)
                    {
                        if (!body_written)
                        {
                            const __mmask8 lane = (__mmask8)(1u << (header >> 6));
                            _mm512_store_si512(body, _mm512_maskz_set1_epi64(lane, (long long)(UINT64_C(1) << (header & 63))));
                            body_written = true;
                        }
                        block_loop[source] = loop;
                        dominators_set(body, source);
                        size += 1;
                        stack[depth] = source;
                        depth += 1;
                    }
                    else
                    {
                        const uint32_t inner = dominators_outermost(outer, claimed);
                        if (inner != loop)
                        {
                            outer[inner] = loop;
                            result->loop_parent[inner] = loop;
                            const uint64_t* const inner_body = bodies + (uint64_t)inner * BUSTER_DOMINATOR_VECTOR_WORDS;
                            if (!body_written)
                            {
                                const __mmask8 lane = (__mmask8)(1u << (header >> 6));
                                const __m512i h_vec = _mm512_maskz_set1_epi64(lane, (long long)(UINT64_C(1) << (header & 63)));
                                _mm512_store_si512(body, _mm512_or_si512(_mm512_load_si512(inner_body), h_vec));
                                body_written = true;
                            }
                            else
                            {
                                _mm512_store_si512(body, _mm512_or_si512(_mm512_load_si512(body), _mm512_load_si512(inner_body)));
                            }
                            size += result->loop_size[inner];
                            stack[depth] = result->loop_header[inner];
                            depth += 1;
                        }
                    }
                    if (size == max_size)
                    {
                        break;
                    }
                }
            }
        }
        if (!body_written)
        {
            const __mmask8 lane = (__mmask8)(1u << (header >> 6));
            _mm512_store_si512(body, _mm512_maskz_set1_epi64(lane, (long long)(UINT64_C(1) << (header & 63))));
        }

        while (depth != 0 && size < max_size)
        {
            depth -= 1;
            const uint32_t walked = stack[depth];
            const uint32_t e_end = offsets[(uint64_t)walked + 1];
            for (uint32_t edge = offsets[walked]; edge < e_end; edge += 1)
            {
                const uint32_t source = predecessors[edge];
                uint64_t* const slot = body + (source >> 6);
                const uint64_t bit = UINT64_C(1) << (source & 63);
                if ((*slot & bit) == 0)
                {
                    const uint32_t claimed = block_loop[source];
                    if (claimed == BUSTER_DOMINATOR_NONE)
                    {
                        *slot |= bit;
                        block_loop[source] = loop;
                        size += 1;
                        stack[depth] = source;
                        depth += 1;
                    }
                    else
                    {
                        const uint32_t inner = dominators_outermost(outer, claimed);
                        if (inner != loop)
                        {
                            outer[inner] = loop;
                            result->loop_parent[inner] = loop;
                            const uint64_t* const inner_body = bodies + (uint64_t)inner * BUSTER_DOMINATOR_VECTOR_WORDS;
                            _mm512_store_si512(body, _mm512_or_si512(_mm512_load_si512(body), _mm512_load_si512(inner_body)));
                            size += result->loop_size[inner];
                            stack[depth] = result->loop_header[inner];
                            depth += 1;
                        }
                    }
                    if (size == max_size)
                    {
                        break;
                    }
                }
            }
        }
        result->loop_size[loop] = size;
        result->loop_irreducible[loop] = 0;
    }
}

// General natural-loop discovery innermost first (outer loops idx = loop_count - 2 down to 0, after
// dominators_discover_innermost has already processed loop_count - 1). Full-subtree loops skip the walk.
static __attribute__((noinline)) void dominators_discover(const DominatorCfg* cfg, Dominators* result, const uint32_t* ordered_loops, uint32_t* outer, uint32_t* stack, bool any_irreducible)
{
    const uint32_t loop_count = result->loop_count;
    const bool all_reachable = result->reachable_count == cfg->block_count;
    const uint32_t* const offsets = cfg->predecessor_offsets;
    const uint32_t* const predecessors = cfg->predecessors;
    const uint32_t* const rpo_index = result->rpo_index;
    const uint32_t* const preorder = result->preorder;
    const uint32_t* const subtree_end = result->subtree_end;
    const uint64_t row_words = result->row_words;
    uint32_t* const block_loop = result->block_loop;
    uint64_t* const bodies = result->loop_bodies;

    for (uint32_t idx = loop_count - 1; idx != 0;)
    {
        idx -= 1;
        const uint32_t loop = ordered_loops[idx];
        const uint32_t header = result->loop_header[loop];
        const uint32_t h_pre = preorder[header];
        const uint32_t h_end = subtree_end[header];
        const uint32_t max_size = h_end - h_pre;
        uint64_t* const body = bodies + (uint64_t)loop * row_words;
        uint32_t size = 1;
        uint8_t irreducible = any_irreducible ? result->irreducible[header] : 0;
        const bool check_irred = any_irreducible && irreducible == 0;
        outer[loop] = loop;
        block_loop[header] = loop;
        bool body_written = false;
        uint64_t depth = 0;

        if (max_size > 1)
        {
            const uint32_t h_off_end = offsets[(uint64_t)header + 1];
            for (uint32_t edge = offsets[header]; edge < h_off_end; edge += 1)
            {
                const uint32_t source = predecessors[edge];
                if (source == header || (!all_reachable && rpo_index[source] == BUSTER_DOMINATOR_NONE))
                {
                    continue;
                }
                const uint32_t s_pre = preorder[source];
                if (h_pre <= s_pre && s_pre < h_end)
                {
                    if (body_written && dominators_bit(body, source))
                    {
                        continue;
                    }
                    const uint32_t claimed = block_loop[source];
                    if (claimed == BUSTER_DOMINATOR_NONE)
                    {
                        if (!body_written)
                        {
                            dominators_init_body_row(body, row_words, header);
                            body_written = true;
                        }
                        block_loop[source] = loop;
                        dominators_set(body, source);
                        size += 1;
                        if (check_irred)
                        {
                            irreducible |= result->irreducible[source];
                        }
                        stack[depth] = source;
                        depth += 1;
                    }
                    else
                    {
                        const uint32_t inner = dominators_outermost(outer, claimed);
                        if (inner != loop)
                        {
                            outer[inner] = loop;
                            result->loop_parent[inner] = loop;
                            const uint64_t* const inner_body = bodies + (uint64_t)inner * row_words;
                            if (!body_written)
                            {
                                const uint64_t h_word = header >> 6;
                                const uint64_t h_bit = UINT64_C(1) << (header & 63);
                                for (uint64_t word = 0; word < row_words; word += BUSTER_DOMINATOR_VECTOR_WORDS)
                                {
                                    __m512i v = _mm512_load_si512(inner_body + word);
                                    if (h_word >= word && h_word < word + BUSTER_DOMINATOR_VECTOR_WORDS)
                                    {
                                        const __mmask8 lane = (__mmask8)(1u << (h_word - word));
                                        v = _mm512_or_si512(v, _mm512_maskz_set1_epi64(lane, (long long)h_bit));
                                    }
                                    _mm512_store_si512(body + word, v);
                                }
                                body_written = true;
                            }
                            else
                            {
                                for (uint64_t word = 0; word < row_words; word += BUSTER_DOMINATOR_VECTOR_WORDS)
                                {
                                    const __m512i merged = _mm512_or_si512(_mm512_load_si512(body + word), _mm512_load_si512(inner_body + word));
                                    _mm512_store_si512(body + word, merged);
                                }
                            }
                            size += result->loop_size[inner];
                            if (check_irred)
                            {
                                irreducible |= result->loop_irreducible[inner];
                            }
                            stack[depth] = result->loop_header[inner];
                            depth += 1;
                        }
                    }
                    if (size == max_size)
                    {
                        break;
                    }
                }
            }
        }
        if (!body_written)
        {
            dominators_init_body_row(body, row_words, header);
        }

        if (depth != 0 && size < max_size)
        {
            dominators_discover_walk(cfg, result, loop, size, max_size, irreducible, check_irred, body, outer, stack, depth);
        }
        else
        {
            result->loop_size[loop] = size;
            result->loop_irreducible[loop] = irreducible;
        }
    }
}

// Compute per-block loop_depth using AVX-512 in-register permute when loop_count <= 16 or masked gather otherwise.
static void dominators_fill_loop_depths(uint32_t* ld, const uint32_t* bl, const uint32_t* depth_by_loop, uint32_t count, uint32_t lc)
{
    const __m512i none = _mm512_set1_epi32((int)BUSTER_DOMINATOR_NONE);
    if (lc <= 16)
    {
        const __mmask16 d_mask = (__mmask16)_bzhi_u32(UINT16_MAX, lc);
        const __m512i d_vec = _mm512_maskz_loadu_epi32(d_mask, depth_by_loop);
        uint64_t i = 0;
        for (; i + 16 <= count; i += 16)
        {
            const __m512i blv = _mm512_loadu_si512(bl + i);
            const __mmask16 in_loop = _mm512_cmpneq_epu32_mask(blv, none);
            const __m512i out = _mm512_maskz_permutexvar_epi32(in_loop, blv, d_vec);
            _mm256_storeu_si256((__m256i*)(ld + i), _mm512_castsi512_si256(out));
            _mm256_storeu_si256((__m256i*)(ld + i + 8), _mm512_extracti64x4_epi64(out, 1));
        }
        for (; i < count; i += 1)
        {
            const uint32_t innermost = bl[i];
            ld[i] = innermost == BUSTER_DOMINATOR_NONE ? 0 : depth_by_loop[innermost];
        }
    }
    else
    {
        uint64_t i = 0;
        for (; i + 16 <= count; i += 16)
        {
            const __m512i blv = _mm512_loadu_si512(bl + i);
            const __mmask16 in_loop = _mm512_cmpneq_epu32_mask(blv, none);
            const __m512i out = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), in_loop, blv, depth_by_loop, 4);
            _mm256_storeu_si256((__m256i*)(ld + i), _mm512_castsi512_si256(out));
            _mm256_storeu_si256((__m256i*)(ld + i + 8), _mm512_extracti64x4_epi64(out, 1));
        }
        for (; i < count; i += 1)
        {
            const uint32_t innermost = bl[i];
            ld[i] = innermost == BUSTER_DOMINATOR_NONE ? 0 : depth_by_loop[innermost];
        }
    }
}

static __attribute__((noinline)) DominatorStatus dominators_loops(Arena* arena, Arena* scratch, const DominatorCfg* cfg, DominatorOptions options, Dominators* result, const DominatorScratch* ws, bool has_back_edges, uint64_t scratch_start)
{
    const uint32_t count = cfg->block_count;
    const uint64_t row_bytes = result->row_words * sizeof(uint64_t);
    const uint64_t matrix_bytes = (uint64_t)count * row_bytes;
    const uint64_t frontier_bytes = result->frontiers != 0 ? matrix_bytes : 0;
    const uint64_t saved = scratch->length;
    const uint64_t block_cols_bytes = 2 * (uint64_t)count * sizeof(uint32_t) + count;
    uint32_t* const block_cols = arena_push(arena, block_cols_bytes, _Alignof(uint32_t));
    DominatorStatus status = block_cols != 0 ? DOMINATOR_OK : DOMINATOR_NO_MEMORY;
    if (status == DOMINATOR_OK)
    {
        result->loop_depth = block_cols;
        result->block_loop = block_cols + count;
        result->irreducible = (uint8_t*)(block_cols + 2 * (uint64_t)count);
        if (!has_back_edges)
        {
            dominators_fill_u32(result->loop_depth, count, 0);
            dominators_fill_u32(result->block_loop, count, BUSTER_DOMINATOR_NONE);
            dominators_zero_u8(result->irreducible, count);
        }
        else
        {
            const uint64_t words = ((uint64_t)count + 63) / 64;
            const uint64_t need_bytes = words * 3 * sizeof(uint64_t) + (uint64_t)count * sizeof(uint32_t);
            const uint64_t avail_bytes = (uint64_t)count * sizeof(DominatorFrame);
            uint8_t* comp_mem = (uint8_t*)ws->frames;
            if (need_bytes > avail_bytes)
            {
                comp_mem = arena_push(scratch, need_bytes, _Alignof(uint64_t));
            }
            if (comp_mem == 0)
            {
                status = DOMINATOR_NO_MEMORY;
            }
            else
            {
                uint64_t* const header_bits = (uint64_t*)comp_mem;
                uint64_t* const scc_bits = header_bits + words;
                uint32_t* const stack = (uint32_t*)(scc_bits + words * 2);
                bool any_irreducible = false;
                result->loop_count = dominators_components(cfg, result, ws->back_edge_sources, stack, header_bits, scc_bits, &any_irreducible);
                dominators_fill_u32(result->block_loop, count, BUSTER_DOMINATOR_NONE);
                if (result->loop_count == 0)
                {
                    dominators_fill_u32(result->loop_depth, count, 0);
                }
                else
                {
                    const uint32_t lc = result->loop_count;
                    const uint64_t body_bytes = (uint64_t)lc * row_bytes;
                    const uint64_t kept_bytes = frontier_bytes + body_bytes;
                    if (kept_bytes > options.max_matrix_bytes)
                    {
                        status = DOMINATOR_MATRIX_LIMIT;
                    }
                    else
                    {
                        if (kept_bytes > result->matrix_peak_bytes)
                        {
                            result->matrix_peak_bytes = kept_bytes;
                        }
                        const uint64_t loop_cols_bytes = 3 * (uint64_t)lc * sizeof(uint32_t) + lc;
                        uint8_t* const loop_out = arena_push(arena, body_bytes + loop_cols_bytes, BUSTER_DOMINATOR_VECTOR_BYTES);
                        if (loop_out == 0)
                        {
                            status = DOMINATOR_NO_MEMORY;
                        }
                        else
                        {
                            result->loop_bodies = (uint64_t*)loop_out;
                            uint32_t* const loop_cols = (uint32_t*)(loop_out + body_bytes);
                            result->loop_header = loop_cols;
                            result->loop_parent = loop_cols + lc;
                            result->loop_size = loop_cols + 2 * (uint64_t)lc;
                            result->loop_irreducible = (uint8_t*)(loop_cols + 3 * (uint64_t)lc);
                            uint32_t* const ordered_loops = ws->vertices;
                            uint32_t* const outer = ws->parents;
                            uint32_t* const by_number = ws->semi;

                            dominators_fill_u32(result->loop_parent, lc, BUSTER_DOMINATOR_NONE);
                            const uint32_t* const preorder = result->preorder;
                            uint32_t loop = 0;
                            if (lc <= 32)
                            {
                                for (uint64_t w = 0; w < words; w += 1)
                                {
                                    uint64_t bits = header_bits[w];
                                    const uint32_t base = (uint32_t)(w << 6);
                                    while (bits != 0)
                                    {
                                        const uint32_t block = base + (uint32_t)__builtin_ctzll(bits);
                                        bits &= bits - 1;
                                        result->loop_header[loop] = block;
                                        const uint32_t pre = preorder[block];
                                        uint32_t pos = loop;
                                        while (pos != 0 && preorder[result->loop_header[ordered_loops[pos - 1]]] > pre)
                                        {
                                            ordered_loops[pos] = ordered_loops[pos - 1];
                                            pos -= 1;
                                        }
                                        ordered_loops[pos] = loop;
                                        loop += 1;
                                    }
                                }
                            }
                            else
                            {
                                const uint32_t reach = result->reachable_count;
                                dominators_fill_u32(by_number, reach, BUSTER_DOMINATOR_NONE);
                                for (uint64_t w = 0; w < words; w += 1)
                                {
                                    uint64_t bits = header_bits[w];
                                    const uint32_t base = (uint32_t)(w << 6);
                                    while (bits != 0)
                                    {
                                        const uint32_t block = base + (uint32_t)__builtin_ctzll(bits);
                                        bits &= bits - 1;
                                        result->loop_header[loop] = block;
                                        by_number[preorder[block]] = loop;
                                        loop += 1;
                                    }
                                }
                                uint32_t out_idx = 0;
                                const __m512i none = _mm512_set1_epi32((int)BUSTER_DOMINATOR_NONE);
                                uint64_t n = 0;
                                for (; n + 16 <= reach; n += 16)
                                {
                                    const __m512i v = _mm512_loadu_si512(by_number + n);
                                    uint32_t mask = (uint32_t)_mm512_cmpneq_epu32_mask(v, none);
                                    if (mask == UINT16_MAX)
                                    {
                                        _mm512_storeu_si512(ordered_loops + out_idx, v);
                                        out_idx += 16;
                                    }
                                    else
                                    {
                                        while (mask != 0)
                                        {
                                            const uint32_t lane = (uint32_t)__builtin_ctz(mask);
                                            mask &= mask - 1;
                                            ordered_loops[out_idx] = by_number[n + lane];
                                            out_idx += 1;
                                        }
                                    }
                                }
                                for (; n < reach; n += 1)
                                {
                                    const uint32_t lp = by_number[n];
                                    if (lp != BUSTER_DOMINATOR_NONE)
                                    {
                                        ordered_loops[out_idx] = lp;
                                        out_idx += 1;
                                    }
                                }
                            }
                            const uint32_t first_loop = ordered_loops[lc - 1];
                            outer[first_loop] = first_loop;
                            dominators_discover_innermost(cfg, result, first_loop, stack, any_irreducible);
                            if (lc > 1)
                            {
                                if (result->row_words == BUSTER_DOMINATOR_VECTOR_WORDS && result->reachable_count == count && !any_irreducible)
                                {
                                    dominators_discover_compact(cfg, result, ordered_loops, outer, stack);
                                }
                                else
                                {
                                    dominators_discover(cfg, result, ordered_loops, outer, stack, any_irreducible);
                                }
                            }
                            for (uint32_t i = 0; i < lc; i += 1)
                            {
                                const uint32_t lp = ordered_loops[i];
                                const uint32_t parent = result->loop_parent[lp];
                                outer[lp] = parent == BUSTER_DOMINATOR_NONE ? 1 : outer[parent] + 1;
                            }
                            dominators_fill_loop_depths(result->loop_depth, result->block_loop, outer, count, lc);
                        }
                    }
                }
            }
        }
    }
    dominators_record_scratch(result, scratch, scratch_start);
    arena_pop_to(scratch, saved);
    return status;
}

static DominatorStatus dominators_analyze(Arena* arena, Arena* scratch, const DominatorCfg* cfg, DominatorOptions options, Dominators* result)
{
    DominatorStatus status = DOMINATOR_INVALID;
    const bool arguments = arena != 0 && scratch != 0 && arena != scratch && cfg != 0 && result != 0;
    if (arguments)
    {
        const uint64_t saved = arena->length;
        const uint64_t scratch_start = scratch->length;
        Dominators candidate = {
            .block_count = cfg->block_count,
            .entry = cfg->entry,
            .outputs = options.outputs,
            .row_words = ((uint64_t)cfg->block_count + BUSTER_DOMINATOR_VECTOR_BITS - 1) / BUSTER_DOMINATOR_VECTOR_BITS * BUSTER_DOMINATOR_VECTOR_WORDS,
        };
        const uint32_t count = cfg->block_count;
        const uint32_t edge_count = cfg->edge_count;
        const uint64_t row_bytes = candidate.row_words * sizeof(uint64_t);
        const uint64_t matrix_bytes = (uint64_t)count * row_bytes;
        const bool option_valid = (options.outputs & ~(BUSTER_DOMINATOR_FRONTIERS | BUSTER_DOMINATOR_LOOPS)) == 0;
        if (option_valid && dominators_validate_bounds(cfg))
        {
            status = DOMINATOR_OK;
        }
        if (status == DOMINATOR_OK && count >= BUSTER_DOMINATOR_ACTIVE)
        {
            status = DOMINATOR_NO_MEMORY;
        }
        if (status == DOMINATOR_OK && count != 0)
        {
            const uint64_t bit_words = ((uint64_t)count + 63) / 64;
            const uint64_t bitset_words = (options.outputs & BUSTER_DOMINATOR_LOOPS) != 0 ? bit_words * 2 : bit_words;
            const uint64_t bitset_bytes = bitset_words * sizeof(uint64_t);
            const uint64_t order_bytes = bitset_bytes + (uint64_t)count * (sizeof(DominatorFrame) + 4 * sizeof(uint32_t));
            const uint64_t val_bytes = edge_count != 0 ? ((uint64_t)count + edge_count + 1) * sizeof(uint32_t) : 0;
            const uint64_t scratch_bytes = order_bytes >= val_bytes ? order_bytes : val_bytes;
            uint8_t* const scratch_mem = arena_push(scratch, scratch_bytes, _Alignof(uint64_t));
            if (scratch_mem == NULL)
            {
                status = DOMINATOR_NO_MEMORY;
            }
            else
            {
                if (edge_count != 0 && !dominators_validate_multiset(cfg, (uint32_t*)scratch_mem))
                {
                    status = DOMINATOR_INVALID;
                }
                if (status == DOMINATOR_OK && (options.outputs & BUSTER_DOMINATOR_FRONTIERS) != 0 && matrix_bytes > options.max_matrix_bytes)
                {
                    status = DOMINATOR_MATRIX_LIMIT;
                }
                if (status == DOMINATOR_OK)
                {
                    const bool want_frontiers = (options.outputs & BUSTER_DOMINATOR_FRONTIERS) != 0;
                    const uint64_t tree_bytes = (7 * (uint64_t)count + 1) * sizeof(uint32_t);
                    const uint64_t out_bytes = want_frontiers ? matrix_bytes + tree_bytes : tree_bytes;
                    const uint64_t out_align = want_frontiers ? BUSTER_DOMINATOR_VECTOR_BYTES : _Alignof(uint32_t);
                    uint8_t* const out_mem = arena_push(arena, out_bytes, out_align);
                    if (out_mem == NULL)
                    {
                        status = DOMINATOR_NO_MEMORY;
                    }
                    else
                    {
                        uint32_t* tree = NULL;
                        if (want_frontiers)
                        {
                            candidate.frontiers = (uint64_t*)out_mem;
                            candidate.matrix_peak_bytes = matrix_bytes;
                            tree = (uint32_t*)(out_mem + matrix_bytes);
                        }
                        else
                        {
                            tree = (uint32_t*)out_mem;
                        }
                        candidate.idom = tree;
                        candidate.rpo = candidate.idom + count;
                        candidate.rpo_index = candidate.rpo + count;
                        candidate.tree_offsets = candidate.rpo_index + count;
                        candidate.tree_children = candidate.tree_offsets + count + 1;
                        candidate.preorder = candidate.tree_children + count;
                        candidate.subtree_end = candidate.preorder + count;

                        uint64_t* const has_gt = (uint64_t*)scratch_mem;
                        DominatorFrame* const frames = (DominatorFrame*)(scratch_mem + bitset_bytes);
                        uint32_t* const dfs_begin = (uint32_t*)(frames + count);
                        const DominatorScratch ws = {
                            .has_gt = has_gt,
                            .back_edge_sources = (options.outputs & BUSTER_DOMINATOR_LOOPS) != 0 ? has_gt + bit_words : NULL,
                            .frames = frames,
                            .dfs_begin = dfs_begin,
                            .semi = dfs_begin + count,
                            .vertices = dfs_begin + 2 * (uint64_t)count,
                            .parents = dfs_begin + 3 * (uint64_t)count,
                        };

                        const DominatorOrderInfo order_info = dominators_order(cfg, &candidate, &ws);
                        if (order_info.has_alternate_entry)
                        {
                            dominators_semi_nca(cfg, &candidate, &ws, order_info.has_gt_edges);
                        }
                        dominators_tree(&candidate, ws.semi);
                        if (want_frontiers)
                        {
                            dominators_frontiers(cfg, &candidate, ws.vertices, ws.parents);
                        }
                        if ((options.outputs & BUSTER_DOMINATOR_LOOPS) != 0)
                        {
                            status = dominators_loops(arena, scratch, cfg, options, &candidate, &ws, order_info.has_back_edges, scratch_start);
                        }
                    }
                }
            }
        }
        dominators_record_scratch(&candidate, scratch, scratch_start);
        arena_pop_to(scratch, scratch_start);
        if (status == DOMINATOR_OK)
        {
            candidate.output_bytes = arena->length - saved;
            *result = candidate;
        }
        else
        {
            arena_pop_to(arena, saved);
        }
    }
    return status;
}

static bool dominators_frontier_contains(const Dominators* dominators, uint32_t block, uint32_t member)
{
    bool result = dominators->frontiers != 0 && block < dominators->block_count && member < dominators->block_count;
    if (result)
    {
        result = dominators_bit(dominators->frontiers + (uint64_t)block * dominators->row_words, member);
    }
    return result;
}

static bool dominators_loop_contains(const Dominators* dominators, uint32_t loop, uint32_t block)
{
    bool result = loop < dominators->loop_count && block < dominators->block_count;
    if (result)
    {
        result = dominators_bit(dominators->loop_bodies + (uint64_t)loop * dominators->row_words, block);
    }
    return result;
}
