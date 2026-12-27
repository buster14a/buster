// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Pin tool of src/buster/tools/dev/memtrace.c (#5687): every user-mode load and store of one compile, by engine stage
// and 64-byte line. Pin's instrumentation API is C++, so this file is; the harness that builds it, runs it and reads
// its output is C. It is built against an Intel Pin kit outside the repository (the harness's --pin), never vendored.
//
// Stages: the stage-marked driver (tools/dev/memtrace_cc.c) calls wf_perf_switch_cold(eng, stage) at every switch;
// clang drops the constant engine argument there, so the new stage is the first argument register's value (on_stage_done
// checks it). Caches: a modelled Zen 5 hierarchy (L1D 48 KiB 12 ways, L2 1 MiB 16 ways, L3 32 MiB 16 ways), LRU, no
// prefetcher;
// each level sees the misses of the level above it. Its fills are an upper bound on demand fills, not hardware counts.
//
// Output (prefix from -o):
//   PREFIX.lines     binary: WfMemtraceLine records (tools/dev/memtrace.h), one per (line, stage) touched
//   PREFIX.pages     text: first touch of each page (page stage is_write)
//   PREFIX.stages    text: per-stage instruction and access totals, size histograms, line splits
//   PREFIX.rtns      text: per-routine, per-stage, per-address-class totals
//   PREFIX.kinds     text: calls, returns, pushes and pops by stage; PREFIX.rtnkinds: the same by routine
//   PREFIX.sys       text: system calls (stage nr args ret)
//   PREFIX.maps / PREFIX.smaps  copies of /proc/self/maps and smaps at exit
//   PREFIX.slots     text: name address value, the 8 bytes at each address the -slots file names, read at exit
//   PREFIX.manifest  text: each file above with its size in bytes, then "end COUNT"; written last, and only when
//                    every open, write and close above succeeded, so the harness can refuse a partial trace
#include "pin.H"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "memtrace.h"

#define BUSTER_WF_MEMTRACE_MAX_ROUTINES 16384u
#define BUSTER_WF_MEMTRACE_MAX_OUTPUTS 16u

typedef WfMemtraceLine Rec;

struct PageRec
{
    UINT64 page; // page number + 1
    UINT32 stage;
    UINT32 is_write;
};

struct RtnStat
{
    UINT64 ins;
    UINT64 nload;
    UINT64 bload;
    UINT64 nstore;
    UINT64 bstore;
};

struct StageStat
{
    UINT64 ins;
    UINT64 nload;
    UINT64 bload;
    UINT64 nstore;
    UINT64 bstore;
    UINT64 split_load;
    UINT64 split_store;
    UINT64 masked_ops;
    UINT64 masked_full_bytes;
    UINT64 masked_live_bytes;
    UINT64 size_hist[2][8]; // 1,2,4,8,16,32,64,other
};

static KNOB<std::string> knob_out(KNOB_MODE_WRITEONCE, "pintool", "o", "wf_memtrace", "output prefix");
static KNOB<ADDRINT> knob_srcslot(KNOB_MODE_WRITEONCE, "pintool", "srcslot", "0", "address of the engine's source-arena pointer");
static KNOB<ADDRINT> knob_srccap(KNOB_MODE_WRITEONCE, "pintool", "srccap", "0", "address of the engine's source-arena capacity");
static KNOB<ADDRINT> knob_stagevar(KNOB_MODE_WRITEONCE, "pintool", "stagevar", "0", "address of the driver's pointer to the engine's current stage");
static KNOB<std::string> knob_slots(KNOB_MODE_WRITEONCE, "pintool", "slots", "", "file of 'name hexaddr' lines read at exit");

