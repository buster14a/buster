// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Checked #133 definitions/references -> immutable #129 reachability planner -> emission views. Include after
// CheckProgram and before its machine consumers. All ordinary-mode bodies have already been checked; optional
// #155 mode has checked the independently demanded subset in original source order. Both modes use this exact
// emission policy. A call/address edge is the checked expression walk's evaluated reference, not identifier text.
// Static initializer edges are the final live writes retained by CheckDataPrepared, including strings and cycles.
//
// Definition IDs interleave code and data in original definition order. Canonical objects join redeclarations;
// prototype declarations are not graph definitions. C99 inline-only bodies have an external symbol but no local
// emission/dependencies. GNU inline uses the language mode and retained declaration spellings and attribute. There is no
// inliner here; any future inliner must attribute its retained dependencies to the emitted caller before this pass.
// A body also selects its own block-scope statics, referenced or not, as clang emits every static local of a function
// it emits, even at -O0 (#129's comparison with clang's objects, c_lowering_symbols.c).
//
// check_program_select_mode with C_LOWERING_ALL selects every definition that may be emitted, referenced or not (an
// inline-only one is never emitted): the driver's --lower-all, #129's test option for what the selection saves.
//
// The result borrows the full typed graph/control stream and immutable initializer plans. It owns compact body,
// reference, data and builtin views plus a deterministic object-ID-ordered symbol map. Source inputs outlive it;
// output and scratch are distinct, no padding is required, and failure restores both marks with no partial view.

#ifndef BUSTER_CHECK_PROGRAM_SELECT_INCLUDED
#define BUSTER_CHECK_PROGRAM_SELECT_INCLUDED 1

#include "buster/compiler/c_lowering.c"

typedef struct CheckProgramSelection CheckProgramSelection;
struct CheckProgramSelection
{
    CheckProgram program;
    CheckDataPrepared data;
    CLoweringStatistics statistics;
    uint32_t defined_functions;
    uint32_t selected_functions;
    uint32_t defined_objects;
    uint32_t selected_objects;
    uint32_t token;
    CheckProgramStatus status;
};

// What two selections of one unit share (#2536's step 2.2c.4, part 3): the parts of check_program_select_mode that read no
// references, which the first selection that takes them makes and the next one reads. That is the provisional selection
// before the loop and the exact one after it, of the same static data:
// - the static objects' root flags and inline rules (`roots` and `inline_rules`, declared_count + 1 of each), but a
//   block-scope static's roots, which count only where code that clang emits declares it (check_program_token_emitted,
//   which reads the loop's left-out ranges): those declarations' tokens, groups and roots (`static_count` of them), each
//   selection's to add;
// - each body's eager answer (check_program_body_eager), 0 where none is made yet, else 1 more than the answer;
// - the objects whose linkage names bound a section, which read no reference either.
// The caller makes the columns (check_program_select_shared_make), in an arena that outlives both selections.
typedef struct CheckProgramSelectShared CheckProgramSelectShared;
struct CheckProgramSelectShared
{
    uint32_t* roots;
    uint8_t* inline_rules;
    uint32_t* static_tokens;
    uint32_t* static_groups;
    uint32_t* static_roots;
    uint8_t* eager;
    uint32_t declared_count;
    uint32_t declaration_count;
    uint32_t body_count;
    uint32_t static_count;
    bool ready;
    // The objects whose linkage names bound a section (check_program_select_bounds), of a program of `bound_objects`
    // objects, where `bounds_ready`.
    uint32_t* bounded;
    String8* bounded_names;
    uint32_t bounded_count;
    uint32_t bound_objects;
    bool bounds_ready;
};

// A CheckProgramSelectShared's columns for `data` and `body_count` bodies, in `arena`, none made yet. Whether there was
// room.
static bool check_program_select_shared_make(CheckProgramSelectShared* shared, const CheckDataPrepared* data, uint32_t body_count, Arena* arena)
{
    *shared = (CheckProgramSelectShared){
        .roots = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)data->declared_count + 1),
        .inline_rules = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, (uint64_t)data->declared_count + 1),
        .static_tokens = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)data->declaration_count + 1),
        .static_groups = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)data->declaration_count + 1),
        .static_roots = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)data->declaration_count + 1),
        .eager = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, (uint64_t)body_count + 1),
        .declared_count = data->declared_count,
        .declaration_count = data->declaration_count,
        .body_count = body_count,
    };
    const bool made = shared->roots != NULL && shared->inline_rules != NULL && shared->static_tokens != NULL && shared->static_groups != NULL &&
                      shared->static_roots != NULL && shared->eager != NULL;
    if (made)
    {
        memset(shared->eager, 0, (uint64_t)body_count + 1);
    }
    return made;
}

// The objects whose linkage names are a section's bound (#1122), in object order: each one's object and the section its
// bound names (link_bound_suffix_bytes of its linkage name: the first asm label of its declarations in token order, as
// check_program_emit names its symbol, or else its identifier), into *bounded and *names in `output`; their count, or
// UINT32_MAX where there's no room. Only a name of __start_ or __stop_ and an identifier makes one, so the list is short
// (#2536's step 2.2c.4, part 3: an object-sized column of every object's bound, written and read whole, cost main.c's
// selection about two fifths of its time). The asm labels come from the tokens with attributes
// (check_input_attributed_next, 16 at a time), and the declared objects from object_declarations, 16 at a time.
static uint32_t check_program_select_bounds(const CheckProgram* full, uint32_t objects, bool scalar, uint32_t** bounded, String8** names, Arena* output,
                                            Arena* scratch)
{
    const CheckInput* input = full->input;
    const Parser* parser = full->parser;
    const Preprocessor* pp = parser->preprocessor;
    const uint32_t tokens = input->token_count;
    const CheckSparseWide attributes = input->attributes;
    const uint64_t mark = scratch->length;
    // The asm labels, in token and attribute order: each one's object and text, counted, then listed.
    uint64_t* keys = NULL;
    String8* texts = NULL;
    uint32_t label_count = 0;
    bool valid = true;
    for (uint32_t pass = 0; valid && pass < 2; pass += 1)
    {
        label_count = 0;
        for (uint32_t first = check_input_attributed_next(attributes, 0, tokens); first < tokens; first = check_input_attributed_next(attributes, first + 16, tokens))
        {
            for (uint32_t selected = check_input_attributed_group(attributes, first, tokens); selected != 0; selected &= selected - 1)
            {
                const uint32_t token = first + (uint32_t)__builtin_ctz(selected);
                const uint32_t object = input->objects[token];
                const CheckInputAttributes* records = object != 0 && object < objects && input->declarations[token] == token &&
                                                      !check_input_bit(input->declaration_bits, token, BUSTER_CHECK_BITS_REGISTER) ? check_input_attributes_at(input, token) : 0;
                for (uint32_t i = 0; records != 0 && i < records->count; i += 1)
                {
                    const CheckInputAttribute* attribute = records->records + i;
                    const bool label = attribute->kind == CHECK_ATTRIBUTE_ASM_LABEL && !attribute->ignored && attribute->text.length != 0;
                    if (label && keys != NULL)
                    {
                        // Its place in token order in the low half, which the sort keeps for each object's first.
                        keys[label_count] = ((uint64_t)object << 32) | label_count;
                        texts[label_count] = attribute->text;
                    }
                    label_count += label ? 1 : 0;
                }
            }
        }
        if (pass == 0)
        {
            keys = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, 2 * (uint64_t)label_count + 1);
            texts = BUSTER_ARENA_PUSH_ARRAY(scratch, String8, (uint64_t)label_count + 1);
            valid = keys != NULL && texts != NULL;
        }
    }
    const uint64_t* sorted = valid && label_count > 1 ? c_bindings_sort(keys, keys + label_count, label_count, UINT32_MAX) : keys;
    // The declared objects, in order, each against the labels' cursor; a bound one listed.
    uint32_t* objects_listed = valid ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)objects + label_count) : NULL;
    String8* bounds_listed = objects_listed != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, String8, (uint64_t)objects + label_count) : NULL;
    valid = valid && bounds_listed != NULL;
    uint32_t count = 0;
    uint32_t cursor = 0;
    const uint32_t* declarations = full->object_declarations;
    for (uint32_t block = 1; valid && block < objects; block += 16)
    {
        const __mmask16 inside = (__mmask16)(objects - block >= 16 ? 0xffff : (1u << (objects - block)) - 1);
        const __m512i declared = _mm512_maskz_loadu_epi32(inside, declarations + block);
        const uint32_t present = (uint32_t)_mm512_mask_cmpneq_epu32_mask(inside, declared, _mm512_set1_epi32((int)BUSTER_CHECK_NONE));
        for (uint32_t lanes = present; lanes != 0; lanes &= lanes - 1)
        {
            const uint32_t object = block + (uint32_t)__builtin_ctz(lanes);
            while (cursor < label_count && (uint32_t)(sorted[cursor] >> 32) < object)
            {
                cursor += 1;
            }
            const bool labelled = cursor < label_count && (uint32_t)(sorted[cursor] >> 32) == object;
            const String8 label = labelled ? texts[(uint32_t)sorted[cursor]] : (String8){ 0 };
            const IdentId name = parser->tokens.names[declarations[object]];
            const String8 bound = labelled ? link_bound_suffix_bytes((const uint8_t*)label.pointer, (uint32_t)label.length, 0) :
                                  name != 0 ? link_bound_suffix_bytes(intern_bytes(pp->table, name), intern_length(pp->table, name), 0) : (String8){ 0 };
            objects_listed[count] = object;
            bounds_listed[count] = bound;
            count += bound.length != 0 ? 1 : 0;
        }
    }
    // A labelled object of no declaration the scan saw, whose label is its linkage name all the same.
    for (uint32_t i = 0; valid && i < label_count; i += 1)
    {
        const uint32_t object = (uint32_t)(sorted[i] >> 32);
        const bool first = i == 0 || (uint32_t)(sorted[i - 1] >> 32) != object;
        const String8 label = texts[(uint32_t)sorted[i]];
        const String8 bound = first && declarations[object] == BUSTER_CHECK_NONE ? link_bound_suffix_bytes((const uint8_t*)label.pointer, (uint32_t)label.length, 0) :
                                                                                   (String8){ 0 };
        objects_listed[count] = object;
        bounds_listed[count] = bound;
        count += bound.length != 0 ? 1 : 0;
    }
    *bounded = valid ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, (uint64_t)count + 1) : NULL;
    *names = *bounded != NULL ? BUSTER_ARENA_PUSH_ARRAY(output, String8, (uint64_t)count + 1) : NULL;
    valid = valid && *names != NULL;
    if (valid)
    {
        memcpy(*bounded, objects_listed, (uint64_t)count * sizeof(uint32_t));
        memcpy(*names, bounds_listed, (uint64_t)count * sizeof(String8));
    }
    arena_pop_to(scratch, mark);
    return valid ? count : UINT32_MAX;
}

// The roots a declaration's `attributes` make its definition: used (but not retain, which keeps the section of a
// definition that is emitted without making it one: clang 23 emits no unreferenced static with retain alone, #147),
// x86's interrupt (whose handler adds an implicit used, #147), constructor, destructor and cpu_specific (#1447).
static uint32_t check_program_attribute_roots(const CheckInputAttributes* attributes, bool function, bool* gnu_inline)
{
    uint32_t flags = 0;
    for (uint32_t i = 0; attributes != 0 && i < attributes->count; i += 1)
    {
        const CheckInputAttribute* attribute = attributes->records + i;
        if (!attribute->ignored)
        {
            flags |= attribute->kind == CHECK_ATTRIBUTE_USED || (attribute->kind == CHECK_ATTRIBUTE_INTERRUPT && !attribute->subject_ignored) ? BUSTER_C_LOWERING_USED : 0;
            flags |= function && attribute->kind == CHECK_ATTRIBUTE_CONSTRUCTOR ? BUSTER_C_LOWERING_CONSTRUCTOR : 0;
            // A cpu_specific version's body is emitted as clang's resolver may reach it, though no reference names its
            // object (#1447: references reach the group's f.ifunc).
            flags |= function && attribute->kind == CHECK_ATTRIBUTE_CPU_SPECIFIC ? BUSTER_C_LOWERING_USED : 0;
            flags |= function && attribute->kind == CHECK_ATTRIBUTE_DESTRUCTOR ? BUSTER_C_LOWERING_DESTRUCTOR : 0;
            *gnu_inline |= attribute->kind == CHECK_ATTRIBUTE_GNU_INLINE;
        }
    }
    return flags;
}

// Whether a declaration's `attributes` make clang emit its function where the unit defines it rather than when its
// emission first refers to it (ASTContext::DeclMustBeEmitted): used (x86's interrupt's implicit one too, #147),
// constructor or destructor, but not retain, which keeps a function that is emitted without making it one
// (CheckProgram.body_eager).
static bool check_program_attribute_eager(const CheckInputAttributes* attributes)
{
    bool eager = false;
    for (uint32_t i = 0; attributes != 0 && i < attributes->count; i += 1)
    {
        const CheckInputAttribute* attribute = attributes->records + i;
        eager |= !attribute->ignored && (attribute->kind == CHECK_ATTRIBUTE_USED || attribute->kind == CHECK_ATTRIBUTE_CONSTRUCTOR ||
                                         attribute->kind == CHECK_ATTRIBUTE_DESTRUCTOR ||
                                         (attribute->kind == CHECK_ATTRIBUTE_INTERRUPT && !attribute->subject_ignored));
    }
    return eager;
}

// Whether a declaration's `attributes` hold a gnu_inline attribute, which turns GNU's rules of inline functions on.
static bool check_program_attribute_gnu_inline(const CheckInputAttributes* attributes)
{
    bool gnu_inline = false;
    for (uint32_t i = 0; attributes != 0 && i < attributes->count; i += 1)
    {
        gnu_inline |= !attributes->records[i].ignored && attributes->records[i].kind == CHECK_ATTRIBUTE_GNU_INLINE;
    }
    return gnu_inline;
}

// #1361's unchecked wrappers need a private ordinary-ABI body when used, even at -O0. They cannot defer
// an extern-inline call to libc, whose ordinary declaration is a different overload.
static bool check_program_object_size_inline(const CheckInput* input, uint32_t declaration)
{
    // (The inline flag first: most declarations aren't inline functions', and their attributes would be two loads more.)
    const bool inline_function = input->function_flags != NULL && (input->function_flags[declaration] & CHECK_INPUT_FUNCTION_INLINE) != 0;
    const CheckInputAttributes* attributes = inline_function ? check_input_attributes_at(input, declaration) : NULL;
    return attributes != NULL && attributes->object_sizes != NULL;
}

// The visibility of `object`'s symbol, as a symbol's flags have it (BUSTER_LINK_SYMBOL_VISIBILITY's bits): the one its
// attributes or visibility pragmas give it (CheckInput.object_visibility: 0 for none given, else BUSTER_LINK_SYMBOL_DEFAULT's
// 0 to PROTECTED's 3, plus 1), else -fvisibility='s where `defined` says the unit defines it (#3576,
// CheckProgram.visibility), as clang gives its definitions of external linkage, and the default for a declaration.
// A definition hidden by its __private_extern__ storage (#1447, CheckInput.private_visibility) takes precedence
// over attributes, pragmas and the command-line default.
static uint8_t check_program_visibility(const CheckProgram* program, uint32_t object, bool defined)
{
    const CheckInput* input = program->input;
    uint8_t given = 0;
    if (!defined && program->private_reference_visibility != NULL && program->private_reference_visibility[object] != 0)
    {
        given = program->private_reference_visibility[object] & BUSTER_CHECK_PRIVATE_REFERENCE_GIVEN;
    }
    else if (input->object_visibility != NULL || input->private_visibility != NULL)
    {
        // A multiversioned function's reference or clone body is a synthetic object. Its declaration still names
        // the reader's original object, where the attributes and visibility pragmas were recorded (#3578).
        const uint32_t declaration = program->object_declarations[object];
        const uint32_t origin = declaration < input->token_count ? input->objects[declaration] : object;
        given = input->object_visibility != NULL ? input->object_visibility[origin] : 0;
        const uint8_t state = defined && input->private_visibility != NULL ? input->private_visibility[origin] : 0;
        if ((state & BUSTER_CHECK_PRIVATE_HIDDEN) != 0)
        {
            given = (uint8_t)((BUSTER_LINK_SYMBOL_HIDDEN >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT) + 1);
        }
    }
    return given != 0 ? (uint8_t)((given - 1) << BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT) : defined ? program->visibility : BUSTER_LINK_SYMBOL_DEFAULT;
}

