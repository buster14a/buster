// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// A checked, complete-declaration prefix of a failed parse, for diagnostic ordering only. Scalar recovery replaces
// the entire malformed top-level declaration with ERROR leaves and removes its bindings. Earlier declarations keep
// their trees, but parse_translation_unit deliberately omits postorder/sizes after any error. This adapter validates
// the surviving forest and builds those two columns without modifying or reparsing the original input.
//
// A READY prefix is not acceptance of the translation unit: the caller must retain every original parse diagnostic
// and its failing status. In particular, an earlier semantic error inside the malformed declaration is unavailable;
// recovery erased the whole declaration. A complete declaration whose only errors are unknown type specifiers or
// missing parameter types can retain its tree and use int for those types, as clang's recovery does. The prefix never guesses
// missing punctuation or revives erased nodes.
// Elaborate it with check_input_prefix, not check_input: tentative objects may acquire a complete type later in the
// original unit, so end-of-translation-unit obligations must not run on this view. Operation-site checks still run.
// Include after c_parser.c. The view borrows no owning Parser arenas: release the caller's output arena, never call
// parse_release on the view. Its source indices refer to the original preprocessor output and its token indices stay
// unchanged. Output and scratch are distinct arenas. Output storage must remain alive through checking; all scratch
// storage is restored on every outcome.

#ifndef BUSTER_CHECK_PREFIX_IMPLEMENTATION
#define BUSTER_CHECK_PREFIX_IMPLEMENTATION 1

typedef enum CheckPrefixStatus
{
    CHECK_PREFIX_READY,
    CHECK_PREFIX_EMPTY,
    CHECK_PREFIX_UNAVAILABLE,
    CHECK_PREFIX_INVALID,
    CHECK_PREFIX_RESOURCE,
} CheckPrefixStatus;

typedef struct CheckPrefix CheckPrefix;
struct CheckPrefix
{
    Parser parser;
    CheckPrefixStatus status;
    // The first original parse error's diagnostic index, or BUSTER_PARSE_NONE. Warnings do not cut the prefix.
    uint32_t diagnostic;
    // The retained half-open token range is [0, end). On failure it is empty.
    uint32_t end;
};

typedef struct CheckPrefixFrame CheckPrefixFrame;
struct CheckPrefixFrame
{
    uint32_t token;
    uint32_t child;
    uint32_t first;
    bool emitted;
};

static void* check_prefix_column(Arena* arena, uint32_t count, uint32_t size)
{
    const uint64_t slots = (uint64_t)count + 2 * BUSTER_PARSE_TOKEN_PADDING;
    uint8_t* bytes = arena_push_array(arena, slots, size, 64);
    if (bytes != 0)
    {
        memset(bytes, 0, slots * size);
    }
    return bytes != 0 ? bytes + BUSTER_PARSE_TOKEN_PADDING * size : 0;
}

// Bounded explicit DFS proves both the forest and its contiguous source intervals. Visiting children in token order
// must reproduce 0..count-1 in order when each parent's own token is inserted among them. That rules out interleaved
// subtrees, cycles, missing nodes and multiple visits before any untrusted postorder is given to the checker.
static CheckPrefixStatus check_prefix_order(Parser* view, Arena* scratch)
{
    const uint32_t count = view->tokens.count;
    const uint64_t slots = (uint64_t)count + 1;
    uint32_t* first = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* next = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, count);
    uint8_t* seen = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, count);
    CheckPrefixFrame* stack = BUSTER_ARENA_PUSH_ARRAY(scratch, CheckPrefixFrame, slots);
    CheckPrefixStatus status = first != 0 && next != 0 && seen != 0 && stack != 0 ? CHECK_PREFIX_READY : CHECK_PREFIX_RESOURCE;
    if (status == CHECK_PREFIX_READY)
    {
        memset(first, 0xff, slots * sizeof(uint32_t));
        memset(seen, 0, count);
        for (uint32_t token = count; token-- > 0;)
        {
            const uint32_t parent = view->tree.parents[token];
            const uint32_t slot = parent == BUSTER_PARSE_ROOT ? count : parent;
            next[token] = first[slot];
            first[slot] = token;
        }
        uint32_t position = 0;
        uint32_t source = 0;
        for (uint32_t root = first[count]; status == CHECK_PREFIX_READY && root != BUSTER_PARSE_NONE; root = next[root])
        {
            uint32_t depth = 1;
            seen[root] = 1;
            stack[0] = (CheckPrefixFrame){ .token = root, .child = first[root], .first = position };
            while (status == CHECK_PREFIX_READY && depth != 0)
            {
                CheckPrefixFrame* frame = stack + depth - 1;
                const uint32_t token = frame->token;
                const uint32_t child = frame->child;
                if (child == BUSTER_PARSE_NONE || child > token)
                {
                    if (!frame->emitted)
                    {
                        status = source == token ? CHECK_PREFIX_READY : CHECK_PREFIX_INVALID;
                        source += 1;
                        frame->emitted = true;
                    }
                }
                if (status == CHECK_PREFIX_READY && child != BUSTER_PARSE_NONE)
                {
                    if (seen[child] || depth >= count)
                    {
                        status = CHECK_PREFIX_INVALID;
                    }
                    else
                    {
                        frame->child = next[child];
                        seen[child] = 1;
                        stack[depth] = (CheckPrefixFrame){ .token = child, .child = first[child], .first = position };
                        depth += 1;
                    }
                }
                else if (status == CHECK_PREFIX_READY)
                {
                    if (position >= count)
                    {
                        status = CHECK_PREFIX_INVALID;
                    }
                    else
                    {
                        view->postorder[position] = token;
                        view->sizes[position] = position - frame->first + 1;
                        position += 1;
                        depth -= 1;
                    }
                }
            }
        }
        if (status == CHECK_PREFIX_READY && (position != count || source != count))
        {
            status = CHECK_PREFIX_INVALID;
        }
    }
    return status;
}

// Whether a parse diagnostic is a parameter's missing or unknown type, which the parser read in place as clang's does
// (its recovered parameter is `int`).
static bool check_prefix_parameter_error(const ParseDiagnostic* diagnostic)
{
    return diagnostic->parameter_type && (diagnostic->message == PARSE_MESSAGE_TYPE_SPECIFIER_REQUIRED || diagnostic->message == PARSE_MESSAGE_TYPE_SPECIFIER_MISSING ||
                                          diagnostic->message == PARSE_MESSAGE_UNKNOWN_TYPE_NAME);
}

// An unknown type already parsed as a specifier has a complete declaration tree. As for an unknown parameter
// type, clang retains that declaration with a recovered int type; it need not cut off later diagnostics (#2509).
static bool check_prefix_type_error(const Parser* parser, const ParseDiagnostic* diagnostic)
{
    const uint32_t token = diagnostic->token;
    const bool implicit = parser->language.standard >= 1999 &&
                          diagnostic->declaration_type && diagnostic->argument < parser->tokens.count &&
                          (parser->tokens.kinds[diagnostic->argument] == PARSE_KIND_ATTRIBUTE ||
                           (parser->tokens.kinds[diagnostic->argument] == PARSE_KIND_L_SQUARE && parser->tree.roles[diagnostic->argument] == PARSE_ROLE_OPEN_ATTRIBUTE_SPECIFIER)) &&
                          (diagnostic->message == PARSE_MESSAGE_TYPE_SPECIFIER_MISSING || diagnostic->message == PARSE_MESSAGE_TYPE_SPECIFIER_REQUIRED);
    const bool attribute = diagnostic->attribute_prefix && diagnostic->message == PARSE_MESSAGE_ATTRIBUTE_LIST_NOT_ALLOWED &&
                           token < parser->tokens.count && parser->tokens.kinds[token] == PARSE_KIND_L_SQUARE &&
                           parser->tree.roles[token] == PARSE_ROLE_OPEN_ATTRIBUTE_SPECIFIER;
    const bool result = check_prefix_parameter_error(diagnostic) || implicit || attribute ||
                        (diagnostic->message == PARSE_MESSAGE_UNKNOWN_TYPE_NAME && token < parser->tokens.count &&
                         parser->tokens.kinds[token] == PARSE_KIND_IDENTIFIER && parser->tree.roles[token] == PARSE_ROLE_SPECIFIER);
    return result;
}

