// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Late transparent-union attributes (#1844). Clang keeps the first ABI arrangement of a complete function
// signature, including a variadic call's promoted tail. The emission walk supplies the source completion points;
// this immutable, sparse directory supplies the same answer to every lowering lane. ABI-only ordinary-union rows
// preserve the pre-attribute convention without changing language types or the calling convention's hot kernels.

typedef struct CheckLowerTransparentUse CheckLowerTransparentUse;
#define BUSTER_CHECK_LOWER_SIGNATURE_DEFINITION (UINT32_MAX - 1u)
struct CheckLowerTransparentUse
{
    TypeId function;
    uint32_t node;
    uint32_t point;
    const CheckLowerDump* dump;
    uint32_t line;
    bool chain;
};

// A generated address may have no pointer row in the frozen type table. Retain its canonical pointee instead of
// making a type during lowering; a source pointer is compared through its pointee when necessary. Ordinary types
// and generated pointers that already have a row keep their actual TypeId.
typedef struct CheckLowerTransparentArgument CheckLowerTransparentArgument;
struct CheckLowerTransparentArgument
{
    TypeId type;
    bool address;
};

struct CheckLowerTransparent
{
    CheckLowerTransparentUse* uses;
    uint32_t* keys;
    TypeId* ordinary;
    uint8_t* chain_calls;
    uint32_t count;
    uint32_t first;
};

static uint32_t check_lower_transparent_rows(const CheckProgram* program)
{
    const TypeTable* types = program->types;
    const uint32_t count = check_program_abi_late(program, NULL) ? types->types.count : 0;
    uint32_t rows = 0;
    for (uint32_t i = 0; i < count; i += 64)
    {
        const uint32_t left = count - i;
        const __mmask64 active = left >= 64 ? UINT64_MAX : (UINT64_C(1) << left) - 1;
        const __m512i kinds = _mm512_maskz_loadu_epi8(active, types->types.kind + i);
        const __m512i flags = _mm512_maskz_loadu_epi8(active, types->types.flags + i);
        const __mmask64 unions = active & _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_TYPE_KIND_UNION)) &
                                 _mm512_test_epi8_mask(flags, _mm512_set1_epi8((char)BUSTER_TYPE_FLAG_TRANSPARENT_UNION));
        rows += (uint32_t)__builtin_popcountll(unions);
    }
    return rows;
}

static TypeId check_lower_transparent_function(const CheckProgram* program, uint32_t node)
{
    const CheckGraph* graph = &program->input->graph;
    TypeId type = 0;
    if (node < graph->count)
    {
        const uint32_t callee = graph->ops[node] == CHECK_OP_CALL ? graph->operand0[node] : node;
        if (callee < graph->count)
        {
            const CheckValue value = check_stream_value(program->stream, callee);
            type = graph->ops[node] == CHECK_OP_CALL || (value.category == CHECK_FUNCTION && value.constant_kind == CHECK_CONSTANT_ADDRESS) ? value.type : 0;
            type = type_strip_aligned(program->types, type);
            if (type_kind(program->types, type) == BUSTER_TYPE_KIND_POINTER)
            {
                type = type_strip_aligned(program->types, type_element(program->types, type));
            }
            type = type_kind(program->types, type) == BUSTER_TYPE_KIND_FUNCTION ? type : 0;
        }
        if (graph->ops[node] == CHECK_OP_CALL)
        {
            const uint32_t overload = check_program_builtin_index(program->stream->overloads, program->stream->overload_count, sizeof(CheckOverloadEffect), node);
            type = overload != BUSTER_CHECK_NONE ? program->stream->overloads[overload].selected.type : type;
        }
        else if (program->abi_emission_types != NULL && program->abi_emission_types[node] != 0)
        {
            type = program->abi_emission_types[node];
        }
    }
    return type;
}

