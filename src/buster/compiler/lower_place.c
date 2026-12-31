// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What an assignment, `++` or `--` changes has to be a modifiable lvalue (C17 6.3.2.1p1, 6.5.2.4p1, 6.5.3.1p1, 6.5.16p2, #6496): an object, whose
// type is neither `const` nor an array nor a struct or union with a `const` member. The typer knows all of that about an expression, and is
// too slow to be asked about each of a program's stores. So wf_place_check_cold asks it only about those that the tokens in front of the operator leave open:
//   - a store to a name alone needs one whose type is `const`;
//   - a store that goes through something, `*x = `, `x[i] = ` or `x->y = `, needs a name in its operand whose type mentions `const`;
//   - behind a `)` stand most of the values that aren't lvalues.
// A name's type has its code in WfEngine.ident_ty_extra, and place_member says which members have a `const` in theirs. The walk says where the operand ends when it applies the
// assignment, and the last four tokens settle most (wf_place_is_plain). For the others it follows the types where only names make up the operand (wf_place_check_store_warm), and
// asks the typer about the rest.
// Whole records and arrays aren't in it: the emitters of an assignment treat them apart, and call wf_place_check_whole_cold.
// Both drivers walk the same text (compiler/lower_walk_expr.c), so they refuse alike. What isn't evaluated is the typer's own.
// compiler/lower.c includes this file behind the typer.

static inline bool wf_place_is_step(uint8_t k)
{
    return k == WF_TOK_INC || k == WF_TOK_DEC;
}

static inline bool wf_place_is_store(uint8_t k)
{
    return (uint8_t)(k - WF_TOK_ASSIGN) <= WF_TOK_SHR_ASSIGN - WF_TOK_ASSIGN;
}

// Whether a token of kind K ends an operand.
static inline bool wf_place_ends_operand(uint8_t k)
{
    return k <= WF_TOK_FLOAT || k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET || k == WF_TOK_RBRACE;
}

// The opening bracket of the closing one at P where another pair lies between them, or 0 if there is none. Every token has its depth of parentheses, and a `(` that of what
// follows it.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_place_open_far_cold(const WfEngine* eng, uint32_t p)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint8_t* const depths = eng->tile->paren_depth;
    const bool paren = kinds[p] == WF_TOK_RPAREN;
    uint32_t result = 0u;
    uint32_t q = p;
    while (paren && result == 0u && q != 0u)
    {
        const __mmask64 here = q >= 64u ? ~UINT64_C(0) : ~(~UINT64_C(0) >> q);
        const __m512i k = _mm512_maskz_loadu_epi8(here, kinds + (int64_t)q - 64);
        const __m512i d = _mm512_maskz_loadu_epi8(here, depths + (int64_t)q - 64);
        const uint64_t opens = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_LPAREN)) & _mm512_cmpeq_epi8_mask(d, _mm512_set1_epi8((char)(depths[p] + 1u)));
        result = opens != 0u ? q - 1u - (uint32_t)__builtin_clzll(opens) : 0u;
        q = q >= 64u ? q - 64u : 0u;
    }
    uint32_t depth = paren ? 0u : 1u;
    while (depth != 0u && q != 0u)
    {
        q -= 1u;
        const uint8_t k = kinds[q];
        depth += k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET || k == WF_TOK_RBRACE ? 1u : 0u;
        depth -= k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET || k == WF_TOK_LBRACE ? 1u : 0u;
        result = depth == 0u ? q : 0u;
    }
    return result;
}

// The opening bracket of the closing one at P: most have no other pair between them. P itself if it has none, or only the `{` that a body starts
// with: a walk to the left goes on in front of what is returned, and that `{` ends it.
static inline __attribute__((always_inline)) uint32_t wf_place_open_cold(const WfEngine* eng, uint32_t p)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t result = 0u;
    // `(` to `]` are 16 to 21, and an opening one is even.
    const __mmask64 here = p >= 64u ? ~UINT64_C(0) : ~(~UINT64_C(0) >> p);
    const __m512i k = _mm512_sub_epi8(_mm512_maskz_loadu_epi8(here, kinds + (int64_t)p - 64), _mm512_set1_epi8(WF_TOK_LPAREN));
    const __mmask64 brackets = _mm512_cmple_epu8_mask(k, _mm512_set1_epi8(WF_TOK_RBRACKET - WF_TOK_LPAREN));
    const uint64_t closes = _mm512_mask_test_epi8_mask(brackets, k, _mm512_set1_epi8(1));
    const uint64_t opens = brackets & ~closes;
    if (BUSTER_LIKELY(opens > closes))
    {
        result = p - 1u - (uint32_t)__builtin_clzll(opens);
    }
    else
    {
        result = wf_place_open_far_cold(eng, p);
    }
    return result != 0u ? result : p;
}

// Whether a keyword of kind K and the parentheses behind it are one operand: `_Generic(...)` and `__builtin_...(...)`, but not `sizeof (x)`, whose
// operand can go on.
static inline bool wf_place_is_call_word(uint8_t k)
{
    return k > WF_TOK_KW_ALIGNOF && k < WF_TOK_PRAGMA_PACK && k != WF_TOK_KW_EXTENSION && k != WF_TOK_KW_REAL && k != WF_TOK_KW_IMAG;
}

static inline bool wf_place_is_control(uint8_t k)
{
    return k == WF_TOK_KW_IF || k == WF_TOK_KW_WHILE || k == WF_TOK_KW_FOR || k == WF_TOK_KW_SWITCH;
}

// Whether the parentheses [OPEN, CLOSE] are a cast's. Those of a `for` can start with a type, too: `for (int i = 0; ...) *p = i`.
static bool wf_place_is_cast(WfEngine* eng, uint32_t open, uint32_t close)
{
    const uint8_t* const kinds = eng->tile->kind;
    return !(open != 0u && wf_place_is_control(kinds[open - 1u])) && wf_holds_type_cold(eng, open, close);
}

