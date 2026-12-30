// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The parts of an operand that isn't evaluated which have no say in its type (#5564, #6202). `sizeof((int[]){ 1, nope })` is 8 whatever the list
// has, but every name in it has to be declared, and every operator needs operands that it takes (C17 6.5.1p2). So each expression there is
// asked for its type, which refuses what the evaluator would, and declares what stands in it, in the text's order:
//   - wf_type_operand: an expression, as what __builtin_choose_expr leaves out
//   - wf_type_initializer: an initializer, by the one walk that says where each value goes (compiler/lower_initializer.c)
//   - wf_type_values_cold: some builtins' arguments, and the values that an initializer has no place for, which nobody evaluates anywhere
//   - wf_type_statements_cold: the statements of a statement expression in front of the one with its value
// Part of compiler/lower.c's unit, behind the walk of initializers.
#pragma once

#include <buster/compiler/engine.h>

// The expression [p, end), if there is one.
BUSTER_WF_COLD
static void wf_type_clause_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    if (p < end)
    {
        wf_type_operand(eng, p, end);
    }
}

// The expression [s, end) initializes an object of the type TO.
BUSTER_WF_COLD
static void wf_type_value_for_cold(WfEngine* eng, uint32_t to, uint32_t s, uint32_t end)
{
    const WfExprInfo x = wf_infer_expr_type_cold(eng, s, end, NULL);
    to = wf_ty_strip_bitfield(to);
    if (eng->failed)
    {
        // It is refused already.
    }
    else if (x.type.word == BUSTER_WF_TY_OV_SENTINEL)
    {
        (void)wf_type_settled_cold(eng, x, wf_type_make(to, 0u)); // the object says which one it is
    }
    else
    {
        const WfExprInfo from = wf_expr_null_constant_cold(eng, to, wf_expr_convert(eng, x), s, end);
        (void)(wf_convert_may_fail(to, from.type.word) && wf_convert_invalid_cold(eng, to, from.type.word, (from.flags & BUSTER_WF_EXPR_NULL_POINTER) != 0u));
        if (eng->local_scope_depth == 0u && !eng->failed)
        {
            // The object has static storage duration, so its values are constants (C17 6.5.2.5p3).
            const WfConst c = wf_const_expr_cold(eng, s, end);
            if (!wf_const_known(&c))
            {
                wf_ce_refuse_cold(eng, c.name, c.reason);
            }
        }
    }
}

// The initializer [p, end) of an object of the type TY, which nobody makes.
BUSTER_WF_COLD
static void wf_type_initializer_cold(WfEngine* eng, uint32_t ty, uint32_t p, uint32_t end)
{
    const uint32_t note_from = eng->init_note_from;
    const uint32_t note_count = eng->init_note_count;
    WfInitWalk w = wf_init_begin_cold(eng, WF_INIT_TYPES, 0, wf_ty_unatomic(eng, ty));
    WfInitItem item;
    eng->init_note_from = note_count;
    while (wf_init_next(eng, &w, &p, end, end, &item))
    {
        if (item.kind == WF_INIT_VALUE)
        {
            const uint32_t behind = item.e != 0u ? item.e : wf_init_value_end(eng->tile, item.s, end, item.whole);
            if (behind > item.s)
            {
                wf_type_value_for_cold(eng, item.ty, item.s, behind);
            }
            p = wf_init_behind_value(eng, item.s, behind, end, item.whole);
        }
    }
    wf_init_end(eng, &w);
    eng->init_note_from = note_from;
    wf_init_note_rewind(eng, note_count);
}

// The values [p, end) with commas between them, in braces or not. C17 6.7.9p2 forbids those that have no place in their object; clang and gcc
// only warn, but read them.
BUSTER_WF_COLD
static void wf_type_values_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    while (p < end && !eng->failed)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_DOT && kinds[p + 1u] == WF_TOK_IDENT)
        {
            p += 2u;
        }
        else if (k == WF_TOK_LBRACKET)
        {
            p = wf_group_end(kinds, p, end);
        }
        else if (k == WF_TOK_LBRACE || k == WF_TOK_RBRACE || k == WF_TOK_COMMA || k == WF_TOK_ASSIGN || k == WF_TOK_RAW_BYTES)
        {
            p += 1u;
        }
        else
        {
            const uint32_t behind = wf_list_value_end_cold(kinds, p, end);
            wf_type_clause_cold(eng, p, behind);
            p = behind > p ? behind : p + 1u;
        }
    }
}

