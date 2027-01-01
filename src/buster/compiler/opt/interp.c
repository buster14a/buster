// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path standalone M1a IR interpreter (#5520, #5524 Opt-3.2):
//   - 100% iterative explicit call-frame stack (zero recursion, bounded steps & call depth).
//   - Simultaneous parallel phi evaluation on CFG edge transfer.
//   - 4 KiB page-mapped, guard-page-separated synthetic address space:
//       * Strict object bounds on all ordinary loads/stores/aggregates/atomics (traps OOB/UAF/NULL/RO).
//       * T3 aligned page-safe block loads (#4969/#5524): allows same-page bytes in suppressed lanes
//         while trapping immediately on unmapped guard pages, unaligned addresses, or OOB active lanes.
//   - Definedness shadow (#5568): a bit per value bit for SSA values and a bit per memory bit for alloca/malloc
//     storage; an undefined branch condition, address, divisor, external-call argument or entry return traps.
//   - Deterministic observable trace of volatile, _Atomic, fence & extern-call events.
//   - Explicit host libc forwarding allowlist (mechanically verified against all 220 c-testsuite files
//     at 5c7275656d751de0e68b2d340a95b5681858ed07) with virtual in-memory FILE* table & strict refusal.
// Standalone test/oracle tool: NOT linked into lean static buster-cc or buster-opt.
#pragma once

#include <buster/isa.h>
#include <math.h>
#include <stdlib.h>
#include <buster/compiler/number.c>
#include <buster/compiler/opt/verify.c>

#define BUSTER_WF_INTERP_VA_OBJ_BASE UINT64_C(0x0010000000000000)
#define BUSTER_WF_INTERP_TAG_MASK UINT64_C(0xFFFF000000000000)
#define BUSTER_WF_INTERP_TAG_FN UINT64_C(0x0001000000000000)
#define BUSTER_WF_INTERP_TAG_EXTFN UINT64_C(0x0002000000000000)
#define BUSTER_WF_INTERP_TAG_BLOCK UINT64_C(0x0003000000000000)
#define BUSTER_WF_INTERP_TAG_FILE UINT64_C(0x0004000000000000)
#define BUSTER_WF_INTERP_PAGE_SIZE UINT64_C(4096)
#define BUSTER_WF_INTERP_MAX_DYN_ALLOCA (UINT64_C(16) << 20)

#define BUSTER_WF_INTERP_MAX_DEPTH 512u
#define BUSTER_WF_INTERP_MAX_OBJS 8192u
#define BUSTER_WF_INTERP_MAX_VFILES 32u
#define BUSTER_WF_INTERP_MAX_FHANDLES 64u
#define BUSTER_WF_INTERP_OUT_CAP 262144u
#define BUSTER_WF_INTERP_TRACE_CAP 65536u
#define BUSTER_WF_INTERP_VAL_STACK_CAP 131072u
#define BUSTER_WF_INTERP_ARG_STACK_CAP 16384u
#define BUSTER_WF_INTERP_AGG_CAP 262144u

typedef struct WfInterpVal WfInterpVal;
struct WfInterpVal
{
    uint8_t ty;
    uint8_t pad0;
    uint16_t agg_size;
    uint32_t agg_off;
    union
    {
        uint64_t u64;
        uint64_t u128[2];
        float f32;
        double f64;
        WfF80 f80;
        uint8_t bytes[64];
    } v;
    // Definedness shadow (#5568): bit b of sh[k] set means bit b of v.bytes[k] is undefined. An aggregate over
    // 64 bytes keeps its shadow in WfInterpState.agg_sh at agg_off. All zero (memset) means fully defined.
    uint8_t sh[64];
};

typedef struct WfInterpObj WfInterpObj;
struct WfInterpObj
{
    uint64_t page_base;
    uint64_t base;
    uint32_t size;
    uint32_t mapped_bytes;
    uint8_t* data;
    // Shadow of data, indexed like it: bit b of sh[k] set means bit b of data[k] is undefined. NULL while every
    // byte is defined (globals, calloc storage, objects never given an undefined byte).
    uint8_t* sh;
    uint8_t kind;
    uint8_t readonly;
    uint8_t freed;
    uint8_t pad0;
};

enum WfInterpObjKind
{
    WF_IOBJ_GLOBAL = 1,
    WF_IOBJ_STACK = 2,
    WF_IOBJ_HEAP = 3,
};

typedef struct WfInterpVFile WfInterpVFile;
struct WfInterpVFile
{
    char name[128];
    uint8_t* data;
    uint32_t len;
    uint32_t cap;
    bool in_use;
};

typedef struct WfInterpFHandle WfInterpFHandle;
struct WfInterpFHandle
{
    uint32_t vfile_idx;
    uint32_t pos;
    uint8_t mode; // 1 = read, 2 = write, 3 = rw
    bool open;
};

typedef struct WfInterpFrame WfInterpFrame;
struct WfInterpFrame
{
    uint32_t func_idx;
    uint32_t cur_bb;
    uint32_t pc;
    uint32_t val_base;
    uint32_t arg_base;
    uint32_t arg_count;
    uint32_t obj_mark;
    uint32_t ret_dest_inst;
};

typedef struct WfInterpVaState WfInterpVaState;
struct WfInterpVaState
{
    uint32_t magic;
    uint32_t frame_idx;
    uint32_t next_arg;
    uint32_t active;
};

#define BUSTER_WF_INTERP_VA_MAGIC UINT32_C(0x56414C53)

typedef struct WfInterpState WfInterpState;
struct WfInterpState
{
    const WfOptModule* mod;
    uint64_t max_steps;
    uint64_t steps;
    uint64_t next_page_va;

    WfInterpObj* objs;
    uint32_t obj_count;
    uint32_t obj_cap;

    uint64_t* sym_addr;
    uint32_t sym_cap;

    WfInterpFrame* frames;
    uint32_t depth;

    WfInterpVal* val_stack;
    uint32_t val_used;
    WfInterpVal* arg_stack;
    uint32_t arg_used;

    uint8_t* agg_buf;
    uint8_t* agg_sh;
    uint32_t agg_used;
    uint32_t agg_cap;

    WfInterpVal* phi_tmp;
    uint32_t phi_tmp_cap;

    WfInterpVFile vfiles[BUSTER_WF_INTERP_MAX_VFILES];
    WfInterpFHandle fhandles[BUSTER_WF_INTERP_MAX_FHANDLES];

    WfOptInterpResult* res;
};

// ---------------------------------------------------------------------------
// 1. Error, Trace & Output Helpers
// ---------------------------------------------------------------------------

static void wf_interp_fail(WfInterpState* st, uint8_t err, const char* msg)
{
    if (st->res->ok)
    {
        st->res->ok = false;
        st->res->err = err;
        (void)snprintf(st->res->msg, sizeof(st->res->msg), "%s", msg);
    }
}

static void wf_interp_trace_push(WfInterpState* st, uint8_t kind, uint8_t mo, uint16_t sz,
                                 uint32_t sym_id, uint64_t addr, uint64_t v0, uint64_t v1)
{
    if (st->res->trace != NULL && st->res->trace_count < BUSTER_WF_INTERP_TRACE_CAP)
    {
        WfOptTraceEvent* const ev = &st->res->trace[st->res->trace_count++];
        ev->kind = kind;
        ev->mem_order = mo;
        ev->size_or_subop = sz;
        ev->sym_id = sym_id;
        ev->addr = addr;
        ev->val0 = v0;
        ev->val1 = v1;
    }
}

static void wf_interp_out_append(WfInterpState* st, bool is_err, const char* s, size_t n)
{
    char* const dst = is_err ? st->res->stderr_buf : st->res->stdout_buf;
    uint32_t* const lenp = is_err ? &st->res->stderr_len : &st->res->stdout_len;
    if (dst != NULL && n != 0u)
    {
        const uint32_t cur = *lenp;
        size_t copy = n;
        if (cur + 1u >= BUSTER_WF_INTERP_OUT_CAP)
        {
            copy = 0u;
        }
        else if (cur + copy >= BUSTER_WF_INTERP_OUT_CAP)
        {
            copy = (size_t)(BUSTER_WF_INTERP_OUT_CAP - 1u - cur);
        }
        if (copy != 0u)
        {
            memcpy(dst + cur, s, copy);
            *lenp = cur + (uint32_t)copy;
            dst[*lenp] = '\0';
        }
    }
}

// ---------------------------------------------------------------------------
// 2. Page-Mapped Guard-Page Memory Model (#4969 / #5524)
// ---------------------------------------------------------------------------

// UNINIT gives the object's bytes an all-undefined shadow (alloca, malloc, realloc's new storage, #5568).
static uint64_t wf_interp_alloc_obj(WfInterpState* st, uint32_t size, uint8_t kind, bool readonly, bool page_end_guard,
                                    bool uninit)
{
    uint64_t out = 0u;
    if (st->obj_count < st->obj_cap)
    {
        const uint32_t alloc_sz = size == 0u ? 1u : size;
        const uint32_t mapped = (alloc_sz + 4095u) & ~4095u;
        uint8_t* const data = (uint8_t*)calloc(1u, (size_t)mapped);
        uint8_t* const sh = (uninit && size != 0u) ? (uint8_t*)calloc(1u, (size_t)mapped) : NULL;
        if (data != NULL && (sh != NULL || !uninit || size == 0u))
        {
            const uint64_t pbase = st->next_page_va;
            // Advance by mapped + one unmapped 4 KiB guard page!
            st->next_page_va += (uint64_t)mapped + BUSTER_WF_INTERP_PAGE_SIZE;
            const uint32_t off_in_page = (page_end_guard && size <= mapped) ? (mapped - size) : 0u;
            // Fill same-page padding bytes outside the live object with deterministic 0xA5 sentinel.
            if (off_in_page > 0u)
            {
                memset(data, 0xA5, (size_t)off_in_page);
            }
            if (off_in_page + size < mapped)
            {
                memset(data + off_in_page + size, 0xA5, (size_t)(mapped - (off_in_page + size)));
            }
            WfInterpObj* const o = &st->objs[st->obj_count++];
            o->page_base = pbase;
            o->base = pbase + (uint64_t)off_in_page;
            o->size = size;
            o->mapped_bytes = mapped;
            o->data = data;
            o->sh = sh;
            if (sh != NULL)
            {
                memset(sh + off_in_page, 0xFF, (size_t)size);
            }
            o->kind = kind;
            o->readonly = readonly ? 1u : 0u;
            o->freed = 0u;
            o->pad0 = 0u;
            out = o->base;
        }
        else
        {
            free(data);
            free(sh);
            wf_interp_fail(st, WF_INTERP_ERR_OOM, "interpreter object backing allocation failed");
        }
    }
    else
    {
        wf_interp_fail(st, WF_INTERP_ERR_OOM, "interpreter object table full");
    }
    return out;
}

// Binary search over monotonically increasing page_base[] in O(log N).
static WfInterpObj* wf_interp_find_obj_by_page(WfInterpState* st, uint64_t addr)
{
    WfInterpObj* found = NULL;
    uint32_t lo = 0u;
    uint32_t hi = st->obj_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        const WfInterpObj* const o = &st->objs[mid];
        if (addr < o->page_base)
        {
            hi = mid;
        }
        else if (addr >= o->page_base + (uint64_t)o->mapped_bytes)
        {
            lo = mid + 1u;
        }
        else
        {
            found = &st->objs[mid];
            break;
        }
    }
    return found;
}

// Bounds/liveness check for an ordinary N-byte access at ADDR; returns the object or NULL after failing.
static WfInterpObj* wf_interp_mem_locate(WfInterpState* st, uint64_t addr, uint32_t n, bool is_write)
{
    WfInterpObj* found = NULL;
    if (addr == 0u)
    {
        wf_interp_fail(st, WF_INTERP_ERR_NULL_DEREF, is_write ? "null pointer write" : "null pointer read");
    }
    else
    {
        WfInterpObj* const o = wf_interp_find_obj_by_page(st, addr);
        if (o == NULL)
        {
            wf_interp_fail(st, WF_INTERP_ERR_OOB, is_write ? "write to unmapped/out-of-bounds address"
                                                           : "read from unmapped/out-of-bounds address");
        }
        else if (o->freed != 0u)
        {
            wf_interp_fail(st, WF_INTERP_ERR_UAF, is_write ? "use-after-free / dangling stack write"
                                                           : "use-after-free / dangling stack read");
        }
        else if (is_write && o->readonly != 0u)
        {
            wf_interp_fail(st, WF_INTERP_ERR_RO_WRITE, "write to read-only global (.rodata)");
        }
        else if (addr < o->base || addr - o->base > (uint64_t)o->size || n > o->size - (uint32_t)(addr - o->base))
        {
            wf_interp_fail(st, WF_INTERP_ERR_OOB, is_write ? "ordinary write out of allocation bounds"
                                                           : "ordinary read out of allocation bounds");
        }
        else
        {
            found = o;
        }
    }
    return found;
}

static bool wf_interp_bytes_defined(const uint8_t* sh, uint32_t n)
{
    uint8_t any = 0u;
    if (sh != NULL)
    {
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            any |= sh[i];
        }
    }
    return any == 0u;
}

// Read N bytes and their shadow (DST_SH may be NULL to drop it): the IR's loads and copies, which carry
// undefined bytes along (#5568).
static bool wf_interp_mem_read_sh(WfInterpState* st, uint64_t addr, uint8_t* dst, uint8_t* dst_sh, uint32_t n)
{
    bool ok = false;
    if (n == 0u)
    {
        ok = true;
    }
    else
    {
        WfInterpObj* const o = wf_interp_mem_locate(st, addr, n, false);
        if (o != NULL)
        {
            const size_t off = (size_t)(addr - o->page_base);
            memcpy(dst, o->data + off, (size_t)n);
            if (dst_sh != NULL)
            {
                if (o->sh != NULL)
                {
                    memcpy(dst_sh, o->sh + off, (size_t)n);
                }
                else
                {
                    memset(dst_sh, 0, (size_t)n);
                }
            }
            ok = true;
        }
    }
    return ok;
}

// Read N bytes that the interpreter or a libc function consumes as data: every byte must be defined (#5568).
static bool wf_interp_mem_read(WfInterpState* st, uint64_t addr, uint8_t* dst, uint32_t n)
{
    bool ok = false;
    if (n == 0u)
    {
        ok = true;
    }
    else
    {
        WfInterpObj* const o = wf_interp_mem_locate(st, addr, n, false);
        if (o != NULL)
        {
            const size_t off = (size_t)(addr - o->page_base);
            if (o->sh != NULL && !wf_interp_bytes_defined(o->sh + off, n))
            {
                wf_interp_fail(st, WF_INTERP_ERR_UNDEF_USE, "external call or interpreter reads uninitialized memory");
            }
            else
            {
                memcpy(dst, o->data + off, (size_t)n);
                ok = true;
            }
        }
    }
    return ok;
}

// Write N bytes with shadow SRC_SH (NULL: all defined).
static bool wf_interp_mem_write_sh(WfInterpState* st, uint64_t addr, const uint8_t* src, const uint8_t* src_sh, uint32_t n)
{
    bool ok = false;
    if (n == 0u)
    {
        ok = true;
    }
    else
    {
        WfInterpObj* const o = wf_interp_mem_locate(st, addr, n, true);
        if (o != NULL)
        {
            const size_t off = (size_t)(addr - o->page_base);
            if (o->sh == NULL && !wf_interp_bytes_defined(src_sh, n))
            {
                o->sh = (uint8_t*)calloc(1u, (size_t)o->mapped_bytes);
            }
            if (o->sh == NULL && !wf_interp_bytes_defined(src_sh, n))
            {
                wf_interp_fail(st, WF_INTERP_ERR_OOM, "interpreter shadow allocation failed");
            }
            else
            {
                memcpy(o->data + off, src, (size_t)n);
                if (o->sh != NULL)
                {
                    if (src_sh != NULL)
                    {
                        memcpy(o->sh + off, src_sh, (size_t)n);
                    }
                    else
                    {
                        memset(o->sh + off, 0, (size_t)n);
                    }
                }
                ok = true;
            }
        }
    }
    return ok;
}

static bool wf_interp_mem_write(WfInterpState* st, uint64_t addr, const uint8_t* src, uint32_t n)
{
    return wf_interp_mem_write_sh(st, addr, src, NULL, n);
}

