// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The atomic builtins of floating objects (#4252: c_builtin_atomic_rmw_helpers_test.c's oracle, in main_unit_backend.c):
// __atomic_exchange_n of a float or a double, and __atomic_fetch_fmaximum, _fmaximum_num, _fminimum and _fminimum_num of
// a float, a double, a _Float16 and a __bf16. Included by c_tape_cc.c after c_tape_vector.c, whose encoder it takes.
//
// Each is a lock cmpxchg loop of the object's bits (tape_cc_atomic_float), the new value made as clang 23's lowering
// makes it, bit for bit (its x86 code for llvm.maximum, .minimum, .maximumnum and .minimumnum, with x the old value and
// y the operand):
//   maximum        maxss(x, y), its sign bit cleared where x's is clear (and with x | 0x7fffffff); x where x is a NaN
//   minimum        minss(x, y), its sign bit set where x's is set (or with x & 0x80000000); x where x is a NaN
//   maximum_num    as maximum, but y where x is a NaN, then x where y is one
//   minimum_num    as minimum, the same
// maxss and minss give y where either is a NaN or they are equal, so the result is one operand's bits, its sign
// perhaps changed: no NaN is quieted. A double's is the same in 64 bits. A _Float16's with AVX512-FP16 is the same in
// its 16 bits (vmaxsh, vminsh); without it, its float's (vcvtph2ps of each, vcvtps2ph with the rounding of MXCSR back),
// which F16C gives, and which quiets a signaling NaN; a
// __bf16's is its float's as AVX512-BF16 rounds it (vcvtneps2bf16, which quiets a signaling NaN and flushes a
// subnormal to zero), the old value and the operand each rounded so before (clang's soft promotion converts each
// back and forth). Its loop compares the bits it loaded, where clang's compares the old value so converted, and so
// loops forever on a signaling NaN or a subnormal: the oracle has neither as an old value. Another target (a _Float16
// without F16C, a __bf16 without AVX512-BF16 and VL) leaves.

#ifndef BUSTER_C_TAPE_ATOMIC_FLOAT_C
#define BUSTER_C_TAPE_ATOMIC_FLOAT_C

// vcvtph2ps xmm, xmm (VEX.128.66.0F38.W0 13); vcvtps2ph xmm, xmm, 4 (VEX.128.66.0F3A.W0 1D, the source in ModRM.reg);
// vcvtneps2bf16 xmm, xmm (EVEX.128.F3.0F38.W0 72): in TAPE_V_OP's terms.
#define BUSTER_TAPE_VCVTPH2PS TAPE_V_OP(2, 1, 0, 0x13)
#define BUSTER_TAPE_VCVTPS2PH TAPE_V_OP(3, 1, 0, 0x1d)
#define BUSTER_TAPE_VCVTNEPS2BF16 TAPE_V_OP(2, 2, 0, 0x72)

// A 16-bit floating value's bits in `gp` (low 16, the rest zero) made its float in `xmm`, as clang's conversion makes it:
// a _Float16's by vcvtph2ps; a __bf16's rounded by vcvtneps2bf16 first, and `gp` left as that float's bits.
static void tape_atomic_half_to_float(TapeCC* cc, bool bf16, uint32_t gp, uint32_t xmm)
{
    tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66, xmm, gp);
    if (bf16)
    {
        // shl gp, 16; movd xmm, gp; vcvtneps2bf16 xmm, xmm; movd gp, xmm; shl gp, 16; movd xmm, gp.
        tape_x_rr(cc, 0xc1, 4u, gp);
        tape_x_imm8(cc, 16);
        tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66, xmm, gp);
        tape_v_emit(cc, BUSTER_TAPE_VCVTNEPS2BF16, TAPE_V_EVEX, 16, xmm, 0, xmm, 0, false, TAPE_V_NO_IMM);
        tape_x_rr(cc, 0x7e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66, xmm, gp);
        tape_x_rr(cc, 0xc1, 4u, gp);
        tape_x_imm8(cc, 16);
        tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66, xmm, gp);
    }
    else
    {
        tape_v_emit(cc, BUSTER_TAPE_VCVTPH2PS, TAPE_V_VEX, 16, xmm, 0, xmm, 0, false, TAPE_V_NO_IMM);
    }
}

