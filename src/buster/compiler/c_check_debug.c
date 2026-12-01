// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Source rows for compiled C code's DWARF (#395): where each typed entry's code starts, after branch sizing, and the
// presumed line of its source token, which debug.c writes as each function's line program. Three passes, each a vector
// path; the first two leave what it can't take to an exact path:
//
// 1. Raw rows, in check_program_emit (check_debug_rows; check_debug_rows_scalar for an origin column): entry e's first record's offset
//    (Tier0Code.entry_records, through branch sizing's offsets) and its token (CheckProgramLowered.entry_tokens), kept
//    where entry e + 1's offset differs: an entry fused into its consumer starts no code of its own, so the last entry at
//    an offset is the one whose code starts there. Before them a row at offset 0 with the declaration's token, the
//    prologue's, unless the first entry's code starts there; after them the epilogue's, with the closing brace's. 16
//    entries at a time: a gather of their offsets, the next entry's by a lane shift, a compare and a compress.
// 2. Lines, in the driver (check_debug_lines; check_debug_line_scalar for the rows its span can't take): a row's token's presumed file and line as a
//    debugger shows its code: where its outermost macro expansion was invoked, or where it was written, after #line, as
//    the diagnostics place it (check_lazy_expansion_location, pp_line_of and the range's #line in force, which
//    pp_presumed scans for and check_debug_source indexes by range). A function's rows come from the tokens between its
//    declaration and its closing brace, whose places the vector path finds once (check_debug_span): a row whose output
//    token is between theirs and whose place is between theirs, in one file's range with no #line between them, takes
//    its history run, its macro chain and its line by searches 16 rows at a time over just the function's runs and
//    lines. The rest (a file the body includes, a #line inside it, a chain longer than BUSTER_CHECK_DEBUG_WALK) take the
//    exact path, row by row.
// 3. The rows kept (check_debug_keep): those in the function's file (debug.c's line
//    sequence has one) whose line differs from the kept row before's, and the row where the body starts, whatever its
//    line, which the unit marks (DebugFunction.prologue_end) for a debugger's breakpoint on the function.
//
// Pass 1 also resolves its events through the tier-neutral protocol (#1056, check_debug_rows_protocol): the declaration
// at (0, LEFT), each kept entry at its first record's RIGHT side and the epilogue's record side, over the records' exact
// starts and ends after branch sizing. The resolved rows must be the raw rows; a refusal or disagreement fails the -g
// emission as an internal backend error rather than publishing rows the protocol cannot justify.
//
// check_debug_build makes the driver's debug.c unit from them: a function per source body, named by its identifier, at
// its declaration's line, in a file table whose first file is the translation unit's, and the sections executable_write
// attaches (ExecutableOptions.debug), placing each function at its symbol's address, and object_build (-c's
// ObjectOptions.debug), relocating them against the functions' sections. Every vector load is masked to its column, and
// every store whole into the rows' slack (BUSTER_CHECK_DEBUG_SLACK).

// Room past a pass's rows for the vector paths' whole stores.
#define BUSTER_CHECK_DEBUG_SLACK 16
// A row without a file's place: no file, line 0.
#define BUSTER_CHECK_DEBUG_NO_FILE UINT32_MAX
// A file key from a #line's name: the directive's index after this bit (a PPFile's index otherwise).
#define BUSTER_CHECK_DEBUG_NAMED (1u << 31)
// The macro chain links the vector path follows before it leaves a row to the exact path.
#define BUSTER_CHECK_DEBUG_WALK 8

// The vector path gathers the history's records by 32-bit dword indices.
_Static_assert(sizeof(PPExpansion) % 4 == 0 && sizeof(PPSubstitution) % 4 == 0 && sizeof(PPGenerated) % 4 == 0, "the history's records are dwords");
_Static_assert((uint64_t)BUSTER_PP_MAX_HISTORY * (sizeof(PPExpansion) / 4) < INT32_MAX && (uint64_t)BUSTER_PP_MAX_HISTORY * (sizeof(PPGenerated) / 4) < INT32_MAX,
               "the history's dword indices fit a gather's");

// check_program_emit's raw rows, when its caller asks for them: each source body's, in body order (body b's are first[b]
// to first[b] + counts[b]), their offsets ascending, each less than the function's code's bytes (`sizes`), and where its
// body's code starts, after its prologue (`bodies`). From the emission's output arena, with BUSTER_CHECK_DEBUG_SLACK
// rows' room past `count`.
typedef struct CheckDebugValueSpan CheckDebugValueSpan;
struct CheckDebugValueSpan
{
    uint32_t begin;
    uint32_t end;
    uint32_t token;
    // 1 + the innermost expanded callee's instance (CheckDebugInline) whose code the span is, 0 for the function's own
    // (#2541 step 3): `token` is then the instance's outermost call's, where the function's scopes place its code.
    uint32_t inline_instance;
};

// An expanded callee's instance in a Tier 1 function's code under -g (#2541 step 3, EmittedInline): its callee's body,
// the instance it is nested in (UINT32_MAX for none, the function itself), the token of its call, which is the
// function's own or its parent's callee's, and that call's file in the unit and line where check_debug_build places it
// (`described`), whose DW_TAG_inlined_subroutine the values' producer writes.
typedef struct CheckDebugInline CheckDebugInline;
struct CheckDebugInline
{
    uint32_t body;
    uint32_t parent;
    uint32_t call_token;
    uint32_t call_file;
    uint32_t call_line;
    // Its callee's parameters' locals past the function's own (EmittedInline's, #2541): parameter p's location is local
    // `local + p`'s (CheckDebugBody.location_first).
    uint32_t local;
    uint32_t local_count;
    bool described;
};

// Final function-relative byte locations, grouped by source local through location_first[local..local + 1].
// These are separate from lexical source spans: a value's storage and its visibility must both cover a PC.
typedef struct CheckDebugLocation CheckDebugLocation;
struct CheckDebugLocation
{
    Tier0Home home;
    uint64_t value;
    uint32_t begin;
    uint32_t end;
    uint8_t value_bytes;
};

typedef struct CheckDebugBody CheckDebugBody;
struct CheckDebugBody
{
    const CheckDebugBinding* bindings;
    const Tier0Home* homes;
    const uint8_t* classes;
    const CheckDebugValueSpan* spans;
    const CheckDebugLocation* locations;
    const uint32_t* location_first;
    uint32_t local_count;
    uint32_t span_count;
    uint32_t location_count;
    CheckDebugInline* inlines;
    uint32_t inline_count;
};

typedef struct CheckProgramRows CheckProgramRows;
struct CheckProgramRows
{
    const Link* link;
    CheckDebugBody* values;
    uint32_t* offsets;
    uint32_t* tokens;
    uint32_t* first;
    uint32_t* counts;
    uint32_t* sizes;
    uint32_t* bodies;
    // Per body, whether it has no code (#2541: a dead function, CheckTier1Inline.dead): no line rows, no address, no
    // DW_TAG_subprogram of its own, only the abstract instance its expansions refer to. Null for none.
    const uint8_t* dead;
    uint32_t count;
    uint32_t capacity;
};

