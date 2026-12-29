// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// What the readers of declarations ask compiler/lower_entity.c about a name that means something already (#6202, T4).
#pragma once

#include <buster/compiler/engine.h>

#define BUSTER_WF_AGAIN_KIND " is declared again as another kind of symbol"
#define BUSTER_WF_AGAIN_TYPE " is declared again with another type"
#define BUSTER_WF_AGAIN_TWICE " is defined twice"
#define BUSTER_WF_AGAIN_STATIC " is static here and was declared without static before"
#define BUSTER_WF_AGAIN_NOT_STATIC " was declared static before and is not here"
#define BUSTER_WF_AGAIN_THREAD " is thread-local in one declaration and not in another"
#define BUSTER_WF_AGAIN_TAG " is the tag of another kind of type"

BUSTER_WF_PRESERVE_COLD static void wf_refuse_again_cold(WfEngine* eng, uint32_t id, const char* why);
BUSTER_WF_PRESERVE_COLD static void wf_leave_list_cold(WfEngine* eng, uint32_t mark, uint32_t tag_mark);
BUSTER_WF_PRESERVE_COLD static void wf_keep_list_names_cold(WfEngine* eng, uint32_t fn);
BUSTER_WF_PRESERVE_COLD static void wf_enter_list_names_cold(WfEngine* eng, uint32_t fn);
BUSTER_WF_PRESERVE_COLD static void wf_hide_list_tags_cold(WfEngine* eng, uint32_t fn);
BUSTER_WF_PRESERVE_COLD static void wf_forget_names_cold(WfEngine* eng, uint32_t mark, uint32_t tag_mark);
BUSTER_WF_PRESERVE_COLD static void wf_meet_tag_cold(WfEngine* eng, uint32_t id, uint32_t p, uint32_t kind, bool is_known, bool defines);

// Whether a declaration has bound the name id to a file-scope object.
static inline bool wf_is_known_object(const WfEngine* eng, uint32_t id)
{
    const uint32_t kind = wf_bind_sym_kind(eng->binds[id]);
    return (kind >= WF_SYM_GLOBAL_DATA && kind <= WF_SYM_GLOBAL_BSS) || kind == WF_SYM_TLS;
}

// Some file-scope text is read twice, such as `sizeof(struct S { int a; })` in a constant: what the tokens before eng->defs_end
// define isn't defined again. Token p, which defines something, is read now. Returns whether it is for the first time.
static inline bool wf_defines_first(WfEngine* eng, uint32_t p)
{
    const bool first = eng->tile == eng->lazy_tile || p >= eng->defs_end;
    eng->defs_end = first && eng->tile != eng->lazy_tile ? p + 1u : eng->defs_end;
    return first;
}

// Refuses the tag id, whose value is VAL, unless it is new or of KIND: 0, BUSTER_WF_TAG_UNION_BIT or BUSTER_WF_TAG_ENUM_BIT
// (C17 6.7.2.3p3).
static inline void wf_check_tag(WfEngine* eng, uint32_t id, uint32_t val, uint32_t kind)
{
    if (BUSTER_UNLIKELY(val != 0u && (val & BUSTER_WF_TAG_KIND_MASK) != kind))
    {
        wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_TAG);
    }
}

// The tag id at token p, of KIND, as wf_check_tag has it. IS_KNOWN says that it means the tag that is visible, and not one that it declares
// for its own block, and DEFINES that a body for the file follows it: a type has one at most (C17 6.7.2.3p1). Most mentions of a tag need
// no more than a look at its kind.
static inline __attribute__((always_inline)) void wf_meet_tag(WfEngine* eng, uint32_t id, uint32_t p, uint32_t kind, bool is_known, bool defines)
{
    const uint32_t val = eng->tag_struct_id[id];
    if (val == 0u)
    {
        // wf_defines_first's note of the first one.
        eng->defs_end = defines && eng->tile != eng->lazy_tile ? p + 1u : eng->defs_end;
    }
    else if (BUSTER_UNLIKELY(defines || (val & BUSTER_WF_TAG_KIND_MASK) != kind))
    {
        wf_meet_tag_cold(eng, id, p, kind, is_known, defines);
    }
}

// The parameters of a function as wf_parse_fn_params_cold reads them.
typedef struct WfFnParamRes WfFnParamRes;
struct WfFnParamRes
{
    uint32_t* dst_pids; // wf_param_pack's words
    uint32_t* dst_ptys;
    uint32_t nparams;
    uint32_t p64_mask;
    bool is_variadic;
    bool has_special;
    bool record_sig;
    bool may_be_names; // set by the caller: the list may be an old-style definition's, `(a, b)`
    bool has_names;    // and it is one
    bool computes;     // a size in it is computed on the function's entry (wf_vm_list_cold)
    WfWalk walk;       // set by the caller: whether this is that entry
    // Whether wf_parse_fn_param_slow_cold read one of its parameters: only that one declares names or finds a size to compute. Then the
    // undo logs' ends in front of the list.
    bool is_slow;
    uint32_t undo_mark;
    uint32_t tag_mark;
};

