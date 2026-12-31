// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// The specifiers in front of a declarator or in a type name: `static const unsigned long int`, `T`, `struct S` (#6202, T3).
// Included by compiler/lower.c.
//
// Eight tokens at a time become a set of words, one bit for each keyword, in whatever order they stand. One table says
// which type a set of type keywords names, and one mask for each place says which others may stand there. So a list has
// no state but its set, and what C refuses is a test of the set. tests/compiler/specs.c asks clang about every set of up
// to five keywords in every place.
//
// Layout: the words (WfSpecWord, wf_spec_bit); the types (wf_spec_types, wf_spec_type_of); eight tokens (wf_spec_run); what C refuses
// (wf_spec_rare_cold); the reader (wf_read_specs), which every place calls whose quick reader doesn't take the tokens.

// ---------------------------------------------------------------------------
// The words
// ---------------------------------------------------------------------------

// The bit of each word in a set. Bit 0 is no word's.
enum WfSpecWord : uint32_t
{
    WF_SPEC_VOID = 1u << 1,
    WF_SPEC_CHAR = 1u << 2,
    WF_SPEC_SHORT = 1u << 3,
    WF_SPEC_INT = 1u << 4,
    WF_SPEC_LONG = 1u << 5,
    WF_SPEC_LONG2 = 1u << 6, // the second `long`
    WF_SPEC_SIGNED = 1u << 7,
    WF_SPEC_UNSIGNED = 1u << 8,
    WF_SPEC_FLOAT = 1u << 9,
    WF_SPEC_DOUBLE = 1u << 10,
    WF_SPEC_BOOL = 1u << 11,
    WF_SPEC_INT128 = 1u << 12,
    WF_SPEC_FLOAT128 = 1u << 13,
    WF_SPEC_NAMED = 1u << 14, // a typedef's name, a tag, `__typeof__()` or `_Atomic()`
    WF_SPEC_COMPLEX = 1u << 15,
    WF_SPEC_CONST = 1u << 16,
    WF_SPEC_VOLATILE = 1u << 17,
    WF_SPEC_RESTRICT = 1u << 18,
    WF_SPEC_ATOMIC = 1u << 19,
    WF_SPEC_TYPEDEF = 1u << 20,
    WF_SPEC_EXTERN = 1u << 21,
    WF_SPEC_STATIC = 1u << 22,
    WF_SPEC_AUTO = 1u << 23,
    WF_SPEC_REGISTER = 1u << 24,
    WF_SPEC_THREAD_LOCAL = 1u << 25,
    WF_SPEC_INLINE = 1u << 26,
    WF_SPEC_NORETURN = 1u << 27,
    WF_SPEC_EXTENSION = 1u << 28,
    WF_SPEC_ALIGNAS = 1u << 29,

    // The words that a type is made of; `_Complex` changes the type of the others.
    WF_SPEC_MIX = WF_SPEC_COMPLEX - WF_SPEC_VOID,
    WF_SPEC_QUALIFIERS = WF_SPEC_CONST | WF_SPEC_VOLATILE | WF_SPEC_RESTRICT | WF_SPEC_ATOMIC,
    // A declaration has one of these at most (C17 6.7.1p2). `_Thread_local` may stand beside `static` and `extern`.
    WF_SPEC_STORAGE = WF_SPEC_TYPEDEF | WF_SPEC_EXTERN | WF_SPEC_STATIC | WF_SPEC_AUTO | WF_SPEC_REGISTER,
    WF_SPEC_FUNCTION = WF_SPEC_INLINE | WF_SPEC_NORETURN,
    // What may stand twice (C17 6.7.3p5, 6.7.4p5, 6.7.5p6).
    WF_SPEC_REPEATED = WF_SPEC_QUALIFIERS | WF_SPEC_FUNCTION | WF_SPEC_EXTENSION | WF_SPEC_ALIGNAS,
};

// The number of each keyword's bit, by its kind from 64 on, and 0 for a token that ends a run of them. `auto` is one,
// because `_Atomic` has its kind, and so is each word with an operand.
static const uint8_t wf_spec_bit[64] __attribute__((aligned(64))) = {
    [WF_TOK_KW_VOID - 64u] = 1u,
    [WF_TOK_KW_CHAR - 64u] = 2u,
    [WF_TOK_KW_SHORT - 64u] = 3u,
    [WF_TOK_KW_INT - 64u] = 4u,
    [WF_TOK_KW_LONG - 64u] = 5u,
    [WF_TOK_KW_SIGNED - 64u] = 7u,
    [WF_TOK_KW_UNSIGNED - 64u] = 8u,
    [WF_TOK_KW_FLOAT - 64u] = 9u,
    [WF_TOK_KW_DOUBLE - 64u] = 10u,
    [WF_TOK_KW_BOOL - 64u] = 11u,
    [WF_TOK_KW_INT128 - 64u] = 12u,
    [WF_TOK_KW_FLOAT128 - 64u] = 13u,
    [WF_TOK_KW_COMPLEX - 64u] = 15u,
    [WF_TOK_KW_CONST - 64u] = 16u,
    [WF_TOK_KW_VOLATILE - 64u] = 17u,
    [WF_TOK_KW_RESTRICT - 64u] = 18u,
    [WF_TOK_KW_TYPEDEF - 64u] = 20u,
    [WF_TOK_KW_EXTERN - 64u] = 21u,
    [WF_TOK_KW_STATIC - 64u] = 22u,
    [WF_TOK_KW_REGISTER - 64u] = 24u,
    [WF_TOK_KW_THREAD_LOCAL - 64u] = 25u,
    [WF_TOK_KW_INLINE - 64u] = 26u,
    [WF_TOK_KW_NORETURN - 64u] = 27u,
    [WF_TOK_KW_EXTENSION - 64u] = 28u,
};

