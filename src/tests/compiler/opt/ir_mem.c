// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Loads, stores, gathers and scatters under a mask in the IR (#6125): what they do lane by lane, on which types, and a scatter's two rows.
// Part of tests/compiler/opt/ir.c.

// Every form that the processor has: the bytes of the index's vector, those of the vector that is loaded or stored, and the lanes that they
// have together. Loads and stores have no index.
typedef struct WfTestAccess WfTestAccess;
struct WfTestAccess
{
    const char* name;
    uint32_t index;
    uint32_t data;
    uint32_t lanes;
};

#define BUSTER_WF_TEST_PLAIN(name) \
    { name ".b", 0u, 16u, 16u }, { name ".b", 0u, 32u, 32u }, { name ".b", 0u, 64u, 64u }, { name ".w", 0u, 16u, 8u }, { name ".w", 0u, 32u, 16u }, { name ".w", 0u, 64u, 32u }, \
    { name ".d", 0u, 16u, 4u }, { name ".d", 0u, 32u, 8u }, { name ".d", 0u, 64u, 16u }, { name ".q", 0u, 16u, 2u }, { name ".q", 0u, 32u, 4u }, { name ".q", 0u, 64u, 8u }
#define BUSTER_WF_TEST_INDEXED(name) \
    { name ".dd", 16u, 16u, 4u }, { name ".dd", 32u, 32u, 8u }, { name ".dd", 64u, 64u, 16u }, { name ".dq", 16u, 16u, 2u }, { name ".dq", 16u, 32u, 4u }, { name ".dq", 32u, 64u, 8u }, \
    { name ".qd", 16u, 16u, 2u }, { name ".qd", 32u, 16u, 4u }, { name ".qd", 64u, 32u, 8u }, { name ".qq", 16u, 16u, 2u }, { name ".qq", 32u, 32u, 4u }, { name ".qq", 64u, 64u, 8u }

static const WfTestAccess wf_test_accesses[] = {
    BUSTER_WF_TEST_PLAIN("load"),
    BUSTER_WF_TEST_PLAIN("store"),
    BUSTER_WF_TEST_INDEXED("gather"),
    BUSTER_WF_TEST_INDEXED("scatter"),
};
#undef BUSTER_WF_TEST_PLAIN
#undef BUSTER_WF_TEST_INDEXED

enum
{
    WF_TEST_ACCESSES = sizeof(wf_test_accesses) / sizeof(wf_test_accesses[0]),
    WF_TEST_ROOM = 4096, // the one object that the accesses use. It ends with its page, and the pages beside it aren't there
};

static uint64_t wf_test_next(uint64_t* seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 7;
    *seed ^= *seed << 17;
    return *seed * UINT64_C(0x2545F4914F6CDD1D);
}

static uint32_t wf_test_letter_bytes(char c)
{
    return c == 'b' ? 1u : c == 'w' ? 2u : c == 'd' ? 4u : 8u;
}

static uint32_t wf_test_operation(const char* name)
{
    uint32_t what = 0u;
    while (what < WF_VEC_COUNT && strcmp(wf_ir_vec_names[what], name) != 0)
    {
        what += 1u;
    }
    return what;
}

// What a run of one form has to do, by plain C on a copy of the room and of the shadow that says which of its bits are undefined.
typedef struct WfTestRoom WfTestRoom;
struct WfTestRoom
{
    uint64_t base;
    uint8_t bytes[WF_TEST_ROOM];
    uint8_t shadow[WF_TEST_ROOM];
};

