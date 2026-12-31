// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Accesses to `_Atomic` objects that aren't integers of up to 8 bytes, float or double (#5754), for -O0's code:
//   - pointers: `xchg` for a store, `lock xadd` for `++`, `--`, `+=` and `-=`. A load is any other pointer's
//   - structs, unions, complex numbers and vectors of up to 8 bytes: one load, `xchg`, and a loop with `lock cmpxchg`
//   - __int128, long double, binary128 and what is larger: libatomic's functions, as clang and gcc call them. They may take a
//     lock where the processor has no instruction, so every access to such an object has to go through them
//
// The walk over an expression keeps the place of an object until something needs its value. The operators (the wf_expr_*_atomic_cold
// here) and those that evaluate a whole expression (wf_eval_value, wf_lower_expr_slice_ex) read such an object then, into the
// frame, and what comes behind them sees a plain value. All of it is behind wf_has_atomic_objects, so a unit without such a type
// has one test in each of them.
// compiler/lower.c includes this file behind the emitters for the other atomic objects.
#pragma once

#include <buster/compiler/engine.h>

BUSTER_WF_PRESERVE_COLD static void wf_emit_i128_copy_cold(WfEngine* eng, uint8_t dbase, int32_t ddisp, uint8_t sbase, int32_t sdisp);
static inline __attribute__((always_inline)) void wf_bind_pop_to(WfEngine* eng, uint32_t mark);
static inline bool wf_compound_invalid(WfEngine* eng, uint8_t kind, uint32_t lty, uint32_t rty);

// What a call may write, all of which can hold an operand that waits. Nine registers, and eight bytes more keep the stack
// aligned.
#define BUSTER_WF_ATOMIC_CALL_REGS                                                                                                   \
    ((UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) | (UINT32_C(1) << WF_REG_RDX) | (UINT32_C(1) << WF_REG_RSI) |         \
     (UINT32_C(1) << WF_REG_RDI) | (UINT32_C(1) << WF_REG_R8) | (UINT32_C(1) << WF_REG_R9) | (UINT32_C(1) << WF_REG_R10) |           \
     (UINT32_C(1) << WF_REG_R11))

static inline WfVal wf_val_of_type(WfVal v, uint32_t ty)
{
    return (v & ~((uint64_t)BUSTER_WF_TY_MASK << 8)) | ((uint64_t)(ty & BUSTER_WF_TY_MASK) << 8);
}

static inline WfVal wf_frame_place(uint32_t ty, int32_t slot)
{
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, slot);
}

// Whether V is an address that waits in the frame, BUSTER_WF_VAL_ADDR_WAITS: its word has no type then.
static inline bool wf_val_address_waits(WfVal v)
{
    return (v & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM);
}

// Whether V is the place of an atomic object, and no pointer, that only the functions here may read and write.
static inline bool wf_val_is_atomic_memory(const WfEngine* eng, WfVal v)
{
    const uint32_t ty = wf_val_type(v);
    return wf_val_is_lval(v) && !wf_val_address_waits(v) && (wf_ty_is_atomic_wide(ty) || wf_ty_is_atomic_record(eng, ty));
}

// Whether V is the place of an atomic pointer.
static inline bool wf_val_is_atomic_pointer(WfVal v)
{
    return wf_val_is_lval(v) && !wf_val_address_waits(v) && wf_ty_is_atomic_pointer(wf_val_type(v));
}

// ---------------------------------------------------------------------------
// One access
// ---------------------------------------------------------------------------

// Where the register waits that an object's place V has its address in, or 0 for an object in the frame.
static int32_t wf_atomic_keep_address(WfEngine* eng, WfVal v)
{
    int32_t slot = 0;
    if (!wf_val_is_stack(v))
    {
        eng->fn_next_slot -= 8;
        slot = eng->fn_next_slot;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_val_reg(v), WF_REG_RBP, 0u, 0u, slot));
    }
    return slot;
}

static void wf_atomic_address(WfEngine* eng, WfVal v, int32_t kept, uint8_t reg)
{
    if (kept != 0)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, reg, WF_REG_RBP, 0u, 0u, kept));
    }
    if (kept == 0 || wf_val_disp(v) != 0)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, reg, kept != 0 ? reg : WF_REG_RBP, 0u, 0u, wf_val_disp(v)));
    }
}

// libatomic's functions that the code here calls.
typedef enum WfAtomicFn
{
    WF_ATOMIC_FN_LOAD,
    WF_ATOMIC_FN_STORE,
    WF_ATOMIC_FN_EXCHANGE,
    WF_ATOMIC_FN_COMPARE_EXCHANGE,
    WF_ATOMIC_FN_LOAD_16,
    WF_ATOMIC_FN_STORE_16,
    WF_ATOMIC_FN_EXCHANGE_16,
    WF_ATOMIC_FN_FETCH_ADD,
    WF_ATOMIC_FN_FETCH_SUB,
    WF_ATOMIC_FN_FETCH_AND,
    WF_ATOMIC_FN_FETCH_OR,
    WF_ATOMIC_FN_FETCH_XOR,
    WF_ATOMIC_FN_FETCH_NAND,
    WF_ATOMIC_FN_IS_LOCK_FREE,
    WF_ATOMIC_FN_NONE,
} WfAtomicFn;
_Static_assert(WF_ATOMIC_FN_NONE == BUSTER_WF_ATOMIC_FNS, "a symbol for each function");

static const char* const wf_atomic_fn_names[WF_ATOMIC_FN_NONE] = {
    [WF_ATOMIC_FN_LOAD] = "__atomic_load",
    [WF_ATOMIC_FN_STORE] = "__atomic_store",
    [WF_ATOMIC_FN_EXCHANGE] = "__atomic_exchange",
    [WF_ATOMIC_FN_COMPARE_EXCHANGE] = "__atomic_compare_exchange",
    [WF_ATOMIC_FN_LOAD_16] = "__atomic_load_16",
    [WF_ATOMIC_FN_STORE_16] = "__atomic_store_16",
    [WF_ATOMIC_FN_EXCHANGE_16] = "__atomic_exchange_16",
    [WF_ATOMIC_FN_FETCH_ADD] = "__atomic_fetch_add_16",
    [WF_ATOMIC_FN_FETCH_SUB] = "__atomic_fetch_sub_16",
    [WF_ATOMIC_FN_FETCH_AND] = "__atomic_fetch_and_16",
    [WF_ATOMIC_FN_FETCH_OR] = "__atomic_fetch_or_16",
    [WF_ATOMIC_FN_FETCH_XOR] = "__atomic_fetch_xor_16",
    [WF_ATOMIC_FN_FETCH_NAND] = "__atomic_fetch_nand_16",
    [WF_ATOMIC_FN_IS_LOCK_FREE] = "__atomic_is_lock_free",
};

// The symbol of FN. The identifier doesn't get it, since a program that names such a function without a declaration means a builtin
// that isn't supported, which has to stay an error (#5565). The number that atomic_fn_syms has may be from code that was taken
// back or from another unit, so the symbol says whose it is.
static uint32_t wf_atomic_symbol(WfEngine* eng, WfAtomicFn fn)
{
    const char* const name = wf_atomic_fn_names[fn];
    const uint32_t id = wf_lower_name_cold(eng, (const uint8_t*)name, (uint32_t)strlen(name));
    uint32_t sym_idx = eng->ident_sym_idx[id];
    if (sym_idx == 0u || wf_sym_is_object_cold(eng, &eng->syms[sym_idx]))
    {
        const uint32_t known = eng->atomic_fn_syms[fn];
        const WfObjSym* const sym = &eng->syms[known];
        const bool holds = known != 0u && known < eng->sym_count && sym->name_off == (BUSTER_WF_IDENT_SRC_BIT | id) && sym->shndx == SHN_UNDEF;
        sym_idx = holds ? known : wf_add_sym_id(eng, id, SHN_UNDEF, 0u, 0u, STB_GLOBAL, STT_NOTYPE);
        eng->atomic_fn_syms[fn] = sym_idx;
    }
    return sym_idx;
}

#if BUSTER_WF_OPT
// If NAME[0..len) is one of libatomic's functions that the engine calls, returns its shared ELF symbol without declaring the
// identifier to the program (#5754, #6679); otherwise 0.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_atomic_symbol_named_cold(WfEngine* eng, const char* name, uint32_t len)
{
    uint32_t sym = 0u;
    if (len >= 13u && memcmp(name, "__atomic_", 9u) == 0)
    {
        for (uint32_t fn = 0u; fn < WF_ATOMIC_FN_NONE && sym == 0u; fn += 1u)
        {
            const char* const known = wf_atomic_fn_names[fn];
            if (strlen(known) == len && memcmp(name, known, len) == 0)
            {
                sym = wf_atomic_symbol(eng, (WfAtomicFn)fn);
            }
        }
    }
    return sym;
}
#endif

static void wf_atomic_call(WfEngine* eng, WfAtomicFn fn)
{
    const uint32_t sym_idx = wf_atomic_symbol(eng, fn);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
    BUSTER_WF_CENSUS_NOTE_CALL(eng, true);
}

// One of libatomic's functions for objects of any size: __atomic_load(size, object, to, order), __atomic_store(size, object,
// from, order) and, with a second slot, __atomic_compare_exchange(size, object, expected, desired, order, order).
static void wf_atomic_call_sized(WfEngine* eng, WfAtomicFn fn, uint32_t size, WfVal object, int32_t kept, int32_t slot, int32_t second)
{
    wf_maybe_flush_mops(eng);
    wf_atomic_address(eng, object, kept, WF_REG_RSI);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)size));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, slot));
    if (second != 0)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, second));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R8, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R9, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
    }
    wf_atomic_call(eng, fn);
}

// Whether an object of this size is in one register. Such an atomic one has 1, 2, 4 or 8 bytes.
static inline bool wf_atomic_fits_register(uint32_t size)
{
    return size <= 8u;
}

// Clears the bytes of an atomic object's new value, in the frame at SLOT, that no member and no part of the value has: the ones
// that `_Atomic` adds behind a struct, and the last 6 of each long double. A compare-exchange compares them, too. Writes rax.
static void wf_atomic_clear_padding(WfEngine* eng, uint32_t plain, uint32_t size, int32_t slot)
{
    const uint32_t value = wf_type_byte_size(eng, plain);
    const uint32_t part = wf_ty_is_complex(eng, plain) ? wf_complex_elem_ty(eng, plain) : plain;
    if (value < size)
    {
        wf_emit_zero_member_cold(eng, slot + (int32_t)value, size - value);
    }
    if (wf_ty_is_x87(part))
    {
        for (uint32_t at = 10u; at < size; at += 16u)
        {
            wf_emit_zero_member_cold(eng, slot + (int32_t)at, 6u);
        }
    }
}

// What V's object has, for V an operand whose value is needed: the place of a copy in the frame, or V itself where nothing has
// to be read. No register changes. The word of an atomic pointer becomes the plain one's, and its load comes where the value does.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_atomic_read_cold(WfEngine* eng, WfVal v)
{
    const uint32_t ty = wf_val_type(v);
    const uint32_t plain = wf_ty_unatomic(eng, ty);
    WfVal result = v;
    if (wf_val_is_atomic_memory(eng, v))
    {
        wf_maybe_flush_mops(eng);
        const uint32_t size = wf_type_byte_size(eng, ty);
        const int32_t slot = wf_vec_alloc_slot_cold(eng, size);
        if (wf_atomic_fits_register(size))
        {
            const uint8_t base = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
            const uint8_t reg = base == WF_REG_RAX ? WF_REG_RCX : WF_REG_RAX;
            const uint32_t size_log2 = (uint32_t)__builtin_ctz(size);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, reg, 0u, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(wf_bitfield_load_op(size_log2), size_log2 == 3u ? 3u : 2u, reg, base, 0u, 0u, wf_val_disp(v)));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, reg, WF_REG_RBP, 0u, 0u, slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, reg, 0u, 0u, 0u, 0));
        }
        else
        {
            const int32_t kept = wf_atomic_keep_address(eng, v);
            wf_call_save_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
            wf_atomic_call_sized(eng, WF_ATOMIC_FN_LOAD, size, v, kept, slot, 0);
            wf_call_restore_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
        }
        result = wf_frame_place(plain, slot);
    }
    else if (wf_ty_is_atomic_pointer(ty) && !wf_val_address_waits(v))
    {
        result = wf_val_of_type(v, plain);
    }
    return result;
}

// `LHS = RHS` for an atomic object in memory and a value that has been read. The assignment's value is the converted one, a copy
// in the frame: nothing reads the object again (C17 6.5.16p3).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_atomic_memory_store_cold(WfEngine* eng, WfVal lhs, WfVal rhs)
{
    const uint32_t ty = wf_val_type(lhs);
    const uint32_t plain = wf_ty_unatomic(eng, ty);
    const uint32_t size = wf_type_byte_size(eng, ty);
    const int32_t kept = wf_atomic_keep_address(eng, lhs);
    const int32_t slot = wf_vec_alloc_slot_cold(eng, size);
    (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, wf_frame_place(plain, slot), rhs, WF_REG_RAX);
    wf_maybe_flush_mops(eng);
    if (wf_atomic_fits_register(size))
    {
        const int32_t saved = wf_atomic_save_regs_cold(eng, WF_REG_RBP);
        wf_atomic_clear_padding(eng, plain, size, slot);
        wf_atomic_address(eng, lhs, kept, WF_REG_RCX);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
        wf_emit_lock_mem_reg_cold(eng, WF_REG_RCX, WF_REG_RAX, (uint32_t)__builtin_ctz(size), WF_ATOMIC_XCHG);
        wf_atomic_restore_regs_cold(eng, WF_REG_RBP, saved);
    }
    else
    {
        wf_call_save_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
        wf_atomic_clear_padding(eng, plain, size, slot);
        wf_atomic_call_sized(eng, WF_ATOMIC_FN_STORE, size, lhs, kept, slot, 0);
        wf_call_restore_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
    }
    return wf_frame_place(plain, slot);
}

// Copies the struct, union, complex or vector value IV to OFF in the frame, where it initializes an object of type TY. That is no
// atomic access (C17 7.17.2.1p2). An atomic object has bytes behind its value where that one's size is no power of two: they
// aren't IV's, and are 0. Writes the scratch registers.
BUSTER_WF_COLD_OZ
static void wf_emit_init_record_cold(WfEngine* eng, int32_t off, uint32_t ty, WfVal iv)
{
    const uint32_t ity = wf_val_type(iv);
    if (BUSTER_UNLIKELY((ity & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID))
    {
        (void)wf_cast_invalid_cold(eng, ity, wf_ty_scalar(2u, false));
    }
    else
    {
        const uint32_t size = wf_type_byte_size(eng, ty);
        const uint32_t value = wf_type_byte_size(eng, wf_ty_unatomic(eng, ty));
        wf_emit_rep_movsb_cold(eng, WF_REG_RBP, off, wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv), wf_val_disp(iv), value);
        if (value < size)
        {
            wf_emit_zero_member_cold(eng, off + (int32_t)value, size - value);
        }
    }
}

// The argument AV, which has been read, as a parameter of the atomic struct, union, complex or vector type PTY gets it.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_atomic_argument_cold(WfEngine* eng, WfVal av, uint32_t pty)
{
    const uint32_t plain = wf_ty_unatomic(eng, pty);
    const int32_t slot = wf_vec_alloc_slot_cold(eng, wf_type_byte_size(eng, pty));
    wf_emit_init_record_cold(eng, slot, pty, wf_ty_is_complex(eng, plain) ? wf_emit_cast_cold(eng, av, plain, WF_REG_RAX) : av);
    return wf_frame_place(pty, slot);
}

// ---------------------------------------------------------------------------
// Read, compute and write
// ---------------------------------------------------------------------------

// The function that does `object KIND operand` for an __int128, or WF_ATOMIC_FN_NONE.
static WfAtomicFn wf_atomic_fetch_fn(uint8_t kind)
{
    WfAtomicFn fn = WF_ATOMIC_FN_NONE;
    switch (kind)
    {
        case WF_TOK_ADD_ASSIGN: fn = WF_ATOMIC_FN_FETCH_ADD; break;
        case WF_TOK_SUB_ASSIGN: fn = WF_ATOMIC_FN_FETCH_SUB; break;
        case WF_TOK_AND_ASSIGN: fn = WF_ATOMIC_FN_FETCH_AND; break;
        case WF_TOK_OR_ASSIGN: fn = WF_ATOMIC_FN_FETCH_OR; break;
        case WF_TOK_XOR_ASSIGN: fn = WF_ATOMIC_FN_FETCH_XOR; break;
        default: break;
    }
    return fn;
}

// `LHS KIND RHS` for an atomic object in memory and a value that has been read (C17 6.5.16.2p3): the new value, or the old one
// for a postfix operator. The operator itself is the plain type's, on copies in the frame, in a loop that ends when no other
// thread wrote the object in between. The right operand is evaluated once, before it.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_atomic_memory_update_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, bool is_post)
{
    const uint32_t ty = wf_val_type(lhs);
    const uint32_t plain = wf_ty_unatomic(eng, ty);
    const uint32_t size = wf_type_byte_size(eng, ty);
    const uint32_t rty = wf_ty_strip_atomic(wf_ty_promote_bitfield(wf_val_type(rhs)));
    const int32_t old_slot = wf_vec_alloc_slot_cold(eng, size);
    const int32_t new_slot = wf_vec_alloc_slot_cold(eng, size);
    const WfVal old_place = wf_frame_place(plain, old_slot);
    const WfVal new_place = wf_frame_place(plain, new_slot);
    if (!wf_compound_invalid(eng, kind, plain, rty))
    {
        const int32_t kept = wf_atomic_keep_address(eng, lhs);
        if (!wf_val_is_imm(rhs))
        {
            const WfVal place = wf_frame_place(rty, wf_vec_alloc_slot_cold(eng, wf_type_byte_size(eng, rty)));
            (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, place, rhs, WF_REG_RAX);
            rhs = place;
        }
        wf_maybe_flush_mops(eng);
        wf_call_save_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
        const bool integers = wf_ty_is_i128(plain) && !wf_ty_is_float(rty) && !wf_ty_is_ldouble(rty) && (rty & BUSTER_WF_TY_STRUCT) == 0u;
        const WfAtomicFn fetch = integers ? wf_atomic_fetch_fn(kind) : WF_ATOMIC_FN_NONE;
        if (fetch != WF_ATOMIC_FN_NONE)
        {
            const WfVal operand = wf_emit_i128_cast_cold(eng, rhs, plain, WF_REG_RAX);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, wf_val_disp(operand)));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, wf_val_disp(operand) + 8));
            wf_atomic_address(eng, lhs, kept, WF_REG_RDI);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
            wf_atomic_call(eng, fetch);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, old_slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, old_slot + 8));
            if (!is_post)
            {
                (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, new_place, old_place, WF_REG_RAX);
                (void)wf_emit_assign_op(eng, kind, new_place, operand, WF_REG_RAX);
            }
        }
        else
        {
            const bool in_register = wf_atomic_fits_register(size);
            const uint32_t size_log2 = in_register ? (uint32_t)__builtin_ctz(size) : 0u;
            if (in_register)
            {
                wf_atomic_address(eng, lhs, kept, WF_REG_RCX);
                wf_emit_mop_fast(eng, wf_mop_pack(wf_bitfield_load_op(size_log2), size_log2 == 3u ? 3u : 2u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, old_slot));
            }
            else
            {
                wf_atomic_call_sized(eng, WF_ATOMIC_FN_LOAD, size, lhs, kept, old_slot, 0);
            }
            const uint32_t retry = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)retry));
            (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, new_place, old_place, WF_REG_RAX);
            wf_maybe_flush_mops(eng);
            (void)wf_emit_assign_op(eng, kind, new_place, rhs, WF_REG_RAX);
            wf_maybe_flush_mops(eng);
            wf_atomic_clear_padding(eng, plain, size, new_slot);
            // A failed exchange leaves what the object has now in the old value's place.
            if (in_register)
            {
                wf_atomic_address(eng, lhs, kept, WF_REG_RCX);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, old_slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, new_slot));
                wf_emit_lock_mem_reg_cold(eng, WF_REG_RCX, WF_REG_RDX, size_log2, WF_ATOMIC_LOCK_CMPXCHG);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, old_slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)retry));
            }
            else
            {
                wf_atomic_call_sized(eng, WF_ATOMIC_FN_COMPARE_EXCHANGE, size, lhs, kept, old_slot, new_slot);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)retry));
            }
        }
        wf_call_restore_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
    }
    return is_post ? old_place : new_place;
}

// `LHS += COUNT` or, with DOWN, `LHS -= COUNT` for the place of an atomic pointer (C17 6.5.16.2p1): one `lock xadd` of so many
// bytes. The value is the new pointer, or the old one for a postfix operator.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_atomic_pointer_step_cold(WfEngine* eng, WfVal lhs, WfVal count, bool down, bool is_post, uint8_t dst)
{
    const uint32_t plain = wf_ty_unatomic(eng, wf_val_type(lhs));
    const uint32_t cty = wf_ty_strip_atomic(wf_ty_promote_bitfield(wf_val_type(count)));
    if (!wf_compound_invalid(eng, down ? WF_TOK_SUB_ASSIGN : WF_TOK_ADD_ASSIGN, plain, cty))
    {
        const uint32_t size = wf_type_pointee_size(eng, plain);
        const bool is_unsigned = (cty & BUSTER_WF_TY_UNSIGNED) != 0u;
        const uint8_t base = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
        const uint8_t step = wf_atomic_pick_reg_cold(base, 0xFFu);
        const uint8_t old = wf_atomic_pick_reg_cold(base, step);
        const int32_t saved = wf_atomic_save_regs_cold(eng, dst);
        if (size == 0u && wf_vla_step_slot_cold(eng, plain) != 0)
        {
            wf_fail_cold(eng, "an atomic pointer to an array of variable length is not supported");
        }
        if (wf_val_is_imm(count))
        {
            const int64_t n = is_unsigned && wf_ty_size_log2(cty) < 3u ? (int64_t)(uint32_t)wf_val_disp(count) : wf_val_disp(count);
            wf_emit_movabs_i64_cold(eng, step, (uint64_t)n * (down ? 0u - (uint64_t)size : (uint64_t)size));
        }
        else
        {
            wf_atomic_load_rhs_cold(eng, count, wf_ty_scalar(3u, is_unsigned), wf_ty_is_i128(cty) || wf_ty_size_log2(cty) < 3u, step);
            if (size != 1u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_IMUL_RI, 3u, step, 0u, 0u, 0u, (int32_t)size));
            }
            if (down)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NEG_R, 3u, step, 0u, 0u, 0u, 0));
            }
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, old, step, 0u, 0u, 0));
        wf_emit_atomic_addr_cold(eng, lhs, WF_REG_R11);
        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, old, 3u, WF_ATOMIC_LOCK_XADD);
        if (!is_post)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RR, 3u, old, step, 0u, 0u, 0));
        }
        if (old != dst)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst, old, 0u, 0u, 0));
        }
        wf_atomic_restore_regs_cold(eng, dst, saved);
    }
    return wf_val_pack(dst, 0u, plain, 0);
}

