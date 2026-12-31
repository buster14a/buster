// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Command-line options of the wavefront drivers, buster-cc (app/cc.c) and buster-wf
// (tests/compiler/driver.c), #5301/#5324.
//
// wf_cli_take reads one argument, and the operand of an option that has one. Each option is supported, ignored or
// rejected:
//  - supported: -c, -o, -I, -D, -U, -include, -iquote, -isystem, -idirafter (joined and separate), -nostdinc,
//    -pthread (_REENTRANT), -ansi and -std= (C90, 1995 amendment, C99, C11, C17/C18 and C23 ISO/GNU aliases),
//    -ffreestanding, -fhosted, -mcx16, -mno-cx16,
//    -march=x86-64/x86-64-v2/v3/v4/znver5/native (for 16-byte __sync_* and __GCC_HAVE_SYNC_COMPARE_AND_SWAP_16),
//    -x c, the depfile options -MD, -MMD, -MF, -MT, -MQ and -MP (wf_cli_write_depfile), and the batch manifest
//    @FILE, --manifest FILE, --manifest-report FILE (compiler/cli_manifest.c);
//  - scoped pedantic diagnostics (#6493): -pedantic (warn while keeping outputs) and -pedantic-errors (error and
//    remove stale outputs), currently wired only for sizeof(void) and sizeof on expressions of void type; other
//    GNU extensions are not wired yet;
//  - ignored, because this compiler's object does not depend on them: wf_cli_ignored_exact and
//    wf_cli_ignored_prefix (-O0..3/s/z/g, -g*, -W*, -mtune=, and the -f flags listed there);
//  - rejected with a diagnostic naming the option: every other one, -E, -S, -M, -m32 and -funsigned-char among them.
//    An option with an operand consumes it whether it is supported or rejected (wf_cli_operand_rejected), so the
//    operand is never taken for an input file.
// wf_cli_apply copies the options into the engine, with the include directories in gcc's search order: -iquote,
// -I, -isystem, the system directories, -idirafter (compiler/pp.c's wf_pp_init_sys_dirs_cold).
// wf_cli_write_depfile writes one make rule for a compiled unit from the engine's header table.
// compiler/cli_manifest.c parses a length-delimited binary manifest or the GNU Make text manifest and runs the jobs.
//
// These run once per process over argv or once per unit over its header list: scalar code, off the compile path.

#include <cpuid.h>

#define BUSTER_WF_CLI_MAX_UNDEFS 64u
#define BUSTER_WF_CLI_MAX_INCLUDES 16u
#define BUSTER_WF_CLI_MAX_TARGETS 16u
// -ffreestanding and -pthread each add one definition ahead of the -D ones.
#define BUSTER_WF_CLI_IMPLIED_DEFINES 2u
#define BUSTER_WF_CLI_DIR_QUOTE 0u
#define BUSTER_WF_CLI_DIR_ANGLE 1u
#define BUSTER_WF_CLI_DIR_SYSTEM 2u
#define BUSTER_WF_CLI_DIR_AFTER 3u
#define BUSTER_WF_CLI_DIR_KINDS 4u
// clang breaks a depfile's lines before 75 columns; so does wf_cli_write_depfile.
#define BUSTER_WF_CLI_DEP_COLUMNS 75u
// Paths from a manifest and the temp-file suffix stay within this size (#5307).
#define BUSTER_WF_CLI_PATH_MAX 4096u

// The fields every compile touches come first, on one page; the lists after them are touched only when used.
// The input files stay in argv: wf_cli_take moves each to the front of argv, at in_files[0..in_count).
typedef struct WfCli WfCli;
struct WfCli
{
    const char* tool;
    char** in_files;
    uint32_t in_count;
    uint32_t error_count;
    const char* out_path;
    const char* manifest_path;
    const char* manifest_report_path;
    const char* dep_path;
    uint32_t dir_count;
    uint32_t define_count;
    uint32_t undef_count;
    uint32_t include_count;
    uint32_t dep_target_count;
    bool nostdinc;
#if BUSTER_WF_CXX
    uint8_t dialect; // CxxDialect
    bool no_library_dirs;
    bool no_exceptions;
    bool no_rtti;
#else
    uint8_t c_std; // WfCStd
#endif
    bool strict_ansi;
    uint8_t allowed_conversions; // BUSTER_WF_ALLOW_*
    bool inhibit_warnings;
    bool freestanding;
    bool pthread;
    bool arch_cx16;
    int8_t cx16_override;
    const char* march;
    bool dep_write;
    bool dep_user_only;
    bool dep_phony;
    uint8_t diag_pedantic;
    uint8_t dir_kinds[BUSTER_WF_MAX_INC_DIRS];
    bool dep_target_quoted[BUSTER_WF_CLI_MAX_TARGETS];
    const char* dep_targets[BUSTER_WF_CLI_MAX_TARGETS];
    const char* dirs[BUSTER_WF_MAX_INC_DIRS];
    const char* undefs[BUSTER_WF_CLI_MAX_UNDEFS];
    const char* includes[BUSTER_WF_CLI_MAX_INCLUDES];
    const char* defines[BUSTER_WF_MAX_CLI_DEFS];
};

// Options that leave this compiler's object byte-identical: optimization levels, debug information (the engine
// writes none), warnings, ISA selections the engine's code does not depend on (-m64, -mtune=), and code-generation
// flags that ask for what the engine already emits (signed char, no
// common symbols, no stack protector, objects that link into non-PIC and PIE executables: PC32, PLT32, 64, TPOFF32
// and GOTTPOFF relocations only) or that only an optimizer would act on.
static const char* const wf_cli_ignored_exact[] = {
    "-c",
    "-pipe",
    "-w",
    "-Qunused-arguments",
    "-O",
    "-O0",
    "-O1",
    "-O2",
    "-O3",
    "-Os",
    "-Oz",
    "-Og",
    "-m64",
    "-fno-strict-aliasing",
    "-fstrict-aliasing",
    "-fwrapv",
    "-fno-wrapv",
    "-fstrict-overflow",
    "-fno-strict-overflow",
    "-fno-delete-null-pointer-checks",
    "-fomit-frame-pointer",
    "-fno-omit-frame-pointer",
    "-fno-common",
    "-fsigned-char",
    "-fno-unsigned-char",
    "-fno-short-enums",
    "-fno-short-wchar",
    "-fno-stack-protector",
    "-fno-stack-clash-protection",
    "-fcf-protection=none",
    "-fno-builtin",
    "-fno-inline",
    "-finline",
    "-fno-inline-functions",
    "-finline-functions",
    "-fno-unroll-loops",
    "-funroll-loops",
    "-fno-optimize-sibling-calls",
    "-foptimize-sibling-calls",
    "-fno-tree-vectorize",
    "-ftree-vectorize",
    "-fno-vectorize",
    "-fno-slp-vectorize",
    "-fno-exceptions",
    "-fno-asynchronous-unwind-tables",
    "-fasynchronous-unwind-tables",
    "-fno-unwind-tables",
    "-funwind-tables",
    "-fno-ident",
    "-fident",
    "-fvisibility=default",
    "-fno-semantic-interposition",
    "-fsemantic-interposition",
    "-fno-lto",
    "-fmath-errno",
    "-fno-fast-math",
    "-fno-function-sections",
    "-fno-data-sections",
    "-fno-pic",
    "-fno-PIC",
    "-fno-pie",
    "-fno-PIE",
    "-fpie",
    "-fPIE",
    "-fno-gnu89-inline",
    "-fno-ms-extensions",
    "-fcolor-diagnostics",
    "-fno-color-diagnostics",
    "-fdiagnostics-color",
    "-fno-diagnostics-color",
    "-fno-caret-diagnostics",
    "-fno-show-column",
};

static const char* const wf_cli_ignored_prefix[] = {
    "-g",
    "-mtune=",
    "-fdiagnostics-",
    "-fmessage-length=",
    "-fdebug-prefix-map=",
    "-fno-builtin-",
};

