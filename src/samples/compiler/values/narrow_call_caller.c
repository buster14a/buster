// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The caller side of the narrow call-boundary fixture (#5557, #5669). It passes arguments of wider types, whose
// upper bits are set, to _Bool, char and short parameters, and uses _Bool, char and short results where every bit of
// the register counts: widened, compared, as an index, as a condition, as another call's argument. Calls are direct,
// through pointers, in registers and on the stack, prototyped and variadic. The nc_back_* functions are this file's
// own callees, which narrow_call_callee.c calls back. The values suite builds this file with wavefront, clang and gcc.

#include "narrow_call.h"

#define NC_OUT(e) (out[n++] = (long)(e))

static const long nc_longs[4] = { 1000, 2000, 3000, 4000 };
static int nc_g_int = 0x5678;
static long nc_g_long = 0x1ffff9090L;
static unsigned char nc_g_u8 = 0xf1;
static signed char nc_g_s8 = -3;
static short nc_g_s16 = -30000;
static unsigned short nc_g_arr[3] = { 0xfff0, 0x8001, 7 };
int nc_g_ext = 0x4321;

static long nc_wide_s8(const NcIn* in)
{
    return nc_ret_s8(in->i[5]);
}

static unsigned long nc_wide_u16(const NcIn* in)
{
    return nc_ret_u16(in->u[0]);
}

static double nc_wide_dbl(const NcIn* in)
{
    return nc_ret_s16(in->i[7]);
}

static int nc_keep_b(const NcIn* in)
{
    return nc_ret_b(in->u[1]);
}

static unsigned char nc_chain_u8(const NcIn* in)
{
    return nc_ret_u16(in->u[0]);
}

static short nc_chain_s16(const NcIn* in)
{
    return nc_ret_u8(in->u[0]);
}

static _Bool nc_chain_b(const NcIn* in)
{
    return nc_ret_u16(in->u[3]);
}

