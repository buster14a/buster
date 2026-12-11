// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Declaration-time integer expressions and type names. Source-order binding capture precedes the parser's
// postorder evaluation; every value retains its actual declaration and target type. Type-name declarators use
// an explicit stack and consume array bounds already evaluated in postorder. They never call the declaration
// reader, which itself calls this module for bounds and attributes. This keeps the entire call graph acyclic.
// Temporary arrays have one record per token in the requested bounded slice, with no padding assumption.

#define BUSTER_CHECK_CONSTANT_BOUND_CONTEXT 2u
#define BUSTER_CHECK_CONSTANT_ASSERTION_CONTEXT 4u

#include "c_check_warning_input.c"

// clang's Sema has GNU's extensions in every C language mode, -std=c99 as -std=gnu99, and only -pedantic warns about
// them: folding a constant expression that isn't an ICE among them. GNU still names -std=gnu*, which the vector
// builtins' index rule reads (c_check_builtin_constant.c's, #148).
static uint32_t check_input_expression_extensions(const Parser* parser)
{
    return BUSTER_CHECK_EXTENSION_GNU_CONSTANT | (parser->language.gnu ? BUSTER_CHECK_EXTENSION_GNU : 0);
}

// Declaration evaluation has one source cut for every action family. The histories remain the reader's;
// constant_evaluated grants receipt reads, not permission to skip discarded or effectful operands.
static CheckContext check_input_context(const CheckInputReader* reader, uint32_t position, uint32_t token, bool constant_evaluated)
{
    const CheckContext context = {
        .tag_completions = reader->tag_completions,
        .transparent_unions = reader->transparent_unions,
        .tag_completion_count = reader->types->tags.capacity,
        .source_position = position,
        .extensions = check_input_expression_extensions(reader->parser) |
                      (check_graph_relaxed_token(&reader->output->graph, token) ? BUSTER_CHECK_EXTENSION_SYSTEM_HEADER : 0),
        .fp_environment = reader->output->fp_environments != NULL && token < reader->parser->tokens.count ?
                          reader->output->fp_environments[token] & BUSTER_CHECK_FP_EVAL_MASK : 0,
        .const_values = &reader->output->const_values,
        .constant_evaluated = constant_evaluated,
    };
    return context;
}

// Required value contexts consume a copy. The cached expression keeps its lvalue identity for typeof,
// address formation and later member selection; a GNU object read never becomes a standard ICE.
static bool check_input_const_rvalue(CheckInputReader* reader, uint32_t position, CheckValue* value)
{
    bool valid = true;
    if (!type_has_error(reader->types, value->type))
    {
        const CheckAction action = {
            .op = CHECK_OP_VALUE,
            .operands = { *value },
            .context = check_input_context(reader, position, BUSTER_CHECK_NONE, true),
        };
        CheckActionResult checked = { 0 };
        *value = check_action_operand(reader->types, &action, &checked, 0);
        reader->output->resource |= checked.diagnostic == CHECK_DIAG_RESOURCE;
        valid = checked.diagnostic == CHECK_DIAG_NONE;
    }
    return valid;
}

static bool check_input_integer_constant(const CheckInputReader* reader, const CheckValue* value)
{
    return check_action_integer_constant(value, check_input_expression_extensions(reader->parser));
}

static bool check_input_integer_ice(const CheckInputReader* reader, const CheckValue* value)
{
    const uint32_t forms = BUSTER_CHECK_ICE | BUSTER_CHECK_GNU_ICE_FORM;
    return check_input_integer_constant(reader, value) && (value->flags & forms) != 0;
}

static bool check_input_integer_attribute(const CheckInputReader* reader, const CheckValue* value)
{
    return check_input_integer_ice(reader, value) && (value->flags & (BUSTER_CHECK_GNU_DIVISION | BUSTER_CHECK_GNU_FLOAT_RANGE)) == 0;
}


static void check_input_constant_warning_clear(CheckInputReader* reader, uint32_t first, uint32_t end, uint32_t warnings)
{
    check_input_warning_range(reader, first, end, warnings, 0);
}

// A non-ICE fold's warning. A declarator's array bound (`declarator`) or a GNU object read's is clang's
// "variable length array folded to constant array", once for the declarator however many of its bounds fold: at
// `location`, its declarator's name, where clang made the array variable and then folded it for a declaration that
// can't have one (a GNU object read, a floating cast's value), and at the bound's first token where an ICE's form
// folded only past an overflow or a shift's limit, which clang's array type folds at once, in every context.
static void check_input_constant_fold_warning(CheckInputReader* reader, uint32_t first, uint32_t end, const CheckValue* value, bool ignored, uint32_t location,
                                              bool declarator)
{
    if (first < end && end <= reader->parser->tokens.count && reader->output->constant_warnings != 0 &&
        check_input_integer_constant(reader, value) && (value->flags & BUSTER_CHECK_ICE) == 0)
    {
        if ((value->flags & BUSTER_CHECK_GNU_OBJECT_READ) != 0 || (declarator && !ignored))
        {
            const CheckWarningEvent event = {
                .id = CHECK_WARNING_ID_GNU_CONSTANT,
                .kind = ignored ? CHECK_WARNING_EVENT_GNU_ICE_FOLD : CHECK_WARNING_EVENT_GNU_ARRAY_FOLD,
                .token = declarator && (value->flags & (BUSTER_CHECK_GNU_ICE_FORM | BUSTER_CHECK_GNU_OBJECT_READ)) == BUSTER_CHECK_GNU_ICE_FORM ? first : location,
                .source = BUSTER_CHECK_NONE,
                .flags = ignored ? BUSTER_CHECK_WARNING_DEFAULT_IGNORED : 0,
                .completion_kind = ignored ? CHECK_WARNING_COMPLETE_AT_TOKEN : CHECK_WARNING_COMPLETE_AFTER_DELIMITER,
                .completion = end,
                .payload = { .token = BUSTER_CHECK_NONE },
            };
            check_input_warning_once(reader, &event);
        }
        else
        {
            const bool present = (reader->output->constant_warnings[first] & CHECK_WARNING_GNU_CONSTANT) != 0;
            check_input_warning_add_at(reader, first, CHECK_WARNING_GNU_CONSTANT, end);
            if (reader->output->constant_warning_ignored != 0)
            {
                if (ignored && !present)
                {
                    reader->output->constant_warning_ignored[first] |= CHECK_WARNING_GNU_CONSTANT;
                }
                else if (!ignored)
                {
                    reader->output->constant_warning_ignored[first] &= (uint8_t)~CHECK_WARNING_GNU_CONSTANT;
                }
            }
        }
    }
}

// Required integer contexts diagnose the non-ICE fold as a whole. Runtime shift diagnostics are not emitted
// for those operands by Clang; overflow and discarded shift bits keep their own operator-local diagnostics.
static void check_input_constant_warning(CheckInputReader* reader, uint32_t first, uint32_t end, const CheckValue* value, bool ignored)
{
    check_input_constant_warning_clear(reader, first, end,
        CHECK_WARNING_SHIFT_COUNT_NEGATIVE | CHECK_WARNING_SHIFT_COUNT_OVERFLOW | CHECK_WARNING_SHIFT_NEGATIVE_VALUE);
    check_input_constant_fold_warning(reader, first, end, value, ignored, first, false);
}

static void check_input_constant_bound_warning(CheckInputReader* reader, uint32_t first, uint32_t end, const CheckValue* value, uint32_t location,
                                               bool declarator)
{
    check_input_constant_warning_clear(reader, first, end,
        CHECK_WARNING_SHIFT_COUNT_NEGATIVE | CHECK_WARNING_SHIFT_COUNT_OVERFLOW | CHECK_WARNING_SHIFT_NEGATIVE_VALUE);
    check_input_constant_fold_warning(reader, first, end, value, false, location, declarator);
    if (reader->constant_contexts != 0 && first < end && end <= reader->parser->tokens.count)
    {
        for (uint32_t token = first; token < end; token += 1)
        {
            reader->constant_contexts[token] |= BUSTER_CHECK_CONSTANT_BOUND_CONTEXT;
        }
    }
}

typedef struct CheckConstantAttributes CheckConstantAttributes;
struct CheckConstantAttributes
{
    CheckInputAttributes parsed;
    uint32_t owner;
    uint32_t end;
    bool publish;
};

// Besides statement syntax, the per-token column marks a token-only arithmetic attribute argument.
#define BUSTER_CHECK_CONSTANT_RAW_ARGUMENT 4u

typedef struct CheckConstantInput CheckConstantInput;
typedef struct CheckAttributeUnused CheckAttributeUnused;
struct CheckAttributeUnused
{
    uint32_t token;
    uint8_t message;
    bool assignment_note;
};

static void check_input_attribute_unused_warning(CheckInputReader* reader, CheckAttributeUnused unused, bool bound);

typedef struct CheckConstantRange CheckConstantRange;
// Optional evidence for an attribute argument's parser diagnostics. Other constant/type queries keep their existing
// reporting owner; this record contains no borrowed operand arrays and survives the evaluator's scratch rollback.
struct CheckConstantRange
{
    uint32_t first;
    uint32_t end;
    // Exact function-designator identifier plus one. Source ranges may also contain unrelated same-set calls.
    uint32_t overload_token;
    const CheckNoderefType* noderef;
    CheckAttributeUnused unused;
};

struct CheckConstantInput
{
    CheckInputReader* reader;
    uint64_t mark;
    uint32_t first;
    uint32_t end;
    uint32_t bind_cursor;
    uint32_t pending_tag;
    uint32_t failure;
    // The reader's prototype depth when the evaluation began, which it gives back when it ends, whether or not its
    // binding reached every list's `)` (check_constant_prototype_open).
    uint32_t prototype_depth;
    CheckValue* values;
    CheckValue* proof_values;
    uint8_t* proof_active;
    uint8_t* present;
    uint8_t* syntax;
    uint8_t* statement_syntax;
    uint32_t* first_value;
    uint32_t* last_value;
    uint32_t* next_value;
    uint32_t* type_begin;
    uint32_t* warning_begin;
    TypeId* queries;
    uint8_t* abi_origins;
    uint8_t* attribute_syntax;
    CheckConstantAttributes** attribute_starts;
    CheckConstantAttributes** attribute_ends;
    uint32_t* tag_finishes;
    uint32_t* tag_next;
    uint32_t* prototype_marks;
    uint32_t* failed_token;
    CheckConstantFailure* diagnosed;
    const CheckInputAttribute* type_operand;
    bool raw;
    bool raw_attribute_arguments;
    bool cached;
    bool query_calls;
    // Attribute expressions may refer to a completed declarator's parameters or a record's earlier members. Those
    // references already have declaration/type columns, while new type syntax and builtins still need normal binding.
    bool scoped_names;
    bool deferred_tags;
    // CHECK_CONSTANT_NAMES_*, the reader's when the reading began (check_constant_name).
    uint8_t names;
    // The undeclared names this reading reported that no correction took (check_constant_name): a job's own, which
    // a nested tag's readings between its steps don't touch.
    uint32_t missing;
    // A job's failure evidence, where its reading reports undeclared names and its caller has no place for it (#1447).
    CheckConstantFailure evidence;
};

static uint32_t check_constant_overload_token(const CheckConstantInput* input, uint32_t root)
{
    const CheckInputReader* reader = input->reader;
    uint32_t result = 0;
    for (uint32_t steps = 0; root >= input->first && root < input->end && steps < input->end - input->first; steps += 1)
    {
        const uint8_t kind = reader->parser->tokens.kinds[root];
        const uint8_t role = reader->parser->tree.roles[root];
        if (kind == PARSE_KIND_IDENTIFIER && reader->output->overload_heads != NULL && reader->output->overload_heads[root] != 0)
        {
            result = root + 1;
            break;
        }
        const uint32_t chosen = check_input_selection_at(reader, root);
        const uint32_t selected = chosen & ~CHECK_INPUT_SOURCE_SELECTION;
        if (chosen != BUSTER_CHECK_NONE && selected >= input->first && selected < input->end && selected != root)
        {
            root = selected;
        }
        else if (role == PARSE_ROLE_CLOSE_GROUP || (role == PARSE_ROLE_PREFIX && (kind == PARSE_KIND_AMP || kind == PARSE_KIND_EXTENSION)))
        {
            uint32_t value = BUSTER_CHECK_NONE;
            bool unique = true;
            for (uint32_t child = reader->first_child[root]; child != BUSTER_CHECK_NONE && unique; child = reader->next_child[child])
            {
                if (child >= input->first && child < input->end && input->present[child - input->first])
                {
                    unique = value == BUSTER_CHECK_NONE;
                    value = child;
                }
            }
            root = unique && value != root ? value : BUSTER_CHECK_NONE;
        }
        else
        {
            break;
        }
    }
    return result;
}

static void check_constant_selected_uses(CheckConstantInput* input, uint32_t head, const CheckOverloadResult* selected,
                                          CheckConstantRange range, uint32_t completion)
{
    const uint32_t token = range.overload_token != 0 ? range.overload_token - 1 : BUSTER_CHECK_NONE;
    if (head != 0 && selected->status == CHECK_OVERLOAD_OK && token >= range.first && token < range.end &&
        range.first >= input->first && range.end <= input->end && input->reader->output->overload_heads != NULL &&
        input->reader->output->overload_heads[token] == head)
    {
        check_input_selected_overload_use(input->reader, token, completion, selected);
    }
}

static CheckOverloadResult check_constant_address(CheckConstantInput* input, const CheckValue* source, TypeId target, CheckValue* resolved)
{
    CheckInputReader* reader = input->reader;
    const CheckOverloadContext context = {
        .semantic = check_input_context(reader, input->end, BUSTER_CHECK_NONE, false),
        .conditions = &reader->output->graph.conditions,
    };
    const CheckGraph* graph = &reader->output->graph;
    const CheckOverloadResult selected = check_overload_argument(reader->types, source, target, graph->overload_candidates,
        graph->overload_candidate_count, &context, reader->scratch, resolved);
    reader->output->resource |= selected.status == CHECK_OVERLOAD_FULL;
    return selected;
}

// Whether the compound literal whose `(` is `open`, body's `{` is `body` and `}` is `body_end` holds one item of numbers,
// characters, operators and parentheses alone (#1447: `(int){3}`, `(long){2 * 4}`), which a scalar type's literal folds as
// a cast's value, not an integer constant expression, as clang folds it in a bound as a GNU constant. Not one an `&` takes
// (`&(int){1}`), whose object is the value.
static bool check_constant_compound_folds(const Parser* parser, uint32_t open, uint32_t body, uint32_t body_end)
{
    const uint32_t outer = parser->tree.parents[body_end];
    bool folds = body + 1 < body_end && !(outer < parser->tokens.count && parser->tokens.kinds[outer] == PARSE_KIND_AMP && outer < open);
    for (uint32_t t = body + 1; folds && t < body_end; t += 1)
    {
        const uint8_t kind = parser->tokens.kinds[t];
        folds = kind == PARSE_KIND_NUMBER || kind == PARSE_KIND_CHARACTER || kind == PARSE_KIND_L_PAREN || kind == PARSE_KIND_R_PAREN ||
                (parser->tree.roles[t] != PARSE_ROLE_OPERAND && kind != PARSE_KIND_COMMA && kind != PARSE_KIND_L_BRACE && kind != PARSE_KIND_R_BRACE &&
                 kind != PARSE_KIND_L_SQUARE && kind != PARSE_KIND_PERIOD && kind != PARSE_KIND_ARROW && kind != PARSE_KIND_IDENTIFIER && kind != PARSE_KIND_STRING);
    }
    return folds;
}

static bool check_constant_resolve(CheckConstantInput* input, const CheckValue* source, TypeId target, CheckValue* resolved)
{
    const CheckOverloadResult selected = check_constant_address(input, source, target, resolved);
    return selected.status == CHECK_OVERLOAD_OK;
}

static bool check_constant_designator(CheckConstantInput* input, const CheckValue* value)
{
    CheckValue resolved;
    const CheckOverloadResult selected = check_constant_address(input, value, 0, &resolved);
    return selected.status == CHECK_OVERLOAD_OK || selected.status == CHECK_OVERLOAD_AMBIGUOUS;
}

static bool check_constant_arguments(CheckConstantInput* input, CheckValue* arguments, uint32_t count)
{
    bool valid = true;
    for (uint32_t i = 0; valid && i < count; i += 1)
    {
        valid = check_constant_resolve(input, arguments + i, 0, arguments + i);
    }
    return valid;
}

static uint32_t check_constant_unevaluated_warnings(void)
{
    return CHECK_WARNING_INTEGER_OVERFLOW | CHECK_WARNING_SHIFT_COUNT_NEGATIVE | CHECK_WARNING_SHIFT_COUNT_OVERFLOW | CHECK_WARNING_SHIFT_NEGATIVE_VALUE;
}

static void check_input_warning_suppress(CheckInputReader* reader, uint32_t first, uint32_t end, uint32_t warnings)
{
    check_input_warning_range(reader, first, end, warnings, warnings);
}

// Always inlined, as it was before #1447 grew the type readers it inlines past clang's threshold.
static inline __attribute__((always_inline)) bool check_constant_warning_unevaluated(const TypeTable* types, const CheckAction* action, uint32_t operand, uint32_t count)
{
    const TypeId type = action->type != 0 ? action->type : action->operands[0].type;
    bool skip = action->op == CHECK_OP_ALIGNOF || (action->op == CHECK_OP_SIZEOF && !check_action_runtime_size(types, type));
    bool truth = false;
    // A condition a modification gives, `(y = 0)`, is no constant to clang's CFG (#2264); a constant-evaluated comma's left
    // operand passes none on (check_action_comma_provenance), so `(y = 0, 0)` still is one.
    if (!skip && (action->operands[0].flags & BUSTER_CHECK_MODIFICATION) == 0 && check_action_truth(types, &action->operands[0], &truth))
    {
        skip = operand == 1 && ((action->op == CHECK_OP_LOGICAL_AND && !truth) || (action->op == CHECK_OP_LOGICAL_OR && truth));
        if (action->op == CHECK_OP_CONDITIONAL)
        {
            skip = count == 2 ? truth && operand == 1 : operand == (truth ? 2u : 1u);
        }
    }
    return skip;
}

static void check_constant_warning_operands(CheckConstantInput* input, const CheckAction* action, uint32_t first, uint32_t count)
{
    uint32_t operand = 0;
    for (uint32_t child = first; child != BUSTER_CHECK_NONE; child = input->next_value[child - input->first])
    {
        if (check_constant_warning_unevaluated(input->reader->types, action, operand, count))
        {
            check_input_constant_warning_clear(input->reader, input->warning_begin[child - input->first], input->reader->ends[child] + 1,
                                               check_constant_unevaluated_warnings());
        }
        operand += 1;
    }
}

static uint32_t check_input_enum_opening(const CheckInputReader* reader, uint32_t token);

// The token whose value an operand's is, through parentheses: a group's value is its one operand's (the `(` gives none).
static uint32_t check_constant_enum_leaf(const CheckConstantInput* input, uint32_t value)
{
    const CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    uint32_t at = value;
    for (uint32_t steps = 0; at >= input->first && at < input->end && parser->tree.roles[at] == PARSE_ROLE_CLOSE_GROUP && steps < input->end - input->first;
         steps += 1)
    {
        uint32_t child = reader->first_child[at];
        while (child != BUSTER_CHECK_NONE && (child < input->first || child >= input->end || input->first_value[child - input->first] == BUSTER_CHECK_NONE))
        {
            child = reader->next_child[child];
        }
        at = child != BUSTER_CHECK_NONE ? input->first_value[child - input->first] : BUSTER_CHECK_NONE;
    }
    return at;
}

// The completed operand roots of one parsed expression. An enclosing operation can already have linked a child's
// last value to its next operand, so stop at each child's retained last value instead of following that outer link.
static uint32_t check_constant_bool_children(const CheckConstantInput* input, uint32_t root, uint32_t nodes[3])
{
    const CheckInputReader* reader = input->reader;
    const uint32_t begin = input->first;
    const uint32_t end = input->end;
    uint32_t count = 0;
    for (uint32_t child = reader->first_child[root]; child != BUSTER_CHECK_NONE && count <= 3; child = reader->next_child[child])
    {
        if (child >= begin && child < end)
        {
            const uint32_t last = input->last_value[child - begin];
            uint32_t value = input->first_value[child - begin];
            while (value >= begin && value < end && count <= 3)
            {
                if (count < 3)
                {
                    nodes[count] = value;
                }
                count += 1;
                value = value == last ? BUSTER_CHECK_NONE : input->next_value[value - begin];
            }
        }
    }
    return count;
}

// Ignore parentheses, extensions and a static selection's chosen expression, as the graph's transparent nodes do.
// An explicit cast and GNU's saved omitted-middle value stay opaque to the boolean-conversion diagnostic.
static uint32_t check_constant_bool_expression(const CheckConstantInput* input, uint32_t root)
{
    const CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const uint32_t begin = input->first;
    const uint32_t end = input->end;
    for (uint32_t steps = 0; root >= begin && root < end && steps < end - begin; steps += 1)
    {
        const uint8_t role = parser->tree.roles[root];
        const uint8_t kind = parser->tokens.kinds[root];
        const uint32_t chosen = check_input_selection_at(reader, root);
        const uint32_t selected = chosen & ~CHECK_INPUT_SOURCE_SELECTION;
        if (chosen != BUSTER_CHECK_NONE && selected >= begin && selected < end && selected != root)
        {
            root = selected;
        }
        else if (role == PARSE_ROLE_CLOSE_GROUP || (role == PARSE_ROLE_PREFIX && kind == PARSE_KIND_EXTENSION))
        {
            uint32_t children[3];
            const uint32_t count = check_constant_bool_children(input, root, children);
            root = count == 1 && children[0] != root ? children[0] : BUSTER_CHECK_NONE;
        }
        else
        {
            break;
        }
    }
    return root;
}

// DiagnoseIntInBoolContext's integer literal: no grouping or cast, and at most one unary minus. The magnitude is
// the literal's, not the signed expression's; Clang treats the written 0/1 arms as its boolean idiom either sign.
static bool check_constant_bool_literal(const CheckConstantInput* input, uint32_t root, unsigned __int128* magnitude)
{
    const Parser* parser = input->reader->parser;
    const uint32_t begin = input->first;
    const uint32_t end = input->end;
    uint32_t literal = root;
    if (root >= begin && root < end && parser->tree.roles[root] == PARSE_ROLE_PREFIX && parser->tokens.kinds[root] == PARSE_KIND_MINUS)
    {
        uint32_t children[3];
        literal = check_constant_bool_children(input, root, children) == 1 ? children[0] : BUSTER_CHECK_NONE;
    }
    const bool valid = literal >= begin && literal < end && parser->tree.roles[literal] == PARSE_ROLE_OPERAND &&
                       parser->tokens.kinds[literal] == PARSE_KIND_NUMBER && input->values[literal - begin].constant_kind == CHECK_CONSTANT_INTEGER;
    *magnitude = valid ? input->values[literal - begin].integer : 0;
    return valid;
}

// Clang's integer evaluation for this warning survives an undefined shift: clamp the magnitude to width - 1,
// and make a negative count a right shift. No changed value is published to the semantic expression itself.
static bool check_constant_bool_shift(const TypeTable* types, TypeId type, const CheckValue* left, const CheckValue* right)
{
    uint32_t width = 0;
    uint32_t right_width = 0;
    bool is_signed = false;
    bool right_signed = false;
    const bool valid = check_action_integer_type(types, type, &width, &is_signed) &&
                       check_action_integer_type(types, right->type, &right_width, &right_signed);
    const unsigned __int128 mask = check_action_mask(width);
    const unsigned __int128 right_mask = check_action_mask(right_width);
    const unsigned __int128 left_bits = left->integer & mask;
    const unsigned __int128 right_bits = right->integer & right_mask;
    const __int128 value = (__int128)(valid && is_signed && (left_bits >> (width - 1)) != 0 ? left_bits | ~mask : left_bits);
    const __int128 count = (__int128)(valid && right_signed && (right_bits >> (right_width - 1)) != 0 ? right_bits | ~right_mask : right_bits);
    const unsigned __int128 limit = valid ? width - 1 : 0;
    const unsigned __int128 magnitude = count < 0 ? 0 - (unsigned __int128)count : (unsigned __int128)count;
    const uint32_t amount = (uint32_t)(magnitude < limit ? magnitude : limit);
    const unsigned __int128 shifted = count < 0 ? (unsigned __int128)(value >> amount) : (unsigned __int128)value << amount;
    return valid && (shifted & mask) != 0;
}

// Full conditional conditions are diagnosed during construction, even in sizeof/typeof, type bounds and unselected
// associations. Capture only a possible warning while its typed source facts survive. Logical conversions have a
// different unevaluated policy and remain the ordinary expression walk's; omitted-middle conditionals convert an
// opaque saved value. The sparse source key suppresses repeat type queries without allocating a token-wide column.
static __attribute__((noinline)) void check_constant_bool_conversion(CheckConstantInput* input, const CheckAction* action, uint32_t first)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const TypeTable* types = reader->types;
    const uint32_t root = check_constant_bool_expression(input, first);
    const bool inside = root >= input->first && root < input->end;
    const uint8_t role = inside ? parser->tree.roles[root] : PARSE_ROLE_NONE;
    const uint8_t kind = inside ? parser->tokens.kinds[root] : PARSE_KIND_UNKNOWN;
    const TypeId source_type = inside ? input->values[root - input->first].type : 0;
    const uint8_t constant_kind = inside ? input->values[root - input->first].constant_kind : CHECK_CONSTANT_NONE;
    uint32_t fact = 0;
    uint32_t location = root;
    uint32_t literal = BUSTER_CHECK_NONE;
    if (role == PARSE_ROLE_SHIFT && kind == PARSE_KIND_LESSLESS)
    {
        uint32_t children[3];
        const uint32_t count = check_constant_bool_children(input, root, children);
        unsigned __int128 left = 0;
        unsigned __int128 right = 0;
        const bool left_literal = count == 2 && check_constant_bool_literal(input, children[0], &left);
        const bool right_literal = count == 2 && check_constant_bool_literal(input, children[1], &right);
        uint32_t width = 0;
        bool is_signed = false;
        if (left_literal && left == 0)
        {
            fact = BUSTER_CHECK_BOOL_SHIFT_FALSE;
        }
        else if (left_literal && right_literal)
        {
            const bool truth = check_constant_bool_shift(types, source_type, input->values + (children[0] - input->first), input->values + (children[1] - input->first));
            fact = truth ? BUSTER_CHECK_BOOL_SHIFT_TRUE : BUSTER_CHECK_BOOL_SHIFT_FALSE;
        }
        else if (check_action_integer_type(types, source_type, &width, &is_signed) && is_signed)
        {
            fact = BUSTER_CHECK_BOOL_SHIFT_SIGNED;
        }
    }
    else if (role == PARSE_ROLE_CLOSE_TERNARY)
    {
        uint32_t children[3];
        const uint32_t count = check_constant_bool_children(input, root, children);
        const TypeId type = type_unqualified(type_strip_aligned(types, source_type));
        bool literals = count == 3;
        bool zero = false;
        bool idiom = true;
        for (uint32_t i = 1; literals && i < 3; i += 1)
        {
            unsigned __int128 magnitude = 0;
            literals = check_constant_bool_literal(input, children[i], &magnitude) &&
                       type_unqualified(type_strip_aligned(types, input->values[children[i] - input->first].type)) == type;
            zero |= magnitude == 0;
            idiom &= magnitude <= 1;
        }
        if (literals && !idiom && !zero)
        {
            fact = BUSTER_CHECK_BOOL_CONDITIONAL_TRUE;
            location = input->warning_begin[children[0] - input->first];
        }
    }
    else if (constant_kind == CHECK_CONSTANT_FLOATING)
    {
        const bool sign = role == PARSE_ROLE_PREFIX && (kind == PARSE_KIND_PLUS || kind == PARSE_KIND_MINUS);
        uint32_t children[3];
        const uint32_t child = sign && check_constant_bool_children(input, root, children) == 1 ? children[0] : root;
        literal = check_constant_bool_expression(input, child);
        if (literal >= input->first && literal < input->end && parser->tree.roles[literal] == PARSE_ROLE_OPERAND &&
            parser->tokens.kinds[literal] == PARSE_KIND_NUMBER && input->values[literal - input->first].constant_kind == CHECK_CONSTANT_FLOATING)
        {
            fact = sign && kind == PARSE_KIND_MINUS ? BUSTER_CHECK_BOOL_FLOAT_NEGATIVE : BUSTER_CHECK_BOOL_FLOAT_POSITIVE;
        }
    }
    if (fact != 0)
    {
        const bool floating = fact == BUSTER_CHECK_BOOL_FLOAT_POSITIVE || fact == BUSTER_CHECK_BOOL_FLOAT_NEGATIVE;
        const uint32_t id = floating ? CHECK_WARNING_ID_LITERAL_CONVERSION : fact == BUSTER_CHECK_BOOL_SHIFT_SIGNED ?
                            CHECK_WARNING_ID_INT_IN_BOOL_CONTEXT : CHECK_WARNING_ID_TAUTOLOGICAL_CONSTANT_COMPARE;
        const CheckWarningEvent event =
        {
            .id = id,
            .kind = CHECK_WARNING_EVENT_BOOL_CONVERSION,
            .token = action->node,
            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
            .flags = fact == BUSTER_CHECK_BOOL_SHIFT_SIGNED ? BUSTER_CHECK_WARNING_DEFAULT_IGNORED : 0,
            .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
            .completion = action->context.source_position,
            .payload =
            {
                .first_type = floating ? source_type : 0,
                .name = floating ? literal : 0,
                .token = location,
                .data = fact,
            },
        };
        check_input_warning_once(reader, &event);
    }
}

// The enumerator a leaf `at` names (its declaration), or BUSTER_CHECK_NONE.
static uint32_t check_constant_enumerator(const CheckConstantInput* input, uint32_t at)
{
    const CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const uint32_t declaration = at < parser->tokens.count && parser->tokens.kinds[at] == PARSE_KIND_IDENTIFIER && parser->tree.roles[at] == PARSE_ROLE_OPERAND ?
                                 reader->output->declarations[at] : BUSTER_CHECK_NONE;
    const bool enumerator = declaration < parser->tokens.count && reader->declaration_kinds[declaration] == C_BINDING_ENUMERATOR;
    return enumerator ? declaration : BUSTER_CHECK_NONE;
}

// An operand of an enumeration mix (check_constant_enum_mix) by its leaf `at` (check_constant_enum_leaf): its type as
// clang's getEnumCoercedType gives it, an enumerator's enumeration where that enumeration's definition is complete
// before the use, and else `type` with its typedef spelling in `spelling` (0 for none).
static TypeId check_constant_enum_operand(const CheckConstantInput* input, uint32_t at, TypeId type, uint32_t* spelling)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const uint32_t declaration = check_constant_enumerator(input, at);
    TypeId result = type;
    *spelling = 0;
    if (declaration != BUSTER_CHECK_NONE)
    {
        const uint32_t slot = declaration & 63u;
        if (reader->enum_keys[slot] != declaration + 1)
        {
            // The enumeration's closing brace, from the enumerator's name, then its `{` and its `enum` keyword's tag.
            uint32_t close = declaration;
            for (uint32_t steps = 0; close < parser->tokens.count && parser->tree.roles[close] != PARSE_ROLE_CLOSE_ENUM && parser->tree.parents[close] != close &&
                                     steps < parser->tokens.count; steps += 1)
            {
                close = parser->tree.parents[close];
            }
            uint32_t opening = parser->tree.roles[close] == PARSE_ROLE_CLOSE_ENUM ? reader->first_child[close] : BUSTER_CHECK_NONE;
            while (opening != BUSTER_CHECK_NONE && parser->tokens.kinds[opening] != PARSE_KIND_L_BRACE)
            {
                opening = reader->next_child[opening];
            }
            uint32_t keyword = opening;
            while (opening != BUSTER_CHECK_NONE && keyword != 0 && parser->tokens.kinds[keyword] != PARSE_KIND_ENUM)
            {
                keyword -= 1;
            }
            const bool found = opening != BUSTER_CHECK_NONE && parser->tokens.kinds[keyword] == PARSE_KIND_ENUM && check_input_enum_opening(reader, keyword) == opening;
            const uint32_t found_close = found ? close : BUSTER_CHECK_NONE;
            const TypeId found_type = found ? check_input_memo_get(reader, reader->tag_types, keyword) : 0;
            // (Only a found enumeration is kept: inside its own definition its tag may not be read yet.)
            reader->enum_keys[slot] = found ? declaration + 1 : reader->enum_keys[slot];
            reader->enum_closes[slot] = found ? found_close : reader->enum_closes[slot];
            reader->enum_types[slot] = found ? found_type : reader->enum_types[slot];
            result = found_close < at ? found_type : result;
        }
        else
        {
            // Complete before the use: an enumerator of the enumeration being defined is an int.
            result = reader->enum_closes[slot] < at ? reader->enum_types[slot] : result;
        }
    }
    else if (at < parser->tokens.count)
    {
        *spelling = check_input_token_type_spelling(reader->output, parser, at, true);
    }
    return result;
}

// A real floating type's place in clang's getFloatingTypeSemanticOrder (#1875): its getFloatingRank, __bf16, _Float16,
// float, double, long double, __float128, where _Float16 and __fp16 share IEEE half's semantics and so compare equal;
// -1 for any other type. `type` is unqualified and past its aligned typedefs.
static int32_t check_float_rank(TypeId type)
{
    const int32_t result = type == BUSTER_TYPE_BF16 ? 0 : type == BUSTER_TYPE_FLOAT16 || type == BUSTER_TYPE_HALF ? 1 : type == BUSTER_TYPE_FLOAT ? 2 :
                           type == BUSTER_TYPE_DOUBLE ? 3 : type == BUSTER_TYPE_LONG_DOUBLE ? 4 : type == BUSTER_TYPE_FLOAT128 ? 5 : -1;
    return result;
}

// The real floating type `type` is, or a complex floating type's element (`complex` set), unqualified, past aligned
// typedefs; 0 for any other type. Clang's CheckImplicitConversion strips a complex type on both sides alike.
static TypeId check_float_element(const TypeTable* types, TypeId type, bool* complex)
{
    const TypeId bare = type != 0 ? type_unqualified(type_strip_aligned(types, type)) : 0;
    const uint8_t kind = bare != 0 ? type_kind(types, bare) : BUSTER_TYPE_KIND_NONE;
    const TypeId element = kind == BUSTER_TYPE_KIND_COMPLEX ? type_unqualified(type_strip_aligned(types, type_element(types, bare))) : bare;
    *complex = kind == BUSTER_TYPE_KIND_COMPLEX;
    const bool floating = (kind == BUSTER_TYPE_KIND_FLOATING || kind == BUSTER_TYPE_KIND_COMPLEX) && check_float_rank(element) >= 0;
    return floating ? element : 0;
}

// The type a value of the type `type` is read as (#1875): unqualified, past aligned typedefs, an _Atomic one's value type,
// as clang's CheckFloatComparison sees an atomic operand past its read's AtomicToNonAtomic cast. 0 for 0.
static TypeId check_float_value_type(const TypeTable* types, TypeId type)
{
    const TypeId bare = type != 0 ? type_unqualified(type_strip_aligned(types, type)) : 0;
    const bool atomic = bare != 0 && type_kind(types, bare) == BUSTER_TYPE_KIND_ATOMIC;
    return atomic ? type_unqualified(type_strip_aligned(types, type_element(types, bare))) : bare;
}

// Whether a conversion from `source` to `target` loses floating-point precision (#1875, clang's
// getFloatingTypeSemanticOrder above zero): both real floating, or both complex floating, the source's of a higher rank.
static bool check_float_narrows(const TypeTable* types, TypeId source, TypeId target)
{
    bool source_complex = false;
    bool target_complex = false;
    const TypeId from = check_float_element(types, source, &source_complex);
    const TypeId to = from != 0 ? check_float_element(types, target, &target_complex) : 0;
    return to != 0 && source_complex == target_complex && check_float_rank(from) > check_float_rank(to);
}

// One floating value as an integer significand and a power of two (value = mantissa * 2^exponent), or a zero, an infinity,
// or a NaN, whose fraction is kept left-aligned in 112 bits.
typedef struct CheckFloatParts CheckFloatParts;
struct CheckFloatParts
{
    unsigned __int128 mantissa;
    int32_t exponent;
    bool zero;
    bool infinite;
    bool nan;
};

// A long double's parts: x87's 64-bit significand, its integer bit explicit.
static CheckFloatParts check_float_parts(long double value)
{
    CheckFloatParts parts = { 0 };
    parts.nan = isnan(value);
    parts.infinite = isinf(value);
    parts.zero = value == 0;
    if (parts.nan)
    {
        uint64_t significand = 0;
        memcpy(&significand, &value, sizeof(significand));
        parts.mantissa = (unsigned __int128)(significand & (UINT64_MAX >> 1)) << 49;
    }
    else if (!parts.infinite && !parts.zero)
    {
        int exponent = 0;
        const long double fraction = frexpl(fabsl(value), &exponent);
        parts.mantissa = (unsigned __int128)(uint64_t)ldexpl(fraction, 64);
        parts.exponent = exponent - 64;
    }
    return parts;
}

// A __float128's parts from its bits (c_check_quad.c keeps them in CheckValue.integer).
static CheckFloatParts check_float_quad_parts(unsigned __int128 bits)
{
    CheckFloatParts parts = { 0 };
    const uint32_t biased = (uint32_t)(bits >> 112) & 0x7fffu;
    const unsigned __int128 fraction = bits & (((unsigned __int128)1 << 112) - 1);
    parts.nan = biased == 0x7fffu && fraction != 0;
    parts.infinite = biased == 0x7fffu && fraction == 0;
    parts.zero = biased == 0 && fraction == 0;
    parts.mantissa = parts.nan ? fraction : biased == 0 ? fraction : fraction | (unsigned __int128)1 << 112;
    parts.exponent = biased == 0 ? -16382 - 112 : (int32_t)biased - 16383 - 112;
    return parts;
}

// Whether `parts` converts to the real floating type `format` exactly (clang's APFloat::convert without losing
// information, and IsSameFloatAfterCast's round trip): its significant bits fit the format's precision at its exponent,
// subnormal ones too, and its exponent its range; a quiet NaN's fraction loses no bit.
static bool check_float_fits(TypeId format, CheckFloatParts parts)
{
    const int32_t precision = format == BUSTER_TYPE_BF16 ? 8 : format == BUSTER_TYPE_FLOAT16 || format == BUSTER_TYPE_HALF ? 11 : format == BUSTER_TYPE_FLOAT ? 24 :
                              format == BUSTER_TYPE_DOUBLE ? 53 : format == BUSTER_TYPE_LONG_DOUBLE ? 64 : 113;
    const int32_t largest = format == BUSTER_TYPE_FLOAT16 || format == BUSTER_TYPE_HALF ? 15 : format == BUSTER_TYPE_BF16 || format == BUSTER_TYPE_FLOAT ? 127 :
                            format == BUSTER_TYPE_DOUBLE ? 1023 : 16383;
    const int32_t smallest = 1 - largest;
    bool result = parts.zero || parts.infinite;
    if (parts.nan)
    {
        // (The NaN's fraction bits past the format's own, precision - 1 of them, are dropped, and a signaling one, its quiet
        // bit clear, comes back quiet.)
        const uint32_t dropped = 112u - (uint32_t)(precision - 1);
        result = (parts.mantissa & (((unsigned __int128)1 << dropped) - 1)) == 0 && (parts.mantissa >> 111) != 0;
    }
    else if (!result && parts.mantissa != 0)
    {
        const uint64_t high = (uint64_t)(parts.mantissa >> 64);
        const uint64_t low = (uint64_t)parts.mantissa;
        const int32_t trailing = low != 0 ? __builtin_ctzll(low) : 64 + __builtin_ctzll(high);
        const unsigned __int128 odd = parts.mantissa >> trailing;
        const uint64_t odd_high = (uint64_t)(odd >> 64);
        const int32_t length = odd_high != 0 ? 128 - __builtin_clzll(odd_high) : 64 - __builtin_clzll((uint64_t)odd);
        const int32_t bottom = parts.exponent + trailing;
        const int32_t top = bottom + length - 1;
        const int32_t floor = top - (precision - 1) > smallest - (precision - 1) ? top - (precision - 1) : smallest - (precision - 1);
        result = top <= largest && bottom >= floor;
    }
    return result;
}

// The constant reader's operand `value` as CheckFloatComparison sees it beside a literal of the type `literal` (#1875): a
// cast, which an implicit conversion to that type, an lvalue's read or an explicit cast is, and its operand's type into
// `source`. An explicit cast's value is at its `)`, its operand's at the operand's first token.
static bool check_constant_float_cast(const CheckConstantInput* input, const CheckValue* operand, uint32_t value, TypeId literal, TypeId* source)
{
    const CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const TypeTable* types = reader->types;
    const uint32_t leaf = value != BUSTER_CHECK_NONE ? check_constant_enum_leaf(input, value) : BUSTER_CHECK_NONE;
    const TypeId type = type_is_valid(types, operand->type) ? check_float_value_type(types, operand->type) : 0;
    const bool converted = type != 0 && type != literal;
    const bool cast = !converted && leaf >= input->first && leaf < input->end && parser->tree.roles[leaf] == PARSE_ROLE_CLOSE_CAST;
    uint32_t child = cast ? reader->first_child[leaf] : BUSTER_CHECK_NONE;
    while (child != BUSTER_CHECK_NONE && (child < input->first || child >= input->end || input->first_value[child - input->first] == BUSTER_CHECK_NONE))
    {
        child = reader->next_child[child];
    }
    const uint32_t inner = child != BUSTER_CHECK_NONE ? input->first_value[child - input->first] : BUSTER_CHECK_NONE;
    const TypeId cast_source = inner != BUSTER_CHECK_NONE && type_is_valid(types, input->values[inner - input->first].type) ?
                               check_float_value_type(types, input->values[inner - input->first].type) : 0;
    *source = converted ? type : cast ? cast_source : type;
    return converted || (cast && cast_source != 0) || (type != 0 && operand->category == CHECK_LVALUE);
}

// Clang's -Wliteral-range comparison for the constant reader's `==` or `!=` at `token` (#1875, CheckFloatComparison): its
// left operand a floating literal its comparison doesn't convert and its right one a cast, or else the other way round,
// the cast's operand of a real floating type that can't hold the literal exactly. A CHECK_WARNING_EVENT_FLOAT_COMPARE
// keeps it, payload.first_type that type, for check_common_float_comparisons, which reports those no graph node holds
// (an array bound's, an enumerator's, a bit-field width's). Kept out of its caller's hot loop, as check_constant_enum_mix.
static __attribute__((noinline)) void check_constant_float_compare(CheckConstantInput* input, const CheckAction* action, uint32_t first, uint32_t token)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const TypeTable* types = reader->types;
    uint32_t values[2] = { first, BUSTER_CHECK_NONE };
    values[1] = first >= input->first && first < input->end ? input->next_value[first - input->first] : BUSTER_CHECK_NONE;
    bool matched = false;
    TypeId source = 0;
    CheckFloatParts parts = { 0 };
    const TypeId evaluation = check_action_fp_evaluation_type(action->context.fp_environment);
    for (uint32_t side = 0; side < 2 && !matched && values[1] != BUSTER_CHECK_NONE; side += 1)
    {
        const CheckValue* literal = action->operands + side;
        const CheckValue* other = action->operands + 1 - side;
        const uint32_t leaf = check_constant_enum_leaf(input, values[side]);
        bool complex = false;
        const TypeId literal_type = type_is_valid(types, literal->type) ? check_float_element(types, literal->type, &complex) : 0;
        bool other_complex = false;
        const TypeId other_type = type_is_valid(types, other->type) ? check_float_element(types, check_float_value_type(types, other->type), &other_complex) : 0;
        // (Unconverted: the comparison's type is its own, which a wider floating or a complex operand would change, or the
        // evaluation method's wider type, which `#pragma clang fp eval_method` gives both operands.)
        const bool unconverted = literal_type != 0 && !complex && !other_complex && (other_type == 0 || check_float_rank(other_type) <= check_float_rank(literal_type)) &&
                                 (evaluation == 0 || check_float_rank(evaluation) <= check_float_rank(literal_type));
        const bool written = unconverted && leaf < parser->tokens.count && parser->tokens.kinds[leaf] == PARSE_KIND_NUMBER &&
                             literal->constant_kind == CHECK_CONSTANT_FLOATING;
        matched = written && check_constant_float_cast(input, other, values[1 - side], type_unqualified(type_strip_aligned(types, literal->type)), &source);
        parts = matched ? (literal_type == BUSTER_TYPE_FLOAT128 ? check_float_quad_parts(literal->integer) : check_float_parts(literal->floating)) : parts;
    }
    bool source_complex = false;
    const TypeId format = matched ? check_float_element(types, source, &source_complex) : 0;
    if (format != 0 && !source_complex && !check_float_fits(format, parts))
    {
        const CheckWarningEvent event =
        {
            .id = CHECK_WARNING_ID_LITERAL_RANGE,
            .kind = CHECK_WARNING_EVENT_FLOAT_COMPARE,
            .token = token,
            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
            .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
            .completion = token + 1,
            .payload = { .first_type = format, .token = BUSTER_CHECK_WARNING_NO_SOURCE },
        };
        check_input_warning_once(reader, &event);
    }
}

// Clang's checkEnumArithmeticConversions for the constant reader's operator at `token` (#1447): a binary or conditional
// operator whose operands are enumerations of different types, or an enumeration and a floating type, as clang coerces
// them, holds a possible mix, which a CHECK_WARNING_EVENT_ENUM_MIX keeps for check_common_enum_arithmetic. The
// constant reader also reads function bodies' expressions for their types, where most operators compare a variable with
// an enumerator: only an integer constant operand is looked at for an enumerator, and only a pair that may mix is coerced.
// Kept out of its caller, whose hot loop it would otherwise crowd: inlined, check_constant_evaluate took 1% more of
// main.c's instructions on the 9700X.
static __attribute__((noinline)) void check_constant_enum_mix(CheckConstantInput* input, const CheckAction* action, uint32_t first, uint32_t count,
                                                             uint32_t token)
{
    CheckInputReader* reader = input->reader;
    const CheckOp op = action->op;
    const bool conditional = op == CHECK_OP_CONDITIONAL && count == 3;
    const bool binary = op != CHECK_OP_CONDITIONAL && count == 2;
    uint32_t values[2] = { BUSTER_CHECK_NONE, BUSTER_CHECK_NONE };
    uint32_t value = conditional || binary ? first : BUSTER_CHECK_NONE;
    value = conditional && value != BUSTER_CHECK_NONE ? input->next_value[value - input->first] : value;
    for (uint32_t i = 0; i < 2 && value != BUSTER_CHECK_NONE; i += 1)
    {
        values[i] = value;
        value = input->next_value[value - input->first];
    }
    // First by kinds alone: an operand may be an enumeration's where it is of an enumeration type or an integer constant
    // naming an enumerator, an int to the actions. Only a pair of those, or one and a floating operand, is coerced.
    uint32_t leaves[2] = { BUSTER_CHECK_NONE, BUSTER_CHECK_NONE };
    uint32_t candidates = 0;
    uint32_t floating = 0;
    for (uint32_t i = 0; values[1] != BUSTER_CHECK_NONE && i < 2; i += 1)
    {
        const CheckValue* operand = action->operands + (conditional ? i + 1 : i);
        const uint8_t kind = type_is_valid(reader->types, operand->type) ? check_action_kind(reader->types, operand->type) : BUSTER_TYPE_KIND_VOID;
        const bool constant = kind == BUSTER_TYPE_KIND_INTEGER && (operand->flags & BUSTER_CHECK_ICE) != 0;
        leaves[i] = kind == BUSTER_TYPE_KIND_ENUM || constant ? check_constant_enum_leaf(input, values[i]) : BUSTER_CHECK_NONE;
        candidates += kind == BUSTER_TYPE_KIND_ENUM || (constant && check_constant_enumerator(input, leaves[i]) != BUSTER_CHECK_NONE);
        floating += kind == BUSTER_TYPE_KIND_FLOATING || kind == BUSTER_TYPE_KIND_COMPLEX;
    }
    TypeId coerced[2] = { 0, 0 };
    uint32_t spellings[2] = { 0, 0 };
    uint32_t enumerations = 0;
    for (uint32_t i = 0; (candidates == 2 || (candidates == 1 && floating == 1)) && i < 2; i += 1)
    {
        const TypeId type = action->operands[conditional ? i + 1 : i].type;
        coerced[i] = leaves[i] != BUSTER_CHECK_NONE ? check_constant_enum_operand(input, leaves[i], type, &spellings[i]) : type;
        enumerations += check_action_kind(reader->types, coerced[i]) == BUSTER_TYPE_KIND_ENUM;
    }
    // Enumerations of different types, or one and a floating operand: check_common_enum_mix decides the rest.
    const bool different = enumerations == 2 && !type_enum_same_tag(reader->types, coerced[0], coerced[1]);
    if (different || (enumerations == 1 && floating == 1))
    {
        const CheckWarningEvent event =
        {
            .id = CHECK_WARNING_ID_ENUM_COMPARE,
            .kind = CHECK_WARNING_EVENT_ENUM_MIX,
            .token = token,
            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
            .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
            .completion = token + 1,
            .payload = { .first_type = coerced[0], .second_type = coerced[1], .name = spellings[0], .token = BUSTER_CHECK_WARNING_NO_SOURCE, .data = spellings[1] },
        };
        check_input_warning_once(reader, &event);
    }
}

// Clang's -Wshift-sign-overflow for the constant reader's `<<` at `token` (#2264, DiagnoseBadShiftValues): a signed
// shift of a nonnegative left operand that folds, by a count below its promoted type's width, whose result needs one bit
// more than that width, the sign bit's. A CHECK_WARNING_EVENT_SHIFT_SIGN keeps it for check_common_shift_sign_overflow,
// which reports those no graph node holds (an enumerator's, a bound's): payload.first_type the shift's type,
// payload.data and token the left operand's low and high 32 bits, payload.name its typedef spelling where its type is
// the shift's. A left operand past 64 bits isn't kept. Kept out of its caller's hot loop, as check_constant_enum_mix.
static __attribute__((noinline)) void check_constant_shift_sign(CheckConstantInput* input, const CheckAction* action, const CheckValue* result, uint32_t first,
                                                               uint32_t token)
{
    CheckInputReader* reader = input->reader;
    const TypeId type = result->type;
    uint32_t width = 0;
    bool is_signed = false;
    uint32_t count_width = 0;
    bool count_signed = false;
    const bool folded = result->constant_kind == CHECK_CONSTANT_INTEGER && action->operands[0].constant_kind == CHECK_CONSTANT_INTEGER &&
                        action->operands[1].constant_kind == CHECK_CONSTANT_INTEGER && type_is_valid(reader->types, type) &&
                        type_is_valid(reader->types, action->operands[1].type) &&
                        check_action_integer_type(reader->types, type, &width, &is_signed) && is_signed && width != 0 && width <= 128 &&
                        check_action_integer_type(reader->types, action->operands[1].type, &count_width, &count_signed) && count_width != 0 &&
                        count_width <= 128;
    const unsigned __int128 value = folded ? action->operands[0].integer & check_action_mask(width) : 0;
    const unsigned __int128 places = folded ? action->operands[1].integer & check_action_mask(count_width) : 0;
    const bool negative_count = count_signed && count_width != 0 && ((places >> (count_width - 1)) & 1) != 0;
    const uint32_t length = value == 0 ? 0 : (uint64_t)(value >> 64) != 0 ? 128u - (uint32_t)__builtin_clzll((uint64_t)(value >> 64)) :
                                                                           64u - (uint32_t)__builtin_clzll((uint64_t)value);
    if (folded && !negative_count && places < width && length != 0 && length <= 64 && length < width && length + (uint32_t)places == width)
    {
        const uint32_t leaf = action->operands[0].type == type && first >= input->first && first < input->end ? check_constant_enum_leaf(input, first) : BUSTER_CHECK_NONE;
        const uint32_t spelling = leaf < reader->parser->tokens.count ? check_input_token_type_spelling(reader->output, reader->parser, leaf, true) : 0;
        const CheckWarningEvent event =
        {
            .id = CHECK_WARNING_ID_SHIFT_SIGN_OVERFLOW,
            .kind = CHECK_WARNING_EVENT_SHIFT_SIGN,
            .token = token,
            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
            .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
            .completion = token + 1,
            .payload = { .first_type = type, .name = spelling, .token = (uint32_t)(value >> 32), .data = (uint32_t)value },
        };
        check_input_warning_once(reader, &event);
    }
}

typedef struct CheckConstantPart CheckConstantPart;
struct CheckConstantPart
{
    uint64_t extent;
    uint32_t next;
    uint32_t token;
    uint32_t qualifiers;
    uint32_t parameter_first;
    uint32_t parameter_last;
    uint32_t parameter_count;
    uint32_t parameter_names;
    TypeId non_integer_bound;
    uint8_t kind;
    uint8_t flags;
    bool noderef;
    // A zero ICE bound keeps the same extension warning as the ordinary declarator reader (#2409).
    bool zero_length;
    bool negative_bound;
};

typedef struct CheckConstantParameter CheckConstantParameter;
struct CheckConstantParameter
{
    TypeId type;
    uint32_t next;
    uint32_t name;
    uint32_t name_children[2];
    const CheckNoderefType* noderef;
};

// Each prototype owns a digital search tree in its existing parameter records. Links are index + 1, with zero
// empty. Low bits first distribute consecutive interned names without hashing or clearing an identifier table.
// Every edge fixes another name bit: at most 32 unequal records can precede an empty link or an equal name.
// Insert only when the old scan ran, after parameter adjustment, preserving source-order failure and activation.
static bool check_constant_parameter_unique(CheckConstantPart* function, CheckConstantParameter* parameters, uint32_t parameter)
{
    const uint32_t name = parameters[parameter].name;
    bool unique = true;
    if (name != 0)
    {
        uint32_t* link = &function->parameter_names;
        uint32_t bits = name;
        while (unique && *link != 0)
        {
            CheckConstantParameter* previous = &parameters[*link - 1];
            unique = previous->name != name;
            link = &previous->name_children[bits & 1];
            bits >>= 1;
        }
        if (unique)
        {
            *link = parameter + 1;
        }
    }
    return unique;
}

typedef struct CheckConstantTypeFrame CheckConstantTypeFrame;
typedef struct CheckConstantTypeAttribute CheckConstantTypeAttribute;
struct CheckConstantTypeAttribute
{
    CheckConstantAttributes* attributes;
    uint32_t next;
};

struct CheckConstantTypeFrame
{
    TypeId base;
    const CheckNoderefType* noderef;
    uint32_t cursor;
    uint32_t end;
    uint32_t first;
    uint32_t last;
    uint32_t pointers;
    uint32_t function;
    uint32_t name;
    uint32_t attribute_first;
    uint32_t attribute_last;
    uint8_t state;
    uint8_t abi_origin;
    bool group;
    bool group_noderef;
    bool parameter;
    bool noderef_pending;
};

static CheckConstantTypeFrame check_constant_type_frame(TypeId base, uint32_t first, uint32_t end, bool group, bool parameter)
{
    return (CheckConstantTypeFrame)
    {
        .base = base,
        .cursor = first,
        .end = end,
        .first = BUSTER_CHECK_NONE,
        .last = BUSTER_CHECK_NONE,
        .pointers = BUSTER_CHECK_NONE,
        .function = BUSTER_CHECK_NONE,
        .name = BUSTER_CHECK_NONE,
        .attribute_first = BUSTER_CHECK_NONE,
        .attribute_last = BUSTER_CHECK_NONE,
        .group = group,
        .parameter = parameter,
    };
}

static bool check_constant_type_attribute(CheckConstantTypeFrame* frame, CheckConstantTypeAttribute* attributes,
                                          uint32_t* count, uint32_t capacity, CheckConstantAttributes* value)
{
    const bool valid = *count < capacity;
    if (valid)
    {
        const uint32_t index = (*count)++;
        attributes[index] = (CheckConstantTypeAttribute){ .attributes = value, .next = BUSTER_CHECK_NONE };
        if (frame->attribute_last != BUSTER_CHECK_NONE)
        {
            attributes[frame->attribute_last].next = index;
        }
        else
        {
            frame->attribute_first = index;
        }
        frame->attribute_last = index;
    }
    return valid;
}

// This intentionally does not call check_input_specifiers: that reader may evaluate an attribute operand.
// All identifier and tag lookup was captured by check_constant_bind in source order before this pass.
static TypeId check_constant_specifiers(CheckConstantInput* input, uint32_t* cursor, uint32_t end, bool parameter,
                                       CheckConstantTypeFrame* frame, CheckConstantTypeAttribute* links, uint32_t* link_count, uint32_t capacity)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    uint32_t i = *cursor;
    uint32_t qualifiers = 0;
    uint32_t longs = 0;
    uint32_t shorts = 0;
    uint32_t signedness = 0;
    TypeId base = 0;
    bool integer_seen = false;
    bool atomic = false;
    bool complex = false;
    bool named_type = false;
    bool bit_int_specifier = false;
    bool register_seen = false;
    bool saw = false;
    bool valid = true;
    bool reading = true;
    // A list that doesn't combine is read again without the specifiers clang's DeclSpec drops (#1447, review on #1820:
    // `typeof(_Complex _Bool)`), every _Complex for a _Complex's, as check_input_specifiers recovers it.
    CheckDeclspecDrops drops;
    bool skipping = false;
    bool attempt = true;
    while (attempt)
    {
        i = *cursor;
        qualifiers = 0;
        longs = 0;
        shorts = 0;
        signedness = 0;
        base = 0;
        integer_seen = false;
        atomic = false;
        complex = false;
        named_type = false;
        bit_int_specifier = false;
        register_seen = false;
        saw = false;
        valid = true;
        reading = true;
        while (reading && i < end)
        {
            const uint32_t name = parser->tokens.names[i];
            const uint8_t kind = parser->tokens.kinds[i];
            bool consumed = true;
            if (skipping && check_declspec_dropped(parser, &drops, i))
            {
                // (Dropped.)
            }
            else if (input->attribute_starts[i - input->first] != 0)
            {
                i = input->attribute_starts[i - input->first]->end - 1;
            }
            else if (check_input_read_qualifier(reader, i, &qualifiers))
            {
                // (A repeated one warns there, as check_input_specifiers' does, #1836.)
            }
            else if (kind == PARSE_KIND_STORAGE)
            {
                valid &= parameter && name == C_NAME_REGISTER && !register_seen;
                register_seen = true;
            }
            else if (name == C_NAME_COMPLEX_C99 || name == C_NAME_GNU_COMPLEX || name == C_NAME_GNU_COMPLEX2)
            {
                // A repeated specifier warns as check_input_specifiers' does (#1836), once a token whichever reading.
                if (complex)
                {
                    check_input_duplicate_specifier(reader, i, C_NAME_COMPLEX_C99);
                }
                complex = true;
            }
            else if (kind == PARSE_KIND_ATOMIC && (i + 1 >= end || parser->tokens.kinds[i + 1] != PARSE_KIND_L_PAREN))
            {
                if (atomic)
                {
                    check_input_duplicate_specifier(reader, i, C_NAME_ATOMIC);
                }
                atomic = true;
            }
            else if ((kind == PARSE_KIND_TYPEOF || kind == PARSE_KIND_ATOMIC) && i + 1 < end &&
                     (parser->tree.roles[i + 1] == PARSE_ROLE_OPEN_SPECIFIER || (input->raw && parser->tokens.kinds[i + 1] == PARSE_KIND_L_PAREN)))
            {
                const uint32_t close = parser->tree.parents[i + 1];
                const TypeId selected = close > i + 1 && close < end ? input->queries[close - input->first] : 0;
                valid &= selected != 0 && base == 0;
                base = selected;
                named_type = true;
                bit_int_specifier = name == C_NAME_BITINT || name == C_NAME_EXTINT;
                if (name == C_NAME_EXTINT)
                {
                    check_input_extint_deprecated(reader, i);
                }
                frame->abi_origin = selected != 0 ? input->abi_origins[close - input->first] : 0;
                frame->noderef = selected != 0 ? check_input_noderef_at(reader->output, close) : NULL;
                i = close > i + 1 && close < end ? close : i;
            }
            else if (name == C_NAME_LONG)
            {
                longs += 1;
            }
            else if (name == C_NAME_SHORT)
            {
                if (shorts != 0)
                {
                    check_input_duplicate_specifier(reader, i, C_NAME_SHORT);
                }
                shorts = 1;
            }
            else if (name == C_NAME_SIGNED || name == C_NAME_GNU_SIGNED || name == C_NAME_GNU_SIGNED2 || name == C_NAME_UNSIGNED)
            {
                const uint32_t selected = name == C_NAME_UNSIGNED ? 2 : 1;
                if (signedness == selected)
                {
                    check_input_duplicate_specifier(reader, i, name == C_NAME_UNSIGNED ? C_NAME_UNSIGNED : C_NAME_SIGNED);
                }
                valid &= signedness == 0 || signedness == selected;
                signedness = selected;
            }
            else if (name == C_NAME_INT)
            {
                valid &= !integer_seen;
                integer_seen = true;
            }
            else if (kind == PARSE_KIND_STRUCT || kind == PARSE_KIND_ENUM)
            {
                const TypeId selected = check_input_memo_get(reader, reader->tag_types, i);
                valid &= selected != 0 && base == 0;
                base = selected;
                named_type = true;
                i = selected != 0 ? check_input_memo_get(reader, reader->tag_ends, i) - 1 : i;
            }
            else if (kind == PARSE_KIND_TYPE)
            {
                TypeId selected = 0;
                switch (name)
                {
                    case C_NAME_CHAR: selected = BUSTER_TYPE_CHAR; break;
                    case C_NAME_VOID: selected = BUSTER_TYPE_VOID; break;
                    case C_NAME_BOOL: case C_NAME_BOOL_C99: selected = BUSTER_TYPE_BOOL; break;
                    case C_NAME_FLOAT: selected = BUSTER_TYPE_FLOAT; break;
                    case C_NAME_DOUBLE: selected = BUSTER_TYPE_DOUBLE; break;
                    case C_NAME_INT128: selected = BUSTER_TYPE_INT128; break;
                    case C_NAME_FP16: selected = BUSTER_TYPE_HALF; break;
                    case C_NAME_FLOAT16: selected = BUSTER_TYPE_FLOAT16; break;
                    case C_NAME_FLOAT128: selected = BUSTER_TYPE_FLOAT128; break;
                    case C_NAME_BF16: selected = BUSTER_TYPE_BF16; break;
                    default: break;
                }
                valid &= base == 0 && selected != 0;
                base = selected;
            }
            else if (kind == PARSE_KIND_IDENTIFIER && (parser->tree.roles[i] == PARSE_ROLE_SPECIFIER || input->raw) && base == 0 && !integer_seen && !longs && !shorts && !signedness)
            {
                base = reader->declared_types[i];
                const uint32_t declaration = reader->output->declarations[i];
                frame->abi_origin = reader->output->explicit_abis != 0 && declaration < parser->tokens.count ? reader->output->explicit_abis[declaration] : 0;
                frame->noderef = check_input_noderef_at(reader->output, declaration);
                named_type = true;
                valid &= base != 0;
            }
            else
            {
                consumed = false;
                reading = false;
            }
            if (consumed)
            {
                saw = true;
                i += 1;
            }
        }
        valid &= saw && (base != 0 || integer_seen || longs || shorts || signedness || complex) && longs <= 2 && shorts <= 1 && !(longs && shorts);
        if (named_type && !bit_int_specifier)
        {
            valid &= !longs && !shorts && !signedness && !integer_seen && !complex;
        }
        else if (base == 0)
        {
            base = complex && !integer_seen && !longs && !shorts && !signedness ? BUSTER_TYPE_DOUBLE :
                   shorts ? (signedness == 2 ? BUSTER_TYPE_USHORT : BUSTER_TYPE_SHORT) :
                   longs == 2 ? (signedness == 2 ? BUSTER_TYPE_ULLONG : BUSTER_TYPE_LLONG) :
                   longs == 1 ? (signedness == 2 ? BUSTER_TYPE_ULONG : BUSTER_TYPE_LONG) :
                                (signedness == 2 ? BUSTER_TYPE_UINT : BUSTER_TYPE_INT);
        }
        else if (base == BUSTER_TYPE_CHAR)
        {
            valid &= !longs && !shorts && !integer_seen;
            base = signedness == 2 ? BUSTER_TYPE_UCHAR : signedness == 1 ? BUSTER_TYPE_SCHAR : base;
        }
        else if (base == BUSTER_TYPE_DOUBLE)
        {
            valid &= longs <= 1 && !shorts && !signedness && !integer_seen;
            base = longs ? BUSTER_TYPE_LONG_DOUBLE : base;
        }
        else if (base == BUSTER_TYPE_INT128)
        {
            valid &= !longs && !shorts && !integer_seen;
            base = signedness == 2 ? BUSTER_TYPE_UINT128 : base;
        }
        else if (type_kind(reader->types, base) == BUSTER_TYPE_KIND_BIT_INT)
        {
            valid &= !longs && !shorts && !integer_seen;
            const uint64_t width = reader->types->types.extent[type_index(base)];
            base = valid ? check_input_type_result(reader, type_bit_int(reader->types, (uint32_t)width, signedness == 2)) : 0;
        }
        else
        {
            valid &= !longs && !shorts && !signedness && !integer_seen;
        }
        if ((qualifiers & BUSTER_TYPE_RESTRICT) != 0)
        {
            valid &= type_kind(reader->types, base) == BUSTER_TYPE_KIND_POINTER &&
                     type_kind(reader->types, type_element(reader->types, base)) != BUSTER_TYPE_KIND_FUNCTION;
        }
        if (valid && complex)
        {
            const uint8_t code = type_arithmetic_code(reader->types, base);
            valid = code < 64 && ((BUSTER_TYPE_COMPLEX_SPELLABLE >> code) & 1) != 0;
            base = valid ? check_input_type_result(reader, type_complex(reader->types, base)) : 0;
        }
        attempt = !valid && !skipping && saw && check_input_specifiers_dropped(parser, *cursor, end, false, &drops);
        const bool reread = skipping;
        skipping |= attempt;
        if (!attempt && valid && reread)
        {
            // Read without it: clang's error, recovered (phase 1, check_input_recover_reports).
            const uint32_t count = reader->output->report_count;
            check_input_report_specifiers(reader, *cursor, end, *cursor, true);
            valid = reader->output->report_count != count && check_input_recover_reports(reader, count);
        }
    }
    if (valid && atomic)
    {
        base = check_input_type_result(reader, type_atomic(reader->types, base));
        frame->noderef = check_input_noderef_wrap(reader, frame->noderef);
    }
    // Only attributes belonging to this specifier sequence affect its base. Attribute groups inside a tag or
    // nested typeof already belong to those independently completed type jobs.
    for (uint32_t token = *cursor; valid && token < i;)
    {
        CheckConstantAttributes* attributes = input->attribute_starts[token - input->first];
        const uint8_t kind = parser->tokens.kinds[token];
        if (attributes != 0)
        {
            base = check_input_attribute_type(reader, &attributes->parsed, base, false, false, false);
            frame->noderef = check_input_noderef_attributes(reader, &attributes->parsed, frame->noderef);
            frame->noderef_pending |= check_input_noderef_new_attributes(&attributes->parsed, 0);
            valid = base != 0 && check_constant_type_attribute(frame, links, link_count, capacity, attributes);
            token = attributes->end;
        }
        else if (kind == PARSE_KIND_STRUCT || kind == PARSE_KIND_ENUM)
        {
            const uint32_t end = check_input_memo_get(reader, reader->tag_ends, token);
            token = end > token ? end : token + 1;
        }
        else if (kind == PARSE_KIND_L_PAREN && parser->tree.parents[token] > token && parser->tree.parents[token] < i)
        {
            token = parser->tree.parents[token] + 1;
        }
        else
        {
            token += 1;
        }
    }
    *cursor = i;
    return valid ? check_input_type_result(reader, type_qualify(reader->types, base, qualifiers)) : 0;
}

static bool check_constant_raw_range(const CheckConstantInput* input, uint32_t first)
{
    return input->raw || (input->raw_attribute_arguments && first >= input->first && first < input->end &&
                          (input->statement_syntax[first - input->first] & BUSTER_CHECK_CONSTANT_RAW_ARGUMENT) != 0);
}

static uint32_t check_constant_range_root(const CheckConstantInput* input, uint32_t first, uint32_t end)
{
    uint32_t root = BUSTER_CHECK_NONE;
    const bool raw = check_constant_raw_range(input, first);
    if (raw && first < end)
    {
        root = first;
    }
    else if (!raw)
    {
        root = check_input_range_root(input->reader, first, end);
    }
    return root >= input->first && root < input->end && input->present[root - input->first] ? root : BUSTER_CHECK_NONE;
}

static bool check_constant_range_value(CheckConstantInput* input, uint32_t first, uint32_t end, CheckValue* value)
{
    const uint32_t root = check_constant_range_root(input, first, end);
    const bool valid = root != BUSTER_CHECK_NONE;
    if (valid)
    {
        *value = input->values[root - input->first];
    }
    return valid;
}

static bool check_constant_raw_type_start(CheckConstantInput* input, uint32_t token);
static bool check_constant_raw_parameters(CheckConstantInput* input, uint32_t open, uint32_t close);

static void check_constant_tag_array_report(CheckConstantInput* input, uint32_t token, CheckAttributeArgumentError error, TypeId type, uint32_t finish,
                                            uint32_t bracket)
{
    CheckInputReader* reader = input->reader;
    const uint32_t before = reader->output->report_count;
    check_input_report_typed(reader, token, CHECK_INPUT_ATTRIBUTE_ARGUMENT, type, BUSTER_CHECK_NONE, 0);
    if (reader->output->report_count > before)
    {
        CheckInputReport* report = reader->output->reports + before;
        report->detail = error;
        report->attribute = input->type_operand->first;
        report->completion = input->end;
        report->suborder = input->end - bracket;
        report->subject = finish;
        if (error != CHECK_ARGUMENT_EXPRESSION_ARRAY_INCOMPLETE)
        {
            report->note_kind = 0;
            report->note_token = BUSTER_CHECK_NONE;
        }
        if (error == CHECK_ARGUMENT_EXPRESSION_SIZEOF)
        {
            report->value = reader->parser->tokens.names[token];
        }
    }
}

static void check_constant_enum_layout_observe(CheckInputReader* reader, TypeId type, uint32_t position, bool query);

static TypeId check_constant_type(CheckConstantInput* input, uint32_t first, uint32_t end)
{
    CheckInputReader* reader = input->reader;
    reader->constant_abi_origin = 0;
    reader->constant_noderef = NULL;
    const Parser* parser = reader->parser;
    const uint64_t mark = reader->scratch->length;
    const uint32_t capacity = end - first + 1;
    CheckConstantTypeFrame* frames = arena_push_array(reader->scratch, capacity, sizeof(CheckConstantTypeFrame), 8);
    CheckConstantPart* parts = arena_push_array(reader->scratch, capacity, sizeof(CheckConstantPart), 8);
    CheckConstantParameter* parameters = BUSTER_ARENA_PUSH_ARRAY(reader->scratch, CheckConstantParameter, capacity);
    CheckConstantTypeAttribute* attributes = BUSTER_ARENA_PUSH_ARRAY(reader->scratch, CheckConstantTypeAttribute, capacity);
    reader->output->resource |= frames == 0 || parts == 0 || parameters == 0 || attributes == 0;
    uint32_t cursor = first;
    TypeId result = 0;
    uint32_t attribute_count = 0;
    if (!reader->output->resource)
    {
        frames[0] = check_constant_type_frame(0, first, end, false, false);
    }
    const TypeId base = !reader->output->resource ? check_constant_specifiers(input, &cursor, end, false, frames, attributes, &attribute_count, capacity) : 0;
    bool valid = base != 0;
    uint32_t depth = 0;
    uint32_t part_count = 0;
    uint32_t parameter_count = 0;
    if (valid)
    {
        frames[0].base = base;
        frames[0].cursor = cursor;
        depth = 1;
    }
    while (valid && depth != 0)
    {
        CheckConstantTypeFrame* frame = &frames[depth - 1];
        uint32_t i = frame->cursor;
        if (frame->state == 0)
        {
            while (valid && i < frame->end && (parser->tokens.kinds[i] == PARSE_KIND_STAR || input->attribute_starts[i - input->first] != 0))
            {
                CheckConstantAttributes* attribute = input->attribute_starts[i - input->first];
                if (attribute != 0)
                {
                    frame->group_noderef |= frame->group && check_input_noderef_new_attributes(&attribute->parsed, 0);
                    valid = check_constant_type_attribute(frame, attributes, &attribute_count, capacity, attribute);
                    i = attribute->end;
                    continue;
                }
                const uint32_t token = i++;
                uint32_t qualifiers = 0;
                bool atomic = false;
                bool noderef = false;
                while (valid && i < frame->end && (input->attribute_starts[i - input->first] != 0 ||
                       check_input_qualifier(parser, i, &qualifiers) || parser->tokens.names[i] == C_NAME_ATOMIC))
                {
                    CheckConstantAttributes* pointer_attribute = input->attribute_starts[i - input->first];
                    if (pointer_attribute != 0)
                    {
                        noderef |= check_input_noderef_new_attributes(&pointer_attribute->parsed, 0);
                        valid = check_constant_type_attribute(frame, attributes, &attribute_count, capacity, pointer_attribute);
                        i = pointer_attribute->end;
                    }
                    else
                    {
                        atomic |= parser->tokens.names[i] == C_NAME_ATOMIC;
                        i += 1;
                    }
                }
                parts[part_count] = (CheckConstantPart)
                {
                    .next = frame->pointers,
                    .token = token,
                    .qualifiers = qualifiers,
                    .kind = BUSTER_TYPE_KIND_POINTER,
                    .flags = atomic,
                    .noderef = noderef,
                };
                frame->pointers = part_count++;
            }
            frame->state = 1;
            if (i < frame->end && parser->tokens.kinds[i] == PARSE_KIND_IDENTIFIER && parser->tree.roles[i] == PARSE_ROLE_OPERAND)
            {
                frame->name = i++;
            }
            else if (i < frame->end && parser->tree.roles[i] == PARSE_ROLE_OPEN_GROUP &&
                     (!input->raw || (i + 1 < frame->end && !check_constant_raw_parameters(input, i, parser->tree.parents[i]))))
            {
                const uint32_t close = parser->tree.parents[i];
                valid = close > i && close < frame->end;
                if (valid)
                {
                    frame->cursor = close + 1;
                    frames[depth++] = check_constant_type_frame(frame->base, i + 1, close, true, false);
                    frames[depth - 1].noderef = frame->noderef;
                }
            }
            frame->cursor = frame == &frames[depth - 1] ? i : frame->cursor;
        }
        else if (frame->state == 2)
        {
            CheckConstantPart* function = &parts[frame->function];
            const uint32_t close = parser->tree.parents[function->token];
            if (i == close)
            {
                frame->cursor = close + 1;
                frame->state = 1;
            }
            else if (i < close && parser->tokens.kinds[i] == PARSE_KIND_ELLIPSIS)
            {
                valid = (function->parameter_count != 0 || parser->language.standard >= 2023) && i + 1 == close;
                function->flags |= BUSTER_TYPE_FLAG_VARIADIC;
                frame->cursor = i + 1;
            }
            else if (i < close)
            {
                frames[depth] = check_constant_type_frame(0, i, close, false, true);
                const TypeId parameter = check_constant_specifiers(input, &i, close, true, frames + depth, attributes, &attribute_count, capacity);
                valid = parameter != 0;
                if (valid)
                {
                    frames[depth].base = parameter;
                    frames[depth].cursor = i;
                    depth += 1;
                }
            }
            else
            {
                valid = false;
            }
        }
        else if (i < frame->end && input->attribute_starts[i - input->first] != 0)
        {
            CheckConstantAttributes* attribute = input->attribute_starts[i - input->first];
            valid = check_constant_type_attribute(frame, attributes, &attribute_count, capacity, attribute);
            frame->cursor = attribute->end;
        }
        else if (i < frame->end && parser->tokens.kinds[i] == PARSE_KIND_L_SQUARE)
        {
            const uint32_t close = parser->tree.parents[i];
            valid = close > i && close < frame->end;
            CheckConstantPart part =
            {
                .next = BUSTER_CHECK_NONE,
                .token = i,
                .kind = BUSTER_TYPE_KIND_INCOMPLETE_ARRAY,
            };
            if (valid && i + 1 != close)
            {
                CheckValue bound = { 0 };
                int64_t extent = 0;
                // The bound is an evaluated expression, not a language query's operand. Opening it here reopens a
                // variably modified sizeof or _Alignof whose operand contains this type name, while a query nested
                // inside the bound starts after it and stays unevaluated.
                const uint32_t previous_warning_bound = reader->warning_bound_open;
                reader->warning_bound_open = i;
                valid = check_constant_range_value(input, i + 1, close, &bound) && check_input_const_rvalue(reader, close, &bound);
                reader->warning_bound_open = previous_warning_bound;
                if (valid && !check_action_is_integer(reader->types, bound.type))
                {
                    part.non_integer_bound = input->type_operand != NULL ? type_unqualified(bound.type) : 0;
                    valid = part.non_integer_bound != 0;
                }
                if (valid && part.non_integer_bound == 0 && (check_input_integer_attribute(reader, &bound) || (bound.flags & BUSTER_CHECK_ICE) != 0))
                {
                    const bool converted = check_action_i64(reader->types, &bound, &extent);
                    part.negative_bound = converted && extent < 0 && input->type_operand != NULL;
                    valid = converted && (extent >= 0 || part.negative_bound);
                    part.kind = BUSTER_TYPE_KIND_ARRAY;
                    part.extent = (uint64_t)extent;
                    part.zero_length = valid && extent == 0 && check_input_integer_ice(reader, &bound);
                    if (valid && !part.negative_bound)
                    {
                        // (Its comma operators' left operands' -Wunused-value isn't given here: their check reads constants
                        // again, which would make this walk recursive; docs/c-checker.md.)
                        check_input_constant_bound_warning(reader, i + 1, close, &bound, i, false);
                    }
                }
                else if (valid)
                {
                    part.kind = BUSTER_TYPE_KIND_VARIABLE_ARRAY;
                    part.extent = (uint64_t)i + 2;
                }
            }
            if (valid)
            {
                if (frame->last != BUSTER_CHECK_NONE)
                {
                    parts[frame->last].next = part_count;
                }
                else
                {
                    frame->first = part_count;
                }
                parts[part_count] = part;
                frame->last = part_count++;
                frame->cursor = close + 1;
            }
        }
        else if (i < frame->end && parser->tokens.kinds[i] == PARSE_KIND_L_PAREN &&
                 (input->raw || parser->tree.roles[i] == PARSE_ROLE_OPEN_FUNCTION || parser->tree.roles[i] == PARSE_ROLE_OPEN_CALL))
        {
            const uint32_t close = parser->tree.parents[i];
            valid = close > i && close < frame->end;
            if (valid)
            {
                if (frame->last != BUSTER_CHECK_NONE)
                {
                    parts[frame->last].next = part_count;
                }
                else
                {
                    frame->first = part_count;
                }
                parts[part_count] = (CheckConstantPart)
                {
                    .next = BUSTER_CHECK_NONE,
                    .token = i,
                    .parameter_first = BUSTER_CHECK_NONE,
                    .parameter_last = BUSTER_CHECK_NONE,
                    .kind = BUSTER_TYPE_KIND_FUNCTION,
                    .flags = i + 1 != close || parser->language.standard >= 2023 ? BUSTER_TYPE_FLAG_PROTOTYPE : 0,
                };
                frame->function = part_count;
                frame->last = part_count++;
                frame->state = 2;
                frame->cursor = i + 1;
            }
        }
        else
        {
            valid = frame->parameter ? i <= frame->end && (i == frame->end || parser->tokens.kinds[i] == PARSE_KIND_COMMA) : i == frame->end;
            if (frame->last != BUSTER_CHECK_NONE)
            {
                parts[frame->last].next = frame->pointers;
            }
            else
            {
                frame->first = frame->pointers;
            }
            if (frame->pointers != BUSTER_CHECK_NONE)
            {
                frame->last = frame->pointers;
                while (parts[frame->last].next != BUSTER_CHECK_NONE)
                {
                    frame->last = parts[frame->last].next;
                }
            }
            if (valid && frame->group)
            {
                if (frame->group_noderef)
                {
                    if (frame->last != BUSTER_CHECK_NONE)
                    {
                        parts[frame->last].next = part_count;
                    }
                    else
                    {
                        frame->first = part_count;
                    }
                    parts[part_count] = (CheckConstantPart){ .next = BUSTER_CHECK_NONE, .token = frame->end, .kind = BUSTER_TYPE_KIND_NONE, .noderef = true };
                    frame->last = part_count++;
                }
                CheckConstantTypeFrame* parent = &frames[depth - 2];
                parent->name = frame->name;
                parent->first = frame->first;
                parent->last = frame->last;
                if (frame->attribute_first != BUSTER_CHECK_NONE)
                {
                    if (parent->attribute_last != BUSTER_CHECK_NONE)
                    {
                        attributes[parent->attribute_last].next = frame->attribute_first;
                    }
                    else
                    {
                        parent->attribute_first = frame->attribute_first;
                    }
                    parent->attribute_last = frame->attribute_last;
                }
                depth -= 1;
            }
            else if (valid)
            {
                uint32_t reverse = BUSTER_CHECK_NONE;
                for (uint32_t p = frame->first; p != BUSTER_CHECK_NONE;)
                {
                    const uint32_t next = parts[p].next;
                    parts[p].next = reverse;
                    reverse = p;
                    p = next;
                }
                TypeId type = frame->base;
                const CheckNoderefType* noderef = frame->noderef;
                bool noderef_pending = frame->noderef_pending;
                for (uint32_t p = reverse; type != 0 && p != BUSTER_CHECK_NONE; p = parts[p].next)
                {
                    const CheckConstantPart* part = &parts[p];
                    if (noderef_pending && part->kind == BUSTER_TYPE_KIND_FUNCTION)
                    {
                        check_input_noderef_placement(reader, part->token, end);
                    }
                    noderef_pending = part->kind != BUSTER_TYPE_KIND_NONE ? part->noderef : noderef_pending;
                    if (part->kind == BUSTER_TYPE_KIND_POINTER)
                    {
                        const bool restricted_function = (part->qualifiers & BUSTER_TYPE_RESTRICT) != 0 && type_kind(reader->types, type) == BUSTER_TYPE_KIND_FUNCTION;
                        type = restricted_function ? 0 : check_input_type_result(reader, type_pointer(reader->types, type));
                        type = type != 0 && part->flags ? check_input_type_result(reader, type_atomic(reader->types, type)) : type;
                        type = type != 0 ? check_input_type_result(reader, type_qualify(reader->types, type, part->qualifiers)) : 0;
                        noderef = check_input_noderef_wrap(reader, noderef);
                        noderef = part->flags ? check_input_noderef_wrap(reader, noderef) : noderef;
                    }
                    else if (part->kind == BUSTER_TYPE_KIND_FUNCTION)
                    {
                        frame->abi_origin = 0;
                        const uint64_t parameter_mark = reader->scratch->length;
                        TypeId* types = arena_push_array(reader->scratch, (uint64_t)part->parameter_count + 1, sizeof(TypeId), 4);
                        reader->output->resource |= types == 0;
                        uint32_t count = 0;
                        CheckNoderefParameter* annotated = NULL;
                        CheckNoderefParameter* annotated_last = NULL;
                        for (uint32_t parameter = part->parameter_first; types != 0 && parameter != BUSTER_CHECK_NONE; parameter = parameters[parameter].next)
                        {
                            check_input_noderef_parameter_add(reader, &annotated, &annotated_last, parameters[parameter].noderef, count);
                            types[count++] = parameters[parameter].type;
                        }
                        type = types != 0 ? check_input_type_result(reader, type_function(reader->types, type, types, count, part->flags)) : 0;
                        noderef = check_input_noderef_make(reader, noderef, annotated, false);
                        arena_pop_to(reader->scratch, parameter_mark);
                    }
                    else if (part->kind != BUSTER_TYPE_KIND_NONE)
                    {
                        const bool incomplete = input->type_operand != NULL &&
                                                !type_is_complete(reader->types, type_strip_aligned(reader->types, type));
                        const bool rejected = incomplete || part->negative_bound || part->non_integer_bound != 0;
                        if (rejected)
                        {
                            const uint32_t bound = part->token + 1;
                            const CheckAttributeArgumentError error = incomplete ? CHECK_ARGUMENT_EXPRESSION_ARRAY_INCOMPLETE :
                                                                      part->negative_bound ? CHECK_ARGUMENT_EXPRESSION_ARRAY_NEGATIVE :
                                                                                             CHECK_ARGUMENT_EXPRESSION_ARRAY_NON_INTEGER;
                            check_constant_tag_array_report(input, incomplete ? part->token : bound, error, incomplete ? type : part->non_integer_bound,
                                                            incomplete ? 0 : parser->tree.parents[part->token], part->token);
                            type = BUSTER_TYPE_INT;
                        }
                        else
                        {
                            type = check_input_type_result(reader, part->kind == BUSTER_TYPE_KIND_ARRAY ? type_array(reader->types, type, part->extent) :
                               part->kind == BUSTER_TYPE_KIND_VARIABLE_ARRAY ? type_variable_array(reader->types, type, (uint32_t)part->extent) :
                                                                              type_incomplete_array(reader->types, type));
                            if (__builtin_expect(reader->enum_layout_query != NULL, 0))
                            {
                                check_constant_enum_layout_observe(reader, type, part->token, false);
                            }
                        }
                        if (type != 0 && !rejected && part->zero_length)
                        {
                            // Type names in typeof and constant queries use this reader. Their dimensions complete
                            // inside out; the sparse key prevents a later ordinary or constant read from repeating one.
                            const CheckWarningEvent event = {
                                .id = CHECK_WARNING_ID_ZERO_LENGTH_ARRAY,
                                .kind = CHECK_WARNING_EVENT_ZERO_LENGTH_ARRAY,
                                .token = part->token + 1,
                                .source = BUSTER_CHECK_WARNING_NO_SOURCE,
                                .flags = BUSTER_CHECK_WARNING_DEFAULT_IGNORED,
                                .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
                                .completion = i,
                                .suborder = input->type_operand != NULL ? input->end - part->token : 0,
                                .payload = { .token = BUSTER_CHECK_WARNING_NO_SOURCE, .data = parser->tree.parents[part->token] > part->token + 2 },
                                .range_begin = part->token + 1,
                                .range_end = input->type_operand != NULL ? parser->tree.parents[part->token] : 0,
                            };
                            check_input_warning_once(reader, &event);
                            type = !reader->output->resource ? type : 0;
                        }
                        noderef = check_input_noderef_wrap(reader, noderef);
                    }
                    noderef = part->noderef ? check_input_noderef_mark(reader, noderef) : noderef;
                }
                if (noderef_pending)
                {
                    check_input_noderef_placement(reader, first, end);
                }
                for (uint32_t attribute = frame->attribute_first; type != 0 && attribute != BUSTER_CHECK_NONE; attribute = attributes[attribute].next)
                {
                    CheckInputAttributes* parsed = &attributes[attribute].attributes->parsed;
                    frame->abi_origin = check_input_attribute_abi_origin(reader, parsed, frame->abi_origin);
                    type = check_input_attribute_abi(reader, parsed, type);
                }
                valid = type != 0;
                if (valid && frame->parameter)
                {
                    CheckConstantTypeFrame* parent = &frames[depth - 2];
                    CheckConstantPart* function = &parts[parent->function];
                    const bool only_void = type == BUSTER_TYPE_VOID && frame->name == BUSTER_CHECK_NONE && function->parameter_count == 0 && i == frame->end;
                    if (!only_void)
                    {
                        const TypeId adjusted = check_input_type_result(reader, type_adjust_parameter(reader->types, type));
                        valid = adjusted != 0 && type_kind(reader->types, adjusted) != BUSTER_TYPE_KIND_VOID;
                        if (valid)
                        {
                            const uint32_t name = frame->name != BUSTER_CHECK_NONE ? parser->tokens.names[frame->name] : 0;
                            parameters[parameter_count] = (CheckConstantParameter)
                            {
                                .type = adjusted,
                                .next = BUSTER_CHECK_NONE,
                                .name = name,
                                .noderef = check_input_noderef_adjust_parameter(reader, type, noderef),
                            };
                            valid = check_constant_parameter_unique(function, parameters, parameter_count);
                            if (function->parameter_last != BUSTER_CHECK_NONE)
                            {
                                parameters[function->parameter_last].next = parameter_count;
                            }
                            else
                            {
                                function->parameter_first = parameter_count;
                            }
                            function->parameter_last = parameter_count++;
                            function->parameter_count += 1;
                        }
                    }
                    parent->cursor = i;
                    if (i < frame->end && parser->tokens.kinds[i] == PARSE_KIND_COMMA)
                    {
                        parent->cursor = i + 1;
                        valid &= i + 1 < frame->end;
                    }
                    depth -= 1;
                }
                else if (valid)
                {
                    valid = frame->name == BUSTER_CHECK_NONE;
                    result = type;
                    reader->constant_abi_origin = frame->abi_origin;
                    reader->constant_noderef = noderef;
                    depth -= 1;
                }
            }
        }
    }
    arena_pop_to(reader->scratch, mark);
    return valid ? result : 0;
}

static uint32_t check_constant_punctuation(const Parser* parser, uint32_t first, uint32_t end, uint8_t punctuation);

// The duplicates that stopped a selection's walk over its associations in [separator + 1, close) (#2914), as clang
// gives them: a second default's error alone, with its note at the first (its parser's, which stops there and so leaves
// Sema none of the rest); or each association's type compatible with a later one's, for each association and then each
// later one in order, the earlier's -Wunreachable-code-generic-assoc first (CreateGenericSelectionExpr's loop). Only an
// invalid selection pays for this: its keys (check_generic_key) are compared 16 at a time and only a key's match asks
// the exact compatibility at the selection's source position. The association types are the expression reader's (selection_types)
// or, with `input`, the constant reader's (check_constant_type).
static void check_input_generic_duplicates(CheckInputReader* reader, CheckConstantInput* input, uint32_t separator, uint32_t close)
{
    const Parser* parser = reader->parser;
    const uint64_t mark = reader->scratch->length;
    const uint32_t capacity = (check_generic_associations(parser, separator + 1, close) + 15u) & ~15u;
    TypeId* keys = arena_push_array(reader->scratch, capacity + 16u, sizeof(TypeId), 64);
    TypeId* types = arena_push_array(reader->scratch, capacity, sizeof(TypeId), 4);
    uint32_t* starts = arena_push_array(reader->scratch, capacity, sizeof(uint32_t), 4);
    uint32_t* names = arena_push_array(reader->scratch, capacity, sizeof(uint32_t), 4);
    uint32_t* colons = arena_push_array(reader->scratch, capacity, sizeof(uint32_t), 4);
    uint32_t* ordinals = arena_push_array(reader->scratch, capacity, sizeof(uint32_t), 4);
    // (Whether an association's type has its error yet: a later one at its token is another, as clang's is.)
    bool* reported = arena_push_array(reader->scratch, capacity, sizeof(bool), 1);
    const bool valid = keys != NULL && types != NULL && starts != NULL && names != NULL && colons != NULL && ordinals != NULL && reported != NULL;
    reader->output->resource |= !valid;
    uint32_t count = 0;
    uint32_t defaults[2] = { BUSTER_CHECK_NONE, BUSTER_CHECK_NONE };
    uint32_t ordinal = 0;
    uint32_t association = separator + 1;
    if (valid)
    {
        // (Zero keys pad the last block: check_generic_key gives none.)
        memset(keys, 0, (uint64_t)(capacity + 16u) * sizeof(TypeId));
    }
    while (valid && association < close && defaults[1] == BUSTER_CHECK_NONE)
    {
        const uint32_t colon = check_constant_punctuation(parser, association, close, PARSE_KIND_COLON);
        const uint32_t after = colon < close ? check_constant_punctuation(parser, colon + 1, close, PARSE_KIND_COMMA) : close;
        const TypeId type = colon >= close ? 0 : input != NULL ? check_constant_type(input, association, colon) : reader->selection_types[colon];
        if (parser->tokens.kinds[association] == PARSE_KIND_DEFAULT)
        {
            defaults[defaults[0] != BUSTER_CHECK_NONE] = association;
        }
        else if (type != 0 && count < capacity)
        {
            ordinals[count] = ordinal;
            // (The type name's TypeLoc begins past its qualifiers, as check_generic_unreachable's location does.)
            uint32_t at = association;
            while (at + 1 < colon && parser->tokens.kinds[at] == PARSE_KIND_QUALIFIER)
            {
                at += 1;
            }
            keys[count] = check_generic_key(reader->types, type);
            types[count] = type;
            starts[count] = association;
            names[count] = at;
            colons[count] = colon;
            reported[count] = false;
            count += 1;
        }
        ordinal += parser->tokens.kinds[association] != PARSE_KIND_DEFAULT;
        association = after + 1;
    }
    if (defaults[1] != BUSTER_CHECK_NONE)
    {
        const uint32_t before = reader->output->report_count;
        check_input_report(reader, defaults[1], CHECK_INPUT_GENERIC_DEFAULT);
        if (reader->output->report_count > before)
        {
            reader->output->reports[before].note_token = defaults[0];
            reader->output->reports[before].note_kind = CHECK_INPUT_NOTE_GENERIC_DEFAULT;
        }
    }
    for (uint32_t i = 0; defaults[1] == BUSTER_CHECK_NONE && i < count; i += 1)
    {
        check_generic_unreachable(reader, starts[i], colons[i], types[i], close, ordinals[i]);
        const __m512i key = _mm512_set1_epi32((int)keys[i]);
        for (uint32_t block = (i + 1) & ~15u; block < count; block += 16)
        {
            // (Lanes at or before i are no later association's.)
            uint32_t candidates = _mm512_cmpeq_epi32_mask(_mm512_loadu_si512(keys + block), key) & (uint32_t)(UINT64_C(0xffffffff) << ((i + 1) > block ? (i + 1) - block : 0));
            while (candidates != 0)
            {
                const uint32_t j = block + (uint32_t)__builtin_ctz(candidates);
                candidates &= candidates - 1;
                const TypeAnswer answer = type_compatible_at(reader->types, types[j], types[i], reader->transparent_unions, reader->types->tags.count, close + 1);
                reader->output->resource |= answer == TYPE_ANSWER_FULL;
                const uint32_t before = reader->output->report_count;
                if (answer == TYPE_ANSWER_YES)
                {
                    check_input_report_typed(reader, names[j], CHECK_INPUT_GENERIC_COMPATIBLE, types[j], colons[j], types[i]);
                }
                if (reader->output->report_count > before)
                {
                    CheckInputReport* report = reader->output->reports + before;
                    report->detail = check_input_typedef_spelling(reader->output, parser, colons[i]);
                    report->note_token = names[i];
                    report->note_kind = CHECK_INPUT_NOTE_GENERIC_COMPATIBLE;
                    report->repeated = reported[j];
                    reported[j] = true;
                    // (At the selection's `)`, in clang's order: check_generic_suborder.)
                    report->completion = close + 1;
                    report->suborder = check_generic_suborder(ordinals[i], ordinals[j] + 1);
                }
            }
        }
    }
    arena_pop_to(reader->scratch, mark);
}

// Mark only declarator syntax. Array-bound expressions remain ordinary expression nodes and can themselves
// contain casts/type queries; the increasing source-order pass will refine each nested type range afterward. A C23
// attribute list's `[[` is no bound (#2293): its arguments stay the type's syntax, as GNU lists' do.
static void check_constant_mark_type(CheckConstantInput* input, uint32_t first, uint32_t end)
{
    const Parser* parser = input->reader->parser;
    for (uint32_t token = first; token < end; token += 1)
    {
        input->syntax[token - input->first] = true;
    }
    for (uint32_t token = first; token < end; token += 1)
    {
        if (parser->tokens.kinds[token] == PARSE_KIND_L_SQUARE && token + 1 < end && parser->tokens.kinds[token + 1] == PARSE_KIND_L_SQUARE)
        {
            const uint32_t close = parser->tree.parents[token];
            token = close > token && close < end ? close : token;
        }
        else if (parser->tokens.kinds[token] == PARSE_KIND_L_SQUARE)
        {
            const uint32_t close = parser->tree.parents[token];
            if (close > token && close < end)
            {
                for (uint32_t item = token + 1; item < close; item += 1)
                {
                    input->syntax[item - input->first] = false;
                }
                token = close;
            }
        }
    }
}

static uint32_t check_constant_punctuation(const Parser* parser, uint32_t first, uint32_t end, uint8_t punctuation)
{
    uint32_t token = first;
    uint32_t conditionals = 0;
    while (token < end)
    {
        const uint8_t kind = parser->tokens.kinds[token];
        if (kind == punctuation && conditionals == 0)
        {
            break;
        }
        if (kind == PARSE_KIND_L_PAREN || kind == PARSE_KIND_L_SQUARE || kind == PARSE_KIND_L_BRACE)
        {
            const uint32_t close = parser->tree.parents[token];
            token = close > token && close < end ? close + 1 : end;
        }
        else
        {
            // A conditional's middle operand is an expression, where a top-level comma is an operator.
            conditionals += punctuation == PARSE_KIND_COMMA && kind == PARSE_KIND_QUESTION;
            conditionals -= kind == PARSE_KIND_COLON && conditionals != 0;
            token += 1;
        }
    }
    return token;
}

static uint32_t check_constant_separator(CheckConstantInput* input, uint32_t first, uint32_t end)
{
    return check_constant_punctuation(input->reader->parser, first, end, PARSE_KIND_COMMA);
}

#include "c_check_intrinsic_input.c"

// A marked member's access that the evaluator reads (#147, CheckInputReader.evaluated_members): `token` is its `.` or
// `->` (an arrow's operand a pointer to the record), `base` its operand's type, `name` the member's name. Only a marked
// member's is kept, for check_input_deprecated_uses.
static void check_input_evaluated_member(CheckInputReader* reader, uint32_t token, bool arrow, TypeId base, uint32_t name)
{
    const TypeTable* types = reader->types;
    TypeId record = type_is_valid(types, base) ? type_strip_aligned(types, base) : 0;
    record = arrow ? (record != 0 && type_kind(types, record) == BUSTER_TYPE_KIND_POINTER ? type_strip_aligned(types, type_element(types, record)) : 0) : record;
    const uint8_t kind = record != 0 ? type_kind(types, type_unqualified(record)) : BUSTER_TYPE_KIND_NONE;
    uint64_t offset = 0;
    uint32_t qualifiers = 0;
    const uint32_t member = kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION ? type_lookup_member(types, record, name, &offset, &qualifiers) : 0;
    const bool marked = member != 0 && member != BUSTER_TYPE_MEMBER_UNKNOWN &&
                        check_marked_member(reader->output->marked_members, reader->output->marked_member_count, member) != NULL;
    if (marked && reader->evaluated_member_count == reader->evaluated_member_capacity && !reader->output->resource)
    {
        const uint32_t capacity = reader->evaluated_member_capacity != 0 ? reader->evaluated_member_capacity * 2 : 16;
        uint32_t* grown = capacity <= UINT32_MAX / 2 ? BUSTER_ARENA_PUSH_ARRAY(reader->arena, uint32_t, (uint64_t)capacity * 2) : NULL;
        reader->output->resource |= grown == NULL;
        if (grown != NULL)
        {
            if (reader->evaluated_member_count != 0)
            {
                memcpy(grown, reader->evaluated_members, (uint64_t)reader->evaluated_member_count * 2 * sizeof(*grown));
            }
            reader->evaluated_members = grown;
            reader->evaluated_member_capacity = capacity;
        }
    }
    if (marked && reader->evaluated_member_count < reader->evaluated_member_capacity)
    {
        reader->evaluated_members[reader->evaluated_member_count * 2] = token + 1;
        reader->evaluated_members[reader->evaluated_member_count * 2 + 1] = member;
        reader->evaluated_member_count += 1;
    }
}


// Declaration queries can encounter a missing library name before the main reader reaches it, including an
// address/sizeof operand. Bind it at that source point using the ordinary declaration path. Intrinsics still
// require a direct call; replay reads the captured types instead of creating a new declaration in a closed scope.
static TypeId check_constant_intrinsic_type(CheckConstantInput* input, uint32_t token, uint32_t handle)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    TypeId type = 0;
    if (handle == 0)
    {
        if (!input->cached)
        {
            if (reader->output->symbol_pragmas == NULL || (input->scoped_names && reader->declared_types[token] != 0) || !check_input_symbol_unbound_use(reader, token))
            {
                const bool balanced = input->raw && token + 1 < input->end && check_input_attribute_call_open(parser, token + 1) &&
                                      parser->tree.parents[token + 1] < input->end;
                check_input_implicit_function_known(reader, token, NULL, balanced);
            }
            type = reader->declared_types[token];
        }
        if (type == 0 && parser->tree.parents[token] < input->end && check_input_intrinsic_call_shape(parser, token))
        {
            const uint32_t close = parser->tree.parents[token];
            const bool prepared = input->cached ? reader->output->intrinsic_ids != 0 && reader->output->intrinsic_ids[close] != 0 :
                                  check_input_intrinsic_prepare(reader, token) == CHECK_INPUT_INTRINSIC_PREPARED;
            if (prepared)
            {
                type = check_input_intrinsic_type(reader, token);
            }
        }
    }
    return type;
}

// Whether a type name starts at `token`: a specifier, a tag, typeof, _Atomic, or a GNU attribute (#1447:
// `typeof(__attribute__((aligned(8))) int)`), which no expression starts with.
static bool check_constant_type_start(const Parser* parser, uint32_t token)
{
    const uint8_t kind = parser->tokens.kinds[token];
    return parser->tree.roles[token] == PARSE_ROLE_SPECIFIER || kind == PARSE_KIND_STRUCT || kind == PARSE_KIND_ENUM ||
           kind == PARSE_KIND_TYPEOF || kind == PARSE_KIND_ATOMIC || kind == PARSE_KIND_ATTRIBUTE;
}

static bool check_constant_raw_type_start(CheckConstantInput* input, uint32_t token);
static bool check_constant_raw_expression(CheckConstantInput* input, uint32_t first, uint32_t end);

// These builtins have two source operands but only one value operand. Keep the destination as a type job so
// nested typeof/attribute queries finish before the call, without entering the source declaration reader.
static bool check_constant_type_builtin_prepare(CheckConstantInput* input, uint32_t opening, uint16_t builtin)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const uint32_t closing = parser->tree.parents[opening];
    const uint32_t separator = closing < input->end ? check_constant_punctuation(parser, opening + 1, closing, PARSE_KIND_COMMA) : closing;
    const bool valid = opening + 1 < separator && separator + 1 < closing && closing < input->end &&
                       check_constant_punctuation(parser, separator + 1, closing, PARSE_KIND_COMMA) == closing;
    if (valid)
    {
        const bool first_type = builtin == CBUILTIN_BIT_CAST;
        const uint32_t first = first_type ? opening + 1 : separator + 1;
        const uint32_t end = first_type ? separator : closing;
        input->syntax[opening - 1 - input->first] = true;
        input->type_begin[closing - input->first] = first;
        check_constant_mark_type(input, first, end);
        check_input_rare_claim(reader, &reader->builtins[closing]);
        reader->builtins[closing] = builtin;
    }
    return valid;
}

// Attribute syntax is scanned once, without evaluating its operands. Each group is an explicit dependency job:
// normal expressions complete it at the group's postorder close; raw attribute tokens complete it inside out.
static bool check_constant_attribute_prepare(CheckConstantInput* input, uint32_t owner, uint32_t* cursor, bool type_specifiers)
{
    CheckInputReader* reader = input->reader;
    const uint32_t first = *cursor;
    bool valid = true;
    if (check_input_attribute_starts(reader->parser, first, input->end))
    {
        CheckConstantAttributes* job = arena_push(reader->scratch, sizeof(CheckConstantAttributes), 8);
        reader->output->resource |= job == 0;
        valid = job != 0;
        if (valid)
        {
            *job = (CheckConstantAttributes)
            {
                .owner = owner,
                .publish = !input->cached && check_input_attributes_at(reader->output, owner) == 0,
            };
            valid = check_input_attributes_in_place(reader, cursor, input->end, &job->parsed, type_specifiers, false, false);
        }
        if (valid)
        {
            job->end = *cursor;
            input->attribute_starts[first - input->first] = job;
            input->attribute_ends[*cursor - 1 - input->first] = job;
            memset(input->attribute_syntax + first - input->first, 1, *cursor - first);
            memset(input->syntax + first - input->first, 1, *cursor - first);
            for (uint32_t i = 0; valid && i < job->parsed.count; i += 1)
            {
                const CheckInputAttribute* attribute = &job->parsed.records[i];
                const bool scalar = attribute->schema == CHECK_ATTRIBUTE_INTEGER;
                const bool list = attribute->schema == CHECK_ATTRIBUTE_INTEGER_LIST || attribute->schema == CHECK_ATTRIBUTE_IDENTIFIER_INTEGERS;
                for (uint32_t argument = attribute->schema == CHECK_ATTRIBUTE_IDENTIFIER_INTEGERS; valid && !attribute->resolved &&
                     (scalar || list) && argument < (scalar ? 1 : attribute->argument_count); argument += 1)
                {
                    uint32_t begin = attribute->argument_first;
                    uint32_t end = attribute->argument_end;
                    valid = scalar || check_input_attribute_argument(attribute, argument, &begin, &end);
                    if (valid)
                    {
                        memset(input->attribute_syntax + begin - input->first, 0, end - begin);
                        memset(input->syntax + begin - input->first, 0, end - begin);
                        if (input->raw_attribute_arguments && attribute->standard)
                        {
                            for (uint32_t token = begin; token < end; token += 1)
                            {
                                input->statement_syntax[token - input->first] |= BUSTER_CHECK_CONSTANT_RAW_ARGUMENT;
                            }
                        }
                        const bool type = attribute->kind == CHECK_ATTRIBUTE_ALIGNAS &&
                                          (input->raw ? check_constant_raw_type_start(input, begin) : check_constant_type_start(reader->parser, begin));
                        if (type)
                        {
                            check_constant_mark_type(input, begin, end);
                        }
                    }
                }
            }
        }
    }
    return valid;
}

static bool check_constant_tag_prepare(CheckConstantInput* input, uint32_t token)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    uint32_t cursor = token + 1;
    bool valid = check_constant_attribute_prepare(input, token, &cursor, false);
    if (valid && cursor < input->end && parser->tokens.kinds[cursor] == PARSE_KIND_IDENTIFIER)
    {
        input->attribute_syntax[cursor - input->first] = true;
        cursor += 1;
    }
    valid = valid && check_constant_attribute_prepare(input, token, &cursor, false);
    if (valid)
    {
        input->tag_next[token - input->first] = input->tag_finishes[cursor - input->first];
        input->tag_finishes[cursor - input->first] = token + 1;
    }
    return valid;
}

// The ordered source reader can complete an inline record before entering this evaluator. Its member types,
// attribute operands and binding events are already retained; revisiting those tokens would both duplicate
// work and move the binding stream backwards. Consume that exact completed identity as one type specifier.
static uint32_t check_constant_completed_tag(CheckConstantInput* input, uint32_t token)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    uint32_t end = token;
    const uint8_t kind = parser->tokens.kinds[token];
    const TypeId tag = input->syntax[token - input->first] && (kind == PARSE_KIND_STRUCT || kind == PARSE_KIND_ENUM) ? check_input_memo_get(reader, reader->tag_types, token) : 0;
    if (tag != 0)
    {
        const uint32_t body = check_input_tag_body(parser, token, input->end);
        const uint32_t close = body < input->end && parser->tokens.kinds[body] == PARSE_KIND_L_BRACE ? parser->tree.parents[body] : input->end;
        const uint32_t after = check_input_memo_get(reader, reader->tag_ends, token);
        if (body < close && close < after && after <= input->end && type_is_complete(reader->types, tag))
        {
            memset(input->syntax + token - input->first, 1, after - token);
            memset(input->attribute_syntax + token - input->first, 1, after - token);
            end = after;
        }
    }
    return end;
}

// A tag activation follows all operands in its header. Deferring this small job preserves the binding stream's
// monotonically increasing source points even when an attribute introduces a nested, previously unseen tag.
static bool check_constant_tag_finish(CheckConstantInput* input, uint32_t position)
{
    bool valid = true;
    for (uint32_t next = input->tag_finishes[position - input->first]; valid && next != 0;)
    {
        const uint32_t token = next - 1;
        const bool definition = input->deferred_tags && position < input->end &&
                                input->reader->parser->tokens.kinds[position] == PARSE_KIND_L_BRACE;
        valid = (input->cached ? check_input_memo_get(input->reader, input->reader->tag_types, token) : check_input_tag_identity(input->reader, token, input->end, definition, 0)) != 0;
        if (valid && definition)
        {
            input->pending_tag = token;
        }
        next = input->tag_next[token - input->first];
    }
    return valid;
}

static bool check_constant_attribute_evaluate(CheckConstantInput* input, CheckConstantAttributes* job)
{
    CheckInputReader* reader = input->reader;
    bool valid = true;
    for (uint32_t i = 0; valid && i < job->parsed.count; i += 1)
    {
        const CheckInputAttribute* attribute = &job->parsed.records[i];
        const bool scalar = attribute->schema == CHECK_ATTRIBUTE_INTEGER;
        const bool list = attribute->schema == CHECK_ATTRIBUTE_INTEGER_LIST || attribute->schema == CHECK_ATTRIBUTE_IDENTIFIER_INTEGERS;
        for (uint32_t argument = attribute->schema == CHECK_ATTRIBUTE_IDENTIFIER_INTEGERS; valid && !attribute->resolved &&
             (scalar || list) && argument < (scalar ? 1 : attribute->argument_count); argument += 1)
        {
            uint32_t first = attribute->argument_first;
            uint32_t end = attribute->argument_end;
            valid = scalar || check_input_attribute_argument(attribute, argument, &first, &end);
            const bool type_argument = valid && attribute->kind == CHECK_ATTRIBUTE_ALIGNAS &&
                                       (input->raw ? check_constant_raw_type_start(input, first) : check_constant_type_start(reader->parser, first));
            int64_t integer = 0;
            bool unresolved = false;
            if (valid && type_argument)
            {
                const TypeId type = check_constant_type(input, first, end);
                valid = type != 0 && type_is_complete(reader->types, type);
                integer = valid ? (int64_t)1 << type_alignment_log2(reader->types, type) : 0;
            }
            else if (valid)
            {
                CheckValue value = { 0 };
                valid = (!check_constant_raw_range(input, first) || check_constant_raw_expression(input, first, end)) &&
                        check_constant_range_value(input, first, end, &value);
                const bool integral = valid && check_input_integer_attribute(reader, &value) && check_action_i64(reader->types, &value, &integer);
                // vector_size's size of no integer constant stays unresolved: its element type is checked first, then its
                // size, with clang's error (check_input_vector_size, #147).
                unresolved = valid && !integral && (attribute->kind == CHECK_ATTRIBUTE_VECTOR_SIZE || attribute->kind == CHECK_ATTRIBUTE_ADDRESS_SPACE);
                // clang's errors of an argument that is no integer constant (#147), as the reader's evaluation gives them.
                if (!integral && !unresolved)
                {
                    check_input_attribute_constant_error(reader, &job->parsed, attribute, scalar ? 0 : argument, first, end);
                }
                valid = integral || unresolved;
                if (integral)
                {
                    check_input_constant_warning(reader, first, end, &value, true);
                }
            }
            valid = valid && (unresolved || (scalar ? check_input_attribute_value(reader, &job->parsed, i, integer) :
                                                      check_input_attribute_argument_value(reader, &job->parsed, i, argument, integer)));
        }
    }
    if (valid && job->publish)
    {
        CheckInputAttributes* combined = arena_push(reader->arena, sizeof(CheckInputAttributes), 8);
        reader->output->resource |= combined == 0;
        valid = combined != 0;
        if (valid)
        {
            const CheckInputAttributes empty = { 0 };
            CheckInputAttributes* previous = check_input_attributes_at(reader->output, job->owner);
            valid = check_input_attribute_merge(reader, previous != 0 ? previous : &empty, &job->parsed, combined);
            check_input_set_attributes_at(reader->output, job->owner, valid ? combined : previous);
            job->publish = !valid;
        }
    }
    return valid;
}

// The builtin an identifier names in the unit's language mode, cached per identifier (CheckInputReader.builtin_names): the
// catalog's (cbuiltin_resolve), or one of C23's <stdbit.h> functions as library builtins (cbuiltin_stdc_library_resolve), which a
// call is only where it calls the unit's declaration of the function (check_input_stdc_library_call), never where no
// declaration binds the name.
static uint16_t check_constant_builtin_name(CheckInputReader* reader, uint32_t identifier)
{
    uint16_t builtin = reader->builtin_names[identifier];
    if (builtin == UINT16_MAX)
    {
        const InternSpan span = reader->pp->table->spans[identifier];
        const char* spelling = (const char*)reader->pp->table->records + span.offset;
        builtin = (uint16_t)cbuiltin_resolve(spelling, span.length);
        builtin = builtin != CBUILTIN_NONE ? builtin : (uint16_t)cbuiltin_stdc_library_resolve(spelling, span.length);
        // __builtin_c23_va_start is clang's builtin in C23 alone (its C23_LANG row, cbuiltin_languages): before C23 its
        // name is an unknown builtin's (#2121, check_input_implicit_function).
        builtin = builtin == CBUILTIN_C23_VA_START && reader->pp->options.language.standard < 2023 ? (uint16_t)CBUILTIN_NONE : builtin;
        reader->builtin_names[identifier] = builtin;
    }
    return builtin;
}

// The last token of a call's callee written as `token` in parentheses (`(name)(...)`, `((name))(...)`), which clang's call
// takes through them (CallExpr's IgnoreParens), or `token` itself; `*first` gets the outermost '(' (`token` without one).
static uint32_t check_input_callee_end(const Parser* parser, uint32_t token, uint32_t* first)
{
    uint32_t low = token;
    uint32_t high = token;
    while (low > 0 && high + 1 < parser->tokens.count && parser->tree.roles[low - 1] == PARSE_ROLE_OPEN_GROUP &&
           parser->tree.roles[high + 1] == PARSE_ROLE_CLOSE_GROUP && parser->tree.parents[low - 1] == high + 1)
    {
        low -= 1;
        high += 1;
    }
    *first = low;
    return high;
}

// The name of a builtin's call and the parentheses around it (check_input_callee_end), within the input: its syntax.
static void check_constant_callee_syntax(CheckConstantInput* input, uint32_t token)
{
    uint32_t group = token;
    const uint32_t end = check_input_callee_end(input->reader->parser, token, &group);
    for (uint32_t t = group >= input->first ? group : token; t <= end && t < input->end; t += 1)
    {
        input->syntax[t - input->first] = true;
    }
}

// Whether the identifier at `token`, which no declaration binds, is __builtin_invoke's name before its call's '(' (in
// parentheses or not), whose call is its first argument's (#148): the name is the call's syntax, as the reader drops it.
static bool check_constant_invoke(CheckConstantInput* input, uint32_t token, uint32_t handle)
{
    const Parser* parser = input->reader->parser;
    uint32_t group = token;
    const uint32_t end = check_input_callee_end(parser, token, &group);
    return handle == 0 && check_constant_builtin_name(input->reader, parser->tokens.names[token]) == CBUILTIN_INVOKE && end + 1 < input->end &&
           parser->tree.roles[end + 1] == PARSE_ROLE_OPEN_CALL;
}

// Whether the identifier at `token`, bound to the declaration of binding `handle`, is a call of C23's <stdbit.h> function
// `builtin` as clang's library builtin (#148, cbuiltin_stdc_library): the name a builtin of the unit (pp_library_builtin:
// C23's, unless -fno-builtin, -ffreestanding or -fno-builtin-NAME says otherwise), its declaration a function of external
// linkage of the row's prototype (Sema's BuiltinAttr: unsigned int, bool or the parameter's type, of unsigned char,
// short, int, long or long long), called with one argument. clang computes such a call inline (its fold, or the generic
// builtin's code), whatever function the unit defines of that name; a call of another count stays the declaration's
// call, which gives the count's errors as clang does. Any other use of the name (its address) is the declaration's.
static bool check_input_stdc_library_call(CheckInputReader* reader, uint32_t token, uint32_t handle, uint16_t builtin)
{
    const Parser* parser = reader->parser;
    uint32_t group = token;
    const uint32_t end = token < parser->tokens.count ? check_input_callee_end(parser, token, &group) : token;
    const uint32_t close = end < parser->tokens.count ? parser->tree.parents[end] : parser->tokens.count;
    const bool call = handle != 0 && close < parser->tokens.count && parser->tree.roles[close] == PARSE_ROLE_CLOSE_CALL && end + 1 < close &&
                      parser->tree.roles[end + 1] == PARSE_ROLE_OPEN_CALL && end + 2 < close &&
                      check_constant_punctuation(parser, end + 2, close, PARSE_KIND_COMMA) == close;
    const uint32_t declaration = call ? reader->bindings.declaration[handle - 1] : BUSTER_CHECK_NONE;
    const IdentId name = parser->tokens.names[token];
    bool result = declaration < parser->tokens.count && reader->declaration_kinds[declaration] == C_BINDING_FUNCTION && check_input_linkage(reader->declaration_bits, declaration) == 2 &&
                  pp_library_builtin(&reader->pp->options, intern_bytes(reader->pp->table, name), intern_length(reader->pp->table, name));
    const TypeTable* types = reader->types;
    const TypeId function = result ? type_strip_aligned(types, reader->declared_types[declaration]) : 0;
    result = result && type_kind(types, function) == BUSTER_TYPE_KIND_FUNCTION;
    const uint8_t flags = result ? types->types.flags[type_index(function)] : 0;
    uint32_t count = 0;
    const TypeId* parameters = result ? type_parameters(types, function, &count) : NULL;
    const CBuiltinId generic = cbuiltin_stdc_generic(builtin);
    const TypeId parameter = check_builtin_bits_parameter((CBuiltinId)builtin);
    const TypeId returned = generic == CBUILTIN_STDC_HAS_SINGLE_BIT ? BUSTER_TYPE_BOOL :
                            generic == CBUILTIN_STDC_BIT_FLOOR || generic == CBUILTIN_STDC_BIT_CEIL ? parameter : BUSTER_TYPE_UINT;
    result = result && (flags & BUSTER_TYPE_FLAG_PROTOTYPE) != 0 && (flags & BUSTER_TYPE_FLAG_VARIADIC) == 0 && count == 1 &&
             type_unqualified(type_strip_aligned(types, parameters[0])) == parameter && type_unqualified(type_strip_aligned(types, type_return(types, function))) == returned;
    return result;
}

// Whether a catalog builtin's name `builtin` (but a <stdbit.h> function's, check_input_stdc_library_call's), bound to
// the declaration of binding `handle`, stays the builtin (#1843): a function's declaration with external linkage, which
// clang's FunctionDecl::getBuiltinID keeps the builtin's (__builtin_bswap32 declared `unsigned __builtin_bswap32(unsigned);`),
// its type compatible with the builtin's or clang's error at it (check_input_builtin_declaration). A static function and an
// object of the name are the program's.
static bool check_input_builtin_kept(const CheckInputReader* reader, uint32_t handle, uint16_t builtin)
{
    const uint32_t declaration = handle != 0 ? reader->bindings.declaration[handle - 1] : BUSTER_CHECK_NONE;
    return builtin != CBUILTIN_NONE && !cbuiltin_stdc_library(builtin) && declaration < reader->parser->tokens.count &&
           reader->declaration_kinds[declaration] == C_BINDING_FUNCTION && check_input_linkage(reader->declaration_bits, declaration) == 2;
}

static uint16_t check_constant_integer_builtin(CheckConstantInput* input, uint32_t token, uint32_t handle)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    // A name in parentheses calls its builtin too (check_input_callee_end), within the input.
    uint32_t group = token;
    const uint32_t end = check_input_callee_end(parser, token, &group);
    const uint32_t open = group >= input->first ? end + 1 : token + 1;
    const uint32_t close = open < input->end ? parser->tree.parents[open] : input->end;
    uint16_t builtin = CBUILTIN_NONE;
    const bool called = open < close && close < input->end && parser->tokens.kinds[open] == PARSE_KIND_L_PAREN &&
                        (input->raw || parser->tree.roles[close] == PARSE_ROLE_CLOSE_CALL);
    if (called && (handle == 0 || check_input_builtin_kept(reader, handle, check_constant_builtin_name(reader, parser->tokens.names[token]))))
    {
        builtin = reader->builtins[close];
        if (!input->cached)
        {
            builtin = check_constant_builtin_name(reader, parser->tokens.names[token]);
            // A <stdbit.h> function's name that no declaration binds is no builtin (an implicit declaration's call).
            builtin = cbuiltin_stdc_library(builtin) ? CBUILTIN_NONE : builtin;
            if (builtin > CBUILTIN_NONE && (builtin < CBUILTIN_COUNT || check_input_complex_builtin((CBuiltinId)builtin) || check_graph_builtin_op((CBuiltinId)builtin) != CHECK_OP_COUNT))
            {
                check_input_rare_claim(reader, &reader->builtins[close]);
                reader->builtins[close] = builtin;
            }
        }
    }
    else if (called)
    {
        // A call of the unit's declaration of a <stdbit.h> function that clang makes the builtin (an enumerator's).
        builtin = input->cached ? reader->builtins[close] : check_constant_builtin_name(reader, parser->tokens.names[token]);
        const bool library = cbuiltin_stdc_library(builtin) && (input->cached || check_input_stdc_library_call(reader, token, handle, builtin));
        if (library && !input->cached)
        {
            check_input_rare_claim(reader, &reader->builtins[close]);
            reader->builtins[close] = builtin;
        }
        builtin = library ? builtin : CBUILTIN_NONE;
    }
    // __builtin_invoke's call is its first argument's (check_input_declaration's walk), never a constant.
    return builtin != CBUILTIN_INVOKE && (builtin < CBUILTIN_COUNT || check_input_complex_builtin((CBuiltinId)builtin) || check_graph_builtin_op((CBuiltinId)builtin) != CHECK_OP_COUNT) ?
           builtin : CBUILTIN_NONE;
}

// A deferred typeof region has already passed through the ordered declaration reader. Its declaration tokens
// are syntax, while initializer expressions and ordinary statements still need type actions. Bit 1 marks that
// syntax; bit 2 flows once up each declaration's parser edges, stopping at its statement terminator. This also
// makes a final declaration yield void without confusing an initializer's value with the region result.
static void check_constant_source_regions(CheckConstantInput* input)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    uint32_t region_end = input->first;
    for (uint32_t token = input->first; input->cached && token < input->end; token += 1)
    {
        if (parser->tree.roles[token] == PARSE_ROLE_OPEN_GROUP && token + 1 < input->end &&
            parser->tree.roles[token + 1] == PARSE_ROLE_OPEN_BLOCK && parser->tree.parents[token] < input->end)
        {
            const uint32_t end = parser->tree.parents[token] + 1;
            region_end = end > region_end ? end : region_end;
        }
        if (token < region_end)
        {
            const uint32_t index = token - input->first;
            // The graph omits an intrinsic's callee in favor of its call record. A cached type query still needs
            // that callee's function type; treating it as declaration syntax loses the call inside ({ ... }).
            if (reader->ignored[token] && check_input_intrinsic_type(reader, token) == 0)
            {
                input->statement_syntax[index] |= 1;
                input->syntax[index] = true;
            }
            if (parser->tokens.kinds[token] == PARSE_KIND_IDENTIFIER && reader->output->declarations[token] == token &&
                check_sparse_get(reader->output->declaration_bodies, token) == reader->function_body)
            {
                input->statement_syntax[index] |= 2;
            }
        }
    }
}

// A tag that a prototype's list names first has the prototype's scope (C11 6.2.1p4) and ends at the list's `)`, as
// check_input_declarator ends a declarator's (#437): `typeof(int (*)(struct Z *))`'s Z isn't a later `struct Z`. The
// binding mark at the `(` waits at its `)`, since binding may yield inside the list for a tag's body and resume there.
// The list is a scope a level deeper than the one around it, as a declarator's is (check_input_declaration_depth), so
// that what a definition in it declares, read while binding waits, makes a tag of its own and conflicts with no name
// outside the list (`int f(int K, int a[sizeof(void (*)(enum E { K }))])`, #438).
static void check_constant_prototype_open(CheckConstantInput* input, uint32_t token)
{
    const uint32_t close = input->reader->parser->tree.parents[token];
    if (!input->cached && close > token && close < input->end)
    {
        input->prototype_marks[close - input->first] = c_bindings_mark(&input->reader->bindings) + 1;
        input->reader->prototype_depth += 1;
    }
}

static uint32_t check_typo_walk_value(CheckInputReader* reader, uint32_t token);
static void check_typo_suggestion(const CheckInputReader* reader, uint32_t token, uint32_t* detail, uint32_t* subject);

// A declarator may read its constant again. Index both report lists once, then maintain the index as reports arrive.
static bool check_constant_name_reported(CheckInputReader* reader, uint32_t token)
{
    CheckInput* output = reader->output;
    if (reader->undeclared_report_counts == NULL)
    {
        uint32_t* const counts = BUSTER_ARENA_PUSH_ARRAY(reader->arena, uint32_t, output->token_count);
        output->resource |= counts == NULL;
        if (counts != NULL)
        {
            memset(counts, 0, (uint64_t)output->token_count * sizeof(*counts));
            for (uint32_t list = 0; list < 2; list += 1)
            {
                const CheckInputReport* reports = list == 0 ? output->reports : output->recovered_reports;
                const uint32_t count = list == 0 ? output->report_count : output->recovered_count;
                for (uint32_t r = 0; r < count; r += 1)
                {
                    if (reports[r].message == CHECK_INPUT_UNDECLARED && reports[r].token < output->token_count)
                    {
                        counts[reports[r].token] += 1;
                    }
                }
            }
            reader->undeclared_report_counts = counts;
        }
    }
    return output->resource || reader->undeclared_report_counts[token] != 0;
}

// The diagnostic reparse marks the original delimiters of the member operand it kept. Match the constant
// reader's exact slice, so a nested type or another constant in the same declaration cannot consume its error.
static bool check_constant_recovered_member(const CheckConstantInput* input)
{
    const Parser* parser = input->reader->parser;
    const uint32_t end = input->end;
    const uint32_t open = input->first - 1;
    bool member = false;
    if (input->first != 0 && input->first < end && end < parser->tokens.count)
    {
        const bool marked = (parser->tokens.flags[end] & BUSTER_PARSE_MEMBER_RECOVERY) != 0;
        const bool array = parser->tree.roles[open] == PARSE_ROLE_OPEN_SUBSCRIPT && parser->tree.parents[open] == end;
        member = (array && (marked || (parser->tokens.flags[open] & BUSTER_PARSE_MEMBER_RECOVERY) != 0)) ||
                 (marked && parser->tree.roles[open] == PARSE_ROLE_BITFIELD && parser->tokens.kinds[end] == PARSE_KIND_SEMI);
    }
    return member;
}

// Mark only this operand's dependent delimiter. A bad argument still leaves a recovery call, and a statement
// expression can discard a bad statement. Their errors remain publishable in a repaired record either way.
static void check_constant_member_error(CheckConstantInput* input, uint32_t report)
{
    CheckInput* output = input->reader->output;
    if (report < output->report_count && !output->resource)
    {
        const Parser* parser = input->reader->parser;
        output->reports[report].member_operand = true;
        bool unusable = true;
        for (uint32_t at = output->reports[report].token; unusable && at >= input->first && at < input->end; at = parser->tree.parents[at])
        {
            const uint8_t role = parser->tree.roles[at];
            unusable = role != PARSE_ROLE_CLOSE_CALL && role != PARSE_ROLE_CLOSE_BLOCK;
        }
        if (unusable && output->invalid_member_operands == NULL)
        {
            output->invalid_member_operands = BUSTER_ARENA_PUSH_ARRAY(input->reader->arena, uint8_t, output->token_count);
            output->resource |= output->invalid_member_operands == NULL;
            if (!output->resource)
            {
                memset(output->invalid_member_operands, 0, output->token_count);
            }
        }
        if (unusable && !output->resource)
        {
            output->invalid_member_operands[input->first] = 1;
        }
    }
}

static void check_constant_literal(CheckConstantInput* input, uint32_t token, CheckLiteral* literal)
{
    CheckInputReader* reader = input->reader;
    check_input_literal(reader, token, literal);
    if (!literal->valid && check_constant_recovered_member(input))
    {
        const uint32_t before = reader->output->report_count;
        check_input_report(reader, token, check_input_literal_report(literal));
        check_constant_member_error(input, before);
    }
}

// An undeclared name at `token` that a declarator's constant binds (#1447): an enumerator's value, a bit-field's width,
// an array's bound, a typeof's operand, a _BitInt's width or a designator's index. Its error is clang's, at the name, as
// its parser gives it on reading the name (Sema::DiagnoseEmptyLookup), each in the expression's order. A typo's correction
// (c_check_typo.c) is taken as if it were written: its error is recovered, and the name binds that declaration, a use of
// it by the declaration's own name, so that the unused declarations' analysis counts it as clang marks it referenced.
// One with no correction is recovered where the reading's caller recovers the declaration (CHECK_CONSTANT_NAMES_RECOVER),
// and otherwise ends the walk. None of this is done on a lane or by a deferred reader, whose unit with an undeclared name
// is read again in source order. Before C23 the walk handles a direct callee as an implicit declaration.
static void check_constant_name(CheckConstantInput* input, uint32_t token)
{
    CheckInputReader* reader = input->reader;
    CheckInput* output = reader->output;
    const Parser* parser = reader->parser;
    const uint32_t count = parser->tokens.count;
    const bool callee = token + 1 < count && parser->tree.roles[token + 1] == PARSE_ROLE_OPEN_CALL;
    const bool ordered = !reader->lane && reader->deferred == NULL && (!callee || parser->language.standard >= 2023) && !output->resource;
    if (ordered && output->declarations[token] == BUSTER_CHECK_NONE && !check_constant_name_reported(reader, token))
    {
        const uint32_t event = check_typo_walk_value(reader, token);
        const uint32_t declaration = event != BUSTER_CHECK_NONE ? reader->bindings.declaration[event] : BUSTER_CHECK_NONE;
        const bool corrected = declaration < count;
        const uint32_t before = output->report_count;
        check_input_report(reader, token, corrected ? CHECK_INPUT_UNDECLARED_CORRECTED : CHECK_INPUT_UNDECLARED);
        const bool reported = output->report_count == before + 1 && !output->resource;
        if (reported && corrected)
        {
            output->reports[before].note_token = declaration;
            output->declarations[token] = declaration;
            reader->declared_types[token] = reader->declared_types[declaration];
            if (output->overload_heads != 0)
            {
                output->overload_heads[token] = output->overload_heads[declaration];
            }
            const uint32_t name = parser->tokens.names[declaration];
            output->resource |= c_bindings_use(&reader->bindings, C_BINDING_ORDINARY, name, token, check_input_use_point(reader, token)) == 0;
        }
        else if (reported)
        {
            check_typo_suggestion(reader, token, &output->reports[before].detail, &output->reports[before].subject);
            if (check_constant_recovered_member(input))
            {
                check_constant_member_error(input, before);
            }
        }
        reader->constant_named += reported ? 1u : 0u;
        reader->constant_missing += reported && !corrected ? 1u : 0u;
        input->missing += reported && !corrected ? 1u : 0u;
        if (reported && (corrected || input->names == CHECK_CONSTANT_NAMES_RECOVER))
        {
            check_input_recover_reports(reader, before);
        }
    }
}

static bool check_constant_prototype_close(CheckConstantInput* input, uint32_t token)
{
    CheckInputReader* reader = input->reader;
    const uint32_t mark = input->prototype_marks[token - input->first];
    const bool valid = mark == 0 || c_bindings_mark(&reader->bindings) == mark - 1 || c_bindings_restore(&reader->bindings, mark - 1, token);
    reader->output->resource |= !valid;
    reader->prototype_depth -= mark != 0;
    return valid;
}

static bool check_constant_bind(CheckConstantInput* input, bool type_name)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    bool valid = true;
    if (type_name)
    {
        check_constant_mark_type(input, input->first, input->end);
    }
    // The last type query's type name that this walk marked, [specifier_first, specifier_end), or none.
    uint32_t specifier_first = 0;
    uint32_t specifier_end = 0;
    for (uint32_t token = input->bind_cursor; valid && token < input->end; token += 1)
    {
        const uint32_t index = token - input->first;
        valid = check_constant_tag_finish(input, token);
        if (!valid && input->failed_token != 0)
        {
            *input->failed_token = token;
        }
        if (input->pending_tag != BUSTER_CHECK_NONE)
        {
            input->bind_cursor = token;
            break;
        }
        valid = valid && check_constant_prototype_close(input, token);
        if (!valid || input->attribute_syntax[index] || (input->statement_syntax[index] & 1) != 0)
        {
            continue;
        }
        const uint8_t role = parser->tree.roles[token];
        const uint8_t kind = parser->tokens.kinds[token];
        const uint32_t name = parser->tokens.names[token];
        if (role == PARSE_ROLE_OPEN_COMPOUND && !input->cached)
        {
            // A compound literal in a type query's expression (`typeof((T){...})`): its type name is a type, its `)`
            // and initializer are syntax, and its body's `}` (CLOSE_COMPOUND_BODY) is the value's leaf.
            const uint32_t close = parser->tree.parents[token];
            const uint32_t next = token + 1;
            const uint32_t body = close + 1;
            const uint32_t body_end = body < input->end ? parser->tree.parents[body] : input->end;
            valid = close > next && close < input->end && check_constant_type_start(parser, next) &&
                    body_end > body && body_end < input->end && parser->tree.roles[body] == PARSE_ROLE_OPEN_COMPOUND_BODY;
            if (valid)
            {
                input->syntax[token - input->first] = true;
                input->type_begin[close - input->first] = next;
                check_constant_mark_type(input, next, close);
                input->syntax[close - input->first] = true;
                // (A scalar literal's one constant item is evaluated, check_constant_compound_folds: its `{` alone is syntax.)
                const bool folds = check_constant_compound_folds(parser, token, body, body_end);
                for (uint32_t item = body; item < (folds ? body + 1 : body_end); item += 1)
                {
                    input->syntax[item - input->first] = true;
                }
            }
            if (!valid && input->failed_token != 0)
            {
                *input->failed_token = token;
            }
            continue;
        }
        if (input->cached && role == PARSE_ROLE_OPEN_COMPOUND)
        {
            // A compound literal, whose type and object the walk made at this `(`: its tokens are syntax up to its body's
            // `}`, the evaluation's leaf, as it is the expression walk's.
            const uint32_t close = parser->tree.parents[token];
            const uint32_t body_end = close > token && close + 1 < input->end ? parser->tree.parents[close + 1] : input->end;
            valid = body_end > close && body_end < input->end &&
                    (reader->initializer_declarations[body_end] == token || type_has_error(reader->types, reader->declared_types[token]));
            for (uint32_t item = token; valid && item < body_end; item += 1)
            {
                input->syntax[item - input->first] = true;
                input->statement_syntax[item - input->first] &= (uint8_t)~1u;
            }
            if (!valid && input->failed_token != 0)
            {
                *input->failed_token = token;
            }
            token = valid ? body_end - 1 : token;
            continue;
        }
        if (input->syntax[index] && check_input_attribute_starts(parser, token, input->end))
        {
            uint32_t after = token;
            valid = check_constant_attribute_prepare(input, token, &after, false);
            if (valid)
            {
                input->attribute_starts[index]->publish = false;
            }
        }
        const uint32_t completed = check_constant_completed_tag(input, token);
        if (completed != token)
        {
            token = completed - 1;
            continue;
        }
        if (role == PARSE_ROLE_OPEN_CAST || role == PARSE_ROLE_OPEN_SIZEOF)
        {
            const uint32_t close = parser->tree.parents[token];
            const uint32_t next = token + 1;
            valid = close > token && close < input->end;
            if (valid && next < close && check_constant_type_start(parser, next))
            {
                input->type_begin[close - input->first] = next;
                check_constant_mark_type(input, next, close);
            }
        }
        else if ((role == PARSE_ROLE_OPEN_FUNCTION || role == PARSE_ROLE_OPEN_CALL) && input->syntax[index] && kind == PARSE_KIND_L_PAREN)
        {
            check_constant_prototype_open(input, token);
        }
        else if (role == PARSE_ROLE_OPEN_SPECIFIER && token > input->first)
        {
            const uint32_t close = parser->tree.parents[token];
            const uint32_t next = token + 1;
            valid = close > next && close < input->end;
            if (valid)
            {
                input->syntax[close - input->first] = false;
                if (check_constant_type_start(parser, next))
                {
                    input->type_begin[close - input->first] = next;
                    // A query at the start of the one around it (`typeof(typeof(...))`, `typeof(typeof(...) *)`) has its
                    // tokens marked by that one's mark, which reached its `(` a token at a time and marked them as its own
                    // mark would, and the `typeof` between the two writes none: marking them again made a chain of n
                    // queries mark n^2/2 tokens (#2995).
                    const bool marked = token == specifier_first + 1 && close < specifier_end && parser->tokens.kinds[token - 1] == PARSE_KIND_TYPEOF;
                    if (!marked)
                    {
                        check_constant_mark_type(input, next, close);
                    }
                    specifier_first = next;
                    specifier_end = close;
                }
                else
                {
                    for (uint32_t item = next; item < close; item += 1)
                    {
                        input->syntax[item - input->first] = false;
                    }
                }
            }
        }
        else if (role == PARSE_ROLE_OPEN_KEYWORD && token > input->first)
        {
            const uint32_t keyword = parser->tokens.names[token - 1];
            const uint32_t close = parser->tree.parents[token];
            valid = close > token && close < input->end;
            if (valid && (keyword == C_NAME_BUILTIN_TYPES_COMPATIBLE_P || keyword == C_NAME_BUILTIN_OFFSETOF))
            {
                const uint32_t separator = check_constant_separator(input, token + 1, close);
                valid = separator < close;
                if (valid)
                {
                    check_constant_mark_type(input, token + 1, separator);
                    input->syntax[separator - input->first] = true;
                    check_constant_mark_type(input, separator + 1, close);
                }
            }
            else if (valid && (keyword == C_NAME_BUILTIN_OMP_REQUIRED_SIMD_ALIGN || keyword == C_NAME_IS_BITWISE_CLONEABLE || keyword == C_NAME_IS_DESTRUCTIBLE ||
                               keyword == C_NAME_IS_NOTHROW_DESTRUCTIBLE || keyword == C_NAME_BUILTIN_PTRAUTH_TYPE_DISCRIMINATOR ||
                               (keyword == C_NAME_BUILTIN_VECTORELEMENTS && token + 1 < close && check_constant_type_start(parser, token + 1))))
            {
                // A query of a type (#148): __builtin_vectorelements' of an expression evaluates nothing of it.
                input->type_begin[close - input->first] = token + 1;
                check_constant_mark_type(input, token + 1, close);
            }
            else if (valid && keyword == C_NAME_GENERIC)
            {
                const uint32_t separator = check_constant_separator(input, token + 1, close);
                valid = separator < close;
                uint32_t association = separator + 1;
                while (valid && association < close)
                {
                    const uint32_t colon = check_constant_punctuation(parser, association, close, PARSE_KIND_COLON);
                    const uint32_t after = colon < close ? check_constant_separator(input, colon + 1, close) : close;
                    valid = colon < close && colon + 1 < after;
                    if (valid)
                    {
                        check_constant_mark_type(input, association, colon);
                        input->syntax[colon - input->first] = true;
                        association = after + 1;
                    }
                }
            }
            else if (valid && (keyword == C_NAME_BUILTIN_CONVERTVECTOR || keyword == C_NAME_BUILTIN_BIT_CAST || keyword == C_NAME_BUILTIN_VA_ARG))
            {
                valid = check_constant_type_builtin_prepare(input, token, keyword == C_NAME_BUILTIN_BIT_CAST ? CBUILTIN_BIT_CAST :
                                                                         keyword == C_NAME_BUILTIN_VA_ARG ? CBUILTIN_VA_ARG : CBUILTIN_CONVERTVECTOR);
            }
            else if (valid && keyword == C_NAME_BUILTIN_AVAILABLE)
            {
                // __builtin_available (#148): its specs are syntax, which names nothing; the call takes no operand.
                input->syntax[token - 1 - input->first] = true;
                for (uint32_t item = token + 1; item < close; item += 1)
                {
                    input->syntax[item - input->first] = true;
                }
                check_input_rare_claim(reader, &reader->builtins[close]);
                reader->builtins[close] = CBUILTIN_AVAILABLE;
                check_input_availability_warning(reader, token - 1, close);
            }
        }
        if (valid && input->syntax[index] && (kind == PARSE_KIND_STRUCT || kind == PARSE_KIND_ENUM))
        {
            valid = check_constant_tag_prepare(input, token);
        }
        else if (valid && kind == PARSE_KIND_IDENTIFIER && role != PARSE_ROLE_MEMBER && role != PARSE_ROLE_TAG && role != PARSE_ROLE_LEAF_RIGHT &&
                 (!input->syntax[index] || role == PARSE_ROLE_SPECIFIER))
        {
            const uint32_t ordered = check_input_ordered_attribute_binding(reader, token);
            const bool scoped = ordered != BUSTER_CHECK_NONE || (input->scoped_names && reader->declared_types[token] != 0);
            const uint32_t handle = ordered != BUSTER_CHECK_NONE ? ordered : input->cached || scoped ? 0 : check_input_library_binding(reader, name, token);
            const uint16_t builtin = !input->syntax[index] ? check_constant_integer_builtin(input, token, handle) : CBUILTIN_NONE;
            const bool invoke = !input->syntax[index] && builtin == CBUILTIN_NONE && check_constant_invoke(input, token, handle);
            const TypeId intrinsic = !input->syntax[index] && builtin == CBUILTIN_NONE && !invoke ? check_constant_intrinsic_type(input, token, handle) : 0;
            if (builtin != CBUILTIN_NONE || invoke)
            {
                check_constant_callee_syntax(input, token);
            }
            else if (input->cached || scoped || intrinsic != 0)
            {
                valid = intrinsic != 0 || reader->declared_types[token] != 0 || role == PARSE_ROLE_OPERAND;
            }
            else if (handle != 0)
            {
                const uint32_t declaration = reader->bindings.declaration[handle - 1];
                const bool is_typedef = reader->bindings.kind[handle - 1] == C_BINDING_TYPEDEF;
                valid = is_typedef == (role == PARSE_ROLE_SPECIFIER) && !check_input_use_shadowed(reader, token, handle);
                if (valid)
                {
                    reader->output->declarations[token] = declaration;
                    reader->declared_types[token] = reader->declared_types[declaration];
                    if (reader->output->overload_heads != 0)
                    {
                        reader->output->overload_heads[token] = reader->output->overload_heads[declaration];
                    }
                    if (reader->output->symbol_pragmas != NULL)
                    {
                        check_input_symbol_overload_use(reader, token, declaration);
                    }
                    if (c_bindings_use(&reader->bindings, C_BINDING_ORDINARY, name, token, check_input_use_point(reader, token)) == 0)
                    {
                        reader->output->resource = true;
                        valid = false;
                    }
                }
            }
            else if (role == PARSE_ROLE_SPECIFIER)
            {
                reader->declared_types[token] = check_input_predefined_type(reader, name);
                valid = reader->declared_types[token] != 0;
            }
            else
            {
                // Preserve missing operands for the semantic pass. A later undeclared name must not hide
                // an earlier invalid sizeof/type query in the same bound merely because binding runs first.
                // A declarator's constant reports it here, where clang's parser reads it (#1447).
                valid = role == PARSE_ROLE_OPERAND;
                if (valid && input->names != CHECK_CONSTANT_NAMES_NONE)
                {
                    check_constant_name(input, token);
                }
            }
        }
        if (!valid && input->failed_token != 0)
        {
            *input->failed_token = token;
        }
    }
    if (valid && input->pending_tag == BUSTER_CHECK_NONE)
    {
        input->bind_cursor = input->end;
        valid = check_constant_tag_finish(input, input->end);
    }
    return valid;
}

static TypeId check_constant_control_type(CheckInputReader* reader, const CheckValue* value)
{
    TypeId type = type_conversion_operand(reader->types, value->type);
    const uint8_t kind = type_kind(reader->types, type);
    if (type_kind_is_array(kind))
    {
        // The array's qualifiers are its element's (C23 6.7.4.1), which the lvalue conversion above dropped with the
        // array's: a `const char[2]` decays to `const char *` (#4743).
        const TypeId element = type_element(reader->types, type) | type_qualifiers(value->type);
        type = check_input_type_result(reader, type_pointer(reader->types, element));
    }
    else if (kind == BUSTER_TYPE_KIND_FUNCTION)
    {
        type = check_input_type_result(reader, type_pointer(reader->types, type));
    }
    return type;
}

// The arm a selection's evaluation takes, from `first` to `end` (past its last), by its `)` (`close`), where an
// assumption's check asks for it (#147, CheckInputReader.selection_arms).
static void check_constant_record_arm(CheckInputReader* reader, uint32_t close, uint32_t first, uint32_t end)
{
    if (reader->selection_arms != NULL && close >= reader->selection_arm_base && close < reader->selection_arm_end)
    {
        reader->selection_arms[2 * (close - reader->selection_arm_base)] = first;
        reader->selection_arms[2 * (close - reader->selection_arm_base) + 1] = end;
    }
}

static bool check_constant_selection(CheckConstantInput* input, uint32_t keyword, uint32_t first, uint32_t separator, uint32_t token, CheckValue* value, CheckValue* proof)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    CheckValue control = { 0 };
    bool valid = check_constant_range_value(input, first, separator, &control) && check_constant_resolve(input, &control, 0, &control);
    if (valid && keyword == C_NAME_BUILTIN_CHOOSE_EXPR)
    {
        const uint32_t next = check_constant_separator(input, separator + 1, token);
        bool condition = false;
        valid = next < token && check_input_integer_ice(reader, &control) && check_action_truth(reader->types, &control, &condition);
        if (valid)
        {
            check_constant_record_arm(reader, token, condition ? separator + 1 : next + 1, condition ? next : token);
            valid = check_constant_range_value(input, condition ? separator + 1 : next + 1, condition ? next : token, value);
            if (valid)
            {
                const uint32_t root = check_constant_range_root(input, condition ? separator + 1 : next + 1, condition ? next : token);
                input->abi_origins[token - input->first] = input->abi_origins[root - input->first];
                check_input_noderef_set(reader->output, token, check_input_noderef_at(reader->output, root));
                if ((check_input_selection_at(reader, token) & CHECK_INPUT_SOURCE_SELECTION) != 0)
                {
                    check_input_selection_set(reader, token, root | CHECK_INPUT_SOURCE_SELECTION);
                }
            }
            if (valid && input->proof_values != 0)
            {
                const uint32_t root = check_constant_range_root(input, condition ? separator + 1 : next + 1, condition ? next : token);
                *proof = input->proof_values[root - input->first];
            }
            check_input_constant_fold_warning(reader, first, separator, &control, true, first, false);
            check_input_warning_suppress(reader, condition ? next + 1 : separator + 1, condition ? token : next, CHECK_WARNING_INTEGER_OVERFLOW);
        }
    }
    else if (valid)
    {
        const uint64_t mark = reader->scratch->length;
        const TypeId control_type = check_constant_control_type(reader, &control);
        CheckGenericSet seen;
        valid = control_type != 0 && check_generic_initialize(reader, &seen, check_generic_associations(parser, separator + 1, token), control_type, token + 1);
        uint32_t chosen_first = BUSTER_CHECK_NONE;
        uint32_t chosen_end = 0;
        uint32_t default_first = BUSTER_CHECK_NONE;
        uint32_t default_end = 0;
        uint32_t association = separator + 1;
        // A second default or a type compatible with an earlier association's stopped the walk (#2914).
        bool duplicate = false;
        uint32_t ordinal = 0;
        while (valid && association < token)
        {
            const uint32_t colon = check_constant_punctuation(parser, association, token, PARSE_KIND_COLON);
            const uint32_t after = colon < token ? check_constant_separator(input, colon + 1, token) : token;
            valid = colon < token && colon + 1 < after;
            if (valid && parser->tokens.kinds[association] == PARSE_KIND_DEFAULT)
            {
                duplicate = association + 1 == colon && default_first != BUSTER_CHECK_NONE;
                valid = association + 1 == colon && default_first == BUSTER_CHECK_NONE;
                default_first = colon + 1;
                default_end = after;
            }
            else if (valid)
            {
                const TypeId type = check_constant_type(input, association, colon);
                const uint8_t kind = type_kind(reader->types, type_strip_aligned(reader->types, type));
                // An incomplete type, void's too, as the expression's reader takes it (check_input_selection_type).
                valid = type != 0 && kind != BUSTER_TYPE_KIND_FUNCTION && (type_inherited_flags(reader->types, type) & BUSTER_TYPE_FLAG_VARIABLY_MODIFIED) == 0;
                if (valid)
                {
                    check_generic_unreachable(reader, association, colon, type, token, ordinal);
                }
                ordinal += 1;
                bool matches = false;
                const bool listed = valid && check_generic_association(reader, &seen, type, &matches);
                duplicate = valid && !listed && !reader->output->resource;
                valid = listed;
                if (valid)
                {
                    if (matches)
                    {
                        valid &= chosen_first == BUSTER_CHECK_NONE;
                        chosen_first = colon + 1;
                        chosen_end = after;
                    }
                }
            }
            association = after + 1;
        }
        if (duplicate)
        {
            check_input_generic_duplicates(reader, input, separator, token);
        }
        if (chosen_first == BUSTER_CHECK_NONE)
        {
            chosen_first = default_first;
            chosen_end = default_end;
        }
        valid &= chosen_first != BUSTER_CHECK_NONE;
        if (valid)
        {
            check_constant_record_arm(reader, token, chosen_first, chosen_end);
            valid = check_constant_range_value(input, chosen_first, chosen_end, value);
            if (valid)
            {
                const uint32_t root = check_constant_range_root(input, chosen_first, chosen_end);
                input->abi_origins[token - input->first] = input->abi_origins[root - input->first];
                check_input_noderef_set(reader->output, token, check_input_noderef_at(reader->output, root));
                if ((check_input_selection_at(reader, token) & CHECK_INPUT_SOURCE_SELECTION) != 0)
                {
                    check_input_selection_set(reader, token, root | CHECK_INPUT_SOURCE_SELECTION);
                }
            }
            if (valid && input->proof_values != 0)
            {
                const uint32_t root = check_constant_range_root(input, chosen_first, chosen_end);
                *proof = input->proof_values[root - input->first];
            }
            check_input_warning_suppress(reader, first, separator, check_constant_unevaluated_warnings());
            association = separator + 1;
            while (association < token)
            {
                const uint32_t colon = check_constant_punctuation(parser, association, token, PARSE_KIND_COLON);
                const uint32_t after = check_constant_separator(input, colon + 1, token);
                if (colon + 1 != chosen_first)
                {
                    check_input_warning_suppress(reader, colon + 1, after, CHECK_WARNING_INTEGER_OVERFLOW);
                }
                association = after + 1;
            }
        }
        arena_pop_to(reader->scratch, mark);
    }
    return valid;
}

// A GNU __builtin_offsetof's index that isn't an integer constant (#3880), from `[` at `open` to its `]` at `close`, of an
// array of `type`, which the evaluation that check_input_builtin_constant_prepare runs records (`record`) for the walk to
// compute (check_input_offsetof_runtime): an entry of the element's pointer type, made here where the reader makes
// types, with the index's root token, the one of its tokens whose parent is past them (its expression's node), and the
// `]`. False where the index has no single root or there is no room.
static bool check_constant_offsetof_index(CheckInputReader* reader, CheckInputOffsetofRecord* record, TypeId type, uint32_t open, uint32_t close)
{
    const Parser* parser = reader->parser;
    uint32_t root = BUSTER_CHECK_NONE;
    uint32_t roots = 0;
    for (uint32_t t = open + 1; t < close; t += 1)
    {
        const uint32_t parent = parser->tree.parents[t];
        if (parent <= open || parent >= close)
        {
            root = t;
            roots += 1;
        }
    }
    // An index an evaluation reads again is recorded once.
    bool recorded = false;
    for (uint32_t k = 0; k < record->count; k += 1)
    {
        recorded |= reader->cached_constants[record->first + k].offset == (int64_t)close;
    }
    const uint32_t slot = record->first + record->count;
    record->full |= !recorded && slot >= reader->cached_constant_capacity;
    const TypeId pointer = roots == 1 && !recorded && !record->full ? check_input_type_result(reader, type_pointer(reader->types, type_element(reader->types, type))) : 0;
    if (pointer != 0)
    {
        reader->cached_constants[slot] = (CheckValue){
            .type = pointer,
            .category = CHECK_RVALUE,
            .flags = BUSTER_CHECK_RUNTIME_OFFSETOF,
            .integer = open,
            .object = root,
            .offset = (int64_t)close,
        };
        record->count += 1;
    }
    return recorded || pointer != 0;
}

static bool check_constant_builtin_type(CheckConstantInput* input, uint32_t token, uint32_t name, uint32_t first, uint32_t separator, CheckValue* value)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    bool valid = separator < token && (name == C_NAME_BUILTIN_TYPES_COMPATIBLE_P || name == C_NAME_BUILTIN_OFFSETOF);
    TypeId type = valid ? check_constant_type(input, first, separator) : 0;
    valid &= type != 0;
    uint64_t number = 0;
    bool invalid_layout = false;
    if (valid && name == C_NAME_BUILTIN_TYPES_COMPATIBLE_P)
    {
        const TypeId other = check_constant_type(input, separator + 1, token);
        // clang's getUnqualifiedType: its extended qualifiers too, an array's element's (#1447).
        const uint32_t extended = BUSTER_TYPE_SPACE_MASK | BUSTER_TYPE_GC_MASK;
        const TypeId left = other != 0 && type_object_qualifiers(reader->types, type) != 0 ? type_unextend(reader->types, type_unqualified(type), extended) :
                            type_unqualified(type);
        const TypeId right = other != 0 && type_object_qualifiers(reader->types, other) != 0 ? type_unextend(reader->types, type_unqualified(other), extended) :
                             type_unqualified(other);
        valid = other != 0 && left != 0 && right != 0;
        if (valid)
        {
            const TypeAnswer answer = type_compatible_at(reader->types, left, right, reader->transparent_unions, reader->types->tags.count, token + 1);
            reader->output->resource |= answer == TYPE_ANSWER_FULL;
            valid = answer != TYPE_ANSWER_FULL;
            number = answer == TYPE_ANSWER_YES;
        }
    }
    else if (valid)
    {
        uint32_t i = separator + 1;
        bool member_required = true;
        while (valid && i < token)
        {
            const uint8_t kind = parser->tokens.kinds[i];
            if (member_required && kind == PARSE_KIND_IDENTIFIER)
            {
                const TypeId record = type_strip_aligned(reader->types, type);
                const uint8_t record_kind = type_kind(reader->types, record);
                invalid_layout |= (record_kind == BUSTER_TYPE_KIND_STRUCT || record_kind == BUSTER_TYPE_KIND_UNION) &&
                                  (reader->types->types.flags[type_index(record)] & BUSTER_TYPE_RECORD_INVALID) != 0;
                CheckAction action =
                {
                    .op = CHECK_OP_MEMBER,
                    .operands = { { .type = type, .category = CHECK_LVALUE, .constant_kind = CHECK_CONSTANT_ADDRESS, .object = 1 } },
                    .member = parser->tokens.names[i],
                    .node = i,
                    .context = check_input_context(reader, token + 1, i, false),
                };
                CheckActionResult checked;
                check_action_scalar(reader->types, &action, &checked);
                check_input_warning_add_value(reader, action.node, checked.warnings, action.context.source_position, &checked.value);
                reader->output->resource |= checked.diagnostic == CHECK_DIAG_RESOURCE;
                valid = checked.diagnostic == CHECK_DIAG_NONE && (checked.value.flags & BUSTER_CHECK_BIT_FIELD) == 0 && checked.value.offset >= 0;
                valid &= (uint64_t)checked.value.offset <= UINT64_MAX - number;
                number += (uint64_t)checked.value.offset;
                type = checked.value.type;
                if (checked.diagnostic == CHECK_DIAG_RECOVERED_MEMBER)
                {
                    // The field is known, but neither it nor the record has a usable layout for offsetof.
                    uint64_t offset = 0;
                    uint32_t qualifiers = 0;
                    const uint32_t member = type_lookup_member(reader->types, record, action.member, &offset, &qualifiers);
                    valid = member != 0 && member != BUSTER_TYPE_MEMBER_UNKNOWN;
                    type = valid ? reader->types->members.type[member] : 0;
                }
                member_required = false;
                i += 1;
            }
            else if (!member_required && kind == PARSE_KIND_PERIOD)
            {
                member_required = true;
                i += 1;
            }
            else if (!member_required && kind == PARSE_KIND_L_SQUARE)
            {
                const uint32_t close = parser->tree.parents[i];
                CheckValue bound = { 0 };
                int64_t index = 0;
                // The index's own evaluation, a nested offsetof's among it, records nothing of this one's.
                CheckInputOffsetofRecord* record = reader->offsetof_record;
                reader->offsetof_record = NULL;
                const bool array = close > i && close < token && type_kind_is_array(type_kind(reader->types, type));
                const bool constant = array && check_constant_range_value(input, i + 1, close, &bound) && check_input_const_rvalue(reader, close, &bound) &&
                                      check_input_integer_constant(reader, &bound);
                reader->offsetof_record = record;
                // GNU's index that isn't a constant (#3880), where the prepare asks: recorded for the walk, 0 here.
                const bool runtime = array && !constant && record != NULL && name == C_NAME_BUILTIN_OFFSETOF &&
                                     check_constant_offsetof_index(reader, record, type, i, close);
                valid = runtime || (constant && check_action_i64(reader->types, &bound, &index) && index >= 0);
                if (valid)
                {
                    type = type_element(reader->types, type);
                    const uint64_t size = type_storage_stride(reader->types, type);
                    valid = runtime || size == 0 || (uint64_t)index <= (UINT64_MAX - number) / size;
                    number += runtime ? 0 : (uint64_t)index * size;
                }
                i = close + 1;
            }
            else
            {
                valid = false;
            }
        }
        valid &= !member_required;
    }
    if (valid)
    {
        *value = (CheckValue)
        {
            .type = name == C_NAME_BUILTIN_TYPES_COMPATIBLE_P ? BUSTER_TYPE_INT : BUSTER_TYPE_ULONG,
            .category = CHECK_RVALUE,
            .flags = invalid_layout ? BUSTER_CHECK_INVALID_RECORD_LAYOUT : BUSTER_CHECK_ICE,
            .constant_kind = invalid_layout ? CHECK_CONSTANT_NONE : CHECK_CONSTANT_INTEGER,
            .integer = invalid_layout ? 0 : number,
        };
    }
    return valid;
}

// A builtin of a constant the walk works out (#148, check_input_source_builtin), at its `)`: __builtin_LINE's and
// __builtin_COLUMN's place (an unsigned int, check_input_source_place); __builtin_FILE's, __builtin_FILE_NAME's and
// __builtin_FUNCTION's string's address (a char *, the string the walk made: check_input_source_string); and an unsigned
// long, __builtin_vectorelements' count of the elements of its vector type, or of its unevaluated operand's, and
// __builtin_omp_required_simd_align's alignment in bytes for its type, the unit's target's (16, 32 with AVX, 64 with
// AVX-512F, as clang's getOpenMPDefaultSimdAlign gives it whatever the type); an int, the type traits'; and none of
// __builtin_ptrauth_type_discriminator, which clang refuses on x86 (check_input_source_builtin).
static bool check_constant_source_builtin(CheckConstantInput* input, uint32_t token, uint32_t count, const CheckValue* operands, CheckValue* value)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const uint32_t keyword = reader->first_child[token];
    const uint32_t name = parser->tokens.names[keyword];
    const uint32_t type_first = input->type_begin[token - input->first];
    // An expression's type, a comma expression's (__builtin_vectorelements(a, b), #1126's review) its last operand's.
    const TypeId queried = type_first != BUSTER_CHECK_NONE ? check_constant_type(input, type_first, token) : count != 0 ? operands[count - 1].type : 0;
    bool valid = false;
    bool address = false;
    uint64_t number = 0;
    TypeId type = BUSTER_TYPE_ULONG;
    if (name == C_NAME_BUILTIN_LINE || name == C_NAME_BUILTIN_COLUMN)
    {
        uint32_t line = 0;
        uint32_t column = 0;
        const char* file = 0;
        uint32_t length = 0;
        valid = count == 0 && check_input_source_place(reader, keyword, &line, &column, &file, &length);
        number = name == C_NAME_BUILTIN_LINE ? line : column;
        type = BUSTER_TYPE_UINT;
    }
    else if (name == C_NAME_BUILTIN_FILE || name == C_NAME_BUILTIN_FILE_NAME || name == C_NAME_BUILTIN_FUNCTION)
    {
        const uint32_t string = check_sparse_get(reader->string_ids, keyword);
        type = string != BUSTER_CHECK_NONE ? check_input_type_result(reader, type_pointer(reader->types, BUSTER_TYPE_CHAR)) : 0;
        valid = count == 0 && type != 0;
        address = true;
        number = valid ? reader->output->strings[string].object : 0;
    }
    else if (name == C_NAME_BUILTIN_OMP_REQUIRED_SIMD_ALIGN)
    {
        // Its operand as clang's CheckUnaryExprOrTypeTraitOperand takes it (#1126's review): an array's base element type,
        // as alignof's, which must be a complete object type, not void, an incomplete record or a function's.
        TypeId element = queried != 0 ? type_strip_aligned(reader->types, queried) : 0;
        while (element != 0 && type_kind_is_array(type_kind(reader->types, element)))
        {
            element = type_strip_aligned(reader->types, type_element(reader->types, element));
        }
        const uint8_t kind = element != 0 ? type_kind(reader->types, element) : BUSTER_TYPE_KIND_VOID;
        const uint64_t features = reader->pp->options.target.features;
        valid = kind != BUSTER_TYPE_KIND_VOID && kind != BUSTER_TYPE_KIND_FUNCTION && type_is_complete(reader->types, element);
        number = (features & BUSTER_X86_FEATURE(AVX512F)) != 0 ? 64 : (features & BUSTER_X86_FEATURE(AVX)) != 0 ? 32 : 16;
    }
    else if (name == C_NAME_BUILTIN_VECTORELEMENTS)
    {
        const TypeId base = queried != 0 ? type_unqualified(type_strip_aligned(reader->types, queried)) : 0;
        const uint8_t kind = base != 0 ? type_kind(reader->types, base) : BUSTER_TYPE_KIND_VOID;
        valid = kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR;
        number = valid ? reader->types->types.extent[type_index(base)] : 0;
    }
    else if (name == C_NAME_IS_BITWISE_CLONEABLE || name == C_NAME_IS_DESTRUCTIBLE || name == C_NAME_IS_NOTHROW_DESTRUCTIBLE)
    {
        // clang's type traits of C, an int (Sema's getLogicalOperationType), as its EvaluateUnaryTypeTrait gives them in
        // C, where no type has a destructor: __is_destructible and __is_nothrow_destructible are 1 but for a type that
        // isn't complete (void, an array of no bound) or a function's; __is_bitwise_cloneable
        // (QualType::isBitwiseCloneableType) is its base element type's, 1 but for one that isn't complete, a function's
        // among the 1s. Each first requires its operand complete as CheckUnaryTypeTraitTypeCompleteness does: the
        // destructible ones its base element type, cv void or complete, and __is_bitwise_cloneable the type, cv void, an
        // array of no bound or complete; an incomplete record or enumeration is an error.
        const TypeTable* types = reader->types;
        const bool destructible = name != C_NAME_IS_BITWISE_CLONEABLE;
        TypeId base = queried != 0 ? type_strip_aligned(types, queried) : 0;
        while (base != 0 && type_kind_is_array(type_kind(types, base)))
        {
            base = type_strip_aligned(types, type_element(types, base));
        }
        const TypeId operand = queried != 0 ? type_strip_aligned(types, queried) : 0;
        const uint8_t operand_kind = operand != 0 ? type_kind(types, operand) : BUSTER_TYPE_KIND_VOID;
        const uint8_t base_kind = base != 0 ? type_kind(types, base) : BUSTER_TYPE_KIND_VOID;
        const bool operand_complete = operand_kind == BUSTER_TYPE_KIND_FUNCTION || type_is_complete(types, operand);
        const bool base_complete = base_kind == BUSTER_TYPE_KIND_FUNCTION || type_is_complete(types, base);
        // The operand clang requires complete, and whether it may be void or an array of no bound instead.
        const TypeId required = destructible ? base : operand;
        const uint8_t required_kind = destructible ? base_kind : operand_kind;
        valid = queried != 0 && (required_kind == BUSTER_TYPE_KIND_VOID || (!destructible && required_kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY) ||
                                 required_kind == BUSTER_TYPE_KIND_FUNCTION || type_is_complete(types, required));
        number = destructible ? operand_kind != BUSTER_TYPE_KIND_FUNCTION && operand_kind != BUSTER_TYPE_KIND_VOID && operand_complete : base_complete;
        type = BUSTER_TYPE_INT;
    }
    if (valid)
    {
        *value = (CheckValue)
        {
            .type = type,
            .category = CHECK_RVALUE,
            .flags = address ? BUSTER_CHECK_STATIC_OBJECT | (number != 0 ? BUSTER_CHECK_NONNULL_ADDRESS : 0) : BUSTER_CHECK_ICE,
            .constant_kind = address ? CHECK_CONSTANT_ADDRESS : CHECK_CONSTANT_INTEGER,
            .integer = address ? 0 : number,
            .object = address ? (uint32_t)number : 0,
        };
    }
    return valid;
}

static bool check_constant_builtin(CheckConstantInput* input, uint32_t token, CheckValue* value, CheckValue* proof)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const uint32_t keyword = reader->first_child[token];
    bool valid = keyword >= input->first && keyword + 1 < token;
    const uint32_t name = valid ? parser->tokens.names[keyword] : 0;
    const uint32_t first = keyword + 2;
    const uint32_t separator = valid ? check_constant_separator(input, first, token) : token;
    const bool selection = name == C_NAME_GENERIC || name == C_NAME_BUILTIN_CHOOSE_EXPR;
    valid &= separator < token;
    if (valid && selection)
    {
        valid = check_constant_selection(input, name, first, separator, token, value, proof);
    }
    else if (valid)
    {
        valid = check_constant_builtin_type(input, token, name, first, separator, value);
    }
    return valid;
}

// The type an alignof of an expression queries: a name's declaration's alignment (clang's getDeclAlign, #4134), its
// aligned attributes', its earlier declarations' among them (#4162), alone, which may be less than its type's, as the
// type aligned so; a function's type takes no alignment, so a function's is a char's aligned so, the same answer.
static TypeId check_constant_object_alignment(CheckInputReader* reader, uint32_t query, TypeId type)
{
    const Parser* parser = reader->parser;
    uint32_t first = query + 1;
    uint32_t end = first + 1;
    if (first < parser->tokens.count && parser->tokens.kinds[first] == PARSE_KIND_L_PAREN)
    {
        end = parser->tree.parents[first] + 1;
    }
    while (first < end && end <= parser->tokens.count && parser->tokens.kinds[first] == PARSE_KIND_L_PAREN &&
           parser->tree.parents[first] == end - 1)
    {
        first += 1;
        end -= 1;
    }
    if (first + 1 == end && end <= parser->tokens.count && parser->tokens.kinds[first] == PARSE_KIND_IDENTIFIER)
    {
        const uint32_t declaration = reader->output->declarations[first];
        const CheckInputAttributes* attributes = declaration < parser->tokens.count ? check_input_attributes_at(reader->output, declaration) : 0;
        const uint8_t alignment = check_input_declared_alignment(attributes);
        const bool function = type_kind(reader->types, type_strip_aligned(reader->types, type)) == BUSTER_TYPE_KIND_FUNCTION;
        if (alignment != 0 && type != 0)
        {
            type = check_input_type_result(reader, type_aligned(reader->types, function ? BUSTER_TYPE_CHAR : type, alignment - 1u));
        }
    }
    return type;
}

// An alignof of a member access asks check_action_query for its field's alignment (#4134), as the graph's does
// (check_graph_alignof_member): by the access's base, as operand 1, whose type its operator's evaluation kept
// (CheckConstantInput.queries), and member. `value` is the token that produced the operand's value, which it follows
// through what clang's IgnoreParens looks past: parentheses, the alignof's own among them, and __extension__, each of
// which gives its one operand's value at its own token.
static void check_constant_alignof_member(CheckConstantInput* input, uint32_t value, CheckAction* action)
{
    const CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    uint32_t at = value;
    bool through = true;
    for (uint32_t steps = 0; through && steps < input->end - input->first; steps += 1)
    {
        const uint8_t role = at >= input->first && at < input->end ? parser->tree.roles[at] : PARSE_ROLE_NONE;
        through = role == PARSE_ROLE_CLOSE_GROUP || role == PARSE_ROLE_CLOSE_SIZEOF || (role == PARSE_ROLE_PREFIX && parser->tokens.kinds[at] == PARSE_KIND_EXTENSION);
        uint32_t child = through ? reader->first_child[at] : BUSTER_CHECK_NONE;
        while (child != BUSTER_CHECK_NONE && (child < input->first || child >= input->end || input->first_value[child - input->first] == BUSTER_CHECK_NONE))
        {
            child = reader->next_child[child];
        }
        at = through ? (child != BUSTER_CHECK_NONE ? input->first_value[child - input->first] : BUSTER_CHECK_NONE) : at;
    }
    const bool inside = at >= input->first && at + 1 < input->end;
    if (inside && parser->tree.roles[at] == PARSE_ROLE_MEMBER_OPERATOR && parser->tree.roles[at + 1] == PARSE_ROLE_MEMBER)
    {
        action->operands[1] = (CheckValue){ .type = input->queries[at - input->first] };
        action->member = parser->tokens.names[at + 1];
    }
}

// Type-only declaration queries retain a runtime sizeof result. The source graph subsequently constructs the
// actual captured-extent dependencies; this pass must neither invent a constant size nor evaluate a bound twice.
static void check_constant_runtime_query(const CheckConstantInput* input, CheckAction* action)
{
    const TypeId type = action->type != 0 ? action->type : action->operands[0].type;
    if (action->op == CHECK_OP_SIZEOF && check_action_runtime_size(input->reader->types, type))
    {
        const CheckValue operand = action->operands[0];
        const bool expression = action->type == 0;
        action->op = CHECK_OP_SIZEOF_VLA;
        action->type = type;
        action->operands[0] = (CheckValue)
        {
            .type = BUSTER_TYPE_ULONG,
            .category = CHECK_RVALUE,
            .flags = expression ? operand.flags & BUSTER_CHECK_SIDE_EFFECT : 0,
            .fault = expression ? operand.fault : CHECK_FAULT_NONE,
        };
    }
}

#include "c_check_builtin_constant.c"

static uint32_t check_constant_overload_head(const CheckConstantInput* input, uint32_t token)
{
    const CheckInputReader* reader = input->reader;
    uint32_t head = 0;
    for (uint32_t steps = 0; head == 0 && reader->output->overload_heads != 0 && token >= input->first && token < input->end &&
         steps < input->end - input->first; steps += 1)
    {
        head = reader->output->overload_heads[token];
        const uint8_t role = reader->parser->tree.roles[token];
        const uint8_t kind = reader->parser->tokens.kinds[token];
        if (head != 0 || (role != PARSE_ROLE_CLOSE_GROUP && !(role == PARSE_ROLE_PREFIX && (kind == PARSE_KIND_EXTENSION || kind == PARSE_KIND_AMP))))
        {
            break;
        }
        const uint32_t child = input->first_value[token - input->first];
        token = child != BUSTER_CHECK_NONE && input->next_value[child - input->first] == BUSTER_CHECK_NONE ? child : BUSTER_CHECK_NONE;
    }
    return head;
}

static CheckConstantRange check_constant_action_source(const CheckConstantInput* input, uint32_t first, const CheckConstantRange* ranges, uint32_t slot)
{
    CheckConstantRange result = { .first = BUSTER_CHECK_NONE, .end = BUSTER_CHECK_NONE };
    if (ranges != NULL)
    {
        result = ranges[slot];
    }
    else if (!input->raw)
    {
        for (uint32_t i = 0; i < slot && first >= input->first && first < input->end; i += 1)
        {
            first = input->next_value[first - input->first];
        }
        if (first >= input->first && first < input->end)
        {
            result = (CheckConstantRange){ .first = first, .end = input->reader->ends[first] + 1,
                                           .overload_token = check_constant_overload_token(input, first) };
            while (input->reader->first_child[result.first] < result.first)
            {
                result.first = input->reader->first_child[result.first];
            }
        }
    }
    return result;
}

// Apply direct-call conditions where a type query owns the expression. Grouping keeps the declaration lookup
// at its identifier and the diagnostic at the callee expression's first token.
static void check_constant_query_call(CheckConstantInput* input, const CheckAction* action, uint32_t callee, const CheckConstantRange* ranges)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    CheckConstantRange range = check_constant_action_source(input, callee, ranges, 0);
    const uint32_t location = range.first;
    while (range.first >= input->first && range.first < range.end && range.end <= input->end && parser->tokens.kinds[range.first] == PARSE_KIND_L_PAREN &&
           parser->tree.parents[range.first] == range.end - 1)
    {
        range.first += 1;
        range.end -= 1;
    }
    if (range.first >= input->first && range.first < input->end && range.end == range.first + 1 &&
        parser->tokens.kinds[range.first] == PARSE_KIND_IDENTIFIER)
    {
        const uint32_t close = parser->tokens.kinds[action->node] == PARSE_KIND_L_PAREN ? parser->tree.parents[action->node] : action->node;
        check_input_condition_query(reader, action, range.first, location, close);
    }
}

// A real/imaginary component remains a designator for address and type queries. Its consuming action may read the
// whole complex receipt and select the component without changing that stored designator. The parsed reader has
// the checked base value; raw attribute slices can recover a direct complex object's base from its receipt.
static bool check_constant_component_operand(CheckConstantInput* input, const CheckAction* action, uint32_t first,
                                              const CheckConstantRange* ranges, uint32_t slot, CheckValue* value)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const CheckValue* operand = action->operands + slot;
    bool result = false;
    if (operand->category == CHECK_LVALUE && operand->constant_kind == CHECK_CONSTANT_ADDRESS &&
        operand->fault == CHECK_FAULT_NONE && (operand->flags & (BUSTER_CHECK_SIDE_EFFECT | BUSTER_CHECK_VOLATILE_PART)) == 0 &&
        (type_qualifiers(operand->type) & BUSTER_TYPE_VOLATILE) == 0)
    {
        CheckConstantRange source = { .first = BUSTER_CHECK_NONE, .end = BUSTER_CHECK_NONE };
        if (!input->raw)
        {
            for (uint32_t i = 0; i < slot && first >= input->first && first < input->end; i += 1)
            {
                first = input->next_value[first - input->first];
            }
            source.first = check_constant_enum_leaf(input, first);
            source.end = source.first >= input->first && source.first < input->end ? reader->ends[source.first] + 1 : BUSTER_CHECK_NONE;
        }
        else
        {
            source = check_constant_action_source(input, first, ranges, slot);
            while (source.first < source.end && source.end <= input->end && parser->tokens.kinds[source.first] == PARSE_KIND_L_PAREN &&
                   parser->tree.parents[source.first] == source.end - 1)
            {
                source.first += 1;
                source.end -= 1;
            }
        }
        const bool component = source.first >= input->first && source.first < source.end && source.end <= input->end &&
                               parser->tokens.kinds[source.first] == PARSE_KIND_REAL_IMAG;
        CheckValue base = { 0 };
        if (component && !input->raw)
        {
            for (uint32_t child = reader->first_child[source.first]; child != BUSTER_CHECK_NONE && base.type == 0; child = reader->next_child[child])
            {
                const uint32_t root = child >= input->first && child < input->end ? input->first_value[child - input->first] : BUSTER_CHECK_NONE;
                if (root >= input->first && root < input->end)
                {
                    base = input->values[root - input->first];
                }
            }
        }
        else if (component)
        {
            const CheckConstObject* receipt = check_const_find(action->context.const_values, operand->object, action->context.source_position, NULL);
            if (receipt != NULL && check_action_kind(reader->types, receipt->type) == BUSTER_TYPE_KIND_COMPLEX)
            {
                base = *operand;
                base.type = receipt->type;
                base.offset = 0;
            }
        }
        if (base.type != 0 && check_action_kind(reader->types, base.type) == BUSTER_TYPE_KIND_COMPLEX)
        {
            const bool imaginary = parser->tokens.names[source.first] == C_NAME_GNU_IMAG || parser->tokens.names[source.first] == C_NAME_GNU_IMAG2;
            const TypeId element = type_element(reader->types, type_strip_aligned(reader->types, base.type));
            const uint64_t offset = (uint64_t)base.offset + (imaginary ? type_size(reader->types, element) : 0);
            const bool matches = base.object == operand->object && offset == (uint64_t)operand->offset &&
                                 type_unqualified(type_strip_aligned(reader->types, element)) == type_unqualified(type_strip_aligned(reader->types, operand->type));
            if (matches)
            {
                CheckAction read = *action;
                read.operands[0] = base;
                read.context.constant_evaluated = true;
                CheckActionResult converted = { 0 };
                const CheckValue loaded = check_action_operand(reader->types, &read, &converted, 0);
                reader->output->resource |= converted.diagnostic == CHECK_DIAG_RESOURCE;
                result = converted.diagnostic == CHECK_DIAG_NONE && loaded.constant_kind == CHECK_CONSTANT_COMPLEX && check_value_evaluated_constant(&loaded);
                if (result)
                {
                    *value = check_complex_component(reader->types, &loaded, imaginary);
                    check_action_inherit(value, operand);
                }
            }
        }
    }
    return result;
}

// Forming an array or a record's by-value field checks its element layout, including inside an unevaluated operand.
// The size or alignment of a scalar is observed only when the query runs.
static void check_constant_enum_layout_observe(CheckInputReader* reader, TypeId type, uint32_t position, bool query)
{
    const TypeTable* types = reader->types;
    const TypeId operand = type_strip_aligned(types, type);
    TypeId element = operand;
    if (type_kind_is_array(type_kind(types, operand)))
    {
        if (reader->enum_layout_elements == NULL)
        {
            reader->enum_layout_elements = BUSTER_ARENA_PUSH_ARRAY(reader->warning_query_arena, TypeId, types->types.capacity);
            if (reader->enum_layout_elements != NULL)
            {
                memset(reader->enum_layout_elements, 0, (uint64_t)types->types.capacity * sizeof(*reader->enum_layout_elements));
            }
            reader->output->resource |= reader->enum_layout_elements == NULL;
        }
        TypeId* elements = reader->enum_layout_elements;
        // Every array element is an older type. An uncached link is read once in each direction across all queries.
        while (elements != NULL && type_kind_is_array(type_kind(types, element)) && elements[type_index(element)] == 0)
        {
            element = type_strip_aligned(types, type_element(types, element));
        }
        if (elements != NULL && elements[type_index(element)] != 0)
        {
            element = elements[type_index(element)];
        }
        for (TypeId at = operand; elements != NULL && type_kind_is_array(type_kind(types, at)) && elements[type_index(at)] == 0;
             at = type_strip_aligned(types, type_element(types, at)))
        {
            elements[type_index(at)] = element;
        }
    }
    if (type_kind(types, element) == BUSTER_TYPE_KIND_ATOMIC)
    {
        element = type_strip_aligned(types, types->types.base[type_index(element)]);
    }
    if (type_kind(types, element) == BUSTER_TYPE_KIND_ENUM && (!query || !check_input_warning_unevaluated(reader, position)))
    {
        const uint32_t tag = types->types.index[type_index(element)];
        uint32_t* observed = reader->enum_layout_query + tag;
        *observed = position + 1 > *observed ? position + 1 : *observed;
    }
}

static void check_constant_action_checked(CheckConstantInput* input, const CheckAction* action, uint32_t callee,
                                   const CheckConstantRange* ranges, CheckActionResult* checked)
{
    CheckInputReader* reader = input->reader;
    CheckAction known;
    uint32_t source = callee;
    if (action->op == CHECK_OP_CALL && (reader->output->kr_parameter_count != 0 || reader->output->implicit_function_count != 0))
    {
        uint32_t use = callee;
        for (uint32_t steps = 0; use >= input->first && use < input->end && steps < input->end - input->first; steps += 1)
        {
            const uint8_t role = reader->parser->tree.roles[use];
            const uint8_t kind = reader->parser->tokens.kinds[use];
            if (role != PARSE_ROLE_CLOSE_GROUP && !(role == PARSE_ROLE_PREFIX && kind == PARSE_KIND_AMP))
            {
                break;
            }
            // A completed value's first_value points to itself. Follow its syntactic children instead: the
            // opening punctuation contributes no value, and a valid group/address has one operand value.
            uint32_t child = reader->first_child[use];
            while (child != BUSTER_CHECK_NONE && (child < input->first || child >= input->end || input->first_value[child - input->first] == BUSTER_CHECK_NONE))
            {
                child = reader->next_child[child];
            }
            const uint32_t value = child != BUSTER_CHECK_NONE ? input->first_value[child - input->first] : BUSTER_CHECK_NONE;
            use = value != use ? value : BUSTER_CHECK_NONE;
        }
        const uint32_t declaration = use < reader->parser->tokens.count ? reader->output->declarations[use] : BUSTER_CHECK_NONE;
        // The source identity also keeps grouped/addressed implicit declarations under their own warning policy.
        source = declaration < reader->parser->tokens.count ? use : source;
        if (declaration < reader->parser->tokens.count && (reader->output->function_flags[declaration] & CHECK_INPUT_FUNCTION_KR) != 0)
        {
            known = *action;
            known.type = reader->declared_types[declaration];
            action = &known;
        }
    }
    uint32_t head = action->op == CHECK_OP_CALL ? action->operands[0].overload_head : 0;
    head = action->op == CHECK_OP_CALL && head == 0 ? check_constant_overload_head(input, callee) : head;
    bool pending_arguments = false;
    for (uint32_t i = 0; action->op == CHECK_OP_CALL && i < action->argument_count; i += 1)
    {
        pending_arguments |= action->arguments[i].overload_head != 0;
    }
    const TypeId intrinsic = action->op == CHECK_OP_CALL ? check_input_intrinsic_type(reader, callee) : 0;
    if (intrinsic != 0)
    {
        const uint32_t close = reader->parser->tree.parents[callee];
        const CheckInputIntrinsicCall* source = reader->output->intrinsic_calls + reader->output->intrinsic_ids[close] - 1;
        const CheckInputIntrinsicDeclaration* declaration = reader->output->intrinsic_declarations + source->declaration;
        uint64_t ice_arguments = 0;
        for (uint32_t i = 0; i < action->argument_count && i < BUSTER_CHECK_BUILTIN_X86_ARGUMENTS; i += 1)
        {
            if (check_input_integer_ice(reader, action->arguments + i))
            {
                ice_arguments |= UINT64_C(1) << i;
            }
        }
        const CheckX86Call call =
        {
            .info = declaration->info,
            .required_ice_arguments = declaration->types.ice_parameters,
            .ice_arguments = ice_arguments,
            // Type-only queries still check hard ICE/SAE/scale constraints. Runtime range events belong to
            // the retained graph, including when this query finishes a declaration before graph construction.
            .constant_evaluated_context = true,
            .runtime_diagnostic_suppressed = true,
        };
        CheckAction typed = *action;
        typed.type = intrinsic;
        CheckBuiltinX86Result result;
        check_x86_action(reader->types, &call, &typed, &result);
        *checked = result.action;
    }
    else if ((action->op == CHECK_OP_MEMBER && check_vector_type(reader->types, action->operands[0].type)) ||
             (action->op == CHECK_OP_ARROW && check_action_kind(reader->types, type_strip_aligned(reader->types, action->operands[0].type)) == BUSTER_TYPE_KIND_POINTER &&
              check_action_kind(reader->types, type_element(reader->types, type_strip_aligned(reader->types, action->operands[0].type))) == BUSTER_TYPE_KIND_EXT_VECTOR))
    {
        // (`p->y` too, through a pointer to an extended vector: check_vector_arrow.)
        // Type queries run before the retained graph supplies its vector-member records. Give the ordinary
        // member action the same decoded selector here, with lane storage borrowed only for this action.
        const uint64_t mark = reader->scratch->length;
        const uint8_t* bytes = intern_bytes(reader->pp->table, action->member);
        const uint32_t length = intern_length(reader->pp->table, action->member);
        CheckVectorMember member;
        bool decoded = check_vector_member_decode(bytes, length, 0, 0, &member);
        if (!decoded)
        {
            uint8_t* lanes = arena_push_array(reader->scratch, length, sizeof(uint8_t), 1);
            decoded = lanes != 0 && check_vector_member_decode(bytes, length, lanes, length, &member);
        }
        if (decoded)
        {
            CheckAction typed = *action;
            typed.vector_member_count = 0;
            typed.vector_member = &member;
            check_action_scalar(reader->types, &typed, checked);
        }
        else
        {
            reader->output->resource = true;
            *checked = (CheckActionResult){ .diagnostic = CHECK_DIAG_RESOURCE };
        }
        arena_pop_to(reader->scratch, mark);
    }
    else if (head != 0 || pending_arguments)
    {
        const CheckGraph* graph = &reader->output->graph;
        const uint64_t mark = reader->scratch->length;
        CheckOverloadResult* arguments = pending_arguments ? BUSTER_ARENA_PUSH_ARRAY(reader->scratch, CheckOverloadResult, (uint64_t)action->argument_count + 1) : NULL;
        const bool storage = !pending_arguments || arguments != NULL;
        if (storage)
        {
            const CheckOverloadResult selected = check_overload_call_with(reader->types, action, graph->overload_candidates, graph->overload_candidate_count,
                            head == 0 ? BUSTER_CHECK_NONE : head - 1, reader->scratch, BUSTER_SCALAR_PATH(reader->parser->options.scalar), checked, arguments, NULL,
                            &graph->conditions, NULL);
            if (checked->diagnostic == CHECK_DIAG_NONE)
            {
                check_constant_selected_uses(input, head, &selected, check_constant_action_source(input, callee, ranges, 0), action->context.source_position);
                for (uint32_t i = 0; pending_arguments && i < action->argument_count; i += 1)
                {
                    check_constant_selected_uses(input, action->arguments[i].overload_head, arguments + i,
                                                  check_constant_action_source(input, callee, ranges, i + 1), action->context.source_position);
                }
            }
        }
        else
        {
            reader->output->resource = true;
            *checked = (CheckActionResult){ .diagnostic = CHECK_DIAG_RESOURCE };
        }
        arena_pop_to(reader->scratch, mark);
    }
    else
    {
        CheckAction resolved = *action;
        bool valid = true;
        const uint32_t count = check_action_operand_count(action);
        for (uint32_t i = 0; valid && i < count; i += 1)
        {
            const bool defer = action->op == CHECK_OP_ADDRESS || action->op == CHECK_OP_SELECT || action->op == CHECK_OP_VALUE;
            if (!defer && action->operands[i].overload_head != 0)
            {
                const TypeId target = (i == 0 && (action->op == CHECK_OP_CAST || action->op == CHECK_OP_INITIALIZE || action->op == CHECK_OP_CONVERT)) ? action->type :
                                      (i == 1 && action->op == CHECK_OP_ASSIGN) ? action->operands[0].type : 0;
                const CheckOverloadResult selected = check_constant_address(input, action->operands + i, target, resolved.operands + i);
                valid = selected.status == CHECK_OVERLOAD_OK;
                if (valid)
                {
                    check_constant_selected_uses(input, action->operands[i].overload_head, &selected,
                                                  check_constant_action_source(input, callee, ranges, i), action->context.source_position);
                }
            }
        }
        if (valid)
        {
            check_action_scalar(reader->types, &resolved, checked);
            if (checked->diagnostic == CHECK_DIAG_NONE)
            {
                bool loaded = false;
                for (uint32_t i = 0; i < count; i += 1)
                {
                    if ((checked->conversions[i].flags & BUSTER_CHECK_CONVERT_LVALUE) != 0)
                    {
                        loaded |= check_constant_component_operand(input, action, callee, ranges, i, resolved.operands + i);
                    }
                }
                if (loaded)
                {
                    CheckActionResult proof;
                    check_action_scalar(reader->types, &resolved, &proof);
                    check_action_diagnose(checked, proof.diagnostic, proof.diagnostic_operand);
                    if (proof.diagnostic == CHECK_DIAG_NONE)
                    {
                        checked->value = proof.value;
                        checked->warnings |= proof.warnings;
                    }
                }
            }
            // A call of a plain library builtin's declaration that clang folds (#148) folds here as in the graph.
            if (action->op == CHECK_OP_CALL && callee < reader->parser->tokens.count)
            {
                check_builtin_library_fold_plain(reader->types, check_input_library_call(reader, callee), &resolved, checked);
            }
        }
        else
        {
            *checked = (CheckActionResult){ .diagnostic = reader->output->resource ? CHECK_DIAG_RESOURCE : CHECK_DIAG_INCOMPATIBLE };
        }
    }
    if (__builtin_expect(reader->enum_layout_query != NULL && checked->diagnostic == CHECK_DIAG_NONE &&
                         (action->op == CHECK_OP_SIZEOF || action->op == CHECK_OP_ALIGNOF), 0))
    {
        const TypeId type = action->type != 0 ? action->type : action->operands[0].type;
        check_constant_enum_layout_observe(reader, type, action->node, true);
    }
    if (input->diagnosed != NULL && input->diagnosed->diagnostic == CHECK_DIAG_NONE && checked->diagnostic != CHECK_DIAG_NONE)
    {
        TypeId type = action->type != 0 ? action->type : action->operands[0].type;
        uint32_t expected = 0;
        uint32_t call_open = 0;
        bool variadic = false;
        if (action->op == CHECK_OP_CALL && checked->diagnostic != CHECK_DIAG_CALL && type != 0)
        {
            type = type_strip_aligned(reader->types, type);
            type = type_kind(reader->types, type) == BUSTER_TYPE_KIND_POINTER ? type_element(reader->types, type) : type;
            if (type_kind(reader->types, type) == BUSTER_TYPE_KIND_FUNCTION)
            {
                type_parameters(reader->types, type, &expected);
                variadic = (reader->types->types.flags[type_index(type)] & BUSTER_TYPE_FLAG_VARIADIC) != 0;
            }
            const Parser* parser = reader->parser;
            const uint32_t count = parser->tokens.count;
            const uint32_t call = action->node;
            if (checked->diagnostic == CHECK_DIAG_ARGUMENT_COUNT && call < count && callee < call &&
                (parser->tree.roles[call] == PARSE_ROLE_CLOSE_CALL || parser->tree.roles[call] == PARSE_ROLE_CLOSE_FUNCTION))
            {
                uint32_t open = reader->ends[callee] + 1;
                while (open < call && parser->tree.roles[open] == PARSE_ROLE_CLOSE_GROUP)
                {
                    open += 1;
                }
                if (open < call && parser->tree.parents[open] == call && parser->tokens.kinds[open] == PARSE_KIND_L_PAREN)
                {
                    call_open = open + 1;
                    uint32_t first = check_input_first_token(reader, callee);
                    while (first < open && parser->tokens.kinds[first] == PARSE_KIND_L_PAREN &&
                           parser->tree.parents[first] < open && parser->tree.roles[first] == PARSE_ROLE_OPEN_GROUP)
                    {
                        first += 1;
                    }
                    if (first < open && parser->tokens.kinds[first] == PARSE_KIND_IDENTIFIER)
                    {
                        callee = first;
                    }
                }
            }
        }
        *input->diagnosed = (CheckConstantFailure)
        {
            .diagnostic = checked->diagnostic,
            .op = action->op,
            .type = type,
            .second_type = action->operands[1].type,
            .token = action->node,
            .callee = callee,
            .call_open = call_open,
            .name = action->member,
            .expected = expected,
            .actual = action->argument_count,
            .variadic = variadic,
        };
        if (reader->specifier_query != NULL && reader->specifier_query->rejected_compound != 0 && check_action_operand_count(action) == 2)
        {
            for (uint32_t slot = 0; slot < BUSTER_ARRAY_LENGTH(input->diagnosed->operands); slot += 1)
            {
                const CheckConstantRange range = check_constant_action_source(input, callee, ranges, slot);
                const Parser* parser = reader->parser;
                uint32_t first = range.first;
                if (first < range.end && first < input->end && parser->tree.roles[first] == PARSE_ROLE_OPEN_COMPOUND &&
                    type_has_error(reader->types, reader->declared_types[first]))
                {
                    first = parser->tree.parents[first] + 1;
                }
                input->diagnosed->operands[slot] = (CheckInputTokenRange){ .first = first, .end = range.end };
            }
        }
    }
    const uint32_t warning = checked->warnings & CHECK_WARNING_KR_CALLS;
    if (warning != 0)
    {
        check_input_kr_call(reader, source, action->node, warning);
    }
    if (action->op != CHECK_OP_VALUE && action->op != CHECK_OP_SELECT)
    {
        checked->value.flags &= ~BUSTER_CHECK_LITERAL_ZERO;
    }
    if (checked->diagnostic == CHECK_DIAG_NONE && action->op == CHECK_OP_CALL && action->argument_conversions != NULL)
    {
        const uint32_t close = reader->parser->tokens.kinds[action->node] == PARSE_KIND_L_PAREN ?
                               reader->parser->tree.parents[action->node] : action->node;
        // A direct call's parameter keeps its declaration's typedef (#1100, check_input_parameter_spelling).
        const CheckConstantRange named = check_constant_action_source(input, callee, ranges, 0);
        const uint32_t name = named.first < named.end && named.end == named.first + 1 ? named.first : BUSTER_CHECK_NONE;
        for (uint32_t i = 0; i < action->argument_count; i += 1)
        {
            const CheckConstantRange source = check_constant_action_source(input, callee, ranges, i + 1);
            if (source.first >= input->first && source.first < source.end && source.end <= input->end)
            {
                const TypeId destination = action->argument_conversions[i].type;
                CheckWarningEvent probe;
                const bool warns = check_warning_null_event(reader->parser, reader->types, destination, action->arguments + i, source.first, source.end, close, &probe);
                const uint32_t spelling = warns ? check_input_parameter_spelling(reader->parser, reader->output, name, i) : 0;
                check_input_null_spelling(reader, destination, destination, spelling, action->arguments + i, source.first, source.end, close);
            }
        }
    }
    CheckWarningEvent event;
    if (check_warning_ordered_event(reader->types, action, checked, action->node, reader->ends[action->node] + 1, &event))
    {
        // Each operand's own spelling (#992): `__size_t` for a sizeof/alignof result, a typedef specifier's
        // declaration where a named object's base was a typedef name — the same event the graph path emits.
        const uint32_t node = action->node < reader->output->token_count && reader->output->token_nodes != 0 ?
                              reader->output->token_nodes[action->node] : BUSTER_CHECK_NONE;
        if (node < reader->output->graph.count)
        {
            event.payload.name = check_input_operand_spelling(reader, reader->output->graph.operand0[node]);
            event.payload.data = check_input_operand_spelling(reader, reader->output->graph.operand1[node]);
        }
        check_input_warning_once(reader, &event);
    }
    if (action->op == CHECK_OP_LOGICAL_AND || action->op == CHECK_OP_LOGICAL_OR)
    {
        // Logical operands are checked as their expression is built, including type/query operands whose graph is erased.
        CheckAction warning = *action;
        if (checked->diagnostic == CHECK_DIAG_NONE)
        {
            check_constant_component_operand(input, action, callee, ranges, 1, warning.operands + 1);
        }
        check_input_constant_logical_warning(reader, &warning, checked, reader->ends[action->node] + 1);
    }
}

// Keep the type that blocked a fold, without assigning a value to the rejected expression. This lets a declaration
// using the result (for example an array bound using sizeof) recover as it did from the original type error.
static void check_constant_action(CheckConstantInput* input, const CheckAction* action, uint32_t callee,
                                  const CheckConstantRange* ranges, CheckActionResult* checked)
{
    const TypeTable* types = input->reader->types;
    TypeId dependent = 0;
    if (__builtin_expect(types->recovery_types != NULL, 0))
    {
        dependent = type_has_error(types, action->type) ? action->type : 0;
        for (uint32_t operand = 0; dependent == 0 && operand < BUSTER_ARRAY_LENGTH(action->operands); operand += 1)
        {
            const TypeId type = action->operands[operand].type;
            dependent = type_has_error(types, type) ? type : 0;
        }
        for (uint32_t argument = 0; dependent == 0 && action->arguments != NULL && argument < action->argument_count; argument += 1)
        {
            const TypeId type = action->arguments[argument].type;
            dependent = type_has_error(types, type) ? type : 0;
        }
    }
    if (dependent != 0)
    {
        *checked = (CheckActionResult){ .value = { .type = dependent, .category = CHECK_RVALUE } };
    }
    else
    {
        check_constant_action_checked(input, action, callee, ranges, checked);
    }
}

// These values exist only in constant_p argument closures. Ordinary actions and their diagnostics remain the
// authoritative source result. Speculative folding uses Clang's query policy, including saturated FP casts and
// integer wrapping, without publishing its non-ICE result as an ordinary expression. Operator warnings retain
// their actual source token: a saturated cast can make a subsequent integer operation overflow in Clang's query.
static bool check_constant_speculate(CheckConstantInput* input, const CheckAction* action, uint32_t callee, CheckValue* value)
{
    CheckAction speculative = *action;
    speculative.context.extensions |= BUSTER_CHECK_EXTENSION_GNU_CONSTANT;
    CheckActionResult checked;
    check_constant_action(input, &speculative, callee, NULL, &checked);
    input->reader->output->resource |= checked.diagnostic == CHECK_DIAG_RESOURCE;
    if (checked.diagnostic == CHECK_DIAG_NONE)
    {
        check_input_warning_add_value(input->reader, action->node, checked.warnings, action->context.source_position, &checked.value);
    }
    *value = checked.value;
    return checked.diagnostic == CHECK_DIAG_NONE;
}

static bool check_constant_speculative_call(CheckConstantInput* input, uint32_t keyword, uint32_t closing, CBuiltinId builtin, TypeId type, CheckValue* arguments, uint32_t count, CheckValue* value)
{
    const uint8_t warnings = input->reader->output->constant_warnings[closing];
    const bool valid = check_constant_arguments(input, arguments, count) && check_constant_call(input, keyword, closing, builtin, type, arguments, count, value);
    check_input_constant_warning_set(input->reader->output, closing, warnings);
    check_input_warning_changed(input->reader, closing, warnings);
    return valid;
}

static CheckValue check_constant_void_statement(const CheckConstantInput* input, uint32_t first)
{
    uint32_t effects = 0;
    for (uint32_t child = first; child != BUSTER_CHECK_NONE; child = input->next_value[child - input->first])
    {
        effects |= input->values[child - input->first].flags & BUSTER_CHECK_SIDE_EFFECT;
    }
    return (CheckValue){ .type = BUSTER_TYPE_VOID, .category = CHECK_RVALUE, .flags = effects };
}

static bool check_constant_evaluate(CheckConstantInput* input)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const bool array_bound = input->first != 0 && reader->warning_bound_open == input->first - 1;
    uint32_t before = parser->tokens.count;
    uint32_t after = 0;
    for (uint32_t token = input->first; token < input->end; token += 1)
    {
        const uint32_t order = reader->postorder_positions[token];
        before = order < before ? order : before;
        after = order >= after ? order + 1 : after;
    }
    bool valid = true;
    for (uint32_t order = before; valid && order < after; order += 1)
    {
        const uint32_t token = reader->postorder[order];
        if (token < input->first || token >= input->end)
        {
            continue;
        }
        const uint32_t index = token - input->first;
        const uint8_t role = parser->tree.roles[token];
        input->warning_begin[index] = token;
        for (uint32_t child = reader->first_child[token]; child != BUSTER_CHECK_NONE; child = reader->next_child[child])
        {
            if (child >= input->first && child < input->end && input->warning_begin[child - input->first] < input->warning_begin[index])
            {
                input->warning_begin[index] = input->warning_begin[child - input->first];
            }
        }
        const bool source_syntax = (input->statement_syntax[index] & 1) != 0;
        const uint32_t parent = parser->tree.parents[token];
        if ((input->statement_syntax[index] & 2) != 0 && role != PARSE_ROLE_TERMINATOR && parent >= input->first && parent < input->end)
        {
            input->statement_syntax[parent - input->first] |= 2;
        }
        if (input->attribute_ends[index] != 0)
        {
            valid = check_constant_attribute_evaluate(input, input->attribute_ends[index]);
            if (!valid && input->failed_token != 0)
            {
                *input->failed_token = token;
            }
        }
        // The attribute job evaluates this bounded operand at its close. Name binding still follows source order.
        if ((input->syntax[index] && !source_syntax) || (input->statement_syntax[index] & BUSTER_CHECK_CONSTANT_RAW_ARGUMENT) != 0)
        {
            continue;
        }
        const uint8_t kind = parser->tokens.kinds[token];
        const TypeId intrinsic = role == PARSE_ROLE_OPERAND && kind == PARSE_KIND_IDENTIFIER ? check_input_intrinsic_type(reader, token) : 0;
        CheckValue proof = { 0 };
        uint32_t first = BUSTER_CHECK_NONE;
        uint32_t last = BUSTER_CHECK_NONE;
        uint32_t count = 0;
        bool compound_fold = false;
        CheckAction action =
        {
            .op = CHECK_OP_COUNT,
            .node = token,
            .context = check_input_context(reader, reader->ends[token] + 1, token, true),
        };
        for (uint32_t child = reader->first_child[token]; child != BUSTER_CHECK_NONE; child = reader->next_child[child])
        {
            if (input->cached && BUSTER_CHECK_RARE(reader, specifier_finishes, token) != 0 && child < token)
            {
                continue;
            }
            if (child >= input->first && child < input->end)
            {
                const uint32_t begin = input->first_value[child - input->first];
                if (begin != BUSTER_CHECK_NONE)
                {
                    if (last != BUSTER_CHECK_NONE)
                    {
                        input->next_value[last - input->first] = begin;
                    }
                    else
                    {
                        first = begin;
                    }
                    last = input->last_value[child - input->first];
                    for (uint32_t value = begin; value != BUSTER_CHECK_NONE; value = input->next_value[value - input->first])
                    {
                        if (count < 3)
                        {
                            action.operands[count] = input->values[value - input->first];
                        }
                        count += 1;
                    }
                }
            }
        }
        bool produced = false;
        bool list = false;
        bool void_statement = false;
        if (input->cached && role == PARSE_ROLE_LABEL)
        {
            // A labeled statement's value is its statement's, which a statement expression's last one gives through its
            // labels (check_input_region_prepare); the walk's label is source syntax, its name no value.
            const uint32_t statement = count == 1 ? last : BUSTER_CHECK_NONE;
            input->values[index] = statement != BUSTER_CHECK_NONE ? input->values[statement - input->first] : check_constant_void_statement(input, first);
            proof = statement != BUSTER_CHECK_NONE && input->proof_values != 0 ? input->proof_values[statement - input->first] : proof;
            produced = true;
        }
        else if (source_syntax)
        {
            list = true;
        }
        else if (role == PARSE_ROLE_OPERAND && ((kind == PARSE_KIND_NUMBER && !check_input_function_name_token(parser, token)) || kind == PARSE_KIND_CHARACTER))
        {
            CheckLiteral literal;
            check_constant_literal(input, token, &literal);
            valid = literal.valid;
            input->values[index] = check_input_literal_value(reader, token, literal);
            produced = true;
        }
        else if (role == PARSE_ROLE_OPERAND && (kind == PARSE_KIND_STRING || check_input_function_name_token(parser, token)))
        {
            const CheckInitString* string = check_input_string(reader, token);
            valid = string != 0;
            if (valid)
            {
                input->values[index] = (CheckValue)
                {
                    .type = string->type,
                    .category = CHECK_LVALUE,
                    .flags = BUSTER_CHECK_STATIC_OBJECT | (string->object != 0 ? BUSTER_CHECK_NONNULL_ADDRESS : 0),
                    .constant_kind = CHECK_CONSTANT_ADDRESS,
                    .object = string->object,
                };
                produced = true;
            }
        }
        else if (!input->cached && role == PARSE_ROLE_CLOSE_COMPOUND_BODY)
        {
            // A compound literal in a type query's expression, whose type its `(` prepared (check_constant_bind). Its
            // initializer is unevaluated with it; the value is an object of that type.
            const uint32_t close = reader->first_child[token];
            const uint32_t type_first = close >= input->first && close < input->end ? input->type_begin[close - input->first] : BUSTER_CHECK_NONE;
            const TypeId type = type_first != BUSTER_CHECK_NONE ? check_constant_type(input, type_first, close) : 0;
            const uint8_t kind = type != 0 ? type_kind(reader->types, type) : BUSTER_TYPE_KIND_VOID;
            valid = type != 0 && kind != BUSTER_TYPE_KIND_FUNCTION && kind != BUSTER_TYPE_KIND_VOID &&
                    kind != BUSTER_TYPE_KIND_VARIABLE_ARRAY;
            const uint32_t opening = close < parser->tokens.count && close > 0 ? type_first - 1 : BUSTER_CHECK_NONE;
            const uint32_t body = close + 1;
            const bool scalar = kind == BUSTER_TYPE_KIND_INTEGER || kind == BUSTER_TYPE_KIND_FLOATING || kind == BUSTER_TYPE_KIND_ENUM;
            compound_fold = valid && scalar && opening < close && body < token && check_constant_compound_folds(parser, opening, body, token);
            if (compound_fold)
            {
                // Its one item converted to its type, as a cast converts it: a folded value, no integer constant expression.
                action.op = CHECK_OP_CAST;
                action.type = type;
                valid = count == 1;
            }
            else if (valid)
            {
                input->values[index] = (CheckValue)
                {
                    .type = type,
                    .category = CHECK_LVALUE,
                    .flags = BUSTER_CHECK_SIDE_EFFECT,
                    .constant_kind = CHECK_CONSTANT_ADDRESS,
                    .object = 0,
                };
                produced = true;
            }
        }
        else if (input->cached && role == PARSE_ROLE_CLOSE_COMPOUND_BODY)
        {
            // A compound literal's object (check_constant_bind), as the expression walk's leaf at this `}` has it.
            const uint32_t declaration = reader->initializer_declarations[token];
            valid = declaration < parser->tokens.count && check_input_bit(reader->output->declaration_bits, declaration, BUSTER_CHECK_BITS_COMPOUND) && reader->declared_types[declaration] != 0;
            const uint32_t close = reader->first_child[token];
            const bool recovered = !valid && close < token && type_has_error(reader->types, reader->query_types[close]);
            if (valid)
            {
                input->values[index] = (CheckValue)
                {
                    .type = reader->declared_types[declaration],
                    .category = CHECK_LVALUE,
                    .flags = (check_input_bit(reader->declaration_bits, declaration, BUSTER_CHECK_BITS_STATIC) ? BUSTER_CHECK_STATIC_OBJECT : BUSTER_CHECK_SIDE_EFFECT) | check_input_nonnull_flag(reader, declaration, token, false, reader->objects[declaration]),
                    .constant_kind = CHECK_CONSTANT_ADDRESS,
                    .object = reader->objects[declaration],
                };
                produced = true;
            }
            else if (recovered)
            {
                input->values[index] = (CheckValue){ .type = BUSTER_TYPE_VOID, .category = CHECK_RVALUE };
                valid = true;
                produced = true;
            }
        }
        else if (intrinsic != 0)
        {
            input->values[index] = (CheckValue){ .type = intrinsic, .category = CHECK_FUNCTION };
            produced = true;
        }
        else if (role == PARSE_ROLE_OPERAND && kind == PARSE_KIND_IDENTIFIER)
        {
            const uint32_t declaration = reader->output->declarations[token];
            const TypeId type = check_input_expression_type(reader, token);
            valid = type != 0 && declaration < parser->tokens.count;
            if (valid)
            {
                const bool enumeration = reader->declaration_kinds[declaration] == C_BINDING_ENUMERATOR;
                check_input_note_enum(reader, token, enumeration, type);
                // A constexpr object's value is the constant its initializer's finish read (#793): an integer or a
                // floating constant, or a null pointer, as an lvalue whose object is still the declaration's.
                const CheckConstexprValue* constant = (BUSTER_CHECK_RARE(reader, declaration_flags, declaration) & BUSTER_CHECK_DECLARATION_CONSTEXPR) != 0 ?
                    check_input_constexpr_find(reader, declaration) : 0;
                input->values[index] = constant != 0 ? constant->value : (CheckValue)
                {
                    .type = type,
                    .category = enumeration ? CHECK_RVALUE : type_kind(reader->types, type) == BUSTER_TYPE_KIND_FUNCTION ? CHECK_FUNCTION : CHECK_LVALUE,
                    .flags = (enumeration ? BUSTER_CHECK_ICE : 0) | (check_input_bit(reader->declaration_bits, declaration, BUSTER_CHECK_BITS_STATIC) && !check_input_bit(reader->output->declaration_bits, declaration, BUSTER_CHECK_BITS_THREAD_LOCAL) ? BUSTER_CHECK_STATIC_OBJECT : 0) |
                             check_input_register_flags(reader, declaration, token) | check_input_nonnull_flag(reader, declaration, token, enumeration, reader->objects[declaration]),
                    .constant_kind = enumeration ? CHECK_CONSTANT_INTEGER : CHECK_CONSTANT_ADDRESS,
                    .integer = enumeration ? reader->enum_values[declaration] : 0,
                    .object = reader->objects[declaration],
                    .overload_head = reader->output->overload_heads != 0 ? reader->output->overload_heads[token] : 0,
                };
                if (constant != 0)
                {
                    input->values[index].type = type;
                    input->values[index].category = CHECK_LVALUE;
                    input->values[index].flags |= BUSTER_CHECK_ICE;
                    input->values[index].object = reader->objects[declaration];
                    input->values[index].offset = 0;
                    input->values[index].fault = CHECK_FAULT_NONE;
                    input->values[index].overload_head = 0;
                }
                valid = check_constant_designator(input, &input->values[index]);
                check_input_internal_bound_use(reader, token, declaration);
                input->abi_origins[index] = reader->output->explicit_abis != 0 ? reader->output->explicit_abis[declaration] : 0;
                check_input_noderef_set(reader->output, token, check_input_noderef_at(reader->output, declaration));
                produced = true;
            }
        }
        else if (role == PARSE_ROLE_PREFIX)
        {
            switch (kind)
            {
                case PARSE_KIND_PLUS: action.op = CHECK_OP_POSITIVE; break;
                case PARSE_KIND_MINUS: action.op = CHECK_OP_NEGATIVE; break;
                case PARSE_KIND_EXCLAIM: action.op = CHECK_OP_NOT; break;
                case PARSE_KIND_TILDE: action.op = CHECK_OP_BIT_NOT; break;
                case PARSE_KIND_AMP: action.op = CHECK_OP_ADDRESS; break;
                case PARSE_KIND_STAR: action.op = CHECK_OP_DEREFERENCE; break;
                case PARSE_KIND_PLUSPLUS: action.op = CHECK_OP_PRE_INCREMENT; break;
                case PARSE_KIND_MINUSMINUS: action.op = CHECK_OP_PRE_DECREMENT; break;
                case PARSE_KIND_EXTENSION:
                    action.op = CHECK_OP_SELECT;
                    action.member = BUSTER_CHECK_SELECT_EXTENSION;
                    break;
                case PARSE_KIND_REAL_IMAG:
                    action.op = parser->tokens.names[token] == C_NAME_GNU_IMAG || parser->tokens.names[token] == C_NAME_GNU_IMAG2 ? CHECK_OP_IMAGINARY : CHECK_OP_REAL;
                    break;
                case PARSE_KIND_SIZEOF:
                    action.op = parser->tokens.names[token] == C_NAME_SIZEOF ? CHECK_OP_SIZEOF : CHECK_OP_ALIGNOF;
                    action.type = input->queries[index];
                    break;
                default: break;
            }
            valid = action.op != CHECK_OP_COUNT && (count == 1 || (kind == PARSE_KIND_SIZEOF && action.type != 0));
        }
        else if (input->cached && role == PARSE_ROLE_ASSIGN && reader->initializers[token] != 0)
        {
            if (reader->initializers[token] == 1)
            {
                action.op = CHECK_OP_INITIALIZE;
                action.type = reader->query_types[token];
                valid = count == 1 && action.type != 0;
            }
            else
            {
                // Aggregate element constraints remain checked by the retained inner-region graph/initializer
                // consumer. This type-only query retains their effects, never an aggregate initializer value.
                input->values[index] = check_constant_void_statement(input, first);
                produced = true;
            }
        }
        else if ((role >= PARSE_ROLE_MULTIPLICATIVE && role <= PARSE_ROLE_ASSIGN) || role == PARSE_ROLE_COMMA)
        {
            action.op = check_input_binary(kind);
            valid = count == 2 && action.op != CHECK_OP_COUNT;
        }
        else if (role == PARSE_ROLE_CLOSE_GROUP || role == PARSE_ROLE_CLOSE_SIZEOF)
        {
            const uint32_t type_first = input->type_begin[index];
            if (role == PARSE_ROLE_CLOSE_SIZEOF && type_first != BUSTER_CHECK_NONE)
            {
                const TypeId type = check_constant_type(input, type_first, token);
                const uint32_t parent = parser->tree.parents[token];
                valid = type != 0 && parent >= input->first && parent < input->end;
                if (valid)
                {
                    input->queries[parent - input->first] = type;
                }
            }
            else
            {
                valid = count == 1;
                input->values[index] = action.operands[0];
                input->abi_origins[index] = valid ? input->abi_origins[first - input->first] : 0;
                check_input_noderef_set(reader->output, token, valid ? check_input_noderef_at(reader->output, first) : NULL);
                if (valid && input->proof_values != 0)
                {
                    proof = input->proof_values[first - input->first];
                }
                produced = true;
            }
        }
        else if (role == PARSE_ROLE_CLOSE_CAST)
        {
            const uint32_t type_first = input->type_begin[index];
            action.type = type_first != BUSTER_CHECK_NONE ? check_constant_type(input, type_first, token) : 0;
            input->abi_origins[index] = reader->constant_abi_origin;
            check_input_noderef_set(reader->output, token, reader->constant_noderef);
            action.op = CHECK_OP_CAST;
            valid = count == 1 && action.type != 0;
        }
        else if (role == PARSE_ROLE_CLOSE_SPECIFIER)
        {
            const uint32_t type_first = input->type_begin[index];
            // A K&R list can precede the specifier keyword among this node's children. The type range was
            // recorded at its OPEN_SPECIFIER, immediately after the keyword and opening parenthesis.
            const uint32_t keyword = type_first != BUSTER_CHECK_NONE ? type_first - 2u : reader->first_child[token];
            const uint32_t name = keyword < token ? parser->tokens.names[keyword] : 0;
            if (type_first == BUSTER_CHECK_NONE && count == 1)
            {
                valid = check_constant_resolve(input, &action.operands[0], 0, &action.operands[0]);
            }
            TypeId type = type_first != BUSTER_CHECK_NONE ? check_constant_type(input, type_first, token) : count == 1 && valid ? action.operands[0].type : 0;
            input->abi_origins[index] = type_first != BUSTER_CHECK_NONE ? reader->constant_abi_origin : count == 1 && valid ? input->abi_origins[first - input->first] : 0;
            const CheckNoderefType* noderef = type_first != BUSTER_CHECK_NONE ? reader->constant_noderef :
                                             count == 1 && valid ? check_input_noderef_at(reader->output, first) : NULL;
            if (name == C_NAME_BITINT || name == C_NAME_EXTINT)
            {
                if (name == C_NAME_EXTINT)
                {
                    check_input_extint_deprecated(reader, keyword);
                }
                int64_t width = 0;
                valid = count == 1 && check_input_integer_constant(reader, &action.operands[0]) &&
                        check_action_i64(reader->types, &action.operands[0], &width) && width > 0 && width <= UINT32_MAX;
                // Unsigned one-bit _BitInt is valid; the specifier pass applies the actual signedness.
                type = valid ? check_input_type_result(reader, type_bit_int(reader->types, (uint32_t)width, true)) : 0;
                if (valid)
                {
                    check_input_constant_warning(reader, keyword + 2, token, &action.operands[0], true);
                }
            }
            else if (name == C_NAME_ATOMIC)
            {
                valid = type_first != BUSTER_CHECK_NONE;
                type = valid && type != 0 ? check_input_type_result(reader, type_atomic(reader->types, type)) : 0;
                noderef = check_input_noderef_wrap(reader, noderef);
            }
            else if (name == C_NAME_TYPEOF_UNQUAL || name == C_NAME_GNU_TYPEOF_UNQUAL || name == C_NAME_GNU_TYPEOF_UNQUAL2)
            {
                type = type_unqualified(type);
                noderef = type_kind(reader->types, type) == BUSTER_TYPE_KIND_ATOMIC ? check_input_noderef_base(noderef) : noderef;
                type = type_kind(reader->types, type) == BUSTER_TYPE_KIND_ATOMIC ? type_element(reader->types, type) : type;
                // Its extended qualifiers too (#1447, clang's getUnqualifiedType).
                type = type != 0 && type_object_qualifiers(reader->types, type) != 0 ?
                       check_input_type_result(reader, type_unextend(reader->types, type, BUSTER_TYPE_SPACE_MASK | BUSTER_TYPE_GC_MASK)) : type;
            }
            else
            {
                valid = name == C_NAME_TYPEOF || name == C_NAME_GNU_TYPEOF || name == C_NAME_GNU_TYPEOF2;
            }
            valid &= type != 0 && (type_first != BUSTER_CHECK_NONE || (count == 1 && (action.operands[0].flags & BUSTER_CHECK_BIT_FIELD) == 0));
            if (valid && type_first == BUSTER_CHECK_NONE && name != C_NAME_BITINT && name != C_NAME_EXTINT)
            {
                check_input_warning_suppress(reader, keyword + 2, token, check_constant_unevaluated_warnings());
            }
            input->queries[index] = type;
            check_input_noderef_set(reader->output, token, noderef);
        }
        else if (role == PARSE_ROLE_TERMINATOR)
        {
            const bool declaration = (input->statement_syntax[index] & 2) != 0;
            const bool do_statement = input->cached && first != BUSTER_CHECK_NONE && parser->tree.roles[first] == PARSE_ROLE_DO;
            valid = declaration || do_statement || count <= 1;
            if (count == 1 && !declaration && !do_statement)
            {
                action.op = CHECK_OP_STATEMENT_VALUE;
            }
            else
            {
                input->values[index] = check_constant_void_statement(input, first);
                for (uint32_t child = array_bound && declaration && reader->initializers != NULL ? first : BUSTER_CHECK_NONE;
                     child != BUSTER_CHECK_NONE; child = input->next_value[child - input->first])
                {
                    if (reader->initializers[child] == 1 && !check_action_discard_evaluable(reader->types, &input->values[child - input->first]))
                    {
                        input->values[index].flags |= BUSTER_CHECK_DISCARDED_UNEVALUABLE;
                    }
                }
                produced = true;
            }
        }
        else if (role == PARSE_ROLE_CLOSE_BLOCK)
        {
            const uint32_t opening = reader->first_child[token];
            const uint32_t parent = parser->tree.parents[token];
            const bool expression = opening > input->first && opening < token && parser->tree.roles[opening] == PARSE_ROLE_OPEN_BLOCK &&
                                    parser->tree.roles[opening - 1] == PARSE_ROLE_OPEN_GROUP &&
                                    parser->tree.parents[opening - 1] == parent && parent == token + 1;
            valid = reader->function_body < parser->tokens.count &&
                    (expression || (input->cached && opening >= input->first && opening < token && parser->tree.roles[opening] == PARSE_ROLE_OPEN_BLOCK));
            CheckValue selected = { .type = BUSTER_TYPE_VOID, .category = CHECK_RVALUE };
            CheckValue selected_proof = selected;
            uint32_t effects = 0;
            for (uint32_t child = opening; valid && child != BUSTER_CHECK_NONE; child = reader->next_child[child])
            {
                if (child >= input->first && child < input->end && child != opening)
                {
                    // In an array bound, retaining the last statement's value still requires evaluating the preceding
                    // statements. A local initialized from a runtime value makes the bound variable.
                    if (array_bound && ((selected.flags & BUSTER_CHECK_DISCARDED_UNEVALUABLE) != 0 ||
                                        !check_action_discard_evaluable(reader->types, &selected)))
                    {
                        effects |= BUSTER_CHECK_DISCARDED_UNEVALUABLE;
                    }
                    selected = input->present[child - input->first] ? input->values[child - input->first] :
                               (CheckValue){ .type = BUSTER_TYPE_VOID, .category = CHECK_RVALUE };
                    selected_proof = input->proof_values != 0 && input->present[child - input->first] ? input->proof_values[child - input->first] : selected;
                    input->abi_origins[index] = expression && input->present[child - input->first] ? input->abi_origins[child - input->first] : 0;
                    effects |= selected.flags & BUSTER_CHECK_SIDE_EFFECT;
                }
            }
            selected.flags |= effects;
            selected.flags &= ~(BUSTER_CHECK_ICE | BUSTER_CHECK_FLOAT_LITERAL | BUSTER_CHECK_ICE_UNEVALUATED | BUSTER_CHECK_NULL_POINTER | BUSTER_CHECK_GNU_ICE_FORM);
            input->values[index] = expression ? selected : check_constant_void_statement(input, first);
            selected_proof.flags |= effects;
            selected_proof.flags &= ~(BUSTER_CHECK_ICE | BUSTER_CHECK_FLOAT_LITERAL | BUSTER_CHECK_ICE_UNEVALUATED | BUSTER_CHECK_NULL_POINTER | BUSTER_CHECK_GNU_ICE_FORM);
            proof = expression ? selected_proof : input->values[index];
            produced = true;
        }
        else if (input->cached && role == PARSE_ROLE_CLOSE_CONDITION)
        {
            // The retained source graph checks the entire control statement. Here its condition still receives
            // the ordinary scalar constraint, and its already checked child expressions contribute no result.
            action.op = CHECK_OP_CONDITION;
            valid = count != 0;
            void_statement = true;
        }
        else if (input->cached && (role == PARSE_ROLE_CLOSE_FOR || role == PARSE_ROLE_DO || role == PARSE_ROLE_ELSE ||
                                  role == PARSE_ROLE_CLOSE_CASE || role == PARSE_ROLE_RETURN))
        {
            input->values[index] = check_constant_void_statement(input, first);
            produced = true;
        }
        else if (role == PARSE_ROLE_CLOSE_TERNARY)
        {
            valid = count == 3 || count == 2;
            if (count == 2)
            {
                action.operands[2] = action.operands[1];
                action.operands[1] = action.operands[0];
            }
            action.op = CHECK_OP_CONDITIONAL;
        }
        else if (role == PARSE_ROLE_CLOSE_SUBSCRIPT)
        {
            valid = count == 2;
            action.op = CHECK_OP_SUBSCRIPT;
        }
        else if (role == PARSE_ROLE_MEMBER_OPERATOR)
        {
            valid = count == 1 && token + 1 < input->end && parser->tree.roles[token + 1] == PARSE_ROLE_MEMBER;
            action.op = kind == PARSE_KIND_ARROW ? CHECK_OP_ARROW : CHECK_OP_MEMBER;
            action.member = valid ? parser->tokens.names[token + 1] : 0;
            if (valid && reader->output->marked_member_count != 0)
            {
                check_input_evaluated_member(reader, token, kind == PARSE_KIND_ARROW, action.operands[0].type, action.member);
            }
            // The access's base type, which __builtin_counted_by_ref's check reads at its operator (#148); queries are a
            // type query's, which no operator token has.
            input->queries[index] = valid ? action.operands[0].type : 0;
        }
        else if (role == PARSE_ROLE_POSTFIX)
        {
            valid = count == 1 && (kind == PARSE_KIND_PLUSPLUS || kind == PARSE_KIND_MINUSMINUS);
            action.op = kind == PARSE_KIND_PLUSPLUS ? CHECK_OP_POST_INCREMENT : CHECK_OP_POST_DECREMENT;
        }
        else if (role == PARSE_ROLE_CLOSE_KEYWORD)
        {
            if (BUSTER_CHECK_RARE(reader, builtins, token) == CBUILTIN_CONVERTVECTOR || BUSTER_CHECK_RARE(reader, builtins, token) == CBUILTIN_BIT_CAST ||
                BUSTER_CHECK_RARE(reader, builtins, token) == CBUILTIN_VA_ARG)
            {
                const uint16_t builtin = reader->builtins[token];
                const uint32_t type_first = input->type_begin[index];
                const uint32_t type_end = builtin == CBUILTIN_BIT_CAST ? check_constant_punctuation(parser, type_first, token, PARSE_KIND_COMMA) : token;
                const TypeId type = type_first != BUSTER_CHECK_NONE ? check_constant_type(input, type_first, type_end) : 0;
                valid = count == 1 && type != 0 && check_constant_arguments(input, action.operands, count) && check_constant_call(input, reader->first_child[token], token, (CBuiltinId)builtin,
                                                                     type, action.operands, count, &input->values[index]);
                if (valid && input->proof_values != 0 && input->proof_active[index])
                {
                    CheckValue argument = input->proof_values[first - input->first];
                    valid = check_constant_speculative_call(input, reader->first_child[token], token, (CBuiltinId)builtin, type, &argument, 1, &proof);
                }
            }
            else if (check_input_source_builtin(parser->tokens.names[reader->first_child[token]]))
            {
                valid = check_constant_source_builtin(input, token, count, action.operands, &input->values[index]);
                proof = input->values[index];
            }
            else if (BUSTER_CHECK_RARE(reader, builtins, token) == CBUILTIN_AVAILABLE)
            {
                valid = count == 0 && check_constant_call(input, reader->first_child[token], token, CBUILTIN_AVAILABLE, 0, action.operands, 0, &input->values[index]);
                proof = input->values[index];
            }
            else
            {
                valid = check_constant_builtin(input, token, &input->values[index], &proof);
            }
            produced = true;
        }
        else if (role == PARSE_ROLE_SEPARATOR)
        {
            uint32_t parent = parser->tree.parents[token];
            while (parent >= input->first && parent < input->end && parser->tree.roles[parent] == PARSE_ROLE_SEPARATOR)
            {
                parent = parser->tree.parents[parent];
            }
            list = parent >= input->first && parent < input->end &&
                   (parser->tree.roles[parent] == PARSE_ROLE_CLOSE_CALL || parser->tree.roles[parent] == PARSE_ROLE_CLOSE_FUNCTION ||
                    parser->tree.roles[parent] == PARSE_ROLE_CLOSE_KEYWORD || (input->cached && parser->tree.roles[parent] == PARSE_ROLE_CLOSE_INITIALIZER));
            if (!list)
            {
                action.op = CHECK_OP_COMMA;
                valid = count == 2;
            }
        }
        else if (role == PARSE_ROLE_CLOSE_CALL || role == PARSE_ROLE_CLOSE_FUNCTION)
        {
            const uint16_t builtin = reader->builtins[token];
            if (builtin != CBUILTIN_NONE && (builtin < CBUILTIN_COUNT || check_input_complex_builtin((CBuiltinId)builtin) || check_graph_builtin_op((CBuiltinId)builtin) != CHECK_OP_COUNT))
            {
                const uint64_t mark = reader->scratch->length;
                CheckValue* arguments = count != 0 ? arena_push_array(reader->scratch, count, sizeof(CheckValue), _Alignof(CheckValue)) : 0;
                valid = count == 0 || arguments != 0;
                reader->output->resource |= !valid;
                uint32_t argument = 0;
                for (uint32_t child = first; valid && child != BUSTER_CHECK_NONE && argument < count; child = input->next_value[child - input->first])
                {
                    arguments[argument++] = builtin == CBUILTIN_CONSTANT_P && input->proof_values != 0 ? input->proof_values[child - input->first] : input->values[child - input->first];
                }
                valid = valid && argument == count && check_constant_arguments(input, arguments, count) && check_constant_call(input, reader->first_child[token], token, (CBuiltinId)builtin,
                                                                          0, arguments, count, &input->values[index]);
                if (valid && input->proof_values != 0 && input->proof_active[index])
                {
                    argument = 0;
                    for (uint32_t child = first; child != BUSTER_CHECK_NONE && argument < count; child = input->next_value[child - input->first])
                    {
                        arguments[argument++] = input->proof_values[child - input->first];
                    }
                    valid = check_constant_speculative_call(input, reader->first_child[token], token, (CBuiltinId)builtin, 0, arguments, count, &proof);
                }
                arena_pop_to(reader->scratch, mark);
                produced = true;
            }
            else
            {
                valid = count != 0;
                action.op = CHECK_OP_CALL;
            }
        }
        else if (input->cached && role == PARSE_ROLE_CLOSE_INITIALIZER)
        {
            list = true;
        }
        else
        {
            valid = role == PARSE_ROLE_OPEN_GROUP || role == PARSE_ROLE_OPEN_CAST || role == PARSE_ROLE_OPEN_SIZEOF ||
                    role == PARSE_ROLE_OPEN_CALL || role == PARSE_ROLE_OPEN_FUNCTION || role == PARSE_ROLE_OPEN_KEYWORD ||
                    role == PARSE_ROLE_OPEN_SUBSCRIPT || role == PARSE_ROLE_OPEN_TERNARY || role == PARSE_ROLE_MEMBER || role == PARSE_ROLE_LEAF_RIGHT ||
                    role == PARSE_ROLE_STRING_NEXT || role == PARSE_ROLE_OPEN_BLOCK ||
                    (input->cached && (role == PARSE_ROLE_OPEN_INITIALIZER || role == PARSE_ROLE_OPEN_CONDITION || role == PARSE_ROLE_OPEN_FOR));
        }
        if (valid && action.op != CHECK_OP_COUNT)
        {
            if (action.op == CHECK_OP_ALIGNOF && action.type == 0 && count == 1)
            {
                check_input_alignof_expression(reader, token);
                const TypeId aligned = check_constant_object_alignment(reader, token, action.operands[0].type);
                action.type = aligned != action.operands[0].type ? aligned : 0;
                valid = aligned != 0;
                if (action.type == 0)
                {
                    check_constant_alignof_member(input, first, &action);
                }
            }
            const uint64_t action_mark = reader->scratch->length;
            if (action.op == CHECK_OP_CALL)
            {
                CheckValue* arguments = arena_push_array(reader->scratch, count, sizeof(CheckValue), 16);
                CheckConversion* conversions = arena_push_array(reader->scratch, count, sizeof(CheckConversion), 4);
                valid = arguments != 0 && conversions != 0;
                reader->output->resource |= !valid;
                uint32_t argument = 0;
                for (uint32_t value = valid ? input->next_value[first - input->first] : BUSTER_CHECK_NONE; value != BUSTER_CHECK_NONE; value = input->next_value[value - input->first])
                {
                    arguments[argument++] = input->values[value - input->first];
                }
                action.arguments = arguments;
                action.argument_count = argument;
                action.argument_conversions = conversions;
            }
            if (valid)
            {
                CheckActionResult checked;
                if (reader->sizeof_capture && action.op == CHECK_OP_SIZEOF)
                {
                    // Publish once, while this enclosing operand is folded. This is only the operand's type for
                    // VLA routing, not an explicit query type or a substitute for the graph's constraint checks.
                    const TypeId operand = action.type != 0 ? action.type : action.operands[0].type;
                    if (check_input_memo_get(reader, reader->sizeof_types, token) != operand)
                    {
                        check_input_memo_set(reader, reader->sizeof_types, token, operand);
                    }
                }
                check_constant_warning_operands(input, &action, first, count);
                check_constant_runtime_query(input, &action);
                check_constant_action(input, &action, first, NULL, &checked);
                if (input->query_calls && action.op == CHECK_OP_CALL && checked.diagnostic == CHECK_DIAG_NONE)
                {
                    check_constant_query_call(input, &action, first, NULL);
                }
                // A mix needs two operands that may be enumerations' or one and a floating one: an integer variable of a
                // standard type, the usual operand of a function body's operator, is neither (check_constant_enum_mix).
                const CheckOp op = action.op;
                const uint32_t last = op == CHECK_OP_CONDITIONAL ? 2 : 1;
                bool plain = false;
                for (uint32_t i = last - 1; i <= last; i += 1)
                {
                    const uint32_t index = type_index(action.operands[i].type);
                    plain |= index >= BUSTER_TYPE_CODE_BOOL && index <= BUSTER_TYPE_CODE_ULLONG && (action.operands[i].flags & BUSTER_CHECK_ICE) == 0;
                }
                if (checked.diagnostic == CHECK_DIAG_NONE && !plain &&
                    ((op >= CHECK_OP_ADD && op <= CHECK_OP_REMAINDER) || (op >= CHECK_OP_LESS && op <= CHECK_OP_NOT_EQUAL) ||
                     (op >= CHECK_OP_BIT_AND && op <= CHECK_OP_BIT_XOR) || op == CHECK_OP_CONDITIONAL))
                {
                    check_constant_enum_mix(input, &action, first, count, token);
                }
                // (A floating constant operand is rare: the comparison with a literal, -Wliteral-range's, is tested past it.)
                if (checked.diagnostic == CHECK_DIAG_NONE && (op == CHECK_OP_EQUAL || op == CHECK_OP_NOT_EQUAL) && count == 2 &&
                    __builtin_expect(action.operands[0].constant_kind == CHECK_CONSTANT_FLOATING || action.operands[1].constant_kind == CHECK_CONSTANT_FLOATING, 0))
                {
                    check_constant_float_compare(input, &action, first, token);
                }
                if (checked.diagnostic == CHECK_DIAG_NONE && op == CHECK_OP_SHIFT_LEFT && count == 2)
                {
                    check_constant_shift_sign(input, &action, &checked.value, first, token);
                }
                if (checked.diagnostic == CHECK_DIAG_NONE && op == CHECK_OP_CONDITIONAL && count == 3)
                {
                    check_constant_bool_conversion(input, &action, first);
                }
                if (checked.diagnostic == CHECK_DIAG_NONE && action.op == CHECK_OP_ASSIGN && first >= input->first && first < input->end)
                {
                    const uint32_t source = input->next_value[first - input->first];
                    uint32_t begin = source;
                    while (begin < input->end && reader->first_child[begin] < begin)
                    {
                        begin = reader->first_child[begin];
                    }
                    if (source >= input->first && source < input->end)
                    {
                        // The destination operand's own spelling (#992): the lvalue's last token names its
                        // declaration — a member's for `x.y`, the object's for a plain name.
                        uint32_t spelling = 0;
                        const uint32_t lvalue = input->last_value[first - input->first];
                        const TypeId printed = check_input_object_spelling(reader->types, reader->output, reader->parser,
                                                                           lvalue, 0, action.operands[0].type, &spelling);
                        check_input_null_spelling(reader, action.operands[0].type, printed, spelling,
                                                  action.operands + 1, begin, reader->ends[source] + 1, action.context.source_position);
                    }
                }
                check_input_warning_add_value(reader, action.node, checked.warnings, action.context.source_position, &checked.value);
                reader->output->resource |= checked.diagnostic == CHECK_DIAG_RESOURCE;
                valid = checked.diagnostic == CHECK_DIAG_NONE;
                input->values[index] = checked.value;
                input->values[index].flags &= compound_fold ? ~(uint32_t)BUSTER_CHECK_ICE : ~0u;
                if (valid && check_sparse_wide_present(reader->output->noderef_types))
                {
                    const TypeId types[3] = { action.operands[0].type, action.operands[1].type, action.operands[2].type };
                    const CheckNoderefType* shadows[3] = { NULL, NULL, NULL };
                    uint32_t operand = 0;
                    for (uint32_t child = first; child != BUSTER_CHECK_NONE && operand < 3; child = input->next_value[child - input->first])
                    {
                        shadows[operand++] = check_input_noderef_at(reader->output, child);
                    }
                    if (action.op == CHECK_OP_CONDITIONAL && count == 2)
                    {
                        shadows[2] = shadows[1];
                        shadows[1] = shadows[0];
                    }
                    const CheckNoderefType* destination = check_input_noderef_at(reader->output, token);
                    check_input_noderef_set(reader->output, token, check_input_noderef_action(reader, action.op, types, shadows, destination, action.member));
                }
                if (first != BUSTER_CHECK_NONE && (action.op == CHECK_OP_ADDRESS || action.op == CHECK_OP_DEREFERENCE || action.op == CHECK_OP_SELECT ||
                    action.op == CHECK_OP_SUBSCRIPT || action.op == CHECK_OP_ASSIGN || action.op == CHECK_OP_STATEMENT_VALUE))
                {
                    input->abi_origins[index] = input->abi_origins[first - input->first];
                }
                if (valid && input->proof_values != 0 && input->proof_active[index])
                {
                    CheckAction speculative = action;
                    uint32_t operand = 0;
                    for (uint32_t child = first; child != BUSTER_CHECK_NONE && operand < 3; child = input->next_value[child - input->first])
                    {
                        speculative.operands[operand++] = input->proof_values[child - input->first];
                    }
                    if (action.op == CHECK_OP_CONDITIONAL && count == 2)
                    {
                        speculative.operands[2] = speculative.operands[1];
                        speculative.operands[1] = speculative.operands[0];
                    }
                    valid = check_constant_speculate(input, &speculative, first, &proof);
                }
                if (void_statement)
                {
                    input->values[index] = check_constant_void_statement(input, first);
                    input->values[index].flags |= checked.value.flags & BUSTER_CHECK_SIDE_EFFECT;
                }
                produced = true;
            }
            arena_pop_to(reader->scratch, action_mark);
        }
        if (valid && produced)
        {
            if (input->proof_values != 0)
            {
                input->proof_values[index] = proof.type != 0 ? proof : input->values[index];
            }
            input->present[index] = true;
            input->first_value[index] = token;
            input->last_value[index] = token;
            input->next_value[index] = BUSTER_CHECK_NONE;
        }
        else if (valid && list)
        {
            input->first_value[index] = first;
            input->last_value[index] = last;
        }
        if (!valid && input->failed_token != 0)
        {
            *input->failed_token = token;
        }
    }
    return valid;
}

typedef struct CheckConstantOperator CheckConstantOperator;
struct CheckConstantOperator
{
    CheckOp op;
    TypeId type;
    uint32_t token;
    uint32_t arity;
    uint8_t precedence;
    uint8_t marker;
    bool conditional_comma;
    bool unevaluated;
    uint16_t builtin;
    uint8_t abi_origin;
    const CheckNoderefType* noderef;
};

// A raw operator inherits the unevaluated context of the pending operators below it.
static void check_constant_raw_push(CheckConstantOperator* operators, uint32_t* count, CheckConstantOperator operation)
{
    operation.unevaluated = operation.op == CHECK_OP_SIZEOF || operation.op == CHECK_OP_ALIGNOF ||
                            (*count != 0 && operators[*count - 1].unevaluated);
    operators[(*count)++] = operation;
}

static uint8_t check_constant_precedence(CheckOp op)
{
    uint8_t precedence = 0;
    switch (op)
    {
        case CHECK_OP_MULTIPLY: case CHECK_OP_DIVIDE: case CHECK_OP_REMAINDER: precedence = 13; break;
        case CHECK_OP_ADD: case CHECK_OP_SUBTRACT: precedence = 12; break;
        case CHECK_OP_SHIFT_LEFT: case CHECK_OP_SHIFT_RIGHT: precedence = 11; break;
        case CHECK_OP_LESS: case CHECK_OP_LESS_EQUAL: case CHECK_OP_GREATER: case CHECK_OP_GREATER_EQUAL: precedence = 10; break;
        case CHECK_OP_EQUAL: case CHECK_OP_NOT_EQUAL: precedence = 9; break;
        case CHECK_OP_BIT_AND: precedence = 8; break;
        case CHECK_OP_BIT_XOR: precedence = 7; break;
        case CHECK_OP_BIT_OR: precedence = 6; break;
        case CHECK_OP_LOGICAL_AND: precedence = 5; break;
        case CHECK_OP_LOGICAL_OR: precedence = 4; break;
        case CHECK_OP_CONDITIONAL: precedence = 3; break;
        case CHECK_OP_ASSIGN: case CHECK_OP_ADD_ASSIGN: case CHECK_OP_SUBTRACT_ASSIGN: case CHECK_OP_MULTIPLY_ASSIGN:
        case CHECK_OP_DIVIDE_ASSIGN: case CHECK_OP_REMAINDER_ASSIGN: case CHECK_OP_SHIFT_LEFT_ASSIGN: case CHECK_OP_SHIFT_RIGHT_ASSIGN:
        case CHECK_OP_BIT_AND_ASSIGN: case CHECK_OP_BIT_OR_ASSIGN: case CHECK_OP_BIT_XOR_ASSIGN: precedence = 2; break;
        case CHECK_OP_COMMA: precedence = 1; break;
        default: break;
    }
    return precedence;
}

// A balanced-token expression has no operator tree for the discarded-value walker. Carry the diagnostic
// location of each value on the raw operator stack, where the comma's left operand is already known.
static CheckAttributeUnused check_constant_raw_unused(CheckInputReader* reader, const CheckConstantOperator* operation,
                                                      const CheckAction* action, const CheckConstantRange* ranges)
{
    const CheckOp op = operation->op;
    CheckAttributeUnused unused = { .token = operation->token };
    if (op == CHECK_OP_COMMA)
    {
        unused = ranges[1].unused;
        if ((action->operands[1].flags & BUSTER_CHECK_LITERAL_ZERO) != 0)
        {
            unused.token = BUSTER_CHECK_NONE;
        }
    }
    else if (op == CHECK_OP_CONDITIONAL)
    {
        unused = ranges[2].unused;
        unused.token = ranges[1].unused.token != BUSTER_CHECK_NONE ? unused.token : BUSTER_CHECK_NONE;
    }
    else if (op == CHECK_OP_LOGICAL_AND || op == CHECK_OP_LOGICAL_OR)
    {
        unused.token = ranges[0].unused.token != BUSTER_CHECK_NONE && ranges[1].unused.token != BUSTER_CHECK_NONE ? unused.token : BUSTER_CHECK_NONE;
    }
    else if (op == CHECK_OP_CALL || operation->builtin != CBUILTIN_NONE || (op >= CHECK_OP_ASSIGN && op <= CHECK_OP_BIT_OR_ASSIGN))
    {
        unused.token = BUSTER_CHECK_NONE;
    }
    else if (op == CHECK_OP_CAST)
    {
        const uint8_t kind = check_action_kind(reader->types, operation->type);
        const TypeId element = kind == BUSTER_TYPE_KIND_POINTER ? type_element(reader->types, type_strip_aligned(reader->types, operation->type)) : 0;
        unused.token = kind == BUSTER_TYPE_KIND_VOID ? BUSTER_CHECK_NONE : unused.token;
        unused.message = element == BUSTER_TYPE_VOID ? BUSTER_CHECK_UNUSED_VOID_POINTER : BUSTER_CHECK_UNUSED_COMMA;
    }
    else if (op == CHECK_OP_EQUAL || op == CHECK_OP_NOT_EQUAL)
    {
        unused.message = op == CHECK_OP_EQUAL ? BUSTER_CHECK_UNUSED_EQUALITY : BUSTER_CHECK_UNUSED_INEQUALITY;
        unused.assignment_note = action->operands[0].category == CHECK_LVALUE;
    }
    else if (op >= CHECK_OP_LESS && op <= CHECK_OP_GREATER_EQUAL)
    {
        unused.message = BUSTER_CHECK_UNUSED_RELATIONAL;
    }
    return unused;
}

static bool check_constant_raw_reduce(CheckConstantInput* input, CheckConstantOperator* operators, uint32_t* operator_count, CheckValue* values, CheckValue* proofs, CheckConstantRange* ranges, uint32_t* value_count)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    bool valid = *operator_count != 0;
    if (valid)
    {
        CheckConstantOperator operation = operators[--*operator_count];
        valid = operation.marker == 0 && operation.arity <= *value_count;
        if (valid && operation.op == CHECK_OP_CAST && operation.type == 0)
        {
            // The cast's operand is available now. Form the target type here so a rejected operand cannot
            // expose a type handler's diagnostics that depend on the cast being built.
            const uint32_t close = parser->tree.parents[operation.token];
            const uint32_t index = close - input->first;
            operation.type = check_constant_type(input, input->type_begin[index], close);
            operation.abi_origin = reader->constant_abi_origin;
            operation.noderef = reader->constant_noderef;
            input->queries[index] = operation.type;
            input->abi_origins[index] = operation.abi_origin;
            check_input_noderef_set(reader->output, close, operation.noderef);
            valid = operation.type != 0;
        }
        if (valid)
        {
            CheckAction action =
            {
                .op = operation.op,
                .type = operation.type,
                .member = operation.op == CHECK_OP_SELECT && reader->parser->tokens.kinds[operation.token] == PARSE_KIND_EXTENSION ? BUSTER_CHECK_SELECT_EXTENSION : 0,
                .node = operation.token,
                .context = check_input_context(reader, input->end, operation.token, true),
            };
            *value_count -= operation.arity;
            CheckConstantRange range = { .first = operation.token, .end = operation.token + 1 };
            for (uint32_t i = 0; i < operation.arity && i < 3; i += 1)
            {
                action.operands[i] = values[*value_count + i];
            }
            CheckAction speculative = action;
            for (uint32_t i = 0; proofs != 0 && i < operation.arity && i < 3; i += 1)
            {
                speculative.operands[i] = proofs[*value_count + i];
            }
            CheckValue proof = { 0 };
            uint8_t abi_origin = operation.abi_origin;
            if (operation.arity != 0 && (action.op == CHECK_OP_ADDRESS || action.op == CHECK_OP_DEREFERENCE || action.op == CHECK_OP_SELECT ||
                action.op == CHECK_OP_SUBSCRIPT || action.op == CHECK_OP_ASSIGN))
            {
                abi_origin = input->abi_origins[ranges[*value_count].first - input->first];
            }
            for (uint32_t i = 0; i < operation.arity; i += 1)
            {
                const CheckConstantRange child = ranges[*value_count + i];
                range.first = child.first < range.first ? child.first : range.first;
                range.end = child.end > range.end ? child.end : range.end;
                const bool repeated_condition = action.op == CHECK_OP_CONDITIONAL && i == 1 &&
                                                child.first == ranges[*value_count].first && child.end == ranges[*value_count].end;
                if (!repeated_condition && check_constant_warning_unevaluated(reader->types, &action, i, operation.arity))
                {
                    check_input_constant_warning_clear(reader, child.first, child.end, check_constant_unevaluated_warnings());
                }
            }
            if (operation.arity != 0 && (action.op == CHECK_OP_ADDRESS || action.op == CHECK_OP_SELECT))
            {
                range.overload_token = ranges[*value_count].overload_token;
            }
            if (action.op == CHECK_OP_ALIGNOF && action.type == 0 && operation.arity == 1)
            {
                check_input_alignof_expression(reader, operation.token);
                const TypeId aligned = check_constant_object_alignment(reader, operation.token, action.operands[0].type);
                action.type = aligned != action.operands[0].type ? aligned : 0;
                valid = aligned != 0;
            }
            CheckActionResult checked;
            if (operation.builtin != CBUILTIN_NONE)
            {
                const uint32_t close = reader->parser->tree.parents[operation.token + 1];
                checked = (CheckActionResult){ 0 };
                CheckValue* arguments = operation.builtin == CBUILTIN_CONSTANT_P && proofs != 0 ? proofs + *value_count : values + *value_count;
                valid &= check_constant_arguments(input, arguments, operation.arity) && check_constant_call(input, operation.token, close, (CBuiltinId)operation.builtin,
                                              operation.type, arguments, operation.arity, &checked.value);
                if (valid && proofs != 0 && input->proof_active[operation.token - input->first])
                {
                    valid = check_constant_speculative_call(input, operation.token, close, (CBuiltinId)operation.builtin,
                        operation.type, proofs + *value_count, operation.arity, &proof);
                }
            }
            else
            {
                check_constant_runtime_query(input, &action);
                const uint64_t mark = reader->scratch->length;
                uint32_t callee = BUSTER_CHECK_NONE;
                if (action.op == CHECK_OP_CALL)
                {
                    action.arguments = values + *value_count + 1;
                    action.argument_count = operation.arity - 1;
                    action.argument_conversions = BUSTER_ARENA_PUSH_ARRAY(reader->scratch, CheckConversion, operation.arity);
                    valid &= action.argument_conversions != 0;
                    reader->output->resource |= !valid;
                    CheckConstantRange name = ranges[*value_count];
                    while (name.first < name.end)
                    {
                        if (parser->tokens.kinds[name.first] == PARSE_KIND_L_PAREN && parser->tree.parents[name.first] == name.end - 1)
                        {
                            name.first += 1;
                            name.end -= 1;
                        }
                        else if (parser->tokens.kinds[name.first] == PARSE_KIND_AMP && parser->tree.roles[name.first] == PARSE_ROLE_PREFIX)
                        {
                            name.first += 1;
                        }
                        else
                        {
                            break;
                        }
                    }
                    callee = name.first + 1 == name.end ? name.first : BUSTER_CHECK_NONE;
                }
                checked = (CheckActionResult){ 0 };
                if (valid)
                {
                    check_constant_action(input, &action, callee, ranges + *value_count, &checked);
                    if (input->query_calls && action.op == CHECK_OP_CALL && checked.diagnostic == CHECK_DIAG_NONE)
                    {
                        check_constant_query_call(input, &action, callee, ranges + *value_count);
                    }
                    if (checked.diagnostic == CHECK_DIAG_NONE && action.op == CHECK_OP_ASSIGN && operation.arity == 2)
                    {
                        const CheckConstantRange right = ranges[*value_count + 1];
                        // The destination operand's own spelling (#992): the lvalue's last token names its
                        // declaration — a member's for `x.y`, the object's for a plain name.
                        const CheckConstantRange left = ranges[*value_count];
                        uint32_t spelling = 0;
                        const TypeId printed = left.first < left.end ?
                            check_input_object_spelling(reader->types, reader->output, reader->parser, left.end - 1,
                                                        0, action.operands[0].type, &spelling) : action.operands[0].type;
                        check_input_null_spelling(reader, action.operands[0].type, printed, spelling,
                                                  action.operands + 1, right.first, right.end, range.end);
                    }
                    if (checked.diagnostic == CHECK_DIAG_NONE && proofs != 0 && input->proof_active[operation.token - input->first])
                    {
                        speculative.arguments = action.arguments;
                        speculative.argument_count = action.argument_count;
                        speculative.argument_conversions = action.argument_conversions;
                        check_constant_runtime_query(input, &speculative);
                        valid = check_constant_speculate(input, &speculative, callee, &proof);
                    }
                }
                arena_pop_to(reader->scratch, mark);
            }
            check_input_warning_add_value(reader, action.node, checked.warnings, action.context.source_position, &checked.value);
            reader->output->resource |= checked.diagnostic == CHECK_DIAG_RESOURCE;
            valid &= checked.diagnostic == CHECK_DIAG_NONE;
            if (valid && !input->cached && operation.conditional_comma && !operation.unevaluated)
            {
                check_input_attribute_unused_warning(reader, ranges[*value_count].unused, false);
            }
            if (valid)
            {
                range.unused = check_constant_raw_unused(reader, &operation, &action, ranges + *value_count);
            }
            if (valid && check_sparse_wide_present(reader->output->noderef_types))
            {
                const TypeId types[3] = { action.operands[0].type, action.operands[1].type, action.operands[2].type };
                const CheckNoderefType* shadows[3] = { NULL, NULL, NULL };
                for (uint32_t i = 0; i < operation.arity && i < 3; i += 1)
                {
                    shadows[i] = ranges[*value_count + i].noderef;
                }
                range.noderef = check_input_noderef_action(reader, action.op, types, shadows, operation.noderef, action.member);
            }
            ranges[*value_count] = range;
            input->abi_origins[range.first - input->first] = abi_origin;
            values[*value_count] = checked.value;
            if (proofs != 0)
            {
                proofs[*value_count] = proof.type != 0 ? proof : checked.value;
            }
            *value_count += 1;
        }
    }
    return valid;
}

// C23 attribute payloads are deliberately unstructured parser tokens. A bounded operator/value stack supplies
// their expression order without reparsing the unit, mutating parser output, or making the constant/type reader
// recursive. Type-query results have already been prepared inside out by check_constant_raw_prepare.
static bool check_constant_raw_expression(CheckConstantInput* input, uint32_t first, uint32_t end)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const uint64_t mark = reader->scratch->length;
    const uint32_t capacity = end - first + 1;
    CheckConstantOperator* operators = arena_push_array(reader->scratch, capacity, sizeof(CheckConstantOperator), 8);
    CheckValue* values = arena_push_array(reader->scratch, capacity, sizeof(CheckValue), 16);
    CheckValue* proofs = input->proof_values != 0 ? BUSTER_ARENA_PUSH_ARRAY(reader->scratch, CheckValue, capacity) : 0;
    CheckConstantRange* ranges = BUSTER_ARENA_PUSH_ARRAY(reader->scratch, CheckConstantRange, capacity);
    reader->output->resource |= operators == 0 || values == 0 || ranges == 0 || (input->proof_values != 0 && proofs == 0);
    bool valid = first < end && operators != 0 && values != 0 && ranges != 0 && (input->proof_values == 0 || proofs != 0);
    bool operand = true;
    uint32_t operator_count = 0;
    uint32_t value_count = 0;
    uint32_t token = first;
    while (valid && token < end)
    {
        const uint32_t current = token;
        const uint8_t kind = parser->tokens.kinds[token];
        uint8_t comma_scope = 0;
        if (kind == PARSE_KIND_COMMA)
        {
            for (uint32_t pending = operator_count; pending != 0;)
            {
                const uint8_t marker = operators[--pending].marker;
                if (marker != 0)
                {
                    comma_scope = marker;
                    break;
                }
            }
        }
        if (operand && ((kind == PARSE_KIND_NUMBER && !check_input_function_name_token(parser, token)) || kind == PARSE_KIND_CHARACTER))
        {
            CheckLiteral literal;
            check_constant_literal(input, token, &literal);
            valid = literal.valid;
            ranges[value_count] = (CheckConstantRange){ .first = token, .end = token + 1, .unused = { .token = token } };
            values[value_count++] = check_input_literal_value(reader, token, literal);
            if (proofs != 0)
            {
                proofs[value_count - 1] = values[value_count - 1];
            }
            operand = false;
            token += 1;
        }
        else if (operand && (kind == PARSE_KIND_IDENTIFIER || kind == PARSE_KIND_TYPE_ARGUMENT) && input->syntax[token - input->first])
        {
            const uint32_t open = token + 1;
            const uint32_t close = open < end ? parser->tree.parents[open] : end;
            const uint16_t builtin = close < end ? reader->builtins[close] : CBUILTIN_NONE;
            uint32_t arguments = 0;
            for (uint32_t first_argument = open + 1; first_argument < close;)
            {
                arguments += 1;
                first_argument = check_constant_punctuation(parser, first_argument, close, PARSE_KIND_COMMA) + 1;
            }
            valid = builtin != CBUILTIN_NONE && (builtin < CBUILTIN_COUNT || check_input_complex_builtin((CBuiltinId)builtin) || check_graph_builtin_op((CBuiltinId)builtin) != CHECK_OP_COUNT);
            const bool type_builtin = builtin == CBUILTIN_CONVERTVECTOR || builtin == CBUILTIN_BIT_CAST || builtin == CBUILTIN_VA_ARG;
            const TypeId destination = type_builtin ? input->queries[close - input->first] : 0;
            // __builtin_available's specs are no operands (#148): its call takes none, read at its `)`.
            const bool availability = builtin == CBUILTIN_AVAILABLE;
            arguments = availability ? 0 : arguments;
            if (type_builtin)
            {
                valid &= arguments == 2 && destination != 0;
                arguments = 1;
            }
            if (valid)
            {
                check_constant_raw_push(operators, &operator_count, (CheckConstantOperator)
                {
                    .op = CHECK_OP_BUILTIN_UNARY,
                    .type = destination,
                    .token = token,
                    .precedence = 15,
                    .arity = arguments,
                    .builtin = builtin,
                });
                check_constant_raw_push(operators, &operator_count, (CheckConstantOperator){ .token = open, .marker = 3 });
            }
            token = builtin == CBUILTIN_BIT_CAST ? check_constant_punctuation(parser, open + 1, close, PARSE_KIND_COMMA) + 1 : availability ? close : open + 1;
        }
        else if (operand && kind == PARSE_KIND_IDENTIFIER && check_input_intrinsic_type(reader, token) != 0)
        {
            ranges[value_count] = (CheckConstantRange){ .first = token, .end = token + 1, .unused = { .token = token } };
            values[value_count++] = (CheckValue){ .type = check_input_intrinsic_type(reader, token), .category = CHECK_FUNCTION };
            if (proofs != 0)
            {
                proofs[value_count - 1] = values[value_count - 1];
            }
            operand = false;
            token += 1;
        }
        else if (operand && kind == PARSE_KIND_IDENTIFIER)
        {
            const uint32_t declaration = reader->output->declarations[token];
            const TypeId type = check_input_expression_type(reader, token);
            valid = type != 0 && declaration < parser->tokens.count;
            if (valid)
            {
                const bool enumeration = reader->declaration_kinds[declaration] == C_BINDING_ENUMERATOR;
                check_input_note_enum(reader, token, enumeration, type);
                ranges[value_count] = (CheckConstantRange){ .first = token, .end = token + 1, .overload_token = token + 1, .unused = { .token = token },
                                                         .noderef = check_input_noderef_at(reader->output, declaration) };
                values[value_count++] = (CheckValue)
                {
                    .type = type,
                    .category = enumeration ? CHECK_RVALUE : type_kind(reader->types, type) == BUSTER_TYPE_KIND_FUNCTION ? CHECK_FUNCTION : CHECK_LVALUE,
                    .flags = (enumeration ? BUSTER_CHECK_ICE : 0) | (check_input_bit(reader->declaration_bits, declaration, BUSTER_CHECK_BITS_STATIC) && !check_input_bit(reader->output->declaration_bits, declaration, BUSTER_CHECK_BITS_THREAD_LOCAL) ? BUSTER_CHECK_STATIC_OBJECT : 0) |
                             check_input_register_flags(reader, declaration, token) | check_input_nonnull_flag(reader, declaration, token, enumeration, reader->objects[declaration]),
                    .constant_kind = enumeration ? CHECK_CONSTANT_INTEGER : CHECK_CONSTANT_ADDRESS,
                    .integer = enumeration ? reader->enum_values[declaration] : 0,
                    .object = reader->objects[declaration],
                    .overload_head = reader->output->overload_heads != 0 ? reader->output->overload_heads[token] : 0,
                };
                valid = check_constant_designator(input, &values[value_count - 1]);
                check_input_internal_bound_use(reader, token, declaration);
                input->abi_origins[token - input->first] = reader->output->explicit_abis != 0 ? reader->output->explicit_abis[declaration] : 0;
                if (proofs != 0)
                {
                    proofs[value_count - 1] = values[value_count - 1];
                }
            }
            operand = false;
            token += 1;
        }
        else if (operand && (kind == PARSE_KIND_STRING || check_input_function_name_token(parser, token)))
        {
            const CheckInitString* string = check_input_string(reader, token);
            valid = string != 0;
            if (valid)
            {
                ranges[value_count] = (CheckConstantRange){ .first = token, .end = token + 1, .unused = { .token = token } };
                values[value_count++] = (CheckValue)
                {
                    .type = string->type,
                    .category = CHECK_LVALUE,
                    .flags = BUSTER_CHECK_STATIC_OBJECT | (string->object != 0 ? BUSTER_CHECK_NONNULL_ADDRESS : 0),
                    .constant_kind = CHECK_CONSTANT_ADDRESS,
                    .object = string->object,
                };
                if (proofs != 0)
                {
                    proofs[value_count - 1] = values[value_count - 1];
                }
            }
            do
            {
                token += 1;
            }
            while (token < end && parser->tokens.kinds[token] == PARSE_KIND_STRING);
            operand = false;
        }
        else if (!operand && kind == PARSE_KIND_L_PAREN && value_count != 0)
        {
            const uint32_t close = parser->tree.parents[token];
            valid = close > token && close < end;
            uint32_t arguments = 0;
            for (uint32_t first_argument = token + 1; valid && first_argument < close;)
            {
                arguments += 1;
                first_argument = check_constant_punctuation(parser, first_argument, close, PARSE_KIND_COMMA) + 1;
            }
            if (valid)
            {
                check_constant_raw_push(operators, &operator_count, (CheckConstantOperator){ .op = CHECK_OP_CALL, .token = token, .precedence = 15, .arity = arguments + 1 });
                check_constant_raw_push(operators, &operator_count, (CheckConstantOperator){ .token = token, .marker = 3 });
                operand = true;
                token += 1;
            }
        }
        else if (operand && (kind == PARSE_KIND_L_PAREN || kind == PARSE_KIND_SIZEOF))
        {
            const bool query = kind == PARSE_KIND_SIZEOF;
            const uint32_t open = query ? token + 1 : token;
            const uint32_t close = open < end && parser->tokens.kinds[open] == PARSE_KIND_L_PAREN ? parser->tree.parents[open] : BUSTER_CHECK_NONE;
            TypeId type = close > open && close < end ? input->queries[close - input->first] : 0;
            const bool cast = !query && close > open && close < end && input->type_begin[close - input->first] != BUSTER_CHECK_NONE;
            if (query && type == 0 && close > open + 1 && close < input->end && check_constant_raw_type_start(input, open + 1))
            {
                // A type-name query read here before its source-order pass: form it now, so that a variably modified
                // operand's bounds are evaluated rather than taken for a discarded zero-arity operand.
                type = check_constant_type(input, open + 1, close);
                if (type != 0)
                {
                    input->queries[close - input->first] = type;
                }
            }
            if (type != 0 || cast)
            {
                check_constant_raw_push(operators, &operator_count, (CheckConstantOperator)
                {
                    .op = query ? (parser->tokens.names[token] == C_NAME_SIZEOF ? CHECK_OP_SIZEOF : CHECK_OP_ALIGNOF) : CHECK_OP_CAST,
                    .type = type,
                    .token = token,
                    .precedence = 14,
                    .arity = query ? 0 : 1,
                    .abi_origin = query ? 0 : input->abi_origins[close - input->first],
                    .noderef = query ? NULL : check_input_noderef_at(reader->output, close),
                });
                if (query)
                {
                    valid = check_constant_raw_reduce(input, operators, &operator_count, values, proofs, ranges, &value_count);
                    operand = false;
                }
                token = close + 1;
            }
            else if (query)
            {
                check_constant_raw_push(operators, &operator_count, (CheckConstantOperator)
                {
                    .op = parser->tokens.names[token] == C_NAME_SIZEOF ? CHECK_OP_SIZEOF : CHECK_OP_ALIGNOF,
                    .token = token,
                    .precedence = 14,
                    .arity = 1,
                });
                token += 1;
            }
            else
            {
                const uint8_t marker = operator_count != 0 && operators[operator_count - 1].builtin != CBUILTIN_NONE &&
                                       operators[operator_count - 1].token + 1 == token ? 3 : 1;
                check_constant_raw_push(operators, &operator_count, (CheckConstantOperator){ .token = token, .marker = marker });
                token += 1;
            }
        }
        else if (kind == PARSE_KIND_R_PAREN)
        {
            valid = !operand || (operator_count >= 2 && operators[operator_count - 1].marker == 3 &&
                    operators[operator_count - 2].arity == (operators[operator_count - 2].op == CHECK_OP_CALL ? 1u : 0u));
            while (valid && operator_count != 0 && operators[operator_count - 1].marker == 0)
            {
                valid = check_constant_raw_reduce(input, operators, &operator_count, values, proofs, ranges, &value_count);
            }
            const uint8_t marker = operator_count != 0 ? operators[operator_count - 1].marker : 0;
            valid &= marker == 1 || marker == 3;
            operator_count -= valid;
            if (valid && marker == 3)
            {
                valid = check_constant_raw_reduce(input, operators, &operator_count, values, proofs, ranges, &value_count);
            }
            operand = false;
            token += 1;
        }
        else if (!operand && comma_scope == 3)
        {
            while (valid && operator_count != 0 && operators[operator_count - 1].marker == 0)
            {
                valid = check_constant_raw_reduce(input, operators, &operator_count, values, proofs, ranges, &value_count);
            }
            const bool destination = operator_count >= 2 && (operators[operator_count - 2].builtin == CBUILTIN_CONVERTVECTOR ||
                                                             operators[operator_count - 2].builtin == CBUILTIN_VA_ARG);
            operand = !destination;
            token = destination ? parser->tree.parents[operators[operator_count - 1].token] : token + 1;
        }
        else if (!operand && kind == PARSE_KIND_QUESTION)
        {
            while (valid && operator_count != 0 && operators[operator_count - 1].marker == 0 && operators[operator_count - 1].precedence > 3)
            {
                valid = check_constant_raw_reduce(input, operators, &operator_count, values, proofs, ranges, &value_count);
            }
            check_constant_raw_push(operators, &operator_count, (CheckConstantOperator)
            {
                .op = CHECK_OP_CONDITIONAL,
                .token = token,
                .precedence = 3,
                .arity = 3,
                .marker = 2,
            });
            operand = true;
            token += 1;
        }
        else if (kind == PARSE_KIND_COLON)
        {
            if (operand)
            {
                valid = value_count != 0 && operator_count != 0 && operators[operator_count - 1].marker == 2;
                if (valid)
                {
                    values[value_count] = values[value_count - 1];
                    if (proofs != 0)
                    {
                        proofs[value_count] = proofs[value_count - 1];
                    }
                    ranges[value_count] = ranges[value_count - 1];
                    value_count += 1;
                }
            }
            while (valid && operator_count != 0 && operators[operator_count - 1].marker == 0)
            {
                valid = check_constant_raw_reduce(input, operators, &operator_count, values, proofs, ranges, &value_count);
            }
            valid &= operator_count != 0 && operators[operator_count - 1].marker == 2;
            if (valid)
            {
                operators[operator_count - 1].marker = 0;
            }
            operand = true;
            token += 1;
        }
        else
        {
            CheckOp op = CHECK_OP_COUNT;
            if (operand)
            {
                switch (kind)
                {
                    case PARSE_KIND_PLUS: op = CHECK_OP_POSITIVE; break;
                    case PARSE_KIND_MINUS: op = CHECK_OP_NEGATIVE; break;
                    case PARSE_KIND_EXCLAIM: op = CHECK_OP_NOT; break;
                    case PARSE_KIND_TILDE: op = CHECK_OP_BIT_NOT; break;
                    case PARSE_KIND_AMP: op = CHECK_OP_ADDRESS; break;
                    case PARSE_KIND_STAR: op = CHECK_OP_DEREFERENCE; break;
                    case PARSE_KIND_EXTENSION: op = CHECK_OP_SELECT; break;
                    case PARSE_KIND_REAL_IMAG:
                        op = parser->tokens.names[token] == C_NAME_GNU_IMAG || parser->tokens.names[token] == C_NAME_GNU_IMAG2 ? CHECK_OP_IMAGINARY : CHECK_OP_REAL;
                        break;
                    default: break;
                }
            }
            else
            {
                op = check_input_binary(kind);
            }
            const uint8_t precedence = operand ? 14 : check_constant_precedence(op);
            valid = op != CHECK_OP_COUNT && precedence != 0;
            const bool right = operand || precedence == 2;
            while (valid && operator_count != 0 && operators[operator_count - 1].marker == 0 &&
                   (operators[operator_count - 1].precedence > precedence || (!right && operators[operator_count - 1].precedence == precedence)))
            {
                valid = check_constant_raw_reduce(input, operators, &operator_count, values, proofs, ranges, &value_count);
            }
            if (valid)
            {
                check_constant_raw_push(operators, &operator_count, (CheckConstantOperator)
                {
                    .op = op,
                    .token = token,
                    .precedence = precedence,
                    .arity = operand ? 1 : 2,
                    .conditional_comma = comma_scope == 2,
                });
            }
            operand = true;
            token += 1;
        }
        if (!valid && input->failed_token != NULL)
        {
            *input->failed_token = current;
        }
    }
    valid &= !operand;
    while (valid && operator_count != 0)
    {
        valid = check_constant_raw_reduce(input, operators, &operator_count, values, proofs, ranges, &value_count);
    }
    valid &= value_count == 1;
    if (valid)
    {
        input->values[first - input->first] = values[0];
        input->abi_origins[first - input->first] = input->abi_origins[ranges[0].first - input->first];
        check_input_noderef_set(reader->output, first, ranges[0].noderef);
        if (input->proof_values != 0)
        {
            input->proof_values[first - input->first] = proofs[0];
        }
        input->present[first - input->first] = true;
    }
    arena_pop_to(reader->scratch, mark);
    return valid;
}

static bool check_constant_raw_type_start(CheckConstantInput* input, uint32_t token)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const uint8_t kind = parser->tokens.kinds[token];
    bool type = kind == PARSE_KIND_TYPE || kind == PARSE_KIND_QUALIFIER || kind == PARSE_KIND_STRUCT || kind == PARSE_KIND_ENUM ||
                kind == PARSE_KIND_TYPEOF || kind == PARSE_KIND_ATOMIC;
    if (kind == PARSE_KIND_IDENTIFIER)
    {
        const bool scoped = input->scoped_names && reader->declared_types[token] != 0;
        const uint32_t handle = input->cached || scoped ? 0 : check_input_attribute_binding(reader, token);
        const uint32_t declaration = reader->output->declarations[token];
        type = input->cached || scoped ? declaration < parser->tokens.count && reader->declaration_kinds[declaration] == C_BINDING_TYPEDEF :
               handle != 0 && reader->bindings.kind[handle - 1] == C_BINDING_TYPEDEF;
    }
    return type;
}

// A raw `(` in a type name holds a parameter list when what it holds starts as a parameter declaration may, as
// check_constant_specifiers reads one: nothing, `...`, or specifiers after any attributes, `register` among them.
static bool check_constant_raw_parameters(CheckConstantInput* input, uint32_t open, uint32_t close)
{
    const Parser* parser = input->reader->parser;
    const uint32_t first = check_input_skip_attributes(parser, open + 1, close);
    const uint8_t kind = first < close ? parser->tokens.kinds[first] : PARSE_KIND_R_PAREN;
    return first >= close || kind == PARSE_KIND_ELLIPSIS || (kind == PARSE_KIND_STORAGE && parser->tokens.names[first] == C_NAME_REGISTER) ||
           check_constant_raw_type_start(input, first);
}

static bool check_constant_bind_ordinary(CheckInputReader* reader, uint32_t token, uint32_t handle)
{
    const uint32_t name = reader->parser->tokens.names[token];
    const uint32_t declaration = reader->bindings.declaration[handle - 1];
    reader->output->declarations[token] = declaration;
    reader->declared_types[token] = reader->declared_types[declaration];
    if (reader->output->overload_heads != 0)
    {
        reader->output->overload_heads[token] = reader->output->overload_heads[declaration];
    }
    if (reader->output->symbol_pragmas != NULL)
    {
        check_input_symbol_overload_use(reader, token, declaration);
    }
    const bool valid = c_bindings_use(&reader->bindings, C_BINDING_ORDINARY, name, token, check_input_use_point(reader, token)) != 0;
    reader->output->resource |= !valid;
    return valid;
}

static bool check_constant_raw_bind(CheckConstantInput* input, bool type_name)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    bool valid = true;
    if (type_name)
    {
        check_constant_mark_type(input, input->first, input->end);
    }
    for (uint32_t token = input->bind_cursor; valid && token < input->end; token += 1)
    {
        const uint8_t kind = parser->tokens.kinds[token];
        const uint32_t index = token - input->first;
        valid = check_constant_tag_finish(input, token);
        if (input->pending_tag != BUSTER_CHECK_NONE)
        {
            input->bind_cursor = token;
            break;
        }
        valid = valid && check_constant_prototype_close(input, token);
        if (!valid || input->attribute_syntax[index])
        {
            continue;
        }
        const uint32_t completed = check_constant_completed_tag(input, token);
        if (completed != token)
        {
            token = completed - 1;
            continue;
        }
        if (input->syntax[index] && check_input_attribute_starts(parser, token, input->end))
        {
            uint32_t after = token;
            // Inside a proven type range the raw tokens do not carry the full parser's type-specifier roles.
            // A list immediately after a builtin or typedef specifier belongs to that type.
            uint32_t prefix = token;
            // Each qualifier run belongs to at most one list sequence, consumed together below.
            while (kind == PARSE_KIND_L_SQUARE && prefix > input->first && parser->tokens.kinds[prefix - 1] == PARSE_KIND_QUALIFIER)
            {
                prefix -= 1;
            }
            const uint8_t prior = prefix > input->first ? parser->tokens.kinds[prefix - 1] : PARSE_KIND_END;
            const bool type_specifiers = kind == PARSE_KIND_L_SQUARE && (prior == PARSE_KIND_TYPE ||
                                         (prior == PARSE_KIND_IDENTIFIER && check_constant_raw_type_start(input, prefix - 1)));
            valid = check_constant_attribute_prepare(input, token, &after, type_specifiers);
            if (valid)
            {
                input->attribute_starts[index]->publish = false;
            }
        }
        if (kind == PARSE_KIND_L_PAREN && token > input->first && parser->tokens.names[token - 1] == C_NAME_BUILTIN_AVAILABLE &&
            parser->tokens.kinds[token - 1] == PARSE_KIND_TYPE_ARGUMENT)
        {
            // __builtin_available's specs (#148), which name nothing: syntax, up to the call's `)`, which takes no operand.
            const uint32_t close = parser->tree.parents[token];
            valid = close > token && close < input->end;
            if (valid)
            {
                input->syntax[index - 1] = true;
                for (uint32_t item = token; item < close; item += 1)
                {
                    input->syntax[item - input->first] = true;
                }
                check_input_rare_claim(reader, &reader->builtins[close]);
                reader->builtins[close] = CBUILTIN_AVAILABLE;
                check_input_availability_warning(reader, token - 1, close);
                token = close - 1;
            }
            continue;
        }
        if (kind == PARSE_KIND_L_PAREN)
        {
            const uint32_t close = parser->tree.parents[token];
            valid = close > token && close < input->end;
            // A list in a type name, as check_constant_type reads a raw `(`.
            const bool prototype = valid && input->syntax[index] && token > input->first && parser->tokens.kinds[token - 1] != PARSE_KIND_TYPEOF &&
                                   parser->tokens.kinds[token - 1] != PARSE_KIND_ATOMIC && check_constant_raw_parameters(input, token, close);
            if (prototype)
            {
                check_constant_prototype_open(input, token);
            }
            if (valid && token > input->first && (parser->tokens.names[token - 1] == C_NAME_BUILTIN_CONVERTVECTOR || parser->tokens.names[token - 1] == C_NAME_BUILTIN_BIT_CAST ||
                                                  parser->tokens.names[token - 1] == C_NAME_BUILTIN_VA_ARG))
            {
                const uint32_t keyword = parser->tokens.names[token - 1];
                valid = check_constant_type_builtin_prepare(input, token, keyword == C_NAME_BUILTIN_BIT_CAST ? CBUILTIN_BIT_CAST :
                                                                         keyword == C_NAME_BUILTIN_VA_ARG ? CBUILTIN_VA_ARG : CBUILTIN_CONVERTVECTOR);
            }
            else if (valid && token + 1 < close && check_constant_raw_type_start(input, token + 1))
            {
                input->type_begin[close - input->first] = token + 1;
                check_constant_mark_type(input, token + 1, close);
            }
            else if (valid && token > input->first && parser->tokens.kinds[token - 1] == PARSE_KIND_TYPEOF)
            {
                for (uint32_t item = token + 1; item < close; item += 1)
                {
                    input->syntax[item - input->first] = false;
                }
            }
        }
        if (valid && input->syntax[index] && (kind == PARSE_KIND_STRUCT || kind == PARSE_KIND_ENUM))
        {
            valid = check_constant_tag_prepare(input, token);
        }
        else if (valid && kind == PARSE_KIND_IDENTIFIER && (token == input->first ||
                 (parser->tokens.kinds[token - 1] != PARSE_KIND_STRUCT && parser->tokens.kinds[token - 1] != PARSE_KIND_ENUM)))
        {
            const uint32_t name = parser->tokens.names[token];
            const uint32_t ordered = check_input_ordered_attribute_binding(reader, token);
            const bool scoped = ordered != BUSTER_CHECK_NONE || (input->scoped_names && reader->declared_types[token] != 0);
            const uint32_t handle = ordered != BUSTER_CHECK_NONE ? ordered : input->cached || scoped ? 0 : check_input_library_binding(reader, name, token);
            const bool type = handle != 0 && reader->bindings.kind[handle - 1] == C_BINDING_TYPEDEF;
            const uint16_t builtin = !input->syntax[index] ? check_constant_integer_builtin(input, token, handle) : CBUILTIN_NONE;
            const bool invoke = !input->syntax[index] && builtin == CBUILTIN_NONE && check_constant_invoke(input, token, handle);
            const TypeId intrinsic = !input->syntax[index] && builtin == CBUILTIN_NONE && !invoke ? check_constant_intrinsic_type(input, token, handle) : 0;
            if (builtin != CBUILTIN_NONE || invoke)
            {
                check_constant_callee_syntax(input, token);
            }
            else
            {
                valid = intrinsic != 0 || (input->cached || scoped ? reader->declared_types[token] != 0 || !input->syntax[index] :
                        handle != 0 ? type == (input->syntax[index] != 0) : !input->syntax[index]);
            }
            valid = valid && !(!input->cached && builtin == CBUILTIN_NONE && check_input_use_shadowed(reader, token, handle));
            if (valid && input->names != CHECK_CONSTANT_NAMES_NONE && handle == 0 && builtin == CBUILTIN_NONE && !invoke && intrinsic == 0 && !input->cached &&
                !scoped && !input->syntax[index] && parser->tree.roles[token] == PARSE_ROLE_OPERAND)
            {
                check_constant_name(input, token);
            }
            if (valid && !input->cached && builtin == CBUILTIN_NONE && handle != 0 && ordered == BUSTER_CHECK_NONE)
            {
                valid = check_constant_bind_ordinary(reader, token, handle);
            }
        }
        if (!valid && input->failed_token != NULL)
        {
            *input->failed_token = token;
        }
    }
    if (valid && input->pending_tag == BUSTER_CHECK_NONE)
    {
        input->bind_cursor = input->end;
        valid = check_constant_tag_finish(input, input->end);
    }
    return valid;
}

static bool check_constant_raw_prepare(CheckConstantInput* input)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    bool valid = true;
    for (uint32_t reverse = input->end; valid && reverse != input->first;)
    {
        const uint32_t token = --reverse;
        if (input->attribute_starts[token - input->first] != 0)
        {
            valid = check_constant_attribute_evaluate(input, input->attribute_starts[token - input->first]);
        }
        if (!valid || input->attribute_syntax[token - input->first])
        {
            continue;
        }
        if (parser->tokens.kinds[token] == PARSE_KIND_L_PAREN)
        {
            const uint32_t close = parser->tree.parents[token];
            const uint32_t first = input->type_begin[close - input->first];
            const uint32_t previous_kind = token > input->first ? parser->tokens.kinds[token - 1] : 0;
            const uint32_t name = token > input->first ? parser->tokens.names[token - 1] : 0;
            const bool specifier = previous_kind == PARSE_KIND_TYPEOF || previous_kind == PARSE_KIND_ATOMIC;
            const bool cast = !input->syntax[token - input->first] && !specifier && previous_kind != PARSE_KIND_SIZEOF &&
                              previous_kind != PARSE_KIND_IDENTIFIER && previous_kind != PARSE_KIND_TYPE_ARGUMENT &&
                              reader->builtins[close] == CBUILTIN_NONE;
            TypeId type = 0;
            if (first != BUSTER_CHECK_NONE)
            {
                const uint32_t type_end = reader->builtins[close] == CBUILTIN_BIT_CAST ? check_constant_punctuation(parser, first, close, PARSE_KIND_COMMA) : close;
                for (uint32_t item = first; valid && item < type_end; item += 1)
                {
                    // (A C23 attribute list's `[[` is no bound, #2293: check_constant_type reads it.)
                    if (parser->tokens.kinds[item] == PARSE_KIND_L_SQUARE && item + 1 < type_end && parser->tokens.kinds[item + 1] == PARSE_KIND_L_SQUARE)
                    {
                        const uint32_t finish = parser->tree.parents[item];
                        item = finish > item && finish < type_end ? finish : item;
                    }
                    else if (parser->tokens.kinds[item] == PARSE_KIND_L_SQUARE)
                    {
                        const uint32_t finish = parser->tree.parents[item];
                        valid = finish > item && finish < type_end;
                        if (valid && item + 1 != finish)
                        {
                            valid = check_constant_raw_expression(input, item + 1, finish);
                        }
                        item = finish;
                    }
                }
                if (!cast)
                {
                    type = valid ? check_constant_type(input, first, type_end) : 0;
                    input->abi_origins[close - input->first] = reader->constant_abi_origin;
                    check_input_noderef_set(reader->output, close, reader->constant_noderef);
                    valid &= type != 0;
                }
            }
            else if (specifier)
            {
                valid = check_constant_raw_expression(input, token + 1, close);
                CheckValue value = valid ? input->values[token + 1 - input->first] : (CheckValue){ 0 };
                valid = valid && check_constant_resolve(input, &value, 0, &value);
                type = valid ? value.type : 0;
                input->abi_origins[close - input->first] = input->abi_origins[token + 1 - input->first];
                check_input_noderef_set(reader->output, close, check_input_noderef_at(reader->output, token + 1));
            }
            if (valid && specifier)
            {
                if (name == C_NAME_ATOMIC)
                {
                    type = check_input_type_result(reader, type_atomic(reader->types, type));
                    check_input_noderef_set(reader->output, close, check_input_noderef_wrap(reader, check_input_noderef_at(reader->output, close)));
                }
                else if (name == C_NAME_BITINT || name == C_NAME_EXTINT)
                {
                    if (name == C_NAME_EXTINT)
                    {
                        check_input_extint_deprecated(reader, token - 1);
                    }
                    const CheckValue* value = &input->values[token + 1 - input->first];
                    int64_t width = 0;
                    valid = first == BUSTER_CHECK_NONE && check_input_integer_constant(reader, value) &&
                            check_action_i64(reader->types, value, &width) && width > 0 && width <= UINT32_MAX;
                    type = valid ? check_input_type_result(reader, type_bit_int(reader->types, (uint32_t)width, true)) : 0;
                    if (valid)
                    {
                        check_input_constant_warning(reader, token + 1, close, value, true);
                    }
                }
                else if (name == C_NAME_TYPEOF_UNQUAL || name == C_NAME_GNU_TYPEOF_UNQUAL || name == C_NAME_GNU_TYPEOF_UNQUAL2)
                {
                    type = type_unqualified(type);
                    // Its extended qualifiers too (#1447, clang's getUnqualifiedType).
                    type = type != 0 && type_object_qualifiers(reader->types, type) != 0 ?
                           check_input_type_result(reader, type_unextend(reader->types, type, BUSTER_TYPE_SPACE_MASK | BUSTER_TYPE_GC_MASK)) : type;
                    if (type_kind(reader->types, type) == BUSTER_TYPE_KIND_ATOMIC)
                    {
                        check_input_noderef_set(reader->output, close, check_input_noderef_base(check_input_noderef_at(reader->output, close)));
                    }
                    type = type_kind(reader->types, type) == BUSTER_TYPE_KIND_ATOMIC ? type_element(reader->types, type) : type;
                }
                valid &= type != 0;
                if (valid && first == BUSTER_CHECK_NONE && name != C_NAME_BITINT && name != C_NAME_EXTINT)
                {
                    check_input_warning_suppress(reader, token + 1, close, check_constant_unevaluated_warnings());
                }
            }
            input->queries[close - input->first] = type;
        }
    }
    return valid;
}

// (check_constant_input_initialize sets these columns of a new reading by two fills of its block: one that sets another
// here sets it there too.)
static void check_constant_values_reset(CheckConstantInput* input)
{
    const uint32_t count = input->end - input->first;
    memset(input->present, 0, count);
    memset(input->first_value, 0xff, (uint64_t)count * sizeof(uint32_t));
    memset(input->last_value, 0xff, (uint64_t)count * sizeof(uint32_t));
    memset(input->next_value, 0xff, (uint64_t)count * sizeof(uint32_t));
    memset(input->warning_begin, 0xff, (uint64_t)count * sizeof(uint32_t));
    memset(input->queries, 0, (uint64_t)count * sizeof(TypeId));
    memset(input->abi_origins, 0, count);
    if (input->proof_values != 0)
    {
        memset(input->proof_values, 0, (uint64_t)count * sizeof(CheckValue));
    }
}

static bool check_constant_proof_keyword(const CheckConstantInput* input, uint32_t token)
{
    const CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    bool query = token + 1 < input->end && parser->tokens.kinds[token] == PARSE_KIND_IDENTIFIER && parser->tokens.kinds[token + 1] == PARSE_KIND_L_PAREN;
    if (query)
    {
        const uint32_t identifier = parser->tokens.names[token];
        const InternSpan span = reader->pp->table->spans[identifier];
        const char* spelling = (const char*)reader->pp->table->records + span.offset;
        query = cbuiltin_resolve(spelling, span.length) == CBUILTIN_CONSTANT_P;
    }
    return query;
}

static bool check_constant_proof_initialize(CheckConstantInput* input)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const uint32_t count = input->end - input->first;
    bool needed = false;
    for (uint32_t token = input->first; !needed && token + 1 < input->end; token += 1)
    {
        needed = check_constant_proof_keyword(input, token);
    }
    bool valid = true;
    if (needed)
    {
        input->proof_values = BUSTER_ARENA_PUSH_ARRAY(reader->scratch, CheckValue, count);
        input->proof_active = BUSTER_ARENA_PUSH_ARRAY(reader->scratch, uint8_t, count);
        const uint64_t mark = reader->scratch->length;
        uint32_t* ends = BUSTER_ARENA_PUSH_ARRAY(reader->scratch, uint32_t, count);
        valid = input->proof_values != 0 && input->proof_active != 0 && ends != 0;
        reader->output->resource |= !valid;
        uint32_t depth = 0;
        for (uint32_t token = input->first; valid && token < input->end; token += 1)
        {
            while (depth != 0 && token >= ends[depth - 1])
            {
                depth -= 1;
            }
            input->proof_active[token - input->first] = depth != 0;
            if (check_constant_proof_keyword(input, token))
            {
                const uint32_t close = parser->tree.parents[token + 1];
                if (close > token + 1 && close < input->end)
                {
                    ends[depth++] = close;
                }
            }
        }
        arena_pop_to(reader->scratch, mark);
    }
    return valid;
}

// A column of `bytes` placed in a reading's block of `*size` bytes so far, at the next 16 bytes: its offset; *size grows to
// its end.
static inline __attribute__((always_inline)) uint64_t check_constant_column(uint64_t* size, uint64_t bytes)
{
    const uint64_t offset = (*size + 15) & ~(uint64_t)15;
    *size = offset + bytes;
    return offset;
}

// These operands need source-order name binding and the existing arithmetic reducer. A type query or an
// independently bound call uses the existing raw reader's type and call preparation instead.
static bool check_constant_raw_arithmetic_token(uint8_t kind, bool call)
{
    const CheckOp op = check_input_binary(kind);
    return !call && (kind == PARSE_KIND_NUMBER || kind == PARSE_KIND_CHARACTER || kind == PARSE_KIND_IDENTIFIER || kind == PARSE_KIND_STRING ||
                     kind == PARSE_KIND_L_PAREN || kind == PARSE_KIND_R_PAREN || kind == PARSE_KIND_EXCLAIM || kind == PARSE_KIND_TILDE ||
                     kind == PARSE_KIND_QUESTION || kind == PARSE_KIND_COLON || kind == PARSE_KIND_COMMA ||
                     (op >= CHECK_OP_ADD && op <= CHECK_OP_LOGICAL_OR));
}

static bool check_constant_input_initialize(CheckConstantInput* input, CheckInputReader* reader, uint32_t first, uint32_t end, bool cached, uint32_t* failed_token)
{
    const uint32_t count = end >= first ? end - first : 0;
    *input = (CheckConstantInput)
    {
        .reader = reader,
        .mark = reader->scratch->length,
        .first = first,
        .end = end,
        .bind_cursor = first,
        .pending_tag = BUSTER_CHECK_NONE,
        .failure = BUSTER_CHECK_NONE,
        .prototype_depth = reader->prototype_depth,
        .cached = cached,
        .failed_token = failed_token,
        .names = reader->constant_names,
        .diagnosed = reader->constant_failure,
        .evidence = { .token = BUSTER_CHECK_NONE, .callee = BUSTER_CHECK_NONE },
    };
    // A reading that this one starts (a member's bound in a tag it defines) sets its own.
    reader->constant_names = CHECK_CONSTANT_NAMES_NONE;
    reader->constant_failure = NULL;
    if (input->diagnosed != NULL)
    {
        *input->diagnosed = (CheckConstantFailure){ .token = BUSTER_CHECK_NONE, .callee = BUSTER_CHECK_NONE };
    }
    if (failed_token != 0)
    {
        *failed_token = BUSTER_CHECK_NONE;
    }
    bool valid = count != 0 && end <= reader->parser->tokens.count;
    // The columns, one entry a token (tag_finishes one more), in one push and two fills (#2694): sqlite3.c's 5,113 readings
    // average 1.8 tokens, where a push and a fill a column cost more than the reading. Each column starts on 16 bytes, as
    // its own push started it. Those that start all ones are one run of the block, then those that start zero; values and
    // tag_next start as the scratch left them, as before.
    const uint64_t words = (uint64_t)count * sizeof(uint32_t);
    uint64_t size = 0;
    const uint64_t first_value = check_constant_column(&size, words);
    const uint64_t last_value = check_constant_column(&size, words);
    const uint64_t next_value = check_constant_column(&size, words);
    const uint64_t warning_begin = check_constant_column(&size, words);
    const uint64_t type_begin = check_constant_column(&size, words);
    const uint64_t ones_end = size;
    const uint64_t present = check_constant_column(&size, count);
    const uint64_t queries = check_constant_column(&size, (uint64_t)count * sizeof(TypeId));
    const uint64_t abi_origins = check_constant_column(&size, count);
    const uint64_t syntax = check_constant_column(&size, count);
    const uint64_t statement_syntax = check_constant_column(&size, count);
    const uint64_t attribute_syntax = check_constant_column(&size, count);
    const uint64_t attribute_starts = check_constant_column(&size, (uint64_t)count * sizeof(CheckConstantAttributes*));
    const uint64_t attribute_ends = check_constant_column(&size, (uint64_t)count * sizeof(CheckConstantAttributes*));
    const uint64_t tag_finishes = check_constant_column(&size, words + sizeof(uint32_t));
    const uint64_t prototype_marks = check_constant_column(&size, words);
    const uint64_t zeros_end = size;
    const uint64_t values = check_constant_column(&size, (uint64_t)count * sizeof(CheckValue));
    const uint64_t tag_next = check_constant_column(&size, words);
    uint8_t* const block = valid ? arena_push(reader->scratch, size, 16) : NULL;
    valid &= block != NULL;
    if (valid)
    {
        input->first_value = (uint32_t*)(block + first_value);
        input->last_value = (uint32_t*)(block + last_value);
        input->next_value = (uint32_t*)(block + next_value);
        input->warning_begin = (uint32_t*)(block + warning_begin);
        input->type_begin = (uint32_t*)(block + type_begin);
        input->present = block + present;
        input->queries = (TypeId*)(block + queries);
        input->abi_origins = block + abi_origins;
        input->syntax = block + syntax;
        input->statement_syntax = block + statement_syntax;
        input->attribute_syntax = block + attribute_syntax;
        input->attribute_starts = (CheckConstantAttributes**)(block + attribute_starts);
        input->attribute_ends = (CheckConstantAttributes**)(block + attribute_ends);
        input->tag_finishes = (uint32_t*)(block + tag_finishes);
        input->prototype_marks = (uint32_t*)(block + prototype_marks);
        input->values = (CheckValue*)(block + values);
        input->tag_next = (uint32_t*)(block + tag_next);
    }
    valid = valid && check_constant_proof_initialize(input);
    reader->output->resource |= count != 0 && end <= reader->parser->tokens.count && !valid;
    if (valid)
    {
        // What check_constant_values_reset sets, and the columns it leaves alone: syntax, statement_syntax, type_begin,
        // attribute_syntax, attribute_starts, attribute_ends, tag_finishes and prototype_marks.
        memset(block, 0xff, ones_end);
        memset(block + present, 0, zeros_end - present);
        if (input->proof_values != 0)
        {
            memset(input->proof_values, 0, (uint64_t)count * sizeof(CheckValue));
        }
        const Parser* parser = reader->parser;
        uint32_t attribute_end = first;
        uint32_t attribute_depth = 0;
        bool raw_argument = false;
        bool needs_raw_binding = false;
        for (uint32_t token = first; token < end && !input->raw; token += 1)
        {
            const uint8_t kind = parser->tokens.kinds[token];
            const uint8_t role = parser->tree.roles[token];
            if (role == PARSE_ROLE_OPEN_ATTRIBUTE_LIST)
            {
                const uint32_t close = parser->tree.parents[token];
                if (close > token && close < end)
                {
                    attribute_end = close;
                    attribute_depth = (uint32_t)parser->tree.depths[token] + 1;
                }
            }
            // Names, namespace separators and argument openers are at the list's item depth, including when
            // several items are joined by commas. Actual argument tokens have their own depth.
            const bool list = token < attribute_end;
            const bool attribute_head = list && parser->tree.depths[token] == attribute_depth;
            // A prototype's `...`, which the parser reads as its list's last operand, ends a type name's parameter list
            // the parser structured (`sizeof(int (*)(int, ...))`, #3744): no raw token.
            const bool variadic = kind == PARSE_KIND_ELLIPSIS && token + 1 < end && parser->tree.roles[token + 1] == PARSE_ROLE_CLOSE_FUNCTION;
            const bool call = token > first && kind == PARSE_KIND_L_PAREN && check_input_attribute_call_open(parser, token);
            const bool raw = call || (role == PARSE_ROLE_OPERAND && kind != PARSE_KIND_NUMBER && kind != PARSE_KIND_CHARACTER &&
                                      kind != PARSE_KIND_STRING && kind != PARSE_KIND_IDENTIFIER && kind != PARSE_KIND_DEFAULT && !variadic);
            if (list && parser->tree.depths[token] > attribute_depth)
            {
                raw_argument |= raw;
                needs_raw_binding |= !check_constant_raw_arithmetic_token(kind, call);
            }
            else
            {
                input->raw |= !attribute_head && raw;
            }
        }
        input->raw |= raw_argument && needs_raw_binding;
        input->raw_attribute_arguments = raw_argument && !input->raw;
    }
    return valid;
}

// The operand reader proves the enclosing type and locates its first attribute list. Only the specifier prefix
// is needed to form the base that each of those lists will qualify.
static TypeId check_input_constant_attribute_base(CheckInputReader* reader, uint32_t first, uint32_t end)
{
    const uint64_t mark = reader->scratch->length;
    const uint8_t names = reader->constant_names;
    CheckConstantFailure* const failure = reader->constant_failure;
    const uint8_t abi = reader->constant_abi_origin;
    const CheckNoderefType* const noderef = reader->constant_noderef;
    const Parser* parser = reader->parser;
    CheckConstantInput input;
    reader->constant_failure = NULL;
    bool valid = check_constant_input_initialize(&input, reader, first, end, false, NULL);
    input.raw = true;
    for (uint32_t token = first; valid && token < end; token += 1)
    {
        const uint8_t kind = parser->tokens.kinds[token];
        if (kind == PARSE_KIND_STRUCT || kind == PARSE_KIND_ENUM)
        {
            const uint32_t past = check_input_memo_get(reader, reader->tag_ends, token);
            valid = past > token && past <= end;
            token = valid ? past - 1 : token;
        }
        else if (kind == PARSE_KIND_IDENTIFIER)
        {
            const uint32_t handle = c_bindings_lookup(&reader->bindings, C_BINDING_ORDINARY, parser->tokens.names[token]);
            valid = handle != 0 && reader->bindings.kind[handle - 1] == C_BINDING_TYPEDEF &&
                    check_constant_bind_ordinary(reader, token, handle);
        }
    }
    const TypeId result = valid ? check_constant_type(&input, first, end) : 0;
    reader->constant_names = names;
    reader->constant_failure = failure;
    reader->constant_abi_origin = abi;
    reader->constant_noderef = noderef;
    arena_pop_to(reader->scratch, mark);
    return result;
}

// Evaluate the already parsed leaf attribute without re-entering the attribute reader. An invalid effect leaves
// the previous type available to the following attributes and to the enclosing expression.
static TypeId check_input_constant_attribute_type(CheckInputReader* reader, CheckInputAttribute* attribute, TypeId type, uint32_t completion)
{
    const uint64_t mark = reader->scratch->length;
    const uint8_t names = reader->constant_names;
    CheckConstantFailure* const failure = reader->constant_failure;
    const uint8_t abi = reader->constant_abi_origin;
    const CheckNoderefType* const noderef = reader->constant_noderef;
    const uint32_t first = attribute->argument_first;
    const uint32_t end = attribute->argument_end;
    const Parser* parser = reader->parser;
    CheckConstantAttributes job = { .parsed = { .records = attribute, .count = 1, .capacity = 1 } };
    const uint32_t before = reader->output->report_count;
    const uint32_t warnings = reader->warning_events.count;
    bool valid = true;
    if (attribute->schema == CHECK_ATTRIBUTE_INTEGER)
    {
        CheckConstantInput input;
        reader->constant_failure = NULL;
        valid = check_constant_input_initialize(&input, reader, first, end, false, NULL);
        input.raw = true;
        for (uint32_t token = first; valid && token < end; token += 1)
        {
            if (parser->tokens.kinds[token] == PARSE_KIND_IDENTIFIER)
            {
                const uint32_t handle = c_bindings_lookup(&reader->bindings, C_BINDING_ORDINARY, parser->tokens.names[token]);
                valid = handle != 0 ? reader->bindings.kind[handle - 1] != C_BINDING_TYPEDEF && check_constant_bind_ordinary(reader, token, handle) :
                        reader->declared_types[token] != 0;
            }
        }
        valid = valid && check_constant_attribute_evaluate(&input, &job);
    }
    TypeId result = 0;
    if (valid && attribute->ignored)
    {
        check_input_attribute_named_event(reader, attribute, CHECK_WARNING_ID_IGNORED_ATTRIBUTES, CHECK_WARNING_EVENT_ATTRIBUTE_IGNORED);
    }
    else if (valid)
    {
        result = check_input_attribute_type(reader, &job.parsed, type, false, false, false);
    }
    for (uint32_t index = before; index < reader->output->report_count; index += 1)
    {
        CheckInputReport* report = reader->output->reports + index;
        const CheckInputMessage message = report->message;
        report->completion = completion;
        report->suborder = (uint64_t)attribute->first + 1;
        if (message == CHECK_INPUT_ADDRESS_SPACE_CONSTANT || message == CHECK_INPUT_ADDRESS_SPACE_NEGATIVE ||
            message == CHECK_INPUT_ADDRESS_SPACE_TOO_HIGH ||
            (message == CHECK_INPUT_ATTRIBUTE_ARGUMENT && (report->detail == CHECK_ARGUMENT_ZERO_VECTOR || report->detail == CHECK_ARGUMENT_EXT_VECTOR_INTEGER)))
        {
            report->attribute_argument_range = (CheckInputTokenRange){ first, end };
        }
    }
    for (uint32_t index = warnings; index < reader->warning_events.count; index += 1)
    {
        CheckWarningEvent* event = reader->warning_events.events + index;
        event->completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN;
        event->completion = completion;
        event->suborder = (uint64_t)attribute->first + 1;
    }
    (void)check_input_recover_reports(reader, before);
    reader->constant_names = names;
    reader->constant_failure = failure;
    reader->constant_abi_origin = abi;
    reader->constant_noderef = noderef;
    arena_pop_to(reader->scratch, mark);
    return result != 0 ? result : type;
}

// The attribute reader has bounded this type and finished lookup in its flat array bound expressions.
// The ordinary constant expression and type reducers can read that proof without entering attribute or tag binding.
static bool check_input_constant_array_type_operand(CheckInputReader* reader, const CheckInputAttribute* attribute, uint32_t open,
                                                    uint32_t close, bool query)
{
    const uint64_t mark = reader->scratch->length;
    const Parser* parser = reader->parser;
    const uint32_t first = open + 1;
    const uint8_t* kinds = parser->tokens.kinds;
    bool valid = true;
    for (uint32_t token = first; valid && token + 1 < close; token += 1)
    {
        valid = kinds[token] != PARSE_KIND_L_SQUARE || kinds[token + 1] != PARSE_KIND_L_SQUARE;
    }
    const uint8_t names = reader->constant_names;
    CheckConstantFailure* const failure = reader->constant_failure;
    const uint8_t abi = reader->constant_abi_origin;
    const CheckNoderefType* const noderef = reader->constant_noderef;
    const uint32_t warning_bound = reader->warning_bound_open;
    CheckConstantInput input;
    reader->constant_names = CHECK_CONSTANT_NAMES_NONE;
    reader->constant_failure = NULL;
    valid = valid && check_constant_input_initialize(&input, reader, first, close, false, NULL);
    if (valid)
    {
        input.raw = true;
        input.type_operand = attribute;
    }
    uint32_t base = first;
    while (valid && base < close && kinds[base] == PARSE_KIND_QUALIFIER)
    {
        base += 1;
    }
    if (valid && base < close && kinds[base] == PARSE_KIND_IDENTIFIER)
    {
        const uint32_t handle = c_bindings_lookup(&reader->bindings, C_BINDING_ORDINARY, parser->tokens.names[base]);
        valid = handle != 0 && reader->bindings.kind[handle - 1] == C_BINDING_TYPEDEF && check_constant_bind_ordinary(reader, base, handle);
    }
    for (uint32_t bracket = first; valid && bracket < close; bracket += 1)
    {
        if (kinds[bracket] == PARSE_KIND_L_SQUARE)
        {
            const uint32_t end = parser->tree.parents[bracket];
            for (uint32_t token = bracket + 1; valid && token < end; token += 1)
            {
                if (kinds[token] == PARSE_KIND_IDENTIFIER)
                {
                    const uint32_t handle = c_bindings_lookup(&reader->bindings, C_BINDING_ORDINARY, parser->tokens.names[token]);
                    valid = handle != 0 && reader->bindings.kind[handle - 1] != C_BINDING_TYPEDEF &&
                            check_constant_bind_ordinary(reader, token, handle);
                }
            }
            if (valid && end > bracket + 1)
            {
                reader->warning_bound_open = bracket;
                valid = check_constant_raw_expression(&input, bracket + 1, end);
                reader->warning_bound_open = warning_bound;
            }
            bracket = end;
        }
    }
    if (valid)
    {
        const uint32_t before = reader->output->report_count;
        const TypeId type = check_constant_type(&input, first, close);
        if (query && reader->output->report_count == before && type != 0 && parser->tokens.names[open - 1] == C_NAME_SIZEOF && !type_is_complete(reader->types, type))
        {
            check_constant_tag_array_report(&input, open - 1, CHECK_ARGUMENT_EXPRESSION_SIZEOF, type, close + 1, open);
        }
        else if (!query && reader->output->report_count == before && type_kind_is_array(type_kind(reader->types, type_strip_aligned(reader->types, type))))
        {
            check_constant_tag_array_report(&input, open, CHECK_ARGUMENT_EXPRESSION_ARRAY_CAST, type, 0, open);
            if (reader->output->report_count > before)
            {
                CheckInputReport* report = reader->output->reports + before;
                const uint32_t first_operand = close + 1;
                const uint32_t last_operand = kinds[first_operand] == PARSE_KIND_L_PAREN ? parser->tree.parents[first_operand] : first_operand;
                report->attribute_argument_range = (CheckInputTokenRange){ first_operand, last_operand + 1 };
                report->type_spelling = check_input_typedef_spelling(reader->output, parser, close);
            }
        }
    }
    reader->constant_names = names;
    reader->constant_failure = failure;
    reader->constant_abi_origin = abi;
    reader->constant_noderef = noderef;
    arena_pop_to(reader->scratch, mark);
    return valid;
}

// The source tag work stack owns these jobs. Binding yields after the tag's header, before any body token;
// completing that body and resuming this same input preserves all earlier expression identities and events.
static CheckConstantInput* check_input_constant_job(CheckInputReader* reader, uint32_t first, uint32_t end)
{
    const uint64_t mark = reader->scratch->length;
    CheckConstantInput* input = arena_push(reader->scratch, sizeof(CheckConstantInput), _Alignof(CheckConstantInput));
    reader->output->resource |= input == 0;
    const bool valid = input != 0 && check_constant_input_initialize(input, reader, first, end, false, &input->failure);
    if (valid)
    {
        input->mark = mark;
        input->deferred_tags = true;
        // A declarator's job keeps its own evidence, past the nested tags its caller reads between its steps.
        input->diagnosed = input->diagnosed == NULL && input->names != CHECK_CONSTANT_NAMES_NONE ? &input->evidence : input->diagnosed;
        if (!input->raw)
        {
            check_constant_source_regions(input);
        }
    }
    else
    {
        arena_pop_to(reader->scratch, mark);
        input = 0;
    }
    return input;
}

static bool check_constant_job_header(CheckConstantInput* input, uint32_t token)
{
    const uint32_t first = token + 1;
    const uint32_t end = input->bind_cursor;
    bool valid = first <= end && end < input->end;
    if (valid && first != end)
    {
        CheckConstantInput header = *input;
        const uint32_t offset = first - input->first;
        header.first = first;
        header.end = end;
#define BUSTER_CHECK_CONSTANT_SLICE(field) header.field += offset
        BUSTER_CHECK_CONSTANT_SLICE(values);
        BUSTER_CHECK_CONSTANT_SLICE(present);
        BUSTER_CHECK_CONSTANT_SLICE(syntax);
        BUSTER_CHECK_CONSTANT_SLICE(statement_syntax);
        BUSTER_CHECK_CONSTANT_SLICE(first_value);
        BUSTER_CHECK_CONSTANT_SLICE(last_value);
        BUSTER_CHECK_CONSTANT_SLICE(next_value);
        BUSTER_CHECK_CONSTANT_SLICE(type_begin);
        BUSTER_CHECK_CONSTANT_SLICE(warning_begin);
        BUSTER_CHECK_CONSTANT_SLICE(queries);
        BUSTER_CHECK_CONSTANT_SLICE(abi_origins);
        BUSTER_CHECK_CONSTANT_SLICE(attribute_syntax);
        BUSTER_CHECK_CONSTANT_SLICE(attribute_starts);
        BUSTER_CHECK_CONSTANT_SLICE(attribute_ends);
        BUSTER_CHECK_CONSTANT_SLICE(tag_finishes);
        BUSTER_CHECK_CONSTANT_SLICE(tag_next);
        BUSTER_CHECK_CONSTANT_SLICE(prototype_marks);
#undef BUSTER_CHECK_CONSTANT_SLICE
        if (header.proof_values != 0)
        {
            header.proof_values += offset;
            header.proof_active += offset;
        }
        check_constant_values_reset(&header);
        valid = header.raw ? check_constant_raw_prepare(&header) : check_constant_evaluate(&header);
    }
    return valid;
}

static bool check_input_constant_job_step(CheckConstantInput* input, CheckValue* value, uint32_t* nested_tag)
{
    bool valid = true;
    *nested_tag = BUSTER_CHECK_NONE;
    if (input->pending_tag != BUSTER_CHECK_NONE)
    {
        const uint32_t after = check_constant_completed_tag(input, input->pending_tag);
        valid = after > input->pending_tag;
        input->bind_cursor = after;
        input->pending_tag = BUSTER_CHECK_NONE;
    }
    valid = valid && (input->raw ? check_constant_raw_bind(input, false) : check_constant_bind(input, false));
    if (valid && input->pending_tag != BUSTER_CHECK_NONE)
    {
        valid = check_constant_job_header(input, input->pending_tag);
        *nested_tag = valid ? input->pending_tag : BUSTER_CHECK_NONE;
    }
    else if (valid)
    {
        check_constant_values_reset(input);
        valid = input->raw ? check_constant_raw_prepare(input) && check_constant_raw_expression(input, input->first, input->end) :
                            check_constant_evaluate(input);
        valid = valid && check_constant_range_value(input, input->first, input->end, value) && check_constant_resolve(input, value, 0, value) &&
                check_input_const_rvalue(input->reader, input->end, value);
    }
    // A job that waits for a definition keeps the depth of the lists open around it, at which its caller reads the
    // definition; one that ended, or failed, gives its own back.
    if (*nested_tag == BUSTER_CHECK_NONE)
    {
        input->reader->prototype_depth = input->prototype_depth;
    }
    return valid;
}

// Clang points at the operand whose value a nonconstant bit-field width needed. Follow the evaluated
// arithmetic through its recorded child values. A grouped lvalue is read at its opening parenthesis.
static uint32_t check_constant_width_location(const CheckConstantInput* input, uint32_t root)
{
    const CheckInputReader* reader = input->reader;
    uint32_t token = root;
    uint32_t location = input->first;
    while (token >= input->first && token < input->end)
    {
        const uint32_t index = token - input->first;
        location = input->warning_begin[index];
        const uint8_t role = reader->parser->tree.roles[token];
        const bool arithmetic = role == PARSE_ROLE_CLOSE_GROUP || role == PARSE_ROLE_CLOSE_CAST || role == PARSE_ROLE_PREFIX ||
                                (role >= PARSE_ROLE_MULTIPLICATIVE && role <= PARSE_ROLE_BITWISE_OR);
        uint32_t child = arithmetic && input->values[index].category != CHECK_LVALUE ? reader->first_child[token] : BUSTER_CHECK_NONE;
        while (child >= input->first && child < input->end &&
               (!input->present[child - input->first] || input->values[child - input->first].constant_kind == CHECK_CONSTANT_INTEGER))
        {
            child = reader->next_child[child];
        }
        token = child;
    }
    return location;
}

// What a reading of a range tells of reading each node inside it alone (check_input_fallthrough_leaf, #1844), by token
// from `first` to `end`: each one's state, BUSTER_CHECK_CONSTANT_NODE_*, and a typed one's value, as that reading gives
// them. Its caller owns the columns, which a reading fills where a state is still unknown (check_constant_nodes_record).
typedef struct CheckConstantNodes CheckConstantNodes;
struct CheckConstantNodes
{
    uint32_t first;
    uint32_t end;
    uint8_t* states;
    CheckValue* values;
};

#define BUSTER_CHECK_CONSTANT_NODE_UNKNOWN 0u
#define BUSTER_CHECK_CONSTANT_NODE_TYPED 1u
#define BUSTER_CHECK_CONSTANT_NODE_FAILED 2u

// Whether a statement expression's mark of its ignored token `token` (check_constant_source_regions) leaves a reading of
// a node that holds it as it is without the mark: a token of a cast's type name (whose `(` marks it a type's, as both
// readings bind it) that the binding takes as nothing but syntax, a type keyword, a qualifier, a `*`, a declarator's or
// a prototype's parenthesis, comma or `...`, or a typedef's name the reader declared, through such tokens alone up to
// the cast (`(void (* const)(V, ...))`, the casts of `({ (V)h(); })`): not a bound, a typeof, a tag or an attribute,
// which the binding reads.
static bool check_constant_region_inert(const CheckConstantInput* input, uint32_t token)
{
    const CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    uint32_t at = token;
    bool inert = true;
    bool walking = true;
    while (walking)
    {
        const uint8_t kind = parser->tokens.kinds[at];
        const uint8_t role = parser->tree.roles[at];
        const bool parenthesis = (kind == PARSE_KIND_L_PAREN || kind == PARSE_KIND_R_PAREN) &&
                                 (role == PARSE_ROLE_OPEN_GROUP || role == PARSE_ROLE_CLOSE_GROUP || role == PARSE_ROLE_OPEN_FUNCTION ||
                                  role == PARSE_ROLE_CLOSE_FUNCTION || role == PARSE_ROLE_OPEN_CALL || role == PARSE_ROLE_CLOSE_CALL);
        inert = parenthesis || kind == PARSE_KIND_TYPE || kind == PARSE_KIND_QUALIFIER || kind == PARSE_KIND_STAR || kind == PARSE_KIND_COMMA ||
                kind == PARSE_KIND_ELLIPSIS || (kind == PARSE_KIND_IDENTIFIER && role == PARSE_ROLE_SPECIFIER && reader->declared_types[at] != 0);
        at = inert ? parser->tree.parents[at] : at;
        walking = inert && at >= input->first && at < input->end && parser->tree.roles[at] != PARSE_ROLE_CLOSE_CAST;
    }
    const uint32_t open = inert && at >= input->first && at < input->end ? reader->first_child[at] : BUSTER_CHECK_NONE;
    return inert && open >= input->first && open < token && token < at && parser->tree.roles[open] == PARSE_ROLE_OPEN_CAST &&
           check_constant_type_start(parser, open + 1);
}

// What reading `input` (cached, not raw, its binding done) tells of reading each of its range's nodes alone, written to
// `nodes` where they know nothing of it yet: a node its evaluation gave a value is typed, as its own reading would give
// it, whose evaluation of its subtree in postorder is this one's part (every node of it evaluated before it); the node
// where its evaluation stopped (`stopped`, BUSTER_CHECK_NONE where it didn't) has failed, and so have those above it in
// the range, whose own readings evaluate it as this one does. A node is evaluated as alone where nothing the range
// gives it differs from what its own range does. That holds of the range's names' bindings, the casts' and queries'
// type names, the attributes and the compound literals inside the node, which its own binding marks as this one's
// does, and of its operations' contexts, at its own end, but not of these, kept apart:
// - a raw reading, which takes the whole range (`input->raw`), and a name of an overload set, whose address the range's
//   end resolves (check_constant_address): nothing is recorded;
// - a node inside a __builtin_constant_p's argument, which the range's proofs speculate on (`proof_active`, its own
//   token's, which a call that starts before the node covers, and one inside it can't): a node outside every such
//   argument, which holds whole the calls its subtree holds, gets the value it gets alone, its proofs aside;
// - a statement expression's tokens (check_constant_source_regions), which mark its ignored tokens as statements' syntax
//   and its declarations' names as declarations: a node inside one whose such token isn't also inside a statement
//   expression of its own (whose range doesn't mark it) is left unknown, the nodes from that token up to the innermost
//   statement expression around it, but for a token of a cast's type name the mark changes nothing of
//   (check_constant_region_inert);
// - and a node of an attribute's argument, whose evaluation is the attribute's.
static void check_constant_nodes_record(CheckConstantInput* input, uint32_t stopped, CheckConstantNodes* nodes)
{
    CheckInputReader* reader = input->reader;
    const Parser* parser = reader->parser;
    const uint32_t first = input->first;
    const uint32_t end = input->end;
    const uint32_t count = end - first;
    const uint32_t* heads = reader->output->overload_heads;
    bool recorded = input->cached && !input->raw && nodes->states != NULL && nodes->first <= first && end <= nodes->end;
    for (uint32_t token = first; recorded && heads != NULL && token < end; token += 1)
    {
        recorded = heads[token] == 0;
    }
    // The nodes a statement expression's tokens leave unknown, in the scratch above the reading's columns.
    bool regions = false;
    for (uint32_t token = first; recorded && !regions && token < end; token += 1)
    {
        regions = parser->tree.roles[token] == PARSE_ROLE_OPEN_GROUP && token + 1 < end && parser->tree.roles[token + 1] == PARSE_ROLE_OPEN_BLOCK &&
                  parser->tree.parents[token] < end;
    }
    uint8_t* unknown = regions ? BUSTER_ARENA_PUSH_ARRAY(reader->scratch, uint8_t, count) : NULL;
    recorded &= !regions || unknown != NULL;
    if (unknown != NULL)
    {
        memset(unknown, 0, count);
    }
    uint32_t region_end = first;
    for (uint32_t token = first; recorded && regions && token < end; token += 1)
    {
        if (parser->tree.roles[token] == PARSE_ROLE_OPEN_GROUP && token + 1 < end && parser->tree.roles[token + 1] == PARSE_ROLE_OPEN_BLOCK &&
            parser->tree.parents[token] < end)
        {
            const uint32_t after = parser->tree.parents[token] + 1;
            region_end = after > region_end ? after : region_end;
        }
        // check_constant_source_regions' marked tokens, those it changes.
        const bool marked = token < region_end &&
                            ((reader->ignored[token] && check_input_intrinsic_type(reader, token) == 0) ||
                             (parser->tokens.kinds[token] == PARSE_KIND_IDENTIFIER && reader->output->declarations[token] == token &&
                              check_sparse_get(reader->output->declaration_bodies, token) == reader->function_body));
        // Up to the innermost statement expression's `)` around it, or to a node an earlier token left unknown, whose nodes
        // above it up to that `)` it did too.
        uint32_t at = marked && !check_constant_region_inert(input, token) ? token : end;
        bool walking = at < end;
        while (walking)
        {
            const uint32_t open = reader->first_child[at];
            const bool expression = parser->tree.roles[at] == PARSE_ROLE_CLOSE_GROUP && open < at && parser->tree.roles[open] == PARSE_ROLE_OPEN_GROUP &&
                                    parser->tree.roles[open + 1] == PARSE_ROLE_OPEN_BLOCK;
            walking = !expression && unknown[at - first] == 0;
            unknown[at - first] = walking ? 1 : unknown[at - first];
            at = walking ? parser->tree.parents[at] : at;
            walking = walking && at >= first && at < end;
        }
    }
    for (uint32_t token = first; recorded && token < end; token += 1)
    {
        const uint32_t index = token - first;
        const uint32_t at = token - nodes->first;
        if (input->present[index] && !input->attribute_syntax[index] && (unknown == NULL || unknown[index] == 0) &&
            (input->proof_values == 0 || !input->proof_active[index]) &&
            nodes->states[at] == BUSTER_CHECK_CONSTANT_NODE_UNKNOWN)
        {
            nodes->states[at] = BUSTER_CHECK_CONSTANT_NODE_TYPED;
            nodes->values[at] = input->values[index];
        }
    }
    const bool failed = recorded && stopped >= first && stopped < end && input->attribute_ends[stopped - first] == 0 && !input->attribute_syntax[stopped - first];
    for (uint32_t at = stopped; failed && at >= first && at < end; at = parser->tree.parents[at])
    {
        if ((unknown == NULL || unknown[at - first] == 0) && (input->proof_values == 0 || !input->proof_active[at - first]) &&
            nodes->states[at - nodes->first] == BUSTER_CHECK_CONSTANT_NODE_UNKNOWN)
        {
            nodes->states[at - nodes->first] = BUSTER_CHECK_CONSTANT_NODE_FAILED;
        }
    }
}

// check_input_constant_read, which also tells `nodes`, where it isn't NULL, what this reading gives of reading each node
// of the range alone (check_constant_nodes_record).
static bool check_input_constant_read_nodes(CheckInputReader* reader, uint32_t first, uint32_t end, bool type_name, bool cached, bool scoped_names,
                                            CheckValue* value, TypeId* type, uint32_t* failed_token, CheckConstantFailure* diagnosed,
                                            CheckConstantNodes* nodes)
{
    const uint64_t mark = reader->scratch->length;
    CheckConstantInput input;
    reader->constant_abi_origin = 0;
    reader->constant_noderef = NULL;
    // Where its evaluation stopped, for `nodes`.
    uint32_t stopped = BUSTER_CHECK_NONE;
    uint32_t* const failed = failed_token != NULL ? failed_token : nodes != NULL ? &stopped : NULL;
    bool valid = check_constant_input_initialize(&input, reader, first, end, cached, failed);
    input.diagnosed = diagnosed != NULL ? diagnosed : input.diagnosed;
    input.scoped_names = scoped_names;
    input.query_calls = valid && type_name && reader->output->condition_declaration_count != 0;
    bool bound = false;
    if (valid)
    {
        if (input.raw)
        {
            valid = check_constant_raw_bind(&input, type_name) && check_constant_raw_prepare(&input) &&
                    (type_name || check_constant_raw_expression(&input, first, end));
        }
        else
        {
            check_constant_source_regions(&input);
            bound = check_constant_bind(&input, type_name);
            valid = bound && check_constant_evaluate(&input);
        }
    }
    if (nodes != NULL && bound && !type_name)
    {
        check_constant_nodes_record(&input, valid ? BUSTER_CHECK_NONE : *failed, nodes);
    }
    if (valid && type_name)
    {
        *type = check_constant_type(&input, first, end);
        valid = *type != 0;
    }
    else if (valid)
    {
        valid = check_constant_range_value(&input, first, end, value) && check_constant_resolve(&input, value, 0, value);
        const uint32_t root = valid ? check_constant_range_root(&input, first, end) : BUSTER_CHECK_NONE;
        if (input.diagnosed != NULL && input.diagnosed->diagnostic == CHECK_DIAG_NONE && !input.raw && root != BUSTER_CHECK_NONE &&
            value->constant_kind != CHECK_CONSTANT_INTEGER && end < reader->parser->tokens.count && reader->parser->tokens.kinds[end] == PARSE_KIND_SEMI &&
            check_constant_recovered_member(&input))
        {
            input.diagnosed->token = check_constant_width_location(&input, root);
        }
        reader->constant_abi_origin = root != BUSTER_CHECK_NONE ? input.abi_origins[root - first] : 0;
        reader->constant_noderef = check_input_noderef_at(reader->output, root);
    }
    reader->prototype_depth = input.prototype_depth;
    arena_pop_to(reader->scratch, mark);
    return valid;
}

static bool check_input_constant_read(CheckInputReader* reader, uint32_t first, uint32_t end, bool type_name, bool cached, bool scoped_names,
                                      CheckValue* value, TypeId* type, uint32_t* failed_token, CheckConstantFailure* diagnosed)
{
    return check_input_constant_read_nodes(reader, first, end, type_name, cached, scoped_names, value, type, failed_token, diagnosed, NULL);
}

static bool check_input_evaluate(CheckInputReader* reader, uint32_t first, uint32_t end, CheckValue* value)
{
    TypeId unused = 0;
    return check_input_constant_read(reader, first, end, false, false, false, value, &unused, 0, NULL);
}

static __attribute__((unused)) bool check_input_evaluate_cached(CheckInputReader* reader, uint32_t first, uint32_t end, CheckValue* value)
{
    TypeId unused = 0;
    return check_input_constant_read(reader, first, end, false, true, false, value, &unused, 0, NULL);
}

static __attribute__((unused)) bool check_input_evaluate_cached_at(CheckInputReader* reader, uint32_t first, uint32_t end, CheckValue* value, uint32_t* failed_token)
{
    TypeId unused = 0;
    return check_input_constant_read(reader, first, end, false, true, false, value, &unused, failed_token, NULL);
}

static bool check_input_constant_value(CheckInputReader* reader, uint32_t first, uint32_t end, int64_t* number, CheckValue* value)
{
    const bool valid = check_input_evaluate(reader, first, end, value) && check_input_const_rvalue(reader, end, value) && check_input_integer_constant(reader, value) &&
                       check_action_i64(reader->types, value, number);
    if (valid)
    {
        check_input_constant_warning(reader, first, end, value, true);
    }
    return valid;
}

static bool check_input_constant(CheckInputReader* reader, uint32_t first, uint32_t end, int64_t* number)
{
    CheckValue value = { 0 };
    return check_input_constant_value(reader, first, end, number, &value);
}

static bool check_input_constant_ice_value(CheckInputReader* reader, uint32_t first, uint32_t end, CheckValue* value, int64_t* number)
{
    const bool valid = check_input_const_rvalue(reader, end, value) && check_input_integer_attribute(reader, value) &&
                       check_action_i64(reader->types, value, number);
    if (valid)
    {
        check_input_constant_warning(reader, first, end, value, true);
    }
    return valid;
}

static __attribute__((unused)) bool check_input_constant_ice(CheckInputReader* reader, uint32_t first, uint32_t end, int64_t* number)
{
    CheckValue value = { 0 };
    return check_input_evaluate(reader, first, end, &value) && check_input_constant_ice_value(reader, first, end, &value, number);
}

// The alignment and offset keep the width of the deduced integer expression. Only the alignment needs a bit test.
static bool check_input_assume_aligned_constant(CheckInputReader* reader, uint32_t first, uint32_t end,
                                                bool alignment, bool* power, bool* too_large)
{
    CheckValue value = { 0 };
    uint32_t width = 0;
    bool is_signed = false;
    bool valid = check_input_evaluate(reader, first, end, &value) && check_input_const_rvalue(reader, end, &value) &&
                 check_input_integer_attribute(reader, &value) && value.constant_kind == CHECK_CONSTANT_INTEGER &&
                 value.fault == CHECK_FAULT_NONE;
    *power = true;
    *too_large = false;
    if (valid && alignment)
    {
        if (check_action_integer_type(reader->types, value.type, &width, &is_signed))
        {
            const unsigned __int128 bits = value.integer & check_action_mask(width);
            *power = bits != 0 && (bits & (bits - 1)) == 0;
            *too_large = bits > (UINT64_C(1) << BUSTER_TYPE_MAX_ALIGNMENT_LOG2) && !(is_signed && (bits >> (width - 1)) != 0);
        }
        else
        {
            bool negative = false;
            bool zero = false;
            uint32_t bits = 0;
            valid = check_wide_alignment_shape(reader->types, &value, &negative, &zero, &bits, power);
            *too_large = !negative && bits > BUSTER_TYPE_MAX_ALIGNMENT_LOG2 + 1;
        }
    }
    if (valid)
    {
        check_input_constant_warning(reader, first, end, &value, true);
    }
    return valid;
}

// An attribute's integer argument clang reads in 32 bits (#147, makeAttributeArgExpr's and checkUInt32Argument's): whether
// it is an integer constant expression, with its value (*number); and whether that needs more than 32 bits at its type's
// width (*wide, clang's isIntN(32)), *number then those bits as clang's err_ice_too_large prints them, unsigned (their
// low 64).
static __attribute__((unused)) bool check_input_constant_u32(CheckInputReader* reader, uint32_t first, uint32_t end, int64_t* number, bool* wide)
{
    CheckValue value = { 0 };
    uint32_t width = 0;
    bool is_signed = false;
    const bool valid = check_input_evaluate(reader, first, end, &value) && check_input_const_rvalue(reader, end, &value) && check_input_integer_attribute(reader, &value) &&
                       value.constant_kind == CHECK_CONSTANT_INTEGER && value.fault == CHECK_FAULT_NONE &&
                       check_action_integer_type(reader->types, value.type, &width, &is_signed);
    const unsigned __int128 bits = valid ? value.integer & check_action_mask(width) : 0;
    int64_t fitted = 0;
    *wide = (bits >> 32) != 0;
    *number = valid && !*wide && check_action_i64(reader->types, &value, &fitted) ? fitted : (int64_t)(uint64_t)bits;
    if (valid)
    {
        check_input_constant_warning(reader, first, end, &value, true);
    }
    return valid;
}

static __attribute__((unused)) TypeId check_input_constant_type(CheckInputReader* reader, uint32_t first, uint32_t end)
{
    CheckValue unused = { 0 };
    TypeId type = 0;
    const bool valid = check_input_constant_read(reader, first, end, true, false, false, &unused, &type, 0, NULL);
    return valid ? type : 0;
}
