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
//   - a declaration at file scope, in a block or in a for statement's head whose specifiers leave at a typeof or an
//     __auto_type whose type isn't known: the specifier reader leaves with tape_cc_typeof_wanted and the token
//     (TapeCC.typeof_wanted_at), which tape_cc_declaration alone looks for (one test where the specifiers took the slow
//     reader, whose tokens it holds); tape_cc_typeof_retry, the statement's code, which the engine never calls, reads
//     that one ahead (the declaration's own from its first token, one inside its specifiers, an enumerator's value or a
//     member's type, at its own) and the specifiers again, until they are read (#4622);
//   - inside an expression, a cast's or a compound literal's `(typeof(`, `sizeof(typeof(` and `_Alignof(typeof(`:
//     a frame of the engine (TAPE_OP_PAREN, token TAPE_KW_AUTO_TYPE) reads the operand, and its end
//     (tape_cc_typeof_close) records the type and puts the engine back at the construct's first token, which it
//     reads again with the type known. The tokens from that first one are held while the frame is open
//     (TapeCC.hold), so the window keeps them. A statement expression's typeof or __auto_type declaration (past
//     tape_cc_typeof_lead's tokens, whose parentheses a frame's two-bit offset cannot hold) is read ahead whole
//     by tape_cc_typeof_open instead, and the statement read again with the type known.
// A typeof of a type name that holds typeofs of type names reads them from the innermost out (tape_cc_typeof_type_name).
// An __auto_type's declarator is scanned as the declarator reader reads it (tape_cc_auto_type_declarator): pointers with
// their qualifiers, parentheses nested around the name, a function's parameters or an array's size after any closing
// parenthesis; the deduced type peels its layers off the initializer's (tape_cc_auto_type_deduce). Its name is marked
// while its initializer is read (tape_cc_auto_type_mark, #4623), and dead-bound once deduced, so a later
// declarator's initializer may name it (#4622).
//
// In an expression the typeof may follow const, volatile and restrict (`(const typeof(e))x`, tape_cc_typeof_qualified),
// as many as the frame's offset holds. A typeof in a parameter's type is read ahead at its token and the declarator
// read again (tape_cc_typeof_retry_declarator, #4622), as is one in a _Generic association's type
// (tape_cc_typeof_generic_type); a parameter's typeof naming an earlier parameter leaves, its binding being staged
// where the read ahead can't reach it (tape_cc_typeof_param_named). Anything else (a typeof after other specifiers in
// a cast, a typeof of an expression inside a typeof's type name in an expression) leaves the unit as before. The
// operand is
// never generated: one of a variably modified type (a block's variable length array since #4244, or a pointer to one)
// leaves (tape_cc_typeof_variable), since clang evaluates it and the full pipeline drops its effects (#4296).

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

// (Also where the read left: an expression's frame reads its construct again after it, and a recorded type ends that.
// The declaration's read ahead and a chain's links, which are read again where they left, record with
// tape_cc_typeof_record_read.)
static void tape_cc_typeof_record(TapeCC* cc, uint32_t at, uint32_t end, uint32_t type, uint32_t own_const)
{
    cc->typeofs[cc->typeof_count % BUSTER_TAPE_TYPEOFS] = (TapeTypeof){ .at = at, .end = end, .type = type, .own_const = own_const, .kinds = cc->kinds };
    cc->typeof_count += 1;
}