static CheckPrefixStatus check_prefix_make(CheckPrefix* prefix, const Parser* parser, Arena* output, Arena* scratch)
{
    const uint64_t output_mark = output->length;
    const uint64_t scratch_mark = scratch->length;
    *prefix = (CheckPrefix){ .status = CHECK_PREFIX_UNAVAILABLE, .diagnostic = BUSTER_PARSE_NONE };
    const uint32_t count = parser->tokens.count;
    uint32_t limit = count;
    uint32_t first_error = count;
    bool parameter_types = false;
    uint32_t end = 0;
    if (output == scratch)
    {
        prefix->status = CHECK_PREFIX_INVALID;
    }
    else if (parser->errors != 0 && parser->fatal == PARSE_MESSAGE_NONE)
    {
        prefix->status = CHECK_PREFIX_INVALID;
        if (count <= BUSTER_PARSE_MAX_TOKENS && parser->diagnostics != 0 && parser->diagnostic_count <= parser->diagnostic_capacity &&
            parser->tokens.kinds != 0 && parser->tokens.names != 0 && parser->tokens.sources != 0 && parser->tokens.flags != 0 &&
            parser->tree.roles != 0 && parser->tree.parents != 0 && parser->tree.depths != 0 &&
            (parser->tokens.pragma_count == 0 || (parser->tokens.pragma_sources != 0 && parser->tokens.pragma_positions != 0)))
        {
            for (uint32_t i = 0; i < parser->diagnostic_count; i += 1)
            {
                const ParseDiagnostic* diagnostic = parser->diagnostics + i;
                const uint32_t at = diagnostic->token < count ? diagnostic->token : count;
                const bool parameter = check_prefix_parameter_error(diagnostic);
                if (diagnostic->error && (prefix->diagnostic == BUSTER_PARSE_NONE || at < first_error))
                {
                    prefix->diagnostic = i;
                    first_error = at;
                    parameter_types = parameter;
                }
                parameter_types |= diagnostic->error && parameter;
                if (diagnostic->error && !check_prefix_type_error(parser, diagnostic) && at < limit)
                {
                    limit = at;
                }
            }
            if (prefix->diagnostic != BUSTER_PARSE_NONE)
            {
                prefix->status = CHECK_PREFIX_EMPTY;
                for (uint32_t token = 0; token < limit; token += 1)
                {
                    const uint8_t role = parser->tree.roles[token];
                    if (role == PARSE_ROLE_ERROR)
                    {
                        limit = token;
                    }
                    else if (parser->tree.parents[token] == BUSTER_PARSE_ROOT && parser->tree.depths[token] == 0 &&
                             (role == PARSE_ROLE_TERMINATOR || role == PARSE_ROLE_CLOSE_BODY))
                    {
                        end = token + 1;
                    }
                }
                if (end != 0)
                {
                    prefix->status = CHECK_PREFIX_READY;
                }
            }
        }
    }
    for (uint32_t token = 0; prefix->status == CHECK_PREFIX_READY && token < count; token += 1)
    {
        const uint32_t parent = parser->tree.parents[token];
        if (token < end)
        {
            const uint8_t role = parser->tree.roles[token];
            const uint8_t kind = parser->tokens.kinds[token];
            const bool root = parent == BUSTER_PARSE_ROOT;
            if (kind == PARSE_KIND_END || kind >= PARSE_KIND_COUNT || role <= PARSE_ROLE_ERROR || role >= PARSE_ROLE_COUNT ||
                (!root && parent >= end) || parent == token ||
                (root && (parser->tree.depths[token] != 0 || (role != PARSE_ROLE_TERMINATOR && role != PARSE_ROLE_CLOSE_BODY))))
            {
                prefix->status = CHECK_PREFIX_INVALID;
            }
            else if ((!root && parser->tree.depths[parent] > parser->tree.depths[token]) ||
                     (parse_role_rules[role] == PARSE_RULE_OPENER && (root || parent < token || parser->tree.roles[parent] != parse_closer_roles[role])))
            {
                prefix->status = CHECK_PREFIX_INVALID;
            }
        }
        else if (parent < end)
        {
            // No discarded token may still be part of a retained declaration.
            prefix->status = CHECK_PREFIX_INVALID;
        }
    }
    if (prefix->status == CHECK_PREFIX_READY)
    {
        Parser* view = &prefix->parser;
        view->options = parser->options;
        view->options.tree_only = false;
        view->language = parser->language;
        // Later private views may reparse this prefix (#2748). Keep the meaning table's bounds and predefined names even
        // though checking this tree alone needs no mutable table of its own.
        view->meanings = parser->meanings;
        view->preprocessor = parser->preprocessor;
        view->typo_sources = parser->typo_sources;
        view->typo_count = parser->typo_count;
        view->invalid_call_sources = parser->invalid_call_sources;
        view->invalid_call_values = parser->invalid_call_values;
        view->invalid_call_count = parser->invalid_call_count;
        view->prefix_view = true;
        view->recovered_parameter_types = parameter_types && end > first_error;
        memcpy(view->predeclared, parser->predeclared, sizeof(view->predeclared));
        view->tokens.count = end;
        view->tokens.capacity = end;
        view->tokens.kinds = check_prefix_column(output, end, sizeof(uint8_t));
        view->tokens.names = check_prefix_column(output, end, sizeof(uint32_t));
        view->tokens.identity_sources = false;
        view->tokens.sources = check_prefix_column(output, end, sizeof(uint32_t));
        view->tokens.flags = check_prefix_column(output, end, sizeof(uint8_t));
        view->tree.roles = check_prefix_column(output, end, sizeof(uint8_t));
        view->tree.parents = check_prefix_column(output, end, sizeof(uint32_t));
        view->tree.depths = check_prefix_column(output, end, sizeof(uint32_t));
        view->postorder = check_prefix_column(output, end, sizeof(uint32_t));
        view->sizes = check_prefix_column(output, end, sizeof(uint32_t));
        if (view->tokens.kinds == 0 || view->tokens.names == 0 || view->tokens.sources == 0 || view->tokens.flags == 0 || view->tree.roles == 0 ||
            view->tree.parents == 0 || view->tree.depths == 0 || view->postorder == 0 || view->sizes == 0)
        {
            prefix->status = CHECK_PREFIX_RESOURCE;
        }
        else
        {
            memcpy(view->tokens.kinds, parser->tokens.kinds, end);
            memcpy(view->tokens.names, parser->tokens.names, (uint64_t)end * sizeof(uint32_t));
            parse_copy_sources(view->tokens.sources, &parser->tokens, 0, end);
            memcpy(view->tokens.flags, parser->tokens.flags, end);
            memcpy(view->tree.roles, parser->tree.roles, end);
            memcpy(view->tree.parents, parser->tree.parents, (uint64_t)end * sizeof(uint32_t));
            memcpy(view->tree.depths, parser->tree.depths, (uint64_t)end * sizeof(uint32_t));
            // An unknown type has already been diagnosed by the original parser. Its exact specifier
            // token becomes int only in this private checking view, as clang's recovery does; no other
            // unknown identifier, source location or original diagnostic is changed.
            uint8_t* recovered_types = NULL;
            for (uint32_t d = 0; prefix->status == CHECK_PREFIX_READY && d < parser->diagnostic_count; d += 1)
            {
                const ParseDiagnostic* diagnostic = parser->diagnostics + d;
                const uint32_t token = diagnostic->token;
                if (diagnostic->error && diagnostic->message == PARSE_MESSAGE_UNKNOWN_TYPE_NAME && token < end &&
                    view->tokens.kinds[token] == PARSE_KIND_IDENTIFIER && view->tree.roles[token] == PARSE_ROLE_SPECIFIER)
                {
                    view->tokens.kinds[token] = PARSE_KIND_TYPE;
                    view->tokens.names[token] = C_NAME_INT;
                    if (!diagnostic->parameter_type)
                    {
                        recovered_types = recovered_types != NULL ? recovered_types : check_prefix_column(output, end, sizeof(uint8_t));
                        prefix->status = recovered_types != NULL ? CHECK_PREFIX_READY : CHECK_PREFIX_RESOURCE;
                        if (recovered_types != NULL)
                        {
                            recovered_types[token] = diagnostic->attribute_operand_type ? PARSE_RECOVERED_TYPE_ATTRIBUTE_OPERAND : PARSE_RECOVERED_TYPE_UNKNOWN;
                        }
                    }
                }
                else if (diagnostic->error && diagnostic->declaration_type && diagnostic->argument < end && token < end &&
                         check_prefix_type_error(parser, diagnostic))
                {
                    recovered_types = recovered_types != NULL ? recovered_types : check_prefix_column(output, end, sizeof(uint8_t));
                    prefix->status = recovered_types != NULL ? CHECK_PREFIX_READY : CHECK_PREFIX_RESOURCE;
                    if (recovered_types != NULL)
                    {
                        recovered_types[diagnostic->argument] = PARSE_RECOVERED_TYPE_IMPLICIT_INT;
                    }
                }
            }
            view->recovered_types = recovered_types;
            // Pragma positions are monotone. A pragma exactly at end belongs to the excluded declaration.
            while (view->tokens.pragma_count < parser->tokens.pragma_count && parser->tokens.pragma_positions[view->tokens.pragma_count] < end)
            {
                view->tokens.pragma_count += 1;
            }
            view->tokens.pragma_positions = parser->tokens.pragma_positions;
            view->tokens.pragma_sources = parser->tokens.pragma_sources;
            prefix->status = prefix->status == CHECK_PREFIX_READY ? check_prefix_order(view, scratch) : prefix->status;
        }
    }
    arena_pop_to(scratch, scratch_mark);
    if (prefix->status == CHECK_PREFIX_READY)
    {
        prefix->end = end;
    }
    else
    {
        arena_pop_to(output, output_mark);
        prefix->parser = (Parser){ 0 };
    }
    return prefix->status;
}

