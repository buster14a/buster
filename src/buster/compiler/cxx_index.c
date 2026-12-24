// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The index of a C++ unit's declarations at namespace scope (#6135, docs/cxx-rust-frontends.md): a row for each, with its
// name, kind and place. --unchecked builds it, to read only the declarations that the object needs.
//
// Producer: cxx_index_unit, after cxx_end_tape. Consumer: the reader. Contract: the rows (CxxDecl) are in the order of the
// text and never read inside a body, a parameter list or an initializer in brackets; the names' table (cxx_names.c) has
// them by scope and name. A declaration that this file can't read fails the unit.
//
// One kind of declaration has no row: `struct A { struct B *b; };` declares B in A's namespace. Reading every body for these
// would cost each unit more than they are worth: clang finds one in each of X0's 17 units, glibc's __locale_data. So a
// reader that doesn't find a name here has to look for a class's key in front of it before it reports an error.
//
// Two passes:
//   - cxx_mark_outline works on 64 tokens at a time without a branch on what they are. It computes each token's depth in
//     brackets and marks the tokens at depth 0: the outline, a fifth of the tape. The braces of namespaces and linkage
//     blocks don't count; they get kinds of their own first. cxx_write_outline then packs the outline's kinds, places and
//     data, so that the second pass rarely reads the tape, which is larger than L2.
//   - The rest reads the outline from declaration to declaration. A pair of brackets is two tokens there. The order is C++'s:
//     whether a `<` opens a list can depend on the templates declared before it. That is asked only where both readings
//     are possible, inside another list and in an expression without parentheses.
//
// Layout: the outline; names of operators; angle brackets; qualified names and scopes; rows; specifiers; declarators;
// declarations; the unit.
#pragma once

#include <buster/compiler/c_wavefront_base.h>

typedef struct CxxIndexer CxxIndexer;
struct CxxIndexer
{
    WfEngine* eng;
    CxxUnit* unit;
    const uint8_t* kinds; // the tape's
    const uint32_t* data;
    uint8_t* line;        // the outline's kinds, followed by 128 CXX_TOK_END
    uint32_t* at;         // its places in the tape
    uint32_t* value;      // and the tape's data there: a name's number, a bracket's partner
    uint32_t count;
    uint32_t capacity;    // of the three
    uint32_t scope;       // the namespace being read
    uint8_t* name_bits;   // by identifier: BUSTER_CXX_NAME_TEMPLATE and the others below
    uint32_t* name_rows;  // by identifier: its newest row in any scope; while the rows are made, `next` leads to older ones
    uint32_t name_count;
    // The declaration being read.
    uint32_t begin;       // its first token in the tape
    uint32_t headers;     // the outline's places of its first `template <` and behind its last header, while one is read as
    uint32_t headers_end; // far as it goes; both UINT32_MAX without one
    uint8_t flags;
    uint8_t kind;         // of a declarator that is no function: a variable, or a type behind `typedef`
    uint32_t type;        // the outline's place of the specifier that names its type, or UINT32_MAX for a built-in one
    uint32_t final_name;  // the identifier `final`
    uint32_t row_end;     // lookups see the rows in front of this one: what an alias names was declared before it
    uint32_t steps;       // that the lookup at hand has taken from one declaration to another (BUSTER_CXX_MAX_STEPS)
    uint32_t refused;     // declarations that this file can't read
    uint32_t refused_at;  // the first one's token
    uint32_t outer_count;
    uint32_t outer[256];  // the scopes around the open namespaces' and linkage blocks' braces
};

// What a search in a class says (cxx_find_member): unknown when it or a base has no definition at hand.
typedef enum CxxFound
{
    CXX_FOUND_NOT,
    CXX_FOUND_YES,
    CXX_FOUND_UNKNOWN,
} CxxFound;

// The longest outline that is made of a declarator's parentheses.
#define BUSTER_CXX_INNER_OUTLINE 1024u

// A lookup goes from a using-declaration, an alias or a class with bases to an earlier declaration that it names, and on
// from there. It ends after this many steps, the ones of lookups inside of it included.
#define BUSTER_CXX_MAX_STEPS 256u

// What the rows so far say of an identifier.
#define BUSTER_CXX_NAME_TEMPLATE 1u  // a template has the name
#define BUSTER_CXX_NAME_PARAMETER 2u // a template's parameter may have it, which hides the template

// What a word means among a declaration's specifiers.
enum CxxSpecifier
{
    CXX_SPEC_END,       // not a specifier
    CXX_SPEC_PLAIN,     // says nothing that the index keeps
    CXX_SPEC_STATIC,
    CXX_SPEC_EXTERN,
    CXX_SPEC_INLINE,
    CXX_SPEC_TYPEDEF,
    CXX_SPEC_ATTRIBUTE, // cxx_skip_attributes reads it
    CXX_SPEC_EXPLICIT,  // may have a condition in parentheses
    CXX_SPEC_TYPE,      // a type of its own
    CXX_SPEC_TYPE_OF,   // a type with an operand in parentheses, such as decltype(x)
    CXX_SPEC_TYPENAME,
    CXX_SPEC_CLASS,
    CXX_SPEC_ENUM,
    CXX_SPEC_NAME,
};

static const uint8_t cxx_specifiers[256] = {
    [CXX_TOK_VOID ... CXX_TOK_COMPLEX] = CXX_SPEC_TYPE,
    [CXX_TOK_AUTO] = CXX_SPEC_TYPE,
    [CXX_TOK_BITINT] = CXX_SPEC_TYPE_OF,
    [CXX_TOK_DECLTYPE] = CXX_SPEC_TYPE_OF,
    [CXX_TOK_TYPEOF] = CXX_SPEC_TYPE_OF,
    [CXX_TOK_ATOMIC] = CXX_SPEC_TYPE_OF,
    [CXX_TOK_TRANSFORM] = CXX_SPEC_TYPE_OF,
    [CXX_TOK_TYPENAME] = CXX_SPEC_TYPENAME,
    [CXX_TOK_CLASS ... CXX_TOK_UNION] = CXX_SPEC_CLASS,
    [CXX_TOK_ENUM] = CXX_SPEC_ENUM,
    [CXX_TOK_CONST ... CXX_TOK_RESTRICT] = CXX_SPEC_PLAIN,
    [CXX_TOK_TYPEDEF] = CXX_SPEC_TYPEDEF,
    [CXX_TOK_STATIC] = CXX_SPEC_STATIC,
    [CXX_TOK_EXTERN] = CXX_SPEC_EXTERN,
    [CXX_TOK_INLINE] = CXX_SPEC_INLINE,
    [CXX_TOK_VIRTUAL] = CXX_SPEC_PLAIN,
    [CXX_TOK_EXPLICIT] = CXX_SPEC_EXPLICIT,
    [CXX_TOK_FRIEND] = CXX_SPEC_PLAIN,
    [CXX_TOK_CONSTEXPR] = CXX_SPEC_INLINE,
    [CXX_TOK_CONSTEVAL] = CXX_SPEC_INLINE,
    [CXX_TOK_CONSTINIT ... CXX_TOK_REGISTER] = CXX_SPEC_PLAIN,
    [CXX_TOK_NORETURN ... CXX_TOK_NULLABILITY] = CXX_SPEC_ATTRIBUTE,
    [CXX_TOK_PRAGMA] = CXX_SPEC_ATTRIBUTE,
    [CXX_TOK_LBRACKET] = CXX_SPEC_ATTRIBUTE,
    [CXX_TOK_NAME] = CXX_SPEC_NAME,
    [CXX_TOK_SCOPE] = CXX_SPEC_NAME,
};

// ---------------------------------------------------------------------------
// The outline
// ---------------------------------------------------------------------------

// The `{` of the namespace whose `namespace` is at p, or 0 for an alias or a using-directive.
static uint32_t cxx_namespace_brace(const uint8_t* kinds, const uint32_t* data, uint32_t p)
{
    uint32_t q = p + 1u;
    bool more = true;
    while (more)
    {
        const uint8_t k = kinds[q];
        const bool attribute = k == CXX_TOK_LBRACKET || k == CXX_TOK_LPAREN;
        more = attribute || k == CXX_TOK_NAME || k == CXX_TOK_SCOPE || k == CXX_TOK_INLINE || k == CXX_TOK_ATTRIBUTE;
        q = attribute ? data[q] + 1u : (more ? q + 1u : q);
    }
    return kinds[q] == CXX_TOK_LBRACE ? q : 0u;
}

// Gives the braces of the namespaces and linkage blocks that start at the tape's tokens p + i, i a bit of `at`, their kinds.
BUSTER_WF_COLD
static void cxx_mark_outer_braces(CxxUnit* unit, uint32_t p, uint64_t at)
{
    uint8_t* const kinds = unit->tape.kinds;
    const uint32_t* const data = unit->tape.data;
    for (; at != 0u; at &= at - 1u)
    {
        const uint32_t q = p + (uint32_t)_tzcnt_u64(at);
        const bool linkage = kinds[q] == CXX_TOK_EXTERN && kinds[q + 1u] == CXX_TOK_STRING && kinds[q + 2u] == CXX_TOK_LBRACE;
        const uint32_t brace = linkage ? q + 2u : (kinds[q] == CXX_TOK_NAMESPACE ? cxx_namespace_brace(kinds, data, q) : 0u);
        if (brace != 0u)
        {
            kinds[brace] = CXX_TOK_OUTER_LBRACE;
            kinds[data[brace]] = CXX_TOK_OUTER_RBRACE;
        }
    }
}

// Marks the tokens that stand in no bracket, 64 to a word of `keep`, and counts them. A bracket stands outside its own pair.
BUSTER_WF_WARM_FE
static uint32_t cxx_mark_outline(CxxIndexer* x, uint64_t* keep)
{
    static const uint8_t lanes[3][64] __attribute__((aligned(64))) = {
#define BUSTER_CXX_X8(a) a, a, a, a, a, a, a, a
        { BUSTER_CXX_X8(0), BUSTER_CXX_X8(7), BUSTER_CXX_X8(0), BUSTER_CXX_X8(23), BUSTER_CXX_X8(0), BUSTER_CXX_X8(39), BUSTER_CXX_X8(0), BUSTER_CXX_X8(55) },
        { BUSTER_CXX_X8(0), BUSTER_CXX_X8(0), BUSTER_CXX_X8(15), BUSTER_CXX_X8(15), BUSTER_CXX_X8(0), BUSTER_CXX_X8(0), BUSTER_CXX_X8(47), BUSTER_CXX_X8(47) },
        { BUSTER_CXX_X8(0), BUSTER_CXX_X8(0), BUSTER_CXX_X8(0), BUSTER_CXX_X8(0), BUSTER_CXX_X8(31), BUSTER_CXX_X8(31), BUSTER_CXX_X8(31), BUSTER_CXX_X8(31) },
#undef BUSTER_CXX_X8
    };
    const __m512i v_lane0 = _mm512_load_si512((const void*)lanes[0]);
    const __m512i v_lane1 = _mm512_load_si512((const void*)lanes[1]);
    const __m512i v_lane2 = _mm512_load_si512((const void*)lanes[2]);
    const __m512i v_one = _mm512_set1_epi8(1);
    const uint8_t* const kinds = x->kinds;
    const uint32_t n = x->unit->tape.count;
    uint32_t count = 0u;
    int32_t depth = 0;
    for (uint32_t i = 0u; i < n; i += 64u)
    {
        __m512i k = _mm512_loadu_si512((const void*)(kinds + i));
        const uint64_t outer = (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(CXX_TOK_NAMESPACE)) | (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(CXX_TOK_EXTERN));
        if (outer != 0u)
        {
            cxx_mark_outer_braces(x->unit, i, outer);
            k = _mm512_loadu_si512((const void*)(kinds + i));
        }
        const __mmask64 bracket = _mm512_cmple_epu8_mask(_mm512_sub_epi8(k, _mm512_set1_epi8(CXX_TOK_LPAREN)), _mm512_set1_epi8(CXX_TOK_RBRACKET - CXX_TOK_LPAREN));
        const __mmask64 closer = _mm512_mask_test_epi8_mask(bracket, k, v_one);
        const __mmask64 opener = _kandn_mask64(closer, bracket);
        const int32_t closers = (int32_t)_mm_popcnt_u64((uint64_t)closer);
        uint64_t kept = 0u;
        if (depth <= closers)
        {
            // How the depth has changed since the block's start, up to and with each token: sums over 8 bytes, 16, 32 and 64.
            __m512i sum = _mm512_mask_sub_epi8(_mm512_maskz_mov_epi8(opener, v_one), closer, _mm512_setzero_si512(), v_one);
            sum = _mm512_add_epi8(sum, _mm512_slli_epi64(sum, 8));
            sum = _mm512_add_epi8(sum, _mm512_slli_epi64(sum, 16));
            sum = _mm512_add_epi8(sum, _mm512_slli_epi64(sum, 32));
            sum = _mm512_add_epi8(sum, _mm512_maskz_permutexvar_epi8(UINT64_C(0xff00ff00ff00ff00), v_lane0, sum));
            sum = _mm512_add_epi8(sum, _mm512_maskz_permutexvar_epi8(UINT64_C(0xffff0000ffff0000), v_lane1, sum));
            sum = _mm512_add_epi8(sum, _mm512_maskz_permutexvar_epi8(UINT64_C(0xffffffff00000000), v_lane2, sum));
            sum = _mm512_mask_sub_epi8(sum, opener, sum, v_one); // an opener stands outside
            const uint32_t left = n - i;
            const uint64_t live = left >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << left) - 1u;
            kept = (uint64_t)_mm512_cmpeq_epi8_mask(sum, _mm512_set1_epi8((char)-depth)) & live;
        }
        keep[i >> 6] = kept;
        count += (uint32_t)_mm_popcnt_u64(kept);
        depth += (int32_t)_mm_popcnt_u64((uint64_t)opener) - closers;
    }
    return count;
}