int nc_run_args(const NcIn* in, long* out)
{
    int n = 0;
    int big = in->i[0];
    int neg = in->i[1];
    long lbig = in->l[0];
    long lneg = in->l[1];
    unsigned ubig = in->u[1];
    unsigned char uc = in->uc;
    signed char sc = in->sc;
    char c = in->c;
    unsigned short us = in->us;
    short sh = in->sh;
    _Bool b = in->b;
    NcPair pair = { in->l[0], in->l[2] };
    NcSmall small = { in->uc, in->sc, in->sh };

    // Variables of wider types.
    NC_OUT(nc_arg_u8(big));
    NC_OUT(nc_arg_s8(neg));
    NC_OUT(nc_arg_c(neg));
    NC_OUT(nc_arg_u16(lbig));
    NC_OUT(nc_arg_s16(lneg));
    NC_OUT(nc_arg_b(big));
    NC_OUT(nc_arg_b(in->i[4]));
    NC_OUT(nc_arg_b(in->i[5]));
    NC_OUT(nc_arg_b(in->l[3]));
    NC_OUT(nc_arg_b(in->d[2]));
    NC_OUT(nc_arg_b(in->d[3]));
    NC_OUT(nc_arg_b(&in->c != 0));
    NC_OUT(nc_arg_u8(lbig));
    NC_OUT(nc_arg_s8(lneg));
    NC_OUT(nc_arg_u16(big * 16));
    NC_OUT(nc_arg_s16(ubig));
    // Members, loaded straight into the argument.
    NC_OUT(nc_arg_u8(in->i[0]));
    NC_OUT(nc_arg_s8(in->i[1]));
    NC_OUT(nc_arg_u16(in->l[0]));
    NC_OUT(nc_arg_s16(in->l[1]));
    NC_OUT(nc_arg_u8(in->u[1]));
    NC_OUT(nc_arg_s16(in->i[7]));
    // Expressions.
    NC_OUT(nc_arg_u8(big + 1));
    NC_OUT(nc_arg_s8(neg * 2));
    NC_OUT(nc_arg_c(big - neg));
    NC_OUT(nc_arg_u16(lbig + big));
    NC_OUT(nc_arg_s16(lbig - 0x5679));
    NC_OUT(nc_arg_b(big & 0x100));
    NC_OUT(nc_arg_b(big & 0x1));
    NC_OUT(nc_arg_u8(big ? neg : 7));
    NC_OUT(nc_arg_s16((lneg, lbig)));
    NC_OUT(nc_arg_u8(-big));
    NC_OUT(nc_arg_u8(~big));
    NC_OUT(nc_arg_s8(big << 3));
    NC_OUT(nc_arg_u16(ubig >> 3));
    // Constants.
    NC_OUT(nc_arg_u8(0x1234));
    NC_OUT(nc_arg_s8(0x1280));
    NC_OUT(nc_arg_c(-129));
    NC_OUT(nc_arg_u16(0x12345678));
    NC_OUT(nc_arg_s16(0x18000));
    NC_OUT(nc_arg_s16(-32769));
    NC_OUT(nc_arg_b(256));
    NC_OUT(nc_arg_b(0x100000000L));
    NC_OUT(nc_arg_b(0));
    NC_OUT(nc_arg_b(0.5));
    NC_OUT(nc_arg_u8('\377'));
    NC_OUT(nc_arg_u8(0x1ffL));
    NC_OUT(nc_arg_u8(4000000000u));
    // Floating arguments, in range.
    NC_OUT(nc_arg_u8(in->d[0]));
    NC_OUT(nc_arg_s16(in->d[1]));
    NC_OUT(nc_arg_s8(-100.75));
    // Arguments that already have the parameter's type, or another narrow type.
    NC_OUT(nc_arg_u8(uc));
    NC_OUT(nc_arg_s8(sc));
    NC_OUT(nc_arg_c(c));
    NC_OUT(nc_arg_u16(us));
    NC_OUT(nc_arg_s16(sh));
    NC_OUT(nc_arg_b(b));
    NC_OUT(nc_arg_u8(sc));
    NC_OUT(nc_arg_s8(uc));
    NC_OUT(nc_arg_u16(sh));
    NC_OUT(nc_arg_s16(us));
    NC_OUT(nc_arg_u8(sh));
    NC_OUT(nc_arg_s8(us));
    NC_OUT(nc_arg_u16(sc));
    NC_OUT(nc_arg_b(sc));
    NC_OUT(nc_arg_b(us));
    NC_OUT(nc_arg_u8(b));
    NC_OUT(nc_arg_u8(in->uc));
    NC_OUT(nc_arg_s8(in->sc));
    NC_OUT(nc_arg_s16(in->sh));
    NC_OUT(nc_arg_u16(in->sc));
    NC_OUT(nc_arg_b(in->b));
    NC_OUT(nc_arg_u8(in->bf3));
    NC_OUT(nc_arg_s8(in->sbf5));
    NC_OUT(nc_arg_u16(in->sbf5));
    NC_OUT(nc_arg_b(in->bf3));
    NC_OUT(nc_arg_s8(in->ubf7));
    // Values of narrow type computed in a register.
    NC_OUT(nc_arg_u8((unsigned char)big));
    NC_OUT(nc_arg_s8((signed char)neg));
    NC_OUT(nc_arg_u16((unsigned short)lbig));
    NC_OUT(nc_arg_s16((short)lneg));
    NC_OUT(nc_arg_u8((signed char)neg));
    NC_OUT(nc_arg_s16((unsigned char)neg));
    NC_OUT(nc_arg_b((_Bool)big));
    NC_OUT(nc_arg_u8(uc = big + 2));
    NC_OUT(nc_arg_s8(sc = neg + 2));
    NC_OUT(nc_arg_u16(us = lbig + 2));
    NC_OUT(nc_arg_s16(sh = lneg + 2));
    NC_OUT(nc_arg_u8(uc += 0x7f));
    NC_OUT(nc_arg_s8(sc -= 0x7f));
    NC_OUT(nc_arg_u8(uc++));
    NC_OUT(nc_arg_u8(++uc));
    NC_OUT(nc_arg_s8(sc--));
    NC_OUT(nc_arg_s16(--sh));
    NC_OUT(nc_arg_u16(us++));
    NC_OUT(nc_arg_b(b = big));
    NC_OUT(nc_arg_s16(sh = uc = big));
    // Parameters widened inside the callee to 64 bits, to double, as an index, in comparisons and a switch.
    NC_OUT(nc_argl_u8(big));
    NC_OUT(nc_argl_s8(neg));
    NC_OUT(nc_argl_c(lneg));
    NC_OUT(nc_argl_u16(lbig));
    NC_OUT(nc_argl_s16(lneg));
    NC_OUT(nc_argl_b(big));
    NC_OUT(nc_argl_b(in->l[3]));
    NC_OUT(nc_argul_s8(neg));
    NC_OUT(nc_argul_s16(lneg));
    NC_OUT(nc_argd_u8(big));
    NC_OUT(nc_argd_s16(lneg));
    NC_OUT(nc_tab_u8(big));
    NC_OUT(nc_tab_u8(big + 1));
    NC_OUT(nc_tab_u8(lbig));
    NC_OUT(nc_tab_u8(0x1234));
    NC_OUT(nc_tab_u8(in->i[2]));
    NC_OUT(nc_tab_s8(neg));
    NC_OUT(nc_tab_s8(in->i[3]));
    NC_OUT(nc_tab_s8(0x17f));
    NC_OUT(nc_tab_b(big));
    NC_OUT(nc_tab_b(in->i[4]));
    NC_OUT(nc_tab_b(in->i[5]));
    NC_OUT(nc_tab_b(lbig << 8));
    NC_OUT(nc_cmp_u8(big, 0x34));
    NC_OUT(nc_cmp_u8(in->i[2], 255));
    NC_OUT(nc_cmp_s16(lneg, -32640));
    NC_OUT(nc_cmp_s16(in->i[7], 32767));
    NC_OUT(nc_sw_u8(big));
    NC_OUT(nc_sw_u8(neg));
    NC_OUT(nc_sw_u8(in->i[2]));
    NC_OUT(nc_sw_u8(in->i[4]));
    // Several narrow parameters at once, in registers, beside floating ones and on the stack.
    NC_OUT(nc_mix6(big, neg, lbig, lneg, big, neg));
    NC_OUT(nc_mix6(in->i[0], in->i[1], in->l[0], in->l[1], in->i[4], in->i[3]));
    NC_OUT(nc_mix6(big + 1, neg + 1, lbig + 1, lneg + 1, big & 0x200, neg - 1));
    NC_OUT(nc_mix6(0x1234, 0x1280, 0x12345678, 0x18000, 0x100, 0x17f));
    NC_OUT(nc_mix6(uc, sc, us, sh, b, c));
    NC_OUT(nc_mix6(nc_ret_u8(ubig), nc_ret_s8(neg), nc_ret_u16(ubig), nc_ret_s16(neg), nc_ret_b(ubig), nc_ret_c(big)));
    NC_OUT(nc_mix6_rev(neg, big, lneg, lbig, neg, big));
    // Without _Bool: variables, one or two computed arguments beside variables, constants in and out of range.
    NC_OUT(nc_mix5(big, neg, lbig, lneg, neg));
    NC_OUT(nc_mix5(in->i[0], in->i[1], in->l[0], in->l[1], in->i[3]));
    NC_OUT(nc_mix5(big + 1, neg, lbig, lneg, big));
    NC_OUT(nc_mix5(big + 1, neg + 1, lbig, lneg, big));
    NC_OUT(nc_mix5(big, neg, lbig + 1, lneg - 1, in->i[3]));
    NC_OUT(nc_mix5(in->i[0], in->i[1], lbig, lneg, neg));
    NC_OUT(nc_mix5(0x1234, 0x1280, 0x12345678, 0x18000, 0x17f));
    NC_OUT(nc_mix5(0x34, -0x80, 0xffff, -0x8000, 0x7f));
    NC_OUT(nc_mix5(uc, sc, us, sh, c));
    NC_OUT(nc_mix5(nc_ret_u8(ubig), nc_ret_s8(neg), nc_ret_u16(ubig), nc_ret_s16(neg), nc_ret_c(big)));
    NC_OUT(nc_stack5(1, 2, 3, 4, 5, 6, big, neg, lbig, lneg, neg));
    NC_OUT(nc_stack5(big, neg, 3, 4, 5, 6, big + 1, neg + 1, lbig + 1, lneg + 1, neg - 1));
    NC_OUT(nc_stack5(1, 2, 3, 4, 5, 6, 0x1234, 0x1280, 0x12345678, 0x18000, 0x17f));
    // Volatile and _Atomic objects wider than the parameter, read whole and then converted (narrow_width.c checks the
    // access widths).
    {
        static volatile int vol_i = 0x12345;
        static volatile long vol_l = 0x12348765L;
        static _Atomic int at_i = 0x1280;
        volatile int* vp = &vol_i;
        NC_OUT(nc_arg_u8(vol_i));
        NC_OUT(nc_arg_s16(vol_l));
        NC_OUT(nc_arg_s8(at_i));
        NC_OUT(nc_arg_u16(*vp));
        NC_OUT(nc_mix5(vol_i, at_i, vol_l, *vp, vol_i + 1));
    }
    NC_OUT(nc_mix6_rev(in->i[3], in->i[4], in->l[1], in->l[0], in->i[1], in->i[0]));
    NC_OUT(nc_fp_mix(in->d[0], big, 1.5f, lneg, big, in->d[1], neg));
    NC_OUT(nc_fp_mix(0.25, 0x1234, in->d[0], 0x18000, 256, 2.0, 0x1280));
    NC_OUT(nc_stack(1, 2, 3, 4, 5, 6, big, neg, lbig, lneg, big, neg));
    NC_OUT(nc_stack(in->l[0], 2, 3, 4, 5, 6, in->i[0], in->i[1], in->l[0], in->l[1], in->i[4], in->i[3]));
    NC_OUT(nc_stack(1, 2, 3, 4, 5, 6, 0x1234, 0x1280, 0x12345678, 0x18000, 0x100, 0x17f));
    NC_OUT(nc_stack(big, neg, 3, 4, 5, 6, big + 1, neg + 1, lbig + 1, lneg + 1, big & 0x200, neg - 1));
    NC_OUT(nc_stack(1, 2, 3, 4, 5, 6, uc, sc, us, sh, b, c));
    NC_OUT(nc_stack_fp(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 1, 2, 3, 4, 5, 6, lneg, 10.0f, big, big, neg));
    NC_OUT(nc_pair(pair, big, lneg, big));
    NC_OUT(nc_pair(pair, 0x1234, 0x18000, 0x100));
    NC_OUT(nc_small(small, neg, lbig));
    NC_OUT(nc_ptr(nc_longs, big, lneg));
    NC_OUT(nc_ptr(nc_longs, 0x1ff, 0x18001));
    NC_OUT(nc_one_long(big, big));
    NC_OUT(nc_one_long(lbig, lbig));
    // File-scope objects, elements and dereferences.
    {
        const int* pi = &in->i[0];
        const long* pl = &in->l[1];
        const signed char* ps = &in->sc;
        NC_OUT(nc_arg_u8(nc_g_int));
        NC_OUT(nc_arg_s16(nc_g_long));
        NC_OUT(nc_arg_u8(nc_g_ext));
        NC_OUT(nc_arg_u8(nc_g_u8));
        NC_OUT(nc_arg_s8(nc_g_s8));
        NC_OUT(nc_arg_s16(nc_g_s16));
        NC_OUT(nc_arg_u16(nc_g_s8));
        NC_OUT(nc_arg_u8(nc_g_arr[0]));
        NC_OUT(nc_arg_s16(nc_g_arr[1]));
        NC_OUT(nc_arg_b(nc_g_arr[2] & 6));
        NC_OUT(nc_arg_u8(*pi));
        NC_OUT(nc_arg_s16(*pl));
        NC_OUT(nc_arg_s8(*ps));
        NC_OUT(nc_arg_u8(pi[1]));
        NC_OUT(nc_arg_u16(*ps));
        NC_OUT(nc_mix6(nc_g_int, nc_g_long, nc_g_ext, *pl, nc_g_arr[2], *pi));
    }
    // Statements whose value is unused: the argument still converts.
    nc_store_u8(big);
    NC_OUT(nc_get_state());
    nc_store_s16(lneg);
    NC_OUT(nc_get_state());
    nc_store_b(in->i[4]);
    NC_OUT(nc_get_state());
    nc_store_u8(0x1234);
    NC_OUT(nc_get_state());
    nc_store_s16(in->l[0] + in->l[1]);
    NC_OUT(nc_get_state());
    // Variadic functions: the named parameters convert, the rest promote.
    NC_OUT(nc_var(big, lneg, big, 3, 1, 2, 3));
    NC_OUT(nc_var(0x1234, 0x18000, 0x100, 0));
    NC_OUT(nc_var(in->i[0], in->l[1], in->i[4], 2, uc, sc));
    NC_OUT(nc_var(big + 1, lneg + 1, big & 0x200, 4, sh, us, b, c));
    NC_OUT(nc_var1(neg, lbig, 2.5));
    NC_OUT(nc_var1(0x1280, 7L, in->d[0]));
    return n;
}

