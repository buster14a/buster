// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The 16-bit floating types, _Float16 and __bf16 (#4252: c_builtin_atomic_rmw_helpers_test.c's unions of their bits, in
// main_unit_backend.c; c_check_builtin_float_test.c's constants, in main_unit_check_builtins.c). TAPE_CLASS_HALF moves
// their 2 bytes as bits (a general register's low 16: its load is movzx, its store a 16-bit mov) and is in no class
// set, so that arithmetic, a comparison, a truth, a conversion to or from another type, a parameter, an argument and a
// return leave the unit; c_tape_atomic.c's builtins of them, and their NaNs' and infinities' constants
// (tape_cc_builtin_nan_wide), are its only operations. Included by c_tape_values.c after c_tape_bitint.c.

#ifndef BUSTER_C_TAPE_HALF_C
#define BUSTER_C_TAPE_HALF_C

// A store to a 16-bit floating object (tape_cc_store_classes' rare branch): a value of its very type, its 2 bytes
// moved (a constant's bits, a register's low 16, another object's through a register).
static __attribute__((noinline, cold)) void tape_cc_half_store(TapeCC* cc, TapeValue* target, TapeValue* value, uint32_t from)
{
    if (from != TAPE_CLASS_HALF || tape_cc_unqualified(value->type) != tape_cc_unqualified(target->type))
    {
        tape_cc_bail(cc, "a conversion to or from a 16-bit floating type, which the path doesn't make");
    }
    else
    {
        tape_cc_to_reg(cc, value, TAPE_CLASS_HALF);
        tape_x_rm(cc, 0x89 | BUSTER_TAPE_X_66, value->reg, target, 0);
        cc->gp_free |= 1u << value->reg;
    }
}

#endif
