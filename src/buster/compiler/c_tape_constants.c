// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's array sizes the folder doesn't read (#4244, #4243's step 2). Included by c_tape_cc.c.
//
// tape_cc_const_fold (c_tape_types.c) reads a type's integer constants a token at a time, without the expression's
// engine: integer constants, enumerators, casts to integers, sizeof and _Alignof of simple type names and of named
// objects, and offsetof. It is on every array's size and every enumerator. The engine reads type names, which read
// specifiers and declarators, so types never call the engine: the style has no recursion (check-call-graph).
//
// A declaration's own outermost array size (`T name[size]`, its declarator's first suffix at the name's level: a
// declaration at file scope or in a block, not a member, a parameter or a type name) may still be read by the engine,
// from tape_cc_declaration's declarator (tape_cc_declaration_complex), which only tape_cc_declaration calls and the
// engine never does. Where the folder meets what it doesn't read there, it gives its reason by tape_cc_const_unread
// instead of tape_cc_bail's; tape_cc_const_int takes it back (tape_cc_const_defer), passes over the size to its `]`,
// keeps its tokens held (TapeCC.hold) and the declarator makes an array marked variable (BUSTER_TAPE_MARK_VARIABLE),
// not complete. After the declarator, tape_cc_const_resolve reads the size by the engine in its constant mode (as a
// static assertion's or a case's: code that isn't kept, typed as the engine types an operand, its diagnostics the
// engine's) and makes the array of that size: `_Generic`, type names with declarators (`sizeof(int (*)(int))`), joined
// and wide string literals, a function's size and alignment, a floating constant a cast makes an integer. Anything that
// isn't an integer constant expression leaves as before; so does one the engine folds only because a constant condition
// skips an operand that isn't a constant (`1 || g`, #4671: tape_cc_const_skipped), which a block's object or typedef
// takes as a variable length array.
//
// Everywhere else (an enumerator's value, a bit-field's width, an attribute's argument, a member's or a parameter's
// array, a type name's) what the folder doesn't read leaves the path: those constants are read inside the specifiers,
// which the engine can't be called from. The folder itself reads more of them since (#4244): a _Generic or
// __builtin_choose_expr or __builtin_types_compatible_p whose controlling type it tracks exactly, sizeof and
// _Alignof of a function or void type, a type name's folded array sizes and function types, joined and wide string
// literals in sizeof, and offsetof's folded index (c_tape_types.c's tape_cc_const_generic and its kin).

#ifndef BUSTER_C_TAPE_CONSTANTS_C
#define BUSTER_C_TAPE_CONSTANTS_C

// The folder's reason for a constant it doesn't read: the unit leaves with it unless tape_cc_const_int defers the size
// (TapeCC.const_unread is the reason it may take back).
static __attribute__((noinline, cold)) void tape_cc_const_unread(TapeCC* cc, const char* reason)
{
    if (cc->bail == NULL)
    {
        cc->const_unread = reason;
    }
    tape_cc_bail(cc, reason);
}

// The array size whose first token is `start` tokens past TapeCC.hold, which the folder left with
// TapeCC.const_unread's reason, kept for tape_cc_const_resolve: its tokens stay held (the hold before the constant,
// `outer`, and the one the constant took, `held`, say how to give the hold back), and the current token is its `]`.
static __attribute__((noinline, cold)) bool tape_cc_const_defer(TapeCC* cc, uint32_t start, uint32_t outer, uint32_t held, TapeConst* result)
{
    *result = (TapeConst){ 0 };
    bool kept = false;
    if (cc->array_suffix == 2u)
    {
        // A parameter's (c_tape_vla.c).
        kept = tape_cc_vla_parameter(cc, cc->hold + start, result);
    }
    else if (cc->array_suffix == 1u && cc->const_pending == 0)
    {
        cc->bail = NULL;
        cc->const_unread = NULL;
        cc->pos = cc->hold + start;
        uint32_t depth = 0;
        bool passing = true;
        while (passing)
        {
            const uint32_t kind = tape_cc_peek(cc, 0);
            if (kind == TAPE_EOF)
            {
                tape_cc_bail(cc, "the unit ends inside an array's size");
                passing = false;
            }
            else if (kind == TAPE_RBRACKET && depth == 0)
            {
                passing = false;
            }
            else
            {
                depth += kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE;
                depth -= kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE;
                cc->pos += 1;
            }
        }
        kept = cc->bail == NULL;
        cc->const_pending = (uint8_t)kept;
        cc->const_pending_start = start;
        cc->const_pending_outer = outer;
        cc->const_pending_held = held;
        result->variable = (uint8_t)kept;
    }
    return kept;
}

