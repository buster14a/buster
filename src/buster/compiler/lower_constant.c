// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The reader of constant expressions (docs/c-types-and-constants.md, "Contract 2"): the one walk over a constant's tokens, whatever
// its type is. What it reads it computes with compiler/constant.c, so a value has its type, its facts and, for an address, the
// subobject that it designates. Part of compiler/lower.c's unit.
//
//   wf_ce_expr_cold             the walk itself: the value of an expression, or why it has none
//   wf_eval_global_scalar_cold  a scalar of a static initializer, stored in its place
//   wf_const_expr_cold          the value alone: no symbol, no string stays
//
// - An operand that isn't evaluated is read all the same, for its type (C17 6.6p3). What has no value there, a call or an
//   assignment, is one that isn't known, and the typer says what type it has.
// - Nothing recurses. Generic selections, builtins' operands and the blocks of statement expressions are frames on the reader's own
//   stack, and a compound literal is left to the caller, which initializes it and has the expression read again.

// The base of an address in what isn't evaluated, with the name: it gets no symbol.
#define BUSTER_WF_CE_SYM_DEAD UINT32_C(0x40000000)
// That of a function's object, with its entry in the undo log.
#define BUSTER_WF_CE_SYM_LOCAL UINT32_C(0x50000000)
// That of the string literals of such an object's initializer, with its number in const_locals.
#define BUSTER_WF_CE_SYM_STRINGS UINT32_C(0x60000000)
// B1 static local symbol tag (matches BUSTER_WF_B1D_LOCAL_SYM in opt/b1_c17.c).
#define BUSTER_WF_CE_SYM_B1_LOCAL UINT32_C(0x20000000)
// Those above are the base's upper four bits, whatever the others are: B1 has bases of its own (BUSTER_WF_B1D_LOCAL_SYM).
static inline bool wf_ce_base_is(uint32_t base, uint32_t tag)
{
    return (base & UINT32_C(0xf0000000)) == tag;
}

// The bases without a name: the sections themselves, for a string literal, and for a compound literal or a static local.
#define BUSTER_WF_CE_SYM_RODATA (UINT32_C(0x80000000) | BUSTER_WF_SH_RODATA)
#define BUSTER_WF_CE_SYM_DATA (UINT32_C(0x80000000) | BUSTER_WF_SH_DATA)

// An operand: a constant, or an lvalue, which is an address constant with the object's type. A pointer to a function, like the
// function's lvalue, has is_fn set, and its `*` is the function again (#6164).
typedef struct WfCeVal WfCeVal;
struct WfCeVal
{
    WfConst c;
    uint32_t name;   // of the object or function that it was made from, or 0
    bool linked;     // the name has linkage
    bool lvalue;
    bool is_fn;
    bool named_path; // direct identifier or '.' member chain (eligible for C23 constexpr named constant)
};

// The operators that wait: a binary one's token, or one of these. `prec` orders them, the markers lowest; `dead` says whether the
// entry made the operand behind it one that isn't evaluated.
enum
{
    WF_CE_GROUP = 0x100u, // `(`, or what is read as if it stood in parentheses; arg is the token that it starts at
    WF_CE_BRACKET = 0x101u,
    WF_CE_QUESTION = 0x102u,
    WF_CE_COLON = 0x103u,
    WF_CE_ADDR = 0x110u,
    WF_CE_DEREF = 0x111u,
    WF_CE_PLUS = 0x112u,
    WF_CE_NEG = 0x113u,
    WF_CE_BNOT = 0x114u,
    WF_CE_LNOT = 0x115u,
    WF_CE_REAL = 0x116u,
    WF_CE_IMAG = 0x117u,
    WF_CE_CAST = 0x118u, // to arg's type
    WF_CE_STEP = 0x119u, // `++` or `--`
};

typedef struct WfCeOp WfCeOp;
struct WfCeOp
{
    uint32_t kind;
    uint32_t arg;
    uint8_t prec;
    uint8_t dead;
};

// What a `?` or `:` keeps in arg: whether its condition is true, and whether it is GNU C's `?:`.
#define BUSTER_WF_CE_TAKEN 1u
#define BUSTER_WF_CE_ELVIS 2u

// C's precedences, from the comma to the prefix operators.
#define BUSTER_WF_CE_PREC_COMMA 1u
#define BUSTER_WF_CE_PREC_ASSIGN 2u
#define BUSTER_WF_CE_PREC_TERN 3u
#define BUSTER_WF_CE_PREC_UNARY 14u

// What is read as if it stood in parentheses, up to `limit` of the reader, and what happens at its end.
typedef enum WfCeFrameKind : uint8_t
{
    WF_CE_FRAME_ARM,    // the operand that _Generic or __builtin_choose_expr takes: it is the whole expression's value
    WF_CE_FRAME_CHOOSE, // __builtin_choose_expr's condition, which says which operand is read next
    WF_CE_FRAME_BLOCK,  // the last expression of a statement expression, whose names go with it
    WF_CE_FRAME_ARG,    // an argument of a builtin that folds
} WfCeFrameKind;

typedef struct WfCeFrame WfCeFrame;
struct WfCeFrame
{
    uint32_t next;  // the token behind the whole
    uint32_t limit; // of what is around it
    uint32_t open;  // the operators on the stack with its marker
    uint32_t rest;  // a builtin's operands that come behind the one being read, up to `next`'s `)`
    uint32_t undo_mark; // of a block
    uint32_t tag_mark;
    uint8_t kind;    // WfCeFrameKind
    uint8_t builtin; // WfCeBuiltin
    uint8_t args;    // read so far
};

// More levels, or more operands and operators that wait, are refused by name. C17 5.2.4.1 asks for 63 levels of parentheses.
#define BUSTER_WF_CE_STACK 1024u
#define BUSTER_WF_CE_FRAMES 16u

typedef struct WfCeStacks WfCeStacks;
struct WfCeStacks
{
    WfCeVal vals[BUSTER_WF_CE_STACK];
    WfCeOp ops[BUSTER_WF_CE_STACK];
    WfCeFrame frames[BUSTER_WF_CE_FRAMES];
    uint32_t vsp;
    uint32_t osp;
    uint32_t fsp;
};

typedef struct WfCe WfCe;
struct WfCe
{
    uint32_t p;
    uint32_t limit;
    uint32_t dead;     // > 0 in an operand that isn't evaluated
    uint32_t lits;     // the first of eng->ce_lits that belongs to this expression
    uint32_t want;     // the `{` of a compound literal that has to be initialized before the expression can be read, or 0
    WfType want_type;
    uint32_t operand;  // where the operand that has just been read starts
    uint32_t str_s;    // the string literals that the reading put in .rodata, back to back: [str_s, str_e)
    uint32_t str_e;
    uint16_t why;      // a WfConstReason
    bool str_keep;     // something else went between them
    bool ptr_target;   // a pointer is initialized: a name without a declaration is an external function
    bool no_symbols;   // the value is no address that anything keeps, so names get no symbol
    bool bad;          // what was read has no meaning
};

static inline WfCeVal wf_ce_value(WfConst c)
{
    return (WfCeVal){
        .c = c,
        .lvalue = false,
        .is_fn = false,
    };
}

// V, which was made from X.
static inline WfCeVal wf_ce_from(WfCeVal v, const WfCeVal* x)
{
    v.name = x->name;
    v.linked = x->linked;
    return v;
}

// Records the first construct that isn't an expression, or that the reader doesn't know; the value is then meaningless. What it can
// read and not fold is a value that isn't known, which an operator may leave unevaluated.
BUSTER_WF_COLD
static void wf_ce_syntax_cold(WfCe* c, WfConstReason why)
{
    if (!c->bad)
    {
        c->bad = true;
        c->why = (uint16_t)why;
    }
}

BUSTER_WF_COLD
static void wf_ce_push_val_cold(WfCe* c, WfCeStacks* s, WfCeVal v)
{
    if (s->vsp < BUSTER_WF_CE_STACK)
    {
        s->vals[s->vsp] = v;
        s->vsp += 1u;
    }
    else
    {
        wf_ce_syntax_cold(c, WF_REASON_TOO_DEEP);
    }
}

BUSTER_WF_COLD
static WfCeVal wf_ce_pop_val_cold(WfCe* c, WfCeStacks* s)
{
    WfCeVal r = wf_ce_value(wf_const_truth_value(false));
    if (s->vsp > 0u)
    {
        s->vsp -= 1u;
        r = s->vals[s->vsp];
    }
    else
    {
        wf_ce_syntax_cold(c, WF_REASON_MALFORMED);
    }
    return r;
}

BUSTER_WF_COLD
static void wf_ce_push_op_cold(WfCe* c, WfCeStacks* s, uint32_t kind, uint32_t arg, uint32_t prec, bool dead)
{
    if (s->osp < BUSTER_WF_CE_STACK)
    {
        s->ops[s->osp] = (WfCeOp){
            .kind = kind,
            .arg = arg,
            .prec = (uint8_t)prec,
            .dead = dead ? 1u : 0u,
        };
        s->osp += 1u;
        c->dead += dead ? 1u : 0u;
    }
    else
    {
        wf_ce_syntax_cold(c, WF_REASON_TOO_DEEP);
    }
}

// Goes on with [from, to) as if it stood in parentheses, and behind it as FRAME says.
BUSTER_WF_COLD
static void wf_ce_enter_cold(WfEngine* eng, WfCe* c, WfCeStacks* s, WfCeFrame frame, uint32_t from, uint32_t to)
{
    if (s->fsp < BUSTER_WF_CE_FRAMES)
    {
        wf_ce_push_op_cold(c, s, WF_CE_GROUP, c->p, 0u, false);
        frame.limit = c->limit;
        frame.open = s->osp;
        s->frames[s->fsp] = frame;
        s->fsp += 1u;
        c->p = from;
        c->limit = to;
    }
    else
    {
        wf_fail_cold(eng, "generic selections in a constant expression nested too deeply");
        wf_ce_syntax_cold(c, WF_REASON_TOO_DEEP);
    }
}

// The operand [p, end), which has no value: a call, or what else runs. It keeps its type, and what isn't declared in it or has no
// type is refused as in evaluated code.
BUSTER_WF_COLD
static WfCeVal wf_ce_opaque_cold(WfEngine* eng, uint32_t p, uint32_t end, WfConstReason reason)
{
    const WfExprInfo x = wf_infer_expr_type_cold(eng, p, end, NULL);
    WfCeVal r = wf_ce_value(wf_const_unknown(wf_type_of_word(wf_ty_strip_atomic(x.type.word)), reason));
    r.lvalue = x.category == WF_CAT_LVALUE;
    return r;
}

// The integer that the bit-field of type ty has whose first byte is at bytes.
static int64_t wf_bitfield_value(const uint8_t* bytes, uint32_t ty)
{
    unsigned __int128 unit = 0u;
    memcpy(&unit, bytes, wf_ty_bf_size(ty));
    const uint32_t width = wf_ty_bf_width(ty);
    const uint64_t field = _bzhi_u64((uint64_t)(unit >> wf_ty_bf_off(ty)), width);
    const uint64_t sign = (ty & BUSTER_WF_TY_UNSIGNED) == 0u ? UINT64_C(1) << (width - 1u) : 0u;
    return (int64_t)((field ^ sign) - sign);
}

// ---------------------------------------------------------------------------
// Objects that have a value
// ---------------------------------------------------------------------------

// The number of the constant object with symbol SYM in const_objects, from 1 on, or 0. The last definition counts.
static uint32_t wf_ce_find_object(const WfEngine* eng, uint32_t sym)
{
    const uint32_t* const syms = eng->constants->const_syms;
    const __m512i want = _mm512_set1_epi32((int)sym);
    uint32_t number = 0u;
    for (uint32_t end = eng->const_object_count; end > 0u && number == 0u;)
    {
        const uint32_t start = (end - 1u) & ~15u;
        const __mmask16 live = (__mmask16)_bzhi_u32(0xffffu, end - start);
        const uint32_t found = _mm512_mask_cmpeq_epi32_mask(live, _mm512_load_si512((const void*)(syms + start)), want);
        number = found != 0u ? start + 32u - _lzcnt_u32(found) : 0u;
        end = start;
    }
    return number;
}

BUSTER_WF_COLD
static void wf_note_const_object_flags_cold(WfEngine* eng, uint32_t sym, uint32_t word, uint8_t flags)
{
    const uint32_t n = eng->const_object_count;
    const bool in_block = eng->local_scope_depth != 0u; // only the function that has it can name it
    if (n < BUSTER_WF_MAX_CONST_OBJECTS)
    {
        eng->constants->const_syms[n] = sym;
        eng->constants->const_objects[n] = (WfConstObject){
            .word = word,
            .held_back = in_block ? 0u : eng->inl_def_count,
#if BUSTER_WF_OPT
            .stored = in_block ? 0u : wf_opt_stored_functions(eng),
#endif
            .flags = flags,
        };
        eng->const_object_count = n + 1u;
        if ((flags & BUSTER_WF_CONST_OBJ_CONSTEXPR) != 0u)
        {
            eng->const_has_constexpr = true;
        }
    }
    else if ((flags & BUSTER_WF_CONST_OBJ_CONSTEXPR) != 0u)
    {
        wf_fail_cold(eng, "too many constexpr objects in one translation unit");
    }
}

BUSTER_WF_COLD
static void wf_note_const_object_cold(WfEngine* eng, uint32_t sym, uint32_t word)
{
    wf_note_const_object_flags_cold(eng, sym, word, 0u);
}

// Pops noted const/constexpr locals whose declaration scopes have ended when wf_bind_pop_to rewinds to MARK.
BUSTER_WF_COLD
static void wf_const_locals_pop_to_cold(WfEngine* eng, uint32_t mark)
{
    WfConstLocal* const locals = eng->constants->const_locals;
    while (eng->const_local_count > 0u && locals[eng->const_local_count - 1u].undo >= mark)
    {
        eng->const_local_count -= 1u;
    }
}

// Whether a constant expression can read an object of type T: `const` itself, and not volatile.
static inline bool wf_type_has_value(const WfEngine* eng, WfType t)
{
    return (wf_type_own_quals(eng, t.code) & (BUSTER_WF_TYPE_CONST | BUSTER_WF_TYPE_VOLATILE)) == BUSTER_WF_TYPE_CONST;
}

// Whether a `#pragma weak` in front of its declaration names ID. The object file binds it weak at the end, and nothing says so before.
BUSTER_WF_COLD
static bool wf_is_pragma_weak_cold(const WfEngine* eng, uint32_t id)
{
    bool found = false;
    for (uint32_t i = 0u; i < eng->pragma_weak_count && !found; i += 1u)
    {
        found = eng->pragma_weak_ids[i] == id;
    }
    return found;
}

// Whether the object file binds the symbol SYM weak, as far as the unit has been read.
static inline bool wf_sym_is_weak(const WfEngine* eng, uint32_t sym)
{
    const uint32_t name = eng->syms[sym].name_off;
    const bool pragma = BUSTER_UNLIKELY(eng->pragma_weak_count != 0u) && (name & BUSTER_WF_IDENT_SRC_BIT) != 0u && wf_is_pragma_weak_cold(eng, name & ~BUSTER_WF_IDENT_SRC_BIT);
    return eng->syms[sym].bind == STB_WEAK || pragma;
}

// The object with symbol SYM and type T has just been defined, with an initializer. One that is weak there has no value (#6163), and a
// `weak` that comes later takes none away.
static inline void wf_note_const_object(WfEngine* eng, uint32_t sym, WfType t)
{
    if (wf_type_has_value(eng, t) && !wf_sym_is_weak(eng, sym))
    {
        wf_note_const_object_cold(eng, sym, t.word);
    }
}

// Whether the definition of OBJECT stands in front of the function that is being read, if that is read late.
static inline bool wf_ce_is_defined(const WfEngine* eng, const WfConstObject* object)
{
    bool defined = eng->late_clock == 0u || object->held_back < eng->late_clock;
#if BUSTER_WF_OPT
    defined = defined && object->stored <= wf_opt_reading_function(eng);
#endif
    return defined;
}

// Where the bytes of an object that has a value are: in .data, in const_images for one of a function, or in const_lanes for a vector that
// an expression has computed.
typedef struct WfCePlace WfCePlace;
struct WfCePlace
{
    const uint8_t* bytes;
    const WfObjReloc* relocs;
    uint32_t reloc_count;
    const WfInitNote* notes; // about an object of a function; init_notes has .data's
    uint32_t note_count;
    uint32_t base;     // where the object starts there
    uint32_t word;     // its type's
    bool in_data;      // where labels wait for their addresses, and init_notes and const_leaves say more
    bool is_constexpr; // declared with C23 `constexpr`
};

// What a note says that the relocation at OFF in the place AT, of type TYPE, designates instead of what its symbol and offset say.
typedef enum WfCeLeaf : uint8_t
{
    WF_CE_LEAF_PLAIN, // no note
    WF_CE_LEAF_END,   // the place behind an array of *elements
    WF_CE_LEAF_NONE,
} WfCeLeaf;

BUSTER_WF_COLD
static WfCeLeaf wf_ce_leaf_cold(const WfEngine* eng, const WfCePlace* at, uint32_t type, uint32_t off, uint32_t* elements)
{
    const WfConstLeaf* const leaves = eng->constants->const_leaves;
    const uint32_t count = at->in_data ? eng->const_leaf_count : 0u;
    const bool full = count == BUSTER_WF_MAX_CONST_LEAVES; // any of them could be missing
    WfCeLeaf leaf = full || (!at->in_data && type != R_X86_64_64) ? WF_CE_LEAF_NONE : WF_CE_LEAF_PLAIN;
    *elements = 0u;
    for (uint32_t i = count; i > 0u && leaf == WF_CE_LEAF_PLAIN; i -= 1u)
    {
        if (leaves[i - 1u].off == off)
        {
            *elements = leaves[i - 1u].elements;
            leaf = *elements != 0u ? WF_CE_LEAF_END : WF_CE_LEAF_NONE;
        }
    }
    return leaf;
}

// ---------------------------------------------------------------------------
// `const` objects of a function
// ---------------------------------------------------------------------------

// Forgets the objects of the function before.
static inline void wf_const_locals_drop(WfEngine* eng)
{
    eng->const_local_count = 0u;
    eng->const_image_used = 0u;
    eng->const_image_reloc_count = 0u;
    eng->const_image_note_count = 0u;
    eng->const_locals_wait = false;
}

// Takes .rodata back to TO, and its free tail to zeros, for every reader that gives up what it has put there. The string literals of a
// `const` object that were behind TO have no place then, and get another when an address needs them (wf_ce_place_strings_cold).
static void wf_rodata_rewind(WfEngine* eng, uint32_t to)
{
    if (eng->rodata_used > to)
    {
        memset(eng->rodata + to, 0, eng->rodata_used - to);
        eng->rodata_used = to;
        wf_ro_str_rewind_cold(eng, to);
        for (uint32_t i = 0u; i < eng->const_local_count; i += 1u)
        {
            WfConstLocal* const local = &eng->constants->const_locals[i];
            const bool behind = local->strings_at != UINT32_MAX && local->strings_at + local->strings_size > to;
            local->strings_at = behind ? UINT32_MAX : local->strings_at;
        }
    }
}

// Notes the object ID of type T, `const` itself, which a function has just bound: its initializer starts at token INIT, or it has none
// (0), and its declaration ends at LIMIT. Those of scopes that have ended go. One too many isn't noted, and then has no value.
BUSTER_WF_COLD
static void wf_note_const_local_cold(WfEngine* eng, uint32_t id, WfType t, uint32_t init, uint32_t limit)
{
    WfConstLocal* const locals = eng->constants->const_locals;
    const uint32_t undo = eng->undo_count - 1u;
    while (eng->const_local_count > 0u && locals[eng->const_local_count - 1u].undo >= undo)
    {
        eng->const_local_count -= 1u;
    }
    if (eng->const_local_count < BUSTER_WF_MAX_CONST_LOCALS)
    {
        locals[eng->const_local_count] = (WfConstLocal){
            .tile = eng->tile,
            .id = id,
            .word = t.word,
            .init_s = init,
            .init_e = limit,
            .strings_at = UINT32_MAX,
            .undo = (uint16_t)undo,
            .tag_undo = eng->tag_undo_count,
            .state = init != 0u && wf_type_has_value(eng, t) ? WF_CONST_LOCAL_WAITS : WF_CONST_LOCAL_NO_VALUE,
            .flags = 0u,
#if BUSTER_WF_OPT
            .b1_sym = UINT32_MAX,
#endif
        };
        eng->const_local_count += 1u;
        eng->const_locals_wait = true;
    }
}

static inline __attribute__((always_inline)) void wf_note_const_local(WfEngine* eng, uint32_t id, WfType t, uint32_t init, uint32_t limit)
{
    if (BUSTER_UNLIKELY((wf_type_own_quals(eng, t.code) & BUSTER_WF_TYPE_CONST) != 0u))
    {
        wf_note_const_local_cold(eng, id, t, init, limit);
    }
}

// Sets aside what was bound after the first UNDO names and TAGS tags, as if their scopes had ended: the logs then end there. Returns how
// many names and, above 16 bits, how many tags wf_ce_bind_again_cold has to bring back.
BUSTER_WF_COLD
static uint32_t wf_ce_bind_aside_cold(WfEngine* eng, uint32_t undo, uint32_t tags)
{
    WfUndo* const aside = eng->constants->const_aside;
    WfTagUndo* const aside_tags = eng->constants->const_aside_tags;
    const uint32_t names = eng->undo_count - undo;
    const uint32_t tag_names = eng->tag_undo_count - tags;
    for (uint32_t i = names; i > 0u; i -= 1u)
    {
        const WfUndo e = eng->undo[undo + i - 1u];
        aside[i - 1u] = e;
        aside[i - 1u].prev = eng->binds[e.ident_id];
        aside[i - 1u].prev_code = wf_swap_local_ex(eng, e.ident_id, e.prev_code);
        eng->binds[e.ident_id] = e.prev;
    }
    for (uint32_t i = tag_names; i > 0u; i -= 1u)
    {
        const WfTagUndo e = eng->tag_undo[tags + i - 1u];
        aside_tags[i - 1u] = e;
        aside_tags[i - 1u].prev = eng->tag_struct_id[e.ident_id];
        eng->tag_struct_id[e.ident_id] = e.prev;
    }
    eng->undo_count = undo;
    eng->tag_undo_count = (uint16_t)tags;
    return names | tag_names << 16u;
}

BUSTER_WF_COLD
static void wf_ce_bind_again_cold(WfEngine* eng, uint32_t aside_count)
{
    const WfUndo* const aside = eng->constants->const_aside;
    const WfTagUndo* const aside_tags = eng->constants->const_aside_tags;
    const uint32_t names = aside_count & 0xffffu;
    const uint32_t tag_names = aside_count >> 16u;
    for (uint32_t i = 0u; i < names; i += 1u)
    {
        WfUndo e = aside[i];
        const WfBind now = e.prev;
        e.prev = eng->binds[e.ident_id];
        e.prev_code = wf_swap_local_ex(eng, e.ident_id, e.prev_code);
        eng->binds[e.ident_id] = now;
        eng->undo[eng->undo_count + i] = e;
    }
    for (uint32_t i = 0u; i < tag_names; i += 1u)
    {
        WfTagUndo e = aside_tags[i];
        const uint32_t now = e.prev;
        e.prev = eng->tag_struct_id[e.ident_id];
        eng->tag_struct_id[e.ident_id] = now;
        eng->tag_undo[eng->tag_undo_count + i] = e;
    }
    eng->undo_count += names;
    eng->tag_undo_count = (uint16_t)(eng->tag_undo_count + tag_names);
}

// Copies the SIZE bytes at OFF in .data, with their relocations from FIRST on, to const_images as LOCAL's value, and the string literals from
// STRINGS on in .rodata, which are all its own, behind them. False if one is no constant address in a function, a compound literal's, or if there is no room.
BUSTER_WF_COLD
static bool wf_ce_keep_image_cold(WfEngine* eng, WfConstLocal* local, uint32_t off, uint32_t size, uint32_t first, uint32_t strings, uint32_t notes)
{
    WfConstTables* const t = eng->constants;
    const uint32_t at = (eng->const_image_used + 15u) & ~15u;
    const uint32_t strings_size = eng->rodata_used - strings;
    const uint32_t behind = (at + size + 15u) & ~15u;
    bool ok = (uint64_t)behind + strings_size <= BUSTER_WF_CONST_IMAGE_BYTES && eng->label_data_fixup_count == 0u;
    local->strings = behind;
    local->strings_size = strings_size;
    local->strings_at = UINT32_MAX;
    local->image = at;
    local->relocs = eng->const_image_reloc_count;
    for (uint32_t i = first; i < eng->data_reloc_count && ok; i += 1u)
    {
        WfObjReloc r = eng->data_relocs[i];
        if (r.offset - off < size)
        {
            const WfCePlace here = {
                .in_data = true,
            };
            uint32_t elements = 0u;
            ok = r.sym_idx != BUSTER_WF_CE_SYM_DATA && eng->const_image_reloc_count < BUSTER_WF_CONST_IMAGE_RELOCS;
            r.type = wf_ce_leaf_cold(eng, &here, r.type, r.offset, &elements) != WF_CE_LEAF_PLAIN ? R_X86_64_NONE : R_X86_64_64;
            r.offset = at + (r.offset - off);
            r.addend -= r.sym_idx == BUSTER_WF_CE_SYM_RODATA ? (int32_t)strings : 0;
            r.sym_idx = r.sym_idx == BUSTER_WF_CE_SYM_RODATA ? BUSTER_WF_CE_SYM_STRINGS | (uint32_t)(local - t->const_locals) : r.sym_idx;
            if (ok)
            {
                t->const_image_relocs[eng->const_image_reloc_count] = r;
                eng->const_image_reloc_count += 1u;
            }
        }
    }
    local->relocs_end = eng->const_image_reloc_count;
    local->notes = eng->const_image_note_count;
    for (uint32_t i = notes; i < eng->init_note_count && ok; i += 1u)
    {
        WfInitNote note = eng->init_notes->at[i];
        if (note.fi != 0u && (uint32_t)note.base - off < size)
        {
            ok = eng->const_image_note_count < BUSTER_WF_CONST_IMAGE_NOTES;
            note.base = (int32_t)(at + ((uint32_t)note.base - off));
            if (ok)
            {
                t->const_image_notes[eng->const_image_note_count] = note;
                eng->const_image_note_count += 1u;
            }
        }
    }
    local->notes_end = eng->const_image_note_count;
    if (ok)
    {
        memcpy(t->const_images + at, eng->data_sec + off, size);
        memcpy(t->const_images + behind, eng->rodata + strings, strings_size);
        eng->const_image_used = behind + strings_size;
    }
    return ok;
}