// Whether another module may preempt `object`'s symbol (#2101): a declaration of external linkage and default
// visibility (check_program_visibility, with `defined` whether the unit defines it), which a shared library's symbol is
// unless the unit's attributes, pragmas or -fvisibility= say otherwise, but a private size wrapper
// (check_program_object_size_inline), whose symbol is the unit's own; a literal is never one. Clang's -fPIC reaches such
// a symbol through its GOT and calls it through its PLT, wherever its definition is.
static bool check_program_preemptible(const CheckProgram* program, uint32_t object, bool defined)
{
    const uint32_t declaration = object < program->object_count ? program->object_declarations[object] : BUSTER_CHECK_NONE;
    const CheckInput* input = program->input;
    const bool named = declaration != BUSTER_CHECK_NONE && !check_input_bit(input->declaration_bits, declaration, BUSTER_CHECK_BITS_COMPOUND);
    const bool visible = check_program_visibility(program, object, defined) == BUSTER_LINK_SYMBOL_DEFAULT;
    return named && visible && check_input_linkage(input->declaration_bits, declaration) == 2 && !check_program_object_size_inline(input, declaration);
}

// Whether clang emits `body`'s function where the unit defines it (CheckProgram.body_eager), as CodeGenModule::EmitGlobal
// decides when the parser hands over the definition: by the declarations that exist then, those of the function up to
// and including the definition (a run of check_data_prepare's keys, in object and token order), not the unit's final
// ones, which the selection's flags have. A later declaration is no emission point: one that makes the definition
// external (C99's `extern int f(int);` after `inline int f(int) {...}`, GNU89's plain inline one after `extern inline`)
// only queues the function for the unit's end, with the other deferred functions, and one with a used, constructor or
// destructor attribute adds nothing to a definition before it (a declaration inherits attributes from the ones before
// it, not the other way). So it is emitted at once if its definition is external by the definitions loop's rules of
// GNU's and C99's inline functions (the same, over those declarations alone), or, where its linkage is not external, if
// one of them has a used, constructor or destructor attribute (an inline-only definition is never emitted). An ordinary
// external definition (not an inline one) is emitted at once whatever its declarations, and is not looked at further.
// Out of line, as only a unit with a target attribute asks it, once per selected body.
// c_check_target_feature.c's: whether a unit's types hold a vector wider than 128 bits (#2367).
static bool check_target_feature_abi_unit(const TypeTable* types);

__attribute__((noinline)) static bool check_program_body_eager(const CheckProgram* program, const CheckDataPrepared* data, const CheckProgramBody* body)
{
    const CheckInput* input = program->input;
    const uint8_t definition = input->function_flags != 0 ? input->function_flags[body->declaration] : 0;
    const bool external = check_input_linkage(input->declaration_bits, body->declaration) == 2 && !check_program_object_size_inline(input, body->declaration);
    bool eager = external && (definition & CHECK_INPUT_FUNCTION_INLINE) == 0;
    if (!eager)
    {
        const uint32_t object = body->object;
        uint32_t low = 0;
        uint32_t high = data->declaration_count;
        while (low < high)
        {
            const uint32_t middle = low + (high - low) / 2;
            low = (uint32_t)(data->declaration_keys[middle] >> 32) < object ? middle + 1 : low;
            high = (uint32_t)(data->declaration_keys[middle] >> 32) < object ? high : middle;
        }
        // Over the declarations up to the definition: the attributes (a function that is not external), and the inline
        // rules (one that is): a plain inline declaration, whether a file-scope one lacks inline or spells extern, a gnu_inline.
        bool attribute = false;
        bool gnu_inline = false;
        bool plain_inline = false;
        bool c99_inline_only = true;
        for (uint32_t d = low; d < data->declaration_count && (uint32_t)(data->declaration_keys[d] >> 32) == object && (uint32_t)data->declaration_keys[d] <= body->declaration;
             d += 1)
        {
            const uint32_t token = (uint32_t)data->declaration_keys[d];
            if (external)
            {
                const bool function = input->declaration_kinds[token] == C_BINDING_FUNCTION;
                const uint8_t spelling = function && input->function_flags != 0 ? input->function_flags[token] : 0;
                gnu_inline |= check_program_attribute_gnu_inline(check_input_attributes_at(input, token));
                plain_inline |= function && (spelling & (CHECK_INPUT_FUNCTION_INLINE | CHECK_INPUT_FUNCTION_EXTERN)) == CHECK_INPUT_FUNCTION_INLINE;
                c99_inline_only &= !(function && check_sparse_get(input->declaration_bodies, token) == BUSTER_CHECK_NONE &&
                                     ((spelling & CHECK_INPUT_FUNCTION_INLINE) == 0 || (spelling & CHECK_INPUT_FUNCTION_EXTERN) != 0));
            }
            else
            {
                attribute |= check_program_attribute_eager(check_input_attributes_at(input, token));
            }
        }
        // The language mode's rules of inline functions matter to an external definition alone.
        const Preprocessor* pp = program->parser->preprocessor;
        const bool gnu = external && (gnu_inline || (pp != NULL && predefines_gnu_inline(&pp->options.predefines, pp->options.language)));
        const bool inline_only = gnu ? (definition & (CHECK_INPUT_FUNCTION_INLINE | CHECK_INPUT_FUNCTION_EXTERN)) ==
                                           (CHECK_INPUT_FUNCTION_INLINE | CHECK_INPUT_FUNCTION_EXTERN) && !plain_inline :
                                       c99_inline_only;
        eager = external ? !inline_only : attribute;
    }
    return eager;
}

// The tokens a unit's post-checking stages visit for its declarations: those that declare (`declarations[t] == t`), and
// with `nodes` (a sparse column: CheckInput.initializer_nodes), those whose node is below `limit` too (the lowering's
// initializers), in token order into `tokens`,
// which has room for `count` + 16: how many. The emission's attributes and the lowering's initializer pass visit these
// rather than every token of the unit (#442). The selection reads check_data_prepare's static declarations instead
// (#592). 16 tokens at a time, the loads masked to the columns and each block's tokens compressed in a register, then
// stored whole (vpcompressd to memory is 8 µops on Zen 5, the register form 2).
static uint32_t check_program_declaring(const uint32_t* declarations, const CheckSparseColumn* nodes, uint32_t limit, uint32_t count, uint32_t* tokens)
{
    uint32_t written = 0;
    const __m512i bound = _mm512_set1_epi32((int)limit);
    __m512i index = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    for (uint32_t token = 0; token < count; token += 16)
    {
        const __mmask16 live = (__mmask16)_bzhi_u32(0xffff, count - token < 16 ? count - token : 16);
        __mmask16 keep = _mm512_mask_cmpeq_epi32_mask(live, _mm512_maskz_loadu_epi32(live, declarations + token), index);
        if (nodes != 0)
        {
            keep |= _mm512_mask_cmplt_epu32_mask(live, check_sparse_vector(*nodes, token), bound);
        }
        _mm512_storeu_si512(tokens + written, _mm512_maskz_compress_epi32(keep, index));
        written += (uint32_t)__builtin_popcount(keep);
        index = _mm512_add_epi32(index, _mm512_set1_epi32(16));
    }
    return written;
}

// How many of objects 1 to `objects` - 1 are `needed` (a byte each): the selection's symbols, before it numbers them. 64
// objects at a time, the loads masked to the column.
static uint32_t check_program_needed_count(const uint8_t* needed, uint32_t objects)
{
    uint32_t count = 0;
    for (uint32_t object = 0; object < objects; object += 64)
    {
        const __mmask64 live = _bzhi_u64(~UINT64_C(0), objects - object < 64 ? objects - object : 64) & (object == 0 ? ~UINT64_C(1) : ~UINT64_C(0));
        const __m512i bytes = _mm512_maskz_loadu_epi8(live, needed + object);
        count += (uint32_t)__builtin_popcountll(_mm512_mask_test_epi8_mask(live, bytes, bytes));
    }
    return count;
}

// Numbers the needed objects 1 to `objects` - 1 in object order: object_symbols[object] the object's symbol (from 1;
// the column is zero for the others already) and symbol_objects[symbol - 1] its object. It finds them 64 at a time: few
// objects of a unit are needed, so a block of none is the rule.
static void check_program_needed_number(const uint8_t* needed, uint32_t objects, SymbolId* object_symbols, uint32_t* symbol_objects)
{
    SymbolId symbol = 0;
    for (uint32_t object = 0; object < objects; object += 64)
    {
        const __mmask64 live = _bzhi_u64(~UINT64_C(0), objects - object < 64 ? objects - object : 64) & (object == 0 ? ~UINT64_C(1) : ~UINT64_C(0));
        const __m512i bytes = _mm512_maskz_loadu_epi8(live, needed + object);
        uint64_t found = _mm512_mask_test_epi8_mask(live, bytes, bytes);
        while (found != 0)
        {
            const uint32_t at = object + (uint32_t)__builtin_ctzll(found);
            symbol_objects[symbol] = at;
            object_symbols[at] = ++symbol;
            found &= found - 1;
        }
    }
}

// The body whose braces hold `token`, plus one, or 0 where none does: the last body to open at or before it, if it closes
// at or after it. check_program's bodies are in token order and apart (check_program_openings), so a search of their
// openings finds what a token-sized column of every body's tokens would hold (#592), for the few tokens it is asked of.
static uint32_t check_program_token_body(const CheckProgram* program, uint32_t token)
{
    uint32_t low = 0;
    uint32_t high = program->body_count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        if (program->bodies[middle].opening <= token)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    const uint32_t body = low != 0 && token <= program->parser->tree.parents[program->bodies[low - 1].opening] ? low : 0;
    return body;
}

// check_program_token_body for tokens asked mostly in increasing order, as the definitions' are (in token order): from the
// bodies counted for the last token asked (`last`, its token and how many bodies open at or before it), forward, so that
// a loop's asks take the bodies once rather than a search each (#1629: 2,000 block-scope statics' bodies, 11 steps each);
// a token before the last one asked searches, as check_program_token_body does.
typedef struct CheckProgramBodyCursor CheckProgramBodyCursor;
struct CheckProgramBodyCursor
{
    uint32_t token;
    uint32_t opened;
};

