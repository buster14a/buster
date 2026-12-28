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
    bool own_tag;             // wf_params_declare_tag's answer from before the list was read
};

// What the function's binding says of its type afterwards.
typedef enum WfFnAgain
{
    WF_FN_OWN,  // the declaration's own type counts from here on: the ones before gave no prototype
    WF_FN_SAME, // it has the type of the ones before
    WF_FN_KEPT, // it is bound with the composite type, which this declaration alone doesn't have
} WfFnAgain;

BUSTER_WF_PRESERVE_COLD static bool wf_counted_before_cold(const WfEngine* eng, uint32_t id, uint32_t* count);
BUSTER_WF_PRESERVE_COLD static WfType wf_declare_object_again_cold(WfEngine* eng, uint32_t id, WfType now, uint32_t flags, bool has_value);
BUSTER_WF_PRESERVE_COLD static void wf_declare_typedef_again_cold(WfEngine* eng, uint32_t id, WfType now);
BUSTER_WF_PRESERVE_COLD static void wf_declare_enumerator_again_cold(WfEngine* eng, uint32_t id);
// Whether one of a function's two definitions can wait until something names it, so that wf_check_defined_once_cold has to look: this one,
// with wf_lower_tile's flags, or one before it, behind which the function has the binding before.
static inline bool wf_may_be_kept_back(const WfEngine* eng, WfBind before, uint32_t flags)
{
    const bool only_inline = !wf_bind_fn_needs_extdef(before) && !wf_bind_fn_is_static(before);
    // buster-opt keeps every function until the unit's end.
    return BUSTER_WF_OPT || (flags & 4u) != 0u || only_inline || wf_bind_fn_is_static_inline(before) || (eng->lazy_static_fns && (flags & 1u) != 0u);
}

BUSTER_WF_PRESERVE_COLD static WfFnAgain wf_declare_fn_again_cold(WfEngine* eng, uint32_t id, const WfFnDeclared* d);
static bool wf_params_declare_tag(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count);
BUSTER_WF_PRESERVE_COLD static void wf_keep_old_style_cold(WfEngine* eng, uint32_t id, const uint32_t* types, const uint32_t* idents, uint32_t count);
BUSTER_WF_PRESERVE_COLD static void wf_check_defined_once_cold(WfEngine* eng);