// Evaluates the initializer of LOCAL as a static object's, behind .data's end, with the names that it had, and takes back what that
// made. const_wanted then has the objects that it needs first; without any, the state says whether LOCAL has a value.
BUSTER_WF_COLD
static void wf_ce_evaluate_local_cold(WfEngine* eng, WfConstLocal* local)
{
    const WfFailure was = wf_failure_now(eng);
    const bool in_tls = wf_tls_init_active(eng);
    if (in_tls)
    {
        wf_tls_init_swap_cold(eng);
    }
    const uint32_t aside = wf_ce_bind_aside_cold(eng, local->undo + 1u, local->tag_undo);
    const WfConstLit marks = {
        .data_used = eng->data_used,
        .data_align = eng->data_align,
        .rodata_used = eng->rodata_used,
        .relocs = eng->data_reloc_count,
        .reloc_max = eng->data_reloc_max_off,
        .labels = eng->label_data_fixup_count,
    };
    const uint32_t reloc_from = eng->data_reloc_from;
    const uint32_t leaves = eng->const_leaf_count;
    const uint32_t lits = eng->const_lit_count;
    const uint32_t notes = eng->init_note_count;
    const uint32_t self = eng->init_self_id;
    const uint8_t callee = eng->fn_next_callee;
    const uint32_t size = wf_type_byte_size(eng, local->word);
    const uint32_t off = wf_obj_offset(eng, eng->data_used, local->word, 0u, &eng->data_align);
    const bool undecided = eng->const_undecided;
    bool ok = (uint64_t)off + size <= eng->data_cap && size != 0u;
    eng->const_undecided = false;
    eng->init_self_id = 0u;
    eng->const_wanted_count = 0u;
    if (ok)
    {
        uint32_t p = local->init_s;
        memset(eng->data_sec + off, 0, size);
        eng->data_used = off + size;
        eng->data_reloc_max_off = 0u;
        eng->init_keeps_notes = true;
        eng->const_image_open = true;
        const uint32_t saved_ro_min = eng->ro_str.min_off;
        eng->ro_str.min_off = marks.rodata_used;
        (void)wf_init_global_mem_cold(eng, off, local->word, &p, local->init_e);
        ok = !eng->failed && !eng->const_undecided && eng->const_wanted_count == 0u && wf_init_value_ends(eng->tile->kind, p, local->init_e) &&
             wf_ce_keep_image_cold(eng, local, off, size, marks.relocs, marks.rodata_used, notes);
        eng->ro_str.min_off = saved_ro_min;
        eng->const_image_open = false;
    }
    eng->const_undecided = undecided;
    wf_rodata_rewind(eng, marks.rodata_used);
    if (eng->data_used > marks.data_used)
    {
        memset(eng->data_sec + marks.data_used, 0, eng->data_used - marks.data_used);
    }
    eng->data_used = marks.data_used;
    eng->data_align = marks.data_align;
    eng->data_reloc_count = marks.relocs;
    wf_data_reloc_index_cut(eng);
    eng->data_reloc_max_off = marks.reloc_max;
    eng->data_reloc_from = reloc_from;
    eng->label_data_fixup_count = marks.labels;
    eng->const_leaf_count = leaves;
    eng->const_lit_count = lits;
    wf_init_note_rewind(eng, notes);
    eng->init_self_id = self;
    wf_bind_pop_to(eng, local->undo + 1u);
    wf_tag_pop_to(eng, local->tag_undo);
    wf_ce_bind_again_cold(eng, aside);
    eng->fn_next_callee = callee;
    wf_failure_take_back(eng, was);
    local->state = ok ? WF_CONST_LOCAL_VALUE : WF_CONST_LOCAL_NO_VALUE;
    if (in_tls)
    {
        wf_tls_init_swap_cold(eng);
    }
}

// Finds out whether the object with NUMBER in const_locals has a value, first for those that its initializer reads. Each is read again when
// these are known, so a long chain takes twice its length. One that needs itself has none: it is ACTIVE from its first reading on, unlike one
// that only waits in ORDER, which another one there may need, too.
BUSTER_WF_COLD
static void wf_ce_resolve_cold(WfEngine* eng, uint32_t number)
{
    WfConstLocal* const locals = eng->constants->const_locals;
    uint32_t order[64];
    uint32_t depth = 0u;
    order[depth++] = number;
    eng->const_resolving = true;
    while (depth > 0u)
    {
        WfConstLocal* const local = &locals[order[depth - 1u]];
        const uint32_t before = depth;
        if (local->state == WF_CONST_LOCAL_WAITS || local->state == WF_CONST_LOCAL_ACTIVE)
        {
            local->state = WF_CONST_LOCAL_ACTIVE;
            wf_ce_evaluate_local_cold(eng, local);
            for (uint32_t i = 0u; i < eng->const_wanted_count && depth < sizeof(order) / sizeof(order[0]); i += 1u)
            {
                if (locals[eng->const_wanted[i]].state == WF_CONST_LOCAL_WAITS)
                {
                    order[depth++] = eng->const_wanted[i];
                }
            }
        }
        local->state = depth > before ? WF_CONST_LOCAL_ACTIVE : local->state;
        depth -= depth > before ? 0u : 1u;
    }
    eng->const_resolving = false;
    eng->const_wanted_count = 0u;
}

// A block is about to define a tag, which can complete a type: the objects that wait are evaluated before that.
BUSTER_WF_COLD
static void wf_ce_resolve_all_cold(WfEngine* eng)
{
    WfConstLocal* const locals = eng->constants->const_locals;
    for (uint32_t i = 0u; i < eng->const_local_count; i += 1u)
    {
        const bool bound = locals[i].undo < eng->undo_count && eng->undo[locals[i].undo].ident_id == locals[i].id;
        if (locals[i].state == WF_CONST_LOCAL_WAITS && bound && locals[i].tile == eng->tile)
        {
            wf_ce_resolve_cold(eng, i);
        }
    }
    eng->const_locals_wait = false;
}

// The number from 1 on in const_locals of the function's object with entry UNDO in the undo log, or 0 if it has no value.
BUSTER_WF_COLD
static uint32_t wf_ce_local_value_cold(WfEngine* eng, uint32_t undo)
{
    WfConstLocal* const locals = eng->constants->const_locals;
    uint32_t number = 0u;
    for (uint32_t i = eng->const_local_count; i > 0u && number == 0u; i -= 1u)
    {
        number = locals[i - 1u].undo == undo ? i : 0u;
    }
    WfConstLocal* const local = number != 0u ? &locals[number - 1u] : NULL;
    // Any other object is not `const`, and then an entry is one of a scope that has ended.
    const bool same = local != NULL && undo < eng->undo_count && eng->undo[undo].ident_id == local->id && local->tile == eng->tile;
    if (same && local->state == WF_CONST_LOCAL_WAITS && eng->const_resolving)
    {
        const uint32_t n = eng->const_wanted_count;
        if (n < sizeof(eng->const_wanted) / sizeof(eng->const_wanted[0]))
        {
            eng->const_wanted[n] = number - 1u;
            eng->const_wanted_count = n + 1u;
        }
    }
    else if (same && local->state == WF_CONST_LOCAL_WAITS)
    {
        wf_ce_resolve_cold(eng, number - 1u);
    }
    return same && local->state == WF_CONST_LOCAL_VALUE ? number : 0u;
}

static void wf_ce_place_in_data(const WfEngine* eng, WfCePlace* at)
{
    // A thread-local object's initializer has put .data aside.
    const bool in_tls = wf_tls_init_active(eng);
    at->bytes = in_tls ? eng->init_other.sec : eng->data_sec;
    at->relocs = in_tls ? eng->init_other.relocs : eng->data_relocs;
    at->reloc_count = in_tls ? eng->init_other.reloc_count : eng->data_reloc_count;
    at->in_data = true;
}

// Whether the object that the address A lies in has a value, and then where.
BUSTER_WF_COLD
static bool wf_ce_find_value_cold(WfEngine* eng, const WfAddress* a, WfCePlace* at)
{
    WfConstTables* const t = eng->constants;
    bool found = false;
    *at = (WfCePlace){ 0 };
    if (a->storage == WF_BASE_LANES)
    {
        found = true;
        at->bytes = t->const_lanes;
        at->word = a->object.word;
    }
    else if (a->base == BUSTER_WF_CE_SYM_DATA && (a->storage == WF_BASE_STATIC || a->storage == WF_BASE_AUTOMATIC))
    {
        // A compound literal can be read whether it is `const` or not, but for an array at file scope. Its offsets are .data's.
        wf_ce_place_in_data(eng, at);
        for (uint32_t i = 0u; i < eng->const_lit_count && !found; i += 1u)
        {
            const WfConstLit* const lit = &t->const_lits[i];
            const WfType type = wf_type_make(lit->ty, lit->code);
            const bool readable = !wf_type_is_array(type) || eng->local_scope_depth != 0u || wf_type_has_value(eng, type);
            const bool plain = (wf_type_own_quals(eng, type.code) & BUSTER_WF_TYPE_VOLATILE) == 0u;
            const uint64_t inside = (uint64_t)a->offset - lit->off;
            found = lit->after != 0u && inside < wf_type_byte_size(eng, lit->ty) && readable && plain;
            at->word = lit->ty;
        }
    }
    else if (a->storage == WF_BASE_AUTOMATIC && wf_ce_base_is(a->base, BUSTER_WF_CE_SYM_LOCAL))
    {
        const uint32_t number = wf_ce_local_value_cold(eng, a->base & ~BUSTER_WF_CE_SYM_LOCAL);
        if (number != 0u)
        {
            const WfConstLocal* const local = &t->const_locals[number - 1u];
            found = true;
            at->bytes = t->const_images;
            at->relocs = t->const_image_relocs + local->relocs;
            at->reloc_count = local->relocs_end - local->relocs;
            at->notes = t->const_image_notes + local->notes;
            at->note_count = local->notes_end - local->notes;
            at->base = local->image;
            at->word = local->word;
            at->is_constexpr = (local->flags & BUSTER_WF_CONST_OBJ_CONSTEXPR) != 0u;
        }
    }
#if BUSTER_WF_OPT
    else if (a->storage == WF_BASE_STATIC && wf_ce_base_is(a->base, BUSTER_WF_CE_SYM_B1_LOCAL))
    {
        const uint32_t b1_sym = a->base & ~BUSTER_WF_CE_SYM_B1_LOCAL;
        for (uint32_t i = eng->const_local_count; i > 0u && !found; i -= 1u)
        {
            const WfConstLocal* const local = &t->const_locals[i - 1u];
            if (local->state == WF_CONST_LOCAL_VALUE && local->b1_sym == b1_sym)
            {
                found = true;
                at->bytes = t->const_images;
                at->relocs = t->const_image_relocs + local->relocs;
                at->reloc_count = local->relocs_end - local->relocs;
                at->notes = t->const_image_notes + local->notes;
                at->note_count = local->notes_end - local->notes;
                at->base = local->image;
                at->word = local->word;
                at->is_constexpr = (local->flags & BUSTER_WF_CONST_OBJ_CONSTEXPR) != 0u;
            }
        }
    }
#endif
    else if ((a->storage == WF_BASE_STATIC || a->storage == WF_BASE_WEAK) && wf_ce_base_is(a->base, 0u) && a->base < eng->sym_count)
    {
        // One that a later declaration makes weak keeps the value of its definition.
        const uint32_t number = wf_ce_find_object(eng, a->base);
        const WfConstObject object = number != 0u ? t->const_objects[number - 1u] : (WfConstObject){ 0 };
        wf_ce_place_in_data(eng, at);
        found = number != 0u && eng->syms[a->base].shndx == BUSTER_WF_SH_DATA && wf_ce_is_defined(eng, &object);
        at->base = eng->syms[a->base].value;
        at->word = object.word;
        at->is_constexpr = found && (object.flags & BUSTER_WF_CONST_OBJ_CONSTEXPR) != 0u;
    }
    return found;
}

// The relocation of the 8 bytes at OFF in the place AT, or NULL; *OTHER says that one, or a label's bytes, lies across them.
BUSTER_WF_COLD
static const WfObjReloc* wf_ce_find_reloc_cold(const WfEngine* eng, const WfCePlace* at, uint32_t off, uint32_t size, bool* other)
{
    const WfObjReloc* found = NULL;
    *other = false;
    // The offsets of four relocations: one lies across the bytes if it starts less than 8 in front of them, or in them.
    const __m512i first = _mm512_set1_epi32((int)(off - 7u));
    const __m512i span = _mm512_set1_epi32((int)(size + 7u));
    for (uint32_t i = 0u; i < at->reloc_count && found == NULL; i += 4u)
    {
        const __mmask16 live = (__mmask16)_bzhi_u32(0xffffu, 4u * (at->reloc_count - i));
        const __m512i four = _mm512_maskz_loadu_epi32(live, at->relocs + i);
        const uint32_t near = _mm512_mask_cmplt_epu32_mask(live & 0x1111u, _mm512_sub_epi32(four, first), span);
        for (uint32_t m = near; m != 0u; m = _blsr_u32(m))
        {
            const WfObjReloc* const r = &at->relocs[i + _tzcnt_u32(m) / 4u];
            found = r->offset == off && size == 8u ? r : found;
            *other = *other || r->offset != off || size != 8u;
        }
    }
    for (uint32_t i = 0u; i < eng->label_data_fixup_count && at->in_data; i += 1u)
    {
        const WfLabelDataFixup* const f = &eng->label_data_fixups[i];
        *other = *other || (!f->is_tls && f->data_off < off + size && off < f->data_off + f->width);
    }
    return found;
}

