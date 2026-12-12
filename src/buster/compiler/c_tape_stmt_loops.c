// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Loops inside statement expressions (#4243): while, do and for, with break and continue that stay inside the
// statement expression. The engine of c_tape_cc.c reads a statement expression's statements inside the expression
// machine, a control record (TapeStmtControl) for each open statement; a loop is one more, and its condition and its
// step are frames of the engine (TAPE_OP_PAREN with token TAPE_KW_WHILE or TAPE_KW_FOR), as an if's condition is.
// Before a loop the values of the expression around it leave their registers, as before an if or a do, so that every
// jump of the loop meets them in one place.
// - while (C) S: C's start is the loop's top. Its false jumps and the breaks are the exits, and S ends with a jump
//   back to the top, where a continue jumps too.
// - do S while (C); (the engine's do): a break jumps past C, a continue to C's start.
// - for (I; C; E) S: I is read as a statement, in the for's own scope. C's start is the condition's place, and its
//   false jumps and the breaks are the exits. E is placed after C, behind a jump around it into S, and ends with a jump
//   back to C. S ends with a jump back to E (to C where E is empty), where a continue jumps too. No token is read
//   twice; each turn of such a loop takes one jump more than the statement machine's, which reads E again after S.
// A break or continue that would leave the statement expression, and a loop whose condition is the constant false
// (whose body clang's code keeps: TapeCC.unreached_kept), leave the unit. A statement expression holds no cleanup or
// variable length array (they leave), so a jump crosses nothing it must undo.

#define BUSTER_TAPE_LOOP_STATEMENTS 0u // the engine reads on: the next statement, or a loop's body
#define BUSTER_TAPE_LOOP_EXPRESSION 1u // an expression is read next: a condition, a step
#define BUSTER_TAPE_LOOP_COMPLETED 2u  // the statement ended: a break, a continue

static inline bool tape_cc_stmt_loop_is(uint32_t kind)
{
    return kind == TAPE_SC_WHILE_BODY || kind == TAPE_SC_DO_BODY || kind == TAPE_SC_FOR_BODY;
}

// A statement expression's while, for, break or continue (the current token): the loop's record opened, or the jump
// made. What the engine reads next.
static __attribute__((noinline, cold)) uint32_t tape_cc_stmt_loop_open(TapeCC* cc, TapeStmtExpr* s, uint32_t kind)
{
    uint32_t next = BUSTER_TAPE_LOOP_STATEMENTS;
    cc->pos += 1;
    if (kind == TAPE_KW_BREAK || kind == TAPE_KW_CONTINUE)
    {
        // The innermost loop of this statement expression's.
        uint32_t at = s->control_count;
        while (at != 0 && !tape_cc_stmt_loop_is(s->controls[at - 1u].kind))
        {
            at -= 1;
        }
        if (at == 0)
        {
            tape_cc_bail(cc, "a break or continue out of a statement expression");
        }
        else
        {
            TapeStmtControl* const loop = s->controls + at - 1u;
            if (kind == TAPE_KW_BREAK)
            {
                loop->chain = tape_cc_jump(cc, loop->chain);
            }
            else if (loop->kind == TAPE_SC_DO_BODY)
            {
                // (A do's continues wait for its condition's start: their chain is in undo_mark, which only a block's
                // record uses.)
                loop->undo_mark = tape_cc_jump(cc, loop->undo_mark);
            }
            else
            {
                tape_cc_jump_back(cc, loop->top);
            }
            tape_cc_expect(cc, TAPE_SEMI, kind == TAPE_KW_BREAK ? "expected ; after break" : "expected ; after continue");
            cc->unreachable = 1u;
            next = BUSTER_TAPE_LOOP_COMPLETED;
        }
    }
    else if (s->control_count >= BUSTER_TAPE_STMT_EXPR_CONTROLS)
    {
        tape_cc_bail(cc, "a statement expression nested too deep for the path");
    }
    else
    {
        tape_cc_spill_all(cc, cc->values + 1, cc->vtop);
        tape_cc_expect(cc, TAPE_LPAREN, kind == TAPE_KW_WHILE ? "expected ( after while" : "expected ( after for");
        if (kind == TAPE_KW_WHILE)
        {
            s->controls[s->control_count] = (TapeStmtControl){ .kind = TAPE_SC_WHILE_HEAD, .reach = (uint16_t)cc->unreachable, .top = tape_cc_here(cc) };
            s->control_count += 1;
            tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_KW_WHILE });
            cc->last = 0;
            next = BUSTER_TAPE_LOOP_EXPRESSION;
        }
        else
        {
            // The for's own scope holds its first clause's declaration; the clause is read as a statement.
            s->controls[s->control_count] = (TapeStmtControl){ .kind = TAPE_SC_FOR_INIT, .reach = (uint16_t)cc->unreachable, .undo_mark = cc->undo_count };
            s->control_count += 1;
            cc->scope_depth += 1;
        }
    }
    return next;
}

// A while's or a for's condition, in flags (`v`, the top value): its false jumps are the loop's exits. The loop's record
// is `c`.
static void tape_cc_stmt_loop_test(TapeCC* cc, TapeStmtControl* c, TapeValue* v)
{
    const uint32_t constant = BUSTER_TAPE_CONDITION_CONSTANT(v);
    if (constant == BUSTER_TAPE_CONDITION_FALSE)
    {
        tape_cc_bail(cc, "a loop in a statement expression whose condition is the constant false");
    }
    else
    {
        c->chain = tape_cc_flags_branch_false(cc, v);
        c->reach = (uint16_t)(c->reach | (constant << BUSTER_TAPE_REACH_CONDITION_SHIFT));
    }
    cc->vtop -= 1;
}

