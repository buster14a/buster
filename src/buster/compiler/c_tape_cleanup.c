// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's cleanup attribute (#3817): `int a __attribute__((cleanup(f)));` calls f(&a) wherever a's scope is
// left, the latest variable's first. Included by c_tape_cc.c.
//
// Nothing here runs for a unit without the attribute. Its name is read by tape_cc_attributes's switch, its variable is
// met on the rare side of a local's attribute test (tape_cc_declaration), and while a cleanup is in scope the
// statement loop's test of .text's room (TapeCC.statement_limit) sends every statement here first:
//   - a block's `}` calls the cleanups of the variables declared in it,
//   - `return` places its value, keeps it in the frame across the calls of every cleanup in scope, and returns,
//   - `break` and `continue` call those of the variables inside the loop or switch they leave,
//   - a label, a case inside the variable's scope and a goto leave the path (clang refuses a jump into a cleanup's
//     scope; one out of it is the full pipeline's to make), but an asm goto whose labels stay inside the scope is
//     the path's: its edge records the cleanups in scope (tape_cc_asm_cleanup_edge), and the label's definition
//     takes the unit only where every recorded cleanup is still in scope there and none begun since is jumped
//     into (tape_cc_cleanup_edges; clang refuses an asm goto out of or into a cleanup's scope, #4247).
// The function a cleanup calls is bound where the attribute is read, as clang looks its name up there, and the call is
// an ordinary call of it (tape_cc_call), its result dropped.
//
// A declaration's specifiers' cleanup is each of its variables' (`__attribute__((cleanup(f))) int a, b;`).
//
// What clang says about the attribute leaves the path: an argument that isn't a function's name, a function that
// doesn't take one parameter, a parameter the variable's address isn't compatible with (clang's error, and with it
// -Walign-mismatch), two cleanups on one declaration, one on anything but a block's automatic variable
// (-Wignored-attributes: a function's or an extern's in a block at its declaration, tape_cc_global_symbol, and any
// other at the unit's end, tape_cc_cleanups_end). The path also leaves the shapes it doesn't make: an over-aligned
// variable's cleanup, a for statement's first clause's, a return of a record, a vector or a long double past one.

#ifndef BUSTER_C_TAPE_CLEANUP_C
#define BUSTER_C_TAPE_CLEANUP_C

#define BUSTER_TAPE_CLEANUPS_MAX 64u

typedef struct TapeCleanup TapeCleanup;
struct TapeCleanup
{
    TapeValue variable;        // the variable's binding
    TapeValue function;        // the function's, where the attribute named it
    uint32_t control;          // the block's control the variable is declared in
    uint32_t name;             // the variable's identifier
    uint32_t parameter;        // the function's parameter's type, which the address is passed as
    uint32_t seq;              // its declaration's number in the unit (an asm goto edge's snapshot, #4247)
};

typedef struct TapeCleanups TapeCleanups;
struct TapeCleanups
{
    TapeValue function;        // the last attribute's function
    TapeValue spec_function;   // the declaration's specifiers' (BUSTER_TAPE_ATTR_CLEANUP_TAKEN)
    uint32_t unplaced;         // attributes read that no automatic variable took
    uint32_t pending;          // variables of the declaration being read, after the ones in scope
    uint32_t count;            // variables in scope, innermost last
    uint32_t seq;              // cleanups declared so far in the unit
    TapeCleanup entries[BUSTER_TAPE_CLEANUPS_MAX];
};

static void tape_cc_return_value(TapeCC* cc);
static TapeControl* tape_cc_control_find(TapeCC* cc, bool loop_only);
static inline void tape_cc_epilogue(TapeCC* cc);

// The attribute's state, made when a unit reads its first one.
static TapeCleanups* tape_cc_cleanups(TapeCC* cc)
{
    if (cc->cleanups == NULL)
    {
        cc->cleanups = (TapeCleanups*)tape_arena_span(cc->arena, sizeof(TapeCleanups));
        if (cc->cleanups == NULL)
        {
            tape_cc_bail(cc, "the cleanup attribute's table doesn't fit the reservation");
        }
    }
    return cc->cleanups;
}

