// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The typer: the walk over an expression that nothing evaluates (#6202, C4), the third emitter of compiler/lower_walk_expr.c, beside -O0's
// micro-ops and the optimizer's IR. It makes no code. The value of an operand is its record, WfExprInfo: the type, whether it is an lvalue, and
// what else C asks about one. The walk's text says which token may stand where, and this file what a name, a call or an operator gives. The rules
// are the functions that evaluated code asks. Part of compiler/lower.c's unit.
//
//   wf_unary_expr_type_cold   the operand of `sizeof` and `_Alignof`, whose end the walk finds
//   wf_infer_expr_type_cold   all the tokens of a range: `__typeof__`, `_Generic`, and what the emitters want to know about an operand
//
// - All of an operand is read, also what has no part in its type: a call's arguments, the left side of `,`, the right side of `=`. Not read are
//   the values in a compound literal, and in a statement expression the statements in front of the last one, but for what they declare.
// - Where a type depends on a constant, the readers of constants are asked, which ask this walk in turn. compiler/lower_type_answers.c keeps the answers.

// The values, operators and casts that wait, of the outermost question and of all that are asked inside it.
#define BUSTER_WF_TYPE_STACK 512u // as many as evaluated code has
#define BUSTER_WF_TYPE_CASTS 128u
// d_osp's bit for the operand of `sizeof`, which ends in front of a binary operator. Evaluated code has another use for it.
#define BUSTER_WF_TYPE_UNARY 0x80u

typedef struct WfTypeCast WfTypeCast;
struct WfTypeCast
{
    WfType to;
    uint32_t from; // the operand's first token
};

typedef struct WfTypeWalk WfTypeWalk;
struct WfTypeWalk
{
    uint32_t limit;    // the operand ends in front of this token at the latest
    uint32_t next;     // where the last walk ended
    uint32_t top;      // the values and operators below it belong to the walks around this one
    uint32_t cast_top; // and these casts
    bool aligned;      // whether the alignment that an object or member has of its own is asked for
    WfExprInfo vals[BUSTER_WF_TYPE_STACK];
    uint32_t behind[BUSTER_WF_TYPE_STACK]; // the first token of the right operand of the operator behind each value
    uint32_t ops[BUSTER_WF_TYPE_STACK];
    WfTypeCast casts[BUSTER_WF_TYPE_CASTS];
};

BUSTER_WF_COLD static WfExprInfo wf_type_walk_expr(WfEngine* eng, WfTypeWalk* tw, uint32_t p, uint32_t d_osp);

static inline WfExprInfo wf_type_int_value(void)
{
    return wf_expr_value(wf_type_int(WF_RANK_INT, false));
}

// Whether one more value and one more operator can wait.
static inline bool wf_type_push_room(uint32_t sb, uint32_t vsp, uint32_t d_osp)
{
    return sb + vsp + 1u < BUSTER_WF_TYPE_STACK && (d_osp & 0x3fu) < BUSTER_WF_EXPR_OSP_LIMIT && sb + (d_osp & 0x3fu) < BUSTER_WF_TYPE_STACK;
}

// ---------------------------------------------------------------------------
// Overloaded names (compiler/lower_overload.c)
// ---------------------------------------------------------------------------

// The overloaded name X where it goes to an object of type TO, which says which of the functions it is.
BUSTER_WF_COLD
static WfExprInfo wf_type_settled_cold(WfEngine* eng, WfExprInfo x, WfType to)
{
    const uint32_t id = wf_ov_resolve_addr_cold(eng, x.type.code, to);
    return id != 0u ? wf_expr_name_cold(eng, id, false) : wf_type_int_value();
}

// The operand X where its value or its type is used. An overloaded name is the one function that it can mean then, or an error.
static inline WfExprInfo wf_type_settled(WfEngine* eng, WfExprInfo x)
{
    return BUSTER_UNLIKELY(x.type.word == BUSTER_WF_TY_OV_SENTINEL) ? wf_type_settled_cold(eng, x, (WfType){ 0u, 0u }) : x;
}

// The value of the expression at P: wf_type_walk_expr's, settled.
static inline WfExprInfo wf_type_walk_value(WfEngine* eng, WfTypeWalk* tw, uint32_t p, uint32_t d_osp)
{
    return wf_type_settled(eng, wf_type_walk_expr(eng, tw, p, d_osp));
}

// Whether what the name ID, a function's, means has to be found: it is overloaded or can't be used.
static inline bool wf_type_is_overloaded(const WfEngine* eng, uint32_t id)
{
    const WfBind b = eng->binds[id];
    return BUSTER_UNLIKELY(eng->has_overloads) && wf_bind_sym_kind(b) == WF_SYM_FUNC && (wf_bind_fn_is_overload(b) || wf_ov_is_unavailable_cold(eng, id));
}

// The function that the name ID at token P means, where no `(` is behind it. An overloaded one is ID still, for its target to pick, or for the
// call in `(f)(x)` and `(&f)(x)`, which reads the arguments (wf_type_call_of_cold).
BUSTER_WF_COLD
static uint32_t wf_type_overloaded_name_cold(WfEngine* eng, uint32_t p)
{
    const uint32_t id = eng->tile->data[p];
    if (!wf_bind_fn_is_overload(eng->binds[id]))
    {
        (void)wf_ov_resolve_addr_cold(eng, id, (WfType){ 0u, 0u }); // fails
    }
    return id;
}

