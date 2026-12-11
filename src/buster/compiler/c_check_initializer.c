// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Source initializer lists to ordered, checked subobject writes. Include after c_checker.c and c_check_literals.c.
// Token spans are half open. check_init_walk uses explicit stacks and retains expression nodes for automatic
// storage; check_initializer_infer_array shares the same subobject cursor before expression checking. Final
// reference liveness lives in check_initializer_live, shared by symbol preparation and data emission.
// Output owns the parts. The two arenas must be disjoint; new allocation suffixes must not overlap input arrays.
// Live input prefixes in either stable-address arena are permitted. Failed calls publish no partial parts.
// The source entry point retains warning positions and omits excess-list tails; the direct entry point is strict.
#ifndef BUSTER_C_CHECK_INITIALIZER_INCLUDED
#define BUSTER_C_CHECK_INITIALIZER_INCLUDED

#include "c_check_noderef_types.c"

typedef struct CheckInitString CheckInitString;
struct CheckInitString
{
    // An ordinary literal's object is token + 1; string_ids maps every adjacent part to this record's index.
    uint32_t object;
    uint32_t token;
    TypeId type;
    const uint8_t* bytes;
    uint64_t byte_count;
    // Predefined function-name arrays have static bytes, but C does not treat them as string-literal syntax.
    bool predefined;
    // A UTF-8 literal (CheckStringLiteral.utf8), which the CFString builtins refuse as clang's isOrdinary does.
    bool utf8;
};

typedef enum CheckInitKind
{
    CHECK_INIT_VALUE,
    CHECK_INIT_BYTES,
    CHECK_INIT_CLEAR,
} CheckInitKind;

typedef enum CheckInitStatus
{
    CHECK_INIT_OK,
    CHECK_INIT_INVALID,
    CHECK_INIT_MEMBER,
    CHECK_INIT_CHECK_FAILED,
    CHECK_INIT_NON_CONSTANT,
    CHECK_INIT_UNSUPPORTED,
    CHECK_INIT_RESOURCE,
    // A designator of the wrong kind for its current object (#2202, clang's CheckDesignatedInitializer), whose type
    // failed_type keeps: an array designator of a non-array, and a field designator of a non-record.
    CHECK_INIT_ARRAY_DESIGNATOR,
    CHECK_INIT_FIELD_DESIGNATOR,
    // A designation in a scalar's or a vector's braced list (#2202, clang's err_designator_for_scalar_or_sizeless_init), at
    // the list's `{`, failed_type the list's type.
    CHECK_INIT_NON_AGGREGATE_DESIGNATOR,
    // An atomic object cannot take a braced initializer, including a compound literal's (#2441): at its `{`, with
    // failed_type the atomic type and failed_offset its subobject's bit offset.
    CHECK_INIT_ATOMIC_BRACES,
    CHECK_INIT_BLOCK_EXTERN,
} CheckInitStatus;

// Diagnostic-only failures retain source identity and subobject placement after the strict plan is discarded.
typedef struct CheckInitFailure CheckInitFailure;
struct CheckInitFailure
{
    CheckInitStatus status;
    TypeId failed_type;
    TypeId recovered_type;
    uint32_t failed_source;
    uint64_t failed_offset;
    uint32_t failed_declaration;
    uint32_t token;
    uint32_t completion;
    uint32_t expression_begin;
    uint32_t expression_end;
};

typedef struct CheckInitFailureSink CheckInitFailureSink;
struct CheckInitFailureSink
{
    CheckInitFailure* failures;
    uint32_t count;
    uint32_t capacity;
    uint32_t declaration;
    uint32_t completion;
    // One report per source conversion, including GNU range repetitions and repeated compound-literal walks.
    uint8_t* seen;
    uint32_t token_count;
    // Rejected declarations retain the completion of every source value, including accepted siblings, for commas.
    uint32_t* roots;
    uint32_t root_count;
    // A sole rejected compound statement leaves an empty GNU statement expression, whose diagnostic value is void.
    const uint8_t* recovered_void;
};

typedef struct CheckInitPart CheckInitPart;
struct CheckInitPart
{
    CheckInitKind kind;
    TypeId type;
    uint32_t node;
    uint32_t token;
    // One-based selection in stream->graph->overload_candidates; zero for an ordinary expression.
    uint32_t overload_candidate;
    uint64_t bit_offset;
    uint32_t bit_width;
    // Whether the part's own list is braces written in the source (#4529), not an elided brace's or a multi-level
    // designator's implicit list: clang's AnalyzeImplicitConversions checks such an element at the list's `{`, where
    // isSameWidthConstantConversion exempts a character target (check_common_conversion_leaf).
    bool listed;
    const uint8_t* bytes;
    uint64_t byte_count;
    CheckValue value;
    CheckConversion conversion;
};

typedef struct CheckInitializer CheckInitializer;
struct CheckInitializer
{
    TypeId type;
    // Instance storage can extend a GNU flexible-array member without changing the declared type's sizeof.
    uint64_t object_size;
    CheckInitPart* parts;
    uint32_t count;
    CheckInitStatus status;
    uint32_t failed_token;
    // The record named by CHECK_INIT_MEMBER, the current object of a designator of the wrong kind (CHECK_INIT_ARRAY_DESIGNATOR,
    // CHECK_INIT_FIELD_DESIGNATOR, CHECK_INIT_NON_AGGREGATE_DESIGNATOR, CHECK_INIT_ATOMIC_BRACES), or a failed conversion's
    // target (failed_source's); else zero.
    TypeId failed_type;
    // A failed conversion's source node plus one (check_init_fail_conversion), or zero: the driver words its error as clang's
    // initialization's (#147).
    uint32_t failed_source;
    // Its subobject's offset in bits in the initialized object (#1447): the driver finds the member or element it targets
    // there, whose declarator spells its type (check_common_initializer_spelling).
    uint64_t failed_offset;
    uint32_t warning_count;
    uint32_t warning_token;
    // A value part whose source is floating, or complex (#147, #1875): the only plans whose literal conversions and floating
    // precision the common warnings read (check_common_initializer_roots), so that they never visit the others' parts.
    bool floating_values;
    // A value part whose integer constant its integer target holds as neither a signed nor an unsigned value, or whose
    // conditional or comma may carry one (#1447, check_init_changed_integer): the other plans the common warnings read, for
    // their constant conversions.
    bool changed_integers;
    // A value part whose integer source converts to a floating target (#3339): the plans whose integer-to-floating and
    // floating promotion warnings the common warnings read too (check_common_scan_conversion).
    bool integer_floats;
    // A value part whose target is an enumeration (#1447): the plans the common warnings read for a conversion between
    // enumerations (check_common_enum_cast).
    bool enum_values;
    // A value part that is a label difference (#1447, check_init_label_difference), whose two labels the static data's
    // references take (check_data_input_prepared).
    bool label_differences;
};

static __attribute__((unused)) bool check_initializer_run(TypeTable* types, const Parser* parser, const uint32_t* token_nodes,
                                  const CheckStream* stream, const CheckInitString* strings, uint32_t string_count, CheckSparseColumn string_ids,
                                  TypeId type, uint32_t begin, uint32_t end, bool static_storage,
                                  Arena* output, Arena* scratch, CheckInitializer* result);

static __attribute__((unused)) bool check_initializer_infer_array(TypeTable* types, const Parser* parser, const InternTable* identifiers, TypeId type,
                                          uint32_t begin, uint32_t end, const uint64_t* designator_indices, const uint8_t* designator_valid,
                                          const TypeId* expression_types, const TypeId* cast_types, Arena* scratch, TypeId* completed,
                                          uint32_t* failed_token, CheckInitStatus* status, TypeId* failed_type);

static CheckInitStatus check_initializer_part_bits(const TypeTable* types, const CheckInitPart* part, uint64_t* bits);
static CheckInitStatus check_initializer_live_writes(const TypeTable* types, const CheckInitializer* initialized, Arena* scratch, uint8_t** selected);

typedef struct CheckInitCopy CheckInitCopy;
typedef struct CheckInitHistoryNode CheckInitHistoryNode;
typedef struct CheckInitHistoryPending CheckInitHistoryPending;
typedef struct CheckInitFrame CheckInitFrame;
struct CheckInitFrame
{
    TypeId type;
    const CheckNoderefType* noderef;
    uint64_t offset;
    uint64_t next;
    uint32_t width;
    uint32_t resume;
    CheckInitCopy* copy;
    CheckInitHistoryNode* history;
    CheckInitHistoryPending* pending;
    uint32_t designator;
    // A traced walk's (CheckInitCounted, #1842's 3d): the list of counted members this frame's record is, plus one (0 for
    // none), and, for braces, the first list made inside them, which their `}` fills in.
    uint32_t counted;
    uint32_t counted_first;
    bool braced;
    bool wrapper;
    bool complex_components;
    // Whether the frame is a brace elision's, whose list ends at the last value it takes.
    bool counted_elided;
    // A rejected conversion, or a designator that names no member (#1842), suppresses this list's excess tail, while a
    // later nested sibling starts afresh.
    bool failed;
    // Whether a designator that names no member failed in this list or one inside it while it was open (#1842): clang's
    // InitListChecker has an error there, and its braces fill in no counted_by list as they close.
    bool member_failed;
    // Whether a string literal filled this braced array (`char a[8] = { "ab", ... }`): a designator in its list is an excess
    // element, as clang's InitListChecker takes it, so the string stays and the designated value is skipped with a warning.
    bool string_filled;
};

// The lists of records with counted_by or counted_by_or_null pointer members (#1842's 3d), which a diagnostic walk traces
// only where the unit has such members (check_initializers_counted): clang's "cannot initialize 'B::p' with
// '__counted_by' attributed type ... because the pointee type ... is incomplete" at each value such a member takes, and
// "cannot implicitly initialize 'B::p' ..." for a list of its record that leaves it out, while the pointee is incomplete.
// As clang's InitListChecker makes them: a list is a record's explicit braces, a brace elision's, or a designator's, which
// a later one reuses and braces or a whole value replace. Explicit braces fill in, as they close, every list made inside
// them that no inner braces filled: at their `}` for their own, at the last value an elision took, and at the end of
// the designation that made a designator's.
typedef enum CheckInitCountedKind
{
    CHECK_INIT_COUNTED_BRACED,
    CHECK_INIT_COUNTED_ELIDED,
    CHECK_INIT_COUNTED_DESIGNATED,
} CheckInitCountedKind;

typedef struct CheckInitCountedList CheckInitCountedList;
struct CheckInitCountedList
{
    TypeId type;
    uint64_t offset;
    // Where its implicit errors are, and the first of its written bits (one each counted member, in member order).
    uint32_t location;
    uint32_t written;
    bool alive;
};

typedef struct CheckInitCountedError CheckInitCountedError;
struct CheckInitCountedError
{
    // Where it is, and its place in clang's order: a value's own token, or the `}` its list is filled in at.
    uint32_t token;
    uint32_t position;
    // The member (TypeMember) and its record.
    uint32_t member;
    TypeId record;
    // Its initializer's end, which the driver publishes it at, as the conversion errors of the same initializer.
    uint32_t completion;
    bool implicit;
};

typedef struct CheckInitCounted CheckInitCounted;
struct CheckInitCounted
{
    // The unit's errors, in `arena`, which outlives the walks and is neither their output nor their scratch.
    Arena* arena;
    CheckInitCountedError* errors;
    uint32_t count;
    uint32_t capacity;
    // Each tag's counted pointer members plus one, 0 where not yet counted, in `arena`.
    uint32_t* tags;
    uint32_t tag_count;
    // One walk's lists and written bits, in its scratch; whether their offsets came in order, which a binary search reads.
    CheckInitCountedList* lists;
    uint32_t list_count;
    uint32_t list_capacity;
    uint64_t* bits;
    uint32_t bit_words;
    uint32_t bit_capacity;
    bool ordered;
    bool failed;
};

typedef struct CheckInitSelection CheckInitSelection;
struct CheckInitSelection
{
    TypeId type;
    const CheckNoderefType* noderef;
    uint64_t offset;
    uint32_t width;
    CheckInitHistoryNode* history;
};

typedef struct CheckInitUnion CheckInitUnion;
struct CheckInitUnion
{
    TypeId type;
    uint64_t offset;
    uint64_t member;
};

struct CheckInitCopy
{
    uint64_t source;
    uint64_t destination;
    uint64_t bits;
    uint32_t first;
    CheckInitUnion* unions;
    uint32_t union_count;
    uint32_t union_capacity;
    bool semantic_suppressed;
};

typedef struct CheckInitRange CheckInitRange;
struct CheckInitRange
{
    CheckInitRange* next;
    uint64_t first;
    uint64_t last;
    uint64_t current;
    uint32_t token;
};

typedef struct CheckInitRepeat CheckInitRepeat;
struct CheckInitRepeat
{
    CheckInitRepeat* previous;
    CheckInitRange* first;
    CheckInitRange* last;
    uint32_t token;
    uint32_t stop;
    uint32_t depth;
    uint32_t target_depth;
};

typedef struct CheckInitWalker CheckInitWalker;
typedef struct CheckInitExpression CheckInitExpression;
struct CheckInitExpression
{
    uint32_t first;
    uint32_t end;
    uint32_t node;
};
typedef struct CheckInitConstants CheckInitConstants;
typedef struct CheckInitObjects CheckInitObjects;
typedef struct CheckInitWarningSink CheckInitWarningSink;
struct CheckInitWarningSink
{
    uint32_t* tokens;
    uint32_t capacity;
    uint32_t count;
    // Semantic events use a third arena, disjoint from disposable parts and walker scratch. The walker stages
    // facts privately, then publishes only after its final part append. The optional set deduplicates source facts.
    CheckWarningBuffer* events;
    CheckWarningSet* event_keys;
    CheckNoderefInitializer noderef;
};

typedef struct CheckInitWarningCollector CheckInitWarningCollector;
struct CheckInitWarningCollector
{
    CheckInitWarningSink* sink;
    uint8_t* seen;
    uint32_t token_count;
};

struct CheckInitWalker
{
    TypeTable* types;
    const Parser* parser;
    const uint32_t* token_nodes;
    uint32_t token_nodes_first;
    uint32_t token_nodes_count;
    const CheckInitExpression* expressions;
    uint32_t expression_count;
    const CheckStream* stream;
    const CheckGraph* graph;
    const CheckInitConstants* constants;
    const CheckInitObjects* objects;
    const CheckConstValues* const_values;
    uint32_t source_position;
    CheckInitWarningCollector* warnings;
    CheckWarningBuffer warning_events;
    uint32_t warning_begin;
    uint32_t warning_completion;
    CheckInitHistoryNode** history_slots;
    uint32_t history_count;
    uint32_t history_capacity;
    bool history_enabled;
    bool semantic_suppressed;
    const CheckInitString* strings;
    uint32_t string_count;
    CheckSparseColumn string_ids;
    const uint64_t* indices;
    const uint8_t* index_valid;
    const TypeId* expression_types;
    // An inferring walk's casts' types, at their `)`s (the reader's query types), or null; and the identifiers' table,
    // which spells an extension vector's swizzles.
    const TypeId* cast_types;
    const InternTable* identifiers;
    CheckInitFrame* frames;
    uint32_t depth;
    uint32_t capacity;
    CheckInitUnion* unions;
    uint32_t union_count;
    uint32_t union_capacity;
    CheckInitRepeat* repeat;
    uint64_t extent;
    TypeId incomplete;
    TypeId flexible;
    uint64_t flexible_offset;
    uint64_t flexible_extent;
    bool infer;
    bool infer_incompatible;
    bool static_storage;
    bool defer_constants;
    bool flexible_storage;
    bool ignore_excess;
    // An #embed resource's byte that converts to an element other than a byte (#4374): the value of its list item's
    // node `embed_node` while `embed_active` (check_init_constant_value), one element at a time.
    bool embed_active;
    uint8_t embed_byte;
    uint32_t embed_node;
    Arena* output;
    Arena* scratch;
    CheckInitializer* result;
    CheckInitFailureSink* failures;
    CheckInitFailure first_failure;
    // Whether first_failure holds a failure the walk recovered from: a conversion's, or a designator's that names no
    // member (check_init_skip_member, #1842), after which `skipped` says the designation's value is to be skipped.
    bool recovered;
    bool skipped;
    // A static vector subobject's value that is no constant, in a diagnostic walk that defers constants: reported at the
    // walk's end only where it recovered from nothing else, as clang checks constants only in a list without errors
    // (#1842's `{ .nope = 1, 0, gv }`), and as the walk's scalar values are (defer_constants).
    bool nonconstant_pending;
    uint32_t nonconstant_token;
    // The counted members' trace (#1842's 3d), only in a diagnostic walk of a unit that has them.
    CheckInitCounted* counted;
};

// GNU's obsolete `member: value` is a field designator, not an identifier expression or a conditional colon.
// The parser gives its colon the same assignment role as a modern designator's `=`. Keep source tokens intact.
static bool check_init_old_style_designator(const Parser* parser, uint32_t token, uint32_t end)
{
    return token < end && end - token > 1 && parser->tokens.kinds[token] == PARSE_KIND_IDENTIFIER &&
           parser->tokens.kinds[token + 1] == PARSE_KIND_COLON && parser->tree.roles[token + 1] == PARSE_ROLE_ASSIGN;
}

static bool check_init_aggregate(const TypeTable* types, TypeId type)
{
    const uint8_t kind = type_kind(types, type_strip_aligned(types, type));
    return kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY ||
           kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION ||
           kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR;
}

// Clang's culprit of a static initializer that is no constant (#1447, Expr::isConstantInitializer), where it reports
// "initializer element is not a compile-time constant": `node`'s expression past same-type casts and conversions, at its
// operator (a binary, unary or postfix operator's token), its member's name, a cast's `(`, or its first token (a call's, a
// subscript's, a conditional's, a name's). `fallback` where the graph doesn't say. Iterative, bounded by the graph.
static uint32_t check_init_culprit_at(const CheckGraph* graph, const CheckStream* stream, const TypeTable* types, const Parser* parser,
                                      uint32_t node, uint32_t fallback, TypeId target)
{
    const uint32_t count = graph != NULL && parser != NULL && stream != NULL ? graph->count : 0;
    uint32_t at = node;
    // A value converted to another type than its own (`static long a = k + 1;`, an int's): clang's culprit is the implicit
    // conversion, which only a NoOp or an lvalue's load would see through, at the converted expression's first token (review
    // on #1802). So is a conversion's or a cast's in the value, other than one to its operand's own type, stripped here.
    const bool converted = target != 0 && at < count && at < stream->count &&
                           type_unqualified(type_strip_aligned(types, target)) != type_unqualified(type_strip_aligned(types, check_stream_type(stream, at)));
    bool stripping = at < count && !converted;
    for (uint32_t steps = 0; stripping && steps < count; steps += 1)
    {
        const CheckOp op = graph->ops[at];
        const uint32_t operand = graph->operand0[at];
        const bool same = (op == CHECK_OP_CAST || op == CHECK_OP_CONVERT) && operand < count && operand < stream->count && at < stream->count &&
                          type_unqualified(type_strip_aligned(types, check_stream_type(stream, at))) ==
                          type_unqualified(type_strip_aligned(types, check_stream_type(stream, operand)));
        stripping = same;
        at = stripping ? operand : at;
    }
    // The converted value's begin is the initializer's own first token, `fallback`, its parentheses included.
    const bool whole = converted || (at == node && at < count && graph->ops[at] == CHECK_OP_CONVERT);
    at = whole ? count : at;
    uint32_t result = fallback;
    bool begin = false;
    for (uint32_t steps = 0; at < count && steps < count; steps += 1)
    {
        const CheckOp op = graph->ops[at];
        const uint32_t token = graph->tokens[at];
        const bool binary = (op >= CHECK_OP_ADD && op <= CHECK_OP_LOGICAL_OR) || op == CHECK_OP_ASSIGN || op == CHECK_OP_COMMA ||
                            (op >= CHECK_OP_ADD_ASSIGN && op <= CHECK_OP_BIT_XOR_ASSIGN);
        const bool prefix = (op >= CHECK_OP_POSITIVE && op <= CHECK_OP_BIT_NOT) || op == CHECK_OP_ADDRESS || op == CHECK_OP_DEREFERENCE ||
                            op == CHECK_OP_PRE_INCREMENT || op == CHECK_OP_PRE_DECREMENT;
        const bool postfix = op == CHECK_OP_POST_INCREMENT || op == CHECK_OP_POST_DECREMENT;
        const bool member = op == CHECK_OP_MEMBER || op == CHECK_OP_ARROW;
        // A call's, a subscript's and a conditional's place is their first token, as is any expression's once its begin is
        // asked: its leftmost operand's.
        const bool leftward = op == CHECK_OP_CALL || op == CHECK_OP_SUBSCRIPT || op == CHECK_OP_CONDITIONAL || op == CHECK_OP_CONVERT ||
                              (begin && (binary || postfix || member));
        uint32_t open = token;
        while (op == CHECK_OP_CAST && open != 0 && open < parser->tokens.count &&
               !(parser->tokens.kinds[open] == PARSE_KIND_L_PAREN && parser->tree.parents[open] == token))
        {
            open -= 1;
        }
        const bool placed = !leftward && (op == CHECK_OP_VALUE || binary || prefix || postfix || member || op == CHECK_OP_CAST);
        result = !placed ? result : member ? token + 1 : op == CHECK_OP_CAST ? open : token;
        begin = begin || leftward;
        at = leftward ? graph->operand0[at] : count;
    }
    return result < (parser != NULL ? parser->tokens.count : 0) ? result : fallback;
}

static uint32_t check_init_culprit(const CheckInitWalker* walker, uint32_t node, uint32_t fallback, TypeId target)
{
    return check_init_culprit_at(walker->graph, walker->stream, walker->types, walker->parser, node, fallback, target);
}

static void check_init_fail(CheckInitWalker* walker, CheckInitStatus status, uint32_t token)
{
    if (walker->result->status == CHECK_INIT_OK)
    {
        walker->result->status = status;
        walker->result->failed_token = token;
    }
}

// Clang's pointer/integer and incompatible-pointer diagnostics default to errors, but still produce a converted
// initializer value. Only hard type incompatibility invalidates the list and suppresses its excess tail. Preserve
// atomic rvalues here, as check_driver_conversion_source does when wording the same conversion.
static bool check_init_recoverable_conversion(const TypeTable* types, const CheckStream* stream, TypeId target, uint32_t node)
{
    const bool present = node < stream->count;
    const TypeId type = present ? check_stream_type(stream, node) : 0;
    const TypeId source = present && check_stream_category(stream, node) != CHECK_RVALUE ? type_conversion_operand(types, type) : type;
    const uint8_t from = present ? check_action_kind(types, source) : BUSTER_TYPE_KIND_NONE;
    const uint8_t to = check_action_kind(types, type_conversion_operand(types, target));
    const bool pointer = from == BUSTER_TYPE_KIND_POINTER || type_kind_is_array(from) || from == BUSTER_TYPE_KIND_FUNCTION;
    const bool integer = from == BUSTER_TYPE_KIND_INTEGER || from == BUSTER_TYPE_KIND_ENUM || from == BUSTER_TYPE_KIND_BIT_INT;
    const bool to_integer = to == BUSTER_TYPE_KIND_INTEGER || to == BUSTER_TYPE_KIND_ENUM || to == BUSTER_TYPE_KIND_BIT_INT;
    return (to == BUSTER_TYPE_KIND_POINTER && (pointer || integer)) || (to_integer && pointer);
}

// A subobject's conversion that failed (#147): CHECK_INIT_INVALID at `token` (or its resource failure), its target `type` and
// its source `node` kept where it is the first failure and an incompatible conversion, for clang's words of it.
static void check_init_fail_conversion(CheckInitWalker* walker, CheckDiagnostic diagnostic, uint32_t token, TypeId type, uint32_t node,
                                       uint64_t offset, uint32_t expression_end)
{
    CheckInitFailureSink* failures = walker->failures;
    const bool recover = failures != NULL && walker->result->status == CHECK_INIT_OK && diagnostic == CHECK_DIAG_INCOMPATIBLE;
    if (recover)
    {
        const CheckInitFailure failure = {
            .status = CHECK_INIT_INVALID,
            .failed_type = type,
            .recovered_type = node < failures->root_count && failures->recovered_void != NULL && failures->recovered_void[node] ? BUSTER_TYPE_VOID : 0,
            .failed_source = node + 1,
            .failed_offset = offset,
            .failed_declaration = failures->declaration,
            .token = token,
            .completion = failures->completion,
            .expression_end = expression_end,
        };
        if (!walker->recovered)
        {
            walker->first_failure = failure;
        }
        walker->recovered = true;
        // Each active frame is marked at most once: stop at an ancestor already marked by an earlier child.
        // New sibling frames remain clear, so their independent excess warnings survive the earlier failure.
        CheckInitFrame* frames = walker->frames;
        const bool hard = failure.recovered_type != 0 || !check_init_recoverable_conversion(walker->types, walker->stream, type, node);
        for (uint32_t depth = hard ? walker->depth : 0; depth != 0 && !frames[depth - 1].failed; depth -= 1)
        {
            frames[depth - 1].failed = true;
        }
        if (token >= failures->token_count || node >= failures->root_count ||
            (!failures->seen[token] && failures->count == failures->capacity))
        {
            check_init_fail(walker, CHECK_INIT_RESOURCE, token);
        }
        else
        {
            if (!failures->seen[token])
            {
                failures->failures[failures->count++] = failure;
                failures->seen[token] = 1;
            }
            failures->roots[node] = failures->completion;
        }
    }
    else
    {
        if (walker->result->status == CHECK_INIT_OK && diagnostic == CHECK_DIAG_INCOMPATIBLE)
        {
            walker->result->failed_type = type;
            walker->result->failed_source = node + 1;
            walker->result->failed_offset = offset;
        }
        check_init_fail(walker, diagnostic == CHECK_DIAG_RESOURCE ? CHECK_INIT_RESOURCE : CHECK_INIT_INVALID, token);
    }
}