// cleanup(f), from tape_cc_attributes at its name; its parentheses are skipped there. f is bound now.
static __attribute__((noinline, cold)) void tape_cc_attribute_cleanup(TapeCC* cc, TapeAttributes* attributes, bool arguments)
{
    TapeCleanups* const state = tape_cc_cleanups(cc);
    const bool named = arguments && tape_cc_peek(cc, 1) == TAPE_IDENT && tape_cc_peek(cc, 2) == TAPE_RPAREN;
    const uint32_t ident = named ? cc->data[cc->pos + 1u] : 0u;
    const TapeValue function = named && ident < cc->ident_capacity ? cc->bindings[ident] : (TapeValue){ 0 };
    const bool is_function = function.kind == TAPE_VALUE_GLOBAL && tape_cc_class(cc, function.type) == TAPE_CLASS_FUNCTION;
    const TapeType* const type = is_function ? cc->types + (function.type >> BUSTER_TAPE_TYPE_SHIFT) : NULL;
    if (state == NULL)
    {
        // (tape_cc_cleanups left the path.)
    }
    else if (!named)
    {
        tape_cc_bail(cc, "a cleanup attribute whose argument isn't a name");
    }
    else if ((attributes->flags & BUSTER_TAPE_ATTR_CLEANUP) != 0)
    {
        tape_cc_bail(cc, "a declaration with two cleanup attributes (-Wignored-attributes)");
    }
    else if (!is_function)
    {
        tape_cc_bail(cc, "a cleanup attribute naming something that isn't a declared function");
    }
    else if ((type->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 || type->count != 1u)
    {
        tape_cc_bail(cc, "a cleanup function that doesn't take one parameter");
    }
    else
    {
        state->function = function;
        state->unplaced += 1;
        attributes->flags |= BUSTER_TAPE_ATTR_CLEANUP;
    }
}

// A block's automatic variable with a cleanup or a weak attribute (tape_cc_declaration, before its object is made):
// the cleanup waits for the declaration's end, when the variable is bound (tape_cc_cleanups_declared). The specifiers'
// attribute is placed once, at their first variable, whose function every other one's is.
static __attribute__((noinline, cold)) void tape_cc_local_attributes(TapeCC* cc, TapeSpec* spec, uint32_t declarator_flags, uint32_t name)
{
    TapeCleanups* const state = cc->cleanups;
    const uint32_t spec_flags = spec->attributes.flags;
    const uint32_t control = cc->control_count - 1u;
    const uint32_t kind = cc->controls[control].kind;
    if (((spec_flags | declarator_flags) & BUSTER_TAPE_ATTR_WEAK) != 0)
    {
        tape_cc_bail(cc, "a weak declaration without linkage");
    }
    else if ((spec_flags & declarator_flags & BUSTER_TAPE_ATTR_CLEANUP) != 0)
    {
        tape_cc_bail(cc, "a declaration with two cleanup attributes (-Wignored-attributes)");
    }
    else if (kind != TAPE_CONTROL_BLOCK && kind != TAPE_CONTROL_FUNCTION)
    {
        tape_cc_bail(cc, "a cleanup variable outside a block's statements (a for statement's first clause)");
    }
    else if (((spec_flags | declarator_flags) & BUSTER_TAPE_ATTR_CLEANUP) != 0 && cc->request != NULL && cc->request->exceptions)
    {
        // -fexceptions (#4701): an unwind through the frame (a C++ throw, pthread_exit, cancellation) runs the cleanup at
        // its landing pad, which the path doesn't make (no LSDA, no personality). The full pipeline refuses it too.
        tape_cc_bail(cc, "a cleanup variable under -fexceptions, whose landing pad the path doesn't make");
    }
    else if (state->count + state->pending >= BUSTER_TAPE_CLEANUPS_MAX)
    {
        tape_cc_bail(cc, "more cleanup variables in scope than the path keeps");
    }
    else
    {
        const bool specified = (spec_flags & BUSTER_TAPE_ATTR_CLEANUP) != 0;
        if (specified && (spec_flags & BUSTER_TAPE_ATTR_CLEANUP_TAKEN) == 0)
        {
            state->spec_function = state->function;
            spec->attributes.flags |= BUSTER_TAPE_ATTR_CLEANUP_TAKEN;
            state->unplaced -= 1;
        }
        else if (!specified)
        {
            state->unplaced -= 1;
        }
        TapeCleanup* const entry = state->entries + state->count + state->pending;
        entry->function = specified ? state->spec_function : state->function;
        entry->parameter = cc->params[cc->types[entry->function.type >> BUSTER_TAPE_TYPE_SHIFT].first];
        entry->control = control;
        entry->name = name;
        state->pending += 1;
        cc->statement_limit = 0;
    }
}

// Whether the parameter takes the variable's address as clang's call does without a word: a pointer to the variable's
// type or to void, whatever either's own qualifiers (clang 23 takes one that drops the variable's: const int's address
// for an int *). Its other qualifiers, and any other type the path tells apart, are clang's error or leave.
static bool tape_cc_cleanup_takes(const TapeCC* cc, uint32_t parameter, uint32_t variable_type)
{
    bool takes = false;
    if (tape_cc_is_pointer(parameter))
    {
        const uint32_t target = tape_cc_unqualified(tape_cc_pointee(cc, parameter));
        takes = target == tape_cc_unqualified(variable_type) || target == BUSTER_TAPE_T_VOID;
    }
    return takes;
}

// The variables of the declaration that just ended, now bound, join the ones in scope.
static void tape_cc_cleanups_declared(TapeCC* cc, TapeCleanups* state)
{
    for (uint32_t i = 0; i < state->pending && cc->bail == NULL; i += 1)
    {
        TapeCleanup* const entry = state->entries + state->count + i;
        const TapeValue variable = cc->bindings[entry->name];
        if (variable.kind != TAPE_VALUE_LOCAL)
        {
            tape_cc_bail(cc, "a cleanup on an over-aligned variable");
        }
        else if (variable.reg != TAPE_RBP)
        {
            // (tape_cc_declaration gives a cleanup's variable no home, #3820: its address is the call's argument.)
            tape_cc_bail(cc, "a cleanup on a variable in a home's register");
        }
        else if (!tape_cc_cleanup_takes(cc, entry->parameter, variable.type))
        {
            tape_cc_bail(cc, "a cleanup function whose parameter doesn't take the variable's address (clang's error)");
        }
        entry->variable = variable;
        entry->seq = ++state->seq;
    }
    // The typed stream's sink (#4191) has no hook for the calls made where the scope is left: the function is the
    // lowering's.
    BUSTER_TAPE_STREAM_REFUSE(cc, "a cleanup attribute");
    state->count += state->pending;
    state->pending = 0;
}

// An asm goto's edge into a label, recorded where the statement stands (#4247): the cleanups in scope there and
// the controls', by their serials. At the label's definition (tape_cc_cleanup_edges) the edge is within the scope
// only where every recorded cleanup is still in scope there (its control below the label's depth) under the same
// enclosing controls, and every cleanup in scope at the label was recorded (none begun between the statement and
// the label is jumped into). Clang refuses both exits and entries this way; the path leaves them.
struct TapeAsmCleanupEdge
{
    TapeAsmCleanupEdge* next;
    TapeCleanup* entries;      // the recorded cleanups, in scope order
    uint32_t* serials;         // the controls open at the statement, by serial
    uint32_t count;            // recorded cleanups
    uint32_t depth;            // controls open at the statement
};

// The asm goto in tape_cc_asm that targets `label`, while cleanups are in scope: record the edge, or leave where
// the label is already defined (a backward asm goto under a cleanup exits or bypasses one: defined inside the
// scope it left the path at its definition, and clang refuses the rest).
static void tape_cc_asm_cleanup_edge(TapeCC* cc, TapeLabel* label)
{
    TapeCleanups* const state = cc->cleanups;
    if (state == NULL || state->count == 0)
    {
        // (No cleanup in scope: the edge is the plain asm goto's.)
    }
    else if (label->offset != 0)
    {
        tape_cc_bail(cc, "an asm goto under a cleanup");
    }
    else
    {
        TapeAsmCleanupEdge* const edge = (TapeAsmCleanupEdge*)tape_arena_span(cc->arena, sizeof(TapeAsmCleanupEdge));
        TapeCleanup* const entries = edge != NULL ? (TapeCleanup*)tape_arena_span(cc->arena, (uint64_t)state->count * sizeof(TapeCleanup)) : NULL;
        uint32_t* const serials = entries != NULL ? (uint32_t*)tape_arena_span(cc->arena, (uint64_t)cc->control_count * sizeof(uint32_t)) : NULL;
        if (serials == NULL)
        {
            tape_cc_bail(cc, "an asm goto under a cleanup");
        }
        else
        {
            memcpy(entries, state->entries, (size_t)state->count * sizeof(TapeCleanup));
            for (uint32_t i = 0; i < cc->control_count; i += 1)
            {
                serials[i] = cc->controls[i].serial;
            }
            *edge = (TapeAsmCleanupEdge){ .next = label->cleanup_edges, .entries = entries, .serials = serials, .count = state->count, .depth = cc->control_count };
            label->cleanup_edges = edge;
        }
    }
}

// The label being defined, with asm goto edges recorded under cleanups: within their scope, or the unit leaves.
static void tape_cc_cleanup_edges(TapeCC* cc, TapeLabel* label)
{
    TapeCleanups* const state = cc->cleanups;
    const uint32_t depth = cc->control_count;
    const uint32_t count = state != NULL ? state->count : 0u;
    for (TapeAsmCleanupEdge* edge = label->cleanup_edges; edge != NULL && cc->bail == NULL; edge = edge->next)
    {
        const uint32_t shared = edge->depth < depth ? edge->depth : depth;
        for (uint32_t i = 0; cc->bail == NULL && i < edge->count; i += 1)
        {
            if (edge->entries[i].control >= depth)
            {
                tape_cc_bail(cc, "an asm goto under a cleanup");
            }
        }
        for (uint32_t i = 0; cc->bail == NULL && i < shared; i += 1)
        {
            if (cc->controls[i].serial != edge->serials[i])
            {
                tape_cc_bail(cc, "an asm goto under a cleanup");
            }
        }
        for (uint32_t i = 0; cc->bail == NULL && i < count; i += 1)
        {
            const TapeCleanup* const current = state->entries + i;
            bool recorded = false;
            for (uint32_t j = 0; j < edge->count; j += 1)
            {
                const TapeCleanup* const seen = edge->entries + j;
                recorded |= seen->name == current->name && seen->seq == current->seq && seen->control == current->control &&
                            seen->variable.disp == current->variable.disp;
            }
            if (!recorded)
            {
                tape_cc_bail(cc, "an asm goto under a cleanup");
            }
        }
    }
}

// f(&variable), its result dropped. The address is the parameter's type, which it was checked against (a register
// variable's too: clang takes its address here).
static void tape_cc_cleanup_call(TapeCC* cc, const TapeCleanup* entry)
{
    const uint32_t last = cc->last;
    TapeValue* const callee = cc->vtop + 1;
    *callee = entry->function;
    cc->vtop = callee;
#if BUSTER_TAPE_DWARF
    // (Its row: the token that leaves the scope.)
    tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_CALL, .prec = 0, .a = (uint32_t)(callee - cc->values), .b = cc->lines[cc->pos], .c = cc->line_files[cc->pos] });
