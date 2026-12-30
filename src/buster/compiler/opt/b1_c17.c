// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B1 shared C17 token-level declaration, type, sizeof/offsetof,
// static-local global, and fast identifier resolution helpers (#5520, #5523 Opt-2.2).
// Shared verbatim by both B1 bake-off arms so both arms enforce identical C17 semantics.
#pragma once

// ---------------------------------------------------------------------------
// 2. Non-Emitting Balanced Token Skippers & C17 Type / Declarator Parsers
// ---------------------------------------------------------------------------

static uint32_t wf_b1d_skip_balanced(const uint8_t* kinds, uint32_t p, uint32_t limit, uint8_t open_k, uint8_t close_k)
{
    uint32_t d = 0u;
    while (p < limit)
    {
        const uint8_t k = kinds[p++];
        if (k == open_k)
        {
            d += 1u;
        }
        else if (k == close_k)
        {
            if (d <= 1u)
            {
                break;
            }
            d -= 1u;
        }
    }
    return p;
}

static uint32_t wf_b1d_skip_attrs(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    while (p < limit)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS)
        {
            p += 1u;
            if (p < limit && kinds[p] == WF_TOK_LPAREN)
            {
                p = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
            }
        }
        else if (k == WF_TOK_KW_EXTENSION)
        {
            p += 1u;
        }
        else
        {
            break;
        }
    }
    return p;
}

// What the attributes of the declaration that was read ask for, which the engine's readers leave in its fields. B1 makes the code for
// an alignment alone: -O0's is taken for what gives the object another type, name or section, or a function to run at its end, and for
// a function whose calls return twice, which its symbol may be too old to say.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1d_take_attributes(WfB1FnCtx* fc)
{
    WfEngine* const eng = fc->eng;
    const uint32_t calls = BUSTER_WF_LINK_NORETURN | BUSTER_WF_LINK_NOINLINE | BUSTER_WF_LINK_COLD;
    if (BUSTER_UNLIKELY((eng->decl_link_attrs & ~calls) != 0u || eng->decl_attr_mode != 0u || eng->decl_cleanup_fn != 0u))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a local declaration's attribute");
    }
    fc->decl_align = eng->decl_req_align;
    fc->decl_alignas = eng->decl_alignas;
}

static inline bool wf_b1d_is_local_ident(const WfB1ModuleCtx* mc, uint32_t id)
{
    return id != 0u && id < mc->ident_cap && (mc->loc_fast[id].aux & BUSTER_WF_B1_LOC_BIND_MASK) != 0u;
}

static inline bool wf_b1d_is_typedef_name(const WfB1FnCtx* fc, uint32_t id)
{
    return id != 0u && id <= fc->eng->ident_count && !wf_b1d_is_local_ident(fc->mc, id) &&
           wf_bind_sym_kind(fc->eng->binds[id]) == WF_SYM_TYPEDEF;
}

static inline bool wf_b1d_is_type_kw(uint8_t k)
{
    return (k >= WF_TOK_KW_VOID && k <= WF_TOK_KW_ENUM) ||
           k == WF_TOK_KW_CONST || k == WF_TOK_KW_VOLATILE || k == WF_TOK_KW_RESTRICT ||
           (k >= WF_TOK_KW_BOOL && k <= WF_TOK_KW_DOUBLE) ||
           k == WF_TOK_KW_INT128 || k == WF_TOK_KW_COMPLEX || k == WF_TOK_KW_TYPEOF || k == WF_TOK_KW_FLOAT128;
}

static inline bool wf_b1d_is_decl_spec_kw(uint8_t k)
{
    return (k >= WF_TOK_KW_VOID && k <= WF_TOK_KW_RESTRICT) ||
           (k >= WF_TOK_KW_BOOL && k <= WF_TOK_KW_REGISTER) ||
           (k >= WF_TOK_KW_INT128 && k <= WF_TOK_KW_TYPEOF) ||
           k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_FLOAT128;
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1d_is_type_start_tok(const WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit)
{
    bool yes = false;
    p = wf_b1d_skip_attrs(kinds, p, limit);
    if (p < limit)
    {
        const uint8_t k = kinds[p];
        if (wf_b1d_is_type_kw(k) || wf_tok_is_atomic_kw(k, datas[p]))
        {
            yes = true;
        }
        else if (k == WF_TOK_IDENT)
        {
            yes = wf_b1d_is_typedef_name(fc, datas[p]);
        }
    }
    return yes;
}

static inline bool wf_b1d_is_decl_stmt_start(const WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit)
{
    bool yes = false;
    if (p < limit && kinds[p] == WF_TOK_KW_EXTENSION)
    {
        p += 1u;
    }
    if (p < limit)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_IDENT && p + 1u < limit && kinds[p + 1u] == WF_TOK_COLON)
        {
            yes = false; // Label statement `T: ...`, even if T is a typedef!
        }
        else if (wf_b1d_is_decl_spec_kw(k))
        {
            yes = true;
        }
        else if (k == WF_TOK_IDENT)
        {
            yes = wf_b1d_is_typedef_name(fc, datas[p]);
        }
    }
    return yes;
}

typedef struct WfB1dDeclSpec WfB1dDeclSpec;
struct WfB1dDeclSpec
{
    WfType type;
    uint32_t words; // WfSpecWord's
    uint32_t alignas_val;
    bool is_static;
    bool is_extern;
    bool is_typedef;
    bool is_thread_local;
};

// Refuses the type WTY, which the engine's readers found, if it has a variable size: only -O0 makes the code for one (#5560).
BUSTER_WF_COLD
static void wf_b1_refuse_varying(WfB1FnCtx* fc, uint32_t wty)
{
    if (wf_ty_varies_cold(fc->eng, wty, false) && wf_b1_ok(fc))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a variably modified type");
    }
}

// The specifiers of the declaration at *POS_IO.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1dDeclSpec wf_b1d_parse_decl_spec(WfB1FnCtx* fc, uint32_t* pos_io, uint32_t limit)
{
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    uint32_t p = *pos_io;
    WfType type = { 0 };
    const uint32_t words = wf_read_local_specs(eng, &p, limit, wf_walk_type(), &type);
    for (uint32_t i = *pos_io; i < p; i = kinds[i] == WF_TOK_LPAREN || kinds[i] == WF_TOK_LBRACE ? wf_group_end(kinds, i, p) : i + 1u)
    {
        if (BUSTER_UNLIKELY(kinds[i] == WF_TOK_IDENT && datas[i] == BUSTER_WF_AUTO_TYPE_KW_ID))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "__auto_type");
        }
        if (BUSTER_UNLIKELY(kinds[i] == WF_TOK_KW_ATTRIBUTE && kinds[i + 1u] != WF_TOK_LPAREN))
        {
            wf_b1_invalid(eng, "__attribute__ without parentheses");
        }
    }
    if (BUSTER_UNLIKELY((words & WF_SPEC_COMPLEX) != 0u))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a _Complex type");
    }
    wf_b1_refuse_varying(fc, type.word);
    wf_b1d_take_attributes(fc);
    *pos_io = p;
    return (WfB1dDeclSpec){
        .type = type,
        .words = words,
        .alignas_val = fc->decl_alignas,
        .is_static = (words & WF_SPEC_STATIC) != 0u,
        .is_extern = (words & WF_SPEC_EXTERN) != 0u,
        .is_typedef = (words & WF_SPEC_TYPEDEF) != 0u,
        .is_thread_local = (words & WF_SPEC_THREAD_LOCAL) != 0u,
    };
}