static uint32_t check_lower_transparent_arguments(const CheckProgram* program, CheckLowerTransparentUse use, uint32_t* required)
{
    const TypeTable* types = program->types;
    uint32_t parameters = 0;
    (void)type_parameters(types, use.function, &parameters);
    const uint8_t flags = types->types.flags[type_index(use.function)];
    const bool prototype = (flags & BUSTER_TYPE_FLAG_PROTOTYPE) != 0;
    const bool variadic = (flags & BUSTER_TYPE_FLAG_VARIADIC) != 0;
    const bool call = use.node < program->input->graph.count;
    const bool definition = use.node == BUSTER_CHECK_LOWER_SIGNATURE_DEFINITION;
    const uint32_t actual = use.dump != NULL ? program->input->graph.argument_counts[use.node] - 1 + use.dump->lines[use.line].count :
                            call ? program->input->graph.argument_counts[use.node] : 0;
    const uint32_t count = call && (variadic || !prototype) ? actual : prototype || definition ? parameters : 0;
    *required = variadic ? parameters : prototype || use.node == BUSTER_CHECK_LOWER_SIGNATURE_DEFINITION ? UINT32_MAX : call ? count : 0;
    return count;
}

static CheckLowerTransparentArgument check_lower_transparent_pointer(const TypeTable* types, TypeId pointee)
{
    const TypeId pointer = type_find_pointer(types, pointee);
    return (CheckLowerTransparentArgument){ .type = pointer != 0 ? pointer : pointee, .address = pointer == 0 };
}

static CheckLowerTransparentArgument check_lower_transparent_argument_type(const CheckProgram* program, CheckLowerTransparentUse use, uint32_t argument)
{
    const TypeTable* types = program->types;
    uint32_t parameters = 0;
    const TypeId* declared = type_parameters(types, use.function, &parameters);
    const CheckGraph* graph = &program->input->graph;
    const bool prototype = (types->types.flags[type_index(use.function)] & BUSTER_TYPE_FLAG_PROTOTYPE) != 0;
    const bool definition = use.node == BUSTER_CHECK_LOWER_SIGNATURE_DEFINITION;
    CheckLowerTransparentArgument result = { 0 };
    if (argument < parameters && (prototype || definition))
    {
        result.type = definition && !prototype ? check_input_kr_parameter_type(types, declared[argument]) : declared[argument];
    }
    else if (use.dump == NULL)
    {
        result.type = program->stream->argument_conversions[graph->argument_offsets[use.node] + argument].type;
    }
    else
    {
        const uint32_t rest = graph->argument_counts[use.node] - 2;
        if (argument < rest)
        {
            const uint32_t first = graph->argument_offsets[use.node];
            const CheckValue value = check_stream_value(program->stream, graph->argument_nodes[first + 2 + argument]);
            const TypeId raw = type_strip_aligned(types, value.type);
            TypeId type = type_unqualified(raw);
            uint8_t kind = type_kind(types, type);
            if (value.category == CHECK_LVALUE && kind == BUSTER_TYPE_KIND_ATOMIC)
            {
                type = type_unqualified(type_element(types, type));
                kind = type_kind(types, type);
            }
            if (type_kind_is_array(kind) || kind == BUSTER_TYPE_KIND_FUNCTION)
            {
                result = check_lower_transparent_pointer(types, type_kind_is_array(kind) ? type_element(types, raw) : type);
            }
            else
            {
                result.type = (value.flags & BUSTER_CHECK_BIT_FIELD) != 0 ? type_promote_bit_field(types, type, value.bit_width) :
                              type == BUSTER_TYPE_FLOAT || type == BUSTER_TYPE_HALF ? BUSTER_TYPE_DOUBLE :
                              kind == BUSTER_TYPE_KIND_INTEGER || kind == BUSTER_TYPE_KIND_ENUM ? type_promote(types, type) : type;
            }
        }
        else if (argument == rest)
        {
            result = check_lower_transparent_pointer(types, BUSTER_TYPE_CHAR);
        }
        else
        {
            const CheckLowerDumpLine* line = use.dump->lines + use.line;
            const CheckLowerDumpOperand* operand = use.dump->operands + line->first + argument - rest - 1;
            if (operand->kind == CHECK_LOWER_DUMP_STRING || operand->kind == CHECK_LOWER_DUMP_ADDRESS)
            {
                result = check_lower_transparent_pointer(types, operand->kind == CHECK_LOWER_DUMP_STRING ? BUSTER_TYPE_CHAR : operand->type);
            }
            else
            {
                result.type = operand->kind == CHECK_LOWER_DUMP_VALUE ? operand->promoted : BUSTER_TYPE_ULONG;
            }
        }
    }
    result.type = result.address ? result.type : type_unqualified(type_strip_aligned(types, result.type));
    return result;
}