#else
    tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_CALL, .prec = 0, .a = (uint32_t)(callee - cc->values) });
#endif
    TapeValue* const argument = callee + 1;
    *argument = entry->variable;
    argument->sym &= ~BUSTER_TAPE_LOCAL_REGISTER;
    cc->vtop = argument;
    tape_cc_address(cc, argument);
    argument->type = entry->parameter;
    tape_cc_call(cc);
    tape_cc_discard(cc, cc->vtop);
    cc->vtop -= 1;
    cc->last = last;
}

// The cleanups of the variables declared inside the control at `outer` (all of them for UINT32_MAX's), innermost first;
// `leave`: those are dropped, their block ending.
static void tape_cc_cleanups_call(TapeCC* cc, TapeCleanups* state, uint32_t outer, bool leave)
{
    uint32_t i = state->count;
    while (i != 0 && cc->bail == NULL && (outer == UINT32_MAX || state->entries[i - 1u].control > outer))
    {
        i -= 1;
        tape_cc_cleanup_call(cc, state->entries + i);
    }
    if (leave)
    {
        state->count = i;
    }
}

// return in a cleanup's scope: its value placed, kept in the frame across the cleanups' calls, then the return. The
// statement's `;` is left for the loop, whose empty statement ends it.
static void tape_cc_cleanup_return(TapeCC* cc, TapeCleanups* state)
{
    const uint32_t result_type = cc->types[cc->function_type >> BUSTER_TAPE_TYPE_SHIFT].inner;
    const uint32_t result_class = tape_cc_class(cc, result_type);
    const bool general = tape_class_in(result_class, BUSTER_TAPE_CLASSES_GP) && tape_class_sizes[result_class] <= 8u;
    const bool floating = tape_class_in(result_class, BUSTER_TAPE_CLASSES_FLOAT);
    if (!general && !floating && result_class != TAPE_CLASS_VOID)
    {
        tape_cc_bail(cc, "a return of a record, a vector or a long double past a cleanup");
    }
    else
    {
#if BUSTER_TAPE_DWARF
        tape_dwarf_row_here(cc);
#endif
        tape_cc_return_value(cc);
        if (cc->bail == NULL)
        {
            const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
            if (general)
            {
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, slot);
            }
            else if (floating)
            {
                tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 0, TAPE_RBP, slot);
            }
            cc->pos -= 1;
            tape_cc_cleanups_call(cc, state, UINT32_MAX, false);
            if (general)
            {
                tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, slot);
            }
            else if (floating)
            {
                tape_x_rb(cc, 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 0, TAPE_RBP, slot);
            }
            // (The homes' registers restored first, #3820.)
            tape_cc_epilogue(cc);
            cc->unreachable = 1;
            cc->gp_free = BUSTER_TAPE_GP_TEMPS;
            cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
        }
    }
}

