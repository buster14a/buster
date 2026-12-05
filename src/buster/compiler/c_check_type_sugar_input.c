// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// A declarator's type sugar (#1447, c_types_sugar.c), as clang's GetFullTypeForDeclarator builds its sugar nodes: a
// calling convention attribute's AttributedType where the attribute is written, and the ParenType and the pointers and
// arrays that carry it. c_check_input.c includes this file before its declarator's end, which calls
// check_input_declarator_sugar once a declaration's type is final.
//
// The canonical type takes every convention on the function nearest the name (check_input_declarator_abi); its sugar
// keeps where each was written:
//   - a C23 list before the specifiers is the whole type's: an ATTRIBUTED over it, modified the type without it;
//   - the specifiers' other ones and the trailing ones are distributed to that function's chunk (distributeFunctionTypeAttr): an
//     ATTRIBUTED over the function, its modified type the function with the convention (`void (*p)(void) PM` prints
//     `'__attribute__((preserve_most))  void ((*))(void)'`);
//   - one after a `*` is the pointer's: an ATTRIBUTED over the pointer, modified the pointer to the function without it;
//   - one at a group's start, before its `*`, is the group's: an ATTRIBUTED over its parentheses' type, modified the
//     function without it (`void (MS *p)(void)` prints `'MS void (*)(void)'`, the attribute dropped with its macro).
// Each attribute's ATTRIBUTED is under a MACRO of its list, which the renderer prints by the list's macro where one
// writes it all (check_driver_attribute_macro), and as its attribute otherwise.
//
// Only a declaration's own declarator (not a parameter's) of a list that writes a convention makes sugar; a declarator
// whose levels have an _Atomic pointer, an address space or an aligned typedef keeps none (its type prints as before).
// The nodes and the map of declarations to them (CheckInput.sugar_tokens) are made from the output arena when the unit
// first needs them. On a lane the unit goes
// to source order, whose reader alone makes sugar (its nodes then need no merge).

// The deepest declarator this keeps sugar for: more chunks keep none.
#define BUSTER_CHECK_SUGAR_PARTS 64

// A written calling convention's AttributedType, where it has one.
static uint32_t check_input_sugar_attribute(CheckInputReader* reader, const CheckInputAttribute* attribute)
{
    uint32_t result = TYPE_SUGAR_ATTRIBUTE_COUNT;
    if (attribute->kind == CHECK_ATTRIBUTE_CALLING_CONVENTION && !attribute->ignored && !attribute->specifier_ignored)
    {
        const String8 name = check_input_attribute_name(reader, attribute->name);
        const bool cdecl = name.length == 5 && memcmp(name.pointer, "cdecl", 5) == 0;
        switch ((CheckInputCallingConvention)attribute->value)
        {
            case CHECK_CALL_SYSV: result = cdecl ? TYPE_SUGAR_CDECL : TYPE_SUGAR_SYSV_ABI; break;
            case CHECK_CALL_MICROSOFT: result = TYPE_SUGAR_MS_ABI; break;
            case CHECK_CALL_VECTOR: result = TYPE_SUGAR_VECTORCALL; break;
            case CHECK_CALL_REG: result = TYPE_SUGAR_REGCALL; break;
            case CHECK_CALL_PRESERVE_MOST: result = TYPE_SUGAR_PRESERVE_MOST; break;
            case CHECK_CALL_PRESERVE_ALL: result = TYPE_SUGAR_PRESERVE_ALL; break;
            case CHECK_CALL_PRESERVE_NONE: result = TYPE_SUGAR_PRESERVE_NONE; break;
            case CHECK_CALL_INTEL_OCL: result = TYPE_SUGAR_INTEL_OCL; break;
            case CHECK_CALL_SWIFT: result = TYPE_SUGAR_SWIFT; break;
            case CHECK_CALL_SWIFT_ASYNC: result = TYPE_SUGAR_SWIFT_ASYNC; break;
            default: break;
        }
    }
    return result;
}

// Whether a list writes a convention that has sugar: almost none does, which one test of its merged convention says.
static bool check_input_sugar_list(const CheckInputAttributes* attributes)
{
    return attributes != NULL && attributes->calling_convention != CHECK_CALL_DEFAULT;
}

// The token a MACRO node resolves (TypeSugarTable.word) plus one: a GNU list's `__attribute__` keyword, or a keyword's
// own token (`__regcall`); 0 for a C23 list, whose macro clang 23 doesn't name.
static uint32_t check_input_sugar_list_token(const Parser* parser, const CheckInputAttribute* attribute)
{
    uint32_t result = attribute->keyword ? attribute->first + 1 : 0;
    for (uint32_t t = attribute->first + 1, steps = 0; !attribute->keyword && !attribute->standard && result == 0 && t > 0 && steps < 64; steps += 1)
    {
        t -= 1;
        result = parser->tokens.kinds[t] == PARSE_KIND_ATTRIBUTE ? t + 1 : 0;
    }
    return result;
}

