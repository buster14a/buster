// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's translation unit (#3743): a plain -c of a single C file (#3820), built for throughput. It owns
// c_tape_base.c (the contract), c_tape_front.c (bytes to windows of final tokens) and c_tape_cc.c (windows to x86-64
// code and the object) privately, so that the three compile and inline as one unit and their symbols stay local;
// and c_tape_pipe.c, which runs the front on a thread of its own where a compile asks for that.
//
// Entry point: c_tape_try_compile (c_tape.h), which compiles the driver's request or leaves it to the full pipeline.
// docs/tape-path.md has the design and its measurements.
//
// c_tape_g.c is this unit again with BUSTER_TAPE_DWARF set: the path with its debug information's hooks compiled in,
// whose entry is c_tape_try_compile_g. This unit, which every compile without -g runs, has none of them.
// c_tape_r.c is it again with BUSTER_TAPE_REPORT set (#4403): the reporting variant, whose entry is
// c_tape_try_compile_r, for a unit this one left for a warning that one says. c_tape_w.c is it with BUSTER_TAPE_WALL
// set (#4250): the -Wall variant, whose entry is c_tape_try_compile_w, for a command that asks for -Wall. c_tape_wr.c
// is it with both (#4647): the -Wall variant that reports, whose entry is c_tape_try_compile_wr, for a unit the -Wall
// variant left for a warning that one says. c_tape_rg.c is it with BUSTER_TAPE_REPORT and BUSTER_TAPE_DWARF set
// (#4613): the reporting variant with debug information, whose entry is c_tape_try_compile_rg, for a -g unit the
// -g unit left for a warning the reporting variant says.

#define _GNU_SOURCE

#include "buster/compiler/c_tape.h"

#include "buster/compiler/c_tape_base.c"
#include "buster/compiler/c_tape_cache.c"
#include "buster/compiler/c_tape_front.c"
#include "buster/compiler/c_tape_pipe.c"

// The generator's side of the pipe's contract (c_tape_pipe.c), held at compile time for everything after this line:
// the generator, the object's writer, the entry and the tests. In a piped compile the generator's tape is the pipe's
// view, whose own identifier table is empty and whose front is none: the unit's identifiers are Tape.names, and the
// front's state is its thread's until the generator takes the unit's last window. So no code below names a tape's own
// table (`idents`), the front's state (`TapeFront`) or the way to it from a tape (`tape_front_of`); a one-thread
// compile would pass with either, and only a piped one would read the wrong table or race with the front's thread.
#pragma GCC poison idents TapeFront tape_front_of

#include "buster/compiler/c_tape_cc.c"

#include <stdio.h>

// -S's pieces of the object are its image's iovecs, read as they are.
_Static_assert(sizeof(struct iovec) == sizeof(CTapePiece) && offsetof(struct iovec, iov_base) == offsetof(CTapePiece, bytes) &&
                   offsetof(struct iovec, iov_len) == offsetof(CTapePiece, size) && sizeof(((struct iovec*)0)->iov_len) == sizeof(uint64_t),
               "an iovec is a CTapePiece");

// The address space every table of a compile is carved from. Nothing of it costs anything until a page is written.
#define BUSTER_TAPE_RESERVATION (UINT64_C(1) << 34)

static bool c_tape_default_output_path(const char* input_path, char* buffer, size_t capacity)
{
    bool ok = false;
    if (input_path != NULL && input_path[0] != '\0')
    {
        const char* base = strrchr(input_path, '/');
        base = base != NULL ? base + 1 : input_path;
        const char* const dot = strrchr(base, '.');
        const size_t stem = dot != NULL && dot > base ? (size_t)(dot - base) : strlen(base);
        if (stem > 0 && stem + 3u <= capacity)
        {
            memcpy(buffer, base, stem);
            memcpy(buffer + stem, ".o", 3);
            ok = true;
        }
    }
    return ok;
}

#if BUSTER_TAPE_CACHE
static bool tape_cache_step_is_shareable_define(const uint8_t* name, uint32_t len, uint32_t val_len)
{
    bool shareable = val_len != 0 || (len != 0 && name[0] == '_');
    if (!shareable && len != 0)
    {
        bool all_upper = true;
        for (uint32_t i = 0; i < len; i += 1u)
        {
            if (name[i] >= 'a' && name[i] <= 'z')
            {
                all_upper = false;
                break;
            }
        }
        shareable = all_upper;
    }
    return shareable;
}

static bool tape_cache_deferred_safe(const CTapeLaneCache* cache, uint32_t snap_idx, const uint8_t* main_text, const TapePreamblePlan* plan, uint32_t deferred_count)
{
    const TapePreambleSnap* const s = cache->snaps + snap_idx;
    bool safe = true;
    for (uint32_t d = 0; safe && d < deferred_count; d += 1u)
    {
        const TapePreambleStep* const ds = plan->steps + plan->deferred_steps[d];
        const uint8_t* const nm = main_text + ds->name_off;
        safe = !tape_cache_bloom_has(s->missing_bloom, nm, ds->name_len) &&
               !tape_cache_snap_has_ident(cache, s, nm, ds->name_len);
    }
    return safe;
}

#if BUSTER_TAPE_REPORT
static bool tape_cache_report_extract_suffix(const TapeCC* cc, const CTapeLaneCache* cache, uint32_t parent_snap,
                                             const char* input_path, const uint8_t* main_text, uint32_t inc_name_off,
                                             const char** out_suffix, uint32_t* out_len, uint32_t* out_warnings)
{
    bool ok = true;
    *out_suffix = NULL;
    *out_len = 0u;
    *out_warnings = 0u;
    const uint32_t cur_w = cc->report != NULL ? cc->report->warnings : 0u;
    const uint32_t par_w = parent_snap < cache->snap_count ? cache->snaps[parent_snap].report_warnings : 0u;
    if (cur_w != 0u)
    {
        if (par_w != 0u)
        {
            // Inherit parent's warning suffix only if this step added no new warnings.
            ok = cur_w == par_w;
            if (ok)
            {
                const TapePreambleSnap* const ps = cache->snaps + parent_snap;
                *out_suffix = (const char*)(cache->blob_pool + ps->blob_offset + ps->report_suffix_off);
                *out_len = ps->report_suffix_len;
                *out_warnings = ps->report_warnings;
            }
        }
        else if (input_path != NULL && main_text != NULL)
        {
            const uint32_t inc_line = tape_report_newlines(main_text, 0u, inc_name_off) + 1u;
            char head[4096];
            char prefix[4096];
            const int hlen = snprintf(head, sizeof(head), "In file included from %s:", input_path);
            const int plen = snprintf(prefix, sizeof(prefix), "In file included from %s:%u:\n", input_path, inc_line);
            ok = hlen > 0 && (size_t)hlen < sizeof(head) && plen > 0 && (size_t)plen < sizeof(prefix) &&
                 cc->report->used > (uint64_t)plen &&
                 memcmp(cc->report->text, prefix, (size_t)plen) == 0 &&
                 memmem(cc->report->text + plen, (size_t)(cc->report->used - (uint64_t)plen), head, (size_t)hlen) == NULL;
            if (ok)
            {
                *out_suffix = cc->report->text + plen;
                *out_len = (uint32_t)(cc->report->used - (uint64_t)plen);
                *out_warnings = cur_w;
            }
        }
        else
        {
            ok = false;
        }
    }
    return ok;
}
#endif

