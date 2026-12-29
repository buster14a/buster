// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Parameters and members, eight at a time. Included by compiler/lower.c.
//
// `(sqlite3 *db, const char *zName, int n)` and `u8 *aData; int nCell; struct Btree *pBt;` are lists of one phrase: a type, stars, a name and a
// separator. Read token by token, each item costs a branch or two that no predictor knows: is its type a name or a keyword, has it a star, does
// the list go on. So the items are told apart by masks over 32 tokens, and each has a lane from there on: its tokens are a range of bits, its
// type comes from a table whatever kind of type it is, and its stars are a count. A lane with anything else in it, such as an array, a function
// or a second declarator, ends the batch, and the caller reads that item in its own way.
//
// wf_items_read is the reader, for wf_parse_fn_params_cold and wf_plain_members_warm.

#define BUSTER_WF_ITEMS 8u

typedef uint32_t WfLanes __attribute__((ext_vector_type(8)));
typedef uint64_t WfWideLanes __attribute__((ext_vector_type(8)));

typedef struct WfItems WfItems;
struct WfItems
{
    WfLanes type;   // the words of the items' types
    WfLanes name;   // wf_param_pack's words: the name, 0 if the item has none, and its type's code
    WfLanes before; // the codes of the types in front of the stars
    uint32_t count; // how many lanes hold an item: those up to the first that isn't plain
    uint32_t next;  // the token behind the last one's separator
};

// The words of the types that one keyword names, by the keyword: the third bytes and behind them the first ones. The keywords' kinds are 64 to 127.
#define BUSTER_WF_ITEM_WORD(kind, word) [(kind) - 64u] = (uint8_t)((word) >> 16), [(kind)] = (uint8_t)(word)
static const uint8_t wf_item_words[128] __attribute__((aligned(64))) = {
    BUSTER_WF_ITEM_WORD(WF_TOK_KW_VOID, BUSTER_WF_TY_VOID),
    BUSTER_WF_ITEM_WORD(WF_TOK_KW_CHAR, 0u),
    BUSTER_WF_ITEM_WORD(WF_TOK_KW_SHORT, 1u),
    BUSTER_WF_ITEM_WORD(WF_TOK_KW_INT, 2u),
    BUSTER_WF_ITEM_WORD(WF_TOK_KW_LONG, 3u),
    BUSTER_WF_ITEM_WORD(WF_TOK_KW_UNSIGNED, 2u),
    BUSTER_WF_ITEM_WORD(WF_TOK_KW_BOOL, BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PUNSIGNED),
    BUSTER_WF_ITEM_WORD(WF_TOK_KW_FLOAT, 2u | BUSTER_WF_TY_FLOAT),
    BUSTER_WF_ITEM_WORD(WF_TOK_KW_DOUBLE, 3u | BUSTER_WF_TY_FLOAT),
};
_Static_assert(((BUSTER_WF_TY_VOID | BUSTER_WF_TY_PUNSIGNED) & 0xff00u) == 0u, "the middle byte of a keyword's type is 0");

static const uint8_t wf_item_places[64] __attribute__((aligned(64))) = {
    0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
};

// yes in the lanes of which, whose bits are all set or all clear, and no in the others.
static inline __attribute__((always_inline)) WfLanes wf_lanes_pick(WfLanes which, WfLanes yes, WfLanes no)
{
    return (which & yes) | (~which & no);
}

// The run of bits of among that starts at each bit of from, which has only first bits of runs.
static inline __attribute__((always_inline)) uint32_t wf_items_run(uint32_t from, uint32_t among)
{
    return among & ~(from + among);
}

static inline __attribute__((always_inline)) uint32_t wf_items_is(__m256i kinds, uint8_t kind)
{
    return (uint32_t)_mm256_cmpeq_epi8_mask(kinds, _mm256_set1_epi8((char)kind));
}