// Rejected options that take an operand, joined or as the next argument. Checked before the supported -i options, so
// that -include-pch is not read as -include, nor -isystem-after as -isystem; none shares -c, -o, -I, -D or -U's prefix. A name ending in '=' takes its
// operand joined only, and its name without the '=' takes the next argument.
static const char* const wf_cli_operand_rejected[] = {
    "-include-pch",
    "-imacros",
    "-isysroot",
    "-isystem-after",
    "-iprefix",
    "-iwithprefixbefore",
    "-iwithprefix",
    "-iframework",
    "-ivfsoverlay",
    "-imultilib",
    "-Xclang",
    "-Xpreprocessor",
    "-Xassembler",
    "-Xlinker",
    "-MJ",
    "-target",
    "-aux-info",
    "-L",
    "-l",
    "-T",
    "-B",
    "--sysroot=",
    "--param=",
    "--target=",
};

typedef struct WfCliStd WfCliStd;
struct WfCliStd
{
    const char* name;
    uint8_t c_std;
    bool strict;
};

#if !BUSTER_WF_CXX // C++'s are cxx_dialect_names
// -std= values the engine accepts (documented ISO and GNU aliases from C90 through C23; experimental C2Y stays rejected).
static const WfCliStd wf_cli_stds[] = {
    { "c89", WF_C_STD_90, true },
    { "c90", WF_C_STD_90, true },
    { "iso9899:1990", WF_C_STD_90, true },
    { "gnu89", WF_C_STD_90, false },
    { "gnu90", WF_C_STD_90, false },
    { "iso9899:199409", WF_C_STD_95, true },
    { "c99", WF_C_STD_99, true },
    { "c9x", WF_C_STD_99, true },
    { "iso9899:1999", WF_C_STD_99, true },
    { "iso9899:199x", WF_C_STD_99, true },
    { "gnu99", WF_C_STD_99, false },
    { "gnu9x", WF_C_STD_99, false },
    { "c11", WF_C_STD_11, true },
    { "c1x", WF_C_STD_11, true },
    { "iso9899:2011", WF_C_STD_11, true },
    { "gnu11", WF_C_STD_11, false },
    { "gnu1x", WF_C_STD_11, false },
    { "c17", WF_C_STD_17, true },
    { "c18", WF_C_STD_17, true },
    { "iso9899:2017", WF_C_STD_17, true },
    { "iso9899:2018", WF_C_STD_17, true },
    { "gnu17", WF_C_STD_17, false },
    { "gnu18", WF_C_STD_17, false },
    { "c23", WF_C_STD_23, true },
    { "c2x", WF_C_STD_23, true },
    { "iso9899:2024", WF_C_STD_23, true },
    { "gnu23", WF_C_STD_23, false },
    { "gnu2x", WF_C_STD_23, false },
};

BUSTER_WF_COLD static bool wf_cli_lookup_std(const char* value, uint8_t* out_std, bool* out_strict)
{
    bool found = false;
    for (uint32_t i = 0u; !found && i < (uint32_t)(sizeof(wf_cli_stds) / sizeof(wf_cli_stds[0])); i += 1u)
    {
        if (strcmp(value, wf_cli_stds[i].name) == 0)
        {
            *out_std = wf_cli_stds[i].c_std;
            *out_strict = wf_cli_stds[i].strict;
            found = true;
        }
    }
    return found;
}
#endif

BUSTER_WF_COLD static bool wf_cli_host_has_cx16_cold(void)
{
    unsigned int eax = 0u;
    unsigned int ebx = 0u;
    unsigned int ecx = 0u;
    unsigned int edx = 0u;
    const bool has_leaf1 = __get_cpuid_max(0u, NULL) >= 1u;
    if (has_leaf1)
    {
        __cpuid(1u, eax, ebx, ecx, edx);
    }
    return has_leaf1 && (ecx & (1u << 13)) != 0u;
}

BUSTER_WF_COLD static WfTargetMask wf_cli_tu_target_mask_cold(const char* march, int8_t cx16_override)
{
    WfTargetMask m = wf_target_x86_64_base;
    if (march != NULL && march[0] != '\0')
    {
        if (strcmp(march, "native") == 0)
        {
            m = wf_target_host_mask_cold();
        }
        else
        {
            const WfTargetCpuEntry* const cpu = wf_target_lookup_cpu_cold((const uint8_t*)march, (uint32_t)strlen(march));
            if (cpu != NULL)
            {
                m = cpu->on;
            }
        }
    }
    if (cx16_override != 0)
    {
        m = wf_target_apply_name_cold(m, "cx16", cx16_override > 0);
    }
    return wf_target_apply_post_rules_cold(m);
}

BUSTER_WF_COLD static void wf_cli_error(WfCli* cli, const char* what, const char* option)
{
    fprintf(stderr, "%s: error: %s '%s'\n", cli->tool, what, option);
    cli->error_count += 1u;
}

// Whether two options can be the same by their second and third characters. A command line is compared with some hundred names an argument, and nearly all
// of them differ there, so that the calls behind this are few. Both texts start alike and have two characters or more.
static inline bool wf_cli_may_be(const char* a, const char* name)
{
    return a[0] == name[0] && a[1] == name[1] && (name[2] == '\0' || a[2] == name[2]);
}

static inline bool wf_cli_is(const char* a, const char* name)
{
    return wf_cli_may_be(a, name) && strcmp(a, name) == 0;
}

static inline bool wf_cli_starts_with(const char* a, const char* prefix)
{
    return wf_cli_may_be(a, prefix) && strncmp(a, prefix, strlen(prefix)) == 0;
}

BUSTER_WF_COLD static bool wf_cli_in_list(const char* a, const char* const* list, uint32_t count, bool prefix)
{
    bool found = false;
    for (uint32_t i = 0u; !found && i < count; i += 1u)
    {
        found = prefix ? wf_cli_starts_with(a, list[i]) : wf_cli_is(a, list[i]);
    }
    return found;
}

// The operand of an option `name` that argv[*io_i] starts with: the rest of the argument, or the next argument.
BUSTER_WF_COLD static const char* wf_cli_operand(WfCli* cli, int argc, char** argv, int* io_i, uint32_t name_len)
{
    const char* result = NULL;
    const char* const a = argv[*io_i];
    if (a[name_len] != '\0')
    {
        result = a + name_len;
    }
    else if (*io_i + 1 < argc)
    {
        *io_i += 1;
        result = argv[*io_i];
    }
    else
    {
        wf_cli_error(cli, "missing argument to", a);
    }
    return result;
}

BUSTER_WF_COLD static void wf_cli_add_dir(WfCli* cli, const char* dir, uint8_t kind, const char* option)
{
    if (dir != NULL)
    {
        if (cli->dir_count < BUSTER_WF_MAX_INC_DIRS)
        {
            cli->dirs[cli->dir_count] = dir;
            cli->dir_kinds[cli->dir_count] = kind;
            cli->dir_count += 1u;
        }
        else
        {
            wf_cli_error(cli, "too many include directories (64 at most), at", option);
        }
    }
}

BUSTER_WF_COLD static void wf_cli_add_dep_target(WfCli* cli, const char* target, bool quoted, const char* option)
{
    if (target != NULL)
    {
        if (cli->dep_target_count < BUSTER_WF_CLI_MAX_TARGETS)
        {
            cli->dep_targets[cli->dep_target_count] = target;
            cli->dep_target_quoted[cli->dep_target_count] = quoted;
            cli->dep_target_count += 1u;
        }
        else
        {
            wf_cli_error(cli, "too many depfile targets (16 at most), at", option);
        }
    }
}

// Reads the option A of a warning. There are no warnings here, so it matters only for those that are errors by default: `-Wno-NAME` and
// `-Wno-error=NAME` let the program compile, and a later `-Werror=NAME` refuses it again, as with clang.
BUSTER_WF_COLD static void wf_cli_warning(WfCli* cli, const char* a)
{
    const bool allow = wf_cli_starts_with(a, "-Wno-");
    const bool refuse = wf_cli_starts_with(a, "-Werror=");
    const char* const name = allow ? a + (wf_cli_starts_with(a, "-Wno-error=") ? 11u : 5u) : refuse ? a + 8u : "";
    const uint32_t allows = wf_warning_allows(name, strlen(name));
    cli->allowed_conversions = (uint8_t)(allow ? cli->allowed_conversions | allows : cli->allowed_conversions & ~allows);
}

