// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's variable length arrays (#4244, #4243's step 2): a block's object `T a[n]`, whose size is known at run
// time. Included by c_tape_cc.c.
//
// Nothing here runs for a unit without one. A declaration's own outermost array size that the folder doesn't read waits
// for tape_cc_declaration (c_tape_constants.c); where it is no integer constant and the declaration is a block's object
// or typedef, tape_cc_const_resolve evaluates it there, right after the declarator, as C evaluates it, into a slot of
// the block (tape_cc_vla_count):
//   - the type is an array of no size and not complete, marked variable (BUSTER_TAPE_MARK_VARIABLE), whose `count`
//     names the slot, which holds the array's size in bytes once its element is known (tape_cc_vla_array_of).
//     Every path that asks for a complete type refuses it, as it did; sizeof reads the slot (tape_cc_vla_sizeof);
//   - the object is room below the stack pointer, above the frame's outgoing arguments, whose size is known only at
//     the function's end (each `lea` of an object's address is patched then, tape_cc_vla_patch); its name is the object
//     through a slot holding its address (TAPE_VALUE_IND_SLOT), as an over-aligned local's is;
//   - the stack pointer before a block's first one is kept in a slot of the block, and given back where control leaves
//     the block: its `}`, and a break or continue out of it. A return's `leave` gives everything back.
// Once a function has one, every statement to its end comes here first, as for a cleanup (TapeCC.statement_limit): a
// goto must have the same arrays in scope as its label, and a case label in one's scope, labels as values and computed
// gotos leave the path (clang refuses a jump into one's scope; one out of it would give the stack back). So do a size in a type name (`sizeof(int[n])`), a pointer to a variable array, a variable array's own
// element that is one, one in a statement expression or a for statement's first clause, and an initializer. With -g
// the array is described through its slot as an array of no bound (c_tape_dwarf.c).

#ifndef BUSTER_C_TAPE_VLA_C
#define BUSTER_C_TAPE_VLA_C

#define BUSTER_TAPE_VLA_SCOPES 64u
#define BUSTER_TAPE_VLA_FIXUPS 1024u
#define BUSTER_TAPE_VLA_JUMPS 256u

typedef struct TapeVlaScope TapeVlaScope;
struct TapeVlaScope
{
    uint32_t control;          // the block's control
    int32_t mark;              // the slot of the stack pointer before the block's first variable array
    uint32_t serial;           // the block's latest variable array's or typedef's
    uint32_t pad;
};

// A label, or a goto that comes before its label, and the variable arrays in scope there: the latest one's serial, 0
// for none. A goto's and its label's must be the same (the arrays in scope are a stack, so its top names them all).
typedef struct TapeVlaJump TapeVlaJump;
struct TapeVlaJump
{
    uint32_t ident;
    uint32_t serial;
};

typedef struct TapeVlas TapeVlas;
struct TapeVlas
{
    uint32_t count;            // blocks in scope with variable arrays, innermost last
    uint32_t fixup_count;      // the function's addresses' displacements to patch with its outgoing arguments' size
    uint32_t serial;           // the unit's variable arrays and typedefs so far
    uint32_t active;           // the function has had one: every statement comes here, to its end
    uint32_t labels_before;    // the function's labels when its first came (TapeCC.label_count)
    uint32_t label_count;      // the labels since
    uint32_t goto_count;       // the gotos since that came before their labels
    uint32_t pad;
    TapeVlaScope scopes[BUSTER_TAPE_VLA_SCOPES];
    uint32_t fixups[BUSTER_TAPE_VLA_FIXUPS];
    TapeVlaJump labels[BUSTER_TAPE_VLA_JUMPS];
    TapeVlaJump gotos[BUSTER_TAPE_VLA_JUMPS];
};

static int32_t tape_cc_block_slot(TapeCC* cc, uint32_t size, uint32_t align);
static TapeControl* tape_cc_control_find(TapeCC* cc, bool loop_only);

// The arrays' state, made when a unit declares its first one.
static TapeVlas* tape_cc_vlas(TapeCC* cc)
{
    if (cc->vlas == NULL)
    {
        cc->vlas = (TapeVlas*)tape_arena_span(cc->arena, sizeof(TapeVlas));
        if (cc->vlas == NULL)
        {
            tape_cc_bail(cc, "the variable length arrays' table doesn't fit the reservation");
        }
        else
        {
            memset(cc->vlas, 0, sizeof(TapeVlas));
        }
    }
    return cc->vlas;
}