static void check_init_semantic_warning(CheckInitWalker* walker, const CheckWarningEvent* event, const CheckWarningNote* notes, uint32_t count)
{
    if (!walker->semantic_suppressed && walker->warnings != NULL && walker->warnings->sink != NULL && walker->warnings->sink->events != NULL &&
        !check_warning_append(&walker->warning_events, event, notes, count))
    {
        check_init_fail(walker, CHECK_INIT_RESOURCE, event->token);
    }
}

// clang's diagnostic at an initializer's use of a member that a deprecated or unavailable attribute marks (#147,
// SemaInit's DiagnoseUseOfDecl): at a designator's member name, or at the first token of the value a member takes by its
// position, "'x' is deprecated" (-Wdeprecated-declarations) with its message and the note at the attribute, or the error
// "'x' is unavailable" with its note at the member's name, as a member access's (check_input_member_uses), where the
// token's context doesn't drop it (CheckGraph.availability_contexts). The error is staged with the warnings, which the
// driver gives it with (CHECK_WARNING_EVENT_UNAVAILABLE_USE), under `-w` too, which the driver's walk stages them for
// all the same; a walk with a sink but no event buffer has no place for it, and fails at it instead, as an invalid
// initializer.
static void check_init_member_use(CheckInitWalker* walker, uint32_t member, uint32_t token)
{
    const CheckGraph* graph = walker->graph;
    const CheckInputMarkedMember* marked = graph != NULL && graph->marked_member_count != 0 ?
                                           check_marked_member(graph->marked_members, graph->marked_member_count, member) : NULL;
    const uint8_t context = marked != NULL && graph->availability_contexts != NULL ? graph->availability_contexts[token] : 0;
    const CheckInitWarningSink* sink = walker->warnings != NULL ? walker->warnings->sink : NULL;
    if (marked != NULL && marked->unavailable && !check_marked_dropped(marked, context))
    {
        const Parser* parser = walker->parser;
        const CheckWarningEvent event =
        {
            .id = CHECK_WARNING_ID_DEPRECATED_DECLARATIONS,
            .kind = CHECK_WARNING_EVENT_UNAVAILABLE_USE,
            .token = token,
            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
            .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
            .completion = token + 1,
            .payload = { .name = parser->tokens.names[marked->name], .token = marked->message },
        };
        const CheckWarningNote note =
        {
            .kind = CHECK_WARNING_NOTE_UNAVAILABLE_HERE,
            .token = marked->name,
            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
            .payload = { .name = parser->tokens.names[marked->name], .token = BUSTER_CHECK_WARNING_NO_SOURCE },
        };
        if (sink != NULL && sink->events == NULL)
        {
            check_init_fail(walker, CHECK_INIT_INVALID, token);
        }
        check_init_semantic_warning(walker, &event, &note, 1);
    }
    else if (marked != NULL && !check_marked_dropped(marked, context))
    {
        const Parser* parser = walker->parser;
        const CheckWarningEvent event =
        {
            .id = CHECK_WARNING_ID_DEPRECATED_DECLARATIONS,
            .kind = CHECK_WARNING_EVENT_DEPRECATED_USE,
            .token = token,
            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
            .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
            .completion = token + 1,
            .payload = { .name = parser->tokens.names[marked->name], .token = marked->message },
        };
        const CheckWarningNote note =
        {
            .kind = CHECK_WARNING_NOTE_DEPRECATED_HERE,
            .token = marked->attribute,
            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
            .payload = { .name = parser->tokens.names[marked->name], .token = BUSTER_CHECK_WARNING_NO_SOURCE },
        };
        check_init_semantic_warning(walker, &event, &note, 1);
    }
}

// Above the warning bit in an excess event's payload.data: the initialized object's type goes in first_type and
// the string-overflow form gets this marker, so the render picks clang's "initializer-string" message.
#define CHECK_INIT_EXCESS_STRING UINT32_C(0x10000)
// The marker of an excess element after a string literal filled a char array (#4365): clang's "char array" wording.
#define CHECK_INIT_EXCESS_CHAR_STRING UINT32_C(0x20000)

static bool check_init_semantic_publish(CheckInitWalker* walker)
{
    CheckInitWarningSink* sink = walker->warnings != NULL ? walker->warnings->sink : NULL;
    bool valid = sink == NULL || sink->events == NULL ||
                 (sink->events->arena != NULL && sink->events->arena != walker->output && sink->events->arena != walker->scratch &&
                  (sink->event_keys == NULL || sink->event_keys->arena == sink->events->arena));
    CheckWarningBuffer staged = sink != NULL && sink->events != NULL ? *sink->events : (CheckWarningBuffer){ 0 };
    CheckWarningSet keys = sink != NULL && sink->event_keys != NULL ? *sink->event_keys : (CheckWarningSet){ 0 };
    keys.borrowed = true;
    const uint64_t mark = staged.arena != NULL ? staged.arena->length : 0;
    for (uint32_t i = 0; valid && i < walker->warning_events.count; i += 1)
    {
        const CheckWarningEvent* event = walker->warning_events.events + i;
        const bool selected = event->kind == CHECK_WARNING_EVENT_MESSAGE && event->id == CHECK_WARNING_ID_UNDEFINED_INTERNAL && event->payload.first_type != 0;
        const uint64_t key = (uint64_t)(selected ? CHECK_WARNING_EVENT_KIND_COUNT : event->kind) << 32 | ((uint64_t)event->token + 1);
        const bool excess = event->kind == CHECK_WARNING_EVENT_MESSAGE && event->id == CHECK_WARNING_ID_EXCESS_INITIALIZERS;
        const bool complex = event->kind == CHECK_WARNING_EVENT_COMPLEX_COMPONENT_INIT;
        const bool repeated_excess = excess && (event->payload.data & CHECK_INIT_EXCESS_STRING) == 0;
        const bool once = selected || excess || complex || event->kind == CHECK_WARNING_EVENT_MANY_SCALAR_BRACES || event->kind == CHECK_WARNING_EVENT_BRACED_SCALAR_INIT ||
                          event->kind == CHECK_WARNING_EVENT_NON_LITERAL_NULL ||
                          event->kind == CHECK_WARNING_EVENT_INITIALIZER_POINTER ||
                          event->kind == CHECK_WARNING_EVENT_NODEREF_CONVERSION;
        // GNU ranges diagnose each noderef removal, excess list tail and complex component list, but a repeated
        // overlong string once. Keep repeats from this walk and drop diagnostics already published by an earlier walk.
        // `keys` is a private copy on its first insertion; the sink's prefix stays frozen until publication below.
        const CheckWarningSet* seen = event->kind == CHECK_WARNING_EVENT_NODEREF_CONVERSION || repeated_excess || complex ? sink->event_keys : &keys;
        if (!once || sink->event_keys == NULL || !check_warning_set_contains(seen, key))
        {
            const CheckWarningNote* notes = event->note_count != 0 ? walker->warning_events.notes + event->note_first : NULL;
            valid = (!once || sink->event_keys == NULL || check_warning_set_add(&keys, key)) &&
                    check_warning_append(&staged, event, notes, event->note_count);
        }
    }
    if (valid && sink != NULL && sink->events != NULL)
    {
        *sink->events = staged;
        if (sink->event_keys != NULL)
        {
            *sink->event_keys = keys;
        }
    }
    else if (!valid && staged.arena != NULL)
    {
        arena_pop_to(staged.arena, mark);
    }
    return valid;
}

#include "c_check_init_history.c"

static void check_init_warning(CheckInitWalker* walker, uint32_t token, TypeId object_type, uint32_t marker)
{
    // A failed list has no excess tail, but later independent lists and string subobjects still warn (#2441). A
    // designator that names no member marks its lists the same way (check_init_skip_member, #1842).
    if ((marker & CHECK_INIT_EXCESS_STRING) != 0 || walker->depth == 0 || !walker->frames[walker->depth - 1].failed)
    {
        if (walker->result->warning_count == 0)
        {
            walker->result->warning_token = token;
        }
        walker->result->warning_count += 1;
        const CheckWarningEvent event = {
            .id = CHECK_WARNING_ID_EXCESS_INITIALIZERS,
            .kind = CHECK_WARNING_EVENT_MESSAGE,
            .token = token,
            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
            .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
            .completion = walker->warning_completion,
            .payload = { .first_type = object_type, .token = BUSTER_CHECK_WARNING_NO_SOURCE,
                         .data = (UINT32_C(1) << CHECK_WARNING_ID_EXCESS_INITIALIZERS) | marker },
        };
        check_init_semantic_warning(walker, &event, NULL, 0);
        CheckInitWarningCollector* warnings = walker->warnings;
        if (warnings != NULL && token < warnings->token_count && !warnings->seen[token])
        {
            CheckInitWarningSink* sink = warnings->sink;
            if (sink->count == sink->capacity)
            {
                check_init_fail(walker, CHECK_INIT_RESOURCE, token);
            }
            else
            {
                sink->tokens[sink->count++] = token;
                warnings->seen[token] = 1;
            }
        }
    }
}

// The extensions of an initializer at `token`: the graph's, and a system header's leniency where the token is in one;
// without a graph, check_input_expression_extensions' (c_check_constant.c, included after this file).
static uint32_t check_init_extensions(const CheckInitWalker* walker, uint32_t token)
{
    const uint32_t system = walker->graph != NULL && check_graph_relaxed_token(walker->graph, token) ? BUSTER_CHECK_EXTENSION_SYSTEM_HEADER : 0;
    return walker->ignore_excess ? (walker->graph != NULL ? walker->graph->extensions | system :
           BUSTER_CHECK_EXTENSION_GNU_CONSTANT | (walker->parser->language.gnu ? BUSTER_CHECK_EXTENSION_GNU : 0)) : 0;
}

// Initializers consume a graph view but have their own completion cut and receipt permission. Runtime
// initializers keep a null receipt view; a known value alone must never turn their object accesses into reads
// of an earlier initializer. Inference/empty vector lanes can have no graph node and need no node-column load.
static CheckContext check_init_context(const CheckInitWalker* walker, uint32_t node, uint32_t token)
{
    const CheckGraph* graph = walker->graph;
    const bool constant_evaluated = walker->const_values != NULL;
    CheckContext context = graph != NULL && node < graph->count ? check_graph_context(graph, node, constant_evaluated) : (CheckContext){ 0 };
    context.source_position = walker->source_position;
    context.extensions = check_init_extensions(walker, token);
    context.const_values = walker->const_values;
    context.constant_evaluated = constant_evaluated;
    return context;
}

// Whether a value part may change its integer constant's value in its conversion (#1447, -Wconstant-conversion): a
// constant outside the range a narrower integer target holds, a superset of the common warnings' test
// (check_common_conversion_changes), a conditional or a comma, whose arms carry the conversion, or a `<<` converted to _Bool.
static bool check_init_changed_integer(const CheckInitWalker* walker, const CheckInitPart* part)
{
    const CheckStream* stream = walker->stream;
    const bool value = part->kind == CHECK_INIT_VALUE && stream != NULL && part->node < stream->count;
    const CheckOp op = value && walker->graph != NULL && part->node < walker->graph->count ? walker->graph->ops[part->node] : CHECK_OP_COUNT;
    // A conditional's or a comma's arms carry the conversion; a `<<` converted to _Bool is DiagnoseIntInBoolContext's (#1447),
    // and to another integer its constant value's, as any constant's.
    const bool branching = op == CHECK_OP_CONDITIONAL || op == CHECK_OP_COMMA;
    const bool shift = op == CHECK_OP_SHIFT_LEFT;
    // Most parts are no integer constant, or one below 128, which every integer target but a narrower _BitInt holds: their
    // tests come first, so that only the rest read the target's type.
    const bool constant = value && !branching && check_stream_constant_kind(stream, part->node) == CHECK_CONSTANT_INTEGER;
    const CheckValue source = constant ? check_stream_value(stream, part->node) : (CheckValue){ 0 };
    uint32_t source_width = 0;
    uint32_t target_width = 0;
    bool source_signed = false;
    bool target_signed = false;
    bool result = false;
    // A bit-field's constant (#1447, check_common_bitfield_truncates): one outside what its w-bit bit-field holds as a signed
    // or, where it is unsigned, an unsigned value, a superset of the values it truncates. Bits below 2^(w-1), as the 0s and
    // 1s stored in flags are, fit either before any type is read.
    bool bit_field = false;
    if (constant && part->bit_width != 0 && part->bit_width < 128 && source.integer >= ((unsigned __int128)1 << (part->bit_width - 1)) &&
        check_action_integer_type(walker->types, check_stream_type(stream, part->node), &source_width, &source_signed) && source_width != 0)
    {
        const unsigned __int128 mask = check_action_mask(source_width);
        const unsigned __int128 bits = source.integer & mask;
        const bool negative = source_signed && ((bits >> (source_width - 1)) & 1) != 0;
        const unsigned __int128 magnitude = negative ? (~bits & mask) + 1 : bits;
        const unsigned __int128 half = (unsigned __int128)1 << (part->bit_width - 1);
        uint32_t field_width = 0;
        bool field_signed = true;
        // A negative value an unsigned bit-field never holds; a signed one holds down to -2^(w-1).
        const bool outside = negative ? magnitude > half : magnitude > check_action_mask(part->bit_width);
        bit_field = outside || (check_action_integer_type(walker->types, part->conversion.type, &field_width, &field_signed) && field_signed != negative);
    }
    if ((branching || shift || (constant && source.integer > 127)) &&
        check_action_integer_type(walker->types, part->conversion.type, &target_width, &target_signed))
    {
        const bool boolean = type_unqualified(type_strip_aligned(walker->types, part->conversion.type)) == BUSTER_TYPE_BOOL;
        if (branching || boolean)
        {
            result = branching || shift;
        }
        else if (constant && check_action_integer_type(walker->types, check_stream_type(stream, part->node), &source_width, &source_signed) &&
                 target_width < source_width && target_width < 128)
        {
            const unsigned __int128 mask = check_action_mask(source_width);
            const unsigned __int128 bits = source.integer & mask;
            const bool negative = source_signed && source_width != 0 && ((bits >> (source_width - 1)) & 1) != 0;
            const unsigned __int128 magnitude = negative ? (~bits & mask) + 1 : bits;
            // Negative values down to -2^(w-1) fit either target; others up to 2^(w-1) - 1 a signed one and up to 2^w - 1 an
            // unsigned one. Only an outside value may change.
            const unsigned __int128 half = (unsigned __int128)1 << (target_width - 1);
            result = negative ? magnitude > half : magnitude > (target_signed ? half - 1 : check_action_mask(target_width));
        }
    }
    else if (constant && source.integer <= 127 && part->conversion.type != 0)
    {
        // A small value: only a _BitInt narrower than 8 bits may change it.
        const TypeId bare = type_unqualified(type_strip_aligned(walker->types, part->conversion.type));
        result = type_kind(walker->types, bare) == BUSTER_TYPE_KIND_BIT_INT;
    }
    return result || bit_field;
}

static void check_init_append(CheckInitWalker* walker, const CheckInitPart* part)
{
    if (!walker->infer && walker->result->status == CHECK_INIT_OK)
    {
        CheckInitPart* slot = BUSTER_ARENA_PUSH_ARRAY(walker->output, CheckInitPart, 1);
        if (slot == 0 || walker->result->count == UINT32_MAX)
        {
            check_init_fail(walker, CHECK_INIT_RESOURCE, part->token);
        }
        else
        {
            if (walker->result->count == 0)
            {
                walker->result->parts = slot;
            }
            *slot = *part;
            slot->listed = walker->frames != NULL && walker->depth != 0 && walker->frames[walker->depth - 1].braced;
            walker->result->count += 1;
            const uint8_t value_kind = part->kind == CHECK_INIT_VALUE && walker->stream != NULL && part->node < walker->stream->count ?
                                       check_action_kind(walker->types, check_stream_type(walker->stream, part->node)) : BUSTER_TYPE_KIND_VOID;
            walker->result->floating_values |= value_kind == BUSTER_TYPE_KIND_FLOATING || value_kind == BUSTER_TYPE_KIND_COMPLEX;
            walker->result->changed_integers |= check_init_changed_integer(walker, part);
            const uint8_t converted_kind = part->kind == CHECK_INIT_VALUE ? check_action_kind(walker->types, part->conversion.type) : BUSTER_TYPE_KIND_VOID;
            walker->result->integer_floats |= value_kind == BUSTER_TYPE_KIND_INTEGER &&
                                              (converted_kind == BUSTER_TYPE_KIND_FLOATING || converted_kind == BUSTER_TYPE_KIND_COMPLEX);
            const uint8_t target_kind = part->kind == CHECK_INIT_VALUE ? type_kind(walker->types, part->conversion.type) : BUSTER_TYPE_KIND_VOID;
            walker->result->enum_values |= target_kind == BUSTER_TYPE_KIND_ENUM || target_kind == BUSTER_TYPE_KIND_ALIGNED;
            walker->result->label_differences |= part->kind == CHECK_INIT_VALUE && part->value.constant_kind == CHECK_CONSTANT_LABEL_DIFFERENCE;
        }
    }
}

static void check_init_clear(CheckInitWalker* walker, TypeId type, uint64_t offset, uint32_t token)
{
    if (type_is_complete(walker->types, type))
    {
        const CheckInitPart part = {
            .kind = CHECK_INIT_CLEAR,
            .type = type,
            .node = BUSTER_CHECK_NONE,
            .token = token,
            .bit_offset = offset,
            .byte_count = type_storage_stride(walker->types, type),
        };
        check_init_append(walker, &part);
    }
}

static void check_init_flexible_reset(CheckInitWalker* walker, uint32_t token)
{
    uint32_t written = 0;
    for (uint32_t i = 0; !walker->infer && walker->result->status == CHECK_INIT_OK && i < walker->result->count; i += 1)
    {
        CheckInitPart part = walker->result->parts[i];
        uint64_t bits = 0;
        const CheckInitStatus status = check_initializer_part_bits(walker->types, &part, &bits);
        if (status != CHECK_INIT_OK)
        {
            check_init_fail(walker, status, token);
        }
        else if (part.bit_offset < walker->flexible_offset)
        {
            if (part.bit_offset + bits > walker->flexible_offset)
            {
                if (part.kind == CHECK_INIT_CLEAR || part.kind == CHECK_INIT_BYTES)
                {
                    part.byte_count = (walker->flexible_offset - part.bit_offset) / 8;
                    part.bit_width = 0;
                }
                else
                {
                    check_init_fail(walker, CHECK_INIT_INVALID, token);
                }
            }
            walker->result->parts[written++] = part;
        }
    }
    if (!walker->infer && walker->result->parts != 0)
    {
        walker->result->count = written;
        arena_pop_to(walker->output, (uint64_t)((uint8_t*)(walker->result->parts + written) - walker->output->base));
    }
    walker->flexible_extent = 0;
}

