// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs the loops of stmt_expr_goto.c and prints each one's result and how far its stack pointer moved between turns; the
// values suite builds this with clang.
#include "checked_call.h"
#include <stdint.h>

int sg_operand(int n);
int sg_argument(int n);
int sg_second_argument(int n);
int sg_stack_argument(int n);
int sg_literal(int n);
int sg_conditional(int n);
int sg_subscript(int n);
int sg_assigned(int n);
int sg_long_operand(int n);
int sg_nested(int n);
int sg_several(int n);
int sg_switch(int n);
int sg_loop(int n);
int sg_computed(int n);
int sg_inside(int n);
int sg_computed_inside(int n);
int sg_backward(int n);
int sg_case_name(int n);
int sg_case_computed(int n);
int sg_member_names(int n);
int sg_label_places(int n);
int sg_cleanup_names(int n);
int sg_names(int n);
int sg_cleanup(int n);
int sg_returns(int n);
int sg_local_dispatch(int n);
int sg_local_shadow(int n);
int sg_local_static_addr(int n);

int sg_data[4] = {3, 1, 4, 1};
long double sg_long_double = 2;
static uintptr_t first_turn;
static long moved;
static int notes;

__attribute__((noinline)) int sg_id(int x)
{
    return x;
}

__attribute__((noinline)) int sg_add(int x, int y)
{
    return x + y;
}

__attribute__((noinline)) int sg_eight(int a, int b, int c, int d, int e, int f, int g, int h)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8;
}

__attribute__((noinline)) int sg_turn(int x)
{
    const uintptr_t here = (uintptr_t)__builtin_frame_address(0);
    first_turn = first_turn == 0 ? here : first_turn;
    moved = (long)(first_turn - here);
    return x;
}

void sg_note(int* x)
{
    notes = (notes * 3 + *x) % 10007;
}

int main(void)
{
    static const struct
    {
        const char* name;
        int (*function)(int);
    } loops[] = {
        {"sg_operand", sg_operand},
        {"sg_argument", sg_argument},
        {"sg_second_argument", sg_second_argument},
        {"sg_stack_argument", sg_stack_argument},
        {"sg_literal", sg_literal},
        {"sg_conditional", sg_conditional},
        {"sg_subscript", sg_subscript},
        {"sg_assigned", sg_assigned},
        {"sg_long_operand", sg_long_operand},
        {"sg_nested", sg_nested},
        {"sg_several", sg_several},
        {"sg_switch", sg_switch},
        {"sg_loop", sg_loop},
        {"sg_computed", sg_computed},
        {"sg_inside", sg_inside},
        {"sg_computed_inside", sg_computed_inside},
        {"sg_backward", sg_backward},
        {"sg_case_name", sg_case_name},
        {"sg_case_computed", sg_case_computed},
        {"sg_member_names", sg_member_names},
        {"sg_label_places", sg_label_places},
        {"sg_cleanup_names", sg_cleanup_names},
        {"sg_names", sg_names},
        {"sg_cleanup", sg_cleanup},
        {"sg_returns", sg_returns},
        {"sg_local_dispatch", sg_local_dispatch},
        {"sg_local_shadow", sg_local_shadow},
        {"sg_local_static_addr", sg_local_static_addr},
    };
    for (unsigned k = 0; k < sizeof(loops) / sizeof(loops[0]); k += 1)
    {
        first_turn = 0;
        notes = 0;
        const int result = checked_call(loops[k].function, 100);
        printf("%s: %d, moved %ld, notes %d\n", loops[k].name, result, moved, notes);
    }
    return 0;
}