BUSTER_WF_COLD static void wf_cli_std(WfCli* cli, const char* a)
{
    const char* const value = a + 5;
    bool found = false;
#if BUSTER_WF_CXX
    for (uint32_t i = 0u; !found && i < (uint32_t)(sizeof(cxx_dialect_names) / sizeof(cxx_dialect_names[0])); i += 1u)
    {
        if (strcmp(value, cxx_dialect_names[i].name) == 0)
        {
            cli->dialect = cxx_dialect_names[i].dialect;
            found = true;
        }
    }
#else
    found = wf_cli_lookup_std(value, &cli->c_std, &cli->strict_ansi);
#endif
    if (!found)
    {
        wf_cli_error(cli, "unsupported option", a);
    }
}

// Whether -D's operand `def` (NAME, NAME=VALUE or NAME(PARAMS)=VALUE) names `name`.
BUSTER_WF_COLD static bool wf_cli_define_names(const char* def, const char* name)
{
    const size_t len = strlen(name);
    return strncmp(def, name, len) == 0 && (def[len] == '\0' || def[len] == '=' || def[len] == '(');
}

// Removes entry `at` from a list of `count` strings, keeping the others in order.
BUSTER_WF_COLD static uint32_t wf_cli_list_remove(const char** list, uint32_t count, uint32_t at)
{
    for (uint32_t i = at; i + 1u < count; i += 1u)
    {
        list[i] = list[i + 1u];
    }
    return count - 1u;
}

// A rejected option with an operand: report it and consume the operand.
BUSTER_WF_COLD static bool wf_cli_take_rejected_operand(WfCli* cli, int argc, char** argv, int* io_i)
{
    bool found = false;
    const char* const a = argv[*io_i];
    for (uint32_t i = 0u; !found && i < (uint32_t)(sizeof(wf_cli_operand_rejected) / sizeof(wf_cli_operand_rejected[0])); i += 1u)
    {
        const char* const name = wf_cli_operand_rejected[i];
        const size_t len = wf_cli_may_be(a, name) ? strlen(name) : 0u;
        if (len == 0u)
        {
            continue;
        }
        if (name[len - 1u] == '=')
        {
            if (strncmp(a, name, len) == 0)
            {
                found = true;
            }
            else if (strncmp(a, name, len - 1u) == 0 && a[len - 1u] == '\0')
            {
                found = true;
                if (*io_i + 1 < argc)
                {
                    *io_i += 1;
                }
            }
        }
        else if (strncmp(a, name, len) == 0)
        {
            found = true;
            if (a[len] == '\0' && *io_i + 1 < argc)
            {
                *io_i += 1;
            }
        }
    }
    if (found)
    {
        wf_cli_error(cli, "unsupported option", a);
    }
    return found;
}

// Sets the sole manifest path from @FILE, --manifest FILE or --manifest=FILE.
BUSTER_WF_COLD static void wf_cli_set_manifest(WfCli* cli, const char* path, const char* option)
{
    if (path == NULL || path[0] == '\0')
    {
        wf_cli_error(cli, "missing argument to", option);
    }
    else if (cli->manifest_path != NULL)
    {
        wf_cli_error(cli, "more than one manifest, at", option);
    }
    else
    {
        cli->manifest_path = path;
    }
}