static TypeAnswer check_lower_transparent_argument_same(const TypeTable* types, CheckLowerTransparentArgument left, CheckLowerTransparentArgument right)
{
    if (left.address != right.address)
    {
        CheckLowerTransparentArgument* pointer = left.address ? &right : &left;
        pointer->address = type_kind(types, pointer->type) == BUSTER_TYPE_KIND_POINTER;
        pointer->type = pointer->address ? type_element(types, pointer->type) : pointer->type;
    }
    return left.address != right.address ? TYPE_ANSWER_NO : left.type == right.type ? TYPE_ANSWER_YES : type_same_canonical(types, left.type, right.type);
}

// Whether a use's arrangement takes the implicit size arguments of its function's pass_object_size parameters (#1844),
// which clang's key has: its arrangement of a function's type (a definition's, an alias's, an address's) appends a
// size_t after each such parameter (appendParameterTypes), and a call's arguments have them only where its callee is a
// declaration whose parameters have the attribute (EmitCallArgs: a direct call, or a generated printer line's), not a
// call through a pointer nor one of a function a typedef declared. (The calls here pass no such argument: #1361.)
static bool check_lower_transparent_sizes(const CheckProgram* program, CheckLowerTransparentUse use)
{
    const TypeTable* types = program->types;
    const CheckInput* input = program->input;
    const CheckGraph* graph = &input->graph;
    const uint32_t count = type_kind(types, use.function) == BUSTER_TYPE_KIND_FUNCTION && type_function_has_parameter_abis(types, use.function) ?
                           (uint32_t)types->types.extent[type_index(use.function)] : 0;
    bool typed = false;
    for (uint32_t i = 0; !typed && i < count; i += 1)
    {
        typed = (type_parameter_info(types, use.function, i) & BUSTER_TYPE_PARAMETER_OBJECT_SIZE) != 0;
    }
    const bool call = use.node < graph->count && graph->ops[use.node] == CHECK_OP_CALL;
    uint32_t at = !typed ? BUSTER_CHECK_NONE : use.dump != NULL ? graph->argument_nodes[graph->argument_offsets[use.dump->node] + 1] :
                  call ? graph->operand0[use.node] : BUSTER_CHECK_NONE;
    for (uint32_t steps = 0; at < graph->count && steps < graph->count &&
         (graph->ops[at] == CHECK_OP_ADDRESS || graph->ops[at] == CHECK_OP_DEREFERENCE || graph->ops[at] == CHECK_OP_SELECT); steps += 1)
    {
        at = graph->operand0[at];
    }
    const uint32_t token = at < graph->count ? graph->tokens[at] : BUSTER_CHECK_NONE;
    const uint32_t declaration = token < input->token_count && input->declarations != NULL ? input->declarations[token] : BUSTER_CHECK_NONE;
    const CheckInputAttributes* attributes = declaration < input->token_count ? check_input_attributes_at(input, declaration) : NULL;
    return typed && ((use.dump == NULL && !call) || (attributes != NULL && attributes->object_sizes != NULL));
}

static uint32_t check_lower_transparent_key(const CheckProgram* program, CheckLowerTransparentUse use)
{
    uint32_t required = 0;
    const uint32_t count = check_lower_transparent_arguments(program, use, &required);
    const uint32_t abi = type_function_abi_kind(program->types, use.function);
    const uint32_t regparm = type_function_regparm(program->types, use.function);
    return count * UINT32_C(0x9e3779b9) ^ required * UINT32_C(0x85ebca6b) ^ abi ^ regparm * UINT32_C(0x27d4eb2f) ^ (use.chain ? UINT32_C(0xc2b2ae35) : 0) ^
           (check_lower_transparent_sizes(program, use) ? UINT32_C(0x5bd1e995) : 0);
}