// ---------------------------------------------------------------------------
// The operators
// ---------------------------------------------------------------------------

// `++` and `--` of the operand V. False, with *io_v what V's object has, where that is no atomic object of this file's.
static bool wf_expr_step_atomic(WfEngine* eng, WfVal* io_v, bool is_inc, bool is_post, uint8_t dst)
{
    const WfVal v = *io_v;
    const WfVal one = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 1);
    const bool memory = wf_val_is_atomic_memory(eng, v);
    const bool pointer = wf_val_is_atomic_pointer(v);
    if (memory || pointer)
    {
        wf_place_check_step_warm(eng, v, is_post ? (uint32_t)eng->expr_io[1] : eng->place_end - 1u, !is_post);
    }
    *io_v = memory    ? wf_emit_atomic_memory_update_cold(eng, is_inc ? WF_TOK_ADD_ASSIGN : WF_TOK_SUB_ASSIGN, v, one, is_post)
            : pointer ? wf_emit_atomic_pointer_step_cold(eng, v, one, !is_inc, is_post, dst)
                      : wf_emit_atomic_read_cold(eng, v);
    if (memory || pointer)
    {
        wf_place_mark_value(eng, *io_v); // It may lie in a slot.
    }
    return memory || pointer;
}

// What wf_expr_binop_io_cold does first in a unit with such objects: true if the operator is an assignment to one and is done, with its
// value in *out. Otherwise both operands are plain ones.
BUSTER_WF_PRESERVE_COLD
static bool wf_expr_binop_atomic_cold(WfEngine* eng, WfVal* out)
{
    const WfVal lv = eng->expr_io[0];
    const uint8_t tok = (uint8_t)eng->expr_io[1];
    const uint8_t dst = (uint8_t)((eng->expr_io[1] >> 8) & 15u);
    WfVal rv = wf_emit_atomic_read_cold(eng, eng->expr_io[2]);
    const bool assigns = tok >= WF_TOK_ASSIGN && tok <= WF_TOK_SHR_ASSIGN;
    const bool memory = assigns && wf_val_is_atomic_memory(eng, lv);
    const bool pointer = assigns && wf_val_is_atomic_pointer(lv);
    if (BUSTER_UNLIKELY((memory || pointer || (assigns && wf_ty_is_atomic_pointer(wf_val_type(lv)))) && wf_val_is_ov(rv)))
    {
        const uint8_t rdst = (!wf_val_is_stack(lv) && !wf_val_is_imm(lv) && wf_val_reg(lv) == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
        rv = wf_ov_emit_addr_cold(eng, wf_ov_val_id(rv), (WfType){ 0u, 0u }, rdst);
    }
    eng->expr_io[2] = rv;
    if (memory)
    {
        *out = tok == WF_TOK_ASSIGN ? wf_emit_atomic_memory_store_cold(eng, lv, rv) : wf_emit_atomic_memory_update_cold(eng, tok, lv, rv, false);
    }
    else if (pointer && (tok == WF_TOK_ADD_ASSIGN || tok == WF_TOK_SUB_ASSIGN))
    {
        *out = wf_emit_atomic_pointer_step_cold(eng, lv, rv, tok == WF_TOK_SUB_ASSIGN, false, dst);
    }
    else if (pointer)
    {
        // wf_emit_assign_op refuses the other operators.
        *out = wf_emit_atomic_read_cold(eng, wf_emit_assign_op(eng, tok, lv, rv, dst));
    }
    else
    {
        eng->expr_io[0] = wf_emit_atomic_read_cold(eng, lv);
    }
    return memory || pointer;
}

// The same for wf_expr_unary_io_cold. `&` takes the object's place, and a cast to void its own way (wf_discard_cast_cold).
BUSTER_WF_PRESERVE_COLD
static bool wf_expr_unary_atomic_cold(WfEngine* eng, WfVal* out)
{
    const uint64_t info = eng->expr_io[1];
    const uint8_t uop = (uint8_t)info;
    const bool steps = uop == WF_TOK_INC || uop == WF_TOK_DEC;
    const bool to_void = uop == 0xfeu && ((uint32_t)(info >> 16) & BUSTER_WF_CAST_VOID) != 0u;
    *out = eng->expr_io[0];
    const bool done = steps && wf_expr_step_atomic(eng, out, uop == WF_TOK_INC, false, (uint8_t)((info >> 8) & 15u));
    if (!steps && !to_void && uop != WF_TOK_AMP)
    {
        *out = wf_emit_atomic_read_cold(eng, *out);
    }
    eng->expr_io[0] = *out;
    return done;
}

// The same for wf_expr_postfix_slow_io_cold and the operator PK, with DST the register for its value. `.` takes a member's place.
BUSTER_WF_PRESERVE_COLD
static bool wf_expr_postfix_atomic_cold(WfEngine* eng, uint8_t pk, uint8_t dst, WfVal* out)
{
    const bool steps = pk == WF_TOK_INC || pk == WF_TOK_DEC;
    *out = eng->expr_io[0];
    const bool done = steps && wf_expr_step_atomic(eng, out, pk == WF_TOK_INC, true, dst);
    if (!steps && pk != WF_TOK_DOT)
    {
        *out = wf_emit_atomic_read_cold(eng, *out);
    }
    eng->expr_io[0] = *out;
    return done;
}

// Whether T is a deep pointer encoded as a stand-in struct (#6077).
static inline bool wf_atomic_is_deep_ptr(const WfEngine* eng, uint32_t t)
{
    const uint32_t sid = (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT &&
                                 eng->stand_in_count != 0u
                             ? (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT
                             : 0u;
    return sid != 0u && sid <= eng->struct_count &&
           (eng->structs[sid].overlap_flags & BUSTER_WF_STRUCT_STANDS_IN) == BUSTER_WF_STRUCT_IS_POINTER;
}

// Splits a parenthesized argument token range [args_s, args_e) into comma-separated slices, recording up to CAP
// slices in out_s/out_e, the total argument count in *out_nargs, and whether any argument (including a trailing comma)
// was empty in *out_empty (#5565).
BUSTER_WF_PRESERVE_COLD
static void wf_atomic_scan_args_cold(
    const uint8_t* kinds, uint32_t args_s, uint32_t args_e, uint32_t* out_s, uint32_t* out_e, uint32_t cap, uint32_t* out_nargs, bool* out_empty)
{
    uint32_t n = 0u;
    bool empty = false;
    if (args_s < args_e)
    {
        uint32_t q = args_s;
        bool more = true;
        while (more)
        {
            const uint32_t a_s = q;
            const uint32_t a_e = wf_find_comma(kinds, q, args_e);
            if (a_s >= a_e)
            {
                empty = true;
            }
            if (n < cap)
            {
                out_s[n] = a_s;
                out_e[n] = a_e;
            }
            n += 1u;
            more = a_e < args_e && kinds[a_e] == WF_TOK_COMMA;
            q = a_e + 1u;
        }
    }
    if (out_nargs != NULL)
    {
        *out_nargs = n;
    }
    if (out_empty != NULL)
    {
        *out_empty = empty;
    }
}

// Expected exact argument count for a keyword __atomic_* builtin or __sync_synchronize (#5565).
static inline uint32_t wf_atomic_kw_arity(uint8_t kw)
{
    uint32_t want = 3u;
    if (kw == WF_TOK_KW_SYNC_SYNCHRONIZE)
    {
        want = 0u;
    }
    else if (kw == WF_TOK_KW_ATOMIC_LOAD_N)
    {
        want = 2u;
    }
    else if (kw == WF_TOK_KW_ATOMIC_CMPXCHG_N)
    {
        want = 6u;
    }
    return want;
}

// Scans and validates the exact argument count (and absence of empty arguments / trailing commas) for a
// keyword __atomic_* builtin or __sync_synchronize (#5565).
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_kw_scan_args_cold(
    WfEngine* eng, uint8_t kw, uint32_t arg_s, uint32_t end_p, uint32_t* as, uint32_t* ae, uint32_t* out_nargs)
{
    uint32_t nargs = 0u;
    bool empty_arg = false;
    wf_atomic_scan_args_cold(eng->tile->kind, arg_s, end_p, as, ae, 6u, &nargs, &empty_arg);
    const uint32_t want = wf_atomic_kw_arity(kw);
    bool ok = !empty_arg && nargs == want;
    if (!ok && wf_checks_on(eng))
    {
        if (empty_arg)
        {
            wf_fail_cold(eng, "expected an expression in builtin argument list");
        }
        else
        {
            wf_fail_cold(eng, nargs < want ? "too few arguments to function call" : "too many arguments to function call");
        }
    }
    if (out_nargs != NULL)
    {
        *out_nargs = nargs;
    }
    return ok;
}

// Validates a keyword __atomic_* builtin or __sync_synchronize in unevaluated contexts (sizeof, __typeof__, _Generic) (#5565).
BUSTER_WF_PRESERVE_COLD
static void wf_atomic_kw_check_uneval_cold(WfEngine* eng, uint8_t kw, uint32_t arg_s, uint32_t end_p)
{
    uint32_t as[6] = { 0u };
    uint32_t ae[6] = { 0u };
    uint32_t nargs = 0u;
    if (wf_atomic_kw_scan_args_cold(eng, kw, arg_s, end_p, as, ae, &nargs) && kw != WF_TOK_KW_SYNC_SYNCHRONIZE)
    {
        const WfAtomicPtrInfo pinfo = wf_atomic_expr_pointee_info_cold(eng, as[0], ae[0], 0u);
        uint32_t val_ty = 0u;
        bool ok_ty = wf_atomic_require_ptr_info_cold(eng, pinfo) &&
                     wf_atomic_builtin_check_cold(eng, kw, wf_ty_strip_bitfield(pinfo.ptr_type.word), &val_ty);
        if (ok_ty && kw != WF_TOK_KW_ATOMIC_LOAD_N && wf_atomic_reject_const_cold(eng, pinfo.is_const))
        {
            ok_ty = false;
        }
        if (ok_ty)
        {
            const WfType base_plain = wf_atomic_strip_pointee_cold(eng, pinfo.target);
            if (kw == WF_TOK_KW_ATOMIC_LOAD_N)
            {
                (void)wf_atomic_expr_assign_compat_cold(eng, as[1], ae[1], wf_type_int(WF_RANK_INT, false),
                                                        "incompatible memory order type for atomic builtin");
            }
            else if (kw == WF_TOK_KW_ATOMIC_CMPXCHG_N)
            {
                (void)(wf_atomic_check_aux_ptr_cold(eng, as[1], ae[1], base_plain,
                                                    "atomic compare-exchange expected pointer has incompatible pointee type", NULL) &&
                       wf_atomic_expr_assign_compat_cold(eng, as[2], ae[2], base_plain,
                                                         "incompatible value type for atomic builtin") &&
                       wf_atomic_expr_assign_compat_cold(eng, as[3], ae[3], wf_type_int(WF_RANK_BOOL, false),
                                                         "incompatible weak argument type for atomic builtin") &&
                       wf_atomic_expr_assign_compat_cold(eng, as[4], ae[4], wf_type_int(WF_RANK_INT, false),
                                                         "incompatible memory order type for atomic builtin") &&
                       wf_atomic_expr_assign_compat_cold(eng, as[5], ae[5], wf_type_int(WF_RANK_INT, false),
                                                         "incompatible memory order type for atomic builtin"));
            }
            else
            {
                const bool is_ptr_arith = (wf_type_is_pointer(base_plain) || wf_atomic_is_deep_ptr(eng, base_plain.word)) &&
                                          (kw == WF_TOK_KW_ATOMIC_ADD_FETCH || kw == WF_TOK_KW_ATOMIC_SUB_FETCH ||
                                           kw == WF_TOK_KW_ATOMIC_FETCH_ADD || kw == WF_TOK_KW_ATOMIC_FETCH_SUB);
                const WfType want_val = is_ptr_arith ? wf_type_of_word(wf_ty_scalar(3u, false)) : base_plain;
                (void)(wf_atomic_expr_assign_compat_cold(eng, as[1], ae[1], want_val,
                                                         "incompatible value type for atomic builtin") &&
                       wf_atomic_expr_assign_compat_cold(eng, as[2], ae[2], wf_type_int(WF_RANK_INT, false),
                                                         "incompatible memory order type for atomic builtin"));
            }
        }
    }
}

// Whether raw pointee word DEREF is _Atomic-qualified.
static inline bool wf_atomic_pointee_is_atomic(const WfEngine* eng, uint32_t deref)
{
    return wf_ty_is_atomic(deref) ||
           (wf_has_atomic_objects(eng) && (wf_ty_is_atomic_pointer(deref) || wf_ty_is_atomic_record(eng, deref)));
}

// Validates the first argument's type RAW_PTY for an __atomic_* value builtin KW and writes its unatomic pointee type to
// *out_val_ty. Accepts pointers/arrays to non-_Atomic 1, 2, 4, 8 or 16-byte integers (and pointers for non-bitwise ops),
// plus float/double for load_n, store_n and exchange_n; refuses _Atomic pointees (following Clang), structs, unions,
// vectors, complex types, long double, __float128, void, arrays, function pointers and non-pointers (#6679, #5565).
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_builtin_check_cold(WfEngine* eng, uint8_t kw, uint32_t raw_pty, uint32_t* out_val_ty)
{
    bool ok = false;
    const uint32_t plain_p = wf_ty_unatomic(eng, raw_pty);
    const bool is_ptr = (((plain_p & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u && !wf_ty_is_fn_type(plain_p)) ||
                         wf_atomic_is_deep_ptr(eng, plain_p)) &&
                        !(wf_ty_is_fnptr(plain_p) && (plain_p & 3u) == 3u);
    if (!is_ptr)
    {
        wf_fail_cold(eng, "atomic builtin requires a pointer to an object");
    }
    else
    {
        const bool is_void_ptr = (plain_p & ~BUSTER_WF_TY_ATOMIC) == (3u | (1u << BUSTER_WF_TY_PTR_SHIFT));
        const uint32_t deref = wf_ty_deref_ext(eng, plain_p);
        const bool is_atomic_obj = wf_atomic_pointee_is_atomic(eng, deref);
        const uint32_t val_ty = wf_ty_unatomic(eng, deref);
        const bool is_bitwise = kw == WF_TOK_KW_ATOMIC_FETCH_OR || kw == WF_TOK_KW_ATOMIC_FETCH_AND || kw == WF_TOK_KW_ATOMIC_FETCH_XOR;
        const bool is_ptr_val = !is_bitwise &&
                                (((val_ty & BUSTER_WF_TY_PTR_MASK) != 0u && (val_ty & BUSTER_WF_TY_ARRAY) == 0u) ||
                                 wf_atomic_is_deep_ptr(eng, val_ty));
        const bool is_int_scalar = (val_ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY |
                                              BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128)) == 0u;
        const bool is_i128 = wf_ty_is_i128(val_ty);
        const bool is_fp = wf_ty_is_float(val_ty) &&
                           (kw == WF_TOK_KW_ATOMIC_LOAD_N || kw == WF_TOK_KW_ATOMIC_STORE_N || kw == WF_TOK_KW_ATOMIC_EXCHANGE_N);
        if (!is_void_ptr && !is_atomic_obj && (is_int_scalar || is_ptr_val || is_i128 || is_fp))
        {
            *out_val_ty = val_ty;
            ok = true;
        }
        else
        {
            wf_fail_cold(eng, "atomic builtin operand type is not supported");
        }
    }
    return ok;
}

// Lowers a 16-byte __int128 / unsigned __int128 __atomic_* value builtin via libatomic (#6679).
// PSLOT holds the 8-byte target address already evaluated. VAL_TY is the unatomic 128-bit integer type.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_atomic_builtin_16_cold(WfEngine* eng, uint8_t kw, int32_t pslot, uint32_t val_ty,
                                            const uint32_t* args_s, const uint32_t* args_e, uint32_t nargs, uint32_t arg_live)
{
    WfVal result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    const bool is_load = kw == WF_TOK_KW_ATOMIC_LOAD_N;
    const bool is_store = kw == WF_TOK_KW_ATOMIC_STORE_N;
    const uint32_t mo_idx = is_load ? 1u : 2u;
    int32_t vslot = 0;

    wf_maybe_flush_mops(eng);
    wf_call_save_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);

    if (!is_load && nargs >= 2u && !eng->failed)
    {
        const WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
        if (!eng->failed)
        {
            const WfVal cast_v = wf_emit_cast_cold(eng, vv, val_ty, WF_REG_RAX);
            if (!eng->failed)
            {
                vslot = wf_i128_alloc_temp_cold(eng);
                const uint8_t vbase = wf_val_is_stack(cast_v) ? WF_REG_RBP : wf_val_reg(cast_v);
                wf_emit_i128_copy_cold(eng, WF_REG_RBP, vslot, vbase, wf_val_disp(cast_v));
            }
        }
    }

    int32_t mslot = 0;
    if (!eng->failed && mo_idx < nargs)
    {
        const WfVal mv = wf_lower_expr_slice_ex(eng, args_s[mo_idx], args_e[mo_idx], WF_REG_RAX, arg_live);
        if (!eng->failed)
        {
            const WfVal cast_m = wf_emit_cast_cold(eng, mv, wf_ty_scalar(2u, false), WF_REG_RAX);
            if (!eng->failed)
            {
                wf_emit_load_lval(eng, cast_m, WF_REG_RAX);
                eng->fn_next_slot -= 8;
                mslot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, mslot));
            }
        }
    }

    if (!eng->failed)
    {
        WfAtomicFn fn = WF_ATOMIC_FN_LOAD_16;
        switch (kw)
        {
            case WF_TOK_KW_ATOMIC_LOAD_N: fn = WF_ATOMIC_FN_LOAD_16; break;
            case WF_TOK_KW_ATOMIC_STORE_N: fn = WF_ATOMIC_FN_STORE_16; break;
            case WF_TOK_KW_ATOMIC_EXCHANGE_N: fn = WF_ATOMIC_FN_EXCHANGE_16; break;
            case WF_TOK_KW_ATOMIC_ADD_FETCH:
            case WF_TOK_KW_ATOMIC_FETCH_ADD: fn = WF_ATOMIC_FN_FETCH_ADD; break;
            case WF_TOK_KW_ATOMIC_SUB_FETCH:
            case WF_TOK_KW_ATOMIC_FETCH_SUB: fn = WF_ATOMIC_FN_FETCH_SUB; break;
            case WF_TOK_KW_ATOMIC_FETCH_OR: fn = WF_ATOMIC_FN_FETCH_OR; break;
            case WF_TOK_KW_ATOMIC_FETCH_AND: fn = WF_ATOMIC_FN_FETCH_AND; break;
            case WF_TOK_KW_ATOMIC_FETCH_XOR: fn = WF_ATOMIC_FN_FETCH_XOR; break;
            default: break;
        }
        const int32_t rslot = is_store ? 0 : wf_i128_alloc_temp_cold(eng);
        wf_maybe_flush_mops(eng);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, pslot));
        if (is_load)
        {
            if (mslot != 0)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, mslot));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RSI, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
            }
        }
        else
        {
            if (vslot != 0)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, vslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, vslot + 8));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RSI, WF_REG_RSI, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RDX, WF_REG_RDX, 0u, 0u, 0));
            }
            if (mslot != 0)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, mslot));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
            }
        }
        wf_atomic_call(eng, fn);
        if (!is_store)
        {
            if (kw == WF_TOK_KW_ATOMIC_ADD_FETCH || kw == WF_TOK_KW_ATOMIC_SUB_FETCH)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, vslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R8, WF_REG_RBP, 0u, 0u, vslot + 8));
                if (kw == WF_TOK_KW_ATOMIC_ADD_FETCH)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                    static const uint8_t adc_rdx_r8[3] = { 0x4Cu, 0x11u, 0xC2u };
                    wf_emit_raw_cold(eng, adc_rdx_r8, 3u);
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                    static const uint8_t sbb_rdx_r8[3] = { 0x4Cu, 0x19u, 0xC2u };
                    wf_emit_raw_cold(eng, sbb_rdx_r8, 3u);
                }
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot + 8));
            result = wf_frame_place(val_ty, rslot);
        }
    }
    wf_call_restore_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
    return result;
}

// Validates that RAW_PTY is a pointer/array to an object (or function if ALLOW_FN, matching Clang for test_and_set/clear) (#5565).
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_any_ptr_check_cold(WfEngine* eng, uint32_t raw_pty, bool allow_fn)
{
    const uint32_t plain_p = wf_ty_unatomic(eng, raw_pty);
    const bool is_fn = wf_ty_is_fn_type(plain_p) || (wf_ty_is_fnptr(plain_p) && (plain_p & 3u) == 3u);
    const bool is_ptr = (plain_p & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u || wf_atomic_is_deep_ptr(eng, plain_p);
    const bool ok = (is_ptr && (allow_fn || !is_fn)) || (allow_fn && is_fn);
    if (!ok)
    {
        wf_fail_cold(eng, "atomic builtin requires a pointer to an object");
    }
    return ok;
}

// Validates that RAW_PTY is a pointer/array to a non-_Atomic 1, 2, 4, 8 or 16-byte integer scalar for bitwise __atomic_* RMW (#5565).
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_bitrmw_check_cold(WfEngine* eng, uint32_t raw_pty, uint32_t* out_val_ty)
{
    bool ok = false;
    if (wf_atomic_any_ptr_check_cold(eng, raw_pty, false))
    {
        const uint32_t plain_p = wf_ty_unatomic(eng, raw_pty);
        const bool is_void_ptr = (plain_p & ~BUSTER_WF_TY_ATOMIC) == (3u | (1u << BUSTER_WF_TY_PTR_SHIFT));
        const uint32_t deref = wf_ty_deref_ext(eng, plain_p);
        const bool is_atomic_obj = wf_atomic_pointee_is_atomic(eng, deref);
        const uint32_t val_ty = wf_ty_unatomic(eng, deref);
        const bool is_int_scalar = (val_ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY |
                                              BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128)) == 0u;
        const bool is_i128 = wf_ty_is_i128(val_ty);
        if (!is_void_ptr && !is_atomic_obj && (is_int_scalar || is_i128))
        {
            *out_val_ty = val_ty;
            ok = true;
        }
        else
        {
            wf_fail_cold(eng, "atomic builtin operand type is not supported");
        }
    }
    return ok;
}

