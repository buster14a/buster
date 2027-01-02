// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Direct jump-chain threading and redundant jump-to-next elimination (#7057): threads chains, drops redundant jumps,
// and preserves PHIs, float OEQ/UNE NaN behavior, switch jump tables, computed gotos, and address-taken blocks.
#include "pairs.h"

// Multi-hop goto chain: conditional branch should jump straight to the final block with no JMP trampolines.
// CODE chain_goto jumps<=1
long F(chain_goto)(int* p, int* q, long n, long k)
{
    long r = p[0];
    if (k == 0)
    {
        goto l1;
    }
    r += n + 7;
    goto l2;
l1:
    goto l2;
l2:
    goto l3;
l3:
    goto l4;
l4:
    return r + 1;
}

// Nested if-else joins inside a loop (modeled on whereInterstageHeuristic): trailing empty merge jumps vanish.
// CODE nested_if_join jumps<=6
long F(nested_if_join)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        long v = p[i];
        if ((v & 1) != 0)
        {
            if ((v & 2) != 0)
            {
                if ((k & 1) != 0)
                {
                    p[i] = (int)(v ^ 5);
                }
            }
        }
        s += p[i];
    }
    return s;
}

// Loop with break and continue cascades (modeled on sqlite3StrICmp / parseModifier).
// CODE loop_break_cascade jumps<=4
long F(loop_break_cascade)(int* p, int* q, long n, long k)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        long v = p[i];
        if (v == (int)k)
        {
            break;
        }
        if ((v & 3) == 0)
        {
            continue;
        }
        if (v < 0)
        {
            s -= v;
        }
        else
        {
            s += v;
        }
    }
    return s;
}

// Conditional branch around an inner constant-false if (modeled on unixFileControl): B1 leaves dead constants in the
// outer taken block, K-LiveDCE empties it, and wf_ke_clean_jumps drops the resulting jcc-to-next.
// CODE dead_block_jcc branches==0 jumps==0
long F(dead_block_jcc)(int* p, int* q, long n, long k)
{
    long r = p[0] + n;
    if (k > 3)
    {
        if (sizeof(void*) == 4)
        {
            p[0] = (int)k;
        }
    }
    return r + 11;
}

// Conditional branch whose taken and fallthrough arms reach the same target (jcc L; jmp L).
// CODE same_target_jcc branches==0 jumps==0
long F(same_target_jcc)(int* p, int* q, long n, long k)
{
    long r = p[0];
    if (k > 0)
    {
        goto done;
    }
    else
    {
        goto done;
    }
done:
    return r + n;
}

// Single-jump branch inversion (jcc L1; jmp L2; L1: -> jcc !cc, L2; L1:).
// CODE invert_jcc_jmp jumps<=1
long F(invert_jcc_jmp)(int* p, int* q, long n, long k)
{
    if (k > 0)
    {
        goto skip;
    }
    p[0] = (int)(n + 3);
skip:
    return (long)p[0] + k;
}

// Float OEQ/UNE (2-JCC sequences) through forwarding labels, exercising NaN, +0.0/-0.0, <, >.
// CODE float_oeq_une jumps<=14
long F(float_oeq_une)(int* p, int* q, long n, long k)
{
    double a = (k & 3) == 0 ? 0.0 / 0.0 : (double)(p[0] & 3);
    double b = (k & 3) == 1 ? -0.0 : (double)(n & 3);
    long r = 0;
    if (a == b)
    {
        goto eq_mid;
    }
    r += 10;
    goto eq_done;
eq_mid:
    goto eq_done;
eq_done:
    if (a != b)
    {
        goto ne_mid;
    }
    r += 100;
    goto ne_done;
ne_mid:
    goto ne_done;
ne_done:
    return r + (a == b ? 1 : 0) + (a != b ? 2 : 0);
}

// Small binary-search switch with forwarding cases and empty breaks.
// CODE switch_search jumps<=10
long F(switch_search)(int* p, int* q, long n, long k)
{
    long r = p[0];
    switch ((int)(k & 7))
    {
        case 0:
            goto fwd1;
        case 1:
            r += 10;
            goto fwd2;
        case 2:
            r += 20;
            break;
        case 3:
            goto fwd2;
        case 5:
            r -= 5;
            break;
        default:
            goto fwd1;
    }
    goto out;
fwd1:
    goto fwd2;
fwd2:
    r += n;
out:
    return r;
}

