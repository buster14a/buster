// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Static address-constant slice of #5578: ordinary static objects, arrays and members through &, *, [], ., ->,
// pointer casts and parentheses. Every initializer uses a real static object and every check compares it with the
// runtime address, so the fixture stays within defined behavior.

#include <stddef.h>
#include <stdint.h>

struct IaIn
{
    short x;
    short y;
};

struct IaS
{
    int a;
    char b[6];
    double c;
    struct IaIn in[3];
};

struct IaPtrs
{
    int* a;
    int* b;
    short* y;
    double* c;
};

struct IaSelf
{
    int a;
    int arr[3];
    int* p;
};

static int ia_arr[10] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 };
static struct IaS ia_s = { 11, "bcdef", 2.5, { { 1, 2 }, { 3, 4 }, { 5, 6 } } };
static struct IaS ia_sa[2] = {
    { 12, "ghijk", 3.5, { { 7, 8 }, { 9, 10 }, { 11, 12 } } },
    { 13, "lmnop", 4.5, { { 13, 14 }, { 15, 16 }, { 17, 18 } } },
};
static struct IaSelf ia_self = { 7, { 1, 2, 3 }, &ia_self.arr[2] };

static int* ia_p_deref = &*&ia_arr[4];
static int* ia_p_idx = &2[ia_arr];
static int* ia_p_paren = &(ia_arr[3]);
static int* ia_p_star = &*(ia_arr + 5);
static int* ia_p_whole = (ia_arr + 6);
static int* ia_p_shift = &ia_arr[1 << 2];
static int* ia_p_size = &ia_arr[sizeof(int) - 2];
static int* ia_p_add = &ia_arr[2] + 1;
static int* ia_p_sub = &ia_arr[6] - 2;
static int* ia_p_nest = &*&(ia_arr[7]);
static int* ia_p_paren_expr = &((ia_arr)[8]);
static int* ia_p_plus_int = 1 + ia_arr;
static double* ia_p_dc = &ia_s.c;
static double* ia_p_dc_paren = &(ia_s.c);
static short* ia_p_y = &ia_s.in[2].y;
static short* ia_p_xparen = &(ia_s.in[1].x);
static short* ia_p_cast = &((struct IaS*)&ia_s)->in[2].y;
static short* ia_p_cast_paren = &((struct IaS*)(&ia_s))->in[2].x;
static short* ia_p_arrow = &(&ia_s)->in[1].y;
static short* ia_p_sa = &ia_sa[1].in[0].x;
static short* ia_p_say = &ia_sa[1].in[2].y;
static double* ia_p_sac = &ia_sa[1].c;
static char* ia_p_sab = &ia_sa[0].b[3];
static int* ia_p_saa = &ia_sa[1].a;
static short* ia_p_idx_expr = &ia_s.in[(1 + 2) - 1].x;
static short* ia_p_deref_member = &*&ia_s.in[2].y;
static struct IaIn* ia_p_in_sub = &ia_s.in[2] - 1;
static short* ia_p_in_sub_x = &(&ia_s.in[2] - 1)->x;
static short* ia_p_in_add_x = &(&ia_s.in[1] + 1)->x;
static short* ia_p_in_2d = &ia_sa[1].in[1].y;
static void* ia_p_void = (void*)&ia_s.a;
static char* ia_p_char = (char*)&ia_s.c;
static size_t ia_addr_c = (size_t)&ia_s.c;
static size_t ia_addr_y = (size_t)&((struct IaS*)&ia_s)->in[2].y;
static int* ia_p_not0 = &ia_arr[!0];
static int* ia_p_not1 = &ia_arr[2 + !1];
static struct IaPtrs ia_ptrs = { &ia_arr[1], &*&ia_arr[4], &ia_s.in[2].y, &ia_s.c };

int ia_count(void)
{
    return 41;
}

