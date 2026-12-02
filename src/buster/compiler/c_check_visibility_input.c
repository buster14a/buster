// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Source-ordered GCC visibility state. Retained records own syntax diagnostics and the state after each directive;
// declarations sample that immutable history. Pragmas and attributes supply object_visibility. __private_extern__
// supplies its own declaration and definition state (check_input_visibility_private).

typedef struct CheckInputVisibilityState
{
    uint32_t source;
    uint8_t value;
} CheckInputVisibilityState;

typedef struct CheckInputVisibilityPragma CheckInputVisibilityPragma;
struct CheckInputVisibilityPragma
{
    String8 name;
    const char* message;
    uint32_t pragma;
    uint32_t token;
    uint32_t source;
    uint32_t diagnostic_source;
    uint32_t diagnostic_location;
    CheckInputVisibilityState after;
    uint8_t warning;
    bool push;
    bool pop;
    bool error;
};

struct CheckInputVisibilityPragmas
{
    CheckInputVisibilityPragma* records;
    uint32_t count;
};

// ELF's INTERNAL spelling has the same lowering as HIDDEN on Clang's x86-64 target.
static uint8_t check_input_visibility_name(String8 text)
{
    const uint8_t value = check_input_attribute_equal(text, "default") ? 1 :
                          check_input_attribute_equal(text, "hidden") || check_input_attribute_equal(text, "internal") ? 3 :
                          check_input_attribute_equal(text, "protected") ? 4 : 0;
    return value;
}

static bool check_input_visibility_record(const CheckInputReader* reader, uint32_t pragma, uint32_t* previous_end,
                                           uint32_t* previous_token, CheckInputVisibilityPragma* record)
{
    uint32_t source = 0;
    uint32_t end = 0;
    uint32_t token = 0;
    const PPTokens* output = &reader->pp->output;
    const bool matched = check_input_retained_pragma(reader, pragma, previous_end, previous_token, &source, &end, &token) && end - source >= 4 &&
                         pp_token_is_name(reader->pp, output, source + 2, end, "GCC") &&
                         pp_token_is_name(reader->pp, output, source + 3, end, "visibility");
    if (matched)
    {
        *record = (CheckInputVisibilityPragma){ .pragma = pragma, .token = token, .source = source,
                                               .diagnostic_source = source + 4, .warning = 1 };
        const bool push = pp_token_is_name(reader->pp, output, source + 4, end, "push");
        const bool pop = pp_token_is_name(reader->pp, output, source + 4, end, "pop");
        if ((!push && !pop) || source + 4 == end)
        {
            record->message = "expected identifier in '#pragma visibility' - ignored [-Wignored-pragmas]";
        }
        else if (pop)
        {
            record->pop = source + 5 == end;
            record->warning = record->pop ? 0 : 1;
            record->diagnostic_source = source + 5;
            record->message = record->pop ? NULL : "extra tokens at end of '#pragma visibility' - ignored [-Wignored-pragmas]";
        }
        else if (source + 5 >= end || output->kinds[source + 5] != C_TOKEN_L_PAREN)
        {
            record->diagnostic_source = source + 5;
            record->message = "missing '(' after '#pragma visibility' - ignoring [-Wignored-pragmas]";
        }
        else if (source + 6 >= end || !(output->kinds[source + 6] == C_TOKEN_RAW_IDENTIFIER ||
                 (output->kinds[source + 6] >= BUSTER_PP_KIND_KEYWORD && output->kinds[source + 6] < BUSTER_PP_KIND_KEYWORD + C_NAME_KEYWORD_COUNT)))
        {
            record->diagnostic_source = source + 6;
            record->message = "expected identifier in '#pragma visibility' - ignored [-Wignored-pragmas]";
        }
        else if (source + 7 >= end || output->kinds[source + 7] != C_TOKEN_R_PAREN)
        {
            record->diagnostic_source = source + 7;
            record->message = "missing ')' after '#pragma visibility' - ignoring [-Wignored-pragmas]";
        }
        else if (source + 8 != end)
        {
            record->diagnostic_source = source + 8;
            record->message = "extra tokens at end of '#pragma visibility' - ignored [-Wignored-pragmas]";
        }
        else
        {
            const uint32_t name = output->values[source + 6];
            record->name = (String8){ .pointer = (char*)intern_bytes(reader->pp->table, name), .length = intern_length(reader->pp->table, name) };
            record->after = (CheckInputVisibilityState){ .source = source + 3, .value = check_input_visibility_name(record->name) };
            record->push = record->after.value != 0;
            record->warning = record->after.value == 0 ? 2 : 0;
            record->diagnostic_source = source + 3;
        }
        if (record->message != NULL && record->diagnostic_source >= end)
        {
            const uint32_t last = end - 1;
            const uint8_t kind = output->kinds[last];
            const bool identifier = kind == C_TOKEN_RAW_IDENTIFIER || (kind >= BUSTER_PP_KIND_KEYWORD && kind < BUSTER_PP_KIND_KEYWORD + C_NAME_KEYWORD_COUNT);
            const uint32_t length = identifier ? intern_length(reader->pp->table, output->values[last]) : 1;
            record->diagnostic_location = output->locations[last] + length;
        }
    }
    return matched;
}