// Validates that RAW_PTY is a pointer/array to a complete non-void non-function non-_Atomic object for generic __atomic_* (#5565).
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_generic_check_cold(WfEngine* eng, uint32_t raw_pty, uint32_t* out_val_ty, uint32_t* out_size)
{
    bool ok = false;
    if (wf_atomic_any_ptr_check_cold(eng, raw_pty, false))
    {
        const uint32_t plain_p = wf_ty_unatomic(eng, raw_pty);
        const bool is_void_ptr = (plain_p & ~BUSTER_WF_TY_ATOMIC) == (3u | (1u << BUSTER_WF_TY_PTR_SHIFT));
        const uint32_t deref = wf_ty_deref_ext(eng, plain_p);
        const bool is_atomic_obj = wf_atomic_pointee_is_atomic(eng, deref);
        const uint32_t val_ty = wf_ty_unatomic(eng, deref);
        const bool is_incomplete = (val_ty & BUSTER_WF_TY_STRUCT) != 0u && (val_ty & BUSTER_WF_TY_PTR_MASK) == 0u &&
                                   (val_ty & BUSTER_WF_TY_ARRAY) == 0u && !wf_type_complete(eng, wf_type_of_word(val_ty));
        const uint32_t sz = !is_void_ptr && !is_atomic_obj && !wf_ty_is_fn_type(val_ty) && !is_incomplete ? wf_type_byte_size(eng, val_ty) : 0u;
        if (sz != 0u)
        {
            *out_val_ty = val_ty;
            *out_size = sz;
            ok = true;
        }
        else
        {
            wf_fail_cold(eng, "atomic builtin operand type is not supported");
        }
    }
    return ok;
}

// Whether [s, e) is a pure unary `&lval` expression (no top-level binary, conditional, comma or assignment operators).
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_is_unary_amp_expr_cold(const uint8_t* kinds, uint32_t s, uint32_t e)
{
    bool ok = s + 1u < e && kinds[s] == WF_TOK_AMP;
    if (ok)
    {
        uint32_t pd = 0u;
        uint32_t bd = 0u;
        uint32_t gd = 0u;
        bool seen_operand = false;
        for (uint32_t q = s + 1u; q < e && ok; q += 1u)
        {
            const uint8_t k = kinds[q];
            if (k == WF_TOK_LPAREN)
            {
                pd += 1u;
                seen_operand = true;
            }
            else if (k == WF_TOK_RPAREN)
            {
                ok = pd > 0u;
                pd -= ok ? 1u : 0u;
            }
            else if (k == WF_TOK_LBRACKET)
            {
                bd += 1u;
            }
            else if (k == WF_TOK_RBRACKET)
            {
                ok = bd > 0u;
                bd -= ok ? 1u : 0u;
            }
            else if (k == WF_TOK_LBRACE)
            {
                gd += 1u;
            }
            else if (k == WF_TOK_RBRACE)
            {
                ok = gd > 0u;
                gd -= ok ? 1u : 0u;
            }
            else if (pd == 0u && bd == 0u && gd == 0u)
            {
                if (k == WF_TOK_IDENT)
                {
                    seen_operand = true;
                }
                else if (k == WF_TOK_STAR && !seen_operand)
                {
                    // Leading unary `*` inside `&*p`.
                }
                else if (k != WF_TOK_DOT && k != WF_TOK_ARROW)
                {
                    ok = false;
                }
            }
        }
        ok = ok && pd == 0u && bd == 0u && gd == 0u && seen_operand;
    }
    return ok;
}

// Authoritative pointee query across __atomic_*, __sync_*, and __c11_atomic_*: recovers guaranteed alignment
// (including under/over-aligned typedefs and packed struct members), qualifiers, _Atomic-ness, void*-ness, and
// null-pointer-constant status from [ptr_s, ptr_e) without evaluating it (#5565). Sets info.inferred=false if
// speculative type inference fails so callers never silently drop qualifier or compatibility checks.
BUSTER_WF_PRESERVE_COLD
static WfAtomicPtrInfo wf_atomic_expr_pointee_info_cold(WfEngine* eng, uint32_t ptr_s, uint32_t ptr_e, uint32_t fallback_ty)
{
    WfAtomicPtrInfo info = {
        .ptr_type = wf_type_of_word(0u),
        .target = wf_type_of_word(fallback_ty),
        .align = 1u,
        .inferred = false,
        .is_const = false,
        .is_volatile = false,
        .is_atomic = false,
        .is_void_ptr = false,
        .is_null = false,
    };
    const uint32_t binds = eng->undo_count;
    const uint32_t tags = eng->tag_undo_count;
    const WfFailure was = wf_failure_now(eng);
    if (ptr_s < ptr_e)
    {
        const WfExprInfo pi = wf_infer_expr_type_cold(eng, ptr_s, ptr_e, NULL);
        if (eng->failed == was.failed)
        {
            info.inferred = true;
            info.ptr_type = pi.type;
            info.is_null = (pi.flags & BUSTER_WF_EXPR_NULL_POINTER) != 0u;
            const uint32_t plain_p = wf_ty_unatomic(eng, wf_ty_strip_bitfield(pi.type.word));
            const bool is_ptr_or_arr = (plain_p & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u || wf_atomic_is_deep_ptr(eng, plain_p);
            const bool is_fn = wf_ty_is_fn_type(plain_p) || (wf_ty_is_fnptr(plain_p) && (plain_p & 3u) == 3u);
            info.is_void_ptr = (plain_p & ~BUSTER_WF_TY_ATOMIC) == (3u | (1u << BUSTER_WF_TY_PTR_SHIFT));
            if (is_ptr_or_arr || is_fn)
            {
                info.target = wf_ty_is_fn_type(plain_p) ? pi.type : wf_type_target(eng, pi.type);
                const WfTypeCode tq = wf_type_own_quals(eng, info.target.code);
                info.is_const = (tq & BUSTER_WF_TYPE_CONST) != 0u;
                info.is_volatile = (tq & BUSTER_WF_TYPE_VOLATILE) != 0u;
                info.is_atomic = wf_type_kind(eng, wf_type_canonical(eng, info.target)) == WF_ROW_ATOMIC ||
                                 wf_atomic_pointee_is_atomic(eng, info.target.word);
                if (info.is_void_ptr || is_fn)
                {
                    info.align = 1u;
                }
                else if (wf_atomic_is_deep_ptr(eng, plain_p))
                {
                    info.align = wf_type_align(eng, wf_ty_unatomic(eng, wf_ty_deref_ext(eng, plain_p)));
                }
                else
                {
                    info.align = wf_type_alignment(eng, info.target);
                }
                const uint8_t* const kinds = eng->tile->kind;
                uint32_t s = ptr_s;
                uint32_t e = ptr_e;
                while (s + 2u < e && kinds[s] == WF_TOK_LPAREN && wf_group_end(kinds, s, e) == e)
                {
                    s += 1u;
                    e -= 1u;
                }
                if (wf_atomic_is_unary_amp_expr_cold(kinds, s, e))
                {
                    const WfExprInfo sub = wf_infer_expr_type_cold(eng, s + 1u, e, NULL);
                    if (eng->failed == was.failed && sub.alignment != BUSTER_WF_ALIGN_TYPE)
                    {
                        const uint32_t sub_align = UINT32_C(1) << sub.alignment;
                        if (sub_align < info.align)
                        {
                            info.align = sub_align;
                        }
                    }
                }
            }
            if (!info.is_null && !is_ptr_or_arr && !is_fn &&
                (plain_p & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) == 0u)
            {
                uint32_t next = ptr_s;
                const WfConst pc = wf_eval_const_expr_named_cold(eng, ptr_s, ptr_e, &next);
                info.is_null = eng->failed == was.failed && next == ptr_e && wf_const_known(&pc) &&
                               pc.kind == WF_CONST_INT && pc.integer == 0;
            }
        }
    }
    wf_bind_pop_to(eng, binds);
    if (tags < eng->tag_undo_count)
    {
        wf_tag_pop_to(eng, tags);
    }
    wf_failure_take_back(eng, was);
    info.align = info.align != 0u ? info.align : 1u;
    return info;
}

// Fails cleanly if speculative pointee inference could not recover INFO, so a successful lowering can never
// silently drop const, volatile, _Atomic, alignment, or pointee-compatibility checks (#5565).
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_require_ptr_info_cold(WfEngine* eng, WfAtomicPtrInfo info)
{
    if (!info.inferred && !eng->failed)
    {
        wf_fail_cold(eng, "atomic builtin cannot determine pointer operand type");
    }
    return info.inferred && !eng->failed;
}

// Rejects a const-qualified atomic write destination (#5565).
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_reject_const_cold(WfEngine* eng, bool is_const)
{
    if (is_const)
    {
        wf_fail_cold(eng, "atomic write destination cannot be const-qualified");
    }
    return is_const;
}

// Strips outer qualifiers, alignment rows, and outer _Atomic from a pointee WfType (preserving inner qualifiers).
BUSTER_WF_PRESERVE_COLD
static WfType wf_atomic_strip_pointee_cold(WfEngine* eng, WfType t)
{
    t = wf_type_canonical(eng, t);
    if (wf_type_kind(eng, t) == WF_ROW_ATOMIC)
    {
        t = wf_type_canonical(eng, wf_type_row_part(eng, wf_type_row_of(eng, t.code)));
    }
    t.word = wf_ty_unatomic(eng, t.word);
    return t;
}

// Authoritative C17 6.5.16.1 simple-assignment compatibility check across all three atomic families (matching Clang
// -std=c17 -pedantic-errors): validates converting SRC (with SRC_IS_NULL if a null pointer constant) to unqualified
// non-_Atomic parameter type DST (#5565). Preserves exact scalar-from-struct/void diagnostics when applicable.
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_assign_compat_cold(WfEngine* eng, WfType src, WfType dst, bool src_is_null, const char* msg)
{
    WfType cs = wf_atomic_strip_pointee_cold(eng, src);
    WfType cd = wf_atomic_strip_pointee_cold(eng, dst);
    cs.word = wf_ty_strip_bitfield(cs.word);
    cd.word = wf_ty_strip_bitfield(cd.word);
    if (wf_type_is_array(cs))
    {
        cs = wf_type_pointer_to(eng, wf_type_element(eng, cs));
    }
    else if (wf_ty_is_fn_type(cs.word))
    {
        cs = wf_type_pointer_to(eng, cs);
    }

    const bool dst_ptr = wf_type_is_pointer(cd) || wf_atomic_is_deep_ptr(eng, cd.word);
    const bool src_ptr = wf_type_is_pointer(cs) || wf_atomic_is_deep_ptr(eng, cs.word);
    const bool dst_cx = !dst_ptr && wf_ty_is_complex(eng, cd.word);
    const bool src_cx = !src_ptr && wf_ty_is_complex(eng, cs.word);
    const bool dst_vec = !dst_ptr && wf_ty_is_vector(eng, cd.word);
    const bool src_vec = !src_ptr && wf_ty_is_vector(eng, cs.word);
    const bool dst_rec = !dst_ptr && !dst_cx && !dst_vec && (cd.word & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
    const bool src_rec = !src_ptr && !src_cx && !src_vec && (cs.word & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
    const bool src_void = !src_ptr && (cs.word & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) == BUSTER_WF_TY_VOID;
    const bool dst_bool = !dst_ptr && wf_ty_is_bool(cd.word);
    const bool dst_arith = !dst_ptr && !dst_rec && !dst_vec && (cd.word & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == 0u;
    const bool src_arith = !src_ptr && !src_rec && !src_vec && !src_void && (cs.word & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == 0u;

    bool ok = false;
    const char* err = msg;
    if (dst_bool)
    {
        ok = src_arith || src_ptr;
    }
    else if (dst_arith)
    {
        ok = src_arith;
    }
    else if (dst_rec || dst_vec)
    {
        ok = wf_type_compatible(eng, cs, cd);
    }
    else if (dst_ptr)
    {
        if (src_is_null)
        {
            ok = true;
        }
        else if (src_ptr)
        {
            const WfType dt = wf_type_target(eng, cd);
            const WfType st = wf_type_target(eng, cs);
            const WfTypeCode dq = wf_type_own_quals(eng, dt.code);
            const WfTypeCode sq = wf_type_own_quals(eng, st.code);
            const bool quals_ok = (sq & ~dq) == 0u;
            const bool dt_fn = wf_ty_is_fn_type(dt.word);
            const bool st_fn = wf_ty_is_fn_type(st.word);
            const bool dt_void = !wf_type_is_pointer(dt) && !wf_atomic_is_deep_ptr(eng, dt.word) && !dt_fn &&
                                 (dt.word & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) == BUSTER_WF_TY_VOID;
            const bool st_void = !wf_type_is_pointer(st) && !wf_atomic_is_deep_ptr(eng, st.word) && !st_fn &&
                                 (st.word & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) == BUSTER_WF_TY_VOID;
            const bool dt_at = wf_type_kind(eng, wf_type_canonical(eng, dt)) == WF_ROW_ATOMIC || wf_atomic_pointee_is_atomic(eng, dt.word);
            const bool st_at = wf_type_kind(eng, wf_type_canonical(eng, st)) == WF_ROW_ATOMIC || wf_atomic_pointee_is_atomic(eng, st.word);
            if (quals_ok)
            {
                if (dt_void || st_void)
                {
                    ok = !dt_fn && !st_fn && (!st_at || dt_at);
                }
                else
                {
                    ok = wf_type_compatible(eng, wf_type_canonical(eng, dt), wf_type_canonical(eng, st));
                }
            }
        }
    }
    if (!ok)
    {
        if (!dst_rec && !dst_vec && src_void)
        {
            err = "a void expression cannot be used as a value";
        }
        else if (!dst_rec && !dst_vec && src_rec)
        {
            err = "a struct or union value cannot be converted to a scalar type";
        }
        wf_fail_cold(eng, err);
    }
    return ok;
}

// Infers the type of [s, e) without evaluating it and validates C17 simple assignment to DST (#5565).
// Preserves any syntax/name error reported by wf_infer_expr_type_cold.
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_expr_assign_compat_cold(WfEngine* eng, uint32_t s, uint32_t e, WfType dst, const char* msg)
{
    bool ok = false;
    const uint32_t binds = eng->undo_count;
    const uint32_t tags = eng->tag_undo_count;
    const WfExprInfo ei = wf_infer_expr_type_cold(eng, s, e, NULL);
    bool is_null = !eng->failed && (ei.flags & BUSTER_WF_EXPR_NULL_POINTER) != 0u;
    if (!eng->failed && !is_null && (wf_type_is_pointer(dst) || wf_atomic_is_deep_ptr(eng, dst.word)))
    {
        const uint32_t w = wf_ty_unatomic(eng, wf_ty_strip_bitfield(ei.type.word));
        if ((w & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) == 0u &&
            !wf_ty_is_fn_type(w) && !wf_atomic_is_deep_ptr(eng, w))
        {
            const WfFailure was = wf_failure_now(eng);
            uint32_t next = s;
            const WfConst pc = wf_eval_const_expr_named_cold(eng, s, e, &next);
            is_null = eng->failed == was.failed && next == e && wf_const_known(&pc) &&
                      pc.kind == WF_CONST_INT && pc.integer == 0;
            wf_failure_take_back(eng, was);
        }
    }
    wf_bind_pop_to(eng, binds);
    if (tags < eng->tag_undo_count)
    {
        wf_tag_pop_to(eng, tags);
    }
    if (!eng->failed)
    {
        ok = wf_atomic_assign_compat_cold(eng, ei.type, dst, is_null, msg);
    }
    return ok;
}

// Validates an auxiliary pointer operand [s, e) (`expected` in compare-exchange, or `ret`/`val`/`expected`/`desired`
// in generic __atomic_*) as C17-assignable to `T *` where T is BASE_PLAIN_TARGET (unqualified, non-_Atomic), matching
// Clang -std=c17 -pedantic-errors (#5565). Writes its recovered WfAtomicPtrInfo to *out_info if non-NULL.
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_check_aux_ptr_cold(
    WfEngine* eng, uint32_t s, uint32_t e, WfType base_plain_target, const char* msg, WfAtomicPtrInfo* out_info)
{
    const WfAtomicPtrInfo info = wf_atomic_expr_pointee_info_cold(eng, s, e, 0u);
    bool ok = wf_atomic_require_ptr_info_cold(eng, info);
    if (ok)
    {
        const WfType want_ptr = wf_type_pointer_to(eng, wf_atomic_strip_pointee_cold(eng, base_plain_target));
        ok = wf_atomic_assign_compat_cold(eng, info.ptr_type, want_ptr, info.is_null, msg);
    }
    if (out_info != NULL)
    {
        *out_info = info;
    }
    return ok;
}

// Validates that [ptr_s, ptr_e) is an object pointer, array, or null pointer constant for __atomic_is_lock_free (#5565).
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_is_lock_free_ptr_valid_cold(WfEngine* eng, uint32_t ptr_s, uint32_t ptr_e)
{
    bool ok = false;
    const uint32_t binds = eng->undo_count;
    const uint32_t tags = eng->tag_undo_count;
    const WfExprInfo pi = wf_infer_expr_type_cold(eng, ptr_s, ptr_e, NULL);
    if (!eng->failed)
    {
        const uint32_t plain_p = wf_ty_unatomic(eng, pi.type.word);
        const bool is_fn = wf_ty_is_fn_type(plain_p) || (wf_ty_is_fnptr(plain_p) && (plain_p & 3u) == 3u);
        const bool is_ptr = !is_fn && (((plain_p & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u) ||
                                       wf_atomic_is_deep_ptr(eng, plain_p));
        bool is_null = !is_fn && (pi.flags & BUSTER_WF_EXPR_NULL_POINTER) != 0u;
        if (!is_null && !is_ptr && !is_fn)
        {
            const WfFailure was = wf_failure_now(eng);
            uint32_t next = ptr_s;
            const WfConst pc = wf_eval_const_expr_named_cold(eng, ptr_s, ptr_e, &next);
            is_null = eng->failed == was.failed && next == ptr_e && wf_const_known(&pc) &&
                      pc.kind == WF_CONST_INT && pc.integer == 0;
            wf_failure_take_back(eng, was);
        }
        ok = is_ptr || is_null;
        if (!ok)
        {
            wf_fail_cold(eng, "atomic lock-free query requires a pointer operand");
        }
    }
    wf_bind_pop_to(eng, binds);
    if (tags < eng->tag_undo_count)
    {
        wf_tag_pop_to(eng, tags);
    }
    return ok;
}

// Evaluates __atomic_always_lock_free(SIZE, [ptr_s, ptr_e)) without evaluating the pointer expression (#5565).
BUSTER_WF_PRESERVE_COLD
static bool wf_atomic_always_lock_free_ptr_cold(WfEngine* eng, int64_t size, uint32_t ptr_s, uint32_t ptr_e, bool check_ptr)
{
    bool lock_free = false;
    const WfExprInfo pi = wf_infer_expr_type_cold(eng, ptr_s, ptr_e, NULL);
    if (!eng->failed)
    {
        const uint32_t plain_p = wf_ty_unatomic(eng, pi.type.word);
        const bool is_fn = wf_ty_is_fn_type(plain_p) || (wf_ty_is_fnptr(plain_p) && (plain_p & 3u) == 3u);
        const bool is_ptr = !is_fn && (((plain_p & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u) ||
                                       wf_atomic_is_deep_ptr(eng, plain_p));
        bool is_null = !is_fn && (pi.flags & BUSTER_WF_EXPR_NULL_POINTER) != 0u;
        if (!is_null && is_ptr)
        {
            const WfFailure was = wf_failure_now(eng);
            uint32_t next = ptr_s;
            const WfConst pc = wf_eval_const_expr_named_cold(eng, ptr_s, ptr_e, &next);
            is_null = eng->failed == was.failed && next == ptr_e && wf_const_known(&pc) &&
                      ((pc.kind == WF_CONST_INT && pc.integer == 0) ||
                       (pc.kind == WF_CONST_ADDRESS && pc.address.storage == WF_BASE_NONE && pc.address.offset == 0));
            wf_failure_take_back(eng, was);
        }
        if (check_ptr && !is_null && !is_ptr)
        {
            wf_fail_cold(eng, "atomic lock-free query requires a pointer operand");
        }
        else if (size == 0 || size == 1 || size == 2 || size == 4 || size == 8)
        {
            uint32_t align = 16u;
            bool is_void_ptr = false;
            if (!is_null && is_ptr)
            {
                is_void_ptr = (plain_p & ~BUSTER_WF_TY_ATOMIC) == (3u | (1u << BUSTER_WF_TY_PTR_SHIFT));
                if (is_void_ptr)
                {
                    align = 1u;
                }
                else if (wf_atomic_is_deep_ptr(eng, plain_p))
                {
                    align = wf_type_align(eng, wf_ty_unatomic(eng, wf_ty_deref_ext(eng, plain_p)));
                }
                else
                {
                    align = wf_type_alignment(eng, wf_type_target(eng, pi.type));
                }
            }
            lock_free = !(is_void_ptr && size == 0) && (uint64_t)align >= (uint64_t)size;
        }
    }
    return lock_free;
}

// Constant-folds __atomic_always_lock_free(size, ptr) from arguments [from, end) (#5565).
BUSTER_WF_PRESERVE_COLD
static WfConst wf_eval_always_lock_free_const_cold(WfEngine* eng, uint32_t from, uint32_t end)
{
    const WfType bool_ty = wf_type_int(WF_RANK_BOOL, false);
    WfConst result = wf_const_unknown(bool_ty, WF_REASON_OPERANDS);
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t as[2] = { 0u, 0u };
    uint32_t ae[2] = { 0u, 0u };
    uint32_t nargs = 0u;
    bool empty_arg = false;
    wf_atomic_scan_args_cold(kinds, from, end, as, ae, 2u, &nargs, &empty_arg);
    if (empty_arg)
    {
        wf_fail_cold(eng, "expected an expression in atomic builtin argument list");
    }
    else if (nargs != 2u)
    {
        wf_fail_cold(eng, nargs < 2u ? "too few arguments to function call" : "too many arguments to function call");
    }
    else
    {
        uint32_t next = as[0];
        const WfConst sz_c = wf_eval_const_expr_named_cold(eng, as[0], ae[0], &next);
        if (!eng->failed && next == ae[0] && wf_const_is_integer(&sz_c) && wf_facts_accepted(sz_c.facts) == WF_ANSWER_YES)
        {
            const bool lf = wf_atomic_always_lock_free_ptr_cold(eng, (int64_t)sz_c.integer, as[1], ae[1], true);
            if (!eng->failed)
            {
                result = wf_const_integer(lf ? 1 : 0, bool_ty);
            }
        }
        else if (!eng->failed)
        {
            wf_fail_cold(eng, "__atomic_always_lock_free requires a constant size");
        }
    }
    return result;
}

// Validates argument count, empty boundaries, and operand types of a named __atomic_* builtin in an unevaluated context (#5565).
BUSTER_WF_PRESERVE_COLD
static void wf_atomic_check_uneval_cold(WfEngine* eng, const WfAtomicBuiltin* ab, uint32_t args_s, uint32_t args_e)
{
    const uint8_t* const kinds = eng->tile->kind;
    const WfAtomicBuiltinKind kind = (WfAtomicBuiltinKind)ab->kind;
    uint32_t as[8] = { 0u };
    uint32_t ae[8] = { 0u };
    uint32_t total = 0u;
    bool empty_arg = false;
    wf_atomic_scan_args_cold(kinds, args_s, args_e, as, ae, 8u, &total, &empty_arg);
    if (kind == WF_AB_ALWAYS_LOCK_FREE)
    {
        (void)wf_eval_always_lock_free_const_cold(eng, args_s, args_e);
    }
    else if (empty_arg)
    {
        wf_fail_cold(eng, "expected an expression in atomic builtin argument list");
    }
    else if (total < ab->least || total > ab->most)
    {
        wf_fail_cold(eng, total < ab->least ? "too few arguments to function call" : "too many arguments to function call");
    }
    else
    {
        if (kind == WF_AB_THREAD_FENCE || kind == WF_AB_SIGNAL_FENCE)
        {
            (void)wf_atomic_expr_assign_compat_cold(eng, as[0], ae[0], wf_type_int(WF_RANK_INT, false),
                                                    "incompatible memory order type for atomic builtin");
        }
        else if (kind == WF_AB_IS_LOCK_FREE)
        {
            if (wf_atomic_expr_assign_compat_cold(eng, as[0], ae[0], wf_type_of_word(wf_ty_scalar(3u, true)),
                                                  "incompatible argument type for atomic builtin"))
            {
                (void)wf_atomic_is_lock_free_ptr_valid_cold(eng, as[1], ae[1]);
            }
        }
        else if (kind == WF_AB_TEST_AND_SET || kind == WF_AB_CLEAR)
        {
            const WfExprInfo pi = wf_infer_expr_type_cold(eng, as[0], ae[0], NULL);
            if (!eng->failed && wf_atomic_any_ptr_check_cold(eng, wf_ty_strip_bitfield(pi.type.word), true))
            {
                const WfType target = wf_ty_is_fn_type(wf_ty_unatomic(eng, pi.type.word)) ? pi.type : wf_type_target(eng, pi.type);
                if (!wf_atomic_reject_const_cold(eng, (wf_type_own_quals(eng, target.code) & BUSTER_WF_TYPE_CONST) != 0u))
                {
                    (void)wf_atomic_expr_assign_compat_cold(eng, as[1], ae[1], wf_type_int(WF_RANK_INT, false),
                                                            "incompatible memory order type for atomic builtin");
                }
            }
        }
        else if (kind <= WF_AB_FETCH_NAND)
        {
            const WfExprInfo pi = wf_infer_expr_type_cold(eng, as[0], ae[0], NULL);
            uint32_t val_ty = 0u;
            if (!eng->failed && wf_atomic_bitrmw_check_cold(eng, wf_ty_strip_bitfield(pi.type.word), &val_ty))
            {
                const WfType target = wf_type_target(eng, pi.type);
                if (!wf_atomic_reject_const_cold(eng, (wf_type_own_quals(eng, target.code) & BUSTER_WF_TYPE_CONST) != 0u) &&
                    wf_atomic_expr_assign_compat_cold(eng, as[1], ae[1], wf_atomic_strip_pointee_cold(eng, target),
                                                      "incompatible value type for atomic builtin"))
                {
                    (void)wf_atomic_expr_assign_compat_cold(eng, as[2], ae[2], wf_type_int(WF_RANK_INT, false),
                                                            "incompatible memory order type for atomic builtin");
                }
            }
        }
        else if (kind == WF_AB_LOAD || kind == WF_AB_STORE || kind == WF_AB_EXCHANGE || kind == WF_AB_COMPARE_EXCHANGE)
        {
            const uint32_t nptrs = (kind == WF_AB_LOAD || kind == WF_AB_STORE) ? 2u : 3u;
            const WfExprInfo p0 = wf_infer_expr_type_cold(eng, as[0], ae[0], NULL);
            uint32_t elem_ty = 0u;
            uint32_t obj_size = 0u;
            bool ok = !eng->failed && wf_atomic_generic_check_cold(eng, wf_ty_strip_bitfield(p0.type.word), &elem_ty, &obj_size);
            if (ok)
            {
                const WfType target0 = wf_type_target(eng, p0.type);
                const WfType base_plain = wf_atomic_strip_pointee_cold(eng, target0);
                if (kind != WF_AB_LOAD && wf_atomic_reject_const_cold(eng, (wf_type_own_quals(eng, target0.code) & BUSTER_WF_TYPE_CONST) != 0u))
                {
                    ok = false;
                }
                for (uint32_t k = 1u; k < nptrs && ok && !eng->failed; k += 1u)
                {
                    ok = wf_atomic_check_aux_ptr_cold(eng, as[k], ae[k], base_plain,
                                                      "atomic builtin pointer operands have incompatible pointee types", NULL);
                }
                for (uint32_t k = nptrs; k < total && ok && !eng->failed; k += 1u)
                {
                    const WfType want = (kind == WF_AB_COMPARE_EXCHANGE && k == 3u) ? wf_type_int(WF_RANK_BOOL, false) : wf_type_int(WF_RANK_INT, false);
                    ok = wf_atomic_expr_assign_compat_cold(eng, as[k], ae[k], want, "incompatible memory order type for atomic builtin");
                }
            }
        }
    }
}

// Lowers a 16-byte __atomic_{and,or,xor,nand}_fetch or __atomic_fetch_nand via libatomic (#5565).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_atomic_bitrmw_16_cold(WfEngine* eng, WfAtomicBuiltinKind ab, int32_t pslot, uint32_t val_ty,
                                           const uint32_t* args_s, const uint32_t* args_e, uint32_t nargs, uint32_t arg_live)
{
    WfVal result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    int32_t vslot = 0;
    int32_t mslot = 0;

    wf_maybe_flush_mops(eng);
    wf_call_save_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);

    if (nargs >= 2u && !eng->failed)
    {
        const WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
        if (!eng->failed)
        {
            const WfVal cast_v = wf_emit_cast_cold(eng, vv, val_ty, WF_REG_RAX);
            if (!eng->failed)
            {
                vslot = wf_i128_alloc_temp_cold(eng);
                const uint8_t vbase = wf_val_is_stack(cast_v) ? WF_REG_RBP : wf_val_reg(cast_v);
                wf_emit_i128_copy_cold(eng, WF_REG_RBP, vslot, vbase, wf_val_disp(cast_v));
            }
        }
    }
    if (!eng->failed && nargs >= 3u)
    {
        const WfVal mv = wf_lower_expr_slice_ex(eng, args_s[2], args_e[2], WF_REG_RAX, arg_live);
        if (!eng->failed)
        {
            const WfVal cast_m = wf_emit_cast_cold(eng, mv, wf_ty_scalar(2u, false), WF_REG_RAX);
            if (!eng->failed)
            {
                wf_emit_load_lval(eng, cast_m, WF_REG_RAX);
                eng->fn_next_slot -= 8;
                mslot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, mslot));
            }
        }
    }
    if (!eng->failed)
    {
        WfAtomicFn fn = WF_ATOMIC_FN_FETCH_AND;
        switch (ab)
        {
            case WF_AB_AND_FETCH: fn = WF_ATOMIC_FN_FETCH_AND; break;
            case WF_AB_OR_FETCH: fn = WF_ATOMIC_FN_FETCH_OR; break;
            case WF_AB_XOR_FETCH: fn = WF_ATOMIC_FN_FETCH_XOR; break;
            case WF_AB_NAND_FETCH:
            case WF_AB_FETCH_NAND: fn = WF_ATOMIC_FN_FETCH_NAND; break;
            default: break;
        }
        const int32_t rslot = wf_i128_alloc_temp_cold(eng);
        wf_maybe_flush_mops(eng);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, pslot));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, vslot));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, vslot + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, mslot));
        wf_atomic_call(eng, fn);
        if (ab != WF_AB_FETCH_NAND)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, vslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R8, WF_REG_RBP, 0u, 0u, vslot + 8));
            const uint32_t op = ab == WF_AB_OR_FETCH ? WF_MOP_OR_RR : (ab == WF_AB_XOR_FETCH ? WF_MOP_XOR_RR : WF_MOP_AND_RR);
            wf_emit_mop_fast(eng, wf_mop_pack(op, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(op, 3u, WF_REG_RDX, WF_REG_R8, 0u, 0u, 0));
            if (ab == WF_AB_NAND_FETCH)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
            }
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot + 8));
        result = wf_frame_place(val_ty, rslot);
    }
    wf_call_restore_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
    return result;
}