// The name at token P.
static inline WfExprInfo wf_type_name(WfEngine* eng, const WfTypeWalk* tw, uint32_t p)
{
    uint32_t id = eng->tile->data[p];
    if (BUSTER_UNLIKELY(wf_type_is_overloaded(eng, id)))
    {
        id = wf_type_overloaded_name_cold(eng, p);
    }
    return wf_expr_name_cold(eng, id, tw->aligned);
}

// ---------------------------------------------------------------------------
// Calls
// ---------------------------------------------------------------------------

// The parameters of the function NAME whose call has ARGS arguments, or if that is 0 of the one that X is or points to. *RESULT is the call's
// value. A wrong count of arguments is refused here (C17 6.5.2.2p2).
BUSTER_WF_PRESERVE_COLD_OZ
static WfCallee wf_type_callee_cold(WfEngine* eng, uint32_t name, WfExprInfo x, uint32_t args, WfExprInfo* result)
{
    WfCallee callee = {
        .sig = NULL,
        .words = 0u,
        .count = 0u,
    };
    uint32_t sig = 0u;
    if (name != 0u)
    {
        if (BUSTER_UNLIKELY(eng->fn_proto_idx[name] != 0u))
        {
            wf_materialize_fn_proto_cold(eng, name);
        }
        const WfBind b = eng->binds[name];
        wf_check_half_float_fn(eng, name);
        *result = wf_expr_value(wf_type_plain(eng, wf_type_make(wf_val_type(b), wf_ident_code(eng, name))));
        wf_call_count_check_cold(eng, b, args);
        if (wf_bind_fn_has_plain_sig(b))
        {
            callee.words = wf_bind_fn_plain_off(b);
            callee.count = wf_bind_fn_plain_nparams(b);
        }
        sig = wf_bind_fn_call_sig(b);
    }
    else
    {
        const WfType function = wf_ty_is_fn_type(x.type.word) || !wf_type_is_pointer(x.type) ? x.type : wf_type_target(eng, x.type);
        const bool calls = wf_ty_is_fn_type(function.word);
        wf_call_through_check_cold(eng, x.type.word, args);
        *result = wf_expr_value(calls ? wf_type_result(eng, function) : wf_type_int(WF_RANK_INT, false));
        sig = calls ? eng->arr_info[(function.word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT].elem_stride : 0u;
    }
    if (sig != 0u && sig <= eng->fn_sig_count)
    {
        callee.sig = &eng->fn_sigs[sig];
        callee.count = callee.sig->nparams;
    }
    return callee;
}

// The call whose `(` is at *P_IO of the function NAME, or if that is 0 of the value X. Each argument is checked for its parameter. *P_IO gets the
// token behind the `)`.
BUSTER_WF_COLD
static WfExprInfo wf_type_arguments_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t name, WfExprInfo x, uint32_t* p_io)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t lparen = *p_io;
    const uint32_t close = wf_group_end(kinds, lparen, tw->limit);
    uint32_t p = lparen + 1u;
    WfExprInfo result;
    const WfCallee callee = wf_type_callee_cold(eng, name, x, wf_count_args_cold(kinds, p, close - 1u), &result);
    bool more = kinds[p] != WF_TOK_RPAREN && !eng->failed;
    for (uint32_t i = 0u; more; i += 1u)
    {
        const WfExprInfo arg = wf_type_walk_expr(eng, tw, p, 0u);
        if (i < callee.count)
        {
            const uint32_t word = callee.sig != NULL ? wf_fn_sig_param_word(eng, callee.sig, i) : eng->fn_sig_ext_words[callee.words + i];
            const uint32_t to = wf_param_word_type(eng, word);
            wf_check_object_type(eng, to, BUSTER_WF_INCOMPLETE_CALL);
            if (BUSTER_UNLIKELY(arg.type.word == BUSTER_WF_TY_OV_SENTINEL))
            {
                (void)wf_type_settled_cold(eng, arg, wf_type_make(to, 0u)); // the parameter says which one it is
            }
            else
            {
                const WfExprInfo from = wf_expr_null_constant_cold(eng, to, wf_expr_convert(eng, arg), p, tw->next);
                (void)(wf_convert_may_fail(to, from.type.word) &&
                       wf_convert_arg_type_invalid_cold(eng, to, from.type.word, (from.flags & BUSTER_WF_EXPR_NULL_POINTER) != 0u));
            }
        }
        else
        {
            wf_check_open_arg(eng, wf_type_settled(eng, arg).type.word);
        }
        p = tw->next;
        more = kinds[p] == WF_TOK_COMMA && !eng->failed;
        p += more ? 1u : 0u;
    }
    wf_expect(eng, eng->failed || p + 1u == close, p);
    *p_io = close;
    return result;
}

