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
// __builtin_alloca's room is made here too (tape_cc_builtin_alloca, #4253), and its addresses patched with
// the variable arrays' at the function's end; unlike a variable array's it is not given back at a block's
// end, only at the function's, and one made in a variable array's scope leaves (that scope's restore would
// give it back early).
// Once a function has one, every statement to its end comes here first, as for a cleanup (TapeCC.statement_limit): a
// goto must have the same arrays in scope as its label, and a case label in one's scope, labels as values and computed
// gotos leave the path (clang refuses a jump into one's scope; one out of it would give the stack back). A size in a
// type name (`sizeof(int[n])`, `sizeof(int (*)[n])`, `_Alignof(int[n])`, a cast `(int (*)[n])x`) is evaluated where
// the engine reads it, by a frame of its own (tape_cc_vla_name_open, as tape_cc_sizeof_vla_open does for the first),
// and a pointer to a variable array walks by the slot's stride (`p + i`, `p - q`, `p[i]`, `sizeof(*p)`). So do a
// variable array's own element that is one, one in a statement expression or a for statement's first clause, an
// initializer, and a pointer to one as a parameter. With -g
// the array is described through its slot as an array of no bound (c_tape_dwarf.c).

#ifndef BUSTER_C_TAPE_VLA_C
#define BUSTER_C_TAPE_VLA_C

#define BUSTER_TAPE_VLA_SCOPES 64u
#define BUSTER_TAPE_VLA_FIXUPS 1024u
#define BUSTER_TAPE_VLA_JUMPS 256u
#define BUSTER_TAPE_ALLOCA_FIXUPS 256u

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
    uint32_t alloca_fixup_count;   // __builtin_allocas whose address displacement waits for the outgoing arguments
    TapeVlaScope scopes[BUSTER_TAPE_VLA_SCOPES];
    uint32_t fixups[BUSTER_TAPE_VLA_FIXUPS];
    uint32_t alloca_fixups[BUSTER_TAPE_ALLOCA_FIXUPS];
    uint32_t alloca_addends[BUSTER_TAPE_ALLOCA_FIXUPS];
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