int ia_check(int which)
{
    int result = 0;
    switch (which)
    {
        case 0: result = ia_p_deref == &ia_arr[4]; break;
        case 1: result = ia_p_idx == &ia_arr[2]; break;
        case 2: result = ia_p_paren == &ia_arr[3]; break;
        case 3: result = ia_p_star == &ia_arr[5]; break;
        case 4: result = ia_p_whole == &ia_arr[6]; break;
        case 5: result = ia_p_shift == &ia_arr[4]; break;
        case 6: result = ia_p_size == &ia_arr[2]; break;
        case 7: result = ia_p_add == &ia_arr[3]; break;
        case 8: result = ia_p_sub == &ia_arr[4]; break;
        case 9: result = ia_p_nest == &ia_arr[7]; break;
        case 10: result = ia_p_paren_expr == &ia_arr[8]; break;
        case 11: result = ia_p_plus_int == &ia_arr[1]; break;
        case 12: result = ia_p_dc == &ia_s.c; break;
        case 13: result = ia_p_dc_paren == &ia_s.c; break;
        case 14: result = ia_p_y == &ia_s.in[2].y; break;
        case 15: result = ia_p_xparen == &ia_s.in[1].x; break;
        case 16: result = ia_p_cast == &ia_s.in[2].y; break;
        case 17: result = ia_p_cast_paren == &ia_s.in[2].x; break;
        case 18: result = ia_p_arrow == &ia_s.in[1].y; break;
        case 19: result = ia_p_sa == &ia_sa[1].in[0].x; break;
        case 20: result = ia_p_say == &ia_sa[1].in[2].y; break;
        case 21: result = ia_p_sac == &ia_sa[1].c; break;
        case 22: result = ia_p_sab == &ia_sa[0].b[3]; break;
        case 23: result = ia_p_saa == &ia_sa[1].a; break;
        case 24: result = ia_p_idx_expr == &ia_s.in[2].x; break;
        case 25: result = ia_p_deref_member == &ia_s.in[2].y; break;
        case 26: result = ia_p_in_sub == &ia_s.in[1]; break;
        case 27: result = ia_p_in_sub_x == &ia_s.in[1].x; break;
        case 28: result = ia_p_in_add_x == &ia_s.in[2].x; break;
        case 29: result = ia_p_in_2d == &ia_sa[1].in[1].y; break;
        case 30: result = ia_p_void == (void*)&ia_s.a; break;
        case 31: result = ia_p_char == (char*)&ia_s.c; break;
        case 32: result = ia_addr_c == (size_t)&ia_s.c; break;
        case 33: result = ia_addr_y == (size_t)&ia_s.in[2].y; break;
        case 34: result = ia_ptrs.a == &ia_arr[1]; break;
        case 35: result = ia_ptrs.b == &ia_arr[4]; break;
        case 36: result = ia_ptrs.y == &ia_s.in[2].y; break;
        case 37: result = ia_ptrs.c == &ia_s.c; break;
        case 38: result = ia_p_not0 == &ia_arr[1]; break;
        case 39: result = ia_p_not1 == &ia_arr[2]; break;
        case 40: result = ia_self.a == 7 && ia_self.arr[2] == 3 && ia_self.p == &ia_self.arr[2]; break;
        default: result = 0; break;
    }
    return result;
}

int ia_local_count(void)
{
    return 10;
}

int ia_local_check(int which)
{
    static int* lp1 = &*&ia_arr[4];
    static int* lp2 = &2[ia_arr];
    static int* lp3 = &(ia_arr[3]);
    static int* lp4 = &*(ia_arr + 5);
    static short* lp5 = &((struct IaS*)&ia_s)->in[2].y;
    static double* lp6 = &ia_s.c;
    static short* lp7 = &ia_sa[1].in[2].y;
    static size_t lp8 = (size_t)&ia_s.in[2].y;
    static short* lp9 = &(&ia_s.in[2] - 1)->x;
    static struct IaPtrs lp10 = { &ia_arr[1], &*&ia_arr[4], &ia_s.in[2].y, &ia_s.c };
    int result = 0;
    switch (which)
    {
        case 0: result = lp1 == &ia_arr[4]; break;
        case 1: result = lp2 == &ia_arr[2]; break;
        case 2: result = lp3 == &ia_arr[3]; break;
        case 3: result = lp4 == &ia_arr[5]; break;
        case 4: result = lp5 == &ia_s.in[2].y; break;
        case 5: result = lp6 == &ia_s.c; break;
        case 6: result = lp7 == &ia_sa[1].in[2].y; break;
        case 7: result = lp8 == (size_t)&ia_s.in[2].y; break;
        case 8: result = lp9 == &ia_s.in[1].x; break;
        default:
            result = lp10.a == &ia_arr[1] && lp10.b == &ia_arr[4] && lp10.y == &ia_s.in[2].y && lp10.c == &ia_s.c;
            break;
    }
    return result;
}