// An event's token: its origin's entry's (the event's own entry without an origin column: Tier 0's, an event per typed
// entry), or for generated code (BUSTER_EMISSION_NO_ORIGIN) the declaration's, whose line a debugger then shows for it:
// the rows' line program has no line 0 (EmittedCode's source events, #1056).
static uint32_t check_debug_origin_token(const uint32_t* origins, const uint32_t* entry_tokens, uint32_t e, uint32_t declaration)
{
    const uint32_t origin = origins != 0 ? origins[e] : e;
    return origin != BUSTER_EMISSION_NO_ORIGIN ? entry_tokens[origin] : declaration;
}

// A function's raw rows from its source events (EmittedCode's: `entry_count` of them, event e at the start of record
// entry_records[e], entry_records one more: the epilogue's first record, and each one's origin, `origins`, or the event's
// own entry without them) and branch sizing's offsets (by record, the record count's the function's length), into
// row_offsets and row_tokens (room for entry_count + 2, and the slack). Returns how many.
static uint32_t check_debug_rows_scalar(const uint32_t* entry_records, const uint32_t* origins, const uint32_t* entry_tokens, uint32_t entry_count,
                                        const uint32_t* offsets, uint32_t length, uint32_t declaration, uint32_t closing, uint32_t* row_offsets,
                                        uint32_t* row_tokens)
{
    row_offsets[0] = 0;
    row_tokens[0] = declaration;
    uint32_t count = offsets[entry_records[0]] != 0 ? 1 : 0;
    for (uint32_t e = 0; e < entry_count; e += 1)
    {
        const uint32_t offset = offsets[entry_records[e]];
        row_offsets[count] = offset;
        row_tokens[count] = check_debug_origin_token(origins, entry_tokens, e, declaration);
        count += offset != offsets[entry_records[e + 1]] ? 1 : 0;
    }
    const uint32_t epilogue = offsets[entry_records[entry_count]];
    row_offsets[count] = epilogue;
    row_tokens[count] = closing;
    count += epilogue < length ? 1 : 0;
    return count;
}

// The same, 16 entries at a time, for events without an origin column (Tier 0's): check_debug_rows_scalar's twin.
static uint32_t check_debug_rows_vector(const uint32_t* entry_records, const uint32_t* entry_tokens, uint32_t entry_count, const uint32_t* offsets,
                                        uint32_t length, uint32_t declaration, uint32_t closing, uint32_t* row_offsets, uint32_t* row_tokens)
{
    row_offsets[0] = 0;
    row_tokens[0] = declaration;
    uint32_t count = offsets[entry_records[0]] != 0 ? 1 : 0;
    for (uint32_t e = 0; e < entry_count; e += 16)
    {
        const uint32_t take = entry_count - e < 16 ? entry_count - e : 16;
        const __mmask16 valid = (__mmask16)_bzhi_u32(0xffff, take);
        const __m512i records = _mm512_maskz_loadu_epi32(valid, entry_records + e);
        const __m512i here = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), valid, records, offsets, 4);
        // The next entry's offset: the next lane's, and the block's last entry's the entry after it's (the epilogue's
        // after the function's last).
        const __m512i after = _mm512_set1_epi32((int)offsets[entry_records[e + take]]);
        const __m512i next = _mm512_mask_mov_epi32(_mm512_alignr_epi32(after, here, 1), (__mmask16)(1u << (take - 1)), after);
        const __mmask16 keep = _mm512_mask_cmpneq_epu32_mask(valid, here, next);
        const __m512i tokens = _mm512_maskz_loadu_epi32(valid, entry_tokens + e);
        _mm512_storeu_si512(row_offsets + count, _mm512_maskz_compress_epi32(keep, here));
        _mm512_storeu_si512(row_tokens + count, _mm512_maskz_compress_epi32(keep, tokens));
        count += (uint32_t)__builtin_popcount(keep);
    }
    const uint32_t epilogue = offsets[entry_records[entry_count]];
    row_offsets[count] = epilogue;
    row_tokens[count] = closing;
    count += epilogue < length ? 1 : 0;
    return count;
}

// A function's raw rows, as check_debug_rows_scalar says: on vector hosts 16 entries at a time, but for an origin
// column (Tier 1's few events), which takes the exact path.
static uint32_t check_debug_rows(const uint32_t* entry_records, const uint32_t* origins, const uint32_t* entry_tokens, uint32_t entry_count,
                                 const uint32_t* offsets, uint32_t length, uint32_t declaration, uint32_t closing, uint32_t* row_offsets, uint32_t* row_tokens)
{
    return origins != 0 ? check_debug_rows_scalar(entry_records, origins, entry_tokens, entry_count, offsets, length, declaration, closing, row_offsets, row_tokens) :
                          check_debug_rows_vector(entry_records, entry_tokens, entry_count, offsets, length, declaration, closing, row_offsets, row_tokens);
}

// Validates a function's raw rows through the tier-neutral protocol (#1056): its declaration at (0, LEFT), each kept
// entry at its first record's RIGHT side, and the epilogue's record side, over the records' exact starts and ends after
// branch sizing. `events` and `resolved` have room for entry_count + 1 rows. Returns false when the protocol refuses the
// producer's metadata or resolves a row the raw rows don't have; the emission then fails closed instead of publishing
// rows the protocol can't justify. This is the producer/consumer bridge's first consumer: the raw rows remain the
// publication until the common emitted-function result lands.
static bool check_debug_rows_protocol(const uint32_t* entry_records, const uint32_t* origins, const uint32_t* entry_tokens, uint32_t entry_count,
                                      const uint32_t* offsets, uint32_t record_count, uint32_t length, uint32_t declaration, uint32_t closing,
                                      const uint32_t* row_offsets, const uint32_t* row_tokens, uint32_t row_count, bool scalar, EmissionSourceEvent* events,
                                      EmissionSourceRow* resolved)
{
    const uint32_t declaration_origin = declaration;
    const uint32_t declaration_kind = declaration != BUSTER_EMISSION_NO_ORIGIN ? EMISSION_SOURCE_ORIGIN : EMISSION_SOURCE_GENERATED;
    events[0] = (EmissionSourceEvent){
        .at = {
            .boundary = 0,
            .side = EMISSION_LEFT,
        },
        .origin = declaration_origin,
        .kind = declaration_kind,
    };
    uint32_t event_count = 1;
    for (uint32_t e = 0; e < entry_count; e += 1)
    {
        // The last entry at an offset is the one whose code starts there; the raw rows keep it too.
        if (offsets[entry_records[e]] != offsets[entry_records[e + 1]])
        {
            // A generated event stays generated in the protocol; its row's token is the declaration's.
            const bool generated = origins != 0 && origins[e] == BUSTER_EMISSION_NO_ORIGIN;
            const uint32_t token = generated ? BUSTER_EMISSION_NO_ORIGIN : check_debug_origin_token(origins, entry_tokens, e, declaration);
            events[event_count] = (EmissionSourceEvent){
                .at = {
                    .boundary = entry_records[e],
                    .side = EMISSION_RIGHT,
                },
                .origin = token,
                .kind = token != BUSTER_EMISSION_NO_ORIGIN ? EMISSION_SOURCE_ORIGIN : EMISSION_SOURCE_GENERATED,
            };
            event_count += 1;
        }
    }
    const EmissionLayout layout = {
        .starts = offsets,
        .ends = offsets + 1,
        .count = record_count,
        .size = length,
    };
    const EmissionMetadata metadata = {
        .sources = events,
        .source_count = event_count,
        .origin_count = BUSTER_EMISSION_NO_ORIGIN,
    };
    // This producer already owns space for every event. Resolution checks the layout and events before writing.
    const EmissionStorage storage = {
        .sources = resolved,
        .source_capacity = event_count,
    };
    EmissionResolved result;
    const EmissionCheck check = emission_metadata_resolve(&metadata, &layout, &storage, scalar, &result);
    bool valid = check.error == EMISSION_OK && result.source_count == event_count && result.frame_count == 0;
    if (valid)
    {
        // The declaration is dropped by the raw rows when the first entry starts at zero; the protocol keeps both
        // anchors, so the comparison starts after the declaration in that case.
        uint32_t expected = 0;
        uint32_t event = offsets[entry_records[0]] != 0 ? 0 : 1;
        for (; valid && event < event_count; event += 1)
        {
            const uint32_t token = resolved[event].kind == EMISSION_SOURCE_GENERATED ? declaration : resolved[event].origin;
            valid = expected < row_count && resolved[event].offset == row_offsets[expected] && token == row_tokens[expected];
            expected += valid ? 1 : 0;
        }
        const uint32_t epilogue = offsets[entry_records[entry_count]];
        if (valid && epilogue < length)
        {
            valid = expected < row_count && row_offsets[expected] == epilogue && row_tokens[expected] == closing;
            expected += valid ? 1 : 0;
        }
        valid = valid && expected == row_count;
        if (valid)
        {
            const EmissionAnchor epilogue_at = {
                .boundary = entry_records[entry_count],
                .side = EMISSION_RIGHT,
            };
            valid = epilogue_at.boundary <= record_count && emission_anchor_offset(&layout, epilogue_at) == epilogue;
        }
    }
    return valid;
}