static TypeAnswer check_lower_transparent_same(const CheckProgram* program, CheckLowerTransparentUse a, CheckLowerTransparentUse b)
{
    const TypeTable* types = program->types;
    uint32_t a_required = 0;
    uint32_t b_required = 0;
    const uint32_t a_count = check_lower_transparent_arguments(program, a, &a_required);
    const uint32_t b_count = check_lower_transparent_arguments(program, b, &b_required);
    const TypeId a_result = type_unqualified(type_return(types, a.function));
    const TypeId b_result = type_unqualified(type_return(types, b.function));
    bool same = a.chain == b.chain && a_count == b_count && a_required == b_required &&
                check_lower_transparent_sizes(program, a) == check_lower_transparent_sizes(program, b) &&
                type_function_abi_kind(types, a.function) == type_function_abi_kind(types, b.function) &&
                type_function_regparm(types, a.function) == type_function_regparm(types, b.function) &&
                ((types->types.flags[type_index(a.function)] ^ types->types.flags[type_index(b.function)]) & BUSTER_TYPE_FLAG_NORETURN) == 0;
    TypeAnswer answer = same && a_result != b_result ? type_same_canonical(types, a_result, b_result) : same ? TYPE_ANSWER_YES : TYPE_ANSWER_NO;
    same = answer == TYPE_ANSWER_YES;
    for (uint32_t i = 0; same && i < a_count; i += 1)
    {
        const CheckLowerTransparentArgument left = check_lower_transparent_argument_type(program, a, i);
        const CheckLowerTransparentArgument right = check_lower_transparent_argument_type(program, b, i);
        // A parameter's infos, its Swift ABI, noescape and object size, are clang's key's (ExtParameterInfo, #1844).
        same = type_parameter_info(types, a.function, i) == type_parameter_info(types, b.function, i);
        answer = same ? check_lower_transparent_argument_same(types, left, right) : TYPE_ANSWER_NO;
        same = answer == TYPE_ANSWER_YES;
    }
    return answer;
}

static void check_lower_transparent_append(CheckLowerTransparent* directory, const CheckProgram* program, CheckLowerTransparentUse use)
{
    if (use.function != 0 && use.point != BUSTER_CHECK_NONE)
    {
        directory->first = use.point < directory->first ? use.point : directory->first;
        uint32_t required = 0;
        const uint32_t count = check_lower_transparent_arguments(program, use, &required);
        bool relevant = false;
        for (uint32_t i = 0; !relevant && i < count; i += 1)
        {
            const CheckLowerTransparentArgument argument = check_lower_transparent_argument_type(program, use, i);
            relevant = !argument.address && type_is_transparent_union(program->types, argument.type);
        }
        if (relevant)
        {
            directory->uses[directory->count] = use;
            directory->keys[directory->count++] = check_lower_transparent_key(program, use);
        }
    }
}

static void check_lower_transparent_use(CheckLowerTransparent* directory, const CheckProgram* program, TypeId function, uint32_t node, uint32_t point)
{
    const CheckLowerTransparentUse use = {
        .function = function != 0 ? type_strip_aligned(program->types, function) : 0,
        .node = node,
        .point = point,
        .chain = directory->chain_calls != NULL && node < program->input->graph.count && directory->chain_calls[node] != 0,
    };
    check_lower_transparent_append(directory, program, use);
}

// A static-chain call has a separate clang CGFunctionInfo key. Its fixed hidden pointer and nest parameter are
// implicit here: the chain bit separates it from every ordinary signature, and the remaining arguments distinguish
// chain calls from one another. Find the call nodes once, sixteen graph operators at a time; no call scans parents.
static bool check_lower_transparent_chains(CheckLowerTransparent* directory, const CheckProgram* program, Arena* arena)
{
    const CheckGraph* graph = &program->input->graph;
    const uint32_t count = program->builtin_count != 0 ? graph->count : 0;
    bool valid = true;
    for (uint32_t n = 0; valid && n < count; n += 16)
    {
        const uint32_t left = count - n;
        const __mmask16 active = left >= 16 ? UINT16_MAX : (__mmask16)((1u << left) - 1);
        const __mmask16 misc = active & _mm512_cmpeq_epi32_mask(_mm512_maskz_loadu_epi32(active, graph->ops + n), _mm512_set1_epi32(CHECK_OP_BUILTIN_MISC));
        uint32_t chains = misc & _mm512_cmpeq_epi32_mask(_mm512_maskz_loadu_epi32(misc, graph->members + n), _mm512_set1_epi32(CBUILTIN_CALL_WITH_STATIC_CHAIN));
        if (chains != 0 && directory->chain_calls == NULL)
        {
            directory->chain_calls = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, (uint64_t)graph->count + 1);
            valid = directory->chain_calls != NULL;
            if (valid)
            {
                memset(directory->chain_calls, 0, (uint64_t)graph->count + 1);
            }
        }
        for (; valid && chains != 0; chains &= chains - 1)
        {
            const uint32_t node = n + (uint32_t)__builtin_ctz(chains);
            const uint32_t call = graph->argument_counts[node] != 0 ? graph->argument_nodes[graph->argument_offsets[node]] : BUSTER_CHECK_NONE;
            if (call < graph->count && graph->ops[call] == CHECK_OP_CALL)
            {
                directory->chain_calls[call] = 1;
            }
        }
    }
    return valid;
}