int nc_run_rets(const NcIn* in, long* out)
{
    int n = 0;
    unsigned a = in->u[0];
    unsigned odd = in->u[1];
    int c = in->i[5];
    int d = in->i[7];
    NcPair pair = { in->l[0], in->l[2] };

    // Stored into wider objects.
    int u8 = nc_ret_u8(a);
    int s8 = nc_ret_s8(c);
    int ch = nc_ret_c(in->i[0]);
    int u16 = nc_ret_u16(a);
    int s16 = nc_ret_s16(d);
    int bo = nc_ret_b(odd);
    long lu8 = nc_ret_u8(a);
    long ls8 = nc_ret_s8(c);
    long lu16 = nc_ret_u16(a);
    long ls16 = nc_ret_s16(d);
    long lbo = nc_ret_b(odd);
    unsigned long uls8 = nc_ret_s8(c);
    unsigned long uls16 = nc_ret_s16(d);
    unsigned us8 = nc_ret_s8(c);
    double du8 = nc_ret_u8(a);
    double ds16 = nc_ret_s16(d);
    float fs8 = nc_ret_s8(c);
    NC_OUT(u8);
    NC_OUT(s8);
    NC_OUT(ch);
    NC_OUT(u16);
    NC_OUT(s16);
    NC_OUT(bo);
    NC_OUT(lu8);
    NC_OUT(ls8);
    NC_OUT(lu16);
    NC_OUT(ls16);
    NC_OUT(lbo);
    NC_OUT(uls8 >> 8);
    NC_OUT(uls16 >> 8);
    NC_OUT(us8);
    NC_OUT(du8);
    NC_OUT(ds16);
    NC_OUT(fs8);
    // Assigned, not initialized, and compound.
    u8 = nc_ret_u8(a + 1);
    ls16 = nc_ret_s16(d - 1);
    NC_OUT(u8);
    NC_OUT(ls16);
    ls8 = 100;
    ls8 += nc_ret_s8(c);
    NC_OUT(ls8);
    lu8 = 1000;
    lu8 -= nc_ret_u8(a);
    NC_OUT(lu8);
    lu16 = 3;
    lu16 *= nc_ret_u16(a);
    NC_OUT(lu16);
    u16 = 0x70000;
    u16 |= nc_ret_u8(a);
    NC_OUT(u16);
    // Straight into an expression.
    NC_OUT(nc_ret_u8(a));
    NC_OUT(nc_ret_s8(c));
    NC_OUT(nc_ret_c(in->i[0]));
    NC_OUT(nc_ret_u16(a));
    NC_OUT(nc_ret_s16(d));
    NC_OUT(nc_ret_b(odd));
    NC_OUT(nc_ret_u8(a) == 17);
    NC_OUT(nc_ret_u8(a) + nc_ret_u8(a));
    NC_OUT(nc_ret_s8(c) < 0);
    NC_OUT(nc_ret_s8(c) + 1000L);
    NC_OUT(nc_ret_u16(a) == 257);
    NC_OUT(nc_ret_s16(d) == 32765);
    NC_OUT(nc_ret_s16(d) * 2L);
    NC_OUT(nc_ret_b(odd) == 1);
    NC_OUT(nc_ret_b(odd) + nc_ret_b(odd));
    NC_OUT(nc_ret_b(odd) ? 10 : 20);
    NC_OUT(nc_ret_b(odd + 1) ? 10 : 20);
    NC_OUT(!nc_ret_b(odd));
    NC_OUT(!nc_ret_u8(a + 239u));
    NC_OUT(!nc_ret_u16(0xffffu + a));
    NC_OUT(-nc_ret_u8(a));
    NC_OUT(~nc_ret_u16(a));
    NC_OUT(nc_ret_u8(a) << 4);
    NC_OUT(1L << nc_ret_u8(a + 3u));
    NC_OUT(nc_ret_s8(c) >> 1);
    NC_OUT(nc_ret_u8(a) / 3);
    NC_OUT(nc_ret_s16(d) % 1000);
    NC_OUT(1000000L / nc_ret_u8(a));
    NC_OUT(nc_ret_u8(a) & 0x1ff);
    NC_OUT(nc_ret_s8(c) ^ 0x1ff);
    NC_OUT(nc_ret_u8(a) > nc_ret_s8(c));
    NC_OUT(nc_ret_u8(a) && nc_ret_b(odd));
    NC_OUT(nc_ret_u8(a + 239u) || nc_ret_b(odd + 1));
    NC_OUT((long)nc_ret_s8(c));
    NC_OUT((unsigned long)nc_ret_s16(d) >> 4);
    NC_OUT((unsigned)nc_ret_s8(c));
    NC_OUT((double)nc_ret_u8(a) * 0.5);
    NC_OUT((unsigned short)nc_ret_s8(c));
    NC_OUT(sizeof(nc_ret_u8(a)) + sizeof(nc_ret_s16(d)) * 10 + sizeof(nc_ret_b(odd)) * 100);
    // As an index, a pointer offset, a condition, a switch value and a loop bound.
    NC_OUT(nc_longs[nc_ret_u8(a + 242u)]);
    NC_OUT(*(nc_longs + nc_ret_u8(a + 241u)));
    NC_OUT(nc_longs[nc_ret_b(odd)]);
    NC_OUT((nc_longs + 2)[nc_ret_s8(c + 0x80)]);
    if (nc_ret_b(odd))
    {
        NC_OUT(111);
    }
    else
    {
        NC_OUT(222);
    }
    if (nc_ret_u8(a + 239u))
    {
        NC_OUT(333);
    }
    else
    {
        NC_OUT(444);
    }
    if (nc_ret_s16(d) == 32765)
    {
        NC_OUT(555);
    }
    else
    {
        NC_OUT(666);
    }
    switch (nc_ret_u8(a))
    {
        case 17: NC_OUT(1700); break;
        case 273: NC_OUT(27300); break;
        default: NC_OUT(-1); break;
    }
    switch (nc_ret_s16(d))
    {
        case 32765: NC_OUT(3200); break;
        default: NC_OUT(-2); break;
    }
    {
        long loops = 0;
        for (int k = 0; k < nc_ret_u8(a + 240u + 5u); k += 1)
        {
            loops += 1;
            if (loops > 100)
            {
                break;
            }
        }
        NC_OUT(loops);
        loops = 0;
        while (nc_ret_b(odd + (unsigned)loops) && loops < 100)
        {
            loops += 1;
        }
        NC_OUT(loops);
    }
    // As arguments of other calls, by return statements of other types, and discarded.
    NC_OUT(nc_arg_u8(nc_ret_u8(a)));
    NC_OUT(nc_arg_s16(nc_ret_s8(c)));
    NC_OUT(nc_argl_s16(nc_ret_s16(d)));
    NC_OUT(nc_arg_b(nc_ret_u16(0xffffu + a)));
    NC_OUT(nc_one_long(nc_ret_s8(c), nc_ret_u16(a)));
    NC_OUT(nc_one_long(nc_ret_u8(a), 1));
    NC_OUT(nc_var(nc_ret_u16(a), nc_ret_u8(a), nc_ret_s8(c), 3, nc_ret_u8(a), nc_ret_s8(c), nc_ret_b(odd)));
    NC_OUT(nc_stack(nc_ret_u8(a), nc_ret_s8(c), nc_ret_u16(a), nc_ret_s16(d), nc_ret_b(odd), nc_ret_c(in->i[0]),
                    nc_ret_s16(d), nc_ret_u16(a), nc_ret_s8(c), nc_ret_u8(a), nc_ret_u8(a), nc_ret_u16(a)));
    NC_OUT(nc_wide_s8(in));
    NC_OUT(nc_wide_u16(in));
    NC_OUT(nc_wide_dbl(in));
    NC_OUT(nc_keep_b(in));
    NC_OUT(nc_chain_u8(in));
    NC_OUT(nc_chain_s16(in));
    NC_OUT(nc_chain_b(in));
    nc_ret_u8(a);
    (void)nc_ret_b(odd);
    // Results converted from other types inside the callee.
    NC_OUT(nc_ret_b_any(in->l[3]));
    NC_OUT(nc_ret_b_any(in->i[4]));
    NC_OUT(nc_ret_b_any(0));
    NC_OUT(nc_ret_b_dbl(in->d[2]));
    NC_OUT(nc_ret_b_dbl(in->d[3]));
    NC_OUT(nc_ret_b_ptr(in));
    NC_OUT(nc_ret_b_ptr((void*)0));
    NC_OUT(nc_ret_u8_long(in->l[0]));
    NC_OUT(nc_ret_s8_long(in->l[1]));
    NC_OUT(nc_ret_u16_long(in->l[0]));
    NC_OUT(nc_ret_s16_long(in->l[1]));
    NC_OUT(nc_ret_s16_dbl(in->d[1]));
    NC_OUT(nc_ret_u8_dbl(in->d[0]));
    NC_OUT(nc_ret_u8_many(1, 2, 3, 4, 5, 6, in->l[0], in->i[0]));
    NC_OUT(nc_ret_s8_var(3, in->i[0], in->i[1], in->i[6]));
    nc_set_state(in->l[1]);
    NC_OUT(nc_ret_s16_none());
    NC_OUT(nc_ret_u8_pair(pair));
    NC_OUT(nc_ret_b_narrow(in->i[4], 0));
    NC_OUT(nc_ret_b_narrow(in->i[0], in->l[1]));
    NC_OUT(nc_ret_u8_pass(in->i[0]));
    NC_OUT(nc_ret_s16_pass(in->l[1]));
    NC_OUT(nc_ret_b_pass(in->i[4]));
    NC_OUT(nc_ret_b_pass(in->l[3]) + nc_ret_b_pass(in->i[5]) * 2);
    return n;
}