// Whether a floating constant at `at` (in the window, past the constant's first token `start`) may be in an integer
// constant expression (C11 6.6p6): a cast's immediate operand, the cast to integer keywords alone (`(int)1.5`), or the
// operand of sizeof or the controlling expression of _Generic standing alone (`sizeof(1.0)`, `_Generic(1.0, ...)`).
// The engine folds floating arithmetic (`(int)(1.0 + 2.0)`), which makes no integer constant: clang's array of that
// size is variable, or folded with -Wgnu-folding-constant.
static bool tape_cc_const_floating_allowed(const TapeCC* cc, uint32_t start, uint32_t at)
{
    const uint8_t* const kinds = cc->kinds;
    const uint32_t after = kinds[at + 1u];
    bool allowed = false;
    if (at >= start + 2u && kinds[at - 1u] == TAPE_RPAREN)
    {
        uint32_t i = at - 2u;
        while (i > start && kinds[i] >= TAPE_KW_CHAR && kinds[i] <= TAPE_KW_BOOL && kinds[i] != TAPE_KW_FLOAT && kinds[i] != TAPE_KW_DOUBLE)
        {
            i -= 1;
        }
        allowed = kinds[i] == TAPE_LPAREN && i != at - 2u;
    }
    else if (at >= start + 2u && kinds[at - 1u] == TAPE_LPAREN && (kinds[at - 2u] == TAPE_KW_SIZEOF || kinds[at - 2u] == TAPE_KW_ALIGNOF))
    {
        allowed = after == TAPE_RPAREN;
    }
    else if (at >= start + 2u && kinds[at - 1u] == TAPE_LPAREN && kinds[at - 2u] == TAPE_KW_GENERIC)
    {
        allowed = after == TAPE_COMMA;
    }
    return allowed;
}

// An operand that a constant condition skips (`1 || b`, `0 && b`, `?:`'s other arm), evaluated or not, in the size
// tape_cc_const_resolve reads (TapeCC.const_ice, #4671): one that isn't a constant (an object's or a function's name, a
// call) makes the size no integer constant expression, whose value the engine still folds (C11 6.6p3, clang's
// CheckICE; inside sizeof it counts as nothing). A block's object or typedef is then a variable length array, as clang's
// is; any other array is folded with -Wgnu-folding-constant (`int a[1 || g];` at file scope), which leaves the unit.
static __attribute__((noinline, cold)) void tape_cc_const_skipped(TapeCC* cc, const TapeValue* v)
{
    if (v->kind != TAPE_VALUE_IMM && cc->unevaluated == 0 && cc->const_ice == 2u)
    {
        tape_cc_bail(cc, "an array's size that only folds: no integer constant expression");
    }
    else if (v->kind != TAPE_VALUE_IMM && cc->unevaluated == 0)
    {
        tape_cc_bail_warning(cc, "an array's size that only folds to a constant (-Wgnu-folding-constant)");
    }
}