// A file key's name: a PPFile's path, or a #line's.
static String8 check_debug_file_name(const Preprocessor* pp, uint32_t key)
{
    const PPLineDirective* named = (key & BUSTER_CHECK_DEBUG_NAMED) != 0 ? &pp->line_directives[key & ~BUSTER_CHECK_DEBUG_NAMED] : 0;
    const String8 result = named != 0 ? (String8){ .pointer = (char*)named->name, .length = named->name_length } :
                                        (String8){ .pointer = pp->files[key].path, .length = pp->files[key].path_length };
    return result;
}

// What the lines are read from: the preprocessor and the parser; each range's #lines in the order of their places (a
// range's notes are in that order, linked by next_in_range): range r's are directives[first[r]] to
// directives[first[r + 1]], which check_debug_directive searches, rather than walking a range's notes from its first;
// and each file's and each named #line's key, one per name: a PPFile's index, or BUSTER_CHECK_DEBUG_NAMED and a #line's
// index, the first of a name in that order (file_keys, directive_keys). So two #lines that name one file, or a #line
// that names a file's path, give one key, which the kept rows compare.
typedef struct CheckDebugSource CheckDebugSource;
struct CheckDebugSource
{
    Preprocessor* pp;
    const Parser* parser;
    uint32_t* first;
    uint32_t* directives;
    uint32_t* file_keys;
    uint32_t* directive_keys;
    // The history runs' index, as the files' line index (pp_line_index): for each 64 output tokens, a bit at each run's
    // first and how many runs start before them. Null where two runs start at one token, whose rows then take the exact
    // path.
    uint64_t* run_bits;
    uint32_t* runs_before;
};

// The key of name `name` (check_debug_source's table of `capacity` slots, a power of two, of keys or
// BUSTER_CHECK_DEBUG_NO_FILE): the key it has, or `key`, which it then gets.
static uint32_t check_debug_name_key(const CheckDebugSource* source, uint32_t* table, uint32_t capacity, String8 name, uint32_t key)
{
    uint32_t slot = (uint32_t)link_hash((const uint8_t*)name.pointer, name.length) & (capacity - 1);
    uint32_t result = BUSTER_CHECK_DEBUG_NO_FILE;
    while (result == BUSTER_CHECK_DEBUG_NO_FILE)
    {
        const uint32_t held = table[slot];
        const String8 other = held != BUSTER_CHECK_DEBUG_NO_FILE ? check_debug_file_name(source->pp, held) : (String8){ 0 };
        if (held == BUSTER_CHECK_DEBUG_NO_FILE)
        {
            table[slot] = key;
            result = key;
        }
        else if (other.length == name.length && memcmp(other.pointer, name.pointer, name.length) == 0)
        {
            result = held;
        }
        slot = (slot + 1) & (capacity - 1);
    }
    return result;
}

// The source of `pp` and `parser`, its index from `arena`; false when there's no room. The expansion history is recorded
// first if PPOptions.defer_history put it off (the checker's driver records it as the unit runs); a unit without one
// places its macros' code where their definitions spell it.
static bool check_debug_source(CheckDebugSource* source, Preprocessor* pp, const Parser* parser, Arena* arena)
{
    pp_history_ensure(pp);
    *source = (CheckDebugSource){
        .pp = pp,
        .parser = parser,
        .first = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)pp->range_count + 1),
        .directives = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)pp->line_directive_count + 1),
        .file_keys = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)pp->file_count + 1),
        .directive_keys = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)pp->line_directive_count + 1),
    };
    // The names' table: a slot per name and as many free, at least.
    uint32_t capacity = 16;
    while (capacity < 2 * ((uint64_t)pp->file_count + pp->line_directive_count) + 1 && capacity < (1u << 31))
    {
        capacity *= 2;
    }
    uint32_t* table = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, capacity);
    const bool valid = source->first != 0 && source->directives != 0 && source->file_keys != 0 && source->directive_keys != 0 && table != 0;
    if (valid)
    {
        memset(table, 0xff, (uint64_t)capacity * sizeof(uint32_t));
        for (uint32_t file = 0; file < pp->file_count; file += 1)
        {
            source->file_keys[file] = check_debug_name_key(source, table, capacity, check_debug_file_name(pp, file), file);
        }
        for (uint32_t directive = 0; directive < pp->line_directive_count; directive += 1)
        {
            const bool named = pp->line_directives[directive].name != 0;
            source->directive_keys[directive] = named ? check_debug_name_key(source, table, capacity, check_debug_file_name(pp, BUSTER_CHECK_DEBUG_NAMED | directive),
                                                                           BUSTER_CHECK_DEBUG_NAMED | directive) :
                                                        BUSTER_CHECK_DEBUG_NO_FILE;
        }
    }
    uint32_t count = 0;
    for (uint32_t range = 0; valid && range < pp->range_count; range += 1)
    {
        source->first[range] = count;
        uint32_t next = pp->ranges[range].first_line_directive;
        for (uint32_t steps = 0; next < pp->line_directive_count && count < pp->line_directive_count && steps < pp->line_directive_count; steps += 1)
        {
            source->directives[count] = next;
            count += 1;
            next = pp->line_directives[next].next_in_range;
        }
    }
    if (valid)
    {
        source->first[pp->range_count] = count;
    }
    // The runs' index, where the runs start at increasing tokens; one past the last output token's block has room for
    // a run at the output's end.
    const uint32_t blocks = pp->output.count / 64 + 1;
    uint64_t* bits = valid ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, blocks) : NULL;
    uint32_t* before = bits != NULL ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, blocks) : NULL;
    bool increasing = before != NULL;
    if (increasing)
    {
        memset(bits, 0, (uint64_t)blocks * sizeof(uint64_t));
    }
    for (uint32_t run = 0; increasing && run < pp->history_run_count; run += 1)
    {
        const uint32_t token = pp->history_runs[run].token;
        increasing = run == 0 || pp->history_runs[run - 1].token < token;
        bits[token < pp->output.count ? token / 64 : blocks - 1] |= token < pp->output.count ? 1ull << (token % 64) : 0;
    }
    uint32_t started = 0;
    for (uint32_t block = 0; increasing && block < blocks; block += 1)
    {
        before[block] = started;
        started += (uint32_t)__builtin_popcountll(bits[block]);
    }
    source->run_bits = increasing ? bits : NULL;
    source->runs_before = increasing ? before : NULL;
    return valid;
}