// Record chunk placement while reading the declarator. The merged list preserves each chunk's attribute order.
static void check_input_sugar_mark_chunk(CheckInputAttributes* attributes, uint32_t first, uint32_t chunk)
{
    for (uint32_t a = first; a < attributes->count; a += 1)
    {
        CheckInputAttribute* attribute = attributes->records + a;
        if (attribute->kind == CHECK_ATTRIBUTE_CALLING_CONVENTION)
        {
            attribute->convention_chunk = chunk;
        }
    }
}

// An ATTRIBUTED node over `inner` (canonical `canonical`, its modified type `modified`), under its list's MACRO.
static uint32_t check_input_sugar_attributed(CheckInputReader* reader, uint32_t inner, uint32_t attribute, uint32_t list, TypeId canonical, TypeId modified)
{
    TypeSugarTable* sugar = &reader->output->sugar;
    const uint32_t attributed = type_sugar_make(sugar, reader->arena, BUSTER_TYPE_SUGAR_ATTRIBUTED, attribute, inner, canonical, modified);
    const uint32_t macro = attributed != 0 && list != 0 ? type_sugar_make(sugar, reader->arena, BUSTER_TYPE_SUGAR_MACRO, list, attributed, canonical, 0) : 0;
    return macro != 0 ? macro : attributed;
}

static __attribute__((noinline, cold)) uint32_t check_input_sugar_retype(CheckInputReader* reader, uint32_t sugar, TypeId type);

// Remove attributed and macro-qualified nodes while retaining a function's structural wrappers.
static uint32_t check_input_sugar_discard_conventions(CheckInputReader* reader, uint32_t current)
{
    TypeSugarTable* sugar = &reader->output->sugar;
    uint32_t wrappers[BUSTER_TYPE_SUGAR_LEVELS];
    uint32_t count = 0;
    for (uint32_t steps = 0; current != 0 && steps < BUSTER_TYPE_SUGAR_LEVELS; steps += 1)
    {
        const uint8_t kind = sugar->kind[current];
        if (kind == BUSTER_TYPE_SUGAR_POINTER || kind == BUSTER_TYPE_SUGAR_ARRAY || kind == BUSTER_TYPE_SUGAR_PAREN)
        {
            wrappers[count++] = current;
        }
        current = sugar->inner[current];
    }
    uint32_t result = 0;
    for (uint32_t w = count; current == 0 && w != 0; w -= 1)
    {
        const uint32_t wrapper = wrappers[w - 1];
        const uint8_t kind = sugar->kind[wrapper];
        if (result != 0 || kind == BUSTER_TYPE_SUGAR_PAREN)
        {
            result = type_sugar_make(sugar, reader->arena, kind, 0, result, sugar->canonical[wrapper], 0);
        }
    }
    return result;
}

typedef struct CheckSugarState
{
    uint32_t current;
    bool rebuilt;
    bool attributed;
} CheckSugarState;

// Apply one chunk or the attributes moved from the specifiers or declarator. Clang appends the transferred attributes
// to the function chunk's own list. Rebuilding the function for its register-preservation bit strips earlier conventions'
// AttributedType and MacroQualifiedType nodes, and setting the same bit again leaves the spelling alone.
static void check_input_sugar_apply(CheckInputReader* reader, CheckSugarState* state, const CheckInputAttributes* list, uint32_t chunk,
                                    uint32_t first, bool standard, TypeId canonical, TypeId modified)
{
    for (uint32_t a = 0; list != NULL && a < list->count; a += 1)
    {
        const CheckInputAttribute* attribute = list->records + a;
        if (attribute->kind != CHECK_ATTRIBUTE_CALLING_CONVENTION || attribute->ignored || attribute->specifier_ignored ||
            attribute->convention_chunk != chunk || attribute->first < first || (chunk == 0 && attribute->standard != standard))
        {
            continue;
        }
        if (attribute->value == CHECK_CALL_NO_CALLER_SAVED)
        {
            if (!state->rebuilt)
            {
                state->current = check_input_sugar_discard_conventions(reader, state->current);
                state->rebuilt = true;
                state->attributed = false;
            }
        }
        else
        {
            const uint32_t sugar = check_input_sugar_attribute(reader, attribute);
            if (sugar < TYPE_SUGAR_ATTRIBUTE_COUNT)
            {
                // A pointer, group or leading C23 attribute wraps the type as it stood before that convention.
                // Its modified type still carries a register-preservation bit applied on an earlier chunk.
                TypeId written = modified;
                if (state->rebuilt && modified != canonical && !state->attributed)
                {
                    CheckInputAttributes keeps = { .calling_convention = CHECK_CALL_NO_CALLER_SAVED };
                    written = check_input_attribute_abi_with_override(reader, &keeps, modified, false);
                    if (state->current != 0 && written != 0)
                    {
                        state->current = check_input_sugar_retype(reader, state->current, written);
                    }
                }
                state->attributed = true;
                state->current = check_input_sugar_attributed(reader, state->current, sugar, check_input_sugar_list_token(reader->parser, attribute), canonical, written);
            }
        }
    }
}