// Count bodies opening at or before token. Selected target clones each count as one body.
static uint32_t check_program_opened_through(const CheckProgram* program, uint32_t token, CheckProgramBodyCursor* last)
{
    uint32_t opened = 0;
    if (token >= last->token)
    {
        opened = last->opened;
        while (opened < program->body_count && program->bodies[opened].opening <= token)
        {
            opened += 1;
        }
    }
    else
    {
        uint32_t high = program->body_count;
        while (opened < high)
        {
            const uint32_t middle = opened + (high - opened) / 2;
            if (program->bodies[middle].opening <= token)
            {
                opened = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
    }
    *last = (CheckProgramBodyCursor){ .token = token, .opened = opened };
    return opened;
}

static uint32_t check_program_token_body_next(const CheckProgram* program, uint32_t token, CheckProgramBodyCursor* last)
{
    const uint32_t opened = check_program_opened_through(program, token, last);
    const uint32_t body = opened != 0 && token <= program->parser->tree.parents[program->bodies[opened - 1].opening] ? opened : 0;
    return body;
}

// Whether `token` is in one of the ranges the program's writer left out (CheckProgram.dropped_ranges, in token order and
// apart): the last to start at or before it, if it ends at or after it.
static bool check_program_token_dropped(const CheckProgram* program, uint32_t token)
{
    uint32_t low = 0;
    uint32_t high = program->dropped_range_count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        if ((uint32_t)(program->dropped_ranges[middle] >> 32) <= token)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low != 0 && token <= (uint32_t)program->dropped_ranges[low - 1];
}

// Whether code that clang emits holds `token`, as far as the selection needs it for a block-scope static's declaration
// (#1108): not in a range the writer left out (check_program_token_dropped), nor in a statement expression that its
// body's references never reach (CheckProgram.region_reached: in an operand a constant condition never evaluates, or
// sizeof's), whichever of its enclosing ones, found through the parse tree's parents.
static bool check_program_token_emitted(const CheckProgram* program, uint32_t token)
{
    const CheckInput* input = program->input;
    const uint32_t* parents = program->parser->tree.parents;
    bool emitted = !check_program_token_dropped(program, token);
    uint32_t steps = 0;
    for (uint32_t at = token; emitted && program->region_reached != NULL && at < input->token_count && steps < input->token_count; at = parents[at])
    {
        const uint32_t region = input->expression_regions[at];
        emitted = region == 0 || region > program->region_count || program->region_reached[region - 1] != 0;
        steps += 1;
    }
    return emitted;
}

// Each of the data's declared objects' index among them (CheckDataPrepared.declared_objects), written at the object in
// `declared_at`, which has room for `objects`, from the last to the first, so that a repeated object keeps its first
// index, as check_data_declared_index finds it. Only those entries are written: check_program_declared_at checks what it
// reads, so no pass clears the object-sized column (#877's way). Each definition then finds its object's place in one
// load, where the search took a dependent load a step, 12 for 4,000 static objects (#1629).
static void check_program_declared_fill(const CheckDataPrepared* data, uint32_t objects, uint32_t* declared_at)
{
    for (uint32_t i = data->declared_count; i != 0; i -= 1)
    {
        const uint32_t object = data->declared_objects[i - 1];
        if (object < objects)
        {
            declared_at[object] = i - 1;
        }
    }
}

// Where `object`, below the column's `objects`, is among the data's declared objects, or declared_count where it isn't one:
// check_data_declared_index's answer, from check_program_declared_fill's column, whose other entries hold whatever they
// held, which the check of the declared object at the place read turns down.
static uint32_t check_program_declared_at(const CheckDataPrepared* data, const uint32_t* declared_at, uint32_t object)
{
    const uint32_t place = declared_at[object];
    return place < data->declared_count && data->declared_objects[place] == object ? place : data->declared_count;
}

// Whether the program's bodies are in token order and apart, as check_program_token_body needs them.
static bool check_program_bodies_ordered(const CheckProgram* program)
{
    bool ordered = true;
    for (uint32_t b = 1; ordered && b < program->body_count; b += 1)
    {
        ordered = program->bodies[b].opening > program->parser->tree.parents[program->bodies[b - 1].opening];
    }
    return ordered;
}

// Where clang emits a static object's data, and so its references: with its body's function (at its end where that is
// eager, else at the unit's end, BUSTER_CHECK_NONE), or at its own declaration where it must emit it (an external
// definition, or a used one's), else at the unit's end.
static uint32_t check_program_data_point(const CheckProgram* program, const CheckDataObject* object)
{
    const CheckInput* input = program->input;
    const uint32_t body = check_program_token_body(program, object->token);
    uint32_t point = BUSTER_CHECK_NONE;
    if (body != 0)
    {
        point = program->body_eager == NULL || program->body_eager[body - 1] ? program->parser->tree.parents[program->bodies[body - 1].opening] + 1 : BUSTER_CHECK_NONE;
    }
    else if (object->token < input->token_count)
    {
        const bool eager = check_input_linkage(input->declaration_bits, object->token) == 2 ||
                           check_program_attribute_eager(check_input_attributes_at(input, object->token));
        point = eager ? object->token : BUSTER_CHECK_NONE;
    }
    return point;
}

// Whether a transparent attribute can follow code generation's classification of any signature. A unit without the
// attribute history has no work here. Its latest activation is compared with the earliest possible definition or
// initializer emission; deferred definitions may make this conservative, and the exact walk below leaves them out.
static bool check_program_abi_late(const CheckProgram* program, const CheckDataPrepared* data)
{
    const CheckInput* input = program->input;
    const CheckGraph* graph = input != NULL ? &input->graph : NULL;
    uint32_t activation = 0;
    uint32_t first = BUSTER_CHECK_NONE;
    if (graph != NULL && graph->transparent_unions != NULL && program->parser != NULL)
    {
        __m512i latest = _mm512_setzero_si512();
        for (uint32_t tag = 0; tag < graph->tag_completion_count; tag += 16)
        {
            const __mmask16 live = (__mmask16)_bzhi_u32(0xffff, graph->tag_completion_count - tag < 16 ? graph->tag_completion_count - tag : 16);
            latest = _mm512_max_epu32(latest, _mm512_maskz_loadu_epi32(live, graph->transparent_unions + tag));
        }
        activation = _mm512_reduce_max_epu32(latest);
        for (uint32_t b = 0; b < program->body_count; b += 1)
        {
            const uint32_t point = program->parser->tree.parents[program->bodies[b].opening] + 1;
            first = point < first ? point : first;
        }
        for (uint32_t d = 0; data != NULL && d < data->count; d += 1)
        {
            const uint32_t point = data->reference_counts[d] != 0 ? data->objects[d].token : BUSTER_CHECK_NONE;
            first = point < first ? point : first;
        }
        for (uint32_t p = 0; data == NULL && program->initializers != NULL && p < program->initializers->count; p += 1)
        {
            const uint32_t token = program->initializers->declaration_tokens[p];
            const bool stored = token < input->token_count && check_input_bit(input->declaration_bits, token, BUSTER_CHECK_BITS_STATIC);
            first = stored && token < first ? token : first;
        }
        for (uint32_t a = 0; a < program->alias_count; a += 1)
        {
            const CheckProgramAlias* alias = program->aliases + a;
            const TypeId type = alias->token < input->token_count ? input->declared_types[alias->token] : 0;
            const bool function = alias->kind != CHECK_PROGRAM_WEAKREF && type_kind(program->types, type_strip_aligned(program->types, type)) == BUSTER_TYPE_KIND_FUNCTION;
            first = function && alias->token < first ? alias->token : first;
        }
    }
    return activation > first;
}

// The function leaf that contributes an emitted static address, retaining its declaration-time function type.
// Constant emission sees the retained address, not its evaluation: f in `f ? g : h` isn't emitted when g is the
// retained value, nor are an overwritten write's references. Pointer casts likewise don't classify their target
// function types. The walk visits each node once per retained value; it publishes only that value's function leaves.
static void check_program_abi_initializer(const CheckProgram* program, const CheckInitPart* part, uint32_t point, uint32_t epoch,
                                          uint32_t* seen, uint32_t* stack, uint32_t* nodes, TypeId* types)
{
    const CheckGraph* graph = &program->input->graph;
    uint32_t depth = 0;
    if (part->node < graph->count && part->value.constant_kind == CHECK_CONSTANT_ADDRESS)
    {
        stack[depth++] = part->node;
        seen[part->node] = epoch;
        if (types != NULL && part->overload_candidate != 0 && part->overload_candidate <= graph->overload_candidate_count)
        {
            nodes[part->node] = point < nodes[part->node] ? point : nodes[part->node];
            types[part->node] = graph->overload_candidates[part->overload_candidate - 1].type;
        }
    }
    while (depth != 0)
    {
        const uint32_t node = stack[--depth];
        const CheckOp op = graph->ops[node];
        const CheckValue value = check_stream_value(program->stream, node);
        if (op == CHECK_OP_VALUE && value.category == CHECK_FUNCTION && value.constant_kind == CHECK_CONSTANT_ADDRESS && value.object == part->value.object)
        {
            nodes[node] = point < nodes[node] ? point : nodes[node];
        }
        else if (op != CHECK_OP_VALUE && op != CHECK_OP_SIZEOF && op != CHECK_OP_ALIGNOF && op != CHECK_OP_BUILTIN_QUERY)
        {
            uint32_t operands[] = { graph->operand0[node], graph->operand1[node], graph->operand2[node] };
            bool truth = false;
            if (op == CHECK_OP_CONDITIONAL && check_program_runtime_truth(program, node, operands[0], &truth))
            {
                operands[0] = BUSTER_CHECK_NONE;
                operands[truth ? 2 : 1] = BUSTER_CHECK_NONE;
            }
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(operands); i += 1)
            {
                const uint32_t child = operands[i];
                const CheckOverloadResult* selected = child < graph->count && types != NULL ? check_program_overload_address(program, node, i) : NULL;
                if (selected != NULL && selected->object == part->value.object)
                {
                    nodes[child] = point < nodes[child] ? point : nodes[child];
                    types[child] = selected->type;
                }
                if (child < graph->count && seen[child] != epoch)
                {
                    seen[child] = epoch;
                    stack[depth++] = child;
                }
            }
        }
    }
}

// A source program may be lowered directly, without preparing a static-data emission view. Its declaration history
// and retained initializer references are still available: build only those two cold views, without changing the
// const type table or preparing strings and data layout. The caller releases every column with its scratch mark.
static bool check_program_abi_data(const CheckProgram* program, CheckDataPrepared* data, Arena* output, Arena* scratch)
{
    const CheckInput* input = program->input;
    const CheckInitializers* initializers = program->initializers;
    const uint32_t plans = initializers != NULL ? initializers->count : 0;
    uint64_t reference_capacity = 0;
    for (uint32_t p = 0; p < plans; p += 1)
    {
        reference_capacity += initializers->plans[p].count;
    }
    bool valid = reference_capacity <= UINT32_MAX;
    uint64_t* keys = valid ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, (uint64_t)input->token_count + 1) : NULL;
    uint64_t* sorting = keys != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, (uint64_t)input->token_count + 1) : NULL;
    data->objects = sorting != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, CheckDataObject, (uint64_t)plans + 1) : NULL;
    data->reference_offsets = data->objects != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)plans + 1) : NULL;
    data->reference_counts = data->reference_offsets != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)plans + 1) : NULL;
    data->references = data->reference_counts != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, reference_capacity + 1) : NULL;
    valid = valid && data->references != NULL;
    uint32_t varying = 0;
    for (uint32_t first = 0; valid && first < input->token_count; first += 64)
    {
        const uint64_t lanes = check_input_scan_bit(input->declaration_bits, first, input->token_count, BUSTER_CHECK_BITS_STATIC);
        for (uint64_t selected = lanes; selected != 0; selected &= selected - 1)
        {
            const uint32_t token = first + (uint32_t)__builtin_ctzll(selected);
            if (input->declarations[token] == token)
            {
                const uint32_t object = input->objects[token];
                keys[data->declaration_count++] = (uint64_t)object << 32 | token;
                varying |= object;
            }
        }
    }
    data->declaration_keys = valid ? c_bindings_sort(keys, sorting, data->declaration_count, varying) : NULL;
    for (uint32_t p = 0; valid && p < plans; p += 1)
    {
        const uint32_t token = initializers->declaration_tokens[p];
        if (token < input->token_count && check_input_bit(input->declaration_bits, token, BUSTER_CHECK_BITS_STATIC))
        {
            const CheckInitializer* plan = initializers->plans + p;
            uint32_t* references = NULL;
            uint32_t count = 0;
            const uint8_t* live = NULL;
            valid = check_initializer_references_live(program->types, plan, scratch, output, &references, &count, &live) == CHECK_INIT_OK;
            if (valid)
            {
                const uint32_t d = data->count++;
                data->objects[d] = (CheckDataObject){
                    .type = plan->type,
                    .object = input->objects[token],
                    .initializer = check_sparse_get(input->initializer_nodes, token),
                    .token = token,
                    .initializer_plan = plan,
                    .live_kept = true,
                    .live_parts = live,
                    .live_count = count,
                };
                data->reference_offsets[d] = data->reference_count;
                data->reference_counts[d] = count;
                if (count != 0)
                {
                    memcpy(data->references + data->reference_count, references, (uint64_t)count * sizeof(uint32_t));
                    data->reference_count += count;
                }
            }
        }
    }
    return valid;
}

// The immutable source points used to reproduce clang's per-signature ABI classification cache after a late
// transparent_union attribute (#1844). Taking a function's address, even as a discarded expression, classifies it;
// an indirect call also classifies its complete actual signature, with no named-function reference to follow.
// The emission walk records both, excluding sizeof, dead if arms and un-emitted statements. Eager bodies' points
// are their closing braces, so an attribute inside a body precedes every classification in that body. Static data
// references use their initializer's emission point: file-scope internal data remains deferred even when an earlier
// body names it. All deferred points are the unit's end, and need no walk because every attribute is then active.
static bool check_program_abi_emission(CheckProgram* program, const CheckDataPrepared* data, Arena* output, Arena* scratch)
{
    const uint64_t temporary = scratch->length;
    const bool needed = program->abi_emission_objects == NULL && check_program_abi_late(program, data);
    CheckDataPrepared fallback = { 0 };
    bool valid = true;
    if (needed && data == NULL)
    {
        valid = check_program_abi_data(program, &fallback, output, scratch);
        data = &fallback;
    }
    if (needed && valid)
    {
        const uint64_t mark = output->length;
        const CheckGraph* graph = &program->input->graph;
        uint32_t* nodes = BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, (uint64_t)graph->count + 1);
        uint32_t* objects = BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, (uint64_t)program->object_count + 1);
        TypeId* types = graph->overload_candidate_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, TypeId, (uint64_t)graph->count + 1) : NULL;
        uint32_t* seen = NULL;
        uint32_t* stack = NULL;
        uint32_t epoch = 0;
        uint8_t* eager = program->body_eager;
        if (eager == NULL && program->body_count != 0)
        {
            eager = BUSTER_ARENA_PUSH_ARRAY(output, uint8_t, program->body_count);
            for (uint32_t b = 0; eager != NULL && b < program->body_count; b += 1)
            {
                eager[b] = check_program_body_eager(program, data, program->bodies + b);
            }
        }
        valid = nodes != NULL && objects != NULL && (graph->overload_candidate_count == 0 || types != NULL) && (program->body_count == 0 || eager != NULL);
        if (valid)
        {
            memset(nodes, 0xff, ((uint64_t)graph->count + 1) * sizeof(uint32_t));
            memset(objects, 0xff, ((uint64_t)program->object_count + 1) * sizeof(uint32_t));
            if (types != NULL)
            {
                memset(types, 0, ((uint64_t)graph->count + 1) * sizeof(TypeId));
            }
            CheckProgram view = *program;
            view.body_eager = eager;
            CheckProgramUses uses = { .first = objects, .abi_nodes = nodes, .abi_types = types };
            valid = check_program_symbol_bodies(&view, &uses, scratch);
            for (uint32_t d = 0; valid && d < data->count; d += 1)
            {
                const CheckDataObject* object = data->objects + d;
                const uint32_t point = check_program_token_emitted(program, object->token) ? check_program_data_point(&view, object) : BUSTER_CHECK_NONE;
                const CheckInitializer* plan = object->initializer_plan;
                if (point != BUSTER_CHECK_NONE && plan != NULL && data->reference_counts[d] != 0 && seen == NULL)
                {
                    seen = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)graph->count + 1);
                    stack = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)graph->count + 1);
                    valid = seen != NULL && stack != NULL;
                    if (valid)
                    {
                        memset(seen, 0, ((uint64_t)graph->count + 1) * sizeof(uint32_t));
                    }
                }
                for (uint32_t p = 0; valid && point != BUSTER_CHECK_NONE && plan != NULL && data->reference_counts[d] != 0 && p < plan->count; p += 1)
                {
                    const CheckInitPart* part = plan->parts + p;
                    if (part->kind == CHECK_INIT_VALUE && (object->live_parts == NULL || object->live_parts[p] != 0))
                    {
                        epoch += 1;
                        if (epoch == 0)
                        {
                            memset(seen, 0, ((uint64_t)graph->count + 1) * sizeof(uint32_t));
                            epoch = 1;
                        }
                        check_program_abi_initializer(program, part, point, epoch, seen, stack, nodes, types);
                    }
                }
                for (uint32_t r = 0; point != BUSTER_CHECK_NONE && r < data->reference_counts[d]; r += 1)
                {
                    const uint32_t target = data->references[data->reference_offsets[d] + r];
                    if (target < program->object_count)
                    {
                        objects[target] = point < objects[target] ? point : objects[target];
                    }
                }
            }
        }
        if (valid)
        {
            program->body_eager = eager;
            program->abi_emission_nodes = nodes;
            program->abi_emission_objects = objects;
            program->abi_emission_types = types;
        }
        else
        {
            arena_pop_to(output, mark);
        }
    }
    arena_pop_to(scratch, temporary);
    return valid;
}

// The first emitted reference of each renamed object, for the rare unit with a source-time rename after a parsed use.
// A selected body's compact references are candidates; the shared emission walk excludes dead statements. Deferred bodies are
// emitted at the unit's end; an eager body's references appear when its complete definition is handed to codegen,
// so a directive inside that body precedes all of them. Data references follow their owning body's emission, or the
// file-scope object's eager/deferred rule. One pass over each compact reference view avoids a scan per directive.
static bool check_program_symbol_pragmas(CheckProgram* program, const CheckDataPrepared* data, Arena* output, Arena* scratch)
{
    const uint64_t temporary = scratch->length;
    const CheckInput* input = program->input;
    const CheckInputSymbolPragmas* history = input->symbol_pragmas;
    uint32_t* first = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, program->object_count);
    program->symbol_pragma_originals = BUSTER_ARENA_PUSH_ARRAY(output, uint8_t, history->count);
    bool valid = first != NULL && program->symbol_pragma_originals != NULL;
    if (valid)
    {
        memset(first, 0, (uint64_t)program->object_count * sizeof(uint32_t));
        memset(program->symbol_pragma_originals, 0, history->count);
        for (uint32_t i = 0; i < history->count; i += 1)
        {
            const CheckInputSymbolPragma* record = history->records + i;
            if (record->after_use && record->declaration < input->token_count)
            {
                const uint32_t object = input->objects[record->declaration];
                if (object != 0 && object < program->object_count)
                {
                    first[object] = BUSTER_CHECK_NONE;
                }
            }
        }
        CheckProgramUses uses = { .first = first };
        valid = check_program_symbol_bodies(program, &uses, scratch);
        for (uint32_t d = 0; valid && d < data->count; d += 1)
        {
            const uint32_t point = check_program_data_point(program, data->objects + d);
            for (uint32_t r = 0; r < data->reference_counts[d]; r += 1)
            {
                const uint32_t target = data->references[data->reference_offsets[d] + r];
                first[target] = point < first[target] ? point : first[target];
            }
        }
        // Each accepted rename is its object's only one. Reuse the watched objects' slots once
        // their first use has decided the spelling, to retain the late function pragmas for lowering.
        bool late_function = false;
        for (uint32_t i = 0; valid && i < history->count; i += 1)
        {
            const CheckInputSymbolPragma* record = history->records + i;
            if (record->after_use && record->declaration < input->token_count)
            {
                const uint32_t object = input->objects[record->declaration];
                if (object != 0 && object < program->object_count)
                {
                    program->symbol_pragma_originals[i] = first[object] != 0 && first[object] <= record->token;
                    const bool function = input->declaration_kinds[record->declaration] == C_BINDING_FUNCTION;
                    first[object] = function ? i + 1 : 0;
                    late_function |= function;
                }
            }
        }
        if (valid && late_function)
        {
            program->late_function_renames = BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, program->object_count);
            valid = program->late_function_renames != NULL;
            if (valid)
            {
                memcpy(program->late_function_renames, first, (uint64_t)program->object_count * sizeof(uint32_t));
            }
        }
    }
    arena_pop_to(scratch, temporary);
    return valid;
}

