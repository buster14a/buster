// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What a C++ unit's preprocessor knows before its first line (#6135): the dialect's keywords, clang's predefined macros,
// -D and -U, the system directories, and the answers to clang's feature queries; and what C++ adds to #if.
//
// The predefined macros and the command line's are lines of text that the lexer reads in front of the unit, at the speed
// of any run of #defines, so C's tables of them are not seeded.
//
// Layout: the dialect and its words; the command text; the system directories; feature queries; #if.
#pragma once

#include <buster/compiler/c_wavefront_base.h>
#include <buster/compiler/cxx_clang_facts.h>

typedef struct CxxDialectName CxxDialectName;
struct CxxDialectName
{
    const char* name;
    uint8_t dialect;
};

// -std= values, with clang's other names for them.
static const CxxDialectName cxx_dialect_names[] = {
    { "c++11", CXX_DIALECT_11 },
    { "c++0x", CXX_DIALECT_11 },
    { "gnu++11", CXX_DIALECT_GNU11 },
    { "gnu++0x", CXX_DIALECT_GNU11 },
    { "c++14", CXX_DIALECT_14 },
    { "c++1y", CXX_DIALECT_14 },
    { "gnu++14", CXX_DIALECT_GNU14 },
    { "gnu++1y", CXX_DIALECT_GNU14 },
    { "c++17", CXX_DIALECT_17 },
    { "c++1z", CXX_DIALECT_17 },
    { "gnu++17", CXX_DIALECT_GNU17 },
    { "gnu++1z", CXX_DIALECT_GNU17 },
    { "c++20", CXX_DIALECT_20 },
    { "c++2a", CXX_DIALECT_20 },
    { "gnu++20", CXX_DIALECT_GNU20 },
    { "gnu++2a", CXX_DIALECT_GNU20 },
    { "c++23", CXX_DIALECT_23 },
    { "c++2b", CXX_DIALECT_23 },
    { "gnu++23", CXX_DIALECT_GNU23 },
    { "gnu++2b", CXX_DIALECT_GNU23 },
    { "c++26", CXX_DIALECT_26 },
    { "c++2c", CXX_DIALECT_26 },
    { "gnu++26", CXX_DIALECT_GNU26 },
    { "gnu++2c", CXX_DIALECT_GNU26 },
};

// The dialect's bit in the masks of cxx_words.h and cxx_clang_facts.h.
static inline uint32_t cxx_dialect_bit(const WfEngine* eng)
{
    return UINT32_C(1) << eng->cxx.dialect;
}

// Gives the engine its dialect. Before the engine seeds its identifiers.
BUSTER_WF_COLD
static void cxx_set_dialect(WfEngine* eng, uint8_t dialect)
{
    eng->cxx.dialect = dialect;
    cxx_standard_suffixes = dialect >= CXX_DIALECT_14;
    cxx_calendar_suffixes = dialect >= CXX_DIALECT_20;
}

// Interns C++'s words as the first identifiers, word n as number n + 1, and gives each its kind in the dialect.
BUSTER_WF_COLD
static void cxx_seed_words(WfEngine* eng)
{
    const uint32_t bit = cxx_dialect_bit(eng);
    for (uint32_t i = 0u; i < BUSTER_CXX_WORD_COUNT; i += 1u)
    {
        eng->cxx.kind_of_word[i + 1u] = (cxx_words[i].dialects & bit) != 0u ? cxx_words[i].kind : (uint8_t)CXX_TOK_NAME;
    }
    for (uint32_t i = 0u; i < BUSTER_CXX_WORD_COUNT; i += 1u)
    {
        const uint32_t len = (uint32_t)strlen(cxx_words[i].text);
        const uint32_t id = wf_intern_one(eng, (const uint8_t*)cxx_words[i].text, len, NULL);
        if (id != i + 1u)
        {
            wf_fail_cold(eng, "a C++ keyword is not at its identifier number");
        }
        uint8_t kind = WF_TOK_IDENT;
        const uint32_t data = wf_bake_ident(eng, id, &kind);
        wf_caches_install_baked(eng, (const uint8_t*)cxx_words[i].text, len, data, kind);
    }
}