// Whether the array extent in [S, E) names an object, so that it may not be constant (C17 6.7.6.2p4). What sizeof and the
// like hold counts only when it names an array of variable length.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1d_extent_is_runtime(const WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t s, uint32_t e)
{
    bool runtime = false;
    // The declarator is read for its types elsewhere, so what the extent defines is in no scope here. A parameter's is its list's.
    const WfHiddenRows hidden = wf_hide_names(fc->eng, s);
    const WfNames names = wf_names_now(fc->eng);
    const uint16_t outer = wf_enter_list_scope(fc->eng, s);
    for (uint32_t t = s; t < e && !runtime; t += 1u)
    {
        const uint8_t k = kinds[t];
        if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF || k == WF_TOK_KW_BUILTIN_OFFSETOF)
        {
            const uint32_t after = wf_unary_expr_end_cold(fc->eng, t + 1u, e);
            wf_declare_unread_cold(fc->eng, t + 1u, after, wf_walk_type()); // for the operands behind it
            for (uint32_t u = t + 1u; u < after && !runtime; u += 1u)
            {
                const bool member = kinds[u - 1u] == WF_TOK_DOT || kinds[u - 1u] == WF_TOK_ARROW;
                runtime = kinds[u] == WF_TOK_IDENT && !member && wf_b1d_is_local_ident(fc->mc, datas[u]) &&
                          (fc->mc->loc_fast[datas[u]].aux & BUSTER_WF_B1_LOC_VLA) != 0u;
            }
            t = after - 1u;
        }
        else if (k == WF_TOK_KW_GENERIC && t + 1u < e && kinds[t + 1u] == WF_TOK_LPAREN)
        {
            // Only the association that the type picks counts (C17 6.5.1.1p3), and the evaluator reads the whole
            // selection when that one is constant.
            const uint32_t after = wf_group_end(kinds, t + 1u, e);
            uint32_t next = t;
            const WfConst picked = wf_eval_const_expr_typed_cold(fc->eng, t, after, &next);
            runtime = next != after || wf_const_is_missing(&picked);
            t = after - 1u;
        }
        else if (k == WF_TOK_IDENT)
        {
            const uint32_t id = datas[t];
            runtime = wf_b1d_is_local_ident(fc->mc, id) ||
                      (id <= fc->eng->ident_count && !wf_val_is_imm(fc->eng->binds[id]) && !wf_bind_is_enum_const(fc->eng->binds[id]) &&
                       wf_bind_sym_kind(fc->eng->binds[id]) != WF_SYM_TYPEDEF);
        }
    }
    fc->eng->list_scope = outer;
    wf_names_take_back(fc->eng, names);
    wf_show_names(fc->eng, hidden);
    return runtime;
}

// The type name at *POS_IO: what stands in the parentheses of a cast, sizeof and the like. False if there is none.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1d_parse_type_name(WfB1FnCtx* fc, uint32_t* pos_io, uint32_t limit, WfType* out)
{
    WfType type = { 0 };
    const bool ok = wf_read_type_name_cold(fc->eng, pos_io, limit, wf_walk_type(), &type);
    if (ok)
    {
        wf_b1_refuse_varying(fc, type.word);
        wf_check_half_float(fc->eng, type.word);
        *out = type;
    }
    return ok;
}

typedef struct WfB1dDeclarator WfB1dDeclarator;
struct WfB1dDeclarator
{
    uint32_t name_id;
    uint32_t wf_ty;
    WfTypeCode code; // the type's, or for a function its return type's
    uint32_t fnptr_ty; // of a function: the type of a pointer to it
    uint32_t params;   // and the `(` of its parameters
    uint32_t vla_expr_s;
    uint32_t vla_expr_e;
    uint32_t vla_elem_sz;
    bool is_vla;
    bool is_unsized_arr; // its first `[]` is empty, not a `[0]`
    bool is_fn_proto;
};

// The declarator at *POS_IO behind specifiers of type BASE that asked for ALIGN, and with `_Alignas` for ALIGNAS_VAL.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1dDeclarator wf_b1d_parse_declarator(WfB1FnCtx* fc, WfType base, uint32_t align, uint32_t alignas_val, uint32_t* pos_io, uint32_t limit)
{
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    WfB1dDeclarator d = { 0 };
    WfDeclItem item;
    memset(&item, 0, sizeof(item));
    eng->decl_req_align = align;
    eng->decl_alignas = alignas_val;
    uint32_t p = wf_parse_decl_item_cold(eng, *pos_io, limit, base, WF_DECL_MODE_BLOCK, wf_walk_type(), &item);
    if (item.ok)
    {
        WfType type = item.type;
        d.name_id = item.name_id;
        d.is_fn_proto = item.is_function;
        if (item.is_function)
        {
            uint32_t next = item.fn_lparen;
            const bool before = eng->failed;
            wf_b1_refuse_varying(fc, type.word); // of its result
            d.params = item.fn_lparen;
            d.fnptr_ty = wf_parse_fnptr_type_cold(eng, type.word, item.fn_lparen, limit, &next);
            wf_b1_error_holds(eng, before); // that copy doesn't look at the parameters of a function that is known
        }
        else if (BUSTER_UNLIKELY(wf_ty_varies_cold(eng, type.word, false)))
        {
            // An array whose own extent alone isn't constant is a pointer to its first element here.
            d.is_vla = item.extent_at != 0u && wf_type_is_array(type);
            const WfType element = d.is_vla ? wf_type_element(eng, type) : type;
            wf_b1_refuse_varying(fc, element.word);
            if (d.is_vla)
            {
                d.vla_expr_s = item.extent_at;
                d.vla_expr_e = wf_b1d_skip_balanced(kinds, item.extent_at - 1u, limit, WF_TOK_LBRACKET, WF_TOK_RBRACKET) - 1u;
                d.vla_elem_sz = wf_type_byte_size(eng, element.word);
                type = wf_type_pointer_to(eng, element);
            }
        }
        d.is_unsized_arr = wf_type_is_array(type) && !wf_type_array_is_counted(eng, type);
        if (p < limit && kinds[p] == WF_TOK_KW_ATTRIBUTE)
        {
            // Neither a function nor its result can be a vector.
            const WfType read = wf_read_type_attr_cold(eng, &p, limit, item.is_function ? wf_type_make(wf_ty_void(), 0u) : type);
            type = item.is_function ? type : read;
        }
        d.wf_ty = type.word;
        d.code = type.code;
        wf_b1d_take_attributes(fc);
    }
    else
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a declarator B1 can't read");
    }
    *pos_io = p;
    return d;
}

