// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Builtin witnesses describe syntax which the producer has actually seen. A pointer's type or a value's default
// object-zero fields never prove its origin. Unknown paths remain unknown; the typed query action supplies the
// specified conservative result and never reads source-program memory. An atomic's address also takes, from here, the
// alignment of the declaration its lvalue path starts at (base_token), as clang gives a declaration's.

static bool check_input_complex_builtin(CBuiltinId builtin)
{
    return builtin >= CBUILTIN_CREAL && builtin <= CBUILTIN_CIMAGL;
}

static TypeId check_input_complex_format(CBuiltinId builtin)
{
    const uint32_t format = ((uint32_t)builtin - CBUILTIN_CREAL) % 3;
    return format == 1 ? BUSTER_TYPE_FLOAT : format == 2 ? BUSTER_TYPE_LONG_DOUBLE : BUSTER_TYPE_DOUBLE;
}

// The graph is appended in postorder, so every syntactic effect summary is computed once. Unlike ordinary
// constant folding, conditional and logical nodes retain effects from every source arm. Typed volatile reads
// are added by the checker after conversions; this producer witness describes explicit source effects only.
static bool check_input_builtin_syntax_effects(CheckInputReader* reader, uint32_t root)
{
    const CheckGraph* graph = &reader->output->graph;
    if (root < graph->count && reader->builtin_syntax_effects == 0)
    {
        reader->builtin_syntax_effects = arena_push_array(reader->scratch, graph->capacity, sizeof(uint8_t), 1);
        reader->output->resource |= reader->builtin_syntax_effects == 0;
    }
    while (!reader->output->resource && root < graph->count && reader->builtin_syntax_count <= root)
    {
        const uint32_t node = reader->builtin_syntax_count++;
        const CheckOp op = (CheckOp)graph->ops[node];
        const CBuiltinId builtin = (CBuiltinId)graph->members[node];
        bool effects = op == CHECK_OP_CALL || op == CHECK_OP_BUILTIN_X86 || op == CHECK_OP_ASSIGN || op == CHECK_OP_BUILTIN_OVERFLOW || op == CHECK_OP_VARARGS ||
                       op == CHECK_OP_BUILTIN_ATOMIC || (op >= CHECK_OP_PRE_INCREMENT && op <= CHECK_OP_BIT_XOR_ASSIGN);
        effects |= op == CHECK_OP_VALUE && (check_graph_leaf_flags(graph, node) & BUSTER_CHECK_SIDE_EFFECT) != 0;
        effects |= op == CHECK_OP_STATEMENT_VALUE && (graph->members[node] & BUSTER_CHECK_SIDE_EFFECT) != 0;
        effects |= op == CHECK_OP_BUILTIN_MISC && (builtin == CBUILTIN_UNREACHABLE || builtin == CBUILTIN_TRAP ||
                   builtin == CBUILTIN_PREFETCH || builtin == CBUILTIN_MEMCPY || builtin == CBUILTIN_MEMSET ||
                   builtin == CBUILTIN_MEMMOVE || builtin == CBUILTIN_ALLOCA || cbuiltin_carry(builtin) ||
                   (builtin >= CBUILTIN_ALLOCA_UNINITIALIZED && builtin <= CBUILTIN_ALLOCA_WITH_ALIGN_UNINITIALIZED));
        effects |= op == CHECK_OP_BUILTIN_VECTOR && (builtin == CBUILTIN_NONTEMPORAL_STORE || builtin == CBUILTIN_MASKED_STORE ||
                                                     builtin == CBUILTIN_MASKED_COMPRESS_STORE || builtin == CBUILTIN_MASKED_SCATTER);
        const bool unevaluated = op == CHECK_OP_SIZEOF || op == CHECK_OP_ALIGNOF || op == CHECK_OP_BUILTIN_QUERY ||
                                 (op == CHECK_OP_BUILTIN_FLOAT && cbuiltin_float_nan(builtin)) ||
                                 (op == CHECK_OP_BUILTIN_VECTOR && builtin == CBUILTIN_NONDETERMINISTIC_VALUE);
        if (!unevaluated)
        {
            const uint32_t operands[3] = { graph->operand0[node], graph->operand1[node], graph->operand2[node] };
            for (uint32_t operand = 0; operand < BUSTER_ARRAY_LENGTH(operands); operand += 1)
            {
                const uint32_t child = operands[operand];
                effects |= child < node && reader->builtin_syntax_effects[child] != 0;
            }
            if (check_graph_has_arguments(op))
            {
                uint32_t count = graph->argument_counts[node];
                if (op == CHECK_OP_BUILTIN_VECTOR && builtin == CBUILTIN_SHUFFLEVECTOR && count > 2)
                {
                    count = 2;
                }
                for (uint32_t argument = 0; argument < count; argument += 1)
                {
                    const uint32_t child = graph->argument_nodes[graph->argument_offsets[node] + argument];
                    effects |= child < node && reader->builtin_syntax_effects[child] != 0;
                }
            }
        }
        reader->builtin_syntax_effects[node] = effects;
    }
    return !reader->output->resource && root < reader->builtin_syntax_count && reader->builtin_syntax_effects[root] != 0;
}