static unsigned char nc_local_u8(unsigned short v)
{
    return v + 0x1f1;
}

static _Bool nc_local_b(short v)
{
    return v;
}

// Functions of this file alone: static, inline, without parameters, and declared before their definitions.
static inline signed char nc_inl_s8(int v)
{
    return v + 0x17f;
}

static inline long nc_inl_arg_u16(unsigned short v)
{
    return v;
}

static inline unsigned short nc_inl_void_u16(void)
{
    return nc_g_long + 0x7000;
}

static inline _Bool nc_inl_void_b(void)
{
    return nc_g_int;
}

static short nc_fwd_void_s16(void);
static long nc_fwd_arg_s8(signed char v, long w);
inline unsigned char nc_ext_inl_u8(long v)
{
    return v + 0x2ff;
}

int nc_run_decls(const NcIn* in, long* out)
{
    extern short nc_blk_ret_s16(int x);
    typedef unsigned short NcBlkU16;
    int nc_blk_arg_s8(signed char), nc_blk_arg_u16(NcBlkU16 v);
    long nc_blk_mix(unsigned char a, short b, _Bool c, long d, double e);
    int n = 0;
    int big = in->i[0];
    int neg = in->i[1];
    long lbig = in->l[0];
    long lneg = in->l[1];
    unsigned a = in->u[0];
    unsigned char (*unproto)() = nc_kr_ret_u8;
    static unsigned char bytes[8] = { 10, 20, 30, 40, 50, 60, 70, 80 };

    NC_OUT(nc_kr_ret_u8(a));
    NC_OUT(nc_kr_ret_s16(in->i[7]));
    NC_OUT(nc_kr_ret_b(in->l[3]));
    NC_OUT(nc_kr_ret_b(0L));
    NC_OUT(nc_kr_ret_u8(a) == 17);
    NC_OUT(nc_longs[nc_kr_ret_u8(a + 242u)]);
    NC_OUT(unproto(a));
    NC_OUT(unproto(a) + 1000L);
    NC_OUT(nc_kr_arg(big & 0xff, neg & 0x7f, 1));
    NC_OUT(nc_kr_arg(in->uc, in->sh, in->b));
    NC_OUT(nc_dl_ret_s8(in->i[5]));
    NC_OUT(nc_dl_ret_s8b(in->i[5]));
    NC_OUT(nc_dl_arg_u16(lbig));
    NC_OUT(nc_dl_arg_b(in->i[4]));
    NC_OUT(nc_q_ret_u16(a));
    NC_OUT(nc_blk_ret_s16(in->i[7]));
    // Functions declared only at block scope convert their arguments by those declarations too.
    NC_OUT(nc_blk_arg_s8(neg));
    NC_OUT(nc_blk_arg_s8(big + 1));
    NC_OUT(nc_blk_arg_u16(lbig));
    NC_OUT(nc_blk_arg_u16(0x12345));
    NC_OUT(nc_blk_mix(big, lneg, big, big, big));
    NC_OUT(nc_blk_mix(in->i[0], in->l[1], in->i[4], neg, a));
    {
        int nc_blk_arg_s16 = 7;
        {
            int nc_blk_arg_s16(short v);
            NC_OUT(nc_blk_arg_s16(lbig));
            NC_OUT(nc_blk_arg_s16(big * 0x1003));
        }
        NC_OUT(nc_blk_arg_s16 + 1);
    }
    NC_OUT(nc_std_u8(neg, lbig, big));
    NC_OUT(nc_std_u8(0x1280, 0x12345678, 0x100));
    NC_OUT(nc_std_s16(big, lneg));
    NC_OUT(nc_std_b(in->i[4], 0));
    NC_OUT(nc_std_b(big, neg));
    NC_OUT(*nc_ptr_ret(bytes, big + 3 - 0x34));
    NC_OUT(nc_ptr_ret(bytes, 0x105) - bytes);
    NC_OUT(nc_local_u8(lbig));
    NC_OUT(nc_local_b(in->i[6]));
    NC_OUT(nc_local_b(lneg) + nc_local_u8(nc_ret_u16(a)));
    NC_OUT(nc_inl_s8(big));
    NC_OUT(nc_longs[nc_inl_s8(big) & 3] + nc_inl_s8(neg));
    NC_OUT(nc_inl_arg_u16(lbig));
    NC_OUT(nc_inl_arg_u16(neg) + nc_inl_arg_u16(big * 3));
    NC_OUT(nc_inl_void_u16());
    NC_OUT(nc_inl_void_u16() + 1000000L);
    NC_OUT(nc_inl_void_b());
    NC_OUT(nc_fwd_void_s16());
    NC_OUT(nc_fwd_void_s16() * 3L);
    NC_OUT(nc_fwd_arg_s8(big, lbig));
    NC_OUT(nc_fwd_arg_s8(big + 0x4d, neg));
    NC_OUT(nc_ext_inl_u8(lbig));
    NC_OUT(nc_ext_inl_u8(neg) + (long)nc_ext_inl_u8(big));
    return n;
}

