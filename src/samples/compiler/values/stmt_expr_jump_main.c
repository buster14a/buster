// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs the loops of stmt_expr_jump.c and prints each one's result, stack-pointer movement between turns, and cleanup hash;
// the values suite builds this with clang.
#include "checked_call.h"
#include <stdint.h>

int sj_while(int n);
int sj_for_places(int n);
int sj_do(int n);
int sj_switch(int n);
int sj_endless(int n);
int sj_unbraced(int n);
int sj_stale_frames(int n);
int sj_nested_ctrl(int n);
int sj_void_and_dead(int n);
int sj_always_inline(int n);
int sj_cleanup_loop(int n);
int sj_cleanup_switch(int n);
int sj_vla_loop(int n);
int sj_vla_se_only(int n);
int sj_vla_unbraced(int n);
int sj_vla_for_init(int n);
int sj_vla_cleanup(int n);
int sj_vla_dim(int n);

int sj_data[4] = {3, 1, 4, 1};
long double sj_long_double = 2;
static uintptr_t first_turn;
static long moved;
static int notes;

__attribute__((noinline)) int sj_id(int x)
{
    return x;
}

__attribute__((noinline)) int sj_add(int x, int y)
{
    return x + y;
}

__attribute__((noinline)) int sj_eight(int a, int b, int c, int d, int e, int f, int g, int h)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8;
}

__attribute__((noinline)) int sj_turn(int x)
{
    const uintptr_t here = (uintptr_t)__builtin_frame_address(0);
    first_turn = first_turn == 0 ? here : first_turn;
    const long diff = (long)(first_turn - here);
    const long mag = diff < 0 ? -diff : diff;
    moved = mag > moved ? mag : moved;
    return x;
}

void sj_note(int* x)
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
        {"sj_while", sj_while},
        {"sj_for_places", sj_for_places},
        {"sj_do", sj_do},
        {"sj_switch", sj_switch},
        {"sj_endless", sj_endless},
        {"sj_unbraced", sj_unbraced},
        {"sj_stale_frames", sj_stale_frames},
        {"sj_nested_ctrl", sj_nested_ctrl},
        {"sj_void_and_dead", sj_void_and_dead},
        {"sj_always_inline", sj_always_inline},
        {"sj_cleanup_loop", sj_cleanup_loop},
        {"sj_cleanup_switch", sj_cleanup_switch},
        {"sj_vla_loop", sj_vla_loop},
        {"sj_vla_se_only", sj_vla_se_only},
        {"sj_vla_unbraced", sj_vla_unbraced},
        {"sj_vla_for_init", sj_vla_for_init},
        {"sj_vla_cleanup", sj_vla_cleanup},
        {"sj_vla_dim", sj_vla_dim},
    };
    for (unsigned k = 0; k < sizeof(loops) / sizeof(loops[0]); k += 1)
    {
        first_turn = 0;
        moved = 0;
        notes = 0;
        const int result = checked_call(loops[k].function, 100);
        printf("%s: %d, moved %ld, notes %d\n", loops[k].name, result, moved, notes);
    }
    return 0;
}
