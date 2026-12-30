// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The parts of an operand that isn't evaluated which have no say in its type (#5564, #6202). `sizeof((int[]){ 1, nope })` is 8 whatever the list
// has, but every name in it has to be declared, and every operator needs operands that it takes (C17 6.5.1p2). So each expression there is
// asked for its type, which refuses what the evaluator would, and declares what stands in it, in the text's order:
//   - wf_type_operand: an expression, as what __builtin_choose_expr leaves out
//   - wf_type_initializer: an initializer, by the one walk that says where each value goes (compiler/lower_initializer.c)
//   - wf_type_values_cold: some builtins' arguments, and the values that an initializer has no place for, which nobody evaluates anywhere
//   - wf_type_statement_cold: a statement of a statement expression in front of the one with its value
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

// The expression [s, end) initializes an object of the type TO, whose values have to be constants if it is STATIC (C17 6.5.2.5p3, 6.7.9p4).
BUSTER_WF_COLD
static void wf_type_value_for_cold(WfEngine* eng, uint32_t to, uint32_t s, uint32_t end, bool is_static)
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
        if (is_static && !eng->failed)
        {
            const WfConst c = wf_const_expr_cold(eng, s, end);
            if (!wf_const_known(&c))
            {
                wf_ce_refuse_cold(eng, c.name, c.reason);
            }
        }
    }
}

// The initializer [p, end) of an object of the type TY, which nobody makes. A file's literal and a `static` object have constant values.
BUSTER_WF_COLD
static void wf_type_initializer_cold(WfEngine* eng, uint32_t ty, uint32_t p, uint32_t end, bool is_static)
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
                wf_type_value_for_cold(eng, item.ty, item.s, behind, is_static);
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
        if (kinds[p + 1u] == (k == WF_TOK_DOT ? WF_TOK_IDENT : WF_TOK_COLON) && (k == WF_TOK_DOT || k == WF_TOK_IDENT)) // `.a =` or `a:`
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

// The label ID, which something names or, if DEFINES, defines in text that isn't evaluated: a function has one of each name (C17 6.8.1p3, 6.8.6.1p1).
BUSTER_WF_COLD
static void wf_type_label_cold(WfEngine* eng, uint32_t id, bool defines)
{
    if (eng->jumps.end != 0u)
    {
        (void)wf_jump_labels_cold(eng);
        const uint32_t definitions = wf_jump_name_cold(eng, id)->definitions;
        if ((defines ? definitions > 1u : definitions == 0u) && wf_checks_on(eng))
        {
            wf_fail_undeclared_cold(eng, id, defines ? "redefinition of label" : "use of undeclared label");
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
        wf_type_value_for_cold(eng, to, p, end, false);
    }
}

// The operands of the `asm` [p, end): each is in parentheses behind its constraint. The labels of an `asm goto` stand behind the fourth colon.
BUSTER_WF_COLD
static void wf_type_asm_operands_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t colons = 0u;
    while (p + 1u < end)
    {
        const bool operand = kinds[p] == WF_TOK_STR && kinds[p + 1u] == WF_TOK_LPAREN;
        colons += kinds[p] == WF_TOK_COLON ? 1u : 0u;
        if (colons >= 4u && kinds[p] == WF_TOK_IDENT)
        {
            wf_type_label_cold(eng, eng->tile->data[p], false);
        }
        const uint32_t behind = operand ? wf_group_end(kinds, p + 1u, end) : p + 1u;
        wf_type_clause_cold(eng, p + 2u, operand ? behind - 1u : p + 2u);
        p = behind;
    }
}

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
static uint32_t wf_type_labeled_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t colon = wf_find_outside(kinds, p + 1u, end, WF_TOK_COLON);
    if (kinds[p] == WF_TOK_KW_CASE)
    {
        uint32_t dots = wf_find_outside(kinds, p + 1u, colon, WF_TOK_DOT);
        while (dots < colon && kinds[dots + 1u] != WF_TOK_DOT)
        {
            dots = wf_find_outside(kinds, dots + 1u, colon, WF_TOK_DOT); // that one was a member's
        }
        uint32_t next = p + 1u;
        (void)wf_eval_const_expr_cold(eng, p + 1u, dots, &next);
        if (dots < colon && !eng->failed)
        {
            (void)wf_eval_const_expr_cold(eng, dots + 3u, colon, &next);
        }
    }
    else if (kinds[p] == WF_TOK_IDENT)
    {
        wf_type_label_cold(eng, eng->tile->data[p], true);
    }
    return colon + 1u;
}

