// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Counted loops with a periodic part and totals that need never repeat. Runs on B1 homes just before B2.
//
// Let F be one turn on the vector of homes, including the counter but excluding the exit test. wf_period_transfer
// finds tests C and a matrix N. For d passing C, all loads agree and F(x+d) = F(x) + d + Nd on taken turns.
// wf_period_close adds C(Nd) and N^2 d = 0. So if a real run goes from x to x+d in p turns and d passes the
// tests, the next p turns add d + p Nd, the next d + 2p Nd, etc. wf_period_jump writes all homes together:
//     F^(q*p)(x) = x + q d + choose(q,2) p Nd.
// For x[h] % m with arbitrary m, the extra guards in wf_period_build and wf_period_jump restrict the
// proof to the non-wrapping interval traversed by that home. Other coordinates may wrap independently.
// The arithmetic of each coordinate is modulo its own width. Nothing is guessed from samples. A miss continues
// from the current homes. No replay, extra input loads, hash table, or assumptions about a table's contents.
//
// wf_period_shape checks the control flow. wf_period_build keeps the original loop as the short path and tail.
// The copy lives only through code generation. A refusal, including a full table, leaves B1 alone.
#pragma once

#define BUSTER_WF_PERIOD_HOMES 8u
#define BUSTER_WF_PERIOD_ROWS 128u
#define BUSTER_WF_PERIOD_TESTS 16u
#define BUSTER_WF_PERIOD_EXTRA 320u
#define BUSTER_WF_PERIOD_BLOCKS 8u
#define BUSTER_WF_PERIOD_BUDGET_SHIFT 5u

// One lane per coordinate of d. Every operation on a row acts on all possible home differences at once.
typedef uint64_t WfPeriodRow __attribute__((ext_vector_type(BUSTER_WF_PERIOD_HOMES)));

typedef struct WfPeriodTest WfPeriodTest;
struct WfPeriodTest
{
    WfPeriodRow row;
    uint32_t bits;
};

typedef struct WfPeriod WfPeriod;
struct WfPeriod
{
    const WfOptFunc* src;
    uint32_t initial[BUSTER_WF_PERIOD_HOMES];
    uint32_t iv;
    uint32_t bound;
    uint32_t pred;
    bool down;
    bool table_or_rem;
    uint32_t written; // homes already changed since the start of this turn
    uint32_t modulus; // invariant operand of one unsigned remainder, or VAL_NONE
    uint32_t dividend; // the home it reads on entry to the turn
    WfPeriodRow change[BUSTER_WF_PERIOD_HOMES];
    WfPeriodTest tests[BUSTER_WF_PERIOD_TESTS];
    uint32_t count;
    uint32_t fixed; // period known from the counter, in turns (0 when not a fixed power of two)
    bool direct; // the period is the runtime divisor of the non-wrapping counter
    uint32_t equal; // homes whose whole value is known to repeat on a match
    bool drift;
};

static uint64_t wf_period_mask(uint32_t bits)
{
    return UINT64_MAX >> (64u - bits);
}

static WfPeriodRow wf_period_unit(uint32_t h)
{
    WfPeriodRow row = 0;
    row[h] = 1u;
    return row;
}

static uint32_t wf_period_nonzero(WfPeriodRow row)
{
    return (uint32_t)_mm512_test_epi64_mask((__m512i)row, (__m512i)row);
}

static uint32_t wf_period_end(const WfOptBlock* bb)
{
    return bb->inst_off + bb->inst_count - 1u;
}

static bool wf_period_const(const WfOptFunc* fn, uint32_t v)
{
    return v < fn->inst_count && fn->insts[v].op == WF_IR_OP_ICONST;
}

// Initially take a straight entry, a pre-test, a straight body (possibly a separate increment) and a return
// block. No phi edge may acquire a new predecessor. All state across iterations must be initialized homes.
static bool wf_period_shape(WfPeriod* p)
{
    const WfOptFunc* const fn = p->src;
    const WfOptBlock* const bb = fn->blocks;
    const uint32_t n = fn->block_count;
    const uint32_t ni = fn->inst_count;
    const uint32_t nh = fn->home_count;
    const uint32_t exit = n - 1u;
    bool ok = bb[0].hw_count == nh &&
              (fn->flags & (BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB | BUSTER_WF_IR_FN_HAS_INDIRECT_BR)) == 0u;
    for (uint32_t b = 0u; ok && b < n; b += 1u)
    {
        const WfOptInst* const term = &fn->insts[wf_period_end(&bb[b])];
        ok = bb[b].phi_count == 0u;
        if (b == 1u)
        {
            ok = ok && term->op == WF_IR_OP_COND_BR && term->op1 == 2u && term->op2 == exit &&
                 term->op0 >= bb[b].inst_off && term->op0 < wf_period_end(&bb[b]);
        }
        else if (b == exit)
        {
            ok = ok && term->op == WF_IR_OP_RET;
        }
        else
        {
            const uint32_t dst = b + 1u == exit ? 1u : b + 1u;
            ok = ok && term->op == WF_IR_OP_BR && wf_ir_aux_lo(fn->aux[wf_period_end(&bb[b])].imm_u64) == dst;
        }
    }
    uint32_t seen = 0u;
    for (uint32_t k = 0u; ok && k < nh; k += 1u)
    {
        const WfOptHomeWrite w = fn->home_writes[bb[0].hw_off + k];
        const uint8_t ty = fn->home_tys[w.home];
        ok = (ty == WF_IR_TY_I32 || ty == WF_IR_TY_I64) && w.val < wf_period_end(bb) && fn->insts[w.val].op != WF_IR_OP_UNDEF;
        seen |= 1u << w.home;
        p->initial[w.home] = w.val;
    }
    ok = ok && seen == (1u << nh) - 1u;
    if (ok)
    {
        const uint32_t ci = fn->insts[wf_period_end(&bb[1])].op0;
        const WfOptInst* const cmp = &fn->insts[ci];
        p->iv = cmp->op0 - ni;
        p->bound = cmp->op1;
        p->pred = wf_ir_aux_lo(fn->aux[ci].imm_u64);
        ok = cmp->op == WF_IR_OP_ICMP && p->iv < nh && (p->bound < wf_period_end(bb) || wf_period_const(fn, p->bound));
    }
    uint32_t writes = 0u;
    for (uint32_t b = 1u; ok && b < exit; b += 1u)
    {
        for (uint32_t k = 0u; ok && k < bb[b].hw_count; k += 1u)
        {
            const WfOptHomeWrite w = fn->home_writes[bb[b].hw_off + k];
            if (w.home == p->iv)
            {
                writes += 1u;
                ok = w.val >= bb[b].inst_off && w.val < wf_period_end(&bb[b]);
                if (ok)
                {
                    const WfOptInst step = fn->insts[w.val];
                    p->down = step.op == WF_IR_OP_SUB;
                    ok = (step.op == WF_IR_OP_ADD || p->down) && step.op0 == ni + p->iv &&
                         wf_period_const(fn, step.op1) && fn->aux[step.op1].imm_u64 == 1u;
                }
            }
        }
    }
    const bool direction = p->down ? p->pred == WF_IR_ICMP_UGT || p->pred == WF_IR_ICMP_SGT
                                   : p->pred == WF_IR_ICMP_ULT || p->pred == WF_IR_ICMP_SLT;
    return ok && writes == 1u && (direction || p->pred == WF_IR_ICMP_NE);
}