// Whether nothing can be read from the field FI of the object of type TY at A: it is volatile, or of a union that holds another member. The
// notes about an initializer say which one that is.
BUSTER_WF_COLD
static bool wf_ce_hides_member_cold(WfEngine* eng, const WfAddress* a, uint32_t ty, uint32_t fi)
{
    const WfStructInfo info = eng->structs[(ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT];
    bool hides = (wf_type_own_quals(eng, eng->struct_fields[fi].bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT) & BUSTER_WF_TYPE_VOLATILE) != 0u;
    WfCePlace at;
    if (!hides && (info.overlap_flags & BUSTER_WF_STRUCT_HAS_UNION) != 0u && wf_ce_find_value_cold(eng, a, &at))
    {
        const WfInitFrame whole = {
            .ty = ty,
            .base_off = (int32_t)(at.base + (uint32_t)a->offset),
            .is_struct = true,
            .seen_hi = info.size,
        };
        const uint32_t from = eng->init_note_from;
        const uint32_t count = eng->init_note_count;
        uint32_t off = 0u;
        uint32_t size = 0u;
        eng->init_note_from = at.in_data ? 0u : count;
        for (uint32_t i = 0u; i < at.note_count; i += 1u)
        {
            wf_init_note(eng, at.notes[i].base, at.notes[i].sid, at.notes[i].fi);
        }
        hides = wf_init_union_switch_cold(eng, &whole, fi, 1u, &off, &size);
        wf_init_note_rewind(eng, count);
        eng->init_note_from = from;
    }
    return hides;
}

// Finds the subobject of type TARGET at A->offset in an object of type ROOT, whose pointer it is: false if there is none, or if a union on
// the way holds another member.
BUSTER_WF_COLD
static bool wf_ce_designate_cold(WfEngine* eng, WfAddress* a, uint32_t root, uint32_t target)
{
    uint32_t ty = root;
    uint64_t off = (uint64_t)a->offset;
    uint32_t elements = 1u;
    uint32_t index = 0u;
    bool found = false;
    bool more = true;
    for (uint32_t depth = 0u; depth < 64u && more; depth += 1u)
    {
        found = off == 0u && wf_const_same_target(eng, wf_type_of_word(ty), wf_type_of_word(target));
        more = false;
        const uint32_t arr = (ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_arr_id(ty) : 0u;
        const uint32_t sid = (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT ? (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT : 0u;
        if (found)
        {
            a->object = wf_type_of_word(target);
            a->elements = elements;
            a->index = index;
        }
        else if (arr != 0u && eng->arr_info[arr].elem_stride != 0u)
        {
            const WfArrayInfo info = eng->arr_info[arr];
            more = off / info.elem_stride < info.elem_count;
            elements = info.elem_count;
            index = (uint32_t)(off / info.elem_stride);
            off %= info.elem_stride;
            ty = info.elem_type;
        }
        else if (sid != 0u && sid <= eng->struct_count && !eng->structs[sid].is_vector)
        {
            WfAddress whole = *a;
            whole.offset -= (int64_t)off;
            for (uint32_t fi = eng->structs[sid].first_field; fi != 0u && !more; fi = eng->struct_fields[fi].next_field)
            {
                const WfStructField f = eng->struct_fields[fi];
                more = !wf_ty_is_bitfield(f.field_type) && off - f.byte_off < wf_type_byte_size(eng, f.field_type) && !wf_ce_hides_member_cold(eng, &whole, ty, fi);
                off -= more ? f.byte_off : 0u;
                ty = more ? f.field_type : ty;
            }
            elements = 1u;
            index = 0u;
        }
    }
    return found;
}

// The byte 0 that the offsets of an address in a string literal count from: .rodata's, or those of an object in a function.
static inline const uint8_t* wf_ce_strings(const WfEngine* eng, uint32_t base)
{
    const bool own = base != BUSTER_WF_CE_SYM_RODATA;
    return own ? eng->constants->const_images + eng->constants->const_locals[base & ~BUSTER_WF_CE_SYM_STRINGS].strings : eng->rodata;
}

// Something points into the string literals of an object in a function: puts them in .rodata, once. Returns the offset there.
BUSTER_WF_COLD
static uint32_t wf_ce_place_strings_cold(WfEngine* eng, uint32_t number)
{
    WfConstLocal* const local = &eng->constants->const_locals[number];
    if (local->strings_at == UINT32_MAX)
    {
        const uint32_t at = (eng->rodata_used + 3u) & ~3u;
        if ((uint64_t)at + local->strings_size <= eng->rodata_cap)
        {
            memcpy(eng->rodata + at, eng->constants->const_images + local->strings, local->strings_size);
            eng->rodata_used = at + local->strings_size;
        }
        else
        {
            wf_fail_cold(eng, "rodata buffer capacity exceeded");
        }
        local->strings_at = at;
    }
    return local->strings_at;
}

// Adds a relocation for an address at data_off, whose base can be an object's string literals. In the image of a `const` object it keeps that
// base: they are the other object's, and get their place when something outside of the images needs them.
BUSTER_WF_COLD
static void wf_ce_add_reloc_cold(WfEngine* eng, uint32_t data_off, uint32_t base, int32_t addend)
{
    const bool strings = wf_ce_base_is(base, BUSTER_WF_CE_SYM_STRINGS) && !eng->const_image_open;
    const uint32_t at = strings ? wf_ce_place_strings_cold(eng, base & ~BUSTER_WF_CE_SYM_STRINGS) : 0u;
    (void)wf_add_data_reloc_cold(eng, data_off, strings ? BUSTER_WF_CE_SYM_RODATA : base, addend + (int32_t)at, R_X86_64_64);
}

// The pointer, or integer as wide, that the relocation R of the bytes at OFF in the place AT makes, of type TYPE.
BUSTER_WF_COLD
static WfConst wf_ce_reloc_value_cold(WfEngine* eng, const WfCePlace* at, const WfObjReloc* r, uint32_t off, WfType type)
{
    const bool is_fn = wf_type_is_pointer(type) && wf_ty_is_fnptr(type.word) && (type.word & 3u) == 3u;
    const bool named = wf_ce_base_is(r->sym_idx, 0u);
    WfBaseStorage storage = is_fn ? WF_BASE_FUNCTION : WF_BASE_STATIC;
    storage = r->sym_idx == BUSTER_WF_CE_SYM_RODATA || wf_ce_base_is(r->sym_idx, BUSTER_WF_CE_SYM_STRINGS) ? WF_BASE_STRING : storage;
    storage = named && wf_sym_is_weak(eng, r->sym_idx) ? WF_BASE_WEAK : storage;
    WfConst c = wf_const_object(r->sym_idx, storage, r->addend, wf_type_of_word(wf_ty_void()));
    uint32_t end = 0u;
    const WfCeLeaf leaf = wf_ce_leaf_cold(eng, at, r->type, off, &end);
    const bool designates = wf_type_is_pointer(type) && !is_fn && leaf != WF_CE_LEAF_NONE;
    const uint32_t target = designates ? wf_ty_deref_ext(eng, type.word) : 0u;
    WfCePlace to;
    c.type = type;
    c.address.designates = false;
    if (designates && storage == WF_BASE_STRING)
    {
        // The literal's size isn't kept. Up to its first zero it can be read, from here on.
        const uint32_t size = wf_type_byte_size(eng, target);
        uint32_t n = 0u;
        for (uint32_t unit = 1u; unit != 0u && (size == 1u || size == 2u || size == 4u); n += 1u)
        {
            unit = 0u;
            memcpy(&unit, wf_ce_strings(eng, r->sym_idx) + (uint32_t)r->addend + n * size, size);
        }
        c.address.designates = n != 0u;
        c.address.object = wf_type_of_word(target);
        c.address.elements = n;
    }
    else if (designates && leaf == WF_CE_LEAF_END)
    {
        c.address.designates = true;
        c.address.object = wf_type_of_word(target);
        c.address.elements = end;
        c.address.index = end;
    }
    else if (designates && named && wf_ce_find_value_cold(eng, &c.address, &to))
    {
        c.address.designates = wf_ce_designate_cold(eng, &c.address, to.word, target);
    }
    return c;
}

// The value of type TYPE that the bytes at OFF in the place AT have as an object of type TY, a scalar.
BUSTER_WF_COLD
static WfConst wf_ce_read_scalar_cold(WfEngine* eng, const WfCePlace* at, uint32_t off, uint32_t ty, WfType type)
{
    const bool is_complex = wf_ty_is_complex(eng, ty);
    const WfType part = wf_type_real_part(eng, wf_type_of_word(ty));
    const uint32_t size = wf_ty_is_bitfield(ty) ? wf_ty_bf_size(ty) : wf_type_byte_size(eng, ty);
    const uint8_t* const bytes = at->bytes + off;
    bool other = false;
    const WfObjReloc* const reloc = wf_ce_find_reloc_cold(eng, at, off, size, &other);
    WfConst r = wf_const_unknown(type, WF_REASON_OBJECT);
    if (reloc != NULL && !other)
    {
        r = wf_ce_reloc_value_cold(eng, at, reloc, off, type);
    }
    else if (!other && wf_ty_is_bitfield(ty))
    {
        r = wf_const_cast(eng, wf_const_integer(wf_bitfield_value(bytes, ty), wf_type_of_word(wf_ty_strip_bitfield(ty))), type);
    }
    else if (!other && (wf_type_is_real(part) || is_complex))
    {
        const WfRealFormat format = wf_type_real_format(part);
        const uint32_t each = is_complex ? size / 2u : size;
        unsigned __int128 bits[2] = { 0u, 0u };
        memcpy(&bits[0], bytes, each);
        memcpy(&bits[1], bytes + (is_complex ? each : 0u), is_complex ? each : 0u);
        r = wf_const_real(wf_real_from_bits(format, bits[0]), type, false);
        r.real.im = wf_real_from_bits(format, bits[1]);
    }
    else if (!other && size <= 16u)
    {
        __int128 bits = 0;
        memcpy(&bits, bytes, size);
        const WfConst number = wf_const_integer(bits, wf_type_is_pointer(type) ? wf_type_int(WF_RANK_LONG_LONG, true) : type);
        r = wf_type_is_pointer(type) ? wf_const_number_address(&number) : number;
        r.type = type;
    }
    return r;
}

// The value of the lvalue X, of type TYPE, or why it has none. It is one of an object that has a value, by its own path: inside the array,
// of the type that is stored there, and in the member that a union holds.
BUSTER_WF_COLD
static WfConst wf_ce_object_value_cold(WfEngine* eng, const WfConst* x, WfType type, bool* is_constexpr_out)
{
    const bool in_string = x->address.storage == WF_BASE_STRING;
    const uint32_t ty = x->type.word;
    WfConst r = wf_const_lose(*x, type, in_string ? WF_REASON_STRING_END : WF_REASON_OBJECT);
    WfCePlace at = {
        .bytes = in_string ? wf_ce_strings(eng, x->address.base) : NULL,
    };
    bool is_ce = false;
    if (wf_const_readable(eng, x) && !x->address.hidden && (in_string || wf_ce_find_value_cold(eng, &x->address, &at)))
    {
        is_ce = !in_string && at.is_constexpr;
        if (!eng->const_init_constexpr || in_string || is_ce)
        {
            const bool record = (ty & BUSTER_WF_TY_STRUCT) != 0u && (ty & BUSTER_WF_TY_PTR_MASK) == 0u && !wf_ty_is_complex(eng, ty);
            if (record)
            {
                r = *x;
                r.kind = WF_CONST_BYTES;
            }
            else
            {
                r = wf_ce_read_scalar_cold(eng, &at, at.base + (uint32_t)x->address.offset, ty, type);
            }
        }
    }
    if (is_constexpr_out != NULL)
    {
        *is_constexpr_out = is_ce;
    }
    return r;
}

// The lvalue x as a value: an array decays to a pointer to its first element and a function to a pointer to it. Another object is read
// if it has a value.
BUSTER_WF_COLD
static void wf_ce_load_cold(WfEngine* eng, WfCeVal* x)
{
    const WfConst c = x->c;
    // The value keeps its type, which can be that of the whole expression.
    const WfType type = wf_type_of_word(wf_ty_strip_atomic(wf_ty_promote_bitfield(c.type.word)));
    const bool named_path = x->named_path;
    x->lvalue = false;
    x->named_path = false;
    if (x->is_fn)
    {
        x->c.type = wf_type_of_word(wf_ty_ptr(wf_ty_void(), 0u));
    }
    else if ((c.type.word & BUSTER_WF_TY_ARRAY) != 0u)
    {
        x->c = wf_const_decay(eng, c);
    }
    else if (wf_const_known(&c) && c.kind == WF_CONST_ADDRESS)
    {
        bool is_ce = false;
        WfConst loaded = wf_ce_object_value_cold(eng, &c, type, &is_ce);
        if (is_ce && named_path && wf_const_known(&loaded))
        {
            if (loaded.kind == WF_CONST_INT)
            {
                // C23 6.6p8: a named constexpr integer (or '.' member chain) is an ISO integer constant expression.
            }
            else if (loaded.kind == WF_CONST_FLOAT && wf_type_is_real(loaded.type))
            {
                if (wf_real_is_finite(wf_type_real_format(loaded.type), loaded.real.re))
                {
                    loaded.facts |= BUSTER_WF_FACT_WRITTEN;
                }
            }
            else
            {
                loaded = wf_const_folded(loaded);
            }
        }
        else
        {
            loaded = wf_const_folded(loaded);
        }
        x->c = loaded;
        x->c.name = wf_const_known(&x->c) ? x->c.name : x->name;
        x->linked = false;
        x->is_fn = wf_type_is_pointer(type) && wf_ty_is_fnptr(type.word) && (type.word & 3u) == 3u;
    }
    else
    {
        x->c = wf_const_lose(c, type, WF_REASON_OBJECT);
    }
}

BUSTER_WF_COLD
static WfCeVal wf_ce_rvalue_cold(WfEngine* eng, WfCeVal x)
{
    if (x.lvalue)
    {
        wf_ce_load_cold(eng, &x);
    }
    return x;
}

// ---------------------------------------------------------------------------
// Vectors
// ---------------------------------------------------------------------------

// Room for a vector of type TY that an expression computes: a value whose lanes are to be written, zeros until then.
BUSTER_WF_COLD
static WfConst wf_ce_lanes_cold(WfEngine* eng, uint32_t ty, uint8_t** lanes)
{
    const uint32_t size = wf_type_byte_size(eng, ty);
    const uint32_t at = (eng->const_lane_used + 63u) & ~63u;
    WfConst r = wf_const_unknown(wf_type_of_word(ty), WF_REASON_TOO_DEEP);
    *lanes = NULL;
    if (at + size <= BUSTER_WF_CONST_LANE_BYTES)
    {
        eng->const_lane_used = at + size;
        *lanes = eng->constants->const_lanes + at;
        memset(*lanes, 0, size);
        r = wf_const_object(0u, WF_BASE_LANES, (int64_t)at, wf_type_of_word(ty));
        r.kind = WF_CONST_BYTES;
    }
    return r;
}

// Lane I of the vector C, whose lanes have type LANE, or a scalar operand itself, which stands for each lane.
BUSTER_WF_COLD
static WfConst wf_ce_lane_cold(WfEngine* eng, const WfConst* c, uint32_t lane, uint32_t i)
{
    WfConst r = *c;
    WfCePlace at;
    if (c->kind == WF_CONST_BYTES && wf_ce_find_value_cold(eng, &c->address, &at))
    {
        r = wf_ce_read_scalar_cold(eng, &at, at.base + (uint32_t)c->address.offset + i * wf_type_byte_size(eng, lane), lane, wf_type_of_word(lane));
    }
    return wf_const_known(&r) ? wf_const_cast(eng, r, wf_type_of_word(lane)) : r;
}

// Writes the number C, of type LANE, as lane I of LANES.
static void wf_ce_put_lane(WfEngine* eng, uint8_t* lanes, uint32_t lane, uint32_t i, const WfConst* c)
{
    const uint32_t size = wf_type_byte_size(eng, lane);
    if (c->kind == WF_CONST_FLOAT)
    {
        wf_real_store(wf_type_real_format(c->type), c->real.re, lanes + i * size);
    }
    else
    {
        memcpy(lanes + i * size, &c->integer, size);
    }
}

// An operator on A and B, one of which is a vector, lane by lane: arithmetic in the lanes' type, and -1 or 0 for a comparison, in a
// vector of integers. A scalar is converted to a lane first. A unary operator has the vector as B.
BUSTER_WF_COLD
static WfConst wf_ce_vector_op_cold(WfEngine* eng, uint8_t op, bool unary, const WfConst* a, const WfConst* b)
{
    const uint32_t ty = wf_ty_is_vector(eng, a->type.word) ? a->type.word : b->type.word;
    const uint32_t lane = eng->structs[(ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT].vec_elem_ty;
    const uint32_t size = wf_type_byte_size(eng, lane);
    const uint32_t bytes = wf_type_byte_size(eng, ty);
    const bool compares = !unary && op >= WF_TOK_EQ && op <= WF_TOK_GE;
    const bool both = wf_ty_is_vector(eng, a->type.word) && wf_ty_is_vector(eng, b->type.word);
    const uint32_t to = compares ? wf_ty_scalar((uint32_t)__builtin_ctz(size), false) : lane;
    const uint32_t result_ty = compares ? wf_make_vector_type_cold(eng, to, bytes, bytes) : ty;
    WfConst r = wf_const_unknown(wf_type_of_word(result_ty), WF_REASON_OPERANDS);
    r.reason = !wf_const_known(a) ? a->reason : (!wf_const_known(b) ? b->reason : r.reason);
    r.name = !wf_const_known(a) ? a->name : (!wf_const_known(b) ? b->name : 0u);
    const bool takes = op != WF_TOK_LAND && op != WF_TOK_LOR && op != WF_TOK_LNOT && op != WF_TOK_COMMA && (!both || unary || wf_const_same_target(eng, a->type, b->type));
    if (wf_const_known(a) && wf_const_known(b) && takes)
    {
        uint8_t* lanes = NULL;
        WfConst value = wf_ce_lanes_cold(eng, result_ty, &lanes);
        bool ok = lanes != NULL;
        for (uint32_t i = 0u; i < bytes / size && ok; i += 1u)
        {
            const WfConst y = wf_ce_lane_cold(eng, b, lane, i);
            WfConst z = unary ? wf_const_unary(eng, op, y) : wf_const_binary(eng, op, wf_ce_lane_cold(eng, a, lane, i), y);
            z = compares && wf_const_known(&z) ? wf_const_integer(-z.integer, wf_type_of_word(to)) : wf_const_cast(eng, z, wf_type_of_word(to));
            ok = wf_const_known(&z);
            wf_ce_put_lane(eng, lanes, to, i, &z);
        }
        r = ok ? value : r;
    }
    return r;
}

// The cast of C to TY where one of the two types is a vector: the bits of a vector or an integer of its size.
BUSTER_WF_COLD
static WfConst wf_ce_vector_cast_cold(WfEngine* eng, const WfConst* c, uint32_t ty)
{
    const uint32_t size = wf_type_byte_size(eng, ty);
    const uint32_t from = wf_ty_strip_bitfield(c->type.word);
    const bool fits = (wf_ty_is_vector(eng, from) || wf_type_is_int(wf_type_of_word(from))) && (wf_ty_is_vector(eng, ty) || wf_type_is_int(wf_type_of_word(ty))) && wf_type_byte_size(eng, from) == size;
    WfConst r = wf_const_lose(*c, wf_type_of_word(ty), WF_REASON_CAST);
    WfCePlace at = { 0 };
    uint8_t* lanes = NULL;
    if (!fits)
    {
        wf_fail_cold(eng, BUSTER_WF_VEC_CAST_ERROR);
    }
    else if (c->kind == WF_CONST_INT && wf_const_known(c))
    {
        r = wf_ce_lanes_cold(eng, ty, &lanes);
        memcpy(lanes != NULL ? lanes : (uint8_t*)&r.integer, &c->integer, lanes != NULL ? size : 0u);
    }
    else if (c->kind == WF_CONST_BYTES && wf_const_known(c) && wf_ty_is_vector(eng, ty))
    {
        // The same bytes, whose lanes are of another type.
        r = *c;
        r.type = wf_type_of_word(ty);
        r.address.object = r.type;
    }
    else if (c->kind == WF_CONST_BYTES && wf_const_known(c) && wf_ce_find_value_cold(eng, &c->address, &at))
    {
        r = wf_ce_read_scalar_cold(eng, &at, at.base + (uint32_t)c->address.offset, ty, wf_type_of_word(ty));
    }
    return r;
}

// The type of X as an operand, for the checks of C's constraints: that of a floating value for a complex one, which is a structure to them, and
// a char's, which every operator takes, where it isn't known, as that of `c ? p : 5`. A void expression's is known.
BUSTER_WF_COLD
static uint32_t wf_ce_known_type_cold(const WfEngine* eng, const WfConst* x)
{
    const uint32_t ty = wf_ty_strip_bitfield(x->type.word);
    const bool unknown = wf_arith_void(ty) && (wf_const_known(x) || x->reason == WF_REASON_SELECTED_TYPE || x->reason == WF_REASON_NONE);
    return unknown ? wf_ty_scalar(0u, false) : wf_ty_is_complex(eng, ty) ? wf_ty_float(true) : ty;
}

// The cast `(kept)x` of an rvalue, as wf_const_cast_kept gives its type.
BUSTER_WF_COLD
static WfCeVal wf_ce_cast_cold(WfEngine* eng, WfCeVal x, uint32_t kept)
{
    const uint32_t mark = kept & BUSTER_WF_CAST_QUALIFIED_VOID;
    const uint32_t ty = wf_ty_strip_atomic(kept ^ mark);
    const bool is_pointer = (ty & BUSTER_WF_TY_PTR_MASK) != 0u && (ty & BUSTER_WF_TY_ARRAY) == 0u;
    const bool vector = wf_ty_is_vector(eng, ty) || (wf_ty_is_vector(eng, x.c.type.word) && ty != wf_ty_void());
    const uint32_t from = wf_ce_known_type_cold(eng, &x.c);
    const bool record = (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
    if (!vector && !record && !wf_arith_void(ty))
    {
        (void)wf_cast_invalid_cold(eng, from, ty); // evaluated or not
    }
    WfCeVal r = wf_ce_value(vector ? wf_ce_vector_cast_cold(eng, &x.c, ty) : wf_const_cast_word(eng, x.c, ty | mark));
    r.is_fn = is_pointer && wf_ty_is_fnptr(ty) && (ty & 3u) == 3u;
    return r;
}

// `&x`: the address of an lvalue, a pointer to its type (to a function, a void pointer: GNU C steps it by bytes).
BUSTER_WF_COLD
static WfCeVal wf_ce_address_cold(WfEngine* eng, WfCeVal x)
{
    WfCeVal r = x;
    if (!x.lvalue && !x.is_fn && wf_checks_on(eng))
    {
        wf_fail_cold(eng, "the operand of '&' is not an lvalue"); // C17 6.5.3.2p1
    }
    r.lvalue = false;
    r.named_path = false;
    r.c = wf_const_address_of(eng, x.c, x.is_fn);
    r.c = x.lvalue ? r.c : wf_const_lose(r.c, r.c.type, WF_REASON_NOT_LVALUE);
    return r;
}

// `*p`, of an rvalue: an object or function, or not known for REASON where p is no pointer.
BUSTER_WF_COLD
static WfCeVal wf_ce_target_cold(const WfEngine* eng, WfCeVal p, WfConstReason reason)
{
    WfCeVal r = p;
    r.lvalue = true;
    r.named_path = false;
    if (wf_type_is_pointer(p.c.type))
    {
        r.c = wf_const_target(eng, p.c, p.is_fn);
    }
    else
    {
        r.c = wf_const_lose(p.c, wf_type_of_word(wf_ty_void()), reason);
    }
    return r;
}

// `v[idx]`, of a vector: the lvalue of a lane, if v is one, or a lane's value that isn't known.
BUSTER_WF_COLD
static WfCeVal wf_ce_lane_at_cold(WfEngine* eng, WfCeVal v, WfConst idx)
{
    const uint32_t ty = v.c.type.word;
    const uint32_t lane = eng->structs[(ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT].vec_elem_ty;
    const uint32_t size = wf_type_byte_size(eng, lane);
    const uint32_t count = wf_type_byte_size(eng, ty) / size;
    const bool inside = wf_const_is_integer(&idx) && idx.integer >= 0 && idx.integer < count;
    WfCeVal r = v;
    r.named_path = false;
    if (v.lvalue && wf_const_known(&v.c) && inside)
    {
        r.c = wf_const_member(v.c, (int64_t)idx.integer * size, wf_type_of_word(lane));
        r.c.address.elements = count;
        r.c.address.index = (uint32_t)idx.integer;
    }
    else
    {
        r.c = wf_const_lose(v.c, wf_type_of_word(lane), WF_REASON_SUBSCRIPT);
    }
    return r;
}

// `base[idx]`: the lvalue at the pointer the sum gives.
BUSTER_WF_COLD
static WfCeVal wf_ce_subscript_cold(WfEngine* eng, WfCeVal base, WfCeVal idx)
{
    // A function has no elements, so the sum is no pointer to one.
    const WfCeVal sum = wf_ce_from(wf_ce_value(wf_const_binary(eng, WF_TOK_PLUS, wf_ce_rvalue_cold(eng, base).c, wf_ce_rvalue_cold(eng, idx).c)), base.name != 0u ? &base : &idx);
    return wf_ce_target_cold(eng, sum, WF_REASON_SUBSCRIPT);
}

// `x.field` or `x->field`: the member's lvalue, at the structure's offset plus the member's.
BUSTER_WF_COLD
static WfCeVal wf_ce_member_cold(WfEngine* eng, WfCeVal x, bool arrow, uint32_t field_id)
{
    const WfCeVal obj = arrow ? wf_ce_target_cold(eng, wf_ce_rvalue_cold(eng, x), WF_REASON_ARROW) : x;
    WfCeVal r = obj;
    r.named_path = !arrow && obj.named_path;
    const uint32_t ty = obj.c.type.word;
    const bool is_struct = (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
    if (is_struct && !obj.is_fn)
    {
        const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        uint32_t fi = 0u;
        const WfVal member = wf_member_lookup_fi(eng, sid, field_id, &fi);
        // A value's member is read where the value is.
        r.c.kind = obj.c.kind == WF_CONST_BYTES ? (uint8_t)WF_CONST_ADDRESS : obj.c.kind;
        r.c = wf_const_member(r.c, (int64_t)wf_val_disp(member), wf_type_of_word(wf_val_type(member)));
        r.c = obj.lvalue || obj.c.kind == WF_CONST_BYTES ? r.c : wf_const_lose(r.c, r.c.type, WF_REASON_MEMBER);
        if (wf_const_known(&r.c) && !r.c.address.hidden && fi != 0u)
        {
            r.c.address.hidden = wf_ce_hides_member_cold(eng, &obj.c.address, ty, fi);
        }
        if (!obj.lvalue && wf_const_known(&r.c))
        {
            r.lvalue = true;
            wf_ce_load_cold(eng, &r);
        }
    }
    else
    {
        r.c = wf_const_lose(obj.c, wf_type_of_word(wf_ty_void()), WF_REASON_MEMBER);
    }
    return r;
}

// An identifier as a primary expression: an enumeration or immediate constant, or the object or function a global or
// static binding names. An undeclared name initializing a pointer is an external function, as before; inside an
// operand that is not evaluated it gets no symbol.
BUSTER_WF_COLD
static WfCeVal wf_ce_name_cold(WfEngine* eng, WfCe* c, uint32_t id)
{
    WfCeVal r = wf_ce_value(wf_const_truth_value(false));
    WfBind b = eng->binds[id];
    if (BUSTER_UNLIKELY(b == 0u))
    {
        // The object being initialized has no binding yet but is in scope (C17 6.2.1p7); any other name is undeclared.
        b = id == eng->init_self_id ? wf_func_name_lookup_cold(eng, id) : wf_func_name_bind_cold(eng, id);
    }
    const uint32_t kind = wf_bind_sym_kind(b);
    const uint32_t no_symbol = BUSTER_WF_CE_SYM_DEAD | id;
    if (id == eng->init_self_id)
    {
        // The object being initialized: a static local by its offset in .data, which has no symbol yet; a
        // file-scope object by its symbol, which its definition completes after the initializer.
        uint32_t sym_idx = eng->init_self_local ? BUSTER_WF_CE_SYM_DATA : no_symbol;
        if (!eng->init_self_local && c->dead == 0u && !c->no_symbols)
        {
            sym_idx = eng->ident_sym_idx[id] != 0u ? eng->ident_sym_idx[id] : wf_intern_undef_sym_cold(eng, id);
        }
        r.lvalue = true;
        r.c = wf_const_object(sym_idx, WF_BASE_STATIC, eng->init_self_local ? (int64_t)eng->init_self_off : 0, wf_type_of_word(eng->init_self_ty));
    }
    else if (wf_bind_is_enum_const(b))
    {
        const uint32_t idx = wf_bind_enum_index(b);
        r.c = wf_const_integer(idx < eng->enum_const_count ? (int64_t)eng->enum_const_pool[idx] : 0, wf_type_of_word(wf_val_type(b)));
    }
    else if (wf_bind_is_imm(b))
    {
        r.c = wf_const_integer((int64_t)wf_val_disp(b), wf_type_of_word(wf_val_type(b)));
    }
    else if (kind == WF_SYM_FUNC || (kind >= WF_SYM_GLOBAL_DATA && kind <= WF_SYM_GLOBAL_BSS) || (kind == WF_SYM_NONE && c->ptr_target))
    {
        const bool object = kind >= WF_SYM_GLOBAL_DATA && kind <= WF_SYM_GLOBAL_BSS;
        if (kind == WF_SYM_FUNC)
        {
            wf_check_half_float_fn(eng, id);
        }
        else if (object)
        {
            wf_check_half_float(eng, wf_val_type(b));
        }
        const uint32_t own = object ? (uint32_t)(b >> 32) : 0u; // a static local's
        uint32_t sym_idx = own != 0u ? own : eng->ident_sym_idx[id];
        if (sym_idx == 0u)
        {
            sym_idx = c->dead == 0u && !c->no_symbols ? wf_intern_undef_sym_cold(eng, id) : no_symbol;
        }
        const bool weak = own == 0u && ((wf_ident_link(eng, id) & BUSTER_WF_LINK_LOG_WEAK) != 0u || (sym_idx != no_symbol && wf_sym_is_weak(eng, sym_idx)) ||
                                        (eng->pragma_weak_count != 0u && wf_is_pragma_weak_cold(eng, id)));
        r.lvalue = true;
        r.is_fn = !object;
        r.named_path = object;
        r.c = wf_const_object(sym_idx, weak ? WF_BASE_WEAK : (r.is_fn ? WF_BASE_FUNCTION : WF_BASE_STATIC), 0, wf_type_of_word(r.is_fn ? 0u : wf_val_type(b)));
        r.name = id;
        r.linked = own == 0u && !weak;
    }
    else if (wf_bind_is_fast(b))
    {
        // An object of the function. Its entry in the undo log tells it from an outer one of the same name.
        uint32_t entry = eng->undo_count;
        while (entry > 0u && eng->undo[entry - 1u].ident_id != id)
        {
            entry -= 1u;
        }
        r.name = id;
        r.lvalue = true;
        r.named_path = true;
        r.c = wf_const_object(BUSTER_WF_CE_SYM_LOCAL | (entry - (entry != 0u ? 1u : 0u)), WF_BASE_AUTOMATIC, 0, wf_type_of_word(wf_val_type(b)));
        r.c.address.hidden = entry == 0u || !wf_type_has_value(eng, wf_type_make(wf_val_type(b), wf_ident_code(eng, id)));
    }
    else
    {
        r.name = id;
        r.lvalue = true;
        r.c = wf_const_unknown(wf_type_of_word(wf_val_type(b)), kind == WF_SYM_TLS ? WF_REASON_THREAD_LOCAL : WF_REASON_AUTOMATIC);
        r.c.name = id;
        if (b == 0u)
        {
            wf_ce_syntax_cold(c, WF_REASON_NO_OBJECT);
        }
    }
    return r;
}

// The address of the label `id`, `&&id`, which only a function has (#5857).
BUSTER_WF_COLD
static WfCeVal wf_ce_label_cold(WfEngine* eng, WfCe* c, uint32_t id)
{
    WfCeVal r = wf_ce_value(wf_const_truth_value(false));
    if (eng->local_scope_depth != 0u)
    {
        r.c = wf_const_object(wf_get_goto_label_cold(eng, id), WF_BASE_LABEL, 0, wf_type_of_word(wf_ty_ptr(wf_ty_void(), 0u)));
    }
    else
    {
        wf_ce_syntax_cold(c, WF_REASON_LABEL_PLACE);
    }
    return r;
}

// Puts or reuses the string literal at the cursor, with those next to it, in .rodata (#6591). Returns where, and in *bytes its
// length without the zero element behind it, and in *out_width its element width when non-null.
BUSTER_WF_COLD
static uint32_t wf_ce_put_string_cold(WfEngine* eng, WfCe* c, uint32_t* bytes, uint32_t* out_width)
{
    WfRoStrPool* const pool = &eng->ro_str;
    uint32_t off = 0u;
    bool handled = false;
    if (BUSTER_LIKELY(!pool->use_ht && pool->count < BUSTER_WF_RO_STR_DEFER && eng->rodata_used < 1024u))
    {
        const uint32_t saved_p = c->p;
        const uint32_t before_ro = eng->rodata_used;
        const uint32_t width = wf_str_adj_width(eng, saved_p, c->limit);
        const uint32_t roff = (before_ro + width - 1u) & ~(width - 1u);
        const uint32_t raw_room = eng->rodata_cap > roff + width ? eng->rodata_cap - roff - width : 0u;
        const uint32_t room = raw_room & ~(width - 1u);
        if (room != 0u)
        {
            const uint32_t ulen = wf_unescape_adj_str_cold(eng, &c->p, c->limit, eng->rodata + roff, room);
            if (BUSTER_LIKELY(ulen < room))
            {
                const uint32_t total_len = ulen + width;
                if (!eng->failed)
                {
                    memset(eng->rodata + roff + ulen, 0, width);
                    eng->rodata_used = roff + total_len;
                    const uint32_t idx = pool->count;
                    pool->raw_off[idx] = roff;
                    pool->raw_lw[idx] = wf_ro_str_encode_lw(total_len, width);
                    pool->count = idx + 1u;
                    c->str_keep = c->str_keep || (c->str_e != 0u && c->str_e != before_ro);
                    c->str_s = c->str_e != 0u ? c->str_s : before_ro;
                    c->str_e = eng->rodata_used;
                }
                else if (ulen != 0u)
                {
                    memset(eng->rodata + roff, 0, ulen);
                }
                off = roff;
                *bytes = ulen;
                if (out_width != NULL)
                {
                    *out_width = width;
                }
                handled = true;
            }
            else
            {
                if (ulen != 0u)
                {
                    memset(eng->rodata + roff, 0, ulen);
                }
                c->p = saved_p;
            }
        }
    }
    if (!handled)
    {
        const uint32_t before_ro = eng->rodata_used;
        uint32_t width = 1u;
        bool fresh = false;
        off = wf_ro_str_emit_cold(eng, &c->p, c->limit, bytes, &width, &fresh);
        if (fresh)
        {
            c->str_keep = c->str_keep || (c->str_e != 0u && c->str_e != before_ro);
            c->str_s = c->str_e != 0u ? c->str_s : before_ro;
            c->str_e = eng->rodata_used;
        }
        if (out_width != NULL)
        {
            *out_width = width;
        }
    }
    return off;
}

// The string literal at the cursor, with those next to it: an array in .rodata, as an lvalue. An unprefixed or u8 literal has char
// elements, u unsigned short, U unsigned int and L int.
BUSTER_WF_COLD
static WfCeVal wf_ce_string_cold(WfEngine* eng, WfCe* c)
{
    const uint32_t* const datas = eng->tile->data;
    const uint32_t saved_p = c->p;
    uint32_t bytes = 0u;
    uint32_t width = 1u;
    const uint32_t off = wf_ce_put_string_cold(eng, c, &bytes, &width);
    bool u32 = false;
    if (width == 4u)
    {
        for (uint32_t q = saved_p; q < c->p; q += 1u)
        {
            u32 = u32 || eng->src[datas[q] - 1u] == 'U';
        }
    }
    const uint32_t element = width == 4u ? wf_ty_scalar(2u, u32) : (width == 2u ? wf_ty_scalar(1u, true) : wf_ty_scalar(0u, false));
    const WfType array = wf_type_of_word(wf_make_array_type_cold(eng, element, bytes / width + 1u, wf_walk_type()));
    WfCeVal r = wf_ce_value(wf_const_object(BUSTER_WF_CE_SYM_RODATA, WF_BASE_STRING, (int64_t)off, array));
    r.lvalue = true;
    return r;
}

// Takes back the string literals that the reading put in .rodata when its value r is no address there: only their elements
// were read. The section's free tail must stay zero.
BUSTER_WF_COLD
static void wf_ce_drop_strings_cold(WfEngine* eng, const WfCe* c, const WfConst* r)
{
    const bool kept = !c->bad && c->want == 0u && wf_const_known(r) && r->kind == WF_CONST_ADDRESS && r->address.storage == WF_BASE_STRING;
    if (c->str_e != 0u && c->str_e == eng->rodata_used && !c->str_keep && !kept && !eng->failed)
    {
        wf_rodata_rewind(eng, c->str_s);
    }
}

// Binding strength of the binary operator k, 0 for a token that is none: C's precedence from the comma to `*`. An assignment and
// `?:` group from the right.
static inline uint32_t wf_ce_prec(uint8_t k)
{
    static const uint8_t prec[WF_TOK_PERCENT + 1] = {
        [WF_TOK_COMMA] = BUSTER_WF_CE_PREC_COMMA,
        [WF_TOK_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_ADD_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_SUB_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_MUL_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_DIV_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_MOD_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_AND_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_OR_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_XOR_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_SHL_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_SHR_ASSIGN] = BUSTER_WF_CE_PREC_ASSIGN,
        [WF_TOK_LOR] = 4u,
        [WF_TOK_LAND] = 5u,
        [WF_TOK_BITOR] = 6u,
        [WF_TOK_BITXOR] = 7u,
        [WF_TOK_AMP] = 8u,
        [WF_TOK_EQ] = 9u,
        [WF_TOK_NE] = 9u,
        [WF_TOK_LT] = 10u,
        [WF_TOK_LE] = 10u,
        [WF_TOK_GT] = 10u,
        [WF_TOK_GE] = 10u,
        [WF_TOK_SHL] = 11u,
        [WF_TOK_SHR] = 11u,
        [WF_TOK_PLUS] = 12u,
        [WF_TOK_MINUS] = 12u,
        [WF_TOK_STAR] = 13u,
        [WF_TOK_SLASH] = 13u,
        [WF_TOK_PERCENT] = 13u,
    };
    return k <= WF_TOK_PERCENT ? prec[k] : 0u;
}

// The prefix operator that the token k is where an operand should start, 0 if none.
static inline uint32_t wf_ce_prefix(uint8_t k)
{
    uint32_t op = 0u;
    op = k == WF_TOK_AMP ? WF_CE_ADDR : op;
    op = k == WF_TOK_STAR ? WF_CE_DEREF : op;
    op = k == WF_TOK_PLUS ? WF_CE_PLUS : op;
    op = k == WF_TOK_MINUS ? WF_CE_NEG : op;
    op = k == WF_TOK_BITNOT ? WF_CE_BNOT : op;
    op = k == WF_TOK_LNOT ? WF_CE_LNOT : op;
    op = k == WF_TOK_KW_REAL ? WF_CE_REAL : op;
    op = k == WF_TOK_KW_IMAG ? WF_CE_IMAG : op;
    op = k == WF_TOK_INC || k == WF_TOK_DEC ? WF_CE_STEP : op;
    return op;
}

// What x has after an assignment or a step: its type, and no value.
BUSTER_WF_COLD
static WfCeVal wf_ce_changed_cold(WfEngine* eng, WfCeVal x)
{
    const WfType type = wf_type_of_word(wf_ty_strip_atomic(wf_ty_promote_bitfield(x.c.type.word)));
    // A name's own type has the `const`, which the operand's hasn't; a member's or an element's isn't asked for here.
    const bool named = x.name != 0u && x.c.type.word == wf_val_type(eng->binds[x.name]);
    const bool constant = named && (wf_type_own_quals(eng, wf_ident_code(eng, x.name)) & BUSTER_WF_TYPE_CONST) != 0u;
    if ((!x.lvalue || x.is_fn || constant || wf_type_is_array(x.c.type)) && wf_checks_on(eng))
    {
        wf_fail_cold(eng, constant ? "a const object cannot be changed" : "the operand of an assignment, '++' or '--' is not an lvalue");
    }
    WfCeVal r = wf_ce_value(wf_const_unknown(type, x.lvalue ? WF_REASON_CHANGES : WF_REASON_NOT_LVALUE));
    r.is_fn = false;
    return r;
}

// Whether a constant took the address of the name ID for one that isn't null, or whether that isn't known.
BUSTER_WF_COLD
static bool wf_const_is_not_null_cold(const WfEngine* eng, uint32_t id)
{
    const uint32_t* const names = eng->constants->const_not_null;
    const uint32_t count = eng->const_not_null_count;
    bool found = count > BUSTER_WF_MAX_CONST_NOT_NULL;
    for (uint32_t i = 0u; i < count && !found; i += 1u)
    {
        found = names[i] == id;
    }
    return found;
}

// The address x is taken for one that isn't null, in a truth test or a comparison. The name that it is of can't be declared weak any
// more: it could be null then.
BUSTER_WF_COLD
static void wf_ce_not_null_cold(WfEngine* eng, const WfCe* c, const WfCeVal* x)
{
    const bool address = wf_const_known(&x->c) && x->c.kind == WF_CONST_ADDRESS && (x->c.address.storage == WF_BASE_STATIC || x->c.address.storage == WF_BASE_FUNCTION);
    if (address && x->linked && c->dead == 0u && !wf_const_is_not_null_cold(eng, x->name))
    {
        if (eng->const_not_null_count < BUSTER_WF_MAX_CONST_NOT_NULL)
        {
            eng->constants->const_not_null[eng->const_not_null_count] = x->name;
        }
        eng->const_not_null_count += 1u;
    }
}

// Refuses X where a scalar's truth is asked for (C17 6.5.3.3p1, 6.5.13p2, 6.5.14p2, 6.5.15p2), evaluated or not.
BUSTER_WF_COLD
static void wf_ce_check_truth_cold(WfEngine* eng, const WfConst* x)
{
    const uint32_t ty = wf_ce_known_type_cold(eng, x);
    const bool record = (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT; // a vector, too
    if ((record || wf_arith_void(ty)) && wf_checks_on(eng))
    {
        wf_fail_cold(eng, record ? "a struct or union value cannot be converted to a scalar type" : "a void expression cannot be used as a value");
    }
}

// Refuses an operator that doesn't take its operands' types (C17 6.5.3.3, 6.5.5 to 6.5.12). That is an error in an operand that isn't evaluated,
// too. A type that isn't known is void. B is A for a unary operator.
BUSTER_WF_COLD
static void wf_ce_check_types_cold(WfEngine* eng, uint8_t token, const WfConst* a, const WfConst* b)
{
    const bool unary = a == b;
    const bool typed = !wf_arith_void(a->type.word) && !wf_arith_void(b->type.word);
    const bool other = token == WF_TOK_LAND || token == WF_TOK_LOR || token == WF_TOK_LNOT || token == WF_TOK_COMMA || token == WF_TOK_KW_REAL || token == WF_TOK_KW_IMAG;
    if (typed && !other)
    {
        const bool complement = token == WF_TOK_BITNOT && wf_type_is_real(a->type) && !wf_ty_is_complex(eng, a->type.word);
        // To this check a complex type is a structure. Its operators are those of a floating one, but for `<` and the like.
        const uint32_t left = wf_ty_is_complex(eng, a->type.word) ? wf_ty_float(true) : wf_ty_strip_bitfield(a->type.word);
        const uint32_t right = wf_ty_is_complex(eng, b->type.word) ? wf_ty_float(true) : wf_ty_strip_bitfield(b->type.word);
        if (unary ? complement || wf_type_is_pointer(a->type) : wf_binop_operands_invalid_cold(eng, token, left, right))
        {
            wf_fail_cold(eng, "invalid operand to a unary operator");
        }
    }
}

// Applies the operator on top of the stack to its operands and pushes the result; ends the unevaluated operand it
// opened, if any.
BUSTER_WF_COLD
static void wf_ce_reduce_cold(WfEngine* eng, WfCe* c, WfCeStacks* s)
{
    s->osp -= 1u;
    const WfCeOp op = s->ops[s->osp];
    c->dead -= op.dead;
    WfCeVal r = wf_ce_value(wf_const_truth_value(false));
    if (op.kind == WF_CE_COLON)
    {
        // Both arms are read, for the type of the one that isn't selected counts.
        const WfCeVal f = wf_ce_rvalue_cold(eng, wf_ce_pop_val_cold(c, s));
        const WfCeVal t = wf_ce_rvalue_cold(eng, wf_ce_pop_val_cold(c, s));
        const WfCeVal cond = wf_ce_rvalue_cold(eng, wf_ce_pop_val_cold(c, s));
        wf_ce_not_null_cold(eng, c, &cond);
        wf_ce_check_truth_cold(eng, &cond.c);
        const WfCeVal taken = (op.arg & BUSTER_WF_CE_TAKEN) != 0u ? t : f;
        r = wf_ce_value(wf_const_select(eng, cond.c, t.c, f.c, (op.arg & BUSTER_WF_CE_ELVIS) != 0u));
        r.is_fn = taken.is_fn;
        r = wf_ce_from(r, &taken);
    }
    else if (op.kind == WF_CE_QUESTION || op.kind == WF_CE_GROUP || op.kind == WF_CE_BRACKET)
    {
        wf_ce_syntax_cold(c, WF_REASON_UNBALANCED);
    }
    else if (op.kind < WF_CE_GROUP && op.prec == BUSTER_WF_CE_PREC_ASSIGN)
    {
        (void)wf_ce_pop_val_cold(c, s);
        r = wf_ce_changed_cold(eng, wf_ce_pop_val_cold(c, s));
    }
    else if (op.kind < WF_CE_GROUP)
    {
        const WfCeVal b = wf_ce_rvalue_cold(eng, wf_ce_pop_val_cold(c, s));
        const WfCeVal a = wf_ce_rvalue_cold(eng, wf_ce_pop_val_cold(c, s));
        if (op.kind == WF_TOK_LAND || op.kind == WF_TOK_LOR || (op.kind >= WF_TOK_EQ && op.kind <= WF_TOK_GE))
        {
            wf_ce_not_null_cold(eng, c, &a);
            wf_ce_not_null_cold(eng, c, &b);
        }
        if (op.kind == WF_TOK_LAND || op.kind == WF_TOK_LOR)
        {
            wf_ce_check_truth_cold(eng, &a.c);
            wf_ce_check_truth_cold(eng, &b.c);
        }
        const bool vector = op.kind != WF_TOK_COMMA && (wf_ty_is_vector(eng, a.c.type.word) || wf_ty_is_vector(eng, b.c.type.word));
        if (!vector)
        {
            wf_ce_check_types_cold(eng, (uint8_t)op.kind, &a.c, &b.c);
        }
        r = wf_ce_value(vector ? wf_ce_vector_op_cold(eng, (uint8_t)op.kind, false, &a.c, &b.c) : wf_const_binary(eng, (uint8_t)op.kind, a.c, b.c));
        if (eng->const_init_constexpr && op.kind == WF_TOK_COMMA && c->dead == 0u)
        {
            r.c = wf_const_unknown(r.c.type, WF_REASON_OPERANDS);
        }
        r.is_fn = op.kind == WF_TOK_COMMA ? b.is_fn : wf_type_is_pointer(r.c.type) && (a.is_fn || b.is_fn);
        r = wf_ce_from(r, op.kind == WF_TOK_COMMA || a.name == 0u ? &b : &a);
    }
    else
    {
        const WfCeVal x = wf_ce_pop_val_cold(c, s);
        const uint32_t ty = wf_ty_strip_bitfield(x.c.type.word);
        if (op.kind == WF_CE_ADDR)
        {
            r = wf_ce_address_cold(eng, x);
        }
        else if (op.kind == WF_CE_DEREF)
        {
            r = wf_ce_target_cold(eng, wf_ce_rvalue_cold(eng, x), WF_REASON_NOT_POINTER);
        }
        else if (op.kind == WF_CE_CAST)
        {
            const WfCeVal from = wf_ce_rvalue_cold(eng, x);
            r = wf_ce_from(wf_ce_cast_cold(eng, from, op.arg), &from);
            if (wf_ty_is_bool(op.arg))
            {
                wf_ce_not_null_cold(eng, c, &from);
            }
        }
        else if (op.kind == WF_CE_STEP)
        {
            r = wf_ce_changed_cold(eng, x);
        }
        else if ((op.kind == WF_CE_REAL || op.kind == WF_CE_IMAG) && wf_ty_is_complex(eng, ty) && x.lvalue)
        {
            // A part of a complex object is an object.
            const uint32_t part = wf_complex_elem_ty(eng, ty);
            r = x;
            r.c = wf_const_member(x.c, op.kind == WF_CE_IMAG ? (int64_t)wf_type_byte_size(eng, part) : 0, wf_type_of_word(part));
        }
        else if (op.kind == WF_CE_REAL && x.lvalue && wf_type_is_arithmetic(eng, wf_type_of_word(ty)))
        {
            r = x;
        }
        else
        {
            static const uint8_t tokens[] = {
                [WF_CE_PLUS - WF_CE_PLUS] = WF_TOK_PLUS,
                [WF_CE_NEG - WF_CE_PLUS] = WF_TOK_MINUS,
                [WF_CE_BNOT - WF_CE_PLUS] = WF_TOK_BITNOT,
                [WF_CE_LNOT - WF_CE_PLUS] = WF_TOK_LNOT,
                [WF_CE_REAL - WF_CE_PLUS] = WF_TOK_KW_REAL,
                [WF_CE_IMAG - WF_CE_PLUS] = WF_TOK_KW_IMAG,
            };
            const WfCeVal from = wf_ce_rvalue_cold(eng, x);
            const uint8_t token = tokens[op.kind - WF_CE_PLUS];
            const bool vector = wf_ty_is_vector(eng, from.c.type.word);
            if (!vector)
            {
                wf_ce_check_types_cold(eng, token, &from.c, &from.c);
            }
            r = wf_ce_value(vector ? wf_ce_vector_op_cold(eng, token, true, &from.c, &from.c) : wf_const_unary(eng, token, from.c));
            if (op.kind == WF_CE_LNOT)
            {
                wf_ce_not_null_cold(eng, c, &from);
                wf_ce_check_truth_cold(eng, &from.c);
            }
        }
    }
    wf_ce_push_val_cold(c, s, r);
}

// Reduces every operator above the nearest marker whose precedence exceeds floor (a marker has 0).
BUSTER_WF_COLD
static void wf_ce_reduce_above_cold(WfEngine* eng, WfCe* c, WfCeStacks* s, uint32_t floor)
{
    // What stands between a `?` and its `:` is an expression of its own, a `,` or an assignment too.
    while (!c->bad && s->osp > 0u && s->ops[s->osp - 1u].prec > floor && s->ops[s->osp - 1u].kind != WF_CE_QUESTION)
    {
        wf_ce_reduce_cold(eng, c, s);
    }
}

// ---------------------------------------------------------------------------
// Builtins that fold
// ---------------------------------------------------------------------------

typedef enum WfCeBuiltin : uint8_t
{
    WF_CE_BUILTIN_NONE,
    // These read their operands in a way of their own.
    WF_CE_BUILTIN_CHOOSE,
    WF_CE_BUILTIN_TYPES,
    WF_CE_BUILTIN_CONSTANT_P,
    WF_CE_BUILTIN_NAN, // a string
    WF_CE_BUILTIN_INFINITY,
    // The others take values, converted to a parameter's type.
    WF_CE_BUILTIN_POPCOUNT,
    WF_CE_BUILTIN_PARITY,
    WF_CE_BUILTIN_CLZ,
    WF_CE_BUILTIN_CTZ,
    WF_CE_BUILTIN_FFS,
    WF_CE_BUILTIN_CLRSB,
    WF_CE_BUILTIN_ABS,
    WF_CE_BUILTIN_BSWAP,
    WF_CE_BUILTIN_ROTATE_LEFT,
    WF_CE_BUILTIN_ROTATE_RIGHT,
    WF_CE_BUILTIN_EXPECT,
    WF_CE_BUILTIN_STRLEN,
    WF_CE_BUILTIN_SIGNBIT,
    WF_CE_BUILTIN_FABS,
    WF_CE_BUILTIN_COPYSIGN,
    WF_CE_BUILTIN_COMPLEX, // of two values of one floating type, whatever that is
} WfCeBuiltin;

typedef struct WfCeBuiltinRow WfCeBuiltinRow;
struct WfCeBuiltinRow
{
    char name[20]; // behind __builtin_
    uint8_t builtin;
    uint8_t param;  // WfBuiltinType, of each operand
    uint8_t result; // WfBuiltinType
    uint8_t args;
};
_Static_assert(sizeof(WfCeBuiltinRow) == 24u, "a row without padding");

// What clang folds of the builtins that take numbers, with the types that they have for the lowering too (wf_named_builtins).
static const WfCeBuiltinRow wf_ce_builtins[] = {
    { "choose_expr", WF_CE_BUILTIN_CHOOSE, WF_BT_NONE, WF_BT_NONE, 3u },
    { "types_compatible_p", WF_CE_BUILTIN_TYPES, WF_BT_NONE, WF_BT_INT, 2u },
    { "constant_p", WF_CE_BUILTIN_CONSTANT_P, WF_BT_NONE, WF_BT_INT, 1u },
    { "nan", WF_CE_BUILTIN_NAN, WF_BT_NONE, WF_BT_DOUBLE, 1u },
    { "nanf", WF_CE_BUILTIN_NAN, WF_BT_NONE, WF_BT_FLOAT, 1u },
    { "nanl", WF_CE_BUILTIN_NAN, WF_BT_NONE, WF_BT_NONE, 1u }, // a result of WF_BT_NONE is a long double here
    { "infl", WF_CE_BUILTIN_INFINITY, WF_BT_NONE, WF_BT_NONE, 0u },
    { "huge_val", WF_CE_BUILTIN_INFINITY, WF_BT_NONE, WF_BT_DOUBLE, 0u },
    { "huge_valf", WF_CE_BUILTIN_INFINITY, WF_BT_NONE, WF_BT_FLOAT, 0u },
    { "huge_vall", WF_CE_BUILTIN_INFINITY, WF_BT_NONE, WF_BT_NONE, 0u },
    { "popcount", WF_CE_BUILTIN_POPCOUNT, WF_BT_UINT, WF_BT_INT, 1u },
    { "popcountl", WF_CE_BUILTIN_POPCOUNT, WF_BT_ULONG, WF_BT_INT, 1u },
    { "popcountll", WF_CE_BUILTIN_POPCOUNT, WF_BT_ULLONG, WF_BT_INT, 1u },
    { "parity", WF_CE_BUILTIN_PARITY, WF_BT_UINT, WF_BT_INT, 1u },
    { "parityl", WF_CE_BUILTIN_PARITY, WF_BT_ULONG, WF_BT_INT, 1u },
    { "parityll", WF_CE_BUILTIN_PARITY, WF_BT_ULLONG, WF_BT_INT, 1u },
    { "clzl", WF_CE_BUILTIN_CLZ, WF_BT_ULONG, WF_BT_INT, 1u },
    { "ctzl", WF_CE_BUILTIN_CTZ, WF_BT_ULONG, WF_BT_INT, 1u },
    { "ffs", WF_CE_BUILTIN_FFS, WF_BT_INT, WF_BT_INT, 1u },
    { "ffsl", WF_CE_BUILTIN_FFS, WF_BT_LONG, WF_BT_INT, 1u },
    { "ffsll", WF_CE_BUILTIN_FFS, WF_BT_LONG, WF_BT_INT, 1u },
    { "clrsb", WF_CE_BUILTIN_CLRSB, WF_BT_INT, WF_BT_INT, 1u },
    { "clrsbl", WF_CE_BUILTIN_CLRSB, WF_BT_LONG, WF_BT_INT, 1u },
    { "clrsbll", WF_CE_BUILTIN_CLRSB, WF_BT_LONG, WF_BT_INT, 1u },
    { "abs", WF_CE_BUILTIN_ABS, WF_BT_INT, WF_BT_INT, 1u },
    { "labs", WF_CE_BUILTIN_ABS, WF_BT_LONG, WF_BT_LONG, 1u },
    { "llabs", WF_CE_BUILTIN_ABS, WF_BT_LLONG, WF_BT_LLONG, 1u },
    { "fabs", WF_CE_BUILTIN_FABS, WF_BT_DOUBLE, WF_BT_DOUBLE, 1u },
    { "fabsf", WF_CE_BUILTIN_FABS, WF_BT_FLOAT, WF_BT_FLOAT, 1u },
    { "fabsl", WF_CE_BUILTIN_FABS, WF_BT_NONE, WF_BT_NONE, 1u },
    { "copysign", WF_CE_BUILTIN_COPYSIGN, WF_BT_DOUBLE, WF_BT_DOUBLE, 2u },
    { "copysignf", WF_CE_BUILTIN_COPYSIGN, WF_BT_FLOAT, WF_BT_FLOAT, 2u },
    { "copysignl", WF_CE_BUILTIN_COPYSIGN, WF_BT_NONE, WF_BT_NONE, 2u },
    { "complex", WF_CE_BUILTIN_COMPLEX, WF_BT_NONE, WF_BT_NONE, 2u },
    { "rotateleft32", WF_CE_BUILTIN_ROTATE_LEFT, WF_BT_UINT, WF_BT_UINT, 2u },
    { "rotateleft64", WF_CE_BUILTIN_ROTATE_LEFT, WF_BT_ULONG, WF_BT_ULONG, 2u },
    { "rotateright32", WF_CE_BUILTIN_ROTATE_RIGHT, WF_BT_UINT, WF_BT_UINT, 2u },
    { "rotateright64", WF_CE_BUILTIN_ROTATE_RIGHT, WF_BT_ULONG, WF_BT_ULONG, 2u },
    { "strlen", WF_CE_BUILTIN_STRLEN, WF_BT_NONE, WF_BT_ULONG, 1u },
};

// The same for those that have a keyword.
static const WfCeBuiltinRow* wf_ce_keyword_builtin(uint8_t k)
{
    static const WfCeBuiltinRow rows[] = {
        { "clz", WF_CE_BUILTIN_CLZ, WF_BT_UINT, WF_BT_INT, 1u },
        { "clzll", WF_CE_BUILTIN_CLZ, WF_BT_ULLONG, WF_BT_INT, 1u },
        { "ctz", WF_CE_BUILTIN_CTZ, WF_BT_UINT, WF_BT_INT, 1u },
        { "ctzll", WF_CE_BUILTIN_CTZ, WF_BT_ULLONG, WF_BT_INT, 1u },
        { "expect", WF_CE_BUILTIN_EXPECT, WF_BT_LONG, WF_BT_LONG, 2u },
        { "bswap16", WF_CE_BUILTIN_BSWAP, WF_BT_USHORT, WF_BT_USHORT, 1u },
        { "bswap32", WF_CE_BUILTIN_BSWAP, WF_BT_UINT, WF_BT_UINT, 1u },
        { "bswap64", WF_CE_BUILTIN_BSWAP, WF_BT_ULONG, WF_BT_ULONG, 1u },
        { "nanf", WF_CE_BUILTIN_NAN, WF_BT_NONE, WF_BT_FLOAT, 1u },
        { "inf", WF_CE_BUILTIN_INFINITY, WF_BT_NONE, WF_BT_DOUBLE, 0u },
        { "inff", WF_CE_BUILTIN_INFINITY, WF_BT_NONE, WF_BT_FLOAT, 0u },
        { "signbit", WF_CE_BUILTIN_SIGNBIT, WF_BT_DOUBLE, WF_BT_INT, 1u },
        { "signbitf", WF_CE_BUILTIN_SIGNBIT, WF_BT_FLOAT, WF_BT_INT, 1u },
        { "signbitl", WF_CE_BUILTIN_SIGNBIT, WF_BT_NONE, WF_BT_INT, 1u },
    };
    static const uint8_t keywords[] = {
        WF_TOK_KW_BUILTIN_CLZ, WF_TOK_KW_BUILTIN_CLZLL, WF_TOK_KW_BUILTIN_CTZ, WF_TOK_KW_BUILTIN_CTZLL, WF_TOK_KW_BUILTIN_EXPECT,
        WF_TOK_KW_BUILTIN_BSWAP16, WF_TOK_KW_BUILTIN_BSWAP32, WF_TOK_KW_BUILTIN_BSWAP64, WF_TOK_KW_BUILTIN_NANF, WF_TOK_KW_BUILTIN_INF,
        WF_TOK_KW_BUILTIN_INFF, WF_TOK_KW_BUILTIN_SIGNBIT, WF_TOK_KW_BUILTIN_SIGNBITF, WF_TOK_KW_BUILTIN_SIGNBITL,
    };
    _Static_assert(sizeof(rows) / sizeof(rows[0]) == sizeof(keywords), "a row for each keyword");
    const WfCeBuiltinRow* row = NULL;
    for (uint32_t i = 0u; i < sizeof(keywords) && row == NULL; i += 1u)
    {
        row = keywords[i] == k ? &rows[i] : NULL;
    }
    return row;
}

// The row of the builtin that the call at token p is one of, or NULL. A library function that has its declaration from its first use as a
// builtin (wf_library_builtin_bind_cold), be it by the evaluator of integers just before, is still one.
BUSTER_WF_COLD
static const WfCeBuiltinRow* wf_ce_builtin_at_cold(const WfEngine* eng, uint32_t p)
{
    const uint8_t k = eng->tile->kind[p];
    const uint32_t id = eng->tile->data[p];
    const WfCeBuiltinRow* row = NULL;
    if (k >= WF_TOK_KW_BUILTIN_VA_START && k <= WF_TOK_KW_LAST)
    {
        row = wf_ce_keyword_builtin(k);
    }
    else if (k == WF_TOK_IDENT && id != 0u && id <= eng->ident_count && (eng->binds[id] == 0u || wf_library_builtin_of(eng, id) != NULL))
    {
        const uint32_t len = eng->ident_str_len[id];
        const char* const name = (const char*)wf_ident_ptr(eng, id);
        const bool named = len > 10u && len - 10u < sizeof(row->name) && memcmp(name, "__builtin_", 10u) == 0;
        for (uint32_t i = 0u; i < sizeof(wf_ce_builtins) / sizeof(wf_ce_builtins[0]) && row == NULL && named; i += 1u)
        {
            const WfCeBuiltinRow* const each = &wf_ce_builtins[i];
            row = memcmp(each->name, name + 10u, len - 10u) == 0 && each->name[len - 10u] == '\0' ? each : NULL;
        }
    }
    return row;
}

// The type that TYPE names in a row: the target's `long double` for WF_BT_NONE.
static WfType wf_ce_builtin_type(WfEngine* eng, uint8_t type)
{
    return type == WF_BT_NONE ? wf_type_of_word(wf_ty_ldouble()) : wf_builtin_type_cold(eng, type);
}

// The length of the string that starts at the address c, or why it isn't known: it has to end inside its array.
BUSTER_WF_COLD
static WfConst wf_ce_strlen_cold(WfEngine* eng, WfConst c)
{
    const uint8_t facts = c.facts;
    const WfType size = BUSTER_WF_TARGET_SIZE_T;
    WfConst r = wf_const_lose(c, size, WF_REASON_OPERANDS);
    bool found = false;
    uint32_t length = 0u;
    const bool chars = wf_type_is_pointer(c.type) && wf_type_pointee_size(eng, c.type.word) == 1u;
    for (bool more = wf_const_known(&c) && c.kind == WF_CONST_ADDRESS && chars; more; length += more ? 1u : 0u)
    {
        WfCeVal element = wf_ce_target_cold(eng, wf_ce_value(wf_const_binary(eng, WF_TOK_PLUS, c, wf_const_integer(length, wf_type_int(WF_RANK_LONG, false)))), WF_REASON_NOT_POINTER);
        wf_ce_load_cold(eng, &element);
        found = wf_const_is_integer(&element.c) && element.c.integer == 0;
        more = wf_const_is_integer(&element.c) && !found;
    }
    if (found)
    {
        r = wf_const_builtin(length, size, facts);
    }
    return r;
}

// __builtin_complex(re, im), what `CMPLX` is (C17 7.3.9.3).
BUSTER_WF_COLD
static WfConst wf_ce_complex_cold(WfEngine* eng, const WfConst* re, const WfConst* im)
{
    const bool real = wf_type_is_real(re->type) && !wf_ty_is_complex(eng, re->type.word);
    WfConst r = wf_const_lose(wf_const_known(re) ? *im : *re, re->type, WF_REASON_OPERANDS);
    if (!real || re->type.word != im->type.word)
    {
        wf_fail_cold(eng, BUSTER_WF_COMPLEX_ERROR);
    }
    else
    {
        const WfType type = wf_type_of_word(wf_make_complex_type_cold(eng, re->type.word));
        r.type = type;
        if (wf_const_known(re) && re->kind == WF_CONST_FLOAT && wf_const_known(im) && im->kind == WF_CONST_FLOAT)
        {
            r = wf_const_real(re->real.re, type, false);
            r.real.im = im->real.re;
        }
    }
    return r;
}

// The value of a builtin for the operands a and b, which have their parameters' types; b is a again where there is one.
BUSTER_WF_COLD
static WfConst wf_ce_apply_cold(WfEngine* eng, const WfCeBuiltinRow* row, WfConst a, WfConst b)
{
    const WfType type = wf_ce_builtin_type(eng, row->result);
    const uint8_t facts = wf_facts_both(a.facts, b.facts);
    WfConst r = wf_const_lose(wf_const_known(&a) ? b : a, type, WF_REASON_OPERANDS);
    if (row->builtin == WF_CE_BUILTIN_STRLEN)
    {
        r = wf_ce_strlen_cold(eng, a);
    }
    else if (row->builtin == WF_CE_BUILTIN_COMPLEX)
    {
        r = wf_ce_complex_cold(eng, &a, &b);
    }
    else if (row->builtin == WF_CE_BUILTIN_SIGNBIT)
    {
        const bool known = wf_const_known(&a) && a.kind == WF_CONST_FLOAT;
        r = known ? wf_const_builtin(wf_real_sign(wf_type_real_format(a.type), a.real.re), type, facts) : r;
    }
    else if (row->builtin == WF_CE_BUILTIN_FABS || row->builtin == WF_CE_BUILTIN_COPYSIGN)
    {
        const WfRealFormat format = wf_type_real_format(type);
        if (wf_const_known(&a) && a.kind == WF_CONST_FLOAT && wf_const_known(&b) && b.kind == WF_CONST_FLOAT)
        {
            const bool negative = row->builtin == WF_CE_BUILTIN_COPYSIGN && wf_real_sign(format, b.real.re);
            r = wf_const_real(wf_real_sign(format, a.real.re) != negative ? wf_real_negate(format, a.real.re) : a.real.re, type, false);
        }
    }
    else if (wf_const_is_integer(&a) && wf_const_is_integer(&b))
    {
        const uint32_t bits = wf_type_int_bits(a.type);
        const uint64_t mask = _bzhi_u64(UINT64_MAX, bits);
        const uint64_t x = (uint64_t)a.integer & mask;
        const uint32_t count = (uint32_t)((uint64_t)b.integer & (bits - 1u));
        const uint64_t same = (uint64_t)(a.integer < 0 ? ~a.integer : a.integer); // a sign's copies are zeros
        // clz and ctz of 0, and the least value's abs, have none.
        const bool zeros = row->builtin == WF_CE_BUILTIN_CLZ || row->builtin == WF_CE_BUILTIN_CTZ;
        bool known = !(zeros && x == 0u) && !(row->builtin == WF_CE_BUILTIN_ABS && x == UINT64_C(1) << (bits - 1u));
        __int128 value = 0;
        switch ((WfCeBuiltin)row->builtin)
        {
            case WF_CE_BUILTIN_POPCOUNT: value = (__int128)_mm_popcnt_u64(x); break;
            case WF_CE_BUILTIN_PARITY: value = (__int128)(_mm_popcnt_u64(x) & 1); break;
            case WF_CE_BUILTIN_CLZ: value = (__int128)(_lzcnt_u64(x) - (64u - bits)); break;
            case WF_CE_BUILTIN_CTZ: value = (__int128)_tzcnt_u64(x); break;
            case WF_CE_BUILTIN_FFS: value = x != 0u ? (__int128)_tzcnt_u64(x) + 1 : 0; break;
            case WF_CE_BUILTIN_CLRSB: value = (__int128)(_lzcnt_u64(same) - (64u - bits)) - 1; break;
            case WF_CE_BUILTIN_ABS: value = a.integer < 0 ? -a.integer : a.integer; break;
            case WF_CE_BUILTIN_BSWAP: value = (__int128)(__builtin_bswap64(x) >> (64u - bits)); break;
            case WF_CE_BUILTIN_ROTATE_LEFT: value = (__int128)(x << count | (count != 0u ? x >> (bits - count) : 0u)); break;
            case WF_CE_BUILTIN_ROTATE_RIGHT: value = (__int128)(x >> count | (count != 0u ? x << (bits - count) : 0u)); break;
            case WF_CE_BUILTIN_EXPECT: value = a.integer; break;
            default: known = false; break;
        }
        r = known ? wf_const_builtin(value, type, facts) : wf_const_lose(a, type, WF_REASON_OPERANDS);
    }
    return r;
}

// __builtin_nan("..."), whose string is the payload as strtoull reads it: a quiet NaN.
BUSTER_WF_COLD
static WfConst wf_ce_nan_cold(WfEngine* eng, WfType type, uint32_t p, uint32_t limit)
{
    const uint32_t str_e = wf_kind_run_end(eng->tile->kind, p, limit, WF_TOK_STR);
    uint8_t text[64];
    uint32_t next = p;
    const uint32_t len = str_e > p && str_e == limit ? wf_unescape_adj_str_cold(eng, &next, str_e, text, (uint32_t)sizeof(text)) : (uint32_t)sizeof(text);
    const bool hex = len < sizeof(text) && len > 1u && text[0] == '0' && (text[1] | 0x20u) == 'x';
    const uint32_t base = hex ? 16u : (len < sizeof(text) && len > 0u && text[0] == '0' ? 8u : 10u);
    uint64_t payload = 0u;
    bool valid = len < sizeof(text);
    for (uint32_t i = hex ? 2u : 0u; i < len && valid; i += 1u)
    {
        const uint32_t c = text[i];
        const uint32_t digit = c - '0' <= 9u ? c - '0' : ((c | 0x20u) - 'a' <= 5u ? (c | 0x20u) - 'a' + 10u : 99u);
        valid = digit < base;
        payload = payload * base + digit;
    }
    const WfRealFormat format = wf_type_real_format(type);
    const uint32_t digits = wf_real_layouts[format].digits;
    const unsigned __int128 quiet = wf_real_bits(format, wf_real_constant(format, WF_SOFT_NAN, false));
    WfConst r = wf_const_real(wf_real_from_bits(format, quiet | _bzhi_u64(payload, digits - 2u)), type, false);
    return valid ? r : wf_const_lose(r, type, WF_REASON_OPERANDS);
}

// __builtin_types_compatible_p's two types, [p, end): 1 if they match, their own qualifiers aside. Nothing in them is evaluated.
BUSTER_WF_COLD
static WfConst wf_ce_types_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint32_t comma = wf_find_comma(eng->tile->kind, p, end);
    WfType a = wf_type_int(WF_RANK_INT, false);
    WfType b = a;
    uint32_t second = comma + 1u;
    const bool read = comma < end && wf_read_type_name_cold(eng, &p, comma, wf_walk_type(), &a) && p == comma &&
                      wf_read_type_name_cold(eng, &second, end, wf_walk_type(), &b) && second == end;
    const WfType type = wf_type_int(WF_RANK_INT, false);
    WfConst r = wf_const_unknown(type, WF_REASON_OPERANDS);
    if (read)
    {
        r = wf_const_integer(wf_type_compatible(eng, wf_type_plain(eng, a), wf_type_plain(eng, b)) ? 1 : 0, type);
    }
    return r;
}

// The primary expression at the cursor, an operand: a literal, an identifier, `&&label`, sizeof, _Alignof, __builtin_offsetof, a call.
BUSTER_WF_COLD
static WfCeVal wf_ce_primary_cold(WfEngine* eng, WfCe* c)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    WfCeVal x = wf_ce_value(wf_const_truth_value(false));
    const uint32_t p = c->p;
    const uint8_t k = p < c->limit ? kinds[p] : WF_TOK_EOF;
    const bool call = p + 1u < c->limit && kinds[p + 1u] == WF_TOK_LPAREN;
    if (k == WF_TOK_INT || k == WF_TOK_CHAR)
    {
        x.c = wf_const_integer((int32_t)datas[p], wf_type_int(WF_RANK_INT, false));
        c->p += 1u;
    }
    else if (k == WF_TOK_INT64)
    {
        x.c = wf_const_literal_integer(eng, datas[p]);
        c->p += 1u;
    }
    else if (k == WF_TOK_FLOAT)
    {
        x.c = wf_const_literal_real(eng, datas[p]);
        c->p += 1u;
    }
    else if (k == WF_TOK_PP_NUMBER)
    {
        WfReal im = wf_real_zero();
        uint32_t kind = 1u;
        c->p += 1u;
        if (wf_pp_number_data_is_imaginary(eng, datas[p]) && wf_cx_parse_imag_cold(eng, datas[p], &kind, &im))
        {
            x.c = wf_const_real(wf_real_zero(), wf_type_of_word(wf_make_complex_type_cold(eng, wf_cx_kind_ty(kind))), false);
            x.c.real.im = im;
        }
        else
        {
            wf_fail_pp_number_cold(eng, datas[p]);
        }
    }
    else if (k == WF_TOK_IDENT && call)
    {
        wf_check_unknown_builtin_cold(eng, datas[p]);
        c->p = wf_group_end(kinds, p + 1u, c->limit);
        x = wf_ce_opaque_cold(eng, p, c->p, WF_REASON_CALL);
    }
    else if (k == WF_TOK_IDENT)
    {
        x = wf_ce_name_cold(eng, c, datas[p]);
        c->p += 1u;
    }
    else if (k == WF_TOK_LAND && p + 1u < c->limit && kinds[p + 1u] == WF_TOK_IDENT)
    {
        x = wf_ce_label_cold(eng, c, datas[p + 1u]);
        c->p += 2u;
    }
    else if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF)
    {
        x.c = wf_const_integer((int64_t)wf_eval_sizeof_size_cold(eng, p, c->limit, k == WF_TOK_KW_ALIGNOF, &c->p), BUSTER_WF_TARGET_SIZE_T);
        x.c = eng->sizeof_vla == 0u ? x.c : wf_const_unknown(x.c.type, WF_REASON_VARIABLE_SIZE);
    }
    else if (k == WF_TOK_KW_BUILTIN_OFFSETOF)
    {
        x.c = wf_eval_offsetof_cold(eng, p, c->limit, &c->p);
    }
    else if (k == WF_TOK_STR)
    {
        x = wf_ce_string_cold(eng, c);
    }
    else if (k >= WF_TOK_KW_BUILTIN_VA_START && k <= WF_TOK_KW_LAST && call)
    {
        c->p = wf_group_end(kinds, p + 1u, c->limit);
        x = wf_ce_opaque_cold(eng, p, c->p, WF_REASON_CALL);
    }
    else
    {
        wf_ce_syntax_cold(c, WF_REASON_SYNTAX);
    }
    return x;
}

// Whether __builtin_constant_p says yes to the value c: a number, or the start of a string literal.
static bool wf_ce_is_constant(const WfConst* c)
{
    const bool address = c->kind == WF_CONST_ADDRESS;
    const bool string = address && c->address.storage == WF_BASE_STRING && c->address.designates && c->address.index == 0u;
    return wf_const_known(c) && (c->kind == WF_CONST_INT || c->kind == WF_CONST_FLOAT || string || (address && c->address.storage == WF_BASE_NONE));
}

BUSTER_WF_COLD static WfConst wf_ce_fold_cold(WfEngine* eng, uint32_t s, uint32_t e);

// Whether a compound literal's braces are among the tokens [P, END).
BUSTER_WF_COLD
static bool wf_ce_has_literal_cold(const uint8_t* kinds, uint32_t p, uint32_t end)
{
    bool found = false;
    for (uint32_t q = p + 1u; q < end && !found; q += 1u)
    {
        found = kinds[q] == WF_TOK_LBRACE && kinds[q - 1u] == WF_TOK_RPAREN;
    }
    return found;
}

// Whether the operand [FROM, END) of __builtin_constant_p, in which a compound literal stands, is constant. It is read by itself, as far as
// eight calls inside each other.
BUSTER_WF_COLD
static bool wf_ce_asks_apart_cold(WfEngine* eng, uint32_t from, uint32_t end)
{
    const WfFailure was = wf_failure_now(eng);
    bool constant = false;
    if (eng->const_asking < 8u)
    {
        eng->const_asking += 1u;
        const WfConst x = wf_ce_fold_cold(eng, from, end);
        eng->const_asking -= 1u;
        constant = eng->failed == was.failed && wf_ce_is_constant(&x);
        if (eng->local_scope_depth != 0u)
        {
            wf_failure_take_back(eng, was); // a literal of a function can have elements that aren't constant
        }
    }
    return constant;
}

// The value of a call of __builtin_constant_p whose operand is constant or not, and what the operand's tokens [FROM, END) say of a 0.
BUSTER_WF_COLD
static WfCeVal wf_ce_asked_cold(WfEngine* eng, const WfCe* c, bool constant, uint32_t from, uint32_t end)
{
    eng->const_undecided = eng->const_undecided || (!constant && c->dead == 0u && !wf_tokens_have_effect_cold(eng->tile->kind, from, end));
    return wf_ce_value(wf_const_asked(constant));
}

// Starts to read the call at the cursor of a builtin that folds: its value, or a frame for what has to be read first.
BUSTER_WF_COLD
static void wf_ce_call_builtin_cold(WfEngine* eng, WfCe* c, WfCeStacks* s, const WfCeBuiltinRow* row, bool* expect)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t from = c->p + 2u;
    const uint32_t next = wf_group_end(kinds, c->p + 1u, c->limit);
    const uint32_t end = next - 1u;
    const uint32_t args = kinds[end] == WF_TOK_RPAREN ? wf_count_args_cold(kinds, from, end) : UINT32_MAX;
    WfCeFrame frame = {
        .next = next,
        .kind = WF_CE_FRAME_ARG,
        .builtin = row->builtin,
    };
    const uint32_t to = wf_find_comma(kinds, from, end);
    frame.rest = to < end ? to + 1u : end;
    if (args != row->args && !(row->builtin == WF_CE_BUILTIN_INFINITY && args == 0u))
    {
        wf_fail_cold(eng, args < row->args ? "too few arguments to function call" : "too many arguments to function call");
        wf_ce_syntax_cold(c, WF_REASON_OPERANDS);
    }
    else if (row->builtin == WF_CE_BUILTIN_TYPES || row->builtin == WF_CE_BUILTIN_NAN || row->builtin == WF_CE_BUILTIN_INFINITY)
    {
        const WfType type = wf_ce_builtin_type(eng, row->result);
        const WfRealFormat format = wf_type_real_format(type);
        const WfConst value = row->builtin == WF_CE_BUILTIN_TYPES ? wf_ce_types_cold(eng, from, end)
                              : row->builtin == WF_CE_BUILTIN_NAN ? wf_ce_nan_cold(eng, type, from, end)
                                                                  : wf_const_real(wf_real_constant(format, WF_SOFT_INFINITE, false), type, false);
        c->operand = c->p;
        c->p = next;
        wf_ce_push_val_cold(c, s, wf_ce_value(value));
        *expect = false;
    }
    else if (row->builtin == WF_CE_BUILTIN_CONSTANT_P && wf_ce_has_literal_cold(kinds, from, end))
    {
        c->operand = c->p;
        c->p = next;
        wf_ce_push_val_cold(c, s, wf_ce_asked_cold(eng, c, wf_ce_asks_apart_cold(eng, from, end), from, end));
        *expect = false;
    }
    else
    {
        // __builtin_constant_p's operand is never evaluated.
        c->dead += row->builtin == WF_CE_BUILTIN_CONSTANT_P ? 1u : 0u;
        frame.kind = row->builtin == WF_CE_BUILTIN_CHOOSE ? WF_CE_FRAME_CHOOSE : WF_CE_FRAME_ARG;
        wf_ce_enter_cold(eng, c, s, frame, from, to);
    }
}

// The end of the innermost frame, whose expression has just been read and is on the stack: its value takes the place of the whole, or
// the next operand is read, and then *EXPECT is true.
BUSTER_WF_COLD
static void wf_ce_leave_cold(WfEngine* eng, WfCe* c, WfCeStacks* s, bool* expect)
{
    const uint8_t* const kinds = eng->tile->kind;
    s->fsp -= 1u;
    WfCeFrame frame = s->frames[s->fsp];
    const uint32_t start = c->operand;
    c->limit = frame.limit;
    c->p = frame.next;
    *expect = false;
    if (frame.kind == WF_CE_FRAME_BLOCK)
    {
        WfCeVal x = wf_ce_rvalue_cold(eng, wf_ce_pop_val_cold(c, s));
        x.c = wf_const_folded(x.c);
        wf_bind_pop_to(eng, frame.undo_mark);
        wf_tag_pop_to(eng, frame.tag_mark);
        wf_ce_push_val_cold(c, s, x);
    }
    else if (frame.kind == WF_CE_FRAME_CHOOSE)
    {
        const WfConst condition = wf_ce_rvalue_cold(eng, wf_ce_pop_val_cold(c, s)).c;
        const uint32_t end = frame.next - 1u;
        const uint32_t comma = wf_find_comma(kinds, frame.rest, end);
        if (wf_const_is_integer(&condition) && wf_facts_accepted(condition.facts) == WF_ANSWER_YES)
        {
            const bool first = condition.integer != 0;
            // The other operand isn't evaluated, but it is one: a name in it has to be declared.
            (void)wf_ce_opaque_cold(eng, first ? comma + 1u : frame.rest, first ? end : comma, WF_REASON_OPERANDS);
            c->p = start;
            frame.kind = WF_CE_FRAME_ARM;
            wf_ce_enter_cold(eng, c, s, frame, first ? frame.rest : comma + 1u, first ? comma : end);
            *expect = true;
        }
        else
        {
            wf_ce_syntax_cold(c, WF_REASON_CHOICE);
        }
    }
    else if (frame.kind == WF_CE_FRAME_ARG && frame.builtin == WF_CE_BUILTIN_CONSTANT_P)
    {
        const WfConst x = wf_ce_rvalue_cold(eng, wf_ce_pop_val_cold(c, s)).c;
        c->dead -= 1u;
        wf_ce_push_val_cold(c, s, wf_ce_asked_cold(eng, c, wf_ce_is_constant(&x), start + 2u, frame.next - 1u));
    }
    else if (frame.kind == WF_CE_FRAME_ARG)
    {
        const WfCeBuiltinRow* const row = wf_ce_builtin_at_cold(eng, start);
        WfCeVal x = wf_ce_rvalue_cold(eng, wf_ce_pop_val_cold(c, s));
        if (row->builtin == WF_CE_BUILTIN_SIGNBIT && !wf_type_is_real(x.c.type))
        {
            wf_fail_cold(eng, "floating point classification requires argument of floating point type");
        }
        x = row->builtin == WF_CE_BUILTIN_STRLEN || row->builtin == WF_CE_BUILTIN_COMPLEX ? x : wf_ce_cast_cold(eng, x, wf_ce_builtin_type(eng, row->param).word);
        frame.args += 1u;
        if (frame.args < row->args)
        {
            const uint32_t end = frame.next - 1u;
            const uint32_t from = frame.rest;
            const uint32_t to = wf_find_comma(kinds, from, end);
            frame.rest = to < end ? to + 1u : end;
            wf_ce_push_val_cold(c, s, x);
            c->p = start;
            wf_ce_enter_cold(eng, c, s, frame, from, to);
            *expect = true;
        }
        else
        {
            const WfConst first = row->args == 2u ? wf_ce_pop_val_cold(c, s).c : x.c;
            wf_ce_push_val_cold(c, s, wf_ce_value(wf_ce_apply_cold(eng, row, first, x.c)));
        }
    }
}

// The end of the group [open, ...) of tokens at the cursor, a `{`: behind its `}`.
static uint32_t wf_ce_braces_end(const WfEngine* eng, uint32_t open, uint32_t limit)
{
    return wf_group_end(eng->tile->kind, open, limit);
}

// The compound literal `(TY){` whose `{` is at LBRACE: an object that eng->const_lits says where to find, or one that the caller has to
// initialize first. In what isn't evaluated only its type counts.
BUSTER_WF_COLD
static void wf_ce_literal_cold(WfEngine* eng, WfCe* c, WfCeStacks* s, WfType type, uint32_t lbrace, bool* expect)
{
    const WfConstLit* const lits = eng->constants->const_lits;
    const WfConstLit* lit = NULL;
    for (uint32_t i = c->lits; i < eng->const_lit_count && lit == NULL; i += 1u)
    {
        lit = lits[i].lbrace == lbrace ? &lits[i] : NULL;
    }
    c->operand = c->p;
    if (lit != NULL)
    {
        // One in a function has automatic storage there (C17 6.5.2.5p5): its address is no constant.
        const WfBaseStorage storage = eng->local_scope_depth != 0u ? WF_BASE_AUTOMATIC : WF_BASE_STATIC;
        WfCeVal x = wf_ce_value(wf_const_object(BUSTER_WF_CE_SYM_DATA, storage, (int64_t)lit->off, wf_type_of_word(lit->ty)));
        x.lvalue = true;
        c->p = lit->after;
        wf_ce_push_val_cold(c, s, x);
        *expect = false;
    }
    else if (c->dead != 0u)
    {
        const uint32_t end = wf_ce_braces_end(eng, lbrace, c->limit);
        const WfCeVal x = wf_ce_opaque_cold(eng, c->p, end, WF_REASON_LITERAL);
        c->p = end;
        wf_ce_push_val_cold(c, s, x);
        *expect = false;
    }
    else
    {
        c->want = lbrace;
        c->want_type = type;
    }
}

// Whether the declaration [p, end) runs nothing but its initializers' own assignments: no call, step or other assignment.
BUSTER_WF_COLD
static bool wf_ce_only_declares_cold(const uint8_t* kinds, uint32_t p, uint32_t end)
{
    uint32_t depth = 0u;
    bool only = true;
    for (uint32_t q = p; q < end && only; q += 1u)
    {
        const uint8_t k = kinds[q];
        const uint8_t before = q > p ? kinds[q - 1u] : (uint8_t)WF_TOK_EOF;
        const bool call = k == WF_TOK_LPAREN && (before == WF_TOK_IDENT || before == WF_TOK_RPAREN || before == WF_TOK_RBRACKET);
        only = !call && k != WF_TOK_INC && k != WF_TOK_DEC && !(k > WF_TOK_ASSIGN && k <= WF_TOK_SHR_ASSIGN) && !(k == WF_TOK_ASSIGN && depth != 0u) &&
               !(k == WF_TOK_LBRACE && before == WF_TOK_LPAREN);
        depth += k == WF_TOK_LPAREN ? 1u : 0u;
        depth -= k == WF_TOK_RPAREN ? 1u : 0u;
    }
    return only;
}

// Whether the statements [p, end) of a statement expression only declare something, up to the expression that is its value.
BUSTER_WF_COLD
static bool wf_ce_block_folds_cold(const WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    end = wf_stmt_expr_value_end(kinds, p, end);
    bool folds = p < end && kinds[end - 1u] == WF_TOK_SEMI;
    while (p < end && folds)
    {
        const uint32_t next = wf_stmt_end_cold(kinds, p, end);
        const WfStmtKind kind = wf_stmt_kind_cold(eng, p, next);
        folds = next > p && (next >= end ? kind == WF_STMT_EXPRESSION : kind == WF_STMT_DECLARATION && wf_ce_only_declares_cold(kinds, p, next));
        p = next;
    }
    return folds;
}

// The statement expression `({ ...; e; })` at the cursor: the value of e, whose names the block declares. It is no constant
// expression, but both compilers fold one without effects, in a function.
BUSTER_WF_COLD
static void wf_ce_block_cold(WfEngine* eng, WfCe* c, WfCeStacks* s, bool* expect)
{
    const uint32_t next = wf_group_end(eng->tile->kind, c->p, c->limit);
    if (eng->local_scope_depth == 0u)
    {
        wf_fail_cold(eng, "statement expression not allowed at file scope");
        wf_ce_syntax_cold(c, WF_REASON_SYNTAX);
    }
    else if (next < c->p + 4u || !wf_ce_block_folds_cold(eng, c->p + 2u, next - 2u))
    {
        const WfCeVal x = wf_ce_opaque_cold(eng, c->p, next, WF_REASON_CHANGES);
        c->operand = c->p;
        c->p = next;
        wf_ce_push_val_cold(c, s, x);
        *expect = false;
    }
    else
    {
        WfCeFrame frame = {
            .next = next,
            .undo_mark = eng->undo_count,
            .tag_mark = eng->tag_undo_count,
            .kind = WF_CE_FRAME_BLOCK,
        };
        uint32_t to = 0u;
        const uint32_t from = wf_stmt_expr_open_cold(eng, c->p + 2u, next - 2u, &to);
        wf_ce_enter_cold(eng, c, s, frame, from, to);
    }
}

// An operand starts at the cursor, or a prefix operator.
BUSTER_WF_COLD
static void wf_ce_operand_cold(WfEngine* eng, WfCe* c, WfCeStacks* s, uint8_t k, bool* expect)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t prefix = wf_ce_prefix(k);
    const bool more = c->p + 1u < c->limit;
    if (k == WF_TOK_KW_EXTENSION)
    {
#if BUSTER_WF_ENABLE_TRACE
        wf_census_skip(eng, WF_CSKIP_EXTENSION_TOK, 1u);
#endif
        c->p += 1u;
    }
    else if (prefix != 0u)
    {
        wf_ce_push_op_cold(c, s, prefix, 0u, BUSTER_WF_CE_PREC_UNARY, false);
        c->p += 1u;
    }
    else if (k == WF_TOK_LPAREN && more && wf_can_start_type(eng, kinds[c->p + 1u], datas[c->p + 1u]))
    {
        WfType named = { 0 };
        const uint32_t next = wf_parse_type_name_cold(eng, c->p + 1u, c->limit, wf_walk_type(), &named);
        if (next == 0u)
        {
            // `(__extension__ 4)` starts as a type's name can.
            wf_ce_push_op_cold(c, s, WF_CE_GROUP, c->p, 0u, false);
            c->p += 1u;
        }
        else if (next < c->limit && kinds[next] == WF_TOK_LBRACE)
        {
            wf_check_half_float(eng, named.word);
            wf_ce_literal_cold(eng, c, s, named, next, expect);
        }
        else
        {
            wf_check_half_float(eng, named.word);
            c->p = next;
            wf_ce_push_op_cold(c, s, WF_CE_CAST, wf_const_cast_kept(eng, named), BUSTER_WF_CE_PREC_UNARY, false);
        }
    }
    else if (k == WF_TOK_LPAREN && more && kinds[c->p + 1u] == WF_TOK_LBRACE)
    {
        wf_ce_block_cold(eng, c, s, expect);
    }
    else if (k == WF_TOK_LPAREN)
    {
        wf_ce_push_op_cold(c, s, WF_CE_GROUP, c->p, 0u, false);
        c->p += 1u;
    }
    else if (k == WF_TOK_KW_GENERIC)
    {
        uint32_t from = 0u;
        uint32_t to = 0u;
        WfCeFrame frame = {
            .next = c->p,
            .kind = WF_CE_FRAME_ARM,
        };
        if (!eng->failed && wf_generic_const_pick_cold(eng, c->p, c->limit, &from, &to, &frame.next))
        {
            wf_ce_enter_cold(eng, c, s, frame, from, to);
        }
        else
        {
            wf_ce_syntax_cold(c, WF_REASON_GENERIC);
        }
    }
    else
    {
        const bool call = more && kinds[c->p + 1u] == WF_TOK_LPAREN;
        const WfCeBuiltinRow* const row = call ? wf_ce_builtin_at_cold(eng, c->p) : NULL;
        if (row != NULL)
        {
            wf_ce_call_builtin_cold(eng, c, s, row, expect);
        }
        else
        {
            c->operand = c->p;
            wf_ce_push_val_cold(c, s, wf_ce_primary_cold(eng, c));
            *expect = false;
        }
    }
}

// The `)` or `]` at the cursor, or the end of a frame: closes what the last marker opened. False if that isn't what it closes, and then the
// expression ends in front of it.
BUSTER_WF_COLD
static bool wf_ce_close_cold(WfEngine* eng, WfCe* c, WfCeStacks* s, bool bracket, bool frame_end, bool* expect)
{
    const uint32_t marker = bracket ? WF_CE_BRACKET : WF_CE_GROUP;
    uint32_t open = s->osp;
    while (open > 0u && s->ops[open - 1u].kind != WF_CE_GROUP && s->ops[open - 1u].kind != WF_CE_BRACKET)
    {
        open -= 1u;
    }
    const bool closes = open > 0u && s->ops[open - 1u].kind == marker && (!frame_end || open == s->frames[s->fsp - 1u].open);
    if (closes)
    {
        // `)` after `?` with no `:` reduces the `?` and fails as unbalanced.
        while (!c->bad && s->osp > open)
        {
            wf_ce_reduce_cold(eng, c, s);
        }
        s->osp = open - 1u;
        c->operand = s->ops[open - 1u].arg;
        if (frame_end)
        {
            wf_ce_leave_cold(eng, c, s, expect);
        }
        else
        {
            c->p += 1u;
        }
        if (bracket)
        {
            const WfCeVal idx = wf_ce_pop_val_cold(c, s);
            const WfCeVal base = wf_ce_pop_val_cold(c, s);
            const bool vector = wf_ty_is_vector(eng, base.c.type.word);
            wf_ce_push_val_cold(c, s, vector ? wf_ce_lane_at_cold(eng, base, wf_ce_rvalue_cold(eng, idx).c) : wf_ce_subscript_cold(eng, base, idx));
        }
    }
    return closes;
}

// The binary operator k at the cursor, whose precedence is PREC. Of `&&` and `||` the second operand isn't evaluated where the first
// one decides, or where that has no value itself.
BUSTER_WF_COLD
static void wf_ce_binary_cold(WfEngine* eng, WfCe* c, WfCeStacks* s, uint8_t k, uint32_t prec)
{
    wf_ce_reduce_above_cold(eng, c, s, prec == BUSTER_WF_CE_PREC_ASSIGN ? prec : prec - 1u);
    bool skip = false;
    if ((k == WF_TOK_LAND || k == WF_TOK_LOR) && s->vsp > 0u)
    {
        const WfCeVal left = wf_ce_rvalue_cold(eng, s->vals[s->vsp - 1u]);
        WfConstReason reason = WF_REASON_NONE;
        const bool is_true = wf_const_truth(eng, &left.c, &reason);
        skip = reason != WF_REASON_NONE || is_true == (k == WF_TOK_LOR);
    }
    wf_ce_push_op_cold(c, s, k, 0u, prec, skip);
    c->p += 1u;
}

// The `?` at the cursor, which GNU C's `c ?: b` has right before its `:`: `c ? c : b` (#6101).
BUSTER_WF_COLD
static void wf_ce_question_cold(WfEngine* eng, WfCe* c, WfCeStacks* s)
{
    wf_ce_reduce_above_cold(eng, c, s, BUSTER_WF_CE_PREC_TERN);
    const WfCeVal condition = s->vsp > 0u ? wf_ce_rvalue_cold(eng, s->vals[s->vsp - 1u]) : wf_ce_value(wf_const_truth_value(false));
    WfConstReason reason = WF_REASON_NONE;
    const bool take = wf_const_truth(eng, &condition.c, &reason);
    const bool elvis = c->p + 1u < c->limit && eng->tile->kind[c->p + 1u] == WF_TOK_COLON;
    if (elvis && s->vsp > 0u)
    {
        wf_ce_push_val_cold(c, s, s->vals[s->vsp - 1u]);
    }
    const uint32_t arg = (take ? BUSTER_WF_CE_TAKEN : 0u) | (elvis ? BUSTER_WF_CE_ELVIS : 0u);
    wf_ce_push_op_cold(c, s, elvis ? WF_CE_COLON : WF_CE_QUESTION, arg, BUSTER_WF_CE_PREC_TERN, elvis ? take : !take);
    c->p += elvis ? 2u : 1u;
}

// The `:` at the cursor; false if no `?` waits for it.
BUSTER_WF_COLD
static bool wf_ce_colon_cold(WfEngine* eng, WfCe* c, WfCeStacks* s)
{
    while (!c->bad && s->osp > 0u && s->ops[s->osp - 1u].kind != WF_CE_QUESTION && s->ops[s->osp - 1u].prec > 0u)
    {
        wf_ce_reduce_cold(eng, c, s);
    }
    const bool found = s->osp > 0u && s->ops[s->osp - 1u].kind == WF_CE_QUESTION;
    if (found)
    {
        WfCeOp* const question = &s->ops[s->osp - 1u];
        c->dead -= question->dead;
        question->kind = WF_CE_COLON;
        question->dead = (question->arg & BUSTER_WF_CE_TAKEN) != 0u ? 1u : 0u;
        c->dead += question->dead;
        c->p += 1u;
    }
    return found;
}

// Whether something is open that a comma can stand in: a group, or a `?` whose `:` is still to come.
static bool wf_ce_in_group(const WfCeStacks* s)
{
    bool found = false;
    for (uint32_t i = s->osp; i > 0u && !found; i -= 1u)
    {
        found = s->ops[i - 1u].kind == WF_CE_GROUP || s->ops[i - 1u].kind == WF_CE_BRACKET || s->ops[i - 1u].kind == WF_CE_QUESTION;
    }
    return found;
}

// The expression at the cursor, by operator precedence with explicit stacks (no recursion). Both arms of `?:` and both operands of
// `&&` and `||` are read and typed, but the one that the condition doesn't select isn't evaluated (C17 6.6p3): what has no value there
// does no harm. It ends in front of the first token that can't be part of it, as a comma outside parentheses.
BUSTER_WF_COLD
static WfCeVal wf_ce_expr_cold(WfEngine* eng, WfCe* c)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    WfCeStacks s;
    s.vsp = 0u;
    s.osp = 0u;
    s.fsp = 0u;
    bool expect = true;
    bool more = true;
    while (more && !c->bad && c->want == 0u)
    {
        // The end of a frame closes its marker, as the `)` would that it is read as if it had.
        const bool frame_end = s.fsp > 0u && !expect && c->p == c->limit;
        const uint8_t k = c->p < c->limit ? kinds[c->p] : (uint8_t)WF_TOK_EOF;
        const uint32_t prec = wf_ce_prec(k);
        if (expect)
        {
            wf_ce_operand_cold(eng, c, &s, k, &expect);
        }
        else if (frame_end || k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET)
        {
            more = wf_ce_close_cold(eng, c, &s, !frame_end && k == WF_TOK_RBRACKET, frame_end, &expect);
        }
        else if (k == WF_TOK_LBRACKET)
        {
            wf_ce_push_op_cold(c, &s, WF_CE_BRACKET, c->operand, 0u, false);
            c->p += 1u;
            expect = true;
        }
        else if (k == WF_TOK_LPAREN)
        {
            c->p = wf_group_end(kinds, c->p, c->limit);
            (void)wf_ce_pop_val_cold(c, &s);
            wf_ce_push_val_cold(c, &s, wf_ce_opaque_cold(eng, c->operand, c->p, WF_REASON_CALL));
        }
        else if ((k == WF_TOK_DOT || k == WF_TOK_ARROW) && c->p + 1u < c->limit && kinds[c->p + 1u] == WF_TOK_IDENT)
        {
            const WfCeVal x = wf_ce_pop_val_cold(c, &s);
            wf_ce_push_val_cold(c, &s, wf_ce_member_cold(eng, x, k == WF_TOK_ARROW, datas[c->p + 1u]));
            c->p += 2u;
        }
        else if (k == WF_TOK_INC || k == WF_TOK_DEC)
        {
            wf_ce_push_val_cold(c, &s, wf_ce_changed_cold(eng, wf_ce_pop_val_cold(c, &s)));
            c->p += 1u;
        }
        else if (prec > BUSTER_WF_CE_PREC_COMMA || (prec != 0u && wf_ce_in_group(&s)))
        {
            wf_ce_binary_cold(eng, c, &s, k, prec);
            expect = true;
        }
        else if (k == WF_TOK_QUESTION)
        {
            wf_ce_question_cold(eng, c, &s);
            expect = true;
        }
        else if (k == WF_TOK_COLON)
        {
            more = wf_ce_colon_cold(eng, c, &s);
            expect = more;
        }
        else
        {
            more = false;
        }
    }
    if (expect && !c->bad && c->want == 0u)
    {
        wf_ce_syntax_cold(c, WF_REASON_INCOMPLETE);
    }
    while (c->want == 0u && !c->bad && s.osp > 0u && s.ops[s.osp - 1u].prec > 0u)
    {
        wf_ce_reduce_cold(eng, c, &s);
    }
    if (!c->bad && c->want == 0u && (s.osp != 0u || s.vsp != 1u))
    {
        wf_ce_syntax_cold(c, WF_REASON_UNBALANCED);
    }
    for (uint32_t i = s.fsp; i > 0u; i -= 1u)
    {
        // The names of a block whose value wasn't read to its end.
        if (s.frames[i - 1u].kind == WF_CE_FRAME_BLOCK)
        {
            wf_bind_pop_to(eng, s.frames[i - 1u].undo_mark);
            wf_tag_pop_to(eng, s.frames[i - 1u].tag_mark);
        }
    }
    return s.vsp > 0u && !c->bad && c->want == 0u ? s.vals[s.vsp - 1u] : wf_ce_value(wf_const_truth_value(false));
}

// ---------------------------------------------------------------------------
// Static initializers
// ---------------------------------------------------------------------------

// Whether TY can hold an address: a pointer, or an integer as wide.
static inline bool wf_ty_holds_address(uint32_t ty)
{
    return (ty & BUSTER_WF_TY_PTR_MASK) != 0u ||
           ((ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_I128 | BUSTER_WF_TY_BITFIELD)) == 0u &&
            (ty & BUSTER_WF_TY_SIZE_MASK) == 3u);
}

// Notes that the address at data_off doesn't lie in the subobject that its symbol and offset would say: behind an array of ELEMENTS, or in none.
BUSTER_WF_COLD
static void wf_note_const_leaf_cold(WfEngine* eng, uint32_t data_off, uint32_t elements)
{
    if (eng->const_leaf_count < BUSTER_WF_MAX_CONST_LEAVES)
    {
        eng->constants->const_leaves[eng->const_leaf_count] = (WfConstLeaf){
            .off = data_off,
            .elements = elements,
        };
        eng->const_leaf_count += 1u;
    }
}

// Copies the structure or vector C to the object of type TY at data_off, with its relocations.
BUSTER_WF_COLD
static void wf_ce_store_bytes_cold(WfEngine* eng, uint32_t data_off, uint32_t ty, const WfConst* c)
{
    const uint32_t size = wf_type_byte_size(eng, ty);
    WfCePlace at;
    if (!wf_const_same_target(eng, c->type, wf_type_of_word(ty)) || !wf_ce_find_value_cold(eng, &c->address, &at))
    {
        wf_fail_cold(eng, wf_ty_is_vector(eng, ty) || wf_ty_is_vector(eng, c->type.word) ? BUSTER_WF_VEC_CAST_ERROR : "an initializer of an incompatible structure type");
    }
    else if ((uint64_t)data_off + size > eng->data_cap)
    {
        wf_fail_cold(eng, "data section capacity exceeded");
    }
    else
    {
        const uint32_t from = at.base + (uint32_t)c->address.offset;
        bool label = false;
        memmove(eng->data_sec + data_off, at.bytes + from, size);
        for (uint32_t i = 0u; i < at.reloc_count && !eng->failed; i += 1u)
        {
            // Not from at.relocs: that table can move when it grows.
            const bool own = at.in_data && !wf_tls_init_active(eng);
            const WfObjReloc r = own ? eng->data_relocs[i] : at.relocs[i];
            if (r.offset - from < size)
            {
                uint32_t elements = 0u;
                if (wf_ce_leaf_cold(eng, &at, r.type, r.offset, &elements) != WF_CE_LEAF_PLAIN)
                {
                    wf_note_const_leaf_cold(eng, data_off + (r.offset - from), elements);
                }
                wf_ce_add_reloc_cold(eng, data_off + (r.offset - from), r.sym_idx, r.addend);
            }
        }
        for (uint32_t i = 0u; i < eng->label_data_fixup_count && at.in_data; i += 1u)
        {
            label = label || (!eng->label_data_fixups[i].is_tls && eng->label_data_fixups[i].data_off - from < size);
        }
        if (label)
        {
            wf_fail_cold(eng, "initializer element is not a compile-time constant: a structure with a label's address");
        }
        else if (eng->init_keeps_notes || eng->const_init_constexpr)
        {
            // Preserve active union member notes when copying a constexpr/const aggregate into another one.
            if (at.in_data && eng->init_notes != NULL)
            {
                const uint32_t existing = eng->init_note_count;
                for (uint32_t i = 0u; i < existing; i += 1u)
                {
                    const WfInitNote n = eng->init_notes->at[i];
                    if (n.fi != 0u && (uint32_t)n.base - from < size)
                    {
                        wf_init_note(eng, (int32_t)(data_off + ((uint32_t)n.base - from)), n.sid, n.fi);
                    }
                }
            }
            else if (!at.in_data)
            {
                for (uint32_t i = 0u; i < at.note_count; i += 1u)
                {
                    const WfInitNote n = at.notes[i];
                    if (n.fi != 0u && (uint32_t)n.base - from < size)
                    {
                        wf_init_note(eng, (int32_t)(data_off + ((uint32_t)n.base - from)), n.sid, n.fi);
                    }
                }
            }
        }
    }
}

// Stores the constant C in the object of type TY at data_off: its bytes, a 64-bit relocation for an address, or what a label
// needs. One that the object can't hold fails the unit.
BUSTER_WF_COLD
static void wf_ce_store_cold(WfEngine* eng, uint32_t data_off, uint32_t ty, const WfConst* c)
{
    const bool address = c->kind == WF_CONST_ADDRESS && c->address.storage != WF_BASE_NONE;
    if (c->kind == WF_CONST_BYTES)
    {
        wf_ce_store_bytes_cold(eng, data_off, ty, c);
    }
    else if (c->kind == WF_CONST_LABEL_DIFFERENCE && wf_type_is_real(wf_type_of_word(wf_ty_strip_atomic(ty))))
    {
        wf_fail_cold(eng, "initializer element is not a compile-time constant: a difference of two label addresses in a floating object");
    }
    else if (c->kind == WF_CONST_LABEL_DIFFERENCE)
    {
        wf_store_label_value_cold(eng, data_off, wf_ty_strip_atomic(ty), c);
    }
    else if (!address || wf_ty_is_bool(ty))
    {
        wf_store_global_const_cold(eng, data_off, ty, *c);
    }
    else if (c->address.storage == WF_BASE_LABEL && wf_type_is_arithmetic(eng, wf_type_of_word(ty)) && !wf_type_is_int(wf_type_of_word(ty)))
    {
        wf_fail_cold(eng, "initializer element is not a compile-time constant: a label address in a floating object");
    }
    else if (c->address.storage == WF_BASE_AUTOMATIC)
    {
        wf_fail_cold(eng, wf_const_reason_text(WF_REASON_AUTOMATIC));
    }
    else if (!wf_ty_holds_address(ty))
    {
        wf_fail_cold(eng, "initializer element is not a compile-time constant: an address stored in an object narrower than a pointer");
    }
    else if (c->address.offset < INT32_MIN || c->address.offset > INT32_MAX)
    {
        wf_fail_cold(eng, "initializer element is not a compile-time constant: an address offset outside 32 bits");
    }
    else if (c->address.storage == WF_BASE_LABEL)
    {
        wf_store_label_value_cold(eng, data_off, ty, c);
    }
    else
    {
        if ((c->address.storage == WF_BASE_STATIC || c->address.storage == WF_BASE_WEAK) && (!c->address.designates || c->address.hidden || c->address.index == c->address.elements) && !wf_tls_init_active(eng))
        {
            wf_note_const_leaf_cold(eng, data_off, c->address.designates && !c->address.hidden ? c->address.elements : 0u);
        }
        wf_ce_add_reloc_cold(eng, data_off, c->address.base, (int32_t)c->address.offset);
    }
}

// Reserves the compound literal of type TY whose `{` is at LBRACE in .data, zeroed before its own initializer runs, and notes it in
// const_lits (#5443).
BUSTER_WF_PRESERVE_COLD_OZ
static void wf_begin_global_lit_cold(WfEngine* eng, WfType type, uint32_t lbrace, uint32_t limit, WfGlobalLit* lit)
{
    uint32_t ty = type.word;
    const uint32_t arr = (ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_arr_id(ty) : 0u;
    if (arr != 0u && eng->arr_info[arr].elem_count == 0u)
    {
        const uint32_t element = eng->arr_info[arr].elem_type;
        ty = wf_make_array_type_cold(eng, element, wf_count_unsized_elems_cold(eng, element, lbrace, limit), wf_walk_type());
    }
    if (BUSTER_UNLIKELY(wf_ty_varies_cold(eng, ty, true)))
    {
        wf_fail_cold(eng, "a compound literal of variable length");
    }
    const uint32_t size = wf_type_byte_size(eng, ty);
    const bool in_tls = wf_tls_init_active(eng);
    if (BUSTER_UNLIKELY(in_tls))
    {
        wf_tls_init_swap_cold(eng); // back in wf_end_global_lit_cold
    }
    if (eng->const_lit_count < BUSTER_WF_MAX_CONST_LITS)
    {
        WfConstLit* const note = &eng->constants->const_lits[eng->const_lit_count];
        *note = (WfConstLit){
            .lbrace = lbrace,
            .ty = ty,
            .code = type.code,
            .data_used = eng->data_used,
            .data_align = eng->data_align,
            .rodata_used = eng->rodata_used,
            .relocs = eng->data_reloc_count,
            .reloc_max = eng->data_reloc_max_off,
            .labels = eng->label_data_fixup_count,
        };
        note->off = wf_obj_offset(eng, eng->data_used, ty, 0u, &eng->data_align);
        *lit = (WfGlobalLit){
            .aoff = note->off,
            .cty = ty,
            .number = eng->const_lit_count,
            .outer_reloc_max = eng->data_reloc_max_off,
            .in_tls = in_tls,
        };
        eng->const_lit_count += 1u;
        if ((uint64_t)note->off + size > eng->data_cap)
        {
            wf_fail_cold(eng, "data section capacity exceeded");
        }
        else if (size > 0u)
        {
            memset(eng->data_sec + note->off, 0, size);
        }
        eng->data_used = note->off + size;
    }
    else
    {
        wf_fail_cold(eng, "too many compound literals in a constant expression");
    }
    // Only a later element of the same object replaces a relocation, and the literal has none yet, so none of its
    // relocations searches the table for an earlier one at its offset (#6179).
    eng->data_reloc_max_off = 0u;
}

// The literal LIT has been initialized, WRITTEN bytes of it, up to the token AFTER.
BUSTER_WF_PRESERVE_COLD_OZ
static void wf_end_global_lit_cold(WfEngine* eng, const WfGlobalLit* lit, uint32_t written, uint32_t after)
{
    if (lit->aoff + written > eng->data_used)
    {
        eng->data_used = lit->aoff + written;
    }
    eng->data_reloc_max_off = lit->outer_reloc_max;
    if (BUSTER_UNLIKELY(lit->in_tls))
    {
        wf_tls_init_swap_cold(eng);
    }
    eng->constants->const_lits[lit->number].after = after;
}

// Takes back the literals of an expression, const_lits from FIRST on, whose value C was only read from them: nothing points to one. C has
// been stored already, and what that added to the relocations from STORED on stays.
BUSTER_WF_COLD
static void wf_ce_drop_literals_cold(WfEngine* eng, uint32_t first, const WfConst* c, uint32_t stored)
{
    const bool address = c->kind == WF_CONST_ADDRESS;
    const bool kept = address && c->address.base == BUSTER_WF_CE_SYM_DATA && c->address.storage == WF_BASE_STATIC;
    if (first < eng->const_lit_count && !kept && !eng->failed)
    {
        const WfConstLit note = eng->constants->const_lits[first];
        const bool in_tls = wf_tls_init_active(eng);
        if (BUSTER_UNLIKELY(in_tls))
        {
            wf_tls_init_swap_cold(eng); // whose relocations are of another table
        }
        const uint32_t end = eng->data_reloc_count;
        bool names_literal = c->kind == WF_CONST_BYTES; // unless none of a structure's pointers does
        for (uint32_t i = in_tls ? end : stored; i < end && c->kind == WF_CONST_BYTES; i += 1u)
        {
            names_literal = i == stored ? false : names_literal;
            names_literal = names_literal || eng->data_relocs[i].sym_idx == BUSTER_WF_CE_SYM_DATA || eng->data_relocs[i].sym_idx == BUSTER_WF_CE_SYM_RODATA;
        }
        names_literal = names_literal && (in_tls || stored < end);
        if (!names_literal)
        {
            memset(eng->data_sec + note.data_used, 0, eng->data_used - note.data_used);
            eng->data_used = note.data_used;
            eng->data_align = note.data_align;
            eng->data_reloc_count = note.relocs;
            wf_data_reloc_index_cut(eng);
            eng->data_reloc_max_off = note.reloc_max;
            eng->label_data_fixup_count = note.labels;
            while (eng->const_leaf_count > 0u && eng->constants->const_leaves[eng->const_leaf_count - 1u].off >= note.data_used)
            {
                eng->const_leaf_count -= 1u;
            }
            for (uint32_t i = in_tls ? end : stored; i < end && !eng->failed; i += 1u)
            {
                // Each goes to a place in front of the one that it is read from, or to that one.
                const WfObjReloc r = eng->data_relocs[i];
                (void)wf_add_data_reloc_cold(eng, r.offset, r.sym_idx, r.addend, r.type);
            }
            if (!(address && c->address.storage == WF_BASE_STRING))
            {
                wf_rodata_rewind(eng, note.rodata_used);
            }
        }
        if (BUSTER_UNLIKELY(in_tls))
        {
            wf_tls_init_swap_cold(eng);
        }
    }
    eng->const_lit_count = first;
}

// The string literal, in parentheses and behind casts or `&`, that is the whole initializer [p, ...) of a pointer: its first piece, and
// in *END the token behind it all; 0 if something else stands there. Most initializers in tables are this.
BUSTER_WF_COLD
static uint32_t wf_ce_lone_string_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* end)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t open = 0u;
    bool prefix = true;
    while (prefix && p < limit)
    {
        const bool paren = kinds[p] == WF_TOK_LPAREN;
        // `(T *)"..."`, which needs no reading of the type.
        const bool cast = paren && p + 4u < limit && kinds[p + 1u] == WF_TOK_IDENT && kinds[p + 2u] == WF_TOK_STAR && kinds[p + 3u] == WF_TOK_RPAREN &&
                          kinds[p + 4u] == WF_TOK_STR && wf_bind_sym_kind(eng->binds[datas[p + 1u]]) == WF_SYM_TYPEDEF;
        WfType named = { 0 };
        const uint32_t next = cast ? p + 4u : (paren && p + 1u < limit && wf_can_start_type(eng, kinds[p + 1u], datas[p + 1u]) ? wf_parse_type_name_cold(eng, p + 1u, limit, wf_walk_type(), &named) : 0u);
        prefix = paren || kinds[p] == WF_TOK_KW_EXTENSION;
        open += paren && next == 0u ? 1u : 0u;
        p = next != 0u ? next : p + (prefix ? 1u : 0u);
    }
    p += p + 1u < limit && kinds[p] == WF_TOK_AMP && kinds[p + 1u] == WF_TOK_STR ? 1u : 0u;
    uint32_t q = p < limit ? wf_kind_run_end(kinds, p, limit, WF_TOK_STR) : p;
    const bool found = q > p;
    while (found && open > 0u && q < limit && kinds[q] == WF_TOK_RPAREN)
    {
        open -= 1u;
        q += 1u;
    }
    *end = q;
    return found && open == 0u && wf_init_value_ends(kinds, q, limit) ? p : 0u;
}

// What the evaluator of integers says of the constant at P. *TYPED: it met no name that isn't constant, whose type it takes for int, and no
// floating constant and no cast to anything but an integer, which some operators don't take. Then the value has the right type, and nothing in it has to be refused. One
// expression can be read inside another, whose own mark then stays.
BUSTER_WF_COLD
static WfConst wf_const_by_integers_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next, bool* typed)
{
    const bool outer = eng->const_unsure;
    eng->const_unsure = false;
    const WfConst c = wf_eval_const_expr_named_cold(eng, p, limit, out_next);
    *typed = !eng->const_unsure;
    eng->const_unsure = outer;
    return c;
}