// Whether a token is one of them.
static inline __attribute__((always_inline)) bool wf_spec_is_word(uint8_t kind)
{
    const uint32_t at = (uint32_t)kind - WF_TOK_KW_BASE;
    return at < 64u && wf_spec_bit[at] != 0u;
}

// ---------------------------------------------------------------------------
// The types
// ---------------------------------------------------------------------------

// The type that a mix of WF_SPEC_MIX's words names.
typedef struct WfSpecType WfSpecType;
struct WfSpecType
{
    uint32_t mix;  // whose entry it is
    uint32_t type; // its word, and above it the two bits below
};
#define BUSTER_WF_SPEC_MARKED (UINT32_C(1) << 24) // BUSTER_WF_TYPE_MARK is its code
#define BUSTER_WF_SPEC_QUICK (UINT32_C(1) << 25)  // wf_parse_fast_type_warm's callers take it

// The place of a mix in wf_spec_types: no two that name a type share one, or the compiler would warn about the initializer.
#define BUSTER_WF_SPEC_SLOT(mix) ((uint32_t)((((mix) >> 1) * UINT32_C(0x4d21e937)) >> 26))
#define BUSTER_WF_SPEC_TYPE(mix, type) [BUSTER_WF_SPEC_SLOT(mix)] = { (mix), (type) }

#define BUSTER_WF_SPEC_LONG_TYPE (BUSTER_WF_LONG_IS_MARKED ? 2u | BUSTER_WF_SPEC_MARKED : 3u | BUSTER_WF_SPEC_QUICK)
#define BUSTER_WF_SPEC_LONG_LONG_TYPE ((BUSTER_WF_LONG_IS_MARKED ? 3u : 3u | BUSTER_WF_SPEC_MARKED) | BUSTER_WF_SPEC_QUICK)
#define BUSTER_WF_SPEC_LONG_DOUBLE_TYPE \
    (BUSTER_WF_TARGET_LONG_DOUBLE_BYTES == 8u ? 3u | BUSTER_WF_TY_FLOAT | BUSTER_WF_SPEC_MARKED : 1u | BUSTER_WF_TY_FLOAT)

// Any other mix finds an entry with another mix in it, and none, 0, finds slot 0, which says so.
static const WfSpecType wf_spec_types[64] __attribute__((aligned(64))) = {
    [0] = { UINT32_MAX, 0u },
    BUSTER_WF_SPEC_TYPE(WF_SPEC_NAMED, 0u),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_VOID, BUSTER_WF_TY_VOID | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_BOOL, BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PUNSIGNED),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_CHAR, 0u | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SIGNED | WF_SPEC_CHAR, 0u | BUSTER_WF_SPEC_MARKED | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_UNSIGNED | WF_SPEC_CHAR, 0u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SHORT, 1u | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SHORT | WF_SPEC_INT, 1u | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SIGNED | WF_SPEC_SHORT, 1u | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SIGNED | WF_SPEC_SHORT | WF_SPEC_INT, 1u | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_UNSIGNED | WF_SPEC_SHORT, 1u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_UNSIGNED | WF_SPEC_SHORT | WF_SPEC_INT, 1u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_INT, 2u | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SIGNED, 2u | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SIGNED | WF_SPEC_INT, 2u | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_UNSIGNED, 2u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_UNSIGNED | WF_SPEC_INT, 2u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_LONG, BUSTER_WF_SPEC_LONG_TYPE),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_LONG | WF_SPEC_INT, BUSTER_WF_SPEC_LONG_TYPE),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SIGNED | WF_SPEC_LONG, BUSTER_WF_SPEC_LONG_TYPE),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SIGNED | WF_SPEC_LONG | WF_SPEC_INT, BUSTER_WF_SPEC_LONG_TYPE),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_UNSIGNED | WF_SPEC_LONG, BUSTER_WF_SPEC_LONG_TYPE | BUSTER_WF_TY_UNSIGNED),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_UNSIGNED | WF_SPEC_LONG | WF_SPEC_INT, BUSTER_WF_SPEC_LONG_TYPE | BUSTER_WF_TY_UNSIGNED),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_LONG | WF_SPEC_LONG2, BUSTER_WF_SPEC_LONG_LONG_TYPE),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_LONG | WF_SPEC_LONG2 | WF_SPEC_INT, BUSTER_WF_SPEC_LONG_LONG_TYPE),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SIGNED | WF_SPEC_LONG | WF_SPEC_LONG2, BUSTER_WF_SPEC_LONG_LONG_TYPE),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SIGNED | WF_SPEC_LONG | WF_SPEC_LONG2 | WF_SPEC_INT, BUSTER_WF_SPEC_LONG_LONG_TYPE),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_UNSIGNED | WF_SPEC_LONG | WF_SPEC_LONG2, BUSTER_WF_SPEC_LONG_LONG_TYPE | BUSTER_WF_TY_UNSIGNED),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_UNSIGNED | WF_SPEC_LONG | WF_SPEC_LONG2 | WF_SPEC_INT, BUSTER_WF_SPEC_LONG_LONG_TYPE | BUSTER_WF_TY_UNSIGNED),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_INT128, 3u | BUSTER_WF_TY_I128),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_SIGNED | WF_SPEC_INT128, 3u | BUSTER_WF_TY_I128),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_UNSIGNED | WF_SPEC_INT128, 3u | BUSTER_WF_TY_I128 | BUSTER_WF_TY_UNSIGNED),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_FLOAT, 2u | BUSTER_WF_TY_FLOAT | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_DOUBLE, 3u | BUSTER_WF_TY_FLOAT | BUSTER_WF_SPEC_QUICK),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_LONG | WF_SPEC_DOUBLE, BUSTER_WF_SPEC_LONG_DOUBLE_TYPE),
    BUSTER_WF_SPEC_TYPE(WF_SPEC_FLOAT128, 1u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_FLOAT),
};