// Require row*d == 0 mod 2^bits. Remove a common power of two and coalesce the same test at several widths.
// In particular an index may be masked, truncated, shifted to bytes, and then used at more than one load.
static bool wf_period_require(WfPeriod* p, WfPeriodRow row, uint32_t bits)
{
    bool ok = bits <= 64u;
    if (ok && bits != 0u)
    {
        row &= wf_period_mask(bits);
        const uint64_t any = (uint64_t)_mm512_reduce_or_epi64((__m512i)row);
        if (any != 0u)
        {
            const uint32_t scale = (uint32_t)__builtin_ctzll(any);
            bits -= scale;
            row >>= scale;
            uint32_t k = 0u;
            for (; k < p->count; k += 1u)
            {
                const WfPeriodTest t = p->tests[k];
                const uint64_t mask = wf_period_mask(bits < t.bits ? bits : t.bits);
                if (wf_period_nonzero((row - t.row) & mask) == 0u || wf_period_nonzero((row + t.row) & mask) == 0u)
                {
                    break;
                }
            }
            ok = k < BUSTER_WF_PERIOD_TESTS;
            if (ok && (k == p->count || bits > p->tests[k].bits))
            {
                p->tests[k].row = row;
                p->tests[k].bits = bits;
                p->count += k == p->count;
            }
        }
    }
    return ok;
}

static uint32_t wf_period_bits(const WfOptFunc* fn, uint32_t v)
{
    return wf_ir_type_bits(v < fn->inst_count ? fn->insts[v].ty : fn->home_tys[v - fn->inst_count]);
}

// For a nonlinear operation, equal inputs suffice. For an AND with a constant mask only the bits through
// its highest one need agree. A widening conversion must first prove equality in the narrower ring.
static bool wf_period_transfer(WfPeriod* p, WfPeriodRow* rows, uint32_t i)
{
    const WfOptFunc* const fn = p->src;
    const WfOptInst s = fn->insts[i];
    const uint32_t a = s.op0;
    const uint32_t b = s.op1;
    const uint32_t n = s.op < WF_IR_OP_COUNT ? wf_ir_op_operand_count_tbl[s.op] : 0u;
    const uint32_t end = fn->inst_count + fn->home_count;
    WfPeriodRow z = 0;
    bool ok = ((s.ty >= WF_IR_TY_I1 && s.ty <= WF_IR_TY_I64) || s.ty == WF_IR_TY_PTR) &&
              (n == 0u || a < end) && (n < 2u || b < end);
    if (ok)
    {
        const WfPeriodRow x = n != 0u ? rows[a] : (WfPeriodRow)0;
        const WfPeriodRow y = n >= 2u ? rows[b] : (WfPeriodRow)0;
        switch (s.op)
        {
            case WF_IR_OP_ICONST:
            case WF_IR_OP_SYMADDR:
                break;
            case WF_IR_OP_ADD:
                z = x + y;
                break;
            case WF_IR_OP_SUB:
                z = x - y;
                break;
            case WF_IR_OP_NOT:
            case WF_IR_OP_NEG:
                z = -x;
                break;
            case WF_IR_OP_TRUNC:
                z = x;
                break;
            case WF_IR_OP_MUL:
            case WF_IR_OP_SHL:
            case WF_IR_OP_AND:
                if (wf_period_const(fn, b) || (s.op != WF_IR_OP_SHL && wf_period_const(fn, a)))
                {
                    const bool rhs = wf_period_const(fn, b);
                    const WfPeriodRow r = rhs ? x : y;
                    const uint32_t bits = wf_ir_type_bits(s.ty);
                    const uint64_t value = fn->aux[rhs ? b : a].imm_u64 & wf_period_mask(bits);
                    if (s.op == WF_IR_OP_AND)
                    {
                        ok = value == 0u || wf_period_require(p, r, 64u - (uint32_t)__builtin_clzll(value));
                    }
                    else if (s.op == WF_IR_OP_MUL)
                    {
                        z = r * value;
                    }
                    else if (value < bits)
                    {
                        z = r << value;
                    }
                    else
                    {
                        ok = false;
                    }
                }
                else
                {
                    ok = wf_period_require(p, x, wf_period_bits(fn, a)) && wf_period_require(p, y, wf_period_bits(fn, b));
                }
                break;
            case WF_IR_OP_LOAD:
                p->table_or_rem = true;
                ok = s.flags == 0u && s.ty != WF_IR_TY_PTR && wf_period_require(p, x, 64u);
                break;
            case WF_IR_OP_UREM:
            {
                p->table_or_rem = true;
                const uint32_t bits = wf_ir_type_bits(s.ty);
                const uint64_t m = wf_period_const(fn, b) ? fn->aux[b].imm_u64 & wf_period_mask(bits) : 0u;
                // A direct home read before any assignment. Test its residue instead of demanding that
                // the entire word repeat. A second unrelated remainder still takes the ordinary rule.
                if (m != 0u && (m & (m - 1u)) == 0u)
                {
                    ok = wf_period_require(p, x, (uint32_t)__builtin_ctzll(m));
                }
                else if (a >= fn->inst_count && (p->written & (1u << (a - fn->inst_count))) == 0u &&
                         (b < wf_period_end(fn->blocks) || wf_period_const(fn, b)) &&
                         (p->modulus == BUSTER_WF_IR_VAL_NONE || (p->dividend == a - fn->inst_count && p->modulus == b)))
                {
                    p->dividend = a - fn->inst_count;
                    p->modulus = b;
                }
                else
                {
                    ok = wf_period_require(p, x, wf_period_bits(fn, a)) && wf_period_require(p, y, wf_period_bits(fn, b));
                }
                break;
            }
            case WF_IR_OP_SEXT:
            case WF_IR_OP_ZEXT:
                ok = wf_period_require(p, x, wf_period_bits(fn, a));
                break;
            case WF_IR_OP_PTRADD:
            case WF_IR_OP_XOR:
            case WF_IR_OP_OR:
            case WF_IR_OP_LSHR:
            case WF_IR_OP_ASHR:
            case WF_IR_OP_ICMP:
            case WF_IR_OP_UDIV:
                ok = wf_period_require(p, x, wf_period_bits(fn, a)) && wf_period_require(p, y, wf_period_bits(fn, b));
                break;
            default:
                ok = false;
                break;
        }
    }
    rows[i] = z;
    return ok;
}

