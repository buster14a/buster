// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Graft: taking the recompiled functions out of the reduced unit and patching the cached object with them
// (docs/commands/graft.md). The new object must be, byte for byte, what a compile from scratch writes.
#ifndef BUSTER_C_WAVEFRONT_GRAFT_LINK_C
#define BUSTER_C_WAVEFRONT_GRAFT_LINK_C

#define WFG_EXTRACT_OK 0
#define WFG_EXTRACT_RETRY 1
#define WFG_EXTRACT_FAIL 2

#define WFG_REF_SECTION UINT32_C(0x80000000)
#define WFG_REF_OWNED UINT32_C(0x40000000)

// --- What the recompile produced -------------------------------------------------------------------------------------

BUSTER_WF_COLD
static uint32_t wfg_mini_name(WfEngine* e, WfgCache* c, uint32_t mini_id, bool add)
{
    const uint8_t* const s = e->str_pool + e->ident_str_off[mini_id];
    const uint32_t n = e->ident_str_len[mini_id];
    uint32_t id = wfg_cache_find_name(c, s, n);
    if (id == 0u && add) id = wfg_cache_add_name(c, s, n);
    return id;
}

BUSTER_WF_COLD
static uint32_t wfg_translate_ref(WfEngine* e, WfgCache* c, const WfgRecItem* mit, uint32_t sym_idx)
{
    const WfGraft* const g = e->graft;
    uint32_t ref = 0u;
    if ((sym_idx & UINT32_C(0x80000000)) != 0u)
    {
        ref = WFG_REF_SECTION | (sym_idx & UINT32_C(0x7fffffff));
    }
    else if (sym_idx != 0u && sym_idx < e->sym_count)
    {
        const uint32_t ident = g->sym_ident[sym_idx];
        if (ident != 0u)
        {
            ref = wfg_mini_name(e, c, ident, true);
        }
        else if (sym_idx >= mit->sym0 && sym_idx < mit->sym1)
        {
            ref = WFG_REF_OWNED | (sym_idx - mit->sym0);
        }
    }
    return ref;
}

// How many items other than `it` name `name`.
static inline uint32_t wfg_other_mentions(const WfgCache* c, const WfgItem* it, uint32_t name)
{
    bool own = false;
    for (uint32_t u = 0u; u < it->use_n && !own; u += 1u) own = c->ids[it->use_off + u] == name;
    for (uint32_t u = 0u; u < it->buse_n && !own; u += 1u) own = c->ids[it->buse_off + u] == name;
    const uint32_t all = c->names[name].mentions;
    return own && all != 0u ? all - 1u : all;
}

// What the target's body left behind in the full compile against what it left in this one. Equal lists mean the
// same was left: every body that was not edited must give that, or the reduced unit did not stand in for the full
// one. An edited body may leave something else only where no other item names any of it.
BUSTER_WF_COLD
static bool wfg_extract_leaks(WfEngine* e, WfgCache* c, WfgPlan* plan, const WfgTarget* t, uint32_t mi)
{
    const WfGraft* const g = e->graft;
    const WfgItem* const it = &c->items[t->item];
    bool equal = true;
    uint32_t k = 0u;
    uint32_t m = 0u;
    while (equal)
    {
        while (k < c->nleaks && c->leaks[k].item != t->item) k += 1u;
        while (m < g->leak_count && g->leaks[m].item != mi) m += 1u;
        const bool has_old = k < c->nleaks;
        const bool has_new = m < g->leak_count;
        if (!has_old && !has_new) break;
        if (has_old != has_new)
        {
            equal = false;
        }
        else
        {
            const WfgLeak* const o = &c->leaks[k];
            const WfgRecLeak* const n = &g->leaks[m];
            equal = wfg_mini_name(e, c, n->name_id, false) == o->name && n->kind == o->kind && (n->flags | o->flags) == 0u && n->hash == o->hash;
            k += 1u;
            m += 1u;
        }
    }
    bool ok = equal;
    if (!equal && !t->edited)
    {
        plan->why = "a body that did not change left something else behind than in the full compile";
    }
    else if (!equal)
    {
        ok = true;
        for (k = 0u; k < c->nleaks && ok; k += 1u)
        {
            if (c->leaks[k].item == t->item && c->leaks[k].name < c->nnames && wfg_other_mentions(c, it, c->leaks[k].name) != 0u)
            {
                plan->why_name = c->leaks[k].name;
                ok = false;
            }
        }
        for (m = 0u; m < g->leak_count && ok; m += 1u)
        {
            if (g->leaks[m].item != mi) continue;
            const uint32_t name = wfg_mini_name(e, c, g->leaks[m].name_id, false);
            if (name != 0u && wfg_other_mentions(c, it, name) != 0u)
            {
                plan->why_name = name;
                ok = false;
            }
        }
        if (!ok) plan->why = "the edit changes something the body leaves behind for a name other items use";
    }
    return ok;
}

// Every identifier a target's tokens ended up holding: the items before the target that declare it must be in the
// environment, and a macro defined for it there must have been given. What is missing is listed for another try.
BUSTER_WF_COLD
static bool wfg_extract_missing(WfEngine* e, WfgCache* c, WfgPlan* plan, const WfgTarget* t, const WfgRecItem* mit)
{
    const WfGraft* const g = e->graft;
    const WfgItem* const it = &c->items[t->item];
    const uint32_t* const ids = (const uint32_t*)g->ids.p;
    const uint32_t* const macs = plan->macs + t->mac0;
    bool any = false;
    for (uint32_t u = 0u; u < mit->body_use_n; u += 1u)
    {
        const uint32_t name = wfg_mini_name(e, c, ids[mit->body_use_off + u], false);
        if (name == 0u) continue;
        const WfgName* const un = &c->names[name];
        bool missing = false;
        for (uint32_t d = 0u; d < un->def_n; d += 1u)
        {
            const uint32_t di = c->def_items[un->def0 + d];
            if (plan->item_is_target[di] == 0u && (t->is_inline || di < t->item) && plan->item_in_env[di] == 0u) missing = true;
        }
        if (un->mac_n != 0u)
        {
            const uint32_t m = wfg_macro_as_of(c, name, it->clock);
            if (m != UINT32_MAX && c->macros[m].kind == 1u)
            {
                bool given = false;
                for (uint32_t k = 0u; k < t->mac_n; k += 1u)
                {
                    if (macs[k] == m) given = true;
                }
                if (!given) missing = true;
            }
        }
        if (missing)
        {
            if (plan->extra == NULL) plan->extra = (uint32_t*)wfg_alloc(((uint64_t)c->h->sec[WFG_S_NAMES].cap + 64u) * sizeof(uint32_t));
            bool listed = false;
            for (uint32_t x = 0u; x < plan->extra_n; x += 1u)
            {
                if (plan->extra[x] == name) listed = true;
            }
            if (plan->extra != NULL && !listed) plan->extra[plan->extra_n++] = name;
            any = true;
        }
    }
    return any;
}

