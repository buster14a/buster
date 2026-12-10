// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The atomic builtins c_tape_expr.c's own handlers don't make (#4252: c_builtin_atomic_rmw_helpers_test.c's oracle, in
// main_unit_backend.c): the __sync_* family, which is the __atomic_* operations at sequential consistency, and
// __atomic_fetch_nand, _nand_fetch, _fetch_uinc, _fetch_udec, _test_and_set and _clear. Included by c_tape_expr.c after
// its handlers; bound late, by their CBuiltinId (c_tape_builtins.c's tape_builtin_late_taken).
//
// A read-modify-write is one lock cmpxchg loop (tape_cc_atomic_loop), whatever the operation: x86 orders every locked
// instruction as sequential consistency asks, so each memory order's code is the same. A compare-and-swap is one lock
// cmpxchg, a release's store a mov, a test-and-set an xchg of a byte.

#ifndef BUSTER_C_TAPE_ATOMIC_C
#define BUSTER_C_TAPE_ATOMIC_C

// The operations of tape_cc_atomic_loop: the new value made from the old one (rax) and the operand (a register).
typedef enum TapeAtomicOp
{
    TAPE_ATOMIC_ADD,
    TAPE_ATOMIC_SUB,
    TAPE_ATOMIC_OR,
    TAPE_ATOMIC_AND,
    TAPE_ATOMIC_XOR,
    TAPE_ATOMIC_NAND,
    TAPE_ATOMIC_EXCHANGE,
    TAPE_ATOMIC_MIN,
    TAPE_ATOMIC_MAX,
    TAPE_ATOMIC_UINC,          // the old value plus 1, or 0 where it is at least the operand (unsigned)
    TAPE_ATOMIC_UDEC,          // the old value minus 1, or the operand where the old one is 0 or above it (unsigned)
} TapeAtomicOp;

// The floating operations of tape_cc_atomic_float.
typedef enum TapeAtomicFloat
{
    TAPE_ATOMIC_FLOAT_EXCHANGE,
    TAPE_ATOMIC_FLOAT_MAXIMUM,
    TAPE_ATOMIC_FLOAT_MAXIMUM_NUM,
    TAPE_ATOMIC_FLOAT_MINIMUM,
    TAPE_ATOMIC_FLOAT_MINIMUM_NUM,
} TapeAtomicFloat;

// A floating object's atomic builtin (c_tape_atomic_float.c, included after c_tape_vector.c, whose encoder it takes).
static TapeValue tape_cc_atomic_float(TapeCC* cc, TapeAtomicFloat op, TapeValue* args, uint32_t argc);