// The call at *P_IO of the builtin with row SIG. Each argument is checked for its parameter.
BUSTER_WF_COLD
static WfExprInfo wf_type_builtin_cold(WfEngine* eng, WfTypeWalk* tw, const WfBuiltinSig* sig, uint32_t* p_io)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t close = wf_group_end(kinds, *p_io + 1u, tw->limit);
    const uint32_t end = close - 1u;
    uint32_t p = *p_io + 2u;
    const uint32_t args = wf_count_args_cold(kinds, p, end);
    WfExprInfo first = wf_type_int_value();
    WfExprInfo result = sig->result < WF_BT_SAME ? wf_expr_value(wf_builtin_type_cold(eng, sig->result)) : first;
    wf_builtin_check_count_cold(eng, sig, args);
    if (args != 0u && args >= sig->least)
    {
        for (uint32_t i = 0u; i < args && !eng->failed; i += 1u)
        {
            if (i != 0u && sig->params[i < 4u ? i : 3u] == WF_BT_CONSTANT)
            {
                // The others are constants, too.
                wf_builtin_check_constants_cold(eng, sig, p, end, first.type.word);
                i = args;
            }
            else
            {
                const WfExprInfo converted = wf_expr_convert(eng, wf_type_walk_value(eng, tw, p, 0u));
                const WfExprInfo checked = sig->params[i < 4u ? i : 3u] == WF_BT_CSTR
                                               ? wf_expr_null_constant_cold(eng, wf_builtin_type_cold(eng, WF_BT_CSTR).word, converted, p, tw->next)
                                               : converted;
                const WfExprInfo arg = wf_expr_value(checked.type);
                first = i == 0u ? arg : first;
                wf_builtin_check_arg_cold(eng, sig, i, arg.type, first.type.word, (checked.flags & BUSTER_WF_EXPR_NULL_POINTER) != 0u);
                wf_expect(eng, tw->next == (i + 1u < args ? wf_find_comma(kinds, p, end) : end), tw->next);
                p = tw->next + 1u;
            }
        }
        result = wf_expr_value(wf_builtin_call_type_cold(eng, sig, first.type, args));
    }
    *p_io = close;
    return result;
}

// The value of an atomic builtin's call at P: void, a truth value, or an object like the one that its first argument points to. The arguments have been
// checked, some more than once, and declare their names now.
BUSTER_WF_COLD
static WfExprInfo wf_type_atomic_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t p, uint32_t ret)
{
    WfExprInfo result = wf_expr_value(ret == WF_AB_RET_BOOL ? wf_type_int(WF_RANK_BOOL, false) : wf_type_make(wf_ty_void(), 0u));
    const uint32_t end = wf_group_end(eng->tile->kind, p + 1u, tw->limit) - 1u;
    uint32_t behind = p + 2u;
    wf_forget_text_cold(eng, behind, end);
    if (ret == WF_AB_RET_OBJECT && !eng->failed)
    {
        const WfExprInfo pointer = wf_expr_convert(eng, wf_type_walk_value(eng, tw, p + 2u, 0u));
        result = wf_expr_convert(eng, wf_expr_prefix_cold(eng, BUSTER_WF_TYPE_DEREF, pointer, pointer.type));
        behind = tw->next;
    }
    wf_declare_operand(eng, behind, end);
    return result;
}

// The call at *P_IO of a name that isn't declared: a builtin's, or an error.
BUSTER_WF_COLD
static WfExprInfo wf_type_builtin_name_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t* p_io)
{
    const uint32_t p = *p_io;
    const uint32_t id = eng->tile->data[p];
    const uint32_t close = wf_group_end(eng->tile->kind, p + 1u, tw->limit);
    const bool checks = wf_checks_on(eng) && !eng->failed;
    const WfBuiltinSig* const sig = wf_builtin_sig_at(eng, p);
    const bool named = sig != NULL;
    const bool choose = !named && wf_is_named_builtin(eng, p, WF_BUILTIN_CHOOSE_EXPR);
    WfExprInfo x = wf_type_int_value();
    WfType folded = x.type;
    const bool folds = !named && !choose && wf_folded_builtin_type_cold(eng, p, &folded);
    const bool other = !named && !choose && !folds;
    const WfAtomicBuiltin* const atomic = other ? wf_atomic_builtin_of(eng, id) : NULL;
    const WfSyncBuiltin* const sync = other && atomic == NULL ? wf_sync_builtin_of(eng, id) : NULL;
    const WfC11AtomicBuiltin* const c11 = other && atomic == NULL && sync == NULL ? wf_c11_atomic_of(eng, id) : NULL;
    if (named)
    {
        x = wf_type_builtin_cold(eng, tw, sig, p_io);
    }
    else if (choose)
    {
        // It is the operand that it takes, an lvalue too, and the other one has no part in it.
        uint32_t from = 0u;
        uint32_t to = 0u;
        uint32_t other = 0u;
        uint32_t other_end = 0u;
        if (wf_choose_split_cold(eng, p + 1u, close - 1u, &from, &to, &other, &other_end))
        {
            if (other < from)
            {
                wf_type_operand(eng, other, other_end);
            }
            x = wf_type_walk_expr(eng, tw, from, 0u);
            wf_expect(eng, tw->next == to, tw->next);
            if (other > from)
            {
                wf_type_operand(eng, other, other_end);
            }
        }
        *p_io = close;
    }
    else if (folds)
    {
        if (wf_is_named_builtin(eng, p, WF_BUILTIN_TYPES_COMPATIBLE_P))
        {
            (void)wf_ce_types_cold(eng, p + 2u, close - 1u); // for its errors
        }
        else
        {
            wf_type_operand(eng, p + 2u, close - 1u);
        }
        x = wf_expr_value(folded);
        *p_io = close;
    }
    else if (atomic != NULL)
    {
        if (checks)
        {
            wf_atomic_check_uneval_cold(eng, atomic, p + 2u, close - 1u);
        }
        x = wf_type_atomic_cold(eng, tw, p, atomic->ret);
        *p_io = close;
    }
    else if (sync != NULL)
    {
        if (checks)
        {
            wf_sync_check_uneval_cold(eng, sync, p + 2u, close - 1u);
        }
        x = wf_type_atomic_cold(eng, tw, p, sync->ret);
        *p_io = close;
    }
    else if (c11 != NULL)
    {
        wf_c11_atomic_check_uneval_cold(eng, c11, p + 1u, close - 1u);
        x = wf_type_atomic_cold(eng, tw, p, c11->ret);
        *p_io = close;
    }
    else
    {
        // It is one of the library's functions, or fails.
        x = wf_expr_name_cold(eng, id, false);
        *p_io = p + 1u;
    }
    return x;
}

