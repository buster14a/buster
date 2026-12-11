// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The common warnings' operator candidates (#1340), included after CheckCommonScan. One classification of the graph
// gives the repeated passes their masks, a uint16_t per 16 nodes and class: one byte per node across all eight classes.
// Each class is a conservative set of operators; the consumer keeps its own semantic tests and diagnostic order.

typedef enum CheckCommonCandidate
{
    CHECK_COMMON_CANDIDATE_REACH,
    CHECK_COMMON_CANDIDATE_COMPARE,
    CHECK_COMMON_CANDIDATE_RETURN,
    CHECK_COMMON_CANDIDATE_CALL,
    CHECK_COMMON_CANDIDATE_SELECT,
    CHECK_COMMON_CANDIDATE_MASK,
    CHECK_COMMON_CANDIDATE_DISCARD,
    CHECK_COMMON_CANDIDATE_SHIFT,
    CHECK_COMMON_CANDIDATE_COUNT,
} CheckCommonCandidate;

typedef struct CheckCommonCandidates CheckCommonCandidates;
struct CheckCommonCandidates
{
    // Each class's blocks are contiguous. Its mask at node / 16 has bit node % 16 set where the class may use that node.
    uint16_t* masks;
    uint32_t count;
    uint32_t blocks;
};

// The operators whose own reach can have a bit; comparisons have their own class so that -Wsign-compare and the
// out-of-range comparison batches can select them separately. DISCARD covers both CAST and COMMA, whose first operand
// may have an unused value. CALL includes the explicit library builtins' source-call receipts (BUILTIN_X86 and BUILTIN_MISC).
static const uint8_t check_common_candidate_classes[128] =
{
    [CHECK_OP_NOT] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    // A pointer's step by a constant past the last possible element (#4526): + and - and their assignments. A returned
    // step of a local array, which decays in the arithmetic itself (#4668), too.
    [CHECK_OP_ADD] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_RETURN),
    [CHECK_OP_SUBTRACT] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_RETURN),
    [CHECK_OP_ADD_ASSIGN] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_SUBTRACT_ASSIGN] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_DIVIDE] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_REMAINDER] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_SHIFT_LEFT] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_SHIFT),
    [CHECK_OP_SHIFT_RIGHT] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_SHIFT),
    [CHECK_OP_LESS] = 1u << CHECK_COMMON_CANDIDATE_COMPARE,
    [CHECK_OP_LESS_EQUAL] = 1u << CHECK_COMMON_CANDIDATE_COMPARE,
    [CHECK_OP_GREATER] = 1u << CHECK_COMMON_CANDIDATE_COMPARE,
    [CHECK_OP_GREATER_EQUAL] = 1u << CHECK_COMMON_CANDIDATE_COMPARE,
    [CHECK_OP_EQUAL] = 1u << CHECK_COMMON_CANDIDATE_COMPARE,
    [CHECK_OP_NOT_EQUAL] = 1u << CHECK_COMMON_CANDIDATE_COMPARE,
    [CHECK_OP_LOGICAL_AND] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_MASK),
    [CHECK_OP_LOGICAL_OR] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_MASK),
    [CHECK_OP_CONDITIONAL] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_MASK),
    [CHECK_OP_CAST] = 1u << CHECK_COMMON_CANDIDATE_DISCARD,
    [CHECK_OP_ADDRESS] = 1u << CHECK_COMMON_CANDIDATE_RETURN,
    [CHECK_OP_DEREFERENCE] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_ASSIGN] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_COMMA] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_DISCARD),
    [CHECK_OP_SUBSCRIPT] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_SIZEOF] = 1u << CHECK_COMMON_CANDIDATE_MASK,
    [CHECK_OP_ALIGNOF] = 1u << CHECK_COMMON_CANDIDATE_MASK,
    [CHECK_OP_SIZEOF_VLA] = 1u << CHECK_COMMON_CANDIDATE_MASK,
    [CHECK_OP_CALL] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_CALL),
    [CHECK_OP_INITIALIZE] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_CONVERT] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_RETURN),
    [CHECK_OP_CONDITION] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_DIVIDE_ASSIGN] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_REMAINDER_ASSIGN] = 1u << CHECK_COMMON_CANDIDATE_REACH,
    [CHECK_OP_SHIFT_LEFT_ASSIGN] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_SHIFT),
    [CHECK_OP_SHIFT_RIGHT_ASSIGN] = (1u << CHECK_COMMON_CANDIDATE_REACH) | (1u << CHECK_COMMON_CANDIDATE_SHIFT),
    [CHECK_OP_SELECT] = 1u << CHECK_COMMON_CANDIDATE_SELECT,
    [CHECK_OP_BUILTIN_X86] = 1u << CHECK_COMMON_CANDIDATE_CALL,
    [CHECK_OP_BUILTIN_MISC] = 1u << CHECK_COMMON_CANDIDATE_CALL,
};
_Static_assert(CHECK_OP_COUNT <= BUSTER_ARRAY_LENGTH(check_common_candidate_classes), "the candidate classes fit two byte-permute tables");
_Static_assert(CHECK_COMMON_CANDIDATE_COUNT == 8, "one byte holds the common-warning candidate classes");
_Static_assert(CHECK_OP_VALUE == 0, "zeroed invalid operators have no candidate classes");

