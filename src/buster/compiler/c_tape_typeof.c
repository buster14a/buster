// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// typeof of an expression or a type name, and __auto_type (#4249, #4243's step 2). Included by c_tape_cc.c.
//
// The specifier reader can't read an expression: the expression engine reads type names, which read specifiers, and
// the style has no recursion. So a typeof's operand (or an __auto_type's initializer) is typed before the specifiers
// that hold it are read, by the engine in code that isn't kept (tape_cc_dead_enter, as sizeof's operand), and its type
// is handed to the specifier reader by the typeof's own token: TapeCC.typeofs keys a window position to a type
// (tape_cc_typeof_find), and tape_cc_typeof_specifier takes it there.
//
// Two places type ahead:
//   - a declaration whose type specifier is typeof or __auto_type, at file scope, in a block or in a for statement's
//     head: the specifier reader leaves with tape_cc_typeof_wanted, which tape_cc_declaration alone looks for (one
//     test where the specifiers took the slow reader); tape_cc_typeof_retry, the statement's code, which the engine
//     never calls, reads the operand with tape_cc_expr and the specifiers again from the declaration's first token;
//   - inside an expression, a cast's or a compound literal's `(typeof(`, `sizeof(typeof(` and `_Alignof(typeof(`,
//     and a statement expression's `__auto_type` (tape_cc_typeof_open): a frame of the engine (TAPE_OP_PAREN, token
//     TAPE_KW_AUTO_TYPE) reads the operand, and its end (tape_cc_typeof_close) records the type and puts the engine
//     back at the construct's first token, which it reads again with the type known. The tokens from that first one
//     are held while the frame is open (TapeCC.hold), so the window keeps them.
//
// Anything else (a typeof after other specifiers in a cast, in a parameter's or a member's type, in a _Generic's association,
// a typeof inside a typeof's type name) leaves the unit as before. The operand is never generated: one of a variably
// modified type (a block's variable length array since #4244, or a pointer to one) leaves (tape_cc_typeof_variable),
// since clang evaluates it and the full pipeline drops its effects (#4296).

#ifndef BUSTER_C_TAPE_TYPEOF_C
#define BUSTER_C_TAPE_TYPEOF_C

// The type read ahead for the typeof or __auto_type at `at`, or NULL. (A window's positions and a replayed run's, a
// for's third expression or a set-aside body, are told apart by the tokens' array.)
static const TapeTypeof* tape_cc_typeof_find(const TapeCC* cc, uint32_t at)
{
    const TapeTypeof* found = NULL;
    const uint32_t count = cc->typeof_count < BUSTER_TAPE_TYPEOFS ? cc->typeof_count : BUSTER_TAPE_TYPEOFS;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const TapeTypeof* const entry = cc->typeofs + i;
        if (entry->at == at && entry->kinds == cc->kinds)
        {
            found = entry;
        }
    }
    return found;
}

static void tape_cc_typeof_record(TapeCC* cc, uint32_t at, uint32_t end, uint32_t type, uint32_t own_const)
{
    cc->typeofs[cc->typeof_count % BUSTER_TAPE_TYPEOFS] = (TapeTypeof){ .at = at, .end = end, .type = type, .own_const = own_const, .kinds = cc->kinds };
    cc->typeof_count += 1;
}

// The window moved `keep` tokens down (tape_cc_refill). A position it dropped wraps past any token's.
static __attribute__((noinline, cold)) void tape_cc_typeof_shift(TapeCC* cc, uint32_t keep)
{
    const uint32_t count = cc->typeof_count < BUSTER_TAPE_TYPEOFS ? cc->typeof_count : BUSTER_TAPE_TYPEOFS;
    for (uint32_t i = 0; i < count; i += 1)
    {
        cc->typeofs[i].at -= keep;
        cc->typeofs[i].end -= keep;
    }
}

// typeof (GNU, C23) of a name alone at the current token: a variable's or a function's type as declared (an array's
// is the array's), or a typedef's. That is `extern __typeof(old) new`, musl's weak_alias.
static bool tape_cc_typeof_named(TapeCC* cc)
{
    bool named = tape_cc_peek(cc, 1) == TAPE_LPAREN && tape_cc_peek(cc, 2) == TAPE_IDENT && tape_cc_peek(cc, 3) == TAPE_RPAREN;
    if (named)
    {
        const TapeValue* const binding = cc->bindings + cc->data[cc->pos + 2u];
        named = binding->kind == TAPE_VALUE_LOCAL || binding->kind == TAPE_VALUE_GLOBAL || binding->kind == TAPE_VALUE_GLOBAL_GOT || binding->kind == TAPE_VALUE_TYPEDEF;
    }
    return named;
}

