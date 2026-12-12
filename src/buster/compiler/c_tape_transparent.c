// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Transparent unions on the tape path (#4243): a union with GNU's transparent_union attribute, on its definition or
// on a typedef of a union with other members than pointers (the all-pointer typedef, glibc's __SOCKADDR_ARG, is
// tape_cc_declaration's alias of its first member's type, as before). The union stays a union (its members are read
// and written as any union's), marked BUSTER_TAPE_MARK_TRANSPARENT, and as clang's code has it
// (useFirstFieldIfTransparentUnion):
// - an argument of the union's type, to a parameter of it or past a prototype's parameters (a variadic function's),
//   travels in its first member's convention: a short sign-extended in a register, a pointer in one, a record by its
//   own classes, an __int128 in two registers, a long double in memory;
// - an argument of a member's type, to a parameter of the union's, initializes the first member, in order, that
//   takes it, as clang checks each member's assignment (a null pointer constant to a pointer member; an arithmetic
//   value to an arithmetic member; a pointer to a pointer member of a compatible pointee, or of void, that keeps its
//   qualifiers; a record to a member of its type), in a temporary of the union's, and travels as the first member;
// - a parameter of the union's type is received in its first member's convention into the union's object, which keeps
//   its frame slot (no home: the union is no scalar);
// - va_arg of the union's type fetches its first member's;
// - a return of the union's type takes the union's own classes, as any union's.
// What clang ignores the attribute for (with -Wignored-attributes: no member, a floating or vector first member, a
// member of another size or aligned past the first, a bit-field), a struct's, and one on a union declared without its body, leave.