static bool check_init_select(CheckInitWalker* walker, CheckInitFrame* frame, CheckInitSelection* selected)
{
    const TypeTable* types = walker->types;
    const TypeId base = type_strip_aligned(types, frame->type);
    const uint8_t kind = type_kind(types, base);
    const bool direct = frame->wrapper || (!frame->complex_components && !check_init_aggregate(types, base));
    bool valid = false;
    *selected = (CheckInitSelection){
        .type = frame->type,
        .noderef = frame->noderef,
        .offset = frame->offset,
        .width = frame->width,
        .history = direct ? frame->history : NULL,
    };
    if (direct)
    {
        valid = frame->next == 0;
    }
    else if (frame->complex_components || kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY ||
             kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR)
    {
        selected->type = type_element(types, base);
        selected->noderef = frame->noderef != NULL ? frame->noderef->base : NULL;
        const bool packed = kind == BUSTER_TYPE_KIND_EXT_VECTOR && type_unqualified(selected->type) == BUSTER_TYPE_BOOL;
        const bool vector = kind == BUSTER_TYPE_KIND_VECTOR || kind == BUSTER_TYPE_KIND_EXT_VECTOR;
        const uint64_t size = vector ? type_store_bytes(types, selected->type) : type_storage_stride(types, selected->type);
        const uint64_t bits = packed ? 1 : size * 8;
        const uint64_t count = frame->complex_components ? 2 : types->types.extent[type_index(base)];
        valid = (kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY || frame->next < count) &&
                size != 0 && size <= UINT64_MAX / 8 && frame->next <= (UINT64_MAX - frame->offset) / bits;
        if (valid)
        {
            selected->offset += frame->next * bits;
            selected->width = packed ? 1 : 0;
        }
    }
    else
    {
        const uint32_t tag = types->types.index[type_index(base)];
        const uint32_t begin = types->tags.member_begin[tag];
        const uint32_t count = types->tags.member_count[tag];
        while (frame->next < count)
        {
            const uint32_t member = begin + (uint32_t)frame->next;
            const bool bit_field = (types->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0;
            const bool flexible = type_kind(types, type_strip_aligned(types, types->members.type[member])) == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY;
            const bool flexible_root = flexible && walker->flexible_storage && frame->copy == 0 &&
                                       kind == BUSTER_TYPE_KIND_STRUCT && frame == walker->frames + 1 && frame->braced &&
                                       frame->offset == 0 && frame->next + 1 == count;
            if (!bit_field || types->members.name[member] != 0)
            {
                selected->type = types->members.type[member];
                const CheckNoderefInitializer* noderef = walker->warnings != NULL && walker->warnings->sink != NULL ? &walker->warnings->sink->noderef : NULL;
                selected->noderef = noderef != NULL ? check_noderef_member(noderef->members, noderef->member_count, member) : NULL;
                selected->width = bit_field ? types->members.bit_width[member] : 0;
                valid = types->members.offset[member] <= UINT64_MAX - frame->offset;
                selected->offset += valid ? types->members.offset[member] : 0;
                if (valid && flexible_root)
                {
                    walker->flexible = type_strip_aligned(types, selected->type);
                    walker->flexible_offset = selected->offset;
                }
                break;
            }
            frame->next += 1;
        }
    }
    if (valid && !direct && walker->history_enabled)
    {
        selected->history = check_init_history_node(walker, frame->history, frame->next, selected->type);
    }
    return valid;
}

static bool check_init_storage(const CheckInitWalker* walker, const CheckInitSelection* selected)
{
    const TypeId type = type_strip_aligned(walker->types, selected->type);
    return type_kind(walker->types, type) != BUSTER_TYPE_KIND_INCOMPLETE_ARRAY ||
           (type == walker->incomplete && selected->offset == 0) ||
           (type == walker->flexible && selected->offset == walker->flexible_offset);
}

static uint32_t check_init_union_slot(const CheckInitUnion* entries, uint32_t capacity, TypeId type, uint64_t offset)
{
    uint64_t hash = (offset >> 3) ^ ((uint64_t)type * UINT64_C(0x9e3779b97f4a7c15));
    hash ^= hash >> 32;
    uint32_t slot = (uint32_t)hash & (capacity - 1);
    while (entries[slot].type != 0 && (entries[slot].type != type || entries[slot].offset != offset))
    {
        slot = (slot + 1) & (capacity - 1);
    }
    return slot;
}

// Always inlined (#880), as profile-guided builds do; hot caller: check_init_walk.
static inline __attribute__((always_inline)) void check_init_used(CheckInitWalker* walker, const CheckInitFrame* frame, uint32_t token, bool clear_union)
{
    const TypeId type = type_strip_aligned(walker->types, frame->type);
    if (!frame->wrapper && type == walker->incomplete && frame->offset == 0 && frame->next >= walker->extent)
    {
        if (frame->next == UINT64_MAX)
        {
            check_init_fail(walker, CHECK_INIT_RESOURCE, token);
        }
        else
        {
            walker->extent = frame->next + 1;
        }
    }
    if (!frame->wrapper && type == walker->flexible && frame->offset == walker->flexible_offset && frame->next >= walker->flexible_extent)
    {
        if (frame->next == UINT64_MAX)
        {
            check_init_fail(walker, CHECK_INIT_RESOURCE, token);
        }
        else
        {
            walker->flexible_extent = frame->next + 1;
        }
    }
    if (!frame->wrapper && type_kind(walker->types, type) == BUSTER_TYPE_KIND_UNION)
    {
        check_init_history_union(walker, frame, token);
        if (walker->union_count == walker->union_capacity / 2)
        {
            const uint32_t capacity = walker->union_capacity == 0 ? 16 : walker->union_capacity <= UINT32_MAX / 2 ? walker->union_capacity * 2 : 0;
            CheckInitUnion* entries = capacity != 0 ? BUSTER_ARENA_PUSH_ARRAY(walker->scratch, CheckInitUnion, capacity) : 0;
            if (entries == 0)
            {
                check_init_fail(walker, CHECK_INIT_RESOURCE, token);
            }
            else
            {
                memset(entries, 0, capacity * sizeof(*entries));
                for (uint32_t i = 0; i < walker->union_capacity; i += 1)
                {
                    const CheckInitUnion* previous = walker->unions + i;
                    if (previous->type != 0)
                    {
                        const uint32_t slot = check_init_union_slot(entries, capacity, previous->type, previous->offset);
                        entries[slot] = *previous;
                    }
                }
                walker->unions = entries;
                walker->union_capacity = capacity;
            }
        }
        if (walker->result->status == CHECK_INIT_OK)
        {
            const uint32_t slot = check_init_union_slot(walker->unions, walker->union_capacity, type, frame->offset);
            CheckInitUnion* state = walker->unions + slot;
            if (state->type == 0)
            {
                *state = (CheckInitUnion){
                    .type = type,
                    .offset = frame->offset,
                    .member = frame->next,
                };
                walker->union_count += 1;
            }
            else if (state->member != frame->next)
            {
                if (clear_union)
                {
                    check_init_clear(walker, type, frame->offset, token);
                }
                state->member = frame->next;
            }
        }
    }
}

static void check_init_advance(CheckInitWalker* walker)
{
    bool finished = false;
    while (!finished && walker->depth != 0)
    {
        CheckInitFrame* frame = &walker->frames[walker->depth - 1];
        const TypeId base = type_strip_aligned(walker->types, frame->type);
        if (!frame->wrapper && type_kind(walker->types, base) == BUSTER_TYPE_KIND_UNION)
        {
            const uint32_t tag = walker->types->types.index[type_index(base)];
            frame->next = walker->types->tags.member_count[tag];
        }
        else
        {
            frame->next += 1;
        }
        CheckInitSelection selected = { 0 };
        finished = frame->braced || frame->wrapper || check_init_select(walker, frame, &selected);
        if (!finished)
        {
            walker->depth -= 1;
        }
    }
}

static bool check_init_push(CheckInitWalker* walker, const CheckInitSelection* selected, bool braced, uint32_t token)
{
    if (walker->depth == walker->capacity && walker->capacity <= UINT32_MAX / 2)
    {
        const uint32_t capacity = walker->capacity * 2;
        CheckInitFrame* frames = BUSTER_ARENA_PUSH_ARRAY(walker->scratch, CheckInitFrame, capacity);
        if (frames != 0)
        {
            memcpy(frames, walker->frames, walker->depth * sizeof(*frames));
            walker->frames = frames;
            walker->capacity = capacity;
        }
    }
    const bool atomic_braces = braced && type_kind(walker->types, type_strip_aligned(walker->types, selected->type)) == BUSTER_TYPE_KIND_ATOMIC;
    const bool valid = walker->depth < walker->capacity && !atomic_braces;
    if (!valid)
    {
        if (atomic_braces && walker->result->status == CHECK_INIT_OK)
        {
            walker->result->failed_type = selected->type;
            walker->result->failed_offset = selected->offset;
        }
        check_init_fail(walker, atomic_braces ? CHECK_INIT_ATOMIC_BRACES : CHECK_INIT_RESOURCE, token);
    }
    else
    {
        CheckInitHistoryNode* history = selected->history;
        if (walker->history_enabled && history == NULL)
        {
            history = check_init_history_node(walker, NULL, 0, selected->type);
        }
        if (!braced)
        {
            check_init_history_enter(walker, history, token);
        }
        walker->frames[walker->depth] = (CheckInitFrame){
            .type = type_kind(walker->types, type_strip_aligned(walker->types, selected->type)) == BUSTER_TYPE_KIND_ATOMIC ?
                    type_conversion_operand(walker->types, selected->type) : selected->type,
            .noderef = selected->noderef != NULL && type_kind(walker->types, type_strip_aligned(walker->types, selected->type)) == BUSTER_TYPE_KIND_ATOMIC ?
                       selected->noderef->base : selected->noderef,
            .offset = selected->offset,
            .width = selected->width,
            .braced = braced,
            .history = history,
            .designator = BUSTER_CHECK_NONE,
        };
        walker->depth += 1;
    }
    return valid;
}

// Initializer separators live outside every expression delimiter. This also keeps commas in compound literals,
// parenthesized comma expressions, subscripts and calls inside their checked expression span.
static uint32_t check_init_expression_end(const Parser* parser, uint32_t begin, uint32_t end)
{
    uint32_t depth = 0;
    uint32_t questions = 0;
    uint32_t token = begin;
    bool done = false;
    while (token < end && !done)
    {
        const uint8_t kind = parser->tokens.kinds[token];
        if (depth == 0 && ((kind == PARSE_KIND_COMMA && questions == 0) || kind == PARSE_KIND_R_BRACE))
        {
            done = true;
        }
        else
        {
            // The middle operand of ?: is an expression, so an unparenthesized comma belongs to it, not the
            // initializer list. Delimited operands own their question marks independently (#1252).
            if (depth == 0)
            {
                questions += kind == PARSE_KIND_QUESTION;
                questions -= kind == PARSE_KIND_COLON && questions != 0;
            }
            if (kind == PARSE_KIND_L_PAREN || kind == PARSE_KIND_L_SQUARE || kind == PARSE_KIND_L_BRACE)
            {
                depth += 1;
            }
            else if (kind == PARSE_KIND_R_PAREN || kind == PARSE_KIND_R_SQUARE || kind == PARSE_KIND_R_BRACE)
            {
                depth -= depth != 0;
            }
            token += 1;
        }
    }
    return token;
}

// A comma inside an expression or a trailing comma leaves a one-value scalar initializer.
static bool check_init_complex_list(const Parser* parser, uint32_t open, uint32_t end)
{
    const uint32_t close = parser->tree.parents[open];
    const uint32_t first = open + 1;
    return first < close && close < end && parser->tokens.kinds[close] == PARSE_KIND_R_BRACE &&
           parser->tokens.kinds[first] != PARSE_KIND_PERIOD && parser->tokens.kinds[first] != PARSE_KIND_L_SQUARE &&
           !check_init_old_style_designator(parser, first, close) && check_init_expression_end(parser, first, close) + 1 < close;
}

// Whether the list opened at `open` is a scalar sub-object's one value in braces of its own (#4531): clang's
// CheckExplicitInitList warns where the list holds one initializer that is no list itself (`{{1}}` is
// -Wmany-braces-around-scalar-init's, `{1, 2}` -Wexcess-initializers', `{}` neither's). A complex number is a scalar
// there; a vector is not, nor an atomic type (clang's isScalarType: its braces are an error, "illegal initializer type").
static bool check_init_braced_scalar(const TypeTable* types, const Parser* parser, TypeId type, uint32_t open, uint32_t end)
{
    const uint32_t close = parser->tree.parents[open];
    const uint32_t first = open + 1;
    bool result = !check_init_aggregate(types, type) && type_kind(types, type_strip_aligned(types, type)) != BUSTER_TYPE_KIND_ATOMIC && first < close &&
                  close < end && parser->tokens.kinds[close] == PARSE_KIND_R_BRACE && parser->tokens.kinds[first] != PARSE_KIND_L_BRACE;
    if (result)
    {
        const uint32_t after = check_init_expression_end(parser, first, close);
        result = after == close || (parser->tokens.kinds[after] == PARSE_KIND_COMMA && after + 1 == close);
    }
    return result;
}

// Clang ignores the entire remaining braced list after an ordinary excess element. Nested lists end
// independently, so an excess inner row must not consume the outer array's following rows.
static uint32_t check_init_excess_end(const Parser* parser, uint32_t begin, uint32_t end)
{
    uint32_t depth = 0;
    uint32_t token = begin;
    bool done = false;
    while (token < end && !done)
    {
        const uint8_t kind = parser->tokens.kinds[token];
        if (kind == PARSE_KIND_R_BRACE && depth == 0)
        {
            done = true;
        }
        else
        {
            depth += kind == PARSE_KIND_L_BRACE;
            depth -= kind == PARSE_KIND_R_BRACE && depth != 0;
            token += 1;
        }
    }
    return token;
}

// The member a value for subobject `selected` initializes, where it is a member of the innermost aggregate's frame (past
// a braced scalar's) by its position there; 0 for none.
static __attribute__((noinline, cold)) uint32_t check_init_selected_member(const CheckInitWalker* walker, const CheckInitSelection* selected)
{
    const TypeTable* types = walker->types;
    uint32_t d = walker->depth;
    while (d > 1 && !check_init_aggregate(types, walker->frames[d - 1].type))
    {
        d -= 1;
    }
    const CheckInitFrame* frame = d > 1 ? walker->frames + d - 1 : NULL;
    const TypeId record = frame != NULL ? type_strip_aligned(types, frame->type) : 0;
    const uint8_t kind = record != 0 ? type_kind(types, record) : BUSTER_TYPE_KIND_NONE;
    const uint32_t tag = kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION ? types->types.index[type_index(record)] : 0;
    const bool inside = (kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION) && frame->next < types->tags.member_count[tag];
    const uint32_t member = inside ? types->tags.member_begin[tag] + (uint32_t)frame->next : 0;
    return member != 0 && selected->offset == frame->offset + types->members.offset[member] ? member : 0;
}

// The nearest record member supplies a pointer conversion's destination spelling, including its array elements.
static __attribute__((noinline, cold)) uint32_t check_init_pointer_member(const CheckInitWalker* walker)
{
    const TypeTable* types = walker->types;
    uint32_t member = 0;
    for (uint32_t depth = walker->depth; member == 0 && depth > 1; depth -= 1)
    {
        const CheckInitFrame* frame = walker->frames + depth - 1;
        const TypeId record = type_strip_aligned(types, frame->type);
        const uint8_t kind = type_kind(types, record);
        if (kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION)
        {
            const uint32_t tag = types->types.index[type_index(record)];
            member = frame->next < types->tags.member_count[tag] ? types->tags.member_begin[tag] + (uint32_t)frame->next : 0;
        }
    }
    return member;
}

// Whether `member` is one a counted walk traces (CheckInitCounted): a counted_by or counted_by_or_null pointer to a tag
// type, which may be incomplete where its record is initialized.
static bool check_init_counted_member(const TypeTable* types, uint32_t member)
{
    const uint32_t kind = (types->members.flags[member] & BUSTER_TYPE_MEMBER_COUNT_MASK) >> BUSTER_TYPE_MEMBER_COUNT_SHIFT;
    const TypeId pointer = kind == BUSTER_TYPE_COUNTED_BY || kind == BUSTER_TYPE_COUNTED_BY_OR_NULL ? type_strip_aligned(types, types->members.type[member]) : 0;
    const TypeId pointee = pointer != 0 && type_kind(types, pointer) == BUSTER_TYPE_KIND_POINTER ? type_strip_aligned(types, type_element(types, pointer)) : 0;
    const uint8_t pointee_kind = pointee != 0 ? type_kind(types, pointee) : BUSTER_TYPE_KIND_NONE;
    return pointee_kind == BUSTER_TYPE_KIND_STRUCT || pointee_kind == BUSTER_TYPE_KIND_UNION || pointee_kind == BUSTER_TYPE_KIND_ENUM;
}

// Whether the unit has a member check_init_counted_member traces, which few units have: only then is the trace made.
static bool check_init_counted_unit(const TypeTable* types)
{
    bool result = false;
    for (uint32_t m = 1; !result && m < types->members.count; m += 1)
    {
        result = check_init_counted_member(types, m);
    }
    return result;
}

// The traced members of record `type` (CheckInitCounted.tags' memo), 0 for any other type.
static uint32_t check_init_counted_members(CheckInitWalker* walker, TypeId type)
{
    const TypeTable* types = walker->types;
    CheckInitCounted* counted = walker->counted;
    const TypeId base = type_strip_aligned(types, type);
    const uint8_t kind = type_kind(types, base);
    const uint32_t tag = kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION ? types->types.index[type_index(base)] : UINT32_MAX;
    uint32_t result = 0;
    if (tag < counted->tag_count)
    {
        if (counted->tags[tag] == 0)
        {
            const uint32_t begin = types->tags.member_begin[tag];
            uint32_t found = 0;
            for (uint32_t m = begin; m < begin + types->tags.member_count[tag]; m += 1)
            {
                found += check_init_counted_member(types, m);
            }
            counted->tags[tag] = found + 1;
        }
        result = counted->tags[tag] - 1;
    }
    return result;
}

// Whether traced member `member`'s pointee is incomplete where the walk's initializer ends, as clang's
// RequireCompleteType asks it there.
static bool check_init_counted_incomplete(const CheckInitWalker* walker, uint32_t member)
{
    const TypeTable* types = walker->types;
    const TypeId pointee = type_element(types, type_strip_aligned(types, types->members.type[member]));
    const CheckGraph* graph = walker->graph;
    const CheckContext context = {
        .tag_completions = graph != NULL ? graph->tag_completions : NULL,
        .tag_completion_count = graph != NULL ? graph->tag_completion_count : 0,
        .source_position = walker->source_position,
    };
    return !check_context_source_complete(types, pointee, &context);
}

static void check_init_counted_error(CheckInitWalker* walker, uint32_t token, uint32_t position, uint32_t member, TypeId record, bool implicit)
{
    CheckInitCounted* counted = walker->counted;
    if (counted->count == counted->capacity)
    {
        const uint32_t capacity = counted->capacity != 0 && counted->capacity <= UINT32_MAX / 2 ? counted->capacity * 2 : 16;
        CheckInitCountedError* errors = capacity > counted->capacity ? BUSTER_ARENA_PUSH_ARRAY(counted->arena, CheckInitCountedError, capacity) : NULL;
        if (errors != NULL && counted->count != 0)
        {
            memcpy(errors, counted->errors, (uint64_t)counted->count * sizeof(*errors));
        }
        counted->failed |= errors == NULL;
        counted->errors = errors != NULL ? errors : counted->errors;
        counted->capacity = errors != NULL ? capacity : counted->capacity;
    }
    if (counted->count < counted->capacity)
    {
        counted->errors[counted->count++] = (CheckInitCountedError){
            .token = token,
            .position = position,
            .member = member,
            .record = record,
            .completion = walker->source_position,
            .implicit = implicit,
        };
    }
}

// The first list at an offset not below `offset`, where the lists' offsets came in order, else 0.
static uint32_t check_init_counted_first(const CheckInitCounted* counted, uint64_t offset)
{
    uint32_t low = 0;
    uint32_t high = counted->ordered ? counted->list_count : 0;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        const bool below = counted->lists[middle].offset < offset;
        low = below ? middle + 1 : low;
        high = below ? high : middle;
    }
    return low;
}

// Braces or a whole value for the subobject of `bits` at `offset` replace the lists inside it.
static __attribute__((noinline, cold)) void check_init_counted_kill(CheckInitWalker* walker, uint64_t offset, uint64_t bits)
{
    CheckInitCounted* counted = walker->counted;
    for (uint32_t i = check_init_counted_first(counted, offset); i < counted->list_count && (!counted->ordered || counted->lists[i].offset - offset < bits); i += 1)
    {
        CheckInitCountedList* list = counted->lists + i;
        const uint64_t size = type_size(walker->types, list->type) * 8;
        list->alive = list->alive && !(list->offset >= offset && list->offset - offset < bits && size <= bits - (list->offset - offset));
    }
}

// The alive list of record `type` at `offset`, or UINT32_MAX.
static uint32_t check_init_counted_find(const CheckInitWalker* walker, TypeId type, uint64_t offset)
{
    const TypeTable* types = walker->types;
    const CheckInitCounted* counted = walker->counted;
    const TypeId record = type_unqualified(type_strip_aligned(types, type));
    uint32_t result = UINT32_MAX;
    for (uint32_t i = check_init_counted_first(counted, offset); i < counted->list_count && (!counted->ordered || counted->lists[i].offset <= offset); i += 1)
    {
        const CheckInitCountedList* list = counted->lists + i;
        result = list->alive && list->offset == offset && type_unqualified(type_strip_aligned(types, list->type)) == record ? i : result;
    }
    return result;
}

// A new list of record `type` at `offset`, its `members` traced members all unwritten; UINT32_MAX where the scratch is
// full.
static uint32_t check_init_counted_list(CheckInitWalker* walker, TypeId type, uint64_t offset, uint32_t members, uint32_t location)
{
    CheckInitCounted* counted = walker->counted;
    const uint32_t words = (members + 63) / 64;
    if (counted->list_count == counted->list_capacity)
    {
        const uint32_t capacity = counted->list_capacity != 0 && counted->list_capacity <= UINT32_MAX / 2 ? counted->list_capacity * 2 : 16;
        CheckInitCountedList* lists = capacity > counted->list_capacity ? BUSTER_ARENA_PUSH_ARRAY(walker->scratch, CheckInitCountedList, capacity) : NULL;
        if (lists != NULL && counted->list_count != 0)
        {
            memcpy(lists, counted->lists, (uint64_t)counted->list_count * sizeof(*lists));
        }
        counted->failed |= lists == NULL;
        counted->lists = lists != NULL ? lists : counted->lists;
        counted->list_capacity = lists != NULL ? capacity : counted->list_capacity;
    }
    if (counted->bit_capacity - counted->bit_words < words)
    {
        uint64_t capacity = counted->bit_capacity != 0 ? (uint64_t)counted->bit_capacity * 2 : 64;
        capacity = capacity < (uint64_t)counted->bit_words + words ? (uint64_t)counted->bit_words + words : capacity;
        uint64_t* bits = capacity <= UINT32_MAX ? BUSTER_ARENA_PUSH_ARRAY(walker->scratch, uint64_t, capacity) : NULL;
        if (bits != NULL && counted->bit_words != 0)
        {
            memcpy(bits, counted->bits, (uint64_t)counted->bit_words * sizeof(*bits));
        }
        counted->failed |= bits == NULL;
        counted->bits = bits != NULL ? bits : counted->bits;
        counted->bit_capacity = bits != NULL ? (uint32_t)capacity : counted->bit_capacity;
    }
    uint32_t result = UINT32_MAX;
    if (!counted->failed)
    {
        memset(counted->bits + counted->bit_words, 0, (uint64_t)words * sizeof(*counted->bits));
        counted->ordered = counted->ordered && (counted->list_count == 0 || counted->lists[counted->list_count - 1].offset <= offset);
        counted->lists[counted->list_count] = (CheckInitCountedList){
            .type = type,
            .offset = offset,
            .location = location,
            .written = counted->bit_words,
            .alive = true,
        };
        counted->bit_words += words;
        result = counted->list_count++;
    }
    return result;
}

// The walk's top frame, just pushed for `kind` at `token`: braces remember where their lists start and replace those
// inside their subobject; a record with traced members has its list, braces' a new one, an elision's or a designator's
// the one its subobject has or a new one.
static __attribute__((noinline, cold)) void check_init_counted_pushed(CheckInitWalker* walker, CheckInitCountedKind kind, uint32_t token)
{
    CheckInitCounted* counted = walker->counted;
    CheckInitFrame* frame = walker->frames + walker->depth - 1;
    if (!walker->semantic_suppressed && !counted->failed)
    {
        const uint32_t members = check_init_counted_members(walker, frame->type);
        if (kind == CHECK_INIT_COUNTED_BRACED)
        {
            check_init_counted_kill(walker, frame->offset, type_size(walker->types, frame->type) * 8);
            frame->counted_first = counted->list_count;
        }
        uint32_t list = members != 0 && kind != CHECK_INIT_COUNTED_BRACED ? check_init_counted_find(walker, frame->type, frame->offset) : UINT32_MAX;
        list = members != 0 && list == UINT32_MAX ? check_init_counted_list(walker, frame->type, frame->offset, members, token) : list;
        frame->counted = list != UINT32_MAX ? list + 1 : 0;
        frame->counted_elided = kind == CHECK_INIT_COUNTED_ELIDED;
    }
}

// The elided frames above the innermost braces took a value or braces that end at `last`: their lists end there, as
// clang's CheckImplicitInitList moves its list's end to the last initializer it took.
static __attribute__((noinline, cold)) void check_init_counted_took(CheckInitWalker* walker, uint32_t last)
{
    CheckInitCounted* counted = walker->counted;
    for (uint32_t d = walker->depth; !walker->semantic_suppressed && !counted->failed && d > 1 && !walker->frames[d - 1].braced; d -= 1)
    {
        const CheckInitFrame* frame = walker->frames + d - 1;
        if (frame->counted != 0 && frame->counted_elided)
        {
            counted->lists[frame->counted - 1].location = last;
        }
    }
}

// The number of traced members of record tag `tag` before `member`.
static uint32_t check_init_counted_ordinal(const TypeTable* types, uint32_t tag, uint32_t member)
{
    uint32_t result = 0;
    for (uint32_t m = types->tags.member_begin[tag]; m < member; m += 1)
    {
        result += check_init_counted_member(types, m);
    }
    return result;
}

// A value from `token` to `end` (exclusive) for subobject `selected`: a whole record's replaces the lists inside it; a
// traced member's is written, with clang's "cannot initialize" error at `token` where its pointee is incomplete; and the
// elisions that took it end at its last token.
static __attribute__((noinline, cold)) void check_init_counted_value(CheckInitWalker* walker, const CheckInitSelection* selected, uint32_t token, uint32_t end)
{
    CheckInitCounted* counted = walker->counted;
    const TypeTable* types = walker->types;
    if (!walker->semantic_suppressed && !counted->failed)
    {
        if (check_init_aggregate(types, selected->type))
        {
            check_init_counted_kill(walker, selected->offset, type_size(types, selected->type) * 8);
        }
        // The record whose member it is: the innermost aggregate's frame, past a braced scalar's.
        uint32_t d = walker->depth;
        while (d > 1 && !check_init_aggregate(types, walker->frames[d - 1].type))
        {
            d -= 1;
        }
        const CheckInitFrame* frame = d > 1 ? walker->frames + d - 1 : NULL;
        const uint32_t list = frame != NULL && frame->counted != 0 && counted->lists[frame->counted - 1].alive ? frame->counted - 1 : UINT32_MAX;
        const TypeId record = list != UINT32_MAX ? type_strip_aligned(types, frame->type) : 0;
        const uint32_t tag = record != 0 ? types->types.index[type_index(record)] : 0;
        const bool inside = record != 0 && frame->next < types->tags.member_count[tag];
        const uint32_t member = inside ? types->tags.member_begin[tag] + (uint32_t)frame->next : 0;
        if (inside && check_init_counted_member(types, member) && selected->offset == frame->offset + types->members.offset[member])
        {
            const uint32_t ordinal = check_init_counted_ordinal(types, tag, member);
            counted->bits[counted->lists[list].written + ordinal / 64] |= UINT64_C(1) << (ordinal % 64);
            if (check_init_counted_incomplete(walker, member))
            {
                check_init_counted_error(walker, token, token, member, frame->type, false);
            }
        }
        check_init_counted_took(walker, end - 1);
    }
}

// The designation from `token` to `end` made the lists from `first` on: each ends where its value does, as the
// designated initializer's end is the end of the list clang makes for it.
static __attribute__((noinline, cold)) void check_init_counted_designated(CheckInitWalker* walker, uint32_t first, uint32_t token, uint32_t end)
{
    CheckInitCounted* counted = walker->counted;
    const uint32_t stop = token < end ? check_init_expression_end(walker->parser, token, end) : token;
    for (uint32_t i = first; stop > token && i < counted->list_count; i += 1)
    {
        counted->lists[i].location = stop - 1;
    }
}

// An implicit error's member at `offset`, in the bits of its subobject, which orders those of one fill.
typedef struct CheckInitCountedMissing CheckInitCountedMissing;
struct CheckInitCountedMissing
{
    uint64_t offset;
    uint32_t list;
    uint32_t member;
};

// The braces of the top frame close at `token`: their own list ends there, and every list made inside them that is still
// alive is filled in, each traced member it leaves out whose pointee is incomplete an implicit error, in clang's order
// (its FillInEmptyInitializations': by the members' offsets through the subobjects), then those lists are done.
static __attribute__((noinline, cold)) void check_init_counted_close(CheckInitWalker* walker, uint32_t token)
{
    CheckInitCounted* counted = walker->counted;
    const TypeTable* types = walker->types;
    const CheckInitFrame* closing = walker->frames + walker->depth - 1;
    if (!walker->semantic_suppressed && !counted->failed)
    {
        if (closing->counted != 0)
        {
            counted->lists[closing->counted - 1].location = token;
        }
        const uint64_t mark = walker->scratch->length;
        uint32_t missing = 0;
        for (uint32_t pass = 0; pass < 2; pass += 1)
        {
            CheckInitCountedMissing* found = pass == 1 && missing != 0 ? BUSTER_ARENA_PUSH_ARRAY(walker->scratch, CheckInitCountedMissing, 2 * (uint64_t)missing) : NULL;
            counted->failed |= pass == 1 && missing != 0 && found == NULL;
            uint32_t count = 0;
            // Braces with a designator that named no member (CheckInitFrame.member_failed, #1842) fill nothing in: clang's
            // InitListChecker has an error there.
            for (uint32_t i = closing->counted_first; !counted->failed && !closing->member_failed && i < counted->list_count; i += 1)
            {
                const CheckInitCountedList* list = counted->lists + i;
                const TypeId record = list->alive ? type_strip_aligned(types, list->type) : 0;
                const uint32_t tag = record != 0 ? types->types.index[type_index(record)] : 0;
                const uint32_t begin = record != 0 ? types->tags.member_begin[tag] : 0;
                const uint32_t members = record != 0 ? types->tags.member_count[tag] : 0;
                uint32_t ordinal = 0;
                for (uint32_t m = begin; m < begin + members; m += 1)
                {
                    const bool traced = check_init_counted_member(types, m);
                    const bool written = traced && (counted->bits[list->written + ordinal / 64] >> (ordinal % 64) & 1) != 0;
                    if (traced && !written && check_init_counted_incomplete(walker, m))
                    {
                        if (found != NULL)
                        {
                            found[count] = (CheckInitCountedMissing){ .offset = list->offset + types->members.offset[m], .list = i, .member = m };
                        }
                        count += 1;
                    }
                    ordinal += traced;
                }
            }
            missing = pass == 0 ? count : missing;
            // In member order: a bottom-up merge sort, stable, through the spare half.
            CheckInitCountedMissing* from = found;
            CheckInitCountedMissing* to = found != NULL ? found + count : NULL;
            for (uint32_t width = 1; found != NULL && width < count; width *= 2)
            {
                for (uint32_t left = 0; left < count; left += 2 * width)
                {
                    const uint32_t middle = left + width < count ? left + width : count;
                    const uint32_t last = middle + width < count ? middle + width : count;
                    uint32_t a = left;
                    uint32_t b = middle;
                    for (uint32_t k = left; k < last; k += 1)
                    {
                        const bool take_a = a < middle && (b >= last || from[a].offset <= from[b].offset);
                        to[k] = take_a ? from[a] : from[b];
                        a += take_a;
                        b += !take_a;
                    }
                }
                CheckInitCountedMissing* swap = from;
                from = to;
                to = swap;
            }
            for (uint32_t k = 0; found != NULL && k < count; k += 1)
            {
                const CheckInitCountedList* list = counted->lists + from[k].list;
                check_init_counted_error(walker, list->location, token, from[k].member, list->type, true);
            }
        }
        arena_pop_to(walker->scratch, mark);
        for (uint32_t i = closing->counted_first; i < counted->list_count; i += 1)
        {
            counted->lists[i].alive = false;
        }
    }
}