static UINT32 g_stage = BUSTER_WF_MEMTRACE_STAGE_START;
static UINT32 g_stage_marked = BUSTER_WF_MEMTRACE_STAGE_START; // the last mark as read, before the range check
static UINT64 g_transitions;
static UINT64 g_mismatches;
static Rec* g_tab;
static UINT64 g_cap = UINT64_C(1) << 24;
static UINT64 g_used;
static PageRec* g_pages;
static UINT64 g_page_cap = UINT64_C(1) << 20;
static UINT64 g_page_used;
static StageStat g_st[BUSTER_WF_MEMTRACE_STAGES];
static UINT64 g_kind[BUSTER_WF_MEMTRACE_STAGES][BUSTER_WF_MEMTRACE_KINDS]; // instructions whose memory operand is the stack by definition: call, indirect call, ret, push, pop
static UINT64 (*g_rtn_kind)[BUSTER_WF_MEMTRACE_KINDS];  // the same by routine, all stages
static RtnStat (*g_rtn)[BUSTER_WF_MEMTRACE_STAGES][BUSTER_WF_MEMTRACE_CLASSES];
static ADDRINT g_stack_lo, g_stack_hi, g_ro_lo, g_ro_hi, g_img_hi, g_src_lo, g_src_hi;
static char* g_rtn_name[BUSTER_WF_MEMTRACE_MAX_ROUTINES];
static ADDRINT g_rtn_addr[BUSTER_WF_MEMTRACE_MAX_ROUTINES];
static UINT32 g_rtn_count = 1u; // 0 = unknown
static FILE* g_sys;
static ADDRINT g_sys_nr;
static ADDRINT g_sys_arg[6];

// A level of the modelled hierarchy: LRU sets; a level sees only the misses of the level above it.
struct Cache
{
    UINT64* tag;
    UINT64* stamp;
    UINT32 sets;
    UINT32 ways;
};
static Cache g_l1, g_l2, g_l3;
static UINT64 g_clock;

static void cache_init(Cache* c, UINT32 sets, UINT32 ways)
{
    c->sets = sets;
    c->ways = ways;
    c->tag = (UINT64*)calloc((size_t)sets * ways, sizeof(UINT64));
    c->stamp = (UINT64*)calloc((size_t)sets * ways, sizeof(UINT64));
}

// true on a hit; on a miss the line replaces the set's least recently used way.
static inline bool cache_access(Cache* c, UINT64 line)
{
    const UINT64 base = (line & (c->sets - 1u)) * c->ways;
    const UINT64 tag = line + 1u;
    UINT32 victim = 0u;
    UINT64 oldest = ~UINT64_C(0);
    bool hit = false;
    g_clock += 1u;
    for (UINT32 w = 0u; w < c->ways; w += 1u)
    {
        if (c->tag[base + w] == tag)
        {
            c->stamp[base + w] = g_clock;
            hit = true;
            break;
        }
        if (c->stamp[base + w] < oldest)
        {
            oldest = c->stamp[base + w];
            victim = w;
        }
    }
    if (!hit)
    {
        c->tag[base + victim] = tag;
        c->stamp[base + victim] = g_clock;
    }
    return hit;
}

static inline UINT64 mix(UINT64 x)
{
    x ^= x >> 33;
    x *= UINT64_C(0xff51afd7ed558ccd);
    x ^= x >> 33;
    return x;
}

static inline void page_note(UINT64 line, bool write)
{
    const UINT64 page = (line >> 6) + 1u;
    UINT64 h = mix(page) & (g_page_cap - 1u);
    while (g_pages[h].page != 0u && g_pages[h].page != page)
    {
        h = (h + 1u) & (g_page_cap - 1u);
    }
    if (g_pages[h].page == 0u)
    {
        g_pages[h].page = page;
        g_pages[h].stage = g_stage;
        g_pages[h].is_write = write ? 1u : 0u;
        g_page_used += 1u;
        if (g_page_used * 2u > g_page_cap)
        {
            fprintf(stderr, "wf_memtrace: page table full\n");
            PIN_ExitProcess(3);
        }
    }
}

static inline Rec* rec_get(UINT64 line, bool write)
{
    const UINT64 key = (line << 4) | g_stage;
    UINT64 h = mix(key) & (g_cap - 1u);
    while (g_tab[h].key != 0u && g_tab[h].key != key)
    {
        h = (h + 1u) & (g_cap - 1u);
    }
    if (g_tab[h].key == 0u)
    {
        g_tab[h].key = key;
        g_used += 1u;
        if (g_used * 2u > g_cap)
        {
            fprintf(stderr, "wf_memtrace: line table full\n");
            PIN_ExitProcess(3);
        }
        page_note(line, write);
    }
    return &g_tab[h];
}