// clang's alignment of an object's declaration, its log2 (ASTContext::getDeclAlign): its aligned attributes', its earlier
// declarations' among them (#4162), alone, which may be less than the type's, or else the type's, at least 16 for an
// array of 16 bytes or more (x86-64's large arrays).
static uint32_t check_input_declaration_alignment(const CheckInputReader* reader, uint32_t declaration, TypeId type)
{
    const uint8_t alignment = check_input_declared_alignment(check_input_attributes_at(reader->output, declaration));
    uint32_t result = type_alignment_log2(reader->types, type);
    if (alignment != 0)
    {
        result = (uint32_t)alignment - 1;
    }
    else if (type_large_array(reader->types, type) && result < 4)
    {
        result = 4;
    }
    return result;
}

// The object an identifier names, of a complete type that isn't variably modified, or BUSTER_CHECK_NONE: its declaration.
static uint32_t check_input_evidence_object(const CheckInputReader* reader, uint32_t token)
{
    const Parser* parser = reader->parser;
    uint32_t result = BUSTER_CHECK_NONE;
    if (token < parser->tokens.count && parser->tokens.kinds[token] == PARSE_KIND_IDENTIFIER)
    {
        const uint32_t declaration = reader->output->declarations[token];
        const TypeId type = reader->declared_types[token];
        const uint8_t kind = type != 0 ? type_kind(reader->types, type_strip_aligned(reader->types, type)) : 0;
        if (declaration < parser->tokens.count && type != 0 && kind != BUSTER_TYPE_KIND_FUNCTION && type_is_complete(reader->types, type) &&
            (type_inherited_flags(reader->types, type) & BUSTER_TYPE_FLAG_VARIABLY_MODIFIED) == 0)
        {
            result = declaration;
        }
    }
    return result;
}

// An integer literal token's value (bases 2/8/10/16, suffixes skipped), or false for any other spelling.
static bool check_input_evidence_number(CheckInputReader* reader, uint32_t token, uint64_t* value)
{
    const Parser* parser = reader->parser;
    // A number token's spelling is in the preprocessor's output (its name column is 0): the bytes at its location.
    const uint32_t source = parse_source_index(&parser->tokens, token);
    if (source >= reader->pp->output.count)
    {
        return false;
    }
    const uint32_t location = reader->pp->output.locations[source];
    const uint32_t end = reader->pp->output.values[source];
    const uint8_t* const bytes = end >= location ? pp_location_bytes(reader->pp, location) : NULL;
    if (bytes == NULL)
    {
        return false;
    }
    const uint32_t length = end - location;
    uint32_t base = 10;
    uint32_t at = 0;
    if (length > 1 && bytes[0] == '0' && (bytes[1] == 'x' || bytes[1] == 'X'))
    {
        base = 16;
        at = 2;
    }
    else if (length > 1 && bytes[0] == '0' && (bytes[1] == 'b' || bytes[1] == 'B'))
    {
        base = 2;
        at = 2;
    }
    else if (length > 1 && bytes[0] == '0')
    {
        base = 8;
    }
    uint64_t result = 0;
    bool any = false;
    for (; at < length; at += 1)
    {
        const uint8_t c = bytes[at];
        if (c == '\'')
        {
            continue;
        }
        uint32_t digit = 0;
        if (c >= '0' && c <= '9')
        {
            digit = c - '0';
        }
        else if (c >= 'a' && c <= 'f')
        {
            digit = c - 'a' + 10;
        }
        else if (c >= 'A' && c <= 'F')
        {
            digit = c - 'A' + 10;
        }
        else
        {
            break;
        }
        if (digit >= base || result > (UINT64_MAX - digit) / base)
        {
            return false;
        }
        result = result * base + digit;
        any = true;
    }
    for (; at < length; at += 1)
    {
        const uint8_t c = bytes[at];
        if (c != 'u' && c != 'U' && c != 'l' && c != 'L')
        {
            return false;
        }
    }
    *value = result;
    return any;
}