// The queries that clang has in C++ and C's table doesn't, with their letters in cxx_answers. C's own are a, b, e and f.
// Every other letter is answered with 0: there are no modules and no __declspec, and #embed isn't taken.
static const struct
{
    const char* name;
    char letter;
} cxx_queries[] = {
    { "__has_cpp_attribute", 'c' },
    { "__has_warning", 'w' },
    { "__is_identifier", 'i' }, // computed: a name that is no keyword
    { "__has_constexpr_builtin", 'x' },
    { "__is_target_arch", 't' },
    { "__is_target_vendor", 'v' },
    { "__is_target_os", 'o' },
    { "__is_target_environment", 'n' },
    { "__is_target_variant_os", '0' },
    { "__is_target_variant_environment", '0' },
    { "__has_declspec_attribute", '0' },
    { "__has_embed", '0' },
    { "__building_module", '0' },
};
#define BUSTER_CXX_QUERIES ((uint32_t)(sizeof(cxx_queries) / sizeof(cxx_queries[0])))

// Like C's they are defined names, and no macros.
BUSTER_WF_COLD
static void cxx_seed_queries(WfEngine* eng)
{
    for (uint32_t i = 0u; i < BUSTER_CXX_QUERIES; i += 1u)
    {
        const uint8_t* const name = (const uint8_t*)cxx_queries[i].name;
        const uint32_t len = (uint32_t)strlen(cxx_queries[i].name);
        const uint32_t id = wf_pp_intern_raw(eng, name, len);
        const uint32_t hash = len <= 24u ? wf_hash_24_u32(name, len) : wf_hash_long(name, len);
        eng->cxx.first_query = i == 0u ? id : eng->cxx.first_query;
        if (id != eng->cxx.first_query + i)
        {
            wf_fail_cold(eng, "a feature query is not at its identifier number");
        }
        eng->is_defined_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
        eng->defined_bloom[wf_bloom_word(hash)] |= wf_bloom_mask(hash);
        eng->has_defines = true;
    }
}

static inline bool cxx_is_query(const WfEngine* eng, uint32_t id)
{
    return id - eng->cxx.first_query < BUSTER_CXX_QUERIES;
}

// Whether any of C++'s words is a macro, by the engine's bits of the identifiers that are.
static inline bool cxx_word_is_macro(const uint64_t* macro_bits)
{
    const uint32_t last = BUSTER_CXX_WORD_COUNT >> 6;
    uint64_t any = macro_bits[last] & ((UINT64_C(2) << (BUSTER_CXX_WORD_COUNT & 63u)) - 1u);
    for (uint32_t i = 0u; i < last; i += 1u)
    {
        any |= macro_bits[i];
    }
    return any != 0u;
}

// A token's spelling for `#`: wf_pp_spell_tok_cold's, but a raw string's and a number's own ones, which the text stages
// keep in other forms (cxx_source.c).
BUSTER_WF_COLD
static uint32_t cxx_spell_for_string(const WfEngine* eng, const WfPpTok* token, uint8_t* out, uint32_t capacity)
{
    uint32_t n = token->kind == WF_TOK_STR ? cxx_raw_spelling(eng, token->data, out, capacity) : 0u;
    if (n == 0u)
    {
        n = wf_pp_spell_tok_cold(eng, token, out, capacity);
    }
    if (token->kind == WF_TOK_PP_NUMBER || (token->kind == WF_TOK_SPELL && out[0] == '.'))
    {
        cxx_number_restore(out, n);
    }
    return n;
}

