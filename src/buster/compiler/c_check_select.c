// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Selection syntax is discovered before its association types enter the declaration reader. Each type is
// captured at its own source position. Selection runs after binding replay, using only those exact cached
// declarations; it never appends a binding event after scopes have closed. Both selected and unselected
// expression subtrees remain in the ordinary semantic graph.

static bool check_input_builtin_constant_prepare(CheckInputReader* reader, uint32_t keyword)
{
    const Parser* parser = reader->parser;
    const uint32_t name = parser->tokens.names[keyword];
    const uint32_t open = keyword + 1;
    const uint32_t close = open < parser->tokens.count ? parser->tree.parents[open] : parser->tokens.count;
    CheckValue value = { 0 };
    // The builtins of a name (__builtin_FILE, __builtin_FILE_NAME and __builtin_FUNCTION, #148) make their strings here, in
    // source order, which their constants, addresses of them, point to (check_constant_source_builtin).
    const bool named = name == C_NAME_BUILTIN_FILE || name == C_NAME_BUILTIN_FILE_NAME || name == C_NAME_BUILTIN_FUNCTION;
    const bool shaped = (name == C_NAME_BUILTIN_TYPES_COMPATIBLE_P || name == C_NAME_BUILTIN_OFFSETOF || check_input_source_builtin(name)) &&
                        open < close && close < parser->tokens.count && parser->tree.roles[open] == PARSE_ROLE_OPEN_KEYWORD;
    // GNU's offsetof whose array indices aren't all constants (#3880, the RAD Debugger's OffsetOf(LNX_DMN_UserX64,
    // u_debugreg[n])): its evaluation records each such index after the head's entry (check_constant_offsetof_index), its
    // value the constant part, and the walk computes the rest from the indices' nodes (check_input_offsetof_runtime).
    CheckInputOffsetofRecord record = { .first = reader->cached_constant_count + 1 };
    reader->offsetof_record = name == C_NAME_BUILTIN_OFFSETOF && reader->cached_constant_count < reader->cached_constant_capacity ? &record : NULL;
    const bool valid = shaped && (!named || check_input_source_string(reader, keyword) != 0) && check_input_evaluate(reader, keyword, close + 1, &value) &&
                       (named ? value.constant_kind == CHECK_CONSTANT_ADDRESS : check_input_integer_constant(reader, &value) ||
                        (name == C_NAME_BUILTIN_OFFSETOF && (value.flags & BUSTER_CHECK_INVALID_RECORD_LAYOUT) != 0)) &&
                       !record.full;
    reader->offsetof_record = NULL;
    if (valid)
    {
        const uint32_t index = reader->cached_constant_count;
        reader->cached_constant_count += 1 + record.count;
        reader->cached_constants[index] = value;
        if (record.count != 0)
        {
            reader->cached_constants[index].flags |= BUSTER_CHECK_RUNTIME_OFFSETOF;
            reader->cached_constants[index].flags &= ~BUSTER_CHECK_ICE;
            reader->cached_constants[index].object = record.count;
        }
        check_input_rare_claim(reader, &reader->constant_present[close]);
        reader->constant_present[close] = index + 1;
        check_input_sparse_mark(reader, close, true);
        for (uint32_t token = keyword; token <= close; token += 1)
        {
            reader->ignored[token] = true;
        }
        // A runtime index's tokens are the walk's expression (the `[` and `]` around it stay out of it).
        for (uint32_t k = 0; k < record.count; k += 1)
        {
            const CheckValue* entry = &reader->cached_constants[record.first + k];
            for (uint32_t token = (uint32_t)entry->integer + 1; token < (uint32_t)entry->offset; token += 1)
            {
                reader->ignored[token] = false;
            }
        }
    }
    else
    {
        check_input_report(reader, keyword, CHECK_INPUT_DECLARATION);
    }
    return valid;
}

static uint32_t check_input_add(CheckInputReader* reader, CheckOp op, uint32_t token, uint32_t a, uint32_t b, uint32_t c);