// The first of the prefix operators and casts in front of token S, but for `++` and `--`, or S if there is none. *BINARY becomes true if a binary operator stands in
// front of them.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_place_front_cold(WfEngine* eng, uint32_t s, bool* binary)
{
    const uint8_t* const kinds = eng->tile->kind;
    bool more = s > 1u;
    while (more)
    {
        const uint8_t k = kinds[s - 1u];
        const uint8_t before = kinds[s - 2u];
        const bool either = k == WF_TOK_STAR || k == WF_TOK_AMP || k == WF_TOK_PLUS || k == WF_TOK_MINUS;
        more = either || k == WF_TOK_LNOT || k == WF_TOK_BITNOT || k == WF_TOK_KW_EXTENSION || k == WF_TOK_KW_REAL || k == WF_TOK_KW_IMAG ||
               k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF;
        // `x++ * y` or `x * ++*y`: what stands in front of the `++` tells.
        const uint32_t left = either && wf_place_is_step(before) && s > 3u ? s - 3u : s - 2u;
        if (either && wf_place_ends_operand(kinds[left]) && kinds[left] != WF_TOK_RBRACE)
        {
            // Behind a `)` it is `(T)*p`, or the statement of an `if`, or a product.
            const uint32_t open = kinds[left] == WF_TOK_RPAREN ? wf_place_open_cold(eng, left) : 0u;
            more = open != 0u && (wf_place_is_control(kinds[open - 1u]) || wf_place_is_cast(eng, open, left));
            *binary = !more;
        }
        else if (k >= WF_TOK_LOR && k <= WF_TOK_PERCENT && !either)
        {
            *binary = true;
        }
        else if (k == WF_TOK_RPAREN && wf_place_is_cast(eng, wf_place_open_cold(eng, s - 1u), s - 1u))
        {
            s = wf_place_open_cold(eng, s - 1u) + 1u;
            more = true;
        }
        s -= more ? 1u : 0u;
        more = more && s > 1u;
    }
    return s;
}

// The first token of the operand that ends in front of token A, with its prefix operators and casts, or A if there is none. A postfix operator at A
// (STEP) binds closer than those. *BINARY says that
// another operator stands in front of it, which belongs to the left side of an assignment too: `a + b = 1`.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_place_start_cold(WfEngine* eng, uint32_t a, bool step, bool* binary)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t s = a;
    bool more = a > 1u;
    // The postfix expression, from its end.
    while (more)
    {
        const uint8_t k = kinds[s - 1u];
        const uint8_t before = s > 1u ? kinds[s - 2u] : (uint8_t)WF_TOK_EOF;
        more = false;
        if (k == WF_TOK_RBRACKET || wf_place_is_step(k))
        {
            s = wf_place_is_step(k) ? s - 1u : wf_place_open_cold(eng, s - 1u);
            more = s > 1u;
        }
        else if (k == WF_TOK_IDENT && (before == WF_TOK_DOT || before == WF_TOK_ARROW))
        {
            s -= 2u;
            more = s > 1u;
        }
        else if (k == WF_TOK_RBRACE)
        {
            // A compound literal, whose type stands in front of it.
            const uint32_t open = wf_place_open_cold(eng, s - 1u);
            s = open > 1u && kinds[open - 1u] == WF_TOK_RPAREN ? wf_place_open_cold(eng, open - 1u) : a;
        }
        else if (k == WF_TOK_RPAREN)
        {
            s = wf_place_open_cold(eng, s - 1u);
            const uint8_t callee = s != 0u ? kinds[s - 1u] : (uint8_t)WF_TOK_EOF;
            const bool control = wf_place_is_control(callee);
            // A call, but for `if (a) (b) = 1` and `(T)(b)->c`, whose first parentheses aren't a function.
            const uint32_t first = callee == WF_TOK_RPAREN ? wf_place_open_cold(eng, s - 1u) : 0u;
            const bool called = first != 0u && !wf_place_is_control(kinds[first - 1u]) && !wf_place_is_cast(eng, first, s - 1u);
            more = callee == WF_TOK_IDENT || callee == WF_TOK_RBRACKET || called;
            // `_Generic(...)`, `__builtin_...(...)` and their like.
            s -= !more && !control && wf_place_is_call_word(callee) ? 1u : 0u;
        }
        else
        {
            s -= k <= WF_TOK_FLOAT ? 1u : 0u;
        }
    }
    *binary = false;
    return s < a && !step ? wf_place_front_cold(eng, s, binary) : s;
}

// Whether the type T, or what it points to or is made of, is `const`.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_place_mentions_const_cold(WfEngine* eng, WfType t)
{
    bool result = (wf_type_own_quals(eng, t.code) & BUSTER_WF_TYPE_CONST) != 0u;
    while (!result && (wf_type_is_array(t) || (wf_type_is_pointer(t) && !wf_ty_is_void_pointer(t.word))) && !wf_ty_is_fn_type(t.word))
    {
        t = wf_type_is_array(t) ? wf_type_element(eng, t) : wf_type_target(eng, t);
        result = (wf_type_own_quals(eng, t.code) & BUSTER_WF_TYPE_CONST) != 0u;
    }
    return result;
}

// What wf_place_is asks about the type of the name ID, which has a row.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_place_row_cold(WfEngine* eng, uint32_t id)
{
    const WfType t = wf_type_make(wf_val_type(eng->binds[id]), wf_ident_code(eng, id));
    const bool own = (wf_type_own_quals(eng, t.code) & BUSTER_WF_TYPE_CONST) != 0u;
    return (own ? BUSTER_WF_PLACE_OWN : 0u) | (wf_place_mentions_const_cold(eng, t) ? BUSTER_WF_PLACE_BELOW : 0u);
}

// Whether the type of the name ID is as WHAT says.
static inline __attribute__((always_inline)) bool wf_place_is(WfEngine* eng, uint32_t id, uint32_t what)
{
    const uint32_t code = eng->ident_ty_extra[id];
    const uint32_t consts = ((what & BUSTER_WF_PLACE_OWN) != 0u ? BUSTER_WF_TYPE_CONST : 0u) |
                            ((what & BUSTER_WF_PLACE_BELOW) != 0u ? BUSTER_WF_TYPE_CONST_ALL & ~BUSTER_WF_TYPE_CONST : 0u);
    bool result = false;
    if (BUSTER_UNLIKELY((code & (consts | BUSTER_WF_TYPE_ROW)) != 0u))
    {
        result = (code & BUSTER_WF_TYPE_ROW) == 0u || (wf_place_row_cold(eng, id) & what) != 0u;
    }
    return result;
}

// Whether the name ID is no object, a function or an enumeration constant, or a pointer to a function, which with a `*` is one.
static inline __attribute__((always_inline)) bool wf_place_is_no_object(const WfEngine* eng, uint32_t id)
{
    const WfBind b = eng->binds[id];
    const uint32_t kind = wf_bind_sym_kind(b);
    return kind == WF_SYM_FUNC || kind == WF_SYM_ENUM_CONST || wf_bind_is_imm(b) || wf_ty_is_callable(wf_val_type(b));
}

// Where KEY is in the set of the parameters with `register` (WfEngine.place_register_set), or would be.
static uint64_t* wf_place_register_slot(const WfEngine* eng, uint64_t key)
{
    const uint32_t mask = eng->place_register_cap - 1u;
    uint32_t at = (uint32_t)(key * UINT64_C(0x9e3779b97f4a7c15) >> 32) & mask;
    while (eng->place_register_set[at] != 0u && eng->place_register_set[at] != key)
    {
        at = (at + 1u) & mask;
    }
    return &eng->place_register_set[at];
}