// A constant subscript or offset: a literal with optional sign and parentheses, or false for anything else.
static bool check_input_evidence_integer(CheckInputReader* reader, uint32_t first, uint32_t end, int64_t* value)
{
    const Parser* parser = reader->parser;
    bool negate = false;
    while (first < end)
    {
        const uint8_t kind = parser->tokens.kinds[first];
        if (kind == PARSE_KIND_L_PAREN && parser->tree.parents[first] == end - 1 && parser->tree.roles[first] == PARSE_ROLE_OPEN_GROUP)
        {
            first += 1;
            end -= 1;
        }
        else if (kind == PARSE_KIND_MINUS && parser->tree.roles[first] == PARSE_ROLE_PREFIX)
        {
            negate = !negate;
            first += 1;
        }
        else if (kind == PARSE_KIND_PLUS && parser->tree.roles[first] == PARSE_ROLE_PREFIX)
        {
            first += 1;
        }
        else
        {
            break;
        }
    }
    if (first + 1 != end || parser->tokens.kinds[first] != PARSE_KIND_NUMBER)
    {
        return false;
    }
    uint64_t magnitude = 0;
    if (!check_input_evidence_number(reader, first, &magnitude))
    {
        return false;
    }
    if (negate)
    {
        if (magnitude > (uint64_t)INT64_MAX + 1)
        {
            return false;
        }
        *value = magnitude == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(int64_t)magnitude;
    }
    else
    {
        if (magnitude > (uint64_t)INT64_MAX)
        {
            return false;
        }
        *value = (int64_t)magnitude;
    }
    return true;
}