static bool wf_interp_mem_read_cstr(WfInterpState* st, uint64_t addr, char* dst, size_t dst_cap, size_t* out_len)
{
    bool ok = false;
    size_t len = 0u;
    if (addr == 0u)
    {
        wf_interp_fail(st, WF_INTERP_ERR_NULL_DEREF, "null C-string pointer");
    }
    else
    {
        WfInterpObj* const o = wf_interp_find_obj_by_page(st, addr);
        if (o == NULL || o->freed != 0u || addr < o->base || addr >= o->base + (uint64_t)o->size)
        {
            wf_interp_fail(st, WF_INTERP_ERR_OOB, "C-string pointer out of bounds or freed");
        }
        else
        {
            const uint32_t avail = o->size - (uint32_t)(addr - o->base);
            const uint8_t* const p = o->data + (size_t)(addr - o->page_base);
            bool found_nul = false;
            const uint8_t* const psh = o->sh != NULL ? o->sh + (size_t)(addr - o->page_base) : NULL;
            bool undef = false;
            for (uint32_t i = 0u; i < avail && i + 1u < dst_cap; i += 1u)
            {
                if (psh != NULL && psh[i] != 0u)
                {
                    undef = true;
                    break;
                }
                dst[i] = (char)p[i];
                if (p[i] == 0u)
                {
                    len = i;
                    found_nul = true;
                    break;
                }
            }
            if (undef)
            {
                wf_interp_fail(st, WF_INTERP_ERR_UNDEF_USE, "C-string read reaches uninitialized bytes");
            }
            else if (found_nul)
            {
                ok = true;
            }
            else
            {
                wf_interp_fail(st, WF_INTERP_ERR_OOB, "unterminated C-string read past allocation bounds");
            }
        }
    }
    if (out_len != NULL)
    {
        *out_len = len;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 3. Value Masking & Typed Scalar Helpers
// ---------------------------------------------------------------------------

// Value bits of each type's low 64 bits, a table lookup rather than a switch since every scalar step masks.
static const uint64_t wf_interp_ty_mask64[WF_IR_TY_COUNT] = {
    [WF_IR_TY_VOID] = UINT64_MAX,
    [WF_IR_TY_I1] = UINT64_C(1),
    [WF_IR_TY_I8] = UINT64_C(0xFF),
    [WF_IR_TY_I16] = UINT64_C(0xFFFF),
    [WF_IR_TY_I32] = UINT64_C(0xFFFFFFFF),
    [WF_IR_TY_I64] = UINT64_MAX,
    [WF_IR_TY_I128] = UINT64_MAX,
    [WF_IR_TY_PTR] = UINT64_MAX,
    [WF_IR_TY_F32] = UINT64_MAX,
    [WF_IR_TY_F64] = UINT64_MAX,
    [WF_IR_TY_F80] = UINT64_MAX,
    [WF_IR_TY_V128] = UINT64_MAX,
    [WF_IR_TY_V256] = UINT64_MAX,
    [WF_IR_TY_V512] = UINT64_MAX,
    [WF_IR_TY_K8] = UINT64_C(0xFF),
    [WF_IR_TY_K16] = UINT64_C(0xFFFF),
    [WF_IR_TY_K32] = UINT64_C(0xFFFFFFFF),
    [WF_IR_TY_K64] = UINT64_MAX,
    [WF_IR_TY_AGG] = UINT64_MAX,
};

static uint64_t wf_interp_mask_u64(uint8_t ty, uint64_t v)
{
    return v & (ty < WF_IR_TY_COUNT ? wf_interp_ty_mask64[ty] : UINT64_MAX);
}

static int64_t wf_interp_sext_i64(uint8_t ty, uint64_t v)
{
    int64_t out = (int64_t)v;
    switch (ty)
    {
        case WF_IR_TY_I1: out = (v & 1u) != 0u ? -1 : 0; break;
        case WF_IR_TY_I8: out = (int64_t)(int8_t)(v & 0xFFu); break;
        case WF_IR_TY_I16: out = (int64_t)(int16_t)(v & 0xFFFFu); break;
        case WF_IR_TY_I32: out = (int64_t)(int32_t)(v & 0xFFFFFFFFu); break;
        default: out = (int64_t)v; break;
    }
    return out;
}

static __uint128_t wf_interp_to_u128(const WfInterpVal* x)
{
    return ((__uint128_t)x->v.u128[1] << 64) | (__uint128_t)x->v.u128[0];
}

static void wf_interp_from_u128(WfInterpVal* dst, __uint128_t val)
{
    memset(dst, 0, sizeof(*dst));
    dst->ty = WF_IR_TY_I128;
    dst->v.u128[0] = (uint64_t)val;
    dst->v.u128[1] = (uint64_t)(val >> 64);
}

// ---------------------------------------------------------------------------
// 3b. Definedness Shadow (#5568)
// ---------------------------------------------------------------------------
// Bit-precise for scalar integers through and/or/xor/not, shifts, extensions and truncation; add/sub/mul/neg
// poison every bit at or above the lowest undefined bit (a carry reaches only upward); any other operation's
// result is wholly undefined when an operand bit is. Branches, addresses, divisors, external-call arguments
// and the entry function's return refuse an undefined bit.

static bool wf_interp_ty_is_scalar_int(uint8_t ty)
{
    return (ty >= WF_IR_TY_I1 && ty <= WF_IR_TY_I64) || ty == WF_IR_TY_PTR || wf_ir_type_is_mask(ty);
}

static uint64_t wf_interp_sh64(const WfInterpVal* v)
{
    uint64_t s = 0u;
    memcpy(&s, v->sh, 8u);
    return wf_interp_mask_u64(v->ty, s);
}

static void wf_interp_set_sh64(WfInterpVal* v, uint64_t s)
{
    const uint64_t m = wf_interp_mask_u64(v->ty, s);
    memcpy(v->sh, &m, 8u);
}

static __uint128_t wf_interp_sh128(const WfInterpVal* v)
{
    uint64_t w[2];
    memcpy(w, v->sh, 16u);
    return ((__uint128_t)w[1] << 64) | (__uint128_t)w[0];
}

static void wf_interp_set_sh128(WfInterpVal* v, __uint128_t s)
{
    const uint64_t w[2] = { (uint64_t)s, (uint64_t)(s >> 64) };
    memcpy(v->sh, w, 16u);
}

// Bits at or above the lowest set bit of S: what a carry chain from an undefined bit can reach.
static uint64_t wf_interp_smear_up64(uint64_t s)
{
    return s == 0u ? 0u : ~((s & (0u - s)) - 1u);
}

static __uint128_t wf_interp_smear_up128(__uint128_t s)
{
    return s == 0u ? (__uint128_t)0u : ~((s & (0u - s)) - 1u);
}

// The value's shadow bytes and how many of them carry meaning (f80: 10 of its 16).
static const uint8_t* wf_interp_val_sh_bytes(const WfInterpState* st, const WfInterpVal* v, uint32_t* out_n)
{
    const uint8_t* p = v->sh;
    uint32_t n = 0u;
    if (v->ty == WF_IR_TY_AGG)
    {
        n = v->agg_size;
        if (n > 64u)
        {
            p = (v->agg_off + n <= st->agg_used) ? st->agg_sh + v->agg_off : NULL;
        }
    }
    else if (v->ty == WF_IR_TY_F80)
    {
        n = 10u;
    }
    else
    {
        n = wf_ir_type_bytes(v->ty);
    }
    *out_n = p != NULL ? n : 0u;
    return p;
}

static bool wf_interp_val_undef_wide(const WfInterpState* st, const WfInterpVal* v)
{
    uint32_t n = 0u;
    const uint8_t* const p = wf_interp_val_sh_bytes(st, v, &n);
    return !wf_interp_bytes_defined(p, n);
}

// Scalars test their masked low shadow word inline; wider values scan their shadow bytes.
static inline bool wf_interp_val_undef(const WfInterpState* st, const WfInterpVal* v)
{
    return wf_interp_ty_is_scalar_int(v->ty) ? (wf_interp_sh64(v) != 0u) : wf_interp_val_undef_wide(st, v);
}

// Make every bit of V (already typed) undefined. A large aggregate gets a fresh agg_buf range, since several
// values may share the one it points at.
static void wf_interp_set_sh_all(WfInterpState* st, WfInterpVal* v)
{
    if (v->ty == WF_IR_TY_AGG && v->agg_size > 64u)
    {
        const uint32_t n = v->agg_size;
        if (v->agg_off + n <= st->agg_used && st->agg_used + n <= st->agg_cap)
        {
            memcpy(st->agg_buf + st->agg_used, st->agg_buf + v->agg_off, n);
            memset(st->agg_sh + st->agg_used, 0xFF, n);
            v->agg_off = st->agg_used;
            st->agg_used += n;
        }
        else
        {
            wf_interp_fail(st, WF_INTERP_ERR_OOM, "agg buffer exhausted");
        }
    }
    else if (v->ty == WF_IR_TY_AGG)
    {
        memset(v->sh, 0xFF, v->agg_size);
    }
    else if (wf_interp_ty_is_scalar_int(v->ty))
    {
        wf_interp_set_sh64(v, UINT64_MAX);
    }
    else
    {
        memset(v->sh, 0xFF, wf_ir_type_bytes(v->ty));
    }
}

static void wf_interp_refuse_undef(WfInterpState* st, const char* what)
{
    char msg[160];
    (void)snprintf(msg, sizeof(msg), "%s depends on an undefined value", what);
    wf_interp_fail(st, WF_INTERP_ERR_UNDEF_USE, msg);
}

// True when V is defined; otherwise fails naming WHAT.
static bool wf_interp_require_defined(WfInterpState* st, const WfInterpVal* v, const char* what)
{
    const bool defined = !wf_interp_val_undef(st, v);
    if (!defined)
    {
        wf_interp_refuse_undef(st, what);
    }
    return defined;
}

// ---------------------------------------------------------------------------
// Floating-point values. x87's format is computed in integer code (compiler/number.c), so that every host agrees.
// ---------------------------------------------------------------------------

static WfRealFormat wf_interp_real_format(uint8_t ty)
{
    return ty == WF_IR_TY_F32 ? WF_REAL_F32 : (ty == WF_IR_TY_F64 ? WF_REAL_F64 : WF_REAL_F80);
}

static WfReal wf_interp_real(const WfInterpVal* v)
{
    WfReal value;
    memcpy(&value, v->v.bytes, sizeof(value));
    return value;
}

static void wf_interp_set_real(WfInterpVal* dst, uint8_t ty, WfReal value)
{
    memset(dst, 0, sizeof(*dst));
    dst->ty = ty;
    memcpy(dst->v.bytes, &value, ty == WF_IR_TY_F32 ? 4u : (ty == WF_IR_TY_F64 ? 8u : 10u));
}

// An x87 instruction on two long doubles, A op B. Its NaNs aren't the folded ones of wf_real_binary: an invalid operation
// gives the negative quiet one, a quiet NaN goes before a signaling one, and of two alike the larger significand stays, or
// the positive one (Intel SDM vol. 1, table 4-7).
static WfF80 wf_interp_x87(WfRealOp op, WfF80 a, WfF80 b)
{
    WfF80 result = wf_real_binary(WF_REAL_F80, op, (WfReal){ .f80 = a }, (WfReal){ .f80 = b }).f80;
    if (wf_f80_is_nan(result))
    {
        const uint64_t quiet = UINT64_C(0x4000000000000000);
        uint64_t significand[2];
        uint16_t top[2];
        wf_ldouble_split(a, &significand[0], &top[0]);
        wf_ldouble_split(b, &significand[1], &top[1]);
        const bool nan[2] = { wf_f80_is_nan(a), wf_f80_is_nan(b) };
        if (!nan[0] && !nan[1])
        {
            result = wf_ldouble_join(UINT64_C(0xc000000000000000), 0xffffu);
        }
        else
        {
            uint32_t kept = nan[1] ? 1u : 0u;
            if (nan[0] && nan[1])
            {
                const bool calm[2] = { (significand[0] & quiet) != 0u, (significand[1] & quiet) != 0u };
                kept = calm[0] != calm[1] ? (calm[1] ? 1u : 0u)
                                          : (significand[0] != significand[1] ? (significand[1] > significand[0] ? 1u : 0u) : (top[1] < top[0] ? 1u : 0u));
            }
            result = wf_ldouble_join(significand[kept] | quiet, top[kept]);
        }
    }
    return result;
}

// fmal, which the code calls: a * b + c rounded once, and its NaNs are those of the two x87 instructions.
static WfF80 wf_interp_fmal(WfF80 a, WfF80 b, WfF80 c)
{
    const WfF80 result = wf_real_fma(WF_REAL_F80, (WfReal){ .f80 = a }, (WfReal){ .f80 = b }, (WfReal){ .f80 = c }).f80;
    return wf_f80_is_nan(result) ? wf_interp_x87(WF_REAL_ADD, wf_interp_x87(WF_REAL_MUL, a, b), c) : result;
}

// Whether the FCMP predicate PRED holds for A and B of FORMAT.
static bool wf_interp_fcmp(uint32_t pred, WfRealFormat format, WfReal a, WfReal b)
{
    uint32_t orders = 0u;
    switch (pred & BUSTER_WF_IR_FCMP_PRED_MASK)
    {
        case WF_IR_FCMP_OEQ: orders = WF_REAL_EQUAL; break;
        case WF_IR_FCMP_ONE: orders = WF_REAL_LESS | WF_REAL_GREATER; break;
        case WF_IR_FCMP_OLT: orders = WF_REAL_LESS; break;
        case WF_IR_FCMP_OLE: orders = WF_REAL_LESS | WF_REAL_EQUAL; break;
        case WF_IR_FCMP_OGT: orders = WF_REAL_GREATER; break;
        case WF_IR_FCMP_OGE: orders = WF_REAL_GREATER | WF_REAL_EQUAL; break;
        case WF_IR_FCMP_ORD: orders = WF_REAL_LESS | WF_REAL_EQUAL | WF_REAL_GREATER; break;
        case WF_IR_FCMP_UNO: orders = WF_REAL_UNORDERED; break;
        case WF_IR_FCMP_UEQ: orders = WF_REAL_UNORDERED | WF_REAL_EQUAL; break;
        case WF_IR_FCMP_UNE: orders = WF_REAL_UNORDERED | WF_REAL_LESS | WF_REAL_GREATER; break;
        case WF_IR_FCMP_ULT: orders = WF_REAL_UNORDERED | WF_REAL_LESS; break;
        case WF_IR_FCMP_ULE: orders = WF_REAL_UNORDERED | WF_REAL_LESS | WF_REAL_EQUAL; break;
        case WF_IR_FCMP_UGT: orders = WF_REAL_UNORDERED | WF_REAL_GREATER; break;
        case WF_IR_FCMP_UGE: orders = WF_REAL_UNORDERED | WF_REAL_GREATER | WF_REAL_EQUAL; break;
        default: break;
    }
    return ((uint32_t)wf_real_compare(format, a, b) & orders) != 0u;
}

// The last 6 of a long double's 16 bytes are padding (psABI 3.1.2): an x87 store writes the other 10, and a result in st0 has
// no more.
static void wf_interp_undefine_padding(uint8_t* sh)
{
    memset(sh + 10u, 0xFF, 6u);
}

// Byte image of VAL into DST and, when DST_SH is not NULL, its shadow into DST_SH.
static bool wf_interp_val_to_bytes(const WfInterpState* st, const WfInterpVal* val, uint8_t* dst, uint8_t* dst_sh,
                                   uint32_t* out_n)
{
    bool ok = true;
    uint32_t n = 0u;
    const uint8_t* sh_src = val->sh;
    if (val->ty == WF_IR_TY_AGG)
    {
        n = val->agg_size;
        if (n <= 64u)
        {
            memcpy(dst, val->v.bytes, n);
        }
        else if (val->agg_off + n <= st->agg_used)
        {
            memcpy(dst, st->agg_buf + val->agg_off, n);
            sh_src = st->agg_sh + val->agg_off;
        }
        else
        {
            ok = false;
        }
    }
    else
    {
        n = wf_ir_type_bytes(val->ty);
        if (val->ty == WF_IR_TY_F32)
        {
            memcpy(dst, &val->v.f32, 4u);
        }
        else if (val->ty == WF_IR_TY_F64)
        {
            memcpy(dst, &val->v.f64, 8u);
        }
        else if (val->ty == WF_IR_TY_F80)
        {
            memcpy(dst, &val->v.f80, 16u);
        }
        else if (val->ty == WF_IR_TY_I128)
        {
            memcpy(dst, val->v.u128, 16u);
        }
        else if (wf_ir_type_is_vec(val->ty))
        {
            memcpy(dst, val->v.bytes, n);
        }
        else if (n != 0u && n <= 8u)
        {
            const uint64_t m = wf_interp_mask_u64(val->ty, val->v.u64);
            memcpy(dst, &m, n);
        }
        else
        {
            ok = false;
        }
    }
    if (ok && dst_sh != NULL)
    {
        if (wf_interp_ty_is_scalar_int(val->ty))
        {
            const uint64_t m = wf_interp_sh64(val);
            memcpy(dst_sh, &m, n);
        }
        else
        {
            memcpy(dst_sh, sh_src, n);
        }
        if (val->ty == WF_IR_TY_F80)
        {
            wf_interp_undefine_padding(dst_sh);
        }
    }
    if (out_n != NULL)
    {
        *out_n = n;
    }
    return ok;
}

// Value of type TY from N bytes at SRC with shadow SRC_SH (NULL: all defined).
static bool wf_interp_bytes_to_val(WfInterpState* st, uint8_t ty, const uint8_t* src, const uint8_t* src_sh, uint32_t n,
                                   WfInterpVal* out)
{
    bool ok = true;
    uint8_t* sh_dst = NULL;
    memset(out, 0, sizeof(*out));
    out->ty = ty;
    if (ty == WF_IR_TY_AGG)
    {
        out->agg_size = (uint16_t)n;
        if (n <= 64u)
        {
            memcpy(out->v.bytes, src, n);
            sh_dst = out->sh;
        }
        else if (st->agg_used + n <= st->agg_cap)
        {
            out->agg_off = st->agg_used;
            memcpy(st->agg_buf + out->agg_off, src, n);
            sh_dst = st->agg_sh + out->agg_off;
            st->agg_used += n;
        }
        else
        {
            ok = false;
        }
    }
    else if (ty == WF_IR_TY_F32 && n == 4u)
    {
        memcpy(&out->v.f32, src, 4u);
    }
    else if (ty == WF_IR_TY_F64 && n == 8u)
    {
        memcpy(&out->v.f64, src, 8u);
    }
    else if (ty == WF_IR_TY_F80 && n == 16u)
    {
        memcpy(&out->v.f80, src, 16u);
    }
    else if (ty == WF_IR_TY_I128 && n == 16u)
    {
        memcpy(out->v.u128, src, 16u);
    }
    else if (wf_ir_type_is_vec(ty) && n == wf_ir_type_bytes(ty))
    {
        memcpy(out->v.bytes, src, n);
    }
    else if (n != 0u && n <= 8u && n == wf_ir_type_bytes(ty))
    {
        uint64_t u = 0u;
        memcpy(&u, src, n);
        out->v.u64 = wf_interp_mask_u64(ty, u);
    }
    else
    {
        ok = false;
    }
    if (ok)
    {
        if (sh_dst == NULL)
        {
            sh_dst = out->sh;
        }
        if (src_sh != NULL)
        {
            memcpy(sh_dst, src_sh, n);
        }
        else
        {
            memset(sh_dst, 0, n);
        }
        if (wf_interp_ty_is_scalar_int(ty))
        {
            wf_interp_set_sh64(out, wf_interp_sh64(out));
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 4. Safe C17 Printf Formatter Over Interpreter Values & Bounds-Checked Memory
// ---------------------------------------------------------------------------

// Whether an argument of type TY is what conversion CONV (length modifier LEN_MOD, 5 = L) reads (#5568):
// a mismatch such as printf("%g %d", (long)5, 3.0) would print bits of the wrong register class.
static bool wf_interp_printf_arg_matches(char conv, uint8_t len_mod, uint8_t ty)
{
    bool match = false;
    if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o' || conv == 'c')
    {
        match = ty >= WF_IR_TY_I1 && ty <= WF_IR_TY_I64;
    }
    else if (conv == 's' || conv == 'p')
    {
        match = ty == WF_IR_TY_PTR;
    }
    else if (len_mod == 5u)
    {
        match = ty == WF_IR_TY_F80;
    }
    else
    {
        match = ty == WF_IR_TY_F64 || ty == WF_IR_TY_F32;
    }
    return match;
}

static bool wf_interp_format_printf(WfInterpState* st, uint64_t fmt_addr, const WfInterpVal* args, uint32_t arg_cnt,
                                    char* dst_buf, size_t dst_cap, size_t* out_len)
{
    bool ok = true;
    size_t pos = 0u;
    char fmt[4096];
    size_t fmt_len = 0u;
    if (!wf_interp_mem_read_cstr(st, fmt_addr, fmt, sizeof(fmt), &fmt_len))
    {
        ok = false;
    }
    uint32_t ai = 0u;
    size_t i = 0u;
    while (ok && i < fmt_len)
    {
        if (fmt[i] != '%')
        {
            if (pos + 1u < dst_cap)
            {
                dst_buf[pos++] = fmt[i];
            }
            i += 1u;
            continue;
        }
        if (i + 1u < fmt_len && fmt[i + 1u] == '%')
        {
            if (pos + 1u < dst_cap)
            {
                dst_buf[pos++] = '%';
            }
            i += 2u;
            continue;
        }
        // Build single conversion specifier spec[]
        char spec[64];
        size_t sp = 0u;
        spec[sp++] = fmt[i++];
        // Flags
        while (i < fmt_len && (fmt[i] == '-' || fmt[i] == '+' || fmt[i] == ' ' || fmt[i] == '#' || fmt[i] == '0'))
        {
            if (sp + 2u < sizeof(spec))
            {
                spec[sp++] = fmt[i];
            }
            i += 1u;
        }
        // Width
        if (i < fmt_len && fmt[i] == '*')
        {
            i += 1u;
            if (ai >= arg_cnt)
            {
                wf_interp_fail(st, WF_INTERP_ERR_BAD_VA, "printf '*' width missing argument");
                ok = false;
                break;
            }
            const int w = (int)wf_interp_sext_i64(args[ai].ty, args[ai].v.u64);
            ai += 1u;
            const int wn = snprintf(spec + sp, sizeof(spec) - sp, "%d", w);
            if (wn > 0 && sp + (size_t)wn < sizeof(spec))
            {
                sp += (size_t)wn;
            }
        }
        else
        {
            while (i < fmt_len && fmt[i] >= '0' && fmt[i] <= '9')
            {
                if (sp + 2u < sizeof(spec))
                {
                    spec[sp++] = fmt[i];
                }
                i += 1u;
            }
        }
        // Precision
        int prec_val = -1;
        if (i < fmt_len && fmt[i] == '.')
        {
            if (sp + 2u < sizeof(spec))
            {
                spec[sp++] = fmt[i];
            }
            i += 1u;
            if (i < fmt_len && fmt[i] == '*')
            {
                i += 1u;
                if (ai >= arg_cnt)
                {
                    wf_interp_fail(st, WF_INTERP_ERR_BAD_VA, "printf '.*' precision missing argument");
                    ok = false;
                    break;
                }
                prec_val = (int)wf_interp_sext_i64(args[ai].ty, args[ai].v.u64);
                ai += 1u;
                const int pn = snprintf(spec + sp, sizeof(spec) - sp, "%d", prec_val);
                if (pn > 0 && sp + (size_t)pn < sizeof(spec))
                {
                    sp += (size_t)pn;
                }
            }
            else
            {
                prec_val = 0;
                while (i < fmt_len && fmt[i] >= '0' && fmt[i] <= '9')
                {
                    prec_val = prec_val * 10 + (fmt[i] - '0');
                    if (sp + 2u < sizeof(spec))
                    {
                        spec[sp++] = fmt[i];
                    }
                    i += 1u;
                }
            }
        }
        // Length modifier
        uint8_t len_mod = 0u; // 1=h, 2=hh, 3=l, 4=ll, 5=L, 6=z
        if (i < fmt_len)
        {
            if (fmt[i] == 'l')
            {
                if (sp + 2u < sizeof(spec))
                {
                    spec[sp++] = 'l';
                }
                i += 1u;
                len_mod = 3u;
                if (i < fmt_len && fmt[i] == 'l')
                {
                    if (sp + 2u < sizeof(spec))
                    {
                        spec[sp++] = 'l';
                    }
                    i += 1u;
                    len_mod = 4u;
                }
            }
            else if (fmt[i] == 'h')
            {
                if (sp + 2u < sizeof(spec))
                {
                    spec[sp++] = 'h';
                }
                i += 1u;
                len_mod = 1u;
                if (i < fmt_len && fmt[i] == 'h')
                {
                    if (sp + 2u < sizeof(spec))
                    {
                        spec[sp++] = 'h';
                    }
                    i += 1u;
                    len_mod = 2u;
                }
            }
            else if (fmt[i] == 'L')
            {
                if (sp + 2u < sizeof(spec))
                {
                    spec[sp++] = 'L';
                }
                i += 1u;
                len_mod = 5u;
            }
            else if (fmt[i] == 'z' || fmt[i] == 't' || fmt[i] == 'j')
            {
                if (sp + 2u < sizeof(spec))
                {
                    spec[sp++] = fmt[i];
                }
                i += 1u;
                len_mod = 6u;
            }
        }
        if (i >= fmt_len || sp + 2u >= sizeof(spec))
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_VA, "malformed printf format specifier");
            ok = false;
            break;
        }
        const char conv = fmt[i++];
        spec[sp++] = conv;
        spec[sp] = '\0';

        if (ai >= arg_cnt)
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_VA, "printf format has fewer arguments than specifiers");
            ok = false;
            break;
        }
        const WfInterpVal* const a = &args[ai++];
        char piece[512];
        int pn = -1;
        const bool known_conv = strchr("diuxXocspfFeEgGaA", conv) != NULL;

        if (known_conv && !wf_interp_printf_arg_matches(conv, len_mod, a->ty))
        {
            char emsg[96];
            (void)snprintf(emsg, sizeof(emsg), "printf %%%c argument has the wrong type class", conv);
            wf_interp_fail(st, WF_INTERP_ERR_BAD_VA, emsg);
            ok = false;
            break;
        }
        else if (conv == 'd' || conv == 'i')
        {
            if (len_mod == 4u || len_mod == 6u)
            {
                pn = snprintf(piece, sizeof(piece), spec, (long long)wf_interp_sext_i64(a->ty, a->v.u64));
            }
            else if (len_mod == 3u)
            {
                pn = snprintf(piece, sizeof(piece), spec, (long)wf_interp_sext_i64(a->ty, a->v.u64));
            }
            else
            {
                pn = snprintf(piece, sizeof(piece), spec, (int)wf_interp_sext_i64(a->ty, a->v.u64));
            }
        }
        else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o')
        {
            const uint64_t u = wf_interp_mask_u64(a->ty, a->v.u64);
            if (len_mod == 4u || len_mod == 6u)
            {
                pn = snprintf(piece, sizeof(piece), spec, (unsigned long long)u);
            }
            else if (len_mod == 3u)
            {
                pn = snprintf(piece, sizeof(piece), spec, (unsigned long)u);
            }
            else
            {
                pn = snprintf(piece, sizeof(piece), spec, (unsigned int)u);
            }
        }
        else if (conv == 'c')
        {
            pn = snprintf(piece, sizeof(piece), spec, (int)(a->v.u64 & 0xFFu));
        }
        else if (conv == 'p')
        {
            pn = snprintf(piece, sizeof(piece), spec, (void*)(uintptr_t)a->v.u64);
        }
        else if (conv == 's')
        {
            char sbuf[4096];
            if (a->v.u64 == 0u)
            {
                pn = snprintf(piece, sizeof(piece), spec, "(null)");
            }
            else if (prec_val >= 0)
            {
                // Precision-bounded %.Ns may point to a non-NUL-terminated char[N] array (e.g. 00204.c)!
                WfInterpObj* const o = wf_interp_find_obj_by_page(st, a->v.u64);
                if (o == NULL || o->freed != 0u || a->v.u64 < o->base || a->v.u64 >= o->base + (uint64_t)o->size)
                {
                    wf_interp_fail(st, WF_INTERP_ERR_OOB, "printf %s pointer out of bounds");
                    ok = false;
                    break;
                }
                const uint32_t avail = o->size - (uint32_t)(a->v.u64 - o->base);
                const uint32_t limit = (uint32_t)prec_val < avail ? (uint32_t)prec_val : avail;
                const uint32_t copy = limit < sizeof(sbuf) - 1u ? limit : (uint32_t)(sizeof(sbuf) - 1u);
                const uint8_t* const p = o->data + (size_t)(a->v.u64 - o->page_base);
                const uint8_t* const psh = o->sh != NULL ? o->sh + (size_t)(a->v.u64 - o->page_base) : NULL;
                uint32_t actual = 0u;
                bool undef = false;
                while (actual < copy && !(undef = (psh != NULL && psh[actual] != 0u)) && p[actual] != 0u)
                {
                    sbuf[actual] = (char)p[actual];
                    actual += 1u;
                }
                if (undef)
                {
                    wf_interp_fail(st, WF_INTERP_ERR_UNDEF_USE, "printf %.*s reads uninitialized bytes");
                    ok = false;
                    break;
                }
                sbuf[actual] = '\0';
                pn = snprintf(piece, sizeof(piece), spec, sbuf);
            }
            else
            {
                if (!wf_interp_mem_read_cstr(st, a->v.u64, sbuf, sizeof(sbuf), NULL))
                {
                    ok = false;
                    break;
                }
                pn = snprintf(piece, sizeof(piece), spec, sbuf);
            }
        }
        else if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' ||
                 conv == 'g' || conv == 'G' || conv == 'a' || conv == 'A')
        {
            if (len_mod == 5u || a->ty == WF_IR_TY_F80)
            {
#if LDBL_MANT_DIG == 64
                const WfReal value = wf_real_convert(wf_interp_real_format(a->ty), WF_REAL_F80, wf_interp_real(a));
                long double ld = 0.0L;
                memcpy(&ld, &value, 10u);
                pn = snprintf(piece, sizeof(piece), spec, ld);
#else
                wf_interp_fail(st, WF_INTERP_ERR_BAD_VA, "printf of a long double, which this host's printf can't read");
                ok = false;
                break;
#endif
            }
            else
            {
                const double dv = a->ty == WF_IR_TY_F64 ? a->v.f64 :
                                  (a->ty == WF_IR_TY_F32 ? (double)a->v.f32 : wf_f80_to_f64(a->v.f80));
                pn = snprintf(piece, sizeof(piece), spec, dv);
            }
        }
        else
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_VA, "unsupported printf conversion specifier");
            ok = false;
            break;
        }
        if (pn < 0)
        {
            ok = false;
            break;
        }
        const size_t use_n = (size_t)pn < sizeof(piece) ? (size_t)pn : sizeof(piece) - 1u;
        for (size_t k = 0u; k < use_n; k += 1u)
        {
            if (pos + 1u < dst_cap)
            {
                dst_buf[pos++] = piece[k];
            }
        }
    }
    if (dst_cap != 0u)
    {
        dst_buf[pos < dst_cap ? pos : dst_cap - 1u] = '\0';
    }
    if (out_len != NULL)
    {
        *out_len = pos;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 5. Virtual In-Memory File Table (supports c-testsuite 00187.c with zero disk I/O)
// ---------------------------------------------------------------------------

static uint64_t wf_interp_vfile_open(WfInterpState* st, const char* path, const char* mode)
{
    uint64_t handle = 0u;
    const bool is_write = (mode[0] == 'w');
    const bool is_append = (mode[0] == 'a');
    const bool is_read = (mode[0] == 'r');
    if (is_write || is_append || is_read)
    {
        uint32_t vfi = UINT32_MAX;
        for (uint32_t i = 0u; i < BUSTER_WF_INTERP_MAX_VFILES; i += 1u)
        {
            if (st->vfiles[i].in_use && strcmp(st->vfiles[i].name, path) == 0)
            {
                vfi = i;
                break;
            }
        }
        if (vfi == UINT32_MAX && (is_write || is_append))
        {
            for (uint32_t i = 0u; i < BUSTER_WF_INTERP_MAX_VFILES; i += 1u)
            {
                if (!st->vfiles[i].in_use)
                {
                    vfi = i;
                    st->vfiles[i].in_use = true;
                    (void)snprintf(st->vfiles[i].name, sizeof(st->vfiles[i].name), "%s", path);
                    st->vfiles[i].len = 0u;
                    break;
                }
            }
        }
        if (vfi != UINT32_MAX)
        {
            if (is_write)
            {
                st->vfiles[vfi].len = 0u;
            }
            for (uint32_t fh = 4u; fh < BUSTER_WF_INTERP_MAX_FHANDLES; fh += 1u)
            {
                if (!st->fhandles[fh].open)
                {
                    st->fhandles[fh].open = true;
                    st->fhandles[fh].vfile_idx = vfi;
                    st->fhandles[fh].pos = is_append ? st->vfiles[vfi].len : 0u;
                    st->fhandles[fh].mode = is_read ? 1u : 2u;
                    handle = BUSTER_WF_INTERP_TAG_FILE | (uint64_t)fh;
                    break;
                }
            }
        }
    }
    return handle;
}

static bool wf_interp_vfile_write(WfInterpState* st, uint32_t fh_id, const uint8_t* src, uint32_t n)
{
    bool ok = false;
    if (fh_id == 1u || fh_id == 2u)
    {
        wf_interp_out_append(st, fh_id == 2u, (const char*)src, n);
        ok = true;
    }
    else if (fh_id < BUSTER_WF_INTERP_MAX_FHANDLES && st->fhandles[fh_id].open)
    {
        WfInterpFHandle* const fh = &st->fhandles[fh_id];
        WfInterpVFile* const vf = &st->vfiles[fh->vfile_idx];
        const uint32_t need = fh->pos + n;
        if (need > vf->cap)
        {
            uint32_t ncap = vf->cap == 0u ? 4096u : vf->cap * 2u;
            while (ncap < need)
            {
                ncap *= 2u;
            }
            uint8_t* const nd = (uint8_t*)realloc(vf->data, (size_t)ncap);
            if (nd != NULL)
            {
                vf->data = nd;
                vf->cap = ncap;
            }
        }
        if (need <= vf->cap && vf->data != NULL)
        {
            if (n != 0u)
            {
                memcpy(vf->data + fh->pos, src, n);
            }
            fh->pos += n;
            if (fh->pos > vf->len)
            {
                vf->len = fh->pos;
            }
            ok = true;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 6. Explicit Host Libc Forwarding Allowlist (Strict Refusal Outside Allowlist)
// ---------------------------------------------------------------------------

// Mechanically verified against all 220 c-testsuite programs (5c727565) + #5524 Opt-3.2 allowlist.
static bool wf_opt_interp_is_allowlisted_extern(const char* name)
{
    static const char* const allowlist[] = {
        // Stdio
        "printf", "fprintf", "sprintf", "snprintf", "vprintf", "vsprintf", "vsnprintf",
        "puts", "putchar", "putc", "fputc", "fputs", "fflush",
        "fopen", "fclose", "fread", "fwrite", "fgetc", "getc", "fgets",
        // Memory & string
        "memcpy", "memmove", "memset", "memcmp",
        "strlen", "strcmp", "strncmp", "strcpy", "strncpy", "strcat", "strchr", "strrchr", "strstr",
        // Interpreter-tracked heap
        "malloc", "calloc", "realloc", "free",
        // Control / conversions / math
        "exit", "_Exit", "abort", "atoi", "strtol", "sin",
    };
    bool found = false;
    const size_t n = sizeof(allowlist) / sizeof(allowlist[0]);
    for (size_t i = 0u; i < n; i += 1u)
    {
        if (strcmp(name, allowlist[i]) == 0)
        {
            found = true;
            break;
        }
    }
    return found;
}

static bool wf_interp_args_defined(const WfInterpState* st, const WfInterpVal* args, uint32_t argc)
{
    bool defined = true;
    for (uint32_t k = 0u; k < argc && defined; k += 1u)
    {
        defined = !wf_interp_val_undef(st, &args[k]);
    }
    return defined;
}

static bool wf_interp_call_extern(WfInterpState* st, uint32_t sym_id, uint8_t ret_ty,
                                  const WfInterpVal* args, uint32_t argc, WfInterpVal* out_ret)
{
    bool ok = true;
    memset(out_ret, 0, sizeof(*out_ret));
    out_ret->ty = ret_ty;
    const char* const name = wf_opt_mod_sym_name(st->mod, sym_id);

    if (!wf_opt_interp_is_allowlisted_extern(name))
    {
        char emsg[256];
        (void)snprintf(emsg, sizeof(emsg), "strict refusal: unallowlisted external call @%s", name);
        wf_interp_fail(st, WF_INTERP_ERR_UNALLOWED_EXTERN, emsg);
        ok = false;
    }
    else if (!wf_interp_args_defined(st, args, argc))
    {
        char emsg[256];
        (void)snprintf(emsg, sizeof(emsg), "argument of external call @%s depends on an undefined value", name);
        wf_interp_fail(st, WF_INTERP_ERR_UNDEF_USE, emsg);
        ok = false;
    }
    else if (strcmp(name, "printf") == 0)
    {
        char buf[16384];
        size_t n = 0u;
        if (argc >= 1u && wf_interp_format_printf(st, args[0].v.u64, args + 1, argc - 1u, buf, sizeof(buf), &n))
        {
            wf_interp_out_append(st, false, buf, n);
            out_ret->v.u64 = (uint64_t)n;
        }
        else
        {
            ok = false;
        }
    }
    else if (strcmp(name, "fprintf") == 0)
    {
        char buf[16384];
        size_t n = 0u;
        if (argc < 2u || (args[0].v.u64 & BUSTER_WF_INTERP_TAG_MASK) != BUSTER_WF_INTERP_TAG_FILE)
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fprintf called with invalid FILE* handle");
            ok = false;
        }
        else if (wf_interp_format_printf(st, args[1].v.u64, args + 2, argc - 2u, buf, sizeof(buf), &n))
        {
            const uint32_t fid = (uint32_t)(args[0].v.u64 & 0xFFFFFFFFu);
            ok = wf_interp_vfile_write(st, fid, (const uint8_t*)buf, (uint32_t)n);
            if (!ok)
            {
                wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fprintf write to closed/invalid FILE*");
            }
            out_ret->v.u64 = (uint64_t)n;
        }
        else
        {
            ok = false;
        }
    }
    else if (strcmp(name, "sprintf") == 0 || strcmp(name, "snprintf") == 0)
    {
        const bool is_sn = (name[1] == 'n');
        const uint32_t fmt_i = is_sn ? 2u : 1u;
        char buf[16384];
        size_t n = 0u;
        if (argc <= fmt_i || !wf_interp_format_printf(st, args[fmt_i].v.u64, args + fmt_i + 1u,
                                                      argc - fmt_i - 1u, buf, sizeof(buf), &n))
        {
            ok = false;
        }
        else
        {
            size_t write_n = n + 1u;
            if (is_sn)
            {
                const uint64_t cap = args[1].v.u64;
                if (cap == 0u)
                {
                    write_n = 0u;
                }
                else if (write_n > cap)
                {
                    buf[cap - 1u] = '\0';
                    write_n = (size_t)cap;
                }
            }
            if (write_n != 0u)
            {
                ok = wf_interp_mem_write(st, args[0].v.u64, (const uint8_t*)buf, (uint32_t)write_n);
            }
            out_ret->v.u64 = (uint64_t)n;
        }
    }
    else if (strcmp(name, "vprintf") == 0 || strcmp(name, "vsprintf") == 0 || strcmp(name, "vsnprintf") == 0)
    {
        const bool is_vprintf = (name[1] == 'p');
        const bool is_vsn = (name[2] == 'n');
        const uint32_t fmt_i = is_vprintf ? 0u : (is_vsn ? 2u : 1u);
        const uint32_t va_i = fmt_i + 1u;
        WfInterpVaState vs;
        memset(&vs, 0, sizeof(vs));
        if (argc <= va_i || !wf_interp_mem_read(st, args[va_i].v.u64, (uint8_t*)&vs, (uint32_t)sizeof(vs)) ||
            vs.magic != BUSTER_WF_INTERP_VA_MAGIC || vs.active == 0u || vs.frame_idx >= st->depth)
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_VA, "v*printf called with invalid va_list");
            ok = false;
        }
        else
        {
            const WfInterpFrame* const vfr = &st->frames[vs.frame_idx];
            const uint32_t rem = vs.next_arg <= vfr->arg_count ? (vfr->arg_count - vs.next_arg) : 0u;
            char buf[16384];
            size_t n = 0u;
            if (!wf_interp_format_printf(st, args[fmt_i].v.u64, st->arg_stack + vfr->arg_base + vs.next_arg, rem,
                                         buf, sizeof(buf), &n))
            {
                ok = false;
            }
            else if (is_vprintf)
            {
                wf_interp_out_append(st, false, buf, n);
                out_ret->v.u64 = (uint64_t)n;
            }
            else
            {
                size_t wn = n + 1u;
                if (is_vsn)
                {
                    const uint64_t cap = args[1].v.u64;
                    if (cap == 0u)
                    {
                        wn = 0u;
                    }
                    else if (wn > cap)
                    {
                        buf[cap - 1u] = '\0';
                        wn = (size_t)cap;
                    }
                }
                if (wn != 0u)
                {
                    ok = wf_interp_mem_write(st, args[0].v.u64, (const uint8_t*)buf, (uint32_t)wn);
                }
                out_ret->v.u64 = (uint64_t)n;
            }
        }
    }
    else if (strcmp(name, "putchar") == 0)
    {
        if (argc >= 1u)
        {
            const char ch = (char)(args[0].v.u64 & 0xFFu);
            wf_interp_out_append(st, false, &ch, 1u);
            out_ret->v.u64 = (uint64_t)(uint8_t)ch;
        }
    }
    else if (strcmp(name, "puts") == 0)
    {
        char sbuf[4096];
        size_t slen = 0u;
        if (argc >= 1u && wf_interp_mem_read_cstr(st, args[0].v.u64, sbuf, sizeof(sbuf), &slen))
        {
            wf_interp_out_append(st, false, sbuf, slen);
            wf_interp_out_append(st, false, "\n", 1u);
            out_ret->v.u64 = (uint64_t)(slen + 1u);
        }
        else
        {
            ok = false;
        }
    }
    else if (strcmp(name, "putc") == 0 || strcmp(name, "fputc") == 0)
    {
        if (argc < 2u || (args[1].v.u64 & BUSTER_WF_INTERP_TAG_MASK) != BUSTER_WF_INTERP_TAG_FILE)
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "putc/fputc called with invalid FILE*");
            ok = false;
        }
        else
        {
            const uint8_t ch = (uint8_t)(args[0].v.u64 & 0xFFu);
            const uint32_t fid = (uint32_t)(args[1].v.u64 & 0xFFFFFFFFu);
            ok = wf_interp_vfile_write(st, fid, &ch, 1u);
            out_ret->v.u64 = ok ? (uint64_t)ch : UINT64_MAX;
        }
    }
    else if (strcmp(name, "fputs") == 0)
    {
        char sbuf[4096];
        size_t slen = 0u;
        if (argc < 2u || (args[1].v.u64 & BUSTER_WF_INTERP_TAG_MASK) != BUSTER_WF_INTERP_TAG_FILE)
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fputs called with invalid FILE*");
            ok = false;
        }
        else if (wf_interp_mem_read_cstr(st, args[0].v.u64, sbuf, sizeof(sbuf), &slen))
        {
            const uint32_t fid = (uint32_t)(args[1].v.u64 & 0xFFFFFFFFu);
            ok = wf_interp_vfile_write(st, fid, (const uint8_t*)sbuf, (uint32_t)slen);
            out_ret->v.u64 = ok ? 0u : UINT64_MAX;
        }
        else
        {
            ok = false;
        }
    }
    else if (strcmp(name, "fflush") == 0)
    {
        out_ret->v.u64 = 0u;
    }
    else if (strcmp(name, "fopen") == 0)
    {
        char pbuf[128];
        char mbuf[16];
        if (argc >= 2u && wf_interp_mem_read_cstr(st, args[0].v.u64, pbuf, sizeof(pbuf), NULL) &&
            wf_interp_mem_read_cstr(st, args[1].v.u64, mbuf, sizeof(mbuf), NULL))
        {
            out_ret->v.u64 = wf_interp_vfile_open(st, pbuf, mbuf);
        }
        else
        {
            ok = false;
        }
    }
    else if (strcmp(name, "fclose") == 0)
    {
        if (argc >= 1u && (args[0].v.u64 & BUSTER_WF_INTERP_TAG_MASK) == BUSTER_WF_INTERP_TAG_FILE)
        {
            const uint32_t fid = (uint32_t)(args[0].v.u64 & 0xFFFFFFFFu);
            if (fid >= 4u && fid < BUSTER_WF_INTERP_MAX_FHANDLES && st->fhandles[fid].open)
            {
                st->fhandles[fid].open = false;
                out_ret->v.u64 = 0u;
            }
            else
            {
                wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fclose on invalid/already-closed FILE*");
                ok = false;
            }
        }
        else
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fclose on non-FILE* handle");
            ok = false;
        }
    }
    else if (strcmp(name, "fwrite") == 0)
    {
        if (argc < 4u || (args[3].v.u64 & BUSTER_WF_INTERP_TAG_MASK) != BUSTER_WF_INTERP_TAG_FILE)
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fwrite invalid FILE*");
            ok = false;
        }
        else
        {
            const uint32_t esz = (uint32_t)args[1].v.u64;
            const uint32_t cnt = (uint32_t)args[2].v.u64;
            const uint32_t total = esz * cnt;
            uint8_t* const tmp = total != 0u ? (uint8_t*)malloc((size_t)total) : NULL;
            if (total != 0u && tmp == NULL)
            {
                wf_interp_fail(st, WF_INTERP_ERR_OOM, "fwrite temp buffer alloc failed");
                ok = false;
            }
            else
            {
                if (total == 0u || wf_interp_mem_read(st, args[0].v.u64, tmp, total))
                {
                    const uint32_t fid = (uint32_t)(args[3].v.u64 & 0xFFFFFFFFu);
                    if (wf_interp_vfile_write(st, fid, tmp, total))
                    {
                        out_ret->v.u64 = cnt;
                    }
                    else
                    {
                        wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fwrite to invalid FILE*");
                        ok = false;
                    }
                }
                else
                {
                    ok = false;
                }
                free(tmp);
            }
        }
    }
    else if (strcmp(name, "fread") == 0)
    {
        if (argc < 4u || (args[3].v.u64 & BUSTER_WF_INTERP_TAG_MASK) != BUSTER_WF_INTERP_TAG_FILE)
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fread invalid FILE*");
            ok = false;
        }
        else
        {
            const uint32_t fid = (uint32_t)(args[3].v.u64 & 0xFFFFFFFFu);
            const uint32_t esz = (uint32_t)args[1].v.u64;
            const uint32_t cnt = (uint32_t)args[2].v.u64;
            if (fid < 4u || fid >= BUSTER_WF_INTERP_MAX_FHANDLES || !st->fhandles[fid].open)
            {
                wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fread from closed/invalid FILE*");
                ok = false;
            }
            else if (esz == 0u || cnt == 0u)
            {
                out_ret->v.u64 = 0u;
            }
            else
            {
                WfInterpFHandle* const fh = &st->fhandles[fid];
                const WfInterpVFile* const vf = &st->vfiles[fh->vfile_idx];
                const uint32_t avail = fh->pos < vf->len ? (vf->len - fh->pos) : 0u;
                const uint32_t want = esz * cnt;
                const uint32_t got = avail < want ? avail : want;
                if (got != 0u)
                {
                    ok = wf_interp_mem_write(st, args[0].v.u64, vf->data + fh->pos, got);
                    fh->pos += got;
                }
                out_ret->v.u64 = got / esz;
            }
        }
    }
    else if (strcmp(name, "fgetc") == 0 || strcmp(name, "getc") == 0)
    {
        if (argc < 1u || (args[0].v.u64 & BUSTER_WF_INTERP_TAG_MASK) != BUSTER_WF_INTERP_TAG_FILE)
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fgetc/getc invalid FILE*");
            ok = false;
        }
        else
        {
            const uint32_t fid = (uint32_t)(args[0].v.u64 & 0xFFFFFFFFu);
            if (fid < 4u || fid >= BUSTER_WF_INTERP_MAX_FHANDLES || !st->fhandles[fid].open)
            {
                wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fgetc/getc on closed FILE*");
                ok = false;
            }
            else
            {
                WfInterpFHandle* const fh = &st->fhandles[fid];
                const WfInterpVFile* const vf = &st->vfiles[fh->vfile_idx];
                if (fh->pos < vf->len)
                {
                    out_ret->v.u64 = (uint64_t)vf->data[fh->pos++];
                }
                else
                {
                    out_ret->v.u64 = (uint64_t)(int64_t)(-1);
                }
            }
        }
    }
    else if (strcmp(name, "fgets") == 0)
    {
        if (argc < 3u || (args[2].v.u64 & BUSTER_WF_INTERP_TAG_MASK) != BUSTER_WF_INTERP_TAG_FILE)
        {
            wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fgets invalid FILE*");
            ok = false;
        }
        else
        {
            const uint32_t fid = (uint32_t)(args[2].v.u64 & 0xFFFFFFFFu);
            const int maxn = (int)wf_interp_sext_i64(args[1].ty, args[1].v.u64);
            if (fid < 4u || fid >= BUSTER_WF_INTERP_MAX_FHANDLES || !st->fhandles[fid].open)
            {
                wf_interp_fail(st, WF_INTERP_ERR_BAD_FILE, "fgets on closed FILE*");
                ok = false;
            }
            else
            {
                WfInterpFHandle* const fh = &st->fhandles[fid];
                const WfInterpVFile* const vf = &st->vfiles[fh->vfile_idx];
                if (maxn <= 1 || fh->pos >= vf->len)
                {
                    out_ret->v.u64 = 0u;
                }
                else
                {
                    uint8_t line[4096];
                    uint32_t cap = (uint32_t)(maxn - 1);
                    if (cap >= sizeof(line) - 1u)
                    {
                        cap = (uint32_t)(sizeof(line) - 1u);
                    }
                    uint32_t n = 0u;
                    while (n < cap && fh->pos < vf->len)
                    {
                        const uint8_t ch = vf->data[fh->pos++];
                        line[n++] = ch;
                        if (ch == '\n')
                        {
                            break;
                        }
                    }
                    line[n] = 0u;
                    ok = wf_interp_mem_write(st, args[0].v.u64, line, n + 1u);
                    out_ret->v.u64 = args[0].v.u64;
                }
            }
        }
    }
    else if (strcmp(name, "memcpy") == 0 || strcmp(name, "memmove") == 0)
    {
        if (argc >= 3u)
        {
            const uint32_t n = (uint32_t)args[2].v.u64;
            uint8_t* const tmp = n != 0u ? (uint8_t*)malloc((size_t)n * 2u) : NULL;
            if (n != 0u && tmp == NULL)
            {
                wf_interp_fail(st, WF_INTERP_ERR_OOM, "memcpy/memmove scratch alloc failed");
                ok = false;
            }
            else
            {
                // A copy moves undefined bytes along without using them (#5568).
                ok = wf_interp_mem_read_sh(st, args[1].v.u64, tmp, tmp + n, n) &&
                     wf_interp_mem_write_sh(st, args[0].v.u64, tmp, tmp + n, n);
                free(tmp);
                out_ret->v.u64 = args[0].v.u64;
            }
        }
    }
    else if (strcmp(name, "memset") == 0)
    {
        if (argc >= 3u)
        {
            const uint32_t n = (uint32_t)args[2].v.u64;
            const uint8_t b = (uint8_t)(args[1].v.u64 & 0xFFu);
            uint8_t* const tmp = n != 0u ? (uint8_t*)malloc((size_t)n) : NULL;
            if (n != 0u && tmp == NULL)
            {
                wf_interp_fail(st, WF_INTERP_ERR_OOM, "memset scratch alloc failed");
                ok = false;
            }
            else
            {
                if (n != 0u)
                {
                    memset(tmp, (int)b, (size_t)n);
                    ok = wf_interp_mem_write(st, args[0].v.u64, tmp, n);
                }
                free(tmp);
                out_ret->v.u64 = args[0].v.u64;
            }
        }
    }
    else if (strcmp(name, "memcmp") == 0)
    {
        if (argc >= 3u)
        {
            const uint32_t n = (uint32_t)args[2].v.u64;
            uint8_t* const b0 = n != 0u ? (uint8_t*)malloc((size_t)n) : NULL;
            uint8_t* const b1 = n != 0u ? (uint8_t*)malloc((size_t)n) : NULL;
            if (n != 0u && (b0 == NULL || b1 == NULL))
            {
                wf_interp_fail(st, WF_INTERP_ERR_OOM, "memcmp scratch alloc failed");
                ok = false;
            }
            else
            {
                ok = wf_interp_mem_read(st, args[0].v.u64, b0, n) && wf_interp_mem_read(st, args[1].v.u64, b1, n);
                if (ok)
                {
                    out_ret->v.u64 = (uint64_t)(int64_t)(n == 0u ? 0 : memcmp(b0, b1, n));
                }
            }
            free(b0);
            free(b1);
        }
    }
    else if (strcmp(name, "strlen") == 0)
    {
        char sbuf[4096];
        size_t slen = 0u;
        if (argc >= 1u && wf_interp_mem_read_cstr(st, args[0].v.u64, sbuf, sizeof(sbuf), &slen))
        {
            out_ret->v.u64 = (uint64_t)slen;
        }
        else
        {
            ok = false;
        }
    }
    else if (strcmp(name, "strcmp") == 0 || strcmp(name, "strncmp") == 0)
    {
        char s0[4096];
        char s1[4096];
        if (argc >= 2u && wf_interp_mem_read_cstr(st, args[0].v.u64, s0, sizeof(s0), NULL) &&
            wf_interp_mem_read_cstr(st, args[1].v.u64, s1, sizeof(s1), NULL))
        {
            const int cmp = (name[3] == 'n' && argc >= 3u) ? strncmp(s0, s1, (size_t)args[2].v.u64) : strcmp(s0, s1);
            out_ret->v.u64 = (uint64_t)(int64_t)cmp;
        }
        else
        {
            ok = false;
        }
    }
    else if (strcmp(name, "strcpy") == 0 || strcmp(name, "strncpy") == 0 || strcmp(name, "strcat") == 0)
    {
        char src[4096];
        size_t slen = 0u;
        if (argc >= 2u && wf_interp_mem_read_cstr(st, args[1].v.u64, src, sizeof(src), &slen))
        {
            if (strcmp(name, "strcpy") == 0)
            {
                ok = wf_interp_mem_write(st, args[0].v.u64, (const uint8_t*)src, (uint32_t)(slen + 1u));
            }
            else if (strcmp(name, "strncpy") == 0 && argc >= 3u)
            {
                const uint32_t n = (uint32_t)args[2].v.u64;
                char pad[4096];
                const uint32_t capped = n < sizeof(pad) ? n : (uint32_t)sizeof(pad);
                memset(pad, 0, capped);
                const uint32_t cpy = (uint32_t)slen < capped ? (uint32_t)slen : capped;
                memcpy(pad, src, cpy);
                ok = wf_interp_mem_write(st, args[0].v.u64, (const uint8_t*)pad, capped);
            }
            else
            {
                char dst[4096];
                size_t dlen = 0u;
                ok = wf_interp_mem_read_cstr(st, args[0].v.u64, dst, sizeof(dst), &dlen) &&
                     wf_interp_mem_write(st, args[0].v.u64 + (uint64_t)dlen, (const uint8_t*)src, (uint32_t)(slen + 1u));
            }
            out_ret->v.u64 = args[0].v.u64;
        }
        else
        {
            ok = false;
        }
    }
    else if (strcmp(name, "strchr") == 0 || strcmp(name, "strrchr") == 0 || strcmp(name, "strstr") == 0)
    {
        char hay[4096];
        if (argc >= 2u && wf_interp_mem_read_cstr(st, args[0].v.u64, hay, sizeof(hay), NULL))
        {
            const char* p = NULL;
            if (strcmp(name, "strchr") == 0)
            {
                p = strchr(hay, (int)(args[1].v.u64 & 0xFFu));
            }
            else if (strcmp(name, "strrchr") == 0)
            {
                p = strrchr(hay, (int)(args[1].v.u64 & 0xFFu));
            }
            else
            {
                char needle[4096];
                if (wf_interp_mem_read_cstr(st, args[1].v.u64, needle, sizeof(needle), NULL))
                {
                    p = strstr(hay, needle);
                }
                else
                {
                    ok = false;
                }
            }
            out_ret->v.u64 = p != NULL ? (args[0].v.u64 + (uint64_t)(p - hay)) : 0u;
        }
        else
        {
            ok = false;
        }
    }
    else if (strcmp(name, "malloc") == 0)
    {
        if (argc >= 1u)
        {
            out_ret->v.u64 = wf_interp_alloc_obj(st, (uint32_t)args[0].v.u64, WF_IOBJ_HEAP, false, false, true);
            ok = st->res->ok;
        }
    }
    else if (strcmp(name, "calloc") == 0)
    {
        if (argc >= 2u)
        {
            const uint64_t total = args[0].v.u64 * args[1].v.u64;
            out_ret->v.u64 = wf_interp_alloc_obj(st, (uint32_t)total, WF_IOBJ_HEAP, false, false, false);
            ok = st->res->ok;
        }
    }
    else if (strcmp(name, "realloc") == 0)
    {
        if (argc >= 2u)
        {
            const uint64_t old_p = args[0].v.u64;
            const uint32_t new_sz = (uint32_t)args[1].v.u64;
            const uint64_t np = wf_interp_alloc_obj(st, new_sz, WF_IOBJ_HEAP, false, false, true);
            ok = st->res->ok;
            if (ok && old_p != 0u)
            {
                WfInterpObj* const oo = wf_interp_find_obj_by_page(st, old_p);
                if (oo == NULL || oo->freed != 0u || oo->kind != WF_IOBJ_HEAP || oo->base != old_p)
                {
                    wf_interp_fail(st, WF_INTERP_ERR_UAF, "realloc on invalid or freed heap pointer");
                    ok = false;
                }
                else
                {
                    const uint32_t cpy = oo->size < new_sz ? oo->size : new_sz;
                    WfInterpObj* const no = wf_interp_find_obj_by_page(st, np);
                    if (no != NULL && cpy != 0u)
                    {
                        memcpy(no->data + (size_t)(no->base - no->page_base),
                               oo->data + (size_t)(oo->base - oo->page_base), cpy);
                        // The copied prefix keeps the old bytes' definedness; the grown tail stays undefined.
                        if (no->sh != NULL)
                        {
                            if (oo->sh != NULL)
                            {
                                memcpy(no->sh + (size_t)(no->base - no->page_base),
                                       oo->sh + (size_t)(oo->base - oo->page_base), cpy);
                            }
                            else
                            {
                                memset(no->sh + (size_t)(no->base - no->page_base), 0, cpy);
                            }
                        }
                    }
                    oo->freed = 1u;
                }
            }
            out_ret->v.u64 = np;
        }
    }
    else if (strcmp(name, "free") == 0)
    {
        if (argc >= 1u && args[0].v.u64 != 0u)
        {
            WfInterpObj* const o = wf_interp_find_obj_by_page(st, args[0].v.u64);
            if (o == NULL || o->freed != 0u || o->kind != WF_IOBJ_HEAP || o->base != args[0].v.u64)
            {
                wf_interp_fail(st, WF_INTERP_ERR_UAF, "free on invalid, non-heap, or already-freed pointer");
                ok = false;
            }
            else
            {
                o->freed = 1u;
            }
        }
    }
    else if (strcmp(name, "exit") == 0 || strcmp(name, "_Exit") == 0)
    {
        st->res->exited = true;
        st->res->exit_code = argc >= 1u ? (int32_t)wf_interp_sext_i64(args[0].ty, args[0].v.u64) : 0;
    }
    else if (strcmp(name, "abort") == 0)
    {
        wf_interp_fail(st, WF_INTERP_ERR_ABORT, "program called abort()");
        ok = false;
    }
    else if (strcmp(name, "atoi") == 0 || strcmp(name, "strtol") == 0)
    {
        char sbuf[128];
        if (argc >= 1u && wf_interp_mem_read_cstr(st, args[0].v.u64, sbuf, sizeof(sbuf), NULL))
        {
            char* endp = NULL;
            const int base = (name[0] == 's' && argc >= 3u) ? (int)args[2].v.u64 : 10;
            const long v = strtol(sbuf, &endp, base);
            if (name[0] == 's' && argc >= 2u && args[1].v.u64 != 0u)
            {
                const uint64_t eaddr = args[0].v.u64 + (uint64_t)(endp - sbuf);
                ok = wf_interp_mem_write(st, args[1].v.u64, (const uint8_t*)&eaddr, 8u);
            }
            out_ret->v.u64 = (uint64_t)(int64_t)v;
        }
        else
        {
            ok = false;
        }
    }
    else if (strcmp(name, "sin") == 0)
    {
        if (argc >= 1u)
        {
            const double x = args[0].ty == WF_IR_TY_F64 ? args[0].v.f64 : (double)args[0].v.f32;
            out_ret->ty = WF_IR_TY_F64;
            out_ret->v.f64 = sin(x);
        }
    }

    if (ok)
    {
        wf_interp_trace_push(st, WF_TRACE_EXTERN_CALL, 0u, (uint16_t)argc, sym_id,
                             argc >= 1u ? args[0].v.u64 : 0u, out_ret->v.u64, 0u);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 7. Simultaneous Parallel Phi Edge Transfer & Call Push
// ---------------------------------------------------------------------------

static bool wf_interp_edge_transfer(WfInterpState* st, WfInterpFrame* fr, const WfOptFunc* fn,
                                    uint32_t next_bb, uint32_t edge_ord)
{
    bool ok = false;
    if (next_bb < fn->block_count)
    {
        const WfOptBlock* const cur = &fn->blocks[fr->cur_bb];
        const WfOptBlock* const nb = &fn->blocks[next_bb];
        const uint32_t nval = fn->inst_count + fn->home_count;
        const uint32_t need_tmp = nb->phi_count > cur->hw_count ? nb->phi_count : cur->hw_count;
        if (need_tmp <= st->phi_tmp_cap)
        {
            WfInterpVal* const vals = st->val_stack + fr->val_base;
            ok = true;
            if (cur->hw_count != 0u)
            {
                for (uint32_t k = 0u; k < cur->hw_count; k += 1u)
                {
                    const WfOptHomeWrite hw = fn->home_writes[cur->hw_off + k];
                    if (hw.home < fn->home_count && hw.val < nval)
                    {
                        st->phi_tmp[k] = vals[hw.val];
                    }
                    else
                    {
                        wf_interp_fail(st, WF_INTERP_ERR_INVALID_IR, "home write invalid home or value");
                        ok = false;
                        break;
                    }
                }
                if (ok)
                {
                    for (uint32_t k = 0u; k < cur->hw_count; k += 1u)
                    {
                        const WfOptHomeWrite hw = fn->home_writes[cur->hw_off + k];
                        vals[fn->inst_count + hw.home] = st->phi_tmp[k];
                    }
                }
            }
            for (uint32_t k = 0u; k < nb->phi_count && ok; k += 1u)
            {
                const uint32_t pid = nb->inst_off + k;
                const WfOptInst* const pi = &fn->insts[pid];
                uint32_t src_val = BUSTER_WF_IR_VAL_NONE;
                if (pi->op == WF_IR_OP_PHI2)
                {
                    src_val = edge_ord == 0u ? pi->op0 : pi->op1;
                }
                else
                {
                    const uint32_t off = wf_ir_aux_lo(fn->aux[pid].imm_u64);
                    const uint32_t cnt = wf_ir_aux_hi(fn->aux[pid].imm_u64);
                    if (edge_ord < cnt && off + edge_ord < fn->phi_arg_count)
                    {
                        src_val = fn->phi_args[off + edge_ord];
                    }
                }
                if (src_val < nval)
                {
                    st->phi_tmp[k] = vals[src_val];
                }
                else
                {
                    wf_interp_fail(st, WF_INTERP_ERR_INVALID_IR, "phi edge transfer invalid incoming value");
                    ok = false;
                    break;
                }
            }
            if (ok)
            {
                for (uint32_t k = 0u; k < nb->phi_count; k += 1u)
                {
                    vals[nb->inst_off + k] = st->phi_tmp[k];
                }
                fr->cur_bb = next_bb;
                fr->pc = nb->inst_off + nb->phi_count;
            }
        }
        else
        {
            wf_interp_fail(st, WF_INTERP_ERR_OOM, "phi_tmp buffer overflow");
        }
    }
    else
    {
        wf_interp_fail(st, WF_INTERP_ERR_INVALID_IR, "branch target BB out of range");
    }
    return ok;
}

static bool wf_interp_check_call_sig(WfInterpState* st, uint8_t ret_ty, uint32_t param_off, uint32_t param_count,
                                     bool is_variadic, const WfInterpVal* args, uint32_t argc, uint8_t result_ty)
{
    bool ok = true;
    const WfOptModule* const mod = st->mod;
    if (param_off > mod->param_used || param_count > mod->param_used - param_off)
    {
        wf_interp_fail(st, WF_INTERP_ERR_INVALID_IR, "callee parameter metadata out of range");
        ok = false;
    }
    else if (is_variadic ? (argc < param_count) : (argc != param_count))
    {
        wf_interp_fail(st, WF_INTERP_ERR_CALL_SIGNATURE, "call argument count does not match callee signature");
        ok = false;
    }
    else if (result_ty != ret_ty)
    {
        wf_interp_fail(st, WF_INTERP_ERR_CALL_SIGNATURE, "call result type does not match callee return type");
        ok = false;
    }
    else
    {
        for (uint32_t k = 0u; k < param_count && k < argc && ok; k += 1u)
        {
            const uint8_t expected = mod->param_tys[param_off + k];
            if (args[k].ty != expected)
            {
                wf_interp_fail(st, WF_INTERP_ERR_CALL_SIGNATURE, "call fixed argument type does not match callee signature");
                ok = false;
            }
            else if (expected == WF_IR_TY_AGG && args[k].agg_size != mod->param_agg_sizes[param_off + k])
            {
                wf_interp_fail(st, WF_INTERP_ERR_CALL_SIGNATURE,
                               "call aggregate argument size does not match callee signature");
                ok = false;
            }
        }
    }
    return ok;
}

// VALUES is how many IR values the frame holds: none when machine operations run.
static bool wf_interp_push_frame_ex(WfInterpState* st, uint32_t fn_idx, const WfInterpVal* args, uint32_t argc,
                                    uint32_t ret_dest_inst, uint32_t values)
{
    bool ok = false;
    if (st->depth >= BUSTER_WF_INTERP_MAX_DEPTH)
    {
        wf_interp_fail(st, WF_INTERP_ERR_CALL_DEPTH, "interpreter call stack depth exceeded");
    }
    else if (fn_idx >= st->mod->func_count)
    {
        wf_interp_fail(st, WF_INTERP_ERR_BAD_FN_PTR, "invalid callee function index");
    }
    else
    {
        const WfOptFunc* const fn = &st->mod->funcs[fn_idx];
        if (st->val_used + values > BUSTER_WF_INTERP_VAL_STACK_CAP ||
            st->arg_used + argc > BUSTER_WF_INTERP_ARG_STACK_CAP)
        {
            wf_interp_fail(st, WF_INTERP_ERR_OOM, "interpreter value/arg stack exhausted");
        }
        else
        {
            WfInterpFrame* const fr = &st->frames[st->depth++];
            fr->func_idx = fn_idx;
            fr->cur_bb = 0u;
            fr->pc = fn->blocks[0].inst_off;
            fr->val_base = st->val_used;
            fr->arg_base = st->arg_used;
            fr->arg_count = argc;
            fr->obj_mark = st->obj_count;
            fr->ret_dest_inst = ret_dest_inst;
            memset(st->val_stack + fr->val_base, 0, (size_t)values * sizeof(WfInterpVal));
            if (argc != 0u && args != NULL)
            {
                memcpy(st->arg_stack + fr->arg_base, args, (size_t)argc * sizeof(WfInterpVal));
            }
            st->val_used += values;
            st->arg_used += argc;
            ok = true;
        }
    }
    return ok;
}

static bool wf_interp_push_frame(WfInterpState* st, uint32_t fn_idx, const WfInterpVal* args,
                                 uint32_t argc, uint32_t ret_dest_inst)
{
    const uint32_t values = fn_idx < st->mod->func_count
                                ? (st->mod->funcs[fn_idx].inst_count + st->mod->funcs[fn_idx].home_count)
                                : 0u;
    const bool ok = wf_interp_push_frame_ex(st, fn_idx, args, argc, ret_dest_inst, values);
    if (ok)
    {
        const WfOptFunc* const fn = &st->mod->funcs[fn_idx];
        const uint32_t ni = fn->inst_count;
        WfInterpVal* const vals = st->val_stack + st->frames[st->depth - 1u].val_base;
        for (uint32_t h = 0u; h < fn->home_count; h += 1u)
        {
            vals[ni + h].ty = fn->home_tys[h];
            wf_interp_set_sh_all(st, &vals[ni + h]);
        }
    }
    return ok;
}

// Leaves the top frame: its allocas are freed, so dangling stack pointers trap immediately.
static void wf_interp_pop_frame(WfInterpState* st)
{
    const WfInterpFrame* const fr = &st->frames[st->depth - 1u];
    for (uint32_t oi = fr->obj_mark; oi < st->obj_count; oi += 1u)
    {
        if (st->objs[oi].kind == WF_IOBJ_STACK)
        {
            st->objs[oi].freed = 1u;
        }
    }
    st->val_used = fr->val_base;
    st->arg_used = fr->arg_base;
    st->depth -= 1u;
}

// What the entry function returned. A long double's sign and exponent are in the high word, without the padding above them.
static void wf_interp_set_result(WfOptInterpResult* res, const WfInterpVal* rval)
{
    const bool wide = rval->ty == WF_IR_TY_I128 || rval->ty == WF_IR_TY_V128;
    res->ret_u64 = rval->ty == WF_IR_TY_I128 ? rval->v.u128[0] : rval->v.u64;
    res->ret_hi64 = wide ? rval->v.u128[1] : rval->ty == WF_IR_TY_F80 ? rval->v.u128[1] & 0xFFFFu : 0u;
    res->ret_f64 = rval->ty == WF_IR_TY_F64 || rval->ty == WF_IR_TY_F32 || rval->ty == WF_IR_TY_F80
                       ? wf_real_convert(wf_interp_real_format(rval->ty), WF_REAL_F64, wf_interp_real(rval)).f64
                       : 0.0;
    res->exit_code = (int32_t)wf_interp_sext_i64(rval->ty, rval->v.u64);
    memset(res->ret_vec, 0, sizeof(res->ret_vec));
    memcpy(res->ret_vec, rval->v.bytes, wf_ir_type_is_wide_vec(rval->ty) ? wf_ir_type_bytes(rval->ty) : 0u);
}

// ---------------------------------------------------------------------------
// 8. Main Iterative Execution Loop (wf_interp_open, wf_interp_call, wf_interp_close; wf_opt_interp_run is all three)
// ---------------------------------------------------------------------------

// Shadow of an integer binary result with an undefined operand bit (#5568); a divisor or shift count that
// reached here defined is in range.
static void wf_interp_shadow_binop(WfInterpVal* dst, uint8_t op, uint8_t ty, const WfInterpVal* a, const WfInterpVal* b)
{
    if (ty == WF_IR_TY_I128)
    {
        const __uint128_t sa = wf_interp_sh128(a);
        const __uint128_t sb = wf_interp_sh128(b);
        const __uint128_t va = wf_interp_to_u128(a);
        const __uint128_t vb = wf_interp_to_u128(b);
        const unsigned c = (unsigned)(vb & 127u);
        __uint128_t r = 0u;
        switch (op)
        {
            case WF_IR_OP_ADD:
            case WF_IR_OP_SUB:
            case WF_IR_OP_MUL: r = wf_interp_smear_up128(sa | sb); break;
            case WF_IR_OP_AND: r = (sa & sb) | (va & sb) | (sa & vb); break;
            case WF_IR_OP_OR: r = (sa & sb) | (~va & sb) | (sa & ~vb); break;
            case WF_IR_OP_XOR: r = sa | sb; break;
            case WF_IR_OP_SHL: r = sb != 0u ? ~(__uint128_t)0u : sa << c; break;
            case WF_IR_OP_LSHR: r = sb != 0u ? ~(__uint128_t)0u : sa >> c; break;
            case WF_IR_OP_ASHR: r = sb != 0u ? ~(__uint128_t)0u : (__uint128_t)((__int128_t)sa >> c); break;
            default: r = (sa | sb) != 0u ? ~(__uint128_t)0u : 0u; break;
        }
        wf_interp_set_sh128(dst, r);
    }
    else
    {
        const uint64_t sa = wf_interp_sh64(a);
        const uint64_t sb = wf_interp_sh64(b);
        const uint64_t va = wf_interp_mask_u64(ty, a->v.u64);
        const uint64_t vb = wf_interp_mask_u64(ty, b->v.u64);
        const uint32_t bits = wf_ir_type_bits(ty);
        const uint32_t c = (uint32_t)(vb & (bits > 0u ? (bits - 1u) : 63u));
        uint64_t r = 0u;
        switch (op)
        {
            case WF_IR_OP_ADD:
            case WF_IR_OP_SUB:
            case WF_IR_OP_MUL: r = wf_interp_smear_up64(sa | sb); break;
            case WF_IR_OP_AND: r = (sa & sb) | (va & sb) | (sa & vb); break;
            case WF_IR_OP_OR: r = (sa & sb) | (~va & sb) | (sa & ~vb); break;
            case WF_IR_OP_XOR: r = sa | sb; break;
            case WF_IR_OP_SHL: r = sb != 0u ? UINT64_MAX : sa << c; break;
            case WF_IR_OP_LSHR: r = sb != 0u ? UINT64_MAX : sa >> c; break;
            case WF_IR_OP_ASHR: r = sb != 0u ? UINT64_MAX : (uint64_t)(wf_interp_sext_i64(ty, sa) >> c); break;
            default: r = (sa | sb) != 0u ? UINT64_MAX : 0u; break;
        }
        wf_interp_set_sh64(dst, r);
    }
}

// What the x86-64 instruction INSN makes of A and B, integers of BITS bits. *DEFINED: whether the architecture says so.
static uint64_t wf_interp_x86(uint32_t insn, uint32_t bits, uint64_t a, uint64_t b, bool* defined)
{
    uint64_t r = 0u;
    *defined = a != 0u || (insn != WF_X86_BSF && insn != WF_X86_BSR);
    switch (insn)
    {
        case WF_X86_BSF:
        case WF_X86_TZCNT:
            r = a != 0u ? (uint64_t)__builtin_ctzll(a) : bits;
            break;
        case WF_X86_BSR:
            r = a != 0u ? 63u - (uint64_t)__builtin_clzll(a) : 0u;
            break;
        case WF_X86_LZCNT:
            r = a != 0u ? (uint64_t)__builtin_clzll(a) - (64u - bits) : bits;
            break;
        case WF_X86_POPCNT:
            r = (uint64_t)__builtin_popcountll(a);
            break;
        case WF_X86_BSWAP:
            r = __builtin_bswap64(a) >> (64u - bits);
            break;
        case WF_X86_FS0:
            __asm__("mov %%fs:0, %0" : "=r"(r)); // the interpreter's own thread's, which the code it is compared with has, too
            break;
        case WF_X86_SQRT:
            if (bits == 32u)
            {
                const __m128 x = _mm_castsi128_ps(_mm_cvtsi32_si128((int)(uint32_t)a));
                r = (uint32_t)_mm_cvtsi128_si32(_mm_castps_si128(_mm_sqrt_ss(x)));
            }
            else
            {
                const __m128d x = _mm_castsi128_pd(_mm_cvtsi64_si128((long long)a));
                r = (uint64_t)_mm_cvtsi128_si64(_mm_castpd_si128(_mm_sqrt_sd(x, x)));
            }
            break;
        case WF_X86_CVTSS2SI:
            r = (uint64_t)_mm_cvtss_si64(_mm_castsi128_ps(_mm_cvtsi32_si128((int)(uint32_t)a)));
            break;
        case WF_X86_CVTSD2SI:
            r = (uint64_t)_mm_cvtsd_si64(_mm_castsi128_pd(_mm_cvtsi64_si128((long long)a)));
            break;
        case WF_X86_BZHI:
            r = (b & 0xFFu) < bits ? a & ((UINT64_C(1) << (b & 0xFFu)) - 1u) : a;
            break;
        default:
            *defined = false;
            break;
    }
    return r;
}

// All ones in each lane of LANE bytes of S that has a bit set.
static __m128i wf_interp_vec_smear(__m128i s, uint32_t lane)
{
    const __m128i zero = _mm_setzero_si128();
    const __m128i clear = lane == 1u   ? _mm_cmpeq_epi8(s, zero)
                          : lane == 2u ? _mm_cmpeq_epi16(s, zero)
                          : lane == 4u ? _mm_cmpeq_epi32(s, zero)
                                       : _mm_cmpeq_epi64(s, zero);
    return _mm_xor_si128(clear, _mm_set1_epi8(-1));
}

static uint32_t wf_interp_rol(uint32_t x, uint32_t by)
{
    return (x << by) | (x >> (32u - by));
}

static uint32_t wf_interp_choose(uint32_t x, uint32_t y, uint32_t z)
{
    return (x & y) | (~x & z);
}

static uint32_t wf_interp_majority(uint32_t x, uint32_t y, uint32_t z)
{
    return (x & y) | (x & z) | (y & z);
}

// V rotated right by X, by Y and by Z or, for SHIFT, shifted by Z, in one: SHA-256's functions of a word.
static uint32_t wf_interp_sigma(uint32_t v, uint32_t x, uint32_t y, uint32_t z, bool shift)
{
    return wf_interp_rol(v, 32u - x) ^ wf_interp_rol(v, 32u - y) ^ (shift ? v >> z : wf_interp_rol(v, 32u - z));
}

// What the instruction WHAT of vec.bin makes of A and B. Word 3 of a state is its first one.
static void wf_interp_sha(uint32_t what, uint32_t imm, const uint32_t a[4], const uint32_t b[4], uint32_t r[4])
{
    static const uint32_t k[4] = { 0x5A827999u, 0x6ED9EBA1u, 0x8F1BBCDCu, 0xCA62C1D6u };
    memcpy(r, b, 16u);
    if (what == WF_VEC_SHA1NEXTE)
    {
        r[3] = b[3] + wf_interp_rol(a[3], 30u);
    }
    else if (what == WF_VEC_SHA1MSG1)
    {
        r[3] = a[1] ^ a[3];
        r[2] = a[0] ^ a[2];
        r[1] = b[3] ^ a[1];
        r[0] = b[2] ^ a[0];
    }
    else if (what == WF_VEC_SHA1MSG2)
    {
        r[3] = wf_interp_rol(a[3] ^ b[2], 1u);
        r[2] = wf_interp_rol(a[2] ^ b[1], 1u);
        r[1] = wf_interp_rol(a[1] ^ b[0], 1u);
        r[0] = wf_interp_rol(a[0] ^ r[3], 1u);
    }
    else if (what == WF_VEC_SHA1RNDS4)
    {
        uint32_t s[5] = { a[3], a[2], a[1], a[0], 0u };
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            const uint32_t f = (imm & 3u) == 0u   ? wf_interp_choose(s[1], s[2], s[3])
                               : (imm & 3u) == 2u ? wf_interp_majority(s[1], s[2], s[3])
                                                  : s[1] ^ s[2] ^ s[3];
            const uint32_t next = f + wf_interp_rol(s[0], 5u) + b[3u - i] + s[4] + k[imm & 3u];
            s[4] = s[3];
            s[3] = s[2];
            s[2] = wf_interp_rol(s[1], 30u);
            s[1] = s[0];
            s[0] = next;
        }
        r[3] = s[0];
        r[2] = s[1];
        r[1] = s[2];
        r[0] = s[3];
    }
    else if (what == WF_VEC_SHA256MSG1)
    {
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            r[i] = a[i] + wf_interp_sigma(i < 3u ? a[i + 1u] : b[0], 7u, 18u, 3u, true);
        }
    }
    else
    {
        r[0] = a[0] + wf_interp_sigma(b[2], 17u, 19u, 10u, true);
        r[1] = a[1] + wf_interp_sigma(b[3], 17u, 19u, 10u, true);
        r[2] = a[2] + wf_interp_sigma(r[0], 17u, 19u, 10u, true);
        r[3] = a[3] + wf_interp_sigma(r[1], 17u, 19u, 10u, true);
    }
}