// A runtime __builtin_offsetof's value at its `)`, `token` (#3880, GNU's offsetof with array indices that aren't
// constants, check_input_builtin_constant_prepare's `head` and its entries after it): its constant part plus each
// index's offset, (size_t)&((E *)0)[index], as clang computes the index's scaled offset in size_t (CGExprScalar's
// OffsetOfExpr). The subscript's action gives the index its checks and conversions (an integer, as clang requires), and no
// load is made. Each node is the `)`'s, no `]`'s, so that no warning of a subscript's own (-Wchar-subscripts, of a
// written `]`) is clang's but not here. The index's own node is the walk's, where its tokens are an expression; none of
// these is a constant. BUSTER_CHECK_NONE where one of them is missing.
static uint32_t check_input_offsetof_runtime(CheckInputReader* reader, uint32_t token, const CheckValue* head)
{
    CheckGraph* graph = &reader->output->graph;
    const uint32_t tokens = reader->parser->tokens.count;
    const CheckValue constant = { .type = BUSTER_TYPE_ULONG, .category = CHECK_RVALUE, .flags = BUSTER_CHECK_ICE, .constant_kind = CHECK_CONSTANT_INTEGER,
                                  .integer = head->integer };
    const CheckValue zero = { .type = BUSTER_TYPE_ULONG, .category = CHECK_RVALUE, .flags = BUSTER_CHECK_ICE, .constant_kind = CHECK_CONSTANT_INTEGER };
    uint32_t result = check_input_add(reader, CHECK_OP_VALUE, token, BUSTER_CHECK_NONE, BUSTER_CHECK_NONE, BUSTER_CHECK_NONE);
    if (result != BUSTER_CHECK_NONE)
    {
        check_graph_set_leaf(graph, result, &constant);
    }
    for (uint32_t k = 0; result != BUSTER_CHECK_NONE && k < head->object; k += 1)
    {
        const CheckValue* entry = head + 1 + k;
        const uint32_t index = entry->object < tokens ? reader->output->token_nodes[entry->object] : BUSTER_CHECK_NONE;
        const uint32_t base = index != BUSTER_CHECK_NONE ? check_input_add(reader, CHECK_OP_VALUE, token, BUSTER_CHECK_NONE, BUSTER_CHECK_NONE, BUSTER_CHECK_NONE) :
                                                          BUSTER_CHECK_NONE;
        if (base != BUSTER_CHECK_NONE)
        {
            check_graph_set_leaf(graph, base, &zero);
        }
        const uint32_t pointer = base != BUSTER_CHECK_NONE ? check_input_add(reader, CHECK_OP_CAST, token, base, BUSTER_CHECK_NONE, BUSTER_CHECK_NONE) : BUSTER_CHECK_NONE;
        if (pointer != BUSTER_CHECK_NONE)
        {
            graph->types[pointer] = entry->type;
        }
        const uint32_t element = pointer != BUSTER_CHECK_NONE ? check_input_add(reader, CHECK_OP_SUBSCRIPT, token, pointer, index, BUSTER_CHECK_NONE) : BUSTER_CHECK_NONE;
        const uint32_t address = element != BUSTER_CHECK_NONE ? check_input_add(reader, CHECK_OP_ADDRESS, token, element, BUSTER_CHECK_NONE, BUSTER_CHECK_NONE) :
                                                               BUSTER_CHECK_NONE;
        const uint32_t offset = address != BUSTER_CHECK_NONE ? check_input_add(reader, CHECK_OP_CAST, token, address, BUSTER_CHECK_NONE, BUSTER_CHECK_NONE) :
                                                              BUSTER_CHECK_NONE;
        if (offset != BUSTER_CHECK_NONE)
        {
            graph->types[offset] = BUSTER_TYPE_ULONG;
        }
        result = offset != BUSTER_CHECK_NONE ? check_input_add(reader, CHECK_OP_ADD, token, result, offset, BUSTER_CHECK_NONE) : BUSTER_CHECK_NONE;
    }
    return result;
}

static inline uint32_t check_input_specifier_definition(const CheckInputReader* reader, uint32_t first, uint32_t end, uint32_t* first_attribute);
static bool check_input_tag_definition(CheckInputReader* reader, uint32_t token, uint32_t end, uint32_t owner);

