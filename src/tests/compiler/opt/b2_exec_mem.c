// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Memory under a mask for wf_opt_b2_test --exec (#6125), for x86-64-v4 and what compress and expand of small lanes need beside it: loads,
// stores, gathers and scatters through every form of address; all of them, compress and expand with operands that live on or die, are the
// same, constants, in slots or in a loop; accesses whose other lanes are on pages that aren't there; more of all values than registers; a
// scatter's two rows where K-Match goes from 64 rows to the next; accesses between a call that returns an aggregate and the store of it; and
// random ones among scalar loads and stores of the same bytes.
//
// Every access is in @buf, whose bytes are compared after each run, or in an object of the frame that is copied to @wide_out. The lanes that
// a mask leaves out have indexes that lead nowhere, unless a function says something else.
// tests/compiler/opt/b2_exec_cases.c includes this file.
#pragma once

// An operation at one of its three sizes.
typedef struct B2xAccess B2xAccess;
struct B2xAccess
{
    uint32_t what;
    uint32_t lane;       // bytes of an element
    uint32_t index_lane; // of an index, 0 without them
    uint32_t lanes;
    const char* data; // the vector that is loaded or stored
    const char* index;
    const char* mask;
    const char* isa;
};

static const char* b2x_vec_type(uint32_t bytes)
{
    return bytes <= 16u ? "v128" : bytes == 32u ? "v256" : "v512";
}

// Operation WHAT at size N: the vector with the longer elements has 16 << N bytes, and its lanes are the ones that count.
static B2xAccess b2x_access(uint32_t what, uint32_t n)
{
    const uint8_t shape = wf_ir_vec_shapes[what];
    const bool indexed = shape == WF_VEC_SHAPE_GATHER || shape == WF_VEC_SHAPE_SCATTER;
    const bool small = shape == WF_VEC_SHAPE_PACK && wf_ir_vec_lanes[what] < 4u;
    B2xAccess a = { .what = what, .lane = wf_ir_vec_lanes[what], .index_lane = indexed ? wf_ir_vec_index_lane(what) : 0u };
    a.lanes = (16u << n) / (a.index_lane > a.lane ? a.index_lane : a.lane);
    a.data = b2x_vec_type(a.lanes * a.lane);
    a.index = b2x_vec_type(a.lanes * a.index_lane);
    a.mask = b2x_masks[b2x_mask_size(a.lanes)];
    a.isa = small ? ", isa=0x47fffff" : ", x86-64-v4"; // the first has AVX512-VBMI2 too
    return a;
}

static bool b2x_loads(const B2xAccess* a)
{
    const uint8_t shape = wf_ir_vec_shapes[a->what];
    return shape != WF_VEC_SHAPE_STORE && shape != WF_VEC_SHAPE_SCATTER;
}

// A's row or two rows, or compress's or expand's: from or to base BASE by INDEX, times 1 << SCALE, with DATA for what goes in and RESULT for
// what comes out.
static void b2x_put_access(B2xGen* g, const B2xAccess* a, uint32_t result, uint32_t base, uint32_t index, uint32_t data, uint32_t mask, uint32_t scale)
{
    const char* const op = wf_ir_vec_names[a->what];
    switch (wf_ir_vec_shapes[a->what])
    {
        case WF_VEC_SHAPE_LOAD: b2x_put(g, "  %%%u:%s = vec.load %s %%%u, %%%u imm 0\n", result, a->data, op, base, mask); break;
        case WF_VEC_SHAPE_STORE: b2x_put(g, "  vec.store %s %%%u, %%%u, %%%u imm 0\n", op, base, data, mask); break;
        case WF_VEC_SHAPE_GATHER: b2x_put(g, "  %%%u:%s = vec.gather %s %%%u, %%%u, %%%u imm %u\n", result, a->data, op, base, index, mask, scale); break;
        case WF_VEC_SHAPE_SCATTER: b2x_put(g, "  vec.mask %%%u\n  vec.scatter %s %%%u, %%%u, %%%u imm %u\n", mask, op, base, index, data, scale); break;
        default: b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", result, a->data, op, data, mask); break;
    }
}

// Makes mask ID, of LANES lanes, of FROM, an i64: every value of that gives another one.
static void b2x_mem_mask(B2xGen* g, uint32_t id, uint32_t from, uint32_t lanes)
{
    const uint32_t t = b2x_temps(g, 7u);
    const uint32_t size = b2x_mask_size(lanes);
    b2x_put(g, "  %%%u:i64 = iconst 0x9e3779b97f4a7c15\n  %%%u:i64 = add %%%u, %%%u\n  %%%u:i64 = mul %%%u, %%%u\n  %%%u:i64 = iconst 29\n  %%%u:i64 = lshr %%%u, %%%u\n  %%%u:i64 = xor %%%u, %%%u\n", t, t + 1u, from, t,
            t + 2u, t + 1u, t, t + 3u, t + 4u, t + 2u, t + 3u, t + 5u, t + 2u, t + 4u);
    if (size != 3u)
    {
        b2x_put(g, "  %%%u:i%u = trunc %%%u\n", t + 6u, 8u << size, t + 5u);
    }
    b2x_put(g, "  %%%u:%s = vec.un mask.from.int %%%u imm 0\n", id, b2x_masks[size], size != 3u ? t + 6u : t + 5u);
}

// Makes vector ID, a TYPE, of FROM, an i64, and of slot SLOT of @wide_in: every lane has other bits.
static void b2x_mem_vector(B2xGen* g, const char* type, uint32_t id, uint32_t from, uint32_t slot)
{
    const uint32_t t = b2x_temps(g, 2u);
    b2x_wide_load(g, type, t, slot);
    b2x_put(g, "  %%%u:%s = vec.un splat.q %%%u imm 0\n  %%%u:%s = vec.bin pxor %%%u, %%%u imm 0\n", t + 1u, type, from, id, type, t, t + 1u);
}

// Makes vector ID of A's indexes, from the highest four bits of FROM's lanes: from -8 to 7, or if they start at 0, to 15.
static void b2x_mem_near(B2xGen* g, const B2xAccess* a, uint32_t id, uint32_t from, bool start)
{
    const uint32_t t = b2x_temps(g, 2u);
    const bool narrow = a->index_lane == 4u;
    b2x_put(g, "  %%%u:%s = vec.un %s %%%u imm %u\n", start ? id : t, a->index, narrow ? "psrldi" : "psrlqi", from, narrow ? 28u : 60u);
    if (!start)
    {
        const uint64_t eights = narrow ? UINT64_C(0x0000000800000008) : 8u;
        b2x_put(g, "  %%%u:%s = fconst 0x%llx 0x%llx\n  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", t + 1u, a->index, (unsigned long long)eights, (unsigned long long)eights, id, a->index, narrow ? "psubd" : "psubq", t, t + 1u);
    }
}

// The same of parameter FROM and slot SLOT of @wide_in, where MASK has a lane. In the others they lead nowhere.
static void b2x_mem_index(B2xGen* g, const B2xAccess* a, uint32_t id, uint32_t from, uint32_t slot, uint32_t mask, bool start)
{
    const uint32_t t = b2x_temps(g, 3u);
    b2x_mem_vector(g, a->index, t, from, slot);
    b2x_mem_near(g, a, t + 1u, t, start);
    b2x_put(g, "  %%%u:%s = fconst 0x8000000356789abc 0x7ffffffe49876543\n  %%%u:%s = vec.ter %s %%%u, %%%u, %%%u imm 0\n", t + 2u, a->index, id, a->index,
            wf_ir_vec_names[a->index_lane == 4u ? WF_VEC_BLENDD : WF_VEC_BLENDQ], t + 2u, t + 1u, mask);
}