// Substitute Nd into a test on d. A nonzero coefficient from a narrower home cannot reach a wider
// result by this analysis: conversions that extend require equality and emit a zero row.
static WfPeriodRow wf_period_compose(const WfPeriod* p, WfPeriodRow row)
{
    WfPeriodRow out = 0;
    uint32_t mask = wf_period_nonzero(row);
    while (mask != 0u)
    {
        const uint32_t h = (uint32_t)__builtin_ctz(mask);
        out += p->change[h] * row[h];
        mask &= mask - 1u;
    }
    return out;
}

static bool wf_period_close(WfPeriod* p)
{
    const WfOptFunc* const fn = p->src;
    // The residue may move only by the same displacement on every repetition of the observed period.
    bool ok = p->modulus == BUSTER_WF_IR_VAL_NONE ||
              wf_period_require(p, p->change[p->dividend], wf_ir_type_bits(fn->home_tys[p->dividend]));
    const uint32_t inputs = p->count;
    for (uint32_t i = 0u; ok && i < inputs; i += 1u)
    {
        const WfPeriodTest t = p->tests[i];
        ok = wf_period_require(p, wf_period_compose(p, t.row), t.bits);
    }
    for (uint32_t h = 0u; ok && h < fn->home_count; h += 1u)
    {
        ok = wf_period_require(p, wf_period_compose(p, p->change[h]), wf_ir_type_bits(fn->home_tys[h]));
    }

    // A unit-step unsigned counter bounded by < or > never wraps. For i % m its period is m, even when
    // m comes from the caller. A != loop may wrap, and a signed counter may cross zero.
    p->direct = p->modulus != BUSTER_WF_IR_VAL_NONE && p->dividend == p->iv && p->count == 0u &&
                (p->pred == WF_IR_ICMP_ULT || p->pred == WF_IR_ICMP_UGT);
    // Only the counter advances by a known amount. If no other key remains there is no need to search.
    p->fixed = p->modulus == BUSTER_WF_IR_VAL_NONE ? 1u : 0u;
    uint32_t terms = 0u;
    for (uint32_t i = 0u; ok && i < p->count; i += 1u)
    {
        const WfPeriodTest t = p->tests[i];
        const uint32_t homes = wf_period_nonzero(t.row);
        terms += (uint32_t)__builtin_popcount(homes);
        if (homes == (1u << p->iv))
        {
            // An unmasked array walk can't have a useful period. Keep that loop unchanged.
            if (t.bits > 24u)
            {
                ok = false;
            }
            else if (p->fixed != 0u && (1u << t.bits) > p->fixed)
            {
                p->fixed = 1u << t.bits;
            }
        }
        else
        {
            p->fixed = 0u;
            if ((homes & (homes - 1u)) == 0u)
            {
                const uint32_t h = (uint32_t)__builtin_ctz(homes);
                if (t.bits == wf_ir_type_bits(fn->home_tys[h]))
                {
                    p->equal |= homes;
                }
            }
        }
    }
    // A wide, purely arithmetic recurrence seldom repeats. Avoid adding a search loop to those.
    ok = ok && terms <= 8u && (p->fixed != 0u || p->table_or_rem);
    for (uint32_t h = 0u; ok && h < fn->home_count; h += 1u)
    {
        const uint32_t bits = wf_ir_type_bits(fn->home_tys[h]);
        const uint32_t live = (p->equal & (1u << h)) == 0u ? ~p->equal : 0u;
        p->change[h] = (WfPeriodRow)_mm512_maskz_mov_epi64((__mmask8)live, (__m512i)p->change[h]) & wf_period_mask(bits);
        const uint32_t used = wf_period_nonzero(p->change[h]);
        terms += (uint32_t)__builtin_popcount(used);
        p->drift |= used != 0u;
    }
    return ok && terms <= 16u;
}