// Checks that the reduced unit compiled to exactly the targets, takes each one's fragment, and checks that the
// environment held every declaration and macro the bodies turned out to name.
BUSTER_WF_COLD
static int wfg_extract(WfEngine* e, WfgCache* c, WfgPlan* plan)
{
    WfGraft* const g = e->graft;
    int result = WFG_EXTRACT_OK;
    if (g->failed || g->dyn_unknown != 0u || e->sym_alias_count != 0u || g->escape_count != 0u || g->depth_faults != 0u)
    {
        if (getenv("WFG_DEBUG") != NULL)
        {
            fprintf(stderr, "wfg: reduced unit: failed=%d (%s) dyn_unknown=%u aliases=%u escapes=%u depth_faults=%u\n", (int)g->failed,
                    g->fail_reason != NULL ? g->fail_reason : "", g->dyn_unknown, e->sym_alias_count, g->escape_count, g->depth_faults);
        }
        plan->why = "the reduced unit used something this path does not patch";
        return WFG_EXTRACT_FAIL;
    }
    qsort(g->dyns, g->dyn_count, sizeof(WfgRecDyn), wfg_cmp_dyn);
    uint32_t ti = 0u;
    // First of all: did the environment hold what the bodies turned out to name? A body compiled without a
    // declaration it needs fails the checks below for that reason alone, and the cure is another try with it.
    bool missing = false;
    for (uint32_t mi = 0u; mi < g->item_count; mi += 1u)
    {
        const WfgRecItem* const mit = &g->items[mi];
        if (mit->kind != WFG_ITEM_FUNC && mit->kind != WFG_ITEM_INLINE) continue;
        if (mit->kind == WFG_ITEM_FUNC && e->ident_str_len[mit->name_id] > 12u &&
            memcmp(e->str_pool + e->ident_str_off[mit->name_id], "__wfg_force_", 12u) == 0)
        {
            continue;
        }
        if (ti >= plan->ntargets) break;
        if (wfg_extract_missing(e, c, plan, &plan->targets[ti], mit)) missing = true;
        ti += 1u;
    }
    if (missing)
    {
        plan->why = "the environment missed a name the body expands to";
        return WFG_EXTRACT_RETRY;
    }
    ti = 0u;
    for (uint32_t mi = 0u; mi < g->item_count && result == WFG_EXTRACT_OK; mi += 1u)
    {
        const WfgRecItem* const mit = &g->items[mi];
        // A declaration of the environment; one with a long initializer can take the engine's streaming path.
        if (mit->kind == WFG_ITEM_DECL || mit->kind == WFG_ITEM_OPAQUE) continue;
        if (mit->kind == WFG_ITEM_FUNC && e->ident_str_len[mit->name_id] > 12u &&
            memcmp(e->str_pool + e->ident_str_off[mit->name_id], "__wfg_force_", 12u) == 0)
        {
            continue;
        }
        if ((mit->kind != WFG_ITEM_FUNC && mit->kind != WFG_ITEM_INLINE) || ti >= plan->ntargets)
        {
            if (getenv("WFG_DEBUG") != NULL)
            {
                fprintf(stderr, "wfg: reduced unit item %u kind %u name %.*s is not a target (targets %u of %u matched)\n", mi, mit->kind,
                        (int)e->ident_str_len[mit->name_id], (const char*)(e->str_pool + e->ident_str_off[mit->name_id]), ti, plan->ntargets);
            }
            plan->why = "the reduced unit holds a definition that is not a target";
            result = WFG_EXTRACT_FAIL;
            break;
        }
        WfgTarget* const t = &plan->targets[ti];
        ti += 1u;
        if ((mit->kind == WFG_ITEM_INLINE) != t->is_inline || (t->is_inline && (mit->emit_seq != UINT32_MAX) != t->emits))
        {
            plan->why = "a deferred inline function gains or loses its body";
            result = WFG_EXTRACT_FAIL;
            break;
        }
        const WfgItem* const it = &c->items[t->item];
        const WfgName* const nm = &c->names[it->name];
        const bool same_name = e->ident_str_len[mit->name_id] == nm->str_len &&
                               memcmp(e->str_pool + e->ident_str_off[mit->name_id], c->text + nm->str_off, nm->str_len) == 0;
        const bool same_range = mit->lbrace_off == t->mini_body_off && mit->rbrace_off == t->mini_body_off + t->body_len - 1u;
        const bool same_sig = mit->env_len == it->env_len && memcmp(g->env.p + mit->env_off, c->text + it->env_off, it->env_len) == 0;
        if (!same_name || !same_range || !same_sig)
        {
            plan->why = !same_name ? "a target compiled under another name" : (!same_range ? "a target's body is not exactly its slice" : "a target's signature changed");
            result = WFG_EXTRACT_FAIL;
            break;
        }
        if (!wfg_extract_leaks(e, c, plan, t, mi))
        {
            result = WFG_EXTRACT_FAIL;
            break;
        }
        if ((mit->flags & (WFG_F_EXTERN | WFG_F_RAW | WFG_F_KNR | WFG_F_UNKNOWN_DYN | WFG_F_UNDECLARED | WFG_F_SHADOW)) != 0u ||
            mit->tda0 != mit->tda1 || mit->tbs0 != mit->tbs1 || (t->emits && mit->fn_sym == 0u))
        {
            if (getenv("WFG_DEBUG") != NULL)
            {
                fprintf(stderr, "wfg: target %.*s: flags %x tls %u/%u fn_sym %u emits %d\n", (int)nm->str_len, (const char*)(c->text + nm->str_off),
                        mit->flags, mit->tda1 - mit->tda0, mit->tbs1 - mit->tbs0, mit->fn_sym, (int)t->emits);
            }
            plan->why = "the new body does something that reaches past the function";
            result = WFG_EXTRACT_FAIL;
            break;
        }
        WfgFrag* const fr = &t->frag;
        memset(fr, 0, sizeof(*fr));
        t->mini_item = mi;
        const uint32_t y0 = wfg_lower_bound_dyn(g->dyns, g->dyn_count, mit->lbrace_off);
        for (uint32_t y = y0; y < g->dyn_count && g->dyns[y].off <= mit->rbrace_off; y += 1u)
        {
            const uint32_t dk = g->dyns[y].kind;
            if (dk == 1u) fr->flags |= WFG_F_LINE;
            else if ((dk == 4u || dk == 5u) && (c->h->unit_flags & WFG_UNIT_HAS_TIME) != 0u) fr->flags |= WFG_F_TIME;
            else if (dk != 2u && dk != 6u) result = WFG_EXTRACT_FAIL;
        }
        if (result != WFG_EXTRACT_OK)
        {
            plan->why = "the new body uses __COUNTER__, or __DATE__ or __TIME__ in a unit that did not";
            break;
        }
        if ((fr->flags & WFG_F_LINE) != 0u && (c->files[t->file].flags & WFG_FILE_HAS_LINE) != 0u)
        {
            plan->why = "the new body uses __LINE__ in a file with a #line directive";
            result = WFG_EXTRACT_FAIL;
            break;
        }
        if (!t->emits || t->support) goto wfg_check_names;
        const WfObjSym* const fn = &e->syms[mit->fn_sym];
        fr->mini_text0 = fn->value;
        fr->text = e->text + fn->value;
        fr->text_len = fn->size;
        fr->fn_bind = fn->bind;
        fr->fn_type = fn->type;
        uint32_t lo = 0u;
        uint32_t hi = e->reloc_count;
        while (lo < hi)
        {
            const uint32_t mid = (lo + hi) >> 1;
            if (e->relocs[mid].offset < fn->value) lo = mid + 1u;
            else hi = mid;
        }
        uint32_t nrel = 0u;
        while (lo + nrel < e->reloc_count && e->relocs[lo + nrel].offset < fn->value + fn->size) nrel += 1u;
        fr->rel = e->relocs + lo;
        fr->nrel = nrel;
        fr->mini_rod0 = mit->rod0;
        fr->rod = e->rodata + mit->rod0;
        fr->rod_len = mit->rod1 - mit->rod0;
        fr->mini_dat0 = wfg_align16(mit->dat0);
        fr->dat_len = mit->dat1 != mit->dat0 ? mit->dat1 - fr->mini_dat0 : 0u;
        fr->dat = e->data_sec + fr->mini_dat0;
        fr->mini_bss0 = wfg_align16(mit->bss0);
        fr->bss_len = mit->bss1 != mit->bss0 ? mit->bss1 - fr->mini_bss0 : 0u;
        fr->drel = e->data_relocs + mit->drel0;
        fr->ndrel = mit->drel1 - mit->drel0;
        fr->nsyms = mit->sym1 - mit->sym0;
        fr->syms = (WfgFragSym*)wfg_alloc((uint64_t)(fr->nsyms + 1u) * sizeof(WfgFragSym));
        fr->reloc_ref = (uint32_t*)wfg_alloc((uint64_t)(fr->nrel + 1u) * sizeof(uint32_t));
        fr->dreloc_ref = (uint32_t*)wfg_alloc((uint64_t)(fr->ndrel + 1u) * sizeof(uint32_t));
        if (fr->syms == NULL || fr->reloc_ref == NULL || fr->dreloc_ref == NULL)
        {
            plan->why = "out of memory";
            result = WFG_EXTRACT_FAIL;
            break;
        }
        for (uint32_t s = 0u; s < fr->nsyms && result == WFG_EXTRACT_OK; s += 1u)
        {
            const uint32_t ms = mit->sym0 + s;
            const WfObjSym* const sy = &e->syms[ms];
            WfgFragSym* const fs = &fr->syms[s];
            memset(fs, 0, sizeof(*fs));
            fs->bind = sy->bind;
            fs->type = sy->type;
            fs->shndx = sy->shndx;
            fs->size = sy->size;
            fs->str = e->str_pool + sy->name_off;
            fs->str_len = sy->name_off != 0u ? (uint32_t)strlen((const char*)fs->str) : 0u;
            const uint32_t ident = g->sym_ident[ms];
            if (ident != 0u)
            {
                fs->name = wfg_mini_name(e, c, ident, true);
                if (fs->name == 0u) result = WFG_EXTRACT_FAIL;
            }
            else if (sy->shndx == BUSTER_WF_SH_DATA)
            {
                fs->value_rel = sy->value - fr->mini_dat0;
            }
            else if (sy->shndx == BUSTER_WF_SH_BSS)
            {
                fs->value_rel = sy->value - fr->mini_bss0;
            }
            else
            {
                result = WFG_EXTRACT_FAIL;
            }
        }
        for (uint32_t r = 0u; r < fr->nrel && result == WFG_EXTRACT_OK; r += 1u)
        {
            fr->reloc_ref[r] = wfg_translate_ref(e, c, mit, fr->rel[r].sym_idx);
            if (fr->reloc_ref[r] == 0u) result = WFG_EXTRACT_FAIL;
        }
        for (uint32_t r = 0u; r < fr->ndrel && result == WFG_EXTRACT_OK; r += 1u)
        {
            fr->dreloc_ref[r] = wfg_translate_ref(e, c, mit, fr->drel[r].sym_idx);
            if (fr->dreloc_ref[r] == 0u) result = WFG_EXTRACT_FAIL;
        }
        if (result != WFG_EXTRACT_OK)
        {
            plan->why = "a symbol of the new body cannot be named";
            break;
        }

    wfg_check_names:;
        const uint32_t* const ids = (const uint32_t*)g->ids.p;
        if (t->edited)
        {
            // For the index: the names the new body holds, and what it leaves behind.
            uint32_t nleak = 0u;
            for (uint32_t k = 0u; k < g->leak_count; k += 1u) nleak += g->leaks[k].item == mi ? 1u : 0u;
            t->new_buse = (uint32_t*)wfg_alloc((uint64_t)(mit->body_use_n + 1u) * sizeof(uint32_t));
            t->new_leaks = (WfgLeak*)wfg_alloc((uint64_t)(nleak + 1u) * sizeof(WfgLeak));
            bool fits = t->new_buse != NULL && t->new_leaks != NULL;
            t->new_buse_n = 0u;
            t->new_leaks_n = 0u;
            for (uint32_t u = 0u; u < mit->body_use_n && fits; u += 1u)
            {
                const uint32_t name = wfg_mini_name(e, c, ids[mit->body_use_off + u], true);
                if (name == 0u) fits = false;
                else t->new_buse[t->new_buse_n++] = name;
            }
            for (uint32_t k = 0u; k < g->leak_count && fits; k += 1u)
            {
                if (g->leaks[k].item != mi) continue;
                const uint32_t name = wfg_mini_name(e, c, g->leaks[k].name_id, true);
                if (name == 0u) fits = false;
                else t->new_leaks[t->new_leaks_n++] = (WfgLeak){ .item = t->item, .name = name, .kind = g->leaks[k].kind, .flags = g->leaks[k].flags, .hash = g->leaks[k].hash };
            }
            if (!fits)
            {
                plan->why = "the index has no room for the new body's names";
                result = WFG_EXTRACT_FAIL;
                break;
            }
        }
    }
    if (result == WFG_EXTRACT_OK && ti != plan->ntargets)
    {
        plan->why = "a target did not compile to a function";
        result = WFG_EXTRACT_FAIL;
    }
    if (result == WFG_EXTRACT_OK)
    {
        // The targets that have bytes in the object, in lowering order.
        plan->link = (WfgTarget**)wfg_alloc((uint64_t)(plan->ntargets + 1u) * sizeof(WfgTarget*));
        plan->nlink = 0u;
        if (plan->link == NULL)
        {
            plan->why = "out of memory";
            result = WFG_EXTRACT_FAIL;
        }
        for (uint32_t k = 0u; k < plan->ntargets && result == WFG_EXTRACT_OK; k += 1u)
        {
            WfgTarget* const t = &plan->targets[k];
            if (!t->emits || t->support) continue;
            uint32_t at = plan->nlink++;
            while (at > 0u && c->items[plan->link[at - 1u]->item].order > c->items[t->item].order)
            {
                plan->link[at] = plan->link[at - 1u];
                at -= 1u;
            }
            plan->link[at] = t;
        }
    }
    return result;
}

// --- Geometry: where each item's bytes sit, in lowering order ------------------------------------------------------

typedef struct WfgGeo WfgGeo;
struct WfgGeo
{
    uint32_t n;
    uint32_t* text0;
    uint32_t* rod0;
    uint32_t* dat0;
    uint32_t* bss0;
    uint32_t* rel0;
    uint32_t* drel0;
    uint32_t* sym0;
    uint32_t text_end;
    uint32_t rod_end;
    uint32_t dat_end;
    uint32_t bss_end;
    uint32_t rel_end;
    uint32_t drel_end;
    uint32_t sym_end;
};

// The item at each position of lowering order (UINT32_MAX where none is): `item_at` has room for a position more.
BUSTER_WF_COLD
static void wfg_item_positions(const WfgCache* c, uint32_t* item_at)
{
    const uint32_t norder = c->nitems + c->h->inline_emitted;
    memset(item_at, 0xff, (size_t)(norder + 1u) * sizeof(uint32_t));
    for (uint32_t i = 0u; i < c->nitems; i += 1u)
    {
        if (c->items[i].order < norder) item_at[c->items[i].order] = i;
    }
}

// `storage`, when given, has room for seven numbers a position and one position more; else scratch memory is taken.
BUSTER_WF_COLD
static bool wfg_geo_build(const WfgCache* c, WfgGeo* geo, const uint32_t* item_at, const uint32_t* target_of, const WfgPlan* plan,
                          const uint32_t* new_nsym, uint32_t* storage)
{
    const uint32_t n = c->nitems + c->h->inline_emitted;
    geo->n = n;
    uint32_t* const all = storage != NULL ? storage : (uint32_t*)wfg_alloc_raw((uint64_t)(n + 1u) * 7u * sizeof(uint32_t)); // every entry is written below
    if (all == NULL) return false;
    geo->text0 = all;
    geo->rod0 = all + (n + 1u);
    geo->dat0 = all + 2u * (n + 1u);
    geo->bss0 = all + 3u * (n + 1u);
    geo->rel0 = all + 4u * (n + 1u);
    geo->drel0 = all + 5u * (n + 1u);
    geo->sym0 = all + 6u * (n + 1u);
    uint32_t text = 0u;
    uint32_t rod = 0u;
    uint32_t dat = 0u;
    uint32_t bss = 0u;
    uint32_t rel = 0u;
    uint32_t drel = 0u;
    uint32_t sym = 1u;
    for (uint32_t k = 0u; k < n; k += 1u)
    {
        const uint32_t i = item_at[k];
        uint32_t text_len = 0u;
        uint32_t rod_len = 0u;
        uint32_t dat_len = 0u;
        uint32_t bss_len = 0u;
        uint32_t nrel = 0u;
        uint32_t ndrel = 0u;
        uint32_t nsym = 0u;
        if (i != UINT32_MAX)
        {
            const WfgItem* const it = &c->items[i];
            const uint32_t ti = plan != NULL ? target_of[i] : UINT32_MAX;
            if (ti != UINT32_MAX)
            {
                const WfgFrag* const fr = &plan->link[ti]->frag;
                text_len = fr->text_len;
                rod_len = fr->rod_len;
                dat_len = fr->dat_len;
                bss_len = fr->bss_len;
                nrel = fr->nrel;
                ndrel = fr->ndrel;
                nsym = new_nsym[ti];
            }
            else
            {
                text_len = it->text_len;
                rod_len = it->rod_len;
                dat_len = it->dat_len;
                bss_len = it->bss_len;
                nrel = it->nrel;
                ndrel = it->ndrel;
                nsym = it->nsym;
            }
        }
        geo->text0[k] = text;
        geo->rod0[k] = rod;
        geo->rel0[k] = rel;
        geo->drel0[k] = drel;
        geo->sym0[k] = sym;
        if (dat_len != 0u) dat = wfg_align16(dat);
        geo->dat0[k] = dat;
        if (bss_len != 0u) bss = wfg_align16(bss);
        geo->bss0[k] = bss;
        text += text_len;
        rod += rod_len;
        dat += dat_len;
        bss += bss_len;
        rel += nrel;
        drel += ndrel;
        sym += nsym;
    }
    geo->text0[n] = text;
    geo->rod0[n] = rod;
    geo->dat0[n] = dat;
    geo->bss0[n] = bss;
    geo->rel0[n] = rel;
    geo->drel0[n] = drel;
    geo->sym0[n] = sym;
    geo->text_end = text;
    geo->rod_end = rod;
    geo->dat_end = dat;
    geo->bss_end = bss;
    geo->rel_end = rel;
    geo->drel_end = drel;
    geo->sym_end = sym;
    return true;
}

// The position whose range holds `addr`: the last one that starts at or before it (the first when none does). No
// branch depends on the data: the lookups of one relocation or symbol after another overlap.
static inline uint32_t wfg_owner(const uint32_t* starts, uint32_t n, uint32_t addr)
{
    const uint32_t* base = starts;
    uint32_t len = n;
    while (len > 1u)
    {
        const uint32_t half = len >> 1;
        base += base[half] <= addr ? half : 0u;
        len -= half;
    }
    return (uint32_t)(base - starts);
}

static inline int64_t wfg_reloc_bias(uint32_t type)
{
    return (type == R_X86_64_PC32 || type == R_X86_64_PLT32) ? 4 : 0;
}

// --- Patching the object ----------------------------------------------------------------------------------------------

typedef struct WfgSymEntry WfgSymEntry;
struct WfgSymEntry
{
    uint32_t old_sym;  // old creation index, 0 for a symbol that is new
    uint32_t name;     // identity
    uint32_t creator;
    uint32_t target;   // for a new symbol: the target and the index in its fragment
    uint32_t frag_sym;
    uint32_t st_name;
    uint32_t str_len;
    uint32_t elf;
    uint8_t bind;
};

// The new object is written as it is made. Bytes the old object already holds go from its mapping to the file with
// no copy in between; everything else passes through one small window.
enum
{
    WFG_STREAM_WINDOW = 1 << 16,
    WFG_STREAM_DIRECT = 1 << 14,
};