// The union's first member's type, or `type` itself where it isn't a transparent union's.
static inline uint32_t tape_cc_transparent_first(const TapeCC* cc, uint32_t type)
{
    const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const bool transparent = (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && record->kind == TAPE_TYPE_UNION && (record->marks & BUSTER_TAPE_MARK_TRANSPARENT) != 0 && record->count != 0;
    return transparent ? tape_cc_unqualified(cc->members[record->first].type) : type;
}

// The attribute on a union's definition, once its members are laid out: the union marked, or the unit left where clang
// ignores the attribute (and says so).
static __attribute__((noinline, cold)) void tape_cc_transparent_mark(TapeCC* cc, uint32_t type)
{
    TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    bool valid = record->kind == TAPE_TYPE_UNION && record->count != 0;
    if (valid)
    {
        const uint32_t first = cc->members[record->first].type;
        const uint32_t first_class = tape_cc_class(cc, first);
        const uint32_t first_size = tape_cc_size(cc, first);
        const uint32_t first_align = tape_cc_align(cc, first);
        valid = !tape_class_in(first_class, BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASSES_COMPLEX) && first_class != TAPE_CLASS_F80 && first_class != TAPE_CLASS_F128 &&
                first_class != TAPE_CLASS_HALF && !((first & BUSTER_TAPE_TYPE_DEPTH) == 0 && cc->types[first >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_VECTOR);
        for (uint32_t m = 0; m < record->count && valid; m += 1)
        {
            const uint32_t member = cc->members[record->first + m].type;
            valid = tape_cc_class(cc, member) != TAPE_CLASS_BITFIELD && tape_cc_size(cc, member) == first_size && tape_cc_align(cc, member) <= first_align;
        }
    }
    // A function type that takes the union already (a prototype, a definition, a call's) was made with the union's
    // own convention: clang's attribute said after them (a typedef's of a union used before) leaves.
    bool taken = false;
    for (uint32_t t = 0; t < cc->type_count && valid && !taken; t += 1)
    {
        const TapeType* const function = cc->types + t;
        for (uint32_t p = 0; function->kind == TAPE_TYPE_FUNCTION && p < function->count && !taken; p += 1)
        {
            taken = (tape_cc_unqualified(cc->params[function->first + p]) >> BUSTER_TAPE_TYPE_SHIFT) == (type >> BUSTER_TAPE_TYPE_SHIFT) &&
                    (cc->params[function->first + p] & BUSTER_TAPE_TYPE_DEPTH) == 0;
        }
    }
    // An aligned attribute that raised the union past its first member: clang passes the union itself where the
    // registers ran out (getIndirectResult of the union's type: its size, its alignment), the first member's where they
    // didn't, which the path doesn't follow.
    const bool raised = valid && record->align != tape_cc_align(cc, cc->members[record->first].type);
    if (!valid)
    {
        tape_cc_bail_warning(cc, "a transparent_union attribute clang ignores: no member, a floating or vector first member, or members of other sizes (-Wignored-attributes)");
    }
    else if (raised)
    {
        tape_cc_bail(cc, "a transparent union aligned past its first member");
    }
    else if (taken)
    {
        tape_cc_bail(cc, "a transparent_union attribute on a union a function's type took before it");
    }
    else
    {
        tape_cc_note_type_mutated(cc, type >> BUSTER_TAPE_TYPE_SHIFT);
        record->marks |= BUSTER_TAPE_MARK_TRANSPARENT;
    }
}

// Whether a pointer of type `from` is assigned to a pointer member of type `to` without a diagnostic (clang's
// Compatible): the same pointee, or void on either side (but a function's), with every qualifier of the pointee kept.
static bool tape_cc_transparent_pointer(const TapeCC* cc, uint32_t from, uint32_t to)
{
    const uint32_t from_pointee = tape_cc_pointee(cc, from);
    const uint32_t to_pointee = tape_cc_pointee(cc, to);
    const uint32_t from_qualifiers = tape_cc_own_qualifiers(from_pointee);
    const bool kept = (from_qualifiers & ~tape_cc_own_qualifiers(to_pointee)) == 0;
    const bool from_void = tape_cc_unqualified(from_pointee) == BUSTER_TAPE_T_VOID;
    const bool to_void = tape_cc_unqualified(to_pointee) == BUSTER_TAPE_T_VOID;
    const bool same = tape_cc_unqualified(from_pointee) == tape_cc_unqualified(to_pointee);
    const bool functions = tape_cc_class(cc, from_pointee) == TAPE_CLASS_FUNCTION || tape_cc_class(cc, to_pointee) == TAPE_CLASS_FUNCTION;
    return kept && (same || ((from_void || to_void) && !functions));
}

// An argument for a parameter (or past the parameters) of transparent union `type` (tape_cc_call_general): `v`
// becomes the union's object as its first member's value, which the call places in that member's convention, and the
// first member's type is the answer. An argument of a member's type is stored first in a temporary of the union's.
static __attribute__((noinline, cold)) uint32_t tape_cc_transparent_argument(TapeCC* cc, TapeValue* v, uint32_t type)
{
    const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t first = tape_cc_unqualified(cc->members[record->first].type);
    const uint32_t from = tape_cc_class(cc, v->type);
    if (from == TAPE_CLASS_RECORD && tape_cc_record_copy_compatible(cc, v->type, type))
    {
        tape_cc_ready(cc, v);
        v->type = first;
    }
    else
    {
        // The first member, in order, that takes the value as clang's assignment would.
        const bool null_constant = v->kind == TAPE_VALUE_IMM && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) && v->imm == 0;
        uint32_t taken = UINT32_MAX;
        for (uint32_t m = 0; m < record->count && taken == UINT32_MAX; m += 1)
        {
            const uint32_t member = cc->members[record->first + m].type;
            const uint32_t member_class = tape_cc_class(cc, member);
            const bool pointers = member_class == TAPE_CLASS_PTR && from == TAPE_CLASS_PTR && tape_cc_transparent_pointer(cc, v->type, member);
            const bool null_pointer = member_class == TAPE_CLASS_PTR && null_constant;
            const uint32_t arithmetic_classes = BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80);
            const bool arithmetic = tape_class_in(member_class, arithmetic_classes) && tape_class_in(from, arithmetic_classes);
            const bool records = member_class == TAPE_CLASS_RECORD && from == TAPE_CLASS_RECORD && tape_cc_record_copy_compatible(cc, v->type, member);
            taken = pointers || null_pointer || arithmetic || records ? m : UINT32_MAX;
        }
        const uint32_t taken_class = taken != UINT32_MAX ? tape_cc_class(cc, cc->members[record->first + taken].type) : from;
        if (taken == UINT32_MAX)
        {
            tape_cc_bail(cc, "an argument for a transparent union's parameter that none of its members takes as the path reads them");
        }
        else if (v->kind == TAPE_VALUE_IMM && taken_class != from)
        {
            // (A constant converted to the member's type: clang's -Wliteral-conversion and -Wconstant-conversion
            // there, which the path doesn't check.)
            tape_cc_bail(cc, "a constant converted to a transparent union's member");
        }
        else
        {
            const uint32_t size = (record->size + 15u) & ~15u;
            const int32_t slot = tape_cc_temp_slot(cc, size, 16);
            TapeValue member = { .type = tape_cc_unqualified(cc->members[record->first + taken].type), .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
            tape_cc_store(cc, &member, v);
            *v = (TapeValue){ .type = first, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        }
    }
    return first;
}

// A parameter of transparent union `type` (tape_cc_function's prologue): received in its first member's convention
// into a slot of the union's, which `binding` takes (its type stays the union's). One the caller left on the stack is
// copied to a slot of the union's size, so that the union's bytes past its first member are the frame's own.
static __attribute__((noinline, cold)) void tape_cc_transparent_parameter(TapeCC* cc, uint32_t type, uint32_t* gp, uint32_t* xmm, uint32_t* stack, TapeValue* binding)
{
    const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t first = tape_cc_unqualified(cc->members[record->first].type);
    const uint32_t first_class = tape_cc_class(cc, first);
    const uint32_t room = (record->size + 15u) & ~15u;
    uint32_t first_abi = BUSTER_TAPE_ABI_MEMORY;
    uint32_t stack_align = 8;
    int32_t from_stack = 0;
    bool on_stack = false;
    if (record->align > 16u)
    {
        tape_cc_bail(cc, "a parameter of a transparent union aligned past 16 bytes");
    }
    cc->locals = (int32_t)(((uint32_t)cc->locals + room + 15u) & ~15u);
    binding->disp = -cc->locals;
    binding->reg = TAPE_RBP;
    if (first_class == TAPE_CLASS_RECORD)
    {
        const TapeType* const inner = cc->types + (first >> BUSTER_TAPE_TYPE_SHIFT);
        first_abi = inner->abi;
        stack_align = inner->align > 8u ? 16u : 8u;
        if (inner->kind == TAPE_TYPE_VECTOR || tape_cc_record_holds_vector(cc, first) || (inner->flags & BUSTER_TAPE_TYPE_COMPLETE) == 0 ||
            tape_cc_argument_refused(cc, first, first_class))
        {
            tape_cc_bail(cc, "a parameter of a transparent union whose first member's record the path doesn't pass");
        }
    }
    else if (tape_class_in(first_class, BUSTER_TAPE_CLASSES_WIDE128))
    {
        first_abi = BUSTER_TAPE_ABI_INTEGER | (BUSTER_TAPE_ABI_INTEGER << 4);
        stack_align = 16;
    }
    else if (tape_class_in(first_class, BUSTER_TAPE_CLASSES_GP))
    {
        first_abi = BUSTER_TAPE_ABI_INTEGER;
    }
    else
    {
        tape_cc_bail(cc, "a parameter of a transparent union whose first member's type the path doesn't pass");
    }
    uint32_t low = 0;
    uint32_t high = 0;
    const uint32_t skipped = tape_abi_registers(first_abi, &low, &high);
    const uint32_t need_gp = (low == BUSTER_TAPE_ABI_INTEGER) + (high == BUSTER_TAPE_ABI_INTEGER);
    const uint32_t need_xmm = (low == BUSTER_TAPE_ABI_SSE) + (high == BUSTER_TAPE_ABI_SSE);
    if (first_abi != BUSTER_TAPE_ABI_MEMORY && low != 0 && *gp + need_gp <= 6u && *xmm + need_xmm <= 8u)
    {
        const int32_t at = binding->disp + (int32_t)skipped;
        if (low == BUSTER_TAPE_ABI_SSE)
        {
            tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, (*xmm)++, TAPE_RBP, at);
        }
        else
        {
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[(*gp)++], TAPE_RBP, at);
        }
        if (high == BUSTER_TAPE_ABI_SSE)
        {
            tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, (*xmm)++, TAPE_RBP, at + 8);
        }
        else if (high != 0)
        {
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[(*gp)++], TAPE_RBP, at + 8);
        }
    }
    else if (first_abi != BUSTER_TAPE_ABI_MEMORY && low == 0)
    {
        // (A first member of no class: nothing came, as a record of none, #4694.)
    }
    else
    {
        *stack = (*stack + stack_align - 1u) & ~(stack_align - 1u);
        from_stack = (int32_t)*stack;
        *stack += (tape_cc_size(cc, first) + 7u) & ~7u;
        on_stack = true;
    }
    if (on_stack && cc->bail == NULL)
    {
        TapeValue to = { .type = first, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = binding->disp };
        TapeValue from = { .type = first, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = from_stack };
        tape_cc_copy_record(cc, &to, &from, tape_cc_size(cc, first));
    }
}