// The place of range `range`'s #lines at or before `location`: how many of them there are, among its directives
// (check_debug_source's); the #line in force is the last of them.
static uint32_t check_debug_directive(const CheckDebugSource* source, uint32_t range, uint32_t location)
{
    const uint32_t* directives = source->directives + source->first[range];
    uint32_t low = 0;
    uint32_t high = source->first[range + 1] - source->first[range];
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        if (source->pp->line_directives[directives[middle]].location <= location)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

// A row's file key and line, the exact path: the presumed line of its token's place (where its outermost macro expansion
// was invoked, or where it was written) as pp_presumed gives it, and its file's key, the PPFile's index or
// BUSTER_CHECK_DEBUG_NAMED and the #line's whose name applies. A token without a file's place gets
// BUSTER_CHECK_DEBUG_NO_FILE and line 0.
static void check_debug_line_scalar(const CheckDebugSource* source, uint32_t token, uint32_t* key, uint32_t* line)
{
    Preprocessor* pp = source->pp;
    const Parser* parser = source->parser;
    const uint32_t output = token < parser->tokens.count ? parse_source_index(&parser->tokens, token) : BUSTER_PP_NONE;
    const uint32_t location = output < pp->output.count ? check_lazy_expansion_location(pp, output, pp_history_at(pp, output)) : 0;
    const uint32_t range = location != 0 ? pp_find_range(pp, location) : BUSTER_PP_NONE;
    *key = BUSTER_CHECK_DEBUG_NO_FILE;
    *line = 0;
    if (range != BUSTER_PP_NONE && pp->ranges[range].file != BUSTER_PP_NONE)
    {
        PPFileData* data = &pp->datas[pp->files[pp->ranges[range].file].data];
        pp_line_index(pp, data);
        // The line as pp_line_of counts it, from the line index where there is room for one.
        uint32_t presumed = data->line_end_bits != 0 ? pp_line_indexed(data, location - pp->ranges[range].base < data->length ? location - pp->ranges[range].base : data->length) :
                                                       pp_line_of(pp, range, location, 0);
        uint32_t file = source->file_keys[pp->ranges[range].file];
        // The range's last #line at or before the place.
        const uint32_t before = check_debug_directive(source, range, location);
        const uint32_t applies = before != 0 ? source->directives[source->first[range] + before - 1] : BUSTER_PP_NONE;
        if (applies != BUSTER_PP_NONE)
        {
            presumed = (uint32_t)((int64_t)presumed + pp->line_directives[applies].delta);
            file = pp->line_directives[applies].name != 0 ? source->directive_keys[applies] : file;
        }
        *key = file;
        *line = presumed;
    }
}

// The vector path's bounds for one function's rows (check_debug_lines). Its rows' tokens are among those from its
// declaration to its closing brace, whose output tokens are `first_output` and `last_output` and whose places, `begin`
// and `end`, are in one file's range (`base`, its file's line index `line_end_bits` and `line_ends_before`), with no
// #line between them. A row whose output token and place are between those then has the #line's `delta` and the file
// `key` of every such row.
typedef struct CheckDebugSpan CheckDebugSpan;
struct CheckDebugSpan
{
    uint32_t first_output;
    uint32_t last_output;
    uint32_t begin;
    uint32_t end;
    uint32_t base;
    const uint64_t* line_end_bits;
    const uint32_t* line_ends_before;
    uint32_t delta;
    uint32_t key;
};

// A function's span, from its declaration's and closing brace's tokens, or false when they aren't in one file's range
// with no #line between them (its rows then all take the exact path).
static bool check_debug_span(const CheckDebugSource* source, uint32_t declaration, uint32_t closing, CheckDebugSpan* span)
{
    Preprocessor* pp = source->pp;
    const Parser* parser = source->parser;
    bool valid = declaration < parser->tokens.count && closing < parser->tokens.count && source->run_bits != NULL;
    const uint32_t first = valid ? parse_source_index(&parser->tokens, declaration) : 0;
    const uint32_t last = valid ? parse_source_index(&parser->tokens, closing) : 0;
    valid = valid && first <= last && last < pp->output.count;
    const uint32_t begin = valid ? check_lazy_expansion_location(pp, first, pp_history_at(pp, first)) : 0;
    const uint32_t end = valid ? check_lazy_expansion_location(pp, last, pp_history_at(pp, last)) : 0;
    const uint32_t range = begin != 0 && end != 0 && begin <= end ? pp_find_range(pp, begin) : BUSTER_PP_NONE;
    valid = range != BUSTER_PP_NONE && pp_find_range(pp, end) == range && pp->ranges[range].file != BUSTER_PP_NONE;
    if (valid)
    {
        const PPRange* record = &pp->ranges[range];
        PPFileData* data = &pp->datas[pp->files[record->file].data];
        pp_line_index(pp, data);
        valid = data->line_end_bits != 0 && end - record->base < data->length;
        // The #line in force at the declaration, which must still be in force at the closing brace.
        const uint32_t before = check_debug_directive(source, range, begin);
        const uint32_t applies = before != 0 ? source->directives[source->first[range] + before - 1] : BUSTER_PP_NONE;
        valid = valid && check_debug_directive(source, range, end) == before;
        if (valid)
        {
            const bool named = applies != BUSTER_PP_NONE && pp->line_directives[applies].name != 0;
            *span = (CheckDebugSpan){
                .first_output = first,
                .last_output = last,
                .begin = begin,
                .end = end,
                .base = record->base,
                .line_end_bits = data->line_end_bits,
                .line_ends_before = data->line_ends_before,
                .delta = applies != BUSTER_PP_NONE ? (uint32_t)pp->line_directives[applies].delta : 0,
                .key = named ? source->directive_keys[applies] : source->file_keys[record->file],
            };
        }
    }
    return valid;
}

// For each lane of `active`, how many of an index's marks (a bit per position, 64 positions a block, and the marks before
// each block) come before position `at` and its first `below` bits in its block: the marks before its block and those
// among them; 0 in the other lanes. `below` is at most 64.
static __m512i check_debug_indexed_count(const uint64_t* bits, const uint32_t* before, __m512i at, __m512i below, __mmask16 active)
{
    const __m512i zero = _mm512_setzero_si512();
    const __m512i block = _mm512_srli_epi32(at, 6);
    const __m512i prior = _mm512_mask_i32gather_epi32(zero, active, block, before, 4);
    const __m512i ones = _mm512_set1_epi64(-1);
    const __m512i low_bits = _mm512_mask_i32gather_epi64(zero, (__mmask8)active, _mm512_castsi512_si256(block), bits, 8);
    const __m512i high_bits = _mm512_mask_i32gather_epi64(zero, (__mmask8)(active >> 8), _mm512_extracti64x4_epi64(block, 1), bits, 8);
    // Each lane's bits below its count: the shift of all ones by 64 is 0, which keeps them all.
    const __m512i low_kept = _mm512_andnot_si512(_mm512_sllv_epi64(ones, _mm512_cvtepu32_epi64(_mm512_castsi512_si256(below))), low_bits);
    const __m512i high_kept = _mm512_andnot_si512(_mm512_sllv_epi64(ones, _mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(below, 1))), high_bits);
    const __m512i counts = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(_mm512_popcnt_epi64(low_kept))), _mm512_cvtepi64_epi32(_mm512_popcnt_epi64(high_kept)), 1);
    return _mm512_maskz_add_epi32(active, prior, counts);
}