static inline bool tape_cc_is_variable(const TapeCC* cc, uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].marks & BUSTER_TAPE_MARK_VARIABLE) != 0 &&
           cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_ARRAY;
}

// A variable array's size, from tape_cc_const_resolve where the declaration's size at `start` is no integer constant:
// the expression evaluated, converted to long and kept in a slot of the block, whose place is `*slot`. False with the
// unit left.
static __attribute__((noinline, cold)) bool tape_cc_vla_count(TapeCC* cc, uint32_t start, int32_t* slot)
{
    *slot = 0;
    const uint32_t control = cc->controls[cc->control_count - 1u].kind;
    if (cc->dead != 0 || cc->stmt_expr_count != 0 || (control != TAPE_CONTROL_BLOCK && control != TAPE_CONTROL_FUNCTION))
    {
        tape_cc_bail(cc, "a variable length array outside a block's statements (a statement expression's, a for statement's first clause)");
    }
    else if (tape_cc_vlas(cc) != NULL)
    {
        cc->bail = NULL;
        cc->pos = start;
        tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
        TapeValue* const v = cc->vtop;
        const uint32_t cls = tape_cc_decay(cc, v);
        if (cc->bail == NULL && (!tape_class_in(cls, BUSTER_TAPE_CLASSES_GP) || cls == TAPE_CLASS_PTR))
        {
            tape_cc_bail(cc, "a variable length array's size that isn't an integer");
        }
        if (cc->bail == NULL)
        {
            *slot = tape_cc_block_slot(cc, 8, 8);
            TapeValue place = { .type = BUSTER_TAPE_T_LONG, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = *slot };
            tape_cc_store(cc, &place, v);
        }
        tape_cc_discard(cc, v);
        cc->vtop -= 1;
    }
    BUSTER_TAPE_STREAM_REFUSE(cc, "a variable length array");
    return cc->bail == NULL;
}

// The array of `element` whose count the slot at `slot` holds (tape_cc_vla_count): the slot made the array's size in
// bytes, and the type, which names the slot.
static __attribute__((noinline, cold)) uint32_t tape_cc_vla_array_of(TapeCC* cc, uint32_t element, int32_t slot)
{
    const uint32_t element_class = tape_cc_class(cc, element);
    const uint64_t element_size = tape_cc_size(cc, element);
    const uint32_t element_align = tape_cc_align(cc, element);
    uint32_t type = BUSTER_TAPE_T_UNSUPPORTED;
    if (element_class == TAPE_CLASS_FUNCTION || element_class == TAPE_CLASS_VOID || element_class == TAPE_CLASS_BITFIELD || element_class == TAPE_CLASS_UNSUPPORTED ||
        !tape_cc_type_complete(cc, element))
    {
        tape_cc_bail(cc, "a variable length array of a type that has no objects, or of an incomplete or variable one");
    }
    else if (element_align > 16u || element_size == 0 || element_size > 0x7fffffffu || (element_size & (element_align - 1u)) != 0)
    {
        tape_cc_bail(cc, "a variable length array of an element the path doesn't place (aligned past 16, or of no size)");
    }
    else
    {
        // r11 = count * the element's size, kept in the slot.
        if (element_size != 1u)
        {
            tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, slot);
            // imul r11, r11, imm32
            tape_x_byte(cc, 0x4d);
            tape_x_byte(cc, 0x69);
            tape_x_byte(cc, 0xdb);
            tape_x_imm32(cc, (int32_t)element_size);
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, slot);
        }
        type = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_ARRAY, .abi = BUSTER_TAPE_ABI_MEMORY, .marks = BUSTER_TAPE_MARK_VARIABLE, .align = element_align, .inner = element,
                                                .count = (uint32_t)-slot },
                                TAPE_CLASS_ARRAY);
    }
    return type;
}

// The block's scope of variable arrays, opened at its first (its stack pointer kept), and a new serial for the one
// declared. False with the unit left.
static bool tape_cc_vla_scope(TapeCC* cc, TapeVlas* state)
{
    const uint32_t control = cc->control_count - 1u;
    bool open = true;
    if (!state->active)
    {
        state->active = 1;
        state->labels_before = cc->label_count;
        state->label_count = 0;
        state->goto_count = 0;
    }
    if (state->count == 0 || state->scopes[state->count - 1u].control != control)
    {
        if (state->count == BUSTER_TAPE_VLA_SCOPES)
        {
            tape_cc_bail(cc, "more blocks with variable length arrays than the path keeps");
            open = false;
        }
        else
        {
            // The block's first: the stack pointer it gives back.
            const int32_t mark = tape_cc_block_slot(cc, 8, 8);
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RSP, TAPE_RBP, mark);
            state->scopes[state->count] = (TapeVlaScope){ .control = control, .mark = mark };
            state->count += 1;
        }
    }
    if (open)
    {
        state->serial += 1;
        state->scopes[state->count - 1u].serial = state->serial;
        cc->statement_limit = 0;
    }
    return open;
}