// Reads argv[*io_i], which no driver-specific option matched, and leaves *io_i on its last argument.
BUSTER_WF_COLD static void wf_cli_take(WfCli* cli, int argc, char** argv, int* io_i)
{
    char* const a = argv[*io_i];
    if (a[0] == '@')
    {
        if (a[1] == '\0')
        {
            wf_cli_error(cli, "missing argument to", "@");
        }
        else
        {
            wf_cli_set_manifest(cli, a + 1, a);
        }
    }
    else if (a[0] != '-')
    {
        // Each input moves to argv[1 + in_count], which is at or before *io_i, so no argument still to be read is
        // overwritten.
        cli->in_files = argv + 1;
        cli->in_files[cli->in_count] = a;
        cli->in_count += 1u;
    }
    else if (a[1] == '\0')
    {
        wf_cli_error(cli, "unsupported input (standard input)", a);
    }
    else if (wf_cli_is(a, "--manifest") || wf_cli_starts_with(a, "--manifest="))
    {
        if (a[10] == '=')
        {
            wf_cli_set_manifest(cli, a + 11, "--manifest");
        }
        else
        {
            const char* const path = wf_cli_operand(cli, argc, argv, io_i, 10u);
            if (path != NULL)
            {
                wf_cli_set_manifest(cli, path, "--manifest");
            }
        }
    }
    else if (wf_cli_is(a, "--manifest-report") || wf_cli_starts_with(a, "--manifest-report="))
    {
        const char* path = NULL;
        if (a[17] == '=')
        {
            path = a + 18;
        }
        else
        {
            path = wf_cli_operand(cli, argc, argv, io_i, 17u);
        }
        if (path != NULL && path[0] == '\0')
        {
            wf_cli_error(cli, "missing argument to", "--manifest-report");
        }
        else if (path != NULL && cli->manifest_report_path != NULL)
        {
            wf_cli_error(cli, "more than one --manifest-report, at", a);
        }
        else if (path != NULL)
        {
            cli->manifest_report_path = path;
        }
    }
    else if (a[1] == 'c' && a[2] == '\0')
    {
        // -c: every compile has it.
    }
    else if (a[1] == 'o')
    {
        const char* const path = wf_cli_operand(cli, argc, argv, io_i, 2u);
        if (path != NULL)
        {
            cli->out_path = path;
        }
    }
    else if (wf_cli_is(a, "-I-"))
    {
        wf_cli_error(cli, "unsupported option", a);
    }
    else if (wf_cli_starts_with(a, "-I"))
    {
        wf_cli_add_dir(cli, wf_cli_operand(cli, argc, argv, io_i, 2u), BUSTER_WF_CLI_DIR_ANGLE, a);
    }
    else if (wf_cli_starts_with(a, "-D"))
    {
        const char* const def = wf_cli_operand(cli, argc, argv, io_i, 2u);
        if (def != NULL)
        {
            // The engine applies every -D before every -U: a -D drops the -U of its name before it, so that the
            // command line's order decides, as in gcc and clang.
            for (uint32_t u = cli->undef_count; u > 0u; u -= 1u)
            {
                if (wf_cli_define_names(def, cli->undefs[u - 1u]))
                {
                    cli->undef_count = wf_cli_list_remove(cli->undefs, cli->undef_count, u - 1u);
                }
            }
            if (cli->define_count < BUSTER_WF_MAX_CLI_DEFS - BUSTER_WF_CLI_IMPLIED_DEFINES)
            {
                cli->defines[cli->define_count] = def;
                cli->define_count += 1u;
            }
            else
            {
                wf_cli_error(cli, "too many -D definitions (254 at most), at", a);
            }
        }
    }
    else if (wf_cli_starts_with(a, "-U"))
    {
        const char* const name = wf_cli_operand(cli, argc, argv, io_i, 2u);
        if (name != NULL)
        {
            // And a -U drops the -D of its name before it.
            for (uint32_t d = cli->define_count; d > 0u; d -= 1u)
            {
                if (wf_cli_define_names(cli->defines[d - 1u], name))
                {
                    cli->define_count = wf_cli_list_remove(cli->defines, cli->define_count, d - 1u);
                }
            }
            if (cli->undef_count < BUSTER_WF_CLI_MAX_UNDEFS)
            {
                cli->undefs[cli->undef_count] = name;
                cli->undef_count += 1u;
            }
            else
            {
                wf_cli_error(cli, "too many -U names (64 at most), at", a);
            }
        }
    }
#if BUSTER_WF_CXX
    else if (wf_cli_is(a, "-nostdinc++"))
    {
        cli->no_library_dirs = true;
    }
    else if (wf_cli_is(a, "-fno-exceptions") || wf_cli_is(a, "-fexceptions"))
    {
        cli->no_exceptions = a[2] == 'n';
    }
    else if (wf_cli_is(a, "-fno-rtti") || wf_cli_is(a, "-frtti"))
    {
        cli->no_rtti = a[2] == 'n';
    }
#endif
    else if (strcmp(a, "-mcx16") == 0)
    {
        cli->cx16_override = 1;
    }
    else if (strcmp(a, "-mno-cx16") == 0)
    {
        cli->cx16_override = -1;
    }
    else if (wf_cli_starts_with(a, "-march="))
    {
        const char* const v = a + 7;
        cli->march = v;
        if (strcmp(v, "x86-64-v2") == 0 || strcmp(v, "x86-64-v3") == 0 ||
            strcmp(v, "x86-64-v4") == 0 || strcmp(v, "znver5") == 0)
        {
            cli->arch_cx16 = true;
        }
        else if (strcmp(v, "native") == 0)
        {
            cli->arch_cx16 = wf_cli_host_has_cx16_cold();
        }
        else
        {
            cli->arch_cx16 = false;
        }
    }
    else if (strcmp(a, "-w") == 0)
    {
        cli->inhibit_warnings = true;
    }
    else if (wf_cli_in_list(a, wf_cli_ignored_exact, (uint32_t)(sizeof(wf_cli_ignored_exact) / sizeof(wf_cli_ignored_exact[0])), false))
    {
        // Ignored: the object does not depend on it.
    }
    else if (wf_cli_is(a, "-pthread"))
    {
        cli->pthread = true;
    }
    else if (wf_cli_is(a, "-nostdinc"))
    {
        cli->nostdinc = true;
    }
    else if (wf_cli_is(a, "-pedantic"))
    {
        if (cli->diag_pedantic == WF_DIAG_PEDANTIC_NONE)
        {
            cli->diag_pedantic = WF_DIAG_PEDANTIC_WARN;
        }
    }
    else if (wf_cli_is(a, "-pedantic-errors"))
    {
        cli->diag_pedantic = WF_DIAG_PEDANTIC_ERROR;
    }
    else if (wf_cli_is(a, "-ffreestanding") || wf_cli_is(a, "-fhosted"))
    {
        cli->freestanding = a[2] == 'f';
    }
    else if (wf_cli_is(a, "-MD") || wf_cli_is(a, "-MMD"))
    {
        cli->dep_write = true;
        cli->dep_user_only = a[2] == 'M';
    }
    else if (wf_cli_is(a, "-MP"))
    {
        cli->dep_phony = true;
    }
    else if (wf_cli_take_rejected_operand(cli, argc, argv, io_i))
    {
        // Reported, operand consumed.
    }
    else if (wf_cli_starts_with(a, "-MF"))
    {
        const char* const path = wf_cli_operand(cli, argc, argv, io_i, 3u);
        if (path != NULL)
        {
            cli->dep_path = path;
        }
    }
    else if (wf_cli_starts_with(a, "-MT") || wf_cli_starts_with(a, "-MQ"))
    {
        wf_cli_add_dep_target(cli, wf_cli_operand(cli, argc, argv, io_i, 3u), a[2] == 'Q', a);
    }
    else if (wf_cli_starts_with(a, "-iquote"))
    {
        wf_cli_add_dir(cli, wf_cli_operand(cli, argc, argv, io_i, 7u), BUSTER_WF_CLI_DIR_QUOTE, a);
    }
    else if (wf_cli_starts_with(a, "-isystem"))
    {
        wf_cli_add_dir(cli, wf_cli_operand(cli, argc, argv, io_i, 8u), BUSTER_WF_CLI_DIR_SYSTEM, a);
    }
    else if (wf_cli_starts_with(a, "-idirafter"))
    {
        wf_cli_add_dir(cli, wf_cli_operand(cli, argc, argv, io_i, 10u), BUSTER_WF_CLI_DIR_AFTER, a);
    }
    else if (wf_cli_starts_with(a, "-include"))
    {
        const char* const file = wf_cli_operand(cli, argc, argv, io_i, 8u);
        if (file != NULL)
        {
            if (cli->include_count < BUSTER_WF_CLI_MAX_INCLUDES)
            {
                cli->includes[cli->include_count] = file;
                cli->include_count += 1u;
            }
            else
            {
                wf_cli_error(cli, "too many -include files (16 at most), at", a);
            }
        }
    }
    else if (wf_cli_starts_with(a, "-x"))
    {
        const char* const language = wf_cli_operand(cli, argc, argv, io_i, 2u);
        if (language != NULL && strcmp(language, BUSTER_WF_CXX ? "c++" : "c") != 0 && strcmp(language, "none") != 0)
        {
            fprintf(stderr, "%s: error: unsupported option '%s' (language '%s')\n", cli->tool, a, language);
            cli->error_count += 1u;
        }
    }
#if !BUSTER_WF_CXX
    else if (strcmp(a, "-ansi") == 0)
    {
        cli->c_std = WF_C_STD_90;
        cli->strict_ansi = true;
    }
#endif
    else if (wf_cli_starts_with(a, "-std="))
    {
        wf_cli_std(cli, a);
    }
    else if (wf_cli_starts_with(a, "-W") && !wf_cli_starts_with(a, "-Wp,") && !wf_cli_starts_with(a, "-Wa,"))
    {
        wf_cli_warning(cli, a); // and -Wl, (nothing is linked)
    }
    else if (wf_cli_in_list(a, wf_cli_ignored_prefix, (uint32_t)(sizeof(wf_cli_ignored_prefix) / sizeof(wf_cli_ignored_prefix[0])), true))
    {
        // Ignored: the object does not depend on it.
    }
    else
    {
        wf_cli_error(cli, "unsupported option", a);
    }
}

// After the whole command line: the checks that need every option. True when the drivers may compile.
BUSTER_WF_COLD static bool wf_cli_check(WfCli* cli)
{
    if (cli->error_count == 0u)
    {
        if (cli->manifest_path != NULL)
        {
            if (cli->in_count != 0u)
            {
                fprintf(stderr, "%s: error: cannot combine a manifest with input files\n", cli->tool);
                cli->error_count += 1u;
            }
            else if (cli->out_path != NULL)
            {
                fprintf(stderr, "%s: error: cannot specify '-o' with a manifest\n", cli->tool);
                cli->error_count += 1u;
            }
            else if (cli->dep_path != NULL || cli->dep_target_count != 0u)
            {
                fprintf(stderr, "%s: error: cannot specify '-MF', '-MT' or '-MQ' with a manifest\n", cli->tool);
                cli->error_count += 1u;
            }
        }
        else if (cli->manifest_report_path != NULL)
        {
            fprintf(stderr, "%s: error: '--manifest-report' requires a manifest\n", cli->tool);
            cli->error_count += 1u;
        }
        else if (cli->in_count == 0u)
        {
            fprintf(stderr, "%s: error: no input files\n", cli->tool);
            cli->error_count += 1u;
        }
        else if (cli->in_count > 1u && cli->out_path != NULL)
        {
            fprintf(stderr, "%s: error: cannot specify '-o' with more than one input file\n", cli->tool);
            cli->error_count += 1u;
        }
        else if (cli->in_count > 1u && cli->dep_write && (cli->dep_path != NULL || cli->dep_target_count != 0u))
        {
            fprintf(stderr, "%s: error: cannot specify '-MF', '-MT' or '-MQ' with more than one input file\n", cli->tool);
            cli->error_count += 1u;
        }
    }
    return cli->error_count == 0u;
}

