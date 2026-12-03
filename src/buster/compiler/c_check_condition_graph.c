// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// diagnose_if's and enable_if's conditions at calls, after checking (#1447, c_check_condition.c): a call whose callee names a
// function with a list evaluates the conditions that need its arguments, each argument's checked value bound to its
// parameter where it is a constant (an integer, a floating value or an absolute address), converted to the parameter's
// type (c_check_condition_eval.c). Included by c_check_warning_graph.c, whose pass over the checked calls calls check_input_condition_call: a unit
// without conditions pays a count test there.

typedef struct CheckConditionCallBounds CheckConditionCallBounds;
struct CheckConditionCallBounds
{
    const CheckInput* input;
    const CheckStream* stream;
    const TypeTable* types;
    uint32_t first_argument;
};

static uint64_t check_condition_call_object_size(const void* context, uint32_t parameter, uint32_t mode)
{
    const CheckConditionCallBounds* call = context;
    const CheckInput* input = call->input;
    const TypeTable* types = call->types;
    const uint32_t argument = input->graph.argument_nodes[call->first_argument + parameter];
    uint32_t object = 0;
    int64_t offset = 0;
    uint64_t own = UINT64_MAX;
    const bool subobject = (mode & 1u) != 0;
    const bool address = argument < call->stream->count && (check_stream_flags(call->stream, argument) & BUSTER_CHECK_SIDE_EFFECT) == 0 &&
                         check_graph_object_address(types, &input->graph, call->stream, argument, 8, subobject, &object, &offset, &own) &&
                         object - 1 < input->token_count && offset >= 0;
    const uint32_t string = address && check_sparse_present(input->string_ids) ? check_sparse_get(input->string_ids, object - 1) : BUSTER_CHECK_NONE;
    const TypeId type = address && string >= input->string_count ? input->declared_types[object - 1] : 0;
    const bool named = type != 0 && check_action_kind(types, type) != BUSTER_TYPE_KIND_FUNCTION && type_is_complete(types, type) &&
                       (type_inherited_flags(types, type) & BUSTER_TYPE_FLAG_VARIABLY_MODIFIED) == 0;
    uint64_t result = mode < 2 ? UINT64_MAX : 0;
    // At source evaluation a string literal has a bound only in subobject modes, as in check_input_builtin_evidence.
    if (named || (subobject && string < input->string_count))
    {
        const uint64_t size = named ? type_size(types, type) : input->strings[string].byte_count;
        const uint64_t remaining = (uint64_t)offset < size ? size - (uint64_t)offset : 0;
        result = subobject && own < remaining ? own : remaining;
    }
    return result;
}

// The overload call `node`'s selected candidate (CheckStream.overloads, in node order), or NULL where it isn't one or
// none was selected.
static const CheckOverloadResult* check_condition_selected(const CheckStream* stream, uint32_t node)
{
    uint32_t low = 0;
    uint32_t high = stream->overload_count;
    const CheckOverloadResult* result = NULL;
    while (result == NULL && low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        const uint32_t at = stream->overloads[middle].node;
        result = at == node ? &stream->overloads[middle].selected : NULL;
        high = node < at ? middle : high;
        low = node > at ? middle + 1 : low;
    }
    return result != NULL && result->status == CHECK_OVERLOAD_OK ? result : NULL;
}

// Dispatch the checked call's conditions using its selected declaration and checked operands.
static void check_input_condition_call(CheckInputReader* reader, const CheckStream* stream, uint32_t node)
{
    const CheckInput* input = reader->output;
    const CheckGraph* graph = &input->graph;
    const Parser* parser = reader->parser;
    const uint32_t count = parser->tokens.count;
    const uint32_t callee = graph->operand0[node];
    const uint32_t name = callee < graph->count && graph->ops[callee] == CHECK_OP_VALUE ? graph->tokens[callee] : count;
    const CheckOverloadResult* selected = stream->overload_count != 0 ? check_condition_selected(stream, node) : NULL;
    const uint32_t declaration = selected != NULL ? selected->declaration :
                                 name < count && parser->tokens.kinds[name] == PARSE_KIND_IDENTIFIER ? input->declarations[name] : count;
    const uint32_t open = graph->tokens[node];
    const uint32_t close = open < count && parser->tokens.kinds[open] == PARSE_KIND_L_PAREN ? parser->tree.parents[open] : open;
    const CheckConditionCallBounds object_sizes = {
        .input = input, .stream = stream, .types = reader->types, .first_argument = graph->argument_offsets[node],
    };
    const CheckConditionBounds bounds = { .object_size = check_condition_call_object_size, .context = &object_sizes };
    const CheckConditionCall call = {
        .stream = stream,
        .bounds = &bounds,
        .declaration = declaration,
        .name = name,
        .location = name,
        .close = close,
        .node = node,
        .extensions = graph->extensions,
        .count = graph->argument_counts[node],
        .selected = selected != NULL,
    };
    check_condition_call(reader, &call);
}