static uint32_t tape_cache_capture_snap(CTapeLaneCache* cache, Tape* tape, const TapeCC* cc, uint32_t parent, uint8_t kind,
                                        uint64_t step_hash, uint64_t dev, uint64_t ino, uint8_t angled, uint8_t way_sys,
                                        const uint8_t* def_name, uint32_t def_nlen, const uint8_t* def_val, uint32_t def_vlen,
                                        const uint64_t missing_bloom[2], const uint32_t* unread_ids, uint32_t unread_count,
                                        const char* rep_suffix, uint32_t rep_suffix_len, uint32_t rep_warnings)
{
    uint32_t created = UINT32_MAX;
    const uint64_t blob_start = (cache->blob_used + 63u) & ~UINT64_C(63);
    const uint64_t blob_avail = blob_start < cache->blob_cap ? cache->blob_cap - blob_start : 0u;
    const uint32_t blob_cap = blob_avail > (UINT64_C(4) << 20) ? (UINT32_C(4) << 20) : (uint32_t)blob_avail;
    if (cache->snap_count < BUSTER_TAPE_CACHE_SNAPS_MAX && blob_cap >= (UINT32_C(1) << 18))
    {
        const uint32_t idx = cache->snap_count;
        TapePreambleSnap* const snap = cache->snaps + idx;
        memset(snap, 0, sizeof(*snap));
        snap->parent = parent;
        snap->step_kind = kind;
        snap->angled = angled;
        snap->way_system = way_sys;
        snap->step_hash = step_hash;
        snap->step_dev = dev;
        snap->step_ino = ino;
        snap->missing_bloom[0] = missing_bloom[0];
        snap->missing_bloom[1] = missing_bloom[1];
        bool ok = true;
        if (kind == BUSTER_TAPE_SNAP_STEP_DEFINE)
        {
            const uint32_t off = tape_cache_name_add(cache, def_name, def_nlen);
            const uint32_t voff = off != UINT32_MAX && def_vlen != 0 ? tape_cache_name_add(cache, def_val, def_vlen) : off;
            ok = off != UINT32_MAX && voff != UINT32_MAX;
            snap->step_str_off = off;
            snap->step_name_len = def_nlen;
            snap->step_val_len = def_vlen;
        }
        uint8_t* const blob = cache->blob_pool + blob_start;
        uint32_t off = 0;
        if (ok &&
            tape_front_snap_capture_front(tape, cache, snap, blob, blob_cap, &off, unread_ids, unread_count) &&
            tape_cc_snap_capture_cc(cc, cache, snap, blob, blob_cap, &off))
        {
            bool rep_ok = true;
            if (rep_warnings != 0u)
            {
                rep_ok = rep_suffix != NULL && rep_suffix_len != 0u && (uint64_t)off + rep_suffix_len <= blob_cap;
                if (rep_ok)
                {
                    memcpy(blob + off, rep_suffix, rep_suffix_len);
                    snap->report_suffix_off = off;
                    snap->report_suffix_len = rep_suffix_len;
                    snap->report_warnings = rep_warnings;
                    snap->report_only = 1u;
                    off += rep_suffix_len;
                }
            }
            if (rep_ok)
            {
                snap->blob_offset = blob_start;
                snap->blob_bytes = off;
                snap->valid = 1;
                cache->blob_used = blob_start + off;
                cache->snap_count = idx + 1u;
                tape_cache_snap_index(cache, idx);
                created = idx;
            }
        }
    }
    return created;
}

static void tape_cache_perm_reset(CTapeLaneCache* cache)
{
    if (cache->perm_ready)
    {
        if (cache->cc_dirty_id_n < cache->perm_idents.count + 32u)
        {
            cache->cc_dirty_id_n = cache->perm_idents.count + 32u;
        }
        cache->cc_dirty_overflow = true;
    }
    tape_cc_flush_dirty(cache);
    if (cache->perm_ready)
    {
        if (cache->perm_dirty_count != 0u)
        {
            const uint32_t n = cache->perm_dirty_count;
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                cache->perm_macro_of[cache->perm_dirty_ids[i]] = 0u;
            }
            cache->perm_dirty_count = 0u;
        }
        const uint64_t cap_bytes = (uint64_t)(cache->perm_idents.capacity != 0u ? cache->perm_idents.capacity : BUSTER_TAPE_IDENT_SLOTS_MAX) * sizeof(TapeSlot);
        (void)madvise(cache->spans.ident_span, cap_bytes, MADV_DONTNEED);
        (void)madvise(cache->spans.ident_aside, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeSlot), MADV_DONTNEED);
        if (cache->perm_idents.bytes_used != 0u)
        {
            const uint64_t zbytes = ((uint64_t)cache->perm_idents.bytes_used + 4095u) & ~UINT64_C(4095);
            (void)madvise(cache->spans.ident_bytes, zbytes, MADV_DONTNEED);
        }
        cache->perm_ready = false;
    }
    tape_cache_snaps_reset(cache);
    cache->perm_need_reset = false;
    cache->perm_dirty_count = 0u;
    cache->perm_active_snap = UINT32_MAX;
    cache->perm_snap_dirty_mark = 0u;
    cache->perm_snap_macro_count = 0u;
    cache->perm_predef_count = 0u;
    cache->perm_snap_mutated = false;
    cache->front_active_snap = UINT32_MAX;
    cache->front_snap_arrays_detached = true;
    cache->cc_active_snap = UINT32_MAX;
}