// Makes the accesses of form F lane by lane. X has the address, the mask, the index and the data as the interpreter gets them. The error that
// the first lane at fault leads to, or 0.
static uint8_t wf_test_access(const WfTestAccess* f, uint32_t scale, WfInterpVecAccess* x, WfTestRoom* room)
{
    const char* const letters = strchr(f->name, '.') + 1;
    const uint32_t lane = wf_test_letter_bytes(f->index != 0u ? letters[1] : letters[0]);
    const bool loads = f->name[0] == 'l' || f->name[0] == 'g';
    uint8_t err = 0u;
    bool some = false;
    for (uint32_t i = 0u; i < f->lanes; i += 1u)
    {
        some = some || (x->mask[0] & (UINT64_C(1) << i)) != 0u;
        err = (x->mask[1] & (UINT64_C(1) << i)) != 0u ? (uint8_t)WF_INTERP_ERR_UNDEF_USE : err;
    }
    err = some && x->at[1] != 0u ? (uint8_t)WF_INTERP_ERR_UNDEF_USE : err;
    if (loads)
    {
        memset(x->data, 0, sizeof(x->data));
    }
    for (uint32_t i = 0u; i < f->lanes && err == 0u; i += 1u)
    {
        if ((x->mask[0] & (UINT64_C(1) << i)) != 0u)
        {
            uint64_t at = x->at[0] + i * lane;
            if (f->index != 0u)
            {
                const uint32_t bytes = wf_test_letter_bytes(letters[0]);
                int64_t index = 0;
                uint64_t undefined = 0u;
                for (uint32_t k = 0u; k < bytes; k += 1u)
                {
                    index |= (int64_t)((uint64_t)x->index[0][i * bytes + k] << (8u * k));
                    undefined |= x->index[1][i * bytes + k];
                }
                index = bytes == 4u && index > INT32_MAX ? index - (INT64_C(1) << 32) : index;
                at = x->at[0] + (uint64_t)index * (UINT64_C(1) << scale);
                err = undefined != 0u ? (uint8_t)WF_INTERP_ERR_UNDEF_USE : err;
            }
            const uint64_t far = at - room->base;
            if (err == 0u && far > WF_TEST_ROOM - lane)
            {
                err = at == 0u ? (uint8_t)WF_INTERP_ERR_NULL_DEREF : (uint8_t)WF_INTERP_ERR_OOB;
            }
            for (uint32_t k = 0u; k < lane && err == 0u; k += 1u)
            {
                uint8_t* const byte = &x->data[0][i * lane + k];
                uint8_t* const lost = &x->data[1][i * lane + k];
                if (loads)
                {
                    *byte = room->bytes[far + k];
                    *lost = room->shadow[far + k];
                }
                else
                {
                    room->bytes[far + k] = *byte;
                    room->shadow[far + k] = *lost;
                }
            }
        }
    }
    return err;
}

// Counts X in WHOLE if two of its lanes are for one place, and in PART if two have only some bytes in common. F is a scatter.
static void wf_test_count_overlaps(const WfTestAccess* f, uint32_t scale, const WfInterpVecAccess* x, uint32_t* whole, uint32_t* part)
{
    const char* const letters = strchr(f->name, '.') + 1;
    const uint32_t bytes = wf_test_letter_bytes(letters[0]);
    const uint64_t lane = wf_test_letter_bytes(letters[1]);
    uint64_t places[16];
    uint32_t count = 0u;
    bool same = false;
    bool some = false;
    for (uint32_t i = 0u; i < f->lanes; i += 1u)
    {
        int64_t index = 0;
        int32_t half = 0;
        memcpy(&half, x->index[0] + i * bytes, sizeof(half));
        memcpy(&index, x->index[0] + i * bytes, bytes);
        places[count] = (uint64_t)(bytes == 4u ? half : index) << scale;
        for (uint32_t k = 0u; k < count && (x->mask[0] >> i & 1u) != 0u; k += 1u)
        {
            const uint64_t apart = places[count] - places[k];
            same = same || apart == 0u;
            some = some || (apart != 0u && (apart < lane || 0u - apart < lane));
        }
        count += (uint32_t)(x->mask[0] >> i & 1u);
    }
    *whole += same ? 1u : 0u;
    *part += some ? 1u : 0u;
}