// `v`'s bits in a general register of its own (a 16-bit one's zero-extended): its class's load, or a float's movd.
static uint32_t tape_atomic_float_bits(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    uint32_t reg = 0;
    if (cls == TAPE_CLASS_HALF)
    {
        tape_cc_to_reg(cc, v, TAPE_CLASS_HALF);
        reg = v->reg;
    }
    else
    {
        tape_cc_to_xmm(cc, v, cls);
        reg = tape_cc_gp_alloc(cc);
        tape_x_rr(cc, 0x7e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | (cls == TAPE_CLASS_F64 ? BUSTER_TAPE_X_W : 0u), v->reg, reg);
        cc->xmm_free |= 1u << v->reg;
    }
    return reg;
}

// The loop: `object` the object (made ready), of class `cls` (F32, F64 or HALF, `bf16` a __bf16's) and type `type`,
// `value` the operand of its type, `native` a _Float16's with AVX512-FP16 (clang's vmaxsh and vminsh: the same model in
// half precision, which picks one operand by its order, as ucomiss of the two converted exactly picks it, with the
// 16-bit masks; nothing converted back). Its result, the old value, is a temporary of the frame of the object's type.
static TapeValue tape_cc_atomic_float_loop(TapeCC* cc, TapeAtomicFloat op, uint32_t cls, bool bf16, bool native, uint32_t type, TapeValue* object, TapeValue* value)
{
    const bool half = cls == TAPE_CLASS_HALF;
    const bool wide = cls == TAPE_CLASS_F64;
    const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
    const uint32_t movd_to_xmm = 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | w;
    const uint32_t movd_to_gp = 0x7e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | w;
    const bool maximum = op == TAPE_ATOMIC_FLOAT_MAXIMUM || op == TAPE_ATOMIC_FLOAT_MAXIMUM_NUM;
    const bool number = op == TAPE_ATOMIC_FLOAT_MAXIMUM_NUM || op == TAPE_ATOMIC_FLOAT_MINIMUM_NUM;
    // rax first: the registers below are numbers no eviction updates.
    tape_cc_gp_evict(cc, TAPE_RAX);
    tape_cc_gp_take(cc, TAPE_RAX);
    // The operand: its bits (y), and a 16-bit one's float (its bits too, converted as the old value will be).
    const uint32_t y_bits = tape_atomic_float_bits(cc, value, cls);
    const uint32_t y = tape_cc_xmm_alloc(cc);
    if (half)
    {
        tape_atomic_half_to_float(cc, bf16, y_bits, y);
        if (!native)
        {
            tape_x_rr(cc, 0x7e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66, y, y_bits);
        }
    }
    else
    {
        tape_x_rr(cc, movd_to_xmm, y, y_bits);
    }
    const uint32_t x = tape_cc_xmm_alloc(cc);
    const uint32_t t = tape_cc_xmm_alloc(cc);
    const uint32_t x_bits = tape_cc_gp_alloc(cc);
    const uint32_t mask = tape_cc_gp_alloc(cc);
    const uint32_t limit = tape_cc_gp_alloc(cc);
    tape_cc_ready(cc, object);
    // rax = the old bits (movzx for 16 bits).
    tape_x_rm(cc, half ? (0xb7 | BUSTER_TAPE_X_0F) : (0x8b | w), TAPE_RAX, object, 0);
    const uint32_t top = tape_cc_here(cc);
    if (half)
    {
        // (A failed cmpxchg leaves eax's high half as it was.)
        tape_x_rr(cc, 0xb7 | BUSTER_TAPE_X_0F, TAPE_RAX, TAPE_RAX);
    }
    if (op == TAPE_ATOMIC_FLOAT_EXCHANGE)
    {
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, y_bits);
    }
    else
    {
        // x and its bits: the old value's float.
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, x_bits, TAPE_RAX);
        if (half)
        {
            tape_atomic_half_to_float(cc, bf16, x_bits, x);
            if (!native)
            {
                tape_x_rr(cc, 0x7e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66, x, x_bits);
            }
        }
        else
        {
            tape_x_rr(cc, movd_to_xmm, x, x_bits);
        }
        if (native)
        {
            // r11 = y; ucomiss x, y (a minimum's y, x); cmova r11, x: x where it is ordered above (below) y.
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, y_bits);
            tape_x_rr(cc, 0x2e | BUSTER_TAPE_X_0F, maximum ? x : y, maximum ? y : x);
            tape_x_rr(cc, 0x47 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_R11, x_bits);
        }
        else
        {
            // t = maxss or minss (sd) of x and y; r11 its bits.
            const uint32_t prefix = half || !wide ? BUSTER_TAPE_X_F3 : BUSTER_TAPE_X_F2;
            tape_x_rr(cc, 0x28 | BUSTER_TAPE_X_0F, t, x);
            tape_x_rr(cc, (maximum ? 0x5fu : 0x5du) | BUSTER_TAPE_X_0F | prefix, t, y);
            tape_x_rr(cc, movd_to_gp, t, TAPE_R11);
        }
        // The sign: maximum's r11 &= x | ~sign; minimum's r11 |= x & sign. (The format's masks: a half's in its 16 bits.)
        const int64_t magnitude = wide ? INT64_MAX : native ? 0x7fff : INT32_MAX;
        const int64_t sign = wide ? INT64_MIN : native ? 0x8000 : (int64_t)UINT32_C(0x80000000);
        tape_x_mov_ri(cc, mask, maximum ? magnitude : sign, wide);
        tape_x_rr(cc, (maximum ? 0x0bu : 0x23u) | w, mask, x_bits);
        tape_x_rr(cc, (maximum ? 0x23u : 0x0bu) | w, TAPE_R11, mask);
        // NaN tests: (bits & ~sign) above an infinity's. limit = the infinity's bits.
        tape_x_mov_ri(cc, limit, wide ? INT64_C(0x7ff0000000000000) : native ? 0x7c00 : INT64_C(0x7f800000), wide);
        for (uint32_t k = 0; k < (number ? 2u : 1u); k += 1)
        {
            // k 0: x a NaN gives x (y for a _num); k 1: y a NaN gives x.
            tape_x_mov_ri(cc, mask, magnitude, wide);
            tape_x_rr(cc, 0x23 | w, mask, k == 0 ? x_bits : y_bits);
            tape_x_rr(cc, 0x3b | w, mask, limit);
            // cmova r11, (number && k == 0 ? y : x)
            tape_x_rr(cc, 0x47 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, TAPE_R11, number && k == 0 ? y_bits : x_bits);
        }
        if (half && !native)
        {
            // The float back to 16 bits: vcvtps2ph (MXCSR's rounding) or vcvtneps2bf16.
            tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66, t, TAPE_R11);
            if (bf16)
            {
                tape_v_emit(cc, BUSTER_TAPE_VCVTNEPS2BF16, TAPE_V_EVEX, 16, t, 0, t, 0, false, TAPE_V_NO_IMM);
            }
            else
            {
                tape_v_emit(cc, BUSTER_TAPE_VCVTPS2PH, TAPE_V_VEX, 16, t, 0, t, 0, false, 4);
            }
            tape_x_rr(cc, 0x7e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66, t, TAPE_R11);
        }
    }
    // lock cmpxchg [object], r11 at the object's width; again where it failed.
    tape_x_byte(cc, 0xf0);
    tape_x_rm(cc, (0xb1 | BUSTER_TAPE_X_0F) | (half ? BUSTER_TAPE_X_66 : w), TAPE_R11, object, 0);
    tape_cc_patch_chain(cc, tape_cc_jump_if(cc, TAPE_CC_NE, 0), top);
    // The old value to a temporary of the object's type.
    const int32_t slot = tape_cc_temp_slot(cc, half ? 2 : (wide ? 8 : 4), half ? 2 : (wide ? 8 : 4));
    tape_x_rb(cc, half ? (0x89 | BUSTER_TAPE_X_66) : (0x89 | w), TAPE_RAX, TAPE_RBP, slot);
    cc->gp_free |= (1u << TAPE_RAX) | (1u << y_bits) | (1u << x_bits) | (1u << mask) | (1u << limit);
    cc->xmm_free |= (1u << x) | (1u << y) | (1u << t);
    tape_cc_release(cc, object);
    object->kind = TAPE_VALUE_VOID;
    value->kind = TAPE_VALUE_VOID;
    return (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
}