static short nc_fwd_void_s16(void)
{
    return nc_g_long + 0x1234;
}

static long nc_fwd_arg_s8(signed char v, long w)
{
    return v * 1000L + (w & 0xff);
}

extern inline unsigned char nc_ext_inl_u8(long v);

static long nc_call_cb(NcRetU8 cb, unsigned x)
{
    return cb(x);
}

static long nc_call_cb_arg(NcArgS16 cb, long x)
{
    return cb(x);
}

int nc_run_ptrs(const NcIn* in, long* out)
{
    int n = 0;
    const NcOps* ops = nc_ops();
    NcOps local = *ops;
    NcArgU8 arg_u8 = nc_arg_u8;
    NcArgS8 arg_s8 = nc_arg_s8;
    NcArgB arg_b = nc_arg_b;
    NcRetU8 ret_u8 = nc_ret_u8;
    NcRetS16 ret_s16 = nc_ret_s16;
    NcRetB ret_b = nc_ret_b;
    NcRetU8 arr[2] = { nc_pick_u8(0), nc_pick_u8(1) };
    int big = in->i[0];
    int neg = in->i[1];
    long lbig = in->l[0];
    long lneg = in->l[1];
    unsigned a = in->u[0];
    unsigned odd = in->u[1];

    // Arguments through pointers.
    NC_OUT(arg_u8(big));
    NC_OUT(arg_s8(neg));
    NC_OUT(arg_b(big));
    NC_OUT(arg_b(in->i[4]));
    NC_OUT((*arg_u8)(lbig));
    NC_OUT(arg_u8(0x1234));
    NC_OUT(arg_b(256));
    NC_OUT(ops->arg_u8(big));
    NC_OUT(ops->arg_s8(neg));
    NC_OUT(ops->arg_c(neg + 1));
    NC_OUT(ops->arg_u16(lbig));
    NC_OUT(ops->arg_s16(lneg));
    NC_OUT(ops->arg_b(in->l[3]));
    NC_OUT(ops->arg_b(in->i[4]));
    NC_OUT(local.arg_u16(in->l[0]));
    NC_OUT(local.arg_s16(0x18000));
    NC_OUT(ops->mix6(big, neg, lbig, lneg, big, neg));
    NC_OUT(ops->mix6(0x1234, 0x1280, 0x12345678, 0x18000, 0x100, 0x17f));
    NC_OUT(ops->stack(1, 2, 3, 4, 5, 6, big, neg, lbig, lneg, big, neg));
    NC_OUT(local.stack(1, 2, 3, 4, 5, 6, 0x1234, 0x1280, 0x12345678, 0x18000, 0x100, 0x17f));
    NC_OUT(nc_call_cb_arg(nc_arg_s16, lneg));
    NC_OUT(nc_call_cb_arg(ops->arg_s16, lbig));
    // Results through pointers.
    NC_OUT(ret_u8(a));
    NC_OUT(ret_s16(in->i[7]));
    NC_OUT(ret_b(odd));
    NC_OUT((*ret_u8)(a) == 17);
    NC_OUT(ops->ret_u8(a));
    NC_OUT(ops->ret_s8(in->i[5]));
    NC_OUT(ops->ret_c(big));
    NC_OUT(ops->ret_u16(a));
    NC_OUT(ops->ret_s16(in->i[7]));
    NC_OUT(ops->ret_b(odd));
    NC_OUT(ops->ret_b(odd) ? 10 : 20);
    NC_OUT(ops->ret_u8(a) + ops->ret_s8(in->i[5]) * 1000L);
    NC_OUT(local.ret_u16(a) == 257);
    NC_OUT(arr[0](a));
    NC_OUT(arr[1](a));
    NC_OUT(nc_pick_u8(1)(a + 1));
    NC_OUT(nc_pick_s16(1)(in->i[5]));
    NC_OUT(nc_pick_s16(0)(in->i[7]) * 2L);
    NC_OUT(nc_call_cb(nc_ret_u8, a));
    NC_OUT(nc_call_cb(arr[1], a));
    NC_OUT(nc_longs[ops->ret_u8(a + 241u)]);
    if (ops->ret_b(odd))
    {
        NC_OUT(777);
    }
    else
    {
        NC_OUT(888);
    }
    NC_OUT((odd ? nc_ret_u8 : arr[1])(a));
    NC_OUT((a == 1 ? arg_u8 : ops->arg_u8)(big));
    NC_OUT(((NcRetS16)(void*)ops->ret_s16)(in->i[7]));
    NC_OUT(((unsigned char (*)(unsigned))ret_u8)(a) + 1000L);
    NC_OUT(((int (*)(signed char))arg_s8)(neg));
    if (ops->ret_s8(in->i[5]) < 0 && ret_u8(a) == 17 && !ops->ret_b(odd + 1))
    {
        NC_OUT(999);
    }
    else
    {
        NC_OUT(-999);
    }
    NC_OUT(ops->arg_u8(ops->ret_u8(a)));
    NC_OUT(ops->arg_s16(ops->ret_s8(in->i[5])));
    return n;
}