static bool check_input_selection_prepare(CheckInputReader* reader, uint32_t keyword)
{
    const Parser* parser = reader->parser;
    const uint32_t name = parser->tokens.names[keyword];
    const uint32_t open = keyword + 1;
    const uint32_t close = open < parser->tokens.count ? parser->tree.parents[open] : parser->tokens.count;
    bool valid = open < close && close < parser->tokens.count && parser->tree.roles[open] == PARSE_ROLE_OPEN_KEYWORD;
    bool diagnosed = false;
    const uint32_t separator = valid ? check_constant_punctuation(parser, open + 1, close, PARSE_KIND_COMMA) : close;
    valid &= open + 1 < separator && separator < close;
    if (valid && name == C_NAME_GENERIC)
    {
        uint32_t association = separator + 1;
        while (valid && association < close)
        {
            const uint32_t colon = check_constant_punctuation(parser, association, close, PARSE_KIND_COLON);
            const uint32_t after = colon < close ? check_constant_punctuation(parser, colon + 1, close, PARSE_KIND_COMMA) : close;
            valid = association < colon && colon < close && colon + 1 < after;
            if (valid)
            {
                const bool fallback = parser->tokens.kinds[association] == PARSE_KIND_DEFAULT;
                valid = !fallback || association + 1 == colon;
                check_input_rare_claim(reader, &reader->selection_type_ends[association]);
                reader->selection_type_ends[association] = fallback ? 0 : colon;
                check_input_visit(reader, association, BUSTER_CHECK_RESOLVE_QUERY);
                for (uint32_t token = association; token < colon; token += 1)
                {
                    reader->ignored[token] = true;
                }
                association = after + 1;
            }
        }
    }
    else if (valid && name == C_NAME_BUILTIN_CHOOSE_EXPR)
    {
        const uint32_t next = check_constant_punctuation(parser, separator + 1, close, PARSE_KIND_COMMA);
        valid = separator + 1 < next && next + 1 < close &&
                check_constant_punctuation(parser, next + 1, close, PARSE_KIND_COMMA) == close;
        if (valid)
        {
            // A condition that reads but is no integer constant expression (#4913): clang's error at the
            // condition, where no arm can be chosen. A condition that does not read here keeps the generic one.
            CheckValue condition = { 0 };
            if (check_input_evaluate(reader, open + 1, separator, &condition) && !check_input_integer_ice(reader, &condition))
            {
                uint32_t at = open + 1;
                while (at < separator && parser->tokens.kinds[at] == PARSE_KIND_L_PAREN && parser->tree.roles[at] == PARSE_ROLE_OPEN_GROUP)
                {
                    at += 1;
                }
                check_input_report(reader, at, CHECK_INPUT_CHOOSE_EXPR_CONSTANT);
                diagnosed = true;
                valid = false;
            }
        }
    }
    else
    {
        valid = false;
    }
    if (valid)
    {
        reader->ignored[keyword] = true;
    }
    else if (name == C_NAME_GENERIC && open + 1 < close && separator == close)
    {
        // No comma after the controlling expression (#4913): clang's expected ',' at the `)`.
        check_input_report(reader, close, CHECK_INPUT_GENERIC_EXPECTED_COMMA);
    }
    else if (!diagnosed)
    {
        check_input_report(reader, keyword, CHECK_INPUT_DECLARATION);
    }
    return valid;
}

static TypeId check_input_declarator(CheckInputReader* reader, TypeId base, uint32_t* cursor, uint32_t end, uint32_t* name, uint32_t* names,
                                   bool complete_prefix_modes, bool is_typedef);

// An association's type name [first, end), read as a cast's is (#1447): by the declaration's specifiers and declarator,
// so that its attributes' type warnings are given (objc_gc's, objc_ownership's, noderef's), and its qualifiers kept. Zero
// where it isn't a type name: one with a storage class, `inline`, `typedef` or a declarator's name.
static TypeId check_input_selection_type_name(CheckInputReader* reader, uint32_t first, uint32_t end)
{
    uint32_t cursor = first;
    bool is_typedef = false;
    bool is_inline = false;
    uint32_t storage = 0;
    TypeId type = check_input_specifiers(reader, &cursor, end, &is_typedef, &storage, &is_inline, false, false);
    uint32_t name = BUSTER_CHECK_NONE;
    uint32_t parameters = BUSTER_CHECK_NONE;
    reader->declarator_common = reader->specifier_attributes;
    reader->declarator_placeholder = reader->specifier_placeholder;
    type = type != 0 ? check_input_declarator(reader, type, &cursor, end, &name, &parameters, false, false) : 0;
    return cursor == end && name == BUSTER_CHECK_NONE && !is_typedef && storage == 0 && !is_inline ? type : 0;
}