static bool check_lower_transparent_prepare(CheckLowerTransparent* directory, const CheckProgram* program, const CheckLowerInitializers* pools, AbiTable* abi, Arena* arena, uint32_t rows)
{
    const TypeTable* types = program->types;
    const CheckInput* input = program->input;
    const CheckGraph* graph = &input->graph;
    const uint32_t count = types->types.count;
    uint64_t room = (uint64_t)graph->count + program->alias_count + program->body_count;
    for (uint32_t d = 0; rows != 0 && room <= UINT32_MAX && d < pools->dump_count; d += 1)
    {
        room += pools->dumps[d].line_count;
    }
    bool valid = rows == 0 || room <= UINT32_MAX;
    if (valid && rows != 0)
    {
        directory->first = BUSTER_CHECK_NONE;
        directory->ordinary = BUSTER_ARENA_PUSH_ARRAY(arena, TypeId, count);
        directory->uses = BUSTER_ARENA_PUSH_ARRAY(arena, CheckLowerTransparentUse, room + 1);
        directory->keys = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, room + 1);
        valid = directory->ordinary != NULL && directory->uses != NULL && directory->keys != NULL && check_lower_transparent_chains(directory, program, arena);
        if (valid)
        {
            memset(directory->ordinary, 0, (uint64_t)count * sizeof(TypeId));
            uint32_t next = count;
            for (uint32_t i = 0; i < count; i += 1)
            {
                if (types->types.kind[i] == BUSTER_TYPE_KIND_UNION && (types->types.flags[i] & BUSTER_TYPE_FLAG_TRANSPARENT_UNION) != 0)
                {
                    directory->ordinary[i] = next << BUSTER_TYPE_INDEX_SHIFT;
                    memcpy(abi->rows + (uint64_t)next * BUSTER_ABI_ROW_BYTES, abi->rows + (uint64_t)i * BUSTER_ABI_ROW_BYTES, BUSTER_ABI_ROW_BYTES);
                    abi->pass[next] = abi->pass[i];
                    abi->stack_bytes[next] = abi->stack_bytes[i];
                    abi->alignment_log2[next] = abi->alignment_log2[i];
                    abi->storage[next] = abi->storage[i];
                    abi->layout[next] = abi->layout[i];
                    abi->results[next] = abi->results[i];
                    abi->transparent[next++] = 0;
                }
            }
            for (uint32_t n = 0; program->abi_emission_nodes != NULL && n < graph->count; n += 16)
            {
                const uint32_t left = graph->count - n;
                const __mmask16 active = left >= 16 ? UINT16_MAX : (__mmask16)((1u << left) - 1);
                uint32_t emitted = active & _mm512_cmpneq_epi32_mask(_mm512_maskz_loadu_epi32(active, program->abi_emission_nodes + n), _mm512_set1_epi32(-1));
                for (; emitted != 0; emitted &= emitted - 1)
                {
                    const uint32_t node = n + (uint32_t)__builtin_ctz(emitted);
                    const bool call = graph->ops[node] == CHECK_OP_CALL;
                    const TypeId function = check_lower_transparent_function(program, node);
                    check_lower_transparent_use(directory, program, function, call ? node : BUSTER_CHECK_NONE, program->abi_emission_nodes[node]);
                }
            }
            for (uint32_t b = 0; b < program->body_count; b += 1)
            {
                const CheckProgramBody* body = program->bodies + b;
                const bool eager = program->body_eager == NULL || program->body_eager[b] != 0;
                const uint32_t point = eager && program->parser != NULL ? program->parser->tree.parents[body->opening] + 1 : BUSTER_CHECK_NONE;
                check_lower_transparent_use(directory, program, input->declared_types[body->declaration], BUSTER_CHECK_LOWER_SIGNATURE_DEFINITION, point);
            }
            for (uint32_t a = 0; a < program->alias_count; a += 1)
            {
                const CheckProgramAlias* alias = program->aliases + a;
                const TypeId type = input->declared_types[alias->token];
                if (alias->kind != CHECK_PROGRAM_WEAKREF && type_kind(types, type) == BUSTER_TYPE_KIND_FUNCTION)
                {
                    check_lower_transparent_use(directory, program, type, BUSTER_CHECK_NONE, alias->token);
                }
            }
            // The dump plans precede this directory and remain immutable while lanes lower. Every printer line has
            // its own complete variadic signature, sharing the same earliest eager point as the builtin expression.
            for (uint32_t d = 0; program->abi_emission_nodes != NULL && d < pools->dump_count; d += 1)
            {
                const CheckLowerDump* dump = pools->dumps + d;
                const uint32_t point = program->abi_emission_nodes[dump->node];
                const uint32_t first = graph->argument_offsets[dump->node];
                TypeId function = type_strip_aligned(types, check_stream_type(program->stream, graph->argument_nodes[first + 1]));
                function = type_kind(types, function) == BUSTER_TYPE_KIND_POINTER ? type_strip_aligned(types, type_element(types, function)) : function;
                for (uint32_t l = 0; point != BUSTER_CHECK_NONE && dump->refusal == NULL && l < dump->line_count; l += 1)
                {
                    const CheckLowerTransparentUse use = { .function = function, .node = dump->node, .point = point, .dump = dump, .line = l };
                    check_lower_transparent_append(directory, program, use);
                }
            }
        }
    }
    return valid;
}