// The prefix view of `parser` where its first error is a recoverable missing or unknown type, which the view reads as
// `int` with every declaration before the first structural error: the driver takes it before
// a repair view (check_repair_make), which would end at that parameter's declaration, so that each parameter's typo is
// searched (#1447, check_input_parameter_typo) and the later declarations are checked. Whether it made one; `output` is
// restored where it didn't.
static bool check_prefix_type_view(CheckPrefix* prefix, const Parser* parser, Arena* output, Arena* scratch)
{
    const uint64_t output_mark = output->length;
    bool first = parser->errors != 0 && parser->diagnostics != 0 && parser->diagnostic_count <= parser->diagnostic_capacity;
    uint32_t at = UINT32_MAX;
    for (uint32_t i = 0; first && i < parser->diagnostic_count; i += 1)
    {
        const ParseDiagnostic* diagnostic = parser->diagnostics + i;
        const bool recoverable = check_prefix_type_error(parser, diagnostic);
        const bool earlier = diagnostic->error && diagnostic->token < at;
        first = earlier ? recoverable : first;
        at = earlier ? diagnostic->token : at;
    }
    const bool result = first && at != UINT32_MAX && check_prefix_make(prefix, parser, output, scratch) == CHECK_PREFIX_READY;
    if (!result)
    {
        arena_pop_to(output, output_mark);
        *prefix = (CheckPrefix){ 0 };
    }
    return result;
}

// A failed parse read as clang's recovery reads it (#147): where a declaration's `;` is missing before a declaration
// specifier, clang's ParseDeclGroup goes on as if the `;` were there (ParseDiagnostic.resumed), so its later
// declarations are checked as any others, the one before the specifier and those after it. This view puts a synthetic
// `;` before each such specifier, the parse's every one before its first other error, and parses it again; a missing
// `;` in a body, which the parser's recovery skips with the rest of its top-level declaration, shows up in the next
// round's parse. A view without errors is checked whole, as a prefix is (no translation-unit end); one with errors
// takes the prefix and repair views of its own first error in the original's place. The view's token indices are its
// own: the original's past a synthetic `;` move up by one. The synthetic `;`s have no spelling of their own: each takes
// the following token's source, as clang's diagnostics of the recovery point there.
//
// The parse's diagnostics as clang's parser gives them are the missing `;`s' errors, each round's, and the last view's,
// at the original's tokens (`diagnostics`): those of a body after its first missing `;`, which the original's recovery
// skipped, among them. READY means at least one `;` was put in. Its columns and diagnostics live in `output`; scratch is
// restored on every outcome.
typedef struct CheckResumed CheckResumed;
struct CheckResumed
{
    Parser parser;
    CheckPrefixStatus status;
    // The synthetic `;`s put in, in all.
    uint32_t inserted;
    // Tokens removed from malformed K&R parameter declaration tails.
    uint32_t discarded;
    ParseDiagnostic* diagnostics;
    uint32_t diagnostic_count;
};

// A change to the original's tokens that a view starts from (#1447, check_driver_typo_edits): the name at `token` read
// as another token (`kind` and `name`: a keyword, or a typedef's name) where `end` is 0, as clang's parser reads the
// statement again with its typo's correction; or the tokens [token, end) left out, as clang's skips an invalid
// expression statement's rest to its `;`. Edits are in token order and don't overlap.
typedef struct CheckPrefixEdit CheckPrefixEdit;
struct CheckPrefixEdit
{
    uint32_t token;
    uint32_t end;
    uint32_t name;
    uint8_t kind;
    uint8_t flags;
};

// A tentative typo's tail (#1447, check_driver_typo_tail): `end` answers, for an error of a view whose tokens'
// originals `origin` has (NULL for the original's own), the token that ends the tail the view leaves out, or 0 where the
// error is no such tail; the tail starts at `*begin`, which it sets (the error's token, or before it), and `*name` is the
// name it is of. The view takes each one as it takes a missing `;`: its diagnostic is pending at the tail's start with
// ParseDiagnostic.tail and the name as its argument, so that one pass finds a body's every one.
typedef struct CheckPrefixTails CheckPrefixTails;
struct CheckPrefixTails
{
    uint32_t (*end)(const Parser* view, const uint32_t* origin, ParseDiagnostic* diagnostic, uint32_t* begin, uint32_t* name, const void* context);
    const void* context;
};

// The rounds of insertions a view takes, each a parse of the whole unit: one for the file scope's missing `;`s, which the
// original parse reports all of, and one more for each body's in turn, so a body with k of them takes k rounds. They go
// on until a round finds none, within a budget of this many times the unit's tokens parsed in all: past it, the last
// view stands, with its errors (its own prefix and repair views), as a unit's resources would end it.
#define BUSTER_CHECK_RESUME_WORK 256

// Whether a pragma just before `token` comes between a missing `;` and the specifier after it as clang's parser's
// annotation token (`#pragma weak`, `GCC visibility`, `pack`...), so that its recovery skips the declaration instead: any
// but those its preprocessor takes alone (`message`, the diagnostic ones, `GCC warning` and the like).
static bool check_prefix_pragma_between(const Parser* view, uint32_t token)
{
    const Preprocessor* pp = view->preprocessor;
    uint32_t low = 0;
    uint32_t high = view->tokens.pragma_count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        const bool before = view->tokens.pragma_positions[middle] < token;
        low = before ? middle + 1 : low;
        high = before ? high : middle;
    }
    bool between = false;
    for (uint32_t k = low; pp != 0 && !between && k < view->tokens.pragma_count && view->tokens.pragma_positions[k] == token; k += 1)
    {
        const uint32_t hash = view->tokens.pragma_sources[k];
        uint32_t end = hash;
        const bool pragma = parse_pragma_at(&pp->output, hash, &end);
        const bool vendor = pragma && (pp_token_is_name(pp, &pp->output, hash + 2, end, "GCC") || pp_token_is_name(pp, &pp->output, hash + 2, end, "clang"));
        const uint32_t name = vendor ? hash + 3 : hash + 2;
        const bool preprocessor = pragma && (pp_token_is_name(pp, &pp->output, name, end, "message") || pp_token_is_name(pp, &pp->output, name, end, "diagnostic") ||
                                             pp_token_is_name(pp, &pp->output, name, end, "warning") || pp_token_is_name(pp, &pp->output, name, end, "error") ||
                                             pp_token_is_name(pp, &pp->output, name, end, "poison") || pp_token_is_name(pp, &pp->output, name, end, "system_header") ||
                                             pp_token_is_name(pp, &pp->output, name, end, "dependency") || pp_token_is_name(pp, &pp->output, name, end, "push_macro") ||
                                             pp_token_is_name(pp, &pp->output, name, end, "pop_macro"));
        between = !preprocessor;
    }
    return between;
}

static uint32_t check_prefix_resume_begin(const ParseDiagnostic* diagnostic, uint32_t at)
{
    return diagnostic->resume_begin == BUSTER_PARSE_NONE ? 0 : diagnostic->resume_begin != 0 ? diagnostic->resume_begin : at;
}

static bool check_prefix_rejected_enum_suffix(const Parser* view, const ParseDiagnostic* diagnostic)
{
    return diagnostic != NULL && (diagnostic->message == PARSE_MESSAGE_EXPECTED_IDENTIFIER_OR_PAREN || diagnostic->message == PARSE_MESSAGE_EXPECTED_MEMBER_NAME) &&
           diagnostic->resume_end > diagnostic->token && diagnostic->token < view->tokens.count &&
           diagnostic->argument < diagnostic->token && view->tokens.kinds[diagnostic->argument] == PARSE_KIND_ENUM;
}