// Copies the options into an initialised engine.
BUSTER_WF_COLD static void wf_cli_apply(const WfCli* cli, WfEngine* eng)
{
    eng->in_files = cli->in_files;
    eng->in_file_count = cli->in_count;
    eng->in_doubt = cli->in_count > 1u ? BUSTER_WF_IN_NAMES_UNREAD | BUSTER_WF_IN_LINKS_UNKNOWN : BUSTER_WF_IN_NAMES_UNREAD;
    eng->pp_nostdinc = cli->nostdinc;
    eng->pp_strict_ansi = cli->strict_ansi;
    eng->allowed_conversions = cli->allowed_conversions;
    eng->pp_allowed = cli->allowed_conversions;
    eng->pragma_pack = (uint8_t)(cli->allowed_conversions << BUSTER_WF_PRAGMA_ALLOW_SHIFT);
    eng->pp_inhibit_warnings = cli->inhibit_warnings;
    eng->dep_track = cli->dep_write;
#if BUSTER_WF_OPT
    if (eng->opt == NULL || !eng->opt->cfg.opt_active)
#endif
    {
        eng->target_cx16 = cli->cx16_override != 0 ? (cli->cx16_override > 0) : cli->arch_cx16;
        eng->tu_target_mask = wf_cli_tu_target_mask_cold(cli->march, cli->cx16_override);
    }
#if BUSTER_WF_CXX
    eng->cxx.no_library_dirs = cli->no_library_dirs;
    eng->cxx.no_exceptions = cli->no_exceptions;
    eng->cxx.no_rtti = cli->no_rtti;
#else
    eng->pp_c_std = wf_c_std_effective(cli->c_std);
#endif
    uint32_t dir_count = 0u;
    for (uint32_t kind = 0u; kind < BUSTER_WF_CLI_DIR_KINDS; kind += 1u)
    {
        for (uint32_t d = 0u; d < cli->dir_count; d += 1u)
        {
            if (cli->dir_kinds[d] == kind)
            {
                eng->inc_dirs[dir_count] = cli->dirs[d];
                dir_count += 1u;
            }
        }
    }
    eng->inc_dir_count = dir_count;
    eng->inc_quote_count = 0u;
    eng->inc_isystem_count = 0u;
    eng->inc_after_count = 0u;
    for (uint32_t d = 0u; d < cli->dir_count; d += 1u)
    {
        eng->inc_quote_count += cli->dir_kinds[d] == BUSTER_WF_CLI_DIR_QUOTE ? 1u : 0u;
        eng->inc_isystem_count += cli->dir_kinds[d] == BUSTER_WF_CLI_DIR_SYSTEM ? 1u : 0u;
        eng->inc_after_count += cli->dir_kinds[d] == BUSTER_WF_CLI_DIR_AFTER ? 1u : 0u;
    }
    // The implied definitions come first, so that a -D or -U on the command line overrides them.
    uint32_t define_count = 0u;
    if (cli->freestanding)
    {
        eng->cli_defines[define_count] = "__STDC_HOSTED__=0";
        define_count += 1u;
    }
    if (cli->pthread)
    {
        eng->cli_defines[define_count] = "_REENTRANT";
        define_count += 1u;
    }
    for (uint32_t i = 0u; i < cli->define_count; i += 1u)
    {
        eng->cli_defines[define_count] = cli->defines[i];
        define_count += 1u;
    }
    eng->cli_define_count = define_count;
    for (uint32_t i = 0u; i < cli->undef_count; i += 1u)
    {
        eng->cli_undefs[i] = cli->undefs[i];
    }
    eng->cli_undef_count = cli->undef_count;
    for (uint32_t i = 0u; i < cli->include_count; i += 1u)
    {
        eng->cli_includes[i] = cli->includes[i];
    }
    eng->cli_include_count = cli->include_count;
    eng->diag_pedantic = cli->diag_pedantic;
}

// A buffered writer for one depfile (#5826): formats into buf and opens the depfile in place on first flush (so a
// normal depfile is one open/write/close, and an existing one is cut with ftruncate only when the old file was longer).
typedef struct WfCliDepWriter WfCliDepWriter;
struct WfCliDepWriter
{
    WfEngine* eng;
    const char* path;
    char* buf;
    uint32_t cap;
    uint32_t used;
    int fd;
    bool opened;
    bool is_fresh;
    bool ok;
    uint64_t before_size; // of the regular file that it is written over
    uint64_t total_written;
};

// Persistent batch state for depfile writes: the 64 KiB batch buffer (single units use a stack buffer so cold compiles
// fault no BSS page) and per-directory EEXIST counters matching wf_open_elf_out_cold (#5826).
static char wf_cli_dep_big_buf[65536];
static uint8_t wf_cli_dep_cwd_eexist;
static uint8_t wf_cli_dep_dir_eexist[8];
static int wf_cli_dep_dir_fd_seen[8];

// Opens a depfile in place without O_TRUNC (#5826). In batch mode, shares the engine's cached output directory fds and
// uses an O_CREAT|O_EXCL fast path (switching to direct O_CREAT after two consecutive EEXIST hits in a directory, like
// wf_open_elf_out_cold). Single-unit compiles open directly with O_CREAT so incremental rebuilds avoid a wasted EEXIST.
BUSTER_WF_COLD static int wf_cli_open_dep_cold(WfEngine* eng, const char* path, bool* out_is_fresh, uint8_t* out_is_link)
{
    int dir_fd = AT_FDCWD;
    const char* rel_name = path;
    uint8_t* eexist_cnt = &wf_cli_dep_cwd_eexist;
    const char* const slash = strrchr(path, '/');
    if (eng->batch_mode && slash != NULL && slash != path && slash[1] != '\0' && (size_t)(slash - path) < sizeof(eng->out_dir_path[0]))
    {
        const uint32_t dlen = (uint32_t)(slash - path);
        int32_t slot = -1;
        for (uint32_t i = 0u; i < 8u && slot < 0; i += 1u)
        {
            if (eng->out_dir_fd[i] > 0 && eng->out_dir_len[i] == dlen && memcmp(eng->out_dir_path[i], path, dlen) == 0)
            {
                slot = (int32_t)i;
            }
        }
        if (slot < 0)
        {
            char dir[sizeof(eng->out_dir_path[0]) + 1u];
            memcpy(dir, path, dlen);
            dir[dlen] = '\0';
            int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dfd == 0)
            {
                (void)close(dfd);
                dfd = -1;
            }
            if (dfd > 0)
            {
                const uint32_t s = eng->out_dir_next & 7u;
                eng->out_dir_next += 1u;
                if (eng->out_dir_fd[s] > 0)
                {
                    (void)close(eng->out_dir_fd[s]);
                }
                eng->out_dir_fd[s] = dfd;
                eng->out_dir_len[s] = (uint16_t)dlen;
                eng->out_dir_eexist[s] = 0u;
                memcpy(eng->out_dir_path[s], path, dlen);
                wf_cli_dep_dir_eexist[s] = 0u;
                wf_cli_dep_dir_fd_seen[s] = dfd;
                slot = (int32_t)s;
            }
        }
        if (slot >= 0)
        {
            dir_fd = eng->out_dir_fd[slot];
            rel_name = slash + 1;
            if (wf_cli_dep_dir_fd_seen[slot] != dir_fd)
            {
                wf_cli_dep_dir_eexist[slot] = 0u;
                wf_cli_dep_dir_fd_seen[slot] = dir_fd;
            }
            eexist_cnt = &wf_cli_dep_dir_eexist[slot];
        }
        else
        {
            eexist_cnt = NULL;
        }
    }
    int fd = -1;
    bool is_fresh = false;
    *out_is_link = 0u;
    if (eng->batch_mode && (eexist_cnt == NULL || *eexist_cnt < 2u))
    {
        const long raw = wf_sys_openat_raw(dir_fd, rel_name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (raw >= 0)
        {
            fd = (int)raw;
            is_fresh = true;
            if (eexist_cnt != NULL)
            {
                *eexist_cnt = 0u;
            }
        }
        else if (raw == -EEXIST)
        {
            if (eexist_cnt != NULL && *eexist_cnt < 2u)
            {
                *eexist_cnt += 1u;
            }
            fd = wf_open_noting_link(dir_fd, rel_name, O_WRONLY | O_CREAT | O_CLOEXEC, 0666, out_is_link);
        }
    }
    else
    {
        fd = wf_open_noting_link(dir_fd, rel_name, O_WRONLY | O_CREAT | O_CLOEXEC, 0666, out_is_link);
    }
    *out_is_fresh = is_fresh;
    return fd;
}