// The groups in the declarator, in source order. Skip suffixes' parameter lists and bounds, and attributes' arguments,
// using their closing tokens. The declarator has a single chain of groups around its name.
static uint32_t check_input_sugar_groups(const Parser* parser, uint32_t first, uint32_t end, uint32_t* groups, uint32_t capacity)
{
    uint32_t count = 0;
    for (uint32_t t = first; t < end && count <= capacity; t += 1)
    {
        const uint8_t token = parser->tokens.kinds[t];
        if (token == PARSE_KIND_L_PAREN || token == PARSE_KIND_L_SQUARE)
        {
            const uint32_t close = parser->tree.parents[t];
            if (parser->tree.roles[t] == PARSE_ROLE_OPEN_GROUP)
            {
                if (count < capacity)
                {
                    groups[count] = t;
                }
                count += 1;
            }
            else if (close > t && close < end)
            {
                t = close;
            }
        }
    }
    return count;
}

// Sets the sugar of the declaration at `token` (CheckInput.sugar_tokens), the map grown from the output arena past half
// full; a map that can't grow keeps the token without sugar (its type prints as before).
static void check_input_set_sugar(CheckInputReader* reader, uint32_t token, uint32_t node)
{
    CheckInput* output = reader->output;
    if (output->sugar_mask == 0 || 2 * (output->sugar_entries + 1) > output->sugar_mask + 1)
    {
        const uint32_t slots = output->sugar_mask == 0 ? 64 : 2 * (output->sugar_mask + 1);
        uint32_t* tokens = slots < (1u << 30) ? BUSTER_ARENA_PUSH_ARRAY(reader->arena, uint32_t, slots) : NULL;
        uint32_t* nodes = tokens != NULL ? BUSTER_ARENA_PUSH_ARRAY(reader->arena, uint32_t, slots) : NULL;
        if (nodes != NULL)
        {
            memset(tokens, 0, slots * sizeof(uint32_t));
            for (uint32_t old = 0; output->sugar_mask != 0 && old <= output->sugar_mask; old += 1)
            {
                const uint32_t key = output->sugar_tokens[old];
                uint32_t slot = key != 0 ? ((key - 1) * 0x9e3779b1u) & (slots - 1) : 0;
                while (key != 0 && tokens[slot] != 0)
                {
                    slot = (slot + 1) & (slots - 1);
                }
                if (key != 0)
                {
                    tokens[slot] = key;
                    nodes[slot] = output->sugar_nodes[old];
                }
            }
            output->sugar_tokens = tokens;
            output->sugar_nodes = nodes;
            output->sugar_mask = slots - 1;
        }
        output->resource |= nodes == NULL;
    }
    // A full map that couldn't grow takes no new token.
    uint32_t slot = output->sugar_mask != 0 ? (token * 0x9e3779b1u) & output->sugar_mask : 0;
    bool probing = output->sugar_mask != 0;
    while (probing && output->sugar_tokens[slot] != 0 && output->sugar_tokens[slot] != token + 1)
    {
        slot = (slot + 1) & output->sugar_mask;
    }
    const bool room = output->sugar_mask != 0 && 2 * (output->sugar_entries + 1) <= output->sugar_mask + 1;
    if (probing && (output->sugar_tokens[slot] == token + 1 || room))
    {
        output->sugar_entries += output->sugar_tokens[slot] == 0 ? 1 : 0;
        output->sugar_tokens[slot] = token + 1;
        output->sugar_nodes[slot] = node;
    }
}