static uint32_t check_init_node(CheckInitWalker* walker, uint32_t begin, uint32_t end)
{
    uint32_t result = BUSTER_CHECK_NONE;
    if (walker->expressions != NULL)
    {
        uint32_t first = 0;
        uint32_t last = walker->expression_count;
        while (first < last)
        {
            const uint32_t middle = first + (last - first) / 2;
            if (walker->expressions[middle].first < end)
            {
                first = middle + 1;
            }
            else
            {
                last = middle;
            }
        }
        if (first != 0 && walker->expressions[first - 1].end > begin)
        {
            result = walker->expressions[first - 1].node;
        }
    }
    else if (walker->token_nodes != 0 && walker->stream != 0)
    {
        for (uint32_t token = begin; token < end; token += 1)
        {
            const bool bounded = walker->token_nodes_count != 0;
            const bool present = !bounded || (token >= walker->token_nodes_first && token - walker->token_nodes_first < walker->token_nodes_count);
            const uint32_t node = present ? walker->token_nodes[token - walker->token_nodes_first] : BUSTER_CHECK_NONE;
            if (node < walker->stream->count && (result == BUSTER_CHECK_NONE || node > result))
            {
                result = node;
            }
        }
    }
    return result;
}

// Excess values are parsed expressions even though they never initialize storage. A rejected declaration drops
// them from the ordinary warning walk; retain their comma nodes without creating conversions or writes. Compound
// literals own their initializer's completion and are diagnosed separately, so their bodies are skipped here.
static void check_init_excess_commas(CheckInitWalker* walker, uint32_t begin, uint32_t end)
{
    CheckInitFailureSink* failures = walker->failures;
    const CheckGraph* graph = walker->graph;
    const Parser* parser = walker->parser;
    const uint32_t* nodes = walker->token_nodes;
    const uint32_t first = walker->token_nodes_first;
    const uint32_t count = walker->token_nodes_count;
    for (uint32_t token = begin; failures != NULL && graph != NULL && nodes != NULL && token < end; token += 1)
    {
        if (parser->tree.roles[token] == PARSE_ROLE_OPEN_COMPOUND_BODY)
        {
            token = check_init_excess_end(parser, token + 1, end);
        }
        else
        {
            const bool present = count == 0 || (token >= first && token - first < count);
            const uint32_t node = present ? nodes[token - first] : BUSTER_CHECK_NONE;
            if (node < failures->root_count && node < graph->count && graph->ops[node] == CHECK_OP_COMMA && failures->roots[node] == 0)
            {
                failures->roots[node] = failures->completion;
            }
        }
    }
}

static bool check_init_index(CheckInitWalker* walker, uint32_t begin, uint32_t end, uint64_t* index)
{
    bool valid = false;
    if (walker->infer || (walker->const_values != NULL && walker->indices != NULL))
    {
        valid = walker->indices != 0 && walker->index_valid != 0 && walker->index_valid[begin] != 0;
        if (valid)
        {
            *index = walker->indices[begin];
        }
    }
    else
    {
        // The source adapter may fold an early array-bound/designator expression onto its closing bracket.
        const uint32_t node = check_init_node(walker, begin + 1, end + 1);
        if (node == BUSTER_CHECK_NONE || walker->stream->diagnostics[node] != CHECK_DIAG_NONE)
        {
            check_init_fail(walker, CHECK_INIT_CHECK_FAILED, begin);
        }
        else
        {
            const CheckValue checked_value = check_stream_value(walker->stream, node);
            const CheckValue* value = &checked_value;
            uint32_t width = 0;
            bool is_signed = false;
            valid = value->constant_kind == CHECK_CONSTANT_INTEGER && (value->flags & BUSTER_CHECK_ICE) != 0 &&
                    value->fault == CHECK_FAULT_NONE && (value->flags & BUSTER_CHECK_SIDE_EFFECT) == 0 &&
                    check_action_integer_type(walker->types, value->type, &width, &is_signed) &&
                    (!is_signed || ((value->integer >> (width - 1)) & 1) == 0) && value->integer <= UINT64_MAX;
            if (valid)
            {
                *index = (uint64_t)value->integer;
            }
        }
    }
    return valid;
}

// Revisit range targets through the ordinary subobject cursor, rather than copying a template of writes:
// earlier union members can differ at each destination. Repeated VALUE parts retain the same checked node,
// so a runtime consumer evaluates a range's expression once and uses that value at every destination.
static void check_init_repeat(CheckInitWalker* walker, uint32_t* position, bool* after_value)
{
    bool active = true;
    while (active && *after_value && walker->repeat != 0)
    {
        CheckInitRepeat* repeat = walker->repeat;
        bool complete = walker->depth <= repeat->target_depth;
        if (!complete)
        {
            bool implicit = true;
            for (uint32_t i = repeat->target_depth; implicit && i < walker->depth; i += 1)
            {
                implicit = !walker->frames[i].braced;
            }
            const uint8_t kind = walker->parser->tokens.kinds[*position];
            const uint8_t next = *position + 1 < walker->parser->tokens.count ? walker->parser->tokens.kinds[*position + 1] : PARSE_KIND_COMMA;
            if (implicit && (kind == PARSE_KIND_R_BRACE ||
                (kind == PARSE_KIND_COMMA && (next == PARSE_KIND_L_SQUARE || next == PARSE_KIND_PERIOD ||
                 check_init_old_style_designator(walker->parser, *position + 1, walker->parser->tokens.count)))))
            {
                walker->depth = repeat->target_depth;
                check_init_advance(walker);
                complete = true;
            }
        }
        if (!complete)
        {
            active = false;
        }
        else
        {
            if (repeat->stop == BUSTER_CHECK_NONE)
            {
                repeat->stop = *position;
            }
            if (*position != repeat->stop)
            {
                check_init_fail(walker, CHECK_INIT_INVALID, *position);
                active = false;
            }
        }
        CheckInitRange* advance = 0;
        for (CheckInitRange* range = active ? repeat->first : 0; range != 0; range = range->next)
        {
            if (range->current < range->last)
            {
                advance = range;
            }
        }
        if (advance != 0)
        {
            advance->current += 1;
            for (CheckInitRange* range = advance->next; range != 0; range = range->next)
            {
                range->current = range->first;
            }
            walker->depth = repeat->depth;
            *position = repeat->token;
            *after_value = false;
        }
        else if (active)
        {
            walker->repeat = repeat->previous;
        }
    }
}

// The initializer cursor needs the record's own member, not the final named leaf: entering each anonymous member
// preserves brace elision, union selection and the next positional initializer. The type index already stores that
// first step. Its construction belongs to type_record_define; this read-only lookup allocates no new index or path.
// The source reader rejects conflicting direct/promoted names before it completes a record (check_input_record_names).
static uint32_t check_init_member(const TypeTable* types, uint32_t tag, uint32_t name, bool scalar)
{
    const uint32_t begin = types->tags.member_begin[tag];
    const uint32_t count = types->tags.member_count[tag];
    const uint32_t lookup = types->tags.lookup[tag];
    const uint32_t* const names = types->members.name;
    uint32_t member = 0;
    if (lookup == 0)
    {
        member = scalar ? type_lookup_scan_scalar(names, begin, count, name) : type_lookup_scan(names, begin, count, name);
    }
    else if (lookup != BUSTER_TYPE_LOOKUP_WALK)
    {
        const uint32_t log2 = types->tags.lookup_log2[tag];
        member = scalar ? type_lookup_probe_scalar(types->lookup.buckets, lookup, log2, name) :
                          type_lookup_probe(types->lookup.buckets, lookup, log2, name);
    }
    else
    {
        // Preserve the existing capacity fallback, including direct members before anonymous members. The type
        // table and its columns stay unchanged while the inner lookup uses its separate scratch arena.
        member = type_lookup_scan_scalar(names, begin, count, name);
        const uint8_t* const flags = types->members.flags;
        const TypeId* const member_types = types->members.type;
        for (uint32_t i = 0; i < count && member == 0; i += 1)
        {
            if (names[begin + i] == 0 && (flags[begin + i] & BUSTER_TYPE_MEMBER_BIT_FIELD) == 0)
            {
                uint64_t offset = 0;
                uint32_t qualifiers = 0;
                const uint32_t inner = scalar ? type_lookup_member_scalar(types, member_types[begin + i], name, &offset, &qualifiers) :
                                               type_lookup_member(types, member_types[begin + i], name, &offset, &qualifiers);
                if (inner != 0 && inner != BUSTER_TYPE_MEMBER_UNKNOWN)
                {
                    member = begin + i;
                }
            }
        }
    }
    return member;
}

// A designator whose kind its current object of type `type` doesn't take (#2202): the driver words it as clang's
// "array designator cannot initialize non-array type" or "field designator cannot initialize a non-struct, non-union type".
static void check_init_designator_kind(CheckInitWalker* walker, CheckInitStatus status, uint32_t token, TypeId type)
{
    if (walker->result->status == CHECK_INIT_OK)
    {
        walker->result->failed_type = type;
    }
    check_init_fail(walker, status, token);
}

// A field designator `name_token` that names no member of `record` in a diagnostic walk (#1842): clang's error, kept with
// the walk's other recovered failures, after which the walk goes on as clang's InitListChecker does
// (CheckDesignatedInitializer returns before it moves the list's next member). Every list open here has the error, the
// designation's value is skipped (`skipped`) and the list's next element is the one before the designation. False, as
// before, where the walk keeps no failures, a GNU range repeats the designation, or the sink is full.
static bool check_init_skip_member(CheckInitWalker* walker, uint32_t name_token, TypeId record, bool ranged)
{
    CheckInitFailureSink* failures = walker->failures;
    const bool recover = failures != NULL && !walker->infer && walker->result->status == CHECK_INIT_OK && !ranged && walker->repeat == 0 &&
                         name_token < failures->token_count && (failures->seen[name_token] || failures->count < failures->capacity);
    if (recover)
    {
        const CheckInitFailure failure = {
            .status = CHECK_INIT_MEMBER,
            .failed_type = record,
            .failed_declaration = failures->declaration,
            .token = name_token,
            .completion = failures->completion,
        };
        if (!walker->recovered)
        {
            walker->first_failure = failure;
        }
        walker->recovered = true;
        if (!failures->seen[name_token])
        {
            failures->failures[failures->count++] = failure;
            failures->seen[name_token] = 1;
        }
        for (uint32_t d = 0; d < walker->depth; d += 1)
        {
            walker->frames[d].failed = true;
            walker->frames[d].member_failed = true;
        }
        walker->skipped = true;
    }
    return recover;
}

// The end of the designation's value from `token` that a failed designator skips (check_init_skip_member): past its
// braces, or its expression.
static uint32_t check_init_skip_value(const Parser* parser, uint32_t token, uint32_t end)
{
    uint32_t result = token;
    if (token < end && parser->tokens.kinds[token] == PARSE_KIND_L_BRACE)
    {
        uint32_t depth = 0;
        do
        {
            const uint8_t kind = parser->tokens.kinds[result];
            depth += kind == PARSE_KIND_L_BRACE;
            depth -= kind == PARSE_KIND_R_BRACE;
            result += 1;
        } while (result < end && depth != 0);
    }
    else
    {
        result = check_init_expression_end(parser, token, end);
    }
    return result;
}

// Whether the braced list a designator would designate is one a string literal has filled (#4365): its designation is
// an excess element, which clang's InitListChecker ignores with -Wexcess-initializers, keeping the string's bytes.
static bool check_init_string_filled(const CheckInitWalker* walker)
{
    uint32_t depth = walker->depth;
    while (depth > 1 && !walker->frames[depth - 1].braced)
    {
        depth -= 1;
    }
    return walker->frames[depth - 1].string_filled;
}

static void check_init_designate(CheckInitWalker* walker, uint32_t* position, uint32_t end)
{
    const Parser* parser = walker->parser;
    const bool scalar = BUSTER_SCALAR_PATH(parser->options.scalar);
    uint32_t token = *position;
    const bool old_style = check_init_old_style_designator(parser, token, end);
    // Whether a brace elision's list was open here: the designation ends it, and its member is behind the list's place.
    const bool elided = walker->depth > 1 && !walker->frames[walker->depth - 1].braced;
    while (walker->depth > 1 && !walker->frames[walker->depth - 1].braced)
    {
        walker->depth -= 1;
    }
    const CheckInitFrame* list = &walker->frames[walker->depth - 1];
    const uint8_t list_kind = type_kind(walker->types, type_strip_aligned(walker->types, list->type));
    if (!list->braced)
    {
        check_init_fail(walker, CHECK_INIT_INVALID, token);
    }
    else if (list_kind != BUSTER_TYPE_KIND_ARRAY && list_kind != BUSTER_TYPE_KIND_INCOMPLETE_ARRAY && list_kind != BUSTER_TYPE_KIND_STRUCT &&
             list_kind != BUSTER_TYPE_KIND_UNION)
    {
        // A designation in a scalar's or a vector's braces (#2202): clang's "initialization of non-aggregate type T with a
        // designated initializer list", at the list's `{`, which the driver moves to the declarator for the outermost list.
        uint32_t open = token;
        uint32_t depth = 0;
        bool found = false;
        while (open > 0 && !found)
        {
            open -= 1;
            const uint8_t kind = parser->tokens.kinds[open];
            const bool closing = kind == PARSE_KIND_R_BRACE || kind == PARSE_KIND_R_PAREN || kind == PARSE_KIND_R_SQUARE;
            const bool opening = kind == PARSE_KIND_L_BRACE || kind == PARSE_KIND_L_PAREN || kind == PARSE_KIND_L_SQUARE;
            found = opening && depth == 0 && kind == PARSE_KIND_L_BRACE;
            depth += closing ? 1u : 0u;
            depth -= opening && depth != 0 ? 1u : 0u;
        }
        check_init_designator_kind(walker, CHECK_INIT_NON_AGGREGATE_DESIGNATOR, found ? open : token, list->type);
    }
    const uint32_t base_depth = walker->depth;
    CheckInitRepeat* repeat = walker->repeat != 0 && walker->repeat->token == token ? walker->repeat : 0;
    const bool replay = repeat != 0;
    CheckInitRange* range = replay ? repeat->first : 0;
    // The list's place before the designation, which a failed one leaves as it was (check_init_skip_member).
    const uint64_t base_next = walker->frames[base_depth - 1].next;
    const uint32_t base_designator = walker->frames[base_depth - 1].designator;
    bool ranged = false;
    bool more = true;
    uint32_t designators = 0;
    while (more && !walker->skipped && token < end && walker->result->status == CHECK_INIT_OK)
    {
        designators += 1;
        CheckInitFrame* frame = &walker->frames[walker->depth - 1];
        const TypeId type = type_strip_aligned(walker->types, frame->type);
        const uint8_t kind = type_kind(walker->types, type);
        frame->designator = token;
        if (parser->tokens.kinds[token] == PARSE_KIND_L_SQUARE)
        {
            uint32_t close = token + 1;
            uint32_t depth = 1;
            // The parentheses open in the designator: a prototype's `...` in one (`[sizeof(int (*)(int, ...))]`, #3744)
            // is no range's.
            uint32_t groups = 0;
            uint32_t ellipsis = BUSTER_CHECK_NONE;
            while (close < end && depth != 0)
            {
                const uint8_t inner = parser->tokens.kinds[close];
                if (depth == 1 && groups == 0 && inner == PARSE_KIND_ELLIPSIS)
                {
                    ellipsis = close;
                }
                depth += inner == PARSE_KIND_L_SQUARE;
                depth -= inner == PARSE_KIND_R_SQUARE;
                groups += inner == PARSE_KIND_L_PAREN;
                groups -= inner == PARSE_KIND_R_PAREN && groups != 0;
                close += depth != 0;
            }
            uint64_t index = 0;
            uint64_t last = 0;
            ranged = ranged || ellipsis != BUSTER_CHECK_NONE;
            if (kind != BUSTER_TYPE_KIND_ARRAY && kind != BUSTER_TYPE_KIND_INCOMPLETE_ARRAY)
            {
                check_init_designator_kind(walker, CHECK_INIT_ARRAY_DESIGNATOR, token, frame->type);
            }
            else if (close == end || !check_init_index(walker, token, ellipsis != BUSTER_CHECK_NONE ? ellipsis : close, &index) ||
                     (ellipsis != BUSTER_CHECK_NONE && (!check_init_index(walker, ellipsis, close, &last) || last < index)))
            {
                check_init_fail(walker, CHECK_INIT_INVALID, token);
            }
            else
            {
                last = ellipsis == BUSTER_CHECK_NONE ? index : last;
                frame->next = last;
                CheckInitSelection final = { 0 };
                if (!check_init_select(walker, frame, &final))
                {
                    check_init_fail(walker, CHECK_INIT_INVALID, token);
                }
                else if (walker->infer)
                {
                    // Only the highest target can enlarge the inferred outer extent.
                    index = last;
                }
                else if (last > index)
                {
                    if (!replay)
                    {
                        if (repeat == 0)
                        {
                            repeat = BUSTER_ARENA_PUSH_ARRAY(walker->scratch, CheckInitRepeat, 1);
                            if (repeat != 0)
                            {
                                *repeat = (CheckInitRepeat){
                                    .previous = walker->repeat,
                                    .token = *position,
                                    .stop = BUSTER_CHECK_NONE,
                                    .depth = base_depth,
                                };
                                walker->repeat = repeat;
                            }
                        }
                        range = BUSTER_ARENA_PUSH_ARRAY(walker->scratch, CheckInitRange, 1);
                        if (repeat != 0 && range != 0)
                        {
                            *range = (CheckInitRange){
                                .first = index,
                                .last = last,
                                .current = index,
                                .token = token,
                            };
                            if (repeat->last == 0)
                            {
                                repeat->first = range;
                            }
                            else
                            {
                                repeat->last->next = range;
                            }
                            repeat->last = range;
                        }
                    }
                    if (repeat == 0 || range == 0)
                    {
                        check_init_fail(walker, CHECK_INIT_RESOURCE, token);
                    }
                    else if (range->token != token)
                    {
                        check_init_fail(walker, CHECK_INIT_INVALID, token);
                    }
                    else
                    {
                        index = range->current;
                        range = range->next;
                    }
                }
                frame->next = index;
                token = close + 1;
            }
        }
        else if (parser->tokens.kinds[token] == PARSE_KIND_PERIOD || old_style)
        {
            const uint32_t name_token = token + !old_style;
            const TypeId field_type = frame->type;
            if (kind != BUSTER_TYPE_KIND_STRUCT && kind != BUSTER_TYPE_KIND_UNION)
            {
                check_init_designator_kind(walker, CHECK_INIT_FIELD_DESIGNATOR, old_style ? name_token : token, field_type);
            }
            else if (name_token >= end || parser->tokens.kinds[name_token] != PARSE_KIND_IDENTIFIER)
            {
                check_init_fail(walker, CHECK_INIT_INVALID, token);
            }
            else
            {
                const uint32_t name = parser->tokens.names[name_token];
                bool found = false;
                while (!found && !walker->skipped && walker->result->status == CHECK_INIT_OK)
                {
                    frame = &walker->frames[walker->depth - 1];
                    const TypeId record = type_strip_aligned(walker->types, frame->type);
                    const uint32_t tag = walker->types->types.index[type_index(record)];
                    const uint32_t begin = walker->types->tags.member_begin[tag];
                    const uint32_t member = check_init_member(walker->types, tag, name, scalar);
                    found = member != 0 && walker->types->members.name[member] == name;
                    if (found)
                    {
                        check_init_member_use(walker, member, token + 1);
                    }
                    if (member == 0)
                    {
                        // Recovered where it can be: the designation's rest and its value are skipped below.
                        if (!check_init_skip_member(walker, name_token, field_type, ranged))
                        {
                            check_init_fail(walker, CHECK_INIT_MEMBER, name_token);
                            walker->result->failed_type = field_type;
                        }
                    }
                    else
                    {
                        frame->designator = token;
                        frame->next = member - begin;
                        if (!found)
                        {
                            CheckInitSelection selected = { 0 };
                            if (check_init_select(walker, frame, &selected))
                            {
                                check_init_used(walker, frame, token, true);
                                if (check_init_push(walker, &selected, false, token) && __builtin_expect(walker->counted != NULL, 0))
                                {
                                    check_init_counted_pushed(walker, CHECK_INIT_COUNTED_DESIGNATED, token);
                                }
                            }
                            else
                            {
                                check_init_fail(walker, CHECK_INIT_INVALID, token);
                            }
                        }
                    }
                }
                token += old_style ? 1 : 2;
            }
        }
        else
        {
            check_init_fail(walker, CHECK_INIT_INVALID, token);
        }
        if (walker->result->status == CHECK_INIT_OK && !walker->skipped)
        {
            CheckInitSelection selected = { 0 };
            frame = &walker->frames[walker->depth - 1];
            if (!check_init_select(walker, frame, &selected))
            {
                check_init_fail(walker, CHECK_INIT_INVALID, token);
            }
            else
            {
                check_init_used(walker, frame, token, true);
                more = token < end && (parser->tokens.kinds[token] == PARSE_KIND_PERIOD || parser->tokens.kinds[token] == PARSE_KIND_L_SQUARE);
                if (more)
                {
                    const uint8_t selected_kind = type_kind(walker->types, type_strip_aligned(walker->types, selected.type));
                    const bool square = parser->tokens.kinds[token] == PARSE_KIND_L_SQUARE;
                    const bool fits = square ? selected_kind == BUSTER_TYPE_KIND_ARRAY || selected_kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY :
                                               selected_kind == BUSTER_TYPE_KIND_STRUCT || selected_kind == BUSTER_TYPE_KIND_UNION;
                    if (!fits)
                    {
                        // The next designator of the wrong kind for the subobject this one selected (#2202).
                        check_init_designator_kind(walker, square ? CHECK_INIT_ARRAY_DESIGNATOR : CHECK_INIT_FIELD_DESIGNATOR, token, selected.type);
                    }
                    else if (!check_init_aggregate(walker->types, selected.type) || selected_kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY)
                    {
                        check_init_fail(walker, CHECK_INIT_INVALID, token);
                    }
                    else if (check_init_push(walker, &selected, false, token) && __builtin_expect(walker->counted != NULL, 0))
                    {
                        check_init_counted_pushed(walker, CHECK_INIT_COUNTED_DESIGNATED, token);
                    }
                }
            }
        }
    }
    if (walker->skipped)
    {
        // A designator that names no member (check_init_skip_member): the designation's later designators and its `=` are
        // skipped, and the list keeps its place.
        while (token < end && (parser->tokens.kinds[token] == PARSE_KIND_PERIOD || parser->tokens.kinds[token] == PARSE_KIND_L_SQUARE))
        {
            uint32_t depth = 0;
            const bool square = parser->tokens.kinds[token] == PARSE_KIND_L_SQUARE;
            do
            {
                depth += parser->tokens.kinds[token] == PARSE_KIND_L_SQUARE;
                depth -= parser->tokens.kinds[token] == PARSE_KIND_R_SQUARE;
                token += 1;
            } while (square && token < end && depth != 0);
            token += !square && token < end && parser->tokens.kinds[token] == PARSE_KIND_IDENTIFIER;
        }
        token += token < end && (parser->tokens.kinds[token] == PARSE_KIND_EQUAL || (old_style && parser->tokens.kinds[token] == PARSE_KIND_COLON));
        // As clang's: past a brace elision's member, which the designation ended, and past a union's members, which
        // count the failed designation as their initialized one (CheckStructUnionTypes' InitializedSomething).
        CheckInitFrame* base = &walker->frames[base_depth - 1];
        const TypeId base_type = type_strip_aligned(walker->types, base->type);
        const bool base_union = !base->wrapper && type_kind(walker->types, base_type) == BUSTER_TYPE_KIND_UNION;
        walker->depth = base_depth;
        base->next = base_union ? walker->types->tags.member_count[walker->types->types.index[type_index(base_type)]] : base_next + (elided ? 1 : 0);
        base->designator = base_designator;
    }
    else if (walker->result->status == CHECK_INIT_OK)
    {
        // GNU's obsolete `[index] value` (and `[first ... last] value`): a designation of one array designator may
        // leave out its `=`, as clang (ext_gnu_missing_equal_designator) and GCC take it; the parser refused the rest.
        const bool equal = token < end && (parser->tokens.kinds[token] == PARSE_KIND_EQUAL ||
                                           (old_style && parser->tokens.kinds[token] == PARSE_KIND_COLON));
        const bool gnu = token < end && designators == 1 && parser->tokens.kinds[*position] == PARSE_KIND_L_SQUARE;
        if (!equal && !gnu)
        {
            check_init_fail(walker, CHECK_INIT_INVALID, token);
        }
        else
        {
            token += equal;
            if (repeat != 0 && !replay)
            {
                repeat->target_depth = walker->depth;
            }
        }
    }
    *position = token;
}