static bool wf_period_search(const WfPeriod* p)
{
    return p->fixed == 0u && !p->direct;
}

static bool wf_period_prove(WfOptIrArena* arena, WfPeriod* p)
{
    const WfOptFunc* const fn = p->src;
    const uint32_t ni = fn->inst_count;
    const uint32_t nh = fn->home_count;
    const size_t mark = arena->used;
    WfPeriodRow* const rows = wf_opt_ir_arena_zalloc(arena, (size_t)(ni + nh) * sizeof(WfPeriodRow), 64u);
    bool ok = rows != NULL;
    for (uint32_t h = 0u; ok && h < nh; h += 1u)
    {
        rows[ni + h] = wf_period_unit(h);
    }
    for (uint32_t b = 1u; ok && b + 1u < fn->block_count; b += 1u)
    {
        const WfOptBlock* const bb = &fn->blocks[b];
        for (uint32_t i = bb->inst_off; ok && i < wf_period_end(bb); i += 1u)
        {
            if (b != 1u || i != fn->insts[wf_period_end(bb)].op0)
            {
                ok = wf_period_transfer(p, rows, i);
            }
            else
            {
                // Only a taken turn is copied. Its comparison is true. Do not equate the counters!
                // No other use of this comparison can distinguish two taken turns.
                rows[i] = 0;
            }
        }
        // Parallel assignments read the old homes even when one of the inputs is another home.
        for (uint32_t j = 0u; ok && j < bb->hw_count; j += 1u)
        {
            const WfOptHomeWrite w = fn->home_writes[bb->hw_off + j];
            p->change[w.home] = rows[w.val];
            p->written |= 1u << w.home;
        }
        for (uint32_t j = 0u; ok && j < bb->hw_count; j += 1u)
        {
            const uint32_t h = fn->home_writes[bb->hw_off + j].home;
            rows[ni + h] = p->change[h];
        }
    }
    if (ok)
    {
        for (uint32_t h = 0u; h < nh; h += 1u)
        {
            p->change[h] = rows[ni + h] - wf_period_unit(h);
        }
        ok = wf_period_close(p);
    }
    arena->used = mark;
    return ok;
}

// Keep B1's row numbers. Home operands in the new rows temporarily start at inst_cap. Once the number
// of rows is known, both the old and the new rows move their home references to the actual inst_count.
typedef struct WfPeriodBuild WfPeriodBuild;
struct WfPeriodBuild
{
    const WfPeriod* p;
    WfOptFunc fn;
    uint32_t bound;
    uint32_t total;
    uint32_t modulus;
    uint32_t anchor[BUSTER_WF_PERIOD_HOMES];
    uint32_t current[BUSTER_WF_PERIOD_HOMES];
    bool full;
};

static uint32_t wf_period_emit(WfPeriodBuild* w, WfOptInst inst, WfOptInstAux aux)
{
    WfOptFunc* const fn = &w->fn;
    uint32_t id = 0u;
    if (fn->inst_count < fn->inst_cap)
    {
        id = fn->inst_count;
        fn->insts[id] = inst;
        fn->aux[id] = aux;
        fn->inst_count += 1u;
    }
    else
    {
        w->full = true;
    }
    return id;
}

static uint32_t wf_period_op(WfPeriodBuild* w, uint8_t op, uint8_t ty, uint32_t a, uint32_t b, uint64_t imm)
{
    const WfOptInst inst = {
        .op = op,
        .ty = ty,
        .flags = (wf_ir_op_traits[op] & WF_IR_TR_INT_WRAP) != 0u ? BUSTER_WF_IR_F_WRAP : 0u,
        .op0 = a,
        .op1 = b,
        .op2 = BUSTER_WF_IR_VAL_NONE,
    };
    return wf_period_emit(w, inst, (WfOptInstAux){ .imm_u64 = imm });
}

static uint32_t wf_period_literal(WfPeriodBuild* w, uint8_t ty, uint64_t n)
{
    return wf_period_op(w, WF_IR_OP_ICONST, ty, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, n);
}

static uint32_t wf_period_calc(WfPeriodBuild* w, uint8_t op, uint32_t a, uint32_t b)
{
    return wf_period_op(w, op, WF_IR_TY_I64, a, b, 0u);
}

static uint32_t wf_period_widen(WfPeriodBuild* w, uint8_t ty, uint32_t v)
{
    return ty == WF_IR_TY_I64 ? v : wf_period_op(w, WF_IR_OP_ZEXT, WF_IR_TY_I64, v, BUSTER_WF_IR_VAL_NONE, 0u);
}

static uint32_t wf_period_cmp(WfPeriodBuild* w, uint32_t pred, uint32_t a, uint32_t b)
{
    return wf_period_op(w, WF_IR_OP_ICMP, WF_IR_TY_I1, a, b, pred);
}

static void wf_period_write(WfPeriodBuild* w, uint32_t home, uint32_t val)
{
    WfOptFunc* const fn = &w->fn;
    if (fn->home_write_count < fn->home_write_cap)
    {
        fn->home_writes[fn->home_write_count] = (WfOptHomeWrite){ .home = home, .val = val };
        fn->home_write_count += 1u;
    }
    else
    {
        w->full = true;
    }
}

static void wf_period_begin(WfPeriodBuild* w)
{
    WfOptFunc* const fn = &w->fn;
    if (fn->block_count < fn->block_cap)
    {
        fn->blocks[fn->block_count] = (WfOptBlock){
            .inst_off = fn->inst_count,
            .hw_off = fn->home_write_count,
        };
        fn->block_count += 1u;
    }
    else
    {
        w->full = true;
    }
}