// The call of the function ID whose `(` is at *P_IO. *P_IO gets the token behind its `)`.
BUSTER_WF_COLD
static WfExprInfo wf_type_call_of_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t id, uint32_t* p_io)
{
    WfExprInfo x;
    if (BUSTER_UNLIKELY(wf_type_is_overloaded(eng, id)))
    {
        // The arguments say which one it is, and have been read and converted then. Its prototype need not be read for its result.
        const uint32_t lparen = *p_io;
        *p_io = wf_group_end(eng->tile->kind, lparen, tw->limit);
        const uint32_t found = wf_ov_resolve_direct_call_cold(eng, id, lparen, *p_io);
        wf_declare_operand(eng, lparen + 1u, *p_io - 1u);
        id = found != 0u ? found : id;
        wf_check_half_float_fn(eng, id);
        x = wf_expr_value(wf_type_plain(eng, wf_type_make(wf_val_type(eng->binds[id]), wf_ident_code(eng, id))));
    }
    else
    {
        x = wf_type_arguments_cold(eng, tw, id, wf_type_int_value(), p_io);
    }
    return x;
}

// The name at *P_IO in front of a `(`: a call, or a name whose call is a postfix operator.
BUSTER_WF_COLD
static WfExprInfo wf_type_call_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t* p_io)
{
    const uint32_t p = *p_io;
    const uint32_t id = eng->tile->data[p];
    const WfBind b = eng->binds[id];
    WfExprInfo x;
    if (BUSTER_LIKELY(wf_bind_sym_kind(b) == WF_SYM_FUNC))
    {
        *p_io = p + 1u;
        x = wf_type_call_of_cold(eng, tw, id, p_io);
    }
    else if (b != 0u)
    {
        x = wf_expr_name_cold(eng, id, false);
        *p_io = p + 1u;
    }
    else
    {
        x = wf_type_builtin_name_cold(eng, tw, p_io);
    }
    return x;
}

// ---------------------------------------------------------------------------
// The other operands
// ---------------------------------------------------------------------------

// The string literals at *P_IO: an array (C17 6.4.5p6).
BUSTER_WF_COLD
static WfExprInfo wf_type_string_cold(WfEngine* eng, const WfTypeWalk* tw, uint32_t* p_io)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t s = *p_io;
    const uint32_t end = wf_kind_run_end(kinds, s, tw->limit, WF_TOK_STR);
    const uint32_t width = wf_str_adj_width(eng, s, tw->limit);
    wf_str_adj_check_cold(eng, s, tw->limit);
    uint32_t units = 1u; // with the terminator
    for (uint32_t p = s; p < end; p += 1u)
    {
        const uint32_t at = datas[p];
        const __m512i text = _mm512_loadu_si512((const void*)(eng->src + at + 1u));
        const uint64_t quotes = (uint64_t)_mm512_cmpeq_epi8_mask(text, _mm512_set1_epi8('"'));
        const uint64_t escapes = (uint64_t)_mm512_cmpeq_epi8_mask(text, _mm512_set1_epi8('\\'));
        // A wide literal counts code units, not source bytes (#5345).
        if (BUSTER_LIKELY(width == 1u && quotes != 0u && (escapes == 0u || (quotes & (0u - quotes)) < (escapes & (0u - escapes)))))
        {
            units += (uint32_t)__builtin_ctzll(quotes);
        }
        else
        {
            const uint32_t raw = (uint32_t)(wf_scan_string(eng->src, at, eng->src_arena_cap) - at);
            const uint32_t length = raw >= 2u ? raw - 2u : 0u;
            units += width > 1u ? wf_unescape_wide_cold(eng, eng->src + at + 1u, length, width, NULL, 0u) / width
                                : wf_unescape_str_cold(eng, eng->src + at + 1u, length, NULL);
        }
    }
    const uint32_t unit = width == 4u ? wf_ty_scalar(2u, wf_str_adj_is_char32(eng, s, end)) : width == 2u ? wf_ty_scalar(1u, true) : wf_ty_scalar(0u, false);
    WfExprInfo x = wf_expr_designated(wf_type_array_of(eng, wf_type_make(unit, 0u), units));
    x.flags = BUSTER_WF_EXPR_STRING;
    *p_io = end;
    return x;
}

// The generic selection at *P_IO, a `_Generic(`. What its control's type picks is the whole expression, as it is.
BUSTER_WF_COLD
static WfExprInfo wf_type_generic_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t* p_io)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t close = wf_group_end(kinds, *p_io + 1u, tw->limit);
    const WfType control = wf_type_value(eng, wf_type_walk_value(eng, tw, *p_io + 2u, 0u).type);
    const uint32_t end = tw->next;
    const bool listed = kinds[end] == WF_TOK_COMMA;
    WfExprInfo x = wf_type_int_value();
    uint32_t from = 0u;
    uint32_t to = 0u;
    wf_expect(eng, listed || end == close - 1u, end);
    if (listed && wf_generic_pick_cold(eng, end + 1u, close - 1u, control, &from, &to))
    {
        wf_generic_check_cold(eng, end + 1u, from);
        x = wf_type_walk_expr(eng, tw, from, 0u);
        wf_expect(eng, tw->next == to, tw->next);
        wf_generic_check_cold(eng, to, close - 1u);
    }
    else
    {
        wf_fail_cold(eng, "_Generic has no association");
    }
    *p_io = close;
    return x;
}