// Writes the marked tokens' kinds, places and data to x->line, x->at and x->value.
BUSTER_WF_WARM_FE
static void cxx_write_outline(CxxIndexer* x, const uint64_t* keep)
{
    const __m512i v_iota = _mm512_load_si512((const void*)wf_iota64);
    const uint32_t n = x->unit->tape.count;
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < n; i += 64u)
    {
        uint64_t m = keep[i >> 6];
        if (m != 0u)
        {
            const __m512i places = _mm512_maskz_compress_epi8((__mmask64)m, v_iota);
            const __m512i v_base = _mm512_set1_epi32((int)i);
            _mm512_storeu_si512((void*)(x->line + count), _mm512_maskz_compress_epi8((__mmask64)m, _mm512_loadu_si512((const void*)(x->kinds + i))));
            _mm512_storeu_si512((void*)(x->at + count), _mm512_add_epi32(v_base, _mm512_cvtepu8_epi32(_mm512_castsi512_si128(places))));
            if (_mm_popcnt_u64(m) > 16)
            {
                _mm512_storeu_si512((void*)(x->at + count + 16u), _mm512_add_epi32(v_base, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(places, 1))));
                _mm512_storeu_si512((void*)(x->at + count + 32u), _mm512_add_epi32(v_base, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(places, 2))));
                _mm512_storeu_si512((void*)(x->at + count + 48u), _mm512_add_epi32(v_base, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(places, 3))));
            }
            for (uint32_t q = 0u; q < 64u; q += 16u)
            {
                const __mmask16 part = (__mmask16)(m >> q);
                _mm512_storeu_si512((void*)(x->value + count), _mm512_maskz_compress_epi32(part, _mm512_loadu_si512((const void*)(x->data + i + q))));
                count += (uint32_t)_mm_popcnt_u32(part);
            }
        }
    }
    _mm512_storeu_si512((void*)(x->line + count), _mm512_setzero_si512());
    _mm512_storeu_si512((void*)(x->line + count + 64u), _mm512_setzero_si512());
    x->count = count;
}

// A declaration that this file can't read, at the outline's token j. The unit fails, but the rest is still read, so that a
// tool can count them: from behind the next `;`, or from a brace that ends a block.
BUSTER_WF_COLD
static uint32_t cxx_refuse(CxxIndexer* x, uint32_t j)
{
    x->refused_at = x->refused == 0u ? (j < x->count ? x->at[j] : x->unit->tape.count) : x->refused_at;
    x->refused += 1u;
    while (j < x->count && x->line[j] != CXX_TOK_SEMI && x->line[j] != CXX_TOK_OUTER_RBRACE && x->line[j] != CXX_TOK_OUTER_LBRACE)
    {
        j += 1u;
    }
    return j < x->count && x->line[j] == CXX_TOK_SEMI ? j + 1u : j;
}

// The outline's next `;` from j on, or its end.
static uint32_t cxx_find_semicolon(const CxxIndexer* x, uint32_t j)
{
    uint64_t m = 0u;
    while (m == 0u && j < x->count)
    {
        const __m512i k = _mm512_loadu_si512((const void*)(x->line + j));
        m = (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(CXX_TOK_SEMI));
        j += m != 0u ? (uint32_t)_tzcnt_u64(m) : 64u;
    }
    return j < x->count ? j : x->count;
}

// ---------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------

static inline uint32_t cxx_identifier(const CxxIndexer* x, uint32_t j)
{
    return x->value[j];
}

static inline bool cxx_attribute_pair(const CxxIndexer* x, uint32_t j)
{
    return x->line[j] == CXX_TOK_LBRACKET && x->kinds[x->at[j] + 1u] == CXX_TOK_LBRACKET;
}

BUSTER_WF_WARM_FE
static uint32_t cxx_skip_some_attributes(const CxxIndexer* x, uint32_t j)
{
    bool more = true;
    while (more)
    {
        const uint8_t k = x->line[j];
        const bool parenthesized = (k == CXX_TOK_ATTRIBUTE || k == CXX_TOK_ALIGNAS) && x->line[j + 1u] == CXX_TOK_LPAREN;
        const bool alone = k == CXX_TOK_EXTENSION || k == CXX_TOK_CALL_CONVENTION || k == CXX_TOK_NULLABILITY || k == CXX_TOK_NORETURN || k == CXX_TOK_PRAGMA;
        const bool pair = cxx_attribute_pair(x, j);
        more = parenthesized || alone || pair;
        j += parenthesized ? 3u : (pair ? 2u : (alone ? 1u : 0u));
    }
    return j;
}

// Behind the attributes, alignments, calling conventions and pragmas at j.
static inline uint32_t cxx_skip_attributes(const CxxIndexer* x, uint32_t j)
{
    return cxx_specifiers[x->line[j]] == CXX_SPEC_ATTRIBUTE ? cxx_skip_some_attributes(x, j) : j;
}

// The number of the suffix that a literal operator's string at tape place p has, or 0.
BUSTER_WF_COLD
static uint32_t cxx_string_suffix(const CxxIndexer* x, uint32_t p)
{
    WfEngine* const eng = x->eng;
    const uint32_t quote = x->data[p];
    uint32_t end = quote + 1u;
    while (eng->src[end] != '"' && eng->src[end] != '\n' && eng->src[end] != 0u)
    {
        end += 1u;
    }
    const uint32_t n = cxx_literal_suffix(eng->src, (uint64_t)end + 1u, eng->src_arena_cap, true);
    return n != 0u ? wf_pp_intern_raw(eng, eng->src + end + 1u, n) : 0u;
}

// The name of the operator whose `operator` is at j; *io_j is then the place behind it. A conversion's type is not part of it.
static uint32_t cxx_operator_name(CxxIndexer* x, uint32_t* io_j)
{
    uint32_t j = *io_j + 1u;
    const uint8_t k = x->line[j];
    uint32_t name = BUSTER_CXX_NAME_CONVERSION;
    if (k == CXX_TOK_STRING)
    {
        uint32_t suffix = cxx_string_suffix(x, x->at[j]);
        j += 1u;
        if (suffix == 0u && x->line[j] == CXX_TOK_NAME)
        {
            suffix = cxx_identifier(x, j);
            j += 1u;
        }
        name = BUSTER_CXX_NAME_LITERAL | suffix;
    }
    else if (k == CXX_TOK_LPAREN || k == CXX_TOK_LBRACKET || k == CXX_TOK_NEW || k == CXX_TOK_DELETE || k == CXX_TOK_CO_AWAIT ||
             k == CXX_TOK_SPACESHIP || k == CXX_TOK_ARROW_STAR || k == CXX_TOK_COMMA || k == CXX_TOK_ARROW || k == CXX_TOK_COMPL ||
             (k >= CXX_TOK_ASSIGN && k <= CXX_TOK_INC))
    {
        const bool array = (k == CXX_TOK_NEW || k == CXX_TOK_DELETE) && x->line[j + 1u] == CXX_TOK_LBRACKET;
        name = BUSTER_CXX_NAME_OPERATOR | (array ? BUSTER_CXX_NAME_ARRAY : 0u) | k;
        j += array ? 3u : (k == CXX_TOK_LPAREN || k == CXX_TOK_LBRACKET ? 2u : 1u);
    }
    else
    {
        // A type, to the parameters' parenthesis.
        while (j < x->count && x->line[j] != CXX_TOK_LPAREN && x->line[j] != CXX_TOK_SEMI)
        {
            const bool type_in_parentheses = (x->line[j] == CXX_TOK_DECLTYPE || x->line[j] == CXX_TOK_TRANSFORM || x->line[j] == CXX_TOK_TYPEOF || x->line[j] == CXX_TOK_ATOMIC) && x->line[j + 1u] == CXX_TOK_LPAREN;
            j += type_in_parentheses ? 3u : 1u;
        }
    }
    *io_j = j;
    return name;
}

// ---------------------------------------------------------------------------
// Angle brackets
// ---------------------------------------------------------------------------

// Whether the parameter whose name is at i, in a header, is seen at j: not in its own default argument, which ends at the
// next `,` or `>` of its header.
static bool cxx_parameter_seen(const CxxIndexer* x, uint32_t i, uint32_t j)
{
    bool seen = x->line[i + 1u] != CXX_TOK_ASSIGN;
    uint32_t depth = 0u;
    for (uint32_t p = i + 1u; p < j && !seen; p += 1u)
    {
        const uint8_t k = x->line[p];
        const uint32_t closes = k == CXX_TOK_GT ? 1u : (k == CXX_TOK_SHR ? 2u : 0u);
        seen = (k == CXX_TOK_COMMA && depth == 0u) || closes > depth;
        depth = depth + (k == CXX_TOK_LT ? 1u : 0u) - (closes < depth ? closes : depth * (closes != 0u ? 1u : 0u));
    }
    return seen;
}

// Whether the current declaration's own headers, up to j, declare the identifier; *out_template: as a template.
BUSTER_WF_COLD
static bool cxx_header_declares(const CxxIndexer* x, uint32_t j, uint32_t name, bool* out_template)
{
    bool found = false;
    *out_template = false;
    const uint32_t end = j < x->headers_end ? j : x->headers_end;
    for (uint32_t i = x->headers; i < end && i + 1u < x->count; i += 1u)
    {
        const uint8_t next = x->line[i + 1u];
        const bool declares = next == CXX_TOK_COMMA || next == CXX_TOK_GT || next == CXX_TOK_ASSIGN || next == CXX_TOK_SHR || next == CXX_TOK_LT;
        if (x->line[i] == CXX_TOK_NAME && cxx_identifier(x, i) == name && declares && i != x->headers && cxx_parameter_seen(x, i, j))
        {
            const uint8_t before = x->line[i - 1u];
            const uint8_t key = before == CXX_TOK_ELLIPSIS ? x->line[i - 2u] : before;
            const uint8_t behind_list = before == CXX_TOK_ELLIPSIS ? x->line[i - 3u] : x->line[i - 2u];
            const bool type = key == CXX_TOK_CLASS || key == CXX_TOK_TYPENAME;
            found = found || (next != CXX_TOK_LT && before != CXX_TOK_ASSIGN && before != CXX_TOK_SCOPE);
            *out_template = *out_template || (type && next != CXX_TOK_LT && (behind_list == CXX_TOK_GT || behind_list == CXX_TOK_SHR));
        }
    }
    return found;
}

static uint32_t cxx_visible_scope(const CxxIndexer* x, uint32_t name);
static uint32_t cxx_visible_row(const CxxIndexer* x, uint32_t scope, uint32_t name, bool outwards);
static CxxFound cxx_find_member(CxxIndexer* x, uint32_t row, uint32_t end, uint32_t name, bool wants_template, uint32_t* out_place);

// cxx_opens_list for a name behind `::`. A namespace's template is known by its name. A class's is looked for in the
// class, and taken to be there when the class isn't at hand. Behind a template's parameter, or a list that names one, `<`
// compares, since a list there takes the word `template` ([temp.names]/3).
BUSTER_WF_COLD
static bool cxx_opens_qualified_list(CxxIndexer* x, uint32_t j)
{
    const uint32_t name = cxx_identifier(x, j - 1u);
    // The name of what stands in front of `::`, in front of its own list.
    uint32_t p = j - 3u;
    bool dependent = false;
    bool is_template = false;
    if (x->line[p] == CXX_TOK_GT || x->line[p] == CXX_TOK_SHR)
    {
        uint32_t depth = x->line[p] == CXX_TOK_SHR ? 2u : 1u;
        while (depth != 0u && p != 0u)
        {
            p -= 1u;
            const uint8_t k = x->line[p];
            depth += k == CXX_TOK_GT ? 1u : (k == CXX_TOK_SHR ? 2u : 0u);
            depth -= k == CXX_TOK_LT ? 1u : 0u;
            dependent = dependent || (k == CXX_TOK_NAME && x->headers != UINT32_MAX && cxx_header_declares(x, j, cxx_identifier(x, p), &is_template));
        }
        p -= p != 0u ? 1u : 0u;
    }
    bool opens = (x->name_bits[name] & BUSTER_CXX_NAME_TEMPLATE) != 0u;
    if (x->line[p] == CXX_TOK_NAME)
    {
        const uint32_t owner = cxx_identifier(x, p);
        const bool qualified = p != 0u && x->line[p - 1u] == CXX_TOK_SCOPE;
        const bool space = p == j - 3u && (cxx_visible_scope(x, owner) != UINT32_MAX || qualified);
        dependent = dependent || (!qualified && x->headers != UINT32_MAX && cxx_header_declares(x, j, owner, &is_template));
        if (dependent)
        {
            opens = false;
        }
        else if (!space || !opens)
        {
            uint32_t place = 0u;
            opens = cxx_find_member(x, x->name_rows[owner], UINT32_MAX, name, true, &place) != CXX_FOUND_NOT;
        }
    }
    return opens;
}