typedef struct WfgStream WfgStream;
struct WfgStream
{
    int fd;
    bool ok;
    bool hashed;
    uint32_t used;
    uint64_t at; // bytes handed over so far: the file offset of the next one
    uint8_t* mem; // when set, the object is made here and no file is written: `mem_cap` bytes of room
    uint64_t mem_cap;
    WfgHashStream hash;
    uint8_t win[WFG_STREAM_WINDOW];
};

BUSTER_WF_COLD
static void wfg_stream_write(WfgStream* s, const uint8_t* p, uint64_t n)
{
    if (s->hashed) wfg_hash_stream_update(&s->hash, p, n);
    uint64_t done = 0u;
    while (s->ok && done < n)
    {
        const ssize_t w = write(s->fd, p + done, (size_t)(n - done));
        if (w > 0) done += (uint64_t)w;
        else if (w == 0 || errno != EINTR) s->ok = false;
    }
}

static inline void wfg_stream_flush(WfgStream* s)
{
    if (s->used != 0u)
    {
        wfg_stream_write(s, s->win, s->used);
        s->used = 0u;
    }
}

static inline void wfg_stream_put(WfgStream* s, const void* p, uint64_t n)
{
    if (s->mem != NULL)
    {
        if (s->at + n <= s->mem_cap) memcpy(s->mem + s->at, p, (size_t)n);
        else s->ok = false;
        s->at += n;
        return;
    }
    s->at += n;
    if (n >= WFG_STREAM_DIRECT)
    {
        wfg_stream_flush(s);
        wfg_stream_write(s, (const uint8_t*)p, n);
    }
    else if (n != 0u)
    {
        if (s->used + n > WFG_STREAM_WINDOW) wfg_stream_flush(s);
        memcpy(s->win + s->used, p, (size_t)n);
        s->used += (uint32_t)n;
    }
}

// Room for `n` bytes (at most a window) that the caller fills in.
static inline uint8_t* wfg_stream_reserve(WfgStream* s, uint32_t n)
{
    if (s->mem != NULL)
    {
        // Out of room: the bytes go to the window, and the stream is no good.
        const bool fits = s->at + n <= s->mem_cap;
        uint8_t* const here = fits ? s->mem + s->at : s->win;
        if (!fits) s->ok = false;
        s->at += n;
        return here;
    }
    if (s->used + n > WFG_STREAM_WINDOW) wfg_stream_flush(s);
    uint8_t* const at = s->win + s->used;
    s->used += n;
    s->at += n;
    return at;
}

// Zeros up to the file offset `off`; false when the stream is already past it.
static inline bool wfg_stream_zero_to(WfgStream* s, uint64_t off)
{
    const bool ok = off >= s->at;
    while (ok && s->at < off)
    {
        const uint64_t n = off - s->at < 4096u ? off - s->at : 4096u;
        memset(wfg_stream_reserve(s, (uint32_t)n), 0, (size_t)n);
    }
    return ok;
}

typedef struct WfgRelink WfgRelink;
struct WfgRelink
{
    uint64_t out_size;
    WfgHash out_hash; // of the object written, when the caller asked for it
    uint32_t text_end; // the new object's totals
    uint32_t rod_end;
    uint32_t dat_end;
    uint32_t bss_end;
    uint32_t rel_end;
    uint32_t drel_end;
    bool syms_kept;   // no symbol was added, dropped or renumbered: `entries` is not filled in
    WfgSymEntry* entries;
    uint32_t nentries;
    uint32_t* new_nsym;
    WfgGeo old_geo;
    WfgGeo new_geo;
    uint32_t* item_at;
    uint32_t* target_of;
    uint32_t* moved_from; // items that lost a symbol to an earlier target
    uint32_t moved_n;
};

// Where a recompiled function's relocations point, in the new object's terms.
typedef struct WfgRelocCtx WfgRelocCtx;
struct WfgRelocCtx
{
    const WfgCache* c;
    const WfgFrag* fr;
    uint32_t start[5];          // by section number (1 text .. 4 bss): where the function's bytes start in the new object
    const uint32_t* elf_of_old; // a symbol's old number to its new one; NULL when no symbol changed its number
    const WfgSymEntry* entries; // the new object's symbols in creation order, to find a new one by its name; NULL when none is new
    uint32_t nentries;
};

// The symbol and addend of one relocation of a recompiled function, in the new object's terms.
BUSTER_WF_COLD
static const char* wfg_frag_reloc(const WfgRelocCtx* x, const WfObjReloc* mr, uint32_t ref, Elf64_Rela* e2)
{
    const WfgFrag* const fr = x->fr;
    const char* why = NULL;
    uint32_t nsym = 0u;
    e2->r_addend = mr->addend;
    if ((ref & WFG_REF_SECTION) != 0u)
    {
        nsym = ref & ~WFG_REF_SECTION;
        const int64_t target = (int64_t)mr->addend + wfg_reloc_bias(mr->type);
        if (nsym == BUSTER_WF_SH_RODATA && target >= (int64_t)fr->mini_rod0 && target <= (int64_t)fr->mini_rod0 + fr->rod_len)
        {
            e2->r_addend += (int64_t)x->start[BUSTER_WF_SH_RODATA] - (int64_t)fr->mini_rod0;
        }
        else if (nsym == BUSTER_WF_SH_TEXT && target >= (int64_t)fr->mini_text0 && target <= (int64_t)fr->mini_text0 + fr->text_len)
        {
            e2->r_addend += (int64_t)x->start[BUSTER_WF_SH_TEXT] - (int64_t)fr->mini_text0;
        }
        else if (nsym == BUSTER_WF_SH_DATA && fr->dat_len != 0u && target >= (int64_t)fr->mini_dat0 && target <= (int64_t)fr->mini_dat0 + fr->dat_len)
        {
            e2->r_addend += (int64_t)x->start[BUSTER_WF_SH_DATA] - (int64_t)fr->mini_dat0;
        }
        else if (nsym == BUSTER_WF_SH_BSS && fr->bss_len != 0u && target >= (int64_t)fr->mini_bss0 && target <= (int64_t)fr->mini_bss0 + fr->bss_len)
        {
            e2->r_addend += (int64_t)x->start[BUSTER_WF_SH_BSS] - (int64_t)fr->mini_bss0;
        }
        else
        {
            why = "the new body points at section bytes outside its own";
        }
    }
    else if ((ref & WFG_REF_OWNED) != 0u)
    {
        const uint32_t f = ref & ~WFG_REF_OWNED;
        nsym = f < fr->nsyms ? fr->frag_elf[f] : 0u;
    }
    else
    {
        const uint32_t old_sym = x->c->names[ref].sym;
        if (old_sym != 0u)
        {
            const uint32_t elf = x->c->syms[old_sym].elf;
            nsym = x->elf_of_old != NULL ? x->elf_of_old[elf] : elf;
        }
        else
        {
            for (uint32_t q = 0u; q < x->nentries; q += 1u)
            {
                if (x->entries[q].old_sym == 0u && x->entries[q].name == ref) nsym = x->entries[q].elf;
            }
        }
    }
    if (why == NULL && nsym == 0u) why = "the new body names a symbol the object does not have";
    e2->r_info = ELF64_R_INFO(nsym, mr->type);
    return why;
}

// The old object's layout, as wf_build_elf writes it, checked against the index.
typedef struct WfgOldObj WfgOldObj;
struct WfgOldObj
{
    const Elf64_Ehdr* eh;
    const Elf64_Shdr* sh;
    uint32_t shnum;
    uint32_t sh_drel;
    uint32_t sh_tdata;
    uint32_t sh_tbss;
    uint32_t tdata_size;
    uint32_t nsym_elf;
};

// NULL when the object is one this path can patch; else why not.
BUSTER_WF_COLD
static const char* wfg_old_object(const uint8_t* old, uint64_t old_size, const WfgHeader* h, WfgOldObj* o)
{
    const char* why = NULL;
    memset(o, 0, sizeof(*o));
    if (old_size < sizeof(Elf64_Ehdr))
    {
        why = "the cached object is truncated";
    }
    else
    {
        o->eh = (const Elf64_Ehdr*)old;
        if (o->eh->e_shoff + (uint64_t)o->eh->e_shnum * sizeof(Elf64_Shdr) > old_size || o->eh->e_shnum < BUSTER_WF_SH_COUNT)
        {
            why = "the cached object's section table is out of range";
        }
    }
    if (why == NULL)
    {
        o->sh = (const Elf64_Shdr*)(old + o->eh->e_shoff);
        o->shnum = o->eh->e_shnum;
        for (uint32_t s = BUSTER_WF_SH_COUNT; s < o->shnum && why == NULL; s += 1u)
        {
            if (o->sh[s].sh_type == SHT_RELA && o->sh[s].sh_info == BUSTER_WF_SH_DATA) o->sh_drel = s;
            else if (o->sh[s].sh_type == SHT_PROGBITS && (o->sh[s].sh_flags & SHF_TLS) != 0u) o->sh_tdata = s;
            else if (o->sh[s].sh_type == SHT_NOBITS && (o->sh[s].sh_flags & SHF_TLS) != 0u) o->sh_tbss = s;
            else why = "the cached object has a section this path does not know";
        }
        for (uint32_t s = 1u; s < o->shnum && why == NULL; s += 1u)
        {
            if (o->sh[s].sh_type != SHT_NOBITS && (o->sh[s].sh_offset > old_size || o->sh[s].sh_size > old_size - o->sh[s].sh_offset))
            {
                why = "a section of the cached object is out of range";
            }
        }
    }
    if (why == NULL)
    {
        const Elf64_Shdr* const sh = o->sh;
        o->tdata_size = o->sh_tdata != 0u ? (uint32_t)sh[o->sh_tdata].sh_size : 0u;
        o->nsym_elf = (uint32_t)(sh[BUSTER_WF_SH_SYMTAB].sh_size / sizeof(Elf64_Sym));
        if (sh[BUSTER_WF_SH_TEXT].sh_size != h->text_size || sh[BUSTER_WF_SH_RODATA].sh_size != h->rodata_size ||
            sh[BUSTER_WF_SH_DATA].sh_size != h->data_size || sh[BUSTER_WF_SH_BSS].sh_size != h->bss_size ||
            sh[BUSTER_WF_SH_RELA].sh_size != (uint64_t)h->nrel * sizeof(Elf64_Rela) ||
            (o->sh_drel != 0u ? sh[o->sh_drel].sh_size : 0u) != (uint64_t)h->ndrel * sizeof(Elf64_Rela) || o->nsym_elf != h->nsym + 4u)
        {
            why = "the cached object does not match its index";
        }
    }
    return why;
}