// A typedef of a variable array's type (tape_cc_declaration): a goto may no more jump into its scope than an object's.
static __attribute__((noinline, cold)) void tape_cc_vla_typedef(TapeCC* cc)
{
    TapeVlas* const state = tape_cc_vlas(cc);
    const uint32_t kind = cc->controls[cc->control_count - 1u].kind;
    if (state != NULL && (kind == TAPE_CONTROL_BLOCK || kind == TAPE_CONTROL_FUNCTION))
    {
        (void)tape_cc_vla_scope(cc, state);
    }
    else if (state != NULL)
    {
        tape_cc_bail(cc, "a variable length array's typedef outside a block's statements");
    }
}

// A block's object of a variable array's type (tape_cc_declaration): room below the stack pointer, its address in a slot
// of the block, the name the object through that slot.
static __attribute__((noinline, cold)) void tape_cc_vla_local(TapeCC* cc, uint32_t name, uint32_t type, const TapeSpec* spec, const TapeDeclarator* declarator, bool initialized)
{
    TapeVlas* const state = tape_cc_vlas(cc);
    const uint32_t control = cc->control_count - 1u;
    const uint32_t kind = cc->controls[control].kind;
    const int32_t size_slot = -(int32_t)cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].count;
    const uint32_t wanted_align = declarator->attributes.aligned > spec->attributes.aligned ? declarator->attributes.aligned : spec->attributes.aligned;
    const uint32_t attributes = spec->attributes.flags | declarator->attributes.flags;
    if (state == NULL)
    {
        // (tape_cc_vlas left the path.)
    }
    else if (initialized)
    {
        tape_cc_bail(cc, "a variable length array with an initializer");
    }
    else if (cc->stack_clash)
    {
        // (-fstack-clash-protection, #4251: clang probes a variable array's room a page at a time; the path's sub rsp
        // doesn't.)
        tape_cc_bail(cc, "a variable length array under -fstack-clash-protection");
    }
    else if (spec->storage == TAPE_STORAGE_REGISTER || wanted_align != 0 || (attributes & (BUSTER_TAPE_ATTR_CLEANUP | BUSTER_TAPE_ATTR_ALIGNAS)) != 0 ||
             declarator->attributes.asm_name != 0)
    {
        tape_cc_bail(cc, "a variable length array that is a register's, aligned, labelled or cleaned up");
    }
    else if (kind != TAPE_CONTROL_BLOCK && kind != TAPE_CONTROL_FUNCTION)
    {
        tape_cc_bail(cc, "a variable length array outside a block's statements");
    }
    else if (state->fixup_count >= BUSTER_TAPE_VLA_FIXUPS)
    {
        tape_cc_bail(cc, "more variable length arrays than the path keeps");
    }
    else if (tape_cc_vla_scope(cc, state))
    {
        const int32_t address_slot = tape_cc_block_slot(cc, 8, 8);
        // A stack protector guards a function with room of a size known only when it runs, as clang's does at every
        // level (#4251).
        cc->guard = cc->guard | (cc->stack_protector != 0);
        // r11 = (size + 15) & -16; rsp -= r11; r11 = rsp + the outgoing arguments' size (patched); kept in the slot.
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, size_slot);
        tape_x_alu_ri(cc, TAPE_ALU_ADD, TAPE_R11, 15, true);
        tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_R11, -16, true);
        tape_x_rr(cc, 0x29 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RSP);
        // lea r11, [rsp + disp32]
        tape_x_byte(cc, 0x4c);
        tape_x_byte(cc, 0x8d);
        tape_x_byte(cc, 0x9c);
        tape_x_byte(cc, 0x24);
        state->fixups[state->fixup_count] = tape_cc_here(cc);
        state->fixup_count += 1;
        tape_x_imm32(cc, 0);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, address_slot);
        tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_IND_SLOT, .sym = (uint32_t)address_slot });
        // (The -Wall variant's: an automatic object, which -Wunused-variable asks about at its scope's end, #4250.)
        BUSTER_TAPE_WALL_LOCAL(cc, name, BUSTER_TAPE_WALL_DECLARE_AUTOMATIC, type, false, &spec->attributes, &declarator->attributes);