static void wf_period_branch(WfPeriodBuild* w, uint32_t test, uint32_t yes, uint32_t no)
{
    WfOptFunc* const fn = &w->fn;
    WfOptBlock* const bb = &fn->blocks[fn->block_count - 1u];
    if (yes == no)
    {
        wf_period_op(w, WF_IR_OP_BR, WF_IR_TY_VOID, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, yes);
    }
    else
    {
        const WfOptInst term = {
            .op = WF_IR_OP_COND_BR,
            .ty = WF_IR_TY_VOID,
            .op0 = test,
            .op1 = yes,
            .op2 = no,
        };
        wf_period_emit(w, term, (WfOptInstAux){ 0 });
    }
    bb->inst_count = fn->inst_count - bb->inst_off;
    bb->hw_count = fn->home_write_count - bb->hw_off;
}

// The count of taken turns from a to b. In particular x-- in the header is copied on every taken
// turn, and the original header is responsible for the extra decrement at the end.
static uint32_t wf_period_distance(WfPeriodBuild* w, uint32_t a, uint32_t b)
{
    const WfPeriod* const p = w->p;
    const uint8_t ty = p->src->home_tys[p->iv];
    const uint32_t lhs = p->down ? a : b;
    const uint32_t rhs = p->down ? b : a;
    const bool zero = wf_period_const(p->src, rhs) && p->src->aux[rhs].imm_u64 == 0u;
    const uint32_t diff = zero ? lhs : wf_period_op(w, WF_IR_OP_SUB, ty, lhs, rhs, 0u);
    return wf_period_widen(w, ty, diff);
}

// Clone one taken turn into a single block. Values from a preceding block are available in map. All
// home writes within one block use the same cur and are made visible together before the next block.
static void wf_period_step(WfPeriodBuild* w)
{
    const WfOptFunc* const src = w->p->src;
    uint32_t map[BUSTER_WF_PERIOD_ROWS];
    uint32_t cur[BUSTER_WF_PERIOD_HOMES];
    const uint32_t nh = src->home_count;
    const uint32_t ni = src->inst_count;
    for (uint32_t i = 0u; i < ni; i += 1u)
    {
        map[i] = i;
    }
    for (uint32_t h = 0u; h < nh; h += 1u)
    {
        cur[h] = w->fn.inst_cap + h;
    }
    for (uint32_t b = 1u; b + 1u < src->block_count; b += 1u)
    {
        const WfOptBlock* const bb = &src->blocks[b];
        for (uint32_t i = bb->inst_off; i < wf_period_end(bb); i += 1u)
        {
            map[i] = wf_period_emit(w, src->insts[i], src->aux[i]);
            if (w->full)
            {
                break;
            }
            wf_hts_remap_inst(&w->fn, map[i], ni, nh, map, cur);
        }
        uint32_t next[BUSTER_WF_PERIOD_HOMES];
        for (uint32_t k = 0u; k < bb->hw_count; k += 1u)
        {
            const WfOptHomeWrite hw = src->home_writes[bb->hw_off + k];
            next[hw.home] = wf_hts_remap_val(hw.val, ni, nh, map, cur);
        }
        for (uint32_t k = 0u; k < bb->hw_count; k += 1u)
        {
            const uint32_t h = src->home_writes[bb->hw_off + k].home;
            cur[h] = next[h];
        }
    }
    for (uint32_t h = 0u; h < nh; h += 1u)
    {
        w->current[h] = cur[h];
        if (cur[h] != w->fn.inst_cap + h)
        {
            wf_period_write(w, h, cur[h]);
        }
    }
}

// Emit one linear form, evaluated at the full machine width. Every consumer takes only the low bits
// it proved. A negative unit coefficient is common (a difference of two positions).
static uint32_t wf_period_dot(WfPeriodBuild* w, WfPeriodRow row, const uint32_t* d, uint32_t bits)
{
    uint32_t mask = wf_period_nonzero(row);
    uint32_t sum = BUSTER_WF_IR_VAL_NONE;
    while (mask != 0u)
    {
        const uint32_t h = (uint32_t)__builtin_ctz(mask);
        const uint64_t c = row[h];
        const bool sub = c == wf_period_mask(bits);
        uint32_t v = d[h];
        if (c != 1u && !sub)
        {
            v = wf_period_calc(w, WF_IR_OP_MUL, v, wf_period_literal(w, WF_IR_TY_I64, c));
        }
        if (sum == BUSTER_WF_IR_VAL_NONE)
        {
            sum = sub ? wf_period_op(w, WF_IR_OP_NEG, WF_IR_TY_I64, v, BUSTER_WF_IR_VAL_NONE, 0u) : v;
        }
        else
        {
            sum = wf_period_calc(w, sub ? WF_IR_OP_SUB : WF_IR_OP_ADD, sum, v);
        }
        mask &= mask - 1u;
    }
    return sum;
}

static uint32_t wf_period_diff(WfPeriodBuild* w, uint32_t h, uint32_t now)
{
    const uint8_t ty = w->p->src->home_tys[h];
    const uint32_t v = wf_period_op(w, WF_IR_OP_SUB, ty, now, w->anchor[h], 0u);
    return wf_period_widen(w, ty, v);
}

