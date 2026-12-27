// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Arithmetic on vectors for wf_opt_b2_test --exec (#6125): each operation of BUSTER_WF_VEC_LIST that has an instruction writing to a
// register of its own, on 32 and 64 bytes and, for those without a baseline one, on 16, for x86-64-v3 and x86-64-v4. Its operands live
// on or die, are the same, constants, in slots or in a loop. Then functions with more vectors than registers, and random ones.
//
// A result is stored together with the operands that live on, so that one lost for a third register shows by itself.
// Last come the twins X_constants of tests/compiler/opt/b2_exec_wide.c's functions: some of their wide values are
// constants instead. tests/compiler/opt/b2_exec_cases.c includes this file.

// The vectors that the operations are tested on.
static const B2xWide b2x_vecs[5] = {
    { "v128", { "v128", "v128" }, ", x86-64-v3" },
    { "v128x", { "v128", "v128" }, ", x86-64-v4" },
    { "v256", { "v256", "v256" }, ", x86-64-v3" },
    { "v256x", { "v256", "v256" }, ", x86-64-v4" },
    { "v512", { "v512", "v512" }, ", x86-64-v4" },
};

// The inputs of a function whose vectors have other bits in every lane: a few show as much as many do elsewhere.
#define BUSTER_B2X_LANES 8u

static uint32_t b2x_vec_bytes(const B2xWide* t)
{
    return t->tys[0][1] == '1' ? 16u : t->tys[0][1] == '2' ? 32u : 64u;
}

// Whether operation WHAT is tested here on T's vectors.
static bool b2x_vec_there(uint32_t what, const B2xWide* t)
{
    const uint32_t bytes = b2x_vec_bytes(t);
    const uint64_t isa = strstr(t->isa, "v3") != NULL ? BUSTER_WF_ISA_MASK_V3 : BUSTER_WF_ISA_MASK_V4;
    return what <= WF_VEC_HALF && (bytes > 16u || wf_ir_vec_sse[what] == 0u) && (what != WF_VEC_HALF || bytes < 64u) && wf_vi_has_vec(what, what == WF_VEC_HALF ? 2u * bytes : bytes, isa);
}

// The type of a floating point operation's lanes, or NULL.
static const char* b2x_vec_real(uint32_t what)
{
    const char* const name = wf_ir_vec_names[what];
    const size_t n = strlen(name);
    const bool real = (what >= WF_VEC_ADDPS && what <= WF_VEC_DIVPD) || what == WF_VEC_SPLATSS || what == WF_VEC_SPLATSD;
    return !real ? NULL : name[n - 1u] == 's' ? "f32" : "f64";
}

// Opens function NAME of two scalars and makes vectors %50 and %51 of them: the first in every lane of one and the second in the
// other's, with some lanes' bits or signs turned by @vec_in.
static void b2x_vec_open(B2xGen* g, enum B2xInputs inputs, const char* name, const B2xWide* t, const char* real)
{
    const char* const scalar = real != NULL ? real : "i64";
    const char* const splat = real == NULL ? "splat.q" : real[1] == '3' ? "splat.ss" : "splat.sd";
    char params[24];
    snprintf(params, sizeof(params), "%s, %s", scalar, scalar);
    b2x_wide_open(g, inputs, name, params, "void");
    b2x_put(g, "  %%20:ptr = symaddr @vec_in\n  %%21:%s = load %%20 align 1 alias 0\n  %%22:i64 = iconst 64\n  %%23:ptr = ptradd %%20, %%22\n  %%24:%s = load %%23 align 1 alias 0\n", t->tys[0], t->tys[0]);
    for (uint32_t k = 0u; k < 2u; k += 1u)
    {
        b2x_put(g, "  %%%u:%s = vec.un %s %%%u imm 0\n  %%%u:%s = vec.bin pxor %%%u, %%%u imm 0\n", 25u + k, t->tys[0], splat, k, 50u + k, t->tys[0], 25u + k, k == 0u ? 21u : 24u);
    }
}

// A call, across which no vector stays in a register.
static void b2x_vec_away(B2xGen* g)
{
    const uint32_t t = b2x_temps(g, 1u);
    b2x_put(g, "  %%%u:i64 = iconst 77\n  call @h_touch(%%%u)\n", t, t);
}

// The start and the end of a loop of three turns around rows that make %61 of phi %72, which starts as %50.
static void b2x_vec_loop(B2xGen* g, const char* type, bool ends)
{
    b2x_put(g, ends ? "  %%71:i64 = add %%70, %%31\n  %%73:i1 = icmp ult %%71, %%32\n  cond_br %%73, bb1, bb2\nbb2:\n"
                    : "  %%30:i64 = iconst 0\n  %%31:i64 = iconst 1\n  %%32:i64 = iconst 3\n  br bb1\nbb1:\n  %%70:i64 = phi2 %%30, %%71\n  %%72:%s = phi2 %%50, %%61\n", type);
}