// Emits a libatomic call for generic sized __atomic_load, __atomic_store, __atomic_exchange, or __atomic_compare_exchange (#5565).
// SLOTS holds evaluated argument values in frame slots: [ptr, arg1, (arg2), mo1, (mo2)]. Returns result in dst_reg for compare_exchange.
BUSTER_WF_PRESERVE_COLD
static void wf_atomic_call_generic_cold(WfEngine* eng, WfAtomicBuiltinKind ab, uint32_t size, const int32_t* slots, uint8_t dst_reg)
{
    const uint32_t save_mask = ab == WF_AB_COMPARE_EXCHANGE ? (BUSTER_WF_ATOMIC_CALL_REGS & ~(UINT32_C(1) << dst_reg)) : BUSTER_WF_ATOMIC_CALL_REGS;
    wf_maybe_flush_mops(eng);
    wf_call_save_regs_cold(eng, save_mask);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)size));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, slots[0]));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, slots[1]));
    if (ab == WF_AB_LOAD || ab == WF_AB_STORE)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, slots[2]));
        wf_atomic_call(eng, ab == WF_AB_LOAD ? WF_ATOMIC_FN_LOAD : WF_ATOMIC_FN_STORE);
    }
    else if (ab == WF_AB_EXCHANGE)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, slots[2]));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R8, WF_REG_RBP, 0u, 0u, slots[3]));
        wf_atomic_call(eng, WF_ATOMIC_FN_EXCHANGE);
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, slots[2]));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R8, WF_REG_RBP, 0u, 0u, slots[3]));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R9, WF_REG_RBP, 0u, 0u, slots[4]));
        wf_atomic_call(eng, WF_ATOMIC_FN_COMPARE_EXCHANGE);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
        if (dst_reg != WF_REG_RAX)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
        }
    }
    wf_call_restore_regs_cold(eng, save_mask);
}

// Calls libatomic's _Bool __atomic_is_lock_free(size_t, const volatile void *) from frame slots SZ_SLOT and P_SLOT (#5565).
BUSTER_WF_PRESERVE_COLD
static void wf_atomic_call_is_lock_free_cold(WfEngine* eng, int32_t sz_slot, int32_t p_slot, uint8_t dst_reg)
{
    const uint32_t save_mask = BUSTER_WF_ATOMIC_CALL_REGS & ~(UINT32_C(1) << dst_reg);
    wf_maybe_flush_mops(eng);
    wf_call_save_regs_cold(eng, save_mask);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, sz_slot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, p_slot));
    wf_atomic_call(eng, WF_ATOMIC_FN_IS_LOCK_FREE);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
    if (dst_reg != WF_REG_RAX)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
    }
    wf_call_restore_regs_cold(eng, save_mask);
}

// Whether [s, e) is a pure integer constant expression (no calls, volatile/atomic reads, or side effects), storing its value in *out.
BUSTER_WF_PRESERVE_COLD
static bool wf_named_atomic_const_int_cold(WfEngine* eng, uint32_t s, uint32_t e, int64_t* out)
{
    bool known = false;
    if (s + 1u == e && eng->tile->kind[s] == WF_TOK_INT)
    {
        *out = (int32_t)eng->tile->data[s];
        known = true;
    }
    else if (s < e)
    {
        const WfFailure was = wf_failure_now(eng);
        uint32_t next = s;
        const WfConst v = wf_eval_const_expr_named_cold(eng, s, e, &next);
        if (eng->failed == was.failed && next == e && wf_const_is_integer(&v) && wf_facts_accepted(v.facts) == WF_ANSWER_YES)
        {
            *out = (int64_t)v.integer;
            known = true;
        }
        wf_failure_take_back(eng, was);
    }
    return known;
}

// Zero is the type word for signed char. Keep the unconverted pointer case outside the 24-bit type words (#7184).
#define BUSTER_WF_ATOMIC_NO_CAST UINT32_MAX
_Static_assert(BUSTER_WF_ATOMIC_NO_CAST > BUSTER_WF_TY_MASK, "no cast must be distinct from every type word");

// Evaluates [s, e) into RAX, converting to DST_TY if requested and saving to an 8-byte frame slot if STORE_SLOT is true.
BUSTER_WF_PRESERVE_COLD
static int32_t wf_named_atomic_eval_slot_cold(WfEngine* eng, uint32_t s, uint32_t e, uint32_t dst_ty, uint32_t arg_live, bool store_slot)
{
    int32_t slot = 0;
    WfVal v = wf_lower_expr_slice_ex(eng, s, e, WF_REG_RAX, arg_live);
    if (!eng->failed)
    {
        if (dst_ty != BUSTER_WF_ATOMIC_NO_CAST && wf_val_type(v) != dst_ty)
        {
            v = wf_emit_cast_cold(eng, v, dst_ty, WF_REG_RAX);
        }
        if (!eng->failed)
        {
            wf_emit_load_lval(eng, v, WF_REG_RAX);
            if (store_slot)
            {
                eng->fn_next_slot -= 8;
                slot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
            }
        }
    }
    return slot;
}

// Checks whether [s, e) is a pure constant integer (no calls, side effects, volatile or atomic reads);
// if so, stores it in *out_val and returns true. Otherwise evaluates [s, e) as DST_TY (preserving side effects
// and reporting syntax or type errors) and returns false (#5565, #6675).
BUSTER_WF_PRESERVE_COLD
static bool wf_named_atomic_const_or_eval_cold(
    WfEngine* eng, uint32_t s, uint32_t e, uint32_t dst_ty, uint32_t arg_live, int64_t* out_val)
{
    int64_t tmp = 0;
    const bool known = !wf_arg_needs_eval_cold(eng, s, e) && wf_try_const_expr_cold(eng, s, e, &tmp);
    if (known)
    {
        if (out_val != NULL)
        {
            *out_val = tmp;
        }
    }
    else
    {
        wf_eval_atomic_arg_cold(eng, s, e, dst_ty, WF_REG_RAX, arg_live);
    }
    return known;
}

// Evaluates [s, e) converted to VAL_TY and copies it into a fresh stack slot (16B for __int128, 8B otherwise).
BUSTER_WF_PRESERVE_COLD
static int32_t wf_atomic_eval_val_to_slot_cold(WfEngine* eng, uint32_t s, uint32_t e, uint32_t val_ty, uint32_t arg_live)
{
    int32_t slot = 0;
    const WfVal vv = wf_lower_expr_slice_ex(eng, s, e, WF_REG_RAX, arg_live);
    if (!eng->failed)
    {
        const WfVal cv = wf_val_type(vv) != val_ty ? wf_emit_cast_cold(eng, vv, val_ty, WF_REG_RAX) : vv;
        if (!eng->failed)
        {
            if (wf_ty_is_i128(val_ty))
            {
                slot = wf_i128_alloc_temp_cold(eng);
                const uint8_t vbase = wf_val_is_stack(cv) ? WF_REG_RBP : wf_val_reg(cv);
                wf_emit_i128_copy_cold(eng, WF_REG_RBP, slot, vbase, wf_val_disp(cv));
            }
            else
            {
                wf_emit_load_lval(eng, cv, WF_REG_RAX);
                eng->fn_next_slot -= 8;
                slot = eng->fn_next_slot;
                uint32_t ssz = 2u;
                const uint32_t sop = wf_store_op_for_type(val_ty, &ssz);
                wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
            }
        }
    }
    return slot;
}

// Lowers an under-aligned (align < size) 2, 4, 8 or 16-byte __atomic_* value builtin via libatomic (#5565).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_atomic_unaligned_cold(
    WfEngine* eng, WfAtomicValOp op, int32_t pslot, uint32_t val_ty, WfType base_plain,
    const uint32_t* args_s, const uint32_t* args_e, uint32_t nargs, uint8_t dst_reg, uint32_t arg_live)
{
    const bool is_16 = wf_ty_is_i128(val_ty);
    const uint32_t obj_size = wf_type_byte_size(eng, val_ty);
    const bool has_reg_out = (op != WF_AV_STORE) && (op == WF_AV_CMPXCHG || !is_16);
    const uint32_t save_mask = has_reg_out ? (BUSTER_WF_ATOMIC_CALL_REGS & ~(UINT32_C(1) << dst_reg)) : BUSTER_WF_ATOMIC_CALL_REGS;
    WfVal result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    uint32_t lsz = 2u;
    const uint32_t lop = is_16 ? WF_MOP_LOAD_DISP : wf_load_op_for_type(val_ty, &lsz);
    uint32_t ssz = 2u;
    const uint32_t sop = is_16 ? WF_MOP_STORE_DISP : wf_store_op_for_type(val_ty, &ssz);

    wf_maybe_flush_mops(eng);
    wf_call_save_regs_cold(eng, save_mask);

    if (op == WF_AV_LOAD)
    {
        const int32_t mslot = nargs >= 2u ? wf_named_atomic_eval_slot_cold(eng, args_s[1], args_e[1], wf_ty_scalar(2u, false), arg_live, true) : 0;
        if (!eng->failed)
        {
            const int32_t rslot = is_16 ? wf_i128_alloc_temp_cold(eng) : (eng->fn_next_slot -= 8, eng->fn_next_slot);
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)obj_size));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot));
            if (mslot != 0)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, mslot));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
            }
            wf_atomic_call(eng, WF_ATOMIC_FN_LOAD);
            if (is_16)
            {
                result = wf_frame_place(val_ty, rslot);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, dst_reg, WF_REG_RBP, 0u, 0u, rslot));
                result = wf_val_pack(dst_reg, 0u, val_ty, 0);
            }
        }
    }
    else if (op == WF_AV_STORE || op == WF_AV_XCHG)
    {
        const int32_t vslot = nargs >= 2u ? wf_atomic_eval_val_to_slot_cold(eng, args_s[1], args_e[1], val_ty, arg_live) : 0;
        const int32_t mslot = !eng->failed && nargs >= 3u ? wf_named_atomic_eval_slot_cold(eng, args_s[2], args_e[2], wf_ty_scalar(2u, false), arg_live, true) : 0;
        if (!eng->failed)
        {
            const int32_t rslot = op == WF_AV_XCHG ? (is_16 ? wf_i128_alloc_temp_cold(eng) : (eng->fn_next_slot -= 8, eng->fn_next_slot)) : 0;
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)obj_size));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, vslot));
            if (op == WF_AV_STORE)
            {
                if (mslot != 0)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, mslot));
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
                }
                wf_atomic_call(eng, WF_ATOMIC_FN_STORE);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, rslot));
                if (mslot != 0)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R8, WF_REG_RBP, 0u, 0u, mslot));
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R8, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
                }
                wf_atomic_call(eng, WF_ATOMIC_FN_EXCHANGE);
                if (is_16)
                {
                    result = wf_frame_place(val_ty, rslot);
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, dst_reg, WF_REG_RBP, 0u, 0u, rslot));
                    result = wf_val_pack(dst_reg, 0u, val_ty, 0);
                }
            }
        }
    }
    else if (op == WF_AV_CMPXCHG)
    {
        const int32_t eslot = nargs >= 2u ? wf_named_atomic_eval_slot_cold(eng, args_s[1], args_e[1], BUSTER_WF_ATOMIC_NO_CAST, arg_live, true) : 0;
        const int32_t dslot = !eng->failed && nargs >= 3u ? wf_atomic_eval_val_to_slot_cold(eng, args_s[2], args_e[2], val_ty, arg_live) : 0;
        if (!eng->failed && nargs >= 4u)
        {
            (void)wf_named_atomic_const_or_eval_cold(eng, args_s[3], args_e[3], wf_ty_bool(), arg_live, NULL);
        }
        const int32_t sslot = !eng->failed && nargs >= 5u ? wf_named_atomic_eval_slot_cold(eng, args_s[4], args_e[4], wf_ty_scalar(2u, false), arg_live, true) : 0;
        const int32_t fslot = !eng->failed && nargs >= 6u ? wf_named_atomic_eval_slot_cold(eng, args_s[5], args_e[5], wf_ty_scalar(2u, false), arg_live, true) : 0;
        if (!eng->failed)
        {
            const int32_t etmp = is_16 ? wf_i128_alloc_temp_cold(eng) : (eng->fn_next_slot -= 8, eng->fn_next_slot);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, eslot));
            if (is_16)
            {
                wf_emit_i128_copy_cold(eng, WF_REG_RBP, etmp, WF_REG_R10, 0);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, etmp));
            }
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)obj_size));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, etmp));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, dslot));
            if (sslot != 0)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R8, WF_REG_RBP, 0u, 0u, sslot));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R8, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
            }
            if (fslot != 0)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R9, WF_REG_RBP, 0u, 0u, fslot));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R9, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
            }
            wf_atomic_call(eng, WF_ATOMIC_FN_COMPARE_EXCHANGE);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            const uint32_t lbl_ok = eng->label_count++;
            const uint32_t lbl_done = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ok));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, eslot));
            if (is_16)
            {
                wf_emit_i128_copy_cold(eng, WF_REG_R10, 0, WF_REG_RBP, etmp);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, etmp));
                wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_ok));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
            if (dst_reg != WF_REG_RAX)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
            }
            result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
        }
    }
    else
    {
        const bool is_ptr_arith = (wf_type_is_pointer(base_plain) || wf_atomic_is_deep_ptr(eng, base_plain.word)) &&
                                  (op == WF_AV_ADD_FETCH || op == WF_AV_SUB_FETCH || op == WF_AV_FETCH_ADD || op == WF_AV_FETCH_SUB);
        const uint32_t op_ty = is_ptr_arith ? wf_ty_scalar(3u, false) : val_ty;
        const int32_t vslot = nargs >= 2u ? wf_atomic_eval_val_to_slot_cold(eng, args_s[1], args_e[1], op_ty, arg_live) : 0;
        const int32_t mslot = !eng->failed && nargs >= 3u ? wf_named_atomic_eval_slot_cold(eng, args_s[2], args_e[2], wf_ty_scalar(2u, false), arg_live, true) : 0;
        if (!eng->failed)
        {
            const int32_t old_slot = is_16 ? wf_i128_alloc_temp_cold(eng) : (eng->fn_next_slot -= 8, eng->fn_next_slot);
            const int32_t new_slot = is_16 ? wf_i128_alloc_temp_cold(eng) : (eng->fn_next_slot -= 8, eng->fn_next_slot);
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)obj_size));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, old_slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, __ATOMIC_RELAXED));
            wf_atomic_call(eng, WF_ATOMIC_FN_LOAD);

            const bool is_add = op == WF_AV_ADD_FETCH || op == WF_AV_FETCH_ADD;
            const bool is_sub = op == WF_AV_SUB_FETCH || op == WF_AV_FETCH_SUB;
            const bool is_or = op == WF_AV_OR_FETCH || op == WF_AV_FETCH_OR;
            const bool is_xor = op == WF_AV_XOR_FETCH || op == WF_AV_FETCH_XOR;
            const bool is_nand = op == WF_AV_NAND_FETCH || op == WF_AV_FETCH_NAND;
            const bool ret_new = op >= WF_AV_ADD_FETCH && op <= WF_AV_NAND_FETCH;
            const uint32_t lbl_retry = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_retry));
            if (is_16)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, old_slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, old_slot + 8));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, vslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R8, WF_REG_RBP, 0u, 0u, vslot + 8));
                if (is_add)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                    static const uint8_t adc_rdx_r8[3] = { 0x4Cu, 0x11u, 0xC2u };
                    wf_emit_raw_cold(eng, adc_rdx_r8, 3u);
                }
                else if (is_sub)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                    static const uint8_t sbb_rdx_r8[3] = { 0x4Cu, 0x19u, 0xC2u };
                    wf_emit_raw_cold(eng, sbb_rdx_r8, 3u);
                }
                else
                {
                    const uint32_t alu = is_or ? WF_MOP_OR_RR : (is_xor ? WF_MOP_XOR_RR : WF_MOP_AND_RR);
                    wf_emit_mop_fast(eng, wf_mop_pack(alu, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(alu, 3u, WF_REG_RDX, WF_REG_R8, 0u, 0u, 0));
                    if (is_nand)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
                    }
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, new_slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, new_slot + 8));
            }
            else
            {
                const uint32_t sz = wf_ty_size_log2(val_ty);
                const uint32_t rsz = sz < 2u ? 2u : sz;
                const uint32_t alu = is_add ? WF_MOP_ADD_RR : (is_sub ? WF_MOP_SUB_RR : (is_or ? WF_MOP_OR_RR : (is_xor ? WF_MOP_XOR_RR : WF_MOP_AND_RR)));
                wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, old_slot));
                wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_R10, WF_REG_RBP, 0u, 0u, vslot));
                wf_emit_mop_fast(eng, wf_mop_pack(alu, rsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                if (is_nand)
                {
                    if (wf_ty_is_bool(val_ty))
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
                    }
                    else
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, rsz, WF_REG_RAX, 0u, 0u, 0u, 0));
                    }
                }
                wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, new_slot));
            }
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)obj_size));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, old_slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, new_slot));
            if (mslot != 0)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R8, WF_REG_RBP, 0u, 0u, mslot));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R8, 0u, 0u, 0u, __ATOMIC_SEQ_CST));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R9, 0u, 0u, 0u, __ATOMIC_RELAXED));
            wf_atomic_call(eng, WF_ATOMIC_FN_COMPARE_EXCHANGE);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_retry));
            const int32_t res_slot = ret_new ? new_slot : old_slot;
            if (is_16)
            {
                result = wf_frame_place(val_ty, res_slot);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, dst_reg, WF_REG_RBP, 0u, 0u, res_slot));
                result = wf_val_pack(dst_reg, 0u, val_ty, 0);
            }
        }
    }

    wf_call_restore_regs_cold(eng, save_mask);
    return result;
}