// One access of form F, made up by SEED: lanes all over the room, close together, across its end, on a page that isn't there and anywhere;
// masks of every density, empty ones too; and undefined bits, also where they must not matter. *SCALE is the immediate.
static void wf_test_make_access(const WfTestAccess* f, uint64_t* seed, uint64_t base, uint32_t* scale, WfInterpVecAccess* x)
{
    const char* const letters = strchr(f->name, '.') + 1;
    const uint32_t bytes = f->index != 0u ? wf_test_letter_bytes(letters[0]) : 0u;
    const uint64_t dice = wf_test_next(seed);
    const uint64_t far = wf_test_next(seed);
    const uint64_t lanes = UINT64_MAX >> (64u - f->lanes);
    memset(x, 0, sizeof(*x));
    x->index_bytes = f->index;
    x->data_bytes = f->data;
    *scale = f->index != 0u ? (uint32_t)(dice & 3u) : 0u;
    switch ((dice >> 2) & 7u)
    {
        case 0: x->at[0] = base + WF_TEST_ROOM - far % 80u; break;
        case 1: x->at[0] = base + 8u - far % 80u; break;
        case 2: x->at[0] = 0u; break;
        case 3: x->at[0] = far; break;
        default: x->at[0] = base + far % (WF_TEST_ROOM - 64u); break;
    }
    const uint64_t some = wf_test_next(seed);
    switch ((dice >> 5) & 7u)
    {
        case 0: x->mask[0] = 0u; break;
        case 1: x->mask[0] = UINT64_MAX; break;
        case 2: x->mask[0] = UINT64_C(1) << (some & 63u); break;
        case 3: x->mask[0] = some & wf_test_next(seed); break;
        default: x->mask[0] = some; break;
    }
    // Above the last lane anything may be. Below, an undefined bit is an error, and so it is in an address that is used.
    x->mask[0] = (x->mask[0] & lanes) | (wf_test_next(seed) & ~lanes);
    x->mask[1] = (wf_test_next(seed) & ~lanes) | ((dice >> 8 & 63u) == 0u ? UINT64_C(1) << (far % f->lanes) : 0u);
    x->at[1] = (dice >> 14 & 63u) == 0u ? UINT64_C(1) << (far & 63u) : 0u;
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        const uint64_t word = wf_test_next(seed);
        const uint64_t lost = wf_test_next(seed);
        memcpy(x->data[0] + 8u * k, &word, 8u);
        memcpy(x->data[1] + 8u * k, &lost, (lost & 3u) == 0u ? 8u : 0u);
    }
    const uint32_t spread = (dice >> 20 & 1u) != 0u ? WF_TEST_ROOM : 24u;
    for (uint32_t i = 0u; bytes != 0u && i < f->index / bytes; i += 1u)
    {
        const uint64_t r = wf_test_next(seed);
        const uint64_t lost = wf_test_next(seed);
        const bool active = i < f->lanes && (x->mask[0] >> i & 1u) != 0u;
        const bool wild = (r >> 58) == 0u || (!active && (r >> 57 & 1u) != 0u);
        // Where the lane is to go, as a signed distance from the address.
        const uint64_t to = base + (r & 0xFFFFu) % spread;
        const uint64_t index = wild ? r : (uint64_t)((int64_t)(to - x->at[0]) >> *scale);
        memcpy(x->index[0] + i * bytes, &index, bytes);
        memcpy(x->index[1] + i * bytes, &lost, (active ? lost >> 56 == 0u : (lost & 1u) != 0u) ? bytes : 0u);
    }
}