// The value of a macro that clang makes up on each use and C's engine doesn't have, as token *out.
BUSTER_WF_COLD
static void cxx_dynamic_macro(WfEngine* eng, uint32_t kind, WfPpTok* out)
{
    const WfIncFrame* const frame = &eng->inc_stack[eng->inc_depth];
    eng->pp_dyn_unit_bound = true; // a header that uses one can't be replayed
    if (kind == BUSTER_CXX_DYNAMIC_INCLUDE_LEVEL)
    {
        out->kind = WF_TOK_INT;
        out->data = eng->inc_depth;
        out->len = 1u;
    }
    else
    {
        char text[4096 + 8];
        uint32_t n = 1u;
        text[0] = '"';
        if (kind == BUSTER_CXX_DYNAMIC_FILE_NAME)
        {
            // __FILE__'s text from its last slash on, with its escapes.
            uint8_t len = 0u;
            const uint32_t quoted = wf_pp_get_quoted_file(eng, eng->inc_depth, &len);
            const uint32_t end = (uint32_t)wf_scan_string(eng->src, quoted, eng->src_arena_cap) - 1u;
            uint32_t from = end;
            while (from > quoted + 1u && eng->src[from - 1u] != '/')
            {
                from -= 1u;
            }
            n += end - from < 4096u ? end - from : 4096u;
            memcpy(text + 1, eng->src + from, n - 1u);
        }
        else
        {
            static const char days[7][4] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
            static const char months[12][4] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
            char path[4096];
            struct stat st;
            const uint32_t len = frame->file_path_len < sizeof(path) - 1u ? frame->file_path_len : (uint32_t)sizeof(path) - 1u;
            memcpy(path, eng->src_arena + frame->file_path_off, len);
            path[len] = '\0';
            struct tm when;
            const bool known = stat(path, &st) == 0 && localtime_r(&st.st_mtime, &when) != NULL;
            const int written = known ? snprintf(text + 1, 64u, "%s %s %2d %02d:%02d:%02d %d", days[(uint32_t)when.tm_wday % 7u], months[(uint32_t)when.tm_mon % 12u], when.tm_mday, when.tm_hour, when.tm_min, when.tm_sec, when.tm_year + 1900) :
                                        snprintf(text + 1, 64u, "%s", "??? ??? ?? ??:??:?? ????");
            n += (uint32_t)written;
        }
        text[n] = '"';
        out->kind = WF_TOK_STR;
        out->data = wf_src_arena_copy_literal_cold(eng, (const uint8_t*)text, n + 1u, 0u);
        out->len = (uint8_t)(n + 1u < 255u ? n + 1u : 255u);
    }
}

// ---------------------------------------------------------------------------
// The command text
// ---------------------------------------------------------------------------

static void cxx_text_put(uint8_t* out, uint32_t* io_used, const char* text, uint32_t n)
{
    if (out != NULL)
    {
        memcpy(out + *io_used, text, n);
    }
    *io_used += n;
}

// The text in front of the unit: clang's predefined macros for the dialect, then -D and -U in the order the command line
// left them. With out NULL only its length is counted.
BUSTER_WF_COLD
static uint32_t cxx_write_command_text(const WfEngine* eng, uint8_t* out)
{
    uint32_t used = 0u;
    cxx_text_put(out, &used, cxx_predefines, (uint32_t)sizeof(cxx_predefines) - 1u);
    const uint32_t bit = cxx_dialect_bit(eng);
    for (uint32_t i = 0u; i < (uint32_t)(sizeof(cxx_dialect_predefines) / sizeof(cxx_dialect_predefines[0])); i += 1u)
    {
        if ((cxx_dialect_predefines[i].dialects & bit) != 0u)
        {
            cxx_text_put(out, &used, cxx_dialect_predefines[i].line, (uint32_t)strlen(cxx_dialect_predefines[i].line));
        }
    }
    static const char* const off[2] = { "#undef __EXCEPTIONS\n#undef __cpp_exceptions\n", "#undef __GXX_RTTI\n#undef __cpp_rtti\n" };
    const char* const no_exceptions = eng->cxx.no_exceptions ? off[0] : "";
    const char* const no_rtti = eng->cxx.no_rtti ? off[1] : "";
    cxx_text_put(out, &used, no_exceptions, (uint32_t)strlen(no_exceptions));
    cxx_text_put(out, &used, no_rtti, (uint32_t)strlen(no_rtti));
    for (uint32_t i = 0u; i < eng->cli_define_count; i += 1u)
    {
        // NAME, NAME=VALUE or NAME(PARAMETERS)=VALUE. As in clang, a value ends at its first newline.
        const char* const define = eng->cli_defines[i];
        const char* const equals = strchr(define, '=');
        const char* const value = equals != NULL ? equals + 1 : "1";
        const char* const newline = strchr(value, '\n');
        cxx_text_put(out, &used, "#define ", 8u);
        cxx_text_put(out, &used, define, equals != NULL ? (uint32_t)(equals - define) : (uint32_t)strlen(define));
        cxx_text_put(out, &used, " ", 1u);
        cxx_text_put(out, &used, value, newline != NULL ? (uint32_t)(newline - value) : (uint32_t)strlen(value));
        cxx_text_put(out, &used, "\n", 1u);
    }
    for (uint32_t i = 0u; i < eng->cli_undef_count; i += 1u)
    {
        cxx_text_put(out, &used, "#undef ", 7u);
        cxx_text_put(out, &used, eng->cli_undefs[i], (uint32_t)strlen(eng->cli_undefs[i]));
        cxx_text_put(out, &used, "\n", 1u);
    }
    return used;
}