// Lowers inline 1, 2, 4 or 8-byte generic __atomic_load, __atomic_store, __atomic_exchange, or __atomic_compare_exchange (#5565).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_named_atomic_generic_inline_cold(
    WfEngine* eng, WfAtomicBuiltinKind kind, uint32_t obj_size, const int32_t* slots, bool mo_known, int64_t mo_val, uint8_t dst_reg)
{
    WfVal result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_void(), 0);
    const uint32_t sz = (uint32_t)__builtin_ctz(obj_size);
    const uint32_t raw_ty = wf_ty_scalar(sz, true);
    uint32_t lsz = 2u;
    const uint32_t lop = wf_load_op_for_type(raw_ty, &lsz);
    uint32_t ssz = 2u;
    const uint32_t sop = wf_store_op_for_type(raw_ty, &ssz);

    if (kind == WF_AB_LOAD)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slots[0]));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, slots[1]));
        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
    }
    else if (kind == WF_AB_STORE)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, slots[1]));
        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slots[0]));
        if (mo_known && (mo_val == __ATOMIC_RELAXED || mo_val == __ATOMIC_RELEASE))
        {
            wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
        }
        else
        {
            wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, sz, WF_ATOMIC_XCHG);
        }
    }
    else if (kind == WF_AB_EXCHANGE)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, slots[1]));
        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slots[0]));
        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, sz, WF_ATOMIC_XCHG);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, slots[2]));
        wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
    }
    else
    {
        // WF_AB_COMPARE_EXCHANGE: load *des before *exp so aliasing des==exp or des==ptr is safe; store *exp only on failure.
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, slots[2]));
        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RCX, WF_REG_R10, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, slots[1]));
        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slots[0]));
        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RCX, sz, WF_ATOMIC_LOCK_CMPXCHG);
        const uint32_t lbl_ok = eng->label_count++;
        const uint32_t lbl_done = eng->label_count++;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ok));
        wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_ok));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
        if (dst_reg != WF_REG_RAX)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
        }
        result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
    }
    return result;
}

// Lowers a named GNU __atomic_* builtin call [lparen + 1, rparen) at -O0 (#5565).
BUSTER_WF_PRESERVE_COLD
static bool wf_eval_named_atomic_cold(
    WfEngine* eng, const WfAtomicBuiltin* ab, uint32_t lparen, uint32_t rparen, uint8_t dst_reg, uint32_t outer_live, WfVal* out_val)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t arg_live = outer_live & ~BUSTER_WF_LIVE_PLACE;
    const uint32_t clob = (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) | (UINT32_C(1) << WF_REG_RDX) |
                          (UINT32_C(1) << WF_REG_R10) | (UINT32_C(1) << WF_REG_R11);
    const WfAtomicBuiltinKind kind = (WfAtomicBuiltinKind)ab->kind;
    uint32_t as[8] = { 0u };
    uint32_t ae[8] = { 0u };
    uint32_t total = 0u;
    bool empty_arg = false;
    wf_atomic_scan_args_cold(kinds, lparen + 1u, rparen, as, ae, 8u, &total, &empty_arg);
    const uint32_t nargs = total < 8u ? total : 8u;

    WfVal result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, ab->ret == WF_AB_RET_VOID ? wf_ty_void() : wf_ty_bool(), 0);
    if (kind == WF_AB_ALWAYS_LOCK_FREE)
    {
        const WfConst c = wf_eval_always_lock_free_const_cold(eng, lparen + 1u, rparen);
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_bool(), wf_const_is_integer(&c) && c.integer != 0 ? 1 : 0);
    }
    else if (empty_arg)
    {
        wf_fail_cold(eng, "expected an expression in atomic builtin argument list");
    }
    else if (total < ab->least || total > ab->most)
    {
        for (uint32_t k = 0u; k < nargs && !eng->failed; k += 1u)
        {
            (void)wf_lower_expr_slice_ex(eng, as[k], ae[k], WF_REG_RAX, arg_live);
        }
        if (!eng->failed)
        {
            wf_fail_cold(eng, total < ab->least ? "too few arguments to function call" : "too many arguments to function call");
        }
    }
    else if (kind == WF_AB_THREAD_FENCE || kind == WF_AB_SIGNAL_FENCE)
    {
        int64_t mo = __ATOMIC_SEQ_CST;
        const bool known = !wf_arg_needs_eval_cold(eng, as[0], ae[0]) && wf_try_const_expr_cold(eng, as[0], ae[0], &mo);
        if (!known)
        {
            const uint32_t save_mask = outer_live & clob;
            if (save_mask != 0u)
            {
                wf_call_save_regs_cold(eng, save_mask);
            }
            wf_eval_atomic_arg_cold(eng, as[0], ae[0], wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                (void)wf_atomic_expr_assign_compat_cold(eng, as[0], ae[0], wf_type_int(WF_RANK_INT, false),
                                                        "incompatible memory order type for atomic builtin");
            }
            if (save_mask != 0u)
            {
                wf_call_restore_regs_cold(eng, save_mask);
            }
        }
        if (!eng->failed && kind == WF_AB_THREAD_FENCE && (!known || mo == __ATOMIC_SEQ_CST))
        {
            static const uint8_t mfence[3] = { 0x0Fu, 0xAEu, 0xF0u };
            wf_emit_raw_cold(eng, mfence, 3u);
        }
    }
    else if (kind == WF_AB_IS_LOCK_FREE)
    {
        int64_t sz_val = 0;
        const bool sz_ok = wf_atomic_expr_assign_compat_cold(eng, as[0], ae[0], wf_type_of_word(wf_ty_scalar(3u, true)),
                                                             "incompatible argument type for atomic builtin");
        const bool sz_known = sz_ok && wf_named_atomic_const_int_cold(eng, as[0], ae[0], &sz_val);
        bool always_lf = false;
        if (sz_known)
        {
            const uint32_t binds = eng->undo_count;
            const uint32_t tags = eng->tag_undo_count;
            always_lf = wf_atomic_always_lock_free_ptr_cold(eng, sz_val, as[1], ae[1], true);
            wf_bind_pop_to(eng, binds);
            if (tags < eng->tag_undo_count)
            {
                wf_tag_pop_to(eng, tags);
            }
        }
        else if (sz_ok)
        {
            (void)wf_atomic_is_lock_free_ptr_valid_cold(eng, as[1], ae[1]);
        }
        if (eng->failed)
        {
            // Diagnostic already recorded.
        }
        else if (always_lf)
        {
            result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_bool(), 1);
        }
        else
        {
            const uint32_t save_mask = outer_live & clob & ~(UINT32_C(1) << dst_reg);
            if (save_mask != 0u)
            {
                wf_call_save_regs_cold(eng, save_mask);
            }
            int32_t sz_slot = 0;
            if (!sz_known)
            {
                sz_slot = wf_named_atomic_eval_slot_cold(eng, as[0], ae[0], wf_ty_scalar(3u, true), arg_live, true);
            }
            else
            {
                eng->fn_next_slot -= 8;
                sz_slot = eng->fn_next_slot;
                wf_emit_movabs_i64_cold(eng, WF_REG_RAX, (uint64_t)sz_val);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sz_slot));
            }
            int32_t p_slot = 0;
            if (!eng->failed)
            {
                p_slot = wf_named_atomic_eval_slot_cold(eng, as[1], ae[1], wf_ty_ptr(wf_ty_void(), 0u), arg_live, true);
            }
            if (!eng->failed)
            {
                wf_atomic_call_is_lock_free_cold(eng, sz_slot, p_slot, dst_reg);
                result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
            }
            if (save_mask != 0u)
            {
                wf_call_restore_regs_cold(eng, save_mask);
            }
        }
    }
    else if (kind == WF_AB_TEST_AND_SET || kind == WF_AB_CLEAR)
    {
        const uint32_t keep = kind == WF_AB_TEST_AND_SET ? (UINT32_C(1) << dst_reg) : 0u;
        const uint32_t save_mask = outer_live & clob & ~keep;
        if (save_mask != 0u)
        {
            wf_call_save_regs_cold(eng, save_mask);
        }
        const WfVal pv = wf_lower_expr_slice_ex(eng, as[0], ae[0], WF_REG_RAX, arg_live);
        bool ok_ptr = !eng->failed && wf_atomic_any_ptr_check_cold(eng, wf_ty_strip_bitfield(wf_val_type(pv)), true);
        if (ok_ptr)
        {
            const WfAtomicPtrInfo pinfo = wf_atomic_expr_pointee_info_cold(eng, as[0], ae[0], 0u);
            ok_ptr = wf_atomic_require_ptr_info_cold(eng, pinfo) && !wf_atomic_reject_const_cold(eng, pinfo.is_const) &&
                     wf_atomic_expr_assign_compat_cold(eng, as[1], ae[1], wf_type_int(WF_RANK_INT, false),
                                                       "incompatible memory order type for atomic builtin");
        }
        if (ok_ptr && !eng->failed)
        {
            wf_emit_load_lval(eng, pv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t pslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, pslot));
            int64_t mo = __ATOMIC_SEQ_CST;
            const bool known = wf_named_atomic_const_or_eval_cold(eng, as[1], ae[1], wf_ty_scalar(2u, false), arg_live, &mo);
            if (!eng->failed)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                if (kind == WF_AB_TEST_AND_SET)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
                    wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, 0u, WF_ATOMIC_XCHG);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, WF_REG_RAX, 0u, WF_CC_NE, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    if (dst_reg != WF_REG_RAX)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                    }
                    result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    if (known && (mo == __ATOMIC_RELAXED || mo == __ATOMIC_RELEASE))
                    {
                        uint32_t ssz = 0u;
                        const uint32_t sop = wf_store_op_for_type(wf_ty_scalar(0u, true), &ssz);
                        wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
                    }
                    else
                    {
                        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, 0u, WF_ATOMIC_XCHG);
                    }
                }
            }
        }
        if (save_mask != 0u)
        {
            wf_call_restore_regs_cold(eng, save_mask);
        }
    }
    else if (kind <= WF_AB_FETCH_NAND)
    {
        const uint32_t save_mask = outer_live & clob & ~(UINT32_C(1) << dst_reg);
        if (save_mask != 0u)
        {
            wf_call_save_regs_cold(eng, save_mask);
        }
        const WfVal pv = wf_lower_expr_slice_ex(eng, as[0], ae[0], WF_REG_RAX, arg_live);
        uint32_t val_ty = 0u;
        uint32_t obj_align = 1u;
        WfType base_plain = wf_type_of_word(0u);
        bool ok_ty = !eng->failed && wf_atomic_bitrmw_check_cold(eng, wf_ty_strip_bitfield(wf_val_type(pv)), &val_ty);
        if (ok_ty)
        {
            const WfAtomicPtrInfo pinfo = wf_atomic_expr_pointee_info_cold(eng, as[0], ae[0], val_ty);
            obj_align = pinfo.align;
            base_plain = wf_atomic_strip_pointee_cold(eng, pinfo.target);
            ok_ty = wf_atomic_require_ptr_info_cold(eng, pinfo) && !wf_atomic_reject_const_cold(eng, pinfo.is_const) &&
                    wf_atomic_expr_assign_compat_cold(eng, as[1], ae[1], base_plain, "incompatible value type for atomic builtin") &&
                    wf_atomic_expr_assign_compat_cold(eng, as[2], ae[2], wf_type_int(WF_RANK_INT, false),
                                                      "incompatible memory order type for atomic builtin");
        }
        if (ok_ty && !eng->failed)
        {
            const uint32_t obj_size = wf_type_byte_size(eng, val_ty);
            wf_emit_load_lval(eng, pv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t pslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, pslot));
            if (obj_align < obj_size)
            {
                static const WfAtomicValOp map_op[5] = {
                    WF_AV_AND_FETCH, WF_AV_OR_FETCH, WF_AV_XOR_FETCH, WF_AV_NAND_FETCH, WF_AV_FETCH_NAND,
                };
                result = wf_eval_atomic_unaligned_cold(eng, map_op[kind], pslot, val_ty, base_plain, as, ae, nargs, dst_reg, arg_live);
            }
            else if (wf_ty_is_i128(val_ty))
            {
                result = wf_eval_atomic_bitrmw_16_cold(eng, kind, pslot, val_ty, as, ae, nargs, arg_live);
            }
            else if (wf_ty_is_bool(val_ty) && (kind == WF_AB_NAND_FETCH || kind == WF_AB_FETCH_NAND))
            {
                // For _Bool, ~((uint8_t)(old & (_Bool)val)) is 0xfe or 0xff, which as _Bool is always canonical 1.
                (void)wf_named_atomic_eval_slot_cold(eng, as[1], ae[1], val_ty, arg_live, false);
                if (!eng->failed)
                {
                    (void)wf_named_atomic_const_or_eval_cold(eng, as[2], ae[2], wf_ty_scalar(2u, false), arg_live, NULL);
                }
                if (!eng->failed)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
                    wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, 0u, WF_ATOMIC_XCHG);
                    if (kind == WF_AB_FETCH_NAND)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, WF_REG_RAX, 0u, WF_CC_NE, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    }
                    else
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
                    }
                    if (dst_reg != WF_REG_RAX)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                    }
                    result = wf_val_pack(dst_reg, 0u, val_ty, 0);
                }
            }
            else
            {
                const int32_t vslot = wf_named_atomic_eval_slot_cold(eng, as[1], ae[1], val_ty, arg_live, true);
                if (!eng->failed)
                {
                    (void)wf_named_atomic_const_or_eval_cold(eng, as[2], ae[2], wf_ty_scalar(2u, false), arg_live, NULL);
                }
                if (!eng->failed)
                {
                    const uint32_t sz = wf_ty_size_log2(val_ty);
                    const uint32_t rsz = sz < 2u ? 2u : sz;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, vslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                    uint32_t lsz = 2u;
                    const uint32_t lop = wf_load_op_for_type(val_ty, &lsz);
                    wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
                    const uint32_t lbl_retry = eng->label_count++;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_retry));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RCX, WF_REG_RAX, 0u, 0u, 0));
                    const uint32_t alu = kind == WF_AB_OR_FETCH ? WF_MOP_OR_RR : (kind == WF_AB_XOR_FETCH ? WF_MOP_XOR_RR : WF_MOP_AND_RR);
                    wf_emit_mop_fast(eng, wf_mop_pack(alu, rsz, WF_REG_RCX, WF_REG_R10, 0u, 0u, 0));
                    if (kind == WF_AB_NAND_FETCH || kind == WF_AB_FETCH_NAND)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, rsz, WF_REG_RCX, 0u, 0u, 0u, 0));
                    }
                    wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RCX, sz, WF_ATOMIC_LOCK_CMPXCHG);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_retry));
                    const uint8_t out_r = kind == WF_AB_FETCH_NAND ? WF_REG_RAX : WF_REG_RCX;
                    if (sz == 0u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack((val_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, WF_REG_RAX, out_r, 0u, 0u, 0));
                    }
                    else if (sz == 1u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack((val_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, WF_REG_RAX, out_r, 0u, 0u, 0));
                    }
                    else if (out_r != WF_REG_RAX)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, out_r, 0u, 0u, 0));
                    }
                    if (dst_reg != WF_REG_RAX)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                    }
                    result = wf_val_pack(dst_reg, 0u, val_ty, 0);
                }
            }
        }
        if (save_mask != 0u)
        {
            wf_call_restore_regs_cold(eng, save_mask);
        }
    }
    else
    {
        // Generic pointer forms: load(p, r, mo), store(p, v, mo), exchange(p, v, r, mo), compare_exchange(p, e, d, w, s, f).
        const uint32_t nptrs = (kind == WF_AB_LOAD || kind == WF_AB_STORE) ? 2u : 3u;
        const uint32_t keep = kind == WF_AB_COMPARE_EXCHANGE ? (UINT32_C(1) << dst_reg) : 0u;
        const uint32_t save_mask = outer_live & clob & ~keep;
        if (save_mask != 0u)
        {
            wf_call_save_regs_cold(eng, save_mask);
        }
        int32_t slots[6] = { 0, 0, 0, 0, 0, 0 };
        uint32_t obj_size = 0u;
        uint32_t obj_align = 1u;
        WfType base_plain = wf_type_of_word(0u);
        bool ok = true;
        for (uint32_t k = 0u; k < nptrs && ok && !eng->failed; k += 1u)
        {
            const WfVal pv = wf_lower_expr_slice_ex(eng, as[k], ae[k], WF_REG_RAX, arg_live);
            if (k == 0u)
            {
                uint32_t elem_ty = 0u;
                ok = !eng->failed && wf_atomic_generic_check_cold(eng, wf_ty_strip_bitfield(wf_val_type(pv)), &elem_ty, &obj_size);
                if (ok)
                {
                    const WfAtomicPtrInfo p0 = wf_atomic_expr_pointee_info_cold(eng, as[0], ae[0], elem_ty);
                    obj_align = p0.align;
                    base_plain = wf_atomic_strip_pointee_cold(eng, p0.target);
                    ok = wf_atomic_require_ptr_info_cold(eng, p0) &&
                         !(kind != WF_AB_LOAD && wf_atomic_reject_const_cold(eng, p0.is_const));
                }
            }
            else
            {
                ok = !eng->failed &&
                     wf_atomic_check_aux_ptr_cold(eng, as[k], ae[k], base_plain,
                                                  "atomic builtin pointer operands have incompatible pointee types", NULL);
            }
            if (ok)
            {
                wf_emit_load_lval(eng, pv, WF_REG_RAX);
                eng->fn_next_slot -= 8;
                slots[k] = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slots[k]));
            }
        }
        for (uint32_t k = nptrs; k < nargs && ok && !eng->failed; k += 1u)
        {
            const WfType want = (kind == WF_AB_COMPARE_EXCHANGE && k == 3u) ? wf_type_int(WF_RANK_BOOL, false) : wf_type_int(WF_RANK_INT, false);
            ok = wf_atomic_expr_assign_compat_cold(eng, as[k], ae[k], want, "incompatible memory order type for atomic builtin");
        }
        const bool is_inline = ok && (obj_size == 1u || obj_size == 2u || obj_size == 4u || obj_size == 8u) && obj_align >= obj_size;
        int64_t mo_val = __ATOMIC_SEQ_CST;
        bool mo_known = false;
        if (ok && !eng->failed)
        {
            if (kind == WF_AB_COMPARE_EXCHANGE)
            {
                (void)wf_named_atomic_const_or_eval_cold(eng, as[3], ae[3], wf_ty_bool(), arg_live, NULL);
                for (uint32_t mi = 0u; mi < 2u && !eng->failed; mi += 1u)
                {
                    const uint32_t ai = 4u + mi;
                    if (!is_inline)
                    {
                        slots[3u + mi] = wf_named_atomic_eval_slot_cold(eng, as[ai], ae[ai], wf_ty_scalar(2u, false), arg_live, true);
                    }
                    else
                    {
                        (void)wf_named_atomic_const_or_eval_cold(eng, as[ai], ae[ai], wf_ty_scalar(2u, false), arg_live, NULL);
                    }
                }
            }
            else
            {
                const uint32_t ai = nptrs;
                if (!is_inline)
                {
                    slots[nptrs] = wf_named_atomic_eval_slot_cold(eng, as[ai], ae[ai], wf_ty_scalar(2u, false), arg_live, true);
                }
                else
                {
                    mo_known = wf_named_atomic_const_or_eval_cold(eng, as[ai], ae[ai], wf_ty_scalar(2u, false), arg_live, &mo_val);
                }
            }
        }
        if (ok && !eng->failed)
        {
            if (is_inline)
            {
                result = wf_eval_named_atomic_generic_inline_cold(eng, kind, obj_size, slots, mo_known, mo_val, dst_reg);
            }
            else
            {
                wf_atomic_call_generic_cold(eng, kind, obj_size, slots, dst_reg);
                if (kind == WF_AB_COMPARE_EXCHANGE)
                {
                    result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
                }
            }
        }
        if (save_mask != 0u)
        {
            wf_call_restore_regs_cold(eng, save_mask);
        }
    }

    *out_val = result;
    return true;
}