// The file keys and lines of `count` rows' tokens of the function whose declaration and closing brace are `declaration`
// and `closing`: the rows inside its span 16 at a time, the rest by check_debug_line_scalar.
static void check_debug_lines(const CheckDebugSource* source, uint32_t declaration, uint32_t closing, const uint32_t* tokens, uint32_t count, uint32_t* keys,
                              uint32_t* lines)
{
    const Preprocessor* pp = source->pp;
    const Parser* parser = source->parser;
    CheckDebugSpan span = { 0 };
    const bool spanned = check_debug_span(source, declaration, closing, &span);
    const __m512i zero = _mm512_setzero_si512();
    const __m512i one = _mm512_set1_epi32(1);
    for (uint32_t i = 0; i < count; i += spanned ? 16 : 1)
    {
        if (!spanned)
        {
            check_debug_line_scalar(source, tokens[i], keys + i, lines + i);
        }
        else
        {
            const uint32_t take = count - i < 16 ? count - i : 16;
            const __mmask16 valid = (__mmask16)_bzhi_u32(0xffff, take);
            const __m512i token = _mm512_maskz_loadu_epi32(valid, tokens + i);
            const __mmask16 known = _mm512_mask_cmplt_epu32_mask(valid, token, _mm512_set1_epi32((int)parser->tokens.count));
            const __m512i output = parse_source_gather(&parser->tokens, token, known);
            __mmask16 inside = _mm512_mask_cmpge_epu32_mask(known, output, _mm512_set1_epi32((int)span.first_output)) &
                               _mm512_cmple_epu32_mask(output, _mm512_set1_epi32((int)span.last_output));
            // The history run: the runs at or before the output token, by the runs' index (through the token itself).
            const __m512i low = check_debug_indexed_count(source->run_bits, source->runs_before, output, _mm512_add_epi32(_mm512_and_si512(output, _mm512_set1_epi32(63)), one), inside);
            const __mmask16 run = _mm512_mask_cmpneq_epu32_mask(inside, low, zero);
            __m512i origin = _mm512_mask_i32gather_epi32(zero, run, _mm512_sub_epi32(_mm512_slli_epi32(low, 1), one), pp->history_runs, 4);
            __m512i location = _mm512_mask_i32gather_epi32(zero, inside, output, pp->output.locations, 4);
            // The macro chain to the outermost expansion's place, as check_lazy_expansion_location follows it: an
            // expansion's name's place, a generated token's anchor, an argument's substituted token.
            __mmask16 walking = _mm512_mask_cmpneq_epu32_mask(inside, origin, zero);
            for (uint32_t step = 0; walking != 0 && step < BUSTER_CHECK_DEBUG_WALK; step += 1)
            {
                const __m512i kind = _mm512_andnot_si512(_mm512_set1_epi32((int)BUSTER_PP_ORIGIN_INDEX), origin);
                const __m512i index = _mm512_sub_epi32(_mm512_and_si512(origin, _mm512_set1_epi32((int)BUSTER_PP_ORIGIN_INDEX)), one);
                const __mmask16 expansion = _mm512_mask_cmpeq_epu32_mask(walking, kind, zero) &
                                            _mm512_cmplt_epu32_mask(index, _mm512_set1_epi32((int)pp->history_count));
                const __mmask16 argument = _mm512_mask_cmpeq_epu32_mask(walking, kind, _mm512_set1_epi32((int)BUSTER_PP_ORIGIN_ARGUMENT)) &
                                           _mm512_cmplt_epu32_mask(index, _mm512_set1_epi32((int)pp->substitution_count));
                const __mmask16 generated = _mm512_mask_cmpeq_epu32_mask(walking, kind, _mm512_set1_epi32((int)BUSTER_PP_ORIGIN_GENERATED)) &
                                            _mm512_cmplt_epu32_mask(index, _mm512_set1_epi32((int)pp->generated_count));
                // A link out of its table's bounds leaves the row to the exact path, which refuses it the same way.
                inside &= ~(walking & ~(expansion | argument | generated));
                const __m512i expanded = _mm512_mullo_epi32(index, _mm512_set1_epi32(sizeof(PPExpansion) / 4));
                const __m512i substituted = _mm512_mullo_epi32(index, _mm512_set1_epi32(sizeof(PPSubstitution) / 4));
                const __m512i made = _mm512_mullo_epi32(index, _mm512_set1_epi32(sizeof(PPGenerated) / 4));
                location = _mm512_mask_i32gather_epi32(location, expansion, _mm512_add_epi32(expanded, _mm512_set1_epi32(offsetof(PPExpansion, begin) / 4)),
                                                       pp->history, 4);
                origin = _mm512_mask_i32gather_epi32(origin, expansion, _mm512_add_epi32(expanded, _mm512_set1_epi32(offsetof(PPExpansion, parent) / 4)),
                                                     pp->history, 4);
                origin = _mm512_mask_i32gather_epi32(origin, argument, _mm512_add_epi32(substituted, _mm512_set1_epi32(offsetof(PPSubstitution, source) / 4)),
                                                     pp->substitutions, 4);
                location = _mm512_mask_i32gather_epi32(location, generated, _mm512_add_epi32(made, _mm512_set1_epi32(offsetof(PPGenerated, anchor) / 4)),
                                                       pp->generated, 4);
                origin = _mm512_mask_i32gather_epi32(origin, generated, _mm512_add_epi32(made, _mm512_set1_epi32(offsetof(PPGenerated, expansion) / 4)),
                                                     pp->generated, 4);
                walking = _mm512_mask_cmpneq_epu32_mask(walking & inside, origin, zero);
            }
            const __mmask16 fast = (inside & ~walking) & _mm512_cmpge_epu32_mask(location, _mm512_set1_epi32((int)span.begin)) &
                                   _mm512_cmple_epu32_mask(location, _mm512_set1_epi32((int)span.end));
            // The line: 1 and the file's line ends before the place's offset in it, by its line index.
            const __m512i offset = _mm512_sub_epi32(location, _mm512_set1_epi32((int)span.base));
            const __m512i line = check_debug_indexed_count(span.line_end_bits, span.line_ends_before, offset, _mm512_and_si512(offset, _mm512_set1_epi32(63)), fast);
            _mm512_mask_storeu_epi32(lines + i, fast, _mm512_add_epi32(_mm512_add_epi32(line, one), _mm512_set1_epi32((int)span.delta)));
            _mm512_mask_storeu_epi32(keys + i, fast, _mm512_set1_epi32((int)span.key));
            for (uint32_t rest = valid & ~fast; rest != 0; rest &= rest - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(rest);
                check_debug_line_scalar(source, tokens[i + lane], keys + i + lane, lines + i + lane);
            }
        }
    }
}