// Two rounds of SHA-256 on the state's words C, D, G and H in A and A, B, E and F in B, from word 3 down. K has the rounds' words
// and constants in sums.
static void wf_interp_sha256_rounds(const uint32_t a[4], const uint32_t b[4], const uint32_t k[2], uint32_t r[4])
{
    uint32_t s[8] = { b[3], b[2], a[3], a[2], b[1], b[0], a[1], a[0] };
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        const uint32_t t = wf_interp_choose(s[4], s[5], s[6]) + wf_interp_sigma(s[4], 6u, 11u, 25u, false) + k[i] + s[7];
        const uint32_t u = wf_interp_majority(s[0], s[1], s[2]) + wf_interp_sigma(s[0], 2u, 13u, 22u, false);
        const uint32_t e = s[3] + t;
        memmove(s + 1, s, 7u * sizeof(s[0]));
        s[4] = e;
        s[0] = t + u;
    }
    r[3] = s[0];
    r[2] = s[1];
    r[1] = s[4];
    r[0] = s[5];
}

// The lanes that WHAT, of the shape PICK, takes from A and B.
static __m128i wf_interp_vec_pick(uint32_t what, uint32_t imm, __m128i a, __m128i b)
{
    __m128i r = _mm_setzero_si128();
    switch ((enum WfOptVec)what)
    {
        case WF_VEC_PUNPCKLBW: r = _mm_unpacklo_epi8(a, b); break;
        case WF_VEC_PUNPCKLWD: r = _mm_unpacklo_epi16(a, b); break;
        case WF_VEC_PUNPCKLDQ: r = _mm_unpacklo_epi32(a, b); break;
        case WF_VEC_PUNPCKLQDQ: r = _mm_unpacklo_epi64(a, b); break;
        case WF_VEC_PUNPCKHBW: r = _mm_unpackhi_epi8(a, b); break;
        case WF_VEC_PUNPCKHWD: r = _mm_unpackhi_epi16(a, b); break;
        case WF_VEC_PUNPCKHDQ: r = _mm_unpackhi_epi32(a, b); break;
        case WF_VEC_PUNPCKHQDQ: r = _mm_unpackhi_epi64(a, b); break;
        case WF_VEC_SHUFPS:
        {
            const __m128i at = _mm_setr_epi32((int)(imm & 3u), (int)((imm >> 2) & 3u), (int)(4u + ((imm >> 4) & 3u)), (int)(4u + ((imm >> 6) & 3u)));
            r = _mm_permutex2var_epi32(a, at, b);
            break;
        }
        case WF_VEC_PALIGNR:
        {
            uint8_t bytes[48];
            memset(bytes, 0, sizeof(bytes));
            _mm_storeu_si128((__m128i*)bytes, b);
            _mm_storeu_si128((__m128i*)(bytes + 16), a);
            r = _mm_loadu_si128((const __m128i*)(bytes + (imm < 32u ? imm : 32u)));
            break;
        }
        default: break;
    }
    return r;
}