// Whether the view's parse puts a `;` before diagnostic `d`'s token: a resumed error before `limit`, its first other, with no
// pragma between (check_prefix_pragma_between).
static bool check_prefix_resumes(const Parser* view, const ParseDiagnostic* diagnostic, uint32_t limit)
{
    const uint32_t at = diagnostic->resume_at != 0 ? diagnostic->resume_at : diagnostic->token;
    const uint32_t begin = check_prefix_resume_begin(diagnostic, at);
    bool valid = diagnostic->error && (diagnostic->resumed || diagnostic->resume_colon) && diagnostic->token < limit && diagnostic->token != 0 &&
                 diagnostic->token <= at && at < view->tokens.count && begin <= at &&
                 (view->tokens.pragma_count == 0 || !check_prefix_pragma_between(view, begin));
    if (valid && diagnostic->resume_end != 0)
    {
        valid = diagnostic->resume_end >= at && diagnostic->resume_end <= view->tokens.count;
        valid &= !diagnostic->resume_delete || diagnostic->resume_end > begin;
        // Do not move an annotation out of a discarded K&R tail. Those pragmas need their own parser recovery.
        uint32_t low = 0;
        uint32_t high = view->tokens.pragma_count;
        while (low < high)
        {
            const uint32_t middle = low + (high - low) / 2;
            const bool before = view->tokens.pragma_positions[middle] < begin;
            low = before ? middle + 1 : low;
            high = before ? high : middle;
        }
        valid &= low == view->tokens.pragma_count || view->tokens.pragma_positions[low] >= diagnostic->resume_end;
    }
    valid &= !diagnostic->resume_delete || diagnostic->resume_end != 0;
    valid &= diagnostic->resume_begin == 0 || (diagnostic->resume_delete && diagnostic->resume_end != 0);
    if (valid && diagnostic->message == PARSE_MESSAGE_EXPECTED_MEMBER_NAME && !check_prefix_rejected_enum_suffix(view, diagnostic))
    {
        const uint32_t end = diagnostic->publication;
        valid = at == diagnostic->token && view->tokens.kinds[at] == PARSE_KIND_L_SQUARE && end > at + 1 && end < view->tokens.count &&
                view->tokens.kinds[end - 1] == PARSE_KIND_R_SQUARE && view->tokens.kinds[end] == PARSE_KIND_SEMI;
    }
    valid &= diagnostic->resume_closers <= 2;
    valid &= diagnostic->resume_follow == 0 || diagnostic->resume_follow == PARSE_MESSAGE_EXPECTED_STATEMENT ||
             diagnostic->resume_follow == PARSE_MESSAGE_EXPECTED_SEMI_AT_END_OF_DECLARATION;
    valid &= !diagnostic->resume_follow || (diagnostic->resume_closers != 0 && !diagnostic->resume_delete &&
                                              diagnostic->resume_end < view->tokens.count &&
                                              view->tokens.kinds[diagnostic->resume_end] == PARSE_KIND_R_BRACE);
    const uint32_t callee = diagnostic->resume_callee;
    valid = valid && (!diagnostic->resume_call || (diagnostic->resume_delete && begin <= callee && callee <= diagnostic->token && callee + 2 < diagnostic->resume_end &&
                                         diagnostic->resume_end <= view->tokens.count &&
                                         view->tokens.kinds[callee] == PARSE_KIND_IDENTIFIER &&
                                         view->tokens.kinds[callee + 1] == PARSE_KIND_L_PAREN &&
                                         (diagnostic->resume_call_semi ? diagnostic->resume_end < view->tokens.count &&
                                                                         view->tokens.kinds[diagnostic->resume_end] == PARSE_KIND_SEMI :
                                                                         view->tokens.kinds[diagnostic->resume_end - 1] == PARSE_KIND_R_PAREN)));
    const uint32_t tail = diagnostic->resume_call_tail;
    const uint32_t closer = diagnostic->resume_end - !diagnostic->resume_call_semi;
    valid &= !diagnostic->resume_call_semi || (diagnostic->resume_call && diagnostic->resume_call_value);
    valid = valid && (!diagnostic->resume_call || (tail > diagnostic->token && tail <= closer &&
                      (tail == closer || (diagnostic->resume_call_value && view->tokens.kinds[tail] == PARSE_KIND_COMMA))));
    valid = valid && (!diagnostic->resume_call || !diagnostic->resume_call_value ||
                      (diagnostic->token >= callee + 2 && (diagnostic->token == callee + 2 || view->tokens.kinds[diagnostic->token - 1] == PARSE_KIND_COMMA)));
    valid = valid && (!diagnostic->resume_call || diagnostic->resume_call_value ||
                      (diagnostic->token == callee && diagnostic->resume_end < view->tokens.count &&
                       view->tokens.kinds[diagnostic->resume_end] == PARSE_KIND_SEMI));
    return valid;
}

// An attributed call's prefix, proven by the driver's backward list walk and forward argument delimiter check. Its
// arguments were read before the declarator failed, even though the call's own arguments remain unread.
static uint32_t check_prefix_call_attributes(const ParseDiagnostic* diagnostic)
{
    const bool retained = diagnostic->resume_call && !diagnostic->resume_call_value && diagnostic->resume_begin != 0 &&
                          diagnostic->resume_begin < diagnostic->resume_callee;
    return retained ? diagnostic->resume_callee - diagnostic->resume_begin : 0;
}

// Keep the call through the first token of its rejected argument, which becomes a missing operand.
// A lookup-only call keeps just the name and opening parenthesis.
static uint32_t check_prefix_call_prefix(const ParseDiagnostic* diagnostic)
{
    return diagnostic->resume_call_value ? diagnostic->token - diagnostic->resume_callee + 1 : 2;
}

// The checker cuts this leaf and its parents as an invalid use. An operand uses the parser's numeric
// token for false, which needs no source spelling. A member uses an identifier without a name.
static void check_prefix_missing_operand(ParseTokens* tokens, uint32_t at, bool member)
{
    tokens->kinds[at] = member ? PARSE_KIND_IDENTIFIER : PARSE_KIND_NUMBER;
    tokens->names[at] = member ? 0 : C_NAME_FALSE;
    tokens->flags[at] = BUSTER_PARSE_RECOVERY_ARGUMENT;
}

// `diagnostic` at the original's tokens, from a view's whose tokens' originals `origin` has (a synthetic `;`'s, the
// token after it). Without `origin`, it is already at the original's tokens.
static ParseDiagnostic check_prefix_original_diagnostic(const ParseDiagnostic* diagnostic, const uint32_t* origin, uint32_t count, uint32_t original_count)
{
    ParseDiagnostic result = *diagnostic;
    if (origin != 0)
    {
        result.token = diagnostic->token < count ? origin[diagnostic->token] : original_count;
        result.argument = diagnostic->argument < count ? origin[diagnostic->argument] : diagnostic->argument;
        result.note = diagnostic->note < count ? origin[diagnostic->note] : diagnostic->note;
        result.publication = diagnostic->publication != 0 ? (diagnostic->publication < count ? origin[diagnostic->publication] : original_count) : 0;
        result.fixit_type_end = diagnostic->fixit_type_end != 0 && diagnostic->fixit_type_end <= count ? origin[diagnostic->fixit_type_end - 1] + 1 : 0;
        result.resume_callee = diagnostic->resume_call && diagnostic->resume_callee < count ? origin[diagnostic->resume_callee] : diagnostic->resume_callee;
        result.attribute_operand_end = diagnostic->attribute_operand_end != 0 && diagnostic->attribute_operand_end < count ?
                                       origin[diagnostic->attribute_operand_end] : diagnostic->attribute_operand_end;
        result.attribute_string_first = diagnostic->attribute_string_first != 0 ? origin[diagnostic->attribute_string_first] : 0;
        result.parameter_declarator = diagnostic->parameter_declarator != 0 ? origin[diagnostic->parameter_declarator] : 0;
        result.recovery_expression_begin = diagnostic->recovery_expression_begin != 0 && diagnostic->recovery_expression_begin < count ?
                                           origin[diagnostic->recovery_expression_begin] : diagnostic->recovery_expression_begin;
    }
    result.resumed = false;
    result.resume_delete = false;
    result.resume_attribute_operand = false;
    result.resume_end = 0;
    result.resume_begin = 0;
    result.resume_at = 0;
    result.resume_closers = 0;
    result.resume_follow = 0;
    result.resume_call_tail = 0;
    result.resume_operand = false;
    result.resume_colon = false;
    result.resume_discarded_item = false;
    result.resume_terminate = false;
    return result;
}

// Sorts `items` by their tokens, stably (a bottom-up merge through `temporary`, of as many): the missing `;`s' errors come
// round by round, each round's in order.
static void check_prefix_sort_diagnostics(ParseDiagnostic* items, ParseDiagnostic* temporary, uint32_t count)
{
    ParseDiagnostic* from = items;
    ParseDiagnostic* to = temporary;
    for (uint32_t width = 1; width < count; width *= 2)
    {
        for (uint32_t left = 0; left < count; left += 2 * width)
        {
            const uint32_t middle = left + width < count ? left + width : count;
            const uint32_t right = middle + width < count ? middle + width : count;
            uint32_t a = left;
            uint32_t b = middle;
            for (uint32_t k = left; k < right; k += 1)
            {
                const bool take_a = a < middle && (b >= right || from[a].token <= from[b].token);
                to[k] = take_a ? from[a] : from[b];
                a += take_a;
                b += !take_a;
            }
        }
        ParseDiagnostic* swap = from;
        from = to;
        to = swap;
    }
    if (from != items && count != 0)
    {
        memcpy(items, from, (uint64_t)count * sizeof(ParseDiagnostic));
    }
}