// This file's own callees, widening their parameters and computing results in wider types.
int nc_back_arg_u8(unsigned char v)
{
    return v;
}

int nc_back_arg_s8(signed char v)
{
    return v;
}

int nc_back_arg_c(char v)
{
    return v;
}

int nc_back_arg_u16(unsigned short v)
{
    return v;
}

int nc_back_arg_s16(short v)
{
    return v;
}

int nc_back_arg_b(_Bool v)
{
    return v;
}

unsigned char nc_back_ret_u8(unsigned x)
{
    return x + 17u;
}

signed char nc_back_ret_s8(int x)
{
    return x + 1;
}

char nc_back_ret_c(int x)
{
    return x - 3;
}

unsigned short nc_back_ret_u16(unsigned x)
{
    return x + 0x10001u;
}

short nc_back_ret_s16(int x)
{
    return x - 2;
}

_Bool nc_back_ret_b(unsigned x)
{
    return x & 1u;
}

long nc_back_mix6(unsigned char a, signed char b, unsigned short c, short d, _Bool e, char f)
{
    return a + 3L * b + 5L * c + 7L * d + 11L * e + 13L * f;
}

long nc_back_stack(long r1, long r2, long r3, long r4, long r5, long r6, unsigned char a, signed char b, unsigned short c, short d, _Bool e, char f)
{
    return r1 + r2 + r3 + r4 + r5 + r6 + a + 3L * b + 5L * c + 7L * d + 11L * e + 13L * f;
}