// The whole new object, made from the old one and the recompiled functions: written to `out_fd` as it is made, or,
// when `mem` is given, made there (`mem_cap` bytes of room) with no file written.
BUSTER_WF_COLD
static bool wfg_relink(WfgCache* c, WfgPlan* plan, const uint8_t* old, uint64_t old_size, int out_fd, uint8_t* mem, uint64_t mem_cap, bool want_hash,
                       WfgRelink* rl)
{
    const WfgHeader* const h = c->h;
    const uint32_t norder = c->nitems + h->inline_emitted;
    memset(rl, 0, sizeof(*rl));
#define WFG_RELINK_FAIL(msg) do { plan->why = (msg); return false; } while (0)

    // The old object, as wf_build_elf lays it out.
    WfgOldObj oo;
    {
        const char* const bad = wfg_old_object(old, old_size, h, &oo);
        if (bad != NULL) WFG_RELINK_FAIL(bad);
    }
    const Elf64_Ehdr* const oeh = oo.eh;
    const Elf64_Shdr* const osh = oo.sh;
    const uint32_t shnum = oo.shnum;
    const uint32_t sh_drel = oo.sh_drel;
    const uint32_t sh_tdata = oo.sh_tdata;
    const uint32_t sh_tbss = oo.sh_tbss;
    const uint32_t tdata_size = oo.tdata_size;
    const uint8_t* const o_text = old + osh[BUSTER_WF_SH_TEXT].sh_offset;
    const uint8_t* const o_rod = old + osh[BUSTER_WF_SH_RODATA].sh_offset;
    const uint8_t* const o_dat = old + osh[BUSTER_WF_SH_DATA].sh_offset;
    const Elf64_Rela* const o_rel = (const Elf64_Rela*)(old + osh[BUSTER_WF_SH_RELA].sh_offset);
    const Elf64_Rela* const o_drel = sh_drel != 0u ? (const Elf64_Rela*)(old + osh[sh_drel].sh_offset) : NULL;
    const Elf64_Sym* const o_sym = (const Elf64_Sym*)(old + osh[BUSTER_WF_SH_SYMTAB].sh_offset);
    const char* const o_str = (const char*)(old + osh[BUSTER_WF_SH_STRTAB].sh_offset);
    const uint32_t o_nsym_elf = oo.nsym_elf;

    // Items by position in lowering order, and targets by item.
    rl->item_at = (uint32_t*)wfg_alloc_raw((uint64_t)(norder + 1u) * sizeof(uint32_t));
    rl->target_of = (uint32_t*)wfg_alloc_raw((uint64_t)(c->nitems + 1u) * sizeof(uint32_t));
    rl->new_nsym = (uint32_t*)wfg_alloc((uint64_t)(plan->nlink + 1u) * sizeof(uint32_t));
    if (rl->item_at == NULL || rl->target_of == NULL || rl->new_nsym == NULL) WFG_RELINK_FAIL("out of memory");
    if (c->item_at != NULL) memcpy(rl->item_at, c->item_at, (size_t)(norder + 1u) * sizeof(uint32_t));
    else wfg_item_positions(c, rl->item_at);
    memset(rl->target_of, 0xff, (size_t)(c->nitems + 1u) * sizeof(uint32_t));
    for (uint32_t t = 0u; t < plan->nlink; t += 1u) rl->target_of[plan->link[t]->item] = t;
    if (c->geo != NULL) rl->old_geo = *c->geo;
    else if (!wfg_geo_build(c, &rl->old_geo, rl->item_at, rl->target_of, NULL, NULL, NULL)) WFG_RELINK_FAIL("out of memory");
    const WfgGeo* const og = &rl->old_geo;
    if (og->text_end != h->text_size || og->rod_end != h->rodata_size || og->dat_end != h->data_size || og->bss_end != h->bss_size ||
        og->rel_end != h->nrel || og->drel_end != h->ndrel || og->sym_end > h->nsym)
    {
        if (getenv("WFG_DEBUG") != NULL)
        {
            fprintf(stderr, "wfg: geo text %u/%u rod %u/%u dat %u/%u bss %u/%u rel %u/%u drel %u/%u sym %u/%u\n", og->text_end, h->text_size,
                    og->rod_end, h->rodata_size, og->dat_end, h->data_size, og->bss_end, h->bss_size, og->rel_end, h->nrel, og->drel_end,
                    h->ndrel, og->sym_end, h->nsym);
        }
        WFG_RELINK_FAIL("the index's lengths do not add up to the object");
    }

    // Symbols, in creation order: each target's group is replaced by what the recompile created.
    const uint32_t entry_cap = h->nsym + 16u;
    uint32_t extra_syms = 0u;
    for (uint32_t t = 0u; t < plan->nlink; t += 1u) extra_syms += plan->link[t]->frag.nsyms;
    rl->moved_from = (uint32_t*)wfg_alloc((uint64_t)(extra_syms + 1u) * sizeof(uint32_t));
    if (rl->moved_from == NULL) WFG_RELINK_FAIL("out of memory");
    WfgSymEntry* const en = (WfgSymEntry*)wfg_alloc_raw((uint64_t)(entry_cap + extra_syms) * sizeof(WfgSymEntry));
    uint8_t* const sym_state = (uint8_t*)wfg_alloc_raw((uint64_t)h->nsym + 64u); // 1: taken into an earlier target's group
    if (en == NULL || sym_state == NULL) WFG_RELINK_FAIL("out of memory");
    memset(sym_state, 0, (size_t)h->nsym + 64u);
    uint32_t ne = 0u;
    uint32_t s = 1u;
    uint32_t next_target = 0u;
    while (s < h->nsym || next_target < plan->nlink)
    {
        // Does a target's group start here?
        if (next_target < plan->nlink)
        {
            WfgTarget* const t = plan->link[next_target];
            const uint32_t pos = c->items[t->item].order;
            if (og->sym0[pos] == s || s >= h->nsym)
            {
                if (og->sym0[pos] != s) WFG_RELINK_FAIL("a target's symbols are not where the index says");
                const uint32_t old_n = c->items[t->item].nsym;
                WfgFrag* const fr = &t->frag;
                uint32_t group = 0u;
                for (uint32_t f = 0u; f < fr->nsyms; f += 1u)
                {
                    WfgFragSym* const fs = &fr->syms[f];
                    WfgSymEntry e2;
                    memset(&e2, 0, sizeof(e2));
                    e2.creator = t->item;
                    e2.target = next_target;
                    e2.frag_sym = f;
                    if (fs->name != 0u)
                    {
                        const uint32_t old_sym = c->names[fs->name].sym;
                        if (old_sym != 0u && old_sym < s) continue; // created before this function
                        e2.name = fs->name;
                        if (old_sym == 0u)
                        {
                            const WfgName* const sn = &c->names[fs->name];
                            for (uint32_t d = 0u; d < sn->def_n; d += 1u)
                            {
                                const uint32_t dk = c->items[c->def_items[sn->def0 + d]].kind;
                                if (dk == WFG_ITEM_INLINE || dk == WFG_ITEM_FUNC) WFG_RELINK_FAIL("the new body refers to a function this object does not hold yet");
                            }
                        }
                        if (old_sym != 0u)
                        {
                            e2.old_sym = old_sym;
                            sym_state[old_sym] = 1u;
                            fs->old_sym = old_sym;
                            const uint32_t was = c->syms[old_sym].creator;
                            if (was != t->item && was != WFG_NO_ITEM) rl->moved_from[rl->moved_n++] = was;
                        }
                    }
                    en[ne++] = e2;
                    group += 1u;
                }
                // What the old body created and the new one does not: it may go only if nothing else names it.
                for (uint32_t k = 0u; k < old_n; k += 1u)
                {
                    const uint32_t os = s + k;
                    if (c->syms[os].name != 0u && sym_state[os] == 0u)
                    {
                        const uint32_t elf = c->syms[os].elf;
                        if (o_sym[elf].st_shndx != SHN_UNDEF) WFG_RELINK_FAIL("a symbol the old body created is defined elsewhere");
                        const uint32_t r0 = og->rel0[pos];
                        const uint32_t r1 = r0 + c->items[t->item].nrel;
                        for (uint32_t r = 0u; r < h->nrel; r += 1u)
                        {
                            if ((r < r0 || r >= r1) && ELF64_R_SYM(o_rel[r].r_info) == elf)
                            {
                                WFG_RELINK_FAIL("a symbol the old body created is still used elsewhere");
                            }
                        }
                        for (uint32_t r = 0u; r < h->ndrel; r += 1u)
                        {
                            if (ELF64_R_SYM(o_drel[r].r_info) == elf) WFG_RELINK_FAIL("a symbol the old body created is still used by data");
                        }
                        sym_state[os] = 2u;
                    }
                    else if (c->syms[os].name == 0u)
                    {
                        sym_state[os] = 2u;
                    }
                }
                rl->new_nsym[next_target] = group;
                s += old_n;
                next_target += 1u;
                continue;
            }
        }
        if (s >= h->nsym) break;
        if (sym_state[s] == 0u)
        {
            WfgSymEntry e2;
            memset(&e2, 0, sizeof(e2));
            e2.old_sym = s;
            e2.name = c->syms[s].name;
            e2.creator = c->syms[s].creator;
            e2.target = UINT32_MAX;
            en[ne++] = e2;
        }
        s += 1u;
    }
    rl->entries = en;
    rl->nentries = ne;

    if (!wfg_geo_build(c, &rl->new_geo, rl->item_at, rl->target_of, plan, rl->new_nsym, NULL)) WFG_RELINK_FAIL("out of memory");
    const WfgGeo* const ng = &rl->new_geo;

    // Binding, final index and name offset of every symbol.
    uint32_t nlocal = 0u;
    uint32_t strtab_size = 1u;
    for (uint32_t k = 0u; k < ne; k += 1u)
    {
        WfgSymEntry* const e2 = &en[k];
        uint32_t name_len = 0u;
        if (e2->old_sym != 0u)
        {
            const Elf64_Sym* const os = &o_sym[c->syms[e2->old_sym].elf];
            e2->bind = (uint8_t)ELF64_ST_BIND(os->st_info);
            name_len = os->st_name != 0u ? (uint32_t)strlen(o_str + os->st_name) : 0u;
            if (e2->target != UINT32_MAX && c->items[plan->link[e2->target]->item].name == e2->name)
            {
                e2->bind = (uint8_t)plan->link[e2->target]->frag.fn_bind;
            }
        }
        else
        {
            const WfgFragSym* const fs = &plan->link[e2->target]->frag.syms[e2->frag_sym];
            e2->bind = fs->bind;
            name_len = fs->str_len;
        }
        if (e2->bind == STB_LOCAL) nlocal += 1u;
        e2->st_name = name_len != 0u ? strtab_size : 0u;
        e2->str_len = name_len;
        if (name_len != 0u) strtab_size += name_len + 1u;
    }
    const uint32_t total_syms = 5u + ne;
    uint32_t lpos = 5u;
    uint32_t gpos = 5u + nlocal;
    uint32_t* const elf_of_old = (uint32_t*)wfg_alloc_raw((uint64_t)(o_nsym_elf + 16u) * sizeof(uint32_t));
    if (elf_of_old == NULL) WFG_RELINK_FAIL("out of memory");
    memset(elf_of_old, 0, (size_t)(o_nsym_elf + 16u) * sizeof(uint32_t));
    for (uint32_t k = 0u; k < 5u; k += 1u) elf_of_old[k] = k;
    for (uint32_t t = 0u; t < plan->nlink; t += 1u)
    {
        WfgFrag* const fr = &plan->link[t]->frag;
        fr->frag_elf = (uint32_t*)wfg_alloc((uint64_t)(fr->nsyms + 1u) * sizeof(uint32_t));
        if (fr->frag_elf == NULL) WFG_RELINK_FAIL("out of memory");
    }
    for (uint32_t k = 0u; k < ne; k += 1u)
    {
        en[k].elf = en[k].bind == STB_LOCAL ? lpos++ : gpos++;
        if (en[k].old_sym != 0u) elf_of_old[c->syms[en[k].old_sym].elf] = en[k].elf;
        else plan->link[en[k].target]->frag.frag_elf[en[k].frag_sym] = en[k].elf; // a new symbol: the fragment's own
    }
    // Before the first target nothing moves, and after the last one everything in a section moves by one amount: only
    // an address between the two (the targets' own bytes, and what lies between targets) needs its owner looked up.
    const uint32_t first_pos = plan->nlink != 0u ? c->items[plan->link[0]->item].order : norder;
    const uint32_t after_pos = plan->nlink != 0u ? c->items[plan->link[plan->nlink - 1u]->item].order + 1u : norder;
    const int64_t sec_floor[8] = { INT64_MAX, (int64_t)og->text0[first_pos], (int64_t)og->rod0[first_pos], (int64_t)og->dat0[first_pos],
                                   (int64_t)og->bss0[first_pos], INT64_MAX, INT64_MAX, INT64_MAX };
    const int64_t sec_ceil[8] = { INT64_MAX, (int64_t)og->text0[after_pos], (int64_t)og->rod0[after_pos], (int64_t)og->dat0[after_pos],
                                  (int64_t)og->bss0[after_pos], INT64_MAX, INT64_MAX, INT64_MAX };
    const int64_t sec_shift[8] = { 0, (int64_t)ng->text0[after_pos] - (int64_t)og->text0[after_pos], (int64_t)ng->rod0[after_pos] - (int64_t)og->rod0[after_pos],
                                   (int64_t)ng->dat0[after_pos] - (int64_t)og->dat0[after_pos], (int64_t)ng->bss0[after_pos] - (int64_t)og->bss0[after_pos],
                                   0, 0, 0 };

    // The new file's layout.
    const bool has_drel = sh_drel != 0u;
    if ((ng->drel_end != 0u) != has_drel) WFG_RELINK_FAIL("the object gains or loses its data relocations");
    const uint32_t text_off = 64u;
    const uint32_t rodata_off = wfg_align16(text_off + ng->text_end);
    const uint32_t data_off = wfg_align16(rodata_off + ng->rod_end);
    const uint32_t tdata_off = wfg_align16(data_off + ng->dat_end);
    const uint32_t rela_off = (tdata_off + tdata_size + 7u) & ~7u;
    const uint32_t rela_size = ng->rel_end * (uint32_t)sizeof(Elf64_Rela);
    const uint32_t data_rela_off = (rela_off + rela_size + 7u) & ~7u;
    const uint32_t data_rela_size = ng->drel_end * (uint32_t)sizeof(Elf64_Rela);
    const uint32_t symtab_off = (data_rela_off + data_rela_size + 7u) & ~7u;
    const uint32_t symtab_size = total_syms * (uint32_t)sizeof(Elf64_Sym);
    const uint32_t strtab_off = symtab_off + symtab_size;
    const uint32_t shstrtab_size = (uint32_t)osh[BUSTER_WF_SH_SHSTRTAB].sh_size;
    const uint32_t comment_size = (uint32_t)osh[BUSTER_WF_SH_COMMENT].sh_size;
    const uint32_t shstrtab_off = strtab_off + strtab_size;
    const uint32_t comment_off = shstrtab_off + shstrtab_size;
    const uint32_t shdr_off = (comment_off + comment_size + 7u) & ~7u;
    const uint64_t total = (uint64_t)shdr_off + (uint64_t)shnum * sizeof(Elf64_Shdr);
    rl->out_size = total;
    static WfgStream stream;
    WfgStream* const out = &stream;
    out->fd = out_fd;
    out->ok = true;
    out->hashed = want_hash && mem == NULL;
    out->used = 0u;
    out->at = 0u;
    out->mem = mem;
    out->mem_cap = mem_cap;
    if (out->hashed) wfg_hash_stream_begin(&out->hash, total);

    {
        Elf64_Ehdr eh = *oeh;
        eh.e_shoff = shdr_off;
        wfg_stream_put(out, &eh, sizeof(eh));
    }

    // Section bytes: runs of items that did not change go out whole.
    for (uint32_t pass = 0u; pass < 2u; pass += 1u)
    {
        const uint8_t* const o_base = pass == 0u ? o_text : o_rod;
        const uint32_t* const o0 = pass == 0u ? og->text0 : og->rod0;
        uint32_t run = 0u;
        for (uint32_t t = 0u; t <= plan->nlink; t += 1u)
        {
            const uint32_t pos = t < plan->nlink ? c->items[plan->link[t]->item].order : norder;
            wfg_stream_put(out, o_base + o0[run], o0[pos] - o0[run]); // unchanged positions [run, pos)
            if (t < plan->nlink)
            {
                const WfgFrag* const fr = &plan->link[t]->frag;
                if (pass == 0u) wfg_stream_put(out, fr->text, fr->text_len);
                else wfg_stream_put(out, fr->rod, fr->rod_len);
                run = pos + 1u;
            }
        }
        if (!wfg_stream_zero_to(out, pass == 0u ? rodata_off : data_off)) WFG_RELINK_FAIL("the new object's sections do not line up");
    }
    for (uint32_t k = 0u; k < norder; k += 1u)
    {
        const uint32_t i = rl->item_at[k];
        if (i == UINT32_MAX) continue;
        const uint32_t ti = rl->target_of[i];
        const uint32_t dlen = ti != UINT32_MAX ? plan->link[ti]->frag.dat_len : c->items[i].dat_len;
        if (dlen == 0u) continue;
        if (!wfg_stream_zero_to(out, (uint64_t)data_off + ng->dat0[k])) WFG_RELINK_FAIL("the new object's data does not line up");
        wfg_stream_put(out, ti != UINT32_MAX ? plan->link[ti]->frag.dat : o_dat + og->dat0[k], dlen);
    }
    if (!wfg_stream_zero_to(out, tdata_off)) WFG_RELINK_FAIL("the new object's data does not line up");
    if (tdata_size != 0u) wfg_stream_put(out, old + osh[sh_tdata].sh_offset, tdata_size);
    if (!wfg_stream_zero_to(out, rela_off)) WFG_RELINK_FAIL("the new object's relocations do not line up");

    // Relocations of .text, then of .data. An item that did not change keeps its entries but for where they sit, the
    // symbols' new numbers, and section-relative addends that point at bytes that moved; a chunk with one of the last
    // (or anything unusual) is done again entry by entry.
    for (uint32_t pass = 0u; pass < (has_drel ? 2u : 1u); pass += 1u)
    {
        const Elf64_Rela* const o_rels = pass == 0u ? o_rel : o_drel;
        const uint32_t* const o_r0 = pass == 0u ? og->rel0 : og->drel0;
        const uint32_t* const o_at = pass == 0u ? og->text0 : og->dat0;
        const uint32_t* const n_at = pass == 0u ? ng->text0 : ng->dat0;
        uint32_t w = 0u;
        for (uint32_t k = 0u; k < norder; k += 1u)
        {
            const uint32_t i = rl->item_at[k];
            if (i == UINT32_MAX) continue;
            const uint32_t ti = rl->target_of[i];
            if (ti == UINT32_MAX)
            {
                const int64_t d_at = (int64_t)n_at[k] - (int64_t)o_at[k];
                const uint32_t r1 = o_r0[k] + (pass == 0u ? c->items[i].nrel : c->items[i].ndrel);
                uint32_t r = o_r0[k];
                while (r < r1)
                {
                    const uint32_t n = r1 - r < 1024u ? r1 - r : 1024u;
                    uint8_t* const dst = wfg_stream_reserve(out, n * (uint32_t)sizeof(Elf64_Rela));
                    uint64_t slow = 0u;
                    for (uint32_t q = 0u; q < n; q += 1u)
                    {
                        Elf64_Rela e2 = o_rels[r + q];
                        const uint32_t sym = (uint32_t)ELF64_R_SYM(e2.r_info);
                        const uint32_t type = (uint32_t)ELF64_R_TYPE(e2.r_info);
                        const uint32_t is_sec = (sym - 1u) < 4u ? 1u : 0u;
                        const uint32_t nsym = elf_of_old[sym < o_nsym_elf ? sym : 0u];
                        const uint32_t sec = is_sec != 0u ? sym : 0u;
                        const int64_t target = e2.r_addend + wfg_reloc_bias(type);
                        const bool past = target >= sec_ceil[sec];
                        slow |= (uint64_t)(nsym == 0u) | (uint64_t)(is_sec & (uint32_t)((target >= sec_floor[sec] && !past) || target < 0));
                        e2.r_offset = (uint64_t)((int64_t)e2.r_offset + d_at);
                        e2.r_addend += past ? sec_shift[sec] : 0;
                        e2.r_info = ELF64_R_INFO(nsym, type);
                        memcpy(dst + (size_t)q * sizeof(Elf64_Rela), &e2, sizeof(e2));
                    }
                    for (uint32_t q = 0u; q < n && slow != 0u; q += 1u)
                    {
                        Elf64_Rela e2 = o_rels[r + q];
                        e2.r_offset = (uint64_t)((int64_t)e2.r_offset + d_at);
                        const uint32_t sym = (uint32_t)ELF64_R_SYM(e2.r_info);
                        const uint32_t type = (uint32_t)ELF64_R_TYPE(e2.r_info);
                        if (sym >= 1u && sym <= 4u)
                        {
                            const int64_t target = e2.r_addend + wfg_reloc_bias(type);
                            if (target < 0) WFG_RELINK_FAIL("a section-relative relocation points before its section");
                            const uint32_t* const ostart = sym == 1u ? og->text0 : (sym == 2u ? og->rod0 : (sym == 3u ? og->dat0 : og->bss0));
                            const uint32_t* const nstart = sym == 1u ? ng->text0 : (sym == 2u ? ng->rod0 : (sym == 3u ? ng->dat0 : ng->bss0));
                            const uint32_t own = wfg_owner(ostart, norder, (uint32_t)target);
                            const uint32_t oi = rl->item_at[own];
                            if (oi != UINT32_MAX && rl->target_of[oi] != UINT32_MAX && (pass != 0u || own != k))
                            {
                                WFG_RELINK_FAIL(pass == 0u ? "another item points into a target's bytes" : "data points into a target's bytes");
                            }
                            e2.r_addend += (int64_t)nstart[own] - (int64_t)ostart[own];
                        }
                        else
                        {
                            const uint32_t nsym = sym < o_nsym_elf ? elf_of_old[sym] : 0u;
                            if (nsym == 0u) WFG_RELINK_FAIL(pass == 0u ? "a relocation names a symbol that is gone" : "a data relocation names a symbol that is gone");
                            e2.r_info = ELF64_R_INFO(nsym, type);
                        }
                        memcpy(dst + (size_t)q * sizeof(Elf64_Rela), &e2, sizeof(e2));
                    }
                    r += n;
                    w += n;
                }
            }
            else
            {
                const WfgFrag* const fr = &plan->link[ti]->frag;
                const uint32_t n = pass == 0u ? fr->nrel : fr->ndrel;
                const WfgRelocCtx x = {
                    .c = c,
                    .fr = fr,
                    .start = { 0u, ng->text0[k], ng->rod0[k], ng->dat0[k], ng->bss0[k] },
                    .elf_of_old = elf_of_old,
                    .entries = en,
                    .nentries = ne,
                };
                for (uint32_t r = 0u; r < n; r += 1u)
                {
                    const WfObjReloc* const mr = pass == 0u ? &fr->rel[r] : &fr->drel[r];
                    Elf64_Rela e2;
                    if (pass == 0u)
                    {
                        e2.r_offset = (uint64_t)ng->text0[k] + (uint64_t)(mr->offset - fr->mini_text0);
                    }
                    else
                    {
                        if (mr->offset < fr->mini_dat0 || mr->offset >= fr->mini_dat0 + fr->dat_len) WFG_RELINK_FAIL("a static's relocation lies outside the body's data");
                        e2.r_offset = (uint64_t)ng->dat0[k] + (uint64_t)(mr->offset - fr->mini_dat0);
                    }
                    const char* const bad = wfg_frag_reloc(&x, mr, pass == 0u ? fr->reloc_ref[r] : fr->dreloc_ref[r], &e2);
                    if (bad != NULL) WFG_RELINK_FAIL(bad);
                    wfg_stream_put(out, &e2, sizeof(e2));
                    w += 1u;
                }
            }
        }
        if (w != (pass == 0u ? ng->rel_end : ng->drel_end)) WFG_RELINK_FAIL(pass == 0u ? "relocation count mismatch" : "data relocation count mismatch");
        if (!wfg_stream_zero_to(out, pass == 0u ? data_rela_off : symtab_off)) WFG_RELINK_FAIL("the new object's tables do not line up");
    }
    if (!wfg_stream_zero_to(out, symtab_off)) WFG_RELINK_FAIL("the new object's tables do not line up");

    // Symbol table: the five fixed entries, the local symbols in creation order, then the others.
    wfg_stream_put(out, o_sym, 5u * sizeof(Elf64_Sym));
    for (uint32_t pass = 0u; pass < 2u; pass += 1u)
    {
        for (uint32_t k = 0u; k < ne; k += 1u)
        {
            const WfgSymEntry* const e2 = &en[k];
            if ((e2->bind == STB_LOCAL) != (pass == 0u)) continue;
            Elf64_Sym sy;
            if (e2->old_sym != 0u)
            {
                sy = o_sym[c->syms[e2->old_sym].elf];
                sy.st_name = e2->st_name;
                const uint32_t shndx = sy.st_shndx;
                if (shndx >= BUSTER_WF_SH_TEXT && shndx <= BUSTER_WF_SH_BSS)
                {
                    const uint32_t* const ostart = shndx == 1u ? og->text0 : (shndx == 2u ? og->rod0 : (shndx == 3u ? og->dat0 : og->bss0));
                    const uint32_t* const nstart = shndx == 1u ? ng->text0 : (shndx == 2u ? ng->rod0 : (shndx == 3u ? ng->dat0 : ng->bss0));
                    if ((int64_t)sy.st_value >= sec_ceil[shndx])
                    {
                        sy.st_value = (uint64_t)((int64_t)sy.st_value + sec_shift[shndx]);
                    }
                    else if ((int64_t)sy.st_value >= sec_floor[shndx])
                    {
                        const uint32_t own = wfg_owner(ostart, norder, (uint32_t)sy.st_value);
                        const uint32_t oi = rl->item_at[own];
                        const uint32_t ti = oi != UINT32_MAX ? rl->target_of[oi] : UINT32_MAX;
                        if (ti != UINT32_MAX)
                        {
                            if (shndx != BUSTER_WF_SH_TEXT || c->items[oi].name != e2->name || sy.st_value != og->text0[own])
                            {
                                WFG_RELINK_FAIL("a symbol other than the function sits in a target's bytes");
                            }
                            sy.st_value = ng->text0[own];
                            sy.st_size = plan->link[ti]->frag.text_len;
                            sy.st_info = ELF64_ST_INFO(plan->link[ti]->frag.fn_bind, plan->link[ti]->frag.fn_type);
                        }
                        else
                        {
                            sy.st_value = (uint64_t)((int64_t)sy.st_value + (int64_t)nstart[own] - (int64_t)ostart[own]);
                        }
                    }
                }
                else if (shndx != SHN_UNDEF && shndx != SHN_ABS && shndx != sh_tdata && shndx != sh_tbss)
                {
                    WFG_RELINK_FAIL("a symbol sits in a section this path does not move");
                }
            }
            else
            {
                const WfgTarget* const t = plan->link[e2->target];
                const WfgFragSym* const fs = &t->frag.syms[e2->frag_sym];
                const uint32_t pos = c->items[t->item].order;
                memset(&sy, 0, sizeof(sy));
                sy.st_name = e2->st_name;
                sy.st_info = ELF64_ST_INFO(fs->bind, fs->type);
                sy.st_other = STV_DEFAULT;
                sy.st_shndx = fs->shndx;
                sy.st_size = fs->size;
                if (fs->name != 0u)
                {
                    if (fs->shndx == BUSTER_WF_SH_TEXT && c->items[t->item].name == fs->name)
                    {
                        sy.st_value = ng->text0[pos];
                        sy.st_size = t->frag.text_len;
                    }
                    else if (fs->shndx != SHN_UNDEF)
                    {
                        WFG_RELINK_FAIL("the new body defines a symbol that is not its own");
                    }
                }
                else if (fs->shndx == BUSTER_WF_SH_DATA)
                {
                    sy.st_value = (uint64_t)ng->dat0[pos] + fs->value_rel;
                }
                else
                {
                    sy.st_value = (uint64_t)ng->bss0[pos] + fs->value_rel;
                }
            }
            wfg_stream_put(out, &sy, sizeof(sy));
        }
    }
    // Their names, in creation order.
    {
        const uint8_t zero = 0u;
        wfg_stream_put(out, &zero, 1u);
        for (uint32_t k = 0u; k < ne; k += 1u)
        {
            const WfgSymEntry* const e2 = &en[k];
            if (e2->str_len == 0u) continue;
            if (e2->old_sym != 0u) wfg_stream_put(out, o_str + o_sym[c->syms[e2->old_sym].elf].st_name, (uint64_t)e2->str_len + 1u);
            else wfg_stream_put(out, plan->link[e2->target]->frag.syms[e2->frag_sym].str, (uint64_t)e2->str_len + 1u);
        }
    }
    if (out->at != shstrtab_off) WFG_RELINK_FAIL("the new object's symbol names do not line up");

    wfg_stream_put(out, old + osh[BUSTER_WF_SH_SHSTRTAB].sh_offset, shstrtab_size);
    wfg_stream_put(out, old + osh[BUSTER_WF_SH_COMMENT].sh_offset, comment_size);
    if (!wfg_stream_zero_to(out, shdr_off)) WFG_RELINK_FAIL("the new object's section table does not line up");
    for (uint32_t q = 0u; q < shnum; q += 1u)
    {
        Elf64_Shdr sh = osh[q];
        if (q == BUSTER_WF_SH_TEXT)
        {
            sh.sh_size = ng->text_end;
        }
        else if (q == BUSTER_WF_SH_RODATA)
        {
            sh.sh_offset = rodata_off;
            sh.sh_size = ng->rod_end;
        }
        else if (q == BUSTER_WF_SH_DATA)
        {
            sh.sh_offset = data_off;
            sh.sh_size = ng->dat_end;
        }
        else if (q == BUSTER_WF_SH_BSS)
        {
            sh.sh_offset = data_off + ng->dat_end;
            sh.sh_size = ng->bss_end;
        }
        else if (q == BUSTER_WF_SH_RELA)
        {
            sh.sh_offset = rela_off;
            sh.sh_size = rela_size;
        }
        else if (q == BUSTER_WF_SH_SYMTAB)
        {
            sh.sh_offset = symtab_off;
            sh.sh_size = symtab_size;
            sh.sh_info = 5u + nlocal;
        }
        else if (q == BUSTER_WF_SH_STRTAB)
        {
            sh.sh_offset = strtab_off;
            sh.sh_size = strtab_size;
        }
        else if (q == BUSTER_WF_SH_SHSTRTAB)
        {
            sh.sh_offset = shstrtab_off;
        }
        else if (q == BUSTER_WF_SH_COMMENT)
        {
            sh.sh_offset = comment_off;
        }
        else if (q == BUSTER_WF_SH_GNUSTACK)
        {
            sh.sh_offset = shdr_off;
        }
        else if (has_drel && q == sh_drel)
        {
            sh.sh_offset = data_rela_off;
            sh.sh_size = data_rela_size;
        }
        else if (sh_tdata != 0u && q == sh_tdata)
        {
            sh.sh_offset = tdata_off;
        }
        else if (sh_tbss != 0u && q == sh_tbss)
        {
            sh.sh_offset = tdata_off + tdata_size;
        }
        wfg_stream_put(out, &sh, sizeof(sh));
    }
    if (mem == NULL) wfg_stream_flush(out);
    if (!out->ok || out->at != total) WFG_RELINK_FAIL("the new object could not be written");
    if (out->hashed) rl->out_hash = wfg_hash_stream_end(&out->hash);
    else if (want_hash) rl->out_hash = wfg_hash_bytes(mem, total, NULL);
    rl->text_end = ng->text_end;
    rl->rod_end = ng->rod_end;
    rl->dat_end = ng->dat_end;
    rl->bss_end = ng->bss_end;
    rl->rel_end = ng->rel_end;
    rl->drel_end = ng->drel_end;
#undef WFG_RELINK_FAIL
    return true;
}