// A function's kept rows: those in a file (a key but BUSTER_CHECK_DEBUG_NO_FILE), whose line is at most INT32_MAX
// (debug.c's limit) and whose file or line differs from the kept row before's, or that is at `body`, the body's start,
// into kept_offsets, kept_lines and kept_keys (room for `count`, and the slack). Returns how many. A row in another file
// than its function's is an expanded callee's (#2541), or a body's across an #include or a named #line.
// 16 rows at a time: the rows in a file compressed together, each kept where its file or line differs from the one
// before it there (the block before's last for the first) or it is at the body's start, then compressed again.
static uint32_t check_debug_keep(const uint32_t* offsets, const uint32_t* keys, const uint32_t* lines, uint32_t count, uint32_t body, uint32_t* kept_offsets,
                                 uint32_t* kept_lines, uint32_t* kept_keys)
{
    uint32_t kept = 0;
    __m512i previous = _mm512_set1_epi32(-1);
    __m512i previous_keys = _mm512_set1_epi32((int)BUSTER_CHECK_DEBUG_NO_FILE);
    for (uint32_t i = 0; i < count; i += 16)
    {
        const uint32_t take = count - i < 16 ? count - i : 16;
        const __mmask16 valid = (__mmask16)_bzhi_u32(0xffff, take);
        const __m512i line = _mm512_maskz_loadu_epi32(valid, lines + i);
        const __m512i key = _mm512_maskz_loadu_epi32(valid, keys + i);
        const __mmask16 eligible = _mm512_mask_cmpneq_epu32_mask(valid, key, _mm512_set1_epi32((int)BUSTER_CHECK_DEBUG_NO_FILE)) &
                                   _mm512_cmple_epu32_mask(line, _mm512_set1_epi32(INT32_MAX));
        const uint32_t count_eligible = (uint32_t)__builtin_popcount(eligible);
        const __m512i packed_lines = _mm512_maskz_compress_epi32(eligible, line);
        const __m512i packed_keys = _mm512_maskz_compress_epi32(eligible, key);
        const __m512i packed_offsets = _mm512_maskz_compress_epi32(eligible, _mm512_maskz_loadu_epi32(valid, offsets + i));
        // Each packed row's predecessor: the packed lane before, the first's the last eligible row before the block.
        const __m512i before = _mm512_alignr_epi32(packed_lines, previous, 15);
        const __m512i before_keys = _mm512_alignr_epi32(packed_keys, previous_keys, 15);
        const __mmask16 packed = (__mmask16)_bzhi_u32(0xffff, count_eligible);
        const __mmask16 keep = _mm512_mask_cmpneq_epu32_mask(packed, packed_lines, before) | _mm512_mask_cmpneq_epu32_mask(packed, packed_keys, before_keys) |
                               _mm512_mask_cmpeq_epu32_mask(packed, packed_offsets, _mm512_set1_epi32((int)body));
        _mm512_storeu_si512(kept_offsets + kept, _mm512_maskz_compress_epi32(keep, packed_offsets));
        _mm512_storeu_si512(kept_lines + kept, _mm512_maskz_compress_epi32(keep, packed_lines));
        _mm512_storeu_si512(kept_keys + kept, _mm512_maskz_compress_epi32(keep, packed_keys));
        kept += (uint32_t)__builtin_popcount(keep);
        const __m512i last = _mm512_set1_epi32((int)count_eligible - 1);
        previous = count_eligible != 0 ? _mm512_permutexvar_epi32(last, packed_lines) : previous;
        previous_keys = count_eligible != 0 ? _mm512_permutexvar_epi32(last, packed_keys) : previous_keys;
    }
    return kept;
}

_Static_assert(BUSTER_OBJECT_DEBUG_SECTIONS == BUSTER_DEBUG_SECTIONS + 1 && BUSTER_OBJECT_DEBUG_INFO == DEBUG_SECTION_INFO &&
                   BUSTER_OBJECT_DEBUG_ABBREV == DEBUG_SECTION_ABBREV && BUSTER_OBJECT_DEBUG_LINE == DEBUG_SECTION_LINE &&
                   BUSTER_OBJECT_DEBUG_ADDR == DEBUG_SECTION_ADDR && BUSTER_OBJECT_DEBUG_RNGLISTS == DEBUG_SECTION_RNGLISTS &&
                   BUSTER_OBJECT_DEBUG_FIELDS == BUSTER_DEBUG_SECTIONS - 1,
               "the object writer takes debug.c's sections in its order, and the fields of all but .debug_info");

// The C driver's DWARF for its executable or its object: the debug.c unit, its sections and what executable_write and
// object_build take.
typedef struct CheckDebug CheckDebug;
struct CheckDebug
{
    DebugUnit unit;
    // Each body's name, file and line (DebugFunction), dead ones' too (CheckProgramRows.dead), which `unit` leaves out: its
    // functions are the bodies with code, in body order.
    const DebugFunction* bodies;
    DebugOutput output;
    ExecutableDebug attach;
    ObjectDebug object;
    // The rows each pass made and kept, for the tests and the benchmark.
    uint32_t raw_rows;
    // Successfully joined parallel partitions, zero for the serial invocation or a retry. Tests must distinguish
    // a correct join from a silently refused parallel attempt followed by a successful serial build.
    uint32_t line_parts;
    uint32_t value_parts;
};

// The driver's emission workers also take debug work (#2540). A work item's mutable storage belongs to its part,
// not the thread that takes it: a session round and an idle units-board worker may execute the same part. The caller
// joins every part before publishing file numbers, section offsets or borrowed storage. Isolated callers may omit
// owner and use lane_run; the driver passes the already granted lane count and keeps its worker lease through the join.
typedef struct CheckDebugParallel CheckDebugParallel;
struct CheckDebugParallel
{
    struct CheckProgramLanes* owner;
    uint32_t lanes;
};

#define BUSTER_CHECK_DEBUG_LINES 1u
#define BUSTER_CHECK_DEBUG_VALUES 2u
#define BUSTER_CHECK_DEBUG_ROUND 8u

typedef struct CheckDebugWork CheckDebugWork;
struct CheckDebugWork
{
    uint64_t ticket;
    uint32_t count;
    uint32_t kind;
    void* context;
};

static void check_debug_parallel_run(const CheckDebugParallel* parallel, CheckDebugWork* work);

#include "c_check_debug_values.c"

typedef struct CheckDebugLines CheckDebugLines;
struct CheckDebugLines
{
    const CheckDebugSource* source;
    const CheckProgram* program;
    const CheckProgramRows* rows;
    uint32_t* keys;
    uint32_t* lines;
    uint32_t* offsets;
    uint32_t* counts;
};

// A body's raw rows occupy their own slice with a vector of slack. check_debug_keep can compact its keys and lines
// in place: it loads the whole current chunk before storing, and never writes past that chunk except into this body's
// slack. No worker touches another body's rows, including a dead or empty body. The caller later packs the slices and
// assigns file numbers in exactly the original declaration, inline-call, kept-row order.
static void check_debug_lines_part(void* context, uint32_t body_index)
{
    CheckDebugLines* run = context;
    const CheckProgramRows* rows = run->rows;
    const CheckProgramBody body = run->program->bodies[body_index];
    const uint32_t first = rows->first[body_index];
    const uint64_t at = first + (uint64_t)body_index * BUSTER_CHECK_DEBUG_SLACK;
    const uint32_t closing = run->source->parser->tree.parents[body.opening];
    const uint32_t count = rows->dead == NULL || rows->dead[body_index] == 0 ? rows->counts[body_index] : 0;
    check_debug_lines(run->source, body.declaration, closing, rows->tokens + first, count, run->keys + at, run->lines + at);
    run->counts[body_index] = check_debug_keep(rows->offsets + first, run->keys + at, run->lines + at, count, rows->bodies[body_index],
                                               run->offsets + at, run->lines + at, run->keys + at);
}