// The entry that a set's mix finds: its own only if it names a type.
static inline __attribute__((always_inline)) const WfSpecType* wf_spec_type_entry(uint32_t mix)
{
    return &wf_spec_types[BUSTER_WF_SPEC_SLOT(mix)];
}

static inline __attribute__((always_inline)) WfType wf_spec_type_of(const WfSpecType* entry)
{
    return wf_type_make(entry->type & BUSTER_WF_TY_MASK, (entry->type & BUSTER_WF_SPEC_MARKED) != 0u ? BUSTER_WF_TYPE_MARK : 0u);
}

// The type of each keyword that is one by itself, one more than its word.
static const uint32_t wf_spec_plain_types[33] __attribute__((aligned(64))) = {
    [WF_TOK_KW_VOID - WF_TOK_KW_VOID] = BUSTER_WF_TY_VOID + 1u,
    [WF_TOK_KW_CHAR - WF_TOK_KW_VOID] = 0u + 1u,
    [WF_TOK_KW_SHORT - WF_TOK_KW_VOID] = 1u + 1u,
    [WF_TOK_KW_INT - WF_TOK_KW_VOID] = 2u + 1u,
    [WF_TOK_KW_LONG - WF_TOK_KW_VOID] = BUSTER_WF_LONG_IS_MARKED ? 0u : 3u + 1u,
    [WF_TOK_KW_BOOL - WF_TOK_KW_VOID] = (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PUNSIGNED) + 1u,
    [WF_TOK_KW_FLOAT - WF_TOK_KW_VOID] = (2u | BUSTER_WF_TY_FLOAT) + 1u,
    [WF_TOK_KW_DOUBLE - WF_TOK_KW_VOID] = (3u | BUSTER_WF_TY_FLOAT) + 1u,
};

static inline __attribute__((always_inline)) uint32_t wf_spec_plain(uint8_t kind)
{
    const uint32_t at = (uint32_t)kind - WF_TOK_KW_VOID;
    return at < 33u ? wf_spec_plain_types[at] : 0u;
}

// Whether a list ends in front of a token of this kind if a type stands in it: every keyword that goes on has a kind of its own.
static inline __attribute__((always_inline)) bool wf_spec_ends(uint8_t kind)
{
    return kind < WF_TOK_KW_BASE;
}

// The type at kinds, one more than its word, if it is one keyword or `unsigned` and one more; else 0. The readers of parameters and of
// declarations at file scope ask it: most of their lists are no longer, and the token behind it shows whether this one is.
static inline __attribute__((always_inline)) uint32_t wf_spec_quick(const uint8_t* kinds, uint32_t* count)
{
    const uint32_t sized = (uint32_t)kinds[1] - WF_TOK_KW_CHAR;
    uint32_t result = wf_spec_plain(kinds[0]);
    *count = 1u;
    if (kinds[0] == WF_TOK_KW_UNSIGNED && sized < BUSTER_WF_LAST_PLAIN_KW)
    {
        result = (sized | BUSTER_WF_TY_UNSIGNED) + 1u;
        *count = 2u;
    }
    return result;
}

// wf_type_qualify's qualifiers for the words of a set.
static inline __attribute__((always_inline)) uint32_t wf_spec_quals(uint32_t words)
{
    return ((words & WF_SPEC_CONST) != 0u ? BUSTER_WF_TYPE_CONST : 0u) | ((words & WF_SPEC_VOLATILE) != 0u ? BUSTER_WF_TYPE_VOLATILE : 0u) |
           ((words & WF_SPEC_RESTRICT) != 0u ? BUSTER_WF_TYPE_RESTRICT : 0u) | ((words & WF_SPEC_ATOMIC) != 0u ? BUSTER_WF_TYPE_ATOMIC : 0u);
}

// ---------------------------------------------------------------------------
// Eight tokens
// ---------------------------------------------------------------------------

typedef struct WfSpecRun WfSpecRun;
struct WfSpecRun
{
    uint32_t words;
    uint32_t count; // of its tokens
    uint32_t longs; // a bit for each `long`
};

// The words of the keywords whose places in wf_spec_bit are bit's, for those of the eight that in has a bit for.
static inline __attribute__((always_inline)) uint32_t wf_spec_words(__m128i bit, uint32_t in)
{
    return (uint32_t)_mm512_reduce_or_epi64(_mm512_maskz_sllv_epi64((__mmask8)in, _mm512_set1_epi64(1), _mm512_cvtepu8_epi64(bit)));
}