static inline UINT32 class_of(UINT64 a)
{
    UINT32 c = 0u;
    if (a >= g_stack_lo && a < g_stack_hi)
    {
        c = 1u;
    }
    else if (a < g_img_hi)
    {
        c = (a >= g_ro_lo && a < g_ro_hi) ? 2u : 3u;
    }
    else if (a >= g_src_lo && a < g_src_hi)
    {
        c = 4u;
    }
    return c;
}

static inline void touch(UINT64 ea, UINT64 size, bool write, UINT32 rtn, bool count_op)
{
    UINT64 a = ea;
    const UINT64 end = ea + size;
    bool first = count_op;
    StageStat* const st = &g_st[g_stage];
    RtnStat* const rs = &g_rtn[rtn][g_stage][class_of(ea)];
    if (write)
    {
        st->bstore += size;
        rs->bstore += size;
        if (count_op)
        {
            st->nstore += 1u;
            rs->nstore += 1u;
            if ((ea >> 6) != ((end - 1u) >> 6))
            {
                st->split_store += 1u;
            }
        }
    }
    else
    {
        st->bload += size;
        rs->bload += size;
        if (count_op)
        {
            st->nload += 1u;
            rs->nload += 1u;
            if ((ea >> 6) != ((end - 1u) >> 6))
            {
                st->split_load += 1u;
            }
        }
    }
    while (a < end)
    {
        const UINT64 line = a >> 6;
        const UINT64 lend = (line + 1u) << 6;
        const UINT64 n = (end < lend ? end : lend) - a;
        const UINT64 mask = (n == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << n) - 1u)) << (a & 63u);
        Rec* const r = rec_get(line, write);
        if (!cache_access(&g_l1, line))
        {
            r->l1_fills += 1u;
            if (!cache_access(&g_l2, line))
            {
                r->l2_fills += 1u;
                if (!cache_access(&g_l3, line))
                {
                    r->l3_fills += 1u;
                }
            }
        }
        if (write)
        {
            r->store_bytes += n;
            r->write_mask |= mask;
            r->stores += first ? 1u : 0u;
        }
        else
        {
            r->load_bytes += n;
            r->read_mask |= mask;
            r->loads += first ? 1u : 0u;
        }
        first = false;
        a += n;
    }
}

static inline UINT32 size_bin(UINT32 size)
{
    UINT32 r = 7u;
    switch (size)
    {
        case 1: r = 0u; break;
        case 2: r = 1u; break;
        case 4: r = 2u; break;
        case 8: r = 3u; break;
        case 16: r = 4u; break;
        case 32: r = 5u; break;
        case 64: r = 6u; break;
        default: break;
    }
    return r;
}

static VOID PIN_FAST_ANALYSIS_CALL on_load(ADDRINT ea, UINT32 size, UINT32 rtn)
{
    g_st[g_stage].size_hist[0][size_bin(size)] += 1u;
    touch(ea, size, false, rtn, true);
}

static VOID PIN_FAST_ANALYSIS_CALL on_kind(UINT32 kind, UINT32 rtn)
{
    g_kind[g_stage][kind] += 1u;
    g_rtn_kind[rtn][kind] += 1u;
}

static VOID PIN_FAST_ANALYSIS_CALL on_store(ADDRINT ea, UINT32 size, UINT32 rtn)
{
    g_st[g_stage].size_hist[1][size_bin(size)] += 1u;
    touch(ea, size, true, rtn, true);
}