// Clang delivers a well-formed visibility directive to the parser as an annotation: it can stand where a
// declaration or statement begins, but cannot interrupt a declarator/expression or appear among record members.
// Malformed directives have no annotation and keep their syntax warning even in those positions.
static void check_input_visibility_placement(CheckInputReader* reader, CheckInputVisibilityPragma* record,
                                              uint32_t* links, uint32_t* cursor, uint32_t* group, uint32_t* structs)
{
    const Parser* parser = reader->parser;
    const uint32_t count = parser->tokens.count;
    while (links != NULL && *cursor < record->token)
    {
        const uint32_t token = *cursor;
        const uint8_t role = parser->tree.roles[token];
        if (role < PARSE_ROLE_COUNT && parse_closer_roles[role] != PARSE_ROLE_NONE)
        {
            links[token] = *group;
            *group = token;
            *structs += role == PARSE_ROLE_OPEN_STRUCT;
        }
        else if (*group < count && parser->tree.parents[*group] == token)
        {
            *structs -= parser->tree.roles[*group] == PARSE_ROLE_OPEN_STRUCT;
            *group = links[*group];
        }
        *cursor += 1;
    }
    if (record->warning != 1 && record->token != 0 && links == NULL)
    {
        // Recovery can erase the whole failing declaration's tree, and allocation failure can leave no tree.
        // Only these token kinds prove an interrupted expression without relying on that unavailable forest.
        const uint8_t before = parser->tokens.kinds[record->token - 1];
        if (before == PARSE_KIND_EQUAL || before == PARSE_KIND_RETURN)
        {
            record->message = "expected expression";
            record->diagnostic_source = record->source + 3;
            record->diagnostic_location = 0;
            record->warning = 0;
            record->error = true;
            record->push = false;
            record->pop = false;
            reader->output->visibility_error = true;
        }
    }
    else if (record->warning != 1 && record->token != 0)
    {
        const uint32_t before = record->token - 1;
        const uint8_t role = parser->tree.roles[before];
        const uint32_t parent = parser->tree.parents[before];
        const uint8_t parent_role = parent < count ? parser->tree.roles[parent] : PARSE_ROLE_NONE;
        const uint8_t group_role = *group < count ? parser->tree.roles[*group] : PARSE_ROLE_NONE;
        const bool statement = *group == BUSTER_CHECK_NONE || group_role == PARSE_ROLE_OPEN_BODY || group_role == PARSE_ROLE_OPEN_BLOCK;
        const bool boundary = role == PARSE_ROLE_OPEN_BODY || role == PARSE_ROLE_OPEN_BLOCK || role == PARSE_ROLE_CLOSE_BODY ||
                              role == PARSE_ROLE_CLOSE_BLOCK || role == PARSE_ROLE_TERMINATOR || role == PARSE_ROLE_CLOSE_FOR ||
                              role == PARSE_ROLE_ELSE || role == PARSE_ROLE_DO || role == PARSE_ROLE_LABEL || role == PARSE_ROLE_CLOSE_CASE ||
                              (role == PARSE_ROLE_CLOSE_CONDITION && parent_role != PARSE_ROLE_TERMINATOR);
        if (*structs != 0 || !statement || !boundary)
        {
            const bool expression = parser->tokens.kinds[before] == PARSE_KIND_EQUAL || parser->tokens.kinds[before] == PARSE_KIND_RETURN;
            record->message = *structs != 0 ? "this pragma cannot appear in struct declaration" :
                              expression ? "expected expression" :
                              group_role == PARSE_ROLE_OPEN_FUNCTION ? "expected parameter declarator" :
                              role == PARSE_ROLE_SPECIFIER || role == PARSE_ROLE_CLOSE_SPECIFIER || *group == BUSTER_CHECK_NONE ?
                              "expected identifier or '('" : "expected expression";
            record->diagnostic_source = record->source + 3;
            record->diagnostic_location = 0;
            record->warning = 0;
            record->error = true;
            record->push = false;
            record->pop = false;
            reader->output->visibility_error = true;
        }
    }
}