// __builtin_alloca and its kin (#4253): room below the stack pointer, the size evaluated once and rounded
// up to 16, freed at the function's exit (its `leave`): allocations in a loop pile up, and one in a block
// is usable past it, as clang -O0's dynamic alloca (measured: every odd size's address 16-aligned, each
// next 10-byte one 16 below the last). The room is made as a variable length array's is (tape_cc_vla_local),
// the address past the outgoing arguments' room (patched at the function's end, tape_cc_vla_patch, whose
// table this shares): `size += 15 + (alignment - 1 past 16); size &= -16; rsp -= size`, then the address
// rounded up to an alignment past 16 as the full pipeline rounds it. Where clang errors the unit leaves: an
// alignment that isn't an integer constant expression's power of two in [8, 524288] bits (64 KiB in bytes
// bounds the lea's displacement), a size that isn't an
// integer, a constant expression's. So does an alloca in a scope a variable length array's restore frees
// (its block's end would give the room back; one made before that scope's first array keeps it, the scope's
// mark being below it), under -fstack-clash-protection (which probes a variable array's room a page at a
// time; this room isn't probed), and in a musttail call's arguments (the tail epilogue's `leave` would free
// it before the callee runs). In code that isn't kept (cc->dead: sizeof's operand, a hint's) no room is
// made and no fixup kept, as no other code there is kept.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_alloca(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc, uint32_t ice)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const bool aligned = id == CBUILTIN_ALLOCA_WITH_ALIGN || id == CBUILTIN_ALLOCA_WITH_ALIGN_UNINITIALIZED;
    const uint32_t cls = argc != 0u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
    uint32_t align = 16u;
    bool constant_align = false;
    if (aligned && argc == 2u && (ice & 2u) != 0 && args[1].kind == TAPE_VALUE_IMM)
    {
        // (The alignment is in bits, as clang's and the full pipeline's are: 64 bits is 8 bytes, and their
        // addresses past 16 bytes are rounded up to it, measured at 512, 1024 and 4096 bits alike.)
        const int64_t value = args[1].imm;
        constant_align = value >= 8 && value <= 524288 && (value & (value - 1)) == 0;
        align = constant_align ? (uint32_t)(value / 8) : align;
    }
    if (argc != (aligned ? 2u : 1u) || (aligned && !constant_align) || !tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
    {
        tape_cc_bail(cc, "an __builtin_alloca whose size or alignment the path doesn't take (clang's diagnostics)");
    }
    else if (cc->constant != 0)
    {
        tape_cc_bail(cc, "an __builtin_alloca in a constant expression (clang's error)");
    }
    else if (cc->musttail != 0)
    {
        tape_cc_bail(cc, "an __builtin_alloca in a musttail call's arguments");
    }
    else if (cc->stack_clash)
    {
        tape_cc_bail(cc, "an __builtin_alloca under -fstack-clash-protection");
    }
    else if (cc->vlas != NULL && cc->vlas->count != 0)
    {
        tape_cc_bail(cc, "an __builtin_alloca in a variable length array's scope");
    }
    if (cc->bail == NULL)
    {
        if (args->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, args);
        }
        tape_cc_convert(cc, args, cls, BUSTER_TAPE_T_ULONG);
        tape_cc_arith_reg(cc, args, TAPE_CLASS_U64, TAPE_CLASS_U64);
        const uint32_t reg = args->reg;
        args[0].kind = TAPE_VALUE_VOID;
        if (cc->dead == 0)
        {
            TapeVlas* const state = tape_cc_vlas(cc);
            if (state != NULL && state->alloca_fixup_count >= BUSTER_TAPE_ALLOCA_FIXUPS)
            {
                tape_cc_bail(cc, "more __builtin_allocas in a function than the path keeps");
            }
            else if (state != NULL)
            {
                // (A stack protector guards a function with room of a size known only when it runs, as a variable
                // length array's does.)
                cc->guard = cc->guard | (cc->stack_protector != 0);
                tape_x_alu_ri(cc, TAPE_ALU_ADD, reg, (int32_t)(15u + (align > 16u ? align - 1u : 0u)), true);
                tape_x_alu_ri(cc, TAPE_ALU_AND, reg, -16, true);
                tape_x_rr(cc, 0x29 | BUSTER_TAPE_X_W, reg, TAPE_RSP);
                // lea reg, [rsp + disp32] (patched with the outgoing arguments' room at the function's end)
                tape_x_byte(cc, (uint8_t)(0x48u | ((reg >> 3) << 2)));
                tape_x_byte(cc, 0x8d);
                tape_x_byte(cc, (uint8_t)(0x80u | ((reg & 7u) << 3) | 4u));
                tape_x_byte(cc, 0x24);
                state->alloca_fixups[state->alloca_fixup_count] = tape_cc_here(cc);
                state->alloca_addends[state->alloca_fixup_count] = align > 16u ? align - 1u : 0u;
                state->alloca_fixup_count += 1;
                tape_x_imm32(cc, 0);
                if (align > 16u)
                {
                    tape_x_alu_ri(cc, TAPE_ALU_AND, reg, -(int32_t)align, true);
                }
            }
        }
        result = (TapeValue){ .type = tape_cc_pointer_to(cc, BUSTER_TAPE_T_VOID), .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
    }
    return result;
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

// Whether `pointer` points to a variable length array whose stride slot this function holds (tape_cc_vla_pointer_diff).
static __attribute__((noinline, cold)) bool tape_cc_vla_diff_pointee(const TapeCC* cc, uint32_t pointer)
{
    const uint32_t pointee = tape_cc_pointee(cc, pointer);
    return tape_cc_is_variable(cc, pointee) && cc->types[pointee >> BUSTER_TAPE_TYPE_SHIFT].count != 0;
}

// `p - q` of pointers to a 1D variable length array: the byte difference divided by the stride in its slot
// (`idiv [rbp + slot]`, signed as the constant stride's division is).
static __attribute__((noinline, cold)) void tape_cc_vla_pointer_diff(TapeCC* cc, TapeValue* a, TapeValue* b)
{
    const uint32_t pointee = tape_cc_pointee(cc, a->type);
    const int32_t slot = -(int32_t)cc->types[pointee >> BUSTER_TAPE_TYPE_SHIFT].count;
    if (a->type != b->type)
    {
        if (!tape_cc_vla_diff_pointee(cc, b->type))
        {
            (void)tape_cc_pointer_step(cc, b->type);
        }
        if (cc->bail == NULL && !tape_cc_pointees_compatible(cc, a->type, b->type))
        {
            tape_cc_bail(cc, "subtraction of pointers to incompatible types");
        }
    }
    if (cc->bail == NULL)
    {
        tape_cc_to_reg(cc, a, TAPE_CLASS_PTR);
        tape_cc_ready(cc, b);
        if (((BUSTER_TAPE_KINDS_MEMORY >> b->kind) & 1u) != 0)
        {
            tape_x_rm(cc, 0x2b | BUSTER_TAPE_X_W, a->reg, b, 0);
        }
        else
        {
            tape_cc_to_reg(cc, b, TAPE_CLASS_PTR);
            tape_x_rr(cc, 0x29 | BUSTER_TAPE_X_W, b->reg, a->reg);
        }
        tape_cc_release(cc, b);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        b->kind = TAPE_VALUE_VOID;
        if (a->reg != TAPE_RAX)
        {
            tape_cc_gp_evict(cc, TAPE_RAX);
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, a->reg);
            cc->gp_free |= 1u << a->reg;
            tape_cc_gp_take(cc, TAPE_RAX);
            a->reg = TAPE_RAX;
        }
        tape_cc_gp_evict(cc, TAPE_RDX);
        tape_x_byte(cc, 0x48);
        tape_x_byte(cc, 0x99);
        // idiv qword [rbp + slot]
        tape_x_byte(cc, 0x48);
        tape_x_byte(cc, 0xf7);
        tape_x_byte(cc, 0xbd);
        tape_x_imm32(cc, slot);
        a->type = BUSTER_TAPE_T_LONG;
    }
}