enum B2xVecForm
{
    B2X_VEC_LIVE,     // both operands live on
    B2X_VEC_LEFT,     // the first dies
    B2X_VEC_RIGHT,    // the second does
    B2X_VEC_SAME,     // there is only one
    B2X_VEC_CONSTANT, // one is a constant, the first and the second in turn
    B2X_VEC_SLOTS,    // both come from slots, and the result goes to one
    B2X_VEC_LOOP,     // the result is the next turn's operand
    B2X_VEC_FORMS,
};
static const char* const b2x_vec_forms[B2X_VEC_FORMS] = { "live", "left", "right", "same", "constant", "slots", "loop" };

static void b2x_gen_vec_two(B2xGen* g)
{
    for (uint32_t i = 0u; i < WF_VEC_COUNT * BUSTER_B2X_COUNT(b2x_vecs) * B2X_VEC_FORMS; i += 1u)
    {
        const uint32_t what = i / (BUSTER_B2X_COUNT(b2x_vecs) * B2X_VEC_FORMS);
        const B2xWide* const t = &b2x_vecs[i / B2X_VEC_FORMS % BUSTER_B2X_COUNT(b2x_vecs)];
        const uint32_t form = i % B2X_VEC_FORMS;
        const char* const op = wf_ir_vec_names[what];
        const char* const type = t->tys[0];
        char name[48];
        if (wf_ir_vec_is_unary(what) || !b2x_vec_there(what, t))
        {
            continue;
        }
        g->isa = t->isa;
        snprintf(name, sizeof(name), "%s_%s_%s", op, t->name, b2x_vec_forms[form]);
        // Two of the same give the operand itself or zeros, which hides a mistake.
        const bool hides = form == B2X_VEC_SAME && (wf_ir_vec_shapes[what] == WF_VEC_SHAPE_BITS || strstr(op, "sub") != NULL);
        // Every pair of numbers comes up once, two NaNs among them.
        const bool every = b2x_vec_real(what) != NULL && form == B2X_VEC_LIVE;
        g->most = every ? 0u : BUSTER_B2X_LANES;
        b2x_vec_open(g, hides ? B2X_LOOP : every ? B2X_ANY : B2X_FEW, name, t, b2x_vec_real(what));
        const uint32_t second = form == B2X_VEC_SAME ? 50u : 51u;
        if (form == B2X_VEC_CONSTANT)
        {
            b2x_put(g, "  %%52:%s = fconst 0xffff8001fff0ff83 0x3ff0ffff3f80ffff\n  %%60:%s = vec.bin %s %%50, %%52 imm 0\n  %%61:%s = vec.bin %s %%52, %%51 imm 0\n", type, type, op, type, op);
            b2x_wide_store(g, 61u, 3u);
        }
        else if (form == B2X_VEC_LOOP)
        {
            b2x_vec_loop(g, type, false);
            b2x_put(g, "  %%60:%s = vec.bin %s %%72, %%51 imm 0\n  %%61:%s = vec.bin paddw %%60, %%25 imm 0\n", type, op, type);
            b2x_vec_loop(g, type, true);
            b2x_wide_store(g, 61u, 3u);
        }
        else
        {
            if (form == B2X_VEC_SLOTS)
            {
                b2x_vec_away(g);
            }
            b2x_put(g, "  %%60:%s = vec.bin %s %%50, %%%u imm 0\n", type, op, second);
            if (form == B2X_VEC_SLOTS)
            {
                b2x_vec_away(g);
            }
        }
        b2x_wide_store(g, 60u, 0u);
        if (form != B2X_VEC_LEFT)
        {
            b2x_wide_store(g, 50u, 1u);
        }
        if (form != B2X_VEC_RIGHT && form != B2X_VEC_SAME)
        {
            b2x_wide_store(g, 51u, 2u);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// Shifts by constants from 0 past the lane's width, one after another so that each has another operand to keep, and one that
// comes from a slot and one in a loop.
static void b2x_gen_vec_shifts(B2xGen* g)
{
    for (uint32_t i = 0u; i < WF_VEC_COUNT * BUSTER_B2X_COUNT(b2x_vecs) * 3u; i += 1u)
    {
        const uint32_t what = i / (BUSTER_B2X_COUNT(b2x_vecs) * 3u);
        const B2xWide* const t = &b2x_vecs[i / 3u % BUSTER_B2X_COUNT(b2x_vecs)];
        const uint32_t form = i % 3u;
        const char* const op = wf_ir_vec_names[what];
        const char* const type = t->tys[0];
        const uint32_t bits = 8u * wf_ir_vec_lanes[what];
        const uint32_t counts[7] = { 0u, 1u, bits / 2u + 1u, bits - 1u, bits, bits + 1u, 255u };
        char name[48];
        if (wf_ir_vec_shapes[what] != WF_VEC_SHAPE_SHIFT_BY || !b2x_vec_there(what, t))
        {
            continue;
        }
        g->isa = t->isa;
        snprintf(name, sizeof(name), "%s_%s_%s", op, t->name, form == 0u ? "counts" : form == 1u ? "slots" : "loop");
        b2x_vec_open(g, B2X_FEW, name, t, NULL);
        if (form == 0u)
        {
            for (uint32_t k = 0u; k < 7u; k += 1u)
            {
                // Where a count shifts all bits out, the zeros go to memory as other vectors, by turns.
                b2x_put(g, "  %%%u:%s = vec.un %s %%50 imm %u\n  %%%u:%s = vec.bin por %%%u, %%%u imm 0\n", 60u + k, type, op, counts[k], 80u + k, type, 60u + k, k % 2u == 0u ? 51u : 21u);
                b2x_wide_store(g, 80u + k, 2u + k);
            }
            b2x_wide_store(g, 50u, 0u);
            b2x_put(g, "  %%68:%s = vec.un %s %%51 imm 3\n", type, op); // the operand dies
            b2x_wide_store(g, 68u, 1u);
        }
        else if (form == 1u)
        {
            b2x_vec_away(g);
            b2x_put(g, "  %%60:%s = vec.un %s %%50 imm 2\n", type, op);
            b2x_vec_away(g);
            b2x_wide_store(g, 60u, 0u);
            b2x_wide_store(g, 50u, 1u);
        }
        else
        {
            b2x_vec_loop(g, type, false);
            b2x_put(g, "  %%60:%s = vec.un %s %%72 imm 1\n  %%61:%s = vec.bin paddw %%60, %%51 imm 0\n", type, op, type);
            b2x_vec_loop(g, type, true);
            b2x_wide_store(g, 60u, 0u);
            b2x_wide_store(g, 61u, 1u);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// Scalars of each type in every lane: a parameter that is needed again, one that comes from a slot, a constant and one from memory.
static void b2x_gen_vec_splats(B2xGen* g)
{
    static const char* const ints[9] = { [1] = "i8", [2] = "i16", [4] = "i32", [8] = "i64" };
    for (uint32_t i = 0u; i < WF_VEC_COUNT * BUSTER_B2X_COUNT(b2x_vecs); i += 1u)
    {
        const uint32_t what = i / BUSTER_B2X_COUNT(b2x_vecs);
        const B2xWide* const t = &b2x_vecs[i % BUSTER_B2X_COUNT(b2x_vecs)];
        const char* const op = wf_ir_vec_names[what];
        const char* const type = t->tys[0];
        char name[48];
        if (wf_ir_vec_shapes[what] != WF_VEC_SHAPE_SPLAT || !b2x_vec_there(what, t))
        {
            continue;
        }
        const char* const real = b2x_vec_real(what);
        const char* const scalar = real != NULL ? real : ints[wf_ir_vec_lanes[what]];
        const char* const* const args = BUSTER_B2X_ARGS(t->name, type, op, scalar, real == NULL ? "iconst 0x5b" : real[1] == '3' ? "fconst 0x40490fdb" : "fconst 0xc00921fb54442d18");
        g->isa = t->isa;
        snprintf(name, sizeof(name), "%s_%s", op, t->name);
        name[5] = '_'; // splat.b
        const char* const* const all = BUSTER_B2X_ARGS(args[0], args[1], args[2], args[3], args[4], name);
        b2x_def(g, B2X_FEW, "$f", "$d, $d", "$d",
                "  %2:$b = vec.un $c %0 imm 0\n  %3:$b = vec.un $c %1 imm 0\n  %4:ptr = symaddr @wide_out\n  store %4, %2 align 1 alias 0\n  %5:i64 = iconst 64\n  %6:ptr = ptradd %4, %5\n"
                "  store %6, %3 align 1 alias 0\n  ret %0\n", all);
        b2x_def(g, B2X_FEW, "$f_slots", "$d, $d", "$d",
                "  %2:i64 = iconst 5\n  call @h_touch(%2)\n  %3:$b = vec.un $c %1 imm 0\n  call @h_touch(%2)\n  %4:ptr = symaddr @wide_out\n  store %4, %3 align 1 alias 0\n  ret %1\n", all);
        b2x_def(g, B2X_LOOP, "$f_constant", "", "void",
                "  %2:$d = $e\n  %3:$b = vec.un $c %2 imm 0\n  %4:ptr = symaddr @wide_out\n  store %4, %3 align 1 alias 0\n  ret\n", all);
        b2x_def(g, B2X_MEMORY, "$f_memory", "ptr", "void",
                "  %2:$d = load %0 align 1 alias 0\n  %3:$b = vec.un $c %2 imm 0\n  %4:ptr = symaddr @wide_out\n  store %4, %3 align 1 alias 0\n  ret\n", all);
    }
    g->isa = NULL;
}

// Halves: both of a vector that lives on, one of a vector that dies, and from and to slots.
static void b2x_gen_vec_halves(B2xGen* g)
{
    for (uint32_t v = 2u; v < BUSTER_B2X_COUNT(b2x_vecs); v += 1u)
    {
        const B2xWide* const t = &b2x_vecs[v];
        const char* const half = b2x_vec_bytes(t) == 64u ? "v256" : "v128";
        char name[48];
        g->isa = t->isa;
        for (uint32_t form = 0u; form < 3u; form += 1u)
        {
            snprintf(name, sizeof(name), "half_%s_%s", t->name, form == 0u ? "live" : form == 1u ? "dies" : "slots");
            b2x_vec_open(g, B2X_FEW, name, t, NULL);
            if (form == 2u)
            {
                b2x_vec_away(g);
            }
            // Each half is the last that is needed of a vector once.
            b2x_put(g, "  %%60:%s = vec.un half %%50 imm %u\n  %%61:%s = vec.un half %%50 imm %u\n  %%62:%s = vec.un half %%51 imm 1\n", half, form == 1u ? 1u : 0u, half, form == 1u ? 0u : 1u, half);
            if (form == 2u)
            {
                b2x_vec_away(g);
            }
            for (uint32_t k = 0u; k < 3u; k += 1u)
            {
                b2x_wide_store(g, 60u + k, k);
            }
            if (form != 1u)
            {
                b2x_wide_store(g, 50u, 3u);
                b2x_wide_store(g, 51u, 4u);
            }
            b2x_put(g, "  ret\n}\n");
        }
    }
    g->isa = NULL;
}

// Halves of 16 bytes while forty vectors of that size live: the last use of a vector in zmm16 or above doesn't give its register to
// one, which can't be there.
static void b2x_gen_vec_low_halves(B2xGen* g)
{
    enum
    {
        VALUES = 100,
        WHOLE = 200,
        HALVES = 300,
    };
    for (uint32_t v = 2u; v < 4u; v += 1u)
    {
        char name[48];
        g->isa = b2x_vecs[v].isa;
        snprintf(name, sizeof(name), "crowded_halves_%s", b2x_vecs[v].name);
        b2x_wide_open(g, B2X_FEW, name, "i64", "void");
        for (uint32_t k = 0u; k < BUSTER_B2X_WIDE_VALUES; k += 1u)
        {
            b2x_wide_load(g, "v128", VALUES + k, k);
        }
        for (uint32_t k = 0u; k < 8u; k += 1u)
        {
            b2x_wide_load(g, "v256", WHOLE + k, 40u + k);
        }
        for (uint32_t k = 0u; k < 8u; k += 1u)
        {
            b2x_put(g, "  %%%u:v128 = vec.un half %%%u imm 1\n", HALVES + k, WHOLE + k);
            b2x_wide_store(g, HALVES + k, k);
        }
        for (uint32_t k = 0u; k < BUSTER_B2X_WIDE_VALUES; k += 1u)
        {
            b2x_wide_store(g, VALUES + k, 8u + k);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// Sums and products of sixteen different NaNs, each of the first eight with one of the others. Where the first is in one of xmm0 to
// xmm7 and the second isn't, the encoder lets them trade places, and the processor gives the other's bits.
static void b2x_gen_vec_nans(B2xGen* g)
{
    static const uint8_t ops[4] = { WF_VEC_ADDPS, WF_VEC_ADDPD, WF_VEC_MULPS, WF_VEC_MULPD };
    for (uint32_t i = 0u; i < 3u * BUSTER_B2X_COUNT(ops); i += 1u)
    {
        const B2xWide* const t = &b2x_vecs[2u + i / BUSTER_B2X_COUNT(ops)];
        const uint32_t what = ops[i % BUSTER_B2X_COUNT(ops)];
        const uint64_t nan = wf_ir_vec_lanes[what] == 4u ? UINT64_C(0x7FC000007FC00000) : UINT64_C(0x7FF8000000000000);
        char name[48];
        g->isa = t->isa;
        snprintf(name, sizeof(name), "nans_%s_%s", wf_ir_vec_names[what], t->name);
        b2x_wide_open(g, B2X_LOOP, name, "i64", "void");
        for (uint32_t k = 0u; k < 16u; k += 1u)
        {
            const uint64_t word = nan | (k + 1u) * UINT64_C(0x0000000100000001) | (k % 3u == 0u ? UINT64_C(1) << 63 : 0u);
            b2x_put(g, "  %%%u:%s = fconst 0x%llx 0x%llx\n", 100u + k, t->tys[0], (unsigned long long)word, (unsigned long long)(word ^ 0x100u));
        }
        for (uint32_t k = 0u; k < 8u; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", 200u + k, t->tys[0], wf_ir_vec_names[what], 100u + k, 108u + k);
        }
        for (uint32_t k = 0u; k < 24u; k += 1u)
        {
            b2x_wide_store(g, k < 8u ? 200u + k : 92u + k, k);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// The sum of a vector's lanes, as a reduction makes it: half on half down to 16 bytes, and from there on within the register.
static void b2x_gen_vec_sums(B2xGen* g)
{
    static const uint8_t ops[6] = { WF_VEC_PADDB, WF_VEC_PADDW, WF_VEC_PADDD, WF_VEC_PADDQ, WF_VEC_ADDPS, WF_VEC_ADDPD };
    for (uint32_t i = 0u; i < 3u * BUSTER_B2X_COUNT(ops); i += 1u)
    {
        const B2xWide* const t = &b2x_vecs[2u + i / BUSTER_B2X_COUNT(ops)];
        const uint32_t what = ops[i % BUSTER_B2X_COUNT(ops)];
        const uint32_t lane = wf_ir_vec_lanes[what];
        const char* const op = wf_ir_vec_names[what];
        const char* const real = b2x_vec_real(what);
        char name[48];
        g->isa = t->isa;
        snprintf(name, sizeof(name), "sum_%s_%s", op, t->name);
        b2x_vec_open(g, B2X_FEW, name, t, real);
        // What is added goes to memory too, since lanes that change places add up to the same.
        b2x_wide_store(g, 50u, 1u);
        uint32_t from = 50u;
        for (uint32_t bytes = b2x_vec_bytes(t) / 2u; bytes >= 16u; bytes /= 2u)
        {
            const char* const to = bytes == 32u ? "v256" : "v128";
            b2x_put(g, "  %%%u:%s = vec.un half %%%u imm 0\n  %%%u:%s = vec.un half %%%u imm 1\n  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", from + 10u, to, from, from + 11u, to, from, from + 12u, to, op, from + 10u,
                    from + 11u);
            from += 12u;
        }
        for (uint32_t bytes = 8u; bytes >= lane; bytes /= 2u)
        {
            b2x_put(g, "  %%%u:v128 = vec.un ", from + 10u);
            b2x_put(g, bytes == 8u ? "pshufd %%%u imm 78\n" : bytes == 4u ? "pshufd %%%u imm 177\n" : bytes == 2u ? "psrldi %%%u imm 16\n" : "psrlwi %%%u imm 8\n", from);
            b2x_put(g, "  %%%u:v128 = vec.bin %s %%%u, %%%u imm 0\n", from + 12u, op, from, from + 10u);
            from += 12u;
        }
        // The sum of two NaNs has bits that aren't defined. A function can't return those, but store them.
        const char* const scalar = real != NULL ? real : lane == 8u ? "i64" : "i32";
        b2x_put(g, "  %%130:%s = vec.un %s %%%u imm 0\n  %%132:ptr = symaddr @slot\n", scalar, real != NULL ? "to.fp" : "to.int", from);
        if (lane < 4u)
        {
            b2x_put(g, "  %%131:i%u = trunc %%130\n", 8u * lane);
        }
        b2x_put(g, "  store %%132, %%%u align 1 alias 0\n  ret\n}\n", lane < 4u ? 131u : 130u);
    }
    g->isa = NULL;
}

// Forty vectors that all live on, and operations on pairs of them whose results do too: most operands and results are in slots, and
// each operation borrows what it needs. The operations take turns, so that each has several of them.
static void b2x_gen_vec_crowded(B2xGen* g)
{
    enum
    {
        VALUES = 100,
        SCALARS = 200,
        RESULTS = 300,
        HALVES = 400,
    };
    for (uint32_t i = 0u; i < 3u * 6u; i += 1u)
    {
        const B2xWide* const t = &b2x_vecs[2u + i / 6u];
        const char* const type = t->tys[0];
        const char* const half = b2x_vec_bytes(t) == 64u ? "v256" : "v128";
        uint32_t what = i % 6u * 13u; // the first function's operations start here, and the next one's further on
        char name[48];
        g->isa = t->isa;
        snprintf(name, sizeof(name), "crowded_vectors_%s_%u", t->name, i % 6u);
        b2x_wide_open(g, B2X_FEW, name, "i64, f64", "void");
        for (uint32_t k = 0u; k < BUSTER_B2X_WIDE_VALUES; k += 1u)
        {
            b2x_wide_load(g, type, VALUES + k, k);
        }
        b2x_put(g, "  %%%u:i8 = trunc %%0\n  %%%u:i16 = trunc %%0\n  %%%u:i32 = trunc %%0\n  %%%u:f32 = fptrunc %%1\n", (uint32_t)SCALARS, SCALARS + 1u, SCALARS + 2u, SCALARS + 3u);
        for (uint32_t k = 0u; k < 16u; k += 1u)
        {
            do
            {
                what = (what + 1u) % WF_VEC_COUNT;
            } while (!b2x_vec_there(what, t) || what == WF_VEC_HALF);
            const char* const op = wf_ir_vec_names[what];
            const uint32_t a = VALUES + (7u * k) % BUSTER_B2X_WIDE_VALUES;
            const uint32_t b = VALUES + (11u * k + 5u) % BUSTER_B2X_WIDE_VALUES;
            if (wf_ir_vec_shapes[what] == WF_VEC_SHAPE_SPLAT)
            {
                const uint32_t lane = wf_ir_vec_lanes[what];
                const uint32_t from = what == WF_VEC_SPLATSS ? SCALARS + 3u : what == WF_VEC_SPLATSD ? 1u : lane == 8u ? 0u : SCALARS + lane / 2u;
                b2x_put(g, "  %%%u:%s = vec.un %s %%%u imm 0\n", RESULTS + k, type, op, from);
            }
            else if (wf_ir_vec_is_unary(what))
            {
                b2x_put(g, "  %%%u:%s = vec.un %s %%%u imm %u\n", RESULTS + k, type, op, a, 1u + k % 7u);
            }
            else
            {
                b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", RESULTS + k, type, op, a, b);
            }
            if (k % 4u == 3u)
            {
                b2x_put(g, "  %%%u:%s = vec.un half %%%u imm %u\n", HALVES + k / 4u, half, VALUES + 39u - k, 1u - k / 4u % 2u);
            }
        }
        for (uint32_t k = 0u; k < 4u; k += 1u)
        {
            b2x_wide_store(g, HALVES + k, k);
        }
        for (uint32_t k = 0u; k < 16u; k += 1u)
        {
            b2x_wide_store(g, RESULTS + k, 4u + k);
        }
        // Thirty-six of the values: @wide_out has no room for more.
        for (uint32_t k = 0u; k < 36u; k += 1u)
        {
            b2x_wide_store(g, VALUES + k, 20u + k);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// b2x_gen_random_vectors with vectors of T's: more of them than there are registers, a call, constants, splats, selects, a loop that
// carries four and changes their places, and a result from every one.
static void b2x_gen_random_wide(B2xGen* g, uint32_t n)
{
    enum
    {
        PHI = 4000,
        SUM = 6000,
    };
    const B2xWide* const t = &b2x_vecs[2u + n % 3u];
    const char* const type = t->tys[0];
    char name[32];
    snprintf(name, sizeof(name), "random_wide_%u", n);
    g->isa = t->isa;
    g->seed = (n + 1u) * UINT64_C(0xD1B54A32D192ED03);
    b2x_wide_open(g, B2X_RANDOM, name, "i64, i64, i64, i64", "void");
    B2xPool pool = { .count = 0u };
    for (uint32_t k = 0u; k < 3u; k += 1u)
    {
        b2x_wide_load(g, type, 50u + k, b2x_pick(g, BUSTER_B2X_WIDE_SLOTS));
        b2x_keep(&pool, 50u + k);
    }
    uint32_t next = 1000u;
    const uint32_t before = 20u + b2x_pick(g, 40u);
    const uint32_t inside = 2u + b2x_pick(g, 14u);
    B2xPool inner = pool;
    for (uint32_t k = 0u; k < before + inside; k += 1u)
    {
        if (k == before)
        {
            b2x_put(g, "  %%5000:i64 = iconst 0\n  br bb1\nbb1:\n");
            for (uint32_t c = 0u; c < 4u; c += 1u)
            {
                b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", PHI + c, type, b2x_any(g, &pool), c == 3u ? 5003u : PHI + c + 1u);
            }
            b2x_put(g, "  %%5001:i64 = phi2 %%5000, %%5005\n");
            inner = pool;
            for (uint32_t c = 0u; c < 4u; c += 1u)
            {
                b2x_keep(&inner, PHI + c);
            }
        }
        B2xPool* const from = k < before ? &pool : &inner;
        const uint32_t a = b2x_any(g, from);
        const uint32_t b = b2x_any(g, from);
        const uint32_t kind = b2x_pick(g, 16u);
        if (kind == 0u)
        {
            b2x_put(g, "  %%%u:%s = call @h_mix_%s(%%%u, %%%u)\n", next, type, t->name, a, b);
        }
        else if (kind == 1u)
        {
            const uint32_t pieces = 1u << b2x_pick(g, b2x_vec_bytes(t) == 64u ? 3u : 2u);
            b2x_put(g, "  %%%u:%s = fconst", next, type);
            for (uint32_t p = 0u; p < 2u * pieces; p += 1u)
            {
                b2x_put(g, " 0x%x", b2x_pick(g, 1u << 16));
            }
            b2x_put(g, "\n");
        }
        else if (kind == 2u)
        {
            b2x_put(g, "  %%%u:%s = vec.un splat.q %%%u imm 0\n", next, type, b2x_pick(g, 4u));
        }
        else if (kind == 3u)
        {
            b2x_put(g, "  %%%u:i1 = icmp slt %%%u, %%%u\n  %%%u:%s = select %%%u, %%%u, %%%u\n", next + 20000u, b2x_pick(g, 2u), 2u + b2x_pick(g, 2u), next, type, next + 20000u, a, b);
        }
        else
        {
            // Floating point would turn most of the bits into NaNs.
            uint32_t what = 0u;
            do
            {
                what = b2x_pick(g, WF_VEC_COUNT);
            } while (!b2x_vec_there(what, t) || b2x_vec_real(what) != NULL || wf_ir_vec_shapes[what] == WF_VEC_SHAPE_SPLAT || what == WF_VEC_HALF);
            const bool one = wf_ir_vec_is_unary(what);
            b2x_put(g, one ? "  %%%u:%s = vec.un %s %%%u imm %u\n" : "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", next, type, wf_ir_vec_names[what], a, one ? 1u + b2x_pick(g, 7u) : b);
        }
        b2x_keep(from, next);
        next += 1u;
    }
    b2x_put(g, "  %%5002:%s = vec.bin pxor %%%u, %%%u imm 0\n  %%5003:%s = vec.bin paddq %%5002, %%%u imm 0\n  %%5004:i64 = iconst 1\n  %%5005:i64 = add %%5001, %%5004\n  %%5006:i64 = iconst 4\n"
               "  %%5007:i1 = icmp ult %%5005, %%5006\n  cond_br %%5007, bb1, bb2\nbb2:\n", type, next - 1u, (uint32_t)PHI, type, PHI + 1u);
    uint32_t sum = 5003u;
    for (uint32_t k = 0u; k < pool.count; k += 1u)
    {
        b2x_put(g, "  %%%u:%s = vec.un psllqi %%%u imm 1\n  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", SUM + 2u * k, type, sum, SUM + 2u * k + 1u, type, k % 2u == 0u ? "paddb" : "psubd", SUM + 2u * k,
                pool.ids[k]);
        sum = SUM + 2u * k + 1u;
    }
    b2x_wide_store(g, sum, 0u);
    b2x_put(g, "  ret\n}\n");
    g->isa = NULL;
}

// ---------------------------------------------------------------------------
// Twins with constants
// ---------------------------------------------------------------------------

// What a line of a function's text makes.
typedef struct B2xRow B2xRow;
struct B2xRow
{
    uint32_t id;
    char type[8];
    bool param;
    bool source; // more than 16 bytes from memory or from a parameter
};

static B2xRow b2x_row(const char* line, size_t len)
{
    char head[64];
    char op[16];
    B2xRow row = { .id = 0u };
    const size_t n = len < sizeof(head) - 1u ? len : sizeof(head) - 1u;
    memcpy(head, line, n);
    head[n] = '\0';
    if (sscanf(head, " %%%u:%7s = %15s", &row.id, row.type, op) == 3)
    {
        row.param = strcmp(op, "param") == 0;
        row.source = (row.param || strcmp(op, "load") == 0) && (strcmp(row.type, "v256") == 0 || strcmp(row.type, "v512") == 0);
    }
    return row;
}

// ROW's value as a constant, in one of eight forms: zeros, ones, 8 bytes that repeat, 16 that begin with zeros, 32 that begin with
// ones, 64 if it has as many, 8 that repeat but are written as often as they can be, and 8 of which only the last are different.
static void b2x_put_constant(B2xGen* g, const B2xRow* row, uint32_t n)
{
    static const uint8_t pieces[8] = { 1u, 1u, 1u, 1u, 2u, 4u, 4u, 4u };
    const uint32_t form = n % 8u;
    const uint32_t most = row->type[1] == '2' ? 2u : 4u;
    const uint32_t words = 2u * (pieces[form] < most ? pieces[form] : most);
    const uint64_t repeats = UINT64_C(0x8000000100000003) + n;
    b2x_put(g, "  %%%u:%s = fconst", row->id, row->type);
    for (uint32_t k = 0u; k < words; k += 1u)
    {
        const bool same = form == 2u || form == 6u || (form == 7u && k + 1u != words);
        const uint64_t differs = (n + 1u) * UINT64_C(0x9E3779B97F4A7C15) + k * UINT64_C(0x0123456789ABCDEF);
        const bool zeros = form == 0u || (form == 3u && k == 0u);
        const bool ones = form == 1u || (form == 4u && k == 0u);
        b2x_put(g, " 0x%llx", (unsigned long long)(zeros ? 0u : ones ? UINT64_MAX : same ? repeats : differs));
    }
    b2x_put(g, "\n");
}

static const char* b2x_line_end(const char* line, const char* end)
{
    const char* const at = (const char*)memchr(line, '\n', (size_t)(end - line));
    return at != NULL ? at + 1 : end;
}

// Appends case C's twin, whose text is C's from TEXT to END with constants for every third of its SOURCES. *COUNT counts them all.
static void b2x_constants_put(B2xGen* g, uint32_t c, const char* text, const char* end, uint32_t sources, uint32_t* count)
{
    const uint32_t step = sources < 3u ? sources : 3u;
    B2xCase* const twin = &g->cases[g->count];
    B2xRow held[8]; // constants in the place of parameters, which go behind the last of these
    uint32_t held_count = 0u;
    uint32_t seen = 0u;
    const int named = snprintf(twin->name, sizeof(twin->name), "%s_constants", g->cases[c].name);
    g->failed = g->failed || named < 0 || (size_t)named >= sizeof(twin->name);
    twin->inputs = g->cases[c].inputs;
    twin->most = g->cases[c].inputs == B2X_ANY ? 0u : BUSTER_B2X_LANES; // the first need all theirs to reach every argument
    g->count += 1u;
    b2x_put(g, "fn @%s(", twin->name);
    for (const char* line = text; line < end;)
    {
        const char* const next = b2x_line_end(line, end);
        const B2xRow row = b2x_row(line, (size_t)(next - line));
        const bool constant = row.source && seen % step == c % step && (!row.param || held_count < BUSTER_B2X_COUNT(held));
        seen += row.source ? 1u : 0u;
        for (uint32_t k = 0u; k < held_count && line[0] == ' ' && !row.param; k += 1u)
        {
            b2x_put_constant(g, &held[k], *count);
            *count += 1u;
        }
        held_count = line[0] == ' ' && !row.param ? 0u : held_count;
        if (constant && row.param)
        {
            held[held_count] = row;
            held_count += 1u;
        }
        else if (constant)
        {
            b2x_put_constant(g, &row, *count);
            *count += 1u;
        }
        else
        {
            b2x_put(g, "%.*s", (int)(next - line), line);
        }
        line = next;
    }
}

// The twins of the cases from FIRST on, whose texts start at FROM. Helpers that aren't cases stand between them.
static void b2x_gen_constants(B2xGen* g, uint32_t first, size_t from)
{
    const uint32_t last = g->count;
    const char* const end = g->text + g->used;
    uint32_t count = 0u;
    uint32_t c = first;
    for (const char* text = g->text + from; text < end && c < last && !g->failed;)
    {
        char head[96];
        const int head_len = snprintf(head, sizeof(head), "fn @%s(", g->cases[c].name);
        const bool mine = strncmp(text, head, (size_t)head_len) == 0;
        const bool wanted = g->beside_step != 0u && ((c * 0x9E3779B1u) >> 16) % g->beside_step == 0u; // of each kind some, whatever their order
        const char* after = text;
        uint32_t sources = 0u;
        for (bool inside = true; inside && after < end;)
        {
            const char* const next = b2x_line_end(after, end);
            sources += b2x_row(after, (size_t)(next - after)).source ? 1u : 0u;
            inside = after[0] != '}' && strncmp(text, "fn @", 4u) == 0;
            after = next;
        }
        if (mine && wanted && sources != 0u && g->count < BUSTER_B2X_CASE_CAP)
        {
            b2x_constants_put(g, c, text + head_len, after, sources, &count);
        }
        c += mine ? 1u : 0u;
        text = after;
    }
    g->failed = g->failed || c != last;
}

#define BUSTER_B2X_RANDOM_WIDE 120u

static void b2x_gen_vec(B2xGen* g)
{
    // What b2x_vec_open turns, in each 16 bytes: nothing in one lane, and in the other all bits, the sign of each size, or an exponent.
    static const uint64_t turned[16] = {
        0u, UINT64_MAX, UINT64_C(0x8000000000000000), 0u, 0u, UINT64_C(0x0000000080000000), UINT64_C(0x7FF0000000000000), 1u,
        UINT64_MAX, 0u, 0u, UINT64_C(0x8000000000000000), UINT64_C(0x8000000080000000), 0u, 0u, UINT64_C(0x7F8000007F800000),
    };
    b2x_put(g, "global @vec_in data align 64 size 128 = hex \"");
    for (uint32_t i = 0u; i < 128u; i += 1u)
    {
        b2x_put(g, "%02x", (uint32_t)(turned[i / 8u] >> (8u * (i % 8u))) & 255u);
    }
    b2x_put(g, "\"\n");
    for (uint32_t v = 2u; v < BUSTER_B2X_COUNT(b2x_vecs); v += 1u)
    {
        b2x_fill(g, "fn @h_mix_$a($b, $b) -> $b [auto$c] {\nbb0:\n  %0:$b = param 0\n  %1:$b = param 1\n  %2:$b = vec.bin psubd %1, %0 imm 0\n  ret %2\n}\n",
                 BUSTER_B2X_ARGS(b2x_vecs[v].name, b2x_vecs[v].tys[0], b2x_vecs[v].isa));
    }
    b2x_gen_vec_two(g);
    g->most = BUSTER_B2X_LANES;
    b2x_gen_vec_shifts(g);
    b2x_gen_vec_splats(g);
    b2x_gen_vec_halves(g);
    b2x_gen_vec_low_halves(g);
    b2x_gen_vec_nans(g);
    b2x_gen_vec_sums(g);
    b2x_gen_vec_crowded(g);
    // As few of the large ones as of the twins, when those are few.
    for (uint32_t n = 0u; n < BUSTER_B2X_RANDOM_WIDE; n += g->beside_step > 1u ? g->beside_step : 1u)
    {
        b2x_gen_random_wide(g, n);
    }
    g->most = 0u;
}