// Puts the command text on top of the include stack, so that it is lexed before the unit and its -include files.
BUSTER_WF_COLD
static void cxx_push_command_text(WfEngine* eng)
{
    static const char name[] = "<built-in>";
    uint32_t length = cxx_write_command_text(eng, NULL);
    uint32_t start = wf_src_arena_alloc_cold(eng, length + BUSTER_WF_SRC_PAD);
    const uint32_t path = wf_src_arena_copy_str_cold(eng, (const uint8_t*)name, (uint32_t)sizeof(name) - 1u);
    if (!eng->failed)
    {
        (void)cxx_write_command_text(eng, eng->src_arena + start);
        memset(eng->src_arena + start + length, 0, BUSTER_WF_SRC_PAD);
        cxx_normalise(eng, &start, &length);
    }
    if (!eng->failed)
    {
        eng->inc_stack[eng->inc_depth].saved_pos = (uint32_t)eng->lex_pos;
        eng->inc_depth += 1u;
        WfIncFrame* const frame = &eng->inc_stack[eng->inc_depth];
        memset(frame, 0, sizeof(*frame));
        frame->src_start = start;
        frame->src_end = start + length;
        frame->saved_pos = start;
        frame->line_off = start;
        frame->line_num = 1;
        frame->dir_idx = UINT32_MAX;
        frame->file_path_off = path;
        frame->file_path_len = (uint32_t)sizeof(name) - 1u;
        frame->virt_file_off = path;
        frame->virt_file_len = (uint32_t)sizeof(name) - 1u;
        frame->if_depth_base = eng->pp_if_depth;
        frame->hdr_idx = -1;
        eng->cur_src_start = start;
        eng->cur_src_end = start + length;
        eng->lex_pos = start;
    }
}

// ---------------------------------------------------------------------------
// The system directories
// ---------------------------------------------------------------------------

// libstdc++'s directories, in front of C's: those of the highest GCC that has its headers, as clang picks it. Returns how
// many it wrote to dirs, whose text is static. The target's own directory is where Debian and Ubuntu have it, or inside the
// library's, as GCC installs it and Arch keeps it (#6428).
BUSTER_WF_COLD
static uint32_t cxx_library_dirs(const char* dirs[3])
{
    static char text[3][64];
    static const char* const layouts[2][3][2] = {
        { { "/usr/include/c++/", "" }, { "/usr/include/x86_64-linux-gnu/c++/", "" }, { "/usr/include/c++/", "/backward" } },
        { { "/usr/include/c++/", "" }, { "/usr/include/c++/", "/x86_64-pc-linux-gnu" }, { "/usr/include/c++/", "/backward" } },
    };
    uint32_t found = 0u;
    for (uint32_t choice = 0u; choice < 2u * 26u && found == 0u; choice += 1u) // GCC 30 to 5, each in both layouts
    {
        const char* const(*const parts)[2] = layouts[choice & 1u];
        char digits[10];
        const uint32_t digit_count = wf_str_u32(digits, 30u - choice / 2u);
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            uint32_t used = wf_str_put(text[i], (uint32_t)sizeof(text[i]), 0u, parts[i][0], (uint32_t)strlen(parts[i][0]));
            used = wf_str_put(text[i], (uint32_t)sizeof(text[i]), used, digits, digit_count);
            (void)wf_str_put(text[i], (uint32_t)sizeof(text[i]), used, parts[i][1], (uint32_t)strlen(parts[i][1]));
        }
        if (access(text[0], R_OK | X_OK) == 0 && access(text[1], R_OK | X_OK) == 0)
        {
            for (uint32_t i = 0u; i < 3u; i += 1u)
            {
                dirs[i] = text[i];
            }
            found = 3u;
        }
    }
    return found;
}

// ---------------------------------------------------------------------------
// Feature queries
// ---------------------------------------------------------------------------

// Appends a query's name to key without the `__` that may stand around it, as clang compares one.
static uint32_t cxx_query_name_put(char* key, uint32_t used, uint32_t capacity, const char* name, uint32_t n)
{
    const bool wrapped = n >= 5u && memcmp(name, "__", 2u) == 0 && memcmp(name + n - 2u, "__", 2u) == 0;
    const uint32_t skip = wrapped ? 2u : 0u;
    const uint32_t length = n - 2u * skip;
    if (used + length < capacity)
    {
        memcpy(key + used, name + skip, length);
        used += length;
        key[used] = '\0';
    }
    return used;
}