// Dense >=48-case switch (triggers wf_ke_table jump table) with forwarding labels in table entries.
long F(switch_table)(int* p, int* q, long n, long k)
{
    long r = p[0];
    int sel = (int)((unsigned long)k % 56);
    switch (sel)
    {
        case 0: case 1: case 2: case 3: goto c_fwd;
        case 4: r += 4; break;
        case 5: r += 5; goto c_fwd;
        case 6: r += 6; break;
        case 7: r += 7; break;
        case 8: r += 8; goto c_fwd2;
        case 9: r += 9; break;
        case 10: r += 10; break;
        case 11: r += 11; break;
        case 12: r += 12; break;
        case 13: r += 13; break;
        case 14: r += 14; break;
        case 15: r += 15; break;
        case 16: r += 16; break;
        case 17: r += 17; break;
        case 18: r += 18; break;
        case 19: r += 19; break;
        case 20: r += 20; break;
        case 21: r += 21; break;
        case 22: r += 22; break;
        case 23: r += 23; break;
        case 24: r += 24; goto c_fwd;
        case 25: r += 25; break;
        case 26: r += 26; break;
        case 27: r += 27; break;
        case 28: r += 28; break;
        case 29: r += 29; break;
        case 30: r += 30; break;
        case 31: r += 31; break;
        case 32: r += 32; break;
        case 33: r += 33; break;
        case 34: r += 34; break;
        case 35: r += 35; break;
        case 36: r += 36; break;
        case 37: r += 37; break;
        case 38: r += 38; break;
        case 39: r += 39; break;
        case 40: r += 40; break;
        case 41: r += 41; break;
        case 42: r += 42; break;
        case 43: r += 43; break;
        case 44: r += 44; break;
        case 45: r += 45; break;
        case 46: r += 46; break;
        case 47: r += 47; break;
        case 48: r += 48; break;
        case 49: r += 49; break;
        case 50: r += 50; goto c_fwd2;
        case 51: r += 51; break;
        case 52: goto c_mid;
        default: r -= 1; break;
    }
    return r + n;
c_fwd:
    goto c_fwd2;
c_mid:
    r += 77;
c_fwd2:
    return r + n * 2;
}

// Critical-edge PHI parallel-copy swaps: edge move blocks must never be skipped by jump threading.
long F(phi_edge_swap)(int* p, int* q, long n, long k)
{
    long a = p[0];
    long b = p[1];
    long c = k;
    for (int i = 0; i < n; i += 1)
    {
        if (((a ^ i) & 1) != 0)
        {
            long t = a;
            a = b;
            b = c;
            c = t + p[i];
        }
        else
        {
            long t = b;
            b = a + 1;
            a = t ^ p[i];
        }
    }
    return a * 3 + b * 5 + c * 7;
}

// Computed goto + address-taken forwarding block: direct jump may thread past l1, while indirect dispatch and distinct labels stay intact.
long F(computed_goto_keep)(int* p, int* q, long n, long k)
{
    static void* const tbl[4] = { &&l0, &&l1, &&l2, &&l3 };
    long r = p[0];
    if ((k & 4) != 0)
    {
        goto l1;
    }
    if (&&l0 == &&l2 || &&l0 == &&l3 || &&l2 == &&l3)
    {
        return -99999;
    }
    goto *tbl[k & 3];
l0:
    r += 100;
    goto l3;
l1:
    goto l3;
l2:
    r += 200;
    goto l3;
l3:
    return r + n;
}

// Interior return plus external calls (exercises callee-saved registers and .eh_frame unwinding after jump cleanup).
long F(unwind_mid_ret)(int* p, int* q, long n, long k)
{
    long a = outside(k);
    long b = outside(n);
    if ((k & 1) != 0)
    {
        goto early;
    }
    if ((n & 1) != 0)
    {
        long c = outside(p[0]);
        p[1] = (int)(a + b + c);
        goto late;
    }
    goto late;
early:
    return a - b;
late:
    return a + b + p[1];
}

EACH(chain_goto)
EACH(nested_if_join)
EACH(loop_break_cascade)
EACH(dead_block_jcc)
EACH(same_target_jcc)
EACH(invert_jcc_jmp)
EACH(float_oeq_une)
EACH(switch_search)
EACH(switch_table)
EACH(phi_edge_swap)
EACH(computed_goto_keep)
EACH(unwind_mid_ret)

#ifdef CALLER
int main(void)
{
    static const Pair pairs[] = {
        { "chain_goto", chain_goto, clang_chain_goto, 0 },
        { "nested_if_join", nested_if_join, clang_nested_if_join, 0 },
        { "loop_break_cascade", loop_break_cascade, clang_loop_break_cascade, 0 },
        { "dead_block_jcc", dead_block_jcc, clang_dead_block_jcc, 0 },
        { "same_target_jcc", same_target_jcc, clang_same_target_jcc, 0 },
        { "invert_jcc_jmp", invert_jcc_jmp, clang_invert_jcc_jmp, 0 },
        { "float_oeq_une", float_oeq_une, clang_float_oeq_une, 0 },
        { "switch_search", switch_search, clang_switch_search, 0 },
        { "switch_table", switch_table, clang_switch_table, 0 },
        { "phi_edge_swap", phi_edge_swap, clang_phi_edge_swap, 0 },
        { "computed_goto_keep", computed_goto_keep, clang_computed_goto_keep, 0 },
        { "unwind_mid_ret", unwind_mid_ret, clang_unwind_mid_ret, 0 },
    };
    return pairs_run(pairs, (int)(sizeof(pairs) / sizeof(pairs[0])));
}
#endif