// Masked and scattered operands: live elements only, contiguous runs joined.
static VOID on_multi(IMULTI_ELEMENT_OPERAND* op, UINT32 rtn, UINT32 is_write, UINT32 is_read)
{
    if (op->IsMemory())
    {
        const UINT32 n = op->NumOfElements();
        UINT64 run_start = 0u;
        UINT64 run_end = 0u;
        UINT64 live = 0u;
        UINT64 full = 0u;
        bool counted_r = false;
        bool counted_w = false;
        for (UINT32 i = 0u; i <= n; i += 1u)
        {
            bool on = false;
            UINT64 a = 0u;
            UINT64 sz = 0u;
            if (i < n)
            {
                sz = op->ElementSize(i);
                full += sz;
                on = op->ElementMaskValue(i) != 0u;
                a = op->ElementAddress(i);
            }
            if (on && run_end != run_start && a == run_end)
            {
                run_end += sz;
            }
            else
            {
                if (run_end != run_start)
                {
                    if (is_read != 0u)
                    {
                        touch(run_start, run_end - run_start, false, rtn, !counted_r);
                        counted_r = true;
                    }
                    if (is_write != 0u)
                    {
                        touch(run_start, run_end - run_start, true, rtn, !counted_w);
                        counted_w = true;
                    }
                    live += run_end - run_start;
                }
                run_start = a;
                run_end = on ? a + sz : a;
            }
        }
        StageStat* const st = &g_st[g_stage];
        st->masked_ops += 1u;
        st->masked_full_bytes += full;
        st->masked_live_bytes += live;
        const UINT32 bin = size_bin((UINT32)full);
        if (is_read != 0u)
        {
            st->size_hist[0][bin] += 1u;
            if (!counted_r)
            {
                st->nload += 1u;
                g_rtn[rtn][g_stage][0].nload += 1u;
            }
        }
        if (is_write != 0u)
        {
            st->size_hist[1][bin] += 1u;
            if (!counted_w)
            {
                st->nstore += 1u;
                g_rtn[rtn][g_stage][0].nstore += 1u;
            }
        }
    }
}

static VOID PIN_FAST_ANALYSIS_CALL on_bbl(UINT32 n, UINT32 rtn)
{
    g_st[g_stage].ins += n;
    g_rtn[rtn][g_stage][0].ins += n;
}

static VOID on_stage(ADDRINT argument)
{
    const UINT32 new_stage = (UINT32)argument; // a 32-bit argument: the register's upper half is undefined
    g_stage_marked = new_stage;
    if (new_stage < BUSTER_WF_MEMTRACE_STAGE_START)
    {
        g_stage = new_stage;
    }
    if (g_src_lo == 0u && knob_srcslot.Value() != 0u)
    {
        // The engine maps its source arena once, before its first stage; its capacity is the engine's own field.
        UINT64 v = 0u;
        UINT64 cap = 0u;
        if (PIN_SafeCopy(&v, (const VOID*)knob_srcslot.Value(), 8u) == 8u && v != 0u && PIN_SafeCopy(&cap, (const VOID*)knob_srccap.Value(), 8u) == 8u)
        {
            g_src_lo = v;
            g_src_hi = v + cap;
        }
    }
    g_transitions += 1u;
}

// A mark is read from the first argument register, which holds the stage only while clang drops the engine argument
// (every caller passes the one static engine). The stage the engine then stored must be the same; the harness fails
// the trace on any mismatch.
static VOID on_stage_done()
{
    if (knob_stagevar.Value() != 0u)
    {
        ADDRINT field = 0u;
        UINT32 stored = 0u;
        if (PIN_SafeCopy(&field, (const VOID*)knob_stagevar.Value(), 8u) != 8u || PIN_SafeCopy(&stored, (const VOID*)field, 4u) != 4u || stored != g_stage_marked)
        {
            g_mismatches += 1u;
        }
    }
}

static UINT32 rtn_index(ADDRINT addr)
{
    UINT32 result = 0u;
    PIN_LockClient();
    const RTN rtn = RTN_FindByAddress(addr);
    if (RTN_Valid(rtn))
    {
        const ADDRINT ra = RTN_Address(rtn);
        for (UINT32 i = 1u; i < g_rtn_count; i += 1u)
        {
            if (g_rtn_addr[i] == ra)
            {
                result = i;
                break;
            }
        }
        if (result == 0u && g_rtn_count < BUSTER_WF_MEMTRACE_MAX_ROUTINES)
        {
            result = g_rtn_count++;
            g_rtn_addr[result] = ra;
            g_rtn_name[result] = strdup(RTN_Name(rtn).c_str());
        }
    }
    PIN_UnlockClient();
    return result;
}