// The call at *P_IO of a builtin whose name is a keyword.
BUSTER_WF_COLD
static WfExprInfo wf_type_keyword_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t* p_io)
{
    const uint32_t p = *p_io;
    const uint8_t k = eng->tile->kind[p];
    const uint32_t close = wf_group_end(eng->tile->kind, p + 1u, tw->limit);
    const WfBuiltinSig* const sig = wf_builtin_sig_at(eng, p);
    const bool object = wf_builtin_takes_object(k);
    WfExprInfo x;
    if (sig != NULL)
    {
        x = wf_type_builtin_cold(eng, tw, sig, p_io);
    }
    else if (object || k == WF_TOK_KW_ATOMIC_STORE_N || k == WF_TOK_KW_ATOMIC_CMPXCHG_N || k == WF_TOK_KW_SYNC_SYNCHRONIZE)
    {
        if (wf_checks_on(eng) && !eng->failed)
        {
            wf_atomic_kw_check_uneval_cold(eng, k, p + 2u, close - 1u);
        }
        x = wf_type_atomic_cold(eng, tw, p, object ? WF_AB_RET_OBJECT : k == WF_TOK_KW_ATOMIC_CMPXCHG_N ? WF_AB_RET_BOOL : WF_AB_RET_VOID);
    }
    else
    {
        x = wf_expr_value(wf_builtin_result_type_cold(eng, p, close, wf_walk_type()));
    }
    *p_io = close;
    return x;
}

// The operand at *P_IO, which is no name, no `int` and no `(`.
BUSTER_WF_COLD
static WfExprInfo wf_type_rare_atom_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t* p_io)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t p = *p_io;
    const uint32_t data = eng->tile->data[p];
    const uint8_t k = kinds[p];
    const bool call = kinds[p + 1u] == WF_TOK_LPAREN;
    WfExprInfo x = wf_type_int_value();
    *p_io = p + 1u;
    if (k == WF_TOK_CHAR || k == WF_TOK_INT64 || k == WF_TOK_FLOAT)
    {
        x = wf_expr_number_cold(eng, k, data);
    }
    else if (k == WF_TOK_STR)
    {
        *p_io = p;
        x = wf_type_string_cold(eng, tw, p_io);
    }
    else if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF)
    {
        // Its operand is read for its errors.
        (void)wf_eval_sizeof_size_cold(eng, p, tw->limit, k == WF_TOK_KW_ALIGNOF, p_io);
        x = wf_expr_value(BUSTER_WF_TARGET_SIZE_T);
    }
    else if (k == WF_TOK_LAND && kinds[p + 1u] == WF_TOK_IDENT)
    {
        // GNU C's `&&label`
        wf_type_label_cold(eng, eng->tile->data[p + 1u], false);
        x = wf_expr_value(wf_type_make(wf_ty_ptr(wf_ty_void(), 0u), 0u));
        *p_io = p + 2u;
    }
    else if (k == WF_TOK_PP_NUMBER && wf_pp_number_data_is_imaginary(eng, data))
    {
        x = wf_expr_value(wf_type_make(wf_cx_imag_const_type_cold(eng, data), 0u));
    }
    else if (k == WF_TOK_PP_NUMBER)
    {
        wf_fail_pp_number_cold(eng, data);
    }
    else if (k == WF_TOK_KW_GENERIC && call)
    {
        *p_io = p;
        x = wf_type_generic_cold(eng, tw, p_io);
    }
    else if (k >= WF_TOK_KW_BUILTIN_VA_START && k <= WF_TOK_KW_LAST && call)
    {
        *p_io = p;
        x = wf_type_keyword_cold(eng, tw, p_io);
    }
    else
    {
        wf_fail_no_operand_cold(eng, p);
        *p_io = p;
    }
    return x;
}

// The statement expression at *P_IO: its last statement's value, typed while what the block declares is bound.
BUSTER_WF_COLD
static WfExprInfo wf_type_block_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t* p_io)
{
    const uint32_t p = *p_io;
    const uint32_t close = wf_group_end(eng->tile->kind, p, tw->limit);
    const uint32_t binds = eng->undo_count;
    const uint32_t tags = eng->tag_undo_count;
    uint32_t end = 0u;
    const uint32_t last = wf_stmt_expr_open_cold(eng, p + 2u, close >= p + 4u ? close - 2u : p + 2u, &end);
    WfExprInfo x = wf_expr_value(wf_type_make(wf_ty_void(), 0u));
    if (last < end)
    {
        x = wf_expr_convert(eng, wf_type_walk_value(eng, tw, last, BUSTER_WF_EXPR_UNUSED));
        x.bit_width = 0u; // it keeps no width
        wf_expect(eng, tw->next == end, tw->next);
    }
    wf_forget_names_cold(eng, binds, tags);
    *p_io = close;
    return x;
}

// The compound literal of type NAMED at *P_IO, its `{`.
BUSTER_WF_COLD
static WfExprInfo wf_type_literal_cold(WfEngine* eng, const WfTypeWalk* tw, WfType named, uint32_t* p_io)
{
    const uint32_t lbrace = *p_io;
    const uint32_t close = wf_group_end(eng->tile->kind, lbrace, tw->limit);
    if (BUSTER_UNLIKELY(named.word == BUSTER_WF_TY_VOID || wf_ty_is_fn_type(named.word)) && wf_checks_on(eng))
    {
        wf_fail_cold(eng, named.word == BUSTER_WF_TY_VOID ? "an object of incomplete type" : BUSTER_WF_FN_LITERAL); // C17 6.5.2.5p1
    }
    if (wf_type_is_array(named) && !wf_type_array_is_counted(eng, named))
    {
        const WfType element = wf_type_element(eng, named);
        named = wf_type_array_of(eng, element, wf_count_of_dim(wf_count_unsized_elems_cold(eng, element.word, lbrace, close)));
    }
    wf_type_initializer_cold(eng, named.word, lbrace, close, eng->local_scope_depth == 0u);
    *p_io = close;
    return wf_expr_designated(named);
}