// The label ID, which something names that isn't evaluated.
BUSTER_WF_COLD
static void wf_type_label_name_cold(WfEngine* eng, uint32_t id)
{
    if (eng->jumps.end != 0u)
    {
        (void)wf_jump_labels_cold(eng);
        if (wf_jump_name_cold(eng, id)->definitions == 0u && wf_checks_on(eng))
        {
            wf_fail_undeclared_cold(eng, id, "use of undeclared label");
        }
    }
}

// The condition [p, end) of the statement of KIND, which can have none in a `for` (C17 6.8.4.1p1, 6.8.4.2p1, 6.8.5p2).
BUSTER_WF_COLD
static void wf_type_condition_cold(WfEngine* eng, uint8_t kind, uint32_t p, uint32_t end)
{
    if (p < end)
    {
        const uint32_t type = wf_ty_strip_bitfield(wf_expr_convert(eng, wf_infer_expr_type_cold(eng, p, end, NULL)).type.word);
        const bool chooses = kind == WF_TOK_KW_SWITCH;
        (void)(!eng->failed && wf_operand_invalid_cold(eng, type, chooses ? WF_OPERAND_INTEGER : WF_OPERAND_SCALAR, chooses ? BUSTER_WF_SWITCH_KEY_ERROR : BUSTER_WF_VEC_CAST_ERROR));
    }
}

// The value [p, end) of a `return`, if it has one (C17 6.8.6.4).
BUSTER_WF_COLD
static void wf_type_return_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint32_t to = eng->fn_ret_type;
    const bool nothing = (to & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID;
    if (p == end)
    {
        if (!nothing)
        {
            wf_fail_return_cold(eng, false);
        }
    }
    else if (nothing)
    {
        const uint32_t type = wf_infer_expr_type_cold(eng, p, end, NULL).type.word;
        if (!eng->failed && (type & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) != BUSTER_WF_TY_VOID)
        {
            wf_fail_return_cold(eng, true);
        }
    }
    else
    {
        wf_type_value_for_cold(eng, to, p, end);
    }
}

// The operands of the `asm` [p, end): each is in parentheses behind its constraint.
BUSTER_WF_COLD
static void wf_type_asm_operands_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    while (p + 1u < end)
    {
        const bool operand = kinds[p] == WF_TOK_STR && kinds[p + 1u] == WF_TOK_LPAREN;
        const uint32_t behind = operand ? wf_group_end(kinds, p + 1u, end) : p + 1u;
        wf_type_clause_cold(eng, p + 2u, operand ? behind - 1u : p + 2u);
        p = behind;
    }
}

// The scopes that are open while statements are read: each ends at a token, with the names that it has declared.
#define BUSTER_WF_UNREAD_SCOPES 128u
typedef struct WfUnreadScope WfUnreadScope;
struct WfUnreadScope
{
    uint32_t end;
    WfNames names;
};

// Reads the header of the `for` whose `(` is at LPAREN, and returns the token behind its `)`.
BUSTER_WF_COLD
static uint32_t wf_type_for_header_cold(WfEngine* eng, uint32_t lparen, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t behind = wf_group_end(kinds, lparen, end);
    const uint32_t close = behind - 1u;
    const uint32_t first = wf_find_outside(kinds, lparen + 1u, close, WF_TOK_SEMI);
    const uint32_t second = first < close ? wf_find_outside(kinds, first + 1u, close, WF_TOK_SEMI) : close;
    if (wf_stmt_kind_cold(eng, lparen + 1u, first) == WF_STMT_DECLARATION)
    {
        wf_stmt_expr_declare_cold(eng, lparen + 1u, first);
    }
    else
    {
        wf_type_clause_cold(eng, lparen + 1u, first);
    }
    wf_type_condition_cold(eng, WF_TOK_KW_FOR, first + 1u, second);
    wf_type_clause_cold(eng, second + 1u, close);
    return behind;
}