static VOID on_trace(TRACE trace, VOID* v)
{
    (void)v;
    for (BBL bbl = TRACE_BblHead(trace); BBL_Valid(bbl); bbl = BBL_Next(bbl))
    {
        const UINT32 rtn = rtn_index(BBL_Address(bbl));
        BBL_InsertCall(bbl, IPOINT_BEFORE, (AFUNPTR)on_bbl, IARG_FAST_ANALYSIS_CALL, IARG_UINT32, BBL_NumIns(bbl), IARG_UINT32, rtn, IARG_END);
        for (INS ins = BBL_InsHead(bbl); INS_Valid(ins); ins = INS_Next(ins))
        {
            const UINT32 nops = INS_MemoryOperandCount(ins);
            {
                const OPCODE opc = INS_Opcode(ins);
                UINT32 kind = BUSTER_WF_MEMTRACE_KINDS;
                if (INS_IsCall(ins))
                {
                    kind = INS_IsDirectControlFlow(ins) ? 0u : 1u;
                }
                else if (INS_IsRet(ins))
                {
                    kind = 2u;
                }
                else if (opc == XED_ICLASS_PUSH)
                {
                    kind = 3u;
                }
                else if (opc == XED_ICLASS_POP)
                {
                    kind = 4u;
                }
                if (kind != BUSTER_WF_MEMTRACE_KINDS)
                {
                    INS_InsertPredicatedCall(ins, IPOINT_BEFORE, (AFUNPTR)on_kind, IARG_FAST_ANALYSIS_CALL, IARG_UINT32, kind, IARG_UINT32, rtn, IARG_END);
                }
            }
            if (nops != 0u)
            {
                const bool multi = INS_IsValidForIarg(ins, IARG_MULTI_ELEMENT_OPERAND);
                bool done_multi = false;
                if (multi)
                {
                    // Find the memory operand among the instruction's operands.
                    for (UINT32 o = 0u; o < INS_OperandCount(ins); o += 1u)
                    {
                        if (INS_OperandIsMemory(ins, o))
                        {
                            INS_InsertCall(ins, IPOINT_BEFORE, (AFUNPTR)on_multi, IARG_MULTI_ELEMENT_OPERAND, o, IARG_UINT32, rtn,
                                           IARG_UINT32, INS_OperandWritten(ins, o) ? 1u : 0u, IARG_UINT32, INS_OperandRead(ins, o) ? 1u : 0u, IARG_END);
                            done_multi = true;
                        }
                    }
                }
                if (!done_multi)
                {
                    for (UINT32 m = 0u; m < nops; m += 1u)
                    {
                        if (INS_MemoryOperandIsRead(ins, m))
                        {
                            INS_InsertPredicatedCall(ins, IPOINT_BEFORE, (AFUNPTR)on_load, IARG_FAST_ANALYSIS_CALL, IARG_MEMORYOP_EA, m, IARG_MEMORYOP_SIZE, m,
                                                     IARG_UINT32, rtn, IARG_END);
                        }
                        if (INS_MemoryOperandIsWritten(ins, m))
                        {
                            INS_InsertPredicatedCall(ins, IPOINT_BEFORE, (AFUNPTR)on_store, IARG_FAST_ANALYSIS_CALL, IARG_MEMORYOP_EA, m, IARG_MEMORYOP_SIZE, m,
                                                     IARG_UINT32, rtn, IARG_END);
                        }
                    }
                }
            }
        }
    }
}

static VOID on_image(IMG img, VOID* v)
{
    (void)v;
    if (IMG_IsMainExecutable(img))
    {
        g_img_hi = IMG_HighAddress(img) + 1u;
        for (SEC sec = IMG_SecHead(img); SEC_Valid(sec); sec = SEC_Next(sec))
        {
            if (SEC_Name(sec) == ".rodata")
            {
                g_ro_lo = SEC_Address(sec);
                g_ro_hi = SEC_Address(sec) + SEC_Size(sec);
            }
        }
    }
    const RTN rtn = RTN_FindByName(img, "wf_perf_switch_cold");
    if (RTN_Valid(rtn))
    {
        RTN_Open(rtn);
        RTN_InsertCall(rtn, IPOINT_BEFORE, (AFUNPTR)on_stage, IARG_REG_VALUE, REG_RDI, IARG_END);
        RTN_InsertCall(rtn, IPOINT_AFTER, (AFUNPTR)on_stage_done, IARG_END);
        RTN_Close(rtn);
    }
}