static uint32_t wf_period_match(WfPeriodBuild* w)
{
    const WfPeriod* const p = w->p;
    uint32_t d[BUSTER_WF_PERIOD_HOMES];
    uint32_t used = 0u;
    uint32_t any = BUSTER_WF_IR_VAL_NONE;
    if (p->modulus != BUSTER_WF_IR_VAL_NONE)
    {
        const uint32_t h = p->dividend;
        d[h] = wf_period_diff(w, h, w->current[h]);
        used = 1u << h;
        any = wf_period_calc(w, WF_IR_OP_UREM, d[h], w->modulus);
    }
    for (uint32_t i = 0u; i < p->count; i += 1u)
    {
        const WfPeriodTest t = p->tests[i];
        const uint32_t homes = wf_period_nonzero(t.row);
        uint32_t need = homes & ~used;
        while (need != 0u)
        {
            const uint32_t h = (uint32_t)__builtin_ctz(need);
            d[h] = wf_period_diff(w, h, w->current[h]);
            need &= need - 1u;
        }
        used |= homes;
        // A single normalized coefficient is odd, so it is enough to test the difference itself.
        uint32_t v = (homes & (homes - 1u)) == 0u ? d[__builtin_ctz(homes)] : wf_period_dot(w, t.row, d, t.bits);
        if (t.bits < 64u)
        {
            v = wf_period_calc(w, WF_IR_OP_AND, v, wf_period_literal(w, WF_IR_TY_I64, wf_period_mask(t.bits)));
        }
        any = any == BUSTER_WF_IR_VAL_NONE ? v : wf_period_calc(w, WF_IR_OP_OR, any, v);
    }
    return wf_period_cmp(w, WF_IR_ICMP_EQ, any, wf_period_literal(w, WF_IR_TY_I64, 0u));
}

// q includes the observed period. Compute choose(q,2) by halving the even factor before multiplication:
// (q >> 1) * ((q - 1) | 1). Dividing a wrapped product by two would lose its high bit.
static void wf_period_jump(WfPeriodBuild* w)
{
    const WfPeriod* const p = w->p;
    const WfOptFunc* const src = p->src;
    const uint32_t iv = p->iv;
    uint32_t period;
    uint32_t q;
    if (p->direct)
    {
        period = w->modulus;
        q = wf_period_calc(w, WF_IR_OP_UDIV, w->total, period);
    }
    else if (p->fixed != 0u)
    {
        period = wf_period_literal(w, WF_IR_TY_I64, p->fixed);
        const uint32_t shift = (uint32_t)__builtin_ctz(p->fixed);
        q = shift == 0u ? w->total : wf_period_calc(w, WF_IR_OP_LSHR, w->total, wf_period_literal(w, WF_IR_TY_I64, shift));
    }
    else
    {
        period = wf_period_distance(w, w->anchor[iv], w->fn.inst_cap + iv);
        // A home operand reads its value in this block. Use the snapshot directly, including when
        // subtracting a zero start in the anchor block reduced to a bare counter home.
        const uint32_t remaining = wf_period_distance(w, w->anchor[iv], w->bound);
        q = wf_period_calc(w, WF_IR_OP_UDIV, remaining, period);
        if (p->modulus != BUSTER_WF_IR_VAL_NONE)
        {
            // Every observed dividend lies between anchor[h] and anchor[h]+d[h]. Its translations
            // fit too iff q*d[h] <= MAX-anchor[h]. Divide the available room by q, known positive.
            const uint32_t h = p->dividend;
            const uint8_t ty = src->home_tys[h];
            const uint32_t base = wf_period_widen(w, ty, w->anchor[h]);
            const uint32_t max = wf_period_literal(w, WF_IR_TY_I64, wf_period_mask(wf_ir_type_bits(ty)));
            const uint32_t room = wf_period_calc(w, WF_IR_OP_SUB, max, base);
            const uint32_t max_delta = wf_period_calc(w, WF_IR_OP_UDIV, room, q);
            const uint32_t delta = wf_period_diff(w, h, w->fn.inst_cap + h);
            wf_period_branch(w, wf_period_cmp(w, WF_IR_ICMP_ULE, delta, max_delta), w->fn.block_count, 1u);
            wf_period_begin(w);
        }
    }
    uint32_t factor = 0u;
    if (p->drift)
    {
        const uint32_t one = wf_period_literal(w, WF_IR_TY_I64, 1u);
        const uint32_t half = wf_period_calc(w, WF_IR_OP_LSHR, q, one);
        const uint32_t odd = wf_period_calc(w, WF_IR_OP_OR, wf_period_calc(w, WF_IR_OP_SUB, q, one), one);
        factor = wf_period_calc(w, WF_IR_OP_MUL, half, odd);
        if (p->fixed != 1u)
        {
            factor = wf_period_calc(w, WF_IR_OP_MUL, factor, period);
        }
    }
    uint32_t d[BUSTER_WF_PERIOD_HOMES];
    for (uint32_t h = 0u; h < src->home_count; h += 1u)
    {
        if ((p->equal & (1u << h)) == 0u)
        {
            d[h] = wf_period_diff(w, h, w->fn.inst_cap + h);
        }
    }
    for (uint32_t h = 0u; h < src->home_count; h += 1u)
    {
        if ((p->equal & (1u << h)) == 0u)
        {
            const uint8_t ty = src->home_tys[h];
            uint32_t v = wf_period_calc(w, WF_IR_OP_MUL, q, d[h]);
            if (wf_period_nonzero(p->change[h]) != 0u)
            {
                const uint32_t nd = wf_period_dot(w, p->change[h], d, wf_ir_type_bits(ty));
                v = wf_period_calc(w, WF_IR_OP_ADD, v, wf_period_calc(w, WF_IR_OP_MUL, factor, nd));
            }
            if (ty != WF_IR_TY_I64)
            {
                v = wf_period_op(w, WF_IR_OP_TRUNC, ty, v, BUSTER_WF_IR_VAL_NONE, 0u);
            }
            wf_period_write(w, h, wf_period_op(w, WF_IR_OP_ADD, ty, w->anchor[h], v, 0u));
        }
    }
    wf_period_branch(w, 0u, 1u, 1u);
}