// typeof or __auto_type among a declaration's specifiers, at the current token: a declared name's type, or the type
// read ahead for it. Anything else leaves the unit.
static __attribute__((noinline, cold)) TapeSpecStep tape_cc_typeof_specifier(TapeCC* cc, TapeSpec* spec, uint32_t kind)
{
    TapeSpecStep step = TAPE_SPEC_TAKEN;
    const TapeTypeof* const known = tape_cc_typeof_find(cc, cc->pos);
    const bool named = known == NULL && kind == TAPE_KW_TYPEOF && tape_cc_typeof_named(cc);
    if (spec->bits != 0 || (known == NULL && !named))
    {
        tape_cc_bail(cc, tape_cc_typeof_wanted);
        step = TAPE_SPEC_END;
    }
    else if (known != NULL)
    {
        spec->bits = BUSTER_TAPE_SPEC_OTHER;
        spec->type = known->type;
        spec->own_const = (uint8_t)known->own_const;
#if BUSTER_TAPE_DWARF
        spec->sugar = 0;
#endif
        cc->pos = known->end;
    }
    else
    {
        const TapeValue* const binding = cc->bindings + cc->data[cc->pos + 2u];
        spec->bits = BUSTER_TAPE_SPEC_OTHER;
        spec->type = binding->type;
        spec->own_const = (uint8_t)(binding->flags >> 7);
#if BUSTER_TAPE_DWARF
        spec->sugar = binding->kind == TAPE_VALUE_TYPEDEF ? binding->sym : 0u;
#endif
        // (The -Wall variant's: the name is named, where nothing is evaluated, #4250.)
        BUSTER_TAPE_WALL_TYPEDEF_NAMED(cc, cc->data[cc->pos + 2u]);
        BUSTER_TAPE_WALL_USE(cc, cc->data[cc->pos + 2u], BUSTER_TAPE_WALL_USE_UNEVALUATED);
        cc->pos += 4;
    }
    return step;
}

// The tokens before a declaration's type specifier that the specifier reader takes around a typeof or an __auto_type:
// __extension__, qualifiers (an `_Atomic(` is a type), storage classes, function specifiers. Where they end.
static uint32_t tape_cc_typeof_lead(TapeCC* cc)
{
    uint32_t ahead = 0;
    bool more = true;
    while (more)
    {
        const uint32_t kind = tape_cc_peek(cc, ahead);
        more = kind == TAPE_KW_EXTENSION || (kind >= TAPE_KW_CONST && kind <= TAPE_KW_THREAD_LOCAL && (kind != TAPE_KW_ATOMIC || tape_cc_peek(cc, ahead + 1u) != TAPE_LPAREN));
        ahead += (uint32_t)more;
    }
    return ahead;
}

// Whether the typeof at the current token has its type: a name's, or one read ahead.
static bool tape_cc_typeof_known(TapeCC* cc)
{
    return tape_cc_typeof_find(cc, cc->pos) != NULL || tape_cc_typeof_named(cc);
}

// Whether a type is variably modified: a variable length array's (c_tape_vla.c), or a pointer to one at any depth.
static bool tape_cc_typeof_variable(const TapeCC* cc, uint32_t type)
{
    const TapeType* const base = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    return base->kind == TAPE_TYPE_ARRAY && (base->marks & BUSTER_TAPE_MARK_VARIABLE) != 0;
}