// A read-modify-write of the integer object `object` (a memory operand of class `cls`, made ready) with the operand
// `value`: rax the old value, r11 the new one made from it, exchanged where the object still holds the old (rax takes
// what it holds where it doesn't, and the loop goes again). An object narrower than 4 bytes is read at its width and
// extended to 32 bits at the loop's top, signed for a signed min or max and else zero-extended, the operand by the
// same rule, so that a comparison of the extended values is the object's; cmpxchg compares and writes its width
// alone. The result, the old value or the new one, is the object's type's, in the operand's register.
static TapeValue tape_cc_atomic_loop(TapeCC* cc, TapeAtomicOp op, uint32_t cls, TapeValue* object, TapeValue* value, bool new_value)
{
    const uint32_t size = tape_class_sizes[cls];
    const uint32_t w = size == 8u ? BUSTER_TAPE_X_W : 0u;
    const uint32_t type = tape_cc_unqualified(object->type);
    const bool extend_signed = (op == TAPE_ATOMIC_MIN || op == TAPE_ATOMIC_MAX) && tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
    const uint32_t value_class = tape_cc_decay(cc, value);
    // The operand: the object's type (as clang converts it), extended in a register.
    if (value_class != cls || BUSTER_TAPE_TYPES_DIFFER(value->type, type))
    {
        tape_cc_convert(cc, value, value_class, type);
    }
    tape_cc_gp_evict(cc, TAPE_RAX);
    tape_cc_gp_take(cc, TAPE_RAX);
    tape_cc_arith_reg(cc, value, cls, size == 8u ? (extend_signed ? TAPE_CLASS_I64 : TAPE_CLASS_U64) : (extend_signed ? TAPE_CLASS_I32 : TAPE_CLASS_U32));
    const uint32_t operand = value->reg;
    if (size < 4u)
    {
        // The operand's extension at the object's width, by the loop's rule (its class's own may be the other).
        const uint32_t extend = (extend_signed ? (size == 1u ? 0xbeu : 0xbfu) : (size == 1u ? 0xb6u : 0xb7u)) | BUSTER_TAPE_X_0F;
        tape_x_rr(cc, extend | (size == 1u ? BUSTER_TAPE_X_BYTE_RM : 0u), operand, operand);
    }
    tape_cc_ready(cc, object);
    tape_x_rm(cc, tape_cc_atomic_size(cls, 0x8bu), TAPE_RAX, object, 0);
    const uint32_t top = tape_cc_here(cc);
    if (size < 4u)
    {
        const uint32_t extend = (extend_signed ? (size == 1u ? 0xbeu : 0xbfu) : (size == 1u ? 0xb6u : 0xb7u)) | BUSTER_TAPE_X_0F;
        tape_x_rr(cc, extend | (size == 1u ? BUSTER_TAPE_X_BYTE_RM : 0u), TAPE_RAX, TAPE_RAX);
    }
    tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RAX);
    switch (op)
    {
        case TAPE_ATOMIC_ADD: tape_x_rr(cc, 0x03 | w, TAPE_R11, operand); break;
        case TAPE_ATOMIC_SUB: tape_x_rr(cc, 0x2b | w, TAPE_R11, operand); break;
        case TAPE_ATOMIC_OR: tape_x_rr(cc, 0x0b | w, TAPE_R11, operand); break;
        case TAPE_ATOMIC_AND: tape_x_rr(cc, 0x23 | w, TAPE_R11, operand); break;
        case TAPE_ATOMIC_XOR: tape_x_rr(cc, 0x33 | w, TAPE_R11, operand); break;
        case TAPE_ATOMIC_NAND:
            tape_x_rr(cc, 0x23 | w, TAPE_R11, operand);
            tape_x_rr(cc, 0xf7 | w, 2u, TAPE_R11);
            break;
        case TAPE_ATOMIC_EXCHANGE: tape_x_rr(cc, 0x8b | w, TAPE_R11, operand); break;
        case TAPE_ATOMIC_MIN:
        case TAPE_ATOMIC_MAX:
        {
            // cmp r11, operand; cmov to the operand where it is the smaller (min) or the larger (max).
            const bool is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
            const uint32_t condition = op == TAPE_ATOMIC_MAX ? (is_signed ? 0x4cu : 0x42u) : (is_signed ? 0x4fu : 0x47u);
            tape_x_rr(cc, 0x3b | w, TAPE_R11, operand);
            tape_x_rr(cc, condition | BUSTER_TAPE_X_0F | w, TAPE_R11, operand);
            break;
        }
        case TAPE_ATOMIC_UINC:
        {
            // r11 = old + 1; where old >= operand (unsigned), 0.
            tape_x_alu_ri(cc, TAPE_ALU_ADD, TAPE_R11, 1, w != 0);
            tape_x_rr(cc, 0x3b | w, TAPE_RAX, operand);
            const uint32_t below = tape_cc_jump_if(cc, TAPE_CC_B, 0);
            tape_x_rr(cc, 0x31, TAPE_R11, TAPE_R11);
            tape_cc_patch_chain(cc, below, tape_cc_here(cc));
            break;
        }
        case TAPE_ATOMIC_UDEC:
        {
            // r11 = old - 1; where old is 0 or above the operand (unsigned), the operand.
            tape_x_alu_ri(cc, TAPE_ALU_SUB, TAPE_R11, 1, w != 0);
            tape_x_rr(cc, 0x85 | w, TAPE_RAX, TAPE_RAX);
            const uint32_t zero = tape_cc_jump_if(cc, TAPE_CC_E, 0);
            tape_x_rr(cc, 0x3b | w, TAPE_RAX, operand);
            const uint32_t kept = tape_cc_jump_if(cc, TAPE_CC_BE, 0);
            tape_cc_patch_chain(cc, zero, tape_cc_here(cc));
            tape_x_rr(cc, 0x8b | w, TAPE_R11, operand);
            tape_cc_patch_chain(cc, kept, tape_cc_here(cc));
            break;
        }
    }
    tape_x_byte(cc, 0xf0);
    tape_x_rm(cc, tape_cc_atomic_size(cls, 0xb1u | BUSTER_TAPE_X_0F), TAPE_R11, object, 0);
    tape_cc_patch_chain(cc, tape_cc_jump_if(cc, TAPE_CC_NE, 0), top);
    tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, operand, new_value ? TAPE_R11 : TAPE_RAX);
    cc->gp_free |= 1u << TAPE_RAX;
    tape_cc_release(cc, object);
    TapeValue result = { .type = type, .kind = TAPE_VALUE_REG, .reg = (uint8_t)operand };
    if (size < 4u)
    {
        tape_cc_convert(cc, &result, TAPE_CLASS_U32, type);
    }
    object->kind = TAPE_VALUE_VOID;
    value->kind = TAPE_VALUE_VOID;
    return result;
}