static bool check_input_selection_type(CheckInputReader* reader, uint32_t first)
{
    const uint32_t end = reader->selection_type_ends[first];
    const uint32_t reports = reader->output->report_count;
    // A type name that defines its tag (`struct { int a; }: 1`) declares it first, as a cast's does (#4743).
    const uint32_t definition = end > first ? check_input_specifier_definition(reader, first, end, NULL) : BUSTER_CHECK_NONE;
    if (definition != BUSTER_CHECK_NONE)
    {
        check_input_tag_definition(reader, definition, end, BUSTER_CHECK_NONE);
    }
    const TypeId type = end > first ? check_input_selection_type_name(reader, first, end) : 0;
    const uint8_t kind = type_kind(reader->types, type_strip_aligned(reader->types, type));
    // An incomplete type, void's too, is a C2y extension clang takes (-Wc2y-extensions): it matches no control.
    const bool valid = type != 0 && kind != BUSTER_TYPE_KIND_FUNCTION && (type_inherited_flags(reader->types, type) & BUSTER_TYPE_FLAG_VARIABLY_MODIFIED) == 0;
    if (valid)
    {
        check_input_rare_claim(reader, &reader->selection_types[end]);
        reader->selection_types[end] = type;
    }
    else if (type != 0 && kind == BUSTER_TYPE_KIND_FUNCTION && reader->output->report_count == reports)
    {
        // A function type in a generic association (#4913): clang's error over the type name (`value` its last token).
        check_input_report_typed(reader, first, CHECK_INPUT_GENERIC_ASSOC_FUNCTION, type, first, end > first ? end - 1 : first);
    }
    else if (reader->output->report_count == reports)
    {
        check_input_report(reader, first, CHECK_INPUT_DECLARATION);
    }
    return valid;
}

// A selection that no association's type matches and that has no default (#2914, CHECK_INPUT_GENERIC_NO_MATCH), its
// control in [first, separator): at the control's first token, its type after the lvalue conversion, with the
// typedef its operand is written with where that conversion kept the type (`P q`'s 'P', not `const CI c`'s 'int').
static void check_input_generic_no_match(CheckInputReader* reader, uint32_t first, uint32_t separator, uint32_t close, const CheckValue* control, TypeId control_type)
{
    const Parser* parser = reader->parser;
    const uint32_t root = check_input_range_root(reader, first, separator);
    const uint32_t before = reader->output->report_count;
    check_input_report_typed(reader, first, CHECK_INPUT_GENERIC_NO_MATCH, control_type, BUSTER_CHECK_NONE, 0);
    if (reader->output->report_count > before && root < parser->tokens.count && control_type == control->type)
    {
        reader->output->reports[before].type_spelling = check_input_token_type_spelling(reader->output, parser, root, parser->tree.roles[root] == PARSE_ROLE_CLOSE_CAST);
    }
    if (reader->output->report_count > before)
    {
        // (At the selection's `)`, after its associations' warnings, as clang's CreateGenericSelectionExpr gives it, #2914.)
        reader->output->reports[before].completion = close + 1;
        reader->output->reports[before].suborder = BUSTER_CHECK_GENERIC_SUBORDER_LAST;
    }
}

