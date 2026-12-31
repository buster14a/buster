// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The rules about C's types, one function each (docs/c-types-and-constants.md, "The rules, once each"). The typer, the
// constant evaluators and the lowering ask here, and none compares type words to tell whether two types match.
// Part of compiler/unit.c's unit.
//
// - Rows: wf_type_row_cold finds or adds one, wf_type_rows_drop and wf_type_rows_index undo and redo that for a new unit.
// - Enums: wf_enum_new_cold, wf_enum_type and wf_enum_complete_cold.
// - Taking a type apart: wf_type_own_quals, wf_type_plain, wf_type_canonical, wf_type_target, wf_type_element,
//   wf_type_result.
// - Making one: wf_type_pointer_to, wf_type_qualify, wf_type_array_of, wf_type_function_of, wf_type_atomic_of,
//   wf_type_aligned_to, wf_type_value, wf_type_parameter, wf_type_promote, wf_type_arithmetic.
// - Asking about two: wf_type_same, wf_type_compatible, wf_type_composite, wf_type_conditional.
// - Asking about one: wf_type_complete, wf_type_alignment, wf_type_step_over, wf_type_step.
//
// A type in place takes shifts and masks on its code. Everything about rows is cold: at most 1.3% of a corpus's names have
// one.

BUSTER_WF_COLD_OZ static uint32_t wf_array_word_cold(WfEngine* eng, uint32_t elem_ty, uint32_t elem_sz, uint32_t elem_count, bool is_none);
static inline bool wf_ty_is_vla(const WfEngine* eng, uint32_t t);
BUSTER_WF_WARM_OZ static uint32_t wf_ty_deref_ext(const WfEngine* eng, uint32_t t);
static inline __attribute__((always_inline)) uint32_t wf_ty_pointee_word(const WfEngine* eng, uint32_t t);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_atomic_adjust_type_cold(WfEngine* eng, uint32_t ty);
BUSTER_WF_COLD_OZ static void wf_materialize_struct_cold(WfEngine* eng, uint32_t sid);
BUSTER_WF_WARM_OZ static uint32_t wf_type_byte_size(WfEngine* eng, uint32_t t);
static inline uint32_t wf_type_align(WfEngine* eng, uint32_t t);
static inline bool wf_ty_is_vector(const WfEngine* eng, uint32_t ty);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_make_vector_type_cold(WfEngine* eng, uint32_t elem_ty, uint32_t vec_bytes, uint32_t vec_align);
static inline bool wf_ensure_struct_cap(WfEngine* eng);
BUSTER_WF_COLD_OZ static void wf_flush_queued_fns(WfEngine* eng);
static inline bool wf_checks_on(const WfEngine* eng);

// ---------------------------------------------------------------------------
// Rows
// ---------------------------------------------------------------------------

static inline uint32_t wf_type_row_slot(const WfTypeRow* row)
{
    uint64_t parts[2];
    memcpy(parts, row, sizeof(parts));
    return (uint32_t)_mm_crc32_u64(_mm_crc32_u64(0u, parts[0]), parts[1]) & (BUSTER_WF_TYPE_HEADS - 1u);
}

static inline void wf_type_row_link(WfEngine* eng, uint32_t number)
{
    const uint32_t slot = wf_type_row_slot(&eng->types->slots[number].row);
    eng->types->slots[number].next = eng->types->heads[slot];
    eng->types->heads[slot] = (uint16_t)number;
}

// Drops the rows above number keep, the last first, as a new unit does.
static void wf_type_rows_drop(WfEngine* eng, uint32_t keep)
{
    for (uint32_t n = eng->type_row_count; n > keep; n -= 1u)
    {
        eng->types->heads[wf_type_row_slot(&eng->types->slots[n].row)] = eng->types->slots[n].next;
    }
    eng->type_row_count = keep < eng->type_row_count ? keep : eng->type_row_count;
}

// Appends a row and returns its number, or 0 with the unit failed.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_type_row_add_cold(WfEngine* eng, const WfTypeRow* row)
{
    uint32_t number = 0u;
    if (BUSTER_LIKELY(eng->type_row_count + 1u < BUSTER_WF_MAX_TYPE_ROWS))
    {
        number = eng->type_row_count + 1u;
        eng->types->slots[number].row = *row;
        eng->type_row_count = number;
        wf_type_row_link(eng, number);
    }
    else
    {
        wf_fail_cold(eng, "more than 16383 enumerated, aligned, atomic and deeply qualified types in one unit");
    }
    return number;
}

// The type of the row with this content.
BUSTER_WF_PRESERVE_COLD
static WfType wf_type_row_cold(WfEngine* eng, WfTypeRow row)
{
    uint32_t at = eng->types->heads[wf_type_row_slot(&row)];
    while (at != 0u && memcmp(&eng->types->slots[at].row, &row, sizeof(row)) != 0)
    {
        at = eng->types->slots[at].next;
    }
    if (at == 0u)
    {
        at = wf_type_row_add_cold(eng, &row);
    }
    return wf_type_make(row.word, at != 0u ? BUSTER_WF_TYPE_ROW | at : 0u);
}

static inline const WfTypeRow* wf_type_row_of(const WfEngine* eng, uint32_t code)
{
    return &eng->types->slots[code & BUSTER_WF_TYPE_NUMBER_MASK].row;
}

// The kind of a type's row, WF_ROW_NONE for a type in place.
static inline WfTypeRowKind wf_type_kind(const WfEngine* eng, WfType t)
{
    return (t.code & BUSTER_WF_TYPE_ROW) != 0u ? (WfTypeRowKind)wf_type_row_of(eng, t.code)->kind : WF_ROW_NONE;
}

static inline bool wf_struct_is_late(const WfEngine* eng, uint32_t sid);

// The word of enum number's integer type, or BUSTER_WF_ENUM_OPEN if its body comes behind what is being read.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_enum_word_cold(const WfEngine* eng, uint32_t number)
{
    const WfEnumInfo* const info = &eng->types->slots[number].info;
    const bool late = info->struct_id != 0u &&
                      ((eng->late_clock != 0u && info->held_back >= eng->late_clock) || wf_struct_is_late(eng, info->struct_id));
    return late ? BUSTER_WF_ENUM_OPEN : info->word;
}