// __sync_bool_compare_and_swap and __sync_val_compare_and_swap (`value_result`): the expected value and the new one
// converted to the object's type, one lock cmpxchg; the result its ZF, or the value the object held (rax).
static TapeValue tape_cc_atomic_compare_swap(TapeCC* cc, uint32_t cls, TapeValue* args, bool value_result)
{
    const uint32_t size = tape_class_sizes[cls];
    const uint32_t type = tape_cc_unqualified(args->type);
    TapeValue result = { .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_IMM };
    for (uint32_t i = 1; i < 3u; i += 1)
    {
        const uint32_t from = tape_cc_decay(cc, args + i);
        if (from != cls || BUSTER_TAPE_TYPES_DIFFER(args[i].type, type))
        {
            tape_cc_convert(cc, args + i, from, type);
        }
    }
    tape_cc_gp_evict(cc, TAPE_RAX);
    tape_cc_gp_take(cc, TAPE_RAX);
    tape_cc_load_into(cc, args + 1, cls, size == 8u ? TAPE_CLASS_U64 : TAPE_CLASS_U32, TAPE_RAX);
    tape_cc_arith_reg(cc, args + 2, cls, size == 8u ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
    const uint32_t desired = args[2].reg;
    tape_cc_ready(cc, args);
    tape_x_byte(cc, 0xf0);
    tape_x_rm(cc, tape_cc_atomic_size(cls, 0xb1u | BUSTER_TAPE_X_0F), desired, args, 0);
    if (value_result)
    {
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, desired, TAPE_RAX);
        result = (TapeValue){ .type = type, .kind = TAPE_VALUE_REG, .reg = (uint8_t)desired };
        if (size < 4u)
        {
            tape_cc_convert(cc, &result, TAPE_CLASS_U32, type);
        }
    }
    else
    {
        // sete; movzx.
        tape_x_rr(cc, 0x94 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, 0, desired);
        tape_x_rr(cc, 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, desired, desired);
        result = (TapeValue){ .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_REG, .reg = (uint8_t)desired };
    }
    cc->gp_free |= 1u << TAPE_RAX;
    tape_cc_release(cc, args);
    args[0].kind = TAPE_VALUE_VOID;
    args[1].kind = TAPE_VALUE_VOID;
    args[2].kind = TAPE_VALUE_VOID;
    return result;
}