// The original's tokens with `edits` applied (CheckPrefixEdit), parsed again into `view`, whose columns have room for
// `capacity` tokens; `origin` gets each view token's original. Whether the parse ran (its errors are the view's).
static bool check_prefix_edit(Parser* view, uint32_t* origin, const Parser* original, const CheckPrefixEdit* edits, uint32_t edit_count, uint32_t capacity,
                              uint8_t* meanings, Arena* scratch)
{
    const uint32_t count = original->tokens.count;
    bool valid = edit_count != 0 && count <= capacity;
    for (uint32_t e = 0; valid && e < edit_count; e += 1)
    {
        const CheckPrefixEdit* edit = edits + e;
        valid = edit->token < count && (edit->end == 0 || (edit->end > edit->token && edit->end <= count)) &&
                (e == 0 || edits[e - 1].token + 1 <= edit->token) && (e == 0 || edits[e - 1].end <= edit->token);
    }
    uint32_t written = 0;
    uint32_t from = 0;
    uint32_t pragma = 0;
    for (uint32_t e = 0; valid && e <= edit_count; e += 1)
    {
        const CheckPrefixEdit* edit = e < edit_count ? edits + e : NULL;
        const uint32_t to = edit != NULL ? edit->token : count;
        const uint32_t length = to - from;
        memcpy(view->tokens.kinds + written, original->tokens.kinds + from, length);
        memcpy(view->tokens.names + written, original->tokens.names + from, (uint64_t)length * sizeof(uint32_t));
        parse_copy_sources(view->tokens.sources + written, &original->tokens, from, length);
        memcpy(view->tokens.flags + written, original->tokens.flags + from, length);
        for (uint32_t k = 0; k < length; k += 1)
        {
            origin[written + k] = from + k;
        }
        // A pragma before a kept token stays before it; one within a left-out range goes before the token after it.
        const uint32_t skipped = edit != NULL ? (edit->end != 0 ? edit->end : to + 1) : to;
        for (; pragma < view->tokens.pragma_count && original->tokens.pragma_positions[pragma] < skipped + (edit == NULL); pragma += 1)
        {
            const uint32_t at = original->tokens.pragma_positions[pragma];
            view->tokens.pragma_positions[pragma] = at < to ? written + (at - from) : written + length;
        }
        written += length;
        if (edit != NULL && edit->end == 0)
        {
            view->tokens.kinds[written] = edit->kind;
            view->tokens.names[written] = edit->name;
            view->tokens.sources[written] = parse_source_index(&original->tokens, to);
            view->tokens.flags[written] = original->tokens.flags[to] | edit->flags;
            origin[written] = to;
            written += 1;
        }
        from = edit != NULL ? (edit->end != 0 ? edit->end : to + 1) : count;
    }
    if (valid)
    {
        view->tokens.count = written;
        view->tokens.capacity = written;
        view->diagnostic_count = 0;
        memset(view->tokens.kinds + written, 0, BUSTER_PARSE_TOKEN_PADDING);
        memset(view->tokens.names + written, 0, (uint64_t)BUSTER_PARSE_TOKEN_PADDING * sizeof(uint32_t));
        memset(view->tokens.sources + written, 0, (uint64_t)BUSTER_PARSE_TOKEN_PADDING * sizeof(uint32_t));
        memset(view->tokens.flags + written, 0, BUSTER_PARSE_TOKEN_PADDING);
        memset(meanings, PARSE_MEANING_ORDINARY, original->meanings.capacity);
        for (uint32_t i = 0; i < BUSTER_PARSE_PREDECLARED_TYPEDEFS; i += 1)
        {
            meanings[view->predeclared[i]] = PARSE_MEANING_TYPEDEF;
        }
        const ParseScalarResult parsed = parse_resumed_tree(view, capacity, scratch);
        view->errors = parsed.errors;
        view->fatal = PARSE_MESSAGE_NONE;
        valid = !parsed.out_of_memory;
    }
    return valid;
}