// The word that a type has now: that of an enum which was declared before its body is its integer type's once the body
// has been read (#6225), what a pointer of more than seven levels points to is a pointer (#6077), and what an `_Atomic`
// pointer points to is what it does without `_Atomic` (#5754). The struct number that stands for it says so.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_ty_fresh_cold(const WfEngine* eng, uint32_t t)
{
    uint32_t fresh = t;
    uint32_t number = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    while (number != 0u && number <= eng->struct_count)
    {
        const WfStructInfo* const si = &eng->structs[number];
        const uint32_t stands_in = si->overlap_flags & BUSTER_WF_STRUCT_STANDS_IN;
        const uint32_t rest = fresh & ~(BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_SID_MASK);
        uint32_t next = 0u;
        if (stands_in == BUSTER_WF_STRUCT_STANDS_IN)
        {
            const uint32_t pointer = si->vec_elem_ty;
            const uint32_t function = wf_ty_fn_type_of_fnptr(pointer);
            fresh = rest | (wf_ty_is_void_pointer(pointer) ? wf_ty_void() : function != pointer ? function : wf_ty_pointee_word(eng, pointer));
            // That can be such a number again: an enum's without its body yet, or a pointer's of more than seven levels.
            const bool numbered = function == pointer && (fresh & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
            next = numbered ? (fresh & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT : 0u;
        }
        else if (stands_in == BUSTER_WF_STRUCT_IS_POINTER)
        {
            fresh = rest | si->vec_elem_ty;
        }
        else if (stands_in == BUSTER_WF_STRUCT_IS_ENUM)
        {
            const uint32_t word = wf_enum_word_cold(eng, si->vec_elem_ty >> BUSTER_WF_TY_ID_SHIFT);
            fresh = word != BUSTER_WF_ENUM_OPEN ? rest | word : fresh;
        }
        // A number's word is written once, when it is made, so it names only smaller ones, and this ends at the latest after 8,191 turns.
        number = next < number ? next : 0u;
    }
    return fresh;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_fresh(const WfEngine* eng, uint32_t t)
{
    const uint32_t kind = t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY);
    return BUSTER_UNLIKELY(eng->stand_in_count != 0u) && kind == BUSTER_WF_TY_STRUCT ? wf_ty_fresh_cold(eng, t) : t;
}

// The bits of WfStructInfo.lazy_flags for structure SID, which holds a half-precision type of this kind, or none.
static inline uint8_t wf_struct_half_float_flags(WfEngine* eng, uint32_t sid, uint32_t kind)
{
    if (kind != 0u)
    {
        const uint32_t span = eng->half_float_span;
        const uint32_t first = span != 0u && eng->half_float_first < sid ? eng->half_float_first : sid;
        const uint32_t end = span != 0u && eng->half_float_first + span > sid + 1u ? eng->half_float_first + span : sid + 1u;
        eng->half_float_first = first;
        eng->half_float_span = end - first;
    }
    return (uint8_t)(kind << BUSTER_WF_STRUCT_HF_SHIFT);
}

static inline uint32_t wf_new_struct_sid(WfEngine* eng);

// The word of a pointer to a type whose word has no room for one more level: to the struct number that stands for that
// type, one number for each word. It has a pointer's size, so that such pointers step as others do.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_ty_deep_pointer_cold(WfEngine* eng, uint32_t to)
{
    uint32_t sid = eng->stand_in_count != 0u ? eng->struct_count : 0u;
    while (sid != 0u && ((eng->structs[sid].overlap_flags & BUSTER_WF_STRUCT_STANDS_IN) != BUSTER_WF_STRUCT_IS_POINTER || eng->structs[sid].vec_elem_ty != to))
    {
        sid -= 1u;
    }
    if (sid == 0u)
    {
        sid = wf_new_struct_sid(eng);
        if (sid != 0u)
        {
            const uint32_t hf = BUSTER_UNLIKELY(eng->has_half_float_typedef) ? wf_ty_hf_kind(eng, to) : 0u;
            eng->structs[sid] = (WfStructInfo){
                .size = 8u,
                .align = 8u,
                .vec_elem_ty = to,
                .lazy_flags = wf_struct_half_float_flags(eng, sid, hf),
                .overlap_flags = BUSTER_WF_STRUCT_IS_POINTER,
                .complete = true,
            };
            eng->stand_in_count += 1u;
        }
    }
    return BUSTER_WF_TY_DEEP_POINTER | (sid << BUSTER_WF_TY_ID_SHIFT);
}

// The word of a pointer to a type with word to.
static inline __attribute__((always_inline)) uint32_t wf_ty_pointer_to(WfEngine* eng, uint32_t to)
{
    const uint32_t word = wf_ty_ptr(to, 0u);
    return BUSTER_UNLIKELY(word == BUSTER_WF_TY_DEEP_POINTER) ? wf_ty_deep_pointer_cold(eng, to) : word;
}

// ---------------------------------------------------------------------------
// Atomic types that need more than a mark (#5754)
// ---------------------------------------------------------------------------

// Whether the unit has an `_Atomic` type but for the integers of up to 8 bytes, float and double. Only then can an operand be
// an object that wf_emit_atomic_read_cold reads, and only then does anything ask.
static inline __attribute__((always_inline)) bool wf_has_atomic_objects(const WfEngine* eng)
{
    return (eng->ptr_assign_cold & BUSTER_WF_TY_STRUCT) != 0u;
}

// Whether the struct number is an atomic type's: vec_elem_ty is then the word of the type without `_Atomic`.
static inline bool wf_si_is_atomic(const WfStructInfo* si)
{
    const uint32_t kind = BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY;
    return (si->vec_elem_ty & kind) == BUSTER_WF_TY_STRUCT && !si->is_vector && (si->overlap_flags & BUSTER_WF_STRUCT_STANDS_IN) == 0u;
}

// An `_Atomic` struct, union, complex or vector type. It has the members of the type that it is made of, and more bytes
// where that one's aren't a power of two up to 16.
static inline bool wf_ty_is_atomic_record(const WfEngine* eng, uint32_t t)
{
    const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    return (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT && sid <= eng->struct_count &&
           wf_si_is_atomic(&eng->structs[sid]);
}

// The word of the value of an object with word t (C17 6.3.2.1p2): without `_Atomic`. A bit-field, whose word has its width where
// the mark is, stays as it is.
static inline uint32_t wf_ty_unatomic(const WfEngine* eng, uint32_t t)
{
    const bool numbered = wf_has_atomic_objects(eng) && (wf_ty_is_atomic_pointer(t) || wf_ty_is_atomic_record(eng, t));
    return BUSTER_UNLIKELY(numbered)  ? eng->structs[(t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT].vec_elem_ty
           : wf_ty_is_bitfield(t) ? t
                                  : wf_ty_strip_atomic(t);
}

// The word of the `_Atomic` pointer that is one with word pointer otherwise, with one struct number for each.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_ty_atomic_pointer_cold(WfEngine* eng, uint32_t pointer)
{
    uint32_t sid = eng->stand_in_count != 0u ? eng->struct_count : 0u;
    while (sid != 0u && ((eng->structs[sid].overlap_flags & BUSTER_WF_STRUCT_STANDS_IN) != BUSTER_WF_STRUCT_STANDS_IN || eng->structs[sid].vec_elem_ty != pointer))
    {
        sid -= 1u;
    }
    if (sid == 0u)
    {
        sid = wf_new_struct_sid(eng);
        if (sid != 0u)
        {
            const uint32_t hf = BUSTER_UNLIKELY(eng->has_half_float_typedef) ? wf_ty_hf_kind(eng, pointer) : 0u;
            eng->structs[sid] = (WfStructInfo){
                .size = 8u,
                .align = 8u,
                .vec_elem_ty = pointer,
                .lazy_flags = wf_struct_half_float_flags(eng, sid, hf),
                .overlap_flags = BUSTER_WF_STRUCT_STANDS_IN,
                .complete = true,
            };
            eng->stand_in_count += 1u;
        }
    }
    return BUSTER_WF_TY_DEEP_POINTER | BUSTER_WF_TY_PUNSIGNED | (sid << BUSTER_WF_TY_ID_SHIFT);
}

// T, or the word that it has with the body of the enum in it, wherever that stands: what two words of one type that are older and newer than
// the body have in common.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_ty_settled_cold(WfEngine* eng, uint32_t t)
{
    const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    uint32_t result = t;
    if (eng->stand_in_count != 0u && (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT && sid <= eng->struct_count &&
        (eng->structs[sid].overlap_flags & (BUSTER_WF_STRUCT_IS_ENUM | BUSTER_WF_STRUCT_IS_POINTER)) == BUSTER_WF_STRUCT_IS_ENUM)
    {
        const uint32_t word = eng->types->slots[eng->structs[sid].vec_elem_ty >> BUSTER_WF_TY_ID_SHIFT].info.word;
        result = word != BUSTER_WF_ENUM_OPEN ? word : result;
        for (uint32_t level = 0u; word != BUSTER_WF_ENUM_OPEN && level < (t & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT; level += 1u)
        {
            result = wf_ty_pointer_to(eng, result);
        }
    }
    return result;
}

// What a row is made of.
static inline WfType wf_type_row_part(const WfEngine* eng, const WfTypeRow* row)
{
    return wf_type_make(wf_ty_fresh(eng, row->of_word), row->of_code);
}

// ---------------------------------------------------------------------------
// Enums
// ---------------------------------------------------------------------------

// A new enum, whose number is its row's; 0 with the unit failed.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_enum_new_cold(WfEngine* eng)
{
    const WfTypeRow row = {
        .kind = WF_ROW_ENUM,
        .number = eng->type_row_count + 1u,
    };
    const uint32_t number = wf_type_row_add_cold(eng, &row);
    eng->types->slots[number].info = (WfEnumInfo){ .word = BUSTER_WF_ENUM_OPEN };
    eng->types->slots[number].enum_align = 0u;
    return number;
}

BUSTER_WF_PRESERVE_COLD static WfType wf_type_aligned_to(WfEngine* eng, WfType t, uint32_t align, uint32_t word);

// The type of an enum: its integer type's word once its body has been read. Until then it is an incomplete type with a
// struct number of its own, so that a pointer to it says that its target isn't known (#6225). One with `aligned` is a variant, as a typedef's is.
BUSTER_WF_COLD_OZ
static WfType wf_enum_type(WfEngine* eng, uint32_t number)
{
    WfEnumInfo* const info = &eng->types->slots[number].info;
    if (BUSTER_UNLIKELY(info->word == BUSTER_WF_ENUM_OPEN && info->struct_id == 0u && number != 0u))
    {
        const uint32_t sid = wf_new_struct_sid(eng);
        if (sid != 0u)
        {
            eng->structs[sid].overlap_flags = BUSTER_WF_STRUCT_IS_ENUM;
            eng->structs[sid].vec_elem_ty = number << BUSTER_WF_TY_ID_SHIFT;
            info->struct_id = sid;
            eng->stand_in_count += 1u;
        }
    }
    const uint32_t incomplete = BUSTER_WF_TY_STRUCT | (info->struct_id << BUSTER_WF_TY_ID_SHIFT);
    const uint32_t word = info->struct_id != 0u ? wf_enum_word_cold(eng, number) : info->word;
    const WfType type = wf_type_make(word != BUSTER_WF_ENUM_OPEN ? word : incomplete, number != 0u ? BUSTER_WF_TYPE_ROW | number : 0u);
    const uint32_t align = eng->types->slots[number].enum_align;
    return BUSTER_UNLIKELY(align != 0u) && word != BUSTER_WF_ENUM_OPEN ? wf_type_aligned_to(eng, type, 1u << (align - 1u), word) : type;
}

// Gives the names whose type is the enum with struct number sid, which its body completes now, the word of its integer
// type: the typedefs, functions and objects that were declared before it.
BUSTER_WF_PRESERVE_COLD
static void wf_enum_refresh_names_cold(WfEngine* eng, uint32_t sid, uint32_t word)
{
    const uint64_t old = (uint64_t)(BUSTER_WF_TY_STRUCT | (sid << BUSTER_WF_TY_ID_SHIFT)) << 8;
    const uint64_t mask = (uint64_t)BUSTER_WF_TY_MASK << 8;
    const __m512i row = _mm512_set1_epi16((short)BUSTER_WF_TYPE_ROW);
    for (uint32_t from = 0u; from <= eng->ident_count; from += 32u)
    {
        // ident_cap is a multiple of 32, and what lies behind the last identifier isn't looked at.
        const uint32_t left = eng->ident_count + 1u - from;
        const __m512i codes = _mm512_load_si512((const void*)(eng->ident_ty_extra + from));
        for (uint32_t rows = _bzhi_u32(_mm512_test_epi16_mask(codes, row), left < 32u ? left : 32u); rows != 0u; rows &= rows - 1u)
        {
            const uint32_t id = from + _tzcnt_u32(rows);
            const WfBind bind = eng->binds[id];
            if ((bind & mask) == old)
            {
                // An object that was placed without a size moves at the end of the unit (wf_place_late_objects_cold).
                wf_set_bind(eng, id, (bind & ~mask) | ((uint64_t)word << 8));
            }
        }
    }
    for (uint32_t i = 1u; i <= eng->lazy_proto_count; i += 1u)
    {
        WfLazyProto* const proto = &eng->lazy_protos[i];
        proto->ret_type = proto->ret_type == (uint32_t)(old >> 8) ? word : proto->ret_type;
    }
}

// The body of an enum has been read: word is its integer type's.
BUSTER_WF_COLD_OZ
static WfType wf_enum_complete_cold(WfEngine* eng, uint32_t number, uint32_t word)
{
    WfEnumInfo* const info = &eng->types->slots[number].info;
    const uint32_t sid = info->struct_id;
    if (BUSTER_UNLIKELY(sid != 0u))
    {
        // The queued bodies stand before this one. One that is held back or read by the optimizer finds out by the clock.
        if (eng->local_scope_depth == 0u && eng->undo_count == 0u)
        {
            wf_flush_queued_fns(eng);
        }
        info->held_back = eng->inl_def_count;
#if BUSTER_WF_OPT
        wf_opt_struct_completes(eng, sid, 0u);
#endif
    }
    info->word = word;
    if (BUSTER_UNLIKELY(sid != 0u))
    {
        eng->structs[sid].size = 1u << (word & BUSTER_WF_TY_SIZE_MASK);
        eng->structs[sid].align = eng->structs[sid].size;
        eng->structs[sid].complete = 1u;
        wf_enum_refresh_names_cold(eng, sid, word);
    }
    return wf_enum_type(eng, number);
}

// ---------------------------------------------------------------------------
// Taking a type apart
// ---------------------------------------------------------------------------

BUSTER_WF_PRESERVE_COLD
static WfTypeCode wf_type_own_quals_cold(const WfEngine* eng, WfTypeCode code)
{
    // Only an array's and an aligned array's are further in.
    while ((code & BUSTER_WF_TYPE_ROW) != 0u && (wf_type_row_of(eng, code)->kind == WF_ROW_ARRAY || wf_type_row_of(eng, code)->kind == WF_ROW_ALIGNED))
    {
        code = wf_type_row_of(eng, code)->of_code;
    }
    WfTypeCode quals = code & BUSTER_WF_TYPE_OWN;
    if ((code & BUSTER_WF_TYPE_ROW) != 0u)
    {
        const WfTypeRow* const row = wf_type_row_of(eng, code);
        quals = row->kind == WF_ROW_QUALIFIED ? _pdep_u32(row->quals, BUSTER_WF_TYPE_OWN) : 0u;
    }
    return quals;
}

static inline bool wf_type_is_array(WfType t)
{
    return (t.word & BUSTER_WF_TY_ARRAY) != 0u;
}

static inline bool wf_type_is_pointer(WfType t)
{
    return (t.word & BUSTER_WF_TY_PTR_MASK) != 0u && (t.word & BUSTER_WF_TY_ARRAY) == 0u;
}

static WfType wf_type_array_remake(WfEngine* eng, const WfTypeRow* array, WfType element);
static WfType wf_type_array_rebuild(WfEngine* eng, WfType t, uint32_t arrays, WfType element);
static inline uint32_t wf_type_alignment(WfEngine* eng, WfType t);
static WfType wf_type_qualify(WfEngine* eng, WfType t, uint32_t quals);

// What lies in t behind at most limit arrays that have rows. arrays is how many there were.
static WfType wf_type_innermost(const WfEngine* eng, WfType t, uint32_t limit, uint32_t* arrays)
{
    uint32_t n = 0u;
    while (n < limit && wf_type_kind(eng, t) == WF_ROW_ARRAY)
    {
        t = wf_type_row_part(eng, wf_type_row_of(eng, t.code));
        n += 1u;
    }
    *arrays = n;
    return t;
}

// The type without its own `const`, `volatile` and `restrict`: an array's elements without theirs.
static WfType wf_type_plain(WfEngine* eng, WfType t)
{
    WfType result = t;
    if (BUSTER_LIKELY((t.code & BUSTER_WF_TYPE_ROW) == 0u))
    {
        result.code = t.code & ~BUSTER_WF_TYPE_OWN;
    }
    else if (wf_type_own_quals(eng, t.code) != 0u)
    {
        // An array's are its innermost elements'.
        uint32_t arrays = 0u;
        const WfType inner = wf_type_innermost(eng, t, UINT32_MAX, &arrays);
        const bool in_row = (inner.code & BUSTER_WF_TYPE_ROW) != 0u;
        WfType plain = in_row ? wf_type_row_part(eng, wf_type_row_of(eng, inner.code)) : wf_type_make(inner.word, inner.code & ~BUSTER_WF_TYPE_OWN);
        plain.word = inner.word;
        result = wf_type_array_rebuild(eng, t, arrays, plain);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD static WfType wf_type_aligned_to(WfEngine* eng, WfType t, uint32_t align, uint32_t word);

// The type with this code and word, its rows restamped for word. An evaluated typeof operand gives its type a word whose
// variable sizes carry the slots that code computed, where the rows of wf_walk_type still have BUSTER_WF_VLA_UNKNOWN.
BUSTER_WF_PRESERVE_COLD
static WfType wf_type_reword_cold(WfEngine* eng, WfTypeCode code, uint32_t word)
{
    // Each row refers to an earlier one. Save the changed prefix, then intern its replacement from
    // the inside out. A long declarator uses space proportional to the unit's type rows, not C stack frames.
    WfType local[32];
    WfType* path = local;
    const size_t bytes = (size_t)eng->type_row_count * sizeof(*path);
    uint32_t depth = 0u;
    while ((code & BUSTER_WF_TYPE_ROW) != 0u)
    {
        const WfTypeRow old = *wf_type_row_of(eng, code);
        if (old.kind == WF_ROW_ENUM || old.word == word)
        {
            break;
        }
        if (BUSTER_UNLIKELY(depth == sizeof(local) / sizeof(local[0])))
        {
            void* const space = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (space == MAP_FAILED)
            {
                wf_fail_cold(eng, "no memory for the evaluated type");
                break;
            }
            path = (WfType*)space;
            memcpy(path, local, sizeof(local));
        }
        path[depth++] = wf_type_make(word, code);
        code = old.of_code;
        if (old.kind == WF_ROW_ARRAY || old.kind == WF_ROW_FUNCTION)
        {
            const uint32_t id = old.kind == WF_ROW_ARRAY ? wf_ty_arr_id(word) : (word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            word = wf_ty_fresh(eng, id != 0u && id <= eng->arr_count ? eng->arr_info[id].elem_type : old.of_word);
        }
        else if (old.kind == WF_ROW_ATOMIC)
        {
            word = wf_ty_unatomic(eng, word);
        }
        else if (old.kind == WF_ROW_POINTER)
        {
            word = wf_ty_is_fnptr(word) && (word & BUSTER_WF_TY_SIZE_MASK) == 3u ? wf_ty_fn_type_of_fnptr(word) : wf_ty_deref_ext(eng, word);
        }
        else if (old.kind == WF_ROW_ALIGNED && old.word != old.of_word)
        {
            word = old.of_word;
        }
    }
    WfType result = wf_type_make(word, code);
    while (depth != 0u && !eng->failed)
    {
        const WfType parent = path[--depth];
        WfTypeRow row = *wf_type_row_of(eng, parent.code);
        if (row.kind == WF_ROW_ARRAY || row.kind == WF_ROW_FUNCTION)
        {
            const uint32_t id = row.kind == WF_ROW_ARRAY ? wf_ty_arr_id(parent.word) : (parent.word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            if (id != 0u && id <= eng->arr_count)
            {
                row.number = id;
            }
        }
        row.word = parent.word;
        row.of_word = result.word;
        row.of_code = (uint16_t)result.code;
        result = wf_type_row_cold(eng, row);
    }
    if (path != local)
    {
        (void)munmap(path, bytes);
    }
    return result;
}

// The unqualified, non-atomic version of t for C23 typeof_unqual (6.7.2.5p4): strips top-level const,
// volatile, restrict (recursively from array element types per 6.7.3p10) and, for non-array types,
// top-level _Atomic. Nested qualifiers (pointee qualifiers, element _Atomic, member qualifiers) and
// typedef alignment attributes are preserved (matching Clang 23).
BUSTER_WF_PRESERVE_COLD
static WfType wf_type_unqual_cold(WfEngine* eng, WfType t)
{
    WfType result = wf_type_plain(eng, t);
    if (!wf_type_is_array(result))
    {
        const bool aligned = wf_type_kind(eng, result) == WF_ROW_ALIGNED;
        const uint32_t align = aligned ? wf_type_row_of(eng, result.code)->number : 0u;
        const WfType base = aligned ? wf_type_row_part(eng, wf_type_row_of(eng, result.code)) : result;
        WfType unatomic = base;
        bool stripped_atomic = false;
        if (wf_type_kind(eng, base) == WF_ROW_ATOMIC)
        {
            unatomic = wf_type_row_part(eng, wf_type_row_of(eng, base.code));
            stripped_atomic = true;
        }
        else
        {
            const uint32_t uword = wf_ty_unatomic(eng, base.word);
            if (uword != base.word)
            {
                unatomic = wf_type_make(uword, base.code);
                stripped_atomic = true;
            }
        }
        if (stripped_atomic)
        {
            result = aligned ? wf_type_aligned_to(eng, unatomic, align, unatomic.word) : unatomic;
        }
    }
    return result;
}

// The plain type of a variant, and its unqualified one: what tells whether two types are the same.
static WfType wf_type_canonical(WfEngine* eng, WfType t)
{
    WfType result = wf_type_plain(eng, t);
    if (BUSTER_UNLIKELY(wf_type_kind(eng, result) == WF_ROW_ALIGNED))
    {
        result = wf_type_row_part(eng, wf_type_row_of(eng, result.code));
    }
    return result;
}

// Whether the array t was declared with `[0]`.
static bool wf_type_array_has_none(const WfEngine* eng, WfType t)
{
    return (eng->arr_ht_slots[wf_ty_arr_id(t.word)] & BUSTER_WF_ARRAY_NONE) != 0u;
}

// Whether an array's type says how many elements it has: `[]` doesn't, and `[0]` does.
static bool wf_type_array_is_counted(const WfEngine* eng, WfType t)
{
    return eng->arr_info[wf_ty_arr_id(t.word)].elem_count != 0u || wf_type_array_has_none(eng, t);
}

// An array's element, with the array's qualifiers.
static WfType wf_type_element(WfEngine* eng, WfType t)
{
    WfTypeCode quals = 0u;
    while (wf_type_kind(eng, t) == WF_ROW_QUALIFIED || wf_type_kind(eng, t) == WF_ROW_ALIGNED)
    {
        const WfTypeRow* const row = wf_type_row_of(eng, t.code);
        quals |= _pdep_u32(row->quals, BUSTER_WF_TYPE_OWN);
        t = wf_type_row_part(eng, row);
    }
    const WfType element = wf_type_kind(eng, t) == WF_ROW_ARRAY ? wf_type_row_part(eng, wf_type_row_of(eng, t.code)) : wf_type_make(wf_ty_deref_ext(eng, t.word), t.code);
    return quals == 0u ? element : wf_type_qualify(eng, element, quals);
}

// The code of what a pointer in place points to. Behind a pointer to an array or a function in place nothing is qualified.
static inline __attribute__((always_inline)) WfTypeCode wf_type_code_target(WfTypeCode code)
{
    return (code & BUSTER_WF_TYPE_MARK) | ((code & BUSTER_WF_TYPE_BELOW) >> 1);
}

// What `*` designates: the target of a pointer, or an array's element.
BUSTER_WF_TAIL_COLD
static WfType wf_type_target(WfEngine* eng, WfType t)
{
    WfType result;
    if (!wf_type_is_array(t) && (t.code & BUSTER_WF_TYPE_ROW) != 0u)
    {
        // The pointer behind its qualifiers, its alignment and `_Atomic`, which can be one in place.
        while (wf_type_kind(eng, t) != WF_ROW_POINTER && (t.code & BUSTER_WF_TYPE_ROW) != 0u)
        {
            t = wf_type_row_part(eng, wf_type_row_of(eng, t.code));
        }
    }
    if (wf_type_is_array(t))
    {
        result = wf_type_element(eng, t);
    }
    else if ((t.code & BUSTER_WF_TYPE_ROW) == 0u)
    {
        const bool function = wf_ty_is_fnptr(t.word) && (t.word & BUSTER_WF_TY_SIZE_MASK) == 3u;
        // The word of a `void *` doesn't say what it points to, and wf_ty_deref gives `char` (#6157).
        const uint32_t word = function ? wf_ty_fn_type_of_fnptr(t.word) : wf_ty_is_void_pointer(t.word) ? wf_ty_void() : wf_ty_deref_ext(eng, t.word);
        result = wf_type_make(word, wf_type_code_target(t.code));
    }
    else
    {
        result = wf_type_row_part(eng, wf_type_row_of(eng, t.code));
    }
    return result;
}

// What a function of type t returns, without its own qualifiers (C17 6.7.6.3p5).
static WfType wf_type_result(const WfEngine* eng, WfType t)
{
    // `typedef int F(int) __attribute__((aligned(64)));` is a variant of the function's type.
    t = BUSTER_UNLIKELY(wf_type_kind(eng, t) == WF_ROW_ALIGNED) ? wf_type_row_part(eng, wf_type_row_of(eng, t.code)) : t;
    const uint32_t id = (t.word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    return wf_type_kind(eng, t) == WF_ROW_FUNCTION ? wf_type_row_part(eng, wf_type_row_of(eng, t.code))
                                                   : wf_type_make(id <= eng->arr_count ? wf_ty_fresh(eng, eng->arr_info[id].elem_type) : 2u, t.code);
}

// ---------------------------------------------------------------------------
// Making a type
// ---------------------------------------------------------------------------

// The code of a pointer in place to a type with this one.
static inline __attribute__((always_inline)) uint32_t wf_type_code_pointer(WfTypeCode code)
{
    return (code & BUSTER_WF_TYPE_MARK) | (((uint32_t)code << 1) & BUSTER_WF_TYPE_BELOW);
}

// The type of a pointer to t whose code doesn't fit in place. word is the pointer's.
BUSTER_WF_PRESERVE_COLD
static WfType wf_type_pointer_row_cold(WfEngine* eng, WfType t, uint32_t word)
{
    return wf_type_row_cold(eng, (WfTypeRow){
                                     .word = word,
                                     .of_word = t.word,
                                     .of_code = (uint16_t)t.code,
                                     .kind = WF_ROW_POINTER,
                                 });
}

// Whether t is no pointer, array or qualified function type and has no row: then a pointer to it is in place.
static inline __attribute__((always_inline)) bool wf_type_is_shallow(WfType t)
{
    // In one go: headers have both, in no order.
    const uint32_t deep = (t.word & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) | (t.code & (BUSTER_WF_TYPE_ROW | BUSTER_WF_TYPE_LAST));
    const uint32_t qualified_function = (uint32_t)(t.code != 0u) & (uint32_t)wf_ty_is_fn_type(t.word);
    return (deep | qualified_function) == 0u;
}

// Whether a pointer to t, with this word, has a row.
static inline __attribute__((always_inline)) bool wf_type_pointer_is_cold(WfType t)
{
    // In one go: header by header the answers differ, and the predictor has little to go by.
    const uint32_t deep = (uint32_t)((t.code & (BUSTER_WF_TYPE_ROW | BUSTER_WF_TYPE_LAST)) != 0u) | (uint32_t)((t.word & BUSTER_WF_TY_PTR_MASK) == BUSTER_WF_TY_PTR_MASK) |
                          ((uint32_t)wf_ty_is_fnptr(t.word) & (uint32_t)((t.word & BUSTER_WF_TY_SIZE_MASK) == 0u));
    // Nothing is qualified behind a pointer to an array or a function.
    const uint32_t qualified = (uint32_t)((t.code & ~BUSTER_WF_TYPE_MARK) != 0u) & ((uint32_t)wf_type_is_array(t) | (uint32_t)wf_ty_is_fn_type(t.word));
    return (deep | qualified) != 0u;
}

// wf_type_pointer_to for the few types that aren't shallow.
static __attribute__((noinline)) uint64_t wf_type_pointer_to_deep(WfEngine* eng, uint32_t target, uint32_t code)
{
    const WfType t = wf_type_make(target, code);
    const uint32_t word = wf_ty_pointer_to(eng, t.word);
    WfType result = wf_type_make(word, wf_type_code_pointer(t.code));
    if (BUSTER_UNLIKELY(wf_type_pointer_is_cold(t)))
    {
        result = wf_type_pointer_row_cold(eng, t, word);
    }
    return wf_type_pack(result);
}

static inline __attribute__((always_inline)) WfType wf_type_pointer_to(WfEngine* eng, WfType t)
{
    return BUSTER_LIKELY(wf_type_is_shallow(t)) ? wf_type_make(wf_ty_ptr(t.word, 0u), wf_type_code_pointer(t.code))
                                                : wf_type_unpack(wf_type_pointer_to_deep(eng, t.word, t.code));
}

// The array with array's number and its elements of type element, which differ in their qualifiers alone.
static WfType wf_type_array_remake(WfEngine* eng, const WfTypeRow* array, WfType element)
{
    WfType result = wf_type_make(array->word, element.code);
    if ((element.code & BUSTER_WF_TYPE_ROW) != 0u)
    {
        result = wf_type_row_cold(eng, (WfTypeRow){
                                           .word = array->word,
                                           .of_word = element.word,
                                           .of_code = element.code,
                                           .kind = WF_ROW_ARRAY,
                                           .number = array->number,
                                       });
    }
    return result;
}

// t with element in place of what lies behind its outer arrays, as many as arrays says, which all have rows.
static WfType wf_type_array_rebuild(WfEngine* eng, WfType t, uint32_t arrays, WfType element)
{
    WfType result = element;
    for (uint32_t n = arrays; n > 0u; n -= 1u)
    {
        uint32_t outside;
        const WfType array = wf_type_innermost(eng, t, n - 1u, &outside);
        result = wf_type_array_remake(eng, wf_type_row_of(eng, array.code), result);
    }
    return result;
}

// An atomic t (C17 6.7.2.4, 6.7.3). Its word says so, and that is all an arithmetic type needs that isn't complex. A pointer,
// a struct, a union, an enum and a complex type have a row, too.
BUSTER_WF_PRESERVE_COLD
static WfType wf_type_atomic_of(WfEngine* eng, WfType t)
{
    const WfTypeCode quals = wf_type_own_quals(eng, t.code);
    const WfType plain = wf_type_plain(eng, t);
    WfType result = plain;
    if (wf_type_kind(eng, plain) != WF_ROW_ATOMIC && !wf_type_is_array(plain) && !wf_ty_is_fn_type(plain.word))
    {
        const uint32_t word = wf_atomic_adjust_type_cold(eng, plain.word);
        const bool in_word = wf_ty_is_atomic(word) && (plain.code & BUSTER_WF_TYPE_ROW) == 0u;
        result = in_word ? wf_type_make(word, plain.code)
                         : wf_type_row_cold(eng, (WfTypeRow){
                                                     .word = word,
                                                     .of_word = plain.word,
                                                     .of_code = plain.code,
                                                     .kind = WF_ROW_ATOMIC,
                                                 });
    }
    return wf_type_qualify(eng, result, quals);
}

BUSTER_WF_PRESERVE_COLD
static uint64_t wf_type_qualify_cold(WfEngine* eng, uint32_t word, uint32_t code, uint32_t quals)
{
    const WfType t = wf_type_make(word, code);
    const WfType whole = (quals & BUSTER_WF_TYPE_ATOMIC) != 0u ? wf_type_atomic_of(eng, t) : t;
    const uint32_t own = quals & BUSTER_WF_TYPE_OWN;
    // An array's go to its innermost elements.
    uint32_t arrays = 0u;
    WfType result = wf_type_innermost(eng, whole, UINT32_MAX, &arrays);
    const WfTypeRowKind kind = wf_type_kind(eng, result);
    if (wf_ty_is_fn_type(result.word))
    {
        // C17 6.7.3p9 leaves a qualified function type undefined, and both compilers ignore the qualifier.
    }
    else if (kind == WF_ROW_NONE)
    {
        result.code |= own;
    }
    else if (own != 0u)
    {
        const uint32_t all = own | wf_type_own_quals(eng, result.code);
        const WfType plain = kind == WF_ROW_QUALIFIED ? wf_type_row_part(eng, wf_type_row_of(eng, result.code)) : result;
        result = wf_type_row_cold(eng, (WfTypeRow){
                                           .word = result.word,
                                           .of_word = plain.word,
                                           .of_code = plain.code,
                                           .kind = WF_ROW_QUALIFIED,
                                           .quals = (uint8_t)_pext_u32(all, BUSTER_WF_TYPE_OWN),
                                       });
    }
    return wf_type_pack(wf_type_array_rebuild(eng, whole, arrays, result));
}

// t with quals too, BUSTER_WF_TYPE_*'s own ones and ATOMIC. An array's go to its elements (C17 6.7.3p9).
static inline __attribute__((always_inline)) WfType wf_type_qualify(WfEngine* eng, WfType t, uint32_t quals)
{
    WfType result = t;
    if (quals != 0u)
    {
        const bool in_place = ((t.code | quals) & (BUSTER_WF_TYPE_ROW | BUSTER_WF_TYPE_ATOMIC)) == 0u && !wf_ty_is_fn_type(t.word);
        result = BUSTER_LIKELY(in_place) ? wf_type_make(t.word, t.code | quals) : wf_type_unpack(wf_type_qualify_cold(eng, t.word, t.code, quals));
    }
    return result;
}

// The qualifier that a token stands for, of wf_type_qualify's; 0 for any other token. `_Atomic` has `auto`'s kind.
static const uint16_t wf_type_qual_lut[256] = {
    [WF_TOK_KW_CONST] = BUSTER_WF_TYPE_CONST,
    [WF_TOK_KW_VOLATILE] = BUSTER_WF_TYPE_VOLATILE,
    [WF_TOK_KW_RESTRICT] = BUSTER_WF_TYPE_RESTRICT,
    [WF_TOK_KW_AUTO] = BUSTER_WF_TYPE_ATOMIC,
};

static inline __attribute__((always_inline)) uint32_t wf_type_qual_of(uint8_t kind)
{
    return wf_type_qual_lut[kind];
}

// Whether `restrict` may qualify a type (C17 6.7.3p2): a pointer to an object, or an array of them.
BUSTER_WF_PRESERVE_COLD
static bool wf_type_takes_restrict(WfEngine* eng, WfType t)
{
    uint32_t arrays = 0u;
    const WfType inner = wf_type_innermost(eng, t, UINT32_MAX, &arrays);
    return (inner.word & BUSTER_WF_TY_PTR_MASK) != 0u && !wf_ty_is_fn_type(inner.word) && !wf_ty_is_fn_type(wf_type_target(eng, inner).word);
}

// What the token of kind k, a `*` or a qualifier behind the type t, makes of it.
static inline __attribute__((always_inline)) WfType wf_type_read(WfEngine* eng, WfType t, uint8_t k)
{
    if (BUSTER_UNLIKELY(k == WF_TOK_KW_RESTRICT) && !wf_type_takes_restrict(eng, t))
    {
        wf_fail_cold(eng, "restrict on a type that isn't a pointer to an object"); // C17 6.7.3p2
    }
    return k == WF_TOK_STAR ? wf_type_pointer_to(eng, t) : wf_type_qualify(eng, t, wf_type_qual_of(k));
}

// What wf_type_array_of takes for a declarator's brackets that have a size, dim: GNU C's `[0]` isn't `[]`.
static inline uint32_t wf_count_of_dim(uint32_t dim)
{
    return dim != 0u ? dim : BUSTER_WF_COUNT_NONE;
}

// How many array dimensions in a row a declarator may have. Every reader keeps them in an array of this size.
#define BUSTER_WF_MAX_DIMS 16u // C17 5.2.4.1 asks for 12

// Adds dim to the nd dimensions of a declarator that dims has, and returns how many there are then. One too many is refused: a type
// without it would be too small (#6078).
static uint32_t wf_dim_add(WfEngine* eng, uint32_t* dims, uint32_t nd, uint32_t dim)
{
    if (nd < BUSTER_WF_MAX_DIMS)
    {
        dims[nd] = dim;
        nd += 1u;
    }
    else
    {
        wf_fail_limit_cold(eng, "a declarator with more than sixteen array dimensions in a row is not supported");
    }
    return nd;
}

// Whether t is an enum whose body hasn't been read.
static inline bool wf_type_is_open_enum(const WfEngine* eng, WfType t)
{
    const bool in_struct_word = (t.word & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_VOID)) == BUSTER_WF_TY_STRUCT;
    return in_struct_word && (eng->structs[(t.word & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT].overlap_flags & BUSTER_WF_STRUCT_STANDS_IN) == BUSTER_WF_STRUCT_IS_ENUM;
}

// An element of an incomplete enum, or one whose alignment its size is no multiple of, which only a typedef's `aligned` can
// give it: the next one would not have it.
BUSTER_WF_PRESERVE_COLD
static void wf_check_element_cold(WfEngine* eng, WfType element)
{
    const uint32_t bytes = wf_type_byte_size(eng, element.word);
    if (wf_type_is_open_enum(eng, element) && wf_checks_on(eng))
    {
        wf_fail_cold(eng, "an array of an enum whose body has not been read");
    }
    else if (bytes != 0u && bytes % wf_type_alignment(eng, element) != 0u && wf_checks_on(eng))
    {
        wf_fail_cold(eng, "an array whose elements have a size that is no multiple of their alignment");
    }
}

// The array whose word has been made (wf_array_word_cold), with the whole type of its elements.
static WfType wf_type_array_with(WfEngine* eng, WfType element, uint32_t word)
{
    WfType result = wf_type_make(word, element.code);
    if (BUSTER_UNLIKELY((element.code & BUSTER_WF_TYPE_ROW) != 0u))
    {
        wf_check_element_cold(eng, element);
        const WfTypeRow array = {
            .word = word,
            .kind = WF_ROW_ARRAY,
            .number = wf_ty_arr_id(word),
        };
        result = wf_type_array_remake(eng, &array, element);
    }
    return result;
}

// The type of the functions that fnptr, the word of a pointer to one, says, returning result.
static WfType wf_type_function_of(WfEngine* eng, WfType result, uint32_t fnptr)
{
    const uint32_t word = wf_ty_fn_type_of_fnptr(fnptr);
    const WfType plain = wf_type_plain(eng, result);
    WfType function = wf_type_make(word, plain.code);
    if (BUSTER_UNLIKELY((plain.code & BUSTER_WF_TYPE_ROW) != 0u))
    {
        function = wf_type_row_cold(eng, (WfTypeRow){
                                             .word = word,
                                             .of_word = plain.word,
                                             .of_code = plain.code,
                                             .kind = WF_ROW_FUNCTION,
                                             .number = (word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT,
                                         });
    }
    return function;
}

// The alignment of a type: its own, or its elements'.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_type_alignment_cold(WfEngine* eng, WfType t)
{
    uint32_t result = 0u;
    while (result == 0u && (t.code & BUSTER_WF_TYPE_ROW) != 0u)
    {
        const WfTypeRow* const row = wf_type_row_of(eng, t.code);
        const bool goes_on = row->kind == WF_ROW_QUALIFIED || row->kind == WF_ROW_ARRAY;
        result = row->kind == WF_ROW_ALIGNED ? row->number : goes_on ? 0u : wf_type_align(eng, wf_ty_fresh(eng, t.word));
        t = goes_on ? wf_type_row_part(eng, row) : t;
    }
    return result != 0u ? result : wf_type_align(eng, t.word);
}

static inline uint32_t wf_type_alignment(WfEngine* eng, WfType t)
{
    return BUSTER_LIKELY((t.code & BUSTER_WF_TYPE_ROW) == 0u) ? wf_type_align(eng, t.word) : wf_type_alignment_cold(eng, t);
}

// The variant of t that is aligned to align, in place of any alignment that t has. word is the variant's: t's own, but for
// a vector, whose struct number has its alignment too.
BUSTER_WF_PRESERVE_COLD
static WfType wf_type_aligned_to(WfEngine* eng, WfType t, uint32_t align, uint32_t word)
{
    const WfTypeCode quals = wf_type_own_quals(eng, t.code);
    WfType result = wf_type_canonical(eng, t);
    if (align != wf_type_alignment(eng, result))
    {
        result = wf_type_row_cold(eng, (WfTypeRow){
                                           .word = word,
                                           .of_word = result.word,
                                           .of_code = result.code,
                                           .kind = WF_ROW_ALIGNED,
                                           .number = align,
                                       });
    }
    return wf_type_qualify(eng, result, quals);
}

// The type of the value that an lvalue of type t has (C17 6.3.2.1p2-4): without qualifiers and `_Atomic`. An array becomes
// a pointer to its first element, and a function a pointer to it.
BUSTER_WF_TAIL_COLD
static WfType wf_type_value(WfEngine* eng, WfType t)
{
    WfType result;
    const bool row = (t.code & BUSTER_WF_TYPE_ROW) != 0u;
    if (BUSTER_LIKELY(!row && !wf_type_is_array(t) && !wf_ty_is_fn_type(t.word) && !wf_ty_is_atomic(t.word)))
    {
        result = wf_type_make(wf_ty_unatomic(eng, t.word), t.code & ~BUSTER_WF_TYPE_OWN);
    }
    else if (wf_type_is_array(t))
    {
        result = wf_type_pointer_to(eng, wf_type_element(eng, t));
    }
    else if (wf_ty_is_fn_type(t.word))
    {
        result = wf_type_pointer_to(eng, t);
    }
    else
    {
        result = wf_type_plain(eng, t);
        const WfType canonical = wf_type_canonical(eng, result);
        if (wf_type_kind(eng, canonical) == WF_ROW_ATOMIC)
        {
            result = wf_type_row_part(eng, wf_type_row_of(eng, canonical.code));
        }
        else if (wf_ty_is_atomic(canonical.word))
        {
            result = wf_type_make(wf_ty_strip_atomic(canonical.word), canonical.code);
        }
    }
    return result;
}

// A parameter's type as its function's type has it (C17 6.7.6.3p7, p8, p15): an array or a function becomes a pointer, and
// its own qualifiers go. `_Atomic` stays.
static WfType wf_type_parameter(WfEngine* eng, WfType t)
{
    return wf_type_is_array(t) || wf_ty_is_fn_type(t.word) ? wf_type_value(eng, t) : wf_type_plain(eng, t);
}

// A signature's word for a parameter whose type has a row, or had one for its own qualifiers alone.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_param_word_row_cold(WfEngine* eng, WfType t)
{
    const WfType plain = wf_type_plain(eng, t);
    return (plain.code & BUSTER_WF_TYPE_ROW) == 0u ? wf_param_word_in_place(plain)
                                                   : BUSTER_WF_TY_VOID | _pdep_u32(plain.code & BUSTER_WF_TYPE_NUMBER_MASK, ~BUSTER_WF_PARAM_WORD_KIND);
}

BUSTER_WF_COLD_OZ
static WfType wf_param_word_of_row_cold(const WfEngine* eng, uint32_t word)
{
    const uint32_t number = _pext_u32(word, ~BUSTER_WF_PARAM_WORD_KIND) & BUSTER_WF_TYPE_NUMBER_MASK;
    const WfTypeRow* const row = &eng->types->slots[number].row;
    const uint32_t integer = wf_enum_word_cold(eng, number);
    const uint32_t enum_word = integer != BUSTER_WF_ENUM_OPEN ? integer : BUSTER_WF_TY_STRUCT | (eng->types->slots[number].info.struct_id << BUSTER_WF_TY_ID_SHIFT);
    return wf_type_make(row->kind == WF_ROW_ENUM ? enum_word : wf_ty_fresh(eng, row->word), BUSTER_WF_TYPE_ROW | number);
}

// ---------------------------------------------------------------------------
// Arithmetic
// ---------------------------------------------------------------------------

// The real floating types by rank (C17 6.3.1.8). By rank and never by format: two of them can have one format.
typedef enum WfFloatRank
{
    WF_FLOAT_RANK_NONE,
    WF_FLOAT_RANK_FLOAT,
    WF_FLOAT_RANK_DOUBLE,
    WF_FLOAT_RANK_LONG_DOUBLE,
    WF_FLOAT_RANK_FLOAT128,
} WfFloatRank;

// A complex type (#5562) is a synthetic struct with no fields: size and alignment of two elements, vec_elem_ty its
// element type (float, double or long double) and is_vector false. Its values live in memory like other aggregates.
static inline bool wf_si_is_complex(const WfStructInfo* si)
{
    return !si->is_vector && si->first_field == 0u &&
           (si->vec_elem_ty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_FLOAT;
}

static inline bool wf_ty_is_complex(const WfEngine* eng, uint32_t ty)
{
    bool result = false;
    if ((ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT)
    {
        const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        result = sid > 0u && sid <= eng->struct_count && wf_si_is_complex(&eng->structs[sid]);
    }
    return result;
}

// The element type of a complex type.
static inline uint32_t wf_complex_elem_ty(const WfEngine* eng, uint32_t ty)
{
    const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    return eng->structs[sid].vec_elem_ty;
}

// A word that two types of lanes, or two complex types, of one kind have both.
static inline uint32_t wf_lanes_key(const WfStructInfo* si)
{
    return (si->vec_elem_ty * UINT32_C(0x9e3779b1) + si->size * 2u + si->is_vector) ^ (si->align << 24);
}

// Whether the type si has the lanes and the alignment of want.
static inline bool wf_has_lanes(const WfStructInfo* si, const WfStructInfo* want)
{
    return si->is_vector == want->is_vector && si->vec_elem_ty == want->vec_elem_ty && si->size == want->size && si->align == want->align &&
           si->first_field == 0u && (si->overlap_flags & BUSTER_WF_STRUCT_STANDS_IN) == 0u;
}

// The vector or complex type that want describes, one struct number for each (#6193). The first 128 of a unit are in
// vec_type_cache, and the others are found behind the last of those.
BUSTER_WF_COLD_OZ
static uint32_t wf_type_with_lanes_cold(WfEngine* eng, WfStructInfo want)
{
    const uint32_t cached = eng->vec_type_count;
    const uint32_t behind = cached == BUSTER_WF_MAX_VEC_TYPES ? eng->vec_type_cache[cached - 1u] + 1u : UINT32_MAX;
    const uint32_t key = wf_lanes_key(&want);
    uint32_t sid = 0u;
    for (uint32_t from = 0u; sid == 0u && from < cached; from += 16u)
    {
        const __mmask16 some = wf_first_rows(cached - from);
        const __m512i keys = _mm512_maskz_loadu_epi32(some, eng->vec_type_key + from);
        for (uint32_t left = _mm512_mask_cmpeq_epi32_mask(some, keys, _mm512_set1_epi32((int)key)); left != 0u && sid == 0u; left &= left - 1u)
        {
            const uint32_t at = eng->vec_type_cache[from + (uint32_t)__builtin_ctz(left)];
            sid = wf_has_lanes(&eng->structs[at], &want) ? at : 0u;
        }
    }
    for (uint32_t at = behind; sid == 0u && at <= eng->struct_count; at += 1u)
    {
        sid = wf_has_lanes(&eng->structs[at], &want) ? at : 0u;
    }
    if (sid == 0u && !wf_ensure_struct_cap(eng))
    {
        wf_fail_cold(eng, "struct table capacity exceeded");
    }
    else if (sid == 0u)
    {
        sid = ++eng->struct_count;
        const uint32_t hf = BUSTER_UNLIKELY(eng->has_half_float_typedef) ? wf_ty_hf_kind(eng, want.vec_elem_ty) : 0u;
        want.lazy_flags = wf_struct_half_float_flags(eng, sid, hf);
        eng->structs[sid] = want;
        if (cached < BUSTER_WF_MAX_VEC_TYPES)
        {
            eng->vec_type_cache[cached] = sid;
            eng->vec_type_key[cached] = key;
            eng->vec_type_count = cached + 1u;
        }
    }
    return sid != 0u ? BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT) : want.vec_elem_ty;
}

// The code of a vector of lanes of this type, or of a lane of a vector of this type: the qualifiers, and the mark that tells
// `long long` from `long` and `signed char` from `char`, which a vector has for its lanes.
static WfTypeCode wf_type_lane_code(WfEngine* eng, WfType t)
{
    const WfTypeCode plain = wf_type_canonical(eng, t).code;
    return wf_type_own_quals(eng, t.code) | ((plain & BUSTER_WF_TYPE_ROW) == 0u ? plain & BUSTER_WF_TYPE_MARK : 0u);
}

// The complex type of a real floating element type (float, double, long double).
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_make_complex_type_cold(WfEngine* eng, uint32_t elem_ty)
{
    const uint32_t element = elem_ty & (BUSTER_WF_TY_FLOAT | 3u);
    const uint32_t bytes = (element & 3u) == 1u ? 16u : ((element & 3u) == 3u ? 8u : 4u);
    return wf_type_with_lanes_cold(eng, (WfStructInfo){
                                            .size = bytes * 2u,
                                            .align = bytes,
                                            .vec_elem_ty = element,
                                            .complete = true,
                                        });
}

// The rank of a real floating type, or of a complex type's element.
static WfFloatRank wf_type_float_rank(WfType t)
{
    WfFloatRank rank = WF_FLOAT_RANK_NONE;
    if (wf_ty_is_float128(t.word))
    {
        rank = WF_FLOAT_RANK_FLOAT128;
    }
    else if (wf_ty_is_ldouble(t.word))
    {
        rank = WF_FLOAT_RANK_LONG_DOUBLE;
    }
    else if (wf_ty_is_float(t.word))
    {
        const bool marked = BUSTER_WF_TARGET_LONG_DOUBLE_BYTES == 8u && (t.code & BUSTER_WF_TYPE_MARK) != 0u;
        rank = marked ? WF_FLOAT_RANK_LONG_DOUBLE : (wf_ty_is_f64(t.word) ? WF_FLOAT_RANK_DOUBLE : WF_FLOAT_RANK_FLOAT);
    }
    return rank;
}

static WfType wf_type_of_float_rank(WfFloatRank rank)
{
    static const uint32_t words[] = {
        [WF_FLOAT_RANK_NONE] = 0u,
        [WF_FLOAT_RANK_FLOAT] = 2u | BUSTER_WF_TY_FLOAT,
        [WF_FLOAT_RANK_DOUBLE] = 3u | BUSTER_WF_TY_FLOAT,
        [WF_FLOAT_RANK_LONG_DOUBLE] = 1u | BUSTER_WF_TY_FLOAT,
        [WF_FLOAT_RANK_FLOAT128] = 1u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_FLOAT,
    };
    return rank == WF_FLOAT_RANK_LONG_DOUBLE ? wf_type_long_double() : wf_type_make(words[rank], 0u);
}

// Whether the two are one type by their spelling: for types in place, and rows that are the same.
static inline bool wf_type_is_one(WfType a, WfType b)
{
    return a.code == b.code && (a.word == b.word || (a.code & BUSTER_WF_TYPE_ROW) != 0u);
}

// Whether t is an integer type of int's rank or a higher one, as the promotions give it: no other type, and no qualifiers.
static inline bool wf_type_is_promoted(WfType t)
{
    const uint32_t size_log2 = t.word & BUSTER_WF_TY_SIZE_MASK;
    return t.word == wf_ty_scalar(size_log2, (t.word & BUSTER_WF_TY_UNSIGNED) != 0u) && size_log2 >= 2u && (t.code == 0u || (size_log2 == 3u && t.code == BUSTER_WF_TYPE_MARK));
}

// The integer promotions (C17 6.3.1.1p2) of a value of type t. bit_width is the width of the bit-field that it is or keeps, or
// 0: a field that int holds becomes int, also an unsigned one, and one of more than 32 bits keeps its type, as clang has it.
// A type that stays the same stays the variant that it is, as both compilers have it: `+x` is as aligned as x's typedef.
static WfType wf_type_promote(WfEngine* eng, WfType t, uint32_t bit_width)
{
    WfType result = t;
    if (wf_type_is_int(t) && !(bit_width == 0u && wf_type_is_promoted(t)))
    {
        const bool is_unsigned = (t.word & BUSTER_WF_TY_UNSIGNED) != 0u;
        const WfRank rank = wf_type_rank(t);
        const bool narrow = bit_width != 0u && bit_width <= 32u;
        result = narrow ? wf_type_int(WF_RANK_INT, is_unsigned && bit_width == 32u)
                        : wf_type_int(rank < WF_RANK_INT ? WF_RANK_INT : rank, is_unsigned && rank >= WF_RANK_INT);
        result = wf_type_kind(eng, t) == WF_ROW_ALIGNED && wf_type_is_one(result, wf_type_canonical(eng, t)) ? t : result;
    }
    return result;
}

// The bytes of an integer type's rank, as a power of two.
static uint32_t wf_rank_size_log2(WfRank rank)
{
    return rank == WF_RANK_INT128 ? 4u : wf_type_int(rank, false).word & BUSTER_WF_TY_SIZE_MASK;
}

BUSTER_WF_TAIL_COLD
static WfType wf_type_arithmetic_of_two(WfEngine* eng, WfType a, WfType b)
{
    WfType result;
    bool a_complex = false;
    bool b_complex = false;
    WfFloatRank rank = WF_FLOAT_RANK_NONE;
    if (!(wf_type_is_int(a) && wf_type_is_int(b)))
    {
        a_complex = wf_ty_is_complex(eng, a.word);
        b_complex = wf_ty_is_complex(eng, b.word);
        const WfFloatRank fa = wf_type_float_rank(a_complex ? (WfType){ .word = wf_complex_elem_ty(eng, a.word), .code = 0u } : a);
        const WfFloatRank fb = wf_type_float_rank(b_complex ? (WfType){ .word = wf_complex_elem_ty(eng, b.word), .code = 0u } : b);
        rank = fa > fb ? fa : fb;
    }
    if (rank == WF_FLOAT_RANK_NONE && !a_complex && !b_complex)
    {
        a = wf_type_promote(eng, a, 0u);
        b = wf_type_promote(eng, b, 0u);
        const WfRank ra = wf_type_rank(a);
        const WfRank rb = wf_type_rank(b);
        const bool ua = (a.word & BUSTER_WF_TY_UNSIGNED) != 0u;
        const bool ub = (b.word & BUSTER_WF_TY_UNSIGNED) != 0u;
        const WfRank higher = ra > rb ? ra : rb;
        bool is_unsigned = ua;
        if (ua != ub)
        {
            // The signed type wins only where it has the higher rank and more bytes than the unsigned one, so that it holds
            // all of its values; otherwise it is the unsigned type of the higher rank.
            const WfRank rank_unsigned = ua ? ra : rb;
            const WfRank rank_signed = ua ? rb : ra;
            is_unsigned = rank_unsigned >= rank_signed || wf_rank_size_log2(rank_signed) == wf_rank_size_log2(rank_unsigned);
        }
        result = wf_type_int(higher, is_unsigned);
    }
    else
    {
        result = wf_type_of_float_rank(rank);
        if (a_complex || b_complex)
        {
            if (BUSTER_UNLIKELY(rank == WF_FLOAT_RANK_FLOAT128))
            {
                // There is no complex binary128 type, so the operand is refused rather than rounded (#5600).
                wf_fail_cold(eng, "complex arithmetic with a __float128 operand is not supported");
                result = wf_type_of_float_rank(WF_FLOAT_RANK_LONG_DOUBLE);
            }
            result.word = wf_make_complex_type_cold(eng, result.word);
        }
    }
    if (BUSTER_UNLIKELY(((a.code | b.code) & BUSTER_WF_TYPE_ROW) != 0u))
    {
        // The variant of the operand that has the type already, or of both if it is the same one.
        const bool is_a = wf_type_is_one(result, wf_type_canonical(eng, a));
        const bool is_b = wf_type_is_one(result, wf_type_canonical(eng, b));
        const WfType variant = is_a ? a : b;
        result = is_a != is_b || (is_a && a.code == b.code) ? variant : result;
    }
    return result;
}

// The usual arithmetic conversions (C17 6.3.1.8) of two values of arithmetic types: the type that an operator computes in.
BUSTER_WF_TAIL_COLD
static WfType wf_type_arithmetic(WfEngine* eng, WfType a, WfType b)
{
    const bool one = wf_type_is_one(a, b) && wf_type_is_promoted(a);
    return one ? a : wf_type_arithmetic_of_two(eng, a, b);
}

// ---------------------------------------------------------------------------
// Two types
// ---------------------------------------------------------------------------

// What an expression is, beside its value (docs/c-types-and-constants.md, "The expression record").
typedef enum WfCategory
{
    WF_CAT_VALUE,
    WF_CAT_LVALUE,
    WF_CAT_FUNCTION,
    WF_CAT_VOID,
} WfCategory;

// WfExprInfo.alignment: the type's own.
#define BUSTER_WF_ALIGN_TYPE 0xffu
// WfExprInfo.flags.
#define BUSTER_WF_EXPR_REGISTER 0x01u
#define BUSTER_WF_EXPR_THREAD 0x02u
#define BUSTER_WF_EXPR_NULL_POINTER 0x04u // a null pointer constant (C17 6.3.2.3p3)
#define BUSTER_WF_EXPR_BIT_FIELD 0x08u    // a bit-field, and not only a value that keeps the width of one
#define BUSTER_WF_EXPR_STRING 0x10u       // a string literal, in parentheses or not

typedef struct WfExprInfo WfExprInfo;
struct WfExprInfo
{
    WfType type;
    uint8_t category;  // WfCategory
    uint8_t bit_width; // of the bit-field that it is or keeps, or 0
    uint8_t alignment; // log2 of the object's or member's own, or BUSTER_WF_ALIGN_TYPE
    uint8_t flags;     // BUSTER_WF_EXPR_*
    uint8_t constant;  // the three facts about a constant, which C1 defines
};

// The record of a value of type t, which an operator gives.
static inline WfExprInfo wf_expr_value(WfType t)
{
    return (WfExprInfo){
        .type = t,
        .category = t.word == wf_ty_void() ? WF_CAT_VOID : WF_CAT_VALUE,
        .alignment = BUSTER_WF_ALIGN_TYPE,
    };
}

// The record of what an object's or a function's name, `*` or a member designates.
static inline WfExprInfo wf_expr_designated(WfType t)
{
    return (WfExprInfo){
        .type = t,
        .category = wf_ty_is_fn_type(t.word) ? WF_CAT_FUNCTION : WF_CAT_LVALUE,
        .alignment = BUSTER_WF_ALIGN_TYPE,
    };
}

// How deep function types may lie in one another where two are compared: C17 5.2.4.1 asks for 12 declarators.
#define BUSTER_WF_TYPE_NEST_MAX 64u

// Whether the two are integer types that differ by their `enum` alone: an enum is compatible with its integer type
// (C17 6.7.2.2p4) once its body has been read, and two enums aren't with one another. A packed one's can be `signed char`, never plain `char`.
static bool wf_type_enum_matches(const WfEngine* eng, WfType a, WfType b)
{
    const bool a_enum = wf_type_kind(eng, a) == WF_ROW_ENUM;
    const WfType integer = a_enum ? b : a;
    const uint32_t word = wf_enum_word_cold(eng, (a_enum ? a : b).code & BUSTER_WF_TYPE_NUMBER_MASK);
    return integer.code == (word == wf_ty_scalar(0u, false) ? BUSTER_WF_TYPE_MARK : 0u) && word != BUSTER_WF_ENUM_OPEN && integer.word == word;
}

// The element counts of two arrays: whether the arrays can be one type, or are the same.
static bool wf_type_counts_match(WfEngine* eng, WfType a, WfType b, bool compatible)
{
    const uint32_t na = eng->arr_info[wf_ty_arr_id(a.word)].elem_count;
    const uint32_t nb = eng->arr_info[wf_ty_arr_id(b.word)].elem_count;
    const bool none_a = wf_type_array_has_none(eng, a);
    const bool none_b = wf_type_array_has_none(eng, b);
    const bool unknown = (na == 0u && !none_a) || (nb == 0u && !none_b);
    // A variable count is compatible with any (C17 6.7.6.2p6).
    return (na == nb && none_a == none_b) || (compatible && (unknown || wf_count_varies(na) || wf_count_varies(nb)));
}

BUSTER_WF_PRESERVE_TAIL_COLD static bool wf_type_matches(WfEngine* eng, WfType a, WfType b, bool compatible, uint32_t depth);

// Whether default argument promotions leave a parameter of type t alone (C17 6.7.6.3p15).
static bool wf_type_stays_promoted(WfEngine* eng, WfType t, uint32_t depth)
{
    const bool is_float = wf_ty_is_float(t.word) && !wf_ty_is_f64(t.word);
    return !is_float && (!wf_type_is_int(t) || wf_type_matches(eng, wf_type_promote(eng, t, 0u), t, true, depth));
}

// Whether two functions take the same parameters, or compatible ones.
static bool wf_type_params_match(WfEngine* eng, WfType a, WfType b, bool compatible, uint32_t depth)
{
    const WfArrayInfo* const da = &eng->arr_info[(a.word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT];
    const WfArrayInfo* const db = &eng->arr_info[(b.word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT];
    const uint32_t sa = da->elem_stride;
    const uint32_t sb = db->elem_stride;
    const bool open_a = da->total_bytes == BUSTER_WF_FN_NO_PROTOTYPE;
    const bool open_b = db->total_bytes == BUSTER_WF_FN_NO_PROTOTYPE;
    const uint32_t na = sa != 0u ? eng->fn_sigs[sa].nparams : 0u;
    const uint32_t nb = sb != 0u ? eng->fn_sigs[sb].nparams : 0u;
    const bool va = sa != 0u && wf_fn_sig_is_variadic(&eng->fn_sigs[sa]);
    const bool vb = sb != 0u && wf_fn_sig_is_variadic(&eng->fn_sigs[sb]);
    bool match;
    if (open_a != open_b)
    {
        // One has no prototype: the other's parameters must be what a call without one passes.
        const uint32_t sig = open_a ? sb : sa;
        const uint32_t n = open_a ? nb : na;
        match = compatible && !va && !vb;
        for (uint32_t i = 0u; match && i < n; i += 1u)
        {
            match = wf_type_stays_promoted(eng, wf_param_word_full(eng, wf_fn_sig_param_word(eng, &eng->fn_sigs[sig], i)), depth);
        }
    }
    else
    {
        match = na == nb && va == vb;
        for (uint32_t i = 0u; match && i < na; i += 1u)
        {
            const uint32_t wa = wf_fn_sig_param_word(eng, &eng->fn_sigs[sa], i);
            const uint32_t wb = wf_fn_sig_param_word(eng, &eng->fn_sigs[sb], i);
            match = wa == wb || wf_type_matches(eng, wf_param_word_full(eng, wa), wf_param_word_full(eng, wb), compatible, depth);
        }
    }
    return match;
}

// Whether two vectors have the same lanes. Only the code tells `long long` ones from `long` ones.
static bool wf_type_lanes_match(WfEngine* eng, WfType a, WfType b)
{
    const WfStructInfo* const va = &eng->structs[(a.word & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT];
    const WfStructInfo* const vb = &eng->structs[(b.word & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT];
    return va->size == vb->size && va->vec_elem_ty == vb->vec_elem_ty && wf_type_lane_code(eng, a) == wf_type_lane_code(eng, b);
}

// Whether a and b are the same type (C17 6.7p3), or compatible ones (6.2.7).
BUSTER_WF_PRESERVE_TAIL_COLD
static bool wf_type_matches(WfEngine* eng, WfType a, WfType b, bool compatible, uint32_t depth)
{
    bool match = true;
    bool more = true;
    if (BUSTER_UNLIKELY(depth > BUSTER_WF_TYPE_NEST_MAX))
    {
        wf_fail_cold(eng, "function types that lie more than 64 deep in one another are not supported");
        more = false;
    }
    // One pointer, array or function at a time, to what both are made of.
    while (more)
    {
        match = wf_type_own_quals(eng, a.code) == wf_type_own_quals(eng, b.code);
        a = wf_type_canonical(eng, a);
        b = wf_type_canonical(eng, b);
        const WfTypeRowKind ka = wf_type_kind(eng, a);
        const WfTypeRowKind kb = wf_type_kind(eng, b);
        more = match && !wf_type_is_one(a, b);
        if (!more)
        {
            // Two that differ in their own qualifiers, or one type.
        }
        else if (ka == WF_ROW_ATOMIC || kb == WF_ROW_ATOMIC)
        {
            match = ka == kb;
            more = match;
            a = match ? wf_type_row_part(eng, wf_type_row_of(eng, a.code)) : a;
            b = match ? wf_type_row_part(eng, wf_type_row_of(eng, b.code)) : b;
        }
        else if (ka == WF_ROW_ENUM || kb == WF_ROW_ENUM)
        {
            match = compatible && ka != kb && wf_type_enum_matches(eng, a, b);
            more = false;
        }
        else if (wf_type_is_array(a) && wf_type_is_array(b))
        {
            match = wf_type_counts_match(eng, a, b, compatible);
            more = match;
            a = wf_type_element(eng, a);
            b = wf_type_element(eng, b);
        }
        else if (wf_ty_is_fn_type(a.word) && wf_ty_is_fn_type(b.word))
        {
            match = wf_type_params_match(eng, a, b, compatible, depth + 1u);
            more = match;
            a = wf_type_result(eng, a);
            b = wf_type_result(eng, b);
        }
        else if (wf_type_is_pointer(a) && wf_type_is_pointer(b))
        {
            a = wf_type_target(eng, a);
            b = wf_type_target(eng, b);
        }
        else
        {
            // `__m128i` and `__m128i_u` are one vector type with two alignments, and so two records.
            match = wf_ty_is_vector(eng, a.word) && wf_ty_is_vector(eng, b.word) && wf_type_lanes_match(eng, a, b);
            more = false;
        }
    }
    return match && !eng->failed;
}

// False for most pairs of incompatible types: two in place with other words are neither the same nor compatible, unless they are
// arrays, functions or pointers to those.
static inline bool wf_type_may_match(WfType a, WfType b)
{
    return a.word == b.word || ((a.code | b.code) & BUSTER_WF_TYPE_ROW) != 0u || (a.word & b.word & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) != 0u ||
           ((a.word ^ b.word) & BUSTER_WF_TY_ARRAY) != 0u;
}

static bool wf_type_same(WfEngine* eng, WfType a, WfType b)
{
    return wf_type_matches(eng, a, b, false, 0u);
}

static bool wf_type_compatible(WfEngine* eng, WfType a, WfType b)
{
    return wf_type_matches(eng, a, b, true, 0u);
}

static WfType wf_type_composite_at(WfEngine* eng, WfType a, WfType b, uint32_t depth);

// The composite of two compatible functions' types: a prototype beats none, and each parameter is the two's composite.
static WfType wf_type_composite_function(WfEngine* eng, WfType a, WfType b, uint32_t depth)
{
    const WfArrayInfo* const da = &eng->arr_info[(a.word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT];
    const WfArrayInfo* const db = &eng->arr_info[(b.word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT];
    const bool open_a = da->total_bytes == BUSTER_WF_FN_NO_PROTOTYPE;
    const bool open_b = db->total_bytes == BUSTER_WF_FN_NO_PROTOTYPE;
    const uint32_t sa = da->elem_stride;
    const uint32_t sb = db->elem_stride;
    const WfType result = wf_type_composite_at(eng, wf_type_result(eng, a), wf_type_result(eng, b), depth + 1u);
    uint32_t words[BUSTER_WF_MAX_PARAMS];
    const uint32_t sig = open_a ? sb : sa;
    const uint32_t n = sig != 0u ? eng->fn_sigs[sig].nparams : 0u;
    const bool variadic = sig != 0u && wf_fn_sig_is_variadic(&eng->fn_sigs[sig]);
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        words[i] = wf_fn_sig_param_word(eng, &eng->fn_sigs[sig], i);
        if (!open_a && !open_b && words[i] != wf_fn_sig_param_word(eng, &eng->fn_sigs[sb], i))
        {
            const WfType pb = wf_param_word_full(eng, wf_fn_sig_param_word(eng, &eng->fn_sigs[sb], i));
            words[i] = wf_param_word(eng, wf_type_composite_at(eng, wf_param_word_full(eng, words[i]), pb, depth + 1u));
        }
    }
    const uint32_t fnptr = wf_ty_fnptr_from_params_cold(eng, result.word, words, n, variadic, open_a && open_b);
    return wf_type_function_of(eng, result, fnptr);
}

// The composite of two compatible types (C17 6.2.7p3), with a's qualifiers.
static WfType wf_type_composite_at(WfEngine* eng, WfType a, WfType b, uint32_t depth)
{
    WfType result = a;
    const WfTypeCode quals = wf_type_own_quals(eng, a.code);
    const WfType ca = wf_type_canonical(eng, a);
    const WfType cb = wf_type_canonical(eng, b);
    if (wf_type_is_one(ca, cb) || depth > BUSTER_WF_TYPE_NEST_MAX)
    {
        // Two that have one spelling are one type; wf_type_matches refused a deeper nesting.
    }
    else if (wf_type_is_array(ca) && wf_type_is_array(cb))
    {
        // A constant count beats a variable one, and a variable one beats none.
        const uint32_t na = eng->arr_info[wf_ty_arr_id(ca.word)].elem_count;
        const uint32_t nb = eng->arr_info[wf_ty_arr_id(cb.word)].elem_count;
        const bool from_b = wf_type_array_is_counted(eng, cb) && (!wf_type_array_is_counted(eng, ca) || (wf_count_varies(na) && !wf_count_varies(nb)));
        const WfType element = wf_type_composite_at(eng, wf_type_element(eng, ca), wf_type_element(eng, cb), depth + 1u);
        const WfType counted = from_b ? cb : ca;
        const uint32_t count = from_b ? nb : na;
        // A variable size is the one that this array has already: two compatible ones have one size when they run (C17 6.7.6.2p6),
        // so nothing has to compute it. The element is the composite in any case, whose functions can have a prototype.
        const uint32_t bytes = wf_type_byte_size(eng, element.word);
        result = wf_type_array_with(eng, element, wf_array_word_cold(eng, element.word, bytes, count, wf_type_array_has_none(eng, counted)));
        result = wf_type_qualify(eng, result, quals);
    }
    else if (wf_ty_is_fn_type(ca.word) && wf_ty_is_fn_type(cb.word))
    {
        result = wf_type_composite_function(eng, ca, cb, depth);
    }
    else if (wf_type_is_pointer(ca) && wf_type_is_pointer(cb))
    {
        const WfType target = wf_type_composite_at(eng, wf_type_target(eng, ca), wf_type_target(eng, cb), depth + 1u);
        result = wf_type_qualify(eng, wf_type_pointer_to(eng, target), quals);
    }
    return result;
}

static WfType wf_type_composite(WfEngine* eng, WfType a, WfType b)
{
    return wf_type_composite_at(eng, a, b, 0u);
}

// The type of `c ? a : b` (C17 6.5.15p3-6); false where the operands have none, as a struct and an integer. Two pointers
// that don't match make a `void *`, and a pointer goes with an integer, as both compilers have it with a warning.
BUSTER_WF_TAIL_COLD
static bool wf_type_conditional(WfEngine* eng, const WfExprInfo* a, const WfExprInfo* b, WfType* out)
{
    const WfType ta = wf_type_value(eng, a->type);
    const WfType tb = wf_type_value(eng, b->type);
    const bool pa = wf_type_is_pointer(ta);
    const bool pb = wf_type_is_pointer(tb);
    const bool void_a = ta.word == wf_ty_void();
    const bool void_b = tb.word == wf_ty_void();
    const bool null_a = (a->flags & BUSTER_WF_EXPR_NULL_POINTER) != 0u;
    const bool null_b = (b->flags & BUSTER_WF_EXPR_NULL_POINTER) != 0u;
    const bool record_a = !pa && (ta.word & BUSTER_WF_TY_STRUCT) != 0u && !wf_ty_is_complex(eng, ta.word);
    const bool record_b = !pb && (tb.word & BUSTER_WF_TY_STRUCT) != 0u && !wf_ty_is_complex(eng, tb.word);
    bool ok = true;
    if (pa && wf_type_is_one(ta, tb) && (ta.code & BUSTER_WF_TYPE_ROW) == 0u)
    {
        *out = ta;
    }
    else if (void_a || void_b)
    {
        *out = wf_type_make(wf_ty_void(), 0u);
    }
    else if (record_a || record_b)
    {
        // Vectors that differ in their alignment alone are one type, and any other of its size goes with a vector, as without a cast
        // elsewhere (#5573). clang takes a number, too, for every lane; gcc refuses it, and so do we.
        const bool lanes = record_a && record_b && wf_ty_is_vector(eng, ta.word) && wf_ty_is_vector(eng, tb.word);
        ok = lanes ? wf_type_byte_size(eng, ta.word) == wf_type_byte_size(eng, tb.word) : record_a && record_b && wf_type_same(eng, ta, tb);
        *out = record_a ? ta : tb;
    }
    else if (!pa && !pb)
    {
        *out = wf_type_arithmetic(eng, wf_type_promote(eng, ta, a->bit_width), wf_type_promote(eng, tb, b->bit_width));
    }
    else if (!pa || !pb || null_a != null_b)
    {
        // GNU C takes any integer beside a pointer, and C the constant 0 alone.
        ok = (pa || wf_type_is_int(ta)) && (pb || wf_type_is_int(tb));
        *out = pa && (!pb || null_b) ? ta : tb;
    }
    else
    {
        const WfType da = wf_type_target(eng, ta);
        const WfType db = wf_type_target(eng, tb);
        // An array has its elements' qualifiers here, as in GNU C and C23; in C17 6.7.3p9 `const int[3]` isn't `const` itself.
        const uint32_t quals = wf_type_own_quals(eng, da.code) | wf_type_own_quals(eng, db.code);
        const WfType plain_a = wf_type_plain(eng, da);
        const WfType plain_b = wf_type_plain(eng, db);
        const WfType empty = wf_type_make(wf_ty_void(), 0u);
        if (wf_type_compatible(eng, plain_a, plain_b))
        {
            // The variant that both have, as `aligned`, stays; one alone goes.
            const WfType target = wf_type_is_one(plain_a, plain_b) ? plain_a : wf_type_composite(eng, wf_type_canonical(eng, plain_a), wf_type_canonical(eng, plain_b));
            *out = wf_type_pointer_to(eng, wf_type_qualify(eng, target, quals));
        }
        else if (plain_a.word == empty.word || plain_b.word == empty.word)
        {
            *out = wf_type_pointer_to(eng, wf_type_qualify(eng, empty, quals));
        }
        else
        {
            *out = wf_type_pointer_to(eng, empty);
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// One type
// ---------------------------------------------------------------------------

// Whether the body of struct SID comes behind the function that is being read. Only the optimizer reads functions after what follows them.
static inline bool wf_struct_is_late(const WfEngine* eng, uint32_t sid)
{
#if BUSTER_WF_OPT
    const bool result = wf_opt_struct_is_late(eng, sid);
#else
    const bool result = false;
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(sid);
#endif
    return result;
}

// Whether t is complete at the position that is being read (C17 6.2.5p1, p19): whatever asks a complete type for its size,
// alignment, members or a pointer's step goes through here.
static bool wf_type_complete(WfEngine* eng, WfType t)
{
    bool complete = true;
    while (wf_type_is_array(t) && complete)
    {
        complete = wf_type_array_is_counted(eng, t);
        t = wf_type_element(eng, t);
    }
    if ((t.word & BUSTER_WF_TY_PTR_MASK) == 0u && (t.word & BUSTER_WF_TY_VOID) != 0u)
    {
        complete = false; // `void` and a function's type
    }
    else if ((t.word & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
    {
        const uint32_t sid = (t.word & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        complete = complete && sid != 0u && sid <= eng->struct_count && !wf_struct_is_late(eng, sid) &&
                   (wf_si_is_lazy(&eng->structs[sid]) || (eng->structs[sid].complete & 1u) != 0u);
    }
    return complete;
}

// How far one step of a pointer goes: bytes, or the frame slot that has them for a row of variable length.
typedef struct WfStep WfStep;
struct WfStep
{
    uint32_t bytes;
    int32_t slot;
    bool varies;
};

// The step over an object of type target (C17 6.5.6p8). GNU C steps by 1 over `void` and functions, and by 0 over an empty
// struct. False if target is an incomplete type, which has none.
BUSTER_WF_COLD_OZ
static bool wf_type_step_over(WfEngine* eng, WfType target, WfStep* out)
{
    const bool one = (target.word & BUSTER_WF_TY_PTR_MASK) == 0u && (target.word & BUSTER_WF_TY_VOID) != 0u;
    const bool known = one || wf_type_complete(eng, target);
    *out = (WfStep){
        .bytes = 1u,
    };
    if (known && !one)
    {
        const uint32_t count = wf_type_is_array(target) ? eng->arr_info[wf_ty_arr_id(target.word)].elem_count : 0u;
        out->varies = wf_count_varies(count);
        out->slot = out->varies ? wf_count_slot(count) : 0;
        out->bytes = wf_type_byte_size(eng, target.word);
    }
    return known;
}

// The step of a pointer or an array of which the lowering has only the word.
BUSTER_WF_PRESERVE_COLD
static bool wf_type_step(WfEngine* eng, uint32_t word, WfStep* out)
{
    return wf_type_step_over(eng, wf_type_make(wf_type_target(eng, wf_type_make(word, 0u)).word, 0u), out);
}

// Why the pointer or array with this word has no step.
static const char* wf_no_step_reason(uint32_t word)
{
    return (word & BUSTER_WF_TY_STRUCT) != 0u ? "arithmetic on a pointer to an incomplete struct or union"
                                              : "arithmetic on a pointer to an array whose size is not known";
}

// The step of a pointer or an array whose word and tables have 0 for it: a function's, an empty struct's, a row's of
// variable length, whose slot wf_vla_step_slot_cold has, or none (#6169, #6177, #5564).
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_step_of_zero_cold(WfEngine* eng, uint32_t word)
{
    WfStep step;
    if (!wf_type_step(eng, word, &step) && wf_checks_on(eng))
    {
        wf_fail_cold(eng, wf_no_step_reason(word));
    }
    return step.varies ? 0u : step.bytes;
}
