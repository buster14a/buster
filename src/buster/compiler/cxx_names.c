// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The unit's memory behind the tape, and its table of names (#6135, docs/cxx-rust-frontends.md, "Shared machinery").
//
// Memory. The tape's two arrays grow while the text is read, each in its own stretch of address space. All later tables
// come from cxx_take: first from what is left of the page behind the kinds, then behind the data, one directly behind
// the other. So a unit fills the pages it has before the kernel supplies another, and holds no pointers but these.
//
// Names. A key is a scope and a name's number, and its value the newest declaration of that name there; each row names
// the one before it. A bucket is one 64-byte line of eight 32-bit tags and eight rows, filled from its first entry on, so
// the first entry whose tag is equal or empty is the key's, and finding it takes no branch. cxx_enter_names sizes the
// table once the rows are counted, for five names a line.
#pragma once

#include <buster/compiler/c_wavefront_base.h>

// Zeroed memory for a table of the unit, aligned to 64 bytes and followed by 64 that may be read, or NULL.
BUSTER_WF_COLD
static void* cxx_take(WfEngine* eng, uint64_t bytes)
{
    CxxUnit* const unit = &eng->cxx;
    const uint64_t need = (bytes + 64u + 63u) & ~UINT64_C(63);
    uint32_t span = 0u;
    while (span < BUSTER_CXX_SPANS && (uint64_t)(unit->spans[span].end - unit->spans[span].next) < need)
    {
        span += 1u;
    }
    void* result = NULL;
    if (span < BUSTER_CXX_SPANS)
    {
        CxxSpan* const from = &unit->spans[span];
        result = from->next;
        const uint64_t used = from->next < from->fresh ? (uint64_t)(from->fresh - from->next) : 0u;
        memset(result, 0, used < need ? used : need);
        from->next += need;
        from->fresh = from->next > from->fresh ? from->next : from->fresh;
    }
    else
    {
        wf_fail_cold(eng, "out of memory for the unit's tables");
    }
    return result;
}

static inline uint32_t cxx_name_hash(uint32_t scope, uint32_t name)
{
    const uint64_t key = (((uint64_t)scope << 32) | name) * UINT64_C(0x9e3779b97f4a7c15);
    return (uint32_t)(key >> 32) ^ (uint32_t)(key >> 15);
}

// The entry of (scope, name) in the table: the place of its row's number, or of the empty entry where it would go, which
// `enter` takes for it. Rows are compared when a tag is equal, as two keys can share one.
static inline uint32_t* cxx_name_entry(const CxxUnit* unit, uint32_t scope, uint32_t name, bool enter)
{
    const uint32_t hash = cxx_name_hash(scope, name);
    const uint32_t tag = hash | 1u; // an empty entry's is 0
    const __m256i v_tag = _mm256_set1_epi32((int)tag);
    uint32_t at = (hash >> 8) & unit->bucket_mask;
    uint32_t* result = NULL;
    while (result == NULL)
    {
        CxxNameBucket* const bucket = &unit->buckets[at];
        const __m256i tags = _mm256_load_si256((const __m256i*)(const void*)bucket->tags);
        uint32_t hits = (uint32_t)_mm256_cmpeq_epi32_mask(tags, v_tag) | (uint32_t)_mm256_testn_epi32_mask(tags, tags);
        while (hits != 0u && result == NULL)
        {
            const uint32_t entry = (uint32_t)_tzcnt_u32(hits);
            const uint32_t row = bucket->rows[entry];
            const bool ours = row == 0u || (unit->decls[row].scope == scope && unit->decls[row].name == name);
            if (BUSTER_LIKELY(ours))
            {
                bucket->tags[entry] = enter ? tag : bucket->tags[entry];
                result = &bucket->rows[entry];
            }
            hits &= hits - 1u;
        }
        at = (at + 1u) & unit->bucket_mask;
    }
    return result;
}

// The newest declaration of the name in the scope itself, or 0. Each row's `next` is the one before it.
static inline uint32_t cxx_find_name(const CxxUnit* unit, uint32_t scope, uint32_t name)
{
    return *cxx_name_entry(unit, scope, name, false);
}

// Builds the table of the unit's rows 1 to decl_count - 1, in their order.
BUSTER_WF_WARM_FE
static void cxx_enter_names(WfEngine* eng)
{
    CxxUnit* const unit = &eng->cxx;
    uint32_t buckets = 1u;
    while (buckets * 5u < unit->decl_count)
    {
        buckets *= 2u;
    }
    unit->buckets = (CxxNameBucket*)cxx_take(eng, (uint64_t)buckets * sizeof(CxxNameBucket));
    unit->bucket_mask = buckets - 1u;
    for (uint32_t i = 1u; i < unit->decl_count && unit->buckets != NULL; i += 1u)
    {
        CxxDecl* const row = &unit->decls[i];
        const CxxDecl* const later = &unit->decls[i + 12u < unit->decl_count ? i + 12u : i];
        __builtin_prefetch(&unit->buckets[(cxx_name_hash(later->scope, later->name) >> 8) & unit->bucket_mask], 1, 3);
        uint32_t* const entry = cxx_name_entry(unit, row->scope, row->name, true);
        row->next = *entry;
        *entry = i;
    }
}