// Whether the `<` at j, inside another list or an expression, opens a list: behind a template's name, `template`, a cast or
// a lambda's brackets.
static bool cxx_opens_list(CxxIndexer* x, uint32_t j)
{
    const uint8_t before = x->line[j - 1u];
    bool opens = false;
    if (before == CXX_TOK_NAME && j >= 3u && x->line[j - 2u] == CXX_TOK_SCOPE)
    {
        opens = cxx_opens_qualified_list(x, j);
    }
    else if (before == CXX_TOK_NAME)
    {
        const uint32_t name = cxx_identifier(x, j - 1u);
        const uint8_t bits = x->name_bits[name];
        opens = (bits & BUSTER_CXX_NAME_TEMPLATE) != 0u || (j >= 2u && x->line[j - 2u] == CXX_TOK_TEMPLATE);
        if (x->headers != UINT32_MAX && (!opens || (bits & BUSTER_CXX_NAME_PARAMETER) != 0u))
        {
            bool is_template = false;
            const bool declared = cxx_header_declares(x, j, name, &is_template);
            opens = declared ? is_template : opens;
        }
    }
    else
    {
        opens = before == CXX_TOK_TEMPLATE || before == CXX_TOK_STATIC_CAST || before == CXX_TOK_DYNAMIC_CAST || before == CXX_TOK_CONST_CAST || before == CXX_TOK_REINTERPRET_CAST;
        if (before == CXX_TOK_RBRACKET && j >= 3u)
        {
            // [...] is a lambda's where no operand stands in front of it.
            const uint8_t front = x->line[j - 3u];
            opens = front != CXX_TOK_NAME && front != CXX_TOK_RPAREN && front != CXX_TOK_RBRACKET && front != CXX_TOK_GT;
        }
    }
    return opens;
}

static void cxx_declare_in_list(CxxIndexer* x, uint32_t j, uint32_t end);

// The place behind the `>` that closes the list whose `<` is at j, or the outline's end when nothing closes it. `>>` closes
// two.
BUSTER_WF_WARM_FE
static uint32_t cxx_close_list(CxxIndexer* x, uint32_t j)
{
    uint32_t depth = 1u;
    uint32_t p = j + 1u;
    while (depth != 0u && p < x->count)
    {
        const __m512i k = _mm512_loadu_si512((const void*)(x->line + p));
        uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(CXX_TOK_LT)) | (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(CXX_TOK_GT)) |
                     (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(CXX_TOK_SHR)) | (uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(CXX_TOK_SEMI));
        uint32_t next = p + 64u;
        for (; m != 0u && depth != 0u; m &= m - 1u)
        {
            const uint32_t i = p + (uint32_t)_tzcnt_u64(m);
            const uint8_t kind = x->line[i];
            if (kind == CXX_TOK_LT)
            {
                depth += cxx_opens_list(x, i) ? 1u : 0u;
            }
            else if (kind == CXX_TOK_SEMI)
            {
                depth = 0u;
                next = x->count;
            }
            else
            {
                depth -= kind == CXX_TOK_SHR && depth > 1u ? 2u : 1u;
                next = depth == 0u ? i + 1u : next;
            }
        }
        p = next;
    }
    return p < x->count ? p : x->count;
}

// The same for a list of arguments, which may declare a class: `X<struct Tag>`. A lambda's list has parameters.
static uint32_t cxx_skip_list(CxxIndexer* x, uint32_t j)
{
    const uint32_t end = cxx_close_list(x, j);
    if (x->line[j - 1u] != CXX_TOK_RBRACKET)
    {
        cxx_declare_in_list(x, j + 1u, end);
    }
    return end;
}

// The place behind an expression without parentheses around it, from j on: at the `,` or `;` that ends it.
static uint32_t cxx_skip_expression(CxxIndexer* x, uint32_t j)
{
    bool more = true;
    while (more && j < x->count)
    {
        const uint8_t k = x->line[j];
        if (k == CXX_TOK_COMMA || k == CXX_TOK_SEMI)
        {
            more = false;
        }
        else if (k == CXX_TOK_LT && cxx_opens_list(x, j))
        {
            j = cxx_skip_list(x, j);
        }
        else
        {
            j += 1u;
        }
    }
    return j < x->count ? j : x->count;
}

// The place behind the tokens of a type from j on, where every `<` opens a list: at the first of `;`, `,`, `=`, a brace,
// `requires`, `try` or the end.
static uint32_t cxx_skip_type(CxxIndexer* x, uint32_t j)
{
    bool more = true;
    while (more && j < x->count)
    {
        const uint8_t k = x->line[j];
        more = k != CXX_TOK_SEMI && k != CXX_TOK_COMMA && k != CXX_TOK_ASSIGN && k != CXX_TOK_LBRACE && k != CXX_TOK_REQUIRES && k != CXX_TOK_TRY;
        j = !more ? j : (k == CXX_TOK_LT ? cxx_skip_list(x, j) : j + 1u);
    }
    return j;
}

// ---------------------------------------------------------------------------
// Scopes and qualified names
// ---------------------------------------------------------------------------

// The namespace or alias of the name in the scope itself, or UINT32_MAX.
static uint32_t cxx_scope_child(const CxxUnit* unit, uint32_t scope, uint32_t name)
{
    const __m512i v_key = _mm512_set1_epi64((long long)(((uint64_t)name << 32) | scope));
    uint32_t result = UINT32_MAX;
    for (uint32_t i = 0u; i < unit->scope_count && result == UINT32_MAX; i += 4u)
    {
        const uint32_t hits = (uint32_t)_mm512_mask_cmpeq_epi64_mask(0x55u, _mm512_loadu_si512((const void*)(unit->scopes + i)), v_key);
        const uint32_t at = i + (uint32_t)_tzcnt_u32(hits | 0x100u) / 2u;
        result = hits != 0u && at < unit->scope_count && at != 0u ? unit->scopes[at].target : UINT32_MAX;
    }
    return result;
}

// The same, looking on in the scope's inline and unnamed namespaces and in those that a using-directive names.
static uint32_t cxx_scope_within(const CxxUnit* unit, uint32_t scope, uint32_t name, uint32_t depth)
{
    uint32_t result = cxx_scope_child(unit, scope, name);
    for (uint32_t e = unit->scopes[scope].uses; e != 0u && result == UINT32_MAX && depth < 4u; e = unit->uses[e].next)
    {
        result = cxx_scope_within(unit, unit->uses[e].scope, name, depth + 1u);
    }
    return result;
}

// The namespace that a name in front of `::` finds from the current scope outwards, or UINT32_MAX.
static uint32_t cxx_visible_scope(const CxxIndexer* x, uint32_t name)
{
    uint32_t scope = x->scope;
    uint32_t result = cxx_scope_within(x->unit, scope, name, 0u);
    while (result == UINT32_MAX && scope != 0u)
    {
        scope = x->unit->scopes[scope].parent;
        result = cxx_scope_within(x->unit, scope, name, 0u);
    }
    return result;
}

// Whether a name that is declared in `wanted` is seen in `scope`: there, or through its inline namespaces and directives.
static bool cxx_scope_shows(const CxxUnit* unit, uint32_t scope, uint32_t wanted, uint32_t depth)
{
    bool shows = scope == wanted;
    for (uint32_t e = unit->scopes[scope].uses; e != 0u && !shows && depth < 4u; e = unit->uses[e].next)
    {
        shows = cxx_scope_shows(unit, unit->uses[e].scope, wanted, depth + 1u);
    }
    return shows;
}

// The newest row of the name that is seen from `scope`, and with `outwards` from the scopes around it. Rows of members, which
// have their class's name, and of deduction guides, which no lookup finds, are passed over. 0 when there is none.
static uint32_t cxx_visible_row(const CxxIndexer* x, uint32_t scope, uint32_t name, bool outwards)
{
    const CxxUnit* const unit = x->unit;
    uint32_t newest = name < x->name_count ? x->name_rows[name] : 0u;
    while (newest >= x->row_end)
    {
        newest = unit->decls[newest].next;
    }
    uint32_t result = 0u;
    bool more = newest != 0u;
    while (more)
    {
        for (uint32_t row = newest; row != 0u && result == 0u; row = unit->decls[row].next)
        {
            const CxxDecl* const d = &unit->decls[row];
            result = (d->flags & BUSTER_CXX_DECL_MEMBER) == 0u && d->kind != CXX_DECL_GUIDE && cxx_scope_shows(unit, scope, d->scope, 0u) ? row : 0u;
        }
        more = result == 0u && outwards && scope != 0u;
        scope = more ? unit->scopes[scope].parent : scope;
    }
    return result;
}

BUSTER_WF_COLD
static void cxx_use_scope(CxxUnit* unit, uint32_t scope, uint32_t used)
{
    uint32_t e = unit->scopes[scope].uses;
    while (e != 0u && unit->uses[e].scope != used)
    {
        e = unit->uses[e].next;
    }
    if (e == 0u)
    {
        unit->uses[unit->use_count] = (CxxUse){ .scope = used, .next = unit->scopes[scope].uses };
        unit->scopes[scope].uses = unit->use_count;
        unit->use_count += 1u;
    }
}

typedef struct CxxQualified CxxQualified;
struct CxxQualified
{
    uint32_t end;        // the outline's place behind it
    uint32_t first;      // of its first part, behind a leading `::`
    uint32_t last;       // and of its last part
    uint32_t name;       // the last part's name
    uint32_t parts;
    bool global;         // it starts with `::`
    bool arguments;      // its last part has template arguments
    bool constructor;    // its last two parts are one name
    bool member_pointer; // it ends in `::*`
};

// Reads the name at j when it has several parts, a list or an operator.
BUSTER_WF_WARM_FE
static CxxQualified cxx_read_long_name(CxxIndexer* x, uint32_t j)
{
    CxxQualified q = { .global = x->line[j] == CXX_TOK_SCOPE };
    j += q.global ? 1u : 0u;
    q.first = j;
    uint32_t before = 0u;
    bool more = true;
    while (more)
    {
        j += x->line[j] == CXX_TOK_TEMPLATE ? 1u : 0u;
        const uint8_t k = x->line[j];
        before = q.name;
        q.last = j;
        q.arguments = false;
        q.parts += 1u;
        if (k == CXX_TOK_NAME)
        {
            q.name = cxx_identifier(x, j);
            j += 1u;
        }
        else if (k == CXX_TOK_OPERATOR)
        {
            q.name = cxx_operator_name(x, &j);
        }
        else if (k == CXX_TOK_COMPL && x->line[j + 1u] == CXX_TOK_NAME)
        {
            q.name = BUSTER_CXX_NAME_DESTRUCTOR | cxx_identifier(x, j + 1u);
            j += 2u;
        }
        else if (k == CXX_TOK_DECLTYPE && x->line[j + 1u] == CXX_TOK_LPAREN)
        {
            q.name = 0u;
            j += 3u;
        }
        else
        {
            q.parts = 0u; // no name here
        }
        if (q.parts != 0u && x->line[j] == CXX_TOK_LT)
        {
            q.arguments = true;
            j = cxx_skip_list(x, j);
        }
        more = q.parts != 0u && x->line[j] == CXX_TOK_SCOPE;
        if (more)
        {
            q.member_pointer = x->line[j + 1u] == CXX_TOK_STAR;
            more = !q.member_pointer;
            j += more ? 1u : 2u;
        }
    }
    q.constructor = q.parts > 1u && before == q.name && q.name != 0u;
    q.end = j;
    return q;
}

// Reads the name at j, where every `<` behind an identifier opens a list.
static inline CxxQualified cxx_read_name(CxxIndexer* x, uint32_t j)
{
    const uint8_t behind = x->line[j + 1u];
    CxxQualified q;
    if (x->line[j] == CXX_TOK_NAME && behind != CXX_TOK_SCOPE && behind != CXX_TOK_LT)
    {
        q = (CxxQualified){ .end = j + 1u, .first = j, .last = j, .name = cxx_identifier(x, j), .parts = 1u };
    }
    else
    {
        q = cxx_read_long_name(x, j);
    }
    return q;
}

static uint32_t cxx_resolve(CxxIndexer* x, const CxxQualified* q, uint32_t* out_owner);

// The outline's place of the tape's token.
static uint32_t cxx_outline_place(const CxxIndexer* x, uint32_t token)
{
    uint32_t low = 0u;
    uint32_t high = x->count;
    while (low < high)
    {
        const uint32_t middle = (low + high) / 2u;
        low = x->at[middle] < token ? middle + 1u : low;
        high = x->at[middle] < token ? high : middle;
    }
    return low;
}