BUSTER_WF_COLD_END static void wf_cli_dep_open_if_needed(WfCliDepWriter* w)
{
    if (!w->opened)
    {
        w->opened = true;
        uint8_t is_link = 0u;
        w->fd = wf_cli_open_dep_cold(w->eng, w->path, &w->is_fresh, &is_link);
        if (w->fd < 0)
        {
            w->ok = false;
        }
        else if (!w->is_fresh)
        {
            struct stat before;
            const WfOutput output = { .path = w->path, .size = w->used };
            w->ok = wf_may_write_over(w->eng, w->fd, is_link != 0u, &before, &output, "the depfile is an input file", "cannot tell whether the depfile is an input file");
            w->before_size = w->ok && S_ISREG(before.st_mode) ? (uint64_t)before.st_size : 0u;
        }
    }
}

BUSTER_WF_COLD_END static void wf_cli_dep_flush(WfCliDepWriter* w)
{
    if (w->ok && !w->opened)
    {
        wf_cli_dep_open_if_needed(w);
    }
    uint32_t at = 0u;
    while (w->ok && at < w->used)
    {
        const long n = wf_sys_write_raw(w->fd, w->buf + at, (size_t)(w->used - at));
        if (n > 0)
        {
            at += (uint32_t)n;
            w->total_written += (uint64_t)n;
        }
        else if (n != -EINTR)
        {
            w->ok = false;
        }
    }
    w->used = 0u;
}

// Makes room for n more bytes (n at most the buffer's size).
static inline void wf_cli_dep_reserve(WfCliDepWriter* w, uint32_t n)
{
    if (w->used + n > w->cap)
    {
        wf_cli_dep_flush(w);
    }
}

BUSTER_WF_COLD static void wf_cli_dep_byte(WfCliDepWriter* w, char c)
{
    wf_cli_dep_reserve(w, 1u);
    w->buf[w->used] = c;
    w->used += 1u;
}

// Text written as it is, in 64-byte pieces.
BUSTER_WF_COLD static void wf_cli_dep_text(WfCliDepWriter* w, const char* s, uint32_t len)
{
    for (uint32_t i = 0u; i < len; i += 64u)
    {
        const uint32_t n = len - i < 64u ? len - i : 64u;
        wf_cli_dep_reserve(w, 64u);
        memcpy(w->buf + w->used, s + i, n);
        w->used += n;
    }
}

// A name as make reads it, as clang writes it: '$' doubled, '#' and spaces behind a backslash. For a target, the
// backslashes before a space are doubled; for a prerequisite path, '\' is written as '/'. Returns the length
// written. Each 64 bytes are one masked load and up to five compares; a piece without such a byte is one masked
// store, and one with them goes byte by byte.
BUSTER_WF_COLD static uint32_t wf_cli_dep_escaped(WfCliDepWriter* w, const char* s, uint32_t len, bool slash_path)
{
    uint32_t written = 0u;
    const __m512i v_space = _mm512_set1_epi8(' ');
    const __m512i v_tab = _mm512_set1_epi8('\t');
    const __m512i v_hash = _mm512_set1_epi8('#');
    const __m512i v_dollar = _mm512_set1_epi8('$');
    const __m512i v_backslash = _mm512_set1_epi8('\\');
    for (uint32_t i = 0u; i < len; i += 64u)
    {
        const uint32_t n = len - i < 64u ? len - i : 64u;
        const __mmask64 m = n == 64u ? ~(__mmask64)0 : (((__mmask64)1 << n) - 1u);
        const __m512i v = _mm512_maskz_loadu_epi8(m, s + i);
        const __mmask64 special = (_mm512_cmpeq_epi8_mask(v, v_space) |
                                   (slash_path ? 0u : _mm512_cmpeq_epi8_mask(v, v_tab)) |
                                   _mm512_cmpeq_epi8_mask(v, v_hash) |
                                   _mm512_cmpeq_epi8_mask(v, v_dollar) |
                                   (slash_path ? _mm512_cmpeq_epi8_mask(v, v_backslash) : 0u)) & m;
        if (special == 0u)
        {
            wf_cli_dep_reserve(w, 64u);
            _mm512_mask_storeu_epi8(w->buf + w->used, m, v);
            w->used += n;
            written += n;
        }
        else
        {
            for (uint32_t k = i; k < i + n; k += 1u)
            {
                char c = s[k];
                if (slash_path && c == '\\')
                {
                    c = '/';
                }
                if (c == ' ' || (!slash_path && c == '\t'))
                {
                    if (!slash_path)
                    {
                        for (uint32_t j = k; j > 0u && s[j - 1u] == '\\'; j -= 1u)
                        {
                            wf_cli_dep_byte(w, '\\');
                            written += 1u;
                        }
                    }
                    wf_cli_dep_byte(w, '\\');
                    written += 1u;
                }
                else if (c == '#')
                {
                    wf_cli_dep_byte(w, '\\');
                    written += 1u;
                }
                else if (c == '$')
                {
                    wf_cli_dep_byte(w, '$');
                    written += 1u;
                }
                wf_cli_dep_byte(w, c);
                written += 1u;
            }
        }
    }
    return written;
}

// The length wf_cli_dep_escaped writes for `s`, without writing it.
BUSTER_WF_COLD static uint32_t wf_cli_dep_escaped_len(const char* s, uint32_t len, bool slash_path)
{
    uint32_t written = len;
    for (uint32_t k = 0u; k < len; k += 1u)
    {
        const char c = s[k];
        if (c == ' ' || (!slash_path && c == '\t'))
        {
            written += 1u;
            if (!slash_path)
            {
                for (uint32_t j = k; j > 0u && s[j - 1u] == '\\'; j -= 1u)
                {
                    written += 1u;
                }
            }
        }
        else if (c == '#' || c == '$')
        {
            written += 1u;
        }
    }
    return written;
}

// The depfile of a unit whose object is obj_path: an explicit manifest destination, -MF's, or the object's path
// with its suffix replaced by .d.
BUSTER_WF_COLD static void wf_cli_dep_path_ex(const WfCli* cli, const char* obj_path, const char* explicit_path, char* out, uint32_t cap)
{
    if (explicit_path != NULL && explicit_path[0] != '\0')
    {
        (void)wf_str_put(out, cap, 0u, explicit_path, (uint32_t)strlen(explicit_path));
    }
    else if (cli->dep_path != NULL)
    {
        (void)wf_str_put(out, cap, 0u, cli->dep_path, (uint32_t)strlen(cli->dep_path));
    }
    else
    {
        const uint32_t len = (uint32_t)strlen(obj_path);
        uint32_t stem = len;
        uint32_t at = len;
        while (at > 0u && obj_path[at - 1u] != '/' && obj_path[at - 1u] != '.')
        {
            at -= 1u;
        }
        if (at > 0u && obj_path[at - 1u] == '.')
        {
            stem = at - 1u;
        }
        (void)wf_str_put(out, cap, wf_str_put(out, cap, 0u, obj_path, stem), ".d", 2u);
    }
}

BUSTER_WF_COLD static void wf_cli_dep_path(const WfCli* cli, const char* obj_path, char* out, uint32_t cap)
{
    wf_cli_dep_path_ex(cli, obj_path, NULL, out, cap);
}

// Entry fi of a unit's depfile list: 0 is the main file (in_len bytes), 1 to hdr_cache_count the files it entered,
// and the rest the files it lists unentered (dep_extra). Sets the path's length and whether -MMD leaves it out.
static inline const char* wf_cli_dep_entry(const WfEngine* eng, const char* in_file, uint32_t in_len, uint32_t fi, uint32_t* out_len, bool* out_sys)
{
    const char* result;
    if (fi == 0u)
    {
        result = in_file;
        *out_len = in_len;
        *out_sys = false;
    }
    else if (fi <= eng->hdr_cache_count)
    {
        const WfHdrCacheEntry* const ce = &eng->hdr_cache[fi - 1u];
        result = (const char*)(eng->src_arena + ce->path_off);
        *out_len = ce->path_len;
        *out_sys = ce->dep_sys;
    }
    else
    {
        const WfDepExtra* const de = &eng->dep->extra[fi - 1u - eng->hdr_cache_count];
        result = (const char*)(eng->src_arena + de->path_off);
        *out_len = de->path_len;
        *out_sys = de->sys != 0u;
    }
    return result;
}