#if BUSTER_TAPE_DWARF
        // (Its debug information: the object through its slot, an array of no bound, c_tape_dwarf.c.)
        tape_dwarf_local(cc, name, type == declarator->type || (declarator->dtype & BUSTER_TAPE_DTYPE_SUGAR) != 0 ? declarator->dtype : type, declarator->place, &cc->bindings[name]);
#endif
    }
}

// A parameter's outermost array suffix whose size is no constant (TapeCC.array_suffix 2), from tape_cc_const_defer: the
// parameter is a pointer, which doesn't keep it. Taken where the size names only objects, constants and the parameters
// before it, with arithmetic: nothing to evaluate for its effects (`int a[n++]`), no name clang doesn't know. The
// current token is put past it, at its `]`; `result` says variable (2).
static __attribute__((noinline, cold)) bool tape_cc_vla_parameter(TapeCC* cc, uint32_t start, TapeConst* result)
{
    *result = (TapeConst){ 0 };
    // (Read through tape_cc_peek, which brings the window's next tokens; the size's own stay held from `start`.)
    const uint32_t from = start - cc->hold;
    cc->pos = start;
    bool plain = true;
    uint32_t depth = 0;
    bool scanning = true;
    while (scanning && plain)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_EOF)
        {
            plain = false;
        }
        else if (kind == TAPE_RBRACKET && depth == 0)
        {
            scanning = false;
        }
        else if (kind == TAPE_IDENT)
        {
            const uint32_t ident = cc->data[cc->pos];
            const uint32_t bound = cc->bindings[ident].kind;
            bool known = bound == TAPE_VALUE_LOCAL || bound == TAPE_VALUE_GLOBAL || bound == TAPE_VALUE_GLOBAL_GOT || bound == TAPE_VALUE_TLS || bound == TAPE_VALUE_IMM;
            for (uint32_t i = 0; i < cc->vla_name_count && !known; i += 1)
            {
                known = cc->vla_names[i] == ident;
            }
            plain = known && tape_cc_peek(cc, 1) != TAPE_LPAREN;
        }
        else
        {
            depth += kind == TAPE_LPAREN;
            plain = BUSTER_TAPE_KIND_INT(kind) || kind == TAPE_PLUS || kind == TAPE_MINUS || kind == TAPE_STAR || kind == TAPE_SLASH || kind == TAPE_PERCENT ||
                    kind == TAPE_LPAREN || (kind == TAPE_RPAREN && depth != 0);
            depth -= kind == TAPE_RPAREN;
        }
        cc->pos += (uint32_t)(scanning && plain);
    }
    if (plain)
    {
        cc->bail = NULL;
        cc->const_unread = NULL;
        *result = (TapeConst){ .variable = 2 };
    }
    else
    {
        cc->pos = cc->hold + from;
    }
    return plain;
}

// sizeof of a variable array's object, or of its type (the TAPE_OP_SIZEOF frame's value `v`): its size in bytes from
// its slot, in a register.
static __attribute__((noinline, cold)) void tape_cc_vla_sizeof(TapeCC* cc, TapeValue* v, uint32_t type)
{
    const int32_t slot = -(int32_t)cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].count;
    const uint32_t reg = tape_cc_gp_alloc(cc);
    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, TAPE_RBP, slot);
    *v = (TapeValue){ .type = BUSTER_TAPE_T_ULONG, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
}