// Both interpreters' accesses on random operands against the ones above, with all of the room compared after each.
static bool wf_test_random_accesses(uint32_t* checked)
{
    static const char text[] = "global @room bss align 64 size 4096\nfn @f() -> void [auto] {\nbb0:\n  ret\n}\n";
    WfOptModule mod;
    WfOptInterpResult res;
    WfInterpState st;
    WfTestRoom* const room = (WfTestRoom*)calloc(1u, sizeof(WfTestRoom));
    char err[256] = "no memory";
    uint64_t seed = UINT64_C(0x8EBC6AF09C88C6E3);
    uint32_t faults[2] = { 0u, 0u }; // lanes on a page that isn't there: active, and not
    uint32_t overlaps[2] = { 0u, 0u }; // scatters with two lanes for one place, and with two that have only some bytes in common
    memset(&res, 0, sizeof(res));
    const bool opened = room != NULL && wf_opt_mod_init(&mod, UINT64_C(16) << 20);
    bool ok = opened && wf_opt_parse_ir(text, strlen(text), &mod, err, sizeof(err));
    if (ok)
    {
        wf_interp_open(&st, &mod, BUSTER_WF_INTERP_VA_OBJ_BASE, 0u, &res);
        ok = res.ok;
        room->base = ok ? st.sym_addr[0] : 0u;
        WfInterpObj* const o = ok ? wf_interp_find_obj_by_page(&st, room->base) : NULL;
        if (o != NULL)
        {
            o->sh = (uint8_t*)calloc(1u, o->mapped_bytes);
            ok = o->sh != NULL && o->mapped_bytes == WF_TEST_ROOM;
        }
        for (uint32_t n = 0u; n < WF_TEST_ACCESSES * 4000u && ok; n += 1u)
        {
            const WfTestAccess* const f = &wf_test_accesses[n / 4000u];
            if (n % 4000u == 0u)
            {
                for (uint32_t k = 0u; k < WF_TEST_ROOM; k += 1u)
                {
                    room->bytes[k] = (uint8_t)wf_test_next(&seed);
                    room->shadow[k] = (wf_test_next(&seed) & 15u) == 0u ? (uint8_t)wf_test_next(&seed) : 0u;
                }
                memcpy(o->data, room->bytes, WF_TEST_ROOM);
                memcpy(o->sh, room->shadow, WF_TEST_ROOM);
            }
            uint32_t scale = 0u;
            WfInterpVecAccess got;
            wf_test_make_access(f, &seed, room->base, &scale, &got);
            WfInterpVecAccess want = got;
            const bool nowhere = got.at[0] - room->base >= WF_TEST_ROOM && (got.mask[0] & (UINT64_MAX >> (64u - f->lanes))) == 0u;
            const uint8_t error = wf_test_access(f, scale, &want, room);
            res.ok = true;
            res.err = 0u;
            wf_interp_vec_access(&st, wf_ir_vec_pack(wf_test_operation(f->name), scale), &got);
            faults[0] += error == WF_INTERP_ERR_OOB || error == WF_INTERP_ERR_NULL_DEREF ? 1u : 0u;
            faults[1] += nowhere && error == 0u ? 1u : 0u;
            if (f->name[0] == 's' && f->index != 0u && error == 0u)
            {
                wf_test_count_overlaps(f, scale, &want, &overlaps[0], &overlaps[1]);
            }
            const bool same = memcmp(o->data, room->bytes, WF_TEST_ROOM) == 0 && memcmp(o->sh, room->shadow, WF_TEST_ROOM) == 0;
            const bool loaded = error != 0u || (f->name[0] != 'l' && f->name[0] != 'g') || memcmp(got.data, want.data, sizeof(got.data)) == 0;
            if (res.ok != (error == 0u) || res.err != error || !same || !loaded)
            {
                fprintf(stderr, "FAIL [vector]: %s on an index of %u and data of %u bytes, times %u, mask %#llx: error %u and not %u, %s\n", f->name, f->index, f->data, 1u << scale,
                        (unsigned long long)got.mask[0], (unsigned)res.err, (unsigned)error, !same ? "another byte of memory" : !loaded ? "another value" : "nothing else");
                ok = false;
            }
            *checked += 1u;
        }
        wf_interp_close(&st);
        wf_opt_interp_result_destroy(&res);
    }
    else
    {
        fprintf(stderr, "FAIL [vector]: accesses: %s\n", err);
    }
    if (ok && (faults[0] < 1000u || faults[1] < 1000u || overlaps[0] < 1000u || overlaps[1] < 1000u))
    {
        fprintf(stderr, "FAIL [vector]: only %u accesses fault, %u don't since no lane is active, and %u and %u scatters have lanes for one place and for a part of it\n", faults[0], faults[1],
                overlaps[0], overlaps[1]);
        ok = false;
    }
    if (opened)
    {
        wf_opt_mod_destroy(&mod);
    }
    free(room);
    return ok;
}

static const char* wf_test_vector_type(uint32_t bytes)
{
    return bytes == 16u ? "v128" : bytes == 32u ? "v256" : "v512";
}

static const char* wf_test_lanes_type(uint32_t lanes)
{
    return lanes <= 8u ? "k8" : lanes == 16u ? "k16" : lanes == 32u ? "k32" : "k64";
}

// The rows of an access of the operation NAME, times two to the power of SCALE. %2 is the address, %6 the index, %7 the vector that is stored and %8 the mask. What
// is loaded, with TYPE, is %9.
static void wf_test_access_rows(char* out, size_t room, const char* name, const char* type, uint32_t scale)
{
    switch (wf_ir_vec_op(wf_test_operation(name)))
    {
        case WF_IR_OP_VEC_LOAD: snprintf(out, room, "  %%9:%s = vec.load %s %%2, %%8 imm %u\n", type, name, scale); break;
        case WF_IR_OP_VEC_GATHER: snprintf(out, room, "  %%9:%s = vec.gather %s %%2, %%6, %%8 imm %u\n", type, name, scale); break;
        case WF_IR_OP_VEC_STORE: snprintf(out, room, "  vec.store %s %%2, %%7, %%8 imm %u\n", name, scale); break;
        default: snprintf(out, room, "  vec.mask %%8\n  vec.scatter %s %%2, %%6, %%7 imm %u\n", name, scale); break;
    }
}

