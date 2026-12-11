// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's floating _Complex types (#4596): float _Complex (8 bytes, align 4), double _Complex (16 bytes,
// align 8), and long double _Complex (32 bytes, align 16), as the System V AMD64 ABI lays out and passes them.
// Included by c_tape_values.c right after c_tape_f80.c.
//
// Layout:
//   tape_complex_real_class, tape_complex_common_class          component classes and usual arithmetic conversions
//   tape_cc_complex_to_flags                                    truth test (re != 0 || im != 0, true for NaN)
//   tape_cc_convert_complex, tape_cc_complex_store              conversions and stores (no call-graph cycle)
//   tape_cc_imaginary_literal                                   GNU's imaginary constants (1.0i, 1.0fi, 1.0Li)
//   tape_cc_complex_unary                                       unary +, -, ~ (conjugate)
//   tape_cc_complex_libcall, tape_cc_complex_binary             +, -, *, / (__mul*c3/__div*c3), ==, !=
//
// Every _Complex value lives in memory (LOCAL, GLOBAL, IND, or IND_SLOT); none lives in a register or as an IMM.
// Operations read the real (+0) and imaginary (+half) components, compute into a fresh frame temporary, and leave the
// x87 stack empty between operations (as c_tape_f80.c does).

#ifndef BUSTER_C_TAPE_COMPLEX_C
#define BUSTER_C_TAPE_COMPLEX_C

static inline uint32_t tape_complex_real_class(uint32_t cls)
{
    return cls == TAPE_CLASS_CF32 ? (uint32_t)TAPE_CLASS_F32 : (cls == TAPE_CLASS_CF64 ? (uint32_t)TAPE_CLASS_F64 : (uint32_t)TAPE_CLASS_F80);
}

static inline uint32_t tape_complex_real_type(uint32_t cls)
{
    return cls == TAPE_CLASS_CF32 ? BUSTER_TAPE_T_FLOAT : (cls == TAPE_CLASS_CF64 ? BUSTER_TAPE_T_DOUBLE : BUSTER_TAPE_T_LDOUBLE);
}

static inline uint32_t tape_complex_half_size(uint32_t cls)
{
    return cls == TAPE_CLASS_CF32 ? 4u : (cls == TAPE_CLASS_CF64 ? 8u : 16u);
}

static inline uint32_t tape_complex_common_class(uint32_t a, uint32_t b)
{
    return (a == TAPE_CLASS_CF80 || b == TAPE_CLASS_CF80 || a == TAPE_CLASS_F80 || b == TAPE_CLASS_F80) ? (uint32_t)TAPE_CLASS_CF80 :
           ((a == TAPE_CLASS_CF64 || b == TAPE_CLASS_CF64 || a == TAPE_CLASS_F64 || b == TAPE_CLASS_F64) ? (uint32_t)TAPE_CLASS_CF64 : (uint32_t)TAPE_CLASS_CF32);
}

// ---------------------------------------------------------------------------------------------------------------------
// Parts.