// ---------------------------------------------------------------------------
// 3. Static Local Constant Initializer Helper (Handles `luaV_execute` disptab[] Too!)
// ---------------------------------------------------------------------------

// A thread-local initializer may name a label. A logical AND after a
// parenthesis could also be the address of a label under a cast.
static bool wf_b1d_init_has_blockaddr(const uint8_t* kinds, uint32_t s, uint32_t e)
{
    bool found = false;
    for (uint32_t q = s; q + 1u < e; q += 1u)
    {
        const uint8_t pk = q > 0u ? kinds[q - 1u] : WF_TOK_EOF;
        const bool after_value = pk == WF_TOK_INT || pk == WF_TOK_CHAR || pk == WF_TOK_INT64 || pk == WF_TOK_FLOAT ||
                                 pk == WF_TOK_STR || pk == WF_TOK_IDENT || pk == WF_TOK_RBRACKET;
        if (!after_value && kinds[q] == WF_TOK_LAND && kinds[q + 1u] == WF_TOK_IDENT)
        {
            found = true;
            break;
        }
    }
    return found;
}

BUSTER_WF_COLD
static void wf_b1d_mark_statics(WfB1FnCtx* fc)
{
    WfB1ModuleCtx* const mc = fc->mc;
    const WfOptModule* const mod = mc->mod;
    const uint32_t owner = mc->fn_desc_to_sym[fc->fn_desc->fn_index];
    mc->statics = (WfB1StaticMark){
        .owner = owner,
        .params = mod->param_used,
        .funcs = mod->func_count,
        .function = mod->syms[owner - 1u],
        .calls = mc->fn_cache_count,
        .syms = mod->sym_count,
        .strings = mod->str_used,
        .bytes = mod->data_used,
        .relocs = mod->reloc_count,
        .libraries = mc->library_count,
        .static_loc_seq = mc->static_loc_seq,
        .anon_str_seq = mc->anon_str_seq,
    };
}

// The ordinary initializer reader has already decided which elements and
// relocations survive, including a designator that replaces a label. Translate
// only its surviving addresses. A difference or an offset still takes -O0.
BUSTER_WF_COLD
static void wf_b1d_label_relocs(WfB1FnCtx* fc, uint32_t first, uint32_t first_reloc, uint32_t names, uint32_t labels)
{
    WfEngine* const eng = fc->eng;
    if (fc->ssa->first_label_reloc == UINT32_MAX)
    {
        fc->ssa->first_label_reloc = fc->mc->mod->reloc_count;
    }
    // The initializer reader numbers new names consecutively. Also handle
    // names it already knew and labels allocated between two of its names.
    uint32_t blocks[BUSTER_WF_MAX_GOTO_LABELS];
    memset(blocks, 0xff, (size_t)eng->goto_label_count * sizeof(uint32_t));
    for (uint32_t i = first; i < eng->label_data_fixup_count && wf_b1_ok(fc); i += 1u)
    {
        const WfLabelDataFixup f = eng->label_data_fixups[i];
        uint32_t j = names + (uint32_t)f.label_a - labels;
        if (j >= eng->goto_label_count || eng->goto_labels[j].label_id != f.label_a)
        {
            j = 0u;
            while (j < eng->goto_label_count && (eng->goto_labels[j].label_id & ~BUSTER_WF_GOTO_LABEL_PLACED) != f.label_a)
            {
                j += 1u;
            }
        }
        if (j >= eng->goto_label_count || f.data_reloc_idx < first_reloc || f.data_reloc_idx >= eng->data_reloc_count ||
            f.add != 0 || f.is_tls || f.width != 8u || eng->data_relocs[f.data_reloc_idx].offset != f.data_off)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a static initializer with a difference or an offset of labels");
        }
        else
        {
            WfObjReloc* const r = &eng->data_relocs[f.data_reloc_idx];
            if (blocks[j] == UINT32_MAX)
            {
                blocks[j] = wf_b1_get_label_bb(fc, eng->goto_labels[j].ident_id, true);
            }
            r->sym_idx = BUSTER_WF_IR_SYM_NONE;
            r->addend = (int32_t)blocks[j];
        }
    }
    // A later designator can remove a relocation. Its earlier label still
    // has to exist, even if the initializer has no addresses left.
    for (uint32_t j = names; j < eng->goto_label_count && wf_b1_ok(fc); j += 1u)
    {
        if (blocks[j] == UINT32_MAX)
        {
            (void)wf_b1_get_label_bb(fc, eng->goto_labels[j].ident_id, false);
        }
    }
}