// Each form as a row of the IR: it comes back from text and from a dump as it was, and a run takes the operands in their order.
static bool wf_test_access_text(void)
{
    enum
    {
        ROOM = 1 << 15,
    };
    char* const text = (char*)malloc(ROOM);
    char* const first = (char*)malloc(ROOM);
    char* const again = (char*)malloc(ROOM);
    uint8_t* const dump = (uint8_t*)malloc(ROOM);
    WfTestRoom* const room = (WfTestRoom*)calloc(1u, sizeof(WfTestRoom));
    WfOptModule mod[3];
    WfOptIrArena scratch;
    bool ok = text != NULL && first != NULL && again != NULL && dump != NULL && room != NULL && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20);
    const bool opened = ok;
    uint64_t seed = UINT64_C(0x589965CC75374CC3);
    for (uint32_t n = 0u; n < 4u * WF_TEST_ACCESSES && ok; n += 1u)
    {
        const WfTestAccess* const f = &wf_test_accesses[n / 4u];
        const char* const letters = strchr(f->name, '.') + 1;
        const uint32_t scale = f->index != 0u ? n % 4u : 0u;
        const uint32_t bytes = wf_test_letter_bytes(letters[0]);
        const bool loads = f->name[0] == 'l' || f->name[0] == 'g';
        const uint64_t mask = wf_test_next(&seed) >> (64u - f->lanes);
        WfInterpVecAccess x;
        memset(&x, 0, sizeof(x));
        for (uint32_t k = 0u; k < 1024u; k += 1u)
        {
            room->bytes[k] = (uint8_t)wf_test_next(&seed);
        }
        for (uint32_t k = 0u; k < 64u; k += 1u)
        {
            x.data[0][k] = (uint8_t)wf_test_next(&seed);
        }
        for (uint32_t i = 0u; f->index != 0u && i < 64u / bytes; i += 1u)
        {
            const int64_t index = (int64_t)(wf_test_next(&seed) % 125u) - 62;
            memcpy(x.index[0] + i * bytes, &index, bytes);
        }
        char row[256];
        wf_test_access_rows(row, sizeof(row), f->name, wf_test_vector_type(f->data), scale);
        size_t used = wf_test_put_hex(text, ROOM, "room", room->bytes, 1024u);
        used += wf_test_put_hex(text + used, ROOM - used, "index", x.index[0], 64u);
        used += wf_test_put_hex(text + used, ROOM - used, "value", x.data[0], 64u);
        snprintf(text + used, ROOM - used,
                 "global @out bss align 64 size 64\nfn @f() -> void [auto, znver5] {\nbb0:\n  %%0:ptr = symaddr @room\n  %%1:i64 = iconst 512\n  %%2:ptr = ptradd %%0, %%1\n  %%3:ptr = symaddr @index\n"
                 "  %%4:ptr = symaddr @value\n  %%5:ptr = symaddr @out\n  %%6:%s = load %%3 align 1 alias 0\n  %%7:%s = load %%4 align 1 alias 0\n  %%8:%s = iconst %#llx\n%s%s  ret\n}\n",
                 wf_test_vector_type(f->index != 0u ? f->index : 16u), wf_test_vector_type(f->data), wf_test_lanes_type(f->lanes), (unsigned long long)mask, row,
                 loads ? "  store %5, %9 align 1 alias 0\n" : "");
        char err[256] = "no memory";
        size_t len = 0u;
        const bool mods = wf_opt_mod_init(&mod[0], UINT64_C(4) << 20) && wf_opt_mod_init(&mod[1], UINT64_C(4) << 20) && wf_opt_mod_init(&mod[2], UINT64_C(4) << 20);
        ok = mods && wf_opt_parse_ir(text, strlen(text), &mod[0], err, sizeof(err));
        const WfOptVerifyResult v = ok ? wf_opt_verify_module(&scratch, &mod[0]) : (WfOptVerifyResult){ .ok = false };
        // The rows' values get other numbers when they are read, but only once.
        ok = v.ok && wf_opt_print_ir(&mod[0], first, ROOM, &len) && wf_opt_parse_ir(first, strlen(first), &mod[1], err, sizeof(err)) && wf_opt_print_ir(&mod[1], again, ROOM, &len) &&
             strcmp(first, again) == 0 && strstr(first, f->name) != NULL;
        ok = ok && wf_opt_dump_bin(&mod[0], dump, ROOM, &len) && wf_opt_load_bin(dump, len, &mod[2], err, sizeof(err)) && wf_opt_print_ir(&mod[2], again, ROOM, &len) && strcmp(first, again) == 0;
        if (ok)
        {
            WfOptInterpResult res;
            WfInterpState st;
            wf_interp_open(&st, &mod[0], BUSTER_WF_INTERP_VA_OBJ_BASE, 0u, &res);
            uint32_t syms[3] = { 0u, 0u, 0u }; // room, out and f
            static const char* const names[3] = { "room", "out", "f" };
            for (uint32_t s = 0u; s < mod[0].sym_count; s += 1u)
            {
                for (uint32_t k = 0u; k < 3u; k += 1u)
                {
                    syms[k] = strcmp(wf_opt_mod_sym_name(&mod[0], s), names[k]) == 0 ? s : syms[k];
                }
            }
            wf_interp_call(&st, syms[2], NULL, 0u);
            room->base = res.ok ? st.sym_addr[syms[0]] : 0u;
            x.at[0] = room->base + 512u;
            x.mask[0] = mask;
            const uint8_t error = wf_test_access(f, scale, &x, room);
            const WfInterpObj* const o = res.ok ? wf_interp_find_obj_by_page(&st, room->base) : NULL;
            const WfInterpObj* const out = res.ok ? wf_interp_find_obj_by_page(&st, st.sym_addr[syms[1]]) : NULL;
            ok = error == 0u && o != NULL && out != NULL && memcmp(o->data, room->bytes, 1024u) == 0 && (!loads || memcmp(out->data, x.data[0], f->data) == 0);
            snprintf(err, sizeof(err), "%s", res.ok ? "other bytes than lane by lane" : res.msg);
            wf_interp_close(&st);
            wf_opt_interp_result_destroy(&res);
        }
        if (!ok)
        {
            fprintf(stderr, "FAIL [vector]: %s as a row, on an index of %u and data of %u bytes: %s %s\n", f->name, f->index, f->data, err, v.msg);
        }
        for (uint32_t k = 0u; k < 3u && mods; k += 1u)
        {
            wf_opt_mod_destroy(&mod[k]);
        }
    }
    if (opened)
    {
        wf_opt_ir_arena_destroy(&scratch);
    }
    free(text);
    free(first);
    free(again);
    free(dump);
    free(room);
    return ok;
}