// Fast per-lane cached compile path (Layers 1-5; reporting variant uses Layers 1-4).
// Returns: 0 success, 1 bailout, -1 write error, 2 fallback to uncached.
static int c_tape_compile_cached(const CTapeRequest* request, const char* output, CTapeLaneCache* cache)
{
    int status = 2;
    const int main_fd = open(request->input_path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    struct stat main_stat;
    if (main_fd >= 0 && fstat(main_fd, &main_stat) == 0 && S_ISREG(main_stat.st_mode) &&
        main_stat.st_size >= 0 && (uint64_t)main_stat.st_size <= BUSTER_TAPE_CACHE_MAIN_MAX &&
        tape_cache_dirs_sync(cache, request))
    {
        const uint32_t main_size = (uint32_t)main_stat.st_size;
        uint8_t* const main_text = cache->spans.front_span + BUSTER_TAPE_CACHE_MAIN_OFFSET;
        uint32_t got_total = 0;
        bool read_ok = true;
        while (read_ok && got_total < main_size)
        {
            const ssize_t got = read(main_fd, main_text + got_total, main_size - got_total);
            if (got > 0)
            {
                got_total += (uint32_t)got;
            }
            else if (got < 0 && errno == EINTR)
            {
            }
            else
            {
                read_ok = false;
            }
        }
        (void)close(main_fd);
        if (read_ok)
        {
            memset(main_text + main_size, 0, BUSTER_FRONT_TEXT_PAD);
            tape_cache_options_sync(cache, request);
            if (__builtin_expect(cache->perm_need_reset, 0))
            {
                tape_cache_perm_reset(cache);
            }
            TapePreamblePlan plan = { 0 };
            plan.main_size = main_size;
            plan.main_stat = main_stat;
            plan.restore_snap = UINT32_MAX;
            plan.report_inc_step = UINT32_MAX;
            plan.active = true;
            tape_cache_scan_preamble(main_text, main_size, &plan);
            bool routed_bail = false;
#if !BUSTER_TAPE_VARIANT
            if (cache->snap_count > 0 && plan.step_count >= 1u && plan.steps[0].kind == BUSTER_TAPE_SNAP_STEP_INCLUDE)
            {
                uint64_t rdev = 0;
                uint64_t rino = 0;
                uint8_t rway_sys = 0;
                if (tape_cache_resolve_preamble_include(cache, request->input_path, main_text, plan.steps + 0, &rdev, &rino, &rway_sys))
                {
                    const uint32_t rcf = plan.steps[0].resolved_file;
                    if (rcf < BUSTER_TAPE_CACHE_FILES_MAX && cache->header_route[rcf] != 0 && cache->header_route_way_sys[rcf] == rway_sys)
                    {
                        routed_bail = true;
                        status = 1;
                        if (request->out_bail_reason != NULL)
                        {
                            *request->out_bail_reason = cache->header_route_reason[rcf];
                        }
                        if (request->out_bail_reportable != NULL)
                        {
                            *request->out_bail_reportable = cache->header_route[rcf] == 1u;
                        }
                        memset(main_text, 0, (size_t)main_size + 64u);
                    }
                }
            }
#endif // !BUSTER_TAPE_VARIANT

            // Walk Layer 4 preamble snapshot trie if root snap[0] exists.
            if (!routed_bail && cache->snap_count > 0 && cache->cc_builtin_ids_len != 0)
            {
                uint32_t cur_snap = 0u;
                uint32_t resume_step = 0u;
                uint32_t resume_offset = 0u;
                uint32_t def_count = 0u;
                for (uint32_t k = 0; k < plan.step_count; k += 1u)
                {
                    TapePreambleStep* const st = plan.steps + k;
                    if (st->kind == BUSTER_TAPE_SNAP_STEP_DEFINE)
                    {
                        const uint32_t child = tape_cache_snap_find_define(cache, cur_snap, main_text + st->name_off, st->name_len, main_text + st->val_off, st->val_len);
                        if (child != UINT32_MAX && tape_cache_deferred_safe(cache, child, main_text, &plan, def_count))
                        {
                            cur_snap = child;
                            resume_step = k + 1u;
                            resume_offset = st->after_offset;
                        }
                        else if (st->val_len == 0 && def_count < BUSTER_TAPE_CACHE_DEFERRED_MAX &&
                                 !tape_cache_step_is_shareable_define(main_text + st->name_off, st->name_len, 0u))
                        {
                            plan.deferred_steps[def_count++] = k;
                        }
                        else
                        {
                            break;
                        }
                    }
                    else
                    {
                        uint64_t dev = 0;
                        uint64_t ino = 0;
                        uint8_t way_sys = 0;
                        if (!tape_cache_resolve_preamble_include(cache, request->input_path, main_text, st, &dev, &ino, &way_sys))
                        {
                            break;
                        }
                        const uint32_t child = tape_cache_snap_find_include(cache, cur_snap, dev, ino, st->angled, way_sys);
                        if (child != UINT32_MAX && tape_cache_deferred_safe(cache, child, main_text, &plan, def_count))
                        {
                            if (cache->snaps[cur_snap].report_warnings == 0u && cache->snaps[child].report_warnings != 0u)
                            {
                                plan.report_inc_step = k;
                            }
                            cur_snap = child;
                            resume_step = k + 1u;
                            resume_offset = st->after_offset;
                        }
                        else
                        {
                            break;
                        }
                    }
                }
                // Keep only deferred defines that precede resume_step.
                uint32_t kept_def = 0u;
                for (uint32_t d = 0; d < def_count; d += 1u)
                {
                    if (plan.deferred_steps[d] < resume_step)
                    {
                        plan.deferred_steps[kept_def++] = plan.deferred_steps[d];
                    }
                }
                plan.restore_snap = cur_snap;
                plan.resume_step = resume_step;
                plan.resume_offset = resume_offset;
                plan.deferred_count = kept_def;
            }
            if (!routed_bail)
            {

            cache->arena.huge_way = request->avoid_huge_pages ? BUSTER_TAPE_HUGE_NONE :
                                    (tape_huge_way_forced != BUSTER_TAPE_HUGE_NONE ? tape_huge_way_forced :
                                     (request->huge_way != 0 ? request->huge_way : BUSTER_TAPE_HUGE_UNREAD));
            cache->arena.huge = false;
            cache->arena.used = cache->spans.persistent_end;
            cache->arena.small_base = NULL;
            cache->arena.small_size = 0;
            cache->arena.small_used = 0;
            cache->unit_gen += 1u;
            if (__builtin_expect(cache->unit_gen == 0, 0))
            {
                memset(cache->macro_hashes, 0, (size_t)BUSTER_TAPE_CACHE_MACRO_HASHES * sizeof(TapeCacheMacroHash));
                memset(cache->unit_cf_to_info, 0, (size_t)BUSTER_TAPE_CACHE_FILES_MAX * sizeof(uint64_t));
                cache->unit_gen = 1u;
            }
#if !BUSTER_TAPE_VARIANT
            cache->decl_replay_count = 0u;
            cache->decl_replay_ids_used = 0u;
            cache->cond_ran_mask = 0u;
#endif

            Tape tape = { 0 };
            TapeCompiled compiled = { 0 };
            TapeCC* const cc = (TapeCC*)cache->spans.cc;
            const char* bail = NULL;
            bool ok = false;
            bool front_opened = false;
            bool cc_opened = false;
            uint32_t parent_snap = UINT32_MAX;
            uint32_t cur_offset = 0u;
            bool can_capture = true;

            if (plan.restore_snap != UINT32_MAX)
            {
                const TapePreambleSnap* const rsnap = cache->snaps + plan.restore_snap;
                front_opened = tape_front_open_cached(&tape, &cache->arena, request, cache, &plan, true);
                cc->lane_cache = cache;
                ok = front_opened &&
                     tape_object_init(&compiled, &cache->arena, tape.names, request->unwind_tables, 0u) &&
                     tape_cc_init_tables(cc, &tape, &cache->arena, request, &compiled, 0u);
                cc_opened = ok;
                if (ok)
                {
                    cc->asm_cache = cache->asm_cache;
                }
                if (ok)
                {
                    ok = tape_front_snap_restore_front(&tape, cache, rsnap, plan.restore_snap, &plan, request);
                    if (ok)
                    {
                        tape_cc_snap_restore_cc(cc, cache, rsnap, plan.restore_snap);
#if BUSTER_TAPE_REPORT
                        if (rsnap->report_warnings != 0u)
                        {
                            TapeReport* const rep = tape_report_of(cc);
                            ok = rep != NULL && plan.report_inc_step < plan.step_count;
                            if (ok)
                            {
                                const uint32_t inc_line = tape_report_newlines(main_text, 0u, plan.steps[plan.report_inc_step].name_off) + 1u;
                                tape_report_format(cc, rep, "In file included from %s:%u:\n", request->input_path, inc_line);
                                tape_report_bytes(cc, rep, (const char*)(cache->blob_pool + rsnap->blob_offset + rsnap->report_suffix_off), rsnap->report_suffix_len);
                                rep->warnings = rsnap->report_warnings;
                                rep->last_stack = BUSTER_TAPE_REPORT_NO_STACK;
                                ok = cc->bail == NULL;
                            }
                        }
#endif
                        // Replay deferred local empty defines (watched in case we capture deeper child snaps).
                        for (uint32_t d = 0; ok && d < plan.deferred_count; d += 1u)
                        {
                            ok = tape_front_define_step(&tape, cache, plan.steps + plan.deferred_steps[d], true);
                        }
                        parent_snap = plan.restore_snap;
                        cur_offset = plan.resume_offset;
                    }
                }
            }
            else
            {
#if !BUSTER_TAPE_VARIANT
                memset(cache->active_macro_bloom, 0, sizeof(cache->active_macro_bloom));
                memset(cache->active_macro_bloom256, 0, sizeof(cache->active_macro_bloom256));
#endif
                front_opened = tape_front_open_cached(&tape, &cache->arena, request, cache, &plan, false);
                if (front_opened)
                {
                    tape_cc_flush_dirty(cache);
                    // Slice main file at byte 0 to run only <built-in> + <command line> and capture root snap[0].
                    uint8_t saved0 = 0;
                    tape_front_preamble_slice_begin(&tape, 0u, 0u, &saved0);
                    (void)tape_refill(&tape, 0u);
                    cc->lane_cache = cache;
                    ok = tape.bail == NULL &&
                         tape_object_init(&compiled, &cache->arena, tape.names, request->unwind_tables, 0u) &&
                         tape_cc_init(cc, &tape, &cache->arena, request, &compiled, 0u);
                    cc_opened = ok;
                    if (ok)
                    {
                        cc->asm_cache = cache->asm_cache;
                    }
                    if (ok)
                    {
                        tape_cc_run_until_eof(cc);
                        uint32_t wh = 0, wc = 0, wids[4] = { 0 };
                        uint64_t bloom[2] = { 0, 0 };
                        const bool fe_ok = cc->bail == NULL && tape.bail == NULL && tape_front_snap_eligible(&tape, &wh, wids, &wc, bloom);
                        bool ce_ok = fe_ok && tape_cc_snap_eligible(cc);
#if BUSTER_TAPE_REPORT
                        ce_ok = ce_ok && (cc->report == NULL || cc->report->warnings == 0u);
#endif
                        if (ce_ok)
                        {
                            parent_snap = tape_cache_capture_snap(cache, &tape, cc, 0u, BUSTER_TAPE_SNAP_STEP_ROOT, 0u, 0u, 0u, 0u, 0u, NULL, 0u, NULL, 0u, bloom, NULL, 0u, NULL, 0u, 0u);
                        }
                        else
                        {
                            can_capture = false;
                        }
                        tape_front_preamble_slice_end(&tape, 0u, saved0, main_size);
                        cur_offset = 0u;
                    }
                    else
                    {
                        main_text[0] = saved0;
                    }
                }
            }

            if (ok && request->mark_stage != NULL)
            {
                request->mark_stage(request->clock_context, request->stage_setup);
            }

            // Incrementally capture remaining preamble steps into the snapshot trie.
            if (ok && can_capture && parent_snap != UINT32_MAX && plan.resume_step < plan.step_count && cache->snap_count < BUSTER_TAPE_CACHE_SNAPS_MAX)
            {
                for (uint32_t k = plan.resume_step; ok && can_capture && k < plan.step_count && cache->snap_count < BUSTER_TAPE_CACHE_SNAPS_MAX; k += 1u)
                {
                    TapePreambleStep* const st = plan.steps + k;
                    if (st->kind == BUSTER_TAPE_SNAP_STEP_DEFINE)
                    {
                        const uint8_t* const nm = main_text + st->name_off;
                        const uint8_t* const vl = main_text + st->val_off;
                        const bool shareable = tape_cache_step_is_shareable_define(nm, st->name_len, st->val_len);
                        if (shareable && !tape_cache_edge_seen(cache, parent_snap, BUSTER_TAPE_SNAP_STEP_DEFINE, 0u, nm, st->name_len, vl, st->val_len))
                        {
                            can_capture = false;
                        }
                        else if (!tape_front_define_step(&tape, cache, st, !shareable))
                        {
                            can_capture = false;
                        }
                        else
                        {
                            cur_offset = st->after_offset;
                            if (shareable)
                            {
                                uint32_t wh = 0, wc = 0, wids[4] = { 0 };
                                uint64_t bloom[2] = { 0, 0 };
                                const char* rep_suf = NULL;
                                uint32_t rep_len = 0u;
                                uint32_t rep_w = 0u;
                                bool rep_ok = true;
#if BUSTER_TAPE_REPORT
                                rep_ok = tape_cache_report_extract_suffix(cc, cache, parent_snap, NULL, NULL, 0u, &rep_suf, &rep_len, &rep_w);
#endif
                                if (rep_ok && tape_front_snap_eligible(&tape, &wh, wids, &wc, bloom) && wh == 0 && tape_cc_snap_eligible(cc))
                                {
                                    uint64_t sh = tape_cache_hash_bytes(nm, st->name_len, UINT64_C(0x2718281828459045));
                                    if (st->val_len != 0)
                                    {
                                        sh = tape_cache_hash_bytes(vl, st->val_len, sh);
                                    }
                                    const uint32_t existing = tape_cache_snap_find_define(cache, parent_snap, nm, st->name_len, vl, st->val_len);
                                    if (existing != UINT32_MAX)
                                    {
                                        parent_snap = existing;
                                    }
                                    else
                                    {
                                        const uint32_t ns = tape_cache_capture_snap(cache, &tape, cc, parent_snap, BUSTER_TAPE_SNAP_STEP_DEFINE, sh, 0u, 0u, 0u, 0u, nm, st->name_len, vl, st->val_len, cache->snaps[parent_snap].missing_bloom, wids, wc, rep_suf, rep_len, rep_w);
                                        if (ns != UINT32_MAX)
                                        {
                                            parent_snap = ns;
                                        }
                                        else
                                        {
                                            can_capture = false;
                                        }
                                    }
                                }
                                else
                                {
                                    can_capture = false;
                                }
                            }
                        }
                    }
                    else
                    {
                        const bool force_cap = BUSTER_TAPE_REPORT && k == 0u;
                        if (!force_cap && !tape_cache_edge_seen(cache, parent_snap, BUSTER_TAPE_SNAP_STEP_INCLUDE, st->angled, main_text + st->name_off, st->name_len, NULL, 0u))
                        {
                            can_capture = false;
                        }
                        else
                        {
                        tape_front_snap_capture_start(&tape, cache->snaps[parent_snap].missing_bloom, cache->snaps[parent_snap].seen_ident_bloom);
                        uint8_t saved = 0;
                        tape_front_preamble_slice_begin(&tape, cur_offset, st->after_offset, &saved);
                        (void)tape_refill(&tape, 0u);
                        if (tape.bail != NULL)
                        {
                            ok = false;
                        }
                        else
                        {
                            tape_cc_window(cc);
                            cc->pos = 0;
                            tape_cc_run_until_eof(cc);
                            ok = cc->bail == NULL && tape.bail == NULL;
                        }
                        if (ok)
                        {
                            uint64_t dev = 0, ino = 0;
                            uint8_t way_sys = 0;
                            uint32_t wh = 0, wc = 0, wids[4] = { 0 };
                            uint64_t bloom[2] = { 0, 0 };
                            const char* rep_suf = NULL;
                            uint32_t rep_len = 0u;
                            uint32_t rep_w = 0u;
                            bool rep_ok = true;
#if BUSTER_TAPE_REPORT
                            rep_ok = tape_cache_report_extract_suffix(cc, cache, parent_snap, request->input_path, main_text, st->name_off, &rep_suf, &rep_len, &rep_w);
#endif
                            const bool res_ok = rep_ok && tape_cache_resolve_preamble_include(cache, request->input_path, main_text, st, &dev, &ino, &way_sys);
                            const bool fe_ok = res_ok && tape_front_snap_eligible(&tape, &wh, wids, &wc, bloom) && wh == 0;
                            const bool ce_ok = fe_ok && tape_cc_snap_eligible(cc);
                            if (ce_ok)
                            {
                                const uint32_t existing = tape_cache_snap_find_include(cache, parent_snap, dev, ino, st->angled, way_sys);
                                if (existing != UINT32_MAX)
                                {
                                    parent_snap = existing;
                                }
                                else
                                {
                                    const uint64_t sh = (dev * UINT64_C(0x9e3779b97f4a7c15)) ^ (ino * UINT64_C(0xbf58476d1ce4e5b9)) ^ ((uint64_t)st->angled << 1) ^ (uint64_t)way_sys;
                                    const uint32_t ns = tape_cache_capture_snap(cache, &tape, cc, parent_snap, BUSTER_TAPE_SNAP_STEP_INCLUDE, sh, dev, ino, st->angled, way_sys, NULL, 0u, NULL, 0u, bloom, wids, wc, rep_suf, rep_len, rep_w);
                                    if (ns != UINT32_MAX)
                                    {
                                        parent_snap = ns;
                                    }
                                    else
                                    {
                                        can_capture = false;
                                    }
                                }
                            }
                            else
                            {
                                can_capture = false;
                            }
                        }
#if !BUSTER_TAPE_VARIANT
                        else if (k == 0u && parent_snap == 0u && plan.deferred_count == 0u && tape.bail == NULL && cc->bail != NULL && !tape_front_is_snap_tainted(&tape))
                        {
                            uint64_t rdev = 0;
                            uint64_t rino = 0;
                            uint8_t rway_sys = 0;
                            if (tape_cache_resolve_preamble_include(cache, request->input_path, main_text, st, &rdev, &rino, &rway_sys) &&
                                st->resolved_file < BUSTER_TAPE_CACHE_FILES_MAX)
                            {
                                cache->header_route[st->resolved_file] = tape.bail_reportable ? 1u : 2u;
                                cache->header_route_way_sys[st->resolved_file] = rway_sys;
                                cache->header_route_reason[st->resolved_file] = cc->bail;
                            }
                        }
#endif
                        tape_front_preamble_slice_end(&tape, st->after_offset, saved, main_size);
                        cur_offset = st->after_offset;
                        }
                    }
                }
                tape_front_snap_capture_stop(&tape);
            }
            else if (front_opened)
            {
                tape_front_snap_capture_stop(&tape);
            }

            // Compile remainder of main file from cur_offset to main_size.
            bool compiled_ok = false;
            if (ok)
            {
                // Position cursor at cur_offset in case a DEFINE step advanced cur_offset without slicing.
                uint8_t dummy_saved = 0;
                tape_front_preamble_slice_begin(&tape, cur_offset, main_size, &dummy_saved);
                (void)tape_refill(&tape, 0u);
                if (tape.bail == NULL)
                {
                    tape_cc_window(cc);
                    cc->pos = 0;
                    tape_cc_run_until_eof(cc);
                    compiled_ok = tape_cc_finish_unit(cc, &tape, request, &compiled);
                }
                compiled_ok = compiled_ok && tape.bail == NULL;
                if (compiled_ok && request->dependencies != NULL)
                {
                    uint32_t count = 0;
                    const CTapeDependency* const files = tape_front_dependencies(&tape, &count);
                    compiled_ok = files != NULL && request->dependencies(request->dependency_context, files, count);
                    tape.bail = compiled_ok ? NULL : "a dependency rule the driver couldn't take";
                }
                if (request->mark_stage != NULL)
                {
                    request->mark_stage(request->clock_context, request->stage_codegen);
                }
                if (compiled_ok)
                {
                    const TapeElfImage* const image = compiled.image;
                    status = request->object_sink != NULL ? request->object_sink(request->object_sink_context, (const CTapePiece*)image->vector_list, image->vector_count, image->file_size, &bail) :
                             request->object_memory != NULL ? tape_object_copy(&compiled, request) :
                                                              tape_object_write(&compiled, output) == 0 ? 0 : -1;
                    if (request->mark_stage != NULL)
                    {
                        request->mark_stage(request->clock_context, request->stage_object_write);
                    }
                    if (request->out_token_count != NULL)
                    {
                        *request->out_token_count = (uint32_t)tape.tokens;
                    }
                }
                else
                {
                    status = 1;
                    bail = tape.bail != NULL ? tape.bail : "the tape path's generator refused the unit";
                }
            }
            else
            {
                status = 1;
                bail = tape.bail != NULL ? tape.bail : (cc_opened && cc->bail != NULL ? cc->bail : "the tape path's front could not start");
            }
            if (status == 1 && request->out_bail_reason != NULL)
            {
                *request->out_bail_reason = bail;
            }
            if (status == 1 && request->out_bail_reportable != NULL)
            {
                *request->out_bail_reportable = tape.bail_reportable;
            }
            if (front_opened)
            {
                tape_front_close(&tape);
            }
            tape_cc_reset_cached(cc_opened ? cc : NULL, cc_opened ? &compiled : NULL, &tape, cache);
            if (front_opened)
            {
                tape_front_reset_cached(&tape, cache, main_size, plan.restore_snap);
            }
            else
            {
                memset(main_text, 0, (size_t)main_size + 64u);
            }
            }
        }
    }
    else if (main_fd >= 0)
    {
        (void)close(main_fd);
    }
    return status;
}
#endif // BUSTER_TAPE_CACHE

#if !BUSTER_TAPE_VARIANT
CTapeLaneCache* c_tape_lane_cache_create(void)
{
    void* const mem = mmap(NULL, BUSTER_TAPE_CACHE_META_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    CTapeLaneCache* cache = mem != MAP_FAILED ? (CTapeLaneCache*)mem : NULL;
    if (cache != NULL)
    {
        cache->meta_size = BUSTER_TAPE_CACHE_META_BYTES;
        const uint64_t header_end = (sizeof(CTapeLaneCache) + 4095u) & ~UINT64_C(4095);
        cache->names = (uint8_t*)mem + header_end;
        cache->names_used = 1u;
        const uint64_t listing_start = header_end + BUSTER_TAPE_CACHE_NAME_BYTES;
        cache->listing_pool = (uint64_t*)((uint8_t*)mem + listing_start);
        cache->listing_cap = (UINT32_C(1) << 17); // 1 MB = 128K uint64_t hashes
        const uint64_t hrec_start = (listing_start + (uint64_t)cache->listing_cap * sizeof(uint64_t) + 63u) & ~UINT64_C(63);
        cache->hrec = (TapeHeaderRec*)((uint8_t*)mem + hrec_start);
        const uint64_t idmap_start = (hrec_start + sizeof(TapeHeaderRec) + 63u) & ~UINT64_C(63);
        cache->hrec_id_map = (uint32_t*)((uint8_t*)mem + idmap_start);
        const uint64_t ihash_start = (idmap_start + (uint64_t)BUSTER_TAPE_HREC_IDENTS_MAX * sizeof(uint32_t) + 63u) & ~UINT64_C(63);
        cache->hrec_ident_hash = (uint32_t*)((uint8_t*)mem + ihash_start);
        const uint64_t mhash_start = (ihash_start + UINT64_C(8192) * sizeof(uint32_t) + 63u) & ~UINT64_C(63);
        cache->macro_hashes = (TapeCacheMacroHash*)((uint8_t*)mem + mhash_start);
        const uint64_t cfmap_start = (mhash_start + (uint64_t)BUSTER_TAPE_CACHE_MACRO_HASHES * sizeof(TapeCacheMacroHash) + 63u) & ~UINT64_C(63);
        cache->unit_cf_to_info = (uint64_t*)((uint8_t*)mem + cfmap_start);
        const uint64_t drec_start = (cfmap_start + (uint64_t)BUSTER_TAPE_CACHE_FILES_MAX * sizeof(uint64_t) + 63u) & ~UINT64_C(63);
        cache->decl_rec = (TapeDeclRec*)((uint8_t*)mem + drec_start);
        const uint64_t drep_start = (drec_start + sizeof(TapeDeclRec) + 63u) & ~UINT64_C(63);
        cache->decl_replays = (TapeDeclReplaySlot*)((uint8_t*)mem + drep_start);
        const uint64_t dids_start = (drep_start + (uint64_t)BUSTER_TAPE_CACHE_DECL_REPLAYS_MAX * sizeof(TapeDeclReplaySlot) + 63u) & ~UINT64_C(63);
        cache->decl_replay_ids = (uint32_t*)((uint8_t*)mem + dids_start);
        const uint64_t asm_start = (dids_start + (uint64_t)BUSTER_TAPE_CACHE_DECL_IDS_MAX * sizeof(uint32_t) + 63u) & ~UINT64_C(63);
        cache->asm_cache = (TapeAsmCache*)((uint8_t*)mem + asm_start);
        const uint64_t pd_start = (asm_start + sizeof(TapeAsmCache) + 63u) & ~UINT64_C(63);
        cache->perm_dirty_ids = (uint32_t*)((uint8_t*)mem + pd_start);
        const uint64_t pm_start = (pd_start + (uint64_t)BUSTER_TAPE_CACHE_PERM_IDS_MAX * sizeof(uint32_t) + 63u) & ~UINT64_C(63);
        cache->perm_macro_of = (uint32_t*)((uint8_t*)mem + pm_start);
        const uint64_t cb_start = (pm_start + (uint64_t)BUSTER_TAPE_CACHE_PERM_IDS_MAX * sizeof(uint32_t) + 63u) & ~UINT64_C(63);
        cache->cc_dirty_bind_ids = (uint32_t*)((uint8_t*)mem + cb_start);
        const uint64_t ct_start = (cb_start + (uint64_t)BUSTER_TAPE_CACHE_CC_DIRTY_MAX * sizeof(uint32_t) + 63u) & ~UINT64_C(63);
        cache->cc_dirty_tag_ids = (uint32_t*)((uint8_t*)mem + ct_start);
        const uint64_t cg_start = (ct_start + (uint64_t)BUSTER_TAPE_CACHE_CC_DIRTY_MAX * sizeof(uint32_t) + 63u) & ~UINT64_C(63);
        cache->cc_dirty_global_ids = (uint32_t*)((uint8_t*)mem + cg_start);
        cache->perm_active_snap = UINT32_MAX;
        cache->front_active_snap = UINT32_MAX;
        cache->cc_active_snap = UINT32_MAX;
        const uint64_t raw_blob = cg_start + (uint64_t)BUSTER_TAPE_CACHE_CC_DIRTY_MAX * sizeof(uint32_t);
        const uintptr_t blob_addr = ((uintptr_t)mem + raw_blob + BUSTER_TAPE_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_TAPE_HUGE_PAGE - 1u);
        const uint64_t blob_start = (uint64_t)(blob_addr - (uintptr_t)mem);
        (void)madvise(mem, blob_start, MADV_NOHUGEPAGE);
        (void)madvise((void*)blob_addr, BUSTER_TAPE_CACHE_META_BYTES - blob_start, MADV_HUGEPAGE);
        cache->blob_pool = (uint8_t*)blob_addr;
        cache->blob_cap = BUSTER_TAPE_CACHE_META_BYTES - blob_start;
        cache->text_pool_used = (uint32_t)BUSTER_TAPE_CACHE_TEXT_START;
        for (uint32_t i = 0; i < BUSTER_TAPE_CACHE_DIRS_MAX; i += 1u)
        {
            cache->dir_fds[i] = -2;
        }
        bool ok = tape_arena_init(&cache->arena, BUSTER_TAPE_RESERVATION);
        if (ok)
        {
            TapeArena* const a = &cache->arena;
            TapeLaneSpans* const ls = &cache->spans;
            uint8_t* const fraw = (uint8_t*)tape_arena_span(a, BUSTER_FRONT_SPAN_BYTES + BUSTER_FRONT_HUGE);
            ls->front_span = fraw != NULL ? (uint8_t*)(((uintptr_t)fraw + BUSTER_FRONT_HUGE - 1u) & ~(uintptr_t)(BUSTER_FRONT_HUGE - 1u)) : NULL;
            if (ls->front_span != NULL)
            {
                // Pack all 13 persistent front snapshot arrays into [34 MB .. 35 MB) inside front_span's warm 2 MB huge page (#4638).
                uint64_t fp = BUSTER_TAPE_CACHE_HEAP_START;
                ls->front_macros = ls->front_span + fp;
                fp = (fp + (uint64_t)BUSTER_TAPE_CACHE_FRONT_MACROS_CAP * sizeof(FrontMacro) + 63u) & ~UINT64_C(63);
                ls->front_body_kinds = ls->front_span + fp;
                fp = (fp + BUSTER_TAPE_CACHE_FRONT_BODY_CAP + 64u + 63u) & ~UINT64_C(63);
                ls->front_body_flags = ls->front_span + fp;
                fp = (fp + BUSTER_TAPE_CACHE_FRONT_BODY_CAP + 64u + 63u) & ~UINT64_C(63);
                ls->front_body_data = (uint32_t*)(ls->front_span + fp);
                fp = (fp + ((uint64_t)BUSTER_TAPE_CACHE_FRONT_BODY_CAP + 16u) * 4u + 63u) & ~UINT64_C(63);
                ls->front_body_spell = (uint32_t*)(ls->front_span + fp);
                fp = (fp + ((uint64_t)BUSTER_TAPE_CACHE_FRONT_BODY_CAP + 16u) * 4u + 63u) & ~UINT64_C(63);
                ls->front_param_ids = (uint32_t*)(ls->front_span + fp);
                fp = (fp + (uint64_t)BUSTER_TAPE_CACHE_FRONT_PARAM_CAP * 4u + 63u) & ~UINT64_C(63);
                ls->front_infos = ls->front_span + fp;
                fp = (fp + (uint64_t)BUSTER_TAPE_CACHE_FRONT_INFOS_CAP * sizeof(FrontFileInfo) + 63u) & ~UINT64_C(63);
                ls->front_names = ls->front_span + fp;
                fp = (fp + BUSTER_TAPE_CACHE_FRONT_NAMES_CAP + 63u) & ~UINT64_C(63);
                ls->front_numbers = ls->front_span + fp;
                fp = (fp + (uint64_t)BUSTER_TAPE_CACHE_FRONT_NUMBERS_CAP * sizeof(TapeNumber) + 63u) & ~UINT64_C(63);
                ls->front_strings = ls->front_span + fp;
                fp = (fp + (uint64_t)BUSTER_TAPE_CACHE_FRONT_STRINGS_CAP * sizeof(TapeString) + 63u) & ~UINT64_C(63);
                ls->front_string_bytes = ls->front_span + fp;
                fp = (fp + BUSTER_TAPE_CACHE_FRONT_STRBYTES_CAP + 64u + 63u) & ~UINT64_C(63);
                ls->front_info_paths = (uint32_t*)(ls->front_span + fp);
                fp = (fp + (uint64_t)BUSTER_TAPE_CACHE_FRONT_INFO_PATHS_CAP * 4u + 63u) & ~UINT64_C(63);
                ls->front_includes = ls->front_span + fp;
                fp = (fp + (uint64_t)BUSTER_TAPE_CACHE_FRONT_INCLUDES_CAP * sizeof(FrontIncludeEntry) + 63u) & ~UINT64_C(63);
                ok = ok && fp <= BUSTER_TAPE_CACHE_UNIT_HEAP;
            }
            ls->ident_span = tape_arena_span(a, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeSlot));
            ls->ident_aside = tape_arena_span(a, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeSlot));
            ls->ident_slot_of = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(uint32_t));
            ls->ident_bytes = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_IDENT_BYTES_MAX);
            for (uint32_t s = TAPE_SECTION_TEXT; s < TAPE_SECTION_COUNT; s += 1u)
            {
                if (s != TAPE_SECTION_BSS && s != TAPE_SECTION_TBSS)
                {
                    const uint64_t cap = s == TAPE_SECTION_TEXT ? BUSTER_TAPE_TEXT_MAX : BUSTER_TAPE_DATA_MAX;
                    ls->section_bytes[s] = (uint8_t*)tape_arena_span(a, cap);
                    ls->relocs[s] = tape_arena_span(a, (uint64_t)BUSTER_TAPE_RELOCS_MAX * sizeof(TapeReloc));
                    ok = ok && ls->section_bytes[s] != NULL && ls->relocs[s] != NULL;
                }
            }
            ls->scratch = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_SCRATCH_MAX);
            ls->syms = tape_arena_span(a, (uint64_t)BUSTER_TAPE_SYMS_MAX * sizeof(TapeObjSym));
            ls->sym_calls = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_SYMS_MAX);
            ls->fixups = tape_arena_span(a, (uint64_t)BUSTER_TAPE_RELOCS_MAX * sizeof(TapeReloc));
            ls->functions = tape_arena_span(a, (uint64_t)BUSTER_TAPE_FUNCTIONS_MAX * sizeof(TapeFunctionRange));
            ls->returns = tape_arena_span(a, (uint64_t)BUSTER_TAPE_RETURNS_MAX * sizeof(uint64_t));
            ls->obj_names = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_NAMES_MAX);
            ls->aliases = tape_arena_span(a, (uint64_t)BUSTER_TAPE_ALIASES_MAX * sizeof(TapeReloc));
            ls->cc = tape_arena_span(a, sizeof(TapeCC) + 4096u);
            ls->bindings = tape_arena_span(a, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeValue));
            ls->tags = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u);
            ls->tag_marks = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u);
            ls->frame_idents = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u);
            ls->globals = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u);
            ls->types = tape_arena_span(a, (uint64_t)BUSTER_TAPE_TYPES_MAX * sizeof(TapeType));
            ls->type_classes = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_TYPES_MAX);
            ls->members = tape_arena_span(a, (uint64_t)BUSTER_TAPE_MEMBERS_MAX * sizeof(TapeMember));
            ls->member_buckets = tape_arena_span(a, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * sizeof(TapeMemberBucket));
            ls->member_buckets_other = tape_arena_span(a, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * sizeof(TapeMemberBucket));
            ls->member_indexes = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * 4u * 4u);
            ls->member_indexes_other = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * 4u * 4u);
            ls->params = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_PARAMS_MAX * 4u);
            ls->param_names = (uint32_t*)tape_arena_span(a, BUSTER_TAPE_PARAM_NAMES * 4u);
            ls->header_kinds = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_PRETTY_HEADER);
            ls->header_data = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_PRETTY_HEADER * 4u);
            ls->undo = tape_arena_span(a, (uint64_t)BUSTER_TAPE_UNDO_MAX * sizeof(TapeUndo));
            ls->controls = tape_arena_span(a, BUSTER_TAPE_CONTROL_STACK * sizeof(TapeControl));
            ls->labels = tape_arena_span(a, (uint64_t)BUSTER_TAPE_LABELS_MAX * sizeof(TapeLabel));
            ls->label_idents = (uint32_t*)tape_arena_span(a, ((uint64_t)BUSTER_TAPE_LABELS_MAX + 16u) * 4u);
            ls->label_refs = tape_arena_span(a, (uint64_t)BUSTER_TAPE_LABEL_REFS_MAX * sizeof(TapeLabelRef));
            ls->cases = tape_arena_span(a, (uint64_t)BUSTER_TAPE_CASES_MAX * sizeof(TapeCase));
            ls->f80_values = tape_arena_span(a, (uint64_t)BUSTER_TAPE_F80_MAX * sizeof(TapeF80));
            ls->sym_targets = (uint64_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_SYMS_MAX * 8u);
            ls->replay_kinds = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_REPLAY_MAX + BUSTER_TAPE_WINDOW_PAD);
            ls->replay_data = (uint32_t*)tape_arena_span(a, ((uint64_t)BUSTER_TAPE_REPLAY_MAX + BUSTER_TAPE_WINDOW_PAD) * 4u);
            ls->replay_pairs = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_REPLAY_MAX + 2u * BUSTER_TAPE_WINDOW_PAD);
            ls->window_pairs = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_WINDOW_PAIRS_MAX + 2u * BUSTER_TAPE_WINDOW_PAD);
            ls->census = (uint32_t*)tape_arena_span(a, ((uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX + 32u) * 4u);
            ls->census_params = (uint32_t*)tape_arena_span(a, ((uint64_t)BUSTER_TAPE_PARAM_NAMES + 16u) * 4u);
            const uint64_t scan_tokens = BUSTER_TAPE_WINDOW_PAIRS_MAX;
            const uint64_t scan_scratch = scan_tokens < BUSTER_TAPE_CENSUS_TOKENS ? scan_tokens : BUSTER_TAPE_CENSUS_TOKENS;
            ls->window_scan_blocks = tape_arena_span(a, (scan_tokens / 64u + 2u) * sizeof(TapeScanBlock) + (16u + 3u * (scan_tokens + BUSTER_TAPE_SCAN_ROOM) + 2u * (scan_scratch + BUSTER_TAPE_SCAN_ROOM)) * 4u);
            ls->enum_values = (int64_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_ENUM_VALUES * 8u);
            ls->deferred = tape_arena_span(a, (uint64_t)BUSTER_TAPE_DEFERRED_MAX * sizeof(TapeDeferred));
            ls->deferred_kinds = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_DEFERRED_TOKENS);
            ls->deferred_data = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_DEFERRED_TOKENS * 4u);
            ls->deferred_names = (uint32_t*)tape_arena_span(a, (uint64_t)BUSTER_TAPE_DEFERRED_NAMES * 4u);
            ls->deferred_body_kinds = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_DEFERRED_TOKENS + 2u * BUSTER_TAPE_WINDOW_PAD);
            ls->deferred_body_data = (uint32_t*)tape_arena_span(a, ((uint64_t)BUSTER_TAPE_DEFERRED_TOKENS + 2u * BUSTER_TAPE_WINDOW_PAD) * 4u);
            ls->deferred_body_pairs = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_DEFERRED_TOKENS + 3u * BUSTER_TAPE_WINDOW_PAD);
            ls->raw_func_kinds = (uint8_t*)tape_arena_span(a, BUSTER_TAPE_RAW_FUNC_TOKENS + 256u);
            ls->raw_func_data = (uint32_t*)tape_arena_span(a, ((uint64_t)BUSTER_TAPE_RAW_FUNC_TOKENS + 256u) * 4u);
            const uint64_t def_tokens = BUSTER_TAPE_DEFERRED_TOKENS;
            const uint64_t def_scratch = def_tokens < BUSTER_TAPE_CENSUS_TOKENS ? def_tokens : BUSTER_TAPE_CENSUS_TOKENS;
            ls->deferred_scan_blocks = tape_arena_span(a, (def_tokens / 64u + 2u) * sizeof(TapeScanBlock) + (16u + 3u * (def_tokens + BUSTER_TAPE_SCAN_ROOM) + 2u * (def_scratch + BUSTER_TAPE_SCAN_ROOM)) * 4u);
            ls->report_text = (char*)tape_arena_span(a, UINT64_C(1) << 22);
            ls->persistent_end = (a->used + BUSTER_TAPE_PAGE - 1u) & ~(BUSTER_TAPE_PAGE - 1u);
            a->used = ls->persistent_end;
            a->spans = ls;
            ok = ok && ls->front_span != NULL && ls->front_macros != NULL && ls->front_body_kinds != NULL && ls->front_body_flags != NULL &&
                 ls->front_body_data != NULL && ls->front_body_spell != NULL && ls->front_param_ids != NULL && ls->front_infos != NULL &&
                 ls->front_names != NULL && ls->front_numbers != NULL && ls->front_strings != NULL && ls->front_string_bytes != NULL &&
                 ls->front_info_paths != NULL && ls->front_includes != NULL &&
                 ls->ident_span != NULL && ls->ident_aside != NULL && ls->ident_slot_of != NULL && ls->ident_bytes != NULL &&
                 ls->scratch != NULL && ls->syms != NULL && ls->sym_calls != NULL && ls->fixups != NULL && ls->functions != NULL && ls->returns != NULL && ls->obj_names != NULL && ls->aliases != NULL &&
                 ls->cc != NULL && ls->bindings != NULL && ls->tags != NULL && ls->tag_marks != NULL && ls->frame_idents != NULL && ls->globals != NULL &&
                 ls->types != NULL && ls->type_classes != NULL && ls->members != NULL && ls->member_buckets != NULL && ls->member_buckets_other != NULL &&
                 ls->member_indexes != NULL && ls->member_indexes_other != NULL &&
                 ls->params != NULL && ls->param_names != NULL && ls->header_kinds != NULL && ls->header_data != NULL && ls->undo != NULL && ls->controls != NULL && ls->labels != NULL && ls->label_idents != NULL &&
                 ls->label_refs != NULL && ls->cases != NULL && ls->f80_values != NULL && ls->sym_targets != NULL && ls->replay_kinds != NULL && ls->replay_data != NULL &&
                 ls->replay_pairs != NULL && ls->window_pairs != NULL && ls->census != NULL && ls->census_params != NULL && ls->window_scan_blocks != NULL && ls->enum_values != NULL &&
                 ls->deferred != NULL && ls->deferred_kinds != NULL && ls->deferred_data != NULL && ls->deferred_names != NULL && ls->deferred_body_kinds != NULL &&
                 ls->deferred_body_data != NULL && ls->deferred_body_pairs != NULL && ls->raw_func_kinds != NULL && ls->raw_func_data != NULL && ls->deferred_scan_blocks != NULL && ls->report_text != NULL;
        }
        if (!ok)
        {
            c_tape_lane_cache_destroy(cache);
            cache = NULL;
        }
    }
    return cache;
}