// Each kind's place in wf_spec_bit, whose table has the kinds from 64 to 127 alone.
static inline __attribute__((always_inline)) __m128i wf_spec_bits(__m128i k)
{
    const __mmask16 tabled = _mm_cmpeq_epi8_mask(_mm_and_si128(k, _mm_set1_epi8((char)0xc0)), _mm_set1_epi8(0x40));
    return _mm512_castsi512_si128(_mm512_maskz_permutexvar_epi8(tabled, _mm512_castsi128_si512(k), _mm512_load_si512(wf_spec_bit)));
}

// The keywords from kinds on up to the first token that is none, 8 or LEFT of them at most.
static inline __attribute__((always_inline)) WfSpecRun wf_spec_run(const uint8_t* kinds, uint32_t left)
{
    const __m128i k = _mm_loadl_epi64((const __m128i*)(const void*)kinds);
    const __m128i bit = wf_spec_bits(k);
    const uint32_t is_word = _bzhi_u32((uint32_t)_mm_test_epi8_mask(bit, bit), left < 8u ? left : 8u); // bzhi reads 8 bits of its count
    const uint32_t count = _tzcnt_u32(~is_word);
    const uint32_t in = _bzhi_u32(is_word, count);
    const WfSpecRun run = {
        .words = wf_spec_words(bit, in),
        .count = count,
        .longs = in & (uint32_t)_mm_cmpeq_epi8_mask(k, _mm_set1_epi8((char)WF_TOK_KW_LONG)),
    };
    return run;
}

// The words that stand twice or more among the first count kinds, all of them keywords.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_spec_twice_cold(const uint8_t* kinds, uint32_t count)
{
    uint32_t seen = 0u;
    uint32_t twice = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const uint32_t word = UINT32_C(1) << wf_spec_bit[(kinds[i] - 64u) & 63u];
        twice |= seen & word;
        seen |= word;
    }
    return twice;
}

// A list's words so far.
typedef struct WfSpecSet WfSpecSet;
struct WfSpecSet
{
    uint32_t words; // a second `long` has its word from wf_spec_set_end on
    uint32_t twice; // those that stand there more than once
    uint32_t longs; // how many `long`s
};

// Takes the keywords from *pos_io on into the set, 8 at most.
static inline __attribute__((always_inline)) void wf_spec_take(WfSpecSet* set, const uint8_t* kinds, uint32_t* pos_io, uint32_t limit)
{
    const uint32_t p = *pos_io;
    const WfSpecRun run = wf_spec_run(kinds + p, limit - p);
    set->twice |= set->words & run.words;
    // Each token has a word of its own, but for the second `long`.
    if (BUSTER_UNLIKELY((uint32_t)__builtin_popcount(run.words) + (uint32_t)__builtin_popcount(run.longs & (run.longs - 1u)) != run.count))
    {
        set->twice |= wf_spec_twice_cold(kinds + p, run.count);
    }
    set->words |= run.words;
    set->longs += (uint32_t)__builtin_popcount(run.longs);
    *pos_io = p + run.count;
}

// Takes one word into the set.
static inline __attribute__((always_inline)) void wf_spec_add(WfSpecSet* set, uint32_t word)
{
    set->twice |= set->words & word;
    set->words |= word;
}

// The list is read: two `long`s are WF_SPEC_LONG2, and more stand there too often.
static inline __attribute__((always_inline)) void wf_spec_set_end(WfSpecSet* set)
{
    set->words |= set->longs == 2u ? WF_SPEC_LONG2 : 0u;
    set->twice = (set->twice & ~(uint32_t)WF_SPEC_LONG) | (set->longs > 2u ? WF_SPEC_LONG : 0u);
}

// ---------------------------------------------------------------------------
// What C refuses
// ---------------------------------------------------------------------------

// Where a list of specifiers stands.
typedef enum WfSpecPlace : uint8_t
{
    WF_SPEC_IN_TYPE_NAME, // in a cast, `sizeof`, `_Generic`, a compound literal
    WF_SPEC_IN_MEMBER,    // in front of a struct or union member
    WF_SPEC_IN_PARAMETER,
    WF_SPEC_IN_FILE,
    WF_SPEC_IN_BLOCK,
    WF_SPEC_PLACES,
} WfSpecPlace;

// The words that no list in a place may have.
static const uint32_t wf_spec_refused[WF_SPEC_PLACES] = {
    [WF_SPEC_IN_TYPE_NAME] = WF_SPEC_STORAGE | WF_SPEC_THREAD_LOCAL | WF_SPEC_FUNCTION | WF_SPEC_ALIGNAS,                          // 6.7.7, 6.7.5p2
    [WF_SPEC_IN_MEMBER] = WF_SPEC_STORAGE | WF_SPEC_THREAD_LOCAL | WF_SPEC_FUNCTION,                                               // 6.7.2.1
    [WF_SPEC_IN_PARAMETER] = (WF_SPEC_STORAGE & ~WF_SPEC_REGISTER) | WF_SPEC_THREAD_LOCAL | WF_SPEC_FUNCTION | WF_SPEC_ALIGNAS,   // 6.7.6.3p2, 6.7.5p2
    [WF_SPEC_IN_FILE] = WF_SPEC_AUTO, // 6.9p2, and wf_spec_check_declarator_cold has `register`
    [WF_SPEC_IN_BLOCK] = 0u,
};