#define BUSTER_WF_CLI_DEP_ENTRIES (1u + BUSTER_WF_MAX_HDR_CACHE + BUSTER_WF_MAX_DEP_EXTRA)
#define BUSTER_WF_CLI_DEP_SLOTS (BUSTER_WF_MAX_HDR_CACHE * 16u)
_Static_assert(BUSTER_WF_CLI_DEP_SLOTS >= 2u * BUSTER_WF_CLI_DEP_ENTRIES, "the depfile path set stays at most half full");

// The entries a depfile lists (a bit each) and the path set that finds repeats: slots hold (entry + 1) for the
// generation that wrote them, one generation a depfile.
typedef struct WfCliDepSet WfCliDepSet;
struct WfCliDepSet
{
    uint32_t gen;
    uint32_t slot_gen[BUSTER_WF_CLI_DEP_SLOTS];
    uint32_t slot_entry[BUSTER_WF_CLI_DEP_SLOTS];
    uint64_t listed[(BUSTER_WF_CLI_DEP_ENTRIES + 63u) / 64u];
};

static WfCliDepSet wf_cli_dep_set;

// A path's hash: CRC32-C over its 8-byte words, the last one zero-filled.
static inline uint32_t wf_cli_dep_hash(const char* p, uint32_t len)
{
    uint64_t h = len;
    uint32_t i = 0u;
    for (; i + 8u <= len; i += 8u)
    {
        uint64_t word;
        memcpy(&word, p + i, 8u);
        h = _mm_crc32_u64(h, word);
    }
    if (i < len)
    {
        uint64_t word = 0u;
        memcpy(&word, p + i, len - i);
        h = _mm_crc32_u64(h, word);
    }
    return (uint32_t)h;
}

// Marks the entries the depfile lists: each path once, at its first entry (the main file can recur among the entered
// files, and an unentered file among any), and under -MMD only a path one of its entries holds no system header, as
// clang lists a file one user inclusion enters. Uses a small L1-resident stack table when entry_count <= 256 so cold
// single-unit compiles and batches avoid faulting or scattering into the 128 KiB static table (#5826).
BUSTER_WF_COLD static uint64_t* wf_cli_dep_mark_listed(const WfCli* cli, const WfEngine* eng, const char* in_file, uint32_t in_len, uint32_t entry_count, uint64_t small_listed[4])
{
    uint64_t* listed = NULL;
    if (entry_count <= 256u)
    {
        uint16_t slots[512];
        memset(slots, 0, sizeof(slots));
        memset(small_listed, 0, ((size_t)entry_count + 63u) / 64u * sizeof(uint64_t));
        for (uint32_t fi = 0u; fi < entry_count; fi += 1u)
        {
            uint32_t flen = 0u;
            bool sys = false;
            const char* const fp = wf_cli_dep_entry(eng, in_file, in_len, fi, &flen, &sys);
            uint32_t slot = wf_cli_dep_hash(fp, flen) & 511u;
            bool repeat = false;
            bool placed = false;
            uint32_t first = fi;
            while (!repeat && !placed)
            {
                if (slots[slot] == 0u)
                {
                    slots[slot] = (uint16_t)(fi + 1u);
                    placed = true;
                }
                else
                {
                    uint32_t plen = 0u;
                    bool psys = false;
                    const char* const pp = wf_cli_dep_entry(eng, in_file, in_len, (uint32_t)slots[slot] - 1u, &plen, &psys);
                    repeat = plen == flen && memcmp(pp, fp, flen) == 0;
                    first = repeat ? (uint32_t)slots[slot] - 1u : fi;
                    slot = (slot + 1u) & 511u;
                }
            }
            const uint64_t bit = UINT64_C(1) << (first & 63u);
            if (!(cli->dep_user_only && sys) && (small_listed[first >> 6] & bit) == 0u)
            {
                small_listed[first >> 6] |= bit;
            }
        }
        listed = small_listed;
    }
    else
    {
        WfCliDepSet* const set = &wf_cli_dep_set;
        set->gen += 1u;
        if (set->gen == 0u)
        {
            memset(set->slot_gen, 0, sizeof(set->slot_gen));
            set->gen = 1u;
        }
        memset(set->listed, 0, ((size_t)entry_count + 63u) / 64u * sizeof(uint64_t));
        for (uint32_t fi = 0u; fi < entry_count; fi += 1u)
        {
            uint32_t flen = 0u;
            bool sys = false;
            const char* const fp = wf_cli_dep_entry(eng, in_file, in_len, fi, &flen, &sys);
            uint32_t slot = wf_cli_dep_hash(fp, flen) & (BUSTER_WF_CLI_DEP_SLOTS - 1u);
            bool repeat = false;
            bool placed = false;
            uint32_t first = fi;
            while (!repeat && !placed)
            {
                if (set->slot_gen[slot] != set->gen)
                {
                    set->slot_gen[slot] = set->gen;
                    set->slot_entry[slot] = fi + 1u;
                    placed = true;
                }
                else
                {
                    uint32_t plen = 0u;
                    bool psys = false;
                    const char* const pp = wf_cli_dep_entry(eng, in_file, in_len, set->slot_entry[slot] - 1u, &plen, &psys);
                    repeat = plen == flen && memcmp(pp, fp, flen) == 0;
                    first = repeat ? set->slot_entry[slot] - 1u : fi;
                    slot = (slot + 1u) & (BUSTER_WF_CLI_DEP_SLOTS - 1u);
                }
            }
            const uint64_t bit = UINT64_C(1) << (first & 63u);
            if (!(cli->dep_user_only && sys) && (set->listed[first >> 6] & bit) == 0u)
            {
                set->listed[first >> 6] |= bit;
            }
        }
        listed = set->listed;
    }
    return listed;
}

// Removes an output of a unit that failed if it is a regular file, as gcc and clang do. So special files such as /dev/null
// are left alone, and a name that leads to no file or to one that nobody can ask about. An input stays as well, and what may
// be one: a unit that failed has written to none, but its outputs may be named as one.
BUSTER_WF_COLD_END static void wf_cli_unlink_regular(const WfCli* cli, const char* path)
{
    struct stat st;
    bool stale = path != NULL && path[0] != '\0' && stat(path, &st) == 0 && S_ISREG(st.st_mode);
    for (uint32_t i = 0u; i < cli->in_count && stale; i += 1u)
    {
        stale = wf_is_file_cold(cli->in_files[i], &st) == WF_FILE_OTHER;
    }
    if (stale)
    {
        (void)unlink(path);
    }
}

// Removes the depfile of a unit that failed, so that no stale rule survives it (as gcc and clang do).
BUSTER_WF_COLD static void wf_cli_remove_depfile(const WfCli* cli, const char* obj_path)
{
    if (cli->dep_write)
    {
        char path[BUSTER_WF_CLI_PATH_MAX + 32u];
        wf_cli_dep_path(cli, obj_path, path, (uint32_t)sizeof(path));
        wf_cli_unlink_regular(cli, path);
    }
}

// Removes a unit's object after a failed compile or depfile write, so no stale or partial output survives.
BUSTER_WF_COLD static void wf_cli_remove_output(const WfCli* cli, const char* obj_path)
{
    if (obj_path != NULL && strcmp(obj_path, "-") != 0 && strcmp(obj_path, "/dev/null") != 0)
    {
        wf_cli_unlink_regular(cli, obj_path);
    }
}

// Removes the depfile and object of a unit that failed.
BUSTER_WF_COLD static void wf_cli_remove_failed_unit(const WfCli* cli, const char* obj_path)
{
    if (obj_path != NULL)
    {
        wf_cli_remove_depfile(cli, obj_path);
        wf_cli_remove_output(cli, obj_path);
    }
    else if (cli->dep_write && cli->dep_path != NULL)
    {
        wf_cli_unlink_regular(cli, cli->dep_path);
    }
}