// A pre-test on the original relation protects empty and negative ranges. The subtraction is modular,
// so even INT_MIN .. INT_MAX fits in its unsigned counterpart before widening.
static void wf_period_guard(WfPeriodBuild* w, uint32_t enter)
{
    const WfPeriod* const p = w->p;
    const uint32_t start = p->initial[p->iv];
    const uint8_t ty = p->src->home_tys[p->iv];
    uint32_t bound = p->bound;
    if (bound >= wf_period_end(p->src->blocks))
    {
        bound = wf_period_literal(w, ty, p->src->aux[bound].imm_u64);
    }
    if (p->modulus != BUSTER_WF_IR_VAL_NONE)
    {
        const uint8_t mt = p->src->home_tys[p->dividend];
        const uint32_t m = p->modulus < wf_period_end(p->src->blocks) ? p->modulus : wf_period_literal(w, mt, p->src->aux[p->modulus].imm_u64);
        w->modulus = wf_period_widen(w, mt, m);
    }
    w->bound = bound;
    w->total = wf_period_distance(w, start, bound);
    uint32_t test;
    if (p->direct)
    {
        // 0 < m <= total/2, without doubling an arbitrary divisor. A skipped loop may have m == 0.
        const uint32_t one = wf_period_literal(w, WF_IR_TY_I64, 1u);
        const uint32_t last = wf_period_calc(w, WF_IR_OP_SUB, w->modulus, one);
        const uint32_t half = wf_period_calc(w, WF_IR_OP_LSHR, w->total, one);
        test = wf_period_cmp(w, WF_IR_ICMP_ULT, last, half);
    }
    else
    {
        const uint32_t need = p->fixed == 0u ? 128u : 2u * p->fixed;
        test = wf_period_cmp(w, WF_IR_ICMP_UGE, w->total, wf_period_literal(w, WF_IR_TY_I64, need));
    }
    const bool from_zero = p->pred == WF_IR_ICMP_ULT && wf_period_const(p->src, start) && p->src->aux[start].imm_u64 == 0u;
    if (p->pred != WF_IR_ICMP_NE && !from_zero)
    {
        const uint32_t positive = wf_period_cmp(w, p->pred, start, bound);
        test = wf_period_op(w, WF_IR_OP_AND, WF_IR_TY_I1, positive, test, 0u);
    }
    wf_period_branch(w, test, enter, 1u);
}

// A known period needs no saved homes or search. Otherwise take one snapshot at elapsed times 0,1,3,7,...
// and test each next state until 2*elapsed+1. A new window starts only below total/32, so its end cannot
// overflow or leave the original iteration space. Misses execute at most 1/16 of the turns with probes.
static void wf_period_build(WfPeriodBuild* w)
{
    const WfPeriod* const p = w->p;
    const WfOptFunc* const src = p->src;
    const uint32_t guard = src->block_count;
    const uint32_t anchor = guard + 1u;
    const bool search = wf_period_search(p);
    const uint32_t step = search ? anchor + 1u : anchor;
    const bool check_wrap = search && p->modulus != BUSTER_WF_IR_VAL_NONE;
    const uint32_t advance = step + (check_wrap ? 2u : 1u);
    const uint32_t retry = advance + 1u;
    const uint32_t jump = search ? retry + 1u : step + 1u;
    const uint32_t start = p->initial[p->iv];
    const uint32_t iv = w->fn.inst_cap + p->iv;
    w->fn.aux[wf_period_end(src->blocks)].imm_u64 = guard;
    wf_period_begin(w);
    wf_period_guard(w, anchor);
    uint32_t limit = 0u;
    if (search)
    {
        wf_period_begin(w);
        for (uint32_t h = 0u; h < src->home_count; h += 1u)
        {
            const uint32_t saved = h + src->home_count;
            w->anchor[h] = w->fn.inst_cap + saved;
            wf_period_write(w, saved, w->fn.inst_cap + h);
        }
        const uint32_t elapsed = wf_period_distance(w, start, iv);
        const uint32_t twice = wf_period_calc(w, WF_IR_OP_ADD, elapsed, elapsed);
        limit = wf_period_calc(w, WF_IR_OP_ADD, twice, wf_period_literal(w, WF_IR_TY_I64, 1u));
        wf_period_branch(w, 0u, step, step);
    }
    else
    {
        for (uint32_t h = 0u; h < src->home_count; h += 1u)
        {
            w->anchor[h] = p->initial[h];
        }
    }

    wf_period_begin(w);
    wf_period_step(w);
    if (search)
    {
        if (check_wrap)
        {
            // A decrease invalidates this interval. Leave the observed turn committed, never run it twice.
            const uint32_t h = p->dividend;
            const uint32_t ordered = wf_period_cmp(w, WF_IR_ICMP_UGE, w->current[h], w->fn.inst_cap + h);
            wf_period_branch(w, ordered, step + 1u, 1u);
            wf_period_begin(w);
            for (uint32_t j = 0u; j < src->home_count; j += 1u)
            {
                w->current[j] = w->fn.inst_cap + j;
            }
        }
        wf_period_branch(w, wf_period_match(w), jump, advance);
        wf_period_begin(w);
        const uint32_t now = wf_period_distance(w, start, iv);
        wf_period_branch(w, wf_period_cmp(w, WF_IR_ICMP_ULT, now, limit), step, retry);
        wf_period_begin(w);
        const uint32_t shift = wf_period_literal(w, WF_IR_TY_I64, BUSTER_WF_PERIOD_BUDGET_SHIFT);
        const uint32_t budget = wf_period_calc(w, WF_IR_OP_LSHR, w->total, shift);
        wf_period_branch(w, wf_period_cmp(w, WF_IR_ICMP_ULT, now, budget), anchor, 1u);
    }
    else if (p->fixed == 1u)
    {
        wf_period_branch(w, 0u, jump, jump);
    }
    else
    {
        const uint32_t now = wf_period_distance(w, start, w->current[p->iv]);
        const uint32_t end = p->direct ? w->modulus : wf_period_literal(w, WF_IR_TY_I64, p->fixed);
        wf_period_branch(w, wf_period_cmp(w, WF_IR_ICMP_EQ, now, end), jump, step);
    }
    wf_period_begin(w);
    wf_period_jump(w);
}

