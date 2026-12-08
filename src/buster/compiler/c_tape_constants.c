// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's constants inside types (#4244, #4243's step 2): an array's size, a bit-field's width, an
// enumerator's value or an alignment that tape_cc_const_fold (c_tape_types.c) doesn't read. Included by c_tape_cc.c.
//
// The folder reads integer constants, enumerators, casts to integers, sizeof and _Alignof of simple type names and of
// named objects, and offsetof, a token at a time and without the expression's engine: it is on every array's size and
// every enumerator. Where it meets anything else (_Generic, __builtin_choose_expr and __builtin_types_compatible_p, a
// type name with a declarator, a builtin's call, a const object's address read back, a statement expression), it
// gives its reason by tape_cc_const_unread instead of tape_cc_bail's, and tape_cc_const_int (c_tape_types.c), which
// held the constant's tokens from its first, takes the reason back here and reads the whole constant again by the
// engine's constant expressions (tape_cc_constant), as a static assertion's or a case's: into code that isn't kept,
// typed as the engine types an operand, its diagnostics the engine's. So the engine types and folds the expression
// without generating it, the one way the path has to (sizeof's operand, _Generic's control, #4249's typeof are read
// the same way).
//
// The engine is entered here from a type, which c_tape_types.c's header kept from happening: a type's constant inside
// an expression's cast or sizeof (`(int (*)[_Generic(x, int: 2)])p`) nests one engine inside another. Each reading
// pushes its own base operation and the frames of declarators and records are their callers' locals, so the nesting is
// sound; it is bounded (BUSTER_TAPE_CONST_ENGINES) and never entered while a record's body is open
// (TapeCC.record_bodies), where a statement expression's declarations would meet the record being defined, nor in an
// enum's body once an enumerator has left int (TapeCC.enum_past_int): clang types each enumerator by its own value until
// the body ends (`_Generic(B, long: ...)` after `A = INT_MAX, B`), which the path's bindings don't. The unit leaves
// then, as it did.

#ifndef BUSTER_C_TAPE_CONSTANTS_C
#define BUSTER_C_TAPE_CONSTANTS_C

// The engine's readings of types' constants that may be open at once.
#define BUSTER_TAPE_CONST_ENGINES 2u

// The folder's reason for a constant it doesn't read: the unit leaves with it unless tape_cc_const_int reads the
// constant again by the engine (TapeCC.const_unread is the reason the engine may take back).
static __attribute__((noinline, cold)) void tape_cc_const_unread(TapeCC* cc, const char* reason)
{
    if (cc->bail == NULL)
    {
        cc->const_unread = reason;
    }
    tape_cc_bail(cc, reason);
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

// The constant whose first token is at `start`, which the folder left with TapeCC.const_unread's reason, read again by
// the engine: an integer constant expression's value, or false with the unit left.
static __attribute__((noinline, cold)) bool tape_cc_const_engine(TapeCC* cc, uint32_t start, TapeConst* result)
{
    bool read = false;
    *result = (TapeConst){ 0 };
    if (cc->record_bodies == 0 && cc->enum_past_int == 0 && cc->const_engines < BUSTER_TAPE_CONST_ENGINES)
    {
        cc->bail = NULL;
        cc->const_unread = NULL;
        cc->pos = start;
        cc->const_engines += 1;
        TapeValue value;
        const uint32_t held = start - cc->hold;
        const bool constant = tape_cc_constant(cc, &value);
        cc->const_engines -= 1;
        // (The window may have moved: the held tokens with it.)
        start = cc->hold + held;
        const uint32_t cls = tape_cc_class(cc, value.type);
        if (constant && (value.kind != TAPE_VALUE_IMM || !tape_class_in(cls, BUSTER_TAPE_CLASSES_GP)))
        {
            tape_cc_bail(cc, "an expression that isn't an integer constant where one is needed");
        }
        for (uint32_t i = start; i < cc->pos && cc->bail == NULL; i += 1)
        {
            if (cc->kinds[i] == TAPE_NUMBER && cc->tape->numbers[cc->data[i]].type > TAPE_NUMBER_ULLONG && !tape_cc_const_floating_allowed(cc, start, i))
            {
                tape_cc_bail(cc, "a floating constant inside a type's constant");
            }
        }
        read = cc->bail == NULL;
        if (read)
        {
            // As a cast's in the folder: a type narrower than int promotes to int.
            const bool wide = tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE);
            const bool is_unsigned = !tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) && cls != TAPE_CLASS_BOOL && tape_class_sizes[cls] >= 4u;
            *result = tape_const_normalize((TapeConst){ .value = value.imm, .is_unsigned = (uint8_t)is_unsigned, .is_wide = (uint8_t)wide });
        }
    }
    // No integer constant where a block object's array may be variable: its size, evaluated (c_tape_vla.c).
    if (!read && cc->vla_suffix == 1u && cc->record_bodies == 0)
    {
        read = tape_cc_vla_count(cc, start, result);
    }
    else if (!read && cc->vla_suffix == 2u)
    {
        read = tape_cc_vla_parameter(cc, start, result);
    }
    return read;
}

#endif