static __attribute__((noinline, cold)) uint32_t check_input_declarator_sugar(CheckInputReader* reader, const CheckDeclaratorFrame* frame, const CheckInputAttributes* common,
                                             const CheckDeclaratorPart* parts, uint32_t order, uint32_t end, TypeId type, bool attributes)
{
    const Parser* parser = reader->parser;
    const TypeTable* types = reader->types;
    CheckInput* output = reader->output;
    // Without `attributes`, a declarator's groups over arrays alone (#1842's 1b), and none of its conventions.
    const CheckInputAttributes* own = attributes ? frame->attributes : NULL;
    common = attributes ? common : NULL;
    const uint32_t common_call = common != NULL ? common->calling_convention : CHECK_CALL_DEFAULT;
    const uint32_t own_call = own != NULL ? own->calling_convention : CHECK_CALL_DEFAULT;
    const bool written_convention = check_input_convention_base(common_call) != CHECK_CALL_DEFAULT ||
                                    check_input_convention_base(own_call) != CHECK_CALL_DEFAULT;
    uint32_t result = 0;
    check_input_lane_refuse(reader, reader->lane, "a declarator's type sugar is the source order's");
    // The parts in the order they apply, from the base out, and the type each makes in the final type.
    uint32_t chain[BUSTER_CHECK_SUGAR_PARTS];
    TypeId levels[BUSTER_CHECK_SUGAR_PARTS];
    uint32_t count = 0;
    bool valid = !reader->lane && frame->name != BUSTER_CHECK_NONE && type != 0 && (written_convention || reader->padding_sugar);
    for (uint32_t p = order; valid && p != BUSTER_CHECK_NONE; p = parts[p].next)
    {
        valid = count < BUSTER_CHECK_SUGAR_PARTS && !parts[p].atomic;
        if (valid && parts[p].kind != BUSTER_TYPE_KIND_NONE)
        {
            chain[count] = p;
            count += 1;
        }
    }
    TypeId level = type;
    uint32_t function = BUSTER_CHECK_NONE;
    for (uint32_t i = count; valid && i > 0; i -= 1)
    {
        const uint8_t kind = type_kind(types, level);
        valid = kind < BUSTER_TYPE_KIND_WRAPPERS;
        levels[i - 1] = level;
        const uint8_t part = parts[chain[i - 1]].kind;
        function = function == BUSTER_CHECK_NONE && part == BUSTER_TYPE_KIND_FUNCTION ? i - 1 : function;
        level = !valid ? 0 : part == BUSTER_TYPE_KIND_FUNCTION ? type_return(types, level) : type_element(types, level);
    }
    const TypeId base = level;
    // The table, once a unit first needs it.
    if (valid && output->sugar.slots == NULL)
    {
        valid = type_sugar_initialize(&output->sugar, reader->arena, 64);
        output->resource |= !valid;
    }
    const bool may_rebuild = written_convention && (check_input_convention_keeps(common_call) || check_input_convention_keeps(own_call));
    CheckSugarState state = { 0 };
    uint32_t groups[BUSTER_CHECK_SUGAR_PARTS];
    const uint32_t group_count = valid ? check_input_sugar_groups(parser, frame->start, end, groups, BUSTER_CHECK_SUGAR_PARTS) : 0;
    valid &= group_count <= BUSTER_CHECK_SUGAR_PARTS;
    uint32_t depth = 0;
    for (uint32_t i = 0; valid && i < count; i += 1)
    {
        const CheckDeclaratorPart* part = &parts[chain[i]];
        const TypeId below = i > 0 ? levels[i - 1] : base;
        const TypeId written = i > 0 ? parts[chain[i - 1]].type : frame->base;
        // Enter the groups this part is inside that the last wasn't, each with its leading attributes.
        while (depth != 0 && !(groups[depth - 1] < part->token && part->token < parser->tree.parents[groups[depth - 1]]))
        {
            depth -= 1;
        }
        // A group around an array is sugar of its own in a unit that clears padding (#1842's 1b).
        const bool array_group = reader->padding_sugar && type_kind_is_array(type_kind(types, type_strip_aligned(types, below)));
        while (depth < group_count && groups[depth] < part->token && part->token < parser->tree.parents[groups[depth]])
        {
            state.current = state.current != 0 || array_group || may_rebuild ?
                            type_sugar_make(&output->sugar, reader->arena, BUSTER_TYPE_SUGAR_PAREN, 0, state.current, below, 0) : 0;
            check_input_sugar_apply(reader, &state, own, groups[depth++] + 1, 0, false, below, written);
        }
        if (part->kind == BUSTER_TYPE_KIND_POINTER)
        {
            state.current = state.current != 0 ? type_sugar_make(&output->sugar, reader->arena, BUSTER_TYPE_SUGAR_POINTER, 0, state.current, levels[i], 0) : 0;
            check_input_sugar_apply(reader, &state, own, part->token + 1, 0, false, levels[i], part->type);
        }
        else if (part->kind == BUSTER_TYPE_KIND_FUNCTION)
        {
            // A function level keeps none of its return type's sugar yet.
            state = (CheckSugarState){ 0 };
            if (i == function)
            {
                check_input_sugar_apply(reader, &state, own, part->token + 1, 0, true, levels[i], levels[i]);
                check_input_sugar_apply(reader, &state, common, 0, 0, false, levels[i], levels[i]);
                if (own != common)
                {
                    check_input_sugar_apply(reader, &state, own, 0, frame->name + 1, false, levels[i], levels[i]);
                    check_input_sugar_apply(reader, &state, own, 0, frame->name + 1, true, levels[i], levels[i]);
                }
            }
        }
        else
        {
            state.current = state.current != 0 ? type_sugar_make(&output->sugar, reader->arena, BUSTER_TYPE_SUGAR_ARRAY, 0, state.current, levels[i], 0) : 0;
        }
    }
    // A C23 list before the declaration's specifiers appertains to its whole type.
    if (valid && count != 0)
    {
        check_input_sugar_apply(reader, &state, common, 0, 0, true, type, parts[chain[count - 1]].type);
    }
    // Record a completed rebuild even when no convention's written spelling survives it.
    if (valid && state.rebuilt && state.current == 0)
    {
        state.current = type_sugar_make(&output->sugar, reader->arena, BUSTER_TYPE_SUGAR_CANONICAL, 0, 0, type, 0);
    }
    result = valid && state.current != 0 && output->sugar.canonical[state.current] == type ? state.current : 0;
    if (frame->name != BUSTER_CHECK_NONE && (result != 0 || output->sugar_entries != 0))
    {
        check_input_set_sugar(reader, frame->name, result);
    }
    return result;
}