// typeof's operand's type, of the value on top (not converted: an array's is the array's, a qualified object's is
// qualified). A bit-field's is clang's error. One that is variably modified leaves: clang evaluates such an operand,
// which is read here in code that isn't kept (the full pipeline drops its effects, #4296).
static uint32_t tape_cc_typeof_value(TapeCC* cc, const TapeValue* v, uint32_t* own_const)
{
    if (tape_cc_class(cc, v->type) == TAPE_CLASS_BITFIELD)
    {
        tape_cc_bail(cc, "typeof of a bit-field");
    }
    else if (tape_cc_typeof_variable(cc, v->type))
    {
        tape_cc_bail(cc, "typeof of an operand of a variably modified type, which clang evaluates");
    }
    *own_const = (uint32_t)(((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0 && (v->flags & BUSTER_TAPE_VALUE_OWN_CONST) != 0);
    return v->type;
}

// __auto_type's type, of its initializer's value on top: converted as an lvalue (an array's or a function's a pointer),
// unqualified. A bit-field's is clang's error.
static uint32_t tape_cc_auto_type_value(TapeCC* cc, TapeValue* v)
{
    if (tape_cc_class(cc, v->type) == TAPE_CLASS_BITFIELD)
    {
        tape_cc_bail(cc, "__auto_type of a bit-field");
    }
    (void)tape_cc_decay(cc, v);
    if (tape_cc_typeof_variable(cc, v->type))
    {
        // (A pointer to a variable length array: its declaration's size expression is the array's, not the path's.)
        tape_cc_bail(cc, "__auto_type of a variably modified type");
    }
    return tape_cc_unqualified(v->type);
}

// typeof's type name from the current token to its `)`. A pointer that is const itself (`int* const`) leaves: the
// type's handle can't say so, and a declaration of it is a place that can't be assigned.
static uint32_t tape_cc_typeof_type_name(TapeCC* cc)
{
    const uint32_t from = cc->pos - cc->hold;
    const uint32_t type = tape_cc_type_name(cc);
    if (tape_cc_typeof_variable(cc, type))
    {
        tape_cc_bail(cc, "typeof of a variably modified type name");
    }
    bool star = false;
    for (uint32_t i = cc->hold + from; i < cc->pos; i += 1)
    {
        star = star || cc->kinds[i] == TAPE_STAR;
        if (star && cc->kinds[i] == TAPE_KW_CONST)
        {
            tape_cc_bail(cc, "typeof of a type name with a pointer const itself");
        }
    }
    return type;
}

// The tokens from `ahead` on that are balanced parentheses (an attribute's list), skipped: the token after them.
static uint32_t tape_cc_typeof_skip_parens(TapeCC* cc, uint32_t ahead)
{
    uint32_t at = ahead;
    uint32_t depth = 0;
    bool more = tape_cc_peek(cc, at) == TAPE_LPAREN;
    while (more)
    {
        const uint32_t kind = tape_cc_peek(cc, at);
        depth += kind == TAPE_LPAREN;
        depth -= kind == TAPE_RPAREN;
        at += 1;
        more = depth != 0 && kind != TAPE_EOF;
    }
    return at;
}

// An __auto_type declaration's declarator at the current token (the __auto_type): qualifiers, the name, attributes,
// `=`. The name, with `*equals` the `=`'s place after the current token; 0 where the declaration isn't one of these.
static uint32_t tape_cc_auto_type_declarator(TapeCC* cc, uint32_t* equals)
{
    uint32_t ahead = 1;
    while (tape_cc_peek(cc, ahead) == TAPE_KW_CONST || tape_cc_peek(cc, ahead) == TAPE_KW_VOLATILE || tape_cc_peek(cc, ahead) == TAPE_KW_RESTRICT)
    {
        ahead += 1;
    }
    uint32_t name = 0;
    if (tape_cc_peek(cc, ahead) == TAPE_IDENT)
    {
        const uint32_t at = ahead;
        ahead += 1;
        while (tape_cc_peek(cc, ahead) == TAPE_KW_ATTRIBUTE)
        {
            ahead = tape_cc_typeof_skip_parens(cc, ahead + 1u);
        }
        name = tape_cc_peek(cc, ahead) == TAPE_ASSIGN ? cc->data[cc->pos + at] : 0u;
    }
    *equals = ahead;
    return name;
}

// An __auto_type's initializer that names the object it declares (clang's error: the name isn't the object's until
// its declarator ends, and the path's would be): the tokens from `from` to the current one.
static void tape_cc_auto_type_self(TapeCC* cc, uint32_t from, uint32_t name)
{
    for (uint32_t i = from; i < cc->pos; i += 1)
    {
        if (cc->kinds[i] == TAPE_IDENT && cc->data[i] == name)
        {
            tape_cc_bail(cc, "an __auto_type object named in its own initializer");
        }
    }
}

// A declaration whose type specifier (past tape_cc_typeof_lead's) is typeof or __auto_type, at the current token, before
// its specifiers are read again (tape_cc_typeof_retry): its operand or initializer typed (its code not kept), and the
// current token where it was. A declaration that isn't one of these is left to the specifier reader, which leaves.
static __attribute__((noinline, cold)) void tape_cc_typeof_ahead(TapeCC* cc)
{
    uint32_t start;
    uint32_t outer;
    BUSTER_TAPE_HOLD_BEGIN(cc, start, outer);
    cc->pos += tape_cc_typeof_lead(cc);
    const uint32_t at = cc->pos - cc->hold;
    if (tape_cc_peek(cc, 0) == TAPE_KW_TYPEOF)
    {
        if (!tape_cc_typeof_known(cc) && tape_cc_peek(cc, 1) == TAPE_LPAREN)
        {
            cc->pos += 2;
            uint32_t own_const = 0;
            uint32_t type;
            if (tape_cc_starts_type_at(cc, 0))
            {
                type = tape_cc_typeof_type_name(cc);
            }
            else
            {
                tape_cc_dead_enter(cc);
                cc->unevaluated += 1;
                cc->typeof_unevaluated += 1;
                tape_cc_expr(cc, 0);
                TapeValue* const v = cc->vtop;
                type = tape_cc_typeof_value(cc, v, &own_const);
                tape_cc_discard(cc, v);
                cc->vtop -= 1;
                cc->unevaluated -= 1;
                cc->typeof_unevaluated -= 1;
                tape_cc_dead_leave(cc);
            }
            tape_cc_expect(cc, TAPE_RPAREN, "expected ) after typeof's operand");
            tape_cc_typeof_record(cc, cc->hold + at, cc->pos, type, own_const);
        }
    }
    else if (tape_cc_typeof_find(cc, cc->pos) == NULL)
    {
        uint32_t equals = 0;
        const uint32_t name = tape_cc_auto_type_declarator(cc, &equals);
        if (name != 0)
        {
            cc->pos += equals + 1u;
            const uint32_t from = cc->pos - cc->hold;
            tape_cc_dead_enter(cc);
            tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
            TapeValue* const v = cc->vtop;
            const uint32_t type = tape_cc_auto_type_value(cc, v);
            tape_cc_discard(cc, v);
            cc->vtop -= 1;
            tape_cc_dead_leave(cc);
            tape_cc_auto_type_self(cc, cc->hold + from, name);
            if (tape_cc_peek(cc, 0) != TAPE_SEMI)
            {
                // (Clang takes more where each deduces the same type.)
                tape_cc_bail(cc, "__auto_type with more than one declarator");
            }
            tape_cc_typeof_record(cc, cc->hold + at, cc->hold + at + 1u, type, 0);
        }
    }
    BUSTER_TAPE_HOLD_END(cc, start, outer);
}

// A frame that reads the operand of the typeof at `at` (or the initializer of a statement expression's __auto_type at
// `at`) inside an expression, whose construct starts at `restart`: true with the frame open and the current token its
// operand's first; false, with the current token as it was, where the type is known or the specifier reader is to
// leave (no `(`, no initializer). A typeof of a type name is read here, with no frame: true, the current token
// `restart`.
static __attribute__((noinline, cold)) bool tape_cc_typeof_open(TapeCC* cc, uint32_t restart, uint32_t at, uint32_t flags)
{
    bool opened = false;
    bool typed = false;
    const uint32_t offset = at - restart;
    const uint32_t entry = cc->pos - restart;
    cc->pos = restart;
    uint32_t start;
    uint32_t outer;
    BUSTER_TAPE_HOLD_BEGIN(cc, start, outer);
    cc->pos += offset;
    if ((flags & BUSTER_TAPE_TYPEOF_AUTO) != 0)
    {
        uint32_t equals = 0;
        if (tape_cc_typeof_find(cc, cc->pos) == NULL && tape_cc_auto_type_declarator(cc, &equals) != 0)
        {
            cc->pos += equals + 1u;
            opened = true;
        }
    }
    else if (!tape_cc_typeof_known(cc) && tape_cc_peek(cc, 1) == TAPE_LPAREN)
    {
        cc->pos += 2;
        if (tape_cc_starts_type_at(cc, 0))
        {
            const uint32_t type = tape_cc_typeof_type_name(cc);
            tape_cc_expect(cc, TAPE_RPAREN, "expected ) after typeof's type");
            tape_cc_typeof_record(cc, cc->hold + start + offset, cc->pos, type, 0);
            typed = true;
        }
        opened = !typed;
    }
    if (typed)
    {
        // The construct is read again from its first token, as at a frame's end.
        BUSTER_TAPE_HOLD_END(cc, start, outer);
    }
    else if (opened)
    {
        BUSTER_TAPE_STREAM_REFUSE(cc, "typeof of an expression or __auto_type");
        tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_KW_AUTO_TYPE, .flags = (uint8_t)(offset | flags), .a = start, .b = outer, .c = cc->last });
        tape_cc_dead_enter(cc);
        cc->unevaluated += (uint32_t)((flags & BUSTER_TAPE_TYPEOF_AUTO) == 0);
        cc->typeof_unevaluated += (uint32_t)((flags & BUSTER_TAPE_TYPEOF_AUTO) == 0);
        cc->last = 0;
    }
    else
    {
        BUSTER_TAPE_HOLD_END(cc, start, outer);
        cc->pos += entry;
    }
    return opened || typed;
}