// The bound a postfix path from an object's start proves (#4918): tokens [at, end) are subscripts, member accesses and a
// trailing pointer arithmetic over constant indices, starting from a complete object of `type` and `whole` bytes. On
// success sizes[0]/sizes[2] are the whole-object remaining size and sizes[1]/sizes[3] the nearest subobject's (the last
// member reached, or the object itself), each clamped to zero past its end as clang computes them; *decays says the path
// denotes a pointer into the object without an &. Anything else (a variable index, an arrow through a pointer, a
// bit-field) stays unknown.
static bool check_input_evidence_path(CheckInputReader* reader, uint32_t at, uint32_t end, TypeId type, uint64_t whole, uint64_t sizes[4],
                                      bool* decays)
{
    const Parser* parser = reader->parser;
    const TypeTable* const types = reader->types;
    TypeId current = type_strip_aligned(types, type);
    __int128 offset = 0;
    __int128 sub_begin = 0;
    uint64_t sub_size = whole;
    *decays = type_kind_is_array(type_kind(types, current));
    while (at < end)
    {
        const uint8_t kind = parser->tokens.kinds[at];
        if (kind == PARSE_KIND_L_SQUARE)
        {
            const uint32_t close = parser->tree.parents[at];
            const bool array = type_kind_is_array(type_kind(types, current));
            const TypeId element = array ? type_element(types, current) : 0;
            int64_t index = 0;
            const uint64_t element_size = element != 0 ? type_size(types, element) : 0;
            if (close >= end || close <= at + 1 || !array || element_size == 0 ||
                !check_input_evidence_integer(reader, at + 1, close, &index))
            {
                return false;
            }
            // An index past the object still proves a bound: clang's remaining size is 0 there, computed without overflow.
            if (element_size != 0 && (index < 0 ? (uint64_t)(-(index + 1)) + 1 : (uint64_t)index) > (UINT64_MAX / element_size) / 2)
            {
                return false;
            }
            offset += (__int128)index * element_size;
            current = type_strip_aligned(types, element);
            *decays = true;
            at = close + 1;
        }
        else if (kind == PARSE_KIND_PERIOD && at + 1 < end && parser->tokens.kinds[at + 1] == PARSE_KIND_IDENTIFIER)
        {
            const uint8_t record_kind = type_kind(types, current);
            uint64_t bits = 0;
            uint32_t qualifiers = 0;
            const uint32_t member = (record_kind == BUSTER_TYPE_KIND_STRUCT || record_kind == BUSTER_TYPE_KIND_UNION) ?
                                        type_lookup_member(types, current, parser->tokens.names[at + 1], &bits, &qualifiers) :
                                        0;
            const TypeId member_type = member != 0 ? types->members.type[member] : 0;
            const uint64_t member_size = member_type != 0 ? type_size(types, member_type) : 0;
            if (member == 0 || (types->members.flags[member] & BUSTER_TYPE_MEMBER_BIT_FIELD) != 0 || bits % 8 != 0 || member_size == 0)
            {
                return false;
            }
            offset += bits / 8;
            sub_begin = offset;
            sub_size = member_size;
            current = type_strip_aligned(types, member_type);
            *decays = *decays || type_kind_is_array(type_kind(types, current));
            at += 2;
        }
        else if ((kind == PARSE_KIND_PLUS || kind == PARSE_KIND_MINUS) && at + 1 < end)
        {
            const TypeId element = type_kind_is_array(type_kind(types, current)) ? type_element(types, current) : current;
            const uint64_t element_size = type_size(types, element);
            int64_t delta = 0;
            if (element_size == 0 || !check_input_evidence_integer(reader, at + 1, end, &delta) ||
                (delta < 0 ? (uint64_t)(-(delta + 1)) + 1 : (uint64_t)delta) > (UINT64_MAX / element_size) / 2)
            {
                return false;
            }
            offset += (kind == PARSE_KIND_PLUS ? (__int128)delta : -(__int128)delta) * element_size;
            *decays = *decays || type_kind_is_array(type_kind(types, current));
            at = end;
        }
        else
        {
            return false;
        }
    }
    const __int128 whole_physical = whole;
    const __int128 within = offset - sub_begin;
    sizes[0] = sizes[2] = offset < 0 || offset > whole_physical ? 0 : whole - (uint64_t)offset;
    sizes[1] = sizes[3] = within < 0 || within > sub_size ? 0 : sub_size - (uint64_t)within;
    return true;
}