// Reads the statement at P that controls no other and isn't empty, and returns the token behind its `;`.
BUSTER_WF_COLD
static uint32_t wf_type_simple_statement_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint8_t k = kinds[p];
    const uint32_t next = k == WF_TOK_KW_STATIC_ASSERT ? wf_static_assert_cold(eng, p, end) : wf_stmt_end_cold(kinds, p, end);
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
        wf_type_label_cold(eng, eng->tile->data[p + 1u], false);
    }
    else if (k == WF_TOK_KW_GOTO)
    {
        wf_type_clause_cold(eng, p + 1u, next - 1u);
    }
    else if (k == WF_TOK_KW_ASM)
    {
        wf_type_asm_operands_cold(eng, p, next);
    }
    return next;
}

// Opens a statement or block of KIND at the start of a statement. What stands in tail position, as the second `while` in `while (a) while (b) ;`, ends
// with the one around it and gets its frame, so that a chain of them or of `else if` needs one frame. NULL (the compile failed) if there is no room.
BUSTER_WF_COLD
static WfUnreadFrame* wf_unread_open_cold(WfEngine* eng, uint32_t base, uint8_t kind)
{
    if (eng->unread == NULL)
    {
        eng->unread = (WfUnreadFrame*)wf_slab_alloc(&eng->slab, BUSTER_WF_UNREAD_FRAMES * sizeof(WfUnreadFrame), 64u);
    }
    WfUnreadFrame* frame = NULL;
    if (eng->unread_count > base && eng->unread[eng->unread_count - 1u].kind == WF_UNREAD_TAIL && kind != WF_UNREAD_BLOCK)
    {
        frame = &eng->unread[eng->unread_count - 1u];
    }
    else if (eng->unread != NULL && eng->unread_count < BUSTER_WF_UNREAD_FRAMES)
    {
        const WfNames names = wf_names_now(eng);
        frame = &eng->unread[eng->unread_count];
        frame->binds = names.binds;
        frame->tags = names.tags;
        eng->unread_count += 1u;
    }
    else
    {
        wf_fail_limit_cold(eng, "too many statements inside one another in an operand that is not evaluated");
    }
    if (frame != NULL)
    {
        frame->kind = kind;
    }
    return frame;
}

// The statement that a frame controls begins: it is a scope of its own (C17 6.8.4p3, 6.8.5p5).
static inline void wf_unread_enter(const WfEngine* eng, WfUnreadFrame* frame)
{
    const WfNames names = wf_names_now(eng);
    frame->inner_binds = names.binds;
    frame->inner_tags = names.tags;
}