// Whether a set's storage classes and function specifiers can stand together in a place.
static inline __attribute__((always_inline)) bool wf_spec_storage_ok(uint32_t words, WfSpecPlace place)
{
    const uint32_t storage = words & WF_SPEC_STORAGE;
    const bool tls = (words & WF_SPEC_THREAD_LOCAL) != 0u;
    const bool linked = (words & (WF_SPEC_STATIC | WF_SPEC_EXTERN)) != 0u;
    return (words & wf_spec_refused[place]) == 0u && (storage & (storage - 1u)) == 0u &&
           (!tls || linked || (storage == 0u && place == WF_SPEC_IN_FILE)) && // 6.7.1p3
           ((words & WF_SPEC_TYPEDEF) == 0u || (words & WF_SPEC_FUNCTION) == 0u) &&
           ((words & WF_SPEC_ALIGNAS) == 0u || (words & (WF_SPEC_TYPEDEF | WF_SPEC_REGISTER)) == 0u); // 6.7.5p2
}

// Whether a set's type words name the type of entry, no word stands twice that may not, and nothing else needs a look.
static inline __attribute__((always_inline)) bool wf_spec_is_plain(const WfSpecSet* set, const WfSpecType* entry, WfSpecPlace place)
{
    return entry->mix == (set->words & WF_SPEC_MIX) && (set->twice & ~WF_SPEC_REPEATED) == 0u &&
           (set->words & (WF_SPEC_COMPLEX | WF_SPEC_RESTRICT | WF_SPEC_ATOMIC)) == 0u && wf_spec_storage_ok(set->words, place);
}

// Refuses a set that C has no declaration for, and gives one with `_Complex` its type. type is what its other words name.
BUSTER_WF_PRESERVE_COLD
static uint64_t wf_spec_rare_cold(WfEngine* eng, uint32_t words, uint32_t twice, uint64_t packed, WfSpecPlace place)
{
    WfType type = wf_type_unpack(packed);
    const uint32_t mix = words & WF_SPEC_MIX;
    const bool known = wf_spec_type_entry(mix)->mix == mix;
    const bool is_complex = (words & WF_SPEC_COMPLEX) != 0u;
    const char* fail = NULL;
    if (mix == 0u && !is_complex)
    {
        fail = (words & WF_SPEC_AUTO) != 0u && wf_c_std_effective(eng->pp_c_std) >= WF_C_STD_23
                   ? "C23 'auto' type inference is not yet supported (#6763)"
                   : "type specifier missing (implicit int is not supported in C99 and later)";
    }
    else if (is_complex && mix == WF_SPEC_NAMED && !wf_ty_is_half_float(type.word)) // which has its own message below
    {
        fail = BUSTER_WF_COMPLEX_ONLY; // `_Complex T` and `T _Complex` are no types, whatever T is
    }
    else if ((mix != 0u && !known) || (twice & (WF_SPEC_MIX | WF_SPEC_COMPLEX)) != 0u)
    {
        fail = "type specifiers that don't go together";
    }
    else if ((twice & ~WF_SPEC_REPEATED) != 0u || !wf_spec_storage_ok(words, place))
    {
        fail = "storage classes or function specifiers that don't go together";
        if ((words & WF_SPEC_ALIGNAS) != 0u && (words & wf_spec_refused[place]) == WF_SPEC_ALIGNAS)
        {
            fail = place == WF_SPEC_IN_PARAMETER ? "_Alignas cannot be applied to a function parameter"
                                                 : "_Alignas cannot be used in a type name";
        }
        else if ((words & WF_SPEC_ALIGNAS) != 0u && (words & (WF_SPEC_TYPEDEF | WF_SPEC_REGISTER)) != 0u)
        {
            fail = (words & WF_SPEC_TYPEDEF) != 0u ? "_Alignas cannot be applied to a typedef"
                                                   : "_Alignas cannot be applied to a register variable";
        }
        else if ((words & wf_spec_refused[place]) != 0u)
        {
            fail = "a storage class or function specifier where C allows none";
        }
        else if (place == WF_SPEC_IN_BLOCK && (words & (WF_SPEC_THREAD_LOCAL | WF_SPEC_STORAGE)) == WF_SPEC_THREAD_LOCAL)
        {
            fail = "a thread-local object in a function needs static or extern";
        }
    }
    else if ((words & WF_SPEC_RESTRICT) != 0u && (is_complex || !wf_type_takes_restrict(eng, type)))
    {
        fail = "restrict on a type that isn't a pointer to an object";
    }
    else if (is_complex)
    {
        // `_Complex` alone is GNU C's `_Complex double`.
        type = wf_type_make(wf_complex_spec_type_cold(eng, mix == 0u ? wf_ty_float(true) : type.word), 0u);
    }
    else if ((words & WF_SPEC_ATOMIC) != 0u && type.word == BUSTER_WF_TY_VOID)
    {
        fail = "_Atomic on an incomplete type";
    }
    else if ((words & WF_SPEC_ATOMIC) != 0u && (wf_type_is_array(type) || wf_ty_is_fn_type(type.word)))
    {
        fail = "_Atomic cannot be applied to an array or function type";
    }
    if (fail != NULL && wf_checks_on(eng))
    {
        wf_fail_cold(eng, fail);
    }
    return wf_type_pack(type);
}