static bool wf_period_copy(WfOptIrArena* arena, WfPeriodBuild* w)
{
    WfOptFunc* const fn = &w->fn;
    const WfOptFunc* const src = w->p->src;
    *fn = *src;
    fn->block_cap = src->block_count + BUSTER_WF_PERIOD_BLOCKS;
    fn->inst_cap = src->inst_count + BUSTER_WF_PERIOD_EXTRA;
    fn->home_count = (wf_period_search(w->p) ? 2u : 1u) * src->home_count;
    fn->home_cap = fn->home_count;
    fn->home_write_cap = src->home_write_count + 3u * src->home_count;
    fn->blocks = wf_opt_ir_arena_alloc(arena, (size_t)fn->block_cap * sizeof(*fn->blocks), 64u);
    fn->insts = wf_opt_ir_arena_alloc(arena, (size_t)fn->inst_cap * sizeof(*fn->insts), 64u);
    fn->aux = wf_opt_ir_arena_alloc(arena, (size_t)fn->inst_cap * sizeof(*fn->aux), 64u);
    fn->home_tys = wf_opt_ir_arena_alloc(arena, fn->home_cap, 64u);
    fn->home_writes = wf_opt_ir_arena_alloc(arena, (size_t)fn->home_write_cap * sizeof(*fn->home_writes), 64u);
    const bool ok = fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL && fn->home_tys != NULL && fn->home_writes != NULL;
    if (ok)
    {
        memcpy(fn->blocks, src->blocks, (size_t)src->block_count * sizeof(*fn->blocks));
        memcpy(fn->insts, src->insts, (size_t)src->inst_count * sizeof(*fn->insts));
        memcpy(fn->aux, src->aux, (size_t)src->inst_count * sizeof(*fn->aux));
        memcpy(fn->home_tys, src->home_tys, src->home_count);
        if (fn->home_count > src->home_count)
        {
            memcpy(fn->home_tys + src->home_count, src->home_tys, src->home_count);
        }
        memcpy(fn->home_writes, src->home_writes, (size_t)src->home_write_count * sizeof(*fn->home_writes));
    }
    return ok;
}

static bool wf_period_finish(WfOptIrArena* arena, WfPeriodBuild* w)
{
    WfOptFunc* const fn = &w->fn;
    const WfOptFunc* const src = w->p->src;
    uint32_t identity[BUSTER_WF_PERIOD_ROWS + BUSTER_WF_PERIOD_EXTRA];
    uint32_t homes[BUSTER_WF_PERIOD_HOMES * 2u];
    for (uint32_t i = 0u; i < fn->inst_cap; i += 1u)
    {
        identity[i] = i;
    }
    for (uint32_t h = 0u; h < fn->home_count; h += 1u)
    {
        homes[h] = fn->inst_count + h;
    }
    for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
    {
        const uint32_t base = i < src->inst_count ? src->inst_count : fn->inst_cap;
        wf_hts_remap_inst(fn, i, base, fn->home_count, identity, homes);
    }
    for (uint32_t k = 0u; k < fn->home_write_count; k += 1u)
    {
        const uint32_t base = k < src->home_write_count ? src->inst_count : fn->inst_cap;
        fn->home_writes[k].val = wf_hts_remap_val(fn->home_writes[k].val, base, fn->home_count, identity, homes);
    }
    return wf_opt_func_rebuild_cfg(arena, fn) && wf_opt_analyze_cfg_fastpath(arena, fn);
}

static BUSTER_WF_COLD WfOptFunc* wf_period_try(WfOptIrArena* arena, WfOptFunc* fn, const WfEngine* eng, const WfOptFnDesc* desc)
{
    WfOptFunc* saved = NULL;
    const size_t mark = arena->used;
    if (fn->loop_count == 1u && fn->home_count >= 2u && fn->home_count <= BUSTER_WF_PERIOD_HOMES &&
        fn->inst_count <= BUSTER_WF_PERIOD_ROWS && (fn->block_count == 4u || fn->block_count == 5u) &&
        fn->call_arg_count == 0u && fn->call_site_count == 0u)
    {
        WfPeriod p = {
            .src = fn,
            .modulus = BUSTER_WF_IR_VAL_NONE,
        };
        WfPeriodBuild w = { .p = &p };
        if (wf_period_shape(&p) && wf_period_prove(arena, &p) && wf_period_copy(arena, &w))
        {
            wf_period_build(&w);
            if (!w.full && wf_period_finish(arena, &w))
            {
                saved = wf_opt_ir_arena_alloc(arena, sizeof(*saved), 64u);
                if (saved != NULL)
                {
                    if (eng->opt->cfg.opt_report)
                    {
                        fprintf(stderr, "wf_period: %.*s homes=%u tests=%u fixed=%u drift=%u residue=%u direct=%u\n",
                                (int)eng->ident_str_len[desc->name_id], (const char*)wf_ident_ptr(eng, desc->name_id),
                                fn->home_count, p.count, p.fixed, (uint32_t)p.drift, (uint32_t)(p.modulus != BUSTER_WF_IR_VAL_NONE), (uint32_t)p.direct);
                    }
                    *saved = *fn;
                    *fn = w.fn;
                }
            }
        }
    }
    if (saved == NULL)
    {
        arena->used = mark;
    }
    return saved;
}