// A statement while a cleanup is in scope, before the loop compiles it.
static void tape_cc_cleanup_statement(TapeCC* cc, TapeCleanups* state)
{
    if (state->pending != 0)
    {
        tape_cc_cleanups_declared(cc, state);
    }
    const uint32_t kind = tape_cc_peek(cc, 0);
    const uint32_t top = cc->control_count - 1u;
    if (cc->bail != NULL || state->count == 0)
    {
        // (Nothing in scope.)
    }
    else if (kind == TAPE_RBRACE)
    {
        const uint32_t closing = cc->controls[top].kind;
        if (closing == TAPE_CONTROL_BLOCK || closing == TAPE_CONTROL_FUNCTION)
        {
            tape_cc_cleanups_call(cc, state, top == 0 ? UINT32_MAX : top - 1u, true);
        }
    }
    else if (kind == TAPE_KW_RETURN)
    {
        tape_cc_cleanup_return(cc, state);
    }
    else if (kind == TAPE_KW_BREAK || kind == TAPE_KW_CONTINUE)
    {
        const TapeControl* const target = tape_cc_control_find(cc, kind == TAPE_KW_CONTINUE);
        if (target != NULL)
        {
            tape_cc_cleanups_call(cc, state, (uint32_t)(target - cc->controls), false);
        }
    }
    else if (kind == TAPE_KW_CASE || kind == TAPE_KW_DEFAULT)
    {
        // A case past a cleanup variable of the switch's body jumps into its scope: clang's error.
        uint32_t inner = UINT32_MAX;
        for (uint32_t i = cc->control_count; i != 0 && inner == UINT32_MAX; i -= 1)
        {
            inner = cc->controls[i - 1u].kind == TAPE_CONTROL_SWITCH ? i - 1u : UINT32_MAX;
        }
        if (inner != UINT32_MAX && state->entries[state->count - 1u].control > inner)
        {
            tape_cc_bail(cc, "a case label in a cleanup variable's scope (clang's jump into it)");
        }
    }
    else if (kind == TAPE_KW_GOTO || (kind == TAPE_IDENT && tape_cc_peek(cc, 1) == TAPE_COLON))
    {
        // A label an asm goto under a cleanup targets stays: the edge is validated at its definition
        // (tape_cc_cleanup_edges), where a direct goto's jump to it (jumps) also leaves.
        bool exempt = false;
        if (kind == TAPE_IDENT)
        {
            const uint32_t index = tape_cc_label_find(cc, cc->data[cc->pos]);
            exempt = index < cc->label_count && cc->labels[index].cleanup_edges != NULL && cc->labels[index].jumps == 0;
        }
        if (!exempt)
        {
            tape_cc_bail(cc, "a goto or a label in a cleanup variable's scope");
        }
    }
}