static void check_input_builtin_evidence(CheckInputReader* reader, uint32_t first, uint32_t end, CheckBuiltinCall* evidence)
{
    const Parser* parser = reader->parser;
    // The leftmost identifier past prefix operators, casts and parentheses, whose declaration starts an lvalue path there.
    uint32_t base = first;
    bool leading = true;
    while (leading && base < end)
    {
        const uint8_t role = parser->tree.roles[base];
        const uint8_t kind = parser->tokens.kinds[base];
        const uint32_t close = parser->tree.parents[base];
        if (kind == PARSE_KIND_L_PAREN && role == PARSE_ROLE_OPEN_GROUP)
        {
            base += 1;
        }
        else if (role == PARSE_ROLE_OPEN_CAST && close > base && close + 1 < end)
        {
            base = close + 1;
        }
        else if ((kind == PARSE_KIND_AMP || kind == PARSE_KIND_STAR) && role == PARSE_ROLE_PREFIX)
        {
            base += 1;
        }
        else
        {
            leading = false;
        }
    }
    // The functions the argument names, by their objects (the first four distinct): __builtin_function_start's operand.
    for (uint32_t token = first; token < end; token += 1)
    {
        const uint32_t declaration = parser->tokens.kinds[token] == PARSE_KIND_IDENTIFIER ? reader->output->declarations[token] : BUSTER_CHECK_NONE;
        const uint32_t function = declaration < parser->tokens.count && reader->declaration_kinds[declaration] == C_BINDING_FUNCTION ? reader->objects[declaration] : 0;
        bool known = function == 0;
        for (uint32_t i = 0; i < evidence->function_object_count; i += 1)
        {
            known |= evidence->function_objects[i] == function;
        }
        if (!known && evidence->function_object_count < BUSTER_ARRAY_LENGTH(evidence->function_objects))
        {
            evidence->function_objects[evidence->function_object_count++] = function;
        }
    }
    const uint32_t object = base < end ? check_input_evidence_object(reader, base) : BUSTER_CHECK_NONE;
    if (object != BUSTER_CHECK_NONE)
    {
        evidence->base_token = base;
        evidence->base_alignment = (uint8_t)(check_input_declaration_alignment(reader, object, reader->declared_types[base]) + 1);
        evidence->base_object = reader->objects[object];
    }
    bool address = false;
    bool cast = false;
    while (first < end)
    {
        const uint8_t role = parser->tree.roles[first];
        const uint8_t kind = parser->tokens.kinds[first];
        const uint32_t close = parser->tree.parents[first];
        if (kind == PARSE_KIND_L_PAREN && close == end - 1 && role == PARSE_ROLE_OPEN_GROUP)
        {
            first += 1;
            end -= 1;
        }
        else if (role == PARSE_ROLE_OPEN_CAST && close > first && close + 1 < end)
        {
            cast = true;
            first = close + 1;
        }
        else if (kind == PARSE_KIND_AMP && role == PARSE_ROLE_PREFIX && !address)
        {
            address = true;
            first += 1;
        }
        else
        {
            break;
        }
    }
    uint64_t size = UINT64_MAX;
    uint64_t path_sizes[4] = { 0 };
    bool path_known = false;
    bool literal = false;
    if (first < end && (parser->tokens.kinds[first] == PARSE_KIND_STRING || check_input_function_name_token(parser, first)))
    {
        uint32_t after = first + (parser->tokens.kinds[first] != PARSE_KIND_STRING);
        while (after < end && parser->tokens.kinds[after] == PARSE_KIND_STRING)
        {
            after += 1;
        }
        const CheckInitString* string = check_input_string(reader, first);
        if (string != 0)
        {
            literal = parser->tokens.kinds[first] == PARSE_KIND_STRING;
            const TypeId element = type_element(reader->types, string->type);
            evidence->minimum_alignment = UINT64_C(1) << type_alignment_log2(reader->types, element);
            evidence->alignment_known = true;
            if (after == end)
            {
                evidence->string_literal_start = literal && !address;
                evidence->nan_payload_known = literal && !address && element == BUSTER_TYPE_CHAR && string->byte_count != 0 && string->byte_count - 1 <= UINT32_MAX;
                evidence->nan_payload = evidence->nan_payload_known ? string->bytes : 0;
                evidence->nan_payload_length = evidence->nan_payload_known ? (uint32_t)string->byte_count - 1 : 0;
                evidence->nan_payload_cast = evidence->nan_payload_known && cast;
                evidence->nan_payload_utf8 = evidence->nan_payload_known && string->utf8;
                evidence->nan_payload_token = first;
                size = string->byte_count;
            }
            else if (literal)
            {
                bool decays = false;
                path_known = check_input_evidence_path(reader, after, end, string->type, string->byte_count, path_sizes, &decays);
            }
        }
    }
    else if (first < end && parser->tokens.kinds[first] == PARSE_KIND_IDENTIFIER)
    {
        const uint32_t declaration = check_input_evidence_object(reader, first);
        const TypeId type = reader->declared_types[first];
        const uint64_t whole = type_size(reader->types, type);
        if (declaration != BUSTER_CHECK_NONE && whole != 0)
        {
            // A const object with a constant initializer (#4917): clang certifies a plain reference to it in
            // __builtin_constant_p (not volatile's, not an array's decay, not a variable initializer's).
            if (first + 1 == end)
            {
                const TypeId plain = type_strip_aligned(reader->types, type);
                const uint32_t qualifiers = type_qualifiers(plain);
                const uint8_t plain_kind = type_kind(reader->types, plain);
                if ((qualifiers & BUSTER_TYPE_CONST) != 0 && (qualifiers & BUSTER_TYPE_VOLATILE) == 0 && !type_kind_is_array(plain_kind) &&
                    plain_kind != BUSTER_TYPE_KIND_INCOMPLETE_ARRAY)
                {
                    const uint32_t begin = check_sparse_get(reader->output->initializer_begins, declaration);
                    const uint32_t init_end = check_sparse_get(reader->output->initializer_ends, declaration);
                    CheckValue init = { 0 };
                    if (begin != BUSTER_CHECK_NONE && init_end != BUSTER_CHECK_NONE && begin < init_end && init_end <= parser->tokens.count &&
                        check_input_evaluate(reader, begin, init_end, &init) && init.constant_kind != CHECK_CONSTANT_NONE &&
                        init.fault == CHECK_FAULT_NONE && (init.flags & BUSTER_CHECK_SIDE_EFFECT) == 0)
                    {
                        evidence->constant_p_const_object = true;
                    }
                }
            }
            if (first + 1 == end)
            {
                if (address || type_kind_is_array(type_kind(reader->types, type_strip_aligned(reader->types, type))))
                {
                    evidence->minimum_alignment = UINT64_C(1) << check_input_declaration_alignment(reader, declaration, type);
                    evidence->alignment_known = true;
                    size = whole;
                }
            }
            else
            {
                bool decays = false;
                if (check_input_evidence_path(reader, first + 1, end, type, whole, path_sizes, &decays) && (address || decays))
                {
                    evidence->minimum_alignment = UINT64_C(1) << check_input_declaration_alignment(reader, declaration, type);
                    evidence->alignment_known = true;
                    path_known = true;
                }
            }
        }
    }
    if (path_known)
    {
        // An interior or subobject path (#4918): whole-object and nearest-subobject bounds differ.
        for (uint32_t mode = 0; mode < 4; mode += 1)
        {
            evidence->object_size_known[mode] = true;
            evidence->object_size_source_constant[mode] = !literal || (mode & 1) != 0;
            evidence->object_sizes[mode] = path_sizes[mode];
        }
    }
    else if (size != UINT64_MAX)
    {
        // These paths point at a complete object itself: whole-object and nearest-subobject bounds coincide.
        // Conditional paths remain unknown here.
        for (uint32_t mode = 0; mode < 4; mode += 1)
        {
            evidence->object_size_known[mode] = true;
            evidence->object_size_source_constant[mode] = !literal || (mode & 1) != 0;
            evidence->object_sizes[mode] = size;
        }
    }
}

static uint32_t check_constant_punctuation(const Parser* parser, uint32_t first, uint32_t end, uint8_t punctuation);

// __builtin_annotation's string, its second argument from past `end` (its first's) to the call's closing parenthesis
// `closing`, in place of the first's: the string witnesses (CheckBuiltinCall.nan_payload) of a narrow string literal.
static __attribute__((noinline)) void check_input_annotation_evidence(CheckInputReader* reader, uint32_t end, uint32_t closing, CheckBuiltinCall* evidence)
{
    const uint32_t last = check_constant_punctuation(reader->parser, end + 1, closing, PARSE_KIND_COMMA);
    CheckBuiltinCall second = { 0 };
    if (last == closing && end + 1 < last)
    {
        check_input_builtin_evidence(reader, end + 1, last, &second);
    }
    evidence->nan_payload_known = second.nan_payload_known;
    evidence->nan_payload_cast = second.nan_payload_cast;
    evidence->nan_payload = second.nan_payload;
    evidence->nan_payload_length = second.nan_payload_length;
}