// __real__ and __imag__ (#4252: c_check_complex.c's folds, in main_unit_checker.c, main_unit_backend.c and
// c_checker_benchmark.c): of a complex value, its part, an object of the part's type at the value's place, the real
// part first and the imaginary half past it; an lvalue where the value is one (`__real__ z = x` stores the part), and
// no object where it isn't (a temporary's part is one too). The part has the complex type's qualifiers, as clang's
// does (c_checker_driver_test.c reads the parts of const locals): a const one's isn't assigned, a volatile one's is
// read and written as such. Of a value that isn't complex (clang's __real__ of a real value is the value, and its
// __imag__ a zero of its type), the path leaves.
static __attribute__((noinline, cold)) void tape_cc_complex_part(TapeCC* cc, TapeValue* v, bool imag)
{
    tape_cc_ready(cc, v);
    const uint32_t cls = tape_cc_class(cc, v->type);
    const bool complex = cls == TAPE_CLASS_CF32 || cls == TAPE_CLASS_CF64 || cls == TAPE_CLASS_CF80;
    if (!complex || ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) == 0 || v->kind == TAPE_VALUE_IND_SLOT)
    {
        tape_cc_bail(cc, "__real__ or __imag__ of a value that isn't a complex object");
    }
    else
    {
        // (A complex type is no pointer: its own qualifiers are the base's.)
        v->disp += imag ? (int32_t)tape_complex_half_size(cls) : 0;
        v->type = tape_complex_real_type(cls) | (v->type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS);
        v->flags &= (uint8_t)BUSTER_TAPE_VALUE_TEMPORARY;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Conditions.

// A complex value as the condition "it isn't zero": re != 0 || im != 0, true if either part is a NaN.
// Uses direct memory loads (never tape_cc_f80_push or tape_cc_convert_*) so the call graph stays acyclic.
static __attribute__((noinline, cold)) void tape_cc_complex_to_flags(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    tape_cc_ready(cc, v);
    if (((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) == 0)
    {
        tape_cc_bail(cc, "a complex value that isn't in memory");
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = BUSTER_TAPE_CC_FALSE;
        v->imm = 0;
        v->type = BUSTER_TAPE_T_INT;
    }
    else if (cls == TAPE_CLASS_CF80)
    {
        TapeValue im = *v;
        im.disp += 16;
        tape_x_x87(cc, 0xd9, 0xee);
        tape_x_rm(cc, 0xdb, 5, v, 0);
        tape_x_x87(cc, 0xdf, 0xe9);
        tape_x_x87(cc, 0xdd, 0xd8);
        uint32_t true_list = tape_cc_jump_if(cc, TAPE_CC_P, 0);
        true_list = tape_cc_jump_if(cc, TAPE_CC_NE, true_list);
        tape_x_x87(cc, 0xd9, 0xee);
        tape_x_rm(cc, 0xdb, 5, &im, 0);
        tape_cc_release(cc, v);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        tape_x_x87(cc, 0xdf, 0xe9);
        tape_x_x87(cc, 0xdd, 0xd8);
        true_list = tape_cc_jump_if(cc, TAPE_CC_P, true_list);
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = TAPE_CC_NE;
        v->index = 0;
        v->flags = 0;
        v->true_list = true_list;
        v->false_list = 0;
        v->type = BUSTER_TAPE_T_INT;
    }
    else
    {
        const uint32_t real_cls = tape_complex_real_class(cls);
        const uint32_t half = tape_complex_half_size(cls);
        const uint32_t load_op = tape_x_load_ops[real_cls];
        const uint32_t cmp_op = 0x2eu | BUSTER_TAPE_X_0F | (real_cls == TAPE_CLASS_F64 ? BUSTER_TAPE_X_66 : 0u);
        const uint32_t zero = tape_cc_xmm_alloc(cc);
        const uint32_t re = tape_cc_xmm_alloc(cc);
        const uint32_t im = tape_cc_xmm_alloc(cc);
        tape_cc_ready(cc, v);
        TapeValue im_mem = *v;
        im_mem.disp += (int32_t)half;
        tape_x_rr(cc, 0x57 | BUSTER_TAPE_X_0F, zero, zero);
        tape_x_rm(cc, load_op, re, v, 0);
        tape_x_rm(cc, load_op, im, &im_mem, 0);
        tape_cc_release(cc, v);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        tape_x_rr(cc, cmp_op, re, zero);
        uint32_t true_list = tape_cc_jump_if(cc, TAPE_CC_P, 0);
        true_list = tape_cc_jump_if(cc, TAPE_CC_NE, true_list);
        tape_x_rr(cc, cmp_op, im, zero);
        true_list = tape_cc_jump_if(cc, TAPE_CC_P, true_list);
        cc->xmm_free |= (1u << zero) | (1u << re) | (1u << im);
        v->kind = TAPE_VALUE_FLAGS;
        v->reg = TAPE_CC_NE;
        v->index = 0;
        v->flags = 0;
        v->true_list = true_list;
        v->false_list = 0;
        v->type = BUSTER_TAPE_T_INT;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Conversions and stores.

// Convert a single real component in `part` (class `from_real` in F32/F64/F80 or arithmetic) and store it into
// `[rbp + slot]` as `to_real` (F32/F64/F80). Consumes `part`. Never calls tape_cc_convert_wide or tape_cc_store_classes.
static void tape_cc_complex_store_part(TapeCC* cc, int32_t slot, TapeValue* part, uint32_t from_real, uint32_t to_real)
{
    if (to_real == TAPE_CLASS_F80)
    {
        tape_cc_f80_push(cc, part, from_real);
        tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot);
    }
    else
    {
        const uint32_t to_type = to_real == TAPE_CLASS_F32 ? BUSTER_TAPE_T_FLOAT : BUSTER_TAPE_T_DOUBLE;
        if (from_real != to_real)
        {
            if (from_real == TAPE_CLASS_F80)
            {
                tape_cc_convert_f80(cc, part, from_real, to_real, to_type);
            }
            else
            {
                (void)tape_cc_convert_narrow(cc, part, from_real, to_type);
            }
        }
        if (part->kind == TAPE_VALUE_IMM)
        {
            const TapeValue dst = { .type = to_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
            if (to_real == TAPE_CLASS_F32)
            {
                const float narrow = tape_imm_float(tape_cc_class(cc, part->type), part->imm);
                int32_t bits;
                memcpy(&bits, &narrow, 4);
                tape_x_mov_mi(cc, &dst, bits, 4);
            }
            else if (part->imm == (int64_t)(int32_t)part->imm)
            {
                tape_x_mov_mi(cc, &dst, (int32_t)part->imm, 8);
            }
            else
            {
                tape_x_mov_ri(cc, TAPE_R11, part->imm, true);
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, slot);
            }
        }
        else
        {
            tape_cc_to_xmm(cc, part, to_real);
            tape_x_rb(cc, tape_x_store_ops[to_real], part->reg, TAPE_RBP, slot);
            cc->xmm_free |= 1u << part->reg;
        }
    }
}

// Convert between complex and complex/real/arithmetic types. Called from tape_cc_convert_wide (never calls back into it).
static __attribute__((noinline, cold)) void tape_cc_convert_complex(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t to, uint32_t to_type)
{
    const uint32_t scalar_arith = BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80);
    const bool from_c = tape_class_in(from, BUSTER_TAPE_CLASSES_COMPLEX);
    const bool to_c = tape_class_in(to, BUSTER_TAPE_CLASSES_COMPLEX);
    if (from_c && to_c)
    {
        if (from == to)
        {
            v->type = to_type;
        }
        else
        {
            tape_cc_ready(cc, v);
            const uint32_t from_real = tape_complex_real_class(from);
            const uint32_t from_real_type = tape_complex_real_type(from);
            const uint32_t from_half = tape_complex_half_size(from);
            const uint32_t to_real = tape_complex_real_class(to);
            const uint32_t to_half = tape_complex_half_size(to);
            const uint32_t to_size = tape_class_sizes[to];
            const int32_t slot = tape_cc_temp_slot(cc, to_size, to_half);
            // Copy `v` into a stable local slot if it holds GP registers so storing the real part cannot release
            // the base register before the imaginary part is read.
            TapeValue src = *v;
            if (((BUSTER_TAPE_KINDS_GP >> src.kind) & 1u) != 0)
            {
                const uint32_t from_size = tape_class_sizes[from];
                const int32_t copy_slot = tape_cc_temp_slot(cc, from_size, from_half);
                TapeValue copy = { .type = v->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = copy_slot };
                tape_cc_copy_record(cc, &copy, v, from_size);
                tape_cc_release(cc, v);
                cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
                src = copy;
            }
            TapeValue re = src;
            re.type = from_real_type;
            TapeValue im = src;
            im.type = from_real_type;
            im.disp += (int32_t)from_half;
            tape_cc_complex_store_part(cc, slot, &re, from_real, to_real);
            tape_cc_complex_store_part(cc, slot + (int32_t)to_half, &im, from_real, to_real);
            *v = (TapeValue){ .type = to_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        }
    }
    else if (from_c && to == TAPE_CLASS_BOOL)
    {
        tape_cc_complex_to_flags(cc, v, from);
    }
    else if (from_c && tape_class_in(to, scalar_arith))
    {
        // C99 6.3.1.7p2: discard imaginary part, convert real part at offset +0.
        const uint32_t from_real = tape_complex_real_class(from);
        v->type = tape_complex_real_type(from);
        if (from_real == to)
        {
            v->type = to_type;
        }
        else if (from_real == TAPE_CLASS_F80 || to == TAPE_CLASS_F80)
        {
            tape_cc_convert_f80(cc, v, from_real, to, to_type);
        }
        else
        {
            (void)tape_cc_convert_narrow(cc, v, from_real, to_type);
        }
    }
    else if (to_c && tape_class_in(from, scalar_arith))
    {
        // C99 6.3.1.7p1: convert to real part, imaginary part is +0.0.
        const uint32_t to_real = tape_complex_real_class(to);
        const uint32_t to_half = tape_complex_half_size(to);
        const uint32_t to_size = tape_class_sizes[to];
        const int32_t slot = tape_cc_temp_slot(cc, to_size, to_half);
        tape_cc_complex_store_part(cc, slot, v, from, to_real);
        if (to_real == TAPE_CLASS_F80)
        {
            const TapeValue im0 = { .type = BUSTER_TAPE_T_LONG, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot + 16 };
            const TapeValue im1 = { .type = BUSTER_TAPE_T_LONG, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot + 24 };
            tape_x_mov_mi(cc, &im0, 0, 8);
            tape_x_mov_mi(cc, &im1, 0, 8);
        }
        else
        {
            const TapeValue im0 = { .type = to_real == TAPE_CLASS_F32 ? BUSTER_TAPE_T_FLOAT : BUSTER_TAPE_T_DOUBLE, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot + (int32_t)to_half };
            tape_x_mov_mi(cc, &im0, 0, to_half);
        }
        *v = (TapeValue){ .type = to_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
    else
    {
        tape_cc_bail(cc, "a conversion involving a complex type and a non-arithmetic type");
    }
}

// Store `value` (class `from`) into complex memory object `target` (class `to`). Consumes `value`.
static __attribute__((noinline, cold)) void tape_cc_complex_store(TapeCC* cc, TapeValue* target, TapeValue* value, uint32_t to, uint32_t from)
{
    const uint32_t all_arith = BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_COMPLEX;
    if (!tape_class_in(from, all_arith))
    {
        tape_cc_bail(cc, "an assignment to a complex object of a value that isn't arithmetic");
    }
    else
    {
        if (from != to)
        {
            tape_cc_convert_complex(cc, value, from, to, target->type);
        }
        tape_cc_copy_record(cc, target, value, tape_class_sizes[to]);
        tape_cc_release(cc, value);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
    }
}

// GNU's imaginary constant (#4252: c_checker_driver_test.c's `ar + ai * 1.0i`, in main_unit_checker.c): a complex value
// of the constant's real type (TAPE_NUMBER_IFLOAT to TAPE_NUMBER_ILDOUBLE), its real part a positive zero and its
// imaginary part the constant, in a frame temporary as every complex value is. Outside a function's code, and in a
// constant expression, which would fold it, the path leaves.
static __attribute__((noinline, cold)) void tape_cc_imaginary_literal(TapeCC* cc, const TapeNumber* number, TapeValue* v)
{
    static const uint8_t classes[3] = { TAPE_CLASS_CF32, TAPE_CLASS_CF64, TAPE_CLASS_CF80 };
    static const uint32_t types[3] = { BUSTER_TAPE_T_CFLOAT, BUSTER_TAPE_T_CDOUBLE, BUSTER_TAPE_T_CLDOUBLE };
    const uint32_t which = number->type - TAPE_NUMBER_IFLOAT;
    const uint32_t cls = classes[which];
    *v = (TapeValue){ .type = types[which], .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP };
    if (cc->scope_depth == 0 || cc->constant != 0)
    {
        tape_cc_bail(cc, "an imaginary constant outside a function's code, or in a constant expression");
    }
    else
    {
        const uint32_t real_cls = tape_complex_real_class(cls);
        const uint32_t half = tape_complex_half_size(cls);
        TapeValue part = { .type = tape_complex_real_type(cls), .kind = TAPE_VALUE_IMM, .imm = (int64_t)number->bits };
        if (cls == TAPE_CLASS_CF32)
        {
            float narrow;
            const uint32_t bits = (uint32_t)number->bits;
            memcpy(&narrow, &bits, 4);
            part.imm = tape_double_imm((double)narrow);
        }
        else if (cls == TAPE_CLASS_CF80)
        {
            part.imm = tape_cc_f80_literal(cc, number);
        }
        TapeValue zero = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = 0 };
        const int32_t slot = tape_cc_temp_slot(cc, tape_class_sizes[cls], half);
        tape_cc_complex_store_part(cc, slot, &zero, TAPE_CLASS_I32, real_cls);
        tape_cc_complex_store_part(cc, slot + (int32_t)half, &part, real_cls, real_cls);
        v->disp = slot;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Unary operators (+, -, ~ conjugate).

static __attribute__((noinline, cold)) void tape_cc_complex_unary(TapeCC* cc, uint32_t token, TapeValue* v, uint32_t cls)
{
    if (token == TAPE_PLUS)
    {
        // +z is z.
    }
    else if (token != TAPE_MINUS && token != TAPE_TILDE)
    {
        tape_cc_bail(cc, "a unary operator that complex operands don't have");
    }
    else
    {
        const bool conjugate = token == TAPE_TILDE;
        const uint32_t half = tape_complex_half_size(cls);
        const uint32_t size = tape_class_sizes[cls];
        const int32_t slot = tape_cc_temp_slot(cc, size, half);
        if (cls == TAPE_CLASS_CF80)
        {
            tape_cc_ready(cc, v);
            TapeValue im = *v;
            im.disp += 16;
            tape_x_rm(cc, 0xdb, 5, v, 0);
            if (!conjugate)
            {
                tape_x_x87(cc, 0xd9, 0xe0);
            }
            tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot);
            tape_x_rm(cc, 0xdb, 5, &im, 0);
            tape_x_x87(cc, 0xd9, 0xe0);
            tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot + 16);
            tape_cc_release(cc, v);
            cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        }
        else
        {
            const uint32_t real_cls = tape_complex_real_class(cls);
            const uint32_t load_op = tape_x_load_ops[real_cls];
            const uint32_t store_op = tape_x_store_ops[real_cls];
            const uint32_t re = tape_cc_xmm_alloc(cc);
            const uint32_t im = tape_cc_xmm_alloc(cc);
            const uint32_t sign = tape_cc_xmm_alloc(cc);
            tape_cc_ready(cc, v);
            TapeValue im_mem = *v;
            im_mem.disp += (int32_t)half;
            tape_x_rm(cc, load_op, re, v, 0);
            tape_x_rm(cc, load_op, im, &im_mem, 0);
            tape_cc_release(cc, v);
            cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
            tape_x_mov_ri(cc, TAPE_R11, real_cls == TAPE_CLASS_F32 ? 0x80000000ll : INT64_MIN, true);
            tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | BUSTER_TAPE_X_W, sign, TAPE_R11);
            if (!conjugate)
            {
                tape_x_rr(cc, 0x57 | BUSTER_TAPE_X_0F, re, sign);
            }
            tape_x_rr(cc, 0x57 | BUSTER_TAPE_X_0F, im, sign);
            tape_x_rb(cc, store_op, re, TAPE_RBP, slot);
            tape_x_rb(cc, store_op, im, TAPE_RBP, slot + (int32_t)half);
            cc->xmm_free |= (1u << re) | (1u << im) | (1u << sign);
        }
        *v = (TapeValue){ .type = tape_class_types[cls], .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Binary operators (+, -, *, /, ==, !=).

static uint32_t tape_cc_complex_libcall_sym(TapeCC* cc, uint32_t index)
{
    static const char* const names[6] = {
        "__mulsc3",
        "__muldc3",
        "__mulxc3",
        "__divsc3",
        "__divdc3",
        "__divxc3",
    };
    uint32_t sym = cc->complex_syms[index];
    if (sym == 0)
    {
        sym = tape_object_symbol(cc->compiled, 0, BUSTER_TAPE_T_VOID, BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_REFERENCED);
        if (sym != 0)
        {
            const uint32_t name = tape_object_name(cc->compiled, names[index], 8u);
            if (name != 0)
            {
                cc->compiled->syms[sym].name = name;
                cc->complex_syms[index] = sym;
            }
            else
            {
                tape_cc_bail(cc, "the object's names table is full");
                sym = 0;
            }
        }
        else
        {
            tape_cc_bail(cc, "the symbol table is full");
        }
    }
    return sym;
}

// Load a component from a spilled/local/global complex operand `m` (whose GP regs were already spilled to IND_SLOT
// if needed) using r11 as scratch base when `m->kind == TAPE_VALUE_IND_SLOT`.
static void tape_cc_complex_arg_addr(TapeCC* cc, const TapeValue* m, TapeValue* out)
{
    if (m->kind == TAPE_VALUE_IND_SLOT)
    {
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, (int32_t)m->sym);
        *out = (TapeValue){ .type = m->type, .kind = TAPE_VALUE_IND, .reg = TAPE_R11, .disp = m->disp };
    }
    else
    {
        *out = *m;
    }
}

// Call libgcc's __mul{s,d,x}c3 or __div{s,d,x}c3 with complex operands `a` and `b` of class `cls`.
// Writes the result into a fresh frame slot and leaves it in `*a`.
static __attribute__((noinline, cold)) void tape_cc_complex_libcall(TapeCC* cc, bool divide, uint32_t cls, TapeValue* a, TapeValue* b)
{
    const uint32_t kind_index = (cls == TAPE_CLASS_CF32 ? 0u : (cls == TAPE_CLASS_CF64 ? 1u : 2u)) + (divide ? 3u : 0u);
    const uint32_t half = tape_complex_half_size(cls);
    const uint32_t size = tape_class_sizes[cls];
    // Spill every live value on the expression stack (including values below `a` and `b`'s bases) before the call.
    tape_cc_spill_all(cc, cc->values, cc->vtop);
    TapeValue ma;
    TapeValue mb;
    if (cls == TAPE_CLASS_CF80)
    {
        // __mulxc3 / __divxc3 take four 16-byte long double stack arguments at [rsp + 0, 16, 32, 48].
        if (64u > cc->out_args_max)
        {
            cc->out_args_max = 64u;
        }
        tape_cc_complex_arg_addr(cc, a, &ma);
        TapeValue ma_im = ma;
        ma_im.disp += 16;
        tape_x_rm(cc, 0xdb, 5, &ma, 0);
        tape_x_rb(cc, 0xdb, 7, TAPE_RSP, 0);
        tape_x_rm(cc, 0xdb, 5, &ma_im, 0);
        tape_x_rb(cc, 0xdb, 7, TAPE_RSP, 16);
        tape_cc_complex_arg_addr(cc, b, &mb);
        TapeValue mb_im = mb;
        mb_im.disp += 16;
        tape_x_rm(cc, 0xdb, 5, &mb, 0);
        tape_x_rb(cc, 0xdb, 7, TAPE_RSP, 32);
        tape_x_rm(cc, 0xdb, 5, &mb_im, 0);
        tape_x_rb(cc, 0xdb, 7, TAPE_RSP, 48);
    }
    else
    {
        // __mulsc3 / __divsc3 take 4 scalar floats in xmm0..xmm3; __muldc3 / __divdc3 take 4 scalar doubles in xmm0..xmm3.
        const uint32_t load_op = tape_x_load_ops[tape_complex_real_class(cls)];
        tape_cc_complex_arg_addr(cc, a, &ma);
        TapeValue ma_im = ma;
        ma_im.disp += (int32_t)half;
        tape_x_rm(cc, load_op, 0, &ma, 0);
        tape_x_rm(cc, load_op, 1, &ma_im, 0);
        tape_cc_complex_arg_addr(cc, b, &mb);
        TapeValue mb_im = mb;
        mb_im.disp += (int32_t)half;
        tape_x_rm(cc, load_op, 2, &mb, 0);
        tape_x_rm(cc, load_op, 3, &mb_im, 0);
    }
    uint8_t* const p = cc->cp;
    p[0] = 0xe8;
    memset(p + 1, 0, 4);
    cc->cp = p + 5;
    if (cc->dead == 0)
    {
        const uint32_t sym = tape_cc_complex_libcall_sym(cc, kind_index);
        if (sym != 0)
        {
            tape_object_reloc(cc->compiled, TAPE_SECTION_TEXT, (uint64_t)(p + 1 - cc->text), sym, -4, R_X86_64_PLT32);
        }
    }
    cc->gp_free = BUSTER_TAPE_GP_TEMPS;
    cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
    const int32_t slot = tape_cc_temp_slot(cc, size, half);
    if (cls == TAPE_CLASS_CF32)
    {
        tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 0, TAPE_RBP, slot);
    }
    else if (cls == TAPE_CLASS_CF64)
    {
        tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 0, TAPE_RBP, slot);
        tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 1, TAPE_RBP, slot + 8);
    }
    else
    {
        tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot);
        tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot + 16);
    }
    *a = (TapeValue){ .type = tape_class_types[cls], .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    b->kind = TAPE_VALUE_VOID;
}

// Copy a complex memory operand into a fresh local slot if it holds GP registers, so two complex operands can be read
// across multiple instructions without register eviction or aliasing.
static void tape_cc_complex_pin(TapeCC* cc, TapeValue* v, uint32_t cls)
{
    tape_cc_ready(cc, v);
    if (((BUSTER_TAPE_KINDS_GP >> v->kind) & 1u) != 0)
    {
        const uint32_t size = tape_class_sizes[cls];
        const uint32_t half = tape_complex_half_size(cls);
        const int32_t slot = tape_cc_temp_slot(cc, size, half);
        TapeValue copy = { .type = v->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
        tape_cc_copy_record(cc, &copy, v, size);
        tape_cc_release(cc, v);
        cc->gp_free &= BUSTER_TAPE_GP_TEMPS;
        *v = copy;
    }
}

// Binary operator where at least one of `a`, `b` is a floating _Complex type.
static __attribute__((noinline, cold)) void tape_cc_complex_binary(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b, uint32_t ca, uint32_t cb)
{
    const uint32_t all_arith = BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_COMPLEX;
    const bool eq_op = token == TAPE_EQ || token == TAPE_NE;
    const bool arith_op = token == TAPE_PLUS || token == TAPE_MINUS || token == TAPE_STAR || token == TAPE_SLASH;
    if (!tape_class_in(ca, all_arith) || !tape_class_in(cb, all_arith))
    {
        tape_cc_bail(cc, "an operator on a complex value and a value that isn't arithmetic");
    }
    else if (!eq_op && !arith_op)
    {
        tape_cc_bail(cc, "an operator that complex operands don't have");
    }
    else
    {
        const uint32_t cls = tape_complex_common_class(ca, cb);
        const uint32_t c_type = tape_class_types[cls];
        const uint32_t real_cls = tape_complex_real_class(cls);
        const uint32_t real_type = tape_complex_real_type(cls);
        const uint32_t half = tape_complex_half_size(cls);
        const uint32_t size = tape_class_sizes[cls];
        const bool a_c = tape_class_in(ca, BUSTER_TAPE_CLASSES_COMPLEX);
        const bool b_c = tape_class_in(cb, BUSTER_TAPE_CLASSES_COMPLEX);
        if (eq_op)
        {
            if (ca != cls)
            {
                tape_cc_convert_complex(cc, a, ca, cls, c_type);
            }
            if (cb != cls)
            {
                tape_cc_convert_complex(cc, b, cb, cls, c_type);
            }
            tape_cc_complex_pin(cc, a, cls);
            tape_cc_complex_pin(cc, b, cls);
            TapeValue a_im = *a;
            TapeValue b_im = *b;
            a_im.disp += (int32_t)half;
            b_im.disp += (int32_t)half;
            uint32_t fail = 0;
            if (cls == TAPE_CLASS_CF80)
            {
                tape_x_rm(cc, 0xdb, 5, b, 0);
                tape_x_rm(cc, 0xdb, 5, a, 0);
                tape_x_x87(cc, 0xdf, 0xe9);
                tape_x_x87(cc, 0xdd, 0xd8);
                fail = tape_cc_jump_if(cc, TAPE_CC_P, fail);
                fail = tape_cc_jump_if(cc, TAPE_CC_NE, fail);
                tape_x_rm(cc, 0xdb, 5, &b_im, 0);
                tape_x_rm(cc, 0xdb, 5, &a_im, 0);
                tape_x_x87(cc, 0xdf, 0xe9);
                tape_x_x87(cc, 0xdd, 0xd8);
                fail = tape_cc_jump_if(cc, TAPE_CC_P, fail);
            }
            else
            {
                const uint32_t load_op = tape_x_load_ops[real_cls];
                const uint32_t cmp_op = 0x2eu | BUSTER_TAPE_X_0F | (real_cls == TAPE_CLASS_F64 ? BUSTER_TAPE_X_66 : 0u);
                const uint32_t xa = tape_cc_xmm_alloc(cc);
                const uint32_t xb = tape_cc_xmm_alloc(cc);
                tape_x_rm(cc, load_op, xa, a, 0);
                tape_x_rm(cc, load_op, xb, b, 0);
                tape_x_rr(cc, cmp_op, xa, xb);
                fail = tape_cc_jump_if(cc, TAPE_CC_P, fail);
                fail = tape_cc_jump_if(cc, TAPE_CC_NE, fail);
                tape_x_rm(cc, load_op, xa, &a_im, 0);
                tape_x_rm(cc, load_op, xb, &b_im, 0);
                tape_x_rr(cc, cmp_op, xa, xb);
                fail = tape_cc_jump_if(cc, TAPE_CC_P, fail);
                cc->xmm_free |= (1u << xa) | (1u << xb);
            }
            a->kind = TAPE_VALUE_FLAGS;
            a->type = BUSTER_TAPE_T_INT;
            a->index = 0;
            a->flags = 0;
            a->reg = (uint8_t)(token == TAPE_EQ ? TAPE_CC_E : TAPE_CC_NE);
            a->true_list = token == TAPE_NE ? fail : 0u;
            a->false_list = token == TAPE_EQ ? fail : 0u;
            b->kind = TAPE_VALUE_VOID;
        }
        else if ((token == TAPE_STAR && a_c && b_c) || (token == TAPE_SLASH && b_c))
        {
            if (ca != cls)
            {
                tape_cc_convert_complex(cc, a, ca, cls, c_type);
            }
            if (cb != cls)
            {
                tape_cc_convert_complex(cc, b, cb, cls, c_type);
            }
            tape_cc_complex_libcall(cc, token == TAPE_SLASH, cls, a, b);
        }
        else
        {
            // Componentwise +, -, real*complex, complex*real, complex/real. Real operands stay real so signed-zero
            // semantics match C99 Annex G and Clang.
            if (a_c)
            {
                if (ca != cls)
                {
                    tape_cc_convert_complex(cc, a, ca, cls, c_type);
                }
                tape_cc_complex_pin(cc, a, cls);
            }
            else
            {
                const int32_t s = tape_cc_temp_slot(cc, half, half);
                tape_cc_complex_store_part(cc, s, a, ca, real_cls);
                *a = (TapeValue){ .type = real_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = s };
            }
            if (b_c)
            {
                if (cb != cls)
                {
                    tape_cc_convert_complex(cc, b, cb, cls, c_type);
                }
                tape_cc_complex_pin(cc, b, cls);
            }
            else
            {
                const int32_t s = tape_cc_temp_slot(cc, half, half);
                tape_cc_complex_store_part(cc, s, b, cb, real_cls);
                *b = (TapeValue){ .type = real_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = s };
            }
            const int32_t slot = tape_cc_temp_slot(cc, size, half);
            TapeValue a_im = *a;
            TapeValue b_im = *b;
            a_im.disp += (int32_t)half;
            b_im.disp += (int32_t)half;
            if (cls == TAPE_CLASS_CF80)
            {
                const uint32_t x87_op = token == TAPE_PLUS ? 0xc1u : (token == TAPE_MINUS ? 0xe9u : (token == TAPE_STAR ? 0xc9u : 0xf9u));
                // Real part: a.re op b.re
                tape_x_rm(cc, 0xdb, 5, a, 0);
                tape_x_rm(cc, 0xdb, 5, b, 0);
                tape_x_x87(cc, 0xde, x87_op);
                tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot);
                // Imaginary part: depends on which operands are complex and the operator.
                if (a_c && b_c)
                {
                    tape_x_rm(cc, 0xdb, 5, &a_im, 0);
                    tape_x_rm(cc, 0xdb, 5, &b_im, 0);
                    tape_x_x87(cc, 0xde, x87_op);
                    tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot + 16);
                }
                else if (token == TAPE_PLUS || token == TAPE_MINUS)
                {
                    tape_x_rm(cc, 0xdb, 5, a_c ? &a_im : &b_im, 0);
                    if (!a_c && token == TAPE_MINUS)
                    {
                        tape_x_x87(cc, 0xd9, 0xe0);
                    }
                    tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot + 16);
                }
                else
                {
                    // real * complex, complex * real, or complex / real
                    tape_x_rm(cc, 0xdb, 5, a_c ? &a_im : a, 0);
                    tape_x_rm(cc, 0xdb, 5, a_c ? b : &b_im, 0);
                    tape_x_x87(cc, 0xde, x87_op);
                    tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot + 16);
                }
            }
            else
            {
                const uint32_t load_op = tape_x_load_ops[real_cls];
                const uint32_t store_op = tape_x_store_ops[real_cls];
                const uint32_t fp_prefix = BUSTER_TAPE_X_0F | (real_cls == TAPE_CLASS_F64 ? BUSTER_TAPE_X_F2 : BUSTER_TAPE_X_F3);
                const uint32_t fp_op = (token == TAPE_PLUS ? 0x58u : (token == TAPE_MINUS ? 0x5cu : (token == TAPE_STAR ? 0x59u : 0x5eu))) | fp_prefix;
                const uint32_t x0 = tape_cc_xmm_alloc(cc);
                const uint32_t x1 = tape_cc_xmm_alloc(cc);
                // Real part: a.re op b.re
                tape_x_rm(cc, load_op, x0, a, 0);
                tape_x_rm(cc, fp_op, x0, b, 0);
                tape_x_rb(cc, store_op, x0, TAPE_RBP, slot);
                // Imaginary part
                if (a_c && b_c)
                {
                    tape_x_rm(cc, load_op, x0, &a_im, 0);
                    tape_x_rm(cc, fp_op, x0, &b_im, 0);
                    tape_x_rb(cc, store_op, x0, TAPE_RBP, slot + (int32_t)half);
                }
                else if (token == TAPE_PLUS || token == TAPE_MINUS)
                {
                    tape_x_rm(cc, load_op, x0, a_c ? &a_im : &b_im, 0);
                    if (!a_c && token == TAPE_MINUS)
                    {
                        tape_x_mov_ri(cc, TAPE_R11, real_cls == TAPE_CLASS_F32 ? 0x80000000ll : INT64_MIN, true);
                        tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | BUSTER_TAPE_X_W, x1, TAPE_R11);
                        tape_x_rr(cc, 0x57 | BUSTER_TAPE_X_0F, x0, x1);
                    }
                    tape_x_rb(cc, store_op, x0, TAPE_RBP, slot + (int32_t)half);
                }
                else
                {
                    tape_x_rm(cc, load_op, x0, a_c ? &a_im : a, 0);
                    tape_x_rm(cc, fp_op, x0, a_c ? b : &b_im, 0);
                    tape_x_rb(cc, store_op, x0, TAPE_RBP, slot + (int32_t)half);
                }
                cc->xmm_free |= (1u << x0) | (1u << x1);
            }
            *a = (TapeValue){ .type = c_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
            b->kind = TAPE_VALUE_VOID;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Cold ABI helpers (kept out of hot return/parameter/call bodies so non-complex code pays zero I-cache cost).

static __attribute__((noinline, cold)) void tape_cc_complex_return(TapeCC* cc, TapeValue* v, uint32_t from, uint32_t result_class, uint32_t result_type)
{
    if (!tape_class_in(from, BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASSES_COMPLEX))
    {
        tape_cc_bail(cc, "a return of a type the path doesn't return");
    }
    else
    {
        if (from != result_class)
        {
            tape_cc_convert_complex(cc, v, from, result_class, result_type);
        }
        tape_cc_ready(cc, v);
        if (result_class == TAPE_CLASS_CF32)
        {
            tape_x_rm(cc, 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 0, v, 0);
        }
        else if (result_class == TAPE_CLASS_CF64)
        {
            TapeValue im = *v;
            im.disp += 8;
            tape_x_rm(cc, 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 0, v, 0);
            tape_x_rm(cc, 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 1, &im, 0);
        }
        else
        {
            TapeValue im = *v;
            im.disp += 16;
            tape_x_rm(cc, 0xdb, 5, &im, 0);
            tape_x_rm(cc, 0xdb, 5, v, 0);
        }
        tape_cc_release(cc, v);
    }
}

static __attribute__((noinline, cold)) void tape_cc_complex_param(TapeCC* cc, uint32_t cls, uint32_t* xmm_io, uint32_t* stack_io, int32_t* disp_out)
{
    uint32_t xmm = *xmm_io;
    uint32_t stack = *stack_io;
    if (cls == TAPE_CLASS_CF32)
    {
        if (xmm < 8u)
        {
            cc->locals = (int32_t)(((uint32_t)cc->locals + 8u + 7u) & ~7u);
            *disp_out = -cc->locals;
            tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm++, TAPE_RBP, *disp_out);
        }
        else
        {
            *disp_out = (int32_t)stack;
            stack += 8;
        }
    }
    else if (cls == TAPE_CLASS_CF64)
    {
        if (xmm + 2u <= 8u)
        {
            cc->locals = (int32_t)(((uint32_t)cc->locals + 16u + 7u) & ~7u);
            *disp_out = -cc->locals;
            tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm++, TAPE_RBP, *disp_out);
            tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm++, TAPE_RBP, *disp_out + 8);
        }
        else
        {
            *disp_out = (int32_t)stack;
            stack += 16;
        }
    }
    else
    {
        stack = (stack + 15u) & ~15u;
        *disp_out = (int32_t)stack;
        stack += 32;
    }
    *xmm_io = xmm;
    *stack_io = stack;
}

static __attribute__((noinline, cold)) void tape_cc_complex_call_result(TapeCC* cc, TapeValue* callee, uint32_t result_class, uint32_t result_type)
{
    const uint32_t size = tape_class_sizes[result_class];
    const int32_t slot = tape_cc_temp_slot(cc, size, result_class == TAPE_CLASS_CF80 ? 16u : 8u);
    if (result_class == TAPE_CLASS_CF32)
    {
        tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 0, TAPE_RBP, slot);
    }
    else if (result_class == TAPE_CLASS_CF64)
    {
        tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 0, TAPE_RBP, slot);
        tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 1, TAPE_RBP, slot + 8);
    }
    else
    {
        tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot);
        tape_x_rb(cc, 0xdb, 7, TAPE_RBP, slot + 16);
    }
    *callee = (TapeValue){ .type = result_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
}

#endif