// Adds KEY to it. At most half of its places are taken.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_register_add_cold(WfEngine* eng, uint64_t key)
{
    if (eng->place_register_count * 2u >= eng->place_register_cap)
    {
        const uint32_t cap = eng->place_register_cap;
        uint64_t* const was = eng->place_register_set;
        const uint32_t more = cap != 0u ? cap * 2u : BUSTER_WF_PLACE_REGISTERS;
        uint64_t* const set = mmap(NULL, (size_t)more * sizeof(*set), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); // zeros
        if (set == MAP_FAILED)
        {
            wf_fail_cold(eng, "out of memory for the parameters with 'register'");
        }
        else
        {
            eng->place_register_set = set;
            eng->place_register_cap = more;
            for (uint32_t i = 0u; i < cap; i += 1u)
            {
                if (was[i] != 0u)
                {
                    *wf_place_register_slot(eng, was[i]) = was[i];
                }
            }
            (void)(cap != 0u ? munmap(was, (size_t)cap * sizeof(*was)) : 0);
        }
    }
    if (!eng->failed)
    {
        uint64_t* const slot = wf_place_register_slot(eng, key);
        eng->place_register_count += *slot == 0u ? 1u : 0u;
        *slot = key;
    }
}

// The function FN has a body, and of its parameters, whose words are PIDS, those of WHICH have `register`: no `&` may take the address of one, or of a member of it (C17 6.7.1p6).
// They are noted with their function's name, since the optimizer's copy of a body has no list. A local's binding knows its declaration (WfEngine.undo_at).
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_note_registers_cold(WfEngine* eng, uint32_t fn, const uint32_t* pids, const WfParamMask* which)
{
    _Static_assert(BUSTER_WF_MAX_PARAMS == 128u, "the function's reader asks both words");
    const uint64_t function = (uint64_t)fn << 32;
    for (uint32_t w = 0u; w < BUSTER_WF_MAX_PARAMS / 64u; w += 1u)
    {
        for (uint64_t left = which->word[w]; left != 0u; left &= left - 1u)
        {
            const uint32_t id = pids[w * 64u + (uint32_t)_tzcnt_u64(left)] & BUSTER_WF_PARAM_ID_MASK;
            wf_place_register_add_cold(eng, function);
            wf_place_register_add_cold(eng, function | id);
        }
    }
}

// Whether a `&` in the body of the function FN has to ask whether its operand is a parameter with `register`: BUSTER_WF_VAL_LVAL or 0.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_place_has_registers_cold(const WfEngine* eng, uint32_t fn)
{
    return *wf_place_register_slot(eng, (uint64_t)fn << 32) != 0u ? BUSTER_WF_PLACE_REGISTER : 0u;
}

// Whether the visible object ID was declared with `register`.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_place_is_register_cold(WfEngine* eng, uint32_t id)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t u = wf_undo_of(eng, id);
    const uint32_t at = u != UINT32_MAX ? eng->undo_at[u] : 0u;
    bool result = false;
    // The body's `{` stands for the parameters. Those of a function that -O0 expands aren't among its body's names.
    if (u == UINT32_MAX || (at != 0u && kinds[at - 1u] == WF_TOK_LBRACE))
    {
        result = eng->place_register_count != 0u && *wf_place_register_slot(eng, (uint64_t)eng->place_fn << 32 | id) != 0u;
    }
    else
    {
        // From the declarator to the declaration's beginning, by way of the groups in it.
        uint32_t q = at;
        while (q != 0u && !result && kinds[q - 1u] != WF_TOK_SEMI && kinds[q - 1u] != WF_TOK_LBRACE)
        {
            const uint8_t k = kinds[q - 1u];
            result = k == WF_TOK_KW_REGISTER;
            const uint32_t open = k == WF_TOK_RPAREN || k == WF_TOK_RBRACE || k == WF_TOK_RBRACKET ? wf_place_open_cold(eng, q - 1u) : q - 1u;
            q = open;
        }
    }
    return result;
}

// The name that the operand [s, e) designates, alone or by a member of it: `x`, `(x.y).z`, or what a `_Generic` or `__builtin_choose_expr` chose of these. UINT32_MAX if it is
// anything else, such as `*p`, `x[i]`, `x->y` or a call.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_place_named_cold(WfEngine* eng, uint32_t s, uint32_t e)
{
    const uint8_t* const kinds = eng->tile->kind;
    const WfNames names = wf_names_now(eng);
    uint32_t result = UINT32_MAX;
    bool more = true;
    while (more && s < e && !eng->failed)
    {
        const uint8_t k = kinds[s];
        const uint32_t open = s + (k == WF_TOK_LPAREN ? 0u : 1u);
        const bool whole = open < e && kinds[open] == WF_TOK_LPAREN && wf_group_end(kinds, open, e) == e;
        uint32_t other = 0u;
        more = false;
        if (e >= s + 3u && kinds[e - 1u] == WF_TOK_IDENT && kinds[e - 2u] == WF_TOK_DOT)
        {
            e -= 2u;
            more = true;
        }
        else if (k == WF_TOK_KW_EXTENSION)
        {
            s += 1u;
            more = true;
        }
        else if (k == WF_TOK_IDENT && e == s + 1u)
        {
            result = eng->tile->data[s];
        }
        else if (k == WF_TOK_LPAREN && whole)
        {
            s += 1u;
            e -= 1u;
            more = true;
        }
        else if (k == WF_TOK_KW_GENERIC && whole)
        {
            more = wf_generic_const_pick_cold(eng, s, e, &s, &e, &other);
        }
        else if (whole && wf_is_named_builtin(eng, s, WF_BUILTIN_CHOOSE_EXPR))
        {
            more = wf_choose_split_cold(eng, open, e - 1u, &s, &e, &other, &other);
        }
    }
    wf_names_take_back(eng, names);
    return result;
}

// Whether the `&` at token P is the prefix operator: `(T)&x`, `if (c) &x` and `{ } &x`, but not `x & y`, `f(x) & y`, `(T){ x } & y` or `x++ & y`.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_place_is_prefix_cold(WfEngine* eng, uint32_t p)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint8_t before = p != 0u ? kinds[p - 1u] : (uint8_t)WF_TOK_SEMI;
    bool result = !wf_place_ends_operand(before) && !wf_place_is_step(before);
    if (before == WF_TOK_RPAREN)
    {
        const uint32_t open = wf_place_open_cold(eng, p - 1u);
        result = open != 0u && (wf_place_is_control(kinds[open - 1u]) || wf_place_is_cast(eng, open, p - 1u));
    }
    else if (before == WF_TOK_RBRACE)
    {
        // Behind a block, but not behind a compound literal, whose braces follow a cast.
        const uint32_t open = wf_place_open_cold(eng, p - 1u);
        result = open < 2u || kinds[open - 1u] != WF_TOK_RPAREN || !wf_place_is_cast(eng, wf_place_open_cold(eng, open - 1u), open - 1u);
    }
    return result;
}