// Whether the verifier takes the function that ROWS are in, and with which error if it doesn't. %1 is a pointer, %2 to %4 are vectors of 16, 32 and
// 64 bytes and %5 to %8 masks of 8 to 64 bits.
static uint8_t wf_test_access_error(const char* target, const char* rows)
{
    char text[2048];
    char err[256];
    uint8_t error = UINT8_MAX;
    WfOptModule mod;
    WfOptIrArena scratch;
    snprintf(text, sizeof(text),
             "extern fn @g(...) -> void\nglobal @x bss align 64 size 64\nfn @f(i64, ptr) -> void [auto, %s] {\nbb0:\n  %%0:i64 = param 0\n  %%1:ptr = param 1\n  %%2:v128 = load %%1 align 1 alias 0\n"
             "  %%3:v256 = load %%1 align 1 alias 0\n  %%4:v512 = load %%1 align 1 alias 0\n  %%5:k8 = iconst 3\n  %%6:k16 = iconst 3\n  %%7:k32 = iconst 3\n  %%8:k64 = iconst 3\n%s  ret\n}\n",
             target, rows);
    if (wf_opt_mod_init(&mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20))
    {
        if (wf_opt_parse_ir(text, strlen(text), &mod, err, sizeof(err)))
        {
            const WfOptVerifyResult v = wf_opt_verify_module(&scratch, &mod);
            error = v.ok ? 0u : v.err;
        }
        else
        {
            fprintf(stderr, "FAIL [vector]: %s in\n%s", err, rows);
        }
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_mod_destroy(&mod);
    }
    return error;
}