// Both identities are already indexed by the reader. In particular, an ordinary nonstring initializer never
// searches the unit's literal pool, and an array-valued parenthesized string resolves through its original object.
// Always inlined (#880), as profile-guided builds do; hot caller: check_init_walk.
static inline __attribute__((always_inline)) const CheckInitString* check_init_string(CheckInitWalker* walker, uint32_t begin, uint32_t end, uint32_t node)
{
    const CheckInitString* result = 0;
    uint32_t object = 0;
    if (node != BUSTER_CHECK_NONE)
    {
        const CheckValue checked_value = check_stream_value(walker->stream, node);
        const CheckValue* value = &checked_value;
        if (type_kind(walker->types, type_strip_aligned(walker->types, value->type)) == BUSTER_TYPE_KIND_ARRAY && value->offset == 0)
        {
            object = value->object;
        }
    }
    if (object != 0 && object <= walker->parser->tokens.count && check_sparse_present(walker->string_ids))
    {
        const uint32_t index = check_sparse_get(walker->string_ids, object - 1);
        if (index < walker->string_count && !walker->strings[index].predefined && walker->strings[index].object == object)
        {
            result = walker->strings + index;
        }
    }
    if (result == 0 && begin < end && check_sparse_present(walker->string_ids))
    {
        const uint32_t index = check_sparse_get(walker->string_ids, begin);
        bool literal_only = index < walker->string_count && !walker->strings[index].predefined &&
                            walker->strings[index].token >= begin && walker->strings[index].token < end;
        for (uint32_t token = begin; literal_only && token < end; token += 1)
        {
            literal_only = walker->parser->tokens.kinds[token] == PARSE_KIND_STRING;
        }
        if (literal_only)
        {
            result = walker->strings + index;
        }
    }
    return result;
}

static bool check_init_character(TypeId type)
{
    return type == BUSTER_TYPE_CHAR || type == BUSTER_TYPE_SCHAR || type == BUSTER_TYPE_UCHAR;
}

static uint32_t check_init_compound(CheckInitWalker* walker, const CheckInitSelection* selected, uint32_t begin, uint32_t end,
                                    uint32_t node, TypeId* root_type, uint64_t* source_offset)
{
    const TypeId destination = selected->type;
    CheckInitSelection value_selection = *selected;
    if (type_kind(walker->types, type_strip_aligned(walker->types, selected->type)) == BUSTER_TYPE_KIND_ATOMIC)
    {
        value_selection.type = type_conversion_operand(walker->types, selected->type);
        selected = &value_selection;
    }
    uint32_t opener = BUSTER_CHECK_NONE;
    const uint8_t kind = type_kind(walker->types, type_strip_aligned(walker->types, selected->type));
    const bool record = kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION || check_vector_type(walker->types, selected->type);
    if (!walker->infer && node < walker->stream->count && check_vector_type(walker->types, selected->type))
    {
        const CheckAction action = {
            .op = CHECK_OP_INITIALIZE,
            .operands = { check_stream_value(walker->stream, node) },
            .type = destination,
            .node = node,
            .context = check_init_context(walker, node, begin),
        };
        CheckActionResult checked = { 0 };
        check_action_scalar(walker->types, &action, &checked);
        if (checked.diagnostic != CHECK_DIAG_NONE)
        {
            check_init_fail(walker, checked.diagnostic == CHECK_DIAG_RESOURCE ? CHECK_INIT_RESOURCE : CHECK_INIT_INVALID, begin);
        }
    }
    // A compound literal of block scope too, an automatic object, whose value clang folds into a static object's
    // initializer as GNU C does: the walk copies its body's parts, each of which the static destination requires to be
    // constant (`static const S g[] = { (S){ "a", 1 } };` in a function, but not `(S){ n }`).
    if (walker->result->status == CHECK_INIT_OK && !walker->infer && walker->constants == NULL && walker->static_storage && record && node != BUSTER_CHECK_NONE &&
        check_stream_category(walker->stream, node) == CHECK_LVALUE)
    {
        for (uint32_t token = begin; token < end && opener == BUSTER_CHECK_NONE; token += 1)
        {
            if (walker->parser->tree.roles[token] == PARSE_ROLE_OPEN_COMPOUND_BODY)
            {
                const uint32_t close = walker->parser->tree.parents[token];
                const uint32_t root = close > token && close < end ? check_init_node(walker, close, close + 1) : BUSTER_CHECK_NONE;
                const CheckValue checked_value = check_stream_value(walker->stream, node);
                const CheckValue* value = &checked_value;
                bool member_path = root != BUSTER_CHECK_NONE;
                for (uint32_t tail = close + 1; member_path && tail < end;)
                {
                    if (walker->parser->tokens.kinds[tail] == PARSE_KIND_R_PAREN)
                    {
                        tail += 1;
                    }
                    else if (walker->parser->tokens.kinds[tail] == PARSE_KIND_PERIOD && tail + 1 < end &&
                             walker->parser->tokens.kinds[tail + 1] == PARSE_KIND_IDENTIFIER)
                    {
                        tail += 2;
                    }
                    else
                    {
                        member_path = false;
                    }
                }
                if (member_path && check_stream_object(walker->stream, root) == value->object && value->offset >= 0)
                {
                    const TypeId type = check_stream_type(walker->stream, root);
                    const uint64_t size = type_size(walker->types, type);
                    const uint64_t selected_size = type_size(walker->types, selected->type);
                    if ((uint64_t)value->offset <= size && selected_size <= size - (uint64_t)value->offset && size <= UINT64_MAX / 8)
                    {
                        opener = token;
                        *root_type = type;
                        *source_offset = (uint64_t)value->offset * 8;
                    }
                }
            }
        }
    }
    return opener;
}

// A constant record expression can select a nested subobject of a compound literal. Plan its complete source
// body in the same iterative walk, then retain only writes that intersect that subobject and translate their
// offsets. Source union state stays separate until the selected subobject's active members are transferred.
static void check_init_finish_copy(CheckInitWalker* walker, const CheckInitCopy* copy, uint32_t token)
{
    CheckInitUnion* source_unions = walker->unions;
    const uint32_t source_capacity = walker->union_capacity;
    walker->unions = copy->unions;
    walker->union_count = copy->union_count;
    walker->union_capacity = copy->union_capacity;
    const uint64_t limit = copy->source + copy->bits;
    const uint32_t count = walker->result->count;
    uint32_t written = copy->first;
    for (uint32_t i = copy->first; walker->result->status == CHECK_INIT_OK && i < count; i += 1)
    {
        CheckInitPart part = walker->result->parts[i];
        uint64_t bits = 0;
        const CheckInitStatus status = check_initializer_part_bits(walker->types, &part, &bits);
        if (status != CHECK_INIT_OK)
        {
            check_init_fail(walker, status, part.token);
        }
        else if (part.bit_offset < limit && part.bit_offset + bits > copy->source)
        {
            const uint64_t begin = part.bit_offset > copy->source ? part.bit_offset : copy->source;
            const uint64_t end = part.bit_offset + bits < limit ? part.bit_offset + bits : limit;
            if (begin != part.bit_offset || end != part.bit_offset + bits)
            {
                if (part.kind == CHECK_INIT_CLEAR)
                {
                    part.bit_width = (begin % 8 == 0 && end % 8 == 0) ? 0 : (uint32_t)(end - begin);
                    part.byte_count = part.bit_width == 0 ? (end - begin) / 8 : 0;
                }
                else if (part.kind == CHECK_INIT_BYTES && begin % 8 == 0 && end % 8 == 0)
                {
                    part.bytes += (begin - part.bit_offset) / 8;
                    part.byte_count = (end - begin) / 8;
                }
                else
                {
                    // Reinterpreting a fraction of a scalar representation needs an explicit target bitcast.
                    check_init_fail(walker, CHECK_INIT_UNSUPPORTED, token);
                }
            }
            if (walker->result->status == CHECK_INIT_OK)
            {
                part.bit_offset = copy->destination + begin - copy->source;
                walker->result->parts[written++] = part;
            }
        }
    }
    if (walker->result->status == CHECK_INIT_OK)
    {
        walker->result->count = written;
        arena_pop_to(walker->output, (uint64_t)((uint8_t*)(walker->result->parts + written) - walker->output->base));
        for (uint32_t i = 0; walker->result->status == CHECK_INIT_OK && i < source_capacity; i += 1)
        {
            const CheckInitUnion* source = source_unions + i;
            if (source->type != 0 && source->offset >= copy->source && source->offset < limit &&
                type_size(walker->types, source->type) <= (limit - source->offset) / 8)
            {
                const CheckInitFrame frame = {
                    .type = source->type,
                    .offset = copy->destination + source->offset - copy->source,
                    .next = source->member,
                };
                check_init_used(walker, &frame, token, false);
            }
        }
    }
}

// The type of the expression from `begin` to `end` that an inferring walk (check_initializer_infer_array, before the
// expressions are checked) reads from the tree, at the expression's root, the one token whose parent is outside it: an
// identifier's declared type, a compound literal's (at its opening parenthesis), a ?:'s from its second and third
// operands' (check_init_conditional_type: `n ? v : 0` is a vector, #555's third review) and its condition's
// (check_init_condition_type: `mask ? 1 : 2` of an extension vector is one), a parenthesized expression's, a call's
// result where it calls a function or an intrinsic by its name (an intrinsic's prototype the reader's, at the call's
// `)`), and a cast's (the reader's, at its `)`); an int, for which one stands for every scalar (the callers ask only
// whether the value is a record, a vector or neither), for a constant, a `sizeof` or `_Alignof`; a `!`'s, a `&&`'s and
// a `||`'s from their operands', an int or, of an extension vector, a vector (#555's sixth review); a subscript's, a
// member's (`.` and `->`, an extension vector's swizzle among them) and an indirection's of such an expression (`x[1]`,
// `p->a.b`, `v.x`, `*p`), from its base's type;
// a `-`, `+` or `~`'s, its
// operand's; and a binary operator's (multiplicative to bitwise or), from both operands' as check_init_binary_type
// combines them: a vector where either is one, a pointer for pointer arithmetic, and a scalar for the rest (`ha +
// (short)n` is a vector, `*(p + 1)` a struct, `(p - q) * h` a vector, `*(p + (p - (S*)q))` a struct). 0 for another
// expression (a call through a pointer's expression), which the caller leaves to the last typed token in it, and which
// check_init_binary_type takes for neither a scalar nor a pointer (#555's second review). A compound literal's own tokens (a
// member's value) don't count: `(struct L){ .target = n }` is a struct L, not n's type. One pass over the expression
// gives each of its nodes its first and last children and its opening bracket, and the walk follows them down from the
// root, so that it reads each token once however deeply the expression nests (#480's review: a rescan of the range at
// each level was quadratic). It keeps the subscripts, members and indirections it passes (in the scratch arena, at most
// one a token, so that a chain of any length keeps them all: #495's review), then applies them to the base's type from
// the innermost out, any it can't (a member of what isn't a record) making it 0. A subscript's base is either operand,
// as C has it (`p[1]` and `1[p]`): the walk takes the first, and where that one's type is no pointer or array (or it has
// none), it goes back to the subscript and takes the index instead, once (#495's review). Each such retry drops the
// steps under the subscript, whose subtree it leaves for the index's, so that each token is still read once.
// A binary operator's step and a ?:'s (CheckInitWalker's walk keeps a token's kind for the others), past every token
// kind.
#define BUSTER_CHECK_INIT_ROOT_BINARY PARSE_KIND_COUNT
#define BUSTER_CHECK_INIT_ROOT_CONDITIONAL (PARSE_KIND_COUNT + 1)
#define BUSTER_CHECK_INIT_ROOT_CONDITION (PARSE_KIND_COUNT + 2)
#define BUSTER_CHECK_INIT_ROOT_NOT (PARSE_KIND_COUNT + 3)

// A binary operator's value's type from its operands' (0 for one the walk has no type for), as far as the walk needs it,
// and 0 where they leave it open, so that an operand of no type is taken for no scalar (#555's second review):
// - a vector's where either operand is one (GNU's operators, a compare's mask among them);
// - for `+` with one pointer or array operand, that one's (in valid C the other is an integer, whatever the walk has for
//   it);
// - for `-` with a pointer or an array on the left, its type where the right one is a scalar, a scalar's where it is a
//   pointer too (a ptrdiff_t), and 0 where the walk has no type for it; a scalar's where only the right one is a pointer
//   (in valid C, the left one is one too);
// - else, where the walk has both operands' types, a scalar's (an int: a compare's, of pointers too); 0 otherwise.
static TypeId check_init_binary_type(const TypeTable* types, uint8_t operator_kind, TypeId left, TypeId right)
{
    const TypeId left_base = left != 0 ? type_strip_aligned(types, left) : 0;
    const TypeId right_base = right != 0 ? type_strip_aligned(types, right) : 0;
    const uint8_t left_kind = left_base != 0 ? type_kind(types, left_base) : 0;
    const uint8_t right_kind = right_base != 0 ? type_kind(types, right_base) : 0;
    const bool left_pointer = left_kind == BUSTER_TYPE_KIND_POINTER || type_kind_is_array(left_kind);
    const bool right_pointer = right_kind == BUSTER_TYPE_KIND_POINTER || type_kind_is_array(right_kind);
    TypeId result = 0;
    if (left_base != 0 && check_vector_type(types, left_base))
    {
        result = left;
    }
    else if (right_base != 0 && check_vector_type(types, right_base))
    {
        result = right;
    }
    else if (operator_kind == PARSE_KIND_PLUS && (left_pointer || right_pointer))
    {
        result = left_pointer && right_pointer ? 0 : left_pointer ? left : right;
    }
    else if (operator_kind == PARSE_KIND_MINUS && left_pointer)
    {
        result = right_pointer ? BUSTER_TYPE_INT : right != 0 ? left : 0;
    }
    else if (right_pointer && operator_kind == PARSE_KIND_MINUS)
    {
        result = BUSTER_TYPE_INT;
    }
    else if (left != 0 && right != 0)
    {
        result = BUSTER_TYPE_INT;
    }
    return result;
}
_Static_assert(PARSE_KIND_COUNT + 3 <= UINT8_MAX, "a step's kind fits a byte");

// A ?:'s value's type from its second and third operands' (0 for one the walk has no type for): a vector's where either
// is one (GNU C converts a scalar arm to the other's vector type); a record's, a pointer's or an array's where either is
// one (in valid C the other is a compatible record, or a pointer or a null pointer constant); a scalar's (an int) where
// both are scalars; 0 otherwise, where an arm of no type leaves it open.
static TypeId check_init_conditional_type(const TypeTable* types, TypeId second, TypeId third)
{
    const TypeId second_base = second != 0 ? type_strip_aligned(types, second) : 0;
    const TypeId third_base = third != 0 ? type_strip_aligned(types, third) : 0;
    const uint8_t second_kind = second_base != 0 ? type_kind(types, second_base) : 0;
    const uint8_t third_kind = third_base != 0 ? type_kind(types, third_base) : 0;
    const bool second_object = second_kind == BUSTER_TYPE_KIND_POINTER || type_kind_is_array(second_kind) || second_kind == BUSTER_TYPE_KIND_STRUCT ||
                               second_kind == BUSTER_TYPE_KIND_UNION;
    const bool third_object = third_kind == BUSTER_TYPE_KIND_POINTER || type_kind_is_array(third_kind) || third_kind == BUSTER_TYPE_KIND_STRUCT ||
                              third_kind == BUSTER_TYPE_KIND_UNION;
    TypeId result = 0;
    if (second_base != 0 && check_vector_type(types, second_base))
    {
        result = second;
    }
    else if (third_base != 0 && check_vector_type(types, third_base))
    {
        result = third;
    }
    else if (second_object || third_object)
    {
        result = second_object ? second : third;
    }
    else if (second != 0 && third != 0)
    {
        result = BUSTER_TYPE_INT;
    }
    return result;
}

// A ?:'s value's type from its arms' (check_init_conditional_type's) and its condition's (#555's fifth review): a vector
// where the arms are one; a vector condition's where they aren't, since clang's extension vectors choose element by
// element (`mask ? 1 : 2` is a vector); the arms' where the condition is a known scalar, or where they are a pointer, an
// array or a record (a vector condition takes none); and 0 where a condition of no type could still be a vector.
static TypeId check_init_condition_type(const TypeTable* types, TypeId arms, TypeId condition)
{
    const TypeId arms_base = arms != 0 ? type_strip_aligned(types, arms) : 0;
    const TypeId condition_base = condition != 0 ? type_strip_aligned(types, condition) : 0;
    const uint8_t arms_kind = arms_base != 0 ? type_kind(types, arms_base) : 0;
    const bool arms_object = arms_kind == BUSTER_TYPE_KIND_POINTER || type_kind_is_array(arms_kind) || arms_kind == BUSTER_TYPE_KIND_STRUCT ||
                             arms_kind == BUSTER_TYPE_KIND_UNION;
    TypeId result = 0;
    if (arms_base != 0 && check_vector_type(types, arms_base))
    {
        result = arms;
    }
    else if (condition_base != 0 && check_vector_type(types, condition_base))
    {
        result = condition;
    }
    else if (condition != 0 || arms_object)
    {
        result = arms;
    }
    return result;
}

static TypeId check_init_root_type(CheckInitWalker* walker, uint32_t begin, uint32_t end)
{
    const Parser* parser = walker->parser;
    const TypeId* types = walker->expression_types;
    TypeId result = 0;
    const bool valid = types != 0 && begin < end && end <= parser->tokens.count;
    const uint32_t count = valid ? end - begin : 0;
    const uint64_t mark = walker->scratch->length;
    // The links (each node's first and last child, its opener and its last child before it: a ?:'s second operand, or
    // its `?` for GNU's `a ?: b`), then the steps: a step's member token for a `.` or a `->` (a binary operator's or a
    // ?:'s own token; BUSTER_CHECK_NONE for a subscript or a `*`), its operator's kind, a subscript's, a binary
    // operator's or a ?:'s other operand, its root, while the walk hasn't taken it (BUSTER_CHECK_NONE otherwise), and a
    // binary operator's left operand's type (a ?:'s second), kept while the walk goes down the other one.
    uint32_t* links = valid ? arena_push_array(walker->scratch, (uint64_t)count * 7, sizeof(uint32_t), 4) : 0;
    uint8_t* operators = links != 0 ? arena_push_array(walker->scratch, count, sizeof(uint8_t), 1) : 0;
    uint32_t* first = links;
    uint32_t* last = links != 0 ? links + count : 0;
    uint32_t* opener = links != 0 ? links + 2 * (uint64_t)count : 0;
    uint32_t* previous = links != 0 ? links + 3 * (uint64_t)count : 0;
    uint32_t* members = links != 0 ? links + 4 * (uint64_t)count : 0;
    uint32_t* alternates = links != 0 ? links + 5 * (uint64_t)count : 0;
    TypeId* lefts = links != 0 ? links + 6 * (uint64_t)count : 0;
    uint32_t steps = 0;
    uint32_t root = BUSTER_CHECK_NONE;
    uint32_t roots = 0;
    if (valid && (links == 0 || operators == 0))
    {
        check_init_fail(walker, CHECK_INIT_RESOURCE, begin);
    }
    else if (links != 0)
    {
        memset(links, 0xff, (uint64_t)count * 4 * sizeof(uint32_t));
        for (uint32_t token = begin; token < end; token += 1)
        {
            const uint32_t parent = parser->tree.parents[token];
            const uint8_t role = parser->tree.roles[token];
            if (parent < begin || parent >= end)
            {
                root = token;
                roots += 1;
            }
            else
            {
                const uint32_t slot = parent - begin;
                first[slot] = first[slot] == BUSTER_CHECK_NONE ? token : first[slot];
                last[slot] = token;
                previous[slot] = token < parent ? token : previous[slot];
                opener[slot] = role == PARSE_ROLE_OPEN_GROUP || role == PARSE_ROLE_OPEN_CALL || role == PARSE_ROLE_OPEN_COMPOUND ||
                               role == PARSE_ROLE_OPEN_SUBSCRIPT ? token : opener[slot];
            }
        }
    }
    bool walking = roots == 1;
    while (walking)
    {
        // Down from `root` to the primary expression, keeping the steps.
        result = 0;
        bool descending = true;
        while (descending)
        {
            const uint8_t role = parser->tree.roles[root];
            const uint32_t slot = root - begin;
            const uint32_t open = opener[slot];
            descending = false;
            if (role == PARSE_ROLE_OPERAND && parser->tokens.kinds[root] == PARSE_KIND_IDENTIFIER)
            {
                result = types[root];
            }
            else if (role == PARSE_ROLE_CLOSE_CAST)
            {
                result = walker->cast_types != 0 ? walker->cast_types[root] : 0;
            }
            else if ((role == PARSE_ROLE_OPERAND && (parser->tokens.kinds[root] == PARSE_KIND_NUMBER || parser->tokens.kinds[root] == PARSE_KIND_CHARACTER)) ||
                     (role == PARSE_ROLE_PREFIX && parser->tokens.kinds[root] == PARSE_KIND_SIZEOF))
            {
                result = BUSTER_TYPE_INT;
            }
            else if (steps < count && role == PARSE_ROLE_PREFIX && parser->tokens.kinds[root] == PARSE_KIND_EXCLAIM && last[slot] != BUSTER_CHECK_NONE &&
                     last[slot] > root)
            {
                // Its operand's type, from which the up-walk makes an int or, of an extension vector, its vector.
                members[steps] = BUSTER_CHECK_NONE;
                operators[steps] = BUSTER_CHECK_INIT_ROOT_NOT;
                alternates[steps] = BUSTER_CHECK_NONE;
                steps += 1;
                root = last[slot];
                descending = true;
            }
            else if (role == PARSE_ROLE_CLOSE_COMPOUND_BODY && first[slot] != BUSTER_CHECK_NONE)
            {
                // Its `(`, whose `)` is the body's first child.
                const uint32_t literal = opener[first[slot] - begin];
                result = literal != BUSTER_CHECK_NONE && parser->tree.roles[literal] == PARSE_ROLE_OPEN_COMPOUND ? types[literal] : 0;
            }
            else if (steps + 1 < count && role == PARSE_ROLE_CLOSE_TERNARY && previous[slot] != BUSTER_CHECK_NONE && last[slot] != BUSTER_CHECK_NONE &&
                     last[slot] > root)
            {
                // The second operand, the last child before the `:`, then the third, the last child, the conditional
                // step's alternate, and then the condition, the first child, the condition step's, outside it. GNU's
                // `a ?: b` has its condition for its second operand, which takes no step of its own.
                const bool omitted = parser->tree.roles[previous[slot]] == PARSE_ROLE_OPEN_TERNARY;
                if (!omitted)
                {
                    members[steps] = root;
                    operators[steps] = BUSTER_CHECK_INIT_ROOT_CONDITION;
                    alternates[steps] = first[slot];
                    steps += 1;
                }
                members[steps] = root;
                operators[steps] = BUSTER_CHECK_INIT_ROOT_CONDITIONAL;
                alternates[steps] = last[slot];
                steps += 1;
                root = omitted ? first[slot] : previous[slot];
                descending = true;
            }
            else if (role == PARSE_ROLE_CLOSE_GROUP && open != BUSTER_CHECK_NONE && parser->tree.roles[open] == PARSE_ROLE_OPEN_GROUP &&
                     last[slot] != BUSTER_CHECK_NONE && last[slot] > open)
            {
                root = last[slot];
                descending = true;
            }
            else if (role == PARSE_ROLE_CLOSE_CALL && open != BUSTER_CHECK_NONE && parser->tree.roles[open] == PARSE_ROLE_OPEN_CALL &&
                     first[slot] + 1 == open && parser->tree.roles[first[slot]] == PARSE_ROLE_OPERAND && parser->tokens.kinds[first[slot]] == PARSE_KIND_IDENTIFIER)
            {
                const uint32_t name = first[slot];
                // An intrinsic has no declaration: the reader keeps its prototype at the call's `)` (its query type).
                const TypeId declared = types[name] != 0 ? types[name] : walker->cast_types != 0 ? walker->cast_types[root] : 0;
                TypeId callee = declared != 0 ? type_strip_aligned(walker->types, declared) : 0;
                callee = callee != 0 && type_kind(walker->types, callee) == BUSTER_TYPE_KIND_POINTER ? type_strip_aligned(walker->types, type_element(walker->types, callee)) : callee;
                result = callee != 0 && type_kind(walker->types, callee) == BUSTER_TYPE_KIND_FUNCTION ? type_return(walker->types, callee) : 0;
                // A generic vector builtin has no prototype (#2111). An elementwise one's value has its first argument's
                // type, so the walk goes down that argument: the child of the `)` the token after the `(` is under, or
                // where that child is a separator (more than one argument), its first child, again; a reduction's is a
                // scalar. Without this, the caller took the last typed token: `x` in
                // `__builtin_elementwise_abs(x.v)`, a struct, which made the call no vector.
                const CBuiltinId builtin = result == 0 && declared == 0 && walker->identifiers != 0
                                               ? cbuiltin_resolve((const char*)intern_bytes(walker->identifiers, parser->tokens.names[name]),
                                                                  intern_length(walker->identifiers, parser->tokens.names[name]))
                                               : CBUILTIN_NONE;
                const bool elementwise = (builtin >= CBUILTIN_ELEMENTWISE_ABS && builtin <= CBUILTIN_ELEMENTWISE_SUB_SAT) ||
                                         (builtin >= CBUILTIN_ELEMENTWISE_ACOS && builtin <= CBUILTIN_ELEMENTWISE_PEXT);
                const bool reduction = (builtin >= CBUILTIN_REDUCE_ADD && builtin <= CBUILTIN_REDUCE_OR) ||
                                       (builtin >= CBUILTIN_REDUCE_XOR && builtin <= CBUILTIN_REDUCE_IN_ORDER_FADD);
                uint32_t argument = open + 1;
                for (uint32_t climb = 0; elementwise && argument < root && parser->tree.parents[argument] != root && climb < count; climb += 1)
                {
                    argument = parser->tree.parents[argument];
                }
                const bool child = elementwise && argument > open && argument < root && parser->tree.parents[argument] == root;
                for (uint32_t climb = 0; child && argument > open && argument < root && parser->tree.roles[argument] == PARSE_ROLE_SEPARATOR &&
                                         first[argument - begin] != BUSTER_CHECK_NONE && first[argument - begin] < argument && climb < count;
                     climb += 1)
                {
                    argument = first[argument - begin];
                }
                result = reduction ? BUSTER_TYPE_INT : result;
                if (child && argument > open && argument < root)
                {
                    root = argument;
                    descending = true;
                }
            }
            else if (steps < count && role == PARSE_ROLE_CLOSE_SUBSCRIPT && open != BUSTER_CHECK_NONE && parser->tree.roles[open] == PARSE_ROLE_OPEN_SUBSCRIPT &&
                     first[slot] != BUSTER_CHECK_NONE && first[slot] < open)
            {
                // The base, the first child, before the `[` whose `]` the root is; the index, the last child, after it.
                members[steps] = BUSTER_CHECK_NONE;
                operators[steps] = PARSE_KIND_L_SQUARE;
                alternates[steps] = last[slot] != BUSTER_CHECK_NONE && last[slot] > open ? last[slot] : BUSTER_CHECK_NONE;
                steps += 1;
                root = first[slot];
                descending = true;
            }
            else if (steps < count && role == PARSE_ROLE_MEMBER_OPERATOR && root + 1 < end && parser->tree.roles[root + 1] == PARSE_ROLE_MEMBER &&
                     first[slot] != BUSTER_CHECK_NONE && first[slot] < root)
            {
                members[steps] = root + 1;
                operators[steps] = parser->tokens.kinds[root];
                alternates[steps] = BUSTER_CHECK_NONE;
                steps += 1;
                root = first[slot];
                descending = true;
            }
            else if (steps < count && role == PARSE_ROLE_PREFIX && parser->tokens.kinds[root] == PARSE_KIND_STAR && last[slot] != BUSTER_CHECK_NONE &&
                     last[slot] > root)
            {
                members[steps] = BUSTER_CHECK_NONE;
                operators[steps] = PARSE_KIND_STAR;
                alternates[steps] = BUSTER_CHECK_NONE;
                steps += 1;
                root = last[slot];
                descending = true;
            }
            else if (role == PARSE_ROLE_PREFIX && (parser->tokens.kinds[root] == PARSE_KIND_MINUS || parser->tokens.kinds[root] == PARSE_KIND_PLUS ||
                                                   parser->tokens.kinds[root] == PARSE_KIND_TILDE) && last[slot] != BUSTER_CHECK_NONE && last[slot] > root)
            {
                root = last[slot];
                descending = true;
            }
            else if (steps < count && ((role >= PARSE_ROLE_MULTIPLICATIVE && role <= PARSE_ROLE_BITWISE_OR) || role == PARSE_ROLE_LOGICAL_AND ||
                                       role == PARSE_ROLE_LOGICAL_OR) && first[slot] != BUSTER_CHECK_NONE &&
                     first[slot] < root && last[slot] != BUSTER_CHECK_NONE && last[slot] > root)
            {
                // The left operand, the first child, then the right one, the last, the step's alternate.
                members[steps] = root;
                operators[steps] = BUSTER_CHECK_INIT_ROOT_BINARY;
                alternates[steps] = last[slot];
                steps += 1;
                root = first[slot];
                descending = true;
            }
        }
        // Up from the primary: the steps from the innermost out. A subscript reads a pointer's or an array's element, or
        // a vector's lane (`v[0]` is its element type's, #555's fourth review); one whose operand is none of them (an
        // integer: `1[p]`'s 1), or has no type here, takes its index instead, once: the walk goes down it again, with the
        // steps under the subscript dropped.
        walking = false;
        uint32_t step = steps;
        while (step > 0 && !walking)
        {
            step -= 1;
            TypeId base = result != 0 ? type_strip_aligned(walker->types, result) : 0;
            uint8_t kind = base != 0 ? type_kind(walker->types, base) : 0;
            const bool indirect = operators[step] != PARSE_KIND_PERIOD;
            const bool element = kind == BUSTER_TYPE_KIND_POINTER || type_kind_is_array(kind) ||
                                 (operators[step] == PARSE_KIND_L_SQUARE && base != 0 && check_vector_type(walker->types, base));
            const bool conditional = operators[step] == BUSTER_CHECK_INIT_ROOT_CONDITIONAL;
            const bool condition = operators[step] == BUSTER_CHECK_INIT_ROOT_CONDITION;
            const bool binary = operators[step] == BUSTER_CHECK_INIT_ROOT_BINARY || conditional || condition;
            if (binary && alternates[step] != BUSTER_CHECK_NONE)
            {
                // Both operands, whatever the left one's type: `p - q` is no pointer, and `(p - q) * h` a vector; a ?:'s
                // two arms, and then its arms' type with its condition.
                lefts[step] = result;
                root = alternates[step];
                alternates[step] = BUSTER_CHECK_NONE;
                steps = step + 1;
                walking = true;
            }
            else if (operators[step] == BUSTER_CHECK_INIT_ROOT_NOT)
            {
                // An extension vector's `!` is element by element, a vector; any other operand's, an int.
                result = base != 0 && check_vector_type(walker->types, base) ? result : result != 0 ? BUSTER_TYPE_INT : 0;
            }
            else if (binary)
            {
                result = conditional ? check_init_conditional_type(walker->types, lefts[step], result) :
                         condition   ? check_init_condition_type(walker->types, lefts[step], result) :
                                       check_init_binary_type(walker->types, parser->tokens.kinds[members[step]], lefts[step], result);
            }
            else if (operators[step] == PARSE_KIND_L_SQUARE && !element && alternates[step] != BUSTER_CHECK_NONE)
            {
                root = alternates[step];
                alternates[step] = BUSTER_CHECK_NONE;
                steps = step + 1;
                walking = true;
            }
            else
            {
                if (indirect)
                {
                    // A subscript, a `*` and a `->` read what a pointer points at, or an array's element (or a subscript a
                    // vector's lane).
                    base = element ? type_strip_aligned(walker->types, type_element(walker->types, base)) : 0;
                    kind = base != 0 ? type_kind(walker->types, base) : 0;
                    result = base;
                }
                if (members[step] != BUSTER_CHECK_NONE && kind == BUSTER_TYPE_KIND_EXT_VECTOR && walker->identifiers != 0)
                {
                    // An extension vector's swizzle (#555's sixth review): one lane its element type's scalar, more a
                    // vector of those lanes, made as check_vector_member makes it, so that a swizzle of it counts them
                    // (`v.xy.lo` is a lane: #555's eighth review); 0 where the table has no room for it.
                    const IdentId name = parser->tokens.names[members[step]];
                    uint8_t lanes[16];
                    CheckVectorMember swizzle;
                    const bool decoded = check_vector_member_decode(intern_bytes(walker->identifiers, name), intern_length(walker->identifiers, name),
                                                                    lanes, sizeof(lanes), &swizzle);
                    const uint32_t vector_lanes = check_vector_count(walker->types, base);
                    // .lo, .hi, .even and .odd take half the lanes, rounded up as check_vector_member has it: a three-lane
                    // vector's are two lanes, a vector (#555's seventh review).
                    const uint32_t width = !decoded ? 0 : swizzle.kind == CHECK_VECTOR_MEMBER_LANES ? swizzle.count :
                                           swizzle.kind == CHECK_VECTOR_MEMBER_INVALID ? 0 : (vector_lanes + 1) / 2;
                    const TypeId element = check_vector_element(walker->types, base);
                    result = width == 0 ? 0 : width == 1 ? element : type_vector(walker->types, element, width, true);
                }
                else if (members[step] != BUSTER_CHECK_NONE)
                {
                    uint64_t offset = 0;
                    const uint32_t member = base != 0 && (kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION) ?
                                            type_find_member(walker->types, base, parser->tokens.names[members[step]], &offset) : 0;
                    result = member != 0 ? walker->types->members.type[member] : 0;
                }
            }
        }
    }
    arena_pop_to(walker->scratch, mark);
    return result;
}