// clang's answer to the query, by cxx_answers. One that the table doesn't have is 0: buster doesn't take it.
BUSTER_WF_COLD
static int64_t cxx_answer(WfEngine* eng, uint32_t query, const WfPpTok* toks, uint32_t start, uint32_t end)
{
    char key[256];
    key[0] = cxx_is_query(eng, query) ? cxx_queries[query - eng->cxx.first_query].letter : (query == eng->has_builtin_id ? 'b' : (query == eng->has_attribute_id ? 'a' : (query == eng->has_feature_id ? 'f' : 'e')));
    key[1] = '\0';
    const bool builtin = key[0] == 'b' || key[0] == 'x';
    const bool warning = key[0] == 'w';
    uint32_t used = 1u;
    for (uint32_t i = start; i < end; i += 1u)
    {
        uint8_t text[200];
        const uint32_t n = wf_pp_spell_tok_cold(eng, &toks[i], text, (uint32_t)sizeof(text) - 1u);
        if (warning && n >= 2u && text[0] == '"' && text[n - 1u] == '"')
        {
            used = cxx_query_name_put(key, used, (uint32_t)sizeof(key), (const char*)text + 1, n - 2u);
        }
        else if (builtin && used + n < sizeof(key))
        {
            // A builtin's underscores are its own.
            memcpy(key + used, text, n);
            used += n;
            key[used] = '\0';
        }
        else
        {
            used = cxx_query_name_put(key, used, (uint32_t)sizeof(key), (const char*)text, n);
        }
    }
    uint32_t low = 0u;
    uint32_t high = key[0] == 'i' ? 0u : (uint32_t)(sizeof(cxx_answers) / sizeof(cxx_answers[0]));
    int64_t result = key[0] == 'i' && start < end && (toks[start].kind == WF_TOK_IDENT || toks[start].kind == WF_TOK_MACRO_IDENT) ? 1 : 0;
    while (low < high)
    {
        const uint32_t middle = (low + high) / 2u;
        const int order = strcmp(key, cxx_answers[middle].query);
        if (order == 0)
        {
            const bool off = (eng->cxx.no_exceptions && strcmp(key + 1, "cxx_exceptions") == 0) || (eng->cxx.no_rtti && strcmp(key + 1, "cxx_rtti") == 0);
            result = !off && (cxx_answers[middle].dialects & cxx_dialect_bit(eng)) != 0u ? (int64_t)cxx_answers[middle].value : 0;
            low = high;
        }
        else if (order < 0)
        {
            high = middle;
        }
        else
        {
            low = middle + 1u;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// #if
// ---------------------------------------------------------------------------

// The operator that `and`, `or` and the others stand for, by their distance from CXX_TOK_ALT_FIRST.
static const uint8_t cxx_alternative_kind[CXX_TOK_ALT_LAST - CXX_TOK_ALT_FIRST + 1u] = {
    [CXX_TOK_ALT_LAND - CXX_TOK_ALT_FIRST] = CXX_TOK_LAND,
    [CXX_TOK_ALT_LOR - CXX_TOK_ALT_FIRST] = CXX_TOK_LOR,
    [CXX_TOK_ALT_LNOT - CXX_TOK_ALT_FIRST] = CXX_TOK_LNOT,
    [CXX_TOK_ALT_XOR - CXX_TOK_ALT_FIRST] = CXX_TOK_XOR,
    [CXX_TOK_ALT_AND - CXX_TOK_ALT_FIRST] = CXX_TOK_AND,
    [CXX_TOK_ALT_OR - CXX_TOK_ALT_FIRST] = CXX_TOK_OR,
    [CXX_TOK_ALT_COMPL - CXX_TOK_ALT_FIRST] = CXX_TOK_COMPL,
    [CXX_TOK_ALT_AND_ASSIGN - CXX_TOK_ALT_FIRST] = CXX_TOK_AND_ASSIGN,
    [CXX_TOK_ALT_OR_ASSIGN - CXX_TOK_ALT_FIRST] = CXX_TOK_OR_ASSIGN,
    [CXX_TOK_ALT_XOR_ASSIGN - CXX_TOK_ALT_FIRST] = CXX_TOK_XOR_ASSIGN,
    [CXX_TOK_ALT_NE - CXX_TOK_ALT_FIRST] = CXX_TOK_NE,
};

static inline bool cxx_is_alternative(uint8_t kind)
{
    return kind >= CXX_TOK_ALT_FIRST && kind <= CXX_TOK_ALT_LAST;
}

// Whether a word of kind `kind` has a meaning of its own in #if: `true`, `false` or an operator ([cpp.cond]/11).
static inline bool cxx_is_if_word(uint8_t kind)
{
    return kind == CXX_TOK_TRUE || kind == CXX_TOK_FALSE || cxx_is_alternative(kind);
}

static inline uint8_t cxx_if_kind(uint8_t kind)
{
    return cxx_is_alternative(kind) ? cxx_alternative_kind[kind - CXX_TOK_ALT_FIRST] : kind;
}

// The kind of such a word that the len bytes at text are, or 0: for the evaluators that read a line's text.
BUSTER_WF_COLD
static uint8_t cxx_text_if_word(WfEngine* eng, const uint8_t* text, uint32_t len)
{
    const uint32_t id = len <= BUSTER_CXX_IF_WORD_BYTES ? wf_pp_intern_raw(eng, text, len) : 0u;
    const uint8_t kind = id != 0u && id <= BUSTER_CXX_WORD_COUNT ? eng->cxx.kind_of_word[id] : (uint8_t)0u;
    return cxx_is_if_word(kind) ? kind : (uint8_t)0u;
}

// The value of an integer that C's readers left as its spelling: one with digit separators, or with C++23's `z`. False
// for any other number, such as one with a user-defined suffix, which #if refuses.
BUSTER_WF_COLD
static bool cxx_if_number(const uint8_t* text, uint32_t len, int64_t* out_value, bool* out_unsigned)
{
    uint8_t plain[256];
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < len && n < sizeof(plain); i += 1u)
    {
        plain[n] = text[i];
        n += text[i] != '$' ? 1u : 0u;
    }
    bool is_unsigned = false;
    bool suffix = true;
    while (suffix && n > 1u)
    {
        const uint8_t c = (uint8_t)(plain[n - 1u] | 0x20u);
        suffix = c == 'u' || c == 'l' || c == 'z';
        is_unsigned = is_unsigned || c == 'u';
        n -= suffix ? 1u : 0u;
    }
    const uint32_t radix = n >= 2u && plain[0] == '0' ? ((plain[1] | 0x20u) == 'x' ? 16u : ((plain[1] | 0x20u) == 'b' ? 2u : 8u)) : 10u;
    uint64_t value = 0u;
    bool ok = n != 0u && len < sizeof(plain);
    for (uint32_t i = radix == 16u || radix == 2u ? 2u : 0u; i < n && ok; i += 1u)
    {
        const uint32_t digit = plain[i] >= '0' && plain[i] <= '9' ? (uint32_t)(plain[i] - '0') : (uint32_t)((plain[i] | 0x20u) - 'a') + 10u;
        ok = digit < radix && value <= (UINT64_MAX - digit) / radix;
        value = value * radix + digit;
    }
    *out_value = (int64_t)value;
    *out_unsigned = is_unsigned || value > (uint64_t)INT64_MAX;
    return ok;
}

// The value of a line's tokens by the evaluator that reads macros' bodies, wf_ifx_expand's. It takes a `defined` out of one
// before the operand is expanded, which wf_pp_expand_stream_cold doesn't (#6197). False where it refuses the line.
BUSTER_WF_COLD
static bool cxx_if_line_value(WfEngine* eng, const WfPpTok* toks, uint32_t n, int64_t* out_value)
{
    WfIfx x;
    x.eng = eng;
    x.line = eng->src;
    x.nhide = 0u;
    x.pbuf_used = 0u;
    x.pool_used = 0u;
    WfIfxTok* const line = wf_ifx_take(&x, BUSTER_WF_IFX_MAX_TOKS);
    WfIfxTok* const expanded = wf_ifx_take(&x, BUSTER_WF_IFX_MAX_TOKS);
    uint32_t count = 0u;
    bool ok = n != 0u && n <= BUSTER_WF_IFX_MAX_TOKS && !eng->saw_stray;
    for (uint32_t i = 0u; i < n && ok; i += 1u)
    {
        ok = wf_ifx_from_pp(eng, toks[i].kind, toks[i].flags, toks[i].data, &line[i]);
    }
    ok = ok && wf_ifx_expand(&x, line, n, expanded, &count, false, 0u) && count != 0u;
    if (ok)
    {
        WfIfxParse parse = { .t = expanded, .n = count, .i = 0u, .depth = 0u, .ok = true };
        const WfPpVal value = wf_ifx_parse_expr(&parse, 2u);
        ok = parse.ok && parse.i == count && !value.by_zero;
        *out_value = value.v;
    }
    return ok;
}