// The row of what the using-declaration of `row` names, or 0; any other row itself. Another using-declaration is followed
// in its turn.
BUSTER_WF_COLD
static uint32_t cxx_follow_using_row(CxxIndexer* x, uint32_t row)
{
    const CxxDecl* const decls = x->unit->decls;
    const uint32_t scope = x->scope;
    const uint32_t row_end = x->row_end;
    const uint32_t before = x->steps;
    while (row != 0u && decls[row].kind == CXX_DECL_USING && x->steps < BUSTER_CXX_MAX_STEPS)
    {
        x->steps += 1u;
        x->row_end = row;
        const uint32_t name = decls[row].name;
        uint32_t j = cxx_outline_place(x, decls[row].token);
        x->scope = decls[row].scope;
        row = 0u;
        bool more = x->line[j] == CXX_TOK_USING;
        while (more)
        {
            j += x->line[j + 1u] == CXX_TOK_TYPENAME || x->line[j + 1u] == CXX_TOK_ENUM ? 2u : 1u;
            const CxxQualified q = cxx_read_name(x, j);
            if (q.parts != 0u && q.name == name)
            {
                uint32_t owner = 0u;
                const uint32_t from = cxx_resolve(x, &q, &owner);
                row = owner == 0u ? cxx_visible_row(x, from, name, false) : 0u;
            }
            j = q.end;
            more = row == 0u && q.parts != 0u && x->line[j] == CXX_TOK_COMMA;
        }
    }
    x->steps = before != 0u ? x->steps : 0u;
    x->row_end = row_end;
    x->scope = scope;
    return decls[row].kind == CXX_DECL_USING ? 0u : row;
}

static inline uint32_t cxx_follow_using(CxxIndexer* x, uint32_t row)
{
    return x->unit->decls[row].kind == CXX_DECL_USING ? cxx_follow_using_row(x, row) : row;
}

// The class that the typedef or alias of `row` names, or 0: its outermost class, if it is a member. *io_scope becomes the
// class's scope.
BUSTER_WF_COLD
static uint32_t cxx_follow_alias(CxxIndexer* x, uint32_t row, uint32_t* io_scope)
{
    const CxxDecl* const decls = x->unit->decls;
    const uint32_t scope = x->scope;
    const uint32_t headers = x->headers;
    const uint32_t row_end = x->row_end;
    const uint32_t before = x->steps;
    x->headers = UINT32_MAX;
    uint32_t name = 0u;
    while (row != 0u && decls[row].kind == CXX_DECL_TYPE && x->steps < BUSTER_CXX_MAX_STEPS)
    {
        x->steps += 1u;
        x->row_end = row;
        uint32_t low = cxx_outline_place(x, decls[row].token);
        while (x->line[low] != CXX_TOK_USING && x->line[low] != CXX_TOK_TYPEDEF && low < x->count)
        {
            low += 1u; // a header
        }
        low += x->line[low] == CXX_TOK_USING ? 3u : 1u;
        while (cxx_specifiers[x->line[low]] == CXX_SPEC_PLAIN || cxx_specifiers[x->line[low]] == CXX_SPEC_TYPENAME)
        {
            low += 1u;
        }
        x->scope = decls[row].scope;
        const CxxQualified q = x->line[low] == CXX_TOK_NAME || x->line[low] == CXX_TOK_SCOPE ? cxx_read_name(x, low) : (CxxQualified){ 0 };
        row = 0u;
        if (q.parts != 0u)
        {
            uint32_t owner = 0u;
            const uint32_t from = cxx_resolve(x, &q, &owner);
            name = owner != 0u ? owner : q.name;
            row = cxx_visible_row(x, from, name, owner == 0u && q.parts == 1u && !q.global);
            *io_scope = row != 0u ? decls[row].scope : from;
        }
    }
    x->steps = before != 0u ? x->steps : 0u;
    x->row_end = row_end;
    x->scope = scope;
    x->headers = headers;
    return name;
}

// Where a qualified name's last part is declared: the namespace that the parts before it lead to, and in *out_owner the
// class among them that is outermost, or 0.
static uint32_t cxx_resolve(CxxIndexer* x, const CxxQualified* q, uint32_t* out_owner)
{
    uint32_t scope = q->global ? 0u : x->scope;
    uint32_t owner = 0u;
    uint32_t j = q->first;
    while (j < q->last && owner == 0u)
    {
        j += x->line[j] == CXX_TOK_TEMPLATE ? 1u : 0u;
        const uint32_t name = x->line[j] == CXX_TOK_NAME ? cxx_identifier(x, j) : BUSTER_CXX_NAME_NONE;
        const bool unqualified = j == q->first && !q->global;
        const bool plain = name != BUSTER_CXX_NAME_NONE && x->line[j + 1u] == CXX_TOK_SCOPE;
        const uint32_t space = !plain ? UINT32_MAX : (unqualified ? cxx_visible_scope(x, name) : cxx_scope_within(x->unit, scope, name, 0u));
        if (space != UINT32_MAX)
        {
            scope = space;
            j += 2u;
        }
        else
        {
            owner = name;
            const uint32_t row = cxx_follow_using(x, cxx_visible_row(x, scope, name, unqualified));
            scope = row != 0u ? x->unit->decls[row].scope : scope;
            if (row != 0u && x->unit->decls[row].kind == CXX_DECL_TYPE)
            {
                const uint32_t class = cxx_follow_alias(x, row, &scope);
                owner = class != 0u ? class : owner;
            }
        }
    }
    *out_owner = owner;
    return scope;
}

// ---------------------------------------------------------------------------
// Rows
// ---------------------------------------------------------------------------

static void cxx_add_row(CxxIndexer* x, uint8_t kind, uint32_t scope, uint32_t name, uint32_t token, uint8_t flags)
{
    CxxUnit* const unit = x->unit;
    const uint32_t row = unit->decl_count;
    if (BUSTER_UNLIKELY((uint8_t*)(unit->decls + row + 2u) > unit->spans[BUSTER_CXX_SPANS - 1u].end))
    {
        wf_fail_cold(x->eng, "out of memory for the unit's declarations");
    }
    else
    {
        const bool identifier = name < x->name_count;
        unit->decls[row] = (CxxDecl){ .name = name, .token = token, .next = identifier ? x->name_rows[name] : 0u, .scope = (uint16_t)scope, .kind = kind, .flags = flags };
        unit->decl_count = row + 1u;
        if (identifier)
        {
            x->name_rows[name] = row;
            x->name_bits[name] |= (flags & (BUSTER_CXX_DECL_TEMPLATE | BUSTER_CXX_DECL_MEMBER)) == BUSTER_CXX_DECL_TEMPLATE ? BUSTER_CXX_NAME_TEMPLATE : 0u;
        }
    }
}

// The row of a declared name that may be qualified: a member's has its outermost class's name. A specialization, an
// instance or a definition from outside belongs where its declaration is, which may be in an inline namespace.
static void cxx_add_named(CxxIndexer* x, uint8_t kind, const CxxQualified* q, uint32_t token, uint8_t flags)
{
    uint32_t owner = 0u;
    uint32_t scope = q->parts > 1u || q->global ? cxx_resolve(x, q, &owner) : x->scope;
    const uint8_t special = q->arguments && (flags & BUSTER_CXX_DECL_INSTANCE) == 0u ? BUSTER_CXX_DECL_SPECIAL : 0u;
    if (owner == 0u && ((flags & (BUSTER_CXX_DECL_SPECIAL | BUSTER_CXX_DECL_INSTANCE)) != 0u || special != 0u || q->parts > 1u || q->global))
    {
        const uint32_t row = cxx_visible_row(x, scope, q->name, false);
        scope = row != 0u ? x->unit->decls[row].scope : scope;
    }
    cxx_add_row(x, kind, scope, owner != 0u ? owner : q->name, token, (uint8_t)(flags | special | (owner != 0u ? BUSTER_CXX_DECL_MEMBER : 0u)));
}

// `struct A` where A is only used declares it when no declaration of it is seen.
static void cxx_add_if_new(CxxIndexer* x, uint32_t name, uint32_t token)
{
    if (cxx_visible_row(x, x->scope, name, true) == 0u)
    {
        cxx_add_row(x, CXX_DECL_CLASS, x->scope, name, token, 0u);
    }
}

// The same for the outline's tokens from j to `end`, a type's or its list's.
static void cxx_declare_in_list(CxxIndexer* x, uint32_t j, uint32_t end)
{
    for (; j < end; j += 64u)
    {
        const __m512i k = _mm512_loadu_si512((const void*)(x->line + j));
        const uint32_t left = end - j;
        uint64_t m = (uint64_t)_mm512_cmple_epu8_mask(_mm512_sub_epi8(k, _mm512_set1_epi8(CXX_TOK_CLASS)), _mm512_set1_epi8(CXX_TOK_UNION - CXX_TOK_CLASS));
        m &= left >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << left) - 1u;
        for (; m != 0u; m &= m - 1u)
        {
            const uint32_t i = j + (uint32_t)_tzcnt_u64(m);
            const uint8_t behind = x->line[i + 2u];
            if (x->line[i + 1u] == CXX_TOK_NAME && behind != CXX_TOK_SCOPE && behind != CXX_TOK_LT && behind != CXX_TOK_LBRACE)
            {
                cxx_add_if_new(x, cxx_identifier(x, i + 1u), x->at[i]);
            }
        }
    }
}