// The `(` at *P_IO in front of a `{` or of what can start a type name. Returns 0 if it only opens a group, 1 for a cast, which waits for its operand,
// and 2 for an operand, *OUT.
BUSTER_WF_COLD
static uint32_t wf_type_lparen_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t* p_io, uint32_t* d_osp_io, uint32_t* otop_io, uint32_t sb, uint32_t cast_base,
                                    WfExprInfo* out)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t result = 0u;
    if (kinds[*p_io + 1u] == WF_TOK_LBRACE)
    {
        *out = wf_type_block_cold(eng, tw, p_io);
        result = 2u;
    }
    else
    {
        WfType named = { 0 };
        uint32_t next = wf_parse_type_name_cold(eng, *p_io + 1u, tw->limit, wf_walk_type(), &named);
        const uint32_t casts = (*d_osp_io >> 20) & 15u;
        if (next != 0u) // `(__extension__ 4)` starts as a type name can
        {
            wf_check_half_float(eng, named.word);
        }
        if (next != 0u && kinds[next] == WF_TOK_LBRACE)
        {
            *out = wf_type_literal_cold(eng, tw, named, &next);
            *p_io = next;
            result = 2u;
        }
        else if (next != 0u && (casts == 15u || cast_base + casts >= BUSTER_WF_TYPE_CASTS || !wf_type_push_room(sb, 0u, *d_osp_io)))
        {
            wf_fail_untyped_cold(eng, "expression stack capacity exceeded");
            *p_io = next;
            result = 1u;
        }
        else if (next != 0u)
        {
            uint32_t d_osp = *d_osp_io;
            tw->casts[cast_base + casts] = (WfTypeCast){
                .to = named,
                .from = next,
            };
            if (*otop_io != 0u)
            {
                tw->ops[sb + (d_osp & 0x3fu)] = *otop_io;
                d_osp += 1u;
            }
            *d_osp_io = d_osp + 0x100000u;
            *otop_io = (d_osp & 0xff000000u) | 0xe01feu;
            *p_io = next;
            result = 1u;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Operators
// ---------------------------------------------------------------------------

// The postfix operator at *P_IO behind X.
BUSTER_WF_COLD
static WfExprInfo wf_type_postfix_cold(WfEngine* eng, WfTypeWalk* tw, WfExprInfo x, uint32_t* p_io)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t p = *p_io;
    const uint8_t k = kinds[p];
    const bool calls = k == WF_TOK_LPAREN && x.type.word == BUSTER_WF_TY_OV_SENTINEL;
    x = calls ? x : wf_type_settled(eng, x);
    if (BUSTER_UNLIKELY(calls))
    {
        x = wf_type_call_of_cold(eng, tw, x.type.code, p_io);
    }
    else if (k == WF_TOK_DOT || k == WF_TOK_ARROW)
    {
        if (BUSTER_UNLIKELY(p + 1u >= tw->limit || kinds[p + 1u] != WF_TOK_IDENT))
        {
            wf_fail_unexpected_cold(eng, p + 1u < tw->limit ? p + 1u : tw->limit);
            x = wf_type_int_value();
            *p_io = p + 1u;
        }
        else
        {
            const bool arrow = k == WF_TOK_ARROW;
            const bool points = (x.type.word & BUSTER_WF_TY_PTR_MASK) != 0u && !wf_ty_is_fnptr(x.type.word);
            const WfExprInfo object = arrow && points ? wf_expr_deref(eng, x) : x;
            const bool record = arrow == points && wf_expr_is_record(object.type);
            if (BUSTER_LIKELY(record) || !wf_member_base_invalid_cold(eng, wf_expr_convert(eng, x).type.word, arrow))
            {
                x = wf_expr_member_cold(eng, object, eng->tile->data[p + 1u], tw->aligned);
            }
            else
            {
                x = wf_type_int_value();
            }
            *p_io = p + 2u;
        }
    }
    else if (k == WF_TOK_LBRACKET)
    {
        const bool number = kinds[p + 1u] == WF_TOK_INT && kinds[p + 2u] == WF_TOK_RBRACKET;
        const WfExprInfo index = number ? wf_type_int_value() : wf_type_walk_value(eng, tw, p + 1u, BUSTER_WF_EXPR_UNUSED);
        const uint32_t end = number ? p + 2u : tw->next;
        const bool closed = kinds[end] == WF_TOK_RBRACKET;
        wf_expect(eng, closed, end);
        x = wf_expr_subscript_cold(eng, x, index);
        *p_io = closed ? end + 1u : wf_group_end(kinds, p, tw->limit);
    }
    else if (k == WF_TOK_LPAREN)
    {
        x = wf_type_arguments_cold(eng, tw, 0u, x, p_io);
    }
    else
    {
        wf_check_modifiable_cold(eng, x, true);
        x = wf_expr_value(wf_type_value(eng, x.type));
        wf_expr_steps_cold(eng, x.type);
        *p_io = p + 1u;
    }
    return x;
}

// `a TOK b`, an assignment too, whose left operand is the value AT that waits.
BUSTER_WF_COLD
static WfExprInfo wf_type_binary_cold(WfEngine* eng, const WfTypeWalk* tw, uint8_t tok, uint32_t at, WfExprInfo b)
{
    const WfExprInfo object = wf_type_settled(eng, tw->vals[at]);
    if (tok >= WF_TOK_ASSIGN && tok <= WF_TOK_SHR_ASSIGN)
    {
        wf_check_modifiable_cold(eng, object, false);
    }
    const WfExprInfo a = wf_expr_convert(eng, object);
    const bool chooses = tok == WF_TOK_ASSIGN && b.type.word == BUSTER_WF_TY_OV_SENTINEL;
    b = wf_expr_convert(eng, BUSTER_UNLIKELY(chooses) ? wf_type_settled_cold(eng, b, a.type) : wf_type_settled(eng, b));
    if (tok == WF_TOK_ASSIGN && (a.type.word & BUSTER_WF_TY_PTR_MASK) != 0u && wf_type_is_int(b.type))
    {
        const uint32_t s = tw->behind[at];
        b = wf_expr_null_constant_cold(eng, a.type.word, b, s, wf_const_end_cold(eng->tile->kind, s, tw->limit));
    }
    return wf_expr_binary_cold(eng, tok, a, b);
}

// The prefix operator UOP, or a cast if CAST is not NULL, of X.
BUSTER_WF_COLD
static WfExprInfo wf_type_unary_cold(WfEngine* eng, const WfTypeWalk* tw, uint8_t uop, WfExprInfo x, const WfTypeCast* cast)
{
    static const uint8_t ops[256] = {
        [WF_TOK_STAR] = BUSTER_WF_TYPE_DEREF,
        [WF_TOK_AMP] = BUSTER_WF_TYPE_ADDR,
        [WF_TOK_PLUS] = BUSTER_WF_TYPE_PROMOTE,
        [WF_TOK_MINUS] = BUSTER_WF_TYPE_PROMOTE,
        [WF_TOK_BITNOT] = BUSTER_WF_TYPE_INVERT,
        [WF_TOK_LNOT] = BUSTER_WF_TYPE_NOT,
        [WF_TOK_KW_REAL] = BUSTER_WF_TYPE_REAL,
        [WF_TOK_KW_IMAG] = BUSTER_WF_TYPE_IMAG,
        [WF_TOK_INC] = BUSTER_WF_TYPE_STEP,
        [WF_TOK_DEC] = BUSTER_WF_TYPE_STEP,
        [0xfeu] = BUSTER_WF_TYPE_CAST,
    };
    uint8_t op = ops[uop];
    // An integer constant expression 0 that is cast to `void *` is a null pointer constant (C17 6.3.2.3p3). A literal has said so already.
    if (cast != NULL && BUSTER_UNLIKELY(wf_ty_is_void_pointer(cast->to.word)) && cast->to.code == 0u && wf_type_is_int(x.type) &&
        (x.flags & BUSTER_WF_EXPR_NULL_POINTER) == 0u && !eng->failed &&
        wf_const_is_null_cold(eng, cast->from, wf_cast_operand_end_cold(eng, cast->from, tw->limit)))
    {
        op = BUSTER_WF_TYPE_NULL;
    }
    return wf_expr_prefix_cold(eng, op, x, cast != NULL ? cast->to : x.type);
}

// The operators whose right operand can be left out: 1 for `&&`, 2 for `||`, 3 for `?`, 4 for `:`, and 5 for `,`, as in wf_op_lut32. The one at
// *P_IO - 1 stands behind X. Whether it can wait; *P_IO goes on behind the `:` of GNU C's `a ?: b`.
BUSTER_WF_COLD
static bool wf_type_sc_push_cold(WfEngine* eng, WfTypeWalk* tw, uint32_t* p_io, uint32_t* vsp_io, uint32_t* d_osp_io, uint32_t* otop_io, uint32_t sb,
                                 WfExprInfo x, uint32_t push_op)
{
    const uint32_t kind = push_op & 7u;
    const uint32_t otop = *otop_io;
    x = wf_type_settled(eng, x);
    uint32_t d_osp = *d_osp_io;
    uint32_t vsp = *vsp_io;
    bool pushed = true;
    if (kind == 4u)
    {
        // What stands between the `?` and the `:` was one level deeper.
        d_osp -= d_osp >= 0x01000000u ? 0x01000000u : 0u;
        pushed = (otop & 0x87u) == 0x83u && vsp > 0u;
        wf_expect(eng, pushed, *p_io - 1u);
        if (pushed)
        {
            tw->vals[sb + vsp - 1u] = x;
            *otop_io = (d_osp & 0xff000000u) | (3u << 16) | 0x84u;
        }
    }
    else if (kind <= 2u && vsp > 0u && otop == (push_op & ~UINT32_C(0x8000)))
    {
        // `a && b && c` needs no more room for each.
        tw->vals[sb + vsp - 1u] = wf_type_binary_cold(eng, tw, kind == 2u ? WF_TOK_LOR : WF_TOK_LAND, sb + vsp - 1u, x);
    }
    else if (!wf_type_push_room(sb, vsp, d_osp))
    {
        wf_fail_untyped_cold(eng, "expression stack capacity exceeded");
        pushed = false;
    }
    else
    {
        const bool elvis = kind == 3u && eng->tile->kind[*p_io] == WF_TOK_COLON;
        if (kind == 3u)
        {
            const uint32_t condition = wf_expr_convert(eng, x).type.word;
            (void)(!wf_operands_are_plain(condition) && wf_operand_invalid_cold(eng, condition, WF_OPERAND_SCALAR, BUSTER_WF_VEC_CAST_ERROR));
        }
        tw->vals[sb + vsp] = x;
        vsp += 1u;
        if (otop != 0u)
        {
            tw->ops[sb + (d_osp & 0x3fu)] = otop;
            d_osp += 1u;
        }
        *otop_io = elvis ? (d_osp & 0xff000000u) | (3u << 16) | 0x84u : push_op & ~UINT32_C(0x8000);
        *p_io += elvis ? 1u : 0u;
        d_osp += kind == 3u && !elvis ? 0x01000000u : 0u;
    }
    *d_osp_io = d_osp;
    *vsp_io = vsp;
    return pushed;
}

// The operator OP, one of those, with its last operand X. The first waits on top of the values from SB on.
BUSTER_WF_COLD
static WfExprInfo wf_type_sc_reduce_cold(WfEngine* eng, const WfTypeWalk* tw, uint32_t op, uint32_t sb, WfExprInfo x, uint32_t* vsp_io)
{
    const uint32_t kind = op & 7u;
    *vsp_io -= *vsp_io != 0u ? 1u : 0u;
    x = wf_type_settled(eng, x);
    if (kind == 5u)
    {
        x = wf_expr_convert(eng, x);
        x.flags = 0u; // no constant expression has a `,`
    }
    else if (kind != 3u)
    {
        x = wf_type_binary_cold(eng, tw, kind == 1u ? WF_TOK_LAND : kind == 2u ? WF_TOK_LOR : WF_TOK_QUESTION, sb + *vsp_io, x);
    }
    else if (wf_checks_on(eng))
    {
        wf_fail_cold(eng, "expected ':' after the second operand of '?'");
    }
    return x;
}

#define BUSTER_WF_WALK_IR 0
#define BUSTER_WF_WALK_REST 0
#define BUSTER_WF_WALK_TYPES 1
#include <buster/compiler/lower_walk_expr.c>
#undef BUSTER_WF_WALK_TYPES
#undef BUSTER_WF_WALK_REST
#undef BUSTER_WF_WALK_IR

// ---------------------------------------------------------------------------
// Questions
// ---------------------------------------------------------------------------

// Answers the question HOW about the expression at P (compiler/lower_type_answers.c): a unary expression, or all the tokens up to LIMIT. *NEXT gets the token behind
// what was read.
BUSTER_WF_COLD
static WfExprInfo wf_type_ask_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t how, bool aligned, uint32_t* next)
{
    WfExprInfo x;
    const WfTypeAnswer* const known = wf_type_asked(eng, p, how, limit);
    if (known != NULL)
    {
        memcpy(&x, known->record, sizeof(x));
        *next = known->next;
    }
    else
    {
        const WfHiddenRows hidden = wf_hide_names(eng, p);
        const WfTypeQuestion question = wf_type_question_begin(eng, p, how, limit);
        WfTypeWalk own;
        WfTypeWalk* const outer = eng->type_walk;
        WfTypeWalk* const tw = outer != NULL ? outer : &own;
        if (outer == NULL)
        {
            own.top = 0u;
            own.cast_top = 0u;
            own.limit = limit;
            own.aligned = aligned;
            eng->type_walk = &own;
        }
        const uint32_t was_limit = tw->limit;
        const bool was_aligned = tw->aligned;
        tw->limit = limit;
        tw->aligned = aligned;
        x = wf_type_walk_value(eng, tw, p, how >= BUSTER_WF_ASKS_RANGE ? BUSTER_WF_EXPR_UNUSED : BUSTER_WF_TYPE_UNARY);
        *next = tw->next;
        tw->limit = was_limit;
        tw->aligned = was_aligned;
        eng->type_walk = outer;
        wf_type_question_end(eng, &question, true, *next, &x, sizeof(x));
        wf_show_names(eng, hidden);
    }
    return x;
}

