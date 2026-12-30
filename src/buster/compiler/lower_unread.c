// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The parts of an operand that isn't evaluated which have no say in its type (#5564, #6202). `sizeof((int[]){ 1, nope })` is 8 whatever the list
// has, but every name in it has to be declared, and every operator needs operands that it takes (C17 6.5.1p2). So each expression there is
// asked for its type, which refuses what the evaluator would, and declares what stands in it, in the text's order:
//   - wf_type_operand: an expression, as what __builtin_choose_expr leaves out
//   - wf_type_initializer: an initializer, by the one walk that says where each value goes (compiler/lower_initializer.c)
//   - wf_type_statements_cold: the statements of a statement expression in front of the one with its value
// Part of compiler/lower.c's unit, behind the walk of initializers.
#pragma once

#include <buster/compiler/engine.h>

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
                wf_const_refuse_cold(eng, &c);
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
    const uint32_t start = p;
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
    if (!eng->failed)
    {
        wf_declare_operand(eng, start, end); // what stands in values without a place
    }
}

// The expression in the parentheses at LPAREN, or an empty clause of a `for`, up to END.
BUSTER_WF_COLD
static void wf_type_clause_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    if (p < end)
    {
        wf_type_operand(eng, p, end);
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
    wf_type_clause_cold(eng, first + 1u, second);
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
            wf_type_clause_cold(eng, p + 2u, behind - 1u);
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
                wf_type_clause_cold(eng, p + 1u, next - 1u);
            }
            else
            {
                wf_declare_operand(eng, p, next); // `asm`, `goto`, `break`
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