// ---------------------------------------------------------------------------
// The reader
// ---------------------------------------------------------------------------

// Where the tag or the body of the `enum` in front of p is, behind its attributes, which wf_parse_enum_body_cold reads.
static inline uint32_t wf_enum_tag(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    return BUSTER_UNLIKELY(p + 1u < limit && kinds[p] == WF_TOK_KW_ATTRIBUTE) ? wf_group_end(kinds, p + 1u, limit) : p;
}

// `_Float16` and `__bf16` are not supported here (#6028), but clang's <emmintrin.h> names vectors of them (`typedef _Float16
// __v8hf __attribute__((__vector_size__(16)));`), so every program that includes an SSE2 header would be refused at the
// typedef. Bind them with BUSTER_WF_TY_HALF_FLOAT so unused header typedefs and deferred inline bodies parse while any
// object, parameter, return type or expression the unit itself uses is refused.
BUSTER_WF_COLD
static void wf_bind_half_float_cold(WfEngine* eng, uint32_t id)
{
    const uint32_t len = eng->ident_str_len[id];
    const uint8_t* const name = wf_ident_ptr(eng, id);
    const bool half = (len == 8u && memcmp(name, "_Float16", 8u) == 0) || (len == 6u && memcmp(name, "__bf16", 6u) == 0);
    if (half)
    {
        eng->has_half_float_typedef = true;
        wf_set_bind(eng, id, wf_bind_sym(WF_SYM_TYPEDEF, wf_ty_half_float(len == 6u)));
    }
}