// The same for the parameters between the tape's parentheses at p. A parameter of type `auto` makes the function a template.
static void cxx_read_parameters(CxxIndexer* x, uint32_t p)
{
    const uint32_t end = x->data[p];
    for (uint32_t i = p + 1u; i < end; i += 64u)
    {
        const __m512i k = _mm512_loadu_si512((const void*)(x->kinds + i));
        const uint32_t left = end - i;
        const uint64_t inside = left >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << left) - 1u;
        if (((uint64_t)_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(CXX_TOK_AUTO)) & inside) != 0u)
        {
            uint32_t at = p + 1u;
            while (at < end && x->kinds[at] != CXX_TOK_AUTO)
            {
                const uint8_t kind = x->kinds[at];
                at = kind == CXX_TOK_LPAREN || kind == CXX_TOK_LBRACE || kind == CXX_TOK_LBRACKET ? x->data[at] + 1u : at + 1u;
            }
            x->flags |= at < end ? BUSTER_CXX_DECL_TEMPLATE : 0u;
        }
        uint64_t m = (uint64_t)_mm512_cmple_epu8_mask(_mm512_sub_epi8(k, _mm512_set1_epi8(CXX_TOK_CLASS)), _mm512_set1_epi8(CXX_TOK_UNION - CXX_TOK_CLASS)) & inside;
        for (; m != 0u; m &= m - 1u)
        {
            const uint32_t at = i + (uint32_t)_tzcnt_u64(m);
            const uint8_t behind = x->kinds[at + 2u];
            if (x->kinds[at + 1u] == CXX_TOK_NAME && behind != CXX_TOK_SCOPE && behind != CXX_TOK_LT && behind != CXX_TOK_LBRACE)
            {
                cxx_add_if_new(x, x->data[at + 1u], at);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Specifiers
// ---------------------------------------------------------------------------

// Where a class or an enumeration of the declaration starts: at its key, or at its headers.
static inline uint32_t cxx_type_token(const CxxIndexer* x, uint32_t j)
{
    return x->headers != UINT32_MAX || (x->flags & BUSTER_CXX_DECL_INSTANCE) != 0u ? x->begin : x->at[j];
}

// Reads the class or union whose key is at j; returns the place behind it, or the outline's end.
static uint32_t cxx_read_class(CxxIndexer* x, uint32_t j)
{
    const uint32_t token = cxx_type_token(x, j);
    const uint8_t flags = x->flags & (BUSTER_CXX_DECL_TEMPLATE | BUSTER_CXX_DECL_SPECIAL | BUSTER_CXX_DECL_INSTANCE | BUSTER_CXX_DECL_EXTERN);
    uint32_t p = cxx_skip_attributes(x, j + 1u);
    CxxQualified q = { .end = p, .parts = 1u };
    if (x->line[p] == CXX_TOK_NAME || x->line[p] == CXX_TOK_SCOPE)
    {
        q = cxx_read_name(x, p);
    }
    p = cxx_skip_attributes(x, q.end);
    if (x->line[p] == CXX_TOK_NAME && cxx_identifier(x, p) == x->final_name && (x->line[p + 1u] == CXX_TOK_LBRACE || x->line[p + 1u] == CXX_TOK_COLON))
    {
        p += 1u;
    }
    if (x->line[p] == CXX_TOK_COLON)
    {
        bool more = true;
        while (more)
        {
            p = cxx_skip_type(x, p + 1u);
            more = x->line[p] == CXX_TOK_COMMA;
        }
        p = x->line[p] == CXX_TOK_LBRACE ? p : x->count;
    }
    if (q.parts == 0u)
    {
        p = x->count;
    }
    else if (x->line[p] == CXX_TOK_LBRACE)
    {
        cxx_add_named(x, CXX_DECL_CLASS, &q, token, flags | BUSTER_CXX_DECL_DEFINED);
        p += 2u;
    }
    else if (x->line[p] == CXX_TOK_SEMI)
    {
        cxx_add_named(x, CXX_DECL_CLASS, &q, token, flags);
    }
    else if (q.parts == 1u && !q.global && !q.arguments)
    {
        cxx_add_if_new(x, q.name, x->at[j]);
    }
    return p;
}

// The rows of an unscoped enumeration's names, which its scope has too; its braces are the tape's at p.
static void cxx_add_enumerators(CxxIndexer* x, uint32_t p)
{
    const uint32_t end = x->data[p];
    uint32_t i = p + 1u;
    while (i < end)
    {
        if (x->kinds[i] == CXX_TOK_NAME)
        {
            cxx_add_row(x, CXX_DECL_ENUMERATOR, x->scope, x->data[i], i, 0u);
        }
        // To behind the next `,`. A template's list may have some of its own.
        uint32_t lists = 0u;
        while (i < end && (x->kinds[i] != CXX_TOK_COMMA || lists != 0u))
        {
            const uint8_t k = x->kinds[i];
            const bool bracket = k == CXX_TOK_LPAREN || k == CXX_TOK_LBRACE || k == CXX_TOK_LBRACKET;
            const bool list = k == CXX_TOK_LT && x->kinds[i - 1u] == CXX_TOK_NAME && (x->name_bits[x->data[i - 1u]] & BUSTER_CXX_NAME_TEMPLATE) != 0u;
            const uint32_t closed = k == CXX_TOK_GT ? 1u : (k == CXX_TOK_SHR ? 2u : 0u);
            lists = lists + (list ? 1u : 0u) - (closed < lists ? closed : (closed != 0u ? lists : 0u));
            i = bracket ? x->data[i] + 1u : i + 1u;
        }
        i += 1u;
    }
}

static uint32_t cxx_read_enum(CxxIndexer* x, uint32_t j)
{
    const uint32_t token = cxx_type_token(x, j);
    const uint8_t flags = x->flags & (BUSTER_CXX_DECL_TEMPLATE | BUSTER_CXX_DECL_SPECIAL | BUSTER_CXX_DECL_INSTANCE);
    const bool scoped = x->line[j + 1u] == CXX_TOK_CLASS || x->line[j + 1u] == CXX_TOK_STRUCT;
    uint32_t p = cxx_skip_attributes(x, j + (scoped ? 2u : 1u));
    CxxQualified q = { .end = p, .parts = 1u };
    if (x->line[p] == CXX_TOK_NAME || x->line[p] == CXX_TOK_SCOPE)
    {
        q = cxx_read_name(x, p);
    }
    p = q.end;
    const bool based = x->line[p] == CXX_TOK_COLON;
    p = based ? cxx_skip_type(x, p + 1u) : p;
    if (q.parts == 0u)
    {
        p = x->count;
    }
    else if (x->line[p] == CXX_TOK_LBRACE)
    {
        cxx_add_named(x, CXX_DECL_ENUM, &q, token, flags | BUSTER_CXX_DECL_DEFINED);
        if (!scoped && q.parts == 1u)
        {
            cxx_add_enumerators(x, x->at[p]);
        }
        p += 2u;
    }
    else if (x->line[p] == CXX_TOK_SEMI && (scoped || based))
    {
        cxx_add_named(x, CXX_DECL_ENUM, &q, token, flags);
    }
    return p;
}

// Reads the specifiers at j, up to the first declarator, with the rows of the classes and enumerations in them.
static uint32_t cxx_read_specifiers(CxxIndexer* x, uint32_t j)
{
    bool type = false; // there was one, so that the next name is a declarator's
    x->type = UINT32_MAX;
    bool more = true;
    while (more)
    {
        const uint32_t start = j;
        switch (cxx_specifiers[x->line[j]])
        {
            case CXX_SPEC_PLAIN:
            {
                j += 1u;
                break;
            }
            case CXX_SPEC_STATIC:
            {
                x->flags |= BUSTER_CXX_DECL_STATIC;
                j += 1u;
                break;
            }
            case CXX_SPEC_EXTERN:
            {
                x->flags |= BUSTER_CXX_DECL_EXTERN;
                j += 1u;
                break;
            }
            case CXX_SPEC_INLINE:
            {
                x->flags |= BUSTER_CXX_DECL_INLINE;
                j += 1u;
                break;
            }
            case CXX_SPEC_TYPEDEF:
            {
                x->kind = CXX_DECL_TYPE;
                j += 1u;
                break;
            }
            case CXX_SPEC_ATTRIBUTE:
            {
                j = cxx_skip_attributes(x, j);
                break;
            }
            case CXX_SPEC_EXPLICIT:
            {
                j += x->line[j + 1u] == CXX_TOK_LPAREN ? 3u : 1u;
                break;
            }
            case CXX_SPEC_TYPE:
            {
                type = true;
                j += 1u;
                break;
            }
            case CXX_SPEC_TYPE_OF:
            {
                type = true;
                x->type = j;
                j += x->line[j + 1u] == CXX_TOK_LPAREN ? 3u : 1u;
                j = x->line[j] == CXX_TOK_SCOPE ? cxx_read_name(x, j).end : j;
                break;
            }
            case CXX_SPEC_TYPENAME:
            {
                type = true;
                x->type = j + 1u;
                j = cxx_read_name(x, j + 1u).end;
                break;
            }
            case CXX_SPEC_CLASS:
            {
                type = true;
                j = cxx_read_class(x, j);
                break;
            }
            case CXX_SPEC_ENUM:
            {
                type = true;
                j = cxx_read_enum(x, j);
                break;
            }
            case CXX_SPEC_NAME:
            {
                if (!type)
                {
                    // A type, unless it is a function without one: a constructor, a destructor, a conversion or a deduction guide.
                    const CxxQualified q = cxx_read_name(x, j);
                    const bool called = x->line[q.end] == CXX_TOK_LPAREN;
                    const bool guide = called && x->line[q.end + 2u] == CXX_TOK_ARROW && q.parts == 1u;
                    type = q.parts != 0u && !q.member_pointer && q.name < BUSTER_CXX_NAME_OPERATOR && !(called && q.constructor) && !guide;
                    x->type = type ? j : x->type;
                    j = type ? q.end : j;
                }
                break;
            }
            default: break;
        }
        more = j != start && j < x->count;
    }
    return j;
}

// ---------------------------------------------------------------------------
// Declarators
// ---------------------------------------------------------------------------

// What the parentheses around a declarator's name have already made of it.
typedef enum CxxNamed
{
    CXX_NAMED_PLAIN,    // nothing: what follows them belongs to the name
    CXX_NAMED_FUNCTION, // `(f(int))`: it has its parameters
    CXX_NAMED_OTHER,    // `(*p)`, `(a[2])`: a pointer, a reference or an array
} CxxNamed;

typedef struct CxxDeclarator CxxDeclarator;
struct CxxDeclarator
{
    CxxQualified name;
    uint32_t end; // the outline's place behind the name, or behind the parentheses around it
    CxxNamed named;
    bool pointer; // `*` or `&` stands in front
};

// Makes an outline of the tape's tokens between p and `end` behind the current one, and makes it the current one: from
// x->count + 128 on. Returns the old count, or 0 when there is no room.
static uint32_t cxx_push_outline(CxxIndexer* x, uint32_t p, uint32_t end)
{
    const uint32_t old = x->count;
    uint32_t n = old + 128u;
    const bool fits = end - p <= BUSTER_CXX_INNER_OUTLINE && (uint64_t)n + BUSTER_CXX_INNER_OUTLINE + 128u <= x->capacity;
    while (fits && p < end)
    {
        const uint8_t k = x->kinds[p];
        const bool bracket = k >= CXX_TOK_LPAREN && k <= CXX_TOK_RBRACKET && (k & 1u) == 0u;
        x->line[n] = k;
        x->at[n] = p;
        x->value[n] = x->data[p];
        n += 1u;
        p = bracket ? x->data[p] : p + 1u;
    }
    memset(x->line + n, 0, 128u);
    x->count = fits ? n : old;
    return fits ? old : 0u;
}

// Reads a declarator at j up to its name and through the parentheses around it.
static CxxDeclarator cxx_read_declarator(CxxIndexer* x, uint32_t j, uint32_t nesting)
{
    CxxDeclarator d = { 0 };
    bool more = true;
    while (more)
    {
        j = cxx_skip_attributes(x, j);
        const uint8_t k = x->line[j];
        const bool pointer = k == CXX_TOK_STAR || k == CXX_TOK_AND || k == CXX_TOK_LAND;
        if (pointer || k == CXX_TOK_CONST || k == CXX_TOK_VOLATILE || k == CXX_TOK_RESTRICT || k == CXX_TOK_ELLIPSIS)
        {
            d.pointer = d.pointer || pointer;
            j += 1u;
        }
        else if (k == CXX_TOK_NAME || k == CXX_TOK_SCOPE || k == CXX_TOK_OPERATOR || k == CXX_TOK_DECLTYPE)
        {
            const CxxQualified q = cxx_read_name(x, j);
            d.pointer = d.pointer || q.member_pointer;
            d.name = q.member_pointer ? d.name : q;
            j = q.member_pointer ? q.end : cxx_skip_attributes(x, q.end);
            more = q.member_pointer;
        }
        else
        {
            more = false;
        }
    }
    if (d.name.parts == 0u && x->line[j] == CXX_TOK_LPAREN && nesting < 8u)
    {
        const uint32_t p = x->at[j];
        const uint32_t old = cxx_push_outline(x, p + 1u, x->value[j]);
        if (old != 0u)
        {
            const CxxDeclarator inner = cxx_read_declarator(x, old + 128u, nesting + 1u);
            const uint8_t behind = x->line[inner.end];
            d.name = inner.name;
            d.named = inner.named != CXX_NAMED_PLAIN ? inner.named : (behind == CXX_TOK_LPAREN ? CXX_NAMED_FUNCTION : (behind == CXX_TOK_LBRACKET || inner.pointer ? CXX_NAMED_OTHER : CXX_NAMED_PLAIN));
            x->count = old;
        }
        j += 2u;
    }
    d.end = j;
    return d;
}

// The tape's next identifier `name` from p on, or `end`.
static uint32_t cxx_next_name(const CxxIndexer* x, uint32_t p, uint32_t end, uint32_t name)
{
    const __m512i v_name = _mm512_set1_epi32((int)name);
    uint32_t found = end;
    while (p < end && found == end)
    {
        const uint64_t names = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(x->kinds + p)), _mm512_set1_epi8(CXX_TOK_NAME));
        const uint64_t low = (uint64_t)_mm512_cmpeq_epi32_mask(_mm512_loadu_si512((const void*)(x->data + p)), v_name) | ((uint64_t)_mm512_cmpeq_epi32_mask(_mm512_loadu_si512((const void*)(x->data + p + 16u)), v_name) << 16);
        const uint64_t high = (uint64_t)_mm512_cmpeq_epi32_mask(_mm512_loadu_si512((const void*)(x->data + p + 32u)), v_name) | ((uint64_t)_mm512_cmpeq_epi32_mask(_mm512_loadu_si512((const void*)(x->data + p + 48u)), v_name) << 16);
        const uint64_t m = names & (low | (high << 32));
        const uint32_t at = p + (uint32_t)_tzcnt_u64(m);
        found = m != 0u && at < end ? at : end;
        p += 64u;
    }
    return found;
}

// Whether the class whose brace is at `open` declares a member with the name at i: a type (a class or enumeration, an alias
// or a typedef), or with wants_template a template of any kind. The tokens in front of the name, back to the end of the
// declaration before, say what it declares.
static bool cxx_declares_member(const CxxIndexer* x, uint32_t open, uint32_t i, bool wants_template)
{
    const uint8_t behind = x->kinds[i + 1u];
    const bool ends = behind == CXX_TOK_SEMI || behind == CXX_TOK_COMMA;
    bool introduced = false; // by a class's key, `enum` or `using`, with attributes behind it or not
    bool touching = true;
    bool typedefs = false; // in a typedef or a using-declaration, whose names stand in front of a `,` or its `;`
    bool templates = false;
    uint32_t p = i;
    bool more = true;
    while (more)
    {
        p -= 1u;
        const uint8_t k = x->kinds[p];
        const bool closer = k == CXX_TOK_RPAREN || k == CXX_TOK_RBRACKET || k == CXX_TOK_RBRACE;
        // `typedef struct { ... } name;`: a brace that touches the name belongs to its declaration.
        more = k != CXX_TOK_SEMI && k != CXX_TOK_COLON && k != CXX_TOK_LPAREN && k != CXX_TOK_LBRACKET && k != CXX_TOK_LBRACE && (k != CXX_TOK_RBRACE || p + 1u == i);
        introduced = introduced || (touching && ((k >= CXX_TOK_CLASS && k <= CXX_TOK_ENUM) || k == CXX_TOK_USING));
        touching = touching && (k == CXX_TOK_ATTRIBUTE || k == CXX_TOK_ALIGNAS || k == CXX_TOK_RPAREN || k == CXX_TOK_RBRACKET);
        typedefs = typedefs || k == CXX_TOK_TYPEDEF || k == CXX_TOK_USING;
        templates = templates || k == CXX_TOK_TEMPLATE;
        p = more && closer ? x->data[p] : p;
    }
    const bool declared = introduced || ends || behind == CXX_TOK_LPAREN || behind == CXX_TOK_ASSIGN || behind == CXX_TOK_LBRACE;
    bool result = wants_template ? templates && declared : introduced || (typedefs && ends);
    // In the class itself, not in a member's brackets: the next closer whose opener stands in front of the name is the class's.
    const __m512i v_place = _mm512_set1_epi32((int)i);
    bool closed = !result;
    for (uint32_t q = i + 1u; !closed; q += 64u)
    {
        const __m512i k = _mm512_loadu_si512((const void*)(x->kinds + q));
        const __mmask64 bracket = _mm512_cmple_epu8_mask(_mm512_sub_epi8(k, _mm512_set1_epi8(CXX_TOK_LPAREN)), _mm512_set1_epi8(CXX_TOK_RBRACKET - CXX_TOK_LPAREN));
        const uint64_t closers = (uint64_t)_mm512_mask_test_epi8_mask(bracket, k, _mm512_set1_epi8(1));
        const uint64_t low = (uint64_t)_mm512_cmplt_epu32_mask(_mm512_loadu_si512((const void*)(x->data + q)), v_place) | ((uint64_t)_mm512_cmplt_epu32_mask(_mm512_loadu_si512((const void*)(x->data + q + 16u)), v_place) << 16);
        const uint64_t high = (uint64_t)_mm512_cmplt_epu32_mask(_mm512_loadu_si512((const void*)(x->data + q + 32u)), v_place) | ((uint64_t)_mm512_cmplt_epu32_mask(_mm512_loadu_si512((const void*)(x->data + q + 48u)), v_place) << 16);
        const uint64_t m = closers & (low | (high << 32));
        closed = m != 0u;
        result = !closed || x->data[q + (uint32_t)_tzcnt_u64(m)] == open;
    }
    return result;
}