// A floating object's atomic builtin, `args` its object's pointer, its operand and its order: the object a float, a
// double or (but for an exchange) a 16-bit one, not const; the operand converted to its type (a 16-bit one's must be
// of it); the target's features those whose code clang's is.
static __attribute__((noinline, cold)) TapeValue tape_cc_atomic_float(TapeCC* cc, TapeAtomicFloat op, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const uint32_t pointee = argc == 3u && tape_cc_decay(cc, args) == TAPE_CLASS_PTR ? tape_cc_pointee(cc, args->type) : BUSTER_TAPE_T_VOID;
    const uint32_t cls = tape_cc_class(cc, pointee);
    const uint32_t type = tape_cc_unqualified(pointee);
    const bool bf16 = cls == TAPE_CLASS_HALF && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].bit_width & BUSTER_TAPE_HALF_BF16) != 0;
    if ((cc->function_features & BUSTER_C_TAPE_FEATURE_READ) == 0)
    {
        cc->function_features = tape_cc_target_unit(cc);
    }
    const uint32_t features = cc->function_features;
    // (A _Float16's needs F16C, which AVX512-FP16's targets have too; that one's code is native.)
    const bool half_target = !bf16 ? (features & BUSTER_C_TAPE_FEATURE_F16C) != 0
                                   : (features & (BUSTER_C_TAPE_FEATURE_AVX512BF16 | BUSTER_C_TAPE_FEATURE_AVX512VL)) == (BUSTER_C_TAPE_FEATURE_AVX512BF16 | BUSTER_C_TAPE_FEATURE_AVX512VL);
    const bool native = cls == TAPE_CLASS_HALF && !bf16 && (features & BUSTER_C_TAPE_FEATURE_AVX512FP16) != 0;
    if (argc != 3u || !tape_cc_atomic_orders(cc, args + 2, 1u, BUSTER_TAPE_ORDER_RMW) || !(cls == TAPE_CLASS_F32 || cls == TAPE_CLASS_F64 || cls == TAPE_CLASS_HALF) ||
        (cls == TAPE_CLASS_HALF && op == TAPE_ATOMIC_FLOAT_EXCHANGE) || (tape_cc_own_qualifiers(pointee) & BUSTER_TAPE_QUALIFIER_CONST) != 0)
    {
        tape_cc_bail(cc, "an atomic builtin of a floating object the path doesn't make");
    }
    else if (cls == TAPE_CLASS_HALF && !half_target)
    {
        tape_cc_bail(cc, "a 16-bit floating object's atomic min or max on a target whose code the path doesn't make (AVX512-FP16, or no AVX512-BF16)");
    }
    else
    {
        const uint32_t value_class = tape_cc_decay(cc, args + 1);
        if (cls == TAPE_CLASS_HALF ? (value_class != TAPE_CLASS_HALF || tape_cc_unqualified(args[1].type) != type) : !tape_class_in(value_class, BUSTER_TAPE_CLASSES_ARITHMETIC))
        {
            tape_cc_bail(cc, "an atomic builtin of a floating object whose operand isn't of a type the path converts");
        }
        else
        {
            if (cls != TAPE_CLASS_HALF && BUSTER_TAPE_TYPES_DIFFER(args[1].type, type))
            {
                tape_cc_convert(cc, args + 1, value_class, type);
            }
            tape_cc_deref(cc, args, false);
            tape_cc_atomic_operand(cc, args - 1, cls == TAPE_CLASS_HALF ? 2u : tape_class_sizes[cls]);
            result = tape_cc_atomic_float_loop(cc, op, cls, bf16, native, type, args, args + 1);
        }
    }
    return result;
}

#endif