// `sizeof` of an indirect variable array (`sizeof(*p)`, `sizeof(p[0])`): its operand was read without being evaluated
// (a VM operand is evaluated, C11 6.5.3.4p2), so only one with no call and no volatile read in it, whose stride slot
// this function holds, takes its size from the slot; an effect in it already left at its site.
static __attribute__((noinline, cold)) bool tape_cc_vla_sizeof_indirect(const TapeCC* cc, const TapeOp* op, const TapeValue* v)
{
    return v->kind == TAPE_VALUE_IND && tape_cc_is_variable(cc, v->type) && cc->types[v->type >> BUSTER_TAPE_TYPE_SHIFT].count != 0 && op->b == cc->calls &&
           op->c == cc->unseen;
}

// A type name with a variable length array the folder deferred (`sizeof(int (*)[n])`, `_Alignof(int[n])`, a cast
// `(int (*)[n])x`: modes 1 and 2 read its length in code that isn't kept, diagnostic only, as clang evaluates neither
// (it evaluates `sizeof(int[n])`'s, tape_cc_sizeof_vla_open); mode 0 (a cast) evaluates it live into a slot, as a
// declaration's length is (tape_cc_vla_count), and the resolved type is the cast's. The frame is a TAPE_OP_PAREN
// (TAPE_KW_SIZEOF) like that one's, its flags: 0x04 a cast, 0x08 a length not kept, 0x10 _Alignof's, 0x01 a pointer (a
// cast's `a` is then the element type, else the result's immediate value).
static __attribute__((noinline, cold)) TapeExprState tape_cc_vla_name_open(TapeCC* cc, uint32_t type, uint32_t mode)
{
    tape_cc_expect(cc, TAPE_RPAREN, mode == 0 ? "expected ) after a cast's type" : "expected ) after sizeof's type");
    const uint32_t resume = cc->pos - cc->hold;
    const uint32_t start = cc->const_pending_start;
    const uint32_t outer = cc->const_pending_outer;
    const uint32_t held = cc->const_pending_held;
    cc->const_pending = 0;
    TapeExprState state = TAPE_EXPR_END;
    const bool is_ptr = tape_cc_class(cc, type) == TAPE_CLASS_PTR;
    const uint32_t arr = is_ptr ? tape_cc_pointee(cc, type) : type;
    const uint32_t element = cc->types[arr >> BUSTER_TAPE_TYPE_SHIFT].inner;
    const uint32_t ecls = tape_cc_class(cc, element);
    const uint64_t element_size = tape_cc_size(cc, element);
    bool valid = cc->bail == NULL && tape_cc_is_variable(cc, arr) && cc->types[arr >> BUSTER_TAPE_TYPE_SHIFT].count == 0 && tape_cc_type_complete(cc, element) &&
                 ecls != TAPE_CLASS_FUNCTION && ecls != TAPE_CLASS_VOID && ecls != TAPE_CLASS_BITFIELD && ecls != TAPE_CLASS_UNSUPPORTED && element_size > 0 &&
                 element_size <= 0x7fffffffu && (mode != 1 || is_ptr) && cc->sizeof_vla_active == 0 &&
                 (mode != 0 || (cc->unevaluated == 0 && cc->dead == 0 && cc->constant == 0 && cc->scope_depth != 0 && cc->stmt_expr_count == 0));
    if (valid && mode != 0)
    {
        // (A length only read: one with a call in it leaves, as the full pipeline warns of the call's use where
        // clang evaluates neither (`_Alignof(int[m()])` marks `m` used).)
        const uint32_t bound_end = cc->hold + resume - 2u;
        for (uint32_t i = cc->hold + start; valid && i < bound_end; i += 1)
        {
            valid = cc->kinds[i] != TAPE_LPAREN ||
                    (cc->kinds[i - 1u] != TAPE_IDENT && cc->kinds[i - 1u] != TAPE_RPAREN && cc->kinds[i - 1u] != TAPE_RBRACKET);
        }
    }
    if (valid)
    {
        BUSTER_TAPE_STREAM_REFUSE(cc, "a variable length array type name");
        const uint64_t result = mode == 2 ? tape_cc_align(cc, type) : tape_cc_size(cc, type);
        cc->pos = cc->hold + start;
        cc->sizeof_vla_held = held;
        cc->sizeof_vla_active = 1;
        const uint8_t flags =
            (uint8_t)((mode == 0 ? 0x04u : 0x08u) | (uint8_t)((uint32_t)is_ptr & 1u) | (uint8_t)(mode == 2 ? 0x10u : 0u));
        tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_KW_SIZEOF, .flags = flags, .a = mode == 0 ? element : (uint32_t)result,
                                      .b = resume, .c = outer });
        cc->last = 0;
        if (mode != 0)
        {
            tape_cc_dead_enter(cc);
        }
        state = TAPE_EXPR_OPERAND;
    }
    else
    {
        const uint32_t moved = held - cc->hold;
        cc->hold = outer == UINT32_MAX ? UINT32_MAX : outer - moved;
        tape_cc_bail(cc, "a variable length array type name the path doesn't place");
    }
    return state;
}