// `p + i` / `p - i` where `p` points to a 1D variable length array `element` whose stride in bytes lives in `[rbp + slot]` (#4641).
static __attribute__((noinline, cold)) void tape_cc_vla_pointer_add(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t cb, uint32_t element)
{
    const int32_t slot = -(int32_t)cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].count;
    if (b->kind == TAPE_VALUE_IMM && b->imm == 0)
    {
        tape_cc_to_reg(cc, a, TAPE_CLASS_PTR);
    }
    else
    {
        if (cb != TAPE_CLASS_I64 && cb != TAPE_CLASS_U64)
        {
            tape_cc_convert(cc, b, cb, tape_class_in(cb, BUSTER_TAPE_CLASSES_SIGNED) || tape_class_in(cb, BUSTER_TAPE_CLASSES_NARROW) ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_ULONG);
        }
        tape_cc_to_reg(cc, b, TAPE_CLASS_I64);
        tape_x_rb(cc, 0xaf | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, b->reg, TAPE_RBP, slot);
        tape_cc_to_reg(cc, a, TAPE_CLASS_PTR);
        if (__builtin_expect(b->kind != TAPE_VALUE_REG, 0))
        {
            tape_x_rm(cc, (token == TAPE_PLUS ? 0x03u : 0x2bu) | BUSTER_TAPE_X_W, a->reg, b, 0);
            tape_cc_release(cc, b);
        }
        else
        {
            tape_x_rr(cc, (token == TAPE_PLUS ? 0x01u : 0x29u) | BUSTER_TAPE_X_W, b->reg, a->reg);
            cc->gp_free |= 1u << b->reg;
        }
    }
}

// `p[i]` where `p` points to a 1D variable length array `element` whose stride in bytes lives in `[rbp + slot]` (#4641).
static __attribute__((noinline, cold)) void tape_cc_vla_index(TapeCC* cc, TapeValue* a, TapeValue* i, uint32_t ci, uint32_t element)
{
    tape_cc_vla_pointer_add(cc, TAPE_PLUS, a, i, ci, element);
    a->kind = TAPE_VALUE_IND;
    a->index = 0;
    a->disp = 0;
    a->sym = 0;
    a->flags = 0;
    a->type = element;
}

// The stack pointer given back to the mark of the outermost block with variable arrays inside the control at `outer`.
static void tape_cc_vla_release(TapeCC* cc, TapeVlas* state, uint32_t outer)
{
    uint32_t i = state->count;
    while (i != 0 && state->scopes[i - 1u].control > outer)
    {
        i -= 1;
    }
    if (i != state->count)
    {
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RSP, TAPE_RBP, state->scopes[i].mark);
    }
}

// The variable arrays in scope here: the latest's serial, or 0.
static inline uint32_t tape_cc_vla_here(const TapeVlas* state)
{
    return state->count != 0 ? state->scopes[state->count - 1u].serial : 0u;
}

// The arrays in scope at the label `ident` the function defined before its first variable array or since, or
// UINT32_MAX for one it didn't define (or defined only to be referred to before the first: its gotos weren't seen).
static uint32_t tape_cc_vla_label_state(const TapeCC* cc, const TapeVlas* state, uint32_t ident)
{
    uint32_t found = UINT32_MAX;
    const uint32_t index = tape_cc_label_find(cc, ident);
    if (index < cc->label_count && cc->labels[index].offset != 0)
    {
        found = 0;
        for (uint32_t i = 0; i < state->label_count; i += 1)
        {
            found = state->labels[i].ident == ident ? state->labels[i].serial : found;
        }
    }
    return found;
}

// `goto name` after the function's first variable array: to a label defined before, where the same arrays must be in
// scope; else it waits for the label (tape_cc_vla_label). A computed goto leaves.
static void tape_cc_vla_goto(TapeCC* cc, TapeVlas* state)
{
    const uint32_t here = tape_cc_vla_here(state);
    if (tape_cc_peek(cc, 1) != TAPE_IDENT)
    {
        tape_cc_bail(cc, "a computed goto in a function with variable length arrays");
    }
    else
    {
        const uint32_t ident = cc->data[cc->pos + 1u];
        const uint32_t there = tape_cc_vla_label_state(cc, state, ident);
        if (there != UINT32_MAX && there != here)
        {
            // Backward goto out of one or more enclosing VLA scopes: restore rsp to the outermost exited scope's mark (#4641).
            int32_t mark = 0;
            bool restore = false;
            if (cc->cleanups == NULL)
            {
                if (there == 0u && state->count != 0u)
                {
                    mark = state->scopes[0].mark;
                    restore = true;
                }
                else
                {
                    for (uint32_t i = 0u; i + 1u < state->count && !restore; i += 1u)
                    {
                        if (state->scopes[i].serial == there)
                        {
                            mark = state->scopes[i + 1u].mark;
                            restore = true;
                        }
                    }
                }
            }
            if (restore)
            {
                if (cc->unreachable == 0)
                {
                    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RSP, TAPE_RBP, mark);
                }
            }
            else
            {
                tape_cc_bail(cc, "a goto into or out of a variable length array's scope");
            }
        }
        else if (there == UINT32_MAX && state->goto_count == BUSTER_TAPE_VLA_JUMPS)
        {
            tape_cc_bail(cc, "more gotos in a function with variable length arrays than the path keeps");
        }
        else if (there == UINT32_MAX)
        {
            state->gotos[state->goto_count] = (TapeVlaJump){ .ident = ident, .serial = here };
            state->goto_count += 1;
        }
    }
}