// The unary expression at P, the operand of `sizeof` or, if ALIGNED, of `_Alignof`. It ends in front of LIMIT, and *NEXT gets the token behind it.
BUSTER_WF_COLD
static WfExprInfo wf_unary_expr_type_cold(WfEngine* eng, uint32_t p, uint32_t limit, bool aligned, uint32_t* next)
{
    return wf_type_ask_cold(eng, p, limit, aligned ? BUSTER_WF_ASKS_UNARY_ALIGNED : BUSTER_WF_ASKS_UNARY, aligned, next);
}

// What the expression [s, e) is, which no code is made for. A string literal is a pointer here, with its size in *out_str_bytes.
BUSTER_WF_PRESERVE_COLD
static WfExprInfo wf_infer_expr_type_cold(WfEngine* eng, uint32_t s, uint32_t e, uint32_t* out_str_bytes)
{
    WfExprInfo x = wf_type_int_value();
    uint32_t bytes = 0u;
    if (BUSTER_UNLIKELY(s >= e))
    {
        wf_fail_no_operand_cold(eng, s);
    }
    else
    {
        uint32_t next = s;
        x = wf_type_ask_cold(eng, s, e, e + BUSTER_WF_ASKS_RANGE, true, &next);
        wf_expect(eng, next == e, next);
        if ((x.flags & BUSTER_WF_EXPR_STRING) != 0u)
        {
            bytes = wf_type_byte_size(eng, x.type.word);
            x = wf_expr_value(wf_type_value(eng, x.type));
        }
    }
    if (out_str_bytes != NULL)
    {
        *out_str_bytes = bytes;
    }
    return x;
}
