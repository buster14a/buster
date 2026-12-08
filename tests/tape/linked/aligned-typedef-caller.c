// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4329: this caller is cross-linked with the other compiler's callee.

#include "aligned-typedef.h"

_Static_assert(sizeof(struct Off) == 9 && _Alignof(struct Off) == 1, "struct Off as clang lays it out");
_Static_assert(sizeof(struct At) == 9 && sizeof(struct Short) == 3 && sizeof(struct Int2) == 6, "the small records");
_Static_assert(sizeof(struct Dbl) == 12 && _Alignof(struct Dbl) == 4, "struct Dbl as clang lays it out");
_Static_assert(sizeof(S1) == 16 && _Alignof(S1) == 1 && sizeof(struct Vec) == 17, "the aligned record and vector");

int main(void)
{
    long errors = 0;
    struct Off off = { 3, 0x1122334455667788ull };
    struct At at = { 0x8877665544332211ull, 4 };
    struct Short sh = { 5, -1234 };
    struct Int2 i2v = { 6, -123456 };
    struct Dbl dbl = { 7, 1.5 };
    S1 s1v = { 0x55aa55aa55aa, 8 };
    errors += take_off(1, off, 2);
    errors += take_at(1, at, 2);
    errors += take_short(1, sh, 2);
    errors += take_int2(1, i2v, 2);
    errors += take_dbl(1, dbl, 2.5);
    errors += take_s1(1, s1v, 2);
    errors += take_u(10, -3, 4.0) != 21;

    struct Off g_off = give_off(13);
    struct At g_at = give_at(13);
    struct Short g_sh = give_short(13);
    struct Int2 g_i2 = give_int2(13);
    struct Dbl g_dbl = give_dbl(13);
    S1 g_s1 = give_s1(13);
    errors += (g_off.c != 13) + (g_off.v != 39);
    errors += (g_at.v != 65) + (g_at.c != 14);
    errors += (g_sh.c != 13) + (g_sh.h != -91);
    errors += (g_i2.s != 13) + (g_i2.i != -13000);
    errors += (g_dbl.i != 13) + (g_dbl.d != 3.25);
    errors += (g_s1.a != 143) + (g_s1.b != 15);

    errors += (shared_off.c != 7) + (shared_off.v != 0x0102030405060708ull);
    errors += (shared_dbl.i != -9) + (shared_dbl.d != 6.25);
    errors += (shared_u[0] != 100) + (shared_u[2] != 300);
    errors += (shared_vec.c != 9) + (shared_vec.v[0] != 1.0f) + (shared_vec.v[3] != 4.0f);
    shared_vec.v = shared_vec.v * shared_vec.v;
    errors += shared_vec.v[2] != 9.0f;
    shared_u[1] += 1;
    errors += shared_u[1] != 201;
    return errors != 0;
}