// Lazy file indexes allocate from the preprocessor's shared arena. Finish those writes before a row worker can enter
// check_debug_span or the exact lookup; with every loaded data record indexed, both paths only read the preprocessor.
// The file table also retains failed include-search probes, whose data index is BUSTER_PP_NONE. Walking the data table
// avoids those probes and indexes aliased paths only once. If an index cannot be made, the original one-lane producer
// retains its allocation-free diagnostic fallback.
static bool check_debug_lines_ready(Preprocessor* pp)
{
    bool ready = true;
    for (uint32_t d = 0; ready && d < pp->data_count; d += 1)
    {
        PPFileData* data = pp->datas + d;
        pp_line_index(pp, data);
        ready = data->line_end_bits != NULL;
    }
    return ready;
}

static void check_debug_work_part(CheckDebugWork* work, uint32_t part)
{
    if (work->kind == BUSTER_CHECK_DEBUG_LINES)
    {
        check_debug_lines_part(work->context, part);
    }
    else
    {
        assert(work->kind == BUSTER_CHECK_DEBUG_VALUES);
        check_debug_values_part(work->context, part);
    }
}

// An independent ticket is also used by isolated callers: if lane_run starts no workers, or reports a pinning failure
// after doing the work, the caller drains only unclaimed items. A partially executed round is never replayed.
static void check_debug_work_lane(void* argument)
{
    CheckDebugWork* work = argument;
    const uint32_t count = work->count;
    for (uint64_t part = __atomic_fetch_add(&work->ticket, 1, __ATOMIC_RELAXED); part < count;
         part = __atomic_fetch_add(&work->ticket, 1, __ATOMIC_RELAXED))
    {
        check_debug_work_part(work, (uint32_t)part);
    }
}

// The unit's file of a key (check_debug_source's, one per name): the one it has, or a new one (`files`, room for every
// key: the preprocessor's files and #lines, and one more), which PPFile keys remember in `by_file` and #line keys in
// `by_directive`.
static uint32_t check_debug_file(const Preprocessor* pp, uint32_t key, String8* files, uint32_t* file_count, uint32_t* by_file, uint32_t* by_directive)
{
    uint32_t* known = (key & BUSTER_CHECK_DEBUG_NAMED) != 0 ? &by_directive[key & ~BUSTER_CHECK_DEBUG_NAMED] : &by_file[key];
    if (*known == BUSTER_CHECK_DEBUG_NO_FILE)
    {
        *known = *file_count;
        files[*file_count] = check_debug_file_name(pp, key);
        *file_count += 1;
    }
    return *known;
}