// Declares id again, as a function whose result is of type `result` and whose code the caller gave the name already.
typedef struct WfFnDeclared WfFnDeclared;
struct WfFnDeclared
{
    WfType result;
    uint32_t at;              // the first token behind the `(` of its parameters,
    uint32_t count;           // and how many there are to the `)`
    const WfFnParamRes* read; // the parameters where they are read already, which a typedef's are, without tokens
    bool is_static;           // here
    bool old_style;           // a definition with an identifier list
    bool defines;             // a definition with a list of its own, which may be empty
    bool own_tag;             // the list was read and declares a tag or an enumerator, so its types are its own
};

// What the function's binding says of its type afterwards.
typedef enum WfFnAgain
{
    WF_FN_OWN,  // the declaration's own type counts from here on: the ones before gave no prototype
    WF_FN_SAME, // it has the type of the ones before
    WF_FN_KEPT, // it is bound with the composite type, which this declaration alone doesn't have
    WF_FN_LATER, // that shows once the parameters are read (wf_declare_read_fn_cold)
} WfFnAgain;

// Whether the function's type is settled, so that the declaration's own parameters aren't looked at again.
static inline bool wf_fn_is_settled(WfFnAgain again)
{
    return again == WF_FN_SAME || again == WF_FN_KEPT;
}

BUSTER_WF_PRESERVE_COLD static bool wf_counted_before_cold(const WfEngine* eng, uint32_t id, uint32_t* count);
BUSTER_WF_PRESERVE_COLD static WfType wf_declare_object_again_cold(WfEngine* eng, uint32_t id, WfType now, uint32_t flags, bool has_value);
BUSTER_WF_PRESERVE_COLD static void wf_declare_typedef_again_cold(WfEngine* eng, uint32_t id, WfType now);
BUSTER_WF_PRESERVE_COLD static void wf_declare_enumerator_again_cold(WfEngine* eng, uint32_t id);

// Whether a definition behind this one may be the second of two that no symbol shows, as the first waits until something names it
// (wf_check_defined_once_cold): the function has the binding before. A plain declaration between the two takes `inline` alone out of the
// binding, so any inline function that waits and isn't static counts. buster-opt keeps every function until the unit's end. Where this
// definition waits, its keeper says so.
static inline bool wf_may_be_kept_back(const WfEngine* eng, WfBind before)
{
    return BUSTER_WF_OPT || eng->inl_has_nonstatic || wf_bind_fn_is_static_inline(before);
}

// Whether the bodies in the queue come first where the function id, which has a binding, is bound again: a prototype without parameters or
// with another type was in force for them.
static inline bool wf_queue_goes_first(const WfEngine* eng, uint32_t id, uint32_t result, bool is_variadic)
{
    const WfBind before = eng->binds[id];
    const uint32_t waits = eng->fn_proto_idx[id];
    const uint32_t sig = wf_bind_fn_sig(before);
    const bool was_variadic = sig != 0u && sig <= eng->fn_sig_count && wf_fn_sig_is_variadic(&eng->fn_sigs[sig]);
    return eng->qfn_count != 0u && wf_bind_sym_kind(before) == WF_SYM_FUNC &&
           (waits != 0u ? eng->lazy_protos[waits].tok_len == 0u : was_variadic != is_variadic || wf_val_type(before) != result);
}

BUSTER_WF_PRESERVE_COLD static WfFnAgain wf_declare_fn_again_cold(WfEngine* eng, uint32_t id, const WfFnDeclared* d);
static WfFnAgain wf_declare_fn_by_tokens(WfEngine* eng, uint32_t id, uint32_t result, uint32_t p, uint32_t flags);
BUSTER_WF_PRESERVE_COLD static WfFnAgain wf_declare_read_fn_cold(
    WfEngine* eng, uint32_t id, uint32_t result, uint32_t flags, bool old_style, const WfFnParamRes* read);
static bool wf_params_declare_tag(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count);
BUSTER_WF_PRESERVE_COLD static void wf_keep_no_params_cold(WfEngine* eng, uint32_t id);
BUSTER_WF_PRESERVE_COLD static void wf_keep_old_style_cold(WfEngine* eng, uint32_t id, const uint32_t* types, const uint32_t* idents, uint32_t count);
BUSTER_WF_PRESERVE_COLD static void wf_check_defined_once_cold(WfEngine* eng);