static bool check_input_visibility_pragmas(CheckInputReader* reader, uint8_t* handled, bool complete_tree)
{
    const uint64_t mark = reader->arena->length;
    const uint64_t temporary = reader->scratch->length;
    uint32_t previous_end = 0;
    uint32_t previous_token = 0;
    uint32_t capacity = 0;
    for (uint32_t p = 0; p < reader->parser->tokens.pragma_count; p += 1)
    {
        CheckInputVisibilityPragma record;
        capacity += check_input_visibility_record(reader, p, &previous_end, &previous_token, &record);
    }
    bool valid = true;
    if (capacity != 0)
    {
        CheckInputVisibilityPragmas* history = BUSTER_ARENA_PUSH_ARRAY(reader->arena, CheckInputVisibilityPragmas, 1);
        CheckInputVisibilityPragma* records = history != NULL ? BUSTER_ARENA_PUSH_ARRAY(reader->arena, CheckInputVisibilityPragma, capacity) : NULL;
        CheckInputVisibilityState* stack = records != NULL ? BUSTER_ARENA_PUSH_ARRAY(reader->scratch, CheckInputVisibilityState, capacity) : NULL;
        uint32_t* links = stack != NULL && complete_tree ? BUSTER_ARENA_PUSH_ARRAY(reader->scratch, uint32_t, (uint64_t)reader->parser->tokens.count + 1) : NULL;
        const Parser* parser = reader->parser;
        uint8_t* skipped = stack != NULL && !complete_tree ? BUSTER_ARENA_PUSH_ARRAY(reader->scratch, uint8_t, parser->tokens.pragma_count) : NULL;
        valid = stack != NULL && (complete_tree ? links != NULL : skipped != NULL);
        if (valid)
        {
            if (skipped != NULL)
            {
                memset(skipped, 0, parser->tokens.pragma_count);
                // A valid visibility directive is an annotation token in Clang. When a preceding declarator lacks
                // its semicolon, recovery consumes that annotation without applying its push/pop. Its handler's
                // syntax warnings still exist. Find these insertion points in the monotone pragma column, without
                // rescanning all diagnostics for every directive.
                for (uint32_t d = 0; d < parser->diagnostic_count; d += 1)
                {
                    const ParseDiagnostic* diagnostic = parser->diagnostics + d;
                    if (!diagnostic->error || (diagnostic->message != PARSE_MESSAGE_EXPECTED_SEMI_AFTER_TOP_LEVEL_DECLARATOR &&
                                              diagnostic->message != PARSE_MESSAGE_EXPECTED_SEMI_AT_END_OF_DECLARATION))
                    {
                        continue;
                    }
                    uint32_t low = 0;
                    uint32_t high = parser->tokens.pragma_count;
                    while (low < high)
                    {
                        const uint32_t middle = low + (high - low) / 2;
                        const bool before = parser->tokens.pragma_positions[middle] < diagnostic->token;
                        low = before ? middle + 1 : low;
                        high = before ? high : middle;
                    }
                    for (uint32_t p = low; p < parser->tokens.pragma_count && parser->tokens.pragma_positions[p] == diagnostic->token && skipped[p] == 0; p += 1)
                    {
                        skipped[p] = 1;
                    }
                }
            }
            *history = (CheckInputVisibilityPragmas){ .records = records };
            previous_end = 0;
            previous_token = 0;
            uint32_t depth = 0;
            uint32_t cursor = 0;
            uint32_t group = BUSTER_CHECK_NONE;
            uint32_t structs = 0;
            CheckInputVisibilityState state = { 0 };
            for (uint32_t p = 0; p < reader->parser->tokens.pragma_count; p += 1)
            {
                CheckInputVisibilityPragma record;
                if (check_input_visibility_record(reader, p, &previous_end, &previous_token, &record))
                {
                    if (skipped != NULL && skipped[p] != 0 && record.warning != 1)
                    {
                        handled[p] = 1;
                        continue;
                    }
                    check_input_visibility_placement(reader, &record, links, &cursor, &group, &structs);
                    if (record.push)
                    {
                        stack[depth++] = state;
                        state = record.after;
                    }
                    else if (record.pop && depth != 0)
                    {
                        state = stack[--depth];
                    }
                    else if (record.pop)
                    {
                        record.error = true;
                        reader->output->visibility_error = true;
                        record.message = "#pragma visibility pop with no matching #pragma visibility push";
                        record.diagnostic_source = record.source + 3;
                    }
                    record.after = state;
                    records[history->count++] = record;
                }
            }
            reader->output->visibility_pragmas = history;
            for (uint32_t r = 0; r < history->count; r += 1)
            {
                handled[records[r].pragma] = 1;
            }
        }
    }
    if (!valid)
    {
        arena_pop_to(reader->arena, mark);
        reader->output->resource = true;
    }
    arena_pop_to(reader->scratch, temporary);
    return valid;
}