static VOID on_sys_enter(THREADID tid, CONTEXT* ctx, SYSCALL_STANDARD std, VOID* v)
{
    (void)tid;
    (void)v;
    g_sys_nr = PIN_GetSyscallNumber(ctx, std);
    for (UINT32 i = 0u; i < 6u; i += 1u)
    {
        g_sys_arg[i] = PIN_GetSyscallArgument(ctx, std, i);
    }
    if (g_sys_nr == 231u || g_sys_nr == 60u)
    {
        fprintf(g_sys, "%u %lu %lx %lx %lx %lx %lx %lx 0\n", g_stage, (unsigned long)g_sys_nr, (unsigned long)g_sys_arg[0], (unsigned long)g_sys_arg[1],
                (unsigned long)g_sys_arg[2], (unsigned long)g_sys_arg[3], (unsigned long)g_sys_arg[4], (unsigned long)g_sys_arg[5]);
    }
}

static VOID on_sys_exit(THREADID tid, CONTEXT* ctx, SYSCALL_STANDARD std, VOID* v)
{
    (void)tid;
    (void)v;
    const ADDRINT ret = PIN_GetSyscallReturn(ctx, std);
    fprintf(g_sys, "%u %lu %lx %lx %lx %lx %lx %lx %lx\n", g_stage, (unsigned long)g_sys_nr, (unsigned long)g_sys_arg[0], (unsigned long)g_sys_arg[1],
            (unsigned long)g_sys_arg[2], (unsigned long)g_sys_arg[3], (unsigned long)g_sys_arg[4], (unsigned long)g_sys_arg[5], (unsigned long)ret);
}

// The outputs written so far, for the manifest, and the opens, writes and closes that failed.
static const char* g_out_suffix[BUSTER_WF_MEMTRACE_MAX_OUTPUTS];
static UINT64 g_out_size[BUSTER_WF_MEMTRACE_MAX_OUTPUTS];
static UINT32 g_out_count;
static UINT32 g_out_errors;

static FILE* out_open(const std::string& prefix, const char* suffix, const char* mode)
{
    FILE* const f = fopen((prefix + suffix).c_str(), mode);
    if (f == NULL)
    {
        fprintf(stderr, "wf_memtrace: cannot write %s%s\n", prefix.c_str(), suffix);
        g_out_errors += 1u;
    }
    return f;
}

// Closes an output and notes its size. A short write shows as the stream's error or as the close's (the flush).
static void out_close(FILE* f, const char* suffix)
{
    if (f != NULL)
    {
        const long size = ftell(f);
        const bool failed = ferror(f) != 0 || size < 0;
        if (fclose(f) != 0 || failed || g_out_count == BUSTER_WF_MEMTRACE_MAX_OUTPUTS)
        {
            fprintf(stderr, "wf_memtrace: writing the trace's %s failed\n", suffix);
            g_out_errors += 1u;
        }
        else
        {
            g_out_suffix[g_out_count] = suffix;
            g_out_size[g_out_count] = (UINT64)size;
            g_out_count += 1u;
        }
    }
}

static void copy_file(const char* from, const std::string& prefix, const char* suffix)
{
    FILE* const in = fopen(from, "r");
    FILE* const out = out_open(prefix, suffix, "w");
    if (in == NULL)
    {
        fprintf(stderr, "wf_memtrace: cannot read %s\n", from);
        g_out_errors += 1u;
    }
    if (in != NULL && out != NULL)
    {
        char buf[65536];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
        {
            fwrite(buf, 1, n, out);
        }
    }
    if (in != NULL)
    {
        fclose(in);
    }
    out_close(out, suffix);
}

static VOID on_thread(THREADID tid, CONTEXT* ctx, INT32 flags, VOID* v)
{
    (void)flags;
    (void)v;
    if (tid == 0u)
    {
        const ADDRINT sp = PIN_GetContextReg(ctx, REG_STACK_PTR);
        g_stack_hi = sp + (UINT64_C(1) << 20);
        g_stack_lo = sp - (UINT64_C(8) << 20);
    }
}

static void write_lines(FILE* f)
{
    for (UINT64 i = 0u; i < g_cap; i += 1u)
    {
        if (g_tab[i].key != 0u)
        {
            fwrite(&g_tab[i], sizeof(Rec), 1, f);
        }
    }
}