// The exact record kind is enough to rule out conversion to a non-record subobject. Arithmetic and pointer
// types from the inference walk are only approximations, so leave their conversions to the checked graph.
static bool check_init_infer_incompatible(CheckInitWalker* walker, uint8_t destination, uint32_t begin, uint32_t end)
{
    bool incompatible = false;
    if (walker->expression_types != NULL && walker->types->tags.count != 0 &&
        destination != BUSTER_TYPE_KIND_STRUCT && destination != BUSTER_TYPE_KIND_UNION && !type_kind_is_array(destination))
    {
        const Parser* parser = walker->parser;
        const bool single = end == begin + 1;
        TypeId source = single ? walker->expression_types[begin] : 0;
        uint32_t root = end - 1;
        // Most roots are the final token or its parent. The root's role only filters candidates;
        // check_init_root_type still verifies the expression and follows its type.
        const uint32_t parent = parser->tree.parents[root];
        root = begin <= parent && parent < end ? parent : root;
        const uint32_t outer = parser->tree.parents[root];
        if (!single && begin <= outer && outer < end)
        {
            root = BUSTER_CHECK_NONE;
            for (uint32_t first = begin; first < end && root == BUSTER_CHECK_NONE;)
            {
                const uint32_t width = end - first < 16 ? end - first : 16;
                const __mmask16 live = (__mmask16)((1u << width) - 1u);
                const __m512i parents = _mm512_maskz_loadu_epi32(live, parser->tree.parents + first);
                const __mmask16 outside = _mm512_mask_cmplt_epu32_mask(live, parents, _mm512_set1_epi32((int)begin)) |
                                           _mm512_mask_cmpge_epu32_mask(live, parents, _mm512_set1_epi32((int)end));
                root = outside != 0 ? first + (uint32_t)__builtin_ctz((uint32_t)outside) : root;
                first += width;
            }
        }
        if (!single && root != BUSTER_CHECK_NONE)
        {
            const uint8_t role = parser->tree.roles[root];
            const bool possible = role == PARSE_ROLE_CLOSE_COMPOUND_BODY || role == PARSE_ROLE_CLOSE_CAST || role == PARSE_ROLE_CLOSE_GROUP ||
                                  role == PARSE_ROLE_CLOSE_TERNARY || role == PARSE_ROLE_CLOSE_CALL || role == PARSE_ROLE_CLOSE_SUBSCRIPT ||
                                  role == PARSE_ROLE_MEMBER_OPERATOR || (role == PARSE_ROLE_PREFIX && parser->tokens.kinds[root] == PARSE_KIND_STAR);
            if (possible)
            {
                source = check_init_root_type(walker, begin, end);
            }
        }
        const uint8_t kind = source != 0 ? type_kind(walker->types, type_conversion_operand(walker->types, source)) : BUSTER_TYPE_KIND_NONE;
        incompatible = kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION;
    }
    return incompatible;
}

static bool check_init_whole(CheckInitWalker* walker, const CheckInitSelection* selected, uint32_t begin, uint32_t end,
                             uint32_t node, const CheckInitString* string)
{
    const TypeId type = type_conversion_operand(walker->types, selected->type);
    const uint8_t kind = type_kind(walker->types, type);
    bool whole = !check_init_aggregate(walker->types, type);
    if (!whole && string != 0 && (kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY))
    {
        whole = true;
    }
    if (!whole && (kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION))
    {
        TypeId source = node != BUSTER_CHECK_NONE ? check_stream_type(walker->stream, node) : 0;
        const TypeId root = walker->infer ? check_init_root_type(walker, begin, end) : 0;
        source = root != 0 ? root : source;
        if (walker->infer && walker->expression_types != 0 && root == 0)
        {
            for (uint32_t token = begin; token < end; token += 1)
            {
                source = walker->expression_types[token] != 0 ? walker->expression_types[token] : source;
            }
        }
        if (type_is_valid(walker->types, source))
        {
            if (walker->stream != NULL && node < walker->stream->count && check_stream_category(walker->stream, node) == CHECK_LVALUE &&
                type_kind(walker->types, type_strip_aligned(walker->types, source)) == BUSTER_TYPE_KIND_ATOMIC)
            {
                source = type_conversion_operand(walker->types, source);
            }
            const TypeId target = type_kind(walker->types, type_strip_aligned(walker->types, source)) == BUSTER_TYPE_KIND_ATOMIC
                                      ? type_unqualified(type_strip_aligned(walker->types, selected->type))
                                      : type;
            const TypeAnswer compatible = type_compatible(walker->types, target, type_unqualified(type_strip_aligned(walker->types, source)));
            whole = compatible == TYPE_ANSWER_YES;
            if (compatible == TYPE_ANSWER_FULL)
            {
                check_init_fail(walker, CHECK_INIT_RESOURCE, begin);
            }
        }
    }
    if (!whole && check_vector_type(walker->types, type))
    {
        TypeId source = node != BUSTER_CHECK_NONE ? check_stream_type(walker->stream, node) : 0;
        const TypeId root = walker->infer ? check_init_root_type(walker, begin, end) : 0;
        source = root != 0 ? root : source;
        if (walker->infer && walker->expression_types != NULL && root == 0)
        {
            for (uint32_t token = begin; token < end; token += 1)
            {
                source = walker->expression_types[token] != 0 ? walker->expression_types[token] : source;
            }
        }
        whole = check_vector_type(walker->types, type_conversion_operand(walker->types, source)) ||
                (kind == BUSTER_TYPE_KIND_EXT_VECTOR && (walker->infer || check_vector_real(walker->types, source)));
    }
    if (!whole && walker->infer && (kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY) &&
        walker->parser->tokens.kinds[begin] == PARSE_KIND_STRING)
    {
        whole = true;
    }
    return whole;
}

#include "c_check_initializer_vector.c"

// A static vector subobject's value that is no constant, at its culprit `token`: kept for the walk's end in a diagnostic
// walk that defers constants (CheckInitWalker.nonconstant_pending), or the walk's failure.
static void check_init_vector_nonconstant(CheckInitWalker* walker, uint32_t token)
{
    if (walker->defer_constants && walker->failures != NULL)
    {
        walker->nonconstant_token = walker->nonconstant_pending ? walker->nonconstant_token : token;
        walker->nonconstant_pending = true;
    }
    else
    {
        check_init_fail(walker, CHECK_INIT_NON_CONSTANT, token);
    }
}

static void check_init_vector_value(CheckInitWalker* walker, const CheckInitSelection* selected, TypeId destination, uint32_t token, uint32_t node)
{
    const TypeId target = type_unqualified(type_strip_aligned(walker->types, selected->type));
    TypeId splat_type = target;
    uint32_t source_node = node;
    bool bitcast = false;
    const CheckGraph* graph = walker->graph;
    while (graph != NULL && source_node < graph->count && graph->ops[source_node] == CHECK_OP_CAST && graph->operand0[source_node] < source_node &&
           check_vector_type(walker->types, check_stream_type(walker->stream, source_node)))
    {
        splat_type = check_stream_type(walker->stream, source_node);
        source_node = graph->operand0[source_node];
        bitcast = check_action_kind(walker->types, splat_type) == BUSTER_TYPE_KIND_VECTOR;
    }
    const CheckValue source = check_stream_value(walker->stream, source_node);
    const bool scalar = check_vector_real(walker->types, source.type);
    const uint8_t* constant = check_init_constant_bytes(walker, node);
    if (walker->static_storage && constant != NULL)
    {
        check_init_vector_parts(walker, selected, token, node, constant);
    }
    else if (scalar && (check_action_kind(walker->types, splat_type) == BUSTER_TYPE_KIND_EXT_VECTOR || bitcast))
    {
        const TypeId element = bitcast ? source.type : check_vector_element(walker->types, splat_type);
        const CheckAction action = {
            .op = CHECK_OP_INITIALIZE,
            .operands = { source },
            .type = element,
            .node = source_node,
            .context = check_init_context(walker, source_node, token),
        };
        CheckActionResult converted;
        check_action_scalar(walker->types, &action, &converted);
        if (converted.diagnostic != CHECK_DIAG_NONE)
        {
            check_init_fail_conversion(walker, converted.diagnostic, token, element, source_node, selected->offset, 0);
        }
        else if (walker->static_storage && !check_value_evaluated_constant(&converted.value))
        {
            check_init_vector_nonconstant(walker, check_init_culprit(walker, source_node, token, element));
        }
        else
        {
            const bool packed = !bitcast && element == BUSTER_TYPE_BOOL;
            const uint64_t bits = packed ? 1 : (bitcast ? type_size(walker->types, element) : type_store_bytes(walker->types, element)) * 8;
            const uint32_t count = bitcast ? 1 : check_vector_count(walker->types, splat_type);
            for (uint32_t i = 0; walker->result->status == CHECK_INIT_OK && i < count; i += 1)
            {
                const CheckInitPart part = {
                    .kind = CHECK_INIT_VALUE,
                    .type = element,
                    .node = source_node,
                    .token = token,
                    .bit_offset = selected->offset + bits * i,
                    .bit_width = packed ? 1 : 0,
                    .value = converted.value,
                    .conversion = converted.conversions[0],
                };
                check_init_append(walker, &part);
            }
        }
    }
    else
    {
        const CheckAction action = {
            .op = CHECK_OP_INITIALIZE,
            .operands = { check_stream_value(walker->stream, node) },
            .type = destination,
            .node = node,
            .context = check_init_context(walker, node, token),
        };
        CheckActionResult converted;
        check_action_scalar(walker->types, &action, &converted);
        if (converted.diagnostic != CHECK_DIAG_NONE)
        {
            check_init_fail_conversion(walker, converted.diagnostic, token, destination, node, selected->offset, 0);
        }
        else if (walker->static_storage)
        {
            check_init_vector_nonconstant(walker, check_init_culprit(walker, node, token, destination));
        }
        else
        {
            const CheckInitPart part = {
                .kind = CHECK_INIT_VALUE,
                .type = target,
                .node = node,
                .token = token,
                .bit_offset = selected->offset,
                .value = converted.value,
                .conversion = converted.conversions[0],
            };
            check_init_append(walker, &part);
        }
    }
}

// Only the leaf contributing this overload-set value receives the initializer's selected identity. A generic
// expression can also contain independent calls to the same set in its control or unselected association.
static bool check_init_overload_source(const CheckInitWalker* walker, uint32_t leaf, uint32_t source, uint32_t head)
{
    const CheckGraph* graph = walker->stream->graph;
    uint32_t current = source;
    bool result = current == leaf;
    for (uint32_t steps = 0; !result && graph != NULL && current < graph->count && steps < graph->count; steps += 1)
    {
        const CheckOp op = (CheckOp)graph->ops[current];
        const uint32_t child = graph->operand0[current];
        if ((op != CHECK_OP_SELECT && op != CHECK_OP_ADDRESS) || child >= current ||
            check_stream_overload_head(walker->stream, child) != head)
        {
            break;
        }
        current = child;
        result = current == leaf;
    }
    return result;
}

// Source graph checking leaves aggregate elements pending until the subobject cursor supplies their exact
// destination type. Resolve that edge without changing its shared leaf or admitting later declarations.
static CheckDiagnostic check_init_overload(CheckInitWalker* walker, CheckAction* action, uint32_t* candidate)
{
    CheckDiagnostic diagnostic = CHECK_DIAG_NONE;
    *candidate = 0;
    if (action->operands[0].overload_head != 0)
    {
        const CheckGraph* graph = walker->stream->graph;
        if (graph == NULL || action->node >= graph->count)
        {
            diagnostic = CHECK_DIAG_INCOMPATIBLE;
        }
        else
        {
            CheckContext semantic = action->context;
            // Overload visibility belongs to this expression's end, not the containing initializer's end.
            semantic.source_position = graph->source_positions != NULL ? graph->source_positions[action->node] : BUSTER_CHECK_NONE;
            const CheckOverloadContext context = { .semantic = semantic, .conditions = &graph->conditions };
            CheckValue resolved = { 0 };
            const CheckOverloadResult selected = check_overload_argument(walker->types, action->operands, action->type,
                                                                         graph->overload_candidates, graph->overload_candidate_count,
                                                                         &context, walker->scratch, &resolved);
            if (selected.status != CHECK_OVERLOAD_OK)
            {
                diagnostic = selected.status == CHECK_OVERLOAD_FULL ? CHECK_DIAG_RESOURCE : CHECK_DIAG_INCOMPATIBLE;
            }
            else
            {
                action->operands[0] = resolved;
                *candidate = selected.candidate + 1;
            }
        }
    }
    return diagnostic;
}

// Aggregate copies retain typed writes and active union selections. Offsets alone cannot prove an inactive
// union read, and a sparse CLEAR run must stay sparse even when the object is a very large array.
static bool check_init_const_copy(CheckInitWalker* walker, const CheckInitSelection* selected, uint32_t token, uint32_t node)
{
    const CheckValue source = node < walker->stream->count ? check_stream_value(walker->stream, node) : (CheckValue){ 0 };
    const CheckConstValues* owner = NULL;
    const CheckConstObject* object = walker->const_values != NULL ? check_const_find(walker->const_values, source.object, walker->source_position, &owner) : NULL;
    bool valid = object != NULL && owner != NULL && source.category == CHECK_LVALUE && source.constant_kind == CHECK_CONSTANT_ADDRESS &&
                 source.offset >= 0 && source.object_bit_offset == 0 && source.fault == CHECK_FAULT_NONE &&
                 (source.flags & (BUSTER_CHECK_SIDE_EFFECT | BUSTER_CHECK_VOLATILE_PART | BUSTER_CHECK_INACTIVE_UNION_READ | BUSTER_CHECK_CONST_READ_RESTRICTED)) == 0 &&
                 (type_qualifiers(source.type) & BUSTER_TYPE_VOLATILE) == 0 && check_const_eligible(walker->types, object->type) &&
                 type_unqualified(type_strip_aligned(walker->types, source.type)) == type_unqualified(type_strip_aligned(walker->types, selected->type));
    const uint64_t size = type_size(walker->types, selected->type);
    valid = valid && size <= UINT64_MAX / 8 && (uint64_t)source.offset <= object->byte_size && size <= object->byte_size - (uint64_t)source.offset;
    const uint64_t first = valid ? (uint64_t)source.offset * 8 : 0;
    const uint64_t bits = valid ? size * 8 : 0;
    if (valid)
    {
        check_init_clear(walker, selected->type, selected->offset, token);
    }
    for (uint32_t p = 0; valid && p < object->part_count; p += 1)
    {
        const CheckConstPart* part = owner->parts + object->part_first + p;
        const bool overlap = part->bit_offset < first + bits && first < part->bit_offset + part->bit_count;
        if (overlap)
        {
            const uint64_t low = part->bit_offset > first ? part->bit_offset : first;
            const uint64_t high = part->bit_offset + part->bit_count < first + bits ? part->bit_offset + part->bit_count : first + bits;
            const bool exact = low == part->bit_offset && high - low == part->bit_count;
            valid = exact || part->kind == CHECK_CONST_CLEAR || (part->kind == CHECK_CONST_BYTES && low % 8 == 0 && high % 8 == 0);
            if (valid)
            {
                CheckInitPart copied = {
                    .kind = part->kind == CHECK_CONST_VALUE ? CHECK_INIT_VALUE : part->kind == CHECK_CONST_BYTES ? CHECK_INIT_BYTES : CHECK_INIT_CLEAR,
                    .type = part->type,
                    .node = node,
                    .token = token,
                    .bit_offset = selected->offset + low - first,
                    .value = part->value,
                    .bytes = part->bytes,
                    .byte_count = part->byte_count,
                };
                if (copied.kind == CHECK_INIT_BYTES)
                {
                    copied.bytes += (low - part->bit_offset) / 8;
                    copied.byte_count = (high - low) / 8;
                }
                else if (copied.kind == CHECK_INIT_CLEAR && (high - low) % 8 == 0)
                {
                    copied.byte_count = (high - low) / 8;
                }
                else if (high - low != type_store_bytes(walker->types, part->type) * 8)
                {
                    valid = high - low <= UINT32_MAX;
                    copied.bit_width = valid ? (uint32_t)(high - low) : 0;
                }
                if (valid)
                {
                    check_init_append(walker, &copied);
                }
            }
        }
    }
    for (uint32_t u = 0; valid && u < object->union_count; u += 1)
    {
        const CheckConstUnion* source_union = owner->unions + object->union_first + u;
        if (source_union->bit_offset >= first && source_union->bit_offset - first < bits)
        {
            if (walker->union_count == walker->union_capacity / 2)
            {
                const uint32_t capacity = walker->union_capacity == 0 ? 16 : walker->union_capacity <= UINT32_MAX / 2 ? walker->union_capacity * 2 : 0;
                CheckInitUnion* entries = capacity != 0 ? BUSTER_ARENA_PUSH_ARRAY(walker->scratch, CheckInitUnion, capacity) : NULL;
                if (entries == NULL)
                {
                    check_init_fail(walker, CHECK_INIT_RESOURCE, token);
                    valid = false;
                }
                else
                {
                    memset(entries, 0, (uint64_t)capacity * sizeof(*entries));
                    for (uint32_t i = 0; i < walker->union_capacity; i += 1)
                    {
                        const CheckInitUnion* entry = walker->unions + i;
                        if (entry->type != 0)
                        {
                            entries[check_init_union_slot(entries, capacity, entry->type, entry->offset)] = *entry;
                        }
                    }
                    walker->unions = entries;
                    walker->union_capacity = capacity;
                }
            }
            if (valid)
            {
                const uint64_t offset = selected->offset + source_union->bit_offset - first;
                const uint32_t slot = check_init_union_slot(walker->unions, walker->union_capacity, source_union->type, offset);
                walker->union_count += walker->unions[slot].type == 0;
                walker->unions[slot] = (CheckInitUnion){ .type = source_union->type, .offset = offset, .member = source_union->member - 1 };
            }
        }
    }
    if (!valid)
    {
        check_init_fail(walker, CHECK_INIT_NON_CONSTANT, token);
    }
    return valid;
}