// The operand of a `&` ends in front of token END, or in front of the `)` there that are around the operator. If it is a name or a member of it, `&x`, `&(x)` or `&(x.y).z`, that
// is no `register` variable.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_ask_register_cold(WfEngine* eng, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t name = UINT32_MAX;
    bool more = end > 1u;
    while (more)
    {
        // Where such an operand starts. Of any other, the token in front is no `&`, or what lies between is no name.
        uint32_t s = end - 1u;
        while (s > 2u && kinds[s] == WF_TOK_IDENT && kinds[s - 1u] == WF_TOK_DOT)
        {
            s -= 2u;
        }
        if (kinds[s] == WF_TOK_RPAREN)
        {
            s = wf_place_open_cold(eng, s);
            s -= s != 0u && (kinds[s - 1u] == WF_TOK_KW_GENERIC || wf_is_named_builtin(eng, s - 1u, WF_BUILTIN_CHOOSE_EXPR)) ? 1u : 0u;
        }
        while (s != 0u && kinds[s - 1u] == WF_TOK_KW_EXTENSION)
        {
            s -= 1u;
        }
        name = s != 0u && kinds[s - 1u] == WF_TOK_AMP && wf_place_is_prefix_cold(eng, s - 1u) ? wf_place_named_cold(eng, s, end) : UINT32_MAX;
        end -= 1u;
        more = name == UINT32_MAX && end > 1u && kinds[end] == WF_TOK_RPAREN;
    }
    if (name != UINT32_MAX && wf_place_is_register_cold(eng, name) && wf_checks_on(eng))
    {
        wf_fail_cold(eng, "the address of a 'register' variable cannot be taken");
    }
}

// Marks those members that have been declared since the last time and have a `const` in their types. Nearly none has a type whose code says that it may.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_mark_members_cold(WfEngine* eng)
{
    while (eng->place_fields < eng->struct_field_count)
    {
        eng->place_fields += 1u;
        const WfStructField* const f = &eng->struct_fields[eng->place_fields];
        const WfTypeCode code = wf_field_code(f);
        if (BUSTER_UNLIKELY(wf_place_code_mentions(eng, code, BUSTER_WF_TYPE_CONST_ALL)) && f->field_id != 0u)
        {
            const WfType t = wf_type_make(wf_ty_strip_bitfield(f->field_type), code);
            if (wf_place_mentions_const_cold(eng, t))
            {
                const bool own = (wf_type_own_quals(eng, code) & BUSTER_WF_TYPE_CONST) != 0u;
                eng->place_own = eng->place_own || own;
                const uint32_t marks = own ? BUSTER_WF_PLACE_OWN | BUSTER_WF_PLACE_BELOW : BUSTER_WF_PLACE_BELOW;
                eng->place_member[f->field_id >> 4 & (BUSTER_WF_PLACE_MEMBERS / 16u - 1u)] |= marks << ((f->field_id & 15u) << 1);
                eng->place_marked = true;
            }
        }
    }
}