// The driver's unit from check_program_emit's raw rows: each source body a function, its rows' lines (check_debug_lines),
// the rows it keeps (check_debug_keep) and its declaration's line, in the file of its declaration; its sections and their
// attachments written into `arena`, which must last through executable_write or object_build. False when memory runs out
// or debug.c refuses the unit (a name or a file debug.c can't write).
static bool check_debug_build_run(CheckDebug* debug, const CheckProgram* program, const CheckProgramRows* rows, const Parser* parser, Preprocessor* pp,
                                  Arena* arena, Arena* scratch, const CheckDebugParallel* parallel)
{
    *debug = (CheckDebug){ .raw_rows = rows->count };
    const uint64_t mark = arena->length;
    const uint64_t temporary = scratch->length;
    const uint32_t count = program->body_count;
    const bool multiple = parallel != NULL && parallel->lanes > 1 && count > 1;
    const uint64_t row_room = (uint64_t)rows->count + (uint64_t)BUSTER_CHECK_DEBUG_SLACK * (multiple ? count : 1);
    uint32_t* keys = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, row_room);
    uint32_t* lines = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, row_room);
    uint32_t* by_file = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)pp->file_count + 1);
    uint32_t* by_directive = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)pp->line_directive_count + 1);
    String8* files = BUSTER_ARENA_PUSH_ARRAY(arena, String8, (uint64_t)pp->file_count + pp->line_directive_count + 1);
    const uint8_t* dead = rows->dead;
    DebugFunction* functions = BUSTER_ARENA_PUSH_ARRAY(arena, DebugFunction, (uint64_t)count + 1);
    SymbolId* symbols = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, (uint64_t)count + 1);
    // The unit's functions, the bodies with code: the same arrays without a dead body.
    DebugFunction* live_functions = dead != NULL ? BUSTER_ARENA_PUSH_ARRAY(arena, DebugFunction, (uint64_t)count + 1) : functions;
    SymbolId* live_symbols = dead != NULL ? BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, (uint64_t)count + 1) : symbols;
    uint32_t* kept_offsets = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, row_room);
    uint32_t* kept_lines = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)rows->count + BUSTER_CHECK_DEBUG_SLACK);
    // Each kept row's file key (check_debug_keep's), then its file in the unit (DebugUnit.row_files).
    uint32_t* kept_keys = multiple ? keys : BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)rows->count + BUSTER_CHECK_DEBUG_SLACK);
    uint32_t* kept_files = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)rows->count + BUSTER_CHECK_DEBUG_SLACK);
    uint32_t* kept_counts = multiple ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, count) : NULL;
    char* directory = BUSTER_ARENA_PUSH_ARRAY(arena, char, PATH_MAX);
    CheckDebugSource source;
    bool valid = keys != 0 && lines != 0 && by_file != 0 && by_directive != 0 && files != 0 && functions != 0 && symbols != 0 && live_functions != 0 &&
                 live_symbols != 0 && kept_offsets != 0 && kept_lines != 0 && kept_keys != 0 && kept_files != 0 && directory != 0 && getcwd(directory, PATH_MAX) != 0 && pp->main_file < pp->file_count && check_debug_source(&source, pp, parser, scratch);
    uint32_t file_count = 0;
    uint32_t kept = 0;
    const bool parallel_lines = valid && multiple && kept_counts != NULL && check_debug_lines_ready(pp);
    if (parallel_lines)
    {
        CheckDebugLines run = { .source = &source, .program = program, .rows = rows, .keys = keys, .lines = lines,
                               .offsets = kept_offsets, .counts = kept_counts };
        CheckDebugWork work = { .count = count, .kind = BUSTER_CHECK_DEBUG_LINES, .context = &run };
        check_debug_parallel_run(parallel, &work);
        debug->line_parts = count;
    }
    if (valid)
    {
        memset(by_file, 0xff, ((uint64_t)pp->file_count + 1) * sizeof(uint32_t));
        memset(by_directive, 0xff, ((uint64_t)pp->line_directive_count + 1) * sizeof(uint32_t));
        // The translation unit's file first: debug.c names the unit by it.
        check_debug_file(pp, source.file_keys[pp->main_file], files, &file_count, by_file, by_directive);
    }
    for (uint32_t b = 0; valid && b < count; b += 1)
    {
        const CheckProgramBody* body = &program->bodies[b];
        const uint32_t first = rows->first[b];
        const uint32_t closing = parser->tree.parents[body->opening];
        // A dead body (CheckProgramRows.dead) has no rows; its name, file and line are its abstract instance's.
        const bool code = dead == NULL || dead[b] == 0;
        const uint32_t raw_count = code ? rows->counts[b] : 0;
        if (!parallel_lines)
        {
            check_debug_lines(&source, body->declaration, closing, rows->tokens + first, raw_count, keys + first, lines + first);
        }
        uint32_t key = BUSTER_CHECK_DEBUG_NO_FILE;
        uint32_t line = 0;
        check_debug_line_scalar(&source, body->declaration, &key, &line);
        const uint32_t file = key != BUSTER_CHECK_DEBUG_NO_FILE ? check_debug_file(pp, key, files, &file_count, by_file, by_directive) : 0;
        // Its expanded callees' instances (#2541 step 3): each one's call's file and line, described where its call has
        // both, as its parent is, and its callee is a body.
        CheckDebugBody* value = rows->values != NULL && code ? rows->values + b : NULL;
        for (uint32_t k = 0; value != NULL && k < value->inline_count; k += 1)
        {
            CheckDebugInline* instance = value->inlines + k;
            uint32_t call_key = BUSTER_CHECK_DEBUG_NO_FILE;
            uint32_t call_line = 0;
            check_debug_line_scalar(&source, instance->call_token, &call_key, &call_line);
            const bool nested = instance->parent == BUSTER_CHECK_NONE || (instance->parent < k && value->inlines[instance->parent].described);
            instance->described = nested && instance->body < count && call_key != BUSTER_CHECK_DEBUG_NO_FILE && call_line <= INT32_MAX;
            instance->call_file = instance->described ? check_debug_file(pp, call_key, files, &file_count, by_file, by_directive) : 0;
            instance->call_line = instance->described ? call_line : 0;
        }
        const uint32_t start = rows->bodies[b];
        const uint64_t part_first = first + (uint64_t)b * BUSTER_CHECK_DEBUG_SLACK;
        const uint32_t row_count = parallel_lines ? kept_counts[b] :
                                    check_debug_keep(rows->offsets + first, keys + first, lines + first, raw_count, start, kept_offsets + kept, kept_lines + kept,
                                                        kept_keys + kept);
        if (parallel_lines)
        {
            memmove(kept_offsets + kept, kept_offsets + part_first, (uint64_t)row_count * sizeof(uint32_t));
            memcpy(kept_lines + kept, lines + part_first, (uint64_t)row_count * sizeof(uint32_t));
        }
        const uint32_t* row_keys = parallel_lines ? keys + part_first : kept_keys + kept;
        for (uint32_t r = 0; r < row_count; r += 1)
        {
            kept_files[kept + r] = check_debug_file(pp, row_keys[r], files, &file_count, by_file, by_directive);
        }
        // The body's row: the first kept, or the second after the prologue's.
        uint32_t prologue_end = 0;
        for (uint32_t r = row_count < 2 ? row_count : 2; r > 0; r -= 1)
        {
            prologue_end = kept_offsets[kept + r - 1] == start ? r : prologue_end;
        }
        const uint32_t name = parser->tokens.names[body->declaration];
        functions[b] = (DebugFunction){
            .name = { .pointer = (char*)intern_bytes(pp->table, name), .length = intern_length(pp->table, name) },
            .size = code ? rows->sizes[b] : 0,
            .first_row = kept,
            .row_count = row_count,
            .file = file,
            .line = line <= INT32_MAX ? line : 0,
            .prologue_end = prologue_end,
        };
        symbols[b] = check_program_body_symbol(program, b);
        kept += row_count;
    }
    uint32_t live = 0;
    for (uint32_t b = 0; valid && b < count; b += 1)
    {
        if (dead == NULL || dead[b] == 0)
        {
            live_functions[live] = functions[b];
            live_symbols[live] = symbols[b];
            live += 1;
        }
    }
    debug->bodies = functions;
    debug->unit = (DebugUnit){
        .directory = { .pointer = directory, .length = valid ? strlen(directory) : 0 },
        .files = files,
        .file_count = file_count,
        .functions = live_functions,
        .function_count = live,
        .offsets = kept_offsets,
        .lines = kept_lines,
        .row_files = kept_files,
        .row_count = kept,
    };
    uint32_t* addresses = valid ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)live + 1) : 0;
    uint32_t* fields = valid ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, BUSTER_OBJECT_DEBUG_FIELDS) : 0;
    debug->output = (DebugOutput){ .line_addresses = addresses, .address_capacity = live };
    // The unit and its borrowed slices stay unchanged across allocation: validate and size once, then emit once.
    DebugPlan plan;
    valid = valid && addresses != 0 && fields != 0 && debug_prepare(&debug->unit, debug->output.bases, &plan) == DEBUG_OK;
    for (uint32_t section = 0; valid && section < BUSTER_DEBUG_SECTIONS; section += 1)
    {
        DebugSection* written = &debug->output.sections[section];
        written->capacity = plan.sizes[section];
        written->bytes = arena_push(arena, plan.sizes[section], 16);
        valid = written->bytes != 0;
    }
    valid = valid && debug_emit(&plan, &debug->output) == DEBUG_OK;
    if (valid)
    {
        debug->attach = (ExecutableDebug){
            .functions = live_symbols,
            .line_addresses = addresses,
            .function_count = live,
        };
        // The fields of .debug_abbrev, .debug_line, .debug_addr and .debug_rnglists, in that order.
        for (uint32_t field = 0; field < BUSTER_OBJECT_DEBUG_FIELDS; field += 1)
        {
            fields[field] = debug->output.fields[DEBUG_SECTION_ABBREV + field];
        }
        debug->object = (ObjectDebug){
            .functions = live_symbols,
            .line_addresses = addresses,
            .function_count = live,
            .fields = fields,
        };
        for (uint32_t section = 0; section < BUSTER_DEBUG_SECTIONS; section += 1)
        {
            debug->attach.sections[section] = (String8){ .pointer = (char*)debug->output.sections[section].bytes, .length = debug->output.sections[section].size };
            debug->object.sections[section] = debug->attach.sections[section];
        }
        valid = check_debug_values(debug, program, rows, parser, arena, scratch, parallel);
    }
    if (!valid)
    {
        arena_pop_to(arena, mark);
        *debug = (CheckDebug){ .raw_rows = rows->count };
    }
    arena_pop_to(scratch, temporary);
    return valid;
}

// Parallel scratch is optional: after all workers join, a refusal rolls the whole build back before the original
// one-lane invocation decides whether the caller's arenas have room. Neither attempt publishes partial attachments.
static bool check_debug_build_parallel(CheckDebug* debug, const CheckProgram* program, const CheckProgramRows* rows, const Parser* parser, Preprocessor* pp,
                                       Arena* arena, Arena* scratch, const CheckDebugParallel* parallel)
{
    bool valid = check_debug_build_run(debug, program, rows, parser, pp, arena, scratch, parallel);
    if (!valid && parallel != NULL && parallel->lanes > 1)
    {
        valid = check_debug_build_run(debug, program, rows, parser, pp, arena, scratch, NULL);
    }
    return valid;
}

// Standalone tests and benchmarks exercise the same producer without scheduling or partition joins.
static __attribute__((unused)) bool check_debug_build(CheckDebug* debug, const CheckProgram* program, const CheckProgramRows* rows, const Parser* parser, Preprocessor* pp,
                                                      Arena* arena, Arena* scratch)
{
    return check_debug_build_run(debug, program, rows, parser, pp, arena, scratch, NULL);
}