// Rows that make address %90 of %0, which is 120 to 136 bytes into @buf, and of %1, from -4 to 4. From there 64 bytes before and behind are
// of the same object, or if it is one's start, 128 behind.
typedef struct B2xPlace B2xPlace;
struct B2xPlace
{
    const char* name;
    const char* rows;
    bool start;
    bool frame; // the object is %83, which has 320 bytes
    bool again; // the address is needed again, so it can't be in the access alone
    bool saves; // the parameters live over a call, in registers that the function saves between rbp and the object
};

#define BUSTER_B2X_FRAME "  %82:ptr = alloca size 8 align 8\n  %83:ptr = alloca size 320 align 16\n  %80:ptr = symaddr @buf\n  %81:i64 = iconst 320\n  memcpy %83, %80, %81\n  %84:i64 = iconst 8\n  memcpy %82, %80, %84\n"

static const B2xPlace b2x_places[] = {
    { "value", "  %79:i64 = ptrtoint %0\n  %90:ptr = inttoptr %79\n", false, false, false, false },
    { "base", "  %80:i64 = iconst 0\n  %90:ptr = ptradd %0, %80\n", false, false, false, false },
    { "disp", "  %80:i64 = iconst 16\n  %90:ptr = ptradd %0, %80\n", false, false, false, false },
    { "neg", "  %80:i64 = iconst 0xfffffffffffffff0\n  %90:ptr = ptradd %0, %80\n", false, false, false, false },
    { "far", "  %80:i64 = iconst 0x100000010\n  %81:ptr = ptradd %0, %80\n  %82:i64 = iconst 0xffffffff00000000\n  %90:ptr = ptradd %81, %82\n", false, false, false, false },
    { "again", "  %80:i64 = iconst 16\n  %90:ptr = ptradd %0, %80\n", false, false, true, false },
    { "block", "  %80:i64 = iconst 16\n  %90:ptr = ptradd %0, %80\n  br bb1\nbb1:\n", false, false, false, false },
    { "index", "  %90:ptr = ptradd %0, %1\n", false, false, false, false },
    { "index2", "  %80:i64 = iconst 1\n  %81:i64 = shl %1, %80\n  %90:ptr = ptradd %0, %81\n", false, false, false, false },
    { "index4", "  %80:i64 = iconst 2\n  %81:i64 = shl %1, %80\n  %90:ptr = ptradd %0, %81\n", false, false, false, false },
    { "index8", "  %80:i64 = iconst 3\n  %81:i64 = shl %1, %80\n  %90:ptr = ptradd %0, %81\n", false, false, false, false },
    { "index_disp", "  %82:ptr = ptradd %0, %1\n  %83:i64 = iconst 8\n  %90:ptr = ptradd %82, %83\n", false, false, false, false },
    { "index8_disp", "  %80:i64 = iconst 3\n  %81:i64 = shl %1, %80\n  %82:ptr = ptradd %0, %81\n  %83:i64 = iconst 24\n  %90:ptr = ptradd %82, %83\n", false, false, false, false },
    { "index_block", "  %82:ptr = ptradd %0, %1\n  br bb1\nbb1:\n  %83:i64 = iconst 8\n  %90:ptr = ptradd %82, %83\n", false, false, false, false },
    { "global", "  %90:ptr = symaddr @buf\n", true, false, false, false },
    { "global_disp", "  %80:ptr = symaddr @buf\n  %81:i64 = iconst 128\n  %90:ptr = ptradd %80, %81\n", false, false, false, false },
    { "global_index", "  %80:ptr = symaddr @buf\n  %81:i64 = iconst 31\n  %82:i64 = and %1, %81\n  %90:ptr = ptradd %80, %82\n", true, false, false, false },
    { "global_again", "  %80:ptr = symaddr @buf\n  %81:i64 = iconst 128\n  %90:ptr = ptradd %80, %81\n", false, false, true, false },
    { "global_block", "  %80:ptr = symaddr @buf\n  %81:i64 = iconst 128\n  %90:ptr = ptradd %80, %81\n  br bb1\nbb1:\n", false, false, false, false },
    { "index_again", "  %82:ptr = ptradd %0, %1\n  %83:i64 = iconst 8\n  %90:ptr = ptradd %82, %83\n", false, false, true, false },
    { "frame", BUSTER_B2X_FRAME "  %90:ptr = bitcast %83\n", true, true, false, false },
    { "frame_disp", BUSTER_B2X_FRAME "  %85:i64 = iconst 72\n  %90:ptr = ptradd %83, %85\n", false, true, false, false },
    { "frame_index", BUSTER_B2X_FRAME "  %85:i64 = iconst 31\n  %86:i64 = and %1, %85\n  %87:i64 = iconst 72\n  %88:ptr = ptradd %83, %87\n  %90:ptr = ptradd %88, %86\n", false, true, false, false },
    { "frame_saved", BUSTER_B2X_FRAME "  call @h_every(%1)\n  %85:i64 = iconst 72\n  %90:ptr = ptradd %83, %85\n", false, true, false, true },
};