// --- Patching the object where it lies ------------------------------------------------------------------------------
// A server keeps the object mapped and edits it in place. Most edits change one function's bytes and nothing about
// the object's symbols. Every other byte of the object then stays as it is and at most moves, by a distance that
// depends only on which side of the function it lies; what has to be worked out is the function's own bytes and
// relocations, the places and section-relative addends of the relocations past it, the values of the symbols past
// it, and the section table. Any other edit takes wfg_relink.

enum
{
    WFG_PLACE_OTHER = 0,   // not an edit this path makes: nothing was written
    WFG_PLACE_DONE = 1,
    WFG_PLACE_REFUSED = 2, // refused, and the object may have been written to: the unit is compiled from scratch
};

enum
{
    WFG_PLACE_MAX = 32,
};

typedef struct WfgPlaceTarget WfgPlaceTarget;
struct WfgPlaceTarget
{
    uint32_t lo[5];    // by section number (1 text .. 4 bss): where the function's old bytes start
    uint32_t hi[5];    // ... and where the next position's start
    int64_t after[5];  // how far what lies past them moves in its section: the changes in length up to this target
    uint32_t rel_lo;   // its relocations in the old table
    uint32_t rel_hi;
    int64_t rel_after; // the change in the number of relocations up to this target
    uint32_t drel_lo;
    uint32_t fn_elf;   // the function's symbol
    Elf64_Rela* rel;   // its new relocations, ready to be copied in
    Elf64_Rela* drel;
};