// The __private_extern__ state (CheckInput.private_visibility, BUSTER_CHECK_PRIVATE_*) of the entity of `token`, a
// linked declaration that says __private_extern__ if `private_extern` (#1447). The unit's first __private_extern__
// declaration makes the column. A definition saying __private_extern__ is hidden, and so is a variable's declaration saying no
// storage class after any of its entity's that did (`__private_extern__ int x; int x = 1;`, also after an extern one or a
// block's), but neither a function's (`__private_extern__ int f(void); int f(void) {...}` defines a default f) nor an
// extern one (`extern int x = 1;`); the declaration that defines the entity decides (a body, an initialized declaration,
// else the last tentative definition, `int x; __private_extern__ int x;`'s first).
static void check_input_visibility_private(CheckInputReader* reader, uint32_t token, bool private_extern)
{
    CheckInput* input = reader->output;
    const uint64_t count = (uint64_t)reader->parser->tokens.count + 1;
    if (input->private_visibility == NULL)
    {
        input->private_visibility = BUSTER_ARENA_PUSH_ARRAY(reader->arena, uint8_t, count);
        input->resource |= input->private_visibility == NULL;
        if (input->private_visibility != NULL)
        {
            memset(input->private_visibility, 0, count);
        }
    }
    if (input->private_visibility != NULL)
    {
        const uint32_t object = reader->objects[token];
        uint8_t state = input->private_visibility[object];
        const bool seen = (state & BUSTER_CHECK_PRIVATE_SEEN) != 0;
        const bool function = reader->declaration_kinds[token] == C_BINDING_FUNCTION;
        const bool hidden = private_extern || (!function && seen && !check_input_redeclaration_extern(reader->parser, token));
        // (A declaration's definition origin is the entity's definition's, once it has one: a tentative definition after
        // it, as `int x = 1; __private_extern__ int x; int x;`'s last, doesn't decide.)
        const bool defines = reader->definition_origins[token] == token + 1;
        const bool tentative = check_input_bit(input->declaration_bits, token, BUSTER_CHECK_BITS_TENTATIVE) && reader->definition_origins[token] == 0;
        state |= private_extern ? BUSTER_CHECK_PRIVATE_SEEN : 0;
        if (defines || tentative)
        {
            state = (uint8_t)(state & ~BUSTER_CHECK_PRIVATE_HIDDEN);
            state |= hidden ? BUSTER_CHECK_PRIVATE_HIDDEN : 0;
        }
        input->private_visibility[object] = state;
        input->private_visibility[token + 1] |= private_extern ? BUSTER_CHECK_PRIVATE_DECL : 0;
    }
}

// Pragmas from later declarations can affect tentative or deferred definitions. An external definition emitted
// when parsed already has its symbol's visibility. The definition's inline flags include earlier file-scope
// declarations that make it external under C99.
static bool check_input_visibility_definition_emitted(const CheckInputReader* reader, uint32_t token)
{
    const uint32_t definition = reader->definition_origins[token];
    if (definition == 0 || definition == token + 1)
    {
        return false;
    }
    const CheckInput* input = reader->output;
    const uint8_t flags = input->function_flags != NULL ? input->function_flags[definition - 1] : 0;
    return (flags & (CHECK_INPUT_FUNCTION_INLINE | CHECK_INPUT_FUNCTION_EXTERNAL_DEFINITION)) != CHECK_INPUT_FUNCTION_INLINE ||
           (BUSTER_CHECK_RARE(reader, declaration_flags, definition - 1) & BUSTER_CHECK_DECLARATION_GNU_INLINE) != 0;
}