// Whether the initializer at the cursor of an object of the integer type TY is an integer to the evaluator of integers, which then has its
// value and goes behind it. It reads the sums of casts and enumerators that tables have in a fraction of the time.
BUSTER_WF_COLD
static bool wf_ce_is_integer_cold(WfEngine* eng, WfCe* c, uint32_t ty, WfConst* out)
{
    const uint8_t first = c->p < c->limit ? eng->tile->kind[c->p] : (uint8_t)WF_TOK_EOF;
    const bool number = first == WF_TOK_INT || first == WF_TOK_INT64 || first == WF_TOK_CHAR || first == WF_TOK_MINUS || first == WF_TOK_BITNOT;
    const bool integer = (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == 0u && !wf_ty_is_ldouble(ty);
    bool taken = false;
    if (integer && (number || first == WF_TOK_LPAREN || first == WF_TOK_IDENT))
    {
        const WfFailure was = wf_failure_now(eng);
        const WfNames names = wf_names_now(eng);
        uint32_t next = c->p;
        bool typed = false;
        const WfConst value = wf_const_by_integers_cold(eng, c->p, c->limit, &next, &typed);
        taken = wf_const_is_integer(&value) && typed && eng->failed == was.failed && wf_init_value_ends(eng->tile->kind, next, c->limit);
        if (taken)
        {
            *out = value;
            c->p = next;
        }
        else
        {
            wf_failure_take_back(eng, was);
            wf_names_take_back(eng, names);
        }
    }
    return taken;
}

// ---------------------------------------------------------------------------
// C23 constexpr validation and non-recursive constant lookup (#6771)
// ---------------------------------------------------------------------------

// Whether T itself (at its own top level, not through a pointer) is _Atomic-qualified.
static inline bool wf_constexpr_own_atomic(const WfEngine* eng, WfType t)
{
    bool atomic = wf_ty_is_atomic(t.word) || wf_ty_is_atomic_pointer(t.word) || wf_ty_is_atomic_record(eng, t.word);
    if (!atomic && (t.code & BUSTER_WF_TYPE_ROW) != 0u)
    {
        const WfTypeRowKind kind = wf_type_kind(eng, t);
        if (kind == WF_ROW_ATOMIC)
        {
            atomic = true;
        }
        else if (kind == WF_ROW_QUALIFIED)
        {
            const WfType inner = wf_type_row_part(eng, wf_type_row_of(eng, t.code));
            atomic = wf_type_kind(eng, inner) == WF_ROW_ATOMIC;
        }
    }
    return atomic;
}

// Checks ISO C23 6.7.2p4-5 type restrictions for a constexpr object iteratively (no recursion):
// forbids _Atomic, volatile, restrict (at top level or inside arrays/structs/unions, stopping at pointers),
// variably modified types, void/function types, zero-length arrays, and incomplete types.
BUSTER_WF_COLD
static bool wf_constexpr_type_check_cold(WfEngine* eng, WfType t, bool allow_unsized_top)
{
    WfType work[64];
    uint32_t top = 0u;
    work[top++] = t;
    bool top_item = true;
    const char* err = wf_ty_varies_cold(eng, t.word, false) ? "a constexpr object cannot have a variably modified type" : NULL;
    while (top > 0u && err == NULL && !eng->failed)
    {
        WfType cur = work[--top];
        bool unsized_ok = top_item && allow_unsized_top;
        top_item = false;
        while (wf_type_is_array(cur) && err == NULL)
        {
            const uint32_t aq = wf_type_own_quals(eng, cur.code);
            const uint32_t aid = wf_ty_arr_id(cur.word);
            const uint32_t cnt = aid != 0u && aid <= eng->arr_count ? eng->arr_info[aid].elem_count : 0u;
            if ((aq & (BUSTER_WF_TYPE_VOLATILE | BUSTER_WF_TYPE_RESTRICT)) != 0u || wf_constexpr_own_atomic(eng, cur))
            {
                err = "a constexpr object cannot have volatile, restrict, or _Atomic qualification";
            }
            else if (wf_ty_is_vla(eng, cur.word))
            {
                err = "a constexpr object cannot have a variably modified type";
            }
            else if (!unsized_ok && (!wf_type_array_is_counted(eng, cur) || cnt == 0u || cnt == BUSTER_WF_COUNT_NONE))
            {
                err = "a constexpr object cannot have an incomplete or zero-length array type";
            }
            else
            {
                unsized_ok = false;
                cur = wf_type_element(eng, cur);
            }
        }
        if (err != NULL)
        {
            break;
        }
        const uint32_t q = wf_type_own_quals(eng, cur.code);
        if ((q & (BUSTER_WF_TYPE_VOLATILE | BUSTER_WF_TYPE_RESTRICT)) != 0u)
        {
            err = "a constexpr object cannot have volatile or restrict qualification";
        }
        else if (wf_constexpr_own_atomic(eng, cur))
        {
            err = "a constexpr object cannot have an _Atomic type";
        }
        else if ((cur.word & (BUSTER_WF_TY_COMPLEX_ARR | BUSTER_WF_TY_ARRAY)) != 0u && wf_ty_varies_cold(eng, cur.word, false))
        {
            err = "a constexpr object cannot have a variably modified type";
        }
        else if ((cur.word & BUSTER_WF_TY_PTR_MASK) != 0u)
        {
            // Pointer itself passed own-qualifier/atomic/VMT checks; pointee qualifiers are allowed (C23 6.7.2p5).
        }
        else if ((cur.word & BUSTER_WF_TY_VOID) != 0u)
        {
            err = "a constexpr object cannot have void or function type";
        }
        else if ((cur.word & BUSTER_WF_TY_STRUCT) != 0u && !wf_ty_is_complex(eng, cur.word) && !wf_ty_is_vector(eng, cur.word))
        {
            const uint32_t sid = (cur.word & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            if (sid != 0u && sid <= eng->struct_count)
            {
                wf_ensure_struct_parsed(eng, sid);
            }
            if (!wf_type_complete(eng, cur))
            {
                err = "a constexpr object cannot have an incomplete struct or union type";
            }
            else if (sid != 0u && sid <= eng->struct_count)
            {
                for (uint32_t fi = eng->structs[sid].first_field; fi != 0u && err == NULL; fi = eng->struct_fields[fi].next_field)
                {
                    const WfStructField f = eng->struct_fields[fi];
                    const WfTypeCode fcode = (WfTypeCode)(f.bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT);
                    WfType ft = wf_type_make(wf_ty_strip_bitfield(f.field_type), fcode);
                    // Flexible array member (last field of a struct): check its element type recursively.
                    if (f.next_field == 0u && wf_type_is_array(ft) && !wf_type_array_is_counted(eng, ft))
                    {
                        const uint32_t fq = wf_type_own_quals(eng, ft.code);
                        if ((fq & (BUSTER_WF_TYPE_VOLATILE | BUSTER_WF_TYPE_RESTRICT)) != 0u || wf_constexpr_own_atomic(eng, ft))
                        {
                            err = "a constexpr object cannot have volatile, restrict, or _Atomic qualification";
                            break;
                        }
                        ft = wf_type_element(eng, ft);
                    }
                    if (top < (uint32_t)(sizeof(work) / sizeof(work[0])))
                    {
                        work[top++] = ft;
                    }
                    else
                    {
                        err = "constexpr type nested too deeply";
                    }
                }
            }
        }
    }
    if (err != NULL && !eng->failed)
    {
        wf_fail_cold(eng, err);
    }
    return err == NULL && !eng->failed;
}

// Whether real value V of FROM_FMT converts to TO_FMT without value change or signaling-NaN conversion (C23 6.7.11p4).
static bool wf_constexpr_real_fits(WfRealFormat from_fmt, WfReal v, WfRealFormat to_fmt)
{
    bool fits = true;
    if (from_fmt != to_fmt)
    {
        if (wf_real_is_snan(from_fmt, v))
        {
            fits = false;
        }
        else if (!wf_real_is_nan(from_fmt, v) && wf_real_is_finite(from_fmt, v) && !wf_real_is_zero(from_fmt, v))
        {
            const WfReal w = wf_real_convert(from_fmt, to_fmt, v);
            fits = wf_real_is_finite(to_fmt, w) && wf_real_compare(from_fmt, v, wf_real_convert(to_fmt, from_fmt, w)) == WF_REAL_EQUAL;
        }
    }
    return fits;
}

// Whether integer constant C converts to floating format TO_FMT without loss of precision or overflow (C23 6.7.11p4).
static bool wf_constexpr_int_fits_real(const WfConst* c, WfRealFormat to_fmt)
{
    const bool src_u = wf_type_int_unsigned(c->type);
    const WfReal f = wf_real_from_int(to_fmt, c->integer, src_u);
    __int128 back = 0;
    return wf_real_is_finite(to_fmt, f) && wf_real_to_int(to_fmt, f, 128u, src_u, &back) && back == c->integer;
}

// Validates C23 6.7.11p4 constantness and exact value representability for one scalar (or whole-record copy) of a constexpr initializer.
BUSTER_WF_COLD
static bool wf_constexpr_check_scalar_cold(WfEngine* eng, uint32_t target_ty, const WfConst* c)
{
    const char* err = NULL;
    const uint32_t plain = wf_ty_strip_atomic(wf_ty_strip_bitfield(target_ty));
    const bool is_ptr = (plain & BUSTER_WF_TY_PTR_MASK) != 0u && (plain & BUSTER_WF_TY_ARRAY) == 0u;
    const bool is_complex = wf_ty_is_complex(eng, plain);
    const bool is_real = wf_type_is_real(wf_type_of_word(plain));
    const bool is_bool = wf_ty_is_bool(plain);
    const bool is_int = wf_type_is_int(wf_type_of_word(plain));
    const bool is_iso_ice = c->kind == WF_CONST_INT && wf_facts_iso(c->facts) == WF_ANSWER_YES && (c->facts & BUSTER_WF_FACT_OVERFLOWED) == 0u;

    if (!wf_const_known(c))
    {
        err = "constexpr initializer is not a constant expression";
    }
    else if (c->kind == WF_CONST_BYTES)
    {
        // Whole struct/union/vector copy: verify target matches and no relocations (non-null pointers) lie inside.
        WfCePlace at;
        if (!wf_const_same_target(eng, c->type, wf_type_of_word(plain)) || !wf_ce_find_value_cold(eng, &c->address, &at) || !at.is_constexpr)
        {
            err = "constexpr aggregate initializer must be a constexpr object of compatible type";
        }
        else
        {
            const uint32_t size = wf_type_byte_size(eng, plain);
            const uint32_t from = at.base + (uint32_t)c->address.offset;
            for (uint32_t i = 0u; i < at.reloc_count && err == NULL; i += 1u)
            {
                if (at.relocs[i].offset - from < size)
                {
                    err = "constexpr initializer cannot contain a non-null pointer address";
                }
            }
        }
    }
    else if (is_ptr)
    {
        if (c->kind == WF_CONST_INT)
        {
            if (!is_iso_ice || c->integer != 0)
            {
                err = "constexpr pointer initializer must be a null pointer constant";
            }
        }
        else if (c->kind == WF_CONST_ADDRESS)
        {
            const bool is_null_val = c->address.storage == WF_BASE_NONE && c->address.offset == 0;
            const bool compat = c->address.null ||
                                (wf_type_is_pointer(c->type) &&
                                 (wf_const_same_target(eng, c->type, wf_type_of_word(plain)) ||
                                  (wf_ty_is_void_pointer(plain) && !wf_ty_is_fnptr(c->type.word))));
            if (!is_null_val || !compat)
            {
                err = "constexpr pointer initializer must be a null pointer of compatible type";
            }
        }
        else
        {
            err = "constexpr pointer initializer must be a null pointer constant";
        }
    }
    else if (is_bool)
    {
        if (!is_iso_ice || (c->integer != 0 && c->integer != 1))
        {
            err = "constexpr bool initializer is not representable as 0 or 1";
        }
    }
    else if (is_int)
    {
        if (!is_iso_ice)
        {
            err = "constexpr integer initializer must be an integer constant expression";
        }
        else
        {
            const uint32_t bits = wf_ty_is_bitfield(target_ty) ? wf_ty_bf_width(target_ty) : wf_type_int_bits(wf_type_of_word(plain));
            const bool dst_u = wf_ty_is_bitfield(target_ty) ? ((target_ty & BUSTER_WF_TY_UNSIGNED) != 0u) : wf_type_int_unsigned(wf_type_of_word(plain));
            const bool src_u = wf_type_int_unsigned(c->type);
            bool fits = true;
            if (src_u)
            {
                const unsigned __int128 u = (unsigned __int128)c->integer;
                if (dst_u)
                {
                    fits = bits >= 128u || u <= (((unsigned __int128)1u << bits) - 1u);
                }
                else
                {
                    fits = bits > 0u && u <= (((unsigned __int128)1u << (bits - 1u)) - 1u);
                }
            }
            else
            {
                if (dst_u)
                {
                    fits = c->integer >= 0 && (bits >= 128u || (unsigned __int128)c->integer <= (((unsigned __int128)1u << bits) - 1u));
                }
                else if (bits < 128u)
                {
                    const __int128 lo = -((__int128)((unsigned __int128)1u << (bits - 1u)));
                    const __int128 hi = (__int128)(((unsigned __int128)1u << (bits - 1u)) - 1u);
                    fits = c->integer >= lo && c->integer <= hi;
                }
            }
            if (!fits)
            {
                err = "constexpr integer initializer is not representable in the target type";
            }
        }
    }
    else if (is_real || is_complex)
    {
        const WfRealFormat to_fmt = wf_type_real_format(wf_type_real_part(eng, wf_type_of_word(plain)));
        if (c->kind == WF_CONST_INT)
        {
            if (!is_iso_ice || !wf_constexpr_int_fits_real(c, to_fmt))
            {
                err = "constexpr floating initializer is not exactly representable in the target type";
            }
        }
        else if (c->kind == WF_CONST_FLOAT)
        {
            const bool src_cx = wf_ty_is_complex(eng, c->type.word);
            const WfRealFormat from_fmt = wf_type_real_format(wf_type_real_part(eng, c->type));
            const bool re_ok = wf_constexpr_real_fits(from_fmt, c->real.re, to_fmt);
            const bool im_ok = !src_cx ? true : (is_complex ? wf_constexpr_real_fits(from_fmt, c->real.im, to_fmt) : wf_real_is_zero(from_fmt, c->real.im));
            if (!re_ok || !im_ok)
            {
                err = "constexpr floating initializer is not exactly representable in the target type";
            }
        }
        else
        {
            err = "constexpr floating initializer must be an arithmetic constant expression";
        }
    }
    else
    {
        err = "unsupported constexpr initializer target type";
    }

    if (err != NULL && !eng->failed)
    {
        wf_fail_cold(eng, err);
    }
    return err == NULL && !eng->failed;
}

// Validates string-literal length and character representability for a constexpr character array (C23 6.7.11p4).
BUSTER_WF_COLD
static void wf_constexpr_check_string_cold(
    WfEngine* eng, uint32_t target_arr_ty, uint32_t str_start, uint32_t limit, const uint8_t* bytes, uint32_t ulen)
{
    const uint32_t ety = wf_ty_deref_ext(eng, target_arr_ty);
    const uint32_t esz = wf_type_byte_size(eng, ety);
    const uint32_t total = wf_type_byte_size(eng, target_arr_ty);
    const uint32_t full_blen = wf_adj_str_len_cold(eng, str_start, limit);
    const uint32_t src_w = wf_str_adj_width(eng, str_start, limit);
    const bool dst_u = (ety & BUSTER_WF_TY_UNSIGNED) != 0u;
    const char* err = NULL;
    if (src_w != esz)
    {
        err = "incompatible string literal in constexpr array initializer";
    }
    else if (total > 0u && full_blen > total)
    {
        err = "constexpr string literal initializer is too long for the target array";
    }
    else
    {
        uint8_t prefix = 0u;
        for (uint32_t q = str_start; q < limit && eng->tile->kind[q] == WF_TOK_STR && prefix == 0u; q += 1u)
        {
            prefix = wf_str_lit_prefix(eng, eng->tile->data[q]);
        }
        const bool src_u = prefix == '8' || prefix == 'u' || prefix == 'U';
        if (src_u != dst_u)
        {
            // On x86-64, narrow char and wchar_t are signed, while u8/char16_t/char32_t are unsigned:
            // any code unit with its sign bit set is not representable in the opposite signedness.
            const uint32_t count = esz != 0u ? ulen / esz : 0u;
            for (uint32_t i = 0u; i < count && err == NULL; i += 1u)
            {
                const uint8_t hi = bytes[i * esz + (esz - 1u)];
                if ((hi & 0x80u) != 0u)
                {
                    err = "constexpr string character is not representable in the target array element type";
                }
            }
        }
    }
    if (err != NULL && !eng->failed)
    {
        wf_fail_cold(eng, err);
    }
}

// Non-recursive leaf lookup of a C23 constexpr named constant (identifier or '.' member chain) for
// wf_eval_const_expr_named_cold, Opt-1 leaf evaluation, and B1 array extent checks (#6771).
BUSTER_WF_COLD
static bool wf_ce_read_constexpr_cold(WfEngine* eng, uint32_t id, uint32_t* p_io, uint32_t limit, WfConst* out)
{
    bool ok = false;
    const WfBind b = id <= eng->ident_count ? eng->binds[id] : 0u;
    if (b != 0u && id != eng->init_self_id)
    {
        const uint32_t kind = wf_bind_sym_kind(b);
        uint32_t cur_ty = wf_val_type(b);
        WfAddress addr = { 0 };
        bool have_addr = false;
        if (kind >= WF_SYM_GLOBAL_DATA && kind <= WF_SYM_GLOBAL_BSS)
        {
            const uint32_t own = (uint32_t)(b >> 32);
            const uint32_t sym_idx = own != 0u ? own : eng->ident_sym_idx[id];
            if (sym_idx != 0u)
            {
                addr = (WfAddress){
                    .base = sym_idx,
                    .storage = WF_BASE_STATIC,
                    .designates = true,
                    .object = wf_type_of_word(cur_ty),
                    .elements = 1u,
                };
                have_addr = true;
            }
        }
        else if (wf_bind_is_fast(b) && wf_type_has_value(eng, wf_type_make(cur_ty, wf_ident_code(eng, id))))
        {
            uint32_t entry = eng->undo_count;
            while (entry > 0u && eng->undo[entry - 1u].ident_id != id)
            {
                entry -= 1u;
            }
            if (entry != 0u)
            {
                addr = (WfAddress){
                    .base = BUSTER_WF_CE_SYM_LOCAL | (entry - 1u),
                    .storage = WF_BASE_AUTOMATIC,
                    .designates = true,
                    .object = wf_type_of_word(cur_ty),
                    .elements = 1u,
                };
                have_addr = true;
            }
        }
        WfCePlace at;
        if (have_addr && wf_ce_find_value_cold(eng, &addr, &at) && at.is_constexpr)
        {
            uint32_t p = *p_io;
            const uint8_t* const kinds = eng->tile->kind;
            const uint32_t* const datas = eng->tile->data;
            bool hidden = false;
            bool path_ok = true;
            while (path_ok && !hidden && p + 1u < limit && kinds[p] == WF_TOK_DOT && kinds[p + 1u] == WF_TOK_IDENT)
            {
                const bool is_rec = (cur_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT &&
                                    !wf_ty_is_complex(eng, cur_ty) && !wf_ty_is_vector(eng, cur_ty);
                if (!is_rec)
                {
                    path_ok = false;
                }
                else
                {
                    const uint32_t sid = (cur_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    uint32_t fi = 0u;
                    const WfVal mf = wf_member_lookup_fi(eng, sid, datas[p + 1u], &fi);
                    if (fi == 0u)
                    {
                        path_ok = false;
                    }
                    else
                    {
                        hidden = wf_ce_hides_member_cold(eng, &addr, cur_ty, fi);
                        addr.offset += (int64_t)wf_val_disp(mf);
                        cur_ty = wf_val_type(mf);
                        p += 2u;
                    }
                }
            }
            if (path_ok && !hidden)
            {
                const uint32_t plain = wf_ty_strip_atomic(wf_ty_promote_bitfield(cur_ty));
                const WfType val_ty = wf_type_of_word(plain);
                const bool is_int = wf_type_is_int(val_ty);
                const bool is_real = wf_type_is_real(val_ty);
                if (is_int || is_real)
                {
                    WfConst val = wf_ce_read_scalar_cold(eng, &at, at.base + (uint32_t)addr.offset, cur_ty, val_ty);
                    if (wf_const_known(&val))
                    {
                        if (is_real && wf_real_is_finite(wf_type_real_format(val_ty), val.real.re))
                        {
                            val.facts |= BUSTER_WF_FACT_WRITTEN;
                        }
                        *out = val;
                        *p_io = p;
                        ok = true;
                    }
                }
            }
        }
    }
    return ok;
}

// Eagerly evaluates and validates a block-scope automatic C23 constexpr object's initializer right at its declaration,
// capturing its evaluated bytes and union notes into const_images. Failures propagate (unlike lazy ordinary const locals).
BUSTER_WF_COLD
static void wf_ce_eval_constexpr_local_cold(WfEngine* eng, uint32_t id, uint32_t word, uint32_t init_s, uint32_t init_e)
{
    WfConstLocal* const locals = eng->constants->const_locals;
    const uint32_t undo = eng->undo_count - 1u;
    while (eng->const_local_count > 0u && locals[eng->const_local_count - 1u].undo >= undo)
    {
        eng->const_local_count -= 1u;
    }
    if (eng->const_local_count >= BUSTER_WF_MAX_CONST_LOCALS)
    {
        wf_fail_cold(eng, "too many constexpr local objects in one function");
    }
    else if (!eng->failed)
    {
        WfConstLocal* const local = &locals[eng->const_local_count];
        *local = (WfConstLocal){
            .tile = eng->tile,
            .id = id,
            .word = word,
            .init_s = init_s,
            .init_e = init_e,
            .strings_at = UINT32_MAX,
            .undo = (uint16_t)undo,
            .tag_undo = eng->tag_undo_count,
            .state = WF_CONST_LOCAL_ACTIVE,
            .flags = BUSTER_WF_CONST_OBJ_CONSTEXPR,
#if BUSTER_WF_OPT
            .b1_sym = UINT32_MAX,
#endif
        };
        const bool in_tls = wf_tls_init_active(eng);
        if (in_tls)
        {
            wf_tls_init_swap_cold(eng);
        }
        const WfConstLit marks = {
            .data_used = eng->data_used,
            .data_align = eng->data_align,
            .rodata_used = eng->rodata_used,
            .relocs = eng->data_reloc_count,
            .reloc_max = eng->data_reloc_max_off,
            .labels = eng->label_data_fixup_count,
        };
        const uint32_t reloc_from = eng->data_reloc_from;
        const uint32_t leaves = eng->const_leaf_count;
        const uint32_t lits = eng->const_lit_count;
        const uint32_t notes = eng->init_note_count;
        const uint32_t self = eng->init_self_id;
        const bool undecided = eng->const_undecided;
        const bool saved_ce = eng->const_init_constexpr;
        const uint32_t size = wf_type_byte_size(eng, word);
        const uint32_t off = wf_obj_offset(eng, eng->data_used, word, 0u, &eng->data_align);
        bool ok = (uint64_t)off + size <= eng->data_cap;
        eng->const_undecided = false;
        eng->init_self_id = 0u;
        eng->const_init_constexpr = true;
        if (!ok)
        {
            wf_fail_cold(eng, "data section capacity exceeded");
        }
        else
        {
            uint32_t p = init_s;
            if (size > 0u)
            {
                memset(eng->data_sec + off, 0, size);
            }
            eng->data_used = off + size;
            eng->data_reloc_max_off = 0u;
            eng->init_keeps_notes = true;
            eng->const_image_open = true;
            const uint32_t saved_ro_min = eng->ro_str.min_off;
            eng->ro_str.min_off = marks.rodata_used;
            (void)wf_init_global_mem_cold(eng, off, word, &p, init_e);
            eng->ro_str.min_off = saved_ro_min;
            eng->const_image_open = false;
            if (!eng->failed && eng->const_undecided)
            {
                wf_fail_cold(eng, "constexpr initializer is not a constant expression");
            }
            else if (!eng->failed && !wf_init_value_ends(eng->tile->kind, p, init_e))
            {
                wf_fail_cold(eng, "unexpected token in constexpr initializer");
            }
            if (!eng->failed)
            {
                if (wf_ce_keep_image_cold(eng, local, off, size, marks.relocs, marks.rodata_used, notes))
                {
                    local->state = WF_CONST_LOCAL_VALUE;
                    eng->const_local_count += 1u;
                    eng->const_has_constexpr = true;
                }
                else
                {
                    wf_fail_cold(eng, "constexpr local object exceeds constant image capacity");
                }
            }
        }
        eng->const_undecided = undecided;
        wf_rodata_rewind(eng, marks.rodata_used);
        if (eng->data_used > marks.data_used)
        {
            memset(eng->data_sec + marks.data_used, 0, eng->data_used - marks.data_used);
        }
        eng->data_used = marks.data_used;
        eng->data_align = marks.data_align;
        eng->data_reloc_count = marks.relocs;
        wf_data_reloc_index_cut(eng);
        eng->data_reloc_max_off = marks.reloc_max;
        eng->data_reloc_from = reloc_from;
        eng->label_data_fixup_count = marks.labels;
        eng->const_leaf_count = leaves;
        eng->const_lit_count = lits;
        wf_init_note_rewind(eng, notes);
        eng->init_self_id = self;
        eng->const_init_constexpr = saved_ce;
        if (in_tls)
        {
            wf_tls_init_swap_cold(eng);
        }
    }
}

#if BUSTER_WF_OPT
// Snapshots an already-evaluated B1 static constexpr local's image from eng->data_sec + off before B1 rewinds .data.
// Returns the new const_locals index + 1 (0 on failure); the caller sets its undo entry right after wf_b1_loc_bind.
BUSTER_WF_COLD
static uint32_t wf_ce_note_b1_static_constexpr_cold(
    WfEngine* eng, uint32_t id, uint32_t word, uint32_t b1_sym, uint32_t off, uint32_t size,
    uint32_t first_reloc, uint32_t first_ro, uint32_t first_note)
{
    uint32_t slot_num = 0u;
    WfConstLocal* const locals = eng->constants->const_locals;
    while (eng->const_local_count > 0u && locals[eng->const_local_count - 1u].undo >= eng->undo_count)
    {
        eng->const_local_count -= 1u;
    }
    if (eng->const_local_count >= BUSTER_WF_MAX_CONST_LOCALS)
    {
        wf_fail_cold(eng, "too many constexpr local objects in one function");
    }
    else if (!eng->failed)
    {
        WfConstLocal* const local = &locals[eng->const_local_count];
        *local = (WfConstLocal){
            .tile = eng->tile,
            .id = id,
            .word = word,
            .strings_at = UINT32_MAX,
            .undo = (uint16_t)eng->undo_count,
            .tag_undo = eng->tag_undo_count,
            .state = WF_CONST_LOCAL_VALUE,
            .flags = BUSTER_WF_CONST_OBJ_CONSTEXPR,
            .b1_sym = b1_sym,
        };
        if (wf_ce_keep_image_cold(eng, local, off, size, first_reloc, first_ro, first_note))
        {
            eng->const_local_count += 1u;
            eng->const_has_constexpr = true;
            slot_num = eng->const_local_count;
        }
        else
        {
            wf_fail_cold(eng, "constexpr local object exceeds constant image capacity");
        }
    }
    return slot_num;
}
#endif

// Evaluates the scalar of a static initializer at *pos_io, of the type target_ty at data_off: one constant expression, whose value is
// stored, or a relocation. A compound literal in it has to be initialized first: then this reserves its .data, fills `lit_out`, leaves
// `*pos_io` at its `{` and returns true, and is called again when that has been done (wf_init_global_run_cold). LITS is where those of
// this scalar start in const_lits.
BUSTER_WF_PRESERVE_MOST
BUSTER_WF_COLD_OZ
static bool wf_eval_global_scalar_cold(
    WfEngine* eng, uint32_t data_off, uint32_t target_ty, uint32_t* pos_io, uint32_t limit, uint32_t lits, WfGlobalLit* lit_out)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t start = *pos_io;
    const uint32_t lanes = eng->const_lane_used;
    const bool to_pointer = (target_ty & BUSTER_WF_TY_PTR_MASK) != 0u;
    const bool ce = eng->const_init_constexpr;
    const uint8_t first = start < limit ? kinds[start] : (uint8_t)WF_TOK_EOF;
    WfCe c = {
        .p = start,
        .limit = limit,
        .lits = lits,
        .ptr_target = to_pointer && !ce,
    };
    uint32_t end = 0u;
    const bool may_be_string = to_pointer && !ce && (first == WF_TOK_STR || first == WF_TOK_LPAREN || first == WF_TOK_AMP || first == WF_TOK_KW_EXTENSION);
    const uint32_t string = may_be_string ? wf_ce_lone_string_cold(eng, start, limit, &end) : 0u;
    WfCeVal r = wf_ce_value(wf_const_truth_value(false));
    // `f`, `&x` and `&&label` alone, most of the other addresses in tables, skip the descent.
    const bool amp = first == WF_TOK_AMP;
    const bool land = first == WF_TOK_LAND;
    const uint32_t q = start + (amp || land ? 1u : 0u);
    const bool lone = q < limit && kinds[q] == WF_TOK_IDENT && wf_init_value_ends(kinds, q + 1u, limit);
    if (string != 0u)
    {
        // Its address alone, without an array's type for it. A wide literal is an array of its code units, aligned to their width (#5345).
        uint32_t bytes = 0u;
        c.p = string;
        const uint32_t off = wf_ce_put_string_cold(eng, &c, &bytes, NULL);
        r.c = wf_const_object(BUSTER_WF_CE_SYM_RODATA, WF_BASE_STRING, (int64_t)off, wf_type_of_word(target_ty));
        c.p = end;
    }
    else if (lone && land)
    {
        r = wf_ce_label_cold(eng, &c, datas[q]);
        c.p = q + 1u;
    }
    else if (lone)
    {
        const WfCeVal x = wf_ce_name_cold(eng, &c, datas[q]);
        c.p = q + 1u;
        r = amp ? wf_ce_address_cold(eng, x) : wf_ce_rvalue_cold(eng, x);
    }
    else if (to_pointer || eng->const_lit_count != lits || !wf_ce_is_integer_cold(eng, &c, target_ty, &r.c))
    {
        r = wf_ce_rvalue_cold(eng, wf_ce_expr_cold(eng, &c));
    }
    if (!c.bad && c.want == 0u && !wf_const_known(&r.c))
    {
        wf_ce_syntax_cold(&c, (WfConstReason)r.c.reason);
    }
    if (!c.bad && c.want == 0u && !wf_init_value_ends(kinds, c.p, limit))
    {
        wf_ce_syntax_cold(&c, WF_REASON_TOKEN);
    }
    wf_ce_drop_strings_cold(eng, &c, &r.c);
    const bool pending = c.want != 0u && !c.bad && !eng->failed;
    if (pending)
    {
        wf_begin_global_lit_cold(eng, c.want_type, c.want, limit, lit_out);
        *pos_io = c.want;
    }
    else
    {
        const uint32_t name = !wf_const_known(&r.c) ? r.c.name : 0u;
        if (c.bad && name != 0u && eng->binds[name] != 0u)
        {
            wf_fail_undeclared_cold(eng, name, wf_const_reason_text(c.why));
        }
        else if (c.bad)
        {
            wf_fail_cold(eng, wf_const_reason_text(c.why));
        }
        else if (!ce || wf_constexpr_check_scalar_cold(eng, target_ty, &r.c))
        {
            if (wf_ty_is_bool(target_ty))
            {
                wf_ce_not_null_cold(eng, &c, &r);
            }
            const uint32_t stored = eng->data_reloc_count;
            wf_ce_store_cold(eng, data_off, target_ty, &r.c);
            wf_ce_drop_literals_cold(eng, lits, &r.c, stored);
        }
        eng->const_lit_count = lits;
        *pos_io = c.p > start ? c.p : start + 1u;
    }
    eng->const_lane_used = lanes;
    return pending && !eng->failed;
}

// ---------------------------------------------------------------------------
// Constant expressions elsewhere
// ---------------------------------------------------------------------------

// The value of the expression [s, e), or why it has none, for a context that keeps no address: it adds no symbol and no data. What isn't an
// expression, or needs something that isn't declared, fails the unit.
BUSTER_WF_COLD
static WfConst wf_ce_fold_cold(WfEngine* eng, uint32_t s, uint32_t e)
{
    const uint32_t lits = eng->const_lit_count;
    const uint32_t lanes = eng->const_lane_used;
    const uint32_t notes = eng->init_note_count;
    WfCe c;
    WfCeVal r;
    bool more = true;
    while (more)
    {
        c = (WfCe){
            .p = s,
            .limit = e,
            .dead = 0u,
            .lits = lits,
            .no_symbols = true,
        };
        r = wf_ce_rvalue_cold(eng, wf_ce_expr_cold(eng, &c));
        const WfConst nothing = wf_const_truth_value(false);
        wf_ce_drop_strings_cold(eng, &c, &nothing);
        more = c.want != 0u && !c.bad && !eng->failed;
        if (more)
        {
            // The literal goes behind .data's end until the expression has been read.
            WfGlobalLit lit = { 0 };
            wf_begin_global_lit_cold(eng, c.want_type, c.want, e, &lit);
            const uint32_t base = eng->ginit_top;
            WfGInitLevel* const level = eng->failed ? NULL : wf_ginit_push_cold(eng);
            uint32_t p = c.want;
            if (level != NULL)
            {
                level->state = WF_GINIT_START;
                level->data_off = lit.aoff;
                level->ty = lit.cty;
                p = wf_init_global_run_cold(eng, base, p, e, e);
                wf_end_global_lit_cold(eng, &lit, level->written, p);
            }
            eng->ginit_top = base;
        }
    }
    if (!c.bad && c.want == 0u && c.p != e)
    {
        wf_ce_syntax_cold(&c, WF_REASON_TOKEN);
    }
    if (c.bad)
    {
        r.c = wf_const_unknown(r.c.type, (WfConstReason)c.why);
    }
    const WfConst number = wf_const_truth_value(false);
    wf_ce_drop_literals_cold(eng, lits, &number, eng->data_reloc_count);
    wf_init_note_rewind(eng, notes);
    eng->const_lane_used = lanes;
    return r.c;
}

// The same, by the evaluator of integers first, which reads most constants in a fraction of the time.
BUSTER_WF_COLD
static WfConst wf_const_expr_cold(WfEngine* eng, uint32_t s, uint32_t e)
{
    const WfFailure was = wf_failure_now(eng);
    const WfNames names = wf_names_now(eng);
    uint32_t next = s;
    bool typed = false;
    WfConst c = wf_const_by_integers_cold(eng, s, e, &next, &typed);
    if (!wf_const_known(&c) || !typed || next != e || eng->failed != was.failed)
    {
        wf_failure_take_back(eng, was);
        wf_names_take_back(eng, names);
        c = wf_ce_fold_cold(eng, s, e);
    }
    return c;
}

// Whether the token at P ends an integer constant expression of a list, a label, a member, a designator or a group.
static inline bool wf_const_ends_at(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    const uint8_t k = p < limit ? kinds[p] : (uint8_t)WF_TOK_EOF;
    const bool range = k == WF_TOK_DOT && p + 2u < limit && kinds[p + 1u] == WF_TOK_DOT && kinds[p + 2u] == WF_TOK_DOT;
    return k == WF_TOK_EOF || k == WF_TOK_COMMA || k == WF_TOK_RBRACE || k == WF_TOK_RBRACKET || k == WF_TOK_RPAREN || k == WF_TOK_SEMI || k == WF_TOK_COLON ||
           k == WF_TOK_KW_ATTRIBUTE || range;
}

// The end of the constant expression at P, whatever it holds: the first such token outside groups that isn't an open `?`'s, as its `:` is and a
// `,` in front of that.
BUSTER_WF_COLD
static uint32_t wf_const_end_cold(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    uint32_t q = p;
    uint32_t waits = 0u;
    while (q < limit && !(wf_const_ends_at(kinds, q, limit) && !((kinds[q] == WF_TOK_COLON || kinds[q] == WF_TOK_COMMA) && waits != 0u)))
    {
        const uint8_t k = kinds[q];
        waits += k == WF_TOK_QUESTION ? 1u : 0u;
        waits -= k == WF_TOK_COLON ? 1u : 0u;
        const bool group = k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET || k == WF_TOK_LBRACE;
        q = group ? wf_group_end(kinds, q, limit) : q + 1u;
    }
    return q;
}

// Whether C is what CONTEXT needs.
static bool wf_const_suits(const WfConst* c, WfConstContext context)
{
    const bool accepted = wf_facts_accepted(c->facts) == WF_ANSWER_YES;
    const bool folds = context < WF_CONTEXT_EXTENT || (context == WF_CONTEXT_EXTENT && (c->facts & BUSTER_WF_FACT_OVERFLOWED) == 0u);
    return wf_const_is_integer(c) && (accepted || folds);
}

// Reads the constant expression at P up to the token that ends it, *OUT_NEXT. If it has no value, the unit fails only for what is wrong
// with it anywhere.
//
// The evaluator of integers reads nearly all of them, and in a fraction of the time. What it doesn't take whole, the other reader reads. If
// that has no value for it either, the first one's answer stands: it knows more about broken syntax.
BUSTER_WF_COLD
static WfConst wf_const_read_long_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next)
{
    const uint8_t* const kinds = eng->tile->kind;
    const WfFailure was = wf_failure_now(eng);
    const WfNames names = wf_names_now(eng);
    uint32_t next = p;
    bool typed = false;
    WfConst c = wf_const_by_integers_cold(eng, p, limit, &next, &typed);
    const bool ends = wf_const_ends_at(kinds, next, limit);
    const bool refused = eng->failed && !was.failed;
    const bool whole = ends && typed && !refused && wf_const_is_integer(&c);
    const uint32_t end = whole ? next : wf_const_end_cold(kinds, p, limit);
    if (!whole && end > p)
    {
        const WfFailure first = wf_failure_now(eng);
        char text[sizeof(eng->fail_text)];
        memcpy(text, eng->fail_text, sizeof(text)); // the first one's, which the other reader's can take the place of
        const uint32_t name = !wf_const_known(&c) && c.reason == WF_REASON_NAME ? c.name : 0u;
        // It takes the builtins that only the other reader knows for names.
        const bool builtin = name != 0u && (eng->binds[name] == 0u ? wf_named_builtin_find_cold(eng, name) != NULL : wf_library_builtin_of(eng, name) != NULL);
        const bool named = name != 0u && !builtin;
        wf_failure_take_back(eng, was);
        wf_names_take_back(eng, names);
        eng->const_undecided = false;
        const WfConst value = wf_ce_fold_cold(eng, p, end);
        const bool known = wf_const_known(&value) && (!eng->failed || was.failed);
        const bool nothing = next == p && wf_const_is_missing(&c) && !wf_const_known(&value) && value.reason == WF_REASON_SYNTAX;
        if (known || !(refused || named || nothing || (wf_const_is_integer(&c) && !ends)))
        {
            c = value;
            next = end;
            // Where only a second evaluation gives the size of an array, that stops at such a 0 as it does at an overflow.
            c.facts |= known && eng->const_undecided ? BUSTER_WF_FACT_OVERFLOWED : 0u;
        }
        else if (refused && !eng->fail_stays)
        {
            wf_failure_take_back(eng, first);
            memcpy(eng->fail_text, text, sizeof(text));
        }
    }
    *out_next = next;
    return c;
}

// The same, where most are one number, as in `a[5]`, `A = 3,` and `case 7:`.
BUSTER_WF_COLD
static WfConst wf_const_read_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next)
{
    const uint8_t* const kinds = eng->tile->kind;
    WfConst c;
    if (BUSTER_LIKELY(p + 1u < limit && kinds[p] == WF_TOK_INT && wf_const_ends_at(kinds, p + 1u, limit)))
    {
        c = wf_const_integer((int32_t)eng->tile->data[p], wf_type_int(WF_RANK_INT, false));
        *out_next = p + 1u;
    }
    else
    {
        c = wf_const_read_long_cold(eng, p, limit, out_next);
    }
    return c;
}

// The integer constant at P, where CONTEXT wants one, and in *OUT_NEXT the token behind it: the one entry point of enumerators, labels,
// widths and the rest. A missing expression is left to the caller, which tells it by wf_const_is_missing. Anything else fails the unit, and
// the result is missing too.
BUSTER_WF_COLD
static WfConst wf_const_int_cold(WfEngine* eng, uint32_t p, uint32_t limit, WfConstContext context, uint32_t* out_next)
{
    uint32_t next = p;
    WfConst c = wf_const_read_cold(eng, p, limit, &next);
    if (!wf_const_suits(&c, context) && !wf_const_is_missing(&c))
    {
        wf_const_refuse_cold(eng, &c);
        c = wf_const_unknown(wf_type_of_word(wf_ty_void()), WF_REASON_NONE);
    }
    if (out_next != NULL)
    {
        *out_next = next;
    }
    return c;
}

// The same as a number, 0 where there is none.
BUSTER_WF_COLD
static int64_t wf_const_count_cold(WfEngine* eng, uint32_t p, uint32_t limit, WfConstContext context, uint32_t* out_next)
{
    const WfConst c = wf_const_int_cold(eng, p, limit, context, out_next);
    if (context == WF_CONTEXT_EXTENT || context == WF_CONTEXT_BLOCK_EXTENT)
    {
        wf_check_extent_cold(eng, &c);
    }
    else if (BUSTER_UNLIKELY(context == WF_CONTEXT_DESIGNATOR && wf_const_is_integer(&c) && (c.integer < 0 || c.integer >= INT32_MAX)))
    {
        wf_fail_cold(eng, c.integer < 0 ? "an array designator is negative" : "array dimension reaches 2^31");
    }
    return wf_const_is_integer(&c) ? (int64_t)c.integer : 0;
}

// Whether [S, E), which is cast to `void *`, makes a null pointer constant: an integer constant expression with the value 0 (C17 6.3.2.3p3).
BUSTER_WF_COLD
static bool wf_const_is_null_cold(WfEngine* eng, uint32_t s, uint32_t e)
{
    const WfConst c = wf_const_expr_cold(eng, s, e);
    const uint32_t name = !wf_const_known(&c) && c.reason == WF_REASON_NAME ? c.name : 0u;
    if (name != 0u && eng->binds[name] == 0u)
    {
        wf_const_refuse_cold(eng, &c); // not declared, which is an error in what isn't evaluated too
    }
    return wf_const_is_integer(&c) && c.integer == 0 && wf_facts_accepted(c.facts) == WF_ANSWER_YES;
}

// Whether the token at P is the name of a builtin that only the reader of constants knows, and its type.
BUSTER_WF_COLD
static bool wf_folded_builtin_type_cold(WfEngine* eng, uint32_t p, WfType* out)
{
    const WfCeBuiltinRow* const row = wf_ce_builtin_at_cold(eng, p);
    const bool found = row != NULL && row->builtin != WF_CE_BUILTIN_CHOOSE;
    *out = found ? wf_ce_builtin_type(eng, row->result) : *out;
    return found;
}

// The operand that __builtin_choose_expr takes, whose arguments are between LPAREN and RPAREN.
// When out_other_s and out_other_e are non-null, writes the untaken operand's token span as well.
BUSTER_WF_COLD
static bool wf_choose_split_cold(
    WfEngine* eng, uint32_t lparen, uint32_t rparen,
    uint32_t* out_s, uint32_t* out_e, uint32_t* out_other_s, uint32_t* out_other_e)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t first = wf_find_comma(kinds, lparen + 1u, rparen);
    const uint32_t second = first < rparen ? wf_find_comma(kinds, first + 1u, rparen) : rparen;
    const WfConst c = wf_const_expr_cold(eng, lparen + 1u, first);
    const bool known = wf_const_is_integer(&c) && wf_facts_accepted(c.facts) == WF_ANSWER_YES;
    if (second + 1u >= rparen || first + 1u >= second || wf_find_comma(kinds, second + 1u, rparen) != rparen)
    {
        wf_fail_cold(eng, "__builtin_choose_expr takes a condition and two expressions");
    }
    else if (!known)
    {
        wf_fail_cold(eng, wf_const_reason_text(WF_REASON_CHOICE));
    }
    const bool take_first = c.integer != 0;
    *out_s = take_first ? first + 1u : second + 1u;
    *out_e = take_first ? second : rparen;
    if (out_other_s != NULL && out_other_e != NULL)
    {
        *out_other_s = take_first ? second + 1u : first + 1u;
        *out_other_e = take_first ? rparen : second;
    }
    return known && !eng->failed;
}

// The operand that __builtin_choose_expr takes, whose arguments are between LPAREN and RPAREN. The other one isn't read.
BUSTER_WF_COLD
static bool wf_choose_pick_cold(WfEngine* eng, uint32_t lparen, uint32_t rparen, uint32_t* out_s, uint32_t* out_e)
{
    return wf_choose_split_cold(eng, lparen, rparen, out_s, out_e, NULL, NULL);
}