// The brace of the class whose head starts at the tape's token p, or 0 when no body follows.
static uint32_t cxx_class_brace(const CxxIndexer* x, uint32_t p)
{
    while (x->kinds[p] != CXX_TOK_LBRACE && x->kinds[p] != CXX_TOK_SEMI && x->kinds[p] != CXX_TOK_END)
    {
        p = x->kinds[p] == CXX_TOK_LPAREN || x->kinds[p] == CXX_TOK_LBRACKET ? x->data[p] + 1u : p + 1u;
    }
    return x->kinds[p] == CXX_TOK_LBRACE ? p : 0u;
}

// Looks for a member of the name in the class whose head starts at `head` and whose brace is at `open`, and then in its
// bases (cxx_declares_member). *out_place is the member's name.
BUSTER_WF_COLD
static CxxFound cxx_find_in_class(CxxIndexer* x, uint32_t head, uint32_t open, uint32_t name, bool wants_template, uint32_t* out_place)
{
    const uint32_t end = x->data[open];
    const uint32_t before = x->steps;
    x->steps += 1u;
    CxxFound found = CXX_FOUND_NOT;
    for (uint32_t i = cxx_next_name(x, open + 1u, end, name); i < end; i = found == CXX_FOUND_YES ? end : cxx_next_name(x, i + 1u, end, name))
    {
        found = cxx_declares_member(x, open, i, wants_template) ? CXX_FOUND_YES : found;
        *out_place = found == CXX_FOUND_YES ? i : *out_place;
    }
    // A name behind the head's `:` that no `::` follows is a base's.
    bool bases = false;
    for (uint32_t p = head; p < open && found != CXX_FOUND_YES;)
    {
        const uint8_t k = x->kinds[p];
        bases = bases || k == CXX_TOK_COLON;
        if (bases && k == CXX_TOK_NAME && x->kinds[p + 1u] != CXX_TOK_SCOPE)
        {
            const CxxFound inherited = cxx_find_member(x, x->name_rows[x->data[p]], head, name, wants_template, out_place);
            found = inherited == CXX_FOUND_NOT ? found : inherited;
        }
        p = k == CXX_TOK_LPAREN || k == CXX_TOK_LBRACKET ? x->data[p] + 1u : p + 1u;
    }
    x->steps = before != 0u ? x->steps : 0u;
    return found;
}

// The same for the newest class of the rows from `row` on that stands in front of the tape's token `end`, or the one that
// the newest alias among them names.
BUSTER_WF_COLD
static CxxFound cxx_find_member(CxxIndexer* x, uint32_t row, uint32_t end, uint32_t name, bool wants_template, uint32_t* out_place)
{
    const CxxDecl* const decls = x->unit->decls;
    while (row != 0u && decls[row].token >= end)
    {
        row = decls[row].next;
    }
    const bool alias = row != 0u && decls[row].kind == CXX_DECL_TYPE;
    uint32_t scope = 0u;
    row = alias ? x->name_rows[cxx_follow_alias(x, row, &scope)] : row;
    bool found = false;
    while (row != 0u && !found)
    {
        const CxxDecl* const d = &decls[row];
        const bool defined = d->kind == CXX_DECL_CLASS && (d->flags & (BUSTER_CXX_DECL_DEFINED | BUSTER_CXX_DECL_MEMBER | BUSTER_CXX_DECL_SPECIAL)) == BUSTER_CXX_DECL_DEFINED;
        found = defined && d->token < end && (!alias || d->scope == scope);
        row = found ? row : d->next;
    }
    const uint32_t open = row != 0u && x->steps < BUSTER_CXX_MAX_STEPS ? cxx_class_brace(x, decls[row].token) : 0u;
    return open != 0u ? cxx_find_in_class(x, decls[row].token, open, name, wants_template, out_place) : CXX_FOUND_UNKNOWN;
}

// The place behind the tape's list whose `<` is at p, where every `<` opens a list, or p when nothing closes it.
static uint32_t cxx_skip_tape_list(const CxxIndexer* x, uint32_t p)
{
    const uint32_t start = p;
    uint32_t depth = 0u;
    bool more = true;
    while (more)
    {
        const uint8_t k = x->kinds[p];
        const uint32_t closes = k == CXX_TOK_GT ? 1u : (k == CXX_TOK_SHR ? 2u : 0u);
        const bool opener = k == CXX_TOK_LPAREN || k == CXX_TOK_LBRACKET || k == CXX_TOK_LBRACE;
        const bool closer = k == CXX_TOK_RPAREN || k == CXX_TOK_RBRACKET || k == CXX_TOK_RBRACE;
        depth = depth + (k == CXX_TOK_LT ? 1u : 0u) - (closes < depth ? closes : (closes != 0u ? depth : 0u));
        p = opener ? x->data[p] + 1u : p + 1u;
        more = depth != 0u && !closer && k != CXX_TOK_SEMI && k != CXX_TOK_END;
    }
    return depth == 0u ? p : start;
}

// Whether the tape's tokens behind a parenthesis at p start a parameter, not an argument: `T f(U);` against `T x(u);`.
static bool cxx_starts_parameter(CxxIndexer* x, uint32_t p)
{
    const uint8_t k = x->kinds[p];
    const uint8_t word = cxx_specifiers[k];
    bool result = k == CXX_TOK_RPAREN || k == CXX_TOK_ELLIPSIS || (word != CXX_SPEC_END && word != CXX_SPEC_NAME && word != CXX_SPEC_ATTRIBUTE) ||
                  (k == CXX_TOK_LBRACKET && x->kinds[p + 1u] == CXX_TOK_LBRACKET) || k == CXX_TOK_ATTRIBUTE;
    if (word == CXX_SPEC_NAME)
    {
        const bool global = k == CXX_TOK_SCOPE;
        uint32_t scope = global ? 0u : x->scope;
        p += global ? 1u : 0u;
        bool outwards = !global;
        bool is_template = false;
        uint32_t name = x->data[p];
        result = outwards && x->headers != UINT32_MAX && cxx_header_declares(x, x->headers_end, name, &is_template);
        CxxFound member = CXX_FOUND_UNKNOWN; // whether the last name is a type of the class in front of it, once there is one
        uint32_t inside = 0u;                // the place in the tape of the member class that the last name is
        bool more = !result;
        while (more)
        {
            const uint32_t behind = x->kinds[p + 1u] == CXX_TOK_LT ? cxx_skip_tape_list(x, p + 1u) : p + 1u;
            more = x->kinds[behind] == CXX_TOK_SCOPE && x->kinds[behind + 1u] == CXX_TOK_NAME && (scope != UINT32_MAX || inside != 0u);
            if (more)
            {
                const uint32_t next = x->data[behind + 1u];
                const uint32_t space = scope == UINT32_MAX ? UINT32_MAX : (outwards ? cxx_visible_scope(x, name) : cxx_scope_within(x->unit, scope, name, 0u));
                if (space == UINT32_MAX)
                {
                    const uint32_t owner = scope != UINT32_MAX ? cxx_visible_row(x, scope, name, outwards) : 0u;
                    const uint32_t brace = inside != 0u ? cxx_class_brace(x, inside) : 0u;
                    const uint32_t from = inside;
                    inside = 0u;
                    member = brace != 0u ? cxx_find_in_class(x, from, brace, next, false, &inside) : cxx_find_member(x, owner, UINT32_MAX, next, false, &inside);
                    member = owner != 0u && x->unit->decls[owner].kind == CXX_DECL_ENUM ? CXX_FOUND_NOT : member;
                    inside = member == CXX_FOUND_YES ? inside : 0u;
                }
                scope = space;
                outwards = false;
                p = behind + 1u;
                name = next;
            }
        }
        const uint32_t row = result || scope == UINT32_MAX ? 0u : cxx_follow_using(x, cxx_visible_row(x, scope, name, outwards));
        if (row != 0u)
        {
            // `U(1)` makes a value even of a type.
            const uint8_t kind = x->unit->decls[row].kind;
            const uint8_t first = x->kinds[p + 1u] == CXX_TOK_LPAREN ? x->kinds[p + 2u] : (uint8_t)CXX_TOK_END;
            const bool made = first >= CXX_TOK_INT && first <= CXX_TOK_NUMBER;
            result = !made && (kind == CXX_DECL_CLASS || kind == CXX_DECL_ENUM || kind == CXX_DECL_TYPE || kind == CXX_DECL_CONCEPT);
        }
        else if (!result && member != CXX_FOUND_NOT)
        {
            // A member of a class, or a name that only the reader can know: by what follows it.
            const uint8_t behind = x->kinds[p + 1u];
            result = behind == CXX_TOK_NAME || behind == CXX_TOK_STAR || behind == CXX_TOK_AND || behind == CXX_TOK_LAND || behind == CXX_TOK_COMMA || behind == CXX_TOK_RPAREN || behind == CXX_TOK_LT ||
                     behind == CXX_TOK_SCOPE || behind == CXX_TOK_CONST || behind == CXX_TOK_ELLIPSIS;
        }
    }
    return result;
}

// The place behind a constraint without parentheses around it, from j on.
static uint32_t cxx_skip_constraint(CxxIndexer* x, uint32_t j)
{
    bool more = true;
    while (more)
    {
        const uint8_t k = x->line[j];
        if (k == CXX_TOK_LPAREN)
        {
            j += 2u;
        }
        else if (k == CXX_TOK_REQUIRES)
        {
            j += x->line[j + 1u] == CXX_TOK_LPAREN ? 5u : 3u;
        }
        else if (k == CXX_TOK_NAME || k == CXX_TOK_SCOPE)
        {
            j = cxx_read_name(x, j).end;
        }
        else
        {
            j += k == CXX_TOK_TRAIT ? 3u : 1u;
        }
        more = (x->line[j] == CXX_TOK_LAND || x->line[j] == CXX_TOK_LOR) && j < x->count;
        j += more ? 1u : 0u;
    }
    return j < x->count ? j : x->count;
}

// The place behind a function's body at j: `{}`, a constructor's initializers and `{}`, or `try` with either.
static uint32_t cxx_skip_body(CxxIndexer* x, uint32_t j)
{
    const bool guarded = x->line[j] == CXX_TOK_TRY;
    j += guarded ? 1u : 0u;
    bool more = x->line[j] == CXX_TOK_COLON;
    while (more)
    {
        const CxxQualified q = cxx_read_name(x, cxx_skip_attributes(x, j + 1u));
        const bool member = q.parts != 0u && (x->line[q.end] == CXX_TOK_LPAREN || x->line[q.end] == CXX_TOK_LBRACE);
        j = member ? q.end + 2u : x->count;
        j += x->line[j] == CXX_TOK_ELLIPSIS ? 1u : 0u;
        more = x->line[j] == CXX_TOK_COMMA;
    }
    j = x->line[j] == CXX_TOK_LBRACE ? j + 2u : x->count;
    while (guarded && x->line[j] == CXX_TOK_CATCH)
    {
        j += 5u;
    }
    return j;
}

// The place behind a function's qualifiers, its return type behind `->`, and its constraint, from j on.
static uint32_t cxx_skip_qualifiers(CxxIndexer* x, uint32_t j)
{
    bool more = true;
    while (more)
    {
        const uint32_t start = j;
        const uint8_t k = x->line[j];
        if (k == CXX_TOK_CONST || k == CXX_TOK_VOLATILE || k == CXX_TOK_RESTRICT || k == CXX_TOK_AND || k == CXX_TOK_LAND)
        {
            j += 1u;
        }
        else if (k == CXX_TOK_NOEXCEPT || k == CXX_TOK_THROW || k == CXX_TOK_ASM)
        {
            j += x->line[j + 1u] == CXX_TOK_LPAREN ? 3u : 1u;
        }
        else if (k == CXX_TOK_ARROW)
        {
            j = cxx_skip_type(x, j + 1u);
        }
        else if (k == CXX_TOK_REQUIRES)
        {
            j = cxx_skip_constraint(x, j + 1u);
        }
        else if (k == CXX_TOK_LPAREN || (k == CXX_TOK_LBRACKET && !cxx_attribute_pair(x, j)))
        {
            j += 2u; // of the function or the array that it returns a pointer to
        }
        else
        {
            j = cxx_skip_attributes(x, j);
        }
        more = j != start && j < x->count;
    }
    return j;
}