// The length in a variable length array type name ended (tape_cc_vla_name_open): a cast's resolved type (its operand
// follows), or the kept result of a sizeof or _Alignof whose length was only read.
static __attribute__((noinline, cold)) TapeExprState tape_cc_vla_name_close(TapeCC* cc, bool closing)
{
    const TapeOp op = *cc->otop;
    cc->otop -= 1;
    TapeExprState state = TAPE_EXPR_END;
    const uint32_t moved = cc->sizeof_vla_held - cc->hold;
    const uint32_t resume_pos = cc->hold + op.b;
    const uint32_t restored_hold = op.c == UINT32_MAX ? UINT32_MAX : op.c - moved;
    cc->sizeof_vla_active = 0;
    if (!closing || cc->pos == 0 || cc->kinds[cc->pos - 1u] != TAPE_RBRACKET || cc->pos + 1u != resume_pos)
    {
        cc->hold = restored_hold;
        tape_cc_bail(cc, "expected ] and ) after a variable array type name's length");
    }
    else if ((op.flags & 0x04u) != 0)
    {
        TapeValue* const v = cc->vtop;
        if (v->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, v);
        }
        const uint32_t cls = tape_cc_decay(cc, v);
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
        {
            cc->hold = restored_hold;
            tape_cc_bail(cc, "a variable length array's size that isn't an integer");
        }
        else
        {
            if (cls != TAPE_CLASS_U64)
            {
                tape_cc_convert(cc, v, cls, BUSTER_TAPE_T_ULONG);
            }
            else
            {
                v->type = BUSTER_TAPE_T_ULONG;
            }
            const int32_t slot = tape_cc_block_slot(cc, 8, 8);
            TapeValue place = { .type = BUSTER_TAPE_T_LONG, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
            tape_cc_store(cc, &place, v);
            tape_cc_discard(cc, v);
            cc->vtop -= 1;
            if (cc->bail == NULL)
            {
                const uint32_t arr = tape_cc_vla_array_of(cc, op.a, slot);
                const uint32_t type = (op.flags & 1u) != 0 ? tape_cc_pointer_to(cc, arr) : arr;
                cc->pos = resume_pos;
                cc->hold = restored_hold;
                if (cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_LBRACE)
                {
                    tape_cc_compound_open(cc, type, 0, false);
                }
                else if (cc->bail == NULL)
                {
                    tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_CAST, .prec = BUSTER_TAPE_PREC_UNARY, .a = type });
                }
                state = cc->bail == NULL ? TAPE_EXPR_OPERAND : TAPE_EXPR_END;
            }
        }
    }
    else
    {
        TapeValue* const v = cc->vtop;
        tape_cc_discard(cc, v);
        tape_cc_dead_leave(cc);
        *v = (TapeValue){ .type = BUSTER_TAPE_T_ULONG, .kind = TAPE_VALUE_IMM, .imm = (int64_t)op.a };
        cc->last_sizeof_type = BUSTER_TAPE_T_ULONG;
        cc->last = (op.flags & 0x10u) != 0 ? 0 : BUSTER_TAPE_LAST_SIZEOF;
        cc->pos = resume_pos;
        cc->hold = restored_hold;
        state = TAPE_EXPR_OPERATOR;
    }
    return state;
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
    // An __builtin_alloca's address is the stack pointer after its room plus the outgoing arguments' room, plus
    // its alignment's less one where the address is rounded up to it (c_tape_builtins.c).
    for (uint32_t i = 0; i < state->alloca_fixup_count; i += 1)
    {
        const uint32_t displacement = cc->out_args_max + state->alloca_addends[i];
        memcpy(cc->text + state->alloca_fixups[i], &displacement, 4);
    }
    state->alloca_fixup_count = 0;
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