// __atomic_test_and_set and __atomic_clear (`clear`): the byte at a pointer to any object (not a const one: clang's
// error), whatever its type. A test-and-set exchanges 1 into it, its result whether the byte was nonzero; a clear stores
// 0, then mfence at sequential consistency (`seq_cst`, which a runtime order is).
static TapeValue tape_cc_atomic_flag(TapeCC* cc, TapeValue* args, bool clear, bool seq_cst)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    if (tape_cc_decay(cc, args) != TAPE_CLASS_PTR || (tape_cc_own_qualifiers(tape_cc_pointee(cc, args->type)) & BUSTER_TAPE_QUALIFIER_CONST) != 0)
    {
        tape_cc_bail(cc, "an atomic flag's builtin of something that isn't a pointer to a non-const object");
    }
    else
    {
        tape_cc_to_reg(cc, args, TAPE_CLASS_PTR);
        const uint32_t pointer = args->reg;
        if (clear)
        {
            // mov byte [p], 0
            tape_x_rb(cc, 0xc6, 0, pointer, 0);
            tape_x_imm8(cc, 0);
            if (seq_cst)
            {
                tape_x_byte(cc, 0x0f);
                tape_x_byte(cc, 0xae);
                tape_x_byte(cc, 0xf0);
            }
        }
        else
        {
            // mov r, 1; xchg [p], r8; test r8, r8; setne r8; movzx r, r8.
            const uint32_t reg = tape_cc_gp_alloc(cc);
            tape_x_mov_ri(cc, reg, 1, false);
            tape_x_rb(cc, 0x86 | BUSTER_TAPE_X_BYTE, reg, pointer, 0);
            tape_x_rr(cc, 0x84 | BUSTER_TAPE_X_BYTE | BUSTER_TAPE_X_BYTE_RM, reg, reg);
            tape_x_rr(cc, 0x95 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, 0, reg);
            tape_x_rr(cc, 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, reg, reg);
            result = (TapeValue){ .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
        }
        cc->gp_free |= 1u << pointer;
        args[0].kind = TAPE_VALUE_VOID;
    }
    return result;
}