// The COUNT PIECES of a pooled constant, repeated in OUT until it has BYTES bytes. The two interpreters share it.
static void wf_interp_constant(const WfOptConst128* pieces, uint32_t count, uint32_t bytes, uint8_t* out)
{
    for (uint32_t k = 0u; 16u * k < bytes; k += 1u)
    {
        const uint64_t words[2] = { pieces[k % count].lo, pieces[k % count].hi };
        memcpy(out + 16u * k, words, sizeof(words));
    }
}

// Whether X's comparison IMM with Y, as vpcmpub has them, holds.
static bool wf_interp_compares(uint32_t imm, uint8_t x, uint8_t y)
{
    const uint32_t kind = imm & 3u;
    const bool holds = kind == 0u ? x == y : kind == 1u ? x < y : kind == 2u ? x <= y : false;
    return holds != ((imm & 4u) != 0u);
}

// The instruction of x86.sys that the low aux word WORD names, on its block of operands at AT. The two interpreters share it.
static void wf_interp_x86_sys(WfInterpState* st, uint32_t word, uint64_t at)
{
    const uint32_t what = wf_ir_vec_what(word);
    const uint32_t imm = wf_ir_vec_imm(word);
    if (what == WF_X86_SHA256RNDS2)
    {
        uint32_t v[3][4];
        uint8_t undef[48];
        uint32_t r[4];
        if (wf_interp_mem_read_sh(st, at, (uint8_t*)v, undef, sizeof(v)))
        {
            // The third operand's high half isn't read.
            wf_interp_sha256_rounds(v[0], v[1], v[2], r);
            memset(undef, wf_interp_bytes_defined(undef, 40u) ? 0 : 0xFF, 16u);
            (void)wf_interp_mem_write_sh(st, at, (const uint8_t*)r, undef, sizeof(r));
        }
    }
    else if (what >= WF_X86_VPCMPUB && what <= WF_X86_VMOVDQU8)
    {
        const uint32_t count = what == WF_X86_VPCMPUB ? 2u : 4u;
        const uint32_t first = what == WF_X86_VMOVDQU8 ? 1u : 0u; // the words from this on are addresses
        uint64_t words[4] = { 0u, 0u, 0u, 0u };
        uint64_t undef[4] = { 0u, 0u, 0u, 0u };
        uint8_t v[3][64];
        uint8_t sh[3][64];
        memset(v, 0, sizeof(v));
        memset(sh, 0, sizeof(sh));
        bool ok = wf_interp_mem_read_sh(st, at, (uint8_t*)words, (uint8_t*)undef, 8u * count);
        for (uint32_t k = first; k < count && ok; k += 1u)
        {
            if (undef[k] != 0u)
            {
                wf_interp_refuse_undef(st, "a wide instruction's address");
                ok = false;
            }
        }
        for (uint32_t k = first; k < (count < 3u ? count : 3u) && ok; k += 1u)
        {
            // vmovdqu8 reads what its mask says of the first, and all of the second.
            const uint64_t reads = what == WF_X86_VMOVDQU8 && k == 1u ? words[0] | undef[0] : UINT64_MAX;
            for (uint32_t i = 0u; i < 64u && ok; i += 1u)
            {
                ok = ((reads >> i) & 1u) == 0u || wf_interp_mem_read_sh(st, words[k] + i, &v[k][i], &sh[k][i], 1u);
            }
        }
        if (ok && what == WF_X86_VPCMPUB)
        {
            uint64_t r[2] = { 0u, 0u };
            for (uint32_t i = 0u; i < 64u; i += 1u)
            {
                r[0] |= (uint64_t)wf_interp_compares(imm, v[0][i], v[1][i]) << i;
                r[1] |= (uint64_t)((sh[0][i] | sh[1][i]) != 0u) << i;
            }
            (void)wf_interp_mem_write_sh(st, at, (const uint8_t*)&r[0], (const uint8_t*)&r[1], 8u);
        }
        else if (ok)
        {
            uint8_t r[2][64];
            for (uint32_t i = 0u; i < 64u; i += 1u)
            {
                const bool table = what == WF_X86_VPERMI2B;
                const uint32_t from = table ? 1u + ((v[0][i] >> 6) & 1u) : ((words[0] >> i) & 1u) != 0u ? 1u : 2u;
                const uint32_t lane = table ? v[0][i] & 63u : i;
                const bool lost = table ? (sh[0][i] & 127u) != 0u : ((undef[0] >> i) & 1u) != 0u;
                r[0][i] = v[from][lane];
                r[1][i] = lost ? 0xFFu : sh[from][lane];
            }
            (void)wf_interp_mem_write_sh(st, words[3], r[0], r[1], 64u);
        }
    }
    else
    {
        wf_interp_fail(st, WF_INTERP_ERR_INVALID_IR, "an instruction with fixed registers");
    }
}