BUSTER_WF_COLD
static uint32_t wf_b1d_func_name_mod_sym(WfB1FnCtx* fc)
{
    uint32_t result = fc->func_name_mod_sym;
    if (result == BUSTER_WF_IR_SYM_NONE)
    {
        WfEngine* const eng = fc->eng;
        const uint32_t low = eng->cur_fn_name_sym;
        if (low != 0u && low < eng->sym_count)
        {
            const WfObjSym* const s = &eng->syms[low];
            if (s->shndx == BUSTER_WF_SH_RODATA && (uint64_t)s->value + (uint64_t)s->size <= (uint64_t)eng->rodata_used)
            {
                char sname[48];
                const int sn = snprintf(sname, sizeof(sname), "__wf_fn_%u", fc->mc->anon_str_seq++);
                result = wf_opt_mod_add_global_unique(fc->mc->mod, sname, (uint32_t)(sn > 0 ? sn : 0),
                                                      WF_IR_SYM_GLOBAL_RODATA, 1u, eng->rodata + s->value, s->size);
                if (result != BUSTER_WF_IR_SYM_NONE)
                {
                    fc->mc->mod->syms[result].flags |= BUSTER_WF_IR_SYM_STATIC;
                    fc->func_name_mod_sym = result;
                    fc->mc->inl.fn_flags |= WF_INL_OWN_DATA;
                }
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static uint32_t wf_b1d_lower_sym_to_mod(WfB1FnCtx* fc, uint32_t low)
{
    uint32_t result = BUSTER_WF_IR_SYM_NONE;
    if (low != 0u && low == fc->eng->cur_fn_name_sym)
    {
        result = wf_b1d_func_name_mod_sym(fc);
    }
    else if (low != 0u && low < fc->mc->objsym_cap && low < fc->eng->sym_count)
    {
        const uint32_t mapped_raw = fc->mc->objsym_to_sym[low];
        if (mapped_raw != 0u && mapped_raw - 1u < fc->mc->mod->sym_count)
        {
            result = mapped_raw - 1u;
        }
    }
    if (result == BUSTER_WF_IR_SYM_NONE && low != 0u && low < fc->eng->sym_count &&
        (fc->eng->syms[low].name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u)
    {
        // One that the engine added since B1 imported the unit's.
        const uint32_t id = fc->eng->syms[low].name_off & ~BUSTER_WF_IDENT_SRC_BIT;
        const bool is_fn = id <= fc->eng->ident_count && wf_bind_sym_kind(fc->eng->binds[id]) == WF_SYM_FUNC;
        const uint8_t ret_ty = is_fn ? wf_b1_ir_ty_from_wfty(fc->eng, wf_val_type(fc->eng->binds[id])) : (uint8_t)WF_IR_TY_I32;
        result = wf_b1_get_or_add_ident_sym(fc->mc, id, is_fn, ret_ty);
    }
    return result;
}

// A static initializer's address in the engine's terms as a module symbol and an addend; false when it has none. FIRST_RO
// on, .rodata is the initializer's own, whose module copy *OWN_RO is made on first use; SELF is the object itself.
#define BUSTER_WF_B1D_LOCAL_SYM UINT32_C(0x20000000) // above every symbol, below a label's tag (#5857) and a section's

typedef struct WfB1dStaticInit WfB1dStaticInit;
struct WfB1dStaticInit
{
    uint32_t first_ro;
    uint32_t ro_align;
    uint32_t own_ro;
    uint32_t self;
    uint32_t off; // the object in .data, while it is evaluated
    uint32_t size;
};

BUSTER_WF_COLD
static bool wf_b1d_static_target(WfB1FnCtx* fc, WfB1dStaticInit* st, WfObjReloc r, uint32_t* out_sym, int64_t* out_add)
{
    WfEngine* const eng = fc->eng;
    WfB1ModuleCtx* const mc = fc->mc;
    uint32_t sym = BUSTER_WF_IR_SYM_NONE;
    int64_t add = (int64_t)r.addend;
    if ((r.sym_idx & UINT32_C(0x80000000)) != 0u)
    {
        const uint32_t sec = r.sym_idx & UINT32_C(0x7fffffff);
        const uint32_t off = (uint32_t)r.addend;
        uint32_t base = 0u;
        if (sec == BUSTER_WF_SH_RODATA && off < st->first_ro)
        {
            sym = mc->sym_rodata;
        }
        else if (sec == BUSTER_WF_SH_RODATA)
        {
            if (st->own_ro == BUSTER_WF_IR_SYM_NONE && eng->rodata_used > st->first_ro)
            {
                char name[48];
                const int n = snprintf(name, sizeof(name), "__wf_init_ro_%u", mc->anon_str_seq++);
                st->own_ro = wf_opt_mod_add_global_unique(mc->mod, name, (uint32_t)(n > 0 ? n : 0), WF_IR_SYM_GLOBAL_RODATA,
                                                          st->ro_align, eng->rodata + st->first_ro, eng->rodata_used - st->first_ro);
                if (st->own_ro != BUSTER_WF_IR_SYM_NONE)
                {
                    mc->mod->syms[st->own_ro].flags |= BUSTER_WF_IR_SYM_STATIC;
                }
                else
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for the module's static objects");
                }
            }
            sym = st->own_ro;
            add -= (int64_t)st->first_ro;
        }
        else if (sec == BUSTER_WF_SH_DATA && off > st->off + st->size)
        {
            // A compound literal of the initializer's.
        }
        else if (sec == BUSTER_WF_SH_DATA && off >= st->off)
        {
            sym = st->self;
            add -= (int64_t)st->off;
        }
        else if (sec == BUSTER_WF_SH_DATA)
        {
            sym = wf_b1_find_span(mc, &mc->data_spans, off, &base);
            add -= (int64_t)base;
        }
        else if (sec == BUSTER_WF_SH_BSS)
        {
            sym = wf_b1_find_span(mc, &mc->bss_spans, off, &base);
            add -= (int64_t)base;
        }
    }
    else if ((r.sym_idx & BUSTER_WF_B1D_LOCAL_SYM) != 0u)
    {
        sym = r.sym_idx & ~BUSTER_WF_B1D_LOCAL_SYM;
        sym = sym < mc->mod->sym_count ? sym : BUSTER_WF_IR_SYM_NONE;
    }
    else
    {
        sym = wf_b1d_lower_sym_to_mod(fc, r.sym_idx);
    }
    *out_sym = sym;
    *out_add = add;
    return sym != BUSTER_WF_IR_SYM_NONE;
}

// Evaluates the initializer at INIT_S for ST's object of type WTY, with the engine's own evaluator, the one -O0's static
// locals go through, past the end of .data, where -O0 would put it. The function's locals are bound in the sink rather
// than in binds, so the ones the initializer names are bound there meanwhile: a static one to its module symbol, an
// automatic one, which sizeof may name, to none. Leaves the object there, with its relocations after the engine's own.
BUSTER_WF_COLD
static void wf_b1d_eval_static_init(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t name_id,
                                    uint32_t wty, uint32_t self_wty, uint32_t init_s, uint32_t init_e, WfB1dStaticInit* st)
{
    WfEngine* const eng = fc->eng;
    const WfB1ModuleCtx* const mc = fc->mc;
    const WfNames names = wf_names_now(eng);
    for (uint32_t p = init_s; p < init_e; p += 1u)
    {
        const uint32_t id = kinds[p] == WF_TOK_IDENT ? datas[p] : 0u;
        const bool member = p > init_s && (kinds[p - 1u] == WF_TOK_DOT || kinds[p - 1u] == WF_TOK_ARROW);
        if (id != 0u && !member && id <= eng->ident_count && !wf_b1d_is_local_ident(mc, id) && wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC &&
            !(eng->has_overloads && wf_bind_fn_is_overload(eng->binds[id])))
        {
            wf_b1_refer(fc->mc, id);
        }
        if (id != 0u && id < mc->ident_cap && !member && (mc->loc_fast[id].aux & BUSTER_WF_B1_LOC_BIND_MASK) != 0u)
        {
            const WfB1LocFast lf = mc->loc_fast[id];
            const uint32_t sym = (lf.aux & BUSTER_WF_B1_LOC_HAS_SYM) != 0u ? lf.var_id : BUSTER_WF_B1D_LOCAL_SYM - 1u;
            const WfBind bind = wf_bind_sym(WF_SYM_GLOBAL_DATA, lf.wf_ty) | ((uint64_t)(BUSTER_WF_B1D_LOCAL_SYM | sym) << 32);
            const uint32_t align = wf_own_align_code_cold(eng, id);
            wf_bind_push(eng, id, bind, wf_ident_code(eng, id));
            wf_note_own_align(eng, align);
        }
    }
    // The object itself, which sizeof may name (#6205), hides an outer one of its name; an address goes by init_self_id.
    wf_bind_push(eng, name_id, wf_bind_sym(WF_SYM_GLOBAL_DATA, self_wty), wf_ident_code(eng, name_id));
    wf_note_own_align(eng, wf_align_code(fc->decl_align));
    eng->data_used = st->off + st->size + 16u; // so that no compound literal starts right at the object's end
    eng->init_self_id = name_id;
    eng->init_self_ty = wty;
    eng->init_self_off = st->off;
    eng->init_self_local = true;
    const uint32_t own = eng->undo_count;
    const uint32_t reloc_before = eng->data_reloc_count;
    uint32_t p = init_s;
    const uint32_t written = wf_init_global_mem_cold(eng, st->off, wty, &p, init_e);
    wf_expect(eng, p == init_e, p);
    if (BUSTER_UNLIKELY(eng->has_overloads && eng->data_reloc_count > reloc_before))
    {
        for (uint32_t ri = reloc_before; ri < eng->data_reloc_count; ri += 1u)
        {
            const uint32_t sidx = eng->data_relocs[ri].sym_idx;
            if (sidx != 0u && sidx < eng->sym_count)
            {
                if ((eng->syms[sidx].name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u)
                {
                    const uint32_t cid = eng->syms[sidx].name_off & ~BUSTER_WF_IDENT_SRC_BIT;
                    if (cid != 0u && cid < mc->ident_cap && wf_bind_sym_kind(eng->binds[cid]) == WF_SYM_FUNC)
                    {
                        wf_b1_refer(fc->mc, cid);
                    }
                }
                else if (fc->opt != NULL)
                {
                    for (uint32_t fi = 0u; fi < fc->opt->store.fn_count; fi += 1u)
                    {
                        const uint32_t fn_id = fc->opt->store.fns[fi].name_id;
                        if (fn_id != 0u && fn_id < mc->ident_cap && eng->ident_sym_idx[fn_id] == sidx)
                        {
                            wf_b1_refer(fc->mc, fn_id);
                            break;
                        }
                    }
                }
            }
        }
    }
    eng->init_self_id = 0u;
    // A flexible array member's elements lie past the type's size.
    st->size = written > st->size ? written : st->size;
    eng->data_used = eng->data_used > st->off + st->size + 16u ? eng->data_used : st->off + st->size + 16u;
    // What the initializer declares, the block goes on with. The names from here don't.
    const bool declares = eng->undo_count != own || eng->tag_undo_count != names.tags;
    wf_names_take_back(eng, names);
    if (BUSTER_UNLIKELY(declares))
    {
        wf_declare_unread_cold(eng, init_s, init_e, wf_walk_type());
    }
}

// Whether a string literal, all its adjacent pieces, bare or behind parentheses, `__extension__`, `_Generic`, or
// `__builtin_choose_expr` (#5940, #6722), is the whole value at P of a braced list rather than part of an expression.
static bool wf_b1d_str_is_whole(WfEngine* eng, uint32_t p, uint32_t limit)
{
    WfInitStr ws;
    return wf_init_str_may_start(eng, p, limit) && wf_init_str_unwrap_cold(eng, p, limit, &ws);
}

// The elements of type ETY that the initializer at P gives an array without a size.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1d_unsized_count(WfB1FnCtx* fc, const uint8_t* kinds, uint32_t ety, uint32_t p, uint32_t limit)
{
    const bool braced = p < limit && kinds[p] == WF_TOK_LBRACE;
    const uint32_t end = braced ? wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LBRACE, WF_TOK_RBRACE) : limit;
    const WfInitStr ws = !braced ? wf_init_str_pos(fc->eng, p, limit, ety, true) : (WfInitStr){ 0 };
    uint32_t count = 1u;
    if (braced)
    {
        // A value may be a whole element or its first member's, which its type tells.
        count = wf_count_of_dim(wf_count_unsized_elems_cold(fc->eng, ety, p, end));
    }
    else if (ws.ok)
    {
        count = wf_adj_str_len_cold(fc->eng, ws.str_s, ws.str_e) / wf_str_adj_width(fc->eng, ws.str_s, ws.str_e) + 1u;
    }
    return count;
}

BUSTER_WF_COLD
static uint32_t wf_b1d_init_str_align(const WfEngine* eng, const uint8_t* kinds, uint32_t s, uint32_t e)
{
    uint32_t result = 1u;
    for (uint32_t p = s; p < e; p += 1u)
    {
        if (kinds[p] == WF_TOK_STR)
        {
            const uint32_t width = wf_str_adj_width(eng, p, e);
            if (width > result)
            {
                result = width;
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static uint32_t wf_b1d_add_static_local_global(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                               uint32_t name_id, uint32_t* io_wty, WfTypeCode* io_code, bool has_init,
                                               uint32_t init_s, uint32_t init_e, uint32_t req_align)
{
    uint32_t sym_id = BUSTER_WF_IR_SYM_NONE;
    uint32_t wty = *io_wty;
    uint32_t al = wf_b1_pow2_align(wf_obj_align(fc->eng, wty, req_align));
    if (fc->mc->statics.owner == 0u)
    {
        wf_b1d_mark_statics(fc);
    }
    char sname[64];
    const int sn = snprintf(sname, sizeof(sname), "__wf_sloc_%u_%u", fc->fn_desc->fn_index, fc->mc->static_loc_seq++);
    fc->mc->inl.fn_flags |= WF_INL_OWN_DATA;
    const uint32_t slen = sn > 0 ? (uint32_t)sn : 10u;
    (void)name_id;

    if (!has_init)
    {
        const uint32_t sz = wf_type_byte_size(fc->eng, wty);
        sym_id = wf_opt_mod_add_global_unique(fc->mc->mod, sname, slen, WF_IR_SYM_GLOBAL_BSS, al, NULL, sz == 0u ? 1u : sz);
    }
    else if (wf_b1_refuse_type(fc, wty))
    {
        // Its bytes are -O0's to make.
    }
    else
    {
        WfEngine* const eng = fc->eng;
        const uint32_t self_wty = wty;
        uint32_t sz = wf_type_byte_size(eng, wty);
        if ((wty & BUSTER_WF_TY_ARRAY) != 0u && !wf_type_array_is_counted(eng, wf_type_make(wty, 0u)))
        {
            const uint32_t aid = wf_ty_arr_id(wty);
            const uint32_t ety = (aid != 0u && aid <= eng->arr_count) ? eng->arr_info[aid].elem_type : wf_ty_scalar(2u, false);
            const bool listed = kinds[init_s] == WF_TOK_LBRACE || wf_init_str_pos(eng, init_s, init_e, ety, true).ok;
            WfType declared = wf_type_make(wty, *io_code);
            if (listed)
            {
                declared = wf_type_array_of(eng, wf_type_element(eng, declared), wf_b1d_unsized_count(fc, kinds, ety, init_s, init_e));
            }
            else
            {
                (void)wf_array_literal_init_cold(eng, init_s, init_e, &declared); // a compound literal's size (#6664)
            }
            wty = declared.word;
            *io_wty = wty;
            *io_code = declared.code;
            sz = wf_type_byte_size(eng, wty);
            al = wf_b1_pow2_align(wf_obj_align(eng, wty, req_align));
        }
        const uint32_t raw_sz = sz;
        sz = sz == 0u ? 1u : sz;
        uint32_t zp = init_s;
        uint32_t zero_cnt = 0u;
        if (wf_try_zero_static_init_cold(eng, kinds, datas, &zp, init_e, wty, raw_sz, false, 0u, &zero_cnt) && zp == init_e)
        {
            sym_id = wf_opt_mod_add_global_unique(fc->mc->mod, sname, slen, WF_IR_SYM_GLOBAL_BSS, al, NULL, sz);
        }
        else
        {
            WfB1dStaticInit st = {
                .ro_align = wf_b1d_init_str_align(eng, kinds, init_s, init_e),
                .own_ro = BUSTER_WF_IR_SYM_NONE,
                .off = (eng->data_used + 63u) & ~63u,
                .size = sz,
            };
            st.first_ro = (eng->rodata_used + st.ro_align - 1u) & ~(st.ro_align - 1u);
            const uint32_t data_used = eng->data_used;
            const uint32_t rodata_used = eng->rodata_used;
            const uint32_t data_align = eng->data_align;
            const uint32_t rodata_align = eng->rodata_align;
            const uint32_t first_reloc = eng->data_reloc_count;
            const uint32_t reloc_max_off = eng->data_reloc_max_off;
            if ((uint64_t)st.off + sz + 64u > eng->data_cap || st.first_ro > eng->rodata_cap)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "static initializer too large");
            }
            else
            {
                memset(eng->rodata + eng->rodata_used, 0, st.first_ro - eng->rodata_used);
                eng->rodata_used = st.first_ro;
                const uint32_t saved_ro_min = eng->ro_str.min_off;
                eng->ro_str.min_off = st.first_ro;
                const uint32_t fixups = eng->label_data_fixup_count;
                const uint32_t fix_end = eng->label_data_end;
                const uint32_t names = eng->goto_label_count;
                const uint32_t labels = eng->label_count;
                const uint8_t pad = eng->fn_pad0;
                wf_b1d_eval_static_init(fc, kinds, datas, name_id, wty, self_wty, init_s, init_e, &st);
                if (eng->label_data_fixup_count != fixups || eng->goto_label_count != names)
                {
                    wf_b1d_label_relocs(fc, fixups, first_reloc, names, labels);
                    eng->label_data_fixup_count = fixups;
                    eng->label_data_end = fix_end;
                }
                eng->goto_label_count = names;
                eng->label_count = labels;
                eng->fn_pad0 = pad;
                const uint32_t count = eng->data_reloc_count - first_reloc;
                WfObjReloc* const relocs = eng->data_relocs + first_reloc; // it may have grown
                const bool all_zero = wf_b1_ok(fc) && !eng->failed && count == 0u &&
                                      (uint64_t)st.off + st.size <= eng->data_cap &&
                                      wf_bytes_all_zero(eng->data_sec + st.off, st.size);
                sym_id = wf_opt_mod_add_global_unique(fc->mc->mod, sname, slen,
                                                      all_zero ? WF_IR_SYM_GLOBAL_BSS : WF_IR_SYM_GLOBAL_DATA,
                                                      al, all_zero ? NULL : eng->data_sec + st.off, st.size);
                st.self = sym_id;
                for (uint32_t ri = 0u; ri < count && sym_id != BUSTER_WF_IR_SYM_NONE && wf_b1_ok(fc); ri += 1u)
                {
                    uint32_t target = BUSTER_WF_IR_SYM_NONE;
                    int64_t add = 0;
                    if (relocs[ri].offset < st.off || (uint64_t)relocs[ri].offset + 8u > (uint64_t)st.off + st.size)
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a static initializer address outside its object");
                    }
                    else if (relocs[ri].sym_idx == BUSTER_WF_IR_SYM_NONE)
                    {
                        relocs[ri].offset -= st.off;
                    }
                    else if (!wf_b1d_static_target(fc, &st, relocs[ri], &target, &add))
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "unsupported static initializer address target in B1");
                    }
                    else
                    {
                        relocs[ri] = (WfObjReloc){ .offset = relocs[ri].offset - st.off, .sym_idx = target, .addend = (int32_t)add };
                    }
                }
                // The object's own relocations go in after every global they lead to, whose own would else lie between them.
                for (uint32_t ri = 0u; ri < count && sym_id != BUSTER_WF_IR_SYM_NONE && wf_b1_ok(fc); ri += 1u)
                {
                    const uint32_t target = relocs[ri].sym_idx;
                    const int64_t add = target == BUSTER_WF_IR_SYM_NONE
                                            ? (int64_t)wf_ir_aux_pack(fc->mc->statics.owner - 1u, (uint32_t)relocs[ri].addend)
                                            : relocs[ri].addend;
                    if (!wf_opt_mod_add_global_reloc(fc->mc->mod, sym_id, relocs[ri].offset, target, add))
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for the module's relocations");
                    }
                }
                // The engine's sections end where they did, with zeros past that.
                memset(eng->data_sec + data_used, 0, eng->data_used - data_used);
                wf_rodata_rewind(eng, rodata_used);
                eng->data_used = data_used;
                eng->ro_str.min_off = saved_ro_min;
                eng->data_align = data_align;
                eng->rodata_align = rodata_align;
                eng->data_reloc_count = first_reloc;
                wf_data_reloc_index_cut(eng);
                eng->data_reloc_max_off = reloc_max_off;
            }
        }
    }
    if (sym_id != BUSTER_WF_IR_SYM_NONE)
    {
        fc->mc->mod->syms[sym_id].flags |= BUSTER_WF_IR_SYM_STATIC;
    }
    else
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for the module's static objects");
    }
    return sym_id;
}


BUSTER_WF_COLD
static int64_t wf_b1d_eval_offsetof(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                    uint32_t* pos_io, uint32_t limit,
                                    WfOffsetofIndex* indexes, uint32_t* count)
{
    uint64_t total_off = 0u;
    bool after_member = false; // where only `.`, `[` and the end may follow; a member's name does anywhere else
    uint32_t p = *pos_io + 1u; // skip __builtin_offsetof
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        const uint32_t rp = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        const uint32_t end_p = rp > 0u ? rp - 1u : rp;
        p += 1u;
        WfType whole = { 0u, 0u };
        (void)wf_b1d_parse_type_name(fc, &p, end_p, &whole);
        uint32_t cur_ty = whole.word;
        wf_expect(fc->eng, kinds[p] == WF_TOK_COMMA, p);
        p += kinds[p] == WF_TOK_COMMA ? 1u : 0u;
        while (p < end_p)
        {
            wf_expect(fc->eng, after_member ? kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET : kinds[p] == WF_TOK_IDENT, p);
            after_member = kinds[p] != WF_TOK_DOT;
            if (kinds[p] == WF_TOK_DOT)
            {
                p += 1u;
                continue;
            }
            if (kinds[p] == WF_TOK_IDENT && (cur_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != BUSTER_WF_TY_STRUCT)
            {
                wf_b1_invalid(fc->eng, "offsetof a member of something that isn't a struct or union");
            }
            if (kinds[p] == WF_TOK_IDENT && (cur_ty & BUSTER_WF_TY_STRUCT) != 0u)
            {
                const uint32_t sid = (cur_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                const WfVal mf = wf_member_lookup(fc->eng, sid, datas[p++]);
                total_off += (uint64_t)(uint32_t)wf_val_disp(mf);
                cur_ty = wf_val_type(mf);
                continue;
            }
            if (kinds[p] == WF_TOK_LBRACKET)
            {
                const uint32_t s = p + 1u;
                const uint32_t after = wf_b1d_skip_balanced(kinds, p, end_p, WF_TOK_LBRACKET, WF_TOK_RBRACKET);
                const uint32_t e = after - 1u;
                const uint32_t ety = wf_ty_deref_ext(fc->eng, (cur_ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(fc->eng, cur_ty) : cur_ty);
                const uint32_t size = wf_type_byte_size(fc->eng, ety);
                int64_t idx = 0;
                if (wf_b1d_extent_is_runtime(fc, kinds, datas, s, e) || !wf_try_const_expr_cold(fc->eng, s, e, &idx))
                {
                    idx = 0;
                    wf_declare_operand(fc->eng, s, e);
                    if (*count < BUSTER_WF_OFFSETOF_INDEXES)
                    {
                        indexes[*count] = (WfOffsetofIndex){
                            .s = s,
                            .e = e,
                            .size = size,
                        };
                        *count += 1u;
                    }
                    else
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "an offsetof with more than eight subscripts that are not constant");
                    }
                }
                p = after;
                total_off += (uint64_t)idx * (uint64_t)size;
                cur_ty = ety;
                continue;
            }
            p += 1u;
        }
        wf_expect(fc->eng, after_member, p);
        p = rp;
    }
    *pos_io = p;
    return (int64_t)total_off;
}

BUSTER_WF_COLD
static void wf_b1d_select_generic_branch_cold(WfB1FnCtx* fc, const uint8_t* kinds, uint32_t g_pos, uint32_t limit,
                                              uint32_t* out_sel_s, uint32_t* out_sel_e, uint32_t* out_end_p)
{
    WfEngine* const eng = fc->eng;
    uint32_t sel_s = 0u;
    uint32_t sel_e = 0u;
    uint32_t end_p = g_pos + 1u;

    uint32_t p = g_pos + 1u;
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        const uint32_t rp = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        end_p = rp;
        const uint32_t glim = rp > 0u ? rp - 1u : rp;
        const uint32_t ctrl_s = p + 1u;
        uint32_t q = wf_find_comma(kinds, ctrl_s, glim);
        const uint32_t ctrl_e = q;
        const WfType control = wf_infer_generic_type_cold(eng, ctrl_s, ctrl_e);
        if (q < glim && kinds[q] == WF_TOK_COMMA)
        {
            q += 1u;
        }
        (void)wf_generic_pick_cold(eng, q, glim, control, &sel_s, &sel_e);
        wf_generic_check_cold(eng, q, sel_s);
    }
    *out_sel_s = sel_s;
    *out_sel_e = sel_e;
    *out_end_p = end_p;
}