// The builtins above, by their CBuiltinId: each one's arguments counted, its object an integer's (not a pointer's or a
// _Bool's: tape_cc_atomic_object), its order checked (tape_cc_atomic_orders) where it has one.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_atomic(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    // The __sync read-modify-writes, by their order in the catalog: fetch_and_add to fetch_and_nand, add_and_fetch to
    // nand_and_fetch.
    static const uint8_t sync_ops[6] = { TAPE_ATOMIC_ADD, TAPE_ATOMIC_SUB, TAPE_ATOMIC_OR, TAPE_ATOMIC_AND, TAPE_ATOMIC_XOR, TAPE_ATOMIC_NAND };
    if (id >= CBUILTIN_SYNC_FETCH_AND_ADD && id <= CBUILTIN_SYNC_NAND_AND_FETCH)
    {
        const uint32_t cls = argc == 2u ? tape_cc_atomic_object(cc, args, false, true) : TAPE_CLASS_VOID;
        if (cls == TAPE_CLASS_VOID || !tape_class_in(tape_cc_decay(cc, args + 1), BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_bail(cc, "an atomic builtin the path doesn't make");
        }
        else
        {
            const uint32_t which = id - CBUILTIN_SYNC_FETCH_AND_ADD;
            result = tape_cc_atomic_loop(cc, (TapeAtomicOp)sync_ops[which % 6u], cls, args, args + 1, which >= 6u);
        }
    }
    else if (id == CBUILTIN_SYNC_LOCK_TEST_AND_SET || id == CBUILTIN_SYNC_SWAP)
    {
        const uint32_t cls = argc == 2u ? tape_cc_atomic_object(cc, args, false, false) : TAPE_CLASS_VOID;
        if (cls == TAPE_CLASS_VOID || !tape_class_in(tape_cc_decay(cc, args + 1), BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_bail(cc, "an atomic builtin the path doesn't make");
        }
        else
        {
            result = tape_cc_atomic_loop(cc, TAPE_ATOMIC_EXCHANGE, cls, args, args + 1, false);
        }
    }
    else if (id == CBUILTIN_SYNC_BOOL_COMPARE_AND_SWAP || id == CBUILTIN_SYNC_VAL_COMPARE_AND_SWAP)
    {
        const uint32_t cls = argc == 3u ? tape_cc_atomic_object(cc, args, false, false) : TAPE_CLASS_VOID;
        if (cls == TAPE_CLASS_VOID || !tape_class_in(tape_cc_decay(cc, args + 1), BUSTER_TAPE_CLASSES_INTEGER) ||
            !tape_class_in(tape_cc_decay(cc, args + 2), BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_bail(cc, "an atomic builtin the path doesn't make");
        }
        else
        {
            result = tape_cc_atomic_compare_swap(cc, cls, args, id == CBUILTIN_SYNC_VAL_COMPARE_AND_SWAP);
        }
    }
    else if (id == CBUILTIN_SYNC_LOCK_RELEASE)
    {
        // A release's store of 0: a mov.
        const uint32_t cls = argc == 1u ? tape_cc_atomic_object(cc, args, false, false) : TAPE_CLASS_VOID;
        if (cls != TAPE_CLASS_VOID)
        {
            TapeValue zero = { .type = tape_cc_unqualified(args->type), .kind = TAPE_VALUE_IMM, .imm = 0 };
            tape_cc_store(cc, args, &zero);
            args[0].kind = TAPE_VALUE_VOID;
        }
        else
        {
            tape_cc_bail(cc, "an atomic builtin the path doesn't make");
        }
    }
    else if (id == CBUILTIN_ATOMIC_FETCH_NAND || id == CBUILTIN_ATOMIC_NAND_FETCH || id == CBUILTIN_ATOMIC_FETCH_UINC || id == CBUILTIN_ATOMIC_FETCH_UDEC)
    {
        const bool unsigned_op = id == CBUILTIN_ATOMIC_FETCH_UINC || id == CBUILTIN_ATOMIC_FETCH_UDEC;
        const uint32_t cls = argc == 3u && tape_cc_atomic_orders(cc, args + 2, 1u, BUSTER_TAPE_ORDER_RMW) ? tape_cc_atomic_object(cc, args, false, true) : TAPE_CLASS_VOID;
        if (cls == TAPE_CLASS_VOID || !tape_class_in(tape_cc_decay(cc, args + 1), BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_bail(cc, "an atomic builtin the path doesn't make");
        }
        else
        {
            const TapeAtomicOp op = unsigned_op ? (id == CBUILTIN_ATOMIC_FETCH_UINC ? TAPE_ATOMIC_UINC : TAPE_ATOMIC_UDEC) : TAPE_ATOMIC_NAND;
            result = tape_cc_atomic_loop(cc, op, cls, args, args + 1, id == CBUILTIN_ATOMIC_NAND_FETCH);
        }
    }
    else if (id >= CBUILTIN_ATOMIC_FETCH_FMAXIMUM && id <= CBUILTIN_ATOMIC_FETCH_FMINIMUM_NUM)
    {
        // (The catalog's order: fmaximum, fmaximum_num, fminimum, fminimum_num.)
        result = tape_cc_atomic_float(cc, (TapeAtomicFloat)(TAPE_ATOMIC_FLOAT_MAXIMUM + (id - CBUILTIN_ATOMIC_FETCH_FMAXIMUM)), args, argc);
    }
    else if (id == CBUILTIN_ATOMIC_TEST_AND_SET || id == CBUILTIN_ATOMIC_CLEAR)
    {
        const bool clear = id == CBUILTIN_ATOMIC_CLEAR;
        const bool ordered = argc == 2u && tape_cc_atomic_orders(cc, args + 1, 1u, clear ? BUSTER_TAPE_ORDER_STORE : BUSTER_TAPE_ORDER_RMW);
        if (!ordered)
        {
            tape_cc_bail(cc, "an atomic builtin the path doesn't make");
        }
        else
        {
            result = tape_cc_atomic_flag(cc, args, clear, args[1].imm == 5);
        }
    }
    else
    {
        tape_cc_bail(cc, "an atomic builtin the path doesn't make");
    }
    return result;
}

#endif