// How far the byte at `v` of section `sec` moves; `inside` gets the number, plus one, of the target whose old bytes
// hold it (0: none). A position owns what lies from its start to the next position's, as in wfg_relink.
static inline int64_t wfg_place_move(const WfgPlaceTarget* pt, uint32_t m, uint32_t sec, int64_t v, uint32_t* inside)
{
    int64_t move = 0;
    uint32_t in = 0u;
    for (uint32_t i = 0u; i < m; i += 1u)
    {
        const bool past = v >= (int64_t)pt[i].hi[sec];
        in = (v >= (int64_t)pt[i].lo[sec] && !past) ? i + 1u : in;
        move = past ? pt[i].after[sec] : move;
    }
    *inside = in;
    return move;
}

// Bytes that keep their content and move: [old, old + len) goes `move` bytes up the file (down when negative).
typedef struct WfgRun WfgRun;
struct WfgRun
{
    uint64_t old;
    uint64_t len;
    int64_t move;
};

// The runs are in file order, before and after. Those that move down go first, lowest first: each lands on bytes
// that runs before it have left or never held. Those that move up go last, highest first, for the same reason.
BUSTER_WF_COLD
static void wfg_runs_move(uint8_t* base, const WfgRun* runs, uint32_t n)
{
    for (uint32_t k = 0u; k < n; k += 1u)
    {
        if (runs[k].move < 0 && runs[k].len != 0u) memmove(base + runs[k].old + runs[k].move, base + runs[k].old, (size_t)runs[k].len);
    }
    for (uint32_t k = n; k != 0u; k -= 1u)
    {
        const WfgRun* const r = &runs[k - 1u];
        if (r->move > 0 && r->len != 0u) memmove(base + r->old + r->move, base + r->old, (size_t)r->len);
    }
}

// Relocations of items that were not compiled again, where they lie now: each one's place moves with its item's
// bytes, and a section-relative addend moves with what it points at. False when one points into a target's old
// bytes or before its section, or names no symbol: what wfg_relink refuses too.
BUSTER_WF_COLD
static bool wfg_place_relocs(Elf64_Rela* rel, uint32_t n, int64_t at_move, const WfgPlaceTarget* pt, uint32_t m, uint32_t nsym_elf)
{
    uint32_t bad = 0u;
    for (uint32_t r = 0u; r < n; r += 1u)
    {
        Elf64_Rela* const e = &rel[r];
        const uint32_t sym = (uint32_t)ELF64_R_SYM(e->r_info);
        bad |= sym >= nsym_elf ? 1u : 0u;
        if (at_move != 0) e->r_offset = (uint64_t)((int64_t)e->r_offset + at_move);
        if (sym - 1u < 4u)
        {
            const int64_t target = e->r_addend + wfg_reloc_bias((uint32_t)ELF64_R_TYPE(e->r_info));
            uint32_t inside = 0u;
            const int64_t move = wfg_place_move(pt, m, sym, target, &inside);
            bad |= (inside != 0u || target < 0) ? 1u : 0u;
            if (move != 0) e->r_addend += move;
        }
    }
    return bad == 0u;
}