// Whether the name ID is a function or a pointer to one.
static bool wf_b1d_is_function_value(const WfB1FnCtx* fc, uint32_t id)
{
    const bool local = wf_b1d_is_local_ident(fc->mc, id);
    const WfBind b = !local && id <= fc->eng->ident_count ? fc->eng->binds[id] : 0u;
    return local ? wf_ty_is_fnptr(fc->mc->loc_fast[id].wf_ty) : (wf_bind_sym_kind(b) == WF_SYM_FUNC || wf_ty_is_fnptr(wf_val_type(b)));
}

// The operand [S, E) of sizeof is only inferred, by functions that take any closing bracket for the open one.
BUSTER_WF_COLD
static void wf_b1d_check_nesting(WfB1FnCtx* fc, const uint8_t* kinds, uint32_t s, uint32_t e)
{
    uint8_t open[64];
    uint32_t depth = 0u;
    for (uint32_t p = s; p < e && depth < sizeof(open); p += 1u)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET || k == WF_TOK_LBRACE)
        {
            open[depth] = k == WF_TOK_LPAREN ? WF_TOK_RPAREN : k == WF_TOK_LBRACKET ? WF_TOK_RBRACKET : WF_TOK_RBRACE;
            depth += 1u;
        }
        else if (k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET || k == WF_TOK_RBRACE)
        {
            wf_expect(fc->eng, depth != 0u && open[depth - 1u] == k, p);
            depth -= depth != 0u ? 1u : 0u;
        }
    }
}