// `name:` after the function's first variable array: the gotos that came before it, since that first, must have had
// the same arrays in scope, and one before that first none.
static void tape_cc_vla_label(TapeCC* cc, TapeVlas* state)
{
    const uint32_t here = tape_cc_vla_here(state);
    const uint32_t ident = cc->data[cc->pos];
    const uint32_t index = tape_cc_label_find(cc, ident);
    const bool referred = index < cc->label_count;
    bool same = !(referred && index < state->labels_before && here != 0);
    for (uint32_t i = 0; i < state->goto_count; i += 1)
    {
        same &= state->gotos[i].ident != ident || state->gotos[i].serial == here;
    }
    if (!same)
    {
        tape_cc_bail(cc, "a goto into or out of a variable length array's scope");
    }
    else if (state->label_count == BUSTER_TAPE_VLA_JUMPS)
    {
        tape_cc_bail(cc, "more labels in a function with variable length arrays than the path keeps");
    }
    else
    {
        state->labels[state->label_count] = (TapeVlaJump){ .ident = ident, .serial = here };
        state->label_count += 1;
    }
}

// A statement while a variable array is in scope, before the loop compiles it (tape_cc_statement_rare).
static void tape_cc_vla_statement(TapeCC* cc, TapeVlas* state)
{
    const uint32_t kind = tape_cc_peek(cc, 0);
    const uint32_t top = cc->control_count - 1u;
    if (cc->bail != NULL)
    {
    }
    else if (kind == TAPE_RBRACE)
    {
        const uint32_t closing = cc->controls[top].kind;
        if ((closing == TAPE_CONTROL_BLOCK || closing == TAPE_CONTROL_FUNCTION) && state->count != 0 && state->scopes[state->count - 1u].control == top)
        {
            // (A function's `leave` gives its stack back: no code there.)
            if (closing == TAPE_CONTROL_BLOCK && cc->unreachable == 0)
            {
                tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RSP, TAPE_RBP, state->scopes[state->count - 1u].mark);
            }
            state->count -= 1;
        }
    }
    else if (kind == TAPE_KW_BREAK || kind == TAPE_KW_CONTINUE)
    {
        const TapeControl* const target = tape_cc_control_find(cc, kind == TAPE_KW_CONTINUE);
        if (target != NULL && cc->unreachable == 0)
        {
            tape_cc_vla_release(cc, state, (uint32_t)(target - cc->controls));
        }
    }
    else if (kind == TAPE_KW_CASE || kind == TAPE_KW_DEFAULT)
    {
        // A case past a variable array of the switch's body jumps into its scope: clang's error.
        uint32_t inner = UINT32_MAX;
        for (uint32_t i = cc->control_count; i != 0 && inner == UINT32_MAX; i -= 1)
        {
            inner = cc->controls[i - 1u].kind == TAPE_CONTROL_SWITCH ? i - 1u : UINT32_MAX;
        }
        if (inner != UINT32_MAX && state->count != 0 && state->scopes[state->count - 1u].control > inner)
        {
            tape_cc_bail(cc, "a case label in a variable length array's scope (clang's jump into it)");
        }
    }
    else if (kind == TAPE_KW_GOTO)
    {
        tape_cc_vla_goto(cc, state);
    }
    else if (kind == TAPE_IDENT && tape_cc_peek(cc, 1) == TAPE_COLON)
    {
        tape_cc_vla_label(cc, state);
    }
}

// The function's end: each object's address past the outgoing arguments, whose size is known now.
static __attribute__((noinline, cold)) void tape_cc_vla_patch(TapeCC* cc)
{
    TapeVlas* const state = cc->vlas;
    for (uint32_t i = 0; i < state->fixup_count; i += 1)
    {
        memcpy(cc->text + state->fixups[i], &cc->out_args_max, 4);
    }
    // A label's address may be jumped to from anywhere: not with variable arrays.
    if (state->active && (cc->label_addresses || cc->computed_gotos))
    {
        tape_cc_bail(cc, "labels as values in a function with variable length arrays");
    }
    state->fixup_count = 0;
    state->count = 0;
    state->active = 0;
}

#endif