static inline bool wf_has_cx16(const WfEngine* eng)
{
    return eng->target_cx16;
}

// Validates the first argument's type RAW_PTY for a __sync_* builtin KIND and writes its unatomic pointee type to *out_val_ty (#5565).
// Accepts pointers/arrays to non-_Atomic 1/2/4/8/16-byte integer scalars and pointers across all 16 ops (matching Clang and GCC).
BUSTER_WF_PRESERVE_COLD
static bool wf_sync_builtin_check_cold(WfEngine* eng, WfSyncBuiltinKind kind, uint32_t raw_pty, uint32_t* out_val_ty)
{
    (void)kind;
    bool ok = false;
    const uint32_t plain_p = wf_ty_unatomic(eng, raw_pty);
    const bool is_ptr = (((plain_p & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u && !wf_ty_is_fn_type(plain_p)) ||
                         wf_atomic_is_deep_ptr(eng, plain_p)) &&
                        !(wf_ty_is_fnptr(plain_p) && (plain_p & 3u) == 3u);
    if (!is_ptr)
    {
        wf_fail_cold(eng, "atomic builtin requires a pointer to an object");
    }
    else
    {
        const bool is_void_ptr = (plain_p & ~BUSTER_WF_TY_ATOMIC) == (3u | (1u << BUSTER_WF_TY_PTR_SHIFT));
        const uint32_t deref = wf_ty_deref_ext(eng, plain_p);
        const bool is_atomic_obj = wf_atomic_pointee_is_atomic(eng, deref);
        const uint32_t val_ty = wf_ty_unatomic(eng, deref);
        const bool is_ptr_val = ((val_ty & BUSTER_WF_TY_PTR_MASK) != 0u && (val_ty & BUSTER_WF_TY_ARRAY) == 0u) ||
                                wf_atomic_is_deep_ptr(eng, val_ty);
        const bool is_int_scalar = (val_ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY |
                                              BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128)) == 0u;
        const bool is_i128 = wf_ty_is_i128(val_ty);
        if (!is_void_ptr && !is_atomic_obj && (is_int_scalar || is_i128 || is_ptr_val))
        {
            *out_val_ty = val_ty;
            ok = true;
        }
        else
        {
            wf_fail_cold(eng, "atomic builtin operand type is not supported");
        }
    }
    return ok;
}

// Checks that the values which SB takes behind the pointer, [as[k], ae[k]), convert to BASE. They are read afterwards, so what one declares is in
// scope in the next one, but not kept.
BUSTER_WF_PRESERVE_COLD
static bool wf_sync_check_values_cold(WfEngine* eng, const WfSyncBuiltin* sb, const uint32_t* as, const uint32_t* ae, WfType base)
{
    const WfNames names = wf_names_now(eng);
    bool ok = !eng->failed;
    for (uint32_t k = 1u; k < (uint32_t)sb->least && ok; k += 1u)
    {
        ok = wf_atomic_expr_assign_compat_cold(eng, as[k], ae[k], base, "incompatible value type for atomic builtin");
        wf_declare_operand(eng, as[k], ae[k]);
    }
    wf_names_take_back(eng, names);
    return ok;
}

// Validates argument count, empty boundaries, const/_Atomic target rules, required assignment-compatible operands,
// and EVERY optional trailing fence-list argument (with no 8-argument cap) of a __sync_* builtin in an unevaluated
// context (sizeof/typeof/_Generic) (#5565).
BUSTER_WF_PRESERVE_COLD
static void wf_sync_check_uneval_cold(WfEngine* eng, const WfSyncBuiltin* sb, uint32_t args_s, uint32_t args_e)
{
    const uint8_t* const kinds = eng->tile->kind;
    const WfSyncBuiltinKind kind = (WfSyncBuiltinKind)sb->kind;
    uint32_t as[3] = { 0u, 0u, 0u };
    uint32_t ae[3] = { 0u, 0u, 0u };
    uint32_t total = 0u;
    bool empty_arg = false;
    wf_atomic_scan_args_cold(kinds, args_s, args_e, as, ae, 3u, &total, &empty_arg);
    if (empty_arg)
    {
        wf_fail_cold(eng, "expected an expression in atomic builtin argument list");
    }
    else if (total < (uint32_t)sb->least)
    {
        wf_fail_cold(eng, "too few arguments to function call");
    }
    else
    {
        const WfExprInfo pi = wf_infer_expr_type_cold(eng, as[0], ae[0], NULL);
        uint32_t val_ty = 0u;
        if (!eng->failed && wf_sync_builtin_check_cold(eng, kind, wf_ty_strip_bitfield(pi.type.word), &val_ty))
        {
            const WfType target = wf_type_target(eng, pi.type);
            const WfType base_plain = wf_atomic_strip_pointee_cold(eng, target);
            const bool is_const = (wf_type_own_quals(eng, target.code) & BUSTER_WF_TYPE_CONST) != 0u;
            const bool is_atomic = wf_type_kind(eng, wf_type_canonical(eng, target)) == WF_ROW_ATOMIC ||
                                   wf_atomic_pointee_is_atomic(eng, target.word);
            if (is_atomic)
            {
                wf_fail_cold(eng, "atomic builtin operand type is not supported");
            }
            else if (!wf_atomic_reject_const_cold(eng, is_const))
            {
                (void)wf_sync_check_values_cold(eng, sb, as, ae, base_plain);
                if (!eng->failed && total > (uint32_t)sb->least)
                {
                    uint32_t idx = 0u;
                    uint32_t q = args_s;
                    bool more = args_s < args_e;
                    while (more && !eng->failed)
                    {
                        const uint32_t a_s = q;
                        const uint32_t a_e = wf_find_comma(kinds, q, args_e);
                        if (idx >= (uint32_t)sb->least)
                        {
                            (void)wf_infer_expr_type_cold(eng, a_s, a_e, NULL);
                        }
                        idx += 1u;
                        more = a_e < args_e && kinds[a_e] == WF_TOK_COMMA;
                        q = a_e + 1u;
                    }
                }
            }
        }
    }
}

// Lowers a 16-byte __int128 / unsigned __int128 __sync_* builtin via lock cmpxchg16b when cx16 is enabled (#5565).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_sync_builtin_16_cold(WfEngine* eng, const WfSyncBuiltin* sb, int32_t pslot, uint32_t val_ty,
                                          const uint32_t* args_s, const uint32_t* args_e, uint8_t dst_reg, uint32_t arg_live)
{
    WfVal result = wf_val_pack(dst_reg, 0u, sb->ret == WF_AB_RET_BOOL ? wf_ty_bool() : (sb->ret == WF_AB_RET_VOID ? wf_ty_void() : val_ty), 0);
    const WfSyncBuiltinKind kind = (WfSyncBuiltinKind)sb->kind;
    if (!wf_has_cx16(eng))
    {
        wf_fail_cold(eng, "__sync builtin on 16-byte operand requires cmpxchg16b");
    }
    else if (kind == WF_SYNC_BOOL_CAS || kind == WF_SYNC_VAL_CAS)
    {
        int32_t eslot = 0;
        int32_t dslot = 0;
        WfVal ev = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
        if (!eng->failed)
        {
            ev = wf_emit_cast_cold(eng, ev, val_ty, WF_REG_RAX);
        }
        if (!eng->failed)
        {
            eslot = wf_i128_alloc_temp_cold(eng);
            const uint8_t ebase = wf_val_is_stack(ev) ? WF_REG_RBP : wf_val_reg(ev);
            wf_emit_i128_copy_cold(eng, WF_REG_RBP, eslot, ebase, wf_val_disp(ev));
        }
        if (!eng->failed)
        {
            WfVal dv = wf_lower_expr_slice_ex(eng, args_s[2], args_e[2], WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                dv = wf_emit_cast_cold(eng, dv, val_ty, WF_REG_RAX);
            }
            if (!eng->failed)
            {
                dslot = wf_i128_alloc_temp_cold(eng);
                const uint8_t dbase = wf_val_is_stack(dv) ? WF_REG_RBP : wf_val_reg(dv);
                wf_emit_i128_copy_cold(eng, WF_REG_RBP, dslot, dbase, wf_val_disp(dv));
            }
        }
        if (!eng->failed)
        {
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RBX, 0u, 0u, 0u, 0));
            const uint32_t eh_s = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eh_s));
            wf_eh_note_pending_cold(eng, eh_s, WF_EH_EV_REG_AT_RSP, BUSTER_WF_TARGET_DWARF_RBX, 0u);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, eslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, eslot + 8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RBX, WF_REG_RBP, 0u, 0u, dslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, dslot + 8));
            static const uint8_t cx16b[5] = { 0xF0u, 0x49u, 0x0Fu, 0xC7u, 0x0Bu };
            wf_emit_raw_cold(eng, cx16b, 5u);
            if (kind == WF_SYNC_BOOL_CAS)
            {
                static const uint8_t sete_al[3] = { 0x0Fu, 0x94u, 0xC0u };
                wf_emit_raw_cold(eng, sete_al, 3u);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                if (dst_reg != WF_REG_RAX)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                }
                result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
            }
            else
            {
                const int32_t rslot = wf_i128_alloc_temp_cold(eng);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot + 8));
                result = wf_frame_place(val_ty, rslot);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RBX, 0u, 0u, 0u, 0));
            const uint32_t eh_e = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eh_e));
            wf_eh_note_pending_cold(eng, eh_e, WF_EH_EV_REG_RESTORE, BUSTER_WF_TARGET_DWARF_RBX, 0u);
        }
    }
    else
    {
        int32_t vslot = 0;
        if (kind != WF_SYNC_LOCK_RELEASE)
        {
            WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                vv = wf_emit_cast_cold(eng, vv, val_ty, WF_REG_RAX);
            }
            if (!eng->failed)
            {
                vslot = wf_i128_alloc_temp_cold(eng);
                const uint8_t vbase = wf_val_is_stack(vv) ? WF_REG_RBP : wf_val_reg(vv);
                wf_emit_i128_copy_cold(eng, WF_REG_RBP, vslot, vbase, wf_val_disp(vv));
            }
        }
        if (!eng->failed)
        {
            const int32_t rslot = kind == WF_SYNC_LOCK_RELEASE ? 0 : wf_i128_alloc_temp_cold(eng);
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RBX, 0u, 0u, 0u, 0));
            const uint32_t eh_s = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eh_s));
            wf_eh_note_pending_cold(eng, eh_s, WF_EH_EV_REG_AT_RSP, BUSTER_WF_TARGET_DWARF_RBX, 0u);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_R11, 0u, 0u, 8));
            const uint32_t lbl_retry = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_retry));
            if (kind == WF_SYNC_LOCK_RELEASE)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RBX, WF_REG_RBX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RCX, WF_REG_RCX, 0u, 0u, 0));
            }
            else if (kind == WF_SYNC_LOCK_TEST_AND_SET)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RBX, WF_REG_RBP, 0u, 0u, vslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, vslot + 8));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RBX, WF_REG_RAX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RCX, WF_REG_RDX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, vslot));
                if (kind == WF_SYNC_FETCH_AND_ADD || kind == WF_SYNC_ADD_AND_FETCH)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RR, 3u, WF_REG_RBX, WF_REG_R10, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, vslot + 8));
                    static const uint8_t adc_rcx_r10[3] = { 0x4Cu, 0x11u, 0xD1u };
                    wf_emit_raw_cold(eng, adc_rcx_r10, 3u);
                }
                else if (kind == WF_SYNC_FETCH_AND_SUB || kind == WF_SYNC_SUB_AND_FETCH)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RR, 3u, WF_REG_RBX, WF_REG_R10, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, vslot + 8));
                    static const uint8_t sbb_rcx_r10[3] = { 0x4Cu, 0x19u, 0xD1u };
                    wf_emit_raw_cold(eng, sbb_rcx_r10, 3u);
                }
                else if (kind == WF_SYNC_FETCH_AND_OR || kind == WF_SYNC_OR_AND_FETCH)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, WF_REG_RBX, WF_REG_R10, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, vslot + 8));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, WF_REG_RCX, WF_REG_R10, 0u, 0u, 0));
                }
                else if (kind == WF_SYNC_FETCH_AND_XOR || kind == WF_SYNC_XOR_AND_FETCH)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RBX, WF_REG_R10, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, vslot + 8));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RCX, WF_REG_R10, 0u, 0u, 0));
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, WF_REG_RBX, WF_REG_R10, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, vslot + 8));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, WF_REG_RCX, WF_REG_R10, 0u, 0u, 0));
                    if (kind == WF_SYNC_FETCH_AND_NAND || kind == WF_SYNC_NAND_AND_FETCH)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RBX, 0u, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
                    }
                }
            }
            static const uint8_t cx16b[5] = { 0xF0u, 0x49u, 0x0Fu, 0xC7u, 0x0Bu };
            wf_emit_raw_cold(eng, cx16b, 5u);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_retry));
            if (kind == WF_SYNC_LOCK_RELEASE)
            {
                result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_void(), 0);
            }
            else
            {
                const bool ret_new = kind >= WF_SYNC_ADD_AND_FETCH && kind <= WF_SYNC_NAND_AND_FETCH;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, ret_new ? WF_REG_RBX : WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, ret_new ? WF_REG_RCX : WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot + 8));
                result = wf_frame_place(val_ty, rslot);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RBX, 0u, 0u, 0u, 0));
            const uint32_t eh_e = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eh_e));
            wf_eh_note_pending_cold(eng, eh_e, WF_EH_EV_REG_RESTORE, BUSTER_WF_TARGET_DWARF_RBX, 0u);
        }
    }
    return result;
}

// Lowers one of the 16 legacy __sync_* builtins at -O0 (#5565). Optional trailing fence-list arguments are type-checked
// without runtime evaluation, matching GCC and Clang.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_sync_builtin_cold(WfEngine* eng, const WfSyncBuiltin* sb, uint32_t lparen_pos,
                                       uint32_t rparen_pos, uint8_t dst_reg, uint32_t outer_live)
{
    WfVal result = wf_val_pack(dst_reg, 0u, sb->ret == WF_AB_RET_VOID ? wf_ty_void() : (sb->ret == WF_AB_RET_BOOL ? wf_ty_bool() : wf_ty_scalar(2u, false)), 0);
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t arg_live = outer_live & ~BUSTER_WF_LIVE_PLACE;
    uint32_t args_s[3] = { 0u, 0u, 0u };
    uint32_t args_e[3] = { 0u, 0u, 0u };
    uint32_t nargs = 0u;
    bool empty_arg = false;
    wf_atomic_scan_args_cold(kinds, lparen_pos + 1u, rparen_pos, args_s, args_e, 3u, &nargs, &empty_arg);
    if (empty_arg)
    {
        wf_fail_cold(eng, "expected an expression in atomic builtin argument list");
    }
    else if (nargs < (uint32_t)sb->least)
    {
        wf_fail_cold(eng, "too few arguments to function call");
    }
    else if (!eng->failed)
    {
        if (nargs > (uint32_t)sb->least)
        {
            uint32_t idx = 0u;
            uint32_t q = lparen_pos + 1u;
            bool more = q < rparen_pos;
            while (more && !eng->failed)
            {
                const uint32_t a_s = q;
                const uint32_t a_e = wf_find_comma(kinds, q, rparen_pos);
                if (idx >= (uint32_t)sb->least)
                {
                    const uint32_t undo_mark = eng->undo_count;
                    const uint32_t tag_mark = eng->tag_undo_count;
                    (void)wf_infer_expr_type_cold(eng, a_s, a_e, NULL);
                    wf_bind_pop_to(eng, undo_mark);
                    if (tag_mark < eng->tag_undo_count)
                    {
                        wf_tag_pop_to(eng, tag_mark);
                    }
                }
                idx += 1u;
                more = a_e < rparen_pos && kinds[a_e] == WF_TOK_COMMA;
                q = a_e + 1u;
            }
        }
        const uint32_t clob = (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) | (UINT32_C(1) << WF_REG_RDX) |
                              (UINT32_C(1) << WF_REG_R10) | (UINT32_C(1) << WF_REG_R11);
        const uint32_t save_mask = outer_live & clob & (sb->ret == WF_AB_RET_VOID ? ~UINT32_C(0) : ~(UINT32_C(1) << dst_reg));
        if (!eng->failed && save_mask != 0u)
        {
            wf_call_save_regs_cold(eng, save_mask);
        }
        const WfVal pv = !eng->failed ? wf_lower_expr_slice_ex(eng, args_s[0], args_e[0], WF_REG_RAX, arg_live) : result;
        uint32_t val_ty = 0u;
        const WfSyncBuiltinKind kind = (WfSyncBuiltinKind)sb->kind;
        bool ok_ty = !eng->failed && wf_sync_builtin_check_cold(eng, kind, wf_ty_strip_bitfield(wf_val_type(pv)), &val_ty);
        if (ok_ty)
        {
            const WfAtomicPtrInfo pinfo = wf_atomic_expr_pointee_info_cold(eng, args_s[0], args_e[0], val_ty);
            const WfType base_plain = wf_atomic_strip_pointee_cold(eng, pinfo.target);
            if (!wf_atomic_require_ptr_info_cold(eng, pinfo) || wf_atomic_reject_const_cold(eng, pinfo.is_const))
            {
                ok_ty = false;
            }
            else if (pinfo.is_atomic)
            {
                wf_fail_cold(eng, "atomic builtin operand type is not supported");
                ok_ty = false;
            }
            ok_ty = ok_ty && wf_sync_check_values_cold(eng, sb, args_s, args_e, base_plain);
        }
        if (ok_ty)
        {
            wf_emit_load_lval(eng, pv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t pslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, pslot));
            if (wf_ty_is_i128(val_ty))
            {
                result = wf_eval_sync_builtin_16_cold(eng, sb, pslot, val_ty, args_s, args_e, dst_reg, arg_live);
            }
            else if (kind == WF_SYNC_LOCK_RELEASE)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                uint32_t ssz = 2u;
                const uint32_t sop = wf_store_op_for_type(val_ty, &ssz);
                wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
                result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_void(), 0);
            }
            else if (kind == WF_SYNC_BOOL_CAS || kind == WF_SYNC_VAL_CAS)
            {
                const uint32_t sz = wf_ty_size_log2(val_ty);
                WfVal ev = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
                int32_t eslot = 0;
                if (!eng->failed)
                {
                    if (wf_ty_unatomic(eng, wf_ty_strip_bitfield(wf_val_type(ev))) != val_ty)
                    {
                        ev = wf_emit_cast_cold(eng, ev, val_ty, WF_REG_RAX);
                    }
                    wf_emit_load_lval(eng, ev, WF_REG_RAX);
                    eng->fn_next_slot -= 8;
                    eslot = eng->fn_next_slot;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, eslot));
                }
                if (!eng->failed)
                {
                    WfVal dv = wf_lower_expr_slice_ex(eng, args_s[2], args_e[2], WF_REG_RAX, arg_live);
                    if (!eng->failed)
                    {
                        if (wf_ty_unatomic(eng, wf_ty_strip_bitfield(wf_val_type(dv))) != val_ty)
                        {
                            dv = wf_emit_cast_cold(eng, dv, val_ty, WF_REG_RAX);
                        }
                        wf_emit_load_lval(eng, dv, WF_REG_RCX);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, eslot));
                        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RCX, sz, WF_ATOMIC_LOCK_CMPXCHG);
                        if (kind == WF_SYNC_BOOL_CAS)
                        {
                            static const uint8_t sete_al[3] = { 0x0Fu, 0x94u, 0xC0u };
                            wf_emit_raw_cold(eng, sete_al, 3u);
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                            if (dst_reg != WF_REG_RAX)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                            }
                            result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
                        }
                        else
                        {
                            if (sz == 0u)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack((val_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR,
                                                                  2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                            }
                            else if (sz == 1u)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack((val_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR,
                                                                  2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                            }
                            if (dst_reg != WF_REG_RAX)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, sz < 2u ? 2u : sz, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                            }
                            result = wf_val_pack(dst_reg, 0u, val_ty, 0);
                        }
                    }
                }
            }
            else if (wf_ty_is_bool(val_ty) && (kind == WF_SYNC_FETCH_AND_NAND || kind == WF_SYNC_NAND_AND_FETCH))
            {
                // For _Bool, ~((uint8_t)(old & (_Bool)val)) is 0xfe or 0xff, which as _Bool is always canonical 1.
                (void)wf_named_atomic_eval_slot_cold(eng, args_s[1], args_e[1], val_ty, arg_live, false);
                if (!eng->failed)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
                    wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, 0u, WF_ATOMIC_XCHG);
                    if (kind == WF_SYNC_FETCH_AND_NAND)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, WF_REG_RAX, 0u, WF_CC_NE, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    }
                    else
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
                    }
                    if (dst_reg != WF_REG_RAX)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                    }
                    result = wf_val_pack(dst_reg, 0u, val_ty, 0);
                }
            }
            else
            {
                const uint32_t sz = wf_ty_size_log2(val_ty);
                const uint32_t rsz = sz < 2u ? 2u : sz;
                WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
                if (!eng->failed && wf_ty_unatomic(eng, wf_ty_strip_bitfield(wf_val_type(vv))) != val_ty)
                {
                    vv = wf_emit_cast_cold(eng, vv, val_ty, WF_REG_RAX);
                }
                if (!eng->failed)
                {
                    wf_emit_load_lval(eng, vv, WF_REG_R10);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                    if (kind == WF_SYNC_LOCK_TEST_AND_SET)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, sz, WF_ATOMIC_XCHG);
                    }
                    else if ((kind == WF_SYNC_FETCH_AND_ADD || kind == WF_SYNC_ADD_AND_FETCH ||
                              kind == WF_SYNC_FETCH_AND_SUB || kind == WF_SYNC_SUB_AND_FETCH) &&
                             !wf_ty_is_bool(val_ty))
                    {
                        const bool is_sub = kind == WF_SYNC_FETCH_AND_SUB || kind == WF_SYNC_SUB_AND_FETCH;
                        const bool ret_new = kind == WF_SYNC_ADD_AND_FETCH || kind == WF_SYNC_SUB_AND_FETCH;
                        if (is_sub)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NEG_R, rsz, WF_REG_R10, 0u, 0u, 0u, 0));
                        }
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, sz, WF_ATOMIC_LOCK_XADD);
                        if (ret_new)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RR, rsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                        }
                    }
                    else
                    {
                        // Bitwise RMWs (integers & pointers) and canonical _Bool add/sub (old | v, old ^ v).
                        const bool ret_new = kind >= WF_SYNC_ADD_AND_FETCH && kind <= WF_SYNC_NAND_AND_FETCH;
                        uint32_t lsz = 2u;
                        const uint32_t lop = wf_load_op_for_type(val_ty, &lsz);
                        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
                        const uint32_t lbl_retry = eng->label_count++;
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_retry));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RCX, WF_REG_RAX, 0u, 0u, 0));
                        const uint32_t alu = (kind == WF_SYNC_FETCH_AND_OR || kind == WF_SYNC_OR_AND_FETCH ||
                                              kind == WF_SYNC_FETCH_AND_ADD || kind == WF_SYNC_ADD_AND_FETCH)
                                                 ? WF_MOP_OR_RR
                                                 : ((kind == WF_SYNC_FETCH_AND_XOR || kind == WF_SYNC_XOR_AND_FETCH ||
                                                     kind == WF_SYNC_FETCH_AND_SUB || kind == WF_SYNC_SUB_AND_FETCH)
                                                        ? WF_MOP_XOR_RR
                                                        : WF_MOP_AND_RR);
                        wf_emit_mop_fast(eng, wf_mop_pack(alu, rsz, WF_REG_RCX, WF_REG_R10, 0u, 0u, 0));
                        if (kind == WF_SYNC_FETCH_AND_NAND || kind == WF_SYNC_NAND_AND_FETCH)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, rsz, WF_REG_RCX, 0u, 0u, 0u, 0));
                        }
                        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RCX, sz, WF_ATOMIC_LOCK_CMPXCHG);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_retry));
                        if (ret_new)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                        }
                    }
                    if (sz == 0u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack((val_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR,
                                                          2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    }
                    else if (sz == 1u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack((val_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR,
                                                          2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    }
                    if (dst_reg != WF_REG_RAX)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                    }
                    result = wf_val_pack(dst_reg, 0u, val_ty, 0);
                }
            }
        }
        if (save_mask != 0u)
        {
            wf_call_restore_regs_cold(eng, save_mask);
        }
    }
    return result;
}