static void write_pages(FILE* f)
{
    for (UINT64 i = 0u; i < g_page_cap; i += 1u)
    {
        if (g_pages[i].page != 0u)
        {
            fprintf(f, "%lx %u %u\n", (unsigned long)((g_pages[i].page - 1u) << 12), g_pages[i].stage, g_pages[i].is_write);
        }
    }
}

static void write_stages(FILE* f)
{
    fprintf(f, "# transitions %lu mismatches %lu\n", (unsigned long)g_transitions, (unsigned long)g_mismatches);
    fprintf(f, "# stage ins nload bload nstore bstore split_load split_store masked_ops masked_full masked_live | load hist 1 2 4 8 16 32 64 other | store hist\n");
    for (UINT32 s = 0u; s < BUSTER_WF_MEMTRACE_STAGES; s += 1u)
    {
        const StageStat* const st = &g_st[s];
        fprintf(f, "%u %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu", s, (unsigned long)st->ins, (unsigned long)st->nload, (unsigned long)st->bload,
                (unsigned long)st->nstore, (unsigned long)st->bstore, (unsigned long)st->split_load, (unsigned long)st->split_store,
                (unsigned long)st->masked_ops, (unsigned long)st->masked_full_bytes, (unsigned long)st->masked_live_bytes);
        for (UINT32 k = 0u; k < 2u; k += 1u)
        {
            for (UINT32 b = 0u; b < 8u; b += 1u)
            {
                fprintf(f, " %lu", (unsigned long)st->size_hist[k][b]);
            }
        }
        fprintf(f, "\n");
    }
}

static void write_kinds(FILE* f)
{
    fprintf(f, "# stage direct_calls indirect_calls rets pushes pops\n");
    for (UINT32 s = 0u; s < BUSTER_WF_MEMTRACE_STAGES; s += 1u)
    {
        fprintf(f, "%u %lu %lu %lu %lu %lu\n", s, (unsigned long)g_kind[s][0], (unsigned long)g_kind[s][1], (unsigned long)g_kind[s][2],
                (unsigned long)g_kind[s][3], (unsigned long)g_kind[s][4]);
    }
}

static void write_routine_kinds(FILE* f)
{
    fprintf(f, "# routine direct_calls indirect_calls rets pushes pops\n");
    for (UINT32 r = 0u; r < g_rtn_count; r += 1u)
    {
        const UINT64* const k = g_rtn_kind[r];
        if ((k[0] | k[1] | k[2] | k[3] | k[4]) != 0u)
        {
            fprintf(f, "%s %lu %lu %lu %lu %lu\n", r == 0u ? "?" : g_rtn_name[r], (unsigned long)k[0], (unsigned long)k[1], (unsigned long)k[2], (unsigned long)k[3],
                    (unsigned long)k[4]);
        }
    }
}

static void write_routines(FILE* f)
{
    for (UINT32 r = 0u; r < g_rtn_count; r += 1u)
    {
        for (UINT32 s = 0u; s < BUSTER_WF_MEMTRACE_STAGES; s += 1u)
        {
            for (UINT32 c = 0u; c < BUSTER_WF_MEMTRACE_CLASSES; c += 1u)
            {
                const RtnStat* const rs = &g_rtn[r][s][c];
                if (rs->ins != 0u || rs->nload != 0u || rs->nstore != 0u)
                {
                    fprintf(f, "%s %u %u %lu %lu %lu %lu %lu\n", r == 0u ? "?" : g_rtn_name[r], s, c, (unsigned long)rs->ins, (unsigned long)rs->nload,
                            (unsigned long)rs->bload, (unsigned long)rs->nstore, (unsigned long)rs->bstore);
                }
            }
        }
    }
}

// The engine's pointers, read now that the compile is over.
static void write_slots(FILE* out)
{
    FILE* const in = fopen(knob_slots.Value().c_str(), "r");
    if (in == NULL)
    {
        fprintf(stderr, "wf_memtrace: cannot read the slots file\n");
        g_out_errors += 1u;
    }
    else
    {
        // "S name addr": the 8 bytes at addr. "D name addr off": the 8 bytes at (*addr + off).
        char kind[8];
        char name[256];
        unsigned long addr;
        while (fscanf(in, "%7s %255s %lx", kind, name, &addr) == 3)
        {
            UINT64 value = 0u;
            bool ok = true;
            if (kind[0] == 'D')
            {
                unsigned long off = 0u;
                UINT64 base = 0u;
                ok = fscanf(in, "%lx", &off) == 1 && PIN_SafeCopy(&base, (const VOID*)addr, 8u) == 8u && base != 0u;
                addr = (unsigned long)(base + off);
            }
            if (ok && PIN_SafeCopy(&value, (const VOID*)addr, 8u) == 8u)
            {
                fprintf(out, "%s %lx %lx\n", name, addr, (unsigned long)value);
            }
        }
        fclose(in);
    }
}