void c_tape_lane_cache_destroy(CTapeLaneCache* cache)
{
    if (cache != NULL)
    {
        tape_cache_dirs_reset(cache);
        tape_arena_destroy(&cache->arena);
        (void)munmap(cache, cache->meta_size);
    }
}
#endif // !BUSTER_TAPE_VARIANT

// The compile. `window_tokens` and `segment_tokens` are the tests' (0: the front's own sizes): a unit's object must
// not depend on where its tokens fall in the windows.
#if BUSTER_TAPE_DWARF && BUSTER_TAPE_REPORT
int c_tape_compile_rg(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#elif BUSTER_TAPE_DWARF
int c_tape_compile_g(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#elif BUSTER_TAPE_REPORT && BUSTER_TAPE_WALL
int c_tape_compile_wr(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#elif BUSTER_TAPE_REPORT
int c_tape_compile_r(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#elif BUSTER_TAPE_WALL
int c_tape_compile_w(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#else
static int c_tape_compile(const CTapeRequest* request, uint32_t window_tokens, uint32_t segment_tokens)
#endif
{
    int status = 1;
    char default_output[1024];
    const char* output = request != NULL ? request->output_path : NULL;
    bool ready = request != NULL && request->input_path != NULL;
    if (ready && output == NULL && request->object_memory == NULL)
    {
        ready = c_tape_default_output_path(request->input_path, default_output, sizeof(default_output));
        output = default_output;
    }
    bool cached_done = false;
#if BUSTER_TAPE_CACHE
    // (Standard input's text, #4251, is the uncached path's: the cached one reads the main file by its path. So is a
    // unit with a stack protector: a snapshot's restore runs tape_cc_init_tables alone, not tape_cc_init, which takes
    // the returns' checks' places and interns __stack_chk_fail. So is already-preprocessed input (#4251): a lane's
    // snapshot carries an earlier unit's macro table, builtins included, which a preprocessed unit must not expand.)
    if (ready && request->lane_cache != NULL && !request->tape_pipe && window_tokens == 0 && segment_tokens == 0 && request->include_count == 0 &&
        request->input_text == NULL && request->stack_protector == 0 && !request->preprocessed)
    {
        const int cstatus = c_tape_compile_cached(request, output, request->lane_cache);
        if (cstatus != 2)
        {
            status = cstatus;
            cached_done = true;
        }
    }
#endif
    TapeArena arena = { 0 };
    if (!cached_done && ready && tape_arena_init(&arena, BUSTER_TAPE_RESERVATION))
    {
        // (Whether the unit is large, the front decides from the main file it opens.)
        arena.huge_way = request->avoid_huge_pages ? BUSTER_TAPE_HUGE_NONE :
                         (tape_huge_way_forced != BUSTER_TAPE_HUGE_NONE ? tape_huge_way_forced :
                          (request->huge_way != 0 ? request->huge_way : BUSTER_TAPE_HUGE_UNREAD));
        arena.huge = false;
        Tape tape = { 0 };
        const char* bail = NULL;
        if (tape_front_open(&tape, &arena, request))
        {
            if (window_tokens != 0)
            {
                tape_front_window(&tape, window_tokens, segment_tokens, false);
            }
            if (request->mark_stage != NULL)
            {
                request->mark_stage(request->clock_context, request->stage_setup);
            }
            // Where asked, the front on a thread of its own: the generator reads the pipe's view of the tape
            // (c_tape_pipe.c), whose thread starts once the unit outlasts its first window, where the compile may run
            // on two CPUs (before the first, where a test asks). On single-threaded compiles, prime the first window
            // before reserving generator/ELF tables so unity builds whose tiny root file #includes megabytes of
            // headers/code promote arena.huge before .text/.rodata/bindings are allocated (#3743).
            // (The reporting variant reads each token's place beside it, which the pipe's windows don't carry: it
            // stays on one thread.)
            Tape* const view = request->tape_pipe && !BUSTER_TAPE_REPORT ? tape_pipe_open(&tape, &arena, request->tape_pipe_thread) : NULL;
            if (view == NULL)
            {
                (void)tape_refill(&tape, 0);
            }
            TapeCompiled compiled;
            bool compiled_ok = (view != NULL || tape.bail == NULL) && tape_cc_compile(view != NULL ? view : &tape, &arena, request, &compiled);
            // Whether it left for a warning the reporting variant says (#4403): the generator's word, on its own tape.
            tape.bail_reportable = !compiled_ok && (view != NULL ? view : &tape)->bail_reportable;
            if (view != NULL)
            {
                tape_pipe_close(view, request->out_pipe_windows);
            }
            compiled_ok = compiled_ok && tape.bail == NULL;
            if (compiled_ok && request->dependencies != NULL)
            {
                // -MD and its kin (#3820): the files the front read, before the object is written, as the full pipeline
                // publishes its rule after its object; a rule the callback can't take leaves the unit.
                uint32_t count = 0;
                const CTapeDependency* const files = tape_front_dependencies(&tape, &count);
                compiled_ok = files != NULL && request->dependencies(request->dependency_context, files, count);
                tape.bail = compiled_ok ? NULL : "a dependency rule the driver couldn't take";
            }
            if (compiled_ok && request->shown != NULL)
            {
                // -H (#4251): the files the main file's includes entered, for the driver to print once the unit is
                // the path's.
                uint32_t count = 0;
                const CTapeShown* const files = tape_front_shown(&tape, &count);
                compiled_ok = files != NULL && request->shown(request->shown_context, files, count);
                tape.bail = compiled_ok ? NULL : "-H's list the driver couldn't take";
            }
            if (request->mark_stage != NULL)
            {
                // One stage: the front's work happens inside the generator's pulls, or beside them.
                request->mark_stage(request->clock_context, request->stage_codegen);
            }
            if (compiled_ok)
            {
                // -S (#3817's step 2): the file's pieces (iovecs, CTapePiece's layout) to the driver's writer of its
                // text, which may still leave the unit; a link's unit (object_memory): its bytes in memory.
                const TapeElfImage* const image = compiled.image;
                status = request->object_sink != NULL ? request->object_sink(request->object_sink_context, (const CTapePiece*)image->vector_list, image->vector_count, image->file_size, &bail) :
                         request->object_memory != NULL ? tape_object_copy(&compiled, request) :
                                                          tape_object_write(&compiled, output) == 0 ? 0 : -1;
                if (request->mark_stage != NULL)
                {
                    request->mark_stage(request->clock_context, request->stage_object_write);
                }
                if (request->out_token_count != NULL)
                {
                    *request->out_token_count = (uint32_t)tape.tokens;
                }
            }
            else
            {
                bail = tape.bail != NULL ? tape.bail : "the tape path's generator refused the unit";
            }
            tape_front_close(&tape);
        }
        else
        {
            bail = tape.bail != NULL ? tape.bail : "the tape path's front could not start";
        }
        if (status == 1 && request->out_bail_reason != NULL)
        {
            *request->out_bail_reason = bail;
        }
        if (status == 1 && request->out_bail_reportable != NULL)
        {
            *request->out_bail_reportable = tape.bail_reportable;
        }
        if (request->release || status != 0)
        {
            tape_arena_destroy(&arena);
        }
    }
    return status;
}

#if BUSTER_TAPE_DWARF && BUSTER_TAPE_REPORT
int c_tape_try_compile_rg(const CTapeRequest* request)
{
    return c_tape_compile_rg(request, 0, 0);
}
#elif BUSTER_TAPE_DWARF
int c_tape_try_compile_g(const CTapeRequest* request)
{
    return c_tape_compile_g(request, 0, 0);
}
#elif BUSTER_TAPE_REPORT && BUSTER_TAPE_WALL
int c_tape_try_compile_wr(const CTapeRequest* request)
{
    return c_tape_compile_wr(request, 0, 0);
}
#elif BUSTER_TAPE_REPORT
int c_tape_try_compile_r(const CTapeRequest* request)
{
    return c_tape_compile_r(request, 0, 0);
}
#elif BUSTER_TAPE_WALL
int c_tape_try_compile_w(const CTapeRequest* request)
{
    return c_tape_compile_w(request, 0, 0);
}
#else
int c_tape_try_compile(const CTapeRequest* request)
{
    return c_tape_compile(request, 0, 0);
}

#include "buster/compiler/c_tape_test.c"
#endif