// `obj` is the object, mapped to be written, `old_size` bytes of it in `room` bytes of mapping; `obj_fd` its file.
// c->geo must be there.
BUSTER_WF_COLD
static int wfg_patch_in_place(WfgCache* c, WfgPlan* plan, uint8_t* obj, uint64_t old_size, uint64_t room, int obj_fd, WfgRelink* rl)
{
    const WfgHeader* const h = c->h;
    const WfgGeo* const og = c->geo;
    const uint32_t m = plan->nlink;
    const uint32_t norder = c->nitems + h->inline_emitted;
    static WfgPlaceTarget pt[WFG_PLACE_MAX];
    int result = WFG_PLACE_OTHER;
    memset(rl, 0, sizeof(*rl));
    WfgOldObj oo;
    do
    {
        if (og == NULL || m > WFG_PLACE_MAX || wfg_old_object(obj, old_size, h, &oo) != NULL) break;
        // The old layout, which must be the one wf_build_elf gives these sizes.
        const uint32_t shnum = oo.shnum;
        const uint32_t sh_drel = oo.sh_drel;
        const uint32_t sh_tdata = oo.sh_tdata;
        const uint32_t sh_tbss = oo.sh_tbss;
        const uint32_t tdata_size = oo.tdata_size;
        const uint32_t nsym_elf = oo.nsym_elf;
        const uint32_t symtab_size = nsym_elf * (uint32_t)sizeof(Elf64_Sym);
        const uint32_t strtab_size = (uint32_t)oo.sh[BUSTER_WF_SH_STRTAB].sh_size;
        const uint32_t shstrtab_size = (uint32_t)oo.sh[BUSTER_WF_SH_SHSTRTAB].sh_size;
        const uint32_t comment_size = (uint32_t)oo.sh[BUSTER_WF_SH_COMMENT].sh_size;
        const uint32_t o_rod_off = wfg_align16(64u + h->text_size);
        const uint32_t o_dat_off = wfg_align16(o_rod_off + h->rodata_size);
        const uint32_t o_tdata_off = wfg_align16(o_dat_off + h->data_size);
        const uint32_t o_rela_off = (o_tdata_off + tdata_size + 7u) & ~7u;
        const uint32_t o_drela_off = (o_rela_off + h->nrel * (uint32_t)sizeof(Elf64_Rela) + 7u) & ~7u;
        const uint32_t o_symtab_off = (o_drela_off + h->ndrel * (uint32_t)sizeof(Elf64_Rela) + 7u) & ~7u;
        const uint32_t o_strtab_off = o_symtab_off + symtab_size;
        const uint32_t o_shstrtab_off = o_strtab_off + strtab_size;
        const uint32_t o_comment_off = o_shstrtab_off + shstrtab_size;
        const uint32_t o_shdr_off = (o_comment_off + comment_size + 7u) & ~7u;
        const uint64_t o_total = (uint64_t)o_shdr_off + (uint64_t)shnum * sizeof(Elf64_Shdr);
        {
            const Elf64_Shdr* const sh = oo.sh;
            if (sh[BUSTER_WF_SH_TEXT].sh_offset != 64u || sh[BUSTER_WF_SH_RODATA].sh_offset != o_rod_off || sh[BUSTER_WF_SH_DATA].sh_offset != o_dat_off ||
                sh[BUSTER_WF_SH_RELA].sh_offset != o_rela_off || (sh_drel != 0u && sh[sh_drel].sh_offset != o_drela_off) ||
                (sh_tdata != 0u && sh[sh_tdata].sh_offset != o_tdata_off) || sh[BUSTER_WF_SH_SYMTAB].sh_offset != o_symtab_off ||
                sh[BUSTER_WF_SH_STRTAB].sh_offset != o_strtab_off || sh[BUSTER_WF_SH_SHSTRTAB].sh_offset != o_shstrtab_off ||
                sh[BUSTER_WF_SH_COMMENT].sh_offset != o_comment_off || oo.eh->e_shoff != o_shdr_off || o_total != old_size ||
                og->text_end != h->text_size || og->rod_end != h->rodata_size || og->dat_end != h->data_size || og->bss_end != h->bss_size ||
                og->rel_end != h->nrel || og->drel_end != h->ndrel || og->sym_end > h->nsym || og->n != norder)
            {
                break;
            }
        }
        rl->new_nsym = (uint32_t*)wfg_alloc((uint64_t)(m + 1u) * sizeof(uint32_t));
        if (rl->new_nsym == NULL) break;

        // Each target: where its old bytes lie, and whether its new ones change nothing but lengths: the same
        // symbols created in the same order, the same data and bss lengths, as many data relocations.
        const Elf64_Sym* const o_sym = (const Elf64_Sym*)(obj + o_symtab_off);
        const char* const o_str = (const char*)(obj + o_strtab_off);
        bool fits = true;
        int64_t d_text = 0;
        int64_t d_rod = 0;
        int64_t d_rel = 0;
        for (uint32_t i = 0u; i < m && fits; i += 1u)
        {
            const WfgTarget* const t = plan->link[i];
            const WfgItem* const it = &c->items[t->item];
            WfgFrag* const fr = &plan->link[i]->frag;
            const uint32_t pos = it->order;
            WfgPlaceTarget* const p = &pt[i];
            fits = pos < norder && fr->dat_len == it->dat_len && fr->bss_len == it->bss_len && fr->ndrel == it->ndrel &&
                   (i == 0u || pos > c->items[plan->link[i - 1u]->item].order);
            if (!fits) break;
            p->lo[0] = 0u;
            p->hi[0] = 0u;
            p->after[0] = 0;
            p->lo[BUSTER_WF_SH_TEXT] = og->text0[pos];
            p->hi[BUSTER_WF_SH_TEXT] = og->text0[pos + 1u];
            p->lo[BUSTER_WF_SH_RODATA] = og->rod0[pos];
            p->hi[BUSTER_WF_SH_RODATA] = og->rod0[pos + 1u];
            p->lo[BUSTER_WF_SH_DATA] = og->dat0[pos];
            p->hi[BUSTER_WF_SH_DATA] = og->dat0[pos + 1u];
            p->lo[BUSTER_WF_SH_BSS] = og->bss0[pos];
            p->hi[BUSTER_WF_SH_BSS] = og->bss0[pos + 1u];
            p->rel_lo = og->rel0[pos];
            p->rel_hi = p->rel_lo + it->nrel;
            p->drel_lo = og->drel0[pos];
            const uint32_t new_text0 = (uint32_t)((int64_t)p->lo[BUSTER_WF_SH_TEXT] + d_text);
            const uint32_t new_rod0 = (uint32_t)((int64_t)p->lo[BUSTER_WF_SH_RODATA] + d_rod);
            d_text += (int64_t)fr->text_len - (int64_t)it->text_len;
            d_rod += (int64_t)fr->rod_len - (int64_t)it->rod_len;
            d_rel += (int64_t)fr->nrel - (int64_t)it->nrel;
            p->after[BUSTER_WF_SH_TEXT] = d_text;
            p->after[BUSTER_WF_SH_RODATA] = d_rod;
            p->after[BUSTER_WF_SH_DATA] = 0;
            p->after[BUSTER_WF_SH_BSS] = 0;
            p->rel_after = d_rel;
            fits = p->hi[BUSTER_WF_SH_TEXT] - p->lo[BUSTER_WF_SH_TEXT] == it->text_len && p->hi[BUSTER_WF_SH_RODATA] - p->lo[BUSTER_WF_SH_RODATA] == it->rod_len &&
                   og->rel0[pos + 1u] == p->rel_hi && og->drel0[pos + 1u] == p->drel_lo + it->ndrel && og->sym0[pos + 1u] == og->sym0[pos] + it->nsym;
            // The symbols the body creates: those the old body created, one for one.
            const uint32_t s0 = og->sym0[pos];
            uint32_t slot = 0u;
            fr->frag_elf = (uint32_t*)wfg_alloc((uint64_t)(fr->nsyms + 1u) * sizeof(uint32_t));
            fits = fits && fr->frag_elf != NULL;
            for (uint32_t f = 0u; f < fr->nsyms && fits; f += 1u)
            {
                const WfgFragSym* const fs = &fr->syms[f];
                if (fs->name != 0u)
                {
                    const uint32_t old_sym = c->names[fs->name].sym;
                    if (old_sym != 0u && old_sym < s0) continue; // created before this function: found by its name
                    fits = slot < it->nsym && old_sym == s0 + slot && c->syms[old_sym].elf < nsym_elf;
                }
                else
                {
                    fits = slot < it->nsym && c->syms[s0 + slot].name == 0u && c->syms[s0 + slot].elf < nsym_elf;
                    if (fits)
                    {
                        const Elf64_Sym* const os = &o_sym[c->syms[s0 + slot].elf];
                        const uint32_t on_len = os->st_name != 0u && os->st_name < strtab_size ? (uint32_t)strlen(o_str + os->st_name) : 0u;
                        fits = ELF64_ST_BIND(os->st_info) == fs->bind && ELF64_ST_TYPE(os->st_info) == fs->type && os->st_shndx == fs->shndx &&
                               os->st_other == STV_DEFAULT && (fs->shndx == BUSTER_WF_SH_DATA || fs->shndx == BUSTER_WF_SH_BSS) && on_len == fs->str_len &&
                               (on_len == 0u || memcmp(o_str + os->st_name, fs->str, on_len) == 0);
                    }
                }
                if (fits) fr->frag_elf[f] = c->syms[s0 + slot].elf;
                slot += 1u;
            }
            fits = fits && slot == it->nsym;
            rl->new_nsym[i] = it->nsym;
            // The function's own symbol, which keeps its binding.
            const uint32_t fn_sym = fits ? c->names[it->name].sym : 0u;
            fits = fits && fn_sym != 0u && c->syms[fn_sym].elf < nsym_elf;
            if (fits)
            {
                p->fn_elf = c->syms[fn_sym].elf;
                const Elf64_Sym* const os = &o_sym[p->fn_elf];
                fits = os->st_shndx == BUSTER_WF_SH_TEXT && os->st_value == p->lo[BUSTER_WF_SH_TEXT] && ELF64_ST_BIND(os->st_info) == fr->fn_bind;
            }
            // Its relocations, in the new object's terms.
            p->rel = (Elf64_Rela*)wfg_alloc_raw((uint64_t)(fr->nrel + 1u) * sizeof(Elf64_Rela));
            p->drel = (Elf64_Rela*)wfg_alloc_raw((uint64_t)(fr->ndrel + 1u) * sizeof(Elf64_Rela));
            fits = fits && p->rel != NULL && p->drel != NULL;
            if (fits)
            {
                const WfgRelocCtx x = {
                    .c = c,
                    .fr = fr,
                    .start = { 0u, new_text0, new_rod0, p->lo[BUSTER_WF_SH_DATA], p->lo[BUSTER_WF_SH_BSS] },
                    .elf_of_old = NULL,
                    .entries = NULL,
                    .nentries = 0u,
                };
                for (uint32_t r = 0u; r < fr->nrel && fits; r += 1u)
                {
                    const WfObjReloc* const mr = &fr->rel[r];
                    p->rel[r].r_offset = (uint64_t)new_text0 + (uint64_t)(mr->offset - fr->mini_text0);
                    fits = wfg_frag_reloc(&x, mr, fr->reloc_ref[r], &p->rel[r]) == NULL;
                }
                for (uint32_t r = 0u; r < fr->ndrel && fits; r += 1u)
                {
                    const WfObjReloc* const mr = &fr->drel[r];
                    fits = mr->offset >= fr->mini_dat0 && mr->offset < fr->mini_dat0 + fr->dat_len;
                    p->drel[r].r_offset = (uint64_t)p->lo[BUSTER_WF_SH_DATA] + (uint64_t)(mr->offset - fr->mini_dat0);
                    fits = fits && wfg_frag_reloc(&x, mr, fr->dreloc_ref[r], &p->drel[r]) == NULL;
                }
            }
        }
        if (!fits) break;

        // The new layout.
        const uint32_t n_text = (uint32_t)((int64_t)h->text_size + d_text);
        const uint32_t n_rod = (uint32_t)((int64_t)h->rodata_size + d_rod);
        const uint32_t n_nrel = (uint32_t)((int64_t)h->nrel + d_rel);
        const uint32_t n_rod_off = wfg_align16(64u + n_text);
        const uint32_t n_dat_off = wfg_align16(n_rod_off + n_rod);
        const uint32_t n_tdata_off = wfg_align16(n_dat_off + h->data_size);
        const uint32_t n_rela_off = (n_tdata_off + tdata_size + 7u) & ~7u;
        const uint32_t n_drela_off = (n_rela_off + n_nrel * (uint32_t)sizeof(Elf64_Rela) + 7u) & ~7u;
        const uint32_t n_symtab_off = (n_drela_off + h->ndrel * (uint32_t)sizeof(Elf64_Rela) + 7u) & ~7u;
        const int64_t tail_move = (int64_t)n_symtab_off - (int64_t)o_symtab_off;
        const uint64_t n_total = (uint64_t)((int64_t)o_total + tail_move);
        if (n_total > room) break; // the mapping has no room for it
        rl->out_size = n_total;
        rl->text_end = n_text;
        rl->rod_end = n_rod;
        rl->dat_end = h->data_size;
        rl->bss_end = h->bss_size;
        rl->rel_end = n_nrel;
        rl->drel_end = h->ndrel;
        rl->syms_kept = true;
        if (m == 0u)
        {
            // No function with bytes in the object was compiled again: the object stands.
            result = WFG_PLACE_DONE;
            break;
        }

        // From here on the object is written to.
        result = WFG_PLACE_REFUSED;
        plan->why = "the object could not be patched in place";
        if (n_total > old_size && ftruncate(obj_fd, (off_t)n_total) != 0) break;
        static WfgRun runs[3 * WFG_PLACE_MAX + 8];
        uint32_t nr = 0u;
        const int64_t rod_move = (int64_t)n_rod_off - (int64_t)o_rod_off;
        const int64_t rela_move = (int64_t)n_rela_off - (int64_t)o_rela_off;
        for (uint32_t i = 0u; i < m; i += 1u)
        {
            const uint64_t from = 64u + (uint64_t)pt[i].hi[BUSTER_WF_SH_TEXT];
            const uint64_t to = 64u + (uint64_t)(i + 1u < m ? pt[i + 1u].lo[BUSTER_WF_SH_TEXT] : h->text_size);
            runs[nr++] = (WfgRun){ .old = from, .len = to - from, .move = pt[i].after[BUSTER_WF_SH_TEXT] };
        }
        runs[nr++] = (WfgRun){ .old = o_rod_off, .len = pt[0].lo[BUSTER_WF_SH_RODATA], .move = rod_move };
        for (uint32_t i = 0u; i < m; i += 1u)
        {
            const uint64_t from = (uint64_t)o_rod_off + pt[i].hi[BUSTER_WF_SH_RODATA];
            const uint64_t to = (uint64_t)o_rod_off + (i + 1u < m ? pt[i + 1u].lo[BUSTER_WF_SH_RODATA] : h->rodata_size);
            runs[nr++] = (WfgRun){ .old = from, .len = to - from, .move = rod_move + pt[i].after[BUSTER_WF_SH_RODATA] };
        }
        runs[nr++] = (WfgRun){ .old = o_dat_off, .len = h->data_size, .move = (int64_t)n_dat_off - (int64_t)o_dat_off };
        if (tdata_size != 0u) runs[nr++] = (WfgRun){ .old = o_tdata_off, .len = tdata_size, .move = (int64_t)n_tdata_off - (int64_t)o_tdata_off };
        runs[nr++] = (WfgRun){ .old = o_rela_off, .len = (uint64_t)pt[0].rel_lo * sizeof(Elf64_Rela), .move = rela_move };
        for (uint32_t i = 0u; i < m; i += 1u)
        {
            const uint64_t from = (uint64_t)o_rela_off + (uint64_t)pt[i].rel_hi * sizeof(Elf64_Rela);
            const uint64_t to = (uint64_t)o_rela_off + (uint64_t)(i + 1u < m ? pt[i + 1u].rel_lo : h->nrel) * sizeof(Elf64_Rela);
            runs[nr++] = (WfgRun){ .old = from, .len = to - from, .move = rela_move + pt[i].rel_after * (int64_t)sizeof(Elf64_Rela) };
        }
        if (h->ndrel != 0u)
        {
            runs[nr++] = (WfgRun){ .old = o_drela_off, .len = (uint64_t)h->ndrel * sizeof(Elf64_Rela), .move = (int64_t)n_drela_off - (int64_t)o_drela_off };
        }
        // The symbols, their names, the section names, the comment and the section table: one block.
        runs[nr++] = (WfgRun){ .old = o_symtab_off, .len = o_total - o_symtab_off, .move = tail_move };
        wfg_runs_move(obj, runs, nr);

        // The targets' own bytes and relocations, and the gaps between sections.
        for (uint32_t i = 0u; i < m; i += 1u)
        {
            const WfgFrag* const fr = &plan->link[i]->frag;
            const int64_t text_before = i != 0u ? pt[i - 1u].after[BUSTER_WF_SH_TEXT] : 0;
            const int64_t rod_before = i != 0u ? pt[i - 1u].after[BUSTER_WF_SH_RODATA] : 0;
            const int64_t rel_before = i != 0u ? pt[i - 1u].rel_after : 0;
            memcpy(obj + 64u + (uint64_t)((int64_t)pt[i].lo[BUSTER_WF_SH_TEXT] + text_before), fr->text, fr->text_len);
            if (fr->rod_len != 0u) memcpy(obj + n_rod_off + (uint64_t)((int64_t)pt[i].lo[BUSTER_WF_SH_RODATA] + rod_before), fr->rod, fr->rod_len);
            if (fr->dat_len != 0u) memcpy(obj + n_dat_off + pt[i].lo[BUSTER_WF_SH_DATA], fr->dat, fr->dat_len);
            if (fr->nrel != 0u)
            {
                memcpy(obj + n_rela_off + (uint64_t)((int64_t)pt[i].rel_lo + rel_before) * sizeof(Elf64_Rela), pt[i].rel, (size_t)fr->nrel * sizeof(Elf64_Rela));
            }
            if (fr->ndrel != 0u) memcpy(obj + n_drela_off + (uint64_t)pt[i].drel_lo * sizeof(Elf64_Rela), pt[i].drel, (size_t)fr->ndrel * sizeof(Elf64_Rela));
        }
        memset(obj + 64u + n_text, 0, (size_t)(n_rod_off - (64u + n_text)));
        memset(obj + n_rod_off + n_rod, 0, (size_t)(n_dat_off - (n_rod_off + n_rod)));
        memset(obj + n_dat_off + h->data_size, 0, (size_t)(n_tdata_off - (n_dat_off + h->data_size)));
        memset(obj + n_tdata_off + tdata_size, 0, (size_t)(n_rela_off - (n_tdata_off + tdata_size)));

        // The other items' relocations, by the stretch of the table between two targets.
        bool sound = true;
        Elf64_Rela* const n_rel = (Elf64_Rela*)(obj + n_rela_off);
        for (uint32_t run = 0u; run <= m; run += 1u)
        {
            const int64_t rel_before = run != 0u ? pt[run - 1u].rel_after : 0;
            const uint32_t r0 = run != 0u ? (uint32_t)((int64_t)pt[run - 1u].rel_hi + rel_before) : 0u;
            const uint32_t r1 = (uint32_t)((int64_t)(run < m ? pt[run].rel_lo : h->nrel) + rel_before);
            const int64_t at_move = run != 0u ? pt[run - 1u].after[BUSTER_WF_SH_TEXT] : 0;
            if (!wfg_place_relocs(n_rel + r0, r1 - r0, at_move, pt, m, nsym_elf)) sound = false;
        }
        if (h->ndrel != 0u)
        {
            Elf64_Rela* const n_drel = (Elf64_Rela*)(obj + n_drela_off);
            uint32_t from = 0u;
            for (uint32_t i = 0u; i <= m; i += 1u)
            {
                const uint32_t to = i < m ? pt[i].drel_lo : h->ndrel;
                if (!wfg_place_relocs(n_drel + from, to - from, 0, pt, m, nsym_elf)) sound = false;
                if (i < m) from = pt[i].drel_lo + plan->link[i]->frag.ndrel;
            }
        }

        // The symbols: a value moves with what it names. Only a target's own symbols may sit in its old bytes.
        uint8_t* const own = (uint8_t*)wfg_alloc((uint64_t)nsym_elf + 64u);
        if (own == NULL) break;
        for (uint32_t i = 0u; i < m; i += 1u)
        {
            const WfgFrag* const fr = &plan->link[i]->frag;
            own[pt[i].fn_elf] = 1u;
            for (uint32_t f = 0u; f < fr->nsyms; f += 1u)
            {
                if (fr->syms[f].name == 0u) own[fr->frag_elf[f]] = 1u;
            }
        }
        Elf64_Sym* const n_sym = (Elf64_Sym*)(obj + n_symtab_off);
        for (uint32_t k = 5u; k < nsym_elf; k += 1u)
        {
            Elf64_Sym* const sy = &n_sym[k];
            const uint32_t shndx = sy->st_shndx;
            if (shndx - 1u < 4u)
            {
                uint32_t inside = 0u;
                const int64_t move = wfg_place_move(pt, m, shndx, (int64_t)sy->st_value, &inside);
                if (inside != 0u && own[k] == 0u) sound = false;
                if (inside == 0u && move != 0) sy->st_value = (uint64_t)((int64_t)sy->st_value + move);
            }
            else if (shndx != SHN_UNDEF && shndx != SHN_ABS && (shndx != sh_tdata || sh_tdata == 0u) && (shndx != sh_tbss || sh_tbss == 0u))
            {
                sound = false;
            }
        }
        for (uint32_t i = 0u; i < m; i += 1u)
        {
            const WfgFrag* const fr = &plan->link[i]->frag;
            const int64_t text_before = i != 0u ? pt[i - 1u].after[BUSTER_WF_SH_TEXT] : 0;
            Elf64_Sym* const fn = &n_sym[pt[i].fn_elf];
            fn->st_value = (uint64_t)((int64_t)pt[i].lo[BUSTER_WF_SH_TEXT] + text_before);
            fn->st_size = fr->text_len;
            fn->st_info = ELF64_ST_INFO(fr->fn_bind, fr->fn_type);
            for (uint32_t f = 0u; f < fr->nsyms; f += 1u)
            {
                const WfgFragSym* const fs = &fr->syms[f];
                if (fs->name != 0u) continue;
                Elf64_Sym* const sy = &n_sym[fr->frag_elf[f]];
                sy->st_value = (uint64_t)pt[i].lo[fs->shndx == BUSTER_WF_SH_DATA ? BUSTER_WF_SH_DATA : BUSTER_WF_SH_BSS] + fs->value_rel;
                sy->st_size = fs->size;
            }
        }

        // The section table and the header.
        const uint32_t n_strtab_off = n_symtab_off + symtab_size;
        const uint32_t n_shstrtab_off = n_strtab_off + strtab_size;
        const uint32_t n_comment_off = n_shstrtab_off + shstrtab_size;
        const uint32_t n_shdr_off = (uint32_t)((int64_t)o_shdr_off + tail_move);
        Elf64_Shdr* const nsh = (Elf64_Shdr*)(obj + n_shdr_off);
        nsh[BUSTER_WF_SH_TEXT].sh_size = n_text;
        nsh[BUSTER_WF_SH_RODATA].sh_offset = n_rod_off;
        nsh[BUSTER_WF_SH_RODATA].sh_size = n_rod;
        nsh[BUSTER_WF_SH_DATA].sh_offset = n_dat_off;
        nsh[BUSTER_WF_SH_BSS].sh_offset = n_dat_off + h->data_size;
        nsh[BUSTER_WF_SH_RELA].sh_offset = n_rela_off;
        nsh[BUSTER_WF_SH_RELA].sh_size = (uint64_t)n_nrel * sizeof(Elf64_Rela);
        nsh[BUSTER_WF_SH_SYMTAB].sh_offset = n_symtab_off;
        nsh[BUSTER_WF_SH_STRTAB].sh_offset = n_strtab_off;
        nsh[BUSTER_WF_SH_SHSTRTAB].sh_offset = n_shstrtab_off;
        nsh[BUSTER_WF_SH_COMMENT].sh_offset = n_comment_off;
        nsh[BUSTER_WF_SH_GNUSTACK].sh_offset = n_shdr_off;
        if (sh_drel != 0u) nsh[sh_drel].sh_offset = n_drela_off;
        if (sh_tdata != 0u) nsh[sh_tdata].sh_offset = n_tdata_off;
        if (sh_tbss != 0u) nsh[sh_tbss].sh_offset = n_tdata_off + tdata_size;
        ((Elf64_Ehdr*)obj)->e_shoff = n_shdr_off;
        if (n_total < old_size && ftruncate(obj_fd, (off_t)n_total) != 0) break;
        if (!sound)
        {
            plan->why = "another item points into a target's bytes, or a symbol other than the function's sits there";
            break;
        }
        plan->why = NULL;
        result = WFG_PLACE_DONE;
    } while (0);
    return result;
}