// Classifies every node once, 64 at a time: four operator vectors narrowed to one byte vector, one table lookup and
// eight mask tests, writing four adjacent 16-node masks per class. Operators outside CHECK_OP_COUNT
// become VALUE before the lookup, so an invalid operator has no class and cannot alias a real one. The tail takes masked
// 16-node loads and every output mask is written, including the empty classes and the last block's high zero bits.
// No graph column other than ops is read.
static bool check_common_candidates_build(const CheckGraph* graph, Arena* scratch, CheckCommonCandidates* candidates)
{
    const uint32_t count = graph->count;
    const CheckOp* operators = graph->ops;
    const uint32_t blocks = (uint32_t)(((uint64_t)count + 15) / 16);
    uint16_t* masks = blocks != 0 ? CHECK_COMMON_PUSH_ARRAY(scratch, uint16_t, (uint64_t)blocks * CHECK_COMMON_CANDIDATE_COUNT) : NULL;
    const bool valid = blocks == 0 || masks != NULL;
    const __m512i low = _mm512_loadu_si512(check_common_candidate_classes);
    const __m512i high = _mm512_loadu_si512(check_common_candidate_classes + 64);
    const __m512i limit = _mm512_set1_epi32(CHECK_OP_COUNT);
    uint32_t block = 0;
    for (; valid && count - block * 16 >= 64; block += 4)
    {
        const uint32_t first = block * 16;
        const __m512i a = _mm512_loadu_si512(operators + first);
        const __m512i b = _mm512_loadu_si512(operators + first + 16);
        const __m512i c = _mm512_loadu_si512(operators + first + 32);
        const __m512i d = _mm512_loadu_si512(operators + first + 48);
        // Mask each narrowing from its full-width operators rather than joining four masks through scalar registers.
        const __m128i first_bytes = _mm_maskz_mov_epi8(_mm512_cmplt_epu32_mask(a, limit), _mm512_cvtepi32_epi8(a));
        const __m128i second_bytes = _mm_maskz_mov_epi8(_mm512_cmplt_epu32_mask(b, limit), _mm512_cvtepi32_epi8(b));
        const __m128i third_bytes = _mm_maskz_mov_epi8(_mm512_cmplt_epu32_mask(c, limit), _mm512_cvtepi32_epi8(c));
        const __m128i fourth_bytes = _mm_maskz_mov_epi8(_mm512_cmplt_epu32_mask(d, limit), _mm512_cvtepi32_epi8(d));
        __m512i indices = _mm512_zextsi128_si512(first_bytes);
        indices = _mm512_inserti32x4(indices, second_bytes, 1);
        indices = _mm512_inserti32x4(indices, third_bytes, 2);
        indices = _mm512_inserti32x4(indices, fourth_bytes, 3);
        const __m512i classes = _mm512_permutex2var_epi8(low, indices, high);
        for (uint32_t kind = 0; kind < CHECK_COMMON_CANDIDATE_COUNT; kind += 1)
        {
            const uint64_t selected = _mm512_test_epi8_mask(classes, _mm512_set1_epi8((char)(1u << kind)));
            // Four masks in little-endian node order; memcpy permits the first block to have only uint16_t alignment.
            memcpy(masks + (uint64_t)kind * blocks + block, &selected, sizeof(selected));
        }
    }
    for (; valid && block < blocks; block += 1)
    {
        const uint32_t first = block * 16;
        const uint32_t live = count - first < 16 ? count - first : 16;
        const __mmask16 lanes = (__mmask16)(live == 16 ? 0xffffu : (1u << live) - 1);
        const __m512i ops = _mm512_maskz_loadu_epi32(lanes, operators + first);
        const __mmask16 present = _mm512_mask_cmplt_epu32_mask(lanes, ops, limit);
        const __m512i classes = _mm512_permutex2var_epi8(low, _mm512_zextsi128_si512(_mm512_cvtepi32_epi8(ops)), high);
        for (uint32_t kind = 0; kind < CHECK_COMMON_CANDIDATE_COUNT; kind += 1)
        {
            masks[(uint64_t)kind * blocks + block] = (uint16_t)_mm512_mask_test_epi8_mask((__mmask64)present, classes,
                                                                                        _mm512_set1_epi8((char)(1u << kind)));
        }
    }
    *candidates = (CheckCommonCandidates)
    {
        .masks = masks,
        .count = count,
        .blocks = blocks,
    };
    return valid;
}

// Refill one bounded batch from a class's contiguous masks. Consumers can take the nodes individually or run a
// vector kernel over the batch. The final nonempty block can add up to 16 entries to the list.
static void check_common_candidate_list(const CheckCommonCandidates* candidates, CheckCommonCandidate kind, CheckCommonScan* scan)
{
    const uint32_t count = candidates->count;
    const uint16_t* masks = candidates->masks + (uint64_t)kind * candidates->blocks;
    scan->taken = 0;
    scan->listed = 0;
    while (scan->listed < BUSTER_CHECK_SCAN_ITEMS && scan->next < count)
    {
        const uint32_t first = scan->next;
        const uint32_t live = count - first < 16 ? count - first : 16;
        check_common_scan_list(scan, first, masks[first / 16]);
        scan->next = first + live;
    }
}

// A class's candidates in ascending node order, from a successfully built index.
static uint32_t check_common_next_candidate(const CheckCommonCandidates* candidates, CheckCommonCandidate kind, CheckCommonScan* scan)
{
    if (scan->taken == scan->listed && scan->next < candidates->count)
    {
        check_common_candidate_list(candidates, kind, scan);
    }
    return check_common_scan_listed(scan, candidates->count);
}