static uint32_t check_lower_transparent_use_point(CheckLowerWriter* writer, CheckLowerTransparentUse use)
{
    const CheckLowerTransparent* directory = writer->transparent;
    uint32_t point = BUSTER_CHECK_NONE;
    if (directory != NULL && directory->count != 0)
    {
        const __m512i key = _mm512_set1_epi32((int)check_lower_transparent_key(writer->program, use));
        const uint32_t count = directory->count;
        for (uint32_t i = 0; i < count; i += 16)
        {
            const uint32_t left = count - i;
            const __mmask16 active = left >= 16 ? UINT16_MAX : (__mmask16)((1u << left) - 1);
            uint32_t matches = active & _mm512_cmpeq_epi32_mask(key, _mm512_maskz_loadu_epi32(active, directory->keys + i));
            for (; matches != 0; matches &= matches - 1)
            {
                const CheckLowerTransparentUse candidate = directory->uses[i + (uint32_t)__builtin_ctz(matches)];
                const TypeAnswer same = candidate.point < point ? check_lower_transparent_same(writer->program, use, candidate) : TYPE_ANSWER_NO;
                if (same == TYPE_ANSWER_FULL)
                {
                    check_lower_fail(writer, CHECK_PROGRAM_RESOURCE);
                }
                else if (same == TYPE_ANSWER_YES)
                {
                    point = candidate.point;
                }
            }
        }
    }
    return point;
}

static uint32_t check_lower_transparent_point(CheckLowerWriter* writer, TypeId function, uint32_t node)
{
    const CheckLowerTransparent* directory = writer->transparent;
    const CheckLowerTransparentUse use = {
        .function = type_strip_aligned(writer->program->types, function),
        .node = node,
        .chain = directory != NULL && directory->chain_calls != NULL && node < writer->program->input->graph.count && directory->chain_calls[node] != 0,
    };
    return check_lower_transparent_use_point(writer, use);
}

static bool check_lower_transparent_active(const CheckLowerWriter* writer, TypeId type, uint32_t point)
{
    const TypeTable* types = writer->program->types;
    const CheckGraph* graph = &writer->program->input->graph;
    const uint32_t tag = types->types.index[type_index(type_strip_aligned(types, type))];
    return graph->transparent_unions == NULL || tag >= graph->tag_completion_count || graph->transparent_unions[tag] <= point;
}

static TypeId check_lower_transparent_abi(const CheckLowerWriter* writer, TypeId type, bool ordinary)
{
    TypeId result = type;
    if (ordinary && writer->transparent != NULL && writer->transparent->ordinary != NULL)
    {
        const TypeId row = writer->transparent->ordinary[type_index(type_strip_aligned(writer->program->types, type))];
        result = row != 0 ? row : type;
    }
    return result;
}