static uint32_t check_input_selection_generic(CheckInputReader* reader, uint32_t first, uint32_t separator, uint32_t close,
                                              const CheckValue* control, bool publish)
{
    const Parser* parser = reader->parser;
    const uint64_t mark = reader->scratch->length;
    const TypeId control_type = check_constant_control_type(reader, control);
    CheckGenericSet seen;
    bool valid = control_type != 0 && check_generic_initialize(reader, &seen, check_generic_associations(parser, separator + 1, close), control_type, close + 1);
    uint32_t chosen = BUSTER_CHECK_NONE;
    uint32_t fallback = BUSTER_CHECK_NONE;
    uint32_t association = separator + 1;
    // A second default or a type compatible with an earlier association's stopped the walk (#2914).
    bool duplicate = false;
    // The associations of a type read so far (check_generic_suborder's ordinals).
    uint32_t ordinal = 0;
    while (valid && association < close)
    {
        const uint32_t colon = check_constant_punctuation(parser, association, close, PARSE_KIND_COLON);
        const uint32_t after = colon < close ? check_constant_punctuation(parser, colon + 1, close, PARSE_KIND_COMMA) : close;
        valid = association < colon && colon < close && colon + 1 < after;
        const uint32_t root = valid ? check_input_range_root(reader, colon + 1, after) : BUSTER_CHECK_NONE;
        valid &= root != BUSTER_CHECK_NONE;
        if (valid && parser->tokens.kinds[association] == PARSE_KIND_DEFAULT)
        {
            duplicate = association + 1 == colon && fallback != BUSTER_CHECK_NONE;
            valid = association + 1 == colon && fallback == BUSTER_CHECK_NONE;
            fallback = root;
        }
        else if (valid)
        {
            const TypeId type = reader->selection_types[colon];
            valid = type != 0;
            if (valid && publish)
            {
                check_generic_unreachable(reader, association, colon, type, close, ordinal);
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
                    valid &= chosen == BUSTER_CHECK_NONE;
                    chosen = root;
                }
            }
        }
        association = after + 1;
    }
    chosen = chosen != BUSTER_CHECK_NONE ? chosen : fallback;
    if (duplicate && publish)
    {
        check_input_generic_duplicates(reader, NULL, separator, close);
    }
    if (valid && publish && chosen == BUSTER_CHECK_NONE)
    {
        check_input_generic_no_match(reader, first, separator, close, control, control_type);
    }
    valid &= chosen != BUSTER_CHECK_NONE;
    if (valid && publish)
    {
        check_input_selection_set(reader, close, chosen);
        check_input_sparse_mark(reader, close, chosen < reader->parser->tokens.count);
        association = separator + 1;
        while (association < close)
        {
            const uint32_t colon = check_constant_punctuation(parser, association, close, PARSE_KIND_COLON);
            const uint32_t after = check_constant_punctuation(parser, colon + 1, close, PARSE_KIND_COMMA);
            if (chosen < colon + 1 || chosen >= after)
            {
                check_input_warning_suppress(reader, colon + 1, after, CHECK_WARNING_INTEGER_OVERFLOW);
            }
            association = after + 1;
        }
    }
    arena_pop_to(reader->scratch, mark);
    return valid ? chosen : BUSTER_CHECK_NONE;
}

// A close of the postorder that the selections' pass reads, and whether it selected: one whose first child is a _Generic
// or __builtin_choose_expr token, and which the reader kept (in the expressions' limit, not ignored, a keyword's close).
// Others select nothing and are valid.
static bool check_input_selection(CheckInputReader* reader, uint32_t close)
{
    const Parser* parser = reader->parser;
    const uint32_t keyword = reader->first_child[close];
    const uint32_t name = keyword < parser->tokens.count ? parser->tokens.names[keyword] : 0;
    bool valid = true;
    if (reader->ends[close] < check_input_expression_limit(reader, close) && !reader->ignored[close] && parser->tree.roles[close] == PARSE_ROLE_CLOSE_KEYWORD &&
        (name == C_NAME_GENERIC || name == C_NAME_BUILTIN_CHOOSE_EXPR))
    {
        const uint32_t first = keyword + 2;
        const uint32_t separator = check_constant_punctuation(parser, first, close, PARSE_KIND_COMMA);
        const uint32_t reports = reader->output->report_count;
        CheckValue control = { 0 };
        bool selected = first < separator && separator < close && check_input_evaluate_cached(reader, first, separator, &control);
        if (selected && name == C_NAME_GENERIC)
        {
            selected = check_input_selection_generic(reader, first, separator, close, &control, true) != BUSTER_CHECK_NONE;
            check_input_warning_suppress(reader, first, separator, check_constant_unevaluated_warnings());
        }
        else if (selected)
        {
            const uint32_t next = check_constant_punctuation(parser, separator + 1, close, PARSE_KIND_COMMA);
            bool condition = false;
            selected = next < close && check_input_integer_ice(reader, &control) && check_action_truth(reader->types, &control, &condition);
            const uint32_t root = selected ? check_input_range_root(reader, condition ? separator + 1 : next + 1, condition ? next : close) : BUSTER_CHECK_NONE;
            selected &= root != BUSTER_CHECK_NONE;
            if (selected)
            {
                check_input_selection_set(reader, close, root);
                check_input_sparse_mark(reader, close, root < reader->parser->tokens.count);
                check_input_constant_fold_warning(reader, first, separator, &control, true, first, false);
                check_input_warning_suppress(reader, condition ? next + 1 : separator + 1, condition ? close : next, CHECK_WARNING_INTEGER_OVERFLOW);
            }
        }
        if (!selected && reader->output->report_count == reports)
        {
            check_input_report(reader, keyword, CHECK_INPUT_DECLARATION);
        }
        valid = selected;
    }
    return valid;
}