// wf_read_specs' lists that are more than one token.
BUSTER_WF_COLD_OZ
static uint32_t wf_read_spec_list_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, WfSpecPlace place, WfWalk walk, WfType* out)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t start = *pos_io;
    uint32_t p = start;
    WfSpecSet set = { 0 };
    bool written = false; // the type is in __typeof__() or _Atomic()
    bool attributes = false;
    WfAttrOut asked = { 0 };
    WfType type = { 0 };
    bool more = p < limit;
    while (more)
    {
        const uint8_t k = kinds[p];
        const uint32_t at = p;
        uint32_t word = 0u; // of a token that no run has
        if (wf_spec_is_word(k))
        {
            wf_spec_take(&set, kinds, &p, limit);
#if BUSTER_WF_ENABLE_TRACE
            for (uint32_t i = at; i < p; i += 1u)
            {
                wf_census_skip(eng, WF_CSKIP_EXTENSION_TOK, kinds[i] == WF_TOK_KW_EXTENSION ? 1u : 0u);
            }
#endif
        }
        else if (k == WF_TOK_IDENT)
        {
            const uint32_t id = datas[p];
            if ((set.words & (WF_SPEC_MIX | WF_SPEC_COMPLEX)) == 0u)
            {
                if (BUSTER_UNLIKELY((set.words & WF_SPEC_TYPEDEF) != 0u && eng->binds[id] == 0u && p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT))
                {
                    wf_bind_half_float_cold(eng, id);
                }
                const WfBind b = eng->binds[id];
                if (wf_bind_sym_kind(b) == WF_SYM_TYPEDEF)
                {
                    type = BUSTER_UNLIKELY(id == BUSTER_WF_AUTO_TYPE_KW_ID) ? wf_parse_auto_type_cold(eng, p, limit)
                                                                            : wf_type_make(wf_val_type(b), wf_ident_code(eng, id));
                    word = WF_SPEC_NAMED;
                    p += 1u;
                }
            }
        }
        else if (k == WF_TOK_KW_STRUCT || k == WF_TOK_KW_UNION)
        {
            p += 1u;
            const uint32_t sid = wf_parse_struct_spec_cold(eng, &p, limit, k == WF_TOK_KW_UNION);
            type = wf_type_make(BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT), 0u);
            word = WF_SPEC_NAMED;
        }
        else if (k == WF_TOK_KW_ENUM)
        {
            p += 1u;
            type = wf_parse_enum_body_cold(eng, &p, limit);
            word = WF_SPEC_NAMED;
        }
        else if (k == WF_TOK_KW_TYPEOF)
        {
            type = wf_parse_typeof_cold(eng, &p, limit, walk);
            word = WF_SPEC_NAMED;
            written = true;
        }
        else if (k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS)
        {
            const bool prev_has_alignas = eng->decl_has_alignas;
            eng->decl_has_alignas = false;
            attributes = true;
            wf_read_spec_attr_cold(eng, &p, limit, &asked);
            if (eng->decl_has_alignas)
            {
                word = WF_SPEC_ALIGNAS;
            }
            eng->decl_has_alignas = eng->decl_has_alignas || prev_has_alignas;
        }
        else if (k == WF_TOK_KW_AUTO)
        {
            word = WF_SPEC_AUTO;
            if (wf_tok_is_atomic_kw(k, datas[p]))
            {
                word = WF_SPEC_ATOMIC;
                if (p + 1u < limit && kinds[p + 1u] == WF_TOK_LPAREN)
                {
                    word |= WF_SPEC_NAMED;
                    written = true;
                    if (!wf_parse_atomic_type_spec_cold(eng, &p, limit, walk, &type) && wf_checks_on(eng))
                    {
                        wf_fail_cold(eng, "_Atomic() with something else than a type name"); // 6.7.2.4p4
                    }
                }
            }
            p += p == at ? 1u : 0u;
        }
        wf_spec_add(&set, word);
        more = p != at && p < limit;
    }
    wf_spec_set_end(&set);
    // Before C99 an omitted type in a block declaration defaults to int.
    if (BUSTER_UNLIKELY(place == WF_SPEC_IN_BLOCK && (set.words & (WF_SPEC_MIX | WF_SPEC_COMPLEX | WF_SPEC_STORAGE)) == WF_SPEC_AUTO &&
                        wf_c_std_effective(eng->pp_c_std) < WF_C_STD_99))
    {
        set.words |= WF_SPEC_INT;
    }
    uint32_t words = set.words;
    if ((words & ~(uint32_t)WF_SPEC_EXTENSION) != 0u || attributes)
    {
        eng->decl_is_inline |= (words & WF_SPEC_INLINE) != 0u;
        eng->decl_is_tls |= (words & WF_SPEC_THREAD_LOCAL) != 0u;
        if (BUSTER_UNLIKELY((words & WF_SPEC_NORETURN) != 0u))
        {
            wf_note_noreturn(eng, *pos_io, 0u);
        }
        const WfSpecType* const entry = wf_spec_type_entry(words & WF_SPEC_MIX);
        if ((words & WF_SPEC_NAMED) == 0u)
        {
            type = wf_spec_type_of(entry);
        }
        if (BUSTER_UNLIKELY(!wf_spec_is_plain(&set, entry, place)))
        {
            const bool typeless = (words & (WF_SPEC_MIX | WF_SPEC_COMPLEX)) == 0u;
            if (BUSTER_UNLIKELY((words & (WF_SPEC_MIX | WF_SPEC_COMPLEX)) == WF_SPEC_COMPLEX) && p < limit && kinds[p] == WF_TOK_IDENT &&
                wf_bind_sym_kind(eng->binds[datas[p]]) == WF_SYM_TYPEDEF)
            {
                words |= WF_SPEC_NAMED;
            }
            if (typeless && p < limit && kinds[p] == WF_TOK_SEMI)
            {
                type = wf_type_int(WF_RANK_INT, false); // `__attribute__((x));` and `static;` declare nothing
            }
            else if (typeless && p + 1u < limit && kinds[p] == WF_TOK_IDENT && kinds[p + 1u] == WF_TOK_IDENT && wf_checks_on(eng))
            {
                wf_fail_undeclared_cold(eng, datas[p], "unknown type name");
            }
            else
            {
                type = wf_type_unpack(wf_spec_rare_cold(eng, words, set.twice, wf_type_pack(type), place));
            }
        }
        if (BUSTER_UNLIKELY(written && place == WF_SPEC_IN_FILE && wf_ty_varies_cold(eng, wf_ty_unatomic(eng, type.word), false)))
        {
            wf_fail_cold(eng, "a variably modified type at file scope"); // 6.7.6.2p2. A type name there may have one, and a parameter
        }
        type = wf_type_qualify(eng, type, wf_spec_quals(words));
        if (BUSTER_UNLIKELY(asked.vector != 0u))
        {
            type = wf_type_vector_cold(eng, type, asked.vector);
        }
        words |= attributes ? WF_SPEC_EXTENSION : 0u;
        if (BUSTER_UNLIKELY((words & WF_SPEC_REGISTER) != 0u) && place == WF_SPEC_IN_BLOCK)
        {
            eng->place_start |= BUSTER_WF_PLACE_REGISTER;
            eng->place_mark |= BUSTER_WF_PLACE_REGISTER;
        }
    }
    else
    {
        type = wf_type_int(WF_RANK_INT, false);
        words = 0u;
    }
    *out = type;
    *pos_io = p;
    return words;
}

// Reads the specifiers from *pos_io up to limit, as walk says, with their type in *out. Returns their words: 0 if there are none, in
// which case it may still have passed an `__extension__`, and WF_SPEC_EXTENSION if there are only attributes. A typedef's name is a
// type only where none stands in front of it: any other is what the declaration declares (C17 6.7.8p3), as in
// `typedef int s; struct A { int s; };`.
BUSTER_WF_COLD_OZ
static uint32_t wf_read_specs(WfEngine* eng, uint32_t* pos_io, uint32_t limit, WfSpecPlace place, WfWalk walk, WfType* out)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t p = *pos_io;
    const uint8_t k = kinds[p];
    // Most lists are one token, a keyword or a name, and the next one shows it.
    const uint32_t plain = wf_spec_plain(k);
    WfType type = wf_type_make(plain - 1u, 0u);
    uint32_t words = plain != 0u ? UINT32_C(1) << wf_spec_bit[k - WF_TOK_KW_BASE] : 0u;
    if (k == WF_TOK_IDENT)
    {
        const uint32_t id = datas[p];
        const WfBind b = eng->binds[id];
        words = wf_bind_sym_kind(b) == WF_SYM_TYPEDEF && id != BUSTER_WF_AUTO_TYPE_KW_ID ? WF_SPEC_NAMED : 0u;
        type = wf_type_make(wf_val_type(b), wf_ident_code(eng, id));
    }
    if (words != 0u && p + 1u < limit && wf_spec_ends(kinds[p + 1u]))
    {
        *pos_io = p + 1u;
        *out = type;
    }
    else
    {
        words = wf_read_spec_list_cold(eng, pos_io, limit, place, walk, out);
    }
    return words;
}