// Loads, stores, gathers and scatters with each form of address, the sizes in turn.
static void b2x_gen_mem_places(B2xGen* g)
{
    for (uint32_t i = 0u; i < 16u * BUSTER_B2X_COUNT(b2x_places); i += 1u)
    {
        const uint32_t k = i % BUSTER_B2X_COUNT(b2x_places);
        const B2xPlace* const p = &b2x_places[k];
        const uint32_t o = i / BUSTER_B2X_COUNT(b2x_places);
        const B2xAccess a = b2x_access(WF_VEC_LOADB + o, (k + o) % 3u);
        char name[48];
        char tail[32];
        snprintf(tail, sizeof(tail), "%u_at_%s", a.lanes, p->name);
        snprintf(name, sizeof(name), "%s_%s", wf_ir_vec_names[a.what], tail);
        name[strcspn(name, ".")] = '_';
        g->isa = a.isa;
        g->most = 100u;
        b2x_wide_open(g, B2X_INDEX, name, "ptr, i64, i64", "void");
        b2x_mem_mask(g, 52u, 2u, a.lanes);
        b2x_mem_vector(g, a.data, 50u, 2u, k);
        if (a.index_lane != 0u)
        {
            b2x_mem_index(g, &a, 55u, 2u, k + 20u, 52u, p->start);
            b2x_wide_store(g, 55u, 1u);
        }
        b2x_put(g, "%s", p->rows);
        b2x_put_access(g, &a, 60u, 90u, 55u, 50u, 52u, i % 4u);
        if (b2x_loads(&a))
        {
            b2x_wide_store(g, 60u, 0u);
        }
        if (p->again)
        {
            b2x_wide_store(g, 90u, 2u);
        }
        for (uint32_t v = 0u; v < 3u && p->saves; v += 1u)
        {
            b2x_wide_store(g, v, 3u + v);
        }
        if (p->frame)
        {
            b2x_put(g, "  %%91:ptr = symaddr @wide_out\n  %%92:i64 = iconst 512\n  %%93:ptr = ptradd %%91, %%92\n  memcpy %%93, %%83, %%81\n");
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->most = 0u;
    g->isa = NULL;
}

enum B2xMemForm
{
    B2X_MEM_LIVE,     // all operands live on
    B2X_MEM_DIES,     // none does
    B2X_MEM_SAME,     // another access follows with the same ones, or an expand that undoes a compress
    B2X_MEM_CONSTANT, // the index and what is stored are constants
    B2X_MEM_SLOTS,    // all come from slots, and the result goes to one
    B2X_MEM_SOME,     // the mask is a constant with some bits
    B2X_MEM_EVERY,    // or with all of them, which is every lane
    B2X_MEM_LOOP,     // what one turn loads, or packs, goes into the next one's operands
    B2X_MEM_FORMS,
};
static const char* const b2x_mem_forms[B2X_MEM_FORMS] = { "live", "dies", "same", "constant", "slots", "some", "every", "loop" };

// Constant ID with eight bytes of WORDS for each eight of TYPE.
static void b2x_mem_words(B2xGen* g, const char* type, uint32_t id, const uint64_t* words)
{
    b2x_put(g, "  %%%u:%s = fconst", id, type);
    for (uint32_t k = 0u; k < (type[1] == '1' ? 2u : type[1] == '2' ? 4u : 8u); k += 1u)
    {
        b2x_put(g, " 0x%llx", (unsigned long long)words[k]);
    }
    b2x_put(g, "\n");
}

// A in a loop of three turns, whose result goes into the next turn's index if that is of the same type, into what the next turn packs or
// stores, or by a comparison into its mask.
static void b2x_mem_loop(B2xGen* g, const B2xAccess* a, uint32_t scale)
{
    const uint8_t shape = wf_ir_vec_shapes[a->what];
    const bool stores = shape == WF_VEC_SHAPE_STORE || shape == WF_VEC_SHAPE_SCATTER;
    const bool index = shape == WF_VEC_SHAPE_GATHER && a->index_lane == a->lane;
    const bool mask = !stores && !index && shape != WF_VEC_SHAPE_PACK;
    const char* const type = mask ? a->mask : a->data;
    b2x_put(g, "  %%30:i64 = iconst 0\n  %%31:i64 = iconst 1\n  %%32:i64 = iconst 3\n  br bb1\nbb1:\n  %%70:i64 = phi2 %%30, %%71\n  %%72:%s = phi2 %%%u, %%61\n", type, mask ? 52u : index ? 55u : 50u);
    b2x_put_access(g, a, 60u, 0u, index ? 72u : 55u, index ? 50u : 72u, mask ? 72u : 52u, scale);
    if (index)
    {
        b2x_mem_near(g, a, 61u, 60u, false);
    }
    else if (mask)
    {
        b2x_put(g, "  %%61:%s = vec.cmp %s %%60, %%50, %%52 imm 6\n", a->mask, wf_ir_vec_names[WF_VEC_CMPU8 + (uint32_t)__builtin_ctz(a->lane)]);
    }
    else
    {
        if (stores)
        {
            b2x_put(g, "  %%60:%s = load %%0 align 1 alias 0\n", a->data);
        }
        b2x_put(g, "  %%61:%s = vec.bin paddw %%60, %%72 imm 0\n", a->data);
    }
    b2x_put(g, "  %%71:i64 = add %%70, %%31\n  %%73:i1 = icmp ult %%71, %%32\n  cond_br %%73, bb1, bb2\nbb2:\n");
    b2x_wide_store(g, 61u, 1u);
}

// Every operation at every size with each form of operands.
static void b2x_gen_mem_operands(B2xGen* g)
{
    static const uint64_t indexes[2][8] = {
        { UINT64_C(0xFFFFFFFB00000003), UINT64_C(0x00000007FFFFFFFE), UINT64_C(0xFFFFFFF900000000), UINT64_C(0x00000005FFFFFFFC), UINT64_C(0xFFFFFFFF00000001), UINT64_C(0x00000004FFFFFFF8), UINT64_C(0xFFFFFFFD00000006),
          UINT64_C(0x00000002FFFFFFFA) },
        { UINT64_C(0xFFFFFFFFFFFFFFFA), 5u, UINT64_C(0xFFFFFFFFFFFFFFFE), 7u, 0u, UINT64_C(0xFFFFFFFFFFFFFFF9), 2u, UINT64_C(0xFFFFFFFFFFFFFFFC) },
    };
    static const uint64_t stored[8] = {
        UINT64_C(0x0F1E2D3C4B5A6978), UINT64_C(0x8796A5B4C3D2E1F0), UINT64_C(0x1032547698BADCFE), UINT64_C(0xEFCDAB8967452301), UINT64_C(0x13579BDF02468ACE), UINT64_C(0xECA86420FDB97531), UINT64_C(0x5AA5C33C6996F00F),
        UINT64_C(0xA55A3CC396690FF0),
    };
    for (uint32_t i = 0u; i < 24u * 3u * B2X_MEM_FORMS; i += 1u)
    {
        const uint32_t form = i % B2X_MEM_FORMS;
        const uint32_t n = i / B2X_MEM_FORMS % 3u;
        const uint32_t o = i / (3u * B2X_MEM_FORMS);
        const B2xAccess a = b2x_access(WF_VEC_COMPRESSB + o, n);
        const uint8_t shape = wf_ir_vec_shapes[a.what];
        const bool packs = shape == WF_VEC_SHAPE_PACK;
        const bool loads = b2x_loads(&a);
        const uint32_t scale = (o + n + form) % 4u;
        const bool known = form == B2X_MEM_SOME || form == B2X_MEM_EVERY;
        char name[48];
        char tail[24];
        if (form == B2X_MEM_CONSTANT && (packs || shape == WF_VEC_SHAPE_LOAD))
        {
            continue; // a load has only a mask, and the others' vector is as good as any
        }
        g->isa = a.isa;
        snprintf(tail, sizeof(tail), "%u_%s", a.lanes, b2x_mem_forms[form]);
        snprintf(name, sizeof(name), "%s_%s", wf_ir_vec_names[a.what], tail);
        name[strcspn(name, ".")] = '_';
        // With few lanes it takes many inputs to have each mask, and a mistake in a loop's operands or before the same access can hide.
        g->most = a.lanes <= 4u && !known ? 96u : 0u;
        b2x_wide_open(g, form == B2X_MEM_SAME || form == B2X_MEM_LOOP ? B2X_LOOP : a.lanes <= 4u && !known ? B2X_ANY : B2X_FEW, name, "ptr, i64, i64", "void");
        if (known)
        {
            b2x_put(g, "  %%52:%s = iconst 0x%llx\n", a.mask, (unsigned long long)((form == B2X_MEM_SOME ? UINT64_C(0xD6D6D6D6D6D6D6D6) : UINT64_MAX) & (UINT64_MAX >> (64u - a.lanes))));
        }
        else
        {
            b2x_mem_mask(g, 52u, 1u, a.lanes);
        }
        if (form == B2X_MEM_CONSTANT)
        {
            b2x_mem_words(g, a.data, 50u, stored);
            if (a.index_lane != 0u)
            {
                b2x_mem_words(g, a.index, 55u, indexes[a.index_lane == 4u ? 0u : 1u]);
            }
        }
        else
        {
            b2x_mem_vector(g, a.data, 50u, 2u, n);
            if (a.index_lane != 0u && form == B2X_MEM_EVERY)
            {
                b2x_mem_vector(g, a.index, 56u, 2u, 10u + n);
                b2x_mem_near(g, &a, 55u, 56u, false);
            }
            else if (a.index_lane != 0u)
            {
                b2x_mem_index(g, &a, 55u, 2u, 10u + n, 52u, false);
            }
        }
        const uint32_t places[4] = { 0u, 52u, 50u, 55u };
        const uint32_t used = a.index_lane != 0u ? 4u : 3u;
        const bool dies = form == B2X_MEM_DIES || form == B2X_MEM_EVERY;
        for (uint32_t k = 0u; k < used && dies; k += 1u)
        {
            b2x_wide_store(g, places[k], 8u + k);
        }
        if (form == B2X_MEM_LOOP)
        {
            b2x_mem_loop(g, &a, scale);
        }
        else
        {
            if (form == B2X_MEM_SLOTS)
            {
                b2x_mask_away(g);
            }
            b2x_put_access(g, &a, 60u, 0u, 55u, 50u, 52u, scale);
            if (form == B2X_MEM_SLOTS)
            {
                b2x_mask_away(g);
            }
        }
        if (form == B2X_MEM_SAME)
        {
            const bool undoes = packs && a.what < WF_VEC_EXPANDB;
            const B2xAccess back = b2x_access(undoes ? a.what + (WF_VEC_EXPANDB - WF_VEC_COMPRESSB) : a.what, n);
            b2x_put(g, "  %%40:i64 = iconst 24\n  %%41:ptr = ptradd %%0, %%40\n");
            b2x_put_access(g, &back, 62u, 41u, 55u, undoes ? 60u : 50u, 52u, scale);
            if (loads)
            {
                b2x_wide_store(g, 62u, 2u);
            }
        }
        if (loads)
        {
            b2x_wide_store(g, 60u, 0u);
        }
        if (form == B2X_MEM_EVERY)
        {
            // A load or a store does without the constant, and this doesn't.
            b2x_mem_mask(g, 63u, 1u, a.lanes);
            b2x_put(g, "  %%64:%s = vec.bin mask.xor %%63, %%52 imm 0\n", a.mask);
            b2x_wide_store(g, 64u, 3u);
        }
        for (uint32_t k = 0u; k < used && !dies; k += 1u)
        {
            b2x_wide_store(g, places[k], 8u + k);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->most = 0u;
    g->isa = NULL;
}

// Address ID, AT bytes from global NAME's start.
static void b2x_mem_global(B2xGen* g, uint32_t id, const char* name, int32_t at)
{
    const uint32_t t = b2x_temps(g, 2u);
    b2x_put(g, "  %%%u:ptr = symaddr @%s\n  %%%u:i64 = iconst 0x%llx\n  %%%u:ptr = ptradd %%%u, %%%u\n", t, name, t + 1u, (unsigned long long)(uint64_t)(int64_t)at, id, t, t + 1u);
}

// Mask ID, with those of FROM's lanes that ONLY has too.
static void b2x_mem_only(B2xGen* g, const B2xAccess* a, uint32_t id, uint32_t from, uint64_t only)
{
    const uint32_t t = b2x_temps(g, 1u);
    b2x_put(g, "  %%%u:%s = iconst 0x%llx\n  %%%u:%s = vec.bin mask.and %%%u, %%%u imm 0\n", t, a->mask, (unsigned long long)only, id, a->mask, from, t);
}

#define BUSTER_B2X_EDGE 192 // the bytes of @edge, whose last one is its page's

// Nine accesses whose other lanes are on a page that isn't there: the first lane alone and all but the last one at a page's end, the last ones
// at a page's start, and none at all on that page, across its start and at NULL. A gather's or a scatter's lanes reach the end or the start
// from wherever they are, and one has only its last lane.
static void b2x_gen_mem_ends(B2xGen* g)
{
    for (uint32_t i = 0u; i < 16u * 3u; i += 1u)
    {
        const B2xAccess a = b2x_access(WF_VEC_LOADB + i / 3u, i % 3u);
        const bool indexed = a.index_lane != 0u;
        const uint32_t scale = i % 4u;
        const uint64_t every = UINT64_MAX >> (64u - a.lanes);
        const uint32_t half = a.lanes / 2u;
        char name[48];
        char tail[16];
        snprintf(tail, sizeof(tail), "%u_ends", a.lanes);
        snprintf(name, sizeof(name), "%s_%s", wf_ir_vec_names[a.what], tail);
        name[strcspn(name, ".")] = '_';
        g->isa = a.isa;
        g->most = 48u;
        b2x_wide_open(g, B2X_ANY, name, "i64, i64", "void");
        b2x_mem_mask(g, 52u, 0u, a.lanes);
        b2x_mem_vector(g, a.data, 50u, 1u, i % 9u);
        if (indexed)
        {
            // The highest index reaches the last byte, and the lowest one the first.
            b2x_mem_index(g, &a, 55u, 1u, 3u + i % 5u, 52u, false);
            b2x_mem_index(g, &a, 56u, 1u, 9u + i % 5u, 52u, true);
            b2x_wide_store(g, 55u, 9u);
            b2x_wide_store(g, 56u, 10u);
            b2x_mem_global(g, 90u, "edge", BUSTER_B2X_EDGE - (int32_t)a.lane - (int32_t)(7u << scale));
            b2x_mem_global(g, 91u, "buf", 0);
            b2x_mem_global(g, 92u, "mid", 100);
            b2x_mem_only(g, &a, 53u, 52u, UINT64_C(1) << (a.lanes - 1u));
            b2x_put_access(g, &a, 60u, 90u, 55u, 50u, 52u, scale);
            b2x_put_access(g, &a, 61u, 91u, 56u, 50u, 52u, scale);
            b2x_put_access(g, &a, 62u, 92u, 55u, 50u, 53u, scale);
        }
        else
        {
            b2x_mem_only(g, &a, 53u, 52u, 1u);
            b2x_mem_only(g, &a, 54u, 52u, every >> 1);
            b2x_mem_only(g, &a, 56u, 52u, every & ~(every >> half));
            b2x_mem_global(g, 90u, "edge", BUSTER_B2X_EDGE - (int32_t)a.lane);
            b2x_mem_global(g, 91u, "edge", BUSTER_B2X_EDGE - (int32_t)(a.lane * (a.lanes - 1u)));
            b2x_mem_global(g, 92u, "buf", -(int32_t)(a.lane * (a.lanes - half)));
            b2x_put_access(g, &a, 60u, 90u, 0u, 50u, 53u, 0u);
            // The next one stores there too, something else.
            b2x_mem_global(g, 96u, "edge", BUSTER_B2X_EDGE - 8);
            b2x_put(g, "  %%97:i64 = load %%96 align 1 alias 0\n");
            b2x_wide_store(g, 97u, 11u);
            b2x_mem_vector(g, a.data, 51u, 1u, 20u + i % 9u);
            b2x_put_access(g, &a, 61u, 91u, 0u, 51u, 54u, 0u);
            b2x_put_access(g, &a, 62u, 92u, 0u, 50u, 56u, 0u);
        }
        // Empty by what the function computes, and as a constant.
        b2x_put(g, "  %%57:%s = vec.bin mask.andn %%52, %%52 imm 0\n  %%58:%s = iconst 0\n  %%59:i64 = iconst 0\n  %%95:ptr = inttoptr %%59\n", a.mask, a.mask);
        b2x_mem_global(g, 93u, "edge", BUSTER_B2X_EDGE);
        b2x_mem_global(g, 94u, "edge", BUSTER_B2X_EDGE - 1);
        for (uint32_t k = 0u; k < 6u; k += 1u)
        {
            b2x_put_access(g, &a, 63u + k, 93u + k % 3u, 55u, 50u, k % 2u == 0u ? 57u : 58u, scale);
        }
        for (uint32_t k = 0u; k < 9u && b2x_loads(&a); k += 1u)
        {
            b2x_wide_store(g, 60u + k, k);
        }
        b2x_put(g, "  ret\n}\n");
    }
    g->most = 0u;
    g->isa = NULL;
}

// A load or store of A's data and mask, with lanes of the same size.
static B2xAccess b2x_mem_plain(const B2xAccess* a, bool loads)
{
    B2xAccess plain = *a;
    plain.what = (loads ? WF_VEC_LOADB : WF_VEC_STOREB) + (uint32_t)__builtin_ctz(a->lane);
    plain.index_lane = 0u;
    return plain;
}

// More vectors, indexes and masks than registers, all of which live on: gathers, two scatters and a store by one mask, loads, and compress and
// expand. In the end sixteen gathers, each with the last use of its index, whose register it can't have.
static void b2x_gen_mem_crowded(B2xGen* g)
{
    enum
    {
        DATA = 100,
        INDEXES = 200,
        MASKS = 300,
        RESULTS = 400,
        BASES = 500,
        SUMS = 600,
        COUNT = 16,
        MADE = 24,
    };
    for (uint32_t i = 0u; i < 4u * 3u; i += 1u)
    {
        const B2xAccess gather = b2x_access(WF_VEC_GATHERDD + i / 3u, i % 3u);
        const B2xAccess scatter = b2x_access(WF_VEC_SCATTERDD + i / 3u, i % 3u);
        const B2xAccess load = b2x_mem_plain(&gather, true);
        const B2xAccess store = b2x_mem_plain(&gather, false);
        const uint32_t pack = (uint32_t)__builtin_ctz(gather.lane);
        char name[48];
        snprintf(name, sizeof(name), "crowded_mem_%s_%u", wf_ir_vec_names[gather.what] + 7, gather.lanes);
        g->isa = gather.isa;
        g->most = 0u;
        // Of so many masks for two lanes several are the same, which hides a mistake.
        b2x_wide_open(g, gather.lanes <= 4u ? B2X_LOOP : B2X_FEW, name, "ptr, i64", "void");
        b2x_mem_mask(g, 52u, 1u, gather.lanes);
        b2x_put(g, "  %%2:%s = vec.un splat.q %%1 imm 0\n", gather.data);
        for (uint32_t k = 0u; k < COUNT; k += 1u)
        {
            const uint32_t t = b2x_temps(g, 3u);
            b2x_wide_load(g, gather.data, t, k);
            b2x_put(g, "  %%%u:%s = vec.bin pxor %%%u, %%2 imm 0\n", DATA + k, gather.data, t);
            b2x_mem_vector(g, gather.index, t + 1u, 1u, 16u + k);
            b2x_mem_near(g, &gather, INDEXES + k, t + 1u, false);
            b2x_wide_load(g, gather.mask, t + 2u, (k * 11u + 4u) % BUSTER_B2X_WIDE_SLOTS);
            b2x_put(g, "  %%%u:%s = vec.bin mask.xor %%%u, %%52 imm 0\n", MASKS + k, gather.mask, t + 2u);
        }
        uint32_t slot = 0u;
        for (uint32_t k = 0u; k < MADE + COUNT; k += 1u)
        {
            const uint32_t kind = k < MADE ? k % 6u : 0u;
            // The second scatter and the store have the first one's mask.
            const uint32_t m = MASKS + 3u * (kind == 2u ? k - 1u : kind == 3u ? k - 2u : k) % COUNT;
            const uint32_t x = INDEXES + (k < MADE ? (5u * k + 1u) % COUNT : k - MADE);
            const uint32_t d = DATA + (7u * k + 3u) % COUNT;
            const uint32_t at = BASES + k;
            const uint32_t t = b2x_temps(g, 1u);
            b2x_put(g, "  %%%u:i64 = iconst 0x%llx\n  %%%u:ptr = ptradd %%0, %%%u\n", t, (unsigned long long)(uint64_t)((int64_t)(k % 7u) * 4 - 12), at, t);
            if (kind == 5u)
            {
                b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", RESULTS + k, gather.data, wf_ir_vec_names[(k % 12u == 5u ? WF_VEC_COMPRESSB : WF_VEC_EXPANDB) + pack], d, m);
            }
            else
            {
                b2x_put_access(g, kind == 0u ? &gather : kind == 3u ? &store : kind == 4u ? &load : &scatter, RESULTS + k, at, x, d, m, k % 4u);
            }
        }
        for (uint32_t k = 0u; k < MADE + COUNT; k += 1u)
        {
            const uint32_t kind = k < MADE ? k % 6u : 0u;
            if (kind == 0u || kind > 3u)
            {
                b2x_wide_store(g, RESULTS + k, slot);
                slot += 1u;
            }
        }
        for (uint32_t k = 0u; k < COUNT; k += 1u)
        {
            b2x_wide_store(g, MASKS + k, slot + k);
        }
        for (uint32_t k = 1u; k < COUNT; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", SUMS + k, gather.data, k % 2u == 0u ? "paddb" : "psubd", k == 1u ? (uint32_t)DATA : SUMS + k - 1u, DATA + k);
        }
        b2x_wide_store(g, SUMS + COUNT - 1u, slot + COUNT);
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// The rows of the function whose text begins at FROM so far. It has one block.
static uint32_t b2x_mem_rows(const B2xGen* g, size_t from)
{
    uint32_t lines = 0u;
    for (size_t at = from; at < g->used; at += 1u)
    {
        lines += g->text[at] == '\n' ? 1u : 0u;
    }
    return lines - 2u;
}

// A gather and a scatter of what it loads, whose vec.mask is one of rows 61 to 66: K-Match and the passes before it take 64 rows at a time.
// In the first four forms each has an index and a mask of its own, and nothing else uses these or what was loaded: the two are in one block or in
// two, with their operands in registers or, behind calls, in slots. In the others they share theirs, which are used again, and an address is
// made between the scatter's rows, or another pair follows.
static void b2x_gen_mem_rows(B2xGen* g)
{
    static const char* const forms[6] = { "block", "blocks", "slots", "slots_blocks", "address", "pairs" };
    enum
    {
        FILL = 1000,
    };
    for (uint32_t i = 0u; i < 6u * BUSTER_B2X_COUNT(forms); i += 1u)
    {
        const uint32_t form = i % BUSTER_B2X_COUNT(forms);
        const uint32_t at = 61u + i / BUSTER_B2X_COUNT(forms);
        const bool once = form < 4u;
        const bool blocks = form == 1u || form == 3u;
        const bool slots = form == 2u || form == 3u;
        const uint32_t n = (form + at) % 3u;
        const B2xAccess gather = b2x_access(WF_VEC_GATHERDD, n);
        const B2xAccess scatter = b2x_access(WF_VEC_SCATTERDD, n);
        const size_t from = g->used;
        char name[48];
        g->isa = gather.isa;
        g->most = 0u;
        snprintf(name, sizeof(name), "scatter_row_%u_%s", at, forms[form]);
        b2x_wide_open(g, B2X_FEW, name, "ptr, i64, i64", "void");
        b2x_mem_mask(g, 52u, 1u, gather.lanes);
        if (once)
        {
            // No index leads nowhere: the blend for that could go wrong unseen, since only the lanes that are there use its result.
            b2x_mem_vector(g, gather.index, 54u, 1u, i % 7u);
            b2x_mem_near(g, &gather, 55u, 54u, false);
            b2x_mem_mask(g, 58u, 2u, scatter.lanes);
            b2x_mem_vector(g, scatter.index, 56u, 2u, 7u + i % 7u);
            b2x_mem_near(g, &scatter, 57u, 56u, false);
            b2x_put(g, slots ? "  call @h_every(%%1)\n" : "");
        }
        else
        {
            b2x_mem_index(g, &gather, 55u, 1u, i % 7u, 52u, false);
            b2x_put(g, "  %%53:%s = vec.un mask.shr %%52 imm 1\n  %%56:%s = vec.un pslldi %%55 imm 1\n", gather.mask, gather.index);
        }
        b2x_put(g, "  %%%u:i64 = iconst 77\n", (uint32_t)FILL);
        // Before the row stand the gather, the second call and, where a block ends, the jump.
        const uint32_t rows = b2x_mem_rows(g, from) + 1u + (slots ? 1u : 0u) + (blocks ? 1u : 0u);
        uint32_t fill = 0u;
        for (; rows + fill < at; fill += 1u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%1\n", FILL + fill + 1u, fill % 2u == 0u ? "add" : "xor", FILL + fill);
        }
        g->failed = g->failed || rows + fill != at;
        b2x_put_access(g, &gather, 60u, 0u, 55u, 0u, 52u, 2u);
        b2x_put(g, slots ? "  call @h_every(%%1)\n" : "");
        b2x_put(g, blocks ? "  br bb1\nbb1:\n" : "");
        if (form == 4u)
        {
            b2x_put(g, "  vec.mask %%52\n  %%91:ptr = symaddr @buf\n  %%92:i64 = iconst 160\n  %%93:ptr = ptradd %%91, %%92\n  vec.scatter %s %%93, %%55, %%60 imm 1\n", wf_ir_vec_names[scatter.what]);
        }
        else
        {
            b2x_put_access(g, &scatter, 0u, 0u, once ? 57u : 55u, 60u, once ? 58u : 52u, 1u);
        }
        if (form == 5u)
        {
            // The other half of the lanes, of which some have a wild index: only those that both masks have are written.
            b2x_put(g, "  %%54:%s = vec.bin mask.and %%53, %%52 imm 0\n", gather.mask);
            b2x_put_access(g, &scatter, 0u, 0u, 55u, 55u, 54u, 0u);
        }
        if (!once)
        {
            b2x_wide_store(g, 60u, 0u);
            b2x_wide_store(g, 56u, 1u);
        }
        b2x_wide_store(g, FILL + fill, 2u);
        b2x_put(g, "  ret\n}\n");
    }
    g->isa = NULL;
}

// A gather and a scatter in a block that nothing goes to: neither of the scatter's rows may run or keep what only they use.
static void b2x_gen_mem_dead(B2xGen* g)
{
    const B2xAccess gather = b2x_access(WF_VEC_GATHERDD, 2u);
    const B2xAccess scatter = b2x_access(WF_VEC_SCATTERDD, 2u);
    g->isa = gather.isa;
    b2x_wide_open(g, B2X_FEW, "scatter_in_dead_block", "ptr, i64, i64", "void");
    b2x_mem_mask(g, 52u, 1u, gather.lanes);
    b2x_mem_index(g, &gather, 55u, 1u, 3u, 52u, false);
    b2x_put(g, "  br bb2\nbb1:\n");
    b2x_put_access(g, &gather, 60u, 0u, 55u, 0u, 52u, 2u);
    b2x_put_access(g, &scatter, 0u, 0u, 55u, 60u, 52u, 1u);
    b2x_put(g, "  br bb2\nbb2:\n");
    b2x_wide_store(g, 55u, 0u);
    b2x_put(g, "  ret\n}\n");
    g->isa = NULL;
}

// Accesses to a variable between a call that returns an aggregate and the store of that there. The result must not land in the variable before
// a load or a gather has read it, nor before a store or a scatter that it writes over. The callee returns other bytes than the variable has.
static void b2x_gen_mem_landing(B2xGen* g)
{
    static const char* const picked[4] = { "int_int16", "sse_sse16", "memory64", "vec64" };
    static const uint8_t whats[5] = { WF_VEC_LOADD, WF_VEC_STORED, WF_VEC_GATHERDD, WF_VEC_SCATTERDD, WF_VEC_LOADQ };
    for (uint32_t i = 0u; i < BUSTER_B2X_COUNT(b2x_aggregates) * BUSTER_B2X_COUNT(whats); i += 1u)
    {
        const B2xAggregate* const v = &b2x_aggregates[i / BUSTER_B2X_COUNT(whats)];
        const uint32_t k = i % BUSTER_B2X_COUNT(whats);
        const B2xAccess a = b2x_access(whats[k], 0u);
        bool wanted = false;
        for (uint32_t p = 0u; p < BUSTER_B2X_COUNT(picked); p += 1u)
        {
            wanted = wanted || strcmp(picked[p], v->name) == 0;
        }
        if (wanted)
        {
            char name[48];
            char keep[1024];
            const char* const* const args = BUSTER_B2X_ARGS(v->name, v->size, v->cls);
            snprintf(name, sizeof(name), "%s_landing_%s", wf_ir_vec_names[a.what], v->name);
            name[strcspn(name, ".")] = '_';
            b2x_keep_aggregate(keep, sizeof(keep), v, 70u, 0u);
            g->isa = a.isa;
            // What the first access stores is written over, so a mistake there can't show.
            g->most = 48u;
            b2x_wide_open(g, b2x_loads(&a) ? B2X_ANY : B2X_LOOP, name, "ptr, i64, i64", "void");
            b2x_fill(g, "  %40:ptr = alloca size $b align 8\n  %41:agg = agg.load %0 size $b align 1 alias 0\n  agg.store %40, %41 size $b align 8 alias 0\n", args);
            b2x_mem_mask(g, 52u, 1u, a.lanes);
            b2x_mem_vector(g, a.data, 50u, 2u, i % 11u);
            b2x_put(g, "  %%55:%s = fconst 0x200000003 0x1\n", a.index);
            b2x_fill(g, "  %42:ptr = symaddr @mid\n  %43:agg = agg.load %42 size $b align 1 alias 0\n  %44:i8 = trunc %2\n  %45:ptr = symaddr @slot\n"
                        "  %46:agg = call @h_twice_$a(%43, %44, %45) abi $b:$c, $b:$c\n", args);
            b2x_put_access(g, &a, 60u, 40u, 55u, 50u, 52u, 2u);
            b2x_fill(g, "  agg.store %40, %46 size $b align 8 alias 0\n", args);
            b2x_put_access(g, &a, 61u, 40u, 55u, 50u, 52u, 2u);
            b2x_fill(g, "  %70:agg = agg.load %40 size $b align 8 alias 0\n", args);
            b2x_put(g, "%s", keep);
            for (uint32_t s = 0u; s < 2u && b2x_loads(&a); s += 1u)
            {
                b2x_wide_store(g, 60u + s, s);
            }
            b2x_put(g, "  ret\n}\n");
        }
    }
    g->most = 0u;
    g->isa = NULL;
}

// A random address within 64 bytes of @buf's middle, or of that of the frame's object. WORD is any i64.
static uint32_t b2x_mem_random_place(B2xGen* g, uint32_t word)
{
    const uint32_t t = b2x_temps(g, 6u);
    const uint64_t disp = (uint64_t)((int64_t)b2x_pick(g, 6u) * 8 - 16);
    uint32_t at = 0u;
    switch (b2x_pick(g, 6u))
    {
        case 0u: break;
        case 1u:
            b2x_put(g, "  %%%u:i64 = iconst 0x%llx\n  %%%u:ptr = ptradd %%0, %%%u\n", t, (unsigned long long)disp, t + 1u, t);
            at = t + 1u;
            break;
        case 2u:
            b2x_put(g, "  %%%u:i64 = iconst 7\n  %%%u:i64 = and %%%u, %%%u\n  %%%u:ptr = ptradd %%0, %%%u\n", t, t + 1u, word, t, t + 2u, t + 1u);
            at = t + 2u;
            break;
        case 3u:
            b2x_put(g, "  %%%u:i64 = iconst 3\n  %%%u:i64 = and %%%u, %%%u\n  %%%u:i64 = shl %%%u, %%%u\n  %%%u:ptr = ptradd %%0, %%%u\n  %%%u:i64 = iconst 0x%llx\n  %%%u:ptr = ptradd %%%u, %%%u\n", t, t + 1u, word, t, t + 2u, t + 1u, t,
                    t + 3u, t + 2u, t + 4u, (unsigned long long)disp, t + 5u, t + 3u, t + 4u);
            at = t + 5u;
            break;
        case 4u:
            b2x_put(g, "  %%%u:ptr = symaddr @buf\n  %%%u:i64 = iconst 0x%llx\n  %%%u:ptr = ptradd %%%u, %%%u\n", t, t + 1u, (unsigned long long)(disp + 128u), t + 2u, t, t + 1u);
            at = t + 2u;
            break;
        default:
            b2x_put(g, "  %%%u:i64 = iconst 0x%llx\n  %%%u:ptr = ptradd %%83, %%%u\n", t, (unsigned long long)(disp + 128u), t + 1u, t);
            at = t + 1u;
            break;
    }
    return at;
}

// b2x_gen_random_mask with accesses to the same bytes: under a mask, whole ones and scalars, whose loads are used behind the next access, so
// that taking one into an addition can move it past a store. Every value goes into the sums that are stored.
static void b2x_gen_random_mem(B2xGen* g, uint32_t n)
{
    enum
    {
        DATA,
        MASKS,
        INDEXES,
        WORDS,
        POOLS,
        PHI = 4000,
        SUM = 6000,
        FOLDED = 20000,
    };
    const B2xAccess gather = b2x_access(WF_VEC_GATHERDD + n % 4u, n / 4u % 3u);
    const B2xAccess scatter = b2x_access(WF_VEC_SCATTERDD + n % 4u, n / 4u % 3u);
    const B2xAccess load = b2x_mem_plain(&gather, true);
    const B2xAccess store = b2x_mem_plain(&gather, false);
    const uint32_t lane = (uint32_t)__builtin_ctz(gather.lane);
    const char* const types[POOLS] = { gather.data, gather.mask, gather.index, "i64" };
    const uint32_t bits = 8u << b2x_mask_size(gather.lanes);
    char name[32];
    snprintf(name, sizeof(name), "random_mem_%u", n);
    g->isa = gather.isa;
    g->seed = (n + 1u) * UINT64_C(0xA0761D6478BD642F);
    b2x_wide_open(g, B2X_RANDOM, name, "ptr, i64, i64, i64", "void");
    b2x_put(g, "%s", BUSTER_B2X_FRAME);
    B2xPool pools[POOLS] = { { .count = 0u } };
    for (uint32_t k = 0u; k < 3u; k += 1u)
    {
        b2x_mem_vector(g, gather.data, 50u + k, 1u + k, k);
        b2x_mem_mask(g, 60u + k, 1u + k, gather.lanes);
        const uint32_t t = b2x_temps(g, 1u);
        b2x_mem_vector(g, gather.index, t, 1u + k, 5u + k);
        b2x_mem_near(g, &gather, 70u + k, t, false);
        b2x_keep(&pools[DATA], 50u + k);
        b2x_keep(&pools[MASKS], 60u + k);
        b2x_keep(&pools[INDEXES], 70u + k);
        b2x_keep(&pools[WORDS], 1u + k);
    }
    uint32_t next = 1000u;
    const uint32_t before = 12u + b2x_pick(g, 24u);
    const uint32_t inside = 4u + b2x_pick(g, 14u);
    B2xPool inner[POOLS];
    uint32_t last[POOLS] = { 50u, 60u, 70u, 1u };
    uint32_t waiting = 0u; // a word that was loaded, but not used yet
    memcpy(inner, pools, sizeof(inner));
    for (uint32_t k = 0u; k < before + inside; k += 1u)
    {
        if (k == before)
        {
            b2x_put(g, "  %%5000:i64 = iconst 0\n  br bb1\nbb1:\n");
            for (uint32_t c = 0u; c < 2u * POOLS; c += 1u)
            {
                // The second of each kind goes to the first one's place, and a new one to its own.
                b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", PHI + c, types[c / 2u], b2x_any(g, &pools[c / 2u]), c % 2u == 0u ? PHI + c + 1u : 5010u + c / 2u);
            }
            b2x_put(g, "  %%5001:i64 = phi2 %%5000, %%5005\n");
            memcpy(inner, pools, sizeof(inner));
            for (uint32_t c = 0u; c < 2u * POOLS; c += 1u)
            {
                b2x_keep(&inner[c / 2u], PHI + c);
            }
        }
        B2xPool* const from = k < before ? pools : inner;
        const uint32_t d = b2x_any(g, &from[DATA]);
        const uint32_t e = b2x_any(g, &from[DATA]);
        const uint32_t m = b2x_any(g, &from[MASKS]);
        const uint32_t o = b2x_any(g, &from[MASKS]);
        const uint32_t x = b2x_any(g, &from[INDEXES]);
        const uint32_t w = b2x_any(g, &from[WORDS]);
        const uint32_t dice = b2x_pick(g, 18u);
        const uint32_t at = dice > 1u && dice < 13u ? b2x_mem_random_place(g, w) : 0u;
        uint32_t made = POOLS;
        if (dice == 0u)
        {
            b2x_put(g, "  call @h_every(%%%u)\n", w);
        }
        else if (dice == 1u)
        {
            b2x_put(g, "  %%%u:%s = iconst 0x%llx\n", next, gather.mask, (unsigned long long)((b2x_pick(g, 1u << 16) * UINT64_C(0x1000100010001)) & (UINT64_MAX >> (64u - bits))));
            made = MASKS;
        }
        else if (dice < 5u)
        {
            b2x_put_access(g, &gather, next, at, x, 0u, m, b2x_pick(g, 4u));
            made = DATA;
        }
        else if (dice < 8u)
        {
            b2x_put_access(g, &scatter, 0u, at, x, d, m, b2x_pick(g, 4u));
        }
        else if (dice < 10u)
        {
            b2x_put_access(g, &store, 0u, at, 0u, d, m, 0u);
        }
        else if (dice == 10u)
        {
            b2x_put_access(g, &load, next, at, 0u, 0u, m, 0u);
            made = DATA;
        }
        else if (dice == 11u)
        {
            b2x_put(g, "  store %%%u, %%%u align 1 alias 0\n", at, w);
        }
        else if (dice == 12u)
        {
            const uint32_t every = b2x_temps(g, 1u);
            b2x_put(g, "  %%%u:%s = iconst 0x%llx\n", every, gather.mask, (unsigned long long)(UINT64_MAX >> (64u - gather.lanes)));
            b2x_put_access(g, k % 2u == 0u ? &load : &store, next, at, 0u, d, every, 0u);
            made = k % 2u == 0u ? DATA : POOLS;
        }
        else if (dice == 13u)
        {
            b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", next, gather.data, wf_ir_vec_names[(b2x_pick(g, 2u) == 0u ? WF_VEC_COMPRESSB : WF_VEC_EXPANDB) + lane], d, m);
            made = DATA;
        }
        else if (dice == 14u)
        {
            b2x_put(g, "  %%%u:%s = vec.cmp %s %%%u, %%%u, %%%u imm %u\n", next, gather.mask, wf_ir_vec_names[WF_VEC_CMPI8 + lane], d, e, m, b2x_pick(g, 8u));
            made = MASKS;
        }
        else if (dice == 15u)
        {
            b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", next, gather.mask, wf_ir_vec_names[WF_VEC_KAND + b2x_pick(g, 4u)], m, o);
            made = MASKS;
        }
        else if (dice == 16u)
        {
            b2x_mem_near(g, &gather, next, x, false);
            made = INDEXES;
        }
        else
        {
            b2x_put(g, "  %%%u:%s = vec.bin paddw %%%u, %%%u imm 0\n", next, gather.data, d, e);
            made = DATA;
        }
        if (made < POOLS)
        {
            b2x_keep(&from[made], next);
            last[made] = next;
        }
        next += 1u;
        if (waiting != 0u)
        {
            b2x_put(g, "  %%%u:i64 = %s %%%u, %%%u\n", next, k % 3u == 0u ? "add" : k % 3u == 1u ? "xor" : "sub", w, waiting);
            b2x_keep(&from[WORDS], next);
            last[WORDS] = next;
            next += 1u;
            waiting = 0u;
        }
        else if (k + 1u != before && k + 1u != before + inside)
        {
            const uint32_t place = b2x_mem_random_place(g, w);
            waiting = next + FOLDED;
            b2x_put(g, "  %%%u:i64 = load %%%u align 1 alias 0\n", waiting, place);
        }
    }
    b2x_put(g, "  %%5010:%s = vec.bin paddq %%%u, %%%u imm 0\n  %%5011:%s = vec.bin mask.xor %%%u, %%%u imm 0\n", gather.data, last[DATA], (uint32_t)PHI, gather.mask, last[MASKS], PHI + 2u);
    const uint32_t turned = b2x_temps(g, 1u);
    b2x_put(g, "  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", turned, gather.index, "paddq", last[INDEXES], PHI + 4u);
    b2x_mem_near(g, &gather, 5012u, turned, false);
    b2x_put(g, "  %%5013:i64 = add %%%u, %%%u\n  %%5004:i64 = iconst 1\n  %%5005:i64 = add %%5001, %%5004\n  %%5006:i64 = iconst 4\n  %%5007:i1 = icmp ult %%5005, %%5006\n  cond_br %%5007, bb1, bb2\nbb2:\n", last[WORDS],
            PHI + 6u);
    // Of the masks a sum too: each one's bits, turned by one place.
    uint32_t row = SUM;
    for (uint32_t p = 0u; p < POOLS; p += 1u)
    {
        uint32_t sum = 5010u + p;
        for (uint32_t k = 0u; k < pools[p].count; k += 1u)
        {
            const uint32_t id = pools[p].ids[k];
            if (p == MASKS)
            {
                b2x_put(g, "  %%%u:%s = vec.un mask.shl %%%u imm 1\n  %%%u:%s = vec.un mask.shr %%%u imm %u\n  %%%u:%s = vec.bin mask.or %%%u, %%%u imm 0\n  %%%u:%s = vec.bin mask.xor %%%u, %%%u imm 0\n", row, types[p], sum, row + 1u,
                        types[p], sum, bits - 1u, row + 2u, types[p], row, row + 1u, row + 3u, types[p], row + 2u, id);
            }
            else if (p == WORDS)
            {
                b2x_put(g, "  %%%u:i64 = iconst 31\n  %%%u:i64 = mul %%%u, %%%u\n  %%%u:i64 = add %%%u, %%%u\n", row, row + 1u, sum, row, row + 3u, row + 1u, id);
            }
            else
            {
                b2x_put(g, "  %%%u:%s = vec.un psllqi %%%u imm 1\n  %%%u:%s = vec.bin %s %%%u, %%%u imm 0\n", row, types[p], sum, row + 3u, types[p], k % 2u == 0u ? "paddb" : "psubd", row, id);
            }
            sum = row + 3u;
            row += 4u;
        }
        b2x_wide_store(g, sum, p);
    }
    b2x_put(g, "  %%91:ptr = symaddr @wide_out\n  %%92:i64 = iconst 512\n  %%93:ptr = ptradd %%91, %%92\n  memcpy %%93, %%83, %%81\n  ret\n}\n");
    g->isa = NULL;
}

#define BUSTER_B2X_RANDOM_MEM 120u

static void b2x_gen_mem(B2xGen* g)
{
    b2x_put(g, "global @edge data align 64 size %u page_end = hex \"", (uint32_t)BUSTER_B2X_EDGE);
    for (uint32_t i = 0u; i < BUSTER_B2X_EDGE; i += 1u)
    {
        b2x_put(g, "%02x", (i * 73u + 29u) & 255u);
    }
    b2x_put(g, "\"\n");
    b2x_gen_mem_places(g);
    b2x_gen_mem_operands(g);
    b2x_gen_mem_ends(g);
    b2x_gen_mem_crowded(g);
    b2x_gen_mem_rows(g);
    b2x_gen_mem_dead(g);
    b2x_gen_mem_landing(g);
    for (uint32_t n = 0u; n < BUSTER_B2X_RANDOM_MEM; n += g->beside_step > 1u ? g->beside_step : 1u)
    {
        b2x_gen_random_mem(g, n);
    }
    g->most = 0u;
}