// A statement has ended at token P: so have those that end with it. An `else` begins another one, and *ENDED is false then. Returns the token behind.
BUSTER_WF_COLD
static uint32_t wf_unread_end_cold(WfEngine* eng, uint32_t base, uint32_t p, uint32_t end, bool* ended)
{
    const uint8_t* const kinds = eng->tile->kind;
    while (*ended && !eng->failed && eng->unread_count > base && eng->unread[eng->unread_count - 1u].kind != WF_UNREAD_BLOCK)
    {
        WfUnreadFrame* const frame = &eng->unread[eng->unread_count - 1u];
        const uint8_t next = p < end ? kinds[p] : (uint8_t)WF_TOK_EOF;
        wf_names_take_back(eng, (WfNames){ .binds = frame->inner_binds, .tags = frame->inner_tags });
        if (frame->kind == WF_UNREAD_THEN && next == WF_TOK_KW_ELSE)
        {
            frame->kind = WF_UNREAD_TAIL;
            p += 1u;
            *ended = false;
        }
        else
        {
            if (frame->kind == WF_UNREAD_DO && next == WF_TOK_KW_WHILE)
            {
                const uint32_t behind = wf_group_end(kinds, p + 1u, end);
                wf_type_condition_cold(eng, WF_TOK_KW_WHILE, p + 2u, behind - 1u);
                p = behind + (behind < end && kinds[behind] == WF_TOK_SEMI ? 1u : 0u);
            }
            eng->unread_count -= 1u;
            wf_names_take_back(eng, (WfNames){ .binds = frame->binds, .tags = frame->tags });
        }
    }
    return p;
}

// Reads the statement at P, which nobody evaluates, with all that it controls, for the types of its expressions, and returns the token behind it. No reader
// looks ahead for a statement's end: the frames say what ends where one does.
BUSTER_WF_COLD
static uint32_t wf_type_statement_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t base = eng->unread_count;
    const WfNames names = wf_names_now(eng);
    bool done = false;
    while (!done && p < end && !eng->failed)
    {
        eng->jumps.stmt_steps += 1u;
        const uint8_t k = kinds[p];
        const bool head = k == WF_TOK_KW_IF || k == WF_TOK_KW_WHILE || k == WF_TOK_KW_SWITCH || k == WF_TOK_KW_FOR;
        bool ended = false;
        if (k == WF_TOK_LBRACE)
        {
            (void)wf_unread_open_cold(eng, base, WF_UNREAD_BLOCK);
            p += 1u;
        }
        else if (k == WF_TOK_RBRACE)
        {
            // The names of a block that ends, and of what the text leaves open in it.
            bool block = false;
            while (!block && eng->unread_count > base)
            {
                eng->unread_count -= 1u;
                const WfUnreadFrame* const frame = &eng->unread[eng->unread_count];
                block = frame->kind == WF_UNREAD_BLOCK;
                wf_names_take_back(eng, (WfNames){ .binds = frame->binds, .tags = frame->tags });
            }
            p += 1u;
            ended = true;
        }
        else if (head || k == WF_TOK_KW_DO)
        {
            WfUnreadFrame* const frame = wf_unread_open_cold(eng, base, k == WF_TOK_KW_IF ? WF_UNREAD_THEN : k == WF_TOK_KW_DO ? WF_UNREAD_DO : WF_UNREAD_TAIL);
            const uint32_t behind = head ? wf_group_end(kinds, p + 1u, end) : p + 1u;
            if (k == WF_TOK_KW_FOR)
            {
                (void)wf_type_for_header_cold(eng, p + 1u, end);
            }
            else if (head)
            {
                wf_type_condition_cold(eng, k, p + 2u, behind - 1u);
            }
            if (frame != NULL)
            {
                wf_unread_enter(eng, frame);
            }
            p = behind;
        }
        else if (k == WF_TOK_KW_CASE || k == WF_TOK_KW_DEFAULT || (k == WF_TOK_IDENT && kinds[p + 1u] == WF_TOK_COLON))
        {
            p = wf_type_labeled_cold(eng, p, end);
        }
        else if (k == WF_TOK_PRAGMA_PACK)
        {
            p += 1u;
        }
        else
        {
            p = k == WF_TOK_SEMI ? p + 1u : wf_type_simple_statement_cold(eng, p, end);
            ended = true;
        }
        p = wf_unread_end_cold(eng, base, p, end, &ended);
        done = ended && eng->unread_count == base;
    }
    if (eng->unread_count != base)
    {
        eng->unread_count = base;
        wf_names_take_back(eng, names);
    }
    return eng->failed ? end : p;
}