// A failed single input before its output path is computed: removes its depfile and default or explicit object.
BUSTER_WF_COLD static void wf_cli_remove_failed_input(const WfCli* cli, const char* in_file, const char* out_path)
{
    char buf[1024];
    const char* dst = out_path;
    if (dst == NULL && in_file != NULL)
    {
        const char* slash = strrchr(in_file, '/');
        const char* base = slash != NULL ? slash + 1 : in_file;
        size_t blen = strlen(base);
        if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c')
        {
            blen -= 2u;
        }
        (void)wf_str_put(buf, (uint32_t)sizeof(buf), wf_str_put(buf, (uint32_t)sizeof(buf), 0u, base, (uint32_t)blen), ".o", 2u);
        dst = buf;
    }
    wf_cli_remove_failed_unit(cli, dst);
}

// Writes the make rule of a unit compiled into obj_path, before its object is published: its targets (-MT/-MQ, or the
// object), then the main file, each file the unit entered (-include files among them, in hdr_cache order) and each it
// lists unentered (dep_extra: __has_include hits, guard-skipped headers), once each. -MMD leaves out system headers
// (dep_sys: found in a system directory or entered from a system header). -MP adds a phony rule for each header.
// hdr_cache and dep_extra hold every such file, including those that a replayed variant stands for (its guard effects and
// its kept files, #5368).
//
// In-place contract (#5826): the rule is written directly into path without O_TRUNC and cut with ftruncate only if an
// existing regular depfile was longer (matching wf_write_elf_file). Opening path in place matches clang 23's link
// semantics: an existing symlink is followed and preserved (its target is updated), and a hard-linked depfile updates
// the shared inode rather than replacing the directory entry; manifest preflight still refuses symlink or hard-link
// aliases against inputs and other outputs. Unlike temp-file + rename, an in-place write is not atomic against an
// independent reader inspecting the depfile mid-write (a SIGKILL during write/ftruncate, or a multi-chunk flush, can
// leave a partly updated depfile visible, matching clang 23). Writing the depfile before wf_write_elf_file protects
// coordinated readers on non-mapped compiles (the object is not published until the depfile closes); direct-mapped
// single-unit compiles (wf_elf_map_begin_cold) already write through the object mapping while compiling, aborting and
// removing both files on compile or I/O failures. True when it was written.
BUSTER_WF_COLD static bool wf_cli_write_depfile_ex(const WfCli* cli, WfEngine* eng, const char* in_file, const char* obj_path, const char* explicit_path, const char* explicit_target)
{
    bool result = false;
    char path[BUSTER_WF_CLI_PATH_MAX + 32u];
    wf_cli_dep_path_ex(cli, obj_path, explicit_path, path, (uint32_t)sizeof(path));
    bool known = true;
    for (uint32_t hi = 0u; hi < eng->hdr_cache_count; hi += 1u)
    {
        known = known && eng->hdr_cache[hi].path_len != 0u;
    }
    const bool dep_ok = !eng->failed && (!eng->dep_track || eng->dep != NULL) && (eng->dep_extra_count == 0u || eng->dep != NULL);
    const bool one_target = explicit_target != NULL && explicit_target[0] != '\0';
    const uint32_t target_count = one_target ? 0u : cli->dep_target_count;
    if (!known || !dep_ok)
    {
        fprintf(stderr, "%s: error: cannot write depfile %s: %s\n", cli->tool, path,
                !known ? "a header has no recorded path" : "dependency metadata is incomplete");
    }
    else
    {
        char stack_buf[4096];
        WfCliDepWriter writer;
        writer.eng = eng;
        writer.path = path;
        writer.buf = eng->batch_mode ? wf_cli_dep_big_buf : stack_buf;
        writer.cap = eng->batch_mode ? (uint32_t)sizeof(wf_cli_dep_big_buf) : (uint32_t)sizeof(stack_buf);
        writer.used = 0u;
        writer.fd = -1;
        writer.opened = false;
        writer.is_fresh = false;
        writer.ok = true;
        writer.before_size = 0u;
        writer.total_written = 0u;
        WfCliDepWriter* const w = &writer;
        uint32_t columns = 0u;
        if (one_target)
        {
            columns = wf_cli_dep_escaped(w, explicit_target, (uint32_t)strlen(explicit_target), false);
        }
        else if (target_count == 0u)
        {
            columns = wf_cli_dep_escaped(w, obj_path, (uint32_t)strlen(obj_path), false);
        }
        bool have_target = false;
        for (uint32_t t = 0u; t < target_count; t += 1u)
        {
            const char* const target = cli->dep_targets[t];
            const uint32_t len = (uint32_t)strlen(target);
            if (!have_target && len == 0u)
            {
                continue;
            }
            if (have_target)
            {
                const uint32_t next_len = cli->dep_target_quoted[t] ? wf_cli_dep_escaped_len(target, len, false) : len;
                if (columns + next_len + 2u > BUSTER_WF_CLI_DEP_COLUMNS)
                {
                    wf_cli_dep_text(w, " \\\n  ", 5u);
                    columns = 2u;
                }
                else
                {
                    wf_cli_dep_byte(w, ' ');
                    columns += 1u;
                }
            }
            if (cli->dep_target_quoted[t])
            {
                columns += wf_cli_dep_escaped(w, target, len, false);
            }
            else
            {
                wf_cli_dep_text(w, target, len);
                columns += len;
            }
            have_target = true;
        }
        wf_cli_dep_byte(w, ':');
        columns += 1u;
        // The main file, the files the unit entered, then those it lists unentered (wf_cli_dep_entry), each once.
        const uint32_t entry_count = 1u + eng->hdr_cache_count + eng->dep_extra_count;
        const uint32_t in_len = (uint32_t)strlen(in_file);
        uint64_t small_listed[4];
        const uint64_t* const listed_bits = wf_cli_dep_mark_listed(cli, eng, in_file, in_len, entry_count, small_listed);
        const uint32_t pass_count = cli->dep_phony ? 2u : 1u;
        for (uint32_t pass = 0u; pass < pass_count; pass += 1u)
        {
            for (uint32_t fi = 0u; fi < entry_count; fi += 1u)
            {
                uint32_t flen = 0u;
                bool sys = false;
                const char* const fp = wf_cli_dep_entry(eng, in_file, in_len, fi, &flen, &sys);
                const bool listed = ((listed_bits[fi >> 6] >> (fi & 63u)) & 1u) != 0u;
                if (listed && pass == 0u)
                {
                    if (columns + flen + 3u > BUSTER_WF_CLI_DEP_COLUMNS)
                    {
                        wf_cli_dep_text(w, " \\\n ", 4u);
                        columns = 2u;
                    }
                    wf_cli_dep_byte(w, ' ');
                    (void)wf_cli_dep_escaped(w, fp, flen, true);
                    columns += flen + 1u;
                }
                else if (listed && fi != 0u && cli->dep_phony)
                {
                    (void)wf_cli_dep_escaped(w, fp, flen, true);
                    wf_cli_dep_text(w, ":\n", 2u);
                }
            }
            if (pass == 0u)
            {
                wf_cli_dep_byte(w, '\n');
            }
        }
        wf_cli_dep_flush(w);
        if (w->ok && !w->is_fresh)
        {
            const bool cut = w->before_size > w->total_written;
            if (cut && ftruncate(w->fd, (off_t)w->total_written) != 0)
            {
                struct stat st;
                if (fstat(w->fd, &st) != 0 || S_ISREG(st.st_mode))
                {
                    w->ok = false;
                }
            }
        }
        if (w->fd >= 0 && close(w->fd) != 0)
        {
            w->ok = false;
        }
        result = w->ok;
        if (!result)
        {
            fprintf(stderr, "%s: error: cannot write depfile %s\n", cli->tool, path);
        }
    }
    return result;
}

BUSTER_WF_COLD static bool wf_cli_write_depfile(const WfCli* cli, WfEngine* eng, const char* in_file, const char* obj_path)
{
    return wf_cli_write_depfile_ex(cli, eng, in_file, obj_path, NULL, NULL);
}

#if !BUSTER_WF_OPT || BUSTER_WF_OPT_CODEGEN
#include "cli_diagnostic.c"
#endif
#if !BUSTER_WF_OPT
#include "cli_manifest.c"
#endif