// The deferred size of the array the declarator just made (`placeholder`, tape_cc_const_defer), read by the engine as an
// integer constant expression: the array of that size, the current token back past the declarator and the hold given
// back. Its element as spelled goes to the new array's debug information. Where it is no integer constant and the
// declaration may make a variable length array (`variable`: a block's object or typedef), the size is evaluated
// (c_tape_vla.c) and the array is variable.
static __attribute__((noinline, cold)) uint32_t tape_cc_const_resolve(TapeCC* cc, uint32_t placeholder, bool variable)
{
    const bool is_ptr = (placeholder & BUSTER_TAPE_TYPE_DEPTH) == 1u;
    const uint32_t arr_ph = is_ptr ? tape_cc_pointee(cc, placeholder) : placeholder;
    const uint32_t element = cc->types[arr_ph >> BUSTER_TAPE_TYPE_SHIFT].inner;
    const uint32_t resume = cc->pos - cc->hold;
    cc->const_pending = 0;
    cc->pos = cc->hold + cc->const_pending_start;
    TapeValue value;
    cc->const_ice = (uint8_t)(variable ? 2u : 1u);
    cc->const_pointer_cast = 0;
    const bool constant = tape_cc_constant(cc, &value);
    const uint32_t start = cc->hold + cc->const_pending_start;
    const uint32_t cls = tape_cc_class(cc, value.type);
    if (is_ptr && !tape_cc_is_variable(cc, arr_ph))
    {
        tape_cc_bail(cc, "a pointer to a variable length array shape the path doesn't place");
    }
    else if (constant && (value.kind != TAPE_VALUE_IMM || !tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER)))
    {
        // (A pointer is none: clang's error, #4714.)
        tape_cc_bail(cc, "an expression that isn't an integer constant where one is needed");
    }
    else if (constant && cc->const_pointer_cast != 0)
    {
        // An integer a pointer cast made (`(long)(char*)8`) is none either (#4714): clang folds it with
        // -Wgnu-folding-constant, or makes a block's array variable, as an operand a constant condition skips does.
        const TapeValue pointer = { .type = value.type, .kind = TAPE_VALUE_VOID };
        tape_cc_const_skipped(cc, &pointer);
    }
    else if (constant && tape_cc_peek(cc, 0) != TAPE_RBRACKET)
    {
        tape_cc_bail(cc, "expected ] after an array's size");
    }
    cc->const_ice = 0;
    for (uint32_t i = start; i < cc->pos && cc->bail == NULL; i += 1)
    {
        if (cc->kinds[i] == TAPE_NUMBER && cc->tape->numbers[cc->data[i]].type > TAPE_NUMBER_ULLONG && !tape_cc_const_floating_allowed(cc, start, i))
        {
            tape_cc_bail(cc, "a floating constant inside a type's constant");
        }
    }
    // (An unsigned value past INT64_MAX is negative here.)
    const int64_t count = value.imm;
    uint32_t type = BUSTER_TAPE_T_UNSUPPORTED;
    int32_t slot = 0;
    if (cc->bail != NULL && variable && (!is_ptr || tape_cc_is_variable(cc, arr_ph)) && tape_cc_vla_count(cc, start, &slot))
    {
        type = tape_cc_vla_array_of(cc, element, slot);
        if (is_ptr && cc->bail == NULL)
        {
            tape_cc_vla_typedef(cc);
        }
    }
    else if (cc->bail != NULL)
    {
    }
    else if (count < 0 || count > 0x7fffffff)
    {
        tape_cc_bail(cc, "an array size out of range");
    }
    else
    {
        if (count == 0)
        {
            BUSTER_TAPE_WALL_PEDANTIC(cc, "a zero-length array (-Wzero-length-array)");
        }
        type = tape_cc_array_of(cc, element, (uint64_t)count, false);
#if BUSTER_TAPE_DWARF
        const uint32_t spelled = cc->dwarf->inners[arr_ph >> BUSTER_TAPE_TYPE_SHIFT];
        if (spelled != 0)
        {
            tape_cc_derived(cc, type, spelled);
        }
#endif
    }
    if (is_ptr && cc->bail == NULL)
    {
        type = tape_cc_pointer_to(cc, type);
    }
    const uint32_t moved = cc->const_pending_held - cc->hold;
    cc->pos = cc->hold + resume;
    cc->hold = cc->const_pending_outer == UINT32_MAX ? UINT32_MAX : cc->const_pending_outer - moved;
    return type;
}

#endif