// Where the declarator ends whose tokens behind the name, or behind a FUNCTION's parameters, begin at p: at a `,` if another one follows. An old-style definition's
// declarations have some, too, but stand right behind the parameters.
static uint32_t wf_spec_declarator_end(const uint8_t* kinds, uint32_t p, uint32_t limit, bool function)
{
    bool more = p < limit;
    while (more)
    {
        const uint8_t k = kinds[p];
        const bool open = k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET || k == WF_TOK_LBRACE; // a result's parameters or size, or an operand
        more = k == WF_TOK_KW_ASM || k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_EXTENSION || (open && k != WF_TOK_LBRACE) || (!function && k != WF_TOK_COMMA && k != WF_TOK_SEMI);
        p = !more ? p : open ? wf_group_end(kinds, p, limit) : p + 1u;
        more = more && p < limit;
    }
    return p;
}

// Refuses words that what the declaration declares can't have: `inline` and `_Noreturn` are a function's (C17 6.7.4p1), and
// `_Thread_local` an object's (6.7.1p4). In a block a function has no storage class but `extern` (6.7.1p7), and at file scope
// nothing has `register` (6.9p2). Two errors have messages of their own later: a function's body in a block, and an `asm` that
// names a register at file scope. type is the specifiers', and the first of the declarators starts at p.
BUSTER_WF_PRESERVE_COLD
static void wf_spec_check_declarator_cold(WfEngine* eng, uint32_t words, uint32_t p, uint32_t limit, uint32_t type, WfSpecPlace place)
{
    const uint8_t* const kinds = eng->tile->kind;
    const char* fail = NULL;
    bool next = (words & (WF_SPEC_FUNCTION | WF_SPEC_THREAD_LOCAL | WF_SPEC_REGISTER | WF_SPEC_AUTO | WF_SPEC_ALIGNAS)) != 0u;
    while (next)
    {
        uint32_t groups = 0u; // the parentheses around the name
        uint64_t stars = 0u;  // a bit for each, the innermost lowest, and above them one for what stands in front of all: whether it has a `*`
        bool more = true;
        while (more && p < limit)
        {
            const uint8_t k = kinds[p];
            const bool open = k == WF_TOK_LPAREN && groups < 63u;
            groups += open ? 1u : 0u;
            stars = open ? stars << 1 : stars | (k == WF_TOK_STAR ? 1u : 0u);
            more = open || k == WF_TOK_STAR || (wf_role_lut[k] & BUSTER_WF_ROLE_QUAL) != 0u || k == WF_TOK_KW_ATTRIBUTE || wf_tok_is_atomic_kw(k, eng->tile->data[p]);
            p = !more ? p : k == WF_TOK_KW_ATTRIBUTE ? wf_group_end(kinds, p + 1u, limit) : p + 1u;
        }
        const bool named = p + 1u < limit && kinds[p] == WF_TOK_IDENT;
        const bool of_function = wf_ty_is_fn_type(type) && stars == 0u;
        // `(f)(int)` and `*(f)(int)` are functions, `(*f)(int)` is a pointer to one.
        uint32_t behind = p + 1u;
        while (groups != 0u && (stars & 1u) == 0u && behind < limit && kinds[behind] == WF_TOK_RPAREN)
        {
            groups -= 1u;
            stars >>= 1;
            behind += 1u;
        }
        const bool called = named && behind < limit && kinds[behind] == WF_TOK_LPAREN;
        const bool function = named && (called || of_function);
        behind = called ? wf_group_end(kinds, behind, limit) : behind;
        while (groups != 0u && behind < limit && kinds[behind] == WF_TOK_RPAREN)
        {
            groups -= 1u;
            behind += 1u;
        }
        const uint8_t after = behind < limit ? kinds[behind] : WF_TOK_EOF;
        const char* const own = named && !function && (words & WF_SPEC_FUNCTION) != 0u                                       ? "inline or _Noreturn on something that isn't a function"
                                : function && (words & WF_SPEC_THREAD_LOCAL) != 0u                                            ? "_Thread_local on a function"
                                : function && (words & WF_SPEC_ALIGNAS) != 0u ? "_Alignas cannot be applied to a function"
                                : place == WF_SPEC_IN_FILE && (words & WF_SPEC_REGISTER) != 0u && (after != WF_TOK_KW_ASM || function) ? "a storage class or function specifier where C allows none"
                                : place != WF_SPEC_IN_FILE && function && after != WF_TOK_LBRACE && (words & (WF_SPEC_AUTO | WF_SPEC_REGISTER)) != 0u
                                    ? "a function that a block declares has a storage class other than extern"
                                    : NULL;
        fail = fail != NULL ? fail : own;
        p = named ? wf_spec_declarator_end(kinds, behind, limit, function) : limit;
        next = fail == NULL && p < limit && kinds[p] == WF_TOK_COMMA;
        p += 1u;
    }
    if (fail != NULL && wf_checks_on(eng))
    {
        wf_fail_cold(eng, fail);
    }
}