// The frame's operand ends at `token`: its `)` (a typeof's), its `;` (an __auto_type's), or a comma. The type is
// recorded and the engine reads the construct again from its first token: the state there.
static __attribute__((noinline, cold)) TapeExprState tape_cc_typeof_close(TapeCC* cc, uint32_t token)
{
    TapeOp* const op = cc->otop;
    const uint32_t flags = op->flags;
    const bool automatic = (flags & BUSTER_TAPE_TYPEOF_AUTO) != 0;
    TapeExprState state = TAPE_EXPR_END;
    if (token != (automatic ? TAPE_SEMI : TAPE_RPAREN))
    {
        // (A comma in typeof's operand is the comma operator's, whose left operand clang's -Wunused-value questions;
        // after an __auto_type's initializer, another declarator.)
        tape_cc_bail(cc, automatic ? "__auto_type with more than one declarator" : "a comma operator in typeof's operand");
    }
    else
    {
        TapeValue* const v = cc->vtop;
        uint32_t own_const = 0;
        const uint32_t type = automatic ? tape_cc_auto_type_value(cc, v) : tape_cc_typeof_value(cc, v, &own_const);
        tape_cc_discard(cc, v);
        cc->vtop -= 1;
        tape_cc_dead_leave(cc);
        cc->unevaluated -= (uint32_t)!automatic;
        cc->typeof_unevaluated -= (uint32_t)!automatic;
        const uint32_t start = op->a;
        const uint32_t outer = op->b;
        const uint32_t at = cc->hold + start + (flags & BUSTER_TAPE_TYPEOF_OFFSET);
        if (automatic)
        {
            const uint32_t pos = cc->pos;
            cc->pos = at;
            uint32_t equals = 0;
            const uint32_t name = tape_cc_auto_type_declarator(cc, &equals);
            cc->pos = pos;
            tape_cc_auto_type_self(cc, at + equals + 1u, name);
        }
        tape_cc_typeof_record(cc, at, automatic ? at + 1u : cc->pos, type, own_const);
        cc->last = op->c;
        cc->otop -= 1;
        BUSTER_TAPE_HOLD_END(cc, start, outer);
        state = (flags & BUSTER_TAPE_TYPEOF_STATEMENT) != 0 ? tape_cc_stmt_expr_statements(cc, false) : TAPE_EXPR_OPERAND;
    }
    return state;
}