// Reads the label at P, `case 1 ... 3:` and `default:` too, and returns the token behind its `:`.
BUSTER_WF_COLD
static uint32_t wf_type_label_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t colon = wf_find_outside(kinds, p + 1u, end, WF_TOK_COLON);
    if (kinds[p] == WF_TOK_KW_CASE)
    {
        uint32_t dots = p + 1u;
        while (dots < colon && !(kinds[dots] == WF_TOK_DOT && kinds[dots + 1u] == WF_TOK_DOT))
        {
            dots += 1u;
        }
        wf_type_clause_cold(eng, p + 1u, dots);
        wf_type_clause_cold(eng, dots + 3u, colon);
    }
    return colon + 1u;
}

// Reads the statements [p, end) for the types of their expressions, with the scopes that they have.
BUSTER_WF_COLD
static void wf_type_statements_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    WfUnreadScope scopes[BUSTER_WF_UNREAD_SCOPES];
    uint32_t depth = 0u;
    while (p < end && !eng->failed)
    {
        const uint8_t k = kinds[p];
        const bool controls = k == WF_TOK_KW_IF || k == WF_TOK_KW_WHILE || k == WF_TOK_KW_SWITCH || k == WF_TOK_KW_FOR;
        if (k == WF_TOK_LBRACE || k == WF_TOK_KW_DO || controls)
        {
            if (depth == BUSTER_WF_UNREAD_SCOPES)
            {
                wf_fail_limit_cold(eng, "too many statements inside one another in an operand that is not evaluated");
            }
            else
            {
                scopes[depth] = (WfUnreadScope){
                    .end = k == WF_TOK_LBRACE ? wf_group_end(kinds, p, end) : wf_whole_stmt_end_cold(eng, p, end),
                    .names = wf_names_now(eng),
                };
                depth += 1u;
            }
        }
        if (k == WF_TOK_KW_FOR)
        {
            p = wf_type_for_header_cold(eng, p + 1u, end);
        }
        else if (controls)
        {
            const uint32_t behind = wf_group_end(kinds, p + 1u, end);
            wf_type_condition_cold(eng, k, p + 2u, behind - 1u);
            p = behind;
        }
        else if (k == WF_TOK_KW_CASE || k == WF_TOK_KW_DEFAULT || (k == WF_TOK_IDENT && kinds[p + 1u] == WF_TOK_COLON))
        {
            p = wf_type_label_cold(eng, p, end);
        }
        else if (k == WF_TOK_LBRACE || k == WF_TOK_RBRACE || k == WF_TOK_KW_DO || k == WF_TOK_KW_ELSE || k == WF_TOK_SEMI || k == WF_TOK_PRAGMA_PACK)
        {
            p += 1u;
        }
        else
        {
            const uint32_t next = wf_stmt_end_cold(kinds, p, end);
            const WfStmtKind kind = wf_stmt_kind_cold(eng, p, next);
            if (kind == WF_STMT_DECLARATION)
            {
                wf_stmt_expr_declare_cold(eng, p, next - 1u);
            }
            else if (kind == WF_STMT_EXPRESSION)
            {
                wf_type_operand(eng, p, next - 1u);
            }
            else if (k == WF_TOK_KW_RETURN)
            {
                wf_type_return_cold(eng, p + 1u, next - 1u);
            }
            else if (k == WF_TOK_KW_GOTO && kinds[p + 1u] == WF_TOK_IDENT)
            {
                wf_type_label_name_cold(eng, eng->tile->data[p + 1u]);
            }
            else if (k == WF_TOK_KW_GOTO)
            {
                wf_type_clause_cold(eng, p + 1u, next - 1u);
            }
            else if (k == WF_TOK_KW_ASM)
            {
                wf_type_asm_operands_cold(eng, p, next);
            }
            p = next;
        }
        while (depth != 0u && p >= scopes[depth - 1u].end)
        {
            depth -= 1u;
            wf_names_take_back(eng, scopes[depth].names);
        }
    }
    if (depth != 0u)
    {
        wf_names_take_back(eng, scopes[0].names);
    }
}