// The struct or union that T is, or an array of T's elements, or 0.
static uint32_t wf_place_record(WfEngine* eng, WfType t)
{
    while (wf_type_is_array(t))
    {
        t = wf_type_element(eng, t);
    }
    const bool record = wf_expr_is_record(t) && !wf_ty_is_vector(eng, t.word) && !wf_ty_is_complex(eng, t.word);
    return record ? (t.word & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT : 0u;
}

// Whether the struct or union T, or one that lies in it at any depth, has a `const` member (C17 6.3.2.1p1). Each record is looked at once, those with
// the highest numbers first: one whose tag was declared before the outer one's has a lower number.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_place_has_const_cold(WfEngine* eng, WfType t)
{
    const uint32_t root = wf_place_record(eng, t);
    if (root != 0u)
    {
        wf_ensure_struct_parsed(eng, root);
    }
    wf_place_mark_members(eng);
    bool result = false;
    if (root != 0u && eng->place_own)
    {
        uint64_t found[BUSTER_WF_MAX_STRUCTS / 64u];
        uint64_t seen[BUSTER_WF_MAX_STRUCTS / 64u];
        const uint32_t words = eng->struct_count / 64u + 1u;
        memset(found, 0, words * sizeof(uint64_t));
        memset(seen, 0, words * sizeof(uint64_t));
        found[root / 64u] = UINT64_C(1) << (root % 64u);
        uint32_t w = root / 64u;
        bool more = true;
        while (more)
        {
            const uint64_t open = found[w] & ~seen[w];
            if (open != 0u)
            {
                const uint32_t sid = w * 64u + 63u - (uint32_t)__builtin_clzll(open);
                seen[w] |= UINT64_C(1) << (sid % 64u);
                for (uint32_t fi = eng->structs[sid].first_field; fi != 0u && !result; fi = eng->struct_fields[fi].next_field)
                {
                    const WfStructField* const f = &eng->struct_fields[fi];
                    const WfType member = wf_type_make(wf_ty_strip_bitfield(f->field_type), wf_field_code(f));
                    const uint32_t inner = wf_place_record(eng, member);
                    result = (wf_type_own_quals(eng, member.code) & BUSTER_WF_TYPE_CONST) != 0u;
                    found[inner / 64u] |= inner != 0u ? UINT64_C(1) << (inner % 64u) : 0u;
                    w = inner / 64u > w ? inner / 64u : w;
                }
                more = !result;
            }
            else
            {
                more = w != 0u;
                w -= more ? 1u : 0u;
            }
        }
    }
    return result;
}

// Refuses an assignment, or a `++` or `--` (STEP), whose operand is no lvalue.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_fail_cold(WfEngine* eng, bool step)
{
    if (wf_checks_on(eng))
    {
        wf_fail_cold(eng, step ? "the operand of '++' or '--' is not an lvalue" : "the left side of an assignment is not an lvalue");
    }
}

// Refuses X, which an assignment (STEP is false), or `++` or `--` changes, if it isn't a modifiable lvalue.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_check_modifiable_cold(WfEngine* eng, WfExprInfo x, bool step)
{
    const char* wrong = NULL;
    if (x.category == WF_CAT_VALUE)
    {
        wrong = step ? "the operand of '++' or '--' is not an lvalue" : "the left side of an assignment is not an lvalue";
    }
    else if (x.category == WF_CAT_FUNCTION)
    {
        wrong = "a function cannot be assigned to";
    }
    else if (x.category == WF_CAT_LVALUE && wf_type_is_array(x.type))
    {
        wrong = "an array cannot be assigned to";
    }
    else if (x.category == WF_CAT_LVALUE && step && wf_operand_class_cold(eng, x.type.word) == WF_OPERAND_RECORD)
    {
        wrong = "a struct or union value cannot be converted to a scalar type";
    }
    else if (x.category == WF_CAT_LVALUE && (wf_type_own_quals(eng, x.type.code) & BUSTER_WF_TYPE_CONST) != 0u)
    {
        wrong = "a const object cannot be changed";
    }
    else if (x.category == WF_CAT_LVALUE && wf_place_has_const_cold(eng, x.type))
    {
        wrong = "a struct or union with a const member cannot be assigned to";
    }
    if (wrong != NULL && wf_checks_on(eng))
    {
        wf_fail_cold(eng, wrong);
    }
}

// Refuses an assignment to an object of type TY, which is an array, a struct or a union, if it isn't modifiable, and its `++` or `--` (STEP).
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_check_whole_cold(WfEngine* eng, uint32_t ty, bool step)
{
    const bool record = !step && (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
    const uint32_t sid = record ? (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT : 0u;
    if (sid == 0u || eng->place_whole[sid % BUSTER_WF_PLACE_WHOLES] != sid)
    {
        const bool failed = eng->failed;
        wf_check_modifiable_cold(eng, wf_expr_designated(wf_type_make(ty, 0u)), step);
        eng->place_whole[sid % BUSTER_WF_PLACE_WHOLES] = eng->failed == failed && wf_checks_on(eng) ? sid : 0u;
    }
}

// Whether an operand can begin behind a token of kind K.
static inline __attribute__((always_inline)) bool wf_place_begins_behind(uint8_t k)
{
    const uint64_t starts = UINT64_C(1) << WF_TOK_EOF | UINT64_C(1) << WF_TOK_LPAREN | UINT64_C(1) << WF_TOK_LBRACE | UINT64_C(1) << WF_TOK_RBRACE | UINT64_C(1) << WF_TOK_LBRACKET |
                            UINT64_C(1) << WF_TOK_SEMI | UINT64_C(1) << WF_TOK_COMMA | UINT64_C(1) << WF_TOK_QUESTION | UINT64_C(0x7ff) << WF_TOK_ASSIGN;
    return k < 64u && (starts >> k & 1u) != 0u;
}

// Whether the `:` at token COLON is that of a `?`, and not of a label, a `case` or a `_Generic`: `case y ? 1 : 2: x = 3` has one of each.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_place_is_arm_cold(const uint8_t* kinds, uint32_t colon)
{
    // Without a `?` in its statement it is none, as nearly all aren't.
    uint32_t from = colon;
    bool asks = false;
    bool ends = false;
    while (from != 0u && !ends && !asks)
    {
        const __mmask64 here = from >= 64u ? ~UINT64_C(0) : ~(~UINT64_C(0) >> from);
        const __m512i k = _mm512_maskz_loadu_epi8(here, kinds + (int64_t)from - 64);
        const uint64_t stops = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_SEMI)) | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_LBRACE)) | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_RBRACE));
        ends = stops != 0u;
        asks = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_QUESTION)) > stops;
        from = from >= 64u ? from - 64u : 0u;
    }
    uint32_t colons = 1u; // that wait for their `?`
    uint32_t groups = 0u;
    uint32_t q = colon;
    bool more = asks;
    while (more && q > 1u)
    {
        q -= 1u;
        const uint8_t k = kinds[q];
        colons += k == WF_TOK_COLON ? 1u : 0u;
        colons -= k == WF_TOK_QUESTION ? 1u : 0u;
        const bool leaves = k == WF_TOK_LPAREN && groups == 0u;
        groups += k == WF_TOK_RPAREN ? 1u : 0u;
        groups -= k == WF_TOK_LPAREN && !leaves ? 1u : 0u;
        more = colons != 0u && !leaves && k != WF_TOK_SEMI && k != WF_TOK_LBRACE && k != WF_TOK_RBRACE && k != WF_TOK_KW_CASE;
    }
    return colons == 0u;
}

// The same for the few others: `else` and its like, the parentheses of an `if` or a loop, which aren't a cast, the `:` of a label, which isn't that of
// a `?`, and, for the operand of a prefix operator (HOW), that one.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_place_begins_cold(WfEngine* eng, uint32_t s, uint32_t how)
{
    const uint8_t* const kinds = eng->tok_kind;
    const uint8_t k = kinds[s - 1u];
    bool result = wf_place_begins_behind(k) || k == WF_TOK_KW_ELSE || k == WF_TOK_KW_DO || k == WF_TOK_KW_RETURN || (how == BUSTER_WF_PLACE_PREFIX && wf_place_is_step(k));
    if (k == WF_TOK_RPAREN)
    {
        result = wf_place_is_control(kinds[wf_place_open_cold(eng, s - 1u) - 1u]);
    }
    else if (k == WF_TOK_COLON)
    {
        result = !wf_place_is_arm_cold(kinds, s - 1u);
    }
    return result;
}

// Whether one of the names from token T to END has a `const` in its type.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_place_any_cold(WfEngine* eng, uint32_t t, uint32_t end)
{
    const uint8_t* const kinds = eng->tok_kind;
    bool result = false;
    for (; t < end; t += 1u)
    {
        const uint32_t id = eng->tok_data[t];
        const bool member = kinds[t - 1u] == WF_TOK_DOT || kinds[t - 1u] == WF_TOK_ARROW;
        result = result || kinds[t] == WF_TOK_KW_CONST ||
                 (kinds[t] == WF_TOK_IDENT && (member ? wf_place_member_bits(eng, id) != 0u : wf_place_is(eng, id, BUSTER_WF_PLACE_OWN | BUSTER_WF_PLACE_BELOW) || wf_place_is_no_object(eng, id)));
    }
    return result;
}