// A for's second `;` taken (`c` its record, its condition's place in c->top): its step, where it has one, is read next
// behind a jump around it (TAPE_OP_PAREN with token TAPE_KW_FOR: a, the condition's place; b, the jump's chain), or
// its body.
static uint32_t tape_cc_stmt_loop_step(TapeCC* cc, TapeStmtControl* c)
{
    uint32_t next = BUSTER_TAPE_LOOP_STATEMENTS;
    const uint32_t condition = c->top;
    c->kind = TAPE_SC_FOR_BODY;
    if (tape_cc_peek(cc, 0) == TAPE_RPAREN)
    {
        cc->pos += 1;
    }
    else
    {
        const uint32_t around = tape_cc_jump(cc, 0);
        c->top = tape_cc_here(cc);
        tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_KW_FOR, .a = condition, .b = around });
        cc->last = 0;
        next = BUSTER_TAPE_LOOP_EXPRESSION;
    }
    return next;
}

// A for's first clause ended (`c` its record): its condition is read next, or, where it has none, its step.
static __attribute__((noinline, cold)) uint32_t tape_cc_stmt_loop_init_end(TapeCC* cc, TapeStmtExpr* s, TapeStmtControl* c)
{
    uint32_t next = BUSTER_TAPE_LOOP_EXPRESSION;
    c->kind = TAPE_SC_FOR_COND;
    c->top = tape_cc_here(cc);
    s->declaring = 0;
    cc->last = 0;
    if (tape_cc_peek(cc, 0) == TAPE_SEMI)
    {
        // No condition: always true.
        cc->pos += 1;
        c->reach = (uint16_t)(c->reach | (BUSTER_TAPE_CONDITION_TRUE << BUSTER_TAPE_REACH_CONDITION_SHIFT));
        next = tape_cc_stmt_loop_step(cc, c);
    }
    return next;
}

// A for's condition ended at its `;` (the current token; the condition the top value): its test, then its step.
static __attribute__((noinline, cold)) uint32_t tape_cc_stmt_loop_condition(TapeCC* cc, TapeStmtControl* c)
{
    uint32_t next = BUSTER_TAPE_LOOP_STATEMENTS;
    TapeValue* const v = cc->vtop;
    cc->pos += 1;
    if (__builtin_expect(BUSTER_TAPE_CONDITION_QUESTIONED(cc), 0))
    {
        tape_cc_bail_warning(cc, BUSTER_TAPE_CONDITION_QUESTIONED_REASON);
    }
    BUSTER_TAPE_WALL_TRUTH(cc, cc->last);
    const uint32_t cls = tape_cc_decay_truth(cc, v);
    if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR))
    {
        tape_cc_bail(cc, "a condition of a type that isn't scalar");
    }
    else
    {
        tape_cc_to_flags(cc, v, cls);
        tape_cc_stmt_loop_test(cc, c, v);
        next = tape_cc_stmt_loop_step(cc, c);
    }
    return next;
}

// A for's step ended at its `)` (`op` its frame, the step the top value): dropped, and a jump back to the condition;
// the body follows the jump around the step.
static __attribute__((noinline, cold)) void tape_cc_stmt_loop_step_end(TapeCC* cc, const TapeOp* op)
{
    if (__builtin_expect(BUSTER_TAPE_DISCARDED(cc), 0))
    {
        tape_cc_bail_warning(cc, "a for's step without an effect (-Wunused-value)");
    }
    if (cc->vtop->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, cc->vtop);
    }
    tape_cc_discard(cc, cc->vtop);
    cc->vtop -= 1;
    tape_cc_jump_back(cc, op->a);
    tape_cc_patch_chain(cc, op->b, tape_cc_here(cc));
}

// A while's or a for's body ended (`c` its record, the top one): a jump back, the exits here, and the for's scope
// closed. Past it where it was reached, unless its condition is always true and nothing breaks out.
static __attribute__((noinline, cold)) void tape_cc_stmt_loop_end(TapeCC* cc, TapeStmtExpr* s, TapeStmtControl* c)
{
    const uint32_t entry = c->reach & BUSTER_TAPE_REACH_ENTRY;
    const uint32_t condition = ((uint32_t)c->reach >> BUSTER_TAPE_REACH_CONDITION_SHIFT) & 3u;
    tape_cc_jump_back(cc, c->top);
    cc->unreachable = entry | (uint32_t)(condition == BUSTER_TAPE_CONDITION_TRUE && c->chain == 0);
    tape_cc_patch_chain(cc, c->chain, tape_cc_here(cc));
    if (c->kind == TAPE_SC_FOR_BODY)
    {
        tape_cc_scope_close(cc, c->undo_mark);
#if BUSTER_TAPE_DWARF
        tape_dwarf_scope_end(cc);
#endif
        cc->scope_depth -= 1;
    }
    s->control_count -= 1;
}

// A do's body ended (`c` its record): its continues land at its condition's start, which they reach.
static __attribute__((noinline, cold)) void tape_cc_stmt_loop_do_condition(TapeCC* cc, TapeStmtControl* c)
{
    if (c->undo_mark != 0)
    {
        tape_cc_patch_chain(cc, c->undo_mark, tape_cc_here(cc));
        cc->unreachable &= (uint32_t)c->reach & BUSTER_TAPE_REACH_ENTRY;
    }
}

// A do's condition made (`c` its record): its breaks land past it, which they reach.
static __attribute__((noinline, cold)) void tape_cc_stmt_loop_do_end(TapeCC* cc, const TapeStmtControl* c)
{
    if (c->chain != 0)
    {
        tape_cc_patch_chain(cc, c->chain, tape_cc_here(cc));
        cc->unreachable &= (uint32_t)c->reach & BUSTER_TAPE_REACH_ENTRY;
    }
}