// What the kernel answers to the system call WORDS, its number and then COUNT - 1 arguments. The interpreter asks the kernel itself, on
// copies of the memory, but only for calls that do nothing else than what this knows of:
//   - a number that no call has;
//   - rt_sigprocmask without a new mask: the old one goes to the third argument, and the fourth says how long it is;
//   - futex's FUTEX_WAKE_OP on two words that nobody waits for: the fifth argument's changes as the sixth says.
// Between them, the last two show every argument that is in a wrong register. Any other call is refused. The two interpreters share it.
static uint64_t wf_interp_syscall(WfInterpState* st, const uint64_t* words, uint32_t count)
{
    enum
    {
        RT_SIGPROCMASK = 14,
        FUTEX = 202,
        WAKE_OP_PRIVATE = 5 | 128,
    };
    const uint64_t number = words[0];
    uint64_t a[6] = { 0u, 0u, 0u, 0u, 0u, 0u };
    uint64_t copy[2] = { 0u, 0u };
    uint64_t back = 0u; // where the second copy goes
    uint32_t bytes = 0u;
    bool knows = false;
    memcpy(a, words + 1, ((size_t)count - 1u) * sizeof(uint64_t));
    if (number >= 4096u && number < (UINT64_C(1) << 30))
    {
        knows = true;
    }
    else if (number == RT_SIGPROCMASK && count == 5u && a[1] == 0u)
    {
        back = a[2];
        bytes = back != 0u ? 8u : 0u;
        a[2] = back != 0u ? (uint64_t)(uintptr_t)&copy[1] : 0u;
        knows = true;
    }
    else if (number == FUTEX && count == 7u && a[1] == WAKE_OP_PRIVATE && ((a[0] | a[4]) & 3u) == 0u)
    {
        back = a[4];
        bytes = 4u;
        knows = wf_interp_mem_read(st, a[0], (uint8_t*)&copy[0], bytes) && wf_interp_mem_read(st, back, (uint8_t*)&copy[1], bytes);
        a[0] = (uint64_t)(uintptr_t)&copy[0];
        a[4] = (uint64_t)(uintptr_t)&copy[1];
    }
    uint64_t result = number;
    if (knows)
    {
        register uint64_t r10 __asm__("r10") = a[3];
        register uint64_t r8 __asm__("r8") = a[4];
        register uint64_t r9 __asm__("r9") = a[5];
        __asm__ volatile("syscall" : "+a"(result) : "D"(a[0]), "S"(a[1]), "d"(a[2]), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
        if ((int64_t)result >= 0 && bytes != 0u)
        {
            (void)wf_interp_mem_write(st, back, (const uint8_t*)&copy[1], bytes);
        }
        wf_interp_trace_push(st, WF_TRACE_SYSCALL, 0u, (uint16_t)count, 0u, number, result, 0u);
    }
    else if (st->res->ok)
    {
        char why[96];
        (void)snprintf(why, sizeof(why), "strict refusal: system call %llu", (unsigned long long)number);
        wf_interp_fail(st, WF_INTERP_ERR_UNALLOWED_EXTERN, why);
    }
    return result;
}

// The result of vec.un or vec.bin with the low aux word WORD on 16 bytes, and in *SR its undefined bits, from A and B and theirs.
// FROM is the size of a scalar operand. A lane is undefined if a bit it is made from is. Splats, halves and masks aren't here.
static __m128i wf_interp_vec(uint32_t word, uint32_t from, __m128i a, __m128i b, __m128i sa, __m128i sb, __m128i* sr)
{
    const uint32_t what = wf_ir_vec_what(word);
    const uint32_t imm = wf_ir_vec_imm(word);
    const __m128i ones = _mm_set1_epi8(-1);
    const __m128i low = from == 4u ? _mm_cvtsi32_si128(-1) : _mm_cvtsi64_si128(-1);
    const __m128 fa = _mm_castsi128_ps(a);
    const __m128 fb = _mm_castsi128_ps(b);
    const __m128d da = _mm_castsi128_pd(a);
    const __m128d db = _mm_castsi128_pd(b);
    __m128i r = _mm_setzero_si128();
    __m128i s = ones;
    __m128i count = b;                              // a shift's
    bool counted = _mm_cvtsi128_si64(sb) == 0; // and whether it is defined
    if (what < WF_VEC_COUNT)
    {
        const uint32_t lane = wf_ir_vec_lanes[what];
        switch ((enum WfOptVecShape)wf_ir_vec_shapes[what])
        {
            case WF_VEC_SHAPE_FROM:
                s = _mm_and_si128(sa, low);
                s = what == WF_VEC_FROM_FP ? _mm_or_si128(s, _mm_andnot_si128(low, ones)) : s;
                break;
            case WF_VEC_SHAPE_TO:
                s = sa;
                break;
            case WF_VEC_SHAPE_SHUFFLE:
            {
                const __m128i at = _mm_setr_epi32((int)(imm & 3u), (int)((imm >> 2) & 3u), (int)((imm >> 4) & 3u), (int)((imm >> 6) & 3u));
                r = _mm_castps_si128(_mm_permutevar_ps(fa, at));
                s = _mm_castps_si128(_mm_permutevar_ps(_mm_castsi128_ps(sa), at));
                break;
            }
            case WF_VEC_SHAPE_BITS:
                break;
            case WF_VEC_SHAPE_LANES:
            {
                // pmuludq doesn't read the high half of a lane.
                const __m128i read = what == WF_VEC_PMULUDQ ? _mm_set1_epi64x(UINT32_MAX) : ones;
                s = wf_interp_vec_smear(_mm_and_si128(_mm_or_si128(sa, sb), read), lane);
                break;
            }
            case WF_VEC_SHAPE_PICK:
                r = wf_interp_vec_pick(what, imm, a, b);
                s = wf_interp_vec_pick(what, imm, sa, sb);
                break;
            case WF_VEC_SHAPE_SHIFT:
            case WF_VEC_SHAPE_SPLAT:
            case WF_VEC_SHAPE_HALF:
            default:
                break;
            case WF_VEC_SHAPE_SHIFT_BY:
                count = _mm_cvtsi32_si128((int)imm);
                counted = true;
                break;
            case WF_VEC_SHAPE_MASK:
                r = _mm_cvtsi32_si128(_mm_movemask_epi8(a));
                s = _mm_cvtsi32_si128(_mm_movemask_epi8(sa));
                break;
            case WF_VEC_SHAPE_TABLE:
                // An index's three bits below its highest aren't read.
                r = _mm_shuffle_epi8(a, b);
                s = _mm_or_si128(_mm_shuffle_epi8(sa, b), wf_interp_vec_smear(_mm_and_si128(sb, _mm_set1_epi8((char)0x8F)), 1u));
                break;
            case WF_VEC_SHAPE_WHOLE:
            {
                uint32_t x[3][4];
                _mm_storeu_si128((__m128i*)x[0], a);
                _mm_storeu_si128((__m128i*)x[1], b);
                wf_interp_sha(what, imm, x[0], x[1], x[2]);
                r = _mm_loadu_si128((const __m128i*)x[2]);
                s = _mm_testz_si128(_mm_or_si128(sa, sb), ones) != 0 ? _mm_setzero_si128() : ones;
                break;
            }
        }
    }
    switch ((enum WfOptVec)what)
    {
        case WF_VEC_FROM_INT:
        case WF_VEC_FROM_FP: r = _mm_and_si128(a, low); break;
        case WF_VEC_TO_INT:
        case WF_VEC_TO_FP: r = a; break;
        case WF_VEC_PAND:
            r = _mm_and_si128(a, b);
            s = _mm_or_si128(_mm_and_si128(sa, sb), _mm_or_si128(_mm_and_si128(a, sb), _mm_and_si128(sa, b)));
            break;
        case WF_VEC_POR:
            r = _mm_or_si128(a, b);
            s = _mm_or_si128(_mm_and_si128(sa, sb), _mm_or_si128(_mm_andnot_si128(a, sb), _mm_andnot_si128(b, sa)));
            break;
        case WF_VEC_PXOR:
            r = _mm_xor_si128(a, b);
            s = _mm_or_si128(sa, sb);
            break;
        case WF_VEC_PADDB: r = _mm_add_epi8(a, b); break;
        case WF_VEC_PADDW: r = _mm_add_epi16(a, b); break;
        case WF_VEC_PADDD: r = _mm_add_epi32(a, b); break;
        case WF_VEC_PADDQ: r = _mm_add_epi64(a, b); break;
        case WF_VEC_PSUBB: r = _mm_sub_epi8(a, b); break;
        case WF_VEC_PSUBW: r = _mm_sub_epi16(a, b); break;
        case WF_VEC_PSUBD: r = _mm_sub_epi32(a, b); break;
        case WF_VEC_PSUBQ: r = _mm_sub_epi64(a, b); break;
        case WF_VEC_PMULLW: r = _mm_mullo_epi16(a, b); break;
        case WF_VEC_PMULLD: r = _mm_mullo_epi32(a, b); break;
        case WF_VEC_PMULLQ: r = _mm_mullo_epi64(a, b); break;
        case WF_VEC_PMULUDQ: r = _mm_mul_epu32(a, b); break;
        case WF_VEC_PCMPEQB: r = _mm_cmpeq_epi8(a, b); break;
        case WF_VEC_PCMPEQW: r = _mm_cmpeq_epi16(a, b); break;
        case WF_VEC_PCMPEQD: r = _mm_cmpeq_epi32(a, b); break;
        case WF_VEC_PCMPGTB: r = _mm_cmpgt_epi8(a, b); break;
        case WF_VEC_PCMPGTW: r = _mm_cmpgt_epi16(a, b); break;
        case WF_VEC_PCMPGTD: r = _mm_cmpgt_epi32(a, b); break;
        case WF_VEC_ADDPS:
        {
            // x86 returns the first operand's quieted NaN when both lanes are NaN; Clang's _mm_add_ps may commute VEX operands.
            const __m128i both = _mm_castps_si128(_mm_and_ps(_mm_cmpunord_ps(fa, fa), _mm_cmpunord_ps(fb, fb)));
            const __m128i first = _mm_or_si128(a, _mm_set1_epi32(0x00400000));
            r = _mm_or_si128(_mm_and_si128(both, first), _mm_andnot_si128(both, _mm_castps_si128(_mm_add_ps(fa, fb))));
            break;
        }
        case WF_VEC_ADDPD:
        {
            const __m128i both = _mm_castpd_si128(_mm_and_pd(_mm_cmpunord_pd(da, da), _mm_cmpunord_pd(db, db)));
            const __m128i first = _mm_or_si128(a, _mm_set1_epi64x(INT64_C(0x0008000000000000)));
            r = _mm_or_si128(_mm_and_si128(both, first), _mm_andnot_si128(both, _mm_castpd_si128(_mm_add_pd(da, db))));
            break;
        }
        case WF_VEC_SUBPS: r = _mm_castps_si128(_mm_sub_ps(fa, fb)); break;
        case WF_VEC_SUBPD: r = _mm_castpd_si128(_mm_sub_pd(da, db)); break;
        case WF_VEC_MULPS:
        {
            const __m128i both = _mm_castps_si128(_mm_and_ps(_mm_cmpunord_ps(fa, fa), _mm_cmpunord_ps(fb, fb)));
            const __m128i first = _mm_or_si128(a, _mm_set1_epi32(0x00400000));
            r = _mm_or_si128(_mm_and_si128(both, first), _mm_andnot_si128(both, _mm_castps_si128(_mm_mul_ps(fa, fb))));
            break;
        }
        case WF_VEC_MULPD:
        {
            const __m128i both = _mm_castpd_si128(_mm_and_pd(_mm_cmpunord_pd(da, da), _mm_cmpunord_pd(db, db)));
            const __m128i first = _mm_or_si128(a, _mm_set1_epi64x(INT64_C(0x0008000000000000)));
            r = _mm_or_si128(_mm_and_si128(both, first), _mm_andnot_si128(both, _mm_castpd_si128(_mm_mul_pd(da, db))));
            break;
        }
        case WF_VEC_DIVPS: r = _mm_castps_si128(_mm_div_ps(fa, fb)); break;
        case WF_VEC_DIVPD: r = _mm_castpd_si128(_mm_div_pd(da, db)); break;
        case WF_VEC_CMPPS:
        {
            const __m128 c = (imm & 3u) == 0u   ? _mm_cmpeq_ps(fa, fb)
                             : (imm & 3u) == 1u ? _mm_cmplt_ps(fa, fb)
                             : (imm & 3u) == 2u ? _mm_cmple_ps(fa, fb)
                                                : _mm_cmpunord_ps(fa, fb);
            r = _mm_xor_si128(_mm_castps_si128(c), (imm & 4u) != 0u ? ones : _mm_setzero_si128());
            break;
        }
        case WF_VEC_CMPPD:
        {
            const __m128d c = (imm & 3u) == 0u   ? _mm_cmpeq_pd(da, db)
                              : (imm & 3u) == 1u ? _mm_cmplt_pd(da, db)
                              : (imm & 3u) == 2u ? _mm_cmple_pd(da, db)
                                                 : _mm_cmpunord_pd(da, db);
            r = _mm_xor_si128(_mm_castpd_si128(c), (imm & 4u) != 0u ? ones : _mm_setzero_si128());
            break;
        }
        // An undefined bit moves with its lane's others.
        case WF_VEC_PSLLW:
        case WF_VEC_PSLLWI:
            r = _mm_sll_epi16(a, count);
            s = counted ? _mm_sll_epi16(sa, count) : ones;
            break;
        case WF_VEC_PSLLD:
        case WF_VEC_PSLLDI:
            r = _mm_sll_epi32(a, count);
            s = counted ? _mm_sll_epi32(sa, count) : ones;
            break;
        case WF_VEC_PSLLQ:
        case WF_VEC_PSLLQI:
            r = _mm_sll_epi64(a, count);
            s = counted ? _mm_sll_epi64(sa, count) : ones;
            break;
        case WF_VEC_PSRLW:
        case WF_VEC_PSRLWI:
            r = _mm_srl_epi16(a, count);
            s = counted ? _mm_srl_epi16(sa, count) : ones;
            break;
        case WF_VEC_PSRLD:
        case WF_VEC_PSRLDI:
            r = _mm_srl_epi32(a, count);
            s = counted ? _mm_srl_epi32(sa, count) : ones;
            break;
        case WF_VEC_PSRLQ:
        case WF_VEC_PSRLQI:
            r = _mm_srl_epi64(a, count);
            s = counted ? _mm_srl_epi64(sa, count) : ones;
            break;
        case WF_VEC_PSRAW:
        case WF_VEC_PSRAWI:
            r = _mm_sra_epi16(a, count);
            s = counted ? _mm_sra_epi16(sa, count) : ones;
            break;
        case WF_VEC_PSRAD:
        case WF_VEC_PSRADI:
            r = _mm_sra_epi32(a, count);
            s = counted ? _mm_sra_epi32(sa, count) : ones;
            break;
        case WF_VEC_PSRAQI:
            r = _mm_sra_epi64(a, count);
            s = counted ? _mm_sra_epi64(sa, count) : ones;
            break;
        default: break; // its shape has made it
    }
    *sr = s;
    return r;
}

// The bits that aren't defined in WHAT's lanes with a NaN in both A and B, if it is a sum or product: the sign and all below the
// quiet bit. The processor gives the first operand's, and the encoder may let the two trade places.
static __m128i wf_interp_vec_two_nans(uint32_t what, __m128i a, __m128i b)
{
    const __m128 fa = _mm_castsi128_ps(a);
    const __m128 fb = _mm_castsi128_ps(b);
    const __m128d da = _mm_castsi128_pd(a);
    const __m128d db = _mm_castsi128_pd(b);
    __m128i s = _mm_setzero_si128();
    if (what == WF_VEC_ADDPS || what == WF_VEC_MULPS)
    {
        s = _mm_andnot_si128(_mm_set1_epi32(0x7FC00000), _mm_castps_si128(_mm_and_ps(_mm_cmpunord_ps(fa, fa), _mm_cmpunord_ps(fb, fb))));
    }
    else if (what == WF_VEC_ADDPD || what == WF_VEC_MULPD)
    {
        s = _mm_andnot_si128(_mm_set1_epi64x(INT64_C(0x7FF8000000000000)), _mm_castpd_si128(_mm_and_pd(_mm_cmpunord_pd(da, da), _mm_cmpunord_pd(db, db))));
    }
    return s;
}

// The lowest BYTES bytes at V, up to 8, as a number.
static uint64_t wf_interp_lane(const uint8_t* v, uint32_t bytes)
{
    uint64_t r = 0u;
    memcpy(&r, v, bytes);
    return r;
}

// V, an integer of BYTES bytes, as one of 64 bits.
static uint64_t wf_interp_lane_extended(uint64_t v, uint32_t bytes, bool with_sign)
{
    const uint32_t above = 64u - 8u * bytes;
    return with_sign ? (uint64_t)((int64_t)(v << above) >> above) : v;
}

// V, a float or a double by its BYTES bytes.
static double wf_interp_lane_real(uint64_t v, uint32_t bytes)
{
    float f = 0.0f;
    double d = 0.0;
    memcpy(&f, &v, sizeof(f));
    memcpy(&d, &v, sizeof(d));
    return bytes == 4u ? (double)f : d;
}

// X as a float or a double by its BYTES bytes, rounded to nearest.
static uint64_t wf_interp_real_lane(double x, uint32_t bytes)
{
    const float f = (float)x;
    uint64_t r = 0u;
    memcpy(&r, bytes == 4u ? (const void*)&f : (const void*)&x, bytes);
    return r;
}

// X without its fraction as an integer of BYTES bytes, 4 or 8. One that can't hold it gives its highest bit alone or, without a sign, every bit,
// and so does a NaN. An X that is less than 1 below the least signed integer gives that one, which has the same bits.
static uint64_t wf_interp_lane_truncated(double x, uint32_t bytes, bool with_sign)
{
    const double limit = bytes == 4u ? 2147483648.0 : 9223372036854775808.0;
    const bool holds = (with_sign ? x >= -limit : x > -1.0) && x < (with_sign ? limit : 2.0 * limit);
    return !holds ? (with_sign ? UINT64_C(1) << (8u * bytes - 1u) : UINT64_MAX) : with_sign ? (uint64_t)(int64_t)x : (uint64_t)x;
}

// Lane V of FROM bytes as operation WHAT of the shape CONVERT with the immediate IMM makes one of BYTES bytes of it. What is above those doesn't
// count.
static uint64_t wf_interp_lane_converted(uint32_t what, uint32_t imm, uint32_t from, uint32_t bytes, uint64_t v)
{
    _Static_assert(WF_VEC_CVTU64F64 - WF_VEC_CVTI32F32 == 7 && WF_VEC_CVTF64U64 - WF_VEC_CVTF32I32 == 7, "the signed one comes before the unsigned one");
    const bool with_sign = (what >= WF_VEC_CVTF32I32 ? (what - WF_VEC_CVTF32I32) & 1u : (what - WF_VEC_CVTI32F32) & 1u) == 0u;
    uint64_t r = v;
    if (what >= WF_VEC_SEXTBW && what <= WF_VEC_SEXTDQ)
    {
        r = wf_interp_lane_extended(v, from, true);
    }
    else if (what >= WF_VEC_CVTI32F32 && what <= WF_VEC_CVTU64F64)
    {
        const uint64_t whole = wf_interp_lane_extended(v, from, with_sign);
        const float f = with_sign ? (float)(int64_t)whole : (float)whole; // not through a double, which would round twice
        const double d = with_sign ? (double)(int64_t)whole : (double)whole;
        r = 0u;
        memcpy(&r, bytes == 4u ? (const void*)&f : (const void*)&d, bytes);
    }
    else if (what >= WF_VEC_CVTF32I32 && what <= WF_VEC_CVTF64U64)
    {
        r = wf_interp_lane_truncated(wf_interp_lane_real(v, from), bytes, with_sign);
    }
    else if (what >= WF_VEC_CVTF32F64 && what <= WF_VEC_CVTF64F32)
    {
        r = wf_interp_real_lane(wf_interp_lane_real(v, from), bytes);
    }
    else if (what == WF_VEC_SQRTF32 || what == WF_VEC_SQRTF64)
    {
        const __m128i x = _mm_cvtsi64_si128((int64_t)v);
        r = (uint64_t)_mm_cvtsi128_si64(what == WF_VEC_SQRTF32 ? _mm_castps_si128(_mm_sqrt_ps(_mm_castsi128_ps(x))) : _mm_castpd_si128(_mm_sqrt_pd(_mm_castsi128_pd(x))));
    }
    else if (what == WF_VEC_ROUNDF32 || what == WF_VEC_ROUNDF64)
    {
        const __m128d x = _mm_set_sd(wf_interp_lane_real(v, from));
        const uint32_t mode = imm & 3u;
        const __m128d whole = mode == 0u   ? _mm_round_pd(x, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC)
                              : mode == 1u ? _mm_round_pd(x, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC)
                              : mode == 2u ? _mm_round_pd(x, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC)
                                           : _mm_round_pd(x, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
        r = wf_interp_real_lane(_mm_cvtsd_f64(whole), bytes);
    }
    return r;
}

// Lanes A and B of LANE bytes as WHAT makes one of them: A shifted by the count B, or the smaller or larger one.
static uint64_t wf_interp_lanes_paired(uint32_t what, uint32_t lane, uint64_t a, uint64_t b)
{
    _Static_assert(WF_VEC_SARQ - WF_VEC_SHLW == 8 && WF_VEC_MAXI8 - WF_VEC_MINI8 == 10 && WF_VEC_MINF32 - WF_VEC_MINI8 == 8, "by kind, and then by size");
    const uint32_t bits = 8u * lane;
    uint64_t r = 0u;
    if (what <= WF_VEC_SARQ)
    {
        const bool with_sign = what >= WF_VEC_SARW;
        const uint32_t by = b < bits ? (uint32_t)b : bits - 1u;
        const uint64_t whole = wf_interp_lane_extended(a, lane, with_sign);
        r = with_sign ? (uint64_t)((int64_t)whole >> by) : b >= bits ? 0u : what <= WF_VEC_SHLQ ? whole << by : whole >> by;
    }
    else
    {
        const uint32_t kind = (what - WF_VEC_MINI8) % 10u; // four signed ones, four unsigned ones, and two real ones
        const uint64_t first = what < WF_VEC_MAXI8 ? a : b;
        const uint64_t second = what < WF_VEC_MAXI8 ? b : a;
        const bool less = kind >= 8u  ? wf_interp_lane_real(first, lane) < wf_interp_lane_real(second, lane)
                          : kind < 4u ? (int64_t)wf_interp_lane_extended(first, lane, true) < (int64_t)wf_interp_lane_extended(second, lane, true)
                                      : first < second;
        r = less ? a : b;
    }
    return r;
}

// A * B + C with the signs that WHAT gives the product and C, rounded once. A NaN comes out as it is, but quiet: the signs aren't for it. *UNSURE
// gets its bits if there are several, since the processor and the order of the operands decide which one it is.
static uint64_t wf_interp_lanes_fused(uint32_t what, uint32_t lane, uint64_t a, uint64_t b, uint64_t c, uint64_t* unsure)
{
    const uint64_t sign = UINT64_C(1) << (8u * lane - 1u);
    const uint64_t quiet = lane == 4u ? UINT64_C(0x400000) : UINT64_C(0x8000000000000);
    const uint32_t kind = (what - WF_VEC_MADDF32) / 2u; // madd, msub, nmadd, nmsub
    const uint64_t operands[3] = { a, b, c };
    uint32_t nans = 0u;
    uint64_t r = 0u;
    for (uint32_t k = 0u; k < 3u; k += 1u)
    {
        const double x = wf_interp_lane_real(operands[k], lane);
        r = x != x && nans == 0u ? operands[k] | quiet : r;
        nans += x != x ? 1u : 0u;
    }
    if (nans == 0u)
    {
        const double x = wf_interp_lane_real((kind & 2u) != 0u ? a ^ sign : a, lane);
        const double y = wf_interp_lane_real(b, lane);
        const double z = wf_interp_lane_real((kind & 1u) != 0u ? c ^ sign : c, lane);
        const float f = fmaf((float)x, (float)y, (float)z);
        const double d = fma(x, y, z);
        memcpy(&r, lane == 4u ? (const void*)&f : (const void*)&d, lane);
    }
    *unsure = nans > 1u ? sign | (quiet - 1u) : 0u;
    return r;
}

// All 64 bits if V has one, for an undefined bit that makes its lane undefined.
static uint64_t wf_interp_lane_lost(uint64_t v)
{
    return v != 0u ? UINT64_MAX : 0u;
}

// wf_interp_vec_bytes for the operations from shl.w on, lane by lane. Undefined bits that are only moved go along: with a permuted or a shifted lane,
// and with an integer that changes its size, whose sign may fill several. What an instruction doesn't read doesn't count, so an index's upper bits
// and the lanes above those it converts.
static void wf_interp_vec_by_lane(uint32_t word, uint32_t from, uint32_t width, uint8_t in[6][64], uint8_t out[2][64])
{
    const uint32_t what = wf_ir_vec_what(word);
    const uint32_t imm = wf_ir_vec_imm(word);
    const uint8_t shape = wf_ir_vec_shapes[what];
    const uint32_t lane = wf_ir_vec_lanes[what];
    const uint32_t from_lane = shape == WF_VEC_SHAPE_CONVERT ? wf_ir_vec_from_lanes[what] : lane;
    const uint32_t lanes = shape == WF_VEC_SHAPE_CONVERT ? wf_ir_vec_two_sizes(from_lane, from, lane, width) : lane != 0u ? width / lane : 0u;
    for (uint32_t i = 0u; i < lanes; i += 1u)
    {
        uint64_t x[6];
        uint64_t r = 0u;
        uint64_t s = 0u;
        for (uint32_t k = 0u; k < 6u; k += 1u)
        {
            x[k] = wf_interp_lane(in[k] + i * from_lane, from_lane);
        }
        if (shape == WF_VEC_SHAPE_CONVERT)
        {
            const bool moves = what <= WF_VEC_TRUNCQD;
            r = wf_interp_lane_converted(what, imm, from_lane, lane, x[0]);
            s = moves ? wf_interp_lane_converted(what, imm, from_lane, lane, x[1]) : wf_interp_lane_lost(x[1]);
        }
        else if (shape == WF_VEC_SHAPE_PERM || shape == WF_VEC_SHAPE_PERM2)
        {
            const bool two = shape == WF_VEC_SHAPE_PERM2;
            const uint32_t reads = two ? 2u * lanes - 1u : lanes - 1u;
            const uint32_t takes = (uint32_t)x[two ? 2 : 0] & reads;
            const uint32_t table = !two ? 2u : takes < lanes ? 0u : 4u;
            const uint32_t at = (takes & (lanes - 1u)) * lane;
            r = wf_interp_lane(in[table] + at, lane);
            s = wf_interp_lane(in[table + 1u] + at, lane) | wf_interp_lane_lost(x[two ? 3 : 1] & reads);
        }
        else if (shape == WF_VEC_SHAPE_FUSED)
        {
            r = wf_interp_lanes_fused(what, lane, x[0], x[2], x[4], &s);
            s |= wf_interp_lane_lost(x[1] | x[3] | x[5]);
        }
        else
        {
            r = wf_interp_lanes_paired(what, lane, x[0], x[2]);
            s = what <= WF_VEC_SARQ ? wf_interp_lanes_paired(what, lane, x[1], x[2]) | wf_interp_lane_lost(x[3]) : wf_interp_lane_lost(x[1] | x[3]);
        }
        memcpy(out[0] + i * lane, &r, lane);
        memcpy(out[1] + i * lane, &s, lane);
    }
    for (uint32_t k = 0u; k < 2u && shape == WF_VEC_SHAPE_JOIN; k += 1u)
    {
        memcpy(out[k], in[k], from <= 32u ? from : 32u);
        memcpy(out[k] + (from <= 32u ? from : 0u), in[2u + k], from <= 32u ? from : 32u);
    }
}

// Whether the lanes at X and Y compare as WHAT, one of vec.cmp's operations, says with the immediate IMM. That stands for some of "less",
// "equal", "greater" and "unordered". Its fifth bit only decides which NaNs raise a flag.
static bool wf_interp_lanes_compare(uint32_t what, uint32_t imm, const uint8_t* x, const uint8_t* y)
{
    // By the low four bits: 1 for less, 2 for equal, 4 for greater, 8 for unordered, which integers never are.
    static const uint8_t holds[16] = { 2u, 1u, 3u, 8u, 13u, 14u, 12u, 7u, 10u, 9u, 11u, 0u, 5u, 6u, 4u, 15u };
    const uint32_t lane = wf_ir_vec_lanes[what];
    uint8_t relation = 0u;
    if (what == WF_VEC_CMPF32)
    {
        float a = 0.0f;
        float b = 0.0f;
        memcpy(&a, x, sizeof(a));
        memcpy(&b, y, sizeof(b));
        relation = a < b ? 1u : a > b ? 4u : a == b ? 2u : 8u;
    }
    else if (what == WF_VEC_CMPF64)
    {
        double a = 0.0;
        double b = 0.0;
        memcpy(&a, x, sizeof(a));
        memcpy(&b, y, sizeof(b));
        relation = a < b ? 1u : a > b ? 4u : a == b ? 2u : 8u;
    }
    else
    {
        // At the top of 64 bits, where a signed number has its sign in the highest bit, which the other order takes for the largest.
        const uint64_t flip = what <= WF_VEC_CMPI64 ? UINT64_C(1) << 63 : 0u;
        uint64_t a = 0u;
        uint64_t b = 0u;
        memcpy(&a, x, lane);
        memcpy(&b, y, lane);
        a = (a << (64u - 8u * lane)) ^ flip;
        b = (b << (64u - 8u * lane)) ^ flip;
        relation = a < b ? 1u : a > b ? 4u : 2u;
    }
    return (holds[imm & 15u] & relation) != 0u;
}

// wf_interp_vec_bytes for an operation with a mask. An undefined bit of a mask makes only its own lane or bit undefined, but for the
// moves to an integer and the tests: there it does all of the result.
static void wf_interp_vec_masks(uint32_t word, uint32_t from, uint32_t width, uint8_t in[6][64], uint8_t out[2][64])
{
    const uint32_t what = wf_ir_vec_what(word);
    const uint32_t imm = wf_ir_vec_imm(word);
    const uint32_t lane = wf_ir_vec_lanes[what];
    uint64_t x[6];
    for (uint32_t k = 0u; k < 6u; k += 1u)
    {
        memcpy(&x[k], in[k], sizeof(x[k]));
    }
    const uint64_t a = x[0];
    const uint64_t sa = x[1];
    const uint64_t b = x[2];
    const uint64_t sb = x[3];
    uint64_t r = 0u;
    uint64_t s = 0u;
    switch ((enum WfOptVecShape)wf_ir_vec_shapes[what])
    {
        case WF_VEC_SHAPE_CMP:
            for (uint32_t i = 0u; i < from / lane; i += 1u)
            {
                const uint64_t holds = wf_interp_lanes_compare(what, imm, in[0] + i * lane, in[2] + i * lane) ? 1u : 0u;
                const uint64_t lost = wf_interp_bytes_defined(in[1] + i * lane, lane) && wf_interp_bytes_defined(in[3] + i * lane, lane) ? 0u : 1u;
                const uint64_t active = (x[4] >> i) & 1u;
                const uint64_t unsure = (x[5] >> i) & 1u;
                r |= (active & holds) << i;
                s |= ((unsure & lost) | (unsure & holds) | (active & lost)) << i;
            }
            break;
        case WF_VEC_SHAPE_BLEND:
            for (uint32_t at = 0u; at < width; at += lane)
            {
                const uint32_t takes = ((x[4] >> (at / lane)) & 1u) != 0u ? 2u : 0u;
                memcpy(out[0] + at, in[takes] + at, lane);
                memcpy(out[1] + at, in[takes + 1u] + at, lane);
                if (((x[5] >> (at / lane)) & 1u) != 0u)
                {
                    memset(out[1] + at, 0xFF, lane);
                }
            }
            break;
        case WF_VEC_SHAPE_KLANES:
            for (uint32_t at = 0u; at < width; at += lane)
            {
                memset(out[0] + at, ((a >> (at / lane)) & 1u) != 0u ? 0xFF : 0, lane);
                memset(out[1] + at, ((sa >> (at / lane)) & 1u) != 0u ? 0xFF : 0, lane);
            }
            break;
        case WF_VEC_SHAPE_KBITS:
            r = what == WF_VEC_KAND ? a & b : what == WF_VEC_KANDN ? ~a & b : what == WF_VEC_KOR ? a | b : a ^ b;
            s = what == WF_VEC_KAND    ? (sa & sb) | (a & sb) | (sa & b)
                : what == WF_VEC_KANDN ? (sa & sb) | (~a & sb) | (sa & b)
                : what == WF_VEC_KOR   ? (sa & sb) | (~a & sb) | (sa & ~b)
                                       : sa | sb;
            break;
        case WF_VEC_SHAPE_KNOT:
            r = ~a;
            s = sa;
            break;
        case WF_VEC_SHAPE_KSHIFT:
            r = imm >= 8u * width ? 0u : what == WF_VEC_KSHL ? a << imm : a >> imm;
            s = imm >= 8u * width ? 0u : what == WF_VEC_KSHL ? sa << imm : sa >> imm;
            break;
        case WF_VEC_SHAPE_KJOIN:
            r = (a << (8u * (from & 7u))) | b;
            s = (sa << (8u * (from & 7u))) | sb;
            break;
        case WF_VEC_SHAPE_KTO:
            r = a;
            s = sa != 0u ? UINT64_MAX : 0u;
            break;
        case WF_VEC_SHAPE_KTEST:
            r = (what == WF_VEC_KANY ? (a & b) != 0u : (a & b) == b) ? 1u : 0u;
            s = ((sa & b) | sb) != 0u ? 1u : 0u;
            break;
        case WF_VEC_SHAPE_PACK:
        {
            const uint64_t there = UINT64_MAX >> (64u - width / lane);
            const bool compresses = what <= WF_VEC_COMPRESSQ;
            uint32_t next = 0u;
            for (uint32_t i = 0u; i < width / lane; i += 1u)
            {
                if (((b >> i) & 1u) != 0u)
                {
                    const uint32_t to = (compresses ? next : i) * lane;
                    const uint32_t at = (compresses ? i : next) * lane;
                    memcpy(out[0] + to, in[0] + at, lane);
                    memcpy(out[1] + to, in[1] + at, lane);
                    next += 1u;
                }
            }
            // Which element goes where depends on every bit of the mask. compress has a rule for its vector, too: a pass blends it first.
            if ((sb & there) != 0u || (compresses && !wf_interp_bytes_defined(in[1], width)))
            {
                memset(out[1], 0xFF, width);
            }
            break;
        }
        case WF_VEC_SHAPE_KFROM:
        case WF_VEC_SHAPE_KSIZE:
        default:
            r = a;
            s = sa;
            break;
    }
    if (wf_ir_vec_shapes[what] != WF_VEC_SHAPE_BLEND && wf_ir_vec_shapes[what] != WF_VEC_SHAPE_KLANES && wf_ir_vec_shapes[what] != WF_VEC_SHAPE_PACK)
    {
        memcpy(out[0], &r, width < 8u ? width : 8u);
        memcpy(out[1], &s, width < 8u ? width : 8u);
    }
}

// The result of vector operation WORD, the low aux word, WIDTH bytes, in OUT[0], and its undefined bits in OUT[1]. IN has the first
// operand of FROM bytes, its undefined bits, and then the same of the second and the third. The two interpreters share it.
static void wf_interp_vec_bytes(uint32_t word, uint32_t from, uint32_t width, uint8_t in[6][64], uint8_t out[2][64])
{
    const uint32_t what = wf_ir_vec_what(word);
    const uint8_t shape = what < WF_VEC_COUNT ? wf_ir_vec_shapes[what] : 0u;
    memset(out[0], 0, 64u);
    memset(out[1], 0, 64u);
    if (shape >= WF_VEC_SHAPE_CMP)
    {
        wf_interp_vec_masks(word, from, width, in, out);
    }
    else if (shape == WF_VEC_SHAPE_SPLAT)
    {
        for (uint32_t k = 0u; k < width; k += 1u)
        {
            out[0][k] = in[0][k % wf_ir_vec_lanes[what]];
            out[1][k] = in[1][k % wf_ir_vec_lanes[what]];
        }
    }
    else if (shape == WF_VEC_SHAPE_HALF)
    {
        const uint32_t bytes = width <= 32u ? width : 32u;
        const uint32_t at = ((wf_ir_vec_imm(word) & (what == WF_VEC_QUARTER ? 3u : 1u)) * bytes) & 63u;
        memcpy(out[0], in[0] + at, bytes);
        memcpy(out[1], in[1] + at, bytes);
    }
    else if (what >= WF_VEC_SHLW)
    {
        wf_interp_vec_by_lane(word, from, width, in, out);
    }
    else
    {
        for (uint32_t at = 0u; at < width; at += 16u)
        {
            __m128i x[4];
            for (uint32_t k = 0u; k < 4u; k += 1u)
            {
                x[k] = _mm_loadu_si128((const __m128i*)(in[k] + at));
            }
            __m128i undef = _mm_setzero_si128();
            const __m128i r = wf_interp_vec(word, from, x[0], x[2], x[1], x[3], &undef);
            undef = width > 16u ? _mm_or_si128(undef, wf_interp_vec_two_nans(what, x[0], x[2])) : undef;
            _mm_storeu_si128((__m128i*)(out[0] + at), r);
            _mm_storeu_si128((__m128i*)(out[1] + at), undef);
        }
    }
}

// What a vector operation on memory takes and gives, each with its undefined bits behind it.
typedef struct WfInterpVecAccess WfInterpVecAccess;
struct WfInterpVecAccess
{
    uint64_t at[2]; // the address
    uint64_t mask[2];
    uint32_t index_bytes; // of a gather or scatter
    uint32_t data_bytes;
    uint8_t index[2][64];
    uint8_t data[2][64]; // what is stored or, afterwards, what was loaded
};

// Makes the accesses of WORD, the low aux word of a load, store, gather or scatter: one for each lane that the mask has, from the lowest on.
// Which bytes these are must not depend on an undefined bit: of the mask, or of the address or index of a lane that it has. Undefined
// bits of the data go along, as with a scalar access. The two interpreters share it.
static void wf_interp_vec_access(WfInterpState* st, uint32_t word, WfInterpVecAccess* x)
{
    const uint32_t what = wf_ir_vec_what(word);
    const uint8_t shape = wf_ir_vec_shapes[what];
    const uint32_t lane = wf_ir_vec_lanes[what];
    const uint32_t index_lane = wf_ir_vec_index_lane(what);
    const bool indexed = shape == WF_VEC_SHAPE_GATHER || shape == WF_VEC_SHAPE_SCATTER;
    const bool loads = shape == WF_VEC_SHAPE_LOAD || shape == WF_VEC_SHAPE_GATHER;
    const uint32_t lanes = indexed ? wf_ir_vec_gather_lanes(what, x->index_bytes, x->data_bytes) : x->data_bytes / lane;
    const uint64_t there = lanes != 0u ? UINT64_MAX >> (64u - lanes) : 0u;
    const uint64_t active = x->mask[0] & there;
    if (loads)
    {
        memset(x->data, 0, sizeof(x->data));
    }
    if (lanes == 0u)
    {
        wf_interp_fail(st, WF_INTERP_ERR_INVALID_IR, "a vector access on other sizes");
    }
    else if ((x->mask[1] & there) != 0u)
    {
        wf_interp_refuse_undef(st, "the mask of a vector access");
    }
    else if (active != 0u && x->at[1] != 0u)
    {
        wf_interp_refuse_undef(st, "the address of a vector access");
    }
    for (uint32_t i = 0u; i < lanes && st->res->ok; i += 1u)
    {
        if (((active >> i) & 1u) != 0u)
        {
            uint64_t far = (uint64_t)i * lane;
            if (indexed)
            {
                int32_t half = 0;
                memcpy(&half, x->index[0] + i * index_lane, sizeof(half));
                far = (uint64_t)(int64_t)half;
                if (index_lane == sizeof(far))
                {
                    memcpy(&far, x->index[0] + i * index_lane, sizeof(far));
                }
                far <<= wf_ir_vec_imm(word);
                if (!wf_interp_bytes_defined(x->index[1] + i * index_lane, index_lane))
                {
                    wf_interp_refuse_undef(st, "the index of a vector access");
                }
            }
            if (st->res->ok && loads)
            {
                (void)wf_interp_mem_read_sh(st, x->at[0] + far, x->data[0] + i * lane, x->data[1] + i * lane, lane);
            }
            else if (st->res->ok)
            {
                (void)wf_interp_mem_write_sh(st, x->at[0] + far, x->data[0] + i * lane, x->data[1] + i * lane, lane);
            }
        }
    }
}

// Shadow of a pure instruction's result DST from its operands' (#5568), once the value is computed. Instructions
// that move bytes (loads, stores, copies, lanes, bitcasts, phis, calls) carry their shadow where they run.
static void wf_interp_shadow_result(WfInterpState* st, const WfOptInst* inst, const WfInterpVal* vals, WfInterpVal* dst)
{
    const uint8_t op = inst->op;
    const uint8_t ty = inst->ty;
    switch (op)
    {
        case WF_IR_OP_NEG:
        case WF_IR_OP_NOT:
        {
            const WfInterpVal* const a = &vals[inst->op0];
            if (ty == WF_IR_TY_I128)
            {
                const __uint128_t sa = wf_interp_sh128(a);
                wf_interp_set_sh128(dst, op == WF_IR_OP_NEG ? wf_interp_smear_up128(sa) : sa);
            }
            else
            {
                const uint64_t sa = wf_interp_sh64(a);
                wf_interp_set_sh64(dst, op == WF_IR_OP_NEG ? wf_interp_smear_up64(sa) : sa);
            }
            break;
        }
        case WF_IR_OP_I128_MAKE:
            wf_interp_set_sh128(dst, ((__uint128_t)wf_interp_sh64(&vals[inst->op1]) << 64) |
                                     (__uint128_t)wf_interp_sh64(&vals[inst->op0]));
            break;
        case WF_IR_OP_I128_LO:
            wf_interp_set_sh64(dst, (uint64_t)wf_interp_sh128(&vals[inst->op0]));
            break;
        case WF_IR_OP_I128_HI:
            wf_interp_set_sh64(dst, (uint64_t)(wf_interp_sh128(&vals[inst->op0]) >> 64));
            break;
        case WF_IR_OP_FADD:
        case WF_IR_OP_FSUB:
        case WF_IR_OP_FMUL:
        case WF_IR_OP_FDIV:
        case WF_IR_OP_FNEG:
        case WF_IR_OP_FMA:
        {
            const bool undef = wf_interp_val_undef(st, &vals[inst->op0]) ||
                               (op != WF_IR_OP_FNEG && wf_interp_val_undef(st, &vals[inst->op1])) ||
                               (op == WF_IR_OP_FMA && wf_interp_val_undef(st, &vals[inst->op2]));
            if (undef)
            {
                wf_interp_set_sh_all(st, dst);
            }
            break;
        }
        case WF_IR_OP_ICMP:
        case WF_IR_OP_FCMP:
            if (wf_interp_val_undef(st, &vals[inst->op0]) || wf_interp_val_undef(st, &vals[inst->op1]))
            {
                wf_interp_set_sh64(dst, 1u);
            }
            break;
        case WF_IR_OP_SELECT:
            // A defined condition picks its operand's shadow with the value (the copy in the switch).
            if (wf_interp_val_undef(st, &vals[inst->op0]))
            {
                wf_interp_set_sh_all(st, dst);
            }
            break;
        case WF_IR_OP_TRUNC:
        case WF_IR_OP_ZEXT:
        case WF_IR_OP_SEXT:
        {
            const WfInterpVal* const a = &vals[inst->op0];
            if (a->ty == WF_IR_TY_I128)
            {
                const __uint128_t sa = wf_interp_sh128(a);
                if (ty == WF_IR_TY_I128)
                {
                    wf_interp_set_sh128(dst, sa);
                }
                else
                {
                    wf_interp_set_sh64(dst, (uint64_t)sa);
                }
            }
            else
            {
                const uint64_t sa = wf_interp_sh64(a);
                const uint64_t ext = op == WF_IR_OP_SEXT ? (uint64_t)wf_interp_sext_i64(a->ty, sa) : sa;
                if (ty == WF_IR_TY_I128)
                {
                    const uint64_t hi = (op == WF_IR_OP_SEXT && (ext >> 63) != 0u) ? UINT64_MAX : 0u;
                    wf_interp_set_sh128(dst, ((__uint128_t)hi << 64) | (__uint128_t)ext);
                }
                else
                {
                    wf_interp_set_sh64(dst, ext);
                }
            }
            break;
        }
        case WF_IR_OP_FPTRUNC:
        case WF_IR_OP_FPEXT:
        case WF_IR_OP_SITOFP:
        case WF_IR_OP_UITOFP:
        case WF_IR_OP_FPTOSI:
        case WF_IR_OP_FPTOUI:
            if (wf_interp_val_undef(st, &vals[inst->op0]))
            {
                wf_interp_set_sh_all(st, dst);
            }
            break;
        case WF_IR_OP_PTRTOINT:
        case WF_IR_OP_INTTOPTR:
            wf_interp_set_sh64(dst, wf_interp_sh64(&vals[inst->op0]));
            break;
        case WF_IR_OP_PTRADD:
            if (wf_interp_val_undef(st, &vals[inst->op0]) || wf_interp_val_undef(st, &vals[inst->op1]))
            {
                wf_interp_set_sh_all(st, dst);
            }
            break;
        default:
            break;
    }
}

static void wf_opt_interp_result_destroy(WfOptInterpResult* res)
{
    free(res->stdout_buf);
    free(res->stderr_buf);
    free(res->trace);
    memset(res, 0, sizeof(*res));
}

// A state for MOD's functions: its globals laid out from address FIRST on, which is a page's, and relocated, and empty stacks.
// The machine-operation interpreter (compiler/opt/x86_64/b2_interp.c, #5833) opens one too, so both runs start from the
// same addresses. They are BUSTER_WF_INTERP_VA_OBJ_BASE on, where nothing real can be, or those of memory that native code
// uses (src/tests/compiler/opt/b2_native.c, #6125).
static void wf_interp_open(WfInterpState* out_st, const WfOptModule* mod, uint64_t first, uint64_t max_steps, WfOptInterpResult* out_res)
{
    memset(out_res, 0, sizeof(*out_res));
    out_res->ok = true;
    out_res->stdout_buf = (char*)calloc(1u, BUSTER_WF_INTERP_OUT_CAP);
    out_res->stderr_buf = (char*)calloc(1u, BUSTER_WF_INTERP_OUT_CAP);
    out_res->trace = (WfOptTraceEvent*)calloc(BUSTER_WF_INTERP_TRACE_CAP, sizeof(WfOptTraceEvent));

    WfInterpState st;
    memset(&st, 0, sizeof(st));
    st.mod = mod;
    st.max_steps = max_steps == 0u ? UINT64_C(10000000) : max_steps;
    st.next_page_va = first;
    st.res = out_res;
    st.obj_cap = BUSTER_WF_INTERP_MAX_OBJS;
    st.sym_cap = mod->sym_count == 0u ? 1u : mod->sym_count;
    st.agg_cap = BUSTER_WF_INTERP_AGG_CAP;
    st.phi_tmp_cap = 1024u;

    st.objs = (WfInterpObj*)calloc(st.obj_cap, sizeof(WfInterpObj));
    st.sym_addr = (uint64_t*)calloc(st.sym_cap, sizeof(uint64_t));
    st.frames = (WfInterpFrame*)calloc(BUSTER_WF_INTERP_MAX_DEPTH, sizeof(WfInterpFrame));
    st.val_stack = (WfInterpVal*)calloc(BUSTER_WF_INTERP_VAL_STACK_CAP, sizeof(WfInterpVal));
    st.arg_stack = (WfInterpVal*)calloc(BUSTER_WF_INTERP_ARG_STACK_CAP, sizeof(WfInterpVal));
    st.agg_buf = (uint8_t*)calloc(1u, st.agg_cap);
    st.agg_sh = (uint8_t*)calloc(1u, st.agg_cap);
    st.phi_tmp = (WfInterpVal*)calloc(st.phi_tmp_cap, sizeof(WfInterpVal));

    if (out_res->stdout_buf == NULL || out_res->stderr_buf == NULL || out_res->trace == NULL ||
        st.objs == NULL || st.sym_addr == NULL || st.frames == NULL || st.val_stack == NULL ||
        st.arg_stack == NULL || st.agg_buf == NULL || st.agg_sh == NULL || st.phi_tmp == NULL)
    {
        wf_interp_fail(&st, WF_INTERP_ERR_OOM, "failed to allocate interpreter state");
    }
    else if (mod->globals_in_object)
    {
        wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "interpreter needs a standalone module");
    }

    // 1. Initialize global objects, extern FILE* globals (stdout/stderr/stdin), and function handles.
    for (uint32_t si = 0u; si < mod->sym_count && out_res->ok; si += 1u)
    {
        const WfOptSymbol* const s = &mod->syms[si];
        if (s->kind == WF_IR_SYM_FUNC_DEF)
        {
            st.sym_addr[si] = BUSTER_WF_INTERP_TAG_FN | (uint64_t)s->func_idx;
        }
        else if (s->kind == WF_IR_SYM_FUNC_EXTERN)
        {
            st.sym_addr[si] = BUSTER_WF_INTERP_TAG_EXTFN | (uint64_t)si;
        }
        else if (s->kind == WF_IR_SYM_GLOBAL_EXTERN)
        {
            const char* const gname = wf_opt_mod_sym_name(mod, si);
            uint64_t fhandle = 0u;
            if (strcmp(gname, "stdout") == 0)
            {
                fhandle = BUSTER_WF_INTERP_TAG_FILE | 1u;
            }
            else if (strcmp(gname, "stderr") == 0)
            {
                fhandle = BUSTER_WF_INTERP_TAG_FILE | 2u;
            }
            else if (strcmp(gname, "stdin") == 0)
            {
                fhandle = BUSTER_WF_INTERP_TAG_FILE | 3u;
            }
            if (fhandle != 0u)
            {
                const uint64_t addr = wf_interp_alloc_obj(&st, 8u, WF_IOBJ_GLOBAL, true, false, false);
                if (out_res->ok)
                {
                    WfInterpObj* const o = wf_interp_find_obj_by_page(&st, addr);
                    memcpy(o->data + (size_t)(o->base - o->page_base), &fhandle, 8u);
                    st.sym_addr[si] = addr;
                }
            }
        }
        else if (s->kind == WF_IR_SYM_GLOBAL_DATA || s->kind == WF_IR_SYM_GLOBAL_RODATA || s->kind == WF_IR_SYM_GLOBAL_BSS)
        {
            const bool ro = (s->kind == WF_IR_SYM_GLOBAL_RODATA);
            const bool pg_end = (s->flags & BUSTER_WF_IR_SYM_PAGE_END_GUARD) != 0u;
            const uint64_t addr = wf_interp_alloc_obj(&st, s->data_size, WF_IOBJ_GLOBAL, ro, pg_end, false);
            if (out_res->ok)
            {
                st.sym_addr[si] = addr;
                if (s->data_off != UINT32_MAX && s->data_size != 0u && s->data_off + s->data_size <= mod->data_used)
                {
                    WfInterpObj* const o = wf_interp_find_obj_by_page(&st, addr);
                    memcpy(o->data + (size_t)(o->base - o->page_base), mod->data_pool + s->data_off, s->data_size);
                }
            }
        }
    }

    // Apply global pointer relocations (e.g. `int (*fprintfptr)(...) = &fprintf;` in 00189.c!).
    for (uint32_t si = 0u; si < mod->sym_count && out_res->ok; si += 1u)
    {
        const WfOptSymbol* const s = &mod->syms[si];
        if (s->reloc_count != 0u && st.sym_addr[si] != 0u)
        {
            WfInterpObj* const o = wf_interp_find_obj_by_page(&st, st.sym_addr[si]);
            for (uint32_t r = 0u; r < s->reloc_count && o != NULL; r += 1u)
            {
                const WfOptGlobalReloc* const gr = &mod->relocs[s->reloc_off + r];
                const bool label = gr->target_sym == BUSTER_WF_IR_SYM_NONE;
                const uint32_t target = label ? wf_ir_aux_lo((uint64_t)gr->addend) : gr->target_sym;
                if (target < mod->sym_count && (uint64_t)gr->byte_off + 8u <= o->size)
                {
                    const uint64_t val = label ? BUSTER_WF_INTERP_TAG_BLOCK | ((uint64_t)mod->syms[target].func_idx << 24) |
                                                     wf_ir_aux_hi((uint64_t)gr->addend)
                                               : st.sym_addr[target] + (uint64_t)gr->addend;
                    memcpy(o->data + (size_t)(o->base - o->page_base) + gr->byte_off, &val, 8u);
                }
            }
        }
    }

    *out_st = st;
}

// Runs function symbol ESYM to its return, its exit() or an error. A state whose last call returned takes another one,
// which finds memory as the last one left it.
static void wf_interp_call(WfInterpState* stp, uint32_t esym, const WfInterpVal* entry_args, uint32_t entry_argc)
{
    WfInterpState st = *stp;
    const WfOptModule* const mod = st.mod;
    WfOptInterpResult* const out_res = st.res;
    st.steps = 0u;

    // 2. Locate entry function and push frame 0.
    if (out_res->ok)
    {
        if (esym >= mod->sym_count || mod->syms[esym].kind != WF_IR_SYM_FUNC_DEF)
        {
            wf_interp_fail(&st, WF_INTERP_ERR_NO_ENTRY, "entry function not found in module");
        }
        else
        {
            (void)wf_interp_push_frame(&st, mod->syms[esym].func_idx, entry_args, entry_argc, BUSTER_WF_IR_VAL_NONE);
        }
    }

    // 3. Main iterative execution loop!
    while (out_res->ok && !out_res->exited && st.depth != 0u)
    {
        if (st.steps >= st.max_steps)
        {
            wf_interp_fail(&st, WF_INTERP_ERR_STEP_LIMIT, "interpreter step limit exceeded");
            break;
        }
        st.steps += 1u;

        WfInterpFrame* const fr = &st.frames[st.depth - 1u];
        const WfOptFunc* const fn = &mod->funcs[fr->func_idx];
        const uint32_t iid = fr->pc;
        const WfOptInst* const inst = &fn->insts[iid];
        const WfOptInstAux* const aux = &fn->aux[iid];
        WfInterpVal* const vals = st.val_stack + fr->val_base;
        WfInterpVal* const dst = &vals[iid];
        const enum WfOptIrOp op = (enum WfOptIrOp)inst->op;
        const uint8_t ty = inst->ty;
        bool advance_pc = true;

        if ((uint8_t)op >= (uint8_t)WF_IR_OP_COUNT)
        {
            wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "unhandled opcode in interpreter");
        }
        // Exhaustive over WfOptIrOp: no default, so -Wswitch fails the build if a generated opcode lacks a case.
        switch (op)
        {
            case WF_IR_OP_INVALID:
            case WF_IR_OP_SSA_READ:
            case WF_IR_OP_COUNT:
                wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "invalid or unfinalized opcode in interpreter");
                break;
            case WF_IR_OP_PHI2:
            case WF_IR_OP_PHI:
                wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "phi must be transferred on the CFG edge");
                break;
            case WF_IR_OP_NOP:
                break;
            case WF_IR_OP_PARAM:
            {
                const uint32_t pidx = wf_ir_aux_lo(aux->imm_u64);
                if (pidx < fr->arg_count)
                {
                    *dst = st.arg_stack[fr->arg_base + pidx];
                    dst->ty = ty;
                }
                else
                {
                    // A parameter the call did not pass has no value (#5568).
                    memset(dst, 0, sizeof(*dst));
                    dst->ty = ty;
                    wf_interp_set_sh_all(&st, dst);
                }
                break;
            }
            case WF_IR_OP_ICONST:
                memset(dst, 0, sizeof(*dst));
                dst->ty = ty;
                dst->v.u64 = wf_interp_mask_u64(ty, aux->imm_u64);
                break;
            case WF_IR_OP_FCONST:
                memset(dst, 0, sizeof(*dst));
                dst->ty = ty;
                if (ty == WF_IR_TY_F32)
                {
                    const uint32_t bits = (uint32_t)aux->imm_u64;
                    memcpy(&dst->v.f32, &bits, 4u);
                }
                else if (ty == WF_IR_TY_F64)
                {
                    memcpy(&dst->v.f64, &aux->imm_u64, 8u);
                }
                else
                {
                    wf_interp_constant(&fn->const_pool[wf_ir_aux_lo(aux->imm_u64)], wf_ir_fconst_pieces(ty, aux->imm_u64), wf_ir_type_bytes(ty), dst->v.bytes);
                }
                break;
            case WF_IR_OP_SYMADDR:
                memset(dst, 0, sizeof(*dst));
                dst->ty = WF_IR_TY_PTR;
                dst->v.u64 = st.sym_addr[wf_ir_aux_lo(aux->imm_u64)];
                break;
            case WF_IR_OP_BLOCKADDR:
                memset(dst, 0, sizeof(*dst));
                dst->ty = WF_IR_TY_PTR;
                dst->v.u64 = BUSTER_WF_INTERP_TAG_BLOCK | ((uint64_t)fr->func_idx << 24) | (uint64_t)wf_ir_aux_lo(aux->imm_u64);
                break;
            case WF_IR_OP_ALLOCA:
            {
                uint32_t sz = wf_ir_aux_lo(aux->imm_u64);
                bool alloc_ok = true;
                if (inst->op0 != BUSTER_WF_IR_VAL_NONE)
                {
                    const WfInterpVal* const sv = &vals[inst->op0];
                    if (wf_interp_val_undef(&st, sv))
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_UNDEF_USE, "dynamic alloca size is undef");
                        alloc_ok = false;
                    }
                    else if (sv->ty != WF_IR_TY_I64)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "dynamic alloca size must be i64");
                        alloc_ok = false;
                    }
                    else if (sv->v.u64 > BUSTER_WF_INTERP_MAX_DYN_ALLOCA)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_OOM, "dynamic alloca size exceeds 16 MiB interpreter limit");
                        alloc_ok = false;
                    }
                    else
                    {
                        sz = (uint32_t)sv->v.u64;
                    }
                }
                if (alloc_ok)
                {
                    const bool pg_end = wf_ir_meta_hi(aux->meta) != 0u;
                    memset(dst, 0, sizeof(*dst));
                    dst->ty = WF_IR_TY_PTR;
                    dst->v.u64 = wf_interp_alloc_obj(&st, sz, WF_IOBJ_STACK, false, pg_end, true);
                }
                break;
            }
            case WF_IR_OP_UNDEF:
                memset(dst, 0, sizeof(*dst));
                dst->ty = ty;
                wf_interp_set_sh_all(&st, dst);
                break;
            case WF_IR_OP_ADD:
            case WF_IR_OP_SUB:
            case WF_IR_OP_MUL:
            case WF_IR_OP_SDIV:
            case WF_IR_OP_UDIV:
            case WF_IR_OP_SREM:
            case WF_IR_OP_UREM:
            case WF_IR_OP_AND:
            case WF_IR_OP_OR:
            case WF_IR_OP_XOR:
            case WF_IR_OP_SHL:
            case WF_IR_OP_LSHR:
            case WF_IR_OP_ASHR:
            {
                const WfInterpVal* const a = &vals[inst->op0];
                const WfInterpVal* const b = &vals[inst->op1];
                // #5568: an undefined operand makes the result undefined (wf_interp_shadow_result) rather than
                // tripping a flag check on whatever bits it holds; an undefined divisor and a defined shift count
                // not below the width are refused, as C leaves both undefined.
                const bool a_undef = wf_interp_val_undef(&st, a);
                const bool b_undef = wf_interp_val_undef(&st, b);
                const bool ab_defined = !a_undef && !b_undef;
                const bool chk_nsw = (inst->flags & BUSTER_WF_IR_F_NSW) != 0u && ab_defined;
                const bool chk_nuw = (inst->flags & BUSTER_WF_IR_F_NUW) != 0u && ab_defined;
                const bool chk_exact = (inst->flags & BUSTER_WF_IR_F_EXACT) != 0u && ab_defined;
                const bool is_div = op == WF_IR_OP_SDIV || op == WF_IR_OP_UDIV || op == WF_IR_OP_SREM || op == WF_IR_OP_UREM;
                const bool is_shift = op == WF_IR_OP_SHL || op == WF_IR_OP_LSHR || op == WF_IR_OP_ASHR;
                const bool count_defined = is_shift && !b_undef;
                const uint32_t width = ty == WF_IR_TY_I128 ? 128u : wf_ir_type_bits(ty);
                const bool count_too_big = ty == WF_IR_TY_I128 ? (wf_interp_to_u128(b) >= 128u)
                                                               : (wf_interp_mask_u64(ty, b->v.u64) >= width);
                if (is_div && b_undef)
                {
                    wf_interp_refuse_undef(&st, "division/remainder divisor");
                }
                else if (count_defined && count_too_big)
                {
                    char smsg[96];
                    (void)snprintf(smsg, sizeof(smsg), "shift count not below the operand width (%u)", (unsigned)width);
                    wf_interp_fail(&st, WF_INTERP_ERR_SHIFT_COUNT, smsg);
                }
                else if (ty == WF_IR_TY_I128)
                {
                    const __uint128_t ua = wf_interp_to_u128(a);
                    const __uint128_t ub = wf_interp_to_u128(b);
                    const __int128_t sa = (__int128_t)ua;
                    const __int128_t sb = (__int128_t)ub;
                    const unsigned sh128 = (unsigned)(ub & 127u);
                    __uint128_t r = 0u;
                    if (op == WF_IR_OP_ADD)
                    {
                        __int128_t sr = 0;
                        __uint128_t ur = 0u;
                        if (chk_nsw && __builtin_add_overflow(sa, sb, &sr))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NSW_OVERFLOW, "i128 add.nsw signed overflow");
                        }
                        if (chk_nuw && __builtin_add_overflow(ua, ub, &ur))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NUW_OVERFLOW, "i128 add.nuw unsigned overflow");
                        }
                        r = ua + ub;
                    }
                    else if (op == WF_IR_OP_SUB)
                    {
                        __int128_t sr = 0;
                        if (chk_nsw && __builtin_sub_overflow(sa, sb, &sr))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NSW_OVERFLOW, "i128 sub.nsw signed overflow");
                        }
                        if (chk_nuw && ua < ub)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NUW_OVERFLOW, "i128 sub.nuw unsigned underflow");
                        }
                        r = ua - ub;
                    }
                    else if (op == WF_IR_OP_MUL)
                    {
                        __int128_t sr = 0;
                        __uint128_t ur = 0u;
                        if (chk_nsw && __builtin_mul_overflow(sa, sb, &sr))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NSW_OVERFLOW, "i128 mul.nsw signed overflow");
                        }
                        if (chk_nuw && __builtin_mul_overflow(ua, ub, &ur))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NUW_OVERFLOW, "i128 mul.nuw unsigned overflow");
                        }
                        r = ua * ub;
                    }
                    else if (op == WF_IR_OP_AND)
                    {
                        r = ua & ub;
                    }
                    else if (op == WF_IR_OP_OR)
                    {
                        r = ua | ub;
                    }
                    else if (op == WF_IR_OP_XOR)
                    {
                        r = ua ^ ub;
                    }
                    else if (op == WF_IR_OP_SHL)
                    {
                        r = ua << sh128;
                        if (chk_nsw && (ub >= 128u || (((__int128_t)r) >> sh128) != sa))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NSW_OVERFLOW, "i128 shl.nsw signed overflow");
                        }
                        if (chk_nuw && (ub >= 128u || (r >> sh128) != ua))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NUW_OVERFLOW, "i128 shl.nuw unsigned overflow");
                        }
                    }
                    else if (op == WF_IR_OP_LSHR)
                    {
                        if (chk_exact && (ub >= 128u || (sh128 != 0u && (ua & (((__uint128_t)1u << sh128) - 1u)) != 0u)))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_EXACT_LOSS, "i128 lshr.exact discarded nonzero bit");
                        }
                        r = ua >> sh128;
                    }
                    else if (op == WF_IR_OP_ASHR)
                    {
                        if (chk_exact && (ub >= 128u || (sh128 != 0u && (ua & (((__uint128_t)1u << sh128) - 1u)) != 0u)))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_EXACT_LOSS, "i128 ashr.exact discarded nonzero bit");
                        }
                        r = (__uint128_t)(sa >> sh128);
                    }
                    else if (ub == 0u)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_DIV_ZERO, "128-bit division/remainder by zero");
                    }
                    else if (op == WF_IR_OP_UDIV)
                    {
                        if (chk_exact && (ua % ub) != 0u)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_EXACT_LOSS, "i128 udiv.exact non-zero remainder");
                        }
                        r = ua / ub;
                    }
                    else if (op == WF_IR_OP_UREM)
                    {
                        r = ua % ub;
                    }
                    else
                    {
                        const __uint128_t smin128 = (__uint128_t)1u << 127;
                        if (ua == smin128 && sb == -1)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_SIGNED_OVERFLOW, "signed i128 MIN / -1 overflow");
                        }
                        else
                        {
                            if (op == WF_IR_OP_SDIV && chk_exact && (sa % sb) != 0)
                            {
                                wf_interp_fail(&st, WF_INTERP_ERR_EXACT_LOSS, "i128 sdiv.exact non-zero remainder");
                            }
                            r = (__uint128_t)(op == WF_IR_OP_SDIV ? (sa / sb) : (sa % sb));
                        }
                    }
                    wf_interp_from_u128(dst, r);
                }
                else
                {
                    const uint64_t ua = wf_interp_mask_u64(ty, a->v.u64);
                    const uint64_t ub = wf_interp_mask_u64(ty, b->v.u64);
                    const int64_t sa = wf_interp_sext_i64(ty, ua);
                    const int64_t sb = wf_interp_sext_i64(ty, ub);
                    const uint32_t bits = wf_ir_type_bits(ty);
                    const uint64_t umax = bits == 64u ? UINT64_MAX : ((UINT64_C(1) << bits) - 1u);
                    const int64_t smin = bits == 64u ? INT64_MIN : (-(INT64_C(1) << (bits - 1u)));
                    const int64_t smax = bits == 64u ? INT64_MAX : ((INT64_C(1) << (bits - 1u)) - 1);
                    const uint32_t sh = (uint32_t)(ub & (bits > 0u ? (bits - 1u) : 63u));
                    uint64_t r = 0u;
                    if (op == WF_IR_OP_ADD)
                    {
                        if (chk_nsw)
                        {
                            const __int128_t ssum = (__int128_t)sa + (__int128_t)sb;
                            if (ssum < (__int128_t)smin || ssum > (__int128_t)smax)
                            {
                                wf_interp_fail(&st, WF_INTERP_ERR_NSW_OVERFLOW, "add.nsw signed overflow");
                            }
                        }
                        if (chk_nuw && ((__uint128_t)ua + (__uint128_t)ub) > (__uint128_t)umax)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NUW_OVERFLOW, "add.nuw unsigned overflow");
                        }
                        r = ua + ub;
                    }
                    else if (op == WF_IR_OP_SUB)
                    {
                        if (chk_nsw)
                        {
                            const __int128_t sdiff = (__int128_t)sa - (__int128_t)sb;
                            if (sdiff < (__int128_t)smin || sdiff > (__int128_t)smax)
                            {
                                wf_interp_fail(&st, WF_INTERP_ERR_NSW_OVERFLOW, "sub.nsw signed overflow");
                            }
                        }
                        if (chk_nuw && ua < ub)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NUW_OVERFLOW, "sub.nuw unsigned underflow");
                        }
                        r = ua - ub;
                    }
                    else if (op == WF_IR_OP_MUL)
                    {
                        if (chk_nsw)
                        {
                            const __int128_t sprod = (__int128_t)sa * (__int128_t)sb;
                            if (sprod < (__int128_t)smin || sprod > (__int128_t)smax)
                            {
                                wf_interp_fail(&st, WF_INTERP_ERR_NSW_OVERFLOW, "mul.nsw signed overflow");
                            }
                        }
                        if (chk_nuw && ((__uint128_t)ua * (__uint128_t)ub) > (__uint128_t)umax)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NUW_OVERFLOW, "mul.nuw unsigned overflow");
                        }
                        r = ua * ub;
                    }
                    else if (op == WF_IR_OP_AND)
                    {
                        r = ua & ub;
                    }
                    else if (op == WF_IR_OP_OR)
                    {
                        r = ua | ub;
                    }
                    else if (op == WF_IR_OP_XOR)
                    {
                        r = ua ^ ub;
                    }
                    else if (op == WF_IR_OP_SHL)
                    {
                        r = wf_interp_mask_u64(ty, ua << sh);
                        if (chk_nsw && (ub >= bits || (wf_interp_sext_i64(ty, r) >> sh) != sa))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NSW_OVERFLOW, "shl.nsw signed overflow");
                        }
                        if (chk_nuw && (ub >= bits || (r >> sh) != ua))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NUW_OVERFLOW, "shl.nuw unsigned overflow");
                        }
                    }
                    else if (op == WF_IR_OP_LSHR)
                    {
                        if (chk_exact && (ub >= bits || (sh != 0u && (ua & ((UINT64_C(1) << sh) - 1u)) != 0u)))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_EXACT_LOSS, "lshr.exact discarded nonzero bit");
                        }
                        r = ua >> sh;
                    }
                    else if (op == WF_IR_OP_ASHR)
                    {
                        if (chk_exact && (ub >= bits || (sh != 0u && (ua & ((UINT64_C(1) << sh) - 1u)) != 0u)))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_EXACT_LOSS, "ashr.exact discarded nonzero bit");
                        }
                        r = (uint64_t)(sa >> sh);
                    }
                    else if (ub == 0u)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_DIV_ZERO, "integer division/remainder by zero");
                    }
                    else if (op == WF_IR_OP_UDIV)
                    {
                        if (chk_exact && (ua % ub) != 0u)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_EXACT_LOSS, "udiv.exact non-zero remainder");
                        }
                        r = ua / ub;
                    }
                    else if (op == WF_IR_OP_UREM)
                    {
                        r = ua % ub;
                    }
                    else
                    {
                        if (sa == smin && sb == -1)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_SIGNED_OVERFLOW, "signed INT_MIN / -1 overflow");
                        }
                        else
                        {
                            if (op == WF_IR_OP_SDIV && chk_exact && (sa % sb) != 0)
                            {
                                wf_interp_fail(&st, WF_INTERP_ERR_EXACT_LOSS, "sdiv.exact non-zero remainder");
                            }
                            r = (uint64_t)(op == WF_IR_OP_SDIV ? (sa / sb) : (sa % sb));
                        }
                    }
                    memset(dst, 0, sizeof(*dst));
                    dst->ty = ty;
                    dst->v.u64 = wf_interp_mask_u64(ty, r);
                }
                if (!ab_defined && st.res->ok)
                {
                    wf_interp_shadow_binop(dst, op, ty, a, b);
                }
                break;
            }
            case WF_IR_OP_SMULH:
            case WF_IR_OP_UMULH:
            {
                const WfInterpVal* const a = &vals[inst->op0];
                const WfInterpVal* const b = &vals[inst->op1];
                const __uint128_t product = op == WF_IR_OP_SMULH ? (__uint128_t)((__int128_t)(int64_t)a->v.u64 * (int64_t)b->v.u64)
                                                                 : (__uint128_t)a->v.u64 * b->v.u64;
                const bool undef = wf_interp_val_undef(&st, a) || wf_interp_val_undef(&st, b);
                memset(dst, 0, sizeof(*dst));
                dst->ty = ty;
                dst->v.u64 = (uint64_t)(product >> 64);
                if (undef)
                {
                    wf_interp_shadow_binop(dst, op, ty, a, b);
                }
                break;
            }
            case WF_IR_OP_NEG:
            case WF_IR_OP_NOT:
            {
                const WfInterpVal* const a = &vals[inst->op0];
                const bool chk_nsw = (inst->flags & BUSTER_WF_IR_F_NSW) != 0u;
                const bool chk_nuw = (inst->flags & BUSTER_WF_IR_F_NUW) != 0u;
                if (ty == WF_IR_TY_I128)
                {
                    const __uint128_t ua = wf_interp_to_u128(a);
                    if (op == WF_IR_OP_NEG)
                    {
                        if (chk_nsw && ua == ((__uint128_t)1u << 127))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NSW_OVERFLOW, "i128 neg.nsw signed overflow");
                        }
                        if (chk_nuw && ua != 0u)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NUW_OVERFLOW, "i128 neg.nuw unsigned overflow");
                        }
                    }
                    wf_interp_from_u128(dst, op == WF_IR_OP_NEG ? (0u - ua) : ~ua);
                }
                else
                {
                    const uint64_t ua = wf_interp_mask_u64(ty, a->v.u64);
                    const uint32_t bits = wf_ir_type_bits(ty);
                    const int64_t smin = bits == 64u ? INT64_MIN : (-(INT64_C(1) << (bits - 1u)));
                    if (op == WF_IR_OP_NEG)
                    {
                        if (chk_nsw && wf_interp_sext_i64(ty, ua) == smin)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NSW_OVERFLOW, "neg.nsw signed overflow");
                        }
                        if (chk_nuw && ua != 0u)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_NUW_OVERFLOW, "neg.nuw unsigned overflow");
                        }
                    }
                    memset(dst, 0, sizeof(*dst));
                    dst->ty = ty;
                    dst->v.u64 = wf_interp_mask_u64(ty, op == WF_IR_OP_NEG ? (0u - ua) : ~ua);
                }
                break;
            }
            case WF_IR_OP_X86_UN:
            case WF_IR_OP_X86_BIN:
            {
                const bool two = op == WF_IR_OP_X86_BIN;
                const uint64_t a = wf_interp_mask_u64(vals[inst->op0].ty, vals[inst->op0].v.u64);
                const uint64_t b = two ? wf_interp_mask_u64(ty, vals[inst->op1].v.u64) : 0u;
                bool defined = false;
                memset(dst, 0, sizeof(*dst));
                dst->ty = ty;
                dst->v.u64 = wf_interp_x86(wf_ir_aux_lo(aux->imm_u64), wf_ir_type_bits(ty), a, b, &defined);
                if (!defined || wf_interp_val_undef(&st, &vals[inst->op0]) || (two && wf_interp_val_undef(&st, &vals[inst->op1])))
                {
                    wf_interp_set_sh_all(&st, dst);
                }
                break;
            }
            case WF_IR_OP_X86_NUL:
            {
                bool defined = false;
                memset(dst, 0, sizeof(*dst));
                dst->ty = ty;
                dst->v.u64 = wf_interp_x86(wf_ir_aux_lo(aux->imm_u64), 64u, 0u, 0u, &defined);
                break;
            }
            case WF_IR_OP_VEC_UN:
            case WF_IR_OP_VEC_BIN:
            case WF_IR_OP_VEC_CMP:
            case WF_IR_OP_VEC_TER:
            {
                const uint32_t operands[3] = { inst->op0, inst->op1, inst->op2 };
                uint8_t in[6][64] = { 0 };
                uint8_t out[2][64];
                uint32_t n = 0u;
                bool ok = wf_interp_val_to_bytes(&st, &vals[inst->op0], in[0], in[1], &n);
                const uint32_t from = n;
                const uint32_t nops = op == WF_IR_OP_VEC_UN ? 1u : op == WF_IR_OP_VEC_BIN ? 2u : 3u;
                for (uint32_t k = 1u; k < nops && ok; k += 1u)
                {
                    ok = wf_interp_val_to_bytes(&st, &vals[operands[k]], in[2u * k], in[2u * k + 1u], &n);
                }
                wf_interp_vec_bytes(wf_ir_aux_lo(aux->imm_u64), from, wf_ir_type_bytes(ty), in, out);
                WfInterpVal made;
                memset(&made, 0, sizeof(made));
                made.ty = ty;
                if (!ok || !wf_interp_bytes_to_val(&st, ty, out[0], out[1], wf_ir_type_bytes(ty), &made))
                {
                    wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "a vector operation on other types");
                }
                *dst = made;
                break;
            }
            case WF_IR_OP_VEC_LOAD:
            case WF_IR_OP_VEC_STORE:
            case WF_IR_OP_VEC_GATHER:
            case WF_IR_OP_VEC_SCATTER:
            {
                const bool scatters = op == WF_IR_OP_VEC_SCATTER;
                const bool loads = op == WF_IR_OP_VEC_LOAD || op == WF_IR_OP_VEC_GATHER;
                const uint32_t mask = scatters ? wf_ir_scatter_mask(fn, iid) : op == WF_IR_OP_VEC_LOAD ? inst->op1 : inst->op2;
                WfInterpVecAccess x;
                uint32_t n = 0u;
                memset(&x, 0, sizeof(x));
                bool ok = wf_interp_val_to_bytes(&st, &vals[inst->op0], (uint8_t*)&x.at[0], (uint8_t*)&x.at[1], &n) &&
                          wf_interp_val_to_bytes(&st, &vals[mask], (uint8_t*)&x.mask[0], (uint8_t*)&x.mask[1], &n);
                if (scatters || op == WF_IR_OP_VEC_GATHER)
                {
                    ok = ok && wf_interp_val_to_bytes(&st, &vals[inst->op1], x.index[0], x.index[1], &x.index_bytes);
                }
                x.data_bytes = wf_ir_type_bytes(ty);
                if (!loads)
                {
                    ok = ok && wf_interp_val_to_bytes(&st, &vals[scatters ? inst->op2 : inst->op1], x.data[0], x.data[1], &x.data_bytes);
                }
                if (ok)
                {
                    wf_interp_vec_access(&st, wf_ir_aux_lo(aux->imm_u64), &x);
                    ok = !loads || wf_interp_bytes_to_val(&st, ty, x.data[0], x.data[1], x.data_bytes, dst);
                }
                if (!ok)
                {
                    wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "a vector access on other types");
                }
                break;
            }
            case WF_IR_OP_VEC_MASK:
                break; // the scatter below it reads its operand
            case WF_IR_OP_X86_SYS:
                if (wf_ir_vec_what(wf_ir_aux_lo(aux->imm_u64)) <= WF_X86_LAST_FIXED)
                {
                    if (wf_interp_require_defined(&st, &vals[inst->op0], "an instruction's operands' address"))
                    {
                        wf_interp_x86_sys(&st, wf_ir_aux_lo(aux->imm_u64), vals[inst->op0].v.u64);
                    }
                }
                break;
            case WF_IR_OP_I128_MAKE:
                memset(dst, 0, sizeof(*dst));
                dst->ty = WF_IR_TY_I128;
                dst->v.u128[0] = vals[inst->op0].v.u64;
                dst->v.u128[1] = vals[inst->op1].v.u64;
                break;
            case WF_IR_OP_I128_LO:
            case WF_IR_OP_I128_HI:
                memset(dst, 0, sizeof(*dst));
                dst->ty = WF_IR_TY_I64;
                dst->v.u64 = op == WF_IR_OP_I128_LO ? vals[inst->op0].v.u128[0] : vals[inst->op0].v.u128[1];
                break;
            case WF_IR_OP_FADD:
            case WF_IR_OP_FSUB:
            case WF_IR_OP_FMUL:
            case WF_IR_OP_FDIV:
            case WF_IR_OP_FNEG:
            case WF_IR_OP_FMA:
            {
                const WfInterpVal* const a = &vals[inst->op0];
                memset(dst, 0, sizeof(*dst));
                dst->ty = ty;
                if (ty == WF_IR_TY_F32)
                {
                    const float fa = a->v.f32;
                    const float fb = op == WF_IR_OP_FNEG ? 0.0f : vals[inst->op1].v.f32;
                    if (op == WF_IR_OP_FADD)
                    {
                        dst->v.f32 = fa + fb;
                    }
                    else if (op == WF_IR_OP_FSUB)
                    {
                        dst->v.f32 = fa - fb;
                    }
                    else if (op == WF_IR_OP_FMUL)
                    {
                        dst->v.f32 = fa * fb;
                    }
                    else if (op == WF_IR_OP_FDIV)
                    {
                        dst->v.f32 = fa / fb;
                    }
                    else if (op == WF_IR_OP_FNEG)
                    {
                        dst->v.f32 = -fa;
                    }
                    else
                    {
                        dst->v.f32 = fmaf(fa, fb, vals[inst->op2].v.f32);
                    }
                }
                else if (ty == WF_IR_TY_F64)
                {
                    const double fa = a->v.f64;
                    const double fb = op == WF_IR_OP_FNEG ? 0.0 : vals[inst->op1].v.f64;
                    if (op == WF_IR_OP_FADD)
                    {
                        dst->v.f64 = fa + fb;
                    }
                    else if (op == WF_IR_OP_FSUB)
                    {
                        dst->v.f64 = fa - fb;
                    }
                    else if (op == WF_IR_OP_FMUL)
                    {
                        dst->v.f64 = fa * fb;
                    }
                    else if (op == WF_IR_OP_FDIV)
                    {
                        dst->v.f64 = fa / fb;
                    }
                    else if (op == WF_IR_OP_FNEG)
                    {
                        dst->v.f64 = -fa;
                    }
                    else
                    {
                        dst->v.f64 = fma(fa, fb, vals[inst->op2].v.f64);
                    }
                }
                else
                {
                    const WfF80 fa = a->v.f80;
                    const WfF80 fb = op == WF_IR_OP_FNEG ? fa : vals[inst->op1].v.f80;
                    WfReal value = { .f80 = fa };
                    if (op == WF_IR_OP_FADD)
                    {
                        value.f80 = wf_interp_x87(WF_REAL_ADD, fa, fb);
                    }
                    else if (op == WF_IR_OP_FSUB)
                    {
                        value.f80 = wf_interp_x87(WF_REAL_SUB, fa, fb);
                    }
                    else if (op == WF_IR_OP_FMUL)
                    {
                        value.f80 = wf_interp_x87(WF_REAL_MUL, fa, fb);
                    }
                    else if (op == WF_IR_OP_FDIV)
                    {
                        value.f80 = wf_interp_x87(WF_REAL_DIV, fa, fb);
                    }
                    else if (op == WF_IR_OP_FNEG)
                    {
                        value = wf_real_negate(WF_REAL_F80, value);
                    }
                    else
                    {
                        value.f80 = wf_interp_fmal(fa, fb, vals[inst->op2].v.f80);
                    }
                    wf_interp_set_real(dst, ty, value);
                }
                break;
            }
            case WF_IR_OP_ICMP:
            {
                const WfInterpVal* const a = &vals[inst->op0];
                const WfInterpVal* const b = &vals[inst->op1];
                const uint32_t pred = wf_ir_aux_lo(aux->imm_u64);
                bool r = false;
                if (a->ty == WF_IR_TY_I128)
                {
                    const __uint128_t ua = wf_interp_to_u128(a);
                    const __uint128_t ub = wf_interp_to_u128(b);
                    const __int128_t sa = (__int128_t)ua;
                    const __int128_t sb = (__int128_t)ub;
                    switch (pred)
                    {
                        case WF_IR_ICMP_EQ: r = ua == ub; break;
                        case WF_IR_ICMP_NE: r = ua != ub; break;
                        case WF_IR_ICMP_SLT: r = sa < sb; break;
                        case WF_IR_ICMP_SLE: r = sa <= sb; break;
                        case WF_IR_ICMP_SGT: r = sa > sb; break;
                        case WF_IR_ICMP_SGE: r = sa >= sb; break;
                        case WF_IR_ICMP_ULT: r = ua < ub; break;
                        case WF_IR_ICMP_ULE: r = ua <= ub; break;
                        case WF_IR_ICMP_UGT: r = ua > ub; break;
                        case WF_IR_ICMP_UGE: r = ua >= ub; break;
                        default: break;
                    }
                }
                else
                {
                    const uint64_t ua = wf_interp_mask_u64(a->ty, a->v.u64);
                    const uint64_t ub = wf_interp_mask_u64(b->ty, b->v.u64);
                    const int64_t sa = wf_interp_sext_i64(a->ty, ua);
                    const int64_t sb = wf_interp_sext_i64(b->ty, ub);
                    switch (pred)
                    {
                        case WF_IR_ICMP_EQ: r = ua == ub; break;
                        case WF_IR_ICMP_NE: r = ua != ub; break;
                        case WF_IR_ICMP_SLT: r = sa < sb; break;
                        case WF_IR_ICMP_SLE: r = sa <= sb; break;
                        case WF_IR_ICMP_SGT: r = sa > sb; break;
                        case WF_IR_ICMP_SGE: r = sa >= sb; break;
                        case WF_IR_ICMP_ULT: r = ua < ub; break;
                        case WF_IR_ICMP_ULE: r = ua <= ub; break;
                        case WF_IR_ICMP_UGT: r = ua > ub; break;
                        case WF_IR_ICMP_UGE: r = ua >= ub; break;
                        default: break;
                    }
                }
                memset(dst, 0, sizeof(*dst));
                dst->ty = WF_IR_TY_I1;
                dst->v.u64 = r ? 1u : 0u;
                break;
            }
            case WF_IR_OP_FCMP:
            {
                const WfInterpVal* const a = &vals[inst->op0];
                const WfInterpVal* const b = &vals[inst->op1];
                const uint32_t pred = wf_ir_aux_lo(aux->imm_u64);
                const bool r = wf_interp_fcmp(pred, wf_interp_real_format(a->ty), wf_interp_real(a), wf_interp_real(b));
                memset(dst, 0, sizeof(*dst));
                dst->ty = WF_IR_TY_I1;
                dst->v.u64 = r ? 1u : 0u;
                break;
            }
            case WF_IR_OP_SELECT:
                *dst = (vals[inst->op0].v.u64 & 1u) != 0u ? vals[inst->op1] : vals[inst->op2];
                dst->ty = ty;
                break;
            case WF_IR_OP_TRUNC:
            case WF_IR_OP_ZEXT:
            case WF_IR_OP_SEXT:
            {
                const WfInterpVal* const a = &vals[inst->op0];
                if (ty == WF_IR_TY_I128)
                {
                    if (op == WF_IR_OP_SEXT)
                    {
                        wf_interp_from_u128(dst, (__uint128_t)(__int128_t)wf_interp_sext_i64(a->ty, a->v.u64));
                    }
                    else
                    {
                        wf_interp_from_u128(dst, (__uint128_t)wf_interp_mask_u64(a->ty, a->v.u64));
                    }
                }
                else if (a->ty == WF_IR_TY_I128)
                {
                    memset(dst, 0, sizeof(*dst));
                    dst->ty = ty;
                    dst->v.u64 = wf_interp_mask_u64(ty, a->v.u128[0]);
                }
                else
                {
                    memset(dst, 0, sizeof(*dst));
                    dst->ty = ty;
                    if (op == WF_IR_OP_SEXT)
                    {
                        dst->v.u64 = wf_interp_mask_u64(ty, (uint64_t)wf_interp_sext_i64(a->ty, a->v.u64));
                    }
                    else
                    {
                        dst->v.u64 = wf_interp_mask_u64(ty, wf_interp_mask_u64(a->ty, a->v.u64));
                    }
                }
                break;
            }
            case WF_IR_OP_FPTRUNC:
            case WF_IR_OP_FPEXT:
            {
                const WfInterpVal* const a = &vals[inst->op0];
                wf_interp_set_real(dst, ty, wf_real_convert(wf_interp_real_format(a->ty), wf_interp_real_format(ty), wf_interp_real(a)));
                break;
            }
            case WF_IR_OP_SITOFP:
            case WF_IR_OP_UITOFP:
            {
                const WfInterpVal* const a = &vals[inst->op0];
                __int128_t value;
                if (a->ty == WF_IR_TY_I128)
                {
                    value = (__int128_t)wf_interp_to_u128(a);
                }
                else
                {
                    value = op == WF_IR_OP_SITOFP ? (__int128_t)wf_interp_sext_i64(a->ty, a->v.u64)
                                                  : (__int128_t)wf_interp_mask_u64(a->ty, a->v.u64);
                }
                wf_interp_set_real(dst, ty, wf_real_from_int(wf_interp_real_format(ty), value, op == WF_IR_OP_UITOFP));
                break;
            }
            case WF_IR_OP_FPTOSI:
            case WF_IR_OP_FPTOUI:
            {
                // C leaves a value undefined that the integer doesn't hold. Here it is what x86-64's instructions give for
                // 64 bits, the least one.
                const WfInterpVal* const a = &vals[inst->op0];
                const uint32_t bits = ty == WF_IR_TY_I128 ? 128u : 64u;
                __int128_t value = 0;
                if (!wf_real_to_int(wf_interp_real_format(a->ty), wf_interp_real(a), bits, op == WF_IR_OP_FPTOUI, &value))
                {
                    value = (__int128_t)((__uint128_t)1u << (bits - 1u));
                }
                if (ty == WF_IR_TY_I128)
                {
                    wf_interp_from_u128(dst, (__uint128_t)value);
                }
                else
                {
                    memset(dst, 0, sizeof(*dst));
                    dst->ty = ty;
                    dst->v.u64 = wf_interp_mask_u64(ty, (uint64_t)value);
                }
                break;
            }
            case WF_IR_OP_PTRTOINT:
            case WF_IR_OP_INTTOPTR:
                memset(dst, 0, sizeof(*dst));
                dst->ty = ty;
                dst->v.u64 = wf_interp_mask_u64(ty, vals[inst->op0].v.u64);
                break;
            case WF_IR_OP_BITCAST:
            {
                if (vals[inst->op0].ty == ty)
                {
                    *dst = vals[inst->op0];
                }
                else
                {
                    uint8_t raw[64];
                    uint8_t rsh[64];
                    uint32_t n = 0u;
                    if (wf_interp_val_to_bytes(&st, &vals[inst->op0], raw, rsh, &n))
                    {
                        (void)wf_interp_bytes_to_val(&st, ty, raw, rsh, n, dst);
                    }
                }
                break;
            }
            case WF_IR_OP_PTRADD:
                memset(dst, 0, sizeof(*dst));
                dst->ty = WF_IR_TY_PTR;
                dst->v.u64 = vals[inst->op0].v.u64 + (uint64_t)wf_interp_sext_i64(vals[inst->op1].ty, vals[inst->op1].v.u64);
                break;
            case WF_IR_OP_LOAD:
            case WF_IR_OP_ATOMIC_LOAD:
            {
                const uint64_t addr = vals[inst->op0].v.u64;
                const uint32_t nb = wf_ir_type_bytes(ty);
                uint8_t raw[64];
                uint8_t rsh[64];
                if (wf_interp_require_defined(&st, &vals[inst->op0], "load address") &&
                    wf_interp_mem_read_sh(&st, addr, raw, rsh, nb) && wf_interp_bytes_to_val(&st, ty, raw, rsh, nb, dst))
                {
                    if (op == WF_IR_OP_ATOMIC_LOAD)
                    {
                        wf_interp_trace_push(&st, WF_TRACE_ATOMIC_LOAD, wf_ir_get_mo(inst->flags),
                                             (uint16_t)nb, 0u, addr, dst->v.u64, 0u);
                    }
                    else if ((inst->flags & BUSTER_WF_IR_F_VOLATILE) != 0u)
                    {
                        wf_interp_trace_push(&st, WF_TRACE_VOLATILE_LOAD, 0u, (uint16_t)nb, 0u, addr, dst->v.u64, 0u);
                    }
                }
                break;
            }
            case WF_IR_OP_STORE:
            case WF_IR_OP_ATOMIC_STORE:
            {
                const uint64_t addr = vals[inst->op0].v.u64;
                uint8_t raw[64];
                uint8_t rsh[64];
                uint32_t nb = 0u;
                if (wf_interp_require_defined(&st, &vals[inst->op0], "store address") &&
                    wf_interp_val_to_bytes(&st, &vals[inst->op1], raw, rsh, &nb) &&
                    wf_interp_mem_write_sh(&st, addr, raw, rsh, nb))
                {
                    if (op == WF_IR_OP_ATOMIC_STORE)
                    {
                        wf_interp_trace_push(&st, WF_TRACE_ATOMIC_STORE, wf_ir_get_mo(inst->flags),
                                             (uint16_t)nb, 0u, addr, vals[inst->op1].v.u64, 0u);
                    }
                    else if ((inst->flags & BUSTER_WF_IR_F_VOLATILE) != 0u)
                    {
                        wf_interp_trace_push(&st, WF_TRACE_VOLATILE_STORE, 0u, (uint16_t)nb, 0u,
                                             addr, vals[inst->op1].v.u64, 0u);
                    }
                }
                break;
            }
            case WF_IR_OP_MEMCPY:
            case WF_IR_OP_MEMMOVE:
            {
                const uint32_t n = (uint32_t)vals[inst->op2].v.u64;
                if (wf_interp_require_defined(&st, &vals[inst->op0], "memcpy destination") &&
                    wf_interp_require_defined(&st, &vals[inst->op1], "memcpy source") &&
                    wf_interp_require_defined(&st, &vals[inst->op2], "memcpy length"))
                {
                    uint8_t* const tmp = n != 0u ? (uint8_t*)malloc((size_t)n * 2u) : NULL;
                    if (n != 0u && tmp == NULL)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_OOM, "memcpy ir op temp alloc failed");
                    }
                    else
                    {
                        (void)(wf_interp_mem_read_sh(&st, vals[inst->op1].v.u64, tmp, tmp + n, n) &&
                               wf_interp_mem_write_sh(&st, vals[inst->op0].v.u64, tmp, tmp + n, n));
                        free(tmp);
                    }
                }
                break;
            }
            case WF_IR_OP_MEMSET:
            {
                const uint32_t n = (uint32_t)vals[inst->op2].v.u64;
                const uint8_t b = (uint8_t)(vals[inst->op1].v.u64 & 0xFFu);
                const uint8_t bsh = (uint8_t)(wf_interp_sh64(&vals[inst->op1]) & 0xFFu);
                if (wf_interp_require_defined(&st, &vals[inst->op0], "memset destination") &&
                    wf_interp_require_defined(&st, &vals[inst->op2], "memset length"))
                {
                    uint8_t* const tmp = n != 0u ? (uint8_t*)malloc((size_t)n * 2u) : NULL;
                    if (n != 0u && tmp == NULL)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_OOM, "memset ir op temp alloc failed");
                    }
                    else
                    {
                        if (n != 0u)
                        {
                            memset(tmp, (int)b, (size_t)n);
                            memset(tmp + n, (int)bsh, (size_t)n);
                            (void)wf_interp_mem_write_sh(&st, vals[inst->op0].v.u64, tmp, tmp + n, n);
                        }
                        free(tmp);
                    }
                }
                break;
            }
            case WF_IR_OP_AGG_LOAD:
            {
                const uint32_t sz = wf_ir_aux_lo(aux->imm_u64);
                uint8_t* const tmp = (uint8_t*)malloc((size_t)sz * 2u + 1u);
                if (tmp == NULL)
                {
                    wf_interp_fail(&st, WF_INTERP_ERR_OOM, "agg.load temp alloc failed");
                }
                else
                {
                    if (wf_interp_require_defined(&st, &vals[inst->op0], "agg.load address") &&
                        wf_interp_mem_read_sh(&st, vals[inst->op0].v.u64, tmp, tmp + sz, sz))
                    {
                        if (!wf_interp_bytes_to_val(&st, WF_IR_TY_AGG, tmp, tmp + sz, sz, dst))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_OOM, "agg buffer exhausted");
                        }
                    }
                    free(tmp);
                }
                break;
            }
            case WF_IR_OP_AGG_STORE:
            {
                const uint32_t sz = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t have = vals[inst->op1].ty == WF_IR_TY_AGG ? vals[inst->op1].agg_size : 64u;
                uint8_t* const tmp = (uint8_t*)malloc(((size_t)(have > sz ? have : sz)) * 2u + 1u);
                if (tmp == NULL)
                {
                    wf_interp_fail(&st, WF_INTERP_ERR_OOM, "agg.store temp alloc failed");
                }
                else
                {
                    const uint32_t cap = have > sz ? have : sz;
                    uint32_t got = 0u;
                    if (wf_interp_require_defined(&st, &vals[inst->op0], "agg.store address"))
                    {
                        if (wf_interp_val_to_bytes(&st, &vals[inst->op1], tmp, tmp + cap, &got) && got == sz)
                        {
                            (void)wf_interp_mem_write_sh(&st, vals[inst->op0].v.u64, tmp, tmp + cap, sz);
                        }
                        else
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "agg.store size mismatch");
                        }
                    }
                    free(tmp);
                }
                break;
            }
            case WF_IR_OP_AGG_GET:
            {
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t nb = wf_ir_type_bytes(ty);
                const uint32_t have = vals[inst->op0].ty == WF_IR_TY_AGG ? vals[inst->op0].agg_size : 0u;
                uint8_t* const tmp = (uint8_t*)malloc((size_t)have * 2u + 1u);
                if (tmp == NULL)
                {
                    wf_interp_fail(&st, WF_INTERP_ERR_OOM, "agg.get temp alloc failed");
                }
                else
                {
                    uint32_t got = 0u;
                    uint8_t out_b[64];
                    uint8_t out_sh[64];
                    memset(out_b, 0, sizeof(out_b));
                    memset(out_sh, 0xFF, sizeof(out_sh));
                    if (nb == 0u || nb > 64u || !wf_interp_val_to_bytes(&st, &vals[inst->op0], tmp, tmp + have, &got) || off >= got)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "agg.get bounds or aggregate error");
                    }
                    else
                    {
                        const uint32_t copy = off + nb <= got ? nb : got - off;
                        memcpy(out_b, tmp + off, copy);
                        memcpy(out_sh, tmp + have + off, copy);
                        if (!wf_interp_bytes_to_val(&st, ty, out_b, out_sh, nb, dst))
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "agg.get type conversion failed");
                        }
                    }
                    free(tmp);
                }
                break;
            }
            case WF_IR_OP_AGG_MAKE:
            case WF_IR_OP_AGG_MAKE2:
            {
                const uint32_t sz = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t off0 = op == WF_IR_OP_AGG_MAKE ? wf_ir_aux_hi(aux->imm_u64) : 0u;
                uint8_t out_b[64];
                uint8_t out_sh[64];
                uint8_t p_b[64];
                uint8_t p_sh[64];
                memset(out_b, 0, sizeof(out_b));
                memset(out_sh, 0xFF, sizeof(out_sh));
                uint32_t got0 = 0u;
                bool make_ok = sz >= 1u && sz <= 64u && off0 < sz &&
                               wf_interp_val_to_bytes(&st, &vals[inst->op0], p_b, p_sh, &got0) && got0 >= 1u && got0 <= 64u;
                if (make_ok)
                {
                    const uint32_t lim0 = op == WF_IR_OP_AGG_MAKE2 ? 8u : sz - off0;
                    const uint32_t c0 = got0 <= lim0 ? got0 : lim0;
                    memcpy(out_b + off0, p_b, c0);
                    memcpy(out_sh + off0, p_sh, c0);
                }
                if (make_ok && op == WF_IR_OP_AGG_MAKE2)
                {
                    uint32_t got1 = 0u;
                    make_ok = sz > 8u && sz <= 16u &&
                              wf_interp_val_to_bytes(&st, &vals[inst->op1], p_b, p_sh, &got1) && got1 >= 1u && got1 <= 8u;
                    if (make_ok)
                    {
                        const uint32_t lim1 = sz - 8u;
                        const uint32_t c1 = got1 <= lim1 ? got1 : lim1;
                        memcpy(out_b + 8u, p_b, c1);
                        memcpy(out_sh + 8u, p_sh, c1);
                    }
                }
                if (!make_ok || !wf_interp_bytes_to_val(&st, WF_IR_TY_AGG, out_b, out_sh, sz, dst))
                {
                    wf_interp_fail(&st, WF_INTERP_ERR_INVALID_IR, "agg.make invalid size or operand");
                }
                break;
            }
            case WF_IR_OP_ATOMIC_RMW:
            {
                const uint64_t addr = vals[inst->op0].v.u64;
                const uint32_t nb = wf_ir_type_bytes(ty);
                const uint32_t sub = wf_ir_aux_lo(aux->imm_u64);
                uint8_t raw[8];
                uint8_t rsh[8];
                if (wf_interp_require_defined(&st, &vals[inst->op0], "atomicrmw address") &&
                    wf_interp_mem_read_sh(&st, addr, raw, rsh, nb))
                {
                    uint64_t old_v = 0u;
                    uint64_t old_sh = 0u;
                    memcpy(&old_v, raw, nb);
                    memcpy(&old_sh, rsh, nb);
                    old_v = wf_interp_mask_u64(ty, old_v);
                    old_sh = wf_interp_mask_u64(ty, old_sh);
                    const uint64_t arg_sh = wf_interp_sh64(&vals[inst->op1]);
                    const uint64_t new_sh = sub == WF_IR_RMW_XCHG ? arg_sh : ((old_sh | arg_sh) != 0u ? UINT64_MAX : 0u);
                    uint8_t nsh[8];
                    memcpy(nsh, &new_sh, 8u);
                    const uint64_t arg_v = wf_interp_mask_u64(ty, vals[inst->op1].v.u64);
                    uint64_t new_v = old_v;
                    switch (sub)
                    {
                        case WF_IR_RMW_XCHG: new_v = arg_v; break;
                        case WF_IR_RMW_ADD: new_v = old_v + arg_v; break;
                        case WF_IR_RMW_SUB: new_v = old_v - arg_v; break;
                        case WF_IR_RMW_AND: new_v = old_v & arg_v; break;
                        case WF_IR_RMW_OR: new_v = old_v | arg_v; break;
                        case WF_IR_RMW_XOR: new_v = old_v ^ arg_v; break;
                        case WF_IR_RMW_NAND: new_v = ~(old_v & arg_v); break;
                        default: break;
                    }
                    new_v = wf_interp_mask_u64(ty, new_v);
                    memcpy(raw, &new_v, nb);
                    if (wf_interp_mem_write_sh(&st, addr, raw, nsh, nb))
                    {
                        memset(dst, 0, sizeof(*dst));
                        dst->ty = ty;
                        dst->v.u64 = old_v;
                        wf_interp_set_sh64(dst, old_sh);
                        wf_interp_trace_push(&st, WF_TRACE_ATOMIC_RMW, wf_ir_get_mo(inst->flags),
                                             (uint16_t)sub, 0u, addr, old_v, new_v);
                    }
                }
                break;
            }
            case WF_IR_OP_ATOMIC_CAS:
            {
                const uint64_t addr = vals[inst->op0].v.u64;
                const uint32_t nb = wf_ir_type_bytes(ty);
                uint8_t raw[8];
                // The comparison decides whether memory changes: an undefined bit in it is refused (#5568).
                if (wf_interp_require_defined(&st, &vals[inst->op0], "cmpxchg address") &&
                    wf_interp_require_defined(&st, &vals[inst->op1], "cmpxchg expected value") &&
                    wf_interp_mem_read(&st, addr, raw, nb))
                {
                    uint64_t old_v = 0u;
                    memcpy(&old_v, raw, nb);
                    old_v = wf_interp_mask_u64(ty, old_v);
                    const uint64_t exp_v = wf_interp_mask_u64(ty, vals[inst->op1].v.u64);
                    const uint64_t des_v = wf_interp_mask_u64(ty, vals[inst->op2].v.u64);
                    if (old_v == exp_v)
                    {
                        uint8_t dsh[8];
                        const uint64_t des_sh = wf_interp_sh64(&vals[inst->op2]);
                        memcpy(dsh, &des_sh, 8u);
                        memcpy(raw, &des_v, nb);
                        (void)wf_interp_mem_write_sh(&st, addr, raw, dsh, nb);
                    }
                    memset(dst, 0, sizeof(*dst));
                    dst->ty = ty;
                    dst->v.u64 = old_v;
                    wf_interp_trace_push(&st, WF_TRACE_ATOMIC_CAS, wf_ir_get_mo(inst->flags),
                                         (uint16_t)(old_v == exp_v ? 1u : 0u), 0u, addr, old_v, des_v);
                }
                break;
            }
            case WF_IR_OP_FENCE:
                wf_interp_trace_push(&st, WF_TRACE_FENCE, wf_ir_get_mo(inst->flags), 0u, 0u, 0u, 0u, 0u);
                break;
            case WF_IR_OP_LOAD_ALIGNED_PAGE:
            {
                // T3 mapped 4 KiB page + suppressed-lane semantics (#4969 / #5524)!
                const uint64_t addr = vals[inst->op0].v.u64;
                const uint64_t mask = vals[inst->op1].v.u64;
                const WfInterpVal* const pass = &vals[inst->op2];
                const uint32_t blk_b = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t elem_b = wf_ir_aux_hi(aux->imm_u64);
                if (wf_interp_require_defined(&st, &vals[inst->op0], "load.aligned_page address") &&
                    wf_interp_require_defined(&st, &vals[inst->op1], "load.aligned_page lane mask"))
                {
                    if (addr == 0u)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_NULL_DEREF, "load.aligned_page null address");
                    }
                    else if ((addr & (uint64_t)(blk_b - 1u)) != 0u)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_UNALIGNED, "load.aligned_page address is not block-aligned");
                    }
                    else
                    {
                        WfInterpObj* const o = wf_interp_find_obj_by_page(&st, addr);
                        if (o == NULL || addr + (uint64_t)blk_b > o->page_base + (uint64_t)o->mapped_bytes)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_GUARD_PAGE,
                                           "load.aligned_page crossed into unmapped 4 KiB guard page");
                        }
                        else if (o->freed != 0u)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_UAF, "load.aligned_page on freed object");
                        }
                        else
                        {
                            memset(dst, 0, sizeof(*dst));
                            dst->ty = ty;
                            memcpy(dst->v.bytes, pass->v.bytes, blk_b);
                            memcpy(dst->sh, pass->sh, blk_b);
                            const uint32_t lanes = blk_b / elem_b;
                            for (uint32_t l = 0u; l < lanes; l += 1u)
                            {
                                const bool active = ((mask >> l) & 1u) != 0u;
                                if (active)
                                {
                                    const uint64_t la = addr + (uint64_t)l * (uint64_t)elem_b;
                                    if (la < o->base || la + (uint64_t)elem_b > o->base + (uint64_t)o->size)
                                    {
                                        wf_interp_fail(&st, WF_INTERP_ERR_OOB,
                                                       "load.aligned_page active (unmasked) lane reads out of object bounds");
                                        break;
                                    }
                                    memcpy(dst->v.bytes + l * elem_b, o->data + (size_t)(la - o->page_base), elem_b);
                                    if (o->sh != NULL)
                                    {
                                        memcpy(dst->sh + l * elem_b, o->sh + (size_t)(la - o->page_base), elem_b);
                                    }
                                    else
                                    {
                                        memset(dst->sh + l * elem_b, 0, elem_b);
                                    }
                                }
                                // Suppressed lane (mask bit == 0): same-page bytes past object end are safe & discarded!
                            }
                        }
                    }
                }
                break;
            }
            case WF_IR_OP_VBROADCAST:
            {
                uint8_t raw[64];
                uint8_t rsh[64];
                uint32_t eb = 0u;
                const uint32_t vb = wf_ir_type_bytes(ty);
                memset(dst, 0, sizeof(*dst));
                dst->ty = ty;
                if (wf_interp_val_to_bytes(&st, &vals[inst->op0], raw, rsh, &eb) && eb != 0u)
                {
                    for (uint32_t off = 0u; off + eb <= vb; off += eb)
                    {
                        memcpy(dst->v.bytes + off, raw, eb);
                        memcpy(dst->sh + off, rsh, eb);
                    }
                }
                break;
            }
            case WF_IR_OP_VEXTRACT_LANE:
            {
                const uint32_t lane = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t elem = wf_ir_aux_hi(aux->imm_u64);
                (void)wf_interp_bytes_to_val(&st, ty, vals[inst->op0].v.bytes + lane * elem, vals[inst->op0].sh + lane * elem,
                                             elem, dst);
                break;
            }
            case WF_IR_OP_VINSERT_LANE:
            {
                const uint32_t lane = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t elem = wf_ir_aux_hi(aux->imm_u64);
                uint8_t raw[64];
                uint8_t rsh[64];
                uint32_t got = 0u;
                *dst = vals[inst->op0];
                if (wf_interp_val_to_bytes(&st, &vals[inst->op1], raw, rsh, &got) && got == elem)
                {
                    memcpy(dst->v.bytes + lane * elem, raw, elem);
                    memcpy(dst->sh + lane * elem, rsh, elem);
                }
                break;
            }
            case WF_IR_OP_SYSCALL:
            {
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                uint64_t words[BUSTER_WF_IR_SYSCALL_ARGS] = { 0u };
                bool given = cnt != 0u && cnt <= BUSTER_WF_IR_SYSCALL_ARGS;
                for (uint32_t k = 0u; k < cnt && given; k += 1u)
                {
                    given = wf_interp_require_defined(&st, &vals[fn->call_args[off + k]], "a system call's argument");
                    words[k] = vals[fn->call_args[off + k]].v.u64;
                }
                memset(dst, 0, sizeof(*dst));
                dst->ty = ty;
                dst->v.u64 = given ? wf_interp_syscall(&st, words, cnt) : 0u;
                break;
            }
            case WF_IR_OP_CALL:
            case WF_IR_OP_CALL_IND:
            {
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                WfInterpVal cargs[BUSTER_WF_IR_MAX_ARGS];
                if (cnt > BUSTER_WF_IR_MAX_ARGS)
                {
                    wf_interp_fail(&st, WF_INTERP_ERR_OOM, "call has too many arguments");
                    break;
                }
                for (uint32_t k = 0u; k < cnt; k += 1u)
                {
                    cargs[k] = vals[fn->call_args[off + k]];
                }
                uint64_t target_addr = 0u;
                if (op == WF_IR_OP_CALL_IND)
                {
                    target_addr = vals[inst->op0].v.u64;
                }
                else
                {
                    target_addr = st.sym_addr[aux->alias_id];
                }
                const uint64_t tag = target_addr & BUSTER_WF_INTERP_TAG_MASK;
                if (op == WF_IR_OP_CALL_IND && wf_interp_val_undef(&st, &vals[inst->op0]))
                {
                    wf_interp_refuse_undef(&st, "indirect call target");
                }
                else if (tag == BUSTER_WF_INTERP_TAG_FN)
                {
                    const uint32_t callee_fi = (uint32_t)(target_addr & 0xFFFFFFFFu);
                    bool call_ok = true;
                    if (callee_fi >= mod->func_count)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_BAD_FN_PTR, "invalid callee function index");
                        call_ok = false;
                    }
                    else if (op == WF_IR_OP_CALL_IND)
                    {
                        const WfOptFunc* const callee = &mod->funcs[callee_fi];
                        call_ok = wf_interp_check_call_sig(&st, callee->ret_ty, callee->param_off, callee->param_count,
                                                           (callee->flags & BUSTER_WF_IR_FN_VARIADIC) != 0u,
                                                           cargs, cnt, ty);
                    }
                    if (call_ok)
                    {
                        fr->pc += 1u;
                        advance_pc = false;
                        (void)wf_interp_push_frame(&st, callee_fi, cargs, cnt, ty == WF_IR_TY_VOID ? BUSTER_WF_IR_VAL_NONE : iid);
                    }
                }
                else if (tag == BUSTER_WF_INTERP_TAG_EXTFN)
                {
                    const uint32_t ext_sym = (uint32_t)(target_addr & 0xFFFFFFFFu);
                    bool call_ok = true;
                    if (op == WF_IR_OP_CALL_IND)
                    {
                        if (ext_sym >= mod->sym_count)
                        {
                            wf_interp_fail(&st, WF_INTERP_ERR_BAD_FN_PTR, "invalid callee external symbol index");
                            call_ok = false;
                        }
                        else
                        {
                            const WfOptSymbol* const es = &mod->syms[ext_sym];
                            if (wf_verify_sym_has_signature(es))
                            {
                                call_ok = wf_interp_check_call_sig(&st, es->ret_ty, es->param_off, es->param_count,
                                                                   es->is_variadic != 0u, cargs, cnt, ty);
                            }
                        }
                    }
                    WfInterpVal eret;
                    if (call_ok && wf_interp_call_extern(&st, ext_sym, ty, cargs, cnt, &eret) && ty != WF_IR_TY_VOID)
                    {
                        *dst = eret;
                    }
                }
                else
                {
                    wf_interp_fail(&st, WF_INTERP_ERR_BAD_FN_PTR, "call through invalid/null function pointer");
                }
                break;
            }
            case WF_IR_OP_INLINE_ASM:
                if (wf_ir_aux_lo(aux->imm_u64) == WF_X86_HLT)
                {
                    wf_interp_fail(&st, WF_INTERP_ERR_ABORT, "executed hlt");
                }
                break;
            case WF_IR_OP_VA_START:
            {
                WfInterpVaState vs;
                vs.magic = BUSTER_WF_INTERP_VA_MAGIC;
                vs.frame_idx = st.depth - 1u;
                vs.next_arg = fn->param_count;
                vs.active = 1u;
                if (wf_interp_require_defined(&st, &vals[inst->op0], "va_start va_list address"))
                {
                    (void)wf_interp_mem_write(&st, vals[inst->op0].v.u64, (const uint8_t*)&vs, (uint32_t)sizeof(vs));
                }
                break;
            }
            case WF_IR_OP_VA_COPY:
            {
                WfInterpVaState vs;
                if (wf_interp_require_defined(&st, &vals[inst->op0], "va_copy destination") &&
                    wf_interp_require_defined(&st, &vals[inst->op1], "va_copy source") &&
                    wf_interp_mem_read(&st, vals[inst->op1].v.u64, (uint8_t*)&vs, (uint32_t)sizeof(vs)))
                {
                    (void)wf_interp_mem_write(&st, vals[inst->op0].v.u64, (const uint8_t*)&vs, (uint32_t)sizeof(vs));
                }
                break;
            }
            case WF_IR_OP_VA_END:
            {
                WfInterpVaState vs;
                if (wf_interp_require_defined(&st, &vals[inst->op0], "va_end va_list address") &&
                    wf_interp_mem_read(&st, vals[inst->op0].v.u64, (uint8_t*)&vs, (uint32_t)sizeof(vs)))
                {
                    vs.active = 0u;
                    (void)wf_interp_mem_write(&st, vals[inst->op0].v.u64, (const uint8_t*)&vs, (uint32_t)sizeof(vs));
                }
                break;
            }
            case WF_IR_OP_VA_ARG:
            {
                WfInterpVaState vs;
                if (wf_interp_require_defined(&st, &vals[inst->op0], "va_arg va_list address") &&
                    wf_interp_mem_read(&st, vals[inst->op0].v.u64, (uint8_t*)&vs, (uint32_t)sizeof(vs)))
                {
                    if (vs.magic != BUSTER_WF_INTERP_VA_MAGIC || vs.active == 0u || vs.frame_idx >= st.depth ||
                        vs.next_arg >= st.frames[vs.frame_idx].arg_count)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_BAD_VA, "va_arg on inactive or exhausted va_list");
                    }
                    else
                    {
                        *dst = st.arg_stack[st.frames[vs.frame_idx].arg_base + vs.next_arg];
                        dst->ty = ty;
                        vs.next_arg += 1u;
                        (void)wf_interp_mem_write(&st, vals[inst->op0].v.u64, (const uint8_t*)&vs, (uint32_t)sizeof(vs));
                    }
                }
                break;
            }
            case WF_IR_OP_BR:
                advance_pc = false;
                (void)wf_interp_edge_transfer(&st, fr, fn, wf_ir_aux_lo(aux->imm_u64), wf_ir_aux_hi(aux->imm_u64));
                break;
            case WF_IR_OP_COND_BR:
            {
                advance_pc = false;
                const bool taken = (vals[inst->op0].v.u64 & 1u) != 0u;
                const uint32_t tbb = taken ? inst->op1 : inst->op2;
                const uint32_t ord = taken ? wf_ir_aux_lo(aux->imm_u64) : wf_ir_aux_hi(aux->imm_u64);
                if (wf_interp_require_defined(&st, &vals[inst->op0], "cond_br condition"))
                {
                    (void)wf_interp_edge_transfer(&st, fr, fn, tbb, ord);
                }
                break;
            }
            case WF_IR_OP_BR_TABLE:
            {
                advance_pc = false;
                // An unsigned index's cases are unsigned numbers and a signed one's are signed: the index's bits decide.
                const uint8_t idx_ty = vals[inst->op0].ty;
                const uint64_t idx = wf_interp_mask_u64(idx_ty, vals[inst->op0].v.u64);
                const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                uint32_t tbb = inst->op1;
                uint32_t ord = inst->op2;
                for (uint32_t k = 0u; k < cnt; k += 1u)
                {
                    if (wf_interp_mask_u64(idx_ty, (uint64_t)fn->switch_cases[off + k].value) == idx)
                    {
                        tbb = fn->switch_cases[off + k].target_bb;
                        ord = fn->switch_cases[off + k].edge_ord;
                        break;
                    }
                }
                if (wf_interp_require_defined(&st, &vals[inst->op0], "br_table index"))
                {
                    (void)wf_interp_edge_transfer(&st, fr, fn, tbb, ord);
                }
                break;
            }
            case WF_IR_OP_INDIRECT_BR:
            {
                advance_pc = false;
                const uint64_t baddr = vals[inst->op0].v.u64;
                if (wf_interp_val_undef(&st, &vals[inst->op0]))
                {
                    wf_interp_refuse_undef(&st, "indirect_br target");
                }
                else if ((baddr & BUSTER_WF_INTERP_TAG_MASK) != BUSTER_WF_INTERP_TAG_BLOCK ||
                    (uint32_t)((baddr >> 24) & 0xFFFFFFu) != fr->func_idx)
                {
                    wf_interp_fail(&st, WF_INTERP_ERR_BAD_BLOCKADDR, "indirect_br with invalid or foreign blockaddr");
                }
                else
                {
                    const uint32_t tbb = (uint32_t)(baddr & 0xFFFFFFu);
                    const uint32_t off = wf_ir_aux_lo(aux->imm_u64);
                    const uint32_t cnt = wf_ir_aux_hi(aux->imm_u64);
                    uint32_t ord = UINT32_MAX;
                    for (uint32_t k = 0u; k < cnt; k += 1u)
                    {
                        if (fn->ind_targets[off + k].target_bb == tbb)
                        {
                            ord = fn->ind_targets[off + k].edge_ord;
                            break;
                        }
                    }
                    if (ord == UINT32_MAX)
                    {
                        wf_interp_fail(&st, WF_INTERP_ERR_BAD_BLOCKADDR, "indirect_br target not in target list");
                    }
                    else
                    {
                        (void)wf_interp_edge_transfer(&st, fr, fn, tbb, ord);
                    }
                }
                break;
            }
            case WF_IR_OP_RET:
            {
                advance_pc = false;
                WfInterpVal rval;
                memset(&rval, 0, sizeof(rval));
                if (inst->op0 != BUSTER_WF_IR_VAL_NONE)
                {
                    rval = vals[inst->op0];
                    if (rval.ty == WF_IR_TY_AGG && (fn->aux[inst - fn->insts].meta >> BUSTER_WF_IR_ABI_SHIFT) == WF_IR_ABI_X87)
                    {
                        wf_interp_undefine_padding(rval.sh);
                    }
                }
                // The entry function's result is what the oracle compares: it must be defined (#5568).
                if (st.depth == 1u && wf_interp_val_undef(&st, &rval))
                {
                    wf_interp_refuse_undef(&st, "entry function return value");
                    break;
                }
                const uint32_t ret_dest = fr->ret_dest_inst;
                wf_interp_pop_frame(&st);
                if (st.depth == 0u)
                {
                    wf_interp_set_result(out_res, &rval);
                }
                else if (ret_dest != BUSTER_WF_IR_VAL_NONE)
                {
                    WfInterpFrame* const caller = &st.frames[st.depth - 1u];
                    st.val_stack[caller->val_base + ret_dest] = rval;
                }
                break;
            }
            case WF_IR_OP_UNREACHABLE:
                wf_interp_fail(&st, WF_INTERP_ERR_UNREACHABLE, "executed unreachable instruction");
                break;
        }

        if (out_res->ok)
        {
            wf_interp_shadow_result(&st, inst, vals, dst);
        }
        if (advance_pc && out_res->ok && !out_res->exited)
        {
            fr->pc += 1u;
        }
    }

    out_res->steps = st.steps;
    *stp = st;
}