static void check_input_visibility_declare(CheckInputReader* reader, uint32_t token, uint32_t point)
{
    const CheckInputVisibilityPragmas* history = reader->output->visibility_pragmas;
    uint32_t low = 0;
    uint32_t high = history != NULL ? history->count : 0;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        if (history->records[middle].token <= point)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    const bool private_extern = BUSTER_CHECK_RARE(reader, declaration_storage, token) == C_NAME_PRIVATE_EXTERN;
    const CheckInputVisibilityState pushed = low != 0 ? history->records[low - 1].after : (CheckInputVisibilityState){ 0 };
    CheckInputVisibilityState current = pushed.value != 0 && !check_input_visibility_definition_emitted(reader, token) ? pushed : (CheckInputVisibilityState){ 0 };
    const CheckInputAttributes* attributes = check_sparse_wide_present(reader->output->attributes) ? check_input_attributes_at(reader->output, token) : NULL;
    uint32_t written = BUSTER_CHECK_NONE;
    for (uint32_t a = 0; attributes != NULL && a < attributes->count; a += 1)
    {
        const CheckInputAttribute* attribute = attributes->records + a;
        if (attribute->kind == CHECK_ATTRIBUTE_VISIBILITY && !attribute->ignored)
        {
            current.value = check_input_visibility_name(attribute->text);
            written = attribute->first;
            current.source = parse_source_index(&reader->parser->tokens, written);
        }
    }
    const uint32_t object = reader->objects[token];
    const bool explicit_visibility = written != BUSTER_CHECK_NONE;
    const bool linked = check_input_linkage(reader->declaration_bits, token) == 2 && object != 0 && object <= reader->parser->tokens.count;
    const bool publish = linked && current.value != 0;
    // From the unit's first __private_extern__ declaration on, every linked declaration has its say in its entity's
    // __private_extern__ state (check_input_visibility_private), a lane's too (a lane copies the top level's column).
    const bool private_state = linked && (private_extern || reader->output->private_visibility != NULL);
    // Linked declarations may otherwise merge in a lane, but symbol visibility is source-ordered shared state.
    check_input_lane_refuse(reader, reader->lane && (publish || private_state), "a body's linked declaration needs source-order visibility");
    if (!reader->lane && private_state && !reader->output->resource)
    {
        check_input_visibility_private(reader, token, private_extern);
    }
    if (!reader->lane && publish)
    {
        if (reader->output->object_visibility == NULL)
        {
            reader->output->object_visibility = BUSTER_ARENA_PUSH_ARRAY(reader->arena, uint8_t, (uint64_t)reader->parser->tokens.count + 1);
            reader->output->resource |= reader->output->object_visibility == NULL;
            if (!reader->output->resource)
            {
                memset(reader->output->object_visibility, 0, (uint64_t)reader->parser->tokens.count + 1);
            }
        }
        if (!reader->output->resource && !check_sparse_present(reader->visibility_sources))
        {
            reader->output->resource |= !check_sparse_reserve(reader->arena, &reader->visibility_source_pool, &reader->visibility_sources, 1,
                                                            reader->parser->tokens.count, arena_untouched(reader->arena), false);
        }
        if (!reader->output->resource)
        {
            const uint8_t previous = reader->output->object_visibility[object];
            if (explicit_visibility && previous != 0 && previous != current.value)
            {
                const uint32_t before = reader->output->report_count;
                check_input_report(reader, token, CHECK_INPUT_REDECLARATION);
                if (before < reader->output->report_count)
                {
                    CheckInputReport* report = reader->output->reports + before;
                    // Attribute parsing precedes merging the complete declaration, even for a prefix spelling.
                    report->completion = point;
                    report->detail = CHECK_REDECLARATION_VISIBILITY;
                    report->attribute = written;
                    report->note_token = check_sparse_get(reader->visibility_sources, object);
                }
            }
            else if (previous == 0 || explicit_visibility)
            {
                // A compatible explicit spelling replaces an inherited one. A pragma only supplies visibility
                // when the declaration has no earlier visibility to inherit.
                reader->output->object_visibility[object] = current.value;
                check_sparse_set(reader->visibility_source_pool, reader->visibility_sources, object, current.source);
            }
        }
    }
}