// Brings the index up to the object just written.
BUSTER_WF_COLD
static bool wfg_cache_update(WfgCache* c, WfgPlan* plan, const WfgRelink* rl)
{
    WfgHeader* const h = c->h;
    bool ok = rl->syms_kept || rl->nentries + 1u <= h->sec[WFG_S_SYMS].cap;
    if (ok)
    {
        h->dirty = 1u;
        // The symbols, when any changed (most edits leave them as they were: nothing is written then).
        bool syms_same = rl->syms_kept || rl->nentries + 1u == h->nsym;
        for (uint32_t k = 0u; k < rl->nentries && syms_same && !rl->syms_kept; k += 1u)
        {
            const WfgSymEntry* const e2 = &rl->entries[k];
            const WfgSym* const old = &c->syms[k + 1u];
            syms_same = old->name == e2->name && old->creator == e2->creator && old->elf == e2->elf;
        }
        if (!syms_same)
        {
            for (uint32_t s = 1u; s < h->nsym; s += 1u)
            {
                if (c->syms[s].name != 0u) c->names[c->syms[s].name].sym = 0u;
            }
            memset(&c->syms[0], 0, sizeof(WfgSym));
            c->syms[0].creator = WFG_NO_ITEM;
            for (uint32_t k = 0u; k < rl->nentries; k += 1u)
            {
                const WfgSymEntry* const e2 = &rl->entries[k];
                c->syms[k + 1u] = (WfgSym){ .name = e2->name, .creator = e2->creator, .elf = e2->elf };
                if (e2->name != 0u) c->names[e2->name].sym = k + 1u;
            }
            h->sec[WFG_S_SYMS].count = rl->nentries + 1u;
            c->nsyms = rl->nentries + 1u;
        }
        for (uint32_t t = 0u; t < plan->nlink; t += 1u)
        {
            const WfgTarget* const tg = plan->link[t];
            const WfgFrag* const fr = &tg->frag;
            WfgItem* const it = &c->items[tg->item];
            it->text_len = fr->text_len;
            it->nrel = fr->nrel;
            it->rod_len = fr->rod_len;
            it->dat_len = fr->dat_len;
            it->bss_len = fr->bss_len;
            it->ndrel = fr->ndrel;
            it->nsym = rl->new_nsym[t];
        }
        memset(plan->name_seen, 0, c->nnames);
        for (uint32_t t = 0u; t < plan->ntargets && ok; t += 1u)
        {
            const WfgTarget* const tg = &plan->targets[t];
            if (tg->support) continue;
            WfgItem* const it = &c->items[tg->item];
            it->flags = (it->flags & ~(WFG_F_LINE | WFG_F_TIME)) | (tg->frag.flags & (WFG_F_LINE | WFG_F_TIME));
            WfgSeg* const seg = &c->segs[tg->seg];
            seg->len = tg->body_len;
            seg->hash = tg->hash;
            seg->nl = tg->nl;
            if (!tg->edited) continue;
            // The edited body's names: who mentions what, for the leak rule of later edits.
            uint8_t* const seen = plan->name_seen;
            for (uint32_t u = 0u; u < it->use_n; u += 1u) seen[c->ids[it->use_off + u]] = 1u;
            for (uint32_t u = 0u; u < it->buse_n; u += 1u)
            {
                const uint32_t name = c->ids[it->buse_off + u];
                if (seen[name] == 0u)
                {
                    seen[name] = 2u;
                    if (c->names[name].mentions != 0u) c->names[name].mentions -= 1u;
                }
            }
            for (uint32_t u = 0u; u < it->buse_n; u += 1u)
            {
                if (seen[c->ids[it->buse_off + u]] == 2u) seen[c->ids[it->buse_off + u]] = 0u;
            }
            for (uint32_t u = 0u; u < tg->new_buse_n; u += 1u)
            {
                const uint32_t name = tg->new_buse[u];
                if (seen[name] == 0u)
                {
                    seen[name] = 2u;
                    c->names[name].mentions += 1u;
                }
            }
            for (uint32_t u = 0u; u < tg->new_buse_n; u += 1u) seen[tg->new_buse[u]] = 0u;
            for (uint32_t u = 0u; u < it->use_n; u += 1u) seen[c->ids[it->use_off + u]] = 0u;
            if (h->sec[WFG_S_IDS].count + tg->new_buse_n <= h->sec[WFG_S_IDS].cap)
            {
                const uint32_t at = (uint32_t)h->sec[WFG_S_IDS].count;
                if (tg->new_buse_n != 0u) memcpy(c->ids + at, tg->new_buse, (size_t)tg->new_buse_n * sizeof(uint32_t));
                h->sec[WFG_S_IDS].count += tg->new_buse_n;
                it->buse_off = at;
                it->buse_n = tg->new_buse_n;
            }
            else
            {
                ok = false;
            }
            // What it leaves behind now.
            uint32_t w = 0u;
            for (uint32_t k = 0u; k < c->nleaks; k += 1u)
            {
                if (c->leaks[k].item != tg->item) c->leaks[w++] = c->leaks[k];
            }
            if (w + tg->new_leaks_n <= h->sec[WFG_S_LEAKS].cap)
            {
                for (uint32_t k = 0u; k < tg->new_leaks_n; k += 1u) c->leaks[w++] = tg->new_leaks[k];
                c->nleaks = w;
                h->sec[WFG_S_LEAKS].count = w;
            }
            else
            {
                ok = false;
            }
            it->flags = (it->flags & ~(WFG_F_LEAKY | WFG_F_DIR_DEFINE)) | (tg->new_leaks_n != 0u ? WFG_F_LEAKY : 0u) | (tg->has_define ? WFG_F_DIR_DEFINE : 0u);
        }
        for (uint32_t m = 0u; m < rl->moved_n; m += 1u)
        {
            if (c->items[rl->moved_from[m]].nsym != 0u) c->items[rl->moved_from[m]].nsym -= 1u;
        }
        for (uint32_t f = 0u; f < c->nfiles; f += 1u)
        {
            // What the file is now, for builds that trust stat. A file written too close to this build to be
            // trusted keeps no identity at all: its old one names bytes this object no longer comes from.
            const WfgLoaded* const lf = &plan->files[f];
            if (!lf->statted) continue;
            const bool settled = lf->mtime_ns + INT64_C(10000000) < plan->now_ns;
            const bool moved = c->files[f].size != lf->size || c->files[f].mtime_ns != lf->mtime_ns || c->files[f].ino != lf->ino ||
                               c->files[f].dev != lf->dev;
            if (moved)
            {
                c->files[f].size = lf->size;
                c->files[f].mtime_ns = settled ? lf->mtime_ns : 0;
                c->files[f].ino = settled ? lf->ino : 0u;
                c->files[f].dev = settled ? lf->dev : 0u;
            }
        }
        h->text_size = rl->text_end;
        h->rodata_size = rl->rod_end;
        h->data_size = rl->dat_end;
        h->bss_size = rl->bss_end;
        h->nrel = rl->rel_end;
        h->ndrel = rl->drel_end;
        if (!rl->syms_kept) h->nsym = rl->nentries + 1u;
        h->generation += 1u;
        h->obj_size = rl->out_size;
        h->dirty = 0u;
        if (getenv("WFG_DEBUG") != NULL)
        {
            uint32_t sum = 1u;
            for (uint32_t i = 0u; i < c->nitems; i += 1u)
            {
                if (c->items[i].order != UINT32_MAX) sum += c->items[i].nsym;
            }
            uint32_t tail = 0u;
            for (uint32_t k = 0u; k < rl->nentries; k += 1u)
            {
                if (rl->entries[k].creator == WFG_NO_ITEM) tail += 1u;
            }
            fprintf(stderr, "wfg: update: sum(nsym)+1=%u entries+1=%u tail=%u\n", sum, rl->nentries + 1u, tail);
            for (uint32_t t = 0u; t < plan->nlink; t += 1u)
            {
                const WfgFrag* const fr = &plan->link[t]->frag;
                fprintf(stderr, "wfg: target %u item %u group=%u frag_syms=%u\n", t, plan->link[t]->item, rl->new_nsym[t], fr->nsyms);
                for (uint32_t f = 0u; f < fr->nsyms; f += 1u)
                {
                    fprintf(stderr, "wfg:   sym %.*s name=%u old_sym=%u shndx=%u\n", (int)fr->syms[f].str_len, (const char*)fr->syms[f].str, fr->syms[f].name, fr->syms[f].old_sym, fr->syms[f].shndx);
                }
            }
        }
    }
    return ok;
}

#endif