// Whether a kind is one of the count from first on.
static inline __attribute__((always_inline)) uint32_t wf_items_among(__m256i kinds, uint8_t first, uint8_t count)
{
    return (uint32_t)_mm256_cmplt_epu8_mask(_mm256_sub_epi8(kinds, _mm256_set1_epi8((char)first)), _mm256_set1_epi8((char)count));
}

// Reads up to eight plain items at p, each behind the one before it and with sep, or stop for the last, behind it. The tile has 64 readable
// tokens behind its last one, whose kinds are 0.
BUSTER_WF_WARM_FE
static void wf_items_read(const WfEngine* eng, uint32_t p, uint8_t sep, uint8_t stop, WfItems* out)
{
    const uint8_t* const kinds = eng->tile->kind + p;
    const uint32_t* const datas = eng->tile->data + p;
    const __m256i k = _mm256_loadu_si256((const __m256i*)(const void*)kinds);
    const uint32_t names = wf_items_is(k, WF_TOK_IDENT);
    const uint32_t stars = wf_items_is(k, WF_TOK_STAR);
    const uint32_t consts = wf_items_is(k, WF_TOK_KW_CONST);
    const uint32_t restricts = wf_items_is(k, WF_TOK_KW_RESTRICT);
    const uint32_t tags = wf_items_among(k, WF_TOK_KW_STRUCT, 2u);
    const uint32_t unsigneds = wf_items_is(k, WF_TOK_KW_UNSIGNED);
    const uint32_t sizes = wf_items_among(k, WF_TOK_KW_CHAR, BUSTER_WF_LAST_PLAIN_KW);
    const uint32_t words = sizes | unsigneds | wf_items_is(k, WF_TOK_KW_VOID) | wf_items_among(k, WF_TOK_KW_BOOL, 3u);
    const uint32_t stops = wf_items_is(k, stop);
    const uint32_t seps = (wf_items_is(k, sep) | stops) & (stops ^ (stops - 1u));

    // What each token is, if its item is a plain one. An item's type is its first token behind the leading `const`s.
    const uint32_t starts = (seps << 1) | 1u;
    const uint32_t lead = wf_items_run(starts & consts, consts);
    const uint32_t bases = ((starts & ~consts) | (((starts & consts) + consts) & ~consts)) & (names | words | tags);
    const uint32_t typedefs = bases & names;
    const uint32_t tag_names = (bases & tags) << 1;
    const uint32_t sized = ((bases & unsigneds) << 1) & sizes;
    const uint32_t quals = consts | restricts;
    const uint32_t behind = (stars << 1) & quals;
    const uint32_t trail = wf_items_run(behind, quals);
    const uint32_t middle = quals & ~(lead | trail);
    const uint32_t declared = names & (seps >> 1) & ~(typedefs | tag_names);
    const uint32_t known = bases | sized | tag_names | quals | stars | declared | seps;
    // A qualified pointer behind another star, `*const *`, is one of the odd ones.
    const uint32_t odd = ~known | ((behind + quals) & ~quals & stars) | (middle & restricts) | (tag_names & ~names);

    // Each item's tokens as a range of bits: those in front of its separator and behind the one before it.
    const __m512i places = _mm512_maskz_compress_epi8((__mmask64)seps, _mm512_load_si512(wf_item_places));
    const WfLanes ends = (WfLanes)_mm256_cvtepu8_epi32(_mm512_castsi512_si128(places));
    const WfLanes end_bit = (WfLanes)_mm256_sllv_epi32(_mm256_set1_epi32(1), (__m256i)ends);
    const WfLanes below = end_bit - 1u;
    const WfLanes none = { 0u };
    const WfLanes item = below & ~__builtin_shufflevector(none, below + end_bit, 0, 8, 9, 10, 11, 12, 13, 14);
    const WfLanes base_bit = item & bases;
    const WfLanes base_at = __builtin_elementwise_popcount(base_bit - 1u);
    const WfLanes star_count = __builtin_elementwise_popcount(item & stars);
    const WfLanes by_name = (WfLanes)((item & typedefs) != 0u);
    const WfLanes is_const = (WfLanes)((item & (lead | middle)) != 0u);
    const WfLanes is_sized = (WfLanes)((item & sized) != 0u);
    const WfLanes is_named = (WfLanes)((item & declared) != 0u);
    WfLanes bad = (item & odd) | (WfLanes)(base_bit == 0u);

    const __m512i d0 = _mm512_loadu_si512((const void*)datas);
    const __m512i d1 = _mm512_loadu_si512((const void*)(datas + 16u));
    const __m512i at = (__m512i)__builtin_shufflevector(base_at, ends - 1u, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    const __m512i data = _mm512_permutex2var_epi32(d0, at, d1);
    const WfLanes name = (WfLanes)_mm512_extracti64x4_epi64(data, 1) & is_named;
    // The type's name, or 0, which is no identifier's number and has no binding.
    const WfLanes id = (WfLanes)_mm512_castsi512_si256(data) & by_name;
    const WfBind* const binds = eng->binds;
    const uint16_t* const codes = eng->ident_ty_extra;
    const WfWideLanes bind = {
        binds[id[0]], binds[id[1]], binds[id[2]], binds[id[3]], binds[id[4]], binds[id[5]], binds[id[6]], binds[id[7]],
    };
    const WfLanes extra = {
        codes[id[0]], codes[id[1]], codes[id[2]], codes[id[3]], codes[id[4]], codes[id[5]], codes[id[6]], codes[id[7]],
    };
    const WfLanes named_word = __builtin_convertvector(bind >> 8, WfLanes) & BUSTER_WF_TY_MASK;
    const WfWideLanes other_kind = (bind & (BUSTER_WF_TYPEDEF_ALIGNED | 0x8fu)) ^ WF_SYM_TYPEDEF;
    bad |= (WfLanes)__builtin_convertvector(other_kind != 0u, __typeof__(none == none)) & by_name;

    // `unsigned` goes by the keyword behind it. The word's third byte comes from the table's first half.
    const WfLanes word_at = base_at - is_sized;
    const __m512i both = _mm512_castsi256_si512((__m256i)(word_at | (word_at << 16)));
    const __m512i keyword = _mm512_maskz_permutexvar_epi8(UINT64_C(0x55555555), both, _mm512_castsi256_si512(k));
    const __m512i keyword_word = _mm512_permutex2var_epi8(_mm512_load_si512(wf_item_words), _mm512_xor_si512(keyword, _mm512_set1_epi32(0x00400000)),
                                                          _mm512_load_si512(wf_item_words + 64u));
    const WfLanes is_unsigned = (WfLanes)((item & bases & unsigneds) != 0u);
    WfLanes word = wf_lanes_pick(by_name, named_word, (WfLanes)_mm512_castsi512_si256(keyword_word) | (is_unsigned & BUSTER_WF_TY_UNSIGNED));
    if (BUSTER_UNLIKELY(tag_names != 0u))
    {
        const WfLanes by_tag = (WfLanes)((item & tag_names) != 0u);
        const WfLanes tag = (WfLanes)_mm512_castsi512_si256(_mm512_permutex2var_epi32(d0, _mm512_castsi256_si512((__m256i)(base_at + 1u)), d1)) & by_tag;
        const uint32_t* const structs = eng->tag_struct_id;
        const WfLanes number = {
            structs[tag[0]], structs[tag[1]], structs[tag[2]], structs[tag[3]], structs[tag[4]], structs[tag[5]], structs[tag[6]], structs[tag[7]],
        };
        bad |= by_tag & (WfLanes)(number == 0u);
        word = wf_lanes_pick(by_tag, BUSTER_WF_TY_STRUCT | ((number & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT), word);
    }
    const WfLanes base_code = extra & BUSTER_WF_TYPE_CODE_MASK;
    const WfLanes code = base_code | (is_const & BUSTER_WF_TYPE_CONST);

    // A pointer to a scalar or a structure, to void, or to a pointer. The next stars each add a level and change nothing else.
    const WfLanes is_pointer = (WfLanes)(star_count != 0u);
    const WfLanes plain = (WfLanes)((word & ~wf_lanes_pick((WfLanes)((word & BUSTER_WF_TY_STRUCT) != 0u), BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_SID_MASK, 15u)) == 0u);
    const WfLanes is_void = (WfLanes)(word == BUSTER_WF_TY_VOID);
    const WfLanes deeper = (WfLanes)((word & BUSTER_WF_TY_PTR_MASK) != 0u) & (WfLanes)((word & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == 0u);
    const WfLanes one_level = 1u << BUSTER_WF_TY_PTR_SHIFT;
    const WfLanes to_plain = word | one_level | BUSTER_WF_TY_UNSIGNED | 3u | ((word & 3u) << BUSTER_WF_TY_PELEM_SHIFT) | ((word & BUSTER_WF_TY_UNSIGNED) << 21);
    const WfLanes first_level = wf_lanes_pick(plain, to_plain, wf_lanes_pick(is_void, one_level | 3u, word + one_level));
    const WfLanes pointer = first_level + ((star_count - 1u) << BUSTER_WF_TY_PTR_SHIFT);
    const WfLanes levels = ((word & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT) + star_count;
    const WfLanes qualified = code & (BUSTER_WF_TYPE_CONST | (BUSTER_WF_TYPE_CONST << 1));
    // Two stars leave a `const` its place in the code. Any other qualifier here is a typedef's.
    const WfLanes in_place = (WfLanes)((code & ~(BUSTER_WF_TYPE_MARK | BUSTER_WF_TYPE_CONST | (BUSTER_WF_TYPE_CONST << 1))) == 0u) &
                             ((WfLanes)(qualified == 0u) | (WfLanes)(star_count < 3u));
    bad |= is_pointer & ~((plain | is_void | deeper) & in_place & (WfLanes)(levels < 8u));
    bad |= is_const & (WfLanes)((base_code & BUSTER_WF_TYPE_ROW) != 0u);
    const WfLanes own = ((WfLanes)((item & trail & consts) != 0u) & BUSTER_WF_TYPE_CONST) | ((WfLanes)((item & trail & restricts) != 0u) & BUSTER_WF_TYPE_RESTRICT);
    const WfLanes type = wf_lanes_pick(is_pointer, pointer, word);
    const WfLanes type_code = wf_lanes_pick(is_pointer, (code & BUSTER_WF_TYPE_MARK) | (qualified << star_count) | own, code);
    // An array becomes a pointer as a parameter, a function does as well, and void is no object's type.
    bad |= (word & BUSTER_WF_TY_ARRAY) | (WfLanes)((type & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID);

    const uint32_t good = (uint32_t)_mm256_testn_epi32_mask((__m256i)bad, (__m256i)bad) & _bzhi_u32((1u << BUSTER_WF_ITEMS) - 1u, (uint32_t)_mm_popcnt_u32(seps));
    const uint32_t count = _tzcnt_u32(~good);
    out->type = type;
    out->name = name | (type_code << BUSTER_WF_PARAM_CODE_SHIFT);
    out->before = code;
    out->count = count;
    out->next = p + 32u - _lzcnt_u32(_pdep_u32((1u << count) >> 1, seps));
}

// wf_ty_may_hold_half_float for eight types.
static inline __attribute__((always_inline)) WfLanes wf_items_may_hold_half_float(const WfEngine* eng, WfLanes type)
{
    const WfLanes is_struct = (WfLanes)((type & BUSTER_WF_TY_STRUCT) != 0u);
    const WfLanes number = (type & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    return (type & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) | (~is_struct & type & BUSTER_WF_TY_HALF_FLOAT) | (is_struct & (WfLanes)(number - 1u < eng->half_float_structs));
}