// Every index with every vector and every mask: the verifier takes the forms above with the smallest mask that has their lanes, and nothing else.
static bool wf_test_access_types(uint32_t* refused)
{
    bool ok = true;
    for (uint32_t what = 0u; what < WF_VEC_COUNT; what += 1u)
    {
        const char* const name = wf_ir_vec_names[what];
        const bool indexed = strncmp(name, "gather", 6u) == 0 || strncmp(name, "scatter", 7u) == 0;
        const uint32_t indexes = indexed ? 3u : 1u;
        for (uint32_t c = 0u; c < 12u * indexes && wf_ir_vec_is_memory(what); c += 1u)
        {
            const uint32_t data = 16u << (c % 3u);
            const uint32_t mask = c / 3u % 4u;
            const uint32_t index = indexed ? 16u << (c / 12u) : 0u;
            uint8_t want = WF_VERIFY_ERR_TYPE_MISMATCH;
            for (uint32_t k = 0u; k < WF_TEST_ACCESSES; k += 1u)
            {
                const WfTestAccess* const f = &wf_test_accesses[k];
                const uint32_t smallest = f->lanes <= 8u ? 0u : f->lanes == 16u ? 1u : f->lanes == 32u ? 2u : 3u;
                want = strcmp(f->name, name) == 0 && f->index == index && f->data == data && smallest == mask ? 0u : want;
            }
            char rows[256];
            const uint32_t vector = 2u + c % 3u;
            const uint32_t by = 2u + c / 12u;
            const uint32_t which = 5u + mask;
            const char* const type = wf_test_vector_type(data);
            switch (wf_ir_vec_op(what))
            {
                case WF_IR_OP_VEC_LOAD: snprintf(rows, sizeof(rows), "  %%9:%s = vec.load %s %%1, %%%u imm 0\n", type, name, which); break;
                case WF_IR_OP_VEC_STORE: snprintf(rows, sizeof(rows), "  vec.store %s %%1, %%%u, %%%u imm 0\n", name, vector, which); break;
                case WF_IR_OP_VEC_GATHER: snprintf(rows, sizeof(rows), "  %%9:%s = vec.gather %s %%1, %%%u, %%%u imm 1\n", type, name, by, which); break;
                default: snprintf(rows, sizeof(rows), "  vec.mask %%%u\n  vec.scatter %s %%1, %%%u, %%%u imm 1\n", which, name, by, vector); break;
            }
            const uint8_t got = wf_test_access_error("znver5", rows);
            *refused += want != 0u ? 1u : 0u;
            if (got != want)
            {
                fprintf(stderr, "FAIL [vector]: error %u and not %u for\n%s", (unsigned)got, (unsigned)want, rows);
                ok = false;
            }
        }
    }
    return ok;
}