// Whether the tokens leave open that the operand that ends in front of token END is a modifiable lvalue: the last name's type is `const`, or the one
// that is indexed or pointed with to get there points to `const`, or something else than names, members and elements makes it up. An array or a
// struct passes on what it lies in. In parentheses all names count.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_place_is_open_cold(WfEngine* eng, uint32_t end, uint32_t how)
{
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    const uint32_t both = BUSTER_WF_PLACE_OWN | BUSTER_WF_PLACE_BELOW;
    uint32_t t = end - 1u;
    uint32_t found = 0u;                 // what the types of the names say, BUSTER_WF_PLACE_*
    uint32_t what = BUSTER_WF_PLACE_OWN; // and what counts of that here
    bool value = true;                   // whether an lvalue has to stand here for the operand to be one
    bool result = false;
    bool more = true;
    if (wf_place_is_step(kinds[t]) && how == BUSTER_WF_PLACE_STORE && kinds[t - 2u] == WF_TOK_STAR)
    {
        // `*x++ = 1`
        value = false;
        t -= 1u;
    }
    while (more && !result)
    {
        const uint8_t k = kinds[t];
        more = false;
        if (BUSTER_LIKELY(k == WF_TOK_IDENT))
        {
            const uint8_t before = kinds[t - 1u];
            more = before == WF_TOK_DOT || before == WF_TOK_ARROW;
            // A pointer's own `const` doesn't count for what it points to.
            const bool pointer = !more && what == both && (wf_val_type(eng->binds[datas[t]]) & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u && (wf_val_type(eng->binds[datas[t]]) & BUSTER_WF_TY_ARRAY) == 0u;
            const uint32_t is = more ? wf_place_member_bits(eng, datas[t]) : (!pointer && wf_place_is(eng, datas[t], BUSTER_WF_PLACE_OWN) ? BUSTER_WF_PLACE_OWN : 0u) |
                                                                         (wf_place_is(eng, datas[t], BUSTER_WF_PLACE_BELOW) ? BUSTER_WF_PLACE_BELOW : 0u);
            found |= is;
            result = (is & what) != 0u || (!more && wf_place_is_no_object(eng, datas[t]));
            what = before == WF_TOK_ARROW ? BUSTER_WF_PLACE_BELOW : what == BUSTER_WF_PLACE_BELOW ? both : what;
            value = value && before != WF_TOK_ARROW;
            t -= more ? 2u : 0u;
        }
        else if (k == WF_TOK_RBRACKET)
        {
            // The pointer can be the one between them, `i[p]`.
            const uint32_t open = wf_place_open_cold(eng, t);
            result = wf_place_any_cold(eng, open + 1u, t);
            t = open - 1u;
            what = both;
            value = false;
            more = true;
        }
        else if (k == WF_TOK_RPAREN)
        {
            // `(*p) = 1`, `(x) = 1`, `(p + 1)->x = 1`, but no call and no cast.
            const uint32_t open = wf_place_open_cold(eng, t);
            const uint8_t before = kinds[open - 1u];
            // `(x->y)`, `(*x)`: names and members alone.
            bool plain = true;
            for (uint32_t q = open + 1u + (kinds[open + 1u] == WF_TOK_STAR ? 1u : 0u); q < t && plain; q += 1u)
            {
                plain = kinds[q] == WF_TOK_IDENT || (kinds[q] | 1u) == WF_TOK_ARROW;
            }
            result = (value && !plain && (before != WF_TOK_STAR || how == BUSTER_WF_PLACE_POSTFIX)) || before == WF_TOK_IDENT || before == WF_TOK_RBRACKET || (before == WF_TOK_RPAREN && !wf_place_begins_cold(eng, open, how)) ||
                     wf_place_any_cold(eng, open + 1u, t);
            t = open;
        }
        else
        {
            result = true;
        }
    }
    if (!result && how == BUSTER_WF_PLACE_STORE && kinds[t - 1u] == WF_TOK_RPAREN && kinds[wf_place_open_cold(eng, t - 1u) - 1u] == WF_TOK_STAR)
    {
        // `*(T*)x = 1`, where only T counts. A product is no `*` in front of a cast.
        const uint32_t open = wf_place_open_cold(eng, t - 1u);
        result = !wf_place_is_cast(eng, open, t - 1u) || wf_place_any_cold(eng, open + 1u, t - 1u);
        t = open;
        found = 0u;
    }
    // What stands in front of it.
    if (!result && how != BUSTER_WF_PLACE_POSTFIX)
    {
        const bool target = kinds[t - 1u] == WF_TOK_STAR;
        result = (target && found != 0u) || !wf_place_begins_cold(eng, target ? t - 1u : t, how);
    }
    return result;
}

// Asks the typer about the operand that ends in front of token END.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_check_cold(WfEngine* eng, uint32_t end, uint32_t how)
{
    wf_place_mark_members(eng);
    if (!eng->failed && wf_place_is_open_cold(eng, end, how))
    {
        bool binary = false;
        const uint32_t s = wf_place_start_cold(eng, end, how == BUSTER_WF_PLACE_POSTFIX, &binary);
        const uint8_t* const kinds = eng->tok_kind;
        // `++x = 1` has no object, `*++x = 1`, `*(T*)++x = 1` and `*(T*)-(long)++x = 1` have one: of those the whole operand is typed, not just `x`.
        uint32_t whole = s;
        bool stepped = false;
        while (how == BUSTER_WF_PLACE_STORE && s < end && wf_place_is_step(kinds[whole - 1u]) && !stepped && !binary)
        {
            const uint32_t step = whole - 1u;
            whole = wf_place_front_cold(eng, step, &binary);
            stepped = whole == step;
        }
        // `y ? z : x = 1` stores to the whole. Behind the `:` of a label or a `case` an operand begins.
        const bool arm = how == BUSTER_WF_PLACE_STORE && whole != 0u && kinds[whole - 1u] == WF_TOK_COLON && !wf_place_begins_cold(eng, whole, how);
        if (binary || stepped || arm)
        {
            wf_place_fail_cold(eng, false);
        }
        else if (s < end)
        {
            // The typer takes 8 prefix operators, and C has pointers of 12 levels (C17 5.2.4.1): `************p = 1`, `(************p)++`.
            uint32_t t = whole;
            uint32_t e = end;
            uint32_t stars = 0u;
            bool more = true;
            while (more)
            {
                const bool star = kinds[t] == WF_TOK_STAR && kinds[t + 1u] == WF_TOK_STAR;
                // The stars are those of all that is in the group, but in `(**x + y) = 1`.
                bool sum = false;
                const bool group = kinds[t] == WF_TOK_LPAREN && kinds[t + 1u] == WF_TOK_STAR && kinds[e - 1u] == WF_TOK_RPAREN && wf_place_open_cold(eng, e - 1u) == t &&
                                   wf_place_start_cold(eng, e - 1u, false, &sum) == t + 1u;
                more = star || group;
                stars += star ? 1u : 0u;
                e -= group ? 1u : 0u;
                t += more ? 1u : 0u;
            }
            WfExprInfo x = wf_infer_expr_type_cold(eng, t, e, NULL);
            for (; stars != 0u; stars -= 1u)
            {
                x = wf_expr_deref(eng, x);
            }
            wf_check_modifiable_cold(eng, x, how != BUSTER_WF_PLACE_STORE);
        }
    }
}

// The type of an operand of names (WfPlaceNames), the tokens [FIRST, END), by following it from the one at token BASE on, which stands first in it but for parentheses and the `*` and `&` in
// front of those. In `i[p]` that isn't what the element is of, and *KNOWN is false.
BUSTER_WF_PRESERVE_END_COLD_OZ
static WfExprInfo wf_place_type_cold(WfEngine* eng, uint32_t first, uint32_t base, uint32_t end, bool* known)
{
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    WfExprInfo x = wf_expr_name_cold(eng, datas[base], false);
    uint32_t left = base; // from here on the operators have been applied, and up to
    uint32_t q = base + 1u;
    bool ok = true;
    while (ok && (q < end || left > first))
    {
        const uint8_t k = q < end ? kinds[q] : (uint8_t)WF_TOK_RPAREN;
        const uint8_t before = left > first ? kinds[left - 1u] : (uint8_t)WF_TOK_EOF;
        if (k == WF_TOK_LBRACKET)
        {
            ok = wf_type_is_array(x.type) || wf_type_is_pointer(x.type);
            x = ok ? wf_expr_deref(eng, x) : x;
            // To the token behind the `]`. No other bracket stands in between.
            while (kinds[q] != WF_TOK_RBRACKET)
            {
                q += 1u;
            }
            q += 1u;
        }
        else if ((k | 1u) == WF_TOK_ARROW)
        {
            x = wf_expr_member_cold(eng, k == WF_TOK_ARROW ? wf_expr_deref(eng, x) : x, datas[q + 1u], false);
            q += 2u;
        }
        else if (before == WF_TOK_STAR)
        {
            x = wf_expr_deref(eng, x);
            left -= 1u;
        }
        else if (before == WF_TOK_AMP)
        {
            x = wf_expr_value(wf_type_pointer_to(eng, x.type));
            left -= 1u;
        }
        else
        {
            ok = before == WF_TOK_LPAREN && q < end;
            left -= ok ? 1u : 0u;
            q += ok ? 1u : 0u;
        }
    }
    *known = ok;
    return x;
}

// Checks the store to an operand of names. Somewhere on the way a name stands that has, or whose namesake in another struct has, a `const` in its type.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_follow_cold(WfEngine* eng, uint32_t first, uint32_t base, uint32_t end)
{
    bool known = false;
    WfExprInfo x = wf_place_type_cold(eng, first, base, end, &known);
    if (known)
    {
        // `**x[i] = 1`. Whether the first is a product's doesn't matter, since that has no object.
        for (uint32_t s = first; eng->tok_kind[s - 1u] == WF_TOK_STAR; s -= 1u)
        {
            x = wf_expr_deref(eng, x);
        }
        wf_check_modifiable_cold(eng, x, false);
    }
    else
    {
        wf_place_check_cold(eng, end, BUSTER_WF_PLACE_STORE);
    }
}

// The element whose `]` is at token T has its pointer between the brackets, `i[p]`: what its first name says of a store to it, or through it, isn't what counts.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_ask_swapped_cold(WfEngine* eng, uint32_t t)
{
    const uint8_t* const kinds = eng->tok_kind;
    uint32_t depth = 1u;
    do
    {
        depth -= kinds[t] == WF_TOK_RBRACKET ? 1u : 0u;
        t += 1u;
        const bool member = depth == 0u && (kinds[t] | 1u) == WF_TOK_ARROW && kinds[t + 1u] == WF_TOK_IDENT;
        t += member ? 2u : 0u;
        depth += kinds[t] == WF_TOK_LBRACKET ? 1u : 0u;
    }
    while (kinds[t] != WF_TOK_EOF && (depth != 0u || (kinds[t] | 1u) == WF_TOK_ARROW));
    if (wf_place_changes(kinds[t]))
    {
        wf_place_check_cold(eng, t, wf_place_is_step(kinds[t]) ? BUSTER_WF_PLACE_POSTFIX : BUSTER_WF_PLACE_STORE);
    }
}

// The end of the operand of the prefix operator that the walk applies, `++` and `--` if STEP or else `&`. It has read up to WfEngine.place_end, a token
// behind the operand's end or behind the parentheses around the operator. *FROM_IO is where the operand begins with its prefix operators, and *TO_IO
// where it does without them.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_place_prefix_end_cold(WfEngine* eng, bool step, uint32_t* from_io, uint32_t* to_io)
{
    const uint8_t* const kinds = eng->tok_kind;
    uint32_t end = eng->place_end - 1u;
    if (kinds[end] == WF_TOK_RPAREN && (wf_role_lut[kinds[end + 1u]] & BUSTER_WF_ROLE_POSTFIX) != 0u)
    {
        end += 1u;
    }
    bool more = true;
    while (more)
    {
        bool binary = false;
        bool found = false;
        *from_io = wf_place_start_cold(eng, end, false, &binary);
        *to_io = step ? *from_io : wf_place_start_cold(eng, end, true, &binary);
        while (!step && wf_place_is_step(kinds[*from_io - 1u]))
        {
            // `&++x`, `&(T)++x`
            *from_io = wf_place_front_cold(eng, *from_io - 1u, &binary);
        }
        for (uint32_t t = *from_io; t < *to_io; t += 1u)
        {
            found = found || kinds[t] == WF_TOK_AMP;
        }
        // In `&(&x)[1]` the group is the operand of neither: it goes on.
        const bool ends = (wf_role_lut[kinds[end]] & BUSTER_WF_ROLE_POSTFIX) == 0u;
        more = kinds[end - 1u] == WF_TOK_RPAREN && !(ends && (step ? wf_place_is_step(kinds[*from_io - 1u]) : found));
        end -= more ? 1u : 0u;
    }
    return end;
}

// Whether the `++` or `--` of V may be the first of `++*++x` or `++*(T*)++x->y`, where tokens [FIRST, LAST] are the operand of the second, with a `*` or a `)` in front
// of that. V has another type than x then. For a member that is so of the second, too, so what is in front has to be a cast.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_place_is_through_cold(const WfEngine* eng, WfVal v, uint32_t first, uint32_t last)
{
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    const uint8_t closes = kinds[first - 3u];
    const bool cast = closes == WF_TOK_STAR || (closes == WF_TOK_IDENT && wf_bind_sym_kind(eng->binds[datas[first - 3u]]) == WF_SYM_TYPEDEF);
    return kinds[first] == WF_TOK_IDENT && (first == last || kinds[first - 2u] == WF_TOK_STAR || cast) && wf_val_type(v) != wf_val_type(eng->binds[datas[first]]);
}

BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_ask_prefix_cold(WfEngine* eng)
{
    uint32_t from = 0u;
    uint32_t to = 0u;
    const uint32_t end = wf_place_prefix_end_cold(eng, true, &from, &to);
    if (BUSTER_UNLIKELY(wf_place_is_step(eng->tok_kind[from - 1u]) && wf_place_is_step(eng->tok_kind[from - 2u])))
    {
        wf_place_fail_cold(eng, true); // `++--x`
    }
    wf_place_check_cold(eng, end, BUSTER_WF_PLACE_PREFIX);
    // `++*++x`: which of the two the walk applies can't be seen here, so each asks about both.
    bool binary = false;
    uint32_t inner = from - 1u;
    uint32_t outer = wf_place_front_cold(eng, inner, &binary);
    while (outer < inner && wf_place_is_step(eng->tok_kind[outer - 1u]) && !eng->failed)
    {
        wf_check_modifiable_cold(eng, wf_infer_expr_type_cold(eng, outer, end, NULL), true);
        inner = outer - 1u;
        outer = wf_place_front_cold(eng, inner, &binary);
    }
    // And `++*((T*)++x)`, whose inner one is applied behind the `)`.
    uint32_t last = end;
    while (eng->tok_kind[last - 1u] == WF_TOK_RPAREN && !eng->failed)
    {
        last -= 1u;
        const uint32_t first = wf_place_start_cold(eng, last, false, &binary);
        if (first < last && wf_place_is_step(eng->tok_kind[first - 1u]))
        {
            wf_place_check_cold(eng, last, BUSTER_WF_PLACE_PREFIX);
        }
    }
}

BUSTER_WF_PRESERVE_END_COLD_OZ static void wf_place_ask_odd_address_cold(WfEngine* eng, bool value);

// Whether the operand of a `&` that ends in front of token END is a member behind a `->`, or an element: `&(x + 1)->y`, `&((x)->y[1]).z`. That is an object, whatever stands in front.
BUSTER_WF_PRESERVE_END_COLD_OZ
static bool wf_place_is_pointed_to_cold(const WfEngine* eng, uint32_t end)
{
    const uint8_t* const kinds = eng->tok_kind;
    uint32_t s = end;
    uint32_t levels = 0u; // of parentheses around it that have been entered from behind
    bool more = true;
    while (more)
    {
        const uint32_t open = kinds[s - 1u] == WF_TOK_RPAREN ? wf_place_open_cold(eng, s - 1u) : 0u;
        const bool group = open != 0u && !wf_place_ends_operand(kinds[open - 1u]);
        const bool member = kinds[s - 1u] == WF_TOK_IDENT && kinds[s - 2u] == WF_TOK_DOT;
        levels += group ? 1u : 0u;
        s -= group ? 1u : member ? 2u : 0u;
        more = group || member;
    }
    const bool result = kinds[s - 1u] == WF_TOK_RBRACKET || (kinds[s - 1u] == WF_TOK_IDENT && kinds[s - 2u] == WF_TOK_ARROW);
    // To its first token.
    more = result;
    while (more)
    {
        const uint8_t k = kinds[s - 1u];
        const bool bracket = k == WF_TOK_RBRACKET;
        s = bracket || k == WF_TOK_RPAREN ? wf_place_open_cold(eng, s - 1u) : s;
        s -= !bracket && (k == WF_TOK_IDENT || kinds[s - 1u] == WF_TOK_IDENT) ? 1u : 0u;
        const bool member = !bracket && (kinds[s - 1u] | 1u) == WF_TOK_ARROW;
        s -= member ? 1u : 0u;
        more = (bracket || member) && s > 1u;
    }
    while (result && levels != 0u && kinds[s - 1u] == WF_TOK_LPAREN)
    {
        s -= 1u;
        levels -= 1u;
    }
    // Of the groups that are left it is the `&` only if it stands first in all, `((&x->y))`. Those of `&(x, *&y[1])` and `&(x, (*(&y->z)))` are others.
    const bool address = result && kinds[s - 1u] == WF_TOK_AMP;
    while (address && levels != 0u && kinds[s - 2u] == WF_TOK_LPAREN)
    {
        s -= 1u;
        levels -= 1u;
    }
    return address && levels == 0u;
}

// Asks about the operand of the `&` that the walk applies (C17 6.5.3.2p1): an object or a function, or a string literal. VALUE says that what the walk has
// is no object.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_ask_address_cold(WfEngine* eng, bool value)
{
    // `&x`, `&(x)->y`, `&((x)->y[1])`: the operand ends where the walk has read to, but for a token. Of `(&x->y)` it has read the `)`, too, and the `&` is among
    // the tokens. With another one, `&(&x)`, one of them may have a value.
    const WfPlaceNames x = wf_place_groups_cold(eng, eng->place_end - 1u);
    const bool plain = x.first != 0u && x.addresses + (eng->tok_kind[x.first - 1u] == WF_TOK_AMP ? 1u : 0u) == 1u && !wf_place_is_no_object(eng, eng->tok_data[x.base]);
    if (!plain && (value || !wf_place_is_pointed_to_cold(eng, eng->place_end - 1u)))
    {
        wf_place_ask_odd_address_cold(eng, value);
    }
}

// The rest of wf_place_ask_address_cold.
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_place_ask_odd_address_cold(WfEngine* eng, bool value)
{
    const uint8_t* const kinds = eng->tok_kind;
    uint32_t from = 0u;
    uint32_t to = 0u;
    const uint32_t end = wf_place_prefix_end_cold(eng, false, &from, &to);
    uint32_t first = to;
    while (first < end && kinds[first] == WF_TOK_LPAREN)
    {
        first += 1u;
    }
    const bool literal = kinds[first] == WF_TOK_STR && (kinds[end - 1u] == WF_TOK_STR || kinds[end - 1u] == WF_TOK_RPAREN);
    // `&x`, `&x.y`, `&(x)`
    bool names = !value && from + 1u == to;
    for (uint32_t t = first; t < end && names; t += 1u)
    {
        names = kinds[t] == WF_TOK_IDENT || (kinds[t] | 1u) == WF_TOK_ARROW || (kinds[t] == WF_TOK_RPAREN && t + first >= to + end);
    }
    for (uint32_t t = from; t < to && !names && !eng->failed; t += 1u)
    {
        if (kinds[t] == WF_TOK_AMP && !(literal && t + 1u == to))
        {
            const uint8_t category = wf_infer_expr_type_cold(eng, t + 1u, end, NULL).category;
            if ((category == WF_CAT_VALUE || category == WF_CAT_VOID) && wf_checks_on(eng))
            {
                wf_fail_cold(eng, BUSTER_WF_ADDRESS_ERROR);
            }
        }
    }
}