// Frees the state, not its result.
static void wf_interp_close(WfInterpState* st)
{
    if (st->objs != NULL)
    {
        for (uint32_t i = 0u; i < st->obj_count; i += 1u)
        {
            free(st->objs[i].data);
            free(st->objs[i].sh);
        }
    }
    for (uint32_t i = 0u; i < BUSTER_WF_INTERP_MAX_VFILES; i += 1u)
    {
        free(st->vfiles[i].data);
    }
    free(st->objs);
    free(st->sym_addr);
    free(st->frames);
    free(st->val_stack);
    free(st->arg_stack);
    free(st->agg_buf);
    free(st->agg_sh);
    free(st->phi_tmp);
    memset(st, 0, sizeof(*st));
}

static bool wf_opt_interp_run(const WfOptModule* mod, const char* entry_name, const WfInterpVal* entry_args,
                              uint32_t entry_argc, uint64_t max_steps, WfOptInterpResult* out_res)
{
    WfInterpState st;
    wf_interp_open(&st, mod, BUSTER_WF_INTERP_VA_OBJ_BASE, max_steps, out_res);
    wf_interp_call(&st, wf_opt_mod_find_sym(mod, entry_name, (uint32_t)strlen(entry_name)), entry_args, entry_argc);
    wf_interp_close(&st);
    return out_res->ok;
}