// Sorts `values` by `keys` (`count` of each), stably, bottom-up through `key_temporary` and `value_temporary`.
static void check_program_sort_pairs(uint64_t* keys, uint32_t* values, uint32_t count, uint64_t* key_temporary, uint32_t* value_temporary)
{
    uint64_t* from_keys = keys;
    uint32_t* from_values = values;
    uint64_t* to_keys = key_temporary;
    uint32_t* to_values = value_temporary;
    for (uint32_t width = 1; width < count; width *= 2)
    {
        for (uint32_t low = 0; low < count; low += 2 * width)
        {
            const uint32_t middle = low + width < count ? low + width : count;
            const uint32_t high = middle + width < count ? middle + width : count;
            uint32_t left = low;
            uint32_t right = middle;
            for (uint32_t at = low; at < high; at += 1)
            {
                const bool take_left = left < middle && (right >= high || from_keys[left] <= from_keys[right]);
                const uint32_t taken = take_left ? left : right;
                to_keys[at] = from_keys[taken];
                to_values[at] = from_values[taken];
                left += take_left ? 1 : 0;
                right += take_left ? 0 : 1;
            }
        }
        uint64_t* swap_keys = from_keys;
        uint32_t* swap_values = from_values;
        from_keys = to_keys;
        from_values = to_values;
        to_keys = swap_keys;
        to_values = swap_values;
    }
    if (from_keys != keys && count != 0)
    {
        memcpy(keys, from_keys, (uint64_t)count * sizeof(uint64_t));
        memcpy(values, from_values, (uint64_t)count * sizeof(uint32_t));
    }
}

// The first reference clang's deferred emission gives each watched object never referred to by eager code.
// `chosen` holds that reference record's index plus one, or zero where clang emits none. This replays CodeGenModule's
// order. A deferred definition (`nodes`: a static or inline body, or file-scope
// data, by the CheckProgramUses records' sources) is scheduled where eager code first refers to it, or at its
// definition (`times`) if that comes later, as GetOrCreateLLVMFunction and EmitGlobal add it to DeferredDeclsToEmit;
// at the unit's end EmitDeferred emits them in that order, each one's own references scheduling the definitions it
// reaches first, emitted right after it (depth first). A body's references are taken by token. Returns false
// without room.
static bool check_program_deferred_uses(const CheckProgramUses* uses, const uint32_t* times, uint32_t node_count, uint32_t* chosen,
                                        Arena* scratch)
{
    const uint64_t temporary = scratch->length;
    const uint32_t count = uses->record_count;
    uint64_t* keys = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, (uint64_t)count + node_count + 1);
    uint64_t* key_temporary = keys != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, (uint64_t)count + node_count + 1) : NULL;
    uint32_t* values = key_temporary != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + node_count + 1) : NULL;
    uint32_t* value_temporary = values != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + node_count + 1) : NULL;
    uint32_t* offsets = value_temporary != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)node_count + 1) : NULL;
    uint64_t* schedule = offsets != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, node_count) : NULL;
    uint32_t* next = schedule != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, node_count) : NULL;
    uint8_t* scheduled = next != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, node_count) : NULL;
    // The record whose reference gave a definition its scheduling: data's references share their object's point and
    // token, and go in their initializer's order.
    uint32_t* setters = scheduled != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, node_count) : NULL;
    const bool valid = setters != NULL;
    if (valid)
    {
        memset(scheduled, 0, node_count);
        // Each deferred definition's references by token, and each definition's first scheduling: the earliest eager
        // reference's (its emission point, then its token) or its definition's, whichever is later.
        uint32_t listed = 0;
        for (uint32_t n = 0; n < node_count; n += 1)
        {
            schedule[n] = UINT64_MAX;
        }
        for (uint32_t r = 0; r < count; r += 1)
        {
            const CheckProgramUseRecord* record = uses->records + r;
            const uint32_t node = uses->nodes[record->object];
            if (record->source == BUSTER_CHECK_NONE && record->point != BUSTER_CHECK_NONE && node != 0)
            {
                const uint32_t defined = times[node - 1];
                const uint64_t key = record->point >= defined ? (uint64_t)record->point << 32 | record->token : (uint64_t)defined << 32;
                setters[node - 1] = key < schedule[node - 1] ? r : setters[node - 1];
                schedule[node - 1] = key < schedule[node - 1] ? key : schedule[node - 1];
            }
            else if (record->source < node_count)
            {
                keys[listed] = (uint64_t)record->source << 32 | record->token;
                values[listed] = r;
                listed += 1;
            }
        }
        check_program_sort_pairs(keys, values, listed, key_temporary, value_temporary);
        uint32_t cursor = 0;
        for (uint32_t n = 0; n < node_count; n += 1)
        {
            offsets[n] = cursor;
            while (cursor < listed && (uint32_t)(keys[cursor] >> 32) == n)
            {
                cursor += 1;
            }
        }
        offsets[node_count] = listed;
        uint64_t* order_keys = keys + listed;
        uint32_t* order = values + listed;
        uint32_t ordered = 0;
        for (uint32_t r = 0; r < count; r += 1)
        {
            const uint32_t node = uses->nodes[uses->records[r].object];
            if (node != 0 && schedule[node - 1] != UINT64_MAX && setters[node - 1] == r && scheduled[node - 1] == 0)
            {
                order_keys[ordered] = schedule[node - 1];
                order[ordered] = node - 1;
                ordered += 1;
                scheduled[node - 1] = 1;
            }
        }
        check_program_sort_pairs(order_keys, order, ordered, key_temporary, value_temporary);
        // The emission order as a list, each definition's newly reached ones inserted after it.
        uint32_t head = ordered != 0 ? order[0] : BUSTER_CHECK_NONE;
        for (uint32_t i = 0; i < ordered; i += 1)
        {
            next[order[i]] = i + 1 < ordered ? order[i + 1] : BUSTER_CHECK_NONE;
        }
        for (uint32_t node = head; node != BUSTER_CHECK_NONE; node = next[node])
        {
            uint32_t after = node;
            for (uint32_t k = offsets[node]; k < offsets[node + 1]; k += 1)
            {
                const CheckProgramUseRecord* record = uses->records + values[k];
                const uint32_t object = record->object;
                const uint32_t reached = uses->nodes[object];
                if (uses->first[object] == BUSTER_CHECK_NONE && chosen[object] == 0)
                {
                    chosen[object] = values[k] + 1;
                }
                if (reached != 0 && reached - 1 < node_count && scheduled[reached - 1] == 0)
                {
                    scheduled[reached - 1] = 1;
                    next[reached - 1] = next[after];
                    next[after] = reached - 1;
                    after = reached - 1;
                }
            }
        }
    }
    arena_pop_to(scratch, temporary);
    return valid;
}

// Collect the emitted uses of a selection. Objects with nonzero first entries are watched; deferred definitions
// are also recorded so the replay can follow their scheduling edges. The caller owns both arena marks.
static bool check_program_symbol_uses(CheckProgram* program, const CheckDataPrepared* data, CheckProgramUses* uses,
                                      uint32_t** chosen, Arena* scratch)
{
    const bool exact = uses->record_arena != NULL;
    const bool replay = program->body_eager != NULL || (exact && data->count != 0);
    const uint32_t node_count = replay ? program->body_count + data->count : 0;
    uint32_t* nodes = replay ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, program->object_count) : NULL;
    uint32_t* times = nodes != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)node_count + 1) : NULL;
    Arena* record_arena = exact ? uses->record_arena : scratch;
    const uint64_t record_capacity = replay ? 2 * ((uint64_t)program->reference_count + data->reference_count) + 64 : 0;
    CheckProgramUseRecord* records = times != NULL && record_capacity <= UINT32_MAX ?
                                     BUSTER_ARENA_PUSH_ARRAY(record_arena, CheckProgramUseRecord, record_capacity) : NULL;
    uint32_t* deferred = records != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, program->object_count) : NULL;
    bool valid = !replay || deferred != NULL;
    *chosen = NULL;
    if (deferred != NULL)
    {
        memset(nodes, 0, (uint64_t)program->object_count * sizeof(*nodes));
        memset(deferred, 0, (uint64_t)program->object_count * sizeof(*deferred));
        for (uint32_t b = 0; b < program->body_count; b += 1)
        {
            const CheckProgramBody* body = program->bodies + b;
            times[b] = program->parser->tree.parents[body->opening] + 1;
            if (program->body_eager != NULL && program->body_eager[b] == 0 && body->object < program->object_count)
            {
                nodes[body->object] = b + 1;
            }
        }
        for (uint32_t d = 0; d < data->count; d += 1)
        {
            const CheckDataObject* object = data->objects + d;
            times[program->body_count + d] = object->token;
            if (check_program_data_point(program, object) == BUSTER_CHECK_NONE && check_program_token_body(program, object->token) == 0 && object->object < program->object_count)
            {
                nodes[object->object] = program->body_count + d + 1;
            }
        }
        uses->nodes = nodes;
        uses->records = records;
        uses->record_capacity = (uint32_t)record_capacity;
    }
    valid = valid && check_program_symbol_bodies(program, uses, scratch);
    uses->data = exact;
    for (uint32_t d = 0; valid && d < data->count; d += 1)
    {
        const CheckDataObject* object = data->objects + d;
        const uint32_t point = check_program_data_point(program, object);
        // A deferred block-scope static's references are its body's emission's; another deferred object's its own.
        const uint32_t body = point == BUSTER_CHECK_NONE ? check_program_token_body(program, object->token) : 0;
        uses->source = point != BUSTER_CHECK_NONE ? BUSTER_CHECK_NONE : body != 0 ? body - 1 : program->body_count + d;
        // A block's static initializer is emitted in statement order, but names the latest declaration at emission.
        const uint32_t token = exact ? object->token : point;
        for (uint32_t r = 0; r < data->reference_counts[d]; r += 1)
        {
            check_program_symbol_reference(program, uses, data->references[data->reference_offsets[d] + r], point, token);
        }
    }
    if (valid && deferred != NULL && !uses->records_full)
    {
        valid = check_program_deferred_uses(uses, times, node_count, deferred, scratch);
        *chosen = valid ? deferred : NULL;
    }
    return valid && (!exact || !uses->records_full);
}

// GNU's weak attribute and `#pragma weak` after a use (#1849): which of the objects with late weak declarations
// (CheckProgram.weak_late_keys) keep a weak symbol, as clang's code generation binds each. A definition (a body, an
// initializer, or an alias or ifunc) has its declarations' weak attributes, all before it (the reader drops later ones). An object that the
// unit only defines tentatively has its last tentative definition's (VarDecl::getActingDefinition): weak where a weak
// declaration comes no later. Another object's symbol is made where clang first emits a reference to it, with the
// binding of the declaration the reference names (the latest before it; static data names the latest where clang emits
// it): the earliest eager reference's (check_program_symbol_bodies' walk of the bodies, and the data's points); without
// one, the deferred references', which clang emits at the unit's end in the order it first reaches them. Where some of
// those see a weak declaration and others don't, that order decides, which the selection doesn't model: the binding is
// refused by name, at the object's first late weak declaration (CheckProgram.weak_refused). The objects that end up
// global are CheckProgram.weak_globals, in `output`. Returns false without room.
static bool check_program_weak_bindings(CheckProgram* program, const CheckDataPrepared* data, Arena* output, Arena* scratch)
{
    const uint64_t temporary = scratch->length;
    const CheckInput* input = program->input;
    const uint64_t* keys = program->weak_late_keys;
    const uint32_t count = program->weak_late_count;
    uint32_t* first = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, program->object_count);
    uint32_t* use = first != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, program->object_count) : NULL;
    uint8_t* deferred = use != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, program->object_count) : NULL;
    uint32_t* globals = deferred != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + 1) : NULL;
    bool valid = globals != NULL;
    uint32_t global_count = 0;
    uint32_t watched = 0;
    if (valid)
    {
        memset(first, 0, (uint64_t)program->object_count * sizeof(uint32_t));
        memset(deferred, 0, program->object_count);
    }
    for (uint32_t i = 0; valid && i < count;)
    {
        const uint32_t object = (uint32_t)(keys[i] >> 32);
        uint32_t end = i;
        while (end < count && (uint32_t)(keys[end] >> 32) == object)
        {
            end += 1;
        }
        // The object's declarations, in the data's keys (by object, then token).
        uint32_t low = 0;
        uint32_t high = data->declaration_count;
        while (low < high)
        {
            const uint32_t middle = low + (high - low) / 2;
            const bool before = (uint32_t)(data->declaration_keys[middle] >> 32) < object;
            low = before ? middle + 1 : low;
            high = before ? high : middle;
        }
        // An alias or ifunc defines its object too (its symbol has its declarations' binding, a weakref's excepted).
        const uint32_t aliased = program->alias_count != 0 ? check_program_alias_of(program->aliases, program->alias_count, object) : 0;
        bool defined = aliased != 0 && program->aliases[aliased - 1].kind != CHECK_PROGRAM_WEAKREF;
        uint32_t tentative = BUSTER_CHECK_NONE;
        for (uint32_t d = low; d < data->declaration_count && (uint32_t)(data->declaration_keys[d] >> 32) == object; d += 1)
        {
            const uint32_t token = (uint32_t)data->declaration_keys[d];
            defined |= check_input_bit(input->declaration_bits, token, BUSTER_CHECK_BITS_DEFINED);
            tentative = check_input_bit(input->declaration_bits, token, BUSTER_CHECK_BITS_TENTATIVE) ? token : tentative;
        }
        if (!defined && tentative != BUSTER_CHECK_NONE)
        {
            bool weak = false;
            for (uint32_t k = i; k < end; k += 1)
            {
                weak |= (uint32_t)keys[k] <= tentative;
            }
            globals[global_count] = object;
            global_count += weak ? 0 : 1;
        }
        else if (!defined && object < program->object_count)
        {
            first[object] = BUSTER_CHECK_NONE;
            use[object] = BUSTER_CHECK_NONE;
            watched += 1;
        }
        i = end;
    }
    CheckProgramUses uses = { .first = first, .use = use, .deferred = deferred, .source = BUSTER_CHECK_NONE };
    uint32_t* chosen = NULL;
    valid = valid && (watched == 0 || check_program_symbol_uses(program, data, &uses, &chosen, scratch));
    program->weak_refused = 0;
    for (uint32_t i = 0; valid && watched != 0 && i < count; i += 1)
    {
        const uint32_t object = (uint32_t)(keys[i] >> 32);
        const bool leading = i == 0 || (uint32_t)(keys[i - 1] >> 32) != object;
        if (leading && object < program->object_count && first[object] != 0)
        {
            const bool eager = first[object] != BUSTER_CHECK_NONE;
            const uint32_t ordered = chosen != NULL ? chosen[object] : 0;
            const bool weak = eager ? check_program_weak_named(program, object, use[object], first[object]) :
                              ordered != 0 ? check_program_weak_named(program, object, uses.records[ordered - 1].token, BUSTER_CHECK_NONE) : deferred[object] != 2;
            program->weak_refused = !eager && ordered == 0 && deferred[object] == 3 && program->weak_refused == 0 ? (uint32_t)keys[i] + 1 : program->weak_refused;
            globals[global_count] = object;
            global_count += weak ? 0 : 1;
        }
    }
    program->weak_globals = valid && global_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, global_count) : NULL;
    valid = valid && (global_count == 0 || program->weak_globals != NULL);
    if (valid)
    {
        if (global_count != 0)
        {
            memcpy(program->weak_globals, globals, (uint64_t)global_count * sizeof(uint32_t));
        }
        program->weak_global_count = global_count;
        program->weak_decided = true;
    }
    arena_pop_to(scratch, temporary);
    return valid;
}