// A type read ahead, recorded unless the read left: a typeof whose type name holds a typeof leaves at that one, which
// is read first (tape_cc_typeof_type_name, tape_cc_typeof_retry), and the outer one is read again.
static void tape_cc_typeof_record_read(TapeCC* cc, uint32_t at, uint32_t end, uint32_t type, uint32_t own_const)
{
    if (cc->bail == NULL)
    {
        tape_cc_typeof_record(cc, at, end, type, own_const);
    }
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

// typeof of a preserve_most function's designator (#4252): its convention is its type's to clang, which the path's
// function type doesn't keep, so what the typeof declares would be another function's.
static __attribute__((noinline, cold)) void tape_cc_typeof_preserve_most(TapeCC* cc, const TapeValue* v)
{
    if ((v->kind == TAPE_VALUE_GLOBAL || v->kind == TAPE_VALUE_GLOBAL_GOT) && tape_cc_class(cc, v->type) == TAPE_CLASS_FUNCTION && tape_cc_preserve_most_of(cc, v->sym))
    {
        tape_cc_bail(cc, "typeof of a preserve_most function (#4252)");
    }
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
        if (cc->bail == NULL)
        {
            cc->typeof_wanted_at = spec->bits != 0 ? UINT32_MAX : cc->pos;
            cc->typeof_wanted_window = cc->windows;
        }
        tape_cc_bail(cc, tape_cc_typeof_wanted);
        step = TAPE_SPEC_END;
    }
    else if (known != NULL)
    {
        spec->bits = BUSTER_TAPE_SPEC_OTHER;
        spec->type = known->type;
        spec->own_const = (uint8_t)known->own_const;
        spec->auto_type = (uint8_t)(kind == TAPE_KW_AUTO_TYPE);
#if BUSTER_TAPE_DWARF
        spec->sugar = 0;
#endif
        cc->pos = known->end;
    }
    else
    {
        cc->typeof_named += 1;
        const TapeValue* const binding = cc->bindings + cc->data[cc->pos + 2u];
        if (cc->placed_count != 0)
        {
            tape_cc_typeof_preserve_most(cc, binding);
        }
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

// The tokens before a declaration's type specifier that the specifier reader takes around a typeof or an __auto_type:
// __extension__, qualifiers (an `_Atomic(` is a type), storage classes, function specifiers, attributes and `_Alignas`
// with their parentheses. Where they end.
static uint32_t tape_cc_typeof_lead(TapeCC* cc)
{
    uint32_t ahead = 0;
    bool more = true;
    while (more)
    {
        const uint32_t kind = tape_cc_peek(cc, ahead);
        const bool group = (kind == TAPE_KW_ATTRIBUTE || kind == TAPE_KW_ALIGNAS) && tape_cc_peek(cc, ahead + 1u) == TAPE_LPAREN;
        more = group || kind == TAPE_KW_EXTENSION || (kind >= TAPE_KW_CONST && kind <= TAPE_KW_THREAD_LOCAL && (kind != TAPE_KW_ATOMIC || tape_cc_peek(cc, ahead + 1u) != TAPE_LPAREN));
        ahead = group ? tape_cc_typeof_skip_parens(cc, ahead + 1u) : ahead + (uint32_t)more;
    }
    return ahead;
}

// An expression's type name at `first` (a cast's, a compound literal's, sizeof's or _Alignof's, after its `(` at
// `restart`): typeof, or typeof after const, volatile and restrict (`(const typeof(e))x`, #4622), read ahead by the
// engine's frame (tape_cc_typeof_open). Whether the frame took it; anything else is the type name's reader's.
static __attribute__((noinline, cold)) bool tape_cc_typeof_qualified(TapeCC* cc, uint32_t restart, uint32_t first)
{
    // (The window's own tokens, without a refill, which would move the positions: a qualifier run that reaches the
    // window's end meets the padding and is left to the type name's reader, which leaves as before.)
    uint32_t at = first;
    while (cc->kinds[at] == TAPE_KW_CONST || cc->kinds[at] == TAPE_KW_VOLATILE || cc->kinds[at] == TAPE_KW_RESTRICT)
    {
        at += 1;
    }
    // (The frame keeps the typeof's place after the construct's first token in BUSTER_TAPE_TYPEOF_OFFSET's four bits,
    // 0 to 15: a cast's or a compound literal's place is 1 plus its qualifiers, sizeof's and _Alignof's 2 plus theirs,
    // so two qualifiers in sizeof or _Alignof read ahead since #4622; a longer run leaves as before.)
    return cc->kinds[at] == TAPE_KW_TYPEOF && at - restart <= BUSTER_TAPE_TYPEOF_OFFSET && tape_cc_typeof_open(cc, restart, at, 0);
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
    // A value in memory marked as no object (BUSTER_TAPE_VALUE_TEMPORARY: a comma's, a cast's, a unary +'s, a
    // statement expression's) has its type unqualified, as clang's rvalue (#4683). (A register's value keeps the type
    // its operation gave: __builtin_align_up's is its argument's, qualifiers and all, as clang's is.)
    const bool memory = ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0;
    const bool temporary = memory && (v->flags & BUSTER_TAPE_VALUE_TEMPORARY) != 0;
    *own_const = (uint32_t)(memory && !temporary && (v->flags & BUSTER_TAPE_VALUE_OWN_CONST) != 0);
    return temporary ? tape_cc_unqualified(v->type) : v->type;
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
static uint32_t tape_cc_typeof_type_name_once(TapeCC* cc)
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

// typeof's type name from the current token to its `)` (tape_cc_typeof_type_name_once), where a typeof of a type name
// inside it whose type isn't known yet is read first: the specifier reader leaves at it, its type name is read (a
// stack keeps the outer ones waiting) and recorded, and the type name that held it is read again. A chain
// (`typeof(typeof(int))`) is read from its innermost out, each link twice. A typeof of an expression inside it leaves as
// before (tape_cc_typeof_retry reads it, where it can).
static uint32_t tape_cc_typeof_type_name(TapeCC* cc)
{
    // (Places from TapeCC.hold, which the caller holds from before the type name: the window may move.)
    uint32_t waiting[BUSTER_TAPE_TYPEOF_CHAIN];
    uint32_t depth = 0;
    uint32_t target = cc->pos - cc->hold;
    uint32_t type = BUSTER_TAPE_T_INT;
    uint32_t tries = 0;
    bool reading = true;
    while (reading)
    {
        cc->pos = cc->hold + target;
        type = tape_cc_typeof_type_name_once(cc);
        const uint32_t inner = cc->typeof_wanted_at;
        bool chained = cc->bail == tape_cc_typeof_wanted && cc->typeof_wanted_window == cc->windows && inner != UINT32_MAX && inner >= cc->hold + target &&
                       depth < BUSTER_TAPE_TYPEOF_CHAIN && tries < BUSTER_TAPE_TYPEOF_TRIES && cc->kinds[inner] == TAPE_KW_TYPEOF && cc->kinds[inner + 1u] == TAPE_LPAREN;
        if (chained)
        {
            cc->pos = inner;
            chained = tape_cc_starts_type_at(cc, 2);
        }
        if (chained)
        {
            cc->bail = NULL;
            waiting[depth] = target;
            depth += 1;
            target = inner + 2u - cc->hold;
        }
        else if (depth != 0 && cc->bail == NULL)
        {
            tape_cc_expect(cc, TAPE_RPAREN, "expected ) after typeof's type");
            tape_cc_typeof_record_read(cc, cc->hold + target - 2u, cc->pos, type, 0);
            depth -= 1;
            target = waiting[depth];
        }
        else
        {
            reading = false;
        }
        tries += 1;
    }
    return type;
}

// An __auto_type declarator's levels, outermost first (tape_cc_auto_type_declarator): each level's pointers before a
// parenthesized declarator or the name, and the suffixes after its closing parenthesis (BUSTER_TAPE_AUTO_TYPE_*).
#define BUSTER_TAPE_AUTO_TYPE_LEVELS 8u
#define BUSTER_TAPE_AUTO_TYPE_SUFFIXES 8u

typedef struct TapeAutoTypeLevel TapeAutoTypeLevel;
struct TapeAutoTypeLevel
{
    uint32_t pointers;
    uint32_t suffix_count;
    uint32_t suffixes[BUSTER_TAPE_AUTO_TYPE_SUFFIXES];
};

typedef struct TapeAutoTypeShape TapeAutoTypeShape;
struct TapeAutoTypeShape
{
    TapeAutoTypeLevel levels[BUSTER_TAPE_AUTO_TYPE_LEVELS];
    uint32_t count;
    uint32_t nullability; // a _Nullable, _Nonnull or _Null_unspecified the scan skipped before the name (#4622)
};

// The tokens from `ahead` on that are balanced parentheses or brackets (a suffix's parameters or size), skipped: the
// token after them.
static uint32_t tape_cc_auto_type_skip_group(TapeCC* cc, uint32_t ahead)
{
    uint32_t at = ahead;
    uint32_t depth = 0;
    bool more = tape_cc_peek(cc, ahead) == TAPE_LPAREN || tape_cc_peek(cc, ahead) == TAPE_LBRACKET;
    while (more)
    {
        const uint32_t kind = tape_cc_peek(cc, at);
        depth += kind == TAPE_LPAREN || kind == TAPE_LBRACKET;
        depth -= kind == TAPE_RPAREN || kind == TAPE_RBRACKET;
        at += 1;
        more = depth != 0 && kind != TAPE_EOF;
    }
    return at;
}

// The tokens from `ahead` on that are qualifiers or an attribute with its parentheses, skipped: the token after them.
// With `named`, one nullability qualifier among them too (#4622: `__auto_type _Nullable p`, `__auto_type *_Nullable
// p`); the caller takes that lead only where the name itself follows it, so a nullability before a pointer or a
// parenthesis is not read ahead.
static uint32_t tape_cc_auto_type_lead(TapeCC* cc, uint32_t ahead, bool named)
{
    uint32_t at = ahead;
    bool skipped = false;
    bool more = true;
    while (more)
    {
        const uint32_t kind = tape_cc_peek(cc, at);
        const bool group = kind == TAPE_KW_ATTRIBUTE && tape_cc_peek(cc, at + 1u) == TAPE_LPAREN;
        const bool qualified = named && !skipped && tape_cc_auto_nullability(cc, at);
        skipped = skipped || qualified;
        more = group || kind == TAPE_KW_CONST || kind == TAPE_KW_VOLATILE || kind == TAPE_KW_RESTRICT || qualified;
        at = group ? tape_cc_typeof_skip_parens(cc, at + 1u) : at + (uint32_t)more;
    }
    return at;
}

// An __auto_type declarator from `first` tokens after the current one (past the __auto_type, or a comma), scanned as
// the declarator reader reads it: at each level, pointers with their qualifiers and a nullability qualifier before
// the name (#4622), then the name or a parenthesized declarator, whose closing parenthesis takes a function's
// parameters or an array's size as suffixes, attributes between them, then `=`. The name, with `*equals` the `=`'s
// place after the current token and `*shape` the levels;
// 0 where the declarator is not one the scan reads (a suffix on the name itself, which clang refuses for an array, a
// declarator past the levels or suffixes above).
static uint32_t tape_cc_auto_type_declarator(TapeCC* cc, uint32_t first, uint32_t* equals, TapeAutoTypeShape* shape)
{
    shape->count = 0;
    shape->nullability = 0;
    uint32_t ahead = first;
    uint32_t name = 0;
    bool valid = true;
    while (valid && name == 0)
    {
        if (shape->count >= BUSTER_TAPE_AUTO_TYPE_LEVELS)
        {
            valid = false;
        }
        else
        {
            TapeAutoTypeLevel* const level = shape->levels + shape->count;
            *level = (TapeAutoTypeLevel){ .pointers = 0, .suffix_count = 0 };
            shape->count += 1;
            ahead = tape_cc_auto_type_lead(cc, ahead, false);
            {
                // A bare nullability qualifier before the name, at the first level only (`__auto_type _Nullable
                // p`, #4622): taken only where the name follows it, never before a pointer or a parenthesis.
                const uint32_t named = tape_cc_auto_type_lead(cc, ahead, true);
                const bool bare = shape->count == 1u && tape_cc_peek(cc, named) == TAPE_IDENT;
                shape->nullability |= (uint32_t)(bare) & (uint32_t)(named != ahead);
                ahead = bare ? named : ahead;
            }
            while (tape_cc_peek(cc, ahead) == TAPE_STAR)
            {
                level->pointers += 1;
                ahead = tape_cc_auto_type_lead(cc, ahead + 1u, false);
                // A pointer's nullability qualifier before the name (`__auto_type *_Nullable p`, #4622), at any
                // level: taken only where the name follows it.
                const uint32_t named = tape_cc_auto_type_lead(cc, ahead, true);
                const bool direct = tape_cc_peek(cc, named) == TAPE_IDENT;
                shape->nullability |= (uint32_t)(direct) & (uint32_t)(named != ahead);
                ahead = direct ? named : ahead;
            }
            if (level->pointers > BUSTER_TAPE_TYPE_DEPTH)
            {
                valid = false;
            }
            else if (tape_cc_peek(cc, ahead) == TAPE_LPAREN)
            {
                ahead += 1;
            }
            else if (tape_cc_peek(cc, ahead) == TAPE_IDENT)
            {
                name = cc->data[cc->pos + ahead];
                ahead += 1;
            }
            else
            {
                valid = false;
            }
        }
    }
    if (valid)
    {
        ahead = tape_cc_auto_type_lead(cc, ahead, false);
    }
    // (The name's own level takes no suffix: an array there is clang's error, and a function's takes no initializer.)
    const bool suffixed = tape_cc_peek(cc, ahead) == TAPE_LPAREN || tape_cc_peek(cc, ahead) == TAPE_LBRACKET;
    valid = valid && !suffixed;
    for (uint32_t level = shape->count; valid && level > 1u; level -= 1)
    {
        ahead = tape_cc_auto_type_lead(cc, ahead, false);
        if (tape_cc_peek(cc, ahead) != TAPE_RPAREN)
        {
            valid = false;
        }
        else
        {
            TapeAutoTypeLevel* const outer = shape->levels + (level - 2u);
            ahead += 1;
            ahead = tape_cc_auto_type_lead(cc, ahead, false);
            while (valid && (tape_cc_peek(cc, ahead) == TAPE_LPAREN || tape_cc_peek(cc, ahead) == TAPE_LBRACKET))
            {
                if (outer->suffix_count >= BUSTER_TAPE_AUTO_TYPE_SUFFIXES)
                {
                    valid = false;
                }
                else
                {
                    outer->suffixes[outer->suffix_count] = tape_cc_peek(cc, ahead) == TAPE_LPAREN ? BUSTER_TAPE_AUTO_TYPE_FUNCTION : BUSTER_TAPE_AUTO_TYPE_ARRAY;
                    outer->suffix_count += 1;
                    ahead = tape_cc_auto_type_lead(cc, tape_cc_auto_type_skip_group(cc, ahead), false);
                }
            }
        }
    }
    *equals = ahead;
    return valid && tape_cc_peek(cc, ahead) == TAPE_ASSIGN ? name : 0u;
}

// The type __auto_type stands for in a declarator of `shape` whose initializer's type is `type` (converted and
// unqualified, tape_cc_auto_type_value): the declarator's layers peeled off it, innermost level first, each level's
// suffixes reversed before its pointers. One the initializer's type doesn't have (`__auto_type *p = 1`) is clang's
// error.
static uint32_t tape_cc_auto_type_deduce(TapeCC* cc, uint32_t type, const TapeAutoTypeShape* shape)
{
    uint32_t deduced = type;
    bool matched = true;
    if (shape->nullability != 0 && !tape_cc_is_pointer(type))
    {
        // (A nullability qualifier on a non-pointer __auto_type: clang's error, #4622.)
        tape_cc_bail(cc, "nullability on a non-pointer __auto_type (clang's error)");
    }
    for (uint32_t level = shape->count; level > 0u; level -= 1)
    {
        const TapeAutoTypeLevel* const entry = shape->levels + (level - 1u);
        for (uint32_t suffix = entry->suffix_count; suffix > 0u; suffix -= 1)
        {
            // (A function's result, or an array's element; their parameters and size are the declarator's, which the
            // initialization compares as any.)
            const uint32_t kind = entry->suffixes[suffix - 1u] == BUSTER_TAPE_AUTO_TYPE_FUNCTION ? (uint32_t)TAPE_TYPE_FUNCTION : (uint32_t)TAPE_TYPE_ARRAY;
            matched = matched && !tape_cc_is_pointer(deduced) && cc->types[deduced >> BUSTER_TAPE_TYPE_SHIFT].kind == kind;
            deduced = matched ? cc->types[deduced >> BUSTER_TAPE_TYPE_SHIFT].inner : deduced;
        }
        for (uint32_t i = 0; i < entry->pointers; i += 1)
        {
            matched = matched && tape_cc_is_pointer(deduced);
            deduced = matched ? tape_cc_pointee(cc, deduced) : deduced;
        }
    }
    if (!matched)
    {
        tape_cc_bail(cc, "an __auto_type declarator whose pointers its initializer's type doesn't have");
    }
    return deduced;
}

// The name an __auto_type declarator declares, marked while its initializer is read ahead: a use the engine resolves
// to it leaves (tape_cc_auto_type_named), clang's error where it is the declarator's own initializer. Once the
// declarator is deduced, the read ahead replaces the mark with a dead local of its type, so a later declarator's
// initializer may name it (tape_cc_typeof_ahead). That is the name's binding, not its spelling: a statement
// expression in the initializer that declares its own object of the name, and a member of the name, aren't the
// object (#4623).
static void tape_cc_auto_type_mark(TapeCC* cc, uint32_t name)
{
    const uint32_t place = cc->auto_type_marked;
    if (place < BUSTER_TAPE_AUTO_TYPE_MARKS)
    {
        cc->auto_type_saved[place] = cc->bindings[name];
        cc->auto_type_names[place] = name;
        cc->bindings[name] = (TapeValue){ .kind = TAPE_VALUE_NONE, .imm = BUSTER_TAPE_AUTO_TYPE_MARK + (int64_t)place };
        cc->auto_type_marked = place + 1u;
    }
    else
    {
        tape_cc_bail(cc, "more __auto_type declarators read ahead at once than the path marks");
    }
}

// The marks made since there were `marked`, taken off newest first: each name's binding as it was.
static void tape_cc_auto_type_unmark(TapeCC* cc, uint32_t marked)
{
    while (cc->auto_type_marked > marked)
    {
        cc->auto_type_marked -= 1;
        cc->bindings[cc->auto_type_names[cc->auto_type_marked]] = cc->auto_type_saved[cc->auto_type_marked];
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
    // (The cycle through tape_cc_expr and tape_cc_special's association types re-enters here per typeof or
    // _Generic nesting level: capped, where the unit leaves.)
    if (cc->typeof_ahead_depth >= 24)
    {
        tape_cc_bail(cc, "typeof read ahead nested too deep for the path");
        BUSTER_TAPE_HOLD_END(cc, start, outer);
        return;
    }
    cc->typeof_ahead_depth += 1;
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
            tape_cc_typeof_record_read(cc, cc->hold + at, cc->pos, type, own_const);
        }
    }
    else if (tape_cc_typeof_find(cc, cc->pos) == NULL)
    {
        // Each declarator's initializer typed, its name marked from there on; each must give __auto_type one type
        // (clang's rule).
        const uint32_t marked = cc->auto_type_marked;
        uint32_t equals = 0;
        TapeAutoTypeShape shape;
        uint32_t name = tape_cc_auto_type_declarator(cc, 1, &equals, &shape);
        uint32_t type = 0;
        bool first = true;
        while (name != 0 && cc->bail == NULL)
        {
            tape_cc_auto_type_mark(cc, name);
            cc->pos += equals + 1u;
            tape_cc_dead_enter(cc);
            tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
            TapeValue* const v = cc->vtop;
            const uint32_t given = tape_cc_auto_type_value(cc, v);
            const uint32_t deduced = tape_cc_auto_type_deduce(cc, given, &shape);
            tape_cc_discard(cc, v);
            cc->vtop -= 1;
            tape_cc_dead_leave(cc);
            if (!first && deduced != type)
            {
                tape_cc_bail(cc, "__auto_type's declarators deducing other types (clang's error), or types the path doesn't share");
            }
            type = first ? deduced : type;
            first = false;
            if (cc->bail == NULL)
            {
                // (This declarator's object, for a later declarator's initializer, which clang reads with it declared:
                // a dead local of the type it declares, its initializer's converted type, the declarator's shape
                // applied to the deduced type. The mark above still covers its own initializer, and the binding it
                // hid is put back by tape_cc_auto_type_unmark either way. Dead code only: no object is made.)
                cc->bindings[name] = (TapeValue){ .type = given, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP };
            }
            name = 0;
            if (tape_cc_peek(cc, 0) == TAPE_COMMA)
            {
                name = tape_cc_auto_type_declarator(cc, 1, &equals, &shape);
                if (name == 0)
                {
                    tape_cc_bail(cc, "an __auto_type declarator after the first that isn't read ahead (one without an initializer is clang's error)");
                }
            }
            else if (tape_cc_peek(cc, 0) != TAPE_SEMI)
            {
                tape_cc_bail(cc, "an __auto_type declaration whose declarator the path doesn't read ahead");
            }
        }
        tape_cc_auto_type_unmark(cc, marked);
        if (!first)
        {
            tape_cc_typeof_record_read(cc, cc->hold + at, cc->hold + at + 1u, type, 0);
        }
    }
    cc->typeof_ahead_depth -= 1;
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
    // (Re-entering through a statement expression's typeof or __auto_type nests as ahead's reading does:
    // the same cap, where the unit leaves.)
    if (cc->typeof_ahead_depth >= 24)
    {
        tape_cc_bail(cc, "typeof read ahead nested too deep for the path");
        BUSTER_TAPE_HOLD_END(cc, start, outer);
        return false;
    }
    cc->typeof_ahead_depth += 1;
    cc->pos += offset;
    if ((flags & BUSTER_TAPE_TYPEOF_AUTO) != 0)
    {
        // (A statement expression's __auto_type, whose statement may carry the tokens tape_cc_typeof_lead
        // takes before it: every declarator's initializer read ahead here, as tape_cc_typeof_ahead reads a
        // declaration's, and the type recorded. No frame holds the place after the construct's first token,
        // which a lead's parentheses would take past the offset's two bits; the statement is read again from
        // its first token with the type known, the marks off again.)
        if (tape_cc_typeof_find(cc, cc->pos) == NULL)
        {
            const uint32_t marked = cc->auto_type_marked;
            uint32_t equals = 0;
            TapeAutoTypeShape shape;
            uint32_t name = tape_cc_auto_type_declarator(cc, 1, &equals, &shape);
            uint32_t type = 0;
            bool first = true;
            if (name != 0)
            {
                BUSTER_TAPE_STREAM_REFUSE(cc, "typeof of an expression or __auto_type");
            }
            while (name != 0 && cc->bail == NULL)
            {
                tape_cc_auto_type_mark(cc, name);
                cc->pos += equals + 1u;
                tape_cc_dead_enter(cc);
                tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
                TapeValue* const v = cc->vtop;
                if (cc->placed_count != 0)
                {
                    tape_cc_typeof_preserve_most(cc, v);
                }
                const uint32_t deduced = tape_cc_auto_type_deduce(cc, tape_cc_auto_type_value(cc, v), &shape);
                tape_cc_discard(cc, v);
                cc->vtop -= 1;
                tape_cc_dead_leave(cc);
                if (!first && deduced != type)
                {
                    tape_cc_bail(cc, "__auto_type's declarators deducing other types (clang's error), or types the path doesn't share");
                }
                type = first ? deduced : type;
                first = false;
                name = 0;
                if (tape_cc_peek(cc, 0) == TAPE_COMMA)
                {
                    name = tape_cc_auto_type_declarator(cc, 1, &equals, &shape);
                    if (name == 0)
                    {
                        tape_cc_bail(cc, "an __auto_type declarator after the first that isn't read ahead (one without an initializer is clang's error)");
                    }
                }
                else if (tape_cc_peek(cc, 0) != TAPE_SEMI)
                {
                    tape_cc_bail(cc, "an __auto_type declaration whose declarator the path doesn't read ahead");
                }
            }
            tape_cc_auto_type_unmark(cc, marked);
            if (!first)
            {
                tape_cc_typeof_record_read(cc, cc->hold + start + offset, cc->hold + start + offset + 1u, type, 0);
                typed = cc->bail == NULL;
            }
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
            // (Where the type name left, nothing is recorded, and the construct isn't read again.)
            typed = cc->bail == NULL;
            opened = false;
        }
        else if ((flags & BUSTER_TAPE_TYPEOF_STATEMENT) != 0)
        {
            // (A statement expression's typeof after a lead, as tape_cc_typeof_ahead reads a declaration's:
            // the operand typed here in code that isn't kept, and the type recorded; no frame, whose offset
            // a lead's parentheses would take past two bits.)
            BUSTER_TAPE_STREAM_REFUSE(cc, "typeof of an expression or __auto_type");
            tape_cc_dead_enter(cc);
            cc->unevaluated += 1;
            cc->typeof_unevaluated += 1;
            tape_cc_expr(cc, 0);
            TapeValue* const v = cc->vtop;
            if (cc->placed_count != 0)
            {
                tape_cc_typeof_preserve_most(cc, v);
            }
            uint32_t own_const = 0;
            const uint32_t type = tape_cc_typeof_value(cc, v, &own_const);
            tape_cc_discard(cc, v);
            cc->vtop -= 1;
            cc->unevaluated -= 1;
            cc->typeof_unevaluated -= 1;
            tape_cc_dead_leave(cc);
            tape_cc_expect(cc, TAPE_RPAREN, "expected ) after typeof's operand");
            tape_cc_typeof_record_read(cc, cc->hold + start + offset, cc->pos, type, own_const);
            typed = cc->bail == NULL;
        }
        else
        {
            opened = true;
        }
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
    cc->typeof_ahead_depth -= 1;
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
        if (cc->placed_count != 0)
        {
            tape_cc_typeof_preserve_most(cc, v);
        }
        uint32_t own_const = 0;
        const uint32_t start = op->a;
        const uint32_t outer = op->b;
        const uint32_t at = cc->hold + start + (flags & BUSTER_TAPE_TYPEOF_OFFSET);
        uint32_t type;
        if (automatic)
        {
            const uint32_t pos = cc->pos;
            cc->pos = at;
            uint32_t equals = 0;
            TapeAutoTypeShape shape;
            (void)tape_cc_auto_type_declarator(cc, 1, &equals, &shape);
            cc->pos = pos;
            type = tape_cc_auto_type_deduce(cc, tape_cc_auto_type_value(cc, v), &shape);
            tape_cc_auto_type_unmark(cc, cc->auto_type_marked - 1u);
        }
        else
        {
            type = tape_cc_typeof_value(cc, v, &own_const);
        }
        tape_cc_discard(cc, v);
        cc->vtop -= 1;
        tape_cc_dead_leave(cc);
        cc->unevaluated -= (uint32_t)!automatic;
        cc->typeof_unevaluated -= (uint32_t)!automatic;
        tape_cc_typeof_record(cc, at, automatic ? at + 1u : cc->pos, type, own_const);
        cc->last = op->c;
        cc->otop -= 1;
        BUSTER_TAPE_HOLD_END(cc, start, outer);
        state = (flags & BUSTER_TAPE_TYPEOF_STATEMENT) != 0 ? tape_cc_stmt_expr_statements(cc, false) : TAPE_EXPR_OPERAND;
    }
    return state;
}

// What a read of a declaration's specifiers from `start` bound before it left at the typeof at `at`, unbound again
// before the specifiers are read again (tape_cc_typeof_retry): the reader binds what it read whether or not it left.
// - Each enumerator of each enum's body opened there whose name is before `at`, the one whose value holds the typeof
//   among them (bound after its value). Its binding was no other's: the reader looks for a redefinition before the
//   value, and would have left there.
// - Each tag of a record or an enum whose body is opened there, where the read made its type: a record's type is one
//   of the types made since the declaration's start (`types` there were then), an enum's where no enum was declared
//   before its definition (tape_cc_enum_forward's, whose placeholder the definition completes). Another stays, and its
//   definition read again leaves as clang's error would.
static void tape_cc_typeof_unbind(TapeCC* cc, uint32_t start, uint32_t at, uint32_t types)
{
    uint32_t bodies[8];
    uint32_t open = 0;
    uint32_t depth = 0;
    uint32_t pending = 0;          // the enumerator being read, plus 1
    for (uint32_t i = start; i < at; i += 1)
    {
        const uint32_t kind = cc->kinds[i];
        const uint32_t before = i > start ? cc->kinds[i - 1u] : (uint32_t)TAPE_EOF;
        const bool inside = open != 0 && depth == bodies[open - 1u];
        if (inside && (kind == TAPE_COMMA || kind == TAPE_RBRACE) && pending != 0)
        {
            cc->bindings[pending - 1u] = (TapeValue){ .kind = TAPE_VALUE_NONE };
            pending = 0;
        }
        if (inside && kind == TAPE_IDENT && (before == TAPE_COMMA || before == TAPE_LBRACE))
        {
            pending = cc->data[i] + 1u;
        }
        const bool tagged = kind == TAPE_LBRACE && before == TAPE_IDENT && i > start + 1u;
        const uint32_t keyword = tagged ? cc->kinds[i - 2u] : before;
        const bool body = kind == TAPE_LBRACE && keyword == TAPE_KW_ENUM;
        if (tagged && (keyword == TAPE_KW_ENUM || keyword == TAPE_KW_STRUCT || keyword == TAPE_KW_UNION))
        {
            const uint32_t tag = cc->data[i - 1u];
            const uint32_t type = cc->tags[tag];
            const bool made = keyword == TAPE_KW_ENUM ? cc->forward_enum_count == 0 : type != 0 && (type >> BUSTER_TAPE_TYPE_SHIFT) >= types;
            if (made)
            {
                cc->tags[tag] = 0;
            }
        }
        depth += kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE;
        depth -= kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE;
        if (inside && kind == TAPE_RBRACE)
        {
            open -= 1;
        }
        if (body && open < 8u)
        {
            bodies[open] = depth;
            open += 1;
        }
    }
    if (pending != 0)
    {
        cc->bindings[pending - 1u] = (TapeValue){ .kind = TAPE_VALUE_NONE };
    }
}

// The specifiers of the declaration at statement level being read (tape_cc_declaration), which starts `start` tokens
// past TapeCC.hold (its tokens held while they are read), left at a typeof or an __auto_type whose type isn't known
// (tape_cc_typeof_wanted, at TapeCC.typeof_wanted_at): its operand or initializer read ahead, and the specifiers read
// again into `spec`, until they are read or leave for something else (`types` is TapeCC.type_count at the start, for
// tape_cc_typeof_unbind). Whether any were read. The specifiers' own typeof or __auto_type (nothing but what
// tape_cc_typeof_lead takes between the start and it) is read ahead from the declaration's start; a typeof inside them
// (an enumerator's value, a member's type, a typeof's type name, an attribute's argument) at its own token, where the
// declaration's names are in scope as they are at its start. A typeof whose type name holds another leaves at that
// one, which is read first: a chain is read from its innermost out (#4622). Where nothing is read ahead (an __auto_type
// without an initializer, a typeof after other type specifiers), the reason stays.
static __attribute__((noinline, cold)) bool tape_cc_typeof_retry(TapeCC* cc, TapeSpec* spec, uint32_t start, uint32_t types)
{
    bool specified = false;
    bool trying = true;
    uint32_t tries = 0;
    // Where the last read of the specifiers left, from the start (UINT32_MAX for nowhere the loop reads).
    const uint32_t stopped = cc->typeof_wanted_at;
    uint32_t left = stopped != UINT32_MAX && stopped >= cc->hold + start && cc->typeof_wanted_window == cc->windows ? stopped - (cc->hold + start) : UINT32_MAX;
    while (trying)
    {
        const uint32_t first = cc->hold + start;
        const uint32_t at = cc->typeof_wanted_at;
        const bool here = cc->bail == tape_cc_typeof_wanted && cc->typeof_wanted_window == cc->windows && at != UINT32_MAX && at >= first;
        uint32_t lead = 0;
        if (here)
        {
            cc->pos = first;
            lead = tape_cc_typeof_lead(cc);
        }
        const bool own = here && first + lead == at;
        trying = here && tries < BUSTER_TAPE_TYPEOF_TRIES && (cc->kinds[at] == TAPE_KW_TYPEOF || (own && cc->kinds[at] == TAPE_KW_AUTO_TYPE));
        if (trying)
        {
            // The declaration's own typeof or __auto_type is read from its start (tape_cc_typeof_ahead takes the
            // tokens before it); one inside it from its own token. The read goes back to where it began.
            const uint32_t recorded = cc->typeof_count;
            cc->bail = NULL;
            cc->pos = own ? first : at;
            tape_cc_typeof_ahead(cc);
            if (cc->bail == NULL && cc->typeof_count != recorded)
            {
                cc->pos = cc->hold + start;
                if ((spec->attributes.flags & BUSTER_TAPE_ATTR_CLEANUP) != 0)
                {
                    // (The last read's cleanup attribute, before the typeof, is read again: it counts once.)
                    cc->cleanups->unplaced -= 1;
                }
                if (left != UINT32_MAX)
                {
                    tape_cc_typeof_unbind(cc, cc->pos, cc->pos + left, types);
                }
                specified = tape_cc_specifiers(cc, spec);
                const uint32_t now = cc->hold + start;
                const uint32_t again = cc->typeof_wanted_at;
                left = again != UINT32_MAX && again >= now && cc->typeof_wanted_window == cc->windows ? again - now : UINT32_MAX;
            }
            else if (cc->bail == NULL)
            {
                // Nothing read ahead (an __auto_type without an initializer).
                tape_cc_bail(cc, tape_cc_typeof_wanted);
                trying = false;
            }
            // (Otherwise the read ahead left: for a typeof inside its type name, which the loop reads first, or for
            // another reason, which ends it.)
        }
        tries += 1;
    }
    return specified;
}

// Whether the typeof at `at` (in the window), in a declarator that starts `start` tokens past the hold, names
// an identifier the declarator itself declared (an earlier parameter, nested or not): clang's parameter scope
// has hidden the outer binding behind the parameter by there, and the read ahead resolves only that outer
// binding, so it leaves rather than type the operand as the wrong object. An identifier after `.` or `->` is a
// member's, and a tag's after struct, union or enum is no object's: neither is the declarator's. The operand is
// looked at through tape_cc_peek, a window may end inside it; the declarator's tokens before it are held.
static __attribute__((noinline, cold)) bool tape_cc_typeof_param_named(TapeCC* cc, uint32_t start, uint32_t at)
{
    bool named = false;
    bool closed = false;
    uint32_t names[64];
    uint32_t count = 0;
    uint32_t depth = 1;
    uint32_t prev = TAPE_LPAREN;
    const uint32_t at_rel = at - cc->hold;
    const uint32_t saved_rel = cc->pos - cc->hold;
    cc->pos = at;
    for (uint32_t k = 2; !named && !closed; k += 1)
    {
        const uint32_t kind = tape_cc_peek(cc, k);
        if (kind == TAPE_EOF)
        {
            named = true;
        }
        else
        {
            depth += kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE;
            depth -= kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE;
            closed = depth == 0;
            if (!closed && kind == TAPE_IDENT && prev != TAPE_DOT && prev != TAPE_ARROW)
            {
                if (count < 64u)
                {
                    names[count] = cc->data[cc->pos + k];
                    count += 1;
                }
                else
                {
                    named = true;
                }
            }
            prev = kind;
        }
    }
    cc->pos = cc->hold + saved_rel;
    if (!named)
    {
        // (The declarator's own identifiers before the typeof: those a parameter list holds, at its depth or a
        // nested one's — not the ones a typeof operand or an array's size holds, which name outer objects as
        // the operand here may.)
        uint32_t groups = 0;
        uint32_t skipped = UINT32_MAX;
        for (uint32_t j = cc->hold + start; j < cc->hold + at_rel && !named; j += 1)
        {
            const uint32_t here = cc->kinds[j];
            const uint32_t before = j != 0 ? cc->kinds[j - 1u] : (uint32_t)TAPE_EOF;
            const bool candidate = here == TAPE_IDENT && groups != 0 && skipped == UINT32_MAX && before != TAPE_DOT && before != TAPE_ARROW &&
                                   before != TAPE_KW_STRUCT && before != TAPE_KW_UNION && before != TAPE_KW_ENUM;
            bool held = false;
            for (uint32_t n = 0; candidate && n < count; n += 1)
            {
                held = held || cc->data[j] == names[n];
            }
            named = held;
            skipped = here == TAPE_LPAREN && before == TAPE_KW_TYPEOF && skipped == UINT32_MAX ? groups : skipped;
            skipped = here == TAPE_LBRACKET && skipped == UINT32_MAX ? groups : skipped;
            groups += here == TAPE_LPAREN || here == TAPE_LBRACKET || here == TAPE_LBRACE;
            groups -= here == TAPE_RPAREN || here == TAPE_RBRACKET || here == TAPE_RBRACE;
            skipped = groups == skipped ? UINT32_MAX : skipped;
        }
    }
    return named;
}

// Whether a typeof in the declarator (starting `start` tokens past the hold, ending at `end` in the window)
// that the specifier reader took as a name's named the declarator's own identifier
// (tape_cc_typeof_param_named): `typeof(n)` for an earlier parameter `n` resolves the outer `n` there, where
// clang's is the parameter's, and never left for the read ahead to refuse it.
static __attribute__((noinline, cold)) bool tape_cc_typeof_declarator_named(TapeCC* cc, uint32_t start, uint32_t end)
{
    bool named = false;
    const uint32_t end_rel = end - cc->hold;
    const uint32_t saved_rel = cc->pos - cc->hold;
    for (uint32_t rel = start; rel < end_rel && !named; rel += 1)
    {
        const uint32_t i = cc->hold + rel;
        if (cc->kinds[i] == TAPE_KW_TYPEOF)
        {
            cc->pos = i;
            named = tape_cc_peek(cc, 1) == TAPE_LPAREN && tape_cc_typeof_param_named(cc, start, i);
            cc->pos = cc->hold + saved_rel;
        }
    }
    return named;
}

// A declaration's declarator (tape_cc_declaration, which starts `start` tokens past the hold its tokens are held
// from) that left at a typeof of an expression in a parameter's type (tape_cc_typeof_wanted at its token): its
// operand read ahead at its own token (tape_cc_typeof_ahead — where the earlier parameters are staged, not bound,
// so one naming them leaves, tape_cc_typeof_param_named), and the declarator read again from its start, until it
// is read. What the failed read staged was put back by the declarator reader itself
// (tape_cc_declarator_complex).
static __attribute__((noinline, cold)) void tape_cc_typeof_retry_declarator(TapeCC* cc, uint32_t base, TapeDeclarator* out, const TapeSpec* spec, uint32_t start, uint32_t unplaced)
{
    uint32_t tries = 0;
    bool trying = true;
    while (trying)
    {
        const uint32_t at = cc->typeof_wanted_at;
        // (The guard looks ahead far enough to move the window: the token is found by its place past the hold.)
        const uint32_t at_rel = at - cc->hold;
        trying = cc->typeof_wanted_window == cc->windows && at != UINT32_MAX && at >= cc->hold + start &&
                 cc->kinds[at] == TAPE_KW_TYPEOF && cc->kinds[at + 1u] == TAPE_LPAREN && tries < BUSTER_TAPE_TYPEOF_TRIES &&
                 !tape_cc_typeof_param_named(cc, start, at);
        tries += 1;
        if (trying)
        {
            const uint32_t recorded = cc->typeof_count;
            cc->bail = NULL;
            cc->pos = cc->hold + at_rel;
            tape_cc_typeof_ahead(cc);
            trying = cc->bail == NULL && cc->typeof_count != recorded;
            if (trying)
            {
                // (What the failed read staged was put back by its reader; a cleanup attribute it read counted
                // once there, and counts once here.)
                if (cc->cleanups != NULL)
                {
                    cc->cleanups->unplaced = unplaced;
                }
                cc->pos = cc->hold + start;
                tape_cc_declaration_declarator(cc, base, out, spec);
                trying = cc->bail == tape_cc_typeof_wanted;
            }
            else if (cc->bail == NULL)
            {
                // Nothing read ahead.
                tape_cc_bail(cc, tape_cc_typeof_wanted);
            }
        }
    }
}

// A _Generic association's type name (tape_cc_generic_select, and the engine's read of it again in
// tape_cc_special), whose typeof of an expression isn't known: read ahead at its token and the type name again,
// until read (a typeof of a typeof is read from its innermost out, tape_cc_typeof_type_name). `from` is the type
// name's first token past the caller's hold (tape_cc_generic_select holds the _Generic's tokens), `start` its
// place in the window where there is no hold, which a refill since the caller put it there invalidates.
static __attribute__((noinline, cold)) uint32_t tape_cc_typeof_generic_type(TapeCC* cc, uint32_t from, uint32_t start)
{
    const uint32_t entry_windows = cc->windows;
    uint32_t type = tape_cc_type_name(cc);
    uint32_t tries = 0;
    bool trying = true;
    while (trying)
    {
        const uint32_t at = cc->typeof_wanted_at;
        trying = cc->bail == tape_cc_typeof_wanted && cc->typeof_wanted_window == cc->windows && at != UINT32_MAX &&
                 cc->kinds[at] == TAPE_KW_TYPEOF && cc->kinds[at + 1u] == TAPE_LPAREN && tries < BUSTER_TAPE_TYPEOF_TRIES &&
                 (cc->hold != UINT32_MAX || cc->windows == entry_windows);
        tries += 1;
        if (trying)
        {
            const uint32_t recorded = cc->typeof_count;
            cc->bail = NULL;
            cc->pos = at;
            tape_cc_typeof_ahead(cc);
            trying = cc->bail == NULL && cc->typeof_count != recorded;
            if (trying)
            {
                cc->pos = cc->hold != UINT32_MAX ? cc->hold + from : start;
                type = tape_cc_type_name(cc);
            }
            else if (cc->bail == NULL)
            {
                // Nothing read ahead.
                tape_cc_bail(cc, tape_cc_typeof_wanted);
            }
        }
    }
    return type;
}

#endif