static void check_init_value(CheckInitWalker* walker, const CheckInitSelection* selected, uint32_t token, uint32_t end,
                             uint32_t node, const CheckInitString* string)
{
    const bool recovered = walker->failures != NULL && node < walker->failures->root_count &&
                           walker->failures->recovered_void != NULL && walker->failures->recovered_void[node];
    if (__builtin_expect(walker->counted != NULL, 0))
    {
        check_init_counted_value(walker, selected, token, end);
    }
    // GCC's cast to a union (#2301, BUSTER_CHECK_CONVERT_TO_UNION) initializes its member: the union's bytes cleared, then
    // the operand's value is the member's, at the union's offset, as clang's constant evaluator folds CK_ToUnion (a static
    // object's initializer too). The operand starts after the cast's `)`.
    CheckInitSelection member_selection = *selected;
    while (!walker->infer && string == 0 && walker->graph != NULL && node < walker->stream->count && walker->graph->ops[node] == CHECK_OP_CAST &&
           (walker->stream->conversions[node].operands[0].flags & BUSTER_CHECK_CONVERT_TO_UNION) != 0 &&
           walker->stream->diagnostics[node] == CHECK_DIAG_NONE && walker->graph->tokens[node] + 1 < end &&
           type_unqualified(type_strip_aligned(walker->types, check_stream_type(walker->stream, node))) ==
           type_unqualified(type_strip_aligned(walker->types, member_selection.type)))
    {
        check_init_clear(walker, member_selection.type, member_selection.offset, token);
        member_selection.type = walker->stream->conversions[node].operands[0].type;
        token = walker->graph->tokens[node] + 1;
        node = walker->graph->operand0[node];
        selected = &member_selection;
    }
    const TypeId destination = selected->type;
    CheckInitSelection value_selection = *selected;
    if (type_kind(walker->types, type_strip_aligned(walker->types, selected->type)) == BUSTER_TYPE_KIND_ATOMIC)
    {
        value_selection.type = type_conversion_operand(walker->types, selected->type);
        value_selection.noderef = selected->noderef != NULL ? selected->noderef->base : NULL;
        selected = &value_selection;
    }
    const CheckInitConstants* previous_constants = walker->constants;
    CheckInitConstants constants = { 0 };
    // An object's read too, which may be a scalar compound literal's (check_init_scalar_literal, #1447).
    if (!walker->infer && !recovered && walker->static_storage && node < walker->stream->count && walker->graph != NULL && walker->constants == NULL &&
        (check_stream_constant_kind(walker->stream, node) == CHECK_CONSTANT_NONE ||
         (check_stream_category(walker->stream, node) == CHECK_LVALUE && check_action_is_scalar(walker->types, check_stream_type(walker->stream, node))) ||
         (check_vector_type(walker->types, check_stream_type(walker->stream, node)) && check_init_constant_bytes(walker, node) == NULL)))
    {
        check_init_constants(walker, token, end, node, &constants);
        walker->constants = &constants;
    }
    const TypeId type = type_strip_aligned(walker->types, selected->type);
    const uint8_t kind = type_kind(walker->types, type);
    if (walker->infer && walker->incomplete != 0 && !walker->infer_incompatible && string == NULL &&
        (end - token > 1 || walker->parser->tokens.kinds[token] == PARSE_KIND_IDENTIFIER))
    {
        walker->infer_incompatible = check_init_infer_incompatible(walker, kind, token, end);
    }
    if (!walker->infer && string != 0 && (kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY))
    {
        const TypeId element = type_unqualified(type_strip_aligned(walker->types, type_element(walker->types, type)));
        const TypeId source = type_unqualified(type_strip_aligned(walker->types, type_element(walker->types, string->type)));
        const uint64_t unit = type_size(walker->types, element);
        const bool compatible = element == source || (check_init_character(element) && check_init_character(source));
        uint64_t size = type_size(walker->types, type);
        if (!compatible || unit == 0 || string->byte_count < unit || string->byte_count % unit != 0 || string->bytes == 0)
        {
            check_init_fail(walker, CHECK_INIT_INVALID, token);
        }
        else
        {
            if (kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY && type == walker->incomplete && selected->offset == 0)
            {
                walker->extent = string->byte_count / unit;
                size = string->byte_count;
            }
            else if (kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY && type == walker->flexible && selected->offset == walker->flexible_offset)
            {
                check_init_flexible_reset(walker, token);
                walker->flexible_extent = string->byte_count / unit;
                size = string->byte_count;
            }
            if (size < string->byte_count - unit && !walker->ignore_excess)
            {
                check_init_fail(walker, CHECK_INIT_INVALID, token);
            }
            else
            {
                if (size < string->byte_count - unit)
                {
                    check_init_warning(walker, token, type, CHECK_INIT_EXCESS_STRING);
                }
                const CheckInitPart part = {
                    .kind = CHECK_INIT_BYTES,
                    .type = selected->type,
                    .node = node,
                    .token = token,
                    .bit_offset = selected->offset,
                    .bytes = string->bytes,
                    .byte_count = size < string->byte_count ? size : string->byte_count,
                };
                check_init_history_value(walker, selected, token, node, true, 0);
                check_init_clear(walker, selected->type, selected->offset, token);
                check_init_append(walker, &part);
            }
        }
    }
    else if (!walker->infer)
    {
        if (node == BUSTER_CHECK_NONE || (!recovered && walker->stream->diagnostics[node] != CHECK_DIAG_NONE))
        {
            check_init_fail(walker, CHECK_INIT_CHECK_FAILED, token);
        }
        else if (!recovered && walker->const_values != NULL && (kind == BUSTER_TYPE_KIND_STRUCT || kind == BUSTER_TYPE_KIND_UNION) &&
                 check_stream_category(walker->stream, node) == CHECK_LVALUE && check_stream_constant_kind(walker->stream, node) == CHECK_CONSTANT_ADDRESS &&
                 check_stream_value(walker->stream, node).fault == CHECK_FAULT_NONE &&
                 (check_stream_flags(walker->stream, node) & (BUSTER_CHECK_SIDE_EFFECT | BUSTER_CHECK_VOLATILE_PART | BUSTER_CHECK_INACTIVE_UNION_READ | BUSTER_CHECK_CONST_READ_RESTRICTED)) == 0 &&
                 (type_qualifiers(check_stream_type(walker->stream, node)) & BUSTER_TYPE_VOLATILE) == 0 &&
                 check_const_find(walker->const_values, check_stream_object(walker->stream, node), walker->source_position, NULL) != NULL)
        {
            check_init_const_copy(walker, selected, token, node);
        }
        else if (!recovered && check_vector_type(walker->types, type))
        {
            check_init_history_value(walker, selected, token, node, false, 0);
            check_init_vector_value(walker, selected, destination, token, node);
        }
        else
        {
            CheckAction action = {
                .op = CHECK_OP_INITIALIZE,
                .type = destination,
                .node = node,
                .context = check_init_context(walker, node, token),
            };
            action.operands[0] = recovered ? (CheckValue){ .type = BUSTER_TYPE_VOID, .category = CHECK_RVALUE } : check_init_constant_value(walker, node);
            const uint32_t overload_head = action.operands[0].overload_head;
            CheckActionResult converted = { 0 };
            uint32_t candidate = 0;
            converted.diagnostic = check_init_overload(walker, &action, &candidate);
            // A label difference (#1447, check_init_label_difference) converts as clang keeps it, and is no constant else.
            const bool label = action.operands[0].constant_kind == CHECK_CONSTANT_LABEL_DIFFERENCE;
            if (converted.diagnostic == CHECK_DIAG_NONE && label)
            {
                converted.value = action.operands[0];
                converted.value.type = destination;
                converted.value.constant_kind = check_init_label_conversion(walker->types, action.operands[0].type, destination) ? CHECK_CONSTANT_LABEL_DIFFERENCE :
                                                                                                                                  CHECK_CONSTANT_NONE;
            }
            else if (converted.diagnostic == CHECK_DIAG_NONE)
            {
                check_action_scalar(walker->types, &action, &converted);
            }
            if (converted.diagnostic == CHECK_DIAG_NONE)
            {
                const uint32_t pointer_warning = converted.warnings & (CHECK_WARNING_POINTER_SIGN | CHECK_WARNING_DISCARDED_QUALIFIERS);
                if (pointer_warning != 0 && walker->parser->tokens.kinds[walker->warning_begin] == PARSE_KIND_L_BRACE)
                {
                    // The expression graph owns an unbraced scalar's conversion. A list's subobject conversion
                    // is made only here; retain its already computed warning before static-constant validation.
                    const CheckWarningEvent pointer = {
                        .id = pointer_warning == CHECK_WARNING_POINTER_SIGN ? CHECK_WARNING_ID_POINTER_SIGN : CHECK_WARNING_ID_DISCARDED_QUALIFIERS,
                        .kind = CHECK_WARNING_EVENT_INITIALIZER_POINTER,
                        .token = token,
                        .source = BUSTER_CHECK_WARNING_NO_SOURCE,
                        .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
                        .completion = walker->warning_completion,
                        .detail = check_init_pointer_member(walker),
                        .payload = {
                            .first_type = selected->type,
                            .second_type = action.operands[0].type,
                            .token = walker->warning_begin,
                            .data = node,
                        },
                    };
                    check_init_semantic_warning(walker, &pointer, NULL, 0);
                }
                CheckWarningEvent warning;
                if (check_warning_null_event(walker->parser, walker->types, selected->type, action.operands,
                                              token, end, walker->warning_completion, &warning))
                {
                    // A counted_by family member's type keeps its sugar (#1842's 3c): the member, plus one, in its detail.
                    const uint32_t member = check_init_selected_member(walker, selected);
                    warning.detail = member != 0 && (walker->types->members.flags[member] & BUSTER_TYPE_MEMBER_COUNT_MASK) != 0 ? member + 1 : 0;
                    check_init_semantic_warning(walker, &warning, NULL, 0);
                }
                const CheckNoderefInitializer* noderef = walker->warnings != NULL && walker->warnings->sink != NULL ? &walker->warnings->sink->noderef : NULL;
                const CheckNoderefType* pointed = selected->noderef != NULL ? selected->noderef->base : NULL;
                if (type_kind(walker->types, type_strip_aligned(walker->types, destination)) == BUSTER_TYPE_KIND_POINTER &&
                    type_kind(walker->types, type_strip_aligned(walker->types, check_stream_type(walker->stream, node))) == BUSTER_TYPE_KIND_POINTER &&
                    noderef != NULL && noderef->values != NULL &&
                    ((noderef->values[node / 64] >> (node % 64)) & 1u) != 0 && (pointed == NULL || !pointed->marked))
                {
                    const CheckWarningEvent annotation = {
                        .id = CHECK_WARNING_ID_NODEREF,
                        .kind = CHECK_WARNING_EVENT_NODEREF_CONVERSION,
                        .token = check_warning_expression_location(walker->parser, walker->types, walker->stream, node, token, end),
                        .source = BUSTER_CHECK_WARNING_NO_SOURCE,
                        .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
                        .completion = walker->warning_completion,
                        .payload = { .token = BUSTER_CHECK_WARNING_NO_SOURCE },
                    };
                    check_init_semantic_warning(walker, &annotation, NULL, 0);
                }
                check_init_history_value(walker, selected, token, node, false, converted.value.flags);
            }
            if (converted.diagnostic != CHECK_DIAG_NONE)
            {
                const uint8_t source_kind = type_kind(walker->types, type_conversion_operand(walker->types, action.operands[0].type));
                const bool record = source_kind == BUSTER_TYPE_KIND_STRUCT || source_kind == BUSTER_TYPE_KIND_UNION;
                check_init_fail_conversion(walker, converted.diagnostic, token, destination, node, selected->offset, record ? end : 0);
            }
            else if (walker->static_storage && !walker->defer_constants &&
                     !check_value_static_initializer(&converted.value, selected->width != 0))
            {
                check_init_fail(walker, CHECK_INIT_NON_CONSTANT, check_init_culprit(walker, node, token, destination));
            }
            else
            {
                if (candidate != 0 && walker->warnings != NULL && walker->warnings->sink != NULL && walker->warnings->sink->events != NULL)
                {
                    const CheckOverloadCandidate* identity = walker->stream->graph->overload_candidates + candidate - 1;
                    for (uint32_t use = token; use < end; use += 1)
                    {
                        const uint32_t leaf = walker->token_nodes[use];
                        if (walker->parser->tokens.kinds[use] == PARSE_KIND_IDENTIFIER && leaf < walker->stream->count &&
                            check_stream_overload_head(walker->stream, leaf) == overload_head &&
                            check_init_overload_source(walker, leaf, node, overload_head))
                        {
                            const CheckWarningEvent witness = {
                                .id = CHECK_WARNING_ID_UNDEFINED_INTERNAL,
                                .kind = CHECK_WARNING_EVENT_MESSAGE,
                                .token = use,
                                .source = BUSTER_CHECK_WARNING_NO_SOURCE,
                                .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
                                .completion = walker->warning_completion,
                                .payload = { .first_type = identity->type, .token = BUSTER_CHECK_WARNING_NO_SOURCE, .data = identity->object },
                            };
                            check_init_semantic_warning(walker, &witness, NULL, 0);
                        }
                    }
                }
                CheckConversion conversion = converted.conversions[0];
                conversion.flags |= type_kind(walker->types, type_strip_aligned(walker->types, destination)) == BUSTER_TYPE_KIND_ATOMIC ?
                                    BUSTER_CHECK_CONVERT_ATOMIC : 0;
                const CheckInitPart part = {
                    .kind = CHECK_INIT_VALUE,
                    .type = selected->type,
                    .node = node,
                    .token = token,
                    .overload_candidate = candidate,
                    .bit_offset = selected->offset,
                    .bit_width = selected->width,
                    .value = converted.value,
                    .conversion = conversion,
                };
                check_init_append(walker, &part);
            }
        }
    }
    walker->constants = previous_constants;
}

#include "c_check_initializer_embed.c"

static bool check_init_walk(CheckInitWalker* walker, TypeId type, uint32_t begin, uint32_t end)
{
    walker->flexible_storage = walker->static_storage && walker->parser->tree.roles[begin] != PARSE_ROLE_OPEN_COMPOUND_BODY;
    walker->capacity = 16;
    walker->frames = BUSTER_ARENA_PUSH_ARRAY(walker->scratch, CheckInitFrame, walker->capacity);
    if (walker->frames == 0 || walker->capacity == 0)
    {
        check_init_fail(walker, CHECK_INIT_RESOURCE, begin);
    }
    else
    {
        walker->frames[0] = (CheckInitFrame){
            .type = type,
            .noderef = walker->warnings != NULL && walker->warnings->sink != NULL ? walker->warnings->sink->noderef.root : NULL,
            .wrapper = true,
            .history = check_init_history_node(walker, NULL, 0, type),
            .designator = BUSTER_CHECK_NONE,
        };
        walker->depth = 1;
        const TypeId base = type_strip_aligned(walker->types, type);
        walker->incomplete = type_kind(walker->types, base) == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY ? base : 0;
    }
    if (walker->counted != NULL)
    {
        // The lists are one walk's, in its scratch.
        walker->counted->lists = NULL;
        walker->counted->list_count = 0;
        walker->counted->list_capacity = 0;
        walker->counted->bits = NULL;
        walker->counted->bit_words = 0;
        walker->counted->bit_capacity = 0;
        walker->counted->ordered = true;
    }
    uint32_t token = begin;
    bool after_value = false;
    while (token < end && walker->result->status == CHECK_INIT_OK)
    {
        check_init_repeat(walker, &token, &after_value);
        const uint8_t kind = walker->parser->tokens.kinds[token];
        if (kind == PARSE_KIND_R_BRACE)
        {
            while (walker->depth > 1 && !walker->frames[walker->depth - 1].braced)
            {
                walker->depth -= 1;
            }
            if (walker->depth == 1)
            {
                check_init_fail(walker, CHECK_INIT_INVALID, token);
            }
            else
            {
                const CheckInitFrame* closing = walker->frames + walker->depth - 1;
                const uint32_t resume = closing->resume;
                if (__builtin_expect(walker->counted != NULL, 0))
                {
                    check_init_counted_close(walker, token);
                }
                if (closing->copy != 0)
                {
                    check_init_finish_copy(walker, closing->copy, token);
                    walker->semantic_suppressed = closing->copy->semantic_suppressed;
                }
                if (closing->pending != NULL)
                {
                    check_init_history_warning(walker, &closing->pending->previous, closing->pending->token, false);
                }
                walker->depth -= 1;
                if (__builtin_expect(walker->counted != NULL, 0))
                {
                    check_init_counted_took(walker, token);
                }
                check_init_advance(walker);
                token = resume != 0 ? resume : token + 1;
                after_value = true;
            }
        }
        else if (after_value)
        {
            if (kind != PARSE_KIND_COMMA || walker->depth == 1)
            {
                check_init_fail(walker, CHECK_INIT_INVALID, token);
            }
            else
            {
                after_value = false;
                token += 1;
            }
        }
        else
        {
            const bool designated = kind == PARSE_KIND_PERIOD || kind == PARSE_KIND_L_SQUARE ||
                                    check_init_old_style_designator(walker->parser, token, end);
            // A designation in a list a string literal filled is an excess element (#4365): its value is skipped with the
            // excess warning, as an undesignated excess element is, and the string keeps its bytes.
            const bool string_excess = designated && walker->result->status == CHECK_INIT_OK && check_init_string_filled(walker);
            if (string_excess)
            {
                const uint32_t stop = check_init_excess_end(walker->parser, token, end);
                if (stop == token || stop == end || !walker->ignore_excess)
                {
                    check_init_fail(walker, CHECK_INIT_INVALID, token);
                }
                else
                {
                    check_init_warning(walker, token, walker->frames[walker->depth - 1].type, CHECK_INIT_EXCESS_CHAR_STRING);
                    check_init_excess_commas(walker, token, stop);
                    token = stop;
                    after_value = true;
                }
            }
            else if (designated)
            {
                const uint32_t first_list = walker->counted != NULL ? walker->counted->list_count : 0;
                check_init_designate(walker, &token, end);
                if (__builtin_expect(walker->counted != NULL, 0) && !walker->skipped)
                {
                    check_init_counted_designated(walker, first_list, token, end);
                }
            }
            // A designation whose designator named no member (check_init_skip_member) initializes nothing: its value is
            // skipped, as clang's InitListChecker skips it.
            const bool skipped = walker->skipped;
            walker->skipped = false;
            token = skipped ? check_init_skip_value(walker->parser, token, end) : token;
            after_value = after_value || skipped;
            CheckInitSelection selected = { 0 };
            CheckInitFrame* frame = &walker->frames[walker->depth - 1];
            bool excess = skipped || string_excess;
            if (!excess && walker->result->status == CHECK_INIT_OK && (token >= end || !check_init_select(walker, frame, &selected)))
            {
                if (token < end && !designated && frame->braced && walker->ignore_excess)
                {
                    const uint32_t stop = check_init_excess_end(walker->parser, token, end);
                    if (stop == token || stop == end)
                    {
                        check_init_fail(walker, CHECK_INIT_INVALID, token);
                    }
                    else
                    {
                        // Expression checking already visited this span. It contributes no initialization,
                        // conversion, runtime evaluation or reference, including calls and string addresses.
                        check_init_warning(walker, token, frame->type, frame->string_filled ? CHECK_INIT_EXCESS_CHAR_STRING : 0);
                        check_init_excess_commas(walker, token, stop);
                        token = stop;
                        after_value = true;
                        excess = true;
                    }
                }
                else
                {
                    check_init_fail(walker, CHECK_INIT_INVALID, token);
                }
            }
            if (!excess && walker->result->status == CHECK_INIT_OK && !check_init_storage(walker, &selected) &&
                (token + 1 >= end || walker->parser->tokens.kinds[token] != PARSE_KIND_L_BRACE ||
                 walker->parser->tokens.kinds[token + 1] != PARSE_KIND_R_BRACE))
            {
                check_init_fail(walker, CHECK_INIT_INVALID, token);
            }
            if (!excess && walker->result->status == CHECK_INIT_OK)
            {
                // A member a value takes by its position, at each level of its elided braces, at the value's first
                // token (#147, check_init_member_use).
                const TypeId record = type_strip_aligned(walker->types, frame->type);
                const uint8_t record_kind = type_kind(walker->types, record);
                if (!designated && !frame->wrapper && (record_kind == BUSTER_TYPE_KIND_STRUCT || record_kind == BUSTER_TYPE_KIND_UNION))
                {
                    const uint32_t tag = walker->types->types.index[type_index(record)];
                    check_init_member_use(walker, walker->types->tags.member_begin[tag] + (uint32_t)frame->next, token);
                }
                check_init_used(walker, frame, token, true);
                if (walker->parser->tokens.kinds[token] == PARSE_KIND_L_BRACE)
                {
                    const bool scalar_braces = frame->braced && !frame->complex_components && !check_init_aggregate(walker->types, frame->type);
                    const bool scalar_fill = scalar_braces && frame->history == selected.history;
                    CheckInitHistoryPending* pending = !scalar_fill ? check_init_history_save(walker, selected.history, token) : NULL;
                    if (!scalar_fill)
                    {
                        check_init_history_replace(walker, selected.history, token, CHECK_INIT_HISTORY_LIST, false, false);
                    }
                    if (scalar_braces)
                    {
                        const CheckWarningEvent warning = {
                            .id = CHECK_WARNING_ID_MANY_SCALAR_BRACES,
                            .kind = CHECK_WARNING_EVENT_MANY_SCALAR_BRACES,
                            .token = token,
                            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
                            .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
                            .completion = walker->warning_completion,
                            // The braced list's range, clang's (#4635).
                            .range_begin = token,
                            .range_end = walker->parser->tree.parents[token] + 1,
                            .payload = { .token = BUSTER_CHECK_WARNING_NO_SOURCE },
                        };
                        check_init_semantic_warning(walker, &warning, NULL, 0);
                    }
                    else if (!frame->wrapper && check_init_braced_scalar(walker->types, walker->parser, selected.type, token, end))
                    {
                        // A scalar member's or element's one value in braces of its own (#4531): clang's
                        // warn_braces_around_init, which a top-level object's braces (the wrapper's) don't get.
                        const CheckWarningEvent warning = {
                            .id = CHECK_WARNING_ID_BRACED_SCALAR_INIT,
                            .kind = CHECK_WARNING_EVENT_BRACED_SCALAR_INIT,
                            .token = token,
                            .source = BUSTER_CHECK_WARNING_NO_SOURCE,
                            .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
                            .completion = walker->warning_completion,
                            .range_begin = token,
                            .range_end = walker->parser->tree.parents[token] + 1,
                            .payload = { .token = BUSTER_CHECK_WARNING_NO_SOURCE },
                        };
                        check_init_semantic_warning(walker, &warning, NULL, 0);
                    }
                    if (type_strip_aligned(walker->types, selected.type) == walker->flexible && selected.offset == walker->flexible_offset)
                    {
                        check_init_flexible_reset(walker, token);
                    }
                    // The wrapper's own clear a nested frame's opening braces take is skipped so an aggregate root
                    // isn't cleared whole; an empty braced scalar at the root (#4898) has no value after it to
                    // clear for, so it takes the clear here or nothing zero-initializes it.
                    const bool root_scalar_empty = frame->wrapper && walker->parser->tokens.kinds[token + 1] == PARSE_KIND_R_BRACE &&
                                                   !check_init_aggregate(walker->types, selected.type);
                    if (!frame->wrapper || root_scalar_empty)
                    {
                        if (selected.width != 0)
                        {
                            const CheckInitPart clear = {
                                .kind = CHECK_INIT_CLEAR,
                                .type = selected.type,
                                .node = BUSTER_CHECK_NONE,
                                .token = token,
                                .bit_offset = selected.offset,
                                .bit_width = selected.width,
                            };
                            check_init_append(walker, &clear);
                        }
                        else
                        {
                            check_init_clear(walker, selected.type, selected.offset, token);
                        }
                    }
                    if (check_init_push(walker, &selected, true, token))
                    {
                        CheckInitFrame* opened = walker->frames + walker->depth - 1;
                        opened->pending = pending;
                        // Redundant braces around a scalar's single initializer retain scalar semantics.
                        if (!scalar_braces && type_kind(walker->types, type_strip_aligned(walker->types, selected.type)) == BUSTER_TYPE_KIND_COMPLEX &&
                            check_init_complex_list(walker->parser, token, end))
                        {
                            opened->complex_components = true;
                            const CheckWarningEvent warning = {
                                .id = CHECK_WARNING_ID_COMPLEX_COMPONENT_INIT,
                                .kind = CHECK_WARNING_EVENT_COMPLEX_COMPONENT_INIT,
                                .token = token,
                                .source = BUSTER_CHECK_WARNING_NO_SOURCE,
                                .flags = BUSTER_CHECK_WARNING_DEFAULT_IGNORED,
                                .completion_kind = CHECK_WARNING_COMPLETE_AT_TOKEN,
                                .completion = walker->warning_completion,
                                .range_begin = token,
                                .range_end = walker->parser->tree.parents[token] + 1,
                                .payload = { .token = BUSTER_CHECK_WARNING_NO_SOURCE },
                            };
                            check_init_semantic_warning(walker, &warning, NULL, 0);
                        }
                        if (__builtin_expect(walker->counted != NULL, 0))
                        {
                            check_init_counted_pushed(walker, CHECK_INIT_COUNTED_BRACED, token);
                        }
                    }
                    token += 1;
                }
                else
                {
                    const uint32_t stop = check_init_expression_end(walker->parser, token, end);
                    const uint32_t node = check_init_node(walker, token, stop);
                    const CheckInitString* string = check_init_string(walker, token, stop, node);
                    uint32_t embed_length = 0;
                    const uint8_t* embed = parse_embed_bytes(walker->parser, token, &embed_length);
                    const TypeId element = type_unqualified(type_strip_aligned(walker->types, selected.type));
                    const TypeId string_element = string != 0 ? type_unqualified(type_strip_aligned(walker->types, type_element(walker->types, string->type))) : 0;
                    const bool string_elements = element == string_element || (check_init_character(element) && check_init_character(string_element));
                    if (stop == token)
                    {
                        check_init_fail(walker, CHECK_INIT_INVALID, token);
                    }
                    else if (embed != NULL && embed_length > 1)
                    {
                        if (stop != token + 1)
                        {
                            check_init_fail(walker, CHECK_INIT_UNSUPPORTED, token);
                        }
                        else
                        {
                            const bool excess_embed = check_init_embed(walker, embed, embed_length, token, stop, node);
                            token = excess_embed ? check_init_excess_end(walker->parser, stop, end) : stop;
                            after_value = true;
                        }
                    }
                    else if (string != 0 && string_elements && !designated && frame->braced && frame->next == 0 &&
                             (type_kind(walker->types, type_strip_aligned(walker->types, frame->type)) == BUSTER_TYPE_KIND_ARRAY ||
                              type_kind(walker->types, type_strip_aligned(walker->types, frame->type)) == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY) &&
                             !check_init_aggregate(walker->types, selected.type))
                    {
                        const CheckInitSelection array = {
                            .type = frame->type,
                            .offset = frame->offset,
                            .history = frame->history,
                        };
                        check_init_value(walker, &array, token, stop, node, string);
                        frame->string_filled = true;
                        const TypeId array_type = type_strip_aligned(walker->types, frame->type);
                        frame->next = array_type == walker->incomplete ? walker->extent : array_type == walker->flexible ? walker->flexible_extent :
                                      walker->types->types.extent[type_index(array_type)];
                        token = stop;
                        after_value = true;
                    }
                    else
                    {
                        if (!frame->wrapper && frame->next == 0 && check_vector_type(walker->types, frame->type) && node != BUSTER_CHECK_NONE &&
                            check_vector_type(walker->types, check_stream_type(walker->stream, node)))
                        {
                            selected = (CheckInitSelection){ .type = frame->type, .offset = frame->offset };
                            selected.history = frame->history;
                            frame->next = check_vector_count(walker->types, frame->type) - 1;
                        }
                        if (check_init_whole(walker, &selected, token, stop, node, string))
                        {
                            TypeId root_type = 0;
                            uint64_t source_offset = 0;
                            const uint32_t compound = check_init_compound(walker, &selected, token, stop, node, &root_type, &source_offset);
                            if (compound != BUSTER_CHECK_NONE)
                            {
                                if (__builtin_expect(walker->counted != NULL, 0) && !walker->semantic_suppressed)
                                {
                                    check_init_counted_kill(walker, selected.offset, type_size(walker->types, selected.type) * 8);
                                }
                                check_init_history_value(walker, &selected, token, node, false, 0);
                                check_init_clear(walker, selected.type, selected.offset, token);
                                CheckInitCopy* copy = BUSTER_ARENA_PUSH_ARRAY(walker->scratch, CheckInitCopy, 1);
                                const CheckInitSelection root = { .type = root_type };
                                if (copy == 0)
                                {
                                    check_init_fail(walker, CHECK_INIT_RESOURCE, token);
                                }
                                else if (walker->result->status == CHECK_INIT_OK && check_init_push(walker, &root, true, token))
                                {
                                    *copy = (CheckInitCopy){
                                        .source = source_offset,
                                        .destination = selected.offset,
                                        .bits = type_size(walker->types, selected.type) * 8,
                                        .first = walker->result->count,
                                        .unions = walker->unions,
                                        .union_count = walker->union_count,
                                        .union_capacity = walker->union_capacity,
                                        .semantic_suppressed = walker->semantic_suppressed,
                                    };
                                    // Every compound literal has its own canonical source plan. Its expansion
                                    // here supplies writes only; warning it twice would also assign the outer
                                    // initializer's completion to diagnostics belonging to the inner source.
                                    walker->semantic_suppressed = true;
                                    walker->frames[walker->depth - 1].resume = stop;
                                    walker->frames[walker->depth - 1].copy = copy;
                                    walker->unions = 0;
                                    walker->union_count = 0;
                                    walker->union_capacity = 0;
                                    token = compound + 1;
                                }
                            }
                            else
                            {
                                check_init_value(walker, &selected, token, stop, node, string);
                                check_init_advance(walker);
                                token = stop;
                                after_value = true;
                            }
                        }
                        else if (frame->wrapper)
                        {
                            check_init_fail(walker, CHECK_INIT_INVALID, token);
                        }
                        else if (check_init_push(walker, &selected, false, token) && __builtin_expect(walker->counted != NULL, 0))
                        {
                            check_init_counted_pushed(walker, CHECK_INIT_COUNTED_ELIDED, token);
                        }
                    }
                }
            }
        }
    }
    if (walker->result->status == CHECK_INIT_OK && (walker->depth != 1 || walker->frames[0].next != 1))
    {
        check_init_fail(walker, CHECK_INIT_INVALID, end);
    }
    // An incompatible inferred value stays in the initializer for the checked walk's diagnostic. Its list
    // supplies no extent to the declaration walk or later uses.
    if (walker->result->status == CHECK_INIT_OK && walker->incomplete != 0 && !walker->infer_incompatible)
    {
        TypeId completed = type_array(walker->types, type_element(walker->types, walker->incomplete), walker->extent);
        if (completed == 0)
        {
            check_init_fail(walker, CHECK_INIT_RESOURCE, begin);
        }
        else
        {
            completed = type_qualify(walker->types, completed, type_qualifiers(type));
            walker->result->type = completed;
        }
    }
    if (walker->result->status == CHECK_INIT_OK)
    {
        walker->result->object_size = type_size(walker->types, walker->result->type);
        if (walker->flexible != 0)
        {
            const uint64_t offset = walker->flexible_offset / 8;
            const uint64_t unit = type_size(walker->types, type_element(walker->types, walker->flexible));
            if (unit == 0 || walker->flexible_extent > (UINT64_MAX - offset) / unit)
            {
                check_init_fail(walker, CHECK_INIT_RESOURCE, end);
            }
            else
            {
                const uint64_t size = offset + walker->flexible_extent * unit;
                walker->result->object_size = size > walker->result->object_size ? size : walker->result->object_size;
            }
        }
    }
    return walker->result->status == CHECK_INIT_OK;
}