// Code names the declaration bound at the use. Static data names the most recent one when it is emitted, so its
// reference carries the emission point and finds that declaration in the shared object-and-token ordering.
static uint32_t check_program_private_declaration(const CheckProgram* program, const CheckDataPrepared* data,
                                                  uint32_t object, uint32_t use, bool static_data)
{
    const CheckInput* input = program->input;
    uint32_t declaration = !static_data && use < input->token_count ? input->declarations[use] : BUSTER_CHECK_NONE;
    if (declaration >= input->token_count || input->objects[declaration] != object)
    {
        const uint64_t key = (uint64_t)object << 32 | use;
        uint32_t low = 0;
        uint32_t high = data->declaration_count;
        while (low < high)
        {
            const uint32_t middle = low + (high - low) / 2;
            const bool before = data->declaration_keys[middle] < key;
            low = before ? middle + 1 : low;
            high = before ? high : middle;
        }
        const uint64_t previous = low != 0 ? data->declaration_keys[low - 1] : 0;
        declaration = previous >> 32 == object ? (uint32_t)previous : BUSTER_CHECK_NONE;
    }
    return declaration;
}

// Undefined weak symbols keep GOT access even when hidden. Collect their binding in declaration order, then apply
// the same late-weak and weakref decisions used when the object writer numbers the symbols.
static void check_program_private_weak(const CheckProgram* program, const CheckDataPrepared* data, uint8_t* visibility)
{
    for (uint32_t d = 0; d < data->declaration_count; d += 1)
    {
        const uint64_t key = data->declaration_keys[d];
        const uint32_t object = (uint32_t)(key >> 32);
        const CheckInputAttributes* attributes = visibility[object] != 0 ? check_input_attributes_at(program->input, (uint32_t)key) : NULL;
        for (uint32_t a = 0; attributes != NULL && a < attributes->count; a += 1)
        {
            const CheckInputAttribute* attribute = attributes->records + a;
            const bool weak = !attribute->ignored && (attribute->kind == CHECK_ATTRIBUTE_WEAK || attribute->kind == CHECK_ATTRIBUTE_WEAK_IMPORT);
            visibility[object] |= weak ? BUSTER_CHECK_PRIVATE_REFERENCE_WEAK : 0;
        }
    }
    for (uint32_t i = 0; program->weak_decided && i < program->weak_global_count; i += 1)
    {
        visibility[program->weak_globals[i]] &= (uint8_t)~BUSTER_CHECK_PRIVATE_REFERENCE_WEAK;
    }
    for (uint32_t a = 0; a < program->alias_count; a += 1)
    {
        const CheckProgramAlias* alias = program->aliases + a;
        if (alias->kind == CHECK_PROGRAM_WEAKREF && (program->alias_states[a] & BUSTER_CHECK_PROGRAM_ALIAS_WEAK) != 0 && visibility[alias->target_object] != 0)
        {
            visibility[alias->target_object] |= BUSTER_CHECK_PRIVATE_REFERENCE_WEAK;
        }
    }
}

// Undefined symbols take the storage class of the declaration named by their first emitted reference. Reuse the
// emission walk that already handles dead code, constant data, and the scheduling of deferred definitions.
static bool check_program_private_references(CheckProgram* program, const CheckDataPrepared* data, Arena* output, Arena* scratch)
{
    const uint64_t temporary = scratch->length;
    const CheckInput* input = program->input;
    const uint32_t objects = program->object_count;
    uint32_t* first = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, objects);
    uint32_t* use = first != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, objects) : NULL;
    bool valid = use != NULL;
    bool watched = false;
    if (valid)
    {
        memset(first, 0, (uint64_t)objects * sizeof(*first));
        for (uint32_t s = 0; s < program->symbol_count; s += 1)
        {
            const uint32_t object = program->symbol_objects[s];
            first[object] = (input->private_visibility[object] & BUSTER_CHECK_PRIVATE_SEEN) != 0 ? BUSTER_CHECK_NONE : 0;
        }
        for (uint32_t b = 0; b < program->body_count; b += 1)
        {
            first[program->bodies[b].object] = 0;
        }
        for (uint32_t d = 0; d < data->count; d += 1)
        {
            first[data->objects[d].object] = 0;
        }
        for (uint32_t a = 0; a < program->alias_count; a += 1)
        {
            const CheckProgramAlias* alias = program->aliases + a;
            if (alias->kind != CHECK_PROGRAM_WEAKREF)
            {
                first[alias->object] = 0;
            }
        }
        for (uint32_t s = 0; s < program->symbol_count; s += 1)
        {
            const uint32_t object = program->symbol_objects[s];
            use[object] = BUSTER_CHECK_NONE;
            watched |= first[object] != 0;
        }
    }
    if (valid && watched)
    {
        uint8_t* first_data = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, objects);
        uint8_t* visibility = first_data != NULL ? BUSTER_ARENA_PUSH_ARRAY(output, uint8_t, objects) : NULL;
        valid = visibility != NULL;
        const uint64_t records_mark = output->length;
        CheckProgramUses uses = { .first = first, .use = use, .first_data = first_data, .record_arena = output, .source = BUSTER_CHECK_NONE };
        uint32_t* chosen = NULL;
        valid = valid && check_program_symbol_uses(program, data, &uses, &chosen, scratch);
        if (valid)
        {
            memset(visibility, 0, objects);
            for (uint32_t s = 0; s < program->symbol_count; s += 1)
            {
                const uint32_t object = program->symbol_objects[s];
                const bool eager = first[object] != 0 && first[object] != BUSTER_CHECK_NONE;
                const uint32_t deferred = chosen != NULL ? chosen[object] : 0;
                if (eager || deferred != 0)
                {
                    const bool static_data = eager ? first_data[object] != 0 : uses.records[deferred - 1].data;
                    const uint32_t token = static_data ? first[object] : eager ? use[object] : uses.records[deferred - 1].token;
                    const uint32_t declaration = check_program_private_declaration(program, data, object, token, static_data);
                    const bool hidden = declaration < input->token_count && (input->private_visibility[declaration + 1] & BUSTER_CHECK_PRIVATE_DECL) != 0;
                    const uint8_t given = input->object_visibility != NULL ? input->object_visibility[object] : 0;
                    visibility[object] = hidden ? 3 : given != 0 ? given : 1;
                }
            }
            check_program_private_weak(program, data, visibility);
            program->private_reference_visibility = visibility;
        }
        arena_pop_to(output, records_mark);
    }
    arena_pop_to(scratch, temporary);
    return valid;
}

// A wrapper's parameter or result type that its expansion binds (#2983, CheckProgramWrapper): an integer, an enumeration
// or a pointer of at most 8 bytes, a value of one class on the typed stack; and for the result, void too.
static bool check_program_wrapper_type(const TypeTable* types, TypeId type, bool result)
{
    const uint8_t kind = check_action_kind(types, type);
    const bool scalar = kind == BUSTER_TYPE_KIND_INTEGER || kind == BUSTER_TYPE_KIND_ENUM || kind == BUSTER_TYPE_KIND_POINTER;
    return (result && kind == BUSTER_TYPE_KIND_VOID) || (scalar && type_size(types, type) <= 8);
}

// Whether a wrapper's expression may read `value`, a VALUE node's, in another function's body: a constant; one of its
// own `parameters` (`count`), read; or an object or function of external linkage, which the caller's code reaches by its
// symbol as the wrapper's would. A string literal, an object of internal linkage and a local of the wrapper's are not:
// the lowering makes those for the bodies it selected.
static bool check_program_wrapper_value(const CheckProgram* full, const CheckValue* value, const uint32_t* parameters, uint32_t count)
{
    const CheckInput* input = full->input;
    const bool referenced = value->object != 0 && (value->category != CHECK_RVALUE || value->constant_kind == CHECK_CONSTANT_ADDRESS);
    bool parameter = false;
    for (uint32_t p = 0; referenced && p < count; p += 1)
    {
        parameter |= parameters[p] != 0 && parameters[p] == value->object && value->category == CHECK_LVALUE;
    }
    const uint32_t string = referenced && !parameter && check_sparse_present(input->string_ids) && value->object - 1 < input->token_count ?
                            check_sparse_get(input->string_ids, value->object - 1) : BUSTER_CHECK_NONE;
    const uint32_t declared = referenced && value->object < full->object_count && full->object_declarations != NULL ? full->object_declarations[value->object] :
                                                                                                                       BUSTER_CHECK_NONE;
    const uint32_t declaration = declared != BUSTER_CHECK_NONE ? declared : value->object - 1;
    const bool external = referenced && !parameter && string >= input->string_count && declaration < input->token_count &&
                          check_input_linkage(input->declaration_bits, declaration) == 2;
    return !referenced || parameter || external;
}

// The next of `count` controls from `index` that isn't a lifetime's (#177), or `count`.
static uint32_t check_program_wrapper_next(const CheckControl* controls, uint32_t index, uint32_t count)
{
    uint32_t next = index;
    while (next < count && controls[next].kind == CHECK_CONTROL_LIFETIME)
    {
        next += 1;
    }
    return next;
}

// A wrapper's local (#2983, CheckProgramWrapper.plans): `control`, an INITIALIZE, of an automatic object of a type a
// parameter's may be (check_program_wrapper_type) whose plan is one value part, which the expansion binds as it does a
// parameter. Its value's node in *node.
static bool check_program_wrapper_local(const CheckProgram* full, const CheckControl* control, uint32_t* node)
{
    const CheckInput* input = full->input;
    const CheckInitializers* initializers = full->initializers;
    const CheckInitializer* plan = initializers != NULL && control->target < initializers->count ? initializers->plans + control->target : NULL;
    const CheckInitPart* part = plan != NULL && plan->count == 1 ? plan->parts : NULL;
    const bool valid = part != NULL && part->kind == CHECK_INIT_VALUE && part->bit_offset == 0 && part->bit_width == 0 && part->overload_candidate == 0 &&
                       part->node < input->graph.count && control->token < input->token_count && input->objects[control->token] != 0 &&
                       check_program_wrapper_type(full->types, input->declared_types[control->token], false) &&
                       check_program_wrapper_type(full->types, part->conversion.type, false);
    *node = valid ? part->node : 0;
    return valid;
}

// The statements of `body`, a wrapper's (#2983, CheckProgramWrapper), of `count` parameters whose objects `parameters`
// holds, of a result (`void_result` false) or not: with one, its locals (check_program_wrapper_local), written after the
// parameters' objects, then its guards `if (C) return E;`, then `return E;` or the last guard's `else return E;`, and
// its END; without one, `E;` and its END. The lifetimes' controls between them (#177) do nothing here. Writes the
// wrapper's statements' fields, the least and the greatest of their expressions' nodes and the END's token.
static bool check_program_wrapper_statements(const CheckProgram* full, const CheckProgramBody* body, bool void_result, uint32_t* parameters, uint32_t count,
                                             CheckProgramWrapper* wrapper, uint32_t* low, uint32_t* high, uint32_t* closing)
{
    const CheckInput* input = full->input;
    const uint32_t nodes = input->graph.count;
    const CheckControl* controls = full->controls + body->first;
    const uint32_t total = body->count;
    bool valid = true;
    bool returned = false;
    uint32_t index = check_program_wrapper_next(controls, 0, total);
    *low = UINT32_MAX;
    *high = 0;
    while (valid && !returned && index < total)
    {
        const CheckControl* control = controls + index;
        uint32_t node = control->node;
        if (control->kind == CHECK_CONTROL_INITIALIZE && !void_result && wrapper->guard_count == 0 && count + wrapper->local_count < BUSTER_CHECK_WRAPPER_PARAMETERS)
        {
            valid = check_program_wrapper_local(full, control, &node);
            parameters[count + wrapper->local_count] = valid ? input->objects[control->token] : 0;
            wrapper->plans[wrapper->local_count] = control->target;
            wrapper->local_count += 1;
            index = check_program_wrapper_next(controls, index + 1, total);
        }
        else if (control->kind == CHECK_CONTROL_BRANCH_FALSE && !void_result && wrapper->guard_count < BUSTER_CHECK_WRAPPER_GUARDS && node < nodes)
        {
            // `if (C) return E;`: the branch past the return, or past its jump over an `else`'s statement, the last.
            const uint32_t at = check_program_wrapper_next(controls, index + 1, total);
            const CheckControl* taken = at < total ? controls + at : NULL;
            const uint32_t after = taken != NULL ? check_program_wrapper_next(controls, at + 1, total) : total;
            const bool jump = after < total && controls[after].kind == CHECK_CONTROL_JUMP;
            valid = taken != NULL && taken->kind == CHECK_CONTROL_RETURN && taken->target == BUSTER_CHECK_NONE && taken->node < nodes && control->target > at &&
                    control->target <= (jump ? after + 1 : after) && control->target < total;
            wrapper->guards[wrapper->guard_count][0] = node;
            wrapper->guards[wrapper->guard_count][1] = valid ? taken->node : 0;
            wrapper->guard_count += 1;
            *low = valid && taken->node < *low ? taken->node : *low;
            *high = valid && taken->node > *high ? taken->node : *high;
            index = valid ? check_program_wrapper_next(controls, control->target, total) : total;
            // After an `else`, its statement is the last.
            valid = valid && (!jump || (index < total && controls[index].kind == CHECK_CONTROL_RETURN));
        }
        else if ((control->kind == CHECK_CONTROL_RETURN && !void_result) || (control->kind == CHECK_CONTROL_EVALUATE && void_result))
        {
            valid = control->target == BUSTER_CHECK_NONE && node < nodes && (!void_result || total == 2);
            wrapper->node = node;
            returned = true;
            index = check_program_wrapper_next(controls, index + 1, total);
        }
        else
        {
            valid = false;
        }
        *low = valid && node < *low ? node : *low;
        *high = valid && node > *high ? node : *high;
    }
    const bool ended = valid && returned && index < total && controls[index].kind == CHECK_CONTROL_END &&
                       check_program_wrapper_next(controls, index + 1, total) == total;
    *closing = ended ? controls[index].token : 0;
    return ended && body->opening < *closing;
}