// The specifiers of the declaration at statement level being read (tape_cc_declaration), which started at `start` in
// the window TapeCC.windows counted `window`, left at a typeof or an __auto_type whose type isn't known
// (tape_cc_typeof_wanted, the current token): its operand or initializer read ahead, and the specifiers read again
// into `spec`. Whether any were read. Only where nothing but what tape_cc_typeof_lead takes is between the start and
// that token: the specifiers' own typeof, not a member's or an attribute's, in the same window. Elsewhere, or where the
// type still isn't known (an __auto_type without an initializer), the reason stays.
static __attribute__((noinline, cold)) bool tape_cc_typeof_retry(TapeCC* cc, TapeSpec* spec, uint32_t start, uint32_t window)
{
    bool specified = false;
    uint32_t first = cc->pos;
    bool lead = true;
    while (first > start && lead)
    {
        const uint32_t kind = cc->kinds[first - 1u];
        lead = kind == TAPE_KW_EXTENSION || (kind >= TAPE_KW_CONST && kind <= TAPE_KW_THREAD_LOCAL && (kind != TAPE_KW_ATOMIC || cc->kinds[first] != TAPE_LPAREN));
        first -= (uint32_t)lead;
    }
    if (first == start && cc->windows == window && (cc->kinds[cc->pos] == TAPE_KW_TYPEOF || cc->kinds[cc->pos] == TAPE_KW_AUTO_TYPE))
    {
        cc->bail = NULL;
        cc->pos = start;
        tape_cc_typeof_ahead(cc);
        if (cc->bail == NULL)
        {
            specified = tape_cc_specifiers(cc, spec);
        }
    }
    return specified;
}

#endif