// The statement loop's rare side: .text's room, and a statement while a cleanup is in scope.
static __attribute__((noinline, cold)) void tape_cc_statement_rare(TapeCC* cc)
{
    TapeCleanups* const state = cc->cleanups;
    if (cc->cp > cc->text_limit)
    {
        tape_cc_bail(cc, ".text is full");
    }
    else if (state != NULL && (state->count | state->pending) != 0)
    {
        tape_cc_cleanup_statement(cc, state);
    }
    // A variable length array in scope (c_tape_vla.c).
    TapeVlas* const vlas = cc->vlas;
    if (vlas != NULL && vlas->active != 0)
    {
        tape_cc_vla_statement(cc, vlas);
    }
    if ((state == NULL || (state->count | state->pending) == 0) && (vlas == NULL || vlas->active == 0))
    {
        cc->statement_limit = (uintptr_t)cc->text_limit;
    }
}

// The unit's end: an attribute no automatic variable took is one clang ignores, with -Wignored-attributes (a file-scope
// object's, a static's, a parameter's, a member's, a function's, a type's), or a shape the path doesn't make.
static __attribute__((noinline, cold)) void tape_cc_cleanups_end(TapeCC* cc)
{
    if (cc->cleanups->unplaced != 0)
    {
        tape_cc_bail(cc, "a cleanup attribute on something but a block's automatic variable (-Wignored-attributes), or on one the path doesn't place (a statement expression's)");
    }
}

#endif
