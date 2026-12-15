// Wavefront v3 Milestone M1 standalone lowering-core prototypes & 9700X kernel harness (#4961).
// Zero engine file changes: reads WFR1 binary traces recorded by `buster-wf --record`,
// prototypes B3 (+ optional B3-refcount), 64-wide AVX-512 B3b, 3-way C1 bake-off (C1-Q, C1-T4, C1-V),
// C2 (reverse inherit), and C3 (forward select with L1-resident factored T_type + T_form tables),
// verifies exact cross-kernel equivalence and ground-truth WFR1 order/types/forms,
// and measures each pass with non-multiplexed Linux perf_event_open (<= 4 HW events/pass).
//
// Build (Zen 5):
//   clang -O3 -march=znver5 -fno-strict-aliasing -Wall -Wextra -Werror \
//         -Isrc -DWFK_PAD_BYTES=0 tools/wavefront/wf_kernels.c -o wf_kernels
//
// Usage:
//   ./wf_kernels [--verify-only|--bench-only] [--reps N] [--json out.json] <trace.wfr> [...]

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <immintrin.h>
#include <linux/perf_event.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define BUSTER_WF_ENABLE_TRACE 0
#include "../../src/buster/compiler/c_wavefront_base.h"

#ifndef WFK_PAD_BYTES
#define WFK_PAD_BYTES 0
#endif

#ifndef BUSTER_WF_STR
#define BUSTER_WF_STR_I(x) #x
#define BUSTER_WF_STR(x) BUSTER_WF_STR_I(x)
#endif

#if WFK_PAD_BYTES > 0
__asm__(
    ".section .text.wfk_pad,\"ax\",@progbits\n"
    ".globl wfk_text_pad\n"
    "wfk_text_pad:\n"
    ".space " BUSTER_WF_STR(WFK_PAD_BYTES) ", 0x90\n"
    ".previous\n"
);
#endif

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define WFK_HAS_ASAN 1
#else
#define WFK_HAS_ASAN 0
#endif
#elif defined(__SANITIZE_ADDRESS__)
#define WFK_HAS_ASAN 1
#else
#define WFK_HAS_ASAN 0
#endif

#if WFK_HAS_ASAN
#define WFK_COLD_MOST __attribute__((noinline, cold))
#define WFK_COLD_ALL __attribute__((noinline, cold))
#else
#define WFK_COLD_MOST __attribute__((noinline, cold, preserve_most))
#define WFK_COLD_ALL __attribute__((noinline, cold, preserve_all))
#endif

// Minimal barrier CMOVs used ONLY where Clang's SimplifyCFG/CGP would otherwise emit a branch.
static inline __attribute__((always_inline)) uint32_t wfk_cmov32_hard(uint32_t cond, uint32_t if_true, uint32_t if_false)
{
    uint32_t out = if_false;
    __asm__("testl %[c], %[c]\n\tcmovnzl %[t], %[r]" : [r] "+r"(out) : [c] "r"(cond), [t] "r"(if_true) : "cc");
    return out;
}

static inline __attribute__((always_inline)) uint64_t wfk_cmov64_hard(uint32_t cond, uint64_t if_true, uint64_t if_false)
{
    uint64_t out = if_false;
    __asm__("testl %[c], %[c]\n\tcmovnzq %[t], %[r]" : [r] "+r"(out) : [c] "r"(cond), [t] "r"(if_true) : "cc");
    return out;
}

// ============================================================================
// 1. Core M1 Data Types (8-byte WfkRec, 8-byte WfkVal64, Packed Tree/C2/C3)
// ============================================================================

typedef enum WfkOp
{
    WFK_OP_NOP = 0,
    WFK_OP_IDENT = 1,
    WFK_OP_INT = 2,
    WFK_OP_INT64 = 3,
    WFK_OP_FLOAT = 4,
    WFK_OP_STR = 5,
    WFK_OP_SIZEOF_C = 6,
    WFK_OP_ADD = 7,
    WFK_OP_SUB = 8,
    WFK_OP_MUL = 9,
    WFK_OP_DIV = 10,
    WFK_OP_MOD = 11,
    WFK_OP_SHL = 12,
    WFK_OP_SHR = 13,
    WFK_OP_BAND = 14,
    WFK_OP_BOR = 15,
    WFK_OP_BXOR = 16,
    WFK_OP_EQ = 17,
    WFK_OP_NE = 18,
    WFK_OP_LT = 19,
    WFK_OP_LE = 20,
    WFK_OP_GT = 21,
    WFK_OP_GE = 22,
    WFK_OP_LAND = 23,
    WFK_OP_LOR = 24,
    WFK_OP_COMMA = 25,
    WFK_OP_TERN = 26,
    WFK_OP_INDEX = 27,
    WFK_OP_ASSIGN = 28,
    WFK_OP_ADD_ASSIGN = 29,
    WFK_OP_SUB_ASSIGN = 30,
    WFK_OP_MUL_ASSIGN = 31,
    WFK_OP_DIV_ASSIGN = 32,
    WFK_OP_MOD_ASSIGN = 33,
    WFK_OP_AND_ASSIGN = 34,
    WFK_OP_OR_ASSIGN = 35,
    WFK_OP_XOR_ASSIGN = 36,
    WFK_OP_SHL_ASSIGN = 37,
    WFK_OP_SHR_ASSIGN = 38,
    WFK_OP_DEREF = 39,
    WFK_OP_ADDR = 40,
    WFK_OP_NEG = 41,
    WFK_OP_UPLUS = 42,
    WFK_OP_BNOT = 43,
    WFK_OP_LNOT = 44,
    WFK_OP_PRE_INC = 45,
    WFK_OP_PRE_DEC = 46,
    WFK_OP_POST_INC = 47,
    WFK_OP_POST_DEC = 48,
    WFK_OP_CAST = 49,
    WFK_OP_DOT = 50,
    WFK_OP_ARROW = 51,
    WFK_OP_CALL = 52,
    WFK_OP_SC_MID = 53,
    WFK_OP_IF = 54,
    WFK_OP_ELSE = 55,
    WFK_OP_LOOP_HEAD = 56,
    WFK_OP_LOOP_COND = 57,
    WFK_OP_FOR_STEP = 58,
    WFK_OP_END = 59,
    WFK_OP_CASE = 60,
    WFK_OP_RETURN = 61,
    WFK_OP_JUMP = 62,
    WFK_OP_COLD = 63,
    WFK_OP_COUNT = 64,
} WfkOp;

typedef struct WfkRec WfkRec;
struct WfkRec
{
    uint8_t op;
    uint8_t flags;
    uint16_t aux;
    uint32_t tok;
};
_Static_assert(sizeof(WfkRec) == 8u, "WfkRec must be 8 bytes");

static inline __attribute__((always_inline)) uint64_t wfk_rec_pack64(uint32_t op, uint32_t flags, uint32_t aux, uint32_t tok)
{
    return (uint64_t)(op & 255u) | ((uint64_t)(flags & 255u) << 8) | ((uint64_t)(aux & 65535u) << 16) | ((uint64_t)tok << 32);
}

#define WFK_RF_COLD 0x01u
#define WFK_RF_CALL 0x02u
#define WFK_RF_CTRL 0x04u
#define WFK_RF_C4_STK 0x08u

// Single-register 64-bit value used across B3 -> C2 -> C3 (8 bytes/slot in B3 cur_bind64 -> fits in Zen 5 48KB L1D!):
//   [0:31]  disp (int32_t: stack offset, member offset, or 32-bit int imm)
//   [32:35] reg (0..15)
//   [36:39] form (WfCensusForm 0..7)
//   [40:43] ty_cls (WfCensusTyCls 0..15)
//   [44:47] deref_cls (pre-computed ty_cls of *this OR return ty_cls of callee!)
//   [48:59] sid (struct ID 0..4095, preserved through ptr/deref/call!)
//   [60:62] home_idx (0..4=home reg, 5=non-home -> eliminates tok_home[] completely!)
//   [63]    is_typedef (1=typedef -> single `orq` + sign check detects typedefs across 64 tokens!)
static inline __attribute__((always_inline)) uint64_t wfk_val64_pack(
    int32_t disp, uint32_t reg, uint32_t form, uint32_t ty_cls, uint32_t deref_cls,
    uint32_t sid, uint32_t home_idx, uint32_t is_td)
{
    return (uint64_t)(uint32_t)disp | ((uint64_t)(reg & 15u) << 32) | ((uint64_t)(form & 15u) << 36) |
           ((uint64_t)(ty_cls & 15u) << 40) | ((uint64_t)(deref_cls & 15u) << 44) |
           ((uint64_t)(sid & 0xfffu) << 48) | ((uint64_t)(home_idx & 7u) << 60) | ((uint64_t)(is_td & 1u) << 63);
}

typedef struct WfkTree WfkTree;
struct WfkTree { uint32_t par_slot; uint32_t extent; };
_Static_assert(sizeof(WfkTree) == 8u, "WfkTree must be 8 bytes");

typedef struct WfkChild WfkChild;
struct WfkChild { uint32_t c0; uint32_t c1; };
_Static_assert(sizeof(WfkChild) == 8u, "WfkChild must be 8 bytes");

typedef struct WfkC2Out WfkC2Out;
struct WfkC2Out { uint8_t dst_reg, join_flg, need_slot, pad; int32_t dst_slot; };
_Static_assert(sizeof(WfkC2Out) == 8u, "WfkC2Out must be 8 bytes");

typedef struct WfkC3Meta WfkC3Meta;
struct WfkC3Meta { uint8_t out_ty_cls, out_form, lhs_form, rhs_form; uint32_t memb_off; };
_Static_assert(sizeof(WfkC3Meta) == 8u, "WfkC3Meta must be 8 bytes");

typedef enum WfkCls
{
    WFK_CLS_SKIP = 0, WFK_CLS_IDENT = 1, WFK_CLS_INT = 2, WFK_CLS_INT64 = 3, WFK_CLS_FLOAT = 4, WFK_CLS_STR = 5,
    WFK_CLS_SIZEOF_C = 6, WFK_CLS_CAST = 7, WFK_CLS_DECL_SKIP = 8, WFK_CLS_COMPLIT = 9, WFK_CLS_ASM = 10,
    WFK_CLS_LABEL_DEF = 11, WFK_CLS_BUILTIN_CALL = 12,
    WFK_CLS_ASSIGN = 13, WFK_CLS_ADD_ASSIGN = 14, WFK_CLS_SUB_ASSIGN = 15, WFK_CLS_MUL_ASSIGN = 16,
    WFK_CLS_DIV_ASSIGN = 17, WFK_CLS_MOD_ASSIGN = 18, WFK_CLS_AND_ASSIGN = 19, WFK_CLS_OR_ASSIGN = 20,
    WFK_CLS_XOR_ASSIGN = 21, WFK_CLS_SHL_ASSIGN = 22, WFK_CLS_SHR_ASSIGN = 23,
    WFK_CLS_LOR = 24, WFK_CLS_LAND = 25, WFK_CLS_BOR = 26, WFK_CLS_BXOR = 27, WFK_CLS_BAND = 28,
    WFK_CLS_EQ = 29, WFK_CLS_NE = 30, WFK_CLS_LT = 31, WFK_CLS_LE = 32, WFK_CLS_GT = 33, WFK_CLS_GE = 34,
    WFK_CLS_SHL = 35, WFK_CLS_SHR = 36, WFK_CLS_ADD = 37, WFK_CLS_SUB = 38, WFK_CLS_MUL = 39,
    WFK_CLS_DIV = 40, WFK_CLS_MOD = 41,
    WFK_CLS_UNARY_DEREF = 42, WFK_CLS_UNARY_ADDR = 43, WFK_CLS_UNARY_NEG = 44, WFK_CLS_UNARY_PLUS = 45,
    WFK_CLS_BNOT = 46, WFK_CLS_LNOT = 47, WFK_CLS_PRE_INC = 48, WFK_CLS_PRE_DEC = 49,
    WFK_CLS_POST_INC = 50, WFK_CLS_POST_DEC = 51, WFK_CLS_DOT = 52, WFK_CLS_ARROW = 53,
    WFK_CLS_AMB_STAR = 54, WFK_CLS_AMB_AMP = 55, WFK_CLS_AMB_PLUS = 56, WFK_CLS_AMB_MINUS = 57,
    WFK_CLS_AMB_INC = 58, WFK_CLS_AMB_DEC = 59,
    WFK_CLS_LPAREN_GROUP = 60, WFK_CLS_LPAREN_CALL = 61, WFK_CLS_LPAREN_STMT = 62, WFK_CLS_LBRACKET = 63,
    WFK_CLS_RPAREN = 64, WFK_CLS_RBRACKET = 65, WFK_CLS_COMMA = 66, WFK_CLS_QUESTION = 67, WFK_CLS_COLON = 68,
    WFK_CLS_SEMI = 69, WFK_CLS_SEMI_ELSE = 70, WFK_CLS_LBRACE = 71, WFK_CLS_RBRACE = 72, WFK_CLS_RBRACE_ELSE = 73,
    WFK_CLS_IF = 74, WFK_CLS_ELSE = 75, WFK_CLS_WHILE = 76, WFK_CLS_FOR = 77, WFK_CLS_DO = 78,
    WFK_CLS_SWITCH = 79, WFK_CLS_CASE = 80, WFK_CLS_DEFAULT = 81, WFK_CLS_RETURN = 82, WFK_CLS_BREAK = 83,
    WFK_CLS_CONTINUE = 84, WFK_CLS_GOTO = 85, WFK_CLS_SIZEOF_EXPR = 86, WFK_CLS_AMB_LAND = 87, WFK_CLS_BIG_SKIP = 88,
    WFK_CLS_COUNT = 89,
} WfkCls;

// ============================================================================
// 2. Non-Multiplexed Linux perf_event_open Harness (Verified Zen 5 PMU Configs)
// ============================================================================

typedef struct WfkPerfSpec WfkPerfSpec;
struct WfkPerfSpec { uint32_t type; uint64_t config; const char* name; };

typedef struct WfkPerfResult WfkPerfResult;
struct WfkPerfResult
{
    uint64_t cycles, insns, branches, bmisses;
    uint64_t l1d_loads, l1d_misses, l1i_misses, dtlb_misses;
    uint64_t oc_misses, fe_noops, be_stalls, ret_ops;
    double wall_ns, min_run_pct;
    bool perf_ok;
};

static inline uint64_t wfk_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static long wfk_perf_event_open(struct perf_event_attr* hw, pid_t pid, int cpu, int group_fd, unsigned long flags)
{
    return syscall(__NR_perf_event_open, hw, pid, cpu, group_fd, flags);
}

static bool wfk_perf_run_pass(
    const WfkPerfSpec specs[4], void (*fn)(void*), void* ctx, uint32_t reps,
    uint64_t out_vals[4], double* out_run_pct, double* out_wall_ns)
{
    bool result;
    bool done = false;
    int fds[4] = { -1, -1, -1, -1 };
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        struct perf_event_attr pe;
        memset(&pe, 0, sizeof(pe));
        pe.type = specs[i].type;
        pe.size = (uint32_t)sizeof(pe);
        pe.config = specs[i].config;
        pe.disabled = (i == 0u) ? 1u : 0u;
        pe.exclude_kernel = 1u;
        pe.exclude_hv = 1u;
        pe.read_format = (i == 0u) ? (PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING | PERF_FORMAT_GROUP) : 0u;
        fds[i] = (int)wfk_perf_event_open(&pe, 0, -1, (i == 0u) ? -1 : fds[0], 0u);
        if (fds[i] < 0)
        {
            for (uint32_t j = 0u; j < i; j += 1u) close(fds[j]);
            result = false;
            done = true;
            break;
        }
    }
    if (!done)
    {
        (void)ioctl(fds[0], PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP);
        const uint64_t t0 = wfk_now_ns();
        (void)ioctl(fds[0], PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP);
        for (uint32_t r = 0u; r < reps; r += 1u) fn(ctx);
        (void)ioctl(fds[0], PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP);
        const uint64_t t1 = wfk_now_ns();

        uint64_t buf[3 + 4];
        memset(buf, 0, sizeof(buf));
        const ssize_t got = read(fds[0], buf, sizeof(buf));
        for (uint32_t i = 0u; i < 4u; i += 1u) close(fds[i]);
        if (got != (ssize_t)sizeof(buf))
        {
            result = false;
        }
        else
        {
            *out_run_pct = buf[1] > 0u ? (100.0 * (double)buf[2] / (double)buf[1]) : 100.0;
            *out_wall_ns = (double)(t1 - t0) / (double)reps;
            for (uint32_t i = 0u; i < 4u; i += 1u) out_vals[i] = buf[3u + i] / reps;
            result = true;
        }
    }
    return result;
}

static WfkPerfResult wfk_measure_kernel(void (*fn)(void*), void* ctx, uint32_t reps)
{
    WfkPerfResult result;
    static const WfkPerfSpec passes[3][4] = {
        {
            { PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES, "cycles:u" },
            { PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS, "instructions:u" },
            { PERF_TYPE_HARDWARE, PERF_COUNT_HW_BRANCH_INSTRUCTIONS, "branches:u" },
            { PERF_TYPE_HARDWARE, PERF_COUNT_HW_BRANCH_MISSES, "branch_misses:u" },
        },
        {
            { PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_L1D | (PERF_COUNT_HW_CACHE_OP_READ << 8) | (PERF_COUNT_HW_CACHE_RESULT_ACCESS << 16), "L1D_loads:u" },
            { PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_L1D | (PERF_COUNT_HW_CACHE_OP_READ << 8) | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16), "L1D_misses:u" },
            { PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_L1I | (PERF_COUNT_HW_CACHE_OP_READ << 8) | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16), "L1I_misses:u" },
            { PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_DTLB | (PERF_COUNT_HW_CACHE_OP_READ << 8) | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16), "dTLB_misses:u" },
        },
        {
            { PERF_TYPE_RAW, UINT64_C(0x20000048f), "op_cache_miss:u" },
            { PERF_TYPE_RAW, UINT64_C(0x1000001a0), "fe_no_ops:u" },
            { PERF_TYPE_RAW, UINT64_C(0x100001ea0), "be_stalls:u" },
            { PERF_TYPE_RAW, UINT64_C(0x0000000c1), "ex_ret_ops:u" },
        },
    };
    fn(ctx);
    WfkPerfResult res;
    memset(&res, 0, sizeof(res));
    res.min_run_pct = 100.0;
    uint64_t v0[4] = { 0 }, v1[4] = { 0 }, v2[4] = { 0 };
    double rp0 = 100.0, rp1 = 100.0, rp2 = 100.0, w0 = 0.0, w1 = 0.0, w2 = 0.0;
    if (!wfk_perf_run_pass(passes[0], fn, ctx, reps, v0, &rp0, &w0))
    {
        const uint64_t t0 = wfk_now_ns();
        for (uint32_t r = 0u; r < reps; r += 1u) fn(ctx);
        res.wall_ns = (double)(wfk_now_ns() - t0) / (double)reps;
        result = res;
    }
    else
    {
        res.perf_ok = true;
        res.cycles = v0[0];
        res.insns = v0[1];
        res.branches = v0[2];
        res.bmisses = v0[3];
        res.wall_ns = w0;
        if (rp0 < res.min_run_pct) res.min_run_pct = rp0;
        if (wfk_perf_run_pass(passes[1], fn, ctx, reps, v1, &rp1, &w1))
        {
            res.l1d_loads = v1[0]; res.l1d_misses = v1[1]; res.l1i_misses = v1[2]; res.dtlb_misses = v1[3];
            if (rp1 < res.min_run_pct) res.min_run_pct = rp1;
        }
        if (wfk_perf_run_pass(passes[2], fn, ctx, reps, v2, &rp2, &w2))
        {
            res.oc_misses = v2[0]; res.fe_noops = v2[1]; res.be_stalls = v2[2]; res.ret_ops = v2[3];
            if (rp2 < res.min_run_pct) res.min_run_pct = rp2;
        }
        result = res;
    }
    return result;
}

// ============================================================================
// 3. WFR1 Trace Loader & Pre-Baked WfkVal64 / Member Table Environment
// ============================================================================

typedef struct WfkMemberSlot WfkMemberSlot;
struct WfkMemberSlot { uint64_t key; uint64_t val64; }; // 16 bytes: key + ready-to-use WfkVal64!
_Static_assert(sizeof(WfkMemberSlot) == 16u, "WfkMemberSlot must be 16 bytes");

typedef struct WfkUnitMeta WfkUnitMeta;
struct WfkUnitMeta { uint32_t sym_start, sym_count, struct_start, struct_count, max_sid; };

typedef struct WfkCorpus WfkCorpus;
struct WfkCorpus
{
    const char* path;
    WfRecFileHeader hdr;
    WfRecFunc* funcs;
    WfRecSym* syms;
    uint64_t* sym_val64;
    uint32_t* sym_ty;
    WfRecStruct* structs;
    WfRecField* fields;
    WfRecEvent* events;
    int64_t* i64s;
    double* f64s;
    uint32_t* fn_soa_start;
    uint8_t* tok_kind;
    uint8_t* tok_bdepth;
    uint8_t* tok_pdepth;
    uint32_t* tok_data;
    uint32_t total_soa_toks;
    WfkUnitMeta* units;
    uint32_t* struct_size_flat;
    uint8_t* struct_vec_flat;
    uint32_t struct_flat_len;
    WfkMemberSlot* member_tab; // includes BOTH exact (unit, sid, fid) AND (unit, 0, fid) fallback keys!
    uint32_t member_mask;
    uint32_t member_shift;
};

static void* wfk_xaligned_alloc(size_t align, size_t size)
{
    void* result;
    const size_t rounded = ((size + align - 1u) / align) * align;
    void* p = NULL;
    if (posix_memalign(&p, align, rounded > 0u ? rounded : align) != 0)
    {
        result = NULL;
    }
    else
    {
        memset(p, 0, rounded > 0u ? rounded : align);
        result = p;
    }
    return result;
}

static bool wfk_read_exact(int fd, void* dst, size_t bytes)
{
    bool result;
    bool done = false;
    uint8_t* p = (uint8_t*)dst;
    size_t rem = bytes;
    while (rem > 0u)
    {
        const ssize_t n = read(fd, p, rem);
        if (n <= 0)
        {
            if (n < 0 && errno == EINTR) continue;
            result = false;
            done = true;
            break;
        }
        p += (size_t)n;
        rem -= (size_t)n;
    }
    if (!done)
    {
        result = true;
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wfk_hash_member(uint32_t unit_base, uint32_t sid, uint32_t fid, uint32_t shift)
{
    const uint32_t x = unit_base ^ (sid << 20) ^ fid;
    return (x * 0x9e3779b1u) >> shift;
}

static inline uint32_t wfk_ty_struct_id(uint32_t ty)
{
    return (ty & BUSTER_WF_TY_STRUCT) != 0u ? ((ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT) : 0u;
}

static inline uint32_t wfk_ty_size_bytes(const WfkCorpus* c, uint32_t unit_id, uint32_t ty)
{
    uint32_t result;
    const uint32_t base = wf_ty_strip_bitfield(ty);
    if ((base & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        result = 8u;
    }
    else
    {
        if (wf_ty_is_ldouble(base) || wf_ty_is_i128(base))
        {
            result = 16u;
        }
        else
        {
            if ((base & BUSTER_WF_TY_STRUCT) != 0u)
            {
                const uint32_t sid = wfk_ty_struct_id(base);
                if (unit_id < c->hdr.n_units && sid <= c->units[unit_id].max_sid)
                {
                    const uint32_t sz = c->struct_size_flat[c->units[unit_id].struct_start + sid];
                    result = sz > 0u ? sz : 8u;
                }
                else
                {
                    result = 8u;
                }
            }
            else
            {
                if ((base & BUSTER_WF_TY_VOID) != 0u)
                {
                    result = 1u;
                }
                else
                {
                    result = 1u << (base & 3u);
                }
            }
        }
    }
    return result;
}

static inline uint8_t wfk_ty_to_cls(const WfkCorpus* c, uint32_t unit_id, uint32_t ty)
{
    uint8_t result;
    const uint32_t base = wf_ty_strip_bitfield(ty);
    if ((base & BUSTER_WF_TY_PTR_MASK) != 0u || (base & BUSTER_WF_TY_ARRAY) != 0u)
    {
        result = WF_CTY_PTR;
    }
    else
    {
        if ((base & BUSTER_WF_TY_STRUCT) != 0u)
        {
            const uint32_t sid = wfk_ty_struct_id(base);
            if (unit_id < c->hdr.n_units && sid <= c->units[unit_id].max_sid &&
                c->struct_vec_flat[c->units[unit_id].struct_start + sid] != 0u)
            {
                result = WF_CTY_VEC;
            }
            else
            {
                result = WF_CTY_STRUCT;
            }
        }
        else
        {
            if (wf_ty_is_ldouble(base))
            {
                result = WF_CTY_LDOUBLE;
            }
            else
            {
                if (wf_ty_is_i128(base))
                {
                    result = WF_CTY_I128;
                }
                else
                {
                    if (wf_ty_is_float(base))
                    {
                        result = wf_ty_is_f64(base) ? WF_CTY_F64 : WF_CTY_F32;
                    }
                    else
                    {
                        if ((base & BUSTER_WF_TY_VOID) != 0u)
                        {
                            result = WF_CTY_VOID_OTHER;
                        }
                        else
                        {
                            result = (uint8_t)((base & 3u) * 2u + ((base & BUSTER_WF_TY_UNSIGNED) != 0u ? 1u : 0u));
                        }
                    }
                }
            }
        }
    }
    return result;
}

// Pre-pack a full WfType into 64-bit WfkVal64 (runs at load time & B3 cold decl/cast — NEVER in C3!):
static inline uint64_t wfk_make_val64(
    const WfkCorpus* c, uint32_t unit_id, uint32_t ty, int32_t disp, uint32_t reg, uint32_t form,
    bool is_func, uint32_t home_idx, uint32_t is_td)
{
    const uint32_t tcls = wfk_ty_to_cls(c, unit_id, ty);
    const uint32_t dty = is_func ? (wf_ty_is_fnptr(ty) ? wf_ty_deref(ty) : ty) : wf_ty_deref(ty);
    const uint32_t dcls = wfk_ty_to_cls(c, unit_id, dty);
    const uint32_t sid = wfk_ty_struct_id(ty);
    return wfk_val64_pack(disp, reg, form, tcls, dcls, sid, home_idx, is_td);
}

BUSTER_WF_PRESERVE_COLD
static uint64_t wfk_member_lookup_cold(const WfkCorpus* c, uint32_t unit_id, uint32_t sid, uint32_t fid)
{
    uint64_t result;
    bool done = false;
    const uint32_t ubase = unit_id * 0x85ebca6bu;
    if (sid != 0u)
    {
        const uint64_t key = ((uint64_t)unit_id << 36) | ((uint64_t)(sid & 0xfffu) << 20) | (uint64_t)(fid & 0xfffffu);
        uint32_t h = wfk_hash_member(ubase, sid & 0xfffu, fid & 0xfffffu, c->member_shift);
        for (uint32_t probe = 0u; probe < 16u; probe += 1u)
        {
            const WfkMemberSlot s = c->member_tab[h];
            if (s.key == key)
            {
                result = s.val64;
                done = true;
                break;
            }
            if (s.key == 0u) break;
            h = (h + 1u) & c->member_mask;
        }
    }
    if (!done)
    {
        const uint64_t fkey = ((uint64_t)unit_id << 36) | (uint64_t)(fid & 0xfffffu);
        uint32_t fh = wfk_hash_member(ubase, 0u, fid & 0xfffffu, c->member_shift);
        for (uint32_t probe = 0u; probe < 16u; probe += 1u)
        {
            const WfkMemberSlot s = c->member_tab[fh];
            if (s.key == fkey)
            {
                result = s.val64;
                done = true;
                break;
            }
            if (s.key == 0u) break;
            fh = (fh + 1u) & c->member_mask;
        }
        if (!done)
        {
            result = wfk_val64_pack(0, 0u, WF_CFORM_MEM, WF_CTY_I32, WF_CTY_I32, 0u, 5u, 0u);
        }
    }
    return result;
}

static bool wfk_corpus_load(WfkCorpus* c, const char* path)
{
    bool result;
    memset(c, 0, sizeof(*c));
    c->path = path;
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
    {
        fprintf(stderr, "wf_kernels: cannot open %s: %s\n", path, strerror(errno));
        result = false;
    }
    else
    {
        if (!wfk_read_exact(fd, &c->hdr, sizeof(c->hdr)) || c->hdr.magic != BUSTER_WF_REC_MAGIC)
        {
            close(fd);
            result = false;
        }
        else
        {
            const uint32_t nf = c->hdr.n_funcs, ns = c->hdr.n_syms, nst = c->hdr.n_structs, nfl = c->hdr.n_fields;
            const uint32_t nt = c->hdr.n_toks, nev = c->hdr.n_events, ni64 = c->hdr.n_i64s, nf64 = c->hdr.n_f64s;
            c->funcs = (WfRecFunc*)wfk_xaligned_alloc(64u, (size_t)nf * sizeof(WfRecFunc) + 64u);
            c->syms = (WfRecSym*)wfk_xaligned_alloc(64u, (size_t)ns * sizeof(WfRecSym) + 64u);
            c->sym_val64 = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)ns * sizeof(uint64_t) + 64u);
            c->sym_ty = (uint32_t*)wfk_xaligned_alloc(64u, (size_t)ns * sizeof(uint32_t) + 64u);
            c->structs = (WfRecStruct*)wfk_xaligned_alloc(64u, (size_t)nst * sizeof(WfRecStruct) + 64u);
            c->fields = (WfRecField*)wfk_xaligned_alloc(64u, (size_t)nfl * sizeof(WfRecField) + 64u);
            WfRecTok* const raw_toks = (WfRecTok*)wfk_xaligned_alloc(64u, (size_t)nt * sizeof(WfRecTok) + 64u);
            c->events = (WfRecEvent*)wfk_xaligned_alloc(64u, (size_t)nev * sizeof(WfRecEvent) + 64u);
            c->i64s = (int64_t*)wfk_xaligned_alloc(64u, (size_t)ni64 * sizeof(int64_t) + 64u);
            c->f64s = (double*)wfk_xaligned_alloc(64u, (size_t)nf64 * sizeof(double) + 64u);

            const bool ok = c->funcs && c->syms && c->sym_val64 && c->sym_ty && c->structs && c->fields && raw_toks && c->events && c->i64s && c->f64s &&
                wfk_read_exact(fd, c->funcs, (size_t)nf * sizeof(WfRecFunc)) &&
                wfk_read_exact(fd, c->syms, (size_t)ns * sizeof(WfRecSym)) &&
                wfk_read_exact(fd, c->structs, (size_t)nst * sizeof(WfRecStruct)) &&
                wfk_read_exact(fd, c->fields, (size_t)nfl * sizeof(WfRecField)) &&
                wfk_read_exact(fd, raw_toks, (size_t)nt * sizeof(WfRecTok)) &&
                wfk_read_exact(fd, c->events, (size_t)nev * sizeof(WfRecEvent)) &&
                wfk_read_exact(fd, c->i64s, (size_t)ni64 * sizeof(int64_t)) &&
                wfk_read_exact(fd, c->f64s, (size_t)nf64 * sizeof(double));
            close(fd);
            if (!ok)
            {
                free(raw_toks);
                result = false;
            }
            else
            {
                c->fn_soa_start = (uint32_t*)wfk_xaligned_alloc(64u, (size_t)(nf + 1u) * sizeof(uint32_t));
                uint32_t soa_total = 64u;
                for (uint32_t i = 0u; i < nf; i += 1u)
                {
                    c->fn_soa_start[i] = soa_total;
                    soa_total += (c->funcs[i].tok_count + 64u + 63u) & ~63u;
                }
                c->fn_soa_start[nf] = soa_total;
                c->total_soa_toks = soa_total;
                c->tok_kind = (uint8_t*)wfk_xaligned_alloc(64u, (size_t)soa_total + 128u);
                c->tok_bdepth = (uint8_t*)wfk_xaligned_alloc(64u, (size_t)soa_total + 128u);
                c->tok_pdepth = (uint8_t*)wfk_xaligned_alloc(64u, (size_t)soa_total + 128u);
                c->tok_data = (uint32_t*)wfk_xaligned_alloc(64u, ((size_t)soa_total + 128u) * sizeof(uint32_t));

                for (uint32_t i = 0u; i < nf; i += 1u)
                {
                    const uint32_t src0 = c->funcs[i].tok_start, dst0 = c->fn_soa_start[i], tc = c->funcs[i].tok_count;
                    for (uint32_t k = 0u; k < tc; k += 1u)
                    {
                        const WfRecTok t = raw_toks[src0 + k];
                        c->tok_kind[dst0 + k] = t.kind;
                        c->tok_bdepth[dst0 + k] = t.bdepth;
                        c->tok_pdepth[dst0 + k] = t.pdepth;
                        c->tok_data[dst0 + k] = t.data;
                    }
                }
                free(raw_toks);

                const uint32_t nu = c->hdr.n_units > 0u ? c->hdr.n_units : 1u;
                c->units = (WfkUnitMeta*)wfk_xaligned_alloc(64u, (size_t)nu * sizeof(WfkUnitMeta));
                for (uint32_t i = 0u; i < ns; i += 1u)
                {
                    const uint32_t u = c->syms[i].unit_id;
                    if (u < nu) { if (c->units[u].sym_count == 0u) c->units[u].sym_start = i; c->units[u].sym_count += 1u; }
                }
                uint32_t flat_off = 0u;
                for (uint32_t i = 0u; i < nst; i += 1u)
                {
                    const uint32_t u = c->structs[i].unit_id;
                    if (u < nu && c->structs[i].sid > c->units[u].max_sid) c->units[u].max_sid = c->structs[i].sid;
                }
                for (uint32_t u = 0u; u < nu; u += 1u) { c->units[u].struct_start = flat_off; flat_off += c->units[u].max_sid + 2u; }
                c->struct_flat_len = flat_off;
                c->struct_size_flat = (uint32_t*)wfk_xaligned_alloc(64u, (size_t)flat_off * sizeof(uint32_t) + 64u);
                c->struct_vec_flat = (uint8_t*)wfk_xaligned_alloc(64u, (size_t)flat_off + 64u);

                for (uint32_t i = 0u; i < nst; i += 1u)
                {
                    const WfRecStruct st = c->structs[i];
                    if (st.unit_id < nu && st.sid <= c->units[st.unit_id].max_sid)
                    {
                        const uint32_t idx = c->units[st.unit_id].struct_start + st.sid;
                        c->struct_size_flat[idx] = st.size;
                        c->struct_vec_flat[idx] = st.is_vector;
                    }
                }

                // Unified member_tab with BOTH exact (unit, sid, fid) AND (unit, 0, fid) fallback keys (<= 12% load)!
                uint32_t mcap = 2048u, mbits = 11u;
                while (mcap < nfl * 16u) { mcap <<= 1u; mbits += 1u; }
                c->member_mask = mcap - 1u;
                c->member_shift = 32u - mbits;
                c->member_tab = (WfkMemberSlot*)wfk_xaligned_alloc(64u, (size_t)mcap * sizeof(WfkMemberSlot));

                for (uint32_t i = 0u; i < nst; i += 1u)
                {
                    const WfRecStruct st = c->structs[i];
                    const uint32_t ubase = st.unit_id * 0x85ebca6bu;
                    for (uint32_t f = 0u; f < st.field_count; f += 1u)
                    {
                        const WfRecField fld = c->fields[st.first_field + f];
                        const uint32_t fty = fld.bf_width > 0u ? wf_ty_make_bitfield(fld.ty, fld.bf_pos, fld.bf_width) : fld.ty;
                        const uint32_t fform = fld.bf_width > 0u ? WF_CFORM_COLD : WF_CFORM_MEM;
                        const uint64_t val64 = wfk_make_val64(c, st.unit_id, fty, (int32_t)fld.byte_off, 0u, fform, false, 5u, 0u);

                        const uint64_t key = ((uint64_t)st.unit_id << 36) | ((uint64_t)(st.sid & 0xfffu) << 20) | (uint64_t)(fld.ident_id & 0xfffffu);
                        uint32_t h = wfk_hash_member(ubase, st.sid & 0xfffu, fld.ident_id & 0xfffffu, c->member_shift);
                        while (c->member_tab[h].key != 0u && c->member_tab[h].key != key) h = (h + 1u) & c->member_mask;
                        c->member_tab[h] = (WfkMemberSlot){ .key = key, .val64 = val64 };

                        const uint64_t fkey = ((uint64_t)st.unit_id << 36) | (uint64_t)(fld.ident_id & 0xfffffu);
                        uint32_t fh = wfk_hash_member(ubase, 0u, fld.ident_id & 0xfffffu, c->member_shift);
                        while (c->member_tab[fh].key != 0u && c->member_tab[fh].key != fkey) fh = (fh + 1u) & c->member_mask;
                        if (c->member_tab[fh].key == 0u) c->member_tab[fh] = (WfkMemberSlot){ .key = fkey, .val64 = val64 };
                    }
                }

                for (uint32_t i = 0u; i < ns; i += 1u)
                {
                    const WfRecSym s = c->syms[i];
                    c->sym_ty[i] = s.ty;
                    if (s.kind == 0x80u || s.kind == WF_SYM_ENUM_CONST)
                        c->sym_val64[i] = wfk_make_val64(c, s.unit_id, s.ty, (int32_t)s.val, WF_REG_RBP, WF_CFORM_IMM, false, 5u, 0u);
                    else if (s.kind == WF_SYM_TYPEDEF)
                        c->sym_val64[i] = wfk_make_val64(c, s.unit_id, s.ty, 0, WF_REG_RBP, WF_CFORM_NONE, false, 5u, 1u);
                    else if (s.kind == WF_SYM_FUNC)
                        c->sym_val64[i] = wfk_make_val64(c, s.unit_id, s.ty, (int32_t)s.ident_id, WF_REG_RBP, WF_CFORM_GLOBAL, true, 5u, 0u);
                    else
                        c->sym_val64[i] = wfk_make_val64(c, s.unit_id, s.ty, (int32_t)s.aux, WF_REG_RBP, WF_CFORM_GLOBAL, false, 5u, 0u);
                }
                result = true;
            }
        }
    }
    return result;
}

static void wfk_corpus_free(WfkCorpus* c)
{
    free(c->funcs); free(c->syms); free(c->sym_val64); free(c->sym_ty); free(c->structs); free(c->fields); free(c->events);
    free(c->i64s); free(c->f64s); free(c->fn_soa_start); free(c->tok_kind);
    free(c->tok_bdepth); free(c->tok_pdepth); free(c->tok_data); free(c->units);
    free(c->struct_size_flat); free(c->struct_vec_flat); free(c->member_tab);
    memset(c, 0, sizeof(*c));
}

// ============================================================================
// 4. Shared Scratch Workspace
// ============================================================================

#define WFK_MAX_UNDO 4096u
#define WFK_MAX_STK 4096u

typedef struct WfkUndo WfkUndo;
struct WfkUndo { uint64_t prev_val64; uint32_t ident_id; uint32_t prev_ty; uint8_t bdepth; uint8_t pad[7]; };

typedef struct WfkForSaved WfkForSaved;
struct WfkForSaved { uint32_t step_start, step_end, resume_pos; };

typedef struct WfkColdIO WfkColdIO;
struct WfkColdIO
{
    const uint8_t* cls;
    const uint8_t* skip8;
    const uint16_t* skip16;
    uint64_t* stk;
    uint64_t* recs64;
    uint32_t pos, end, sp, nrec, rec_cap, want128;
    uint64_t s0, s1;
    WfkForSaved* for_saved;
    uint32_t for_sp;
};

typedef struct WfkFnRange WfkFnRange;
struct WfkFnRange { uint32_t rec_start, rec_count, mop_start, mop_count, frame_size, nlocals; };

typedef struct WfkT4LaneMeta WfkT4LaneMeta;
struct WfkT4LaneMeta
{
    uint32_t fi, fn_s0, end_tok, rec_base, rec_cap, for_sp;
    WfkForSaved for_saved[8];
};

typedef struct WfkT4ColdBox WfkT4ColdBox;
struct WfkT4ColdBox
{
    uint32_t pos[4], fn_s0[4], end[4], sp[4], out[4];
    uint64_t s0[4], s1[4], rows[4];
    uint32_t ord_idx, rec_alloc, rec_total, active;
    __mmask8 m_want;
};

typedef struct WfkC3ColdBox WfkC3ColdBox;
struct WfkC3ColdBox
{
    uint64_t cold_lhs[8], cold_res[8];
    uint32_t cold_gtok[8], cold_dreg[8], cold_oflg[8], cold_moff[8], cold_unit[8];
    uint32_t pos[8], end[8], fn_s0[8], rb[8], fi[8], unit[8];
    uint32_t ord_idx, active, mc;
    bool run_c2_on_load;
};

typedef struct WfkState WfkState;
struct WfkState
{
    const WfkCorpus* corpus;
    uint32_t max_ident_id, loaded_unit;
    uint64_t* cur_bind64;   // 8 bytes/ident (fits in Zen 5 48KB L1D on SQLite!)
    uint32_t* cur_bind_ty;  // Cold full WfType (only touched in decl/cast/sizeof!)
    uint16_t* addr_gen; uint16_t cur_addr_gen;
    uint32_t* ref_cnt; uint16_t* ref_gen; uint16_t cur_ref_gen;

    uint64_t* tok_val64;    // 8 bytes/tok pre-packed WfkVal64 for ALL leaves, SIZEOF_C, CAST!
    uint8_t* tok_cls;
    uint8_t* tok_skip8;
    uint16_t* tok_cs16;     // 2 bytes/tok: cls | (skip8 << 8) for single-load C1-Q / C1-T4!
    uint16_t* tok_skip16;
    uint8_t* tok_b3_tag;

    WfkRec* recs_raw; WfkRec* recs;
    WfkTree* rec_tree;
    WfkChild* rec_child;
    uint32_t rec_cap, rec_used, rec_alloc;

    WfkRec* recs_ref; WfkTree* tree_ref;
    WfkFnRange* fn_ranges; WfkFnRange* fn_ranges_ref;

    uint64_t* pref_clob_raw; uint64_t* pref_clob;
    uint64_t* pref_home_raw; uint64_t* pref_home;
    uint8_t* rec_ctx;
    WfkC2Out* rec_c2_out;

    uint64_t* rec_res;      // 8 bytes/rec: evaluated WfkVal64 (sentinel rec_res[rb+nrec]=0)
    uint64_t* rec_fp;       // 8 bytes/rec: selected packed T_form row for contiguous C3-emit!
    WfkC3Meta* rec_c3_meta;
    uint64_t* mops; uint32_t mop_cap, mop_used;

    uint64_t* pe_vstk;
    uint64_t* c3_vstk;
    uint64_t* v_slice_info; // per-fn token-indexed packed slice descriptor: [len:8 | cnt:8 | off:32 | valid:1]
    uint64_t* v_pack_recs;  // per-fn packed NSV output buffer
    uint32_t v_fn_cap;

    uint8_t* fn_covered;
    uint32_t* t4_order;     // LPT descending function indices for 99.9% lane utilization!
    uint32_t covered_funcs;
    uint64_t covered_toks, total_toks;

    uint64_t b3_qbuf[8] __attribute__((aligned(64)));
    WfkColdIO cold_io;
    WfkForSaved for_saved[8];
    WfkT4LaneMeta t4_meta[4];
    WfkT4ColdBox t4_box;
    WfkC3ColdBox c3_cold;
    WfkUndo undo[WFK_MAX_UNDO];
    uint64_t t4_stk[4][WFK_MAX_STK];
};

static const uint8_t wfk_home_regs8[8] __attribute__((aligned(64))) = {
    WF_REG_RBX, WF_REG_R13, WF_REG_R14, WF_REG_R15, WF_REG_R12, WF_REG_RAX, WF_REG_RAX, WF_REG_RAX
};

static void wfk_load_unit_syms(WfkState* st, uint32_t unit_id)
{
    if (st->loaded_unit != unit_id)
    {
        const WfkCorpus* const c = st->corpus;
        const uint64_t empty64 = wfk_val64_pack(0, WF_REG_RBP, WF_CFORM_GLOBAL, WF_CTY_I32, WF_CTY_I32, 0u, 5u, 0u);
        const uint32_t empty_ty = wf_ty_scalar(2u, false);
        if (st->loaded_unit < c->hdr.n_units)
        {
            const WfkUnitMeta prev = c->units[st->loaded_unit];
            const WfRecSym* const ps = c->syms + prev.sym_start;
            for (uint32_t i = 0u; i < prev.sym_count; i += 1u)
            {
                const uint32_t id = ps[i].ident_id;
                if (id <= st->max_ident_id) { st->cur_bind64[id] = empty64; st->cur_bind_ty[id] = empty_ty; }
            }
        }
        st->loaded_unit = unit_id;
        if (unit_id < c->hdr.n_units)
        {
            const WfkUnitMeta cur = c->units[unit_id];
            const WfRecSym* const cs = c->syms + cur.sym_start;
            const uint64_t* const sv = c->sym_val64 + cur.sym_start;
            const uint32_t* const sty = c->sym_ty + cur.sym_start;
            for (uint32_t i = 0u; i < cur.sym_count; i += 1u)
            {
                const uint32_t id = cs[i].ident_id;
                if (id <= st->max_ident_id) { st->cur_bind64[id] = sv[i]; st->cur_bind_ty[id] = sty[i]; }
            }
        }
    }
}

static const WfkCorpus* wfk_sort_corpus_tmp = NULL;
static int wfk_cmp_fn_tok_desc(const void* a, const void* b)
{
    int result;
    const uint32_t fa = *(const uint32_t*)a, fb = *(const uint32_t*)b;
    const uint32_t ta = wfk_sort_corpus_tmp->funcs[fa].tok_count;
    const uint32_t tb = wfk_sort_corpus_tmp->funcs[fb].tok_count;
    if (ta != tb)
    {
        result = tb > ta ? 1 : -1;
    }
    else
    {
        result = fa < fb ? -1 : (fa > fb ? 1 : 0);
    }
    return result;
}

static bool wfk_state_init(WfkState* st, const WfkCorpus* c)
{
    bool result;
    memset(st, 0, sizeof(*st));
    st->corpus = c;
    st->loaded_unit = UINT32_MAX;
    uint32_t max_id = c->hdr.n_idents + 16u;
    for (uint32_t i = 0u; i < c->hdr.n_syms; i += 1u) if (c->syms[i].ident_id + 16u > max_id) max_id = c->syms[i].ident_id + 16u;
    st->max_ident_id = max_id;

    const uint32_t nsoa = c->total_soa_toks, nf = c->hdr.n_funcs;
    const uint32_t rcap = c->hdr.n_toks * 2u + nf * 32u + 8192u;
    const uint32_t mcap = rcap * 4u + 4096u;

    const uint64_t def_v64 = wfk_val64_pack(0, WF_REG_RBP, WF_CFORM_GLOBAL, WF_CTY_I32, WF_CTY_I32, 0u, 5u, 0u);
    const uint32_t def_ty = wf_ty_scalar(2u, false);
    st->cur_bind64 = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)(max_id + 4u) * sizeof(uint64_t));
    st->cur_bind_ty = (uint32_t*)wfk_xaligned_alloc(64u, (size_t)(max_id + 4u) * sizeof(uint32_t));
    for (uint32_t i = 0u; i <= max_id; i += 1u) { st->cur_bind64[i] = def_v64; st->cur_bind_ty[i] = def_ty; }
    st->addr_gen = (uint16_t*)wfk_xaligned_alloc(64u, (size_t)(max_id + 4u) * sizeof(uint16_t));
    st->ref_cnt = (uint32_t*)wfk_xaligned_alloc(64u, (size_t)(max_id + 4u) * sizeof(uint32_t));
    st->ref_gen = (uint16_t*)wfk_xaligned_alloc(64u, (size_t)(max_id + 4u) * sizeof(uint16_t));

    st->tok_val64 = (uint64_t*)wfk_xaligned_alloc(64u, ((size_t)nsoa + 128u) * sizeof(uint64_t));
    st->tok_cls = (uint8_t*)wfk_xaligned_alloc(64u, (size_t)nsoa + 128u);
    st->tok_skip8 = (uint8_t*)wfk_xaligned_alloc(64u, (size_t)nsoa + 128u);
    memset(st->tok_skip8, 1, (size_t)nsoa + 128u);
    st->tok_cs16 = (uint16_t*)wfk_xaligned_alloc(64u, ((size_t)nsoa + 128u) * sizeof(uint16_t));
    st->tok_skip16 = (uint16_t*)wfk_xaligned_alloc(64u, ((size_t)nsoa + 128u) * sizeof(uint16_t));
    st->tok_b3_tag = (uint8_t*)wfk_xaligned_alloc(64u, (size_t)nsoa + 128u);

    st->rec_cap = rcap;
    st->recs_raw = (WfkRec*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(WfkRec));
    st->recs = st->recs_raw + 8u;
    st->rec_tree = (WfkTree*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(WfkTree));
    st->rec_child = (WfkChild*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(WfkChild));
    st->recs_ref = (WfkRec*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(WfkRec));
    st->tree_ref = (WfkTree*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(WfkTree));
    st->fn_ranges = (WfkFnRange*)wfk_xaligned_alloc(64u, (size_t)(nf + 1u) * sizeof(WfkFnRange));
    st->fn_ranges_ref = (WfkFnRange*)wfk_xaligned_alloc(64u, (size_t)(nf + 1u) * sizeof(WfkFnRange));

    st->pref_clob_raw = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(uint64_t));
    st->pref_clob = st->pref_clob_raw + 8u;
    st->pref_home_raw = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(uint64_t));
    st->pref_home = st->pref_home_raw + 8u;
    st->rec_ctx = (uint8_t*)wfk_xaligned_alloc(64u, (size_t)rcap + 64u);
    st->rec_c2_out = (WfkC2Out*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(WfkC2Out));
    st->rec_res = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(uint64_t));
    st->rec_fp = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(uint64_t));
    st->rec_c3_meta = (WfkC3Meta*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(WfkC3Meta));

    st->mop_cap = mcap;
    st->mops = (uint64_t*)wfk_xaligned_alloc(64u, ((size_t)mcap + 16u) * sizeof(uint64_t));
    st->pe_vstk = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(uint64_t));
    st->c3_vstk = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)(rcap + 64u) * sizeof(uint64_t));
    st->fn_covered = (uint8_t*)wfk_xaligned_alloc(64u, (size_t)(nf + 1u));
    st->t4_order = (uint32_t*)wfk_xaligned_alloc(64u, (size_t)(nf + 1u) * sizeof(uint32_t));

    uint32_t max_fn_tc = 256u;
    for (uint32_t i = 0u; i < nf; i += 1u) if (c->funcs[i].tok_count > max_fn_tc) max_fn_tc = c->funcs[i].tok_count;
    st->v_fn_cap = max_fn_tc + 128u;
    st->v_slice_info = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)st->v_fn_cap * sizeof(uint64_t));
    st->v_pack_recs = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)(st->v_fn_cap * 2u + 256u) * sizeof(uint64_t));

    if (!st->cur_bind64 || !st->cur_bind_ty || !st->tok_val64 || !st->tok_cs16 || !st->recs_raw || !st->rec_child ||
        !st->recs_ref || !st->pref_clob_raw || !st->pref_home_raw || !st->rec_res || !st->rec_fp ||
        !st->mops || !st->pe_vstk || !st->c3_vstk || !st->v_slice_info || !st->v_pack_recs || !st->fn_covered || !st->t4_order)
    {
        result = false;
    }
    else
    {
        uint32_t ord_n = 0u;
        for (uint32_t i = 0u; i < nf; i += 1u)
        {
            const uint32_t s0 = c->fn_soa_start[i], tc = c->funcs[i].tok_count;
            st->total_toks += tc;
            bool ok = true;
            for (uint32_t k = 0u; k < tc; k += 1u)
            {
                const uint8_t tk = c->tok_kind[s0 + k];
                if (tk == WF_TOK_KW_GENERIC || tk == WF_TOK_OTHER || tk == WF_TOK_PP_NUMBER) { ok = false; break; }
            }
            st->fn_covered[i] = ok ? 1u : 0u;
            if (ok) { st->covered_funcs += 1u; st->covered_toks += tc; st->t4_order[ord_n++] = i; }
        }
        wfk_sort_corpus_tmp = c;
        qsort(st->t4_order, ord_n, sizeof(uint32_t), wfk_cmp_fn_tok_desc);
        result = true;
    }
    return result;
}

static void wfk_state_free(WfkState* st)
{
    free(st->cur_bind64); free(st->cur_bind_ty); free(st->addr_gen); free(st->ref_cnt); free(st->ref_gen);
    free(st->tok_val64); free(st->tok_cls); free(st->tok_skip8); free(st->tok_cs16); free(st->tok_skip16); free(st->tok_b3_tag);
    free(st->recs_raw); free(st->rec_tree); free(st->rec_child); free(st->recs_ref); free(st->tree_ref);
    free(st->fn_ranges); free(st->fn_ranges_ref);
    free(st->pref_clob_raw); free(st->pref_home_raw); free(st->rec_ctx); free(st->rec_c2_out);
    free(st->rec_res); free(st->rec_fp); free(st->rec_c3_meta); free(st->mops);
    free(st->pe_vstk); free(st->c3_vstk); free(st->v_slice_info); free(st->v_pack_recs); free(st->fn_covered); free(st->t4_order);
    memset(st, 0, sizeof(*st));
}

// ============================================================================
// 5. Pass B3 — Scope-Elided 64-Wide AVX-512 Local Binding Stamper
// ============================================================================

#define WFK_TAG_NONE 0u
#define WFK_TAG_TYPEDEF 1u
#define WFK_TAG_CAST 2u
#define WFK_TAG_SIZEOF_C 3u
#define WFK_TAG_DECL_SKIP 4u
#define WFK_TAG_COMPLIT 5u
#define WFK_TAG_ASM 6u
#define WFK_TAG_LABEL_DEF 7u
#define WFK_TAG_BIG_SKIP 8u

static inline void wfk_b3_set_tag(uint8_t* tags, uint8_t* skip8, uint16_t* skip16, uint32_t p, uint8_t tag, uint32_t sl)
{
    const uint16_t s16 = (uint16_t)(sl < 65535u ? sl : 65535u);
    skip16[p] = s16;
    if (tag >= WFK_TAG_CAST && tag <= WFK_TAG_LABEL_DEF && sl >= 255u)
    {
        tags[p] = WFK_TAG_BIG_SKIP;
        skip8[p] = 1u;
    }
    else
    {
        tags[p] = tag;
        skip8[p] = (uint8_t)(sl >= 1u && sl <= 254u ? sl : 1u);
    }
}

static inline bool wfk_is_type_kw(uint8_t k)
{
    return (k >= WF_TOK_KW_VOID && k <= WF_TOK_KW_RESTRICT) ||
           (k >= WF_TOK_KW_BOOL && k <= WF_TOK_KW_REGISTER) ||
           (k >= WF_TOK_KW_ATTRIBUTE && k <= WF_TOK_KW_TYPEOF && k != WF_TOK_KW_ASM && k != WF_TOK_KW_EXTENSION);
}

static inline __mmask64 wfk_decl_kw_mask64(__m512i k)
{
    const __mmask64 r1 = _mm512_cmpge_epu8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_VOID)) &
                         _mm512_cmple_epu8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_RESTRICT));
    const __mmask64 r2 = _mm512_cmpge_epu8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_BOOL)) &
                         _mm512_cmple_epu8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_REGISTER));
    const __mmask64 r3 = _mm512_cmpge_epu8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_INT128)) &
                         _mm512_cmple_epu8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_TYPEOF));
    const __mmask64 r4 = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_KW_ATTRIBUTE));
    return r1 | r2 | r3 | r4;
}

static uint64_t wfk_tok_lit_hi64[8] __attribute__((aligned(64)));

static uint32_t wfk_parse_type_spec(
    const WfkState* st, const uint8_t* kinds, const uint32_t* datas,
    uint32_t pos, uint32_t end, uint32_t* out_end, bool* out_is_static, bool* out_is_typedef)
{
    uint32_t base_ty = wf_ty_scalar(2u, false);
    bool saw_type = false, is_u = false, is_s = false, is_sh = false, is_ch = false, is_fl = false;
    bool is_db = false, is_vd = false, is_bl = false, is_128 = false, is_st = false, is_td = false;
    uint32_t long_cnt = 0u;
    while (pos < end)
    {
        const uint8_t k = kinds[pos];
        if (k == WF_TOK_KW_STATIC || k == WF_TOK_KW_THREAD_LOCAL) { is_st = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_TYPEDEF) { is_td = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_EXTERN || k == WF_TOK_KW_CONST || k == WF_TOK_KW_VOLATILE ||
            k == WF_TOK_KW_INLINE || k == WF_TOK_KW_RESTRICT || k == WF_TOK_KW_AUTO ||
            k == WF_TOK_KW_REGISTER || k == WF_TOK_KW_NORETURN || k == WF_TOK_KW_EXTENSION || k == WF_TOK_KW_COMPLEX) { pos += 1u; continue; }
        if (k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS)
        {
            pos += 1u;
            if (pos < end && kinds[pos] == WF_TOK_LPAREN)
            {
                uint32_t d = 1u; pos += 1u;
                while (pos < end && d > 0u) { if (kinds[pos] == WF_TOK_LPAREN) d += 1u; else if (kinds[pos] == WF_TOK_RPAREN) d -= 1u; pos += 1u; }
            }
            continue;
        }
        if (k == WF_TOK_KW_VOID) { is_vd = true; saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_CHAR) { is_ch = true; saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_SHORT) { is_sh = true; saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_INT) { saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_LONG) { long_cnt += 1u; saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_UNSIGNED) { is_u = true; saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_SIGNED) { is_s = true; saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_BOOL) { is_bl = true; saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_FLOAT) { is_fl = true; saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_DOUBLE) { is_db = true; saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_INT128) { is_128 = true; saw_type = true; pos += 1u; continue; }
        if (k == WF_TOK_KW_TYPEOF)
        {
            saw_type = true; pos += 1u;
            if (pos < end && kinds[pos] == WF_TOK_LPAREN)
            {
                uint32_t d = 1u; pos += 1u;
                if (pos < end && kinds[pos] == WF_TOK_IDENT && datas[pos] <= st->max_ident_id) base_ty = st->cur_bind_ty[datas[pos]];
                while (pos < end && d > 0u) { if (kinds[pos] == WF_TOK_LPAREN) d += 1u; else if (kinds[pos] == WF_TOK_RPAREN) d -= 1u; pos += 1u; }
            }
            continue;
        }
        if (k == WF_TOK_KW_STRUCT || k == WF_TOK_KW_UNION || k == WF_TOK_KW_ENUM)
        {
            const bool is_enum = (k == WF_TOK_KW_ENUM);
            saw_type = true; pos += 1u;
            if (pos < end && kinds[pos] == WF_TOK_IDENT)
            {
                const uint32_t tid = datas[pos];
                base_ty = (!is_enum && tid <= st->max_ident_id && (int64_t)st->cur_bind64[tid] < 0)
                    ? st->cur_bind_ty[tid] : (is_enum ? wf_ty_scalar(2u, false) : (3u | BUSTER_WF_TY_STRUCT));
                pos += 1u;
            }
            else base_ty = is_enum ? wf_ty_scalar(2u, false) : (3u | BUSTER_WF_TY_STRUCT);
            if (pos < end && kinds[pos] == WF_TOK_LBRACE)
            {
                uint32_t d = 1u; pos += 1u;
                while (pos < end && d > 0u) { if (kinds[pos] == WF_TOK_LBRACE) d += 1u; else if (kinds[pos] == WF_TOK_RBRACE) d -= 1u; pos += 1u; }
            }
            continue;
        }
        if (k == WF_TOK_IDENT && !saw_type && datas[pos] <= st->max_ident_id && (int64_t)st->cur_bind64[datas[pos]] < 0)
        {
            base_ty = st->cur_bind_ty[datas[pos]];
            saw_type = true; pos += 1u; continue;
        }
        break;
    }
    if (is_vd) base_ty = wf_ty_void();
    else if (is_bl) base_ty = wf_ty_bool();
    else if (is_128) base_ty = wf_ty_i128(is_u);
    else if (is_db) base_ty = long_cnt > 0u ? wf_ty_ldouble() : wf_ty_float(true);
    else if (is_fl) base_ty = wf_ty_float(false);
    else if (is_ch) base_ty = wf_ty_scalar(0u, is_u || !is_s);
    else if (is_sh) base_ty = wf_ty_scalar(1u, is_u);
    else if (long_cnt >= 1u) base_ty = wf_ty_scalar(3u, is_u);
    else if (is_u && base_ty == wf_ty_scalar(2u, false)) base_ty = wf_ty_scalar(2u, true);
    *out_end = pos;
    if (out_is_static) *out_is_static = is_st;
    if (out_is_typedef) *out_is_typedef = is_td;
    return base_ty;
}

static inline void wfk_b3_bind_local(
    WfkState* st, uint32_t unit_id, uint32_t* undo_sp, uint32_t* inner_cnt, uint32_t id, uint32_t ty,
    uint8_t bdepth, uint8_t pdepth, bool is_static, bool is_td, uint32_t* home_used, uint32_t home_lim, int32_t* frame_off)
{
    if (!(id == 0u || id > st->max_ident_id))
    {
        if (*undo_sp < WFK_MAX_UNDO)
        {
            st->undo[*undo_sp] = (WfkUndo){ .prev_val64 = st->cur_bind64[id], .ident_id = id, .prev_ty = st->cur_bind_ty[id], .bdepth = bdepth };
            *undo_sp += 1u;
            if (bdepth > 1u) *inner_cnt += 1u;
        }
        uint64_t v64;
        if (is_td)
            v64 = wfk_make_val64(st->corpus, unit_id, ty, 0, WF_REG_RBP, WF_CFORM_NONE, false, 5u, 1u);
        else if (is_static)
            v64 = wfk_make_val64(st->corpus, unit_id, ty, 0, WF_REG_RBP, WF_CFORM_GLOBAL, false, 5u, 0u);
        else
        {
            const bool is_sc = (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY)) == 0u &&
                               !wf_ty_is_float(ty) && !wf_ty_is_ldouble(ty) && !wf_ty_is_i128(ty);
            if (bdepth == 1u && pdepth == 0u && is_sc && st->addr_gen[id] != st->cur_addr_gen && *home_used < home_lim)
            {
                const uint32_t hi = *home_used;
                *home_used += 1u;
                v64 = wfk_make_val64(st->corpus, unit_id, ty, 0, wfk_home_regs8[hi], WF_CFORM_HOME, false, hi, 0u);
            }
            else
            {
                *frame_off -= 8;
                v64 = wfk_make_val64(st->corpus, unit_id, ty, *frame_off, WF_REG_RBP, WF_CFORM_FRAME, false, 5u, 0u);
            }
        }
        st->cur_bind64[id] = v64;
        st->cur_bind_ty[id] = ty;
    }
}

WFK_COLD_MOST
static uint32_t wfk_b3_handle_decl_cold(
    WfkState* st, uint32_t unit_id, const uint8_t* kinds, const uint8_t* bdepths, const uint8_t* pdepths,
    const uint32_t* datas, uint64_t* vals64, uint8_t* skip8, uint16_t* skip16, uint8_t* tags,
    uint32_t p, uint32_t tc, uint32_t* undo_sp, uint32_t* inner_cnt, uint32_t* home_used, uint32_t home_lim, int32_t* frame_off)
{
    uint32_t result;
    uint32_t te = p;
    bool is_st = false, is_td = false;
    const uint32_t bty = wfk_parse_type_spec(st, kinds, datas, p, tc, &te, &is_st, &is_td);
    uint32_t q = te;
    if (q < tc && kinds[q] == WF_TOK_SEMI)
    {
        wfk_b3_set_tag(tags, skip8, skip16, p, WFK_TAG_DECL_SKIP, q + 1u - p);
        result = q + 1u;
    }
    else
    {
        uint32_t first_init_tok = 0u, n_inits = 0u;
        while (q < tc && kinds[q] != WF_TOK_SEMI)
        {
            uint32_t dty = bty;
            const uint32_t decl_start = q;
            while (q < tc && (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST || kinds[q] == WF_TOK_KW_RESTRICT || kinds[q] == WF_TOK_KW_VOLATILE))
            {
                if (kinds[q] == WF_TOK_STAR) dty = wf_ty_ptr(dty, 0u);
                q += 1u;
            }
            uint32_t var_pos = q, var_id = 0u;
            if (q < tc && kinds[q] == WF_TOK_LPAREN)
            {
                uint32_t pq = q + 1u;
                while (pq < tc && (kinds[pq] == WF_TOK_STAR || kinds[pq] == WF_TOK_LPAREN)) pq += 1u;
                if (pq < tc && kinds[pq] == WF_TOK_IDENT) { var_pos = pq; var_id = datas[pq]; }
                dty = wf_ty_fnptr(dty);
                for (uint32_t np = 0u; np < 2u && q < tc && kinds[q] == WF_TOK_LPAREN; np += 1u)
                {
                    uint32_t d = 1u; q += 1u;
                    while (q < tc && d > 0u) { if (kinds[q] == WF_TOK_LPAREN) d += 1u; else if (kinds[q] == WF_TOK_RPAREN) d -= 1u; q += 1u; }
                }
            }
            else if (q < tc && kinds[q] == WF_TOK_IDENT) { var_pos = q; var_id = datas[q]; q += 1u; }
            while (q < tc && kinds[q] == WF_TOK_LBRACKET)
            {
                dty = wf_ty_ptr(dty, 0u) | BUSTER_WF_TY_ARRAY;
                uint32_t d = 1u; q += 1u;
                while (q < tc && d > 0u) { if (kinds[q] == WF_TOK_LBRACKET) d += 1u; else if (kinds[q] == WF_TOK_RBRACKET) d -= 1u; q += 1u; }
            }
            while (q < tc && (kinds[q] == WF_TOK_KW_ATTRIBUTE || kinds[q] == WF_TOK_KW_ASM))
            {
                q += 1u;
                if (q < tc && kinds[q] == WF_TOK_LPAREN)
                {
                    uint32_t d = 1u; q += 1u;
                    while (q < tc && d > 0u) { if (kinds[q] == WF_TOK_LPAREN) d += 1u; else if (kinds[q] == WF_TOK_RPAREN) d -= 1u; q += 1u; }
                }
            }
            if (var_id != 0u)
            {
                wfk_b3_bind_local(st, unit_id, undo_sp, inner_cnt, var_id, dty, bdepths[var_pos], pdepths[var_pos], is_st, is_td, home_used, home_lim, frame_off);
                vals64[var_pos] = st->cur_bind64[var_id];
            }
            if (q < tc && kinds[q] == WF_TOK_ASSIGN)
            {
                if (!is_st && !is_td && kinds[q + 1u] != WF_TOK_LBRACE)
                {
                    if (n_inits == 0u) first_init_tok = var_pos;
                    else if (decl_start < var_pos) wfk_b3_set_tag(tags, skip8, skip16, decl_start, WFK_TAG_DECL_SKIP, var_pos - decl_start);
                    n_inits += 1u;
                }
                q += 1u;
                uint32_t pd = 0u, bd = 0u;
                while (q < tc)
                {
                    const uint8_t ik = kinds[q];
                    if (ik == WF_TOK_LPAREN || ik == WF_TOK_LBRACKET) pd += 1u;
                    else if (ik == WF_TOK_RPAREN || ik == WF_TOK_RBRACKET) { if (pd > 0u) pd -= 1u; }
                    else if (ik == WF_TOK_LBRACE) bd += 1u;
                    else if (ik == WF_TOK_RBRACE) { if (bd > 0u) bd -= 1u; }
                    else if (pd == 0u && bd == 0u && (ik == WF_TOK_COMMA || ik == WF_TOK_SEMI)) break;
                    q += 1u;
                }
            }
            if (q < tc && kinds[q] == WF_TOK_COMMA) q += 1u;
            else break;
        }
        const uint32_t stmt_end = (q < tc && kinds[q] == WF_TOK_SEMI) ? (q + 1u) : q;
        if (first_init_tok > p && first_init_tok < stmt_end)
        {
            wfk_b3_set_tag(tags, skip8, skip16, p, WFK_TAG_DECL_SKIP, first_init_tok - p);
            result = first_init_tok;
        }
        else
        {
            wfk_b3_set_tag(tags, skip8, skip16, p, WFK_TAG_DECL_SKIP, stmt_end - p);
            result = stmt_end;
        }
    }
    return result;
}

WFK_COLD_MOST
static uint32_t wfk_b3_handle_cast_cold(
    const WfkState* st, uint32_t unit_id, const uint8_t* kinds, const uint32_t* datas,
    uint64_t* vals64, uint8_t* skip8, uint16_t* skip16, uint8_t* tags, uint32_t p, uint32_t tc)
{
    uint32_t result;
    uint32_t te = p + 1u;
    uint32_t cty = wfk_parse_type_spec(st, kinds, datas, p + 1u, tc, &te, NULL, NULL);
    uint32_t q = te;
    while (q < tc && (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST || kinds[q] == WF_TOK_KW_RESTRICT || kinds[q] == WF_TOK_KW_VOLATILE))
    {
        if (kinds[q] == WF_TOK_STAR) cty = wf_ty_ptr(cty, 0u);
        q += 1u;
    }
    if (q < tc && kinds[q] == WF_TOK_LPAREN)
    {
        cty = wf_ty_fnptr(cty);
        for (uint32_t np = 0u; np < 2u && q < tc && kinds[q] == WF_TOK_LPAREN; np += 1u)
        {
            uint32_t d = 1u; q += 1u;
            while (q < tc && d > 0u) { if (kinds[q] == WF_TOK_LPAREN) d += 1u; else if (kinds[q] == WF_TOK_RPAREN) d -= 1u; q += 1u; }
        }
    }
    while (q < tc && kinds[q] == WF_TOK_LBRACKET)
    {
        cty = wf_ty_ptr(cty, 0u) | BUSTER_WF_TY_ARRAY;
        uint32_t d = 1u; q += 1u;
        while (q < tc && d > 0u) { if (kinds[q] == WF_TOK_LBRACKET) d += 1u; else if (kinds[q] == WF_TOK_RBRACKET) d -= 1u; q += 1u; }
    }
    if (q < tc && kinds[q] == WF_TOK_RPAREN)
    {
        const uint32_t after_rp = q + 1u;
        const uint32_t ccls = wfk_ty_to_cls(st->corpus, unit_id, cty);
        const uint32_t cform = (ccls >= WF_CTY_F32 && ccls <= WF_CTY_VEC) ? WF_CFORM_COLD : WF_CFORM_TEMP;
        vals64[p] = wfk_make_val64(st->corpus, unit_id, cty, 0, WF_REG_RAX, cform, false, 5u, 0u);
        if (after_rp < tc && kinds[after_rp] == WF_TOK_LBRACE)
        {
            uint32_t bq = after_rp + 1u, bd = 1u;
            while (bq < tc && bd > 0u) { if (kinds[bq] == WF_TOK_LBRACE) bd += 1u; else if (kinds[bq] == WF_TOK_RBRACE) bd -= 1u; bq += 1u; }
            wfk_b3_set_tag(tags, skip8, skip16, p, WFK_TAG_COMPLIT, bq - p);
            result = bq;
        }
        else
        {
            wfk_b3_set_tag(tags, skip8, skip16, p, WFK_TAG_CAST, after_rp - p);
            result = after_rp;
        }
    }
    else
    {
        result = p + 1u;
    }
    return result;
}

// Pure-register AVX-512 vpcompressb (merge-masked with last index -> idempotent, ZERO Zen 5 STLF stall!):
static inline __attribute__((always_inline)) uint64_t wfk_b3_stamp_run(
    const uint64_t* restrict cur_bind64, const uint32_t* restrict datas,
    uint64_t* restrict vals64, uint64_t* restrict qbuf, uint32_t pos, uint64_t run, __m512i v_iota64)
{
    uint64_t result;
    if (run == 0ULL)
    {
        result = 0ULL;
    }
    else
    {
        const uint32_t cnt = (uint32_t)__builtin_popcountll(run);
        const uint8_t last = (uint8_t)(63u - (uint32_t)__builtin_clzll(run));
        const __m512i v_comp = _mm512_mask_compress_epi8(_mm512_set1_epi8((char)last), (__mmask64)run, v_iota64);
        const uint32_t* const dbase = datas + pos;
        uint64_t* const vbase = vals64 + pos;
        uint64_t td_any = 0ULL;

        const __m128i lo128 = _mm512_castsi512_si128(v_comp);
        uint64_t q = (uint64_t)_mm_cvtsi128_si64(lo128);
        {
            const uint32_t i0 = (uint32_t)(q & 63u), i1 = (uint32_t)((q >> 8) & 63u);
            const uint32_t i2 = (uint32_t)((q >> 16) & 63u), i3 = (uint32_t)((q >> 24) & 63u);
            const uint64_t v0 = cur_bind64[dbase[i0]], v1 = cur_bind64[dbase[i1]];
            const uint64_t v2 = cur_bind64[dbase[i2]], v3 = cur_bind64[dbase[i3]];
            vbase[i0] = v0; vbase[i1] = v1; vbase[i2] = v2; vbase[i3] = v3;
            td_any |= v0 | v1 | v2 | v3;
        }
        if (cnt > 4u)
        {
            q >>= 32;
            const uint32_t i0 = (uint32_t)(q & 63u), i1 = (uint32_t)((q >> 8) & 63u);
            const uint32_t i2 = (uint32_t)((q >> 16) & 63u), i3 = (uint32_t)((q >> 24) & 63u);
            const uint64_t v0 = cur_bind64[dbase[i0]], v1 = cur_bind64[dbase[i1]];
            const uint64_t v2 = cur_bind64[dbase[i2]], v3 = cur_bind64[dbase[i3]];
            vbase[i0] = v0; vbase[i1] = v1; vbase[i2] = v2; vbase[i3] = v3;
            td_any |= v0 | v1 | v2 | v3;
        }
        if (cnt > 8u)
        {
            q = (uint64_t)_mm_extract_epi64(lo128, 1);
            const uint32_t i0 = (uint32_t)(q & 63u), i1 = (uint32_t)((q >> 8) & 63u);
            const uint32_t i2 = (uint32_t)((q >> 16) & 63u), i3 = (uint32_t)((q >> 24) & 63u);
            const uint64_t v0 = cur_bind64[dbase[i0]], v1 = cur_bind64[dbase[i1]];
            const uint64_t v2 = cur_bind64[dbase[i2]], v3 = cur_bind64[dbase[i3]];
            vbase[i0] = v0; vbase[i1] = v1; vbase[i2] = v2; vbase[i3] = v3;
            td_any |= v0 | v1 | v2 | v3;
            if (cnt > 12u)
            {
                q >>= 32;
                const uint32_t j0 = (uint32_t)(q & 63u), j1 = (uint32_t)((q >> 8) & 63u);
                const uint32_t j2 = (uint32_t)((q >> 16) & 63u), j3 = (uint32_t)((q >> 24) & 63u);
                const uint64_t u0 = cur_bind64[dbase[j0]], u1 = cur_bind64[dbase[j1]];
                const uint64_t u2 = cur_bind64[dbase[j2]], u3 = cur_bind64[dbase[j3]];
                vbase[j0] = u0; vbase[j1] = u1; vbase[j2] = u2; vbase[j3] = u3;
                td_any |= u0 | u1 | u2 | u3;
            }
        }
        if (__builtin_expect(cnt > 16u, 0))
        {
            _mm512_store_si512(qbuf, v_comp);
            for (uint32_t w = 2u; w * 8u < cnt; w += 1u)
            {
                uint64_t qw = qbuf[w];
                const uint32_t i0 = (uint32_t)(qw & 63u), i1 = (uint32_t)((qw >> 8) & 63u);
                const uint32_t i2 = (uint32_t)((qw >> 16) & 63u), i3 = (uint32_t)((qw >> 24) & 63u);
                const uint64_t v0 = cur_bind64[dbase[i0]], v1 = cur_bind64[dbase[i1]];
                const uint64_t v2 = cur_bind64[dbase[i2]], v3 = cur_bind64[dbase[i3]];
                vbase[i0] = v0; vbase[i1] = v1; vbase[i2] = v2; vbase[i3] = v3;
                td_any |= v0 | v1 | v2 | v3;
                qw >>= 32;
                const uint32_t j0 = (uint32_t)(qw & 63u), j1 = (uint32_t)((qw >> 8) & 63u);
                const uint32_t j2 = (uint32_t)((qw >> 16) & 63u), j3 = (uint32_t)((qw >> 24) & 63u);
                const uint64_t u0 = cur_bind64[dbase[j0]], u1 = cur_bind64[dbase[j1]];
                const uint64_t u2 = cur_bind64[dbase[j2]], u3 = cur_bind64[dbase[j3]];
                vbase[j0] = u0; vbase[j1] = u1; vbase[j2] = u2; vbase[j3] = u3;
                td_any |= u0 | u1 | u2 | u3;
            }
        }
        result = td_any;
    }
    return result;
}

static inline uint32_t wfk_b3_find_first_td(const uint64_t* vals64, uint32_t pos, uint64_t run)
{
    uint32_t result;
    bool done = false;
    while (run != 0ULL)
    {
        const uint32_t b = (uint32_t)__builtin_ctzll(run);
        run &= run - 1ULL;
        if ((int64_t)vals64[pos + b] < 0)
        {
            result = b;
            done = true;
            break;
        }
    }
    if (!done)
    {
        result = 64u;
    }
    return result;
}

typedef struct WfkB3Ctx WfkB3Ctx;
struct WfkB3Ctx
{
    uint32_t unit_id, tc, undo_sp, inner_cnt, home_used, home_lim, skip_until;
    int32_t frame_off;
    uint8_t top_bd;
    const uint8_t* kinds;
    const uint8_t* bdepths;
    const uint8_t* pdepths;
    const uint32_t* datas;
    uint64_t* vals64;
    uint8_t* skip8;
    uint16_t* skip16;
    uint8_t* tags;
};

WFK_COLD_MOST
static void wfk_b3_handle_chunk_cold(
    WfkState* st, WfkB3Ctx* B, uint32_t pos, uint32_t rem, uint64_t live,
    uint64_t m_events, uint64_t m_ord_id, uint64_t m_stmt_start, uint64_t m_decl_kw,
    uint64_t m_label_def, uint64_t m_kw_cast, bool pre_stamped_td)
{
    const WfkCorpus* const c = st->corpus;
    const uint8_t* const kinds = B->kinds;
    const uint8_t* const bdepths = B->bdepths;
    const uint8_t* const pdepths = B->pdepths;
    const uint32_t* const datas = B->datas;
    uint64_t* const vals64 = B->vals64;
    uint8_t* const skip8 = B->skip8;
    uint16_t* const skip16 = B->skip16;
    uint8_t* const tags = B->tags;
    const uint32_t tc = B->tc, unit_id = B->unit_id;
    const __m512i v_rbr = _mm512_set1_epi8((char)WF_TOK_RBRACE);
    const __m512i vk = _mm512_loadu_si512(kinds + pos);
    const __m512i v_bd = _mm512_loadu_si512(bdepths + pos);
    const __m512i v_iota64 = _mm512_set_epi8(
        63,62,61,60,59,58,57,56,55,54,53,52,51,50,49,48,
        47,46,45,44,43,42,41,40,39,38,37,36,35,34,33,32,
        31,30,29,28,27,26,25,24,23,22,21,20,19,18,17,16,
        15,14,13,12,11,10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);

    for (;;)
    {
        const uint32_t next_ev = (m_events != 0ULL) ? (uint32_t)__builtin_ctzll(m_events) : 64u;
        const uint64_t run = m_ord_id & (next_ev < 64u ? ((UINT64_C(1) << next_ev) - 1ULL) : UINT64_MAX);
        if (run != 0ULL)
        {
            m_ord_id ^= run;
            const uint64_t td_any = pre_stamped_td ? (UINT64_C(1) << 63)
                : wfk_b3_stamp_run(st->cur_bind64, datas, vals64, st->b3_qbuf, pos, run, v_iota64);
            pre_stamped_td = false;
            if (__builtin_expect((int64_t)td_any < 0, 0))
            {
                const uint32_t tb = wfk_b3_find_first_td(vals64, pos, run);
                const uint32_t tp = pos + tb;
                tags[tp] = WFK_TAG_TYPEDEF;
                uint32_t new_skip = tp + 1u;
                if (((m_stmt_start >> tb) & 1ULL) != 0ULL)
                {
                    new_skip = wfk_b3_handle_decl_cold(st, unit_id, kinds, bdepths, pdepths, datas, vals64, skip8, skip16, tags, tp, tc, &B->undo_sp, &B->inner_cnt, &B->home_used, B->home_lim, &B->frame_off);
                    B->top_bd = (B->inner_cnt != 0u && B->undo_sp > 0u) ? st->undo[B->undo_sp - 1u].bdepth : 0u;
                    if (B->top_bd > 1u) m_events |= _mm512_mask_cmpeq_epi8_mask(live, vk, v_rbr) & _mm512_cmplt_epu8_mask(v_bd, _mm512_set1_epi8((char)B->top_bd));
                }
                else if (tp > 0u && kinds[tp - 1u] == WF_TOK_LPAREN)
                {
                    const uint8_t pk = tp >= 2u ? kinds[tp - 2u] : WF_TOK_SEMI;
                    if (pk != WF_TOK_IDENT && pk != WF_TOK_RPAREN && pk != WF_TOK_RBRACKET && pk != WF_TOK_KW_IF && pk != WF_TOK_KW_WHILE && pk != WF_TOK_KW_FOR && pk != WF_TOK_KW_SWITCH && pk != WF_TOK_KW_SIZEOF && pk != WF_TOK_KW_ALIGNOF)
                        new_skip = wfk_b3_handle_cast_cold(st, unit_id, kinds, datas, vals64, skip8, skip16, tags, tp - 1u, tc);
                }
                if (new_skip > B->skip_until) B->skip_until = new_skip;
                if (B->skip_until >= pos + rem) break;
                const uint64_t after_m = B->skip_until > pos ? (~((UINT64_C(1) << (B->skip_until - pos)) - 1ULL)) : UINT64_MAX;
                m_ord_id = (m_ord_id | (run & after_m)) & after_m;
                m_events &= after_m;
                continue;
            }
        }
        pre_stamped_td = false;
        if (next_ev >= 64u) break;
        m_events &= m_events - 1ULL;
        const uint32_t p = pos + next_ev;
        const uint8_t k = kinds[p];
        if (k == WF_TOK_RBRACE)
        {
            const uint8_t cur_bd = bdepths[p];
            while (B->undo_sp > 0u && st->undo[B->undo_sp - 1u].bdepth > cur_bd)
            {
                B->undo_sp -= 1u;
                if (st->undo[B->undo_sp].bdepth > 1u) B->inner_cnt -= 1u;
                const uint32_t uid = st->undo[B->undo_sp].ident_id;
                st->cur_bind64[uid] = st->undo[B->undo_sp].prev_val64;
                st->cur_bind_ty[uid] = st->undo[B->undo_sp].prev_ty;
            }
            B->top_bd = (B->inner_cnt != 0u && B->undo_sp > 0u) ? st->undo[B->undo_sp - 1u].bdepth : 0u;
            continue;
        }
        uint32_t new_skip = p + 1u;
        if (((m_label_def >> next_ev) & 1ULL) != 0ULL) { wfk_b3_set_tag(tags, skip8, skip16, p, WFK_TAG_LABEL_DEF, 2u); new_skip = p + 2u; }
        else if (((m_kw_cast >> next_ev) & 1ULL) != 0ULL) { new_skip = wfk_b3_handle_cast_cold(st, unit_id, kinds, datas, vals64, skip8, skip16, tags, p, tc); }
        else if (k == WF_TOK_KW_FOR)
        {
            if (p + 2u < tc && kinds[p + 1u] == WF_TOK_LPAREN)
            {
                const uint32_t dp = p + 2u; const uint8_t dk = kinds[dp];
                if (wfk_is_type_kw(dk) || (dk == WF_TOK_IDENT && datas[dp] <= st->max_ident_id && (int64_t)st->cur_bind64[datas[dp]] < 0))
                {
                    new_skip = wfk_b3_handle_decl_cold(st, unit_id, kinds, bdepths, pdepths, datas, vals64, skip8, skip16, tags, dp, tc, &B->undo_sp, &B->inner_cnt, &B->home_used, B->home_lim, &B->frame_off);
                    B->top_bd = (B->inner_cnt != 0u && B->undo_sp > 0u) ? st->undo[B->undo_sp - 1u].bdepth : 0u;
                    if (B->top_bd > 1u) m_events |= _mm512_mask_cmpeq_epi8_mask(live, vk, v_rbr) & _mm512_cmplt_epu8_mask(v_bd, _mm512_set1_epi8((char)B->top_bd));
                }
            }
        }
        else if (((m_stmt_start & m_decl_kw) >> next_ev) & 1ULL)
        {
            new_skip = wfk_b3_handle_decl_cold(st, unit_id, kinds, bdepths, pdepths, datas, vals64, skip8, skip16, tags, p, tc, &B->undo_sp, &B->inner_cnt, &B->home_used, B->home_lim, &B->frame_off);
            B->top_bd = (B->inner_cnt != 0u && B->undo_sp > 0u) ? st->undo[B->undo_sp - 1u].bdepth : 0u;
            if (B->top_bd > 1u) m_events |= _mm512_mask_cmpeq_epi8_mask(live, vk, v_rbr) & _mm512_cmplt_epu8_mask(v_bd, _mm512_set1_epi8((char)B->top_bd));
        }
        else if (k == WF_TOK_KW_STATIC_ASSERT || k == WF_TOK_KW_ASM)
        {
            uint32_t q = p + 1u;
            while (q < tc && kinds[q] != WF_TOK_SEMI)
            {
                if (kinds[q] == WF_TOK_LPAREN) { uint32_t d = 1u; q += 1u; while (q < tc && d > 0u) { if (kinds[q] == WF_TOK_LPAREN) d += 1u; else if (kinds[q] == WF_TOK_RPAREN) d -= 1u; q += 1u; } continue; }
                q += 1u;
            }
            if (q < tc && kinds[q] == WF_TOK_SEMI) q += 1u;
            wfk_b3_set_tag(tags, skip8, skip16, p, (k == WF_TOK_KW_ASM) ? WFK_TAG_ASM : WFK_TAG_DECL_SKIP, q - p);
            new_skip = q;
        }
        else if (p + 1u < tc && kinds[p + 1u] == WF_TOK_LPAREN)
        {
            uint32_t q = p + 2u, d = 1u;
            while (q < tc && d > 0u) { if (kinds[q] == WF_TOK_LPAREN) d += 1u; else if (kinds[q] == WF_TOK_RPAREN) d -= 1u; q += 1u; }
            uint32_t val = 8u;
            if (k != WF_TOK_KW_BUILTIN_VA_ARG && p + 2u < q)
            {
                const uint32_t in = p + 2u; const uint8_t ik = kinds[in];
                if (wfk_is_type_kw(ik) || (ik == WF_TOK_IDENT && datas[in] <= st->max_ident_id && (int64_t)st->cur_bind64[datas[in]] < 0))
                {
                    uint32_t te = in;
                    uint32_t ty = wfk_parse_type_spec(st, kinds, datas, in, q - 1u, &te, NULL, NULL);
                    while (te < q - 1u && kinds[te] == WF_TOK_STAR) { ty = wf_ty_ptr(ty, 0u); te += 1u; }
                    val = wfk_ty_size_bytes(c, unit_id, ty);
                }
                else if (ik == WF_TOK_IDENT && datas[in] <= st->max_ident_id) val = wfk_ty_size_bytes(c, unit_id, st->cur_bind_ty[datas[in]]);
            }
            vals64[p] = wfk_val64_pack((int32_t)val, WF_REG_RBP, WF_CFORM_IMM, WF_CTY_U64, WF_CTY_U64, 0u, 5u, 0u);
            wfk_b3_set_tag(tags, skip8, skip16, p, WFK_TAG_SIZEOF_C, q - p);
            new_skip = q;
        }
        if (new_skip > B->skip_until)
        {
            B->skip_until = new_skip;
            if (B->skip_until >= pos + rem) break;
            const uint64_t after_m = ~((UINT64_C(1) << (B->skip_until - pos)) - 1ULL);
            m_events &= after_m;
            m_ord_id &= after_m;
        }
    }
}

static void wfk_run_b3_func(WfkState* st, uint32_t fi, bool refcount_homes)
{
    const WfkCorpus* const c = st->corpus;
    const WfRecFunc* const fn = &c->funcs[fi];
    wfk_load_unit_syms(st, fn->unit_id);

    const uint32_t s0 = c->fn_soa_start[fi], tc = fn->tok_count;
    const uint8_t* const restrict kinds = c->tok_kind + s0;
    const uint8_t* const restrict bdepths = c->tok_bdepth + s0;
    const uint8_t* const restrict pdepths = c->tok_pdepth + s0;
    const uint32_t* const restrict datas = c->tok_data + s0;
    uint64_t* const restrict vals64 = st->tok_val64 + s0;
    uint8_t* const restrict skip8 = st->tok_skip8 + s0;
    uint16_t* const restrict skip16 = st->tok_skip16 + s0;
    uint8_t* const restrict tags = st->tok_b3_tag + s0;
    uint64_t* const restrict b3_qbuf = st->b3_qbuf;

    st->cur_addr_gen += 1u;
    if (st->cur_addr_gen == 0u) { memset(st->addr_gen, 0, (size_t)(st->max_ident_id + 4u) * sizeof(uint16_t)); st->cur_addr_gen = 1u; }
    if (refcount_homes)
    {
        st->cur_ref_gen += 1u;
        if (st->cur_ref_gen == 0u) { memset(st->ref_gen, 0, (size_t)(st->max_ident_id + 4u) * sizeof(uint16_t)); st->cur_ref_gen = 1u; }
    }

    // Pass 1: 64-wide AVX-512 &ident scan + zero-STLF sparse literal vals64 stamping + tag zeroing!
    const __m512i v_amp = _mm512_set1_epi8((char)WF_TOK_AMP);
    const __m512i v_ident = _mm512_set1_epi8((char)WF_TOK_IDENT);
    const __m512i v_lit_lo = _mm512_set1_epi8((char)WF_TOK_INT);
    const __m512i v_lit_hi = _mm512_set1_epi8((char)WF_TOK_FLOAT);
    const __m512i v_zero = _mm512_setzero_si512();
    const __m512i v_iota64 = _mm512_set_epi8(
        63,62,61,60,59,58,57,56,55,54,53,52,51,50,49,48,
        47,46,45,44,43,42,41,40,39,38,37,36,35,34,33,32,
        31,30,29,28,27,26,25,24,23,22,21,20,19,18,17,16,
        15,14,13,12,11,10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);

    uint8_t prev_tail = WF_TOK_SEMI;
    for (uint32_t pos = 0u; pos < tc; pos += 64u)
    {
        const uint32_t rem = tc - pos < 64u ? tc - pos : 64u;
        const __mmask64 live = _bzhi_u64(UINT64_MAX, rem);
        const __m512i vk = _mm512_loadu_si512(kinds + pos);
        _mm512_mask_storeu_epi8(tags + pos, live, v_zero);
        const __mmask64 m_id = _mm512_mask_cmpeq_epi8_mask(live, vk, v_ident);
        const __mmask64 m_amp = _mm512_mask_cmpeq_epi8_mask(live, vk, v_amp);
        uint64_t m_lit = live & _mm512_cmpge_epu8_mask(vk, v_lit_lo) & _mm512_cmple_epu8_mask(vk, v_lit_hi);

        if (m_lit != 0ULL)
        {
            const uint8_t* const kb = kinds + pos;
            const uint32_t* const db = datas + pos;
            uint64_t* const vb = vals64 + pos;
            do
            {
                const uint32_t b = (uint32_t)__builtin_ctzll(m_lit);
                m_lit &= m_lit - 1ULL;
                vb[b] = wfk_tok_lit_hi64[kb[b]] | (uint64_t)db[b];
            } while (m_lit != 0ULL);
        }

        uint64_t m_taken = m_id & ((m_amp << 1) | (prev_tail == WF_TOK_AMP ? 1ULL : 0ULL));
        if (__builtin_expect(m_taken != 0ULL, 0))
        {
            do
            {
                const uint32_t b = (uint32_t)__builtin_ctzll(m_taken); m_taken &= m_taken - 1ULL;
                const uint32_t id = datas[pos + b];
                if (id <= st->max_ident_id) st->addr_gen[id] = st->cur_addr_gen;
            } while (m_taken != 0ULL);
        }
        if (refcount_homes)
        {
            uint64_t mr = m_id;
            while (mr != 0ULL)
            {
                const uint32_t b = (uint32_t)__builtin_ctzll(mr); mr &= mr - 1ULL;
                const uint32_t id = datas[pos + b];
                if (id <= st->max_ident_id)
                {
                    if (st->ref_gen[id] != st->cur_ref_gen) { st->ref_gen[id] = st->cur_ref_gen; st->ref_cnt[id] = 1u; }
                    else st->ref_cnt[id] += 1u;
                }
            }
        }
        prev_tail = kinds[pos + rem - 1u];
    }

    WfkB3Ctx B = {
        .unit_id = fn->unit_id, .tc = tc, .undo_sp = 0u, .inner_cnt = 0u, .home_used = 0u,
        .home_lim = tc > 32u ? 5u : 4u, .skip_until = 0u, .frame_off = -48, .top_bd = 0u,
        .kinds = kinds, .bdepths = bdepths, .pdepths = pdepths, .datas = datas,
        .vals64 = vals64, .skip8 = skip8, .skip16 = skip16, .tags = tags,
    };

    if (!refcount_homes)
    {
        for (uint32_t a = 0u; a < fn->nparams; a += 1u)
            wfk_b3_bind_local(st, fn->unit_id, &B.undo_sp, &B.inner_cnt, fn->param_ids[a], fn->param_tys[a], 1u, 0u, false, false, &B.home_used, B.home_lim, &B.frame_off);
    }
    else
    {
        uint32_t top_ids[5] = { 0 }, top_cnt[5] = { 0 };
        for (uint32_t a = 0u; a < fn->nparams; a += 1u)
        {
            const uint32_t id = fn->param_ids[a], ty = fn->param_tys[a];
            const bool sc = (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY)) == 0u && !wf_ty_is_float(ty) && !wf_ty_is_ldouble(ty) && !wf_ty_is_i128(ty);
            if (id <= st->max_ident_id && sc && st->addr_gen[id] != st->cur_addr_gen)
            {
                const uint32_t rc = st->ref_gen[id] == st->cur_ref_gen ? st->ref_cnt[id] : 0u;
                uint32_t mk = 0u;
                for (uint32_t k = 1u; k < B.home_lim; k += 1u) if (top_cnt[k] < top_cnt[mk]) mk = k;
                if (rc > top_cnt[mk]) { top_cnt[mk] = rc; top_ids[mk] = id; }
            }
        }
        for (uint32_t a = 0u; a < fn->nparams; a += 1u)
        {
            const uint32_t id = fn->param_ids[a];
            bool pick = false;
            for (uint32_t k = 0u; k < B.home_lim; k += 1u) if (top_ids[k] == id && id != 0u) pick = true;
            uint32_t dh = pick ? B.home_used : B.home_lim;
            wfk_b3_bind_local(st, fn->unit_id, &B.undo_sp, &B.inner_cnt, id, fn->param_tys[a], 1u, 0u, false, false, &dh, B.home_lim, &B.frame_off);
            if (pick) B.home_used = dh;
        }
    }

    const __m512i v_semi = _mm512_set1_epi8((char)WF_TOK_SEMI);
    const __m512i v_lbr = _mm512_set1_epi8((char)WF_TOK_LBRACE);
    const __m512i v_rbr = _mm512_set1_epi8((char)WF_TOK_RBRACE);
    const __m512i v_col = _mm512_set1_epi8((char)WF_TOK_COLON);
    const __m512i v_lp = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    const __m512i v_dot = _mm512_set1_epi8((char)WF_TOK_DOT);
    const __m512i v_arr = _mm512_set1_epi8((char)WF_TOK_ARROW);
    const __m512i v_goto = _mm512_set1_epi8((char)WF_TOK_KW_GOTO);
    const __m512i v_sizeof = _mm512_set1_epi8((char)WF_TOK_KW_SIZEOF);
    const __m512i v_alignof = _mm512_set1_epi8((char)WF_TOK_KW_ALIGNOF);
    const __m512i v_asm = _mm512_set1_epi8((char)WF_TOK_KW_ASM);
    const __m512i v_off = _mm512_set1_epi8((char)WF_TOK_KW_BUILTIN_OFFSETOF);
    const __m512i v_vaarg = _mm512_set1_epi8((char)WF_TOK_KW_BUILTIN_VA_ARG);
    const __m512i v_stassert = _mm512_set1_epi8((char)WF_TOK_KW_STATIC_ASSERT);
    const __m512i v_for = _mm512_set1_epi8((char)WF_TOK_KW_FOR);
    const __m512i v_star = _mm512_set1_epi8((char)WF_TOK_STAR);

    for (uint32_t pos = 0u; pos < tc; pos += 64u)
    {
        const uint32_t rem = tc - pos < 64u ? tc - pos : 64u;
        if (B.skip_until >= pos + rem) continue;
        const __mmask64 live = _bzhi_u64(UINT64_MAX, rem) & (B.skip_until > pos ? (~((UINT64_C(1) << (B.skip_until - pos)) - 1ULL)) : UINT64_MAX);
        const __m512i vk = _mm512_loadu_si512(kinds + pos);
        const __m512i vk_prev = _mm512_loadu_si512(kinds + pos - 1);
        const __m512i vk_next = _mm512_loadu_si512(kinds + pos + 1);
        const __m512i vk_n2 = _mm512_loadu_si512(kinds + pos + 2);
        const __m512i vk_n3 = _mm512_loadu_si512(kinds + pos + 3);

        const __mmask64 m_id = _mm512_mask_cmpeq_epi8_mask(live, vk, v_ident);
        const __mmask64 m_rbr_ev = (B.top_bd > 1u)
            ? (_mm512_mask_cmpeq_epi8_mask(live, vk, v_rbr) & _mm512_cmplt_epu8_mask(_mm512_loadu_si512(bdepths + pos), _mm512_set1_epi8((char)B.top_bd)))
            : 0ULL;
        const __mmask64 m_lp = _mm512_mask_cmpeq_epi8_mask(live, vk, v_lp);
        const __mmask64 m_decl_kw = live & wfk_decl_kw_mask64(vk);

        const __mmask64 m_prev_delim =
            _mm512_cmpeq_epi8_mask(vk_prev, v_semi) | _mm512_cmpeq_epi8_mask(vk_prev, v_lbr) |
            _mm512_cmpeq_epi8_mask(vk_prev, v_rbr) | _mm512_cmpeq_epi8_mask(vk_prev, v_col);
        const __mmask64 m_stmt_start = live & (m_prev_delim | (pos == 0u ? 1ULL : 0ULL));

        const __mmask64 m_non_ord_prev =
            _mm512_cmpeq_epi8_mask(vk_prev, v_dot) | _mm512_cmpeq_epi8_mask(vk_prev, v_arr) |
            _mm512_cmpeq_epi8_mask(vk_prev, v_goto) |
            (_mm512_cmpge_epu8_mask(vk_prev, _mm512_set1_epi8((char)WF_TOK_KW_STRUCT)) &
             _mm512_cmple_epu8_mask(vk_prev, _mm512_set1_epi8((char)WF_TOK_KW_ENUM)));
        const __mmask64 m_label_def = m_stmt_start & m_id & _mm512_mask_cmpeq_epi8_mask(live, vk_next, v_col);
        const __mmask64 m_for_ev = _mm512_mask_cmpeq_epi8_mask(live, vk, v_for) &
            _mm512_cmpeq_epi8_mask(vk_next, v_lp) &
            (wfk_decl_kw_mask64(vk_n2) | (_mm512_cmpeq_epi8_mask(vk_n2, v_ident) &
                (_mm512_cmpeq_epi8_mask(vk_n3, v_ident) | _mm512_cmpeq_epi8_mask(vk_n3, v_star))));
        const __mmask64 m_special_kw =
            _mm512_mask_cmpeq_epi8_mask(live, vk, v_sizeof) | _mm512_mask_cmpeq_epi8_mask(live, vk, v_alignof) |
            _mm512_mask_cmpeq_epi8_mask(live, vk, v_asm) | _mm512_mask_cmpeq_epi8_mask(live, vk, v_off) |
            _mm512_mask_cmpeq_epi8_mask(live, vk, v_vaarg) | _mm512_mask_cmpeq_epi8_mask(live, vk, v_stassert) |
            m_for_ev;
        const __mmask64 m_kw_cast = m_lp & wfk_decl_kw_mask64(vk_next);

        const uint64_t m_events = m_rbr_ev | (m_stmt_start & m_decl_kw) | m_label_def | m_special_kw | m_kw_cast;
        const uint64_t m_ord_id = m_id & ~(m_non_ord_prev | m_label_def);

        if (__builtin_expect(m_events == 0ULL, 1))
        {
            const uint64_t td_any = wfk_b3_stamp_run(st->cur_bind64, datas, vals64, b3_qbuf, pos, m_ord_id, v_iota64);
            if (__builtin_expect((int64_t)td_any >= 0, 1)) continue;
            wfk_b3_handle_chunk_cold(st, &B, pos, rem, live, 0ULL, m_ord_id, m_stmt_start, m_decl_kw, m_label_def, m_kw_cast, true);
            continue;
        }
        wfk_b3_handle_chunk_cold(st, &B, pos, rem, live, m_events, m_ord_id, m_stmt_start, m_decl_kw, m_label_def, m_kw_cast, false);
    }
    while (B.undo_sp > 0u)
    {
        B.undo_sp -= 1u;
        const uint32_t uid = st->undo[B.undo_sp].ident_id;
        st->cur_bind64[uid] = st->undo[B.undo_sp].prev_val64;
        st->cur_bind_ty[uid] = st->undo[B.undo_sp].prev_ty;
    }
    st->fn_ranges[fi].nlocals = B.home_used + (uint32_t)((-48 - B.frame_off) / 8);
}

static void wfk_pass_b3(WfkState* st, bool refcount_homes)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    for (uint32_t i = 0u; i < nf; i += 1u) if (st->fn_covered[i] != 0u) wfk_run_b3_func(st, i, refcount_homes);
}

// ============================================================================
// 6. Pass B3b — Pure 64-wide AVX-512 cls[] + skip8[] + packed cs16[] (~0.8 cyc/tok!)
// ============================================================================

static uint8_t wfk_b3b_base_lut[256] __attribute__((aligned(64)));
static uint8_t wfk_b3b_ends_val_lut[256] __attribute__((aligned(64)));
static uint8_t wfk_b3b_tag_cls_lut[16] __attribute__((aligned(64)));
static __m512i wfk_b3b_pack_lo, wfk_b3b_pack_hi;

static void wfk_init_b3b_tables(void)
{
    memset(wfk_tok_lit_hi64, 0, sizeof(wfk_tok_lit_hi64));
    wfk_tok_lit_hi64[WF_TOK_INT] = wfk_val64_pack(0, WF_REG_RBP, WF_CFORM_IMM, WF_CTY_I32, WF_CTY_I32, 0u, 5u, 0u);
    wfk_tok_lit_hi64[WF_TOK_CHAR] = wfk_val64_pack(0, WF_REG_RBP, WF_CFORM_IMM, WF_CTY_I32, WF_CTY_I32, 0u, 5u, 0u);
    wfk_tok_lit_hi64[WF_TOK_INT64] = wfk_val64_pack(0, WF_REG_RBP, WF_CFORM_IMM, WF_CTY_I64, WF_CTY_I64, 0u, 5u, 0u);
    wfk_tok_lit_hi64[WF_TOK_FLOAT] = wfk_val64_pack(0, WF_REG_RBP, WF_CFORM_COLD, WF_CTY_F64, WF_CTY_F64, 0u, 5u, 0u);
    wfk_tok_lit_hi64[WF_TOK_STR] = wfk_val64_pack(0, WF_REG_RBP, WF_CFORM_GLOBAL, WF_CTY_PTR, WF_CTY_U8, 0u, 5u, 0u);

    uint8_t plo[64], phi[64];
    for (uint32_t i = 0u; i < 32u; i += 1u)
    {
        plo[2u * i] = (uint8_t)i; plo[2u * i + 1u] = (uint8_t)(64u + i);
        phi[2u * i] = (uint8_t)(32u + i); phi[2u * i + 1u] = (uint8_t)(96u + i);
    }
    wfk_b3b_pack_lo = _mm512_loadu_si512(plo);
    wfk_b3b_pack_hi = _mm512_loadu_si512(phi);

    memset(wfk_b3b_base_lut, WFK_CLS_SKIP, sizeof(wfk_b3b_base_lut));
    memset(wfk_b3b_ends_val_lut, 0, sizeof(wfk_b3b_ends_val_lut));
    wfk_b3b_base_lut[WF_TOK_IDENT] = WFK_CLS_IDENT;
    wfk_b3b_base_lut[WF_TOK_INT] = WFK_CLS_INT; wfk_b3b_base_lut[WF_TOK_CHAR] = WFK_CLS_INT;
    wfk_b3b_base_lut[WF_TOK_INT64] = WFK_CLS_INT64; wfk_b3b_base_lut[WF_TOK_FLOAT] = WFK_CLS_FLOAT; wfk_b3b_base_lut[WF_TOK_STR] = WFK_CLS_STR;
    wfk_b3b_base_lut[WF_TOK_LPAREN] = WFK_CLS_LPAREN_GROUP; wfk_b3b_base_lut[WF_TOK_RPAREN] = WFK_CLS_RPAREN;
    wfk_b3b_base_lut[WF_TOK_LBRACE] = WFK_CLS_LBRACE; wfk_b3b_base_lut[WF_TOK_RBRACE] = WFK_CLS_RBRACE;
    wfk_b3b_base_lut[WF_TOK_LBRACKET] = WFK_CLS_LBRACKET; wfk_b3b_base_lut[WF_TOK_RBRACKET] = WFK_CLS_RBRACKET;
    wfk_b3b_base_lut[WF_TOK_SEMI] = WFK_CLS_SEMI; wfk_b3b_base_lut[WF_TOK_COMMA] = WFK_CLS_COMMA;
    wfk_b3b_base_lut[WF_TOK_COLON] = WFK_CLS_COLON; wfk_b3b_base_lut[WF_TOK_QUESTION] = WFK_CLS_QUESTION;
    wfk_b3b_base_lut[WF_TOK_DOT] = WFK_CLS_DOT; wfk_b3b_base_lut[WF_TOK_ARROW] = WFK_CLS_ARROW;
    wfk_b3b_base_lut[WF_TOK_BITNOT] = WFK_CLS_BNOT; wfk_b3b_base_lut[WF_TOK_LNOT] = WFK_CLS_LNOT;
    for (uint32_t i = 0u; i <= 10u; i += 1u) wfk_b3b_base_lut[WF_TOK_ASSIGN + i] = (uint8_t)(WFK_CLS_ASSIGN + i);
    wfk_b3b_base_lut[WF_TOK_LOR] = WFK_CLS_LOR; wfk_b3b_base_lut[WF_TOK_LAND] = WFK_CLS_LAND;
    wfk_b3b_base_lut[WF_TOK_BITOR] = WFK_CLS_BOR; wfk_b3b_base_lut[WF_TOK_BITXOR] = WFK_CLS_BXOR;
    wfk_b3b_base_lut[WF_TOK_AMP] = WFK_CLS_BAND; wfk_b3b_base_lut[WF_TOK_EQ] = WFK_CLS_EQ; wfk_b3b_base_lut[WF_TOK_NE] = WFK_CLS_NE;
    wfk_b3b_base_lut[WF_TOK_LT] = WFK_CLS_LT; wfk_b3b_base_lut[WF_TOK_LE] = WFK_CLS_LE;
    wfk_b3b_base_lut[WF_TOK_GT] = WFK_CLS_GT; wfk_b3b_base_lut[WF_TOK_GE] = WFK_CLS_GE;
    wfk_b3b_base_lut[WF_TOK_SHL] = WFK_CLS_SHL; wfk_b3b_base_lut[WF_TOK_SHR] = WFK_CLS_SHR;
    wfk_b3b_base_lut[WF_TOK_PLUS] = WFK_CLS_ADD; wfk_b3b_base_lut[WF_TOK_MINUS] = WFK_CLS_SUB;
    wfk_b3b_base_lut[WF_TOK_STAR] = WFK_CLS_MUL; wfk_b3b_base_lut[WF_TOK_SLASH] = WFK_CLS_DIV; wfk_b3b_base_lut[WF_TOK_PERCENT] = WFK_CLS_MOD;
    wfk_b3b_base_lut[WF_TOK_INC] = WFK_CLS_POST_INC; wfk_b3b_base_lut[WF_TOK_DEC] = WFK_CLS_POST_DEC;
    wfk_b3b_base_lut[WF_TOK_KW_IF] = WFK_CLS_IF; wfk_b3b_base_lut[WF_TOK_KW_ELSE] = WFK_CLS_ELSE;
    wfk_b3b_base_lut[WF_TOK_KW_WHILE] = WFK_CLS_WHILE; wfk_b3b_base_lut[WF_TOK_KW_FOR] = WFK_CLS_FOR;
    wfk_b3b_base_lut[WF_TOK_KW_DO] = WFK_CLS_DO; wfk_b3b_base_lut[WF_TOK_KW_SWITCH] = WFK_CLS_SWITCH;
    wfk_b3b_base_lut[WF_TOK_KW_CASE] = WFK_CLS_CASE; wfk_b3b_base_lut[WF_TOK_KW_DEFAULT] = WFK_CLS_DEFAULT;
    wfk_b3b_base_lut[WF_TOK_KW_RETURN] = WFK_CLS_RETURN; wfk_b3b_base_lut[WF_TOK_KW_BREAK] = WFK_CLS_BREAK;
    wfk_b3b_base_lut[WF_TOK_KW_CONTINUE] = WFK_CLS_CONTINUE; wfk_b3b_base_lut[WF_TOK_KW_GOTO] = WFK_CLS_GOTO;
    wfk_b3b_base_lut[WF_TOK_KW_SIZEOF] = WFK_CLS_SIZEOF_EXPR;
    for (uint32_t kw = WF_TOK_KW_BUILTIN_VA_START; kw <= WF_TOK_KW_LAST; kw += 1u) wfk_b3b_base_lut[kw] = WFK_CLS_BUILTIN_CALL;

    wfk_b3b_ends_val_lut[WF_TOK_IDENT] = 1u; wfk_b3b_ends_val_lut[WF_TOK_INT] = 1u; wfk_b3b_ends_val_lut[WF_TOK_CHAR] = 1u;
    wfk_b3b_ends_val_lut[WF_TOK_INT64] = 1u; wfk_b3b_ends_val_lut[WF_TOK_FLOAT] = 1u; wfk_b3b_ends_val_lut[WF_TOK_STR] = 1u;
    wfk_b3b_ends_val_lut[WF_TOK_RBRACKET] = 1u; wfk_b3b_ends_val_lut[WF_TOK_RPAREN] = 2u;

    wfk_b3b_tag_cls_lut[WFK_TAG_TYPEDEF] = WFK_CLS_SKIP; wfk_b3b_tag_cls_lut[WFK_TAG_CAST] = WFK_CLS_CAST;
    wfk_b3b_tag_cls_lut[WFK_TAG_SIZEOF_C] = WFK_CLS_SIZEOF_C; wfk_b3b_tag_cls_lut[WFK_TAG_DECL_SKIP] = WFK_CLS_DECL_SKIP;
    wfk_b3b_tag_cls_lut[WFK_TAG_COMPLIT] = WFK_CLS_COMPLIT; wfk_b3b_tag_cls_lut[WFK_TAG_ASM] = WFK_CLS_ASM;
    wfk_b3b_tag_cls_lut[WFK_TAG_LABEL_DEF] = WFK_CLS_LABEL_DEF; wfk_b3b_tag_cls_lut[WFK_TAG_BIG_SKIP] = WFK_CLS_BIG_SKIP;
}

static inline __m512i wfk_lut256_vpermb(__m512i idx, const uint8_t lut[256])
{
    const __m512i t0 = _mm512_load_si512(lut + 0), t1 = _mm512_load_si512(lut + 64), t2 = _mm512_load_si512(lut + 128);
    const __m512i lo = _mm512_permutex2var_epi8(t0, idx, t1);
    return _mm512_mask_permutexvar_epi8(lo, _mm512_cmpge_epu8_mask(idx, _mm512_set1_epi8((char)128)), idx, t2);
}

static void wfk_pass_b3b(WfkState* st)
{
    const WfkCorpus* const c = st->corpus;
    const uint32_t nf = c->hdr.n_funcs;
    const __m512i v_id = _mm512_set1_epi8((char)WF_TOK_IDENT), v_lp = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    const __m512i v_rp = _mm512_set1_epi8((char)WF_TOK_RPAREN), v_rb = _mm512_set1_epi8((char)WF_TOK_RBRACKET);
    const __m512i v_lbr = _mm512_set1_epi8((char)WF_TOK_LBRACE), v_rbr = _mm512_set1_epi8((char)WF_TOK_RBRACE);
    const __m512i v_semi = _mm512_set1_epi8((char)WF_TOK_SEMI), v_col = _mm512_set1_epi8((char)WF_TOK_COLON);
    const __m512i v_dot = _mm512_set1_epi8((char)WF_TOK_DOT), v_arr = _mm512_set1_epi8((char)WF_TOK_ARROW);
    const __m512i v_goto = _mm512_set1_epi8((char)WF_TOK_KW_GOTO), v_else = _mm512_set1_epi8((char)WF_TOK_KW_ELSE);
    const __m512i v_if = _mm512_set1_epi8((char)WF_TOK_KW_IF), v_while = _mm512_set1_epi8((char)WF_TOK_KW_WHILE);
    const __m512i v_def = _mm512_set1_epi8((char)WF_TOK_KW_DEFAULT);
    const __m512i v_star = _mm512_set1_epi8((char)WF_TOK_STAR), v_amp = _mm512_set1_epi8((char)WF_TOK_AMP);
    const __m512i v_plus = _mm512_set1_epi8((char)WF_TOK_PLUS), v_minus = _mm512_set1_epi8((char)WF_TOK_MINUS);
    const __m512i v_inc = _mm512_set1_epi8((char)WF_TOK_INC), v_dec = _mm512_set1_epi8((char)WF_TOK_DEC);
    const __m512i v_land = _mm512_set1_epi8((char)WF_TOK_LAND), v_skip = _mm512_set1_epi8((char)WFK_CLS_SKIP);
    const __m512i v_one = _mm512_set1_epi8(1), v_two = _mm512_set1_epi8(2);
    const __m512i v_tag_lut = _mm512_broadcast_i32x4(_mm_load_si128((const __m128i*)wfk_b3b_tag_cls_lut));
    const __m512i v_plo = wfk_b3b_pack_lo, v_phi = wfk_b3b_pack_hi;

    for (uint32_t fi = 0u; fi < nf; fi += 1u)
    {
        if (st->fn_covered[fi] == 0u) continue;
        const uint32_t s0 = c->fn_soa_start[fi], tc = c->funcs[fi].tok_count;
        const uint8_t* const kinds = c->tok_kind + s0;
        const uint8_t* const tags = st->tok_b3_tag + s0;
        uint8_t* const cls = st->tok_cls + s0;
        uint8_t* const skip8 = st->tok_skip8 + s0;
        uint16_t* const cs16 = st->tok_cs16 + s0;

        for (uint32_t pos = 0u; pos < tc; pos += 64u)
        {
            const __m512i vk = _mm512_loadu_si512(kinds + pos);
            const __m512i vk_prev = _mm512_loadu_si512(kinds + pos - 1);
            const __m512i vk_next = _mm512_loadu_si512(kinds + pos + 1);
            const __m512i vt = _mm512_loadu_si512(tags + pos);

            __m512i vc = wfk_lut256_vpermb(vk, wfk_b3b_base_lut);
            const __mmask64 m_id = _mm512_cmpeq_epi8_mask(vk, v_id);
            const __mmask64 m_skip_prev = _mm512_cmpeq_epi8_mask(vk_prev, v_dot) | _mm512_cmpeq_epi8_mask(vk_prev, v_arr) |
                _mm512_cmpeq_epi8_mask(vk_prev, v_goto) |
                (_mm512_cmpge_epu8_mask(vk_prev, _mm512_set1_epi8((char)WF_TOK_KW_STRUCT)) & _mm512_cmple_epu8_mask(vk_prev, _mm512_set1_epi8((char)WF_TOK_KW_ENUM)));
            vc = _mm512_mask_mov_epi8(vc, m_id & m_skip_prev, v_skip);

            const __mmask64 m_lp = _mm512_cmpeq_epi8_mask(vk, v_lp);
            const __mmask64 m_prev_call = _mm512_cmpeq_epi8_mask(vk_prev, v_id) | _mm512_cmpeq_epi8_mask(vk_prev, v_rp) |
                _mm512_cmpeq_epi8_mask(vk_prev, v_rb) |
                (_mm512_cmpge_epu8_mask(vk_prev, _mm512_set1_epi8((char)WF_TOK_KW_BUILTIN_VA_START)) & _mm512_cmple_epu8_mask(vk_prev, _mm512_set1_epi8((char)WF_TOK_KW_LAST)));
            vc = _mm512_mask_mov_epi8(vc, m_lp & m_prev_call, _mm512_set1_epi8((char)WFK_CLS_LPAREN_CALL));
            vc = _mm512_mask_mov_epi8(vc, m_lp & _mm512_cmpeq_epi8_mask(vk_next, v_lbr), _mm512_set1_epi8((char)WFK_CLS_LPAREN_STMT));

            const __mmask64 m_next_else = _mm512_cmpeq_epi8_mask(vk_next, v_else);
            vc = _mm512_mask_mov_epi8(vc, _mm512_cmpeq_epi8_mask(vk, v_semi) & m_next_else, _mm512_set1_epi8((char)WFK_CLS_SEMI_ELSE));
            vc = _mm512_mask_mov_epi8(vc, _mm512_cmpeq_epi8_mask(vk, v_rbr) & m_next_else, _mm512_set1_epi8((char)WFK_CLS_RBRACE_ELSE));

            const __m512i pev = wfk_lut256_vpermb(vk_prev, wfk_b3b_ends_val_lut);
            const __mmask64 m_want = _mm512_cmpeq_epi8_mask(pev, _mm512_setzero_si512());
            const __mmask64 m_arp = _mm512_cmpeq_epi8_mask(pev, v_two);
            const __mmask64 m_star = _mm512_cmpeq_epi8_mask(vk, v_star), m_amp = _mm512_cmpeq_epi8_mask(vk, v_amp);
            const __mmask64 m_plus = _mm512_cmpeq_epi8_mask(vk, v_plus), m_minus = _mm512_cmpeq_epi8_mask(vk, v_minus);
            const __mmask64 m_inc = _mm512_cmpeq_epi8_mask(vk, v_inc), m_dec = _mm512_cmpeq_epi8_mask(vk, v_dec);
            const __mmask64 m_land = _mm512_cmpeq_epi8_mask(vk, v_land);

            vc = _mm512_mask_mov_epi8(vc, m_star & m_want, _mm512_set1_epi8((char)WFK_CLS_UNARY_DEREF));
            vc = _mm512_mask_mov_epi8(vc, m_amp & m_want, _mm512_set1_epi8((char)WFK_CLS_UNARY_ADDR));
            vc = _mm512_mask_mov_epi8(vc, m_plus & m_want, _mm512_set1_epi8((char)WFK_CLS_UNARY_PLUS));
            vc = _mm512_mask_mov_epi8(vc, m_minus & m_want, _mm512_set1_epi8((char)WFK_CLS_UNARY_NEG));
            vc = _mm512_mask_mov_epi8(vc, m_inc & m_want, _mm512_set1_epi8((char)WFK_CLS_PRE_INC));
            vc = _mm512_mask_mov_epi8(vc, m_dec & m_want, _mm512_set1_epi8((char)WFK_CLS_PRE_DEC));
            vc = _mm512_mask_mov_epi8(vc, m_land & m_want, _mm512_set1_epi8((char)WFK_CLS_UNARY_ADDR));

            vc = _mm512_mask_mov_epi8(vc, m_star & m_arp, _mm512_set1_epi8((char)WFK_CLS_AMB_STAR));
            vc = _mm512_mask_mov_epi8(vc, m_amp & m_arp, _mm512_set1_epi8((char)WFK_CLS_AMB_AMP));
            vc = _mm512_mask_mov_epi8(vc, m_plus & m_arp, _mm512_set1_epi8((char)WFK_CLS_AMB_PLUS));
            vc = _mm512_mask_mov_epi8(vc, m_minus & m_arp, _mm512_set1_epi8((char)WFK_CLS_AMB_MINUS));
            vc = _mm512_mask_mov_epi8(vc, m_inc & m_arp, _mm512_set1_epi8((char)WFK_CLS_AMB_INC));
            vc = _mm512_mask_mov_epi8(vc, m_dec & m_arp, _mm512_set1_epi8((char)WFK_CLS_AMB_DEC));
            vc = _mm512_mask_mov_epi8(vc, m_land & m_arp, _mm512_set1_epi8((char)WFK_CLS_AMB_LAND));

            const __mmask64 m_tag = _mm512_cmpneq_epi8_mask(vt, _mm512_setzero_si512());
            vc = _mm512_mask_mov_epi8(vc, m_tag, _mm512_shuffle_epi8(v_tag_lut, vt));
            _mm512_storeu_si512(cls + pos, vc);

            const __mmask64 m_keep_sk = _mm512_cmpge_epu8_mask(vt, v_two);
            const __mmask64 m_next_lp = _mm512_cmpeq_epi8_mask(vk_next, v_lp);
            const __mmask64 m_next_id = _mm512_cmpeq_epi8_mask(vk_next, v_id);
            const __mmask64 m_skip2 =
                ((_mm512_cmpeq_epi8_mask(vk, v_if) | _mm512_cmpeq_epi8_mask(vk, v_while)) & m_next_lp) |
                ((_mm512_cmpeq_epi8_mask(vk, v_dot) | _mm512_cmpeq_epi8_mask(vk, v_arr) | _mm512_cmpeq_epi8_mask(vk, v_goto)) & m_next_id) |
                (_mm512_cmpeq_epi8_mask(vk, v_def) & _mm512_cmpeq_epi8_mask(vk_next, v_col));
            const __m512i v_sk_def = _mm512_mask_mov_epi8(v_one, m_skip2, v_two);
            const __m512i v_sk_fin = _mm512_mask_mov_epi8(v_sk_def, m_keep_sk, _mm512_loadu_si512(skip8 + pos));
            _mm512_storeu_si512(skip8 + pos, v_sk_fin);
            _mm512_storeu_si512(cs16 + pos, _mm512_permutex2var_epi8(vc, v_plo, v_sk_fin));
            _mm512_storeu_si512(cs16 + pos + 32u, _mm512_permutex2var_epi8(vc, v_phi, v_sk_fin));
        }
        _mm_storeu_si128((__m128i*)(cls + tc), _mm_set1_epi8((char)WFK_CLS_SEMI));
        _mm_storeu_si128((__m128i*)(skip8 + tc), _mm_set1_epi8(1));
        _mm256_storeu_si256((__m256i*)(cs16 + tc), _mm256_set1_epi16((short)(WFK_CLS_SEMI | (1u << 8))));
    }
}

// ============================================================================
// 7. 64-Bit Pre-Baked C1 Tables (~42 ins/step, ZERO spills!) & 3-Way Bake-Off
// ============================================================================

typedef enum WfkRole
{
    WFK_ROLE_ROOT = 0, WFK_ROLE_BLOCK = 1, WFK_ROLE_GROUP = 2, WFK_ROLE_CALL = 3,
    WFK_ROLE_INDEX = 4, WFK_ROLE_TERN_MID = 5, WFK_ROLE_IF_COND = 6, WFK_ROLE_IF_BODY = 7,
    WFK_ROLE_IF_BLOCK = 8, WFK_ROLE_END_BODY = 9, WFK_ROLE_WHILE_COND = 10, WFK_ROLE_COLD_BLOCK = 11,
    WFK_ROLE_END_BLOCK = 12, WFK_ROLE_RETURN = 13, WFK_ROLE_CASE_EXPR = 14, WFK_ROLE_COLD = 15,
} WfkRole;

#define WFK_CSUB_FOR_INIT 1u
#define WFK_CSUB_FOR_COND 2u
#define WFK_CSUB_FOR_BODY 3u
#define WFK_CSUB_FOR_BLOCK 4u
#define WFK_CSUB_FOR_STEP 5u
#define WFK_CSUB_DO_BODY 6u
#define WFK_CSUB_DO_BLOCK 7u
#define WFK_CSUB_DO_WAIT 8u
#define WFK_CSUB_DO_COND 9u
#define WFK_CSUB_SW_COND 10u
#define WFK_CSUB_STMT_EXPR 11u

#define WFK_DELIM_RPAREN 0u
#define WFK_DELIM_RBRACKET 1u
#define WFK_DELIM_COMMA 2u
#define WFK_DELIM_SEMI 3u
#define WFK_DELIM_SEMI_ELSE 4u
#define WFK_DELIM_LBRACE 5u
#define WFK_DELIM_RBRACE 6u
#define WFK_DELIM_RBRACE_ELSE 7u
#define WFK_DELIM_COLON 8u
#define WFK_DELIM_ELSE 9u
#define WFK_DELIM_WHILE 10u

// 64-bit pre-baked C1 action row (shared by wfk_t_cls2[256] (2KB) & wfk_t_delim[16][16] (2KB)):
//   [0:15]  rec_lo16 = c_op | (c_flags << 8) — READY TO STORE INTO WfkRec!
//   [16:19] lprec (4b, in row)
//   [20:23] delim_idx (4b, in row) OR cold_sub (1..7)
//   [24]    is_delim
//   [25]    is_call_or_ret (aux = s0.meta + (want ^ 1))
//   [26]    inc_meta (CALL + COMMA)
//   [27]    is_rbrace (checks bit 31 of s1 for nested single-stmt body!)
//   [32:55] stk_lo24 = p_op | (p_flags << 8) | (new_rp << 16) | (new_role << 20) — READY FOR new_s0!
//           (NOTE: bit 31 of s0/s1 is S_SINGLE_BODY = bit 55? No, put S_SINGLE_BODY in bit 31 of s_lo32!)
//   [56:63] ctrl byte:
//           0x01 do_emit | 0x02 stk_push | 0x04 stk_pop | 0x08 stk_push_or_repl |
//           0x10 no_adv  | 0x20 next_want | 0x40 use_s0_tok | 0x80 is_cold
static inline uint64_t wfk_row64(
    uint32_t c_op, uint32_t c_flg, uint32_t lp, uint32_t d_or_sub, uint32_t is_delim,
    uint32_t is_cr, uint32_t inc_meta, uint32_t is_rb,
    uint32_t p_op, uint32_t p_flg, uint32_t new_rp, uint32_t new_role, uint32_t single_body,
    uint32_t ctrl)
{
    const uint64_t lo = (uint64_t)(c_op & 255u) | ((uint64_t)(c_flg & 255u) << 8) |
                        ((uint64_t)(lp & 15u) << 16) | ((uint64_t)(d_or_sub & 15u) << 20) |
                        ((uint64_t)(is_delim & 1u) << 24) | ((uint64_t)(is_cr & 1u) << 25) |
                        ((uint64_t)(inc_meta & 1u) << 26) | ((uint64_t)(is_rb & 1u) << 27);
    const uint64_t hi = (uint64_t)(p_op & 255u) | ((uint64_t)(p_flg & 255u) << 8) |
                        ((uint64_t)(new_rp & 15u) << 16) | ((uint64_t)(new_role & 15u) << 20) |
                        ((uint64_t)(single_body & 1u) << 23); // wait: role is [20:23] (4b) -> use bit 31 of s_lo32!
    (void)hi;
    // Wait: pack single_body into bit 28 of lo -> shifted to bit 31 of new_s0? Even cleaner:
    // IF_BODY/ELSE_BODY/WHILE_BODY ALL have new_rp == 1! And FOR_BODY/DO_BODY are pushed by cold handler with meta bit 7 (bit 31 of s)!
    // So in hot table, check `((uint32_t)s1 & 0x80010000u) == 0x00010000u` or simply put bit 31 in `s1` via `stk_lo32`!
    // We have 8 ctrl bits in [56:63], and [32:55] is 24 bits (p_op:8, p_flg:8, new_rp:4, new_role:4) ->
    // single_body IS ALREADY `(new_rp == 1)` for IF_BODY/ELSE_BODY/WHILE_BODY, and `s1 >> 31` for FOR_BODY/DO_BODY!
    // Even better: set `p_flg |= 0x80` on IF_BODY/ELSE_BODY/WHILE_BODY/FOR_BODY/DO_BODY? No, p_flg goes into pop_rec!
    // Instead: `(s1 & 0x800f0000u)` -> bit 31 is set for FOR_BODY/DO_BODY AND rprec==1 is set for IF/ELSE/WHILE_BODY!
    const uint64_t stk24 = (uint64_t)(p_op & 255u) | ((uint64_t)(p_flg & 255u) << 8) |
                           ((uint64_t)(new_rp & 15u) << 16) | ((uint64_t)(new_role & 15u) << 20);
    return lo | (stk24 << 32) | ((uint64_t)(ctrl & 255u) << 56);
}

#define WFK_C_EMIT 0x01u
#define WFK_C_PUSH 0x02u
#define WFK_C_POP  0x04u
#define WFK_C_PR   0x08u // push OR replace
#define WFK_C_NADV 0x10u
#define WFK_C_WANT 0x20u
#define WFK_C_STOK 0x40u
#define WFK_C_COLD 0x80u

static inline __attribute__((always_inline)) uint64_t wfk_pack_stk(
    uint32_t op, uint32_t flags, uint32_t rprec, uint32_t role, uint32_t meta, uint32_t tok)
{
    return (uint64_t)(op & 255u) | ((uint64_t)(flags & 255u) << 8) |
           ((uint64_t)(rprec & 15u) << 16) | ((uint64_t)(role & 15u) << 20) |
           ((uint64_t)(meta & 255u) << 24) | ((uint64_t)tok << 32);
}

static uint64_t wfk_t_cls2[256] __attribute__((aligned(64)));      // [0..127] want=0, [128..255] want=1 (2 KB!)
static uint64_t wfk_t_delim[16][16] __attribute__((aligned(64)));  // 2 KB!
static uint8_t wfk_op_arity[64] __attribute__((aligned(64)));
static uint8_t wfk_op_aux_mask[64] __attribute__((aligned(64)));
static uint8_t wfk_op_pushes_val[64] __attribute__((aligned(64)));
static uint16_t wfk_pe_op[64] __attribute__((aligned(64)));        // b[0:1]=arity, b[2:9]=aux_mask, b[10]=pushes_val

static void wfk_set2(uint32_t cls, uint64_t r) { wfk_t_cls2[cls] = r; wfk_t_cls2[128u + cls] = r; }
static void wfk_set2_amb(uint32_t cls, uint64_t r0, uint64_t r1) { wfk_t_cls2[cls] = r0; wfk_t_cls2[128u + cls] = r1; }

static void wfk_init_c1_tables(void)
{
    memset(wfk_t_cls2, 0, sizeof(wfk_t_cls2));
    memset(wfk_t_delim, 0, sizeof(wfk_t_delim));
    memset(wfk_op_arity, 0, sizeof(wfk_op_arity));
    memset(wfk_op_aux_mask, 0, sizeof(wfk_op_aux_mask));
    memset(wfk_op_pushes_val, 0, sizeof(wfk_op_pushes_val));
    memset(wfk_pe_op, 0, sizeof(wfk_pe_op));

    for (uint32_t op = WFK_OP_IDENT; op <= WFK_OP_CALL; op += 1u) wfk_op_pushes_val[op] = 1u;
    for (uint32_t op = WFK_OP_ADD; op <= WFK_OP_SHR_ASSIGN; op += 1u) wfk_op_arity[op] = 2u;
    wfk_op_arity[WFK_OP_TERN] = 3u;
    for (uint32_t op = WFK_OP_DEREF; op <= WFK_OP_ARROW; op += 1u) wfk_op_arity[op] = 1u;
    wfk_op_arity[WFK_OP_CALL] = 1u; wfk_op_aux_mask[WFK_OP_CALL] = 255u;
    wfk_op_arity[WFK_OP_IF] = 1u; wfk_op_arity[WFK_OP_LOOP_COND] = 1u;
    wfk_op_arity[WFK_OP_RETURN] = 0u; wfk_op_aux_mask[WFK_OP_RETURN] = 1u;
    for (uint32_t op = 0u; op < 64u; op += 1u)
        wfk_pe_op[op] = (uint16_t)(wfk_op_arity[op] | ((uint32_t)wfk_op_aux_mask[op] << 2) | ((uint32_t)wfk_op_pushes_val[op] << 10));

    for (uint32_t i = 0u; i < 128u; i += 1u)
        wfk_set2_amb(i, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
                        wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_WANT));

    // Leaves:
    wfk_set2(WFK_CLS_IDENT, wfk_row64(WFK_OP_IDENT, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT));
    wfk_set2(WFK_CLS_INT, wfk_row64(WFK_OP_INT, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT));
    wfk_set2(WFK_CLS_INT64, wfk_row64(WFK_OP_INT64, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT));
    wfk_set2(WFK_CLS_FLOAT, wfk_row64(WFK_OP_FLOAT, WFK_RF_COLD | WFK_RF_C4_STK, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT));
    wfk_set2(WFK_CLS_STR, wfk_row64(WFK_OP_STR, WFK_RF_COLD, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT));
    wfk_set2(WFK_CLS_BUILTIN_CALL, wfk_row64(WFK_OP_IDENT, WFK_RF_COLD, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT));

    // Hot multi-token skips:
    wfk_set2(WFK_CLS_SIZEOF_C, wfk_row64(WFK_OP_SIZEOF_C, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT));
    wfk_set2(WFK_CLS_CAST, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_CAST, 0, 14, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    wfk_set2(WFK_CLS_DECL_SKIP, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_WANT));
    wfk_set2(WFK_CLS_LABEL_DEF, wfk_row64(WFK_OP_JUMP, WFK_RF_CTRL, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_WANT));

    // Truly rare cold tokens (<0.1%):
    wfk_set2(WFK_CLS_COMPLIT, wfk_row64(0, 0, 15, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_COLD));
    wfk_set2(WFK_CLS_ASM, wfk_row64(0, 0, 15, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_COLD));
    wfk_set2(WFK_CLS_BIG_SKIP, wfk_row64(0, 0, 15, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_COLD));

    // Assignments (lp=3, rp=2):
    for (uint32_t i = 0u; i <= 10u; i += 1u)
        wfk_set2(WFK_CLS_ASSIGN + i, wfk_row64(0, 0, 3, 0, 0, 0, 0, 0, WFK_OP_ASSIGN + i, 0, 2, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));

    // Binary ops (LAND/LOR emit SC_MID + push LAND/LOR!):
    wfk_set2(WFK_CLS_LOR, wfk_row64(WFK_OP_SC_MID, 0, 4, 0, 0, 0, 0, 0, WFK_OP_LOR, 0, 4, 0, 0, WFK_C_EMIT | WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    wfk_set2(WFK_CLS_LAND, wfk_row64(WFK_OP_SC_MID, 0, 5, 0, 0, 0, 0, 0, WFK_OP_LAND, 0, 5, 0, 0, WFK_C_EMIT | WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    const uint8_t bop_cls[16] = { WFK_CLS_BOR, WFK_CLS_BXOR, WFK_CLS_BAND, WFK_CLS_EQ, WFK_CLS_NE, WFK_CLS_LT, WFK_CLS_LE, WFK_CLS_GT, WFK_CLS_GE, WFK_CLS_SHL, WFK_CLS_SHR, WFK_CLS_ADD, WFK_CLS_SUB, WFK_CLS_MUL, WFK_CLS_DIV, WFK_CLS_MOD };
    const uint8_t bop_op[16] = { WFK_OP_BOR, WFK_OP_BXOR, WFK_OP_BAND, WFK_OP_EQ, WFK_OP_NE, WFK_OP_LT, WFK_OP_LE, WFK_OP_GT, WFK_OP_GE, WFK_OP_SHL, WFK_OP_SHR, WFK_OP_ADD, WFK_OP_SUB, WFK_OP_MUL, WFK_OP_DIV, WFK_OP_MOD };
    const uint8_t bop_pr[16] = { 6, 7, 8, 9, 9, 10, 10, 10, 10, 11, 11, 12, 12, 13, 13, 13 };
    for (uint32_t i = 0u; i < 16u; i += 1u)
        wfk_set2(bop_cls[i], wfk_row64(0, 0, bop_pr[i], 0, 0, 0, 0, 0, bop_op[i], 0, bop_pr[i], 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));

    // Prefix unary (lp=15, rp=14):
    const uint64_t r_deref = wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_DEREF, 0, 14, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT);
    const uint64_t r_addr = wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_ADDR, 0, 14, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT);
    const uint64_t r_neg = wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_NEG, 0, 14, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT);
    const uint64_t r_uplus = wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_UPLUS, 0, 14, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT);
    const uint64_t r_preinc = wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_PRE_INC, 0, 14, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT);
    const uint64_t r_predec = wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_PRE_DEC, 0, 14, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT);
    wfk_set2(WFK_CLS_UNARY_DEREF, r_deref); wfk_set2(WFK_CLS_UNARY_ADDR, r_addr);
    wfk_set2(WFK_CLS_UNARY_NEG, r_neg); wfk_set2(WFK_CLS_UNARY_PLUS, r_uplus);
    wfk_set2(WFK_CLS_BNOT, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_BNOT, 0, 14, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    wfk_set2(WFK_CLS_LNOT, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_LNOT, 0, 14, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    wfk_set2(WFK_CLS_PRE_INC, r_preinc); wfk_set2(WFK_CLS_PRE_DEC, r_predec);
    wfk_set2(WFK_CLS_SIZEOF_EXPR, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_SIZEOF_C, 0, 14, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));

    // Postfix:
    const uint64_t r_pinc = wfk_row64(WFK_OP_POST_INC, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT);
    const uint64_t r_pdec = wfk_row64(WFK_OP_POST_DEC, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT);
    wfk_set2(WFK_CLS_POST_INC, r_pinc); wfk_set2(WFK_CLS_POST_DEC, r_pdec);
    wfk_set2(WFK_CLS_DOT, wfk_row64(WFK_OP_DOT, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT));
    wfk_set2(WFK_CLS_ARROW, wfk_row64(WFK_OP_ARROW, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT));

    // Ambiguous after ')':
    wfk_set2_amb(WFK_CLS_AMB_STAR, wfk_t_cls2[WFK_CLS_MUL], r_deref);
    wfk_set2_amb(WFK_CLS_AMB_AMP, wfk_t_cls2[WFK_CLS_BAND], r_addr);
    wfk_set2_amb(WFK_CLS_AMB_PLUS, wfk_t_cls2[WFK_CLS_ADD], r_uplus);
    wfk_set2_amb(WFK_CLS_AMB_MINUS, wfk_t_cls2[WFK_CLS_SUB], r_neg);
    wfk_set2_amb(WFK_CLS_AMB_INC, r_pinc, r_preinc);
    wfk_set2_amb(WFK_CLS_AMB_DEC, r_pdec, r_predec);
    wfk_set2_amb(WFK_CLS_AMB_LAND, wfk_t_cls2[WFK_CLS_LAND], r_addr);

    // Openers & hot control keywords:
    wfk_set2(WFK_CLS_LPAREN_GROUP, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_NOP, 0, 0, WFK_ROLE_GROUP, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    wfk_set2(WFK_CLS_LPAREN_CALL, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_CALL, WFK_RF_CALL, 0, WFK_ROLE_CALL, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    wfk_set2(WFK_CLS_LBRACKET, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_INDEX, 0, 0, WFK_ROLE_INDEX, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    wfk_set2(WFK_CLS_QUESTION, wfk_row64(WFK_OP_SC_MID, 0, 4, 0, 0, 0, 0, 0, WFK_OP_SC_MID, 0, 0, WFK_ROLE_TERN_MID, 0, WFK_C_EMIT | WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));

    wfk_set2(WFK_CLS_IF, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_IF, WFK_RF_CTRL, 0, WFK_ROLE_IF_COND, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    wfk_set2(WFK_CLS_CASE, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_CASE, WFK_RF_CTRL, 0, WFK_ROLE_CASE_EXPR, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    wfk_set2(WFK_CLS_DEFAULT, wfk_row64(WFK_OP_CASE, WFK_RF_CTRL, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_WANT));
    wfk_set2(WFK_CLS_RETURN, wfk_row64(0, 0, 15, 0, 0, 0, 0, 0, WFK_OP_RETURN, WFK_RF_CTRL, 0, WFK_ROLE_RETURN, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT));
    wfk_set2(WFK_CLS_BREAK, wfk_row64(WFK_OP_JUMP, WFK_RF_CTRL, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_WANT));
    wfk_set2(WFK_CLS_CONTINUE, wfk_row64(WFK_OP_JUMP, WFK_RF_CTRL, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_WANT));
    wfk_set2(WFK_CLS_GOTO, wfk_row64(WFK_OP_JUMP, WFK_RF_CTRL, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_WANT));

    // Rare control keywords (~0.4% -> cold handler):
    wfk_set2(WFK_CLS_FOR, wfk_row64(0, 0, 15, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_COLD));
    wfk_set2(WFK_CLS_DO, wfk_row64(0, 0, 15, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_COLD));
    wfk_set2(WFK_CLS_SWITCH, wfk_row64(0, 0, 15, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_COLD));
    wfk_set2(WFK_CLS_LPAREN_STMT, wfk_row64(0, 0, 15, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_COLD));

    // Delimiters (is_delim=1):
    wfk_set2(WFK_CLS_RPAREN, wfk_row64(0, 0, 1, WFK_DELIM_RPAREN, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    wfk_set2(WFK_CLS_RBRACKET, wfk_row64(0, 0, 1, WFK_DELIM_RBRACKET, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    wfk_set2(WFK_CLS_COMMA, wfk_row64(0, 0, 2, WFK_DELIM_COMMA, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    wfk_set2(WFK_CLS_SEMI, wfk_row64(0, 0, 1, WFK_DELIM_SEMI, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    wfk_set2(WFK_CLS_SEMI_ELSE, wfk_row64(0, 0, 2, WFK_DELIM_SEMI_ELSE, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    wfk_set2(WFK_CLS_LBRACE, wfk_row64(0, 0, 15, WFK_DELIM_LBRACE, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    wfk_set2(WFK_CLS_RBRACE, wfk_row64(0, 0, 1, WFK_DELIM_RBRACE, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0));
    wfk_set2(WFK_CLS_RBRACE_ELSE, wfk_row64(0, 0, 2, WFK_DELIM_RBRACE_ELSE, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0));
    wfk_set2(WFK_CLS_COLON, wfk_row64(0, 0, 2, WFK_DELIM_COLON, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    wfk_set2(WFK_CLS_ELSE, wfk_row64(0, 0, 2, WFK_DELIM_ELSE, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0));
    wfk_set2(WFK_CLS_WHILE, wfk_row64(0, 0, 15, WFK_DELIM_WHILE, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0));

    // Pre-baked 64-bit wfk_t_delim[16][16] (ZERO runtime op/flag/role decoding!):
    const uint64_t d_noop = wfk_row64(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_WANT);
    const uint64_t d_cold = wfk_row64(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_COLD);
    const uint64_t d_comma = wfk_row64(0, 0, 0, 0, 0, 0, 0, 0, WFK_OP_COMMA, 0, 2, 0, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT);
    const uint64_t d_lbr = wfk_row64(0, 0, 0, 0, 0, 0, 0, 0, WFK_OP_NOP, 0, 0, WFK_ROLE_BLOCK, 0, WFK_C_PUSH | WFK_C_PR | WFK_C_WANT);
    const uint64_t d_while = wfk_row64(WFK_OP_LOOP_HEAD, WFK_RF_CTRL, 0, 0, 0, 0, 0, 0, WFK_OP_LOOP_COND, WFK_RF_CTRL, 0, WFK_ROLE_WHILE_COND, 0, WFK_C_EMIT | WFK_C_PUSH | WFK_C_PR | WFK_C_WANT);

    for (uint32_t r = 0u; r < 16u; r += 1u)
    {
        for (uint32_t d = 0u; d < 16u; d += 1u) wfk_t_delim[r][d] = (r == WFK_ROLE_COLD) ? d_cold : d_noop;
        if (r != WFK_ROLE_COLD)
        {
            wfk_t_delim[r][WFK_DELIM_COMMA] = d_comma;
            wfk_t_delim[r][WFK_DELIM_LBRACE] = d_lbr;
            wfk_t_delim[r][WFK_DELIM_WHILE] = d_while;
        }
    }
    wfk_t_delim[WFK_ROLE_COLD_BLOCK][WFK_DELIM_RBRACE] = d_cold;
    wfk_t_delim[WFK_ROLE_COLD_BLOCK][WFK_DELIM_RBRACE_ELSE] = d_cold;
    wfk_t_delim[WFK_ROLE_COLD_BLOCK][WFK_DELIM_RPAREN] = d_cold;

    wfk_t_delim[WFK_ROLE_GROUP][WFK_DELIM_RPAREN] = wfk_row64(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_POP);
    wfk_t_delim[WFK_ROLE_CALL][WFK_DELIM_RPAREN] = wfk_row64(WFK_OP_CALL, WFK_RF_CALL, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_POP | WFK_C_STOK);
    wfk_t_delim[WFK_ROLE_IF_COND][WFK_DELIM_RPAREN] = wfk_row64(WFK_OP_IF, WFK_RF_CTRL, 0, 0, 0, 0, 0, 0, WFK_OP_END, WFK_RF_CTRL, 1, WFK_ROLE_IF_BODY, 0, WFK_C_EMIT | WFK_C_PR | WFK_C_WANT | WFK_C_STOK);
    wfk_t_delim[WFK_ROLE_WHILE_COND][WFK_DELIM_RPAREN] = wfk_row64(WFK_OP_LOOP_COND, WFK_RF_CTRL, 0, 0, 0, 0, 0, 0, WFK_OP_END, WFK_RF_CTRL, 1, WFK_ROLE_END_BODY, 0, WFK_C_EMIT | WFK_C_PR | WFK_C_WANT | WFK_C_STOK);
    wfk_t_delim[WFK_ROLE_INDEX][WFK_DELIM_RBRACKET] = wfk_row64(WFK_OP_INDEX, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_POP);
    wfk_t_delim[WFK_ROLE_CALL][WFK_DELIM_COMMA] = wfk_row64(0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, WFK_C_WANT);
    wfk_t_delim[WFK_ROLE_RETURN][WFK_DELIM_SEMI] = wfk_row64(WFK_OP_RETURN, WFK_RF_CTRL, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_POP | WFK_C_NADV | WFK_C_WANT | WFK_C_STOK);
    wfk_t_delim[WFK_ROLE_RETURN][WFK_DELIM_SEMI_ELSE] = wfk_row64(WFK_OP_RETURN, WFK_RF_CTRL, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_POP | WFK_C_NADV | WFK_C_WANT | WFK_C_STOK);
    wfk_t_delim[WFK_ROLE_IF_BODY][WFK_DELIM_LBRACE] = wfk_row64(0, 0, 0, 0, 0, 0, 0, 0, WFK_OP_END, WFK_RF_CTRL, 0, WFK_ROLE_IF_BLOCK, 0, WFK_C_PR | WFK_C_WANT | WFK_C_STOK);
    wfk_t_delim[WFK_ROLE_END_BODY][WFK_DELIM_LBRACE] = wfk_row64(0, 0, 0, 0, 0, 0, 0, 0, WFK_OP_END, WFK_RF_CTRL, 0, WFK_ROLE_END_BLOCK, 0, WFK_C_PR | WFK_C_WANT | WFK_C_STOK);
    // RBRACE sets is_rb=1 on popping entries so nested `{}` inside single-stmt body triggers cold close_single!
    wfk_t_delim[WFK_ROLE_BLOCK][WFK_DELIM_RBRACE] = wfk_row64(0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, WFK_C_POP | WFK_C_WANT);
    wfk_t_delim[WFK_ROLE_BLOCK][WFK_DELIM_RBRACE_ELSE] = wfk_row64(0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, WFK_C_POP | WFK_C_WANT);
    wfk_t_delim[WFK_ROLE_IF_BLOCK][WFK_DELIM_RBRACE] = wfk_row64(WFK_OP_END, WFK_RF_CTRL, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_POP | WFK_C_WANT);
    wfk_t_delim[WFK_ROLE_IF_BLOCK][WFK_DELIM_RBRACE_ELSE] = wfk_row64(0, 0, 0, 0, 0, 0, 0, 0, WFK_OP_END, WFK_RF_CTRL, 1, WFK_ROLE_IF_BODY, 0, WFK_C_PR | WFK_C_WANT | WFK_C_STOK);
    wfk_t_delim[WFK_ROLE_END_BLOCK][WFK_DELIM_RBRACE] = wfk_row64(WFK_OP_END, WFK_RF_CTRL, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_POP | WFK_C_WANT);
    wfk_t_delim[WFK_ROLE_END_BLOCK][WFK_DELIM_RBRACE_ELSE] = wfk_row64(WFK_OP_END, WFK_RF_CTRL, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_POP | WFK_C_WANT);
    wfk_t_delim[WFK_ROLE_TERN_MID][WFK_DELIM_COLON] = wfk_row64(WFK_OP_SC_MID, 0, 0, 0, 0, 0, 0, 0, WFK_OP_TERN, 0, 3, 0, 0, WFK_C_EMIT | WFK_C_PR | WFK_C_WANT | WFK_C_STOK);
    wfk_t_delim[WFK_ROLE_CASE_EXPR][WFK_DELIM_COLON] = wfk_row64(WFK_OP_CASE, WFK_RF_CTRL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, WFK_C_EMIT | WFK_C_POP | WFK_C_WANT | WFK_C_STOK);
    wfk_t_delim[WFK_ROLE_IF_BODY][WFK_DELIM_ELSE] = wfk_row64(WFK_OP_ELSE, WFK_RF_CTRL, 0, 0, 0, 0, 0, 0, WFK_OP_END, WFK_RF_CTRL, 1, WFK_ROLE_END_BODY, 0, WFK_C_EMIT | WFK_C_PR | WFK_C_WANT);
}

static inline void wfk_cold_push(WfkColdIO* L, uint64_t e) { if (L->sp < WFK_MAX_STK - 4u) L->stk[L->sp++] = L->s1; L->s1 = L->s0; L->s0 = e; }
static inline void wfk_cold_pop(WfkColdIO* L) { L->s0 = L->s1; L->s1 = L->sp > 0u ? L->stk[--L->sp] : wfk_pack_stk(0, 0, 0, WFK_ROLE_ROOT, 0, 0); }
static inline void wfk_cold_emit(WfkColdIO* L, uint32_t op, uint32_t flags, uint32_t aux, uint32_t tok) { if (L->nrec < L->rec_cap) L->recs64[L->nrec++] = wfk_rec_pack64(op, flags, aux, tok); }

WFK_COLD_MOST
static inline __attribute__((always_inline)) bool wfk_c1_cold_dispatch(WfkColdIO* L, uint64_t row)
{
    bool result;
    const uint32_t is_delim = (uint32_t)((row >> 24) & 1u);
    const uint32_t aux4 = (uint32_t)((row >> 20) & 15u);
    const uint32_t cur_tok = L->pos;

    if (!is_delim)
    {
        if (aux4 == 1u || aux4 == 2u || aux4 == 3u)
        {
            const uint32_t step = L->skip16[cur_tok] > 0u ? (uint32_t)L->skip16[cur_tok] : 1u;
            if (aux4 == 1u) { wfk_cold_emit(L, WFK_OP_COLD, WFK_RF_COLD | WFK_RF_C4_STK, 0u, cur_tok); L->want128 = 0u; }
            else if (aux4 == 2u) { wfk_cold_emit(L, WFK_OP_COLD, WFK_RF_COLD | WFK_RF_CTRL | WFK_RF_C4_STK, 0u, cur_tok); L->want128 = 128u; }
            else { L->want128 = 128u; }
            L->pos = (cur_tok + step <= L->end) ? (cur_tok + step) : L->end;
            if (aux4 != 1u && L->pos > cur_tok && (L->cls[L->pos - 1u] == WFK_CLS_SEMI || L->cls[L->pos - 1u] == WFK_CLS_SEMI_ELSE))
            {
                result = true;
            }
            else
            {
                result = false;
            }
        }
        else
        {
            if (aux4 == 4u)
            {
                L->pos += 1u;
                if (L->pos < L->end && (L->cls[L->pos] == WFK_CLS_LPAREN_GROUP || L->cls[L->pos] == WFK_CLS_LPAREN_CALL)) L->pos += 1u;
                const uint32_t fslot = (L->for_sp++) & 7u;
                L->for_saved[fslot] = (WfkForSaved){ 0u, 0u, 0u };
                wfk_cold_push(L, wfk_pack_stk(WFK_OP_LOOP_HEAD, WFK_RF_CTRL, 0u, WFK_ROLE_COLD, WFK_CSUB_FOR_INIT | (fslot << 4), cur_tok));
                L->want128 = 128u;
                result = false;
            }
            else
            {
                if (aux4 == 5u)
                {
                    wfk_cold_emit(L, WFK_OP_LOOP_HEAD, WFK_RF_CTRL, 1u, cur_tok);
                    wfk_cold_push(L, wfk_pack_stk(WFK_OP_END, WFK_RF_CTRL, 0u, WFK_ROLE_COLD, WFK_CSUB_DO_BODY | 0x80u, cur_tok));
                    L->pos += 1u;
                    L->want128 = 128u;
                    result = false;
                }
                else
                {
                    if (aux4 == 6u)
                    {
                        L->pos += 1u;
                        if (L->pos < L->end && (L->cls[L->pos] == WFK_CLS_LPAREN_GROUP || L->cls[L->pos] == WFK_CLS_LPAREN_CALL)) L->pos += 1u;
                        wfk_cold_push(L, wfk_pack_stk(WFK_OP_COLD, WFK_RF_CTRL | WFK_RF_COLD, 0u, WFK_ROLE_COLD, WFK_CSUB_SW_COND, cur_tok));
                        L->want128 = 128u;
                        result = false;
                    }
                    else
                    {
                        if (aux4 == 7u)
                        {
                            wfk_cold_push(L, wfk_pack_stk(WFK_OP_NOP, 0u, 0u, WFK_ROLE_COLD_BLOCK, WFK_CSUB_STMT_EXPR, cur_tok));
                            L->pos = (cur_tok + 2u <= L->end) ? (cur_tok + 2u) : L->end;
                            L->want128 = 128u;
                            result = false;
                        }
                        else
                        {
                            L->pos += 1u;
                            result = false;
                        }
                    }
                }
            }
        }
    }
    else
    {
        const uint32_t role = (uint32_t)((L->s0 >> 20) & 15u), meta = (uint32_t)((L->s0 >> 24) & 255u), sub = meta & 15u, d = aux4;
        if (role != WFK_ROLE_COLD && role != WFK_ROLE_COLD_BLOCK && (d == WFK_DELIM_RBRACE || d == WFK_DELIM_RBRACE_ELSE))
        {
            if (role == WFK_ROLE_IF_BLOCK || role == WFK_ROLE_END_BLOCK) wfk_cold_emit(L, WFK_OP_END, WFK_RF_CTRL, 0u, cur_tok);
            if (role != WFK_ROLE_ROOT) wfk_cold_pop(L);
            L->pos += 1u;
            L->want128 = 128u;
            result = true;
        }
        else
        {
            if (d == WFK_DELIM_WHILE)
            {
                const uint32_t sk = L->skip8[cur_tok];
                L->pos = (cur_tok + sk <= L->end) ? (cur_tok + sk) : L->end;
                if (sub == WFK_CSUB_DO_WAIT)
                    L->s0 = wfk_pack_stk(WFK_OP_LOOP_COND, WFK_RF_CTRL, 0u, WFK_ROLE_COLD, WFK_CSUB_DO_COND, cur_tok);
                else { wfk_cold_emit(L, WFK_OP_LOOP_HEAD, WFK_RF_CTRL, 0u, cur_tok); wfk_cold_push(L, wfk_pack_stk(WFK_OP_LOOP_COND, WFK_RF_CTRL, 0u, WFK_ROLE_WHILE_COND, 0u, cur_tok)); }
                L->want128 = 128u;
                result = false;
            }
            else
            {
                if (d == WFK_DELIM_RPAREN)
                {
                    if (sub == WFK_CSUB_SW_COND)
                    {
                        wfk_cold_emit(L, WFK_OP_COLD, WFK_RF_CTRL | WFK_RF_COLD, 1u, (uint32_t)(L->s0 >> 32));
                        L->s0 = wfk_pack_stk(WFK_OP_END, WFK_RF_CTRL, 0u, WFK_ROLE_END_BLOCK, 0u, (uint32_t)(L->s0 >> 32));
                        L->pos += 1u;
                        L->want128 = 128u;
                        result = false;
                    }
                    else
                    {
                        if (sub == WFK_CSUB_DO_COND)
                        {
                            wfk_cold_emit(L, WFK_OP_LOOP_COND, WFK_RF_CTRL, 1u, (uint32_t)(L->s0 >> 32));
                            wfk_cold_pop(L);
                            L->pos += 1u;
                            L->want128 = 128u;
                            result = false;
                        }
                        else
                        {
                            if (sub == WFK_CSUB_FOR_STEP)
                            {
                                const uint32_t fslot = (meta >> 4) & 7u;
                                const uint32_t resume = L->for_saved[fslot].resume_pos;
                                wfk_cold_emit(L, WFK_OP_END, WFK_RF_CTRL, 2u, (uint32_t)(L->s0 >> 32));
                                wfk_cold_pop(L);
                                L->pos = (resume <= L->end) ? resume : L->end;
                                L->want128 = 128u;
                                result = true;
                            }
                            else
                            {
                                if (sub == WFK_CSUB_STMT_EXPR)
                                {
                                    wfk_cold_pop(L);
                                    L->pos += 1u;
                                    L->want128 = 0u;
                                    result = false;
                                }
                                else
                                {
                                    wfk_cold_pop(L);
                                    L->pos += 1u;
                                    L->want128 = 0u;
                                    result = false;
                                }
                            }
                        }
                    }
                }
                else
                {
                    if (d == WFK_DELIM_SEMI || d == WFK_DELIM_SEMI_ELSE)
                    {
                        if (sub == WFK_CSUB_FOR_INIT)
                        {
                            wfk_cold_emit(L, WFK_OP_LOOP_HEAD, WFK_RF_CTRL, 0u, (uint32_t)(L->s0 >> 32));
                            L->s0 = wfk_pack_stk(WFK_OP_LOOP_COND, WFK_RF_CTRL, 0u, WFK_ROLE_COLD, WFK_CSUB_FOR_COND | (meta & 0x70u), (uint32_t)(L->s0 >> 32));
                            L->pos += 1u;
                            L->want128 = 128u;
                            result = false;
                        }
                        else
                        {
                            if (sub == WFK_CSUB_FOR_COND)
                            {
                                if (L->want128 == 0u) wfk_cold_emit(L, WFK_OP_LOOP_COND, WFK_RF_CTRL, 0u, (uint32_t)(L->s0 >> 32));
                                const uint32_t step_s = cur_tok + 1u;
                                uint32_t q = step_s, pd = 1u;
                                while (q < L->end && pd > 0u)
                                {
                                    const uint8_t qc = L->cls[q];
                                    if (qc == WFK_CLS_LPAREN_GROUP || qc == WFK_CLS_LPAREN_CALL || qc == WFK_CLS_LPAREN_STMT) pd += 1u;
                                    else if (qc == WFK_CLS_RPAREN) pd -= 1u;
                                    if (pd > 0u) q += (qc == WFK_CLS_BIG_SKIP && L->skip16[q] > 0u) ? (uint32_t)L->skip16[q] : (uint32_t)L->skip8[q];
                                }
                                const uint32_t fslot = (meta >> 4) & 7u;
                                L->for_saved[fslot] = (WfkForSaved){ .step_start = step_s, .step_end = q, .resume_pos = 0u };
                                L->s0 = wfk_pack_stk(WFK_OP_END, WFK_RF_CTRL, 0u, WFK_ROLE_COLD, WFK_CSUB_FOR_BODY | (fslot << 4) | 0x80u, (uint32_t)(L->s0 >> 32));
                                L->pos = (q < L->end) ? (q + 1u) : L->end;
                                L->want128 = 128u;
                                result = false;
                            }
                            else
                            {
                                L->pos += 1u;
                                L->want128 = 128u;
                                result = true;
                            }
                        }
                    }
                    else
                    {
                        if (d == WFK_DELIM_LBRACE)
                        {
                            if (sub == WFK_CSUB_FOR_BODY) L->s0 = wfk_pack_stk(WFK_OP_END, WFK_RF_CTRL, 0u, WFK_ROLE_COLD_BLOCK, WFK_CSUB_FOR_BLOCK | (meta & 0x70u), (uint32_t)(L->s0 >> 32));
                            else if (sub == WFK_CSUB_DO_BODY) L->s0 = wfk_pack_stk(WFK_OP_END, WFK_RF_CTRL, 0u, WFK_ROLE_COLD_BLOCK, WFK_CSUB_DO_BLOCK, (uint32_t)(L->s0 >> 32));
                            else wfk_cold_push(L, wfk_pack_stk(WFK_OP_NOP, 0u, 0u, WFK_ROLE_BLOCK, 0u, cur_tok));
                            L->pos += 1u;
                            L->want128 = 128u;
                            result = false;
                        }
                        else
                        {
                            if (d == WFK_DELIM_RBRACE || d == WFK_DELIM_RBRACE_ELSE)
                            {
                                L->pos += 1u;
                                L->want128 = 128u;
                                if (sub == WFK_CSUB_DO_BLOCK)
                                {
                                    L->s0 = wfk_pack_stk(WFK_OP_END, WFK_RF_CTRL, 0u, WFK_ROLE_COLD, WFK_CSUB_DO_WAIT, cur_tok);
                                    result = false;
                                }
                                else
                                {
                                    if (sub == WFK_CSUB_FOR_BLOCK)
                                    {
                                        const uint32_t fslot = (meta >> 4) & 7u;
                                        const uint32_t ss = L->for_saved[fslot].step_start, se = L->for_saved[fslot].step_end;
                                        if (ss < se)
                                        {
                                            L->for_saved[fslot].step_start = 0u;
                                            L->for_saved[fslot].step_end = 0u;
                                            L->for_saved[fslot].resume_pos = L->pos;
                                            wfk_cold_emit(L, WFK_OP_FOR_STEP, WFK_RF_CTRL, 0u, ss);
                                            L->s0 = wfk_pack_stk(WFK_OP_END, WFK_RF_CTRL, 0u, WFK_ROLE_COLD, WFK_CSUB_FOR_STEP | (fslot << 4), ss);
                                            L->pos = ss;
                                            L->want128 = 128u;
                                            result = false;
                                        }
                                        else
                                        {
                                            wfk_cold_emit(L, WFK_OP_END, WFK_RF_CTRL, 2u, cur_tok);
                                            wfk_cold_pop(L);
                                            result = true;
                                        }
                                    }
                                    else
                                    {
                                        if (sub == WFK_CSUB_STMT_EXPR)
                                        {
                                            result = false;
                                        }
                                        else
                                        {
                                            wfk_cold_pop(L);
                                            result = true;
                                        }
                                    }
                                }
                            }
                            else
                            {
                                if (d == WFK_DELIM_COMMA)
                                {
                                    wfk_cold_push(L, wfk_pack_stk(WFK_OP_COMMA, 0u, 2u, 0u, 0u, cur_tok));
                                    L->pos += 1u;
                                    L->want128 = 128u;
                                    result = false;
                                }
                                else
                                {
                                    L->pos += 1u;
                                    L->want128 = 128u;
                                    result = false;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

static void wfk_c1_handle_cold(WfkColdIO* L, uint64_t row)
{
    if (wfk_c1_cold_dispatch(L, row))
    {
        for (;;)
        {
            const uint32_t cr = (uint32_t)((L->s0 >> 20) & 15u), cm = (uint32_t)((L->s0 >> 24) & 255u), cs = cm & 15u;
            if (cr == WFK_ROLE_IF_BODY) { if (L->pos < L->end && L->cls[L->pos] == WFK_CLS_ELSE) break; wfk_cold_emit(L, WFK_OP_END, WFK_RF_CTRL, 0u, (uint32_t)(L->s0 >> 32)); wfk_cold_pop(L); }
            else if (cr == WFK_ROLE_END_BODY) { wfk_cold_emit(L, WFK_OP_END, WFK_RF_CTRL, 0u, (uint32_t)(L->s0 >> 32)); wfk_cold_pop(L); }
            else if (cr == WFK_ROLE_COLD && cs == WFK_CSUB_DO_BODY) { L->s0 = wfk_pack_stk(WFK_OP_END, WFK_RF_CTRL, 0u, WFK_ROLE_COLD, WFK_CSUB_DO_WAIT, L->pos); break; }
            else if (cr == WFK_ROLE_COLD && cs == WFK_CSUB_FOR_BODY)
            {
                const uint32_t fslot = (cm >> 4) & 7u;
                const uint32_t ss = L->for_saved[fslot].step_start, se = L->for_saved[fslot].step_end;
                if (ss < se)
                {
                    L->for_saved[fslot].step_start = 0u; L->for_saved[fslot].step_end = 0u;
                    L->for_saved[fslot].resume_pos = L->pos;
                    wfk_cold_emit(L, WFK_OP_FOR_STEP, WFK_RF_CTRL, 0u, ss);
                    L->s0 = wfk_pack_stk(WFK_OP_END, WFK_RF_CTRL, 0u, WFK_ROLE_COLD, WFK_CSUB_FOR_STEP | (fslot << 4), ss);
                    L->pos = ss; L->want128 = 128u; break;
                }
                wfk_cold_emit(L, WFK_OP_END, WFK_RF_CTRL, 2u, L->pos); wfk_cold_pop(L);
            }
            else break;
        }
    }
}

// Ultra-lean register-cached v0 parent/slot/extent + global (c0, c1) child builder:
static void wfk_build_parent_extent(
    const WfkRec* restrict recs, uint32_t nrec, uint32_t rec_base,
    WfkTree* restrict tree, WfkChild* restrict child, uint64_t* restrict vstk)
{
    const uint32_t def_par = nrec << 8;
    tree[nrec] = (WfkTree){ .par_slot = def_par, .extent = 0u };
    const uint64_t sent = (uint64_t)nrec;
    const __m512i v_sent = _mm512_set1_epi64((long long)sent);
    _mm512_storeu_si512(vstk + 0u, v_sent);
    _mm512_storeu_si512(vstk + 8u, v_sent);
    _mm512_storeu_si512(vstk + 16u, v_sent);
    _mm512_storeu_si512(vstk + 24u, v_sent);
    vstk[32u] = sent;
    uint32_t vsp = 32u;
    uint64_t v0 = sent;

    for (uint32_t r = 0u; r < nrec; r += 1u)
    {
        const WfkRec rec = recs[r];
        const uint32_t pop = wfk_pe_op[rec.op];
        const uint32_t ar = (pop & 3u) + ((uint32_t)rec.aux & ((pop >> 2) & 255u));
        const uint32_t r8 = r << 8;
        const uint32_t push = (pop >> 10) & 1u;

        if (__builtin_expect(ar <= 2u, 1))
        {
            const uint64_t below = vstk[vsp - 1u];
            const uint64_t e0 = (ar == 2u) ? below : v0;
            const uint32_t c0 = (ar != 0u) ? (uint32_t)e0 : nrec;
            const uint32_t c1_tr = (ar == 2u) ? (uint32_t)v0 : nrec;
            const uint32_t c1_ch = (ar != 0u) ? (uint32_t)v0 : nrec;
            const uint32_t ext = (ar != 0u) ? (uint32_t)(e0 >> 32) : r;
            tree[r] = (WfkTree){ .par_slot = def_par, .extent = ext };
            tree[c0].par_slot = r8;
            tree[c1_tr].par_slot = r8 | 1u;
            child[r] = (WfkChild){ .c0 = rec_base + c0, .c1 = rec_base + c1_ch };

            vstk[vsp] = v0;
            const uint32_t base = vsp - ar;
            const uint32_t nvsp = (base >= 32u) ? base : 32u;
            const uint64_t pushed = ((uint64_t)ext << 32) | (uint64_t)r;
            const uint64_t pop_v0 = wfk_cmov64_hard((uint32_t)(ar == 0u), v0, vstk[nvsp]);
            v0 = wfk_cmov64_hard(push, pushed, pop_v0);
            vsp = nvsp + push;
            continue;
        }
        vstk[vsp] = v0;
        const uint32_t avail = (vsp > 32u) ? ((vsp - 32u < ar) ? (vsp - 32u) : ar) : 0u;
        const uint32_t base = vsp + 1u - avail;
        const uint32_t ext = avail > 0u ? (uint32_t)(vstk[base] >> 32) : r;
        tree[r] = (WfkTree){ .par_slot = def_par, .extent = ext };
        const uint32_t raw_off = (rec.op == WFK_OP_TERN) ? 2u : ar;
        const uint32_t lidx = (vsp + 1u > raw_off) ? (vsp + 1u - raw_off) : 0u;
        child[r] = (WfkChild){ .c0 = rec_base + (uint32_t)vstk[lidx], .c1 = rec_base + (uint32_t)v0 };
        #pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t k = 0u; k < avail; k += 1u)
            tree[(uint32_t)vstk[base + k]].par_slot = r8 | (k < 255u ? k : 255u);
        const uint32_t nvsp = vsp - avail;
        if (push != 0u) { v0 = ((uint64_t)ext << 32) | (uint64_t)r; vsp = nvsp + 1u; }
        else { v0 = vstk[nvsp]; vsp = nvsp; }
    }
}

// ---------- C1-Q: Zero-Branch, Zero-Spill 64-Bit Pre-Baked Pushdown ----------
static void wfk_c1_q_func(
    WfkState* st, uint32_t fi, uint32_t rec_base,
    WfkRec* out_recs, WfkTree* out_tree, WfkFnRange* out_rng)
{
    const WfkCorpus* const c = st->corpus;
    const uint32_t s0_tok = c->fn_soa_start[fi], end = c->funcs[fi].tok_count;
    const uint16_t* const restrict cs16 = st->tok_cs16 + s0_tok;
    uint64_t* const restrict stk = st->t4_stk[0];
    uint64_t* const restrict recs64 = (uint64_t*)(out_recs + rec_base);

    const uint64_t root = wfk_pack_stk(0u, 0u, 0u, WFK_ROLE_ROOT, 0u, 0u);
    uint64_t s0 = root, s1 = root;
    stk[0] = root;
    uint32_t pos = 0u, sp = 0u, nrec = 0u, want128 = 128u;
    WfkColdIO* const cio = &st->cold_io;
    cio->cls = st->tok_cls + s0_tok;
    cio->skip8 = st->tok_skip8 + s0_tok;
    cio->skip16 = st->tok_skip16 + s0_tok;
    cio->stk = stk;
    cio->recs64 = recs64;
    cio->end = end;
    cio->rec_cap = st->rec_cap - rec_base - 8u;
    cio->for_saved = st->for_saved;
    cio->for_sp = 0u;

    const uint64_t* const restrict t_cls2 = wfk_t_cls2;
    const uint64_t* const restrict t_delim = &wfk_t_delim[0][0];

    while (pos < end || ((uint32_t)s0 & 0x0f0000u) != 0u)
    {
        const uint32_t cs = cs16[pos];
        const uint64_t row = t_cls2[want128 | (cs & 127u)];
        const uint32_t do_pop = (((uint32_t)s0 >> 16) & 15u) >= (((uint32_t)row >> 16) & 15u);
        const uint32_t didx = ((((uint32_t)s0 >> 16) & 0xf0u) | (((uint32_t)row >> 20) & 15u));
        const uint64_t dtr = t_delim[didx];
        const uint64_t act = wfk_cmov64_hard(((uint32_t)row >> 24) & 1u, dtr, row);
        const uint32_t ctrl = (uint32_t)(act >> 56);
        const uint32_t s1_sb = ((((uint32_t)s1 & 0x0f0000u) == 0x010000u) | ((uint32_t)s1 >> 31));
        const uint32_t cold = ((ctrl >> 7) | ((((uint32_t)act >> 27) & 1u) & s1_sb)) & (do_pop ^ 1u);

        if (__builtin_expect(cold != 0u, 0))
        {
            cio->pos = pos; cio->sp = sp; cio->nrec = nrec; cio->want128 = want128;
            cio->s0 = s0; cio->s1 = s1;
            wfk_c1_handle_cold(cio, row);
            pos = cio->pos; sp = cio->sp; nrec = cio->nrec; want128 = cio->want128;
            s0 = cio->s0; s1 = cio->s1;
            continue;
        }

        const uint32_t not_pop = do_pop ^ 1u;
        const uint32_t c_tok = wfk_cmov32_hard(ctrl & WFK_C_STOK, (uint32_t)(s0 >> 32), pos);
        const uint32_t cm = -(((uint32_t)act >> 25) & 1u);
        const uint32_t aux = ((((uint32_t)s0 >> 24) & 127u) + ((want128 >> 7) ^ 1u)) & cm;
        const uint64_t cons_rec = (act & 0xffffu) | ((uint64_t)aux << 16) | ((uint64_t)c_tok << 32);
        const uint64_t pop_rec = s0 & UINT64_C(0xffffffff0000ffff);
        const uint64_t pm_pop = -(uint64_t)do_pop;
        recs64[nrec] = (cons_rec & ~pm_pop) | (pop_rec & pm_pop);
        nrec += do_pop | (ctrl & 1u);

        const uint64_t new_s0 = ((act >> 32) & 0x00ffffffu) | ((uint64_t)c_tok << 32);
        const uint32_t stk_pop = do_pop | ((ctrl >> 2) & 1u);
        const uint32_t stk_push = not_pop & ((ctrl >> 1) & 1u);
        const uint32_t stk_pr = not_pop & ((ctrl >> 3) & 1u);
        const uint64_t s0_stay = s0 + (((uint64_t)((act >> 26) & 1u)) << 24);
        const uint64_t reloaded = stk[sp ? (sp - 1u) : 0u];
        stk[sp] = s1;
        const uint64_t m_pr = -(uint64_t)stk_pr;
        const uint64_t m_spop = -(uint64_t)stk_pop;
        const uint64_t m_spush = -(uint64_t)stk_push;
        const uint64_t ns0_np = (s0_stay & ~m_pr) | (new_s0 & m_pr);
        const uint64_t ns0 = (ns0_np & ~m_spop) | (s1 & m_spop);
        const uint64_t ns1_np = (s1 & ~m_spush) | (s0 & m_spush);
        s1 = (ns1_np & ~m_spop) | (reloaded & m_spop);
        s0 = ns0;
        sp += stk_push - (stk_pop & (sp != 0u));

        const uint32_t adv = not_pop & (((ctrl >> 4) & 1u) ^ 1u);
        want128 = wfk_cmov32_hard(not_pop, (ctrl & WFK_C_WANT) << 2, want128);
        pos += (cs >> 8) & -adv;
    }

    wfk_build_parent_extent(out_recs + rec_base, nrec, rec_base, out_tree + rec_base, st->rec_child + rec_base, st->pe_vstk);
    out_rng[fi].rec_start = rec_base;
    out_rng[fi].rec_count = nrec;
}

static void wfk_pass_c1_q(WfkState* st)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    uint32_t rec_alloc = 1u, rec_total = 0u;
    for (uint32_t i = 0u; i < nf; i += 1u)
    {
        if (st->fn_covered[i] == 0u) { st->fn_ranges[i].rec_start = rec_alloc; st->fn_ranges[i].rec_count = 0u; continue; }
        wfk_c1_q_func(st, i, rec_alloc, st->recs, st->rec_tree, st->fn_ranges);
        const uint32_t nr = st->fn_ranges[i].rec_count;
        rec_total += nr;
        rec_alloc += nr + 2u;
    }
    st->rec_used = rec_total;
    st->rec_alloc = rec_alloc;
}

// ---------- C1-Q-br: Predicted-Branch Single-Stream Pushdown ----------
static void wfk_c1_q_br_func(
    WfkState* st, uint32_t fi, uint32_t rec_base,
    WfkRec* out_recs, WfkTree* out_tree, WfkFnRange* out_rng)
{
    const WfkCorpus* const c = st->corpus;
    const uint32_t s0_tok = c->fn_soa_start[fi], end = c->funcs[fi].tok_count;
    const uint16_t* const restrict cs16 = st->tok_cs16 + s0_tok;
    uint64_t* const restrict stk = st->t4_stk[0];
    uint64_t* const restrict recs64 = (uint64_t*)(out_recs + rec_base);

    const uint64_t root = wfk_pack_stk(0u, 0u, 0u, WFK_ROLE_ROOT, 0u, 0u);
    uint64_t s0 = root, s1 = root;
    stk[0] = root;
    uint32_t pos = 0u, sp = 0u, nrec = 0u, want128 = 128u;
    WfkColdIO* const cio = &st->cold_io;
    cio->cls = st->tok_cls + s0_tok;
    cio->skip8 = st->tok_skip8 + s0_tok;
    cio->skip16 = st->tok_skip16 + s0_tok;
    cio->stk = stk;
    cio->recs64 = recs64;
    cio->end = end;
    cio->rec_cap = st->rec_cap - rec_base - 8u;
    cio->for_saved = st->for_saved;
    cio->for_sp = 0u;

    const uint64_t* const restrict t_cls2 = wfk_t_cls2;
    const uint64_t* const restrict t_delim = &wfk_t_delim[0][0];

    while (pos < end || ((uint32_t)s0 & 0x0f0000u) != 0u)
    {
        const uint32_t cs = cs16[pos];
        const uint64_t row = t_cls2[want128 | (cs & 127u)];
        if ((((uint32_t)s0 >> 16) & 15u) >= (((uint32_t)row >> 16) & 15u))
        {
            recs64[nrec++] = s0 & UINT64_C(0xffffffff0000ffff);
            s0 = s1;
            s1 = sp > 0u ? stk[--sp] : root;
            continue;
        }
        uint64_t act = row;
        if (((uint32_t)row >> 24) & 1u)
        {
            const uint32_t didx = ((((uint32_t)s0 >> 16) & 0xf0u) | (((uint32_t)row >> 20) & 15u));
            act = t_delim[didx];
        }
        const uint32_t ctrl = (uint32_t)(act >> 56);
        if (__builtin_expect((ctrl & 0x80u) != 0u ||
            ((((uint32_t)act >> 27) & 1u) != 0u &&
             ((((uint32_t)s1 & 0x0f0000u) == 0x010000u) || ((uint32_t)s1 >> 31) != 0u)), 0))
        {
            cio->pos = pos; cio->sp = sp; cio->nrec = nrec; cio->want128 = want128;
            cio->s0 = s0; cio->s1 = s1;
            wfk_c1_handle_cold(cio, row);
            pos = cio->pos; sp = cio->sp; nrec = cio->nrec; want128 = cio->want128;
            s0 = cio->s0; s1 = cio->s1;
            continue;
        }
        const uint32_t c_tok = (ctrl & WFK_C_STOK) ? (uint32_t)(s0 >> 32) : pos;
        if (ctrl & WFK_C_EMIT)
        {
            uint32_t aux = 0u;
            if (__builtin_expect(((uint32_t)act >> 25) & 1u, 0))
                aux = (((uint32_t)s0 >> 24) & 127u) + ((want128 >> 7) ^ 1u);
            recs64[nrec++] = (act & 0xffffu) | ((uint64_t)aux << 16) | ((uint64_t)c_tok << 32);
        }
        if (ctrl & WFK_C_PUSH)
        {
            stk[sp++] = s1;
            s1 = s0;
            s0 = ((act >> 32) & 0x00ffffffu) | ((uint64_t)c_tok << 32);
        }
        else if (ctrl & WFK_C_POP)
        {
            s0 = s1;
            s1 = sp > 0u ? stk[--sp] : root;
        }
        else if (ctrl & WFK_C_PR)
        {
            s0 = ((act >> 32) & 0x00ffffffu) | ((uint64_t)c_tok << 32);
        }
        else if (__builtin_expect(((uint32_t)act >> 26) & 1u, 0))
        {
            s0 += UINT64_C(1) << 24;
        }
        want128 = (ctrl & WFK_C_WANT) << 2;
        if (__builtin_expect((ctrl & WFK_C_NADV) == 0u, 1)) pos += cs >> 8;
    }

    wfk_build_parent_extent(out_recs + rec_base, nrec, rec_base, out_tree + rec_base, st->rec_child + rec_base, st->pe_vstk);
    out_rng[fi].rec_start = rec_base;
    out_rng[fi].rec_count = nrec;
}

static void wfk_pass_c1_q_br(WfkState* st)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    uint32_t rec_alloc = 1u, rec_total = 0u;
    for (uint32_t i = 0u; i < nf; i += 1u)
    {
        if (st->fn_covered[i] == 0u) { st->fn_ranges[i].rec_start = rec_alloc; st->fn_ranges[i].rec_count = 0u; continue; }
        wfk_c1_q_br_func(st, i, rec_alloc, st->recs, st->rec_tree, st->fn_ranges);
        const uint32_t nr = st->fn_ranges[i].rec_count;
        rec_total += nr;
        rec_alloc += nr + 2u;
    }
    st->rec_used = rec_total;
    st->rec_alloc = rec_alloc;
}

// ---------- C1-T4: Zero-Spill 4-Lane AVX-512VL SIMD Across 4 Function Bodies (LPT Scheduled!) ----------
static inline void wfk_t4_load_lane_scalar(
    WfkState* st, WfkT4LaneMeta* M, uint32_t k, uint32_t fi, uint32_t rb, uint32_t budget,
    uint32_t* p_pos, uint32_t* p_fn_s0, uint32_t* p_end, uint32_t* p_sp, uint32_t* p_out,
    uint64_t* p_s0, uint64_t* p_s1, __mmask8* p_want)
{
    const uint32_t s0_tok = st->corpus->fn_soa_start[fi], tc = st->corpus->funcs[fi].tok_count;
    const uint64_t root = wfk_pack_stk(0u, 0u, 0u, WFK_ROLE_ROOT, 0u, 0u);
    M->fi = fi; M->fn_s0 = s0_tok; M->end_tok = tc; M->rec_base = rb; M->rec_cap = budget; M->for_sp = 0u;
    st->t4_stk[k][0] = root;
    *p_pos = s0_tok; *p_fn_s0 = s0_tok; *p_end = s0_tok + tc;
    *p_sp = k * WFK_MAX_STK; *p_out = rb;
    *p_s0 = root; *p_s1 = root;
    *p_want = (__mmask8)(*p_want | (1u << k));
}

WFK_COLD_ALL
static void wfk_t4_handle_cold_lanes(WfkState* st, __mmask8 m_cold)
{
    WfkT4LaneMeta* const meta = st->t4_meta;
    WfkT4ColdBox* const B = &st->t4_box;
    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        if (((m_cold >> k) & 1u) == 0u) continue;
        WfkT4LaneMeta* const M = &meta[k];
        WfkColdIO io = {
            .cls = st->tok_cls + M->fn_s0,
            .skip8 = st->tok_skip8 + M->fn_s0,
            .skip16 = st->tok_skip16 + M->fn_s0,
            .stk = st->t4_stk[k],
            .recs64 = (uint64_t*)(st->recs + M->rec_base),
            .pos = B->pos[k] - M->fn_s0,
            .end = M->end_tok,
            .sp = B->sp[k] - k * WFK_MAX_STK,
            .nrec = B->out[k] - M->rec_base,
            .rec_cap = M->rec_cap,
            .want128 = ((B->m_want >> k) & 1u) ? 128u : 0u,
            .s0 = B->s0[k],
            .s1 = B->s1[k],
            .for_saved = M->for_saved,
            .for_sp = M->for_sp,
        };
        wfk_c1_handle_cold(&io, B->rows[k]);
        B->pos[k] = M->fn_s0 + io.pos;
        B->sp[k] = k * WFK_MAX_STK + io.sp;
        B->out[k] = M->rec_base + io.nrec;
        B->s0[k] = io.s0;
        B->s1[k] = io.s1;
        M->for_sp = io.for_sp;
        if (io.want128 != 0u) B->m_want = (__mmask8)(B->m_want | (1u << k));
        else B->m_want = (__mmask8)(B->m_want & ~(1u << k));
    }
}

WFK_COLD_ALL
static void wfk_t4_refill_lanes(WfkState* st, __mmask8 m_done, uint32_t ord_n)
{
    WfkT4LaneMeta* const meta = st->t4_meta;
    WfkT4ColdBox* const B = &st->t4_box;
    const WfkCorpus* const c = st->corpus;
    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        if (((m_done >> k) & 1u) == 0u) continue;
        const uint32_t fi = meta[k].fi, rb = meta[k].rec_base, nrec = B->out[k] - rb;
        wfk_build_parent_extent(st->recs + rb, nrec, rb, st->rec_tree + rb, st->rec_child + rb, st->pe_vstk);
        st->fn_ranges[fi].rec_start = rb;
        st->fn_ranges[fi].rec_count = nrec;
        B->rec_total += nrec;

        while (B->ord_idx < ord_n && c->funcs[st->t4_order[B->ord_idx]].tok_count == 0u)
        {
            const uint32_t efi = st->t4_order[B->ord_idx++];
            st->fn_ranges[efi].rec_start = B->rec_alloc;
            st->fn_ranges[efi].rec_count = 0u;
        }
        if (B->ord_idx < ord_n)
        {
            const uint32_t nfi = st->t4_order[B->ord_idx++];
            const uint32_t budget = c->funcs[nfi].tok_count * 2u + 32u;
            wfk_t4_load_lane_scalar(st, &meta[k], k, nfi, B->rec_alloc, budget - 2u,
                &B->pos[k], &B->fn_s0[k], &B->end[k], &B->sp[k], &B->out[k], &B->s0[k], &B->s1[k], &B->m_want);
            B->rec_alloc += budget;
        }
        else B->active &= ~(1u << k);
    }
}

static void wfk_t4_finish_tail_lane(
    WfkState* st, WfkT4LaneMeta* M, uint32_t k,
    uint32_t gpos, uint32_t gsp, uint32_t gout, uint64_t s0, uint64_t s1, uint32_t want128)
{
    const uint16_t* const restrict cs16 = st->tok_cs16 + M->fn_s0;
    uint64_t* const restrict stk = st->t4_stk[k];
    uint64_t* const restrict recs64 = (uint64_t*)(st->recs + M->rec_base);
    uint32_t pos = gpos - M->fn_s0, end = M->end_tok, sp = gsp - k * WFK_MAX_STK, nrec = gout - M->rec_base;
    WfkColdIO* const cio = &st->cold_io;
    cio->cls = st->tok_cls + M->fn_s0; cio->skip8 = st->tok_skip8 + M->fn_s0; cio->skip16 = st->tok_skip16 + M->fn_s0;
    cio->stk = stk; cio->recs64 = recs64; cio->end = end; cio->rec_cap = M->rec_cap;
    cio->for_saved = M->for_saved; cio->for_sp = M->for_sp;

    while (pos < end || ((uint32_t)s0 & 0x0f0000u) != 0u)
    {
        const uint32_t cs = cs16[pos];
        const uint64_t row = wfk_t_cls2[want128 | (cs & 127u)];
        const uint32_t do_pop = (((uint32_t)s0 >> 16) & 15u) >= (((uint32_t)row >> 16) & 15u);
        const uint64_t dtr = wfk_t_delim[((uint32_t)s0 >> 20) & 15u][((uint32_t)row >> 20) & 15u];
        const uint64_t act = wfk_cmov64_hard(((uint32_t)row >> 24) & 1u, dtr, row);
        const uint32_t ctrl = (uint32_t)(act >> 56);
        const uint32_t s1_sb = ((((uint32_t)s1 & 0x0f0000u) == 0x010000u) | ((uint32_t)s1 >> 31));
        const uint32_t cold = ((ctrl >> 7) | ((((uint32_t)act >> 27) & 1u) & s1_sb)) & (do_pop ^ 1u);
        if (__builtin_expect(cold != 0u, 0))
        {
            cio->pos = pos; cio->sp = sp; cio->nrec = nrec; cio->want128 = want128; cio->s0 = s0; cio->s1 = s1;
            wfk_c1_handle_cold(cio, row);
            pos = cio->pos; sp = cio->sp; nrec = cio->nrec; want128 = cio->want128; s0 = cio->s0; s1 = cio->s1;
            continue;
        }
        const uint32_t not_pop = do_pop ^ 1u;
        const uint32_t c_tok = wfk_cmov32_hard(ctrl & WFK_C_STOK, (uint32_t)(s0 >> 32), pos);
        const uint32_t cm = -(((uint32_t)act >> 25) & 1u);
        const uint32_t aux = ((((uint32_t)s0 >> 24) & 127u) + ((want128 >> 7) ^ 1u)) & cm;
        const uint64_t cons_rec = (act & 0xffffu) | ((uint64_t)aux << 16) | ((uint64_t)c_tok << 32);
        const uint64_t pm_pop = -(uint64_t)do_pop;
        recs64[nrec] = (cons_rec & ~pm_pop) | ((s0 & UINT64_C(0xffffffff0000ffff)) & pm_pop);
        nrec += do_pop | (ctrl & 1u);
        const uint64_t new_s0 = ((act >> 32) & 0x00ffffffu) | ((uint64_t)c_tok << 32);
        const uint32_t stk_pop = do_pop | ((ctrl >> 2) & 1u), stk_push = not_pop & ((ctrl >> 1) & 1u), stk_pr = not_pop & ((ctrl >> 3) & 1u);
        const uint64_t s0_stay = s0 + (((uint64_t)((act >> 26) & 1u)) << 24);
        const uint64_t reloaded = stk[sp ? (sp - 1u) : 0u];
        stk[sp] = s1;
        const uint64_t m_pr = -(uint64_t)stk_pr, m_spop = -(uint64_t)stk_pop, m_spush = -(uint64_t)stk_push;
        const uint64_t ns0 = (((s0_stay & ~m_pr) | (new_s0 & m_pr)) & ~m_spop) | (s1 & m_spop);
        s1 = (((s1 & ~m_spush) | (s0 & m_spush)) & ~m_spop) | (reloaded & m_spop);
        s0 = ns0;
        sp += stk_push - (stk_pop & (sp != 0u));
        const uint32_t adv = not_pop & (((ctrl >> 4) & 1u) ^ 1u);
        want128 = wfk_cmov32_hard(not_pop, (ctrl & WFK_C_WANT) << 2, want128);
        pos += (cs >> 8) & -adv;
    }
    wfk_build_parent_extent(st->recs + M->rec_base, nrec, M->rec_base, st->rec_tree + M->rec_base, st->rec_child + M->rec_base, st->pe_vstk);
    st->fn_ranges[M->fi].rec_start = M->rec_base;
    st->fn_ranges[M->fi].rec_count = nrec;
    st->t4_box.rec_total += nrec;
}

static void wfk_pass_c1_t4(WfkState* st)
{
    const WfkCorpus* const c = st->corpus;
    const uint32_t nf = c->hdr.n_funcs, ord_n = st->covered_funcs;
    for (uint32_t i = 0u; i < nf; i += 1u) if (st->fn_covered[i] == 0u) { st->fn_ranges[i].rec_start = 1u; st->fn_ranges[i].rec_count = 0u; }

    WfkT4LaneMeta* const meta = st->t4_meta;
    WfkT4ColdBox* const B = &st->t4_box;
    memset(B, 0, sizeof(*B));
    B->rec_alloc = 1u;

    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        while (B->ord_idx < ord_n && c->funcs[st->t4_order[B->ord_idx]].tok_count == 0u)
        {
            const uint32_t efi = st->t4_order[B->ord_idx++];
            st->fn_ranges[efi].rec_start = B->rec_alloc; st->fn_ranges[efi].rec_count = 0u;
        }
        if (B->ord_idx < ord_n)
        {
            const uint32_t fi = st->t4_order[B->ord_idx++];
            const uint32_t budget = c->funcs[fi].tok_count * 2u + 32u;
            wfk_t4_load_lane_scalar(st, &meta[k], k, fi, B->rec_alloc, budget - 2u,
                &B->pos[k], &B->fn_s0[k], &B->end[k], &B->sp[k], &B->out[k], &B->s0[k], &B->s1[k], &B->m_want);
            B->rec_alloc += budget;
            B->active |= (1u << k);
        }
    }

    __m128i v_pos = _mm_loadu_si128((const __m128i*)B->pos);
    __m128i v_fn_s0 = _mm_loadu_si128((const __m128i*)B->fn_s0);
    __m128i v_end = _mm_loadu_si128((const __m128i*)B->end);
    __m128i v_sp = _mm_loadu_si128((const __m128i*)B->sp);
    __m128i v_out = _mm_loadu_si128((const __m128i*)B->out);
    __m256i v_s0 = _mm256_loadu_si256((const __m256i*)B->s0);
    __m256i v_s1 = _mm256_loadu_si256((const __m256i*)B->s1);
    __mmask8 m_want = B->m_want;
    uint32_t active = B->active;

    const __m128i v_sp_min = _mm_set_epi32((int)(3u * WFK_MAX_STK), (int)(2u * WFK_MAX_STK), (int)WFK_MAX_STK, 0);
    const __m128i v128_zero = _mm_setzero_si128();
    const __m128i v128_1 = _mm_set1_epi32(1);
    const __m128i v128_2 = _mm_set1_epi32(2);
    const __m128i v128_4 = _mm_set1_epi32(4);
    const __m128i v128_8 = _mm_set1_epi32(8);
    const __m128i v128_10 = _mm_set1_epi32(0x10);
    const __m128i v128_20 = _mm_set1_epi32(0x20);
    const __m128i v128_40 = _mm_set1_epi32(0x40);
    const __m128i v128_7f = _mm_set1_epi32(0x7f);
    const __m128i v128_80 = _mm_set1_epi32(0x80);
    const __m128i v128_ffff = _mm_set1_epi32(0xffff);
    const __m128i v128_10000 = _mm_set1_epi32(0x10000);
    const __m128i v128_f0000 = _mm_set1_epi32(0xf0000);
    const __m128i v128_bit24 = _mm_set1_epi32(1 << 24);
    const __m128i v128_bit25 = _mm_set1_epi32(1 << 25);
    const __m128i v128_bit26 = _mm_set1_epi32(1 << 26);
    const __m128i v128_bit27 = _mm_set1_epi32(1 << 27);
    const __m128i v128_bit31 = _mm_set1_epi32((int)0x80000000u);
    const __m256i v256_pop_mask = _mm256_set1_epi64x((long long)UINT64_C(0xffffffff0000ffff));
    const __m256i v256_bit24 = _mm256_set1_epi64x((long long)(UINT64_C(1) << 24));
    const __m256i v256_ffffff = _mm256_set1_epi64x(0x00ffffffLL);

    const uint16_t* const restrict cs16_all = st->tok_cs16;
    uint64_t* const restrict stk_flat = &st->t4_stk[0][0];
    uint64_t* const restrict recs_all = (uint64_t*)st->recs;
    const uint64_t* const restrict t_cls2 = wfk_t_cls2;
    const uint64_t* const restrict t_delim = &wfk_t_delim[0][0];

    while (active == 0xfu)
    {
        // 1. GPR-direct t_cls2 + t_delim loads (ZERO redundant XMM<->GPR round-trip on row!):
        const uint64_t p01 = (uint64_t)_mm_cvtsi128_si64(v_pos);
        const uint64_t p23 = (uint64_t)_mm_extract_epi64(v_pos, 1);
        const uint32_t cs0 = cs16_all[(uint32_t)p01];
        const uint32_t cs1 = cs16_all[(uint32_t)(p01 >> 32)];
        const uint32_t cs2 = cs16_all[(uint32_t)p23];
        const uint32_t cs3 = cs16_all[(uint32_t)(p23 >> 32)];

        const uint32_t wm = (uint32_t)m_want;
        const uint64_t rw0 = t_cls2[((wm & 1u) << 7) | (cs0 & 127u)];
        const uint64_t rw1 = t_cls2[((wm & 2u) << 6) | (cs1 & 127u)];
        const uint64_t rw2 = t_cls2[((wm & 4u) << 5) | (cs2 & 127u)];
        const uint64_t rw3 = t_cls2[((wm & 8u) << 4) | (cs3 & 127u)];
        const __m256i v_row = _mm256_set_epi64x((long long)rw3, (long long)rw2, (long long)rw1, (long long)rw0);
        const __m128i v_row_lo = _mm_set_epi32((int)(uint32_t)rw3, (int)(uint32_t)rw2, (int)(uint32_t)rw1, (int)(uint32_t)rw0);

        const __m128i v_s0_lo = _mm256_cvtepi64_epi32(v_s0);
        const uint64_t sl01 = (uint64_t)_mm_cvtsi128_si64(v_s0_lo);
        const uint64_t sl23 = (uint64_t)_mm_extract_epi64(v_s0_lo, 1);
        const uint32_t di0 = (((uint32_t)sl01 >> 16) & 0xf0u) | (((uint32_t)rw0 >> 20) & 15u);
        const uint32_t di1 = (((uint32_t)(sl01 >> 32) >> 16) & 0xf0u) | (((uint32_t)rw1 >> 20) & 15u);
        const uint32_t di2 = (((uint32_t)sl23 >> 16) & 0xf0u) | (((uint32_t)rw2 >> 20) & 15u);
        const uint32_t di3 = (((uint32_t)(sl23 >> 32) >> 16) & 0xf0u) | (((uint32_t)rw3 >> 20) & 15u);
        const __m128i d01 = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(t_delim + di0)),
                                               _mm_loadl_epi64((const __m128i*)(t_delim + di1)));
        const __m128i d23 = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(t_delim + di2)),
                                               _mm_loadl_epi64((const __m128i*)(t_delim + di3)));
        const __m256i v_dtr = _mm256_inserti128_si256(_mm256_castsi128_si256(d01), d23, 1);

        const __mmask8 m_delim = _mm_test_epi32_mask(v_row_lo, v128_bit24);
        const __m256i v_act = _mm256_mask_mov_epi64(v_row, m_delim, v_dtr);
        const __m128i v_act_lo = _mm256_cvtepi64_epi32(v_act);
        const __m128i v_ctrl = _mm256_cvtepi64_epi32(_mm256_srli_epi64(v_act, 56));

        const __mmask8 m_pop = _mm_cmpge_epu32_mask(_mm_and_si128(v_s0_lo, v128_f0000), _mm_and_si128(v_row_lo, v128_f0000));
        const __mmask8 m_not_pop = (__mmask8)((~m_pop) & 0xfu);
        const __m128i v_s1_lo = _mm256_cvtepi64_epi32(v_s1);
        const __mmask8 m_s1_sb = (__mmask8)(_mm_cmpeq_epi32_mask(_mm_and_si128(v_s1_lo, v128_f0000), v128_10000) |
                                            _mm_test_epi32_mask(v_s1_lo, v128_bit31));
        const __mmask8 m_cold = (__mmask8)((_mm_test_epi32_mask(v_ctrl, v128_80) |
                                            (_mm_test_epi32_mask(v_act_lo, v128_bit27) & m_s1_sb)) & m_not_pop);

        if (__builtin_expect(m_cold != 0u, 0))
        {
            _mm_storeu_si128((__m128i*)B->pos, v_pos);
            _mm_storeu_si128((__m128i*)B->sp, v_sp);
            _mm_storeu_si128((__m128i*)B->out, v_out);
            _mm256_storeu_si256((__m256i*)B->s0, v_s0);
            _mm256_storeu_si256((__m256i*)B->s1, v_s1);
            _mm256_storeu_si256((__m256i*)B->rows, v_row);
            B->m_want = m_want;
            wfk_t4_handle_cold_lanes(st, m_cold);
            v_pos = _mm_loadu_si128((const __m128i*)B->pos);
            v_sp = _mm_loadu_si128((const __m128i*)B->sp);
            v_out = _mm_loadu_si128((const __m128i*)B->out);
            v_s0 = _mm256_loadu_si256((const __m256i*)B->s0);
            v_s1 = _mm256_loadu_si256((const __m256i*)B->s1);
            m_want = B->m_want;
            const __mmask8 m_cdone = (__mmask8)(_mm_cmpge_epu32_mask(v_pos, v_end) &
                _mm_cmpeq_epi32_mask(_mm_and_si128(_mm256_cvtepi64_epi32(v_s0), v128_f0000), v128_zero));
            if (__builtin_expect(m_cdone != 0u, 0))
            {
                _mm_storeu_si128((__m128i*)B->fn_s0, v_fn_s0);
                _mm_storeu_si128((__m128i*)B->end, v_end);
                B->active = active;
                wfk_t4_refill_lanes(st, m_cdone, ord_n);
                v_pos = _mm_loadu_si128((const __m128i*)B->pos);
                v_fn_s0 = _mm_loadu_si128((const __m128i*)B->fn_s0);
                v_end = _mm_loadu_si128((const __m128i*)B->end);
                v_sp = _mm_loadu_si128((const __m128i*)B->sp);
                v_out = _mm_loadu_si128((const __m128i*)B->out);
                v_s0 = _mm256_loadu_si256((const __m256i*)B->s0);
                v_s1 = _mm256_loadu_si256((const __m256i*)B->s1);
                m_want = B->m_want;
                active = B->active;
            }
            continue;
        }

        const __m128i v_rel_pos = _mm_sub_epi32(v_pos, v_fn_s0);
        const __m128i v_s0_hi = _mm256_cvtepi64_epi32(_mm256_srli_epi64(v_s0, 32));
        const __m128i v_ctok = _mm_mask_mov_epi32(v_rel_pos, _mm_test_epi32_mask(v_ctrl, v128_40), v_s0_hi);
        const __mmask8 m_cr = _mm_test_epi32_mask(v_act_lo, v128_bit25);
        const __m128i v_aux_val = _mm_add_epi32(_mm_and_si128(_mm_srli_epi32(v_s0_lo, 24), v128_7f),
                                                _mm_maskz_mov_epi32((__mmask8)((~m_want) & 0xfu), v128_1));
        const __m128i v_crec_lo = _mm_or_si128(_mm_and_si128(v_act_lo, v128_ffff), _mm_maskz_slli_epi32(m_cr, v_aux_val, 16));
        const __m256i v_ctok64 = _mm256_slli_epi64(_mm256_cvtepu32_epi64(v_ctok), 32);
        const __m256i v_crec = _mm256_or_si256(_mm256_cvtepu32_epi64(v_crec_lo), v_ctok64);
        const __m256i v_rec = _mm256_mask_mov_epi64(v_crec, m_pop, _mm256_and_si256(v_s0, v256_pop_mask));

        const uint64_t o01 = (uint64_t)_mm_cvtsi128_si64(v_out);
        const uint64_t o23 = (uint64_t)_mm_extract_epi64(v_out, 1);
        const __m128i rec_lo = _mm256_castsi256_si128(v_rec);
        const __m128i rec_hi = _mm256_extracti128_si256(v_rec, 1);
        recs_all[(uint32_t)o01] = (uint64_t)_mm_cvtsi128_si64(rec_lo);
        recs_all[(uint32_t)(o01 >> 32)] = (uint64_t)_mm_extract_epi64(rec_lo, 1);
        recs_all[(uint32_t)o23] = (uint64_t)_mm_cvtsi128_si64(rec_hi);
        recs_all[(uint32_t)(o23 >> 32)] = (uint64_t)_mm_extract_epi64(rec_hi, 1);
        v_out = _mm_mask_add_epi32(v_out, (__mmask8)(m_pop | _mm_test_epi32_mask(v_ctrl, v128_1)), v_out, v128_1);

        const __mmask8 m_stk_pop = (__mmask8)(m_pop | _mm_test_epi32_mask(v_ctrl, v128_4));
        const __mmask8 m_stk_push = (__mmask8)(m_not_pop & _mm_test_epi32_mask(v_ctrl, v128_2));
        const __mmask8 m_stk_pr = (__mmask8)(m_not_pop & _mm_test_epi32_mask(v_ctrl, v128_8));
        const __mmask8 m_sp_gt = _mm_cmpgt_epu32_mask(v_sp, v_sp_min);
        const __m128i v_sp_prev = _mm_mask_sub_epi32(v_sp, m_sp_gt, v_sp, v128_1);

        const uint64_t spp01 = (uint64_t)_mm_cvtsi128_si64(v_sp_prev);
        const uint64_t spp23 = (uint64_t)_mm_extract_epi64(v_sp_prev, 1);
        const __m128i rl_lo = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(stk_flat + (uint32_t)spp01)),
                                                 _mm_loadl_epi64((const __m128i*)(stk_flat + (uint32_t)(spp01 >> 32))));
        const __m128i rl_hi = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(stk_flat + (uint32_t)spp23)),
                                                 _mm_loadl_epi64((const __m128i*)(stk_flat + (uint32_t)(spp23 >> 32))));
        const __m256i v_reloaded = _mm256_inserti128_si256(_mm256_castsi128_si256(rl_lo), rl_hi, 1);

        const uint64_t sp01 = (uint64_t)_mm_cvtsi128_si64(v_sp);
        const uint64_t sp23 = (uint64_t)_mm_extract_epi64(v_sp, 1);
        const __m128i s1_lo = _mm256_castsi256_si128(v_s1);
        const __m128i s1_hi = _mm256_extracti128_si256(v_s1, 1);
        stk_flat[(uint32_t)sp01] = (uint64_t)_mm_cvtsi128_si64(s1_lo);
        stk_flat[(uint32_t)(sp01 >> 32)] = (uint64_t)_mm_extract_epi64(s1_lo, 1);
        stk_flat[(uint32_t)sp23] = (uint64_t)_mm_cvtsi128_si64(s1_hi);
        stk_flat[(uint32_t)(sp23 >> 32)] = (uint64_t)_mm_extract_epi64(s1_hi, 1);

        const __m256i v_s0_stay = _mm256_mask_add_epi64(v_s0, _mm_test_epi32_mask(v_act_lo, v128_bit26), v_s0, v256_bit24);
        const __m256i v_new_s0 = _mm256_or_si256(_mm256_and_si256(_mm256_srli_epi64(v_act, 32), v256_ffffff), v_ctok64);
        const __m256i v_ns0 = _mm256_mask_mov_epi64(_mm256_mask_mov_epi64(v_s0_stay, m_stk_pr, v_new_s0), m_stk_pop, v_s1);
        v_s1 = _mm256_mask_mov_epi64(_mm256_mask_mov_epi64(v_s1, m_stk_push, v_s0), m_stk_pop, v_reloaded);
        v_s0 = v_ns0;
        v_sp = _mm_mask_add_epi32(v_sp, m_stk_push, v_sp, v128_1);
        v_sp = _mm_mask_sub_epi32(v_sp, (__mmask8)(m_stk_pop & m_sp_gt), v_sp, v128_1);

        const __mmask8 m_adv = (__mmask8)(m_not_pop & (~_mm_test_epi32_mask(v_ctrl, v128_10) & 0xfu));
        m_want = (__mmask8)((m_pop & m_want) | (m_not_pop & _mm_test_epi32_mask(v_ctrl, v128_20)));
        const __m128i v_skip = _mm_set_epi32((int)(cs3 >> 8), (int)(cs2 >> 8), (int)(cs1 >> 8), (int)(cs0 >> 8));
        v_pos = _mm_mask_add_epi32(v_pos, m_adv, v_pos, v_skip);

        const __mmask8 m_done = (__mmask8)(_mm_cmpge_epu32_mask(v_pos, v_end) &
            _mm_cmpeq_epi32_mask(_mm_and_si128(_mm256_cvtepi64_epi32(v_s0), v128_f0000), v128_zero));
        if (__builtin_expect(m_done != 0u, 0))
        {
            _mm_storeu_si128((__m128i*)B->pos, v_pos);
            _mm_storeu_si128((__m128i*)B->fn_s0, v_fn_s0);
            _mm_storeu_si128((__m128i*)B->end, v_end);
            _mm_storeu_si128((__m128i*)B->sp, v_sp);
            _mm_storeu_si128((__m128i*)B->out, v_out);
            _mm256_storeu_si256((__m256i*)B->s0, v_s0);
            _mm256_storeu_si256((__m256i*)B->s1, v_s1);
            B->m_want = m_want;
            B->active = active;
            wfk_t4_refill_lanes(st, m_done, ord_n);
            v_pos = _mm_loadu_si128((const __m128i*)B->pos);
            v_fn_s0 = _mm_loadu_si128((const __m128i*)B->fn_s0);
            v_end = _mm_loadu_si128((const __m128i*)B->end);
            v_sp = _mm_loadu_si128((const __m128i*)B->sp);
            v_out = _mm_loadu_si128((const __m128i*)B->out);
            v_s0 = _mm256_loadu_si256((const __m256i*)B->s0);
            v_s1 = _mm256_loadu_si256((const __m256i*)B->s1);
            m_want = B->m_want;
            active = B->active;
        }
    }

    _mm_storeu_si128((__m128i*)B->pos, v_pos);
    _mm_storeu_si128((__m128i*)B->sp, v_sp);
    _mm_storeu_si128((__m128i*)B->out, v_out);
    _mm256_storeu_si256((__m256i*)B->s0, v_s0);
    _mm256_storeu_si256((__m256i*)B->s1, v_s1);
    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        if (((active >> k) & 1u) == 0u) continue;
        wfk_t4_finish_tail_lane(st, &meta[k], k, B->pos[k], B->sp[k], B->out[k], B->s0[k], B->s1[k], ((m_want >> k) & 1u) ? 128u : 0u);
    }
    st->rec_used = B->rec_total;
    st->rec_alloc = B->rec_alloc;
}

// ---------- C1-T2: Zero-Spill 2-Lane AVX-512VL SIMD Across 2 Function Bodies ----------
static void wfk_pass_c1_t2(WfkState* st)
{
    const WfkCorpus* const c = st->corpus;
    const uint32_t nf = c->hdr.n_funcs, ord_n = st->covered_funcs;
    for (uint32_t i = 0u; i < nf; i += 1u) if (st->fn_covered[i] == 0u) { st->fn_ranges[i].rec_start = 1u; st->fn_ranges[i].rec_count = 0u; }

    WfkT4LaneMeta* const meta = st->t4_meta;
    WfkT4ColdBox* const B = &st->t4_box;
    memset(B, 0, sizeof(*B));
    B->rec_alloc = 1u;

    for (uint32_t k = 0u; k < 2u; k += 1u)
    {
        while (B->ord_idx < ord_n && c->funcs[st->t4_order[B->ord_idx]].tok_count == 0u)
        {
            const uint32_t efi = st->t4_order[B->ord_idx++];
            st->fn_ranges[efi].rec_start = B->rec_alloc; st->fn_ranges[efi].rec_count = 0u;
        }
        if (B->ord_idx < ord_n)
        {
            const uint32_t fi = st->t4_order[B->ord_idx++];
            const uint32_t budget = c->funcs[fi].tok_count * 2u + 32u;
            wfk_t4_load_lane_scalar(st, &meta[k], k, fi, B->rec_alloc, budget - 2u,
                &B->pos[k], &B->fn_s0[k], &B->end[k], &B->sp[k], &B->out[k], &B->s0[k], &B->s1[k], &B->m_want);
            B->rec_alloc += budget;
            B->active |= (1u << k);
        }
    }

    __m128i v_pos = _mm_loadu_si128((const __m128i*)B->pos);
    __m128i v_fn_s0 = _mm_loadu_si128((const __m128i*)B->fn_s0);
    __m128i v_end = _mm_loadu_si128((const __m128i*)B->end);
    __m128i v_sp = _mm_loadu_si128((const __m128i*)B->sp);
    __m128i v_out = _mm_loadu_si128((const __m128i*)B->out);
    __m128i v_s0 = _mm_loadu_si128((const __m128i*)B->s0);
    __m128i v_s1 = _mm_loadu_si128((const __m128i*)B->s1);
    __mmask8 m_want = B->m_want;
    uint32_t active = B->active;

    const __m128i v_sp_min = _mm_set_epi32(0, 0, (int)WFK_MAX_STK, 0);
    const __m128i v128_zero = _mm_setzero_si128();
    const __m128i v128_1 = _mm_set1_epi32(1);
    const __m128i v128_2 = _mm_set1_epi32(2);
    const __m128i v128_4 = _mm_set1_epi32(4);
    const __m128i v128_8 = _mm_set1_epi32(8);
    const __m128i v128_10 = _mm_set1_epi32(0x10);
    const __m128i v128_20 = _mm_set1_epi32(0x20);
    const __m128i v128_40 = _mm_set1_epi32(0x40);
    const __m128i v128_7f = _mm_set1_epi32(0x7f);
    const __m128i v128_80 = _mm_set1_epi32(0x80);
    const __m128i v128_ffff = _mm_set1_epi32(0xffff);
    const __m128i v128_10000 = _mm_set1_epi32(0x10000);
    const __m128i v128_f0000 = _mm_set1_epi32(0xf0000);
    const __m128i v128_bit24 = _mm_set1_epi32(1 << 24);
    const __m128i v128_bit25 = _mm_set1_epi32(1 << 25);
    const __m128i v128_bit26 = _mm_set1_epi32(1 << 26);
    const __m128i v128_bit27 = _mm_set1_epi32(1 << 27);
    const __m128i v128_bit31 = _mm_set1_epi32((int)0x80000000u);
    const __m128i v128_pop_mask = _mm_set1_epi64x((long long)UINT64_C(0xffffffff0000ffff));
    const __m128i v128_bit24_64 = _mm_set1_epi64x((long long)(UINT64_C(1) << 24));
    const __m128i v128_ffffff_64 = _mm_set1_epi64x(0x00ffffffLL);

    const uint16_t* const restrict cs16_all = st->tok_cs16;
    uint64_t* const restrict stk_flat = &st->t4_stk[0][0];
    uint64_t* const restrict recs_all = (uint64_t*)st->recs;
    const uint64_t* const restrict t_cls2 = wfk_t_cls2;
    const uint64_t* const restrict t_delim = &wfk_t_delim[0][0];

    while (active == 3u)
    {
        const uint64_t p01 = (uint64_t)_mm_cvtsi128_si64(v_pos);
        const uint32_t cs0 = cs16_all[(uint32_t)p01];
        const uint32_t cs1 = cs16_all[(uint32_t)(p01 >> 32)];
        const uint32_t wm = (uint32_t)m_want;
        const uint64_t rw0 = t_cls2[((wm & 1u) << 7) | (cs0 & 127u)];
        const uint64_t rw1 = t_cls2[((wm & 2u) << 6) | (cs1 & 127u)];
        const __m128i v_row = _mm_set_epi64x((long long)rw1, (long long)rw0);
        const __m128i v_row_lo = _mm_set_epi32(0, 0, (int)(uint32_t)rw1, (int)(uint32_t)rw0);

        const __m128i v_s0_lo = _mm_cvtepi64_epi32(v_s0);
        const uint64_t sl01 = (uint64_t)_mm_cvtsi128_si64(v_s0_lo);
        const uint32_t di0 = (((uint32_t)sl01 >> 16) & 0xf0u) | (((uint32_t)rw0 >> 20) & 15u);
        const uint32_t di1 = (((uint32_t)(sl01 >> 32) >> 16) & 0xf0u) | (((uint32_t)rw1 >> 20) & 15u);
        const __m128i v_dtr = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(t_delim + di0)),
                                                 _mm_loadl_epi64((const __m128i*)(t_delim + di1)));

        const __mmask8 m_delim = (__mmask8)(_mm_test_epi32_mask(v_row_lo, v128_bit24) & 3u);
        const __m128i v_act = _mm_mask_mov_epi64(v_row, m_delim, v_dtr);
        const __m128i v_act_lo = _mm_cvtepi64_epi32(v_act);
        const __m128i v_ctrl = _mm_cvtepi64_epi32(_mm_srli_epi64(v_act, 56));

        const __mmask8 m_pop = (__mmask8)(_mm_cmpge_epu32_mask(_mm_and_si128(v_s0_lo, v128_f0000), _mm_and_si128(v_row_lo, v128_f0000)) & 3u);
        const __mmask8 m_not_pop = (__mmask8)((~m_pop) & 3u);
        const __m128i v_s1_lo = _mm_cvtepi64_epi32(v_s1);
        const __mmask8 m_s1_sb = (__mmask8)((_mm_cmpeq_epi32_mask(_mm_and_si128(v_s1_lo, v128_f0000), v128_10000) |
                                             _mm_test_epi32_mask(v_s1_lo, v128_bit31)) & 3u);
        const __mmask8 m_cold = (__mmask8)((_mm_test_epi32_mask(v_ctrl, v128_80) |
                                            (_mm_test_epi32_mask(v_act_lo, v128_bit27) & m_s1_sb)) & m_not_pop);

        if (__builtin_expect(m_cold != 0u, 0))
        {
            _mm_storeu_si128((__m128i*)B->pos, v_pos);
            _mm_storeu_si128((__m128i*)B->sp, v_sp);
            _mm_storeu_si128((__m128i*)B->out, v_out);
            _mm_storeu_si128((__m128i*)B->s0, v_s0);
            _mm_storeu_si128((__m128i*)B->s1, v_s1);
            _mm_storeu_si128((__m128i*)B->rows, v_row);
            B->m_want = m_want;
            wfk_t4_handle_cold_lanes(st, m_cold);
            v_pos = _mm_loadu_si128((const __m128i*)B->pos);
            v_sp = _mm_loadu_si128((const __m128i*)B->sp);
            v_out = _mm_loadu_si128((const __m128i*)B->out);
            v_s0 = _mm_loadu_si128((const __m128i*)B->s0);
            v_s1 = _mm_loadu_si128((const __m128i*)B->s1);
            m_want = B->m_want;
            const __mmask8 m_cdone = (__mmask8)(_mm_cmpge_epu32_mask(v_pos, v_end) &
                _mm_cmpeq_epi32_mask(_mm_and_si128(_mm_cvtepi64_epi32(v_s0), v128_f0000), v128_zero) & 3u);
            if (__builtin_expect(m_cdone != 0u, 0))
            {
                _mm_storeu_si128((__m128i*)B->fn_s0, v_fn_s0);
                _mm_storeu_si128((__m128i*)B->end, v_end);
                B->active = active;
                wfk_t4_refill_lanes(st, m_cdone, ord_n);
                v_pos = _mm_loadu_si128((const __m128i*)B->pos);
                v_fn_s0 = _mm_loadu_si128((const __m128i*)B->fn_s0);
                v_end = _mm_loadu_si128((const __m128i*)B->end);
                v_sp = _mm_loadu_si128((const __m128i*)B->sp);
                v_out = _mm_loadu_si128((const __m128i*)B->out);
                v_s0 = _mm_loadu_si128((const __m128i*)B->s0);
                v_s1 = _mm_loadu_si128((const __m128i*)B->s1);
                m_want = B->m_want;
                active = B->active;
            }
            continue;
        }

        const __m128i v_rel_pos = _mm_sub_epi32(v_pos, v_fn_s0);
        const __m128i v_s0_hi = _mm_cvtepi64_epi32(_mm_srli_epi64(v_s0, 32));
        const __m128i v_ctok = _mm_mask_mov_epi32(v_rel_pos, (__mmask8)(_mm_test_epi32_mask(v_ctrl, v128_40) & 3u), v_s0_hi);
        const __mmask8 m_cr = (__mmask8)(_mm_test_epi32_mask(v_act_lo, v128_bit25) & 3u);
        const __m128i v_aux_val = _mm_add_epi32(_mm_and_si128(_mm_srli_epi32(v_s0_lo, 24), v128_7f),
                                                _mm_maskz_mov_epi32((__mmask8)((~m_want) & 3u), v128_1));
        const __m128i v_crec_lo = _mm_or_si128(_mm_and_si128(v_act_lo, v128_ffff), _mm_maskz_slli_epi32(m_cr, v_aux_val, 16));
        const __m128i v_ctok64 = _mm_slli_epi64(_mm_cvtepu32_epi64(v_ctok), 32);
        const __m128i v_crec = _mm_or_si128(_mm_cvtepu32_epi64(v_crec_lo), v_ctok64);
        const __m128i v_rec = _mm_mask_mov_epi64(v_crec, m_pop, _mm_and_si128(v_s0, v128_pop_mask));

        const uint64_t o01 = (uint64_t)_mm_cvtsi128_si64(v_out);
        recs_all[(uint32_t)o01] = (uint64_t)_mm_cvtsi128_si64(v_rec);
        recs_all[(uint32_t)(o01 >> 32)] = (uint64_t)_mm_extract_epi64(v_rec, 1);
        v_out = _mm_mask_add_epi32(v_out, (__mmask8)((m_pop | _mm_test_epi32_mask(v_ctrl, v128_1)) & 3u), v_out, v128_1);

        const __mmask8 m_stk_pop = (__mmask8)((m_pop | _mm_test_epi32_mask(v_ctrl, v128_4)) & 3u);
        const __mmask8 m_stk_push = (__mmask8)(m_not_pop & _mm_test_epi32_mask(v_ctrl, v128_2));
        const __mmask8 m_stk_pr = (__mmask8)(m_not_pop & _mm_test_epi32_mask(v_ctrl, v128_8));
        const __mmask8 m_sp_gt = (__mmask8)(_mm_cmpgt_epu32_mask(v_sp, v_sp_min) & 3u);
        const __m128i v_sp_prev = _mm_mask_sub_epi32(v_sp, m_sp_gt, v_sp, v128_1);

        const uint64_t spp01 = (uint64_t)_mm_cvtsi128_si64(v_sp_prev);
        const __m128i v_reloaded = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(stk_flat + (uint32_t)spp01)),
                                                      _mm_loadl_epi64((const __m128i*)(stk_flat + (uint32_t)(spp01 >> 32))));
        const uint64_t sp01 = (uint64_t)_mm_cvtsi128_si64(v_sp);
        stk_flat[(uint32_t)sp01] = (uint64_t)_mm_cvtsi128_si64(v_s1);
        stk_flat[(uint32_t)(sp01 >> 32)] = (uint64_t)_mm_extract_epi64(v_s1, 1);

        const __m128i v_s0_stay = _mm_mask_add_epi64(v_s0, (__mmask8)(_mm_test_epi32_mask(v_act_lo, v128_bit26) & 3u), v_s0, v128_bit24_64);
        const __m128i v_new_s0 = _mm_or_si128(_mm_and_si128(_mm_srli_epi64(v_act, 32), v128_ffffff_64), v_ctok64);
        const __m128i v_ns0 = _mm_mask_mov_epi64(_mm_mask_mov_epi64(v_s0_stay, m_stk_pr, v_new_s0), m_stk_pop, v_s1);
        v_s1 = _mm_mask_mov_epi64(_mm_mask_mov_epi64(v_s1, m_stk_push, v_s0), m_stk_pop, v_reloaded);
        v_s0 = v_ns0;
        v_sp = _mm_mask_add_epi32(v_sp, m_stk_push, v_sp, v128_1);
        v_sp = _mm_mask_sub_epi32(v_sp, (__mmask8)(m_stk_pop & m_sp_gt), v_sp, v128_1);

        const __mmask8 m_adv = (__mmask8)(m_not_pop & (~_mm_test_epi32_mask(v_ctrl, v128_10) & 3u));
        m_want = (__mmask8)((m_pop & m_want) | (m_not_pop & _mm_test_epi32_mask(v_ctrl, v128_20)));
        const __m128i v_skip = _mm_set_epi32(0, 0, (int)(cs1 >> 8), (int)(cs0 >> 8));
        v_pos = _mm_mask_add_epi32(v_pos, m_adv, v_pos, v_skip);

        const __mmask8 m_done = (__mmask8)(_mm_cmpge_epu32_mask(v_pos, v_end) &
            _mm_cmpeq_epi32_mask(_mm_and_si128(_mm_cvtepi64_epi32(v_s0), v128_f0000), v128_zero) & 3u);
        if (__builtin_expect(m_done != 0u, 0))
        {
            _mm_storeu_si128((__m128i*)B->pos, v_pos);
            _mm_storeu_si128((__m128i*)B->fn_s0, v_fn_s0);
            _mm_storeu_si128((__m128i*)B->end, v_end);
            _mm_storeu_si128((__m128i*)B->sp, v_sp);
            _mm_storeu_si128((__m128i*)B->out, v_out);
            _mm_storeu_si128((__m128i*)B->s0, v_s0);
            _mm_storeu_si128((__m128i*)B->s1, v_s1);
            B->m_want = m_want;
            B->active = active;
            wfk_t4_refill_lanes(st, m_done, ord_n);
            v_pos = _mm_loadu_si128((const __m128i*)B->pos);
            v_fn_s0 = _mm_loadu_si128((const __m128i*)B->fn_s0);
            v_end = _mm_loadu_si128((const __m128i*)B->end);
            v_sp = _mm_loadu_si128((const __m128i*)B->sp);
            v_out = _mm_loadu_si128((const __m128i*)B->out);
            v_s0 = _mm_loadu_si128((const __m128i*)B->s0);
            v_s1 = _mm_loadu_si128((const __m128i*)B->s1);
            m_want = B->m_want;
            active = B->active;
        }
    }

    _mm_storeu_si128((__m128i*)B->pos, v_pos);
    _mm_storeu_si128((__m128i*)B->sp, v_sp);
    _mm_storeu_si128((__m128i*)B->out, v_out);
    _mm_storeu_si128((__m128i*)B->s0, v_s0);
    _mm_storeu_si128((__m128i*)B->s1, v_s1);
    for (uint32_t k = 0u; k < 2u; k += 1u)
    {
        if (((active >> k) & 1u) == 0u) continue;
        wfk_t4_finish_tail_lane(st, &meta[k], k, B->pos[k], B->sp[k], B->out[k], B->s0[k], B->s1[k], ((m_want >> k) & 1u) ? 128u : 0u);
    }
    st->rec_used = B->rec_total;
    st->rec_alloc = B->rec_alloc;
}

// ---------- C1-T2-br: 2-Stream Predicted-Branch Interleaved Pushdown ----------
static void wfk_pass_c1_t2_br(WfkState* st)
{
    const WfkCorpus* const c = st->corpus;
    const uint32_t nf = c->hdr.n_funcs, ord_n = st->covered_funcs;
    for (uint32_t i = 0u; i < nf; i += 1u) if (st->fn_covered[i] == 0u) { st->fn_ranges[i].rec_start = 1u; st->fn_ranges[i].rec_count = 0u; }

    WfkT4LaneMeta* const meta = st->t4_meta;
    WfkT4ColdBox* const B = &st->t4_box;
    memset(B, 0, sizeof(*B));
    B->rec_alloc = 1u;
    for (uint32_t k = 0u; k < 2u; k += 1u)
    {
        while (B->ord_idx < ord_n && c->funcs[st->t4_order[B->ord_idx]].tok_count == 0u)
        {
            const uint32_t efi = st->t4_order[B->ord_idx++];
            st->fn_ranges[efi].rec_start = B->rec_alloc; st->fn_ranges[efi].rec_count = 0u;
        }
        if (B->ord_idx < ord_n)
        {
            const uint32_t fi = st->t4_order[B->ord_idx++];
            const uint32_t budget = c->funcs[fi].tok_count * 2u + 32u;
            wfk_t4_load_lane_scalar(st, &meta[k], k, fi, B->rec_alloc, budget - 2u,
                &B->pos[k], &B->fn_s0[k], &B->end[k], &B->sp[k], &B->out[k], &B->s0[k], &B->s1[k], &B->m_want);
            B->rec_alloc += budget;
            B->active |= (1u << k);
        }
    }

    const uint64_t root = wfk_pack_stk(0u, 0u, 0u, WFK_ROLE_ROOT, 0u, 0u);
    const uint16_t* const restrict cs16_all = st->tok_cs16;
    uint64_t* const restrict stk_flat = &st->t4_stk[0][0];
    uint64_t* const restrict recs_all = (uint64_t*)st->recs;
    const uint64_t* const restrict t_cls2 = wfk_t_cls2;
    const uint64_t* const restrict t_delim = &wfk_t_delim[0][0];

    uint32_t p0 = B->pos[0], p1 = B->pos[1];
    uint32_t f0 = B->fn_s0[0], f1 = B->fn_s0[1];
    uint32_t e0 = B->end[0], e1 = B->end[1];
    uint32_t sp0 = B->sp[0], sp1 = B->sp[1];
    uint32_t o0 = B->out[0], o1 = B->out[1];
    uint64_t s00 = B->s0[0], s01 = B->s0[1];
    uint64_t s10 = B->s1[0], s11 = B->s1[1];
    uint32_t w0 = (B->m_want & 1u) ? 128u : 0u, w1 = (B->m_want & 2u) ? 128u : 0u;
    uint32_t active = B->active;

    while (active == 3u)
    {
        const uint32_t cs0 = cs16_all[p0], cs1 = cs16_all[p1];
        const uint64_t rw0 = t_cls2[w0 | (cs0 & 127u)];
        const uint64_t rw1 = t_cls2[w1 | (cs1 & 127u)];

        // Lane 0 step:
        if ((((uint32_t)s00 >> 16) & 15u) >= (((uint32_t)rw0 >> 16) & 15u))
        {
            recs_all[o0++] = s00 & UINT64_C(0xffffffff0000ffff);
            s00 = s10;
            s10 = sp0 > 0u ? stk_flat[--sp0] : root;
        }
        else
        {
            uint64_t a0 = rw0;
            if (((uint32_t)rw0 >> 24) & 1u) a0 = t_delim[((((uint32_t)s00 >> 16) & 0xf0u) | (((uint32_t)rw0 >> 20) & 15u))];
            const uint32_t c0 = (uint32_t)(a0 >> 56);
            if (__builtin_expect((c0 & 0x80u) != 0u || ((((uint32_t)a0 >> 27) & 1u) != 0u &&
                ((((uint32_t)s10 & 0x0f0000u) == 0x010000u) || ((uint32_t)s10 >> 31) != 0u)), 0))
            {
                B->pos[0] = p0; B->sp[0] = sp0; B->out[0] = o0; B->s0[0] = s00; B->s1[0] = s10; B->rows[0] = rw0;
                B->m_want = (__mmask8)((w0 ? 1u : 0u) | (w1 ? 2u : 0u));
                wfk_t4_handle_cold_lanes(st, 1u);
                p0 = B->pos[0]; sp0 = B->sp[0]; o0 = B->out[0]; s00 = B->s0[0]; s10 = B->s1[0];
                w0 = (B->m_want & 1u) ? 128u : 0u;
            }
            else
            {
                const uint32_t ct0 = (c0 & WFK_C_STOK) ? (uint32_t)(s00 >> 32) : (p0 - f0);
                if (c0 & WFK_C_EMIT)
                {
                    uint32_t ax = 0u;
                    if (__builtin_expect(((uint32_t)a0 >> 25) & 1u, 0)) ax = (((uint32_t)s00 >> 24) & 127u) + ((w0 >> 7) ^ 1u);
                    recs_all[o0++] = (a0 & 0xffffu) | ((uint64_t)ax << 16) | ((uint64_t)ct0 << 32);
                }
                if (c0 & WFK_C_PUSH) { stk_flat[sp0++] = s10; s10 = s00; s00 = ((a0 >> 32) & 0x00ffffffu) | ((uint64_t)ct0 << 32); }
                else if (c0 & WFK_C_POP) { s00 = s10; s10 = sp0 > 0u ? stk_flat[--sp0] : root; }
                else if (c0 & WFK_C_PR) { s00 = ((a0 >> 32) & 0x00ffffffu) | ((uint64_t)ct0 << 32); }
                else if (__builtin_expect(((uint32_t)a0 >> 26) & 1u, 0)) { s00 += UINT64_C(1) << 24; }
                w0 = (c0 & WFK_C_WANT) << 2;
                if (__builtin_expect((c0 & WFK_C_NADV) == 0u, 1)) p0 += cs0 >> 8;
            }
        }

        // Lane 1 step:
        if ((((uint32_t)s01 >> 16) & 15u) >= (((uint32_t)rw1 >> 16) & 15u))
        {
            recs_all[o1++] = s01 & UINT64_C(0xffffffff0000ffff);
            s01 = s11;
            s11 = sp1 > WFK_MAX_STK ? stk_flat[--sp1] : root;
        }
        else
        {
            uint64_t a1 = rw1;
            if (((uint32_t)rw1 >> 24) & 1u) a1 = t_delim[((((uint32_t)s01 >> 16) & 0xf0u) | (((uint32_t)rw1 >> 20) & 15u))];
            const uint32_t c1 = (uint32_t)(a1 >> 56);
            if (__builtin_expect((c1 & 0x80u) != 0u || ((((uint32_t)a1 >> 27) & 1u) != 0u &&
                ((((uint32_t)s11 & 0x0f0000u) == 0x010000u) || ((uint32_t)s11 >> 31) != 0u)), 0))
            {
                B->pos[1] = p1; B->sp[1] = sp1; B->out[1] = o1; B->s0[1] = s01; B->s1[1] = s11; B->rows[1] = rw1;
                B->m_want = (__mmask8)((w0 ? 1u : 0u) | (w1 ? 2u : 0u));
                wfk_t4_handle_cold_lanes(st, 2u);
                p1 = B->pos[1]; sp1 = B->sp[1]; o1 = B->out[1]; s01 = B->s0[1]; s11 = B->s1[1];
                w1 = (B->m_want & 2u) ? 128u : 0u;
            }
            else
            {
                const uint32_t ct1 = (c1 & WFK_C_STOK) ? (uint32_t)(s01 >> 32) : (p1 - f1);
                if (c1 & WFK_C_EMIT)
                {
                    uint32_t ax = 0u;
                    if (__builtin_expect(((uint32_t)a1 >> 25) & 1u, 0)) ax = (((uint32_t)s01 >> 24) & 127u) + ((w1 >> 7) ^ 1u);
                    recs_all[o1++] = (a1 & 0xffffu) | ((uint64_t)ax << 16) | ((uint64_t)ct1 << 32);
                }
                if (c1 & WFK_C_PUSH) { stk_flat[sp1++] = s11; s11 = s01; s01 = ((a1 >> 32) & 0x00ffffffu) | ((uint64_t)ct1 << 32); }
                else if (c1 & WFK_C_POP) { s01 = s11; s11 = sp1 > WFK_MAX_STK ? stk_flat[--sp1] : root; }
                else if (c1 & WFK_C_PR) { s01 = ((a1 >> 32) & 0x00ffffffu) | ((uint64_t)ct1 << 32); }
                else if (__builtin_expect(((uint32_t)a1 >> 26) & 1u, 0)) { s01 += UINT64_C(1) << 24; }
                w1 = (c1 & WFK_C_WANT) << 2;
                if (__builtin_expect((c1 & WFK_C_NADV) == 0u, 1)) p1 += cs1 >> 8;
            }
        }

        const __mmask8 m_done = (__mmask8)(((p0 >= e0 && ((uint32_t)s00 & 0x0f0000u) == 0u) ? 1u : 0u) |
                                           ((p1 >= e1 && ((uint32_t)s01 & 0x0f0000u) == 0u) ? 2u : 0u));
        if (__builtin_expect(m_done != 0u, 0))
        {
            B->pos[0] = p0; B->pos[1] = p1; B->fn_s0[0] = f0; B->fn_s0[1] = f1; B->end[0] = e0; B->end[1] = e1;
            B->sp[0] = sp0; B->sp[1] = sp1; B->out[0] = o0; B->out[1] = o1;
            B->s0[0] = s00; B->s0[1] = s01; B->s1[0] = s10; B->s1[1] = s11;
            B->m_want = (__mmask8)((w0 ? 1u : 0u) | (w1 ? 2u : 0u));
            B->active = active;
            wfk_t4_refill_lanes(st, m_done, ord_n);
            p0 = B->pos[0]; p1 = B->pos[1]; f0 = B->fn_s0[0]; f1 = B->fn_s0[1]; e0 = B->end[0]; e1 = B->end[1];
            sp0 = B->sp[0]; sp1 = B->sp[1]; o0 = B->out[0]; o1 = B->out[1];
            s00 = B->s0[0]; s01 = B->s0[1]; s10 = B->s1[0]; s11 = B->s1[1];
            w0 = (B->m_want & 1u) ? 128u : 0u; w1 = (B->m_want & 2u) ? 128u : 0u;
            active = B->active;
        }
    }

    if (active & 1u) wfk_t4_finish_tail_lane(st, &meta[0], 0u, p0, sp0, o0, s00, s10, w0);
    if (active & 2u) wfk_t4_finish_tail_lane(st, &meta[1], 1u, p1, sp1, o1, s01, s11, w1);
    st->rec_used = B->rec_total;
    st->rec_alloc = B->rec_alloc;
}

// ---------- C1-T4-br: 4-Lane AVX-512VL with Predicted Branches on Delim/Pop/Push ----------
static void wfk_pass_c1_t4_br(WfkState* st)
{
    const WfkCorpus* const c = st->corpus;
    const uint32_t nf = c->hdr.n_funcs, ord_n = st->covered_funcs;
    for (uint32_t i = 0u; i < nf; i += 1u) if (st->fn_covered[i] == 0u) { st->fn_ranges[i].rec_start = 1u; st->fn_ranges[i].rec_count = 0u; }

    WfkT4LaneMeta* const meta = st->t4_meta;
    WfkT4ColdBox* const B = &st->t4_box;
    memset(B, 0, sizeof(*B));
    B->rec_alloc = 1u;

    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        while (B->ord_idx < ord_n && c->funcs[st->t4_order[B->ord_idx]].tok_count == 0u)
        {
            const uint32_t efi = st->t4_order[B->ord_idx++];
            st->fn_ranges[efi].rec_start = B->rec_alloc; st->fn_ranges[efi].rec_count = 0u;
        }
        if (B->ord_idx < ord_n)
        {
            const uint32_t fi = st->t4_order[B->ord_idx++];
            const uint32_t budget = c->funcs[fi].tok_count * 2u + 32u;
            wfk_t4_load_lane_scalar(st, &meta[k], k, fi, B->rec_alloc, budget - 2u,
                &B->pos[k], &B->fn_s0[k], &B->end[k], &B->sp[k], &B->out[k], &B->s0[k], &B->s1[k], &B->m_want);
            B->rec_alloc += budget;
            B->active |= (1u << k);
        }
    }

    __m128i v_pos = _mm_loadu_si128((const __m128i*)B->pos);
    __m128i v_fn_s0 = _mm_loadu_si128((const __m128i*)B->fn_s0);
    __m128i v_end = _mm_loadu_si128((const __m128i*)B->end);
    __m128i v_sp = _mm_loadu_si128((const __m128i*)B->sp);
    __m128i v_out = _mm_loadu_si128((const __m128i*)B->out);
    __m256i v_s0 = _mm256_loadu_si256((const __m256i*)B->s0);
    __m256i v_s1 = _mm256_loadu_si256((const __m256i*)B->s1);
    __mmask8 m_want = B->m_want;
    uint32_t active = B->active;

    const __m128i v_sp_min = _mm_set_epi32((int)(3u * WFK_MAX_STK), (int)(2u * WFK_MAX_STK), (int)WFK_MAX_STK, 0);
    const __m128i v128_zero = _mm_setzero_si128();
    const __m128i v128_1 = _mm_set1_epi32(1);
    const __m128i v128_2 = _mm_set1_epi32(2);
    const __m128i v128_4 = _mm_set1_epi32(4);
    const __m128i v128_8 = _mm_set1_epi32(8);
    const __m128i v128_10 = _mm_set1_epi32(0x10);
    const __m128i v128_20 = _mm_set1_epi32(0x20);
    const __m128i v128_40 = _mm_set1_epi32(0x40);
    const __m128i v128_7f = _mm_set1_epi32(0x7f);
    const __m128i v128_80 = _mm_set1_epi32(0x80);
    const __m128i v128_ffff = _mm_set1_epi32(0xffff);
    const __m128i v128_10000 = _mm_set1_epi32(0x10000);
    const __m128i v128_f0000 = _mm_set1_epi32(0xf0000);
    const __m128i v128_bit24 = _mm_set1_epi32(1 << 24);
    const __m128i v128_bit25 = _mm_set1_epi32(1 << 25);
    const __m128i v128_bit26 = _mm_set1_epi32(1 << 26);
    const __m128i v128_bit27 = _mm_set1_epi32(1 << 27);
    const __m128i v128_bit31 = _mm_set1_epi32((int)0x80000000u);
    const __m256i v256_pop_mask = _mm256_set1_epi64x((long long)UINT64_C(0xffffffff0000ffff));
    const __m256i v256_bit24 = _mm256_set1_epi64x((long long)(UINT64_C(1) << 24));
    const __m256i v256_ffffff = _mm256_set1_epi64x(0x00ffffffLL);

    const uint16_t* const restrict cs16_all = st->tok_cs16;
    uint64_t* const restrict stk_flat = &st->t4_stk[0][0];
    uint64_t* const restrict recs_all = (uint64_t*)st->recs;
    const uint64_t* const restrict t_cls2 = wfk_t_cls2;
    const uint64_t* const restrict t_delim = &wfk_t_delim[0][0];

    while (active == 0xfu)
    {
        const uint64_t p01 = (uint64_t)_mm_cvtsi128_si64(v_pos);
        const uint64_t p23 = (uint64_t)_mm_extract_epi64(v_pos, 1);
        const uint32_t cs0 = cs16_all[(uint32_t)p01];
        const uint32_t cs1 = cs16_all[(uint32_t)(p01 >> 32)];
        const uint32_t cs2 = cs16_all[(uint32_t)p23];
        const uint32_t cs3 = cs16_all[(uint32_t)(p23 >> 32)];

        const uint32_t wm = (uint32_t)m_want;
        const uint64_t rw0 = t_cls2[((wm & 1u) << 7) | (cs0 & 127u)];
        const uint64_t rw1 = t_cls2[((wm & 2u) << 6) | (cs1 & 127u)];
        const uint64_t rw2 = t_cls2[((wm & 4u) << 5) | (cs2 & 127u)];
        const uint64_t rw3 = t_cls2[((wm & 8u) << 4) | (cs3 & 127u)];
        const __m256i v_row = _mm256_set_epi64x((long long)rw3, (long long)rw2, (long long)rw1, (long long)rw0);
        const __m128i v_row_lo = _mm_set_epi32((int)(uint32_t)rw3, (int)(uint32_t)rw2, (int)(uint32_t)rw1, (int)(uint32_t)rw0);
        const __m128i v_s0_lo = _mm256_cvtepi64_epi32(v_s0);

        const __mmask8 m_delim = _mm_test_epi32_mask(v_row_lo, v128_bit24);
        __m256i v_act = v_row;
        if (m_delim != 0u)
        {
            const uint64_t sl01 = (uint64_t)_mm_cvtsi128_si64(v_s0_lo);
            const uint64_t sl23 = (uint64_t)_mm_extract_epi64(v_s0_lo, 1);
            const uint32_t di0 = (((uint32_t)sl01 >> 16) & 0xf0u) | (((uint32_t)rw0 >> 20) & 15u);
            const uint32_t di1 = (((uint32_t)(sl01 >> 32) >> 16) & 0xf0u) | (((uint32_t)rw1 >> 20) & 15u);
            const uint32_t di2 = (((uint32_t)sl23 >> 16) & 0xf0u) | (((uint32_t)rw2 >> 20) & 15u);
            const uint32_t di3 = (((uint32_t)(sl23 >> 32) >> 16) & 0xf0u) | (((uint32_t)rw3 >> 20) & 15u);
            const __m128i d01 = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(t_delim + di0)),
                                                   _mm_loadl_epi64((const __m128i*)(t_delim + di1)));
            const __m128i d23 = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(t_delim + di2)),
                                                   _mm_loadl_epi64((const __m128i*)(t_delim + di3)));
            v_act = _mm256_mask_mov_epi64(v_row, m_delim, _mm256_inserti128_si256(_mm256_castsi128_si256(d01), d23, 1));
        }

        const __m128i v_act_lo = _mm256_cvtepi64_epi32(v_act);
        const __m128i v_ctrl = _mm256_cvtepi64_epi32(_mm256_srli_epi64(v_act, 56));
        const __mmask8 m_pop = _mm_cmpge_epu32_mask(_mm_and_si128(v_s0_lo, v128_f0000), _mm_and_si128(v_row_lo, v128_f0000));
        const __mmask8 m_not_pop = (__mmask8)((~m_pop) & 0xfu);
        const __m128i v_s1_lo = _mm256_cvtepi64_epi32(v_s1);
        const __mmask8 m_s1_sb = (__mmask8)(_mm_cmpeq_epi32_mask(_mm_and_si128(v_s1_lo, v128_f0000), v128_10000) |
                                            _mm_test_epi32_mask(v_s1_lo, v128_bit31));
        const __mmask8 m_cold = (__mmask8)((_mm_test_epi32_mask(v_ctrl, v128_80) |
                                            (_mm_test_epi32_mask(v_act_lo, v128_bit27) & m_s1_sb)) & m_not_pop);

        if (__builtin_expect(m_cold != 0u, 0))
        {
            _mm_storeu_si128((__m128i*)B->pos, v_pos);
            _mm_storeu_si128((__m128i*)B->sp, v_sp);
            _mm_storeu_si128((__m128i*)B->out, v_out);
            _mm256_storeu_si256((__m256i*)B->s0, v_s0);
            _mm256_storeu_si256((__m256i*)B->s1, v_s1);
            _mm256_storeu_si256((__m256i*)B->rows, v_row);
            B->m_want = m_want;
            wfk_t4_handle_cold_lanes(st, m_cold);
            v_pos = _mm_loadu_si128((const __m128i*)B->pos);
            v_sp = _mm_loadu_si128((const __m128i*)B->sp);
            v_out = _mm_loadu_si128((const __m128i*)B->out);
            v_s0 = _mm256_loadu_si256((const __m256i*)B->s0);
            v_s1 = _mm256_loadu_si256((const __m256i*)B->s1);
            m_want = B->m_want;
            const __mmask8 m_cdone = (__mmask8)(_mm_cmpge_epu32_mask(v_pos, v_end) &
                _mm_cmpeq_epi32_mask(_mm_and_si128(_mm256_cvtepi64_epi32(v_s0), v128_f0000), v128_zero));
            if (__builtin_expect(m_cdone != 0u, 0))
            {
                _mm_storeu_si128((__m128i*)B->fn_s0, v_fn_s0);
                _mm_storeu_si128((__m128i*)B->end, v_end);
                B->active = active;
                wfk_t4_refill_lanes(st, m_cdone, ord_n);
                v_pos = _mm_loadu_si128((const __m128i*)B->pos);
                v_fn_s0 = _mm_loadu_si128((const __m128i*)B->fn_s0);
                v_end = _mm_loadu_si128((const __m128i*)B->end);
                v_sp = _mm_loadu_si128((const __m128i*)B->sp);
                v_out = _mm_loadu_si128((const __m128i*)B->out);
                v_s0 = _mm256_loadu_si256((const __m256i*)B->s0);
                v_s1 = _mm256_loadu_si256((const __m256i*)B->s1);
                m_want = B->m_want;
                active = B->active;
            }
            continue;
        }

        const __m128i v_rel_pos = _mm_sub_epi32(v_pos, v_fn_s0);
        const __m128i v_s0_hi = _mm256_cvtepi64_epi32(_mm256_srli_epi64(v_s0, 32));
        const __m128i v_ctok = _mm_mask_mov_epi32(v_rel_pos, _mm_test_epi32_mask(v_ctrl, v128_40), v_s0_hi);
        const __mmask8 m_cr = _mm_test_epi32_mask(v_act_lo, v128_bit25);
        const __m128i v_aux_val = _mm_add_epi32(_mm_and_si128(_mm_srli_epi32(v_s0_lo, 24), v128_7f),
                                                _mm_maskz_mov_epi32((__mmask8)((~m_want) & 0xfu), v128_1));
        const __m128i v_crec_lo = _mm_or_si128(_mm_and_si128(v_act_lo, v128_ffff), _mm_maskz_slli_epi32(m_cr, v_aux_val, 16));
        const __m256i v_ctok64 = _mm256_slli_epi64(_mm256_cvtepu32_epi64(v_ctok), 32);
        const __m256i v_crec = _mm256_or_si256(_mm256_cvtepu32_epi64(v_crec_lo), v_ctok64);
        const __m256i v_rec = _mm256_mask_mov_epi64(v_crec, m_pop, _mm256_and_si256(v_s0, v256_pop_mask));

        const __mmask8 m_emit = (__mmask8)(m_pop | _mm_test_epi32_mask(v_ctrl, v128_1));
        if (m_emit != 0u)
        {
            const uint64_t o01 = (uint64_t)_mm_cvtsi128_si64(v_out);
            const uint64_t o23 = (uint64_t)_mm_extract_epi64(v_out, 1);
            const __m128i rec_lo = _mm256_castsi256_si128(v_rec);
            const __m128i rec_hi = _mm256_extracti128_si256(v_rec, 1);
            recs_all[(uint32_t)o01] = (uint64_t)_mm_cvtsi128_si64(rec_lo);
            recs_all[(uint32_t)(o01 >> 32)] = (uint64_t)_mm_extract_epi64(rec_lo, 1);
            recs_all[(uint32_t)o23] = (uint64_t)_mm_cvtsi128_si64(rec_hi);
            recs_all[(uint32_t)(o23 >> 32)] = (uint64_t)_mm_extract_epi64(rec_hi, 1);
            v_out = _mm_mask_add_epi32(v_out, m_emit, v_out, v128_1);
        }

        const __mmask8 m_stk_pop = (__mmask8)(m_pop | _mm_test_epi32_mask(v_ctrl, v128_4));
        const __mmask8 m_stk_push = (__mmask8)(m_not_pop & _mm_test_epi32_mask(v_ctrl, v128_2));
        const __mmask8 m_stk_pr = (__mmask8)(m_not_pop & _mm_test_epi32_mask(v_ctrl, v128_8));

        __m256i v_reloaded = v_s1;
        __mmask8 m_sp_gt = 0u;
        if (m_stk_pop != 0u)
        {
            m_sp_gt = _mm_cmpgt_epu32_mask(v_sp, v_sp_min);
            const __m128i v_sp_prev = _mm_mask_sub_epi32(v_sp, m_sp_gt, v_sp, v128_1);
            const uint64_t spp01 = (uint64_t)_mm_cvtsi128_si64(v_sp_prev);
            const uint64_t spp23 = (uint64_t)_mm_extract_epi64(v_sp_prev, 1);
            const __m128i rl_lo = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(stk_flat + (uint32_t)spp01)),
                                                     _mm_loadl_epi64((const __m128i*)(stk_flat + (uint32_t)(spp01 >> 32))));
            const __m128i rl_hi = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(stk_flat + (uint32_t)spp23)),
                                                     _mm_loadl_epi64((const __m128i*)(stk_flat + (uint32_t)(spp23 >> 32))));
            v_reloaded = _mm256_inserti128_si256(_mm256_castsi128_si256(rl_lo), rl_hi, 1);
        }
        if (m_stk_push != 0u)
        {
            const uint64_t sp01 = (uint64_t)_mm_cvtsi128_si64(v_sp);
            const uint64_t sp23 = (uint64_t)_mm_extract_epi64(v_sp, 1);
            const __m128i s1_lo = _mm256_castsi256_si128(v_s1);
            const __m128i s1_hi = _mm256_extracti128_si256(v_s1, 1);
            stk_flat[(uint32_t)sp01] = (uint64_t)_mm_cvtsi128_si64(s1_lo);
            stk_flat[(uint32_t)(sp01 >> 32)] = (uint64_t)_mm_extract_epi64(s1_lo, 1);
            stk_flat[(uint32_t)sp23] = (uint64_t)_mm_cvtsi128_si64(s1_hi);
            stk_flat[(uint32_t)(sp23 >> 32)] = (uint64_t)_mm_extract_epi64(s1_hi, 1);
        }

        const __m256i v_s0_stay = _mm256_mask_add_epi64(v_s0, _mm_test_epi32_mask(v_act_lo, v128_bit26), v_s0, v256_bit24);
        const __m256i v_new_s0 = _mm256_or_si256(_mm256_and_si256(_mm256_srli_epi64(v_act, 32), v256_ffffff), v_ctok64);
        const __m256i v_ns0 = _mm256_mask_mov_epi64(_mm256_mask_mov_epi64(v_s0_stay, m_stk_pr, v_new_s0), m_stk_pop, v_s1);
        v_s1 = _mm256_mask_mov_epi64(_mm256_mask_mov_epi64(v_s1, m_stk_push, v_s0), m_stk_pop, v_reloaded);
        v_s0 = v_ns0;
        v_sp = _mm_mask_add_epi32(v_sp, m_stk_push, v_sp, v128_1);
        v_sp = _mm_mask_sub_epi32(v_sp, (__mmask8)(m_stk_pop & m_sp_gt), v_sp, v128_1);

        const __mmask8 m_adv = (__mmask8)(m_not_pop & (~_mm_test_epi32_mask(v_ctrl, v128_10) & 0xfu));
        m_want = (__mmask8)((m_pop & m_want) | (m_not_pop & _mm_test_epi32_mask(v_ctrl, v128_20)));
        const __m128i v_skip = _mm_set_epi32((int)(cs3 >> 8), (int)(cs2 >> 8), (int)(cs1 >> 8), (int)(cs0 >> 8));
        v_pos = _mm_mask_add_epi32(v_pos, m_adv, v_pos, v_skip);

        const __mmask8 m_done = (__mmask8)(_mm_cmpge_epu32_mask(v_pos, v_end) &
            _mm_cmpeq_epi32_mask(_mm_and_si128(_mm256_cvtepi64_epi32(v_s0), v128_f0000), v128_zero));
        if (__builtin_expect(m_done != 0u, 0))
        {
            _mm_storeu_si128((__m128i*)B->pos, v_pos);
            _mm_storeu_si128((__m128i*)B->fn_s0, v_fn_s0);
            _mm_storeu_si128((__m128i*)B->end, v_end);
            _mm_storeu_si128((__m128i*)B->sp, v_sp);
            _mm_storeu_si128((__m128i*)B->out, v_out);
            _mm256_storeu_si256((__m256i*)B->s0, v_s0);
            _mm256_storeu_si256((__m256i*)B->s1, v_s1);
            B->m_want = m_want;
            B->active = active;
            wfk_t4_refill_lanes(st, m_done, ord_n);
            v_pos = _mm_loadu_si128((const __m128i*)B->pos);
            v_fn_s0 = _mm_loadu_si128((const __m128i*)B->fn_s0);
            v_end = _mm_loadu_si128((const __m128i*)B->end);
            v_sp = _mm_loadu_si128((const __m128i*)B->sp);
            v_out = _mm_loadu_si128((const __m128i*)B->out);
            v_s0 = _mm256_loadu_si256((const __m256i*)B->s0);
            v_s1 = _mm256_loadu_si256((const __m256i*)B->s1);
            m_want = B->m_want;
            active = B->active;
        }
    }

    _mm_storeu_si128((__m128i*)B->pos, v_pos);
    _mm_storeu_si128((__m128i*)B->sp, v_sp);
    _mm_storeu_si128((__m128i*)B->out, v_out);
    _mm256_storeu_si256((__m256i*)B->s0, v_s0);
    _mm256_storeu_si256((__m256i*)B->s1, v_s1);
    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        if (((active >> k) & 1u) == 0u) continue;
        wfk_t4_finish_tail_lane(st, &meta[k], k, B->pos[k], B->sp[k], B->out[k], B->s0[k], B->s1[k], ((m_want >> k) & 1u) ? 128u : 0u);
    }
    st->rec_used = B->rec_total;
    st->rec_alloc = B->rec_alloc;
}

// ---------- C1-V: 64-wide AVX-512 NSV over <= 64-tok Pure Slices (w/ [], return) + Zero-Branch Pushdown Fallback ----------
static __m512i wfk_nsv_lanes8, wfk_nsv_up8[6], wfk_nsv_down8[6];
static uint8_t wfk_v_prec_lut[128] __attribute__((aligned(64)));
static uint8_t wfk_v_rassoc_lut[128] __attribute__((aligned(64)));
static uint8_t wfk_v_emit_op_lut[128] __attribute__((aligned(64)));
static uint8_t wfk_v_pure_ok_lut[128] __attribute__((aligned(64)));
static uint8_t wfk_v_depth_delta[128] __attribute__((aligned(64)));

static void wfk_init_c1_v_tables(void)
{
    uint8_t lanes[64];
    for (uint32_t i = 0u; i < 64u; i += 1u) lanes[i] = (uint8_t)i;
    wfk_nsv_lanes8 = _mm512_loadu_si512(lanes);
    for (uint32_t k = 0u; k < 6u; k += 1u)
    {
        const uint32_t sh = 1u << k;
        uint8_t up[64], dn[64];
        for (uint32_t i = 0u; i < 64u; i += 1u) { up[i] = i >= sh ? (uint8_t)(i - sh) : 64u; dn[i] = (i + sh < 64u) ? (uint8_t)(i + sh) : 64u; }
        wfk_nsv_up8[k] = _mm512_loadu_si512(up); wfk_nsv_down8[k] = _mm512_loadu_si512(dn);
    }
    memset(wfk_v_prec_lut, 0, sizeof(wfk_v_prec_lut));
    memset(wfk_v_rassoc_lut, 0, sizeof(wfk_v_rassoc_lut));
    memset(wfk_v_emit_op_lut, 0, sizeof(wfk_v_emit_op_lut));
    memset(wfk_v_pure_ok_lut, 0, sizeof(wfk_v_pure_ok_lut));
    memset(wfk_v_depth_delta, 0, sizeof(wfk_v_depth_delta));

    // Levels: 0=SEMI, 1=RETURN, 2=ASSIGN, 3..10=BINOP, 11=UNARY, 12=POSTFIX/RBRACKET, 13=LEAF/RPAREN, 14=OPENER(key=(d,0)), 15=SKIP(0xff)
    wfk_v_pure_ok_lut[WFK_CLS_SKIP] = 1u; wfk_v_prec_lut[WFK_CLS_SKIP] = 15u;
    wfk_v_pure_ok_lut[WFK_CLS_SEMI] = 1u; wfk_v_prec_lut[WFK_CLS_SEMI] = 0u;
    wfk_v_pure_ok_lut[WFK_CLS_RETURN] = 1u; wfk_v_prec_lut[WFK_CLS_RETURN] = 1u; wfk_v_rassoc_lut[WFK_CLS_RETURN] = 1u; wfk_v_emit_op_lut[WFK_CLS_RETURN] = WFK_OP_RETURN;
    wfk_v_pure_ok_lut[WFK_CLS_LPAREN_GROUP] = 1u; wfk_v_prec_lut[WFK_CLS_LPAREN_GROUP] = 14u; wfk_v_depth_delta[WFK_CLS_LPAREN_GROUP] = 1u;
    wfk_v_pure_ok_lut[WFK_CLS_RPAREN] = 1u; wfk_v_prec_lut[WFK_CLS_RPAREN] = 13u; wfk_v_depth_delta[WFK_CLS_RPAREN] = (uint8_t)-1;
    wfk_v_pure_ok_lut[WFK_CLS_LBRACKET] = 1u; wfk_v_prec_lut[WFK_CLS_LBRACKET] = 14u; wfk_v_depth_delta[WFK_CLS_LBRACKET] = 1u;
    wfk_v_pure_ok_lut[WFK_CLS_RBRACKET] = 1u; wfk_v_prec_lut[WFK_CLS_RBRACKET] = 12u; wfk_v_depth_delta[WFK_CLS_RBRACKET] = (uint8_t)-1; wfk_v_emit_op_lut[WFK_CLS_RBRACKET] = WFK_OP_INDEX;

    const uint8_t lcls[5] = { WFK_CLS_IDENT, WFK_CLS_INT, WFK_CLS_INT64, WFK_CLS_FLOAT, WFK_CLS_STR };
    const uint8_t lop[5] = { WFK_OP_IDENT, WFK_OP_INT, WFK_OP_INT64, WFK_OP_FLOAT, WFK_OP_STR };
    for (uint32_t i = 0u; i < 5u; i += 1u) { wfk_v_pure_ok_lut[lcls[i]] = 1u; wfk_v_prec_lut[lcls[i]] = 13u; wfk_v_emit_op_lut[lcls[i]] = lop[i]; }
    for (uint32_t i = 0u; i <= 10u; i += 1u) { const uint32_t c = WFK_CLS_ASSIGN + i; wfk_v_pure_ok_lut[c] = 1u; wfk_v_prec_lut[c] = 2u; wfk_v_rassoc_lut[c] = 1u; wfk_v_emit_op_lut[c] = (uint8_t)(WFK_OP_ASSIGN + i); }
    const uint8_t bprec[16] = { 3, 4, 5, 6, 6, 7, 7, 7, 7, 8, 8, 9, 9, 10, 10, 10 };
    const uint8_t bop[16] = { WFK_OP_BOR, WFK_OP_BXOR, WFK_OP_BAND, WFK_OP_EQ, WFK_OP_NE, WFK_OP_LT, WFK_OP_LE, WFK_OP_GT, WFK_OP_GE, WFK_OP_SHL, WFK_OP_SHR, WFK_OP_ADD, WFK_OP_SUB, WFK_OP_MUL, WFK_OP_DIV, WFK_OP_MOD };
    for (uint32_t i = 0u; i < 16u; i += 1u) { const uint32_t c = WFK_CLS_BOR + i; wfk_v_pure_ok_lut[c] = 1u; wfk_v_prec_lut[c] = bprec[i]; wfk_v_emit_op_lut[c] = bop[i]; }
    const uint8_t uop[8] = { WFK_OP_DEREF, WFK_OP_ADDR, WFK_OP_NEG, WFK_OP_UPLUS, WFK_OP_BNOT, WFK_OP_LNOT, WFK_OP_PRE_INC, WFK_OP_PRE_DEC };
    for (uint32_t i = 0u; i < 8u; i += 1u) { const uint32_t c = WFK_CLS_UNARY_DEREF + i; wfk_v_pure_ok_lut[c] = 1u; wfk_v_prec_lut[c] = 11u; wfk_v_rassoc_lut[c] = 1u; wfk_v_emit_op_lut[c] = uop[i]; }
    const uint8_t pcls[4] = { WFK_CLS_POST_INC, WFK_CLS_POST_DEC, WFK_CLS_DOT, WFK_CLS_ARROW };
    const uint8_t pop[4] = { WFK_OP_POST_INC, WFK_OP_POST_DEC, WFK_OP_DOT, WFK_OP_ARROW };
    for (uint32_t i = 0u; i < 4u; i += 1u) { wfk_v_pure_ok_lut[pcls[i]] = 1u; wfk_v_prec_lut[pcls[i]] = 12u; wfk_v_emit_op_lut[pcls[i]] = pop[i]; }
}

static inline __m512i wfk_prefix_sum8(__m512i x)
{
    const __m512i z = _mm512_setzero_si512();
    for (uint32_t k = 0u; k < 6u; k += 1u) x = _mm512_add_epi8(x, _mm512_permutex2var_epi8(x, wfk_nsv_up8[k], z));
    return x;
}

static inline __m512i wfk_nsv_prev8(__m512i keys, __m512i th)
{
    const __m512i fill = _mm512_set1_epi8((char)0xff), one = _mm512_set1_epi8(1), zero = _mm512_setzero_si512();
    __m512i w[6]; w[0] = keys;
    for (uint32_t k = 1u; k < 6u; k += 1u) w[k] = _mm512_min_epu8(w[k - 1u], _mm512_permutex2var_epi8(w[k - 1u], wfk_nsv_up8[k - 1u], fill));
    __m512i p = _mm512_sub_epi8(wfk_nsv_lanes8, one);
    for (int32_t k = 5; k >= 0; k -= 1)
    {
        const __m512i v = _mm512_permutexvar_epi8(p, w[k]);
        const __m512i below = _mm512_min_epu8(_mm512_subs_epu8(th, v), one);
        p = _mm512_sub_epi8(p, _mm512_andnot_si512(_mm512_sub_epi8(zero, below), _mm512_set1_epi8((char)(1 << k))));
    }
    return p;
}

static inline __m512i wfk_nsv_next8(__m512i keys, __m512i th)
{
    const __m512i fill = _mm512_set1_epi8((char)0xff), one = _mm512_set1_epi8(1), zero = _mm512_setzero_si512();
    __m512i w[6]; w[0] = keys;
    for (uint32_t k = 1u; k < 6u; k += 1u) w[k] = _mm512_min_epu8(w[k - 1u], _mm512_permutex2var_epi8(w[k - 1u], wfk_nsv_down8[k - 1u], fill));
    __m512i p = _mm512_add_epi8(wfk_nsv_lanes8, one);
    for (int32_t k = 5; k >= 0; k -= 1)
    {
        const __m512i v = _mm512_permutexvar_epi8(p, w[k]);
        const __m512i below = _mm512_min_epu8(_mm512_subs_epu8(th, v), one);
        p = _mm512_add_epi8(p, _mm512_andnot_si512(_mm512_sub_epi8(zero, below), _mm512_set1_epi8((char)(1 << k))));
    }
    return p;
}

static uint32_t wfk_c1_v_nsv_packed_window(
    const uint8_t* pack_cls, const uint32_t* pack_tok, uint32_t win_len,
    uint64_t* out_recs64, uint8_t* out_pref)
{
    const __mmask64 live = _bzhi_u64(UINT64_MAX, win_len);
    const __m512i vc = _mm512_maskz_loadu_epi8(live, pack_cls);
    const __m512i v_prec = _mm512_permutex2var_epi8(_mm512_load_si512(wfk_v_prec_lut), vc, _mm512_load_si512(wfk_v_prec_lut + 64));
    const __m512i v_ra = _mm512_permutex2var_epi8(_mm512_load_si512(wfk_v_rassoc_lut), vc, _mm512_load_si512(wfk_v_rassoc_lut + 64));
    const __m512i v_op = _mm512_permutex2var_epi8(_mm512_load_si512(wfk_v_emit_op_lut), vc, _mm512_load_si512(wfk_v_emit_op_lut + 64));
    const __m512i v_dd = _mm512_permutex2var_epi8(_mm512_load_si512(wfk_v_depth_delta), vc, _mm512_load_si512(wfk_v_depth_delta + 64));

    const __m512i v_depth = wfk_prefix_sum8(v_dd);
    const __m512i v_zero = _mm512_setzero_si512();
    const __m512i v_dbase = _mm512_slli_epi16(_mm512_and_si512(v_depth, _mm512_set1_epi8(7)), 5);
    const __m512i v_p2 = _mm512_add_epi8(v_prec, v_prec);
    const __mmask64 m_semi = _mm512_cmpeq_epi8_mask(v_prec, v_zero);
    const __mmask64 m_open = _mm512_cmpeq_epi8_mask(v_prec, _mm512_set1_epi8(14));
    const __mmask64 m_trans = _mm512_cmpeq_epi8_mask(v_prec, _mm512_set1_epi8(15));
    __m512i v_key = _mm512_mask_mov_epi8(_mm512_add_epi8(v_dbase, v_p2), m_semi, v_zero);
    v_key = _mm512_mask_mov_epi8(v_key, m_open, v_dbase);
    v_key = _mm512_mask_mov_epi8(v_key, m_trans, _mm512_set1_epi8((char)0xff));

    const __m512i v_kp1 = _mm512_add_epi8(v_key, _mm512_set1_epi8(1));
    const __mmask64 m_ra = _mm512_cmpneq_epi8_mask(v_ra, v_zero);
    const __m512i v_L = wfk_nsv_prev8(v_key, _mm512_mask_mov_epi8(v_key, m_ra, v_kp1));
    const __m512i v_R = wfk_nsv_next8(v_key, _mm512_mask_mov_epi8(v_kp1, m_ra, v_key));

    const __mmask64 m_Lok = _mm512_cmplt_epu8_mask(v_L, _mm512_set1_epi8((char)win_len));
    const __mmask64 m_Rok = _mm512_cmplt_epu8_mask(v_R, _mm512_set1_epi8((char)win_len));
    const __m512i v_kL_raw = _mm512_maskz_permutexvar_epi8(m_Lok, v_L, v_key);
    const __mmask64 m_L_is_open = _mm512_cmpeq_epi8_mask(_mm512_and_si512(v_kL_raw, _mm512_set1_epi8(31)), v_zero);
    const __m512i v_kL = _mm512_mask_mov_epi8(v_kL_raw, m_L_is_open, v_zero);
    const __m512i v_kRb = _mm512_maskz_permutexvar_epi8(m_Rok, v_R, v_key);
    const __m512i v_kR = _mm512_add_epi8(v_kRb, _mm512_maskz_permutexvar_epi8(m_Rok, v_R, v_ra));
    const __m512i v_par = _mm512_mask_mov_epi8(v_R, _mm512_cmpge_epu8_mask(v_kL, v_kR), v_L);
    const __m512i v_parc = _mm512_mask_mov_epi8(v_par, _mm512_cmpeq_epi8_mask(_mm512_max_epu8(v_kL, v_kRb), v_zero), _mm512_set1_epi8(64));

    uint8_t par_arr[64] __attribute__((aligned(64))), op_arr[64] __attribute__((aligned(64)));
    uint8_t end_lane[64] __attribute__((aligned(64))), end_cnt[64] __attribute__((aligned(64)));
    _mm512_store_si512(par_arr, v_parc);
    _mm512_store_si512(op_arr, v_op);
    _mm512_store_si512(end_lane, wfk_nsv_lanes8);
    _mm512_store_si512(end_cnt, v_zero);

    const uint64_t m_op = (uint64_t)(live & _mm512_cmpneq_epi8_mask(v_op, v_zero));
    const uint64_t m_rp = (uint64_t)(live & _mm512_cmpeq_epi8_mask(vc, _mm512_set1_epi8((char)WFK_CLS_RPAREN)));
    uint64_t ma = m_op | m_rp;
    while (ma != 0ULL)
    {
        const uint32_t i = 63u - (uint32_t)__builtin_clzll(ma);
        ma ^= (1ULL << i);
        const uint8_t p = par_arr[i];
        if (p < (uint8_t)i && end_lane[i] > end_lane[p]) end_lane[p] = end_lane[i];
    }
    uint64_t mc = m_op;
    while (mc != 0ULL)
    {
        const uint32_t i = (uint32_t)__builtin_ctzll(mc);
        mc &= mc - 1ULL;
        end_cnt[end_lane[i]] += 1u;
    }
    const __m512i v_pref = wfk_prefix_sum8(_mm512_load_si512(end_cnt));
    _mm512_store_si512(end_cnt, v_pref);
    if (out_pref != NULL) _mm512_store_si512(out_pref, v_pref);
    const uint32_t n_emit = (uint32_t)end_cnt[win_len - 1u];

    uint64_t me = m_op;
    while (me != 0ULL)
    {
        const uint32_t i = (uint32_t)__builtin_ctzll(me);
        me &= me - 1ULL;
        const uint8_t op = op_arr[i];
        const uint32_t rk = (uint32_t)(--end_cnt[end_lane[i]]);
        uint32_t flg = 0u, aux = 0u;
        if (__builtin_expect(op == WFK_OP_RETURN, 0)) { flg = WFK_RF_CTRL; aux = (pack_cls[i + 1u] != WFK_CLS_SEMI) ? 1u : 0u; }
        else if (__builtin_expect(op == WFK_OP_FLOAT, 0)) flg = WFK_RF_COLD | WFK_RF_C4_STK;
        else if (__builtin_expect(op == WFK_OP_STR, 0)) flg = WFK_RF_COLD;
        out_recs64[rk] = wfk_rec_pack64(op, flg, aux, pack_tok[i]);
    }
    return n_emit;
}

static uint64_t wfk_c1_v_nsv_toks = 0u, wfk_c1_v_fb_toks = 0u;
static uint64_t wfk_c1_v_pack_windows = 0u, wfk_c1_v_pack_toks = 0u;
static uint32_t wfk_c1_v_gen = 1u;

static inline void wfk_c1_v_flush_packed(
    const uint8_t* pack_cls, const uint32_t* pack_tok, uint32_t pack_len,
    const uint32_t* sl_start, const uint8_t* sl_len, const uint8_t* sl_end_lane, uint32_t n_sl,
    uint64_t* v_recs, uint32_t* io_vrc, uint64_t* v_slice_info, uint32_t gen)
{
    uint8_t pref[64] __attribute__((aligned(64)));
    const uint32_t base_rc = *io_vrc;
    const uint32_t n_emit = wfk_c1_v_nsv_packed_window(pack_cls, pack_tok, pack_len, v_recs + base_rc, pref);
    *io_vrc = base_rc + n_emit;
    wfk_c1_v_pack_windows += 1u;
    wfk_c1_v_pack_toks += pack_len;
    uint32_t prev_p = 0u;
    for (uint32_t j = 0u; j < n_sl; j += 1u)
    {
        const uint32_t cur_p = (uint32_t)pref[sl_end_lane[j]];
        const uint32_t cnt = cur_p - prev_p;
        const uint32_t off = base_rc + prev_p;
        v_slice_info[sl_start[j]] = ((uint64_t)gen << 36) | ((uint64_t)sl_len[j] << 28) | ((uint64_t)cnt << 20) | (uint64_t)off;
        prev_p = cur_p;
    }
}

static void wfk_c1_v_pack_prepare_fn(WfkState* st, uint32_t fi, uint32_t gen)
{
    const WfkCorpus* const c = st->corpus;
    const uint32_t s0_tok = c->fn_soa_start[fi], end = c->funcs[fi].tok_count;
    const uint8_t* const restrict cls = st->tok_cls + s0_tok;
    const uint8_t* const restrict pdepth = c->tok_pdepth + s0_tok;
    uint64_t* const restrict v_slice_info = st->v_slice_info;
    uint64_t* const restrict v_recs = st->v_pack_recs;

    const __m512i t_ok0 = _mm512_load_si512(wfk_v_pure_ok_lut), t_ok1 = _mm512_load_si512(wfk_v_pure_ok_lut + 64);
    const __m512i t_dd0 = _mm512_load_si512(wfk_v_depth_delta), t_dd1 = _mm512_load_si512(wfk_v_depth_delta + 64);
    const __m512i v_semi = _mm512_set1_epi8((char)WFK_CLS_SEMI);
    const __m512i v_lbr = _mm512_set1_epi8((char)WFK_CLS_LBRACE);
    const __m512i v_rbr = _mm512_set1_epi8((char)WFK_CLS_RBRACE);
    const __m512i v_rbre = _mm512_set1_epi8((char)WFK_CLS_RBRACE_ELSE);
    const __m512i v_seme = _mm512_set1_epi8((char)WFK_CLS_SEMI_ELSE);
    const __m512i v_zero = _mm512_setzero_si512();
    const __m512i v_seven = _mm512_set1_epi8(7);

    uint8_t pack_cls[64] __attribute__((aligned(64)));
    uint32_t pack_tok[64];
    uint32_t sl_start[32];
    uint8_t sl_len[32], sl_end_lane[32];
    uint32_t pack_len = 0u, n_sl = 0u, vrc = 0u;

    // Scan slice boundaries ({, }, ;) at 64 bytes/step and pack all pure <= 64-tok interiors:
    uint32_t cand_start = 0u;
    bool cand_valid = true;
    for (uint32_t blk = 0u; blk < end; blk += 64u)
    {
        const uint32_t rem = (end - blk < 64u) ? (end - blk) : 64u;
        const __mmask64 live = _bzhi_u64(UINT64_MAX, rem);
        const __m512i vc = _mm512_maskz_loadu_epi8(live, cls + blk);
        const __mmask64 m_semi = live & _mm512_cmpeq_epi8_mask(vc, v_semi);
        const __mmask64 m_lbr = live & _mm512_cmpeq_epi8_mask(vc, v_lbr);
        const __mmask64 m_rbr = live & _mm512_cmpeq_epi8_mask(vc, v_rbr);
        const __mmask64 m_oth = live & (_mm512_cmpeq_epi8_mask(vc, v_rbre) | _mm512_cmpeq_epi8_mask(vc, v_seme));
        uint64_t m_sep = (uint64_t)(m_semi | m_lbr | m_rbr | m_oth);
        while (m_sep != 0ULL)
        {
            const uint32_t b = (uint32_t)__builtin_ctzll(m_sep);
            m_sep &= m_sep - 1ULL;
            const uint32_t p = blk + b;
            const bool is_semi = ((m_semi >> b) & 1ULL) != 0ULL;
            const bool is_good_sep = is_semi || (((m_lbr | m_rbr) >> b) & 1ULL) != 0ULL;
            if (is_semi && cand_valid && p > cand_start && pdepth[cand_start] == 0u)
            {
                const uint32_t slen = p - cand_start + 1u;
                if (slen <= 64u)
                {
                    const __mmask64 sm = _bzhi_u64(UINT64_MAX, slen);
                    const __m512i sv = _mm512_maskz_loadu_epi8(sm, cls + cand_start);
                    const __mmask64 mb = sm & _mm512_cmpeq_epi8_mask(_mm512_permutex2var_epi8(t_ok0, sv, t_ok1), v_zero);
                    if (mb == 0ULL)
                    {
                        const __m512i vd = wfk_prefix_sum8(_mm512_permutex2var_epi8(t_dd0, sv, t_dd1));
                        const __mmask64 m_end_bit = 1ULL << (slen - 1u);
                        if (_mm512_mask_cmpgt_epu8_mask(sm, vd, v_seven) == 0ULL &&
                            _mm512_mask_cmpneq_epi8_mask(m_end_bit, vd, v_zero) == 0ULL)
                        {
                            if (pack_len + slen > 64u || n_sl >= 32u)
                            {
                                wfk_c1_v_flush_packed(pack_cls, pack_tok, pack_len, sl_start, sl_len, sl_end_lane, n_sl,
                                    v_recs, &vrc, v_slice_info, gen);
                                pack_len = 0u; n_sl = 0u;
                            }
                            memcpy(pack_cls + pack_len, cls + cand_start, slen);
                            for (uint32_t k = 0u; k < slen; k += 1u) pack_tok[pack_len + k] = cand_start + k;
                            sl_start[n_sl] = cand_start;
                            sl_len[n_sl] = (uint8_t)slen;
                            sl_end_lane[n_sl] = (uint8_t)(pack_len + slen - 1u);
                            n_sl += 1u;
                            pack_len += slen;
                        }
                    }
                }
            }
            cand_start = p + 1u;
            cand_valid = is_good_sep;
        }
    }
    if (pack_len > 0u)
    {
        wfk_c1_v_flush_packed(pack_cls, pack_tok, pack_len, sl_start, sl_len, sl_end_lane, n_sl,
            v_recs, &vrc, v_slice_info, gen);
    }
}

static void wfk_c1_v_pack_func(WfkState* st, uint32_t fi, uint32_t rec_base, bool use_br_skel)
{
    uint32_t gen = wfk_c1_v_gen++;
    if (gen >= (1u << 27)) { memset(st->v_slice_info, 0, (size_t)st->v_fn_cap * sizeof(uint64_t)); wfk_c1_v_gen = 2u; gen = 1u; }
    wfk_c1_v_pack_prepare_fn(st, fi, gen);

    const WfkCorpus* const c = st->corpus;
    const uint32_t s0_tok = c->fn_soa_start[fi], end = c->funcs[fi].tok_count;
    const uint8_t* const restrict cls = st->tok_cls + s0_tok;
    const uint16_t* const restrict cs16 = st->tok_cs16 + s0_tok;
    const uint64_t* const restrict v_slice_info = st->v_slice_info;
    const uint64_t* const restrict v_recs = st->v_pack_recs;
    uint64_t* const restrict stk = st->t4_stk[0];
    uint64_t* const restrict recs64 = (uint64_t*)(st->recs + rec_base);
    const uint64_t root = wfk_pack_stk(0u, 0u, 0u, WFK_ROLE_ROOT, 0u, 0u);
    uint64_t s0 = root, s1 = root;
    stk[0] = root;
    uint32_t pos = 0u, sp = 0u, nrec = 0u, want128 = 128u;
    WfkColdIO* const cio = &st->cold_io;
    cio->cls = cls; cio->skip8 = st->tok_skip8 + s0_tok; cio->skip16 = st->tok_skip16 + s0_tok;
    cio->stk = stk; cio->recs64 = recs64; cio->end = end; cio->rec_cap = st->rec_cap - rec_base - 8u;
    cio->for_saved = st->for_saved; cio->for_sp = 0u;
    const uint64_t* const restrict t_cls2 = wfk_t_cls2;
    const uint64_t* const restrict t_delim = &wfk_t_delim[0][0];

    while (pos < end || ((uint32_t)s0 & 0x0f0000u) != 0u)
    {
        const uint32_t s0_rp = ((uint32_t)s0 >> 16) & 15u, s0_role = ((uint32_t)s0 >> 20) & 15u;
        if (pos < end && (v_slice_info[pos] >> 36) == (uint64_t)gen &&
            s0_rp == 0u && want128 == 128u &&
            (s0_role == WFK_ROLE_ROOT || s0_role == WFK_ROLE_BLOCK || s0_role == WFK_ROLE_IF_BLOCK || s0_role == WFK_ROLE_END_BLOCK || s0_role == WFK_ROLE_COLD_BLOCK))
        {
            const uint64_t info = v_slice_info[pos];
            const uint32_t slen = (uint32_t)((info >> 28) & 255u);
            const uint32_t cnt = (uint32_t)((info >> 20) & 255u);
            const uint32_t off = (uint32_t)(info & 0xfffffu);
            if (cnt > 0u) memcpy(recs64 + nrec, v_recs + off, (size_t)cnt * sizeof(uint64_t));
            nrec += cnt;
            pos += slen;
            wfk_c1_v_nsv_toks += slen;
            continue;
        }
        wfk_c1_v_fb_toks += 1u;
        const uint32_t cs = cs16[pos];
        const uint64_t row = t_cls2[want128 | (cs & 127u)];
        if (use_br_skel)
        {
            if (s0_rp >= (((uint32_t)row >> 16) & 15u))
            {
                recs64[nrec++] = s0 & UINT64_C(0xffffffff0000ffff);
                s0 = s1; s1 = sp > 0u ? stk[--sp] : root;
                continue;
            }
            uint64_t act = row;
            if (((uint32_t)row >> 24) & 1u) act = t_delim[(s0_role << 4) | (((uint32_t)row >> 20) & 15u)];
            const uint32_t ctrl = (uint32_t)(act >> 56);
            if (__builtin_expect((ctrl & 0x80u) != 0u ||
                ((((uint32_t)act >> 27) & 1u) != 0u && ((((uint32_t)s1 & 0x0f0000u) == 0x010000u) || ((uint32_t)s1 >> 31) != 0u)), 0))
            {
                cio->pos = pos; cio->sp = sp; cio->nrec = nrec; cio->want128 = want128; cio->s0 = s0; cio->s1 = s1;
                wfk_c1_handle_cold(cio, row);
                pos = cio->pos; sp = cio->sp; nrec = cio->nrec; want128 = cio->want128; s0 = cio->s0; s1 = cio->s1;
                continue;
            }
            const uint32_t c_tok = (ctrl & WFK_C_STOK) ? (uint32_t)(s0 >> 32) : pos;
            if (ctrl & WFK_C_EMIT)
            {
                uint32_t aux = 0u;
                if (__builtin_expect(((uint32_t)act >> 25) & 1u, 0)) aux = (((uint32_t)s0 >> 24) & 127u) + ((want128 >> 7) ^ 1u);
                recs64[nrec++] = (act & 0xffffu) | ((uint64_t)aux << 16) | ((uint64_t)c_tok << 32);
            }
            if (ctrl & WFK_C_PUSH) { stk[sp++] = s1; s1 = s0; s0 = ((act >> 32) & 0x00ffffffu) | ((uint64_t)c_tok << 32); }
            else if (ctrl & WFK_C_POP) { s0 = s1; s1 = sp > 0u ? stk[--sp] : root; }
            else if (ctrl & WFK_C_PR) { s0 = ((act >> 32) & 0x00ffffffu) | ((uint64_t)c_tok << 32); }
            else if (__builtin_expect(((uint32_t)act >> 26) & 1u, 0)) { s0 += UINT64_C(1) << 24; }
            want128 = (ctrl & WFK_C_WANT) << 2;
            if (__builtin_expect((ctrl & WFK_C_NADV) == 0u, 1)) pos += cs >> 8;
        }
        else
        {
            const uint32_t do_pop = (s0_rp >= (((uint32_t)row >> 16) & 15u));
            const uint64_t dtr = t_delim[(s0_role << 4) | (((uint32_t)row >> 20) & 15u)];
            const uint64_t act = wfk_cmov64_hard(((uint32_t)row >> 24) & 1u, dtr, row);
            const uint32_t ctrl = (uint32_t)(act >> 56);
            const uint32_t s1_sb = ((((uint32_t)s1 & 0x0f0000u) == 0x010000u) | ((uint32_t)s1 >> 31));
            const uint32_t cold = ((ctrl >> 7) | ((((uint32_t)act >> 27) & 1u) & s1_sb)) & (do_pop ^ 1u);
            if (__builtin_expect(cold != 0u, 0))
            {
                cio->pos = pos; cio->sp = sp; cio->nrec = nrec; cio->want128 = want128; cio->s0 = s0; cio->s1 = s1;
                wfk_c1_handle_cold(cio, row);
                pos = cio->pos; sp = cio->sp; nrec = cio->nrec; want128 = cio->want128; s0 = cio->s0; s1 = cio->s1;
                continue;
            }
            const uint32_t not_pop = do_pop ^ 1u;
            const uint32_t c_tok = wfk_cmov32_hard(ctrl & WFK_C_STOK, (uint32_t)(s0 >> 32), pos);
            const uint32_t cm = -(((uint32_t)act >> 25) & 1u);
            const uint32_t aux = ((((uint32_t)s0 >> 24) & 127u) + ((want128 >> 7) ^ 1u)) & cm;
            const uint64_t cons_rec = (act & 0xffffu) | ((uint64_t)aux << 16) | ((uint64_t)c_tok << 32);
            const uint64_t pm_pop = -(uint64_t)do_pop;
            recs64[nrec] = (cons_rec & ~pm_pop) | ((s0 & UINT64_C(0xffffffff0000ffff)) & pm_pop);
            nrec += do_pop | (ctrl & 1u);
            const uint64_t new_s0 = ((act >> 32) & 0x00ffffffu) | ((uint64_t)c_tok << 32);
            const uint32_t stk_pop = do_pop | ((ctrl >> 2) & 1u), stk_push = not_pop & ((ctrl >> 1) & 1u), stk_pr = not_pop & ((ctrl >> 3) & 1u);
            const uint64_t s0_stay = s0 + (((uint64_t)((act >> 26) & 1u)) << 24);
            const uint64_t reloaded = stk[sp ? (sp - 1u) : 0u];
            stk[sp] = s1;
            const uint64_t m_pr = -(uint64_t)stk_pr, m_spop = -(uint64_t)stk_pop, m_spush = -(uint64_t)stk_push;
            const uint64_t ns0 = (((s0_stay & ~m_pr) | (new_s0 & m_pr)) & ~m_spop) | (s1 & m_spop);
            s1 = (((s1 & ~m_spush) | (s0 & m_spush)) & ~m_spop) | (reloaded & m_spop);
            s0 = ns0;
            sp += stk_push - (stk_pop & (sp != 0u));
            const uint32_t adv = not_pop & (((ctrl >> 4) & 1u) ^ 1u);
            want128 = wfk_cmov32_hard(not_pop, (ctrl & WFK_C_WANT) << 2, want128);
            pos += (cs >> 8) & -adv;
        }
    }
    wfk_build_parent_extent(st->recs + rec_base, nrec, rec_base, st->rec_tree + rec_base, st->rec_child + rec_base, st->pe_vstk);
    st->fn_ranges[fi].rec_start = rec_base; st->fn_ranges[fi].rec_count = nrec;
}

static void wfk_pass_c1_v_win_only(WfkState* st)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    wfk_c1_v_pack_windows = 0u; wfk_c1_v_pack_toks = 0u;
    for (uint32_t i = 0u; i < nf; i += 1u)
    {
        if (st->fn_covered[i] == 0u) continue;
        uint32_t gen = wfk_c1_v_gen++;
        if (gen >= (1u << 27)) { memset(st->v_slice_info, 0, (size_t)st->v_fn_cap * sizeof(uint64_t)); wfk_c1_v_gen = 2u; gen = 1u; }
        wfk_c1_v_pack_prepare_fn(st, i, gen);
    }
}

static void wfk_pass_c1_v_impl(WfkState* st, bool use_br_skel)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    uint32_t rec_alloc = 1u, rec_total = 0u;
    wfk_c1_v_nsv_toks = 0u; wfk_c1_v_fb_toks = 0u;
    wfk_c1_v_pack_windows = 0u; wfk_c1_v_pack_toks = 0u;
    for (uint32_t i = 0u; i < nf; i += 1u)
    {
        if (st->fn_covered[i] == 0u) { st->fn_ranges[i].rec_start = rec_alloc; st->fn_ranges[i].rec_count = 0u; continue; }
        wfk_c1_v_pack_func(st, i, rec_alloc, use_br_skel);
        const uint32_t nr = st->fn_ranges[i].rec_count;
        rec_total += nr;
        rec_alloc += nr + 2u;
    }
    st->rec_used = rec_total;
    st->rec_alloc = rec_alloc;
}

static void wfk_pass_c1_v(WfkState* st) { wfk_pass_c1_v_impl(st, false); }
static void wfk_pass_c1_v_br(WfkState* st) { wfk_pass_c1_v_impl(st, true); }

// ============================================================================
// 8. Pass C2 — Contiguous 8-Wide AVX-512 Prefix + Reverse Inherit (ZERO Spills!)
// ============================================================================

typedef enum WfkCtx { WFK_CTX_VAL = 0, WFK_CTX_BRANCH = 1, WFK_CTX_LVAL = 2, WFK_CTX_ADDR = 3, WFK_CTX_VOID = 4, WFK_CTX_COUNT = 5 } WfkCtx;

typedef struct WfkC2Tables WfkC2Tables;
struct WfkC2Tables
{
    uint8_t xctx_pack[WFK_CTX_COUNT * 256]; // b[0:2]=child_ctx, b4=is_call, b5=is_assign_rhs, b7=jflg
    uint8_t pend_next[8 * 64];              // 512 B: next_pending = pend_next[(pending << 6) | op]
    uint8_t rev_need_off[256][8] __attribute__((aligned(64))); // 2 KB: 16 * reverse inclusive popcnt!
    uint8_t call_dst[256];
    uint8_t pool[2][8];
    uint8_t home_regs8[8];
    int8_t pend_delta[64] __attribute__((aligned(64)));
    uint8_t clob_kind[64] __attribute__((aligned(64)));
    uint64_t clob_val4[8] __attribute__((aligned(64)));
    uint64_t home_inc[8] __attribute__((aligned(64)));
    uint64_t home_mask[8] __attribute__((aligned(64)));
    uint64_t clob_delta[64];
    uint64_t reg_clob_mask[256];
    uint32_t call_dst8[8] __attribute__((aligned(64)));
    uint32_t pool8[8] __attribute__((aligned(64)));
    uint32_t hreg8[8] __attribute__((aligned(64)));
    uint64_t rcm16[16] __attribute__((aligned(64)));
    uint8_t pend_kind64[64] __attribute__((aligned(64)));
    uint8_t op_uses_pctx64[64] __attribute__((aligned(64)));
    uint64_t pend_fn8[8] __attribute__((aligned(64)));
} __attribute__((aligned(64)));

static WfkC2Tables g_c2;

static void wfk_init_c2_tables(void)
{
    memset(&g_c2, 0, sizeof(g_c2));
    memset(g_c2.xctx_pack, WFK_CTX_VAL, sizeof(g_c2.xctx_pack));
    for (uint32_t pc = 0u; pc < WFK_CTX_COUNT; pc += 1u)
    {
        uint8_t* const base = g_c2.xctx_pack + (pc << 8);
        for (uint32_t op = WFK_OP_ASSIGN; op <= WFK_OP_SHR_ASSIGN; op += 1u) { base[(op << 2) + 0u] = WFK_CTX_LVAL; base[(op << 2) + 1u] = WFK_CTX_VAL; }
        base[(WFK_OP_ADDR << 2) + 0u] = WFK_CTX_ADDR;
        base[(WFK_OP_PRE_INC << 2) + 0u] = WFK_CTX_LVAL; base[(WFK_OP_PRE_DEC << 2) + 0u] = WFK_CTX_LVAL;
        base[(WFK_OP_POST_INC << 2) + 0u] = WFK_CTX_LVAL; base[(WFK_OP_POST_DEC << 2) + 0u] = WFK_CTX_LVAL;
        base[(WFK_OP_DOT << 2) + 0u] = WFK_CTX_LVAL;
        base[(WFK_OP_COMMA << 2) + 0u] = WFK_CTX_VOID; base[(WFK_OP_COMMA << 2) + 1u] = (uint8_t)pc;
        const uint8_t sc = (pc == WFK_CTX_BRANCH) ? (uint8_t)WFK_CTX_BRANCH : (uint8_t)WFK_CTX_VAL;
        base[(WFK_OP_LAND << 2) + 0u] = WFK_CTX_BRANCH; base[(WFK_OP_LAND << 2) + 1u] = sc;
        base[(WFK_OP_LOR << 2) + 0u] = WFK_CTX_BRANCH; base[(WFK_OP_LOR << 2) + 1u] = sc;
        base[(WFK_OP_TERN << 2) + 0u] = WFK_CTX_BRANCH; base[(WFK_OP_TERN << 2) + 1u] = (uint8_t)pc; base[(WFK_OP_TERN << 2) + 2u] = (uint8_t)pc;
        base[(WFK_OP_IF << 2) + 0u] = WFK_CTX_BRANCH; base[(WFK_OP_LOOP_COND << 2) + 0u] = WFK_CTX_BRANCH; base[(WFK_OP_LNOT << 2) + 0u] = sc;
        for (uint32_t s = 0u; s < 4u; s += 1u) base[(WFK_OP_NOP << 2) + s] = WFK_CTX_VOID;

        for (uint32_t s = 0u; s < 4u; s += 1u) base[(WFK_OP_CALL << 2) + s] |= 0x10u;
        base[(WFK_OP_ASSIGN << 2) + 1u] |= 0x20u;
        base[(WFK_OP_TERN << 2) + 1u] |= 0x80u;
        base[(WFK_OP_TERN << 2) + 2u] |= 0x80u;
        if (pc == WFK_CTX_VAL)
        {
            for (uint32_t s = 0u; s < 4u; s += 1u) { base[(WFK_OP_LAND << 2) + s] |= 0x80u; base[(WFK_OP_LOR << 2) + s] |= 0x80u; }
        }
    }
    g_c2.op_uses_pctx64[WFK_OP_COMMA] = 1u;
    g_c2.op_uses_pctx64[WFK_OP_TERN] = 1u;
    g_c2.op_uses_pctx64[WFK_OP_LAND] = 1u;
    g_c2.op_uses_pctx64[WFK_OP_LOR] = 1u;
    g_c2.op_uses_pctx64[WFK_OP_LNOT] = 1u;

    const uint64_t CC = 1ULL << 0, CD = 1ULL << 16, CS = 1ULL << 32, CX = 1ULL << 48;
    g_c2.clob_val4[0] = 0ULL;
    g_c2.clob_val4[1] = CC | CX;
    g_c2.clob_val4[2] = CD;
    g_c2.clob_val4[3] = CS;

    g_c2.clob_kind[WFK_OP_CALL] = 1u; g_c2.clob_kind[WFK_OP_COLD] = 1u;
    g_c2.clob_kind[WFK_OP_DIV] = 2u; g_c2.clob_kind[WFK_OP_MOD] = 2u;
    g_c2.clob_kind[WFK_OP_DIV_ASSIGN] = 2u; g_c2.clob_kind[WFK_OP_MOD_ASSIGN] = 2u;
    g_c2.clob_kind[WFK_OP_SHL] = 3u; g_c2.clob_kind[WFK_OP_SHR] = 3u;
    g_c2.clob_kind[WFK_OP_SHL_ASSIGN] = 3u; g_c2.clob_kind[WFK_OP_SHR_ASSIGN] = 3u;
    for (uint32_t op = 0u; op < 64u; op += 1u) g_c2.clob_delta[op] = g_c2.clob_val4[g_c2.clob_kind[op]];

    const uint64_t MC = 0xffffULL << 0, MD = 0xffffULL << 16, MS = 0xffffULL << 32, MX = 0xffffULL << 48;
    g_c2.reg_clob_mask[WF_REG_RAX] = MC | MD; g_c2.reg_clob_mask[WF_REG_RCX] = MC | MS;
    g_c2.reg_clob_mask[WF_REG_RDX] = MC | MD; g_c2.reg_clob_mask[WF_REG_RSI] = MC;
    g_c2.reg_clob_mask[WF_REG_RDI] = MC; g_c2.reg_clob_mask[WF_REG_R8] = MC;
    g_c2.reg_clob_mask[WF_REG_R9] = MC; g_c2.reg_clob_mask[WF_REG_R10] = MC;
    g_c2.reg_clob_mask[WF_REG_R11] = MC | MX;
    for (uint32_t i = 0u; i < 16u; i += 1u) g_c2.rcm16[i] = g_c2.reg_clob_mask[i];

    for (uint32_t i = 0u; i < 8u; i += 1u) g_c2.home_mask[i] = UINT64_MAX;
    for (uint32_t i = 0u; i < 5u; i += 1u) { g_c2.home_inc[i] = UINT64_C(1) << (i * 12u); g_c2.home_mask[i] = UINT64_C(0xfff) << (i * 12u); }
    memcpy(g_c2.home_regs8, wfk_home_regs8, 8u);

    static const uint8_t p0[8] = { WF_REG_RAX, WF_REG_R10, WF_REG_R11, WF_REG_R9, WF_REG_R8, WF_REG_RCX, WF_REG_RDX, WF_REG_RSI };
    static const uint8_t cd[7] = { WF_REG_R10, WF_REG_RDI, WF_REG_RSI, WF_REG_RDX, WF_REG_RCX, WF_REG_R8, WF_REG_R9 };
    memcpy(g_c2.pool[0], p0, 8u); memcpy(g_c2.pool[1], p0, 8u);
    memset(g_c2.call_dst, 0xfe, sizeof(g_c2.call_dst));
    memcpy(g_c2.call_dst, cd, 7u);
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        g_c2.call_dst8[i] = (i < 7u) ? (uint32_t)cd[i] : 0xfeu;
        g_c2.pool8[i] = (uint32_t)p0[i];
        g_c2.hreg8[i] = (uint32_t)wfk_home_regs8[i];
    }

    g_c2.pend_fn8[0] = UINT64_C(0x0605040302010000); // d = -1: max(p - 1, 0)
    g_c2.pend_fn8[1] = UINT64_C(0x0706050403020100); // d =  0: p
    g_c2.pend_fn8[2] = UINT64_C(0x0707060504030201); // d = +1: min(p + 1, 7)
    for (uint32_t i = 3u; i < 8u; i += 1u) g_c2.pend_fn8[i] = UINT64_C(0x0706050403020100);

    for (uint32_t op = 0u; op < 64u; op += 1u)
    {
        const uint8_t a = wfk_op_arity[op];
        const int32_t d = (a == 0u) ? -1 : ((a >= 2u) ? 1 : 0);
        g_c2.pend_delta[op] = (int8_t)d;
        g_c2.pend_kind64[op] = (uint8_t)(d + 1);
        for (uint32_t p = 0u; p < 8u; p += 1u)
        {
            int32_t np = (int32_t)p + d;
            if (np < 0) np = 0;
            if (np > 7) np = 7;
            g_c2.pend_next[(p << 6) | op] = (uint8_t)np;
        }
    }
    for (uint32_t m = 0u; m < 256u; m += 1u)
    {
        uint32_t acc = 0u;
        for (int32_t k = 7; k >= 0; k -= 1)
        {
            acc += ((m >> k) & 1u) << 4;
            g_c2.rev_need_off[m][k] = (uint8_t)acc;
        }
    }
}

static void wfk_c2_prefix_func(WfkState* st, uint32_t fi)
{
    const WfkCorpus* const c = st->corpus;
    const uint32_t rbase = st->fn_ranges[fi].rec_start, nrec = st->fn_ranges[fi].rec_count;
    const WfkC2Tables* const restrict t = &g_c2;
    const uint64_t* const restrict vals64 = st->tok_val64 + c->fn_soa_start[fi];
    WfkRec* const restrict recs = st->recs + rbase;
    uint64_t* const restrict pref_clob = st->pref_clob + rbase;
    uint64_t* const restrict pref_home = st->pref_home + rbase;
    uint8_t* const restrict ctx = st->rec_ctx + rbase;

    pref_clob[-1] = 0u;
    pref_home[-1] = UINT64_C(5) << 60;
    recs[nrec] = (WfkRec){ .op = WFK_OP_NOP, .flags = 0u, .aux = 0u, .tok = 0u };
    ctx[nrec] = WFK_CTX_VOID;

    const __m512i v_zero = _mm512_setzero_si512();
    const __m512i v_ff = _mm512_set1_epi64(255LL);
    const __m512i v_seven = _mm512_set1_epi64(7LL);
    const __m512i v_five60 = _mm512_set1_epi64((long long)(UINT64_C(5) << 60));
    const __m512i v_op_ident = _mm512_set1_epi64(WFK_OP_IDENT);
    const __m512i v_ckind_lut = _mm512_loadu_si512(t->clob_kind);
    const __m512i v_cval_lut = _mm512_loadu_si512(t->clob_val4);
    const __m512i v_hinc_lut = _mm512_loadu_si512(t->home_inc);

    __m512i v_cacc = v_zero, v_hacc = v_zero;
    uint32_t r = 0u;
    for (; r + 8u <= nrec; r += 8u)
    {
        const __m512i v_rec = _mm512_loadu_si512(recs + r);
        const __m512i v_op = _mm512_and_si512(v_rec, v_ff);
        __m512i vc = _mm512_permutexvar_epi64(_mm512_permutexvar_epi8(v_op, v_ckind_lut), v_cval_lut);

        const __mmask8 m_id = _mm512_cmpeq_epi64_mask(v_op, v_op_ident);
        const __m128i lv01 = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(vals64 + recs[r + 0u].tok)),
                                                _mm_loadl_epi64((const __m128i*)(vals64 + recs[r + 1u].tok)));
        const __m128i lv23 = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(vals64 + recs[r + 2u].tok)),
                                                _mm_loadl_epi64((const __m128i*)(vals64 + recs[r + 3u].tok)));
        const __m128i lv45 = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(vals64 + recs[r + 4u].tok)),
                                                _mm_loadl_epi64((const __m128i*)(vals64 + recs[r + 5u].tok)));
        const __m128i lv67 = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(vals64 + recs[r + 6u].tok)),
                                                _mm_loadl_epi64((const __m128i*)(vals64 + recs[r + 7u].tok)));
        __m512i v_ld = _mm512_castsi128_si512(lv01);
        v_ld = _mm512_inserti32x4(v_ld, lv23, 1);
        v_ld = _mm512_inserti32x4(v_ld, lv45, 2);
        v_ld = _mm512_inserti32x4(v_ld, lv67, 3);
        const __m512i v_v64 = _mm512_mask_mov_epi64(v_five60, m_id, v_ld);
        const __m512i v_lh = _mm512_and_si512(_mm512_srli_epi64(v_v64, 60), v_seven);
        __m512i vh = _mm512_permutexvar_epi64(v_lh, v_hinc_lut);

        vc = _mm512_add_epi64(vc, _mm512_alignr_epi64(vc, v_zero, 7));
        vc = _mm512_add_epi64(vc, _mm512_alignr_epi64(vc, v_zero, 6));
        vc = _mm512_add_epi64(vc, _mm512_alignr_epi64(vc, v_zero, 4));
        vc = _mm512_add_epi64(vc, v_cacc);
        v_cacc = _mm512_permutexvar_epi64(v_seven, vc);
        _mm512_storeu_si512(pref_clob + r, vc);

        vh = _mm512_add_epi64(vh, _mm512_alignr_epi64(vh, v_zero, 7));
        vh = _mm512_add_epi64(vh, _mm512_alignr_epi64(vh, v_zero, 6));
        vh = _mm512_add_epi64(vh, _mm512_alignr_epi64(vh, v_zero, 4));
        vh = _mm512_add_epi64(vh, v_hacc);
        v_hacc = _mm512_permutexvar_epi64(v_seven, vh);
        _mm512_storeu_si512(pref_home + r, _mm512_or_si512(vh, _mm512_slli_epi64(v_lh, 60)));
    }
    uint64_t c_acc = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(v_cacc));
    uint64_t h_acc = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(v_hacc));
    for (; r < nrec; r += 1u)
    {
        const WfkRec rec = recs[r];
        c_acc += t->clob_delta[rec.op];
        const uint32_t lh = wfk_cmov32_hard(rec.op == WFK_OP_IDENT, (uint32_t)((vals64[rec.tok] >> 60) & 7u), 5u);
        h_acc += t->home_inc[lh];
        pref_clob[r] = c_acc;
        pref_home[r] = h_acc | ((uint64_t)lh << 60);
    }
    pref_clob[nrec] = c_acc;
    pref_home[nrec] = h_acc | (UINT64_C(5) << 60);
}

static void wfk_c2_finish_tail_lane(WfkState* st, uint32_t fi, uint32_t gr, int32_t pending, int32_t frame_off)
{
    const uint32_t rbase = st->fn_ranges[fi].rec_start;
    const WfkC2Tables* const restrict t = &g_c2;
    const WfkRec* const restrict recs = st->recs + rbase;
    const WfkTree* const restrict tree = st->rec_tree + rbase;
    const uint64_t* const restrict pref_clob = st->pref_clob + rbase;
    const uint64_t* const restrict pref_home = st->pref_home + rbase;
    uint8_t* const restrict ctx = st->rec_ctx + rbase;
    uint64_t* const restrict c2_out64 = (uint64_t*)(st->rec_c2_out + rbase);
    const uint8_t* const restrict pool = t->pool[0];

    for (int32_t ri = (int32_t)(gr - rbase); ri >= 0; ri -= 1)
    {
        const uint32_t rr = (uint32_t)ri;
        const WfkRec rec = recs[rr];
        const WfkTree tr = tree[rr];
        const uint32_t p = tr.par_slot >> 8, s_idx = tr.par_slot & 255u;
        const uint8_t x = t->xctx_pack[((uint32_t)ctx[p] << 8) | ((uint32_t)recs[p].op << 2) | (s_idx & 3u)];
        ctx[rr] = x & 7u;

        uint32_t dreg = wfk_cmov32_hard(x & 0x10u, t->call_dst[s_idx], pool[pending]);
        const uint32_t e0 = tr.extent;
        const uint32_t lh = (uint32_t)(pref_home[(int32_t)e0 - 1] >> 60) & 7u;
        const uint64_t hdiff = (pref_home[rr] - pref_home[e0]) & t->home_mask[lh];
        const uint32_t use_home = ((x >> 5) & 1u) & (lh < 5u) & (hdiff == 0u);
        dreg = wfk_cmov32_hard(use_home, t->home_regs8[lh], dreg);
        const uint32_t clob = ((pref_clob[p] - pref_clob[rr]) & t->reg_clob_mask[dreg]) != 0u;
        dreg = wfk_cmov32_hard(clob, 0xfeu, dreg);
        const uint32_t need_slot = (dreg == 0xfeu) | ((rec.flags >> 3) & 1u);
        frame_off -= (int32_t)(need_slot << 4);
        c2_out64[rr] = (uint64_t)dreg | ((uint64_t)(x >> 7) << 8) | ((uint64_t)need_slot << 16) |
                       ((uint64_t)(uint32_t)(frame_off & -(int32_t)need_slot) << 32);
        pending = (int32_t)t->pend_next[((uint32_t)pending << 6) | rec.op];
    }
    st->fn_ranges[fi].frame_size = (uint32_t)((-frame_off + 15) & ~15);
}

static void wfk_pass_c2_scalar_ref(WfkState* st)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    for (uint32_t i = 0u; i < nf; i += 1u)
    {
        if (st->fn_covered[i] == 0u || st->fn_ranges[i].rec_count == 0u) continue;
        wfk_c2_prefix_func(st, i);
        const uint32_t rb = st->fn_ranges[i].rec_start, nr = st->fn_ranges[i].rec_count;
        wfk_c2_finish_tail_lane(st, i, rb + nr - 1u, 0, -48 - (int32_t)st->fn_ranges[i].nlocals * 8);
    }
}

__attribute__((noinline))
static void wfk_run_c2_func_simd(WfkState* st, uint32_t fi)
{
    const uint32_t rbase = st->fn_ranges[fi].rec_start, nrec = st->fn_ranges[fi].rec_count;
    if (nrec != 0u)
    {
        wfk_c2_prefix_func(st, fi);

        const WfkC2Tables* const restrict t = &g_c2;
        const uint8_t* const restrict xctx = t->xctx_pack;
        const uint8_t* const restrict pnext = t->pend_next;
        const WfkRec* const restrict recs = st->recs + rbase;
        const WfkTree* const restrict tree = st->rec_tree + rbase;
        const uint64_t* const restrict pref_clob = st->pref_clob + rbase;
        const uint64_t* const restrict pref_home = st->pref_home + rbase;
        uint8_t* const restrict ctx = st->rec_ctx + rbase;
        uint64_t* const restrict c2_out64 = (uint64_t*)(st->rec_c2_out + rbase);

        // Fused Single-Pass 8-Wide AVX-512 Reverse (3-step vpermb pending + branchless reverse xctx + home/clob/slot!):
        const __m512i v_pkind_lut = _mm512_load_si512(t->pend_kind64);
        const __m512i v_pfn8 = _mm512_load_si512(t->pend_fn8);
        const __m512i v_id64 = _mm512_set1_epi64((long long)UINT64_C(0x0706050403020100));
        const __m512i v_blk_off = _mm512_set_epi64(
            (long long)UINT64_C(0x3838383838383838), (long long)UINT64_C(0x3030303030303030),
            (long long)UINT64_C(0x2828282828282828), (long long)UINT64_C(0x2020202020202020),
            (long long)UINT64_C(0x1818181818181818), (long long)UINT64_C(0x1010101010101010),
            (long long)UINT64_C(0x0808080808080808), 0LL);
        const __m512i v_ev_base = _mm512_set_epi64(0LL, 0LL, 0LL, 0LL, 0LL, 0LL, 0LL, (long long)UINT64_C(0x0038302820181008));

        const __m256i v_cdst_lut = _mm256_load_si256((const __m256i*)t->call_dst8);
        const __m256i v_pool_lut = _mm256_load_si256((const __m256i*)t->pool8);
        const __m256i v_hreg_lut = _mm256_load_si256((const __m256i*)t->hreg8);
        const __m512i v_hmask_lut = _mm512_load_si512(t->home_mask);
        const __m512i v_rcm0 = _mm512_load_si512(t->rcm16);
        const __m512i v_rcm1 = _mm512_load_si512(t->rcm16 + 8);
        const __m128i v128_10 = _mm_set1_epi8(0x10);
        const __m128i v128_20 = _mm_set1_epi8(0x20);
        const __m128i v128_80 = _mm_set1_epi8((char)0x80);
        const __m256i v256_15 = _mm256_set1_epi32(15);
        const __m256i v256_ff = _mm256_set1_epi32(255);
        const __m256i v256_fe = _mm256_set1_epi32(0xfe);
        const __m256i v256_100 = _mm256_set1_epi32(0x100);
        const __m256i v256_10000 = _mm256_set1_epi32(0x10000);
        const __m256i v256_7 = _mm256_set1_epi32(7);
        const __m512i v512_0 = _mm512_setzero_si512();
        const __m512i v512_3 = _mm512_set1_epi64(3LL);
        const __m512i v512_5 = _mm512_set1_epi64(5LL);
        const __m512i v512_7 = _mm512_set1_epi64(7LL);
        const __m512i v512_ff = _mm512_set1_epi64(255LL);
        const __m512i v512_bit11 = _mm512_set1_epi64(1LL << 11);

        uint32_t pending = 0u;
        int32_t frame_off = -48 - (int32_t)st->fn_ranges[fi].nlocals * 8;
        int32_t rem = (int32_t)nrec;
        while (rem >= 8)
        {
            rem -= 8;
            const uint32_t base = (uint32_t)rem;
            const __m512i v_rec = _mm512_loadu_si512(recs + base);
            const __mmask8 m_c4stk = _mm512_test_epi64_mask(v_rec, v512_bit11);
            const __m512i v_tree = _mm512_loadu_si512(tree + base);
            const __m256i v_sidx = _mm256_and_si256(_mm512_cvtepi64_epi32(v_tree), v256_ff);

            // 1. 3-step AVX-512 vpermb reverse prefix composition of 8-state pending automaton:
            const __m512i v_pk = _mm512_and_si512(_mm512_permutexvar_epi8(_mm512_and_si512(v_rec, v512_ff), v_pkind_lut), v512_3);
            __m512i v_F = _mm512_permutexvar_epi64(v_pk, v_pfn8);
            v_F = _mm512_permutexvar_epi8(_mm512_add_epi8(_mm512_alignr_epi64(v_id64, v_F, 1), v_blk_off), v_F);
            v_F = _mm512_permutexvar_epi8(_mm512_add_epi8(_mm512_alignr_epi64(v_id64, v_F, 2), v_blk_off), v_F);
            v_F = _mm512_permutexvar_epi8(_mm512_add_epi8(_mm512_alignr_epi64(v_id64, v_F, 4), v_blk_off), v_F);
            const __m512i v_ev = _mm512_permutexvar_epi8(_mm512_add_epi8(v_ev_base, _mm512_set1_epi8((char)pending)), v_F);
            uint64_t ev8 = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(v_ev));
            const uint32_t p_in = pending;
            pending = (uint32_t)(ev8 >> 56);
            ev8 = (ev8 & UINT64_C(0x00ffffffffffffff)) | ((uint64_t)p_in << 56);
            const __m256i v_pend = _mm256_cvtepu8_epi32(_mm_cvtsi64_si128((long long)ev8));

            // 2. Zero-branch reverse xctx lookup (ZERO intra-chunk branch mispredicts!):
            const WfkTree* const tp = tree + base;
            const uint32_t ps0 = tp[0].par_slot, ps1 = tp[1].par_slot, ps2 = tp[2].par_slot, ps3 = tp[3].par_slot;
            const uint32_t ps4 = tp[4].par_slot, ps5 = tp[5].par_slot, ps6 = tp[6].par_slot, ps7 = tp[7].par_slot;
            const uint32_t p0 = ps0 >> 8, p1 = ps1 >> 8, p2 = ps2 >> 8, p3 = ps3 >> 8;
            const uint32_t p4 = ps4 >> 8, p5 = ps5 >> 8, p6 = ps6 >> 8, p7 = ps7 >> 8;
            const uint32_t op0 = recs[p0].op, op1 = recs[p1].op, op2 = recs[p2].op, op3 = recs[p3].op;
            const uint32_t op4 = recs[p4].op, op5 = recs[p5].op, op6 = recs[p6].op, op7 = recs[p7].op;
            const uint64_t x7 = xctx[((uint32_t)ctx[p7] << 8) | (op7 << 2) | (ps7 & 3u)]; ctx[base + 7u] = (uint8_t)(x7 & 7u);
            const uint64_t x6 = xctx[((uint32_t)ctx[p6] << 8) | (op6 << 2) | (ps6 & 3u)]; ctx[base + 6u] = (uint8_t)(x6 & 7u);
            const uint64_t x5 = xctx[((uint32_t)ctx[p5] << 8) | (op5 << 2) | (ps5 & 3u)]; ctx[base + 5u] = (uint8_t)(x5 & 7u);
            const uint64_t x4 = xctx[((uint32_t)ctx[p4] << 8) | (op4 << 2) | (ps4 & 3u)]; ctx[base + 4u] = (uint8_t)(x4 & 7u);
            const uint64_t x3 = xctx[((uint32_t)ctx[p3] << 8) | (op3 << 2) | (ps3 & 3u)]; ctx[base + 3u] = (uint8_t)(x3 & 7u);
            const uint64_t x2 = xctx[((uint32_t)ctx[p2] << 8) | (op2 << 2) | (ps2 & 3u)]; ctx[base + 2u] = (uint8_t)(x2 & 7u);
            const uint64_t x1 = xctx[((uint32_t)ctx[p1] << 8) | (op1 << 2) | (ps1 & 3u)]; ctx[base + 1u] = (uint8_t)(x1 & 7u);
            const uint64_t x0 = xctx[((uint32_t)ctx[p0] << 8) | (op0 << 2) | (ps0 & 3u)]; ctx[base + 0u] = (uint8_t)(x0 & 7u);
            const uint64_t x8 = x0 | (x1 << 8) | (x2 << 16) | (x3 << 24) | (x4 << 32) | (x5 << 40) | (x6 << 48) | (x7 << 56);
            const __m128i v_x8 = _mm_cvtsi64_si128((long long)x8);
            const __mmask8 m_x4 = (__mmask8)_mm_test_epi8_mask(v_x8, v128_10);
            const __mmask8 m_x5 = (__mmask8)_mm_test_epi8_mask(v_x8, v128_20);
            const __mmask8 m_x7 = (__mmask8)_mm_test_epi8_mask(v_x8, v128_80);

            // 3. Contiguous 8-wide home/clob/slot finalize:
            const __m512i v_hrr = _mm512_loadu_si512(pref_home + base);
            const __m512i v_crr = _mm512_loadu_si512(pref_clob + base);

            const __m128i hp0 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[0].extent - 1));
            const __m128i hp1 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[1].extent - 1));
            const __m128i hp2 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[2].extent - 1));
            const __m128i hp3 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[3].extent - 1));
            const __m128i hp4 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[4].extent - 1));
            const __m128i hp5 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[5].extent - 1));
            const __m128i hp6 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[6].extent - 1));
            const __m128i hp7 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[7].extent - 1));
            __m512i v_hprev = _mm512_castsi128_si512(_mm_unpacklo_epi64(hp0, hp1));
            v_hprev = _mm512_inserti32x4(v_hprev, _mm_unpacklo_epi64(hp2, hp3), 1);
            v_hprev = _mm512_inserti32x4(v_hprev, _mm_unpacklo_epi64(hp4, hp5), 2);
            v_hprev = _mm512_inserti32x4(v_hprev, _mm_unpacklo_epi64(hp6, hp7), 3);
            __m512i v_he0 = _mm512_castsi128_si512(_mm_unpackhi_epi64(hp0, hp1));
            v_he0 = _mm512_inserti32x4(v_he0, _mm_unpackhi_epi64(hp2, hp3), 1);
            v_he0 = _mm512_inserti32x4(v_he0, _mm_unpackhi_epi64(hp4, hp5), 2);
            v_he0 = _mm512_inserti32x4(v_he0, _mm_unpackhi_epi64(hp6, hp7), 3);

            __m512i v_cp = _mm512_castsi128_si512(_mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(pref_clob + p0)), _mm_loadl_epi64((const __m128i*)(pref_clob + p1))));
            v_cp = _mm512_inserti32x4(v_cp, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(pref_clob + p2)), _mm_loadl_epi64((const __m128i*)(pref_clob + p3))), 1);
            v_cp = _mm512_inserti32x4(v_cp, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(pref_clob + p4)), _mm_loadl_epi64((const __m128i*)(pref_clob + p5))), 2);
            v_cp = _mm512_inserti32x4(v_cp, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(pref_clob + p6)), _mm_loadl_epi64((const __m128i*)(pref_clob + p7))), 3);

            const __m512i v_lh64 = _mm512_and_si512(_mm512_srli_epi64(v_hprev, 60), v512_7);
            const __m512i v_hmask = _mm512_permutexvar_epi64(v_lh64, v_hmask_lut);
            const __m512i v_hdiff = _mm512_and_si512(_mm512_sub_epi64(v_hrr, v_he0), v_hmask);
            const __mmask8 m_use_home = (__mmask8)(m_x5 & _mm512_cmplt_epu64_mask(v_lh64, v512_5) & _mm512_cmpeq_epi64_mask(v_hdiff, v512_0));

            const __m256i v_cdst = _mm256_permutexvar_epi32(_mm256_min_epu32(v_sidx, v256_7), v_cdst_lut);
            const __m256i v_pdst = _mm256_permutexvar_epi32(v_pend, v_pool_lut);
            __m256i v_dreg = _mm256_mask_mov_epi32(v_pdst, m_x4, v_cdst);
            const __m256i v_hreg = _mm256_permutexvar_epi32(_mm512_cvtepi64_epi32(v_lh64), v_hreg_lut);
            v_dreg = _mm256_mask_mov_epi32(v_dreg, m_use_home, v_hreg);

            const __m512i v_dcl = _mm512_cvtepu32_epi64(_mm256_min_epu32(v_dreg, v256_15));
            const __m512i v_rcm = _mm512_permutex2var_epi64(v_rcm0, v_dcl, v_rcm1);
            const __mmask8 m_clob = _mm512_test_epi64_mask(_mm512_sub_epi64(v_cp, v_crr), v_rcm);
            v_dreg = _mm256_mask_mov_epi32(v_dreg, m_clob, v256_fe);

            const __mmask8 m_need = (__mmask8)(_mm256_cmpeq_epi32_mask(v_dreg, v256_fe) | m_c4stk);
            const __m256i v_delta = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i*)t->rev_need_off[m_need]));
            const __m256i v_slot = _mm256_maskz_mov_epi32(m_need, _mm256_sub_epi32(_mm256_set1_epi32(frame_off), v_delta));
            frame_off -= (int32_t)t->rev_need_off[m_need][0];

            const __m256i v_out_lo = _mm256_or_si256(v_dreg, _mm256_or_si256(_mm256_maskz_mov_epi32(m_x7, v256_100), _mm256_maskz_mov_epi32(m_need, v256_10000)));
            const __m512i v_c2out = _mm512_or_si512(_mm512_cvtepu32_epi64(v_out_lo), _mm512_slli_epi64(_mm512_cvtepu32_epi64(v_slot), 32));
            _mm512_storeu_si512(c2_out64 + base, v_c2out);
        }

        const uint8_t* const restrict pool = t->pool[0];
        for (int32_t ri = rem - 1; ri >= 0; ri -= 1)
        {
            const uint32_t rr = (uint32_t)ri;
            const WfkRec rec = recs[rr];
            const WfkTree tr = tree[rr];
            const uint32_t p = tr.par_slot >> 8, s_idx = tr.par_slot & 255u;
            const uint8_t x = xctx[((uint32_t)ctx[p] << 8) | ((uint32_t)recs[p].op << 2) | (s_idx & 3u)];
            ctx[rr] = x & 7u;
            uint32_t dreg = wfk_cmov32_hard(x & 0x10u, t->call_dst[s_idx], pool[pending]);
            const uint32_t e0 = tr.extent;
            const uint32_t lh = (uint32_t)(pref_home[(int32_t)e0 - 1] >> 60) & 7u;
            const uint64_t hdiff = (pref_home[rr] - pref_home[e0]) & t->home_mask[lh];
            const uint32_t use_home = ((x >> 5) & 1u) & (lh < 5u) & (hdiff == 0u);
            dreg = wfk_cmov32_hard(use_home, t->home_regs8[lh], dreg);
            const uint32_t clob = ((pref_clob[p] - pref_clob[rr]) & t->reg_clob_mask[dreg]) != 0u;
            dreg = wfk_cmov32_hard(clob, 0xfeu, dreg);
            const uint32_t need_slot = (dreg == 0xfeu) | ((rec.flags >> 3) & 1u);
            frame_off -= (int32_t)(need_slot << 4);
            c2_out64[rr] = (uint64_t)dreg | ((uint64_t)(x >> 7) << 8) | ((uint64_t)need_slot << 16) |
                           ((uint64_t)(uint32_t)(frame_off & -(int32_t)need_slot) << 32);
            pending = pnext[(pending << 6) | rec.op];
        }
        st->fn_ranges[fi].frame_size = (uint32_t)((-frame_off + 15) & ~15);
    }
}

static void wfk_pass_c2(WfkState* st)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    for (uint32_t i = 0u; i < nf; i += 1u) if (st->fn_covered[i] != 0u) wfk_run_c2_func_simd(st, i);
}

// ---------- C2-br: 8-Wide AVX-512 Reverse with Predicted Branches on Rare Assign/Clob/Slot ----------
__attribute__((noinline))
static void wfk_run_c2_func_simd_br(WfkState* st, uint32_t fi)
{
    const uint32_t rbase = st->fn_ranges[fi].rec_start, nrec = st->fn_ranges[fi].rec_count;
    if (nrec != 0u)
    {
        wfk_c2_prefix_func(st, fi);

        const WfkC2Tables* const restrict t = &g_c2;
        const uint8_t* const restrict xctx = t->xctx_pack;
        const uint8_t* const restrict pnext = t->pend_next;
        const WfkRec* const restrict recs = st->recs + rbase;
        const WfkTree* const restrict tree = st->rec_tree + rbase;
        const uint64_t* const restrict pref_clob = st->pref_clob + rbase;
        const uint64_t* const restrict pref_home = st->pref_home + rbase;
        uint8_t* const restrict ctx = st->rec_ctx + rbase;
        uint64_t* const restrict c2_out64 = (uint64_t*)(st->rec_c2_out + rbase);
        const uint64_t fn_last_clob = pref_clob[nrec - 1u];

        const __m512i v_pkind_lut = _mm512_load_si512(t->pend_kind64);
        const __m512i v_pfn8 = _mm512_load_si512(t->pend_fn8);
        const __m512i v_id64 = _mm512_set1_epi64((long long)UINT64_C(0x0706050403020100));
        const __m512i v_blk_off = _mm512_set_epi64(
            (long long)UINT64_C(0x3838383838383838), (long long)UINT64_C(0x3030303030303030),
            (long long)UINT64_C(0x2828282828282828), (long long)UINT64_C(0x2020202020202020),
            (long long)UINT64_C(0x1818181818181818), (long long)UINT64_C(0x1010101010101010),
            (long long)UINT64_C(0x0808080808080808), 0LL);
        const __m512i v_ev_base = _mm512_set_epi64(0LL, 0LL, 0LL, 0LL, 0LL, 0LL, 0LL, (long long)UINT64_C(0x0038302820181008));

        const __m256i v_cdst_lut = _mm256_load_si256((const __m256i*)t->call_dst8);
        const __m256i v_pool_lut = _mm256_load_si256((const __m256i*)t->pool8);
        const __m256i v_hreg_lut = _mm256_load_si256((const __m256i*)t->hreg8);
        const __m512i v_hmask_lut = _mm512_load_si512(t->home_mask);
        const __m512i v_rcm0 = _mm512_load_si512(t->rcm16);
        const __m512i v_rcm1 = _mm512_load_si512(t->rcm16 + 8);
        const __m128i v128_10 = _mm_set1_epi8(0x10);
        const __m128i v128_20 = _mm_set1_epi8(0x20);
        const __m128i v128_80 = _mm_set1_epi8((char)0x80);
        const __m256i v256_15 = _mm256_set1_epi32(15);
        const __m256i v256_ff = _mm256_set1_epi32(255);
        const __m256i v256_fe = _mm256_set1_epi32(0xfe);
        const __m256i v256_100 = _mm256_set1_epi32(0x100);
        const __m256i v256_10000 = _mm256_set1_epi32(0x10000);
        const __m256i v256_7 = _mm256_set1_epi32(7);
        const __m512i v512_0 = _mm512_setzero_si512();
        const __m512i v512_3 = _mm512_set1_epi64(3LL);
        const __m512i v512_5 = _mm512_set1_epi64(5LL);
        const __m512i v512_7 = _mm512_set1_epi64(7LL);
        const __m512i v512_ff = _mm512_set1_epi64(255LL);
        const __m512i v512_bit11 = _mm512_set1_epi64(1LL << 11);

        uint32_t pending = 0u;
        int32_t frame_off = -48 - (int32_t)st->fn_ranges[fi].nlocals * 8;
        int32_t rem = (int32_t)nrec;
        while (rem >= 8)
        {
            rem -= 8;
            const uint32_t base = (uint32_t)rem;
            const __m512i v_rec = _mm512_loadu_si512(recs + base);
            const __mmask8 m_c4stk = _mm512_test_epi64_mask(v_rec, v512_bit11);
            const __m512i v_tree = _mm512_loadu_si512(tree + base);
            const __m256i v_sidx = _mm256_and_si256(_mm512_cvtepi64_epi32(v_tree), v256_ff);

            const __m512i v_pk = _mm512_and_si512(_mm512_permutexvar_epi8(_mm512_and_si512(v_rec, v512_ff), v_pkind_lut), v512_3);
            __m512i v_F = _mm512_permutexvar_epi64(v_pk, v_pfn8);
            v_F = _mm512_permutexvar_epi8(_mm512_add_epi8(_mm512_alignr_epi64(v_id64, v_F, 1), v_blk_off), v_F);
            v_F = _mm512_permutexvar_epi8(_mm512_add_epi8(_mm512_alignr_epi64(v_id64, v_F, 2), v_blk_off), v_F);
            v_F = _mm512_permutexvar_epi8(_mm512_add_epi8(_mm512_alignr_epi64(v_id64, v_F, 4), v_blk_off), v_F);
            const __m512i v_ev = _mm512_permutexvar_epi8(_mm512_add_epi8(v_ev_base, _mm512_set1_epi8((char)pending)), v_F);
            uint64_t ev8 = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(v_ev));
            const uint32_t p_in = pending;
            pending = (uint32_t)(ev8 >> 56);
            ev8 = (ev8 & UINT64_C(0x00ffffffffffffff)) | ((uint64_t)p_in << 56);
            const __m256i v_pend = _mm256_cvtepu8_epi32(_mm_cvtsi64_si128((long long)ev8));

            const WfkTree* const tp = tree + base;
            const uint32_t ps0 = tp[0].par_slot, ps1 = tp[1].par_slot, ps2 = tp[2].par_slot, ps3 = tp[3].par_slot;
            const uint32_t ps4 = tp[4].par_slot, ps5 = tp[5].par_slot, ps6 = tp[6].par_slot, ps7 = tp[7].par_slot;
            const uint32_t p0 = ps0 >> 8, p1 = ps1 >> 8, p2 = ps2 >> 8, p3 = ps3 >> 8;
            const uint32_t p4 = ps4 >> 8, p5 = ps5 >> 8, p6 = ps6 >> 8, p7 = ps7 >> 8;
            const uint32_t op0 = recs[p0].op, op1 = recs[p1].op, op2 = recs[p2].op, op3 = recs[p3].op;
            const uint32_t op4 = recs[p4].op, op5 = recs[p5].op, op6 = recs[p6].op, op7 = recs[p7].op;
            const uint64_t x7 = xctx[((uint32_t)ctx[p7] << 8) | (op7 << 2) | (ps7 & 3u)]; ctx[base + 7u] = (uint8_t)(x7 & 7u);
            const uint64_t x6 = xctx[((uint32_t)ctx[p6] << 8) | (op6 << 2) | (ps6 & 3u)]; ctx[base + 6u] = (uint8_t)(x6 & 7u);
            const uint64_t x5 = xctx[((uint32_t)ctx[p5] << 8) | (op5 << 2) | (ps5 & 3u)]; ctx[base + 5u] = (uint8_t)(x5 & 7u);
            const uint64_t x4 = xctx[((uint32_t)ctx[p4] << 8) | (op4 << 2) | (ps4 & 3u)]; ctx[base + 4u] = (uint8_t)(x4 & 7u);
            const uint64_t x3 = xctx[((uint32_t)ctx[p3] << 8) | (op3 << 2) | (ps3 & 3u)]; ctx[base + 3u] = (uint8_t)(x3 & 7u);
            const uint64_t x2 = xctx[((uint32_t)ctx[p2] << 8) | (op2 << 2) | (ps2 & 3u)]; ctx[base + 2u] = (uint8_t)(x2 & 7u);
            const uint64_t x1 = xctx[((uint32_t)ctx[p1] << 8) | (op1 << 2) | (ps1 & 3u)]; ctx[base + 1u] = (uint8_t)(x1 & 7u);
            const uint64_t x0 = xctx[((uint32_t)ctx[p0] << 8) | (op0 << 2) | (ps0 & 3u)]; ctx[base + 0u] = (uint8_t)(x0 & 7u);
            const uint64_t x8 = x0 | (x1 << 8) | (x2 << 16) | (x3 << 24) | (x4 << 32) | (x5 << 40) | (x6 << 48) | (x7 << 56);
            const __m128i v_x8 = _mm_cvtsi64_si128((long long)x8);
            const __mmask8 m_x4 = (__mmask8)_mm_test_epi8_mask(v_x8, v128_10);
            const __mmask8 m_x5 = (__mmask8)_mm_test_epi8_mask(v_x8, v128_20);
            const __mmask8 m_x7 = (__mmask8)_mm_test_epi8_mask(v_x8, v128_80);

            __m256i v_dreg = _mm256_permutexvar_epi32(v_pend, v_pool_lut);
            if (__builtin_expect(m_x4 != 0u, 0))
                v_dreg = _mm256_mask_mov_epi32(v_dreg, m_x4, _mm256_permutexvar_epi32(_mm256_min_epu32(v_sidx, v256_7), v_cdst_lut));

            if (__builtin_expect(m_x5 != 0u, 0))
            {
                const __m512i v_hrr = _mm512_loadu_si512(pref_home + base);
                const __m128i hp0 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[0].extent - 1));
                const __m128i hp1 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[1].extent - 1));
                const __m128i hp2 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[2].extent - 1));
                const __m128i hp3 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[3].extent - 1));
                const __m128i hp4 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[4].extent - 1));
                const __m128i hp5 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[5].extent - 1));
                const __m128i hp6 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[6].extent - 1));
                const __m128i hp7 = _mm_loadu_si128((const __m128i*)(pref_home + (int32_t)tp[7].extent - 1));
                __m512i v_hprev = _mm512_castsi128_si512(_mm_unpacklo_epi64(hp0, hp1));
                v_hprev = _mm512_inserti32x4(v_hprev, _mm_unpacklo_epi64(hp2, hp3), 1);
                v_hprev = _mm512_inserti32x4(v_hprev, _mm_unpacklo_epi64(hp4, hp5), 2);
                v_hprev = _mm512_inserti32x4(v_hprev, _mm_unpacklo_epi64(hp6, hp7), 3);
                __m512i v_he0 = _mm512_castsi128_si512(_mm_unpackhi_epi64(hp0, hp1));
                v_he0 = _mm512_inserti32x4(v_he0, _mm_unpackhi_epi64(hp2, hp3), 1);
                v_he0 = _mm512_inserti32x4(v_he0, _mm_unpackhi_epi64(hp4, hp5), 2);
                v_he0 = _mm512_inserti32x4(v_he0, _mm_unpackhi_epi64(hp6, hp7), 3);
                const __m512i v_lh64 = _mm512_and_si512(_mm512_srli_epi64(v_hprev, 60), v512_7);
                const __m512i v_hmask = _mm512_permutexvar_epi64(v_lh64, v_hmask_lut);
                const __m512i v_hdiff = _mm512_and_si512(_mm512_sub_epi64(v_hrr, v_he0), v_hmask);
                const __mmask8 m_use_home = (__mmask8)(m_x5 & _mm512_cmplt_epu64_mask(v_lh64, v512_5) & _mm512_cmpeq_epi64_mask(v_hdiff, v512_0));
                const __m256i v_hreg = _mm256_permutexvar_epi32(_mm512_cvtepi64_epi32(v_lh64), v_hreg_lut);
                v_dreg = _mm256_mask_mov_epi32(v_dreg, m_use_home, v_hreg);
            }

            if (pref_clob[base] != fn_last_clob)
            {
                const __m512i v_crr = _mm512_loadu_si512(pref_clob + base);
                __m512i v_cp = _mm512_castsi128_si512(_mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(pref_clob + p0)), _mm_loadl_epi64((const __m128i*)(pref_clob + p1))));
                v_cp = _mm512_inserti32x4(v_cp, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(pref_clob + p2)), _mm_loadl_epi64((const __m128i*)(pref_clob + p3))), 1);
                v_cp = _mm512_inserti32x4(v_cp, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(pref_clob + p4)), _mm_loadl_epi64((const __m128i*)(pref_clob + p5))), 2);
                v_cp = _mm512_inserti32x4(v_cp, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(pref_clob + p6)), _mm_loadl_epi64((const __m128i*)(pref_clob + p7))), 3);
                const __m512i v_dcl = _mm512_cvtepu32_epi64(_mm256_min_epu32(v_dreg, v256_15));
                const __m512i v_rcm = _mm512_permutex2var_epi64(v_rcm0, v_dcl, v_rcm1);
                const __mmask8 m_clob = _mm512_test_epi64_mask(_mm512_sub_epi64(v_cp, v_crr), v_rcm);
                v_dreg = _mm256_mask_mov_epi32(v_dreg, m_clob, v256_fe);
            }

            const __mmask8 m_need = (__mmask8)(_mm256_cmpeq_epi32_mask(v_dreg, v256_fe) | m_c4stk);
            __m256i v_slot = _mm256_setzero_si256();
            if (__builtin_expect(m_need != 0u, 0))
            {
                const __m256i v_delta = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i*)t->rev_need_off[m_need]));
                v_slot = _mm256_maskz_mov_epi32(m_need, _mm256_sub_epi32(_mm256_set1_epi32(frame_off), v_delta));
                frame_off -= (int32_t)t->rev_need_off[m_need][0];
            }

            const __m256i v_out_lo = _mm256_or_si256(v_dreg, _mm256_or_si256(_mm256_maskz_mov_epi32(m_x7, v256_100), _mm256_maskz_mov_epi32(m_need, v256_10000)));
            const __m512i v_c2out = _mm512_or_si512(_mm512_cvtepu32_epi64(v_out_lo), _mm512_slli_epi64(_mm512_cvtepu32_epi64(v_slot), 32));
            _mm512_storeu_si512(c2_out64 + base, v_c2out);
        }

        const uint8_t* const restrict pool = t->pool[0];
        for (int32_t ri = rem - 1; ri >= 0; ri -= 1)
        {
            const uint32_t rr = (uint32_t)ri;
            const WfkRec rec = recs[rr];
            const WfkTree tr = tree[rr];
            const uint32_t p = tr.par_slot >> 8, s_idx = tr.par_slot & 255u;
            const uint8_t x = xctx[((uint32_t)ctx[p] << 8) | ((uint32_t)recs[p].op << 2) | (s_idx & 3u)];
            ctx[rr] = x & 7u;
            uint32_t dreg = (x & 0x10u) ? t->call_dst[s_idx] : pool[pending];
            if (__builtin_expect((x & 0x20u) != 0u, 0))
            {
                const uint32_t e0 = tr.extent;
                const uint32_t lh = (uint32_t)(pref_home[(int32_t)e0 - 1] >> 60) & 7u;
                if (lh < 5u && ((pref_home[rr] - pref_home[e0]) & t->home_mask[lh]) == 0u) dreg = t->home_regs8[lh];
            }
            const uint64_t cd = pref_clob[p] - pref_clob[rr];
            if (__builtin_expect(cd != 0u && (cd & t->reg_clob_mask[dreg]) != 0u, 0)) dreg = 0xfeu;
            const uint32_t need_slot = (dreg == 0xfeu) | ((rec.flags >> 3) & 1u);
            uint32_t slot = 0u;
            if (__builtin_expect(need_slot != 0u, 0)) { frame_off -= 16; slot = (uint32_t)frame_off; }
            c2_out64[rr] = (uint64_t)dreg | ((uint64_t)(x >> 7) << 8) | ((uint64_t)need_slot << 16) | ((uint64_t)slot << 32);
            pending = pnext[(pending << 6) | rec.op];
        }
        st->fn_ranges[fi].frame_size = (uint32_t)((-frame_off + 15) & ~15);
    }
}

static void wfk_pass_c2_br(WfkState* st)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    for (uint32_t i = 0u; i < nf; i += 1u) if (st->fn_covered[i] != 0u) wfk_run_c2_func_simd_br(st, i);
}

static void wfk_pass_c2_scalar_br(WfkState* st)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    const WfkC2Tables* const restrict t = &g_c2;
    const uint8_t* const restrict xctx = t->xctx_pack;
    const uint8_t* const restrict pnext = t->pend_next;
    const uint8_t* const restrict pool = t->pool[0];
    for (uint32_t fi = 0u; fi < nf; fi += 1u)
    {
        if (st->fn_covered[fi] == 0u || st->fn_ranges[fi].rec_count == 0u) continue;
        wfk_c2_prefix_func(st, fi);
        const uint32_t rbase = st->fn_ranges[fi].rec_start, nrec = st->fn_ranges[fi].rec_count;
        const WfkRec* const restrict recs = st->recs + rbase;
        const WfkTree* const restrict tree = st->rec_tree + rbase;
        const uint64_t* const restrict pref_clob = st->pref_clob + rbase;
        const uint64_t* const restrict pref_home = st->pref_home + rbase;
        uint8_t* const restrict ctx = st->rec_ctx + rbase;
        uint64_t* const restrict c2_out64 = (uint64_t*)(st->rec_c2_out + rbase);
        uint32_t pending = 0u;
        int32_t frame_off = -48 - (int32_t)st->fn_ranges[fi].nlocals * 8;
        for (int32_t ri = (int32_t)nrec - 1; ri >= 0; ri -= 1)
        {
            const uint32_t rr = (uint32_t)ri;
            const WfkRec rec = recs[rr];
            const WfkTree tr = tree[rr];
            const uint32_t p = tr.par_slot >> 8, s_idx = tr.par_slot & 255u;
            const uint8_t x = xctx[((uint32_t)ctx[p] << 8) | ((uint32_t)recs[p].op << 2) | (s_idx & 3u)];
            ctx[rr] = x & 7u;
            uint32_t dreg = (x & 0x10u) ? t->call_dst[s_idx] : pool[pending];
            if (__builtin_expect((x & 0x20u) != 0u, 0))
            {
                const uint32_t e0 = tr.extent;
                const uint32_t lh = (uint32_t)(pref_home[(int32_t)e0 - 1] >> 60) & 7u;
                if (lh < 5u && ((pref_home[rr] - pref_home[e0]) & t->home_mask[lh]) == 0u) dreg = t->home_regs8[lh];
            }
            const uint64_t cd = pref_clob[p] - pref_clob[rr];
            if (__builtin_expect(cd != 0u && (cd & t->reg_clob_mask[dreg]) != 0u, 0)) dreg = 0xfeu;
            const uint32_t need_slot = (dreg == 0xfeu) | ((rec.flags >> 3) & 1u);
            uint32_t slot = 0u;
            if (__builtin_expect(need_slot != 0u, 0)) { frame_off -= 16; slot = (uint32_t)frame_off; }
            c2_out64[rr] = (uint64_t)dreg | ((uint64_t)(x >> 7) << 8) | ((uint64_t)need_slot << 16) | ((uint64_t)slot << 32);
            pending = pnext[(pending << 6) | rec.op];
        }
        st->fn_ranges[fi].frame_size = (uint32_t)((-frame_off + 15) & ~15);
    }
}

// ============================================================================
// 9. Pass C3 — 8-Lane AVX-512 Forward Select (C3-T8) + 8-Byte Packed T_form
// ============================================================================

typedef struct WfkC3Tables WfkC3Tables;
struct WfkC3Tables
{
    uint8_t t_type[8][16][16];           // 2 KB
    uint64_t t_form[6][8][8];            // 3 KB: count:3|fold:1|out_f:4|m0:8|m1:8|k1_sh:5|0:3|imf:4|dsh0:4|ssh0:4|dsh1:4|ssh1:4
    uint64_t op_pack[64];                // 512 B
    uint8_t cls_sz6[16];
    uint8_t call_form[16];
    uint32_t cls_sz6_16[16] __attribute__((aligned(64)));
    uint32_t call_form_16[16] __attribute__((aligned(64)));
    uint8_t op_rr64[64] __attribute__((aligned(64)));
    uint8_t op_ri64[64] __attribute__((aligned(64)));
    uint64_t leaf_fp8[8] __attribute__((aligned(64)));
} __attribute__((aligned(64)));

static WfkC3Tables g_c3;

static inline uint64_t wfk_pack_form_row(
    uint32_t count, uint32_t fold_ok, uint32_t out_form, uint32_t m0, uint32_t m1,
    uint32_t k1_sh, uint32_t imf, uint32_t dsh0, uint32_t ssh0, uint32_t dsh1, uint32_t ssh1)
{
    return (uint64_t)(count & 7u) | ((uint64_t)(fold_ok & 1u) << 3) | ((uint64_t)(out_form & 15u) << 4) |
           ((uint64_t)(m0 & 255u) << 8) | ((uint64_t)(m1 & 255u) << 16) | ((uint64_t)(k1_sh & 31u) << 24) |
           ((uint64_t)(imf & 15u) << 32) | ((uint64_t)(dsh0 & 15u) << 36) | ((uint64_t)(ssh0 & 15u) << 40) |
           ((uint64_t)(dsh1 & 15u) << 44) | ((uint64_t)(ssh1 & 15u) << 48);
}

static void wfk_init_c3_tables(void)
{
    memset(&g_c3, 0, sizeof(g_c3));

    const uint8_t szl[16] = { 0, 0, 1, 1, 2, 2, 3, 3, 3, 2, 3, 3, 3, 3, 3, 2 };
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        g_c3.cls_sz6[i] = (uint8_t)(szl[i] << 6);
        g_c3.call_form[i] = (i >= WF_CTY_F32 && i <= WF_CTY_VEC) ? (uint8_t)WF_CFORM_COLD : (uint8_t)WF_CFORM_TEMP;
        g_c3.cls_sz6_16[i] = g_c3.cls_sz6[i];
        g_c3.call_form_16[i] = g_c3.call_form[i];
    }

    uint8_t oflg[64], ty_rule[64], fgrp[64], o_rr[64], o_ri[64], fidx[64];
    memset(oflg, 0, sizeof(oflg));
    memset(ty_rule, 0, sizeof(ty_rule));
    memset(fgrp, 5, sizeof(fgrp));
    memset(o_rr, WF_MOP_NOP, sizeof(o_rr));
    memset(o_ri, WF_MOP_NOP, sizeof(o_ri));
    memset(fidx, 0, sizeof(fidx));

    for (uint32_t op = WFK_OP_IDENT; op <= WFK_OP_SIZEOF_C; op += 1u) oflg[op] = 0x01u;
    oflg[WFK_OP_DOT] = 0x02u | 0x80u;
    oflg[WFK_OP_ARROW] = 0x02u;
    oflg[WFK_OP_DEREF] = 0x04u;
    oflg[WFK_OP_INDEX] = 0x04u;
    oflg[WFK_OP_CALL] = 0x08u;
    oflg[WFK_OP_CAST] = 0x10u;
    oflg[WFK_OP_ADDR] = 0x20u;
    for (uint32_t op = WFK_OP_ADD; op <= WFK_OP_SHR_ASSIGN; op += 1u) if (op != WFK_OP_INDEX) oflg[op] |= 0x40u;
    for (uint32_t op = WFK_OP_NEG; op <= WFK_OP_POST_DEC; op += 1u) oflg[op] |= 0x40u;

    for (uint32_t op = WFK_OP_MUL; op <= WFK_OP_BXOR; op += 1u) ty_rule[op] = 0u;
    ty_rule[WFK_OP_ADD] = 1u; ty_rule[WFK_OP_SUB] = 1u;
    ty_rule[WFK_OP_SHL] = 3u; ty_rule[WFK_OP_SHR] = 3u;
    for (uint32_t op = WFK_OP_EQ; op <= WFK_OP_LOR; op += 1u) ty_rule[op] = 2u;
    ty_rule[WFK_OP_TERN] = 0u;
    for (uint32_t op = WFK_OP_ASSIGN; op <= WFK_OP_SHR_ASSIGN; op += 1u) ty_rule[op] = 4u;
    for (uint32_t op = WFK_OP_NEG; op <= WFK_OP_BNOT; op += 1u) ty_rule[op] = 5u;
    for (uint32_t op = WFK_OP_PRE_INC; op <= WFK_OP_POST_DEC; op += 1u) ty_rule[op] = 4u;
    ty_rule[WFK_OP_LNOT] = 2u;
    for (uint32_t op = WFK_OP_DOT; op < 64u; op += 1u) ty_rule[op] = 7u;
    ty_rule[WFK_OP_ADDR] = 6u;

    fgrp[WFK_OP_ADD] = 0u; fgrp[WFK_OP_MUL] = 0u; fgrp[WFK_OP_BAND] = 0u; fgrp[WFK_OP_BOR] = 0u; fgrp[WFK_OP_BXOR] = 0u;
    fgrp[WFK_OP_SUB] = 1u; fgrp[WFK_OP_DIV] = 1u; fgrp[WFK_OP_MOD] = 1u; fgrp[WFK_OP_SHL] = 1u; fgrp[WFK_OP_SHR] = 1u;
    for (uint32_t op = WFK_OP_EQ; op <= WFK_OP_LOR; op += 1u) fgrp[op] = 1u;
    for (uint32_t op = WFK_OP_ASSIGN; op <= WFK_OP_SHR_ASSIGN; op += 1u) fgrp[op] = 2u;
    for (uint32_t op = WFK_OP_DEREF; op <= WFK_OP_CAST; op += 1u) fgrp[op] = 3u;
    for (uint32_t op = WFK_OP_IDENT; op <= WFK_OP_SIZEOF_C; op += 1u) fgrp[op] = 4u;
    fgrp[WFK_OP_DOT] = 4u; fgrp[WFK_OP_ARROW] = 4u; fgrp[WFK_OP_INDEX] = 4u;

    o_rr[WFK_OP_ADD] = WF_MOP_ADD_RR;  o_ri[WFK_OP_ADD] = WF_MOP_ADD_RI;  fidx[WFK_OP_ADD] = 0u;
    o_rr[WFK_OP_SUB] = WF_MOP_SUB_RR;  o_ri[WFK_OP_SUB] = WF_MOP_SUB_RI;  fidx[WFK_OP_SUB] = 1u;
    o_rr[WFK_OP_MUL] = WF_MOP_IMUL_RR; o_ri[WFK_OP_MUL] = WF_MOP_IMUL_RI; fidx[WFK_OP_MUL] = 2u;
    o_rr[WFK_OP_BAND] = WF_MOP_AND_RR; o_ri[WFK_OP_BAND] = WF_MOP_AND_RI; fidx[WFK_OP_BAND] = 3u;
    o_rr[WFK_OP_BOR] = WF_MOP_OR_RR;   o_ri[WFK_OP_BOR] = WF_MOP_OR_RI;   fidx[WFK_OP_BOR] = 4u;
    o_rr[WFK_OP_BXOR] = WF_MOP_XOR_RR; o_ri[WFK_OP_BXOR] = WF_MOP_XOR_RI; fidx[WFK_OP_BXOR] = 5u;
    o_rr[WFK_OP_SHL] = WF_MOP_SHL_CL;  o_ri[WFK_OP_SHL] = WF_MOP_SHL_RI;  fidx[WFK_OP_SHL] = 6u;
    o_rr[WFK_OP_SHR] = WF_MOP_SAR_CL;  o_ri[WFK_OP_SHR] = WF_MOP_SAR_RI;  fidx[WFK_OP_SHR] = 7u;
    o_rr[WFK_OP_DIV] = WF_MOP_CDQ_IDIV; o_rr[WFK_OP_MOD] = WF_MOP_CDQ_IDIV;
    for (uint32_t op = WFK_OP_EQ; op <= WFK_OP_GE; op += 1u) { o_rr[op] = WF_MOP_CMP_RR; o_ri[op] = WF_MOP_CMP_RI; }
    o_rr[WFK_OP_NEG] = WF_MOP_NEG_R; o_rr[WFK_OP_BNOT] = WF_MOP_NOT_R;
    o_rr[WFK_OP_ASSIGN] = WF_MOP_MOV_RR; o_ri[WFK_OP_ASSIGN] = WF_MOP_MOV_RI32;

    for (uint32_t op = 0u; op < 64u; op += 1u)
    {
        g_c3.op_rr64[op] = o_rr[op];
        g_c3.op_ri64[op] = o_ri[op];
        g_c3.op_pack[op] =
            (uint64_t)o_rr[op] | ((uint64_t)o_ri[op] << 8) | ((uint64_t)ty_rule[op] << 16) |
            ((uint64_t)fgrp[op] << 20) | ((uint64_t)wfk_op_arity[op] << 24) |
            ((uint64_t)wfk_op_aux_mask[op] << 26) | ((uint64_t)wfk_op_pushes_val[op] << 34) |
            ((uint64_t)oflg[op] << 35) | ((uint64_t)fidx[op] << 43) |
            ((uint64_t)(op == WFK_OP_TERN) << 46);
    }

    for (uint32_t t1 = 0u; t1 < 16u; t1 += 1u)
    {
        for (uint32_t t2 = 0u; t2 < 16u; t2 += 1u)
        {
            const bool c1 = (t1 >= WF_CTY_F32 && t1 <= WF_CTY_VEC), c2 = (t2 >= WF_CTY_F32 && t2 <= WF_CTY_VEC);
            const uint32_t p1 = t1 < WF_CTY_I32 ? WF_CTY_I32 : t1, p2 = t2 < WF_CTY_I32 ? WF_CTY_I32 : t2;
            uint32_t cm = p1 > p2 ? p1 : p2;
            if (p1 == WF_CTY_PTR || p2 == WF_CTY_PTR) cm = WF_CTY_PTR;
            if (t1 == WF_CTY_VEC || t2 == WF_CTY_VEC) cm = WF_CTY_VEC;
            else if (t1 == WF_CTY_LDOUBLE || t2 == WF_CTY_LDOUBLE) cm = WF_CTY_LDOUBLE;
            else if (t1 == WF_CTY_I128 || t2 == WF_CTY_I128) cm = WF_CTY_I128;
            else if (t1 == WF_CTY_F64 || t2 == WF_CTY_F64) cm = WF_CTY_F64;
            else if (t1 == WF_CTY_F32 || t2 == WF_CTY_F32) cm = WF_CTY_F32;
            const uint8_t cb = (c1 || c2) ? 0x10u : 0u;
            const uint8_t uf = ((cm & 1u) != 0u || cm == WF_CTY_PTR) ? 0x80u : 0u;
            const uint8_t r0_rhs = (cm == WF_CTY_PTR && t1 != WF_CTY_PTR) ? 0x40u : 0u;
            g_c3.t_type[0][t1][t2] = (uint8_t)((cm & 15u) | cb | uf | r0_rhs);
            uint8_t r1 = (uint8_t)(cm & 15u), r1f = cb | uf;
            if (t1 == WF_CTY_PTR && t2 == WF_CTY_PTR) r1 = WF_CTY_I64;
            else if (t1 == WF_CTY_PTR && t2 < WF_CTY_PTR) { r1 = WF_CTY_PTR; r1f |= 0x20u; }
            else if (t2 == WF_CTY_PTR && t1 < WF_CTY_PTR) { r1 = WF_CTY_PTR; r1f |= 0x40u; }
            else if (r1 == WF_CTY_PTR && t1 != WF_CTY_PTR) r1f |= 0x40u;
            g_c3.t_type[1][t1][t2] = r1 | r1f;
            g_c3.t_type[2][t1][t2] = (uint8_t)(WF_CTY_I32 | cb | uf);
            g_c3.t_type[3][t1][t2] = (uint8_t)((p1 & 15u) | (c1 ? 0x10u : 0u));
            g_c3.t_type[4][t1][t2] = (uint8_t)((t1 & 15u) | cb);
            g_c3.t_type[5][t1][t2] = (uint8_t)((p1 & 15u) | (c1 ? 0x10u : 0u));
            g_c3.t_type[6][t1][t2] = (uint8_t)(WF_CTY_PTR | (c1 ? 0x10u : 0u));
            g_c3.t_type[7][t1][t2] = (uint8_t)((t1 & 15u) | (c1 ? 0x10u : 0u));
        }
    }

    for (uint32_t g = 0u; g < 6u; g += 1u)
    {
        for (uint32_t f1 = 0u; f1 < 8u; f1 += 1u)
        {
            for (uint32_t f2 = 0u; f2 < 8u; f2 += 1u)
            {
                uint32_t cnt = 0u, fold_ok = 0u, out_f = WF_CFORM_TEMP, k1_sh = 0u, m0 = 0u, m1 = 0u;
                uint32_t d0 = 0u, s0 = 0u, d1 = 0u, s1 = 0u, im0 = 0u, im1 = 0u;
                if (f1 == WF_CFORM_COLD || f2 == WF_CFORM_COLD)
                {
                    g_c3.t_form[g][f1][f2] = wfk_pack_form_row(4u, 0u, WF_CFORM_COLD, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u);
                    continue;
                }
                if (g == 0u || g == 1u)
                {
                    if (f1 == WF_CFORM_IMM && f2 == WF_CFORM_IMM) { cnt = 0u; out_f = WF_CFORM_IMM; fold_ok = 1u; }
                    else if ((f1 == WF_CFORM_HOME || f1 == WF_CFORM_TEMP) && f2 == WF_CFORM_IMM)
                    {
                        cnt = 2u; k1_sh = 16u; m0 = WF_MOP_MOV_RR; d0 = 0u; s0 = 1u; d1 = 0u; im1 = 2u;
                    }
                    else if ((f1 == WF_CFORM_FRAME || f1 == WF_CFORM_MEM) && f2 == WF_CFORM_IMM)
                    {
                        cnt = 2u; k1_sh = 16u; m0 = WF_MOP_LOAD_DISP; d0 = 0u; s0 = 1u; im0 = 1u; d1 = 0u; im1 = 2u;
                    }
                    else if ((f1 == WF_CFORM_HOME || f1 == WF_CFORM_TEMP) && (f2 == WF_CFORM_FRAME || f2 == WF_CFORM_MEM))
                    {
                        cnt = 2u; m0 = WF_MOP_MOV_RR; d0 = 0u; s0 = 1u; m1 = WF_MOP_ADD_MEM; d1 = 0u; s1 = 2u; im1 = 2u;
                    }
                    else if ((f1 == WF_CFORM_FRAME || f1 == WF_CFORM_MEM) && (f2 == WF_CFORM_HOME || f2 == WF_CFORM_TEMP))
                    {
                        cnt = 2u; k1_sh = 8u; m0 = WF_MOP_LOAD_DISP; d0 = 0u; s0 = 1u; im0 = 1u; d1 = 0u; s1 = 2u;
                    }
                    else
                    {
                        cnt = 3u;
                        m0 = (f1 == WF_CFORM_IMM) ? WF_MOP_MOV_RI32 : ((f1 == WF_CFORM_HOME || f1 == WF_CFORM_TEMP) ? WF_MOP_MOV_RR : WF_MOP_LOAD_DISP);
                        d0 = 0u; s0 = 1u; im0 = 1u;
                        m1 = (f2 == WF_CFORM_IMM) ? WF_MOP_MOV_RI32 : ((f2 == WF_CFORM_HOME || f2 == WF_CFORM_TEMP) ? WF_MOP_MOV_RR : WF_MOP_LOAD_DISP);
                        d1 = 3u; s1 = 2u; im1 = 2u;
                    }
                }
                else if (g == 2u)
                {
                    out_f = f1;
                    if (f1 == WF_CFORM_HOME && f2 == WF_CFORM_IMM) { cnt = 1u; m0 = WF_MOP_MOV_RI32; d0 = 1u; im0 = 2u; }
                    else if (f1 == WF_CFORM_HOME && (f2 == WF_CFORM_HOME || f2 == WF_CFORM_TEMP)) { cnt = 1u; m0 = WF_MOP_MOV_RR; d0 = 1u; s0 = 2u; }
                    else if (f1 == WF_CFORM_HOME && (f2 == WF_CFORM_FRAME || f2 == WF_CFORM_MEM)) { cnt = 1u; m0 = WF_MOP_LOAD_DISP; d0 = 1u; s0 = 2u; im0 = 2u; }
                    else if ((f1 == WF_CFORM_FRAME || f1 == WF_CFORM_MEM) && f2 == WF_CFORM_IMM)
                    {
                        cnt = 2u; m0 = WF_MOP_MOV_RI32; d0 = 0u; im0 = 2u; m1 = WF_MOP_STORE_DISP; d1 = 1u; s1 = 0u; im1 = 1u;
                    }
                    else if ((f1 == WF_CFORM_FRAME || f1 == WF_CFORM_MEM) && (f2 == WF_CFORM_HOME || f2 == WF_CFORM_TEMP))
                    {
                        cnt = 1u; m0 = WF_MOP_STORE_DISP; d0 = 1u; s0 = 2u; im0 = 1u;
                    }
                    else
                    {
                        cnt = 2u; m0 = WF_MOP_LOAD_DISP; d0 = 0u; s0 = 2u; im0 = 2u; m1 = WF_MOP_STORE_DISP; d1 = 1u; s1 = 0u; im1 = 1u;
                    }
                }
                else if (g == 3u)
                {
                    if (f1 == WF_CFORM_IMM) { cnt = 0u; out_f = WF_CFORM_IMM; fold_ok = 1u; }
                    else
                    {
                        cnt = 2u; k1_sh = 8u;
                        m0 = (f1 == WF_CFORM_HOME || f1 == WF_CFORM_TEMP) ? WF_MOP_MOV_RR : WF_MOP_LOAD_DISP;
                        d0 = 0u; s0 = 1u; im0 = 1u; d1 = 0u; s1 = 0u;
                    }
                }
                else if (g == 4u) { cnt = 0u; out_f = f1; }
                else { cnt = 1u; out_f = WF_CFORM_TEMP; m0 = WF_MOP_CALL_REL32; d0 = 0u; }
                const uint32_t imf = ((im0 == 1u) ? 1u : 0u) | ((im0 == 2u) ? 2u : 0u) | ((im1 == 1u) ? 4u : 0u) | ((im1 == 2u) ? 8u : 0u);
                g_c3.t_form[g][f1][f2] = wfk_pack_form_row(cnt, fold_ok, out_f, m0, m1, k1_sh, imf, d0 * 4u, s0 * 4u, d1 * 4u, s1 * 4u);
            }
        }
    }
    for (uint32_t f = 0u; f < 8u; f += 1u) g_c3.leaf_fp8[f] = g_c3.t_form[4][f][WF_CFORM_NONE];
}

static inline int32_t wfk_fold8_val(uint32_t fidx, int32_t a, int32_t b)
{
    int32_t result;
    const uint32_t ua = (uint32_t)a, ub = (uint32_t)b, sh = ub & 31u;
    switch (fidx & 7u)
    {
    case 0u:
        result = (int32_t)(ua + ub);
        break;
    case 1u:
        result = (int32_t)(ua - ub);
        break;
    case 2u:
        result = (int32_t)(ua * ub);
        break;
    case 3u:
        result = (int32_t)(ua & ub);
        break;
    case 4u:
        result = (int32_t)(ua | ub);
        break;
    case 5u:
        result = (int32_t)(ua ^ ub);
        break;
    case 6u:
        result = (int32_t)(ua << sh);
        break;
    default:
        result = a >> sh;
        break;
    }
    return result;
}

WFK_COLD_MOST
static uint64_t wfk_c3_memb_or_fold_cold(
    const WfkCorpus* c, uint32_t fi_dreg, uint32_t rec_tok, uint64_t opk, uint64_t lhs, uint64_t rhs)
{
    uint64_t result;
    const uint32_t oflg = (uint32_t)((opk >> 35) & 255u);
    if ((oflg & 0x02u) != 0u)
    {
        const uint32_t fi = fi_dreg >> 4, dreg = fi_dreg & 15u;
        const uint32_t unit_id = c->funcs[fi].unit_id;
        const uint32_t sid = (uint32_t)((lhs >> 48) & 0xfffu);
        const uint32_t fid = c->tok_data[c->fn_soa_start[fi] + rec_tok + 1u] & 0xfffffu;
        const uint64_t mkey = ((uint64_t)unit_id << 36) | ((uint64_t)sid << 20) | (uint64_t)fid;
        const uint32_t mh = wfk_hash_member(unit_id * 0x85ebca6bu, sid, fid, c->member_shift);
        const WfkMemberSlot ms = c->member_tab[mh];
        const uint64_t mval = (ms.key == mkey) ? ms.val64 : wfk_member_lookup_cold(c, unit_id, sid, fid);
        const uint32_t dot_m = -((oflg >> 7) & 1u);
        const uint32_t m_disp = ((uint32_t)lhs & dot_m) + (uint32_t)mval;
        const uint32_t m_reg = (oflg & 0x80u) ? (uint32_t)((lhs >> 32) & 15u) : dreg;
        result = (mval & UINT64_C(0x0ffffff000000000)) | ((uint64_t)m_reg << 32) | (uint64_t)m_disp;
    }
    else
    {
        result = (uint64_t)(uint32_t)wfk_fold8_val((uint32_t)((opk >> 43) & 7u), (int32_t)lhs, (int32_t)rhs);
    }
    return result;
}

static void wfk_c3_run_range_scalar(
    WfkState* st, uint32_t fi, uint32_t r_cur, uint32_t r_end,
    uint64_t* restrict vstk, uint32_t vsp, uint64_t v0, uint32_t mc, uint32_t mc0, uint32_t* io_mop_total)
{
    const WfkCorpus* const c = st->corpus;
    const WfkC3Tables* const restrict t = &g_c3;
    const uint64_t* const restrict vals64 = st->tok_val64 + c->fn_soa_start[fi];
    const WfkRec* const restrict recs = st->recs;
    const WfkC2Out* const restrict c2_out = st->rec_c2_out;
    uint64_t* const restrict c3_meta64 = (uint64_t*)st->rec_c3_meta;
    uint64_t* const restrict mops = st->mops;

    for (uint32_t r = r_cur; r < r_end; r += 1u)
    {
        const WfkRec rec = recs[r];
        const uint64_t opk = t->op_pack[rec.op];
        const uint32_t oflg = (uint32_t)((opk >> 35) & 255u);
        const WfkC2Out c2 = c2_out[r];
        const uint32_t dreg = wfk_cmov32_hard((uint32_t)(c2.dst_reg < 16u), (uint32_t)c2.dst_reg, WF_REG_RAX);

        const uint32_t ar = (uint32_t)((opk >> 24) & 3u) + ((uint32_t)rec.aux & (uint32_t)((opk >> 26) & 255u));
        const uint32_t raw_off = ((opk >> 46) & 1u) ? 2u : ar;
        const uint32_t lidx = (raw_off > 0u && vsp + 1u > raw_off) ? (vsp + 1u - raw_off) : 0u;
        const uint64_t rhs = v0;
        const uint64_t lhs = wfk_cmov64_hard((uint32_t)(raw_off == 1u), v0, vstk[lidx]);

        const uint32_t t1 = (uint32_t)((lhs >> 40) & 15u);
        const uint32_t t2 = (ar >= 2u) ? (uint32_t)((rhs >> 40) & 15u) : WF_CTY_VOID_OTHER;
        const uint8_t t_row = t->t_type[(opk >> 16) & 7u][t1][t2];

        const uint64_t lv = vals64[rec.tok];
        const uint32_t lhs_f = (uint32_t)(wfk_cmov64_hard(oflg & 0x01u, lv, lhs) >> 36) & 7u;
        const uint32_t rhs_f = (ar >= 2u) ? ((uint32_t)(rhs >> 36) & 7u) : WF_CFORM_NONE;
        const uint64_t fp = t->t_form[(opk >> 20) & 7u][(t_row & 0x10u) ? WF_CFORM_COLD : lhs_f][rhs_f];

        const uint32_t dcls = (uint32_t)((lhs >> 44) & 15u);
        const uint64_t hi_src = wfk_cmov64_hard(t_row & 0x40u, rhs, lhs);
        const uint32_t is_alu = (oflg >> 6) & 1u;
        const uint32_t is_sp = is_alu & (uint32_t)(c2.dst_reg == 0xfeu);

        const uint32_t out_ty = wfk_cmov32_hard(oflg & 0x0cu, dcls, t_row & 15u);
        uint32_t out_ptee = wfk_cmov32_hard(oflg & 0x20u, t1, (uint32_t)((hi_src >> 44) & 15u));
        out_ptee = wfk_cmov32_hard(oflg & 0x04u, dcls, out_ptee);
        out_ptee = wfk_cmov32_hard(oflg & 0x08u, 0u, out_ptee);
        uint32_t out_f = wfk_cmov32_hard(is_alu, (uint32_t)((fp >> 4) & 7u), WF_CFORM_TEMP);
        out_f = wfk_cmov32_hard(is_sp, WF_CFORM_FRAME, out_f);
        out_f = wfk_cmov32_hard(oflg & 0x04u, WF_CFORM_MEM, out_f);
        out_f = wfk_cmov32_hard(oflg & 0x08u, (uint32_t)t->call_form[dcls], out_f);
        const uint32_t out_reg = wfk_cmov32_hard(oflg & 0x08u, WF_REG_RAX, dreg);
        const uint32_t out_d = (uint32_t)c2.dst_slot & -is_sp;

        uint64_t res = (hi_src & UINT64_C(0x0fff000000000000)) | ((uint64_t)out_ptee << 44) |
                       ((uint64_t)out_ty << 40) | ((uint64_t)out_f << 36) | ((uint64_t)out_reg << 32) | (uint64_t)out_d;
        const uint64_t lv_or_cast = wfk_cmov64_hard(oflg & 0x10u, (lv & ~UINT64_C(0xf00000000)) | ((uint64_t)dreg << 32), lv);
        res = wfk_cmov64_hard(oflg & 0x11u, lv_or_cast, res);

        uint32_t moff = 0u;
        if (__builtin_expect(((oflg & 0x02u) | (is_alu & (uint32_t)((fp >> 3) & 1u))) != 0u, 0))
        {
            const uint64_t cv = wfk_c3_memb_or_fold_cold(c, (fi << 4) | dreg, rec.tok, opk, lhs, rhs);
            if ((oflg & 0x02u) != 0u)
            {
                res = cv;
                const uint32_t dot_m = -((oflg >> 7) & 1u);
                moff = (uint32_t)cv - ((uint32_t)lhs & dot_m);
            }
            else res = (res & UINT64_C(0xffffff0000000000)) | ((uint64_t)WF_CFORM_IMM << 36) | (uint64_t)(uint32_t)cv;
        }

        const uint32_t r_tcls = (uint32_t)((res >> 40) & 15u);
        const uint32_t sz6 = t->cls_sz6[r_tcls];
        const uint32_t rpack = dreg | (((uint32_t)(lhs >> 32) & 15u) << 4) | (((uint32_t)(rhs >> 32) & 15u) << 8) | ((uint32_t)WF_REG_R11 << 12);
        const uint32_t o_rr = (uint32_t)(opk & 255u);
        const uint32_t o1 = ((((uint32_t)(fp >> 16) & 255u) | ((uint32_t)(opk & 0xffffu) << 8)) >> ((uint32_t)(fp >> 24) & 31u)) & 255u;

        const uint32_t imf = (uint32_t)(fp >> 32) & 15u;
        const uint32_t lhs_d = (uint32_t)lhs, rhs_d = (uint32_t)rhs;
        const uint32_t im0 = wfk_cmov32_hard(imf & 2u, rhs_d, wfk_cmov32_hard(imf & 1u, lhs_d, 0u));
        const uint32_t im1 = wfk_cmov32_hard(imf & 8u, rhs_d, wfk_cmov32_hard(imf & 4u, lhs_d, 0u));

        mops[mc + 0u] = (uint64_t)(((uint32_t)(fp >> 8) & 255u) | sz6 | (((rpack >> ((fp >> 36) & 15u)) & 15u) << 8) | (((rpack >> ((fp >> 40) & 15u)) & 15u) << 12)) | ((uint64_t)im0 << 32);
        mops[mc + 1u] = (uint64_t)(o1 | sz6 | (((rpack >> ((fp >> 44) & 15u)) & 15u) << 8) | (((rpack >> ((fp >> 48) & 15u)) & 15u) << 12)) | ((uint64_t)im1 << 32);
        mops[mc + 2u] = (uint64_t)(o_rr | sz6 | (dreg << 8) | ((uint32_t)WF_REG_R11 << 12));
        mc += (uint32_t)(fp & 7u);

        c3_meta64[r] = (uint64_t)r_tcls | (((res >> 36) & 15u) << 8) | ((uint64_t)lhs_f << 16) | ((uint64_t)rhs_f << 24) | ((uint64_t)moff << 32);

        vstk[vsp] = v0;
        const uint32_t nvsp = (vsp >= ar + 32u) ? (vsp - ar) : 32u;
        const uint32_t push = (uint32_t)((opk >> 34) & 1u);
        const uint64_t pop_v0 = wfk_cmov64_hard((uint32_t)(ar == 0u), v0, vstk[nvsp]);
        v0 = wfk_cmov64_hard(push, res, pop_v0);
        vsp = nvsp + push;
    }
    st->fn_ranges[fi].mop_start = mc0;
    st->fn_ranges[fi].mop_count = mc - mc0;
    *io_mop_total += (mc - mc0);
}

static void wfk_pass_c3_scalar_ref(WfkState* st)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    uint32_t mc = 0u, mop_total = 0u;
    const __m512i v_z = _mm512_setzero_si512();
    _mm512_storeu_si512(st->c3_vstk + 0u, v_z); _mm512_storeu_si512(st->c3_vstk + 8u, v_z);
    _mm512_storeu_si512(st->c3_vstk + 16u, v_z); _mm512_storeu_si512(st->c3_vstk + 24u, v_z);
    for (uint32_t i = 0u; i < nf; i += 1u)
    {
        if (st->fn_covered[i] == 0u) continue;
        const uint32_t rb = st->fn_ranges[i].rec_start, nr = st->fn_ranges[i].rec_count;
        if (nr == 0u) { st->fn_ranges[i].mop_start = mc; st->fn_ranges[i].mop_count = 0u; continue; }
        st->c3_vstk[32u] = 0ULL;
        wfk_c3_run_range_scalar(st, i, rb, rb + nr, st->c3_vstk, 32u, 0ULL, mc, mc, &mop_total);
        mc += st->fn_ranges[i].mop_count;
    }
    st->mop_used = mop_total;
}

static void wfk_c3_emit_func_simd(WfkState* st, uint32_t fi, uint32_t* io_mc);

WFK_COLD_MOST
static void wfk_c3_t8_handle_cold(WfkState* st, __mmask8 m_cold)
{
    const WfkCorpus* const c = st->corpus;
    WfkC3ColdBox* const B = &st->c3_cold;
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        if (((m_cold >> k) & 1u) == 0u) continue;
        const uint64_t lhs = B->cold_lhs[k];
        const uint32_t oflg = B->cold_oflg[k];
        const uint32_t sid = (uint32_t)((lhs >> 48) & 0xfffu);
        const uint32_t fid = c->tok_data[B->cold_gtok[k] + 1u] & 0xfffffu;
        const uint64_t mval = wfk_member_lookup_cold(c, B->cold_unit[k], sid, fid);
        const uint32_t dot_m = -((oflg >> 7) & 1u);
        const uint32_t m_disp = ((uint32_t)lhs & dot_m) + (uint32_t)mval;
        const uint32_t m_reg = (oflg & 0x80u) ? (uint32_t)((lhs >> 32) & 15u) : B->cold_dreg[k];
        B->cold_res[k] = (mval & UINT64_C(0x0ffffff000000000)) | ((uint64_t)m_reg << 32) | (uint64_t)m_disp;
        B->cold_moff[k] = (uint32_t)mval;
    }
}

static void wfk_c3_t8_finish_tail(WfkState* st, uint32_t fi, uint32_t gpos, uint32_t gend)
{
    const WfkCorpus* const c = st->corpus;
    const WfkC3Tables* const restrict t = &g_c3;
    const uint64_t* const restrict vals64 = st->tok_val64 + c->fn_soa_start[fi];
    const WfkRec* const restrict recs = st->recs;
    const WfkChild* const restrict child = st->rec_child;
    const WfkC2Out* const restrict c2_out = st->rec_c2_out;
    uint64_t* const restrict res_all = st->rec_res;
    uint64_t* const restrict fp_all = st->rec_fp;
    uint64_t* const restrict c3_meta_all = (uint64_t*)st->rec_c3_meta;

    for (uint32_t g = gpos; g < gend; g += 1u)
    {
        const WfkRec rec = recs[g];
        const WfkChild ch = child[g];
        const uint64_t opk = t->op_pack[rec.op];
        const uint32_t oflg = (uint32_t)((opk >> 35) & 255u);
        const WfkC2Out c2 = c2_out[g];
        const uint32_t dreg = wfk_cmov32_hard((uint32_t)(c2.dst_reg < 16u), (uint32_t)c2.dst_reg, WF_REG_RAX);
        const uint32_t ar = (uint32_t)((opk >> 24) & 3u) + ((uint32_t)rec.aux & (uint32_t)((opk >> 26) & 255u));
        const uint64_t lhs = res_all[ch.c0], rhs = res_all[ch.c1];
        const uint32_t t1 = (uint32_t)((lhs >> 40) & 15u);
        const uint32_t t2 = (ar >= 2u) ? (uint32_t)((rhs >> 40) & 15u) : WF_CTY_VOID_OTHER;
        const uint8_t t_row = t->t_type[(opk >> 16) & 7u][t1][t2];
        const uint64_t lv = vals64[rec.tok];
        const uint32_t lhs_f = (uint32_t)(wfk_cmov64_hard(oflg & 0x01u, lv, lhs) >> 36) & 7u;
        const uint32_t rhs_f = (ar >= 2u) ? ((uint32_t)(rhs >> 36) & 7u) : WF_CFORM_NONE;
        const uint64_t fp = t->t_form[(opk >> 20) & 7u][(t_row & 0x10u) ? WF_CFORM_COLD : lhs_f][rhs_f];
        fp_all[g] = fp;

        const uint32_t dcls = (uint32_t)((lhs >> 44) & 15u);
        const uint64_t hi_src = wfk_cmov64_hard(t_row & 0x40u, rhs, lhs);
        const uint32_t is_alu = (oflg >> 6) & 1u, is_sp = is_alu & (uint32_t)(c2.dst_reg == 0xfeu);
        const uint32_t out_ty = wfk_cmov32_hard(oflg & 0x0cu, dcls, t_row & 15u);
        uint32_t out_ptee = wfk_cmov32_hard(oflg & 0x20u, t1, (uint32_t)((hi_src >> 44) & 15u));
        out_ptee = wfk_cmov32_hard(oflg & 0x04u, dcls, out_ptee);
        out_ptee = wfk_cmov32_hard(oflg & 0x08u, 0u, out_ptee);
        uint32_t out_f = wfk_cmov32_hard(is_alu, (uint32_t)((fp >> 4) & 7u), WF_CFORM_TEMP);
        out_f = wfk_cmov32_hard(is_sp, WF_CFORM_FRAME, out_f);
        out_f = wfk_cmov32_hard(oflg & 0x04u, WF_CFORM_MEM, out_f);
        out_f = wfk_cmov32_hard(oflg & 0x08u, (uint32_t)t->call_form[dcls], out_f);
        const uint32_t out_reg = wfk_cmov32_hard(oflg & 0x08u, WF_REG_RAX, dreg);
        const uint32_t out_d = (uint32_t)c2.dst_slot & -is_sp;
        uint64_t res = (hi_src & UINT64_C(0x0fff000000000000)) | ((uint64_t)out_ptee << 44) |
                       ((uint64_t)out_ty << 40) | ((uint64_t)out_f << 36) | ((uint64_t)out_reg << 32) | (uint64_t)out_d;
        const uint64_t lv_or_cast = wfk_cmov64_hard(oflg & 0x10u, (lv & ~UINT64_C(0xf00000000)) | ((uint64_t)dreg << 32), lv);
        res = wfk_cmov64_hard(oflg & 0x11u, lv_or_cast, res);

        uint32_t moff = 0u;
        if (__builtin_expect(((oflg & 0x02u) | (is_alu & (uint32_t)((fp >> 3) & 1u))) != 0u, 0))
        {
            const uint64_t cv = wfk_c3_memb_or_fold_cold(c, (fi << 4) | dreg, rec.tok, opk, lhs, rhs);
            if ((oflg & 0x02u) != 0u) { res = cv; const uint32_t dot_m = -((oflg >> 7) & 1u); moff = (uint32_t)cv - ((uint32_t)lhs & dot_m); }
            else res = (res & UINT64_C(0xffffff0000000000)) | ((uint64_t)WF_CFORM_IMM << 36) | (uint64_t)(uint32_t)cv;
        }
        res_all[g] = res;
        c3_meta_all[g] = (uint64_t)((res >> 40) & 15u) | (((res >> 36) & 15u) << 8) |
                         ((uint64_t)lhs_f << 16) | ((uint64_t)rhs_f << 24) | ((uint64_t)moff << 32);
    }
}

static inline void wfk_c3_t8_load_lane(WfkState* st, uint32_t k, uint32_t fi)
{
    WfkC3ColdBox* const B = &st->c3_cold;
    if (B->run_c2_on_load) wfk_run_c2_func_simd(st, fi);
    const uint32_t rb = st->fn_ranges[fi].rec_start, nr = st->fn_ranges[fi].rec_count;
    st->rec_res[rb + nr] = 0ULL;
    B->fi[k] = fi; B->rb[k] = rb; B->pos[k] = rb; B->end[k] = rb + nr;
    B->fn_s0[k] = st->corpus->fn_soa_start[fi];
    B->unit[k] = st->corpus->funcs[fi].unit_id;
}

WFK_COLD_MOST
static void wfk_c3_t8_refill(WfkState* st, __mmask8 m_done, uint32_t ord_n)
{
    WfkC3ColdBox* const B = &st->c3_cold;
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        if (((m_done >> k) & 1u) == 0u) continue;
        wfk_c3_emit_func_simd(st, B->fi[k], &B->mc);
        while (B->ord_idx < ord_n && st->fn_ranges[st->t4_order[B->ord_idx]].rec_count == 0u)
        {
            const uint32_t efi = st->t4_order[B->ord_idx++];
            if (B->run_c2_on_load) wfk_run_c2_func_simd(st, efi);
            st->fn_ranges[efi].mop_start = B->mc; st->fn_ranges[efi].mop_count = 0u;
        }
        if (B->ord_idx < ord_n) wfk_c3_t8_load_lane(st, k, st->t4_order[B->ord_idx++]);
        else B->active &= ~(1u << k);
    }
}

// Batched L1D-Hot Single-Pass 8-Lane C3-T8 Eval (+ immediate C3-emit on lane completion, + C2 on lane load in C23!):
__attribute__((noinline))
static void wfk_c3_t8_run(WfkState* st, bool run_c2_on_load)
{
    const WfkCorpus* const c = st->corpus;
    const WfkC3Tables* const restrict t = &g_c3;
    const uint32_t ord_n = st->covered_funcs;
    WfkC3ColdBox* const B = &st->c3_cold;
    memset(B, 0, sizeof(*B));
    B->run_c2_on_load = run_c2_on_load;

    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        while (B->ord_idx < ord_n && st->fn_ranges[st->t4_order[B->ord_idx]].rec_count == 0u)
        {
            const uint32_t efi = st->t4_order[B->ord_idx++];
            if (run_c2_on_load) wfk_run_c2_func_simd(st, efi);
            st->fn_ranges[efi].mop_start = B->mc; st->fn_ranges[efi].mop_count = 0u;
        }
        if (B->ord_idx < ord_n) { wfk_c3_t8_load_lane(st, k, st->t4_order[B->ord_idx++]); B->active |= (1u << k); }
    }

    __m256i v_pos = _mm256_loadu_si256((const __m256i*)B->pos);
    __m256i v_end = _mm256_loadu_si256((const __m256i*)B->end);
    __m256i v_fn_s0 = _mm256_loadu_si256((const __m256i*)B->fn_s0);
    __m256i v_unit = _mm256_loadu_si256((const __m256i*)B->unit);
    uint32_t active = B->active;

    const uint64_t* const restrict vals64_all = st->tok_val64;
    const uint32_t* const restrict tok_data = c->tok_data;
    const WfkMemberSlot* const restrict mtab = c->member_tab;
    const uint64_t* const restrict recs64 = (const uint64_t*)st->recs;
    const uint64_t* const restrict child64 = (const uint64_t*)st->rec_child;
    const uint64_t* const restrict c2_out64 = (const uint64_t*)st->rec_c2_out;
    uint64_t* const restrict res_all = st->rec_res;
    uint64_t* const restrict fp_all = st->rec_fp;
    uint64_t* const restrict c3_meta_all = (uint64_t*)st->rec_c3_meta;
    const uint64_t* const restrict op_pack = t->op_pack;
    const uint8_t* const restrict t_type = &t->t_type[0][0][0];
    const uint64_t* const restrict t_form = &t->t_form[0][0][0];

    const __m512i v_cf_lut16 = _mm512_load_si512(t->call_form_16);
    const __m128i v_mshift = _mm_cvtsi32_si128((int)c->member_shift);
    const __m256i v256_0 = _mm256_setzero_si256();
    const __m256i v256_1 = _mm256_set1_epi32(1);
    const __m256i v256_2 = _mm256_set1_epi32(2);
    const __m256i v256_3 = _mm256_set1_epi32(3);
    const __m256i v256_4 = _mm256_set1_epi32(4);
    const __m256i v256_7 = _mm256_set1_epi32(7);
    const __m256i v256_8 = _mm256_set1_epi32(8);
    const __m256i v256_15 = _mm256_set1_epi32(15);
    const __m256i v256_16 = _mm256_set1_epi32(16);
    const __m256i v256_31 = _mm256_set1_epi32(31);
    const __m256i v256_ff = _mm256_set1_epi32(255);
    const __m256i v256_fe = _mm256_set1_epi32(0xfe);
    const __m256i v256_fffff = _mm256_set1_epi32(0xfffff);
    const __m256i v256_fff0000 = _mm256_set1_epi32(0x0fff0000);
    const __m256i v256_fib = _mm256_set1_epi32((int)0x9e3779b1u);
    const __m256i v256_umul = _mm256_set1_epi32((int)0x85ebca6bu);
    const __m256i v256_rax = _mm256_set1_epi32(WF_REG_RAX);
    const __m256i v256_cty_void = _mm256_set1_epi32(WF_CTY_VOID_OTHER);
    const __m256i v256_cf_none = _mm256_set1_epi32(WF_CFORM_NONE);
    const __m256i v256_cf_cold = _mm256_set1_epi32(WF_CFORM_COLD);
    const __m256i v256_cf_temp = _mm256_set1_epi32(WF_CFORM_TEMP);
    const __m256i v256_cf_frame = _mm256_set1_epi32(WF_CFORM_FRAME);
    const __m256i v256_cf_mem = _mm256_set1_epi32(WF_CFORM_MEM);
    const __m512i v512_mval_hi = _mm512_set1_epi64((long long)UINT64_C(0x0ffffff000000000));
    const __m512i v512_no_reg = _mm512_set1_epi64((long long)~UINT64_C(0xf00000000));
    const __m512i v512_fold_keep = _mm512_set1_epi64((long long)UINT64_C(0xffffff0000000000));
    const __m512i v512_cform_imm = _mm512_set1_epi64((long long)((uint64_t)WF_CFORM_IMM << 36));

    while (active == 0xffu)
    {
        const __m128i p_lo = _mm256_castsi256_si128(v_pos), p_hi = _mm256_extracti128_si256(v_pos, 1);
        const uint64_t p01 = (uint64_t)_mm_cvtsi128_si64(p_lo), p23 = (uint64_t)_mm_extract_epi64(p_lo, 1);
        const uint64_t p45 = (uint64_t)_mm_cvtsi128_si64(p_hi), p67 = (uint64_t)_mm_extract_epi64(p_hi, 1);
        const uint32_t g0 = (uint32_t)p01, g1 = (uint32_t)(p01 >> 32), g2 = (uint32_t)p23, g3 = (uint32_t)(p23 >> 32);
        const uint32_t g4 = (uint32_t)p45, g5 = (uint32_t)(p45 >> 32), g6 = (uint32_t)p67, g7 = (uint32_t)(p67 >> 32);

        const uint64_t rc0 = recs64[g0], rc1 = recs64[g1], rc2 = recs64[g2], rc3 = recs64[g3];
        const uint64_t rc4 = recs64[g4], rc5 = recs64[g5], rc6 = recs64[g6], rc7 = recs64[g7];
        const uint64_t ch0 = child64[g0], ch1 = child64[g1], ch2 = child64[g2], ch3 = child64[g3];
        const uint64_t ch4 = child64[g4], ch5 = child64[g5], ch6 = child64[g6], ch7 = child64[g7];

        __m512i v_lhs = _mm512_castsi128_si512(_mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)ch0)), _mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)ch1))));
        v_lhs = _mm512_inserti32x4(v_lhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)ch2)), _mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)ch3))), 1);
        v_lhs = _mm512_inserti32x4(v_lhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)ch4)), _mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)ch5))), 2);
        v_lhs = _mm512_inserti32x4(v_lhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)ch6)), _mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)ch7))), 3);

        __m512i v_rhs = _mm512_castsi128_si512(_mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)(ch0 >> 32))), _mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)(ch1 >> 32)))));
        v_rhs = _mm512_inserti32x4(v_rhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)(ch2 >> 32))), _mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)(ch3 >> 32)))), 1);
        v_rhs = _mm512_inserti32x4(v_rhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)(ch4 >> 32))), _mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)(ch5 >> 32)))), 2);
        v_rhs = _mm512_inserti32x4(v_rhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)(ch6 >> 32))), _mm_loadl_epi64((const __m128i*)(res_all + (uint32_t)(ch7 >> 32)))), 3);

        __m512i v_opk = _mm512_castsi128_si512(_mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(op_pack + (rc0 & 255u))), _mm_loadl_epi64((const __m128i*)(op_pack + (rc1 & 255u)))));
        v_opk = _mm512_inserti32x4(v_opk, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(op_pack + (rc2 & 255u))), _mm_loadl_epi64((const __m128i*)(op_pack + (rc3 & 255u)))), 1);
        v_opk = _mm512_inserti32x4(v_opk, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(op_pack + (rc4 & 255u))), _mm_loadl_epi64((const __m128i*)(op_pack + (rc5 & 255u)))), 2);
        v_opk = _mm512_inserti32x4(v_opk, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(op_pack + (rc6 & 255u))), _mm_loadl_epi64((const __m128i*)(op_pack + (rc7 & 255u)))), 3);

        __m512i v_c2 = _mm512_castsi128_si512(_mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(c2_out64 + g0)), _mm_loadl_epi64((const __m128i*)(c2_out64 + g1))));
        v_c2 = _mm512_inserti32x4(v_c2, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(c2_out64 + g2)), _mm_loadl_epi64((const __m128i*)(c2_out64 + g3))), 1);
        v_c2 = _mm512_inserti32x4(v_c2, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(c2_out64 + g4)), _mm_loadl_epi64((const __m128i*)(c2_out64 + g5))), 2);
        v_c2 = _mm512_inserti32x4(v_c2, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(c2_out64 + g6)), _mm_loadl_epi64((const __m128i*)(c2_out64 + g7))), 3);

        const __m256i v_aux = _mm256_set_epi32(
            (int)((rc7 >> 16) & 0xffffu), (int)((rc6 >> 16) & 0xffffu), (int)((rc5 >> 16) & 0xffffu), (int)((rc4 >> 16) & 0xffffu),
            (int)((rc3 >> 16) & 0xffffu), (int)((rc2 >> 16) & 0xffffu), (int)((rc1 >> 16) & 0xffffu), (int)((rc0 >> 16) & 0xffffu));
        const __m256i v_tok = _mm256_set_epi32(
            (int)(rc7 >> 32), (int)(rc6 >> 32), (int)(rc5 >> 32), (int)(rc4 >> 32),
            (int)(rc3 >> 32), (int)(rc2 >> 32), (int)(rc1 >> 32), (int)(rc0 >> 32));
        const __m256i v_gtok = _mm256_add_epi32(v_fn_s0, v_tok);

        const __m128i gt_lo = _mm256_castsi256_si128(v_gtok), gt_hi = _mm256_extracti128_si256(v_gtok, 1);
        const uint64_t gt01 = (uint64_t)_mm_cvtsi128_si64(gt_lo), gt23 = (uint64_t)_mm_extract_epi64(gt_lo, 1);
        const uint64_t gt45 = (uint64_t)_mm_cvtsi128_si64(gt_hi), gt67 = (uint64_t)_mm_extract_epi64(gt_hi, 1);
        __m512i v_lv = _mm512_castsi128_si512(_mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(vals64_all + (uint32_t)gt01)), _mm_loadl_epi64((const __m128i*)(vals64_all + (uint32_t)(gt01 >> 32)))));
        v_lv = _mm512_inserti32x4(v_lv, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(vals64_all + (uint32_t)gt23)), _mm_loadl_epi64((const __m128i*)(vals64_all + (uint32_t)(gt23 >> 32)))), 1);
        v_lv = _mm512_inserti32x4(v_lv, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(vals64_all + (uint32_t)gt45)), _mm_loadl_epi64((const __m128i*)(vals64_all + (uint32_t)(gt45 >> 32)))), 2);
        v_lv = _mm512_inserti32x4(v_lv, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(vals64_all + (uint32_t)gt67)), _mm_loadl_epi64((const __m128i*)(vals64_all + (uint32_t)(gt67 >> 32)))), 3);

        const __m256i v_opk_lo = _mm512_cvtepi64_epi32(v_opk);
        const __m256i v_opk_hi = _mm512_cvtepi64_epi32(_mm512_srli_epi64(v_opk, 32));
        const __m256i v_oflg = _mm256_and_si256(_mm256_srli_epi32(v_opk_hi, 3), v256_ff);
        const __m256i v_c2_dr_raw = _mm256_and_si256(_mm512_cvtepi64_epi32(v_c2), v256_ff);
        const __m256i v_c2_slot = _mm512_cvtepi64_epi32(_mm512_srli_epi64(v_c2, 32));
        const __m256i v_dreg = _mm256_mask_mov_epi32(v256_rax, _mm256_cmplt_epu32_mask(v_c2_dr_raw, v256_16), v_c2_dr_raw);

        const __m256i v_auxm = _mm256_and_si256(_mm512_cvtepi64_epi32(_mm512_srli_epi64(v_opk, 26)), v256_ff);
        const __m256i v_ar = _mm256_add_epi32(_mm256_and_si256(_mm256_srli_epi32(v_opk_lo, 24), v256_3), _mm256_and_si256(v_aux, v_auxm));
        const __mmask8 m_ar2 = _mm256_cmpge_epu32_mask(v_ar, v256_2);
        const __mmask8 m_o01 = _mm256_test_epi32_mask(v_oflg, v256_1);
        const __mmask8 m_o10 = _mm256_test_epi32_mask(v_oflg, v256_16);

        const __m256i v_lhs_hi = _mm512_cvtepi64_epi32(_mm512_srli_epi64(v_lhs, 32));
        const __m256i v_rhs_hi = _mm512_cvtepi64_epi32(_mm512_srli_epi64(v_rhs, 32));
        const __m256i v_lv_hi = _mm512_cvtepi64_epi32(_mm512_srli_epi64(v_lv, 32));
        const __m256i v_lhs_d = _mm512_cvtepi64_epi32(v_lhs);
        const __m256i v_rhs_d = _mm512_cvtepi64_epi32(v_rhs);
        const __m256i v_t1 = _mm256_and_si256(_mm256_srli_epi32(v_lhs_hi, 8), v256_15);
        const __m256i v_t2 = _mm256_mask_mov_epi32(v256_cty_void, m_ar2, _mm256_and_si256(_mm256_srli_epi32(v_rhs_hi, 8), v256_15));
        const __m256i v_tidx = _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(_mm256_and_si256(_mm256_srli_epi32(v_opk_lo, 16), v256_7), 8), _mm256_slli_epi32(v_t1, 4)), v_t2);

        const __m128i ti_lo = _mm256_castsi256_si128(v_tidx), ti_hi = _mm256_extracti128_si256(v_tidx, 1);
        const uint64_t ti01 = (uint64_t)_mm_cvtsi128_si64(ti_lo), ti23 = (uint64_t)_mm_extract_epi64(ti_lo, 1);
        const uint64_t ti45 = (uint64_t)_mm_cvtsi128_si64(ti_hi), ti67 = (uint64_t)_mm_extract_epi64(ti_hi, 1);
        const uint64_t tr_pack =
            (uint64_t)t_type[(uint32_t)ti01] | ((uint64_t)t_type[(uint32_t)(ti01 >> 32)] << 8) |
            ((uint64_t)t_type[(uint32_t)ti23] << 16) | ((uint64_t)t_type[(uint32_t)(ti23 >> 32)] << 24) |
            ((uint64_t)t_type[(uint32_t)ti45] << 32) | ((uint64_t)t_type[(uint32_t)(ti45 >> 32)] << 40) |
            ((uint64_t)t_type[(uint32_t)ti67] << 48) | ((uint64_t)t_type[(uint32_t)(ti67 >> 32)] << 56);
        const __m256i v_trow = _mm256_cvtepu8_epi32(_mm_cvtsi64_si128((long long)tr_pack));

        const __m256i v_lhs_f = _mm256_and_si256(_mm256_srli_epi32(_mm256_mask_mov_epi32(v_lhs_hi, m_o01, v_lv_hi), 4), v256_7);
        const __m256i v_rhs_f = _mm256_mask_mov_epi32(v256_cf_none, m_ar2, _mm256_and_si256(_mm256_srli_epi32(v_rhs_hi, 4), v256_7));
        const __m256i v_eff_lf = _mm256_mask_mov_epi32(v_lhs_f, _mm256_test_epi32_mask(v_trow, v256_16), v256_cf_cold);
        const __m256i v_fidx = _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(_mm256_and_si256(_mm256_srli_epi32(v_opk_lo, 20), v256_7), 6), _mm256_slli_epi32(v_eff_lf, 3)), v_rhs_f);

        const __m128i fi_lo = _mm256_castsi256_si128(v_fidx), fi_hi = _mm256_extracti128_si256(v_fidx, 1);
        const uint64_t fi01 = (uint64_t)_mm_cvtsi128_si64(fi_lo), fi23 = (uint64_t)_mm_extract_epi64(fi_lo, 1);
        const uint64_t fi45 = (uint64_t)_mm_cvtsi128_si64(fi_hi), fi67 = (uint64_t)_mm_extract_epi64(fi_hi, 1);
        const uint64_t fp0 = t_form[(uint32_t)fi01], fp1 = t_form[(uint32_t)(fi01 >> 32)];
        const uint64_t fp2 = t_form[(uint32_t)fi23], fp3 = t_form[(uint32_t)(fi23 >> 32)];
        const uint64_t fp4 = t_form[(uint32_t)fi45], fp5 = t_form[(uint32_t)(fi45 >> 32)];
        const uint64_t fp6 = t_form[(uint32_t)fi67], fp7 = t_form[(uint32_t)(fi67 >> 32)];
        fp_all[g0] = fp0; fp_all[g1] = fp1; fp_all[g2] = fp2; fp_all[g3] = fp3;
        fp_all[g4] = fp4; fp_all[g5] = fp5; fp_all[g6] = fp6; fp_all[g7] = fp7;
        const __m256i v_fp_lo = _mm256_set_epi32((int)(uint32_t)fp7, (int)(uint32_t)fp6, (int)(uint32_t)fp5, (int)(uint32_t)fp4,
                                                 (int)(uint32_t)fp3, (int)(uint32_t)fp2, (int)(uint32_t)fp1, (int)(uint32_t)fp0);

        const __m256i v_dcls = _mm256_and_si256(_mm256_srli_epi32(v_lhs_hi, 12), v256_15);
        const __m256i v_hi_src = _mm256_mask_mov_epi32(v_lhs_hi, _mm256_test_epi32_mask(v_trow, _mm256_set1_epi32(0x40)), v_rhs_hi);
        const __mmask8 m_alu = _mm256_test_epi32_mask(v_oflg, _mm256_set1_epi32(0x40));
        const __mmask8 m_sp = (__mmask8)(m_alu & _mm256_cmpeq_epi32_mask(v_c2_dr_raw, v256_fe));
        const __mmask8 m_o04 = _mm256_test_epi32_mask(v_oflg, v256_4);
        const __mmask8 m_o08 = _mm256_test_epi32_mask(v_oflg, v256_8);
        const __mmask8 m_o20 = _mm256_test_epi32_mask(v_oflg, _mm256_set1_epi32(0x20));

        const __m256i v_out_ty = _mm256_mask_mov_epi32(_mm256_and_si256(v_trow, v256_15), (__mmask8)(m_o04 | m_o08), v_dcls);
        __m256i v_out_ptee = _mm256_mask_mov_epi32(_mm256_and_si256(_mm256_srli_epi32(v_hi_src, 12), v256_15), m_o20, v_t1);
        v_out_ptee = _mm256_mask_mov_epi32(v_out_ptee, m_o04, v_dcls);
        v_out_ptee = _mm256_mask_mov_epi32(v_out_ptee, m_o08, v256_0);

        const __m256i v_cform = _mm512_castsi512_si256(_mm512_permutexvar_epi32(_mm512_castsi256_si512(v_dcls), v_cf_lut16));
        __m256i v_out_f = _mm256_mask_mov_epi32(v256_cf_temp, m_alu, _mm256_and_si256(_mm256_srli_epi32(v_fp_lo, 4), v256_7));
        v_out_f = _mm256_mask_mov_epi32(v_out_f, m_sp, v256_cf_frame);
        v_out_f = _mm256_mask_mov_epi32(v_out_f, m_o04, v256_cf_mem);
        v_out_f = _mm256_mask_mov_epi32(v_out_f, m_o08, v_cform);

        const __m256i v_out_reg = _mm256_mask_mov_epi32(v_dreg, m_o08, v256_rax);
        const __m256i v_out_d = _mm256_maskz_mov_epi32(m_sp, v_c2_slot);
        const __m256i v_res_hi32 = _mm256_or_si256(
            _mm256_or_si256(_mm256_and_si256(v_hi_src, v256_fff0000), _mm256_slli_epi32(v_out_ptee, 12)),
            _mm256_or_si256(_mm256_slli_epi32(v_out_ty, 8), _mm256_or_si256(_mm256_slli_epi32(v_out_f, 4), v_out_reg)));
        __m512i v_res = _mm512_or_si512(_mm512_cvtepu32_epi64(v_out_d), _mm512_slli_epi64(_mm512_cvtepu32_epi64(v_res_hi32), 32));

        const __m512i v_lv_cast = _mm512_or_si512(_mm512_and_si512(v_lv, v512_no_reg), _mm512_slli_epi64(_mm512_cvtepu32_epi64(v_dreg), 32));
        v_res = _mm512_mask_mov_epi64(v_res, (__mmask8)(m_o01 | m_o10), _mm512_mask_mov_epi64(v_lv, m_o10, v_lv_cast));

        // Branchless 8-op YMM constant fold:
        const __mmask8 m_fold = (__mmask8)(m_alu & _mm256_test_epi32_mask(v_fp_lo, v256_8));
        const __m256i v_sh = _mm256_and_si256(v_rhs_d, v256_31);
        const __mmask8 m_fb0 = _mm256_test_epi32_mask(v_opk_hi, _mm256_set1_epi32(1 << 11));
        const __mmask8 m_fb1 = _mm256_test_epi32_mask(v_opk_hi, _mm256_set1_epi32(1 << 12));
        const __mmask8 m_fb2 = _mm256_test_epi32_mask(v_opk_hi, _mm256_set1_epi32(1 << 13));
        const __m256i v_f01 = _mm256_mask_mov_epi32(_mm256_add_epi32(v_lhs_d, v_rhs_d), m_fb0, _mm256_sub_epi32(v_lhs_d, v_rhs_d));
        const __m256i v_f23 = _mm256_mask_mov_epi32(_mm256_mullo_epi32(v_lhs_d, v_rhs_d), m_fb0, _mm256_and_si256(v_lhs_d, v_rhs_d));
        const __m256i v_f45 = _mm256_mask_mov_epi32(_mm256_or_si256(v_lhs_d, v_rhs_d), m_fb0, _mm256_xor_si256(v_lhs_d, v_rhs_d));
        const __m256i v_f67 = _mm256_mask_mov_epi32(_mm256_sllv_epi32(v_lhs_d, v_sh), m_fb0, _mm256_srav_epi32(v_lhs_d, v_sh));
        const __m256i v_fv = _mm256_mask_mov_epi32(_mm256_mask_mov_epi32(v_f01, m_fb1, v_f23), m_fb2, _mm256_mask_mov_epi32(v_f45, m_fb1, v_f67));
        const __m512i v_fres = _mm512_or_si512(_mm512_or_si512(_mm512_and_si512(v_res, v512_fold_keep), v512_cform_imm), _mm512_cvtepu32_epi64(v_fv));
        v_res = _mm512_mask_mov_epi64(v_res, m_fold, v_fres);

        // Branchless 1-probe AVX-512 member hash + cold miss fallback:
        const __mmask8 m_memb = _mm256_test_epi32_mask(v_oflg, v256_2);
        const __m256i v_ftok = _mm256_maskz_add_epi32(m_memb, v_gtok, v256_1);
        const __m128i ft_lo = _mm256_castsi256_si128(v_ftok), ft_hi = _mm256_extracti128_si256(v_ftok, 1);
        const uint64_t ft01 = (uint64_t)_mm_cvtsi128_si64(ft_lo), ft23 = (uint64_t)_mm_extract_epi64(ft_lo, 1);
        const uint64_t ft45 = (uint64_t)_mm_cvtsi128_si64(ft_hi), ft67 = (uint64_t)_mm_extract_epi64(ft_hi, 1);
        const __m256i v_fid = _mm256_and_si256(_mm256_set_epi32(
            (int)tok_data[(uint32_t)(ft67 >> 32)], (int)tok_data[(uint32_t)ft67],
            (int)tok_data[(uint32_t)(ft45 >> 32)], (int)tok_data[(uint32_t)ft45],
            (int)tok_data[(uint32_t)(ft23 >> 32)], (int)tok_data[(uint32_t)ft23],
            (int)tok_data[(uint32_t)(ft01 >> 32)], (int)tok_data[(uint32_t)ft01]), v256_fffff);

        const __m256i v_sid = _mm256_and_si256(_mm256_srli_epi32(v_lhs_hi, 16), _mm256_set1_epi32(0xfff));
        const __m256i v_ubase = _mm256_mullo_epi32(v_unit, v256_umul);
        const __m256i v_hx = _mm256_xor_si256(_mm256_xor_si256(v_ubase, _mm256_slli_epi32(v_sid, 20)), v_fid);
        const __m256i v_mh = _mm256_maskz_srl_epi32(m_memb, _mm256_mullo_epi32(v_hx, v256_fib), v_mshift);

        const __m128i mh_lo = _mm256_castsi256_si128(v_mh), mh_hi = _mm256_extracti128_si256(v_mh, 1);
        const uint64_t mh01 = (uint64_t)_mm_cvtsi128_si64(mh_lo), mh23 = (uint64_t)_mm_extract_epi64(mh_lo, 1);
        const uint64_t mh45 = (uint64_t)_mm_cvtsi128_si64(mh_hi), mh67 = (uint64_t)_mm_extract_epi64(mh_hi, 1);
        const __m128i ms0 = _mm_loadu_si128((const __m128i*)(mtab + (uint32_t)mh01));
        const __m128i ms1 = _mm_loadu_si128((const __m128i*)(mtab + (uint32_t)(mh01 >> 32)));
        const __m128i ms2 = _mm_loadu_si128((const __m128i*)(mtab + (uint32_t)mh23));
        const __m128i ms3 = _mm_loadu_si128((const __m128i*)(mtab + (uint32_t)(mh23 >> 32)));
        const __m128i ms4 = _mm_loadu_si128((const __m128i*)(mtab + (uint32_t)mh45));
        const __m128i ms5 = _mm_loadu_si128((const __m128i*)(mtab + (uint32_t)(mh45 >> 32)));
        const __m128i ms6 = _mm_loadu_si128((const __m128i*)(mtab + (uint32_t)mh67));
        const __m128i ms7 = _mm_loadu_si128((const __m128i*)(mtab + (uint32_t)(mh67 >> 32)));
        __m512i v_skey = _mm512_castsi128_si512(_mm_unpacklo_epi64(ms0, ms1));
        v_skey = _mm512_inserti32x4(v_skey, _mm_unpacklo_epi64(ms2, ms3), 1);
        v_skey = _mm512_inserti32x4(v_skey, _mm_unpacklo_epi64(ms4, ms5), 2);
        v_skey = _mm512_inserti32x4(v_skey, _mm_unpacklo_epi64(ms6, ms7), 3);
        __m512i v_sval = _mm512_castsi128_si512(_mm_unpackhi_epi64(ms0, ms1));
        v_sval = _mm512_inserti32x4(v_sval, _mm_unpackhi_epi64(ms2, ms3), 1);
        v_sval = _mm512_inserti32x4(v_sval, _mm_unpackhi_epi64(ms4, ms5), 2);
        v_sval = _mm512_inserti32x4(v_sval, _mm_unpackhi_epi64(ms6, ms7), 3);

        const __m512i v_mkey = _mm512_or_si512(_mm512_slli_epi64(_mm512_cvtepu32_epi64(v_unit), 36),
                                               _mm512_cvtepu32_epi64(_mm256_or_si256(_mm256_slli_epi32(v_sid, 20), v_fid)));
        const __mmask8 m_hit = _mm512_mask_cmpeq_epi64_mask(m_memb, v_skey, v_mkey);

        const __m256i v_lhs_reg = _mm256_and_si256(v_lhs_hi, v256_15);
        const __m256i v_mval_lo = _mm512_cvtepi64_epi32(v_sval);
        const __mmask8 m_dot = (__mmask8)(m_hit & _mm256_test_epi32_mask(v_oflg, _mm256_set1_epi32(0x80)));
        const __m256i v_mdisp = _mm256_add_epi32(_mm256_maskz_mov_epi32(m_dot, v_lhs_d), v_mval_lo);
        const __m256i v_mreg = _mm256_mask_mov_epi32(v_dreg, m_dot, v_lhs_reg);
        const __m512i v_mres = _mm512_or_si512(
            _mm512_and_si512(v_sval, v512_mval_hi),
            _mm512_or_si512(_mm512_slli_epi64(_mm512_cvtepu32_epi64(v_mreg), 32), _mm512_cvtepu32_epi64(v_mdisp)));
        v_res = _mm512_mask_mov_epi64(v_res, m_hit, v_mres);
        __m256i v_moff = _mm256_maskz_mov_epi32(m_hit, v_mval_lo);

        const __mmask8 m_cold = (__mmask8)(m_memb & (~m_hit));
        if (__builtin_expect(m_cold != 0u, 0))
        {
            _mm512_storeu_si512(B->cold_lhs, v_lhs);
            _mm256_storeu_si256((__m256i*)B->cold_gtok, v_gtok);
            _mm256_storeu_si256((__m256i*)B->cold_dreg, v_dreg);
            _mm256_storeu_si256((__m256i*)B->cold_oflg, v_oflg);
            _mm256_storeu_si256((__m256i*)B->cold_unit, v_unit);
            wfk_c3_t8_handle_cold(st, m_cold);
            v_res = _mm512_mask_loadu_epi64(v_res, m_cold, B->cold_res);
            v_moff = _mm256_mask_loadu_epi32(v_moff, m_cold, B->cold_moff);
        }

        const __m128i rv01 = _mm512_castsi512_si128(v_res), rv23 = _mm512_extracti32x4_epi32(v_res, 1);
        const __m128i rv45 = _mm512_extracti32x4_epi32(v_res, 2), rv67 = _mm512_extracti32x4_epi32(v_res, 3);
        res_all[g0] = (uint64_t)_mm_cvtsi128_si64(rv01); res_all[g1] = (uint64_t)_mm_extract_epi64(rv01, 1);
        res_all[g2] = (uint64_t)_mm_cvtsi128_si64(rv23); res_all[g3] = (uint64_t)_mm_extract_epi64(rv23, 1);
        res_all[g4] = (uint64_t)_mm_cvtsi128_si64(rv45); res_all[g5] = (uint64_t)_mm_extract_epi64(rv45, 1);
        res_all[g6] = (uint64_t)_mm_cvtsi128_si64(rv67); res_all[g7] = (uint64_t)_mm_extract_epi64(rv67, 1);

        const __m256i v_res_hi = _mm512_cvtepi64_epi32(_mm512_srli_epi64(v_res, 32));
        const __m256i v_rtcls = _mm256_and_si256(_mm256_srli_epi32(v_res_hi, 8), v256_15);
        const __m256i v_meta_lo = _mm256_or_si256(
            _mm256_or_si256(v_rtcls, _mm256_slli_epi32(_mm256_and_si256(_mm256_srli_epi32(v_res_hi, 4), v256_15), 8)),
            _mm256_or_si256(_mm256_slli_epi32(v_lhs_f, 16), _mm256_slli_epi32(v_rhs_f, 24)));
        const __m512i v_meta = _mm512_or_si512(_mm512_cvtepu32_epi64(v_meta_lo), _mm512_slli_epi64(_mm512_cvtepu32_epi64(v_moff), 32));
        const __m128i mt01 = _mm512_castsi512_si128(v_meta), mt23 = _mm512_extracti32x4_epi32(v_meta, 1);
        const __m128i mt45 = _mm512_extracti32x4_epi32(v_meta, 2), mt67 = _mm512_extracti32x4_epi32(v_meta, 3);
        c3_meta_all[g0] = (uint64_t)_mm_cvtsi128_si64(mt01); c3_meta_all[g1] = (uint64_t)_mm_extract_epi64(mt01, 1);
        c3_meta_all[g2] = (uint64_t)_mm_cvtsi128_si64(mt23); c3_meta_all[g3] = (uint64_t)_mm_extract_epi64(mt23, 1);
        c3_meta_all[g4] = (uint64_t)_mm_cvtsi128_si64(mt45); c3_meta_all[g5] = (uint64_t)_mm_extract_epi64(mt45, 1);
        c3_meta_all[g6] = (uint64_t)_mm_cvtsi128_si64(mt67); c3_meta_all[g7] = (uint64_t)_mm_extract_epi64(mt67, 1);

        v_pos = _mm256_add_epi32(v_pos, v256_1);
        const __mmask8 m_done = _mm256_cmpge_epu32_mask(v_pos, v_end);
        if (__builtin_expect(m_done != 0u, 0))
        {
            _mm256_storeu_si256((__m256i*)B->pos, v_pos);
            _mm256_storeu_si256((__m256i*)B->end, v_end);
            _mm256_storeu_si256((__m256i*)B->fn_s0, v_fn_s0);
            _mm256_storeu_si256((__m256i*)B->unit, v_unit);
            B->active = active;
            wfk_c3_t8_refill(st, m_done, ord_n);
            v_pos = _mm256_loadu_si256((const __m256i*)B->pos);
            v_end = _mm256_loadu_si256((const __m256i*)B->end);
            v_fn_s0 = _mm256_loadu_si256((const __m256i*)B->fn_s0);
            v_unit = _mm256_loadu_si256((const __m256i*)B->unit);
            active = B->active;
        }
    }

    _mm256_storeu_si256((__m256i*)B->pos, v_pos);
    _mm256_storeu_si256((__m256i*)B->end, v_end);
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        if (((active >> k) & 1u) == 0u) continue;
        wfk_c3_t8_finish_tail(st, B->fi[k], B->pos[k], B->end[k]);
        wfk_c3_emit_func_simd(st, B->fi[k], &B->mc);
    }
    st->mop_used = B->mc;
}

// Sub-pass C3b: Contiguous 8-Wide AVX-512 Mop Emit (L1D-hot right after C3a, ZERO spills, in-reg vpermb!)
__attribute__((noinline))
static void wfk_c3_emit_func_simd(WfkState* st, uint32_t fi, uint32_t* io_mc)
{
    const uint32_t rb = st->fn_ranges[fi].rec_start, nrec = st->fn_ranges[fi].rec_count;
    const uint32_t mc0 = *io_mc;
    if (nrec == 0u)
    {
        st->fn_ranges[fi].mop_start = mc0;
        st->fn_ranges[fi].mop_count = 0u;
    }
    else
    {
        const WfkC3Tables* const restrict t = &g_c3;
        const uint64_t* const restrict recs64 = (const uint64_t*)(st->recs + rb);
        const WfkChild* const restrict child = st->rec_child + rb;
        const uint64_t* const restrict c2_out64 = (const uint64_t*)(st->rec_c2_out + rb);
        const uint64_t* const restrict res_fn = st->rec_res + rb;
        const uint64_t* const restrict res_all = st->rec_res;
        const uint64_t* const restrict fp_fn = st->rec_fp + rb;
        uint64_t* const restrict mops = st->mops;

        const __m512i v_sz6_lut16 = _mm512_load_si512(t->cls_sz6_16);
        const __m512i v_orr_lut64 = _mm512_load_si512(t->op_rr64);
        const __m512i v_ori_lut64 = _mm512_load_si512(t->op_ri64);
        const __m512i v512_0 = _mm512_setzero_si512();
        const __m256i v256_1 = _mm256_set1_epi32(1);
        const __m256i v256_2 = _mm256_set1_epi32(2);
        const __m256i v256_4 = _mm256_set1_epi32(4);
        const __m256i v256_7 = _mm256_set1_epi32(7);
        const __m256i v256_8 = _mm256_set1_epi32(8);
        const __m256i v256_15 = _mm256_set1_epi32(15);
        const __m256i v256_16 = _mm256_set1_epi32(16);
        const __m256i v256_31 = _mm256_set1_epi32(31);
        const __m256i v256_ff = _mm256_set1_epi32(255);
        const __m256i v256_rax = _mm256_set1_epi32(WF_REG_RAX);
        const __m256i v256_r11_12 = _mm256_set1_epi32((int)((uint32_t)WF_REG_R11 << 12));

        uint32_t mc = mc0;
        uint32_t r = 0u;
        for (; r + 8u <= nrec; r += 8u)
        {
            const __m512i v_rec = _mm512_loadu_si512(recs64 + r);
            const __m512i v_c2 = _mm512_loadu_si512(c2_out64 + r);
            const __m512i v_res = _mm512_loadu_si512(res_fn + r);
            const __m512i v_fp = _mm512_loadu_si512(fp_fn + r);
            const WfkChild* const ch = child + r;

            __m512i v_lhs = _mm512_castsi128_si512(_mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + ch[0].c0)), _mm_loadl_epi64((const __m128i*)(res_all + ch[1].c0))));
            v_lhs = _mm512_inserti32x4(v_lhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + ch[2].c0)), _mm_loadl_epi64((const __m128i*)(res_all + ch[3].c0))), 1);
            v_lhs = _mm512_inserti32x4(v_lhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + ch[4].c0)), _mm_loadl_epi64((const __m128i*)(res_all + ch[5].c0))), 2);
            v_lhs = _mm512_inserti32x4(v_lhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + ch[6].c0)), _mm_loadl_epi64((const __m128i*)(res_all + ch[7].c0))), 3);

            __m512i v_rhs = _mm512_castsi128_si512(_mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + ch[0].c1)), _mm_loadl_epi64((const __m128i*)(res_all + ch[1].c1))));
            v_rhs = _mm512_inserti32x4(v_rhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + ch[2].c1)), _mm_loadl_epi64((const __m128i*)(res_all + ch[3].c1))), 1);
            v_rhs = _mm512_inserti32x4(v_rhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + ch[4].c1)), _mm_loadl_epi64((const __m128i*)(res_all + ch[5].c1))), 2);
            v_rhs = _mm512_inserti32x4(v_rhs, _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)(res_all + ch[6].c1)), _mm_loadl_epi64((const __m128i*)(res_all + ch[7].c1))), 3);

            const __m512i v_op8 = _mm512_castsi128_si512(_mm512_cvtepi64_epi8(v_rec));
            const __m256i v_orr = _mm256_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_permutexvar_epi8(v_op8, v_orr_lut64)));
            const __m256i v_ori = _mm256_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_permutexvar_epi8(v_op8, v_ori_lut64)));

            const __m256i v_c2_dr = _mm256_and_si256(_mm512_cvtepi64_epi32(v_c2), v256_ff);
            const __m256i v_dreg = _mm256_mask_mov_epi32(v256_rax, _mm256_cmplt_epu32_mask(v_c2_dr, v256_16), v_c2_dr);
            const __m256i v_fp_lo = _mm512_cvtepi64_epi32(v_fp);
            const __m256i v_fp_hi = _mm512_cvtepi64_epi32(_mm512_srli_epi64(v_fp, 32));

            const __m256i v_rtcls = _mm256_and_si256(_mm512_cvtepi64_epi32(_mm512_srli_epi64(v_res, 40)), v256_15);
            const __m256i v_sz6 = _mm512_castsi512_si256(_mm512_permutexvar_epi32(_mm512_castsi256_si512(v_rtcls), v_sz6_lut16));

            const __m256i v_lhs_reg = _mm256_and_si256(_mm512_cvtepi64_epi32(_mm512_srli_epi64(v_lhs, 32)), v256_15);
            const __m256i v_rhs_reg = _mm256_and_si256(_mm512_cvtepi64_epi32(_mm512_srli_epi64(v_rhs, 32)), v256_15);
            const __m256i v_lhs_d = _mm512_cvtepi64_epi32(v_lhs);
            const __m256i v_rhs_d = _mm512_cvtepi64_epi32(v_rhs);

            const __m256i v_rpack = _mm256_or_si256(_mm256_or_si256(v_dreg, _mm256_slli_epi32(v_lhs_reg, 4)),
                                                    _mm256_or_si256(_mm256_slli_epi32(v_rhs_reg, 8), v256_r11_12));
            const __m256i v_d0 = _mm256_and_si256(_mm256_srlv_epi32(v_rpack, _mm256_and_si256(_mm256_srli_epi32(v_fp_hi, 4), v256_15)), v256_15);
            const __m256i v_s0 = _mm256_and_si256(_mm256_srlv_epi32(v_rpack, _mm256_and_si256(_mm256_srli_epi32(v_fp_hi, 8), v256_15)), v256_15);
            const __m256i v_d1 = _mm256_and_si256(_mm256_srlv_epi32(v_rpack, _mm256_and_si256(_mm256_srli_epi32(v_fp_hi, 12), v256_15)), v256_15);
            const __m256i v_s1 = _mm256_and_si256(_mm256_srlv_epi32(v_rpack, _mm256_and_si256(_mm256_srli_epi32(v_fp_hi, 16), v256_15)), v256_15);

            const __m256i v_o1_pack = _mm256_or_si256(_mm256_and_si256(_mm256_srli_epi32(v_fp_lo, 16), v256_ff),
                                                      _mm256_or_si256(_mm256_slli_epi32(v_orr, 8), _mm256_slli_epi32(v_ori, 16)));
            const __m256i v_o1 = _mm256_and_si256(_mm256_srlv_epi32(v_o1_pack, _mm256_and_si256(_mm256_srli_epi32(v_fp_lo, 24), v256_31)), v256_ff);

            const __m256i v_im0 = _mm256_mask_mov_epi32(_mm256_maskz_mov_epi32(_mm256_test_epi32_mask(v_fp_hi, v256_1), v_lhs_d),
                                                        _mm256_test_epi32_mask(v_fp_hi, v256_2), v_rhs_d);
            const __m256i v_im1 = _mm256_mask_mov_epi32(_mm256_maskz_mov_epi32(_mm256_test_epi32_mask(v_fp_hi, v256_4), v_lhs_d),
                                                        _mm256_test_epi32_mask(v_fp_hi, v256_8), v_rhs_d);

            const __m256i v_m0_lo = _mm256_or_si256(_mm256_or_si256(_mm256_and_si256(_mm256_srli_epi32(v_fp_lo, 8), v256_ff), v_sz6),
                                                    _mm256_or_si256(_mm256_slli_epi32(v_d0, 8), _mm256_slli_epi32(v_s0, 12)));
            const __m256i v_m1_lo = _mm256_or_si256(_mm256_or_si256(v_o1, v_sz6),
                                                    _mm256_or_si256(_mm256_slli_epi32(v_d1, 8), _mm256_slli_epi32(v_s1, 12)));
            const __m256i v_m2_lo = _mm256_or_si256(_mm256_or_si256(v_orr, v_sz6),
                                                    _mm256_or_si256(_mm256_slli_epi32(v_dreg, 8), v256_r11_12));

            const __m512i v_m0 = _mm512_or_si512(_mm512_cvtepu32_epi64(v_m0_lo), _mm512_slli_epi64(_mm512_cvtepu32_epi64(v_im0), 32));
            const __m512i v_m1 = _mm512_or_si512(_mm512_cvtepu32_epi64(v_m1_lo), _mm512_slli_epi64(_mm512_cvtepu32_epi64(v_im1), 32));
            const __m512i v_m2 = _mm512_cvtepu32_epi64(v_m2_lo);
            const __m512i v_plo = _mm512_unpacklo_epi64(v_m0, v_m1);
            const __m512i v_phi = _mm512_unpackhi_epi64(v_m0, v_m1);
            const __m512i v_2lo = _mm512_unpacklo_epi64(v_m2, v512_0);
            const __m512i v_2hi = _mm512_unpackhi_epi64(v_m2, v512_0);

            // 4-instruction XMM exclusive prefix sum of 8 counts (each 0..4, sum <= 32):
            const __m128i v_c8 = _mm256_cvtepi32_epi8(_mm256_and_si256(v_fp_lo, v256_7));
            __m128i v_p = _mm_slli_si128(v_c8, 1);
            v_p = _mm_add_epi8(v_p, _mm_slli_si128(v_p, 1));
            v_p = _mm_add_epi8(v_p, _mm_slli_si128(v_p, 2));
            v_p = _mm_add_epi8(v_p, _mm_slli_si128(v_p, 4));
            const uint64_t o07 = (uint64_t)_mm_cvtsi128_si64(v_p);
            const uint32_t sum8 = (uint32_t)(uint8_t)_mm_extract_epi8(v_p, 8);

            uint64_t* const mp = mops + mc;
            const uint32_t o1 = (uint32_t)((o07 >> 8) & 255u), o2 = (uint32_t)((o07 >> 16) & 255u), o3 = (uint32_t)((o07 >> 24) & 255u);
            const uint32_t o4 = (uint32_t)((o07 >> 32) & 255u), o5 = (uint32_t)((o07 >> 40) & 255u), o6 = (uint32_t)((o07 >> 48) & 255u), o7 = (uint32_t)(o07 >> 56);

            _mm_storeu_si128((__m128i*)(mp + 0u), _mm512_castsi512_si128(v_plo));
            _mm_storeu_si128((__m128i*)(mp + 2u), _mm512_castsi512_si128(v_2lo));
            _mm_storeu_si128((__m128i*)(mp + o1), _mm512_castsi512_si128(v_phi));
            _mm_storeu_si128((__m128i*)(mp + o1 + 2u), _mm512_castsi512_si128(v_2hi));
            _mm_storeu_si128((__m128i*)(mp + o2), _mm512_extracti32x4_epi32(v_plo, 1));
            _mm_storeu_si128((__m128i*)(mp + o2 + 2u), _mm512_extracti32x4_epi32(v_2lo, 1));
            _mm_storeu_si128((__m128i*)(mp + o3), _mm512_extracti32x4_epi32(v_phi, 1));
            _mm_storeu_si128((__m128i*)(mp + o3 + 2u), _mm512_extracti32x4_epi32(v_2hi, 1));
            _mm_storeu_si128((__m128i*)(mp + o4), _mm512_extracti32x4_epi32(v_plo, 2));
            _mm_storeu_si128((__m128i*)(mp + o4 + 2u), _mm512_extracti32x4_epi32(v_2lo, 2));
            _mm_storeu_si128((__m128i*)(mp + o5), _mm512_extracti32x4_epi32(v_phi, 2));
            _mm_storeu_si128((__m128i*)(mp + o5 + 2u), _mm512_extracti32x4_epi32(v_2hi, 2));
            _mm_storeu_si128((__m128i*)(mp + o6), _mm512_extracti32x4_epi32(v_plo, 3));
            _mm_storeu_si128((__m128i*)(mp + o6 + 2u), _mm512_extracti32x4_epi32(v_2lo, 3));
            _mm_storeu_si128((__m128i*)(mp + o7), _mm512_extracti32x4_epi32(v_phi, 3));
            _mm_storeu_si128((__m128i*)(mp + o7 + 2u), _mm512_extracti32x4_epi32(v_2hi, 3));
            mc += sum8;
        }

        for (; r < nrec; r += 1u)
        {
            const uint32_t op = (uint32_t)(recs64[r] & 255u);
            const uint32_t dr_raw = (uint32_t)(c2_out64[r] & 255u);
            const uint32_t dreg = wfk_cmov32_hard((uint32_t)(dr_raw < 16u), dr_raw, WF_REG_RAX);
            const uint64_t res = res_fn[r], fp = fp_fn[r];
            const uint64_t lhs = res_all[child[r].c0], rhs = res_all[child[r].c1];
            const uint32_t sz6 = t->cls_sz6[(res >> 40) & 15u];
            const uint32_t rpack = dreg | (((uint32_t)(lhs >> 32) & 15u) << 4) | (((uint32_t)(rhs >> 32) & 15u) << 8) | ((uint32_t)WF_REG_R11 << 12);
            const uint32_t o_rr = t->op_rr64[op], o_ri = t->op_ri64[op];
            const uint32_t o1 = ((((uint32_t)(fp >> 16) & 255u) | (o_rr << 8) | (o_ri << 16)) >> ((uint32_t)(fp >> 24) & 31u)) & 255u;
            const uint32_t imf = (uint32_t)(fp >> 32) & 15u;
            const uint32_t lhs_d = (uint32_t)lhs, rhs_d = (uint32_t)rhs;
            const uint32_t im0 = wfk_cmov32_hard(imf & 2u, rhs_d, wfk_cmov32_hard(imf & 1u, lhs_d, 0u));
            const uint32_t im1 = wfk_cmov32_hard(imf & 8u, rhs_d, wfk_cmov32_hard(imf & 4u, lhs_d, 0u));
            mops[mc + 0u] = (uint64_t)(((uint32_t)(fp >> 8) & 255u) | sz6 | (((rpack >> ((fp >> 36) & 15u)) & 15u) << 8) | (((rpack >> ((fp >> 40) & 15u)) & 15u) << 12)) | ((uint64_t)im0 << 32);
            mops[mc + 1u] = (uint64_t)(o1 | sz6 | (((rpack >> ((fp >> 44) & 15u)) & 15u) << 8) | (((rpack >> ((fp >> 48) & 15u)) & 15u) << 12)) | ((uint64_t)im1 << 32);
            mops[mc + 2u] = (uint64_t)(o_rr | sz6 | (dreg << 8) | ((uint32_t)WF_REG_R11 << 12));
            mops[mc + 3u] = 0ULL;
            mc += (uint32_t)(fp & 7u);
        }
        st->fn_ranges[fi].mop_start = mc0;
        st->fn_ranges[fi].mop_count = mc - mc0;
        *io_mc = mc;
    }
}

static void wfk_c3_run_range_br(
    WfkState* st, uint32_t fi, uint32_t r_cur, uint32_t r_end,
    uint64_t* restrict vstk, uint32_t vsp, uint64_t v0, uint32_t mc, uint32_t mc0, uint32_t* io_mop_total)
{
    const WfkCorpus* const c = st->corpus;
    const WfkC3Tables* const restrict t = &g_c3;
    const uint64_t* const restrict vals64 = st->tok_val64 + c->fn_soa_start[fi];
    const WfkRec* const restrict recs = st->recs;
    const WfkC2Out* const restrict c2_out = st->rec_c2_out;
    uint64_t* const restrict c3_meta64 = (uint64_t*)st->rec_c3_meta;
    uint64_t* const restrict mops = st->mops;

    for (uint32_t r = r_cur; r < r_end; r += 1u)
    {
        const WfkRec rec = recs[r];
        const uint64_t opk = t->op_pack[rec.op];
        const uint32_t oflg = (uint32_t)((opk >> 35) & 255u);

        // Fast predicted-branch leaf path (~48% of all records: skips t_type, t_form, c2_out, mop stores!):
        if ((oflg & 0x01u) != 0u)
        {
            const uint64_t lv = vals64[rec.tok];
            const uint32_t lf = (uint32_t)((lv >> 36) & 7u);
            if (__builtin_expect(lf != WF_CFORM_COLD, 1))
            {
                c3_meta64[r] = ((lv >> 40) & 15u) | ((uint64_t)lf << 8) | ((uint64_t)lf << 16) | ((uint64_t)WF_CFORM_NONE << 24);
                vstk[vsp++] = v0;
                v0 = lv;
                continue;
            }
        }

        const WfkC2Out c2 = c2_out[r];
        const uint32_t dreg = (c2.dst_reg < 16u) ? (uint32_t)c2.dst_reg : WF_REG_RAX;
        const uint32_t ar = (uint32_t)((opk >> 24) & 3u) + ((uint32_t)rec.aux & (uint32_t)((opk >> 26) & 255u));
        const uint32_t raw_off = ((opk >> 46) & 1u) ? 2u : ar;
        const uint32_t lidx = (raw_off > 0u && vsp + 1u > raw_off) ? (vsp + 1u - raw_off) : 0u;
        const uint64_t rhs = v0;
        const uint64_t lhs = (raw_off == 1u) ? v0 : vstk[lidx];

        const uint32_t t1 = (uint32_t)((lhs >> 40) & 15u);
        const uint32_t t2 = (ar >= 2u) ? (uint32_t)((rhs >> 40) & 15u) : WF_CTY_VOID_OTHER;
        const uint8_t t_row = t->t_type[(opk >> 16) & 7u][t1][t2];

        const uint64_t lv = ((oflg & 0x11u) != 0u) ? vals64[rec.tok] : 0ULL;
        const uint32_t lhs_f = (uint32_t)(((oflg & 0x01u) ? lv : lhs) >> 36) & 7u;
        const uint32_t rhs_f = (ar >= 2u) ? ((uint32_t)(rhs >> 36) & 7u) : WF_CFORM_NONE;
        const uint64_t fp = t->t_form[(opk >> 20) & 7u][(t_row & 0x10u) ? WF_CFORM_COLD : lhs_f][rhs_f];

        const uint32_t dcls = (uint32_t)((lhs >> 44) & 15u);
        const uint64_t hi_src = (t_row & 0x40u) ? rhs : lhs;
        const uint32_t is_alu = (oflg >> 6) & 1u;
        const uint32_t is_sp = is_alu & (uint32_t)(c2.dst_reg == 0xfeu);

        const uint32_t out_ty = (oflg & 0x0cu) ? dcls : (uint32_t)(t_row & 15u);
        uint32_t out_ptee = (oflg & 0x20u) ? t1 : (uint32_t)((hi_src >> 44) & 15u);
        if (oflg & 0x04u) out_ptee = dcls;
        if (oflg & 0x08u) out_ptee = 0u;
        uint32_t out_f = is_alu ? (uint32_t)((fp >> 4) & 7u) : WF_CFORM_TEMP;
        if (is_sp) out_f = WF_CFORM_FRAME;
        if (oflg & 0x04u) out_f = WF_CFORM_MEM;
        if (oflg & 0x08u) out_f = (uint32_t)t->call_form[dcls];
        const uint32_t out_reg = (oflg & 0x08u) ? WF_REG_RAX : dreg;
        const uint32_t out_d = is_sp ? (uint32_t)c2.dst_slot : 0u;

        uint64_t res;
        if (oflg & 0x11u)
            res = (oflg & 0x10u) ? ((lv & ~UINT64_C(0xf00000000)) | ((uint64_t)dreg << 32)) : lv;
        else
            res = (hi_src & UINT64_C(0x0fff000000000000)) | ((uint64_t)out_ptee << 44) |
                  ((uint64_t)out_ty << 40) | ((uint64_t)out_f << 36) | ((uint64_t)out_reg << 32) | (uint64_t)out_d;

        uint32_t moff = 0u;
        if (__builtin_expect(((oflg & 0x02u) | (is_alu & (uint32_t)((fp >> 3) & 1u))) != 0u, 0))
        {
            const uint64_t cv = wfk_c3_memb_or_fold_cold(c, (fi << 4) | dreg, rec.tok, opk, lhs, rhs);
            if ((oflg & 0x02u) != 0u)
            {
                res = cv;
                moff = (oflg & 0x80u) ? ((uint32_t)cv - (uint32_t)lhs) : (uint32_t)cv;
            }
            else res = (res & UINT64_C(0xffffff0000000000)) | ((uint64_t)WF_CFORM_IMM << 36) | (uint64_t)(uint32_t)cv;
        }

        const uint32_t r_tcls = (uint32_t)((res >> 40) & 15u);
        const uint32_t cnt = (uint32_t)(fp & 7u);
        if (cnt != 0u)
        {
            const uint32_t sz6 = t->cls_sz6[r_tcls];
            const uint32_t rpack = dreg | (((uint32_t)(lhs >> 32) & 15u) << 4) | (((uint32_t)(rhs >> 32) & 15u) << 8) | ((uint32_t)WF_REG_R11 << 12);
            const uint32_t o_rr = (uint32_t)(opk & 255u);
            const uint32_t o1 = ((((uint32_t)(fp >> 16) & 255u) | ((uint32_t)(opk & 0xffffu) << 8)) >> ((uint32_t)(fp >> 24) & 31u)) & 255u;
            const uint32_t imf = (uint32_t)(fp >> 32) & 15u;
            const uint32_t lhs_d = (uint32_t)lhs, rhs_d = (uint32_t)rhs;
            const uint32_t im0 = (imf & 2u) ? rhs_d : ((imf & 1u) ? lhs_d : 0u);
            const uint32_t im1 = (imf & 8u) ? rhs_d : ((imf & 4u) ? lhs_d : 0u);
            mops[mc + 0u] = (uint64_t)(((uint32_t)(fp >> 8) & 255u) | sz6 | (((rpack >> ((fp >> 36) & 15u)) & 15u) << 8) | (((rpack >> ((fp >> 40) & 15u)) & 15u) << 12)) | ((uint64_t)im0 << 32);
            if (cnt >= 2u) mops[mc + 1u] = (uint64_t)(o1 | sz6 | (((rpack >> ((fp >> 44) & 15u)) & 15u) << 8) | (((rpack >> ((fp >> 48) & 15u)) & 15u) << 12)) | ((uint64_t)im1 << 32);
            if (cnt >= 3u) mops[mc + 2u] = (uint64_t)(o_rr | sz6 | (dreg << 8) | ((uint32_t)WF_REG_R11 << 12));
            if (__builtin_expect(cnt == 4u, 0)) mops[mc + 3u] = 0ULL;
            mc += cnt;
        }

        c3_meta64[r] = (uint64_t)r_tcls | (((res >> 36) & 15u) << 8) | ((uint64_t)lhs_f << 16) | ((uint64_t)rhs_f << 24) | ((uint64_t)moff << 32);

        vstk[vsp] = v0;
        const uint32_t nvsp = (vsp >= ar + 32u) ? (vsp - ar) : 32u;
        if ((opk >> 34) & 1u) { v0 = res; vsp = nvsp + 1u; }
        else { if (ar != 0u) v0 = vstk[nvsp]; vsp = nvsp; }
    }
    st->fn_ranges[fi].mop_start = mc0;
    st->fn_ranges[fi].mop_count = mc - mc0;
    *io_mop_total += (mc - mc0);
}

static void wfk_pass_c3_br(WfkState* st)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    uint32_t mc = 0u, mop_total = 0u;
    const __m512i v_z = _mm512_setzero_si512();
    _mm512_storeu_si512(st->c3_vstk + 0u, v_z); _mm512_storeu_si512(st->c3_vstk + 8u, v_z);
    _mm512_storeu_si512(st->c3_vstk + 16u, v_z); _mm512_storeu_si512(st->c3_vstk + 24u, v_z);
    for (uint32_t i = 0u; i < nf; i += 1u)
    {
        if (st->fn_covered[i] == 0u) continue;
        const uint32_t rb = st->fn_ranges[i].rec_start, nr = st->fn_ranges[i].rec_count;
        if (nr == 0u) { st->fn_ranges[i].mop_start = mc; st->fn_ranges[i].mop_count = 0u; continue; }
        st->c3_vstk[32u] = 0ULL;
        wfk_c3_run_range_br(st, i, rb, rb + nr, st->c3_vstk, 32u, 0ULL, mc, mc, &mop_total);
        mc += st->fn_ranges[i].mop_count;
    }
    st->mop_used = mop_total;
}

static void wfk_pass_c3(WfkState* st) { wfk_c3_t8_run(st, false); }
static void wfk_pass_c23(WfkState* st) { wfk_pass_c2(st); wfk_c3_t8_run(st, false); }
static void wfk_pass_c23_br(WfkState* st) { wfk_pass_c2_br(st); wfk_pass_c3_br(st); }

// ============================================================================
// 10. Strict Verifier (Cross-C1/C2/C3 Bit-Exactness + Ground-Truth WFR1 Oracle)
// ============================================================================

static uint8_t wfk_op_to_rev(uint8_t op)
{
    uint8_t result;
    if (op >= WFK_OP_ADD && op <= WFK_OP_GE)
    {
        result = WF_REV_BINOP;
    }
    else
    {
        if (op == WFK_OP_LAND)
        {
            result = WF_REV_SC_AND;
        }
        else
        {
            if (op == WFK_OP_LOR)
            {
                result = WF_REV_SC_OR;
            }
            else
            {
                if (op == WFK_OP_INDEX)
                {
                    result = WF_REV_INDEX;
                }
                else
                {
                    if (op >= WFK_OP_ASSIGN && op <= WFK_OP_SHR_ASSIGN)
                    {
                        result = WF_REV_ASSIGN;
                    }
                    else
                    {
                        if (op >= WFK_OP_DEREF && op <= WFK_OP_POST_DEC)
                        {
                            result = WF_REV_UNARY;
                        }
                        else
                        {
                            if (op == WFK_OP_CAST)
                            {
                                result = WF_REV_CAST;
                            }
                            else
                            {
                                if (op == WFK_OP_DOT || op == WFK_OP_ARROW)
                                {
                                    result = WF_REV_MEMBER;
                                }
                                else
                                {
                                    if (op == WFK_OP_CALL)
                                    {
                                        result = WF_REV_CALL;
                                    }
                                    else
                                    {
                                        result = 255u;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

static uint8_t wfk_op_to_tok_kind(uint8_t op)
{
    static const uint8_t tbl[64] = {
        [WFK_OP_ADD] = WF_TOK_PLUS, [WFK_OP_SUB] = WF_TOK_MINUS, [WFK_OP_MUL] = WF_TOK_STAR,
        [WFK_OP_DIV] = WF_TOK_SLASH, [WFK_OP_MOD] = WF_TOK_PERCENT, [WFK_OP_SHL] = WF_TOK_SHL,
        [WFK_OP_SHR] = WF_TOK_SHR, [WFK_OP_BAND] = WF_TOK_AMP, [WFK_OP_BOR] = WF_TOK_BITOR,
        [WFK_OP_BXOR] = WF_TOK_BITXOR, [WFK_OP_EQ] = WF_TOK_EQ, [WFK_OP_NE] = WF_TOK_NE,
        [WFK_OP_LT] = WF_TOK_LT, [WFK_OP_LE] = WF_TOK_LE, [WFK_OP_GT] = WF_TOK_GT, [WFK_OP_GE] = WF_TOK_GE,
        [WFK_OP_LAND] = WF_TOK_LAND, [WFK_OP_LOR] = WF_TOK_LOR, [WFK_OP_INDEX] = WF_TOK_LBRACKET,
        [WFK_OP_ASSIGN] = WF_TOK_ASSIGN, [WFK_OP_ADD_ASSIGN] = WF_TOK_ADD_ASSIGN, [WFK_OP_SUB_ASSIGN] = WF_TOK_SUB_ASSIGN,
        [WFK_OP_MUL_ASSIGN] = WF_TOK_MUL_ASSIGN, [WFK_OP_DIV_ASSIGN] = WF_TOK_DIV_ASSIGN, [WFK_OP_MOD_ASSIGN] = WF_TOK_MOD_ASSIGN,
        [WFK_OP_AND_ASSIGN] = WF_TOK_AND_ASSIGN, [WFK_OP_OR_ASSIGN] = WF_TOK_OR_ASSIGN, [WFK_OP_XOR_ASSIGN] = WF_TOK_XOR_ASSIGN,
        [WFK_OP_SHL_ASSIGN] = WF_TOK_SHL_ASSIGN, [WFK_OP_SHR_ASSIGN] = WF_TOK_SHR_ASSIGN,
        [WFK_OP_DEREF] = WF_TOK_STAR, [WFK_OP_ADDR] = WF_TOK_AMP, [WFK_OP_NEG] = WF_TOK_MINUS,
        [WFK_OP_UPLUS] = WF_TOK_PLUS, [WFK_OP_BNOT] = WF_TOK_BITNOT, [WFK_OP_LNOT] = WF_TOK_LNOT,
        [WFK_OP_PRE_INC] = WF_TOK_INC, [WFK_OP_PRE_DEC] = WF_TOK_DEC, [WFK_OP_POST_INC] = WF_TOK_INC,
        [WFK_OP_POST_DEC] = WF_TOK_DEC, [WFK_OP_CAST] = WF_TOK_LPAREN, [WFK_OP_DOT] = WF_TOK_DOT,
        [WFK_OP_ARROW] = WF_TOK_ARROW, [WFK_OP_CALL] = WF_TOK_LPAREN,
    };
    return op < 64u ? tbl[op] : 0u;
}

typedef struct WfkVerifyReport WfkVerifyReport;
struct WfkVerifyReport
{
    uint32_t qbr_mismatches, t2_mismatches, t2br_mismatches, t4_mismatches, t4br_mismatches, v_mismatches, vbr_mismatches;
    uint32_t c2_mismatches, c2br_mismatches, c2sbr_mismatches, c3_mismatches, c3br_mismatches;
    uint64_t wfr_ev_total, wfr_ev_order_ok, wfr_ev_anchored, wfr_ev_anchored_ok;
    uint64_t wfr_ty_checked, wfr_ty_ok, wfr_form_checked, wfr_form_ok, wfr_memb_checked, wfr_memb_ok;
};

static uint32_t wfk_check_c1_against_ref(WfkState* st, const char* tag)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    uint32_t mm = 0u;
    for (uint32_t fi = 0u; fi < nf; fi += 1u)
    {
        if (st->fn_covered[fi] == 0u) continue;
        const WfkFnRange a = st->fn_ranges_ref[fi], b = st->fn_ranges[fi];
        if (a.rec_count != b.rec_count ||
            memcmp(st->recs_ref + a.rec_start, st->recs + b.rec_start, (size_t)a.rec_count * sizeof(WfkRec)) != 0 ||
            memcmp(st->tree_ref + a.rec_start, st->rec_tree + b.rec_start, (size_t)a.rec_count * sizeof(WfkTree)) != 0)
        {
            if (mm < 5u) fprintf(stderr, "  [%s mismatch] fi=%u ref_n=%u got_n=%u\n", tag, fi, a.rec_count, b.rec_count);
            mm += 1u;
        }
    }
    return mm;
}

static uint32_t wfk_check_c2_against_ref(WfkState* st, const WfkC2Out* c2_ref, const char* tag)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    uint32_t mm = 0u;
    for (uint32_t fi = 0u; fi < nf; fi += 1u)
    {
        if (st->fn_covered[fi] == 0u || st->fn_ranges[fi].rec_count == 0u) continue;
        const WfkFnRange a = st->fn_ranges_ref[fi], b = st->fn_ranges[fi];
        if (a.frame_size != b.frame_size ||
            memcmp(c2_ref + a.rec_start, st->rec_c2_out + b.rec_start, (size_t)a.rec_count * sizeof(WfkC2Out)) != 0)
        {
            if (mm < 5u) fprintf(stderr, "  [%s mismatch] fi=%u ref_fs=%u got_fs=%u\n", tag, fi, a.frame_size, b.frame_size);
            mm += 1u;
        }
    }
    return mm;
}

static uint32_t wfk_check_c3_against_ref(WfkState* st, const WfkC3Meta* c3_ref, const uint64_t* mops_ref, const char* tag)
{
    const uint32_t nf = st->corpus->hdr.n_funcs;
    uint32_t mm = 0u;
    for (uint32_t fi = 0u; fi < nf; fi += 1u)
    {
        if (st->fn_covered[fi] == 0u || st->fn_ranges[fi].rec_count == 0u) continue;
        const WfkFnRange a = st->fn_ranges_ref[fi], b = st->fn_ranges[fi];
        const int mm_meta = memcmp(c3_ref + a.rec_start, st->rec_c3_meta + b.rec_start, (size_t)a.rec_count * sizeof(WfkC3Meta));
        const int mm_mops = (a.mop_count == b.mop_count) ? memcmp(mops_ref + a.mop_start, st->mops + b.mop_start, (size_t)a.mop_count * sizeof(uint64_t)) : 1;
        if (a.mop_count != b.mop_count || mm_meta != 0 || mm_mops != 0)
        {
            if (mm < 5u) fprintf(stderr, "  [%s mismatch] fi=%u ref_mc=%u got_mc=%u meta=%d mops=%d\n", tag, fi, a.mop_count, b.mop_count, mm_meta != 0, mm_mops != 0);
            mm += 1u;
        }
    }
    return mm;
}

static WfkVerifyReport wfk_verify_all(WfkState* st)
{
    WfkVerifyReport rep;
    memset(&rep, 0, sizeof(rep));
    const WfkCorpus* const c = st->corpus;
    const uint32_t nf = c->hdr.n_funcs;

    wfk_pass_b3(st, false);
    wfk_pass_b3b(st);
    wfk_pass_c1_q(st);
    const uint32_t ref_alloc = st->rec_alloc;
    memcpy(st->recs_ref, st->recs, (size_t)ref_alloc * sizeof(WfkRec));
    memcpy(st->tree_ref, st->rec_tree, (size_t)ref_alloc * sizeof(WfkTree));
    memcpy(st->fn_ranges_ref, st->fn_ranges, (size_t)nf * sizeof(WfkFnRange));

    wfk_pass_c1_q_br(st); rep.qbr_mismatches = wfk_check_c1_against_ref(st, "C1-Q-br");
    wfk_pass_c1_t2(st);   rep.t2_mismatches = wfk_check_c1_against_ref(st, "C1-T2");
    wfk_pass_c1_t2_br(st); rep.t2br_mismatches = wfk_check_c1_against_ref(st, "C1-T2-br");
    wfk_pass_c1_t4(st);   rep.t4_mismatches = wfk_check_c1_against_ref(st, "C1-T4");
    wfk_pass_c1_t4_br(st); rep.t4br_mismatches = wfk_check_c1_against_ref(st, "C1-T4-br");
    wfk_pass_c1_v(st);    rep.v_mismatches = wfk_check_c1_against_ref(st, "C1-V-pack");
    wfk_pass_c1_v_br(st); rep.vbr_mismatches = wfk_check_c1_against_ref(st, "C1-V-pack-br");

    // Exact bit-for-bit cross-check of ALL C2 and C3 forms vs scalar reference:
    wfk_pass_c1_q(st);
    wfk_pass_c2_scalar_ref(st);
    wfk_pass_c3_scalar_ref(st);
    WfkC2Out* const c2_ref = (WfkC2Out*)wfk_xaligned_alloc(64u, (size_t)(st->rec_alloc + 16u) * sizeof(WfkC2Out));
    WfkC3Meta* const c3_ref = (WfkC3Meta*)wfk_xaligned_alloc(64u, (size_t)(st->rec_alloc + 16u) * sizeof(WfkC3Meta));
    uint64_t* const mops_ref = (uint64_t*)wfk_xaligned_alloc(64u, (size_t)(st->mop_used + 16u) * sizeof(uint64_t));
    memcpy(c2_ref, st->rec_c2_out, (size_t)st->rec_alloc * sizeof(WfkC2Out));
    memcpy(c3_ref, st->rec_c3_meta, (size_t)st->rec_alloc * sizeof(WfkC3Meta));
    memcpy(mops_ref, st->mops, (size_t)st->mop_used * sizeof(uint64_t));
    memcpy(st->fn_ranges_ref, st->fn_ranges, (size_t)nf * sizeof(WfkFnRange));

    memset(st->rec_c2_out, 0, (size_t)st->rec_alloc * sizeof(WfkC2Out));
    wfk_pass_c2_scalar_br(st); rep.c2sbr_mismatches = wfk_check_c2_against_ref(st, c2_ref, "C2-scalar-br");

    memset(st->rec_c2_out, 0, (size_t)st->rec_alloc * sizeof(WfkC2Out));
    wfk_pass_c2_br(st); rep.c2br_mismatches = wfk_check_c2_against_ref(st, c2_ref, "C2-br");

    memset(st->rec_c2_out, 0, (size_t)st->rec_alloc * sizeof(WfkC2Out));
    memset(st->rec_c3_meta, 0, (size_t)st->rec_alloc * sizeof(WfkC3Meta));
    memset(st->mops, 0, (size_t)st->mop_cap * sizeof(uint64_t));
    wfk_pass_c2(st); rep.c2_mismatches = wfk_check_c2_against_ref(st, c2_ref, "C2-T8");
    wfk_pass_c3_br(st); rep.c3br_mismatches = wfk_check_c3_against_ref(st, c3_ref, mops_ref, "C3-br");

    memset(st->rec_c3_meta, 0, (size_t)st->rec_alloc * sizeof(WfkC3Meta));
    memset(st->mops, 0, (size_t)st->mop_cap * sizeof(uint64_t));
    wfk_pass_c3(st); rep.c3_mismatches = wfk_check_c3_against_ref(st, c3_ref, mops_ref, "C3-T8");

    free(c2_ref); free(c3_ref); free(mops_ref);

    for (uint32_t fi = 0u; fi < nf; fi += 1u)
    {
        if (st->fn_covered[fi] == 0u) continue;
        const WfRecFunc* const fn = &c->funcs[fi];
        if (fn->ev_count == 0u) continue;
        const uint32_t rbase = st->fn_ranges[fi].rec_start, nrec = st->fn_ranges[fi].rec_count;
        const WfkRec* const recs = st->recs + rbase;

        uint32_t cursor = 0u;
        for (uint32_t ei = 0u; ei < fn->ev_count; ei += 1u)
        {
            const WfRecEvent ev = c->events[fn->ev_start + ei];
            rep.wfr_ev_total += 1u;
            const bool anchored = (ev.tok_rel > 0u) && (ev.ev_kind == WF_REV_CALL || ev.ev_kind == WF_REV_MEMBER || ev.ev_kind == WF_REV_INDEX || ev.ev_kind == WF_REV_ASSIGN || ev.ev_kind == WF_REV_BINOP);
            if (anchored) rep.wfr_ev_anchored += 1u;

            uint32_t found = UINT32_MAX;
            const uint32_t lim = anchored ? nrec : ((cursor + 64u < nrec) ? (cursor + 64u) : nrec);
            for (uint32_t r = cursor; r < lim; r += 1u)
            {
                const uint8_t rop = recs[r].op;
                if (ev.ev_kind == WF_REV_BINOP && ev.op_tok == WF_TOK_PLUS && ev.tok_rel == 0u && rop == WFK_OP_INDEX) { found = r; break; }
                if (wfk_op_to_rev(rop) != ev.ev_kind) continue;
                if (ev.ev_kind != WF_REV_CALL && ev.ev_kind != WF_REV_CAST && wfk_op_to_tok_kind(rop) != ev.op_tok) continue;
                if (ev.ev_kind == WF_REV_CALL && recs[r].aux != ev.aux) continue;
                if (anchored && recs[r].tok != ev.tok_rel) continue;
                found = r; break;
            }
            if (found != UINT32_MAX)
            {
                cursor = found + 1u;
                rep.wfr_ev_order_ok += 1u;
                if (anchored) rep.wfr_ev_anchored_ok += 1u;

                const WfkC3Meta m = st->rec_c3_meta[rbase + found];
                if (!(ev.ev_kind == WF_REV_BINOP && ev.op_tok == WF_TOK_PLUS && recs[found].op == WFK_OP_INDEX))
                {
                    rep.wfr_ty_checked += 1u;
                    if (m.out_ty_cls == ev.res_ty_cls) rep.wfr_ty_ok += 1u;
                    if (ev.lhs_form != WF_CFORM_NONE)
                    {
                        rep.wfr_form_checked += 1u;
                        if (m.lhs_form == ev.lhs_form || (m.lhs_form == WF_CFORM_GLOBAL && ev.lhs_form == WF_CFORM_MEM)) rep.wfr_form_ok += 1u;
                    }
                }
                if (ev.ev_kind == WF_REV_MEMBER) { rep.wfr_memb_checked += 1u; if (m.memb_off == ev.aux) rep.wfr_memb_ok += 1u; }
            }
        }
    }
    return rep;
}

// ============================================================================
// 11. Benchmark Wrappers & Main Driver
// ============================================================================

static void wfk_bench_b3(void* p) { wfk_pass_b3((WfkState*)p, false); }
static void wfk_bench_b3_rc(void* p) { wfk_pass_b3((WfkState*)p, true); }
static void wfk_bench_b3b(void* p) { wfk_pass_b3b((WfkState*)p); }
static void wfk_bench_c1_q(void* p) { wfk_pass_c1_q((WfkState*)p); }
static void wfk_bench_c1_q_br(void* p) { wfk_pass_c1_q_br((WfkState*)p); }
static void wfk_bench_c1_t2(void* p) { wfk_pass_c1_t2((WfkState*)p); }
static void wfk_bench_c1_t2_br(void* p) { wfk_pass_c1_t2_br((WfkState*)p); }
static void wfk_bench_c1_t4(void* p) { wfk_pass_c1_t4((WfkState*)p); }
static void wfk_bench_c1_t4_br(void* p) { wfk_pass_c1_t4_br((WfkState*)p); }
static void wfk_bench_c1_v(void* p) { wfk_pass_c1_v((WfkState*)p); }
static void wfk_bench_c1_v_br(void* p) { wfk_pass_c1_v_br((WfkState*)p); }
static void wfk_bench_c1_v_win(void* p) { wfk_pass_c1_v_win_only((WfkState*)p); }
static void wfk_bench_c2(void* p) { wfk_pass_c2((WfkState*)p); }
static void wfk_bench_c2_br(void* p) { wfk_pass_c2_br((WfkState*)p); }
static void wfk_bench_c2_sbr(void* p) { wfk_pass_c2_scalar_br((WfkState*)p); }
static void wfk_bench_c3(void* p) { wfk_pass_c3((WfkState*)p); }
static void wfk_bench_c3_sc(void* p) { wfk_pass_c3_scalar_ref((WfkState*)p); }
static void wfk_bench_c3_br(void* p) { wfk_pass_c3_br((WfkState*)p); }
static void wfk_bench_c23(void* p) { wfk_pass_c23((WfkState*)p); }
static void wfk_bench_c23_br(void* p) { wfk_pass_c23_br((WfkState*)p); }

static void wfk_print_row(const char* name, const WfkPerfResult* r, double denom, const char* u, double btoks)
{
    printf("  %-14s | %6.2f ms | %6.2f cyc/%-3s (%5.2f /tok) | %5.2f ins/%-3s IPC=%4.2f | BM=%6.4f/%-3s | OC=%5.2f/%-3s | L1D=%6.1fK L1I=%5.1fK | run=%5.1f%%\n",
        name, r->wall_ns * 1e-6,
        denom > 0.0 ? (double)r->cycles / denom : 0.0, u,
        btoks > 0.0 ? (double)r->cycles / btoks : 0.0,
        denom > 0.0 ? (double)r->insns / denom : 0.0, u,
        r->cycles > 0u ? (double)r->insns / (double)r->cycles : 0.0,
        denom > 0.0 ? (double)r->bmisses / denom : 0.0, u,
        denom > 0.0 ? (double)r->oc_misses / denom : 0.0, u,
        (double)r->l1d_misses * 1e-3, (double)r->l1i_misses * 1e-3, r->min_run_pct);
}

static void wfk_json_perf(FILE* jf, const char* name, const WfkPerfResult* r, double denom, double btoks, bool comma)
{
    fprintf(jf,
        "    \"%s\": {\"wall_ms\": %.4f, \"cycles\": %llu, \"insns\": %llu, \"branches\": %llu, \"bmisses\": %llu, "
        "\"l1d_loads\": %llu, \"l1d_misses\": %llu, \"l1i_misses\": %llu, \"dtlb_misses\": %llu, "
        "\"oc_misses\": %llu, \"fe_noops\": %llu, \"be_stalls\": %llu, \"ret_ops\": %llu, "
        "\"cyc_per_unit\": %.4f, \"cyc_per_tok\": %.4f, \"bm_per_unit\": %.6f, \"min_run_pct\": %.2f}%s\n",
        name, r->wall_ns * 1e-6,
        (unsigned long long)r->cycles, (unsigned long long)r->insns, (unsigned long long)r->branches, (unsigned long long)r->bmisses,
        (unsigned long long)r->l1d_loads, (unsigned long long)r->l1d_misses, (unsigned long long)r->l1i_misses, (unsigned long long)r->dtlb_misses,
        (unsigned long long)r->oc_misses, (unsigned long long)r->fe_noops, (unsigned long long)r->be_stalls, (unsigned long long)r->ret_ops,
        denom > 0.0 ? (double)r->cycles / denom : 0.0, btoks > 0.0 ? (double)r->cycles / btoks : 0.0,
        denom > 0.0 ? (double)r->bmisses / denom : 0.0, r->min_run_pct, comma ? "," : "");
}

int main(int argc, char** argv)
{
    int result;
    (void)wf_fn_sig_set_params_cold;
    bool do_verify = true, do_bench = true;
    uint32_t reps = 20u;
    const char* json_path = NULL;
    const char* traces[16];
    uint32_t n_traces = 0u;

    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--verify-only") == 0) { do_verify = true; do_bench = false; }
        else if (strcmp(argv[i], "--bench-only") == 0) { do_verify = false; do_bench = true; }
        else if (strcmp(argv[i], "--reps") == 0 && i + 1 < argc) { reps = (uint32_t)atoi(argv[++i]); if (reps == 0u) reps = 1u; }
        else if (strcmp(argv[i], "--json") == 0 && i + 1 < argc) { json_path = argv[++i]; }
        else if (n_traces < 16u) { traces[n_traces++] = argv[i]; }
    }
    if (n_traces == 0u)
    {
        fprintf(stderr, "Usage: %s [--verify-only|--bench-only] [--reps N] [--json out.json] <trace.wfr> [...]\n", argv[0]);
        result = 1;
    }
    else
    {
        wfk_init_b3b_tables();
        wfk_init_c1_tables();
        wfk_init_c1_v_tables();
        wfk_init_c2_tables();
        wfk_init_c3_tables();

        FILE* jf = NULL;
        if (json_path != NULL) { jf = fopen(json_path, "w"); if (jf) fprintf(jf, "{\n  \"pad_bytes\": %u,\n  \"reps\": %u,\n  \"corpora\": [\n", (unsigned)WFK_PAD_BYTES, reps); }

        int exit_code = 0;
        for (uint32_t ti = 0u; ti < n_traces; ti += 1u)
        {
            WfkCorpus corpus; WfkState st;
            if (!wfk_corpus_load(&corpus, traces[ti]) || !wfk_state_init(&st, &corpus)) { exit_code = 1; continue; }
            const double cov_pct = st.total_toks > 0u ? (100.0 * (double)st.covered_toks / (double)st.total_toks) : 0.0;
            printf("\n=== M1 KERNELS [%s] (pad=%u B, reps=%u) ===\n", traces[ti], (unsigned)WFK_PAD_BYTES, reps);
            printf("  corpus: units=%u funcs=%u/%u toks=%llu/%llu (coverage=%.2f%%) wfr_events=%u\n",
                corpus.hdr.n_units, st.covered_funcs, corpus.hdr.n_funcs, (unsigned long long)st.covered_toks, (unsigned long long)st.total_toks, cov_pct, corpus.hdr.n_events);

            WfkVerifyReport vr;
            memset(&vr, 0, sizeof(vr));
            double v_occ_pct = 0.0, v_nsv_pct = 0.0, rec_share_pct = 0.0;
            if (do_verify)
            {
                vr = wfk_verify_all(&st);
                const double ord_pct = vr.wfr_ev_total > 0u ? (100.0 * (double)vr.wfr_ev_order_ok / (double)vr.wfr_ev_total) : 100.0;
                const double anc_pct = vr.wfr_ev_anchored > 0u ? (100.0 * (double)vr.wfr_ev_anchored_ok / (double)vr.wfr_ev_anchored) : 100.0;
                const double ty_pct = vr.wfr_ty_checked > 0u ? (100.0 * (double)vr.wfr_ty_ok / (double)vr.wfr_ty_checked) : 100.0;
                const double fm_pct = vr.wfr_form_checked > 0u ? (100.0 * (double)vr.wfr_form_ok / (double)vr.wfr_form_checked) : 100.0;
                const double mo_pct = vr.wfr_memb_checked > 0u ? (100.0 * (double)vr.wfr_memb_ok / (double)vr.wfr_memb_checked) : 100.0;
                v_nsv_pct = (wfk_c1_v_nsv_toks + wfk_c1_v_fb_toks) > 0u ? (100.0 * (double)wfk_c1_v_nsv_toks / (double)(wfk_c1_v_nsv_toks + wfk_c1_v_fb_toks)) : 0.0;
                v_occ_pct = wfk_c1_v_pack_windows > 0u ? (100.0 * (double)wfk_c1_v_pack_toks / (double)(wfk_c1_v_pack_windows * 64u)) : 0.0;
                rec_share_pct = st.rec_used > 0u ? (100.0 * (double)vr.wfr_ev_total / (double)st.rec_used) : 0.0;
                const uint32_t tot_mm = vr.qbr_mismatches + vr.t2_mismatches + vr.t2br_mismatches + vr.t4_mismatches +
                    vr.t4br_mismatches + vr.v_mismatches + vr.vbr_mismatches + vr.c2_mismatches + vr.c2br_mismatches +
                    vr.c2sbr_mismatches + vr.c3_mismatches + vr.c3br_mismatches;
                printf("  verify: mismatches=%u (Q-br=%u T2=%u T2-br=%u T4=%u T4-br=%u V=%u V-br=%u | C2=%u C2-br=%u C2-sbr=%u C3=%u C3-br=%u)\n",
                    tot_mm, vr.qbr_mismatches, vr.t2_mismatches, vr.t2br_mismatches, vr.t4_mismatches, vr.t4br_mismatches,
                    vr.v_mismatches, vr.vbr_mismatches, vr.c2_mismatches, vr.c2br_mismatches, vr.c2sbr_mismatches, vr.c3_mismatches, vr.c3br_mismatches);
                printf("  pack_v: windows=%llu packed_toks=%llu (occupancy=%.1f%%, pure_tok_share=%.1f%%)\n",
                    (unsigned long long)wfk_c1_v_pack_windows, (unsigned long long)wfk_c1_v_pack_toks, v_occ_pct, v_nsv_pct);
                printf("  oracle: recs=%u (%.2f/tok) mops=%u | recorded_share=%llu/%u (%.2f%%) | anchored=%llu/%llu (%.2f%%) all=%llu/%llu (%.2f%%)\n",
                    st.rec_used, st.covered_toks > 0u ? (double)st.rec_used / (double)st.covered_toks : 0.0, st.mop_used,
                    (unsigned long long)vr.wfr_ev_total, st.rec_used, rec_share_pct,
                    (unsigned long long)vr.wfr_ev_anchored_ok, (unsigned long long)vr.wfr_ev_anchored, anc_pct,
                    (unsigned long long)vr.wfr_ev_order_ok, (unsigned long long)vr.wfr_ev_total, ord_pct);
                printf("          types=%llu/%llu (%.2f%%) forms=%llu/%llu (%.2f%%) memb_off=%llu/%llu (%.2f%%)\n",
                    (unsigned long long)vr.wfr_ty_ok, (unsigned long long)vr.wfr_ty_checked, ty_pct,
                    (unsigned long long)vr.wfr_form_ok, (unsigned long long)vr.wfr_form_checked, fm_pct,
                    (unsigned long long)vr.wfr_memb_ok, (unsigned long long)vr.wfr_memb_checked, mo_pct);
                if (tot_mm > 0u) exit_code = 1;
            }
            else { wfk_pass_b3(&st, false); wfk_pass_b3b(&st); wfk_pass_c1_q(&st); wfk_pass_c2(&st); wfk_pass_c3(&st); }

            if (do_bench)
            {
                const double btoks = (double)st.covered_toks, nrecs = (double)st.rec_used;
                uint32_t er = reps;
                if (st.covered_toks > 2500000u && er > 5u) er = 5u;
                else if (st.covered_toks > 1000000u && er > 10u) er = 10u;

                const WfkPerfResult r_b3 = wfk_measure_kernel(wfk_bench_b3, &st, er);
                const WfkPerfResult r_b3_rc = wfk_measure_kernel(wfk_bench_b3_rc, &st, er);
                wfk_pass_b3(&st, false);
                const WfkPerfResult r_b3b = wfk_measure_kernel(wfk_bench_b3b, &st, er);
                const WfkPerfResult r_c1_q = wfk_measure_kernel(wfk_bench_c1_q, &st, er);
                const WfkPerfResult r_c1_q_br = wfk_measure_kernel(wfk_bench_c1_q_br, &st, er);
                const WfkPerfResult r_c1_t2 = wfk_measure_kernel(wfk_bench_c1_t2, &st, er);
                const WfkPerfResult r_c1_t2_br = wfk_measure_kernel(wfk_bench_c1_t2_br, &st, er);
                const WfkPerfResult r_c1_t4 = wfk_measure_kernel(wfk_bench_c1_t4, &st, er);
                const WfkPerfResult r_c1_t4_br = wfk_measure_kernel(wfk_bench_c1_t4_br, &st, er);
                const WfkPerfResult r_c1_v = wfk_measure_kernel(wfk_bench_c1_v, &st, er);
                const WfkPerfResult r_c1_v_br = wfk_measure_kernel(wfk_bench_c1_v_br, &st, er);
                const WfkPerfResult r_c1_v_win = wfk_measure_kernel(wfk_bench_c1_v_win, &st, er);
                const double ptoks = (double)(wfk_c1_v_pack_toks > 0u ? wfk_c1_v_pack_toks : 1u);
                wfk_pass_c1_q(&st);
                const WfkPerfResult r_c2 = wfk_measure_kernel(wfk_bench_c2, &st, er);
                const WfkPerfResult r_c2_br = wfk_measure_kernel(wfk_bench_c2_br, &st, er);
                const WfkPerfResult r_c2_sbr = wfk_measure_kernel(wfk_bench_c2_sbr, &st, er);
                const WfkPerfResult r_c3 = wfk_measure_kernel(wfk_bench_c3, &st, er);
                const WfkPerfResult r_c3_sc = wfk_measure_kernel(wfk_bench_c3_sc, &st, er);
                const WfkPerfResult r_c3_br = wfk_measure_kernel(wfk_bench_c3_br, &st, er);
                const WfkPerfResult r_c23 = wfk_measure_kernel(wfk_bench_c23, &st, er);
                const WfkPerfResult r_c23_br = wfk_measure_kernel(wfk_bench_c23_br, &st, er);

                wfk_print_row("B3", &r_b3, btoks, "tok", btoks);
                wfk_print_row("B3-refcount", &r_b3_rc, btoks, "tok", btoks);
                wfk_print_row("B3b (AVX512)", &r_b3b, btoks, "tok", btoks);
                wfk_print_row("C1-Q (bf)", &r_c1_q, btoks, "tok", btoks);
                wfk_print_row("C1-Q-br", &r_c1_q_br, btoks, "tok", btoks);
                wfk_print_row("C1-T2 (bf)", &r_c1_t2, btoks, "tok", btoks);
                wfk_print_row("C1-T2-br", &r_c1_t2_br, btoks, "tok", btoks);
                wfk_print_row("C1-T4 (bf)", &r_c1_t4, btoks, "tok", btoks);
                wfk_print_row("C1-T4-br", &r_c1_t4_br, btoks, "tok", btoks);
                wfk_print_row("C1-V-pack(bf)", &r_c1_v, btoks, "tok", btoks);
                wfk_print_row("C1-V-pack-br", &r_c1_v_br, btoks, "tok", btoks);
                wfk_print_row("C1-V-win(pk)", &r_c1_v_win, ptoks, "ptk", btoks);
                wfk_print_row("C2 (bf)", &r_c2, nrecs, "rec", btoks);
                wfk_print_row("C2-br (SIMD)", &r_c2_br, nrecs, "rec", btoks);
                wfk_print_row("C2-scalar-br", &r_c2_sbr, nrecs, "rec", btoks);
                wfk_print_row("C3-T8 (bf)", &r_c3, nrecs, "rec", btoks);
                wfk_print_row("C3-scalar(bf)", &r_c3_sc, nrecs, "rec", btoks);
                wfk_print_row("C3-br (sc)", &r_c3_br, nrecs, "rec", btoks);
                wfk_print_row("C2+C3 (bf)", &r_c23, nrecs, "rec", btoks);
                wfk_print_row("C2+C3 (br)", &r_c23_br, nrecs, "rec", btoks);

                const WfkPerfResult* c1_all[8] = { &r_c1_q, &r_c1_q_br, &r_c1_t2, &r_c1_t2_br, &r_c1_t4, &r_c1_t4_br, &r_c1_v, &r_c1_v_br };
                const char* c1_nm[8] = { "C1-Q", "C1-Q-br", "C1-T2", "C1-T2-br", "C1-T4", "C1-T4-br", "C1-V-pack", "C1-V-pack-br" };
                const WfkPerfResult* best = c1_all[0]; const char* bname = c1_nm[0];
                for (uint32_t k = 1u; k < 8u; k += 1u) if (c1_all[k]->cycles < best->cycles) { best = c1_all[k]; bname = c1_nm[k]; }
                const WfkPerfResult* best_c23 = (r_c23_br.cycles < r_c23.cycles) ? &r_c23_br : &r_c23;
                const char* b23name = (r_c23_br.cycles < r_c23.cycles) ? "C2+C3(br)" : "C2+C3(bf)";
                const uint64_t sum = r_b3.cycles + r_b3b.cycles + best->cycles + best_c23->cycles;
                const double sum_pt = btoks > 0.0 ? (double)sum / btoks : 0.0;
                const double uncov_toks = (double)(st.total_toks - st.covered_toks);
                const double est_cov_m = 1.25 * (double)sum * 1e-6;
                const double est_uncov_m = 49.2 * uncov_toks * 1e-6;
                const double est_whole_m = est_cov_m + est_uncov_m;
                printf("  >> SUMMARY (best C1=%s, best C2+C3=%s): C1=%.2f cyc/tok (BM=%.4f) | C2+C3=%.2f cyc/rec (%.2f /tok) | SUM=%.2f cyc/tok\n",
                    bname, b23name, btoks > 0.0 ? (double)best->cycles / btoks : 0.0, btoks > 0.0 ? (double)best->bmisses / btoks : 0.0,
                    nrecs > 0.0 ? (double)best_c23->cycles / nrecs : 0.0, btoks > 0.0 ? (double)best_c23->cycles / btoks : 0.0, sum_pt);
                printf("  >> WHOLE-INPUT ESTIMATE (#4961): 1.25*covered=%.2f M + uncovered(%.0f*49.2)=%.2f M => %.2f M cyc (%.2f cyc/all-tok)\n",
                    est_cov_m, uncov_toks, est_uncov_m, est_whole_m, st.total_toks > 0u ? (est_whole_m * 1e6 / (double)st.total_toks) : 0.0);

                if (jf)
                {
                    fprintf(jf,
                        "  {\n    \"trace\": \"%s\", \"covered_funcs\": %u, \"total_funcs\": %u, \"covered_toks\": %llu, \"total_toks\": %llu, "
                        "\"coverage_pct\": %.2f, \"recs\": %u, \"mops\": %u, \"recorded_events\": %llu, \"recorded_share_pct\": %.2f, "
                        "\"pack_v_windows\": %llu, \"pack_v_toks\": %llu, \"pack_v_occ_pct\": %.2f, \"pack_v_share_pct\": %.2f, "
                        "\"best_c1\": \"%s\", \"best_c23\": \"%s\", \"total_cyc_per_tok\": %.4f, "
                        "\"est_cov_m\": %.4f, \"est_uncov_m\": %.4f, \"est_whole_m\": %.4f,\n",
                        traces[ti], st.covered_funcs, corpus.hdr.n_funcs, (unsigned long long)st.covered_toks, (unsigned long long)st.total_toks,
                        cov_pct, st.rec_used, st.mop_used, (unsigned long long)vr.wfr_ev_total, rec_share_pct,
                        (unsigned long long)wfk_c1_v_pack_windows, (unsigned long long)wfk_c1_v_pack_toks, v_occ_pct, v_nsv_pct,
                        bname, b23name, sum_pt, est_cov_m, est_uncov_m, est_whole_m);
                    wfk_json_perf(jf, "b3", &r_b3, btoks, btoks, true);
                    wfk_json_perf(jf, "b3_refcount", &r_b3_rc, btoks, btoks, true);
                    wfk_json_perf(jf, "b3b", &r_b3b, btoks, btoks, true);
                    wfk_json_perf(jf, "c1_q", &r_c1_q, btoks, btoks, true);
                    wfk_json_perf(jf, "c1_q_br", &r_c1_q_br, btoks, btoks, true);
                    wfk_json_perf(jf, "c1_t2", &r_c1_t2, btoks, btoks, true);
                    wfk_json_perf(jf, "c1_t2_br", &r_c1_t2_br, btoks, btoks, true);
                    wfk_json_perf(jf, "c1_t4", &r_c1_t4, btoks, btoks, true);
                    wfk_json_perf(jf, "c1_t4_br", &r_c1_t4_br, btoks, btoks, true);
                    wfk_json_perf(jf, "c1_v_pack", &r_c1_v, btoks, btoks, true);
                    wfk_json_perf(jf, "c1_v_pack_br", &r_c1_v_br, btoks, btoks, true);
                    wfk_json_perf(jf, "c1_v_win", &r_c1_v_win, ptoks, btoks, true);
                    wfk_json_perf(jf, "c2", &r_c2, nrecs, btoks, true);
                    wfk_json_perf(jf, "c2_br", &r_c2_br, nrecs, btoks, true);
                    wfk_json_perf(jf, "c2_sbr", &r_c2_sbr, nrecs, btoks, true);
                    wfk_json_perf(jf, "c3", &r_c3, nrecs, btoks, true);
                    wfk_json_perf(jf, "c3_sc", &r_c3_sc, nrecs, btoks, true);
                    wfk_json_perf(jf, "c3_br", &r_c3_br, nrecs, btoks, true);
                    wfk_json_perf(jf, "c23", &r_c23, nrecs, btoks, true);
                    wfk_json_perf(jf, "c23_br", &r_c23_br, nrecs, btoks, false);
                    fprintf(jf, "  }%s\n", (ti + 1u < n_traces) ? "," : "");
                }
            }
            wfk_state_free(&st);
            wfk_corpus_free(&corpus);
        }
        if (jf) { fprintf(jf, "  ]\n}\n"); fclose(jf); }
        result = exit_code;
    }
    return result;
}