// Validates the first argument's type RAW_PTY for a __c11_atomic_* builtin KIND (#5565).
// Requires a pointer (or array) to an _Atomic-qualified object and writes both the atomic and plain pointee types.
BUSTER_WF_PRESERVE_COLD
static bool wf_c11_atomic_check_cold(WfEngine* eng, WfC11AtomicKind kind, uint32_t raw_pty,
                                     uint32_t* out_atomic_ty, uint32_t* out_plain_ty)
{
    bool ok = false;
    const uint32_t unat_p = wf_ty_unatomic(eng, wf_ty_strip_bitfield(raw_pty));
    const uint32_t plain_p = (unat_p & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(eng, unat_p) : unat_p;
    const bool is_ptr = (((plain_p & BUSTER_WF_TY_PTR_MASK) != 0u && !wf_ty_is_fn_type(plain_p)) ||
                         wf_atomic_is_deep_ptr(eng, plain_p)) &&
                        !(wf_ty_is_fnptr(plain_p) && (plain_p & 3u) == 3u);
    const bool is_void_ptr = (plain_p & ~BUSTER_WF_TY_ATOMIC) == (3u | (1u << BUSTER_WF_TY_PTR_SHIFT));
    const uint32_t atomic_ty = is_ptr && !is_void_ptr ? wf_ty_deref_ext(eng, plain_p) : 0u;
    const bool is_atomic_obj = is_ptr && !is_void_ptr && wf_atomic_pointee_is_atomic(eng, atomic_ty);
    if (!is_atomic_obj)
    {
        wf_fail_cold(eng, "atomic builtin requires a pointer to an _Atomic object");
    }
    else
    {
        const uint32_t plain_ty = wf_ty_unatomic(eng, atomic_ty);
        const bool is_int_scalar = (plain_ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY |
                                                BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128)) == 0u;
        const bool is_i128 = wf_ty_is_i128(plain_ty);
        const bool is_ptr_val = wf_ty_is_atomic_pointer(atomic_ty);
        const bool is_void_pointee = is_ptr_val && wf_ty_is_void_pointer(plain_ty);
        const bool is_fn_pointee = is_ptr_val && wf_ty_is_fnptr(plain_ty) && (plain_ty & 3u) == 3u;
        const bool is_incomplete_pointee = is_ptr_val && !is_void_pointee && !is_fn_pointee &&
                                           wf_ty_is_incomplete(eng, wf_ty_deref_ext(eng, plain_ty));
        const bool is_arith = kind == WF_C11_FETCH_ADD || kind == WF_C11_FETCH_SUB;
        const bool is_bitwise = kind == WF_C11_FETCH_OR || kind == WF_C11_FETCH_XOR ||
                                kind == WF_C11_FETCH_AND || kind == WF_C11_FETCH_NAND;
        if (is_bitwise && !(is_int_scalar || is_i128))
        {
            wf_fail_cold(eng, "atomic builtin operand type is not supported");
        }
        else if (is_arith && !(is_int_scalar || is_i128 || (is_ptr_val && !is_void_pointee && !is_fn_pointee && !is_incomplete_pointee)))
        {
            wf_fail_cold(eng, "atomic builtin operand type is not supported");
        }
        else
        {
            *out_atomic_ty = atomic_ty;
            *out_plain_ty = plain_ty;
            ok = true;
        }
    }
    return ok;
}

// Validates a __c11_atomic_* call inside an unevaluated context (sizeof, typeof, _Generic) without evaluating operands (#5565).
BUSTER_WF_PRESERVE_COLD
static void wf_c11_atomic_check_uneval_cold(WfEngine* eng, const WfC11AtomicBuiltin* cb, uint32_t lparen_pos, uint32_t rparen_pos)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t args_s[6] = { 0u };
    uint32_t args_e[6] = { 0u };
    uint32_t nargs = 0u;
    bool empty_arg = false;
    wf_atomic_scan_args_cold(kinds, lparen_pos + 1u, rparen_pos, args_s, args_e, 6u, &nargs, &empty_arg);
    const WfC11AtomicKind kind = (WfC11AtomicKind)cb->kind;
    if (empty_arg)
    {
        wf_fail_cold(eng, "expected an expression in atomic builtin argument list");
    }
    else if (nargs != (uint32_t)cb->nargs)
    {
        wf_fail_cold(eng, nargs < (uint32_t)cb->nargs ? "too few arguments to function call" : "too many arguments to function call");
    }
    else if (kind == WF_C11_THREAD_FENCE || kind == WF_C11_SIGNAL_FENCE || kind == WF_C11_IS_LOCK_FREE)
    {
        const WfType dst = kind == WF_C11_IS_LOCK_FREE ? wf_type_of_word(wf_ty_scalar(3u, true)) : wf_type_int(WF_RANK_INT, false);
        (void)wf_atomic_expr_assign_compat_cold(eng, args_s[0], args_e[0], dst, "incompatible argument type for atomic builtin");
    }
    else
    {
        const WfExprInfo a0 = wf_infer_expr_type_cold(eng, args_s[0], args_e[0], NULL);
        uint32_t atomic_ty = 0u;
        uint32_t plain_ty = 0u;
        const bool ok_ty = !eng->failed && wf_c11_atomic_check_cold(eng, kind, a0.type.word, &atomic_ty, &plain_ty);
        if (ok_ty && kind != WF_C11_LOAD)
        {
            const WfType target = wf_type_target(eng, a0.type);
            if ((wf_type_own_quals(eng, target.code) & BUSTER_WF_TYPE_CONST) != 0u)
            {
                wf_fail_cold(eng, "atomic builtin requires a pointer to a non-const _Atomic object");
            }
        }
        if (ok_ty && !eng->failed)
        {
            const WfType plain_target = wf_atomic_strip_pointee_cold(eng, wf_type_target(eng, a0.type));
            const bool is_ptr_step = wf_ty_is_atomic_pointer(atomic_ty) && (kind == WF_C11_FETCH_ADD || kind == WF_C11_FETCH_SUB);
            uint32_t mo_start = 1u;
            if (kind == WF_C11_CMPXCHG_STRONG || kind == WF_C11_CMPXCHG_WEAK)
            {
                if (wf_atomic_check_aux_ptr_cold(eng, args_s[1], args_e[1], plain_target,
                                                 "atomic compare-exchange expected pointer has incompatible pointee type", NULL))
                {
                    (void)wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], plain_target,
                                                            "incompatible value type for atomic builtin");
                }
                mo_start = 3u;
            }
            else if (kind != WF_C11_LOAD)
            {
                const WfType want = is_ptr_step ? wf_type_of_word(wf_ty_scalar(3u, false)) : plain_target;
                const char* const msg = is_ptr_step ? "atomic pointer fetch delta requires an arithmetic type"
                                                    : "incompatible value type for atomic builtin";
                (void)wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], want, msg);
                mo_start = 2u;
            }
            for (uint32_t i = mo_start; i < nargs && !eng->failed; i += 1u)
            {
                (void)wf_atomic_expr_assign_compat_cold(eng, args_s[i], args_e[i], wf_type_int(WF_RANK_INT, false),
                                                        "incompatible memory order type for atomic builtin");
            }
        }
    }
}

// Lowers a __c11_atomic_* operation on an _Atomic struct, union, complex, vector, __int128, long double, __float128,
// or under-aligned _Atomic scalar/pointer at -O0 (#5565).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_c11_memory_cold(WfEngine* eng, WfC11AtomicKind kind, int32_t pslot, uint32_t atomic_ty, uint32_t plain_ty,
                                     WfType plain_target, uint32_t obj_align, bool is_mem_ty, const uint32_t* args_s,
                                     const uint32_t* args_e, uint8_t dst_reg, uint32_t arg_live)
{
    WfVal result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, kind == WF_C11_CMPXCHG_STRONG || kind == WF_C11_CMPXCHG_WEAK ? wf_ty_bool() : wf_ty_void(), 0);
    const uint32_t size = wf_type_byte_size(eng, atomic_ty);
    const uint32_t plain_size = wf_type_byte_size(eng, plain_ty);
    const uint32_t slot_sz = size < 8u ? 8u : size;
    const bool in_reg = wf_atomic_fits_register(size) && obj_align >= size;
    const bool aligned_16 = wf_ty_is_i128(plain_ty) && obj_align >= 16u;
    const uint32_t size_log2 = in_reg ? (uint32_t)__builtin_ctz(size) : 0u;
    int32_t bool_slot = 0;
    int32_t scalar_rslot = 0;

    wf_maybe_flush_mops(eng);
    wf_call_save_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);

    if (kind == WF_C11_INIT)
    {
        if (wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], plain_target, "incompatible value type for atomic builtin"))
        {
            const WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                const int32_t vslot = wf_vec_alloc_slot_cold(eng, slot_sz);
                (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, wf_frame_place(plain_ty, vslot), vv, WF_REG_RAX);
                wf_maybe_flush_mops(eng);
                wf_atomic_clear_padding(eng, plain_ty, size, vslot);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_rep_movsb_cold(eng, WF_REG_R10, 0, WF_REG_RBP, vslot, size);
            }
        }
    }
    else if (kind == WF_C11_LOAD)
    {
        int32_t mslot = 0;
        if (wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], wf_type_int(WF_RANK_INT, false),
                                              "incompatible memory order type for atomic builtin"))
        {
            wf_eval_atomic_arg_cold(eng, args_s[1], args_e[1], wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
        }
        if (!eng->failed)
        {
            eng->fn_next_slot -= 8;
            mslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, mslot));
            const int32_t rslot = wf_vec_alloc_slot_cold(eng, slot_sz);
            wf_maybe_flush_mops(eng);
            if (in_reg)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(wf_bitfield_load_op(size_log2), size_log2 == 3u ? 3u : 2u, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
            }
            else if (aligned_16)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, mslot));
                wf_atomic_call(eng, WF_ATOMIC_FN_LOAD_16);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot + 8));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)size));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, mslot));
                wf_atomic_call(eng, WF_ATOMIC_FN_LOAD);
            }
            if (is_mem_ty)
            {
                result = wf_frame_place(plain_ty, rslot);
            }
            else
            {
                scalar_rslot = rslot;
            }
        }
    }
    else if (kind == WF_C11_STORE || kind == WF_C11_EXCHANGE)
    {
        int32_t vslot = 0;
        int32_t mslot = 0;
        if (wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], plain_target, "incompatible value type for atomic builtin"))
        {
            const WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                vslot = wf_vec_alloc_slot_cold(eng, slot_sz);
                (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, wf_frame_place(plain_ty, vslot), vv, WF_REG_RAX);
                wf_maybe_flush_mops(eng);
                wf_atomic_clear_padding(eng, plain_ty, size, vslot);
            }
        }
        if (!eng->failed &&
            wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], wf_type_int(WF_RANK_INT, false),
                                              "incompatible memory order type for atomic builtin"))
        {
            wf_eval_atomic_arg_cold(eng, args_s[2], args_e[2], wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
        }
        if (!eng->failed)
        {
            eng->fn_next_slot -= 8;
            mslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, mslot));
            const int32_t rslot = kind == WF_C11_EXCHANGE ? wf_vec_alloc_slot_cold(eng, slot_sz) : 0;
            wf_maybe_flush_mops(eng);
            if (in_reg)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
                wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, size_log2, WF_ATOMIC_XCHG);
                if (kind == WF_C11_EXCHANGE)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
                }
            }
            else if (aligned_16)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, vslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, vslot + 8));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, mslot));
                wf_atomic_call(eng, kind == WF_C11_STORE ? WF_ATOMIC_FN_STORE_16 : WF_ATOMIC_FN_EXCHANGE_16);
                if (kind == WF_C11_EXCHANGE)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot + 8));
                }
            }
            else if (kind == WF_C11_STORE)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)size));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, vslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, mslot));
                wf_atomic_call(eng, WF_ATOMIC_FN_STORE);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)size));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, vslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, rslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R8, WF_REG_RBP, 0u, 0u, mslot));
                wf_atomic_call(eng, WF_ATOMIC_FN_EXCHANGE);
            }
            if (kind == WF_C11_EXCHANGE)
            {
                if (is_mem_ty)
                {
                    result = wf_frame_place(plain_ty, rslot);
                }
                else
                {
                    scalar_rslot = rslot;
                }
            }
        }
    }
    else if (kind == WF_C11_CMPXCHG_STRONG || kind == WF_C11_CMPXCHG_WEAK)
    {
        int32_t eslot = 0;
        int32_t dslot = 0;
        int32_t sslot = 0;
        int32_t fslot = 0;
        if (wf_atomic_check_aux_ptr_cold(eng, args_s[1], args_e[1], plain_target,
                                         "atomic compare-exchange expected pointer has incompatible pointee type", NULL))
        {
            const WfVal ev = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                wf_emit_load_lval(eng, ev, WF_REG_RAX);
                eng->fn_next_slot -= 8;
                eslot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, eslot));
            }
        }
        if (!eng->failed &&
            wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], plain_target, "incompatible value type for atomic builtin"))
        {
            const WfVal dv = wf_lower_expr_slice_ex(eng, args_s[2], args_e[2], WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                dslot = wf_vec_alloc_slot_cold(eng, slot_sz);
                (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, wf_frame_place(plain_ty, dslot), dv, WF_REG_RAX);
                wf_maybe_flush_mops(eng);
                wf_atomic_clear_padding(eng, plain_ty, size, dslot);
            }
        }
        if (!eng->failed &&
            wf_atomic_expr_assign_compat_cold(eng, args_s[3], args_e[3], wf_type_int(WF_RANK_INT, false),
                                              "incompatible memory order type for atomic builtin"))
        {
            wf_eval_atomic_arg_cold(eng, args_s[3], args_e[3], wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                eng->fn_next_slot -= 8;
                sslot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sslot));
            }
        }
        if (!eng->failed &&
            wf_atomic_expr_assign_compat_cold(eng, args_s[4], args_e[4], wf_type_int(WF_RANK_INT, false),
                                              "incompatible memory order type for atomic builtin"))
        {
            wf_eval_atomic_arg_cold(eng, args_s[4], args_e[4], wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                eng->fn_next_slot -= 8;
                fslot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, fslot));
            }
        }
        if (!eng->failed)
        {
            const int32_t exp_tmp = wf_vec_alloc_slot_cold(eng, slot_sz);
            eng->fn_next_slot -= 8;
            bool_slot = eng->fn_next_slot;
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, eslot));
            wf_emit_rep_movsb_cold(eng, WF_REG_RBP, exp_tmp, WF_REG_R10, 0, plain_size);
            wf_atomic_clear_padding(eng, plain_ty, size, exp_tmp);
            const uint32_t lbl_ok = eng->label_count++;
            const uint32_t lbl_done = eng->label_count++;
            if (in_reg)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, exp_tmp));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, dslot));
                wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RCX, size_log2, WF_ATOMIC_LOCK_CMPXCHG);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ok));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, exp_tmp));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)size));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, exp_tmp));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, dslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R8, WF_REG_RBP, 0u, 0u, sslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R9, WF_REG_RBP, 0u, 0u, fslot));
                wf_atomic_call(eng, WF_ATOMIC_FN_COMPARE_EXCHANGE);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ok));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, eslot));
            wf_emit_rep_movsb_cold(eng, WF_REG_R10, 0, WF_REG_RBP, exp_tmp, plain_size);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_ok));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, bool_slot));
        }
    }
    else if (aligned_16)
    {
        // Aligned 16-byte __int128 / unsigned __int128 fetch_{add,sub,or,xor,and,nand} via libatomic *_16.
        int32_t vslot = 0;
        int32_t mslot = 0;
        if (wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], plain_target, "incompatible value type for atomic builtin"))
        {
            WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                vv = wf_emit_cast_cold(eng, vv, plain_ty, WF_REG_RAX);
            }
            if (!eng->failed)
            {
                vslot = wf_i128_alloc_temp_cold(eng);
                const uint8_t vbase = wf_val_is_stack(vv) ? WF_REG_RBP : wf_val_reg(vv);
                wf_emit_i128_copy_cold(eng, WF_REG_RBP, vslot, vbase, wf_val_disp(vv));
            }
        }
        if (!eng->failed &&
            wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], wf_type_int(WF_RANK_INT, false),
                                              "incompatible memory order type for atomic builtin"))
        {
            wf_eval_atomic_arg_cold(eng, args_s[2], args_e[2], wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
        }
        if (!eng->failed)
        {
            eng->fn_next_slot -= 8;
            mslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, mslot));
            const int32_t rslot = wf_i128_alloc_temp_cold(eng);
            WfAtomicFn fn = WF_ATOMIC_FN_FETCH_ADD;
            switch (kind)
            {
                case WF_C11_FETCH_ADD: fn = WF_ATOMIC_FN_FETCH_ADD; break;
                case WF_C11_FETCH_SUB: fn = WF_ATOMIC_FN_FETCH_SUB; break;
                case WF_C11_FETCH_OR: fn = WF_ATOMIC_FN_FETCH_OR; break;
                case WF_C11_FETCH_XOR: fn = WF_ATOMIC_FN_FETCH_XOR; break;
                case WF_C11_FETCH_AND: fn = WF_ATOMIC_FN_FETCH_AND; break;
                case WF_C11_FETCH_NAND: fn = WF_ATOMIC_FN_FETCH_NAND; break;
                default: break;
            }
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, vslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, vslot + 8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, mslot));
            wf_atomic_call(eng, fn);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot + 8));
            result = wf_frame_place(plain_ty, rslot);
        }
    }
    else
    {
        // Under-aligned 2/4/8/16-byte fetch_{add,sub,or,xor,and,nand}: CAS loop via generic __atomic_compare_exchange.
        const bool is_ptr_step = wf_ty_is_atomic_pointer(atomic_ty) && (kind == WF_C11_FETCH_ADD || kind == WF_C11_FETCH_SUB);
        const uint32_t op_ty = is_ptr_step ? wf_ty_scalar(3u, false) : plain_ty;
        const WfType want = is_ptr_step ? wf_type_of_word(op_ty) : plain_target;
        const char* const vmsg = is_ptr_step ? "atomic pointer fetch delta requires an arithmetic type"
                                             : "incompatible value type for atomic builtin";
        int32_t vslot = 0;
        int32_t mslot = 0;
        if (wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], want, vmsg))
        {
            WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
            if (!eng->failed && wf_ty_unatomic(eng, wf_ty_strip_bitfield(wf_val_type(vv))) != op_ty)
            {
                vv = wf_emit_cast_cold(eng, vv, op_ty, WF_REG_RAX);
            }
            if (!eng->failed)
            {
                if (wf_ty_is_i128(plain_ty))
                {
                    vslot = wf_i128_alloc_temp_cold(eng);
                    const uint8_t vbase = wf_val_is_stack(vv) ? WF_REG_RBP : wf_val_reg(vv);
                    wf_emit_i128_copy_cold(eng, WF_REG_RBP, vslot, vbase, wf_val_disp(vv));
                }
                else
                {
                    wf_emit_load_lval(eng, vv, WF_REG_RAX);
                    if (is_ptr_step)
                    {
                        const uint32_t step = wf_type_pointee_size(eng, plain_ty);
                        if (step == 0u && wf_vla_step_slot_cold(eng, plain_ty) != 0)
                        {
                            wf_fail_cold(eng, "an atomic pointer to an array of variable length is not supported");
                        }
                        else if (step != 1u)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_IMUL_RI, 3u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)step));
                        }
                    }
                    eng->fn_next_slot -= 8;
                    vslot = eng->fn_next_slot;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
                }
            }
        }
        if (!eng->failed &&
            wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], wf_type_int(WF_RANK_INT, false),
                                              "incompatible memory order type for atomic builtin"))
        {
            wf_eval_atomic_arg_cold(eng, args_s[2], args_e[2], wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
        }
        if (!eng->failed)
        {
            eng->fn_next_slot -= 8;
            mslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, mslot));
            const int32_t old_slot = wf_vec_alloc_slot_cold(eng, slot_sz);
            const int32_t new_slot = wf_vec_alloc_slot_cold(eng, slot_sz);
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)size));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, old_slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, __ATOMIC_RELAXED));
            wf_atomic_call(eng, WF_ATOMIC_FN_LOAD);
            const uint32_t lbl_retry = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_retry));
            if (wf_ty_is_i128(plain_ty))
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, old_slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, old_slot + 8));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, vslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R8, WF_REG_RBP, 0u, 0u, vslot + 8));
                if (kind == WF_C11_FETCH_ADD)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                    static const uint8_t adc_rdx_r8[3] = { 0x4Cu, 0x11u, 0xC2u };
                    wf_emit_raw_cold(eng, adc_rdx_r8, 3u);
                }
                else if (kind == WF_C11_FETCH_SUB)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                    static const uint8_t sbb_rdx_r8[3] = { 0x4Cu, 0x19u, 0xC2u };
                    wf_emit_raw_cold(eng, sbb_rdx_r8, 3u);
                }
                else
                {
                    const uint32_t alu = kind == WF_C11_FETCH_OR ? WF_MOP_OR_RR : (kind == WF_C11_FETCH_XOR ? WF_MOP_XOR_RR : WF_MOP_AND_RR);
                    wf_emit_mop_fast(eng, wf_mop_pack(alu, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(alu, 3u, WF_REG_RDX, WF_REG_R8, 0u, 0u, 0));
                    if (kind == WF_C11_FETCH_NAND)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
                    }
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, new_slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, new_slot + 8));
            }
            else
            {
                const uint32_t sz = wf_ty_size_log2(plain_ty);
                const uint32_t rsz = sz < 2u ? 2u : sz;
                uint32_t lsz = 2u;
                const uint32_t lop = wf_load_op_for_type(plain_ty, &lsz);
                wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, old_slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, vslot));
                const uint32_t alu = kind == WF_C11_FETCH_ADD ? WF_MOP_ADD_RR
                                     : (kind == WF_C11_FETCH_SUB ? WF_MOP_SUB_RR
                                                                 : (kind == WF_C11_FETCH_OR ? WF_MOP_OR_RR
                                                                                            : (kind == WF_C11_FETCH_XOR ? WF_MOP_XOR_RR : WF_MOP_AND_RR)));
                wf_emit_mop_fast(eng, wf_mop_pack(alu, rsz, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                if (kind == WF_C11_FETCH_NAND)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, rsz, WF_REG_RAX, 0u, 0u, 0u, 0));
                }
                uint32_t ssz = 2u;
                const uint32_t sop = wf_store_op_for_type(plain_ty, &ssz);
                wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, new_slot));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RDI, 0u, 0u, 0u, (int32_t)size));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, old_slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, new_slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R8, WF_REG_RBP, 0u, 0u, mslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R9, 0u, 0u, 0u, __ATOMIC_RELAXED));
            wf_atomic_call(eng, WF_ATOMIC_FN_COMPARE_EXCHANGE);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_retry));
            if (is_mem_ty)
            {
                result = wf_frame_place(plain_ty, old_slot);
            }
            else
            {
                scalar_rslot = old_slot;
            }
        }
    }

    wf_call_restore_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
    if (bool_slot != 0)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, dst_reg, WF_REG_RBP, 0u, 0u, bool_slot));
        result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
    }
    else if (scalar_rslot != 0)
    {
        uint32_t lsz = 2u;
        const uint32_t lop = wf_load_op_for_type(plain_ty, &lsz);
        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, dst_reg, WF_REG_RBP, 0u, 0u, scalar_rslot));
        result = wf_val_pack(dst_reg, 0u, plain_ty, 0);
    }
    return result;
}