// Whether `body`, an always_inline function's inline-only definition, is a wrapper the lowering expands at its direct
// calls (#2983, CheckProgramWrapper): a prototype, not variadic, of at most BUSTER_CHECK_WRAPPER_PARAMETERS parameters,
// each an integer or a pointer, as its result is (or void); and a body of the statements
// check_program_wrapper_statements takes, whose expressions' nodes (their postorder: the nodes from the first one's
// first whose tokens are the body's) are of the operators below alone, read its parameters and locals (never assign,
// increment or take their addresses) and refer to nothing the caller's body can't (check_program_wrapper_value). Writes
// the wrapper and its parameters' objects (0 for an unnamed one), then its locals'.
static bool check_program_wrapper_body(const CheckProgram* full, const CheckProgramBody* body, uint32_t* parameters, CheckProgramWrapper* wrapper)
{
    const CheckInput* input = full->input;
    const CheckGraph* graph = &input->graph;
    const TypeTable* types = full->types;
    const TypeId type = input->declared_types[body->declaration];
    const bool function = type_kind(types, type) == BUSTER_TYPE_KIND_FUNCTION;
    const uint8_t flags = function ? types->types.flags[type_index(type)] : 0;
    uint32_t count = 0;
    const TypeId* parameter_types = function ? type_parameters(types, type, &count) : NULL;
    const TypeId result = function ? type_return(types, type) : 0;
    const bool kr = input->function_flags != NULL && (input->function_flags[body->declaration] & CHECK_INPUT_FUNCTION_KR) != 0;
    bool valid = function && (flags & BUSTER_TYPE_FLAG_PROTOTYPE) != 0 && (flags & BUSTER_TYPE_FLAG_VARIADIC) == 0 && !kr && count <= BUSTER_CHECK_WRAPPER_PARAMETERS &&
                 body->count >= 2 && check_program_wrapper_type(types, result, true);
    for (uint32_t p = 0; valid && p < count; p += 1)
    {
        valid = check_program_wrapper_type(types, parameter_types[p], false);
    }
    *wrapper = (CheckProgramWrapper){ 0 };
    const bool void_result = valid && check_action_kind(types, result) == BUSTER_TYPE_KIND_VOID;
    uint32_t low = 0;
    uint32_t high = 0;
    uint32_t closing = 0;
    valid = valid && check_program_wrapper_statements(full, body, void_result, parameters, count, wrapper, &low, &high, &closing);
    uint32_t parameter = valid ? check_sparse_get(input->parameters, body->opening) : BUSTER_CHECK_NONE;
    for (uint32_t p = 0; valid && p < count; p += 1)
    {
        const bool named = parameter != BUSTER_CHECK_NONE && check_sparse_get(input->parameters, parameter) == p;
        parameters[p] = named ? input->objects[parameter] : 0;
        parameter = named ? check_sparse_get(input->parameter_next, parameter) : parameter;
    }
    const uint32_t declared = valid ? count + wrapper->local_count : 0;
    uint32_t first = valid ? low : 0;
    while (valid && first != 0 && graph->tokens[first - 1] > body->opening && graph->tokens[first - 1] < closing)
    {
        first -= 1;
    }
    const CheckStream* stream = full->stream;
    for (uint32_t n = first; valid && n <= high; n += 1)
    {
        const CheckOp op = graph->ops[n];
        // C's operators that read, convert, select and call; not those that write an object or need the body they are in
        // (a statement expression, va_arg, a variable-length array's). Of the builtins, the object-size and constant
        // queries and glibc's fortified calls (__builtin___memcpy_chk and its kin) alone: the lowering plans the others'
        // helpers and rows for the selected bodies' nodes (an x86 builtin's helper, a math function's).
        const uint32_t x86 = op == CHECK_OP_BUILTIN_X86 ? check_program_builtin_index(stream->x86, stream->x86_count, sizeof(CheckBuiltinX86Effect), n) :
                                                          BUSTER_CHECK_NONE;
        const BuiltinIntrinsicInfo* info = x86 != BUSTER_CHECK_NONE ? stream->x86[x86].info : NULL;
        const bool fortified = info != NULL && cbuiltin_fortify_id(info->name, info->name_length) != CBUILTIN_FORTIFY_COUNT;
        // A local's declaration's store of its value, its plan's part (check_program_wrapper_local), which the expansion
        // lowers alone.
        bool local = false;
        for (uint32_t l = 0; op == CHECK_OP_INITIALIZE && l < wrapper->local_count; l += 1)
        {
            local |= graph->operand0[n] == full->initializers->plans[wrapper->plans[l]].parts->node;
        }
        valid = graph->tokens[n] > body->opening && graph->tokens[n] < closing &&
                (op <= CHECK_OP_ARROW || op == CHECK_OP_CALL || op == CHECK_OP_CONVERT || op == CHECK_OP_CONDITION || op == CHECK_OP_SELECT ||
                 op == CHECK_OP_BUILTIN_QUERY || fortified || local) &&
                op != CHECK_OP_ASSIGN;
        if (valid && op == CHECK_OP_VALUE)
        {
            const CheckValue value = check_stream_value(full->stream, n);
            valid = check_program_wrapper_value(full, &value, parameters, declared);
        }
        else if (valid && op == CHECK_OP_ADDRESS && graph->operand0[n] < graph->count && graph->ops[graph->operand0[n]] == CHECK_OP_VALUE)
        {
            const CheckValue operand = check_stream_value(full->stream, graph->operand0[n]);
            for (uint32_t p = 0; valid && p < declared; p += 1)
            {
                valid = parameters[p] == 0 || parameters[p] != operand.object;
            }
        }
    }
    if (valid)
    {
        wrapper->object = body->object;
        wrapper->first = first;
        wrapper->parameter_count = count;
        // Its parameters' pass_object_size attributes: clang's caller computes such a bound itself (#2983).
        const CheckInputAttributes* attributes = check_input_attributes_at(input, body->declaration);
        for (uint32_t p = 0; attributes != NULL && attributes->object_sizes != NULL && attributes->object_size_count == count && p < count; p += 1)
        {
            wrapper->sizes[p] = attributes->object_sizes[p];
        }
    }
    return valid;
}

// Whether definition `definition` (body `raw` of `full`, of object `object`) may be a wrapper (#2983): its object's only
// definition (`object_definitions`), whose declarations give always_inline and not noinline, inline only (`flags`) or a
// private wrapper of pass_object_size's (check_program_object_size_inline).
static bool check_program_wrapper_candidate(const CheckProgram* full, uint32_t raw, uint32_t object, uint32_t definition, uint32_t flags, const uint32_t* object_definitions)
{
    return raw < full->body_count && object < full->object_count && object_definitions[object] == definition + 1 &&
           full->object_inline[object] == BUSTER_CHECK_PROGRAM_INLINE_ALWAYS &&
           ((flags & BUSTER_C_LOWERING_INLINE_ONLY) != 0 || check_program_object_size_inline(full->input, full->bodies[raw].declaration));
}

// The selection's wrappers (#2983, CheckProgram.wrappers): of the definitions (`order`'s bodies, of `definition_objects`
// and `definition_flags`), the candidates (check_program_wrapper_candidate) whose bodies the lowering may expand
// (check_program_wrapper_body), by object, in `output`, and each one's body in the full program (`bodies`, in `scratch`).
// Called only where a declaration has always_inline. Returns false where there was no room.
static __attribute__((noinline)) bool check_program_select_wrappers(CheckProgram* program, const CheckProgram* full, const uint64_t* order, const uint32_t* definition_objects,
                                                                     const uint32_t* definition_flags, const uint32_t* object_definitions, uint32_t definitions, Arena* output,
                                                                     Arena* scratch, uint32_t** bodies)
{
    uint32_t count = 0;
    for (uint32_t definition = 0; definition < definitions; definition += 1)
    {
        count += check_program_wrapper_candidate(full, (uint32_t)order[definition], definition_objects[definition], definition, definition_flags[definition],
                                                 object_definitions);
    }
    CheckProgramWrapper* wrappers = count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, CheckProgramWrapper, count) : NULL;
    uint32_t* parameters = count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, (uint64_t)count * BUSTER_CHECK_WRAPPER_PARAMETERS) : NULL;
    uint32_t* wrapper_bodies = count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, count) : NULL;
    const bool valid = count == 0 || (wrappers != NULL && parameters != NULL && wrapper_bodies != NULL);
    uint32_t written = 0;
    for (uint32_t definition = 0; valid && count != 0 && definition < definitions; definition += 1)
    {
        const uint32_t raw = (uint32_t)order[definition];
        const uint32_t object = definition_objects[definition];
        CheckProgramWrapper wrapper = { 0 };
        uint32_t* own = parameters + (uint64_t)written * BUSTER_CHECK_WRAPPER_PARAMETERS;
        if (check_program_wrapper_candidate(full, raw, object, definition, definition_flags[definition], object_definitions) &&
            check_program_wrapper_body(full, full->bodies + raw, own, &wrapper))
        {
            // In object order (the definitions are in their declarations' order): an insertion, of a few. Each keeps its
            // parameters' row, written in place.
            uint32_t at = written;
            while (at != 0 && wrappers[at - 1].object > object)
            {
                wrappers[at] = wrappers[at - 1];
                wrapper_bodies[at] = wrapper_bodies[at - 1];
                at -= 1;
            }
            wrapper.parameter_first = written * BUSTER_CHECK_WRAPPER_PARAMETERS;
            wrappers[at] = wrapper;
            wrapper_bodies[at] = raw;
            written += 1;
        }
    }
    program->wrappers = written != 0 ? wrappers : NULL;
    program->wrapper_parameters = written != 0 ? parameters : NULL;
    program->wrapper_count = written;
    *bodies = wrapper_bodies;
    return valid;
}

// The objects a selection's expanded wrappers refer to (#2983): an expansion calls what its wrapper calls, so each
// reference of a wrapper whose object is `needed` (a selected body's reference, or another such wrapper's) is needed as
// a selected body's is. `bodies` holds each wrapper's body in the full program, `reached` a byte each.
static void check_program_wrapper_needed(const CheckProgram* full, const CheckProgram* program, const uint32_t* bodies, uint8_t* needed, uint8_t* reached)
{
    memset(reached, 0, program->wrapper_count);
    bool changed = true;
    while (changed)
    {
        changed = false;
        for (uint32_t w = 0; w < program->wrapper_count; w += 1)
        {
            if (reached[w] == 0 && needed[program->wrappers[w].object] != 0)
            {
                const CheckProgramBody* body = full->bodies + bodies[w];
                reached[w] = 1;
                changed = true;
                for (uint32_t r = 0; r < body->reference_count; r += 1)
                {
                    needed[full->references[body->reference_first + r]] = 1;
                }
            }
        }
    }
}