BUSTER_WF_COLD
static uint32_t wf_b1d_expr_type_sizeof(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                        uint32_t s, uint32_t e, bool is_alignof)
{
    uint32_t sz = 4u;
    if (s < e)
    {
        bool resolved = false;
        uint32_t p = s;
        if (kinds[p] == WF_TOK_LPAREN && !is_alignof)
        {
            const uint32_t rp = wf_b1d_skip_balanced(kinds, p, e, WF_TOK_LPAREN, WF_TOK_RPAREN);
            if (rp == e && wf_b1d_is_type_start_tok(fc, kinds, datas, p + 1u, rp > 0u ? rp - 1u : rp))
            {
                uint32_t tp = p + 1u;
                WfType named = { 0u, 0u };
                if (wf_b1d_parse_type_name(fc, &tp, rp > 0u ? rp - 1u : rp, &named))
                {
                    wf_expect(fc->eng, tp + 1u == rp, tp);
                    sz = is_alignof ? wf_type_align(fc->eng, named.word) : wf_type_byte_size(fc->eng, named.word);
                    resolved = true;
                }
            }
        }
        // Expression operand `sizeof expr` or `sizeof(expr)`: infer type without emitting IR!
        if (!resolved)
        {
            if (kinds[p] == WF_TOK_LPAREN)
            {
                const uint32_t rp = wf_b1d_skip_balanced(kinds, p, e, WF_TOK_LPAREN, WF_TOK_RPAREN);
                if (rp == e)
                {
                    p += 1u;
                    e = rp - 1u;
                }
            }
            // Functions and the alignment of an object or a string are the engine's to answer, below.
            const uint32_t name = p + (p < e && kinds[p] == WF_TOK_STAR ? 1u : 0u);
            const bool plain = name < e && kinds[name] == WF_TOK_IDENT && !wf_b1d_is_function_value(fc, datas[name]);
            if (p < e && kinds[p] == WF_TOK_STR && p + 1u == e && !is_alignof)
            {
                uint32_t sp = p;
                uint32_t sl = 0u;
                (void)wf_b1_decode_str_to_rodata(fc, kinds, datas, &sp, e, &sl, NULL);
                sz = sl;
            }
            else if (plain && name == p && p + 1u == e && !is_alignof)
            {
                const uint32_t id = datas[p];
                uint32_t wty = wf_ty_scalar(2u, false);
                if (wf_b1d_is_local_ident(fc->mc, id) && (fc->mc->loc_fast[id].aux & 3u) == 1u)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "sizeof a variable length array");
                }
                if (wf_b1d_is_local_ident(fc->mc, id))
                {
                    wty = fc->mc->loc_fast[id].wf_ty;
                }
                else if (id <= fc->eng->ident_count)
                {
                    WfBind b = fc->eng->binds[id];
                    if (BUSTER_UNLIKELY(b == 0u && wf_func_name_is_ident(fc->eng, id)))
                    {
                        b = wf_func_name_lookup_cold(fc->eng, id);
                    }
                    if (b == 0u)
                    {
                        wf_fail_undeclared_cold(fc->eng, id, "use of undeclared identifier");
                    }
                    wty = wf_val_type(b);
                    // `int a[]` is uncounted, while `int a[0]` is counted (#6716).
                    if (BUSTER_UNLIKELY((wty & BUSTER_WF_TY_ARRAY) != 0u && wf_opt_changes_later(fc->eng, id) &&
                                        !wf_type_array_is_counted(fc->eng, wf_type_make(wty, 0u))))
                    {
                        wf_b1_error(fc->eng, "sizeof an array whose size is declared later");
                    }
                }
                const WfType type = wf_type_make(wty, wf_ident_code(fc->eng, id));
                sz = wf_type_byte_size(fc->eng, wty);
                wf_check_half_float(fc->eng, wty);
                if (BUSTER_UNLIKELY(wf_ty_may_be_incomplete(wty, sz) && !wf_type_complete(fc->eng, type)))
                {
                    wf_b1_error(fc->eng, wf_type_is_array(type) ? "sizeof or _Alignof of an array whose size is not known"
                                                                : "sizeof or _Alignof of an incomplete struct or union type");
                }
            }
            else if (plain && name != p && p + 2u == e)
            {
                const uint32_t id = datas[p + 1u];
                uint32_t wty = wf_ty_scalar(2u, false);
                if (wf_b1d_is_local_ident(fc->mc, id))
                {
                    wty = fc->mc->loc_fast[id].wf_ty;
                }
                else if (id <= fc->eng->ident_count)
                {
                    WfBind b = fc->eng->binds[id];
                    if (BUSTER_UNLIKELY(b == 0u && wf_func_name_is_ident(fc->eng, id)))
                    {
                        b = wf_func_name_lookup_cold(fc->eng, id);
                    }
                    if (b == 0u)
                    {
                        wf_fail_undeclared_cold(fc->eng, id, "use of undeclared identifier");
                    }
                    wty = wf_val_type(b);
                }
                (void)wf_unary_invalid_cold(fc->eng, WF_TOK_STAR, wty);
                const WfType target = wf_type_target(fc->eng, wf_type_make(wty, wf_ident_code(fc->eng, id)));
                sz = is_alignof ? wf_type_alignment(fc->eng, target) : wf_type_byte_size(fc->eng, target.word);
                if (BUSTER_UNLIKELY(wf_ty_may_be_incomplete(target.word, sz)))
                {
                    sz = wf_sizeof_type_cold(fc->eng, target, sz, is_alignof);
                }
            }
            else
            {
                // The engine's evaluator has the rest. What the operand declares, the block goes on with.
                uint32_t dummy_next = s;
                sz = wf_eval_sizeof_size_cold(fc->eng, s > 0u ? (s - 1u) : s, fc->eng->tile->count, is_alignof, &dummy_next);
                wf_b1_refuse_varying(fc, fc->eng->sizeof_vla);
            }
        }
    }
    return sz;
}

BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_b1d_eval_ident_fast(WfB1FnCtx* fc, uint32_t id)
{
    WfB1Val out = wf_b1_v_none();
    WfEngine* const eng = fc->eng;
    WfB1ModuleCtx* const mc = fc->mc;
    const WfB1LocFast lf = id < mc->ident_cap ? mc->loc_fast[id] : (WfB1LocFast){ 0u, 0u, 0u, 0u };
    if ((lf.aux & BUSTER_WF_B1_LOC_BIND_MASK) != 0u)
    {
        const WfTypeCode code = lf.aux >> BUSTER_WF_B1_CODE_SHIFT & BUSTER_WF_TYPE_CODE_MASK;
        const uint16_t mfl = wf_b1_type_mfl(eng, wf_type_make(lf.wf_ty, code));
        if ((lf.aux & BUSTER_WF_B1_LOC_HAS_VAR) != 0u)
        {
            const WfOptSsaVar* const sv = &fc->ssa->vars[lf.var_id];
            if (sv->is_stack_homed == 1u && (lf.aux & BUSTER_WF_B1_LOC_VLA) == 0u &&
                (lf.wf_ty & BUSTER_WF_TY_ARRAY) == 0u && sv->alloca_inst != BUSTER_WF_IR_VAL_NONE)
            {
                out = wf_b1_v_make_addr(WF_B1_V_ADDR, sv->alloca_inst, (int32_t)sv->alloca_off, lf.wf_ty, code, mfl);
            }
            else
            {
                out = wf_b1_v_make_addr(WF_B1_V_VAR, lf.var_id, 0, lf.wf_ty, code, mfl);
            }
        }
        else
        {
            out = wf_b1_v_make_addr(WF_B1_V_SYM, lf.var_id, 0, lf.wf_ty, code, mfl);
        }
        out.meta |= lf.aux & BUSTER_WF_B1_SPLIT;
    }
    else if (id <= eng->ident_count)
    {
        const WfBind bv = eng->binds[id];
        const uint32_t bk = wf_bind_sym_kind(bv);
        if (wf_bind_is_imm(bv))
        {
            out = wf_b1_make_imm_i(wf_bind_fast_imm_i64(bv), wf_val_type(bv));
        }
        else if (wf_bind_is_enum_const(bv))
        {
            const uint32_t idx = wf_bind_enum_index(bv);
            const int64_t val = idx < eng->enum_const_count ? (int64_t)eng->enum_const_pool[idx] : 0;
            out = wf_b1_make_imm_i(val, wf_val_type(bv));
        }
        else if (bk == WF_SYM_FUNC)
        {
            if (BUSTER_UNLIKELY(eng->has_overloads && (wf_bind_fn_is_overload(bv) || wf_ov_is_unavailable_cold(eng, id))))
            {
                if (wf_bind_fn_is_overload(bv))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "overloaded function designator");
                }
                else
                {
                    wf_fail_ident_cold(eng, id, " is unavailable");
                }
            }
            if (BUSTER_UNLIKELY(id >= mc->ident_cap || mc->ident_fn_cache[id] == 0u))
            {
                wf_b1_refer(mc, id);
                wf_b1_materialize_proto(eng, id);
            }
            wf_check_half_float_fn(eng, id);
            const uint32_t f_wty = wf_val_type(bv);
            const uint32_t sym = wf_b1_get_or_add_ident_sym(mc, id, true, wf_b1_ir_ty_from_wfty(eng, f_wty));
            out = wf_b1_v_make_fn_sym(sym, id, f_wty, wf_ident_code(eng, id));
        }
        else if (bk == WF_SYM_GLOBAL_DATA || bk == WF_SYM_GLOBAL_RODATA ||
                 bk == WF_SYM_GLOBAL_BSS || bk == WF_SYM_TLS)
        {
            const uint32_t g_wty = wf_val_type(bv);
            if (BUSTER_UNLIKELY(eng->has_half_float_typedef))
            {
                wf_check_half_float_slow_cold(eng, g_wty); // not wf_check_half_float, whose first questions would stand in the hot section
            }
            const uint32_t sym = wf_b1_get_or_add_ident_sym(mc, id, false, WF_IR_TY_PTR);
            const WfTypeCode code = wf_ident_code(eng, id);
            out = wf_b1_v_make_addr(WF_B1_V_SYM, sym, 0, g_wty, code, wf_b1_type_mfl(eng, wf_type_make(g_wty, code)));
        }
    }
    return out;
}