static void write_manifest(FILE* f)
{
    for (UINT32 i = 0u; i < g_out_count; i += 1u)
    {
        fprintf(f, "%s %lu\n", g_out_suffix[i], (unsigned long)g_out_size[i]);
    }
    fprintf(f, "end %u\n", g_out_count);
}

static void out_write(const std::string& prefix, const char* suffix, const char* mode, void (*writer)(FILE*))
{
    FILE* const f = out_open(prefix, suffix, mode);
    if (f != NULL)
    {
        writer(f);
    }
    out_close(f, suffix);
}

static VOID on_fini(INT32 code, VOID* v)
{
    (void)code;
    (void)v;
    const std::string prefix = knob_out.Value();
    out_close(g_sys, ".sys");
    copy_file("/proc/self/maps", prefix, ".maps");
    copy_file("/proc/self/smaps", prefix, ".smaps");
    if (!knob_slots.Value().empty())
    {
        out_write(prefix, ".slots", "w", write_slots);
    }
    out_write(prefix, ".lines", "wb", write_lines);
    out_write(prefix, ".pages", "w", write_pages);
    out_write(prefix, ".stages", "w", write_stages);
    out_write(prefix, ".kinds", "w", write_kinds);
    out_write(prefix, ".rtnkinds", "w", write_routine_kinds);
    out_write(prefix, ".rtns", "w", write_routines);
    // The manifest goes last and only over a whole trace: the harness refuses a trace without one.
    if (g_out_errors == 0u)
    {
        out_write(prefix, ".manifest", "w", write_manifest);
    }
    if (g_out_errors != 0u)
    {
        remove((prefix + ".manifest").c_str());
        fprintf(stderr, "wf_memtrace: the trace is incomplete (%u outputs failed); no manifest is left\n", g_out_errors);
    }
}

int main(int argc, char** argv)
{
    int result = 1;
    PIN_InitSymbols();
    if (PIN_Init(argc, argv))
    {
        fprintf(stderr, "wf_memtrace: bad arguments\n");
    }
    else
    {
        g_tab = (Rec*)calloc(g_cap, sizeof(Rec));
        g_pages = (PageRec*)calloc(g_page_cap, sizeof(PageRec));
        g_rtn = (RtnStat(*)[BUSTER_WF_MEMTRACE_STAGES][BUSTER_WF_MEMTRACE_CLASSES])calloc(BUSTER_WF_MEMTRACE_MAX_ROUTINES, sizeof(*g_rtn));
        g_rtn_kind = (UINT64(*)[BUSTER_WF_MEMTRACE_KINDS])calloc(BUSTER_WF_MEMTRACE_MAX_ROUTINES, sizeof(*g_rtn_kind));
        g_sys = fopen((knob_out.Value() + ".sys").c_str(), "w");
        cache_init(&g_l1, 64u, 12u);
        cache_init(&g_l2, 1024u, 16u);
        cache_init(&g_l3, 32768u, 16u);
        if (g_tab == NULL || g_pages == NULL || g_rtn == NULL || g_rtn_kind == NULL || g_sys == NULL)
        {
            fprintf(stderr, "wf_memtrace: setup failed\n");
        }
        else
        {
            IMG_AddInstrumentFunction(on_image, NULL);
            TRACE_AddInstrumentFunction(on_trace, NULL);
            PIN_AddSyscallEntryFunction(on_sys_enter, NULL);
            PIN_AddSyscallExitFunction(on_sys_exit, NULL);
            PIN_AddThreadStartFunction(on_thread, NULL);
            PIN_AddFiniFunction(on_fini, NULL);
            PIN_StartProgram(); // never returns
            result = 0;
        }
    }
    return result;
}