// The place behind what follows a function's parameters: at a `,` or `;`, or, with *out_done, behind its body.
static uint32_t cxx_skip_function(CxxIndexer* x, uint32_t j, bool* out_defined, bool* out_done)
{
    j = cxx_skip_qualifiers(x, j);
    const uint8_t k = x->line[j];
    *out_done = k == CXX_TOK_LBRACE || k == CXX_TOK_COLON || k == CXX_TOK_TRY;
    *out_defined = *out_done || (k == CXX_TOK_ASSIGN && (x->line[j + 1u] == CXX_TOK_DEFAULT || x->line[j + 1u] == CXX_TOK_DELETE));
    if (*out_done)
    {
        j = cxx_skip_body(x, j);
    }
    else if (k == CXX_TOK_ASSIGN)
    {
        j = cxx_skip_expression(x, j + 1u);
    }
    return j;
}

// Whether the declaration's type is a function's by its name alone: a typedef of one, or `__typeof(f)`.
BUSTER_WF_COLD
static bool cxx_has_function_type(CxxIndexer* x)
{
    const uint32_t j = x->type;
    bool result = false;
    if (j != UINT32_MAX && x->line[j] == CXX_TOK_NAME)
    {
        const CxxQualified q = cxx_read_name(x, j);
        uint32_t owner = 0u;
        const uint32_t scope = cxx_resolve(x, &q, &owner);
        const uint32_t row = owner == 0u ? cxx_follow_using(x, cxx_visible_row(x, scope, q.name, q.parts == 1u && !q.global)) : 0u;
        result = row != 0u && x->unit->decls[row].kind == CXX_DECL_TYPE && (x->unit->decls[row].flags & BUSTER_CXX_DECL_INLINE) != 0u;
    }
    else if (j != UINT32_MAX && (x->line[j] == CXX_TOK_TYPEOF || x->line[j] == CXX_TOK_DECLTYPE))
    {
        const uint32_t p = x->at[j + 1u] + 1u;
        const uint32_t row = x->kinds[p] == CXX_TOK_NAME && x->kinds[p + 1u] == CXX_TOK_RPAREN ? cxx_visible_row(x, x->scope, x->data[p], true) : 0u;
        result = row != 0u && x->unit->decls[row].kind == CXX_DECL_FUNCTION;
    }
    return result;
}

// Reads a declarator at j with its initializer or body, and adds its row. Returns the place behind it: at the `,` or `;`
// that ends it, or, with *out_done, behind a function's body. The outline's end when it is none.
static uint32_t cxx_read_init_declarator(CxxIndexer* x, uint32_t j, bool typed, bool* out_done)
{
    const CxxDeclarator d = cxx_read_declarator(x, j, 0u);
    j = d.end;
    *out_done = false;
    if (d.name.parts == 0u)
    {
        j = x->count;
    }
    else
    {
        const bool open = x->line[j] == CXX_TOK_LPAREN;
        uint32_t past = open ? cxx_skip_attributes(x, j + 2u) : j;
        past = open && x->line[past] == CXX_TOK_ASM ? cxx_skip_attributes(x, past + 3u) : past;
        const uint8_t behind = open ? x->line[past] : (uint8_t)CXX_TOK_END;
        const bool unclear = behind == CXX_TOK_SEMI || behind == CXX_TOK_COMMA;
        const bool named = typed && d.name.name < BUSTER_CXX_NAME_OPERATOR;
        const bool direct = open && d.named == CXX_NAMED_PLAIN;
        // A function of another scope is only defined here, unless it is specialized or instantiated.
        const bool outside = d.name.parts > 1u && (x->flags & (BUSTER_CXX_DECL_SPECIAL | BUSTER_CXX_DECL_INSTANCE)) == 0u;
        const bool function = d.named == CXX_NAMED_FUNCTION || (direct && (!named || !unclear || (!outside && cxx_starts_parameter(x, x->at[j] + 1u))));
        const bool guide = !typed && d.name.parts == 1u && d.name.name < BUSTER_CXX_NAME_OPERATOR && behind == CXX_TOK_ARROW;
        bool defined = false;
        bool named_type = false;
        if (function)
        {
            if (open)
            {
                cxx_read_parameters(x, x->at[j]);
            }
            j = cxx_skip_function(x, open ? j + 2u : j, &defined, out_done);
        }
        else
        {
            j = open ? cxx_skip_qualifiers(x, j + 2u) : j; // of the functions that it points to
            bool more = true;
            while (more)
            {
                const uint8_t k = x->line[j];
                const uint32_t start = j;
                j = k == CXX_TOK_ASM ? j + 3u : (k == CXX_TOK_LBRACKET && !cxx_attribute_pair(x, j) ? j + 2u : cxx_skip_attributes(x, j));
                more = j != start && j < x->count;
            }
            const bool assigned = x->line[j] == CXX_TOK_ASSIGN;
            const bool braced = x->line[j] == CXX_TOK_LBRACE;
            j = assigned ? cxx_skip_expression(x, j + 1u) : (braced ? j + 2u : j);
            const bool initialized = assigned || braced || direct;
            named_type = !initialized && !d.pointer && !open && j == d.end && cxx_has_function_type(x);
            defined = !named_type && (initialized || (x->flags & (BUSTER_CXX_DECL_EXTERN | BUSTER_CXX_DECL_SPECIAL)) == 0u);
        }
        const bool function_type = function || named_type;
        const uint8_t kind = x->kind == CXX_DECL_TYPE ? (uint8_t)CXX_DECL_TYPE : (guide ? (uint8_t)CXX_DECL_GUIDE : (function_type ? (uint8_t)CXX_DECL_FUNCTION : (uint8_t)CXX_DECL_VARIABLE));
        const bool counts = defined && kind != CXX_DECL_TYPE && (x->flags & BUSTER_CXX_DECL_INSTANCE) == 0u;
        const uint8_t type_flags = kind == CXX_DECL_TYPE && function_type ? BUSTER_CXX_DECL_INLINE : 0u;
        cxx_add_named(x, kind, &d.name, x->begin, (uint8_t)(x->flags | type_flags | (counts ? BUSTER_CXX_DECL_DEFINED : 0u)));
    }
    return j;
}

// ---------------------------------------------------------------------------
// Declarations
// ---------------------------------------------------------------------------

// Notes the identifiers in the header between the outline's places j and `end` that may be its parameters.
static void cxx_note_parameters(CxxIndexer* x, uint32_t j, uint32_t end)
{
    for (; j < end; j += 64u)
    {
        const __m512i next = _mm512_loadu_si512((const void*)(x->line + j + 1u));
        const uint32_t left = end - j;
        uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(x->line + j)), _mm512_set1_epi8(CXX_TOK_NAME));
        m &= (uint64_t)_mm512_cmpeq_epi8_mask(next, _mm512_set1_epi8(CXX_TOK_COMMA)) | (uint64_t)_mm512_cmpeq_epi8_mask(next, _mm512_set1_epi8(CXX_TOK_GT)) |
             (uint64_t)_mm512_cmpeq_epi8_mask(next, _mm512_set1_epi8(CXX_TOK_ASSIGN)) | (uint64_t)_mm512_cmpeq_epi8_mask(next, _mm512_set1_epi8(CXX_TOK_SHR));
        m &= left >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << left) - 1u;
        for (; m != 0u; m &= m - 1u)
        {
            x->name_bits[cxx_identifier(x, j + (uint32_t)_tzcnt_u64(m))] |= BUSTER_CXX_NAME_PARAMETER;
        }
    }
}

// Reads the headers at j: `template <...>` with a constraint, or the lone `template` of an explicit instantiation.
static uint32_t cxx_read_headers(CxxIndexer* x, uint32_t j)
{
    while (x->line[j] == CXX_TOK_TEMPLATE)
    {
        if (x->line[j + 1u] == CXX_TOK_LT)
        {
            x->headers = x->headers == UINT32_MAX ? j : x->headers;
            x->headers_end = UINT32_MAX;
            const uint32_t end = cxx_close_list(x, j + 1u);
            x->flags |= end == j + 3u ? BUSTER_CXX_DECL_SPECIAL : BUSTER_CXX_DECL_TEMPLATE;
            cxx_note_parameters(x, j + 2u, end);
            x->headers_end = end;
            j = x->line[end] == CXX_TOK_REQUIRES ? cxx_skip_constraint(x, end + 1u) : end;
        }
        else
        {
            x->flags |= BUSTER_CXX_DECL_INSTANCE;
            j += 1u;
        }
    }
    return j;
}

// The scope of the name in `parent`: the one that it has, or a new one.
static uint32_t cxx_enter_scope(CxxUnit* unit, uint32_t parent, uint32_t name, bool shown)
{
    uint32_t scope = cxx_scope_child(unit, parent, name);
    if (scope == UINT32_MAX)
    {
        scope = unit->scope_count;
        unit->scopes[scope] = (CxxScope){ .parent = parent, .name = name, .target = scope };
        unit->scope_count += 1u;
        if (shown)
        {
            cxx_use_scope(unit, parent, scope);
        }
    }
    return scope;
}

// The namespace that a whole qualified name names, or UINT32_MAX.
static uint32_t cxx_named_scope(CxxIndexer* x, const CxxQualified* q)
{
    uint32_t owner = 0u;
    const uint32_t scope = cxx_resolve(x, q, &owner);
    return owner != 0u ? UINT32_MAX : (q->parts == 1u && !q->global ? cxx_visible_scope(x, q->name) : cxx_scope_within(x->unit, scope, q->name, 0u));
}

// Reads the namespace definition or alias at j. A definition may open several, one inside the other: `namespace A::B {`.
static uint32_t cxx_read_namespace(CxxIndexer* x, uint32_t j)
{
    CxxUnit* const unit = x->unit;
    bool shown = x->line[j] == CXX_TOK_INLINE;
    uint32_t p = cxx_skip_attributes(x, j + (shown ? 2u : 1u));
    uint32_t end = UINT32_MAX;
    if (x->line[p] == CXX_TOK_NAME && x->line[p + 1u] == CXX_TOK_ASSIGN)
    {
        const uint32_t name = cxx_identifier(x, p);
        const CxxQualified q = cxx_read_name(x, p + 2u);
        const uint32_t target = q.parts != 0u ? cxx_named_scope(x, &q) : UINT32_MAX;
        if (target != UINT32_MAX && x->line[q.end] == CXX_TOK_SEMI)
        {
            cxx_add_row(x, CXX_DECL_NAMESPACE_ALIAS, x->scope, name, x->begin, 0u);
            unit->scopes[unit->scope_count] = (CxxScope){ .parent = x->scope, .name = name, .target = target };
            unit->scope_count += 1u;
            end = q.end + 1u;
        }
    }
    else if (x->outer_count < (uint32_t)(sizeof(x->outer) / sizeof(x->outer[0])))
    {
        x->outer[x->outer_count] = x->scope;
        x->outer_count += 1u;
        uint32_t token = x->begin;
        bool more = true;
        while (more)
        {
            const bool named = x->line[p] == CXX_TOK_NAME;
            const uint32_t name = named ? cxx_identifier(x, p) : 0u;
            p = cxx_skip_attributes(x, named ? p + 1u : p);
            cxx_add_row(x, CXX_DECL_NAMESPACE, x->scope, name, token, BUSTER_CXX_DECL_DEFINED | (shown ? BUSTER_CXX_DECL_INLINE : 0u));
            x->scope = cxx_enter_scope(unit, x->scope, named ? name : BUSTER_CXX_NAME_NONE, shown || !named);
            more = x->line[p] == CXX_TOK_SCOPE;
            shown = more && x->line[p + 1u] == CXX_TOK_INLINE;
            token = x->at[shown ? p + 1u : p];
            p += more ? (shown ? 2u : 1u) : 0u;
        }
        end = x->line[p] == CXX_TOK_OUTER_LBRACE ? p + 1u : UINT32_MAX;
    }
    return end;
}