long nc_back_packed_args(enum NcPackedU8 a, enum NcPackedS8 b, enum NcPackedU16 c, long r4, long r5, long r6, enum NcPackedU8 s1, enum NcPackedS8 s2)
{
    return a + 3L * b + 5L * c + r4 + r5 + r6 + 7L * s1 + 11L * s2;
}

enum NcPackedU8 nc_back_packed_ret_u8(unsigned x)
{
    return x + 0x101u;
}

enum NcPackedS8 nc_back_packed_ret_s8(int x)
{
    return x - 0x181;
}

NcPacked nc_back_packed_struct(NcPacked v, const NcPacked* from)
{
    v.a += from->a;
    v.b -= from->b;
    v.c += from->c;
    v.after = from->before;
    return v;
}

static long nc_packed_there(const NcIn* in)
{
    const NcPacked one = { 1, NC_PACKED_U8, NC_PACKED_S8, NC_PACKED_U16, 2 };
    const NcPacked two = nc_packed_struct(one, &one);
    long sum = nc_packed_args((enum NcPackedU8)in->uc, (enum NcPackedS8)in->sc, (enum NcPackedU16)in->us, 1, 2, 3, NC_PACKED_U8, NC_PACKED_S8);
    sum = sum * 3 + nc_packed_ret_u8(in->uc) + 1000L * nc_packed_ret_s8(in->sc);
    sum = sum * 3 + two.before + 10L * two.a + 10000L * two.b + 10000000L * two.c + two.after;
    return sum * 3 + nc_packed_ret_u16(in->us);
}

int nc_run_back(const NcIn* in, long* out)
{
    int n = 0;
    const NcOps back = {
        .arg_u8 = nc_back_arg_u8,
        .arg_s8 = nc_back_arg_s8,
        .arg_c = nc_back_arg_c,
        .arg_u16 = nc_back_arg_u16,
        .arg_s16 = nc_back_arg_s16,
        .arg_b = nc_back_arg_b,
        .ret_u8 = nc_back_ret_u8,
        .ret_s8 = nc_back_ret_s8,
        .ret_c = nc_back_ret_c,
        .ret_u16 = nc_back_ret_u16,
        .ret_s16 = nc_back_ret_s16,
        .ret_b = nc_back_ret_b,
        .mix6 = nc_back_mix6,
        .stack = nc_back_stack,
    };
    NC_OUT(nc_apply_args(&back, in));
    NC_OUT(nc_apply_rets(&back, in));
    NC_OUT(nc_apply_args(nc_ops(), in));
    NC_OUT(nc_apply_rets(nc_ops(), in));
    NC_OUT(nc_direct_back(in));
    NC_OUT(nc_packed_there(in));
    NC_OUT(nc_packed_direct(in));
    return n;
}