static CheckPrefixStatus check_prefix_resume(CheckResumed* resumed, const Parser* original, const CheckPrefixEdit* edits, uint32_t edit_count,
                                             const CheckPrefixTails* tails, Arena* output, Arena* scratch)
{
    const uint64_t output_mark = output->length;
    const uint64_t scratch_mark = scratch->length;
    *resumed = (CheckResumed){ .status = CHECK_PREFIX_UNAVAILABLE };
    const Parser* current = original;
    const uint32_t original_count = original->tokens.count;
    bool more = output != scratch && (original->errors != 0 || edit_count != 0) && original->fatal == PARSE_MESSAGE_NONE && original->diagnostics != 0 &&
                original->diagnostic_count <= original->diagnostic_capacity && original_count <= BUSTER_PARSE_MAX_TOKENS / 2 &&
                original->tokens.kinds != 0 && original->tokens.names != 0 && original->tokens.sources != 0 && original->tokens.flags != 0 &&
                original->meanings.capacity != 0 && (original->tokens.pragma_count == 0 || original->tokens.pragma_positions != 0);
    for (uint32_t i = 0; more && i < BUSTER_PARSE_PREDECLARED_TYPEDEFS; i += 1)
    {
        more = original->predeclared[i] < original->meanings.capacity;
    }
    // Each `;` goes before an original token, a declaration specifier, which no later round's error is at again: a view has
    // fewer than twice the original's tokens. Two views' columns, the rounds taking them in turn, each token's original
    // (scratch) and the missing `;`s' errors found so far, at the original's tokens (scratch): memory of the unit's size,
    // whatever the rounds.
    const uint32_t capacity = more ? 2 * original_count + 1 : 0;
    // (A third, the edited original's, where `edits` asks for one.)
    Parser* views = more ? BUSTER_ARENA_PUSH_ARRAY(output, Parser, 3) : 0;
    uint8_t* meanings = more ? BUSTER_ARENA_PUSH_ARRAY(output, uint8_t, original->meanings.capacity) : 0;
    uint32_t* origins[3] = { more ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, capacity) : 0, more ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, capacity) : 0,
                             more && edit_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, capacity) : 0 };
    ParseDiagnostic* pending = more ? BUSTER_ARENA_PUSH_ARRAY(scratch, ParseDiagnostic, (uint64_t)original_count + 1) : 0;
    // A round's diagnostics, with the tails taken as resumed ones (CheckPrefixTails).
    const uint32_t round_capacity = original->diagnostic_capacity > capacity + 16 ? original->diagnostic_capacity : capacity + 16;
    ParseDiagnostic* round_diagnostics = more && tails != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, ParseDiagnostic, round_capacity) : 0;
    more = more && (tails == NULL || round_diagnostics != 0);
    more = more && views != 0 && meanings != 0 && origins[0] != 0 && origins[1] != 0 && (edit_count == 0 || origins[2] != 0) && pending != 0;
    for (uint32_t v = 0; more && v < (edit_count != 0 ? 3u : 2u); v += 1)
    {
        Parser* view = views + v;
        *view = (Parser){
            .options = original->options,
            .language = original->language,
            .preprocessor = original->preprocessor,
            .typo_sources = original->typo_sources,
            .typo_count = original->typo_count,
            .invalid_call_sources = original->invalid_call_sources,
            .invalid_call_values = original->invalid_call_values,
            .invalid_call_count = original->invalid_call_count,
        };
        view->options.tree_only = false;
        memcpy(view->predeclared, original->predeclared, sizeof(view->predeclared));
        view->tokens.kinds = check_prefix_column(output, capacity, 1);
        view->tokens.names = check_prefix_column(output, capacity, sizeof(uint32_t));
        view->tokens.identity_sources = false;
        view->tokens.sources = check_prefix_column(output, capacity, sizeof(uint32_t));
        view->tokens.flags = check_prefix_column(output, capacity, 1);
        view->tree.roles = check_prefix_column(output, capacity, 1);
        view->tree.parents = check_prefix_column(output, capacity, sizeof(uint32_t));
        view->tree.depths = check_prefix_column(output, capacity, sizeof(uint32_t));
        view->diagnostic_capacity = capacity + 16;
        view->diagnostics = BUSTER_ARENA_PUSH_ARRAY(output, ParseDiagnostic, view->diagnostic_capacity);
        view->tokens.pragma_count = original->tokens.pragma_count;
        view->tokens.pragma_sources = original->tokens.pragma_sources;
        view->tokens.pragma_positions = view->tokens.pragma_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, view->tokens.pragma_count) : 0;
        view->meanings = original->meanings;
        view->meanings.meanings = meanings;
        more = view->tokens.kinds != 0 && view->tokens.names != 0 && view->tokens.sources != 0 && view->tokens.flags != 0 && view->tree.roles != 0 &&
               view->tree.parents != 0 && view->tree.depths != 0 && view->diagnostics != 0 && (view->tokens.pragma_count == 0 || view->tokens.pragma_positions != 0);
    }
    resumed->status = more || capacity == 0 ? resumed->status : CHECK_PREFIX_RESOURCE;
    const uint64_t budget = (uint64_t)BUSTER_CHECK_RESUME_WORK * original_count + 1024;
    uint64_t work = 0;
    const uint32_t* origin = 0;
    uint32_t pending_count = 0;
    if (more && edit_count != 0)
    {
        // The edited original, parsed again: the rounds go on from it, at its tokens' originals.
        const bool parsed = check_prefix_edit(views + 2, origins[2], original, edits, edit_count, capacity, meanings, scratch);
        resumed->status = parsed ? CHECK_PREFIX_READY : CHECK_PREFIX_RESOURCE;
        current = parsed ? views + 2 : current;
        origin = parsed ? origins[2] : origin;
        work += parsed ? current->tokens.count : 0;
        more = parsed && current->errors != 0;
    }
    for (uint32_t round = 0; more; round += 1)
    {
        const uint32_t count = current->tokens.count;
        const ParseDiagnostic* diagnostics = current->diagnostics;
        if (tails != NULL)
        {
            for (uint32_t d = 0; d < current->diagnostic_count; d += 1)
            {
                ParseDiagnostic diagnostic = current->diagnostics[d];
                uint32_t begin = diagnostic.token;
                uint32_t name = BUSTER_PARSE_NONE;
                // (A resumed error's consequent one is its recovery's, no name's tail of its own.)
                const uint32_t end = diagnostic.error && !diagnostic.consequent &&
                                     (!diagnostic.resumed || diagnostic.resume_at != 0 || diagnostic.attribute_operand_end != 0 ||
                                      diagnostic.attribute_string_first != 0) ?
                                     tails->end(current, origin, &diagnostic, &begin, &name, tails->context) : 0;
                diagnostic.token = end != 0 ? begin : diagnostic.token;
                diagnostic.argument = end != 0 ? name : diagnostic.argument;
                diagnostic.resumed = diagnostic.resumed || end != 0;
                diagnostic.resume_delete = diagnostic.resume_delete || end != 0;
                diagnostic.resume_end = end != 0 ? end : diagnostic.resume_end;
                diagnostic.tail |= end != 0;
                round_diagnostics[d] = diagnostic;
            }
            diagnostics = round_diagnostics;
        }
        // The resumed errors before the parse's first other one, whose tokens get a `;` before them. The diagnostics are
        // in token order, but for the notes of errors that don't stop the parse, which are taken as other errors.
        uint32_t limit = count;
        for (uint32_t d = 0; d < current->diagnostic_count; d += 1)
        {
            const ParseDiagnostic* diagnostic = diagnostics + d;
            // Unknown types were read as specifiers before recovery erased the declaration's tree. They do not stop
            // a later declarator's proven tail repair (#2640); the reparse retains their errors and the prefix view
            // marks their recovered types invalid. Missing parameter types likewise do not stop the rounds.
            // (Nor does a resumed error's consequent one, ParseDiagnostic.consequent.)
            const bool type = check_prefix_parameter_error(diagnostic) || diagnostic->declaration_type || diagnostic->attribute_prefix || diagnostic->consequent ||
                              diagnostic->message == PARSE_MESSAGE_UNKNOWN_TYPE_NAME;
            const bool other = diagnostic->error && !check_prefix_resumes(current, diagnostic, count) && !type;
            limit = other && diagnostic->token < limit ? diagnostic->token : limit;
            // A tail inside a declaration can change how the parser reads its remaining tokens. The parser already
            // synchronized past a discarded item, so all such items can be removed in the same round.
            if (!other && diagnostic->error && diagnostic->resume_end != 0 && !diagnostic->resume_discarded_item && diagnostic->token < limit)
            {
                limit = diagnostic->token + 1;
            }
        }
        uint32_t insert = 0;
        uint32_t retained = 0;
        uint32_t discard = 0;
        uint32_t repairs = 0;
        uint32_t following = 0;
        uint32_t last = 0;
        uint32_t preserve_begin = BUSTER_PARSE_NONE;
        uint32_t preserve_end = 0;
        bool ordered = true;
        // A taken error's consequent ones (ParseDiagnostic.consequent), which follow it in the list and go with it: the next
        // parse, without its tokens, makes none of them again.
        uint32_t consequents = 0;
        bool owner_taken = false;
        for (uint32_t d = 0; d < current->diagnostic_count; d += 1)
        {
            const ParseDiagnostic* diagnostic = diagnostics + d;
            const bool taken = check_prefix_resumes(current, diagnostic, limit);
            consequents += diagnostic->consequent && owner_taken;
            owner_taken = diagnostic->consequent ? owner_taken :
                          taken && !(diagnostic->tail && diagnostic->attribute_operand_end != 0) &&
                          !(diagnostic->resume_attribute && diagnostic->attribute_string_first != 0);
            const uint32_t at = diagnostic->resume_at != 0 ? diagnostic->resume_at : diagnostic->token;
            const uint32_t begin = check_prefix_resume_begin(diagnostic, at);
            ordered &= !taken || repairs == 0 || begin > last;
            last = taken ? (diagnostic->resume_end != 0 ? diagnostic->resume_end - 1 : at) : last;
            const bool member_enum = taken && diagnostic->message == PARSE_MESSAGE_EXPECTED_MEMBER_NAME && check_prefix_rejected_enum_suffix(current, diagnostic);
            insert += taken && !diagnostic->resume_delete && (diagnostic->message != PARSE_MESSAGE_EXPECTED_MEMBER_NAME || member_enum) ?
                      (diagnostic->resume_closers != 0 ? diagnostic->resume_closers : 1u) + (diagnostic->resume_follow != 0) : 0u;
            insert += taken && diagnostic->resume_delete ? diagnostic->resume_closers + diagnostic->resume_terminate : 0u;
            following += taken && diagnostic->resume_follow;
            const uint32_t attributes = taken ? check_prefix_call_attributes(diagnostic) : 0;
            insert += (attributes != 0) + (taken && diagnostic->resume_call_semi);
            retained += taken && diagnostic->resume_call ? attributes + check_prefix_call_prefix(diagnostic) +
                                                          (diagnostic->resume_end - diagnostic->resume_call_tail) : 0u;
            repairs += taken;
            discard += taken && diagnostic->resume_end != 0 ? diagnostic->resume_end - begin : 0;
            // At most one tail is taken in a round (limit above). A tail starting before its error also removes
            // diagnostics already read in that span, such as an unknown parameter type in a later declarator.
            // A call keeps that prefix, including an attributed call's lists; its next parse republishes those
            // diagnostics, without duplicates.
            const bool preserve = taken && diagnostic->resume_begin != 0 && !diagnostic->resume_call && !diagnostic->resume_discarded_item;
            preserve_begin = preserve ? begin : preserve_begin;
            preserve_end = preserve ? diagnostic->token : preserve_end;
        }
        uint32_t preserved = 0;
        for (uint32_t d = 0; preserve_begin != BUSTER_PARSE_NONE && d < current->diagnostic_count; d += 1)
        {
            const uint32_t token = diagnostics[d].token;
            preserved += token >= preserve_begin && token < preserve_end;
        }
        const uint32_t total = count + insert + retained - discard;
        work += total;
        more = ordered && repairs != 0 && total <= capacity && (uint64_t)pending_count + repairs + following + preserved + consequents <= original_count && work <= budget;
        Parser* view = views + (round & 1);
        uint32_t* next_origin = origins[round & 1];
        if (more)
        {
            view->tokens.count = total;
            view->tokens.capacity = total;
            view->diagnostic_count = 0;
            // Each kept token moves up by the `;`s before it; a pragma just before a resumed token stays before it, after
            // its `;`.
            uint32_t written = 0;
            uint32_t from = 0;
            uint32_t pragma = 0;
            uint32_t unknown = 0;
            uint32_t dropped_declarator = BUSTER_PARSE_NONE;
            uint32_t marked_member = BUSTER_PARSE_NONE;
            uint32_t marked_attribute = BUSTER_PARSE_NONE;
            for (uint32_t d = 0; preserve_begin != BUSTER_PARSE_NONE && d < current->diagnostic_count; d += 1)
            {
                const ParseDiagnostic* diagnostic = diagnostics + d;
                if (diagnostic->token >= preserve_begin && diagnostic->token < preserve_end)
                {
                    // Nonoverlapping repairs cannot already retain one of these diagnostics. Its token is gone
                    // from the next parse, so keep it once, including warnings and all original source references.
                    pending[pending_count] = check_prefix_original_diagnostic(diagnostic, origin, count, original_count);
                    pending_count += 1;
                }
            }
            bool consequent_owner = false;
            for (uint32_t d = 0; d <= current->diagnostic_count; d += 1)
            {
                const ParseDiagnostic* diagnostic = d < current->diagnostic_count ? diagnostics + d : 0;
                const bool taken = diagnostic == 0 || check_prefix_resumes(current, diagnostic, limit);
                if (diagnostic != 0 && diagnostic->consequent && consequent_owner)
                {
                    pending[pending_count] = check_prefix_original_diagnostic(diagnostic, origin, count, original_count);
                    pending_count += 1;
                }
                consequent_owner = diagnostic != 0 && diagnostic->consequent ? consequent_owner :
                                   diagnostic != 0 && taken && !(diagnostic->tail && diagnostic->attribute_operand_end != 0) &&
                                   !(diagnostic->resume_attribute && diagnostic->attribute_string_first != 0);
                const uint32_t at = diagnostic != NULL && diagnostic->resume_at != 0 ? diagnostic->resume_at : diagnostic != NULL ? diagnostic->token : count;
                const uint32_t to = diagnostic != 0 ? check_prefix_resume_begin(diagnostic, at) : count;
                const bool rejected_enum = check_prefix_rejected_enum_suffix(current, diagnostic);
                if (taken)
                {
                    const uint32_t length = to - from;
                    memcpy(view->tokens.kinds + written, current->tokens.kinds + from, length);
                    memcpy(view->tokens.names + written, current->tokens.names + from, (uint64_t)length * sizeof(uint32_t));
                    parse_copy_sources(view->tokens.sources + written, &current->tokens, from, length);
                    memcpy(view->tokens.flags + written, current->tokens.flags + from, length);
                    if (rejected_enum && diagnostic->argument >= from && diagnostic->argument < to)
                    {
                        view->tokens.flags[written + diagnostic->argument - from] |= BUSTER_PARSE_RECOVERED_ENUM_SUFFIX;
                    }
                    if (marked_member >= from && marked_member < to)
                    {
                        view->tokens.flags[written + marked_member - from] |= BUSTER_PARSE_MEMBER_RECOVERY;
                    }
                    if (marked_attribute >= from && marked_attribute < to)
                    {
                        view->tokens.flags[written + marked_attribute - from] |= BUSTER_PARSE_DROPPED_ATTRIBUTE;
                    }
                    if (dropped_declarator >= from && dropped_declarator < to)
                    {
                        view->tokens.flags[written + dropped_declarator - from] |= BUSTER_PARSE_DROPPED_DECLARATOR;
                    }
                    // Removing an invalid declarator tail must not turn its unknown type into a newly bound implicit
                    // int name. Unknown-type notes follow source order; mark each retained token once for the reparse.
                    while (unknown < current->diagnostic_count &&
                           (diagnostics[unknown].message != PARSE_MESSAGE_UNKNOWN_TYPE_NAME || diagnostics[unknown].token < to))
                    {
                        const ParseDiagnostic* type = diagnostics + unknown;
                        if (type->message == PARSE_MESSAGE_UNKNOWN_TYPE_NAME && type->token >= from && type->token < to &&
                            current->tokens.kinds[type->token] == PARSE_KIND_IDENTIFIER)
                        {
                            view->tokens.flags[written + type->token - from] |= BUSTER_PARSE_RECOVERED_TYPE;
                        }
                        unknown += 1;
                    }
                    for (uint32_t k = 0; k < length; k += 1)
                    {
                        next_origin[written + k] = origin != 0 ? origin[from + k] : from + k;
                    }
                    for (; pragma < view->tokens.pragma_count && current->tokens.pragma_positions[pragma] < to + (diagnostic == 0); pragma += 1)
                    {
                        view->tokens.pragma_positions[pragma] = written + (current->tokens.pragma_positions[pragma] - from);
                    }
                    written += length;
                    if (diagnostic != 0)
                    {
                        if ((diagnostic->tail && diagnostic->attribute_operand_end != 0) || diagnostic->resume_attribute_operand)
                        {
                            marked_attribute = diagnostic->resume_end;
                        }
                        // A failed declarator immediately after GNU/C23 attributes leaves only the original ';'.
                        // Mark that retained token so the reader checks the prefix without treating it as a genuine
                        // attribute-only null declaration. On identifiers this private bit instead preserves a type.
                        const uint8_t before = at > 1 ? current->tokens.kinds[at - 1] : PARSE_KIND_END;
                        const bool attribute_end = (before == PARSE_KIND_R_SQUARE || before == PARSE_KIND_R_PAREN) && current->tokens.kinds[at - 2] == before;
                        const bool attribute_declarator = diagnostic->resume_delete && diagnostic->resume_begin == at &&
                                                          diagnostic->message == PARSE_MESSAGE_EXPECTED_IDENTIFIER_OR_PAREN && attribute_end &&
                                                          diagnostic->resume_end < count && current->tokens.kinds[diagnostic->resume_end] == PARSE_KIND_SEMI;
                        // A statement deleted whole marks its kept `;` the same way (BUSTER_PARSE_DROPPED_STATEMENT, #2406).
                        const bool statement = diagnostic->resume_statement && diagnostic->resume_delete && diagnostic->resume_end < count &&
                                               current->tokens.kinds[diagnostic->resume_end] == PARSE_KIND_SEMI;
                        dropped_declarator = attribute_declarator || statement ? diagnostic->resume_end : dropped_declarator;
                        if (diagnostic->resume_call)
                        {
                            const uint32_t attributes = check_prefix_call_attributes(diagnostic);
                            const uint32_t first = diagnostic->resume_begin;
                            if (attributes != 0)
                            {
                                // Read the original attribute arguments on their own failed declaration, then look
                                // up the callee through the existing empty invalid call. The marked ';' prevents
                                // statement-subject checks and binds no declaration. It stands at the rejected name.
                                // check_prefix_resumes excludes every pragma boundary in this whole replaced range,
                                // so no annotation position can be lost or moved by this retained slice.
                                memcpy(view->tokens.kinds + written, current->tokens.kinds + first, attributes);
                                memcpy(view->tokens.names + written, current->tokens.names + first, (uint64_t)attributes * sizeof(uint32_t));
                                parse_copy_sources(view->tokens.sources + written, &current->tokens, first, attributes);
                                memcpy(view->tokens.flags + written, current->tokens.flags + first, attributes);
                                for (uint32_t a = 0; a < attributes; a += 1)
                                {
                                    next_origin[written + a] = origin != NULL ? origin[first + a] : first + a;
                                }
                                written += attributes;
                                const uint32_t callee = diagnostic->resume_callee;
                                view->tokens.kinds[written] = PARSE_KIND_SEMI;
                                view->tokens.names[written] = 0;
                                view->tokens.sources[written] = parse_source_index(&current->tokens, callee);
                                view->tokens.flags[written] = BUSTER_PARSE_DROPPED_DECLARATOR;
                                next_origin[written] = origin != NULL ? origin[callee] : callee;
                                written += 1;
                            }
                            const uint32_t closer = diagnostic->resume_end - !diagnostic->resume_call_semi;
                            const uint32_t prefix = check_prefix_call_prefix(diagnostic);
                            const uint32_t retained_call = prefix + (closer - diagnostic->resume_call_tail) + 1;
                            for (uint32_t c = 0; c < retained_call; c += 1)
                            {
                                // StopAtSemi abandons this call before its original closer. The replacement ')'
                                // borrows the semicolon's source just as a synthetic ';' borrows its next token's.
                                const uint32_t token = c < prefix ? diagnostic->resume_callee + c : diagnostic->resume_call_tail + (c - prefix);
                                const bool close = diagnostic->resume_call_semi && token == closer;
                                const uint8_t kind = current->tokens.kinds[token];
                                view->tokens.kinds[written] = close ? PARSE_KIND_R_PAREN : kind;
                                view->tokens.names[written] = close ? 0 : current->tokens.names[token];
                                view->tokens.sources[written] = parse_source_index(&current->tokens, token);
                                view->tokens.flags[written] = close ? 0 : current->tokens.flags[token];
                                if (diagnostic->resume_call_value && c == prefix - 1)
                                {
                                    check_prefix_missing_operand(&view->tokens, written, false);
                                }
                                else if (diagnostic->resume_call_semi && (c == 1 || close || (c >= prefix && parse_argument_delimiter(kind))))
                                {
                                    view->tokens.flags[written] |= BUSTER_PARSE_RECOVERY_ARGUMENT;
                                }
                                next_origin[written] = origin != NULL ? origin[token] : token;
                                written += 1;
                            }
                        }
                        else if ((diagnostic->resume_closers != 0 || diagnostic->resume_terminate) && diagnostic->resume_delete)
                        {
                            // A deletion that closes the groups it cuts: a GNU attribute list's entries kept before a
                            // stray argument's attribute (#2914); and ends its declaration, where it reached the unit's
                            // end. The tokens borrow the first deleted token's source.
                            for (uint32_t c = 0; c < diagnostic->resume_closers + diagnostic->resume_terminate; c += 1)
                            {
                                view->tokens.kinds[written] = c < diagnostic->resume_closers ? PARSE_KIND_R_PAREN : PARSE_KIND_SEMI;
                                view->tokens.names[written] = 0;
                                view->tokens.sources[written] = parse_source_index(&current->tokens, to);
                                view->tokens.flags[written] = c == diagnostic->resume_closers && diagnostic->resume_statement ? BUSTER_PARSE_DROPPED_STATEMENT : 0;
                                next_origin[written] = origin != 0 ? origin[to] : to;
                                written += 1;
                            }
                        }
                        else if (diagnostic->message == PARSE_MESSAGE_EXPECTED_MEMBER_NAME && !rejected_enum)
                        {
                            marked_member = at;
                        }
                        else if (!diagnostic->resume_delete)
                        {
                            const uint8_t kind = diagnostic->resume_colon ? PARSE_KIND_COLON :
                                                 diagnostic->message == PARSE_MESSAGE_EXPECTED_R_SQUARE ? PARSE_KIND_R_SQUARE :
                                                 diagnostic->resume_at != 0 || diagnostic->message == PARSE_MESSAGE_EXPECTED_R_PAREN ? PARSE_KIND_R_PAREN : PARSE_KIND_SEMI;
                            const uint32_t closers = diagnostic->resume_closers != 0 ? diagnostic->resume_closers : 1u;
                            for (uint32_t c = 0; c < closers + (diagnostic->resume_follow != 0); c += 1)
                            {
                                const uint32_t source = c < closers ? to : diagnostic->resume_end;
                                view->tokens.kinds[written] = c < closers ? kind : PARSE_KIND_SEMI;
                                view->tokens.names[written] = 0;
                                view->tokens.sources[written] = parse_source_index(&current->tokens, source);
                                view->tokens.flags[written] = c < closers && kind == PARSE_KIND_R_PAREN && diagnostic->resume_at != 0 ?
                                                                 BUSTER_PARSE_DROPPED_ATTRIBUTE : 0;
                                if (rejected_enum && diagnostic->message == PARSE_MESSAGE_EXPECTED_MEMBER_NAME)
                                {
                                    view->tokens.flags[written] = BUSTER_PARSE_RECOVERED_ENUM_MEMBER;
                                }
                                if (diagnostic->resume_operand)
                                {
                                    check_prefix_missing_operand(&view->tokens, written, diagnostic->message == PARSE_MESSAGE_EXPECTED_IDENTIFIER);
                                    view->tokens.flags[written] |= diagnostic->omitted_initializer ? BUSTER_PARSE_OMITTED_INITIALIZER : 0;
                                }
                                next_origin[written] = origin != 0 ? origin[source] : source;
                                written += 1;
                            }
                        }
                        if (diagnostic->resume_delete && diagnostic->recovery_expression_begin != 0 &&
                            (diagnostic->message == PARSE_MESSAGE_EXPECTED_R_SQUARE || diagnostic->message == PARSE_MESSAGE_EXPECTED_SEMI_AT_END_OF_DECLARATION_LIST))
                        {
                            marked_member = diagnostic->resume_end;
                        }
                        pending[pending_count] = check_prefix_original_diagnostic(diagnostic, origin, count, original_count);
                        pending_count += 1;
                        if (diagnostic->resume_follow)
                        {
                            const ParseDiagnostic following = {
                                .token = diagnostic->resume_end,
                                .argument = BUSTER_PARSE_NONE,
                                .message = diagnostic->resume_follow,
                                .place = diagnostic->resume_follow == PARSE_MESSAGE_EXPECTED_STATEMENT ? BUSTER_PARSE_AT_TOKEN : BUSTER_PARSE_AFTER_PREVIOUS,
                                .error = true,
                                .note = BUSTER_PARSE_NONE,
                            };
                            pending[pending_count++] = check_prefix_original_diagnostic(&following, origin, count, original_count);
                        }
                    }
                    from = diagnostic != NULL && diagnostic->resume_end != 0 ? diagnostic->resume_end : to;
                }
            }
            // A discarded tail can make this alternating view shorter than its previous round. Restore its padded
            // end tokens instead of letting the scalar parser see stale kinds from that older, longer view.
            memset(view->tokens.kinds + total, 0, BUSTER_PARSE_TOKEN_PADDING);
            memset(view->tokens.names + total, 0, (uint64_t)BUSTER_PARSE_TOKEN_PADDING * sizeof(uint32_t));
            memset(view->tokens.sources + total, 0, (uint64_t)BUSTER_PARSE_TOKEN_PADDING * sizeof(uint32_t));
            memset(view->tokens.flags + total, 0, BUSTER_PARSE_TOKEN_PADDING);
            // (Every pragma position is at most the count: the last segment took them all.)
            origin = next_origin;
            memset(meanings, PARSE_MEANING_ORDINARY, original->meanings.capacity);
            for (uint32_t i = 0; i < BUSTER_PARSE_PREDECLARED_TYPEDEFS; i += 1)
            {
                meanings[view->predeclared[i]] = PARSE_MEANING_TYPEDEF;
            }
            const ParseScalarResult parsed = parse_resumed_tree(view, capacity, scratch);
            view->errors = parsed.errors;
            view->fatal = PARSE_MESSAGE_NONE;
            resumed->inserted += insert;
            resumed->discarded += discard - retained;
            resumed->status = parsed.out_of_memory ? CHECK_PREFIX_RESOURCE : CHECK_PREFIX_READY;
            more = !parsed.out_of_memory && parsed.errors != 0;
            current = view;
        }
    }
    if (resumed->status == CHECK_PREFIX_READY && current != original)
    {
        // The parse's diagnostics: the missing `;`s' and the last view's other ones, by their tokens.
        const uint32_t count = current->tokens.count;
        const uint32_t total = pending_count + current->diagnostic_count;
        resumed->diagnostics = BUSTER_ARENA_PUSH_ARRAY(output, ParseDiagnostic, (uint64_t)total + 1);
        ParseDiagnostic* temporary = BUSTER_ARENA_PUSH_ARRAY(scratch, ParseDiagnostic, (uint64_t)total + 1);
        resumed->status = resumed->diagnostics != 0 && temporary != 0 ? CHECK_PREFIX_READY : CHECK_PREFIX_RESOURCE;
        for (uint32_t d = 0; resumed->status == CHECK_PREFIX_READY && d < total; d += 1)
        {
            resumed->diagnostics[d] = d < pending_count ? pending[d] :
                                      check_prefix_original_diagnostic(current->diagnostics + d - pending_count, origin, count, original_count);
        }
        if (resumed->status == CHECK_PREFIX_READY)
        {
            check_prefix_sort_diagnostics(resumed->diagnostics, temporary, total);
            for (uint32_t d = 1; d < total; d += 1)
            {
                const ParseDiagnostic* prior = resumed->diagnostics + d - 1;
                ParseDiagnostic* diagnostic = resumed->diagnostics + d;
                // Inserting a missing ';' before an orphan ')' makes the next round reject it as a new statement.
                // Both errors disappear if an unresolved name made the expression unusable; their original token is the same.
                if (prior->recovery_expression_begin != 0 && prior->message == PARSE_MESSAGE_EXPECTED_SEMI_AFTER_EXPRESSION &&
                    diagnostic->token == prior->token && diagnostic->message == PARSE_MESSAGE_EXPECTED_EXPRESSION)
                {
                    diagnostic->recovery_expression_begin = prior->recovery_expression_begin;
                }
            }
            uint32_t calls = 0;
            uint32_t typeless = BUSTER_PARSE_NONE;
            for (uint32_t d = 0; d < total; d += 1)
            {
                const ParseDiagnostic* diagnostic = resumed->diagnostics + d;
                if (diagnostic->declaration_type && diagnostic->message == PARSE_MESSAGE_TYPE_SPECIFIER_REQUIRED && !diagnostic->tail)
                {
                    typeless = d;
                }
                if (diagnostic->parameter_declarator != 0 && typeless != BUSTER_PARSE_NONE &&
                    resumed->diagnostics[typeless].token == diagnostic->parameter_declarator)
                {
                    // The missing return type is diagnosed after the parameter-list errors.
                    const uint32_t position = diagnostic->publication > diagnostic->token ? diagnostic->publication : diagnostic->token;
                    if (resumed->diagnostics[typeless].publication <= position)
                    {
                        resumed->diagnostics[typeless].publication = position + 1;
                    }
                }
                if (diagnostic->resume_call && diagnostic->resume_callee < original_count)
                {
                    temporary[calls] = *diagnostic;
                    temporary[calls].token = parse_source_index(&original->tokens, diagnostic->resume_callee);
                    calls += 1;
                }
            }
            // A later invalid argument can revisit an outer callee after a nested one's error. Diagnostic order no
            // longer orders their callees. Every retained call was a pending repair; its copied diagnostics above
            // leave pending's original-token-sized scratch free for the same stable sort, now by callee source.
            resumed->status = calls <= original_count ? CHECK_PREFIX_READY : CHECK_PREFIX_RESOURCE;
            if (resumed->status == CHECK_PREFIX_READY)
            {
                check_prefix_sort_diagnostics(temporary, pending, calls);
            }
            const uint64_t capacity = (uint64_t)original->invalid_call_count + calls;
            uint32_t* sources = resumed->status == CHECK_PREFIX_READY && capacity != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, capacity) : NULL;
            uint8_t* values = sources != NULL ? BUSTER_ARENA_PUSH_ARRAY(output, uint8_t, capacity) : NULL;
            resumed->status = resumed->status == CHECK_PREFIX_READY && (capacity == 0 || (sources != NULL && values != NULL)) ? CHECK_PREFIX_READY : CHECK_PREFIX_RESOURCE;
            if (sources != NULL && values != NULL)
            {
                const uint32_t inherited = original->invalid_call_count;
                uint32_t prior = 0;
                uint32_t next = 0;
                uint32_t written = 0;
                while (prior < inherited || next < calls)
                {
                    const bool take_prior = prior < inherited && (next == calls || original->invalid_call_sources[prior] <= temporary[next].token);
                    const uint32_t source = take_prior ? original->invalid_call_sources[prior] : temporary[next].token;
                    const uint8_t value = take_prior ? (original->invalid_call_values != NULL ? original->invalid_call_values[prior] : 0) : temporary[next].resume_call_value;
                    if (written != 0 && sources[written - 1] == source)
                    {
                        values[written - 1] |= value;
                    }
                    else
                    {
                        sources[written] = source;
                        values[written++] = value;
                    }
                    prior += take_prior;
                    next += !take_prior;
                }
                Parser* view = (Parser*)current;
                view->invalid_call_sources = sources;
                view->invalid_call_values = values;
                view->invalid_call_count = written;
            }
        }
        resumed->diagnostic_count = total;
    }
    if (resumed->status == CHECK_PREFIX_READY && current != original && current->errors == 0)
    {
        // A whole view brings its postorder, as a prefix does (check_prefix_order).
        Parser* view = (Parser*)current;
        view->postorder = check_prefix_column(output, view->tokens.count, sizeof(uint32_t));
        view->sizes = check_prefix_column(output, view->tokens.count, sizeof(uint32_t));
        resumed->status = view->postorder != 0 && view->sizes != 0 ? check_prefix_order(view, scratch) : CHECK_PREFIX_RESOURCE;
    }
    arena_pop_to(scratch, scratch_mark);
    if (resumed->status == CHECK_PREFIX_READY && current != original)
    {
        resumed->parser = *current;
        if (current->completed_body_owner == current)
        {
            resumed->parser.completed_body_owner = &resumed->parser;
        }
    }
    else
    {
        resumed->status = resumed->status == CHECK_PREFIX_READY ? CHECK_PREFIX_UNAVAILABLE : resumed->status;
        resumed->parser = (Parser){ 0 };
        resumed->diagnostics = 0;
        resumed->diagnostic_count = 0;
        arena_pop_to(output, output_mark);
    }
    return resumed->status;
}

#endif
