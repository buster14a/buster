// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's types and declarations (#3743). Included by c_tape_cc.c.
//
// Layout:
//   tape_cc_refill, tape_cc_peek, tape_cc_accept     the window, for the code that reads a token at a time
//   tape_cc_type_*                                   type records: size, alignment, class, constructors
//   tape_cc_bind, tape_cc_scope_*                    names' bindings and their undo records
//   tape_cc_member_*                                 records' members by name
//   tape_cc_attributes                               __attribute__ lists
//   tape_cc_specifiers_basic                         declaration specifiers that define nothing
//   tape_cc_const_int                                integer constant expressions inside types
//   tape_cc_declarator                               declarators, parameter lists included
//   tape_cc_specifiers                               declaration specifiers with record and enum definitions
//
// None of these calls itself or each other in a cycle: nesting (records in records, parameter lists in declarators)
// is kept on explicit stacks. A type's own constant expressions (an array's size, a bit-field's width, an
// enumerator's value) are folded by tape_cc_const_fold, which reads types by tape_cc_specifiers_basic alone; so a
// record defined inside such an expression, or an array type inside a sizeof inside an array's size, leaves the path,
// but for a declaration's own outermost array size, which waits for tape_cc_declaration to read it by the expression's
// engine (c_tape_constants.c, #4244): types never call the engine.

#ifndef BUSTER_C_TAPE_TYPES_C
#define BUSTER_C_TAPE_TYPES_C

#include "buster/compiler/c_tape_x86.c"

// ---------------------------------------------------------------------------------------------------------------------
// The window.

#define BUSTER_TAPE_WINDOW_PAIRS_MAX (UINT32_C(1) << 24)

static void tape_cc_scan(TapeScan* scan, const uint8_t* kinds, const uint32_t* data, uint8_t* pairs, uint32_t count);
static uint32_t tape_cc_scan_depth(const TapeScan* scan, const uint8_t* kinds, uint32_t at);

// The window's pointers after the tape's window changed, with its tokens' pairs and its scan.
static void tape_cc_window(TapeCC* cc)
{
    Tape* const tape = cc->tape;
    if (__builtin_expect((cc->sec_huge_mask & (1u << 11)) == 0 && tape->pipe == NULL && tape->names != NULL &&
                         (uint64_t)tape->names->count * sizeof(TapeValue) >= (UINT64_C(1) << 20), 0))
    {
        cc->sec_huge_mask |= (uint16_t)(1u << 11);
        const uint64_t safe_bind = (uint64_t)(BUSTER_TAPE_IDENT_SLOTS_MAX - 64u) * sizeof(TapeValue);
        tape_arena_promote_huge_tail(cc->arena, cc->bindings, safe_bind, (uint64_t)tape->names->count * sizeof(TapeValue));
    }
    cc->kinds = tape->kinds;
    cc->data = tape->data;
    cc->pairs = cc->window_pairs;
    cc->scan = &cc->window_scan;
#if BUSTER_TAPE_DWARF
    cc->lines = tape->lines;
    cc->line_files = tape->line_files;
#endif
    if (tape->count >= BUSTER_TAPE_WINDOW_PAIRS_MAX)
    {
        tape_cc_bail(cc, "a window of more tokens than the path's pairs hold");
        cc->window_scan.count = 0;
        cc->window_scan.closer_count = 0;
    }
    else
    {
        tape_cc_scan(&cc->window_scan, tape->kinds, tape->data, cc->window_pairs, tape->count);
    }
}

// The types read ahead of typeof's and __auto_type's specifiers (c_tape_typeof.c, #4249).
static __attribute__((noinline, cold)) void tape_cc_typeof_shift(TapeCC* cc, uint32_t keep);

// More tokens where cc->pos is at the window's end. Tokens from cc->hold on (or from pos) stay, and those of the full
// expression being compiled (cc->seq_start, c_tape_sequence.c).
static __attribute__((noinline)) void tape_cc_refill(TapeCC* cc)
{
    Tape* const tape = cc->tape;
    const uint32_t held = cc->hold < cc->pos ? cc->hold : cc->pos;
    const uint32_t keep = cc->seq_start < held ? cc->seq_start : held;
    // Whether the first token kept stands at a block's start (tape_cc_block_start): the token before it a `{`, past
    // the pragmas clang reads there; with none before, as the window's first token stood.
    uint32_t back = keep;
    while (back != 0 && (tape->kinds[back - 1u] == TAPE_PRAGMA_FP || tape->kinds[back - 1u] == TAPE_PRAGMA_PACK))
    {
        back -= 1;
    }
    cc->window_block_start = back != 0 ? tape->kinds[back - 1u] == TAPE_LBRACE : cc->window_block_start;
    // The braces open before the next window: before the first token this one keeps.
    cc->window_scan.depth = tape_cc_scan_depth(&cc->window_scan, tape->kinds, keep);
    if (tape->pipe != NULL)
    {
        // The front is on a thread of its own: its next window (c_tape_pipe.c).
        tape_pipe_refill(tape, keep);
    }
    else
    {
        (void)tape_refill(tape, keep);
    }
    tape_cc_window(cc);
    cc->pos -= keep;
    cc->windows += 1;
    if (cc->typeof_count != 0)
    {
        tape_cc_typeof_shift(cc, keep);
    }
    if (cc->hold != UINT32_MAX)
    {
        cc->hold -= keep;
    }
    if (cc->seq_start != UINT32_MAX)
    {
        cc->seq_start -= keep;
    }
    if (__builtin_expect(cc->arena->spans == NULL && cc->arena->huge && tape->pipe == NULL, 0))
    {
        if ((cc->sec_huge_mask & (1u << 8)) == 0 && tape->names != NULL && tape->names->count >= 98304u)
        {
            cc->sec_huge_mask |= (uint16_t)(1u << 8);
            tape_arena_promote_huge_tail(cc->arena, cc->bindings, (uint64_t)cc->ident_capacity * sizeof(TapeValue), (uint64_t)tape->names->count * sizeof(TapeValue));
        }
        if ((cc->sec_huge_mask & (1u << 9)) == 0 && cc->type_count >= 49152u)
        {
            cc->sec_huge_mask |= (uint16_t)(1u << 9);
            tape_arena_promote_huge_tail(cc->arena, cc->types, (uint64_t)cc->type_capacity * sizeof(TapeType), (uint64_t)cc->type_count * sizeof(TapeType));
        }
        if ((cc->sec_huge_mask & (1u << 10)) == 0 && cc->member_count >= 98304u)
        {
            cc->sec_huge_mask |= (uint16_t)(1u << 10);
            tape_arena_promote_huge_tail(cc->arena, cc->members, (uint64_t)cc->member_capacity * sizeof(TapeMember), (uint64_t)cc->member_count * sizeof(TapeMember));
        }
    }
    if (tape->bail != NULL)
    {
        tape_cc_bail(cc, tape->bail);
    }
}

// The window ends at or before pos + ahead: with everything from pos kept, more tokens follow, until the token is there
// or the unit has ended (TAPE_EOF then).
static __attribute__((noinline)) uint32_t tape_cc_peek_slow(TapeCC* cc, uint32_t ahead)
{
    uint32_t kind = TAPE_END;
    while (kind == TAPE_END)
    {
        const uint32_t pos = cc->pos;
        uint32_t end = pos;
        while (cc->kinds[end] != TAPE_END)
        {
            end += 1;
        }
        if (end != 0 && cc->kinds[end - 1u] == TAPE_EOF)
        {
            kind = TAPE_EOF;
        }
        else
        {
            const uint32_t hold = cc->hold;
            const uint32_t held = pos < hold ? pos : hold;
            cc->hold = held;
            cc->pos = end;
            tape_cc_refill(cc);
            const uint32_t moved = held - cc->hold;
            cc->pos = pos - moved;
            cc->hold = hold == UINT32_MAX ? UINT32_MAX : hold - moved;
            kind = cc->kinds[cc->pos + ahead];
        }
    }
    return kind;
}

// The kind of the token `ahead` after the current one (the current one for 0), across the window's end.
static inline uint32_t tape_cc_peek(TapeCC* cc, uint32_t ahead)
{
    uint32_t kind = cc->kinds[cc->pos + ahead];
    if (__builtin_expect(kind == TAPE_END, 0))
    {
        kind = tape_cc_peek_slow(cc, ahead);
    }
    return kind;
}

static inline bool tape_cc_accept(TapeCC* cc, uint32_t kind)
{
    const bool matched = tape_cc_peek(cc, 0) == kind;
    cc->pos += matched;
    return matched;
}

static inline void tape_cc_expect(TapeCC* cc, uint32_t kind, const char* reason)
{
    if (!tape_cc_accept(cc, kind))
    {
        tape_cc_bail(cc, reason);
    }
}

// A look ahead that may cross windows: the tokens from the current one on are held until BUSTER_TAPE_HOLD_END puts the
// current token back where it was (`start`, its place in the held tokens). `outer` carries what an enclosing hold needs
// restored. Macros without a branch: the homes' census holds once a function, and the compile's count (G2) counts a
// call and a ?:'s arm.
#define BUSTER_TAPE_HOLD_BEGIN(cc, start, outer) \
    do \
    { \
        const uint32_t before_ = (cc)->hold; \
        const uint32_t pos_ = (cc)->pos; \
        const uint32_t held_ = pos_ ^ ((before_ ^ pos_) & (0u - (uint32_t)(before_ < pos_))); \
        (cc)->hold = held_; \
        (outer) = (before_ - held_) | (0u - (uint32_t)(before_ == UINT32_MAX)); \
        (start) = pos_ - held_; \
    } while (0)

#define BUSTER_TAPE_HOLD_END(cc, start, outer) \
    do \
    { \
        (cc)->pos = (cc)->hold + (start); \
        (cc)->hold = ((cc)->hold + (outer)) | (0u - (uint32_t)((outer) == UINT32_MAX)); \
    } while (0)

// A string literal clang reads unevaluated (#3820: a _Static_assert's message, an attribute's string argument): a
// numeric escape in it is clang's error, an encoding prefix its -Winvalid-unevaluated-string.
static __attribute__((noinline, cold)) void tape_cc_unevaluated_string_check(TapeCC* cc, const TapeString* string)
{
    if ((string->flags & BUSTER_TAPE_STRING_NUMERIC) != 0)
    {
        tape_cc_bail(cc, "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)");
    }
    else
    {
        tape_cc_bail_warning(cc, "an encoding prefix on a string that isn't evaluated (-Winvalid-unevaluated-string)");
    }
}

// The string literal at the current token, read unevaluated.
static inline void tape_cc_unevaluated_string(TapeCC* cc)
{
    const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
    if ((string->flags | string->prefix) != 0)
    {
        tape_cc_unevaluated_string_check(cc, string);
    }
}

// Tokens skipped to the `)` that matches a `(` already taken: an attribute's arguments (whose string literals clang
// reads unevaluated: one inside an expression there is evaluated, and leaves for nothing), a mode's, an _Atomic's type.
static void tape_cc_skip_parens(TapeCC* cc)
{
    uint32_t depth = 1;
    while (depth != 0)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_EOF)
        {
            tape_cc_bail(cc, "the unit ends inside parentheses");
            depth = 0;
        }
        else
        {
            if (kind == TAPE_STRING)
            {
                tape_cc_unevaluated_string(cc);
            }
            depth += kind == TAPE_LPAREN;
            depth -= kind == TAPE_RPAREN;
            cc->pos += 1;
        }
    }
}

// A target attribute's string at token `at` (#3820): the features the driver reads it to (C_TAPE_QUERY_TARGET_FEATURES,
// BUSTER_C_TAPE_FEATURE_*), kept by the bytes; or 0 for a string clang ignores with a warning (-Wignored-attributes),
// whose attribute is no target attribute at all, and for one the path can't ask of.
static __attribute__((noinline, cold)) uint32_t tape_cc_target_string(TapeCC* cc, uint32_t at)
{
    const uint32_t index = cc->data[at];
    const TapeString* const string = cc->tape->strings + index;
    const uint8_t* const text = (const uint8_t*)cc->tape->string_bytes + string->offset;
    uint32_t hash = 2166136261u;
    for (uint32_t i = 0; i < string->length; i += 1)
    {
        hash = (hash ^ text[i]) * 16777619u;
    }
    const uint32_t slot = hash % BUSTER_TAPE_TARGET_CACHE;
    // A slot keeps a string's index (from 1) and its answer: a hit is the same bytes.
    const uint32_t kept = cc->target_hashes[slot];
    const TapeString* const other = cc->tape->strings + (kept != 0 ? kept - 1u : 0u);
    const bool hit = kept != 0 && other->length == string->length && memcmp(cc->tape->string_bytes + other->offset, text, string->length) == 0;
    uint32_t answer = hit ? cc->target_answers[slot] : 0u;
    if (!hit && ((string->flags | string->prefix) != 0 || cc->request->feature_query == NULL))
    {
        tape_cc_bail(cc, "a target attribute's string the path doesn't read");
    }
    else if (!hit)
    {
        answer = cc->request->feature_query(cc->request->feature_context, C_TAPE_QUERY_TARGET_FEATURES, text, string->length);
        cc->target_hashes[slot] = index + 1u;
        cc->target_answers[slot] = answer;
    }
    if ((answer & BUSTER_C_TAPE_FEATURE_READ) == 0)
    {
        tape_cc_bail_warning(cc, "a target attribute clang ignores (-Wignored-attributes)");
    }
    return (answer & BUSTER_C_TAPE_FEATURE_READ) != 0 ? answer : 0u;
}

// The unit's features (BUSTER_C_TAPE_FEATURE_*), asked of the driver at the first need (#3820). Without its answer, a
// target the path refuses nothing for.
static __attribute__((noinline, cold)) uint32_t tape_cc_target_unit(TapeCC* cc)
{
    if (cc->target_unit == 0)
    {
        cc->target_unit = cc->request->feature_query != NULL ?
                              cc->request->feature_query(cc->request->feature_context, C_TAPE_QUERY_TARGET_FEATURES, NULL, 0) :
                              BUSTER_C_TAPE_FEATURES | BUSTER_C_TAPE_FEATURE_X87 | BUSTER_C_TAPE_FEATURE_WITHIN_UNIT | BUSTER_C_TAPE_FEATURE_HOLDS_UNIT;
        cc->target_unit |= BUSTER_C_TAPE_FEATURE_READ;
    }
    return cc->target_unit;
}

// A target attribute's whole answer (#4252), by its string's index from 1 in Tape.strings (0: the unit's features). A
// function's entry keeps only the first 16 bits (BUSTER_TAPE_TARGET_FEATURES): a redeclaration's comparison and a
// builtin of a feature past them (MWAITX's) ask the driver again. The string is one the driver read (tape_cc_target_record
// takes no other).
static __attribute__((noinline, cold)) uint32_t tape_cc_target_answer(TapeCC* cc, uint32_t string)
{
    uint32_t answer = tape_cc_target_unit(cc);
    if (string != 0 && cc->request->feature_query != NULL)
    {
        const TapeString* const s = cc->tape->strings + (string - 1u);
        answer = cc->request->feature_query(cc->request->feature_context, C_TAPE_QUERY_TARGET_FEATURES, (const uint8_t*)cc->tape->string_bytes + s->offset, s->length);
    }
    return answer;
}

// ---------------------------------------------------------------------------------------------------------------------
// Types.

static inline uint32_t tape_cc_class(const TapeCC* cc, uint32_t type)
{
    // The base's class loaded whether or not the handle is a pointer's, so that the choice is a select, not a jump.
    const uint32_t base = cc->type_classes[type >> BUSTER_TAPE_TYPE_SHIFT];
    return (type & BUSTER_TAPE_TYPE_DEPTH) != 0 ? (uint32_t)TAPE_CLASS_PTR : base;
}

// Whether `type` holds a double (`long_double` false) in a register position (#4744: a double, its complex, a
// vector of them, or a struct of at most 16 bytes holding one), or a long double or its complex where
// `long_double` holds: the signature shapes the full pipeline refuses where the unit's features lack SSE2 (with
// x87 kept) or x87, which the path leaves to it. Broader than clang's in the long double case, never narrower.
static bool tape_cc_type_fp_register(const TapeCC* cc, uint32_t type, bool long_double, uint32_t depth)
{
    bool result = false;
    if (depth != 0)
    {
        const uint32_t cls = tape_cc_class(cc, type);
        const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        result = long_double ? cls == TAPE_CLASS_F80 || cls == TAPE_CLASS_CF80 : cls == TAPE_CLASS_F64 || cls == TAPE_CLASS_CF64;
        if (!result && record->kind == TAPE_TYPE_VECTOR)
        {
            result = tape_cc_type_fp_register(cc, record->inner, long_double, depth - 1);
        }
        else if (!result && cls == TAPE_CLASS_ARRAY && (long_double || record->size <= 16))
        {
            result = tape_cc_type_fp_register(cc, record->inner, long_double, depth - 1);
        }
        else if (!result && record->kind == TAPE_TYPE_STRUCT && (long_double || record->size <= 16))
        {
            for (uint32_t m = 0; !result && m < record->count; m += 1)
            {
                result = tape_cc_type_fp_register(cc, cc->members[record->first + m].type, long_double, depth - 1);
            }
        }
    }
    return result;
}

// Whether function type `function`'s result or a parameter holds the register floating type above (#4744).
static bool tape_cc_signature_fp_register(const TapeCC* cc, const TapeType* function, bool long_double)
{
    bool result = tape_cc_type_fp_register(cc, function->inner, long_double, 32);
    for (uint32_t p = 0; !result && p < function->count; p += 1)
    {
        result = tape_cc_type_fp_register(cc, cc->params[function->first + p], long_double, 32);
    }
    return result;
}

static inline uint32_t tape_cc_size(const TapeCC* cc, uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) != 0 ? 8u : cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].size;
}

static inline uint32_t tape_cc_align(const TapeCC* cc, uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) != 0 ? 8u : cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].align;
}

static inline bool tape_cc_is_pointer(uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) != 0;
}

static inline uint32_t tape_cc_qualifier_shift(uint32_t type)
{
    return 3u + 2u * (type & BUSTER_TAPE_TYPE_DEPTH);
}

// A type's own qualifiers (its outermost level's), as tape_cc_own_qualifiers gives them: a macro for the paths every
// declaration takes, where the compile's count (G2) would count a call.
#define BUSTER_TAPE_OWN_QUALIFIERS(type) ((((type) & BUSTER_TAPE_TYPE_QUALIFIERS) >> (3u + 2u * ((type) & BUSTER_TAPE_TYPE_DEPTH))) & 3u)

static inline uint32_t tape_cc_own_qualifiers(uint32_t type)
{
    return ((type & BUSTER_TAPE_TYPE_QUALIFIERS) >> tape_cc_qualifier_shift(type)) & 3u;
}

static inline uint32_t tape_cc_unqualified(uint32_t type)
{
    return type & ~((3u << tape_cc_qualifier_shift(type)) & BUSTER_TAPE_TYPE_QUALIFIERS);
}

static inline uint32_t tape_cc_qualifier_bits(uint32_t type, uint32_t qualifiers)
{
    return (qualifiers & 3u) << tape_cc_qualifier_shift(type);
}

static inline uint32_t tape_cc_qualify(TapeCC* cc, uint32_t type, uint32_t qualifiers)
{
    const uint32_t bits = tape_cc_qualifier_bits(type, qualifiers);
    if (__builtin_expect((bits & ~BUSTER_TAPE_TYPE_QUALIFIERS) != 0, 0))
    {
        tape_cc_bail(cc, "a qualified pointer above the second level");
    }
    return type | (bits & BUSTER_TAPE_TYPE_QUALIFIERS);
}

static uint32_t tape_cc_type_new(TapeCC* cc, TapeType record, uint32_t cls)
{
    uint32_t type = BUSTER_TAPE_T_UNSUPPORTED;
    if (__builtin_expect(cls == TAPE_CLASS_FUNCTION && cc->nonnull, 0))
    {
        // clang takes its simple pointers as _Nonnull: -Wnonnull's warnings read them (front_pragma_nonnull, #4248).
        tape_cc_bail(cc, "a function's type inside a #pragma clang assume_nonnull region");
    }
    // (Below the enums' entries, BUSTER_TAPE_ENUM_FIRST up: one compare with a constant, as the table's size was.)
    if (cc->type_count < BUSTER_TAPE_ENUM_FIRST)
    {
        const uint32_t base = cc->type_count;
        if (__builtin_expect(base == 32768u && (cc->sec_huge_mask & (1u << 10)) == 0, 0))
        {
            cc->sec_huge_mask |= (uint16_t)(1u << 10);
            const uint64_t safe_types = (uint64_t)BUSTER_TAPE_ENUM_FIRST * sizeof(TapeType);
            tape_arena_promote_huge_tail(cc->arena, cc->types, safe_types, (uint64_t)base * sizeof(TapeType));
        }
        cc->types[base] = record;
        cc->type_classes[base] = (uint8_t)cls;
        cc->type_count = base + 1u;
        type = BUSTER_TAPE_TYPE(base);
    }
    else
    {
        tape_cc_bail(cc, "the type table is full");
    }
    return type;
}

// An enum's entry (BUSTER_TAPE_ENUM_FIRST up): a copy of the integer type `base` (an enum's type, or its enumerators'
// int), of the enum `identity` (0: this entry is the enumerators', its own identity).
static __attribute__((noinline, cold)) uint32_t tape_cc_enum_type_new(TapeCC* cc, uint32_t base, uint32_t identity)
{
    uint32_t type = base;
    if (cc->enum_type_count < BUSTER_TAPE_ENUM_TYPES)
    {
        const uint32_t index = BUSTER_TAPE_ENUM_FIRST + cc->enum_type_count;
        TapeType entry = cc->types[base >> BUSTER_TAPE_TYPE_SHIFT];
        entry.inner = tape_cc_unqualified(base);
        entry.count = identity != 0 ? identity : index;
        cc->types[index] = entry;
        cc->type_classes[index] = cc->type_classes[base >> BUSTER_TAPE_TYPE_SHIFT];
        cc->enum_type_count += 1;
        type = BUSTER_TAPE_TYPE(index);
    }
    else
    {
        tape_cc_bail(cc, "more enums than the path keeps");
    }
    return type;
}

// An enum's identity (its enumerators' entry), 0 for another type: a value's or an object's of depth 0 alone.
static inline uint32_t tape_cc_enum_identity(const TapeCC* cc, uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && type >= BUSTER_TAPE_ENUM_HANDLE ? cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].count : 0u;
}

// Whether a type is an enum's own (an object's, a cast's), not its enumerators' (int in C, as clang's switch takes it).
static inline bool tape_cc_enum_object(const TapeCC* cc, uint32_t type)
{
    const uint32_t identity = tape_cc_enum_identity(cc, type);
    return identity != 0 && identity != (type >> BUSTER_TAPE_TYPE_SHIFT);
}

#if BUSTER_TAPE_CACHE
static __attribute__((noinline, cold)) void tape_cc_note_type_mutated_slow(TapeCC* cc, uint32_t index)
{
    CTapeLaneCache* const cache = cc->lane_cache;
    if (cache != NULL)
    {
        if (index < cache->cc_snap_type_count)
        {
            cache->cc_snap_types_dirty = true;
        }
        else if (index >= BUSTER_TAPE_ENUM_FIRST && index - BUSTER_TAPE_ENUM_FIRST < cache->cc_snap_enum_type_count)
        {
            cache->cc_snap_enum_types_dirty = true;
        }
    }
}
#endif

static inline void tape_cc_note_type_mutated(TapeCC* cc, uint32_t index)
{
#if BUSTER_TAPE_CACHE
    if (__builtin_expect(cc->lane_cache != NULL, 0))
    {
        tape_cc_note_type_mutated_slow(cc, index);
    }
#else
    (void)cc;
    (void)index;
#endif
}

static inline void tape_cc_note_members_mutated(TapeCC* cc)
{
#if BUSTER_TAPE_CACHE
    if (__builtin_expect(cc->lane_cache != NULL, 0))
    {
        cc->lane_cache->cc_snap_members_dirty = true;
    }
#else
    (void)cc;
#endif
}

// A bit-field of an enum's type read (#3820): its value is promoted to int or unsigned int (`promoted`), but clang's
// enum warnings take it as the enum's. So it is a view of the enum with the promoted type's class: the enum's identity
// and its enumerators' count, made once a field (the field's entry's `first`).
static __attribute__((noinline, cold)) uint32_t tape_cc_enum_view(TapeCC* cc, uint32_t field, uint32_t promoted)
{
    TapeType* const entry = cc->types + field;
    const uint32_t declared = tape_cc_unqualified(entry->inner);
    uint32_t type = promoted;
    if (promoted == declared)
    {
        type = declared;
    }
    else if (tape_cc_enum_object(cc, declared))
    {
        if (entry->first == 0)
        {
            const uint32_t view = tape_cc_enum_type_new(cc, promoted, tape_cc_enum_identity(cc, declared));
            if (view >= BUSTER_TAPE_ENUM_HANDLE)
            {
                cc->types[view >> BUSTER_TAPE_TYPE_SHIFT].first = cc->types[declared >> BUSTER_TAPE_TYPE_SHIFT].first;
                cc->types[view >> BUSTER_TAPE_TYPE_SHIFT].tag = cc->types[declared >> BUSTER_TAPE_TYPE_SHIFT].tag;
                tape_cc_note_type_mutated(cc, field);
                entry->first = view;
            }
        }
        type = entry->first != 0 ? entry->first : promoted;
    }
    return type;
}

// Whether an enum has a name clang's enum warnings use: a tag, or a typedef's (tape_cc_enum_name). An enum without
// either takes no part in -Wenum-compare and -Wimplicit-enum-enum-cast.
static inline bool tape_cc_enum_named(const TapeCC* cc, uint32_t identity)
{
    return identity != 0 && cc->types[identity].tag != 0;
}

// A typedef of an enum without a tag names it (#3820).
static __attribute__((noinline, cold)) void tape_cc_enum_name(TapeCC* cc, uint32_t type, uint32_t name)
{
    const uint32_t identity = tape_cc_enum_identity(cc, type);
    if (identity != 0 && cc->types[identity].tag == 0)
    {
        tape_cc_note_type_mutated(cc, identity);
        tape_cc_note_type_mutated(cc, type >> BUSTER_TAPE_TYPE_SHIFT);
        cc->types[identity].tag = name;
        cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].tag = name;
    }
}

// A value of one named enum converted, without a cast, to an object of another (`to`, an enum's handle or a pointer to
// one): clang's -Wimplicit-enum-enum-cast, a warning -w turns off (#3820).
static __attribute__((noinline, cold)) void tape_cc_enum_conversion(TapeCC* cc, uint32_t from, uint32_t to)
{
    // (A value not yet read may be a bit-field's, an enum's to clang.)
    const TapeType* const field = cc->types + (from >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t read = (from & BUSTER_TAPE_TYPE_DEPTH) == 0 && field->kind == TAPE_TYPE_BITFIELD ? field->inner : from;
    const uint32_t target = tape_cc_enum_identity(cc, to);
    const uint32_t source = tape_cc_enum_identity(cc, read);
    if (source != 0 && target != 0 && source != target && tape_cc_enum_named(cc, source) && tape_cc_enum_named(cc, target))
    {
        tape_cc_bail_warning(cc, "a value of one enum made another's without a cast (-Wimplicit-enum-enum-cast)");
    }
}

// Two named enums' values compared: clang's -Wenum-compare, a warning -w turns off (#3820).
static __attribute__((noinline, cold)) void tape_cc_enum_compare(TapeCC* cc, uint32_t a, uint32_t b)
{
    const uint32_t x = tape_cc_enum_identity(cc, a);
    const uint32_t y = tape_cc_enum_identity(cc, b);
    if (x != 0 && y != 0 && x != y && tape_cc_enum_named(cc, x) && tape_cc_enum_named(cc, y))
    {
        tape_cc_bail_warning(cc, "a comparison of two enums' values (-Wenum-compare)");
    }
}

// A conditional's integer result of an enum's arm (#3820): the arm's handle where its integer type is the result's, so that a
// conversion of it to another enum is seen (`c ? B1 : 0`), as clang looks at each arm's. Arms of two named enums leave
// (wider than clang, which speaks only where the result is made another enum), but under -w.
static __attribute__((noinline, cold)) uint32_t tape_cc_enum_arms(TapeCC* cc, uint32_t x, uint32_t y, uint32_t type)
{
    const uint32_t ix = tape_cc_enum_identity(cc, x);
    const uint32_t iy = tape_cc_enum_identity(cc, y);
    uint32_t result = type;
    if (ix != 0 && iy != 0 && ix != iy && tape_cc_enum_named(cc, ix) && tape_cc_enum_named(cc, iy))
    {
        tape_cc_bail_warning(cc, "a conditional of two enums' values");
    }
    else if (ix != 0 && cc->types[x >> BUSTER_TAPE_TYPE_SHIFT].inner == type)
    {
        result = tape_cc_unqualified(x);
    }
    else if (iy != 0 && cc->types[y >> BUSTER_TAPE_TYPE_SHIFT].inner == type)
    {
        result = tape_cc_unqualified(y);
    }
    return result;
}

// Sort 64-bit keys in their unsigned order by an LSD radix pass for each byte in which they differ (a vector OR of
// each key's difference from the first), so that values in 0 to 2^24 take three passes: a counting loop, the buckets'
// starts by an in-register prefix sum of the 256 counts, then each key stored at its bucket's cursor, as c_bindings_sort
// does. The counting and the stores stay a key at a time for the reason c_bindings_sort gives (#2924). Return the buffer
// holding the sorted keys; both have count entries.
static uint64_t* tape_cc_sort_keys(uint64_t* keys, uint64_t* spare, uint32_t count)
{
    __m512i difference = _mm512_setzero_si512();
    if (count != 0)
    {
        const __m512i head = _mm512_set1_epi64((int64_t)keys[0]);
        for (uint32_t i = 0; i < count; i += 8u)
        {
            const __mmask8 live = tape_lanes8(count - i);
            difference = _mm512_or_si512(difference, _mm512_maskz_xor_epi64(live, head, _mm512_maskz_loadu_epi64(live, keys + i)));
        }
    }
    const uint64_t varying = (uint64_t)_mm512_reduce_or_epi64(difference);
    uint64_t* input = keys;
    uint64_t* output = spare;
    for (uint32_t shift = 0; shift < 64u; shift += 8u)
    {
        if (((varying >> shift) & 255u) != 0)
        {
            _Alignas(64) uint32_t histogram[256];
            const __m512i zero = _mm512_setzero_si512();
            for (uint32_t bucket = 0; bucket < 256u; bucket += 16u)
            {
                _mm512_store_si512(histogram + bucket, zero);
            }
            for (uint32_t i = 0; i < count; i += 1)
            {
                histogram[(uint32_t)(input[i] >> shift) & 255u] += 1;
            }
            __m512i carry = zero;
            for (uint32_t bucket = 0; bucket < 256u; bucket += 16u)
            {
                const __m512i frequency = _mm512_load_si512(histogram + bucket);
                __m512i sum = _mm512_add_epi32(frequency, _mm512_alignr_epi32(frequency, zero, 15));
                sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 14));
                sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 12));
                sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 8));
                _mm512_store_si512(histogram + bucket, _mm512_add_epi32(carry, _mm512_sub_epi32(sum, frequency)));
                carry = _mm512_add_epi32(carry, _mm512_permutexvar_epi32(_mm512_set1_epi32(15), sum));
            }
            for (uint32_t i = 0; i < count; i += 1)
            {
                output[histogram[(uint32_t)(input[i] >> shift) & 255u]++] = input[i];
            }
            uint64_t* const swap = input;
            input = output;
            output = swap;
        }
    }
    return input;
}

// The lanes of sorted keys equal to the key before them, eight at a time: each block's predecessors are its own keys
// shifted one lane up under the last of the block before (none before the first key).
static uint32_t tape_cc_sorted_repeats(const uint64_t* keys, uint32_t count, uint64_t* unique)
{
    uint32_t repeats = 0;
    uint32_t kept = 0;
    __m512i before = _mm512_setzero_si512();
    for (uint32_t i = 0; i < count; i += 8u)
    {
        const __mmask8 live = tape_lanes8(count - i);
        const __m512i current = _mm512_maskz_loadu_epi64(live, keys + i);
        const __m512i previous = _mm512_alignr_epi64(current, before, 7);
        const __mmask8 repeated = _mm512_mask_cmpeq_epi64_mask(live & (__mmask8)(i == 0 ? 0xfeu : 0xffu), previous, current);
        if (unique != NULL)
        {
            _mm512_mask_compressstoreu_epi64(unique + kept, live & (__mmask8)~repeated, current);
        }
        kept += (uint32_t)__builtin_popcount(live & (__mmask8)~repeated);
        repeats += (uint32_t)__builtin_popcount(repeated);
        before = current;
    }
    return repeats;
}

// A switch on an enum's object (TapeControl.enumerated), at its end: a case value no enumerator has, and without a
// default an enumerator no case has, are clang's -Wswitch, a warning -w turns off (#3820). Dense values mark a byte
// table; sparse ones (#4219) are sorted rather than each searched for in the other list: the enumerators' values
// sorted, their aliases dropped (U distinct values), then sorted again with the case values (distinct, as
// tape_cc_switch_check_cases has seen). Each adjacent equal pair is then a case with an enumerator, so every case has
// one where there are as many pairs as cases, and every enumerator has a case where there are also U.
static __attribute__((noinline, cold)) void tape_cc_switch_enum_check(TapeCC* cc, const TapeControl* control, int64_t low, uint64_t span)
{
    const uint32_t identity = tape_cc_enum_identity(cc, control->enumerated);
    const uint32_t first = cc->types[identity].first;
    const uint32_t count = cc->types[control->enumerated >> BUSTER_TAPE_TYPE_SHIFT].first;
    const TapeCase* const cases = cc->cases + control->b;
    const uint32_t case_count = cc->case_count - control->b;
    const bool wide = ((control->c >> 24) & 1u) != 0;
    const bool has_default = control->top != 0;
    bool matches = cc->enum_values != NULL && first + count <= cc->enum_value_count;
    const size_t room = (cc->case_capacity - cc->case_count) * sizeof(TapeCase);
    if (matches && count >= 16u && case_count >= 16u && span < (uint64_t)case_count * 16u && span < room)
    {
        // One byte per value in the dispatch range, in the unused tail of the case array. All live cases,
        // including enclosing switches', are below case_count. Zero means no case, one an unmatched case,
        // and two a case with a matching enumerator. Aliases can mark the same byte more than once.
        uint8_t* const state = (uint8_t*)(cc->cases + cc->case_count);
        memset(state, 0, (size_t)span + 1u);
        for (uint32_t c = 0; c < case_count; c += 1)
        {
            state[(uint64_t)cases[c].value - (uint64_t)low] = 1;
        }
        for (uint32_t e = 0; e < count && matches; e += 1)
        {
            const int64_t value = wide ? cc->enum_values[first + e] : (int64_t)(int32_t)cc->enum_values[first + e];
            const uint64_t at = (uint64_t)value - (uint64_t)low;
            if (at <= span && state[at] != 0)
            {
                state[at] = 2;
            }
            else
            {
                matches = has_default;
            }
        }
        matches = matches && memchr(state, 1, (size_t)span + 1u) == NULL;
    }
    else if (matches)
    {
        if (cc->enum_keys == NULL)
        {
            cc->enum_keys = (uint64_t*)tape_arena_span(cc->arena, ((uint64_t)BUSTER_TAPE_ENUM_VALUES + cc->case_capacity) * 2u * sizeof(uint64_t));
        }
        if (cc->enum_keys == NULL)
        {
            tape_cc_bail(cc, "no room to check a switch's enumerators");
        }
        else
        {
            uint64_t* const a = cc->enum_keys;
            uint64_t* const b = a + BUSTER_TAPE_ENUM_VALUES + cc->case_capacity;
            const int64_t* const values = cc->enum_values + first;
            for (uint32_t e = 0; e < count; e += 8u)
            {
                const __mmask8 live = tape_lanes8(count - e);
                const __m512i value = _mm512_maskz_loadu_epi64(live, values + e);
                const __m512i narrow = _mm512_cvtepi32_epi64(_mm512_cvtepi64_epi32(value));
                _mm512_mask_storeu_epi64(a + e, live, wide ? value : narrow);
            }
            const uint64_t* const sorted = tape_cc_sort_keys(a, b, count);
            uint64_t* const unique = sorted == a ? b : a;
            const uint32_t distinct = count - tape_cc_sorted_repeats(sorted, count, unique);
            _Static_assert(sizeof(TapeCase) == 24 && offsetof(TapeCase, value) == 0, "a case value is its first qword");
            const __m256i offsets = _mm256_setr_epi32(0, 3, 6, 9, 12, 15, 18, 21);
            for (uint32_t c = 0; c < case_count; c += 8u)
            {
                const __mmask8 live = tape_lanes8(case_count - c);
                const __m512i value = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), live, offsets, cases + c, 8);
                _mm512_mask_storeu_epi64(unique + distinct + c, live, value);
            }
            const uint64_t* const merged = tape_cc_sort_keys(unique, (uint64_t*)sorted, distinct + case_count);
            const uint32_t handled = tape_cc_sorted_repeats(merged, distinct + case_count, NULL);
            matches = handled == case_count && (has_default || handled == distinct);
        }
    }
    if (!matches)
    {
        tape_cc_bail_warning(cc, "a switch on an enum with a case it doesn't have, or without one of its enumerators (-Wswitch)");
    }
}

// The integer type an enum's type (or its enumerators') is, with the handle's qualifiers; any other type as it is.
static inline uint32_t tape_cc_unenum(const TapeCC* cc, uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && type >= BUSTER_TAPE_ENUM_HANDLE ? cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner | (type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) : type;
}

// Whether a type (a pointer isn't) is an aligned view (tape_cc_aligned_view) or an array of one.
static inline bool tape_cc_is_aligned_view(const TapeCC* cc, uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].marks & BUSTER_TAPE_MARK_ALIGNED_VIEW) != 0;
}

// The scalar type an aligned view of a scalar is, with the handle's qualifiers; any other type as it is.
static inline uint32_t tape_cc_unview(const TapeCC* cc, uint32_t type)
{
    const TapeType* const entry = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const bool view = (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && (entry->marks & BUSTER_TAPE_MARK_ALIGNED_VIEW) != 0 && entry->kind == TAPE_TYPE_BASIC;
    return view ? entry->inner | (type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) : type;
}

// The alignment of an aligned view's original type, through an array of views too (#4329): the one clang gives an
// object of the view's type (its global's, a local's slot), and the one a member's offset is a multiple of or makes
// its record memory's, as clang classes records by their members' canonical types. Any other type's own alignment.
static __attribute__((noinline, cold)) uint32_t tape_cc_view_natural_align(const TapeCC* cc, uint32_t type)
{
    while (tape_cc_class(cc, type) == TAPE_CLASS_ARRAY)
    {
        type = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner;
    }
    const TapeType* const entry = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    uint32_t natural = tape_cc_align(cc, type);
    if (tape_cc_is_aligned_view(cc, type) && entry->kind == TAPE_TYPE_BASIC)
    {
        natural = tape_cc_align(cc, entry->inner);
    }
    else if (tape_cc_is_aligned_view(cc, type) && entry->kind == TAPE_TYPE_VECTOR)
    {
        natural = entry->size < 64u ? entry->size : 64u;
    }
    else if (tape_cc_is_aligned_view(cc, type))
    {
        natural = cc->types[entry->inner].align;
    }
    return natural;
}

static uint32_t tape_cc_pointer_to(TapeCC* cc, uint32_t type)
{
    uint32_t result = type + 1u;
    if ((type & BUSTER_TAPE_TYPE_DEPTH) == BUSTER_TAPE_TYPE_DEPTH)
    {
        tape_cc_bail(cc, "a pointer type more than seven levels deep");
        result = type;
    }
    return result;
}

// Whether a type is complete: anything by its entry's mark, a pointer always. The mark first, which most types have (a
// pointer's handle indexes its base type's entry, which is there to read), so that the second test is rare.
static inline bool tape_cc_type_complete(const TapeCC* cc, uint32_t type)
{
    return (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_COMPLETE) != 0 || (type & BUSTER_TAPE_TYPE_DEPTH) != 0;
}

static uint32_t tape_cc_array_of(TapeCC* cc, uint32_t element, uint64_t count, bool flexible)
{
    const uint64_t element_size = tape_cc_size(cc, element);
    const uint32_t element_align = tape_cc_align(cc, element);
    const uint32_t element_class = tape_cc_class(cc, element);
    uint32_t type = BUSTER_TAPE_T_UNSUPPORTED;
    if (element_size * count > 0x7fffffffu)
    {
        tape_cc_bail(cc, "an array too large for the path");
    }
    else if (element_class == TAPE_CLASS_FUNCTION || element_class == TAPE_CLASS_VOID || element_class == TAPE_CLASS_BITFIELD || !tape_cc_type_complete(cc, element))
    {
        // (An incomplete element, an array without its size among them, is clang's error, #3820.)
        tape_cc_bail(cc, "an array of a type that has no objects, or of an incomplete one");
    }
    else if (__builtin_expect((element_size & (element_align - 1u)) != 0, 0))
    {
        tape_cc_bail(cc, "an array element whose size is not a multiple of its alignment");
    }
    else
    {
        type = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_ARRAY, .flags = (uint8_t)(flexible ? BUSTER_TAPE_TYPE_FLEXIBLE : BUSTER_TAPE_TYPE_COMPLETE), .abi = BUSTER_TAPE_ABI_MEMORY,
                                                .marks = (uint8_t)(tape_cc_is_aligned_view(cc, element) ? BUSTER_TAPE_MARK_ALIGNED_VIEW : 0u), .size = (uint32_t)(element_size * count),
                                                .align = element_align, .inner = element, .count = (uint32_t)count },
                                element_class == TAPE_CLASS_UNSUPPORTED ? (uint32_t)TAPE_CLASS_UNSUPPORTED : (uint32_t)TAPE_CLASS_ARRAY);
    }
    return type;
}

// A string literal's element (#4591): C23's u8 literal is char8_t's, unsigned char, as clang types it; before C23, and
// for a plain literal, char. (Adjacent literals take a u8 part's: `u8"a" "b"`.)
static inline uint32_t tape_cc_string_element(const TapeCC* cc, uint32_t flags)
{
    const uint32_t unsigned_elements = (uint32_t)((flags & BUSTER_TAPE_STRING_U8) != 0) & (uint32_t)cc->request->c23;
    return BUSTER_TAPE_T_CHAR + unsigned_elements * (BUSTER_TAPE_TYPE(TAPE_BASIC_UCHAR) - BUSTER_TAPE_T_CHAR);
}


// The type `*p` has for a pointer type; an array's element for an array.
static inline uint32_t tape_cc_pointee(const TapeCC* cc, uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) != 0 ? tape_cc_unqualified(type) - 1u : cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner;
}

// Record typedefs can keep a separate layout for their alignment. Their original type index identifies the
// declaration even where the type is anonymous.
static inline uint32_t tape_record_origin(const TapeType* record, uint32_t index)
{
    return record->inner == 0 ? index : record->inner;
}

// Whether two types are compatible, as far as the path tells types apart: the same handle, or arrays and functions
// (whose records aren't shared) of the same shape, a function's parameters and result compared the same way (a
// parameter's own qualifier doesn't count, #3820). Other qualifiers count. The pairs still to compare wait
// on a stack of their own; a type deeper than it holds is called incompatible.
#define BUSTER_TAPE_COMPATIBLE_PAIRS 32u
#define BUSTER_TAPE_SIMPLE_PARAMS 16u   // a function pointer's parameters inside a type's constant (#3820)

// GNU's merge of function parameters (clang's mergeTransparentUnionType): a transparent union's parameter and one of a
// type of its members are compatible (#4243), for _Generic, __builtin_types_compatible_p and an alias's type
// (tape_cc_types_compatible_c). The member's type is compared by its handle, unqualified: the path's other compatible
// pairs (an array's, a function's) aren't a member's here, and their pair is called incompatible.
static bool tape_cc_transparent_member_of(const TapeCC* cc, uint32_t union_type, uint32_t other)
{
    const TapeType* const record = cc->types + (union_type >> BUSTER_TAPE_TYPE_SHIFT);
    bool member = false;
    if ((union_type & BUSTER_TAPE_TYPE_DEPTH) == 0 && record->kind == TAPE_TYPE_UNION && (record->marks & BUSTER_TAPE_MARK_TRANSPARENT) != 0)
    {
        for (uint32_t m = 0; m < record->count && !member; m += 1)
        {
            member = tape_cc_unqualified(cc->members[record->first + m].type) == other;
        }
    }
    return member;
}

static bool tape_cc_types_compatible_as(const TapeCC* cc, uint32_t a, uint32_t b, bool unprototyped)
{
    uint32_t xs[BUSTER_TAPE_COMPATIBLE_PAIRS];
    uint32_t ys[BUSTER_TAPE_COMPATIBLE_PAIRS];
    xs[0] = a;
    ys[0] = b;
    uint32_t pending = 1;
    bool same = true;
    while (same && pending != 0)
    {
        pending -= 1;
        const uint32_t x = xs[pending];
        const uint32_t y = ys[pending];
        if (x != y)
        {
            same = false;
            const uint32_t difference = (x ^ y) & BUSTER_TAPE_TYPE_DECORATION;
            if ((difference & ~BUSTER_TAPE_TYPE_BASE_QUALIFIERS) == 0)
            {
                const TapeType* const tx = cc->types + (x >> BUSTER_TAPE_TYPE_SHIFT);
                const TapeType* const ty = cc->types + (y >> BUSTER_TAPE_TYPE_SHIFT);
                if (tx->kind == TAPE_TYPE_ARRAY && ty->kind == TAPE_TYPE_ARRAY &&
                    (tx->count == ty->count || ((tx->flags | ty->flags) & BUSTER_TAPE_TYPE_FLEXIBLE) != 0 || ((tx->marks | ty->marks) & BUSTER_TAPE_MARK_VARIABLE) != 0))
                {
                    const uint32_t x_qualifiers = tape_cc_qualifier_bits(tx->inner, (x & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) >> 3u);
                    const uint32_t y_qualifiers = tape_cc_qualifier_bits(ty->inner, (y & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) >> 3u);
                    if (((x_qualifiers | y_qualifiers) & ~BUSTER_TAPE_TYPE_QUALIFIERS) == 0)
                    {
                        xs[pending] = tx->inner | x_qualifiers;
                        ys[pending] = ty->inner | y_qualifiers;
                        pending += 1;
                        same = true;
                    }
                }
                else if (difference == 0 && tx->kind == TAPE_TYPE_FUNCTION && ty->kind == TAPE_TYPE_FUNCTION && tx->count == ty->count &&
                         ((tx->flags ^ ty->flags) & (BUSTER_TAPE_TYPE_VARIADIC | BUSTER_TAPE_TYPE_OLD_STYLE)) == 0 &&
                         pending + 1u + tx->count <= BUSTER_TAPE_COMPATIBLE_PAIRS)
                {
                    // (Most parameters are the same handle: only the others wait on the stack.)
                    xs[pending] = tx->inner;
                    ys[pending] = ty->inner;
                    pending += tx->inner != ty->inner;
                    for (uint32_t i = 0; i < tx->count; i += 1)
                    {
                        const uint32_t px = cc->params[tx->first + i];
                        const uint32_t py = cc->params[ty->first + i];
                        // (GNU's merge of a transparent union's parameter, in C's compatibility alone: a redeclaration that
                        // relies on it gives the function the member's type, which the path doesn't, and leaves. The
                        // handles' test comes first: most parameters are the same handle.)
                        if (px != py && !(unprototyped && (tape_cc_transparent_member_of(cc, tape_cc_unqualified(px), tape_cc_unqualified(py)) ||
                                                           tape_cc_transparent_member_of(cc, tape_cc_unqualified(py), tape_cc_unqualified(px)))))
                        {
                            xs[pending] = tape_cc_unqualified(px);
                            ys[pending] = tape_cc_unqualified(py);
                            pending += 1;
                        }
                    }
                    same = true;
                }
                else if (unprototyped && difference == 0 && tx->kind == TAPE_TYPE_FUNCTION && ty->kind == TAPE_TYPE_FUNCTION && ((tx->flags ^ ty->flags) & BUSTER_TAPE_TYPE_OLD_STYLE) != 0)
                {
                    // A function without a prototype and one with (C11 6.7.6.3p15): compatible where the results are,
                    // the prototype isn't variadic and default promotions change none of its parameters (#4244). Asked
                    // by _Generic alone (tape_cc_types_compatible_c); elsewhere the two stay apart, as a typedef's
                    // redefinition must keep its type.
                    const TapeType* const old = (tx->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 ? tx : ty;
                    const TapeType* const prototype = old == tx ? ty : tx;
                    bool promoted = old->count == 0 && (prototype->flags & BUSTER_TAPE_TYPE_VARIADIC) == 0;
                    for (uint32_t i = 0; i < prototype->count && promoted; i += 1)
                    {
                        const uint32_t cls = tape_cc_class(cc, cc->params[prototype->first + i]);
                        promoted = (BUSTER_TAPE_CLASS_BIT(cls) & (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I16) |
                                                                  BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U16) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F32))) == 0;
                    }
                    if (promoted)
                    {
                        xs[pending] = tx->inner;
                        ys[pending] = ty->inner;
                        pending += 1;
                        same = true;
                    }
                }
                else if (difference == 0 && tx->kind == TAPE_TYPE_BASIC && ty->kind == TAPE_TYPE_BASIC && ((tx->marks | ty->marks) & BUSTER_TAPE_MARK_ALIGNED_VIEW) != 0)
                {
                    // A typedef's alignment isn't part of its type (#4329): an aligned view is its scalar's type, at
                    // any depth of pointers (the decorations are the same).
                    const uint32_t bx = (tx->marks & BUSTER_TAPE_MARK_ALIGNED_VIEW) != 0 ? tx->inner >> BUSTER_TAPE_TYPE_SHIFT : x >> BUSTER_TAPE_TYPE_SHIFT;
                    const uint32_t by = (ty->marks & BUSTER_TAPE_MARK_ALIGNED_VIEW) != 0 ? ty->inner >> BUSTER_TAPE_TYPE_SHIFT : y >> BUSTER_TAPE_TYPE_SHIFT;
                    same = bx == by;
                }
                else if (difference == 0 && tx->kind == TAPE_TYPE_BASIC && ty->kind == TAPE_TYPE_BASIC && ((x < BUSTER_TAPE_ENUM_HANDLE) != (y < BUSTER_TAPE_ENUM_HANDLE)))
                {
                    // An enum is compatible with its integer type (C11 6.7.2.2), and no two enums are (#3820).
                    same = (x < BUSTER_TAPE_ENUM_HANDLE ? x >> BUSTER_TAPE_TYPE_SHIFT : (tx->inner >> BUSTER_TAPE_TYPE_SHIFT)) ==
                           (y < BUSTER_TAPE_ENUM_HANDLE ? y >> BUSTER_TAPE_TYPE_SHIFT : (ty->inner >> BUSTER_TAPE_TYPE_SHIFT));
                }
                else if (difference == 0 && tx->kind == TAPE_TYPE_VECTOR && ty->kind == TAPE_TYPE_VECTOR)
                {
                    // Vectors of the same elements and size are one type, whatever typedef made the handle and
                    // whatever alignment it gave it: __m128i and __m128i_u, which _mm_loadu_si128's parameter is.
                    same = tx->size == ty->size && tape_cc_unqualified(tx->inner) == tape_cc_unqualified(ty->inner);
                }
                else if (difference == 0 && (tx->kind == TAPE_TYPE_STRUCT || tx->kind == TAPE_TYPE_UNION) && tx->kind == ty->kind)
                {
                    // Aligned aliases still name the same record. Only share a layout the path can use as one.
                    same = tx->size == ty->size && tape_record_origin(tx, x >> BUSTER_TAPE_TYPE_SHIFT) == tape_record_origin(ty, y >> BUSTER_TAPE_TYPE_SHIFT);
                }
            }
        }
    }
    return same;
}

static inline bool tape_cc_types_compatible(const TapeCC* cc, uint32_t a, uint32_t b)
{
    return tape_cc_types_compatible_as(cc, a, b, false);
}

// C's compatibility with functions without prototypes, for _Generic's associations and its choice.
static bool tape_cc_types_compatible_c(const TapeCC* cc, uint32_t a, uint32_t b)
{
    return tape_cc_types_compatible_as(cc, a, b, true);
}

// The integer type of a class, for conversions' results.
static const uint32_t tape_class_types[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_I32] = BUSTER_TAPE_T_INT,
    [TAPE_CLASS_U32] = BUSTER_TAPE_T_UINT,
    [TAPE_CLASS_I64] = BUSTER_TAPE_T_LONG,
    [TAPE_CLASS_U64] = BUSTER_TAPE_T_ULONG,
    [TAPE_CLASS_F32] = BUSTER_TAPE_T_FLOAT,
    [TAPE_CLASS_F64] = BUSTER_TAPE_T_DOUBLE,
    [TAPE_CLASS_CF32] = BUSTER_TAPE_T_CFLOAT,
    [TAPE_CLASS_CF64] = BUSTER_TAPE_T_CDOUBLE,
    [TAPE_CLASS_CF80] = BUSTER_TAPE_T_CLDOUBLE,
};

#if BUSTER_TAPE_DWARF
#include "buster/compiler/c_tape_dwarf.c"
#endif

// ---------------------------------------------------------------------------------------------------------------------
// Bindings and scopes.

// Lists a frame binding's identifier for the fortify check's scans (TapeCC's frame_idents). A list that is full overflows,
// and the scans then visit every identifier.
static __attribute__((noinline)) void tape_cc_frame_list(TapeCC* cc, uint32_t ident)
{
    if (cc->frame_count < cc->frame_capacity)
    {
        cc->frame_idents[cc->frame_count] = ident;
        cc->frame_count += 1;
    }
    else
    {
        cc->frame_overflow = true;
    }
}

#if BUSTER_TAPE_CACHE
static __attribute__((noinline, cold)) void tape_cc_mark_bind_dirty(TapeCC* cc, uint32_t ident)
{
    CTapeLaneCache* const cache = cc->lane_cache;
    if (cache != NULL)
    {
        if (__builtin_expect(cache->cc_dirty_bind_count < BUSTER_TAPE_CACHE_CC_DIRTY_MAX, 1))
        {
            cache->cc_dirty_bind_ids[cache->cc_dirty_bind_count] = ident;
            cache->cc_dirty_bind_count += 1u;
        }
        else
        {
            cache->cc_dirty_overflow = true;
        }
    }
}

static __attribute__((noinline, cold)) void tape_cc_mark_tag_dirty(TapeCC* cc, uint32_t ident)
{
    CTapeLaneCache* const cache = cc->lane_cache;
    if (cache != NULL)
    {
        if (__builtin_expect(cache->cc_dirty_tag_count < BUSTER_TAPE_CACHE_CC_DIRTY_MAX, 1))
        {
            cache->cc_dirty_tag_ids[cache->cc_dirty_tag_count] = ident;
            cache->cc_dirty_tag_count += 1u;
        }
        else
        {
            cache->cc_dirty_overflow = true;
        }
    }
}

static __attribute__((noinline, cold)) void tape_cc_mark_global_dirty(TapeCC* cc, uint32_t ident)
{
    CTapeLaneCache* const cache = cc->lane_cache;
    if (cache != NULL)
    {
        if (__builtin_expect(cache->cc_dirty_global_count < BUSTER_TAPE_CACHE_CC_DIRTY_MAX, 1))
        {
            cache->cc_dirty_global_ids[cache->cc_dirty_global_count] = ident;
            cache->cc_dirty_global_count += 1u;
        }
        else
        {
            cache->cc_dirty_overflow = true;
        }
    }
}

static __attribute__((noinline, cold)) void tape_cc_undo_snap_bind(TapeCC* cc, uint32_t ident)
{
    CTapeLaneCache* const cache = cc->lane_cache;
    if (cache != NULL)
    {
        if (cache->cc_snap_bind_undo_count < 256u)
        {
            TapeSnapCCBind* const u = cache->cc_snap_bind_undo + cache->cc_snap_bind_undo_count;
            u->id = ident;
            u->pad = 0u;
            memcpy(u->val, cc->bindings + ident, sizeof(TapeValue));
            cache->cc_snap_bind_undo_count += 1u;
        }
        else
        {
            cache->cc_snap_binds_dirty = true;
        }
    }
}

static __attribute__((noinline, cold)) void tape_cc_undo_snap_tag(TapeCC* cc, uint32_t ident)
{
    CTapeLaneCache* const cache = cc->lane_cache;
    if (cache != NULL)
    {
        if (cache->cc_snap_tag_undo_count < 64u)
        {
            cache->cc_snap_tag_undo[cache->cc_snap_tag_undo_count] = (TapeSnapCCTag){
                .id = ident,
                .tag = cc->tags[ident],
                .mark = cc->tag_marks[ident],
            };
            cache->cc_snap_tag_undo_count += 1u;
        }
        else
        {
            cache->cc_snap_tags_dirty = true;
        }
    }
}

static __attribute__((noinline, cold)) void tape_cc_undo_snap_global(TapeCC* cc, uint32_t ident)
{
    CTapeLaneCache* const cache = cc->lane_cache;
    if (cache != NULL)
    {
        if (cache->cc_snap_global_undo_count < 64u)
        {
            cache->cc_snap_global_undo[cache->cc_snap_global_undo_count] = (TapeSnapCCGlobal){
                .id = ident,
                .sym = cc->globals[ident],
            };
            cache->cc_snap_global_undo_count += 1u;
        }
        else
        {
            cache->cc_snap_globals_dirty = true;
        }
    }
}
static __attribute__((noinline, cold)) void tape_cc_bind_cache_hook(TapeCC* cc, uint32_t ident, TapeValue value)
{
    if (cc->bindings[ident].kind == TAPE_VALUE_NONE)
    {
        tape_cc_mark_bind_dirty(cc, ident);
    }
    else
    {
        tape_cc_undo_snap_bind(cc, ident);
    }
#if !BUSTER_TAPE_VARIANT
    if (__builtin_expect(value.kind == TAPE_VALUE_TYPEDEF, 0))
    {
        const TapeIdents* const names = cc->tape->names;
        const uint32_t th = tape_ident_slot_hash(names, names->slots + names->slot_of[ident]);
        const uint32_t b0 = th & 4095u;
        const uint32_t b1 = (th >> 12) & 4095u;
        cc->typedef_bloom[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
        cc->typedef_bloom[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
    }
#else
    (void)value;
#endif
}

static __attribute__((noinline, cold)) void tape_cc_bind_tag_cache_hook(TapeCC* cc, uint32_t ident)
{
    if (cc->tags[ident] == 0u)
    {
        tape_cc_mark_tag_dirty(cc, ident);
    }
    else
    {
        tape_cc_undo_snap_tag(cc, ident);
    }
}
#endif

static inline void tape_cc_bind(TapeCC* cc, uint32_t ident, TapeValue value)
{
    if (cc->scope_depth != 0)
    {
        if (cc->undo_count < cc->undo_capacity)
        {
            cc->undo[cc->undo_count] = (TapeUndo){ .ident = ident, .value = cc->bindings[ident] };
            BUSTER_TAPE_WALL_BIND(cc, ident, cc->undo_count);
            cc->undo_count += 1;
        }
        else
        {
            tape_cc_bail(cc, "the scopes' undo records are full");
        }
    }
#if BUSTER_TAPE_CACHE
    else if (__builtin_expect(cc->lane_cache != NULL, 0))
    {
        tape_cc_bind_cache_hook(cc, ident, value);
    }
#endif
    cc->bindings[ident] = value;
    if (value.kind == TAPE_VALUE_IND_SLOT || (value.kind == TAPE_VALUE_LOCAL && value.reg == TAPE_RBP))
    {
        tape_cc_frame_list(cc, ident);
    }
}

static void tape_cc_bind_tag(TapeCC* cc, uint32_t ident, uint32_t type)
{
    // The binding's undo index plus 1 (0 at file scope): a scope holds the binding when this reaches its mark.
    uint32_t made = 0;
    if (cc->scope_depth != 0)
    {
        if (cc->undo_count < cc->undo_capacity)
        {
            cc->undo[cc->undo_count] = (TapeUndo){ .ident = ident | 0x80000000u, .tag = cc->tags[ident], .tag_mark = cc->tag_marks[ident] };
#if BUSTER_TAPE_DWARF
            // (The enum the tag named before goes with it: a tag's undo record has no value of its own.)
            cc->undo[cc->undo_count].value.sym = tape_dwarf_tag_enum(cc->dwarf, ident);
#endif
            cc->undo_count += 1;
            made = cc->undo_count;
        }
        else
        {
            tape_cc_bail(cc, "the scopes' undo records are full");
        }
    }
#if BUSTER_TAPE_CACHE
    else if (__builtin_expect(cc->lane_cache != NULL, 0))
    {
        tape_cc_bind_tag_cache_hook(cc, ident);
    }
#endif
    cc->tags[ident] = type;
    cc->tag_marks[ident] = made;
#if BUSTER_TAPE_DWARF
    tape_dwarf_tag_enum_set(cc->dwarf, ident, 0);
#endif
}

static void tape_cc_scope_close(TapeCC* cc, uint32_t mark)
{
    uint32_t count = cc->undo_count;
    while (count > mark)
    {
        count -= 1;
        const TapeUndo* const undo = cc->undo + count;
        if ((undo->ident & 0x80000000u) != 0)
        {
            cc->tags[undo->ident & 0x7fffffffu] = undo->tag;
            cc->tag_marks[undo->ident & 0x7fffffffu] = undo->tag_mark;
#if BUSTER_TAPE_DWARF
            tape_dwarf_tag_enum_set(cc->dwarf, undo->ident & 0x7fffffffu, undo->value.sym);
#endif
        }
        else
        {
            // A home's declaration leaves scope: its register is free for the next (#3820, BUSTER_TAPE_HOME_TAKE). A
            // local of the frame clears RBP's bit, which no home has.
            const TapeValue* const gone = cc->bindings + undo->ident;
            cc->home_held &= ~((uint32_t)(gone->kind == TAPE_VALUE_LOCAL) << (gone->reg & 31u));
            BUSTER_TAPE_WALL_UNBIND(cc, undo->ident, count);
            cc->bindings[undo->ident] = undo->value;
        }
    }
    cc->undo_count = mark;
    if (__builtin_expect(mark < cc->aligned_init_undo, 0))
    {
        // The over-aligned locals whose bindings went leave (tape_cc_overaligned_local); the innermost left is the mark's.
        while (cc->aligned_local_count != 0 && mark < cc->aligned_locals[cc->aligned_local_count - 1u].undo)
        {
            cc->aligned_local_count -= 1;
        }
        cc->aligned_init_undo = cc->aligned_local_count != 0 ? cc->aligned_locals[cc->aligned_local_count - 1u].undo : 0u;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Members.

static inline uint32_t tape_cc_member_hash(uint32_t record, uint32_t name)
{
    return (uint32_t)_mm_crc32_u32(record * 0x9e3779b1u, name);
}

#define BUSTER_TAPE_MEMBER_BUCKETS_MAX (UINT32_C(1) << 20)
#define BUSTER_TAPE_MEMBER_BUCKETS_FIRST (UINT32_C(1) << 8)

// The member bucket table doubled into its other span.
static __attribute__((noinline)) bool tape_cc_member_grow(TapeCC* cc)
{
    const uint32_t old_capacity = cc->member_bucket_mask + 1u;
    const bool ok = old_capacity < BUSTER_TAPE_MEMBER_BUCKETS_MAX;
    if (ok)
    {
        const uint32_t step = (cc->arena->spans == NULL && cc->arena->huge && old_capacity >= 4096u && old_capacity * 4u <= BUSTER_TAPE_MEMBER_BUCKETS_MAX) ? 4u : 2u;
        const uint32_t new_capacity = old_capacity * step;
        const uint32_t mask = new_capacity - 1u;
        const TapeMemberBucket* const old_buckets = cc->member_buckets;
        const uint32_t* const old_indexes = cc->member_indexes;
        TapeMemberBucket* buckets = NULL;
        uint32_t* indexes = NULL;
        bool fresh_buckets = false;
        bool fresh_indexes = false;
        if (cc->arena->spans == NULL && cc->arena->huge && cc->arena->huge_way != BUSTER_TAPE_HUGE_NONE && new_capacity >= 16384u)
        {
            buckets = (TapeMemberBucket*)tape_arena_span_huge(cc->arena, (uint64_t)new_capacity * sizeof(TapeMemberBucket));
            fresh_buckets = buckets != NULL;
        }
        if (cc->arena->spans == NULL && cc->arena->huge && cc->arena->huge_way != BUSTER_TAPE_HUGE_NONE && new_capacity >= 65536u)
        {
            indexes = (uint32_t*)tape_arena_span_huge(cc->arena, (uint64_t)new_capacity * 16u);
            fresh_indexes = indexes != NULL;
        }
        if (!fresh_buckets)
        {
            buckets = cc->member_buckets_other;
            if (old_capacity >= 8192u && cc->arena->spans == NULL && cc->arena->huge_way != BUSTER_TAPE_HUGE_NONE &&
                (((uintptr_t)buckets) & (BUSTER_TAPE_HUGE_PAGE - 1u)) == 0)
            {
                const uint64_t used_bytes = (uint64_t)cc->member_buckets_other_used * sizeof(TapeMemberBucket);
                const uint64_t grow_bytes = ((uint64_t)new_capacity * sizeof(TapeMemberBucket) + BUSTER_TAPE_HUGE_PAGE - 1u) & ~(BUSTER_TAPE_HUGE_PAGE - 1u);
                if (used_bytes == 0)
                {
                    (void)tape_huge_span(buckets, grow_bytes, tape_arena_huge_way(cc->arena));
                }
                else
                {
                    tape_arena_promote_huge_tail(cc->arena, buckets, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * sizeof(TapeMemberBucket), used_bytes);
                }
            }
            if (cc->member_buckets_other_used != 0)
            {
                memset(buckets, 0, (uint64_t)cc->member_buckets_other_used * sizeof(TapeMemberBucket));
            }
        }
        if (!fresh_indexes)
        {
            indexes = cc->member_indexes_other;
            if (old_capacity >= 32768u && cc->arena->spans == NULL && cc->arena->huge_way != BUSTER_TAPE_HUGE_NONE &&
                (((uintptr_t)indexes) & (BUSTER_TAPE_HUGE_PAGE - 1u)) == 0)
            {
                const uint64_t used_idx = (uint64_t)cc->member_buckets_other_used * 16u;
                const uint64_t grow_idx = ((uint64_t)new_capacity * 16u + BUSTER_TAPE_HUGE_PAGE - 1u) & ~(BUSTER_TAPE_HUGE_PAGE - 1u);
                if (used_idx == 0)
                {
                    (void)tape_huge_span(indexes, grow_idx, tape_arena_huge_way(cc->arena));
                }
                else
                {
                    tape_arena_promote_huge_tail(cc->arena, indexes, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * 16u, used_idx);
                }
            }
        }
        for (uint32_t i = 0; i < old_capacity; i += 1)
        {
            const TapeMemberBucket* const ob = old_buckets + i;
            for (uint32_t k = 0; k < 4u; k += 1)
            {
                const uint64_t key = ob->keys[k];
                if (key != 0)
                {
                    uint32_t at = tape_cc_member_hash((uint32_t)key, (uint32_t)(key >> 32)) & mask;
                    bool placed = false;
                    while (!placed)
                    {
                        TapeMemberBucket* const nb = buckets + at;
                        for (uint32_t w = 0; w < 4u && !placed; w += 1)
                        {
                            if (nb->keys[w] == 0)
                            {
                                nb->keys[w] = key;
                                nb->vals[w] = ob->vals[k];
                                indexes[(uint64_t)at * 4u + w] = old_indexes[(uint64_t)i * 4u + k];
                                placed = true;
                            }
                        }
                        at = (at + 1u) & mask;
                    }
                }
            }
        }
        if (!fresh_buckets)
        {
            if (cc->member_buckets_spare != NULL)
            {
                cc->member_buckets_other = cc->member_buckets_spare;
                cc->member_buckets_other_used = 0;
                cc->member_buckets_spare = NULL;
            }
            else
            {
                cc->member_buckets_other = cc->member_buckets;
                cc->member_buckets_other_used = old_capacity;
            }
        }
        if (!fresh_indexes)
        {
            if (cc->member_indexes_spare != NULL)
            {
                cc->member_indexes_other = cc->member_indexes_spare;
                cc->member_indexes_spare = NULL;
            }
            else
            {
                cc->member_indexes_other = cc->member_indexes;
            }
        }
        cc->member_buckets = buckets;
        cc->member_indexes = indexes;
        cc->member_bucket_mask = mask;
    }
    return ok;
}

// Bit 31 of TapeMemberBucket.offsets[w] precomputes whether accessing this member through its owning record is
// underaligned (record_align < natural || (offset & (natural - 1)) != 0), eliminating two random cc->types[] loads
// per member access in tape_cc_member (#3743). Valid record sizes are <= 0x7fffffffu.
#define BUSTER_TAPE_MEMBER_UNDERALIGNED 0x80000000u
#define BUSTER_TAPE_MEMBER_OFFSET_MASK  0x7fffffffu

static inline uint32_t tape_cc_member_natural_align(const TapeCC* cc, uint32_t member_type)
{
    const uint32_t base_align = cc->types[member_type >> BUSTER_TAPE_TYPE_SHIFT].align;
    const uint32_t pointer = (uint32_t)((member_type & BUSTER_TAPE_TYPE_DEPTH) != 0u);
    return base_align + pointer * (8u - base_align);
}

// index: the member's index in its record, or for a member of an anonymous member the index of that anonymous member (#4387).
static void tape_cc_member_insert(TapeCC* cc, uint32_t record, uint32_t name, uint32_t type, uint32_t offset, uint32_t index)
{
    if ((cc->member_slot_count + 1u) * 2u > (cc->member_bucket_mask + 1u) * 4u && !tape_cc_member_grow(cc))
    {
        tape_cc_bail(cc, "the member table is full");
    }
    else
    {
        const uint32_t mask = cc->member_bucket_mask;
        const uint64_t key = (uint64_t)record | ((uint64_t)name << 32);
        uint32_t at = tape_cc_member_hash(record, name) & mask;
        TapeMemberBucket* target_bucket = NULL;
        uint32_t target_at = 0;
        uint32_t target_way = 0;
        bool duplicate = false;
        while (target_bucket == NULL && !duplicate)
        {
            TapeMemberBucket* const b = cc->member_buckets + at;
            for (uint32_t w = 0; w < 4u && target_bucket == NULL && !duplicate; w += 1)
            {
                if (b->keys[w] == key)
                {
                    duplicate = true;
                }
                else if (b->keys[w] == 0)
                {
                    target_bucket = b;
                    target_at = at;
                    target_way = w;
                }
            }
            at = (at + 1u) & mask;
        }
        if (duplicate)
        {
            // The name again, directly or through an anonymous record: clang's duplicate member (#3820).
            tape_cc_bail(cc, "a record with two members of one name");
        }
        else
        {
            const uint32_t natural = tape_cc_member_natural_align(cc, type);
            const uint32_t under = (offset & (natural - 1u)) != 0u ? BUSTER_TAPE_MEMBER_UNDERALIGNED : 0u;
            cc->member_slot_count += 1;
            target_bucket->keys[target_way] = key;
            target_bucket->vals[target_way] = (uint64_t)type | ((uint64_t)(offset | under) << 32);
            cc->member_indexes[(uint64_t)target_at * 4u + target_way] = index;
        }
    }
}

static __attribute__((noinline, cold)) uint64_t tape_cc_member_find_slow(const TapeCC* cc, uint32_t at, uint64_t key)
{
    const uint32_t mask = cc->member_bucket_mask;
    const TapeMemberBucket* b = cc->member_buckets + at;
    uint64_t result = 0;
    bool searching = (b->keys[0] != 0) & (b->keys[1] != 0) & (b->keys[2] != 0) & (b->keys[3] != 0);
    const __m128i kv = _mm_set1_epi64x((long long)key);
    while (searching)
    {
        at = (at + 1u) & mask;
        b = cc->member_buckets + at;
        const __m128i eq0 = _mm_cmpeq_epi64(kv, _mm_load_si128((const __m128i*)b->keys));
        const __m128i eq1 = _mm_cmpeq_epi64(kv, _mm_load_si128((const __m128i*)(b->keys + 2)));
        const uint32_t hit = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_packs_epi32(eq0, eq1)));
        if (hit != 0)
        {
            const uint32_t w = (uint32_t)_tzcnt_u32(hit);
            result = b->vals[w];
            searching = false;
        }
        else if ((b->keys[0] == 0) | (b->keys[1] == 0) | (b->keys[2] == 0) | (b->keys[3] == 0))
        {
            searching = false;
        }
    }
    return result;
}

// A record's member's index in the record by name (#4387): a direct member's own, or the index of the anonymous member
// that holds it. UINT32_MAX when the record has no member of the name. Probes as tape_cc_member_find does.
static inline uint32_t tape_cc_member_index_of(const TapeCC* cc, uint32_t record, uint32_t name)
{
    const uint32_t mask = cc->member_bucket_mask;
    uint32_t at = tape_cc_member_hash(record, name) & mask;
    const uint64_t key = (uint64_t)record | ((uint64_t)name << 32);
    const __m128i kv = _mm_set1_epi64x((long long)key);
    uint32_t result = UINT32_MAX;
    bool probing = true;
    while (probing)
    {
        const TapeMemberBucket* const b = cc->member_buckets + at;
        const __m128i eq0 = _mm_cmpeq_epi64(kv, _mm_load_si128((const __m128i*)b->keys));
        const __m128i eq1 = _mm_cmpeq_epi64(kv, _mm_load_si128((const __m128i*)(b->keys + 2)));
        const uint32_t hit = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_packs_epi32(eq0, eq1)));
        if (hit != 0)
        {
            result = cc->member_indexes[(uint64_t)at * 4u + _tzcnt_u32(hit)];
            probing = false;
        }
        else if (b->keys[3] == 0)
        {
            probing = false;
        }
        else
        {
            at = (at + 1u) & mask;
        }
    }
    return result;
}

// A record's member by name: returns packed ((uint64_t)(offset | underaligned) << 32 | type), or 0 when absent.
// 4-way 64-byte cache-line bucket probed with pure 128-bit XMM vpcmpeqq+vpackssdw+vmovmskps (4 uops, zero kmovd,
// zero YMM/ZMM vzerouppers) and single 64-bit vals[w] load (#4640).
static inline __attribute__((always_inline)) uint64_t tape_cc_member_find(const TapeCC* cc, uint32_t record, uint32_t name)
{
    const uint32_t at = tape_cc_member_hash(record, name) & cc->member_bucket_mask;
    const TapeMemberBucket* const b = cc->member_buckets + at;
    const uint64_t key = (uint64_t)record | ((uint64_t)name << 32);
    const __m128i kv = _mm_set1_epi64x((long long)key);
    const __m128i eq0 = _mm_cmpeq_epi64(kv, _mm_load_si128((const __m128i*)b->keys));
    const __m128i eq1 = _mm_cmpeq_epi64(kv, _mm_load_si128((const __m128i*)(b->keys + 2)));
    const uint32_t hit = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_packs_epi32(eq0, eq1)));
    uint64_t result;
    if (__builtin_expect(hit != 0, 1))
    {
        result = b->vals[(uint32_t)_tzcnt_u32(hit)];
    }
    else
    {
        result = tape_cc_member_find_slow(cc, at, key);
    }
    return result;
}

static __attribute__((noinline, cold)) void tape_cc_member_set_offset(TapeCC* cc, uint32_t record, uint32_t name, uint32_t offset)
{
    tape_cc_note_members_mutated(cc);
    const uint32_t mask = cc->member_bucket_mask;
    uint32_t at = tape_cc_member_hash(record, name) & mask;
    const uint64_t key = (uint64_t)record | ((uint64_t)name << 32);
    const __m128i kv = _mm_set1_epi64x((long long)key);
    bool probing = true;
    while (probing)
    {
        TapeMemberBucket* const b = cc->member_buckets + at;
        const __m128i eq0 = _mm_cmpeq_epi64(kv, _mm_load_si128((const __m128i*)b->keys));
        const __m128i eq1 = _mm_cmpeq_epi64(kv, _mm_load_si128((const __m128i*)(b->keys + 2)));
        const uint32_t hit = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_packs_epi32(eq0, eq1)));
        if (hit != 0)
        {
            const uint32_t w = (uint32_t)_tzcnt_u32(hit);
            const uint32_t mtype = (uint32_t)b->vals[w];
            const uint32_t natural = tape_cc_member_natural_align(cc, mtype);
            const uint32_t under = (offset & (natural - 1u)) != 0u ? BUSTER_TAPE_MEMBER_UNDERALIGNED : 0u;
            b->vals[w] = (uint64_t)mtype | ((uint64_t)(offset | under) << 32);
            probing = false;
        }
        else if (b->keys[3] == 0)
        {
            probing = false;
        }
        else
        {
            at = (at + 1u) & mask;
        }
    }
}

// Recompute BUSTER_TAPE_MEMBER_UNDERALIGNED on all keyed members of a packed, #pragma pack, anonymous-bearing, or
// aligned-view record once its final alignment is known (zero recursion: explicit stack of depth 8).
static __attribute__((noinline, cold)) void tape_cc_member_mark_underaligned(TapeCC* cc, uint32_t record, uint32_t record_align, const TapeMember* members, uint32_t count)
{
    tape_cc_note_members_mutated(cc);
    const TapeMember* stack_members[9];
    uint32_t stack_counts[9];
    uint32_t stack_next[9];
    uint32_t depth = 0;
    stack_members[0] = members;
    stack_counts[0] = count;
    stack_next[0] = 0;
    const uint32_t mask = cc->member_bucket_mask;
    bool running = true;
    while (running)
    {
        if (stack_next[depth] >= stack_counts[depth])
        {
            running = depth != 0;
            depth -= running;
        }
        else
        {
            const TapeMember* const member = stack_members[depth] + stack_next[depth];
            stack_next[depth] += 1u;
            if (member->name != 0)
            {
                const uint64_t key = (uint64_t)record | ((uint64_t)member->name << 32);
                const __m128i kv = _mm_set1_epi64x((long long)key);
                uint32_t at = tape_cc_member_hash(record, member->name) & mask;
                bool probing = true;
                while (probing)
                {
                    TapeMemberBucket* const b = cc->member_buckets + at;
                    const __m128i eq0 = _mm_cmpeq_epi64(kv, _mm_load_si128((const __m128i*)b->keys));
                    const __m128i eq1 = _mm_cmpeq_epi64(kv, _mm_load_si128((const __m128i*)(b->keys + 2)));
                    const uint32_t hit = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_packs_epi32(eq0, eq1)));
                    if (hit != 0)
                    {
                        const uint32_t w = (uint32_t)_tzcnt_u32(hit);
                        const uint64_t val = b->vals[w];
                        const uint32_t mtype = (uint32_t)val;
                        const uint32_t off = (uint32_t)(val >> 32) & BUSTER_TAPE_MEMBER_OFFSET_MASK;
                        const uint32_t natural = tape_cc_member_natural_align(cc, mtype);
                        const uint32_t under = (record_align < natural || (off & (natural - 1u)) != 0u) ? BUSTER_TAPE_MEMBER_UNDERALIGNED : 0u;
                        b->vals[w] = (uint64_t)mtype | ((uint64_t)(off | under) << 32);
                        probing = false;
                    }
                    else if ((b->keys[0] == 0) | (b->keys[1] == 0) | (b->keys[2] == 0) | (b->keys[3] == 0))
                    {
                        probing = false;
                    }
                    else
                    {
                        at = (at + 1u) & mask;
                    }
                }
            }
            else if (tape_cc_class(cc, member->type) == TAPE_CLASS_RECORD && depth + 1u < 9u)
            {
                const TapeType* const anon = cc->types + (member->type >> BUSTER_TAPE_TYPE_SHIFT);
                depth += 1u;
                stack_members[depth] = cc->members + anon->first;
                stack_counts[depth] = anon->count;
                stack_next[depth] = 0;
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Attributes.

#define BUSTER_TAPE_ATTR_PACKED    0x0001u
#define BUSTER_TAPE_ATTR_NORETURN  0x0002u
#define BUSTER_TAPE_ATTR_WEAK      0x0004u
#define BUSTER_TAPE_ATTR_HIDDEN    0x0008u
#define BUSTER_TAPE_ATTR_PROTECTED 0x0080u
#define BUSTER_TAPE_ATTR_USED      0x0010u
#define BUSTER_TAPE_ATTR_MODE      0x0020u // a mode attribute: fine only on a type the path refuses anyway
#define BUSTER_TAPE_ATTR_NORETURN_SPEC 0x0040u // the _Noreturn keyword, which requires a function declaration
#define BUSTER_TAPE_ATTR_NODEBUG   0x0400u // a static function's body waits for its first use (tape_cc_defer)
#define BUSTER_TAPE_ATTR_PLACED    0x0100u // section, constructor or destructor: TapeAttributes.section, .constructor and
                                           // .destructor say which (tape_cc_placed, #4252)
#define BUSTER_TAPE_ATTR_TRANSPARENT 0x0200u // transparent_union: a parameter of the union's type takes its first member's
#define BUSTER_TAPE_ATTR_PURE      0x0800u // const or pure: a call has no effect, and a discarded one is -Wunused-value's (#3820)
#define BUSTER_TAPE_ATTR_MUST_USE  0x1000u // warn_unused_result: a discarded call is -Wunused-result's (#3820)
#define BUSTER_TAPE_ATTR_ALIGNAS   0x2000u // _Alignas, a variable's or a member's alone (#3820)
#define BUSTER_TAPE_ATTR_DEPRECATED 0x4000u // deprecated or unavailable: a function's call, an enumerator, leave (#3820)
#define BUSTER_TAPE_ATTR_DECLARATION 0x8000u // an attribute a type doesn't take, which a type name's leave for (#3820)
#define BUSTER_TAPE_ATTR_TARGET     0x10000u // a function's target may override the command line's instruction set
#define BUSTER_TAPE_ATTR_VISIBILITY 0x20000u // a visibility attribute, default's too: a later declaration's must match (#3820)
#define BUSTER_TAPE_ATTR_ALWAYS_INLINE 0x40000u // always_inline and flatten: what clang's check of target features looks
#define BUSTER_TAPE_ATTR_FLATTEN    0x80000u //   at (BUSTER_TAPE_TARGET_*, #3820)
#define BUSTER_TAPE_ATTR_CLEANUP    0x100000u // cleanup(f): an automatic variable's (c_tape_cleanup.c, #3817)
#define BUSTER_TAPE_ATTR_CLEANUP_TAKEN 0x200000u // the specifiers' cleanup was placed at their first variable
// The attributes clang takes on some declarations alone and ignores elsewhere with -Wignored-attributes (#4344,
// tape_cc_attribute_subject): a function's alone (noinline, cold, hot, leaf, returns_twice, no_instrument_function,
// nonnull, and malloc and artificial, which also look at the function), a function's or a pointer to one's (nothrow,
// format), and a character array's (nonstring).
#define BUSTER_TAPE_ATTR_FUNCTION   0x400000u
#define BUSTER_TAPE_ATTR_FUNCTION_LIKE 0x800000u
#define BUSTER_TAPE_ATTR_MALLOC     0x1000000u // a function's result must be a pointer
#define BUSTER_TAPE_ATTR_ARTIFICIAL 0x2000000u // the function must be inline
#define BUSTER_TAPE_ATTR_NONSTRING  0x4000000u
// What a declaration's attributes ask of the declaration itself that clang refuses otherwise (tape_cc_attribute_refusals,
// #4351): hot beside cold; error, warning, alloc_size, alloc_align and format_arg on anything but a function;
// unavailable there too, whose use is clang's error where the path asks only a function's call; and the parameters
// alloc_size, alloc_align and format_arg name (TapeRareAttributes.integer_params and string_params).
#define BUSTER_TAPE_ATTR_HOT        0x8000000u
#define BUSTER_TAPE_ATTR_COLD       0x10000000u
#define BUSTER_TAPE_ATTR_FUNCTION_ALONE 0x20000000u
#define BUSTER_TAPE_ATTR_UNAVAILABLE 0x40000000u
#define BUSTER_TAPE_ATTR_PARAMETERS 0x80000000u
#define BUSTER_TAPE_ATTR_REFUSED (BUSTER_TAPE_ATTR_HOT | BUSTER_TAPE_ATTR_COLD | BUSTER_TAPE_ATTR_FUNCTION_ALONE | BUSTER_TAPE_ATTR_UNAVAILABLE | \
                                  BUSTER_TAPE_ATTR_PARAMETERS)
_Static_assert((BUSTER_TAPE_ATTR_PACKED | BUSTER_TAPE_ATTR_NORETURN | BUSTER_TAPE_ATTR_WEAK | BUSTER_TAPE_ATTR_HIDDEN | BUSTER_TAPE_ATTR_PROTECTED |
                BUSTER_TAPE_ATTR_USED | BUSTER_TAPE_ATTR_MODE | BUSTER_TAPE_ATTR_NORETURN_SPEC | BUSTER_TAPE_ATTR_NODEBUG | BUSTER_TAPE_ATTR_PLACED |
                BUSTER_TAPE_ATTR_TRANSPARENT | BUSTER_TAPE_ATTR_PURE | BUSTER_TAPE_ATTR_MUST_USE | BUSTER_TAPE_ATTR_ALIGNAS |
                BUSTER_TAPE_ATTR_DEPRECATED | BUSTER_TAPE_ATTR_DECLARATION | BUSTER_TAPE_ATTR_TARGET | BUSTER_TAPE_ATTR_VISIBILITY |
                BUSTER_TAPE_ATTR_ALWAYS_INLINE | BUSTER_TAPE_ATTR_FLATTEN | BUSTER_TAPE_ATTR_CLEANUP | BUSTER_TAPE_ATTR_CLEANUP_TAKEN |
                BUSTER_TAPE_ATTR_FUNCTION | BUSTER_TAPE_ATTR_FUNCTION_LIKE | BUSTER_TAPE_ATTR_MALLOC | BUSTER_TAPE_ATTR_ARTIFICIAL | BUSTER_TAPE_ATTR_NONSTRING |
                BUSTER_TAPE_ATTR_HOT | BUSTER_TAPE_ATTR_COLD | BUSTER_TAPE_ATTR_FUNCTION_ALONE | BUSTER_TAPE_ATTR_UNAVAILABLE | BUSTER_TAPE_ATTR_PARAMETERS) ==
                   (BUSTER_TAPE_ATTR_PACKED + BUSTER_TAPE_ATTR_NORETURN + BUSTER_TAPE_ATTR_WEAK + BUSTER_TAPE_ATTR_HIDDEN +
                    BUSTER_TAPE_ATTR_PROTECTED + BUSTER_TAPE_ATTR_USED + BUSTER_TAPE_ATTR_MODE + BUSTER_TAPE_ATTR_NORETURN_SPEC +
                    BUSTER_TAPE_ATTR_NODEBUG + BUSTER_TAPE_ATTR_PLACED + BUSTER_TAPE_ATTR_TRANSPARENT + BUSTER_TAPE_ATTR_PURE + BUSTER_TAPE_ATTR_MUST_USE +
                    BUSTER_TAPE_ATTR_ALIGNAS + BUSTER_TAPE_ATTR_DEPRECATED + BUSTER_TAPE_ATTR_DECLARATION + BUSTER_TAPE_ATTR_TARGET + BUSTER_TAPE_ATTR_VISIBILITY +
                    BUSTER_TAPE_ATTR_ALWAYS_INLINE + BUSTER_TAPE_ATTR_FLATTEN + BUSTER_TAPE_ATTR_CLEANUP + BUSTER_TAPE_ATTR_CLEANUP_TAKEN +
                    BUSTER_TAPE_ATTR_FUNCTION + BUSTER_TAPE_ATTR_FUNCTION_LIKE + BUSTER_TAPE_ATTR_MALLOC + BUSTER_TAPE_ATTR_ARTIFICIAL + BUSTER_TAPE_ATTR_NONSTRING +
                    BUSTER_TAPE_ATTR_HOT + BUSTER_TAPE_ATTR_COLD + BUSTER_TAPE_ATTR_FUNCTION_ALONE + BUSTER_TAPE_ATTR_UNAVAILABLE + BUSTER_TAPE_ATTR_PARAMETERS),
               "each attribute flag has a bit of its own (two branches once gave two of them one)");

// TapeAttributes.alias's bit for a weakref attribute (#4245): the name, the first that a weakref's or an alias's string
// gives, is then the symbol the declared name stands for (tape_cc_weakref), not another name of a defined one.
#define BUSTER_TAPE_ALIAS_WEAKREF 0x80000000u

// TapeAttributes.mode's bits for a vector_size attribute and a transparent_union one, so that a declaration's one test
// of its mode finds them all; a vector_size's bytes are in its bits from BUSTER_TAPE_MODE_VECTOR_SHIFT.
#define BUSTER_TAPE_MODE_VECTOR 0x100u
#define BUSTER_TAPE_MODE_TRANSPARENT 0x200u
#define BUSTER_TAPE_MODE_FLOAT 0x400u // a floating or complex mode (SF, DC, ...): a floating type's alone (#4351)
// ext_vector_type's (#4252, ir_simd_model_test.c's, in main_unit_backend.c), with BUSTER_TAPE_MODE_VECTOR: its bits from
// BUSTER_TAPE_MODE_VECTOR_SHIFT are its elements' count, not bytes.
#define BUSTER_TAPE_MODE_EXT_VECTOR 0x800u
#define BUSTER_TAPE_MODE_VECTOR_SHIFT 16u

typedef struct TapeAttributes TapeAttributes;
struct TapeAttributes
{
    uint32_t flags;
    uint32_t aligned;          // 0, or the alignment asked
    uint32_t asm_name;         // 0, or an asm label's name (TapeCompiled.names)
    uint32_t mode;             // 0, or a mode attribute's size in bytes (0xff: a mode the path has no type for), and
                               // BUSTER_TAPE_MODE_*
    uint32_t alias;            // 0, or the symbol's name an alias attribute gives (TapeCompiled.names), with
                               // BUSTER_TAPE_ALIAS_WEAKREF where a weakref attribute was read too
    uint32_t format;           // 0, or a format attribute's kind | its string's index << 8 | first data argument's << 16
                               // (0xff: none), the indices from 0 (#3820)
    uint32_t nonnull;          // the parameters a nonnull attribute names, a bit each from 0 (all: every pointer's), #3820
    uint32_t format_args;      // 0, or a format attribute's string index | its first data argument's << 16, as written,
                               // any archetype's: the declared function's parameters must have them (#4343)
    uint32_t target;           // 0, or a target attribute's features as the driver read its string (BUSTER_TAPE_TARGET_FEATURES)
    uint32_t target_string;    // and that string's index (Tape.strings) from 1
    uint32_t rare;             // 0, or the index from 1 of the attributes' rarer record (TapeRareAttributes, #4252):
                               // format_arg's, alloc_size's and alloc_align's parameters, a section, a constructor's or
                               // a destructor's priority, no_builtin
};
_Static_assert(sizeof(TapeAttributes) == 44u, "TapeAttributes stays 44 bytes, and TapeSpec 64 (#4252)");

typedef enum TapeAttributeAction
{
    TAPE_ATTRIBUTE_IGNORE,
    TAPE_ATTRIBUTE_PACKED,
    TAPE_ATTRIBUTE_ALIGNED,
    TAPE_ATTRIBUTE_NORETURN,
    TAPE_ATTRIBUTE_WEAK,
    TAPE_ATTRIBUTE_VISIBILITY,
    TAPE_ATTRIBUTE_USED,
    TAPE_ATTRIBUTE_MODE,
    TAPE_ATTRIBUTE_FALLTHROUGH,
    TAPE_ATTRIBUTE_NODEBUG,
    TAPE_ATTRIBUTE_VECTOR_SIZE,
    TAPE_ATTRIBUTE_SECTION,
    TAPE_ATTRIBUTE_TRANSPARENT_UNION,
    TAPE_ATTRIBUTE_ALIAS,
    TAPE_ATTRIBUTE_PURE,
    TAPE_ATTRIBUTE_MUST_USE,
    TAPE_ATTRIBUTE_DEPRECATED,
    TAPE_ATTRIBUTE_FORMAT,
    TAPE_ATTRIBUTE_NONNULL,
    TAPE_ATTRIBUTE_TARGET,
    TAPE_ATTRIBUTE_ALWAYS_INLINE,
    TAPE_ATTRIBUTE_FLATTEN,
    TAPE_ATTRIBUTE_CLEANUP,
    TAPE_ATTRIBUTE_FUNCTION,   // ignored, but a function's alone (BUSTER_TAPE_ATTR_FUNCTION, #4344)
    TAPE_ATTRIBUTE_NOTHROW,
    TAPE_ATTRIBUTE_MALLOC,
    TAPE_ATTRIBUTE_ARTIFICIAL,
    TAPE_ATTRIBUTE_NONSTRING,
    TAPE_ATTRIBUTE_TYPE,       // a type's attribute the path has nothing to do for (may_alias, cdecl), #3820
    TAPE_ATTRIBUTE_RETURNS_NONNULL, // its calls compared with null or as truths, which the path doesn't follow (#4730)
    // (#4351: attributes whose arguments or subject clang checks, each ignored otherwise.)
    TAPE_ATTRIBUTE_BARE,       // one that takes no arguments (unused, noescape, ...)
    TAPE_ATTRIBUTE_HOT,        // hot and cold: a function's alone (BUSTER_TAPE_ATTR_FUNCTION), and not together
    TAPE_ATTRIBUTE_COLD,
    TAPE_ATTRIBUTE_DIAGNOSE,   // error and warning: a function's alone, clang's error elsewhere; their strings not read
    TAPE_ATTRIBUTE_ALLOC_SIZE,
    TAPE_ATTRIBUTE_ALLOC_ALIGN,
    TAPE_ATTRIBUTE_FORMAT_ARG,
    TAPE_ATTRIBUTE_SENTINEL,
    TAPE_ATTRIBUTE_NO_SANITIZE,
    TAPE_ATTRIBUTE_UNAVAILABLE,
    TAPE_ATTRIBUTE_MUSTTAIL,   // a return statement's alone (tape_cc_musttail, #4245): a declaration's leaves
    TAPE_ATTRIBUTE_UNKNOWN,    // GCC's, which clang doesn't know: -Wunknown-attributes (access, optimize)
    TAPE_ATTRIBUTE_NOESCAPE,   // a pointer parameter's alone, which the path doesn't tell apart: -Wignored-attributes (#4717)
    TAPE_ATTRIBUTE_EXT_VECTOR, // ext_vector_type: a typedef's alone, as vector_size's (BUSTER_TAPE_MODE_EXT_VECTOR, #4252)
    TAPE_ATTRIBUTE_TLS_MODEL,  // tls_model: a thread-local object's access model (#4907, TapeRareAttributes.tls_model)
    // (The last six, one test in tape_cc_attributes' chain: tape_cc_attribute_last, #4252.)
    TAPE_ATTRIBUTE_CONSTRUCTOR, // constructor and destructor: a function's alone, with a priority (#4252)
    TAPE_ATTRIBUTE_DESTRUCTOR,
    TAPE_ATTRIBUTE_NO_BUILTIN, // clang's no_builtin: a function definition's, naming library functions (#4252)
    TAPE_ATTRIBUTE_WEAKREF,    // weakref: TapeAttributes.alias's BUSTER_TAPE_ALIAS_WEAKREF (tape_cc_weakref, #4245)
    TAPE_ATTRIBUTE_PRESERVE_MOST, // clang's preserve_most convention: a function's alone (#4252, tape_cc_placed)
    TAPE_ATTRIBUTE_NAKED,      // naked: a function's alone, whose body is asm statements alone (#4252, tape_cc_naked_begin)
    TAPE_ATTRIBUTE_COUNT
} TapeAttributeAction;

typedef struct TapeAttributeName TapeAttributeName;
struct TapeAttributeName
{
    const char* text;
    uint8_t action;
};

// The attributes the path knows: the ones that change nothing it makes are ignored, with their arguments. One it
// doesn't know leaves the path. Each is also spelled with two underscores around it. (diagnose_if isn't here: its
// condition, a warning or an error at each call it holds for, is the full pipeline's, #3820. glibc's headers spell it
// under _FORTIFY_SOURCE alone.)
static const TapeAttributeName tape_attribute_names[] = {
    { "packed", TAPE_ATTRIBUTE_PACKED },
    { "aligned", TAPE_ATTRIBUTE_ALIGNED },
    { "noreturn", TAPE_ATTRIBUTE_NORETURN },
    { "weak", TAPE_ATTRIBUTE_WEAK },
    { "visibility", TAPE_ATTRIBUTE_VISIBILITY },
    { "tls_model", TAPE_ATTRIBUTE_TLS_MODEL },
    { "used", TAPE_ATTRIBUTE_USED },
    { "mode", TAPE_ATTRIBUTE_MODE },
    { "fallthrough", TAPE_ATTRIBUTE_FALLTHROUGH },
    { "nothrow", TAPE_ATTRIBUTE_NOTHROW },
    { "nonnull", TAPE_ATTRIBUTE_NONNULL },
    { "const", TAPE_ATTRIBUTE_PURE },
    { "pure", TAPE_ATTRIBUTE_PURE },
    { "malloc", TAPE_ATTRIBUTE_MALLOC },
    { "format", TAPE_ATTRIBUTE_FORMAT },
    { "format_arg", TAPE_ATTRIBUTE_FORMAT_ARG },
    { "warn_unused_result", TAPE_ATTRIBUTE_MUST_USE },
    { "deprecated", TAPE_ATTRIBUTE_DEPRECATED },
    { "unused", TAPE_ATTRIBUTE_BARE },
    { "noinline", TAPE_ATTRIBUTE_FUNCTION },
    { "always_inline", TAPE_ATTRIBUTE_ALWAYS_INLINE },
    { "cold", TAPE_ATTRIBUTE_COLD },
    { "hot", TAPE_ATTRIBUTE_HOT },
    { "leaf", TAPE_ATTRIBUTE_FUNCTION },
    { "alloc_size", TAPE_ATTRIBUTE_ALLOC_SIZE },
    { "alloc_align", TAPE_ATTRIBUTE_ALLOC_ALIGN },
    { "returns_nonnull", TAPE_ATTRIBUTE_RETURNS_NONNULL },
    { "returns_twice", TAPE_ATTRIBUTE_FUNCTION },
    { "sentinel", TAPE_ATTRIBUTE_SENTINEL },
    { "artificial", TAPE_ATTRIBUTE_ARTIFICIAL },
    { "no_sanitize_thread", TAPE_ATTRIBUTE_BARE },
    { "no_sanitize_address", TAPE_ATTRIBUTE_BARE },
    { "no_sanitize", TAPE_ATTRIBUTE_NO_SANITIZE },
    { "no_instrument_function", TAPE_ATTRIBUTE_FUNCTION },
    { "nonstring", TAPE_ATTRIBUTE_NONSTRING },
    { "may_alias", TAPE_ATTRIBUTE_TYPE },
    { "warning", TAPE_ATTRIBUTE_DIAGNOSE },
    { "error", TAPE_ATTRIBUTE_DIAGNOSE },
    { "noescape", TAPE_ATTRIBUTE_NOESCAPE },
    // (C23's and C++'s, which clang doesn't know spelled as GNU's attributes: -Wunknown-attributes, #4717.)
    { "nodiscard", TAPE_ATTRIBUTE_UNKNOWN },
    { "maybe_unused", TAPE_ATTRIBUTE_UNKNOWN },
    { "flatten", TAPE_ATTRIBUTE_FLATTEN },
    { "cdecl", TAPE_ATTRIBUTE_TYPE },
    // The intrinsic headers' (clang's immintrin.h): their functions, each static and nodebug, wait for a use.
    { "nodebug", TAPE_ATTRIBUTE_NODEBUG },
    { "min_vector_width", TAPE_ATTRIBUTE_IGNORE },
    { "target", TAPE_ATTRIBUTE_TARGET },
    { "align_value", TAPE_ATTRIBUTE_IGNORE },
    { "vector_size", TAPE_ATTRIBUTE_VECTOR_SIZE },
    { "ext_vector_type", TAPE_ATTRIBUTE_EXT_VECTOR },
    { "section", TAPE_ATTRIBUTE_SECTION },
    { "transparent_union", TAPE_ATTRIBUTE_TRANSPARENT_UNION },
    { "alias", TAPE_ATTRIBUTE_ALIAS },
    { "unavailable", TAPE_ATTRIBUTE_UNAVAILABLE },
    { "cleanup", TAPE_ATTRIBUTE_CLEANUP },
    { "weakref", TAPE_ATTRIBUTE_WEAKREF },
    { "musttail", TAPE_ATTRIBUTE_MUSTTAIL },
    { "preserve_most", TAPE_ATTRIBUTE_PRESERVE_MOST },
    { "naked", TAPE_ATTRIBUTE_NAKED },
    { "access", TAPE_ATTRIBUTE_UNKNOWN },
    { "optimize", TAPE_ATTRIBUTE_UNKNOWN },
};

#define BUSTER_TAPE_ATTRIBUTE_NAMES ((uint32_t)(sizeof(tape_attribute_names) / sizeof(tape_attribute_names[0])))

typedef struct TapeModeName TapeModeName;
struct TapeModeName
{
    const char* text;
    uint8_t size;
};

// The mode attribute's names for the integers the path has.
static const TapeModeName tape_mode_names[] = {
    { "QI", 1 },
    { "byte", 1 },
    { "HI", 2 },
    { "SI", 4 },
    { "DI", 8 },
    { "word", 8 },
    { "pointer", 8 },
};

#define BUSTER_TAPE_MODE_NAMES ((uint32_t)(sizeof(tape_mode_names) / sizeof(tape_mode_names[0])))
_Static_assert(BUSTER_TAPE_ATTRIBUTE_NAMES * 2u <= 128u, "TapeCC.attribute_ids holds both spellings of each");

static int64_t tape_cc_constant_int(TapeCC* cc);
static __attribute__((noinline, cold)) void tape_cc_const_unread(TapeCC* cc, const char* reason);
static int64_t tape_cc_const_int_value(TapeCC* cc);
static __attribute__((noinline, cold)) void tape_cc_attribute_cleanup(TapeCC* cc, TapeAttributes* attributes, bool arguments);
static uint32_t tape_cc_simple_type_name(TapeCC* cc);
static inline bool tape_cc_starts_type_at(TapeCC* cc, uint32_t ahead);

// Lazy O(1) attribute resolution: strips optional leading/trailing `__`, dispatches by first byte + compile-time
// length compare, and caches (action + 1) or 0xff in cc->attribute_actions[ident], avoiding ~140 startup interns (#3743).
static __attribute__((noinline, cold)) uint32_t tape_cc_attr_lookup(TapeCC* cc, uint32_t ident)
{
    uint32_t action = UINT32_MAX;
    const char* name = tape_ident_text(cc->tape->names, ident);
    uint32_t len = tape_ident_length(cc->tape->names, ident);
    if (len > 4u && name[0] == '_' && name[1] == '_' && name[len - 2u] == '_' && name[len - 1u] == '_')
    {
        name += 2u;
        len -= 4u;
    }
    if (len >= 3u)
    {
        switch (name[0])
        {
            case 'a':
                if (len == 7u && memcmp(name, "aligned", 7u) == 0) { action = TAPE_ATTRIBUTE_ALIGNED; }
                else if (len == 13u && memcmp(name, "always_inline", 13u) == 0) { action = TAPE_ATTRIBUTE_ALWAYS_INLINE; }
                else if (len == 10u && memcmp(name, "alloc_size", 10u) == 0) { action = TAPE_ATTRIBUTE_ALLOC_SIZE; }
                else if (len == 10u && memcmp(name, "artificial", 10u) == 0) { action = TAPE_ATTRIBUTE_ARTIFICIAL; }
                else if (len == 11u && memcmp(name, "alloc_align", 11u) == 0) { action = TAPE_ATTRIBUTE_ALLOC_ALIGN; }
                else if (len == 11u && memcmp(name, "align_value", 11u) == 0) { action = TAPE_ATTRIBUTE_IGNORE; }
                else if (len == 6u && memcmp(name, "access", 6u) == 0) { action = TAPE_ATTRIBUTE_UNKNOWN; }
                else if (len == 5u && memcmp(name, "alias", 5u) == 0) { action = TAPE_ATTRIBUTE_ALIAS; }
                break;
            case 'c':
                if (len == 5u && memcmp(name, "const", 5u) == 0) { action = TAPE_ATTRIBUTE_PURE; }
                else if (len == 4u && memcmp(name, "cold", 4u) == 0) { action = TAPE_ATTRIBUTE_COLD; }
                else if (len == 5u && memcmp(name, "cdecl", 5u) == 0) { action = TAPE_ATTRIBUTE_TYPE; }
                else if (len == 7u && memcmp(name, "cleanup", 7u) == 0) { action = TAPE_ATTRIBUTE_CLEANUP; }
                else if (len == 11u && memcmp(name, "constructor", 11u) == 0) { action = TAPE_ATTRIBUTE_CONSTRUCTOR; }
                break;
            case 'd':
                if (len == 10u && memcmp(name, "deprecated", 10u) == 0) { action = TAPE_ATTRIBUTE_DEPRECATED; }
                else if (len == 10u && memcmp(name, "destructor", 10u) == 0) { action = TAPE_ATTRIBUTE_DESTRUCTOR; }
                break;
            case 'e':
                if (len == 5u && memcmp(name, "error", 5u) == 0) { action = TAPE_ATTRIBUTE_DIAGNOSE; }
                else if (len == 15u && memcmp(name, "ext_vector_type", 15u) == 0) { action = TAPE_ATTRIBUTE_EXT_VECTOR; }
                break;
            case 'f':
                if (len == 6u && memcmp(name, "format", 6u) == 0) { action = TAPE_ATTRIBUTE_FORMAT; }
                else if (len == 11u && memcmp(name, "fallthrough", 11u) == 0) { action = TAPE_ATTRIBUTE_FALLTHROUGH; }
                else if (len == 10u && memcmp(name, "format_arg", 10u) == 0) { action = TAPE_ATTRIBUTE_FORMAT_ARG; }
                else if (len == 7u && memcmp(name, "flatten", 7u) == 0) { action = TAPE_ATTRIBUTE_FLATTEN; }
                break;
            case 'h':
                if (len == 3u && memcmp(name, "hot", 3u) == 0) { action = TAPE_ATTRIBUTE_HOT; }
                break;
            case 'l':
                if (len == 4u && memcmp(name, "leaf", 4u) == 0) { action = TAPE_ATTRIBUTE_FUNCTION; }
                break;
            case 'm':
                if (len == 6u && memcmp(name, "malloc", 6u) == 0) { action = TAPE_ATTRIBUTE_MALLOC; }
                else if (len == 4u && memcmp(name, "mode", 4u) == 0) { action = TAPE_ATTRIBUTE_MODE; }
                else if (len == 9u && memcmp(name, "may_alias", 9u) == 0) { action = TAPE_ATTRIBUTE_TYPE; }
                // (C23's [[maybe_unused]] alone: GNU's spelling is one clang doesn't know, -Wunknown-attributes, #4673.)
                else if (len == 12u && memcmp(name, "maybe_unused", 12u) == 0) { action = TAPE_ATTRIBUTE_UNKNOWN; }
                else if (len == 16u && memcmp(name, "min_vector_width", 16u) == 0) { action = TAPE_ATTRIBUTE_IGNORE; }
                else if (len == 8u && memcmp(name, "musttail", 8u) == 0) { action = TAPE_ATTRIBUTE_MUSTTAIL; }
                break;
            case 'n':
                if (len == 7u && memcmp(name, "nothrow", 7u) == 0) { action = TAPE_ATTRIBUTE_NOTHROW; }
                else if (len == 5u && memcmp(name, "naked", 5u) == 0) { action = TAPE_ATTRIBUTE_NAKED; }
                else if (len == 7u && memcmp(name, "nonnull", 7u) == 0) { action = TAPE_ATTRIBUTE_NONNULL; }
                else if (len == 7u && memcmp(name, "nodebug", 7u) == 0) { action = TAPE_ATTRIBUTE_NODEBUG; }
                else if (len == 8u && memcmp(name, "noreturn", 8u) == 0) { action = TAPE_ATTRIBUTE_NORETURN; }
                else if (len == 8u && memcmp(name, "noinline", 8u) == 0) { action = TAPE_ATTRIBUTE_FUNCTION; }
                else if (len == 8u && memcmp(name, "noescape", 8u) == 0) { action = TAPE_ATTRIBUTE_NOESCAPE; }
                else if (len == 9u && memcmp(name, "nonstring", 9u) == 0) { action = TAPE_ATTRIBUTE_NONSTRING; }
                else if (len == 9u && memcmp(name, "nodiscard", 9u) == 0) { action = TAPE_ATTRIBUTE_UNKNOWN; }
                else if (len == 11u && memcmp(name, "no_sanitize", 11u) == 0) { action = TAPE_ATTRIBUTE_NO_SANITIZE; }
                else if (len == 10u && memcmp(name, "no_builtin", 10u) == 0) { action = TAPE_ATTRIBUTE_NO_BUILTIN; }
                else if (len == 18u && memcmp(name, "no_sanitize_thread", 18u) == 0) { action = TAPE_ATTRIBUTE_BARE; }
                else if (len == 19u && memcmp(name, "no_sanitize_address", 19u) == 0) { action = TAPE_ATTRIBUTE_BARE; }
                else if (len == 22u && memcmp(name, "no_instrument_function", 22u) == 0) { action = TAPE_ATTRIBUTE_FUNCTION; }
                break;
            case 'o':
                if (len == 8u && memcmp(name, "optimize", 8u) == 0) { action = TAPE_ATTRIBUTE_UNKNOWN; }
                break;
            case 'p':
                if (len == 4u && memcmp(name, "pure", 4u) == 0) { action = TAPE_ATTRIBUTE_PURE; }
                else if (len == 6u && memcmp(name, "packed", 6u) == 0) { action = TAPE_ATTRIBUTE_PACKED; }
                else if (len == 13u && memcmp(name, "preserve_most", 13u) == 0) { action = TAPE_ATTRIBUTE_PRESERVE_MOST; }
                break;
            case 'r':
                if (len == 15u && memcmp(name, "returns_nonnull", 15u) == 0) { action = TAPE_ATTRIBUTE_RETURNS_NONNULL; }
                else if (len == 13u && memcmp(name, "returns_twice", 13u) == 0) { action = TAPE_ATTRIBUTE_FUNCTION; }
                break;
            case 's':
                if (len == 7u && memcmp(name, "section", 7u) == 0) { action = TAPE_ATTRIBUTE_SECTION; }
                else if (len == 8u && memcmp(name, "sentinel", 8u) == 0) { action = TAPE_ATTRIBUTE_SENTINEL; }
                break;
            case 't':
                if (len == 6u && memcmp(name, "target", 6u) == 0) { action = TAPE_ATTRIBUTE_TARGET; }
                else if (len == 17u && memcmp(name, "transparent_union", 17u) == 0) { action = TAPE_ATTRIBUTE_TRANSPARENT_UNION; }
                else if (len == 9u && memcmp(name, "tls_model", 9u) == 0) { action = TAPE_ATTRIBUTE_TLS_MODEL; }
                break;
            case 'u':
                if (len == 6u && memcmp(name, "unused", 6u) == 0) { action = TAPE_ATTRIBUTE_BARE; }
                else if (len == 4u && memcmp(name, "used", 4u) == 0) { action = TAPE_ATTRIBUTE_USED; }
                else if (len == 11u && memcmp(name, "unavailable", 11u) == 0) { action = TAPE_ATTRIBUTE_UNAVAILABLE; }
                break;
            case 'v':
                if (len == 10u && memcmp(name, "visibility", 10u) == 0) { action = TAPE_ATTRIBUTE_VISIBILITY; }
                else if (len == 11u && memcmp(name, "vector_size", 11u) == 0) { action = TAPE_ATTRIBUTE_VECTOR_SIZE; }
                break;
            case 'w':
                if (len == 4u && memcmp(name, "weak", 4u) == 0) { action = TAPE_ATTRIBUTE_WEAK; }
                else if (len == 18u && memcmp(name, "warn_unused_result", 18u) == 0) { action = TAPE_ATTRIBUTE_MUST_USE; }
                else if (len == 7u && memcmp(name, "warning", 7u) == 0) { action = TAPE_ATTRIBUTE_DIAGNOSE; }
                else if (len == 7u && memcmp(name, "weakref", 7u) == 0) { action = TAPE_ATTRIBUTE_WEAKREF; }
                break;
            default:
                break;
        }
    }
    if (ident != 0)
    {
        const uint32_t slot = (ident * 0x9e3779b1u) >> 24;
        cc->attr_cache_keys[slot] = ident;
        cc->attr_cache_vals[slot] = action != UINT32_MAX ? (uint8_t)(action + 1u) : (uint8_t)0xffu;
    }
    return action;
}

static inline uint32_t tape_cc_attr_action(TapeCC* cc, uint32_t ident)
{
    uint32_t action = UINT32_MAX;
    if (ident != 0)
    {
        const uint32_t slot = (ident * 0x9e3779b1u) >> 24;
        if (__builtin_expect(cc->attr_cache_keys[slot] == ident, 1))
        {
            const uint8_t cached = cc->attr_cache_vals[slot];
            action = cached != 0xffu ? (uint32_t)(cached - 1u) : UINT32_MAX;
        }
        else
        {
            action = tape_cc_attr_lookup(cc, ident);
        }
    }
    return action;
}

// Whether clang knows a mode's name, without its keyword's underscores (parseModeAttrArg, as c_check_attribute.c's
// check_input_mode_vector and check_input_mode_width read it): a vector prefix (V, a power of two, then a name of two
// letters or more) aside, a width's letter and I, F or C, or word, byte, pointer or unwind_word. An unknown one is
// clang's error (#4332).
static __attribute__((noinline, cold)) bool tape_cc_mode_known(const char* name, uint32_t len)
{
    if (len >= 4u && name[0] == 'V')
    {
        uint32_t position = 1;
        uint64_t count = 0;
        bool overflow = false;
        while (position + 1u <= len - 1u && name[position] >= '0' && name[position] <= '9')
        {
            const uint32_t digit = (uint32_t)(name[position] - '0');
            overflow = overflow || count > (UINT64_MAX - digit) / 10u;
            count = overflow ? 0u : count * 10u + digit;
            position += 1;
        }
        if (position > 1u && !overflow && count != 0 && (count & (count - 1u)) == 0)
        {
            name += position;
            len -= position;
        }
    }
    bool known = false;
    if (len == 2u)
    {
        const char first = name[0];
        const char second = name[1];
        const bool sized = first == 'Q' || first == 'H' || first == 'S' || first == 'D' || first == 'X' || first == 'T' || ((first == 'K' || first == 'I') && second != 'I');
        known = sized && (second == 'F' || second == 'C' || second == 'I');
    }
    else
    {
        known = (len == 4u && (memcmp(name, "word", 4u) == 0 || memcmp(name, "byte", 4u) == 0)) || (len == 7u && memcmp(name, "pointer", 7u) == 0) ||
                (len == 11u && memcmp(name, "unwind_word", 11u) == 0);
    }
    return known;
}

// Whether a mode's name is a floating or a complex one's (SF, DF, XF, TF, SC, DC, ...), which clang takes on a floating
// type alone; the others are an integer type's alone (#4351).
static __attribute__((noinline, cold)) bool tape_cc_mode_float(const TapeCC* cc, uint32_t ident)
{
    const char* name = tape_ident_text(cc->tape->names, ident);
    uint32_t len = tape_ident_length(cc->tape->names, ident);
    if (len >= 4u && name[0] == '_' && name[1] == '_' && name[len - 2u] == '_' && name[len - 1u] == '_')
    {
        name += 2u;
        len -= 4u;
    }
    return len == 2u && (name[1] == 'F' || name[1] == 'C');
}

static __attribute__((noinline, cold)) uint8_t tape_cc_mode_size(TapeCC* cc, uint32_t ident)
{
    uint8_t size = 0xffu;
    const char* name = tape_ident_text(cc->tape->names, ident);
    uint32_t len = tape_ident_length(cc->tape->names, ident);
    if (len >= 4u && name[0] == '_' && name[1] == '_' && name[len - 2u] == '_' && name[len - 1u] == '_')
    {
        name += 2u;
        len -= 4u;
    }
    for (uint32_t i = 0; i < BUSTER_TAPE_MODE_NAMES && size == 0xffu; i += 1)
    {
        if (strlen(tape_mode_names[i].text) == len && memcmp(tape_mode_names[i].text, name, len) == 0)
        {
            size = tape_mode_names[i].size;
        }
    }
    if (size == 0xffu && !tape_cc_mode_known(name, len))
    {
        tape_cc_bail(cc, "an unknown machine mode");
    }
    return size;
}

// Whether the string literal at token `at` is `text`, without a prefix.
static __attribute__((noinline, cold)) bool tape_cc_string_is(const TapeCC* cc, uint32_t at, const char* text)
{
    const TapeString* const string = cc->tape->strings + cc->data[at];
    const size_t length = strlen(text);
    return string->prefix == 0 && string->length == length && memcmp((const char*)cc->tape->string_bytes + string->offset, text, length) == 0;
}

// The rarer attributes' arguments, out of tape_cc_attributes, which glibc's headers reach on every declaration.
// vector_size's bytes: only a typedef applies them (tape_cc_declaration, which takes them from cc->vector_pending); one
// read anywhere else is left unapplied and leaves the path.
// ext_vector_type(N) (`ext`, #4252): its count the same way, a power of two (another's vector is padded past its
// elements, which the path doesn't lay out).
static __attribute__((noinline, cold)) void tape_cc_attribute_vector_size(TapeCC* cc, TapeAttributes* attributes, bool arguments, bool ext)
{
    int64_t value = 0;
    if (arguments)
    {
        cc->pos += 1;
        value = tape_cc_const_int_value(cc);
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a vector's size");
    }
    if (value <= 0 || value > 1024 || (value & (value - 1)) != 0)
    {
        tape_cc_bail(cc, "a vector size the path doesn't make");
    }
    attributes->mode = (attributes->mode & 0xffffu & ~BUSTER_TAPE_MODE_EXT_VECTOR) | BUSTER_TAPE_MODE_VECTOR | (ext ? BUSTER_TAPE_MODE_EXT_VECTOR : 0u) |
                       ((uint32_t)value << BUSTER_TAPE_MODE_VECTOR_SHIFT);
    cc->vector_pending += 1;
}

// weakref, weakref() or weakref("name") (#4245): the declared name stands for the symbol of that name, or of the name
// an alias attribute gives; the first given is the one (clang's first AliasAttr: weakref("a") adds one). Where it is
// applied, and what the path refuses of it: tape_cc_weakref.
static __attribute__((noinline, cold)) void tape_cc_attribute_weakref(TapeCC* cc, TapeAttributes* attributes, bool arguments)
{
    attributes->alias |= BUSTER_TAPE_ALIAS_WEAKREF;
    if (arguments)
    {
        cc->pos += 1;
        if (tape_cc_peek(cc, 0) == TAPE_STRING && tape_cc_peek(cc, 1) == TAPE_RPAREN)
        {
            const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
            const uint32_t target = string->prefix == 0 && string->length != 0 ? tape_object_name(cc->compiled, (const char*)cc->tape->string_bytes + string->offset, string->length) : 0;
            if (target == 0)
            {
                tape_cc_bail(cc, "a weakref attribute the path doesn't read");
            }
            else
            {
                tape_cc_unevaluated_string(cc);
                attributes->alias |= (attributes->alias & ~BUSTER_TAPE_ALIAS_WEAKREF) != 0 ? 0u : target;
                cc->pos += 1;
            }
        }
        else if (tape_cc_peek(cc, 0) != TAPE_RPAREN)
        {
            tape_cc_bail(cc, "a weakref attribute the path doesn't read");
        }
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a weakref's name");
    }
}

// Whether identifier `ident` spells `text` exactly, as a [[...]] attribute's scope and name are spelled (no
// underscore stripping, as __attribute__ names take).
static __attribute__((noinline, cold)) bool tape_cc_ident_is(const TapeCC* cc, uint32_t ident, const char* text)
{
    const uint32_t length = ident != 0 ? tape_ident_length(cc->tape->names, ident) : 0u;
    return strlen(text) == length && memcmp(tape_ident_text(cc->tape->names, ident), text, length) == 0;
}

// A C23 attribute list of gnu::weakref alone (#4245, tape_cc_attribute_weakref): `[[gnu::weakref("g"), ...]]`, one or
// more lists at the current token. Every entry is gnu::weakref, with at most one string argument as that reader
// takes, and at least one entry gives a name: a bare gnu::weakref borrows none from another list or place (clang's
// "must also have an alias attribute" there), so a list without a name leaves. Every other [[...]] leaves here too.
// Where it is read: before a declaration's specifiers (tape_cc_declaration) and after its declarator's name, before
// any suffix (tape_cc_declarator_complex); clang takes it at those places, and ignores or refuses it after a
// function's parameters, after an array suffix, between specifiers or parameters, where the path leaves above.
static __attribute__((noinline, cold)) void tape_cc_bracket_weakref(TapeCC* cc, TapeAttributes* attributes)
{
    if (!cc->request->c23)
    {
        // Before C23 the full pipeline warns on the list itself (#2409): leave where that warning may print.
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_C23_EXTENSIONS, "[[]] attributes are a C23 extension (-Wc23-extensions)");
    }
    bool named = false;
    if (BUSTER_TAPE_STREAM)
    {
        tape_cc_bail(cc, "a [[gnu::weakref]] attribute the typed stream doesn't follow");
    }
    while (cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_LBRACKET && tape_cc_peek(cc, 1) == TAPE_LBRACKET)
    {
        cc->pos += 2;
        bool listing = true;
        while (listing && cc->bail == NULL)
        {
            if (!(tape_cc_peek(cc, 0) == TAPE_IDENT && tape_cc_ident_is(cc, cc->data[cc->pos], "gnu") && tape_cc_peek(cc, 1) == TAPE_COLON &&
                  tape_cc_peek(cc, 2) == TAPE_COLON && tape_cc_peek(cc, 3) == TAPE_IDENT && tape_cc_ident_is(cc, cc->data[cc->pos + 3u], "weakref")))
            {
                tape_cc_bail(cc, "a [[...]] attribute the path doesn't take");
                listing = false;
            }
            else
            {
                cc->pos += 4;
                const bool arguments = tape_cc_peek(cc, 0) == TAPE_LPAREN;
                named |= arguments && tape_cc_peek(cc, 1) == TAPE_STRING;
                tape_cc_attribute_weakref(cc, attributes, arguments);
                attributes->flags |= BUSTER_TAPE_ATTR_DECLARATION;
                listing = cc->bail == NULL && tape_cc_accept(cc, TAPE_COMMA);
            }
        }
        if (cc->bail == NULL)
        {
            tape_cc_expect(cc, TAPE_RBRACKET, "expected ]] after a weakref attribute");
            tape_cc_expect(cc, TAPE_RBRACKET, "expected ]] after a weakref attribute");
        }
    }
    if (cc->bail == NULL && !named)
    {
        tape_cc_bail(cc, "a [[gnu::weakref]] without the name it stands for (clang's error)");
    }
}

static const TapeRareAttributes tape_rare_none = { 0 };

// The attributes' rarer record (TapeAttributes.rare), or one of zeros where they have none.
static inline const TapeRareAttributes* tape_cc_rare(const TapeCC* cc, const TapeAttributes* attributes)
{
    return attributes->rare != 0 ? cc->rare + (attributes->rare - 1u) : &tape_rare_none;
}

// The attributes' rarer record, made where they have none: NULL where the unit's table is full (a bail).
static __attribute__((noinline, cold)) TapeRareAttributes* tape_cc_rare_make(TapeCC* cc, TapeAttributes* attributes)
{
    if (cc->rare == NULL)
    {
        cc->rare = (TapeRareAttributes*)tape_arena_span(cc->compiled->arena, (uint64_t)BUSTER_TAPE_RARE_MAX * sizeof(TapeRareAttributes));
    }
    TapeRareAttributes* rare = NULL;
    if (attributes->rare != 0)
    {
        rare = cc->rare + (attributes->rare - 1u);
    }
    else if (cc->rare != NULL && cc->rare_count < BUSTER_TAPE_RARE_MAX)
    {
        rare = cc->rare + cc->rare_count;
        *rare = (TapeRareAttributes){ 0 };
        cc->rare_count += 1;
        attributes->rare = cc->rare_count;
    }
    else
    {
        tape_cc_bail(cc, "more declarations with format_arg, section, constructor, destructor or no_builtin attributes than the path keeps");
    }
    return rare;
}

// A section by name (#4252): its string is kept for what the declaration declares (tape_cc_placed), which takes
// ".rodata" (it changes nothing the path places: clang makes the section writable for an object that isn't const, the
// RAD Debugger's read_only nil objects are written, and a const one is read-only anyway) and an object's own section.
static __attribute__((noinline, cold)) void tape_cc_attribute_section(TapeCC* cc, TapeAttributes* attributes, bool arguments)
{
    cc->pos += arguments;
    if (!arguments || tape_cc_peek(cc, 0) != TAPE_STRING)
    {
        tape_cc_bail(cc, "a section attribute without its string");
    }
    else
    {
        tape_cc_unevaluated_string(cc);
        TapeRareAttributes* const rare = tape_cc_rare_make(cc, attributes);
        if (rare != NULL && rare->section != 0 && rare->section != cc->data[cc->pos] + 1u)
        {
            tape_cc_bail(cc, "two section attributes on one declaration");
        }
        else if (rare != NULL)
        {
            rare->section = cc->data[cc->pos] + 1u;
        }
        attributes->flags |= BUSTER_TAPE_ATTR_PLACED;
        cc->pos += 1;
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a section");
    }
}

// clang's no_builtin (#4252): in the function it defines, the library functions it names (all of them without a
// name) aren't builtins. Each argument is one string, the name of one of the library's builtins as the driver has
// them (without a driver's answer, any name): clang warns of another name (-Winvalid-no-builtin-names), and "*" with
// names, a string in pieces and anything else leave. What the attribute changes is tape_cc_placed's and
// tape_cc_no_builtin_end's to hold.
static __attribute__((noinline, cold)) void tape_cc_attribute_no_builtin(TapeCC* cc, TapeAttributes* attributes, bool arguments)
{
    const CTapeRequest* const request = cc->request;
    cc->pos += arguments;
    bool more = arguments;
    while (more && cc->bail == NULL)
    {
        if (tape_cc_peek(cc, 0) != TAPE_STRING || (tape_cc_peek(cc, 1) != TAPE_COMMA && tape_cc_peek(cc, 1) != TAPE_RPAREN))
        {
            tape_cc_bail(cc, "a no_builtin attribute's argument that isn't one string");
        }
        else
        {
            tape_cc_unevaluated_string(cc);
            const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
            uint32_t length = 0;
            bool unchecked = false;
            if (request != NULL && request->library_prototype != NULL &&
                request->library_prototype(request->feature_context, cc->tape->string_bytes + string->offset, string->length, &length, &unchecked, false) == NULL)
            {
                tape_cc_bail(cc, "a no_builtin attribute's name that isn't one of the unit's library builtins (-Winvalid-no-builtin-names, or every one's)");
            }
            cc->pos += 1;
            more = tape_cc_peek(cc, 0) == TAPE_COMMA;
            cc->pos += more;
        }
    }
    if (arguments && cc->bail == NULL)
    {
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a no_builtin attribute's names");
    }
    TapeRareAttributes* const rare = tape_cc_rare_make(cc, attributes);
    attributes->flags |= BUSTER_TAPE_ATTR_PLACED;
    if (rare != NULL)
    {
        rare->no_builtin = 1;
    }
}

// constructor and destructor, with a priority or without (#4252): an integer constant from 0 to 65535, anything else
// clang's error. The function's entry in .init_array or .fini_array is written at the unit's end (tape_cc_placed_end).
static __attribute__((noinline, cold)) void tape_cc_attribute_structor(TapeCC* cc, TapeAttributes* attributes, bool arguments, bool constructor)
{
    int64_t priority = 65535;
    if (arguments)
    {
        cc->pos += 1;
        if (tape_cc_peek(cc, 0) != TAPE_RPAREN)
        {
            priority = tape_cc_const_int_value(cc);
        }
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a constructor's priority");
    }
    if (priority < 0 || priority > 65535)
    {
        tape_cc_bail(cc, "a constructor's or a destructor's priority outside 0 to 65535");
    }
    else
    {
        TapeRareAttributes* const rare = tape_cc_rare_make(cc, attributes);
        attributes->flags |= BUSTER_TAPE_ATTR_PLACED;
        if (rare != NULL)
        {
            *(constructor ? &rare->constructor : &rare->destructor) = (uint32_t)priority + 1u;
        }
    }
}

// An aligned(N) annotation can underalign a typedef's objects, or (to clang's alignment warning) a declaration's,
// and the path keeps no alignment through types and names (#4304). One at file scope below an atomic's size sends
// the unit to the full pipeline, even under -w: deliberately conservative across the unit, as the annotation may
// belong to another object; both sides are remembered, since an annotation may follow a function that already used
// an extern object. One in a function (a block's typedef, as xxHash's unaligned reads have) can reach only that
// function's later atomics, which compare it alone. Packed and #pragma pack records are judged per atomic operand
// instead (tape_cc_atomic_operand), and _Alignas never lowers an alignment. Naturally aligned units and byte atomics
// keep their path.
static __attribute__((noinline, cold)) void tape_cc_atomic_alignment(TapeCC* cc, uint32_t alignment, uint32_t size)
{
    uint32_t* const limit = cc->scope_depth != 0 ? &cc->function_alignment_limit : &cc->atomic_alignment_limit;
    if (alignment != 0 && (*limit == 0 || alignment < *limit))
    {
        *limit = alignment;
    }
    if (size > cc->atomic_object_size)
    {
        cc->atomic_object_size = size;
    }
    const uint32_t local = cc->function_alignment_limit;
    if ((cc->atomic_alignment_limit != 0 && cc->atomic_alignment_limit < cc->atomic_object_size) || (size != 0 && local != 0 && local < size))
    {
        tape_cc_bail(cc, "an atomic object's alignment after a layout annotation");
    }
}

// A declaration's or a typedef's aligned(N) (`aligned`, the larger of its attributes'), once its type is made: one
// below an integer's or a pointer's own alignment can underalign an atomic object (tape_cc_atomic_alignment). A
// vector's, as the intrinsics headers' unaligned typedefs have, can't be one.
static inline void tape_cc_atomic_annotation(TapeCC* cc, uint32_t type, uint32_t aligned)
{
    if (__builtin_expect(aligned != 0u, 0) && tape_class_in(tape_cc_class(cc, type), BUSTER_TAPE_CLASSES_GP | BUSTER_TAPE_CLASSES_WIDE128) &&
        aligned < tape_cc_align(cc, type))
    {
        tape_cc_atomic_alignment(cc, aligned, 0);
    }
}

// _Alignas(constant) or _Alignas(type name) at the current token: the alignment, as `aligned` is.
static __attribute__((noinline, cold)) void tape_cc_alignas(TapeCC* cc, TapeAttributes* attributes)
{
    cc->pos += 1;
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after _Alignas");
    int64_t value = 0;
    if (tape_cc_starts_type_at(cc, 0))
    {
        // (An incomplete type's alignment, void's or a function's, is clang's error, #4343.)
        const uint32_t type = tape_cc_simple_type_name(cc);
        if (!tape_cc_type_complete(cc, type) || (BUSTER_TAPE_CLASS_BIT(tape_cc_class(cc, type)) & (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_VOID) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_FUNCTION))) != 0)
        {
            tape_cc_bail(cc, "an _Alignas of an incomplete type");
        }
        value = tape_cc_align(cc, type);
    }
    else
    {
        value = tape_cc_const_int_value(cc);
    }
    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after _Alignas");
    attributes->flags |= BUSTER_TAPE_ATTR_ALIGNAS;
    cc->declared_alignment = 1;
    if (value < 0 || value > 4096 || (value & (value - 1)) != 0)
    {
        tape_cc_bail(cc, "an alignment the path doesn't make");
    }
    else if ((uint32_t)value > attributes->aligned)
    {
        attributes->aligned = (uint32_t)value;
    }
}

// The format kinds a call's format is checked by (#3820): a printf's, a vprintf's (its arguments a va_list), a scanf's
// and a vscanf's.
#define BUSTER_TAPE_FORMAT_PRINTF 1u
#define BUSTER_TAPE_FORMAT_VPRINTF 2u
#define BUSTER_TAPE_FORMAT_SCANF 3u
#define BUSTER_TAPE_FORMAT_VSCANF 4u

// nonnull, or nonnull(i, j, ...) at its open parenthesis when `arguments`: the parameters a null pointer constant
// mustn't be passed to (-Wnonnull, #3820). Without indices, every pointer parameter; an index past 32 is dropped.
static __attribute__((noinline, cold)) void tape_cc_attribute_nonnull(TapeCC* cc, TapeAttributes* attributes, bool arguments)
{
    if (!arguments)
    {
        attributes->nonnull = UINT32_MAX;
    }
    else
    {
        do
        {
            cc->pos += 1;
            const int64_t index = tape_cc_const_int_value(cc);
            // (An index past the function's parameters is clang's error: tape_cc_call_record sees those up to 32.)
            if (index < 1 || index > 32)
            {
                tape_cc_bail(cc, "a nonnull attribute's index out of bounds");
            }
            attributes->nonnull |= index >= 1 && index <= 32 ? UINT32_C(1) << (index - 1) : 0u;
        } while (cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_COMMA);
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a nonnull attribute");
    }
}

// format(archetype, string index, first data argument), at its open parenthesis when `arguments`: a printf's or a
// scanf's is kept (#3820); another archetype's (strftime, strfmon) isn't checked.
static __attribute__((noinline, cold)) void tape_cc_attribute_format(TapeCC* cc, TapeAttributes* attributes, bool arguments)
{
    if (!arguments || tape_cc_peek(cc, 1) != TAPE_IDENT)
    {
        tape_cc_bail(cc, "a format attribute the path doesn't read");
    }
    else
    {
        cc->pos += 1;
        const char* const text = tape_ident_text(cc->tape->names, cc->data[cc->pos]);
        const uint32_t length = tape_ident_length(cc->tape->names, cc->data[cc->pos]);
        const uint32_t trimmed = length >= 4u && text[0] == '_' && text[1] == '_' && text[length - 1u] == '_' && text[length - 2u] == '_' ? length - 4u : length;
        const char* const word = trimmed != length ? text + 2 : text;
        const bool printf = (trimmed == 6u && memcmp(word, "printf", 6) == 0) || (trimmed == 10u && memcmp(word, "gnu_printf", 10) == 0);
        const bool scanf = (trimmed == 5u && memcmp(word, "scanf", 5) == 0) || (trimmed == 9u && memcmp(word, "gnu_scanf", 9) == 0);
        // Another archetype clang knows is kept unchecked; one it doesn't is ignored with -Wignored-attributes
        // (#4344): clang's getFormatAttrKind's names, as the full pipeline's c_check_attribute.c lists them.
        static const char* const known[] = { "NSString", "CFString", "printf0", "strfmon", "gnu_strfmon", "cmn_err", "vcmn_err", "zcmn_err",
                                             "kprintf", "syslog", "freebsd_kprintf", "os_trace", "os_log", "strftime", "gnu_strftime",
                                             "gcc_diag", "gcc_cdiag", "gcc_cxxdiag", "gcc_tdiag" };
        bool recognized = printf || scanf;
        for (uint32_t k = 0; k < sizeof(known) / sizeof(known[0]) && !recognized; k += 1)
        {
            recognized = strlen(known[k]) == trimmed && memcmp(known[k], word, trimmed) == 0;
        }
        if (!recognized)
        {
            tape_cc_bail_warning(cc, "a format attribute's archetype clang doesn't know (-Wignored-attributes)");
        }
        cc->pos += 1;
        tape_cc_expect(cc, TAPE_COMMA, "expected , in a format attribute");
        const int64_t index = tape_cc_const_int_value(cc);
        tape_cc_expect(cc, TAPE_COMMA, "expected , in a format attribute");
        const int64_t first = tape_cc_const_int_value(cc);
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a format attribute");
        if (index < 1 || index > 0xffff || first < 0 || first > 0xffff)
        {
            tape_cc_bail(cc, "a format attribute's index out of bounds");
        }
        attributes->format_args = (uint32_t)(index & 0xffff) | ((uint32_t)(first & 0xffff) << 16);
        if ((printf || scanf) && index >= 1 && index <= 64 && first >= 0 && first <= 64 && (first == 0 || first > index))
        {
            const uint32_t kind = printf ? (first == 0 ? BUSTER_TAPE_FORMAT_VPRINTF : BUSTER_TAPE_FORMAT_PRINTF) : (first == 0 ? BUSTER_TAPE_FORMAT_VSCANF : BUSTER_TAPE_FORMAT_SCANF);
            attributes->format = kind | ((uint32_t)(index - 1) << 8) | ((first == 0 ? 0xffu : (uint32_t)(first - 1)) << 16);
        }
    }
}

// alloc_size(i[, j]), alloc_align(i) and format_arg(i), at the open parenthesis when `arguments` (#4351): their
// parameters' indices, from 1, which the declaration's function must have, of an integer type for the first two and a
// pointer to a character for format_arg (tape_cc_attribute_refusals). Too few or too many indices, or one past 32,
// is clang's error or one the path doesn't keep: the unit leaves.
static __attribute__((noinline, cold)) void tape_cc_attribute_indices(TapeCC* cc, TapeAttributes* attributes, bool arguments, uint32_t action)
{
    const uint32_t most = action == TAPE_ATTRIBUTE_ALLOC_SIZE ? 2u : 1u;
    uint32_t count = 0;
    uint32_t bits = 0;
    if (arguments)
    {
        do
        {
            cc->pos += 1;
            const int64_t index = tape_cc_const_int_value(cc);
            bits |= index >= 1 && index <= 32 ? UINT32_C(1) << (index - 1) : 0u;
            count += index >= 1 && index <= 32 ? 1u : most + 1u;
        } while (cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_COMMA);
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after an attribute's parameters");
    }
    if (count == 0 || count > most)
    {
        tape_cc_bail(cc, "an alloc_size, alloc_align or format_arg attribute's parameters clang refuses");
    }
    attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION_ALONE | BUSTER_TAPE_ATTR_PARAMETERS;
    TapeRareAttributes* const rare = tape_cc_rare_make(cc, attributes);
    if (rare != NULL)
    {
        rare->integer_params |= action == TAPE_ATTRIBUTE_FORMAT_ARG ? 0u : bits;
        rare->string_params |= action == TAPE_ATTRIBUTE_FORMAT_ARG ? bits : 0u;
    }
}

// sentinel, or sentinel(position[, function pointer]) at its open parenthesis when `arguments` (#4351): a negative
// position, a second argument but 0 or 1, or a third are clang's errors. Its presence is kept (#4744): whether its
// function is variadic is asked where its subject is known (tape_cc_attribute_subject).
static __attribute__((noinline, cold)) void tape_cc_attribute_sentinel(TapeCC* cc, TapeAttributes* attributes, bool arguments)
{
    bool valid = true;
    uint32_t count = 0;
    if (arguments)
    {
        do
        {
            cc->pos += 1;
            const int64_t value = tape_cc_const_int_value(cc);
            valid = valid && (count == 0 ? value >= 0 : count == 1u && (value == 0 || value == 1));
            count += 1;
        } while (cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_COMMA);
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a sentinel attribute");
    }
    if (!valid)
    {
        tape_cc_bail(cc, "a sentinel attribute's arguments clang refuses");
    }
    else if (cc->bail == NULL)
    {
        TapeRareAttributes* const rare = tape_cc_rare_make(cc, attributes);
        if (rare != NULL)
        {
            rare->sentinel = 1;
        }
    }
}

// The sanitizers no_sanitize may name, clang's (#4351): another is -Wunknown-sanitizers' (wider: clang knows more).
static const char* const tape_sanitizer_names[] = {
    "address", "kernel-address", "hwaddress", "kernel-hwaddress", "memory", "kernel-memory", "thread", "leak", "undefined", "function",
    "alignment", "array-bounds", "bool", "builtin", "enum", "float-cast-overflow", "float-divide-by-zero", "integer-divide-by-zero",
    "nonnull-attribute", "null", "object-size", "pointer-overflow", "return", "returns-nonnull-attribute", "shift", "shift-base",
    "shift-exponent", "signed-integer-overflow", "unsigned-integer-overflow", "unreachable", "vla-bound", "vptr", "integer", "bounds",
    "local-bounds", "cfi", "kcfi", "dataflow", "safe-stack", "shadow-call-stack", "fuzzer", "scudo", "all",
};

// no_sanitize("name", ...) at its open parenthesis when `arguments` (#4351): its strings, read as clang reads an
// attribute's, each a sanitizer clang knows unless -w is given.
static __attribute__((noinline, cold)) void tape_cc_attribute_no_sanitize(TapeCC* cc, bool arguments)
{
    bool known = true;
    if (!arguments)
    {
        tape_cc_bail(cc, "a no_sanitize attribute without its strings");
    }
    else
    {
        do
        {
            cc->pos += 1;
            if (tape_cc_peek(cc, 0) != TAPE_STRING)
            {
                tape_cc_bail(cc, "a no_sanitize attribute without its strings");
            }
            else
            {
                tape_cc_unevaluated_string(cc);
                const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
                const char* const text = (const char*)cc->tape->string_bytes + string->offset;
                bool found = false;
                for (uint32_t i = 0; i < sizeof(tape_sanitizer_names) / sizeof(tape_sanitizer_names[0]) && !found; i += 1)
                {
                    found = strlen(tape_sanitizer_names[i]) == string->length && memcmp(tape_sanitizer_names[i], text, string->length) == 0;
                }
                known = known && found;
                cc->pos += 1;
            }
        } while (cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_COMMA);
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a no_sanitize attribute");
    }
    if (!known)
    {
        tape_cc_bail_warning(cc, "a no_sanitize attribute naming a sanitizer the path doesn't know (-Wunknown-sanitizers)");
    }
}

// Whether clang's name for a function's static object, the function's name, a '.' and the object's (`function` and
// `name`), is an asm label's `label` (TapeCompiled.names) (#3820).
static bool tape_cc_static_label_is(const TapeCC* cc, uint32_t function, uint32_t name, uint32_t label)
{
    const TapeIdents* const names = cc->tape->names;
    const char* const text = (const char*)cc->compiled->names + label;
    const uint32_t function_length = tape_ident_length(names, function);
    const uint32_t name_length = tape_ident_length(names, name);
    return strlen(text) == (uint64_t)function_length + 1u + name_length && memcmp(text, tape_ident_text(names, function), function_length) == 0 &&
           text[function_length] == '.' && memcmp(text + function_length + 1u, tape_ident_text(names, name), name_length) == 0;
}

// An asm label with a '.' (`label`, TapeCompiled.names), or a function's static object (`function`, `name`) once one is
// seen: the full pipeline refuses a label that names such an object as clang does, which joins the two (#3820).
static __attribute__((noinline, cold)) void tape_cc_static_label_check(TapeCC* cc, uint32_t label, uint32_t function, uint32_t name)
{
    bool named = false;
    if (label != 0)
    {
        const uint32_t count = cc->local_static_count < BUSTER_TAPE_LOCAL_STATICS ? cc->local_static_count : BUSTER_TAPE_LOCAL_STATICS;
        for (uint32_t i = 0; i < count; i += 1)
        {
            named |= tape_cc_static_label_is(cc, cc->local_statics[2u * i], cc->local_statics[2u * i + 1u], label);
        }
        named |= cc->local_static_count > BUSTER_TAPE_LOCAL_STATICS || cc->dotted_label_count == BUSTER_TAPE_DOTTED_LABELS;
        if (cc->dotted_label_count < BUSTER_TAPE_DOTTED_LABELS)
        {
            cc->dotted_labels[cc->dotted_label_count] = label;
            cc->dotted_label_count += 1;
        }
    }
    else
    {
        for (uint32_t i = 0; i < cc->dotted_label_count; i += 1)
        {
            named |= tape_cc_static_label_is(cc, function, name, cc->dotted_labels[i]);
        }
    }
    if (named)
    {
        tape_cc_bail(cc, "an asm label naming a block-scope static's symbol, which clang joins to the static");
    }
}

// Whether the string at `at` names a processor, as a target attribute's `arch=` does (#3820).
static __attribute__((noinline, cold)) bool tape_cc_target_arch(const TapeCC* cc, uint32_t at)
{
    const TapeString* const string = cc->tape->strings + cc->data[at];
    const char* const text = (const char*)cc->tape->string_bytes + string->offset;
    return memmem(text, string->length, "arch=", 5) != NULL;
}

// An attribute's string arguments at its `(` where `arguments` says it has one (#4717): from `least` to `most` of them,
// each one or more adjacent string literals (deprecated's message and replacement, error's, warn_unused_result's).
// Anything else is clang's error ("expected string literal as argument", "takes one argument"). Past its `)`.
static __attribute__((noinline, cold)) void tape_cc_attribute_strings(TapeCC* cc, bool arguments, uint32_t least, uint32_t most)
{
    uint32_t count = 0;
    bool strings = true;
    if (arguments)
    {
        const uint32_t open = cc->pos;
        cc->pos += 1;
        bool reading = tape_cc_peek(cc, 0) != TAPE_RPAREN;
        while (reading && strings)
        {
            strings = tape_cc_peek(cc, 0) == TAPE_STRING;
            while (tape_cc_peek(cc, 0) == TAPE_STRING)
            {
                tape_cc_unevaluated_string(cc);
                cc->pos += 1;
            }
            count += 1;
            reading = tape_cc_accept(cc, TAPE_COMMA);
        }
        cc->pos = strings ? cc->pos : open + 1u;
        if (!strings)
        {
            tape_cc_skip_parens(cc);
        }
        else
        {
            tape_cc_expect(cc, TAPE_RPAREN, "expected ) after an attribute's strings");
        }
    }
    if (!strings || count < least || count > most)
    {
        tape_cc_bail(cc, "an attribute whose arguments aren't its string literals");
    }
}

// constructor, destructor, no_builtin and weakref, the last actions (#4252): one test in tape_cc_attributes' chain, in
// weakref's place there, as an action from constructor on.
// preserve_most (#4252): clang's calling convention keeping every general register but r11 and the result's, a
// function's alone and of no arguments (clang's error). It goes through the placed records (tape_cc_placed), where a
// function's definition finds it (tape_cc_preserve_begin) and its address's use leaves (tape_cc_function_address): the
// path keeps no convention in a function's type.
static __attribute__((noinline, cold)) void tape_cc_attribute_preserve_most(TapeCC* cc, TapeAttributes* attributes, bool arguments)
{
    if (arguments)
    {
        tape_cc_bail(cc, "preserve_most with arguments");
    }
    else
    {
        TapeRareAttributes* const rare = tape_cc_rare_make(cc, attributes);
        attributes->flags |= BUSTER_TAPE_ATTR_PLACED;
        if (rare != NULL)
        {
            rare->preserve_most = 1;
        }
    }
}

// naked (#4252): a function's alone, and of no arguments (clang's error), kept in its placed record as preserve_most is;
// its definition's body is asm statements alone (tape_cc_naked_begin).
static __attribute__((noinline, cold)) void tape_cc_attribute_naked(TapeCC* cc, TapeAttributes* attributes, bool arguments)
{
    if (arguments)
    {
        tape_cc_bail(cc, "naked with arguments");
    }
    else
    {
        TapeRareAttributes* const rare = tape_cc_rare_make(cc, attributes);
        attributes->flags |= BUSTER_TAPE_ATTR_PLACED;
        if (rare != NULL)
        {
            rare->naked = 1;
        }
    }
}

// constructor, destructor, no_builtin, weakref, preserve_most and naked, the last actions (#4252): one test in
// tape_cc_attributes' chain, in weakref's place there, as an action from constructor on.
_Static_assert(TAPE_ATTRIBUTE_DESTRUCTOR == TAPE_ATTRIBUTE_CONSTRUCTOR + 1 && TAPE_ATTRIBUTE_NO_BUILTIN == TAPE_ATTRIBUTE_CONSTRUCTOR + 2 &&
                   TAPE_ATTRIBUTE_WEAKREF == TAPE_ATTRIBUTE_CONSTRUCTOR + 3 && TAPE_ATTRIBUTE_PRESERVE_MOST == TAPE_ATTRIBUTE_CONSTRUCTOR + 4 &&
                   TAPE_ATTRIBUTE_NAKED == TAPE_ATTRIBUTE_CONSTRUCTOR + 5 && TAPE_ATTRIBUTE_COUNT == TAPE_ATTRIBUTE_CONSTRUCTOR + 6,
               "constructor, destructor, no_builtin, weakref, preserve_most and naked are the last actions");
static __attribute__((noinline, cold)) void tape_cc_attribute_last(TapeCC* cc, TapeAttributes* attributes, bool arguments, uint32_t action)
{
    if (action == TAPE_ATTRIBUTE_WEAKREF)
    {
        tape_cc_attribute_weakref(cc, attributes, arguments);
    }
    else if (action == TAPE_ATTRIBUTE_PRESERVE_MOST)
    {
        tape_cc_attribute_preserve_most(cc, attributes, arguments);
    }
    else if (action == TAPE_ATTRIBUTE_NAKED)
    {
        tape_cc_attribute_naked(cc, attributes, arguments);
    }
    else if (action == TAPE_ATTRIBUTE_NO_BUILTIN)
    {
        tape_cc_attribute_no_builtin(cc, attributes, arguments);
    }
    else
    {
        tape_cc_attribute_structor(cc, attributes, arguments, action == TAPE_ATTRIBUTE_CONSTRUCTOR);
    }
}

// Zero or more `__attribute__((...))` lists and `_Alignas` at the current token.
static __attribute__((noinline)) void tape_cc_attributes(TapeCC* cc, TapeAttributes* attributes)
{
    bool more = true;
    while (more)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_KW_ATTRIBUTE)
        {
            cc->pos += 1;
            tape_cc_expect(cc, TAPE_LPAREN, "expected (( after __attribute__");
            tape_cc_expect(cc, TAPE_LPAREN, "expected (( after __attribute__");
            bool listing = true;
            bool named = false;        // an attribute was read since the list's start or its last comma
            while (listing)
            {
                const uint32_t name_kind = tape_cc_peek(cc, 0);
                if (name_kind == TAPE_RPAREN)
                {
                    listing = false;
                }
                else if (name_kind == TAPE_COMMA)
                {
                    named = false;
                    cc->pos += 1;
                }
                else if (name_kind == TAPE_EOF)
                {
                    tape_cc_bail(cc, "the unit ends inside an attribute");
                    listing = false;
                }
                else if (__builtin_expect(named, 0))
                {
                    // Two attributes without a comma between them, `((unused used))`: clang's "expected ')'" (#4709).
                    tape_cc_bail(cc, "attributes without a comma between them");
                    listing = false;
                }
                else
                {
                    named = true;
                    // An attribute's name is an identifier or a keyword (const).
                    // (`const` is the keyword's spelling of `__const__`, a function's alone, #4344.)
                    uint32_t action = name_kind == TAPE_KW_CONST ? (uint32_t)TAPE_ATTRIBUTE_PURE : UINT32_MAX;
                    if (name_kind == TAPE_IDENT)
                    {
                        action = tape_cc_attr_action(cc, cc->data[cc->pos]);
                    }
                    BUSTER_TAPE_STREAM_ATTRIBUTE(cc);
                    if (action == TAPE_ATTRIBUTE_BARE)
                    {
                        // (The -Wall variants keep the unused attribute, #4673; the other units have no use for it.)
                        BUSTER_TAPE_WALL_ATTRIBUTE(cc, attributes, cc->data[cc->pos]);
                    }
                    cc->pos += 1;
                    if (action == UINT32_MAX)
                    {
                        tape_cc_bail(cc, "an attribute the path doesn't know");
                        listing = false;
                    }
                    else
                    {
                        const bool arguments = tape_cc_peek(cc, 0) == TAPE_LPAREN;
                        // Each action's flag, and BUSTER_TAPE_ATTR_DECLARATION for an attribute a type doesn't take:
                        // all but noreturn, vector_size and a type's (may_alias, cdecl). Clang ignores such an
                        // attribute in a type name, with -Wignored-attributes (#3820, tape_cc_type_name): the name
                        // decides it here, as it is read, where a window's end can't hide it.
                        switch (action)
                        {
                            case TAPE_ATTRIBUTE_PACKED:
                                // (packed takes no arguments: clang's error, #4343.)
                                if (arguments)
                                {
                                    tape_cc_bail(cc, "a packed attribute with arguments");
                                }
                                attributes->flags |= BUSTER_TAPE_ATTR_PACKED | BUSTER_TAPE_ATTR_DECLARATION;
                                cc->declared_alignment = 1;
                                break;
                            case TAPE_ATTRIBUTE_TARGET: attributes->flags |= BUSTER_TAPE_ATTR_TARGET | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_ALWAYS_INLINE: attributes->flags |= BUSTER_TAPE_ATTR_ALWAYS_INLINE | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_FLATTEN: attributes->flags |= BUSTER_TAPE_ATTR_FLATTEN | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_NORETURN: attributes->flags |= BUSTER_TAPE_ATTR_NORETURN; break;
                            case TAPE_ATTRIBUTE_PURE: attributes->flags |= BUSTER_TAPE_ATTR_PURE | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_MUST_USE: attributes->flags |= BUSTER_TAPE_ATTR_MUST_USE | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_DEPRECATED: attributes->flags |= BUSTER_TAPE_ATTR_DEPRECATED | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_WEAK:
                                attributes->flags |= BUSTER_TAPE_ATTR_WEAK | BUSTER_TAPE_ATTR_DECLARATION;
                                break;
                            case TAPE_ATTRIBUTE_USED: attributes->flags |= BUSTER_TAPE_ATTR_USED | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_MODE: attributes->flags |= BUSTER_TAPE_ATTR_MODE | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_MUSTTAIL:
                                // A return statement's alone (tape_cc_musttail): anywhere else, clang's error.
                                tape_cc_bail(cc, "a musttail attribute on a declaration");
                                break;
                            case TAPE_ATTRIBUTE_FALLTHROUGH:
                                // Only a statement's (tape_cc_statement, which doesn't come here): on a declaration,
                                // the full pipeline refuses it (#3820).
                                tape_cc_bail(cc, "a fallthrough attribute on a declaration");
                                break;
                            case TAPE_ATTRIBUTE_NODEBUG: attributes->flags |= BUSTER_TAPE_ATTR_NODEBUG | BUSTER_TAPE_ATTR_DECLARATION; break;
                            // (Its argument is looked at here and skipped below with the others'.)
                            case TAPE_ATTRIBUTE_CLEANUP:
                                attributes->flags |= BUSTER_TAPE_ATTR_DECLARATION;
                                tape_cc_attribute_cleanup(cc, attributes, arguments);
                                break;
                            case TAPE_ATTRIBUTE_TRANSPARENT_UNION:
                                attributes->flags |= BUSTER_TAPE_ATTR_TRANSPARENT | BUSTER_TAPE_ATTR_DECLARATION;
                                attributes->mode |= BUSTER_TAPE_MODE_TRANSPARENT;
                                break;
                            case TAPE_ATTRIBUTE_FUNCTION: attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_HOT: attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION | BUSTER_TAPE_ATTR_HOT | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_COLD: attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION | BUSTER_TAPE_ATTR_COLD | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_DIAGNOSE:
                            {
                                attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION_ALONE | BUSTER_TAPE_ATTR_DECLARATION;
                                TapeRareAttributes* const rare = tape_cc_rare_make(cc, attributes);
                                if (rare != NULL)
                                {
                                    rare->diagnose = 1;
                                }
                                break;
                            }
                            // (no_sanitize is a global variable's too, for some sanitizers: wider, it leaves there.)
                            case TAPE_ATTRIBUTE_NO_SANITIZE: attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_UNAVAILABLE: attributes->flags |= BUSTER_TAPE_ATTR_DEPRECATED | BUSTER_TAPE_ATTR_UNAVAILABLE | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_NONNULL: attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_MALLOC: attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION | BUSTER_TAPE_ATTR_MALLOC | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_ARTIFICIAL: attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION | BUSTER_TAPE_ATTR_ARTIFICIAL | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_NOTHROW: attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION_LIKE | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_FORMAT: attributes->flags |= BUSTER_TAPE_ATTR_FUNCTION_LIKE | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_NONSTRING: attributes->flags |= BUSTER_TAPE_ATTR_NONSTRING | BUSTER_TAPE_ATTR_DECLARATION; break;
                            case TAPE_ATTRIBUTE_VECTOR_SIZE: break;
                            case TAPE_ATTRIBUTE_TYPE: break;
                            case TAPE_ATTRIBUTE_RETURNS_NONNULL:
                                // A call of such a function compared with null is -Wtautological-pointer-compare's, and
                                // one as a truth -Wpointer-bool-conversion's: the path keeps no mark for its calls'
                                // values (#4730; wider: one never so used; glibc's headers use none).
                                tape_cc_bail_warning(cc, "a returns_nonnull function, whose calls' null comparisons and truths the path doesn't follow");
                                attributes->flags |= BUSTER_TAPE_ATTR_DECLARATION;
                                break;
                            default: attributes->flags |= BUSTER_TAPE_ATTR_DECLARATION; break;
                        }
                        if (action == TAPE_ATTRIBUTE_MODE)
                        {
                            // The mode's name: an integer's size, or a type the path doesn't have. Anything but one
                            // identifier is clang's error ("takes one argument", "requires an identifier", #4717).
                            if (!arguments || tape_cc_peek(cc, 1) != TAPE_IDENT || tape_cc_peek(cc, 2) != TAPE_RPAREN)
                            {
                                tape_cc_bail(cc, "a mode attribute without one identifier");
                            }
                            cc->pos += arguments;
                            attributes->mode = 0xff;
                            if (arguments && tape_cc_peek(cc, 0) == TAPE_IDENT)
                            {
                                attributes->mode = tape_cc_mode_size(cc, cc->data[cc->pos]) | (tape_cc_mode_float(cc, cc->data[cc->pos]) ? BUSTER_TAPE_MODE_FLOAT : 0u);
                            }
                            if (arguments)
                            {
                                tape_cc_skip_parens(cc);
                            }
                        }
                        else if (action == TAPE_ATTRIBUTE_ALIGNED)
                        {
                            cc->declared_alignment = 1;
                            if (arguments)
                            {
                                cc->pos += 1;
                                const int64_t value = tape_cc_const_int_value(cc);
                                tape_cc_expect(cc, TAPE_RPAREN, "expected ) after an alignment");
                                if (value <= 0 || value > 4096 || (value & (value - 1)) != 0)
                                {
                                    tape_cc_bail(cc, "an alignment the path doesn't make");
                                }
                                else if ((uint32_t)value > attributes->aligned)
                                {
                                    attributes->aligned = (uint32_t)value;
                                }
                            }
                            else if (attributes->aligned < 16u)
                            {
                                attributes->aligned = 16;
                            }
                        }
                        else if (action == TAPE_ATTRIBUTE_FORMAT)
                        {
                            tape_cc_attribute_format(cc, attributes, arguments);
                        }
                        else if (action == TAPE_ATTRIBUTE_NONNULL)
                        {
                            tape_cc_attribute_nonnull(cc, attributes, arguments);
                        }
                        else if (action == TAPE_ATTRIBUTE_ALLOC_SIZE || action == TAPE_ATTRIBUTE_ALLOC_ALIGN || action == TAPE_ATTRIBUTE_FORMAT_ARG)
                        {
                            tape_cc_attribute_indices(cc, attributes, arguments, action);
                        }
                        else if (action == TAPE_ATTRIBUTE_SENTINEL)
                        {
                            tape_cc_attribute_sentinel(cc, attributes, arguments);
                        }
                        else if (action == TAPE_ATTRIBUTE_NO_SANITIZE)
                        {
                            tape_cc_attribute_no_sanitize(cc, arguments);
                        }
                        else if (action == TAPE_ATTRIBUTE_UNKNOWN)
                        {
                            // Ignored by clang, with -Wunknown-attributes (#4351).
                            tape_cc_bail_warning(cc, "an attribute clang doesn't know (-Wunknown-attributes)");
                            cc->pos += arguments;
                            if (arguments)
                            {
                                tape_cc_skip_parens(cc);
                            }
                        }
                        else if (__builtin_expect(arguments, 0) && (action == TAPE_ATTRIBUTE_BARE || action == TAPE_ATTRIBUTE_FUNCTION || action == TAPE_ATTRIBUTE_HOT ||
                                                                    action == TAPE_ATTRIBUTE_COLD || action == TAPE_ATTRIBUTE_FLATTEN || action == TAPE_ATTRIBUTE_NOTHROW ||
                                                                    action == TAPE_ATTRIBUTE_ARTIFICIAL || action == TAPE_ATTRIBUTE_NONSTRING ||
                                                                    action == TAPE_ATTRIBUTE_NORETURN || action == TAPE_ATTRIBUTE_WEAK || action == TAPE_ATTRIBUTE_USED ||
                                                                    action == TAPE_ATTRIBUTE_PURE || action == TAPE_ATTRIBUTE_ALWAYS_INLINE || action == TAPE_ATTRIBUTE_TYPE ||
                                                                    action == TAPE_ATTRIBUTE_NODEBUG || action == TAPE_ATTRIBUTE_NOESCAPE))
                        {
                            // An attribute that takes no arguments given some: clang's error (#4351, #4717).
                            tape_cc_bail(cc, "arguments to an attribute that takes none");
                            listing = false;
                        }
                        else if (__builtin_expect(arguments, 0) && action == TAPE_ATTRIBUTE_MALLOC)
                        {
                            // malloc's deallocator (or returns_nonnull's arguments): clang ignores it with a warning, or
                            // refuses it where it is no function (#4717; wider under -w).
                            tape_cc_bail(cc, "a malloc attribute with arguments, or returns_nonnull with any");
                            listing = false;
                        }
                        else if (__builtin_expect(action == TAPE_ATTRIBUTE_NOESCAPE, 0))
                        {
                            // A pointer parameter's alone, -Wignored-attributes elsewhere: the path doesn't tell a
                            // parameter's attribute from a member's or a local's (wider: a pointer parameter's leaves
                            // too where warnings are on).
                            tape_cc_bail_warning(cc, "a noescape attribute (-Wignored-attributes but on a pointer parameter)");
                        }
                        else if (action == TAPE_ATTRIBUTE_MUST_USE || action == TAPE_ATTRIBUTE_DEPRECATED || action == TAPE_ATTRIBUTE_UNAVAILABLE ||
                                 action == TAPE_ATTRIBUTE_DIAGNOSE)
                        {
                            tape_cc_attribute_strings(cc, arguments, action == TAPE_ATTRIBUTE_DIAGNOSE ? 1u : 0u, action == TAPE_ATTRIBUTE_DEPRECATED ? 2u : 1u);
                        }
                        else if (action == TAPE_ATTRIBUTE_VECTOR_SIZE || action == TAPE_ATTRIBUTE_EXT_VECTOR)
                        {
                            tape_cc_attribute_vector_size(cc, attributes, arguments, action == TAPE_ATTRIBUTE_EXT_VECTOR);
                        }
                        else if (action == TAPE_ATTRIBUTE_SECTION)
                        {
                            tape_cc_attribute_section(cc, attributes, arguments);
                        }
                        else if (action == TAPE_ATTRIBUTE_TLS_MODEL)
                        {
                            // tls_model("...") (#4907): recorded for the declaration's thread-local objects'
                            // access sequences (tape_cc_tls_address); an unknown model leaves to the full pipeline.
                            cc->pos += arguments;
                            if (!arguments || tape_cc_peek(cc, 0) != TAPE_STRING)
                            {
                                tape_cc_bail(cc, "a tls_model attribute without its string");
                            }
                            else
                            {
                                tape_cc_unevaluated_string(cc);
                                const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
                                const char* const text = (const char*)cc->tape->string_bytes + string->offset;
                                const uint32_t model = string->length == 14u && memcmp(text, "global-dynamic", 14) == 0 ? 1u :
                                                       string->length == 13u && memcmp(text, "local-dynamic", 13) == 0 ? 2u :
                                                       string->length == 12u && memcmp(text, "initial-exec", 12) == 0 ? 3u :
                                                       string->length == 10u && memcmp(text, "local-exec", 10) == 0 ? 4u :
                                                                                                                   0u;
                                if (model == 0)
                                {
                                    tape_cc_bail(cc, "a tls_model the path doesn't make");
                                }
                                else
                                {
                                    TapeRareAttributes* const rare = tape_cc_rare_make(cc, attributes);
                                    if (rare != NULL)
                                    {
                                        rare->tls_model = model;
                                    }
                                }
                                cc->pos += 1;
                                tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a tls_model");
                            }
                        }
                        else if (action == TAPE_ATTRIBUTE_VISIBILITY)
                        {
                            cc->pos += arguments;
                            if (!arguments || tape_cc_peek(cc, 0) != TAPE_STRING)
                            {
                                tape_cc_bail(cc, "a visibility attribute without its string");
                            }
                            else
                            {
                                tape_cc_unevaluated_string(cc);
                                const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
                                const char* const text = (const char*)cc->tape->string_bytes + string->offset;
                                // (`internal` is `hidden` in the object, as clang writes it and the direct path does.)
                                attributes->flags |= BUSTER_TAPE_ATTR_VISIBILITY;
                                if ((string->length == 6u && memcmp(text, "hidden", 6) == 0) || (string->length == 8u && memcmp(text, "internal", 8) == 0))
                                {
                                    attributes->flags |= BUSTER_TAPE_ATTR_HIDDEN;
                                }
                                else if (string->length == 9u && memcmp(text, "protected", 9) == 0)
                                {
                                    attributes->flags |= BUSTER_TAPE_ATTR_PROTECTED;
                                }
                                else if (!(string->length == 7u && memcmp(text, "default", 7) == 0))
                                {
                                    tape_cc_bail(cc, "a visibility the path doesn't make");
                                }
                                cc->pos += 1;
                                tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a visibility");
                            }
                        }
                        else if (action == TAPE_ATTRIBUTE_ALIAS)
                        {
                            // alias("name"): the declared symbol is another name of one the unit defines.
                            cc->pos += arguments;
                            // (A symbol's name, as the object has it: an asm label's where the target has one.)
                            const TapeString* const string = arguments && tape_cc_peek(cc, 0) == TAPE_STRING ? cc->tape->strings + cc->data[cc->pos] : NULL;
                            const uint32_t target = string != NULL && string->prefix == 0 && string->length != 0 ? tape_object_name(cc->compiled, (const char*)cc->tape->string_bytes + string->offset, string->length) : 0;
                            if (target == 0)
                            {
                                tape_cc_bail(cc, "an alias attribute the path doesn't read");
                            }
                            else
                            {
                                tape_cc_unevaluated_string(cc);
                                // (Beside a weakref, the first name given is the one, as clang's first AliasAttr.)
                                const bool kept = (attributes->alias & BUSTER_TAPE_ALIAS_WEAKREF) != 0 && (attributes->alias & ~BUSTER_TAPE_ALIAS_WEAKREF) != 0;
                                if (__builtin_expect((attributes->alias & BUSTER_TAPE_ALIAS_WEAKREF) == 0 && attributes->alias != 0, 0))
                                {
                                    // Two aliases: clang's "definition ... cannot also be an alias" (#4717).
                                    tape_cc_bail(cc, "two alias attributes on one declaration");
                                }
                                attributes->alias = kept ? attributes->alias : (attributes->alias & BUSTER_TAPE_ALIAS_WEAKREF) | target;
                                cc->pos += 1;
                                tape_cc_expect(cc, TAPE_RPAREN, "expected ) after an alias's name");
                            }
                        }
                        else if (action >= (uint32_t)TAPE_ATTRIBUTE_CONSTRUCTOR)
                        {
                            tape_cc_attribute_last(cc, attributes, arguments, action);
                        }
                        else if (action == TAPE_ATTRIBUTE_TARGET && arguments && tape_cc_peek(cc, 1) == TAPE_STRING && tape_cc_string_is(cc, cc->pos + 1u, "default"))
                        {
                            // target("default") makes the function multiversioned: the full pipeline's (#3820).
                            tape_cc_bail(cc, "a multiversioned function (target(\"default\"))");
                            listing = false;
                        }
                        else if (action == TAPE_ATTRIBUTE_TARGET && arguments && tape_cc_peek(cc, 1) == TAPE_STRING && tape_cc_target_arch(cc, cc->pos + 1u))
                        {
                            // target("arch=..."): an always_inline function's call is clang's error where the caller's
                            // features aren't that processor's every one, which the path doesn't compare (#3820; wider:
                            // any such function).
                            tape_cc_bail(cc, "a target attribute naming a processor");
                            listing = false;
                        }
                        else if (action == TAPE_ATTRIBUTE_TARGET && arguments && tape_cc_peek(cc, 1) == TAPE_STRING && tape_cc_peek(cc, 2) == TAPE_RPAREN)
                        {
                            // Its features, as the driver reads the string (#3820): one clang ignores, with a warning,
                            // is no target attribute at all.
                            attributes->target = tape_cc_target_string(cc, cc->pos + 1u);
                            attributes->target_string = cc->data[cc->pos + 1u] + 1u;
                            attributes->flags &= attributes->target != 0 ? ~0u : ~BUSTER_TAPE_ATTR_TARGET;
                            cc->pos += 1;
                            tape_cc_skip_parens(cc);
                        }
                        else if (action == TAPE_ATTRIBUTE_TARGET)
                        {
                            // Anything but one string: clang's error ("takes one argument", "expected string literal").
                            tape_cc_bail(cc, "a target attribute without one string");
                            cc->pos += arguments;
                            if (arguments)
                            {
                                tape_cc_skip_parens(cc);
                            }
                        }
                        else if (arguments)
                        {
                            cc->pos += 1;
                            tape_cc_skip_parens(cc);
                        }
                    }
                }
            }
            tape_cc_expect(cc, TAPE_RPAREN, "expected )) after an attribute list");
            tape_cc_expect(cc, TAPE_RPAREN, "expected )) after an attribute list");
        }
        else if (kind == TAPE_KW_ALIGNAS)
        {
            tape_cc_alignas(cc, attributes);
        }
        else
        {
            more = false;
        }
    }
}

// An asm label at the current `asm`: the symbol's name, adjacent strings joined. Only a declaration's declarator takes
// one, right where it ends and before its attributes (tape_cc_declarator_complex, TapeDeclarator.label): anywhere else
// the `asm` is a token no reader takes, as clang refuses it there (a parameter's, a member's, a second one, #4712).
static __attribute__((noinline)) void tape_cc_asm_label(TapeCC* cc, TapeAttributes* attributes)
{
    cc->pos += 1;
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after asm");
    char name[512];
    uint32_t length = 0;
    while (tape_cc_peek(cc, 0) == TAPE_STRING)
    {
        const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
        if (string->prefix != 0 || length + string->length >= sizeof(name))
        {
            tape_cc_bail(cc, "an asm label the path doesn't read");
        }
        else
        {
            memcpy(name + length, cc->tape->string_bytes + string->offset, string->length);
            length += string->length;
        }
        cc->pos += 1;
    }
    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after an asm label");
    if (length == 0)
    {
        tape_cc_bail(cc, "an empty asm label");
    }
    else
    {
        attributes->asm_name = tape_object_name(cc->compiled, name, length);
        if (memchr(name, '.', length) != NULL && attributes->asm_name != 0)
        {
            tape_cc_static_label_check(cc, attributes->asm_name, 0, 0);
        }
    }
}

// What a declaration declares, for the attributes clang takes on some kinds alone (tape_cc_attribute_subject).
typedef enum TapeSubject
{
    TAPE_SUBJECT_FUNCTION,     // a function's declaration (not a typedef of a function's type)
    TAPE_SUBJECT_OBJECT,       // an object with static storage that the declaration may define
    TAPE_SUBJECT_EXTERN,       // an extern object's declaration, which defines nothing
    TAPE_SUBJECT_AUTOMATIC,    // a block's automatic object
    TAPE_SUBJECT_TYPEDEF,
    TAPE_SUBJECT_MEMBER,       // a record's member (#4717)
    TAPE_SUBJECT_PARAMETER,    // a function's parameter (#4717)
} TapeSubject;

// The flags that may ask tape_cc_attribute_subject anything of a declaration that isn't a function's; a function's
// asks for BUSTER_TAPE_ATTR_FUNCTION_ASKED alone.
#define BUSTER_TAPE_ATTR_SUBJECT (BUSTER_TAPE_ATTR_FUNCTION | BUSTER_TAPE_ATTR_PURE | BUSTER_TAPE_ATTR_ALWAYS_INLINE | BUSTER_TAPE_ATTR_FLATTEN | \
                                  BUSTER_TAPE_ATTR_FUNCTION_LIKE | BUSTER_TAPE_ATTR_NORETURN | BUSTER_TAPE_ATTR_NONSTRING | BUSTER_TAPE_ATTR_USED | \
                                  BUSTER_TAPE_ATTR_DEPRECATED | BUSTER_TAPE_ATTR_PLACED | BUSTER_TAPE_ATTR_WEAK | BUSTER_TAPE_ATTR_VISIBILITY | \
                                  BUSTER_TAPE_ATTR_MUST_USE | BUSTER_TAPE_ATTR_PACKED)
#define BUSTER_TAPE_ATTR_FUNCTION_ASKED (BUSTER_TAPE_ATTR_MALLOC | BUSTER_TAPE_ATTR_ARTIFICIAL | BUSTER_TAPE_ATTR_NONSTRING | BUSTER_TAPE_ATTR_MUST_USE | \
                                         BUSTER_TAPE_ATTR_PACKED)

// An attribute clang ignores on what this declaration declares, with -Wignored-attributes (#4344), or a deprecated
// declaration other than a function's (-Wdeprecated-declarations): `flags` its attributes', `type` the declared type.
// clang's rule where the path holds what it reads, and wider where it doesn't:
// - noinline, cold, hot, leaf, returns_twice, no_instrument_function, const, pure, always_inline, malloc, artificial
//   and nonnull are a function's alone (flatten's elsewhere is clang's error). malloc asks for a pointer result and
//   artificial for an inline function. (nonnull is wider: clang takes it on a pointer to a function with a pointer
//   parameter.)
// - nothrow, format and noreturn are a function's or a pointer to one's (noreturn wider: clang takes it deeper too).
// - nonstring is a character array's or a pointer to a character's.
// - packed is a record's or a member's alone (#4744): clang takes it on a declaration's type specifiers there, and
//   ignores it with -Wignored-attributes on an object, a typedef, a parameter, a local and a function.
// - used is a function's or an object's with static storage that the declaration may define.
// - section is a function's or an object's with static storage (clang's error elsewhere), and constructor and
//   destructor a function's alone (#4252).
// - deprecated leaves wherever it isn't a function's or a typedef's: clang speaks where the name is used, which the
//   path doesn't follow for objects, tags, members and parameters (wider: an unused one leaves too). A function's
//   use is asked at its call and its decay (BUSTER_TAPE_CALL_DEPRECATED), and a typedef's name is bound as no type's
//   (TAPE_VALUE_DEPRECATED, tape_cc_declaration), so that a use of it leaves (#4252: clang's avx512bf16intrin.h has
//   one, __bfloat16, which every unit that includes immintrin.h declares and none of the compiler's uses).
// A noreturn attribute's function type, or pointer to one (#4720): its own copy of the function's record, marked
// BUSTER_TAPE_MARK_NORETURN, under the same decorations. Clang's type keeps the attribute, and converting a pointer to a
// function without it to a pointer to one with it is clang's error (tape_cc_qualifier_check). A deeper pointer keeps
// its type (wider).
static __attribute__((noinline, cold)) uint32_t tape_cc_noreturn_type(TapeCC* cc, uint32_t type)
{
    TapeType record = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT];
    uint32_t result = type;
    if ((type & BUSTER_TAPE_TYPE_DEPTH) <= 1u && record.kind == TAPE_TYPE_FUNCTION && (record.marks & BUSTER_TAPE_MARK_NORETURN) == 0)
    {
        record.marks |= BUSTER_TAPE_MARK_NORETURN;
        const uint32_t copy = tape_cc_type_new(cc, record, TAPE_CLASS_FUNCTION);
        result = copy == BUSTER_TAPE_T_UNSUPPORTED ? type : (copy & ~BUSTER_TAPE_TYPE_DECORATION) | (type & BUSTER_TAPE_TYPE_DECORATION);
    }
    return result;
}

// The declaration's type, a noreturn attribute's own where it is a function's or a pointer to one's, but a function's.
static __attribute__((noinline, cold)) uint32_t tape_cc_attribute_subject(TapeCC* cc, uint32_t flags, uint32_t type, TapeSubject subject, bool inline_function,
                                                                           bool sentinel)
{
    uint32_t result = type;
    const uint32_t cls = tape_cc_class(cc, type);
    const bool function = subject == TAPE_SUBJECT_FUNCTION;
    // packed where clang ignores it (#4744): a member's alone takes it here (a record's own is tape_cc_record_attributes').
    if ((flags & BUSTER_TAPE_ATTR_PACKED) != 0 && subject != TAPE_SUBJECT_MEMBER)
    {
        tape_cc_bail_warning(cc, "a packed attribute on something that isn't a record or a member (-Wignored-attributes)");
    }
    const bool function_pointer = cls == TAPE_CLASS_FUNCTION || (cls == TAPE_CLASS_PTR && tape_cc_class(cc, tape_cc_pointee(cc, type)) == TAPE_CLASS_FUNCTION);
    uint32_t element = type;
    while (tape_cc_class(cc, element) == TAPE_CLASS_ARRAY)
    {
        element = cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].inner;
    }
    const uint32_t character = cls == TAPE_CLASS_PTR ? tape_cc_class(cc, tape_cc_pointee(cc, type)) : element != type ? tape_cc_class(cc, element) : TAPE_CLASS_UNSUPPORTED;
    const bool string = character == TAPE_CLASS_I8 || character == TAPE_CLASS_U8;
    if (function)
    {
        const uint32_t result = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner;
        if ((flags & BUSTER_TAPE_ATTR_MALLOC) != 0 && tape_cc_class(cc, result) != TAPE_CLASS_PTR)
        {
            tape_cc_bail_warning(cc, "a malloc attribute on a function whose result isn't a pointer, or a returns_nonnull one (-Wignored-attributes)");
        }
        if ((flags & BUSTER_TAPE_ATTR_ARTIFICIAL) != 0 && !inline_function)
        {
            tape_cc_bail_warning(cc, "an artificial attribute on a function that isn't inline (-Wignored-attributes)");
        }
        if ((flags & BUSTER_TAPE_ATTR_NONSTRING) != 0)
        {
            tape_cc_bail_warning(cc, "a nonstring attribute on a function (-Wignored-attributes)");
        }
        // warn_unused_result on a function without a return value (#4744), and sentinel on one that isn't
        // variadic: each ignored with its warning, which the full pipeline gives.
        if ((flags & BUSTER_TAPE_ATTR_MUST_USE) != 0 && tape_cc_class(cc, result) == TAPE_CLASS_VOID)
        {
            tape_cc_bail_warning(cc, "a warn_unused_result attribute on a function without a return value (-Wignored-attributes)");
        }
        if (sentinel && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_VARIADIC) == 0)
        {
            tape_cc_bail_warning(cc, "a sentinel attribute on a function that isn't variadic (-Wignored-attributes)");
        }
        if ((flags & BUSTER_TAPE_ATTR_PACKED) != 0)
        {
            // packed on a function declaration: clang's -Wignored-attributes (#4744).
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_IGNORED_ATTRIBUTES, "a packed attribute on a function (-Wignored-attributes)");
        }
    }
    else
    {
        if ((flags & BUSTER_TAPE_ATTR_FLATTEN) != 0)
        {
            tape_cc_bail(cc, "a flatten attribute on something that isn't a function");
        }
        if ((flags & (BUSTER_TAPE_ATTR_FUNCTION | BUSTER_TAPE_ATTR_PURE | BUSTER_TAPE_ATTR_ALWAYS_INLINE)) != 0)
        {
            tape_cc_bail_warning(cc, "a function's attribute on something that isn't a function (-Wignored-attributes)");
        }
        if ((flags & (BUSTER_TAPE_ATTR_FUNCTION_LIKE | BUSTER_TAPE_ATTR_NORETURN)) != 0 && !function_pointer)
        {
            tape_cc_bail_warning(cc, "a function's or a function pointer's attribute on something else (-Wignored-attributes)");
        }
        else if ((flags & BUSTER_TAPE_ATTR_NORETURN) != 0)
        {
            result = tape_cc_noreturn_type(cc, type);
        }
        if ((flags & BUSTER_TAPE_ATTR_NONSTRING) != 0 && !string)
        {
            tape_cc_bail_warning(cc, "a nonstring attribute on something that isn't a character array (-Wignored-attributes)");
        }
        if ((flags & BUSTER_TAPE_ATTR_USED) != 0 && subject != TAPE_SUBJECT_OBJECT)
        {
            tape_cc_bail_warning(cc, "a used attribute on something without static storage, or on a declaration that defines nothing (-Wignored-attributes)");
        }
        if ((flags & BUSTER_TAPE_ATTR_PLACED) != 0 && subject != TAPE_SUBJECT_OBJECT && subject != TAPE_SUBJECT_EXTERN)
        {
            // (A section there is clang's error, a constructor or a destructor -Wignored-attributes'; an object's
            // with static storage is tape_cc_placed's, #4252.)
            tape_cc_bail(cc, "a section, constructor, destructor or preserve_most attribute on something without static storage");
        }
        if ((flags & BUSTER_TAPE_ATTR_DEPRECATED) != 0 && subject != TAPE_SUBJECT_TYPEDEF)
        {
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_DEPRECATED_DECLARATIONS, "a deprecated declaration that isn't a function's or a typedef's (-Wdeprecated-declarations)");
        }
        // (#4717: weak on a member or a typedef, visibility on a typedef, warn_unused_result on anything but a function,
        // a function's pointer or a typedef: clang ignores each with -Wignored-attributes. A block's weak object is
        // refused where its linkage is read.)
        if ((flags & BUSTER_TAPE_ATTR_WEAK) != 0 && (subject == TAPE_SUBJECT_MEMBER || subject == TAPE_SUBJECT_TYPEDEF))
        {
            tape_cc_bail_warning(cc, "a weak attribute on a member or a typedef (-Wignored-attributes)");
        }
        if ((flags & BUSTER_TAPE_ATTR_VISIBILITY) != 0 && subject == TAPE_SUBJECT_TYPEDEF)
        {
            tape_cc_bail_warning(cc, "a visibility attribute on a typedef (-Wignored-attributes)");
        }
        if ((flags & BUSTER_TAPE_ATTR_MUST_USE) != 0 && !function_pointer && subject != TAPE_SUBJECT_TYPEDEF)
        {
            tape_cc_bail_warning(cc, "a warn_unused_result attribute on an object (-Wignored-attributes)");
        }
        // warn_unused_result on a function without a return value through a typedef or a pointer (#4744), and
        // sentinel off a variadic function or a function pointer to one.
        if ((flags & BUSTER_TAPE_ATTR_MUST_USE) != 0 && function_pointer)
        {
            const uint32_t pointed_type = cls == TAPE_CLASS_PTR ? tape_cc_unqualified(tape_cc_pointee(cc, type)) : type;
            const uint32_t pointed_result = cc->types[pointed_type >> BUSTER_TAPE_TYPE_SHIFT].inner;
            if (tape_cc_class(cc, pointed_result) == TAPE_CLASS_VOID)
            {
                tape_cc_bail_warning(cc, "a warn_unused_result attribute on a function without a return value (-Wignored-attributes)");
            }
        }
        else if ((flags & BUSTER_TAPE_ATTR_MUST_USE) != 0 && subject == TAPE_SUBJECT_TYPEDEF && cls == TAPE_CLASS_FUNCTION &&
                 tape_cc_class(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner) == TAPE_CLASS_VOID)
        {
            tape_cc_bail_warning(cc, "a warn_unused_result attribute on a function without a return value (-Wignored-attributes)");
        }
        if (sentinel && !function_pointer)
        {
            tape_cc_bail_warning(cc, "a sentinel attribute on something that isn't a function (-Wignored-attributes)");
        }
        else if (sentinel && cls == TAPE_CLASS_PTR)
        {
            const uint32_t pointed_type = tape_cc_unqualified(tape_cc_pointee(cc, type));
            if (pointed_type != BUSTER_TAPE_T_UNSUPPORTED &&
                (cc->types[pointed_type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_VARIADIC) == 0)
            {
                tape_cc_bail_warning(cc, "a sentinel attribute on a function that isn't variadic (-Wignored-attributes)");
            }
        }
        // packed on anything but a member (a record's own packed its tag reader takes, #4744): clang's
        // -Wignored-attributes on an object, a typedef, a parameter and a local.
        if ((flags & BUSTER_TAPE_ATTR_PACKED) != 0 && subject != TAPE_SUBJECT_MEMBER)
        {
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_IGNORED_ATTRIBUTES,
                               "a packed attribute on something that isn't a record or a member (-Wignored-attributes)");
        }
    }
    return result;
}

static void tape_cc_transparent_mark(TapeCC* cc, uint32_t type);

// A record's own attributes, after its keyword or its body, that the path doesn't take. transparent_union said of a
// union is its definition's (c_tape_transparent.c, #4243), and a struct's or an enum's leaves. A deprecated tag leaves
// where it is declared (#4344): clang speaks where it is used, which the path doesn't follow (wider). A mode, which
// clang refuses there, and what only a declaration takes (hot, cold, error, warning, flatten, alloc_size, alloc_align,
// format_arg, unavailable) leave too (#4351).
static __attribute__((noinline, cold)) void tape_cc_record_attributes(TapeCC* cc, const TapeAttributes* attributes)
{
    const uint32_t flags = attributes->flags;
    if (((attributes->mode & 0xffu) | (flags & (BUSTER_TAPE_ATTR_REFUSED | BUSTER_TAPE_ATTR_FLATTEN | BUSTER_TAPE_ATTR_PLACED))) != 0)
    {
        tape_cc_bail(cc, "a record with a mode attribute or one only a declaration takes");
    }
    if ((flags & BUSTER_TAPE_ATTR_TRANSPARENT) != 0)
    {
        tape_cc_bail(cc, "a transparent_union attribute on a struct or an enum (-Wignored-attributes)");
    }
    if ((flags & BUSTER_TAPE_ATTR_DEPRECATED) != 0)
    {
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_DEPRECATED_DECLARATIONS, "a deprecated tag (-Wdeprecated-declarations)");
    }
    // warn_unused_result on a tag: a discarded call that returns its type is clang's -Wunused-value, at a call the path
    // doesn't follow to the type (#4728; wider: a tag never returned).
    if ((flags & BUSTER_TAPE_ATTR_MUST_USE) != 0)
    {
        tape_cc_bail_warning(cc, "a warn_unused_result attribute on a tag (-Wunused-value)");
    }
    if ((flags & BUSTER_TAPE_ATTR_WEAK) != 0)
    {
        // clang's -Wignored-attributes (#4717).
        tape_cc_bail_warning(cc, "a weak attribute on a tag (-Wignored-attributes)");
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Declaration specifiers.

// _Atomic(type name)'s operand, after its `(`, read to the `)` that matches it (#4343). The operand may not be void,
// an incomplete type, an array, a function or a qualified type: clang's errors. It is read from its tokens (the
// specifiers' reader can't read a type name inside its own list): keywords, qualifiers, `*`, a typedef's name and a
// tag. Any other token (a declarator's parentheses or brackets, an attribute) leaves the unit, wider than clang.
static __attribute__((noinline, cold)) void tape_cc_atomic_type_name(TapeCC* cc)
{
    uint32_t depth = 1;
    uint32_t stars = 0;
    bool qualified = false;    // a qualifier since the last `*` (or with none): the operand's own
    bool unfit = false;        // void, an incomplete type, an array, a function or a qualified typedef, as the base
    bool unread = false;
    bool tagged = false;       // the token before was struct, union or enum
    bool empty = true;         // `_Atomic( )`: no type name, clang's error (#4711)
    while (depth != 0)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_EOF)
        {
            tape_cc_bail(cc, "the unit ends inside parentheses");
            depth = 0;
        }
        else if (kind == TAPE_RPAREN && depth == 1u)
        {
            depth = 0;
            cc->pos += 1;
        }
        else
        {
            if (kind == TAPE_IDENT && tagged)
            {
                const uint32_t tag = cc->tags[cc->data[cc->pos]];
                unfit |= tag == 0 || !tape_cc_type_complete(cc, tag);
            }
            else if (kind == TAPE_IDENT)
            {
                const TapeValue* const binding = cc->bindings + cc->data[cc->pos];
                BUSTER_TAPE_WALL_TYPEDEF_NAMED(cc, cc->data[cc->pos]);
                const uint32_t type = binding->type;
                const uint32_t cls = binding->kind == TAPE_VALUE_TYPEDEF ? tape_cc_class(cc, type) : TAPE_CLASS_UNSUPPORTED;
                unread |= binding->kind != TAPE_VALUE_TYPEDEF;
                unfit |= !tape_cc_type_complete(cc, type) || tape_cc_own_qualifiers(type) != 0 || (binding->flags >> 7) != 0 ||
                         (BUSTER_TAPE_CLASS_BIT(cls) & (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_VOID) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_ARRAY) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_FUNCTION))) != 0;
            }
            else if (kind == TAPE_STAR)
            {
                stars += 1;
                qualified = false;
            }
            else if (kind == TAPE_KW_CONST || kind == TAPE_KW_VOLATILE || kind == TAPE_KW_RESTRICT)
            {
                qualified = true;
            }
            else
            {
                unfit |= kind == TAPE_KW_VOID;
                unread |= !((kind >= TAPE_KW_VOID && kind <= TAPE_KW_INT128) || kind == TAPE_KW_STRUCT || kind == TAPE_KW_UNION || kind == TAPE_KW_ENUM);
            }
            tagged = kind == TAPE_KW_STRUCT || kind == TAPE_KW_UNION || kind == TAPE_KW_ENUM;
            depth += kind == TAPE_LPAREN;
            depth -= kind == TAPE_RPAREN;
            empty = false;
            if (kind == TAPE_STRING)
            {
                tape_cc_unevaluated_string(cc);
            }
            cc->pos += 1;
        }
    }
    if (unread || qualified || empty || (stars == 0 && unfit))
    {
        tape_cc_bail(cc, "an _Atomic of a type it doesn't apply to, or one the path doesn't read");
    }
}

#define BUSTER_TAPE_SPEC_VOID      0x0001u
#define BUSTER_TAPE_SPEC_CHAR      0x0002u
#define BUSTER_TAPE_SPEC_SHORT     0x0004u
#define BUSTER_TAPE_SPEC_INT       0x0008u
#define BUSTER_TAPE_SPEC_LONG      0x0010u
#define BUSTER_TAPE_SPEC_LONG2     0x0020u
#define BUSTER_TAPE_SPEC_FLOAT     0x0040u
#define BUSTER_TAPE_SPEC_DOUBLE    0x0080u
#define BUSTER_TAPE_SPEC_SIGNED    0x0100u
#define BUSTER_TAPE_SPEC_UNSIGNED  0x0200u
#define BUSTER_TAPE_SPEC_BOOL      0x0400u
#define BUSTER_TAPE_SPEC_OTHER     0x0800u // a typedef's, a record's, an enum's or a refused type: TapeSpec.type has it
#define BUSTER_TAPE_SPEC_REFUSED   0x1000u // _Complex, _Atomic, _Float16 and __bf16: no layout on Tape
#define BUSTER_TAPE_SPEC_INT128    0x2000u
#define BUSTER_TAPE_SPEC_ATOMIC    0x4000u // _Atomic as a qualifier, with BUSTER_TAPE_SPEC_REFUSED (#4343)
#define BUSTER_TAPE_SPEC_COMPLEX   0x8000u // _Complex: floating complex types lower on Tape (#4596)
#define BUSTER_TAPE_SPEC_SMALL     0x10000u // _Float16 or __bf16, with BUSTER_TAPE_SPEC_REFUSED: a type of its own (#4716)
#define BUSTER_TAPE_SPEC_REFUSED_NAMED 0x20000u // _Atomic(type name), _Float16 or __bf16: a type specifier of its own (#4711)
#define BUSTER_TAPE_SPEC_BITINT    0x40000u // _BitInt(N): TapeSpec.bitint its N (c_tape_bitint.c, #4252)

#define BUSTER_TAPE_SPEC_CONST     0x01u
#define BUSTER_TAPE_SPEC_INLINE    0x02u
#define BUSTER_TAPE_SPEC_THREAD    0x04u
#define BUSTER_TAPE_SPEC_VOLATILE  0x08u
#define BUSTER_TAPE_SPEC_RESTRICT  0x10u // the specified type must be a pointer to an object (#3820)
// A specifier came again, or one that doesn't combine with another; a tag was named; an untagged enum's body was read
// (its constants are what a declaration without declarators declares) (#3820).
#define BUSTER_TAPE_SPEC_REPEATED  0x20u
#define BUSTER_TAPE_SPEC_TAGGED    0x40u
#define BUSTER_TAPE_SPEC_ENUMERATORS 0x80u
#define BUSTER_TAPE_SPEC_REPEAT(spec, seen) ((spec)->flags |= (uint8_t)((uint32_t)(seen) * BUSTER_TAPE_SPEC_REPEATED))

typedef enum TapeStorage
{
    TAPE_STORAGE_NONE,
    TAPE_STORAGE_TYPEDEF,
    TAPE_STORAGE_EXTERN,
    TAPE_STORAGE_STATIC,
    TAPE_STORAGE_AUTO,
    TAPE_STORAGE_REGISTER
} TapeStorage;

typedef struct TapeSpec TapeSpec;
struct TapeSpec
{
    uint32_t type;
    uint32_t bits;             // BUSTER_TAPE_SPEC_* type keywords seen
    uint8_t storage;           // TapeStorage
    uint8_t flags;             // BUSTER_TAPE_SPEC_CONST and the like
    uint8_t any;               // a specifier was read (tape_cc_specifiers_run)
    uint8_t tag_keyword;       // struct, union or enum read, its tag not yet (tape_cc_specifiers_run)
    uint8_t own_const;         // the type is a pointer const itself: const on a pointer's typedef, or a typedef or a
                               // name of one (BUSTER_TAPE_VALUE_OWN_CONST, #3820)
    uint8_t auto_type;         // the type is __auto_type's, deduced: a mode or vector_size attribute is clang's error
    uint8_t bitint;            // _BitInt(N)'s N (BUSTER_TAPE_SPEC_BITINT)
    uint8_t half;              // BUSTER_TAPE_SPEC_SMALL's spelling: 1 _Float16, 2 __bf16 (#4252)
    uint32_t named;            // the typedef's name the general reader read as the type (0: none): a member's and a
                               // typedef's spelling, for __builtin_dump_struct (c_tape_dump.c, #4252)
    TapeAttributes attributes;
#if BUSTER_TAPE_DWARF
    uint32_t sugar;            // what a typedef's name or an enum gave: the type as spelled (c_tape_dwarf.c), or 0
    uint32_t dtype;            // the specifiers' type as spelled, once they end
#endif
};
// Every specifier list makes and copies one (#4252): at 72 bytes, with `named` past the header's padding, a plain
// compile of sqlite3.c ran 0.16 M instructions more.
#if !BUSTER_TAPE_DWARF
_Static_assert(sizeof(TapeSpec) == 64u, "TapeSpec stays 64 bytes in the plain units");
#endif

static inline bool tape_cc_function_specified(const TapeSpec* spec)
{
    return ((spec->flags & BUSTER_TAPE_SPEC_INLINE) | (spec->attributes.flags & BUSTER_TAPE_ATTR_NORETURN_SPEC)) != 0;
}

// The const and volatile qualifiers in a specifier list.
#define BUSTER_TAPE_SPEC_QUALIFIERS(flags) ((((flags) & BUSTER_TAPE_SPEC_CONST) != 0 ? BUSTER_TAPE_QUALIFIER_CONST : 0u) | (((flags) & BUSTER_TAPE_SPEC_VOLATILE) != 0 ? BUSTER_TAPE_QUALIFIER_VOLATILE : 0u))

// A qualifier keyword's bit for the star it follows (three bits a star: ten stars fit a word).
static inline uint32_t tape_cc_star_qualifier(uint32_t kind, uint32_t stars)
{
    const uint32_t bit = kind == TAPE_KW_CONST ? BUSTER_TAPE_QUALIFIER_CONST : kind == TAPE_KW_VOLATILE ? BUSTER_TAPE_QUALIFIER_VOLATILE : kind == TAPE_KW_RESTRICT ? BUSTER_TAPE_QUALIFIER_RESTRICT : 0u;
    return stars != 0 && stars <= 10u ? bit << (3u * (stars - 1u)) : 0u;
}

// A qualifier again on one pointer (`int *const const p`), or in a parameter's brackets: clang's
// -Wduplicate-decl-specifier, which -w turns off (#4711).
static __attribute__((noinline, cold)) void tape_cc_qualifier_again(TapeCC* cc)
{
    tape_cc_bail_warning(cc, "a qualifier repeated in a declarator (-Wduplicate-decl-specifier)");
}

// A restrict after `stars` pointers over `base`: the pointer it qualifies must point to an object, not a function, and
// be one (clang refuses `int restrict x`, #3820).
static __attribute__((noinline, cold)) void tape_cc_restrict_check(TapeCC* cc, uint32_t base, uint32_t stars)
{
    const uint32_t cls = stars == 0 || base == BUSTER_TAPE_T_UNSUPPORTED ? TAPE_CLASS_UNSUPPORTED : tape_cc_class(cc, base + stars - 1u);
    if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_FUNCTION)
    {
        tape_cc_bail(cc, "a restrict on something that isn't a pointer to an object");
    }
}

// _BitInt(N)'s type (#4252), signed or unsigned, made at its first use (TapeCC.bitint_types): clang's x86-64 layout, 1, 2,
// 4 or 8 bytes aligned to their size to 64 bits and 16 bytes aligned to 8 past them, an integer class of its own
// (TAPE_CLASS_BITINT: c_tape_bitint.c's operations). A signed one of 1 bit is clang's error.
static __attribute__((noinline, cold)) uint32_t tape_cc_bitint_type(TapeCC* cc, uint32_t width, bool is_unsigned)
{
    uint32_t type = BUSTER_TAPE_T_INT;
    if (width == 0 || width > 128u || (width == 1u && !is_unsigned))
    {
        tape_cc_bail(cc, "a _BitInt of a width clang refuses (a signed one of 1 bit)");
    }
    else
    {
        type = cc->bitint_types[is_unsigned ? 1 : 0][width];
        if (type == 0)
        {
            const uint32_t size = width <= 8u ? 1u : width <= 16u ? 2u : width <= 32u ? 4u : width <= 64u ? 8u : 16u;
            static const uint32_t containers[2][5] = {
                { BUSTER_TAPE_TYPE(TAPE_BASIC_SCHAR), BUSTER_TAPE_TYPE(TAPE_BASIC_SHORT), BUSTER_TAPE_T_INT, BUSTER_TAPE_T_LONG, BUSTER_TAPE_T_INT128 },
                { BUSTER_TAPE_TYPE(TAPE_BASIC_UCHAR), BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT), BUSTER_TAPE_T_UINT, BUSTER_TAPE_T_ULONG, BUSTER_TAPE_T_UINT128 },
            };
            const uint32_t index = size == 1u ? 0u : size == 2u ? 1u : size == 4u ? 2u : size == 8u ? 3u : 4u;
            const TapeType record = {
                .kind = TAPE_TYPE_BITINT,
                .flags = (uint8_t)(BUSTER_TAPE_TYPE_COMPLETE | (is_unsigned ? 0u : BUSTER_TAPE_TYPE_SIGNED)),
                .abi = BUSTER_TAPE_ABI_MEMORY,
                .bit_width = (uint8_t)width,
                .size = size,
                .align = size > 8u ? 8u : size,
                .inner = containers[is_unsigned ? 1 : 0][index],
            };
            type = tape_cc_type_new(cc, record, TAPE_CLASS_BITINT);
            cc->bitint_types[is_unsigned ? 1 : 0][width] = type;
        }
    }
    return type;
}

// _Float16's or __bf16's type (#4252), made at its first use (TapeCC.half_types): 2 bytes aligned to 2, of
// TAPE_CLASS_HALF, which only moves its bits (c_tape_atomic.c's builtins take its objects). A record's merge takes its
// ABI class, SSE (tape_cc_abi_merge); one alone isn't passed (its type is memory's to the path).
static __attribute__((noinline, cold)) uint32_t tape_cc_half_type(TapeCC* cc, bool bf16)
{
    uint32_t type = cc->half_types[bf16 ? 1 : 0];
    if (type == 0)
    {
        const TapeType record = {
            .kind = TAPE_TYPE_HALF,
            .flags = BUSTER_TAPE_TYPE_COMPLETE,
            .abi = BUSTER_TAPE_ABI_MEMORY,
            .bit_width = (uint8_t)(bf16 ? BUSTER_TAPE_HALF_BF16 : 0u),
            .size = 2,
            .align = 2,
        };
        type = tape_cc_type_new(cc, record, TAPE_CLASS_HALF);
        cc->half_types[bf16 ? 1 : 0] = type;
    }
    return type;
}

// The specifiers' type once they end.
static uint32_t tape_cc_spec_type(TapeCC* cc, const TapeSpec* spec)
{
    const uint32_t bits = spec->bits;
    uint32_t type = BUSTER_TAPE_T_INT;
    if (__builtin_expect(bits == (BUSTER_TAPE_SPEC_SMALL | BUSTER_TAPE_SPEC_REFUSED | BUSTER_TAPE_SPEC_REFUSED_NAMED), 0))
    {
        // _Float16 or __bf16 alone (#4252): a type the path moves as its bits (TAPE_CLASS_HALF); _Complex or _Atomic of
        // one still leaves.
        type = tape_cc_half_type(cc, spec->half == 2u);
    }
    else if ((bits & BUSTER_TAPE_SPEC_REFUSED) != 0)
    {
        if (__builtin_expect((bits & BUSTER_TAPE_SPEC_SMALL) != 0 && (bits & ~(BUSTER_TAPE_SPEC_SMALL | BUSTER_TAPE_SPEC_REFUSED_NAMED | BUSTER_TAPE_SPEC_REFUSED | BUSTER_TAPE_SPEC_ATOMIC | BUSTER_TAPE_SPEC_COMPLEX)) != 0, 0))
        {
            // `int _Float16`, `_Float16 long`: clang's "cannot combine with previous ... declaration specifier" (#4716).
            tape_cc_bail(cc, "type specifiers that don't combine");
        }
        if ((bits & BUSTER_TAPE_SPEC_OTHER) != 0)
        {
            // _Atomic on a typedef's array or function type, or on an incomplete record: clang's error (#4330).
            const uint32_t operand = tape_cc_class(cc, spec->type);
            if (operand == TAPE_CLASS_ARRAY || operand == TAPE_CLASS_FUNCTION || !tape_cc_type_complete(cc, spec->type))
            {
                tape_cc_bail(cc, "_Atomic on an array, function or incomplete type");
            }
        }
        type = BUSTER_TAPE_T_UNKNOWN_LAYOUT;
        // _Atomic(int), _Float16 or __bf16 with another type's specifier (`_Atomic(int) void`): clang's error (#4711).
        if (__builtin_expect((bits & BUSTER_TAPE_SPEC_REFUSED_NAMED) != 0 && (bits & ~(BUSTER_TAPE_SPEC_REFUSED | BUSTER_TAPE_SPEC_REFUSED_NAMED | BUSTER_TAPE_SPEC_SMALL | BUSTER_TAPE_SPEC_ATOMIC | BUSTER_TAPE_SPEC_COMPLEX)) != 0, 0))
        {
            tape_cc_bail(cc, "type specifiers that don't combine");
        }
        // _Atomic as a qualifier of void or of an incomplete record is clang's error (#4343).
        if (__builtin_expect((bits & BUSTER_TAPE_SPEC_ATOMIC) != 0 && ((bits & BUSTER_TAPE_SPEC_VOID) != 0 || ((bits & BUSTER_TAPE_SPEC_OTHER) != 0 && !tape_cc_type_complete(cc, spec->type))), 0))
        {
            tape_cc_bail(cc, "an _Atomic of a type it doesn't apply to, or one the path doesn't read");
        }
    }
    else if ((bits & BUSTER_TAPE_SPEC_OTHER) != 0)
    {
        type = spec->type;
        if ((bits & ~BUSTER_TAPE_SPEC_OTHER) != 0)
        {
            tape_cc_bail(cc, "type specifiers that don't combine");
        }
    }
    else
    {
        const bool is_unsigned = (bits & BUSTER_TAPE_SPEC_UNSIGNED) != 0;
        const bool is_signed_or_unsigned = (bits & (BUSTER_TAPE_SPEC_SIGNED | BUSTER_TAPE_SPEC_UNSIGNED)) != 0;
        bool signless = false;
        switch (bits & ~(BUSTER_TAPE_SPEC_SIGNED | BUSTER_TAPE_SPEC_UNSIGNED))
        {
            // (A signedness on a type that has none is clang's error, #3820.)
            case BUSTER_TAPE_SPEC_VOID: type = BUSTER_TAPE_T_VOID; signless = is_signed_or_unsigned; break;
            case BUSTER_TAPE_SPEC_BOOL: type = BUSTER_TAPE_T_BOOL; signless = is_signed_or_unsigned; break;
            case BUSTER_TAPE_SPEC_CHAR:
                type = is_unsigned ? BUSTER_TAPE_TYPE(TAPE_BASIC_UCHAR) : ((bits & BUSTER_TAPE_SPEC_SIGNED) != 0 ? BUSTER_TAPE_TYPE(TAPE_BASIC_SCHAR) : BUSTER_TAPE_T_CHAR);
                break;
            case BUSTER_TAPE_SPEC_SHORT:
            case BUSTER_TAPE_SPEC_SHORT | BUSTER_TAPE_SPEC_INT:
                type = is_unsigned ? BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT) : BUSTER_TAPE_TYPE(TAPE_BASIC_SHORT);
                break;
            case 0:
            case BUSTER_TAPE_SPEC_INT:
                type = is_unsigned ? BUSTER_TAPE_T_UINT : BUSTER_TAPE_T_INT;
                break;
            case BUSTER_TAPE_SPEC_LONG:
            case BUSTER_TAPE_SPEC_LONG | BUSTER_TAPE_SPEC_INT:
                type = is_unsigned ? BUSTER_TAPE_T_ULONG : BUSTER_TAPE_T_LONG;
                break;
            case BUSTER_TAPE_SPEC_LONG | BUSTER_TAPE_SPEC_LONG2:
            case BUSTER_TAPE_SPEC_LONG | BUSTER_TAPE_SPEC_LONG2 | BUSTER_TAPE_SPEC_INT:
                type = is_unsigned ? BUSTER_TAPE_T_ULLONG : BUSTER_TAPE_T_LLONG;
                break;
            case BUSTER_TAPE_SPEC_INT128: type = is_unsigned ? BUSTER_TAPE_T_UINT128 : BUSTER_TAPE_T_INT128; break;
            case BUSTER_TAPE_SPEC_BITINT: type = tape_cc_bitint_type(cc, spec->bitint, is_unsigned); break;
            case BUSTER_TAPE_SPEC_FLOAT: type = BUSTER_TAPE_T_FLOAT; signless = is_signed_or_unsigned; break;
            case BUSTER_TAPE_SPEC_DOUBLE: type = BUSTER_TAPE_T_DOUBLE; signless = is_signed_or_unsigned; break;
            case BUSTER_TAPE_SPEC_LONG | BUSTER_TAPE_SPEC_DOUBLE: type = BUSTER_TAPE_T_LDOUBLE; signless = is_signed_or_unsigned; break;
            case BUSTER_TAPE_SPEC_COMPLEX | BUSTER_TAPE_SPEC_FLOAT: type = BUSTER_TAPE_T_CFLOAT; signless = is_signed_or_unsigned; break;
            case BUSTER_TAPE_SPEC_COMPLEX | BUSTER_TAPE_SPEC_DOUBLE: type = BUSTER_TAPE_T_CDOUBLE; signless = is_signed_or_unsigned; break;
            case BUSTER_TAPE_SPEC_COMPLEX | BUSTER_TAPE_SPEC_LONG | BUSTER_TAPE_SPEC_DOUBLE: type = BUSTER_TAPE_T_CLDOUBLE; signless = is_signed_or_unsigned; break;
            default:
                if ((bits & BUSTER_TAPE_SPEC_COMPLEX) != 0 && (bits & (BUSTER_TAPE_SPEC_VOID | BUSTER_TAPE_SPEC_BOOL)) == 0)
                {
                    // Integer _Complex (e.g. _Complex short) or bare _Complex: layout stays with the full pipeline.
                    // (`_Complex void` and `_Complex _Bool` are clang's errors, #4711: they don't combine, below.)
                    type = BUSTER_TAPE_T_UNKNOWN_LAYOUT;
                }
                else
                {
                    tape_cc_bail(cc, "type specifiers that don't combine");
                }
                break;
        }
        if (__builtin_expect(signless, 0))
        {
            tape_cc_bail(cc, "a signedness on a type that has none");
        }
    }
    if (__builtin_expect((spec->flags & BUSTER_TAPE_SPEC_RESTRICT) != 0, 0))
    {
        // `V restrict v` for a pointer typedef V: its depth's last star is the qualified pointer.
        tape_cc_restrict_check(cc, type & ~BUSTER_TAPE_TYPE_DEPTH, type & BUSTER_TAPE_TYPE_DEPTH);
    }
    // A const or volatile on a function type, which clang drops with -Wignored-qualifiers (#4744): the full pipeline
    // says it (a restrict there is the error above, first).
    if ((spec->flags & (BUSTER_TAPE_SPEC_CONST | BUSTER_TAPE_SPEC_VOLATILE)) != 0 && tape_cc_class(cc, type) == TAPE_CLASS_FUNCTION)
    {
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_IGNORED_QUALIFIERS, "a qualifier on a function type (-Wignored-qualifiers)");
    }
    // A specifier again, or one that doesn't combine (-Wduplicate-decl-specifier, clang's errors), and specifiers
    // without a type's (implicit int, an error from C99) leave the unit (#3820).
    if (__builtin_expect((spec->flags & BUSTER_TAPE_SPEC_REPEATED) != 0 || (bits == 0 && spec->any != 0), 0))
    {
        tape_cc_bail(cc, "declaration specifiers repeated, that don't combine, or without a type");
    }
    return type;
}

typedef enum TapeSpecStep
{
    TAPE_SPEC_TAKEN,           // the token was a specifier
    TAPE_SPEC_END,             // the token isn't one
    TAPE_SPEC_RECORD,          // struct or union (its keyword is the current token)
    TAPE_SPEC_ENUM,            // enum
    TAPE_SPEC_ATTRIBUTE        // an attribute list (the current token), which the caller reads
} TapeSpecStep;

static __attribute__((noinline, cold)) TapeSpecStep tape_cc_typeof_specifier(TapeCC* cc, TapeSpec* spec, uint32_t kind);
// The reason it leaves with where the type isn't known: tape_cc_declaration reads it ahead and goes on (c_tape_typeof.c).
static const char tape_cc_typeof_wanted[] = "typeof of an expression, or __auto_type, where it isn't read ahead (a cast's after other specifiers, no initializer)";

// One specifier token, taken into `spec`. An attribute list is left to the caller: a type name inside a constant
// has none, which keeps the constants an attribute reads from coming back here.
static inline TapeSpecStep tape_cc_spec_token(TapeCC* cc, TapeSpec* spec)
{
    TapeSpecStep step = TAPE_SPEC_TAKEN;
    const uint32_t kind = tape_cc_peek(cc, 0);
    switch (kind)
    {
        case TAPE_KW_VOID: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_VOID) != 0); spec->bits |= BUSTER_TAPE_SPEC_VOID; cc->pos += 1; break;
        case TAPE_KW_CHAR: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_CHAR) != 0); spec->bits |= BUSTER_TAPE_SPEC_CHAR; cc->pos += 1; break;
        case TAPE_KW_SHORT: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_SHORT) != 0); spec->bits |= BUSTER_TAPE_SPEC_SHORT; cc->pos += 1; break;
        case TAPE_KW_INT: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_INT) != 0); spec->bits |= BUSTER_TAPE_SPEC_INT; cc->pos += 1; break;
        case TAPE_KW_LONG: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_LONG2) != 0); spec->bits |= (spec->bits & BUSTER_TAPE_SPEC_LONG) != 0 ? BUSTER_TAPE_SPEC_LONG2 : BUSTER_TAPE_SPEC_LONG; cc->pos += 1; break;
        case TAPE_KW_FLOAT: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_FLOAT) != 0); spec->bits |= BUSTER_TAPE_SPEC_FLOAT; cc->pos += 1; break;
        case TAPE_KW_DOUBLE: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_DOUBLE) != 0); spec->bits |= BUSTER_TAPE_SPEC_DOUBLE; cc->pos += 1; break;
        case TAPE_KW_SIGNED: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & (BUSTER_TAPE_SPEC_SIGNED | BUSTER_TAPE_SPEC_UNSIGNED)) != 0); spec->bits |= BUSTER_TAPE_SPEC_SIGNED; cc->pos += 1; break;
        case TAPE_KW_UNSIGNED: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & (BUSTER_TAPE_SPEC_SIGNED | BUSTER_TAPE_SPEC_UNSIGNED)) != 0); spec->bits |= BUSTER_TAPE_SPEC_UNSIGNED; cc->pos += 1; break;
        case TAPE_KW_BOOL: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_BOOL) != 0); spec->bits |= BUSTER_TAPE_SPEC_BOOL; cc->pos += 1; break;
        case TAPE_KW_INT128:
            if (cc->data[cc->pos] != cc->id_bitint)
            {
                BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_INT128) != 0);
                spec->bits |= BUSTER_TAPE_SPEC_INT128;
                cc->pos += 1;
            }
            // `_BitInt ( N )`, N an int's constant from 1 to 128 (a wider one, or one a constant expression spells, leaves);
            // it shares __int128's kind, the kinds' byte being full.
            else if ((spec->bits & BUSTER_TAPE_SPEC_BITINT) != 0)
            {
                BUSTER_TAPE_SPEC_REPEAT(spec, true);
                cc->pos += 1;
            }
            else if (tape_cc_peek(cc, 1) == TAPE_LPAREN && BUSTER_TAPE_KIND_INT(tape_cc_peek(cc, 2)) && tape_cc_peek(cc, 3) == TAPE_RPAREN && cc->data[cc->pos + 2u] >= 1u &&
                cc->data[cc->pos + 2u] <= 128u)
            {
                spec->bits |= BUSTER_TAPE_SPEC_BITINT;
                spec->bitint = (uint8_t)cc->data[cc->pos + 2u];
                cc->pos += 4;
            }
            else
            {
                tape_cc_bail(cc, "a _BitInt of more than 128 bits, or whose width isn't an integer's constant");
                cc->pos += 1;
            }
            break;
        case TAPE_KW_FLOAT128:
            BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_OTHER) != 0);
            spec->bits |= BUSTER_TAPE_SPEC_OTHER;
            spec->type = BUSTER_TAPE_T_FLOAT128;
            cc->pos += 1;
            break;
        case TAPE_KW_COMPLEX:
            BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_COMPLEX) != 0);
            spec->bits |= BUSTER_TAPE_SPEC_COMPLEX;
            cc->pos += 1;
            break;
        case TAPE_KW_SMALL_FLOAT:
        case TAPE_KW_ATOMIC:
            BUSTER_TAPE_SPEC_REPEAT(spec, (uint32_t)(kind == TAPE_KW_SMALL_FLOAT) & (uint32_t)((spec->bits & BUSTER_TAPE_SPEC_SMALL) != 0));
            spec->bits |= BUSTER_TAPE_SPEC_REFUSED | (kind == TAPE_KW_SMALL_FLOAT ? BUSTER_TAPE_SPEC_SMALL : 0u) |
                          (kind == TAPE_KW_SMALL_FLOAT || tape_cc_peek(cc, 1) == TAPE_LPAREN ? BUSTER_TAPE_SPEC_REFUSED_NAMED : 0u);
            spec->half = kind == TAPE_KW_SMALL_FLOAT ? (cc->data[cc->pos] == cc->id_bf16 ? 2u : 1u) : spec->half;
            cc->pos += 1;
            if (kind == TAPE_KW_ATOMIC && tape_cc_peek(cc, 0) == TAPE_IDENT && cc->bindings[cc->data[cc->pos]].kind == TAPE_VALUE_TYPEDEF)
            {
                // A typedef's array or function type, or an incomplete one, as _Atomic's operand: clang's error (#4330).
                const uint32_t operand = tape_cc_class(cc, cc->bindings[cc->data[cc->pos]].type);
                if (operand == TAPE_CLASS_ARRAY || operand == TAPE_CLASS_FUNCTION || !tape_cc_type_complete(cc, cc->bindings[cc->data[cc->pos]].type))
                {
                    tape_cc_bail(cc, "_Atomic on an array, function or incomplete type");
                }
            }
            if (kind == TAPE_KW_ATOMIC && tape_cc_peek(cc, 0) == TAPE_LPAREN)
            {
                // tape_cc_atomic_type_name leaves an array, function or incomplete operand (#4330) as it leaves the rest.
                cc->pos += 1;
                tape_cc_atomic_type_name(cc);
            }
            else if (kind == TAPE_KW_ATOMIC)
            {
                spec->bits |= BUSTER_TAPE_SPEC_ATOMIC;
            }
            break;
        case TAPE_KW_CONST: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->flags & BUSTER_TAPE_SPEC_CONST) != 0); spec->flags |= BUSTER_TAPE_SPEC_CONST; cc->pos += 1; break;
        case TAPE_KW_VOLATILE: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->flags & BUSTER_TAPE_SPEC_VOLATILE) != 0); spec->flags |= BUSTER_TAPE_SPEC_VOLATILE; cc->pos += 1; break;
        case TAPE_KW_RESTRICT: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->flags & BUSTER_TAPE_SPEC_RESTRICT) != 0); spec->flags |= BUSTER_TAPE_SPEC_RESTRICT; cc->pos += 1; break;
        case TAPE_KW_EXTENSION:
            // Only a declaration's first token: after a specifier it is clang's error, `int __extension__ x` (#4716).
            BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits | spec->flags | spec->storage) != 0);
            cc->pos += 1;
            break;
        case TAPE_KW_INLINE:
            BUSTER_TAPE_SPEC_REPEAT(spec, (spec->flags & BUSTER_TAPE_SPEC_INLINE) != 0);
            spec->flags |= BUSTER_TAPE_SPEC_INLINE;
            cc->inline_mark = cc->compiled->sym_count;
            // `inline` without a storage class before it (not `static inline`): the declarations from here on are looked
            // at for their inline definitions (tape_cc_declared_first, #4252).
            cc->symbol_hooks |= spec->storage == TAPE_STORAGE_NONE ? BUSTER_TAPE_HOOK_INLINE : 0u;
            cc->pos += 1;
            break;
        case TAPE_KW_NORETURN:
            BUSTER_TAPE_SPEC_REPEAT(spec, (spec->attributes.flags & BUSTER_TAPE_ATTR_NORETURN_SPEC) != 0);
            spec->attributes.flags |= BUSTER_TAPE_ATTR_NORETURN | BUSTER_TAPE_ATTR_NORETURN_SPEC;
            cc->pos += 1;
            break;
        case TAPE_KW_THREAD_LOCAL: BUSTER_TAPE_SPEC_REPEAT(spec, (spec->flags & BUSTER_TAPE_SPEC_THREAD) != 0); spec->flags |= BUSTER_TAPE_SPEC_THREAD; cc->pos += 1; break;
        case TAPE_KW_TYPEDEF:
            BUSTER_TAPE_SPEC_REPEAT(spec, spec->storage != 0);
            spec->storage = TAPE_STORAGE_TYPEDEF;
            if (__builtin_expect(cc->nonnull, 0))
            {
                // (A typedef's simple pointer: clang's rules for the uses of its name are not the path's, #4248.)
                tape_cc_bail(cc, "a typedef inside a #pragma clang assume_nonnull region");
            }
            cc->pos += 1;
            break;
        case TAPE_KW_EXTERN: BUSTER_TAPE_SPEC_REPEAT(spec, spec->storage != 0); spec->storage = TAPE_STORAGE_EXTERN; cc->pos += 1; break;
        case TAPE_KW_STATIC: BUSTER_TAPE_SPEC_REPEAT(spec, spec->storage != 0); spec->storage = TAPE_STORAGE_STATIC; cc->pos += 1; break;
        case TAPE_KW_AUTO: BUSTER_TAPE_SPEC_REPEAT(spec, spec->storage != 0); spec->storage = TAPE_STORAGE_AUTO; cc->pos += 1; break;
        case TAPE_KW_REGISTER: BUSTER_TAPE_SPEC_REPEAT(spec, spec->storage != 0); spec->storage = TAPE_STORAGE_REGISTER; cc->pos += 1; break;
        case TAPE_KW_ATTRIBUTE: step = TAPE_SPEC_ATTRIBUTE; break;
        case TAPE_KW_STRUCT:
        case TAPE_KW_UNION:
            step = TAPE_SPEC_RECORD;
            break;
        case TAPE_KW_ENUM: step = TAPE_SPEC_ENUM; break;
        case TAPE_IDENT:
        {
            const TapeValue* const binding = cc->bindings + cc->data[cc->pos];
            BUSTER_TAPE_WALL_TYPEDEF_NAMED(cc, cc->data[cc->pos]);
            if (binding->kind == TAPE_VALUE_TYPEDEF && spec->bits == 0)
            {
                spec->bits = BUSTER_TAPE_SPEC_OTHER;
                spec->type = binding->type;
                spec->own_const = (uint8_t)(binding->flags >> 7);
                spec->named = cc->data[cc->pos];
#if BUSTER_TAPE_DWARF
                spec->sugar = binding->sym;
#endif
                cc->pos += 1;
            }
            else
            {
                step = TAPE_SPEC_END;
            }
            break;
        }
        case TAPE_KW_TYPEOF:
        case TAPE_KW_AUTO_TYPE:
            // typeof of a declared name, or a type read ahead of these specifiers (c_tape_typeof.c, #4249).
            step = tape_cc_typeof_specifier(cc, spec, kind);
            break;
        case TAPE_KW_ALIGNAS:
            // An alignment the attribute reader takes (tape_cc_attributes), as it does `aligned`.
            step = TAPE_SPEC_ATTRIBUTE;
            break;
        default: step = TAPE_SPEC_END; break;
    }
    return step;
}

// Whether a token can start a type name (a typedef's name counts).
static inline bool tape_cc_starts_type(const TapeCC* cc, uint32_t kind, uint32_t data)
{
    return (kind >= TAPE_KW_VOID && kind <= TAPE_KW_ATOMIC) || kind == TAPE_KW_EXTENSION || kind == TAPE_KW_ATTRIBUTE ||
           (kind == TAPE_IDENT && cc->bindings[data].kind == TAPE_VALUE_TYPEDEF);
}

// Whether the token `ahead` after the current one can start a type name.
static inline bool tape_cc_starts_type_at(TapeCC* cc, uint32_t ahead)
{
    const uint32_t kind = tape_cc_peek(cc, ahead);
    return tape_cc_starts_type(cc, kind, cc->data[cc->pos + ahead]);
}

// A record's type by its tag, declared (incomplete) where the tag is new. `declares` is a declaration of the tag
// alone (`struct x;`) or a definition: a new type in an inner scope even where an outer one has the tag.
static uint32_t tape_cc_record_tag(TapeCC* cc, uint32_t tag, bool is_union, bool declares)
{
    uint32_t type = cc->tags[tag];
    bool fresh = type == 0;
    if (!fresh && declares && cc->scope_depth != 0)
    {
        // The tag's binding is this scope's when it was made at or after the scope's undo mark; an outer one is shadowed.
        const uint32_t made = cc->tag_marks[tag];
        fresh = made == 0u || made - 1u < cc->controls[cc->control_count - 1u].undo_mark;
    }
    if (fresh)
    {
        // A tag new in a parameter list is that list's alone: clang says so (-Wvisibility, #3820).
        if (cc->param_lists != 0)
        {
            tape_cc_bail(cc, "a tag declared in a parameter list (-Wvisibility)");
        }
        type = tape_cc_type_new(cc, (TapeType){ .kind = (uint8_t)(is_union ? TAPE_TYPE_UNION : TAPE_TYPE_STRUCT), .abi = BUSTER_TAPE_ABI_MEMORY, .align = 1, .tag = tag }, TAPE_CLASS_RECORD);
        tape_cc_bind_tag(cc, tag, type);
    }
    else if (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].kind != (is_union ? TAPE_TYPE_UNION : TAPE_TYPE_STRUCT))
    {
        // `struct S` where S is a union's or an enum's tag: clang's mismatched tag (#3820).
        tape_cc_bail(cc, "a tag used with another kind of type than its own");
    }
    return type;
}

// A specifier list that is one keyword or one typedef's name, with a token after it that continues no list: `int x`,
// `Vdbe *p`, `void f(`, which most declarations and parameters are. Its type is read from a table or from the name's
// binding, without the list's loop: the loop's exit is a jump the predictor can't know (one a declaration).
static const uint32_t tape_spec_single_types[10] = {
    [TAPE_KW_VOID - TAPE_KW_VOID] = BUSTER_TAPE_T_VOID,
    [TAPE_KW_CHAR - TAPE_KW_VOID] = BUSTER_TAPE_T_CHAR,
    [TAPE_KW_SHORT - TAPE_KW_VOID] = BUSTER_TAPE_TYPE(TAPE_BASIC_SHORT),
    [TAPE_KW_INT - TAPE_KW_VOID] = BUSTER_TAPE_T_INT,
    [TAPE_KW_LONG - TAPE_KW_VOID] = BUSTER_TAPE_T_LONG,
    [TAPE_KW_FLOAT - TAPE_KW_VOID] = BUSTER_TAPE_T_FLOAT,
    [TAPE_KW_DOUBLE - TAPE_KW_VOID] = BUSTER_TAPE_T_DOUBLE,
    [TAPE_KW_SIGNED - TAPE_KW_VOID] = BUSTER_TAPE_T_INT,
    [TAPE_KW_UNSIGNED - TAPE_KW_VOID] = BUSTER_TAPE_T_UINT,
    [TAPE_KW_BOOL - TAPE_KW_VOID] = BUSTER_TAPE_T_BOOL,
};

static const uint16_t tape_spec_single_bits[10] = {
    [TAPE_KW_VOID - TAPE_KW_VOID] = BUSTER_TAPE_SPEC_VOID,
    [TAPE_KW_CHAR - TAPE_KW_VOID] = BUSTER_TAPE_SPEC_CHAR,
    [TAPE_KW_SHORT - TAPE_KW_VOID] = BUSTER_TAPE_SPEC_SHORT,
    [TAPE_KW_INT - TAPE_KW_VOID] = BUSTER_TAPE_SPEC_INT,
    [TAPE_KW_LONG - TAPE_KW_VOID] = BUSTER_TAPE_SPEC_LONG,
    [TAPE_KW_FLOAT - TAPE_KW_VOID] = BUSTER_TAPE_SPEC_FLOAT,
    [TAPE_KW_DOUBLE - TAPE_KW_VOID] = BUSTER_TAPE_SPEC_DOUBLE,
    [TAPE_KW_SIGNED - TAPE_KW_VOID] = BUSTER_TAPE_SPEC_SIGNED,
    [TAPE_KW_UNSIGNED - TAPE_KW_VOID] = BUSTER_TAPE_SPEC_UNSIGNED,
    [TAPE_KW_BOOL - TAPE_KW_VOID] = BUSTER_TAPE_SPEC_BOOL,
};

// The kinds tape_cc_spec_token takes are TAPE_KW_VOID to TAPE_KW_EXTENSION, and the ten above come first.
_Static_assert(TAPE_KW_BOOL - TAPE_KW_VOID == 9 && TAPE_KW_CHAR == TAPE_KW_VOID + 1 && TAPE_KW_UNSIGNED == TAPE_KW_BOOL - 1, "the single-keyword tables are indexed from TAPE_KW_VOID");
_Static_assert(TAPE_KW_ATOMIC > TAPE_KW_BOOL && TAPE_KW_ATOMIC < TAPE_KW_EXTENSION && TAPE_KW_STRUCT < TAPE_KW_EXTENSION && TAPE_KW_ATTRIBUTE < TAPE_KW_EXTENSION && TAPE_KW_REGISTER < TAPE_KW_EXTENSION &&
               TAPE_KW_THREAD_LOCAL < TAPE_KW_EXTENSION && TAPE_KW_ALIGNAS < TAPE_KW_EXTENSION && TAPE_KW_TYPEDEF > TAPE_KW_VOID && TAPE_KW_INT128 > TAPE_KW_VOID && TAPE_KW_STATIC_ASSERT > TAPE_KW_EXTENSION,
               "a specifier's kind is between TAPE_KW_VOID and TAPE_KW_EXTENSION");

// Fast 2-token specifiers (`const T`, `static T`, `extern T`, `unsigned char/short/int/long`, `struct/union Tag`)
// kept out of line from the 1-token inline fast path so 1-token specifiers stay tiny and always_inline (#3743).
static __attribute__((noinline)) bool tape_cc_specifiers_pair(TapeCC* cc, TapeSpec* spec, uint32_t k0, uint32_t k1)
{
    bool matched = false;
    const uint32_t k2 = tape_cc_peek(cc, 2);
    if (k2 - TAPE_KW_VOID > (uint32_t)(TAPE_KW_EXTENSION - TAPE_KW_VOID))
    {
        if (k0 == TAPE_KW_STRUCT || k0 == TAPE_KW_UNION)
        {
            if (k1 == TAPE_IDENT && k2 != TAPE_LBRACE && k2 != TAPE_SEMI)
            {
                const uint32_t tag_type = cc->tags[cc->data[cc->pos + 1u]];
                const uint32_t want_kind = k0 == TAPE_KW_UNION ? TAPE_TYPE_UNION : TAPE_TYPE_STRUCT;
                if (tag_type != 0 && cc->types[tag_type >> BUSTER_TAPE_TYPE_SHIFT].kind == want_kind)
                {
                    memset(spec, 0, sizeof(*spec));
                    spec->type = tag_type;
                    spec->bits = BUSTER_TAPE_SPEC_OTHER;
                    spec->flags = BUSTER_TAPE_SPEC_TAGGED;
                    spec->any = 1;
#if BUSTER_TAPE_DWARF
                    spec->dtype = tape_dwarf_spec(cc, tag_type, 0, 0);
#endif
                    cc->pos += 2;
                    matched = true;
                }
            }
        }
        else if (k0 == TAPE_KW_UNSIGNED)
        {
            uint32_t type = 0;
            uint32_t bits = 0;
            if (k1 == TAPE_KW_INT)
            {
                type = BUSTER_TAPE_T_UINT;
                bits = BUSTER_TAPE_SPEC_UNSIGNED | BUSTER_TAPE_SPEC_INT;
            }
            else if (k1 == TAPE_KW_LONG)
            {
                type = BUSTER_TAPE_T_ULONG;
                bits = BUSTER_TAPE_SPEC_UNSIGNED | BUSTER_TAPE_SPEC_LONG;
            }
            else if (k1 == TAPE_KW_CHAR)
            {
                type = BUSTER_TAPE_TYPE(TAPE_BASIC_UCHAR);
                bits = BUSTER_TAPE_SPEC_UNSIGNED | BUSTER_TAPE_SPEC_CHAR;
            }
            else if (k1 == TAPE_KW_SHORT)
            {
                type = BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT);
                bits = BUSTER_TAPE_SPEC_UNSIGNED | BUSTER_TAPE_SPEC_SHORT;
            }
            if (bits != 0)
            {
                memset(spec, 0, sizeof(*spec));
                spec->type = type;
                spec->bits = bits;
                spec->any = 1;
#if BUSTER_TAPE_DWARF
                spec->dtype = tape_dwarf_spec(cc, type, 0, 0);
#endif
                cc->pos += 2;
                matched = true;
            }
        }
        else
        {
            uint32_t type = 0;
            uint32_t bits = 0;
            uint32_t own_const = 0;
            if (k1 == TAPE_IDENT)
            {
                const TapeValue* const binding = cc->bindings + cc->data[cc->pos + 1u];
                type = binding->type;
                bits = binding->kind == TAPE_VALUE_TYPEDEF ? BUSTER_TAPE_SPEC_OTHER : 0u;
                own_const = binding->flags >> 7;
            }
            else if (k1 - TAPE_KW_VOID <= (uint32_t)(TAPE_KW_BOOL - TAPE_KW_VOID))
            {
                type = tape_spec_single_types[k1 - TAPE_KW_VOID];
                bits = tape_spec_single_bits[k1 - TAPE_KW_VOID];
            }
            if (bits != 0)
            {
                memset(spec, 0, sizeof(*spec));
                spec->bits = bits;
                spec->any = 1;
                if (k0 == TAPE_KW_CONST)
                {
                    spec->flags = BUSTER_TAPE_SPEC_CONST;
                    spec->type = tape_cc_qualify(cc, type, BUSTER_TAPE_QUALIFIER_CONST);
                    spec->own_const = (uint8_t)(own_const | (uint32_t)((spec->type & BUSTER_TAPE_TYPE_DEPTH) != 0));
                }
                else
                {
                    spec->storage = k0 == TAPE_KW_STATIC ? TAPE_STORAGE_STATIC : TAPE_STORAGE_EXTERN;
                    spec->type = type;
                    spec->own_const = (uint8_t)own_const;
                }
#if BUSTER_TAPE_DWARF
                spec->sugar = k1 == TAPE_IDENT ? cc->bindings[cc->data[cc->pos + 1u]].sym : 0u;
                spec->dtype = tape_dwarf_spec(cc, spec->type, spec->sugar, BUSTER_TAPE_SPEC_QUALIFIERS(spec->flags));
#endif
                cc->pos += 2;
                matched = true;
            }
        }
    }
    return matched;
}

static inline __attribute__((always_inline)) bool tape_cc_specifiers_single(TapeCC* cc, TapeSpec* spec)
{
    const uint32_t k0 = tape_cc_peek(cc, 0);
    const uint32_t k1 = tape_cc_peek(cc, 1);
    bool matched = false;
    if (k1 - TAPE_KW_VOID > (uint32_t)(TAPE_KW_EXTENSION - TAPE_KW_VOID))
    {
        uint32_t type = 0;
        uint32_t bits = 0;
        uint32_t own_const = 0;
        if (k0 == TAPE_IDENT)
        {
            const TapeValue* const binding = cc->bindings + cc->data[cc->pos];
            BUSTER_TAPE_WALL_TYPEDEF_NAMED(cc, cc->data[cc->pos]);
            type = binding->type;
            bits = binding->kind == TAPE_VALUE_TYPEDEF ? BUSTER_TAPE_SPEC_OTHER : 0u;
            own_const = binding->flags >> 7;
        }
        else if (k0 - TAPE_KW_VOID <= (uint32_t)(TAPE_KW_BOOL - TAPE_KW_VOID))
        {
            type = tape_spec_single_types[k0 - TAPE_KW_VOID];
            bits = tape_spec_single_bits[k0 - TAPE_KW_VOID];
        }
        if (bits != 0)
        {
            memset(spec, 0, sizeof(*spec));
            spec->type = type;
            spec->bits = bits;
            spec->any = 1;
            spec->own_const = (uint8_t)own_const;
#if BUSTER_TAPE_DWARF
            spec->sugar = k0 == TAPE_IDENT ? cc->bindings[cc->data[cc->pos]].sym : 0u;
            spec->dtype = tape_dwarf_spec(cc, type, spec->sugar, 0);
#endif
            cc->pos += 1;
            matched = true;
        }
    }
    else if (k0 == TAPE_KW_CONST || k0 == TAPE_KW_STATIC || k0 == TAPE_KW_EXTERN || k0 == TAPE_KW_UNSIGNED || k0 == TAPE_KW_STRUCT || k0 == TAPE_KW_UNION)
    {
        matched = tape_cc_specifiers_pair(cc, spec, k0, k1);
    }
    return matched;
}

// Specifiers that define nothing: keywords, typedef names, and records and enums by their tags. The run stops at
// their end (false) or at an attribute list (true), which its caller reads before it runs again; `spec->tag_keyword`
// carries a record's or an enum's keyword across that stop.
static bool tape_cc_specifiers_run(TapeCC* cc, TapeSpec* spec)
{
    bool attribute = false;
    bool more = true;
    while (more)
    {
        if (spec->tag_keyword != 0)
        {
            if (tape_cc_peek(cc, 0) == TAPE_KW_ATTRIBUTE)
            {
                attribute = true;
                more = false;
            }
            else if (tape_cc_peek(cc, 0) != TAPE_IDENT || tape_cc_peek(cc, 1) == TAPE_LBRACE)
            {
                tape_cc_bail(cc, "a record or enum defined inside a type name or a parameter");
                more = false;
            }
            else
            {
                const uint32_t tag = cc->data[cc->pos];
                cc->pos += 1;
                spec->flags |= BUSTER_TAPE_SPEC_TAGGED;
                if (spec->tag_keyword != TAPE_KW_ENUM)
                {
                    spec->type = tape_cc_record_tag(cc, tag, spec->tag_keyword == TAPE_KW_UNION, false);
                }
                else
                {
                    // An enum's tag is bound to its integer type; a record's tag, or none (an enum not yet defined, an
                    // incomplete type), leaves (#3820).
                    if (cc->tags[tag] == 0 || tape_cc_class(cc, cc->tags[tag]) == TAPE_CLASS_RECORD)
                    {
                        tape_cc_bail(cc, "an enum tag that isn't a defined enum's");
                    }
                    spec->type = cc->tags[tag] != 0 ? cc->tags[tag] : BUSTER_TAPE_T_INT;
#if BUSTER_TAPE_DWARF
                    spec->sugar = cc->tags[tag] != 0 ? tape_dwarf_tag_enum(cc->dwarf, tag) : 0u;
#endif
                }
                // A tag after another type's specifier (`struct S struct T`): clang's error (#4706).
                BUSTER_TAPE_SPEC_REPEAT(spec, (spec->bits & BUSTER_TAPE_SPEC_OTHER) != 0);
                spec->bits |= BUSTER_TAPE_SPEC_OTHER;
                spec->any = 1;
                spec->tag_keyword = 0;
            }
        }
        else
        {
            const TapeSpecStep step = tape_cc_spec_token(cc, spec);
            if (step == TAPE_SPEC_TAKEN)
            {
                spec->any = 1;
            }
            else if (step == TAPE_SPEC_END)
            {
                more = false;
            }
            else if (step == TAPE_SPEC_ATTRIBUTE)
            {
                attribute = true;
                more = false;
            }
            else
            {
                spec->tag_keyword = (uint8_t)tape_cc_peek(cc, 0);
                cc->pos += 1;
            }
        }
    }
    return attribute;
}

static inline bool tape_cc_specifiers_end(TapeCC* cc, TapeSpec* spec)
{
    spec->type = tape_cc_spec_type(cc, spec);
    if ((spec->flags & (BUSTER_TAPE_SPEC_CONST | BUSTER_TAPE_SPEC_VOLATILE)) != 0)
    {
        spec->type = tape_cc_qualify(cc, spec->type, BUSTER_TAPE_SPEC_QUALIFIERS(spec->flags));
    }
    // A qualifier beside a typedef name of function type has no effect (#4744): clang's -Wignored-qualifiers, which
    // the full pipeline gives.
    if ((spec->flags & (BUSTER_TAPE_SPEC_CONST | BUSTER_TAPE_SPEC_VOLATILE)) != 0 && tape_cc_class(cc, spec->type) == TAPE_CLASS_FUNCTION)
    {
        tape_cc_bail_warning(cc, "a qualifier on a function type (-Wignored-qualifiers)");
    }
    // (const on a pointer's typedef: the pointer is const itself, which its place's flag says to the assignment check,
    // #3820.)
    spec->own_const |= (uint8_t)((uint32_t)((spec->flags & BUSTER_TAPE_SPEC_CONST) != 0) & (uint32_t)((spec->type & BUSTER_TAPE_TYPE_DEPTH) != 0));
#if BUSTER_TAPE_DWARF
    spec->dtype = tape_dwarf_spec(cc, spec->type, spec->sugar, BUSTER_TAPE_SPEC_QUALIFIERS(spec->flags));
#endif
    return spec->any != 0;
}

static __attribute__((noinline)) bool tape_cc_specifiers_list(TapeCC* cc, TapeSpec* spec)
{
    memset(spec, 0, sizeof(*spec));
    while (tape_cc_specifiers_run(cc, spec))
    {
        if (spec->tag_keyword != 0)
        {
            TapeAttributes ignored = { 0 };
            tape_cc_attributes(cc, &ignored);
        }
        else
        {
            tape_cc_attributes(cc, &spec->attributes);
            spec->any = 1;
        }
    }
    return tape_cc_specifiers_end(cc, spec);
}

static inline bool tape_cc_specifiers_basic(TapeCC* cc, TapeSpec* spec)
{
    return tape_cc_specifiers_single(cc, spec) || tape_cc_specifiers_list(cc, spec);
}

// The same inside a type's constant, where an attribute bails: an attribute's own constant would come back here.
static bool tape_cc_specifiers_constant(TapeCC* cc, TapeSpec* spec)
{
    memset(spec, 0, sizeof(*spec));
    if (tape_cc_specifiers_run(cc, spec))
    {
        tape_cc_const_unread(cc, "an attribute in a type name inside a type's constant");
    }
    return tape_cc_specifiers_end(cc, spec);
}

// ---------------------------------------------------------------------------------------------------------------------
// Integer constant expressions inside types: an array's size, a bit-field's width, an enumerator's value, an
// alignment. Operands are integer constants, enumerators, sizeof and _Alignof of a type name (specifiers and
// pointers) or of a named object with members and elements, __builtin_offsetof, and casts to integer types.

// The binary operators whose condition clang questions (#4422, its DiagnoseConditionalPrecedence): * / % + - << >> & |
// (not ^), each a bit of its token's place from TAPE_STAR.
#define BUSTER_TAPE_CONDITIONAL_PRECEDENCE ((1u << (TAPE_STAR - TAPE_STAR)) | (1u << (TAPE_SLASH - TAPE_STAR)) | (1u << (TAPE_PERCENT - TAPE_STAR)) | \
                                            (1u << (TAPE_PLUS - TAPE_STAR)) | (1u << (TAPE_MINUS - TAPE_STAR)) | (1u << (TAPE_SHL - TAPE_STAR)) | \
                                            (1u << (TAPE_SHR - TAPE_STAR)) | (1u << (TAPE_AMP - TAPE_STAR)) | (1u << (TAPE_PIPE - TAPE_STAR)))

typedef struct TapeConst TapeConst;
struct TapeConst
{
    int64_t value;
    uint8_t is_unsigned;
    uint8_t is_wide;
    // An operation of the value's evaluated operands the full pipeline questions (tape_const_questioned, #3820): the
    // unit leaves where the expression's value has one. A short-circuited operand's and an unselected arm's don't count.
    uint8_t questioned;
    uint8_t made;              // the operator that made it, 0 for a primary or parentheses (tape_const_precedence)
    // Whether clang may take the value for a truth (BUSTER_TAPE_CONST_TRUTH: a comparison's, a logical operator's, a
    // `!`'s, through parentheses, or a cast to _Bool), and whether an operator a conditional's condition can't be without
    // clang's question made it (BUSTER_TAPE_CONST_QUESTIONED_CONDITION, #4422: tape_cc_conditional_precedence's).
    uint8_t truth;
    uint8_t variable;          // not read yet: a declaration's array size that waits for it (c_tape_constants.c)
    uint32_t type;             // the value's type where the folder tracks it exactly (a _Generic's controlling
                               // expression, a choose_expr's arm): a basic integer type, a cast's or an
                               // enumerator's; 0 where it doesn't (tape_const_common_type)
};
#define BUSTER_TAPE_CONST_TRUTH 1u
#define BUSTER_TAPE_CONST_QUESTIONED_CONDITION 2u

typedef struct TapeConstOp TapeConstOp;
struct TapeConstOp
{
    uint8_t token;             // the operator; TAPE_LPAREN for a parenthesis, TAPE_QUESTION and TAPE_COLON for ?:
    uint8_t prec;
    uint8_t unary;
    uint8_t cast_unsigned;     // (for && and ||: a macro's body wrote the operator, #3820)
    uint8_t cast_size;         // a cast's target size, 0 for no cast
    uint32_t cast_type;        // a cast's target type (its result's, for a _Generic's controlling expression)
};

#define BUSTER_TAPE_CONST_STACK 64u
#define BUSTER_TAPE_PREC_UNARY 14u

// A binary operator's precedence, 0 for other tokens.
static const uint8_t tape_binary_precs[TAPE_KIND_COUNT] = {
    [TAPE_STAR] = 13,
    [TAPE_SLASH] = 13,
    [TAPE_PERCENT] = 13,
    [TAPE_PLUS] = 12,
    [TAPE_MINUS] = 12,
    [TAPE_SHL] = 11,
    [TAPE_SHR] = 11,
    [TAPE_LT] = 10,
    [TAPE_GT] = 10,
    [TAPE_LE] = 10,
    [TAPE_GE] = 10,
    [TAPE_EQ] = 9,
    [TAPE_NE] = 9,
    [TAPE_AMP] = 8,
    [TAPE_CARET] = 7,
    [TAPE_PIPE] = 6,
    [TAPE_AMPAMP] = 5,
    [TAPE_PIPEPIPE] = 4,
};

static TapeConst tape_const_normalize(TapeConst c)
{
    if (!c.is_wide)
    {
        c.value = c.is_unsigned ? (int64_t)(uint32_t)c.value : (int64_t)(int32_t)c.value;
    }
    return c;
}

// Whether a binary operator `token` over operands that operators `left` and `right` made (0: none, or parentheses) has a
// precedence clang asks about (#3820), as tape_cc_precedence_check does in run-time expressions: one comparison inside
// & ^ | (-Wparentheses; two are quiet), && inside || (-Wlogical-op-parentheses), & inside ^ or |, ^ inside | (-Wbitwise-op-parentheses),
// + or - inside a shift (-Wshift-op-parentheses), and ! on a comparison's left operand (-Wlogical-not-parentheses).
static bool tape_const_precedence(uint32_t token, uint32_t left, uint32_t right)
{
    const bool compare_left = left >= TAPE_LT && left <= TAPE_NE;
    const bool compare_right = right >= TAPE_LT && right <= TAPE_NE;
    const bool bitwise = token == TAPE_AMP || token == TAPE_CARET || token == TAPE_PIPE;
    const bool additive = left == TAPE_PLUS || left == TAPE_MINUS || right == TAPE_PLUS || right == TAPE_MINUS;
    return (bitwise && compare_left != compare_right) || (token == TAPE_PIPEPIPE && (left == TAPE_AMPAMP || right == TAPE_AMPAMP)) ||
           (token == TAPE_PIPE && (left == TAPE_AMP || left == TAPE_CARET || right == TAPE_AMP || right == TAPE_CARET)) ||
           (token == TAPE_CARET && (left == TAPE_AMP || right == TAPE_AMP)) || ((token == TAPE_SHL || token == TAPE_SHR) && additive) ||
           (token >= TAPE_LT && token <= TAPE_NE && left == TAPE_BANG);
}

// The value of two constants under a binary operator, with C's conversions between int, unsigned, long and unsigned long.
static TapeConst tape_const_binary(uint32_t token, TapeConst a, TapeConst b)
{
    TapeConst r;
    const bool compare = token >= TAPE_LT && token <= TAPE_PIPEPIPE;
    const bool shift = token == TAPE_SHL || token == TAPE_SHR;
    r.is_wide = shift ? a.is_wide : (uint8_t)(a.is_wide | b.is_wide);
    r.is_unsigned = shift ? a.is_unsigned : (uint8_t)((a.is_unsigned && (a.is_wide || !b.is_wide)) || (b.is_unsigned && (b.is_wide || !a.is_wide)));
    const bool u = r.is_unsigned != 0;
    if (!shift && u && !r.is_wide)
    {
        // Both operands as unsigned int: a negative int's sign bits past 32 would otherwise decide a comparison, a
        // division or a remainder (-2147483647 < -32767u, -1 / 2u).
        a.value = (int64_t)(uint32_t)a.value;
        b.value = (int64_t)(uint32_t)b.value;
    }
    const uint64_t x = (uint64_t)a.value;
    const uint64_t y = (uint64_t)b.value;
    uint64_t v = 0;
    switch (token)
    {
        case TAPE_STAR: v = x * y; break;
        case TAPE_SLASH: v = y == 0 ? 0 : (u ? x / y : (uint64_t)(a.value == INT64_MIN && b.value == -1 ? a.value : a.value / b.value)); break;
        case TAPE_PERCENT: v = y == 0 ? 0 : (u ? x % y : (uint64_t)(b.value == -1 ? 0 : a.value % b.value)); break;
        case TAPE_PLUS: v = x + y; break;
        case TAPE_MINUS: v = x - y; break;
        case TAPE_SHL: v = x << (y & 63u); break;
        case TAPE_SHR: v = u ? (r.is_wide ? x >> (y & 63u) : (uint64_t)((uint32_t)x >> (y & 31u))) : (uint64_t)(a.value >> (y & 63u)); break;
        case TAPE_AMP: v = x & y; break;
        case TAPE_CARET: v = x ^ y; break;
        case TAPE_PIPE: v = x | y; break;
        case TAPE_LT: v = u ? x < y : a.value < b.value; break;
        case TAPE_GT: v = u ? x > y : a.value > b.value; break;
        case TAPE_LE: v = u ? x <= y : a.value <= b.value; break;
        case TAPE_GE: v = u ? x >= y : a.value >= b.value; break;
        case TAPE_EQ: v = x == y; break;
        case TAPE_NE: v = x != y; break;
        case TAPE_AMPAMP: v = x != 0 && y != 0; break;
        case TAPE_PIPEPIPE: v = x != 0 || y != 0; break;
        default: break;
    }
    r.value = (int64_t)v;
    if (compare)
    {
        r.is_wide = 0;
        r.is_unsigned = 0;
    }
    // A right operand && or || doesn't evaluate doesn't count.
    const bool decided = (token == TAPE_AMPAMP && x == 0) || (token == TAPE_PIPEPIPE && x != 0);
    r.questioned = (uint8_t)(a.questioned | (decided ? 0u : b.questioned));
    return tape_const_normalize(r);
}

// What the full pipeline has to say of two constants under a binary operator, as clang's checks of a shift's and a
// division's operands and of constant arithmetic have it (#3820), by where it says it:
//   - at run time's places alone (DiagRuntimeBehavior: quiet in unevaluated operands, skipped branches and code no
//     path reaches): a division or a remainder by zero (-Wdivision-by-zero), a shift by a negative count or by one
//     past the left operand's width (-Wshift-count-negative, -Wshift-count-overflow), a left shift of a negative
//     signed value (-Wshift-negative-value);
//   - where it is evaluated, reached or not: signed arithmetic that overflows (-Winteger-overflow);
//   - always: a signed left shift whose result needs more bits than its type and its sign bit (-Wshift-overflow).
// The path leaves such a unit to the full pipeline, which reports it. (Under -fwrapv clang reports no shift's overflow
// or negative value; the path leaves those units too.)
#define BUSTER_TAPE_QUESTION_NONE 0u
#define BUSTER_TAPE_QUESTION_RUNTIME 1u
#define BUSTER_TAPE_QUESTION_EVALUATED 2u
#define BUSTER_TAPE_QUESTION_ALWAYS 3u

// The operators a constant's operation can be questioned for: the rest skip the call.
#define BUSTER_TAPE_QUESTIONABLE(token) ((((1u << (TAPE_SHL - TAPE_STAR)) | (1u << (TAPE_SHR - TAPE_STAR)) | (1u << (TAPE_SLASH - TAPE_STAR)) | (1u << (TAPE_PERCENT - TAPE_STAR)) | \
                                           (1u << (TAPE_PLUS - TAPE_STAR)) | (1u << (TAPE_MINUS - TAPE_STAR)) | (1u << 0u)) >> (((token) - TAPE_STAR) & 31u)) & ((token) >= TAPE_STAR) & ((token) <= TAPE_NE))

static uint32_t tape_const_questioned(uint32_t token, TapeConst a, TapeConst b)
{
    const uint32_t width = a.is_wide != 0 ? 64u : 32u;
    const bool shift = token == TAPE_SHL || token == TAPE_SHR;
    uint32_t questioned = BUSTER_TAPE_QUESTION_NONE;
    if (shift)
    {
        if ((b.is_unsigned == 0 && b.value < 0) || (uint64_t)b.value >= width)
        {
            questioned = BUSTER_TAPE_QUESTION_RUNTIME;
        }
        else if (token == TAPE_SHL && a.is_unsigned == 0)
        {
            // The left operand's significant bits as a signed value, the sign's among them.
            const uint64_t magnitude = a.value < 0 ? ~(uint64_t)a.value : (uint64_t)a.value;
            const uint32_t bits = 65u - (uint32_t)(magnitude == 0 ? 64 : __builtin_clzll(magnitude));
            questioned = a.value < 0 ? BUSTER_TAPE_QUESTION_RUNTIME
                                     : ((uint64_t)b.value + bits > (uint64_t)width + 1u ? BUSTER_TAPE_QUESTION_ALWAYS : BUSTER_TAPE_QUESTION_NONE);
        }
    }
    else if (token == TAPE_SLASH || token == TAPE_PERCENT)
    {
        const bool wide = (a.is_wide | b.is_wide) != 0;
        const bool is_unsigned = (a.is_unsigned && (a.is_wide || !b.is_wide)) || (b.is_unsigned && (b.is_wide || !a.is_wide));
        const int64_t least = wide ? INT64_MIN : INT32_MIN;
        questioned = b.value == 0 ? BUSTER_TAPE_QUESTION_RUNTIME
                                  : (!is_unsigned && a.value == least && b.value == -1 ? BUSTER_TAPE_QUESTION_EVALUATED : BUSTER_TAPE_QUESTION_NONE);
    }
    else if (token == TAPE_PLUS || token == TAPE_MINUS || token == TAPE_STAR)
    {
        const bool wide = (a.is_wide | b.is_wide) != 0;
        const bool is_unsigned = (a.is_unsigned && (a.is_wide || !b.is_wide)) || (b.is_unsigned && (b.is_wide || !a.is_wide));
        int64_t result = 0;
        const bool over = token == TAPE_PLUS ? __builtin_add_overflow(a.value, b.value, &result)
                        : (token == TAPE_MINUS ? __builtin_sub_overflow(a.value, b.value, &result) : __builtin_mul_overflow(a.value, b.value, &result));
        questioned = !is_unsigned && (over || (!wide && result != (int64_t)(int32_t)result)) ? BUSTER_TAPE_QUESTION_EVALUATED : BUSTER_TAPE_QUESTION_NONE;
    }
    return questioned;
}

static bool tape_cc_const_fold(TapeCC* cc, TapeConst* result);

// `(PARAMETERS)` after a type name's specifiers, at its `(` (#3820, #4244): a function returning `result`, whose
// parameters are specifiers and stars each (or `void` alone, or none), `...` last. Its type.
// (A parameter that is more leaves, as the simple type name does: these are read without the declarator's frames.)
static __attribute__((noinline, cold)) uint32_t tape_cc_simple_function_params(TapeCC* cc, uint32_t result)
{
    cc->pos += 1;
    uint32_t params[BUSTER_TAPE_SIMPLE_PARAMS];
    uint32_t count = 0;
    uint8_t flags = 0;
    if (tape_cc_peek(cc, 0) == TAPE_RPAREN)
    {
        flags = BUSTER_TAPE_TYPE_OLD_STYLE;
    }
    else if (tape_cc_peek(cc, 0) == TAPE_KW_VOID && tape_cc_peek(cc, 1) == TAPE_RPAREN)
    {
        cc->pos += 1;
    }
    else
    {
        bool reading = true;
        while (reading && cc->bail == NULL)
        {
            if (tape_cc_peek(cc, 0) == TAPE_ELLIPSIS && count != 0)
            {
                cc->pos += 1;
                flags = BUSTER_TAPE_TYPE_VARIADIC;
                reading = false;
            }
            else if (count == BUSTER_TAPE_SIMPLE_PARAMS || !tape_cc_starts_type_at(cc, 0))
            {
                tape_cc_const_unread(cc, "a function pointer's parameter inside a type's constant the path doesn't read");
                reading = false;
            }
            else
            {
                TapeSpec spec;
                (void)tape_cc_specifiers_constant(cc, &spec);
                uint32_t param = spec.type;
                uint32_t seen = 0;     // this pointer's qualifiers (#4711)
                while (tape_cc_peek(cc, 0) == TAPE_STAR || tape_cc_peek(cc, 0) == TAPE_KW_CONST || tape_cc_peek(cc, 0) == TAPE_KW_VOLATILE || tape_cc_peek(cc, 0) == TAPE_KW_RESTRICT)
                {
                    const uint32_t kind = tape_cc_peek(cc, 0);
                    const uint32_t bit = kind == TAPE_STAR ? 0u : tape_cc_star_qualifier(kind, 1);
                    if ((seen & bit) != 0)
                    {
                        tape_cc_qualifier_again(cc);
                    }
                    seen = (seen | bit) & (0u - (uint32_t)(kind != TAPE_STAR));
                    if (kind == TAPE_STAR)
                    {
                        param = tape_cc_pointer_to(cc, param);
                    }
                    else if (kind != TAPE_KW_RESTRICT)
                    {
                        param = tape_cc_qualify(cc, param, kind == TAPE_KW_CONST ? BUSTER_TAPE_QUALIFIER_CONST : BUSTER_TAPE_QUALIFIER_VOLATILE);
                    }
                    cc->pos += 1;
                }
                if (tape_cc_class(cc, param) == TAPE_CLASS_VOID)
                {
                    tape_cc_bail(cc, "a void parameter that isn't the list's only one");
                }
                params[count] = param;
                count += 1;
                reading = tape_cc_accept(cc, TAPE_COMMA);
            }
        }
    }
    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a function pointer's parameters");
    uint32_t type = BUSTER_TAPE_T_INT;
    if (cc->param_count + count > cc->param_capacity)
    {
        tape_cc_bail(cc, "the parameter table is full");
    }
    else if (cc->bail == NULL)
    {
        const uint32_t first = cc->param_count;
        memcpy(cc->params + first, params, (uint64_t)count * 4u);
        cc->param_count += count;
        const uint32_t function = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_FUNCTION, .flags = (uint8_t)(flags | BUSTER_TAPE_TYPE_COMPLETE), .abi = BUSTER_TAPE_ABI_MEMORY, .size = 1, .align = 1,
                                                                   .inner = result, .count = count, .first = first }, TAPE_CLASS_FUNCTION);
        type = function;
    }
    return type;
}

// `(*)(PARAMETERS)` after a type name's specifiers and stars, at the current token (#3820): a pointer to a function
// returning `result` (tape_cc_simple_function_params).
static __attribute__((noinline, cold)) uint32_t tape_cc_simple_function_pointer(TapeCC* cc, uint32_t result)
{
    cc->pos += 3;
    return tape_cc_pointer_to(cc, tape_cc_simple_function_params(cc, result));
}

// Array suffixes after a type name's specifiers, `[2][1 + 2]`, at the current token (#3820, #4244): the arrays of
// `element` they make. A size is folded by the folder itself (tape_cc_const_fold: a literal's arithmetic, an
// enumerator, a sizeof, a _Generic), as a declarator's size is; a flexible or star size (`[]`, `[*]`, a type
// name's variable length array) leaves here as it did at the literal. A zero bound leaves too (the declarator
// reader takes it with a pedantic warning in a declaration, never in a type name the folder reads).
static __attribute__((noinline, cold)) uint32_t tape_cc_simple_arrays(TapeCC* cc, uint32_t element)
{
    uint64_t counts[8];
    uint32_t suffixes = 0;
    while (tape_cc_peek(cc, 0) == TAPE_LBRACKET && cc->bail == NULL)
    {
        if (suffixes == 8u)
        {
            tape_cc_const_unread(cc, "an array's size inside a type's constant that isn't a literal");
        }
        else
        {
            cc->pos += 1;
            if (tape_cc_peek(cc, 0) == TAPE_RBRACKET || tape_cc_peek(cc, 0) == TAPE_STAR)
            {
                tape_cc_const_unread(cc, "an array's size inside a type's constant that isn't a literal");
            }
            else
            {
                TapeConst size;
                if (tape_cc_const_fold(cc, &size) && cc->bail == NULL)
                {
                    if (size.value <= 0 || size.value > 0x7fffffff)
                    {
                        tape_cc_const_unread(cc, "an array's size inside a type's constant that isn't a literal");
                    }
                    else
                    {
                        counts[suffixes] = (uint64_t)size.value;
                        suffixes += 1;
                        tape_cc_expect(cc, TAPE_RBRACKET, "expected ] after an array's size in a type name");
                    }
                }
            }
        }
    }
    uint32_t type = element;
    for (uint32_t i = suffixes; i != 0 && cc->bail == NULL; i -= 1)
    {
        type = tape_cc_array_of(cc, type, counts[i - 1u], false);
    }
    return type;
}

// A type name of specifiers and pointer stars, at the current token: its type.
static uint32_t tape_cc_simple_type_name(TapeCC* cc)
{
    TapeSpec spec;
    (void)tape_cc_specifiers_constant(cc, &spec);
    uint32_t type = spec.type;
    bool more = true;
    uint32_t seen = 0;             // this pointer's qualifiers (#4711)
    while (more)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_STAR)
        {
            type = tape_cc_pointer_to(cc, type);
            seen = 0;
            cc->pos += 1;
        }
        else if (kind == TAPE_KW_CONST || kind == TAPE_KW_VOLATILE || kind == TAPE_KW_RESTRICT)
        {
            const uint32_t bit = tape_cc_star_qualifier(kind, 1);
            if ((seen & bit) != 0)
            {
                tape_cc_qualifier_again(cc);
            }
            seen |= bit;
            if (kind != TAPE_KW_RESTRICT)
            {
                type = tape_cc_qualify(cc, type, kind == TAPE_KW_CONST ? BUSTER_TAPE_QUALIFIER_CONST : BUSTER_TAPE_QUALIFIER_VOLATILE);
            }
            cc->pos += 1;
        }
        else
        {
            more = false;
        }
    }
    if (tape_cc_peek(cc, 0) == TAPE_LPAREN && tape_cc_peek(cc, 1) == TAPE_STAR && tape_cc_peek(cc, 2) == TAPE_RPAREN && tape_cc_peek(cc, 3) == TAPE_LPAREN)
    {
        type = tape_cc_simple_function_pointer(cc, type);
    }
    else if (tape_cc_peek(cc, 0) == TAPE_LPAREN && tape_cc_peek(cc, 1) == TAPE_STAR && tape_cc_peek(cc, 2) == TAPE_RPAREN)
    {
        // `(*)`, and a pointer to the array its suffixes make (#3820).
        cc->pos += 3;
        type = tape_cc_pointer_to(cc, tape_cc_simple_arrays(cc, type));
    }
    else if (tape_cc_peek(cc, 0) == TAPE_LBRACKET)
    {
        type = tape_cc_simple_arrays(cc, type);
    }
    else if (tape_cc_peek(cc, 0) == TAPE_LPAREN && tape_cc_peek(cc, 1) != TAPE_STAR)
    {
        // A function type name, `int (*)(int)` without its pointer: `int(int)` (#4244).
        type = tape_cc_simple_function_params(cc, type);
    }
    // (A _Generic association's `:` ends it too, as a cast's or sizeof's `)` and a builtin's `,` do; each
    // caller expects its own terminator.)
    if (tape_cc_peek(cc, 0) != TAPE_RPAREN && tape_cc_peek(cc, 0) != TAPE_COMMA && tape_cc_peek(cc, 0) != TAPE_COLON)
    {
        tape_cc_const_unread(cc, "a type name inside a type's constant that is more than specifiers and pointers");
    }
    return type;
}

// From a `(` or `[` at the current token past its partner, nested brackets of either kind included.
static void tape_cc_skip_balanced(TapeCC* cc)
{
    uint32_t depth = 0;
    bool skipping = true;
    while (skipping && cc->bail == NULL)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_EOF)
        {
            tape_cc_bail(cc, "the unit ends inside brackets");
        }
        else
        {
            depth += kind == TAPE_LPAREN || kind == TAPE_LBRACKET;
            depth -= kind == TAPE_RPAREN || kind == TAPE_RBRACKET;
            cc->pos += 1;
            skipping = depth != 0;
        }
    }
}

// A cast at the current `(` inside sizeof inside a type's constant, as offsetof's old spelling has one (`((T *)0)->m`):
// sizeof doesn't evaluate its operand, which is passed over (a name or a constant with what follows it, or a
// parenthesis). The cast's type.
static __attribute__((noinline, cold)) uint32_t tape_cc_simple_object_cast(TapeCC* cc)
{
    cc->pos += 1;
    const uint32_t cast = tape_cc_simple_type_name(cc);
    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a cast's type");
    const uint32_t first = tape_cc_peek(cc, 0);
    if (first == TAPE_IDENT || BUSTER_TAPE_KIND_INT(first) || first == TAPE_NUMBER)
    {
        cc->pos += 1;
        bool postfix = true;
        while (postfix && cc->bail == NULL)
        {
            const uint32_t next = tape_cc_peek(cc, 0);
            if ((next == TAPE_DOT || next == TAPE_ARROW) && tape_cc_peek(cc, 1) == TAPE_IDENT)
            {
                cc->pos += 2;
            }
            else if (next == TAPE_LBRACKET || next == TAPE_LPAREN)
            {
                tape_cc_skip_balanced(cc);
            }
            else
            {
                postfix = false;
            }
        }
    }
    else if (first == TAPE_LPAREN)
    {
        tape_cc_skip_balanced(cc);
    }
    else
    {
        tape_cc_const_unread(cc, "sizeof of a cast inside a type's constant whose operand the path doesn't pass over");
    }
    return cast;
}

// A pointer or an array and an integer added inside sizeof's parenthesis (`(arr + 1)[0]`), at the `+` or `-`: a
// pointer of the same type; the integer, not evaluated, is passed over. The folder takes an integer literal or a named
// integer object after a complete object's pointer alone; anything else is the engine's (tape_cc_const_unread), which
// types the operand and refuses what clang does (#4866): a pointer to an incomplete type, a pointer or a floating, a
// record's or an undeclared operand.
static __attribute__((noinline, cold)) uint32_t tape_cc_simple_object_sum(TapeCC* cc, uint32_t type)
{
    const uint32_t pointer = tape_cc_is_pointer(type) ? type : tape_cc_pointer_to(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner);
    const uint32_t pointee = tape_cc_pointee(cc, pointer);
    const uint32_t pointee_class = tape_cc_class(cc, pointee);
    const uint32_t operand = tape_cc_peek(cc, 1);
    bool integer = BUSTER_TAPE_KIND_INT(operand);
    if (operand == TAPE_IDENT)
    {
        const TapeValue* const binding = cc->bindings + cc->data[cc->pos + 1u];
        const uint32_t binding_kind = binding->kind;
        const bool object = binding_kind == TAPE_VALUE_LOCAL || binding_kind == TAPE_VALUE_GLOBAL || binding_kind == TAPE_VALUE_GLOBAL_GOT ||
                            binding_kind == TAPE_VALUE_TLS || binding_kind == TAPE_VALUE_IMM || binding_kind == TAPE_VALUE_IND_SLOT;
        integer = object && tape_class_in(tape_cc_class(cc, binding->type), BUSTER_TAPE_CLASSES_INTEGER);
    }
    if (!integer || !tape_cc_type_complete(cc, pointee) || pointee_class == TAPE_CLASS_VOID || pointee_class == TAPE_CLASS_FUNCTION ||
        pointee_class == TAPE_CLASS_UNSUPPORTED)
    {
        tape_cc_const_unread(cc, "sizeof of a sum inside a type's constant the folder doesn't read");
    }
    else
    {
        if (operand == TAPE_IDENT)
        {
            BUSTER_TAPE_WALL_USE(cc, cc->data[cc->pos + 1u], BUSTER_TAPE_WALL_USE_UNEVALUATED);
        }
        cc->pos += 2;
    }
    return pointer;
}

// The type of a named object with `.member`, `->member`, `[...]` after it and `*` before it, for sizeof inside a
// type's constant. The current token is the first after `sizeof`.
static uint32_t tape_cc_simple_object_type(TapeCC* cc)
{
    uint32_t parens = 0;
    uint32_t stars = 0;
    bool prefix = true;
    uint32_t cast = 0;
    while (prefix)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (__builtin_expect(kind == TAPE_LPAREN && stars == 0, 0) && tape_cc_starts_type_at(cc, 1))
        {
            cast = tape_cc_simple_object_cast(cc);
            prefix = false;
        }
        else if (kind == TAPE_LPAREN)
        {
            parens += 1;
            cc->pos += 1;
        }
        else if (kind == TAPE_STAR)
        {
            stars += 1;
            cc->pos += 1;
        }
        else
        {
            prefix = false;
        }
    }
    uint32_t type = BUSTER_TAPE_T_INT;
    if (cast != 0)
    {
        type = cast;
    }
    else if (tape_cc_peek(cc, 0) == TAPE_STRING && stars == 0)
    {
        // A run of joined literals (#4244): one prefix throughout (a wide literal joined to a narrow one is
        // clang's error, left here), their lengths in bytes (a wide one's in its code units, 4 bytes each, 2
        // for u's) plus the terminating unit. The element is the wide one's (wchar_t is int, char32_t unsigned
        // int, char16_t unsigned short on this target), else the narrow run's as one literal's is.
        const TapeString* first = cc->tape->strings + cc->data[cc->pos];
        const uint32_t prefix = first->prefix;
        const uint32_t width = prefix == 'u' ? 2u : prefix == 0 ? 1u : 4u;
        uint32_t flags = 0;
        uint64_t bytes = 0;
        bool joined = true;
        while (tape_cc_peek(cc, 0) == TAPE_STRING && cc->bail == NULL)
        {
            const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
            if (string->prefix != prefix)
            {
                tape_cc_const_unread(cc, "sizeof of a wide or joined string literal inside a type's constant");
                joined = false;
            }
            else
            {
                flags |= string->flags;
                bytes += string->length;
                cc->pos += 1;
            }
        }
        if (joined)
        {
            const uint32_t element = prefix == 'u' ? BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT) : prefix == 'U' ? BUSTER_TAPE_T_UINT
                                     : prefix == 'L'                                     ? BUSTER_TAPE_T_INT
                                                                                         : tape_cc_string_element(cc, flags);
            type = tape_cc_array_of(cc, element, bytes / width + 1u, false);
        }
    }
    else if (tape_cc_peek(cc, 0) != TAPE_IDENT)
    {
        tape_cc_const_unread(cc, "sizeof of an expression inside a type's constant that isn't a named object");
    }
    else
    {
        const TapeValue* const binding = cc->bindings + cc->data[cc->pos];
        const uint32_t binding_kind = binding->kind;
        // (An object another module may define, or a thread's, has its type here too, #3820; and a local aligned past
        // the frame's 16 bytes, which is bound through its address's slot, #4252.)
        if (binding_kind != TAPE_VALUE_LOCAL && binding_kind != TAPE_VALUE_GLOBAL && binding_kind != TAPE_VALUE_GLOBAL_GOT && binding_kind != TAPE_VALUE_TLS &&
            binding_kind != TAPE_VALUE_IMM && binding_kind != TAPE_VALUE_IND_SLOT)
        {
            tape_cc_const_unread(cc, "sizeof of a name that isn't an object, inside a type's constant");
        }
        BUSTER_TAPE_WALL_USE(cc, cc->data[cc->pos], BUSTER_TAPE_WALL_USE_UNEVALUATED);
        type = binding->type;
        cc->pos += 1;
    }
    bool more = true;
    while (more)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_DOT || kind == TAPE_ARROW)
        {
            cc->pos += 1;
            if (kind == TAPE_ARROW)
            {
                type = tape_cc_pointee(cc, type);
            }
            const uint64_t member = tape_cc_peek(cc, 0) == TAPE_IDENT && tape_cc_class(cc, type) == TAPE_CLASS_RECORD ? tape_cc_member_find(cc, type >> BUSTER_TAPE_TYPE_SHIFT, cc->data[cc->pos]) : 0u;
            if (member == 0)
            {
                tape_cc_bail(cc, "a member the record doesn't have");
                more = false;
            }
            else
            {
                type = (uint32_t)member;
                cc->pos += 1;
            }
        }
        else if (kind == TAPE_LBRACKET)
        {
            // The index doesn't matter to the type: skip to its bracket.
            uint32_t depth = 1;
            cc->pos += 1;
            while (depth != 0)
            {
                const uint32_t inner = tape_cc_peek(cc, 0);
                if (inner == TAPE_EOF)
                {
                    tape_cc_bail(cc, "the unit ends inside brackets");
                    depth = 0;
                }
                else
                {
                    depth += inner == TAPE_LBRACKET;
                    depth -= inner == TAPE_RBRACKET;
                    cc->pos += 1;
                }
            }
            type = tape_cc_pointee(cc, type);
        }
        else if (kind == TAPE_RPAREN && parens != 0)
        {
            parens -= 1;
            cc->pos += 1;
        }
        else if (__builtin_expect((kind == TAPE_PLUS || kind == TAPE_MINUS) && parens != 0, 0) && cc->bail == NULL &&
                 (tape_cc_is_pointer(type) || tape_cc_class(cc, type) == TAPE_CLASS_ARRAY))
        {
            type = tape_cc_simple_object_sum(cc, type);
        }
        else
        {
            more = false;
        }
    }
    while (stars != 0)
    {
        type = tape_cc_pointee(cc, type);
        stars -= 1;
    }
    if (parens != 0)
    {
        tape_cc_const_unread(cc, "sizeof of an expression the path doesn't type inside a type's constant");
    }
    return type;
}

// __builtin_offsetof's operands after its `(`: a type name, a comma, and members and constant indices.
// `variable` (where not NULL: an expression's offsetof) may receive one index that is a name, GNU's offsetof with an
// index computed at run time: its identifier, with its element's size in `scale`; the offset returned is the rest.
static int64_t tape_cc_offsetof(TapeCC* cc, uint32_t type, uint32_t* variable, uint64_t* scale)
{
    int64_t offset = 0;
    tape_cc_expect(cc, TAPE_COMMA, "expected , in offsetof");
    bool first = true;
    bool more = true;
    while (more)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_IDENT && first)
        {
            first = false;
        }
        else if (first)
        {
            // The designator starts with a member's name (#4215).
            tape_cc_bail(cc, "offsetof without a member designator");
            more = false;
        }
        else if (kind == TAPE_DOT && !first)
        {
            cc->pos += 1;
        }
        else if (kind == TAPE_LBRACKET && tape_cc_class(cc, type) != TAPE_CLASS_ARRAY)
        {
            // Only an array is indexed: a scalar's or a pointer's subscript is clang's error (#4215).
            tape_cc_bail(cc, "offsetof's subscript of something that isn't an array");
            more = false;
        }
        else if (kind == TAPE_LBRACKET)
        {
            // An integer literal, or a constant the folder folds (#4244: `offsetof(S, a[1 + 1])` in an
            // enumerator); a run-time index (variable) stays the caller's.
            cc->pos += 1;
            int64_t index = 0;
            bool named = false;
            if (BUSTER_TAPE_KIND_INT(tape_cc_peek(cc, 0)) && tape_cc_peek(cc, 1) == TAPE_RBRACKET)
            {
                index = (int64_t)cc->data[cc->pos];
                cc->pos += 1;
            }
            else if (variable != NULL && *variable == 0 && tape_cc_peek(cc, 0) == TAPE_IDENT && tape_cc_peek(cc, 1) == TAPE_RBRACKET)
            {
                *variable = cc->data[cc->pos];
                cc->pos += 1;
                named = true;
            }
            else
            {
                TapeConst folded;
                if (tape_cc_const_fold(cc, &folded) && folded.value >= 0)
                {
                    index = folded.value;
                }
                else if (cc->bail == NULL)
                {
                    tape_cc_bail(cc, "an index in offsetof that isn't an integer literal");
                }
            }
            tape_cc_expect(cc, TAPE_RBRACKET, "expected ] in offsetof");
            type = tape_cc_pointee(cc, type);
            if (named)
            {
                *scale = tape_cc_size(cc, type);
            }
            offset += index * (int64_t)tape_cc_size(cc, type);
            continue;
        }
        else
        {
            more = false;
        }
        if (more)
        {
            const uint64_t member = tape_cc_peek(cc, 0) == TAPE_IDENT && tape_cc_class(cc, type) == TAPE_CLASS_RECORD ? tape_cc_member_find(cc, type >> BUSTER_TAPE_TYPE_SHIFT, cc->data[cc->pos]) : 0u;
            if (member == 0 || tape_cc_class(cc, (uint32_t)member) == TAPE_CLASS_BITFIELD)
            {
                tape_cc_bail(cc, "offsetof of something that isn't a member");
                more = false;
            }
            else
            {
                offset += (uint32_t)(member >> 32) & BUSTER_TAPE_MEMBER_OFFSET_MASK;
                type = (uint32_t)member;
                cc->pos += 1;
            }
        }
    }
    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after offsetof");
    return offset;
}

// The folded value's type where the folder tracks it exactly (#4244): the six basic integer types a literal or
// sizeof makes, a cast's and an enumerator's type, and what integer promotions and the usual arithmetic
// conversions make of two of those. Anything else is 0, and a _Generic or choose_expr that needs the type
// leaves then, as what it doesn't track does. An enumerator's type (an enum's entry from BUSTER_TAPE_ENUM_HANDLE
// up) is never a controlling expression's: clang gives each enumerator its value's type, the path its enum's
// until the body ends (#4244's refusal in c_tape_test.c).
static uint32_t tape_const_ranked(uint32_t type, uint32_t* rank, bool* is_unsigned)
{
    uint32_t found = type;
    if (type == BUSTER_TAPE_T_INT) { *rank = 3u; *is_unsigned = false; }
    else if (type == BUSTER_TAPE_T_UINT) { *rank = 3u; *is_unsigned = true; }
    else if (type == BUSTER_TAPE_T_LONG) { *rank = 4u; *is_unsigned = false; }
    else if (type == BUSTER_TAPE_T_ULONG) { *rank = 4u; *is_unsigned = true; }
    else if (type == BUSTER_TAPE_T_LLONG) { *rank = 5u; *is_unsigned = false; }
    else if (type == BUSTER_TAPE_T_ULLONG) { *rank = 5u; *is_unsigned = true; }
    else { found = 0; }
    return found;
}

static uint32_t tape_const_promoted(const TapeCC* cc, uint32_t type)
{
    uint32_t rank = 0;
    bool is_unsigned = false;
    uint32_t promoted = tape_const_ranked(type, &rank, &is_unsigned);
    if (promoted == 0 && type != 0 && tape_class_in(tape_cc_class(cc, type), BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I8) |
                                                                                 BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U8) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I16) |
                                                                                 BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U16)))
    {
        promoted = BUSTER_TAPE_T_INT;
    }
    return promoted;
}

static uint32_t tape_const_common_type(const TapeCC* cc, uint32_t a, uint32_t b)
{
    const uint32_t pa = tape_const_promoted(cc, a);
    const uint32_t pb = tape_const_promoted(cc, b);
    uint32_t ra = 0;
    uint32_t rb = 0;
    bool ua = false;
    bool ub = false;
    uint32_t common = 0;
    if (pa != 0 && pb != 0)
    {
        (void)tape_const_ranked(pa, &ra, &ua);
        (void)tape_const_ranked(pb, &rb, &ub);
        if (ua == ub)
        {
            common = ra >= rb ? pa : pb;
        }
        else
        {
            // (The usual arithmetic conversions, C11 6.3.1.8: the unsigned type where its rank is the signed
            // one's or more, the signed where it holds all the unsigned's values (a wider signed one), else
            // the unsigned type of the signed one's rank.)
            const uint32_t urank = ua ? ra : rb;
            const uint32_t srank = ua ? rb : ra;
            const uint32_t utype = ua ? pa : pb;
            const uint32_t stype = ua ? pb : pa;
            const uint32_t uwidth = urank == 3u ? 32u : 64u;
            const uint32_t swidth = srank == 3u ? 32u : 64u;
            common = urank >= srank || swidth <= uwidth ? (srank == 3u ? BUSTER_TAPE_T_UINT : srank == 4u ? BUSTER_TAPE_T_ULONG : BUSTER_TAPE_T_ULLONG) : stype;
            if (urank >= srank)
            {
                common = utype;
            }
        }
    }
    return common;
}

static bool tape_cc_const_fold(TapeCC* cc, TapeConst* result);

#define BUSTER_TAPE_CONST_GENERIC_TYPES 64u // a folder _Generic's associations (the engine's count, c_tape_expr.c)

// The tokens of the arm at the current token, passed over to its `,` or the enclosing `)` (not taken), as the
// engine passes over a _Generic's arms it doesn't choose (tape_cc_generic_select): nested brackets of any kind
// hold their commas. 0 where the unit ends inside it.
static bool tape_cc_const_skip_arm(TapeCC* cc)
{
    uint32_t depth = 0;
    bool skipping = true;
    bool passed = true;
    while (skipping)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_EOF)
        {
            tape_cc_const_unread(cc, "an operand the path doesn't read inside a type's constant");
            passed = false;
            skipping = false;
        }
        else if (depth == 0 && (kind == TAPE_COMMA || kind == TAPE_RPAREN))
        {
            skipping = false;
        }
        else
        {
            depth += kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE;
            depth -= kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE;
            cc->pos += 1;
        }
    }
    return passed;
}

// A _Generic association's type `type`, its tokens read from `from` (counted from the hold) to here, as
// tape_cc_generic_association checks them in the engine: one no value has (a qualified, array or function
// type, an incomplete record), one compatible with an earlier association's, leaves. Duplicated here because
// the engine is c_tape_expr.c's and types never call it (check-call-graph).
static void tape_cc_const_generic_association(TapeCC* cc, uint32_t type, uint32_t from, const uint32_t* earlier, uint32_t count)
{
    const uint32_t cls = tape_cc_class(cc, type);
    bool qualified = tape_cc_own_qualifiers(type) != 0;
    bool star = false;
    bool any = false;
    for (uint32_t i = cc->hold + from; i < cc->pos; i += 1)
    {
        const uint32_t kind = cc->kinds[i];
        const bool qualifier = kind == TAPE_KW_RESTRICT;
        const bool ends = i + 1u == cc->pos || cc->kinds[i + 1u] == TAPE_RPAREN;
        qualified |= qualifier & ends;
        any |= qualifier;
        star |= kind == TAPE_STAR;
    }
    qualified |= any & !star;
    const TapeType* const entry = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    bool compatible = false;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const TapeType* const other = cc->types + (earlier[i] >> BUSTER_TAPE_TYPE_SHIFT);
        const bool records = cls == TAPE_CLASS_RECORD && tape_cc_class(cc, earlier[i]) == TAPE_CLASS_RECORD && entry->tag != 0 && entry->tag == other->tag && entry->kind == other->kind;
        compatible |= records || tape_cc_types_compatible_c(cc, earlier[i], type);
    }
    const bool incomplete = cls == TAPE_CLASS_RECORD && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_COMPLETE) == 0;
    if (qualified | (cls == TAPE_CLASS_ARRAY) | (cls == TAPE_CLASS_FUNCTION) | incomplete | compatible)
    {
        tape_cc_bail(cc, "a _Generic association's type no value has, or one clang refuses (-Wunreachable-code-generic-assoc)");
    }
}

// A _Generic inside a type's constant, at its keyword: the controlling expression folded (its type tracked,
// tape_const_common_type), each association's type name read by the folder's simple one and compared as the
// engine compares them, the chosen arm folded. The tokens are held from the _Generic's first, as
// tape_cc_generic_select holds them, so the chosen arm can be read again where it stands. An enumerator's
// controlling type leaves (above).
static bool tape_cc_const_generic(TapeCC* cc, TapeConst* result)
{
    uint32_t start = 0;
    uint32_t outer = 0;
    BUSTER_TAPE_HOLD_BEGIN(cc, start, outer);
    cc->pos += 1;
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after _Generic");
    TapeConst control = { 0 };
    // (A lone floating constant's type needs no value: `1.0`, or `(1.0)` parenthesized, which the folder
    // leaves as a floating constant in an integer constant.)
    const uint32_t float_at = tape_cc_peek(cc, 0) == TAPE_NUMBER ? cc->pos
                              : tape_cc_peek(cc, 0) == TAPE_LPAREN && tape_cc_peek(cc, 1) == TAPE_NUMBER && tape_cc_peek(cc, 2) == TAPE_RPAREN ? cc->pos + 1u
                                                                                                                                       : UINT32_MAX;
    const TapeNumber* const floating = float_at != UINT32_MAX ? cc->tape->numbers + cc->data[float_at] : NULL;
    const bool lone_float = floating != NULL && floating->type > TAPE_NUMBER_ULLONG && floating->type <= TAPE_NUMBER_LDOUBLE;
    bool ok = true;
    if (lone_float)
    {
        control.type = floating->type == TAPE_NUMBER_FLOAT ? BUSTER_TAPE_T_FLOAT : floating->type == TAPE_NUMBER_DOUBLE ? BUSTER_TAPE_T_DOUBLE : BUSTER_TAPE_T_LDOUBLE;
        cc->pos = float_at + 1u + (uint32_t)(float_at != cc->pos);
    }
    else
    {
        ok = tape_cc_const_fold(cc, &control);
    }
    const bool enum_control = control.type != 0 && tape_cc_unqualified(control.type) >= BUSTER_TAPE_ENUM_HANDLE;
    if (ok && (control.type == 0 || enum_control))
    {
        tape_cc_const_unread(cc, "a _Generic in a type's constant whose controlling type the folder doesn't track");
        ok = false;
    }
    if (ok)
    {
        ok = tape_cc_accept(cc, TAPE_COMMA);
        if (!ok)
        {
            tape_cc_bail(cc, "expected , after a _Generic's controlling expression");
        }
    }
    uint32_t chosen = UINT32_MAX;
    uint32_t fallback = UINT32_MAX;
    uint32_t arm_starts[BUSTER_TAPE_CONST_GENERIC_TYPES + 1u];
    uint32_t types[BUSTER_TAPE_CONST_GENERIC_TYPES];
    uint32_t type_count = 0;
    uint32_t generic_end = 0;
    uint32_t index = 0;
    bool more = ok;
    while (more && cc->bail == NULL)
    {
        if (tape_cc_peek(cc, 0) == TAPE_KW_DEFAULT)
        {
            if (fallback != UINT32_MAX)
            {
                tape_cc_bail(cc, "a _Generic with two defaults");
            }
            fallback = index;
            cc->pos += 1;
        }
        else if (type_count == BUSTER_TAPE_CONST_GENERIC_TYPES)
        {
            tape_cc_bail(cc, "a _Generic of more associations than the path compares");
        }
        else
        {
            const uint32_t from = cc->pos - cc->hold;
            const uint32_t type = tape_cc_simple_type_name(cc);
            if (cc->bail != NULL)
            {
                more = false;
            }
            else
            {
                tape_cc_const_generic_association(cc, type, from, types, type_count);
                types[type_count] = type;
                type_count += 1;
                if (chosen == UINT32_MAX && tape_cc_types_compatible_c(cc, type, control.type))
                {
                    chosen = index;
                }
            }
        }
        if (cc->bail == NULL)
        {
            tape_cc_expect(cc, TAPE_COLON, "expected : in a _Generic association");
            arm_starts[index] = cc->pos - cc->hold;
            if (!tape_cc_const_skip_arm(cc))
            {
                more = false;
            }
            const bool last = tape_cc_peek(cc, 0) == TAPE_RPAREN;
            if (last)
            {
                cc->pos += 1;
                generic_end = cc->pos - cc->hold;
                more = false;
            }
            else if (tape_cc_peek(cc, 0) == TAPE_COMMA)
            {
                cc->pos += 1;
            }
            else
            {
                more = false;
            }
            index += 1;
        }
        else
        {
            more = false;
        }
    }
    const uint32_t pick = chosen != UINT32_MAX ? chosen : fallback;
    if (cc->bail == NULL && pick == UINT32_MAX)
    {
        tape_cc_bail(cc, "a _Generic that no association answers");
    }
    if (cc->bail == NULL)
    {
        cc->pos = cc->hold + arm_starts[pick];
        ok = tape_cc_const_fold(cc, result);
        if (ok)
        {
            result->made = 0;
            result->truth = 0;
        }
        cc->pos = cc->hold + generic_end;
    }
    else
    {
        ok = false;
    }
    // (HOLD_END puts the current token back at `start`: the _Generic's end, past its `)`, where the folder
    // that called this resumes.)
    start = generic_end;
    BUSTER_TAPE_HOLD_END(cc, start, outer);
    return ok && cc->bail == NULL;
}

// A __builtin_choose_expr inside a type's constant, at its keyword: its condition folded, the arm it chooses
// folded, the other passed over as a _Generic's is. The engine doesn't read choose_expr (#4243's row); the
// folder reads it here where a specifier's constant needs it.
static bool tape_cc_const_choose(TapeCC* cc, TapeConst* result)
{
    cc->pos += 1;
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after __builtin_choose_expr");
    TapeConst condition;
    bool ok = tape_cc_const_fold(cc, &condition);
    if (ok && !tape_cc_accept(cc, TAPE_COMMA))
    {
        tape_cc_bail(cc, "expected , in a __builtin_choose_expr");
        ok = false;
    }
    uint32_t arm = 0;
    while (ok && arm < 2u && cc->bail == NULL)
    {
        const bool chosen = (condition.value != 0) == (arm == 0u);
        if (chosen)
        {
            ok = tape_cc_const_fold(cc, result);
            if (ok)
            {
                result->made = 0;
                result->truth = 0;
            }
        }
        else
        {
            ok = tape_cc_const_skip_arm(cc);
        }
        arm += 1;
        if (ok && arm < 2u)
        {
            ok = tape_cc_accept(cc, TAPE_COMMA);
            if (!ok)
            {
                tape_cc_bail(cc, "expected , in a __builtin_choose_expr");
            }
        }
    }
    if (ok)
    {
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a __builtin_choose_expr");
        ok = cc->bail == NULL;
    }
    return ok;
}

static bool tape_cc_const_fold(TapeCC* cc, TapeConst* result)
{
    // (A _Generic's arm, a type name's array size inside sizeof's: the folder reads those by itself again,
    // so its nesting is bounded here as its stacks are.)
    if (__builtin_expect(cc->const_depth >= 24u, 0))
    {
        tape_cc_bail(cc, "a constant expression too deep for the path");
        *result = (TapeConst){ 0 };
        return false;
    }
    cc->const_depth += 1;
    TapeConst values[BUSTER_TAPE_CONST_STACK];
    TapeConstOp ops[BUSTER_TAPE_CONST_STACK];
    uint32_t vcount = 0;
    uint32_t ocount = 0;
    bool operand = true;
    bool running = true;
    bool ok = true;
    while (running && ok)
    {
        if (vcount + 2u >= BUSTER_TAPE_CONST_STACK || ocount + 2u >= BUSTER_TAPE_CONST_STACK)
        {
            tape_cc_bail(cc, "a constant expression too deep for the path");
            ok = false;
        }
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (!ok)
        {
        }
        else if (operand)
        {
            switch (kind)
            {
                case TAPE_INT:
                case TAPE_INT_PATTERN:
                case TAPE_CHAR:
                    // The top bit marks a -fshort-wchar L'x' (c_tape_front.c); the value is under it either way.
                    values[vcount++] = (TapeConst){ .value = (int64_t)(cc->data[cc->pos] & 0x7fffffffu), .type = BUSTER_TAPE_T_INT };
                    cc->pos += 1;
                    operand = false;
                    break;
                case TAPE_NUMBER:
                {
                    const TapeNumber* const number = cc->tape->numbers + cc->data[cc->pos];
                    if (number->type > TAPE_NUMBER_ULLONG)
                    {
                        tape_cc_const_unread(cc, "a floating constant inside a type's constant");
                        ok = false;
                    }
                    else
                    {
                        static const uint32_t number_types[] = { BUSTER_TAPE_T_INT, BUSTER_TAPE_T_UINT, BUSTER_TAPE_T_LONG, BUSTER_TAPE_T_ULONG, BUSTER_TAPE_T_LLONG, BUSTER_TAPE_T_ULLONG };
                        values[vcount++] = tape_const_normalize((TapeConst){ .value = (int64_t)number->bits, .is_unsigned = (uint8_t)(number->type & 1u), .is_wide = (uint8_t)(number->type >= TAPE_NUMBER_LONG),
                                                                                .type = number_types[number->type - TAPE_NUMBER_INT] });
                        cc->pos += 1;
                        operand = false;
                    }
                    break;
                }
                case TAPE_IDENT:
                {
                    const TapeValue* const binding = cc->bindings + cc->data[cc->pos];
                    if (binding->kind != TAPE_VALUE_IMM)
                    {
                        tape_cc_const_unread(cc, "a name that isn't a constant inside a type's constant");
                        ok = false;
                    }
                    else
                    {
                        const uint32_t cls = tape_cc_class(cc, binding->type);
#if BUSTER_TAPE_DWARF
                        tape_dwarf_enumerator_used(cc, cc->data[cc->pos]);
#endif
                        values[vcount++] = (TapeConst){ .value = binding->imm, .is_unsigned = (uint8_t)!tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED), .is_wide = (uint8_t)tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE),
                                                        .type = binding->type };
                        cc->pos += 1;
                        operand = false;
                    }
                    break;
                }
                case TAPE_LPAREN:
                    cc->pos += 1;
                    if (tape_cc_starts_type_at(cc, 0))
                    {
                        const uint32_t type = tape_cc_simple_type_name(cc);
                        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a cast's type");
                        const uint32_t cls = tape_cc_class(cc, type);
                        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
                        {
                            // (A pointer's too: no integer constant expression holds one, #4714.)
                            tape_cc_const_unread(cc, "a cast to a type that isn't an integer's inside a type's constant");
                            ok = false;
                        }
                        ops[ocount++] = (TapeConstOp){ .token = TAPE_LPAREN, .prec = BUSTER_TAPE_PREC_UNARY, .unary = 1, .cast_unsigned = (uint8_t)!tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED),
                                                       .cast_size = (uint8_t)(cls == TAPE_CLASS_BOOL ? 9u : tape_class_sizes[cls]), .cast_type = type };
                    }
                    else
                    {
                        ops[ocount++] = (TapeConstOp){ .token = TAPE_LPAREN };
                    }
                    break;
                case TAPE_PLUS:
                case TAPE_MINUS:
                case TAPE_TILDE:
                case TAPE_BANG:
                    ops[ocount++] = (TapeConstOp){ .token = (uint8_t)kind, .prec = BUSTER_TAPE_PREC_UNARY, .unary = 1 };
                    cc->pos += 1;
                    break;
                case TAPE_KW_EXTENSION:
                    cc->pos += 1;
                    break;
                case TAPE_KW_SIZEOF:
                case TAPE_KW_ALIGNOF:
                {
                    cc->pos += 1;
                    uint32_t type;
                    if (tape_cc_peek(cc, 0) == TAPE_LPAREN && tape_cc_peek(cc, 1) != TAPE_KW_EXTENSION && tape_cc_starts_type_at(cc, 1))
                    {
                        cc->pos += 1;
                        type = tape_cc_simple_type_name(cc);
                        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after sizeof's type");
                    }
                    else
                    {
                        type = tape_cc_simple_object_type(cc);
                    }
                    const uint32_t cls = tape_cc_class(cc, type);
                    // (A function's size is 1 and its alignment 4, void's 1 and 1, as the engine gives them,
                    // TAPE_OP_SIZEOF in c_tape_expr.c.)
                    if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_BITFIELD || (cls != TAPE_CLASS_FUNCTION && cls != TAPE_CLASS_VOID && !tape_cc_type_complete(cc, type)))
                    {
                        tape_cc_const_unread(cc, "sizeof of a type that has no size here");
                        ok = false;
                    }
                    const int64_t sized = cls == TAPE_CLASS_FUNCTION && kind == TAPE_KW_ALIGNOF ? 4 : cls == TAPE_CLASS_FUNCTION || cls == TAPE_CLASS_VOID ? 1
                                                                                                       : kind == TAPE_KW_SIZEOF        ? (int64_t)tape_cc_size(cc, type)
                                                                                                                                         : (int64_t)tape_cc_align(cc, type);
                    values[vcount++] = (TapeConst){ .value = sized, .is_unsigned = 1, .is_wide = 1, .type = BUSTER_TAPE_T_ULONG };
                    operand = false;
                    break;
                }
                case TAPE_KW_OFFSETOF:
                {
                    cc->pos += 1;
                    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after offsetof");
                    const uint32_t type = tape_cc_simple_type_name(cc);
                    values[vcount++] = (TapeConst){ .value = tape_cc_offsetof(cc, type, NULL, NULL), .is_unsigned = 1, .is_wide = 1, .type = BUSTER_TAPE_T_ULONG };
                    operand = false;
                    break;
                }
                case TAPE_KW_GENERIC:
                    values[vcount++] = (TapeConst){ 0 };
                    ok = tape_cc_const_generic(cc, values + vcount - 1u);
                    operand = false;
                    break;
                case TAPE_KW_CHOOSE_EXPR:
                    values[vcount++] = (TapeConst){ 0 };
                    ok = tape_cc_const_choose(cc, values + vcount - 1u);
                    operand = false;
                    break;
                case TAPE_KW_TYPES_COMPATIBLE:
                {
                    cc->pos += 1;
                    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after __builtin_types_compatible_p");
                    const uint32_t left = tape_cc_simple_type_name(cc);
                    tape_cc_expect(cc, TAPE_COMMA, "expected , in __builtin_types_compatible_p");
                    const uint32_t right = tape_cc_simple_type_name(cc);
                    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after __builtin_types_compatible_p");
                    ok = cc->bail == NULL;
                    values[vcount++] = (TapeConst){ .value = ok && tape_cc_types_compatible_c(cc, left, right), .type = BUSTER_TAPE_T_INT };
                    operand = false;
                    break;
                }
                default:
                    tape_cc_const_unread(cc, "an operand the path doesn't read inside a type's constant");
                    ok = false;
                    break;
            }
        }
        else
        {
            // An operator, or the expression's end. First what binds tighter than it is applied: for a binary
            // operator, the operators of its precedence or more; for `?`, the binary ones (a conditional is right
            // associative); for `:`, everything down to its `?`; for the end, everything.
            const uint32_t prec = kind < TAPE_KIND_COUNT ? tape_binary_precs[kind] : 0u;
            const uint32_t limit = kind == TAPE_QUESTION ? 4u : (kind == TAPE_COLON ? 3u : prec);
            bool reducing = true;
            while (reducing && ocount != 0)
            {
                const TapeConstOp top = ops[ocount - 1u];
                const bool stop = (top.token == TAPE_LPAREN && top.unary == 0) || top.token == TAPE_QUESTION;
                if (stop || !(top.unary != 0 || top.prec >= limit))
                {
                    reducing = false;
                }
                else
                {
                    ocount -= 1;
                    if (top.unary != 0)
                    {
                        TapeConst v = values[vcount - 1u];
                        if (top.token == TAPE_LPAREN)
                        {
                            const uint64_t bits = (uint64_t)v.value;
                            switch (top.cast_size)
                            {
                                case 1: v.value = top.cast_unsigned ? (int64_t)(uint8_t)bits : (int64_t)(int8_t)bits; break;
                                case 2: v.value = top.cast_unsigned ? (int64_t)(uint16_t)bits : (int64_t)(int16_t)bits; break;
                                case 4: v.value = top.cast_unsigned ? (int64_t)(uint32_t)bits : (int64_t)(int32_t)bits; break;
                                case 9: v.value = bits != 0; break;
                                default: break;
                            }
                            v.is_wide = top.cast_size == 8u;
                            v.is_unsigned = (uint8_t)(top.cast_size >= 4u && top.cast_size != 9u && top.cast_unsigned);
                            v.type = top.cast_type;
                        }
                        else if (top.token == TAPE_MINUS)
                        {
                            // -INT_MIN or -LLONG_MIN overflows (-Winteger-overflow, #4333).
                            v.questioned |= (uint8_t)(v.is_unsigned == 0 && v.value == (v.is_wide != 0 ? INT64_MIN : INT32_MIN));
                            v.value = (int64_t)(0u - (uint64_t)v.value);
                        }
                        else if (top.token == TAPE_TILDE)
                        {
                            v.value = ~v.value;
                        }
                        else if (top.token == TAPE_BANG)
                        {
                            v = (TapeConst){ .value = v.value == 0, .questioned = v.questioned, .type = BUSTER_TAPE_T_INT };
                        }
                        if (top.token == TAPE_MINUS || top.token == TAPE_TILDE || top.token == TAPE_PLUS)
                        {
                            // (Unary +, - and ~: the promoted operand's type.)
                            v.type = tape_const_promoted(cc, v.type);
                        }
                        v.made = (uint8_t)(top.token == TAPE_BANG ? TAPE_BANG : 0u);
                        v.truth = (uint8_t)(top.token == TAPE_BANG || (top.token == TAPE_LPAREN && top.cast_size == 9u) ? BUSTER_TAPE_CONST_TRUTH : 0u);
                        values[vcount - 1u] = tape_const_normalize(v);
                    }
                    else if (top.token == TAPE_COLON)
                    {
                        // values: the condition, the arm it chooses when true, the other. The chosen arm takes the
                        // type both arms make, the other unevaluated (#4206: `(1 ? -1 : 0u) < 0` is 0).
                        const TapeConst x = values[vcount - 2u];
                        const TapeConst y = values[vcount - 1u];
                        TapeConst chosen = values[vcount - 3u].value != 0 ? x : y;
                        chosen.type = tape_const_common_type(cc, x.type, y.type);
                        chosen.is_wide = (uint8_t)(x.is_wide | y.is_wide);
                        chosen.is_unsigned = (uint8_t)((x.is_unsigned && (x.is_wide || !y.is_wide)) || (y.is_unsigned && (y.is_wide || !x.is_wide)));
                        chosen = tape_const_normalize(chosen);
                        chosen.questioned |= values[vcount - 3u].questioned;
                        chosen.made = 0;
                        chosen.truth = 0;
                        vcount -= 2;
                        values[vcount - 1u] = chosen;
                    }
                    else
                    {
                        // What is said always leaves at once; the rest where the expression's value evaluates it.
                        const uint32_t questioned = BUSTER_TAPE_QUESTIONABLE(top.token) ? tape_const_questioned(top.token, values[vcount - 2u], values[vcount - 1u]) : BUSTER_TAPE_QUESTION_NONE;
                        if (__builtin_expect(questioned == BUSTER_TAPE_QUESTION_ALWAYS, 0))
                        {
                            tape_cc_bail(cc, "a constant operation the full pipeline questions (a shift, a division by zero, an overflow)");
                        }
                        // A logical operator's right operand other than 0 or 1, the operator not a macro's (#3820): as
                        // tape_cc_logical_constant_check, -Wconstant-logical-operand's.
                        if (__builtin_expect((top.token == TAPE_AMPAMP || top.token == TAPE_PIPEPIPE) && top.cast_unsigned == 0 && (uint64_t)values[vcount - 1u].value > 1u, 0))
                        {
                            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_CONSTANT_LOGICAL_OPERAND, "a logical operator's constant operand other than 0 or 1 (-Wconstant-logical-operand)");
                        }
                        if (__builtin_expect(tape_const_precedence(top.token, values[vcount - 2u].made, values[vcount - 1u].made), 0))
                        {
                            tape_cc_bail(cc, "a constant's operator precedence clang questions (-Wparentheses and its kin)");
                        }
                        // A comparison's or a logical operator's value is a truth; one of the operators a condition
                        // can't be unquestioned, over a right operand that is, makes one clang questions at a `?`.
                        const uint32_t at = top.token - TAPE_STAR;
                        const bool logical = top.token >= TAPE_LT && top.token <= TAPE_PIPEPIPE;
                        const bool conditional = at < 16u && ((BUSTER_TAPE_CONDITIONAL_PRECEDENCE >> at) & 1u) != 0 &&
                                                 (values[vcount - 1u].truth & BUSTER_TAPE_CONST_TRUTH) != 0;
                        const uint32_t result_type = top.token >= TAPE_LT && top.token <= TAPE_PIPEPIPE ? BUSTER_TAPE_T_INT
                                                     : top.token == TAPE_SHL || top.token == TAPE_SHR
                                                         ? tape_const_promoted(cc, values[vcount - 2u].type)
                                                         : tape_const_common_type(cc, values[vcount - 2u].type, values[vcount - 1u].type);
                        values[vcount - 2u] = tape_const_binary(top.token, values[vcount - 2u], values[vcount - 1u]);
                        values[vcount - 2u].type = result_type;
                        values[vcount - 2u].questioned |= (uint8_t)(questioned != BUSTER_TAPE_QUESTION_NONE);
                        values[vcount - 2u].made = (uint8_t)top.token;
                        values[vcount - 2u].truth = (uint8_t)((logical ? BUSTER_TAPE_CONST_TRUTH : 0u) | (conditional ? BUSTER_TAPE_CONST_QUESTIONED_CONDITION : 0u));
                        vcount -= 1;
                    }
                }
            }
            if (kind == TAPE_RPAREN && ocount != 0 && ops[ocount - 1u].token == TAPE_LPAREN && ops[ocount - 1u].unary == 0)
            {
                ocount -= 1;
                cc->pos += 1;
                if (vcount != 0)
                {
                    values[vcount - 1u].made = 0;
                    values[vcount - 1u].truth &= BUSTER_TAPE_CONST_TRUTH;
                }
            }
            else if (kind == TAPE_QUESTION)
            {
                // A condition clang questions (#4422, tape_cc_conditional_precedence).
                if (__builtin_expect(vcount != 0 && (values[vcount - 1u].truth & BUSTER_TAPE_CONST_QUESTIONED_CONDITION) != 0, 0))
                {
                    tape_cc_bail_warning(cc, "a constant conditional's condition whose operator's precedence clang questions (-Wparentheses, -Wbitwise-conditional-parentheses)");
                }
                ops[ocount++] = (TapeConstOp){ .token = TAPE_QUESTION, .prec = 3 };
                cc->pos += 1;
                operand = true;
            }
            else if (kind == TAPE_COLON && ocount != 0 && ops[ocount - 1u].token == TAPE_QUESTION)
            {
                ops[ocount - 1u] = (TapeConstOp){ .token = TAPE_COLON, .prec = 3 };
                cc->pos += 1;
                operand = true;
            }
            else if (prec >= 4u)
            {
                // (A logical operator a macro's body wrote says so in its data: c_tape_front.c's body reader.)
                ops[ocount++] = (TapeConstOp){ .token = (uint8_t)kind, .prec = (uint8_t)prec, .cast_unsigned = (uint8_t)(cc->data[cc->pos] != 0) };
                cc->pos += 1;
                operand = true;
            }
            else
            {
                running = false;
                if (ocount != 0)
                {
                    tape_cc_bail(cc, "a constant expression that ends inside parentheses or a conditional");
                    ok = false;
                }
            }
        }
    }
    ok = ok && vcount == 1u && cc->bail == NULL;
    if (ok && values[0].questioned != 0)
    {
        tape_cc_bail(cc, "a constant operation the full pipeline questions (a shift, a division by zero, an overflow)");
        ok = false;
    }
    *result = ok ? values[0] : (TapeConst){ 0 };
    // (tape_const_binary's result leaves it unset: the folder's constant never waits.)
    result->variable = 0;
    cc->const_depth -= 1;
    return ok;
}

static __attribute__((noinline, cold)) bool tape_cc_const_defer(TapeCC* cc, uint32_t start, uint32_t outer, uint32_t held, TapeConst* result);

static __attribute__((noinline, cold)) bool tape_cc_vla_parameter(TapeCC* cc, uint32_t start, TapeConst* result);
static inline bool tape_cc_is_variable(const TapeCC* cc, uint32_t type);
static __attribute__((noinline, cold)) void tape_cc_vla_sizeof(TapeCC* cc, TapeValue* v, uint32_t type);
static __attribute__((noinline, cold)) void tape_cc_vla_index(TapeCC* cc, TapeValue* a, TapeValue* i, uint32_t ci, uint32_t element);
static __attribute__((noinline, cold)) void tape_cc_vla_pointer_add(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t cb, uint32_t element);
static __attribute__((noinline, cold)) bool tape_cc_vla_diff_pointee(const TapeCC* cc, uint32_t pointer);
static __attribute__((noinline, cold)) void tape_cc_vla_pointer_diff(TapeCC* cc, TapeValue* a, TapeValue* b);
static __attribute__((noinline, cold)) bool tape_cc_vla_sizeof_indirect(const TapeCC* cc, const TapeOp* op, const TapeValue* v);

// An array of `element` whose size isn't in its type (c_tape_constants.c): not complete, marked variable.
static __attribute__((noinline, cold)) uint32_t tape_cc_variable_array_of(TapeCC* cc, uint32_t element)
{
    return tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_ARRAY, .abi = BUSTER_TAPE_ABI_MEMORY, .marks = BUSTER_TAPE_MARK_VARIABLE, .align = tape_cc_align(cc, element), .inner = element },
                            TAPE_CLASS_ARRAY);
}

// An integer constant expression inside a type, at the current token: folded here. Where the folder meets what it
// doesn't read in a declaration's own outermost array size (TapeCC.array_suffix), the size waits, its tokens held from
// its first, for the declaration to read it by the expression's engine (c_tape_constants.c): `variable` says so.
static __attribute__((noinline)) bool tape_cc_const_suffix(TapeCC* cc, TapeConst* result)
{
    const uint32_t hold = cc->hold;
    const uint32_t held = hold < cc->pos ? hold : cc->pos;
    const uint32_t start = cc->pos - held;
    cc->hold = held;
    const bool bailing = cc->bail != NULL;
    bool read = tape_cc_const_fold(cc, result);
    bool waits = false;
    if (__builtin_expect(!read && !bailing && cc->bail == cc->const_unread, 0))
    {
        read = tape_cc_const_defer(cc, start, hold, held, result);
        waits = read && result->variable == 1u;
    }
    const uint32_t moved = held - cc->hold;
    cc->hold = waits ? cc->hold : (hold == UINT32_MAX ? UINT32_MAX : hold - moved);
    return read;
}

static inline bool tape_cc_const_int(TapeCC* cc, TapeConst* result)
{
    // (Only a declaration's own outermost size may wait: every other constant is the folder's alone.)
    return __builtin_expect(cc->array_suffix == 0, 1) ? tape_cc_const_fold(cc, result) : tape_cc_const_suffix(cc, result);
}

static int64_t tape_cc_const_int_value(TapeCC* cc)
{
    TapeConst c;
    (void)tape_cc_const_int(cc, &c);
    return c.value;
}

// ---------------------------------------------------------------------------------------------------------------------
// Declarators.

#define BUSTER_TAPE_DECLARATOR_FRAMES 12u
#define BUSTER_TAPE_DECLARATOR_LEVELS 6u
#define BUSTER_TAPE_DECLARATOR_SUFFIXES 64u
#define BUSTER_TAPE_DECLARATOR_PARAMS 256u

#define BUSTER_TAPE_SUFFIX_VARIABLE 0x80u // an array whose size waits for the declaration (c_tape_constants.c)

typedef struct TapeSuffix TapeSuffix;
struct TapeSuffix
{
    uint8_t is_function;
    uint8_t flags;             // a function's BUSTER_TAPE_TYPE_VARIADIC and BUSTER_TAPE_TYPE_OLD_STYLE; an array's _FLEXIBLE
    uint32_t count;            // an array's elements; a function's parameters
    uint32_t first;            // a function's first parameter type (TapeCC.params)
};

typedef struct TapeDeclaratorFrame TapeDeclaratorFrame;
struct TapeDeclaratorFrame
{
    uint32_t base;             // the type the declarator starts from
    uint32_t name;
    uint32_t level;            // the parenthesis level being read
    uint32_t level_count;
    uint8_t stars[BUSTER_TAPE_DECLARATOR_LEVELS];
    uint8_t star_const[BUSTER_TAPE_DECLARATOR_LEVELS]; // a level's last star has const after it
    uint8_t suffix_starts[BUSTER_TAPE_DECLARATOR_LEVELS];
    uint8_t suffix_counts[BUSTER_TAPE_DECLARATOR_LEVELS];
    uint8_t bracket_const;     // const in an array's brackets: a parameter's, whose pointer it makes const itself
    uint32_t suffix_base;      // this frame's first suffix on the suffix stack
    uint32_t param_base;       // an open parameter list's first staged parameter
    uint8_t named;             // the name has been read (or its place passed)
    uint8_t in_params;         // a parameter list of this frame is open
    uint8_t names_wanted;      // the open list is the function's own: its parameters' names are the definition's
    uint8_t variadic;
    uint8_t separator;         // in an open list: 1 after a parameter, 2 after its `...`: a `,` or `)` must come (#4707)
    TapeAttributes attributes;
    uint32_t qualifiers[BUSTER_TAPE_DECLARATOR_LEVELS]; // a level's stars' qualifiers, three bits a star
#if BUSTER_TAPE_DWARF
    uint32_t dbase;            // the base as spelled (c_tape_dwarf.c's dtype)
    uint64_t place;            // the name's
#endif
};

typedef struct TapeDeclarator TapeDeclarator;
struct TapeDeclarator
{
    uint32_t type;
    uint32_t name;             // 0 for an abstract declarator
    bool function_params;      // the declarator's own function suffix was read: cc->param_names has its names, and no
                               // declarator ended in attributes after it (attributes_after)
    uint8_t own_const;         // the declared object is a pointer const itself, `int *const p` (#3820)
    uint8_t attributes_after;  // 1 where a declarator ended in attributes after the own suffix: a definition's are
                               // -Wgcc-compat's (tape_cc_definition_refused, #4252)
    uint8_t label;             // a declaration's declarator, set before it is read: its end may take an asm label
    TapeAttributes attributes;
#if BUSTER_TAPE_DWARF
    uint32_t dtype;            // the type as spelled
    uint64_t place;            // the name's place, or 0
#endif
};

// A static assertion after its expression, whose value `holds` or not: one that fails is clang's error; its message is
// an unevaluated string.
static void tape_cc_static_assertion_end(TapeCC* cc, bool holds)
{
    if (!holds)
    {
        tape_cc_bail(cc, "a static assertion that fails");
    }
    const bool comma = tape_cc_accept(cc, TAPE_COMMA);
    if (!comma && !cc->request->c23)
    {
        // No message before C23: clang's -Wc23-extensions, which the full pipeline says (#4744).
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_C23_EXTENSIONS, "a _Static_assert with no message before C23 (-Wc23-extensions)");
    }
    if (comma)
    {
        // (A comma needs its message after it, `_Static_assert(1,)`: clang's error, #4709.)
        if (tape_cc_peek(cc, 0) != TAPE_STRING)
        {
            tape_cc_bail(cc, "a static assertion's comma without a message");
        }
        while (tape_cc_peek(cc, 0) == TAPE_STRING)
        {
            tape_cc_unevaluated_string(cc);
            cc->pos += 1;
        }
    }
    else if (!cc->request->c23)
    {
        // No message before C23 (#4744): clang's -Wc23-extensions, which the full pipeline gives.
        tape_cc_bail_warning(cc, "a _Static_assert with no message before C23 (-Wc23-extensions)");
    }
    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after _Static_assert");
    tape_cc_expect(cc, TAPE_SEMI, "expected ; after _Static_assert");
}

// `_Static_assert ( constant-expression [, string-literal...] ) ;` at the current token, at file scope or in a block.
static __attribute__((noinline)) void tape_cc_static_assertion(TapeCC* cc)
{
    cc->pos += 1;
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after _Static_assert");
    tape_cc_static_assertion_end(cc, tape_cc_constant_int(cc) != 0);
}

// One among a record's members (C11's member declaration, #3820), whose expression is read as a type's own constants
// are (tape_cc_const_int): a record's definition never reaches the expression's engine, whose statement expressions
// read declarations (no cycle of calls, as this file's top says). One that reads past it fails here (wider).
static __attribute__((noinline)) void tape_cc_member_assertion(TapeCC* cc)
{
    cc->pos += 1;
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after _Static_assert");
    TapeConst value;
    const bool read = tape_cc_const_int(cc, &value);
    tape_cc_static_assertion_end(cc, read && value.value != 0);
}

// Add pointers and their qualifiers from the base outwards.
static inline uint32_t tape_cc_starred_type(TapeCC* cc, uint32_t type, uint32_t stars, uint32_t qualifiers)
{
    uint32_t result = type;
    if (__builtin_expect(qualifiers == 0 && stars <= BUSTER_TAPE_TYPE_DEPTH - (type & BUSTER_TAPE_TYPE_DEPTH), 1))
    {
        result += stars;
    }
    else
    {
        for (uint32_t s = 0; s < stars && cc->bail == NULL; s += 1)
        {
            result = tape_cc_pointer_to(cc, result);
            result = tape_cc_qualify(cc, result, qualifiers);
            qualifiers >>= 3;
        }
    }
    return result;
}

#if BUSTER_TAPE_DWARF
// `dtype` under `stars` pointers, each with its qualifiers.
static inline uint32_t tape_cc_starred(TapeCC* cc, uint32_t dtype, uint32_t stars, uint32_t qualifiers)
{
    uint32_t result = dtype;
    for (uint32_t s = 0; s < stars; s += 1)
    {
        const uint32_t own = s < 10u ? (qualifiers >> (3u * s)) & 7u : 0u;
        result = tape_dwarf_pointer(cc, result);
        if (__builtin_expect(own != 0, 0))
        {
            result = tape_dwarf_qualified(cc, result, own);
        }
    }
    return result;
}

// A new array's or function's type: its element or result as spelled, where that says more than the handle.
static inline void tape_cc_derived(TapeCC* cc, uint32_t type, uint32_t inner_dtype)
{
    const uint32_t base = type >> BUSTER_TAPE_TYPE_SHIFT;
    if (base >= TAPE_BASIC_COUNT && inner_dtype != cc->types[base].inner)
    {
        cc->dwarf->inners[base] = inner_dtype;
    }
}
#endif

// Whether the token `ahead` after the current one is _Nullable, _Nonnull or _Null_unspecified, by its spelling: their
// kind (TAPE_KW_RESERVED, c_tape_base.c) is a hundred reserved words', so the kind alone says nothing (#4622).
static inline bool tape_cc_auto_nullability(TapeCC* cc, uint32_t ahead)
{
    bool matched = false;
    if (tape_cc_peek(cc, ahead) == TAPE_KW_RESERVED)
    {
        const uint32_t ident = cc->data[cc->pos + ahead];
        const char* const text = tape_ident_text(cc->tape->names, ident);
        const uint32_t length = tape_ident_length(cc->tape->names, ident);
        matched = (length == 9u && memcmp(text, "_Nullable", 9u) == 0) || (length == 8u && memcmp(text, "_Nonnull", 8u) == 0) ||
                  (length == 17u && memcmp(text, "_Null_unspecified", 17u) == 0);
    }
    return matched;
}

// Whether the token before the current one is __auto_type: a declarator read after its specifiers is then that
// __auto_type's, whose nullability qualifiers the declarator loops skip (#4622). Any other declarator's token before
// it is a specifier, a comma or a parenthesis, so the gate is shut there.
static inline bool tape_cc_after_auto_type(const TapeCC* cc)
{
    return cc->pos != 0u && cc->kinds[cc->pos - 1u] == TAPE_KW_AUTO_TYPE;
}

// The plain declarator, most of them: pointers, then a name or none, then a token that ends it. Taken where it is
// one; else nothing is taken.
static inline bool tape_cc_plain_declarator(TapeCC* cc, uint32_t base, uint32_t* type, uint32_t* name, uint8_t* own_const)
{
    uint32_t ahead = 0;
    uint32_t stars = 0;
    uint32_t own = 0;
    uint32_t kind = tape_cc_peek(cc, 0);
    uint32_t qualifiers = 0;
    const bool nullability = tape_cc_after_auto_type(cc);
    while (kind == TAPE_STAR || kind == TAPE_KW_CONST || kind == TAPE_KW_VOLATILE || kind == TAPE_KW_RESTRICT ||
           (nullability && tape_cc_auto_nullability(cc, ahead)))
    {
        if (kind == TAPE_STAR)
        {
            stars += 1;
        }
        else
        {
            const uint32_t qualifier = tape_cc_star_qualifier(kind, stars);
            if (__builtin_expect((qualifiers & qualifier) != 0, 0))
            {
                tape_cc_qualifier_again(cc);
            }
            qualifiers |= qualifier;
            if (kind == TAPE_KW_RESTRICT)
            {
                tape_cc_restrict_check(cc, base, stars);
            }
        }
        // (A const after the last star is the pointer's own, #3820.)
        own = (own & (uint32_t)(kind != TAPE_STAR)) | ((uint32_t)(kind == TAPE_KW_CONST) & (uint32_t)(stars != 0));
        ahead += 1;
        kind = tape_cc_peek(cc, ahead);
    }
    const bool named = kind == TAPE_IDENT;
    const uint32_t after = named ? tape_cc_peek(cc, ahead + 1u) : kind;
    const bool plain = stars <= BUSTER_TAPE_TYPE_DEPTH - (base & BUSTER_TAPE_TYPE_DEPTH) &&
                       (after == TAPE_SEMI || after == TAPE_COMMA || after == TAPE_RPAREN || after == TAPE_ASSIGN || after == TAPE_COLON);
    if (plain)
    {
        *name = named ? cc->data[cc->pos + ahead] : 0;
        *type = tape_cc_starred_type(cc, base, stars, qualifiers);
        *own_const = (uint8_t)own;
#if BUSTER_TAPE_DWARF
        // (The base as spelled is the caller's, left in the state; the result goes back the same way.)
        cc->dwarf->declarator_dtype = tape_cc_starred(cc, cc->dwarf->declarator_base, stars, qualifiers);
        cc->dwarf->declarator_place = named ? tape_dwarf_place(cc, cc->pos + ahead) : 0u;
#endif
        cc->pos += ahead + named;
    }
    return plain;
}

// A parameter's storage class: register alone (the function's own parameter's is marked for its binding,
// tape_cc_function, whose address can't be taken); another, _Thread_local or inline leaves the unit (#3820, #4343).
// False where it left.
static __attribute__((noinline, cold)) bool tape_cc_register_param(TapeCC* cc, const TapeSpec* spec, bool own, uint32_t index)
{
    // (_Alignas on a parameter is clang's error, #4332: the one test that finds a storage class finds it too.)
    const bool aligned = (spec->attributes.flags & BUSTER_TAPE_ATTR_ALIGNAS) != 0;
    const bool ok = (spec->storage == TAPE_STORAGE_NONE || spec->storage == TAPE_STORAGE_REGISTER) && (spec->flags & (BUSTER_TAPE_SPEC_THREAD | BUSTER_TAPE_SPEC_INLINE)) == 0 && !aligned;
    if (aligned)
    {
        tape_cc_bail(cc, "_Alignas on a function parameter");
    }
    else if (!ok)
    {
        tape_cc_bail(cc, "a parameter with a storage class other than register, _Thread_local or inline");
    }
    else if (own && index < 32u && spec->storage == TAPE_STORAGE_REGISTER)
    {
        cc->register_params |= UINT32_C(1) << index;
    }
    return ok;
}

// A long parameter list's names, a pair at a time: whether two are alike (0, an unnamed parameter's, aside).
static __attribute__((noinline, cold)) bool tape_cc_long_list_named_twice(const uint32_t* names, uint32_t count)
{
    bool twice = false;
    for (uint32_t i = 1; i < count && !twice; i += 1)
    {
        for (uint32_t j = 0; j < i && !twice; j += 1)
        {
            twice = names[i] != 0 && names[i] == names[j];
        }
    }
    return twice;
}

// A parameter list's end that its one test found worth a look (tape_cc_declarator, #3820): a comma before its `)`, a
// name two of the first 16 parameters have, or more than 16, whose names are compared a pair at a time.
static __attribute__((noinline, cold)) void tape_cc_param_list_check(TapeCC* cc, bool comma, bool twice, const uint32_t* names, uint32_t count)
{
    if (comma)
    {
        tape_cc_bail(cc, "a parameter list with a comma before its )");
    }
    else if (twice || tape_cc_long_list_named_twice(names, count))
    {
        tape_cc_bail(cc, "a parameter list that names two parameters alike (clang's redefinition)");
    }
}

// Complex declarators (functions, arrays, parenthesized pointers, attributes) kept out of line so plain
// variable/member/typedef declarators never pay for the 4 KB frames/suffixes/staged stack frame (#3743).
static __attribute__((noinline)) void tape_cc_declarator_complex(TapeCC* cc, uint32_t base, TapeDeclarator* out)
{
    TapeDeclaratorFrame frames[BUSTER_TAPE_DECLARATOR_FRAMES];
    TapeSuffix suffixes[BUSTER_TAPE_DECLARATOR_SUFFIXES];
    uint32_t staged_types[BUSTER_TAPE_DECLARATOR_PARAMS];
    uint32_t staged_names[BUSTER_TAPE_DECLARATOR_PARAMS];
    uint32_t suffix_count = 0;
    uint32_t staged = 0;
    uint32_t depth = 0;
    uint8_t own_const = 0;
#if BUSTER_TAPE_DWARF
    TapeDwarf* const dw = cc->dwarf;
    uint32_t staged_dtypes[BUSTER_TAPE_DECLARATOR_PARAMS];
    uint64_t staged_places[BUSTER_TAPE_DECLARATOR_PARAMS];
    const uint32_t spec_type = dw->spec_type;
    const uint32_t spec_dtype = dw->spec_dtype;
    const uint32_t dbase = dw->declarator_base;
#endif
    memset(&frames[0], 0, sizeof(frames[0]));
    frames[0].base = base;
    frames[0].level_count = 1;
    // What this read stages, put back where it leaves at a typeof in a parameter's type (tape_cc_typeof_wanted):
    // the declarator is read again once its type is known (c_tape_typeof.c, #4622). The parameters' marks
    // (cc->const_params and its kin) only gain bits, which the second read sets again.
    const uint32_t saved_params = cc->param_count;
    const uint32_t saved_lists = cc->param_lists;
    const uint32_t saved_pending = cc->const_pending;
    const uint32_t saved_pending_start = cc->const_pending_start;
    const uint32_t saved_pending_outer = cc->const_pending_outer;
    const uint32_t saved_pending_held = cc->const_pending_held;
    const uint32_t* const saved_vla_names = cc->vla_names;
    const uint32_t saved_vla_count = cc->vla_name_count;
#if BUSTER_TAPE_DWARF
    frames[0].dbase = dbase;
#endif
    const bool nullability = tape_cc_after_auto_type(cc);
    bool running = true;
    while (running && cc->bail == NULL)
    {
        TapeDeclaratorFrame* const f = frames + depth;
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (f->in_params)
        {
            // Between parameters of an open list: a parameter starts, or the list ends.
            if (kind == TAPE_RPAREN)
            {
                // (A comma before it, `f(int,)`, is clang's error (at the window's first token the `)` itself is
                // read, no comma); so is a name two parameters have (0, an unnamed one's, aside), which AVX-512 CD's
                // conflict detection finds comparing each of the first 16 names with those before it at once, #3820.
                // Neither has a branch but the one test that a longer list takes too.)
                const uint32_t count = staged - f->param_base;
                const uint32_t listed = count - (uint32_t)(count > 16u) * (count - 16u);
                const __m512i names = _mm512_maskz_loadu_epi32((__mmask16)((1u << listed) - 1u), staged_names + f->param_base);
                const __m512i conflicts = _mm512_maskz_conflict_epi32(_mm512_test_epi32_mask(names, names), names);
                const bool comma = cc->kinds[cc->pos - (uint32_t)(cc->pos != 0)] == TAPE_COMMA;
                const bool twice = _mm512_test_epi32_mask(conflicts, conflicts) != 0;
                if (__builtin_expect((uint32_t)comma | (uint32_t)twice | (uint32_t)(count > 16u), 0))
                {
                    tape_cc_param_list_check(cc, comma, twice, staged_names + f->param_base, count);
                }
                cc->pos += 1;
                uint32_t first = cc->param_count;
                if (cc->param_count + count > cc->param_capacity || suffix_count >= BUSTER_TAPE_DECLARATOR_SUFFIXES)
                {
                    tape_cc_bail(cc, "the parameter table is full");
                }
                else
                {
                    memcpy(cc->params + first, staged_types + f->param_base, (uint64_t)count * 4u);
                    cc->param_count += count;
#if BUSTER_TAPE_DWARF
                    {
                        // The parameters as spelled, where any says more than its handle.
                        uint32_t any = 0;
                        for (uint32_t i = 0; i < count; i += 1)
                        {
                            any |= staged_dtypes[f->param_base + i];
                        }
                        if (any != 0)
                        {
                            memcpy(dw->params + first, staged_dtypes + f->param_base, (uint64_t)count * 4u);
                        }
                    }
#endif
                    if (f->names_wanted && depth == 0)
                    {
                        memcpy(cc->param_names, staged_names + f->param_base, (uint64_t)count * 4u);
                        cc->param_name_count = count;
                        out->function_params = true;
#if BUSTER_TAPE_DWARF
                        memcpy(dw->param_places, staged_places + f->param_base, (uint64_t)(count < BUSTER_TAPE_DWARF_PARAM_PLACES ? count : BUSTER_TAPE_DWARF_PARAM_PLACES) * 8u);
#endif
                    }
                    suffixes[suffix_count] = (TapeSuffix){ .is_function = 1, .flags = (uint8_t)(f->variadic ? BUSTER_TAPE_TYPE_VARIADIC : 0), .count = count, .first = first };
                    suffix_count += 1;
                    f->suffix_counts[f->level] += 1;
                }
                staged = f->param_base;
                f->in_params = 0;
                f->variadic = 0;
                f->separator = 0;
                cc->param_lists -= 1;
            }
            else if (kind == TAPE_COMMA)
            {
                // (One after the list's `(` or after another comma, `f(, int)` or `f(int, , int)`, is clang's error. A
                // window that starts at it doesn't say.)
                if (__builtin_expect(cc->pos != 0 && (cc->kinds[cc->pos - 1u] == TAPE_COMMA || cc->kinds[cc->pos - 1u] == TAPE_LPAREN), 0))
                {
                    tape_cc_bail(cc, "a parameter list's comma without a parameter before it");
                }
                // (After the list's `...`, `f(int, ..., int)`: clang's "expected ')'", #4707.)
                if (__builtin_expect(f->separator == 2u, 0))
                {
                    tape_cc_bail(cc, "a parameter list's ... that isn't its last, or parameters without a comma between them");
                }
                f->separator = 0;
                cc->pos += 1;
            }
            else if (kind == TAPE_ELLIPSIS)
            {
                // (Without a named parameter before it, C23's `f(...)`: the full pipeline refuses it, #3820.)
                // (Nor without a comma before it, `f(int ...)`: clang's error. A window that starts at it doesn't
                // say.)
                if (staged == f->param_base || f->separator != 0 || (cc->pos != 0 && cc->kinds[cc->pos - 1u] != TAPE_COMMA))
                {
                    tape_cc_bail(cc, "a variadic parameter list without a named parameter, or without a comma before its ...");
                }
                cc->pos += 1;
                f->variadic = 1;
                f->separator = 2;
            }
            else
            {
                TapeSpec spec;
                const bool typed = tape_cc_specifiers_basic(cc, &spec);
#if BUSTER_TAPE_DWARF
                dw->declarator_base = typed ? spec.dtype : 0u;
#endif
                // A parameter's specifiers' attribute that clang takes on another kind of declaration alone, or a
                // deprecated parameter (#4344), asked of its specifiers' type (wider where its declarator makes it a
                // function's pointer or a character array).
                if (__builtin_expect(typed && (((spec.attributes.flags & (BUSTER_TAPE_ATTR_SUBJECT | BUSTER_TAPE_ATTR_PACKED)) | spec.attributes.alias) != 0 ||
                                                 tape_cc_rare(cc, &spec.attributes)->sentinel != 0),
                                     0))
                {
                    if (spec.attributes.alias != 0)
                    {
                        tape_cc_bail(cc, "an alias attribute on something that isn't a function or a global variable");
                    }
                    tape_cc_attribute_subject(cc, spec.attributes.flags, spec.type, TAPE_SUBJECT_PARAMETER, false,
                                              tape_cc_rare(cc, &spec.attributes)->sentinel != 0);
                }
                if (__builtin_expect(typed && spec.attributes.format != 0, 0))
                {
                    tape_cc_bail_warning(cc, "a format attribute on a parameter, whose calls the path doesn't check (-Wformat)");
                }
                if (!typed)
                {
                    tape_cc_bail(cc, "a parameter without a type (an identifier list or a syntax error)");
                }
                else if (__builtin_expect(f->separator != 0, 0))
                {
                    // A parameter right after another, `f(int a int b)`, or after the list's `...`: clang's "expected
                    // ')'" (#4707).
                    tape_cc_bail(cc, "a parameter list's ... that isn't its last, or parameters without a comma between them");
                }
                else if (__builtin_expect((uint32_t)spec.storage | (spec.flags & (BUSTER_TAPE_SPEC_THREAD | BUSTER_TAPE_SPEC_INLINE)) | (spec.attributes.flags & BUSTER_TAPE_ATTR_ALIGNAS), 0) &&
                         !tape_cc_register_param(cc, &spec, f->names_wanted != 0 && depth == 0, staged - f->param_base))
                {
                }
                else if (staged < BUSTER_TAPE_DECLARATOR_PARAMS && tape_cc_plain_declarator(cc, spec.type, &staged_types[staged], &staged_names[staged], &own_const))
                {
                    // (A definition's own parameter that is a pointer const itself is marked for its binding, #3820.)
                    const uint32_t own_index = staged - f->param_base;
                    // (Without a branch: every parameter passes here.)
                    own_const |= (uint8_t)((uint32_t)(spec.own_const != 0) & (uint32_t)(staged_types[staged] == spec.type));
                    cc->const_params |= ((uint32_t)own_const & (uint32_t)(f->names_wanted != 0) & (uint32_t)(depth == 0) & (uint32_t)(own_index < 32u)) << (own_index & 31u);
                    // A plain parameter (an array's or a function's type from a typedef still becomes a pointer).
                    const uint32_t cls = tape_cc_class(cc, staged_types[staged]);
#if BUSTER_TAPE_DWARF
                    uint32_t dtype = dw->declarator_dtype;
                    const uint32_t declared = staged_types[staged];
#endif
                    // (A void parameter beside others, or named, is clang's error: `(void)` alone was read before, #3820.)
                    if (__builtin_expect((BUSTER_TAPE_CLASS_BIT(cls) & (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_ARRAY) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_FUNCTION) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_VOID))) != 0, 0))
                    {
                        if (cls == TAPE_CLASS_ARRAY)
                        {
                            const uint32_t array = staged_types[staged];
                            const uint32_t element = tape_cc_qualify(cc, cc->types[array >> BUSTER_TAPE_TYPE_SHIFT].inner, tape_cc_own_qualifiers(array));
                            staged_types[staged] = tape_cc_pointer_to(cc, element);
                            const uint32_t index = staged - f->param_base;
                            cc->array_params |= f->names_wanted != 0 && depth == 0 && index < 32u ? UINT32_C(1) << index : 0u;
                        }
                        else if (cls == TAPE_CLASS_FUNCTION)
                        {
                            staged_types[staged] = tape_cc_pointer_to(cc, staged_types[staged]);
                        }
                        else
                        {
                            tape_cc_bail(cc, "a void parameter that isn't the list's only one");
                        }
                    }
#if BUSTER_TAPE_DWARF
                    dtype = staged_types[staged] != declared ? tape_dwarf_adjusted(cc, dtype, staged_types[staged]) : dtype;
                    staged_dtypes[staged] = dtype != staged_types[staged] ? dtype : 0u;
                    staged_places[staged] = dw->declarator_place;
#endif
                    staged += 1;
                    f->separator = 1;
                }
                else if (depth + 1u >= BUSTER_TAPE_DECLARATOR_FRAMES)
                {
                    tape_cc_bail(cc, "declarators nested too deep for the path");
                }
                else
                {
                    depth += 1;
                    memset(&frames[depth], 0, sizeof(frames[depth]));
                    frames[depth].base = spec.type;
                    frames[depth].level_count = 1;
                    frames[depth].suffix_base = suffix_count;
#if BUSTER_TAPE_DWARF
                    frames[depth].dbase = spec.dtype;
#endif
                }
            }
        }
        else if (!f->named)
        {
            // Before the name: pointers, qualifiers, a nested declarator's parenthesis, the name.
            if (kind == TAPE_STAR)
            {
                f->stars[f->level] += 1;
                f->star_const[f->level] = 0;
                cc->pos += 1;
            }
            else if (depth == 0 && nullability && tape_cc_auto_nullability(cc, 0))
            {
                // An __auto_type declarator's nullability qualifier (#4622), before its name: depth 0 is the
                // declarator's own frame; a parameter list's frame (depth past 0) takes none here.
                cc->pos += 1;
            }
            else if (kind == TAPE_KW_CONST || kind == TAPE_KW_VOLATILE || kind == TAPE_KW_RESTRICT)
            {
                const uint32_t qualifier = tape_cc_star_qualifier(kind, f->stars[f->level]);
                if (__builtin_expect((f->qualifiers[f->level] & qualifier) != 0, 0))
                {
                    tape_cc_qualifier_again(cc);
                }
                f->qualifiers[f->level] |= qualifier;
                f->star_const[f->level] |= (uint8_t)((uint32_t)(kind == TAPE_KW_CONST) & (uint32_t)(f->stars[f->level] != 0));
                if (kind == TAPE_KW_RESTRICT)
                {
                    // Inside parentheses the pointee waits for the suffixes after them: a restrict there leaves.
                    tape_cc_restrict_check(cc, f->level == 0 ? f->base : BUSTER_TAPE_T_UNSUPPORTED, f->stars[f->level]);
                }
                cc->pos += 1;
            }
            else if (kind == TAPE_KW_ATTRIBUTE)
            {
                tape_cc_attributes(cc, &f->attributes);
            }
            else if (kind == TAPE_LBRACKET && tape_cc_peek(cc, 1) == TAPE_LBRACKET)
            {
                // A [[...]] before the name applies to the type there (clang's error or ignored): it leaves.
                tape_cc_bail(cc, "a [[...]] attribute the path doesn't take");
            }
            else if (kind == TAPE_IDENT)
            {
                f->name = cc->data[cc->pos];
                f->named = 1;
#if BUSTER_TAPE_DWARF
                f->place = tape_dwarf_place(cc, cc->pos);
#endif
                cc->pos += 1;
                f->suffix_starts[f->level] = (uint8_t)(suffix_count - f->suffix_base);
            }
            else if (kind == TAPE_LPAREN)
            {
                // A nested declarator, unless what follows is a parameter list of an abstract declarator. An attribute
                // here starts a nested declarator, `int (__attribute__((a)) *)(void)`.
                const uint32_t next = tape_cc_peek(cc, 1);
                const bool params = next == TAPE_RPAREN || next == TAPE_ELLIPSIS || (next != TAPE_KW_ATTRIBUTE && tape_cc_starts_type(cc, next, cc->data[cc->pos + 1u]));
                if (params)
                {
                    f->named = 1;
                    f->suffix_starts[f->level] = (uint8_t)(suffix_count - f->suffix_base);
                }
                else if (f->level_count >= BUSTER_TAPE_DECLARATOR_LEVELS)
                {
                    tape_cc_bail(cc, "a declarator's parentheses nested too deep for the path");
                }
                else
                {
                    cc->pos += 1;
                    f->level = f->level_count;
                    f->level_count += 1;
                }
            }
            else
            {
                // An abstract declarator's name place.
                f->named = 1;
                f->suffix_starts[f->level] = (uint8_t)(suffix_count - f->suffix_base);
            }
        }
        else if (kind == TAPE_LBRACKET && tape_cc_peek(cc, 1) == TAPE_LBRACKET && cc->param_lists == 0 && f->level == 0 && f->level_count == 1u &&
                 f->suffix_counts[f->level] == 0 && f->name != 0)
        {
            // After the name and before any suffix, a declaration's own: [[gnu::weakref(...)]], as __attribute__'s
            // there (tape_cc_bracket_weakref). After a suffix clang ignores it, and in a parameter list it leaves.
            tape_cc_bracket_weakref(cc, &f->attributes);
        }
        else if (kind == TAPE_LBRACKET)
        {
            cc->pos += 1;
            bool skipping = true;
            bool qualified = false;
            uint32_t seen = 0;         // the brackets' qualifiers so far: const 1, volatile 2, restrict 4
            uint32_t statics = 0;
            while (skipping)
            {
                const uint32_t qualifier = tape_cc_peek(cc, 0);
                skipping = qualifier == TAPE_KW_STATIC || qualifier == TAPE_KW_CONST || qualifier == TAPE_KW_RESTRICT || qualifier == TAPE_KW_VOLATILE;
                qualified |= skipping;
                const uint32_t bit = (uint32_t)(qualifier == TAPE_KW_CONST) | ((uint32_t)(qualifier == TAPE_KW_VOLATILE) << 1) | ((uint32_t)(qualifier == TAPE_KW_RESTRICT) << 2);
                if (__builtin_expect((seen & bit) != 0, 0))
                {
                    tape_cc_qualifier_again(cc);
                }
                seen |= bit;
                statics += (uint32_t)(qualifier == TAPE_KW_STATIC);
                f->bracket_const |= (uint8_t)(qualifier == TAPE_KW_CONST);
                BUSTER_TAPE_STREAM_BRACKET(cc, qualifier);
                cc->pos += skipping;
            }
            // A qualifier or static in the brackets belongs to a parameter's outermost array: the first suffix at its
            // name's level, in a parameter list's frame. Anywhere else the full pipeline refuses it (#3820).
            if (__builtin_expect(qualified, 0) && !(depth != 0 && frames[depth - 1u].in_params != 0 && f->suffix_counts[f->level] == 0 && f->level + 1u == f->level_count))
            {
                tape_cc_bail(cc, "a qualifier in an array's brackets that isn't a parameter's outermost");
            }
            // `[static static 3]`, and static without a size, `[static]` and `[static *]`: clang's errors (#4707).
            if (__builtin_expect(statics != 0, 0) && (statics > 1u || tape_cc_peek(cc, 0) == TAPE_RBRACKET || (tape_cc_peek(cc, 0) == TAPE_STAR && tape_cc_peek(cc, 1) == TAPE_RBRACKET)))
            {
                tape_cc_bail(cc, "static in an array's brackets twice, or without a size");
            }
            TapeSuffix suffix = { .is_function = 0 };
            if (tape_cc_peek(cc, 0) == TAPE_STAR && tape_cc_peek(cc, 1) == TAPE_RBRACKET)
            {
                // [*]: a parameter's array of a length the prototype doesn't say. A definition's parameter can't have
                // it: the definition counts them (tape_cc_declaration, #3820).
                cc->star_arrays += 1;
                cc->pos += 1;
                suffix.flags = BUSTER_TAPE_TYPE_FLEXIBLE;
            }
            else if (tape_cc_peek(cc, 0) == TAPE_RBRACKET)
            {
                suffix.flags = BUSTER_TAPE_TYPE_FLEXIBLE;
            }
            else
            {
                TapeConst size;
                // A declaration's own outermost size may wait for the declaration (c_tape_constants.c); a parameter's
                // outermost may have a size that is no constant, which its pointer doesn't keep (2, c_tape_vla.c).
                const uint32_t outermost = (uint32_t)(f->suffix_counts[f->level] == 0) & (uint32_t)(f->level + 1u == f->level_count);
                // Pointer to a 1D VLA `T (*p)[n]` (level 1 has `*`, level 0 has `[n]`) and `sizeof(T[n])` (array_declaration == 2).
                const uint32_t ptr_vla = (cc->array_declaration != 0) & (uint32_t)(depth == 0) & (uint32_t)(f->name != 0) &
                                         (uint32_t)(f->level == 0) & (uint32_t)(f->level_count == 2) &
                                         (uint32_t)(f->stars[0] == 0) & (uint32_t)(f->stars[1] == 1) &
                                         (uint32_t)(f->suffix_counts[0] == 0) & (uint32_t)(f->suffix_counts[1] == 0);
                const uint32_t sizeof_vla = (cc->array_declaration >> 1) & (uint32_t)(depth == 0) & outermost &
                                            (uint32_t)(f->level == 0) & (uint32_t)(f->stars[0] == 0);
                // The same pointer shape as an abstract declarator in a type name (`sizeof(int (*)[n])`, a cast): no name.
                const uint32_t ptr_vla_name = (cc->array_declaration >> 1) & (uint32_t)(depth == 0) & (uint32_t)(f->level == 0) &
                                              (uint32_t)(f->level_count == 2) & (uint32_t)(f->stars[0] == 0) & (uint32_t)(f->stars[1] == 1) &
                                              (uint32_t)(f->suffix_counts[0] == 0) & (uint32_t)(f->suffix_counts[1] == 0);
                // (Without a branch: a frame at depth 0 reads its own in_params, which the test's depth clears.)
                const uint32_t parameter = outermost & (uint32_t)(depth != 0) & (uint32_t)(frames[depth - (uint32_t)(depth != 0)].in_params != 0);
                cc->array_suffix = (uint8_t)(((cc->array_declaration & 1u) & (uint32_t)(depth == 0) & (uint32_t)(f->name != 0) & outermost) | ptr_vla | ptr_vla_name | sizeof_vla | (parameter << 1));
                if (__builtin_expect(parameter != 0, 0))
                {
                    cc->vla_names = staged_names + frames[depth - 1u].param_base;
                    cc->vla_name_count = staged - frames[depth - 1u].param_base;
                }
                const bool read = tape_cc_const_int(cc, &size);
                cc->array_suffix = 0;
                if (!read)
                {
                    tape_cc_bail(cc, "an array size that isn't a constant the path reads (a variable length array?)");
                }
                else if (__builtin_expect(size.variable != 0, 0))
                {
                    // (A parameter's, 2, is its pointer's: as if it had no size.)
                    suffix.flags = size.variable == 1u ? BUSTER_TAPE_SUFFIX_VARIABLE : BUSTER_TAPE_TYPE_FLEXIBLE;
                    size.value = 0;
                }
                else if (size.value < 0 || size.value > 0x7fffffff)
                {
                    tape_cc_bail(cc, "an array size out of range");
                }
                else if (size.value == 0)
                {
                    // (A size written 0, #4648; not an array an empty initializer completes.)
                    BUSTER_TAPE_WALL_PEDANTIC(cc, "a zero-length array (-Wzero-length-array)");
                }
                suffix.count = (uint32_t)size.value;
            }
            tape_cc_expect(cc, TAPE_RBRACKET, "expected ] after an array's size");
            if (suffix_count >= BUSTER_TAPE_DECLARATOR_SUFFIXES)
            {
                tape_cc_bail(cc, "a declarator with too many suffixes for the path");
            }
            else
            {
                suffixes[suffix_count] = suffix;
                suffix_count += 1;
                f->suffix_counts[f->level] += 1;
            }
        }
        else if (kind == TAPE_LPAREN)
        {
            cc->pos += 1;
            const uint32_t next = tape_cc_peek(cc, 0);
            // The function's own parameters: the first suffix after the name, at the name's level.
            const bool own = f->name != 0 && f->suffix_counts[f->level] == 0 && f->level + 1u == f->level_count;
            if (next == TAPE_RPAREN)
            {
                cc->pos += 1;
                if (suffix_count >= BUSTER_TAPE_DECLARATOR_SUFFIXES)
                {
                    tape_cc_bail(cc, "a declarator with too many suffixes for the path");
                }
                else
                {
                    suffixes[suffix_count] = (TapeSuffix){ .is_function = 1, .flags = BUSTER_TAPE_TYPE_OLD_STYLE };
                    suffix_count += 1;
                    f->suffix_counts[f->level] += 1;
                    if (own && depth == 0)
                    {
                        cc->param_name_count = 0;
                        out->function_params = true;
                    }
                }
            }
            else if (next == TAPE_KW_VOID && tape_cc_peek(cc, 1) == TAPE_RPAREN)
            {
                cc->pos += 2;
                if (suffix_count >= BUSTER_TAPE_DECLARATOR_SUFFIXES)
                {
                    tape_cc_bail(cc, "a declarator with too many suffixes for the path");
                }
                else
                {
                    suffixes[suffix_count] = (TapeSuffix){ .is_function = 1, .first = cc->param_count };
                    suffix_count += 1;
                    f->suffix_counts[f->level] += 1;
                    if (own && depth == 0)
                    {
                        cc->param_name_count = 0;
                        out->function_params = true;
                    }
                }
            }
            else
            {
                f->in_params = 1;
                cc->param_lists += 1;
                f->names_wanted = (uint8_t)own;
                f->param_base = staged;
                f->variadic = 0;
            }
        }
        else if (kind == TAPE_RPAREN && f->level != 0)
        {
            // A nested declarator's parenthesis closes: the suffixes that follow are the outer level's. Parentheses
            // that held the name and nothing else, no pointer and no suffix, are as if they were not written
            // (`int (getc_unlocked)(FILE* f)`, where a macro of that name takes arguments): their level is given
            // back, and a parameter list that follows is the name's own.
            cc->pos += 1;
            if (f->level + 1u == f->level_count && f->stars[f->level] == 0 && f->suffix_counts[f->level] == 0 && f->name != 0)
            {
                f->level_count -= 1;
            }
            f->level -= 1;
            f->suffix_starts[f->level] = (uint8_t)(suffix_count - f->suffix_base);
        }
        else
        {
            // The declarator's end: its type from the outermost level in.
            if (kind == TAPE_KW_ATTRIBUTE || kind == TAPE_KW_ASM)
            {
                // (A parameter's declarator is a frame past the first: it takes no label.)
                if (kind == TAPE_KW_ASM && out->label != 0 && depth == 0)
                {
                    tape_cc_asm_label(cc, &f->attributes);
                }
                tape_cc_attributes(cc, &f->attributes);
                // (After the own suffix, a parameter's or the declarator's: a definition's are read where its body
                // begins, tape_cc_definition_refused.)
                out->attributes_after |= (uint8_t)out->function_params;
                out->function_params = false;
            }
            if (f->level != 0)
            {
                tape_cc_bail(cc, "a declarator that ends inside its parentheses");
            }
            uint32_t type = f->base;
#if BUSTER_TAPE_DWARF
            uint32_t dtype = f->dbase;
#endif
            // The object's outermost derivation is the innermost level's that has one: its suffixes, else its stars,
            // a pointer const itself where its last star has const after it (#3820). Kept without a branch, level by
            // level.
            uint32_t own = 0;
            for (uint32_t level = 0; level < f->level_count && cc->bail == NULL; level += 1)
            {
                const uint32_t derived = (uint32_t)((f->stars[level] | f->suffix_counts[level]) != 0);
                own = (own & (derived ^ 1u)) | (derived & f->star_const[level] & (uint32_t)(f->suffix_counts[level] == 0));
                type = tape_cc_starred_type(cc, type, f->stars[level], f->qualifiers[level]);
#if BUSTER_TAPE_DWARF
                dtype = tape_cc_starred(cc, dtype, f->stars[level], f->qualifiers[level]);
#endif
                for (uint32_t s = f->suffix_counts[level]; s != 0; s -= 1)
                {
                    const TapeSuffix* const suffix = suffixes + f->suffix_base + f->suffix_starts[level] + s - 1u;
                    if (suffix->is_function)
                    {
                        const uint32_t result_class = tape_cc_class(cc, type);
                        if (result_class == TAPE_CLASS_ARRAY || result_class == TAPE_CLASS_FUNCTION)
                        {
                            tape_cc_bail(cc, "a function that returns an array or a function");
                        }
                        type = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_FUNCTION, .flags = (uint8_t)(suffix->flags | BUSTER_TAPE_TYPE_COMPLETE), .abi = BUSTER_TAPE_ABI_MEMORY, .size = 1, .align = 1,
                                                                .inner = type, .count = suffix->count, .first = suffix->first }, TAPE_CLASS_FUNCTION);
                    }
                    else
                    {
                        type = __builtin_expect((suffix->flags & BUSTER_TAPE_SUFFIX_VARIABLE) != 0, 0) ? tape_cc_variable_array_of(cc, type) :
                                                                                                           tape_cc_array_of(cc, type, suffix->count, (suffix->flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0);
                    }
#if BUSTER_TAPE_DWARF
                    tape_cc_derived(cc, type, dtype);
                    dtype = type;
#endif
                }
            }
            suffix_count = f->suffix_base;
            if (depth == 0)
            {
                out->type = type;
                out->name = f->name;
                out->own_const = (uint8_t)own;
                out->attributes = f->attributes;
#if BUSTER_TAPE_DWARF
                out->dtype = dtype;
                out->place = f->place;
#endif
                running = false;
            }
            else
            {
                // A parameter: arrays and functions become pointers (the definition's own array is marked, #3820).
                // Its declarator's attribute that clang takes on another kind of declaration alone, or a deprecated
                // parameter, leaves (#4344).
                if (__builtin_expect((((f->attributes.flags & (BUSTER_TAPE_ATTR_SUBJECT | BUSTER_TAPE_ATTR_PACKED)) | f->attributes.alias) != 0 ||
                                      tape_cc_rare(cc, &f->attributes)->sentinel != 0),
                                     0))
                {
                    // (An alias is a function's or a global variable's alone: clang's error, #4717.)
                    if (f->attributes.alias != 0)
                    {
                        tape_cc_bail(cc, "an alias attribute on something that isn't a function or a global variable");
                    }
                    type = tape_cc_attribute_subject(cc, f->attributes.flags, type, TAPE_SUBJECT_PARAMETER, false,
                                                     tape_cc_rare(cc, &f->attributes)->sentinel != 0);
                }
                // A format on a parameter, a pointer to a function: the calls through it name no symbol the path
                // keeps a mark for (#4725).
                if (__builtin_expect(f->attributes.format != 0, 0))
                {
                    tape_cc_bail_warning(cc, "a format attribute on a parameter, whose calls the path doesn't check (-Wformat)");
                }
                const uint32_t cls = tape_cc_class(cc, type);
#if BUSTER_TAPE_DWARF
                const uint32_t declared = type;
#endif
                const uint32_t index = staged - frames[depth - 1u].param_base;
                if (cls == TAPE_CLASS_ARRAY)
                {
                    const uint32_t element = tape_cc_qualify(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner, tape_cc_own_qualifiers(type));
                    type = tape_cc_pointer_to(cc, element);
                    cc->array_params |= frames[depth - 1u].names_wanted != 0 && depth == 1u && index < 32u ? UINT32_C(1) << index : 0u;
                    // (`int x[const 5]`: the pointer it becomes is const itself.)
                    own = f->bracket_const;
                }
                else if (cls == TAPE_CLASS_FUNCTION)
                {
                    type = tape_cc_pointer_to(cc, type);
                }
                cc->const_params |= (own & (uint32_t)(frames[depth - 1u].names_wanted != 0) & (uint32_t)(depth == 1u) & (uint32_t)(index < 32u)) << (index & 31u);
                if (staged >= BUSTER_TAPE_DECLARATOR_PARAMS)
                {
                    tape_cc_bail(cc, "a parameter list too long for the path");
                }
                else
                {
                    staged_types[staged] = type;
                    staged_names[staged] = f->name;
#if BUSTER_TAPE_DWARF
                    dtype = type != declared ? tape_dwarf_adjusted(cc, dtype, type) : dtype;
                    staged_dtypes[staged] = dtype != type ? dtype : 0u;
                    staged_places[staged] = f->place;
#endif
                    staged += 1;
                }
                frames[depth - 1u].separator = 1;
                depth -= 1;
            }
        }
    }
    if (__builtin_expect(cc->bail == tape_cc_typeof_wanted, 0))
    {
        cc->param_count = saved_params;
        cc->param_lists = saved_lists;
        cc->const_pending = (uint8_t)saved_pending;
        cc->const_pending_start = saved_pending_start;
        cc->const_pending_outer = saved_pending_outer;
        cc->const_pending_held = saved_pending_held;
        cc->vla_names = saved_vla_names;
        cc->vla_name_count = saved_vla_count;
    }
#if BUSTER_TAPE_DWARF
    dw->spec_type = spec_type;
    dw->spec_dtype = spec_dtype;
#endif
}

// Fast flat function declarator `[*] name(void)` / `[*] name(p0, ..., p15)` followed by `;`, `,`, or `{`:
// avoids the 4 KB stack frame of tape_cc_declarator_complex and per-parameter TapeSpec memset (#3743).
// Read-only lookahead within the current window; falls back cleanly to tape_cc_declarator_complex on anything unusual.
static bool tape_cc_fast_fn_declarator(TapeCC* cc, uint32_t base, TapeDeclarator* out)
{
    bool handled = false;
    const uint8_t* const kinds = cc->kinds;
    const uint32_t* const data = cc->data;
    uint32_t scan = cc->pos;
    uint32_t ret_stars = 0;
#if BUSTER_TAPE_DWARF
    uint32_t ret_quals = 0;
#endif
    bool ok = true;
    uint32_t previous = TAPE_STAR;
    while (ok && (kinds[scan] == TAPE_STAR || kinds[scan] == TAPE_KW_CONST || kinds[scan] == TAPE_KW_VOLATILE || kinds[scan] == TAPE_KW_RESTRICT))
    {
        const uint8_t k = kinds[scan];
        if (((uint32_t)(k == TAPE_KW_VOLATILE) | ((uint32_t)(k != TAPE_STAR) & (uint32_t)(previous == k))) != 0)
        {
            // (A qualifier again on its pointer, #4711, is the complex reader's to say.)
            ok = false;
        }
        else if (k == TAPE_KW_RESTRICT)
        {
            ok = ret_stars != 0 || (base & BUSTER_TAPE_TYPE_DEPTH) != 0;
        }
#if BUSTER_TAPE_DWARF
        ret_quals |= tape_cc_star_qualifier(k, ret_stars);
#endif
        ret_stars += k == TAPE_STAR;
        previous = k;
        scan += 1u;
    }
    const uint32_t ret_depth = base & BUSTER_TAPE_TYPE_DEPTH;
    if (ok && ret_stars <= BUSTER_TAPE_TYPE_DEPTH - ret_depth && kinds[scan] == TAPE_IDENT && kinds[scan + 1u] == TAPE_LPAREN)
    {
        const uint32_t fn_name = data[scan];
#if BUSTER_TAPE_DWARF
        const uint32_t fn_name_pos = scan;
#endif
        scan += 2u;
        uint32_t ptypes[16];
        uint32_t pnames[16];
#if BUSTER_TAPE_DWARF
        uint32_t pbases[16];
        uint32_t psugars[16];
        uint8_t pqual_flags[16];
        uint8_t pstars_arr[16];
        uint32_t pquals_arr[16];
        uint32_t pname_pos_arr[16];
#endif
        uint32_t pcount = 0;
        uint8_t fn_flags = 0;
        if (kinds[scan] == TAPE_RPAREN)
        {
            fn_flags = BUSTER_TAPE_TYPE_OLD_STYLE;
            scan += 1u;
        }
        else if (kinds[scan] == TAPE_KW_VOID && kinds[scan + 1u] == TAPE_RPAREN)
        {
            scan += 2u;
        }
        else
        {
            bool more = true;
            while (ok && more)
            {
                ok = pcount < 16u;
                if (ok)
                {
                    uint32_t pbase = 0;
                    uint32_t pqual_flag = 0;
#if BUSTER_TAPE_DWARF
                    uint32_t psugar = 0;
#endif
                    if (kinds[scan] == TAPE_KW_CONST)
                    {
                        pqual_flag = BUSTER_TAPE_SPEC_CONST;
                        scan += 1u;
                    }
                    const uint8_t tk = kinds[scan];
                    if (tk == TAPE_IDENT)
                    {
                        const TapeValue* const b = cc->bindings + data[scan];
                        if (b->kind == TAPE_VALUE_TYPEDEF && (b->flags & BUSTER_TAPE_VALUE_OWN_CONST) == 0)
                        {
                            pbase = b->type;
#if BUSTER_TAPE_DWARF
                            psugar = b->sym;
#endif
                            scan += 1u;
                        }
                        else
                        {
                            ok = false;
                        }
                    }
                    else if (tk == TAPE_KW_UNSIGNED)
                    {
                        const uint8_t tk1 = kinds[scan + 1u];
                        if (tk1 == TAPE_KW_CHAR)
                        {
                            pbase = BUSTER_TAPE_TYPE(TAPE_BASIC_UCHAR);
                            scan += 2u;
                        }
                        else if (tk1 == TAPE_KW_SHORT)
                        {
                            pbase = BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT);
                            scan += 2u;
                        }
                        else if (tk1 == TAPE_KW_INT)
                        {
                            pbase = BUSTER_TAPE_T_UINT;
                            scan += 2u;
                        }
                        else if (tk1 == TAPE_KW_LONG && kinds[scan + 2u] != TAPE_KW_LONG && kinds[scan + 2u] != TAPE_KW_INT)
                        {
                            pbase = BUSTER_TAPE_T_ULONG;
                            scan += 2u;
                        }
                        else if (tk1 == TAPE_STAR || tk1 == TAPE_IDENT || tk1 == TAPE_COMMA || tk1 == TAPE_RPAREN)
                        {
                            pbase = BUSTER_TAPE_T_UINT;
                            scan += 1u;
                        }
                        else
                        {
                            ok = false;
                        }
                    }
                    else if (tk == TAPE_KW_STRUCT || tk == TAPE_KW_UNION)
                    {
                        if (kinds[scan + 1u] == TAPE_IDENT && kinds[scan + 2u] != TAPE_LBRACE && kinds[scan + 2u] != TAPE_KW_ATTRIBUTE)
                        {
                            const uint32_t tag = data[scan + 1u];
                            const uint32_t existing = cc->tags[tag];
                            const bool want_union = tk == TAPE_KW_UNION;
                            if (existing != 0 && tape_cc_class(cc, existing) == TAPE_CLASS_RECORD &&
                                (cc->types[existing >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_UNION) == want_union)
                            {
                                pbase = existing;
                                scan += 2u;
                            }
                            else
                            {
                                ok = false;
                            }
                        }
                        else
                        {
                            ok = false;
                        }
                    }
                    else
                    {
                        const uint8_t next_k = kinds[scan + 1u];
                        const bool next_stops = next_k == TAPE_STAR || next_k == TAPE_IDENT || next_k == TAPE_COMMA || next_k == TAPE_RPAREN ||
                                                next_k == TAPE_KW_CONST || next_k == TAPE_KW_VOLATILE || next_k == TAPE_KW_RESTRICT;
                        if (next_stops)
                        {
                            switch (tk)
                            {
                                case TAPE_KW_VOID: pbase = BUSTER_TAPE_T_VOID; scan += 1u; break;
                                case TAPE_KW_CHAR: pbase = BUSTER_TAPE_T_CHAR; scan += 1u; break;
                                case TAPE_KW_SHORT: pbase = BUSTER_TAPE_TYPE(TAPE_BASIC_SHORT); scan += 1u; break;
                                case TAPE_KW_INT: pbase = BUSTER_TAPE_T_INT; scan += 1u; break;
                                case TAPE_KW_LONG: pbase = BUSTER_TAPE_T_LONG; scan += 1u; break;
                                case TAPE_KW_FLOAT: pbase = BUSTER_TAPE_T_FLOAT; scan += 1u; break;
                                case TAPE_KW_DOUBLE: pbase = BUSTER_TAPE_T_DOUBLE; scan += 1u; break;
                                case TAPE_KW_BOOL: pbase = BUSTER_TAPE_T_BOOL; scan += 1u; break;
                                default: ok = false; break;
                            }
                        }
                        else
                        {
                            ok = false;
                        }
                    }
                    if (ok && kinds[scan] == TAPE_KW_CONST && pqual_flag == 0)
                    {
                        pqual_flag = BUSTER_TAPE_SPEC_CONST;
                        scan += 1u;
                    }
                    if (ok)
                    {
                        if (pqual_flag != 0)
                        {
                            if ((pbase & BUSTER_TAPE_TYPE_DEPTH) != 0)
                            {
                                ok = false;
                            }
                            else
                            {
                                pbase = tape_cc_qualify(cc, pbase, BUSTER_TAPE_QUALIFIER_CONST);
                            }
                        }
                        uint32_t pstars = 0;
                        uint32_t pprevious = TAPE_STAR;
#if BUSTER_TAPE_DWARF
                        uint32_t pquals = 0;
#endif
                        while (ok && (kinds[scan] == TAPE_STAR || kinds[scan] == TAPE_KW_CONST || kinds[scan] == TAPE_KW_VOLATILE || kinds[scan] == TAPE_KW_RESTRICT))
                        {
                            const uint8_t pk = kinds[scan];
                            if (((uint32_t)(pk == TAPE_KW_VOLATILE) | ((uint32_t)(pk == TAPE_KW_CONST) & (uint32_t)(pstars != 0)) | ((uint32_t)(pk == TAPE_KW_RESTRICT) & (uint32_t)(pprevious == pk))) != 0)
                            {
                                // (A restrict again on its pointer, #4711, is the complex reader's to say.)
                                ok = false;
                            }
                            else if (pk == TAPE_KW_RESTRICT)
                            {
                                ok = (pstars != 0 && tape_cc_class(cc, pbase) != TAPE_CLASS_FUNCTION) ||
                                     (pstars == 0 && (pbase & BUSTER_TAPE_TYPE_DEPTH) != 0 && tape_cc_class(cc, pbase - 1u) != TAPE_CLASS_FUNCTION);
                            }
#if BUSTER_TAPE_DWARF
                            pquals |= tape_cc_star_qualifier(pk, pstars);
#endif
                            pstars += pk == TAPE_STAR;
                            pprevious = pk;
                            scan += 1u;
                        }
                        uint32_t pname = 0;
#if BUSTER_TAPE_DWARF
                        uint32_t pname_pos = 0;
#endif
                        if (ok && kinds[scan] == TAPE_IDENT)
                        {
                            pname = data[scan];
                            for (uint32_t j = 0; j < pcount && ok; j += 1u)
                            {
                                ok = pnames[j] != pname;
                            }
#if BUSTER_TAPE_DWARF
                            pname_pos = scan;
#endif
                            scan += 1u;
                        }
                        const uint8_t end_k = kinds[scan];
                        ok = ok && pstars <= BUSTER_TAPE_TYPE_DEPTH - (pbase & BUSTER_TAPE_TYPE_DEPTH) &&
                             (end_k == TAPE_COMMA || end_k == TAPE_RPAREN);
                        if (ok)
                        {
                            const uint32_t ptype = pbase + pstars;
                            const uint32_t pcls = tape_cc_class(cc, ptype);
                            ok = (BUSTER_TAPE_CLASS_BIT(pcls) & (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_ARRAY) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_FUNCTION) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_VOID))) == 0;
                            if (ok)
                            {
                                ptypes[pcount] = ptype;
                                pnames[pcount] = pname;
#if BUSTER_TAPE_DWARF
                                pbases[pcount] = pbase;
                                psugars[pcount] = psugar;
                                pqual_flags[pcount] = (uint8_t)pqual_flag;
                                pstars_arr[pcount] = (uint8_t)pstars;
                                pquals_arr[pcount] = pquals;
                                pname_pos_arr[pcount] = pname_pos;
#endif
                                pcount += 1u;
                                scan += 1u;
                                more = end_k == TAPE_COMMA;
                            }
                        }
                    }
                }
            }
        }
        const uint8_t after = kinds[scan];
        if (ok && (after == TAPE_SEMI || after == TAPE_COMMA || after == TAPE_LBRACE))
        {
            const uint32_t ret_type = base + ret_stars;
            const uint32_t ret_cls = tape_cc_class(cc, ret_type);
            if (ret_cls != TAPE_CLASS_ARRAY && ret_cls != TAPE_CLASS_FUNCTION &&
                (pcount == 0 || cc->param_count + pcount <= cc->param_capacity))
            {
                const uint32_t first = cc->param_count;
                if (pcount != 0)
                {
                    memcpy(cc->params + first, ptypes, (uint64_t)pcount * 4u);
                    cc->param_count = first + pcount;
                    memcpy(cc->param_names, pnames, (uint64_t)pcount * 4u);
#if BUSTER_TAPE_DWARF
                    TapeDwarf* const dw = cc->dwarf;
                    if (dw != NULL)
                    {
                        uint32_t pdtypes[16];
                        uint32_t any_pdtype = 0;
                        for (uint32_t i = 0; i < pcount; i += 1u)
                        {
                            const uint32_t base_dt = tape_dwarf_spec(cc, pbases[i], psugars[i], pqual_flags[i] != 0 ? BUSTER_TAPE_QUALIFIER_CONST : 0u);
                            const uint32_t dt = tape_cc_starred(cc, base_dt, pstars_arr[i], pquals_arr[i]);
                            pdtypes[i] = dt != ptypes[i] ? dt : 0u;
                            any_pdtype |= pdtypes[i];
                            dw->param_places[i] = pnames[i] != 0 ? tape_dwarf_place(cc, pname_pos_arr[i]) : 0u;
                        }
                        if (any_pdtype != 0 && dw->params != NULL)
                        {
                            memcpy(dw->params + first, pdtypes, (uint64_t)pcount * 4u);
                        }
                    }
#endif
                }
                cc->param_name_count = pcount;
                out->function_params = true;
                const uint32_t ftype = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_FUNCTION, .flags = (uint8_t)(fn_flags | BUSTER_TAPE_TYPE_COMPLETE), .abi = BUSTER_TAPE_ABI_MEMORY, .size = 1, .align = 1,
                                                                        .inner = ret_type, .count = pcount, .first = fn_flags == 0 ? first : 0u }, TAPE_CLASS_FUNCTION);
                out->type = ftype;
                out->name = fn_name;
#if BUSTER_TAPE_DWARF
                const uint32_t ret_dtype = tape_cc_starred(cc, cc->dwarf->declarator_base, ret_stars, ret_quals);
                tape_cc_derived(cc, ftype, ret_dtype);
                out->dtype = ftype;
                out->place = tape_dwarf_place(cc, fn_name_pos);
#endif
                cc->pos = scan;
                handled = true;
            }
        }
    }
    return handled;
}

// A declarator from `base` read into `out`, which its caller cleared: its type and name.
static inline void tape_cc_declarator_read(TapeCC* cc, uint32_t base, TapeDeclarator* out)
{
#if BUSTER_TAPE_DWARF
    TapeDwarf* const dw = cc->dwarf;
    dw->declarator_base = dw->spec_type == base ? dw->spec_dtype : base;
#endif
    if (tape_cc_plain_declarator(cc, base, &out->type, &out->name, &out->own_const))
    {
#if BUSTER_TAPE_DWARF
        out->dtype = dw->declarator_dtype;
        out->place = dw->declarator_place;
#endif
    }
    else if (!tape_cc_fast_fn_declarator(cc, base, out))
    {
        tape_cc_declarator_complex(cc, base, out);
    }
}

// A declarator from `base`, abstract or not, with its parameter lists: its type and name.
static inline void tape_cc_declarator(TapeCC* cc, uint32_t base, TapeDeclarator* out)
{
    memset(out, 0, sizeof(*out));
    out->type = base;
    tape_cc_declarator_read(cc, base, out);
}

// A declaration's declarator read where its declaration isn't tape_cc_declaration's (a thread-local one's, a statement
// expression's): its end may take an asm label (#4712).
static inline void tape_cc_labeled_declarator(TapeCC* cc, uint32_t base, TapeDeclarator* out)
{
    memset(out, 0, sizeof(*out));
    out->type = base;
    out->label = 1;
    tape_cc_declarator_read(cc, base, out);
}

static __attribute__((noinline, cold)) uint32_t tape_cc_const_resolve(TapeCC* cc, uint32_t placeholder, bool variable);

// tape_cc_declaration's declarator past the plain ones: its own outermost array's size the folder doesn't read waits
// (TapeCC.array_declaration) and is read here by the expression's engine (c_tape_constants.c). Only tape_cc_declaration
// calls it, which the engine never does. `variable`: the size may be a variable length array's (c_tape_vla.c).
static __attribute__((noinline)) void tape_cc_declaration_complex(TapeCC* cc, uint32_t base, TapeDeclarator* out, const TapeSpec* spec)
{
    const bool variable = cc->scope_depth != 0 && spec->storage != TAPE_STORAGE_STATIC && spec->storage != TAPE_STORAGE_EXTERN;
    cc->array_declaration = 1;
    tape_cc_declarator_complex(cc, base, out);
    cc->array_declaration = 0;
    if (__builtin_expect(cc->const_pending != 0, 0))
    {
        out->type = tape_cc_const_resolve(cc, out->type, variable);
#if BUSTER_TAPE_DWARF
        out->dtype = out->type;
#endif
    }
}

// A declaration's declarator (tape_cc_declaration): tape_cc_declarator's, but for the complex one's sizes.
static inline void tape_cc_declaration_declarator(TapeCC* cc, uint32_t base, TapeDeclarator* out, const TapeSpec* spec)
{
    memset(out, 0, sizeof(*out));
    out->type = base;
    out->label = 1;
#if BUSTER_TAPE_DWARF
    TapeDwarf* const dw = cc->dwarf;
    dw->declarator_base = dw->spec_type == base ? dw->spec_dtype : base;
#endif
    if (tape_cc_plain_declarator(cc, base, &out->type, &out->name, &out->own_const))
    {
#if BUSTER_TAPE_DWARF
        out->dtype = dw->declarator_dtype;
        out->place = dw->declarator_place;
#endif
    }
    else if (!tape_cc_fast_fn_declarator(cc, base, out))
    {
        tape_cc_declaration_complex(cc, base, out, spec);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Records and enums.

#define BUSTER_TAPE_RECORD_FRAMES 16u
#define BUSTER_TAPE_RECORD_STAGE 4096u

typedef struct TapeRecordFrame TapeRecordFrame;
struct TapeRecordFrame
{
    uint32_t type;             // the record being defined
    uint32_t stage_base;       // its first staged member
    uint64_t bits;             // a struct's size so far, in bits
    uint32_t size;             // a union's size so far
    uint32_t align;
    uint32_t declared_align;   // the record's alignment attribute before the tag
    uint8_t is_union;
    uint8_t packed;
    uint8_t max_align;         // #pragma pack's cap on its members' alignment past 1 (2 to 16), or 0 (#4248)
    uint8_t abi;
    uint8_t memory;            // it can't be passed in registers whatever its size
    uint8_t flexible;          // a flexible array member of its own (a union's too): memory's as clang classes it (#4695)
    uint8_t qualified;         // its const fields so far (BUSTER_TAPE_RECORD_CONST_*)
    uint8_t has_bitfield;      // a trailing packed attribute needs a different bit-field layout
    uint8_t bitfield_active;   // a run ends at an ordinary member, a zero-width field or the record's end
    uint8_t has_underaligned_check; // packed member or anonymous record: finalize bit 31 on close
    uint8_t transparent;       // a union's transparent_union, said before its tag (c_tape_transparent.c, #4243)
    TapeSpec outer;            // the specifiers the definition interrupted
    uint32_t bitfield_first;   // the run's first staged member (unnamed fields still contribute to its bounds)
    uint64_t bitfield_start;   // the run's first bit
};

// A member's const fields, for its record's mark (BUSTER_TAPE_RECORD_CONST_*, #3820): the member itself (a bit-field
// by its declared type, a pointer by `own_const`), its array's elements for an assignment alone, and a record's marks.
static inline uint32_t tape_cc_member_qualified(const TapeCC* cc, uint32_t type, bool own_const)
{
    uint32_t declared = type;
    uint32_t cls = tape_cc_class(cc, declared);
    if (cls == TAPE_CLASS_BITFIELD)
    {
        declared = cc->types[declared >> BUSTER_TAPE_TYPE_SHIFT].inner;
        cls = tape_cc_class(cc, declared);
    }
    uint32_t element = declared;
    while (tape_cc_class(cc, element) == TAPE_CLASS_ARRAY)
    {
        element = cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].inner;
    }
    const bool itself = own_const || (declared & (BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST)) == BUSTER_TAPE_TYPE_CONST;
    const bool elements = cls == TAPE_CLASS_ARRAY && (element & (BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST)) == BUSTER_TAPE_TYPE_CONST;
    uint32_t qualified = (itself ? BUSTER_TAPE_RECORD_CONST_ASSIGN | BUSTER_TAPE_RECORD_CONST_INIT : 0u) | (elements ? BUSTER_TAPE_RECORD_CONST_ASSIGN : 0u);
    if (cls == TAPE_CLASS_RECORD)
    {
        qualified |= cc->types[declared >> BUSTER_TAPE_TYPE_SHIFT].qualified;
    }
    // An array of records with const members can't be assigned in the full pipeline either (wider than clang 23,
    // which looks through records alone: #4101's refusal), though it needs no initializer.
    if (cls == TAPE_CLASS_ARRAY && tape_cc_class(cc, element) == TAPE_CLASS_RECORD)
    {
        qualified |= cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].qualified & BUSTER_TAPE_RECORD_CONST_ASSIGN;
    }
    return qualified;
}

// Whether an object of `type` is long doubles and nothing else: one itself, an array of them, or a record marked so.
static bool tape_cc_type_x87(const TapeCC* cc, uint32_t type)
{
    uint32_t element = type;
    uint32_t cls = tape_cc_class(cc, element);
    while (cls == TAPE_CLASS_ARRAY)
    {
        element = cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].inner;
        cls = tape_cc_class(cc, element);
    }
    return cls == TAPE_CLASS_F80 || (cls == TAPE_CLASS_RECORD && (cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_X87) != 0);
}

// Whether an object of `type` is a __float128 or an array of them (#4246): SSE and SSEUP to the ABI, a class a record's
// merge doesn't have (tape_cc_record_x87).
static bool tape_cc_type_f128(const TapeCC* cc, uint32_t type)
{
    uint32_t element = type;
    uint32_t cls = tape_cc_class(cc, element);
    while (cls == TAPE_CLASS_ARRAY)
    {
        element = cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].inner;
        cls = tape_cc_class(cc, element);
    }
    return cls == TAPE_CLASS_F128;
}

// Whether a function's result of `type` is one the path doesn't return: a record of 16 bytes that is a long double
// and nothing else, which the ABI returns on the x87 stack (the path would return it as it passes it, in memory),
// or one it doesn't class (BUSTER_TAPE_TYPE_UNCLASSED).
static inline bool tape_cc_result_refused(const TapeCC* cc, uint32_t type, uint32_t cls)
{
    return cls == TAPE_CLASS_RECORD && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_UNCLASSED) != 0;
}

// Whether an argument or a parameter of `type` is one the path doesn't pass: a record it doesn't class, or one aligned
// past 16 bytes, whose place among the stack's arguments is at a multiple of its alignment from a stack pointer the
// caller aligned for it. (Not a vector of 32 or 64 bytes, which is a record to the path and as aligned as it is
// large: it travels in a vector register, by c_tape_vector.c's rules, as a record that holds one does, or in memory at
// its alignment, which a call's code gives the stack pointer, #4252.)
static bool tape_cc_record_holds_vector_walk(const TapeCC* cc, uint32_t type);
static inline bool tape_cc_argument_refused(const TapeCC* cc, uint32_t type, uint32_t cls)
{
    const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    return cls == TAPE_CLASS_RECORD && ((record->flags & BUSTER_TAPE_TYPE_UNCLASSED) != 0 ||
                                        (record->align > 16u && record->kind != TAPE_TYPE_VECTOR && (cc->vectors_made == 0 || !tape_cc_record_holds_vector_walk(cc, type))));
}

// A bit-field's access unit belongs to its run, not to the integer type it was declared with (#4279). A run starts
// after the previous ordinary member or zero-width separator, includes unnamed nonzero fields, and ends before the
// next one. Its rounded storage may use padding, but never another member's bytes. Runs of at most eight bytes use
// one unit; longer runs keep each field's existing unit, clipped to the run. The layout and ABI are already fixed:
// moving the access's byte offset and its bit offset together leaves the field's absolute position unchanged.
static __attribute__((noinline, cold)) void tape_cc_bitfield_units(TapeCC* cc, uint32_t record, TapeMember* members, uint32_t count, uint64_t first_bit, uint64_t last_bit, uint64_t limit)
{
    const uint64_t first = first_bit / 8u;
    const uint64_t bytes = (last_bit + 7u) / 8u - first;
    const uint64_t rounded = bytes <= 1u ? 1u : (bytes <= 2u ? 2u : (bytes <= 4u ? 4u : 8u));
    const uint64_t common = rounded < limit - first ? rounded : limit - first;
    for (uint32_t m = 0; m < count; m += 1)
    {
        if (tape_cc_class(cc, members[m].type) == TAPE_CLASS_BITFIELD)
        {
            TapeType* const field = cc->types + (members[m].type >> BUSTER_TAPE_TYPE_SHIFT);
            const uint64_t absolute = (uint64_t)members[m].offset * 8u + field->bit_offset;
            const uint64_t at = bytes <= 8u ? first : (members[m].offset > first ? members[m].offset : first);
            const uint64_t end = (uint64_t)members[m].offset + (field->count != 0 ? field->count : field->size);
            const uint64_t span = bytes <= 8u ? common : (end < limit ? end : limit) - at;
            if (span == 0 || span > 17u || absolute < at * 8u || absolute + field->bit_width > (at + span) * 8u)
            {
                tape_cc_bail(cc, "a bit-field whose access unit doesn't fit its storage run");
            }
            else
            {
                tape_cc_note_type_mutated(cc, members[m].type >> BUSTER_TAPE_TYPE_SHIFT);
                field->bit_offset = (uint8_t)(absolute - at * 8u);
                field->count = (span & (span - 1u)) != 0 ? (uint32_t)span : 0u;
                field->size = field->count != 0 ? (span <= 8u ? 8u : 16u) : (uint32_t)span;
                members[m].offset = (uint32_t)at;
                tape_cc_member_set_offset(cc, record, members[m].name, (uint32_t)at);
            }
        }
    }
}

static __attribute__((noinline, cold)) void tape_cc_bitfield_run_end(TapeCC* cc, TapeRecordFrame* frame, TapeMember* stage, uint32_t staged, uint64_t end, uint64_t limit)
{
    tape_cc_bitfield_units(cc, frame->type >> BUSTER_TAPE_TYPE_SHIFT, stage + frame->bitfield_first, staged - frame->bitfield_first, frame->bitfield_start, end, limit);
    frame->bitfield_active = 0;
}

// A bit-field of a packed record (#pragma pack(1), the packed attribute): at the record's next bit, whatever its type's
// units, and read and written through the smallest unit of 1, 2, 4 or 8 bytes that ends at its last byte (or starts at
// the record's start, where it is shorter: the record must then be that long). Its unit's offset; `type` becomes the
// bit-field's own for a named one.
static __attribute__((noinline, cold)) uint32_t tape_cc_packed_bitfield(TapeCC* cc, TapeRecordFrame* f, uint32_t* type, uint32_t width, uint32_t cls, bool named)
{
    uint32_t offset = 0;
    if (width == 0)
    {
        // A zero-width bit-field rounds the next member up to its type's alignment, packed or not, as clang lays it out
        // (#4696); the record's alignment stays the packing's.
        const uint64_t unit_bits = (uint64_t)tape_cc_align(cc, *type) * 8u;
        f->bits = (f->bits + unit_bits - 1u) / unit_bits * unit_bits;
    }
    else
    {
        // A union's member is at its start: the union is as long as the bytes the field covers.
        const uint64_t start = f->is_union ? 0u : f->bits;
        const uint64_t end = (start + width + 7u) / 8u;
        const uint64_t span = end - start / 8u;
        const uint32_t unit = span <= 1u ? 1u : (span <= 2u ? 2u : (span <= 4u ? 4u : (span <= 8u ? 8u : 16u)));
        if (span > 8u && (!tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128) || span > 17u))
        {
            tape_cc_bail(cc, "a packed bit-field across more than eight bytes");
        }
        else
        {
            // Past eight bytes (a __int128 field's): the unit is the field's own bytes from its first byte, kept
            // in `count`, as a run's clipped unit is; its access takes at most seventeen.
            const uint64_t at = span <= 8u ? (end >= unit ? end - unit : 0u) : start / 8u;
            offset = (uint32_t)at;
            if (named)
            {
                // ABI quarters are occupied by the field's bits, regardless of the unit used to access it.
                const uint64_t first_quarter = start / 32u;
                const uint64_t last_quarter = (start + width - 1u) / 32u;
                if (last_quarter < 4u)
                {
                    const uint32_t integers = (0x55u << (2u * first_quarter)) & (0x55u >> (2u * (3u - last_quarter)));
                    f->abi = (uint8_t)((f->abi & ~(integers << 1u)) | integers);
                }
                *type = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_BITFIELD, .flags = (uint8_t)(BUSTER_TAPE_TYPE_COMPLETE | ((tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) || cls == TAPE_CLASS_I128) ? BUSTER_TAPE_TYPE_SIGNED : 0)),
                                                         .bit_offset = (uint8_t)(start - at * 8u), .bit_width = (uint8_t)width, .count = span > 8u ? (uint32_t)span : 0u, .size = unit, .align = unit, .inner = *type }, TAPE_CLASS_BITFIELD);
            }
            if (f->is_union)
            {
                f->size = (uint32_t)end > f->size ? (uint32_t)end : f->size;
            }
            else
            {
                f->bits += width;
            }
        }
    }
    return offset;
}

// The strictest alignment a member of a record needs at any depth: a member's type's (an array's element's, an aligned
// view's original type's, as clang reads a canonical type; a bit-field needs none), and an inner record's members'.
// Where it is above the record's own (a packed record's, one #pragma pack lays out, or one that holds such a record),
// the record at an offset that is a multiple of its own alignment can still hold a member off its type's (#4697).
// The inner records wait on a list rather than in a recursion; past its room (records nested past any real one's
// depth) the answer is the strictest any type has, 16.
static __attribute__((noinline, cold)) uint32_t tape_cc_record_natural_align(const TapeCC* cc, uint32_t type)
{
    uint32_t pending[32];
    uint32_t waiting = 1;
    uint32_t natural = 1;
    pending[0] = type;
    while (waiting != 0)
    {
        waiting -= 1;
        const TapeType* const record = cc->types + (pending[waiting] >> BUSTER_TAPE_TYPE_SHIFT);
        for (uint32_t m = 0; m < record->count; m += 1)
        {
            uint32_t member = cc->members[record->first + m].type;
            uint32_t cls = tape_cc_class(cc, member);
            const uint32_t need = cls == TAPE_CLASS_BITFIELD ? 1u : tape_cc_view_natural_align(cc, member);
            natural = need > natural ? need : natural;
            while (cls == TAPE_CLASS_ARRAY)
            {
                member = cc->types[member >> BUSTER_TAPE_TYPE_SHIFT].inner;
                cls = tape_cc_class(cc, member);
            }
            if (cls == TAPE_CLASS_RECORD && cc->types[member >> BUSTER_TAPE_TYPE_SHIFT].count != 0)
            {
                if (waiting < sizeof(pending) / sizeof(pending[0]))
                {
                    pending[waiting] = member;
                    waiting += 1;
                }
                else
                {
                    natural = 16;
                }
            }
        }
    }
    return natural;
}

// The classes of the quarters a member of `type` at `offset` covers, merged into `abi` (two bits a quarter of the
// first 16 bytes). False where the member makes the record one for memory.
static bool tape_cc_abi_merge(const TapeCC* cc, uint8_t* abi, uint32_t type, uint32_t offset)
{
    bool ok = true;
    // Arrays of arrays unwrap to their element, counted.
    uint64_t count = 1;
    uint32_t cls = tape_cc_class(cc, type);
    while (cls == TAPE_CLASS_ARRAY)
    {
        count *= cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].count;
        type = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner;
        cls = tape_cc_class(cc, type);
    }
    const uint32_t size = tape_cc_size(cc, type);
    for (uint64_t i = 0; i < count && ok; i += 1)
    {
        const uint64_t at = offset + i * size;
        if (at + size > 16u)
        {
            // Past 16 bytes the record is memory's by its size: nothing more to learn.
            i = count;
        }
        else if (cls == TAPE_CLASS_RECORD)
        {
            const uint32_t inner = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].abi;
            // A member of the inner record off its type's alignment at this offset from the outermost record is
            // memory's, as clang's classify finds each member at its offset from there (#4697): a packed record's
            // `int` at an offset of 2 or 6, a packed double at 4.
            const bool unaligned = inner != BUSTER_TAPE_ABI_MEMORY && (at & 15u) != 0 && (at & (tape_cc_record_natural_align(cc, type) - 1u)) != 0;
            if (inner == BUSTER_TAPE_ABI_MEMORY || unaligned || (at & 3u) != 0)
            {
                // A record at an odd offset, its members at theirs, holds only bytes and shorts: integer quarters.
                if (inner == BUSTER_TAPE_ABI_MEMORY || unaligned)
                {
                    ok = false;
                }
                else
                {
                    for (uint64_t b = at; b < at + size; b += 1)
                    {
                        *abi |= (uint8_t)(BUSTER_TAPE_ABI_INTEGER << ((b / 4u) * 2u));
                    }
                }
            }
            else
            {
                for (uint32_t q = 0; q < 4u; q += 1)
                {
                    const uint32_t part = (inner >> (q * 2u)) & 3u;
                    if (part != 0 && at / 4u + q < 4u)
                    {
                        const uint32_t shift = (uint32_t)(at / 4u + q) * 2u;
                        const uint32_t before = (*abi >> shift) & 3u;
                        const uint32_t merged = before == BUSTER_TAPE_ABI_INTEGER || part == BUSTER_TAPE_ABI_INTEGER ? BUSTER_TAPE_ABI_INTEGER : BUSTER_TAPE_ABI_SSE;
                        *abi = (uint8_t)((*abi & ~(3u << shift)) | (merged << shift));
                    }
                }
            }
        }
        else if (cls == TAPE_CLASS_F80 || cls == TAPE_CLASS_CF80 || cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_F128)
        {
            ok = false;
        }
        else
        {
            // (A 16-bit floating type's is SSE, a _BitInt's INTEGER: #4252.)
            const uint32_t part = tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_CF32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_CF64) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_HALF)) ?
                                      BUSTER_TAPE_ABI_SSE : BUSTER_TAPE_ABI_INTEGER;
            for (uint64_t b = at; b < at + size; b += 4u - (b & 3u))
            {
                const uint32_t shift = (uint32_t)(b / 4u) * 2u;
                const uint32_t before = (*abi >> shift) & 3u;
                const uint32_t merged = before == BUSTER_TAPE_ABI_INTEGER || part == BUSTER_TAPE_ABI_INTEGER ? BUSTER_TAPE_ABI_INTEGER : BUSTER_TAPE_ABI_SSE;
                *abi = (uint8_t)((*abi & ~(3u << shift)) | (merged << shift));
            }
        }
    }
    return ok;
}

// The ABI class of a complete record of 16 bytes that a member made memory's, and its flags. Where that member is a
// long double (at the record's start: it is as large and as aligned as the record), its two classes, X87 and X87UP,
// meet whatever else the record holds in each eightbyte. As the ABI's merge goes, and clang's:
//   nothing else                              X87, X87UP: in memory as an argument, on the x87 stack as a result
//   integers in both eightbytes               INTEGER, INTEGER: two general registers (musl's union ldshape)
//   integers in the first eightbyte alone     INTEGER, X87UP, which is memory's
// With a floating member the merge depends on the members' order (X87 with SSE is memory's, unless an integer came
// first; the quarters, where an integer hides a float under it, don't keep the order), and integers in the second
// eightbyte alone leave X87 without its X87UP: those the path doesn't class, nor a record that holds such a record.
// Nor one that holds a type the path has no class for (#4096): a __float128 (SSE, SSEUP, which clang passes in a
// vector register, and which the path, without SSEUP, made memory's), an array of them, or a vector the path makes no
// code for. (Rare, so it is here and not in the members' loop: sqlite3.c has no such record.)
static __attribute__((noinline)) uint8_t tape_cc_record_x87(const TapeCC* cc, const TapeMember* members, uint32_t count, bool packed, uint8_t* flags)
{
    uint8_t others = 0;
    bool x87 = false;
    bool mixed = false;
    bool memory = false;
    bool other = false;
    bool sse = false;
    for (uint32_t m = 0; m < count; m += 1)
    {
        // (A bit-field is its unit's bytes, an integer's, to the merge.)
        const uint32_t type = members[m].type;
        const uint32_t cls = tape_cc_class(cc, type);
        const uint32_t offset = members[m].offset;
        if (tape_cc_type_x87(cc, type))
        {
            x87 = true;
        }
        else if (tape_cc_size(cc, type) != 0)
        {
            uint8_t alone = 0;
            mixed = true;
            // (A _BitInt's and a 16-bit floating type's classes, INTEGER and SSE, are none the merge reads, #4252.)
            other = other || cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_BITINT || cls == TAPE_CLASS_HALF || tape_cc_type_f128(cc, type) ||
                    (cls == TAPE_CLASS_RECORD && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_UNCLASSED) != 0);
            if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_F128 || (packed && (offset & (tape_cc_align(cc, type) - 1u)) != 0) || !tape_cc_abi_merge(cc, &others, type, offset))
            {
                memory = true;
            }
            else if (tape_cc_abi_merge(cc, &alone, type, offset))
            {
                // A floating quarter of the member's own.
                sse = sse || ((alone & 0xaau) & ~((alone & 0x55u) << 1)) != 0;
            }
        }
    }
    const bool low = (others & 0x05u) != 0;
    const bool high = (others & 0x50u) != 0;
    uint8_t abi = BUSTER_TAPE_ABI_MEMORY;
    if (!x87)
    {
        // Memory's by another member, as it was; a member the path has no class for, or a record the path doesn't
        // class, makes the one around it another.
        *flags = (uint8_t)(other ? BUSTER_TAPE_TYPE_UNCLASSED : 0);
    }
    else if (!mixed)
    {
        *flags = BUSTER_TAPE_TYPE_X87;
    }
    else if (memory || other || sse || !low)
    {
        *flags = BUSTER_TAPE_TYPE_UNCLASSED;
    }
    else if (high)
    {
        abi = others;
    }
    return abi;
}

// What a member access of a packed record's member, or of a packed member, is (#3820): a scalar whose type wants more
// alignment than packing gives is a copy of its type, the same class, size and alignment under a handle of its own.
// Every operation on the value goes by its class, as on the type's; `&` of it is a pointer to the copy, which no
// pointer of the type is compatible with, so storing it in an `int*`, passing it or returning it leaves as clang's
// -Waddress-of-packed-member does, and a cast to a pointer to bytes or void, which clang takes as said on purpose,
// doesn't. The record's own members (its layout, initializers, -g's entries) keep the type: only the lookup's slot has
// the copy, so a member access costs what it did. A member's member (`s.in.x`), a record, an array or a pointer
// member, and an address that is an operand (compared, in sizeof's operand, cast to another aligned pointer, passed
// to `...`) are tape_cc_address_packed's (#4109). Under -w there is no warning to leave for,
// and an incompatible pointer is an error -w keeps: the member keeps its type (the RAD Debugger's PE headers).
static __attribute__((noinline, cold)) uint32_t tape_cc_packed_view(TapeCC* cc, uint32_t type)
{
    const uint32_t cls = tape_cc_class(cc, type);
    uint32_t view = type;
    if (!cc->request->quiet && (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && tape_cc_align(cc, type) > 1u && cls != TAPE_CLASS_RECORD && cls != TAPE_CLASS_ARRAY && cls != TAPE_CLASS_BITFIELD &&
        cls != TAPE_CLASS_FUNCTION)
    {
        TapeType copied = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT];
        copied.marks |= BUSTER_TAPE_MARK_PACKED_VIEW;
        const uint32_t copy = tape_cc_type_new(cc, copied, cls);
        view = copy == BUSTER_TAPE_T_UNSUPPORTED ? type : copy | (type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS);
    }
    return view;
}

// The packed view of a scalar type that a packed record's member's member has (`s.in.x`, #4109): a view each type, the
// first few kept (tape_cc_packed_view); a view's own view is itself.
static __attribute__((noinline, cold)) uint32_t tape_cc_packed_view_of(TapeCC* cc, uint32_t type)
{
    const uint32_t base = type >> BUSTER_TAPE_TYPE_SHIFT;
    const uint32_t qualifiers = type & BUSTER_TAPE_TYPE_QUALIFIERS;
    uint32_t view = (cc->types[base].marks & BUSTER_TAPE_MARK_PACKED_VIEW) != 0 ? type : 0u;
    for (uint32_t i = 0; view == 0 && i < cc->packed_view_count; i += 1)
    {
        view = cc->packed_view_bases[i] == base ? cc->packed_views[i] | qualifiers : 0u;
    }
    if (view == 0)
    {
        const uint32_t made = tape_cc_packed_view(cc, BUSTER_TAPE_TYPE(base));
        if (made != BUSTER_TAPE_TYPE(base) && cc->packed_view_count < sizeof(cc->packed_views) / sizeof(cc->packed_views[0]))
        {
            cc->packed_view_bases[cc->packed_view_count] = base;
            cc->packed_views[cc->packed_view_count] = made;
            cc->packed_view_count += 1;
        }
        view = made | qualifiers;
    }
    return view;
}

// Update an existing member entry in place (used by tape_cc_record_pack_after for trailing __attribute__((packed))).
static __attribute__((noinline, cold)) bool tape_cc_member_pack_update(TapeCC* cc, uint32_t record, uint32_t name, uint32_t offset)
{
    tape_cc_note_members_mutated(cc);
    const uint32_t mask = cc->member_bucket_mask;
    const uint64_t key = (uint64_t)record | ((uint64_t)name << 32);
    uint32_t at = tape_cc_member_hash(record, name) & mask;
    bool found = false;
    bool searching = true;
    while (searching)
    {
        TapeMemberBucket* const b = cc->member_buckets + at;
        for (uint32_t w = 0; w < 4u && searching; w += 1)
        {
            if (b->keys[w] == key)
            {
                const uint32_t mtype = tape_cc_packed_view(cc, (uint32_t)b->vals[w]);
                b->vals[w] = (uint64_t)mtype | ((uint64_t)offset << 32);
                found = true;
                searching = false;
            }
            else if (b->keys[w] == 0)
            {
                searching = false;
            }
        }
        at = (at + 1u) & mask;
    }
    return found;
}

// Pack a record after its body. The member offsets and register classes follow the new layout, with each member's
// explicit alignment still in force. Bit-fields and anonymous members need the packing before their declaration.
static __attribute__((noinline, cold)) void tape_cc_record_pack_after(TapeCC* cc, TapeRecordFrame* frame, TapeMember* members, const uint16_t* alignments, uint32_t count)
{
    if (frame->has_bitfield)
    {
        tape_cc_bail(cc, "a packed attribute after a record's body whose layout it changes");
    }
    uint64_t end = 0;
    frame->abi = 0;
    frame->memory = 0;
    frame->align = 1;
    for (uint32_t m = 0; m < count && cc->bail == NULL; m += 1)
    {
        TapeMember* const member = members + m;
        if (member->name == 0)
        {
            tape_cc_bail(cc, "a packed attribute after a record's body with an anonymous member");
            continue;
        }
        const uint32_t type = member->type;
        const uint32_t align = alignments[m] != 0 ? alignments[m] : 1u;
        const uint64_t at = frame->is_union ? 0u : (end + align - 1u) & ~(uint64_t)(align - 1u);
        if (at > 0x7fffffffu)
        {
            tape_cc_bail(cc, "a record too large for the path");
            continue;
        }
        const uint32_t offset = (uint32_t)at;
        if (!tape_cc_member_pack_update(cc, frame->type >> BUSTER_TAPE_TYPE_SHIFT, member->name, offset))
        {
            tape_cc_bail(cc, "a packed record's member the path didn't key");
            continue;
        }
        const uint32_t cls = tape_cc_class(cc, type);
        if (cls == TAPE_CLASS_UNSUPPORTED || (offset & (tape_cc_view_natural_align(cc, type) - 1u)) != 0 || !tape_cc_abi_merge(cc, &frame->abi, type, offset))
        {
            frame->memory = 1;
        }
        if (align > frame->align)
        {
            frame->align = align;
        }
        end = at + tape_cc_size(cc, type);
        member->offset = offset;
    }
    if (!frame->is_union)
    {
        frame->bits = end * 8u;
    }
    frame->packed = 1;
}

// An anonymous record member's members become the outer record's by name, at their offsets from its start (a packed
// record's as their packed views, tape_cc_packed_view). Their index in the record (#4387) is direct: the index of the
// anonymous member in the record; or, when direct is UINT32_MAX, each of anonymous_type's own members' index in it.
static void tape_cc_members_flatten(TapeCC* cc, uint32_t record, uint32_t anonymous_type, uint32_t offset, bool packed, uint32_t direct)
{
    uint32_t stack_types[8];
    uint32_t stack_offsets[8];
    uint32_t stack_next[8];
    uint32_t stack_direct[8];
    uint32_t depth = 0;
    stack_types[0] = anonymous_type;
    stack_offsets[0] = offset;
    stack_next[0] = 0;
    stack_direct[0] = direct;
    bool running = true;
    while (running)
    {
        const TapeType* const type = cc->types + (stack_types[depth] >> BUSTER_TAPE_TYPE_SHIFT);
        if (stack_next[depth] >= type->count)
        {
            running = depth != 0;
            depth -= running;
        }
        else
        {
            const TapeMember* const member = cc->members + type->first + stack_next[depth];
            const uint32_t own_direct = stack_direct[depth] != UINT32_MAX ? stack_direct[depth] : stack_next[depth];
            stack_next[depth] += 1;
            if (member->name != 0)
            {
                tape_cc_member_insert(cc, record, member->name, packed ? tape_cc_packed_view(cc, member->type) : member->type, stack_offsets[depth] + member->offset, own_direct);
            }
            else if (tape_cc_class(cc, member->type) == TAPE_CLASS_RECORD)
            {
                if (depth + 1u >= 8u)
                {
                    tape_cc_bail(cc, "anonymous records nested too deep for the path");
                    running = false;
                }
                else
                {
                    stack_types[depth + 1u] = member->type;
                    stack_offsets[depth + 1u] = stack_offsets[depth] + member->offset;
                    stack_next[depth + 1u] = 0;
                    stack_direct[depth + 1u] = own_direct;
                    depth += 1;
                }
            }
        }
    }
}

// A typedef's aligned(N) below its type's alignment (#4329): clang lowers the alignment for the typedef's name (on a
// declaration only `packed` lowers it), so that a member of it is laid out at a multiple of N and `_Alignof` is N, as
// xxHash's unaligned reads and the intrinsics headers' __m128_u family declare. The name is given a view of the type:
// its copy, of the same kind, class, size and members, with the smaller alignment, marked BUSTER_TAPE_MARK_ALIGNED_VIEW,
// `inner` the original (a scalar's unqualified handle, a record's first index; a vector's stays its element). Loads
// and stores go by the class, and every one the path makes is unaligned already (a plain move, movdqu and vmovdqu).
// tape_cc_types_compatible takes the view as its type, and tape_cc_view_natural_align gives what clang still takes
// from the original: an object's alignment and a record's memory class. A pointer's (it has no entry of its own),
// an enum's, a bool's, a long double's or a 128-bit integer's, and an incomplete type's leave.
static __attribute__((noinline, cold)) uint32_t tape_cc_aligned_view(TapeCC* cc, uint32_t type, uint32_t align)
{
    const uint32_t cls = tape_cc_class(cc, type);
    const uint32_t base = type >> BUSTER_TAPE_TYPE_SHIFT;
    TapeType copy = cc->types[base];
    const bool scalar = copy.kind == TAPE_TYPE_BASIC && tape_class_in(cls, BUSTER_TAPE_CLASSES_ARITHMETIC) && cls != TAPE_CLASS_BOOL && type < BUSTER_TAPE_ENUM_HANDLE;
    const bool record = (copy.kind == TAPE_TYPE_STRUCT || copy.kind == TAPE_TYPE_UNION) && cls == TAPE_CLASS_RECORD;
    const bool vector = copy.kind == TAPE_TYPE_VECTOR && cls == TAPE_CLASS_RECORD;
    uint32_t view = BUSTER_TAPE_T_UNSUPPORTED;
    if ((type & BUSTER_TAPE_TYPE_DEPTH) != 0 || !tape_cc_type_complete(cc, type) || !(scalar || record || vector))
    {
        tape_cc_bail(cc, "a typedef that lowers the alignment of a pointer, an enum or a type the path keeps no view of");
    }
    else
    {
        if (record)
        {
            copy.inner = tape_record_origin(&copy, base);
        }
        else if (scalar && (copy.marks & BUSTER_TAPE_MARK_ALIGNED_VIEW) == 0)
        {
            copy.inner = tape_cc_unqualified(type);
        }
        copy.align = align;
        copy.marks |= BUSTER_TAPE_MARK_ALIGNED_VIEW;
        view = tape_cc_type_new(cc, copy, cls);
        if (record && view != BUSTER_TAPE_T_UNSUPPORTED)
        {
            const uint32_t view_rec = view >> BUSTER_TAPE_TYPE_SHIFT;
            tape_cc_members_flatten(cc, view_rec, type, 0, (cc->types[base].flags & BUSTER_TAPE_TYPE_PACKED) != 0, UINT32_MAX);
            tape_cc_member_mark_underaligned(cc, view_rec, copy.align, cc->members + copy.first, copy.count);
        }
        view |= type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS;
    }
    return view;
}

// An enum's tag that isn't one defined enum's (#3820). At file scope, a tag no type has yet, without a body, declares
// the enum before its definition (clang takes it without -Wpedantic): the tag names a placeholder of a class the path
// refuses wherever a type's class matters, so an object, a member or sizeof of it leaves, as an incomplete type does
// for clang, and a pointer to it stays a pointer to the placeholder. The placeholder's definition, a body at file scope
// for that tag, returns the placeholder for tape_cc_enum_complete. Anything else leaves (a record's tag, an enum defined
// again, an inner scope's). The placeholder, or 0.
static __attribute__((noinline, cold)) uint32_t tape_cc_enum_forward(TapeCC* cc, uint32_t tag, bool body)
{
    uint32_t forward = 0;
    const uint32_t now = cc->tags[tag];
    bool known = false;
    for (uint32_t i = 0; i < cc->forward_enum_count && now != 0; i += 1)
    {
        known = known || cc->forward_enums[i] == now;
    }
    if (cc->scope_depth != 0)
    {
        tape_cc_bail(cc, "an enum tag that isn't one defined enum's");
    }
    else if (body && known)
    {
        forward = now;
    }
    else if (!body && now == 0 && cc->forward_enum_count < BUSTER_TAPE_FORWARD_ENUMS)
    {
        forward = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_BASIC, .abi = BUSTER_TAPE_ABI_MEMORY, .size = 0, .align = 1 }, TAPE_CLASS_UNSUPPORTED);
        if (forward == BUSTER_TAPE_T_UNSUPPORTED)
        {
            tape_cc_bail(cc, "the types' table is full");
            forward = 0;
        }
        else
        {
            cc->forward_enums[cc->forward_enum_count] = forward;
            cc->forward_enum_count += 1;
            tape_cc_bind_tag(cc, tag, forward);
        }
    }
    else
    {
        tape_cc_bail(cc, "an enum tag that isn't one defined enum's");
    }
    return forward;
}

// A file-scope typedef of a type the unit has enums declared before their definitions beside: one of such an enum
// (with its qualifiers) is kept, to be given the enum's type at its definition (tape_cc_enum_complete). A block's
// keeps the placeholder.
static __attribute__((noinline, cold)) void tape_cc_enum_forward_typedef(TapeCC* cc, uint32_t name, uint32_t type)
{
    bool forward = false;
    for (uint32_t i = 0; i < cc->forward_enum_count; i += 1)
    {
        forward = forward || cc->forward_enums[i] == tape_cc_unqualified(type);
    }
    if (forward && cc->scope_depth == 0)
    {
        if (cc->forward_typedef_count < BUSTER_TAPE_FORWARD_TYPEDEFS)
        {
            cc->forward_typedefs[cc->forward_typedef_count] = name;
            cc->forward_typedef_count += 1;
        }
        else
        {
            tape_cc_bail(cc, "more typedefs of enums declared before their definitions than the path keeps");
        }
    }
}

// An enum declared before its definition, defined (tape_cc_enum_forward): the typedefs of its placeholder name its type
// now, and with -g their entries name the enum's (`sugar`, its dtype). Types made of the placeholder (a pointer to it, a
// function of it) keep it.
static __attribute__((noinline, cold)) void tape_cc_enum_complete(TapeCC* cc, uint32_t forward, uint32_t type, uint32_t sugar)
{
    (void)sugar;
    for (uint32_t i = 0; i < cc->forward_typedef_count; i += 1)
    {
        TapeValue* const binding = cc->bindings + cc->forward_typedefs[i];
        if (binding->kind == TAPE_VALUE_TYPEDEF && tape_cc_unqualified(binding->type) == forward)
        {
            const uint32_t qualified = binding->type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS;
            binding->type = type | qualified;
#if BUSTER_TAPE_DWARF
            TapeDwarf* const dw = cc->dwarf;
            const uint32_t target = sugar == 0 ? type | qualified : tape_dwarf_qualified(cc, sugar, qualified >> 3u);
            if ((binding->sym & BUSTER_TAPE_DTYPE_SUGAR) != 0 && dw->sugars[binding->sym & ~BUSTER_TAPE_DTYPE_SUGAR].kind == TAPE_SUGAR_TYPEDEF)
            {
                dw->sugars[binding->sym & ~BUSTER_TAPE_DTYPE_SUGAR].target = target;
            }
            else
            {
                dw->full = true;
            }
#endif
        }
    }
    for (uint32_t i = 0; i < cc->forward_enum_count; i += 1)
    {
        cc->forward_enums[i] = cc->forward_enums[i] == forward ? cc->forward_enums[cc->forward_enum_count - 1u] : cc->forward_enums[i];
    }
    cc->forward_enum_count -= 1;
}

// An enumerator's value, after its enum's others (TapeCC.enum_values).
static __attribute__((noinline)) void tape_cc_enum_value(TapeCC* cc, int64_t value)
{
    if (cc->enum_values == NULL)
    {
        cc->enum_values = cc->arena->spans != NULL ? cc->arena->spans->enum_values : (int64_t*)tape_arena_span(cc->arena, (uint64_t)BUSTER_TAPE_ENUM_VALUES * 8u);
    }
    if (cc->enum_values == NULL || cc->enum_value_count >= BUSTER_TAPE_ENUM_VALUES)
    {
        tape_cc_bail(cc, "more enumerators than the path keeps");
    }
    else
    {
        cc->enum_values[cc->enum_value_count] = value;
        cc->enum_value_count += 1;
    }
}

// The bits a value needs as an unsigned magnitude (0 for 0).
static inline uint32_t tape_cc_magnitude_bits(uint64_t magnitude)
{
    return magnitude == 0 ? 0u : 64u - (uint32_t)__builtin_clzll(magnitude);
}

// An enum's integer type without a fixed one, from its least and greatest enumerator values (both include 0), as clang
// picks it (C23 6.7.2.2 and GNU): with a negative value, a signed type holding every value, the magnitude of the
// greatest value taking one more bit; without, the unsigned type that holds the greatest value. int and unsigned int
// are the 32-bit ones, long the 64-bit.
static uint32_t tape_cc_enum_underlying(int64_t lowest, int64_t greatest)
{
    const uint32_t positive_bits = tape_cc_magnitude_bits((uint64_t)greatest);
    uint32_t type = positive_bits <= 32u ? BUSTER_TAPE_T_UINT : BUSTER_TAPE_T_ULONG;
    if (lowest < 0)
    {
        const uint32_t negative_bits = tape_cc_magnitude_bits((uint64_t)(-(lowest + 1))) + 1u;
        const uint32_t bits = positive_bits + 1u > negative_bits ? positive_bits + 1u : negative_bits;
        type = bits <= 32u ? BUSTER_TAPE_T_INT : BUSTER_TAPE_T_LONG;
    }
    return type;
}

// An enum's body after its `{`: its enumerators bound, the `}` taken. Returns the enum's type. `*out_of_int` says whether
// an enumerator leaves int, so that every enumerator takes the enum's type (clang's rule).
// Whether a name's binding was made in the innermost block (c_tape_cc.c).
static __attribute__((noinline, cold)) bool tape_cc_binding_in_block(const TapeCC* cc, uint32_t name);

static uint32_t tape_cc_enum_body(TapeCC* cc, bool* out_of_int)
{
    int64_t next = 0;
    int64_t lowest = 0;
    int64_t greatest = 0;
    bool implicit_past = false;
    // An enumerator past INT64_MAX, an unsigned constant's or one counted on from it (linux/perf_event.h's
    // `(__u64)-32`, #4252): clang's enum is unsigned long, where no enumerator is negative. `counting` says the one
    // just read is (its bits are negative here: not the least and greatest values, which are the others').
    bool past = false;
    bool counting = false;
    bool any = false;
    bool running = true;
    while (running)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_RBRACE)
        {
            // An enum without an enumerator is clang's error (#4332).
            if (__builtin_expect(!any, 0))
            {
                tape_cc_bail(cc, "an enum without an enumerator");
            }
            cc->pos += 1;
            running = false;
        }
        else if (kind != TAPE_IDENT)
        {
            tape_cc_bail(cc, "expected an enumerator");
            running = false;
        }
        else
        {
            const uint32_t ident = cc->data[cc->pos];
            cc->pos += 1;
            any = true;
            TapeAttributes ignored = { 0 };
            tape_cc_attributes(cc, &ignored);
            // A name a file-scope declaration already has, an enumerator's among them, or a mode on an enumerator:
            // clang's errors (#3820). A block's enumerator may shadow an outer name, but not one of its own block's,
            // a parameter's in a function's outermost block among them (#4713).
            if (__builtin_expect((cc->bindings[ident].kind != TAPE_VALUE_NONE && (cc->scope_depth == 0 || tape_cc_binding_in_block(cc, ident))) ||
                                     (ignored.mode | (ignored.flags & BUSTER_TAPE_ATTR_DEPRECATED)) != 0, 0))
            {
                // (A deprecated one leaves where it is declared: wider than clang, which speaks where it is used.)
                tape_cc_bail(cc, "an enumerator that redefines a name, or one with a mode or deprecated");
            }
            if (tape_cc_accept(cc, TAPE_ASSIGN))
            {
                TapeConst value;
                (void)tape_cc_const_int(cc, &value);
                next = value.value;
                counting = value.is_unsigned && next < 0;
            }
            else if (implicit_past)
            {
                // (Counted past INT64_MAX or UINT64_MAX: clang's -Wenum-too-large.)
                tape_cc_bail(cc, "an enumerator past INT64_MAX");
            }
            past = past || counting;
            lowest = !counting && next < lowest ? next : lowest;
            greatest = !counting && next > greatest ? next : greatest;
            *out_of_int = *out_of_int || counting || next < -0x80000000ll || next > 0x7fffffffll;
            // An enumerator's type is its enum's enumerators' type (TapeCC.enum_constant), which tape_cc_enum_retype
            // gives the enum's integer type once the body is read when a value leaves int.
            const uint32_t type = cc->enum_constant != 0 ? cc->enum_constant : BUSTER_TAPE_T_INT;
            tape_cc_bind(cc, ident, (TapeValue){ .type = type, .kind = TAPE_VALUE_IMM, .imm = next });
            // (Each enum's values together, for -Wswitch: tape_cc_switch_enum_check.)
            if (cc->enum_constant != 0)
            {
                tape_cc_enum_value(cc, next);
            }
#if BUSTER_TAPE_DWARF
            tape_dwarf_enumerator(cc, cc->dwarf->enum_open, ident, next);
#endif
            implicit_past = next == (counting ? -1 : INT64_MAX);
            next = (int64_t)((uint64_t)next + 1u);
            if (!tape_cc_accept(cc, TAPE_COMMA) && tape_cc_peek(cc, 0) != TAPE_RBRACE)
            {
                tape_cc_bail(cc, "expected , or } after an enumerator");
                running = false;
            }
        }
    }
    // (A negative enumerator with one past INT64_MAX: clang's -Wenum-too-large.)
    if (__builtin_expect(past && lowest < 0, 0))
    {
        tape_cc_bail(cc, "an enum with an enumerator past INT64_MAX and a negative one");
    }
    return past ? BUSTER_TAPE_T_ULONG : tape_cc_enum_underlying(lowest, greatest);
}

// For a packed enum the enumerators may select a char or short. Use signed types if any is negative.
static __attribute__((noinline, cold)) uint32_t tape_cc_packed_enum_type(const int64_t* values, uint32_t count)
{
    __m512i low = _mm512_setzero_si512();
    __m512i high = _mm512_setzero_si512();
    for (uint32_t i = 0; i < count; i += 8u)
    {
        const uint32_t left = count - i;
        const __mmask8 mask = (__mmask8)((1u << (left < 8u ? left : 8u)) - 1u);
        const __m512i eight = _mm512_maskz_loadu_epi64(mask, values + i);
        low = _mm512_min_epi64(low, eight);
        high = _mm512_max_epi64(high, eight);
    }
    const int64_t min = _mm512_reduce_min_epi64(low);
    const int64_t max = _mm512_reduce_max_epi64(high);
    const uint32_t signed_type = min >= INT8_MIN && max <= INT8_MAX ? TAPE_BASIC_SCHAR : min >= INT16_MIN && max <= INT16_MAX ? TAPE_BASIC_SHORT :
                                 min >= INT32_MIN && max <= INT32_MAX ? TAPE_BASIC_INT : TAPE_BASIC_LONG;
    const uint32_t unsigned_type = max <= UINT8_MAX ? TAPE_BASIC_UCHAR : max <= UINT16_MAX ? TAPE_BASIC_USHORT : max <= UINT32_MAX ? TAPE_BASIC_UINT : TAPE_BASIC_ULONG;
    return BUSTER_TAPE_TYPE(min < 0 ? signed_type : unsigned_type);
}

// An enum's body and its types (BUSTER_TAPE_ENUM_FIRST up), out of tape_cc_specifiers' code (#3820): its enumerators'
// int, then its own, a copy of the integer type its values give it (`*underlying`). Its enumerators' values follow
// (`first` of its enumerators' entry, their count its own entry's), and its tag names it. (Inside tape_cc_specifiers,
// with the body inlined into it, the enums' types cost every declaration's compile on the 9700X.)
// An enum's enumerators take the enum's integer type once one of them leaves int (clang's rule, #4288): the copy of int
// the enumerators' entry is becomes a copy of `base`, keeping the enum's identity.
static __attribute__((noinline, cold)) void tape_cc_enum_retype(TapeCC* cc, uint32_t constant, uint32_t base)
{
    tape_cc_note_type_mutated(cc, constant >> BUSTER_TAPE_TYPE_SHIFT);
    TapeType* const entry = cc->types + (constant >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t identity = entry->count;
    *entry = cc->types[base >> BUSTER_TAPE_TYPE_SHIFT];
    entry->inner = tape_cc_unqualified(base);
    entry->count = identity;
    cc->type_classes[constant >> BUSTER_TAPE_TYPE_SHIFT] = cc->type_classes[base >> BUSTER_TAPE_TYPE_SHIFT];
}

static __attribute__((noinline)) uint32_t tape_cc_enum_definition(TapeCC* cc, uint32_t tag, TapeAttributes* attributes, uint32_t* underlying)
{
    const uint32_t outer_constant = cc->enum_constant;
    const uint32_t constant = tape_cc_enum_type_new(cc, BUSTER_TAPE_T_INT, 0);
    const uint32_t first = cc->enum_value_count;
    bool out_of_int = false;
    cc->enum_constant = constant;
    *underlying = tape_cc_enum_body(cc, &out_of_int);
    cc->enum_constant = outer_constant;
    tape_cc_attributes(cc, attributes);
    if (attributes->mode != 0)
    {
        tape_cc_bail(cc, "an enum with a mode attribute");
    }
    if (__builtin_expect((attributes->flags & BUSTER_TAPE_ATTR_MUST_USE) != 0, 0))
    {
        tape_cc_record_attributes(cc, attributes);
    }
    if ((attributes->flags & BUSTER_TAPE_ATTR_WEAK) != 0)
    {
        // clang's -Wignored-attributes (#4717), after the keyword or after the body.
        tape_cc_bail_warning(cc, "a weak attribute on a tag (-Wignored-attributes)");
    }
    const uint32_t count = cc->enum_value_count - first;
    // (An enum that is unsigned long already, as one past INT64_MAX is, whose values read as signed here, stays so.)
    // A packed enum's underlying type is the smallest that fits its enumerators, and -fshort-enums' is (#4251).
    if (((attributes->flags & BUSTER_TAPE_ATTR_PACKED) != 0 || cc->request->short_enums) && count != 0 && cc->bail == NULL && *underlying != BUSTER_TAPE_T_ULONG)
    {
        *underlying = tape_cc_packed_enum_type(cc->enum_values + first, count);
    }
    if (out_of_int && constant >= BUSTER_TAPE_ENUM_HANDLE)
    {
        tape_cc_enum_retype(cc, constant, *underlying);
    }
    const uint32_t type = tape_cc_enum_type_new(cc, *underlying, constant >> BUSTER_TAPE_TYPE_SHIFT);
    if (constant >= BUSTER_TAPE_ENUM_HANDLE && type >= BUSTER_TAPE_ENUM_HANDLE)
    {
        cc->types[constant >> BUSTER_TAPE_TYPE_SHIFT].first = first;
        cc->types[constant >> BUSTER_TAPE_TYPE_SHIFT].tag = tag;
        TapeType* const entry = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        entry->first = count;
        entry->tag = tag;
        if (attributes->aligned != 0)
        {
            entry->align = attributes->aligned;
        }
    }
    return type;
}

// Declaration specifiers at the current token, with the records and enums they define (records inside records on an
// explicit stack). False where no specifier was there. Kept out of line: callers try tape_cc_specifiers_single first,
// so ordinary declarations never pay for the 34 KB record staging frame or its ZMM memset vzerouppers (#3743).
static __attribute__((noinline)) bool tape_cc_specifiers(TapeCC* cc, TapeSpec* out)
{
    TapeRecordFrame frames[BUSTER_TAPE_RECORD_FRAMES];
    TapeMember stage[BUSTER_TAPE_RECORD_STAGE];
    uint16_t stage_alignments[BUSTER_TAPE_RECORD_STAGE];
#if BUSTER_TAPE_DWARF
    _Static_assert(BUSTER_TAPE_DWARF_NEST >= BUSTER_TAPE_RECORD_FRAMES, "a record's entry holds the entries of the types its body defines");
    uint64_t stage_places[BUSTER_TAPE_RECORD_STAGE];
#endif
    uint32_t staged = 0;
    uint32_t depth = 0;            // open record definitions
    uint32_t defined = 0;          // the record whose body closed last: a member declaration's own (#4685)
    TapeSpec spec;
    memset(&spec, 0, sizeof(spec));
    bool any = false;
    bool running = true;
    while (running && cc->bail == NULL)
    {
        const TapeSpecStep step = tape_cc_spec_token(cc, &spec);
        if (step == TAPE_SPEC_TAKEN)
        {
            any = true;
        }
        else if (step == TAPE_SPEC_ATTRIBUTE)
        {
            tape_cc_attributes(cc, &spec.attributes);
            any = true;
        }
        else if (step == TAPE_SPEC_ENUM)
        {
#if BUSTER_TAPE_DWARF
            uint64_t place = tape_dwarf_place(cc, cc->pos);
#endif
            cc->pos += 1;
            any = true;
            TapeAttributes attributes = { 0 };
            tape_cc_attributes(cc, &attributes);
            if (__builtin_expect((attributes.flags & BUSTER_TAPE_ATTR_ALIGNAS) != 0, 0))
            {
                // `enum _Alignas(8) E`, as a record's (#4711).
                tape_cc_bail(cc, "_Alignas between a record's keyword and its tag");
            }
            if (__builtin_expect((attributes.flags & BUSTER_TAPE_ATTR_MUST_USE) != 0, 0))
            {
                tape_cc_record_attributes(cc, &attributes);
            }
            uint32_t tag = 0;
            if (tape_cc_peek(cc, 0) == TAPE_IDENT)
            {
                tag = cc->data[cc->pos];
#if BUSTER_TAPE_DWARF
                place = tape_dwarf_place(cc, cc->pos);
#endif
                cc->pos += 1;
            }
            uint32_t type = tag != 0 && cc->tags[tag] != 0 ? cc->tags[tag] : BUSTER_TAPE_T_UINT;
#if BUSTER_TAPE_DWARF
            spec.sugar = tag != 0 && cc->tags[tag] != 0 ? tape_dwarf_tag_enum(cc->dwarf, tag) : 0u;
#endif
            // A tag of a record, an enum defined again (even in an inner scope, which could shadow it), and one not
            // yet defined (an incomplete type) leave the path (#3820), but for an enum declared at file scope before
            // its definition (tape_cc_enum_forward).
            const bool body = tape_cc_peek(cc, 0) == TAPE_LBRACE;
            uint32_t forward = 0;
            if (tag != 0 && (body ? cc->tags[tag] != 0 : (cc->tags[tag] == 0 || tape_cc_class(cc, cc->tags[tag]) == TAPE_CLASS_RECORD)))
            {
                forward = tape_cc_enum_forward(cc, tag, body);
                type = body ? type : forward;
            }
            if (tape_cc_accept(cc, TAPE_LBRACE))
            {
                if (forward != 0)
                {
                    const TapeType* const previous = cc->types + (forward >> BUSTER_TAPE_TYPE_SHIFT);
                    if ((previous->flags & BUSTER_TAPE_TYPE_PACKED) != 0)
                    {
                        attributes.flags |= BUSTER_TAPE_ATTR_PACKED;
                    }
                    if (previous->first > attributes.aligned)
                    {
                        attributes.aligned = previous->first;
                    }
                }
#if BUSTER_TAPE_DWARF
                const uint32_t defined = tape_dwarf_enum_begin(cc, tag, place);
                cc->dwarf->enum_open = defined;
#endif
                uint32_t underlying = BUSTER_TAPE_T_UINT;
                type = tape_cc_enum_definition(cc, tag, &attributes, &underlying);
                if (tag != 0)
                {
                    tape_cc_bind_tag(cc, tag, type);
                }
#if BUSTER_TAPE_DWARF
                spec.sugar = tape_dwarf_enum_end(cc, defined, underlying);
                spec.sugar = (spec.sugar & BUSTER_TAPE_DTYPE_SUGAR) != 0 ? spec.sugar : 0u;
                if (tag != 0)
                {
                    tape_dwarf_tag_enum_set(cc->dwarf, tag, spec.sugar);
                }
                else if (depth != 0 && defined != 0)
                {
                    // Without a tag, in a member's declaration: its entry is that record's child.
                    tape_dwarf_owned(cc->dwarf, frames[depth - 1u].type >> BUSTER_TAPE_TYPE_SHIFT, &cc->dwarf->enums[defined].owner);
                }
                const uint32_t forward_sugar = spec.sugar;
#else
                const uint32_t forward_sugar = 0;
#endif
                if (__builtin_expect(forward != 0, 0))
                {
                    tape_cc_enum_complete(cc, forward, type, forward_sugar);
                }
            }
            else if (tag == 0)
            {
                tape_cc_bail(cc, "an enum without a tag or a body");
            }
            else if (attributes.mode != 0)
            {
                tape_cc_bail(cc, "an enum with a mode attribute");
            }
            else if (attributes.aligned != 0 || (attributes.flags & BUSTER_TAPE_ATTR_PACKED) != 0)
            {
                // A forward tag's placeholder keeps layout attributes until its definition.
                TapeType* const pending = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
                if ((pending->flags & BUSTER_TAPE_TYPE_COMPLETE) == 0)
                {
                    tape_cc_note_type_mutated(cc, type >> BUSTER_TAPE_TYPE_SHIFT);
                    pending->flags |= (attributes.flags & BUSTER_TAPE_ATTR_PACKED) != 0 ? BUSTER_TAPE_TYPE_PACKED : 0u;
                    if (attributes.aligned > pending->first)
                    {
                        pending->first = attributes.aligned;
                    }
                }
                else
                {
                    tape_cc_bail(cc, "a layout attribute after an enum's definition");
                }
            }
            spec.flags |= (uint8_t)(tag != 0 ? BUSTER_TAPE_SPEC_TAGGED : BUSTER_TAPE_SPEC_ENUMERATORS);
            // An enum after another tag or a typedef's name (`struct S {..} enum E {..}`): clang's error (#4706).
            BUSTER_TAPE_SPEC_REPEAT(&spec, (spec.bits & BUSTER_TAPE_SPEC_OTHER) != 0);
            spec.bits |= BUSTER_TAPE_SPEC_OTHER;
            spec.type = type;
            if (__builtin_expect((attributes.flags & (BUSTER_TAPE_ATTR_DEPRECATED | BUSTER_TAPE_ATTR_PLACED)) != 0, 0))
            {
                tape_cc_bail_warning(cc, "a deprecated tag (-Wdeprecated-declarations), or one with a section or a constructor attribute");
            }
        }
        else if (step == TAPE_SPEC_RECORD)
        {
            const bool is_union = tape_cc_peek(cc, 0) == TAPE_KW_UNION;
#if BUSTER_TAPE_DWARF
            uint64_t place = tape_dwarf_place(cc, cc->pos);
#endif
            cc->pos += 1;
            any = true;
            TapeAttributes attributes = { 0 };
            tape_cc_attributes(cc, &attributes);
            // (A union's transparent_union is its definition's, below: c_tape_transparent.c, #4243.)
            const uint32_t transparent = is_union ? attributes.flags & BUSTER_TAPE_ATTR_TRANSPARENT : 0u;
            attributes.flags &= ~transparent;
            if (__builtin_expect(((attributes.flags & (BUSTER_TAPE_ATTR_TRANSPARENT | BUSTER_TAPE_ATTR_DEPRECATED | BUSTER_TAPE_ATTR_REFUSED | BUSTER_TAPE_ATTR_FLATTEN | BUSTER_TAPE_ATTR_PLACED | BUSTER_TAPE_ATTR_ALIGNAS | BUSTER_TAPE_ATTR_MUST_USE | BUSTER_TAPE_ATTR_WEAK)) | (attributes.mode & 0xffu)) != 0, 0))
            {
                tape_cc_record_attributes(cc, &attributes);
                if ((attributes.flags & BUSTER_TAPE_ATTR_ALIGNAS) != 0)
                {
                    // `struct _Alignas(8) S`: _Alignas isn't an attribute, and clang reads an anonymous struct (#4711).
                    tape_cc_bail(cc, "_Alignas between a record's keyword and its tag");
                }
            }
            uint32_t tag = 0;
            if (tape_cc_peek(cc, 0) == TAPE_IDENT)
            {
                tag = cc->data[cc->pos];
#if BUSTER_TAPE_DWARF
                place = tape_dwarf_place(cc, cc->pos);
#endif
                cc->pos += 1;
            }
            if (tape_cc_peek(cc, 0) == TAPE_LBRACE)
            {
                cc->pos += 1;
                uint32_t type;
                if (tag != 0)
                {
                    type = tape_cc_record_tag(cc, tag, is_union, true);
                    if ((cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_COMPLETE) != 0)
                    {
                        tape_cc_bail(cc, "a record defined twice");
                    }
                }
                else
                {
                    type = tape_cc_type_new(cc, (TapeType){ .kind = (uint8_t)(is_union ? TAPE_TYPE_UNION : TAPE_TYPE_STRUCT), .abi = BUSTER_TAPE_ABI_MEMORY, .align = 1 }, TAPE_CLASS_RECORD);
                }
                if (depth >= BUSTER_TAPE_RECORD_FRAMES)
                {
                    tape_cc_bail(cc, "records nested too deep for the path");
                }
                else
                {
                    TapeRecordFrame* const f = frames + depth;
                    memset(f, 0, sizeof(*f));
                    f->type = type;
                    f->stage_base = staged;
#if BUSTER_TAPE_DWARF
                    cc->dwarf->type_places[type >> BUSTER_TAPE_TYPE_SHIFT] = place;
                    if (tag == 0 && depth != 0)
                    {
                        // Without a tag, in a member's declaration: its entry is that record's child.
                        tape_dwarf_owned(cc->dwarf, frames[depth - 1u].type >> BUSTER_TAPE_TYPE_SHIFT, &cc->dwarf->owners[type >> BUSTER_TAPE_TYPE_SHIFT]);
                    }
#endif
                    f->align = 1;
                    f->declared_align = attributes.aligned;
                    f->is_union = (uint8_t)is_union;
                    f->transparent = (uint8_t)(transparent != 0);
                    f->packed = (uint8_t)((attributes.flags & BUSTER_TAPE_ATTR_PACKED) != 0 || cc->pack == 1u);
                    f->max_align = (uint8_t)(cc->pack > 1u ? cc->pack : 0u);
                    f->outer = spec;
                    depth += 1;
                    memset(&spec, 0, sizeof(spec));
                    // (Nothing taken yet for the body's first member, as after each member's `;`.)
                    any = false;
                }
            }
            else if (tag == 0)
            {
                tape_cc_bail(cc, "a record without a tag or a body");
            }
            else if (__builtin_expect(transparent != 0, 0))
            {
                // (clang applies it to the union declared before, where the path doesn't follow it.)
                tape_cc_bail(cc, "a transparent_union attribute on a union's declaration without its body");
            }
            else
            {
                // `struct x;` alone declares the tag in this scope: a new, incomplete type in a block where an outer
                // scope has the tag (whether it declares is read before the tag's own bit is set, #4713).
                // (A tag after another type's specifier is clang's error, #4706.)
                BUSTER_TAPE_SPEC_REPEAT(&spec, (spec.bits & BUSTER_TAPE_SPEC_OTHER) != 0);
                const bool declares = depth == 0 && spec.bits == 0 && spec.storage == 0 && tape_cc_peek(cc, 0) == TAPE_SEMI;
                spec.flags |= BUSTER_TAPE_SPEC_TAGGED;
                spec.bits |= BUSTER_TAPE_SPEC_OTHER;
                spec.type = tape_cc_record_tag(cc, tag, is_union, declares);
            }
        }
        else if (depth == 0)
        {
            running = false;
        }
        else
        {
            // Inside a record's body: the specifiers of a member declaration ended (or the body does).
            TapeRecordFrame* const f = frames + depth - 1u;
            if (tape_cc_peek(cc, 0) == TAPE_RBRACE && spec.bits == 0)
            {
                cc->pos += 1;
                TapeAttributes attributes = { 0 };
                tape_cc_attributes(cc, &attributes);
                const uint32_t transparent = f->is_union ? (attributes.flags & BUSTER_TAPE_ATTR_TRANSPARENT) | (uint32_t)f->transparent : 0u;
                attributes.flags &= f->is_union ? ~(uint32_t)BUSTER_TAPE_ATTR_TRANSPARENT : ~0u;
                if (__builtin_expect(((attributes.flags & (BUSTER_TAPE_ATTR_TRANSPARENT | BUSTER_TAPE_ATTR_DEPRECATED | BUSTER_TAPE_ATTR_REFUSED | BUSTER_TAPE_ATTR_FLATTEN | BUSTER_TAPE_ATTR_PLACED | BUSTER_TAPE_ATTR_ALIGNAS | BUSTER_TAPE_ATTR_MUST_USE | BUSTER_TAPE_ATTR_WEAK)) | (attributes.mode & 0xffu)) != 0, 0))
                {
                    tape_cc_record_attributes(cc, &attributes);
                    if ((attributes.flags & BUSTER_TAPE_ATTR_ALIGNAS) != 0)
                    {
                        // `struct S {..} _Alignas(8) s`: clang's error, "expected ';' after struct" (#4711).
                        tape_cc_bail(cc, "_Alignas right after a record's body");
                    }
                }
                if ((attributes.flags & BUSTER_TAPE_ATTR_PACKED) != 0 && !f->packed)
                {
                    if (f->max_align != 0)
                    {
                        tape_cc_bail(cc, "a packed attribute after a record's members under #pragma pack");
                    }
                    tape_cc_record_pack_after(cc, f, stage + f->stage_base, stage_alignments + f->stage_base, staged - f->stage_base);
                }
                const uint32_t declared_align = attributes.aligned > f->declared_align ? attributes.aligned : f->declared_align;
                if (declared_align > f->align)
                {
                    f->align = declared_align;
                }
                // The record is complete: its members leave the stage for the table.
                tape_cc_note_type_mutated(cc, f->type >> BUSTER_TAPE_TYPE_SHIFT);
                TapeType* const record = cc->types + (f->type >> BUSTER_TAPE_TYPE_SHIFT);
                const uint32_t count = staged - f->stage_base;
                const uint64_t bytes = f->is_union ? f->size : (f->bits + 7u) / 8u;
                const uint64_t size = (bytes + f->align - 1u) & ~(uint64_t)(f->align - 1u);
                if (size > 0x7fffffffu)
                {
                    tape_cc_bail(cc, "a record too large for the path");
                }
                else if (f->bitfield_active)
                {
                    tape_cc_bitfield_run_end(cc, f, stage, staged, f->bits, size);
                }
                else if (f->is_union && f->has_bitfield)
                {
                    // A union's alternatives overlap intentionally; each bit-field has its own storage unit.
                    for (uint32_t m = f->stage_base; m < staged; m += 1)
                    {
                        if (tape_cc_class(cc, stage[m].type) == TAPE_CLASS_BITFIELD)
                        {
                            const TapeType* const field = cc->types + (stage[m].type >> BUSTER_TAPE_TYPE_SHIFT);
                            tape_cc_bitfield_units(cc, f->type >> BUSTER_TAPE_TYPE_SHIFT, stage + m, 1, 0, field->bit_width, size);
                        }
                    }
                }
                if (cc->member_count + count > cc->member_capacity)
                {
                    tape_cc_bail(cc, "the member table is full");
                }
                else
                {
                    memcpy(cc->members + cc->member_count, stage + f->stage_base, (uint64_t)count * sizeof(TapeMember));
#if BUSTER_TAPE_DWARF
                    memcpy(cc->dwarf->member_places + cc->member_count, stage_places + f->stage_base, (uint64_t)count * 8u);
#endif
                    record->first = cc->member_count;
                    record->count = count;
                    cc->member_count += count;
                }
                record->size = (uint32_t)size;
                record->align = f->align;
                if (__builtin_expect(f->packed != 0 || f->max_align != 0 || f->has_underaligned_check != 0, 0))
                {
                    tape_cc_member_mark_underaligned(cc, f->type >> BUSTER_TAPE_TYPE_SHIFT, f->align, stage + f->stage_base, count);
                }
                // (A struct whose last member is a flexible array, or a struct that ends with one, is marked FLEXIBLE.)
                const uint32_t last = count != 0 ? stage[f->stage_base + count - 1u].type : 0u;
                const bool flexible = !f->is_union && count != 0 && (last & BUSTER_TAPE_TYPE_DEPTH) == 0 &&
                                      (BUSTER_TAPE_CLASS_BIT(tape_cc_class(cc, last)) & (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_ARRAY) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_RECORD))) != 0 &&
                                      (cc->types[last >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0;
                record->flags |= BUSTER_TAPE_TYPE_COMPLETE | (f->packed ? BUSTER_TAPE_TYPE_PACKED : 0) | (flexible ? BUSTER_TAPE_TYPE_FLEXIBLE : 0);
                if (count == 0)
                {
                    BUSTER_TAPE_WALL_PEDANTIC(cc, "an empty record (-Wgnu-empty-struct)");
                }
                cc->packed_records += (uint32_t)(f->packed && !cc->request->quiet);
                record->qualified = f->qualified;
                // A record with a flexible array member (a union's too), or a struct that ends with such a struct, is
                // memory's as clang classes it (hasFlexibleArrayMember, #4695), whatever its other members. A record of no bytes has no
                // class (#4694): no register, no stack, no result's address, as clang's empty record has none.
                record->abi = f->memory || size > 16u || flexible || f->flexible ? BUSTER_TAPE_ABI_MEMORY : f->abi;
                if (size == 16u && f->memory && !flexible && !f->flexible && cc->bail == NULL)
                {
                    // Memory's by a member: by a long double, perhaps, which the ABI doesn't class so, or a __float128.
                    uint8_t x87_flags = 0;
                    record->abi = tape_cc_record_x87(cc, cc->members + record->first, record->count, f->packed != 0 || f->max_align != 0, &x87_flags);
                    record->flags |= x87_flags;
                }
                if (__builtin_expect(transparent != 0, 0) && cc->bail == NULL)
                {
                    tape_cc_transparent_mark(cc, f->type);
                }
                staged = f->stage_base;
                spec = f->outer;
                // A definition after another tag or a typedef's name (`struct S {..} struct T {..}`): clang's error (#4706).
                BUSTER_TAPE_SPEC_REPEAT(&spec, (spec.bits & BUSTER_TAPE_SPEC_OTHER) != 0);
                spec.bits |= BUSTER_TAPE_SPEC_OTHER;
                spec.type = f->type;
                defined = f->type;
                spec.flags = (uint8_t)((spec.flags & ~(BUSTER_TAPE_SPEC_TAGGED | BUSTER_TAPE_SPEC_ENUMERATORS)) | (cc->types[f->type >> BUSTER_TAPE_TYPE_SHIFT].tag != 0 ? BUSTER_TAPE_SPEC_TAGGED : 0u));
                any = true;
                depth -= 1;
            }
            else if (tape_cc_peek(cc, 0) == TAPE_SEMI && !any)
            {
                // A `;` alone among the members: GNU C's empty member declaration, which clang takes quietly (#3820).
                // (After __extension__ or an attribute it's clang's error, as a static assertion there is.)
                cc->pos += 1;
            }
            else if (tape_cc_peek(cc, 0) == TAPE_KW_STATIC_ASSERT && !any)
            {
                // A static assertion among the members (C11's member declaration, #3820).
                tape_cc_member_assertion(cc);
            }
            else if (!any || (spec.bits == 0 && spec.flags == 0 && spec.storage == 0))
            {
                tape_cc_bail(cc, "expected a member declaration");
            }
            else
            {
                // A member has no storage class, _Thread_local or function specifier: clang's errors (#4343).
                if (__builtin_expect(spec.storage != TAPE_STORAGE_NONE || (spec.flags & BUSTER_TAPE_SPEC_THREAD) != 0 || tape_cc_function_specified(&spec), 0))
                {
                    tape_cc_bail(cc, "a member with a storage class or a function specifier");
                }
                // The member declaration's declarators. A const member's handle is const, as a declaration's is
                // (tape_cc_specifiers_end): an assignment of it, and a pointer's conversion dropping its pointee's
                // const, are checked by it (#3820).
                // (Qualifiers without a type's specifier, `const a;`, are implicit int, an error from C99: the
                // specifiers' end says so where a specifier was read, #4708.)
                spec.any = 1;
                const uint32_t unqualified = tape_cc_spec_type(cc, &spec);
                const uint32_t member_base = tape_cc_qualify(cc, unqualified, BUSTER_TAPE_SPEC_QUALIFIERS(spec.flags));
                // (const on a pointer's typedef, or a typedef of a pointer const itself: the member is a pointer const itself.)
                const uint32_t spec_own_const = (uint32_t)(spec.own_const != 0) | ((uint32_t)((spec.flags & BUSTER_TAPE_SPEC_CONST) != 0) & (uint32_t)((unqualified & BUSTER_TAPE_TYPE_DEPTH) != 0));
#if BUSTER_TAPE_DWARF
                // (Its type as spelled has every qualifier.)
                spec.dtype = tape_dwarf_spec(cc, unqualified, spec.sugar, BUSTER_TAPE_SPEC_QUALIFIERS(spec.flags));
#endif
                bool declaring = true;
                bool anonymous_member = false;
                if (tape_cc_peek(cc, 0) == TAPE_SEMI)
                {
                    // No declarator: an anonymous record's members are this record's, and an untagged enum declares
                    // its constants. Anything else declares nothing, a tagged record's or enum's definition too
                    // (-Wmissing-declarations, #3820), and a typedef's name for an untagged record: the record must be
                    // defined in this declaration (its body the last to close), as clang asks without -fms-extensions
                    // (#4685).
                    const bool anonymous = tape_cc_class(cc, member_base) == TAPE_CLASS_RECORD && cc->types[member_base >> BUSTER_TAPE_TYPE_SHIFT].tag == 0 &&
                                           (member_base & BUSTER_TAPE_TYPE_DEPTH) == 0 && (member_base >> BUSTER_TAPE_TYPE_SHIFT) == (defined >> BUSTER_TAPE_TYPE_SHIFT);
                    if (!anonymous)
                    {
                        if ((spec.flags & BUSTER_TAPE_SPEC_ENUMERATORS) == 0)
                        {
                            tape_cc_bail(cc, "a member declaration that declares nothing");
                        }
                        declaring = false;
                    }
                    anonymous_member = anonymous;
                }
                while (declaring && cc->bail == NULL)
                {
                    // A flexible array member is a struct's last (#3820); a union's members may follow it. A struct that
                    // ends with one (its record's FLEXIBLE mark) before another member is
                    // -Wgnu-variable-sized-type-not-at-end's.
                    if (!f->is_union && staged > f->stage_base &&
                        (BUSTER_TAPE_CLASS_BIT(tape_cc_class(cc, stage[staged - 1u].type)) & (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_ARRAY) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_RECORD))) != 0 &&
                        (cc->types[stage[staged - 1u].type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0)
                    {
                        tape_cc_bail(cc, "a member after a flexible array member, or after a struct that ends with one");
                    }
                    TapeDeclarator declarator = { .type = member_base };
#if BUSTER_TAPE_DWARF
                    declarator.dtype = spec.dtype;
                    declarator.place = tape_dwarf_place(cc, cc->pos);
#endif
                    if (tape_cc_peek(cc, 0) != TAPE_COLON && tape_cc_peek(cc, 0) != TAPE_SEMI)
                    {
                        tape_cc_declarator(cc, member_base, &declarator);
                    }
                    // A declarator without a name is a bit-field's, or an anonymous record's alone: `int a, ;`,
                    // `int , b;`, `int *;` are clang's "expected member name" (#4708).
                    if (__builtin_expect(declarator.name == 0 && !anonymous_member && tape_cc_peek(cc, 0) != TAPE_COLON, 0))
                    {
                        tape_cc_bail(cc, "a member declarator without a name");
                    }
                    uint32_t type = declarator.type;
                    const uint32_t cls = tape_cc_class(cc, type);
                    uint32_t align = f->packed ? 1u : tape_cc_align(cc, type);
                    const uint32_t explicit_align = declarator.attributes.aligned > spec.attributes.aligned ? declarator.attributes.aligned : spec.attributes.aligned;
                    if (__builtin_expect(((declarator.attributes.flags | spec.attributes.flags) & BUSTER_TAPE_ATTR_ALIGNAS) != 0, 0) && cls != TAPE_CLASS_FUNCTION &&
                        explicit_align != 0 && explicit_align < tape_cc_align(cc, type))
                    {
                        // _Alignas cannot lower a member's alignment below its type's: clang's error (#4330).
                        tape_cc_bail(cc, "_Alignas asking less than the type's alignment");
                    }
                    const uint32_t wanted = cc->pack == 1u ? 1u : explicit_align;
                    if (wanted > align)
                    {
                        align = wanted;
                    }
                    // #pragma pack(N) caps the alignment, an aligned attribute's too, as clang's MaxFieldAlignment does
                    // (#4248); no warning reads such a member, so it keeps its type. Its bit-fields leave.
                    if (__builtin_expect(f->max_align != 0, 0))
                    {
                        align = align > f->max_align ? f->max_align : align;
                        if (tape_cc_peek(cc, 0) == TAPE_COLON)
                        {
                            tape_cc_bail(cc, "a bit-field in a record #pragma pack lays out with a packing but 1");
                        }
                    }
                    // A packed member's alignment is 1, or its aligned attribute's (#3820); its slot, as a packed record's
                    // members' are, is its packed view (tape_cc_packed_view). A packed bit-field or anonymous record leaves.
                    bool packed_member = f->packed != 0;
                    const uint32_t member_flags = declarator.attributes.flags | spec.attributes.flags;
                    if (__builtin_expect(((member_flags & (BUSTER_TAPE_ATTR_PACKED | BUSTER_TAPE_ATTR_SUBJECT)) | declarator.attributes.alias | spec.attributes.alias) != 0, 0))
                    {
                        if ((declarator.attributes.alias | spec.attributes.alias) != 0)
                        {
                            // A function's or a global variable's alone: clang's error (#4717).
                            tape_cc_bail(cc, "an alias attribute on something that isn't a function or a global variable");
                        }
                        // (An attribute clang takes on another kind of declaration alone, or a deprecated member,
                        // #4344: one test with packed's.)
                        if ((member_flags & BUSTER_TAPE_ATTR_SUBJECT) != 0 ||
                            tape_cc_rare(cc, &spec.attributes)->sentinel != 0 || tape_cc_rare(cc, &declarator.attributes)->sentinel != 0)
                        {
                            type = tape_cc_attribute_subject(cc, member_flags, type, TAPE_SUBJECT_MEMBER, false,
                                                            tape_cc_rare(cc, &spec.attributes)->sentinel != 0 ||
                                                                tape_cc_rare(cc, &declarator.attributes)->sentinel != 0);
                        }
                        if ((member_flags & BUSTER_TAPE_ATTR_PACKED) != 0)
                        {
                            align = wanted > 1u ? wanted : 1u;
                            packed_member = true;
                            if (tape_cc_peek(cc, 0) == TAPE_COLON || declarator.name == 0)
                            {
                                tape_cc_bail(cc, "a packed bit-field or anonymous member");
                            }
                        }
                    }
                    uint32_t offset = 0;
                    if (tape_cc_accept(cc, TAPE_COLON))
                    {
                        f->has_bitfield = 1;
                        const int64_t width = tape_cc_const_int_value(cc);
                        const uint32_t unit = tape_cc_size(cc, type);
                        // A _Bool's width is one bit (#4332).
                        const int64_t widest = cls == TAPE_CLASS_BOOL ? 1 : (int64_t)unit * 8;
                        // (A named bit-field of no width is clang's error, #3820.)
                        // (A bit-field of an aligned view's type is laid out by the view's alignment, #4329, which the
                        // path's storage units don't take.)
                        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128) || width < 0 || width > widest || (width == 0 && declarator.name != 0) ||
                            tape_cc_is_aligned_view(cc, type))
                        {
                            tape_cc_bail(cc, "a bit-field the path doesn't lay out, a named one of no width, or one of an aligned typedef's type");
                        }
                        else if (((declarator.attributes.flags | spec.attributes.flags) & BUSTER_TAPE_ATTR_ALIGNAS) != 0)
                        {
                            // _Alignas on a bit-field is clang's error (#4332).
                            tape_cc_bail(cc, "_Alignas on a bit-field");
                        }
                        else if (f->packed)
                        {
                            const uint64_t end = f->bits;
                            offset = tape_cc_packed_bitfield(cc, f, &type, (uint32_t)width, cls, declarator.name != 0);
                            if (width == 0 && f->bitfield_active)
                            {
                                tape_cc_bitfield_run_end(cc, f, stage, staged, end, f->bits / 8u);
                            }
                        }
                        else if (f->is_union)
                        {
                            // A union's member is at its start and is as long as the bytes its bits cover, as clang
                            // lays it out (#4349): an unnamed field gives its width's bytes, so `int : 0` none, and no
                            // alignment. A named one keeps its type's unit, which is also its alignment.
                            const uint32_t bytes = declarator.name != 0 ? unit : (uint32_t)((width + 7) / 8);
                            if (bytes > f->size)
                            {
                                f->size = bytes;
                            }
                            if (width != 0 && declarator.name != 0)
                            {
                                type = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_BITFIELD, .flags = (uint8_t)(BUSTER_TAPE_TYPE_COMPLETE | ((tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) || cls == TAPE_CLASS_I128) ? BUSTER_TAPE_TYPE_SIGNED : 0)),
                                                                        .bit_offset = 0, .bit_width = (uint8_t)width, .size = unit, .align = unit, .inner = type }, TAPE_CLASS_BITFIELD);
                            }
                        }
                        else
                        {
                            const uint64_t unit_bits = (uint64_t)unit * 8u;
                            if (width == 0)
                            {
                                const uint64_t end = f->bits;
                                f->bits = (f->bits + unit_bits - 1u) / unit_bits * unit_bits;
                                if (f->bitfield_active)
                                {
                                    tape_cc_bitfield_run_end(cc, f, stage, staged, end, f->bits / 8u);
                                }
                            }
                            else
                            {
                                if (f->bits / unit_bits != (f->bits + (uint64_t)width - 1u) / unit_bits)
                                {
                                    f->bits = (f->bits + unit_bits - 1u) / unit_bits * unit_bits;
                                }
                                offset = (uint32_t)(f->bits / unit_bits * unit);
                                if (declarator.name != 0)
                                {
                                    type = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_BITFIELD, .flags = (uint8_t)(BUSTER_TAPE_TYPE_COMPLETE | ((tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) || cls == TAPE_CLASS_I128) ? BUSTER_TAPE_TYPE_SIGNED : 0)),
                                                                            .bit_offset = (uint8_t)(f->bits - (uint64_t)offset * 8u), .bit_width = (uint8_t)width, .size = unit, .align = unit, .inner = type }, TAPE_CLASS_BITFIELD);
                                }
                                f->bits += (uint64_t)width;
                            }
                        }
                        if (width > 0 && !f->is_union && !f->bitfield_active && cc->bail == NULL)
                        {
                            f->bitfield_active = 1;
                            f->bitfield_first = staged;
                            f->bitfield_start = f->bits - (uint64_t)width;
                        }
                        if (width != 0 && declarator.name != 0 && cc->bail == NULL)
                        {
                            // The storage view keeps the declared field's qualifiers too: a volatile field of an
                            // ordinary record has the same access and assignment-result rules as a volatile record's.
                            type |= cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner & BUSTER_TAPE_TYPE_BASE_QUALIFIERS;
                            if (align > f->align)
                            {
                                f->align = align;
                            }
                            if (!f->packed)
                            {
                                (void)tape_cc_abi_merge(cc, &f->abi, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner, offset);
                            }
                        }
                    }
                    else
                    {
                        const bool flexible = cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0;
                        if (cls == TAPE_CLASS_FUNCTION || cls == TAPE_CLASS_VOID || (!flexible && !tape_cc_type_complete(cc, type)))
                        {
                            tape_cc_bail(cc, "a member of a type that has no objects");
                        }
                        const uint32_t size = tape_cc_size(cc, type);
                        f->flexible |= (uint8_t)flexible;
                        if (f->is_union)
                        {
                            if (size > f->size)
                            {
                                f->size = size;
                            }
                        }
                        else
                        {
                            const uint64_t bytes = (f->bits + 7u) / 8u;
                            offset = (uint32_t)((bytes + align - 1u) & ~(uint64_t)(align - 1u));
                            if (f->bitfield_active)
                            {
                                tape_cc_bitfield_run_end(cc, f, stage, staged, f->bits, offset);
                            }
                            f->bits = ((uint64_t)offset + size) * 8u;
                        }
                        if (align > f->align)
                        {
                            f->align = align;
                        }
                        // (A packed record, or one #pragma pack(N) lays out, is memory's where a member isn't at a
                        // multiple of its type's alignment, as clang classes it; one whose members all are keeps their
                        // classes. So is one with a member of an aligned view's type off its original's alignment,
                        // #4329. A long double makes its record memory's here: tape_cc_record_x87 looks again at the
                        // record's end.)
                        const bool off_view = __builtin_expect(tape_cc_is_aligned_view(cc, type), 0) && (offset & (tape_cc_view_natural_align(cc, type) - 1u)) != 0;
                        if (cls == TAPE_CLASS_UNSUPPORTED || ((packed_member || f->max_align != 0) && (offset & (tape_cc_align(cc, type) - 1u)) != 0) || off_view || !tape_cc_abi_merge(cc, &f->abi, type, offset))
                        {
                            f->memory = 1;
                        }
                    }
                    if (declarator.name == 0 && tape_cc_class(cc, type) == TAPE_CLASS_RECORD)
                    {
                        f->has_underaligned_check = 1u;
                        tape_cc_members_flatten(cc, f->type >> BUSTER_TAPE_TYPE_SHIFT, type, offset, packed_member, staged - f->stage_base);
                    }
                    else if (declarator.name != 0)
                    {
                        if (__builtin_expect(packed_member, 0))
                        {
                            f->has_underaligned_check = 1u;
                        }
                        tape_cc_member_insert(cc, f->type >> BUSTER_TAPE_TYPE_SHIFT, declarator.name, __builtin_expect(packed_member, 0) ? tape_cc_packed_view(cc, type) : type, offset, staged - f->stage_base);
                    }
                    if (staged >= BUSTER_TAPE_RECORD_STAGE)
                    {
                        tape_cc_bail(cc, "a record with too many members for the path");
                    }
                    else if (declarator.name != 0 || tape_cc_class(cc, type) == TAPE_CLASS_RECORD)
                    {
                        // A scalar's or a pointer's mark is its own const, without a branch; an array's, a record's and
                        // a bit-field's are looked for.
                        const uint32_t own = (uint32_t)(declarator.own_const != 0) | (spec_own_const & (uint32_t)(declarator.type == member_base));
                        const uint32_t base_class = cc->type_classes[type >> BUSTER_TAPE_TYPE_SHIFT];
                        const uint32_t walked = (uint32_t)((type & BUSTER_TAPE_TYPE_DEPTH) == 0) &
                                                (uint32_t)((BUSTER_TAPE_CLASS_BIT(base_class) & (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_ARRAY) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_RECORD) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITFIELD))) != 0);
                        f->qualified |= (uint8_t)((own | (uint32_t)((type & (BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST)) == BUSTER_TAPE_TYPE_CONST)) * (BUSTER_TAPE_RECORD_CONST_ASSIGN | BUSTER_TAPE_RECORD_CONST_INIT));
                        if (__builtin_expect(walked, 0))
                        {
                            f->qualified |= (uint8_t)tape_cc_member_qualified(cc, type, own != 0);
                        }
                        stage[staged] = (TapeMember){ .name = declarator.name, .type = type, .offset = offset };
                        stage_alignments[staged] = (uint16_t)explicit_align;
#if !BUSTER_TAPE_DWARF
                        // The typedef its specifiers named, in the record's spare word (c_tape_dump.c's spelling).
                        stage[staged].pad = spec.named;
#endif
#if BUSTER_TAPE_DWARF
                        // The member's type as spelled, where that says more than its handle (a bit-field's: than the
                        // type it was declared with), in the record's spare word.
                        stage[staged].pad = declarator.dtype != declarator.type ? declarator.dtype : 0u;
                        stage_places[staged] = declarator.place;
#endif
                        staged += 1;
                    }
                    declaring = tape_cc_accept(cc, TAPE_COMMA);
#if BUSTER_TAPE_DWARF
                    if (declaring)
                    {
                        // The next member's base as spelled is the declaration's: a bit-field's width may have read
                        // a type name since the specifiers.
                        cc->dwarf->spec_type = member_base;
                        cc->dwarf->spec_dtype = spec.dtype;
                    }
#endif
                }
                tape_cc_expect(cc, TAPE_SEMI, "expected ; after a member declaration");
                memset(&spec, 0, sizeof(spec));
                any = false;
            }
        }
    }
    spec.any = (uint8_t)any;
    (void)tape_cc_specifiers_end(cc, &spec);
    *out = spec;
    return any;
}

#endif
