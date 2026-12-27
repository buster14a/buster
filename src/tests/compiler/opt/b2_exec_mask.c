// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Masks for wf_opt_b2_test --exec (#6125), all for x86-64-v4: each operation of BUSTER_WF_VEC_LIST that has one, with operands that live on
// or die, are the same, constants, in slots or in a loop; the two arms of an `if`; more masks and vectors than registers; and random ones.
//
// A result goes to memory together with the operands that live on, so that one lost for a borrowed register shows by itself. Masks get
// there as they are, where no operation could hide a wrong bit.
// Last come the twins X_masks of tests/compiler/opt/b2_exec_wide.c's functions, whose values of 32 and 64 bytes are masks instead: loops
// that move up to 40 of them, selects, switches and computed gotos.
// tests/compiler/opt/b2_exec_cases.c includes this file.
#pragma once

// The vectors whose lanes the masks here stand for.
static const uint8_t b2x_mask_vecs[3] = { 1u, 3u, 4u };

static uint32_t b2x_mask_size(uint32_t lanes)
{
    return lanes > 32u ? 3u : lanes > 16u ? 2u : lanes > 8u ? 1u : 0u;
}

// Makes %53, 64 mixed bits, of parameter %0, which is an i64 or, with REAL, of that type, and of them mask %52 of LANES lanes: each value
// of the parameter gives others.
static void b2x_mask_active(B2xGen* g, const char* real, uint32_t lanes)
{
    const uint32_t size = b2x_mask_size(lanes);
    const bool half = real != NULL && real[1] == '3';
    b2x_put(g, half ? "  %%43:i32 = bitcast %%0\n  %%44:i64 = zext %%43\n" : "  %%44:i64 = bitcast %%0\n");
    b2x_put(g, "  %%45:i64 = iconst 0x9e3779b97f4a7c15\n  %%46:i64 = add %%44, %%45\n  %%47:i64 = mul %%46, %%45\n  %%48:i64 = iconst 29\n  %%49:i64 = lshr %%47, %%48\n  %%53:i64 = xor %%47, %%49\n");
    if (size != 3u)
    {
        b2x_put(g, "  %%54:i%u = trunc %%53\n", 8u << size);
    }
    b2x_put(g, "  %%52:%s = vec.un mask.from.int %%%u imm 0\n", b2x_masks[size], size != 3u ? 54u : 53u);
}

// NAME and TAIL with an underscore for each dot, since a function's name goes into others.
static void b2x_mask_name(char* out, size_t room, const char* op, const char* type, const char* tail)
{
    snprintf(out, room, "%s_%s_%s", op, type, tail);
    for (char* p = out; *p != '\0'; p += 1)
    {
        *p = *p == '.' ? '_' : *p;
    }
}

// The callee that writes every register for masks and vectors, as one that C code calls may: more of each are needed at once than there
// are. What it computes goes to @big.
static void b2x_gen_mask_callee(B2xGen* g)
{
    enum
    {
        MASKS = 100,
        VECTORS = 200,
        PLACES = 300,
        SUMS = 400,
        COUNT = 8,
        VECTOR_COUNT = 33,
    };
    b2x_put(g, "fn @h_every(i64) -> void [auto, x86-64-v4] {\nbb0:\n  %%0:i64 = param 0\n  %%1:ptr = symaddr @big\n  %%2:k64 = vec.un mask.from.int %%0 imm 0\n");
    g->temp = BUSTER_B2X_TEMPS;
    for (uint32_t k = 0u; k < COUNT; k += 1u)
    {
        b2x_wide_load(g, "k64", MASKS + k, k);
    }
    for (uint32_t k = 0u; k < VECTOR_COUNT; k += 1u)
    {
        b2x_wide_load(g, "v512", VECTORS + k, COUNT + k);
    }
    for (uint32_t k = 0u; k < COUNT; k += 1u)
    {
        b2x_put(g, "  %%%u:k64 = vec.bin mask.xor %%%u, %%2 imm 0\n  %%%u:i64 = iconst %u\n  %%%u:ptr = ptradd %%1, %%%u\n  store %%%u, %%%u align 1 alias 0\n", SUMS + k, MASKS + k, PLACES + 2u * k, 64u + 8u * k,
                PLACES + 2u * k + 1u, PLACES + 2u * k, PLACES + 2u * k + 1u, SUMS + k);
    }
    uint32_t sum = VECTORS;
    for (uint32_t k = 1u; k < VECTOR_COUNT; k += 1u)
    {
        b2x_put(g, "  %%%u:v512 = vec.bin psubb %%%u, %%%u imm 0\n", SUMS + COUNT + k, sum, VECTORS + k);
        sum = SUMS + COUNT + k;
    }
    b2x_put(g, "  store %%1, %%%u align 1 alias 0\n  ret\n}\n", sum);
}

// A call of that, across which nothing stays in a register.
static void b2x_mask_away(B2xGen* g)
{
    const uint32_t t = b2x_temps(g, 1u);
    b2x_put(g, "  %%%u:i64 = iconst 77\n  call @h_every(%%%u)\n", t, t);
}

enum B2xMaskForm
{
    B2X_MASK_LIVE,  // all operands live on
    B2X_MASK_DIES,  // none does
    B2X_MASK_SAME,  // both are one
    B2X_MASK_SLOTS, // all come from slots, and the result goes to one
    B2X_MASK_SOME,  // a mask is a constant with some bits
    B2X_MASK_EVERY, // or with all of them, which is every lane
    B2X_MASK_LOOP,  // the result is the next turn's operand
    B2X_MASK_FORMS,
};
static const char* const b2x_mask_forms[B2X_MASK_FORMS] = { "live", "dies", "same", "slots", "some", "every", "loop" };

// One of comparison WHAT's orders, by N, that is about less or greater: few pairs of values are equal or have a NaN.
static uint32_t b2x_mask_order(uint32_t what, uint32_t n)
{
    return 4u * (n / 2u % ((wf_ir_vec_last_imm(what) + 1u) / 4u)) + 1u + n % 2u;
}