// A declaration's sugar remade over its final type (#1447): its specifiers' convention applies to the function nearest
// the name once the declarator has ended (check_input_declaration's check_input_declarator_abi), after its sugar was made
// over the declarator's type. The chain is remade from the top: each structural and parenthesized level takes the final
// type's, and a distributed ATTRIBUTED (whose modified type was its own) the function's; below an attribute written on a
// pointer or a group the levels stay as they were. 0 where the levels don't follow the type (its type then prints as
// before).
static __attribute__((noinline, cold)) uint32_t check_input_sugar_retype(CheckInputReader* reader, uint32_t sugar, TypeId type)
{
    TypeSugarTable* table = &reader->output->sugar;
    const TypeTable* types = reader->types;
    uint32_t nodes[BUSTER_TYPE_SUGAR_LEVELS];
    TypeId levels[BUSTER_TYPE_SUGAR_LEVELS];
    uint32_t count = 0;
    TypeId level = type;
    bool valid = sugar != 0 && sugar < table->count;
    for (uint32_t node = sugar; valid && node != 0 && count < BUSTER_TYPE_SUGAR_LEVELS;)
    {
        const uint8_t kind = table->kind[node];
        valid = type_kind(types, level) < BUSTER_TYPE_KIND_WRAPPERS;
        nodes[count] = node;
        levels[count] = level;
        count += 1;
        const bool distributed = kind == BUSTER_TYPE_SUGAR_ATTRIBUTED && table->modified[node] == table->canonical[node];
        level = kind == BUSTER_TYPE_SUGAR_POINTER || kind == BUSTER_TYPE_SUGAR_ARRAY ? type_element(types, level) : level;
        // Below a pointer's or a group's attribute the levels are its modified type's, which the specifiers' convention
        // doesn't change: the chain stops there, kept as it is.
        node = kind == BUSTER_TYPE_SUGAR_ATTRIBUTED && !distributed ? 0 : table->inner[node];
    }
    uint32_t result = 0;
    for (uint32_t i = count; valid && i > 0; i -= 1)
    {
        const uint32_t node = nodes[i - 1];
        const uint8_t kind = table->kind[node];
        const bool distributed = kind == BUSTER_TYPE_SUGAR_ATTRIBUTED && table->modified[node] == table->canonical[node];
        const bool kept = kind == BUSTER_TYPE_SUGAR_ATTRIBUTED && !distributed;
        const uint32_t inner = i == count ? table->inner[node] : result;
        const TypeId modified = distributed ? levels[i - 1] : table->modified[node];
        result = type_sugar_make(table, reader->arena, kind, table->word[node], kept && i == count ? table->inner[node] : inner, levels[i - 1], modified);
        valid = result != 0;
    }
    return valid ? result : 0;
}