// The diagnostic caller has proved this complete root's dependency closure despite unrelated stream reports.
// Only that caller permits reports; it discards all parts unconditionally and cannot supply emission plans.
static bool check_initializer_plan_warnings(TypeTable* types, const Parser* parser, const uint32_t* token_nodes,
                                   const CheckStream* stream, const CheckInitString* strings, uint32_t string_count, CheckSparseColumn string_ids,
                                   TypeId type, uint32_t begin, uint32_t end, bool static_storage, bool diagnostic_only, bool ignore_excess,
                                   Arena* output, Arena* scratch, CheckInitializer* result, const CheckGraph* graph,
                                   CheckInitWarningCollector* warnings, const CheckInitObjects* objects, CheckInitFailureSink* failures,
                                   CheckInitCounted* counted)
{
    *result = (CheckInitializer){
        .type = type,
        .failed_token = BUSTER_CHECK_NONE,
        .warning_token = BUSTER_CHECK_NONE,
    };
    const uint64_t output_start = output != 0 ? output->length : 0;
    const uint64_t scratch_start = scratch != 0 ? scratch->length : 0;
    bool valid = types != 0 && parser != 0 && token_nodes != 0 && stream != 0 && output != 0 && scratch != 0 &&
                 output != scratch && type_is_valid(types, type) && begin < end && end <= parser->tokens.count &&
                 (string_count == 0 || (strings != 0 && check_sparse_present(string_ids))) && (stream->count == 0 || (check_stream_has_values(stream) && stream->diagnostics != 0));
    valid = valid && (graph == NULL || (graph->count == stream->count && (graph->count == 0 ||
            (graph->ops != NULL && graph->tokens != NULL && graph->operand0 != NULL && graph->operand1 != NULL && graph->operand2 != NULL))));
    valid = valid && (failures == NULL || (diagnostic_only && failures->failures != NULL && failures->seen != NULL &&
                     failures->token_count >= parser->tokens.count && failures->root_count == stream->count &&
                     (failures->root_count == 0 || failures->roots != NULL)));
    result->status = valid ? CHECK_INIT_OK : CHECK_INIT_INVALID;
    if (valid && type_kind(types, type_strip_aligned(types, type)) == BUSTER_TYPE_KIND_ATOMIC && parser->tokens.kinds[begin] == PARSE_KIND_L_BRACE)
    {
        valid = false;
        result->status = CHECK_INIT_ATOMIC_BRACES;
        result->failed_token = begin;
        result->failed_type = type;
    }
    if (valid && (stream->status != CHECK_STATUS_OK || (!diagnostic_only && stream->report_count != 0)))
    {
        valid = false;
        result->status = CHECK_INIT_CHECK_FAILED;
    }
    if (valid)
    {
        CheckInitWalker walker = {
            .types = types,
            .parser = parser,
            .token_nodes = token_nodes,
            .stream = stream,
            .graph = graph,
            .objects = objects,
            .const_values = static_storage && graph != NULL ? graph->const_values : NULL,
            .source_position = end,
            .warnings = warnings,
            .warning_events = { .arena = scratch },
            .warning_begin = begin,
            .warning_completion = end,
            .history_enabled = warnings != NULL && warnings->sink != NULL && warnings->sink->events != NULL &&
                               check_init_history_needed(parser, begin, end),
            .strings = strings,
            .string_count = string_count,
            .string_ids = string_ids,
            .static_storage = static_storage,
            .defer_constants = ignore_excess,
            .ignore_excess = ignore_excess,
            .output = output,
            .scratch = scratch,
            .result = result,
            .failures = failures,
            .counted = counted != NULL && diagnostic_only && graph != NULL && !counted->failed ? counted : NULL,
        };
        valid = check_init_walk(&walker, type, begin, end);
        if (failures != NULL && walker.recovered)
        {
            // A failed element consumes its subobject but never contributes a write. Keep valid siblings' source
            // roots before discarding the entire diagnostic plan; no partial plan reaches object preparation.
            for (uint32_t part = 0; part < result->count; part += 1)
            {
                const CheckInitPart* value = result->parts + part;
                if (value->kind == CHECK_INIT_VALUE && value->node < failures->root_count)
                {
                    failures->roots[value->node] = failures->completion;
                }
            }
            if (valid)
            {
                result->status = walker.first_failure.status;
                result->failed_type = walker.first_failure.failed_type;
                result->failed_source = walker.first_failure.failed_source;
                result->failed_offset = walker.first_failure.failed_offset;
                result->failed_token = walker.first_failure.token;
            }
            valid = false;
        }
        if (valid && walker.nonconstant_pending)
        {
            valid = false;
            result->status = CHECK_INIT_NON_CONSTANT;
            result->failed_token = walker.nonconstant_token;
        }
        if (!check_init_semantic_publish(&walker))
        {
            valid = false;
            result->status = CHECK_INIT_RESOURCE;
            result->failed_token = begin;
        }
        if (valid && ignore_excess)
        {
            // Source override diagnostics belong here, with original checked writes, before emission discards
            // fully overwritten values and their expression edges. Direct ordered-write clients retain theirs.
            uint8_t* live = NULL;
            result->status = check_initializer_live_writes(types, result, scratch, &live);
            valid = result->status == CHECK_INIT_OK;
            uint32_t kept = 0;
            for (uint32_t p = 0; valid && p < result->count; p += 1)
            {
                if (live[p])
                {
                    result->parts[kept++] = result->parts[p];
                }
            }
            result->count = valid ? kept : result->count;
            for (uint32_t p = 0; valid && static_storage && p < result->count; p += 1)
            {
                const CheckInitPart* part = result->parts + p;
                const CheckValue* value = &part->value;
                if (part->kind == CHECK_INIT_VALUE && !check_value_static_initializer(value, part->bit_width != 0))
                {
                    result->status = CHECK_INIT_NON_CONSTANT;
                    result->failed_token = check_init_culprit_at(graph, stream, types, parser, part->node, part->token, part->type);
                    valid = false;
                }
            }
        }
    }
    if (scratch != 0)
    {
        arena_pop_to(scratch, scratch_start);
    }
    if (!valid)
    {
        if (output != 0)
        {
            arena_pop_to(output, output_start);
        }
        result->parts = 0;
        result->count = 0;
    }
    return valid;
}

static bool check_initializer_plan(TypeTable* types, const Parser* parser, const uint32_t* token_nodes,
                                   const CheckStream* stream, const CheckInitString* strings, uint32_t string_count, CheckSparseColumn string_ids,
                                   TypeId type, uint32_t begin, uint32_t end, bool static_storage, bool diagnostic_only, bool ignore_excess,
                                   Arena* output, Arena* scratch, CheckInitializer* result, const CheckGraph* graph)
{
    return check_initializer_plan_warnings(types, parser, token_nodes, stream, strings, string_count, string_ids, type, begin, end,
                                           static_storage, diagnostic_only, ignore_excess, output, scratch, result, graph, NULL, NULL, NULL, NULL);
}

static bool check_initializer_run(TypeTable* types, const Parser* parser, const uint32_t* token_nodes,
                                  const CheckStream* stream, const CheckInitString* strings, uint32_t string_count, CheckSparseColumn string_ids,
                                  TypeId type, uint32_t begin, uint32_t end, bool static_storage,
                                  Arena* output, Arena* scratch, CheckInitializer* result)
{
    return check_initializer_plan(types, parser, token_nodes, stream, strings, string_count, string_ids, type, begin, end,
                                  static_storage, false, false, output, scratch, result, NULL);
}

// Clang's ordinary C language modes diagnose excess elements as warnings. Their expressions remain in the
// checked graph, but source-compatible plans omit them. Direct consumers can request the strict API above.
static __attribute__((unused)) bool check_initializer_source(TypeTable* types, const Parser* parser, const uint32_t* token_nodes,
                                     const CheckStream* stream, const CheckInitString* strings, uint32_t string_count, CheckSparseColumn string_ids,
                                     TypeId type, uint32_t begin, uint32_t end, bool static_storage,
                                     Arena* output, Arena* scratch, CheckInitializer* result)
{
    return check_initializer_plan(types, parser, token_nodes, stream, strings, string_count, string_ids, type, begin, end,
                                  static_storage, false, true, output, scratch, result, NULL);
}

static bool check_initializer_infer_array(TypeTable* types, const Parser* parser, const InternTable* identifiers, TypeId type, uint32_t begin,
                                          uint32_t end, const uint64_t* designator_indices, const uint8_t* designator_valid,
                                          const TypeId* expression_types, const TypeId* cast_types, Arena* scratch, TypeId* completed,
                                          uint32_t* failed_token, CheckInitStatus* status, TypeId* failed_type)
{
    CheckInitializer result = {
        .type = type,
        .failed_token = BUSTER_CHECK_NONE,
    };
    const uint64_t scratch_start = scratch != 0 ? scratch->length : 0;
    bool valid = types != 0 && parser != 0 && scratch != 0 && type_is_valid(types, type) && begin < end && end <= parser->tokens.count;
    result.status = valid ? CHECK_INIT_OK : CHECK_INIT_INVALID;
    if (valid)
    {
        CheckInitWalker walker = {
            .types = types,
            .parser = parser,
            .indices = designator_indices,
            .index_valid = designator_valid,
            .expression_types = expression_types,
            .cast_types = cast_types,
            .identifiers = identifiers,
            .infer = true,
            .ignore_excess = true,
            .scratch = scratch,
            .result = &result,
        };
        valid = check_init_walk(&walker, type, begin, end);
    }
    if (scratch != 0)
    {
        arena_pop_to(scratch, scratch_start);
    }
    *completed = valid ? result.type : 0;
    *failed_token = result.failed_token;
    *failed_type = result.failed_type;
    if (status != 0)
    {
        *status = result.status;
    }
    return valid;
}

typedef struct CheckInitReference CheckInitReference;
struct CheckInitReference
{
    uint64_t offset;
    uint32_t part;
};

static uint32_t check_init_reference_position(const CheckInitReference* references, uint32_t count, uint64_t offset)
{
    uint32_t begin = 0;
    uint32_t end = count;
    while (begin < end)
    {
        const uint32_t middle = begin + (end - begin) / 2;
        if (references[middle].offset < offset)
        {
            begin = middle + 1;
        }
        else
        {
            end = middle;
        }
    }
    return begin;
}

static uint32_t check_init_uncovered(uint32_t* next, uint32_t index)
{
    uint32_t root = index;
    while (next[root] != root)
    {
        root = next[root];
    }
    while (next[index] != index)
    {
        const uint32_t previous = index;
        index = next[index];
        next[previous] = root;
    }
    return root;
}

static CheckInitStatus check_initializer_part_bits(const TypeTable* types, const CheckInitPart* part, uint64_t* bits)
{
    CheckInitStatus status = CHECK_INIT_OK;
    *bits = 0;
    if (!type_is_valid(types, part->type) || (uint32_t)part->kind > CHECK_INIT_CLEAR)
    {
        status = CHECK_INIT_INVALID;
    }
    else
    {
        const uint64_t bytes = part->kind == CHECK_INIT_VALUE ? type_store_bytes(types, part->type) : part->byte_count;
        if (part->bit_width != 0)
        {
            *bits = part->bit_width;
        }
        else if (bytes > UINT64_MAX / 8)
        {
            status = CHECK_INIT_INVALID;
        }
        else
        {
            *bits = bytes * 8;
        }
        if (*bits > UINT64_MAX - part->bit_offset)
        {
            status = CHECK_INIT_INVALID;
        }
    }
    return status;
}

#include "c_check_init_live.c"

// Each candidate pointer start is a point. A later bit-range write covers the points whose eight-byte fields it
// intersects. Walk writes backwards; a disjoint-set next-uncovered index visits every point at most once. Stable
// radix sorting and range searches avoid quadratic insertion/movement for reverse-ordered designated arrays.
static CheckInitStatus check_initializer_live(const TypeTable* types, const CheckInitializer* initializer, Arena* scratch,
                                               uint8_t** selected, uint32_t* count)
{
    *selected = 0;
    *count = 0;
    CheckInitStatus status = types != 0 && initializer != 0 && scratch != 0 && initializer->status == CHECK_INIT_OK &&
                             (initializer->count == 0 || initializer->parts != 0) ? CHECK_INIT_OK : CHECK_INIT_INVALID;
    uint32_t candidates = 0;
    for (uint32_t i = 0; status == CHECK_INIT_OK && i < initializer->count; i += 1)
    {
        const CheckInitPart* part = initializer->parts + i;
        uint64_t bits = 0;
        status = check_initializer_part_bits(types, part, &bits);
        if (status == CHECK_INIT_OK && part->kind == CHECK_INIT_VALUE && part->value.constant_kind == CHECK_CONSTANT_ADDRESS && part->value.object != 0)
        {
            uint32_t width = 0;
            bool is_signed = false;
            const bool integer = check_action_integer_type(types, part->type, &width, &is_signed) && width == 64;
            if (bits != 64 || part->bit_width != 0 || (part->bit_offset % 8) != 0 ||
                (!integer && type_kind(types, type_strip_aligned(types, part->type)) != BUSTER_TYPE_KIND_POINTER))
            {
                status = CHECK_INIT_INVALID;
            }
            else
            {
                candidates += 1;
            }
        }
    }
    CheckInitReference* references = 0;
    CheckInitReference* temporary = 0;
    uint32_t* positions = 0;
    uint32_t* next = 0;
    uint8_t* live = 0;
    if (status == CHECK_INIT_OK && candidates != 0)
    {
        references = BUSTER_ARENA_PUSH_ARRAY(scratch, CheckInitReference, candidates);
        temporary = BUSTER_ARENA_PUSH_ARRAY(scratch, CheckInitReference, candidates);
        positions = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, initializer->count);
        next = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)candidates + 1);
        live = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, initializer->count);
        if (references == 0 || temporary == 0 || positions == 0 || next == 0 || live == 0)
        {
            status = CHECK_INIT_RESOURCE;
        }
        else
        {
            memset(live, 0, initializer->count);
            uint32_t at = 0;
            for (uint32_t i = 0; i < initializer->count; i += 1)
            {
                const CheckInitPart* part = initializer->parts + i;
                positions[i] = UINT32_MAX;
                if (part->kind == CHECK_INIT_VALUE && part->value.constant_kind == CHECK_CONSTANT_ADDRESS && part->value.object != 0)
                {
                    references[at] = (CheckInitReference){
                        .offset = part->bit_offset,
                        .part = i,
                    };
                    at += 1;
                }
            }
        }
    }
    // As in check_initializer_live_writes (#873): a stable pass over a digit that every candidate shares keeps their
    // order, and so does every pass over candidates in order already, as a table's pointers in source order are. So
    // only the digits in which some offset differs from the first candidate's are sorted, and none for candidates in
    // order, which saves each skipped pass's 1 KiB of counts, zeroed and read back, and their prefix sum.
    uint64_t varying = 0;
    bool unordered = false;
    for (uint32_t i = 1; status == CHECK_INIT_OK && i < candidates; i += 1)
    {
        varying |= references[i].offset ^ references[0].offset;
        unordered |= references[i].offset < references[i - 1].offset;
    }
    const uint64_t sorted_digits = unordered ? varying : 0;
    for (uint32_t shift = 0; status == CHECK_INIT_OK && candidates > 1 && shift < 64; shift += 8)
    {
        if (((sorted_digits >> shift) & 255) != 0)
        {
            uint32_t counts[256] = { 0 };
            for (uint32_t i = 0; i < candidates; i += 1)
            {
                counts[(references[i].offset >> shift) & 255] += 1;
            }
            uint32_t total = 0;
            for (uint32_t bucket = 0; bucket < 256; bucket += 1)
            {
                const uint32_t size = counts[bucket];
                counts[bucket] = total;
                total += size;
            }
            for (uint32_t i = 0; i < candidates; i += 1)
            {
                const uint32_t bucket = (uint32_t)((references[i].offset >> shift) & 255);
                temporary[counts[bucket]] = references[i];
                counts[bucket] += 1;
            }
            CheckInitReference* swap = references;
            references = temporary;
            temporary = swap;
        }
    }
    uint32_t unique = 0;
    for (uint32_t i = 0; status == CHECK_INIT_OK && i < candidates; i += 1)
    {
        const CheckInitReference reference = references[i];
        if (unique == 0 || references[unique - 1].offset != reference.offset)
        {
            references[unique] = reference;
            unique += 1;
        }
        positions[reference.part] = unique - 1;
    }
    if (status == CHECK_INIT_OK && candidates != 0)
    {
        for (uint32_t i = 0; i <= unique; i += 1)
        {
            next[i] = i;
        }
        for (uint32_t i = initializer->count; i != 0; i -= 1)
        {
            const uint32_t part_index = i - 1;
            const CheckInitPart* part = initializer->parts + part_index;
            uint64_t bits = 0;
            status = check_initializer_part_bits(types, part, &bits);
            assert(status == CHECK_INIT_OK);
            if (positions[part_index] != UINT32_MAX && check_init_uncovered(next, positions[part_index]) == positions[part_index])
            {
                live[part_index] = 1;
                *count += 1;
            }
            if (bits != 0)
            {
                const uint32_t begin = check_init_reference_position(references, unique, part->bit_offset >= 63 ? part->bit_offset - 63 : 0);
                const uint32_t end = check_init_reference_position(references, unique, part->bit_offset + bits);
                uint32_t at = check_init_uncovered(next, begin);
                while (at < end)
                {
                    next[at] = check_init_uncovered(next, at + 1);
                    at = next[at];
                }
            }
        }
        *selected = live;
    }
    return status;
}

// Public object-ID slices retain source order and duplicate IDs from distinct surviving fields. The emitter
// uses the same live-part classification, so discarded literals and foreign symbols need no shared symbol.
// With `live`, the live parts' marks too (check_initializer_live's, a byte a part, or null for none), in `output` after the
// objects: what the static data's plan reads again (CheckDataObject.live_parts, #3393).
static __attribute__((unused)) CheckInitStatus check_initializer_references_live(const TypeTable* types, const CheckInitializer* initializer,
                                                                               Arena* output, Arena* scratch, uint32_t** objects, uint32_t* count,
                                                                               const uint8_t** live)
{
    *objects = 0;
    *count = 0;
    const uint64_t output_mark = output != 0 ? output->length : 0;
    const uint64_t scratch_mark = scratch != 0 ? scratch->length : 0;
    uint8_t* selected = 0;
    uint32_t used = 0;
    CheckInitStatus status = output != 0 && scratch != 0 && output != scratch ?
                             check_initializer_live(types, initializer, scratch, &selected, &used) : CHECK_INIT_INVALID;
    uint32_t* result = 0;
    if (status == CHECK_INIT_OK && used != 0)
    {
        result = BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, used);
        if (result == 0)
        {
            status = CHECK_INIT_RESOURCE;
        }
        else
        {
            uint32_t at = 0;
            for (uint32_t i = 0; i < initializer->count; i += 1)
            {
                if (selected[i])
                {
                    result[at] = initializer->parts[i].value.object;
                    at += 1;
                }
            }
            assert(at == used);
        }
    }
    uint8_t* kept = status == CHECK_INIT_OK && live != NULL && selected != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint8_t, initializer->count) : 0;
    status = status == CHECK_INIT_OK && live != NULL && selected != 0 && kept == 0 ? CHECK_INIT_RESOURCE : status;
    if (kept != 0)
    {
        memcpy(kept, selected, initializer->count);
    }
    if (live != NULL)
    {
        *live = status == CHECK_INIT_OK ? kept : NULL;
    }
    if (status == CHECK_INIT_OK)
    {
        *objects = result;
        *count = used;
    }
    else if (output != 0)
    {
        arena_pop_to(output, output_mark);
    }
    if (scratch != 0)
    {
        arena_pop_to(scratch, scratch_mark);
    }
    return status;
}

static __attribute__((unused)) CheckInitStatus check_initializer_references(const TypeTable* types, const CheckInitializer* initializer,
                                                                          Arena* output, Arena* scratch, uint32_t** objects, uint32_t* count)
{
    return check_initializer_references_live(types, initializer, output, scratch, objects, count, NULL);
}
#endif