// Comparisons of vectors %50 and %51 under mask %52: every order one after another, then one of them in each form.
static void b2x_gen_mask_compares(B2xGen* g)
{
    for (uint32_t i = 0u; i < 10u * 3u * (B2X_MASK_FORMS + 4u); i += 1u)
    {
        const uint32_t what = WF_VEC_CMPI8 + i / (3u * (B2X_MASK_FORMS + 4u));
        const B2xWide* const t = &b2x_vecs[b2x_mask_vecs[i / (B2X_MASK_FORMS + 4u) % 3u]];
        const uint32_t form = i % (B2X_MASK_FORMS + 4u);
        const bool orders = form >= B2X_MASK_FORMS;
        const uint32_t first = orders ? 8u * (form - B2X_MASK_FORMS) : 0u;
        const uint32_t lane = wf_ir_vec_lanes[what];
        const uint32_t lanes = b2x_vec_bytes(t) / lane;
        const char* const op = wf_ir_vec_names[what];
        const char* const type = b2x_masks[b2x_mask_size(lanes)];
        const char* const real = what == WF_VEC_CMPF32 ? "f32" : what == WF_VEC_CMPF64 ? "f64" : NULL;
        const uint32_t order = b2x_mask_order(what, i * 7u);
        char name[48];
        if (first > wf_ir_vec_last_imm(what))
        {
            continue;
        }
        g->isa = t->isa;
        char tail[16];
        snprintf(tail, sizeof(tail), "orders%u", first);
        b2x_mask_name(name, sizeof(name), op, t->name, orders ? tail : b2x_mask_forms[form]);
        // A value compared with itself gives the same for every other one, which hides a mistake. Of a few lanes it takes many inputs to
        // show one.
        g->most = 0u;
        b2x_vec_open(g, orders || real != NULL || lanes <= 4u ? B2X_ANY : B2X_FEW, name, t, real);
        // And in a loop each lane depends on the one before it, so that four have too few.
        g->cases[g->count - 1u].inputs = form == B2X_MASK_SAME || (form == B2X_MASK_LOOP && lanes <= 4u) ? B2X_LOOP : g->cases[g->count - 1u].inputs;
        if (form == B2X_MASK_EVERY || form == B2X_MASK_SOME)
        {
            b2x_put(g, "  %%52:%s = iconst 0x%llx\n", type, (unsigned long long)((form == B2X_MASK_SOME ? UINT64_C(0xD6D6D6D6D6D6D6D6) : UINT64_MAX) & (UINT64_MAX >> (64u - lanes))));
        }
        else
        {
            b2x_mask_active(g, real, lanes);
        }
        // No lane of 16 bytes of %50 and %51 can be equal, but one of %50 and the scalar in %26's lanes.
        const uint32_t second = form == B2X_MASK_SAME ? 50u : b2x_vec_bytes(t) == 16u ? 26u : 51u;
        if (form == B2X_MASK_LOOP)
        {
            b2x_put(g, "  %%30:i64 = iconst 0\n  %%31:i64 = iconst 1\n  %%32:i64 = iconst 3\n  br bb1\nbb1:\n  %%70:i64 = phi2 %%30, %%71\n  %%72:%s = phi2 %%52, %%61\n"
                       "  %%60:%s = vec.cmp %s %%50, %%51, %%72 imm %u\n  %%62:%s = vec.bin mask.xor %%60, %%52 imm 0\n  %%61:%s = vec.un mask.shl %%62 imm 1\n"
                       "  %%71:i64 = add %%70, %%31\n  %%73:i1 = icmp ult %%71, %%32\n  cond_br %%73, bb1, bb2\nbb2:\n", type, type, op, order, type, type);
            b2x_wide_store(g, 61u, 1u);
        }
        else
        {
            if (form == B2X_MASK_DIES || form == B2X_MASK_EVERY)
            {
                b2x_wide_store(g, 50u, 2u);
                b2x_wide_store(g, second, 3u);
                b2x_wide_store(g, 52u, 4u);
            }
            if (form == B2X_MASK_SLOTS)
            {
                b2x_mask_away(g);
            }
            for (uint32_t k = 0u; k < (orders ? 8u : 1u); k += 1u)
            {
                b2x_put(g, "  %%%u:%s = vec.cmp %s %%50, %%%u, %%52 imm %u\n", 60u + k, type, op, second, orders ? first + k : order);
                if (k != 0u)
                {
                    b2x_wide_store(g, 60u + k, 4u + k);
                }
            }
            if (form == B2X_MASK_SLOTS)
            {
                b2x_mask_away(g);
            }
        }
        b2x_wide_store(g, 60u, 0u);
        if (form == B2X_MASK_EVERY)
        {
            // Only the comparison does without the constant.
            b2x_put(g, "  %%63:%s = vec.bin mask.xor %%60, %%52 imm 0\n", type);
            b2x_wide_store(g, 63u, 5u);
        }
        if (form != B2X_MASK_DIES && form != B2X_MASK_EVERY)
        {
            b2x_wide_store(g, 50u, 2u);
            b2x_wide_store(g, second, 3u);
            b2x_wide_store(g, 52u, 4u);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// Blends of vectors %50 and %51 by mask %52, and vectors made of a mask's bits.
static void b2x_gen_mask_blends(B2xGen* g)
{
    for (uint32_t i = 0u; i < 8u * 3u * B2X_MASK_FORMS; i += 1u)
    {
        const uint32_t what = WF_VEC_BLENDB + i / (3u * B2X_MASK_FORMS);
        const B2xWide* const t = &b2x_vecs[b2x_mask_vecs[i / B2X_MASK_FORMS % 3u]];
        const uint32_t form = i % B2X_MASK_FORMS;
        const bool blends = wf_ir_vec_shapes[what] == WF_VEC_SHAPE_BLEND;
        const uint32_t lane = wf_ir_vec_lanes[what];
        const char* const op = wf_ir_vec_names[what];
        const char* const vector = t->tys[0];
        char name[48];
        char made[96];
        if (form == B2X_MASK_EVERY || (!blends && (form == B2X_MASK_SAME || form == B2X_MASK_LOOP)))
        {
            continue; // the first gives one of the operands
        }
        g->isa = t->isa;
        b2x_mask_name(name, sizeof(name), op, t->name, b2x_mask_forms[form]);
        g->most = 0u;
        b2x_vec_open(g, form == B2X_MASK_SAME ? B2X_LOOP : B2X_FEW, name, t, NULL);
        const uint32_t lanes = b2x_vec_bytes(t) / lane;
        if (form == B2X_MASK_SOME)
        {
            b2x_put(g, "  %%52:%s = iconst 0x%llx\n", b2x_masks[b2x_mask_size(lanes)], (unsigned long long)(UINT64_C(0xD6D6D6D6D6D6D6D6) & (UINT64_MAX >> (64u - lanes))));
        }
        else
        {
            b2x_mask_active(g, NULL, lanes);
        }
        snprintf(made, sizeof(made), blends ? "vec.ter %s %%%s, %%%s, %%52 imm 0" : "vec.un %s %%52 imm 0", op, form == B2X_MASK_LOOP ? "72" : "50", form == B2X_MASK_SAME ? "50" : "51");
        if (form == B2X_MASK_LOOP)
        {
            b2x_vec_loop(g, vector, false);
            b2x_put(g, "  %%60:%s = %s\n  %%61:%s = vec.bin paddw %%60, %%25 imm 0\n", vector, made, vector);
            b2x_vec_loop(g, vector, true);
            b2x_wide_store(g, 61u, 1u);
        }
        else
        {
            if (form == B2X_MASK_DIES)
            {
                b2x_wide_store(g, 50u, 2u);
                b2x_wide_store(g, 51u, 3u);
                b2x_wide_store(g, 52u, 4u);
            }
            if (form == B2X_MASK_SLOTS)
            {
                b2x_mask_away(g);
            }
            b2x_put(g, "  %%60:%s = %s\n", vector, made);
            if (form == B2X_MASK_SLOTS)
            {
                b2x_mask_away(g);
            }
        }
        b2x_wide_store(g, 60u, 0u);
        if (form != B2X_MASK_DIES)
        {
            b2x_wide_store(g, 50u, 2u);
            b2x_wide_store(g, 51u, 3u);
            b2x_wide_store(g, 52u, 4u);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// The logic of masks %2 and %3, made of the parameters: each operation at each size.
static void b2x_gen_mask_logic(B2xGen* g)
{
    static const uint8_t ops[6] = { WF_VEC_KAND, WF_VEC_KANDN, WF_VEC_KOR, WF_VEC_KXOR, WF_VEC_KNOT, WF_VEC_KJOIN };
    static const uint64_t constants[2][2] = { { UINT64_C(0xA5C3960FF05A3C69), UINT64_C(0x5A3C69F00FA5C396) }, { 0u, UINT64_MAX } };
    g->isa = b2x_vecs[4].isa;
    for (uint32_t i = 0u; i < BUSTER_B2X_COUNT(ops) * 4u * B2X_MASK_FORMS; i += 1u)
    {
        const uint32_t what = ops[i / (4u * B2X_MASK_FORMS)];
        const uint32_t size = i / B2X_MASK_FORMS % 4u;
        const uint32_t form = i % B2X_MASK_FORMS;
        const bool one = what == WF_VEC_KNOT;
        const bool join = what == WF_VEC_KJOIN;
        const char* const type = b2x_masks[size];
        const char* const wide = b2x_masks[join && size < 3u ? size + 1u : size];
        const char* const op = wf_ir_vec_names[what];
        char name[48];
        char params[16];
        if ((join && (size == 3u || form == B2X_MASK_LOOP)) || (one && (form == B2X_MASK_SAME || form == B2X_MASK_SOME || form == B2X_MASK_EVERY)))
        {
            continue;
        }
        b2x_mask_name(name, sizeof(name), op, type, b2x_mask_forms[form]);
        snprintf(params, sizeof(params), "%s, %s", b2x_ints[size], b2x_ints[size]);
        g->most = 0u;
        // Where a constant decides all bits, or both operands are one, a mistake can hide.
        b2x_wide_open(g, form == B2X_MASK_EVERY || form == B2X_MASK_SAME ? B2X_LOOP : B2X_ANY, name, params, "void");
        b2x_put(g, "  %%2:%s = vec.un mask.from.int %%0 imm 0\n  %%3:%s = vec.un mask.from.int %%1 imm 0\n", type, type);
        const uint32_t second = form == B2X_MASK_SAME ? 2u : 3u;
        if (form == B2X_MASK_EVERY || form == B2X_MASK_SOME)
        {
            // On either side.
            for (uint32_t k = 0u; k < 2u; k += 1u)
            {
                b2x_put(g, "  %%%u:%s = iconst 0x%llx\n  %%%u:%s = vec.bin %s %%2, %%%u imm 0\n  %%%u:%s = vec.bin %s %%%u, %%3 imm 0\n", 10u + k, type,
                        (unsigned long long)(constants[form == B2X_MASK_EVERY ? 1u : 0u][k] & (UINT64_MAX >> (64u - (8u << size)))), 60u + 2u * k, wide, op, 10u + k, 61u + 2u * k, wide, op, 10u + k);
            }
            for (uint32_t k = 1u; k < 4u; k += 1u)
            {
                b2x_wide_store(g, 60u + k, 4u + k);
            }
        }
        else if (form == B2X_MASK_LOOP)
        {
            b2x_put(g, "  %%30:i64 = iconst 0\n  %%31:i64 = iconst 1\n  %%32:i64 = iconst 3\n  br bb1\nbb1:\n  %%70:i64 = phi2 %%30, %%71\n  %%72:%s = phi2 %%2, %%61\n", type);
            b2x_put(g, one ? "  %%60:%s = vec.un %s %%72 imm 0\n" : "  %%60:%s = vec.bin %s %%72, %%3 imm 0\n", type, op);
            b2x_put(g, "  %%61:%s = vec.un mask.shl %%60 imm 1\n  %%71:i64 = add %%70, %%31\n  %%73:i1 = icmp ult %%71, %%32\n  cond_br %%73, bb1, bb2\nbb2:\n", type);
            b2x_wide_store(g, 61u, 1u);
        }
        else
        {
            if (form == B2X_MASK_SLOTS)
            {
                b2x_mask_away(g);
            }
            b2x_put(g, one ? "  %%60:%s = vec.un %s %%2 imm 0\n" : "  %%60:%s = vec.bin %s %%2, %%%u imm 0\n", wide, op, second);
            if (form == B2X_MASK_SLOTS)
            {
                b2x_mask_away(g);
            }
        }
        b2x_wide_store(g, 60u, 0u);
        if (form != B2X_MASK_DIES)
        {
            b2x_wide_store(g, 2u, 2u);
            b2x_wide_store(g, 3u, 3u);
        }
        b2x_put(g, "  ret\n}\n");
    }
    // Shifts by counts from past the last bit down to 0, most of which shift out what a mistake leaves, and by 3 from a slot to a slot.
    for (uint32_t i = 0u; i < 2u * 4u * 2u; i += 1u)
    {
        const uint32_t size = i / 2u % 4u;
        const uint32_t bits = 8u << size;
        const uint32_t counts[7] = { 255u, bits + 1u, bits, bits - 1u, bits / 2u + 1u, 1u, 0u };
        const char* const type = b2x_masks[size];
        const char* const op = i < 8u ? "mask.shl" : "mask.shr";
        const bool slots = i % 2u != 0u;
        char name[48];
        b2x_mask_name(name, sizeof(name), op, type, slots ? "slots" : "counts");
        b2x_wide_open(g, slots ? B2X_ANY : B2X_LOOP, name, b2x_ints[size], "void");
        b2x_put(g, "  %%2:%s = vec.un mask.from.int %%0 imm 0\n", type);
        if (slots)
        {
            b2x_mask_away(g);
            b2x_put(g, "  %%60:%s = vec.un %s %%2 imm 3\n", type, op);
            b2x_mask_away(g);
        }
        for (uint32_t k = 0u; k < 7u && !slots; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = vec.un %s %%2 imm %u\n", 60u + k, type, op, counts[k]);
            b2x_wide_store(g, 60u + k, 1u + k);
        }
        b2x_wide_store(g, slots ? 60u : 2u, 0u);
        b2x_put(g, "  ret\n}\n");
    }
    // To and from integers, whose upper bits a parameter leaves open, and to each other size: at once, and through slots.
    for (uint32_t i = 0u; i < 4u * 4u * 2u; i += 1u)
    {
        const uint32_t from = i / 8u;
        const uint32_t to = i / 2u % 4u;
        const bool slots = i % 2u != 0u;
        char name[48];
        char tail[16];
        snprintf(tail, sizeof(tail), "%s_%s", b2x_masks[to], slots ? "slots" : "live");
        b2x_mask_name(name, sizeof(name), "mask.size", b2x_masks[from], tail);
        b2x_wide_open(g, B2X_ANY, name, b2x_ints[from], b2x_ints[to]);
        b2x_put(g, "  %%2:%s = vec.un mask.from.int %%0 imm 0\n", b2x_masks[from]);
        b2x_wide_store(g, 2u, 0u);
        if (slots)
        {
            b2x_mask_away(g);
        }
        if (from != to)
        {
            b2x_put(g, "  %%3:%s = vec.un mask.size %%2 imm 0\n", b2x_masks[to]);
        }
        if (slots && from != to)
        {
            b2x_mask_away(g);
        }
        b2x_put(g, "  %%4:%s = vec.un mask.to.int %%%u imm 0\n  ret %%4\n}\n", b2x_ints[to], from != to ? 3u : 2u);
    }
    g->isa = NULL;
}

// Whether one, or every one, of the active lanes is set: as a value, as a branch either way round, as both, as a choice, among all lanes of
// a constant, at the end of a loop whose next turn has another mask already, of masks in slots, as the end of a loop's only block, where a
// home of the mask is written before the branch, and in a block before the branch's, by when the masks are gone.
static void b2x_gen_mask_tests(B2xGen* g)
{
    static const char* const forms[10] = { "value", "branch", "both", "select", "every", "lanes", "loop", "slots", "turns", "later" };
    g->isa = b2x_vecs[4].isa;
    for (uint32_t i = 0u; i < 2u * 4u * BUSTER_B2X_COUNT(forms); i += 1u)
    {
        const char* const op = i < 4u * BUSTER_B2X_COUNT(forms) ? "mask.any" : "mask.all";
        const uint32_t size = i / BUSTER_B2X_COUNT(forms) % 4u;
        const uint32_t form = i % BUSTER_B2X_COUNT(forms);
        const char* const type = b2x_masks[size];
        const char* const ty = b2x_ints[size];
        const uint64_t all = UINT64_MAX >> (64u - (8u << size));
        char name[48];
        char params[16];
        b2x_mask_name(name, sizeof(name), op, type, forms[form]);
        snprintf(params, sizeof(params), "%s, %s", ty, ty);
        // With a mistake the loop of "turns" may not end.
        b2x_wide_open(g, form == 8u ? B2X_LOOP : B2X_ANY, name, params, "i32");
        b2x_put(g, "  %%2:%s = vec.un mask.from.int %%0 imm 0\n  %%3:%s = vec.un mask.from.int %%1 imm 0\n  %%10:i32 = iconst 10\n  %%11:i32 = iconst 21\n", type, type);
        switch (form)
        {
            case 0u: b2x_put(g, "  %%4:i1 = vec.bin %s %%2, %%3 imm 0\n  %%5:i32 = zext %%4\n  ret %%5\n}\n", op); break;
            case 1u: b2x_put(g, "  %%4:i1 = vec.bin %s %%2, %%3 imm 0\n  cond_br %%4, bb1, bb2\nbb1:\n  ret %%10\nbb2:\n  ret %%11\n}\n", op); break;
            case 2u:
                b2x_put(g, "  %%4:i1 = vec.bin %s %%2, %%3 imm 0\n  %%5:i32 = zext %%4\n  cond_br %%4, bb1, bb2\nbb1:\n  %%6:i32 = add %%5, %%10\n  ret %%6\nbb2:\n  %%7:i32 = add %%5, %%11\n  ret %%7\n}\n", op);
                break;
            case 3u: b2x_put(g, "  %%4:i1 = vec.bin %s %%2, %%3 imm 0\n  %%5:i32 = select %%4, %%10, %%11\n  ret %%5\n}\n", op); break;
            case 4u:
            case 5u:
            {
                // Two tests against one constant, a value and a branch. With every bit of the type they don't need the constant, but with those of a
                // few lanes they do. An operation between them needs it in both cases.
                const uint64_t lanes = form == 4u ? all : size == 0u ? 0x0Fu : all >> 1;
                b2x_put(g, "  %%8:%s = iconst 0x%llx\n  %%4:i1 = vec.bin %s %%2, %%8 imm 0\n  %%5:i32 = zext %%4\n  %%6:i32 = add %%5, %%10\n  %%7:%s = vec.bin mask.xor %%2, %%8 imm 0\n", type,
                        (unsigned long long)lanes, op, type);
                b2x_wide_store(g, 7u, 0u);
                b2x_put(g, "  %%9:i1 = vec.bin %s %%3, %%8 imm 0\n  cond_br %%9, bb1, bb2\nbb1:\n  ret %%6\nbb2:\n  ret %%5\n}\n", op);
                break;
            }
            case 6u:
                // The phi's old value is tested after its new one is there.
                b2x_put(g, "  %%30:i32 = iconst 0\n  %%31:i32 = iconst 1\n  %%32:i32 = iconst 70\n  br bb1\nbb1:\n  %%70:i32 = phi2 %%30, %%71\n  %%72:%s = phi2 %%2, %%60\n  %%60:%s = vec.un mask.shr %%72 imm 1\n"
                           "  %%71:i32 = add %%70, %%31\n  %%4:i1 = vec.bin %s %%72, %%3 imm 0\n  cond_br %%4, bb2, bb3\nbb2:\n  %%73:i1 = icmp ult %%71, %%32\n  cond_br %%73, bb1, bb3\nbb3:\n  ret %%71\n}\n", type, type, op);
                break;
            case 8u:
                // Until no bit is left, or not all of those in %8, which is one at least.
                b2x_put(g, "  %%7:%s = iconst 1\n  %%8:%s = vec.bin mask.or %%3, %%7 imm 0\n  %%30:i32 = iconst 0\n  %%31:i32 = iconst 1\n  br bb1\nbb1:\n  %%70:i32 = phi2 %%30, %%71\n  %%72:%s = phi2 %%2, %%60\n"
                           "  %%60:%s = vec.un mask.shr %%72 imm 1\n  %%71:i32 = add %%70, %%31\n  %%4:i1 = vec.bin %s %%72, %%8 imm 0\n  cond_br %%4, bb1, bb2\nbb2:\n  ret %%71\n}\n", type, type, type, type, op);
                break;
            case 9u:
                b2x_put(g, "  %%4:i1 = vec.bin %s %%2, %%3 imm 0\n  %%12:i1 = icmp slt %%0, %%1\n  cond_br %%12, bb1, bb2\nbb1:\n", op);
                b2x_mask_away(g);
                b2x_put(g, "  br bb2\nbb2:\n  cond_br %%4, bb3, bb4\nbb3:\n  ret %%10\nbb4:\n  ret %%11\n}\n");
                break;
            default:
                b2x_mask_away(g);
                b2x_put(g, "  %%4:i1 = vec.bin %s %%2, %%3 imm 0\n  cond_br %%4, bb1, bb2\nbb1:\n", op);
                b2x_wide_store(g, 2u, 0u);
                b2x_put(g, "  ret %%10\nbb2:\n");
                b2x_wide_store(g, 3u, 1u);
                b2x_put(g, "  ret %%11\n}\n");
                break;
        }
    }
    g->isa = NULL;
}

// `if (x < y) r = x - y; else r = x ^ y;` for some active lanes, as a vectorizer writes it: a comparison under the active mask, the other
// arm's mask, both arms, a blend for each, and tests of both masks.
static void b2x_gen_mask_arms(B2xGen* g)
{
    static const struct
    {
        uint8_t cmp;
        uint8_t sub;
        uint8_t blend;
    } kinds[6] = {
        { WF_VEC_CMPI8, WF_VEC_PSUBB, WF_VEC_BLENDB },   { WF_VEC_CMPU16, WF_VEC_PSUBW, WF_VEC_BLENDW }, { WF_VEC_CMPI32, WF_VEC_PSUBD, WF_VEC_BLENDD },
        { WF_VEC_CMPU64, WF_VEC_PSUBQ, WF_VEC_BLENDQ }, { WF_VEC_CMPF32, WF_VEC_PSUBD, WF_VEC_BLENDD }, { WF_VEC_CMPF64, WF_VEC_PSUBQ, WF_VEC_BLENDQ },
    };
    for (uint32_t i = 0u; i < 6u * 3u * 3u; i += 1u)
    {
        const uint32_t kind = i / 9u;
        const B2xWide* const t = &b2x_vecs[b2x_mask_vecs[i / 3u % 3u]];
        const uint32_t lanes = b2x_vec_bytes(t) / wf_ir_vec_lanes[kinds[kind].cmp];
        const uint32_t size = b2x_mask_size(lanes);
        const char* const type = b2x_masks[size];
        const char* const vector = t->tys[0];
        const uint32_t active = i % 3u; // the parameter's bits, no lane, or all but the last as in a last turn
        char name[48];
        static const char* const actives[3] = { "some", "none", "last" };
        g->isa = t->isa;
        b2x_mask_name(name, sizeof(name), "arms", wf_ir_vec_names[kinds[kind].cmp], t->name);
        snprintf(name + strlen(name), sizeof(name) - strlen(name), "_%s", actives[active]);
        g->most = 0u;
        // Of one lane "any" and "all" are the same.
        const char* const real = kinds[kind].cmp == WF_VEC_CMPF32 ? "f32" : kinds[kind].cmp == WF_VEC_CMPF64 ? "f64" : NULL;
        b2x_vec_open(g, active == 1u || (active == 2u && lanes == 2u) ? B2X_LOOP : B2X_ANY, name, t, real);
        const uint64_t every = UINT64_MAX >> (64u - lanes);
        b2x_put(g, "  %%40:%s = iconst 0x%llx\n", type, (unsigned long long)(active == 0u ? every : active == 1u ? 0u : every >> 1));
        if (active == 0u)
        {
            b2x_mask_active(g, real, lanes);
            b2x_put(g, "  %%41:%s = vec.bin mask.and %%52, %%40 imm 0\n", type);
        }
        const uint32_t a = active == 0u ? 41u : 40u;
        b2x_put(g, "  %%60:%s = vec.cmp %s %%50, %%51, %%%u imm 1\n  %%61:%s = vec.bin mask.andn %%60, %%%u imm 0\n", type, wf_ir_vec_names[kinds[kind].cmp], a, type, a);
        b2x_put(g, "  %%62:%s = vec.bin %s %%50, %%51 imm 0\n  %%63:%s = vec.bin pxor %%50, %%51 imm 0\n  %%64:%s = vec.ter %s %%25, %%62, %%60 imm 0\n  %%65:%s = vec.ter %s %%64, %%63, %%61 imm 0\n", vector,
                wf_ir_vec_names[kinds[kind].sub], vector, vector, wf_ir_vec_names[kinds[kind].blend], vector, wf_ir_vec_names[kinds[kind].blend]);
        b2x_wide_store(g, 65u, 0u);
        for (uint32_t k = 0u; k < 4u; k += 1u)
        {
            b2x_put(g, "  %%%u:i1 = vec.bin %s %%%u, %%%u imm 0\n  %%%u:i8 = zext %%%u\n", 80u + 2u * k, k % 2u == 0u ? "mask.any" : "mask.all", 60u + k / 2u, a, 81u + 2u * k, 80u + 2u * k);
            b2x_wide_store(g, 81u + 2u * k, 1u + k);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// Forty vectors and twenty masks that all live on, and operations on them whose results do too: a comparison under a mask has two vectors,
// two masks and nothing free. The operations take turns. The masks and each comparison's first vector change with the parameter.
static void b2x_gen_mask_crowded(B2xGen* g)
{
    enum
    {
        VECTORS = 100,
        MASKS = 200,
        RESULTS = 300,
        COUNT = 20,
        MADE = 28,
    };
    for (uint32_t i = 0u; i < 3u * 4u; i += 1u)
    {
        const B2xWide* const t = &b2x_vecs[b2x_mask_vecs[i / 4u]];
        const uint32_t lane = 1u << (i % 4u);
        const uint32_t size = b2x_mask_size(b2x_vec_bytes(t) / lane);
        const uint32_t kind = i % 4u;
        const char* const type = b2x_masks[size];
        const char* const vector = t->tys[0];
        char name[48];
        g->isa = t->isa;
        snprintf(name, sizeof(name), "crowded_masks_%s_%u", t->name, lane);
        g->most = 0u;
        // Of twenty masks for two lanes several are the same, which hides a mistake.
        b2x_wide_open(g, b2x_vec_bytes(t) / lane == 2u ? B2X_LOOP : B2X_FEW, name, "i64", "void");
        b2x_mask_active(g, NULL, b2x_vec_bytes(t) / lane);
        b2x_put(g, "  %%1:%s = vec.un splat.q %%53 imm 0\n", vector);
        for (uint32_t k = 0u; k < BUSTER_B2X_WIDE_VALUES; k += 1u)
        {
            b2x_wide_load(g, vector, VECTORS + k, k);
        }
        for (uint32_t k = 0u; k < COUNT; k += 1u)
        {
            b2x_wide_load(g, type, 500u + k, (k * 11u + 4u) % BUSTER_B2X_WIDE_SLOTS);
            b2x_put(g, "  %%%u:%s = vec.bin mask.xor %%%u, %%52 imm 0\n", MASKS + k, type, 500u + k);
        }
        for (uint32_t k = 0u; k < MADE; k += 1u)
        {
            const uint32_t v = VECTORS + (7u * k) % BUSTER_B2X_WIDE_VALUES;
            const uint32_t w = VECTORS + (11u * k + 5u) % BUSTER_B2X_WIDE_VALUES;
            const uint32_t m = MASKS + (3u * k) % COUNT;
            const uint32_t n = MASKS + (7u * k + 2u) % COUNT;
            if (k % 4u == 0u)
            {
                const uint32_t what = (k % 8u == 0u ? WF_VEC_CMPI8 : WF_VEC_CMPU8) + kind;
                b2x_put(g, "  %%%u:%s = vec.bin pxor %%%u, %%1 imm 0\n  %%%u:%s = vec.cmp %s %%%u, %%%u, %%%u imm %u\n", 600u + k, vector, v, RESULTS + k, type, wf_ir_vec_names[what], 600u + k, w, m,
                        b2x_mask_order(what, k / 4u));
            }
            else if (k % 4u == 1u)
            {
                b2x_put(g, "  %%%u:%s = vec.ter %s %%%u, %%%u, %%%u imm 0\n", RESULTS + k, vector, wf_ir_vec_names[WF_VEC_BLENDB + kind], v, w, m);
            }
            else if (k % 4u == 2u)
            {
                b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", RESULTS + k, type, wf_ir_vec_names[WF_VEC_KAND + k / 4u % 4u], m, n);
            }
            else if (k % 8u == 3u)
            {
                b2x_put(g, "  %%%u:%s = vec.un %s %%%u imm %u\n", RESULTS + k, type, k % 16u == 3u ? "mask.shl" : "mask.shr", n, 1u + k % 5u);
            }
            else
            {
                b2x_put(g, "  %%%u:%s = vec.un %s %%%u imm 0\n", RESULTS + k, vector, wf_ir_vec_names[WF_VEC_LANESB + kind], n);
            }
        }
        for (uint32_t k = 0u; k < MADE; k += 1u)
        {
            b2x_wide_store(g, RESULTS + k, k);
        }
        // What is left of @wide_out has room for the masks, and for a sum of the vectors.
        for (uint32_t k = 0u; k < COUNT; k += 1u)
        {
            b2x_wide_store(g, MASKS + k, MADE + k);
        }
        uint32_t sum = VECTORS;
        for (uint32_t k = 1u; k < BUSTER_B2X_WIDE_VALUES + MADE / 4u; k += 1u)
        {
            const uint32_t id = k < BUSTER_B2X_WIDE_VALUES ? VECTORS + k : 600u + 4u * (k - BUSTER_B2X_WIDE_VALUES);
            b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", 400u + k, vector, k % 2u == 0u ? "paddb" : "psubd", sum, id);
            sum = 400u + k;
        }
        b2x_wide_store(g, sum, MADE + COUNT);
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// Masks and vectors of 64 bytes across vpermi2b on 64 bytes, for which K-Emit writes zmm16 to zmm18 and k1 itself: a call to K-RA.
static void b2x_gen_mask_builtin(B2xGen* g)
{
    enum
    {
        MASKS = 100,
        LOADED = 200,
        VECTORS = 300,
        COUNT = 6,
    };
    g->isa = b2x_vecs[4].isa;
    b2x_wide_open(g, B2X_FEW, "masks_over_vpermi2b", "i64", "void");
    // Where the two sources, the index and the result are stands at %13.
    b2x_put(g, "  %%1:k64 = vec.un mask.from.int %%0 imm 0\n  %%10:ptr = symaddr @wide_in\n  %%11:ptr = symaddr @wide_out\n  %%12:i64 = iconst 64\n  %%13:ptr = alloca size 48 align 16\n  %%14:ptr = ptradd %%10, %%12\n"
               "  %%15:i64 = iconst 8\n  %%16:ptr = ptradd %%13, %%15\n  %%17:i64 = iconst 16\n  %%18:ptr = ptradd %%13, %%17\n  %%19:i64 = iconst 24\n  %%20:ptr = ptradd %%13, %%19\n"
               "  %%21:i64 = ptrtoint %%10\n  %%22:i64 = ptrtoint %%14\n  %%23:i64 = ptrtoint %%11\n"
               "  store %%13, %%21 align 8 alias 0\n  store %%16, %%22 align 8 alias 0\n  store %%18, %%21 align 8 alias 0\n  store %%20, %%23 align 8 alias 0\n");
    for (uint32_t k = 0u; k < COUNT; k += 1u)
    {
        b2x_wide_load(g, "k64", LOADED + k, 2u + k);
        b2x_wide_load(g, "v512", VECTORS + k, 10u + k);
        b2x_put(g, "  %%%u:k64 = vec.bin mask.xor %%%u, %%1 imm 0\n", MASKS + k, LOADED + k);
    }
    b2x_put(g, "  x86.sys vpermi2b %%13\n");
    for (uint32_t k = 0u; k < COUNT; k += 1u)
    {
        b2x_wide_store(g, MASKS + k, 1u + k);
        b2x_wide_store(g, VECTORS + k, 10u + k);
    }
    b2x_put(g, "  ret\n}\n");
    g->isa = NULL;
}

// b2x_gen_random_wide with masks beside the vectors: comparisons, blends, logic, sizes, tests that choose, a call, and a loop that carries
// three masks and two vectors and changes their places. Every value goes into the sums that are stored.
static void b2x_gen_random_mask(B2xGen* g, uint32_t n)
{
    enum
    {
        PHI = 4000,
        SUM = 6000,
        FLAG = 20000,
        OTHER = 30000,
    };
    const B2xWide* const t = &b2x_vecs[b2x_mask_vecs[n % 3u]];
    const uint32_t kind = n / 3u % 4u; // by the lanes' size
    const uint32_t size = b2x_mask_size(b2x_vec_bytes(t) >> kind);
    const char* const type = b2x_masks[size];
    const char* const other = b2x_masks[(size + 1u + n / 12u % 3u) & 3u];
    const char* const vector = t->tys[0];
    char name[32];
    snprintf(name, sizeof(name), "random_masks_%u", n);
    g->isa = t->isa;
    g->seed = (n + 1u) * UINT64_C(0xE7037ED1A0B428DB);
    b2x_wide_open(g, B2X_RANDOM, name, "i64, i64, i64, i64", "void");
    B2xPool pools[2] = { { .count = 0u }, { .count = 0u } }; // of vectors and of masks
    for (uint32_t k = 0u; k < 3u; k += 1u)
    {
        b2x_wide_load(g, vector, 50u + k, b2x_pick(g, BUSTER_B2X_WIDE_SLOTS));
        b2x_wide_load(g, type, 60u + k, b2x_pick(g, BUSTER_B2X_WIDE_SLOTS));
        b2x_keep(&pools[0], 50u + k);
        b2x_keep(&pools[1], 60u + k);
    }
    uint32_t next = 1000u;
    const uint32_t before = 16u + b2x_pick(g, 40u);
    const uint32_t inside = 3u + b2x_pick(g, 16u);
    B2xPool inner[2] = { pools[0], pools[1] };
    uint32_t last[2] = { 50u, 60u };
    for (uint32_t k = 0u; k < before + inside; k += 1u)
    {
        if (k == before)
        {
            b2x_put(g, "  %%5000:i64 = iconst 0\n  br bb1\nbb1:\n");
            for (uint32_t c = 0u; c < 5u; c += 1u)
            {
                // Masks 0 to 2 and vectors 3 and 4 move one place on, and the last of each comes in new.
                b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", PHI + c, c < 3u ? type : vector, b2x_any(g, &pools[c < 3u ? 1u : 0u]), c == 2u ? 5002u : c == 4u ? 5003u : PHI + c + 1u);
            }
            b2x_put(g, "  %%5001:i64 = phi2 %%5000, %%5005\n");
            inner[0] = pools[0];
            inner[1] = pools[1];
            for (uint32_t c = 0u; c < 5u; c += 1u)
            {
                b2x_keep(&inner[c < 3u ? 1u : 0u], PHI + c);
            }
        }
        B2xPool* const from = k < before ? pools : inner;
        const uint32_t a = b2x_any(g, &from[0]);
        const uint32_t b = b2x_any(g, &from[0]);
        const uint32_t m = b2x_any(g, &from[1]);
        const uint32_t o = b2x_any(g, &from[1]);
        const uint32_t dice = b2x_pick(g, 16u);
        bool mask = true;
        if (dice == 0u)
        {
            b2x_put(g, "  call @h_every(%%%u)\n  %%%u:%s = vec.un mask.not %%%u imm 0\n", b2x_pick(g, 4u), next, type, m);
        }
        else if (dice == 1u)
        {
            b2x_put(g, "  %%%u:%s = iconst 0x%llx\n", next, type, (unsigned long long)((b2x_pick(g, 1u << 16) * UINT64_C(0x1000100010001)) & (UINT64_MAX >> (64u - (8u << size)))));
        }
        else if (dice == 2u)
        {
            b2x_put(g, "  %%%u:i1 = vec.bin %s %%%u, %%%u imm 0\n  %%%u:%s = select %%%u, %%%u, %%%u\n", next + FLAG, b2x_pick(g, 2u) == 0u ? "mask.any" : "mask.all", m, o, next, type, next + FLAG, o, m);
        }
        else if (dice == 3u)
        {
            b2x_put(g, "  %%%u:%s = vec.un mask.size %%%u imm 0\n  %%%u:%s = vec.un mask.size %%%u imm 0\n", next + OTHER, other, m, next, type, next + OTHER);
        }
        else if (dice < 7u)
        {
            const uint32_t what = (b2x_pick(g, 2u) == 0u ? WF_VEC_CMPI8 : WF_VEC_CMPU8) + kind;
            b2x_put(g, "  %%%u:%s = vec.cmp %s %%%u, %%%u, %%%u imm %u\n", next, type, wf_ir_vec_names[what], a, b, m, b2x_pick(g, 8u));
        }
        else if (dice < 11u)
        {
            b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", next, type, wf_ir_vec_names[WF_VEC_KAND + b2x_pick(g, 4u)], m, o);
        }
        else if (dice == 11u)
        {
            b2x_put(g, "  %%%u:%s = vec.un %s %%%u imm %u\n", next, type, b2x_pick(g, 2u) == 0u ? "mask.shl" : "mask.shr", m, 1u + b2x_pick(g, 6u));
        }
        else
        {
            mask = false;
            if (dice == 12u)
            {
                b2x_put(g, "  %%%u:%s = vec.un %s %%%u imm 0\n", next, vector, wf_ir_vec_names[WF_VEC_LANESB + kind], m);
            }
            else if (dice == 13u)
            {
                b2x_put(g, "  %%%u:%s = vec.bin paddw %%%u, %%%u imm 0\n", next, vector, a, b);
            }
            else
            {
                b2x_put(g, "  %%%u:%s = vec.ter %s %%%u, %%%u, %%%u imm 0\n", next, vector, wf_ir_vec_names[WF_VEC_BLENDB + kind], a, b, m);
            }
        }
        b2x_keep(&from[mask ? 1u : 0u], next);
        last[mask ? 1u : 0u] = next;
        next += 1u;
    }
    b2x_put(g, "  %%5002:%s = vec.bin mask.xor %%%u, %%%u imm 0\n  %%5003:%s = vec.bin paddq %%%u, %%%u imm 0\n  %%5004:i64 = iconst 1\n  %%5005:i64 = add %%5001, %%5004\n  %%5006:i64 = iconst 4\n"
               "  %%5007:i1 = icmp ult %%5005, %%5006\n  cond_br %%5007, bb1, bb2\nbb2:\n", type, last[1], (uint32_t)PHI, vector, last[0], PHI + 3u);
    // Of the masks a sum too: each one's bits, turned by one place.
    uint32_t sums[2] = { 5003u, 5002u };
    for (uint32_t k = 0u; k < pools[0].count + pools[1].count; k += 1u)
    {
        const bool mask = k >= pools[0].count;
        const uint32_t id = mask ? pools[1].ids[k - pools[0].count] : pools[0].ids[k];
        const uint32_t row = SUM + 4u * k;
        if (mask)
        {
            b2x_put(g, "  %%%u:%s = vec.un mask.shl %%%u imm 1\n  %%%u:%s = vec.un mask.shr %%%u imm %u\n  %%%u:%s = vec.bin mask.or %%%u, %%%u imm 0\n  %%%u:%s = vec.bin mask.xor %%%u, %%%u imm 0\n", row, type, sums[1],
                    row + 1u, type, sums[1], (8u << size) - 1u, row + 2u, type, row, row + 1u, row + 3u, type, row + 2u, id);
            sums[1] = row + 3u;
        }
        else
        {
            b2x_put(g, "  %%%u:%s = vec.un psllqi %%%u imm 1\n  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", row, vector, sums[0], row + 1u, vector, k % 2u == 0u ? "paddb" : "psubd", row, id);
            sums[0] = row + 1u;
        }
    }
    b2x_wide_store(g, sums[0], 0u);
    b2x_wide_store(g, sums[1], 1u);
    b2x_put(g, "  ret\n}\n");
    g->isa = NULL;
}

// Whether the function at TEXT, up to END, can have masks where it has values of more than 16 bytes: it has some, AVX-512 is there, and they
// are only loaded, stored, chosen between and carried on, not a parameter, a result, an argument or an operation's.
static bool b2x_masks_fit(const char* text, const char* end)
{
    bool fits = true;
    bool wide = false;
    for (const char* line = text; line < end && fits;)
    {
        const char* const next = b2x_line_end(line, end);
        char row[512];
        const size_t len = (size_t)(next - line) < sizeof(row) - 1u ? (size_t)(next - line) : sizeof(row) - 1u;
        memcpy(row, line, len);
        row[len] = '\0';
        // A function's name has its vectors' type too.
        const char* const typed = line == text ? strchr(row, '(') : row;
        const bool has = typed != NULL && (strstr(typed, "v256") != NULL || strstr(typed, "v512") != NULL);
        const bool moves = strstr(row, "= load") != NULL || strstr(row, "= phi") != NULL || strstr(row, "= select") != NULL || strstr(row, "= undef") != NULL;
        fits = line == text ? !has && strstr(row, "x86-64-v4") != NULL : (!has || moves) && (strstr(row, "call") == NULL || strstr(row, "@h_touch(") != NULL);
        wide = wide || has;
        line = next;
    }
    return fits && wide;
}

// The twins of the cases from FIRST on, whose texts start at FROM, that can have masks: k16 for 32 bytes and k64 for 64.
static void b2x_gen_mask_twins(B2xGen* g, uint32_t first, size_t from, uint32_t last, size_t to)
{
    const char* const end = g->text + to;
    uint32_t c = first;
    for (const char* text = g->text + from; text < end && c < last && !g->failed;)
    {
        char head[96];
        const int head_len = snprintf(head, sizeof(head), "fn @%s(", g->cases[c].name);
        const bool mine = strncmp(text, head, (size_t)head_len) == 0;
        const bool wanted = g->beside_step != 0u && ((c * 0x9E3779B1u) >> 16) % g->beside_step == 0u;
        const char* after = text;
        for (bool inside = true; inside && after < end;)
        {
            inside = after[0] != '}' && strncmp(text, "fn @", 4u) == 0;
            after = b2x_line_end(after, end);
        }
        if (mine && wanted && b2x_masks_fit(text, after) && g->count < BUSTER_B2X_CASE_CAP)
        {
            B2xCase* const twin = &g->cases[g->count];
            const int named = snprintf(twin->name, sizeof(twin->name), "%s_masks", g->cases[c].name);
            uint32_t loads = 0u;
            for (const char* line = text; line < after; line = b2x_line_end(line, after))
            {
                const B2xRow row = b2x_row(line, (size_t)(b2x_line_end(line, after) - line));
                loads += row.source ? 1u : 0u;
            }
            g->failed = g->failed || named < 0 || (size_t)named >= sizeof(twin->name);
            // With more masks than registers a move can leave in a slot what a later one leaves there again.
            twin->inputs = loads > 6u ? (uint8_t)B2X_LOOP : g->cases[c].inputs;
            twin->most = g->cases[c].most;
            g->count += 1u;
            b2x_put(g, "fn @%s(", twin->name);
            for (const char* p = text + head_len; p < after; p += 1)
            {
                const bool half = strncmp(p, "v256", 4u) == 0;
                const bool whole = strncmp(p, "v512", 4u) == 0;
                if (half || whole)
                {
                    b2x_put(g, half ? "k16" : "k64");
                    p += 3;
                }
                else
                {
                    b2x_char(g, *p);
                }
            }
        }
        c += mine ? 1u : 0u;
        text = after;
    }
}

#define BUSTER_B2X_RANDOM_MASKS 120u

static void b2x_gen_masks(B2xGen* g)
{
    b2x_gen_mask_callee(g);
    b2x_gen_mask_compares(g);
    b2x_gen_mask_blends(g);
    b2x_gen_mask_logic(g);
    b2x_gen_mask_tests(g);
    b2x_gen_mask_arms(g);
    b2x_gen_mask_crowded(g);
    b2x_gen_mask_builtin(g);
    for (uint32_t n = 0u; n < BUSTER_B2X_RANDOM_MASKS; n += g->beside_step > 1u ? g->beside_step : 1u)
    {
        b2x_gen_random_mask(g, n);
    }
    g->most = 0u;
}