// Lowers one of the 15 C11 __c11_atomic_* builtins at -O0 (#5565).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_c11_atomic_cold(WfEngine* eng, const WfC11AtomicBuiltin* cb, uint32_t lparen_pos,
                                     uint32_t rparen_pos, uint8_t dst_reg, uint32_t outer_live)
{
    WfVal result = wf_val_pack(dst_reg, 0u, cb->ret == WF_AB_RET_VOID ? wf_ty_void() : (cb->ret == WF_AB_RET_BOOL ? wf_ty_bool() : wf_ty_scalar(2u, false)), 0);
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t arg_live = outer_live & ~BUSTER_WF_LIVE_PLACE;
    uint32_t args_s[6] = { 0u };
    uint32_t args_e[6] = { 0u };
    uint32_t nargs = 0u;
    bool empty_arg = false;
    wf_atomic_scan_args_cold(kinds, lparen_pos + 1u, rparen_pos, args_s, args_e, 6u, &nargs, &empty_arg);
    const WfC11AtomicKind kind = (WfC11AtomicKind)cb->kind;
    if (empty_arg)
    {
        wf_fail_cold(eng, "expected an expression in atomic builtin argument list");
    }
    else if (nargs != (uint32_t)cb->nargs)
    {
        wf_fail_cold(eng, nargs < (uint32_t)cb->nargs ? "too few arguments to function call" : "too many arguments to function call");
    }
    else if (kind == WF_C11_THREAD_FENCE || kind == WF_C11_SIGNAL_FENCE)
    {
        int64_t order = __ATOMIC_SEQ_CST;
        const bool known = !wf_arg_needs_eval_cold(eng, args_s[0], args_e[0]) &&
                           wf_try_const_expr_cold(eng, args_s[0], args_e[0], &order);
        if (!known)
        {
            const uint32_t save_mask = outer_live & ((UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) |
                                                     (UINT32_C(1) << WF_REG_RDX) | (UINT32_C(1) << WF_REG_R10) | (UINT32_C(1) << WF_REG_R11));
            if (save_mask != 0u)
            {
                wf_call_save_regs_cold(eng, save_mask);
            }
            wf_eval_atomic_arg_cold(eng, args_s[0], args_e[0], wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
            if (!eng->failed)
            {
                (void)wf_atomic_expr_assign_compat_cold(eng, args_s[0], args_e[0], wf_type_int(WF_RANK_INT, false),
                                                        "incompatible memory order type for atomic builtin");
            }
            if (save_mask != 0u)
            {
                wf_call_restore_regs_cold(eng, save_mask);
            }
        }
        if (!eng->failed && kind == WF_C11_THREAD_FENCE && (!known || order >= __ATOMIC_SEQ_CST))
        {
            static const uint8_t mfence[3] = { 0x0Fu, 0xAEu, 0xF0u };
            wf_emit_raw_cold(eng, mfence, 3u);
        }
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_void(), 0);
    }
    else if (kind == WF_C11_IS_LOCK_FREE)
    {
        if (wf_atomic_expr_assign_compat_cold(eng, args_s[0], args_e[0], wf_type_of_word(wf_ty_scalar(3u, true)),
                                              "incompatible argument type for atomic builtin"))
        {
            int64_t csz = -1;
            const bool pure_sizeof = args_s[0] + 2u < args_e[0] && kinds[args_s[0]] == WF_TOK_KW_SIZEOF &&
                                     kinds[args_s[0] + 1u] == WF_TOK_LPAREN &&
                                     wf_group_end(kinds, args_s[0] + 1u, args_e[0]) == args_e[0];
            const bool const_lf = (pure_sizeof || !wf_arg_needs_eval_cold(eng, args_s[0], args_e[0])) &&
                                  wf_try_const_expr_cold(eng, args_s[0], args_e[0], &csz) &&
                                  wf_c11_is_lock_free_size((uint64_t)csz);
            if (const_lf)
            {
                result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_bool(), 1);
            }
            else
            {
                int32_t bool_slot = 0;
                wf_maybe_flush_mops(eng);
                wf_call_save_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
                wf_eval_atomic_arg_cold(eng, args_s[0], args_e[0], wf_ty_scalar(3u, true), WF_REG_RDI, arg_live);
                if (!eng->failed)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RSI, WF_REG_RSI, 0u, 0u, 0));
                    wf_atomic_call(eng, WF_ATOMIC_FN_IS_LOCK_FREE);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    eng->fn_next_slot -= 8;
                    bool_slot = eng->fn_next_slot;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, bool_slot));
                }
                wf_call_restore_regs_cold(eng, BUSTER_WF_ATOMIC_CALL_REGS);
                if (bool_slot != 0)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, dst_reg, WF_REG_RBP, 0u, 0u, bool_slot));
                    result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
                }
            }
        }
    }
    else
    {
        const uint32_t clob = (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) | (UINT32_C(1) << WF_REG_RDX) |
                              (UINT32_C(1) << WF_REG_R10) | (UINT32_C(1) << WF_REG_R11);
        const uint32_t save_mask = outer_live & clob & (cb->ret == WF_AB_RET_VOID ? ~UINT32_C(0) : ~(UINT32_C(1) << dst_reg));
        if (save_mask != 0u)
        {
            wf_call_save_regs_cold(eng, save_mask);
        }
        const WfVal pv = wf_lower_expr_slice_ex(eng, args_s[0], args_e[0], WF_REG_RAX, arg_live);
        uint32_t atomic_ty = 0u;
        uint32_t plain_ty = 0u;
        bool ok_ty = !eng->failed && wf_c11_atomic_check_cold(eng, kind, wf_val_type(pv), &atomic_ty, &plain_ty);
        uint32_t obj_align = 1u;
        WfType plain_target = wf_type_of_word(plain_ty);
        if (ok_ty)
        {
            const WfAtomicPtrInfo pinfo = wf_atomic_expr_pointee_info_cold(eng, args_s[0], args_e[0], atomic_ty);
            obj_align = pinfo.align;
            plain_target = wf_atomic_strip_pointee_cold(eng, pinfo.target);
            if (!wf_atomic_require_ptr_info_cold(eng, pinfo))
            {
                ok_ty = false;
            }
            else if (kind != WF_C11_LOAD && pinfo.is_const)
            {
                wf_fail_cold(eng, "atomic builtin requires a pointer to a non-const _Atomic object");
                ok_ty = false;
            }
        }
        if (ok_ty)
        {
            wf_emit_load_lval(eng, pv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t pslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, pslot));
            const uint32_t obj_size = wf_type_byte_size(eng, atomic_ty);
            const bool is_mem_ty = wf_ty_is_atomic_wide(atomic_ty) || wf_ty_is_atomic_record(eng, atomic_ty);
            if (is_mem_ty || obj_align < obj_size)
            {
                result = wf_eval_c11_memory_cold(eng, kind, pslot, atomic_ty, plain_ty, plain_target, obj_align, is_mem_ty,
                                                 args_s, args_e, dst_reg, arg_live);
            }
            else if (kind == WF_C11_INIT)
            {
                if (wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], plain_target, "incompatible value type for atomic builtin"))
                {
                    WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
                    if (!eng->failed)
                    {
                        if (wf_ty_unatomic(eng, wf_ty_strip_bitfield(wf_val_type(vv))) != plain_ty)
                        {
                            vv = wf_emit_cast_cold(eng, vv, plain_ty, WF_REG_RAX);
                        }
                        wf_emit_load_lval(eng, vv, WF_REG_RAX);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                        uint32_t ssz = 2u;
                        const uint32_t sop = wf_store_op_for_type(plain_ty, &ssz);
                        wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
                        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_void(), 0);
                    }
                }
            }
            else if (kind == WF_C11_LOAD)
            {
                if (wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], wf_type_int(WF_RANK_INT, false),
                                                      "incompatible memory order type for atomic builtin"))
                {
                    (void)wf_named_atomic_const_or_eval_cold(eng, args_s[1], args_e[1], wf_ty_scalar(2u, false), arg_live, NULL);
                }
                if (!eng->failed)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                    uint32_t lsz = 2u;
                    const uint32_t lop = wf_load_op_for_type(plain_ty, &lsz);
                    wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, dst_reg, WF_REG_R11, 0u, 0u, 0));
                    result = wf_val_pack(dst_reg, 0u, plain_ty, 0);
                }
            }
            else if (kind == WF_C11_STORE)
            {
                int32_t vslot = 0;
                if (wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], plain_target, "incompatible value type for atomic builtin"))
                {
                    WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
                    if (!eng->failed)
                    {
                        if (wf_ty_unatomic(eng, wf_ty_strip_bitfield(wf_val_type(vv))) != plain_ty)
                        {
                            vv = wf_emit_cast_cold(eng, vv, plain_ty, WF_REG_RAX);
                        }
                        wf_emit_load_lval(eng, vv, WF_REG_RAX);
                        eng->fn_next_slot -= 8;
                        vslot = eng->fn_next_slot;
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
                    }
                }
                int64_t order = __ATOMIC_SEQ_CST;
                bool known = false;
                if (!eng->failed &&
                    wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], wf_type_int(WF_RANK_INT, false),
                                                      "incompatible memory order type for atomic builtin"))
                {
                    known = wf_named_atomic_const_or_eval_cold(eng, args_s[2], args_e[2], wf_ty_scalar(2u, false), arg_live, &order);
                }
                if (!eng->failed)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                    if (known && (order == __ATOMIC_RELAXED || order == __ATOMIC_RELEASE))
                    {
                        uint32_t ssz = 2u;
                        const uint32_t sop = wf_store_op_for_type(plain_ty, &ssz);
                        wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
                    }
                    else
                    {
                        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, wf_ty_size_log2(plain_ty), WF_ATOMIC_XCHG);
                    }
                    result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_void(), 0);
                }
            }
            else if (kind == WF_C11_CMPXCHG_STRONG || kind == WF_C11_CMPXCHG_WEAK)
            {
                const uint32_t sz = wf_ty_size_log2(plain_ty);
                int32_t eslot = 0;
                int32_t dslot = 0;
                if (wf_atomic_check_aux_ptr_cold(eng, args_s[1], args_e[1], plain_target,
                                                 "atomic compare-exchange expected pointer has incompatible pointee type", NULL))
                {
                    const WfVal ev = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
                    if (!eng->failed)
                    {
                        wf_emit_load_lval(eng, ev, WF_REG_RAX);
                        eng->fn_next_slot -= 8;
                        eslot = eng->fn_next_slot;
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, eslot));
                    }
                }
                if (!eng->failed &&
                    wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], plain_target, "incompatible value type for atomic builtin"))
                {
                    WfVal dv = wf_lower_expr_slice_ex(eng, args_s[2], args_e[2], WF_REG_RAX, arg_live);
                    if (!eng->failed)
                    {
                        if (wf_ty_unatomic(eng, wf_ty_strip_bitfield(wf_val_type(dv))) != plain_ty)
                        {
                            dv = wf_emit_cast_cold(eng, dv, plain_ty, WF_REG_RAX);
                        }
                        wf_emit_load_lval(eng, dv, WF_REG_RAX);
                        eng->fn_next_slot -= 8;
                        dslot = eng->fn_next_slot;
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, dslot));
                    }
                }
                if (!eng->failed &&
                    wf_atomic_expr_assign_compat_cold(eng, args_s[3], args_e[3], wf_type_int(WF_RANK_INT, false),
                                                      "incompatible memory order type for atomic builtin"))
                {
                    (void)wf_named_atomic_const_or_eval_cold(eng, args_s[3], args_e[3], wf_ty_scalar(2u, false), arg_live, NULL);
                }
                if (!eng->failed &&
                    wf_atomic_expr_assign_compat_cold(eng, args_s[4], args_e[4], wf_type_int(WF_RANK_INT, false),
                                                      "incompatible memory order type for atomic builtin"))
                {
                    (void)wf_named_atomic_const_or_eval_cold(eng, args_s[4], args_e[4], wf_ty_scalar(2u, false), arg_live, NULL);
                }
                if (!eng->failed)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, eslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, dslot));
                    uint32_t lsz = 2u;
                    const uint32_t lop = wf_load_op_for_type(plain_ty, &lsz);
                    wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                    wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RCX, sz, WF_ATOMIC_LOCK_CMPXCHG);
                    const uint32_t lbl_ok = eng->label_count++;
                    const uint32_t lbl_done = eng->label_count++;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ok));
                    uint32_t ssz = 2u;
                    const uint32_t sop = wf_store_op_for_type(plain_ty, &ssz);
                    wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_ok));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
                    if (dst_reg != WF_REG_RAX)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                    }
                    result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
                }
            }
            else if (wf_ty_is_bool(plain_ty) && kind == WF_C11_FETCH_NAND)
            {
                // For _Atomic _Bool, ~((uint8_t)(old & (_Bool)val)) is 0xfe or 0xff, which as _Bool is always canonical 1.
                if (wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], plain_target, "incompatible value type for atomic builtin"))
                {
                    (void)wf_named_atomic_eval_slot_cold(eng, args_s[1], args_e[1], plain_ty, arg_live, false);
                }
                if (!eng->failed &&
                    wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], wf_type_int(WF_RANK_INT, false),
                                                      "incompatible memory order type for atomic builtin"))
                {
                    (void)wf_named_atomic_const_or_eval_cold(eng, args_s[2], args_e[2], wf_ty_scalar(2u, false), arg_live, NULL);
                }
                if (!eng->failed)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
                    wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, 0u, WF_ATOMIC_XCHG);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, WF_REG_RAX, 0u, WF_CC_NE, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    if (dst_reg != WF_REG_RAX)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                    }
                    result = wf_val_pack(dst_reg, 0u, plain_ty, 0);
                }
            }
            else
            {
                // exchange or fetch_{add,sub,or,xor,and,nand} on aligned 1/2/4/8-byte scalar or pointer.
                const uint32_t sz = wf_ty_size_log2(plain_ty);
                const uint32_t rsz = sz < 2u ? 2u : sz;
                const bool is_ptr_step = wf_ty_is_atomic_pointer(atomic_ty) && (kind == WF_C11_FETCH_ADD || kind == WF_C11_FETCH_SUB);
                const uint32_t op_ty = is_ptr_step ? wf_ty_scalar(3u, false) : plain_ty;
                const WfType want = is_ptr_step ? wf_type_of_word(op_ty) : plain_target;
                const char* const vmsg = is_ptr_step ? "atomic pointer fetch delta requires an arithmetic type"
                                                     : "incompatible value type for atomic builtin";
                int32_t vslot = 0;
                if (wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], want, vmsg))
                {
                    WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
                    if (!eng->failed)
                    {
                        if (wf_ty_unatomic(eng, wf_ty_strip_bitfield(wf_val_type(vv))) != op_ty)
                        {
                            vv = wf_emit_cast_cold(eng, vv, op_ty, WF_REG_RAX);
                        }
                        wf_emit_load_lval(eng, vv, WF_REG_RAX);
                        eng->fn_next_slot -= 8;
                        vslot = eng->fn_next_slot;
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
                    }
                }
                if (!eng->failed &&
                    wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], wf_type_int(WF_RANK_INT, false),
                                                      "incompatible memory order type for atomic builtin"))
                {
                    (void)wf_named_atomic_const_or_eval_cold(eng, args_s[2], args_e[2], wf_ty_scalar(2u, false), arg_live, NULL);
                }
                if (!eng->failed)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, vslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                    if (kind == WF_C11_EXCHANGE)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, sz, WF_ATOMIC_XCHG);
                    }
                    else if ((kind == WF_C11_FETCH_ADD || kind == WF_C11_FETCH_SUB) && !wf_ty_is_bool(plain_ty))
                    {
                        if (is_ptr_step)
                        {
                            const uint32_t step = wf_type_pointee_size(eng, plain_ty);
                            if (step == 0u && wf_vla_step_slot_cold(eng, plain_ty) != 0)
                            {
                                wf_fail_cold(eng, "an atomic pointer to an array of variable length is not supported");
                            }
                            else if (step != 1u)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_IMUL_RI, 3u, WF_REG_R10, 0u, 0u, 0u, (int32_t)step));
                            }
                        }
                        if (kind == WF_C11_FETCH_SUB)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NEG_R, rsz, WF_REG_R10, 0u, 0u, 0u, 0));
                        }
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RAX, sz, WF_ATOMIC_LOCK_XADD);
                    }
                    else
                    {
                        // Bitwise fetch_{or,xor,and,nand} and canonical _Bool fetch_{add,sub} (old | v, old ^ v).
                        uint32_t lsz = 2u;
                        const uint32_t lop = wf_load_op_for_type(plain_ty, &lsz);
                        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
                        const uint32_t lbl_retry = eng->label_count++;
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_retry));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RCX, WF_REG_RAX, 0u, 0u, 0));
                        const uint32_t alu = (kind == WF_C11_FETCH_OR || kind == WF_C11_FETCH_ADD) ? WF_MOP_OR_RR
                                             : ((kind == WF_C11_FETCH_XOR || kind == WF_C11_FETCH_SUB) ? WF_MOP_XOR_RR : WF_MOP_AND_RR);
                        wf_emit_mop_fast(eng, wf_mop_pack(alu, rsz, WF_REG_RCX, WF_REG_R10, 0u, 0u, 0));
                        if (kind == WF_C11_FETCH_NAND)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, rsz, WF_REG_RCX, 0u, 0u, 0u, 0));
                        }
                        wf_emit_lock_mem_reg_cold(eng, WF_REG_R11, WF_REG_RCX, sz, WF_ATOMIC_LOCK_CMPXCHG);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_retry));
                    }
                    if (sz == 0u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack((plain_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR,
                                                          2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    }
                    else if (sz == 1u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack((plain_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR,
                                                          2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    }
                    if (dst_reg != WF_REG_RAX)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, dst_reg, WF_REG_RAX, 0u, 0u, 0));
                    }
                    result = wf_val_pack(dst_reg, 0u, plain_ty, 0);
                }
            }
        }
        if (save_mask != 0u)
        {
            wf_call_restore_regs_cold(eng, save_mask);
        }
    }
    return result;
}