// The postorder positions of the closes whose first child is a _Generic or __builtin_choose_expr token, as bits of
// `positions` ((count + 63) / 64 words, zeroed), and how many there are (#877). AVX-512 compares 16 tokens' names at a
// time with the two names and maps each such token to its parent, of which it must be the first child: a unit has few
// of them, where the walk visited every token.
static uint32_t check_input_selection_positions(const uint32_t* names, const uint32_t* parents, const uint32_t* first_child,
                                                const uint32_t* postorder_positions, uint32_t count, uint64_t* positions)
{
    uint32_t found = 0;
    const __m512i generic = _mm512_set1_epi32((int32_t)C_NAME_GENERIC);
    const __m512i choose = _mm512_set1_epi32((int32_t)C_NAME_BUILTIN_CHOOSE_EXPR);
    for (uint32_t first = 0; first < count; first += 16)
    {
        const __mmask16 lanes = (__mmask16)check_input_scan_all(first, count);
        const __m512i spelled = _mm512_maskz_loadu_epi32(lanes, names + first);
        for (uint32_t keywords = (uint32_t)(_mm512_mask_cmpeq_epi32_mask(lanes, spelled, generic) | _mm512_mask_cmpeq_epi32_mask(lanes, spelled, choose));
             keywords != 0; keywords &= keywords - 1)
        {
            const uint32_t keyword = first + (uint32_t)__builtin_ctz(keywords);
            const uint32_t close = parents[keyword];
            if (close < count && first_child[close] == keyword)
            {
                const uint32_t position = postorder_positions[close];
                positions[position / 64] |= UINT64_C(1) << (position % 64);
                found += 1;
            }
        }
    }
    return found;
}

// Each _Generic's and __builtin_choose_expr's selection, in postorder, so that a selection's operands are selected
// before it. It visits only the closes check_input_selection_positions finds, in the order of their bits, the order a
// walk of every token would visit them in; where it has no room for its bits, it walks: the same visits.
static bool check_input_selections(CheckInputReader* reader)
{
    const Parser* parser = reader->parser;
    const uint32_t count = parser->tokens.count;
    const uint64_t mark = reader->scratch->length;
    const uint64_t words = ((uint64_t)count + 63) / 64;
    uint64_t* positions = words == 0 ? NULL : BUSTER_ARENA_PUSH_ARRAY(reader->scratch, uint64_t, words);
    bool valid = true;
    if (positions != NULL)
    {
        memset(positions, 0, words * sizeof(uint64_t));
        check_input_selection_positions(parser->tokens.names, parser->tree.parents, reader->first_child, reader->postorder_positions, count, positions);
        for (uint64_t word = 0; word < words; word += 1)
        {
            for (uint64_t bits = positions[word]; bits != 0; bits &= bits - 1)
            {
                valid &= check_input_selection(reader, reader->postorder[word * 64 + (uint64_t)__builtin_ctzll(bits)]);
            }
        }
    }
    else
    {
        for (uint32_t position = 0; position < count; position += 1)
        {
            valid &= check_input_selection(reader, reader->postorder[position]);
        }
    }
    arena_pop_to(reader->scratch, mark);
    return valid;
}