static bool check_program_select_shared(CheckProgramSelection* result, const CheckProgram* full, const CheckDataPrepared* data, CLoweringMode mode,
                                        bool scalar, bool keep_sectioned, CheckProgramSelectShared* shared, Arena* output, Arena* scratch)
{
    const uint64_t mark = output->length;
    const uint64_t temporary = scratch->length;
    CheckProgramSelection candidate = { .token = BUSTER_CHECK_NONE, .status = CHECK_PROGRAM_INVALID };
    const CheckInput* input = full->input;
    const uint32_t objects = full->object_count;
    const uint64_t definitions64 = (uint64_t)full->body_count + data->count;
    // A reference of each body and each object, and an edge from a body to each of its block-scope statics.
    const uint64_t references64 = (uint64_t)full->reference_count + data->reference_count + data->count;
    bool valid = output != scratch && full->status == CHECK_PROGRAM_OK && data->status == CHECK_DATA_INPUT_OK && input != 0 &&
                 objects == data->object_count && objects == (uint64_t)input->token_count + 1 && definitions64 < UINT32_MAX && references64 < UINT32_MAX &&
                 check_program_bodies_ordered(full);
    const uint32_t definitions = valid ? (uint32_t)definitions64 : 0;
    // Code generation reads CheckProgram.body_eager for target features, an x86 builtin's call (#148), a lock-free
    // query whose answer is its function's emission's (CheckBuiltinAtomicEffect.late_completion), a symbol pragma
    // after an earlier use, a late weak declaration (#1849), a private extern's use, and a late transparent union (#1844).
    // Other units make none. check_program_body_eager reads each selected body's declarations
    // up to its definition, rather than the definitions' flags, which hold the unit's final ones.
    bool late = false;
    for (uint32_t i = 0; full->stream != 0 && i < full->stream->atomic_count; i += 1)
    {
        late |= full->stream->atomics[i].late_completion;
    }
    bool symbol_pragmas = false;
    for (uint32_t i = 0; input != NULL && input->symbol_pragmas != NULL && !symbol_pragmas && i < input->symbol_pragmas->count; i += 1)
    {
        symbol_pragmas = input->symbol_pragmas->records[i].after_use;
    }
    // A unit with a vector wider than 128 bits too, whose direct calls take the AVX calling-convention check (#2367).
    // And a unit with a feature turned off by -mno-sse2, -mno-sse or -mno-80387 (#4744), whose SSE register and
    // long double errors read each function's emission the same way.
    const Preprocessor* fp_pp = full->parser != NULL ? full->parser->preprocessor : NULL;
    bool plain_fp = false;
    for (uint32_t f = 0; fp_pp != NULL && f < fp_pp->options.predefines.feature_count; f += 1)
    {
        const uint32_t feature = fp_pp->options.predefines.features[f] >> 1;
        plain_fp = plain_fp || ((fp_pp->options.predefines.features[f] & 1) == 0 &&
                                (feature == PREDEFINES_FEATURE_SSE || feature == PREDEFINES_FEATURE_SSE2 || feature == PREDEFINES_FEATURE_X87));
    }
    const bool eager_needed = full->attribute_keys != 0 || (full->stream != 0 && full->stream->x86_count != 0) || late || symbol_pragmas || plain_fp ||
                              full->weak_late_count != 0 || (input != NULL && input->private_visibility != NULL) || check_program_abi_late(full, data) ||
                              (full->types != 0 && check_target_feature_abi_unit(full->types));
    const uint32_t reference_capacity = valid ? (uint32_t)references64 : 0;
    uint64_t* order = valid ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, (uint64_t)definitions + 1) : 0;
    uint64_t* sorting = order != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, (uint64_t)definitions + 1) : 0;
    uint32_t* definition_objects = sorting != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)definitions + 1) : 0;
    uint32_t* definition_flags = definition_objects != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)definitions + 1) : 0;
    uint32_t* object_definitions = definition_flags != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, objects) : 0;
    // Each static object's root flags and inline rules, in the order of the data's declared objects (#592), and past them
    // the defaults, an object's that isn't one (a string literal's): no roots, and the inline rule's default.
    uint32_t* roots = object_definitions != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)data->declared_count + 1) : 0;
    uint8_t* inline_rules = roots != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, (uint64_t)data->declared_count + 1) : 0;
    uint8_t* needed = inline_rules != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, objects) : 0;
    uint8_t* body_selected = needed != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, (uint64_t)full->body_count + 1) : 0;
    uint8_t* data_selected = body_selected != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, (uint64_t)data->count + 1) : 0;
    uint32_t* body_map = data_selected != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)full->body_count + 1) : 0;
    uint32_t* sources = body_map != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)reference_capacity + 1) : 0;
    uint32_t* targets = sources != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)reference_capacity + 1) : 0;
    uint32_t* kinds = targets != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)reference_capacity + 1) : 0;
    // Each static object's place among the data's declared ones, at the object (check_program_declared_at).
    uint32_t* declared_at = kinds != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, objects) : 0;
    // The inline-only always_inline functions whose direct calls the lowering expands (#2983), only in a unit with
    // always_inline (CheckProgram.object_inline): their table, and each one's body in the full program.
    CheckProgram wrapped = { 0 };
    uint32_t* wrapper_bodies = NULL;
    if (valid)
    {
        candidate.status = CHECK_PROGRAM_RESOURCE;
    }
    valid &= declared_at != 0;
    uint32_t edges = 0;
    uint32_t body_references = 0;
    uint32_t data_references = 0;
    CLowering plan = { 0 };
    // Whether this selection listed the bounded objects (check_program_select_bounds), which a shared one keeps once it
    // stands.
    bool bounds_made = false;
    uint32_t* made_bounded = NULL;
    String8* made_bounded_names = NULL;
    uint32_t made_bounded_count = 0;
    if (valid)
    {
        memset(object_definitions, 0, (uint64_t)objects * sizeof(uint32_t));
        memset(roots, 0, ((uint64_t)data->declared_count + 1) * sizeof(uint32_t));
        memset(inline_rules, 1, (uint64_t)data->declared_count + 1);
        memset(needed, 0, objects);
        check_program_declared_fill(data, objects, declared_at);
        memset(body_selected, 0, (uint64_t)full->body_count + 1);
        memset(data_selected, 0, (uint64_t)data->count + 1);
        memset(body_map, 0xff, ((uint64_t)full->body_count + 1) * sizeof(uint32_t));
        // The static declarations, which check_data_prepare found (#592): of all the tokens that declare, the only ones whose
        // attributes and spellings make an object a root or an inline-only function. Both they and the declared objects
        // are in object order, so each declaration's object is found by stepping through the objects.
        // A shared selection's roots and inline rules where an earlier selection made them (CheckProgramSelectShared), or
        // this one's from the declarations; a block-scope static's roots apart, listed to add below.
        const bool sharing = shared != NULL && shared->declared_count == data->declared_count && shared->declaration_count == data->declaration_count;
        const bool reuse = sharing && shared->ready;
        uint32_t* static_tokens = sharing ? shared->static_tokens : BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)data->declaration_count + 1);
        uint32_t* static_groups = sharing ? shared->static_groups : BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)data->declaration_count + 1);
        uint32_t* static_roots = sharing ? shared->static_roots : BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)data->declaration_count + 1);
        uint32_t static_count = reuse ? shared->static_count : 0;
        valid = static_tokens != NULL && static_groups != NULL && static_roots != NULL;
        if (valid && reuse)
        {
            memcpy(roots, shared->roots, ((uint64_t)data->declared_count + 1) * sizeof(uint32_t));
            memcpy(inline_rules, shared->inline_rules, (uint64_t)data->declared_count + 1);
        }
        uint32_t group = 0;
        for (uint32_t d = 0; valid && !reuse && d < data->declaration_count; d += 1)

        {
            const uint32_t token = (uint32_t)data->declaration_keys[d];
            const uint32_t object = (uint32_t)(data->declaration_keys[d] >> 32);
            while (group < data->declared_count && data->declared_objects[group] < object)
            {
                group += 1;
            }
            const bool function = input->declaration_kinds[token] == C_BINDING_FUNCTION;
            bool gnu_inline = false;
            // A block-scope static that no emitted code declares is no root, `used` as it may be: clang emits it only
            // where it emits its declaration's statement (#1108). Its roots are listed, and added below where it is.
            const bool block_static = !function && check_input_linkage(input->declaration_bits, token) == 0 &&
                                      check_sparse_get(input->declaration_bodies, token) != BUSTER_CHECK_NONE;
            const uint32_t attribute_roots = check_program_attribute_roots(check_input_attributes_at(input, token), function, &gnu_inline);
            roots[group] |= block_static ? 0 : attribute_roots;
            static_tokens[static_count] = token;
            static_groups[static_count] = group;
            static_roots[static_count] = attribute_roots;
            static_count += block_static && attribute_roots != 0 ? 1 : 0;
            inline_rules[group] |= gnu_inline ? 2 : 0;
            const uint8_t spelling = function && input->function_flags != 0 ? input->function_flags[token] : 0;
            // Any plain inline declaration gives GNU inline's body external linkage, even if the definition itself
            // spells extern inline. Clang applies this rule to declarations both before and after the definition.
            inline_rules[group] |= function && (spelling & (CHECK_INPUT_FUNCTION_INLINE | CHECK_INPUT_FUNCTION_EXTERN)) == CHECK_INPUT_FUNCTION_INLINE ? 4 : 0;
            if (function && check_sparse_get(input->declaration_bodies, token) == BUSTER_CHECK_NONE)
            {
                if ((spelling & CHECK_INPUT_FUNCTION_INLINE) == 0 || (spelling & CHECK_INPUT_FUNCTION_EXTERN) != 0)
                {
                    inline_rules[group] &= (uint8_t)~1u;
                }
            }
        }
        if (valid && !reuse && sharing)
        {
            memcpy(shared->roots, roots, ((uint64_t)data->declared_count + 1) * sizeof(uint32_t));
            memcpy(shared->inline_rules, inline_rules, (uint64_t)data->declared_count + 1);
            shared->static_count = static_count;
            shared->ready = true;
        }
        // The block-scope statics' roots, where code that clang emits declares them.
        for (uint32_t i = 0; valid && i < static_count; i += 1)
        {
            roots[static_groups[i]] |= check_program_token_emitted(full, static_tokens[i]) ? static_roots[i] : 0;
        }
        for (uint32_t body = 0; body < full->body_count; body += 1)
        {
            const CheckProgramBody* function = full->bodies + body;
            order[body] = ((uint64_t)function->declaration << 32) | body;
        }
        for (uint32_t object = 0; object < data->count; object += 1)
        {
            order[full->body_count + object] = ((uint64_t)data->objects[object].token << 32) | (full->body_count + object);
        }
        order = c_bindings_sort(order, sorting, definitions, UINT32_MAX);
        for (uint32_t definition = 0; valid && definition < definitions; definition += 1)
        {
            const uint32_t raw = (uint32_t)order[definition];
            const bool function = raw < full->body_count;
            const uint32_t object = function ? full->bodies[raw].object : data->objects[raw - full->body_count].object;
            valid = object != 0 && object < objects;
            if (valid)
            {
                // The definition's object among the static objects, or past them (check_data_declared_index's answer).
                const uint32_t declared = check_program_declared_at(data, declared_at, object);
                uint32_t flags = (function ? BUSTER_C_LOWERING_FUNCTION : BUSTER_C_LOWERING_OBJECT) | roots[declared];
                // An object made only for what references it (CheckDataObject.optional: a constant CFString's record, #148).
                flags |= !function && data->objects[raw - full->body_count].optional ? BUSTER_C_LOWERING_OPTIONAL : 0;
                const uint32_t declaration = full->object_declarations[object];
                if (declaration != BUSTER_CHECK_NONE && check_input_linkage(input->declaration_bits, declaration) == 2 &&
                    !check_program_object_size_inline(input, declaration))
                {
                    bool inline_only = false;
                    if (function)
                    {
                        const uint32_t body_declaration = full->bodies[raw].declaration;
                        const uint8_t spelling = input->function_flags != 0 ? input->function_flags[body_declaration] : 0;
                        const Preprocessor* pp = full->parser->preprocessor;
                        const bool gnu = (inline_rules[declared] & 2) != 0 ||
                                         (pp != NULL && predefines_gnu_inline(&pp->options.predefines, pp->options.language));
                        inline_only = gnu ? (spelling & (CHECK_INPUT_FUNCTION_INLINE | CHECK_INPUT_FUNCTION_EXTERN)) ==
                                                (CHECK_INPUT_FUNCTION_INLINE | CHECK_INPUT_FUNCTION_EXTERN) && (inline_rules[declared] & 4) == 0 :
                                      (inline_rules[declared] & 1) != 0;
                    }
                    flags |= inline_only ? BUSTER_C_LOWERING_INLINE_ONLY : BUSTER_C_LOWERING_EXTERNAL;
                }
                // GNU89's extern inline definition followed by an ordinary definition: the ordinary one is the
                // object's external definition; the inline one stays an inline definition. Clang accepts this shape
                // (and keeps an extern inline body that a later plain inline declaration made external). Any other
                // repeat is the checker's redefinition, which it has already refused.
                const uint32_t previous = object_definitions[object];
                if (previous == 0)
                {
                    object_definitions[object] = definition + 1;
                }
                else if ((definition_flags[previous - 1] & BUSTER_C_LOWERING_INLINE_ONLY) != 0)
                {
                    if ((flags & BUSTER_C_LOWERING_INLINE_ONLY) == 0)
                    {
                        object_definitions[object] = definition + 1;
                    }
                }
                else if ((flags & BUSTER_C_LOWERING_INLINE_ONLY) == 0)
                {
                    const uint32_t previous_raw = (uint32_t)order[previous - 1];
                    const uint32_t previous_declaration = previous_raw < full->body_count ? full->bodies[previous_raw].declaration : BUSTER_CHECK_NONE;
                    const uint8_t previous_spelling = previous_declaration < input->token_count && input->function_flags != 0 ? input->function_flags[previous_declaration] : 0;
                    const bool previous_extern_inline = previous_raw < full->body_count &&
                        (previous_spelling & (CHECK_INPUT_FUNCTION_INLINE | CHECK_INPUT_FUNCTION_EXTERN)) ==
                            (CHECK_INPUT_FUNCTION_INLINE | CHECK_INPUT_FUNCTION_EXTERN);
                    if (previous_extern_inline)
                    {
                        flags = (flags & ~BUSTER_C_LOWERING_EXTERNAL) | BUSTER_C_LOWERING_INLINE_ONLY;
                    }
                    else
                    {
                        valid = false;
                    }
                }
                else
                {
                    valid = false;
                }
                if (valid)
                {
                    definition_objects[definition] = object;
                    definition_flags[definition] = flags;
                }
            }
        }
        valid = valid && (full->object_inline == NULL ||
                          check_program_select_wrappers(&wrapped, full, order, definition_objects, definition_flags, object_definitions, definitions, output, scratch,
                                                        &wrapper_bodies));
        // An alias's or ifunc's base (#147): clang emits every alias and ifunc, and so the definition its symbol is at,
        // unless the definition is inline only, which the planner keeps (BUSTER_C_LOWERING_ALIAS_TARGET).
        for (uint32_t k = 0; valid && k < full->alias_count; k += 1)
        {
            const CheckProgramAlias* alias = full->aliases + k;
            const uint32_t definition = alias->kind != CHECK_PROGRAM_WEAKREF && alias->base != 0 && alias->base < objects ? object_definitions[alias->base] : 0;
            if (definition != 0)
            {
                definition_flags[definition - 1] |= BUSTER_C_LOWERING_ALIAS_TARGET;
            }
        }
        // `#pragma weak A = T`'s T whose A the unit never declares (#1849, CheckInputSymbolPragma.alias_target): the alias
        // check_program_define_pragma_aliases makes is at its definition, as an alias attribute's is at its base's.
        const CheckInputSymbolPragmas* weak_aliases = input->symbol_pragmas;
        for (uint32_t i = 0; valid && weak_aliases != NULL && i < weak_aliases->count; i += 1)
        {
            const uint32_t target = weak_aliases->records[i].alias_target;
            const uint32_t object = target < input->token_count ? input->objects[target] : 0;
            const uint32_t definition = object != 0 && object < objects ? object_definitions[object] : 0;
            if (definition != 0)
            {
                definition_flags[definition - 1] |= BUSTER_C_LOWERING_ALIAS_TARGET;
            }
        }
        // A static function multiversioned by target strings whose resolver the unit emits (#1838): clang emits each
        // version, which the resolver reaches though no reference names its object (references reach R).
        for (uint32_t g = 0; valid && g < full->target_group_count; g += 1)
        {
            const CheckProgramTargetGroup* group = full->target_groups + g;
            for (uint32_t m = 0; group->resolved && group->internal && m <= group->version_count; m += 1)
            {
                const uint32_t object = m < group->version_count ? full->target_versions[group->version_first + m].object : group->clones;
                const uint32_t definition = object != 0 && object < objects ? object_definitions[object] : 0;
                if (definition != 0)
                {
                    definition_flags[definition - 1] |= BUSTER_C_LOWERING_USED;
                }
            }
        }
        candidate.status = valid ? CHECK_PROGRAM_RESOURCE : CHECK_PROGRAM_INVALID;
        // The block-scope statics' bodies, asked in the definitions' token order (check_program_token_body_next).
        CheckProgramBodyCursor static_bodies = { 0 };
        for (uint32_t definition = 0; valid && definition < definitions; definition += 1)
        {
            const uint32_t raw = (uint32_t)order[definition];
            const bool function = raw < full->body_count;
            const uint32_t first = function ? full->bodies[raw].reference_first : data->reference_offsets[raw - full->body_count];
            const uint32_t count = function ? full->bodies[raw].reference_count : data->reference_counts[raw - full->body_count];
            const uint32_t* references = function ? full->references : data->references;
            const uint32_t limit = function ? full->reference_count : data->reference_count;
            valid = first <= limit && count <= limit - first;
            for (uint32_t reference = 0; valid && reference < count; reference += 1)
            {
                // A weakref's reference is its target's (#147), and an asm label's another object's of its name (#1979),
                // whose definition it reaches if the unit has one.
                const uint32_t referenced = references[first + reference];
                const uint32_t object = (full->alias_count != 0 || full->label_merge_count != 0) && referenced < objects ? check_program_alias_redirect(full, referenced) : referenced;
                valid = object != 0 && object < objects && edges < reference_capacity;
                if (valid)
                {
                    // An address of a label (GNU C's &&label, its object the label's token plus one) is its function's:
                    // the function's code defines the label's symbol.
                    const uint32_t label = object - 1;
                    const uint32_t owner = full->parser->tree.roles[label] == PARSE_ROLE_LABEL ? check_program_token_body(full, label) : 0;
                    const uint32_t target = object_definitions[owner != 0 ? full->bodies[owner - 1].object : object];
                    sources[edges] = definition;
                    targets[edges] = target != 0 ? target - 1 : BUSTER_C_LOWERING_NONE;
                    kinds[edges++] = target != 0 ? C_LOWERING_REFERENCE_EVALUATED : C_LOWERING_REFERENCE_EXTERNAL;
                }
            }
            // A block-scope static (declared in a body, without linkage, not a compound literal), from its body, unless
            // no emitted code declares it: clang emits it where it emits its declaration's statement (#1108).
            const uint32_t object = function ? 0 : data->objects[raw - full->body_count].object;
            const uint32_t declaration = object != 0 ? full->object_declarations[object] : BUSTER_CHECK_NONE;
            const uint32_t body = declaration < input->token_count && check_sparse_get(input->declaration_bodies, declaration) != BUSTER_CHECK_NONE &&
                                  check_input_linkage(input->declaration_bits, declaration) == 0 &&
                                  !check_input_bit(input->declaration_bits, declaration, BUSTER_CHECK_BITS_COMPOUND) && check_program_token_emitted(full, declaration) ?
                                  check_program_token_body_next(full, declaration, &static_bodies) : 0;
            if (valid && body != 0)
            {
                const uint32_t source = object_definitions[full->bodies[body - 1].object];
                valid = source != 0 && edges < reference_capacity;
                if (valid)
                {
                    sources[edges] = source - 1;
                    targets[edges] = definition;
                    kinds[edges++] = C_LOWERING_REFERENCE_EVALUATED;
                }
            }
        }
        const CLoweringInput graph = { .definition_count = definitions, .reference_count = edges, .definition_flags = definition_flags,
                                      .reference_source = sources, .reference_target = targets, .reference_kind = kinds };
        candidate.status = valid ? CHECK_PROGRAM_RESOURCE : CHECK_PROGRAM_INVALID;
        valid = valid && c_lowering_prepare(scratch, graph, &plan) == C_LOWERING_OK;
        valid = valid && c_lowering_vector(&plan, mode) == C_LOWERING_OK;
        // An input section a __start_ or __stop_ reference bounds needs all of its members (#1122): the reference
        // names the section, not a member, so no edge reaches the members nothing else does, as GNU ld's and lld's
        // still place them. After each reachability pass the needed objects' bound names root their sections'
        // members, to a fixpoint; a kept unit's placements are all rooted instead, since a bound of another unit's
        // may name them. An object's bound name is its linkage name: an asm label from any of its declarations, as
        // check_program_emit names its symbol, or else its identifier. Each object's section is found once, before the
        // fixpoint; each pass lists the needed objects' sections, few, which each placement compares.
        const CheckInputSections* sections = input->sections;
        const Preprocessor* pp = full->parser->preprocessor;
        bool grow = valid && mode == C_LOWERING_REACHABLE && pp != 0 && sections != 0 && sections->placement_count != 0;
        // The objects whose linkage names bound a section (check_program_select_bounds): a shared selection's where an
        // earlier one listed them.
        const bool bounds = grow && !keep_sectioned;
        const bool bounds_shared = bounds && shared != NULL && shared->bounds_ready && shared->bound_objects == objects;
        uint32_t* bounded = bounds_shared ? shared->bounded : NULL;
        String8* bounded_names = bounds_shared ? shared->bounded_names : NULL;
        uint32_t bounded_count = bounds_shared ? shared->bounded_count : 0;
        if (bounds && !bounds_shared)
        {
            bounded_count = check_program_select_bounds(full, objects, scalar, &bounded, &bounded_names, output, scratch);
            valid = valid && bounded_count != UINT32_MAX;
            made_bounded = bounded;
            made_bounded_names = bounded_names;
            made_bounded_count = bounded_count;
        }
        bounds_made = bounds && !bounds_shared && valid;
        String8* needed_bounds = bounds && valid ? BUSTER_ARENA_PUSH_ARRAY(scratch, String8, (uint64_t)bounded_count + 1) : 0;
        valid = valid && (!bounds || needed_bounds != 0);
        while (valid && grow)
        {
            grow = false;
            memset(needed, 0, objects);
            for (uint32_t selected = 0; selected < plan.selected_count; selected += 1)
            {
                const uint32_t definition = plan.selected[selected];
                const uint32_t raw = (uint32_t)order[definition];
                needed[definition_objects[definition]] = 1;
                const uint32_t first = raw < full->body_count ? full->bodies[raw].reference_first : data->reference_offsets[raw - full->body_count];
                const uint32_t count = raw < full->body_count ? full->bodies[raw].reference_count : data->reference_counts[raw - full->body_count];
                const uint32_t* references = raw < full->body_count ? full->references : data->references;
                for (uint32_t reference = 0; reference < count; reference += 1)
                {
                    needed[references[first + reference]] = 1;
                }
            }
            uint32_t bound_count = 0;
            for (uint32_t i = 0; needed_bounds != 0 && i < bounded_count; i += 1)
            {
                needed_bounds[bound_count] = bounded_names[i];
                bound_count += needed[bounded[i]] != 0 ? 1 : 0;
            }
            for (uint32_t p = 0; p < sections->placement_count; p += 1)
            {
                const String8 section = sections->placements[p].name;
                bool bound = keep_sectioned;
                for (uint32_t b = 0; !bound && b < bound_count; b += 1)
                {
                    const String8 suffix = needed_bounds[b];
                    bound = suffix.length == section.length && memcmp(suffix.pointer, section.pointer, section.length) == 0;
                }
                const uint32_t member = bound ? input->objects[sections->placements[p].token] : 0;
                const uint32_t definition = member < objects ? object_definitions[member] : 0;
                if (definition != 0 && (plan.definition_flags[definition - 1] & BUSTER_C_LOWERING_USED) == 0)
                {
                    plan.definition_flags[definition - 1] |= BUSTER_C_LOWERING_USED;
                    grow = true;
                }
            }
            valid = !grow || c_lowering_vector(&plan, mode) == C_LOWERING_OK;
        }
        if (valid)
        {
            for (uint32_t selected = 0; selected < plan.selected_count; selected += 1)
            {
                const uint32_t definition = plan.selected[selected];
                const uint32_t raw = (uint32_t)order[definition];
                needed[definition_objects[definition]] = 1;
                if (raw < full->body_count)
                {
                    body_selected[raw] = 1;
                    candidate.selected_functions += 1;
                    body_references += full->bodies[raw].reference_count;
                }
                else
                {
                    // An alias variable's tentative definitions after the alias (#1849) define no storage of its own:
                    // clang takes them as the alias's declarations, whose symbol is at its aliasee's definition.
                    const uint32_t object = definition_objects[definition];
                    const uint32_t entry = full->alias_count != 0 ? check_program_alias_of(full->aliases, full->alias_count, object) : 0;
                    // So does a tentative definition of an object an asm label makes another's symbol (#1979), whose
                    // storage is that one's.
                    const bool aliased = (entry != 0 && full->aliases[entry - 1].kind == CHECK_PROGRAM_ALIAS) ||
                                         (full->label_merge_count != 0 && check_program_label_redirect(full, object) != object);
                    data_selected[raw - full->body_count] = aliased ? 0 : 1;
                    candidate.selected_objects += aliased ? 0 : 1;
                    data_references += aliased ? 0 : data->reference_counts[raw - full->body_count];
                }
            }
        }
    }
    // target_clones' bodies' copies (#1838, check_program_target_copies), each after its body: one for each of the group's
    // options that has its own.
    uint32_t copies = 0;
    for (uint32_t g = 0; valid && full->clone_copied != NULL && g < full->target_group_count; g += 1)
    {
        const CheckProgramTargetGroup* group = full->target_groups + g;
        for (uint32_t body = 0; group->copies && body < full->body_count; body += 1)
        {
            for (uint32_t o = 0; body_selected[body] && full->bodies[body].object == group->clones && o < group->option_count; o += 1)
            {
                copies += full->clone_copied[group->clone_first + o];
            }
        }
    }
    candidate.selected_functions += copies;
    if (valid)
    {
        candidate.program = *full;
        candidate.program.private_reference_visibility = NULL;
        candidate.data = *data;
        candidate.program.wrappers = wrapped.wrappers;
        candidate.program.wrapper_parameters = wrapped.wrapper_parameters;
        candidate.program.wrapper_count = wrapped.wrapper_count;
        candidate.program.body_count = candidate.selected_functions;
        candidate.program.reference_count = body_references;
        candidate.program.builtin_count = 0;
        candidate.program.symbol_count = 0;
        candidate.data.count = candidate.selected_objects;
        candidate.data.reference_count = data_references;
        candidate.program.bodies = candidate.selected_functions != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, CheckProgramBody, candidate.selected_functions) : 0;
        // Each selected body's instruction set, as its body is the full program's: the targets themselves are shared.
        const bool targeted = full->body_targets != 0 && candidate.selected_functions != 0;
        candidate.program.body_targets = targeted ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, candidate.selected_functions) : 0;
        candidate.program.body_eager = eager_needed && candidate.selected_functions != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint8_t, candidate.selected_functions) : 0;
        candidate.program.body_options = copies != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, candidate.selected_functions) : 0;
        candidate.program.references = body_references != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, body_references) : 0;
        candidate.program.regions = full->region_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, CheckProgramRegion, full->region_count) : 0;
        candidate.data.objects = candidate.selected_objects != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, CheckDataObject, candidate.selected_objects) : 0;
        candidate.data.reference_offsets = candidate.selected_objects != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, candidate.selected_objects) : 0;
        candidate.data.reference_counts = candidate.selected_objects != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, candidate.selected_objects) : 0;
        candidate.data.references = data_references != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, data_references) : 0;
        candidate.program.object_symbols = BUSTER_ARENA_PUSH_ARRAY(output, SymbolId, objects);
        valid = (candidate.selected_functions == 0 || (candidate.program.bodies != 0 && (!eager_needed || candidate.program.body_eager != 0))) &&
                (!targeted || candidate.program.body_targets != 0) && (copies == 0 || candidate.program.body_options != 0) &&
                (body_references == 0 || candidate.program.references != 0) &&
                (full->region_count == 0 || candidate.program.regions != 0) && candidate.program.object_symbols != 0 &&
                (candidate.selected_objects == 0 || (candidate.data.objects != 0 && candidate.data.reference_offsets != 0 && candidate.data.reference_counts != 0)) &&
                (data_references == 0 || candidate.data.references != 0);
    }
    if (valid)
    {
        uint32_t bodies = 0;
        uint32_t references = 0;
        for (uint32_t body = 0; body < full->body_count; body += 1)
        {
            if (body_selected[body])
            {
                const CheckProgramBody* source = full->bodies + body;
                body_map[body] = bodies;
                if (candidate.program.body_targets != 0)
                {
                    candidate.program.body_targets[bodies] = full->body_targets[body];
                }
                if (candidate.program.body_eager != 0)
                {
                    // (Each body's answer once, where two selections share it.)
                    const bool known = shared != NULL && body < shared->body_count && shared->eager[body] != 0;
                    candidate.program.body_eager[bodies] = known ? shared->eager[body] - 1 : check_program_body_eager(full, data, source);
                    if (shared != NULL && body < shared->body_count)
                    {
                        shared->eager[body] = (uint8_t)(candidate.program.body_eager[bodies] + 1);
                    }
                }
                candidate.program.bodies[bodies] = *source;
                candidate.program.bodies[bodies].reference_first = references;
                if (candidate.program.body_options != 0)
                {
                    candidate.program.body_options[bodies] = 0;
                }
                bodies += 1;
                for (uint32_t r = 0; r < source->reference_count; r += 1)
                {
                    const uint32_t object = full->references[source->reference_first + r];
                    candidate.program.references[references++] = object;
                    needed[object] = 1;
                }
                // Its copies, as target_clones' versions (#1838): the same body, of each version's instruction set and
                // references.
                for (uint32_t g = 0; copies != 0 && g < full->target_group_count; g += 1)
                {
                    const CheckProgramTargetGroup* group = full->target_groups + g;
                    for (uint32_t o = 0; group->copies && group->clones == source->object && o < group->option_count; o += 1)
                    {
                        if (full->clone_copied[group->clone_first + o] != 0)
                        {
                            candidate.program.bodies[bodies] = candidate.program.bodies[body_map[body]];
                            candidate.program.body_options[bodies] = o;
                            if (candidate.program.body_targets != 0)
                            {
                                candidate.program.body_targets[bodies] = full->clone_targets[group->clone_first + o];
                            }
                            if (candidate.program.body_eager != 0)
                            {
                                candidate.program.body_eager[bodies] = candidate.program.body_eager[body_map[body]];
                            }
                            bodies += 1;
                        }
                    }
                }
            }
        }
        for (uint32_t region = 0; region < full->region_count; region += 1)
        {
            candidate.program.regions[region] = full->regions[region];
            const uint32_t body = full->regions[region].body;
            candidate.program.regions[region].body = body < full->body_count ? body_map[body] : BUSTER_CHECK_NONE;
        }
        uint32_t written = 0;
        references = 0;
        for (uint32_t record = 0; record < data->count; record += 1)
        {
            if (data_selected[record])
            {
                candidate.data.objects[written] = data->objects[record];
                candidate.data.reference_offsets[written] = references;
                candidate.data.reference_counts[written++] = data->reference_counts[record];
                for (uint32_t r = 0; r < data->reference_counts[record]; r += 1)
                {
                    const uint32_t object = data->references[data->reference_offsets[record] + r];
                    candidate.data.references[references++] = object;
                    needed[object] = 1;
                }
            }
        }
        for (uint32_t builtin = 0; builtin < full->builtin_count; builtin += 1)
        {
            const uint32_t node = full->builtin_nodes[builtin];
            const uint32_t body = check_program_token_body(full, input->graph.tokens[node]);
            candidate.program.builtin_count += body != 0 && body_selected[body - 1];
        }
        candidate.program.builtin_nodes = candidate.program.builtin_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, candidate.program.builtin_count) : 0;
        valid = candidate.program.builtin_count == 0 || candidate.program.builtin_nodes != 0;
        uint32_t builtins = 0;
        for (uint32_t builtin = 0; valid && builtin < full->builtin_count; builtin += 1)
        {
            const uint32_t node = full->builtin_nodes[builtin];
            const uint32_t body = check_program_token_body(full, input->graph.tokens[node]);
            if (body != 0 && body_selected[body - 1])
            {
                candidate.program.builtin_nodes[builtins++] = node;
            }
        }
        // What the wrappers whose calls the selection's code expands refer to (#2983).
        uint8_t* reached = valid && candidate.program.wrapper_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, candidate.program.wrapper_count) : NULL;
        valid = valid && (candidate.program.wrapper_count == 0 || reached != NULL);
        if (reached != NULL)
        {
            check_program_wrapper_needed(full, &candidate.program, wrapper_bodies, needed, reached);
        }
        memset(candidate.program.object_symbols, 0, (uint64_t)objects * sizeof(SymbolId));
        // GNU's aliases and ifuncs (#147) are needed, as clang emits each; this selection's states of the entries are its
        // own: whether a weakref's target is referenced through weakrefs alone (check_program_alias_number), and whether
        // an alias's or ifunc's definition is emitted.
        candidate.program.alias_states = valid && full->alias_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint8_t, full->alias_count) : 0;
        valid = valid && (full->alias_count == 0 || candidate.program.alias_states != 0);
        for (uint32_t k = 0; valid && k < full->alias_count; k += 1)
        {
            const CheckProgramAlias* alias = full->aliases + k;
            const uint32_t definition = alias->base != 0 && alias->base < objects ? object_definitions[alias->base] : 0;
            const uint32_t raw = definition != 0 ? (uint32_t)order[definition - 1] : 0;
            const bool emitted = definition != 0 && (raw < full->body_count ? body_selected[raw] : data_selected[raw - full->body_count]);
            candidate.program.alias_states[k] = alias->kind != CHECK_PROGRAM_WEAKREF && alias->base != 0 && !emitted ? BUSTER_CHECK_PROGRAM_ALIAS_UNEMITTED : 0;
            // An alias whose thread-local storage isn't its definition's (#1849): whether the selection's code refers to it.
            bool referenced = false;
            for (uint32_t r = 0; alias->error == CHECK_PROGRAM_ALIAS_THREAD_LOCAL && !referenced && r < candidate.program.reference_count; r += 1)
            {
                referenced = candidate.program.references[r] == alias->object;
            }
            for (uint32_t r = 0; alias->error == CHECK_PROGRAM_ALIAS_THREAD_LOCAL && !referenced && r < candidate.data.reference_count; r += 1)
            {
                referenced = candidate.data.references[r] == alias->object;
            }
            candidate.program.alias_states[k] |= referenced ? BUSTER_CHECK_PROGRAM_ALIAS_REFERENCED : 0;
            needed[alias->object] |= alias->kind != CHECK_PROGRAM_WEAKREF;
        }
        valid = valid && check_program_alias_number(&candidate.program, needed, candidate.program.alias_states, output);
        valid = valid && (!symbol_pragmas || check_program_symbol_pragmas(&candidate.program, &candidate.data, output, scratch));
    }
    // Late weak declarations' bindings (#1849), of the selection that stands.
    valid = valid && (full->weak_late_count == 0 || check_program_weak_bindings(&candidate.program, &candidate.data, output, scratch));
    valid = valid && ((full->controls == NULL && full->body_count != 0) || input->private_visibility == NULL ||
                      check_program_private_references(&candidate.program, &candidate.data, output, scratch));
    // A provisional selection precedes the controls. The completed program makes these columns once and the exact
    // selection shares them; this fallback serves an already-complete program made without prepared static data.
    valid = valid && (full->controls == NULL || check_program_abi_emission(&candidate.program, &candidate.data, output, scratch));
    if (valid)
    {
        candidate.defined_functions = full->body_count;
        candidate.defined_objects = data->count;
        if (bounds_made && shared != NULL)
        {
            shared->bounded = made_bounded;
            shared->bounded_names = made_bounded_names;
            shared->bounded_count = made_bounded_count;
            shared->bound_objects = objects;
            shared->bounds_ready = true;
        }
        candidate.statistics = plan.statistics;
        candidate.status = CHECK_PROGRAM_OK;
        candidate.program.output_bytes = output->length - mark;
        candidate.data.capacity.atoms = candidate.data.count;
        candidate.data.capacity.fixups = candidate.data.reference_count;
        candidate.data.capacity.wide_addends = candidate.data.reference_count;
        *result = candidate;
    }
    else
    {
        arena_pop_to(output, mark);
        *result = (CheckProgramSelection){ .status = candidate.status, .token = candidate.token };
    }
    arena_pop_to(scratch, temporary);
    return valid;
}

// check_program_select_shared alone: a selection that shares nothing with another.
static bool check_program_select_mode(CheckProgramSelection* result, const CheckProgram* full, const CheckDataPrepared* data, CLoweringMode mode,
                                      bool scalar, bool keep_sectioned, Arena* output, Arena* scratch)
{
    return check_program_select_shared(result, full, data, mode, scalar, keep_sectioned, NULL, output, scratch);
}

// The definitions reachable from the unit's roots: what -c and the direct path lower.
static bool check_program_select(CheckProgramSelection* result, const CheckProgram* full, const CheckDataPrepared* data, bool scalar,
                                 Arena* output, Arena* scratch)
{
    return check_program_select_mode(result, full, data, C_LOWERING_REACHABLE, BUSTER_SCALAR_PATH(scalar), false, output, scratch);
}

#endif