// What else the verifier refuses, and a few that it has to take beside them.
static bool wf_test_access_refusals(uint32_t* refused)
{
    static const char v4[] = "x86-64-v4";
    static const char vbmi2[] = "isa=0x47fffff"; // x86-64-v4 and AVX512-VBMI2
    static const struct
    {
        const char* target;
        uint8_t err;
        const char* rows;
    } cases[] = {
        // A scatter's two rows stand in one block, and between them nothing but constants, addresses and copies.
        { v4, 0u, "  vec.mask %6\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, 0u, "  vec.mask %6\n  %9:ptr = symaddr @x\n  vec.scatter scatter.dd %9, %4, %4 imm 2\n" },
        { v4, 0u, "  vec.mask %6\n  %9:i64 = iconst 8\n  %10:ptr = ptradd %1, %9\n  vec.scatter scatter.dd %10, %4, %4 imm 2\n" },
        { v4, 0u, "  vec.mask %6\n  %9:i64 = iconst 4096\n  %10:ptr = inttoptr %9\n  vec.scatter scatter.dd %10, %4, %4 imm 2\n" },
        { v4, 0u, "  vec.mask %6\n  %9:v512 = fconst 0x1 0x2\n  %10:v512 = bitcast %4\n  %11:v512 = undef\n  vec.scatter scatter.dd %1, %9, %10 imm 2\n" },
        { v4, 0u, "  vec.mask %6\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n  vec.mask %6\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n  vec.mask %6\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.scatter scatter.dd %1, %4, %4 imm 2\n  vec.mask %6\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n  br bb1\nbb1:\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n  %9:i64 = add %0, %0\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n  %9:v512 = load %1 align 1 alias 0\n  vec.scatter scatter.dd %1, %4, %9 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n  %9:v512 = vec.bin paddd %4, %4 imm 0\n  vec.scatter scatter.dd %1, %4, %9 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n  %9:v512 = vec.gather gather.dd %1, %4, %6 imm 2\n  vec.scatter scatter.dd %1, %4, %9 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n  vec.store store.d %1, %4, %6 imm 0\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n  call @g()\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_SCATTER_PAIR, "  vec.mask %6\n  %9:ptr = alloca dyn %0 size 0 align 16\n  vec.scatter scatter.dd %9, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  vec.mask %5\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  vec.mask %6\n  vec.scatter scatter.qq %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  vec.mask %4\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  vec.mask %0\n  vec.scatter scatter.dd %1, %4, %4 imm 2\n" },
        // Immediates, flags, and one operation's name with another's row.
        { v4, 0u, "  %9:v512 = vec.gather gather.dd %1, %4, %6 imm 3\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.gather gather.dd %1, %4, %6 imm 4\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  vec.mask %6\n  vec.scatter scatter.dd %1, %4, %4 imm 4\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.load load.d %1, %6 imm 1\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  vec.store store.d %1, %4, %6 imm 1\n" },
        { v4, WF_VERIFY_ERR_FLAGS, "  %9:v512 = vec.load.volatile load.d %1, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_FLAGS, "  vec.store.volatile store.d %1, %4, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.load store.d %1, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  vec.store load.d %1, %4, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.gather scatter.dd %1, %4, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  vec.mask %6\n  vec.scatter gather.dd %1, %4, %4 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.bin load.d %4, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.load paddd %1, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.load load.d %0, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.gather gather.dd %4, %1, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  vec.store store.d %1, %6, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:k16 = vec.load load.d %1, %6 imm 0\n" },
        // compress and expand: a mask of the vector's lanes, and one type for the vectors.
        { v4, 0u, "  %9:v512 = vec.bin compress.d %4, %6 imm 0\n  %10:v256 = vec.bin expand.q %3, %5 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.bin compress.d %4, %5 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.bin compress.d %4, %4 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v256 = vec.bin compress.d %4, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.bin paddd %4, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_TYPE_MISMATCH, "  %9:v512 = vec.bin expand.d %4, %6 imm 1\n" },
        // Those of 8 and 16 bits need VBMI2.
        { v4, WF_VERIFY_ERR_FEATURES, "  %9:v512 = vec.bin compress.b %4, %8 imm 0\n" },
        { v4, WF_VERIFY_ERR_FEATURES, "  %9:v256 = vec.bin compress.w %3, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_FEATURES, "  %9:v128 = vec.bin expand.b %2, %6 imm 0\n" },
        { v4, WF_VERIFY_ERR_FEATURES, "  %9:v512 = vec.bin expand.w %4, %7 imm 0\n" },
        { vbmi2, 0u, "  %9:v512 = vec.bin compress.b %4, %8 imm 0\n  %10:v256 = vec.bin compress.w %3, %6 imm 0\n  %11:v128 = vec.bin expand.b %2, %6 imm 0\n  %12:v512 = vec.bin expand.w %4, %7 imm 0\n" },
        { "znver5", 0u, "  %9:v512 = vec.bin compress.b %4, %8 imm 0\n" },
    };
    bool ok = true;
    for (uint32_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        const uint8_t got = wf_test_access_error(cases[i].target, cases[i].rows);
        *refused += cases[i].err != 0u ? 1u : 0u;
        if (got != cases[i].err)
        {
            fprintf(stderr, "FAIL [vector]: error %u and not %u on %s for\n%s", (unsigned)got, (unsigned)cases[i].err, cases[i].target, cases[i].rows);
            ok = false;
        }
    }
    return ok;
}

// Adds to *CHECKED the accesses that were compared, and to *REFUSED the rows that the verifier must not take.
static bool test_vector_memory(uint32_t* checked, uint32_t* refused)
{
    bool ok = wf_test_random_accesses(checked);
    ok = wf_test_access_text() && ok;
    ok = wf_test_access_types(refused) && ok;
    ok = wf_test_access_refusals(refused) && ok;
    return ok;
}