static uint32_t cxx_read_using(CxxIndexer* x, uint32_t j)
{
    uint32_t p = cxx_skip_attributes(x, j + 1u);
    uint32_t end = UINT32_MAX;
    if (x->line[p] == CXX_TOK_NAMESPACE)
    {
        const CxxQualified q = cxx_read_name(x, cxx_skip_attributes(x, p + 1u));
        const uint32_t target = q.parts != 0u ? cxx_named_scope(x, &q) : UINT32_MAX;
        if (target != UINT32_MAX)
        {
            cxx_add_row(x, CXX_DECL_DIRECTIVE, x->scope, q.name, x->begin, 0u);
            cxx_use_scope(x->unit, x->scope, target);
            end = cxx_find_semicolon(x, q.end) + 1u;
        }
    }
    else if (x->line[p] == CXX_TOK_NAME && x->line[cxx_skip_attributes(x, p + 1u)] == CXX_TOK_ASSIGN)
    {
        // The type may declare or define a class of its own: `using P = struct S*;`.
        const uint32_t type = cxx_skip_attributes(x, p + 1u) + 1u;
        const uint8_t flags = x->flags;
        const uint32_t semicolon = cxx_find_semicolon(x, type);
        uint8_t function = 0u;
        bool readable = true;
        if ((x->line[type] >= CXX_TOK_CLASS && x->line[type] <= CXX_TOK_CONST) || (x->line[semicolon - 1u] == CXX_TOK_RPAREN && semicolon != 0u))
        {
            // `R(P)` is a function's type and `R (*)(P)` a pointer's.
            const uint32_t behind = cxx_read_specifiers(x, type);
            readable = behind < x->count;
            const uint8_t inside = readable && x->line[behind] == CXX_TOK_LPAREN ? x->kinds[x->at[behind] + 1u] : (uint8_t)CXX_TOK_STAR;
            function = inside != CXX_TOK_STAR && inside != CXX_TOK_AND && inside != CXX_TOK_LAND ? BUSTER_CXX_DECL_INLINE : 0u;
        }
        else
        {
            cxx_declare_in_list(x, type, semicolon);
        }
        x->flags = flags;
        cxx_add_row(x, CXX_DECL_TYPE, x->scope, cxx_identifier(x, p), x->begin, flags | function);
        end = readable ? semicolon + 1u : UINT32_MAX;
    }
    else
    {
        // Names, separated by commas, or an enumeration whose names it brings.
        p += x->line[p] == CXX_TOK_ENUM ? 1u : 0u;
        bool more = true;
        while (more)
        {
            const CxxQualified q = cxx_read_name(x, x->line[p] == CXX_TOK_TYPENAME ? p + 1u : p);
            p = q.end;
            if (q.parts != 0u)
            {
                cxx_add_row(x, CXX_DECL_USING, x->scope, q.name, x->begin, 0u);
            }
            more = q.parts != 0u && x->line[p] == CXX_TOK_COMMA;
            p += more ? 1u : 0u;
        }
        end = x->line[p] == CXX_TOK_SEMI ? p + 1u : UINT32_MAX;
    }
    return end;
}

// `auto &[a, b] = ...;` from the bracket at j: a row without a name for the object and one for each name.
static uint32_t cxx_read_binding(CxxIndexer* x, uint32_t j)
{
    const uint32_t p = x->at[j];
    cxx_add_row(x, CXX_DECL_VARIABLE, x->scope, 0u, x->begin, x->flags | BUSTER_CXX_DECL_DEFINED);
    for (uint32_t i = p + 1u; i < x->data[p]; i += 1u)
    {
        if (x->kinds[i] == CXX_TOK_NAME)
        {
            cxx_add_row(x, CXX_DECL_BINDING, x->scope, x->data[i], i, 0u);
        }
    }
    return cxx_find_semicolon(x, j);
}

// Reads a declaration that starts with specifiers at j. Returns the place behind it, or UINT32_MAX.
static uint32_t cxx_read_simple(CxxIndexer* x, uint32_t j)
{
    const uint32_t start = j;
    j = cxx_read_specifiers(x, j);
    bool done = false;
    const uint32_t bracket = x->line[j] == CXX_TOK_AND || x->line[j] == CXX_TOK_LAND ? j + 1u : j;
    if (x->line[bracket] == CXX_TOK_LBRACKET && !cxx_attribute_pair(x, bracket))
    {
        j = cxx_read_binding(x, bracket);
    }
    else if (x->line[j] != CXX_TOK_SEMI)
    {
        // A name that the specifiers end at, without a type in front, is a constructor's, a conversion's or a guide's.
        bool typed = false;
        for (uint32_t i = start; i < j && !typed; i += 1u)
        {
            const uint8_t word = cxx_specifiers[x->line[i]];
            typed = word == CXX_SPEC_NAME || (word >= CXX_SPEC_TYPE && word <= CXX_SPEC_ENUM);
        }
        bool more = true;
        while (more)
        {
            j = cxx_read_init_declarator(x, j, typed, &done);
            more = !done && x->line[j] == CXX_TOK_COMMA;
            j += more ? 1u : 0u;
        }
    }
    return done && j < x->count + 1u ? j : (x->line[j] == CXX_TOK_SEMI ? j + 1u : UINT32_MAX);
}

// Reads the declaration at j and adds its rows. Returns the place behind it, or UINT32_MAX when this file can't read it.
static uint32_t cxx_read_declaration(CxxIndexer* x, uint32_t j)
{
    x->begin = x->at[j];
    x->flags = 0u;
    x->kind = CXX_DECL_VARIABLE;
    x->headers = UINT32_MAX;
    x->headers_end = UINT32_MAX;
    const uint8_t k = x->line[j];
    const uint8_t next = x->line[j + 1u];
    uint32_t end = UINT32_MAX;
    if (k == CXX_TOK_SEMI || k == CXX_TOK_EXTENSION || k == CXX_TOK_PRAGMA || k == CXX_TOK_EXPORT)
    {
        end = j + 1u;
    }
    else if (k == CXX_TOK_OUTER_RBRACE)
    {
        x->outer_count -= x->outer_count != 0u ? 1u : 0u;
        x->scope = x->outer[x->outer_count];
        end = j + 1u;
    }
    else if (k == CXX_TOK_STATIC_ASSERT)
    {
        end = cxx_find_semicolon(x, j) + 1u;
    }
    else if (k == CXX_TOK_ASM)
    {
        cxx_add_row(x, CXX_DECL_ASM, x->scope, 0u, x->begin, BUSTER_CXX_DECL_DEFINED);
        end = cxx_find_semicolon(x, j) + 1u;
    }
    else if (k == CXX_TOK_NAMESPACE || (k == CXX_TOK_INLINE && next == CXX_TOK_NAMESPACE))
    {
        end = cxx_read_namespace(x, j);
    }
    else if ((k == CXX_TOK_EXTERN && next == CXX_TOK_STRING && x->line[j + 2u] == CXX_TOK_OUTER_LBRACE) || k == CXX_TOK_OUTER_LBRACE)
    {
        // A linkage block, or what is left of a namespace that was refused.
        if (x->outer_count < (uint32_t)(sizeof(x->outer) / sizeof(x->outer[0])))
        {
            x->outer[x->outer_count] = x->scope;
            x->outer_count += 1u;
            end = k == CXX_TOK_OUTER_LBRACE ? j + 1u : j + 3u;
        }
    }
    else
    {
        if (k == CXX_TOK_EXTERN && next == CXX_TOK_STRING)
        {
            x->flags = BUSTER_CXX_DECL_EXTERN;
            j += 2u;
            x->begin = x->at[j];
        }
        else if (k == CXX_TOK_EXTERN && next == CXX_TOK_TEMPLATE)
        {
            x->flags = BUSTER_CXX_DECL_EXTERN;
            j += 1u;
        }
        j = cxx_read_headers(x, j);
        if (x->line[j] == CXX_TOK_USING)
        {
            end = cxx_read_using(x, j);
        }
        else if (x->line[j] == CXX_TOK_CONCEPT && x->line[j + 1u] == CXX_TOK_NAME)
        {
            cxx_add_row(x, CXX_DECL_CONCEPT, x->scope, cxx_identifier(x, j + 1u), x->begin, x->flags);
            end = cxx_find_semicolon(x, j) + 1u;
        }
        else
        {
            end = cxx_read_simple(x, j);
        }
    }
    return end;
}

// ---------------------------------------------------------------------------
// The unit
// ---------------------------------------------------------------------------

// The namespaces and using-directives that the outline's tokens can make: one for each identifier behind `namespace`.
static uint32_t cxx_count_scopes(const CxxIndexer* x)
{
    uint32_t count = 0u;
    for (uint32_t j = 0u; j < x->count; j += 64u)
    {
        uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(x->line + j)), _mm512_set1_epi8(CXX_TOK_NAMESPACE));
        for (; m != 0u; m &= m - 1u)
        {
            count += 1u;
            for (uint32_t i = j + (uint32_t)_tzcnt_u64(m) + 1u; x->line[i] != CXX_TOK_SEMI && x->line[i] != CXX_TOK_OUTER_LBRACE && i < x->count; i += 1u)
            {
                count += 1u;
            }
        }
    }
    return count;
}

// Moves the finished rows, scopes and uses to where the memory that only the pass needed began, and gives the rest back.
static void cxx_keep_index(CxxUnit* unit, const CxxSpan before[BUSTER_CXX_SPANS])
{
    CxxSpan* const span = &unit->spans[BUSTER_CXX_SPANS - 1u];
    uint8_t* const rows = (uint8_t*)unit->decls;
    const uint64_t row_bytes = ((uint64_t)unit->decl_count * sizeof(CxxDecl) + 64u + 63u) & ~UINT64_C(63);
    const uint64_t scope_bytes = ((uint64_t)unit->scope_count * sizeof(CxxScope) + 64u + 63u) & ~UINT64_C(63);
    const uint64_t use_bytes = ((uint64_t)unit->use_count * sizeof(CxxUse) + 64u + 63u) & ~UINT64_C(63);
    memcpy(rows + row_bytes, unit->scopes, (size_t)unit->scope_count * sizeof(CxxScope));
    memcpy(rows + row_bytes + scope_bytes, unit->uses, (size_t)unit->use_count * sizeof(CxxUse));
    const uint64_t bytes = row_bytes + scope_bytes + use_bytes;
    for (uint32_t i = 0u; i < BUSTER_CXX_SPANS; i += 1u)
    {
        unit->spans[i].next = before[i].next;
    }
    span->fresh = rows + bytes > span->fresh ? rows + bytes : span->fresh;
    uint8_t* const to = span->next;
    memmove(to, rows, bytes);
    span->next = to + bytes;
    unit->decls = (CxxDecl*)(void*)to;
    unit->scopes = (CxxScope*)(void*)(to + row_bytes);
    unit->uses = (CxxUse*)(void*)(to + row_bytes + scope_bytes);
}

// Reads the outline from its first declaration to its last.
BUSTER_WF_WARM_FE
static void cxx_read_outline(CxxIndexer* x)
{
    uint32_t j = 0u;
    while (j < x->count && !x->eng->failed)
    {
        const uint32_t end = cxx_read_declaration(x, j);
        j = end == UINT32_MAX ? cxx_refuse(x, j) : end;
    }
}

// Builds the unit's index. False when the unit failed, or has a declaration that this file can't read.
BUSTER_WF_COLD
static bool cxx_index_unit(WfEngine* eng)
{
    static CxxIndexer indexer;
    CxxIndexer* const x = &indexer;
    CxxUnit* const unit = &eng->cxx;
    memset(x, 0, sizeof(*x));
    x->eng = eng;
    x->unit = unit;
    x->kinds = unit->tape.kinds;
    x->data = unit->tape.data;
    x->final_name = wf_pp_intern_raw(eng, (const uint8_t*)"final", 5u);
    x->name_count = eng->ident_count + 256u; // with the suffixes that cxx_string_suffix may add
    x->row_end = UINT32_MAX;
    CxxSpan before[BUSTER_CXX_SPANS];
    memcpy(before, unit->spans, sizeof(before));
    x->name_bits = (uint8_t*)cxx_take(eng, x->name_count);
    x->name_rows = (uint32_t*)cxx_take(eng, (uint64_t)x->name_count * sizeof(uint32_t));
    uint64_t* const keep = (uint64_t*)cxx_take(eng, ((uint64_t)unit->tape.count / 64u + 1u) * sizeof(uint64_t));
    if (!eng->failed)
    {
        x->capacity = cxx_mark_outline(x, keep) + BUSTER_CXX_INNER_OUTLINE * 4u + 512u;
        x->line = (uint8_t*)cxx_take(eng, x->capacity);
        x->at = (uint32_t*)cxx_take(eng, (uint64_t)x->capacity * sizeof(uint32_t));
        x->value = (uint32_t*)cxx_take(eng, (uint64_t)x->capacity * sizeof(uint32_t));
    }
    if (!eng->failed)
    {
        // Templates that clang declares by itself.
        static const char* const own[] = { "__make_integer_seq", "__type_pack_element", "__builtin_common_type", "__builtin_dedup_pack" };
        for (uint32_t i = 0u; i < (uint32_t)(sizeof(own) / sizeof(own[0])); i += 1u)
        {
            const uint32_t name = wf_pp_intern_raw(eng, (const uint8_t*)own[i], (uint32_t)strlen(own[i]));
            x->name_bits[name < x->name_count ? name : 0u] |= BUSTER_CXX_NAME_TEMPLATE;
        }
        cxx_write_outline(x, keep);
        const uint32_t scopes = cxx_count_scopes(x) + 2u;
        unit->scopes = (CxxScope*)cxx_take(eng, (uint64_t)scopes * sizeof(CxxScope));
        unit->uses = (CxxUse*)cxx_take(eng, (uint64_t)scopes * sizeof(CxxUse));
    }
    if (!eng->failed)
    {
        unit->scopes[0] = (CxxScope){ .name = BUSTER_CXX_NAME_NONE };
        unit->scope_count = 1u;
        unit->use_count = 1u;
        unit->decls = (CxxDecl*)(void*)unit->spans[BUSTER_CXX_SPANS - 1u].next; // they grow behind the rest (cxx_keep_index)
        unit->decl_count = 1u;
        cxx_read_outline(x);
        unit->index_refused = x->refused;
        unit->index_refused_at = x->refused_at;
        cxx_keep_index(unit, before);
        cxx_enter_names(eng);
    }
    return !eng->failed && x->refused == 0u;
}
