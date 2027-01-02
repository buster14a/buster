// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gates of the optimizing driver's own code (#5829), which tests/compiler/gates.c includes: buster-opt -O2 compiles the
// inputs of the other gates, and what it makes runs against the same references. Functions that it leaves to -O0's lowering
// are counted, so that a program can neither fall back without notice nor start to. Every one of these compiles has
// --opt-verify, so the IR, the selection and the allocation of each optimized function have passed their checkers too
// (#5524).

// ---------------------------------------------------------------------------
// 1. Baseline x86-64
// ---------------------------------------------------------------------------

// Every mnemonic that the path and -O0's lowering have for the default target. Each is in baseline x86-64 (SSE2 and x87
// included), and an instruction that isn't here fails the gate until someone has checked that and added it. tzcnt is how
// objdump prints bsf with a prefix that a processor without tzcnt ignores: __builtin_ctz, whose zero is undefined.
static const char* const wf_opt_baseline[] = {
    "adc",       "add",       "addl",      "addpd",     "addps",     "addq",      "addsd",     "addss",     "addw",
    "and",       "andb",      "andl",      "andps",     "andq",      "andw",      "bsf",       "bsr",       "bswap",
    "btc",       "bts",       "call",      "cltd",      "cmova",     "cmovae",    "cmovb",     "cmovbe",    "cmove",
    "cmovg",     "cmovge",    "cmovl",     "cmovle",    "cmovne",    "cmovns",    "cmovs",     "cmp",       "cmpb",
    "cmpeqpd",   "cmpeqps",   "cmpeqsd",   "cmpeqss",   "cmpl",      "cmplepd",   "cmpleps",   "cmpltpd",   "cmpltps",   "cmpltsd",
    "cmpneqpd",  "cmpneqps",  "cmpneqsd",  "cmpneqss",  "cmpq",      "cmpw",      "cmpxchg",   "comisd",    "comiss",    "cpuid",     "cqto",      "cvtsd2si",  "cvtsd2ss",
    "cvtsi2sd",  "cvtsi2sdl", "cvtsi2sdq", "cvtsi2ss",  "cvtsi2ssl", "cvtsi2ssq", "cvtss2sd",  "cvtss2si",  "cvttsd2si", "cvttss2si",
    "dec",       "decl",      "decq",      "div",       "divpd",     "divps",     "divsd",     "divss",     "fabs",      "faddp",     "fchs",
    "fcmovbe",   "fcomip",    "fdivrp",    "fildl",     "fildll",    "fistpll",   "fldcw",     "fldl",      "flds",      "fldt",
    "fldz",      "fmulp",     "fnstcw",    "fnstsw",    "fprem",     "fprem1",    "frndint",   "fsqrt",     "fstp",
    "fstpl",     "fstps",     "fstpt",     "fsubrp",    "fucomi",    "fucomip",   "hlt",       "idiv",      "imul",      "inc",       "incl",
    "incq",      "int3",      "ja",        "jae",       "jb",        "jbe",       "je",        "jg",        "jge",
    "jl",        "jle",       "jmp",       "jne",       "jnp",       "jns",       "jp",        "js",        "lea",
    "leave",     "mfence",    "mov",       "movabs",    "movaps",    "movb",      "movd",      "movdqa",    "movdqu",
    "movl",      "movq",      "movsb",     "movsbl",    "movsbq",    "movsbw",    "movsd",     "movslq",    "movss",
    "movswl",    "movswq",    "movupd",    "movups",    "movw",      "movzbl",    "movzwl",    "mul",       "mulpd",
    "mulps",     "mulsd",     "mulss",     "neg",       "nop",       "nopl",      "nopw",      "not",       "or",        "orb",
    "orl",       "orps",      "orq",       "orw",       "paddb",     "paddd",     "paddq",     "paddw",     "pand",      "pandn",
    "pause",     "pcmpeqb",   "pcmpeqd",   "pcmpeqw",   "pcmpgtb",   "pcmpgtd",   "pcmpgtw",   "pmovmskb",  "pmullw",    "pmuludq",
    "pop",
    "por",       "prefetchnta", "prefetcht0", "prefetcht1", "prefetcht2", "pshufd",    "pslld",     "psllq",     "psllw",     "psrad",     "psraw",     "psrld",     "psrlq",
    "psrlw",     "psubb",     "psubd",     "psubq",     "psubw",     "punpcklbw", "punpckldq", "punpcklqdq", "push",      "pxor",
    "ret",       "rol",       "ror",       "sar",       "sbb",       "seta",      "setae",     "setb",      "setbe",
    "sete",      "setg",      "setge",     "setl",      "setle",     "setne",     "setno",     "setnp",     "setns",     "seto",      "setp",
    "sets",      "shl",       "shld",      "shr",       "shrd",      "shufps",    "sqrtsd",    "sqrtss",    "stos",      "sub",
    "subb",      "subl",      "subpd",     "subps",     "subq",      "subsd",     "subss",     "subw",      "syscall",   "test",
    "testb",     "testl",     "testq",     "testw",     "tzcnt",     "ucomisd",   "ucomiss",   "ud2",       "unpcklpd",  "xadd",
    "xchg",      "xor",       "xorb",      "xorl",      "xorpd",     "xorps",     "xorq",      "xorw",
};

static int wf_opt_cmp_mnemonic(const void* key, const void* entry)
{
    return strcmp((const char*)key, *(const char* const*)entry);
}

typedef struct WfOptIsaScan WfOptIsaScan;
struct WfOptIsaScan
{
    uint64_t checked;
    uint64_t outside;
    uint64_t optimized;  // of the ones outside, those in functions that REPORT doesn't have
    char first[160];     // the first of those, or else the first outside, with its function
    char mnemonics[8][16]; // the ones outside, in the order they come, and how many of each
    uint32_t counts[8];
};

// Whether --opt-report's output in LOG says that FN takes -O0's code.
static bool wf_opt_falls_back(const char* log, const char* fn)
{
    char row[192];
    snprintf(row, sizeof(row), "'%.128s' takes -O0's code", fn);
    return log != NULL && wf_file_has(log, row);
}

// Notes that FN has an instruction outside the baseline.
static void wf_opt_isa_outside(WfOptIsaScan* scan, const char* report, const char* fn, const char* word, const char* operands)
{
    const bool optimized = !wf_opt_falls_back(report, fn);
    uint32_t k = 0u;
    while (k < 7u && scan->counts[k] != 0u && strcmp(scan->mnemonics[k], word) != 0)
    {
        k += 1u;
    }
    snprintf(scan->mnemonics[k], sizeof(scan->mnemonics[k]), "%.15s", word);
    scan->counts[k] += 1u;
    if (scan->outside == 0u || (optimized && scan->optimized == 0u))
    {
        snprintf(scan->first, sizeof(scan->first), "%.60s: %.20s %.60s", fn, word, operands != NULL ? operands : "");
    }
    scan->outside += 1u;
    scan->optimized += optimized ? 1u : 0u;
}

// Checks OBJECT's instructions, as objdump prints them; REPORT is what --opt-report said of it, or NULL when nothing fell back. A switch's table lies in its function and isn't code, so a function's
// rows from its first table on are left out: the address that a lea near an indirect jmp takes.
static bool wf_opt_isa_scan(const char* object, const char* report, WfOptIsaScan* scan)
{
    char cmd[PATH_MAX + 64];
    snprintf(cmd, sizeof(cmd), "objdump -d --no-show-raw-insn '%s'", object);
    memset(scan, 0, sizeof(*scan));
    FILE* const fp = popen(cmd, "r");
    char line[1024];
    char fn[128] = "";
    uint64_t table = UINT64_MAX;
    uint64_t taken = 0u;
    uint32_t since = UINT32_MAX;
    while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
    {
        char* tab = NULL;
        const uint64_t at = strtoull(line, &tab, 16);
        if (line[0] != ' ')
        {
            const char* const name = strchr(line, '<');
            if (name != NULL)
            {
                snprintf(fn, sizeof(fn), "%.*s", (int)strcspn(name + 1, ">"), name + 1);
                table = UINT64_MAX;
                since = UINT32_MAX;
            }
        }
        else if (tab != NULL && tab[0] == ':' && tab[1] == '\t' && at < table)
        {
            char* word = strtok(tab + 2, " \t\n");
            while (word != NULL && (strncmp(word, "rex", 3u) == 0 || strcmp(word, "lock") == 0 || strcmp(word, "rep") == 0))
            {
                word = strtok(NULL, " \t\n");
            }
            char* const operands = word != NULL ? strtok(NULL, "\n") : NULL;
            const char* const target = operands != NULL && strcmp(word, "lea") == 0 ? strstr(operands, "(%rip)") : NULL;
            const char* const address = target != NULL ? strstr(target, "# ") : NULL;
            taken = address != NULL ? strtoull(address + 2, NULL, 16) : taken;
            since = address != NULL ? 0u : since == UINT32_MAX ? since : since + 1u;
            if (word != NULL && operands != NULL && strcmp(word, "jmp") == 0 && strstr(operands, "*%r") != NULL && since <= 4u && taken > at)
            {
                // -O0's table begins right after its jmp, and its lea takes the end of the first entry.
                table = taken - at <= 8u ? at + 1u : taken;
            }
            scan->checked += word != NULL ? 1u : 0u;
            if (word != NULL && bsearch(word, wf_opt_baseline, sizeof(wf_opt_baseline) / sizeof(wf_opt_baseline[0]),
                                        sizeof(wf_opt_baseline[0]), wf_opt_cmp_mnemonic) == NULL)
            {
                wf_opt_isa_outside(scan, report, fn, word, operands);
            }
        }
    }
    return fp != NULL && pclose(fp) == 0;
}

// Whether OBJECT, from code for the default target, is baseline x86-64 but for the KNOWN instructions, "mnemonic count" each.
// ASKED of them have to be in optimized functions, which REPORT doesn't have; UINT32_MAX for an object that has no such
// functions. Adds what it checked to *CHECKED.
static bool wf_opt_is_baseline(const char* gate, const char* object, uint32_t asked, const char* report, const char* known, uint64_t* checked)
{
    WfOptIsaScan scan;
    const bool read = wf_opt_isa_scan(object, report, &scan);
    char found[256] = "";
    for (uint32_t k = 0u; k < 8u && scan.counts[k] != 0u; k += 1u)
    {
        const size_t used = strlen(found);
        snprintf(found + used, sizeof(found) - used, "%s%s %u", k != 0u ? " " : "", scan.mnemonics[k], scan.counts[k]);
    }
    const bool ok = read && (asked == UINT32_MAX || scan.optimized == asked) && strcmp(found, known) == 0;
    if (!ok)
    {
        fprintf(stderr, "[%s] FAIL: %s: %s: \"%s\" and not \"%s\", %" PRIu64 " of them in optimized functions, first %s\n", gate, object,
                read ? "outside baseline x86-64" : "objdump can't read it", found, known, asked != UINT32_MAX ? scan.optimized : 0u, scan.first);
    }
    (void)__atomic_fetch_add(checked, scan.checked, __ATOMIC_RELAXED);
    return ok;
}

// ---------------------------------------------------------------------------
// 2. Work for every CPU
// ---------------------------------------------------------------------------

#define BUSTER_WF_OPT_ITEMS 1024u

// What the workers of a pool share: the items, and what they add up.
typedef struct WfOptPool WfOptPool;
struct WfOptPool
{
    const WfGateCfg* cfg;
    char dir[PATH_MAX];
    const char* names[BUSTER_WF_OPT_ITEMS];
    uint32_t count;
    uint64_t* checked;
    uint32_t* passed;
};

typedef bool WfOptItem(const WfOptPool* pool, uint32_t item);

// Runs RUN on each of POOL's items, in one process for each CPU. An item says itself what failed. Each process has a scratch
// directory, because wf_link leaves clang's linker command in a file there.
static bool wf_opt_pool_run(WfOptPool* pool, WfOptItem* run)
{
    const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    const uint32_t workers = cpus < 1 ? 1u : cpus > 16 ? 16u : (uint32_t)cpus;
    pid_t pids[16];
    bool ok = true;
    fflush(stdout);
    for (uint32_t w = 0u; w < workers; w += 1u)
    {
        pids[w] = wf_fork_worker();
        if (pids[w] == 0)
        {
            static WfGateCfg own;
            own = *pool->cfg;
            snprintf(own.tmp_dir, sizeof(own.tmp_dir), "%.4000s/w%u", pool->dir, w);
            pool->cfg = &own;
            bool all = wf_mkdir_p(own.tmp_dir);
            for (uint32_t i = w; i < pool->count; i += workers)
            {
                const bool right = run(pool, i);
                (void)__atomic_fetch_add(pool->passed, right ? 1u : 0u, __ATOMIC_RELAXED);
                all = all && right;
            }
            _exit(all ? 0 : 1);
        }
    }
    for (uint32_t w = 0u; w < workers; w += 1u)
    {
        ok = wf_wait_proc(pids[w]) == 0 && ok;
    }
    return ok && *pool->passed == pool->count;
}

static bool wf_opt_pool_open(WfOptPool* pool, const WfGateCfg* cfg, const char* name)
{
    memset(pool, 0, sizeof(*pool));
    pool->cfg = cfg;
    snprintf(pool->dir, sizeof(pool->dir), "%s/%s", cfg->tmp_dir, name);
    void* const shared = mmap(NULL, 4096u, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    pool->checked = shared != MAP_FAILED ? (uint64_t*)shared : NULL;
    pool->passed = shared != MAP_FAILED ? (uint32_t*)((uint64_t*)shared + 1) : NULL;
    return shared != MAP_FAILED && wf_mkdir_p(pool->dir);
}

static void wf_opt_pool_close(WfOptPool* pool)
{
    if (pool->checked != NULL)
    {
        (void)munmap(pool->checked, 4096u);
    }
}

// ---------------------------------------------------------------------------
// 3. Value fixtures, with what falls back
// ---------------------------------------------------------------------------

// The fixtures of src/samples/compiler/values that have functions B1 can't lower, and how many. The rest have none. A
// change of either kind is a change of this table. OUTSIDE has the fixture's instructions that are not baseline x86-64, in the
// order they come, for buster-cc's object too: only what the source itself asks for, as callee_save.c does with its
// cmpxchg16b
// (#5981). ASKED of them are in optimized functions, and the rest in those that take -O0's code.
typedef struct WfOptFallback WfOptFallback;
struct WfOptFallback
{
    const char* name;
    uint32_t functions;
    const char* outside;
    uint32_t asked;
};

// The always_inline ones call functions that nothing defines but inline (C17 6.7.4p7). The inliner (#6090) takes the bodies that
// the path compiles, and a caller of another takes -O0's code, which expands the call (#6080).
static const WfOptFallback wf_opt_fallbacks[] = {
    { "always_inline", 1u, "", 0u },
    { "always_inline_c99", 1u, "", 0u },
    { "always_inline_needed", 1u, "", 0u },
    { "always_inline_paren", 2u, "", 0u },
    { "always_inline_scope", 3u, "", 0u },
    { "array_static", 1u, "", 0u },
    { "asm_atomics", 1u, "", 0u },
    { "atomic_128", 0u, "cmpxchg16b 1", 1u },
    { "atomic_builtin_args", 0u, "cmpxchg16b 6", 6u },
    { "atomic_objects", 590u, "", 0u },
    { "atomic_paths", 72u, "", 0u },
    { "atomic_rmw", 5u, "", 0u }, // ar_wide_exact adds a function needing the CAS loop, not a new refusal of an existing function
    { "stdatomic_c11", 1u, "", 0u },
    { "attr_cleanup", 47u, "", 0u },
    { "attr_front", 1u, "", 0u },
    { "attr_init", 2u, "", 0u },
    { "attr_place", 1u, "", 0u },
    { "auto_type", 3u, "", 0u },
    { "bitfield_promote", 1u, "", 0u },
    { "block_linkage", 3u, "", 0u },
    { "builtin_args", 1u, "", 0u },
    { "builtin_convert", 93u, "bzhi 131", 113u },
    { "builtin_types", 2u, "", 0u },
    { "builtins", 5u, "", 0u },
    { "callee_save", 0u, "cmpxchg16b 1", 1u },
    { "case_range", 2u, "", 0u },
    { "comma_inside", 2u, "", 0u },
    { "compare_exchange", 0u, "cmpxchg16b 18", 18u },
    { "complex", 93u, "", 0u },
    { "complex_to_scalar", 16u, "", 0u },
    { "const_contexts", 1u, "", 0u },
    { "const_values", 3u, "", 0u },
    { "dead_code", 3u, "", 0u },
    { "deep_operand", 2u, "", 0u },
    { "elvis_wide", 180u, "", 0u },
    { "empty_asm", 3u, "", 0u },
    { "expr_types", 1u, "", 0u },
    { "float128", 63u, "", 0u },
    { "gnu_asm", 9u, "", 0u },
    { "half_float_fn_type", 1u, "", 0u },
    { "hidden_scopes", 2u, "", 0u }, // a function that a block declares where its name is a variable or a parameter
    { "index_first", 1u, "", 0u },
    { "init_places", 2u, "", 0u }, // complex numbers
    { "init_walk", 1u, "", 0u },
    { "kr_call", 2u, "", 0u },
    { "label_diff", 11u, "", 0u },
    { "list_commas", 1u, "", 0u }, // __auto_type
    { "list_names", 15u, "", 0u },
    { "literal_init", 1u, "", 0u }, // li_unoptimized
    { "many_waiting", 80u, "", 0u }, // sizes of variable length
    { "kept_sizes", 8u, "", 0u }, // sizes of variable length
    { "one_reader", 14u, "", 0u },
    { "overloadable", 9u, "", 0u },
    { "own_align", 3u, "", 0u },
    { "paren_str", 1u, "", 0u },
    { "pointee_addr", 1u, "", 0u }, // `__real__` of a double
    { "pragma_in_body", 1u, "", 0u },
    { "prototypes", 3u, "", 0u },
    { "read_again", 3u, "", 0u }, // variable sizes
    { "unread_operands", 3u, "", 0u }, // __auto_type, and a size that varies
    { "return_bounds", 58u, "", 0u },
    { "scopes", 12u, "", 0u }, // an enumerator that hides a variable, a function that no earlier declaration has, sizes of variable length
    { "sizeof_operand", 1u, "", 0u },
    { "stmt_expr_goto", 3u, "", 0u },
    { "stmt_expr_jump", 8u, "", 0u },
    { "stmt_expr_return", 1u, "", 0u },
    { "stmt_expr_value", 1u, "", 0u },
    { "str_address", 1u, "", 0u }, // __auto_type
    { "str_subscript", 1u, "", 0u },
    { "sysv_deep_abi", 3u, "", 0u }, // complex-valued functions take -O0's code (#6265)
    { "sysv_packed_abi", 20u, "", 0u }, // complex-valued functions take -O0's code (#6265)
    { "tgmath_ctrl", 1u, "", 0u },
    { "tls_addr", 1u, "", 0u },
    { "tls_label", 3u, "", 0u },
    { "type_quals", 1u, "", 0u },
    { "types", 1u, "", 0u },
    { "union_cast", 8u, "", 0u },
    { "value_type", 28u, "", 0u },
    { "vector_cast", 3u, "", 0u },
    { "vector_large", 5u, "", 0u }, // four that pass such a vector, and one that is too long
    { "vector_places", 3u, "", 0u },
    { "vla_align", 1u, "", 0u },
    { "vla_scope", 17u, "", 0u },
    { "vla_types", 42u, "", 0u },
    { "volatile_unused", 2u, "", 0u },
    { "x86_builtins", 0u, "bzhi 30 xgetbv 2 cmpxchg16b 2", 34u },
};

static WfOptFallback wf_opt_expected_fallbacks(const char* name)
{
    WfOptFallback expected = { name, 0u, "", 0u };
    for (uint32_t i = 0u; i < sizeof(wf_opt_fallbacks) / sizeof(wf_opt_fallbacks[0]); i += 1u)
    {
        expected = strcmp(wf_opt_fallbacks[i].name, name) == 0 ? wf_opt_fallbacks[i] : expected;
    }
    return expected;
}

// The functions that --opt-report says take -O0's code.
static uint32_t wf_opt_reported(const char* log)
{
    uint32_t count = 0u;
    char line[1024];
    FILE* const fp = fopen(log, "r");
    while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
    {
        count += strstr(line, "takes -O0's code") != NULL ? 1u : 0u;
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
    return count;
}

// Runs EXE and leaves what it printed in OUT; its status is part of the answer.
static int wf_opt_run_to(const char* exe, const char* cwd, const char* out)
{
    char* av[] = { (char*)exe, NULL };
    return wf_run_proc(av, cwd, "/dev/null", out, out, NULL, 0u, 30u);
}

static bool wf_opt_value_item(const WfOptPool* pool, uint32_t item)
{
    const WfGateCfg* const cfg = pool->cfg;
    const char* const name = pool->names[item];
    char values[PATH_MAX], unit[256], harness[256], base[PATH_MAX + 256];
    snprintf(values, sizeof(values), "%s/src/samples/compiler/values", cfg->repo);
    snprintf(unit, sizeof(unit), "%s.c", name);
    snprintf(harness, sizeof(harness), "%s_main.c", name);
    snprintf(base, sizeof(base), "%s/%s", pool->dir, name);
    enum
    {
        REF,
        OPT,
        PLAIN,
        HARNESS,
        REF_EXE,
        OPT_EXE,
        REF_OUT,
        OPT_OUT,
        LOG,
        REPORT,
        PATHS,
    };
    static const char* const suffix[PATHS] = { ".clang.o", ".opt.o", ".wf.o", ".main.o", ".clang", ".opt", ".clang.out", ".opt.out", ".log", ".report" };
    char path[PATHS][PATH_MAX + 288];
    for (uint32_t i = 0u; i < PATHS; i += 1u)
    {
        snprintf(path[i], sizeof(path[i]), "%s%s", base, suffix[i]);
    }
    char* const log = path[LOG];
    char* const std = strcmp(name, "asm_ident") == 0 ? "-std=c17" : "-std=gnu17"; // its identifier is GNU C's keyword
    char* cc_ref[] = { (char*)cfg->clang_bin, "-O0", std, "-w", "-c", unit, "-o", path[REF], NULL };
    char* cc_main[] = { (char*)cfg->clang_bin, std, "-w", "-c", harness, "-o", path[HARNESS], NULL };
    char* cc_opt[] = { (char*)cfg->wf_opt_cc_bin, std, "-w", "-O2", "--opt-verify", "--opt-report", "-c", unit, "-o", path[OPT], NULL };
    char* cc_plain[] = { (char*)cfg->wf_cc_bin, std, "-w", "-c", unit, "-o", path[PLAIN], NULL };
    char* ld_ref[] = { path[REF], path[HARNESS], "-lm", "-lpthread", BUSTER_WF_LIBATOMIC, "-o", path[REF_EXE], NULL };
    char* ld_opt[] = { path[OPT], path[HARNESS], "-lm", "-lpthread", BUSTER_WF_LIBATOMIC, "-o", path[OPT_EXE], NULL };
    char outcome[128];
    const char* failed = NULL;
    if (wf_run_proc(cc_ref, values, NULL, log, log, NULL, 0u, 60u) != 0 || wf_run_proc(cc_main, values, NULL, log, log, NULL, 0u, 60u) != 0 ||
        !wf_link(cfg, ld_ref, true, pool->dir, log, 60u))
    {
        failed = "clang can't build it";
    }
    else if (wf_run_proc(cc_opt, values, NULL, path[REPORT], path[REPORT], NULL, 0u, 60u) != 0)
    {
        failed = "buster-opt -O2 can't compile it";
        (void)wf_copy_file(path[REPORT], log);
    }
    else if (!wf_link(cfg, ld_opt, false, pool->dir, log, 60u))
    {
        failed = "buster-opt's object doesn't link";
    }
    else if (wf_run_proc(cc_plain, values, NULL, log, log, NULL, 0u, 60u) != 0)
    {
        failed = "buster-cc can't compile it";
    }
    if (failed == NULL)
    {
        const int want = wf_opt_run_to(path[REF_EXE], pool->dir, path[REF_OUT]);
        const int got = wf_opt_run_to(path[OPT_EXE], pool->dir, path[OPT_OUT]);
        if (!wf_fx_results_agree(want, path[REF_OUT], got, path[OPT_OUT]))
        {
            snprintf(outcome, sizeof(outcome), "program status %d, clang's status %d, expected two zero statuses and the same output", got, want);
            failed = outcome;
        }
    }
    const WfOptFallback expected = wf_opt_expected_fallbacks(name);
    const uint32_t reported = failed == NULL ? wf_opt_reported(path[REPORT]) : expected.functions;
    if (failed != NULL)
    {
        fprintf(stderr, "[self] FAIL: values/%s: %s\n", name, failed);
        wf_print_file_tail(log, 1024u);
    }
    else if (reported != expected.functions)
    {
        fprintf(stderr, "[self] FAIL: values/%s: %u functions take -O0's code, and wf_opt_fallbacks has %u:\n", name, reported,
                expected.functions);
        wf_print_file_tail(path[REPORT], 1024u);
    }
    return failed == NULL && reported == expected.functions &&
           wf_opt_is_baseline("self", path[OPT], expected.asked, path[REPORT], expected.outside, pool->checked) &&
           wf_opt_is_baseline("self", path[PLAIN], UINT32_MAX, NULL, expected.outside, pool->checked);
}

static bool wf_opt_values(const WfGateCfg* cfg)
{
    static char found[BUSTER_WF_OPT_ITEMS][128];
    WfOptPool pool;
    char values[PATH_MAX];
    snprintf(values, sizeof(values), "%s/src/samples/compiler/values", cfg->repo);
    bool ok = wf_opt_pool_open(&pool, cfg, "opt_values");
    DIR* const d = ok ? opendir(values) : NULL;
    const struct dirent* de = NULL;
    while (d != NULL && (de = readdir(d)) != NULL && pool.count < BUSTER_WF_OPT_ITEMS)
    {
        const size_t n = strlen(de->d_name);
        char unit[PATH_MAX + 256];
        snprintf(unit, sizeof(unit), "%s/%.*s.c", values, (int)(n > 7u ? n - 7u : 0u), de->d_name);
        // A harness of several units has no unit of its own name: wf_gate_self_opt_values and the values suite have those.
        if (n > 7u && n < sizeof(found[0]) && strcmp(de->d_name + n - 7u, "_main.c") == 0 && wf_path_exists(unit))
        {
            snprintf(found[pool.count], sizeof(found[0]), "%.*s", (int)(n - 7u), de->d_name);
            pool.names[pool.count] = found[pool.count];
            pool.count += 1u;
        }
    }
    if (d != NULL)
    {
        closedir(d);
    }
    ok = ok && pool.count >= 100u && wf_opt_pool_run(&pool, wf_opt_value_item) && *pool.checked != 0u;
    if (ok)
    {
        uint32_t functions = 0u;
        uint32_t fixtures = 0u;
        for (uint32_t i = 0u; i < sizeof(wf_opt_fallbacks) / sizeof(wf_opt_fallbacks[0]); i += 1u)
        {
            functions += wf_opt_fallbacks[i].functions;
            fixtures += wf_opt_fallbacks[i].functions != 0u ? 1u : 0u;
        }
        printf("  [self] buster-opt -O2 (#5829): %u value fixtures print what clang's code does; %u functions in %u of them take -O0's code, "
               "as listed; %" PRIu64 " instructions, buster-cc's of the same fixtures with them, are baseline x86-64 but for the ones "
               "the sources ask for (#5981) PASS\n",
               pool.count, functions, fixtures, *pool.checked);
    }
    else
    {
        fprintf(stderr, "[self] FAIL: buster-opt -O2 on src/samples/compiler/values: %u of %u fixtures pass\n",
                pool.passed != NULL ? *pool.passed : 0u, pool.count);
    }
    wf_opt_pool_close(&pool);
    return ok;
}

// ---------------------------------------------------------------------------
// 4. Between compilers, refusals and diagnostics
// ---------------------------------------------------------------------------

// src/samples/compiler/opt/exec/abi.c between every two of four compilers, buster-opt or buster-cc on at least one side.
static bool wf_opt_abi(const WfGateCfg* cfg)
{
    const struct
    {
        const char* name;
        const char* bin;
        const char* level;
        const char* strict;
    } cc[4] = {
        { "clang -O0", cfg->clang_bin, "-O0", "-w" },
        { "clang -O2", cfg->clang_bin, "-O2", "-w" },
        { "buster-cc", cfg->wf_cc_bin, "-O0", "-w" },
        { "buster-opt -O2", cfg->wf_opt_cc_bin, "-O2", "--opt-strict" },
    };
    char log[PATH_MAX], src[2][PATH_MAX], main_o[PATH_MAX], obj[4][2][PATH_MAX];
    snprintf(log, sizeof(log), "%s/opt_abi.log", cfg->tmp_dir);
    snprintf(src[0], sizeof(src[0]), "%s/src/samples/compiler/opt/exec/abi.c", cfg->repo);
    snprintf(src[1], sizeof(src[1]), "%s/src/samples/compiler/opt/exec/abi_main.c", cfg->repo);
    snprintf(main_o, sizeof(main_o), "%s/opt_abi_main.o", cfg->tmp_dir);
    char* cc_main[] = { (char*)cfg->clang_bin, "-c", src[1], "-o", main_o, NULL };
    bool ok = wf_run_proc(cc_main, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    for (uint32_t i = 0u; i < 8u && ok; i += 1u)
    {
        const uint32_t c = i / 2u;
        const bool b = (i & 1u) != 0u;
        snprintf(obj[c][b], sizeof(obj[c][b]), "%s/opt_abi_%u%s.o", cfg->tmp_dir, c, b ? "b" : "a");
        char* av[] = {
            (char*)cc[c].bin, (char*)cc[c].level, (char*)cc[c].strict, "-w", b ? "-DSIDE=b" : "-DSIDE=a", b ? "-DOTHER=a" : "-DOTHER=b",
            "-c", src[0], "-o", obj[c][b], NULL,
        };
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: opt/exec/abi.c: %s can't compile side %s:\n", cc[c].name, b ? "b" : "a");
            wf_print_file_tail(log, 2048u);
        }
    }
    uint32_t pairs = 0u;
    for (uint32_t i = 0u; i < 16u && ok; i += 1u)
    {
        const uint32_t x = i / 4u;
        const uint32_t y = i % 4u;
        if (x >= 2u || y >= 2u)
        {
            char exe[PATH_MAX];
            snprintf(exe, sizeof(exe), "%s/opt_abi_%u_%u", cfg->tmp_dir, x, y);
            char* ld[] = { obj[x][0], obj[y][1], main_o, "-o", exe, NULL };
            ok = wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, log) == 0;
            pairs += 1u;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/abi.c: side a from %s and side b from %s disagree:\n", cc[x].name, cc[y].name);
                wf_print_file_tail(log, 2048u);
            }
        }
    }
    if (ok)
    {
        printf("  [self] System V calls between compilers (#5829: 24 aggregates, 11 vectors, narrow integers, __int128, long double, va_arg, no prototype): "
               "%u pairings of clang -O0 and -O2, buster-cc and buster-opt -O2 PASS\n", pairs);
    }
    return ok;
}

// src/samples/compiler/opt/exec/thread_local.c with nothing left to -O0's lowering: its accesses to thread-local objects of its
// own, of another unit and of a shared library print in three threads what clang's do, linked by buster-ld and by clang's
// linker with a fixed address and without one. So do they with most of its functions left to -O0's lowering, which shares the
// objects. With WEAK the objects are ordinary ones, those from outside weak, and no operand may name one of these
// (#6106).
static bool wf_opt_thread_local(const WfGateCfg* cfg, bool weak)
{
    char log[PATH_MAX], src[3][PATH_MAX], lib[PATH_MAX], main_o[PATH_MAX], obj[3][PATH_MAX], exe[5][PATH_MAX], out[2][PATH_MAX];
    const char* const kind = weak ? "weak" : "thread";
    char* const define = weak ? "-DWEAK" : "-DTHREAD";
    static const char* const unit[3] = { "thread_local.c", "thread_local_main.c", "thread_local_lib.c" };
    static const char* const how[5] = { "clang's object", "buster-ld", "clang's linker, -no-pie", "clang's linker, -pie", "buster-ld, mostly -O0's" };
    snprintf(log, sizeof(log), "%s/opt_%s.log", cfg->tmp_dir, kind);
    snprintf(lib, sizeof(lib), "%s/libopt_%s.so", cfg->tmp_dir, kind);
    snprintf(main_o, sizeof(main_o), "%s/opt_%s_main.o", cfg->tmp_dir, kind);
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        snprintf(src[i], sizeof(src[i]), "%s/src/samples/compiler/opt/exec/%s", cfg->repo, unit[i]);
    }
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        snprintf(obj[i], sizeof(obj[i]), "%s/opt_%s_%u.o", cfg->tmp_dir, kind, i);
        snprintf(out[i != 0u], sizeof(out[0]), "%s/opt_%s_%u.out", cfg->tmp_dir, kind, i != 0u);
    }
    char* cc_main[] = { (char*)cfg->clang_bin, "-w", define, "-c", src[1], "-o", main_o, NULL };
    char* cc_lib[] = { (char*)cfg->clang_bin, "-w", define, "-shared", "-fPIC", src[2], "-o", lib, NULL };
    char* cc_ref[] = { (char*)cfg->clang_bin, "-w", define, "-O2", "-c", src[0], "-o", obj[0], NULL };
    char* cc_opt[] = { (char*)cfg->wf_opt_cc_bin, "-w", define, "-O2", "--opt-strict", "-c", src[0], "-o", obj[1], NULL };
    char* cc_mixed[] = { (char*)cfg->wf_opt_cc_bin, "-w", define, "-O2", "--bisect-fn=0..100", "-DFALLBACK", "-c", src[0], "-o", obj[2], NULL };
    char* const* const cc[5] = { cc_main, cc_lib, cc_ref, cc_opt, cc_mixed };
    bool ok = true;
    for (uint32_t i = 0u; i < 5u && ok; i += 1u)
    {
        ok = wf_run_proc(cc[i], cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: opt/exec/%s %s doesn't compile:\n", unit[i < 2u ? i + 1u : 0u], define);
            wf_print_file_tail(log, 2048u);
        }
    }
    for (uint32_t i = 1u; i < 3u && ok && weak; i += 1u)
    {
        static const char direct[] = ".rela.text 2 "; // R_X86_64_PC32
        WfFxLines lines = wf_fx_view(obj[i], WF_FX_RELOCATIONS);
        ok = lines.ok && lines.count != 0u;
        for (uint32_t k = 0u; k < lines.count && ok; k += 1u)
        {
            const char* const symbol = lines.line[k] + sizeof(direct) - 1u;
            ok = strncmp(lines.line[k], direct, sizeof(direct) - 1u) != 0 || (strncmp(symbol, "other_", 6u) != 0 && strncmp(symbol, "lib_", 4u) != 0);
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/thread_local.c %s: code names a weak symbol from outside directly: %s\n", define, lines.line[k]);
            }
        }
        wf_fx_free(&lines);
    }
    for (uint32_t i = 0u; i < 5u && ok; i += 1u)
    {
        snprintf(exe[i], sizeof(exe[i]), "%s/opt_%s_exe_%u", cfg->tmp_dir, kind, i);
        char* ld[] = { obj[i == 0u ? 0u : i == 4u ? 2u : 1u], main_o, lib, "-lpthread", "-o", exe[i], i == 3u ? "-pie" : NULL, NULL };
        ok = wf_link(cfg, ld, i != 1u && i != 4u, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe[i], cfg->tmp_dir, out[i != 0u]) == 0 &&
             (i == 0u || wf_files_equal(out[0], out[1]));
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: opt/exec/thread_local.c %s, linked by %s, doesn't run or doesn't print what clang's does:\n", define, how[i]);
            wf_print_file_tail(log, 2048u);
        }
    }
    if (ok)
    {
        printf("  [self] %s from buster-opt -O2 (%s: %s's and a shared library's, in three threads; buster-ld, -no-pie and -pie) PASS\n",
               weak ? "weak objects" : "thread-local objects", weak ? "#6106" : "#5994", weak ? "another unit" : "this unit's, another");
    }
    return ok;
}

// A body that declares x weak has x reached through its address in the whole unit, before that body too, but in no other
// unit of a batch: each has the object that it has alone, in either order, and names its data directly (#6106).
static bool wf_opt_weak_units(const WfGateCfg* cfg)
{
    static const char* const unit[2] = { "weak", "plain" };
    static const char* const text[2] = {
        "extern int x; int a_get(void) { return x; } int a_is(void) { extern int x __attribute__((weak)); return &x != 0; }\n",
        "extern int x; int b_get(void) { __attribute__((aligned(8))) int t = x; return t; } void b_set(int v) { x = v; }\n",
    };
    char log[PATH_MAX], dir[3][PATH_MAX], src[2][PATH_MAX], obj[3][2][PATH_MAX + 16];
    snprintf(log, sizeof(log), "%s/opt_weak_units.log", cfg->tmp_dir);
    bool ok = true;
    for (uint32_t u = 0u; u < 2u; u += 1u)
    {
        snprintf(src[u], sizeof(src[u]), "%s/%s.c", cfg->tmp_dir, unit[u]);
        ok = wf_write_text(src[u], text[u]) && ok;
    }
    for (uint32_t d = 0u; d < 3u && ok; d += 1u)
    {
        // A previous --only self can have left its objects in the same --tmp directory.
        snprintf(dir[d], sizeof(dir[d]), "%s/opt_weak_units_%u_XXXXXX", cfg->tmp_dir, d);
        ok = mkdtemp(dir[d]) != NULL;
        for (uint32_t u = 0u; u < 2u; u += 1u)
        {
            snprintf(obj[d][u], sizeof(obj[d][u]), "%s/%s.o", dir[d], unit[u]);
        }
        // Alone first, then as batches.
        for (uint32_t u = 0u; u < 2u && ok; u += 1u)
        {
            char* const batch[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "-c", src[d == 2u ? 1u : u], d == 0u ? NULL : src[d == 2u ? 0u : 1u], NULL };
            ok = (d != 0u && u != 0u) || wf_run_proc(batch, dir[d], NULL, log, log, NULL, 0u, 60u) == 0;
        }
        ok = ok && wf_files_equal(obj[0][0], obj[d][0]) && wf_files_equal(obj[0][1], obj[d][1]);
    }
    if (ok)
    {
        WfFxLines weak = wf_fx_view(obj[0][0], WF_FX_RELOCATIONS);
        WfFxLines plain = wf_fx_view(obj[0][1], WF_FX_TABLE);
        ok = weak.ok && plain.ok && !wf_fx_has_line(&weak, ".rela.text 2 x") && wf_fx_has_line(&weak, ".rela.text 42 x") && plain.count == 0u;
        wf_fx_free(&weak);
        wf_fx_free(&plain);
    }
    if (ok)
    {
        printf("  [self] a weak declaration in a body, from buster-opt -O2 (#6106: for its whole unit, and no other one of a batch) PASS\n");
    }
    else
    {
        fprintf(stderr, "[self] FAIL: a unit with a weak declaration in a body, or one beside it in a batch, has other relocations than it should:\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// What the path can't compile is refused by function and reason: --opt-strict fails and leaves no object, and --opt-report
// names it and compiles the unit.
static bool wf_opt_refusals(const WfGateCfg* cfg)
{
    static const struct
    {
        const char* text;
        const char* function;
        const char* reason;
    } cases[] = {
        { "int fine(int x) { return x + 1; }\nint f(double x) { return __builtin_signbit(x); }\n", "'f'", "unsupported atom token in B1 sink" },
        { "int fine(int x) { return x + 1; }\nint g(int x) { __asm__(\"mfence\"); return x; }\n", "'g'", "inline assembly, mfence" },
        { "int fine(int x) { return x + 1; }\nint h(double _Complex* z) { return *z == 1.0; }\n", "'h'", "a complex value" },
        { "int fine(int x) { return x + 1; }\nint i(__float128* q) { return *q > 1; }\n", "'i'", "a binary128 value" },
        { "int fine(int x) { return x + 1; }\ninline __attribute__((always_inline)) int only(int x) { return *(int*)__builtin_alloca(x) = x; }\n"
          "int k(int x) { return only(x); }\n", "'k'",
          "it calls 'only', which has only an inline definition" },
        // Valid, though the optimizer's front end takes the constant for a mistake. -O0's copy of the reader has the last word.
        { "int fine(int x) { return x + 1; }\nint m(void) { return _Generic((_Complex float){ 0 }, _Complex float: 1.0fi, default: 2) != 0; }\n", "'m'",
          "B1 alone finds an error: an imaginary constant is not" },
        { "int fine(int x) { return x + 1; }\nstruct S { char a[2147450000]; };\nvoid take(struct S);\nvoid l(struct S* p) { take(*p); }\n", "'l'",
          "a frame of 2^31 bytes or more" },
    };
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/opt_refusal.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/opt_refusal.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_refusal.log", cfg->tmp_dir);
    const uint32_t count = sizeof(cases) / sizeof(cases[0]);
    bool ok = true;
    for (uint32_t i = 0u; i < 2u * count && ok; i += 1u)
    {
        const bool strict = i % 2u == 0u;
        (void)unlink(obj);
        ok = wf_write_text(src, cases[i / 2u].text);
        char* av[] = { (char*)cfg->wf_opt_cc_bin, "-O2", strict ? "--opt-strict" : "--opt-report", "-march=x86-64", "-c", src, "-o", obj, NULL };
        const int rc = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
        ok = ok && (rc != 0) == strict && wf_path_exists(obj) != strict && wf_file_has(log, cases[i / 2u].function) &&
             wf_file_has(log, cases[i / 2u].reason) && !wf_file_has(log, "'fine'");
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: buster-opt -O2 %s must %s %s for %s (rc=%d):\n", strict ? "--opt-strict" : "--opt-report",
                    strict ? "refuse" : "report", cases[i / 2u].function, cases[i / 2u].reason, rc);
            wf_print_file_tail(log, 2048u);
        }
    }
    // Errors at each level. A header's structures are read in another way than the unit's own,
    // and a function that comes before the body still doesn't know the members, though it is read after it.
    static const struct
    {
        const char* what;
        const char* header;
        const char* text;
        const char* message;
    } errors[] = {
        { "a _Float16 variable", "", "#include <emmintrin.h>\nint f(double d) { _Float16 x = 1.5f, *p = &x; return (int)(d + (p != 0)); }\n", "'_Float16' is not supported" },
        { "the size of a header's struct before its body", "struct S;\nstatic inline int f(struct S* p) { return (int)sizeof(*p); }\nstruct S { int a; };\n",
          "int g(struct S* p) { return f(p) + p->a; }\n", "incomplete struct or union type" },
        { "a member of a header's struct before its body", "struct S;\nint f(struct S* p) { return p->a; }\ntypedef struct S { int a; } S;\n",
          "int g(S* p) { return f(p) + p->a; }\n", "a member of an incomplete struct or union" },
        // M is worked out when U asks for it. By then N has a value too, and the parameter N in M's initializer isn't that one. clang takes the 0 of
        // __builtin_constant_p for a value, and this program with it.
        { "a constant that depends on a parameter with the name of a later object", "",
          "int f(void)\n{\n    const int m = _Generic((int (*)(const int n, int (*)[__builtin_constant_p(n) ? 1 : 2]))0, int (*)(int, int (*)[1]): 1, default: 2);\n"
          "    const int n = 7;\n    static int s = n;\n    static int u = m;\n    return s + u;\n}\n", "it reads an object 'm'" },
    };
    char header[PATH_MAX], text[1024];
    snprintf(header, sizeof(header), "%s/opt_refusal.h", cfg->tmp_dir);
    const uint32_t error_count = sizeof(errors) / sizeof(errors[0]);
    for (uint32_t i = 0u; i < 2u * error_count && ok; i += 1u)
    {
        char* const level = i % 2u == 0u ? "-O1" : "-O2";
        (void)unlink(obj);
        snprintf(text, sizeof(text), "#include \"opt_refusal.h\"\n%s", errors[i / 2u].text);
        ok = wf_write_text(header, errors[i / 2u].header) && wf_write_text(src, text);
        char* av[] = { (char*)cfg->wf_opt_cc_bin, level, "-c", src, "-o", obj, NULL };
        const int rc = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u);
        ok = ok && rc == 1 && !wf_path_exists(obj) && wf_file_has(log, errors[i / 2u].message);
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: buster-opt %s must refuse %s (rc=%d):\n", level, errors[i / 2u].what, rc);
            wf_print_file_tail(log, 2048u);
        }
    }
    if (ok)
    {
        printf("  [self] buster-opt --opt-strict and --opt-report (#5829): %u functions it can't compile refused by name and reason, and %u errors at -O1 and -O2 PASS\n", count,
               error_count);
    }
    return ok;
}

// A function refused in the last step, after its constants and data have a place in the object, leaves nothing there:
// opt/exec/late_refusal.c gives the object that it gives when --bisect-fn keeps those functions from being optimized at all,
// with the refused functions before the optimized ones and after them. Both print what clang's code does.
static bool wf_opt_late_refusals(const WfGateCfg* cfg)
{
    char src[PATH_MAX], log[PATH_MAX], obj[3][PATH_MAX], exe[2][PATH_MAX], out[2][PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/late_refusal.c", cfg->repo);
    snprintf(log, sizeof(log), "%s/opt_late.log", cfg->tmp_dir);
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        snprintf(obj[i], sizeof(obj[i]), "%s/opt_late_%u.o", cfg->tmp_dir, i);
    }
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        snprintf(exe[i], sizeof(exe[i]), "%s/opt_late_%u", cfg->tmp_dir, i);
        snprintf(out[i], sizeof(out[i]), "%s/opt_late_%u.out", cfg->tmp_dir, i);
    }
    bool ok = true;
    for (uint32_t last = 0u; last < 2u && ok; last += 1u)
    {
        char* const order = last != 0u ? "-DREFUSED_LAST" : "-DREFUSED_FIRST";
        char* cc_opt[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-report", "-w", order, "-c", src, "-o", obj[0], NULL };
        char* cc_kept[] = { (char*)cfg->wf_opt_cc_bin, "-O2", last != 0u ? "--bisect-fn=0..4" : "--bisect-fn=2..6", "-w", order, "-c", src, "-o", obj[1], NULL };
        char* cc_ref[] = { (char*)cfg->clang_bin, "-O0", "-w", order, "-c", src, "-o", obj[2], NULL };
        char* ld_opt[] = { obj[0], "-lm", "-o", exe[0], NULL };
        char* ld_ref[] = { obj[2], "-lm", "-o", exe[1], NULL };
        ok = wf_run_proc(cc_ref, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_link(cfg, ld_ref, true, cfg->tmp_dir, log, 60u) &&
             wf_run_proc(cc_kept, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
             wf_run_proc(cc_opt, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_opt_reported(log) == 2u && wf_files_equal(obj[0], obj[1]) &&
             wf_link(cfg, ld_opt, false, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe[0], cfg->tmp_dir, out[0]) == 0 &&
             wf_opt_run_to(exe[1], cfg->tmp_dir, out[1]) == 0 && wf_files_equal(out[0], out[1]);
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: opt/exec/late_refusal.c %s: its two refused functions leave something in the object, or it prints something else:\n", order);
            wf_print_file_tail(log, 2048u);
        }
    }
    if (ok)
    {
        printf("  [self] functions refused in the last step leave the object as if they had never been optimized (#5829) PASS\n");
    }
    return ok;
}

// Fixture suite SUITE with the optimizing driver. PASS says what it shows.
static bool wf_opt_suite(const WfGateCfg* cfg, const char* suite, const char* pass)
{
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/opt_%s.log", cfg->tmp_dir, suite);
    const bool ok = wf_wait_proc(wf_fx_start(cfg, suite, cfg->wf_opt_cc_bin, "-O2", log, NULL, 0u, 120u)) == 0;
    if (ok)
    {
        printf("  [self] %s PASS\n", pass);
    }
    else
    {
        fprintf(stderr, "[self] FAIL: wf_gates --fixture %s with buster-opt -O2:\n", suite);
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

// Functions that nothing defines but inline need no other definition (#6080), whichever of a unit's functions are optimized.
// opt/exec/inline_late.c calls its own before it defines them, which buster-cc can't. An item is a program and a number:
// the levels first, and then -O2 with --bisect-fn leaving out all functions after the first ones, one more with each number.
// values/syscalls.c (#6094) has the same builds: its small functions go into others, stand alone, or take -O0's code beside optimized callers.
// The inliner's programs (#6090), opt/exec/inline.c, inline_blocks.c, inline_small.c, inline_objects.c and inline_unity.c, have only the levels,
// with --opt-strict: their bodies are also such that -O0's lowering can't expand. The last level is -O2 with ordinary functions left out.
#define BUSTER_WF_OPT_INLINE_LEVELS 4u
static bool wf_opt_inline_item(const WfOptPool* pool, uint32_t item)
{
    static const char* const levels[BUSTER_WF_OPT_INLINE_LEVELS] = { "-O2", "-O1", "-O3", "-O2" };
    const WfGateCfg* const cfg = pool->cfg;
    char name[128], range[64], src[PATH_MAX], main_o[PATH_MAX + 160], want[PATH_MAX + 160], base[PATH_MAX + 160], obj[PATH_MAX + 168], out[PATH_MAX + 168], log[PATH_MAX + 168];
    unsigned number = 0u;
    const bool read = sscanf(pool->names[item], "%127s %u", name, &number) == 2;
    const bool late = read && strncmp(name, "inline", 6u) == 0;
    const bool strict = late && strcmp(name, "inline_late") != 0;
    snprintf(src, sizeof(src), "%s/src/samples/compiler/%s/%s.c", cfg->repo, late ? "opt/exec" : "values", name);
    snprintf(main_o, sizeof(main_o), "%s/%s.main.o", pool->dir, name);
    snprintf(want, sizeof(want), "%s/%s.want", pool->dir, name);
    snprintf(base, sizeof(base), "%s/%s.%u", pool->dir, name, number);
    snprintf(obj, sizeof(obj), "%s.o", base);
    snprintf(out, sizeof(out), "%s.out", base);
    snprintf(log, sizeof(log), "%s.log", base);
    snprintf(range, sizeof(range), "--bisect-fn=0..%u", number >= BUSTER_WF_OPT_INLINE_LEVELS ? number - BUSTER_WF_OPT_INLINE_LEVELS : UINT32_MAX - 1u);
    char* cc[] = { (char*)cfg->wf_opt_cc_bin, "-std=gnu17", "-w", number < BUSTER_WF_OPT_INLINE_LEVELS ? (char*)levels[number] : "-O2", number == 3u ? "-fno-inline" : "-finline", strict ? "--opt-strict" : range, "--opt-verify", "-c", src, "-o", obj, NULL };
    char* ld[] = { obj, late ? "-lm" : main_o, "-lm", "-o", base, NULL };
    const bool ok = read && wf_run_proc(cc, pool->dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_link(cfg, ld, false, pool->dir, log, 30u) &&
                    wf_opt_run_to(base, pool->dir, out) == 0 && wf_files_equal(want, out);
    if (!ok)
    {
        fprintf(stderr, "[self] FAIL: %s.c, %s %s %s: it doesn't compile, link or print what clang's code does:\n", name, cc[3], cc[4], range);
        wf_print_file_tail(log, 1024u);
    }
    (void)unlink(base);
    return ok;
}

// The functions that --opt-list has in SRC, or 0.
static uint32_t wf_opt_listed(const WfGateCfg* cfg, const char* src, const char* obj, const char* log)
{
    uint32_t count = 0u;
    char line[1024];
    char* av[] = { (char*)cfg->wf_opt_cc_bin, "-std=gnu17", "-w", "-O2", "--opt-list", "-c", (char*)src, "-o", (char*)obj, NULL };
    FILE* const fp = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 ? fopen(log, "r") : NULL;
    while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
    {
        count += strncmp(line, "wf_opt_fn: ", 11u) == 0 ? 1u : 0u;
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
    return count;
}

static bool wf_opt_inline_only(const WfGateCfg* cfg)
{
    static const char* const fixtures[11] = { "always_inline_c99", "always_inline_needed", "always_inline_paren", "always_inline_scope", "syscalls", "inline_late", "inline", "inline_blocks", "inline_small",
                                              "inline_objects", "inline_unity" };
    static char found[BUSTER_WF_OPT_ITEMS][64];
    WfOptPool pool;
    bool ok = wf_opt_pool_open(&pool, cfg, "opt_inline");
    for (uint32_t f = 0u; f < 11u && ok; f += 1u)
    {
        char src[PATH_MAX], harness[PATH_MAX], main_o[PATH_MAX + 64], unit_o[PATH_MAX + 64], exe[PATH_MAX + 64], want[PATH_MAX + 64], log[PATH_MAX + 64];
        const bool late = f >= 5u;
        snprintf(src, sizeof(src), "%s/src/samples/compiler/%s/%s.c", cfg->repo, late ? "opt/exec" : "values", fixtures[f]);
        snprintf(harness, sizeof(harness), "%s/src/samples/compiler/values/%s_main.c", cfg->repo, fixtures[f]);
        snprintf(main_o, sizeof(main_o), "%s/%s.main.o", pool.dir, fixtures[f]);
        snprintf(unit_o, sizeof(unit_o), "%s/%s.clang.o", pool.dir, fixtures[f]);
        snprintf(exe, sizeof(exe), "%s/%s.clang", pool.dir, fixtures[f]);
        snprintf(want, sizeof(want), "%s/%s.want", pool.dir, fixtures[f]);
        snprintf(log, sizeof(log), "%s/%s.log", pool.dir, fixtures[f]);
        char* cc[] = { (char*)cfg->clang_bin, "-std=gnu17", "-w", "-c", src, "-o", unit_o, NULL };
        char* cc_main[] = { (char*)cfg->clang_bin, "-std=gnu17", "-w", "-c", harness, "-o", main_o, NULL };
        char* ld[] = { unit_o, late ? "-lm" : main_o, "-lm", "-o", exe, NULL };
        ok = wf_run_proc(cc, pool.dir, NULL, log, log, NULL, 0u, 30u) == 0 && (late || wf_run_proc(cc_main, pool.dir, NULL, log, log, NULL, 0u, 30u) == 0) &&
             wf_link(cfg, ld, true, pool.dir, log, 60u) && wf_opt_run_to(exe, pool.dir, want) == 0;
        const uint32_t functions = ok && f < 6u ? wf_opt_listed(cfg, src, unit_o, log) : 0u;
        ok = ok && (functions != 0u || f >= 6u) && pool.count + BUSTER_WF_OPT_INLINE_LEVELS + functions <= BUSTER_WF_OPT_ITEMS;
        for (uint32_t n = 0u; n < BUSTER_WF_OPT_INLINE_LEVELS + functions && ok; n += 1u)
        {
            snprintf(found[pool.count], sizeof(found[0]), "%s %u", fixtures[f], n);
            pool.names[pool.count] = found[pool.count];
            pool.count += 1u;
        }
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: clang or buster-opt can't build %s.c:\n", fixtures[f]);
            wf_print_file_tail(log, 2048u);
        }
    }
    ok = ok && wf_opt_pool_run(&pool, wf_opt_inline_item);
    if (ok)
    {
        printf("  [self] functions that nothing defines but inline (#6080, #6151: 5 programs, one with its definitions behind the calls) and system calls (#6094), at -O1 to -O3, with -fno-inline "
               "and with --bisect-fn after each function, and the inliner's five (#6090) at each level: %u builds link and print what clang's code does PASS\n", pool.count);
    }
    wf_opt_pool_close(&pool);
    return ok;
}

// The direct calls in OBJ, as objdump reads its instructions: "CALLER CALLEE" a line, and for a function's address "CALLER &CALLEE". A
// call that has a relocation names its callee there.
static WfFxLines wf_opt_inline_calls(const WfGateCfg* cfg, const char* obj, const char* log)
{
    WfFxLines calls = { 0 };
    char out[PATH_MAX], line[1024], caller[256] = "", callee[256];
    snprintf(out, sizeof(out), "%s/opt_inline_sizes.dis", cfg->tmp_dir);
    char* av[] = { "objdump", "-dr", "--no-show-raw-insn", (char*)obj, NULL };
    FILE* const fp = wf_run_proc(av, cfg->tmp_dir, NULL, out, log, NULL, 0u, 30u) == 0 ? fopen(out, "r") : NULL;
    calls.ok = fp != NULL;
    bool is_call = false; // the last instruction was one
    while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
    {
        const char* const relocation = strstr(line, "R_X86_64_");
        const char* const insn = strchr(line, '\t');
        bool named = false;
        if (relocation != NULL)
        {
            named = is_call && sscanf(relocation, "%*s %255[^-+\n]", callee) == 1;
        }
        else if (insn == NULL)
        {
            is_call = false;
            (void)sscanf(line, "%*x <%255[^>]>:", caller);
        }
        else
        {
            const bool is_lea = strncmp(insn + 1, "lea ", 4u) == 0;
            is_call = strncmp(insn + 1, "call ", 5u) == 0;
            named = is_call && sscanf(insn + 1, "call %*x <%255[^>]>", callee) == 1 && strchr(callee, '+') == NULL;
            if (is_lea && strchr(insn, '#') != NULL && sscanf(strchr(insn, '#'), "# %*x <%255[^>]>", callee) == 1 && strchr(callee, '+') == NULL)
            {
                wf_fx_add(&calls, "%s &%s", caller, callee);
            }
        }
        if (named)
        {
            wf_fx_add(&calls, "%s %s", caller, callee);
        }
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
    calls.ok = calls.ok && calls.count != 0u;
    return calls;
}

// Appends to MISSING the names X of the COUNT functions CALLS, each a line of PREFIX, X and its size, that have no call of kept_X among
// CALLED, or with AS "&" don't take its address: a space and the name each, in the order of CALLS.
static void wf_opt_inline_uncalled(char* const* calls, uint32_t count, const char* prefix, const char* as, const WfFxLines* called, char* missing, size_t cap)
{
    size_t used = strlen(missing);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const char* const name = calls[i] + strlen(prefix);
        const int length = (int)strcspn(name, " ");
        char want[256];
        snprintf(want, sizeof(want), "%s%.*s %skept_%.*s", prefix, length, name, as, length, name);
        bool found = false;
        for (uint32_t c = 0u; c < called->count && !found; c += 1u)
        {
            found = strcmp(called->line[c], want) == 0;
        }
        if (!found && used + (size_t)length + 2u <= cap)
        {
            used += (size_t)snprintf(missing + used, cap - used, " %.*s", length, name);
        }
    }
}

// What only the object shows of the inliner (#6090). opt/exec/inline_sizes.c has functions twice, `wrapped_` with intrinsics and
// `written_` with the operators that they stand for, or with what the arguments of a call leave of its body, which must have the same
// size. No wrapper `_mm` may have code of its own, and no function `gone_`, not even one that is only passed on. Its functions `calls_`
// must each have a call of the one named `kept_` like it, and `through_` its address. With PLANTED two of them have the body instead,
// which the check must see although their callees are there.
static bool wf_opt_inline_sizes(const WfGateCfg* cfg)
{
    enum
    {
        KEPT,
        CALLS,
        THROUGH,
        WRAPPED,
        WRITTEN,
        INTRINSIC,
        GONE,
        KINDS,
    };
    static const char* const levels[3] = { "-O1", "-O2", "-O3" };
    static const char* const prefixes[KINDS] = { "kept_", "calls_", "through_", "wrapped_", "written_", "_mm", "gone_" };
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/inline_sizes.c", cfg->repo);
    snprintf(obj, sizeof(obj), "%s/opt_inline_sizes.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_inline_sizes.log", cfg->tmp_dir);
    uint32_t pairs = 0u;
    uint32_t calls = 0u;
    bool ok = true;
    for (uint32_t l = 0u; l < 4u && ok; l += 1u)
    {
        const bool planted = l == 3u;
        const char* const level = levels[planted ? 1u : l];
        const char* const wrong = planted ? " outside weak" : "";
        char* av[] = { (char*)cfg->wf_opt_cc_bin, "-std=gnu17", (char*)level, planted ? "-DPLANTED" : "-UPLANTED", "--opt-strict", "--opt-verify", "-c", src, "-o", obj, NULL };
        (void)unlink(obj);
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
        // Sorted, the ones of each kind follow each other in the same order.
        WfFxLines lines = wf_fx_view(obj, WF_FX_SIZES);
        WfFxLines called = wf_opt_inline_calls(cfg, obj, log);
        uint32_t first[KINDS] = { 0 };
        uint32_t count[KINDS] = { 0 };
        for (uint32_t i = lines.count; i > 0u; i -= 1u)
        {
            for (uint32_t k = 0u; k < KINDS; k += 1u)
            {
                const bool is = strncmp(lines.line[i - 1u], prefixes[k], strlen(prefixes[k])) == 0;
                first[k] = is ? i - 1u : first[k];
                count[k] += is ? 1u : 0u;
            }
        }
        pairs = count[WRAPPED];
        calls = count[KEPT];
        ok = ok && lines.ok && called.ok && pairs != 0u && pairs == count[WRITTEN];
        if (ok && (count[CALLS] == 0u || count[THROUGH] == 0u || calls != count[CALLS] + count[THROUGH]))
        {
            fprintf(stderr, "[self] FAIL: opt/exec/inline_sizes.c %s: %u functions `calls_` and %u `through_` need as many `kept_` with code of their own, and there are %u\n", level,
                    count[CALLS], count[THROUGH], calls);
            ok = false;
        }
        char uncalled[512] = "";
        wf_opt_inline_uncalled(lines.line + first[CALLS], ok ? count[CALLS] : 0u, prefixes[CALLS], "", &called, uncalled, sizeof(uncalled));
        wf_opt_inline_uncalled(lines.line + first[THROUGH], ok ? count[THROUGH] : 0u, prefixes[THROUGH], "&", &called, uncalled, sizeof(uncalled));
        if (ok && strcmp(uncalled, wrong) != 0)
        {
            fprintf(stderr, "[self] FAIL: opt/exec/inline_sizes.c %s %s: the functions `calls_` that don't call the `kept_` one are:%s; they should be:%s\n", level, av[3], uncalled, wrong);
            ok = false;
        }
        for (uint32_t k = INTRINSIC; k <= GONE && ok; k += 1u)
        {
            ok = count[k] == 0u;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/inline_sizes.c %s: %u functions named %s have code of their own, the first %s\n", level, count[k], prefixes[k], lines.line[first[k]]);
            }
        }
        for (uint32_t i = 0u; i < pairs && ok; i += 1u)
        {
            const char* const a = lines.line[first[WRAPPED] + i];
            const char* const b = lines.line[first[WRITTEN] + i];
            ok = strcmp(a + strlen(prefixes[WRAPPED]), b + strlen(prefixes[WRITTEN])) == 0;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/inline_sizes.c %s: two functions and their sizes should agree: %s, %s\n", level, a, b);
            }
        }
        wf_fx_free(&called);
        wf_fx_free(&lines);
    }
    if (ok)
    {
        printf("  [self] what is inlined and what isn't (#6090): %u functions of opt/exec/inline_sizes.c with calls and with what is left of them have the same sizes, and %u others "
               "call what they should, at -O1 to -O3; two planted ones that don't are found PASS\n", pairs, calls);
    }
    else
    {
        fprintf(stderr, "[self] FAIL: opt/exec/inline_sizes.c with buster-opt --opt-strict --opt-verify:\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// The operations in function NAME of OBJ, as objdump reads them: in *STORES the stores of a general register to the frame, in *WIDE how many
// use a vector register, and in *BYTES how large the frame is behind the saved registers. False if there is no such function.
static bool wf_opt_frame_use(const WfGateCfg* cfg, const char* obj, const char* name, uint32_t* stores, uint32_t* wide, uint32_t* bytes)
{
    char out[PATH_MAX], log[PATH_MAX], pick[128], line[1024];
    snprintf(out, sizeof(out), "%s/opt_frame_use.dis", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_frame_use.dis.log", cfg->tmp_dir);
    snprintf(pick, sizeof(pick), "--disassemble=%s", name);
    char* av[] = { "objdump", pick, "--no-show-raw-insn", (char*)obj, NULL };
    FILE* const fp = wf_run_proc(av, cfg->tmp_dir, NULL, out, log, NULL, 0u, 30u) == 0 ? fopen(out, "r") : NULL;
    uint32_t count = 0u;
    *stores = 0u;
    *wide = 0u;
    *bytes = 0u;
    while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
    {
        const char* const insn = strchr(line, '\t');
        const char* const to = insn != NULL ? strrchr(insn, ',') : NULL;
        count += insn != NULL ? 1u : 0u;
        const bool vector = insn != NULL && strstr(insn, "%xmm") != NULL;
        *stores += !vector && to != NULL && strstr(to, "(%rbp)") != NULL ? 1u : 0u;
        *wide += vector ? 1u : 0u;
        unsigned size = 0u;
        // Reading the immediate alone also succeeds for the loop counter in jump_lists.c.
        int end = 0;
        *bytes += insn != NULL && sscanf(insn + 1, "sub $0x%x,%%rsp%n", &size, &end) == 1 && end > 0 ? size : 0u;
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
    return count != 0u;
}

static bool wf_opt_jump_compile(const WfGateCfg* cfg, uint32_t driver, char* src, char* obj, char* log)
{
    char* cc[] = { (char*)cfg->wf_cc_bin, "-w", "-c", src, "-o", obj, NULL };
    char* opt[] = { (char*)cfg->wf_opt_cc_bin, "-w", "-O2", "--opt-strict", "--opt-verify", "-c", src, "-o", obj, NULL };
    return wf_run_proc(driver == 0u ? cc : opt, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
}

// Only empty statements differ in the generated pair. Crossing the old 64K cutoff used to double f's
// frame and add a full array copy in both readers (#6585). Keep a real back edge in g as a control.
// Then check that only a jump inside a statement expression can see its array again.
static bool wf_opt_jump_lists(const WfGateCfg* cfg)
{
    char src[PATH_MAX], obj[2][PATH_MAX], log[PATH_MAX], expr[PATH_MAX], exe[PATH_MAX];
    snprintf(src, sizeof(src), "%s/jump_lists.c", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/jump_lists.log", cfg->tmp_dir);
    snprintf(expr, sizeof(expr), "%s/src/samples/compiler/opt/exec/jump_lists.c", cfg->repo);
    snprintf(exe, sizeof(exe), "%s/jump_lists", cfg->tmp_dir);
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        snprintf(obj[i], sizeof(obj[i]), "%s/jump_lists_%u.o", cfg->tmp_dir, i);
    }
    bool ok = true;
    for (uint32_t driver = 0u; driver < 2u && ok; driver += 1u)
    {
        for (uint32_t i = 0u; i < 2u && ok; i += 1u)
        {
            static char pad[65538];
            const uint32_t n = i == 0u ? 65408u : 65537u;
            memset(pad, ';', n);
            pad[n] = '\0';
            FILE* const file = fopen(src, "w");
            ok = file != NULL;
            if (ok)
            {
                const int written = fprintf(file, "int f(int x) { L: ; int a[1024] = {x};\n%s\nreturn a[0]; }\n"
                                                  "int g(int x) { L: ; int a[1024] = {x};\n%s\nif (x<0) { x=3; goto L; } return a[0]; }\n", pad, pad);
                ok = fclose(file) == 0 && written > 0;
            }
            ok = ok && wf_opt_jump_compile(cfg, driver, src, obj[i], log);
        }
        ok = ok && wf_files_equal(obj[0], obj[1]);
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: %s initializer lists across 64K tokens (#6585)\n", driver == 0u ? "buster-cc" : "buster-opt");
            wf_print_file_tail(log, 2048u);
        }
        else
        {
            char* ld[] = { obj[1], "-o", exe, NULL };
            uint32_t stores = 0u, wide = 0u, bytes = 0u;
            ok = wf_opt_jump_compile(cfg, driver, expr, obj[1], log) &&
                 wf_opt_frame_use(cfg, obj[1], "fresh", &stores, &wide, &bytes) && bytes != 0u && bytes < 8192u &&
                 wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, log) == 0;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: %s opt/exec/jump_lists.c (#6585), fresh frame %u bytes\n", driver == 0u ? "buster-cc" : "buster-opt", bytes);
                wf_print_file_tail(log, 2048u);
            }
        }
    }
    return ok;
}

// Reads one ELF64 section header's size, type and addralign by name; returns false if absent or malformed.
static bool wf_opt_elf_sec_info(const char* obj_path, const char* sec_name, uint64_t* out_size, uint32_t* out_type, uint64_t* out_align)
{
    bool found = false;
    FILE* const fp = fopen(obj_path, "rb");
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long sz = ftell(fp);
            if (sz >= (long)sizeof(Elf64_Ehdr) && fseek(fp, 0, SEEK_SET) == 0)
            {
                uint8_t* const buf = (uint8_t*)malloc((size_t)sz);
                if (buf != NULL)
                {
                    if (fread(buf, 1u, (size_t)sz, fp) == (size_t)sz)
                    {
                        Elf64_Ehdr eh;
                        memcpy(&eh, buf, sizeof(eh));
                        if (eh.e_shoff + (uint64_t)eh.e_shnum * sizeof(Elf64_Shdr) <= (uint64_t)sz && eh.e_shstrndx < eh.e_shnum)
                        {
                            Elf64_Shdr shstr;
                            memcpy(&shstr, buf + eh.e_shoff + (uint64_t)eh.e_shstrndx * sizeof(Elf64_Shdr), sizeof(shstr));
                            if (shstr.sh_offset + shstr.sh_size <= (uint64_t)sz)
                            {
                                for (uint32_t i = 0u; i < eh.e_shnum; i += 1u)
                                {
                                    Elf64_Shdr sh;
                                    memcpy(&sh, buf + eh.e_shoff + (uint64_t)i * sizeof(Elf64_Shdr), sizeof(sh));
                                    if (sh.sh_name < shstr.sh_size)
                                    {
                                        const char* const nm = (const char*)(buf + shstr.sh_offset + sh.sh_name);
                                        if (strcmp(nm, sec_name) == 0)
                                        {
                                            *out_size = sh.sh_size;
                                            *out_type = sh.sh_type;
                                            *out_align = sh.sh_addralign;
                                            found = true;
                                            break;
                                        }
                                    }
                                }
                            }
                        }
                    }
                    free(buf);
                }
            }
        }
        (void)fclose(fp);
    }
    return found;
}

static uint32_t wf_opt_sec_rng(uint32_t* state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

// Named data sections (#6590): moved payloads must not stay duplicated in .data/.rodata/.bss, no-match .bss sections
// must not stall .data relocation writing, moved pointers/aliases/alignments/__start_/__stop_ must match clang, and
// 32 deterministic random units must match clang's runtime output and pass wf_objcheck.
static bool wf_opt_named_sections(const WfGateCfg* cfg)
{
    char src[PATH_MAX], obj[3][PATH_MAX], exe[3][PATH_MAX], out[3][PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/named_sec.c", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/named_sec.log", cfg->tmp_dir);
    for (uint32_t d = 0u; d < 3u; d += 1u)
    {
        snprintf(obj[d], sizeof(obj[d]), "%s/named_sec_%u.o", cfg->tmp_dir, d);
        snprintf(exe[d], sizeof(exe[d]), "%s/named_sec_%u", cfg->tmp_dir, d);
        snprintf(out[d], sizeof(out[d]), "%s/named_sec_%u.out", cfg->tmp_dir, d);
    }
    bool ok = wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_build_wait(cfg, 17u);

    // 1. 1 MiB named writable payload: .data must be 0 bytes, payload must be 1 MiB, both drivers match clang.
    const char* const payload_src =
        "#include <stdio.h>\n"
        "unsigned char image[1048576] __attribute__((section(\"payload\"))) = { 1, 2, 3, [1048575] = 7 };\n"
        "int main(void) { printf(\"%u %u %u\\n\", image[0], image[2], image[1048575]); return image[0] != 1 || image[1048575] != 7; }\n";
    ok = ok && wf_write_text(src, payload_src);
    for (uint32_t d = 0u; d < 3u && ok; d += 1u)
    {
        char* av_cc[] = { (char*)cfg->wf_cc_bin, "-w", "-std=gnu17", "-c", src, "-o", obj[d], NULL };
        char* av_opt[] = { (char*)cfg->wf_opt_cc_bin, "-w", "-std=gnu17", "-O2", "-c", src, "-o", obj[d], NULL };
        char* av_cl[] = { (char*)cfg->clang_bin, "-w", "-std=gnu17", "-O2", "-c", src, "-o", obj[d], NULL };
        char** av = d == 0u ? av_cc : d == 1u ? av_opt : av_cl;
        char* ld[] = { obj[d], "-o", exe[d], NULL };
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
             wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
             wf_opt_run_to(exe[d], cfg->tmp_dir, out[d]) == 0;
        if (ok && d < 2u)
        {
            uint64_t dsz = 999u, psz = 0u, dal = 0u, pal = 0u;
            uint32_t dty = 0u, pty = 0u;
            ok = wf_opt_elf_sec_info(obj[d], ".data", &dsz, &dty, &dal) &&
                 wf_opt_elf_sec_info(obj[d], "payload", &psz, &pty, &pal) &&
                 dsz == 0u && psz == 1048576u && pty == SHT_PROGBITS;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: #6590 1 MiB payload (%u): .data=%llu payload=%llu\n", d,
                        (unsigned long long)dsz, (unsigned long long)psz);
            }
            if (ok)
            {
                char* oc[] = { (char*)cfg->wf_objcheck_bin, obj[d], NULL };
                ok = wf_run_proc(oc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
            }
        }
    }
    ok = ok && wf_files_equal(out[0], out[2]) && wf_files_equal(out[1], out[2]);

    // 2. Cross-section pointers, moved relocs, __start_/__stop_, aliases, over-aligned survivor, .rodata & .bss compaction.
    const char* const complex_src =
        "#include <stdio.h>\n"
        "#include <stdint.h>\n"
        "int ord_before = 11;\n"
        "unsigned char big_moved[65536] __attribute__((section(\"mdata\"))) = { 9, [65535] = 42 };\n"
        "int ord_after __attribute__((aligned(64))) = 22;\n"
        "extern int ord_after_alias __attribute__((alias(\"ord_after\")));\n"
        "extern unsigned char big_moved_alias[65536] __attribute__((alias(\"big_moved\")));\n"
        "const char* s_before = \"alpha_before\";\n"
        "const unsigned char ro_moved[32768] __attribute__((section(\"mro\"))) = { 5, [32767] = 99 };\n"
        "const char* s_after = \"omega_after\";\n"
        "int bss_before;\n"
        "unsigned char bss_moved[32768] __attribute__((section(\".bss.mbss\")));\n"
        "int bss_after;\n"
        "int* moved_ptrs[4] __attribute__((section(\"mptrs\"))) = { &ord_before, &ord_after, &bss_before, &bss_after };\n"
        "int* ord_to_moved = (int*)&big_moved[0];\n"
        "struct Item { int k; const char* tag; int* p; };\n"
        "static const struct Item it0 __attribute__((section(\"pack_it\"), used)) = { 1, \"one\", &ord_before };\n"
        "static const struct Item it1 __attribute__((section(\"pack_it\"), used)) = { 2, \"two\", &ord_after };\n"
        "extern const struct Item __start_pack_it[];\n"
        "extern const struct Item __stop_pack_it[];\n"
        "static int local_sec_fn(int v) {\n"
        "    static int loc_in_sec __attribute__((section(\"mloc\"))) = 70;\n"
        "    loc_in_sec += v;\n"
        "    return loc_in_sec;\n"
        "}\n"
        "int main(void) {\n"
        "    long n = __stop_pack_it - __start_pack_it;\n"
        "    int sum = ord_before + ord_after + ord_after_alias + big_moved[0] + big_moved[65535] +\n"
        "              big_moved_alias[65535] + ro_moved[0] + ro_moved[32767] + bss_before + bss_after +\n"
        "              bss_moved[0] + bss_moved[32767] + *moved_ptrs[0] + *moved_ptrs[1] + *(unsigned char*)ord_to_moved +\n"
        "              local_sec_fn(5) + (((uintptr_t)&ord_after & 63u) == 0u ? 100 : -1000);\n"
        "    printf(\"%ld %d %s %s %d %s %d %s\\n\", n, sum, s_before, s_after,\n"
        "           __start_pack_it[0].k, __start_pack_it[0].tag, __start_pack_it[1].k, __start_pack_it[1].tag);\n"
        "    return 0;\n"
        "}\n";
    if (ok)
    {
        ok = wf_write_text(src, complex_src);
        for (uint32_t d = 0u; d < 3u && ok; d += 1u)
        {
            char* av_cc[] = { (char*)cfg->wf_cc_bin, "-w", "-std=gnu17", "-c", src, "-o", obj[d], NULL };
            char* av_opt[] = { (char*)cfg->wf_opt_cc_bin, "-w", "-std=gnu17", "-O2", "-c", src, "-o", obj[d], NULL };
            char* av_cl[] = { (char*)cfg->clang_bin, "-w", "-std=gnu17", "-O2", "-c", src, "-o", obj[d], NULL };
            char** av = d == 0u ? av_cc : d == 1u ? av_opt : av_cl;
            char* ld[] = { obj[d], "-o", exe[d], NULL };
            ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
                 wf_opt_run_to(exe[d], cfg->tmp_dir, out[d]) == 0;
            if (ok && d < 2u)
            {
                uint64_t dsz = 0u, rsz = 0u, bsz = 0u, al = 0u;
                uint32_t ty = 0u;
                ok = wf_opt_elf_sec_info(obj[d], ".data", &dsz, &ty, &al) && dsz < 1024u &&
                     wf_opt_elf_sec_info(obj[d], ".rodata", &rsz, &ty, &al) && rsz < 1024u &&
                     wf_opt_elf_sec_info(obj[d], ".bss", &bsz, &ty, &al) && bsz < 1024u;
                if (!ok)
                {
                    fprintf(stderr, "[self] FAIL: #6590 compaction (%u): .data=%llu .rodata=%llu .bss=%llu\n", d,
                            (unsigned long long)dsz, (unsigned long long)rsz, (unsigned long long)bsz);
                }
                if (ok)
                {
                    char* oc[] = { (char*)cfg->wf_objcheck_bin, obj[d], NULL };
                    ok = wf_run_proc(oc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
                }
            }
        }
        ok = ok && wf_files_equal(out[0], out[2]) && wf_files_equal(out[1], out[2]);
    }

    // 3. No-match stress case from #6590: 256 .bss.marks + 65536 .data pointer relocations.
    static char gen_buf[1048576];
    if (ok)
    {
        size_t pos = (size_t)snprintf(gen_buf, sizeof(gen_buf), "int target = 3;\n");
        for (uint32_t i = 0u; i < 256u; i += 1u)
        {
            pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                    "int marker_%u __attribute__((section(\".bss.marks\")));\n", i);
        }
        pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "int* items[65536] = {\n");
        for (uint32_t i = 0u; i < 65536u && pos + 32u < sizeof(gen_buf); i += 1u)
        {
            pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "&target,%c", (i & 15u) == 15u ? '\n' : ' ');
        }
        (void)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                       "};\nint main(void) { return *items[0] != 3 || *items[65535] != 3 || marker_0 != 0 || marker_255 != 0; }\n");
        ok = wf_write_text(src, gen_buf);
        for (uint32_t d = 0u; d < 2u && ok; d += 1u)
        {
            char* av_cc[] = { (char*)cfg->wf_cc_bin, "-w", "-std=gnu17", "-c", src, "-o", obj[d], NULL };
            char* av_opt[] = { (char*)cfg->wf_opt_cc_bin, "-w", "-std=gnu17", "-O2", "-c", src, "-o", obj[d], NULL };
            char* ld[] = { obj[d], "-o", exe[d], NULL };
            uint64_t bsz = 999u, rsz = 0u, msz = 0u, al = 0u;
            uint32_t bty = 0u, rty = 0u, mty = 0u;
            ok = wf_run_proc(d == 0u ? av_cc : av_opt, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_opt_elf_sec_info(obj[d], ".bss", &bsz, &bty, &al) && bsz == 0u &&
                 wf_opt_elf_sec_info(obj[d], ".bss.marks", &msz, &mty, &al) && mty == SHT_NOBITS && msz == 1024u &&
                 wf_opt_elf_sec_info(obj[d], ".rela.data", &rsz, &rty, &al) && rsz == 65536u * sizeof(Elf64_Rela) &&
                 wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
                 wf_opt_run_to(exe[d], cfg->tmp_dir, out[d]) == 0;
        }
    }

    // 4. 32 deterministic random units mixing ordinary & named-section objects, strings, pointers, alignments, aliases.
    uint32_t rng = UINT32_C(0x6590DA7A);
    const uint32_t nrand = 32u;
    const char* const sec_names[5] = { "nsec_a", "nsec_b", ".data.nsec_c", ".rodata.nsec_d", ".bss.nsec_e" };
    for (uint32_t u = 0u; u < nrand && ok; u += 1u)
    {
        size_t pos = (size_t)snprintf(gen_buf, sizeof(gen_buf), "#include <stdio.h>\n#include <stdint.h>\n");
        const uint32_t nobj = 8u + (wf_opt_sec_rng(&rng) % 12u);
        uint32_t kinds[20];
        uint32_t sizes[20];
        uint32_t aligns[20];
        uint32_t moved_big_bytes = 0u;
        for (uint32_t i = 0u; i < nobj; i += 1u)
        {
            const uint32_t r = wf_opt_sec_rng(&rng);
            kinds[i] = r % 7u; // 0: ord data, 1: moved data, 2: moved big data, 3: ord rodata str, 4: moved rodata, 5: ord bss, 6: moved bss
            sizes[i] = kinds[i] == 2u ? (4096u + (r % 3u) * 4096u) : (1u + ((r >> 4) % 40u));
            aligns[i] = (r & 0x100u) != 0u ? 64u : ((r & 0x200u) != 0u ? 32u : 0u);
            char abuf[48];
            if (aligns[i] != 0u)
            {
                snprintf(abuf, sizeof(abuf), ", aligned(%u)", aligns[i]);
            }
            else
            {
                abuf[0] = '\0';
            }
            if (kinds[i] == 0u)
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                        "unsigned char o_%u[%u]%s = { %u, [%u] = %u };\n",
                                        i, sizes[i], aligns[i] != 0u ? (aligns[i] == 64u ? " __attribute__((aligned(64)))" : " __attribute__((aligned(32)))") : "",
                                        (i * 7u + 1u) & 255u, sizes[i] - 1u, (i * 13u + 3u) & 255u);
            }
            else if (kinds[i] == 1u || kinds[i] == 2u)
            {
                if (kinds[i] == 2u)
                {
                    moved_big_bytes += sizes[i];
                }
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                        "unsigned char o_%u[%u] __attribute__((section(\"%s\")%s)) = { %u, [%u] = %u };\n",
                                        i, sizes[i], (r & 1u) != 0u ? sec_names[0] : sec_names[2], abuf,
                                        (i * 11u + 5u) & 255u, sizes[i] - 1u, (i * 17u + 9u) & 255u);
            }
            else if (kinds[i] == 3u)
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                        "const char* o_%u = \"str_%u_%u\";\n", i, u, i);
            }
            else if (kinds[i] == 4u)
            {
                const char* const ro_name = (r & 0x400u) != 0u ? sec_names[1] : sec_names[3];
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                        "const unsigned char o_%u[%u] __attribute__((section(\"%s\")%s)) = { %u, [%u] = %u };\n",
                                        i, sizes[i], ro_name, abuf, (i * 5u + 2u) & 255u, sizes[i] - 1u, (i * 19u + 7u) & 255u);
            }
            else if (kinds[i] == 5u)
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                        "unsigned char o_%u[%u]%s;\n", i, sizes[i],
                                        aligns[i] != 0u ? (aligns[i] == 64u ? " __attribute__((aligned(64)))" : " __attribute__((aligned(32)))") : "");
            }
            else
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                        "unsigned char o_%u[%u] __attribute__((section(\"%s\")%s));\n", i, sizes[i], sec_names[4], abuf);
            }
        }
        // Add cross-section pointer tables (one ordinary, one moved) pointing to all objects.
        pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "const void* ord_ptrs[%u] = { ", nobj);
        for (uint32_t i = 0u; i < nobj; i += 1u)
        {
            pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "%s(const void*)&o_%u", i != 0u ? ", " : "", i);
        }
        pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, " };\nconst void* mov_ptrs[%u] __attribute__((section(\"nsec_ptrs\"))) = { ", nobj);
        for (uint32_t i = 0u; i < nobj; i += 1u)
        {
            pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "%s(const void*)&o_%u", i != 0u ? ", " : "", nobj - 1u - i);
        }
        pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                " };\nint main(void) {\n"
                                "    unsigned long long h = 1469598103934665603ULL;\n");
        for (uint32_t i = 0u; i < nobj; i += 1u)
        {
            if (kinds[i] == 3u)
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                        "    for (const char* p = o_%u; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211ULL;\n"
                                        "    if (ord_ptrs[%u] != (const void*)&o_%u || mov_ptrs[%u] != (const void*)&o_%u) return 10;\n",
                                        i, i, i, nobj - 1u - i, i);
            }
            else
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                        "    h = (h ^ o_%u[0]) * 1099511628211ULL;\n"
                                        "    h = (h ^ o_%u[%u]) * 1099511628211ULL;\n"
                                        "    if (ord_ptrs[%u] != (const void*)&o_%u || mov_ptrs[%u] != (const void*)&o_%u) return 11;\n",
                                        i, i, sizes[i] - 1u, i, i, nobj - 1u - i, i);
                if (aligns[i] != 0u)
                {
                    pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                            "    if (((uintptr_t)&o_%u & %uu) != 0u) return 12;\n", i, aligns[i] - 1u);
                }
            }
        }
        (void)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "    printf(\"%%llx\\n\", h);\n    return 0;\n}\n");
        ok = wf_write_text(src, gen_buf);
        for (uint32_t d = 0u; d < 3u && ok; d += 1u)
        {
            char* av_cc[] = { (char*)cfg->wf_cc_bin, "-w", "-std=gnu17", "-c", src, "-o", obj[d], NULL };
            char* av_opt[] = { (char*)cfg->wf_opt_cc_bin, "-w", "-std=gnu17", "-O2", "-c", src, "-o", obj[d], NULL };
            char* av_cl[] = { (char*)cfg->clang_bin, "-w", "-std=gnu17", "-O2", "-c", src, "-o", obj[d], NULL };
            char** av = d == 0u ? av_cc : d == 1u ? av_opt : av_cl;
            char* ld[] = { obj[d], "-o", exe[d], NULL };
            ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
                 wf_opt_run_to(exe[d], cfg->tmp_dir, out[d]) == 0;
            if (ok && d < 2u && moved_big_bytes != 0u)
            {
                uint64_t dsz = 0u, al = 0u;
                uint32_t ty = 0u;
                ok = wf_opt_elf_sec_info(obj[d], ".data", &dsz, &ty, &al) && dsz < 4096u;
                if (!ok)
                {
                    fprintf(stderr, "[self] FAIL: #6590 random unit %u driver %u kept .data=%llu (moved=%u)\n",
                            u, d, (unsigned long long)dsz, moved_big_bytes);
                }
            }
            if (ok && d < 2u)
            {
                char* oc[] = { (char*)cfg->wf_objcheck_bin, obj[d], NULL };
                ok = wf_run_proc(oc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
            }
        }
        ok = ok && wf_files_equal(out[0], out[2]) && wf_files_equal(out[1], out[2]);
    }

    if (ok)
    {
        printf("  [self] named data sections (#6590): 1 MiB payload, 64K reloc stress, cross-section/alias/pack, and %u random units match clang with compacted .data/.rodata/.bss PASS\n", nrand);
    }
    else
    {
        fprintf(stderr, "[self] FAIL: named data sections (#6590)\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// Structures that go straight to where they are needed (#6086) and promote into registers (#6315). opt/exec/struct_copies.c has 35
// kinds, whose uses print what clang's code does. After aggregate promotion, read_at, through, put and whole all store general
// registers to the frame 0 times, and whole keeps its 32-byte vectors whole. With --opt-strict no function falls back.
static bool wf_opt_struct_copies(const WfGateCfg* cfg)
{
    static const char* const levels[3] = { "-O1", "-O2", "-O3" };
    static const char* const functions[4] = { "read_at", "through", "put", "whole" };
    static const uint32_t wanted[4] = { 0u, 0u, 0u, 0u };
    char src[PATH_MAX], obj[PATH_MAX], exe[PATH_MAX], want[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/struct_copies.c", cfg->repo);
    snprintf(obj, sizeof(obj), "%s/opt_struct_copies.o", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/opt_struct_copies", cfg->tmp_dir);
    snprintf(want, sizeof(want), "%s/opt_struct_copies.want", cfg->tmp_dir);
    snprintf(out, sizeof(out), "%s/opt_struct_copies.out", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_struct_copies.log", cfg->tmp_dir);
    char* cc[] = { (char*)cfg->clang_bin, "-std=gnu17", "-O1", "-c", src, "-o", obj, NULL };
    char* ld[] = { obj, "-o", exe, NULL };
    bool ok = wf_run_proc(cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, want) == 0;
    for (uint32_t l = 0u; l < 3u && ok; l += 1u)
    {
        char* av[] = { (char*)cfg->wf_opt_cc_bin, "-std=gnu17", (char*)levels[l], "--opt-strict", "--opt-verify", "-c", src, "-o", obj, NULL };
        (void)unlink(obj);
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u);
        if (ok && (wf_opt_run_to(exe, cfg->tmp_dir, out) != 0 || !wf_files_equal(want, out)))
        {
            fprintf(stderr, "[self] FAIL: opt/exec/struct_copies.c %s doesn't print what clang's code does\n", levels[l]);
            ok = false;
        }
        for (uint32_t f = 0u; f < 4u && ok; f += 1u)
        {
            const bool vectors = f == 3u;
            uint32_t stores = 0u;
            uint32_t wide = 0u;
            uint32_t bytes = 0u;
            ok = wf_opt_frame_use(cfg, obj, functions[f], &stores, &wide, &bytes) && stores == wanted[f] && (wide != 0u) == vectors;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/struct_copies.c %s: %s stores general registers to the frame %u times, not %u, and uses vector registers %u times, which it %s\n",
                        levels[l], functions[f], stores, wanted[f], wide, vectors ? "should" : "shouldn't");
            }
        }
    }
    if (ok)
    {
        printf("  [self] structures promote into registers and move whole (#6086, #6315): 35 kinds in opt/exec/struct_copies.c print what clang's code does at -O1 to -O3 with 0 frame stores PASS\n");
    }
    else
    {
        fprintf(stderr, "[self] FAIL: opt/exec/struct_copies.c with buster-opt --opt-strict --opt-verify:\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// Appends to WRONG the callers in OBJ whose names say something else than its calls, by their LETTER-th letter: `c` for a call of f_NAME, `b`
// for its body. And the static functions f_NAME that have code although nothing in OBJ refers to them.
static bool wf_opt_inline_letters(const WfGateCfg* cfg, const char* obj, const char* log, uint32_t letter, uint32_t* callers, char* wrong, size_t cap)
{
    WfFxLines symbols = wf_fx_view(obj, WF_FX_KINDS);
    WfFxLines calls = wf_opt_inline_calls(cfg, obj, log);
    const bool ok = symbols.ok && calls.ok;
    size_t used = 0u;
    *callers = 0u;
    for (uint32_t i = 0u; i < symbols.count && ok; i += 1u)
    {
        char name[128] = "", want[2][300], kind = 0;
        (void)sscanf(symbols.line[i], "%127s %c", name, &kind);
        const bool caller = strspn(name, "bc") == 4u && name[4] == '_';
        const bool own = strncmp(name, "f_", 2u) == 0 && kind == 't' && strcmp(name, "f_in_table") != 0;
        const size_t length = strlen(name);
        snprintf(want[0], sizeof(want[0]), "%s f_%s", name, caller ? name + 5 : "");
        snprintf(want[1], sizeof(want[1]), "&%s", name);
        bool found = false;
        for (uint32_t c = 0u; c < calls.count && !found; c += 1u)
        {
            const char* const callee = strchr(calls.line[c], ' ');
            found = caller ? strcmp(calls.line[c], want[0]) == 0 : callee != NULL && (strcmp(callee + 1, name) == 0 || strcmp(callee + 1, want[1]) == 0);
        }
        const bool right = caller ? found == (name[letter] == 'c') : !own || found;
        *callers += caller ? 1u : 0u;
        used += !right && used + length + 2u <= cap ? (size_t)snprintf(wrong + used, cap - used, " %s", name) : 0u;
    }
    wf_fx_free(&calls);
    wf_fx_free(&symbols);
    return ok && *callers != 0u;
}

// How many callers opt/exec/inline_small.c, which is SRC, defines, each at the start of a line. 0 if it can't be read.
static uint32_t wf_opt_inline_callers(const char* src)
{
    FILE* const fp = fopen(src, "r");
    char line[1024];
    uint32_t count = 0u;
    while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
    {
        count += strncmp(line, "U ", 2u) == 0 && strspn(line + 2u, "bc") == 4u && line[6] == '_' ? 1u : 0u;
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
    return count;
}

// Which calls of ordinary functions take the body (#6090). The callers in opt/exec/inline_small.c say it in their names, with a letter for each
// of the four groups of options here. With PLANTED two of them say the wrong thing, which must be found, and another one is missing. Without it
// only these two are.
static bool wf_opt_inline_small(const WfGateCfg* cfg)
{
    static const struct
    {
        const char* level;
        const char* option;
        uint32_t letter;
        uint32_t missing;
        const char* wrong;
    } builds[8] = {
        { "-O1", "-finline", 0u, 2u, "" },
        { "-Os", "-finline", 0u, 2u, "" },
        { "-Oz", "-finline", 0u, 2u, "" },
        { "-O2", "-finline", 1u, 2u, "" },
        { "-O3", "-finline", 1u, 2u, "" },
        { "-O2", "-fno-inline", 2u, 2u, "" },
        { "-O2", "-fno-inline-functions", 3u, 2u, "" },
        { "-O2", "-DPLANTED", 1u, 1u, " bbcc_planted_call cccc_planted_body" },
    };
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/inline_small.c", cfg->repo);
    snprintf(obj, sizeof(obj), "%s/opt_inline_small.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_inline_small.log", cfg->tmp_dir);
    const uint32_t defined = wf_opt_inline_callers(src);
    uint32_t callers = 0u;
    bool ok = true;
    for (uint32_t b = 0u; b < 8u && ok; b += 1u)
    {
        char* av[] = { (char*)cfg->wf_opt_cc_bin, "-std=gnu17", "-w", "-DOBJECT", (char*)builds[b].level, (char*)builds[b].option, "--opt-strict", "--opt-verify", "-c", src, "-o", obj, NULL };
        char wrong[1024] = "";
        uint32_t stores = 0u, wide = 0u, one = 0u, eight = 0u;
        (void)unlink(obj);
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_opt_inline_letters(cfg, obj, log, builds[b].letter, &callers, wrong, sizeof(wrong)) &&
             wf_opt_frame_use(cfg, obj, "frame_one", &stores, &wide, &one) && wf_opt_frame_use(cfg, obj, "frame_eight", &stores, &wide, &eight);
        const bool shared = builds[b].letter != 1u || (one != 0u && one == eight);
        if (ok && (strcmp(wrong, builds[b].wrong) != 0 || !shared || callers + builds[b].missing != defined))
        {
            fprintf(stderr, "[self] FAIL: opt/exec/inline_small.c %s %s: the functions whose calls or code aren't what the names say are:%s; they should be:%s. The frames of one and of "
                            "eight bodies have %u and %u bytes. The object has %u of the %u callers, and %u should be missing\n",
                    builds[b].level, builds[b].option, wrong, builds[b].wrong, one, eight, callers, defined, builds[b].missing);
            ok = false;
        }
    }
    if (ok)
    {
        printf("  [self] which calls of ordinary functions take the body (#6090): %u callers in opt/exec/inline_small.c have the calls that they should with seven sets of options, "
               "eight bodies need the frame of one, and two planted callers and a missing one are found PASS\n", defined - 2u);
    }
    else
    {
        fprintf(stderr, "[self] FAIL: opt/exec/inline_small.c with buster-opt --opt-strict --opt-verify:\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// Unified aggregate & non-escaping scalar promotion (#6315, #5759): opt/exec/promote.c matches clang at -O1..-O3
// with -fno-strict-aliasing on both arms (for deliberate #5759 pointer-cast punning) and --opt-strict --opt-verify,
// and str8_size_only / str8_skip / pun_fp_bits / char3_rot / float2_add / int3_step emit 0 general-register frame stores.
static bool wf_opt_promote_gate(const WfGateCfg* cfg)
{
    static const char* const levels[3] = { "-O1", "-O2", "-O3" };
    static const char* const zero_frame_fns[8] = {
        "str8_size_only", "str8_skip", "pun_fp_bits", "union_fp_bits",
        "pun_u32_to_i32", "char3_rot", "float2_add",  "int3_step",
    };
    char src[PATH_MAX], obj[PATH_MAX], exe[PATH_MAX], want[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/promote.c", cfg->repo);
    snprintf(obj, sizeof(obj), "%s/opt_promote.o", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/opt_promote", cfg->tmp_dir);
    snprintf(want, sizeof(want), "%s/opt_promote.want", cfg->tmp_dir);
    snprintf(out, sizeof(out), "%s/opt_promote.out", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_promote.log", cfg->tmp_dir);
    char* cc[] = { (char*)cfg->clang_bin, "-std=gnu17", "-fno-strict-aliasing", "-O1", "-c", src, "-o", obj, NULL };
    char* ld[] = { obj, "-o", exe, NULL };
    bool ok = wf_run_proc(cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, want) == 0;
    for (uint32_t l = 0u; l < 3u && ok; l += 1u)
    {
        char* av[] = { (char*)cfg->wf_opt_cc_bin, "-std=gnu17", "-fno-strict-aliasing", (char*)levels[l], "--opt-strict", "--opt-verify", "-c", src, "-o", obj, NULL };
        (void)unlink(obj);
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u);
        if (ok && (wf_opt_run_to(exe, cfg->tmp_dir, out) != 0 || !wf_files_equal(want, out)))
        {
            fprintf(stderr, "[self] FAIL: opt/exec/promote.c %s doesn't print what clang's code does\n", levels[l]);
            ok = false;
        }
        for (uint32_t f = 0u; f < 8u && ok; f += 1u)
        {
            uint32_t stores = 0u;
            uint32_t wide = 0u;
            uint32_t bytes = 0u;
            ok = wf_opt_frame_use(cfg, obj, zero_frame_fns[f], &stores, &wide, &bytes) && stores == 0u;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/promote.c %s: %s stores general registers to the frame %u times, expected 0\n",
                        levels[l], zero_frame_fns[f], stores);
            }
        }
    }
    if (ok)
    {
        printf("  [self] unified aggregate and scalar promotion (#6315, #5759): opt/exec/promote.c matches clang (-fno-strict-aliasing) at -O1 to -O3 with independent bit checks and 0 frame stores on 8 ABI/punning functions PASS\n");
    }
    else
    {
        fprintf(stderr, "[self] FAIL: opt/exec/promote.c with buster-opt --opt-strict --opt-verify:\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// Two stages may share memory once the first is done with it (WfEngine.const_stack). values/many_waiting.c needs an index of the functions that wait
// from 64 on, and values/kept_sizes.c reads lists of parameters again whose sizes are computed meanwhile. CC and OPT, which may be NULL, compile both;
// the programs must print what clang's do. The sanitizers' drivers fill the memory with garbage where the first stage's time ends.
static bool wf_opt_shared_memory(const WfGateCfg* cfg, const char* tag, const char* cc, const char* opt, const char* const* env, uint32_t env_count)
{
    static const char* const units[][2] = {
        { "many_waiting", "-DWAITING=63" }, { "many_waiting", "-DWAITING=64" }, { "many_waiting", "-DWAITING=65" }, { "many_waiting", "-DWAITING=81" }, { "kept_sizes", "-w" },
    };
    static const char* const levels[] = { "-w", "-O0", "-O1", "-O2" }; // the first is buster-cc's, which has no levels
    bool ok = true;
    for (uint32_t u = 0u; u < sizeof(units) / sizeof(units[0]) && ok; u += 1u)
    {
        char src[PATH_MAX], main_c[PATH_MAX], main_o[PATH_MAX], obj[PATH_MAX], exe[PATH_MAX], want[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
        snprintf(src, sizeof(src), "%.3000s/src/samples/compiler/values/%s.c", cfg->repo, units[u][0]);
        snprintf(main_c, sizeof(main_c), "%.3000s/src/samples/compiler/values/%s_main.c", cfg->repo, units[u][0]);
        snprintf(main_o, sizeof(main_o), "%.3000s/%s_shared_main.o", cfg->tmp_dir, tag);
        snprintf(obj, sizeof(obj), "%.3000s/%s_shared.o", cfg->tmp_dir, tag);
        snprintf(exe, sizeof(exe), "%.3000s/%s_shared", cfg->tmp_dir, tag);
        snprintf(want, sizeof(want), "%.3000s/%s_shared.want", cfg->tmp_dir, tag);
        snprintf(out, sizeof(out), "%.3000s/%s_shared.out", cfg->tmp_dir, tag);
        snprintf(log, sizeof(log), "%.3000s/%s_shared.log", cfg->tmp_dir, tag);
        char* harness[] = { (char*)cfg->clang_bin, "-w", "-c", main_c, "-o", main_o, NULL };
        char* reference[] = { (char*)cfg->clang_bin, "-w", (char*)units[u][1], "-c", src, "-o", obj, NULL };
        char* ld[] = { obj, main_o, "-o", exe, NULL };
        ok = wf_run_proc(harness, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_run_proc(reference, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
             wf_link(cfg, ld, true, cfg->tmp_dir, log, 30u) && wf_opt_run_to(exe, cfg->tmp_dir, want) == 0;
        if (!ok)
        {
            fprintf(stderr, "[%s] FAIL: values/%s.c %s: clang doesn't make the program to compare with:\n", tag, units[u][0], units[u][1]);
            wf_print_file_tail(log, 2048u);
        }
        for (uint32_t l = 0u; l < sizeof(levels) / sizeof(levels[0]) && ok; l += 1u)
        {
            const char* const driver = l == 0u ? cc : opt;
            char* compile[] = { (char*)driver, "-w", (char*)levels[l], (char*)units[u][1], "-c", src, "-o", obj, NULL };
            (void)unlink(obj);
            ok = driver == NULL || (wf_run_proc(compile, cfg->tmp_dir, NULL, log, log, env, env_count, 60u) == 0 && wf_link(cfg, ld, true, cfg->tmp_dir, log, 30u) &&
                                    wf_opt_run_to(exe, cfg->tmp_dir, out) == 0 && wf_files_equal(want, out));
            if (!ok)
            {
                fprintf(stderr, "[%s] FAIL: values/%s.c %s, %s %s: it doesn't compile, link or print what clang's code does:\n", tag, units[u][0], units[u][1], driver, levels[l]);
                wf_print_file_tail(log, 2048u);
            }
        }
    }
    if (ok)
    {
        printf("  [%s] memory that two stages share: 63, 64, 65 and 81 functions that wait and lists of parameters with sizes%s PASS\n", tag, opt != NULL ? ", from buster-opt -O0 to -O2, too" : "");
    }
    return ok;
}

// Types and constant expressions (#4961) from the optimizing driver, whose known failures are buster-cc's but for a few.
static bool wf_opt_sema(const WfGateCfg* cfg)
{
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/opt_sema.log", cfg->tmp_dir);
    const bool ok = wf_wait_proc(wf_fx_start(cfg, "sema", cfg->wf_opt_cc_bin, "-O2", log, NULL, 0u, 300u)) == 0;
    if (ok)
    {
        printf("  [self] types and constant expressions (#4961) from buster-opt -O2 PASS\n");
        wf_print_file_lines(log, "self", "sema: ");
    }
    else
    {
        fprintf(stderr, "[self] FAIL: wf_gates --fixture sema with buster-opt -O2:\n");
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

// What a program's output can't show, or only by luck, is read back from the object: a prefetch's four hints and the lock of
// the 16-byte compare-exchange, whose threads may never meet.
static bool wf_opt_unseen(const WfGateCfg* cfg)
{
    static const char* const lines[] = { "prefetchnta (", "prefetcht2 (", "prefetcht1 (", "prefetcht0 (", "lock cmpxchg16b (" };
    const uint32_t count = sizeof(lines) / sizeof(lines[0]);
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX], cmd[PATH_MAX + 64], line[256];
    snprintf(src, sizeof(src), "%s/opt_unseen.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/opt_unseen.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_unseen.log", cfg->tmp_dir);
    snprintf(cmd, sizeof(cmd), "objdump -d --no-show-raw-insn '%s'", obj);
    char* av[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "-c", src, "-o", obj, NULL };
    uint32_t seen = 0u;
    if (wf_write_text(src, "void f(const char* p) { __builtin_prefetch(p, 0, 0); __builtin_prefetch(p, 0, 1); __builtin_prefetch(p, 0, 2); __builtin_prefetch(p); }\n"
                           "_Bool g(__int128* p, __int128* e, __int128 d) { return __atomic_compare_exchange_n(p, e, d, 0, 5, 5); }\n") &&
        wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0)
    {
        FILE* const fp = popen(cmd, "r");
        while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
        {
            seen += seen < count && strstr(line, lines[seen]) != NULL ? 1u : 0u;
        }
        seen = fp != NULL && pclose(fp) == 0 ? seen : 0u;
    }
    if (seen != count)
    {
        fprintf(stderr, "[self] FAIL: buster-opt -O2 must make __builtin_prefetch's four localities and a 16-byte compare-exchange \"%s\" and so on, in that order; missing \"%s\":\n",
                lines[0], lines[seen]);
        wf_print_file_tail(log, 2048u);
    }
    return seen == count;
}

// 16-byte __atomic_* value builtins (other than cmpxchg) must call libatomic's *_16 entry points on both drivers (#6679).
static bool wf_opt_atomic16_calls(const WfGateCfg* cfg)
{
    static const char* const syms[] = {
        "__atomic_load_16-",
        "__atomic_store_16-",
        "__atomic_exchange_16-",
        "__atomic_fetch_add_16-",
        "__atomic_fetch_add_16-",
        "__atomic_fetch_sub_16-",
        "__atomic_fetch_sub_16-",
        "__atomic_fetch_or_16-",
        "__atomic_fetch_and_16-",
        "__atomic_fetch_xor_16-",
    };
    const uint32_t count = sizeof(syms) / sizeof(syms[0]);
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX], cmd[PATH_MAX + 64], line[256];
    snprintf(src, sizeof(src), "%s/opt_atomic16.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/opt_atomic16.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_atomic16.log", cfg->tmp_dir);
    snprintf(cmd, sizeof(cmd), "objdump -dr --no-show-raw-insn '%s'", obj);
    const bool wrote = wf_write_text(src,
                                     "typedef unsigned __int128 U;\n"
                                     "U f0(const U* p) { return __atomic_load_n(p, 5); }\n"
                                     "void f1(U* p, U v) { __atomic_store_n(p, v, 5); }\n"
                                     "U f2(U* p, U v) { return __atomic_exchange_n(p, v, 5); }\n"
                                     "U f3(U* p, U v) { return __atomic_fetch_add(p, v, 5); }\n"
                                     "U f4(U* p, U v) { return __atomic_add_fetch(p, v, 5); }\n"
                                     "U f5(U* p, U v) { return __atomic_fetch_sub(p, v, 5); }\n"
                                     "U f6(U* p, U v) { return __atomic_sub_fetch(p, v, 5); }\n"
                                     "U f7(U* p, U v) { return __atomic_fetch_or(p, v, 5); }\n"
                                     "U f8(U* p, U v) { return __atomic_fetch_and(p, v, 5); }\n"
                                     "U f9(U* p, U v) { return __atomic_fetch_xor(p, v, 5); }\n");
    bool ok = wrote;
    for (uint32_t d = 0u; d < 2u && ok; d += 1u)
    {
        char* av_cc[] = { (char*)cfg->wf_cc_bin, "-c", src, "-o", obj, NULL };
        char* av_opt[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "-c", src, "-o", obj, NULL };
        uint32_t seen = 0u;
        if (wf_run_proc(d == 0u ? av_cc : av_opt, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0)
        {
            FILE* const fp = popen(cmd, "r");
            while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
            {
                seen += seen < count && strstr(line, "R_X86_64_") != NULL && strstr(line, syms[seen]) != NULL ? 1u : 0u;
            }
            seen = fp != NULL && pclose(fp) == 0 ? seen : 0u;
        }
        if (seen != count)
        {
            fprintf(stderr, "[self] FAIL: %s must emit libatomic *_16 calls for 16-byte __atomic_* builtins; missing \"%s\":\n",
                    d == 0u ? "buster-cc" : "buster-opt -O2 --opt-strict", syms[seen]);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }
    return ok;
}

// Volatile memory-order and weak arguments in __atomic_* builtins must emit their loads on both drivers (#6675).
static bool wf_opt_atomic_vol_args(const WfGateCfg* cfg)
{
    static const char* const src_text =
        "volatile int vmo = 0;\n"
        "volatile unsigned char vwk = 0;\n"
        "int f_load(int* p) { return __atomic_load_n(p, vmo); }\n"
        "void f_store(int* p, int v) { __atomic_store_n(p, v, vmo); }\n"
        "int f_rmw(int* p, int v) { return __atomic_fetch_add(p, v, vmo); }\n"
        "_Bool f_cas(int* p, int* e, int d) { return __atomic_compare_exchange_n(p, e, d, vwk, vmo, vmo); }\n"
        "__attribute__((target(\"cx16\"))) _Bool f_cas16(__int128* p, __int128* e, __int128 d) { return __atomic_compare_exchange_n(p, e, d, vwk, vmo, vmo); }\n"
        "__int128 f_load16(__int128* p) { return __atomic_load_n(p, vmo); }\n"
        "void f_store16(__int128* p, __int128 v) { __atomic_store_n(p, v, vmo); }\n"
        "__int128 f_rmw16(__int128* p, __int128 v) { return __atomic_fetch_add(p, v, vmo); }\n";
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX], cmd[PATH_MAX + 64], line[256];
    snprintf(src, sizeof(src), "%s/opt_atomic_vol.c", cfg->tmp_dir);
    bool ok = wf_write_text(src, src_text);
    for (uint32_t d = 0u; d < 2u && ok; d += 1u)
    {
        const bool is_opt = d != 0u;
        snprintf(obj, sizeof(obj), "%s/opt_atomic_vol_%s.o", cfg->tmp_dir, is_opt ? "opt" : "cc");
        snprintf(log, sizeof(log), "%s/opt_atomic_vol_%s.log", cfg->tmp_dir, is_opt ? "opt" : "cc");
        char* av_cc[] = { (char*)cfg->wf_cc_bin, "-c", src, "-o", obj, NULL };
        char* av_opt[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "-c", src, "-o", obj, NULL };
        uint32_t mo_hits = 0u;
        uint32_t wk_hits = 0u;
        if (wf_run_proc(is_opt ? av_opt : av_cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0)
        {
            snprintf(cmd, sizeof(cmd), "objdump -dr '%s'", obj);
            FILE* const fp = popen(cmd, "r");
            while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
            {
                mo_hits += strstr(line, "R_X86_64_") != NULL && strstr(line, "vmo") != NULL ? 1u : 0u;
                wk_hits += strstr(line, "R_X86_64_") != NULL && strstr(line, "vwk") != NULL ? 1u : 0u;
            }
            ok = fp != NULL && pclose(fp) == 0 && mo_hits == 10u && wk_hits == 2u;
        }
        else
        {
            ok = false;
        }
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: %s dropped volatile memory-order/weak loads (vmo=%u/10, vwk=%u/2):\n",
                    is_opt ? "buster-opt -O2" : "buster-cc", mo_hits, wk_hits);
            wf_print_file_tail(log, 2048u);
        }
    }
    return ok;
}

// Under-aligned atomic objects (align < size) must call libatomic on both drivers, aligned ones stay inline,
// and volatile trailing arguments on all 15 named __atomic_* builtins must not be dropped (#5565, #6675).
static bool wf_opt_atomic_align_and_vol(const WfGateCfg* cfg)
{
    static const char* const align_src =
        "struct C8 { char c[8]; };\n"
        "struct __attribute__((aligned(8))) C8A { char c[8]; };\n"
        "typedef int u32_1 __attribute__((aligned(1)));\n"
        "typedef __int128 i128_8 __attribute__((aligned(8)));\n"
        "void f_c8_l(struct C8* p, struct C8* r) { __atomic_load(p, r, 5); }\n"
        "void f_c8_s(struct C8* p, struct C8* v) { __atomic_store(p, v, 5); }\n"
        "void f_c8_x(struct C8* p, struct C8* v, struct C8* r) { __atomic_exchange(p, v, r, 5); }\n"
        "_Bool f_c8_cx(struct C8* p, struct C8* e, struct C8* d) { return __atomic_compare_exchange(p, e, d, 0, 5, 5); }\n"
        "int f_u32_l(u32_1* p) { return __atomic_load_n(p, 5); }\n"
        "void f_u32_s(u32_1* p, int v) { __atomic_store_n(p, v, 5); }\n"
        "int f_u32_x(u32_1* p, int v) { return __atomic_exchange_n(p, v, 5); }\n"
        "_Bool f_u32_cx(u32_1* p, int* e, int d) { return __atomic_compare_exchange_n(p, e, d, 0, 5, 5); }\n"
        "int f_u32_fa(u32_1* p, int v) { return __atomic_fetch_add(p, v, 5); }\n"
        "int f_u32_af(u32_1* p, int v) { return __atomic_and_fetch(p, v, 5); }\n"
        "__int128 f_i128_l(i128_8* p) { return __atomic_load_n(p, 5); }\n"
        "_Bool f_i128_cx(i128_8* p, __int128* e, __int128 d) { return __atomic_compare_exchange_n(p, e, d, 0, 5, 5); }\n";
    static const char* const aligned_src =
        "struct __attribute__((aligned(8))) C8A { char c[8]; };\n"
        "void g_l(struct C8A* p, struct C8A* r) { __atomic_load(p, r, 5); }\n"
        "void g_s(struct C8A* p, struct C8A* v) { __atomic_store(p, v, 5); }\n"
        "void g_x(struct C8A* p, struct C8A* v, struct C8A* r) { __atomic_exchange(p, v, r, 5); }\n"
        "_Bool g_cx(struct C8A* p, struct C8A* e, struct C8A* d) { return __atomic_compare_exchange(p, e, d, 0, 5, 5); }\n";
    static const char* const vol_src =
        "struct C8 { char c[8]; };\n"
        "struct S12 { int a, b, c; };\n"
        "volatile int vmo = 5;\n"
        "volatile unsigned char vwk = 0;\n"
        "void n_tf(void) { __atomic_thread_fence(vmo); }\n"
        "void n_sf(void) { __atomic_signal_fence(vmo); }\n"
        "_Bool n_tas(unsigned char* p) { return __atomic_test_and_set(p, vmo); }\n"
        "void n_clr(unsigned char* p) { __atomic_clear(p, vmo); }\n"
        "int n_af(int* p) { return __atomic_and_fetch(p, 1, vmo); }\n"
        "int n_fn(int* p) { return __atomic_fetch_nand(p, 1, vmo); }\n"
        "void n_gl(int* p, int* r) { __atomic_load(p, r, vmo); }\n"
        "void n_gs(int* p, int* v) { __atomic_store(p, v, vmo); }\n"
        "void n_gx(int* p, int* v, int* r) { __atomic_exchange(p, v, r, vmo); }\n"
        "_Bool n_gcx(int* p, int* e, int* d) { return __atomic_compare_exchange(p, e, d, vwk, vmo, vmo); }\n"
        "_Bool n_c8cx(struct C8* p, struct C8* e, struct C8* d) { return __atomic_compare_exchange(p, e, d, vwk, vmo, vmo); }\n"
        "_Bool n_s12cx(struct S12* p, struct S12* e, struct S12* d) { return __atomic_compare_exchange(p, e, d, vwk, vmo, vmo); }\n";
    static const char* const need_syms[14] = {
        "__atomic_load", "__atomic_store", "__atomic_exchange", "__atomic_compare_exchange",
        "__atomic_load", "__atomic_store", "__atomic_exchange", "__atomic_compare_exchange",
        "__atomic_load", "__atomic_compare_exchange", "__atomic_load", "__atomic_compare_exchange",
        "__atomic_load", "__atomic_compare_exchange",
    };
    char src1[PATH_MAX], src2[PATH_MAX], src3[PATH_MAX], obj[PATH_MAX], log[PATH_MAX], cmd[PATH_MAX + 64], line[256];
    snprintf(src1, sizeof(src1), "%s/opt_atomic_ua.c", cfg->tmp_dir);
    snprintf(src2, sizeof(src2), "%s/opt_atomic_al.c", cfg->tmp_dir);
    snprintf(src3, sizeof(src3), "%s/opt_atomic_nvol.c", cfg->tmp_dir);
    bool ok = wf_write_text(src1, align_src) && wf_write_text(src2, aligned_src) && wf_write_text(src3, vol_src);
    for (uint32_t d = 0u; d < 2u && ok; d += 1u)
    {
        const bool is_opt = d != 0u;
        const char* const drv = is_opt ? "buster-opt -O2 --opt-strict" : "buster-cc";
        snprintf(obj, sizeof(obj), "%s/opt_atomic_ua_%u.o", cfg->tmp_dir, d);
        snprintf(log, sizeof(log), "%s/opt_atomic_ua_%u.log", cfg->tmp_dir, d);
        char* av1_cc[] = { (char*)cfg->wf_cc_bin, "-c", src1, "-o", obj, NULL };
        char* av1_opt[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "-c", src1, "-o", obj, NULL };
        uint32_t seen = 0u;
        bool bad_16 = false;
        if (wf_run_proc(is_opt ? av1_opt : av1_cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0)
        {
            snprintf(cmd, sizeof(cmd), "objdump -dr '%s'", obj);
            FILE* const fp = popen(cmd, "r");
            while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
            {
                if (strstr(line, "cmpxchg16b") != NULL || strstr(line, "__atomic_load_16") != NULL)
                {
                    bad_16 = true;
                }
                seen += seen < 14u && strstr(line, "R_X86_64_") != NULL && strstr(line, need_syms[seen]) != NULL ? 1u : 0u;
            }
            ok = fp != NULL && pclose(fp) == 0 && seen == 14u && !bad_16;
        }
        else
        {
            ok = false;
        }
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: %s under-aligned atomics must call libatomic (seen=%u/14, bad_16=%d):\n", drv, seen, (int)bad_16);
            wf_print_file_tail(log, 2048u);
        }
        if (ok)
        {
            snprintf(obj, sizeof(obj), "%s/opt_atomic_al_%u.o", cfg->tmp_dir, d);
            snprintf(log, sizeof(log), "%s/opt_atomic_al_%u.log", cfg->tmp_dir, d);
            char* av2_cc[] = { (char*)cfg->wf_cc_bin, "-c", src2, "-o", obj, NULL };
            char* av2_opt[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "-c", src2, "-o", obj, NULL };
            uint32_t lib_hits = 0u;
            if (wf_run_proc(is_opt ? av2_opt : av2_cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0)
            {
                snprintf(cmd, sizeof(cmd), "objdump -dr '%s'", obj);
                FILE* const fp = popen(cmd, "r");
                while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
                {
                    lib_hits += strstr(line, "__atomic_") != NULL ? 1u : 0u;
                }
                ok = fp != NULL && pclose(fp) == 0 && lib_hits == 0u;
            }
            else
            {
                ok = false;
            }
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: %s aligned C8A should stay inline (lib_hits=%u):\n", drv, lib_hits);
                wf_print_file_tail(log, 2048u);
            }
        }
        if (ok)
        {
            snprintf(obj, sizeof(obj), "%s/opt_atomic_nvol_%u.o", cfg->tmp_dir, d);
            snprintf(log, sizeof(log), "%s/opt_atomic_nvol_%u.log", cfg->tmp_dir, d);
            char* av3_cc[] = { (char*)cfg->wf_cc_bin, "-c", src3, "-o", obj, NULL };
            char* av3_opt[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "-c", src3, "-o", obj, NULL };
            uint32_t mo_hits = 0u;
            uint32_t wk_hits = 0u;
            if (wf_run_proc(is_opt ? av3_opt : av3_cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0)
            {
                snprintf(cmd, sizeof(cmd), "objdump -dr '%s'", obj);
                FILE* const fp = popen(cmd, "r");
                while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
                {
                    mo_hits += strstr(line, "R_X86_64_") != NULL && strstr(line, "vmo") != NULL ? 1u : 0u;
                    wk_hits += strstr(line, "R_X86_64_") != NULL && strstr(line, "vwk") != NULL ? 1u : 0u;
                }
                ok = fp != NULL && pclose(fp) == 0 && mo_hits == 15u && wk_hits == 3u;
            }
            else
            {
                ok = false;
            }
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: %s dropped volatile args in named __atomic_* (vmo=%u/15, vwk=%u/3):\n", drv, mo_hits, wk_hits);
                wf_print_file_tail(log, 2048u);
            }
        }
    }
    return ok;
}

// 16-byte __sync_* builtins under -mcx16 emit lock cmpxchg16b without libatomic calls on both -O0 and -O2,
// match clang -O2 -mcx16 on every operation, and are refused without cx16 (#5565).
static bool wf_opt_sync16(const WfGateCfg* cfg)
{
    static const char* const src_text =
        "#include <inttypes.h>\n"
        "#include <stdint.h>\n"
        "#include <stdio.h>\n"
        "typedef unsigned __int128 U;\n"
        "typedef __int128 S;\n"
        "#define MK(h, l) (((U)(uint64_t)(h) << 64) | (U)(uint64_t)(l))\n"
        "static void pr(const char* tag, U v) { printf(\"%s %016\" PRIx64 \" %016\" PRIx64 \"\\n\", tag, (uint64_t)(v >> 64), (uint64_t)v); }\n"
        "__attribute__((noinline)) U f_fadd(U* p, U v) { return __sync_fetch_and_add(p, v); }\n"
        "__attribute__((noinline)) U f_addf(U* p, U v) { return __sync_add_and_fetch(p, v); }\n"
        "__attribute__((noinline)) U f_fsub(U* p, U v) { return __sync_fetch_and_sub(p, v); }\n"
        "__attribute__((noinline)) U f_subf(U* p, U v) { return __sync_sub_and_fetch(p, v); }\n"
        "__attribute__((noinline)) U f_for(U* p, U v) { return __sync_fetch_and_or(p, v); }\n"
        "__attribute__((noinline)) U f_orf(U* p, U v) { return __sync_or_and_fetch(p, v); }\n"
        "__attribute__((noinline)) U f_fand(U* p, U v) { return __sync_fetch_and_and(p, v); }\n"
        "__attribute__((noinline)) U f_andf(U* p, U v) { return __sync_and_and_fetch(p, v); }\n"
        "__attribute__((noinline)) U f_fxor(U* p, U v) { return __sync_fetch_and_xor(p, v); }\n"
        "__attribute__((noinline)) U f_xorf(U* p, U v) { return __sync_xor_and_fetch(p, v); }\n"
        "__attribute__((noinline)) U f_fnand(U* p, U v) { return __sync_fetch_and_nand(p, v); }\n"
        "__attribute__((noinline)) U f_nandf(U* p, U v) { return __sync_nand_and_fetch(p, v); }\n"
        "__attribute__((noinline)) _Bool f_bcas(U* p, U o, U n) { return __sync_bool_compare_and_swap(p, o, n); }\n"
        "__attribute__((noinline)) U f_vcas(U* p, U o, U n) { return __sync_val_compare_and_swap(p, o, n); }\n"
        "__attribute__((noinline)) U f_tas(U* p, U v) { return __sync_lock_test_and_set(p, v); }\n"
        "__attribute__((noinline)) void f_rel(U* p) { __sync_lock_release(p); }\n"
        "static volatile int live_sink;\n"
        "__attribute__((noinline)) static int live_g(int v) { live_sink += v; return v; }\n"
        "int main(void)\n"
        "{\n"
        "    U x = MK(0x1122334455667788ULL, 0xfffffffffffffff0ULL);\n"
        "    pr(\"fadd\", f_fadd(&x, MK(0x0000000100000002ULL, 0x20ULL)));\n"
        "    pr(\"addf\", f_addf(&x, MK(0x0000000000000005ULL, 0xffffffffffffffffULL)));\n"
        "    pr(\"fsub\", f_fsub(&x, MK(0x0000000000000003ULL, 0x30ULL)));\n"
        "    pr(\"subf\", f_subf(&x, MK(0x0000000000000001ULL, 0xfffffffffffffff5ULL)));\n"
        "    pr(\"for\", f_for(&x, MK(0xa50000000000005aULL, 0x0f0f0f0f0f0f0f0fULL)));\n"
        "    pr(\"orf\", f_orf(&x, MK(0x00ff00000000ff00ULL, 0x00000000000000f0ULL)));\n"
        "    pr(\"fand\", f_fand(&x, MK(0xff0fffff0fffffffULL, 0xf0f0f0f0f0f0f0ffULL)));\n"
        "    pr(\"andf\", f_andf(&x, MK(0x0f0f0f0f0f0f0f0fULL, 0x0f0f0f0f0f0f0f0fULL)));\n"
        "    pr(\"fxor\", f_fxor(&x, MK(0x123456789abcdef0ULL, 0xfedcba9876543210ULL)));\n"
        "    pr(\"xorf\", f_xorf(&x, MK(0x0102030405060708ULL, 0x0807060504030201ULL)));\n"
        "    pr(\"fnand\", f_fnand(&x, MK(0xaaaaaaaaaaaaaaaaULL, 0x5555555555555555ULL)));\n"
        "    pr(\"nandf\", f_nandf(&x, MK(0x0f0f0f0f0f0f0f0fULL, 0xf0f0f0f0f0f0f0f0ULL)));\n"
        "    U cur = x;\n"
        "    _Bool ok0 = f_bcas(&x, cur ^ 1u, MK(1ULL, 2ULL));\n"
        "    _Bool ok1 = f_bcas(&x, cur, MK(0xdeadbeefcafebabeULL, 0x0123456789abcdefULL));\n"
        "    U v0 = f_vcas(&x, cur, MK(3ULL, 4ULL));\n"
        "    U v1 = f_vcas(&x, MK(0xdeadbeefcafebabeULL, 0x0123456789abcdefULL), MK(0xfeedface11112222ULL, 0x3333444455556666ULL));\n"
        "    U t0 = f_tas(&x, MK(0x8888777766665555ULL, 0x4444333322221111ULL));\n"
        "    U t1 = x;\n"
        "    f_rel(&x);\n"
        "    printf(\"bc %d %d\\n\", (int)ok0, (int)ok1);\n"
        "    pr(\"v0\", v0);\n"
        "    pr(\"v1\", v1);\n"
        "    pr(\"t0\", t0);\n"
        "    pr(\"t1\", t1);\n"
        "    pr(\"rel\", x);\n"
        "    S sx = -(S)1;\n"
        "    S sr = __sync_add_and_fetch(&sx, (S)5, 99);\n"
        "    pr(\"signed\", (U)sr);\n"
        "    // Enclosing live values across calls inside operand 1 and operand 2 of 16-byte __sync_* (#6815).\n"
        "    S lx = 10;\n"
        "    int la = live_g(1), lb = live_g(2);\n"
        "    int lr1 = la + lb + (int)__sync_fetch_and_add(&lx, (S)live_g(3));\n"
        "    int lr2 = la + lb + (int)__sync_bool_compare_and_swap(&lx, (S)13, (S)live_g(20));\n"
        "    int lr3 = la + lb + (int)__sync_val_compare_and_swap(&lx, (S)live_g(20), (S)live_g(30));\n"
        "    printf(\"live %d %d %d %d %d\\n\", lr1, lr2, lr3, (int)lx, (int)live_sink);\n"
        "    return 0;\n"
        "}\n";
    char src[PATH_MAX], obj[PATH_MAX], exe_want[PATH_MAX], exe_got[PATH_MAX], out_want[PATH_MAX], out_got[PATH_MAX], log[PATH_MAX];
    char cmd[PATH_MAX + 64], line[256];
    snprintf(src, sizeof(src), "%s/opt_sync16.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/opt_sync16.o", cfg->tmp_dir);
    snprintf(exe_want, sizeof(exe_want), "%s/opt_sync16_want", cfg->tmp_dir);
    snprintf(exe_got, sizeof(exe_got), "%s/opt_sync16_got", cfg->tmp_dir);
    snprintf(out_want, sizeof(out_want), "%s/opt_sync16_want.out", cfg->tmp_dir);
    snprintf(out_got, sizeof(out_got), "%s/opt_sync16_got.out", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_sync16.log", cfg->tmp_dir);
    snprintf(cmd, sizeof(cmd), "objdump -dr --no-show-raw-insn '%s'", obj);
    bool ok = wf_write_text(src, src_text);
    char* av_ref[] = { (char*)cfg->clang_bin, "-O2", "-mcx16", "-w", src, "-o", exe_want, NULL };
    char* av_run_want[] = { exe_want, NULL };
    ok = ok && wf_run_proc(av_ref, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
         wf_run_proc(av_run_want, cfg->tmp_dir, NULL, out_want, log, NULL, 0u, 30u) == 0;
    for (uint32_t m = 0u; m < 4u && ok; m += 1u)
    {
        char* av_cc_cx16[] = { (char*)cfg->wf_cc_bin, "-mcx16", "-c", src, "-o", obj, NULL };
        char* av_cc_v2[] = { (char*)cfg->wf_cc_bin, "-march=x86-64-v2", "-c", src, "-o", obj, NULL };
        char* av_o0[] = { (char*)cfg->wf_opt_cc_bin, "-O0", "-mcx16", "-c", src, "-o", obj, NULL };
        char* av_o2[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "-mcx16", "--opt-strict", "--opt-verify", "-c", src, "-o", obj, NULL };
        char** const av = m == 0u ? av_cc_cx16 : (m == 1u ? av_cc_v2 : (m == 2u ? av_o0 : av_o2));
        const char* const label = m == 0u ? "buster-cc -mcx16" : (m == 1u ? "buster-cc -march=x86-64-v2" : (m == 2u ? "buster-opt -O0 -mcx16" : "buster-opt -O2 -mcx16"));
        char* av_link[] = { (char*)cfg->clang_bin, obj, "-o", exe_got, NULL };
        char* av_run_got[] = { exe_got, NULL };
        if (wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0)
        {
            fprintf(stderr, "[self] FAIL: %s failed on 16-byte __sync_*:\n", label);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
        else
        {
            uint32_t cx16_count = 0u;
            bool has_libatomic = false;
            FILE* const fp = popen(cmd, "r");
            while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
            {
                if (strstr(line, "cmpxchg16b") != NULL)
                {
                    cx16_count += 1u;
                }
                if (strstr(line, "__atomic_") != NULL || strstr(line, "__sync_") != NULL)
                {
                    has_libatomic = true;
                }
            }
            const bool dis_ok = fp != NULL && pclose(fp) == 0;
            if (!dis_ok || cx16_count < 16u || has_libatomic)
            {
                fprintf(stderr, "[self] FAIL: %s expected >=16 cmpxchg16b and no libatomic calls (got %u, libatomic=%d)\n",
                        label, cx16_count, has_libatomic ? 1 : 0);
                ok = false;
            }
            else if (wf_run_proc(av_link, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0 ||
                     wf_run_proc(av_run_got, cfg->tmp_dir, NULL, out_got, log, NULL, 0u, 30u) != 0 ||
                     !wf_files_equal(out_want, out_got))
            {
                fprintf(stderr, "[self] FAIL: %s 16-byte __sync_* output differs from clang\n", label);
                wf_print_file_tail(log, 2048u);
                ok = false;
            }
        }
    }
    return ok;
}

// Volatile memory-order arguments in __c11_atomic_* builtins must emit their loads on both drivers, and under-aligned
// packed _Atomic objects must call libatomic rather than emitting inline lock instructions (#5565).
static bool wf_opt_c11_atomic_vol_and_align(const WfGateCfg* cfg)
{
    static const char* const src_text =
        "#include <stdatomic.h>\n"
        "volatile int vmo = memory_order_seq_cst;\n"
        "struct __attribute__((packed)) Pk { char c; _Atomic(int) a; };\n"
        "int f_load(_Atomic(int)* p) { return __c11_atomic_load(p, vmo); }\n"
        "void f_store(_Atomic(int)* p, int v) { __c11_atomic_store(p, v, vmo); }\n"
        "int f_xchg(_Atomic(int)* p, int v) { return __c11_atomic_exchange(p, v, vmo); }\n"
        "int f_fadd(_Atomic(int)* p, int v) { return __c11_atomic_fetch_add(p, v, vmo); }\n"
        "_Bool f_cas(_Atomic(int)* p, int* e, int d) { return __c11_atomic_compare_exchange_strong(p, e, d, vmo, vmo); }\n"
        "void f_fence(void) { __c11_atomic_thread_fence(vmo); __c11_atomic_signal_fence(vmo); }\n"
        "int f_pk_load(struct Pk* p) { return __c11_atomic_load(&p->a, memory_order_seq_cst); }\n"
        "void f_pk_store(struct Pk* p, int v) { __c11_atomic_store(&p->a, v, memory_order_seq_cst); }\n"
        "int f_pk_fadd(struct Pk* p, int v) { return __c11_atomic_fetch_add(&p->a, v, memory_order_seq_cst); }\n";
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX], cmd[PATH_MAX + 64], line[256];
    snprintf(src, sizeof(src), "%s/opt_c11_vol_align.c", cfg->tmp_dir);
    bool ok = wf_write_text(src, src_text);
    for (uint32_t d = 0u; d < 2u && ok; d += 1u)
    {
        const bool is_opt = d != 0u;
        snprintf(obj, sizeof(obj), "%s/opt_c11_vol_align_%s.o", cfg->tmp_dir, is_opt ? "opt" : "cc");
        snprintf(log, sizeof(log), "%s/opt_c11_vol_align_%s.log", cfg->tmp_dir, is_opt ? "opt" : "cc");
        char* av_cc[] = { (char*)cfg->wf_cc_bin, "-c", src, "-o", obj, NULL };
        char* av_opt[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "-c", src, "-o", obj, NULL };
        uint32_t mo_hits = 0u;
        bool has_load = false;
        bool has_store = false;
        bool has_cx = false;
        if (wf_run_proc(is_opt ? av_opt : av_cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0)
        {
            snprintf(cmd, sizeof(cmd), "objdump -dr '%s'", obj);
            FILE* const fp = popen(cmd, "r");
            while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
            {
                if (strstr(line, "R_X86_64_") != NULL)
                {
                    mo_hits += strstr(line, "vmo") != NULL ? 1u : 0u;
                    has_load = has_load || strstr(line, "__atomic_load-") != NULL || strstr(line, "__atomic_load\n") != NULL;
                    has_store = has_store || strstr(line, "__atomic_store-") != NULL || strstr(line, "__atomic_store\n") != NULL;
                    has_cx = has_cx || strstr(line, "__atomic_compare_exchange-") != NULL || strstr(line, "__atomic_compare_exchange\n") != NULL;
                }
            }
            ok = fp != NULL && pclose(fp) == 0 && mo_hits == 8u && has_load && has_store && has_cx;
        }
        else
        {
            ok = false;
        }
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: %s c11 vol/align check failed (vmo=%u/8, load=%u, store=%u, cx=%u):\n",
                    is_opt ? "buster-opt -O2" : "buster-cc", mo_hits, (unsigned)has_load, (unsigned)has_store, (unsigned)has_cx);
            wf_print_file_tail(log, 2048u);
        }
    }
    // Canonical _Bool RMW normalization across __atomic_*, __sync_*, and __c11_atomic_* (both return value and raw memory byte == 0/1).
    if (ok)
    {
        static const char* const bool_src =
            "#include <string.h>\n"
            "static int chk(unsigned char got, unsigned char exp) { return got == exp ? 0 : 1; }\n"
            "int main(void)\n"
            "{\n"
            "    int err = 0;\n"
            "    for (int init = 0; init <= 1; init += 1)\n"
            "    {\n"
            "        for (int v = 0; v <= 1; v += 1)\n"
            "        {\n"
            "            unsigned char raw = 99u;\n"
            "            _Bool b = init != 0;\n"
            "            _Bool r = __atomic_fetch_add(&b, v ? 2 : 0, 5);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)init) + chk(raw, (unsigned char)(init | v));\n"
            "            b = init != 0;\n"
            "            r = __atomic_add_fetch(&b, v ? 2 : 0, 5);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)(init | v)) + chk(raw, (unsigned char)(init | v));\n"
            "            b = init != 0;\n"
            "            r = __atomic_fetch_sub(&b, v ? 2 : 0, 5);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)init) + chk(raw, (unsigned char)(init ^ v));\n"
            "            b = init != 0;\n"
            "            r = __atomic_sub_fetch(&b, v ? 2 : 0, 5);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)(init ^ v)) + chk(raw, (unsigned char)(init ^ v));\n"
            "            b = init != 0;\n"
            "            r = __atomic_fetch_nand(&b, v, 5);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)init) + chk(raw, 1u);\n"
            "            b = init != 0;\n"
            "            r = __atomic_nand_fetch(&b, v, 5);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, 1u) + chk(raw, 1u);\n"
            "            b = init != 0;\n"
            "            r = __sync_fetch_and_add(&b, v ? 2 : 0);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)init) + chk(raw, (unsigned char)(init | v));\n"
            "            b = init != 0;\n"
            "            r = __sync_add_and_fetch(&b, v ? 2 : 0);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)(init | v)) + chk(raw, (unsigned char)(init | v));\n"
            "            b = init != 0;\n"
            "            r = __sync_fetch_and_sub(&b, v ? 2 : 0);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)init) + chk(raw, (unsigned char)(init ^ v));\n"
            "            b = init != 0;\n"
            "            r = __sync_sub_and_fetch(&b, v ? 2 : 0);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)(init ^ v)) + chk(raw, (unsigned char)(init ^ v));\n"
            "            b = init != 0;\n"
            "            r = __sync_fetch_and_nand(&b, v);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)init) + chk(raw, 1u);\n"
            "            b = init != 0;\n"
            "            r = __sync_nand_and_fetch(&b, v);\n"
            "            memcpy(&raw, &b, 1u);\n"
            "            err += chk((unsigned char)r, 1u) + chk(raw, 1u);\n"
            "            _Atomic _Bool ab = init != 0;\n"
            "            r = __c11_atomic_fetch_add(&ab, v ? 2 : 0, 5);\n"
            "            memcpy(&raw, &ab, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)init) + chk(raw, (unsigned char)(init | v));\n"
            "            __c11_atomic_init(&ab, init != 0);\n"
            "            r = __c11_atomic_fetch_sub(&ab, v ? 2 : 0, 5);\n"
            "            memcpy(&raw, &ab, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)init) + chk(raw, (unsigned char)(init ^ v));\n"
            "            __c11_atomic_init(&ab, init != 0);\n"
            "            r = __c11_atomic_fetch_nand(&ab, v, 5);\n"
            "            memcpy(&raw, &ab, 1u);\n"
            "            err += chk((unsigned char)r, (unsigned char)init) + chk(raw, 1u);\n"
            "        }\n"
            "    }\n"
            "    return err;\n"
            "}\n";
        char bsrc[PATH_MAX], bobj[PATH_MAX], bexe[PATH_MAX], blog[PATH_MAX];
        snprintf(bsrc, sizeof(bsrc), "%s/opt_atomic_bool_norm.c", cfg->tmp_dir);
        snprintf(bobj, sizeof(bobj), "%s/opt_atomic_bool_norm.o", cfg->tmp_dir);
        snprintf(bexe, sizeof(bexe), "%s/opt_atomic_bool_norm", cfg->tmp_dir);
        snprintf(blog, sizeof(blog), "%s/opt_atomic_bool_norm.log", cfg->tmp_dir);
        ok = wf_write_text(bsrc, bool_src);
        for (uint32_t m = 0u; m < 2u && ok; m += 1u)
        {
            char* av_cc[] = { (char*)cfg->wf_cc_bin, "-c", bsrc, "-o", bobj, NULL };
            char* av_opt[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "--opt-verify", "-c", bsrc, "-o", bobj, NULL };
            char* av_lk[] = { (char*)cfg->clang_bin, bobj, "-o", bexe, NULL };
            char* av_run[] = { bexe, NULL };
            if (wf_run_proc(m == 0u ? av_cc : av_opt, cfg->tmp_dir, NULL, blog, blog, NULL, 0u, 30u) != 0 ||
                wf_run_proc(av_lk, cfg->tmp_dir, NULL, blog, blog, NULL, 0u, 30u) != 0 ||
                wf_run_proc(av_run, cfg->tmp_dir, NULL, blog, blog, NULL, 0u, 30u) != 0)
            {
                fprintf(stderr, "[self] FAIL: %s canonical _Bool atomic RMW check failed:\n",
                        m == 0u ? "buster-cc" : "buster-opt -O2");
                wf_print_file_tail(blog, 2048u);
                ok = false;
            }
        }
    }
    return ok;
}

// A local without an initializer holds nothing when a loop comes back to its declaration (#6074): only its own case stores it to the
// frame and loads it again, once each, however the loop is made. A volatile one has just the accesses that the program makes. When its
// old value lived on, the case that only calls moved it too, which no output shows. lives_on is the control: its double is declared
// before the loop, and that case changes it and stores it elsewhere, so it has to have more moves than the others may. Without that store
// nothing needs what the case adds, and the double goes (#6075).
static bool wf_opt_dead_locals(const WfGateCfg* cfg)
{
    enum
    {
        FUNCTIONS = 5,
        VOLATILES = 2, // the first volatile one
        CONTROL = 4,
    };
    static const char* const levels[3] = { "-O1", "-O2", "-O3" };
    static const char* const functions[FUNCTIONS] = { "<in_for>:", "<by_goto>:", "<volatile_in_for>:", "<volatile_by_goto>:", "<lives_on>:" };
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX], cmd[PATH_MAX + 64], line[256];
    snprintf(src, sizeof(src), "%s/opt_dead_locals.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/opt_dead_locals.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_dead_locals.log", cfg->tmp_dir);
    snprintf(cmd, sizeof(cmd), "objdump -d --no-show-raw-insn '%s'", obj);
    bool ok = wf_write_text(src, "void g(void); int h(double*, int); extern double out;\n"
                                 "#define CASES(LOCAL, CALL) switch (code[i++]) { case 0: return i; case 1: { LOCAL if (h(v, i) ? (n = v[i], 1) : 0) out = n * 2.0; break; } case 2: g(); CALL break; }\n"
                                 "int in_for(const int* code, double* v) { int i = 0; for (;;) { CASES(double n;, ) } }\n"
                                 "int by_goto(const int* code, double* v) { int i = 0; again: CASES(double n;, ) goto again; }\n"
                                 "int volatile_in_for(const int* code, double* v) { int i = 0; for (;;) { CASES(volatile double n;, ) } }\n"
                                 "int volatile_by_goto(const int* code, double* v) { int i = 0; again: CASES(volatile double n;, ) goto again; }\n"
                                 "int lives_on(const int* code, double* v) { int i = 0; double n = v[0]; for (;;) { CASES(, n += 1.0; out = n;) } }\n");
    if (!ok)
    {
        fprintf(stderr, "[self] FAIL: can't write %s\n", src);
    }
    for (uint32_t l = 0u; l < 3u && ok; l += 1u)
    {
        char* av[] = { (char*)cfg->wf_opt_cc_bin, (char*)levels[l], "--opt-strict", "--opt-verify", "-c", src, "-o", obj, NULL };
        uint32_t stores[FUNCTIONS] = { 0u };
        uint32_t loads[FUNCTIONS] = { 0u };
        uint32_t found = 0u;
        uint32_t in = FUNCTIONS; // the function of this line, or none of them
        (void)unlink(obj);
        FILE* const fp = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 ? popen(cmd, "r") : NULL;
        while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
        {
            const char* const frame = strstr(line, "(%rbp") != NULL ? strstr(line, "(%rbp") : strstr(line, "(%rsp");
            const char* const xmm = strstr(line, "%xmm");
            const char* const ymm = strstr(line, "%ymm");
            const char* const vector = xmm != NULL ? xmm : ymm != NULL ? ymm : strstr(line, "%zmm");
            if (strstr(line, ">:") != NULL)
            {
                in = 0u;
                while (in < FUNCTIONS && strstr(line, functions[in]) == NULL)
                {
                    in += 1u;
                }
                found += in < FUNCTIONS ? 1u : 0u;
            }
            else if (in < FUNCTIONS && frame != NULL && vector != NULL)
            {
                // The destination comes last.
                stores[in] += vector < frame ? 1u : 0u;
                loads[in] += vector < frame ? 0u : 1u;
            }
        }
        ok = fp != NULL && pclose(fp) == 0 && found == FUNCTIONS;
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: buster-opt %s on opt_dead_locals.c, or objdump on its object:\n", levels[l]);
            wf_print_file_tail(log, 2048u);
        }
        for (uint32_t f = 0u; f < FUNCTIONS && ok; f += 1u)
        {
            const bool once = stores[f] == 1u && loads[f] == 1u;
            const bool at_most_once = stores[f] <= 1u && loads[f] <= 1u;
            ok = f == CONTROL ? !at_most_once : f >= VOLATILES ? once : at_most_once;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: buster-opt %s: %s stores vector registers to the frame %u times and loads them from it %u times; it should be %s\n", levels[l],
                        functions[f], stores[f], loads[f], f == CONTROL ? "more than once" : f >= VOLATILES ? "once each" : "at most once each");
            }
        }
    }
    if (ok)
    {
        printf("  [self] a local's value ends where its lifetime does (#6074): no case of a loop moves another case's double, a volatile one has the program's accesses alone, and "
               "a double that lives on is seen to move, at -O1 to -O3 PASS\n");
    }
    return ok;
}

// The functions of libatomic that a function calls, as bits (#5754).
enum
{
    WF_OPT_CALLS_LOAD = 1u,
    WF_OPT_CALLS_STORE = 2u,
    WF_OPT_CALLS_FETCH = 4u, // __atomic_fetch_add_16 and the others of 16 bytes
    WF_OPT_CALLS_EXCHANGE = 8u,
    WF_OPT_CALLS_OTHER = 16u,
};

// What a function of the files in wf_opt_access_fixtures has to have, by the start of its name.
typedef struct WfOptAccess WfOptAccess;
struct WfOptAccess
{
    const char* prefix;
    const char* what;
    bool fence;         // an xchg with memory or an mfence
    bool lock;          // an instruction with a lock, not on the stack's top, where it would be a fence
    bool call;          // or a call: calls_X_copied calls copied_update_X
    uint32_t libatomic; // calls of these functions, and of no others; with any of them, nothing else is asked
};

static const WfOptAccess wf_opt_accesses[] = {
    { "update_", "an update has a lock", false, true, false, 0u },
    { "store_", "a store has an xchg or an mfence", true, false, false, 0u },
    { "plain_", "a load, an initializer or a release store has neither", false, false, false, 0u },
    { "calls_", "an update in an inline function has a lock, or calls the function that has it", false, true, true, 0u },
    { "copied_update_", "an inline function that is called has a lock", false, true, false, 0u },
    { "large_load_", "a large object's load calls __atomic_load alone", false, false, false, WF_OPT_CALLS_LOAD },
    { "large_store_", "a large object's store calls __atomic_store alone", false, false, false, WF_OPT_CALLS_STORE },
    { "large_both_", "a copy between large objects calls __atomic_load and __atomic_store", false, false, false, WF_OPT_CALLS_LOAD | WF_OPT_CALLS_STORE },
    { "large_fetch_", "an update of an __int128 calls an __atomic_fetch function alone", false, false, false, WF_OPT_CALLS_FETCH },
    { "large_loop_", "a large object's other updates call __atomic_load and __atomic_compare_exchange", false, false, false, WF_OPT_CALLS_LOAD | WF_OPT_CALLS_EXCHANGE },
};
#define BUSTER_WF_OPT_ACCESSES (sizeof(wf_opt_accesses) / sizeof(wf_opt_accesses[0]))

// How many of each kind a fixture has, from buster-opt and, where it is BOTH, from buster-cc. That one calls the static functions of
// asm_atomics.c, which have the instructions, so the names there say nothing about its code. ROUNDED is what plain_modes has at -O2.
// A fixture whose results clang doesn't give has them here, with the harness that prints them.
static const struct
{
    const char* name;
    bool both;
    uint32_t count[2][BUSTER_WF_OPT_ACCESSES];
    uint32_t rounded;
    const char* harness;
    const char* prints;
} wf_opt_access_fixtures[] = {
    { "atomic_paths", true, { { 222u, 94u, 108u, 6u, 6u }, { 222u, 94u, 108u, 6u, 0u } }, 0u, NULL, NULL },
    // Its four calls of round_all are written out at -O2, with four instructions each, and none of them is another one's twin.
    { "asm_atomics", false, { { 27u, 16u, 14u, 0u, 0u }, { 0u } }, 16u, NULL, NULL },
    { "atomic_objects", true, { { 87u, 138u, 131u, 0u, 0u, 157u, 126u, 14u, 57u, 49u }, { 87u, 138u, 131u, 0u, 0u, 157u, 126u, 14u, 57u, 49u } }, 0u, NULL, NULL },
    { "atomic_exact", true, { { 31u, 1u, 0u, 0u, 0u, 5u, 0u, 0u, 0u, 5u }, { 31u, 1u, 0u, 0u, 0u, 5u, 0u, 0u, 0u, 5u } }, 0u, "extra/atomic_exact_main.c",
      "text 143 163 161 10 150 155 160 185 0 7\nnext 2288 163 161 10 150 155 160 185 0 7\nany 143 163 161 10 150 155 160 185 0 7\n"
      "deep 1144 163 161 10 150 155 160 185 0 7\n1 2 7-6i 1.5-1.5i 3.5+0i -4 25 11.5 0 598238738\n9 8 7\n240000 160000 80000 10000\n" },
};

// What the functions of an object have, by the kinds of wf_opt_accesses.
typedef struct WfOptAccesses WfOptAccesses;
struct WfOptAccesses
{
    uint32_t seen[BUSTER_WF_OPT_ACCESSES];
    uint32_t right[BUSTER_WF_OPT_ACCESSES];
    char wrong[BUSTER_WF_OPT_ACCESSES][128]; // the first that isn't right
    uint32_t rounded;                        // instructions of plain_modes that round
    bool ok;                                 // the object could be read to its end
};

// The bit of the libatomic function that CALLEE, a relocation's symbol, names, or 0.
static uint32_t wf_opt_libatomic(const char* callee)
{
    static const struct
    {
        const char* start;
        uint32_t bit;
    } fns[] = {
        { "__atomic_load-", WF_OPT_CALLS_LOAD },
        { "__atomic_store-", WF_OPT_CALLS_STORE },
        { "__atomic_compare_exchange-", WF_OPT_CALLS_EXCHANGE },
        { "__atomic_fetch_", WF_OPT_CALLS_FETCH },
        { "__atomic_", WF_OPT_CALLS_OTHER },
    };
    uint32_t bit = 0u;
    for (uint32_t i = 0u; i < sizeof(fns) / sizeof(fns[0]) && bit == 0u; i += 1u)
    {
        bit = strncmp(callee, fns[i].start, strlen(fns[i].start)) == 0 ? fns[i].bit : 0u;
    }
    return bit;
}

// Reads OBJ's functions with objdump, as wf_opt_inline_calls does. Where a call has a relocation, that alone says what it calls:
// the start of a function is 4 less than its symbol, since the CPU counts from the end of the field.
static WfOptAccesses wf_opt_count_atomic(const WfGateCfg* cfg, const char* obj, const char* log)
{
    WfOptAccesses found = { 0 };
    char out[PATH_MAX], line[1024], fn[128] = "", helper[128] = "", callee[256];
    bool fence = false;
    bool lock = false;
    bool call = false;    // of HELPER, the function that has FN's update
    bool is_call = false; // the last instruction is a call
    bool of_helper = false; // of HELPER, as far as is read
    uint32_t libatomic = 0u;
    snprintf(out, sizeof(out), "%s/opt_atomic.dis", cfg->tmp_dir);
    char* av[] = { "objdump", "-dr", "--no-show-raw-insn", (char*)obj, NULL };
    FILE* const fp = wf_run_proc(av, cfg->tmp_dir, NULL, out, log, NULL, 0u, 30u) == 0 ? fopen(out, "r") : NULL;
    bool more = fp != NULL;
    while (more)
    {
        more = fgets(line, sizeof(line), fp) != NULL;
        const char* const name = more && line[0] != ' ' ? strchr(line, '<') : NULL;
        const char* const relocation = more ? strstr(line, "R_X86_64_") : NULL;
        call = call || (of_helper && relocation == NULL);
        if (!more || name != NULL)
        {
            // The end of the function before this line.
            for (uint32_t i = 0u; i < BUSTER_WF_OPT_ACCESSES; i += 1u)
            {
                const WfOptAccess* const a = &wf_opt_accesses[i];
                const bool ours = strncmp(fn, a->prefix, strlen(a->prefix)) == 0;
                const bool own = a->lock ? lock || (a->call && call) : a->fence ? fence : !lock && !fence;
                const bool right = libatomic == a->libatomic && (own || a->libatomic != 0u);
                found.seen[i] += ours ? 1u : 0u;
                found.right[i] += ours && right ? 1u : 0u;
                if (ours && !right && found.wrong[i][0] == '\0')
                {
                    snprintf(found.wrong[i], sizeof(found.wrong[i]), "%s", fn);
                }
            }
            snprintf(fn, sizeof(fn), "%.*s", name != NULL ? (int)strcspn(name + 1, ">") : 0, name != NULL ? name + 1 : "");
            const size_t length = strlen(fn);
            const size_t around = strlen("calls_") + strlen("_copied");
            const bool calls = length > around && strncmp(fn, "calls_", strlen("calls_")) == 0 && strcmp(fn + length - strlen("_copied"), "_copied") == 0;
            snprintf(helper, sizeof(helper), "copied_update_%.*s", calls ? (int)(length - around) : 0, calls ? fn + strlen("calls_") : "");
            fence = false;
            lock = false;
            call = false;
            is_call = false;
            of_helper = false;
            libatomic = 0u;
        }
        else if (relocation != NULL)
        {
            const size_t length = strlen(helper);
            const bool named = is_call && sscanf(relocation, "%*s %255s", callee) == 1;
            of_helper = named && strncmp(callee, helper, length) == 0 && strcmp(callee + length, "-0x4") == 0;
            libatomic |= named ? wf_opt_libatomic(callee) : 0u;
        }
        else
        {
            const bool rounds = strstr(line, "\tcvtsd2si ") != NULL || strstr(line, "\tcvtss2si ") != NULL || strstr(line, "\tsqrtsd ") != NULL || strstr(line, "\tsqrtss ") != NULL;
            found.rounded += rounds && strcmp(fn, "plain_modes") == 0 ? 1u : 0u;
            const bool locked = strstr(line, "lock ") != NULL;
            lock = lock || (locked && strstr(line, "(%rsp)") == NULL);
            fence = fence || locked || strstr(line, "mfence") != NULL || (strstr(line, "xchg") != NULL && strchr(line, '(') != NULL);
            const char* const insn = strstr(line, "\tcall ");
            is_call = insn != NULL;
            of_helper = is_call && sscanf(insn, "\tcall %*x <%255[^>]>", callee) == 1 && strcmp(callee, helper) == 0;
        }
    }
    found.ok = fp != NULL && ferror(fp) == 0;
    if (fp != NULL)
    {
        fclose(fp);
    }
    return found;
}

// The rules have to tell apart what looks alike: a load and a fenced store aren't an update, a plain store isn't a store of an
// _Atomic object, and a call of another function's helper doesn't stand for a lock. None of these functions has what its name asks
// for. LARGE is the first row that asks for calls of libatomic, which assembly has more simply.
static bool wf_opt_atomic_control(const WfGateCfg* cfg)
{
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX];
    WfOptAccesses found = { 0 };
    snprintf(src, sizeof(src), "%s/opt_atomic_control.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/opt_atomic_control.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_atomic.log", cfg->tmp_dir);
    char* av[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "-c", src, "-o", obj, NULL };
    enum
    {
        UPDATE = 0,
        CALLS = 3,
        COPIED = 4,
        LARGE = 5,
    };
    static const char* const names[BUSTER_WF_OPT_ACCESSES] = {
        "update_split", "store_plain", "plain_store", "calls_other_copied", "copied_update_split",
        "large_load_copy", "large_store_load", "large_both_store", "large_fetch_copy", "large_loop_copy",
    };
    if (wf_write_text(src, "int update_split(_Atomic int* p) { return *p = *p + 1; }\n"
                           "int store_plain(int* p) { return *p = 1; }\n"
                           "int plain_store(_Atomic int* p) { return *p = 1; }\n"
                           "int copied_update_split(_Atomic int* p) { return *p = *p + 1; }\n"
                           "int calls_other_copied(_Atomic int* p) { return copied_update_split(p); }\n") &&
        wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0)
    {
        found = wf_opt_count_atomic(cfg, obj, log);
    }
    bool ok = found.ok;
    for (uint32_t k = 0u; k < LARGE; k += 1u)
    {
        ok = ok && found.seen[k] == 1u && found.right[k] == 0u && strcmp(found.wrong[k], names[k]) == 0;
    }
    // Calls with relocations, which only a callee in another section has: of the right function, of another one, and into the
    // middle of the right one. objdump shows the place behind each call instead of what it calls. The others call functions of
    // libatomic, but not the ones that their names ask for.
    snprintf(src, sizeof(src), "%s/opt_atomic_control.s", cfg->tmp_dir);
    char* as[] = { (char*)cfg->clang_bin, "-c", src, "-o", obj, NULL };
    ok = ok &&
         wf_write_text(src, ".globl copied_update_into\n.text\ncalls_near_copied: call copied_update_near@PLT\nret\ncalls_far_copied: call copied_update_near@PLT\nret\n"
                            "calls_into_copied: call copied_update_into+4\nret\n.section .text.other,\"ax\",@progbits\n"
                            "copied_update_near: lock incl (%rdi)\nret\ncopied_update_into: nopl (%rax)\nnop\nlock incl (%rdi)\nret\n"
                            "update_called: lock incl (%rdi)\ncall __atomic_store@PLT\nret\nlarge_load_copy: call __atomic_load@PLT\ncall __atomic_store@PLT\nret\n"
                            "large_store_load: call __atomic_load@PLT\nret\nlarge_both_store: call __atomic_store@PLT\nret\n"
                            "large_fetch_copy: call __atomic_load@PLT\ncall __atomic_store@PLT\nret\nlarge_loop_copy: call __atomic_load@PLT\ncall __atomic_store@PLT\nret\n") &&
         wf_run_proc(as, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
    found = ok ? wf_opt_count_atomic(cfg, obj, log) : found;
    ok = ok && found.ok && found.seen[CALLS] == 3u && found.right[CALLS] == 1u && strcmp(found.wrong[CALLS], "calls_far_copied") == 0 &&
         found.seen[COPIED] == 2u && found.right[COPIED] == 2u && found.seen[UPDATE] == 1u && found.right[UPDATE] == 0u;
    for (uint32_t k = LARGE; k < BUSTER_WF_OPT_ACCESSES; k += 1u)
    {
        ok = ok && found.seen[k] == 1u && found.right[k] == 0u && strcmp(found.wrong[k], names[k]) == 0;
    }
    if (!ok)
    {
        fprintf(stderr, "[self] FAIL: the check of _Atomic accesses takes a load and a store for an update, a plain store for an atomic one, or any call for a lock or for the one that is asked for\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// Both drivers use the same lowering at -O0. At -O2 the optimizer already converted the operand correctly (#7184).
static bool wf_opt_atomic_char(const WfGateCfg* cfg)
{
    const char* const compilers[] = { cfg->clang_bin, cfg->wf_cc_bin, cfg->wf_opt_cc_bin, "gcc" };
    char src[PATH_MAX], obj[PATH_MAX], exe[PATH_MAX], log[PATH_MAX], ref[PATH_MAX], out[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/values/extra/atomic_char.c", cfg->repo);
    snprintf(obj, sizeof(obj), "%s/atomic_char.o", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/atomic_char", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/atomic_char.log", cfg->tmp_dir);
    snprintf(ref, sizeof(ref), "%s/atomic_char.clang", cfg->tmp_dir);
    snprintf(out, sizeof(out), "%s/atomic_char.out", cfg->tmp_dir);
    char* gcc_version[] = { "gcc", "--version", NULL };
    const bool has_gcc = wf_run_proc(gcc_version, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 127;
    const uint32_t count = BUSTER_WF_FX_COUNT(compilers) - (has_gcc ? 0u : 1u);
    bool ok = true;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        char* cc[] = { (char*)compilers[i], "-O0", "-c", src, "-o", obj, NULL };
        char* ld[] = { obj, "-o", exe, NULL };
        if (wf_run_proc(cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0 || !wf_link(cfg, ld, true, cfg->tmp_dir, log, 30u) ||
            wf_opt_run_to(exe, cfg->tmp_dir, i == 0u ? ref : out) != 0)
        {
            fprintf(stderr, "[self] FAIL: atomic_char.c with %s -O0 did not build or run\n", compilers[i]);
            wf_print_file_tail(log, 2048u);
            ok = false;
            if (i == 0u)
            {
                break;
            }
        }
        else if (i != 0u && !wf_files_equal(ref, out))
        {
            fprintf(stderr, "[self] FAIL: atomic_char.c returned and stored values from clang and %s at -O0 differ\n", compilers[i]);
            wf_print_file_tail(ref, 2048u);
            wf_print_file_tail(out, 2048u);
            ok = false;
        }
    }
    if (ok)
    {
        printf("  [self] bitwise atomics on char (#7184): both drivers at -O0 match clang%s PASS\n", has_gcc ? " and gcc" : " (gcc unavailable)");
    }
    return ok;
}

// An _Atomic object's accesses are atomic whatever expression leads to it (#6229) and whatever its type is (#5754). Threads miss a
// lock only by luck, so the functions of values/atomic_paths.c, atomic_objects.c and atomic_exact.c say by their names what they have to
// have. So do those of values/asm_atomics.c, whose accesses are musl's inline assembly (#6094). At -O1 and without strict aliasing the
// optimizer knows less of a struct's members than at -O2.
static bool wf_opt_atomic(const WfGateCfg* cfg)
{
    static const char* const options[][2] = { { "-O1", NULL }, { "-O2", NULL }, { "-O2", "-fno-strict-aliasing" }, { NULL, NULL } };
    const uint32_t runs = sizeof(options) / sizeof(options[0]);
    const uint32_t all = runs * (uint32_t)(sizeof(wf_opt_access_fixtures) / sizeof(wf_opt_access_fixtures[0]));
    char src[PATH_MAX + 64], obj[PATH_MAX], log[PATH_MAX], main_o[PATH_MAX], exe[PATH_MAX], out[PATH_MAX], want[PATH_MAX];
    snprintf(obj, sizeof(obj), "%s/opt_atomic.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_atomic.log", cfg->tmp_dir);
    snprintf(main_o, sizeof(main_o), "%s/opt_atomic_main.o", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/opt_atomic", cfg->tmp_dir);
    snprintf(out, sizeof(out), "%s/opt_atomic.txt", cfg->tmp_dir);
    snprintf(want, sizeof(want), "%s/opt_atomic_want.txt", cfg->tmp_dir);
    bool ok = wf_opt_atomic_control(cfg);
    for (uint32_t i = 0u; i < all; i += 1u)
    {
        const char* const* const o = options[i % runs];
        const uint32_t f = i / runs;
        const char* const name = wf_opt_access_fixtures[f].name;
        const char* const driver = o[0] != NULL ? cfg->wf_opt_cc_bin : cfg->wf_cc_bin;
        const bool asked = o[0] != NULL || wf_opt_access_fixtures[f].both;
        snprintf(src, sizeof(src), "%s/src/samples/compiler/values/%s.c", cfg->repo, name);
        char* av[] = { (char*)driver, "-w", "-std=gnu17", "-c", src, "-o", obj, (char*)o[0], (char*)o[1], NULL };
        const WfOptAccesses found = asked && wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 ? wf_opt_count_atomic(cfg, obj, log) : (WfOptAccesses){ 0 };
        if (asked && o[0] != NULL && strcmp(o[0], "-O2") == 0 && found.rounded != wf_opt_access_fixtures[f].rounded)
        {
            fprintf(stderr, "[self] FAIL: %s -O2 on values/%s.c: plain_modes has %u instructions that round, and %u are expected\n", driver, name, found.rounded,
                    wf_opt_access_fixtures[f].rounded);
            ok = false;
        }
        for (uint32_t k = 0u; asked && k < BUSTER_WF_OPT_ACCESSES; k += 1u)
        {
            const WfOptAccess* const a = &wf_opt_accesses[k];
            const uint32_t count = wf_opt_access_fixtures[f].count[o[0] == NULL ? 1u : 0u][k];
            if (!found.ok || found.seen[k] != count || found.right[k] != count)
            {
                fprintf(stderr, "[self] FAIL: %s %s %s on values/%s.c: %s in %u of %u functions, and %u are expected%s; the first that is wrong is %s\n",
                        driver, o[0] != NULL ? o[0] : "", o[1] != NULL ? o[1] : "", name, a->what, found.right[k], found.seen[k], count,
                        found.ok ? "" : ", but objdump's output can't be read", found.wrong[k]);
                wf_print_file_tail(log, 2048u);
                ok = false;
            }
        }
        const char* const harness = wf_opt_access_fixtures[f].harness;
        if (asked && harness != NULL)
        {
            snprintf(src, sizeof(src), "%s/src/samples/compiler/values/%s", cfg->repo, harness);
            char* cc[] = { (char*)cfg->clang_bin, "-w", "-c", src, "-o", main_o, NULL };
            char* ld[] = { main_o, obj, "-lpthread", "-latomic", "-o", exe, NULL };
            char* run[] = { exe, NULL };
            const bool same = wf_write_text(want, wf_opt_access_fixtures[f].prints) && wf_run_proc(cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u) &&
                              wf_run_proc(run, cfg->tmp_dir, NULL, out, log, NULL, 0u, 60u) == 0 && wf_files_equal(want, out);
            if (!same)
            {
                fprintf(stderr, "[self] FAIL: %s %s %s on values/%s.c: values/%s doesn't print\n%s", driver, o[0] != NULL ? o[0] : "", o[1] != NULL ? o[1] : "", name, harness,
                        wf_opt_access_fixtures[f].prints);
                wf_print_file_tail(out, 2048u);
                wf_print_file_tail(log, 2048u);
                ok = false;
            }
        }
    }
    if (ok)
    {
        const uint32_t* const scalars = wf_opt_access_fixtures[0].count[0];
        const uint32_t* const templates = wf_opt_access_fixtures[1].count[0];
        const uint32_t* const objects = wf_opt_access_fixtures[2].count[0];
        printf("  [self] _Atomic scalars (#6229): reached by 11 kinds of expression and in inlined functions, %u updates have a lock or call the function that "
               "has it, %u stores an xchg or an mfence, and %u loads, initializers and release stores neither, from buster-opt -O1, -O2 and -O2 -fno-strict-aliasing and from "
               "buster-cc; so do %u updates, %u stores and %u others by musl's inline assembly (#6094) PASS\n",
               scalars[0] + scalars[3], scalars[1], scalars[2], templates[0], templates[1], templates[2]);
        printf("  [self] _Atomic pointers, structs, complex numbers and types of 16 bytes (#5754): %u updates have a lock, %u stores an xchg, %u others neither, and %u functions call "
               "libatomic's for their large objects; what clang refuses or splits has C17's results too PASS\n",
               objects[0], objects[1], objects[2], objects[5] + objects[6] + objects[7] + objects[8] + objects[9]);
    }
    return ok;
}

// `mov %%fs:0,%0` is volatile or not (#6094). A volatile statement's instruction is there even if nobody reads its value, once for
// each time, between the accesses and calls it stands between. An ordinary one without a reader is gone, and one with a reader is read
// where the source has it, on either side of a call too. A thread-local object's address needs the thread's pointer as well, for its own reasons.
static bool wf_opt_thread_pointer(const WfGateCfg* cfg)
{
    // What each function does, in the order of its code: F reads %fs:0, M is P's memory at %rdi, T a thread-local object's, and C a call.
    static const struct
    {
        const char* name;
        const char* want;
        const char* body;
    } fns[] = {
        { "plain_unread", "MM", "void plain_unread(long* p) { p[0] = 1; TP(, t) p[2] = 2; }" },
        { "volatile_unread", "MFM", "void volatile_unread(long* p) { p[0] = 1; TP(volatile, t) p[2] = 2; }" },
        { "volatile_twice", "MFMFM", "void volatile_twice(long* p) { p[0] = 1; TP(volatile, t) p[2] = 2; TP(volatile, u) p[4] = 3; }" },
        { "volatile_load", "MFM", "long volatile_load(long* p) { long a = p[0]; TP(volatile, t) p[2] = 2; return a; }" },
        { "volatile_folded", "MF", "long volatile_folded(long* p, long b) { long a = p[0]; TP(volatile, t) return b - a; }" },
        { "volatile_loop", "F", "void volatile_loop(long n) { for (long i = 0; i < n; i += 1) { TP(volatile, t) } }" },
        { "plain_loop", "", "void plain_loop(long n) { for (long i = 0; i < n; i += 1) { TP(, t) } }" },
        { "volatile_inlined", "MFM", "static inline void tp(void) { TP(volatile, t) }\nvoid volatile_inlined(long* p) { p[0] = 1; tp(); p[2] = 2; }" },
        { "plain_call", "FCF", "long plain_call(void) { TP(, t) out(); TP(, u) return t - u; }" },
        { "volatile_call", "CFC", "void volatile_call(void) { out(); TP(volatile, t) out(); }" },
        { "volatile_own", "TFT", "void volatile_own(void) { own = 1; TP(volatile, t) own = 2; }" },
        { "plain_own", "TT", "void plain_own(void) { own = 1; TP(, t) own = 2; }" },
    };
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX], out[PATH_MAX];
    snprintf(src, sizeof(src), "%s/opt_fs0.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/opt_fs0.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_fs0.log", cfg->tmp_dir);
    snprintf(out, sizeof(out), "%s/opt_fs0.dis", cfg->tmp_dir);
    const uint32_t count = sizeof(fns) / sizeof(fns[0]);
    FILE* const fp = fopen(src, "w");
    bool ok = fp != NULL && fputs("#define TP(how, to) long to; __asm__ how (\"mov %%fs:0,%0\" : \"=r\"(to));\nvoid out(void);\nextern _Thread_local volatile long own;\n", fp) >= 0;
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        ok = fprintf(fp, "%s\n", fns[i].body) > 0;
    }
    ok = fp != NULL && fclose(fp) == 0 && ok;
    static const char* const levels[] = { "-O1", "-O2", "-O3" };
    for (uint32_t l = 0u; l < 3u && ok; l += 1u)
    {
        char* av[] = { (char*)cfg->wf_opt_cc_bin, (char*)levels[l], "--opt-strict", "-c", src, "-o", obj, NULL };
        char* dis[] = { "objdump", "-dr", "--no-show-raw-insn", obj, NULL };
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_run_proc(dis, cfg->tmp_dir, NULL, out, log, NULL, 0u, 30u) == 0;
        FILE* const listing = ok ? fopen(out, "r") : NULL;
        char line[1024], got[sizeof(fns) / sizeof(fns[0])][16] = { "" };
        bool seen[sizeof(fns) / sizeof(fns[0])] = { false };
        uint32_t at = count;
        while (listing != NULL && fgets(line, sizeof(line), listing) != NULL)
        {
            const char* const name = line[0] != ' ' && line[0] != '\t' ? strchr(line, '<') : NULL;
            if (name != NULL)
            {
                at = 0u;
                while (at < count && (strncmp(name + 1, fns[at].name, strlen(fns[at].name)) != 0 || name[1u + strlen(fns[at].name)] != '>'))
                {
                    at += 1u;
                }
            }
            const char* const what = strstr(line, "%fs:0x0") != NULL ? "F" : strstr(line, "%fs:") != NULL ? "T" : strstr(line, "(%rdi)") != NULL ? "M" : strstr(line, "\tcall ") != NULL ? "C" : "";
            if (at < count)
            {
                const size_t length = strlen(got[at]);
                seen[at] = true;
                snprintf(got[at] + length, sizeof(got[at]) - length, "%s", what);
            }
        }
        ok = listing != NULL && fclose(listing) == 0;
        for (uint32_t i = 0u; i < count && listing != NULL; i += 1u)
        {
            if (!seen[i] || strcmp(got[i], fns[i].want) != 0)
            {
                fprintf(stderr, "[self] FAIL: buster-opt %s on %s: its code is \"%s\" and must be \"%s\" (F reads %%fs:0, M is memory, T thread-local, C a call)\n",
                        levels[l], fns[i].body, got[i], fns[i].want);
                ok = false;
            }
        }
    }
    if (ok)
    {
        printf("  [self] %u functions that read %%fs:0 by a statement (#6094), at -O1, -O2 and -O3: a volatile one is there without a reader, and in its place PASS\n", count);
    }
    else
    {
        fprintf(stderr, "[self] FAIL: functions that read %%fs:0 by a statement (#6094)\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// The scan has to see an instruction outside the baseline: a variable shift is shlx for x86-64-v3 and shl by %cl for x86-64.
// And it has to say whose it is: the popcnt that -O0's lowering has for x86-64-v3 is known only in a function that the
// report has.
static bool wf_opt_isa_control(const WfGateCfg* cfg)
{
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/opt_isa.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/opt_isa.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_isa.log", cfg->tmp_dir);
    bool ok = wf_write_text(src, "unsigned long f(unsigned long a, unsigned long b) { return (a << b) + (a >> b); }\n");
    for (uint32_t v3 = 0u; v3 < 2u && ok; v3 += 1u)
    {
        WfOptIsaScan scan;
        char* av[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", v3 != 0u ? "-march=x86-64-v3" : "-march=x86-64", "-c", src, "-o", obj, NULL };
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_opt_isa_scan(obj, NULL, &scan) && (scan.outside != 0u) == (v3 != 0u);
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: a variable shift for %s: the scan must %s an instruction outside baseline x86-64\n",
                    v3 != 0u ? "x86-64-v3" : "x86-64", v3 != 0u ? "find" : "not find");
            wf_print_file_tail(log, 2048u);
        }
    }
    if (ok)
    {
        WfOptIsaScan told;
        WfOptIsaScan silent;
        char* av[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-report", "-march=x86-64-v3", "-c", src, "-o", obj, NULL };
        ok = wf_write_text(src, "int count(unsigned x) { __asm__(\"mfence\"); return __builtin_popcount(x); }\nint one(void) { return 1; }\n") &&
             wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_opt_isa_scan(obj, log, &told) && wf_opt_isa_scan(obj, NULL, &silent) &&
             told.outside == 1u && told.optimized == 0u && silent.outside == 1u && silent.optimized == 1u;
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: -O0's popcnt for x86-64-v3 must count as an optimized function's only when the report leaves its function out\n");
            wf_print_file_tail(log, 2048u);
        }
    }
    return ok;
}

// --opt-verify=FILE with a FILE that the compile reads or writes too is refused before anything is changed (#6014): the
// input by three names and a hard link, a second input, an -include file, the object with and without -o, and the depfile.
static bool wf_opt_record_collisions(const WfGateCfg* cfg)
{
    static const char text[] = "int one(void) { return 1; }\n";
    static const char* const files[] = { "one.c", "two.c", "first.h", "one.o", "out.o", "one.d" };
    static const struct
    {
        const char* record;
        const char* args[6];
    } cases[] = {
        { "one.c", { "one.c" } },
        { "../opt_collide/./one.c", { "one.c" } },
        { "symbolic", { "one.c" } },
        { "hard", { "one.c" } },
        { "two.c", { "one.c", "two.c" } },
        { "first.h", { "-include", "first.h", "one.c" } },
        { "one.o", { "one.c" } },
        { "./out.o", { "one.c", "-o", "out.o" } },
        { "new.o", { "one.c", "-o", "./new.o" } }, // neither is there yet
        { "one.d", { "-MD", "one.c" } },
        { "new.d", { "-MD", "-MF", "./new.d", "one.c" } },
    };
    const uint32_t count = sizeof(cases) / sizeof(cases[0]);
    const uint32_t file_count = sizeof(files) / sizeof(files[0]);
    char dir[PATH_MAX], path[PATH_MAX + 16], link_path[PATH_MAX + 16], log[PATH_MAX];
    snprintf(dir, sizeof(dir), "%.4000s/opt_collide", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%.4000s/opt_collide.log", cfg->tmp_dir);
    bool ok = wf_mkdir_p(dir);
    for (uint32_t f = 0u; f < file_count; f += 1u)
    {
        snprintf(path, sizeof(path), "%s/%s", dir, files[f]);
        ok = ok && wf_write_text(path, text);
    }
    snprintf(path, sizeof(path), "%s/one.c", dir);
    snprintf(link_path, sizeof(link_path), "%s/symbolic", dir);
    (void)unlink(link_path);
    ok = ok && symlink("one.c", link_path) == 0;
    snprintf(link_path, sizeof(link_path), "%s/hard", dir);
    (void)unlink(link_path);
    ok = ok && link(path, link_path) == 0;
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        char option[64];
        char* av[12] = { (char*)cfg->wf_opt_cc_bin, "-O2", option, "-c" };
        snprintf(option, sizeof(option), "--opt-verify=%s", cases[i].record);
        for (uint32_t a = 0u; a < 6u && cases[i].args[a] != NULL; a += 1u)
        {
            av[4u + a] = (char*)cases[i].args[a];
        }
        ok = wf_run_proc(av, dir, NULL, log, log, NULL, 0u, 30u) == 1 && wf_file_has(log, "names the same file as");
        for (uint32_t f = 0u; f < file_count; f += 1u)
        {
            struct stat st;
            snprintf(path, sizeof(path), "%s/%s", dir, files[f]);
            ok = ok && stat(path, &st) == 0 && st.st_size == (off_t)strlen(text) && wf_file_has(path, text);
        }
        snprintf(path, sizeof(path), "%s/new.o", dir);
        ok = ok && !wf_path_exists(path);
        snprintf(path, sizeof(path), "%s/new.d", dir);
        ok = ok && !wf_path_exists(path);
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: %s with an input or output of that name must be refused, and every file stay as it was:\n", option);
            wf_print_file_tail(log, 1024u);
        }
    }
    if (ok)
    {
        printf("  [self] --opt-verify=FILE (#6014): the object's hash, its functions and why four of them weren't verified; a compile that fails leaves no old record, "
               "and %u names of a file of the compile's own are refused PASS\n", count);
    }
    return ok;
}

// --opt-verify=FILE writes one record of each object (#6014): its hash, as sha256sum has it, how many functions it has and how
// many were verified, and the others by reason. A unit that fails leaves no record, nor one of an earlier compile, and an error of
// the command line changes no file.
static bool wf_opt_records(const WfGateCfg* cfg)
{
    static const char* const wanted[] = {
        "\"mode\":\"O2\",\"tool\":\"buster-opt --opt-verify\"",
        "\"verdict\":\"pass\",\"first_failure\":null,\"functions\":5,\"checked\":1,\"fallbacks\":["
        "{\"count\":1,\"reason\":\"--bisect-fn leaves it out\",\"first_function\":\"early\"},"
        "{\"count\":2,\"reason\":\"inline assembly, mfence\",\"first_function\":\"fence\"},"
        "{\"count\":1,\"reason\":\"a complex value\",\"first_function\":\"complex\"}]}\n",
    };
    char src[2][PATH_MAX], obj[2][PATH_MAX], log[PATH_MAX], record[PATH_MAX], option[PATH_MAX + 32], cmd[PATH_MAX + 64], hash[160] = "\"object_sha256\":\"";
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        snprintf(src[i], sizeof(src[i]), "%s/opt_record_%u.c", cfg->tmp_dir, i);
        snprintf(obj[i], sizeof(obj[i]), "%s/opt_record_%u.o", cfg->tmp_dir, i);
    }
    snprintf(log, sizeof(log), "%s/opt_record.log", cfg->tmp_dir);
    snprintf(record, sizeof(record), "%s/opt_record.jsonl", cfg->tmp_dir);
    snprintf(option, sizeof(option), "--opt-verify=%s", record);
    snprintf(cmd, sizeof(cmd), "sha256sum '%s'", obj[0]);
    char* good[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--bisect-fn=1..9", option, "-c", src[0], "-o", obj[0], NULL };
    bool ok = wf_write_text(src[0], "int early(int x) { return x + 2; }\n"
                                    "static inline int unused(int x) { return x; }\n"
                                    "int fence(int x) { __asm__(\"mfence\"); return x; }\n"
                                    "int fence2(int x) { __asm__(\"mfence\"); return x; }\n"
                                    "int complex(double _Complex* z) { return *z == 1.0; }\n"
                                    "int made(int x) { return x * 3 + 1; }\n") &&
              wf_write_text(src[1], "int refused(\n") && wf_run_proc(good, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
    FILE* const fp = ok ? popen(cmd, "r") : NULL;
    const size_t at = strlen(hash);
    ok = fp != NULL && fread(hash + at, 1u, 64u, fp) == 64u && ok;
    hash[at + 64u] = '\0';
    if (fp != NULL)
    {
        (void)pclose(fp);
    }
    ok = ok && wf_file_has(record, hash) && wf_file_has(record, wanted[0]) && wf_file_has(record, wanted[1]);
    if (!ok)
    {
        fprintf(stderr, "[self] FAIL: --opt-verify=FILE must record the object, five functions, one of them verified, and why the others aren't:\n");
        wf_print_file_tail(log, 1024u);
        wf_print_file_tail(record, 2048u);
    }
    // In turn: a unit that doesn't compile and an output that can't be read back, which leave the record file empty; a record that
    // can't be written; and -O0, an error of the command line, which like the others changes no file.
    static const char* const what[4] = { "a unit that doesn't compile", "an output that can't be read back", "a record that can't be written", "-O0" };
    for (uint32_t i = 0u; i < 4u && ok; i += 1u)
    {
        char* bad[] = {
            (char*)cfg->wf_opt_cc_bin, i == 3u ? "-O0" : "-O2", i == 2u ? "--opt-verify=/dev/full" : option, "-c", src[i == 0u ? 1u : 0u], "-o", i == 1u ? "/dev/null" : obj[1], NULL,
        };
        struct stat st;
        ok = wf_write_text(record, "old") && wf_write_text(obj[1], "old") && wf_run_proc(bad, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 1 && stat(record, &st) == 0 &&
             (st.st_size == 0) == (i < 2u) && wf_path_exists(obj[1]) == (i == 1u || i == 3u);
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: --opt-verify=FILE with %s must fail, and leave %s:\n", what[i], i < 2u ? "no old record" : i == 2u ? "no object" : "every file as it was");
            wf_print_file_tail(log, 1024u);
        }
    }
    return ok && wf_opt_record_collisions(cfg);
}

// --opt-verify runs its checkers on each optimized function, and says so, and without it nothing runs them (#5524). That they
// find faults is wf_opt_ir_test's and wf_opt_b2_test --faults' to show.
static bool wf_opt_verifies(const WfGateCfg* cfg)
{
    char src[PATH_MAX], obj[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/opt_verified.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/opt_verified.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_verified.log", cfg->tmp_dir);
    bool ok = wf_write_text(src, "int kept(int x) { __asm__(\"mfence\"); return x; }\nint made(int x) { return x * 3 + 1; }\n");
    for (uint32_t i = 0u; i < 2u && ok; i += 1u)
    {
        char* av[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-list", "-c", src, "-o", obj, i != 0u ? "--opt-verify" : NULL, NULL };
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_file_has(log, "wf_opt_fn: 0 kept O0\n") &&
             wf_file_has(log, i != 0u ? "wf_opt_fn: 1 made optimized verified\n" : "wf_opt_fn: 1 made optimized\n");
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: --opt-list %s --opt-verify must say that `made` was optimized and %s:\n", i != 0u ? "with" : "without", i != 0u ? "verified" : "nothing more");
            wf_print_file_tail(log, 1024u);
        }
    }
    // Valid functions that a checker once rejected, and vectors and their builtins (#5994), at levels of the architecture: each
    // function is optimized and verified, and does what clang's code does. A CPU without AVX-512 builds the x86-64-v4 programs and
    // doesn't run them: their 64-byte vectors are in zmm registers between functions (#5849).
    const bool v4_runs = __builtin_cpu_supports("x86-64-v4") != 0;
    static const char* const programs[] = { "verified", "vectors", "vectors", "vectors", "builtins", "builtins" };
    static char* const arch[] = { "-march=x86-64", "-march=x86-64", "-march=x86-64-v3", "-march=x86-64-v4", "-march=x86-64", "-march=x86-64-v4" };
    char program[PATH_MAX], exe[2][PATH_MAX], out[2][PATH_MAX];
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        snprintf(exe[i], sizeof(exe[i]), "%s/opt_verified_%u", cfg->tmp_dir, i);
        snprintf(out[i], sizeof(out[i]), "%s/opt_verified_%u.out", cfg->tmp_dir, i);
    }
    for (uint32_t p = 0u; p < sizeof(programs) / sizeof(programs[0]) && ok; p += 1u)
    {
        snprintf(program, sizeof(program), "%s/src/samples/compiler/opt/exec/%s.c", cfg->repo, programs[p]);
        char* cc_opt[] = { (char*)cfg->wf_opt_cc_bin, "-O2", arch[p], "--opt-strict", "--opt-verify", "-c", program, "-o", obj, NULL };
        char* cc_ref[] = { (char*)cfg->clang_bin, "-O0", "-w", program, "-o", exe[1], NULL };
        char* ld[] = { obj, "-o", exe[0], NULL };
        const bool again = p != 0u && programs[p] == programs[p - 1u]; // clang's is there
        const bool runs = v4_runs || strcmp(arch[p], "-march=x86-64-v4") != 0;
        ok = (again || (wf_run_proc(cc_ref, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 && wf_opt_run_to(exe[1], cfg->tmp_dir, out[1]) == 0)) &&
             wf_run_proc(cc_opt, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 && wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
             (!runs || (wf_opt_run_to(exe[0], cfg->tmp_dir, out[0]) == 0 && wf_files_equal(out[0], out[1])));
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: opt/exec/%s.c with --opt-strict --opt-verify %s:\n", programs[p], arch[p]);
            wf_print_file_tail(log, 1024u);
        }
    }
    if (ok)
    {
        printf("  [self] --opt-verify (#5524): its checkers run on each optimized function, and accept opt/exec/verified.c, vectors.c and builtins.c (#5994, at x86-64, -v3 and -v4%s), "
               "which print what clang's code does PASS\n", v4_runs ? "" : ", whose runs are SKIPPED: this CPU has no AVX-512");
    }
    return ok;
}

// Counts lines starting with "PASS " and "FAIL " in a probe log.
static bool wf_opt_wide_log_counts(const char* path, uint32_t* pass_count, uint32_t* fail_count)
{
    uint32_t passes = 0u;
    uint32_t fails = 0u;
    char line[1024];
    FILE* const fp = fopen(path, "r");
    while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
    {
        passes += strncmp(line, "PASS ", 5u) == 0 ? 1u : 0u;
        fails += strncmp(line, "FAIL ", 5u) == 0 ? 1u : 0u;
    }
    const bool ok = fp != NULL && ferror(fp) == 0;
    if (fp != NULL)
    {
        fclose(fp);
    }
    *pass_count = passes;
    *fail_count = fails;
    return ok;
}

// Whether a single line in PATH starts with STATUS ("PASS " or "FAIL ") and matches SIDE, TYPE_NAME, DIR, and optional EXTRA.
static bool wf_opt_wide_log_has_entry(const char* path, const char* status, const char* side, const char* type_name, const char* dir,
                                      const char* extra)
{
    char side_tok[64];
    char type_tok[64];
    char dir_tok[64];
    char line[1024];
    snprintf(side_tok, sizeof(side_tok), " side=%s ", side);
    snprintf(type_tok, sizeof(type_tok), " type=%s ", type_name);
    snprintf(dir_tok, sizeof(dir_tok), " dir=%s ", dir);
    const size_t status_len = strlen(status);
    bool found = false;
    FILE* const fp = fopen(path, "r");
    while (fp != NULL && !found && fgets(line, sizeof(line), fp) != NULL)
    {
        found = strncmp(line, status, status_len) == 0 && strstr(line, side_tok) != NULL && strstr(line, type_tok) != NULL &&
                strstr(line, dir_tok) != NULL && (extra == NULL || strstr(line, extra) != NULL);
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
    return found;
}

// Verifies a compiler probe log: positive runs check all 50 expected (row, direction) observations on SIDE (with named clang
// differences when IS_CLANG is true, and pinned known-defect entries on OverAligned* union rows when IS_BUSTER is true until
// wf_opt_wide_class_cold is fixed); flipped runs require exact FAIL entries on every flipped direction of FLIP_ROW on SIDE
// and exact PASS/FAIL counts so omitted observations or unrelated failures cannot pass.
static bool wf_opt_wide_check_compiler_log(const char* log, const char* side, bool is_v4, bool is_clang, bool is_buster,
                                           const char* flip_row, const char* flip_dir)
{
    static const struct
    {
        const char* name;
        bool has_ret;
        const char* clang_arg_exc;
        const char* clang_ret_exc;
        bool ret_exc_v3_only;
        bool buster_defect_v3;
        bool buster_defect_v4;
        const char* buster_defect_detail;
    } rows[13] = {
        { "V32", true, NULL, NULL, false, false, false, NULL },
        { "One32", true, NULL, NULL, false, false, false, NULL },
        { "WithFloat", true, NULL, NULL, false, false, false, NULL },
        { "V64", true, NULL, "clang exception: 64-byte vector returned without AVX-512 across registers", true, false, false, NULL },
        { "One64", true, NULL, NULL, false, false, false, NULL },
        { "WithInts", true, "clang exception: union of vector and int[8] in register",
          "clang exception: union of vector and int[8] in register", false, false, false, NULL },
        { "WithNothing", true, "clang exception: struct with empty member in memory",
          "clang exception: struct with empty member in memory", false, false, false, NULL },
        { "NoneFirst", true, "clang exception: struct with zero-length array in memory",
          "clang exception: struct with zero-length array in memory", false, false, false, NULL },
        { "NamedVarV32", false, "clang exception: named variadic vector in memory", NULL, false, false, false, NULL },
        { "OverAlignedDoubleUnion", true, NULL, NULL, false, true, true, "expected=memory observed=register(ymm0)" },
        { "OverAlignedVec16Union", true, NULL, NULL, false, true, true, "expected=memory observed=register(ymm0)" },
        { "OverAlignedVec32Union64", true, NULL, NULL, false, false, true, "expected=memory observed=register(zmm0)" },
        { "Aligned16DoubleUnion", true, NULL, NULL, false, false, false, NULL },
    };
    const uint32_t total = 50;
    const uint32_t known_fails = is_buster ? (is_v4 ? 12 : 8) : 0;
    uint32_t passes = 0;
    uint32_t fails = 0;
    bool ok = wf_opt_wide_log_counts(log, &passes, &fails);
    if (flip_row == NULL)
    {
        ok = ok && passes == total - known_fails && fails == known_fails;
        for (uint32_t r = 0; r < 13 && ok; r += 1)
        {
            const bool is_defect = is_buster && (is_v4 ? rows[r].buster_defect_v4 : rows[r].buster_defect_v3);
            const char* const status = is_defect ? "FAIL " : "PASS ";
            const char* const arg_extra = is_defect ? rows[r].buster_defect_detail : (is_clang ? rows[r].clang_arg_exc : NULL);
            const char* const ret_extra =
                is_defect ? rows[r].buster_defect_detail : (is_clang && (!rows[r].ret_exc_v3_only || !is_v4) ? rows[r].clang_ret_exc : NULL);
            ok = wf_opt_wide_log_has_entry(log, status, side, rows[r].name, "callee-arg", arg_extra) &&
                 wf_opt_wide_log_has_entry(log, status, side, rows[r].name, "caller-arg", arg_extra);
            if (ok && rows[r].has_ret)
            {
                ok = wf_opt_wide_log_has_entry(log, status, side, rows[r].name, "callee-ret", ret_extra) &&
                     wf_opt_wide_log_has_entry(log, status, side, rows[r].name, "caller-ret", ret_extra);
            }
        }
    }
    else
    {
        const bool flip_arg = strcmp(flip_dir, "arg") == 0 || strcmp(flip_dir, "both") == 0;
        const bool flip_ret = strcmp(flip_dir, "ret") == 0 || strcmp(flip_dir, "both") == 0;
        const uint32_t flip_fails = (flip_arg ? 2 : 0) + (flip_ret ? 2 : 0);
        const uint32_t want_fails = known_fails + flip_fails;
        ok = ok && fails == want_fails && passes == total - want_fails;
        if (ok)
        {
            const char* const arg_status = flip_arg ? "FAIL " : "PASS ";
            const char* const ret_status = flip_ret ? "FAIL " : "PASS ";
            const char* const arg_extra = flip_arg ? "(flipped)" : NULL;
            const char* const ret_extra = flip_ret ? "(flipped)" : NULL;
            ok = wf_opt_wide_log_has_entry(log, arg_status, side, flip_row, "callee-arg", arg_extra) &&
                 wf_opt_wide_log_has_entry(log, arg_status, side, flip_row, "caller-arg", arg_extra) &&
                 wf_opt_wide_log_has_entry(log, ret_status, side, flip_row, "callee-ret", ret_extra) &&
                 wf_opt_wide_log_has_entry(log, ret_status, side, flip_row, "caller-ret", ret_extra);
        }
    }
    return ok;
}

// Verifies a controls probe log: positive runs require exact total counts plus all register, memory, split, 8-register snapshot
// and misaligned-pointer controls; flipped runs require exact flipped FAIL entries on every targeted control direction.
static bool wf_opt_wide_check_controls_log(const char* log, bool is_v4, const char* flip_ctrl)
{
    static const char* const dirs[4] = {
        "callee-arg",
        "caller-arg",
        "callee-ret",
        "caller-ret",
    };
    const uint32_t total = is_v4 ? 25u : 22u;
    uint32_t passes = 0u;
    uint32_t fails = 0u;
    bool ok = wf_opt_wide_log_counts(log, &passes, &fails);
    if (flip_ctrl == NULL)
    {
        ok = ok && passes == total && fails == 0u;
        for (uint32_t d = 0u; d < 4u && ok; d += 1u)
        {
            ok = wf_opt_wide_log_has_entry(log, "PASS ", "controls", "ctrl_reg32", dirs[d], NULL) &&
                 wf_opt_wide_log_has_entry(log, "PASS ", "controls", "ctrl_mem32", dirs[d], NULL) &&
                 wf_opt_wide_log_has_entry(log, "PASS ", "controls", "ctrl_mem64", dirs[d], NULL) &&
                 (!is_v4 || wf_opt_wide_log_has_entry(log, "PASS ", "controls", "ctrl_reg64", dirs[d], NULL));
        }
        ok = ok && wf_opt_wide_log_has_entry(log, "PASS ", "controls", is_v4 ? "ctrl_snap8_v4" : "ctrl_snap8_v3", "caller-arg", NULL) &&
             wf_opt_wide_log_has_entry(log, "PASS ", "controls", "ctrl_misaligned32", "caller-ret", NULL);
        if (ok && !is_v4)
        {
            ok = wf_opt_wide_log_has_entry(log, "PASS ", "controls", "ctrl_split64", "callee-ret", NULL) &&
                 wf_opt_wide_log_has_entry(log, "PASS ", "controls", "ctrl_split64", "caller-ret", NULL);
        }
    }
    else
    {
        const bool is_reg = strcmp(flip_ctrl, "reg") == 0;
        const uint32_t want_fails = is_reg && !is_v4 ? 4u : 8u;
        ok = ok && fails == want_fails && passes == total - want_fails;
        for (uint32_t d = 0u; d < 4u && ok; d += 1u)
        {
            if (is_reg)
            {
                ok = wf_opt_wide_log_has_entry(log, "FAIL ", "controls", "ctrl_reg32", dirs[d], "(flipped)") &&
                     (!is_v4 || wf_opt_wide_log_has_entry(log, "FAIL ", "controls", "ctrl_reg64", dirs[d], "(flipped)"));
            }
            else
            {
                ok = wf_opt_wide_log_has_entry(log, "FAIL ", "controls", "ctrl_mem32", dirs[d], "(flipped)") &&
                     wf_opt_wide_log_has_entry(log, "FAIL ", "controls", "ctrl_mem64", dirs[d], "(flipped)");
            }
        }
    }
    return ok;
}

// Runs the SysV assembly location probes (#7194, #7234-#7237, #7240-#7241) for one width set (SET=0 for x86-64-v3/-DWIDE=32,
// SET=2 for x86-64-v4/-DWIDE=64): independent register/memory/snap8/malformed assembly controls, both sides of every active
// compiler, flipped-expectation negative checks for passing rows (arg and ret), control and clang-side flips, and rejected
// invalid flip selectors.
static bool wf_opt_wide_abi_probes(const WfGateCfg* cfg, uint32_t set, bool is_v4, bool has_gcc, const char* const* cc_names,
                                   uint32_t* probe_runs, uint32_t* probe_flips, uint32_t* probe_invalid)
{
    static const char* const core_rows[7] = {
        "V32",
        "One32",
        "WithFloat",
        "V64",
        "One64",
        "WithInts",
        "Aligned16DoubleUnion",
    };
    static const char* const clang_flip_rows[4] = {
        "WithInts",
        "OverAlignedDoubleUnion",
        "OverAlignedVec16Union",
        "OverAlignedVec32Union64",
    };
    static const char* const flip_dirs[2] = {
        "arg",
        "ret",
    };
    static const char* const ctrl_flips[2] = {
        "reg",
        "mem",
    };
    char* const width = is_v4 ? "64" : "32";
    char* const config = is_v4 ? "-march=x86-64-v4 -DWIDE=64" : "-march=x86-64-v3 -DWIDE=32";
    char exe[PATH_MAX];
    char log[PATH_MAX];
    char label[256];
    snprintf(exe, sizeof(exe), "%s/opt_wide_abi_s%u_2_2", cfg->tmp_dir, set);
    snprintf(log, sizeof(log), "%s/opt_wide_abi_probe_s%u_controls.log", cfg->tmp_dir, set);
    snprintf(label, sizeof(label), "%s controls", config);
    char* av_ctrl[] = {
        exe,
        "--probe",
        "--side",
        "controls",
        "--width",
        width,
        "--config",
        config,
        NULL,
    };
    int rc = wf_run_proc(av_ctrl, cfg->tmp_dir, "/dev/null", log, log, NULL, 0u, 30u);
    bool ok = rc == 0 && wf_opt_wide_check_controls_log(log, is_v4, NULL);
    if (!ok)
    {
        fprintf(stderr, "[self] FAIL: wide_abi probe %s (rc=%d, expected 0 with complete controls):\n", label, rc);
        wf_print_file_tail(log, 2048u);
    }
    *probe_runs += 1u;
    for (uint32_t k = 0u; k < 2u && ok; k += 1u)
    {
        snprintf(log, sizeof(log), "%s/opt_wide_abi_probe_s%u_ctrl_flip_%s.log", cfg->tmp_dir, set, ctrl_flips[k]);
        snprintf(label, sizeof(label), "%s controls --flip-control %s", config, ctrl_flips[k]);
        char* av_cf[] = {
            exe,
            "--probe",
            "--side",
            "controls",
            "--width",
            width,
            "--config",
            config,
            "--flip-control",
            (char*)ctrl_flips[k],
            NULL,
        };
        rc = wf_run_proc(av_cf, cfg->tmp_dir, "/dev/null", log, log, NULL, 0u, 30u);
        ok = rc == 1 && wf_opt_wide_check_controls_log(log, is_v4, ctrl_flips[k]);
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: wide_abi probe %s (rc=%d, expected 1 with exact control flips):\n", label, rc);
            wf_print_file_tail(log, 2048u);
        }
        *probe_flips += 1u;
    }
    for (uint32_t c = 0u; c < 4u && ok; c += 1u)
    {
        if (c == 1u && !has_gcc)
        {
            continue;
        }
        const bool is_buster = c >= 2u;
        const int want_rc = is_buster ? 1 : 0;
        char* const mode = c == 0u ? "clang" : "psabi";
        for (uint32_t side = 0u; side < 2u && ok; side += 1u)
        {
            char* const side_str = side == 0u ? "a" : "b";
            snprintf(exe, sizeof(exe), "%s/opt_wide_abi_s%u_%u_%u", cfg->tmp_dir, set, side == 0u ? c : 2u, side == 0u ? 2u : c);
            snprintf(log, sizeof(log), "%s/opt_wide_abi_probe_s%u_c%u_%s.log", cfg->tmp_dir, set, c, side_str);
            snprintf(label, sizeof(label), "%s %s side %s", config, cc_names[c], side_str);
            char* av_cc[] = {
                exe,
                "--probe",
                "--side",
                side_str,
                "--width",
                width,
                "--compiler",
                (char*)cc_names[c],
                "--config",
                config,
                "--mode",
                mode,
                NULL,
            };
            rc = wf_run_proc(av_cc, cfg->tmp_dir, "/dev/null", log, log, NULL, 0u, 30u);
            ok = rc == want_rc && wf_opt_wide_check_compiler_log(log, side_str, is_v4, c == 0u, is_buster, NULL, NULL);
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: wide_abi probe %s (rc=%d, expected %d with 50 observations):\n", label, rc, want_rc);
                wf_print_file_tail(log, 2048u);
            }
            *probe_runs += 1u;
        }
    }
    snprintf(exe, sizeof(exe), "%s/opt_wide_abi_s%u_3_2", cfg->tmp_dir, set);
    for (uint32_t r = 0u; r < 7u && ok; r += 1u)
    {
        for (uint32_t d = 0u; d < 2u && ok; d += 1u)
        {
            snprintf(log, sizeof(log), "%s/opt_wide_abi_probe_s%u_flip_%s_%s.log", cfg->tmp_dir, set, core_rows[r], flip_dirs[d]);
            snprintf(label, sizeof(label), "%s buster-opt -O2 --flip-row %s --flip-dir %s", config, core_rows[r], flip_dirs[d]);
            char* av_flip[] = {
                exe,
                "--probe",
                "--side",
                "a",
                "--width",
                width,
                "--compiler",
                (char*)cc_names[3],
                "--config",
                config,
                "--mode",
                "psabi",
                "--flip-row",
                (char*)core_rows[r],
                "--flip-dir",
                (char*)flip_dirs[d],
                NULL,
            };
            rc = wf_run_proc(av_flip, cfg->tmp_dir, "/dev/null", log, log, NULL, 0u, 30u);
            ok = rc == 1 && wf_opt_wide_check_compiler_log(log, "a", is_v4, false, true, core_rows[r], flip_dirs[d]);
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: wide_abi probe %s (rc=%d, expected 1 with exact flipped directions):\n", label, rc);
                wf_print_file_tail(log, 2048u);
            }
            *probe_flips += 1u;
        }
    }
    snprintf(exe, sizeof(exe), "%s/opt_wide_abi_s%u_0_2", cfg->tmp_dir, set);
    for (uint32_t r = 0; r < 4 && ok; r += 1)
    {
        snprintf(log, sizeof(log), "%s/opt_wide_abi_probe_s%u_flip_clang_%s.log", cfg->tmp_dir, set, clang_flip_rows[r]);
        snprintf(label, sizeof(label), "%s clang --flip-row %s", config, clang_flip_rows[r]);
        char* av_cflip[] = {
            exe,
            "--probe",
            "--side",
            "a",
            "--width",
            width,
            "--compiler",
            (char*)cc_names[0],
            "--config",
            config,
            "--mode",
            "clang",
            "--flip-row",
            (char*)clang_flip_rows[r],
            "--flip-dir",
            "both",
            NULL,
        };
        rc = wf_run_proc(av_cflip, cfg->tmp_dir, "/dev/null", log, log, NULL, 0u, 30u);
        ok = rc == 1 && wf_opt_wide_check_compiler_log(log, "a", is_v4, true, false, clang_flip_rows[r], "both");
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: wide_abi probe %s (rc=%d, expected 1 with exact flipped directions):\n", label, rc);
            wf_print_file_tail(log, 2048u);
        }
        *probe_flips += 1u;
    }
    // Reject ignored or impossible flip selectors (controls vs rows, flip in report mode, ret on a row without results, bare --flip-dir).
    if (ok)
    {
        snprintf(exe, sizeof(exe), "%s/opt_wide_abi_s%u_2_2", cfg->tmp_dir, set);
        char* bad_ctrl_row[] = { exe, "--probe", "--side", "controls", "--width", width, "--flip-row", "V32", NULL };
        char* bad_row_ctrl[] = { exe, "--probe", "--side", "a", "--width", width, "--flip-control", "reg", NULL };
        char* bad_report_flip[] = { exe, "--probe", "--side", "a", "--width", width, "--mode", "report", "--flip-row", "V32", "--flip-dir", "arg", NULL };
        char* bad_noret[] = { exe, "--probe", "--side", "a", "--width", width, "--flip-row", "NamedVarV32", "--flip-dir", "ret", NULL };
        char* bad_bare_dir[] = { exe, "--probe", "--side", "a", "--width", width, "--flip-dir", "arg", NULL };
        char* const* const bad_avs[5] = {
            bad_ctrl_row,
            bad_row_ctrl,
            bad_report_flip,
            bad_noret,
            bad_bare_dir,
        };
        static const char* const bad_names[5] = {
            "controls_with_flip_row",
            "row_with_flip_control",
            "report_with_flip",
            "NamedVarV32_flip_ret",
            "bare_flip_dir",
        };
        for (uint32_t b = 0u; b < 5u && ok; b += 1u)
        {
            snprintf(log, sizeof(log), "%s/opt_wide_abi_probe_s%u_bad_%s.log", cfg->tmp_dir, set, bad_names[b]);
            snprintf(label, sizeof(label), "%s invalid selector %s", config, bad_names[b]);
            rc = wf_run_proc(bad_avs[b], cfg->tmp_dir, "/dev/null", log, log, NULL, 0u, 30u);
            ok = rc == 2 && wf_file_has(log, "FAIL:");
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: wide_abi probe %s (rc=%d, expected 2 with FAIL:):\n", label, rc);
                wf_print_file_tail(log, 1024u);
            }
            *probe_invalid += 1u;
        }
    }
    return ok;
}

typedef struct WfWideOuSpec WfWideOuSpec;
struct WfWideOuSpec
{
    const char* name;
    bool ret_sret_sig11;
};

// Strictly verifies a wide_overaligned_union / wide_overaligned_union_ext log:
// - Rejects any ERROR line, truncated line, malformed line, unknown case/direction, or duplicate (case, dir).
// - Requires every expected (case, dir) to appear exactly once.
// - On controls and compatible pairings (!IS_CROSS), requires PASS for every observation.
// - On cross pairings (IS_CROSS), distinguishes observed MISMATCH from allowed SIGSEGV:
//     * Clang/GCC caller -> Buster callee: MISMATCH only (no signal allowed).
//     * Buster caller -> Clang/GCC callee on *_ret* cases (ret_sret_sig11): SIGNAL sig=11 (SIGSEGV) only.
//     * Buster caller -> Clang/GCC callee on arg cases: MISMATCH or SIGNAL sig=11 (SIGSEGV) only; any other signal fails.
static bool wf_opt_wide_ou_check_log(const char* path, const WfWideOuSpec* cases, uint32_t case_count, bool is_cross,
                                     bool a_is_buster, bool b_is_buster)
{
    uint32_t seen[16][2] = { { 0 } };
    char sigsegv_tok[24];
    char line[256];
    snprintf(sigsegv_tok, sizeof(sigsegv_tok), "sig=%d", SIGSEGV);
    bool ok = case_count > 0 && case_count <= 16;
    FILE* const fp = ok ? fopen(path, "r") : NULL;
    ok = ok && fp != NULL;
    while (ok && fgets(line, sizeof(line), fp) != NULL)
    {
        char kind[32] = "";
        char name[64] = "";
        char dir[16] = "";
        char extra[64] = "";
        char junk[8] = "";
        const bool has_nl = strchr(line, '\n') != NULL;
        const int fields = has_nl ? sscanf(line, "%31s %63s %15s %63s %7s", kind, name, dir, extra, junk) : 0;
        const bool is_pass = fields == 3 && strcmp(kind, "PASS") == 0;
        const bool is_mismatch = fields == 3 && strcmp(kind, "MISMATCH") == 0;
        const bool is_sigsegv = fields == 4 && strcmp(kind, "SIGNAL") == 0 && strcmp(extra, sigsegv_tok) == 0;
        ok = has_nl && (is_pass || is_mismatch || is_sigsegv);
        int dir_idx = -1;
        uint32_t idx = case_count;
        if (ok)
        {
            dir_idx = strcmp(dir, "a->b") == 0 ? 0 : (strcmp(dir, "b->a") == 0 ? 1 : -1);
            for (uint32_t c = 0; c < case_count && idx == case_count; c += 1)
            {
                if (strcmp(name, cases[c].name) == 0)
                {
                    idx = c;
                }
            }
            ok = dir_idx >= 0 && idx < case_count;
        }
        if (ok)
        {
            seen[idx][dir_idx] += 1;
            ok = seen[idx][dir_idx] == 1;
        }
        if (ok)
        {
            if (!is_cross)
            {
                ok = is_pass;
            }
            else
            {
                const bool caller_is_buster = dir_idx == 0 ? a_is_buster : b_is_buster;
                if (!caller_is_buster)
                {
                    ok = is_mismatch;
                }
                else if (cases[idx].ret_sret_sig11)
                {
                    ok = is_sigsegv;
                }
                else
                {
                    ok = is_mismatch || is_sigsegv;
                }
            }
        }
    }
    if (fp != NULL)
    {
        ok = ok && ferror(fp) == 0;
        fclose(fp);
    }
    for (uint32_t c = 0; c < case_count && ok; c += 1)
    {
        ok = seen[c][0] == 1 && seen[c][1] == 1;
    }
    return ok;
}

// Negative controls on a real cross-pair binary (clang side a x buster-opt -O2 side b) and its logs proving that the
// runner and wf_opt_wide_ou_check_log reject: (1) a failed child launch (distinct exit 2 + ERROR line, unchanged totals),
// (2) an unexpected signal (SIGABRT with rc=1 and unchanged totals), (3) a disallowed SIGSEGV on a Clang->Buster
// MISMATCH-only direction (rc=1, unchanged totals), (4) missing/duplicated observations with unchanged totals on both
// --defects and --controls, and (5) malformed logs (blank first line, two-field first line, truncated final record
// without newline, and non-canonical signal spelling).
static bool wf_opt_wide_ou_negative_controls(const WfGateCfg* cfg, uint32_t set, const char* exe, const WfWideOuSpec* ctl_cases,
                                             uint32_t ctl_count, const WfWideOuSpec* def_cases, uint32_t def_count, uint32_t* neg_runs)
{
    static const struct
    {
        const char* tag;
        const char* mode;
        const char* flag;
        int want_rc;
        bool is_defects;
        const char* want_sub;
    } neg[5] = {
        { "fork_fail", "--defects", "--inject-fork-fail", 2, true, "ERROR a_m4_min a->b fork" },
        { "sigabrt", "--defects", "--inject-sigabrt", 1, true, "SIGNAL a_m4_min a->b sig=6" },
        { "sigsegv_disallowed", "--defects", "--inject-sigsegv", 1, true, "SIGNAL a_m4_min a->b sig=11" },
        { "dup_defects", "--defects", "--inject-dup", 1, true, "MISMATCH a_m4_min a->b" },
        { "dup_controls", "--controls", "--inject-dup", 0, false, "PASS spill_a a->b" },
    };
    bool ok = true;
    for (uint32_t i = 0; i < 5 && ok; i += 1)
    {
        char log[PATH_MAX];
        snprintf(log, sizeof(log), "%s/opt_wide_ou_s%u_neg_%s.log", cfg->tmp_dir, set, neg[i].tag);
        char* av[] = { (char*)exe, (char*)neg[i].mode, (char*)neg[i].flag, NULL };
        const int rc = wf_run_proc(av, cfg->tmp_dir, "/dev/null", log, log, NULL, 0, 30);
        const WfWideOuSpec* const specs = neg[i].is_defects ? def_cases : ctl_cases;
        const uint32_t count = neg[i].is_defects ? def_count : ctl_count;
        uint32_t lines = 0;
        char buf[256];
        FILE* const fp = fopen(log, "r");
        while (fp != NULL && fgets(buf, sizeof(buf), fp) != NULL)
        {
            lines += 1;
        }
        if (fp != NULL)
        {
            fclose(fp);
        }
        const bool accepted = wf_opt_wide_ou_check_log(log, specs, count, neg[i].is_defects, false, true);
        ok = rc == neg[i].want_rc && lines == count * 2 && wf_file_has(log, neg[i].want_sub) && !accepted;
        *neg_runs += 1;
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: opt/exec/wide_overaligned_union.c negative control %s (rc=%d want %d, lines=%u/%u, accepted=%d):\n",
                    neg[i].tag, rc, neg[i].want_rc, lines, count * 2, accepted ? 1 : 0);
            wf_print_file_tail(log, 2048);
        }
    }
    if (ok)
    {
        char good_ctl[PATH_MAX];
        char good_def[PATH_MAX];
        char ctl_text[4096] = "";
        char def_text[4096] = "";
        snprintf(good_ctl, sizeof(good_ctl), "%s/opt_wide_ou_s%u_0_3.ctl", cfg->tmp_dir, set);
        snprintf(good_def, sizeof(good_def), "%s/opt_wide_ou_s%u_0_3.def", cfg->tmp_dir, set);
        FILE* const fc = fopen(good_ctl, "rb");
        const size_t ctl_len = fc != NULL ? fread(ctl_text, 1, sizeof(ctl_text) - 2, fc) : 0;
        if (fc != NULL)
        {
            fclose(fc);
        }
        ctl_text[ctl_len] = '\0';
        FILE* const fd = fopen(good_def, "rb");
        const size_t def_len = fd != NULL ? fread(def_text, 1, sizeof(def_text) - 2, fd) : 0;
        if (fd != NULL)
        {
            fclose(fd);
        }
        def_text[def_len] = '\0';
        ok = ctl_len > 1 && ctl_len < sizeof(ctl_text) - 2 && ctl_text[ctl_len - 1] == '\n' &&
             def_len > 1 && def_len < sizeof(def_text) - 2 && def_text[def_len - 1] == '\n';
        char blank_text[4096] = "";
        char trunc_text[4096] = "";
        char noncanon_text[4096] = "";
        if (ok)
        {
            snprintf(blank_text, sizeof(blank_text), "\n%s", ctl_text);
            memcpy(trunc_text, ctl_text, ctl_len - 1);
            trunc_text[ctl_len - 1] = '\0';
            char sig_pat[24];
            snprintf(sig_pat, sizeof(sig_pat), "sig=%d", SIGSEGV);
            const char* const hit = strstr(def_text, sig_pat);
            ok = hit != NULL;
            if (ok)
            {
                const size_t prefix = (size_t)(hit - def_text);
                snprintf(noncanon_text, sizeof(noncanon_text), "%.*ssig=0%d%s", (int)prefix, def_text, SIGSEGV, hit + strlen(sig_pat));
            }
        }
        const struct
        {
            const char* tag;
            const char* text;
            bool is_defects;
        } malformed[4] = {
            { "blank_first", blank_text, false },
            { "two_field_first", "PASS spill_a\n", false },
            { "truncated_final", trunc_text, false },
            { "noncanon_sig", noncanon_text, true },
        };
        for (uint32_t m = 0; m < 4 && ok; m += 1)
        {
            char mlog[PATH_MAX];
            snprintf(mlog, sizeof(mlog), "%s/opt_wide_ou_s%u_neg_%s.log", cfg->tmp_dir, set, malformed[m].tag);
            const WfWideOuSpec* const specs = malformed[m].is_defects ? def_cases : ctl_cases;
            const uint32_t count = malformed[m].is_defects ? def_count : ctl_count;
            ok = wf_write_text(mlog, malformed[m].text) && !wf_opt_wide_ou_check_log(mlog, specs, count, malformed[m].is_defects, false, true);
            *neg_runs += 1;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/wide_overaligned_union.c malformed log negative control %s was not rejected\n",
                        malformed[m].tag);
            }
        }
    }
    return ok;
}

// Separate GNU-extension diagnostic (src/samples/compiler/opt/exec/wide_overaligned_union_ext.c): a struct with only
// an unnamed bit-field (no named members, undefined under C17 6.7.2.1p8) kept out of the defined-C matrix while still
// guarding the si.first_field == 0u branch in wf_opt_wide_class_cold across x86-64-v3 compiler pairings.
static bool wf_opt_wide_ou_ext_diagnostic(const WfGateCfg* cfg, bool has_gcc, uint32_t* ext_pairs)
{
    static const WfWideOuSpec ext_case[1] = {
        { "padonly32_m4", false },
    };
    const struct
    {
        const char* name;
        const char* bin;
        const char* level;
    } cc[4] = {
        { "clang", cfg->clang_bin, "-O0" },
        { "gcc", "gcc", "-O0" },
        { "buster-opt -O0", cfg->wf_opt_cc_bin, "-O0" },
        { "buster-opt -O2", cfg->wf_opt_cc_bin, "-O2" },
    };
    const bool use[4] = { true, has_gcc, true, true };
    char src[PATH_MAX];
    char log[PATH_MAX];
    char main_o[PATH_MAX];
    char obj[4][2][PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/wide_overaligned_union_ext.c", cfg->repo);
    snprintf(log, sizeof(log), "%s/opt_wide_ou_ext.log", cfg->tmp_dir);
    snprintf(main_o, sizeof(main_o), "%s/opt_wide_ou_ext_main.o", cfg->tmp_dir);
    char* cc_main[] = {
        (char*)cfg->clang_bin,
        "-std=gnu17",
        "-O2",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-DEXT_MAIN",
        "-c",
        src,
        "-o",
        main_o,
        NULL,
    };
    bool ok = wf_run_proc(cc_main, cfg->tmp_dir, NULL, log, log, NULL, 0, 60) == 0;
    if (!ok)
    {
        fprintf(stderr, "[self] FAIL: opt/exec/wide_overaligned_union_ext.c (-DEXT_MAIN) doesn't compile:\n");
        wf_print_file_tail(log, 2048);
    }
    for (uint32_t i = 0; i < 8 && ok; i += 1)
    {
        const uint32_t c = i / 2;
        const bool b = (i & 1) != 0;
        if (!use[c])
        {
            continue;
        }
        char rep_log[PATH_MAX];
        snprintf(obj[c][b], sizeof(obj[c][b]), "%s/opt_wide_ou_ext_%u%s.o", cfg->tmp_dir, c, b ? "b" : "a");
        snprintf(rep_log, sizeof(rep_log), "%s/opt_wide_ou_ext_%u%s.rep", cfg->tmp_dir, c, b ? "b" : "a");
        char* av[] = {
            (char*)cc[c].bin,
            (char*)cc[c].level,
            "-std=gnu17",
            "-march=x86-64-v3",
            b ? "-DSIDE=b" : "-DSIDE=a",
            b ? "-DOTHER=a" : "-DOTHER=b",
            "-c",
            src,
            "-o",
            obj[c][b],
            c == 3 ? "--opt-report" : NULL,
            c == 3 ? "--opt-verify" : NULL,
            NULL,
        };
        const int rc = wf_run_proc(av, cfg->tmp_dir, NULL, rep_log, rep_log, NULL, 0, 60);
        const uint32_t fallbacks = c == 3 ? wf_opt_reported(rep_log) : 0;
        ok = rc == 0 && fallbacks == 0;
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: opt/exec/wide_overaligned_union_ext.c: %s side %s (rc=%d, fallbacks=%u):\n",
                    cc[c].name, b ? "b" : "a", rc, fallbacks);
            wf_print_file_tail(rep_log, 2048);
        }
    }
    for (uint32_t i = 0; i < 16 && ok; i += 1)
    {
        const uint32_t x = i / 4;
        const uint32_t y = i % 4;
        if (!use[x] || !use[y])
        {
            continue;
        }
        char exe[PATH_MAX];
        char run_log[PATH_MAX];
        snprintf(exe, sizeof(exe), "%s/opt_wide_ou_ext_%u_%u", cfg->tmp_dir, x, y);
        snprintf(run_log, sizeof(run_log), "%s/opt_wide_ou_ext_%u_%u.out", cfg->tmp_dir, x, y);
        char* ld[] = { obj[x][0], obj[y][1], main_o, "-o", exe, NULL };
        ok = wf_link(cfg, ld, false, cfg->tmp_dir, log, 60);
        if (ok)
        {
            char* av_run[] = { exe, NULL };
            const int rc = wf_run_proc(av_run, cfg->tmp_dir, "/dev/null", run_log, run_log, NULL, 0, 30);
            const bool cross = (x < 2) != (y < 2);
            const int want_rc = cross ? 1 : 0;
            ok = rc == want_rc && wf_opt_wide_ou_check_log(run_log, ext_case, 1, cross, x >= 2, y >= 2);
            *ext_pairs += 1;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/wide_overaligned_union_ext.c (%s x %s): rc=%d (want %d):\n",
                        cc[x].name, cc[y].name, rc, want_rc);
                wf_print_file_tail(run_log, 2048);
            }
        }
        else
        {
            fprintf(stderr, "[self] FAIL: opt/exec/wide_overaligned_union_ext.c: link %s x %s failed:\n", cc[x].name, cc[y].name);
            wf_print_file_tail(log, 2048);
        }
    }
    return ok;
}

// src/samples/compiler/opt/exec/wide_overaligned_union.c (#7234-#7237, #7240-#7241): minimal defined-C active-member
// regression test for unions containing a >16-byte nested aggregate whose upper eightbytes are not SSEUP. Verifies zero
// -O2 fallbacks, every expected case and direction exactly once with distinct MISMATCH vs allowed SIGSEGV checks,
// negative harness controls (failed launch, unexpected signal, disallowed signal, duplicate/missing with unchanged totals),
// and the separate GNU-extension first_field == 0 diagnostic (wide_overaligned_union_ext.c).
static bool wf_opt_wide_overaligned_union(const WfGateCfg* cfg, bool has_gcc, bool v4_runs)
{
    static const WfWideOuSpec def_cases_all[14] = {
        { "a_m4_min", false },
        { "a_m4_sep", false },
        { "a_m3_active", false },
        { "a_dir_m4", false },
        { "a_ret_m4", true },
        { "b_m7_min", false },
        { "b_m7_ctx", false },
        { "b_m6_active", false },
        { "b_dir_m7", false },
        { "b_ret_m7", true },
        { "inner_u32_m4", false },
        { "bf24_m4", false },
        { "v4_al64_v64", false },
        { "v4_al64_v64_ret", true },
    };
    static const WfWideOuSpec ctl_cases_all[9] = {
        { "spill_a", false },
        { "spill_b", false },
        { "ctl_al16", false },
        { "ctl_plain_v16", false },
        { "ctl_v32_al32", false },
        { "ctl_fld_al32", false },
        { "ctl_s11_pad", false },
        { "ctl_v4_v32_plain", false },
        { "ctl_v4_d16", false },
    };
    const struct
    {
        const char* name;
        const char* bin;
        const char* level;
    } cc[4] = {
        { "clang", cfg->clang_bin, "-O0" },
        { "gcc", "gcc", "-O0" },
        { "buster-opt -O0", cfg->wf_opt_cc_bin, "-O0" },
        { "buster-opt -O2", cfg->wf_opt_cc_bin, "-O2" },
    };
    const bool use[4] = { true, has_gcc, true, true };
    char src[PATH_MAX];
    char main_src[PATH_MAX];
    char log[PATH_MAX];
    char rep_log[PATH_MAX];
    char main_o[PATH_MAX];
    char obj[4][2][PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/wide_overaligned_union.c", cfg->repo);
    snprintf(main_src, sizeof(main_src), "%s/src/samples/compiler/opt/exec/wide_overaligned_union_main.c", cfg->repo);
    snprintf(log, sizeof(log), "%s/opt_wide_ou.log", cfg->tmp_dir);
    uint32_t pairs = 0;
    uint32_t pairs_run = 0;
    uint32_t neg_runs = 0;
    uint32_t ext_pairs = 0;
    bool ok = true;
    for (uint32_t set = 0; set < 2 && ok; set += 1)
    {
        const bool is_v4 = set != 0;
        const bool runs = !is_v4 || v4_runs;
        char* const arch = is_v4 ? "-march=x86-64-v4" : "-march=x86-64-v3";
        char* const wide = is_v4 ? "-DWIDE=64" : "-DWIDE=32";
        const uint32_t ctl_count = is_v4 ? 9 : 7;
        const uint32_t def_count = is_v4 ? 14 : 12;
        snprintf(main_o, sizeof(main_o), "%s/opt_wide_ou_s%u_main.o", cfg->tmp_dir, set);
        char* cc_main[] = {
            (char*)cfg->clang_bin,
            "-std=c17",
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            wide,
            "-c",
            main_src,
            "-o",
            main_o,
            NULL,
        };
        ok = wf_run_proc(cc_main, cfg->tmp_dir, NULL, log, log, NULL, 0, 60) == 0;
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: opt/exec/wide_overaligned_union_main.c (%s) doesn't compile:\n", wide);
            wf_print_file_tail(log, 2048);
        }
        for (uint32_t i = 0; i < 8 && ok; i += 1)
        {
            const uint32_t c = i / 2;
            const bool b = (i & 1) != 0;
            if (!use[c])
            {
                continue;
            }
            snprintf(obj[c][b], sizeof(obj[c][b]), "%s/opt_wide_ou_s%u_%u%s.o", cfg->tmp_dir, set, c, b ? "b" : "a");
            snprintf(rep_log, sizeof(rep_log), "%s/opt_wide_ou_s%u_%u%s.rep", cfg->tmp_dir, set, c, b ? "b" : "a");
            char* av[] = {
                (char*)cc[c].bin,
                (char*)cc[c].level,
                "-std=gnu17",
                arch,
                wide,
                b ? "-DSIDE=b" : "-DSIDE=a",
                b ? "-DOTHER=a" : "-DOTHER=b",
                "-c",
                src,
                "-o",
                obj[c][b],
                c == 3 ? "--opt-report" : NULL,
                c == 3 ? "--opt-verify" : NULL,
                NULL,
            };
            const int rc = wf_run_proc(av, cfg->tmp_dir, NULL, rep_log, rep_log, NULL, 0, 60);
            const uint32_t fallbacks = c == 3 ? wf_opt_reported(rep_log) : 0;
            ok = rc == 0 && fallbacks == 0;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/wide_overaligned_union.c: %s %s %s side %s (rc=%d, fallbacks=%u):\n",
                        cc[c].name, arch, wide, b ? "b" : "a", rc, fallbacks);
                wf_print_file_tail(rep_log, 2048);
            }
        }
        for (uint32_t i = 0; i < 16 && ok; i += 1)
        {
            const uint32_t x = i / 4;
            const uint32_t y = i % 4;
            if (!use[x] || !use[y])
            {
                continue;
            }
            char exe[PATH_MAX];
            char ctl_log[PATH_MAX];
            char def_log[PATH_MAX];
            snprintf(exe, sizeof(exe), "%s/opt_wide_ou_s%u_%u_%u", cfg->tmp_dir, set, x, y);
            snprintf(ctl_log, sizeof(ctl_log), "%s/opt_wide_ou_s%u_%u_%u.ctl", cfg->tmp_dir, set, x, y);
            snprintf(def_log, sizeof(def_log), "%s/opt_wide_ou_s%u_%u_%u.def", cfg->tmp_dir, set, x, y);
            char* ld[] = { obj[x][0], obj[y][1], main_o, "-o", exe, NULL };
            ok = wf_link(cfg, ld, false, cfg->tmp_dir, log, 60);
            pairs += 1;
            if (ok && runs)
            {
                char* av_ctl[] = { exe, "--controls", NULL };
                char* av_def[] = { exe, "--defects", NULL };
                const int rc_ctl = wf_run_proc(av_ctl, cfg->tmp_dir, "/dev/null", ctl_log, ctl_log, NULL, 0, 30);
                const bool ctl_ok = rc_ctl == 0 && wf_opt_wide_ou_check_log(ctl_log, ctl_cases_all, ctl_count, false, x >= 2, y >= 2);
                const int rc_def = wf_run_proc(av_def, cfg->tmp_dir, "/dev/null", def_log, def_log, NULL, 0, 30);
                const bool cross = (x < 2) != (y < 2);
                const int want_rc = cross ? 1 : 0;
                const bool def_ok = rc_def == want_rc && wf_opt_wide_ou_check_log(def_log, def_cases_all, def_count, cross, x >= 2, y >= 2);
                ok = ctl_ok && def_ok;
                pairs_run += 1;
                if (!ok)
                {
                    fprintf(stderr,
                            "[self] FAIL: opt/exec/wide_overaligned_union.c %s %s (%s x %s): ctl rc=%d ok=%d, def rc=%d (want %d) ok=%d:\n",
                            arch, wide, cc[x].name, cc[y].name, rc_ctl, ctl_ok ? 1 : 0, rc_def, want_rc, def_ok ? 1 : 0);
                    wf_print_file_tail(ctl_ok ? def_log : ctl_log, 2048);
                }
            }
            else if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/wide_overaligned_union.c %s %s: link %s x %s failed:\n", arch, wide, cc[x].name, cc[y].name);
                wf_print_file_tail(log, 2048);
            }
        }
        if (ok && runs)
        {
            char neg_exe[PATH_MAX];
            snprintf(neg_exe, sizeof(neg_exe), "%s/opt_wide_ou_s%u_0_3", cfg->tmp_dir, set);
            ok = wf_opt_wide_ou_negative_controls(cfg, set, neg_exe, ctl_cases_all, ctl_count, def_cases_all, def_count, &neg_runs);
        }
    }
    if (ok)
    {
        ok = wf_opt_wide_ou_ext_diagnostic(cfg, has_gcc, &ext_pairs);
    }
    if (ok)
    {
        printf("  [self] over-aligned nested-aggregate unions (#7234-#7237, #7240-#7241): opt/exec/wide_overaligned_union.c, %u pairings (%u run) "
               "with zero -O2 fallbacks, strict per-case/direction checks, %u negative harness controls, and %u GNU-extension pairings "
               "(wide_overaligned_union_ext.c)%s PASS\n",
               pairs, pairs_run, neg_runs, ext_pairs, v4_runs ? "" : " (x86-64-v4 runs SKIPPED: this CPU has no AVX-512)");
    }
    return ok;
}

// src/samples/compiler/opt/exec/wide_abi.c: vectors wider than 16 bytes, and structs and unions that hold one, between compilers
// that have an AVX target (#5849, #7194). Its two sides come from every two of clang, gcc, -O0's lowering and the optimizing
// path, for x86-64-v3 (-DWIDE=32) and x86-64-v4 (-DWIDE=64). Both sides receive the same explicit width selector rather than
// asking __AVX512F__. Where clang passes some of them in its own way, wavefront does what the psABI says, as gcc does, and the
// pairs without clang pass those too (-DPSABI). SysV assembly probes in abi_main.c directly observe callee/caller argument and
// result places alongside independent register/memory/malformed controls and flipped-expectation negative checks. A CPU without
// AVX-512 builds and links all x86-64-v4 programs and executes none of them.
static bool wf_opt_wide_abi(const WfGateCfg* cfg)
{
    const struct
    {
        const char* name;
        const char* bin;
        const char* level;
    } cc[4] = {
        { "clang", cfg->clang_bin, "-O0" },
        { "gcc", "gcc", "-O0" },
        { "buster-opt -O0", cfg->wf_opt_cc_bin, "-O0" },
        { "buster-opt -O2", cfg->wf_opt_cc_bin, "-O2" },
    };
    const char* const cc_names[4] = {
        cc[0].name,
        cc[1].name,
        cc[2].name,
        cc[3].name,
    };
    char log[PATH_MAX];
    char src[2][PATH_MAX];
    char main_o[PATH_MAX];
    char obj[4][2][PATH_MAX];
    snprintf(log, sizeof(log), "%s/opt_wide_abi.log", cfg->tmp_dir);
    snprintf(src[0], sizeof(src[0]), "%s/src/samples/compiler/opt/exec/wide_abi.c", cfg->repo);
    snprintf(src[1], sizeof(src[1]), "%s/src/samples/compiler/opt/exec/abi_main.c", cfg->repo);
    snprintf(main_o, sizeof(main_o), "%s/opt_wide_abi_main.o", cfg->tmp_dir);
    char* cc_main[] = {
        (char*)cfg->clang_bin,
        "-DWIDE_PROBE",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-c",
        src[1],
        "-o",
        main_o,
        NULL,
    };
    char* gcc_version[] = { "gcc", "--version", NULL };
    const bool has_gcc = wf_run_proc(gcc_version, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    const bool v4_runs = __builtin_cpu_supports("x86-64-v4") != 0;
    bool ok = wf_run_proc(cc_main, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[self] FAIL: opt/exec/abi_main.c (-DWIDE_PROBE) doesn't compile:\n");
        wf_print_file_tail(log, 2048u);
    }
    uint32_t pairs = 0u;
    uint32_t pairs_run = 0u;
    uint32_t gcc_pairs = 0u; // with -DPSABI, what clang does in another way, against gcc
    uint32_t probe_runs = 0u;
    uint32_t probe_flips = 0u;
    uint32_t probe_invalid = 0u;
    for (uint32_t set = 0u; set < 4u && ok; set += 1u)
    {
        const bool psabi = (set & 1u) != 0u;
        const bool is_v4 = (set & 2u) != 0u;
        const bool runs = !is_v4 || v4_runs;
        char* const arch = is_v4 ? "-march=x86-64-v4" : "-march=x86-64-v3";
        char* const wide = is_v4 ? "-DWIDE=64" : "-DWIDE=32";
        bool use[4] = { !psabi, has_gcc, true, true };
        for (uint32_t i = 0u; i < 8u && ok; i += 1u)
        {
            const uint32_t c = i / 2u;
            const bool b = (i & 1u) != 0u;
            snprintf(obj[c][b], sizeof(obj[c][b]), "%s/opt_wide_abi_s%u_%u%s.o", cfg->tmp_dir, set, c, b ? "b" : "a");
            // What follows the object is for the optimizing path alone: it puts a vzeroupper where one belongs (#6125).
            char* av[] = {
                (char*)cc[c].bin, (char*)cc[c].level, "-std=gnu17", "-w", arch, wide, "-DWIDE_PROBE", b ? "-DSIDE=b" : "-DSIDE=a",
                b ? "-DOTHER=a" : "-DOTHER=b", psabi ? "-DPSABI" : "-DALL", "-c", src[0], "-o", obj[c][b], c == 3u ? "--opt-verify" : NULL,
                "-DCLEAN", NULL,
            };
            ok = !use[c] || wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/wide_abi.c: %s %s %s can't compile side %s:\n", cc[c].name, arch, wide, b ? "b" : "a");
                wf_print_file_tail(log, 2048u);
            }
        }
        for (uint32_t i = 0u; i < 16u && ok; i += 1u)
        {
            const uint32_t x = i / 4u;
            const uint32_t y = i % 4u;
            if (use[x] && use[y] && (x >= 2u || y >= 2u))
            {
                char exe[PATH_MAX];
                snprintf(exe, sizeof(exe), "%s/opt_wide_abi_s%u_%u_%u", cfg->tmp_dir, set, x, y);
                char* ld[] = { obj[x][0], obj[y][1], main_o, "-o", exe, NULL };
                ok = wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) && (!runs || wf_opt_run_to(exe, cfg->tmp_dir, log) == 0);
                pairs += 1u;
                pairs_run += runs ? 1u : 0u;
                gcc_pairs += psabi && (x == 1u || y == 1u) ? 1u : 0u;
                if (!ok)
                {
                    fprintf(stderr, "[self] FAIL: opt/exec/wide_abi.c %s %s%s: side a from %s and side b from %s disagree:\n", arch, wide,
                            psabi ? " -DPSABI" : "", cc[x].name, cc[y].name);
                    wf_print_file_tail(log, 2048u);
                }
            }
        }
        if (ok && !psabi && runs)
        {
            ok = wf_opt_wide_abi_probes(cfg, set, is_v4, has_gcc, cc_names, &probe_runs, &probe_flips, &probe_invalid);
        }
    }
    if (ok)
    {
        printf("  [self] vectors wider than 16 bytes between compilers with AVX (#5849, #7194): opt/exec/wide_abi.c, %u pairings (%u run) of clang, gcc "
               "and buster-opt -O0 and -O2 for x86-64-v3 (-DWIDE=32) and x86-64-v4 (-DWIDE=64)%s; what clang passes in its own way, %s%u pairings with "
               "gcc; SysV location probes: %u positive runs, %u flipped-expectation and %u invalid-selector refusals PASS\n",
               pairs, pairs_run, v4_runs ? "" : " (x86-64-v4 runs SKIPPED: this CPU has no AVX-512)",
               has_gcc ? "" : "NOT CHECKED against gcc, which isn't installed: ", gcc_pairs, probe_runs, probe_flips, probe_invalid);
        ok = wf_opt_wide_overaligned_union(cfg, has_gcc, v4_runs);
    }
    return ok;
}

// src/samples/compiler/opt/exec/old_style.c: old-style definitions and their callers in another file, from every two of clang, gcc and
// both drivers (#6202). The program compares with numbers that follow from C, so no compiler is the reference. GNU C's prototypes, which
// aren't compatible with the definition, are a set of their own, in which clang only calls, and so are numbers other than 0 and 1 for a
// _Bool, where neither clang nor gcc does what C says.
static bool wf_opt_old_style(const WfGateCfg* cfg)
{
    static const char* const set_flags[3] = { "-DC17", "-DGNU", "-DBOOL" };
    static const uint32_t set_callees[3] = { 0u, 1u, 3u }; // the first compiler whose definitions count
    static const char* const set_names[3] = { "C17's prototypes", "GNU C's", "an int for a _Bool" };
    const struct
    {
        const char* name;
        const char* bin;
        const char* level;
    } cc[5] = {
        { "clang", cfg->clang_bin, "-O1" },
        { "gcc -O0", "gcc", "-O0" },
        { "gcc -O2", "gcc", "-O2" },
        { "buster-cc", cfg->wf_cc_bin, "-O0" },
        { "buster-opt -O2", cfg->wf_opt_cc_bin, "-O2" },
    };
    char log[PATH_MAX], src[PATH_MAX], obj[5][2][PATH_MAX];
    snprintf(log, sizeof(log), "%s/opt_old_style.log", cfg->tmp_dir);
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/old_style.c", cfg->repo);
    char* gcc_version[] = { "gcc", "--version", NULL };
    const bool has_gcc = wf_run_proc(gcc_version, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    const bool use[5] = { true, has_gcc, has_gcc, true, true };
    uint32_t pairs[3] = { 0u, 0u, 0u };
    bool ok = true;
    for (uint32_t set = 0u; set < 3u; set += 1u)
    {
        bool built = true;
        for (uint32_t i = 0u; i < 10u && built; i += 1u)
        {
            const uint32_t c = i / 2u;
            const bool caller = (i & 1u) != 0u;
            snprintf(obj[c][caller], sizeof(obj[c][caller]), "%s/opt_old_style_%u%u.o", cfg->tmp_dir, c, caller ? 1u : 0u);
            char* av[] = {
                (char*)cc[c].bin, (char*)cc[c].level, "-std=c17", "-w", (char*)set_flags[set], caller ? "-DCALLER" : "-DCALLEE", "-c", src, "-o", obj[c][caller], NULL,
            };
            built = !use[c] || wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
            if (!built)
            {
                fprintf(stderr, "[self] FAIL: opt/exec/old_style.c: %s can't compile the %s for %s:\n", cc[c].name, caller ? "calls" : "definitions", set_names[set]);
                wf_print_file_tail(log, 2048u);
            }
        }
        ok = ok && built;
        for (uint32_t i = 0u; i < 25u && built; i += 1u)
        {
            const uint32_t x = i / 5u;
            const uint32_t y = i % 5u;
            if (use[x] && use[y] && y >= set_callees[set])
            {
                char exe[PATH_MAX];
                snprintf(exe, sizeof(exe), "%s/opt_old_style_%u_%u", cfg->tmp_dir, x, y);
                char* ld[] = { obj[x][1], obj[y][0], "-o", exe, NULL };
                const bool agrees = wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, log) == 0;
                pairs[set] += 1u;
                if (!agrees)
                {
                    fprintf(stderr, "[self] FAIL: opt/exec/old_style.c, %s: calls from %s, definitions from %s:\n", set_names[set], cc[x].name, cc[y].name);
                    wf_print_file_tail(log, 2048u);
                }
                ok = ok && agrees;
            }
        }
    }
    if (ok)
    {
        printf("  [self] old-style definitions behind a prototype, called from another file (#6202): opt/exec/old_style.c, %u pairings of clang%s, buster-cc and "
               "buster-opt -O2 for C17's prototypes, %u for GNU C's, and %u with an int for a _Bool%s PASS\n",
               pairs[0], has_gcc ? ", gcc" : "", pairs[1], pairs[2], has_gcc ? "" : "; NOT CHECKED against gcc, which isn't installed");
    }
    return ok;
}

// The same vectors by value within a unit: opt/exec/wide_local.c prints what clang's code does, from -O0's lowering and beside
// optimized callers. A CPU without AVX-512 builds the x86-64-v4 programs and doesn't run them.
static bool wf_opt_wide_local(const WfGateCfg* cfg)
{
    char program[PATH_MAX], obj[PATH_MAX], log[PATH_MAX], exe[2][PATH_MAX], out[2][PATH_MAX];
    snprintf(program, sizeof(program), "%s/src/samples/compiler/opt/exec/wide_local.c", cfg->repo);
    snprintf(obj, sizeof(obj), "%s/opt_wide.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_wide.log", cfg->tmp_dir);
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        snprintf(exe[i], sizeof(exe[i]), "%s/opt_wide_%u", cfg->tmp_dir, i);
        snprintf(out[i], sizeof(out[i]), "%s/opt_wide_%u.out", cfg->tmp_dir, i);
    }
    const bool v4_runs = __builtin_cpu_supports("x86-64-v4") != 0;
    bool ok = true;
    for (uint32_t i = 0u; i < 4u && ok; i += 1u)
    {
        const bool runs = (i & 2u) == 0u || v4_runs;
        char* const arch = (i & 2u) != 0u ? "-march=x86-64-v4" : "-march=x86-64-v3";
        char* const level = (i & 1u) != 0u ? "-O2" : "-O0";
        char* cc_opt[] = { (char*)cfg->wf_opt_cc_bin, level, arch, "-c", program, "-o", obj, NULL };
        char* cc_ref[] = { (char*)cfg->clang_bin, "-O0", "-w", arch, program, "-o", exe[1], NULL };
        char* ld[] = { obj, "-o", exe[0], NULL };
        ok = wf_run_proc(cc_ref, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 && wf_run_proc(cc_opt, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 &&
             wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
             (!runs || (wf_opt_run_to(exe[0], cfg->tmp_dir, out[0]) == 0 && wf_opt_run_to(exe[1], cfg->tmp_dir, out[1]) == 0 && wf_files_equal(out[0], out[1])));
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: opt/exec/wide_local.c with %s %s must print what clang's code does:\n", level, arch);
            wf_print_file_tail(log, 1024u);
        }
    }
    if (ok)
    {
        printf("  [self] wide vectors by value within a unit (#5849): opt/exec/wide_local.c prints what clang's code does, at -O0 and -O2 for x86-64-v3%s PASS\n",
               v4_runs ? " and x86-64-v4" : " (x86-64-v4 built, its run SKIPPED: this CPU has no AVX-512)");
    }
    return ok;
}

// A function whose IR needs more room than its tokens suggest is built again with more, and not left to -O0 (#5524): each of its
// statements updates a bit-field that lies across the end of its unit, which takes some 40 instructions.
static bool wf_opt_room(const WfGateCfg* cfg)
{
    char src[PATH_MAX], log[PATH_MAX], obj[PATH_MAX], exe[2][PATH_MAX], out[2][PATH_MAX];
    snprintf(src, sizeof(src), "%s/opt_room.c", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_room.log", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/opt_room.o", cfg->tmp_dir);
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        snprintf(exe[i], sizeof(exe[i]), "%s/opt_room_%u", cfg->tmp_dir, i);
        snprintf(out[i], sizeof(out[i]), "%s/opt_room_%u.out", cfg->tmp_dir, i);
    }
    FILE* const file = fopen(src, "w");
    if (file != NULL)
    {
        fprintf(file, "int printf(const char* format, ...);\n#pragma pack(1)\nstruct S { unsigned a : 7; int b : 29; int c : 30; } s;\nvoid f(int x)\n{\n");
        for (uint32_t i = 0u; i < 2000u; i += 1u)
        {
            fprintf(file, "    s.%s += s.%s ^ x;\n", (i & 1u) != 0u ? "b" : "c", (i & 1u) != 0u ? "c" : "b");
        }
        fprintf(file, "}\nint main(void)\n{\n    f(12345);\n    printf(\"%%u %%d %%d\\n\", s.a, s.b, s.c);\n    return 0;\n}\n");
    }
    char* cc_opt[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "--opt-verify", "-fwrapv", "-c", src, "-o", obj, NULL };
    char* cc_ref[] = { (char*)cfg->clang_bin, "-O0", "-fwrapv", src, "-o", exe[1], NULL };
    char* ld[] = { obj, "-o", exe[0], NULL };
    const bool ok = file != NULL && fclose(file) == 0 && wf_run_proc(cc_ref, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 &&
                    wf_run_proc(cc_opt, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 && wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
                    wf_opt_run_to(exe[0], cfg->tmp_dir, out[0]) == 0 && wf_opt_run_to(exe[1], cfg->tmp_dir, out[1]) == 0 && wf_files_equal(out[0], out[1]);
    if (!ok)
    {
        fprintf(stderr, "[self] FAIL: a function of 2,000 split bit-field updates must be optimized and print what clang's code does:\n");
        wf_print_file_tail(log, 1024u);
    }
    return ok;
}

// Builds src/tests/compiler/opt/diff.c as BIN.
static bool wf_opt_diff_build(const WfGateCfg* cfg, char* bin, size_t cap)
{
    char src[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/tests/compiler/opt/diff.c", cfg->repo);
    snprintf(bin, cap, "%s/wf_opt_diff", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/wf_opt_diff.build.log", cfg->tmp_dir);
    char* av[] = { (char*)cfg->clang_bin, "-O1", "-Wall", "-Wextra", "-Werror", src, "-o", bin, NULL };
    const bool ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    if (!ok)
    {
        fprintf(stderr, "FAIL: src/tests/compiler/opt/diff.c doesn't build:\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// wf_opt_diff's own checks: planted faults are found, and the search names the function that has one in at most
// ceil(log2(functions)) programs (#5524).
static bool wf_opt_diff_self_test(const WfGateCfg* cfg)
{
    char bin[PATH_MAX], log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/wf_opt_diff.log", cfg->tmp_dir);
    bool ok = wf_opt_diff_build(cfg, bin, sizeof(bin));
    if (ok)
    {
        char* av[] = { bin, "self-test", "--wf-opt", (char*)cfg->wf_opt_cc_bin, "--clang", (char*)cfg->clang_bin, NULL };
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 300u) == 0;
        if (ok)
        {
            printf("  [self] wf_opt_diff (#5524): --bisect-fn's search names each planted fault's function in at most ceil(log2(functions)) programs PASS\n");
        }
        else
        {
            fprintf(stderr, "[self] FAIL: wf_opt_diff self-test:\n");
            wf_print_file_tail(log, 4096u);
        }
    }
    return ok;
}

static bool wf_opt_write_text(const char* path, const char* text)
{
    bool ok = false;
    FILE* const fp = fopen(path, "wb");
    if (fp != NULL)
    {
        const size_t n = strlen(text);
        ok = fwrite(text, 1u, n, fp) == n;
        ok = fclose(fp) == 0 && ok;
    }
    return ok;
}

static bool wf_opt_write_large_arena_unit(const char* path)
{
    bool ok = false;
    FILE* const fp = fopen(path, "wb");
    if (fp != NULL)
    {
        // >800,000 tokens (unsigned arithmetic, zero UB) so wf_opt_codegen_begin exercises the 256 MiB -> 2 GiB mod.arena grow path (#6142).
        fprintf(fp,
                "static const unsigned char u2_tag[] = \"large-arena-unit-2\";\n"
                "unsigned int u2_data[256] = { 3u, 5u, 7u, 11u, 13u, 17u, 19u, 23u };\n"
                "unsigned int u2_bss[512];\n"
                "static inline __attribute__((always_inline)) unsigned int u2_inl(unsigned int a, unsigned int b)\n"
                "{\n"
                "    return (a ^ b) + (a & 7u);\n"
                "}\n");
        for (uint32_t fi = 0u; fi < 420u; fi += 1u)
        {
            fprintf(fp, "static unsigned int u2_f%u(unsigned int x)\n{\n    unsigned int v = x + %u;\n", fi, fi + 1u);
            for (uint32_t k = 0u; k < 115u; k += 1u)
            {
                fprintf(fp, "    v = (v * 3 + x + %u) ^ (v >> 2);\n", (fi + k) & 63u);
            }
            fprintf(fp, "    return u2_inl(v, %u);\n}\n", fi & 31u);
        }
        fprintf(fp, "unsigned int u2_run(unsigned int x)\n{\n    unsigned int s = (unsigned int)u2_tag[x & 7] + u2_data[x & 7] + u2_bss[x & 7];\n");
        for (uint32_t fi = 0u; fi < 420u; fi += 1u)
        {
            fprintf(fp, "    s ^= u2_f%u(x + %u);\n", fi, fi & 15u);
        }
        fprintf(fp, "    u2_bss[x & 7] = s;\n    return s;\n}\n");
        ok = !ferror(fp);
        ok = fclose(fp) == 0 && ok;
    }
    return ok;
}

static bool wf_opt_parse_capture_toks(const char* log, uint32_t* toks, uint32_t want)
{
    uint32_t count = 0u;
    FILE* const fp = fopen(log, "r");
    if (fp != NULL)
    {
        char line[1024];
        while (fgets(line, sizeof(line), fp) != NULL && count < want)
        {
            const char* const p = strstr(line, "body_toks=");
            if (p != NULL)
            {
                unsigned long v = 0u;
                if (sscanf(p + 10, "%lu", &v) == 1)
                {
                    toks[count] = (uint32_t)v;
                    count += 1u;
                }
            }
        }
        fclose(fp);
    }
    return count == want;
}

static int wf_opt_run_minflt_nothp(char* const* av, const char* cwd, const char* log, uint32_t timeout_sec, long* out_minflt)
{
    int rc = -1;
    const pid_t pid = fork();
    if (pid == 0)
    {
        if (timeout_sec > 0u)
        {
            alarm(timeout_sec);
        }
        if (prctl(PR_SET_THP_DISABLE, 1, 0, 0, 0) != 0 || prctl(PR_GET_THP_DISABLE, 0, 0, 0, 0) != 1)
        {
            _exit(125);
        }
        const int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0)
        {
            (void)dup2(fd, STDOUT_FILENO);
            (void)dup2(fd, STDERR_FILENO);
            close(fd);
        }
        if (cwd != NULL && chdir(cwd) != 0)
        {
            _exit(126);
        }
        execv(av[0], av);
        _exit(127);
    }
    if (pid > 0)
    {
        int status = 0;
        struct rusage ru = { 0 };
        pid_t got = -1;
        do
        {
            got = wait4(pid, &status, 0, &ru);
        } while (got < 0 && errno == EINTR);
        if (got == pid)
        {
            if (WIFEXITED(status))
            {
                rc = WEXITSTATUS(status);
                if (rc == 0)
                {
                    *out_minflt = ru.ru_minflt;
                }
            }
            else if (WIFSIGNALED(status))
            {
                rc = 128 + WTERMSIG(status);
            }
        }
    }
    return rc;
}

// Durable arena-lifetime regression (#6142):
// - Small -> no-always_inline -> large (>800K tokens, growing mod.arena) -> small -> no-always_inline batch vs standalone
//   in both -O2 --opt-strict and -O2 --opt-strict --opt-verify, verifying >800K capture tokens on the large unit,
//   byte-identical objects, and UBSan-qualified clang reference output.
// - Repeatable non-THP (PR_SET_THP_DISABLE verified) minor-fault test distinguishing reused arenas from per-unit mapping.
static bool wf_opt_arena_reuse(const WfGateCfg* cfg, const char* bin, const char* gate, const char* const* env, uint32_t env_count, bool check_faults)
{
    static const char* const names[5] = { "u0_small_inl", "u1_small_noinl", "u2_large", "u3_small_inl2", "u4_small_noinl2" };
    static const char* const small_src[5] = {
        "static const unsigned char s0_msg[] = \"alpha-unit-0\";\n"
        "unsigned int s0_g = 7u;\n"
        "unsigned int s0_z[8];\n"
        "static inline __attribute__((always_inline)) unsigned int s0_step(unsigned int x, unsigned int y) { return (x * 5u + y) ^ 0x13u; }\n"
        "unsigned int u0_run(unsigned int x)\n"
        "{\n"
        "    static unsigned int s0_acc = 11u;\n"
        "    unsigned int r = s0_step(x + s0_g, s0_acc + (unsigned int)s0_msg[x & 7u]);\n"
        "    s0_z[x & 7u] = r;\n"
        "    s0_acc += r & 15u;\n"
        "    return r + s0_z[x & 7u];\n"
        "}\n",
        "static const unsigned char s1_msg[] = \"beta-no-inline-1\";\n"
        "static unsigned int s1_tbl[4] = { 19u, 23u, 29u, 31u };\n"
        "unsigned int s1_bss[16];\n"
        "static unsigned int s1_calc(unsigned int a, unsigned int b) { return (a + b * 3u) ^ (a >> 1u); }\n"
        "unsigned int u1_run(unsigned int x)\n"
        "{\n"
        "    unsigned int r = s1_calc(x + s1_tbl[x & 3u], (unsigned int)s1_msg[x & 7u]);\n"
        "    s1_bss[x & 15u] = r;\n"
        "    return r + s1_bss[x & 15u];\n"
        "}\n",
        NULL,
        "static const unsigned char s3_msg[] = \"gamma-post-grow-3\";\n"
        "unsigned int s3_g = 41u;\n"
        "unsigned int s3_z[12];\n"
        "static inline __attribute__((always_inline)) unsigned int s3_mix(unsigned int a, unsigned int b) { return (a * 9u - b) ^ 0x5Au; }\n"
        "unsigned int u3_run(unsigned int x)\n"
        "{\n"
        "    static unsigned int s3_acc = 27u;\n"
        "    unsigned int r = s3_mix(x + s3_g, s3_acc + (unsigned int)s3_msg[x & 7u]);\n"
        "    s3_z[x & 7u] = r;\n"
        "    s3_acc ^= r & 31u;\n"
        "    return r + s3_z[x & 7u];\n"
        "}\n",
        "static const unsigned char s4_msg[] = \"delta-no-inline-4\";\n"
        "unsigned int s4_g = 53u;\n"
        "unsigned int s4_z[10];\n"
        "unsigned int u4_run(unsigned int x)\n"
        "{\n"
        "    unsigned int r = (x * 13u + s4_g) ^ (unsigned int)s4_msg[x & 7u];\n"
        "    s4_z[x & 7u] = r;\n"
        "    return r + s4_z[x & 7u];\n"
        "}\n",
    };
    static const char* const driver_src =
        "#include <stdio.h>\n"
        "unsigned int u0_run(unsigned int); unsigned int u1_run(unsigned int); unsigned int u2_run(unsigned int);\n"
        "unsigned int u3_run(unsigned int); unsigned int u4_run(unsigned int);\n"
        "int main(void)\n"
        "{\n"
        "    printf(\"%u %u %u %u %u\\n\", u0_run(5u), u1_run(5u), u2_run(5u), u3_run(5u), u4_run(5u));\n"
        "    return 0;\n"
        "}\n";
    char root[PATH_MAX], src[5][PATH_MAX + 64], drv[PATH_MAX + 64], log[PATH_MAX + 64];
    char bdir[2][PATH_MAX + 64], sdir[2][PATH_MAX + 64];
    snprintf(root, sizeof(root), "%s/opt_arena_%s", cfg->tmp_dir, gate);
    snprintf(drv, sizeof(drv), "%s/driver.c", root);
    snprintf(log, sizeof(log), "%s/run.log", root);
    bool ok = wf_mkdir_p(root) && wf_opt_write_text(drv, driver_src);
    for (uint32_t i = 0u; ok && i < 5u; i += 1u)
    {
        snprintf(src[i], sizeof(src[i]), "%s/%s.c", root, names[i]);
        ok = small_src[i] != NULL ? wf_opt_write_text(src[i], small_src[i]) : wf_opt_write_large_arena_unit(src[i]);
    }
    uint32_t large_toks = 0u;
    for (uint32_t mode = 0u; ok && mode < 2u; mode += 1u)
    {
        snprintf(bdir[mode], sizeof(bdir[mode]), "%s/batch_%u", root, mode);
        snprintf(sdir[mode], sizeof(sdir[mode]), "%s/solo_%u", root, mode);
        ok = wf_mkdir_p(bdir[mode]) && wf_mkdir_p(sdir[mode]);
        if (ok)
        {
            char* av_b[13];
            uint32_t k = 0u;
            av_b[k++] = (char*)bin;
            av_b[k++] = "-w";
            av_b[k++] = "-O2";
            av_b[k++] = "--opt-strict";
            av_b[k++] = "--opt-capture-stats";
            if (mode == 1u)
            {
                av_b[k++] = "--opt-verify";
            }
            av_b[k++] = "-c";
            for (uint32_t i = 0u; i < 5u; i += 1u)
            {
                av_b[k++] = src[i];
            }
            av_b[k] = NULL;
            ok = wf_run_proc(av_b, bdir[mode], NULL, log, log, env, env_count, 120u) == 0;
            if (!ok)
            {
                fprintf(stderr, "[%s] FAIL: arena-reuse batch (mode=%u) failed:\n", gate, mode);
                wf_print_file_tail(log, 4096u);
            }
            else if (mode == 0u)
            {
                uint32_t toks[5] = { 0 };
                if (!wf_opt_parse_capture_toks(log, toks, 5u) || toks[0] >= 800000u || toks[2] <= 800000u || toks[3] >= 800000u)
                {
                    fprintf(stderr, "[%s] FAIL: arena-reuse fixture did not cross >800K grow threshold (u0=%u u2=%u u3=%u)\n",
                            gate, toks[0], toks[2], toks[3]);
                    ok = false;
                }
                else
                {
                    large_toks = toks[2];
                }
            }
        }
        for (uint32_t i = 0u; ok && i < 5u; i += 1u)
        {
            char b_obj[PATH_MAX + 96], s_obj[PATH_MAX + 96];
            snprintf(b_obj, sizeof(b_obj), "%s/%s.o", bdir[mode], names[i]);
            snprintf(s_obj, sizeof(s_obj), "%s/%s.o", sdir[mode], names[i]);
            char* av_s[10];
            uint32_t k = 0u;
            av_s[k++] = (char*)bin;
            av_s[k++] = "-w";
            av_s[k++] = "-O2";
            av_s[k++] = "--opt-strict";
            if (mode == 1u)
            {
                av_s[k++] = "--opt-verify";
            }
            av_s[k++] = "-c";
            av_s[k++] = src[i];
            av_s[k++] = "-o";
            av_s[k++] = s_obj;
            av_s[k] = NULL;
            ok = wf_run_proc(av_s, sdir[mode], NULL, log, log, env, env_count, 120u) == 0;
            if (!ok)
            {
                fprintf(stderr, "[%s] FAIL: arena-reuse standalone %s (mode=%u) failed:\n", gate, names[i], mode);
                wf_print_file_tail(log, 4096u);
            }
            else if (!wf_files_equal(b_obj, s_obj))
            {
                fprintf(stderr, "[%s] FAIL: arena-reuse batch != standalone on %s (mode=%u)\n", gate, names[i], mode);
                ok = false;
            }
        }
    }
    if (ok && check_faults)
    {
        char ref_exe[PATH_MAX + 64], ref_out[PATH_MAX + 64], drv_o[PATH_MAX + 64];
        snprintf(ref_exe, sizeof(ref_exe), "%s/ref_exe", root);
        snprintf(ref_out, sizeof(ref_out), "%s/ref.out", root);
        snprintf(drv_o, sizeof(drv_o), "%s/driver.o", root);
        char* av_ref[] = {
            (char*)cfg->clang_bin, "-w", "-O0", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
            drv, src[0], src[1], src[2], src[3], src[4], "-o", ref_exe, NULL,
        };
        char* av_drv[] = { (char*)cfg->clang_bin, "-w", "-O0", "-c", drv, "-o", drv_o, NULL };
        ok = wf_run_proc(av_ref, root, NULL, log, log, NULL, 0u, 60u) == 0 &&
             wf_opt_run_to(ref_exe, root, ref_out) == 0 &&
             wf_run_proc(av_drv, root, NULL, log, log, NULL, 0u, 60u) == 0;
        for (uint32_t mode = 0u; ok && mode < 2u; mode += 1u)
        {
            char obj[5][PATH_MAX + 96], exe[PATH_MAX + 64], out[PATH_MAX + 64];
            for (uint32_t i = 0u; i < 5u; i += 1u)
            {
                snprintf(obj[i], sizeof(obj[i]), "%s/%s.o", bdir[mode], names[i]);
            }
            snprintf(exe, sizeof(exe), "%s/opt_exe_%u", root, mode);
            snprintf(out, sizeof(out), "%s/opt_%u.out", root, mode);
            char* ld[] = { drv_o, obj[0], obj[1], obj[2], obj[3], obj[4], "-o", exe, NULL };
            ok = wf_link(cfg, ld, false, root, log, 60u) && wf_opt_run_to(exe, root, out) == 0 && wf_files_equal(ref_out, out);
            if (!ok)
            {
                fprintf(stderr, "[%s] FAIL: arena-reuse linked program (mode=%u) disagrees with clang UBSan reference:\n", gate, mode);
                wf_print_file_tail(log, 2048u);
            }
        }
    }
    long flt_1 = 0, flt_32 = 0;
    if (ok && check_faults)
    {
        char rep_dir[PATH_MAX + 64], rep_src[32][PATH_MAX + 96];
        snprintf(rep_dir, sizeof(rep_dir), "%s/rep32", root);
        ok = wf_mkdir_p(rep_dir);
        for (uint32_t i = 0u; ok && i < 32u; i += 1u)
        {
            char body[512];
            snprintf(rep_src[i], sizeof(rep_src[i]), "%s/rep_%02u.c", rep_dir, i);
            snprintf(body, sizeof(body),
                     "static const unsigned char m_%u[] = \"rep-%u\";\n"
                     "static inline __attribute__((always_inline)) unsigned int h_%u(unsigned int x) { return (x * 3u + %uu) ^ 7u; }\n"
                     "unsigned int f_%u(unsigned int x) { static unsigned int a = %uu; a += h_%u(x + (unsigned int)m_%u[x & 3u]); return a; }\n",
                     i, i, i, i + 1u, i, i + 5u, i, i);
            ok = wf_opt_write_text(rep_src[i], body);
        }
        if (ok)
        {
            char* av1[] = { (char*)bin, "-w", "-O2", "--opt-strict", "-c", rep_src[0], NULL };
            char* av32[38];
            av32[0] = (char*)bin;
            av32[1] = "-w";
            av32[2] = "-O2";
            av32[3] = "--opt-strict";
            av32[4] = "-c";
            for (uint32_t i = 0u; i < 32u; i += 1u)
            {
                av32[5u + i] = rep_src[i];
            }
            av32[37] = NULL;
            const int rc1 = wf_opt_run_minflt_nothp(av1, rep_dir, log, 60u, &flt_1);
            const int rc32 = rc1 == 0 ? wf_opt_run_minflt_nothp(av32, rep_dir, log, 60u, &flt_32) : rc1;
            if (rc1 == 125 || rc32 == 125)
            {
                fprintf(stderr, "[%s] FAIL: PR_SET_THP_DISABLE unsupported or refused by kernel\n", gate);
                ok = false;
            }
            else if (rc1 == 128 + SIGALRM || rc32 == 128 + SIGALRM)
            {
                fprintf(stderr, "[%s] FAIL: non-THP arena-reuse fault probe timed out after 60s\n", gate);
                ok = false;
            }
            else if (rc1 != 0 || rc32 != 0)
            {
                fprintf(stderr, "[%s] FAIL: non-THP arena-reuse fault probe failed (rc1=%d rc32=%d):\n", gate, rc1, rc32);
                wf_print_file_tail(log, 2048u);
                ok = false;
            }
            else if (flt_32 - flt_1 > 31L * 30L)
            {
                fprintf(stderr, "[%s] FAIL: arenas appear remapped per unit without THP (1u=%ld minflt, 32u=%ld minflt, delta=%ld > %ld)\n",
                        gate, flt_1, flt_32, flt_32 - flt_1, 31L * 30L);
                ok = false;
            }
        }
    }
    if (ok)
    {
        if (check_faults)
        {
            printf("  [%s] arena reuse (#6142: small->no-inline->large(%u body toks, grow)->small->no-inline, batch==standalone normal & --opt-verify, "
                   "UBSan clang ref, non-THP minflt 1u=%ld 32u=%ld delta=%ld) PASS\n", gate, large_toks, flt_1, flt_32, flt_32 - flt_1);
        }
        else
        {
            printf("  [%s] buster-opt-san arena reuse & teardown (#6142: small->no-inline->large(%u body toks, grow)->small->no-inline, "
                   "batch==standalone normal & --opt-verify, ASan+UBSan+LSan) PASS\n", gate, large_toks);
        }
    }
    return ok;
}

// Adds the C units of DIR but SKIP to the COUNT of FILES, of which the caller frees each. Their number.
static uint32_t wf_opt_add_units(char** files, uint32_t count, uint32_t room, const char* dir, const char* skip)
{
    DIR* const d = opendir(dir);
    struct dirent* entry = NULL;
    while (d != NULL && (entry = readdir(d)) != NULL)
    {
        const size_t n = strlen(entry->d_name);
        char path[PATH_MAX];
        if (n > 2u && strcmp(entry->d_name + n - 2u, ".c") == 0 && strcmp(entry->d_name, skip) != 0 && count < room && snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name) < (int)sizeof(path))
        {
            files[count] = strdup(path);
            count += 1u;
        }
    }
    if (d != NULL)
    {
        closedir(d);
    }
    return count;
}

// The sanitized driver's tables start with one element each and are poisoned where they were once they have moved (#6396), so that a pointer
// into one that somebody kept is a report. The programs have thousands of moves, at other places in each.
static bool wf_opt_small_tables(const WfGateCfg* cfg, const char* const* env, uint32_t env_count)
{
    static const char* const names[3] = { "c-testsuite", "SQLite", "Lua" };
    char dir[PATH_MAX], include[PATH_MAX + 32], path[PATH_MAX], log[3][PATH_MAX + 32];
    char* av[3][320];
    char* files[256];
    uint32_t count[3] = { 0u, 0u, 0u };
    pid_t pid[3];
    snprintf(dir, sizeof(dir), "%s/opt_small_tables", cfg->tmp_dir);
    snprintf(include, sizeof(include), "-I%s/sqlite", cfg->corpus);
    snprintf(path, sizeof(path), "%s/sqlite", cfg->corpus);
    bool ok = wf_mkdir_p(dir);
    count[0] = wf_opt_add_units(files, 0u, 224u, cfg->ctest, "");
    count[1] = wf_opt_add_units(files, count[0], 226u, path, "") - count[0];
    count[2] = wf_opt_add_units(files, count[0] + count[1], 256u, cfg->lua_src, "luac.c") - count[0] - count[1];
    const uint32_t all = count[0] + count[1] + count[2];
    ok = ok && count[0] == 220u && count[1] == 2u && count[2] >= 32u;
    uint32_t next = 0u;
    for (uint32_t i = 0u; i < 3u && ok; i += 1u)
    {
        static const char* const flags[3][5] = {
            { "-w", "-w", "-w", "-w", "-w" },
            { "-w", "-DSQLITE_THREADSAFE=0", "-DSQLITE_OMIT_LOAD_EXTENSION", "-DSQLITE_ENABLE_FTS5", NULL },
            { "-w", "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX", "-w" },
        };
        uint32_t k = 0u;
        av[i][k++] = (char*)cfg->wf_opt_san_bin;
        av[i][k++] = "-O2";
        av[i][k++] = "--opt-strict";
        av[i][k++] = "--opt-verify";
        for (uint32_t f = 0u; f < 5u; f += 1u)
        {
            av[i][k++] = flags[i][f] != NULL ? (char*)flags[i][f] : include;
        }
        av[i][k++] = "-c";
        for (uint32_t f = 0u; f < count[i]; f += 1u)
        {
            av[i][k++] = files[next + f];
        }
        av[i][k] = NULL;
        next += count[i];
        snprintf(log[i], sizeof(log[i]), "%s/log%u.txt", dir, i);
        pid[i] = wf_spawn_proc(av[i], dir, NULL, log[i], log[i], env, env_count, 240u);
    }
    bool passed = ok;
    for (uint32_t i = 0u; i < 3u && ok; i += 1u)
    {
        if (wf_wait_proc(pid[i]) != 0)
        {
            fprintf(stderr, "[san] FAIL: %s from buster-opt-san -O2, whose tables start with one element (#6396):\n", names[i]);
            wf_print_file_tail(log[i], 4096u);
            passed = false;
        }
    }
    if (!ok)
    {
        fprintf(stderr, "[san] FAIL: %u, %u and %u units for buster-opt-san\n", count[0], count[1], count[2]);
    }
    for (uint32_t i = 0u; i < all; i += 1u)
    {
        free(files[i]);
    }
    if (passed)
    {
        printf("  [san] buster-opt-san -O2 --opt-strict --opt-verify, whose tables start with one element and are poisoned where they were (#6396): c-testsuite, SQLite and Lua PASS\n");
    }
    return passed;
}

// How many copies of opt/exec/tables.c are compiled: more than its tables grow, so that the last ones are refused nothing.
#define BUSTER_WF_OPT_GROWTHS 96u

// The programs whose tables are refused more room, how many copies of each, which kinds of tables grow, a bit each, and whether they start with the
// usual sizes: opt/exec/symbols.c is a small unit with more symbols than the usual table for so few tokens (#6460).
typedef struct WfOptGrowthProgram WfOptGrowthProgram;
struct WfOptGrowthProgram
{
    const char* name;
    uint32_t copies;
    uint32_t kinds;
    bool usual;
};

// What the sanitized driver says of such a batch: the kinds of tables that were refused more room, a bit each, and by unit whether one was, how
// many of its functions have -O0's code for it, and how many warnings with that number the unit has.
typedef struct WfOptGrowthLog WfOptGrowthLog;
struct WfOptGrowthLog
{
    uint32_t kinds;
    uint32_t refused[BUSTER_WF_OPT_GROWTHS + 1u];
    uint32_t lost[BUSTER_WF_OPT_GROWTHS + 1u];
    uint32_t warnings[BUSTER_WF_OPT_GROWTHS + 1u];
};

#define BUSTER_WF_OPT_GROWTH_KINDS 6u
static const char* const wf_opt_growth_kinds[BUSTER_WF_OPT_GROWTH_KINDS] = { "symbols", "names", "data", "relocations", "parameters", "places" };

// Reads LOG. False for a line that isn't one of these, or that stands where it can't: a unit's functions come behind its refusals and before its
// warning, which has their number and the unit's name.
static bool wf_opt_growth_read(const char* path, WfOptGrowthLog* log)
{
    char line[1024];
    uint32_t unit = 0u;
    uint32_t functions = 0u;
    FILE* const file = fopen(path, "r");
    bool ok = file != NULL;
    memset(log, 0, sizeof(*log));
    while (ok && fgets(line, sizeof(line), file) != NULL)
    {
        unsigned growth = 0u;
        unsigned number = 0u;
        char kind[32];
        const char* const name = strstr(line, "growth_");
        const char* const why = strstr(line, " takes -O0's code: ");
        if (sscanf(line, "refused growth %u of unit %u: %31s", &growth, &number, kind) == 3)
        {
            uint32_t k = 0u;
            while (k < BUSTER_WF_OPT_GROWTH_KINDS && strcmp(wf_opt_growth_kinds[k], kind) != 0)
            {
                k += 1u;
            }
            ok = k < BUSTER_WF_OPT_GROWTH_KINDS && number >= unit && number <= BUSTER_WF_OPT_GROWTHS && growth >= number && (number == unit || functions == 0u);
            unit = number;
            log->kinds |= 1u << k;
            log->refused[ok ? number : 0u] += 1u;
        }
        else if (why != NULL)
        {
            functions += 1u;
            ok = strstr(why, " no memory for ") != NULL;
        }
        else
        {
            // The last `growth_` is the file's, whose directory has it too.
            const char* last = name;
            while (last != NULL && strstr(last + 1, "growth_") != NULL)
            {
                last = strstr(last + 1, "growth_");
            }
            unsigned said = 0u;
            ok = last != NULL && sscanf(last, "growth_%u.c)", &number) == 1 && number == unit &&
                 sscanf(line, "warning: the optimizer had no memory for %u functions, which have -O0's code (", &said) == 1 && said == functions && functions != 0u;
            log->lost[ok ? number : 0u] = functions;
            log->warnings[ok ? number : 0u] += 1u;
            functions = 0u;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return ok && functions == 0u;
}

// One copy of a program, whose table was refused more room: what it prints.
static bool wf_opt_growth_item(const WfOptPool* pool, uint32_t item)
{
    char obj[PATH_MAX + 160], exe[PATH_MAX + 160], out[PATH_MAX + 160], want[PATH_MAX + 32], log[PATH_MAX + 160];
    snprintf(obj, sizeof(obj), "%s/%s.o", pool->dir, pool->names[item]);
    snprintf(exe, sizeof(exe), "%s/%s.exe", pool->dir, pool->names[item]);
    snprintf(out, sizeof(out), "%s/%s.out", pool->dir, pool->names[item]);
    snprintf(log, sizeof(log), "%s/%s.log", pool->dir, pool->names[item]);
    snprintf(want, sizeof(want), "%s/want", pool->dir);
    char* ld[] = { (char*)pool->cfg->clang_bin, "-no-pie", obj, "-o", exe, NULL };
    const bool ok = wf_run_proc(ld, pool->dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_opt_run_to(exe, pool->dir, out) == 0 && wf_files_equal(out, want);
    if (!ok)
    {
        fprintf(stderr, "[san] FAIL: %s/%s, one of whose tables got no more room, doesn't print what clang's program does\n", pool->dir, pool->names[item]);
    }
    return ok;
}

// A table is refused more room (#6396), at every place where one of the program P grows: the batch's K-th unit at its K-th growth alone, and
// then also at each behind it. The unit compiles and its program is right: what was in the tables is still there, and functions that got no room
// have -O0's code. Each such unit has one warning, with the number of its functions. Every other unit has none, and the object that it has alone.
// Each kind of table is refused, and there are units behind the last growth.
static bool wf_opt_growth_refusals_of(const WfGateCfg* cfg, const WfOptGrowthProgram* p, const char* const* env, uint32_t env_count)
{
    static const char* const ways[2] = { "BUSTER_WF_OPT_FAIL_GROWTH=once", "BUSTER_WF_OPT_FAIL_GROWTH=on" };
    static char src[BUSTER_WF_OPT_GROWTHS][PATH_MAX + 160];
    const char* own[6];
    char text[PATH_MAX], dir[64], log[PATH_MAX + 32], exe[PATH_MAX + 32], want[PATH_MAX + 32], alone[PATH_MAX + 32], obj[PATH_MAX + 160];
    uint32_t warned[2] = { 0u, 0u };
    uint32_t refused[2] = { 0u, 0u };
    bool ok = env_count < 4u && p->copies <= BUSTER_WF_OPT_GROWTHS;
    uint32_t own_count = 0u;
    for (; own_count < env_count && ok; own_count += 1u)
    {
        own[own_count] = env[own_count];
    }
    if (ok && p->usual)
    {
        own[own_count] = "BUSTER_WF_OPT_USUAL_TABLES=1";
        own_count += 1u;
    }
    snprintf(text, sizeof(text), "%s/src/samples/compiler/opt/exec/%s.c", cfg->repo, p->name);
    for (uint32_t w = 0u; w < 2u && ok; w += 1u)
    {
        WfOptPool pool;
        snprintf(dir, sizeof(dir), "growth_%s_%s", p->name, w == 0u ? "once" : "on");
        ok = wf_opt_pool_open(&pool, cfg, dir);
        snprintf(log, sizeof(log), "%s/batch.log", pool.dir);
        snprintf(exe, sizeof(exe), "%s/clang", pool.dir);
        snprintf(want, sizeof(want), "%s/want", pool.dir);
        snprintf(alone, sizeof(alone), "%s/alone.o", pool.dir);
        char* av[BUSTER_WF_OPT_GROWTHS + 8u] = { (char*)cfg->wf_opt_san_bin, "-O2", "--opt-verify", "--opt-report", "-c" };
        for (uint32_t i = 0u; i < p->copies && ok; i += 1u)
        {
            char* name = NULL;
            ok = asprintf(&name, "growth_%02u", i + 1u) > 0;
            pool.names[i] = name;
            pool.count = i + 1u;
            snprintf(src[i], sizeof(src[i]), "%s/growth_%02u.c", pool.dir, i + 1u);
            ok = ok && wf_copy_file(text, src[i]);
            av[5u + i] = src[i];
        }
        own[own_count] = ways[w];
        char* cc_ref[] = { (char*)cfg->clang_bin, "-O0", "-w", text, "-o", exe, NULL };
        char* cc_alone[] = { (char*)cfg->wf_opt_san_bin, "-O2", "--opt-strict", "--opt-verify", "-c", text, "-o", alone, NULL };
        ok = ok && wf_run_proc(cc_ref, pool.dir, NULL, log, log, NULL, 0u, 60u) == 0 && wf_opt_run_to(exe, pool.dir, want) == 0 &&
             wf_run_proc(cc_alone, pool.dir, NULL, log, log, own, own_count, 60u) == 0 && wf_run_proc(av, pool.dir, NULL, log, log, own, own_count + 1u, 120u) == 0;
        WfOptGrowthLog said;
        const bool read = ok && wf_opt_growth_read(log, &said);
        ok = read && said.kinds == p->kinds && said.refused[p->copies] == 0u;
        for (uint32_t u = 1u; u <= p->copies && read; u += 1u)
        {
            snprintf(obj, sizeof(obj), "%s/growth_%02u.o", pool.dir, u);
            refused[w] += said.refused[u] != 0u ? 1u : 0u;
            warned[w] += said.warnings[u];
            const bool same = wf_files_equal(alone, obj);
            const bool right = said.lost[u] != 0u ? said.refused[u] != 0u && said.warnings[u] == 1u && !same : said.warnings[u] == 0u && same;
            if (!right)
            {
                fprintf(stderr, "[san] FAIL: unit %u of opt/exec/%s.c with %s: %u refusals, %u functions with -O0's code, %u warnings, %s object of the unit alone\n", u, p->name, ways[w],
                        said.refused[u], said.lost[u], said.warnings[u], same ? "the" : "not the");
                ok = false;
            }
        }
        if (!ok)
        {
            fprintf(stderr, "[san] FAIL: %u copies of opt/exec/%s.c with %s: %s, kinds of tables %#x of %#x, %u units refused, %u warnings:\n", p->copies, p->name, ways[w],
                    read ? "the log is as it should be" : "a line of the log isn't as it should be", read ? said.kinds : 0u, p->kinds, refused[w], warned[w]);
            wf_print_file_tail(log, 4096u);
        }
        ok = ok && wf_opt_pool_run(&pool, wf_opt_growth_item);
        for (uint32_t i = 0u; i < pool.count; i += 1u)
        {
            free((void*)(uintptr_t)pool.names[i]);
        }
        wf_opt_pool_close(&pool);
    }
    if (ok)
    {
        printf("  [san] a table that gets no more room (#6396), at each growth of opt/exec/%s.c, of %d kinds: %u and %u units refused, %u and %u with -O0's code for some functions and one warning, "
               "every program right, and the other units' objects unchanged PASS\n", p->name, __builtin_popcount(p->kinds), refused[0], refused[1], warned[0], warned[1]);
    }
    return ok;
}

static bool wf_opt_growth_refusals(const WfGateCfg* cfg, const char* const* env, uint32_t env_count)
{
    static const WfOptGrowthProgram programs[] = {
        { "tables", BUSTER_WF_OPT_GROWTHS, (1u << BUSTER_WF_OPT_GROWTH_KINDS) - 1u, false },
        { "symbols", 6u, 1u << 0u | 1u << 5u, true }, // the symbols and their places
        { "initializers", 16u, 1u << 0u | 1u << 1u, false }, // only symbols and names, even with file-scope relocations (#6596)
    };
    bool ok = true;
    for (uint32_t k = 0u; k < sizeof(programs) / sizeof(programs[0]) && ok; k += 1u)
    {
        ok = wf_opt_growth_refusals_of(cfg, &programs[k], env, env_count);
    }
    return ok;
}

// The difficult cases both repeat an index before it is safe to jump. Requiring the optimizer's report too keeps
// a missing transformation from passing, and checks that a store, an atomic or volatile read and early exits stay put.
static bool wf_opt_periodic(const WfGateCfg* cfg)
{
    static const char* const yes[] = { "relative", "wave", "descend", "header", "feedback", "cubic", "residue", "leftover", "tiled", "reverse", "across", "linear", NULL };
    static const char* const no[] = { "writes", "reads", "atomic_reads", "stride", "stop", NULL };
    char src[PATH_MAX], obj[PATH_MAX], exe[PATH_MAX], want[PATH_MAX], out[PATH_MAX], log[PATH_MAX], report[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/periodic.c", cfg->repo);
    snprintf(obj, sizeof(obj), "%s/opt_periodic.o", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/opt_periodic", cfg->tmp_dir);
    snprintf(want, sizeof(want), "%s/opt_periodic.want", cfg->tmp_dir);
    snprintf(out, sizeof(out), "%s/opt_periodic.out", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_periodic.log", cfg->tmp_dir);
    snprintf(report, sizeof(report), "%s/opt_periodic.report", cfg->tmp_dir);
    char* cc[] = { (char*)cfg->clang_bin, "-std=gnu17", "-O1", "-c", src, "-o", obj, NULL };
    char* ld[] = { obj, "-o", exe, NULL };
    bool ok = wf_run_proc(cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, want) == 0;
    for (uint32_t i = 0u; i < 2u && ok; i += 1u)
    {
        char* av[] = { (char*)cfg->wf_opt_cc_bin, "-std=gnu17", "-O2", "--opt-strict", "--opt-verify", "--opt-report", "-fperiodic-loops",
                       i == 0u ? "-fno-periodic-loops" : "-DBUSTER_TEST_LONG", "-c", src, "-o", obj, NULL };
        (void)unlink(obj);
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, report, NULL, 0u, 30u) == 0 && (i != 0u || !wf_file_has(report, "wf_period:"));
        for (uint32_t group = 0u; i != 0u && group < 2u && ok; group += 1u)
        {
            const char* const* const names = group == 0u ? yes : no;
            for (uint32_t j = 0u; names[j] != NULL && ok; j += 1u)
            {
                char hit[128];
                snprintf(hit, sizeof(hit), "wf_period: %s ", names[j]);
                ok = wf_file_has(report, hit) == (group == 0u);
            }
        }
        ok = ok && wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, out) == 0 && wf_files_equal(want, out);
    }
    if (ok)
    {
        printf("  [self] periodic loops match clang, distinguish safe and unsafe returns and jump over 2^60 turns by each route PASS\n");
    }
    else
    {
        fprintf(stderr, "[self] FAIL: opt/exec/periodic.c transformation, exit status or output:\n");
        wf_print_file_tail(report, 2048u);
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// A small input alone wouldn't tell whether fib kept both calls, or whether the compiler reused a frame
// whose address can escape. Count the calls as well as running the deep inputs (#6538).
static bool wf_opt_tail(const WfGateCfg* cfg)
{
    // Indexed by the number of calls from the first function to the second.
    static const char* const pairs[][16] = {
        { "count count", "total total", "turn turn", "stack stack", "fill fill", "cancel cancel",
          "product product", "bits bits", "both both", "route route", "drain drain", NULL },
        { "fib fib", "local local", "parameter parameter", "dynamic dynamic", "vla vla", "aligned aligned", "twice twice",
          "replaceable replaceable", "variadic variadic", "duplicate duplicate", "after after",
          "rounded rounded", "odd even", "even odd", NULL },
        { "mixed mixed", NULL },
    };
    char src[PATH_MAX], obj[PATH_MAX], exe[PATH_MAX], want[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/tail.c", cfg->repo);
    snprintf(obj, sizeof(obj), "%s/opt_tail.o", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/opt_tail", cfg->tmp_dir);
    snprintf(want, sizeof(want), "%s/opt_tail.want", cfg->tmp_dir);
    snprintf(out, sizeof(out), "%s/opt_tail.out", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_tail.log", cfg->tmp_dir);
    char* cc[] = { (char*)cfg->clang_bin, "-std=gnu17", "-O2", "-c", src, "-o", obj, NULL };
    char* ld[] = { obj, "-o", exe, NULL };
    bool ok = wf_run_proc(cc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
              wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, want) == 0;
    for (uint32_t k = 0u; k < 2u && ok; k += 1u)
    {
        char* av[] = { (char*)cfg->wf_opt_cc_bin, "-std=gnu17", "-O2", "--opt-strict", "--opt-verify",
                       k == 0u ? "-finline" : "-fno-inline", "-c", src, "-o", obj, NULL };
        if (wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) != 0)
        {
            ok = false;
            break;
        }
        WfFxLines calls = wf_opt_inline_calls(cfg, obj, log);
        ok = calls.ok;
        for (uint32_t expected = 0u; expected < sizeof(pairs) / sizeof(pairs[0]) && ok; expected += 1u)
        {
            for (uint32_t i = 0u; pairs[expected][i] != NULL; i += 1u)
            {
                uint32_t found = 0u;
                for (uint32_t c = 0u; c < calls.count; c += 1u)
                {
                    found += strcmp(calls.line[c], pairs[expected][i]) == 0;
                }
                if (found != expected)
                {
                    fprintf(stderr, "[self] FAIL: tail.c %s %s has %u calls, expected %u\n", av[5], pairs[expected][i], found, expected);
                    ok = false;
                }
            }
        }
        wf_fx_free(&calls);
        ok = ok && wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, out) == 0 && wf_files_equal(want, out);
    }
    if (ok)
    {
        printf("  [self] self tail calls (#6538) match clang at depth 40000000 and keep the expected calls PASS\n");
    }
    else
    {
        fprintf(stderr, "[self] FAIL: opt/exec/tail.c calls, exit status or output\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

static uint32_t wf_opt_demand_rng(uint32_t* state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

// The unit SRC, whose text up to `//uses` stands in a header, by itself and in a batch behind one that only includes the header and one that
// is the same: there the header's declarations come on demand.
static bool wf_opt_demand_compare_one(const WfGateCfg* cfg, const char* tag, const char* src, const char* dir)
{
    static const char mark[] = "//uses\n";
    static const char* const names[3] = { "first", "second", "third" };
    static char text[262144 + 64];
    char header[PATH_MAX], log[PATH_MAX], paths[3][PATH_MAX], alone[PATH_MAX], object[PATH_MAX];
    const char* const uses = strstr(src, mark);
    snprintf(header, sizeof(header), "%s/demand.h", dir);
    snprintf(log, sizeof(log), "%s/demand.log", dir);
    snprintf(alone, sizeof(alone), "%s/alone.o", dir);
    bool ok = uses != NULL && snprintf(text, sizeof(text), "%.*s", (int)(uses - src), src) < (int)sizeof(text) && wf_opt_write_text(header, text);
    for (uint32_t i = 0u; i < 3u && ok; i += 1u)
    {
        snprintf(paths[i], sizeof(paths[i]), "%s/%s.c", dir, names[i]);
        ok = snprintf(text, sizeof(text), "#include \"demand.h\"\n%s", i != 0u ? uses + strlen(mark) : "") < (int)sizeof(text) && wf_opt_write_text(paths[i], text);
    }
    if (ok)
    {
        char* batch[] = { (char*)cfg->wf_opt_cc_bin, "-w", "-O2", "-c", paths[0], paths[1], paths[2], NULL };
        ok = wf_run_proc(batch, dir, NULL, log, log, NULL, 0u, 30u) == 0;
    }
    for (uint32_t i = 1u; i < 3u && ok; i += 1u)
    {
        char* one[] = { (char*)cfg->wf_opt_cc_bin, "-w", "-O2", "-c", paths[i], "-o", alone, NULL };
        snprintf(object, sizeof(object), "%s/%s.o", dir, names[i]);
        ok = wf_run_proc(one, dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_files_equal(alone, object);
    }
    if (!ok)
    {
        fprintf(stderr, "[self] FAIL: %s has another object in a batch, or none\n", tag);
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// buster-opt takes a header's declarations on demand in a batch (compiler/demand.c, #6202): each unit has the object at -O2 that it has by itself.
// The shapes have a static inline with parameters that are read late, deep typedef chains, typedefs that two others share,
// typeof expressions and units of many tiles. A deterministic generator mixes such declarations and their uses.
static bool wf_opt_demand_parity(const WfGateCfg* cfg)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/demand", cfg->tmp_dir);
    (void)mkdir(dir, 0755);
    bool ok = true;
    const char* const fixed_names[] = {
        "inline_proto_multi", "inline_noreturn_struct", "diamond_typeof", "inline_plain_proto",
        "typeof_redecl_cycle", "typeof_before_refine", "attributes",
    };
    const char* const fixed_srcs[] = {
        "extern int f4(void);\n"
        "extern int a1, w17;\n"
        "static inline int u(int x) { return f4() + x; }\n"
        "//uses\n"
        "int (*k)(int) = u;\n",

        "extern void die(void) __attribute__((noreturn));\n"
        "struct Q { int a; };\n"
        "static inline int u(int x) { if (x < 0) die(); return x + 1; }\n"
        "//uses\n"
        "int (*k)(int) = u;\n",

        "typedef volatile int C;\n"
        "typedef C B;\n"
        "typedef C (*A1)(B);\n"
        "typedef B (*A2)(C);\n"
        "extern volatile int gx;\n"
        "extern volatile int ga[4];\n"
        "struct S { volatile int m; };\n"
        "extern struct S* gp;\n"
        "extern __typeof__(*gp) gs;\n"
        "extern __typeof__(ga[0]) gy;\n"
        "extern __typeof__((gx)) gz;\n"
        "extern __typeof__(gp->m) gm;\n"
        "extern __typeof__(&gx) gpx;\n"
        "extern int use_a1(A1 f, B v);\n"
        "extern B use_a2(A2 f, C v);\n"
        "//uses\n"
        "int check_diamond(B* p, A1 f1, A2 f2) {\n"
        "    (void)*p;\n"
        "    return *p - *p + use_a1(f1, gy + gz + gm + *gpx + gs.m) + use_a2(f2, *p);\n"
        "}\n",

        "extern int f4(void) __attribute__((const));\n"
        "extern int r2(void) __attribute__((returns_twice));\n"
        "static inline int h(int x) { return f4() + f4() + (x ? r2() : 0); }\n"
        "//uses\n"
        "int (*kh)(int) = h;\n",

        "extern volatile int* a;\n"
        "extern __typeof__(a) b;\n"
        "extern __typeof__(b) a;\n"
        "extern __typeof__(a) b;\n"
        "//uses\n"
        "int f_both(void) { (void)*a; (void)*b; return (*b - *b) + (*a - *a); }\n",

        "extern int y[];\n"
        "extern __typeof__(y) x;\n"
        "extern int y[5];\n"
        "//uses\n"
        "int f1(void) { return (int)sizeof(y) + y[0]; }\n"
        "int f2(void) { return x[0]; }\n",

        "extern int seldom(int x) __attribute__((cold));\n"
        "extern int often(int x);\n"
        "static inline __attribute__((noinline)) int apart(int x) { return x ^ 5; }\n"
        "static int kept(int x) __attribute__((noinline));\n"
        "static int kept(int x) { return x + 1; }\n"
        "static inline int inlined(int x) { return x > 9 ? seldom(x) : often(x); }\n"
        "//uses\n"
        "int uses(int x) { return apart(x) + kept(x) + inlined(x); }\n",
    };
    const uint32_t fixed = (uint32_t)(sizeof(fixed_srcs) / sizeof(fixed_srcs[0]));
    for (uint32_t i = 0u; i < fixed && ok; i += 1u)
    {
        ok = wf_opt_demand_compare_one(cfg, fixed_names[i], fixed_srcs[i], dir);
    }

    // Deep typedef chain (> 256 levels) with volatile qualifier and multi-tile padding.
    static char gen_buf[262144];
    if (ok)
    {
        size_t pos = (size_t)snprintf(gen_buf, sizeof(gen_buf), "typedef volatile int T0;\n");
        for (uint32_t k = 1u; k <= 300u && pos + 64u < sizeof(gen_buf); k += 1u)
        {
            pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "typedef T%u T%u;\n", k - 1u, k);
        }
        (void)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "//uses\nint g_deep(T300* p) { (void)*p; return *p - *p; }\n");
        ok = wf_opt_demand_compare_one(cfg, "deep_typedef_300", gen_buf, dir);
    }

    // 64 deterministic generated units mixing typedef chains, diamonds, attributes, redeclarations,
    // typeof, multi-declarator globals, structs, held-back static inlines, and multi-tile padding.
    uint32_t rng = UINT32_C(0x6546C0DE);
    const uint32_t ngen = 64u;
    const char* const fn_attrs[6] = {
        "", " __attribute__((const))", " __attribute__((pure))",
        " __attribute__((cold))", " __attribute__((noinline))", " __attribute__((returns_twice))",
    };
    for (uint32_t u = 0u; u < ngen && ok; u += 1u)
    {
        size_t pos = 0u;
        const uint32_t ntd = 4u + (wf_opt_demand_rng(&rng) % 10u);
        const uint32_t nfn = 3u + (wf_opt_demand_rng(&rng) % 5u);
        const uint32_t nglob = 2u + (wf_opt_demand_rng(&rng) % 4u);
        const bool multi_tile = (u == 0u || u == 31u);
        pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "struct S0 { int a; volatile int b; };\n");
        for (uint32_t t = 0u; t < ntd && pos + 256u < sizeof(gen_buf); t += 1u)
        {
            const uint32_t r = wf_opt_demand_rng(&rng);
            if (t == 0u)
            {
                const char* const q = (r & 1u) != 0u ? "volatile " : "";
                const char* const ma = (r & 2u) != 0u ? " __attribute__((may_alias))" : "";
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "typedef %sint TD0%s;\n", q, ma);
            }
            else if ((r % 5u) == 0u && t >= 2u)
            {
                // Shared diamond typedef referencing two earlier typedefs in random order.
                const uint32_t d1 = wf_opt_demand_rng(&rng) % t;
                const uint32_t d2 = wf_opt_demand_rng(&rng) % t;
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "typedef TD%u (*TD%u)(TD%u);\n", d1, t, d2);
            }
            else
            {
                const uint32_t prev = (r % 3u) == 0u ? (t - 1u) : (wf_opt_demand_rng(&rng) % t);
                const char* const q = (r & 4u) != 0u ? "volatile " : ((r & 8u) != 0u ? "const " : "");
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "typedef %sTD%u TD%u;\n", q, prev, t);
            }
        }
        // Keep a plain scalar typedef alias that is safe to pass as an int parameter/value.
        pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "typedef TD0 SC;\n");
        for (uint32_t f = 0u; f < nfn && pos + 256u < sizeof(gen_buf); f += 1u)
        {
            const uint32_t r = wf_opt_demand_rng(&rng);
            const char* const attr1 = fn_attrs[r % 6u];
            const bool void_params = (r & 16u) != 0u;
            const bool noreturn = (r % 7u) == 0u;
            if (noreturn)
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                        "extern void ext_nr_%u(void)%s;\n", f,
                                        (r & 32u) != 0u ? " __attribute__((noreturn))" : "");
                if ((r & 64u) != 0u)
                {
                    pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                            "extern void ext_nr_%u(void) __attribute__((noreturn));\n", f);
                }
            }
            if (void_params)
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "extern SC ext_fn_%u(void)%s;\n", f, attr1);
            }
            else
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "extern SC ext_fn_%u(SC a, int b)%s;\n", f, attr1);
            }
            if ((r & 128u) != 0u)
            {
                const char* const attr2 = fn_attrs[(r >> 8) % 6u];
                if (void_params)
                {
                    pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "extern SC ext_fn_%u(void)%s;\n", f, attr2);
                }
                else
                {
                    pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "extern SC ext_fn_%u(SC a, int b)%s;\n", f, attr2);
                }
            }
        }
        for (uint32_t g = 0u; g < nglob && pos + 256u < sizeof(gen_buf); g += 1u)
        {
            const uint32_t r = wf_opt_demand_rng(&rng);
            if ((r % 3u) == 0u)
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "extern int g_multi_%u_a, g_multi_%u_b;\n", g, g);
            }
            else if ((r % 3u) == 1u)
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "extern SC g_arr_%u[];\n", g);
            }
            else
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                        "extern SC g_var_%u%s;\n", g, (r & 8u) != 0u ? " __attribute__((aligned(16)))" : "");
            }
        }
        // Interleave typeof redeclarations in both directions, a struct and multi-decl before a held-back static inline.
        pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                "extern SC g_base;\n"
                                "extern __typeof__(g_base) g_to1;\n"
                                "extern __typeof__(g_to1) g_base;\n"
                                "extern __typeof__((g_base)) g_to2;\n"
                                "extern __typeof__(g_to2) g_to1;\n"
                                "extern volatile int* vp_a;\n"
                                "extern __typeof__(vp_a) vp_b;\n"
                                "extern __typeof__(vp_b) vp_a;\n"
                                "extern __typeof__(vp_a) vp_b;\n"
                                "struct S1 { SC x; int y; };\n"
                                "extern int m_a, m_b;\n");
        if (multi_tile)
        {
            // Push past one 64K-token tile boundary with unused prototypes.
            for (uint32_t p = 0u; p < 12000u && pos + 40u < sizeof(gen_buf) - 4096u; p += 1u)
            {
                pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos, "extern int pad_%u(void);\n", p);
            }
        }
        const uint32_t pick_f = wf_opt_demand_rng(&rng) % nfn;
        const bool pick_void = strstr(gen_buf, "ext_fn_0(void)") != NULL;
        const bool has_f1 = nfn > 1u;
        const bool f1_void = has_f1 && strstr(gen_buf, "ext_fn_1(void)") != NULL;
        const bool has_nr0 = strstr(gen_buf, "ext_nr_0(void)") != NULL;
        const bool has_arr0 = strstr(gen_buf, "g_arr_0[]") != NULL;
        pos += (size_t)snprintf(gen_buf + pos, sizeof(gen_buf) - pos,
                                "//uses\n"
                                "extern int use_last_td(TD%u* p);\n"
                                "static inline int held_inl(SC x, int y, TD%u* tp) {\n"
                                "    SC loc = x + g_to1 + g_to2 + m_a;\n"
                                "    int v = %s;\n"
                                "    %s\n"
                                "    %s\n"
                                "    return v + loc + y + use_last_td(tp) + (*vp_b - *vp_b) + (*vp_a - *vp_a);\n"
                                "}\n"
                                "int (*held_ptr)(SC, int, TD%u*) = held_inl;\n"
                                "static int plain_st(SC* p, int n, TD%u* tp) {\n"
                                "    (void)*p;\n"
                                "    return *p - *p + held_inl(*p, n, tp);\n"
                                "}\n"
                                "int entry_fn(SC* p, int n, TD%u* tp) {\n"
                                "    int TD0 = n + 1;\n"
                                "    int r = plain_st(p, TD0, tp);\n"
                                "    (void)%u;\n"
                                "    return r + m_b%s;\n"
                                "}\n"
                                "%s",
                                ntd - 1u, ntd - 1u,
                                pick_void ? "ext_fn_0() + ext_fn_0()" : "ext_fn_0(loc, y) + ext_fn_0(loc, y)",
                                has_f1 ? (f1_void ? "v += ext_fn_1();" : "v += ext_fn_1(loc, y);") : "",
                                has_nr0 ? "if (y == -999) ext_nr_0();" : "",
                                ntd - 1u, ntd - 1u, ntd - 1u, pick_f,
                                has_arr0 ? " + g_arr_0[0]" : "",
                                has_arr0 ? "SC g_arr_0[4] = { 1, 2, 3, 4 };\nint after_arr(void) { return (int)sizeof(g_arr_0); }\n" : "");
        char tag[64];
        snprintf(tag, sizeof(tag), "gen_unit_%u%s", u, multi_tile ? "_multitile" : "");
        ok = wf_opt_demand_compare_one(cfg, tag, gen_buf, dir);
    }

    if (ok)
    {
        printf("  [self] a header's declarations on demand at -O2 (#6202): %u shapes and %u generated units have the same objects in a batch and alone PASS\n",
               fixed + 1u, ngen);
    }
    return ok;
}

// src/samples/compiler/opt/exec/frame_rank.c (#6314): ranked frames with over-aligned objects, VLAs, alloca,
// 64 KiB / 270-local frames, incoming/outgoing stack arguments, callee-saved pressure, varargs, setjmp,
// 16- and 32-byte spills, escaping addresses, and _Unwind_Backtrace through .eh_frame, cross-linked with clang.
// Also verifies via objdump that fn_hot_ranked actually places its hot locals within -128(%rbp) (disp8).
static bool wf_opt_frame_rank_disp8(const WfGateCfg* cfg, const char* obj, const char* fn_name, uint32_t* near_out)
{
    char dis[PATH_MAX], log[PATH_MAX];
    snprintf(dis, sizeof(dis), "%s/opt_frame_rank.dis", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/opt_frame_rank.dis.log", cfg->tmp_dir);
    char* av[] = { "objdump", "-dw", "--no-show-raw-insn", (char*)obj, NULL };
    bool ok = wf_run_proc(av, cfg->tmp_dir, NULL, dis, log, NULL, 0u, 30u) == 0;
    uint32_t near = 0u;
    bool in_fn = false;
    FILE* const fp = ok ? fopen(dis, "rb") : NULL;
    ok = fp != NULL;
    char header[128];
    snprintf(header, sizeof(header), "<%s>:", fn_name);
    char line[512];
    while (ok && fgets(line, sizeof(line), fp) != NULL)
    {
        if (strstr(line, ">:") != NULL)
        {
            in_fn = strstr(line, header) != NULL;
        }
        else if (in_fn)
        {
            const char* const bp = strstr(line, "(%rbp)");
            if (bp != NULL)
            {
                const char* p = bp;
                while (p > line && p[-1] != ',' && p[-1] != ' ' && p[-1] != '\t')
                {
                    p -= 1;
                }
                if (*p == '-')
                {
                    const unsigned long d = strtoul(p + 1, NULL, 16);
                    if (d > 48ul && d <= 128ul)
                    {
                        near += 1u;
                    }
                }
            }
        }
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
    *near_out = near;
    return ok;
}

static bool wf_opt_frame_rank(const WfGateCfg* cfg)
{
    char log[PATH_MAX], src[PATH_MAX], ref_out[PATH_MAX], cand_out[PATH_MAX], exe[PATH_MAX];
    char c_body[PATH_MAX], c_drv[PATH_MAX], o_body[PATH_MAX], o_drv[PATH_MAX];
    snprintf(log, sizeof(log), "%s/opt_frame_rank.log", cfg->tmp_dir);
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/frame_rank.c", cfg->repo);
    snprintf(ref_out, sizeof(ref_out), "%s/opt_frame_rank_ref.out", cfg->tmp_dir);
    snprintf(cand_out, sizeof(cand_out), "%s/opt_frame_rank_cand.out", cfg->tmp_dir);
    snprintf(c_body, sizeof(c_body), "%s/opt_frame_rank_cb.o", cfg->tmp_dir);
    snprintf(c_drv, sizeof(c_drv), "%s/opt_frame_rank_cd.o", cfg->tmp_dir);
    snprintf(o_body, sizeof(o_body), "%s/opt_frame_rank_ob.o", cfg->tmp_dir);
    snprintf(o_drv, sizeof(o_drv), "%s/opt_frame_rank_od.o", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/opt_frame_rank_exe", cfg->tmp_dir);

    bool ok = true;
    uint32_t near_disp8 = 0u;
    for (uint32_t pass = 0u; pass < 2u && ok; pass += 1u)
    {
        const bool vec32 = pass == 1u;
        const char* const arch = vec32 ? "-march=x86-64-v3" : "-march=x86-64";
        const char* const def = vec32 ? "-DBUSTER_TEST_VEC32=1" : "-UBUSTER_TEST_VEC32";
        char* av_cb[] = { (char*)cfg->clang_bin, "-O2", (char*)arch, (char*)def, "-DBUSTER_FRAME_BODY", "-w", "-c", src, "-o", c_body, NULL };
        char* av_cd[] = { (char*)cfg->clang_bin, "-O2", (char*)arch, (char*)def, "-w", "-c", src, "-o", c_drv, NULL };
        char* av_ob[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "--opt-verify", (char*)arch, (char*)def, "-DBUSTER_FRAME_BODY", "-w", "-c", src, "-o", o_body, NULL };
        char* av_od[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "--opt-verify", (char*)arch, (char*)def, "-w", "-c", src, "-o", o_drv, NULL };
        ok = wf_run_proc(av_cb, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 &&
             wf_run_proc(av_cd, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 &&
             wf_run_proc(av_ob, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 &&
             wf_run_proc(av_od, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
        if (ok && !vec32)
        {
            ok = wf_opt_frame_rank_disp8(cfg, o_body, "fn_hot_ranked", &near_disp8) && near_disp8 >= 12u;
        }
        if (ok && wf_path_exists(cfg->wf_objcheck_bin))
        {
            char* oc[] = { (char*)cfg->wf_objcheck_bin, o_body, NULL };
            ok = wf_run_proc(oc, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
        }
        char* ld_ref[] = { c_body, c_drv, "-o", exe, NULL };
        ok = ok && wf_link(cfg, ld_ref, false, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, ref_out) == 0;
        char* pairs[3][2] = {
            { o_body, c_drv },
            { c_body, o_drv },
            { o_body, o_drv },
        };
        for (uint32_t pi = 0u; pi < 3u && ok; pi += 1u)
        {
            char* ld[] = { pairs[pi][0], pairs[pi][1], "-o", exe, NULL };
            ok = wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, cand_out) == 0 &&
                 wf_files_equal(ref_out, cand_out);
        }
    }
    if (ok)
    {
        printf("  [self] ranked frame placement (#6314: over-aligned, VLA/alloca, 64KiB/270-local, stack args, callee-saved, varargs, setjmp, 16/32B spills, escaping addrs, _Unwind_Backtrace; %u disp8 sites in fn_hot_ranked) PASS\n",
               near_disp8);
    }
    else
    {
        fprintf(stderr, "[self] FAIL: opt/exec/frame_rank.c (near_disp8=%u):\n", near_disp8);
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// Reads an ELF64 relocatable object's size and section header sizes/types for zero-init BSS tests (#6588).
typedef struct
{
    uint64_t file_size;
    uint64_t data_size;
    uint64_t bss_size;
    uint64_t tdata_size;
    uint64_t tbss_size;
    uint64_t data_align;
    uint64_t bss_align;
    uint64_t tdata_align;
    uint64_t tbss_align;
    uint64_t empty_size;
    uint32_t bss_type;
    uint32_t tbss_type;
    uint32_t custom_bss_type;
    uint32_t custom_data_type;
    bool empty_found;
    bool ok;
} WfZeroElfInfo;

static WfZeroElfInfo wf_zero_elf_inspect(const char* path)
{
    WfZeroElfInfo info = { 0 };
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long sz = ftell(fp);
            if (sz >= (long)sizeof(Elf64_Ehdr) && fseek(fp, 0, SEEK_SET) == 0)
            {
                uint8_t* const buf = (uint8_t*)malloc((size_t)sz);
                if (buf != NULL && fread(buf, 1u, (size_t)sz, fp) == (size_t)sz)
                {
                    Elf64_Ehdr eh;
                    memcpy(&eh, buf, sizeof(eh));
                    const uint64_t sht_end = eh.e_shoff + (uint64_t)eh.e_shnum * eh.e_shentsize;
                    if (eh.e_ident[0] == 0x7fu && eh.e_ident[1] == 'E' && eh.e_ident[2] == 'L' && eh.e_ident[3] == 'F' &&
                        eh.e_shnum > 0u && eh.e_shstrndx < eh.e_shnum && eh.e_shentsize == sizeof(Elf64_Shdr) &&
                        sht_end <= (uint64_t)sz)
                    {
                        const Elf64_Shdr* const sh = (const Elf64_Shdr*)(buf + eh.e_shoff);
                        const Elf64_Shdr str_sh = sh[eh.e_shstrndx];
                        if (str_sh.sh_offset + str_sh.sh_size <= (uint64_t)sz)
                        {
                            const char* const strs = (const char*)(buf + str_sh.sh_offset);
                            info.file_size = (uint64_t)sz;
                            info.ok = true;
                            for (uint32_t i = 0u; i < eh.e_shnum; i += 1u)
                            {
                                if (sh[i].sh_name < str_sh.sh_size)
                                {
                                    const char* const nm = strs + sh[i].sh_name;
                                    if (strcmp(nm, ".data") == 0)
                                    {
                                        info.data_size = sh[i].sh_size;
                                        info.data_align = sh[i].sh_addralign;
                                    }
                                    else if (strcmp(nm, ".bss") == 0)
                                    {
                                        info.bss_size = sh[i].sh_size;
                                        info.bss_align = sh[i].sh_addralign;
                                        info.bss_type = sh[i].sh_type;
                                    }
                                    else if (strcmp(nm, ".tdata") == 0)
                                    {
                                        info.tdata_size = sh[i].sh_size;
                                        info.tdata_align = sh[i].sh_addralign;
                                    }
                                    else if (strcmp(nm, ".tbss") == 0)
                                    {
                                        info.tbss_size = sh[i].sh_size;
                                        info.tbss_align = sh[i].sh_addralign;
                                        info.tbss_type = sh[i].sh_type;
                                    }
                                    else if (strcmp(nm, ".bss.zsec") == 0)
                                    {
                                        info.custom_bss_type = sh[i].sh_type;
                                    }
                                    else if (strcmp(nm, "zdata") == 0)
                                    {
                                        info.custom_data_type = sh[i].sh_type;
                                    }
                                }
                                if (sh[i].sh_type == SHT_SYMTAB && sh[i].sh_link < eh.e_shnum &&
                                    sh[i].sh_entsize == sizeof(Elf64_Sym) && sh[i].sh_offset + sh[i].sh_size <= (uint64_t)sz)
                                {
                                    const Elf64_Shdr symstr = sh[sh[i].sh_link];
                                    if (symstr.sh_offset + symstr.sh_size <= (uint64_t)sz)
                                    {
                                        const Elf64_Sym* const syms = (const Elf64_Sym*)(buf + sh[i].sh_offset);
                                        const char* const sstrs = (const char*)(buf + symstr.sh_offset);
                                        const uint64_t nsym = sh[i].sh_size / sizeof(Elf64_Sym);
                                        for (uint64_t si = 0u; si < nsym; si += 1u)
                                        {
                                            if (syms[si].st_name < symstr.sh_size && strcmp(sstrs + syms[si].st_name, "emp") == 0)
                                            {
                                                info.empty_found = true;
                                                info.empty_size = syms[si].st_size;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                free(buf);
            }
        }
        fclose(fp);
    }
    return info;
}

static uint32_t wf_zero_rng_next(uint64_t* state)
{
    *state = *state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return (uint32_t)(*state >> 32);
}

static bool wf_zero_check_obj(const WfGateCfg* cfg, const char* obj, const char* log)
{
    char* av[] = { (char*)cfg->wf_objcheck_bin, (char*)obj, NULL };
    return wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
}

// Verifies zero-initialized static/global/TLS objects go to SHT_NOBITS .bss/.tbss without hitting .data/.tdata caps,
// preserves negative floating zero in .data/.tdata, handles complex zero expressions and attributes, keeps diagnostics,
// and matches clang across 32 deterministic random translation units (#6588).
static bool wf_opt_zero_init_bss(const WfGateCfg* cfg)
{
    char src[PATH_MAX], obj[PATH_MAX], exe[PATH_MAX], want[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/zero_bss.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/zero_bss.o", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/zero_bss", cfg->tmp_dir);
    snprintf(want, sizeof(want), "%s/zero_bss.want", cfg->tmp_dir);
    snprintf(out, sizeof(out), "%s/zero_bss.out", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/zero_bss.log", cfg->tmp_dir);

    const char* const main_cases[] = {
        // 0: 4 MiB + >16 MiB file-scope, block-scope static, const, struct, unsized, and >256 KiB TLS zero-init.
        "#include <stdio.h>\n"
        "#include <stddef.h>\n"
        "int a4m[1048576] = { 0 };\n"
        "int a16m[4194305] = { 0 };\n"
        "int a2d[1024][4097] = { { 0 } };\n"
        "double d16m[2097153] = { 0.0, 0.0 };\n"
        "const int ca16m[4194305] = { 0 };\n"
        "struct Big { int hdr; int buf[4194305]; } gbig = { { 0 } };\n"
        "int unsz[] = { 0, 0, 0, 0 };\n"
        "_Thread_local int tls_big[65537] = { 0 };\n"
        "int expr_z = 1 - 1;\n"
        "struct Mix { int a; double b; void *p; } cmix = { .a = 0, .b = +0.0, .p = (void*)0 };\n"
        "int zlist[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };\n"
        "int __attribute__((aligned(64))) al_z[4] = { 0 };\n"
        "int __attribute__((weak)) wk_z[4] = { 0 };\n"
        "static int st_z[4] = { 0 };\n"
        "int sec_bss[4] __attribute__((section(\".bss.zsec\"))) = { 0 };\n"
        "int sec_dat[4] __attribute__((section(\"zdata\"))) = { 0 };\n"
        "int main(void)\n"
        "{\n"
        "    static int loc_big[4194305] = { 0 };\n"
        "    static int loc_z2[4194305] = { 0, 0 };\n"
        "    static _Thread_local int loc_tls[65537] = { 0 };\n"
        "    a16m[4194304] = 7;\n"
        "    a2d[1023][4096] = 5;\n"
        "    loc_big[4194304] = 9;\n"
        "    loc_z2[4194304] = 3;\n"
        "    tls_big[65536] = 11;\n"
        "    loc_tls[65536] = 13;\n"
        "    printf(\"%d %d %d %d %d %zu %d %d %d %d %d %d %d %d %d %d\\n\",\n"
        "           a4m[0], a4m[1048575], a16m[0], a16m[4194304] + a2d[1023][4096], ca16m[0] + ca16m[4194304],\n"
        "           sizeof(unsz), gbig.hdr + gbig.buf[4194304], tls_big[0] + tls_big[65536],\n"
        "           loc_big[0] + loc_big[4194304] + loc_z2[4194304], loc_tls[0] + loc_tls[65536], expr_z,\n"
        "           cmix.a + (cmix.b == 0.0) + (cmix.p == 0), zlist[7] + al_z[3] + wk_z[3] + st_z[3],\n"
        "           sec_bss[3], sec_dat[3], d16m[2097152] == 0.0);\n"
        "    return 0;\n"
        "}\n",
        // 1: Negative floating zero must stay in .data/.tdata and preserve IEEE-754 sign bit.
        "#include <stdio.h>\n"
        "#include <string.h>\n"
        "#include <stdint.h>\n"
        "float nf = -0.0f;\n"
        "double nd = -0.0;\n"
        "long double nld = -0.0L;\n"
        "double narr[4] = { -0.0, 0.0, -0.0, 0.0 };\n"
        "struct NS { int a; double d; } ns = { 0, -0.0 };\n"
        "_Thread_local double tnd = -0.0;\n"
        "static unsigned fbits(float x) { uint32_t u = 0; memcpy(&u, &x, 4); return u; }\n"
        "static unsigned long long dbits(double x) { uint64_t u = 0; memcpy(&u, &x, 8); return u; }\n"
        "static unsigned ldsign(long double x) { unsigned char b[16] = { 0 }; memcpy(b, &x, 10); return (b[9] >> 7) & 1u; }\n"
        "int main(void)\n"
        "{\n"
        "    static double loc_nd = -0.0;\n"
        "    printf(\"%08x %016llx %u %016llx %016llx %016llx %016llx %016llx\\n\",\n"
        "           fbits(nf), dbits(nd), ldsign(nld), dbits(narr[0]), dbits(narr[1]),\n"
        "           dbits(ns.d), dbits(tnd), dbits(loc_nd));\n"
        "    return 0;\n"
        "}\n",
        // 2: Relocation stays in .data while zero-initialized target goes to .bss.
        "#include <stdio.h>\n"
        "int target[1024] = { 0 };\n"
        "int *ptr = &target[512];\n"
        "int main(void)\n"
        "{\n"
        "    target[512] = 42;\n"
        "    printf(\"%d %td\\n\", *ptr, ptr - target);\n"
        "    return 0;\n"
        "}\n",
        // 3: Over-aligned zero promotion rewinds .data/.tdata sh_addralign; unnamed bitfield first field; GNU empty struct size 0.
        "#include <stdio.h>\n"
        "#include <stdint.h>\n"
        "_Alignas(64) int fz = 1 - 1;\n"
        "int fy = 1;\n"
        "_Alignas(64) _Thread_local int tz = 1 - 1;\n"
        "_Thread_local int ty = 1;\n"
        "struct UB { int :0; int buf[4194305]; } gub = { 0 };\n"
        "struct Empty {};\n"
        "struct Empty emp = {};\n"
        "int main(void)\n"
        "{\n"
        "    _Alignas(64) static int lz = 1 - 1;\n"
        "    static int ly = 2;\n"
        "    _Alignas(64) static _Thread_local int ltz = 1 - 1;\n"
        "    static _Thread_local int lty = 2;\n"
        "    gub.buf[4194304] = 9;\n"
        "    printf(\"%d %d %d %d %d %d %d %d %zu %d %d %d %d\\n\",\n"
        "           fz, fy, tz, ty, lz, ly, ltz, lty, sizeof(emp),\n"
        "           ((uintptr_t)&fz & 63u) == 0u, ((uintptr_t)&tz & 63u) == 0u,\n"
        "           ((uintptr_t)&lz & 63u) == 0u, ((uintptr_t)&ltz & 63u) == 0u);\n"
        "    return gub.buf[4194304] == 9 ? 0 : 1;\n"
        "}\n",
    };

    bool ok = wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_build_wait(cfg, 17u);
    for (uint32_t ci = 0u; ci < 4u && ok; ci += 1u)
    {
        ok = wf_write_text(src, main_cases[ci]);
        char* cc_ref[] = { (char*)cfg->clang_bin, "-std=gnu17", "-O2", "-c", src, "-o", obj, NULL };
        char* ld[] = { obj, "-o", exe, NULL };
        ok = ok && wf_run_proc(cc_ref, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
             wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, want) == 0;
        for (uint32_t drv = 0u; drv < 2u && ok; drv += 1u)
        {
            char* cc_wf[] = { (char*)(drv == 0u ? cfg->wf_cc_bin : cfg->wf_opt_cc_bin), "-std=gnu17",
                              drv == 0u ? "-O0" : "-O2", "-c", src, "-o", obj, NULL };
            (void)unlink(obj);
            ok = wf_run_proc(cc_wf, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_zero_check_obj(cfg, obj, log);
            const WfZeroElfInfo info = ok ? wf_zero_elf_inspect(obj) : (WfZeroElfInfo){ 0 };
            ok = ok && info.ok;
            if (ok && ci == 0u)
            {
                ok = info.data_size == 0u && info.tdata_size == 0u && info.bss_type == SHT_NOBITS &&
                     info.tbss_type == SHT_NOBITS && info.bss_size >= 4u * 16777220u &&
                     info.tbss_size >= 2u * 262148u && info.file_size < 32768u &&
                     info.custom_bss_type == SHT_NOBITS && info.custom_data_type == SHT_PROGBITS;
            }
            else if (ok && ci == 1u)
            {
                ok = info.data_size > 0u && info.tdata_size > 0u;
            }
            else if (ok && ci == 2u)
            {
                ok = info.data_size == 8u && info.bss_size >= 4096u && info.bss_type == SHT_NOBITS;
            }
            else if (ok && ci == 3u)
            {
                ok = info.bss_align == 64u && info.data_align == 16u && info.tbss_align == 64u &&
                     info.tdata_align == 16u && info.bss_size >= 16777220u &&
                     info.empty_found && info.empty_size == 0u;
            }
            ok = ok && wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
                 wf_opt_run_to(exe, cfg->tmp_dir, out) == 0 && wf_files_equal(want, out);
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: #6588 zero-init case %u (%s): data=%llu bss=%llu tdata=%llu tbss=%llu file=%llu\n",
                        ci, drv == 0u ? "buster-cc" : "buster-opt -O2", (unsigned long long)info.data_size,
                        (unsigned long long)info.bss_size, (unsigned long long)info.tdata_size,
                        (unsigned long long)info.tbss_size, (unsigned long long)info.file_size);
                wf_print_file_tail(log, 2048u);
            }
        }
    }

    // Invalid zero-like initializer shapes must still fail to compile.
    if (ok)
    {
        static const char* const bad_cases[] = {
            "int bad_syntax[2] = { 0, , 0 };\n",
            "int x; int bad_nonconst = x;\n",
            "int bad_desig[2] = { .x = 0 };\n",
            "int bad_undecl[2] = { 0, nope };\n",
            "void *bad_ptr = 0.0;\n",
        };
        for (uint32_t bi = 0u; bi < sizeof(bad_cases) / sizeof(bad_cases[0]) && ok; bi += 1u)
        {
            ok = wf_write_text(src, bad_cases[bi]);
            char* cc_bad[] = { (char*)cfg->wf_cc_bin, "-std=gnu17", "-c", src, "-o", obj, NULL };
            const int rc = ok ? wf_run_proc(cc_bad, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) : 0;
            if (rc == 0)
            {
                ok = false;
                fprintf(stderr, "[self] FAIL: #6588 invalid case %u unexpectedly compiled\n", bi);
            }
        }
    }

    // 32 deterministic random translation units compared against clang -O2.
    uint64_t rng = UINT64_C(0x6588cafe12345678);
    char* const prog = (char*)malloc(65536u);
    ok = ok && prog != NULL;
    for (uint32_t u = 0u; u < 32u && ok; u += 1u)
    {
        size_t pos = 0u;
        pos += (size_t)snprintf(prog + pos, 65536u - pos,
                                "#include <stdio.h>\n#include <stdint.h>\n#include <string.h>\n"
                                "static uint64_t h64(uint64_t a, uint64_t b) { return (a ^ b) * 1099511628211ULL; }\n"
                                "static uint64_t db(double d) { uint64_t u = 0; memcpy(&u, &d, 8); return u; }\n"
                                "struct S { int x; double d; short s[3]; };\n");
        const bool all_zero_unit = (u & 3u) == 0u;
        const uint32_t nglob = 6u + (wf_zero_rng_next(&rng) % 6u);
        uint32_t kinds_g[16] = { 0 };
        uint32_t lens_g[16] = { 0 };
        for (uint32_t g = 0u; g < nglob; g += 1u)
        {
            const uint32_t r = wf_zero_rng_next(&rng);
            const bool make_nz = !all_zero_unit && (r & 3u) == 0u;
            const uint32_t shape = (r >> 2) % 6u;
            const bool is_tls = (r & 256u) != 0u && shape != 5u;
            const char* const qual = is_tls ? "_Thread_local " : ((r & 512u) != 0u ? "static " : "");
            kinds_g[g] = shape;
            if (shape == 0u)
            {
                const uint32_t n = (g == 0u && all_zero_unit) ? (is_tls ? 70000u : 4194305u) : (1u + (r >> 8) % 64u);
                lens_g[g] = n;
                if (make_nz)
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sint g%u[%u] = { %d, 0 };\n", qual, g, n, (int)(r % 97u) + 1);
                }
                else
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sint g%u[%u] = %s;\n", qual, g, n,
                                            (r & 1024u) != 0u ? "{ 0 }" : "{ 0, }");
                }
            }
            else if (shape == 1u)
            {
                const uint32_t n = 1u + ((r >> 8) % 8u);
                lens_g[g] = n;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sdouble g%u[%u] = { %s };\n", qual, g, n,
                                        make_nz ? ((r & 1024u) != 0u ? "-0.0" : "1.25") : "+0.0");
            }
            else if (shape == 2u)
            {
                lens_g[g] = 1u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sstruct S g%u = %s;\n", qual, g,
                                        make_nz ? "{ 3, -0.0, { 1, 2, 3 } }" : ((r & 1024u) != 0u ? "{ 0 }" : "{ { 0 } }"));
            }
            else if (shape == 3u)
            {
                lens_g[g] = 4u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sint g%u[] = { %d, 0, %d, 0 };\n", qual, g,
                                        make_nz ? 5 : 0, make_nz ? -7 : 0);
            }
            else if (shape == 4u)
            {
                lens_g[g] = 1u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%svoid *g%u = %s;\n", qual, g,
                                        make_nz ? "(void*)0" : "0");
            }
            else
            {
                lens_g[g] = 1u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sint g%u = %s;\n", qual, g,
                                        make_nz ? "42" : "(7 - 7)");
            }
        }
        pos += (size_t)snprintf(prog + pos, 65536u - pos,
                                "int main(void)\n{\n"
                                "    static int loc_z[%u] = { 0 };\n"
                                "    static double loc_d = %s;\n"
                                "    uint64_t acc = 14695981039346656037ULL;\n"
                                "    acc = h64(acc, (uint64_t)loc_z[%u]);\n"
                                "    acc = h64(acc, db(loc_d));\n",
                                all_zero_unit ? 4194305u : 16u, all_zero_unit ? "0.0" : "-0.0",
                                all_zero_unit ? 4194304u : 15u);
        for (uint32_t g = 0u; g < nglob; g += 1u)
        {
            const uint32_t last = lens_g[g] > 0u ? lens_g[g] - 1u : 0u;
            if (kinds_g[g] == 0u || kinds_g[g] == 3u)
            {
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "    acc = h64(acc, (uint64_t)(unsigned)g%u[0]); acc = h64(acc, (uint64_t)(unsigned)g%u[%u]);\n", g, g, last);
            }
            else if (kinds_g[g] == 1u)
            {
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "    acc = h64(acc, db(g%u[0])); acc = h64(acc, db(g%u[%u]));\n", g, g, last);
            }
            else if (kinds_g[g] == 2u)
            {
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "    acc = h64(acc, (uint64_t)(unsigned)g%u.x); acc = h64(acc, db(g%u.d)); acc = h64(acc, (uint64_t)(unsigned)g%u.s[2]);\n", g, g, g);
            }
            else if (kinds_g[g] == 4u)
            {
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "    acc = h64(acc, (uint64_t)(uintptr_t)g%u);\n", g);
            }
            else
            {
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "    acc = h64(acc, (uint64_t)(unsigned)g%u);\n", g);
            }
        }
        pos += (size_t)snprintf(prog + pos, 65536u - pos, "    printf(\"%%016llx\\n\", (unsigned long long)acc);\n    return 0;\n}\n");
        ok = wf_write_text(src, prog);
        char* cc_ref[] = { (char*)cfg->clang_bin, "-std=gnu17", "-O2", "-c", src, "-o", obj, NULL };
        char* ld[] = { obj, "-o", exe, NULL };
        ok = ok && wf_run_proc(cc_ref, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
             wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, want) == 0;
        for (uint32_t drv = 0u; drv < 2u && ok; drv += 1u)
        {
            char* cc_wf[] = { (char*)(drv == 0u ? cfg->wf_cc_bin : cfg->wf_opt_cc_bin), "-std=gnu17",
                              drv == 0u ? "-O0" : "-O2", "-c", src, "-o", obj, NULL };
            (void)unlink(obj);
            ok = wf_run_proc(cc_wf, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_zero_check_obj(cfg, obj, log);
            const WfZeroElfInfo info = ok ? wf_zero_elf_inspect(obj) : (WfZeroElfInfo){ 0 };
            ok = ok && info.ok && (!all_zero_unit || (info.data_size == 0u && info.tdata_size == 0u && info.file_size < 32768u));
            ok = ok && wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
                 wf_opt_run_to(exe, cfg->tmp_dir, out) == 0 && wf_files_equal(want, out);
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: #6588 random unit %u (%s): all_zero=%u data=%llu tdata=%llu file=%llu\n",
                        u, drv == 0u ? "buster-cc" : "buster-opt -O2", (unsigned)all_zero_unit,
                        (unsigned long long)info.data_size, (unsigned long long)info.tdata_size,
                        (unsigned long long)info.file_size);
                wf_print_file_tail(log, 2048u);
            }
        }
    }
    free(prog);

    if (ok)
    {
        printf("  [self] zero-initialized static/global/TLS objects in .bss/.tbss, -0.0 preservation, and 32 random units (#6588) PASS\n");
    }
    return ok;
}

// Reads ELF64 section sizes/alignments for global/TLS alignment tests (#6595).
typedef struct
{
    uint64_t data_size;
    uint64_t bss_size;
    uint64_t tdata_size;
    uint64_t tbss_size;
    uint64_t data_align;
    uint64_t bss_align;
    uint64_t tdata_align;
    uint64_t tbss_align;
    bool ok;
} WfAlignElfInfo;

static WfAlignElfInfo wf_align_elf_inspect(const char* path)
{
    WfAlignElfInfo info = { 0 };
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long sz = ftell(fp);
            if (sz >= (long)sizeof(Elf64_Ehdr) && fseek(fp, 0, SEEK_SET) == 0)
            {
                uint8_t* const buf = (uint8_t*)malloc((size_t)sz);
                if (buf != NULL && fread(buf, 1u, (size_t)sz, fp) == (size_t)sz)
                {
                    Elf64_Ehdr eh;
                    memcpy(&eh, buf, sizeof(eh));
                    const uint64_t sht_end = eh.e_shoff + (uint64_t)eh.e_shnum * eh.e_shentsize;
                    if (eh.e_ident[0] == 0x7fu && eh.e_ident[1] == 'E' && eh.e_ident[2] == 'L' && eh.e_ident[3] == 'F' &&
                        eh.e_shnum > 0u && eh.e_shstrndx < eh.e_shnum && eh.e_shentsize == sizeof(Elf64_Shdr) &&
                        sht_end <= (uint64_t)sz)
                    {
                        const Elf64_Shdr* const sh = (const Elf64_Shdr*)(buf + eh.e_shoff);
                        const Elf64_Shdr str_sh = sh[eh.e_shstrndx];
                        if (str_sh.sh_offset + str_sh.sh_size <= (uint64_t)sz)
                        {
                            const char* const strs = (const char*)(buf + str_sh.sh_offset);
                            info.ok = true;
                            for (uint32_t i = 0u; i < eh.e_shnum; i += 1u)
                            {
                                if (sh[i].sh_name < str_sh.sh_size)
                                {
                                    const char* const nm = strs + sh[i].sh_name;
                                    if (strcmp(nm, ".data") == 0)
                                    {
                                        info.data_size = sh[i].sh_size;
                                        info.data_align = sh[i].sh_addralign;
                                    }
                                    else if (strcmp(nm, ".bss") == 0)
                                    {
                                        info.bss_size = sh[i].sh_size;
                                        info.bss_align = sh[i].sh_addralign;
                                    }
                                    else if (strcmp(nm, ".tdata") == 0)
                                    {
                                        info.tdata_size = sh[i].sh_size;
                                        info.tdata_align = sh[i].sh_addralign;
                                    }
                                    else if (strcmp(nm, ".tbss") == 0)
                                    {
                                        info.tbss_size = sh[i].sh_size;
                                        info.tbss_align = sh[i].sh_addralign;
                                    }
                                }
                            }
                        }
                    }
                }
                free(buf);
            }
        }
        fclose(fp);
    }
    return info;
}

static uint32_t wf_align_rng_next(uint64_t* state)
{
    *state = *state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return (uint32_t)(*state >> 32);
}

static bool wf_align_check_obj(const WfGateCfg* cfg, const char* obj, const char* log)
{
    char* av[] = { (char*)cfg->wf_objcheck_bin, (char*)obj, NULL };
    return wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
}

// Verifies natural/ABI/requested global and TLS object alignment (#6595): consecutive 1-byte objects in .tdata/.tbss/
// .data/.bss (including 16,385 initialized TLS bytes and pthread_create with a 96 KiB stack), >=16-byte array and
// vector alignment, explicit and late-declared alignments across all four sections, address constants, local statics,
// and 32 deterministic random translation units against clang -O2 and wf_objcheck.
static bool wf_opt_global_align(const WfGateCfg* cfg)
{
    char src[PATH_MAX], drv_src[PATH_MAX], obj[PATH_MAX], drv_obj[PATH_MAX], exe[PATH_MAX];
    char want[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/galign.c", cfg->tmp_dir);
    snprintf(drv_src, sizeof(drv_src), "%s/galign_drv.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/galign.o", cfg->tmp_dir);
    snprintf(drv_obj, sizeof(drv_obj), "%s/galign_drv.o", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/galign", cfg->tmp_dir);
    snprintf(want, sizeof(want), "%s/galign.want", cfg->tmp_dir);
    snprintf(out, sizeof(out), "%s/galign.out", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/galign.log", cfg->tmp_dir);

    bool ok = wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_build_wait(cfg, 17u);

    // 1. Exact #6595 reproducers: 8,192 and 16,385 1-byte TLS vars + 96 KiB stack pthread_create, plus .tbss/.data/.bss.
    char* const big = (char*)malloc(1048576u);
    ok = ok && big != NULL;
    if (ok)
    {
        ok = wf_write_text(drv_src,
                           "#define _POSIX_C_SOURCE 200809L\n"
                           "#include <pthread.h>\n"
                           "#include <stdio.h>\n"
                           "extern int check(void);\n"
                           "extern _Thread_local unsigned char x0;\n"
                           "static void *worker(void *bad) { return check() ? bad : NULL; }\n"
                           "int main(void)\n"
                           "{\n"
                           "    pthread_attr_t a;\n"
                           "    pthread_t t;\n"
                           "    void *result = &a;\n"
                           "    if (check() || pthread_attr_init(&a)) return 2;\n"
                           "    x0 = 7;\n"
                           "    if (pthread_attr_setstacksize(&a, 96 * 1024)) return 3;\n"
                           "    int e = pthread_create(&t, &a, worker, &a);\n"
                           "    if (!e) e = pthread_join(t, &result);\n"
                           "    pthread_attr_destroy(&a);\n"
                           "    printf(\"%d %d %u\\n\", e, result != NULL, (unsigned)x0);\n"
                           "    return (e || result || x0 != 7) ? 1 : 0;\n"
                           "}\n");
        char* cc_drv[] = { (char*)cfg->clang_bin, "-std=c17", "-O2", "-c", drv_src, "-o", drv_obj, NULL };
        ok = ok && wf_run_proc(cc_drv, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0;
    }
    static const uint32_t tls_counts[2] = { 8192u, 16385u };
    for (uint32_t ti = 0u; ti < 2u && ok; ti += 1u)
    {
        const uint32_t n = tls_counts[ti];
        size_t pos = 0u;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            pos += (size_t)snprintf(big + pos, 1048576u - pos, "_Thread_local unsigned char x%u = 1;\n", i);
        }
        pos += (size_t)snprintf(big + pos, 1048576u - pos, "int check(void) { return x0 != 1 || x%u != 1; }\n", n - 1u);
        ok = wf_write_text(src, big);
        for (uint32_t drv = 0u; drv < 2u && ok; drv += 1u)
        {
            char* cc_wf[] = { (char*)(drv == 0u ? cfg->wf_cc_bin : cfg->wf_opt_cc_bin), "-std=c17",
                              drv == 0u ? "-O0" : "-O2", "-c", src, "-o", obj, NULL };
            (void)unlink(obj);
            ok = wf_run_proc(cc_wf, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_align_check_obj(cfg, obj, log);
            const WfAlignElfInfo info = ok ? wf_align_elf_inspect(obj) : (WfAlignElfInfo){ 0 };
            ok = ok && info.ok && info.tdata_size == (uint64_t)n;
            if (ok && n == 8192u)
            {
                char* ld[] = { drv_obj, obj, "-pthread", "-o", exe, NULL };
                ok = wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, out) == 0;
            }
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: #6595 TLS %u-byte case (%s): tdata=%llu\n",
                        n, drv == 0u ? "buster-cc" : "buster-opt -O2", (unsigned long long)info.tdata_size);
                wf_print_file_tail(log, 2048u);
            }
        }
    }

    // Check .tbss, .data, and .bss packing for 8,192 1-byte globals too.
    for (uint32_t sk = 0u; sk < 3u && ok; sk += 1u)
    {
        const uint32_t n = 8192u;
        size_t pos = 0u;
        const char* const decl_fmt = sk == 0u ? "_Thread_local unsigned char x%u;\n"
                                     : sk == 1u ? "unsigned char x%u = 1;\n"
                                                : "unsigned char x%u;\n";
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            pos += (size_t)snprintf(big + pos, 1048576u - pos, decl_fmt, i);
        }
        pos += (size_t)snprintf(big + pos, 1048576u - pos, "int check(void) { return x0 + x8191; }\n");
        ok = wf_write_text(src, big);
        for (uint32_t drv = 0u; drv < 2u && ok; drv += 1u)
        {
            char* cc_wf[] = { (char*)(drv == 0u ? cfg->wf_cc_bin : cfg->wf_opt_cc_bin), "-std=c17",
                              drv == 0u ? "-O0" : "-O2", "-c", src, "-o", obj, NULL };
            (void)unlink(obj);
            ok = wf_run_proc(cc_wf, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_align_check_obj(cfg, obj, log);
            const WfAlignElfInfo info = ok ? wf_align_elf_inspect(obj) : (WfAlignElfInfo){ 0 };
            const uint64_t got_sz = sk == 0u ? info.tbss_size : sk == 1u ? info.data_size : info.bss_size;
            ok = ok && info.ok && got_sz == (uint64_t)n;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: #6595 section %u packing (%s): size=%llu\n",
                        sk, drv == 0u ? "buster-cc" : "buster-opt -O2", (unsigned long long)got_sz);
                wf_print_file_tail(log, 2048u);
            }
        }
    }
    free(big);

    // 2. Mixed natural alignments, ABI >=16B arrays, vectors, over-aligned & redeclared alignments in all 4 sections,
    //    relocations/address constants, and block-scope statics compared against clang -O2.
    if (ok)
    {
        static const char* const mixed_prog =
            "#include <stdio.h>\n"
            "#include <stdint.h>\n"
            "typedef int v4i __attribute__((vector_size(16)));\n"
            "typedef int v8i __attribute__((vector_size(32)));\n"
            "struct S1 { unsigned char b[16]; };\n"
            "struct S4 { int a[5]; };\n"
            "unsigned char d_c0 = 1, d_c1 = 2, d_c2 = 3;\n"
            "short d_s = 1001;\n"
            "unsigned char d_c3 = 4;\n"
            "int d_i = 2002;\n"
            "unsigned char d_c4 = 5;\n"
            "long long d_l = 3003;\n"
            "unsigned char d_c5 = 6;\n"
            "long double d_ld = 4.5L;\n"
            "unsigned char d_c6 = 7;\n"
            "__int128 d_i128 = 5005;\n"
            "unsigned char d_a1[1] = { 9 };\n"
            "unsigned char d_a15[15] = { 1, 2, 3 };\n"
            "unsigned char d_a16[16] = { 4, 5, 6 };\n"
            "unsigned char d_u2[] = { 7, 8 };\n"
            "unsigned char d_u16[] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };\n"
            "struct S1 d_s1 = { { 11 } };\n"
            "struct S4 d_s4 = { { 22 } };\n"
            "v4i d_v4 = { 1, 2, 3, 4 };\n"
            "v8i d_v8 = { 1, 2, 3, 4, 5, 6, 7, 8 };\n"
            "unsigned char d_al32 __attribute__((aligned(32))) = 33;\n"
            "_Alignas(64) unsigned char d_al64 = 64;\n"
            "// Alignment declared on prior extern or later tentative redeclaration (honored by clang and buster):\n"
            "extern unsigned char prior_d __attribute__((aligned(16)));\n"
            "extern int *prior_reloc_p __attribute__((aligned(64)));\n"
            "extern _Thread_local unsigned char prior_td __attribute__((aligned(32)));\n"
            "extern _Thread_local unsigned char prior_tb __attribute__((aligned(16)));\n"
            "unsigned char pad_d = 1;\n"
            "unsigned char prior_d = 71;\n"
            "unsigned char *prior_d_ptr = &prior_d;\n"
            "int tgt_val = 99;\n"
            "unsigned char pad_p = 2;\n"
            "int *prior_reloc_p = &tgt_val;\n"
            "unsigned char pad_b;\n"
            "unsigned char late_b;\n"
            "unsigned char late_b __attribute__((aligned(8)));\n"
            "_Thread_local unsigned char pad_td = 3;\n"
            "_Thread_local unsigned char prior_td = 73;\n"
            "_Thread_local unsigned char pad_tb;\n"
            "_Thread_local unsigned char prior_tb;\n"
            "static int chk(const void *p, uintptr_t a) { return ((uintptr_t)p & (a - 1u)) == 0u; }\n"
            "int main(void)\n"
            "{\n"
            "    static unsigned char lc0 = 10, lc1 = 11;\n"
            "    static unsigned char la16[16] = { 12 };\n"
            "    static unsigned char lu16[] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };\n"
            "    static _Alignas(32) unsigned char lal32 = 13;\n"
            "    static _Thread_local unsigned char ltc0 = 14, ltc1 = 15;\n"
            "    int ok = 1;\n"
            "    ok &= chk(&d_s, 2) & chk(&d_i, 4) & chk(&d_l, 8) & chk(&d_ld, 16) & chk(&d_i128, 16);\n"
            "    ok &= chk(&d_a16, 16) & chk(&d_u16, 16) & chk(&d_s4, 4) & chk(&d_v4, 16) & chk(&d_v8, 32);\n"
            "    ok &= chk(&d_al32, 32) & chk(&d_al64, 64);\n"
            "    ok &= chk(&prior_d, 16) & chk(&prior_reloc_p, 64) & chk(&late_b, 8);\n"
            "    ok &= chk(&prior_td, 32) & chk(&prior_tb, 16);\n"
            "    ok &= chk(&la16, 16) & chk(&lu16, 16) & chk(&lal32, 32);\n"
            "    ok &= (prior_d_ptr == &prior_d) & (*prior_d_ptr == 71) & (*prior_reloc_p == 99);\n"
            "    ok &= (d_c0 + d_c1 + d_c2 + d_c3 + d_c4 + d_c5 + d_c6 == 28);\n"
            "    ok &= (d_s == 1001) & (d_i == 2002) & (d_l == 3003) & (d_ld == 4.5L) & ((int)d_i128 == 5005);\n"
            "    ok &= (d_a1[0] == 9) & (d_a15[2] == 3) & (d_a16[2] == 6) & (d_u2[1] == 8) & (d_u16[15] == 16);\n"
            "    ok &= (d_s1.b[0] == 11) & (d_s4.a[0] == 22) & (d_v4[3] == 4) & (d_v8[7] == 8);\n"
            "    ok &= (d_al32 == 33) & (d_al64 == 64) & (prior_td == 73) & (late_b == 0) & (prior_tb == 0);\n"
            "    ok &= (lc0 == 10) & (lc1 == 11) & (la16[0] == 12) & (lu16[15] == 16) & (lal32 == 13) & (ltc0 == 14) & (ltc1 == 15);\n"
            "    printf(\"ok=%d\\n\", ok);\n"
            "    return ok ? 0 : 1;\n"
            "}\n";
        ok = wf_write_text(src, mixed_prog);
        char* cc_ref[] = { (char*)cfg->clang_bin, "-std=gnu17", "-O2", "-c", src, "-o", obj, NULL };
        char* ld[] = { obj, "-o", exe, NULL };
        ok = ok && wf_run_proc(cc_ref, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
             wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, want) == 0;
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: #6595 clang reference failed on mixed_prog\n");
            wf_print_file_tail(log, 2048u);
        }
        for (uint32_t drv = 0u; drv < 2u && ok; drv += 1u)
        {
            char* cc_wf[] = { (char*)(drv == 0u ? cfg->wf_cc_bin : cfg->wf_opt_cc_bin), "-std=gnu17",
                              drv == 0u ? "-O0" : "-O2", "-c", src, "-o", obj, NULL };
            (void)unlink(obj);
            ok = wf_run_proc(cc_wf, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_align_check_obj(cfg, obj, log);
            const WfAlignElfInfo info = ok ? wf_align_elf_inspect(obj) : (WfAlignElfInfo){ 0 };
            ok = ok && info.ok && info.data_align >= 64u && info.tdata_align >= 32u &&
                 wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
                 wf_opt_run_to(exe, cfg->tmp_dir, out) == 0 && wf_files_equal(want, out);
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: #6595 mixed alignment case (%s): d_al=%llu td_al=%llu\n",
                        drv == 0u ? "buster-cc" : "buster-opt -O2",
                        (unsigned long long)info.data_align, (unsigned long long)info.tdata_align);
                wf_print_file_tail(log, 2048u);
            }
        }
    }

    // 2b. Post-definition late extern aligned(...) realignment in .data, .tdata, .bss, and .tbss (including relocations).
    if (ok)
    {
        static const char* const late_def_prog =
            "#include <stdio.h>\n"
            "#include <stdint.h>\n"
            "unsigned char pad_d = 1;\n"
            "unsigned char late_d = 71;\n"
            "unsigned char *late_d_ptr = &late_d;\n"
            "int tgt_val = 99;\n"
            "unsigned char pad_p = 2;\n"
            "int *late_reloc_p = &tgt_val;\n"
            "unsigned char pad_b;\n"
            "unsigned char late_b;\n"
            "_Thread_local unsigned char pad_td = 3;\n"
            "_Thread_local unsigned char late_td = 73;\n"
            "_Thread_local unsigned char pad_tb;\n"
            "_Thread_local unsigned char late_tb;\n"
            "extern unsigned char late_d __attribute__((aligned(16)));\n"
            "extern int *late_reloc_p __attribute__((aligned(64)));\n"
            "extern unsigned char late_b __attribute__((aligned(8)));\n"
            "extern _Thread_local unsigned char late_td __attribute__((aligned(32)));\n"
            "extern _Thread_local unsigned char late_tb __attribute__((aligned(16)));\n"
            "static int chk(const void *p, uintptr_t a) { return ((uintptr_t)p & (a - 1u)) == 0u; }\n"
            "int main(void)\n"
            "{\n"
            "    int ok = chk(&late_d, 16) & chk(&late_reloc_p, 64) & chk(&late_b, 8) &\n"
            "             chk(&late_td, 32) & chk(&late_tb, 16) &\n"
            "             (late_d_ptr == &late_d) & (*late_d_ptr == 71) & (*late_reloc_p == 99) &\n"
            "             (late_td == 73) & (late_b == 0) & (late_tb == 0);\n"
            "    return ok ? 0 : 1;\n"
            "}\n";
        ok = wf_write_text(src, late_def_prog);
        char* ld[] = { obj, "-o", exe, NULL };
        for (uint32_t drv = 0u; drv < 2u && ok; drv += 1u)
        {
            char* cc_wf[] = { (char*)(drv == 0u ? cfg->wf_cc_bin : cfg->wf_opt_cc_bin), "-std=gnu17",
                              drv == 0u ? "-O0" : "-O2", "-c", src, "-o", obj, NULL };
            (void)unlink(obj);
            ok = wf_run_proc(cc_wf, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_align_check_obj(cfg, obj, log) &&
                 wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
                 wf_opt_run_to(exe, cfg->tmp_dir, out) == 0;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: #6595 post-definition late alignment (%s)\n",
                        drv == 0u ? "buster-cc" : "buster-opt -O2");
                wf_print_file_tail(log, 2048u);
            }
        }
    }

    // 3. 32 deterministic random translation units compared against clang -O2 + wf_objcheck.
    uint64_t rng = UINT64_C(0x6595a119beefcafe);
    char* const prog = (char*)malloc(65536u);
    ok = ok && prog != NULL;
    for (uint32_t u = 0u; u < 32u && ok; u += 1u)
    {
        size_t pos = 0u;
        pos += (size_t)snprintf(prog + pos, 65536u - pos,
                                "#include <stdio.h>\n#include <stdint.h>\n"
                                "typedef int v4i __attribute__((vector_size(16)));\n"
                                "struct B16 { unsigned char c[16]; };\n"
                                "static int chk(const void *p, uintptr_t a) { return ((uintptr_t)p & (a - 1u)) == 0u; }\n");
        const uint32_t nglob = 12u + (wf_align_rng_next(&rng) % 12u);
        uint32_t want_al[32] = { 0 };
        uint32_t kinds_g[32] = { 0 };
        bool late_up[32] = { 0 };
        uint32_t late_al[32] = { 0 };
        for (uint32_t g = 0u; g < nglob; g += 1u)
        {
            const uint32_t r = wf_align_rng_next(&rng);
            const uint32_t shape = r % 9u;
            const bool is_tls = (r & 16u) != 0u && shape != 8u;
            const bool is_init = (r & 32u) != 0u;
            const uint32_t exp_al = (r & 192u) == 192u ? (1u << (2u + ((r >> 8) % 5u))) : 0u;
            const char* const q = is_tls ? "_Thread_local " : "";
            char abuf[48] = "";
            if (exp_al != 0u)
            {
                snprintf(abuf, sizeof(abuf), "__attribute__((aligned(%u))) ", exp_al);
            }
            kinds_g[g] = shape;
            const uint32_t v = 1u + (r >> 12) % 100u;
            uint32_t nat = 1u;
            const bool prior_ext = (r & 512u) != 0u && shape <= 3u;
            const uint32_t prior_la = prior_ext ? (1u << (2u + ((r >> 11) % 4u))) : 0u;
            if (prior_ext)
            {
                const char* const ts = shape == 0u ? "unsigned char" : shape == 1u ? "unsigned short"
                                     : shape == 2u ? "unsigned int" : "unsigned long long";
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "extern %s%s g%u __attribute__((aligned(%u)));\n",
                                        q, ts, g, prior_la);
            }
            if (shape == 0u)
            {
                nat = 1u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sunsigned char %sg%u%s", q, abuf, g, is_init ? " = " : ";\n");
                if (is_init)
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%u;\n", v);
                }
            }
            else if (shape == 1u)
            {
                nat = 2u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sunsigned short %sg%u%s", q, abuf, g, is_init ? " = " : ";\n");
                if (is_init)
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%u;\n", v);
                }
            }
            else if (shape == 2u)
            {
                nat = 4u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sunsigned int %sg%u%s", q, abuf, g, is_init ? " = " : ";\n");
                if (is_init)
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%u;\n", v);
                }
            }
            else if (shape == 3u)
            {
                nat = 8u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sunsigned long long %sg%u%s", q, abuf, g, is_init ? " = " : ";\n");
                if (is_init)
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%uULL;\n", v);
                }
            }
            else if (shape == 4u)
            {
                nat = 16u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%s__int128 %sg%u%s", q, abuf, g, is_init ? " = " : ";\n");
                if (is_init)
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%u;\n", v);
                }
            }
            else if (shape == 5u)
            {
                nat = 1u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sunsigned char %sg%u[7]%s", q, abuf, g, is_init ? " = { " : ";\n");
                if (is_init)
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%u };\n", v);
                }
            }
            else if (shape == 6u)
            {
                nat = 16u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sunsigned char %sg%u[16]%s", q, abuf, g, is_init ? " = { " : ";\n");
                if (is_init)
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%u };\n", v);
                }
            }
            else if (shape == 7u)
            {
                nat = 1u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%sstruct B16 %sg%u%s", q, abuf, g, is_init ? " = { { " : ";\n");
                if (is_init)
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%u } };\n", v);
                }
            }
            else
            {
                nat = 16u;
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "v4i %sg%u%s", abuf, g, is_init ? " = { " : ";\n");
                if (is_init)
                {
                    pos += (size_t)snprintf(prog + pos, 65536u - pos, "%u, 0, 0, 0 };\n", v);
                }
            }
            want_al[g] = (shape == 6u && exp_al != 0u) ? exp_al : (exp_al > nat ? exp_al : nat);
            if (prior_la > want_al[g])
            {
                want_al[g] = prior_la;
            }
            if (!is_init && !is_tls && (r & 1024u) != 0u && shape <= 3u)
            {
                const uint32_t la = 1u << (2u + ((r >> 11) % 4u));
                if (la > want_al[g])
                {
                    late_up[g] = true;
                    late_al[g] = la;
                    want_al[g] = la;
                }
            }
        }
        for (uint32_t g = 0u; g < nglob; g += 1u)
        {
            if (late_up[g])
            {
                const char* const ts = kinds_g[g] == 0u ? "unsigned char" : kinds_g[g] == 1u ? "unsigned short"
                                     : kinds_g[g] == 2u ? "unsigned int" : "unsigned long long";
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "%s g%u __attribute__((aligned(%u)));\n",
                                        ts, g, late_al[g]);
            }
        }
        pos += (size_t)snprintf(prog + pos, 65536u - pos,
                                "int main(void)\n{\n    int ok = 1;\n    unsigned long long sum = 0;\n");
        for (uint32_t g = 0u; g < nglob; g += 1u)
        {
            pos += (size_t)snprintf(prog + pos, 65536u - pos, "    ok &= chk(&g%u, %u);\n", g, want_al[g]);
            if (kinds_g[g] <= 4u)
            {
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "    sum += (unsigned long long)g%u;\n", g);
            }
            else if (kinds_g[g] == 5u || kinds_g[g] == 6u || kinds_g[g] == 8u)
            {
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "    sum += (unsigned long long)g%u[0];\n", g);
            }
            else
            {
                pos += (size_t)snprintf(prog + pos, 65536u - pos, "    sum += (unsigned long long)g%u.c[0];\n", g);
            }
        }
        pos += (size_t)snprintf(prog + pos, 65536u - pos, "    printf(\"%%d %%llu\\n\", ok, sum);\n    return ok ? 0 : 1;\n}\n");
        ok = wf_write_text(src, prog);
        char* cc_ref[] = { (char*)cfg->clang_bin, "-std=gnu17", "-O2", "-c", src, "-o", obj, NULL };
        char* ld[] = { obj, "-o", exe, NULL };
        ok = ok && wf_run_proc(cc_ref, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
             wf_link(cfg, ld, true, cfg->tmp_dir, log, 60u) && wf_opt_run_to(exe, cfg->tmp_dir, want) == 0;
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: #6595 clang reference failed on random unit %u\n", u);
            wf_print_file_tail(log, 2048u);
        }
        for (uint32_t drv = 0u; drv < 2u && ok; drv += 1u)
        {
            char* cc_wf[] = { (char*)(drv == 0u ? cfg->wf_cc_bin : cfg->wf_opt_cc_bin), "-std=gnu17",
                              drv == 0u ? "-O0" : "-O2", "-c", src, "-o", obj, NULL };
            (void)unlink(obj);
            ok = wf_run_proc(cc_wf, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_align_check_obj(cfg, obj, log) &&
                 wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
                 wf_opt_run_to(exe, cfg->tmp_dir, out) == 0 && wf_files_equal(want, out);
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: #6595 random unit %u (%s)\n", u, drv == 0u ? "buster-cc" : "buster-opt -O2");
                wf_print_file_tail(log, 2048u);
            }
        }
    }
    free(prog);

    // 3b. Many (>512) single-declaration _Alignas(8) objects must not crowd out prior or late aligned(64) declarations.
    if (ok)
    {
        static const char* const many_align_prog =
            "#include <stdio.h>\n"
            "#include <stdint.h>\n"
            "#define D1(p) _Alignas(8) static char d_##p = 1;\n"
            "#define D4(p) D1(p##0) D1(p##1) D1(p##2) D1(p##3)\n"
            "#define D16(p) D4(p##0) D4(p##1) D4(p##2) D4(p##3)\n"
            "#define D64(p) D16(p##0) D16(p##1) D16(p##2) D16(p##3)\n"
            "#define D256(p) D64(p##0) D64(p##1) D64(p##2) D64(p##3)\n"
            "D256(a) D256(b) D64(c)\n"
            "char pd = 1; extern int td __attribute__((aligned(64))); int td = 11;\n"
            "char pb; extern int tb __attribute__((aligned(64))); int tb;\n"
            "_Thread_local char ptd = 1; extern _Thread_local int ttd __attribute__((aligned(64))); _Thread_local int ttd = 22;\n"
            "_Thread_local char ptb; extern _Thread_local int ttb __attribute__((aligned(64))); _Thread_local int ttb;\n"
            "char ld_pad = 1; int ld_late = 33; extern int ld_late __attribute__((aligned(64)));\n"
            "int main(void)\n"
            "{\n"
            "    int bad = ((uintptr_t)&td & 63u) || ((uintptr_t)&tb & 63u) ||\n"
            "              ((uintptr_t)&ttd & 63u) || ((uintptr_t)&ttb & 63u) ||\n"
            "              ((uintptr_t)&ld_late & 63u) || ((uintptr_t)&d_a0000 & 7u);\n"
            "    printf(\"%d %d %d %d\\n\", bad, td, ttd, ld_late);\n"
            "    return bad ? 1 : 0;\n"
            "}\n";
        ok = wf_write_text(src, many_align_prog);
        for (uint32_t drv = 0u; drv < 2u && ok; drv += 1u)
        {
            char* cc_wf[] = { (char*)(drv == 0u ? cfg->wf_cc_bin : cfg->wf_opt_cc_bin), "-std=gnu17",
                              drv == 0u ? "-O0" : "-O2", "-c", src, "-o", obj, NULL };
            char* ld[] = { obj, "-o", exe, NULL };
            (void)unlink(obj);
            ok = wf_run_proc(cc_wf, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 &&
                 wf_align_check_obj(cfg, obj, log);
            const WfAlignElfInfo info = ok ? wf_align_elf_inspect(obj) : (WfAlignElfInfo){ 0 };
            ok = ok && info.ok && info.data_align == 64u && info.bss_align == 64u &&
                 info.tdata_align == 64u && info.tbss_align == 64u &&
                 wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) &&
                 wf_opt_run_to(exe, cfg->tmp_dir, out) == 0;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: #6595 >512 _Alignas(8) + aligned(64) (%s): da=%llu ba=%llu tda=%llu tba=%llu\n",
                        drv == 0u ? "buster-cc" : "buster-opt -O2", (unsigned long long)info.data_align,
                        (unsigned long long)info.bss_align, (unsigned long long)info.tdata_align,
                        (unsigned long long)info.tbss_align);
                wf_print_file_tail(log, 2048u);
            }
        }
    }

    if (ok)
    {
        printf("  [self] global and TLS natural/ABI/late alignment (16,385 TLS bytes, 96 KiB pthread stack, mixed shapes, 32 random units; #6595) PASS\n");
    }
    return ok;
}

typedef struct WfGateDivides WfGateDivides;
struct WfGateDivides
{
    const char* name;
    const char* divides;
};

// Compiles samples/compiler/opt/exec/NAME.c with buster-opt and its caller with clang, runs them, and compares the divide instructions of
// each function with CASES. A function that isn't there may have none. GNU objdump's suffixes distinguish 32- and 64-bit divides even when the
// divisor is in an extended register.
static bool wf_opt_divides(const WfGateCfg* cfg, const char* name, const char* issue, const WfGateDivides* cases, uint32_t count)
{
    char found[32][32] = { 0 };
    char src[PATH_MAX], obj[PATH_MAX], exe[PATH_MAX], log[PATH_MAX], dis[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/%s.c", cfg->repo, name);
    snprintf(obj, sizeof(obj), "%s/%s.o", cfg->tmp_dir, name);
    snprintf(exe, sizeof(exe), "%s/%s", cfg->tmp_dir, name);
    snprintf(log, sizeof(log), "%s/%s.log", cfg->tmp_dir, name);
    snprintf(dis, sizeof(dis), "%s/%s.dis", cfg->tmp_dir, name);
    char* cc[] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-strict", "--opt-verify", "-c", src, "-o", obj, NULL };
    char* dump[] = { "objdump", "-d", "-Msuffix", "--no-show-raw-insn", obj, NULL };
    char* caller[] = { (char*)cfg->clang_bin, "-O2", "-no-pie", "-DCALLER", src, obj, "-o", exe, NULL };
    bool ok = count <= sizeof(found) / sizeof(found[0]) && wf_run_proc(cc, cfg->tmp_dir, NULL, log, log, NULL, 0, 30) == 0 &&
              wf_run_proc(dump, cfg->tmp_dir, NULL, dis, log, NULL, 0u, 30u) == 0 &&
              wf_run_proc(caller, cfg->tmp_dir, NULL, log, log, NULL, 0u, 30u) == 0 && wf_opt_run_to(exe, cfg->tmp_dir, log) == 0;
    FILE* const file = ok ? fopen(dis, "r") : NULL;
    uint32_t at = count;
    char line[512], word[64], where[64] = "";
    while (file != NULL && ok && fgets(line, sizeof(line), file) != NULL)
    {
        if (sscanf(line, "%*x <%63[^>]>", word) == 1)
        {
            snprintf(where, sizeof(where), "%s", word);
            at = 0u;
            while (at < count && strcmp(word, cases[at].name) != 0)
            {
                at += 1u;
            }
        }
        else if (sscanf(line, "%*x: %63s", word) == 1 && (strncmp(word, "idiv", 4) == 0 || strncmp(word, "div", 3) == 0))
        {
            if (at < count)
            {
                const size_t n = strlen(found[at]);
                snprintf(found[at] + n, sizeof(found[at]) - n, "%s%s", n == 0 ? "" : " ", word);
            }
            else
            {
                fprintf(stderr, "[self] FAIL: %s.c %s has '%s' (%s)\n", name, where, word, issue);
                ok = false;
            }
        }
    }
    ok = file != NULL && fclose(file) == 0 && ok;
    if (!ok)
    {
        fprintf(stderr, "[self] FAIL: %s.c with buster-opt -O2 and a clang caller (%s)\n", name, issue);
        wf_print_file_tail(log, 2048u);
    }
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        ok = strcmp(found[i], cases[i].divides) == 0;
        if (!ok)
        {
            fprintf(stderr, "[self] FAIL: %s.c %s expected '%s', found '%s' (%s)\n", name, cases[i].name, cases[i].divides, found[i], issue);
        }
    }
    return ok;
}

// What a line `// CODE name what<=n ...` of a sample counts in the function NAME, by objdump's text:
//   loads     what reads memory outside of the frame
//   inside    those of them that stand between a jump back and its target
//   jumps     all jumps, and branches those that may go on behind them
//   moves     between two registers, but for the frame's
// and cmov, lea, imul and bswap by those names.
enum
{
    WF_GATE_LOADS,
    WF_GATE_INSIDE,
    WF_GATE_JUMPS,
    WF_GATE_BRANCHES,
    WF_GATE_MOVES,
    WF_GATE_CMOV,
    WF_GATE_LEA,
    WF_GATE_IMUL,
    WF_GATE_BSWAP,
    WF_GATE_COUNTS,
};
static const char* const wf_gate_counts[WF_GATE_COUNTS] = { "loads", "inside", "jumps", "branches", "moves", "cmov", "lea", "imul", "bswap" };

#define BUSTER_WF_GATE_CODE 1024 // instructions of a function

// Counts the instructions of the function NAME in objdump's output DIS. False if it isn't there or too long.
static bool wf_opt_code_counts(const char* dis, const char* name, uint32_t* counts)
{
    uint64_t loads[BUSTER_WF_GATE_CODE];
    uint64_t from[BUSTER_WF_GATE_CODE];
    uint64_t to[BUSTER_WF_GATE_CODE];
    uint32_t jump_count = 0;
    uint32_t load_count = 0;
    bool in = false;
    bool ok = false;
    bool fits = true;
    char line[512];
    FILE* const file = fopen(dis, "r");
    memset(counts, 0, WF_GATE_COUNTS * sizeof(*counts));
    while (file != NULL && fits && fgets(line, sizeof(line), file) != NULL)
    {
        char word[128];
        char operands[256] = "";
        unsigned long at = 0;
        if (sscanf(line, "%*x <%127[^>]>:", word) == 1 && line[0] != ' ')
        {
            in = strcmp(word, name) == 0;
            ok = ok || in;
        }
        else if (in && sscanf(line, " %lx: %127s %255[^\n#]", &at, word, operands) >= 2)
        {
            const char* const memory = strchr(operands, '(');
            const char* const last = strrchr(operands, ')');
            const bool frame = memory != NULL && (strncmp(memory, "(%rbp", 5) == 0 || strncmp(memory, "(%rsp", 5) == 0);
            const bool store = last != NULL && strchr(last, ',') == NULL && strncmp(word, "mov", 3) == 0;
            const bool lea = strncmp(word, "lea", 3) == 0 && strcmp(word, "leave") != 0;
            const bool load = memory != NULL && !frame && !store && !lea && strncmp(word, "nop", 3) != 0;
            const bool jump = word[0] == 'j';
            fits = jump_count < BUSTER_WF_GATE_CODE && load_count < BUSTER_WF_GATE_CODE;
            if (load && fits)
            {
                loads[load_count] = at;
                load_count += 1;
            }
            if (jump && fits)
            {
                from[jump_count] = at;
                to[jump_count] = strtoul(operands, NULL, 16);
                jump_count += 1;
            }
            counts[WF_GATE_LOADS] += load ? 1 : 0;
            counts[WF_GATE_JUMPS] += jump ? 1 : 0;
            counts[WF_GATE_BRANCHES] += jump && strncmp(word, "jmp", 3) != 0 ? 1 : 0;
            counts[WF_GATE_MOVES] += strncmp(word, "mov", 3) == 0 && memory == NULL && operands[0] == '%' && strncmp(operands, "%rsp,%rbp", 9) != 0 ? 1 : 0;
            counts[WF_GATE_CMOV] += strncmp(word, "cmov", 4) == 0 ? 1 : 0;
            counts[WF_GATE_LEA] += lea ? 1 : 0;
            counts[WF_GATE_IMUL] += strncmp(word, "imul", 4) == 0 ? 1 : 0;
            counts[WF_GATE_BSWAP] += strncmp(word, "bswap", 5) == 0 || (strcmp(word, "rex") == 0 && strncmp(operands, "bswap", 5) == 0) ? 1 : 0;
        }
    }
    for (uint32_t i = 0; i < load_count; i += 1)
    {
        bool inside = false;
        for (uint32_t j = 0; j < jump_count; j += 1)
        {
            inside = inside || (to[j] <= loads[i] && loads[i] < from[j]);
        }
        counts[WF_GATE_INSIDE] += inside ? 1 : 0;
    }
    ok = ok && fits && file != NULL;
    if (file != NULL)
    {
        (void)fclose(file);
    }
    return ok;
}

// Checks the functions of the sample SRC, whose code is DIS, against its lines with CODE. CHECKED gets how many numbers there were.
static bool wf_opt_code(const char* src, const char* dis, uint32_t* checked)
{
    bool ok = true;
    char line[512];
    FILE* const file = fopen(src, "r");
    *checked = 0;
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        char name[64];
        int place = 0;
        uint32_t counts[WF_GATE_COUNTS];
        if (sscanf(line, "// CODE %63s%n", name, &place) == 1)
        {
            bool good = wf_opt_code_counts(dis, name, counts);
            char what[32];
            char how[4];
            unsigned number = 0;
            int more = 0;
            uint32_t asked = 0;
            for (const char* at = line + place; good && sscanf(at, " %31[a-z]%3[<>=]%u%n", what, how, &number, &more) == 3; at += more)
            {
                uint32_t k = 0;
                while (k < WF_GATE_COUNTS && strcmp(what, wf_gate_counts[k]) != 0)
                {
                    k += 1;
                }
                good = k < WF_GATE_COUNTS && (strcmp(how, "==") == 0 ? counts[k] == number : strcmp(how, "<=") == 0 ? counts[k] <= number : strcmp(how, ">=") == 0 && counts[k] >= number);
                asked += 1;
                if (!good)
                {
                    fprintf(stderr, "[self] FAIL: %s: %s should have %s%s%u and has %u\n", src, name, what, how, number, k < WF_GATE_COUNTS ? counts[k] : 0);
                }
            }
            *checked += asked;
            if (asked == 0)
            {
                fprintf(stderr, "[self] FAIL: %s: %s isn't in the object, or its line says nothing\n", src, name);
            }
            ok = ok && good && asked != 0;
        }
    }
    ok = ok && file != NULL && *checked != 0;
    if (file != NULL)
    {
        (void)fclose(file);
    }
    return ok;
}

// The samples of the passes in front of B2, whose functions are there twice (samples/compiler/opt/exec/pairs.h): buster-opt's do what clang's do, for three builds, and
// -O2's look as the sample says.
static bool wf_opt_pairs(const WfGateCfg* cfg)
{
    static const char* const names[] = { "reuse", "choose", "turns", "lea" };
    static const char* const levels[][2] = { { "-O2", "-g0" }, { "-O1", "-g0" }, { "-O2", "-march=x86-64-v3" } };
    bool all = true;
    uint32_t checked = 0;
    for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        for (uint32_t k = 0; k < sizeof(levels) / sizeof(levels[0]); k += 1)
        {
            char src[PATH_MAX], obj[PATH_MAX], exe[PATH_MAX], log[PATH_MAX], dis[PATH_MAX];
            snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/%s.c", cfg->repo, names[i]);
            snprintf(obj, sizeof(obj), "%s/pairs_%s.%u.o", cfg->tmp_dir, names[i], k);
            snprintf(exe, sizeof(exe), "%s/pairs_%s.%u", cfg->tmp_dir, names[i], k);
            snprintf(log, sizeof(log), "%s/pairs_%s.%u.log", cfg->tmp_dir, names[i], k);
            snprintf(dis, sizeof(dis), "%s/pairs_%s.%u.dis", cfg->tmp_dir, names[i], k);
            char* cc[] = { (char*)cfg->wf_opt_cc_bin, (char*)levels[k][0], (char*)levels[k][1], "--opt-strict", "--opt-verify", "-c", src, "-o", obj, NULL };
            char* dump[] = { "objdump", "-d", "--no-show-raw-insn", obj, NULL };
            char* caller[] = { (char*)cfg->clang_bin, "-O2", "-no-pie", "-DCALLER", src, obj, "-o", exe, NULL };
            bool ok = wf_run_proc(cc, cfg->tmp_dir, NULL, log, log, NULL, 0, 30) == 0 && wf_run_proc(dump, cfg->tmp_dir, NULL, dis, log, NULL, 0, 30) == 0 &&
                      wf_run_proc(caller, cfg->tmp_dir, NULL, log, log, NULL, 0, 30) == 0 && wf_opt_run_to(exe, cfg->tmp_dir, log) == 0;
            if (!ok)
            {
                fprintf(stderr, "[self] FAIL: %s.c with buster-opt %s %s and a clang caller (#7020, #7029, #7030, #7032, #7063, #6076)\n", names[i], levels[k][0], levels[k][1]);
                wf_print_file_tail(log, 2048);
            }
            uint32_t count = 0;
            ok = ok && (k != 0 || wf_opt_code(src, dis, &count));
            checked += count;
            all = all && ok;
        }
    }
    if (all)
    {
        printf("  [self] values that are there already, conditional moves, loops and lea (#7020, #7029, #7030, #7032, #7063, #6076): 4 samples at 3 levels as clang's, and %u numbers about their code PASS\n", checked);
    }
    return all;
}

static bool wf_opt_divmod(const WfGateCfg* cfg)
{
    static const WfGateDivides cases[] = {
        { "s32_qr", "idivl" },
        { "s32_rq", "idivl" },
        { "u32_qr", "divl" },
        { "u32_rq", "divl" },
        { "s64_qr", "idivq" },
        { "s64_rq", "idivq" },
        { "u64_qr", "divq" },
        { "u64_rq", "divq" },
        { "sum", "idivl" },
        { "digits", "divl" },
        { "interleaved", "idivq idivq" },
        { "changed", "idivl idivl" },
        { "reloaded", "idivl idivl" },
        { "saved", "idivl" },
        { "new_dividend", "idivl idivl" },
        { "mixed", "idivl divl" },
        { "separate", "idivl idivl" },
    };
    // Divisors that nobody knows (#7153), and constants, of which those stay that have to trap (#7019).
    static const WfGateDivides constants[] = {
        { "minus_one", "idivl" },
        { "zero", "divl" },
    };
    const bool variable = wf_opt_divides(cfg, "divmod", "#7153", cases, sizeof(cases) / sizeof(cases[0]));
    return wf_opt_divides(cfg, "divide", "#7019", constants, sizeof(constants) / sizeof(constants[0])) && variable;
}

static bool wf_gate_self_opt_exec(const WfGateCfg* cfg)
{
    const bool verifies = wf_opt_verifies(cfg);
    const bool records = wf_opt_records(cfg);
    const bool room = wf_opt_room(cfg);
    const bool diff = wf_opt_diff_self_test(cfg);
    const bool refusals = wf_opt_refusals(cfg);
    const bool late = wf_opt_late_refusals(cfg);
    const bool inline_only = wf_opt_inline_only(cfg);
    const bool inline_sizes = wf_opt_inline_sizes(cfg);
    const bool inline_small = wf_opt_inline_small(cfg);
    const bool struct_copies =
        wf_opt_struct_copies(cfg) && wf_opt_jump_lists(cfg) && wf_opt_demand_parity(cfg) && wf_opt_named_sections(cfg);
    const bool periodic = wf_opt_periodic(cfg);
    const bool tail = wf_opt_tail(cfg);
    const bool zero_init_bss = wf_opt_zero_init_bss(cfg);
    const bool global_align = wf_opt_global_align(cfg);
    const bool arena_reuse = wf_opt_arena_reuse(cfg, cfg->wf_opt_cc_bin, "self", NULL, 0u, true);
    const bool promote = wf_opt_promote_gate(cfg);
    const bool isa = wf_opt_isa_control(cfg);
    const bool unseen = wf_opt_unseen(cfg) && wf_opt_atomic16_calls(cfg) && wf_opt_atomic_vol_args(cfg) && wf_opt_atomic_align_and_vol(cfg) && wf_opt_sync16(cfg) && wf_opt_c11_atomic_vol_and_align(cfg);
    const bool dead_locals = wf_opt_dead_locals(cfg);
    const bool divmod = wf_opt_divmod(cfg) && wf_opt_pairs(cfg);
    const bool atomic = wf_opt_atomic(cfg) && wf_opt_atomic_char(cfg);
    const bool thread_pointer = wf_opt_thread_pointer(cfg);
    const bool abi = wf_opt_abi(cfg);
    const bool frame_rank = wf_opt_frame_rank(cfg);
    const bool wide_abi = wf_opt_wide_abi(cfg);
    const bool old_style = wf_opt_old_style(cfg);
    const bool wide_local = wf_opt_wide_local(cfg);
    const bool weak_objects = wf_opt_thread_local(cfg, true) && wf_opt_weak_units(cfg);
    const bool thread_local_objects = wf_opt_thread_local(cfg, false) && weak_objects;
    const bool sema = wf_opt_shared_memory(cfg, "self", cfg->wf_cc_bin, cfg->wf_opt_cc_bin, NULL, 0u) && wf_opt_sema(cfg);
    const bool outside = wf_opt_suite(cfg, "outside", "addresses of functions and weak symbols from outside (#6106) from buster-opt -O2 against clang's");
    const bool linkage = wf_opt_suite(cfg, "attributes", "weak and hidden names (#5572, #6423: with a label and in a body, too) from buster-opt -O2 against clang's symbols") && outside;
    const bool pragmas = wf_opt_suite(cfg, "pragma", "pragma fixtures (#5303, #6124: weak and visibility, inside functions too) from buster-opt -O2 against clang's symbols") && linkage;
    const bool values = wf_opt_values(cfg);
    return verifies && records && room && diff && refusals && late && inline_only && inline_sizes && inline_small && struct_copies && periodic && tail && zero_init_bss && global_align && arena_reuse && promote && isa && unseen && dead_locals && divmod && atomic && thread_pointer && abi && frame_rank && wide_abi && old_style && wide_local && thread_local_objects && sema && pragmas && values;
}

// ---------------------------------------------------------------------------
// 5. The other gates' programs, with nothing left to -O0's lowering
// ---------------------------------------------------------------------------

// The levels whose programs these gates run, -O2 first. -O1 has no strict aliasing and so code of its own; -O3's is -O2's today,
// and a program whose objects are another level's byte for byte isn't run again.
#define BUSTER_WF_OPT_LEVELS 3u
static char* const wf_opt_levels[BUSTER_WF_OPT_LEVELS] = { "-O2", "-O1", "-O3" };

static bool wf_opt_ctest_item(const WfOptPool* pool, uint32_t item)
{
    const char* const file = pool->names[item];
    const char* const slash = strrchr(file, '/');
    char base[PATH_MAX + 64], obj[BUSTER_WF_OPT_LEVELS][PATH_MAX + 80], exe[PATH_MAX + 80], out[PATH_MAX + 80], log[PATH_MAX + 80], expected[PATH_MAX + 16];
    snprintf(base, sizeof(base), "%s/%.32s", pool->dir, slash != NULL ? slash + 1 : file);
    snprintf(exe, sizeof(exe), "%s.exe", base);
    snprintf(out, sizeof(out), "%s.out", base);
    snprintf(log, sizeof(log), "%s.log", base);
    snprintf(expected, sizeof(expected), "%s.expected", file);
    const char* failed = NULL;
    const char* level = "";
    for (uint32_t l = 0u; l < BUSTER_WF_OPT_LEVELS && failed == NULL; l += 1u)
    {
        level = wf_opt_levels[l];
        snprintf(obj[l], sizeof(obj[l]), "%s%s.o", base, level);
        char* cc[] = { (char*)pool->cfg->wf_opt_cc_bin, "-w", (char*)level, "--opt-strict", "--opt-verify", "-c", (char*)file, "-o", obj[l], NULL };
        char* ld[] = { obj[l], "-lm", "-o", exe, NULL };
        if (wf_run_proc(cc, pool->dir, NULL, log, log, NULL, 0u, 30u) != 0)
        {
            failed = "doesn't compile";
        }
        else if (l != 0u && wf_files_equal(obj[0], obj[l]))
        {
            // -O2's program again.
        }
        else if (!wf_link(pool->cfg, ld, false, pool->dir, log, 30u))
        {
            failed = "doesn't link";
        }
        else if (wf_opt_run_to(exe, pool->dir, out) != 0 || !wf_files_equal(out, expected))
        {
            failed = "doesn't print what is expected";
        }
    }
    if (failed != NULL)
    {
        fprintf(stderr, "[ctest] FAIL: %s with buster-opt %s --opt-strict --opt-verify %s\n", file, level, failed);
        wf_print_file_tail(log, 1024u);
    }
    return failed == NULL;
}

// c-testsuite's COUNT programs of FILES.
static bool wf_opt_ctest(const WfGateCfg* cfg, char* const* files, uint32_t count)
{
    WfOptPool pool;
    bool ok = wf_opt_pool_open(&pool, cfg, "ct_opt") && count <= BUSTER_WF_OPT_ITEMS;
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        pool.names[i] = files[i];
    }
    pool.count = ok ? count : 0u;
    ok = ok && wf_opt_pool_run(&pool, wf_opt_ctest_item);
    if (ok)
    {
        printf("  [ctest] %u/%u PASS with buster-opt -O1, -O2 and -O3, --opt-strict --opt-verify (#5829: no function takes -O0's code)\n", count, count);
    }
    wf_opt_pool_close(&pool);
    return ok;
}

// SQLite and its shell with FLAGS, run on SQL against REFERENCE, which clang's build printed.
static bool wf_opt_sqlite(const WfGateCfg* cfg, const char* tag, char* const* flags, uint32_t flag_count, const char* sql, const char* reference)
{
    static const char* const units[2] = { "sqlite3", "shell" };
    char src[2][PATH_MAX], obj[BUSTER_WF_OPT_LEVELS][2][PATH_MAX], exe[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(exe, sizeof(exe), "%s/sqlite_%s_opt", cfg->tmp_dir, tag);
    snprintf(out, sizeof(out), "%s/sqlite_%s_opt.out", cfg->tmp_dir, tag);
    snprintf(log, sizeof(log), "%s/sqlite_%s_opt.log", cfg->tmp_dir, tag);
    uint64_t checked = 0u;
    bool ok = true;
    for (uint32_t l = 0u; l < BUSTER_WF_OPT_LEVELS && ok; l += 1u)
    {
        for (uint32_t u = 0u; u < 2u && ok; u += 1u)
        {
            snprintf(src[u], sizeof(src[u]), "%s/sqlite/%s.c", cfg->corpus, units[u]);
            snprintf(obj[l][u], sizeof(obj[l][u]), "%s/%s_%s_opt%s.o", cfg->tmp_dir, units[u], tag, wf_opt_levels[l]);
            char* av[40] = { (char*)cfg->wf_opt_cc_bin, wf_opt_levels[l], "--opt-strict", "--opt-verify", "-w", "-c", src[u], "-o", obj[l][u] };
            for (uint32_t i = 0u; i < flag_count; i += 1u)
            {
                av[9u + i] = flags[i];
            }
            ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) == 0;
        }
        if (ok && (l == 0u || !wf_files_equal(obj[0][0], obj[l][0]) || !wf_files_equal(obj[0][1], obj[l][1])))
        {
            char* ld[] = { obj[l][0], obj[l][1], "-lm", "-ldl", "-lpthread", "-o", exe, NULL };
            char* run[] = { exe, ":memory:", NULL };
            ok = wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) && wf_run_proc(run, cfg->tmp_dir, sql, out, log, NULL, 0u, 60u) == 0 &&
                 wf_files_equal(out, reference);
        }
        if (!ok)
        {
            fprintf(stderr, "[sqlite] FAIL: buster-opt %s --opt-strict --opt-verify (%s) doesn't build a shell that prints what clang's does:\n", wf_opt_levels[l], tag);
            wf_print_file_tail(log, 2048u);
        }
        ok = ok && wf_opt_is_baseline("sqlite", obj[l][0], 0u, NULL, "", &checked) && wf_opt_is_baseline("sqlite", obj[l][1], 0u, NULL, "", &checked);
    }
    if (ok)
    {
        printf("  [sqlite] %s: sqlite3.c and shell.c from buster-opt -O1, -O2 and -O3, --opt-strict --opt-verify, print what clang's do, in %" PRIu64
               " instructions of baseline x86-64 (#5829)\n", tag, checked);
    }
    return ok;
}

// Lua's COUNT units of FILES, with the five scripts, against what clang's build printed (lua_SCRIPT_c0.out).
static bool wf_opt_lua(const WfGateCfg* cfg, char* const* files, uint32_t count, const char* const* scripts)
{
    char dir[PATH_MAX], exe[PATH_MAX], log[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/lua_opt", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/lua_opt_exe", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/lua_opt.log", cfg->tmp_dir);
    static char obj[BUSTER_WF_OPT_LEVELS][128][PATH_MAX + 64];
    const char* level = "";
    bool ok = wf_mkdir_p(dir) && count <= 128u;
    for (uint32_t l = 0u; l < BUSTER_WF_OPT_LEVELS && ok; l += 1u)
    {
        char* ld[160];
        uint32_t k = 0u;
        bool same = l != 0u;
        level = wf_opt_levels[l];
        for (uint32_t i = 0u; i < count && ok; i += 1u)
        {
            const char* const slash = strrchr(files[i], '/');
            snprintf(obj[l][i], sizeof(obj[l][i]), "%s/%.48s%s.o", dir, slash != NULL ? slash + 1 : files[i], level);
            char* av[] = {
                (char*)cfg->wf_opt_cc_bin, (char*)level, "--opt-strict", "--opt-verify", "-w", "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX", "-c", files[i],
                "-o", obj[l][i], NULL,
            };
            ok = wf_run_proc(av, dir, NULL, log, log, NULL, 0u, 30u) == 0;
            same = same && ok && wf_files_equal(obj[0][i], obj[l][i]);
            ld[k++] = obj[l][i];
        }
        ld[k++] = "-lm";
        ld[k++] = "-ldl";
        ld[k++] = "-o";
        ld[k++] = exe;
        ld[k] = NULL;
        ok = ok && (same || wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u));
        for (uint32_t s = 0u; s < 5u && ok && !same; s += 1u)
        {
            char script[PATH_MAX], reference[PATH_MAX], out[PATH_MAX];
            snprintf(script, sizeof(script), "%s/%s.lua", cfg->lua_scripts, scripts[s]);
            snprintf(reference, sizeof(reference), "%s/lua_%s_c0.out", cfg->tmp_dir, scripts[s]);
            snprintf(out, sizeof(out), "%s/lua_%s_opt.out", cfg->tmp_dir, scripts[s]);
            char* run[] = { exe, script, NULL };
            ok = wf_run_proc(run, cfg->tmp_dir, "/dev/null", out, log, NULL, 0u, 30u) == 0 && wf_files_equal(reference, out);
        }
    }
    if (ok)
    {
        printf("  [lua] %uu from buster-opt -O1, -O2 and -O3, --opt-strict --opt-verify: the five scripts print what clang's build does (#5829)\n", count);
    }
    else
    {
        fprintf(stderr, "[lua] FAIL: buster-opt %s --opt-strict --opt-verify:\n", level);
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// lnk.c after clang's preprocessor has no function either that takes -O0's code (#6396). It has more than the file itself, which includes its .c
// files, so that functions that nothing calls are left out. RAD and glibc ask which compiler it is, and buster-opt isn't clang.
static bool wf_opt_rad_preprocessed(const WfGateCfg* cfg)
{
    char text[PATH_MAX], obj[PATH_MAX], log[PATH_MAX];
    snprintf(text, sizeof(text), "%s/rad_lnk_text.c", cfg->tmp_dir);
    snprintf(obj, sizeof(obj), "%s/rad_lnk_text.o", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/rad_lnk_text.log", cfg->tmp_dir);
    char* before[64] = { (char*)cfg->clang_bin, "-E", "-P", "-w", "-O2", "-mcx16", "-U__clang__", "-U__clang_major__", "-U__clang_minor__", "-D__alignof=__alignof__" };
    char* av[] = { (char*)cfg->wf_opt_cc_bin, "-c", "-w", "-O2", "-mcx16", "--opt-strict", text, "-o", obj, NULL };
    (void)wf_rad_args(cfg, before, 10u, "../src/linker/lnk.c", text);
    const bool ok = wf_run_proc(before, cfg->rad_build, NULL, log, log, NULL, 0u, 60u) == 0 && wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    if (ok)
    {
        printf("  [rad] lnk.c, preprocessed by clang first: no function takes -O0's code (#6396) PASS\n");
    }
    else
    {
        fprintf(stderr, "[rad] FAIL: buster-opt -O2 --opt-strict on lnk.c, preprocessed by clang first:\n");
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

// RAD's metagen, radbin, radlink and raddbg from the optimizing driver, on the official tests 1 to 8, against the files that
// clang's builds left in the gate's directory. It takes no -g. No function takes -O0's code.
static bool wf_opt_rad(const WfGateCfg* cfg, const char* const* units, const char* const* names, char* const* win_objects)
{
    char exe[5][PATH_MAX], obj[PATH_MAX], log[PATH_MAX], report[PATH_MAX], b3[4][PATH_MAX], run_dir[PATH_MAX], win_dir[PATH_MAX];
    static const char* const b3_names[4] = { "sse2", "sse41", "avx2", "avx512" };
    snprintf(log, sizeof(log), "%s/rad_opt.log", cfg->tmp_dir);
    snprintf(run_dir, sizeof(run_dir), "%s/rad_run", cfg->tmp_dir);
    snprintf(win_dir, sizeof(win_dir), "%s/win_run", cfg->tmp_dir);
    bool ok = true;
    const char* step = "";
    for (uint32_t b = 0u; b < 4u; b += 1u)
    {
        snprintf(b3[b], sizeof(b3[b]), "%s/b3_%s.o", cfg->tmp_dir, b3_names[b]);
    }
    for (uint32_t u = 0u; u < 5u && ok; u += 1u)
    {
        char rel[256];
        step = names[u];
        snprintf(rel, sizeof(rel), "../src/%s.c", units[u]);
        snprintf(obj, sizeof(obj), "%s/rad_%s_opt.o", cfg->tmp_dir, names[u]);
        snprintf(exe[u], sizeof(exe[u]), "%s/rad_%s_opt", cfg->tmp_dir, names[u]);
        snprintf(report, sizeof(report), "%s/rad_%s_opt.report", cfg->tmp_dir, names[u]);
        char* av[64] = { (char*)cfg->wf_opt_cc_bin, "-c", "-w", "-O2", "--opt-verify", "--opt-strict", "-mcx16" };
        (void)wf_rad_args(cfg, av, 7u, rel, obj);
        char* ld[32] = {
            "-Wl,--start-group", obj, b3[0], b3[1], b3[2], b3[3], "-latomic", "-Wl,--end-group", "-lpthread", "-lm", "-lrt", "-ldl", "-o", exe[u],
        };
        static const char* const window[7] = { "-lX11", "-lXext", "-lXfixes", "-lXrandr", "-lGL", "-lEGL", "-lfreetype" };
        for (uint32_t i = 0u; i < 7u && u == 4u; i += 1u)
        {
            ld[14u + i] = (char*)window[i];
        }
        ok = wf_run_proc(av, cfg->rad_build, NULL, report, report, NULL, 0u, 240u) == 0;
        if (!ok)
        {
            (void)wf_copy_file(report, log);
        }
        ok = ok && wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u);
    }
    char home[PATH_MAX + 16];
    snprintf(home, sizeof(home), "HOME=%s", run_dir);
    const char* env[1] = { home };
    if (ok)
    {
        char cmd[PATH_MAX * 6];
        step = "T1 metagen";
        snprintf(cmd, sizeof(cmd),
                 "rm -rf '%s/mg_opt' && mkdir -p '%s/mg_opt/build' && cp -a '%s/src' '%s/mg_opt/src' && find '%s/mg_opt/src' -type d -name generated -exec rm -r {} + && "
                 "cp '%s' '%s/mg_opt/build/metagen' && (cd '%s/mg_opt/build' && ./metagen > /dev/null 2>&1) && diff -rq '%s/mg_c0/src' '%s/mg_opt/src'",
                 cfg->tmp_dir, cfg->tmp_dir, cfg->rad_tree, cfg->tmp_dir, cfg->tmp_dir, exe[0], cfg->tmp_dir, cfg->tmp_dir, cfg->tmp_dir, cfg->tmp_dir);
        char* sh[] = { "bash", "-c", cmd, NULL };
        ok = wf_run_proc(sh, cfg->tmp_dir, "/dev/null", log, log, env, 1u, 60u) == 0;
    }
    static const struct
    {
        const char* name;
        uint32_t prog;
        uint32_t input;
        const char* a1;
        const char* a2;
    } tests[5] = {
        { "T2 radbin --rdi radbin", 2u, 2u, "--rdi", NULL },
        { "T3 radbin --rdi server", 2u, 1u, "--rdi", NULL },
        { "T4 radbin --rdi raddbg", 2u, 4u, "--rdi", NULL },
        { "T5 radbin --breakpad server", 2u, 1u, "--breakpad", NULL },
        { "T6 raddbg --bin --rdi server", 4u, 1u, "--bin", "--rdi" },
    };
    for (uint32_t t = 0u; t < 5u && ok; t += 1u)
    {
        char out[PATH_MAX], out_arg[PATH_MAX + 16], input[PATH_MAX], reference[PATH_MAX];
        step = tests[t].name;
        snprintf(out, sizeof(out), "%s/opt_out_%u.bin", run_dir, t + 2u);
        snprintf(out_arg, sizeof(out_arg), "--out:%s", out);
        snprintf(input, sizeof(input), "%s/rad_%s_c0", cfg->tmp_dir, names[tests[t].input]);
        snprintf(reference, sizeof(reference), "%s/rad_t%u_c0.bin", cfg->tmp_dir, t + 2u);
        char* av[8] = { exe[tests[t].prog], (char*)tests[t].a1 };
        uint32_t k = 2u;
        if (tests[t].a2 != NULL)
        {
            av[k++] = (char*)tests[t].a2;
        }
        av[k++] = input;
        av[k++] = out_arg;
        av[k++] = "--thread_count:1";
        ok = wf_run_proc(av, run_dir, "/dev/null", log, log, env, 1u, 60u) == 0 && wf_files_equal(out, reference);
    }
    if (ok)
    {
        char pe[PATH_MAX], rdi[PATH_MAX], pdb[PATH_MAX], converted[PATH_MAX], want[4][PATH_MAX];
        static const char* const wants[4] = { "win_c0.exe", "win_c0.rdi", "win_c0.pdb", "t8_c0.rdi" };
        step = "T7 radlink, T8 radbin --rdi PDB";
        snprintf(pe, sizeof(pe), "%s/windows.exe", win_dir);
        snprintf(rdi, sizeof(rdi), "%s/windows.rdi", win_dir);
        snprintf(pdb, sizeof(pdb), "%s/windows.pdb", win_dir);
        snprintf(converted, sizeof(converted), "%s/pdb.rdi", win_dir);
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            snprintf(want[i], sizeof(want[i]), "%s/%s", cfg->tmp_dir, wants[i]);
        }
        (void)unlink(pe);
        (void)unlink(rdi);
        (void)unlink(pdb);
        (void)unlink(converted);
        char* link[] = {
            exe[3], "/BREPRO", "/NODEFAULTLIB", "/ENTRY:mainCRTStartup", "/SUBSYSTEM:CONSOLE", "/DEBUG:FULL", "/RAD_DEBUG", "/RAD_WORKERS:1",
            "/OUT:windows.exe", win_objects[0], win_objects[1], win_objects[2], win_objects[3], win_objects[4], win_objects[5], win_objects[6], NULL,
        };
        char* convert[] = { exe[2], "--rdi", want[2], "--out:pdb.rdi", "--thread_count:1", NULL };
        ok = wf_run_proc(link, win_dir, "/dev/null", log, log, env, 1u, 60u) == 0 && wf_files_equal(pe, want[0]) && wf_files_equal(rdi, want[1]) &&
             wf_run_proc(convert, win_dir, "/dev/null", log, log, env, 1u, 60u) == 0 && wf_files_equal(converted, want[3]);
    }
    if (ok)
    {
        printf("  [rad] 5/5 unity builds from buster-opt -O2 + 8/8 official RAD tests PASS byte-equal (#5829; no function takes -O0's code, #5994)\n");
    }
    else
    {
        fprintf(stderr, "[rad] FAIL: buster-opt -O2: %s:\n", step);
        wf_print_file_tail(log, 2048u);
    }
    return wf_opt_rad_preprocessed(cfg) && ok;
}

// musl's units that have functions with inline assembly, complex values or a type of variable size take -O0's code for
// them: how many functions that is over the COUNT units of FILES. A change either way is a change of this number.
#define BUSTER_WF_OPT_MUSL_FALLBACKS 83u

// The musl functions that the musl gate's program calls (#5642). The host's libc has some of them too and gives the same answers,
// so each executable must define them and not import them.
static const char* const wf_musl_calls[] = {
    "strverscmp",
    "__crypt_sha256",
    "bsearch",
    "__pthread_mutex_lock",
    "__pthread_mutex_trylock",
    "__pthread_mutex_unlock",
    "pthread_spin_lock",
    "pthread_spin_trylock",
    "pthread_spin_unlock",
};

// Whether the program's object DRIVER needs those functions, and beside them only the host's.
static bool wf_musl_driver_calls(const char* driver)
{
    static const char* const host[] = { "printf", "abort", "memset", "memcpy" };
    WfFxLines names = wf_fx_view(driver, WF_FX_NAMES);
    bool ok = names.ok;
    uint32_t calls = 0u;
    for (uint32_t i = 0u; i < names.count; i += 1u)
    {
        const char* const name = names.line[i] + 4; // behind "UND " or "DEF "
        bool known = strncmp(names.line[i], "UND ", 4u) != 0;
        for (uint32_t h = 0u; h < BUSTER_WF_FX_COUNT(host); h += 1u)
        {
            known = known || strcmp(name, host[h]) == 0;
        }
        for (uint32_t c = 0u; c < BUSTER_WF_FX_COUNT(wf_musl_calls) && !known; c += 1u)
        {
            known = strcmp(name, wf_musl_calls[c]) == 0;
            calls += known ? 1u : 0u;
        }
        if (!known)
        {
            fprintf(stderr, "[musl] FAIL: the run set's program calls %s, which wf_musl_calls doesn't have\n", name);
            ok = false;
        }
    }
    if (calls != BUSTER_WF_FX_COUNT(wf_musl_calls))
    {
        fprintf(stderr, "[musl] FAIL: the run set's program calls %u of the %u functions of wf_musl_calls\n", calls, BUSTER_WF_FX_COUNT(wf_musl_calls));
        ok = false;
    }
    wf_fx_free(&names);
    return ok;
}

// Whether the executable EXE defines each of them as a function, and imports none. It imports printf, or its imports weren't read.
static bool wf_musl_defines(const char* exe)
{
    WfFxLines defined = wf_fx_view(exe, WF_FX_DEFINED);
    WfFxLines imports = wf_fx_view(exe, WF_FX_IMPORTS);
    bool ok = defined.ok && imports.ok && wf_fx_has_line(&imports, "printf");
    if (!ok)
    {
        fprintf(stderr, "[musl] FAIL: the symbols of %s can't be read, or it doesn't import printf\n", exe);
    }
    for (uint32_t c = 0u; c < BUSTER_WF_FX_COUNT(wf_musl_calls); c += 1u)
    {
        if (!wf_fx_has_line(&defined, wf_musl_calls[c]))
        {
            fprintf(stderr, "[musl] FAIL: %s doesn't define the function %s\n", exe, wf_musl_calls[c]);
            ok = false;
        }
        if (wf_fx_has_line(&imports, wf_musl_calls[c]))
        {
            fprintf(stderr, "[musl] FAIL: %s imports %s, so the host's libc answers for musl's\n", exe, wf_musl_calls[c]);
            ok = false;
        }
    }
    wf_fx_free(&imports);
    wf_fx_free(&defined);
    return ok;
}

// musl's units, checked by --opt-verify, and its run set: RUN_UNITS' objects with the gate's program DRIVER, whose clang build
// printed REFERENCE. OPTIONS are the gate's compile options.
static bool wf_opt_musl(const WfGateCfg* cfg, char* const* files, uint32_t count, char* const* options, uint32_t option_count, const char* const* run_units,
                        uint32_t run_count, char* driver, const char* reference)
{
    char dir[PATH_MAX], log[PATH_MAX], exe[PATH_MAX], out[PATH_MAX];
    static char obj[16][PATH_MAX + 64];
    char* av[2100] = { (char*)cfg->wf_opt_cc_bin, "-O2", "--opt-verify", "--opt-report" };
    char* ld[24] = { driver };
    uint32_t k = 4u;
    snprintf(dir, sizeof(dir), "%s/musl_opt", cfg->tmp_dir);
    snprintf(log, sizeof(log), "%s/musl_opt.log", cfg->tmp_dir);
    snprintf(exe, sizeof(exe), "%s/musl_opt_exe", cfg->tmp_dir);
    snprintf(out, sizeof(out), "%s/musl_opt.out", cfg->tmp_dir);
    bool ok = wf_mkdir_p(dir) && count + option_count + 8u < sizeof(av) / sizeof(av[0]) && run_count <= 16u;
    for (uint32_t i = 0u; i < option_count && ok; i += 1u)
    {
        av[k++] = options[i];
    }
    av[k++] = "-c";
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        av[k++] = files[i];
    }
    ok = ok && wf_run_proc(av, dir, NULL, log, log, NULL, 0u, 240u) == 0;
    const uint32_t fallbacks = wf_opt_reported(log);
    for (uint32_t i = 0u; i < run_count && ok; i += 1u)
    {
        snprintf(obj[i], sizeof(obj[i]), "%s/%.48s.o", dir, strrchr(run_units[i], '/') + 1);
        ld[1u + i] = obj[i];
    }
    ld[1u + run_count] = "-o";
    ld[2u + run_count] = exe;
    ok = ok && wf_link(cfg, ld, false, cfg->tmp_dir, log, 60u) && wf_musl_defines(exe) && wf_opt_run_to(exe, cfg->tmp_dir, out) == 0 && wf_files_equal(out, reference);
    if (!ok)
    {
        fprintf(stderr, "[musl] FAIL: buster-opt -O2 --opt-verify on musl's units, or its run set:\n");
        wf_print_file_tail(log, 2048u);
    }
    else if (fallbacks != BUSTER_WF_OPT_MUSL_FALLBACKS)
    {
        fprintf(stderr, "[musl] FAIL: %u functions take -O0's code, and BUSTER_WF_OPT_MUSL_FALLBACKS is %u\n", fallbacks, BUSTER_WF_OPT_MUSL_FALLBACKS);
        ok = false;
    }
    else
    {
        printf("  [musl] %u units from buster-opt -O2 --opt-verify, and the run set prints what clang's build does (#5524; %u functions take -O0's code)\n", count, fallbacks);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 6. Csmith
// ---------------------------------------------------------------------------

#define BUSTER_WF_CSMITH_SEEDS "1..160"

// Generated programs against clang (#5524): buster-cc, and buster-opt at each level with --opt-strict and --opt-verify, and
// their objects through wf_objcheck (#5837). The programs are Csmith's for fixed seeds, so a run repeats, and a failure that is known has a line in csmith_known.tsv. Csmith
// is on the PATH (Ubuntu's csmith and libcsmith-dev), and only --only csmith runs the gate.
static bool wf_gate_csmith(const WfGateCfg* cfg)
{
    char bin[PATH_MAX], known[PATH_MAX], log[PATH_MAX], dir[PATH_MAX];
    snprintf(known, sizeof(known), "%s/src/samples/compiler/opt/exec/csmith_known.tsv", cfg->repo);
    snprintf(log, sizeof(log), "%s/csmith.log", cfg->tmp_dir);
    snprintf(dir, sizeof(dir), "%s/csmith", cfg->tmp_dir);
    bool ok = wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_build_wait(cfg, 17u) && wf_opt_diff_build(cfg, bin, sizeof(bin));
    if (ok)
    {
        char* av[] = {
            bin, "csmith", "--seeds", BUSTER_WF_CSMITH_SEEDS, "--wf-cc", (char*)cfg->wf_cc_bin, "--wf-opt", (char*)cfg->wf_opt_cc_bin,
            "--objcheck", (char*)cfg->wf_objcheck_bin, "--clang", (char*)cfg->clang_bin, "--known", known, "--dir", dir, NULL,
        };
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 1500u) == 0;
        if (ok)
        {
            wf_print_file_lines(log, "csmith", "");
        }
        else
        {
            fprintf(stderr, "[csmith] FAIL:\n");
            wf_print_file_tail(log, 8192u);
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 7. Generated calls
// ---------------------------------------------------------------------------

// Every pairing of buster's drivers, clang and gcc on wf_calls' cases (#6284), after wf_calls' own checks. The cases are fixed, and what
// isn't right has a line in src/samples/compiler/calls/known.tsv. gcc is on the PATH.
static bool wf_gate_calls(const WfGateCfg* cfg)
{
    static const char* const runs[][2] = {
        { "base", "1..1500" },
        { "v3", "1..600" },
        { "v4", "1..600" },
    };
    char src[PATH_MAX], bin[PATH_MAX], known[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/tests/compiler/calls.c", cfg->repo);
    snprintf(bin, sizeof(bin), "%s/wf_calls", cfg->tmp_dir);
    snprintf(known, sizeof(known), "%s/src/samples/compiler/calls/known.tsv", cfg->repo);
    snprintf(log, sizeof(log), "%s/calls.log", cfg->tmp_dir);
    char* build[] = { (char*)cfg->clang_bin, "-O1", "-Wall", "-Wextra", "-Werror", src, "-o", bin, NULL };
    char* self_test[] = { bin, "self-test", "--clang", (char*)cfg->clang_bin, NULL };
    bool ok = wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_run_proc(build, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    ok = ok && wf_run_proc(self_test, cfg->tmp_dir, NULL, log, log, NULL, 0u, 300u) == 0;
    const bool ready = ok;
    if (!ready)
    {
        fprintf(stderr, "[calls] FAIL:\n");
        wf_print_file_tail(log, 8192u);
    }
    const bool v4_runs = __builtin_cpu_supports("x86-64-v4") != 0;
    for (uint32_t i = 0u; ready && i < sizeof(runs) / sizeof(runs[0]); i += 1u) // all, whatever one finds
    {
        if (!v4_runs && strcmp(runs[i][0], "v4") == 0)
        {
            printf("  [calls] v4 SKIPPED: this CPU has no AVX-512\n");
            continue;
        }
        char* av[] = {
            bin, "run", "--config", (char*)runs[i][0], "--cases", (char*)runs[i][1], "--cc", (char*)cfg->wf_cc_bin, "--opt", (char*)cfg->wf_opt_cc_bin, "--clang", (char*)cfg->clang_bin, "--known", known, NULL,
        };
        if (wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 900u) == 0)
        {
            wf_print_file_lines(log, "calls", "");
        }
        else
        {
            ok = false;
            fprintf(stderr, "[calls] FAIL: %s (a fix changes or removes its lines in src/samples/compiler/calls/known.tsv)\n", runs[i][0]);
            wf_print_file_tail(log, 16384u);
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 8. Generated expressions and initializers
// ---------------------------------------------------------------------------

// buster-cc, and buster-opt at -O2, against clang and gcc on wf_gen's cases (#5638), after wf_gen's own checks. The cases are fixed, so a run repeats, and a
// failure that is known has a line in src/samples/compiler/gen/known.tsv. gcc is on the PATH, and only --only gen runs the
// gate.
static bool wf_gate_gen(const WfGateCfg* cfg)
{
    static const char* const runs[][2] = {
        { "init", "1..2000" },
        { "expr", "1..6000" },
        { "wide", "1..4000" },
    };
    char src[PATH_MAX], bin[PATH_MAX], known[PATH_MAX], log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/src/tests/compiler/gen.c", cfg->repo);
    snprintf(bin, sizeof(bin), "%s/wf_gen", cfg->tmp_dir);
    snprintf(known, sizeof(known), "%s/src/samples/compiler/gen/known.tsv", cfg->repo);
    snprintf(log, sizeof(log), "%s/gen.log", cfg->tmp_dir);
    char* build[] = { (char*)cfg->clang_bin, "-O1", "-Wall", "-Wextra", "-Werror", src, "-o", bin, "-lm", NULL };
    char* self_test[] = { bin, "self-test", "--clang", (char*)cfg->clang_bin, NULL };
    bool ok = wf_build_wait(cfg, 1u) && wf_build_wait(cfg, 6u) && wf_run_proc(build, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0;
    ok = ok && wf_run_proc(self_test, cfg->tmp_dir, NULL, log, log, NULL, 0u, 300u) == 0;
    const bool ready = ok;
    if (!ready)
    {
        fprintf(stderr, "[gen] FAIL:\n");
        wf_print_file_tail(log, 8192u);
    }
    const uint32_t run_count = (uint32_t)(sizeof(runs) / sizeof(runs[0]));
    for (uint32_t k = 0u; ready && k < 2u * run_count; k += 1u) // all, whatever the first ones find
    {
        const uint32_t i = k % run_count;
        const bool optimized = k >= run_count;
        char* av[] = {
            bin, "run", "--mode", (char*)runs[i][0], "--cases", (char*)runs[i][1], "--clang", (char*)cfg->clang_bin, "--known", known, "--wf-cc",
            (char*)(optimized ? cfg->wf_opt_cc_bin : cfg->wf_cc_bin), optimized ? "--wf-arg" : NULL, "--wf-opt", "--wf-arg", "-O2", NULL,
        };
        if (wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 1500u) == 0)
        {
            wf_print_file_lines(log, "gen", "");
        }
        else
        {
            ok = false;
            fprintf(stderr, "[gen] FAIL: %s, %s (a case that is listed and right has been fixed: remove its line from src/samples/compiler/gen/known.tsv)\n", runs[i][0], optimized ? "buster-opt -O2" : "buster-cc");
            wf_print_file_tail(log, 8192u);
        }
    }
    return ok;
}
