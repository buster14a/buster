// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The fixture suites of src/samples/compiler that compile units and judge the refusal, the object or the program's
// output
// (#5992), which tests/compiler/gates.c includes. Run from the repository's root:
//   wf_gates --fixture SUITE BUSTER_WF_CC [CLANG [EXTRA]]
// SUITE is pragma, cond, attributes (EXTRA: a buster-ld, or a level for linkage.c alone), diag (EXTRA: the pairs' report), required, pptok, sema (EXTRA:
// the driver's level, -O2), errors, names, references or tables (EXTRA: a buster-opt), preamble, options or driver (EXTRA: a
// buster-wf), target, or values. The self gate starts each as a process of its own, so that they run at once and keep their logs.
// Each works in a temporary directory, prints FAIL lines and a summary, and exits 1 after a failure.
#include <elf.h>
#include <ftw.h>
#include <linux/magic.h>
#include <stdarg.h>
#include <sys/vfs.h>

#define BUSTER_WF_FX_COUNT(array) ((uint32_t)(sizeof(array) / sizeof((array)[0])))
// One child's time limit in seconds, unless a check has its own.
#define BUSTER_WF_FX_TIMEOUT 120u
#define BUSTER_WF_FX_PATH (PATH_MAX + 256)
// Runs a command, given as strings, in the directory CWD with both its streams to the file LOG; its exit status.
#define BUSTER_WF_FX_RUN(cwd, log, ...) wf_run_proc((char* const*)(const char* const[]){ __VA_ARGS__, NULL }, cwd, NULL, log, log, NULL, 0u, BUSTER_WF_FX_TIMEOUT)

typedef struct WfFx WfFx;
struct WfFx
{
    char repo[PATH_MAX];
    char cc[PATH_MAX];
    char clang[PATH_MAX];
    char extra[PATH_MAX];
    char out[PATH_MAX];
    // Every compile's and link's messages go to this file.
    char log[BUSTER_WF_FX_PATH];
    uint32_t bad;
    // A control's own failure is expected: it is counted, not printed.
    bool quiet;
};

// A unit both compilers must compile (no message), or both must refuse, buster-cc with the message.
typedef struct WfFxUnit WfFxUnit;
struct WfFxUnit
{
    const char* name;
    const char* message;
    const char* text;
};

typedef struct WfFxMalformed WfFxMalformed;
struct WfFxMalformed
{
    const char* unit;
    const char* option;
    const char* message;
};

// ---------------------------------------------------------------------------
// 1. The runner
// ---------------------------------------------------------------------------

__attribute__((format(printf, 2, 3))) static void wf_fx_fail(WfFx* fx, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    if (!fx->quiet)
    {
        printf("FAIL: ");
        vprintf(format, args);
        printf("\n");
    }
    va_end(args);
    fx->bad += 1u;
}

// PATH = the temporary directory's file of the formatted name.
__attribute__((format(printf, 3, 4))) static void wf_fx_out(const WfFx* fx, char path[static BUSTER_WF_FX_PATH], const char* format, ...)
{
    va_list args;
    const int n = snprintf(path, BUSTER_WF_FX_PATH, "%s/", fx->out);
    va_start(args, format);
    vsnprintf(path + n, BUSTER_WF_FX_PATH - (size_t)n, format, args);
    va_end(args);
}

// PATH = src/samples/compiler's file NAME.
static void wf_fx_in(const WfFx* fx, char path[static BUSTER_WF_FX_PATH], const char* name)
{
    snprintf(path, BUSTER_WF_FX_PATH, "%s/src/samples/compiler/%s", fx->repo, name);
}

static bool wf_fx_exited_refusing(int rc)
{
    // Past 125: the driver didn't start, crashed or ran out of time.
    return rc > 0 && rc < 126;
}

static void wf_fx_print_file(const char* path)
{
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1u, sizeof(buf), fp)) > 0u)
        {
            fwrite(buf, 1u, n, stdout);
        }
        fclose(fp);
    }
}

// The step must succeed: a failure is reported with the messages.
static bool wf_fx_need(WfFx* fx, int rc, const char* what)
{
    if (rc != 0)
    {
        wf_fx_fail(fx, "%s: exit %d:", what, rc);
        if (!fx->quiet)
        {
            wf_fx_print_file(fx->log);
        }
    }
    return rc == 0;
}

// Does every WORKERS-th item of some work, beginning with item WORKER. FX is its own, with its own log.
typedef void WfFxWork(WfFx* fx, const void* data, uint32_t worker, uint32_t workers);

// WORK in a process for each CPU. One that finds failures prints them, and counts as one failure here.
static void wf_fx_split(WfFx* fx, const char* what, WfFxWork* work, const void* data)
{
    const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    const uint32_t workers = cpus > 0 && cpus < 64 ? (uint32_t)cpus : 64u;
    pid_t pids[64];
    fflush(stdout);
    for (uint32_t w = 0u; w < workers; w += 1u)
    {
        pids[w] = wf_fork_worker();
        if (pids[w] == 0)
        {
            WfFx own = *fx;
            own.bad = 0u;
            wf_fx_out(&own, own.log, "worker-%u.txt", w);
            work(&own, data, w, workers);
            fflush(stdout);
            _exit(own.bad == 0u ? 0 : 1);
        }
    }
    for (uint32_t w = 0u; w < workers; w += 1u)
    {
        int status = 1;
        if (pids[w] < 0 || waitpid(pids[w], &status, 0) != pids[w] || status != 0)
        {
            wf_fx_fail(fx, "%s: worker %u of %u found failures", what, w + 1u, workers);
        }
    }
}

// Whether a line of the log holds FIRST and, after it, SECOND.
static bool wf_fx_log_line(const WfFx* fx, const char* first, const char* second)
{
    bool found = false;
    FILE* const fp = fopen(fx->log, "r");
    if (fp != NULL)
    {
        char line[8192];
        while (!found && fgets(line, sizeof(line), fp) != NULL)
        {
            const char* const at = strstr(line, first);
            found = at != NULL && strstr(at + strlen(first), second) != NULL;
        }
        fclose(fp);
    }
    return found;
}

static int wf_fx_remove_entry(const char* path, const struct stat* st, int kind, struct FTW* at)
{
    (void)st;
    (void)kind;
    (void)at;
    return remove(path);
}

// The absolute path of a program given by path, whose name stays (a driver finds its siblings by it); a bare name stays as
// it is, for PATH.
static bool wf_fx_program(const char* given, char path[static PATH_MAX])
{
    const char* const slash = strrchr(given, '/');
    bool ok;
    if (slash == NULL)
    {
        ok = snprintf(path, PATH_MAX, "%s", given) < PATH_MAX;
    }
    else
    {
        char dir[PATH_MAX], real[PATH_MAX];
        ok = snprintf(dir, sizeof(dir), "%.*s", (int)(slash - given) + 1, given) < (int)sizeof(dir) && realpath(dir, real) != NULL &&
             snprintf(path, PATH_MAX, "%s%s", real, slash) < PATH_MAX;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 2. What an object holds
// ---------------------------------------------------------------------------

typedef enum WfFxView WfFxView;
enum WfFxView
{
    WF_FX_NAMES,      // every symbol but sections' and files': defined or not, name
    WF_FX_SYMBOLS,    // the global and weak ones: ifunc or not, binding, visibility, defined or not, name
    WF_FX_OBJECTS,    // the same without functions: size, type, binding, visibility, defined or not, name
    WF_FX_SECTIONS,   // sections.c's own: name, type, flags
    WF_FX_TEXT_ALIGN, // .text's alignment
    WF_FX_ZERO_SIZES, // the sizes of .bss and .tbss, where the object has them
    WF_FX_FUNCTIONS,  // fn_align.c's functions in an executable: start and end address
    WF_FX_KINDS,      // every symbol but sections' and files': name, and nm's letter for its section and binding
    WF_FX_SIZES,      // every defined symbol but sections', files' and .L ones: name, size
    WF_FX_RELOCATIONS, // each relocation section: its name; each relocation: the section's name, type, symbol or its section
    WF_FX_TABLE,      // each symbol whose address code reads from the global offset table, once
    WF_FX_DEFINED,    // every defined STT_FUNC symbol: name
    WF_FX_IMPORTS,    // every undefined symbol of the dynamic symbol table: name, without its version
    WF_FX_TEXT_ADDR,  // every defined STT_FUNC symbol: zero-padded hex st_value and name, sorted by offset
};

typedef struct WfFxLines WfFxLines;
struct WfFxLines
{
    char** line;
    uint32_t count;
    uint32_t capacity;
    bool ok;
};

__attribute__((format(printf, 2, 3))) static void wf_fx_add(WfFxLines* lines, const char* format, ...)
{
    char* text = NULL;
    va_list args;
    va_start(args, format);
    const int n = vasprintf(&text, format, args);
    va_end(args);
    if (lines->count == lines->capacity)
    {
        const uint32_t capacity = lines->capacity * 2u + 64u;
        char** const grown = realloc(lines->line, capacity * sizeof(*grown));
        if (grown != NULL)
        {
            lines->line = grown;
            lines->capacity = capacity;
        }
    }
    if (n >= 0 && lines->count < lines->capacity)
    {
        lines->line[lines->count] = text;
        lines->count += 1u;
    }
    else
    {
        if (n >= 0)
        {
            free(text);
        }
        lines->ok = false;
    }
}

static void wf_fx_free(WfFxLines* lines)
{
    for (uint32_t i = 0u; i < lines->count; i += 1u)
    {
        free(lines->line[i]);
    }
    free(lines->line);
    memset(lines, 0, sizeof(*lines));
}

static void wf_fx_sort(WfFxLines* lines)
{
    if (lines->count > 0u)
    {
        qsort(lines->line, lines->count, sizeof(*lines->line), wf_cmp_strptr);
    }
}

// The string at OFFSET of the string table, or NULL where it doesn't end inside the file.
static const char* wf_fx_string(const uint8_t* file, size_t size, const Elf64_Shdr* table, uint64_t offset)
{
    const char* result = NULL;
    if (table->sh_offset <= size && table->sh_size <= size - table->sh_offset && offset < table->sh_size &&
        memchr(file + table->sh_offset + offset, 0, table->sh_size - offset) != NULL)
    {
        result = (const char*)file + table->sh_offset + offset;
    }
    return result;
}

static bool wf_fx_own_section(const char* name)
{
    return strstr(name, "init_array") != NULL || strstr(name, "fini_array") != NULL || strncmp(name, "as_", 3u) == 0 || strncmp(name, ".relaas_", 8u) == 0 ||
           strncmp(name, ".bss.as_", 8u) == 0 || strncmp(name, ".rodata.as_", 11u) == 0;
}

// nm's letter for a symbol: U, or T, B, D or R (W and V where weak), in lower case where it is local.
static char wf_fx_kind(const Elf64_Sym* sym, const Elf64_Shdr* sections, uint32_t section_count)
{
    char kind = 'A';
    const uint32_t bind = ELF64_ST_BIND(sym->st_info);
    if (sym->st_shndx == SHN_UNDEF)
    {
        kind = 'U';
    }
    else if (bind == STB_WEAK)
    {
        kind = ELF64_ST_TYPE(sym->st_info) == STT_OBJECT ? 'V' : 'W';
    }
    else if (sym->st_shndx < section_count)
    {
        const Elf64_Shdr* const section = &sections[sym->st_shndx];
        if ((section->sh_flags & SHF_EXECINSTR) != 0u)
        {
            kind = 'T';
        }
        else if (section->sh_type == SHT_NOBITS)
        {
            kind = 'B';
        }
        else
        {
            kind = (section->sh_flags & SHF_WRITE) != 0u ? 'D' : 'R';
        }
    }
    return bind == STB_LOCAL && kind != 'U' ? (char)(kind - 'A' + 'a') : kind;
}

static void wf_fx_view_symbol(WfFxLines* lines, WfFxView view, const Elf64_Sym* sym, const char* name, const Elf64_Shdr* sections, uint32_t section_count)
{
    const uint32_t bind = ELF64_ST_BIND(sym->st_info);
    const uint32_t type = ELF64_ST_TYPE(sym->st_info);
    const uint32_t visibility = ELF64_ST_VISIBILITY(sym->st_other);
    const char* const where = sym->st_shndx == SHN_UNDEF ? "UND" : "DEF";
    static const char* const binds[3] = { "LOCAL", "GLOBAL", "WEAK" };
    static const char* const visibilities[4] = { "DEFAULT", "INTERNAL", "HIDDEN", "PROTECTED" };
    const char* const bind_name = bind < 3u ? binds[bind] : "OTHER";
    if (view == WF_FX_NAMES && type != STT_SECTION && type != STT_FILE)
    {
        wf_fx_add(lines, "%s %s", where, name);
    }
    else if (view == WF_FX_KINDS && type != STT_SECTION && type != STT_FILE)
    {
        wf_fx_add(lines, "%s %c", name, wf_fx_kind(sym, sections, section_count));
    }
    else if (view == WF_FX_SIZES && type != STT_SECTION && type != STT_FILE && sym->st_shndx != SHN_UNDEF && strncmp(name, ".L", 2u) != 0)
    {
        wf_fx_add(lines, "%s %" PRIu64, name, (uint64_t)sym->st_size);
    }
    else if (view == WF_FX_SYMBOLS && bind != STB_LOCAL)
    {
        wf_fx_add(lines, "%s %s %s %s %s", type == STT_GNU_IFUNC ? "IFUNC" : "-", bind_name, visibilities[visibility], where, name);
    }
    else if (view == WF_FX_OBJECTS && bind != STB_LOCAL && type != STT_FUNC)
    {
        wf_fx_add(lines, "%" PRIu64 " type %u %s %s %s %s", (uint64_t)sym->st_size, type, bind_name, visibilities[visibility], where, name);
    }
    else if (view == WF_FX_FUNCTIONS && type == STT_FUNC && strncmp(name, "fa_", 3u) == 0)
    {
        wf_fx_add(lines, "%" PRIx64 " %" PRIx64, (uint64_t)sym->st_value, (uint64_t)(sym->st_value + sym->st_size));
    }
    else if (view == WF_FX_DEFINED && type == STT_FUNC && sym->st_shndx != SHN_UNDEF)
    {
        wf_fx_add(lines, "%s", name);
    }
    else if (view == WF_FX_IMPORTS && sym->st_shndx == SHN_UNDEF)
    {
        wf_fx_add(lines, "%s", name);
    }
    else if (view == WF_FX_TEXT_ADDR && type == STT_FUNC && sym->st_shndx != SHN_UNDEF)
    {
        wf_fx_add(lines, "%016" PRIx64 " %s", (uint64_t)sym->st_value, name);
    }
}

static bool wf_fx_has_line(const WfFxLines* lines, const char* text)
{
    bool found = false;
    for (uint32_t i = 0u; i < lines->count && !found; i += 1u)
    {
        found = strcmp(lines->line[i], text) == 0;
    }
    return found;
}

static void wf_fx_view_relocations(WfFxLines* lines, WfFxView view, const uint8_t* file, size_t size, const Elf64_Ehdr* header, const Elf64_Shdr* sections, const Elf64_Shdr* section)
{
    const Elf64_Shdr* const names = &sections[header->e_shstrndx];
    const char* const name = wf_fx_string(file, size, names, section->sh_name);
    const Elf64_Shdr* const symbols = section->sh_link < header->e_shnum ? &sections[section->sh_link] : NULL;
    lines->ok = name != NULL && symbols != NULL && symbols->sh_link < header->e_shnum && section->sh_offset <= size && section->sh_size <= size - section->sh_offset && symbols->sh_offset <= size &&
                symbols->sh_size <= size - symbols->sh_offset;
    if (lines->ok && view == WF_FX_RELOCATIONS)
    {
        wf_fx_add(lines, "%s", name);
    }
    for (uint64_t i = 0u; lines->ok && i < section->sh_size / sizeof(Elf64_Rela); i += 1u)
    {
        Elf64_Rela rela;
        Elf64_Sym sym;
        memcpy(&rela, file + section->sh_offset + i * sizeof(rela), sizeof(rela));
        const uint64_t index = ELF64_R_SYM(rela.r_info);
        lines->ok = index < symbols->sh_size / sizeof(sym);
        if (lines->ok)
        {
            memcpy(&sym, file + symbols->sh_offset + index * sizeof(sym), sizeof(sym));
            const char* symbol = wf_fx_string(file, size, &sections[symbols->sh_link], sym.st_name);
            if (ELF64_ST_TYPE(sym.st_info) == STT_SECTION && sym.st_shndx < header->e_shnum)
            {
                symbol = wf_fx_string(file, size, names, sections[sym.st_shndx].sh_name);
            }
            const uint32_t type = (uint32_t)ELF64_R_TYPE(rela.r_info);
            const bool table = type == R_X86_64_GOTPCREL || type == R_X86_64_GOTPCRELX || type == R_X86_64_REX_GOTPCRELX;
            lines->ok = symbol != NULL;
            if (lines->ok && view == WF_FX_RELOCATIONS)
            {
                wf_fx_add(lines, "%s %u %s", name, type, symbol);
            }
            else if (lines->ok && table && !wf_fx_has_line(lines, symbol))
            {
                wf_fx_add(lines, "%s", symbol);
            }
        }
    }
}

static void wf_fx_view_file(WfFxLines* lines, WfFxView view, const uint8_t* file, size_t size)
{
    Elf64_Ehdr header;
    memcpy(&header, file, sizeof(header));
    lines->ok = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_shentsize == sizeof(Elf64_Shdr) &&
                header.e_shoff <= size && header.e_shnum <= (size - header.e_shoff) / sizeof(Elf64_Shdr) && header.e_shstrndx < header.e_shnum;
    Elf64_Shdr* const sections = lines->ok ? malloc(header.e_shnum * sizeof(*sections)) : NULL;
    lines->ok = sections != NULL;
    if (lines->ok)
    {
        memcpy(sections, file + header.e_shoff, header.e_shnum * sizeof(*sections));
    }
    for (uint32_t s = 0u; s < header.e_shnum && lines->ok; s += 1u)
    {
        const Elf64_Shdr* const section = &sections[s];
        if (view == WF_FX_SECTIONS || view == WF_FX_TEXT_ALIGN || view == WF_FX_ZERO_SIZES)
        {
            const char* const name = wf_fx_string(file, size, &sections[header.e_shstrndx], section->sh_name);
            if (name == NULL)
            {
                lines->ok = false;
            }
            else if (view == WF_FX_SECTIONS && wf_fx_own_section(name))
            {
                wf_fx_add(lines, "%s type %#x flags %#" PRIx64, name, section->sh_type, (uint64_t)section->sh_flags);
            }
            else if (view == WF_FX_TEXT_ALIGN && strcmp(name, ".text") == 0)
            {
                wf_fx_add(lines, "%" PRIu64, (uint64_t)section->sh_addralign);
            }
            else if (view == WF_FX_ZERO_SIZES && (strcmp(name, ".bss") == 0 || strcmp(name, ".tbss") == 0))
            {
                wf_fx_add(lines, "%s %" PRIu64, name, (uint64_t)section->sh_size);
            }
        }
        else if (view == WF_FX_RELOCATIONS || view == WF_FX_TABLE)
        {
            if (section->sh_type == SHT_RELA)
            {
                wf_fx_view_relocations(lines, view, file, size, &header, sections, section);
            }
        }
        else if (section->sh_type == (view == WF_FX_IMPORTS ? SHT_DYNSYM : SHT_SYMTAB))
        {
            lines->ok = section->sh_link < header.e_shnum && section->sh_offset <= size && section->sh_size <= size - section->sh_offset;
            for (uint64_t i = 0u; lines->ok && i < section->sh_size / sizeof(Elf64_Sym); i += 1u)
            {
                Elf64_Sym sym;
                memcpy(&sym, file + section->sh_offset + i * sizeof(sym), sizeof(sym));
                const char* const name = wf_fx_string(file, size, &sections[section->sh_link], sym.st_name);
                if (name == NULL)
                {
                    lines->ok = false;
                }
                else if (name[0] != '\0')
                {
                    wf_fx_view_symbol(lines, view, &sym, name, sections, header.e_shnum);
                }
            }
        }
    }
    free(sections);
}

// The view of the ELF file at PATH, a sorted line an item. `ok` is false where the file can't be read or isn't well formed.
static WfFxLines wf_fx_view(const char* path, WfFxView view)
{
    WfFxLines lines = { 0 };
    struct stat st;
    const int fd = open(path, O_RDONLY);
    if (fd >= 0 && fstat(fd, &st) == 0 && (size_t)st.st_size >= sizeof(Elf64_Ehdr))
    {
        uint8_t* const file = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (file != MAP_FAILED)
        {
            wf_fx_view_file(&lines, view, file, (size_t)st.st_size);
            munmap(file, (size_t)st.st_size);
        }
    }
    if (fd >= 0)
    {
        close(fd);
    }
    wf_fx_sort(&lines);
    return lines;
}

// Whether the sorted lines are the same; prints those that only one side has where PRINT.
static bool wf_fx_same_lines(const WfFxLines* want, const WfFxLines* got, bool print)
{
    bool same = want->ok && got->ok;
    uint32_t w = 0u;
    uint32_t g = 0u;
    while (w < want->count || g < got->count)
    {
        const int order = w == want->count ? 1 : g == got->count ? -1 : strcmp(want->line[w], got->line[g]);
        if (order != 0)
        {
            same = false;
            if (print)
            {
                printf("%s %s\n", order < 0 ? "<" : ">", order < 0 ? want->line[w] : got->line[g]);
            }
        }
        w += order <= 0 ? 1u : 0u;
        g += order >= 0 ? 1u : 0u;
    }
    return same;
}

// The two objects must have the same view, and one that holds something.
static void wf_fx_same_view(WfFx* fx, const char* unit, const char* clang_object, const char* object, WfFxView view, const char* what)
{
    WfFxLines want = wf_fx_view(clang_object, view);
    WfFxLines got = wf_fx_view(object, view);
    if (want.count == 0u || !wf_fx_same_lines(&want, &got, false))
    {
        wf_fx_fail(fx, "%s: %s differ from clang's (clang <, wavefront >)%s", unit, what, want.ok && got.ok ? ":" : ": an object is missing or malformed");
        (void)wf_fx_same_lines(&want, &got, true);
    }
    wf_fx_free(&want);
    wf_fx_free(&got);
}

// .text's alignment, 0 without one.
static uint64_t wf_fx_text_align(const char* object)
{
    WfFxLines lines = wf_fx_view(object, WF_FX_TEXT_ALIGN);
    const uint64_t align = lines.ok && lines.count == 1u ? strtoull(lines.line[0], NULL, 10) : 0u;
    wf_fx_free(&lines);
    return align;
}

// ---------------------------------------------------------------------------
// 3. Checks the suites share
// ---------------------------------------------------------------------------

// Two programs that fail alike or both run out of time can leave identical empty files.
static bool wf_fx_results_agree(int want_rc, const char* want, int got_rc, const char* got)
{
    return want_rc == 0 && got_rc == 0 && wf_files_equal(want, got);
}

// Runs the two programs, with their output to WANT and GOT.
static bool wf_fx_programs_agree(const char* want_exe, const char* want, int* want_rc, const char* got_exe, const char* got, int* got_rc)
{
    *want_rc = BUSTER_WF_FX_RUN(NULL, want, want_exe);
    *got_rc = BUSTER_WF_FX_RUN(NULL, got, got_exe);
    return wf_fx_results_agree(*want_rc, want, *got_rc, got);
}

// The comparison's control: true agrees with itself, and false, which fails and prints the same as itself, does not.
static void wf_fx_program_control(WfFx* fx)
{
    char want[BUSTER_WF_FX_PATH], got[BUSTER_WF_FX_PATH];
    int want_rc;
    int got_rc;
    wf_fx_out(fx, want, "want.txt");
    wf_fx_out(fx, got, "got.txt");
    if (!wf_fx_programs_agree("true", want, &want_rc, "true", got, &got_rc) || wf_fx_programs_agree("false", want, &want_rc, "false", got, &got_rc) ||
        want_rc != 1 || got_rc != 1 || wf_fx_results_agree(128 + SIGALRM, want, 128 + SIGALRM, got))
    {
        wf_fx_fail(fx, "the program comparison's control: only the two successful runs should agree");
    }
}

// Links the harness's object with clang's and with the wavefront object by GNU ld in link MODE, and compares the two programs.
static void wf_fx_same_program_as(WfFx* fx, const char* mode, const char* unit, const char* main_object, const char* clang_object, const char* object)
{
    char want[BUSTER_WF_FX_PATH], got[BUSTER_WF_FX_PATH], want_exe[BUSTER_WF_FX_PATH], got_exe[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, want, "want.txt");
    wf_fx_out(fx, got, "got.txt");
    wf_fx_out(fx, want_exe, "want");
    wf_fx_out(fx, got_exe, "got");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-fuse-ld=bfd", mode, main_object, clang_object, "-o", want_exe), "linking clang's objects") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-fuse-ld=bfd", mode, main_object, object, "-o", got_exe), unit))
    {
        int want_rc;
        int got_rc;
        if (!wf_fx_programs_agree(want_exe, want, &want_rc, got_exe, got, &got_rc))
        {
            wf_fx_fail(fx, "%s: the program exits %d and the reference %d, not both 0, or they differ; the reference prints, then the program:", unit, got_rc, want_rc);
            wf_fx_print_file(want);
            printf("---\n");
            wf_fx_print_file(got);
        }
    }
}

static void wf_fx_same_program(WfFx* fx, const char* unit, const char* main_object, const char* clang_object, const char* object)
{
    wf_fx_same_program_as(fx, "-no-pie", unit, main_object, clang_object, object);
}

// Each unit must be refused with a diagnostic that holds one of the words, and leave no object. LEVEL is "" or an option more.
static void wf_fx_refused(WfFx* fx, const char* level, const char* const* units, uint32_t count, const char* const* words, uint32_t word_count)
{
    char src[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "refuse.c");
    wf_fx_out(fx, obj, "refuse.o");
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        char text[4096];
        const int n = snprintf(text, sizeof(text), "%s\n", units[i]);
        const bool written = n < (int)sizeof(text) && wf_write_text(src, text);
        (void)unlink(obj);
        const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", src, "-o", obj, level[0] != '\0' ? level : NULL);
        bool named = false;
        for (uint32_t w = 0u; w < word_count; w += 1u)
        {
            named = named || wf_file_has(fx->log, words[w]);
        }
        if (!written || !wf_fx_exited_refusing(rc) || !named || wf_path_exists(obj))
        {
            wf_fx_fail(fx, "refused unit %u: exit %d%s%s:\n%s", i + 1u, rc, named ? "" : ", without its diagnostic", wf_path_exists(obj) ? ", an object" : "", units[i]);
        }
    }
}

// ---------------------------------------------------------------------------
// 4. pragma: pragmas that change the object (#5303)
// ---------------------------------------------------------------------------

// #pragma weak after a declaration (where clang's result depends on what it had emitted), in a body too, whose parameter or
// local of the name clang gives it to (#6139), weak NAME = ALIAS, a weak static, _Pragma("weak ...") and
// _Pragma("GCC visibility ...") in an expression, an unmatched GCC visibility pop, redefine_extname, ms_struct on, clang
// section and clang attribute.
static const char* const wf_fx_pragma_refused[] = {
    "int pw_x = 3;\n#pragma weak pw_x",
    "int pw_h(void);\n#pragma weak pw_h",
    "int pw_z = 1;\n#pragma weak pw_alias = pw_z",
    "#pragma weak pw_s\nstatic int pw_s(void) { return 1; }\nint pw_t(void) { return pw_s(); }",
    "int pw_e = 1 _Pragma(\"weak pw_r\") + 2;",
    "int pw_ve = 1 _Pragma(\"GCC visibility push(hidden)\") + 2;",
    "#pragma GCC visibility pop",
    "#pragma redefine_extname pw_old pw_new\nint pw_old(void);",
    "#pragma ms_struct on\nstruct pw_m { char c; int i : 3; };",
    "#pragma clang section bss = \"pw_bss\"\nint pw_c;",
    "#pragma clang attribute push (__attribute__((cold)), apply_to = function)\nvoid pw_f(void) {}\n#pragma clang attribute pop",
    "int pw_b(void) { int pw_q = 1;\n#pragma weak pw_q\nreturn pw_q; }\nint pw_q = 2;",
    "int pw_b(int pw_q) {\n#pragma weak pw_q\nreturn pw_q; }\nint pw_q = 2;",
    "static inline int pw_b(int pw_q) {\n#pragma weak pw_q\nreturn pw_q; }\nint pw_q = 2;",
    "int pw_b(void) { extern int pw_q; int r = pw_q;\n#pragma weak pw_q\nreturn r; }\nint pw_q = 2;",
};

// body.c twice with weak.c between them, in a batch at several tile targets: each object equals the unit's alone at the default
// target, so a body's pragmas, those of the inline ones that are kept back included, reach neither the next unit nor take effect
// twice where names that they made weak are declared later (#6139).
static void wf_fx_pragma_batch(WfFx* fx, const char* level)
{
    static const char* const units[3] = { "body", "weak", "body" };
    static const char* const targets[5] = { NULL, "16", "33", "64", "1024" };
    char src[3][64], path[BUSTER_WF_FX_PATH], batch[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, batch, "batch");
    bool ok = wf_mkdir_p(batch);
    for (uint32_t u = 0u; u < 3u && ok; u += 1u)
    {
        char name[128], from[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH];
        snprintf(name, sizeof(name), "pragma/%s.c", units[u]);
        wf_fx_in(fx, from, name);
        snprintf(src[u], sizeof(src[u]), "../pb_%u.c", u);
        wf_fx_out(fx, path, "pb_%u.c", u);
        wf_fx_out(fx, object, "pb_%u.o", u);
        ok = wf_fx_need(fx, wf_copy_file(from, path) ? 0 : 1, "copying a pragma unit") &&
             wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", path, "-o", object, level), "pragma batch: a unit alone");
    }
    for (uint32_t t = 0u; t < BUSTER_WF_FX_COUNT(targets) && ok; t += 1u)
    {
        char what[64];
        snprintf(what, sizeof(what), "pragma batch at tile target %s", targets[t] != NULL ? targets[t] : "default");
        for (uint32_t u = 0u; u < 3u; u += 1u)
        {
            wf_fx_out(fx, path, "batch/pb_%u.o", u);
            (void)unlink(path);
        }
        // The level is NULL for buster-cc and ends the list, so the target stands before it.
        const int rc = targets[t] == NULL ? BUSTER_WF_FX_RUN(batch, fx->log, fx->cc, "-c", src[0], src[1], src[2], level)
                                          : BUSTER_WF_FX_RUN(batch, fx->log, fx->cc, "-c", "--tile-target", targets[t], src[0], src[1], src[2], level);
        wf_fx_need(fx, rc, what);
        for (uint32_t u = 0u; u < 3u; u += 1u)
        {
            char alone[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, path, "batch/pb_%u.o", u);
            wf_fx_out(fx, alone, "pb_%u.o", u);
            if (!wf_files_equal(alone, path))
            {
                wf_fx_fail(fx, "%s: unit %u, %s.c, differs from the unit compiled alone", what, u, units[u]);
            }
        }
    }
}

// weak.c and visibility.c: #pragma weak, _Pragma("weak ..."), #pragma GCC visibility push/pop (hidden, protected, internal,
// default; nested) before declarations and definitions give clang's symbols (binding, visibility, defined or not), and
// the program linked with each wavefront object prints clang's value. visibility_negative.c checks that malformed or
// unknown visibility pragmas are ignored as clang ignores them, leaving the stack and symbols unchanged, in #pragma and
// _Pragma forms. body.c has its pragmas in function bodies (#6124, #6139). With a LEVEL for the optimizer visibility.c is left
// out: the optimizer gives an undefined function that is redeclared hidden after its use gcc's visibility, not clang's.
static void wf_fx_pragma(WfFx* fx, const char* level)
{
    const bool optimized = level[0] != '\0';
    const char* const units[4] = { "weak", "body", "visibility_negative", "visibility" };
    const uint32_t unit_count = optimized ? 3u : 4u;
    wf_fx_program_control(fx);
    char clang_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH], main_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, clang_o, "clang.o");
    wf_fx_out(fx, wf_o, "wf.o");
    wf_fx_out(fx, main_o, "main.o");
    for (uint32_t i = 0u; i < unit_count; i += 1u)
    {
        char name[128], src[BUSTER_WF_FX_PATH], main_c[BUSTER_WF_FX_PATH];
        snprintf(name, sizeof(name), "pragma/%s.c", units[i]);
        wf_fx_in(fx, src, name);
        snprintf(name, sizeof(name), "pragma/%s_main.c", units[i]);
        wf_fx_in(fx, main_c, name);
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-w", "-c", src, "-o", clang_o), units[i]) &&
            wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", src, "-o", wf_o, optimized ? level : NULL), units[i]))
        {
            wf_fx_same_view(fx, units[i], clang_o, wf_o, WF_FX_SYMBOLS, "symbols");
            if (i != 2u && wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", main_c, "-o", main_o), "the harness"))
            {
                wf_fx_same_program(fx, units[i], main_o, clang_o, wf_o);
            }
        }
    }
    wf_fx_pragma_batch(fx, optimized ? level : NULL);
    static const char* const words[2] = { "pragma", "_Pragma" };
    const uint32_t refused = BUSTER_WF_FX_COUNT(wf_fx_pragma_refused);
    wf_fx_refused(fx, level, wf_fx_pragma_refused, refused, words, 2u);
    printf("pragma fixtures: %u failures (weak.c, body.c%s and visibility_negative.c against clang, a batch at 5 tile targets, %u refused units)\n", fx->bad, optimized ? "" : ", visibility.c", refused);
}

// ---------------------------------------------------------------------------
// 5. cond: conditional-inclusion structure per physical file (#5294, C17 6.10.1)
// ---------------------------------------------------------------------------

// Each fails under clang and under buster-cc, which names the error and writes no object: #endif/#else/#elif without
// #if, a file that ends inside a conditional (active or skipped), #else or #elif after #else (taken, skipped, and nested
// in a skipped group), and the same per header: a header may not close, or leave open, a level its includer opened; a
// guarded header is checked on its first, full, entry, also when its guard is predefined so that only the skip sees it;
// the repeated #else 63, 64, 69 and 99 levels into a skip, at and past the skip's 64-bit mask; a guarded header left open,
// included twice. gen/ is written at run time.
static const WfFxMalformed wf_fx_malformed[] = {
    { "endif_without_if.c", NULL, "#endif without #if" },
    { "else_without_if.c", NULL, "#else without #if" },
    { "elif_without_if.c", NULL, "#elif without #if" },
    { "open_active.c", NULL, "unterminated conditional directive" },
    { "open_skipped.c", NULL, "unterminated conditional directive" },
    { "open_after_chain.c", NULL, "unterminated conditional directive" },
    { "elif_after_else.c", NULL, "#elif after #else" },
    { "else_after_else.c", NULL, "#else after #else" },
    { "else_after_else_taken.c", NULL, "#else after #else" },
    { "elif_after_else_skipped.c", NULL, "#elif after #else" },
    { "nested_else_after_else.c", NULL, "#else after #else" },
    { "nested_elif_after_else.c", NULL, "#elif after #else" },
    { "nested_else_after_taken.c", NULL, "#else after #else" },
    { "hdr_endif.c", NULL, "#endif without #if" },
    { "hdr_else.c", NULL, "#else without #if" },
    { "hdr_elif.c", NULL, "#elif without #if" },
    { "hdr_open.c", NULL, "unterminated conditional directive" },
    { "hdr_open_skipped.c", NULL, "unterminated conditional directive" },
    { "hdr_guard_extra.c", NULL, "#endif without #if" },
    { "hdr_guard_else.c", NULL, "#else after #else" },
    { "hdr_guard_else.c", "-DPREDEF_H", "#else after #else" },
    { "gen/deep63_else_after_else.c", NULL, "#else after #else" },
    { "gen/deep64_else_after_else.c", NULL, "#else after #else" },
    { "gen/deep69_else_after_else.c", NULL, "#else after #else" },
    { "gen/deep99_elif_after_else.c", NULL, "#elif after #else" },
    { "hdr_open_twice.c", NULL, "unterminated conditional directive" },
};

// gen/NAME: #if 0, then DEPTH nested #if 1, the repeated directives DEPTH levels into the skip, and the #endifs.
static bool wf_fx_write_deep(const WfFx* fx, const char* name, uint32_t depth, const char* directives)
{
    char path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "gen/%s", name);
    FILE* const fp = fopen(path, "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        fputs("#if 0\n", fp);
        for (uint32_t i = 0u; i < depth; i += 1u)
        {
            fputs("#if 1\n", fp);
        }
        fputs(directives, fp);
        for (uint32_t i = 0u; i < depth; i += 1u)
        {
            fputs("#endif\n", fp);
        }
        fputs("#endif\nint x;\n", fp);
        ok = fclose(fp) == 0;
    }
    return ok;
}

// gen/good_deep.c: 100 levels in a skip with #elif and #else at each, beside 60 live levels, alternately #if 0/#elif 1 and
// #ifdef/#else, each live level defining a symbol.
static bool wf_fx_write_good_deep(const WfFx* fx)
{
    char path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "gen/good_deep.c");
    FILE* const fp = fopen(path, "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        fputs("#if 0\n", fp);
        for (uint32_t i = 0u; i < 100u; i += 1u)
        {
            fprintf(fp, "#if A%u\n#elif B%u\n#else\n", i, i);
        }
        for (uint32_t i = 0u; i < 100u; i += 1u)
        {
            fputs("#endif\n", fp);
        }
        fputs("#elif 1\n", fp);
        for (uint32_t i = 0u; i < 60u; i += 1u)
        {
            if (i % 2u == 0u)
            {
                fprintf(fp, "#if 0\nint deep_dead_%u;\n#elif 1\nint deep_live_%u;\n", i, i);
            }
            else
            {
                fprintf(fp, "#ifdef NOT_DEFINED_%u\nint deep_dead_%u;\n#else\nint deep_live_%u;\n", i, i, i);
            }
        }
        for (uint32_t i = 60u; i > 0u; i -= 1u)
        {
            if ((i - 1u) % 2u == 0u)
            {
                fprintf(fp, "#else\nint deep_never_%u;\n#endif\n", i - 1u);
            }
            else
            {
                fputs("#endif\n", fp);
            }
        }
        fputs("#else\nint never;\n#endif\nint good_deep;\n", fp);
        ok = fclose(fp) == 0;
    }
    return ok;
}

// gen/good_skip.c, or good_skip_crlf.c with lines that end in CR LF: groups that hold comments, quotes, splices and
// digraphs around the directives that a skip must see or pass over, each behind 0 to 63 bytes of text, so that every
// construct crosses a 64-byte block (#5264). Per shift: a comment holding directives; "/*" in a literal, behind // and
// behind an apostrophe; directives behind comments; /*/ and */*; spliced comment delimiters; a digraph; a comment behind a
// quoted quote; a spliced //; //, a literal and a directive continued onto a directive; several markers with blanks
// of different lengths, including a run longer than a block and a splice in a name.
static bool wf_fx_write_good_skip(const WfFx* fx, bool crlf)
{
    // In a group's text, @ stands for the shift's text.
    static const char* const groups[] = {
        "@ /* text\n#endif\n#else\n * text */\n",
        "@ \"/*\"\n",
        "@ // text /* text\n",
        "@ it's /* text\n",
        "@\n/* text */ #if 1\n/* text */ /**/ #endif\n  /* two\nlines */ # else\n",
        "@ /*/ #endif\n#else\n*/ /**//* #else\n#endif\n*/\n#else\n",
        "@ /\\\n* text\n#endif\n*\\\n/\n",
        "@\n%: else\n",
        "@ '\"' /* text\n#endif\n*/\n",
        "@ /\\\n/ text /* text\n",
        "@ // text \\\n#endif\n",
        "@ \"text \\\n#endif\"\n\"text \\\n/* text\"\n",
        "@\n#define A 1 \\\n#endif\n",
        ("@\n#  define M # #\t x\n% :endif\n#\t if 1\n#   el\\\nse\n#\tendif\n"
        "#                                                                \t  elif 1\n"),
    };
    char path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "gen/%s", crlf ? "good_skip_crlf.c" : "good_skip.c");
    FILE* const fp = fopen(path, "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        for (uint32_t shift = 0u; shift < 64u; shift += 1u)
        {
            for (uint32_t g = 0u; g < BUSTER_WF_FX_COUNT(groups); g += 1u)
            {
                char text[512];
                // The groups e, f, h and n hold their own #else or true #elif.
                const bool own_else = g == 4u || g == 5u || g == 7u || g == 13u;
                snprintf(text, sizeof(text), "#if 0\n%s%sint skip_%c_%u;\n#endif\n", groups[g], own_else ? "" : "#else\n", (char)('a' + g), shift);
                for (const char* c = text; *c != '\0'; c += 1)
                {
                    if (*c == '@')
                    {
                        fprintf(fp, "%.*s", (int)shift, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
                    }
                    else
                    {
                        if (*c == '\n' && crlf)
                        {
                            fputc('\r', fp);
                        }
                        fputc(*c, fp);
                    }
                }
            }
        }
        ok = fclose(fp) == 0;
    }
    return ok;
}

// gen/good_long.c: skipped groups that hold 600,000 directives inside one comment, and 300,000 lines `#/**/define`, which only
// a skip that looks back over the same text again and again takes long for.
static bool wf_fx_write_good_long(const WfFx* fx)
{
    char path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "gen/good_long.c");
    FILE* const fp = fopen(path, "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        fputs("#if 0\n/* commented-out code:\n", fp);
        for (uint32_t i = 0u; i < 300000u; i += 1u)
        {
            fputs("#if defined(A)\nint a = 1; // text\n#endif\n", fp);
        }
        fputs("*/\n#else\nint long_a;\n#endif\n#if 0\n", fp);
        for (uint32_t i = 0u; i < 300000u; i += 1u)
        {
            fputs("#/**/define A\n", fp);
        }
        fputs("#else\nint long_b;\n#endif\n", fp);
        ok = fclose(fp) == 0;
    }
    return ok;
}

static void wf_fx_cond_malformed(WfFx* fx)
{
    char clang_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, clang_o, "clang.o");
    wf_fx_out(fx, wf_o, "wf.o");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_fx_malformed); i += 1u)
    {
        const WfFxMalformed* const c = &wf_fx_malformed[i];
        const char* const option = c->option != NULL ? c->option : "";
        char src[BUSTER_WF_FX_PATH];
        if (strncmp(c->unit, "gen/", 4u) == 0)
        {
            wf_fx_out(fx, src, "%s", c->unit);
        }
        else
        {
            char name[128];
            snprintf(name, sizeof(name), "cond/%s", c->unit);
            wf_fx_in(fx, src, name);
        }
        // The option is last: where there is none, its NULL ends the arguments.
        if (!wf_fx_exited_refusing(BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", src, "-o", clang_o, c->option)))
        {
            wf_fx_fail(fx, "clang doesn't refuse %s %s (the case is not malformed)", c->unit, option);
        }
        (void)unlink(wf_o);
        const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", src, "-o", wf_o, c->option);
        if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, c->message) || wf_path_exists(wf_o))
        {
            wf_fx_fail(fx, "%s %s: not refused with \"%s\" and no object (exit %d):", c->unit, option, c->message, rc);
            wf_fx_print_file(fx->log);
        }
    }
}

// good.c's valid conditionals (chains, nested skipped groups, guarded, dispatch and balanced headers included several times)
// give clang's symbols alone and in a batch, whose second good.c replays its headers; a batch stops at its malformed unit,
// after valid units that recorded headers.
static void wf_fx_cond_batches(WfFx* fx)
{
    char good[BUSTER_WF_FX_PATH], twice[BUSTER_WF_FX_PATH], extra[BUSTER_WF_FX_PATH], here[BUSTER_WF_FX_PATH], include[BUSTER_WF_FX_PATH + 2];
    char clang_o[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH], again[BUSTER_WF_FX_PATH], dir[3][BUSTER_WF_FX_PATH];
    wf_fx_in(fx, here, "cond");
    wf_fx_in(fx, good, "cond/good.c");
    wf_fx_in(fx, twice, "cond/hdr_open_twice.c");
    wf_fx_in(fx, extra, "cond/hdr_guard_extra.c");
    snprintf(include, sizeof(include), "-I%s", here);
    wf_fx_out(fx, clang_o, "good-clang.o");
    wf_fx_out(fx, dir[0], "alone");
    wf_fx_out(fx, dir[1], "batch");
    wf_fx_out(fx, dir[2], "stop");
    wf_fx_out(fx, again, "batch/again.c");
    const bool made = wf_mkdir_p(dir[0]) && wf_mkdir_p(dir[1]) && wf_mkdir_p(dir[2]) && wf_copy_file(good, again);
    wf_fx_need(fx, made ? 0 : 1, "writing the batches");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", good, "-o", clang_o), "clang's good.c"))
    {
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(dir[0], fx->log, fx->cc, "-c", good), "good.c alone"))
        {
            wf_fx_out(fx, object, "alone/good.o");
            wf_fx_same_view(fx, "good.c alone", clang_o, object, WF_FX_NAMES, "symbols");
        }
        if (wf_fx_need(fx, BUSTER_WF_FX_RUN(dir[1], fx->log, fx->cc, "-c", include, good, "again.c"), "good.c in a batch"))
        {
            wf_fx_out(fx, object, "batch/good.o");
            wf_fx_same_view(fx, "good.c in a batch, first", clang_o, object, WF_FX_NAMES, "symbols");
            wf_fx_out(fx, object, "batch/again.o");
            wf_fx_same_view(fx, "good.c in a batch, second", clang_o, object, WF_FX_NAMES, "symbols");
        }
    }
    int rc = BUSTER_WF_FX_RUN(dir[2], fx->log, fx->cc, "-c", good, extra, good);
    if (!wf_fx_exited_refusing(rc) || !wf_fx_log_line(fx, "hdr_guard_extra.c", "#endif without #if"))
    {
        wf_fx_fail(fx, "a batch with hdr_guard_extra.c: exit %d, or it doesn't name the unit:", rc);
        wf_fx_print_file(fx->log);
    }
    // The header left open, in a batch, where headers are recorded and replayed.
    rc = BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-c", good, twice);
    wf_fx_out(fx, object, "hdr_open_twice.o");
    const bool named = wf_fx_log_line(fx, "hdr_open_twice.c", "unterminated conditional directive") || wf_fx_log_line(fx, "open_guarded.h", "unterminated conditional directive");
    if (!wf_fx_exited_refusing(rc) || !named || wf_path_exists(object))
    {
        wf_fx_fail(fx, "a batch with hdr_open_twice.c: exit %d, or it doesn't name the unit, or it left an object:", rc);
        wf_fx_print_file(fx->log);
    }
}

// Trailing tokens after #ifdef/#ifndef (#6761): ordinary GNU mode keeps accepting them, strict C17 mode refuses
// them outside system headers, legal comments/splices and skipped groups/prefixes pass, and include-guard /
// conditional-header caches do not bypass the diagnostic.
static void wf_fx_cond_trailing(WfFx* fx)
{
    static const struct
    {
        const char* rel;
        const char* text;
    } files[] = {
        { "trail/usr/bad_guard.h", "#ifndef BAD_G trailing\n#define BAD_G\nint bad_g = 1;\n#endif\n" },
        { "trail/usr/bad_wrap.h", "#ifdef OUTER trailing\n#ifdef INNER\nint bad_w = 1;\n#endif\n#endif\n" },
        { "trail/sys/sys_trail.h", "#ifdef SYS_KEY trailing\nint sys_k = 1;\n#endif\n#ifndef SYS_GUARD extra\n#define SYS_GUARD\nint sys_g = 2;\n#endif\n" },
        { "trail/sys/redef.h", "#define REDEF_M 1\n#define REDEF_M 2\nint redef_v(void);\n" },
        { "trail/gnu_ok.c", "#define KEY 1\n#ifdef KEY trailing\nint a = 1;\n#endif\n#ifndef KEY trailing\nint b = 2;\n#endif\n" },
        { "trail/skip_ok.c",
          "#if 0\n#ifdef KEY trailing\n#ifndef KEY2 extra\n#endif\n#endif\n#ifdef\\\nx KEY\n#ifdef\\u00e9 KEY\n#endif\n"
          "#define K 1\n#ifdef /*a*/ K /*b*/ // c\nint ok1 = 1;\n#endif\n"
          "#ifdef K \\\n/* ok */\nint ok2 = 2;\n#endif\n" },
        { "trail/use_sys.c", "#include <sys_trail.h>\nint u_sys = 1;\n" },
        { "trail/use_usr_q.c", "#include \"sys_trail.h\"\nint u_uq = 1;\n" },
        { "trail/use_sys_usr.c", "#include <sys_trail.h>\n#include \"sys_trail.h\"\nint u_su = 1;\n" },
        { "trail/use_usr_sys.c", "#include \"sys_trail.h\"\n#include <sys_trail.h>\nint u_us = 1;\n" },
        { "trail/redef_sys.c", "#include <redef.h>\nint rs = 1;\n" },
        { "trail/redef_usr.c", "#include \"redef.h\"\nint ru = 1;\n" },
        { "trail/redef_sys_usr.c", "#include <redef.h>\n#include \"redef.h\"\nint rsu = 1;\n" },
        { "trail/use_guard_predef.c", "#define BAD_G 1\n#include \"bad_guard.h\"\nint u_gp = 1;\n" },
        { "trail/use_guard_twice.c", "#include \"bad_guard.h\"\n#include \"bad_guard.h\"\nint u_gt = 1;\n" },
        { "trail/use_wrap.c", "#include \"bad_wrap.h\"\n#include \"bad_wrap.h\"\nint u_w = 1;\n" },
    };
    char usr[BUSTER_WF_FX_PATH], sys[BUSTER_WF_FX_PATH];
    char inc_u[BUSTER_WF_FX_PATH + 2], obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, usr, "trail/usr");
    wf_fx_out(fx, sys, "trail/sys");
    snprintf(inc_u, sizeof(inc_u), "-I%s", usr);
    wf_fx_out(fx, obj, "trail/out.o");
    bool ok = wf_mkdir_p(usr) && wf_mkdir_p(sys);
    for (uint32_t i = 0u; ok && i < BUSTER_WF_FX_COUNT(files); i += 1u)
    {
        char dst[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, dst, "%s", files[i].rel);
        ok = wf_write_text(dst, files[i].text);
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing trail/"))
    {
        char p[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, p, "trail/gnu_ok.c");
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=gnu17", "-c", p, "-o", obj), "trail/gnu_ok.c -std=gnu17");
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-w", "-c", p, "-o", obj), "trail/gnu_ok.c -std=c17 -w");
        (void)unlink(obj);
        int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-c", p, "-o", obj);
        if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, "extra tokens at end of #ifdef directive") || wf_path_exists(obj))
        {
            wf_fx_fail(fx, "trail/gnu_ok.c -std=c17: expected refusal with extra tokens diagnostic (exit %d)", rc);
        }
        wf_fx_out(fx, p, "trail/skip_ok.c");
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-c", p, "-o", obj), "trail/skip_ok.c -std=c17");
        wf_fx_out(fx, p, "trail/use_sys.c");
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-isystem", sys, "-c", p, "-o", obj), "trail/use_sys.c -isystem");
        // Same header via -I (user header) must be refused under -std=c17, and accepted with -w.
        char inc_sys_as_usr[BUSTER_WF_FX_PATH + 2];
        snprintf(inc_sys_as_usr, sizeof(inc_sys_as_usr), "-I%s", sys);
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-w", inc_sys_as_usr, "-c", p, "-o", obj), "trail/use_sys.c -I -w");
        (void)unlink(obj);
        rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", inc_sys_as_usr, "-c", p, "-o", obj);
        if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, "extra tokens at end of #ifdef directive") || wf_path_exists(obj))
        {
            wf_fx_fail(fx, "trail/use_sys.c -I: expected refusal as user header under -std=c17 (exit %d)", rc);
        }
        // Guard and conditional-wrapper headers with trailing tokens must be refused under -std=c17 (and accepted in -std=gnu17).
        static const struct
        {
            const char* file;
            const char* msg;
        } hdr_cases[] = {
            { "trail/use_guard_predef.c", "extra tokens at end of #ifndef directive" },
            { "trail/use_guard_twice.c", "extra tokens at end of #ifndef directive" },
            { "trail/use_wrap.c", "extra tokens at end of #ifdef directive" },
        };
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(hdr_cases); i += 1u)
        {
            wf_fx_out(fx, p, "%s", hdr_cases[i].file);
            wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=gnu17", inc_u, "-c", p, "-o", obj), hdr_cases[i].file);
            (void)unlink(obj);
            rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", inc_u, "-c", p, "-o", obj);
            if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, hdr_cases[i].msg) || wf_path_exists(obj))
            {
                wf_fx_fail(fx, "%s -std=c17: expected refusal with \"%s\" (exit %d)", hdr_cases[i].file, hdr_cases[i].msg, rc);
            }
        }
        // One header included from both a system dir (-isystem) and a user dir (-iquote), with and without -w,
        // in one unit and in a 1-lane batch: match clang -std=c17 -pedantic-errors and keep BUSTER_WF_HV_IN_SYS
        // separate from -w so macro redefinition in a user include is never masked by a system variant (#6761).
        char bdir[BUSTER_WF_FX_PATH], cl_obj[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, bdir, "trail/batch");
        wf_fx_out(fx, cl_obj, "trail/cl.o");
        if (wf_fx_need(fx, wf_mkdir_p(bdir) ? 0 : 1, "mkdir trail/batch"))
        {
            static const char* const one_unit[2] = { "trail/use_sys_usr.c", "trail/use_usr_sys.c" };
            for (uint32_t i = 0u; i < 2u; i += 1u)
            {
                wf_fx_out(fx, p, "%s", one_unit[i]);
                const int cl_strict = BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-pedantic-errors", "-iquote", sys, "-isystem", sys, "-c", p, "-o", cl_obj);
                const int cl_nowarn = BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-pedantic-errors", "-w", "-iquote", sys, "-isystem", sys, "-c", p, "-o", cl_obj);
                (void)unlink(obj);
                const int wf_strict = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-iquote", sys, "-isystem", sys, "-c", p, "-o", obj);
                const int wf_nowarn = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-w", "-iquote", sys, "-isystem", sys, "-c", p, "-o", obj);
                if (!wf_fx_exited_refusing(cl_strict) || !wf_fx_exited_refusing(wf_strict) || cl_nowarn != 0 || wf_nowarn != 0)
                {
                    wf_fx_fail(fx, "%s sys+usr parity failed (clang %d/%d, wf %d/%d)", one_unit[i], cl_strict, cl_nowarn, wf_strict, wf_nowarn);
                }
            }
            char ps[BUSTER_WF_FX_PATH], pu[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, ps, "trail/use_sys.c");
            wf_fx_out(fx, pu, "trail/use_usr_q.c");
            for (uint32_t ord = 0u; ord < 2u; ord += 1u)
            {
                const char* const u0 = ord == 0u ? ps : pu;
                const char* const u1 = ord == 0u ? pu : ps;
                const int wf_bs = BUSTER_WF_FX_RUN(bdir, fx->log, fx->cc, "-std=c17", "-iquote", sys, "-isystem", sys, "-c", u0, u1);
                const int wf_bw = BUSTER_WF_FX_RUN(bdir, fx->log, fx->cc, "-std=c17", "-w", "-iquote", sys, "-isystem", sys, "-c", u0, u1);
                if (!wf_fx_exited_refusing(wf_bs) || wf_bw != 0)
                {
                    wf_fx_fail(fx, "trail batch ord=%u failed (strict=%d, -w=%d)", ord, wf_bs, wf_bw);
                }
            }
            // Macro redefinition header: system include succeeds, user include refuses in one unit and batch even with -w.
            wf_fx_out(fx, ps, "trail/redef_sys.c");
            wf_fx_out(fx, pu, "trail/redef_usr.c");
            wf_fx_out(fx, p, "trail/redef_sys_usr.c");
            const int rs_ok = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-w", "-iquote", sys, "-isystem", sys, "-c", ps, "-o", obj);
            const int rsu_no = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-w", "-iquote", sys, "-isystem", sys, "-c", p, "-o", obj);
            const int rb_no = BUSTER_WF_FX_RUN(bdir, fx->log, fx->cc, "-std=c17", "-w", "-iquote", sys, "-isystem", sys, "-c", ps, pu);
            if (rs_ok != 0 || !wf_fx_exited_refusing(rsu_no) || !wf_fx_exited_refusing(rb_no))
            {
                wf_fx_fail(fx, "redef sys/usr -w isolation failed (sys=%d, sys+usr=%d, batch=%d)", rs_ok, rsu_no, rb_no);
            }
        }
    }
}

static void wf_fx_cond(WfFx* fx)
{
    static const char* const units[4] = { "good_deep", "good_skip", "good_skip_crlf", "good_long" };
    char gen[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, gen, "gen");
    const bool written = wf_mkdir_p(gen) && wf_fx_write_deep(fx, "deep63_else_after_else.c", 63u, "#else\n#else\n") &&
                         wf_fx_write_deep(fx, "deep64_else_after_else.c", 64u, "#else\n#else\n") && wf_fx_write_deep(fx, "deep69_else_after_else.c", 69u, "#else\n#else\n") &&
                         wf_fx_write_deep(fx, "deep99_elif_after_else.c", 99u, "#elif 1\n#else\n#elif 0\n") && wf_fx_write_good_deep(fx) && wf_fx_write_good_skip(fx, false) &&
                         wf_fx_write_good_skip(fx, true) && wf_fx_write_good_long(fx);
    if (wf_fx_need(fx, written ? 0 : 1, "writing gen/"))
    {
        wf_fx_cond_malformed(fx);
        wf_fx_cond_trailing(fx);
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            char src[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, src, "gen/%s.c", units[i]);
            wf_fx_out(fx, clang_o, "%s-clang.o", units[i]);
            wf_fx_out(fx, wf_o, "%s-wf.o", units[i]);
            char* const av[] = { fx->cc, "-c", src, "-o", wf_o, NULL };
            // Within 10 seconds: good_long.c's limit.
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-w", "-c", src, "-o", clang_o), units[i]) &&
                wf_fx_need(fx, wf_run_proc(av, NULL, NULL, fx->log, fx->log, NULL, 0u, 10u), units[i]))
            {
                wf_fx_same_view(fx, units[i], clang_o, wf_o, WF_FX_NAMES, "symbols");
            }
        }
        wf_fx_cond_batches(fx);
    }
    printf("cond fixtures: %u failures (%u malformed units, good.c alone and in batches)\n", fx->bad, BUSTER_WF_FX_COUNT(wf_fx_malformed));
}

// ---------------------------------------------------------------------------
// 6. attributes: linkage, layout and calling convention (#5572)
// ---------------------------------------------------------------------------
// The value fixtures attr_cleanup.c and attr_init.c (src/samples/compiler/values) run the rest.

// ms_abi and vectorcall, vector and mismatched modes, a function's section, a weak local, ifunc and alias without a
// target or a definition, cleanup in the forms the engine doesn't have, target_clones, naked, bad attribute arguments,
// aliases of functions, thread-locals and renamed objects, and a function's alignment raised after its definition.
static const char* const wf_fx_attribute_refused[] = {
    "__attribute__((ms_abi)) int ar_ms(int a, int b);\nint ar_call(void) { return ar_ms(1, 2); }",
    "int ar_vc(double a) __attribute__((vectorcall));",
    "typedef float ar_sf __attribute__((mode(SF)));",
    "typedef double ar_v __attribute__((mode(V2SI)));",
    "int ar_mv __attribute__((mode(QI)));",
    "typedef float ar_fm __attribute__((mode(DI)));",
    "__attribute__((section(\"ar_text\"))) int ar_fn(void) { return 1; }",
    "__attribute__((section(\".text.ar_hot\"))) int ar_hot(void) { return 1; }",
    "static int ar_ws __attribute__((weak));\nint *ar_p(void) { return &ar_ws; }",
    "int ar_if(void) __attribute__((ifunc(\"ar_missing\")));",
    "void ar_f(int *p);\nint ar_g(void) { static int s __attribute__((cleanup(ar_f))) = 1; return s; }",
    "void ar_f(int *p);\nint ar_g(int n) { int t = 0; for (int i __attribute__((cleanup(ar_f))) = 0; i < n; i++) t += i; return t; }",
    "void ar_f(int *p);\nint ar_g(void *l) { int x __attribute__((cleanup(ar_f))) = 1; goto *l; }",
    "int ar_tc(void) __attribute__((target_clones(\"avx2\", \"default\")));",
    "__attribute__((naked)) void ar_naked(void) {}",
    "__attribute__((visibility(\"public\"))) int ar_vis;",
    "__attribute__((section(5))) int ar_sn;",
    "extern int ar_a;\nextern int ar_b __attribute__((alias(\"ar_a\")));\nint ar_g(void) { return ar_b; }",
    "extern int ar_b __attribute__((alias(\"ar_missing\")));",
    "int ar_a = 1;\nint ar_b __attribute__((alias(\"ar_a\")));",
    "int ar_a = 1;\nextern int ar_b __attribute__((alias(\"ar_a\"))) = 2;",
    "int ar_a = 1;\nextern int ar_b __attribute__((alias(\"ar_a\")));\nint ar_b = 2;",
    "int ar_a, ar_c;\nextern int ar_b __attribute__((alias(\"ar_a\")));\nextern int ar_b __attribute__((alias(\"ar_c\")));",
    "extern int ar_b __attribute__((alias(\"ar_c\")));\nextern int ar_c __attribute__((alias(\"ar_b\")));",
    "int ar_f(void) { return 1; }\nextern int ar_b __attribute__((alias(\"ar_f\")));",
    "int ar_f(void) { return 1; }\nextern int (*ar_b)(void) __attribute__((alias(\"ar_f\")));",
    "__thread int ar_a;\nextern int ar_b __attribute__((alias(\"ar_a\")));",
    "int ar_a;\nextern __thread int ar_b __attribute__((alias(\"ar_a\")));",
    "int ar_a __asm__(\"ar_z\") = 1;\nextern int ar_b __attribute__((alias(\"ar_a\")));",
    "int ar_p(void) { return 1; }\nint ar_late(void) { return 2; }\nint ar_late(void) __attribute__((aligned(256)));",
    "int ar_p(void) { return 1; }\nint ar_t(void) { return 2; }\nint ar_al(void) __attribute__((alias(\"ar_t\"), aligned(256)));",
    "int ar_p(void) { return 1; }\nint ar_self(void) { int ar_self(void) __attribute__((aligned(256))); return 2; }",
};

// alias.c's objects declared with `alias` (#5855) have clang's symbols (and sizes), and the program linked with
// alias_main.c, compiled by either compiler, prints clang's values.
static void wf_fx_alias_pairs(WfFx* fx)
{
    // By compiler (clang, buster-cc) and unit (alias, alias_main).
    char object[2][2][BUSTER_WF_FX_PATH];
    bool ok = true;
    for (uint32_t i = 0u; i < 4u && ok; i += 1u)
    {
        char src[BUSTER_WF_FX_PATH];
        const uint32_t wf = i / 2u;
        const uint32_t unit = i % 2u;
        wf_fx_in(fx, src, unit == 0u ? "attributes/alias.c" : "attributes/alias_main.c");
        wf_fx_out(fx, object[wf][unit], "alias%u.%s.o", unit, wf == 0u ? "clang" : "wf");
        ok = wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, wf == 0u ? fx->clang : fx->cc, "-c", src, "-o", object[wf][unit], wf == 0u ? "-std=c17" : NULL), src);
    }
    if (ok)
    {
        wf_fx_same_view(fx, "alias.c", object[0][0], object[1][0], WF_FX_OBJECTS, "symbols");
        wf_fx_same_program(fx, "alias.c (wavefront), alias_main.c (clang)", object[0][1], object[0][0], object[1][0]);
        wf_fx_same_program(fx, "alias.c (clang), alias_main.c (wavefront)", object[0][0], object[0][1], object[1][1]);
        wf_fx_same_program(fx, "alias.c and alias_main.c (wavefront)", object[1][0], object[0][1], object[1][1]);
    }
}

// Aliases in a unit and in a shared preamble (big enough to pool), then the same names without them: each object of the
// batch equals the unit's alone, with the preamble pool and without it.
static void wf_fx_alias_batch(WfFx* fx)
{
    static const char* const units[6] = { "ah_1", "an_1", "ah_2", "ah_3", "an_2", "an_3" };
    char path[BUSTER_WF_FX_PATH], one[BUSTER_WF_FX_PATH], batch[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, one, "one");
    wf_fx_out(fx, batch, "batch");
    bool ok = wf_mkdir_p(one) && wf_mkdir_p(batch);
    for (uint32_t alias = 0u; alias < 2u && ok; alias += 1u)
    {
        wf_fx_out(fx, path, "%s", alias != 0u ? "ah_alias.h" : "ah_plain.h");
        FILE* const fp = fopen(path, "wb");
        ok = fp != NULL;
        for (uint32_t i = 0u; i < 200u && ok; i += 1u)
        {
            fprintf(fp, "typedef struct ah_%u { int a, b[%u]; } ah_%u;\n", i, i + 1u, i);
        }
        if (ok && alias != 0u)
        {
            fputs("extern int ah_b __attribute__((alias(\"ah_a\"))); extern int ah_c __attribute__((weak, alias(\"ah_a\")));\n", fp);
        }
        ok = ok && fclose(fp) == 0;
    }
    for (uint32_t i = 1u; i <= 3u && ok; i += 1u)
    {
        char text[512];
        snprintf(text, sizeof(text), "#include \"ah_alias.h\"\nstatic int ah_a = %u;\nint ah_f%u(void) { ah_b += 1; return ah_a; }\nint *ah_p%u = &ah_b;\n", i, i, i);
        wf_fx_out(fx, path, "ah_%u.c", i);
        ok = wf_write_text(path, text);
        snprintf(text, sizeof(text), "#include \"ah_plain.h\"\nextern int ah_a;\nint ah_b = %u;\nextern int ah_c;\nint ah_g%u(void) { return ah_a + ah_b + ah_c; }\n", i, i);
        wf_fx_out(fx, path, "an_%u.c", i);
        ok = ok && wf_write_text(path, text);
    }
    wf_fx_need(fx, ok ? 0 : 1, "writing the alias batch");
    char src[6][64];
    for (uint32_t u = 0u; u < 6u && ok; u += 1u)
    {
        char object[64];
        snprintf(src[u], sizeof(src[u]), "%s.c", units[u]);
        snprintf(object, sizeof(object), "one/%s.o", units[u]);
        ok = wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->cc, "-c", src[u], "-o", object), "alias batch: a unit alone");
        snprintf(src[u], sizeof(src[u]), "../%s.c", units[u]);
    }
    for (uint32_t pool = 0u; pool < 2u && ok; pool += 1u)
    {
        const char* const what = pool == 0u ? "alias batch" : "alias batch (--no-preamble-pool)";
        for (uint32_t u = 0u; u < 6u; u += 1u)
        {
            wf_fx_out(fx, path, "batch/%s.o", units[u]);
            (void)unlink(path);
        }
        wf_fx_need(fx, BUSTER_WF_FX_RUN(batch, fx->log, fx->cc, "-c", "--preamble-stats", src[0], src[1], src[2], src[3], src[4], src[5], pool == 0u ? NULL : "--no-preamble-pool"), what);
        for (uint32_t u = 0u; u < 6u; u += 1u)
        {
            char alone[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, path, "batch/%s.o", units[u]);
            wf_fx_out(fx, alone, "one/%s.o", units[u]);
            if (!wf_files_equal(alone, path))
            {
                wf_fx_fail(fx, "%s: %s.c differs from the unit compiled alone", what, units[u]);
            }
        }
    }
    if (ok)
    {
        wf_fx_out(fx, path, "batch/an_1.o");
        WfFxLines names = wf_fx_view(path, WF_FX_NAMES);
        bool undefined = false;
        for (uint32_t i = 0u; i < names.count; i += 1u)
        {
            undefined = undefined || strcmp(names.line[i], "UND ah_c") == 0;
        }
        if (!undefined)
        {
            wf_fx_fail(fx, "alias batch: an_1.c's ah_c isn't undefined: it has the alias of the unit before it");
        }
        wf_fx_free(&names);
    }
}

// The .eh_frame records' address ranges, by readelf's reading of them, as wf_fx_view's WF_FX_FUNCTIONS lines are.
static WfFxLines wf_fx_frames(const WfFx* fx, const char* exe)
{
    WfFxLines lines = { 0 };
    char out[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, out, "frames.txt");
    lines.ok = BUSTER_WF_FX_RUN(NULL, out, "readelf", "-wF", exe) == 0;
    FILE* const fp = fopen(out, "r");
    if (fp != NULL)
    {
        char line[1024];
        while (fgets(line, sizeof(line), fp) != NULL)
        {
            const char* const range = strstr(line, " FDE ") != NULL ? strstr(line, " pc=") : NULL;
            uint64_t start;
            uint64_t end;
            if (range != NULL && sscanf(range, " pc=%" SCNx64 "..%" SCNx64, &start, &end) == 2)
            {
                wf_fx_add(&lines, "%" PRIx64 " %" PRIx64, start, end);
            }
        }
        fclose(fp);
    }
    wf_fx_sort(&lines);
    return lines;
}

// Every function of the executable must have an .eh_frame record of its range: no linker relaxes or reorders here.
static void wf_fx_check_frames(WfFx* fx, const char* exe, const char* linker)
{
    WfFxLines functions = wf_fx_view(exe, WF_FX_FUNCTIONS);
    WfFxLines frames = wf_fx_frames(fx, exe);
    if (!functions.ok || !frames.ok || functions.count == 0u)
    {
        wf_fx_fail(fx, "fn_align.c linked with %s: no functions, or no .eh_frame to read", linker);
    }
    uint32_t missing = 0u;
    const char* first = NULL;
    for (uint32_t i = 0u; i < functions.count && frames.ok; i += 1u)
    {
        if (frames.count == 0u || bsearch(&functions.line[i], frames.line, frames.count, sizeof(*frames.line), wf_cmp_strptr) == NULL)
        {
            first = missing == 0u ? functions.line[i] : first;
            missing += 1u;
        }
    }
    if (missing != 0u)
    {
        wf_fx_fail(fx, "fn_align.c linked with %s: %u of %u functions have no .eh_frame record of their range, the first %s", linker, missing, functions.count, first);
    }
    wf_fx_free(&functions);
    wf_fx_free(&frames);
}

// Copies fn_align's output, with the two lines where clang -O0 is not the reference: of an aligned function typedef it
// reports the alignment and does not place the function by it, or drops both for one declared in a block; the engine
// keeps its 64. Each line is a name, the alignment, the misplacement and the value.
static bool wf_fx_align_want(const char* from, const char* to)
{
    FILE* const in = fopen(from, "r");
    FILE* const out = fopen(to, "w");
    uint32_t replaced = 0u;
    if (in != NULL && out != NULL)
    {
        char line[1024];
        while (fgets(line, sizeof(line), in) != NULL)
        {
            char name[64];
            unsigned align;
            unsigned off;
            int rest = 0;
            if (sscanf(line, "%63s %u %u %n", name, &align, &off, &rest) == 3 && rest > 0 && (strcmp(name, "fa_typedef") == 0 || strcmp(name, "fa_inner4") == 0))
            {
                fprintf(out, "%s 64 0 %s", name, line + rest);
                replaced += 1u;
            }
            else
            {
                fputs(line, out);
            }
        }
    }
    bool ok = in != NULL && out != NULL && replaced == 2u;
    if (in != NULL)
    {
        fclose(in);
    }
    if (out != NULL)
    {
        ok = fclose(out) == 0 && ok;
    }
    return ok;
}

// fn_align.c's functions (#5861), linked with GNU ld and with the buster-ld given, have clang's `__alignof__` and results
// and stand at multiples of it; .text's own alignment is clang's, every tile target gives one object, and every function
// has its .eh_frame record.
static void wf_fx_fn_align(WfFx* fx)
{
    static const char* const tiles[8] = { "16", "17", "24", "33", "48", "64", "80", "4096" };
    char src[BUSTER_WF_FX_PATH], main_c[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], main_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH], tile_o[BUSTER_WF_FX_PATH];
    char exe[BUSTER_WF_FX_PATH], printed[BUSTER_WF_FX_PATH], want[BUSTER_WF_FX_PATH], got[BUSTER_WF_FX_PATH];
    wf_fx_in(fx, src, "attributes/fn_align.c");
    wf_fx_in(fx, main_c, "attributes/fn_align_main.c");
    wf_fx_out(fx, clang_o, "fa_clang.o");
    wf_fx_out(fx, main_o, "fa_main.o");
    wf_fx_out(fx, wf_o, "fa.o");
    wf_fx_out(fx, tile_o, "fa_tile.o");
    wf_fx_out(fx, exe, "fa");
    wf_fx_out(fx, printed, "fa_printed.txt");
    wf_fx_out(fx, want, "fa_want.txt");
    wf_fx_out(fx, got, "fa_got.txt");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-w", "-c", src, "-o", clang_o), "clang's fn_align.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", main_c, "-o", main_o), "fn_align_main.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-no-pie", main_o, clang_o, "-o", exe), "linking clang's fn_align.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", src, "-o", wf_o), "fn_align.c"))
    {
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, printed, exe), "clang's fn_align program");
        wf_fx_need(fx, wf_fx_align_want(printed, want) ? 0 : 1, "the lines fa_typedef and fa_inner4 of clang's fn_align program");
        if (wf_fx_text_align(wf_o) != wf_fx_text_align(clang_o))
        {
            wf_fx_fail(fx, "fn_align.c: .text is aligned to %" PRIu64 ", clang's to %" PRIu64, wf_fx_text_align(wf_o), wf_fx_text_align(clang_o));
        }
        for (uint32_t t = 0u; t < 8u; t += 1u)
        {
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "--tile-target", tiles[t], "-c", "-w", src, "-o", tile_o), "fn_align.c at a tile target") &&
                !wf_files_equal(tile_o, wf_o))
            {
                wf_fx_fail(fx, "fn_align.c: another object at tile target %s", tiles[t]);
            }
        }
        for (uint32_t l = 0u; l < (fx->extra[0] != '\0' ? 2u : 1u); l += 1u)
        {
            const char* const linker = l == 0u ? "GNU ld" : "buster-ld";
            char use[BUSTER_WF_FX_PATH];
            snprintf(use, sizeof(use), "%s%s", l == 0u ? "-fuse-ld=bfd" : "--ld-path=", l == 0u ? "" : fx->extra);
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, use, "-no-pie", main_o, wf_o, "-o", exe), linker))
            {
                const int rc = BUSTER_WF_FX_RUN(NULL, got, exe);
                if (rc != 0 || !wf_files_equal(want, got))
                {
                    wf_fx_fail(fx, "fn_align.c linked with %s: exit %d, or other values than clang's (first):", linker, rc);
                    wf_fx_print_file(want);
                    printf("---\n");
                    wf_fx_print_file(got);
                }
                wf_fx_check_frames(fx, exe, linker);
            }
        }
    }
}

// fn_align.h's 32 is raised to 512 by the first unit alone, whichever order the batch has.
static void wf_fx_align_batch(WfFx* fx)
{
    static const char* const units[3] = { "raise", "keep", "none" };
    static const char* const text[3] = {
        "#include \"fn_align.h\"\nint fa_pad(int x) { return x; }\nFA_ALIGN(512) int fa_shared(int x) { return x; }\nint fa_a = __alignof__(fa_shared);\n",
        "#include \"fn_align.h\"\nint fa_pad(int x) { return x; }\nint fa_shared(int x) { return x; }\nint fa_a = __alignof__(fa_shared);\n",
        "#include \"fn_align.h\"\nint fa_pad(int x) { return x; }\n",
    };
    static const uint8_t orders[3][3] = { { 0, 1, 2 }, { 2, 0, 1 }, { 1, 0, 2 } };
    static const uint64_t aligns[3] = { 512u, 32u, 16u };
    char here[BUSTER_WF_FX_PATH], include[BUSTER_WF_FX_PATH + 2], batch[BUSTER_WF_FX_PATH], alone_dir[BUSTER_WF_FX_PATH];
    char src[3][BUSTER_WF_FX_PATH], alone[3][BUSTER_WF_FX_PATH];
    wf_fx_in(fx, here, "attributes");
    snprintf(include, sizeof(include), "-I%s", here);
    wf_fx_out(fx, batch, "fa_batch");
    wf_fx_out(fx, alone_dir, "fa_alone");
    bool ok = wf_mkdir_p(batch) && wf_mkdir_p(alone_dir);
    for (uint32_t u = 0u; u < 3u && ok; u += 1u)
    {
        wf_fx_out(fx, src[u], "%s.c", units[u]);
        wf_fx_out(fx, alone[u], "fa_alone/%s.o", units[u]);
        ok = wf_write_text(src[u], text[u]) && wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", include, src[u], "-o", alone[u]), units[u]);
        if (ok && wf_fx_text_align(alone[u]) != aligns[u])
        {
            wf_fx_fail(fx, "%s.c: .text is aligned to %" PRIu64 ", not %" PRIu64, units[u], wf_fx_text_align(alone[u]), aligns[u]);
        }
    }
    wf_fx_need(fx, ok ? 0 : 1, "the alignment batch's units");
    for (uint32_t o = 0u; o < 3u && ok; o += 1u)
    {
        wf_fx_need(fx, BUSTER_WF_FX_RUN(batch, fx->log, fx->cc, "-c", include, src[orders[o][0]], src[orders[o][1]], src[orders[o][2]]), "an alignment batch");
        for (uint32_t u = 0u; u < 3u; u += 1u)
        {
            char object[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, object, "fa_batch/%s.o", units[u]);
            if (!wf_files_equal(object, alone[u]))
            {
                wf_fx_fail(fx, "%s.c: another object in batch order %u", units[u], o + 1u);
            }
            (void)unlink(object);
        }
    }
}

// Constructors and destructors without a priority and with one at each length's ends (#6009; 65535 is the default, which has no
// name of its own): each unit has clang's sections, and the same object
// alone and after dense.c, whose larger object leaves its bytes in the output buffer.
static void wf_fx_priority_batch(WfFx* fx)
{
    static const char* const kinds[2] = { "constructor", "destructor" };
    static const char* const priorities[12] = { "", "(0)", "(9)", "(10)", "(99)", "(100)", "(999)", "(1000)", "(9999)", "(10000)", "(65534)", "(65535)" };
    char before[BUSTER_WF_FX_PATH], batch[BUSTER_WF_FX_PATH];
    snprintf(before, sizeof(before), "%s/src/samples/compiler/values/dense.c", fx->repo);
    wf_fx_out(fx, batch, "prio_batch");
    bool ok = wf_fx_need(fx, wf_mkdir_p(batch) ? 0 : 1, "making the priority batch's directory");
    for (uint32_t i = 0u; i < 24u && ok; i += 1u)
    {
        char src[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], alone[BUSTER_WF_FX_PATH], after[BUSTER_WF_FX_PATH], text[128], what[64];
        snprintf(what, sizeof(what), "%s%s", kinds[i / 12u], priorities[i % 12u]);
        snprintf(text, sizeof(text), "__attribute__((%s)) void prio_fn(void) { }\n", what);
        wf_fx_out(fx, src, "prio_%u.c", i);
        wf_fx_out(fx, clang_o, "prio_%u.clang.o", i);
        wf_fx_out(fx, alone, "prio_%u.o", i);
        wf_fx_out(fx, after, "prio_batch/prio_%u.o", i);
        ok = wf_fx_need(fx, wf_write_text(src, text) ? 0 : 1, what) &&
             wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-w", "-c", src, "-o", clang_o), what) &&
             wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", src, "-o", alone), what) &&
             wf_fx_need(fx, BUSTER_WF_FX_RUN(batch, fx->log, fx->cc, "-w", "-c", before, src), what);
        if (ok)
        {
            wf_fx_same_view(fx, what, clang_o, alone, WF_FX_SECTIONS, "added sections");
            if (!wf_files_equal(alone, after))
            {
                wf_fx_fail(fx, "%s: another object after dense.c than alone", what);
            }
        }
    }
}

// linkage.c's weak, visibility and ifunc symbols equal clang's, and the program linked -no-pie with linkage_main.c (which
// overrides the weak definitions) prints clang's values. LEVEL is "" or the optimizer's.
static void wf_fx_linkage(WfFx* fx, const char* level)
{
    char src[BUSTER_WF_FX_PATH], main_c[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], main_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, clang_o, "clang.o");
    wf_fx_out(fx, main_o, "main.o");
    wf_fx_out(fx, wf_o, "wf.o");
    wf_fx_program_control(fx);
    wf_fx_in(fx, src, "attributes/linkage.c");
    wf_fx_in(fx, main_c, "attributes/linkage_main.c");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", src, "-o", clang_o), "clang's linkage.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", src, "-o", wf_o, level[0] != '\0' ? level : NULL), "linkage.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", main_c, "-o", main_o), "linkage_main.c"))
    {
        wf_fx_same_view(fx, "linkage.c", clang_o, wf_o, WF_FX_SYMBOLS, "symbols");
        wf_fx_same_program(fx, "linkage.c", main_o, clang_o, wf_o);
    }
}

// linkage.c, and sections.c adds clang's sections (name, type and flags of each .init_array/.fini_array[.N], named section
// and its .rela). EXTRA is buster-ld, or a level of the optimizer, for linkage.c alone.
static void wf_fx_attributes(WfFx* fx)
{
    char src[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, clang_o, "clang.o");
    wf_fx_out(fx, wf_o, "wf.o");
    wf_fx_linkage(fx, "");
    wf_fx_in(fx, src, "attributes/sections.c");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", src, "-o", clang_o), "clang's sections.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", src, "-o", wf_o), "sections.c"))
    {
        wf_fx_same_view(fx, "sections.c", clang_o, wf_o, WF_FX_SECTIONS, "added sections");
    }
    wf_fx_alias_pairs(fx);
    wf_fx_alias_batch(fx);
    wf_fx_fn_align(fx);
    wf_fx_align_batch(fx);
    wf_fx_priority_batch(fx);
    static const char* const words[5] = { "attribute", "alias", "ifunc", "weak", "cleanup" };
    wf_fx_refused(fx, "", wf_fx_attribute_refused, BUSTER_WF_FX_COUNT(wf_fx_attribute_refused), words, 5u);
    printf("attribute fixtures: %u failures (linkage.c, sections.c, alias.c and fn_align.c against clang%s, %u refused units)\n", fx->bad,
           fx->extra[0] != '\0' ? ", with buster-ld too" : "", BUSTER_WF_FX_COUNT(wf_fx_attribute_refused));
}

// outside.c takes the addresses of functions and weak symbols from outside (#6106): the ones that it reads from the global
// offset table are clang's, and the program linked by GNU ld as a PIE, at a fixed address and statically prints clang's
// values. LEVEL is "" or the optimizer's.
static void wf_fx_outside(WfFx* fx, const char* level)
{
    static const char* const modes[3] = { "-pie", "-no-pie", "-static" };
    char src[BUSTER_WF_FX_PATH], main_c[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], main_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH];
    wf_fx_in(fx, src, "attributes/outside.c");
    wf_fx_in(fx, main_c, "attributes/outside_main.c");
    wf_fx_out(fx, clang_o, "clang.o");
    wf_fx_out(fx, main_o, "main.o");
    wf_fx_out(fx, wf_o, "wf.o");
    wf_fx_program_control(fx);
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=gnu17", "-fPIE", "-w", "-c", src, "-o", clang_o), "clang's outside.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=gnu17", "-fPIE", "-c", main_c, "-o", main_o), "outside_main.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", src, "-o", wf_o, level[0] != '\0' ? level : NULL), "outside.c"))
    {
        wf_fx_same_view(fx, "outside.c", clang_o, wf_o, WF_FX_TABLE, "symbols with an entry of the global offset table");
        for (uint32_t m = 0u; m < BUSTER_WF_FX_COUNT(modes); m += 1u)
        {
            char what[64];
            snprintf(what, sizeof(what), "outside.c linked %s", modes[m]);
            wf_fx_same_program_as(fx, modes[m], what, main_o, clang_o, wf_o);
        }
    }
    printf("addresses from outside: %u failures (outside.c against clang, linked by GNU ld as a PIE, at a fixed address and statically)\n", fx->bad);
}

// ---------------------------------------------------------------------------
// 7. diag and required: diagnostics (#5636, #5564)
// ---------------------------------------------------------------------------

// Required diagnostics (#5564, C17 5.1.1.3): a unit with a message violates one syntax rule or constraint; one without is a
// valid neighbour of one that does. case_wide_ok and dup_case_wide are unordered unsigned 64-bit switches spanning the
// sign bit: too wide for the bitset, they reach wf_switch_dup_check_cold's pairwise AVX-512 comparison, the repeat landing
// in the masked last group.
static const WfFxUnit wf_fx_diagnostics[] = {
    { "sa_file", "static assertion failed: ILP32 only", "_Static_assert(sizeof(long) == 4, \"ILP32 only\");" },
    { "sa_file_ok", NULL, "_Static_assert(sizeof(long) == 8, \"LP64\");" },
    { "sa_macro", "static assertion failed: wire header", "#include <assert.h>\nstruct hdr { char tag; int len; };\nstatic_assert(sizeof(struct hdr) == 5, \"wire header\");" },
    { "sa_macro_ok", NULL, "#include <assert.h>\n#include <stddef.h>\nstruct hdr { char tag; int len; };\nstatic_assert(sizeof(struct hdr) == 8 && offsetof(struct hdr, len) == 4, \"wire header\");" },
    { "sa_struct", "static assertion failed: in struct", "struct s { int a; _Static_assert(0, \"in struct\"); };\nstruct s v;" },
    { "sa_struct_ok", NULL, "struct s { int a; _Static_assert(1, \"in struct\"); int b; };\n_Static_assert(sizeof(struct s) == 8, \"size\");" },
    { "sa_block", "static assertion failed: in block", "int main(void) { _Static_assert(1 == 2, \"in block\"); return 0; }" },
    { "sa_block_ok", NULL, "int main(void) { int a[7]; _Static_assert(sizeof a / sizeof *a == 7, \"in block\"); return 0; }" },
    { "sa_concat", "static assertion failed: two parts", "_Static_assert(0, \"two \" \"parts\");" },
    { "sa_nonconst", "not a constant in an integer constant expression: 'x'", "int x;\n_Static_assert(x, \"nonconst\");" },
    { "sa_nomsg_ok", NULL, "_Static_assert(1);" },
    { "undecl_var", "use of undeclared identifier 'y'", "int main(void) { y = 5; return y; }" },
    { "undecl_init", "use of undeclared identifier 'y'", "int *p = &y;" },
    { "self_init_ok", NULL, "struct T { struct T *n; } nil = { &nil };" },
    { "func_ok", NULL, "const char *f(void) { return __func__; }" },
    { "undecl_fn", "call of undeclared function 'foo'", "int main(void) { return foo(1); }" },
    { "no_member", "no member named 'zzz'", "struct s { int a; };\nint main(void) { struct s v = { 1 }; return v.zzz; }" },
    { "no_member_desig", "no member named 'b'", "struct s { int a; };\nstruct s v = { .b = 1 };" },
    { "typedef_member_ok", NULL, "typedef int s;\nstruct A { int a; int s; };\n_Static_assert(sizeof(struct A) == 8, \"both members\");\nint f(struct A *p) { return p->s; }" },
    { "paren_decl_ok", NULL, "static const char *(names[]) = { \"a\", \"b\" };\n_Static_assert(sizeof names / sizeof names[0] == 2, \"two names\");\nconst char *f(int i) { return names[i]; }" },
    { "break_out", "'break' statement not in loop or switch statement", "int main(void) { break; return 0; }" },
    { "continue_out", "'continue' statement not in loop statement", "int main(void) { switch (1) { case 1: continue; } return 0; }" },
    { "continue_ok", NULL, "int main(void) { for (int i = 0; i < 2; i++) { switch (i) { default: continue; } } return 0; }" },
    { "undef_label", "use of undeclared label 'nowhere'", "int main(void) { goto nowhere; return 0; }" },
    { "dup_label", "redefinition of label 'L'", "int main(void) { L: L: return 0; }" },
    { "label_ok", NULL, "int main(void) { int i = 0; L: i++; if (i < 3) goto L; return i; }" },
    { "dup_case", "duplicate case value", "int f(int x) { switch (x) { case 1: case 1: return 1; } return 0; }" },
    { "dup_case_conv", "duplicate case value", "int f(int x) { switch (x) { case -1: case 4294967295u: return 1; } return 0; }" },
    { "dup_case_range", "duplicate case value", "int f(int x) { switch (x) { case 3 ... 5: return 2; case 4: return 3; } return 0; }" },
    // An empty range has no value, so it duplicates nothing (#6296): not another empty one, and not a value or range inside
    // its bounds. Nor may it hide a duplicate from the pass over rising cases.
    { "case_empty_ok", NULL, "int f(int x) { switch (x) { case 5 ... 3: return 1; case 2 ... 1: return 2; case 2 ... 1: return 3; } return 0; }" },
    { "case_empty_over_ok", NULL, "int f(int x) { switch (x) { case 4: return 1; case 7 ... 8: return 2; case 9 ... 3: return 3; case 1: return 4; } return 0; }" },
    { "case_empty_unsigned_ok", NULL, "int f(unsigned x) { switch (x) { case -1 ... 0: return 1; case 0: return 2; case -1: return 3; case -2 ... 1: return 4; } return 0; }" },
    { "case_empty_wide_ok", NULL, "int f(unsigned long x) { switch (x) { case -1 ... 0: return 1; case -1: return 2; case 0: return 3; case 0x8000000000000000UL ... 5: return 4; case 0x8000000000000000UL: return 5; } return 0; }" },
    { "dup_case_after_empty", "duplicate case value", "int f(int x) { switch (x) { case 10 ... 20: return 1; case 30 ... 5: return 2; case 15: return 3; } return 0; }" },
    { "dup_case_among_empty", "duplicate case value", "int f(unsigned x) { switch (x) { case 9 ... 2: return 1; case 100000: return 2; case -1 ... 0: return 3; case 100000: return 4; } return 0; }" },
    { "case_ok", NULL, "int f(char x) { switch (x) { case 1: case 257: return 1; } return 0; }" },
    { "case_wide_ok", NULL, "int f(unsigned long x) { switch (x) { case 0x8000000000000001UL: return 0; case 5: return 1; case 0xffffffffffffffffUL: return 2; case 0x7fffffffffffffffUL: return 3; case 1: return 4; case 0x8000000000000000UL: return 5; case 100000: return 6; case 3: return 7; case 0xfffffffffffffff0UL: return 8; case 2: return 9; } return -1; }" },
    { "dup_case_wide", "duplicate case value", "int f(unsigned long x) { switch (x) { case 0x8000000000000001UL: return 0; case 5: return 1; case 0xffffffffffffffffUL: return 2; case 0x7fffffffffffffffUL: return 3; case 1: return 4; case 0x8000000000000000UL: return 5; case 100000: return 6; case 3: return 7; case 0xfffffffffffffff0UL: return 8; case 2: return 9; case 0x8000000000000001UL: return 10; } return -1; }" },
    { "unknown_dir", "invalid preprocessing directive '#bogus'", "#bogus" },
    { "skipped_dir_ok", NULL, "#if 0\n#bogus\n#endif\n#warning a warning\nint x;" },
    { "unknown_type", "unknown type name 'foo_t'", "foo_t x;" },
    { "unbal_paren", "a '(' is never closed", "int main(void) { return (1 + 2; }" },
    { "unbal_brace", "a '{' is never closed", "int main(void) { return 0;" },
    { "void_return_val", "void function should not return a value", "void f(void) { return 1; }" },
    { "nonvoid_return", "non-void function should return a value", "int f(void) { return; }" },
    { "void_return_ok", NULL, "void g(void);\nvoid f(int x) { if (x) return; return g(); }" },
    { "dbl_mod", "invalid operands to a binary operator", "int f(double d) { return d % 2; }" },
    { "dbl_shl", "invalid operands to a binary operator", "int f(double d) { return d << 2; }" },
    { "struct_cmp", "invalid operands to a binary operator", "struct s { int a; };\nint f(struct s a, struct s b) { return a == b; }" },
    { "arith_ok", NULL, "double f(double a, int b) { return a * b + a / b - (a < b); }" },
    { "deref_int", "indirection requires a pointer operand", "int main(void) { int a = 1; return *a; }" },
    { "deref_ok", NULL, "int g(int);\nint f(int *p, int a[3]) { int (*fp)(int) = g; return *p + *a + (*fp)(1) + (*g)(2); }" },
    // One operand of a subscript is a pointer, and a vector stands in front of the brackets alone (#6062).
    { "sub_vec_read", "subscripted value is not an array, pointer or vector", "typedef int I4 __attribute__((vector_size(16)));\nint f(int i) { I4 v = { 1 }; return i[v]; }" },
    { "sub_vec_write", "subscripted value is not an array, pointer or vector", "typedef int I4 __attribute__((vector_size(16)));\nint f(int i) { I4 v = { 1 }; i[v] = 1; return v[0]; }" },
    { "sub_vec_addr", "subscripted value is not an array, pointer or vector", "typedef int I4 __attribute__((vector_size(16)));\nint f(int i) { I4 v = { 1 }; return *&i[v]; }" },
    { "sub_vec_sizeof", "subscripted value is not an array, pointer or vector", "typedef int I4 __attribute__((vector_size(16)));\nint x = sizeof(2[(I4){ 1 }]);" },
    { "sub_vec_typeof", "subscripted value is not an array, pointer or vector", "typedef int I4 __attribute__((vector_size(16)));\nint f(int i, I4 v) { __typeof__(i[v]) r = 0; return r; }" },
    { "sub_int", "subscripted value is not an array, pointer or vector", "typedef int I4 __attribute__((vector_size(16)));\nint f(int i, int j) { return i[j]; }" },
    { "sub_float", "subscripted value is not an array, pointer or vector", "typedef int I4 __attribute__((vector_size(16)));\nint f(double i, I4 v) { return i[v]; }" },
    { "sub_ok", NULL, "typedef int I4 __attribute__((vector_size(16)));\nint g[2][3];\nint f(int i, int *p, I4 v) { __typeof__(i[p]) r = i[p]; r += v[i] + i[g][2] + 2[i[g]] + i[\"abc\"] + (int)sizeof(i[g]); i[p] = v[2]; return r + *&i[p]; }" },
    { "sub_atomic_ok", NULL, "int g[4];\n_Atomic(int *) a = g;\nint f(int i) { i[a] += 1; return a[i] + i[a] + (int)sizeof(i[a]); }" },
    { "call_int", "called object is not a function or function pointer", "int main(void) { int a = 1; return a(2); }" },
    { "call_ok", NULL, "int f(int (*t[2])(int), int (*fp)(int)) { return t[1](3) + fp(4); }" },
    { "struct_to_int", "a struct or union value cannot be converted to a scalar type", "struct s { int a; };\nint main(void) { struct s v = { 1 }; int x = v; return x; }" },
    { "dbl_to_ptr", "a floating value and a pointer cannot be converted to each other", "int main(void) { int *p = 5.5; return p != 0; }" },
    { "void_value", "a void expression cannot be used as a value", "void f(void);\nint main(void) { int x = f(); return x; }" },
    { "cast_ok", NULL, "void g(void);\ndouble f(int *p) { (void)g(); return (double)(long)p; }" },
    { "too_many", "too many arguments to function call", "int f(int);\nint main(void) { return f(1, 2, 3); }" },
    { "too_few", "too few arguments to function call", "int f(int, int);\nint main(void) { return f(1); }" },
    { "too_few_sig", "too few arguments to function call", "int f(double, int);\nint main(void) { return f(1.0); }" },
    { "too_few_stack", "too few arguments to function call", "int f(int, int, int, int, int, int, int, int);\nint main(void) { return f(1, 2, 3, 4, 5, 6, 7); }" },
    { "call_count_ok", NULL, "int printf(const char *, ...);\nint f(int, int);\nint g();\nint main(void) { return printf(\"%d\", 1) + f(1, 2) + g(1, 2); }" },
    { "missing_semi", "unexpected 'return' after '1'", "int main(void) { int x = 1 return x; }" },
    { "line_next", ":2: error: unexpected '3' after 'int'", "int a;\nint 3;" },
    { "line_no_punct", ":4: error: unexpected '3' after 'int'", "\n\n\nint 3;" },
    { "line_comments", ":5: error: unexpected '0x1fUL' after 'int'", "int a;\n/* c\n */ // d\nint\n0x1fUL;" },
    { "line_body", ":6: error: unexpected '1' after '0'", "int f(void)\n{\n  int x = 0;\n  x++;\n\n  return 0 1;\n}" },
    { "line_spliced_comment", ":4: error: unexpected '3' after 'int'", "int a;\n// x \\\nint 3;\nint 3;" },
    { "line_spliced_crlf", ":4: error: unexpected '3' after 'int'", "int a;\r\n// x \\\r\nint 3;\r\nint 3;" },
    { "line_spliced_blank", ":4: error: unexpected '3' after 'int'", "int a;\n// x \\ \nint 3;\nint 3;" },
    { "line_spliced_end", ":4: error: unexpected '3' after 'int'", "int a;\n/* x *\\\n/ int\n3; /* */" },
    { "line_first", ":5: error: no member named 'z'", "struct point { int x, y; };\n\nint sum(struct point p)\n{\n    return p.x + p.z;\n}\n\nint twice(int n)\n{\n    return 2 * m;\n}" },
    { "line_name", ":4: error: use of undeclared identifier 'missing'", "#define X missing\r\n#if 1\r\nint f(int *a) {\r\n  return a[(X\r\n  )];\r\n}\r\n#endif" },
    { "line_nested", ":5: error: indirection requires a pointer operand", "int f(int x) {\n  char *s = \"[(\";\n  if (*s == '{') {\n    /* } */\n    return (*x);\n  }\n  return x;\n}" },
    { "line_semi", ":2: error: unexpected 'return' after '1'", "int f(void) {\n  int x = 1 // comment\n\n  return x;\n}" },
    { "line_expr", ":2: error: expected ';' after an expression", "int f(void) {\n  return 0\n}" },
    { "line_paren", ":4: error: a '(' is never closed", "int f(void) {\n  int x = (1 +\n           2);\n  return (x + 2;\n}" },
    { "line_label", ":2: error: use of undeclared label 'target'", "void bad(void) {\n  goto target;\n}" },
    // Both ends of the origin range, a for-header and a case behind a nested switch (#6582).
    { "line_jump_first", ":4: error: a jump into the scope of a variably modified declaration", "void f(int n) {\n  if (n) goto again;\n  int (*p)[n];\nagain: ;\n  if (!n) goto again;\n}" },
    { "line_jump_last", ":7: error: a jump into the scope of a variably modified declaration", "void f(int n) {\n  {\n    int a[n];\n    if (n) goto again;\n  again: ;\n  }\n  goto again;\n}" },
    { "line_jump_for", ":4: error: a jump into the scope of a variably modified declaration", "void f(int n) {\n  for (int a[n], b[n], i=0; i<n; ++i)\n    if (i) a[0]=i; else L: ;\n  goto L;\n}" },
    { "line_jump_switch", ":6: error: a jump into the scope of a variably modified declaration", "void f(int n) {\n  switch (n) {\n  case 1: ;\n    typedef int A[n];\n    switch (n) { case 2: ; }\n  default: ;\n  }\n}" },
    // The later switch has 513 nested conditions. Caching its extent must not diagnose that before the illegal goto.
    { "line_jump_order", ":7: error: a jump into the scope of a variably modified declaration",
      "#define I if(n)\n#define E I I I I I I I I\n#define S E E E E E E E E\n"
      "void f(int n) {\n  if (n) goto L;\n  int a[n];\nL: ;\n  switch (n) case 1: S S S S S S S S I ;\n}" },
    { "line_jump_duplicate", ":4: error: redefinition of label 'target'", "void f(int n) {\n  if (n) goto target;\ntarget: ;\ntarget: ;\n}" },
    { "line_jump_indirect", ":5: error: redefinition of label 'L'",
      "int f(int k, int n) {\n void *p = &&L;\n { int a[n]; if(k) goto *p;\n   L: k++; }\n L: return k;\n}" },
    { "line_jump_missing", ":3: error: use of undeclared label 'missing'", "void good(void) { goto target; target: ; }\nvoid bad(void) {\n  goto missing;\n  goto absent;\n}" },
    // The first probe cuts good before its label, so it too reports an undeclared target.
    { "line_forward_label", ":11: error: use of undeclared label 'target'", "void good(void) {\n  goto target;\n\n\n\n\n\n target: return;\n}\nvoid bad(void) {\n  goto target;\n}" },
    { "missing_semi_stmt", "expected ';' after an expression", "int g(int);\nint main(void) { int x = 0; x = g(1) g(2); return x; }" },
    { "nested_cast_ok", NULL, "void *s(void *h, const char *z) { return h ? (void *)z : 0; }\nvoid (*get(void *p, const char *z))(void) { void (*(*x)(void *, const char *))(void); x = (void (*(*)(void *, const char *))(void))s; return (*x)(p, z); }" },
    { "addr_bitfield", "the address of a bit-field cannot be taken", "struct s { int a : 3; };\nint main(void) { struct s v = { 1 }; int *p = &v.a; return p != 0; }" },
    { "incomplete_obj", "a variable has an incomplete struct or union type", "struct t;\nint main(void) { struct t v; return 0; }" },
    { "sizeof_incomplete", "sizeof or _Alignof of an incomplete struct or union type", "struct u;\nint main(void) { return sizeof(struct u); }" },
    { "incomplete_ok", NULL, "struct t;\nstruct t *p;\nstruct t { int a; };\nint f(void) { struct t v = { 1 }; return v.a + (int)sizeof(struct t); }" },
    { "nested_fn", "function definition is not allowed here", "int printf(const char *, ...);\nint main(void) { int k = 4; int add(int i) { return i + k; } printf(\"%d\\n\", add(3)); return 0; }" },
    { "nested_fn_last", "function definition is not allowed here", "int main(void) { int g(void) { } }" },
    { "nested_fn_old", "function definition is not allowed here", "int main(void) { int g(i) int i; { return i; } return g(1); }" },
    { "nested_fn_old_noparm", "function definition is not allowed here", "int main(void) { int g() { return 1; } return g(); }" },
    { "nested_fn_static", "function definition is not allowed here", "int main(void) { static inline int g(void) { return 1; } return g(); }" },
    { "nested_fn_void", "function definition is not allowed here", "int main(void) { void g(int a) { (void)a; } g(1); return 0; }" },
    { "nested_fn_struct", "function definition is not allowed here", "struct s { int a; };\nint main(void) { struct s g(struct s a) { return a; } return 0; }" },
    { "nested_fn_td", "function definition is not allowed here", "typedef int T;\nint main(void) { T *g(T *a) { return a; } return 0; }" },
    { "nested_fn_attr", "function definition is not allowed here", "int main(void) { int g(void) __attribute__((unused)) __attribute__((noinline)) { return 1; } return 0; }" },
    { "nested_fn_paren", "function definition is not allowed here", "int main(void) { int (g)(int a) { return a; } return g(1); }" },
    { "nested_fn_fnptr", "function definition is not allowed here", "int main(void) { int (*g(int a))(int) { return 0; } return 0; }" },
    { "nested_fn_typedef", "function definition is not allowed here", "int main(void) { typedef int g(int a) { return a; } return 0; }" },
    { "nested_fn_old_fnptr", "function definition is not allowed here", "int main(void) { int (*g(i, j))(int) int i, j; { return 0; } return 0; }" },
    { "nested_fn_inner", "function definition is not allowed here", "int main(void) { for (int i = 0; i < 2; i++) { int g(int a) { return a; } } return 0; }" },
    { "nested_fn_stmt_expr", "function definition is not allowed here", "int main(void) { return ({ int g(int a) { return a; } g(0); }); }" },
    { "block_proto_ok", NULL, "typedef int T;\nint main(void) { int f(int); int g(T), *h(int a, T b), k(); typedef int F(int); extern void m(void) __attribute__((cold)); int (n)(int); int (*fp)(int) = f; { int x = 1; return fp(x) + g(2) + *h(1, 2) + k(1); } }\nint f(int a) { return a; }" },
    { "block_brace_ok", NULL, "struct s { int a; };\nint f(int);\nint main(void) { int x = ({ int f(int); int y = f(1); y; }); struct s v = (struct s){ x }; int *p = (int[]){ 1, 2 }, (*q)[2] = &(int[2]){ 3, 4 }; int a[2] = { 1, 2 }; { int b = 3; x += b; } return v.a + p[1] + (*q)[0] + a[1] + x; }" },
    { "again_static", "'x' is static here and was declared without static before", "int x;\nstatic int x;" },
    { "again_static_ok", NULL, "static int x;\nextern int x;\nint f(void) { return x; }" },
    { "again_static_fn", "'f' is static here and was declared without static before", "int f(void);\nstatic int f(void) { return 1; }" },
    { "again_static_fn_ok", NULL, "static int f(void);\nint f(void) { return 1; }\nint g(void) { return f(); }" },
    { "again_not_static", "'x' was declared static before and is not here", "static int x;\nint x;" },
    { "again_value", "'x' is defined twice", "int x = 1;\nint x = 1;" },
    { "again_value_ok", NULL, "int x;\nint x = 1;\nextern int x;\nint x;" },
    { "again_value_tls", "'x' is defined twice", "_Thread_local int x = 0;\n_Thread_local int x = 0;" },
    { "again_value_tls_ok", NULL, "_Thread_local int x;\n_Thread_local int x = 0;\n_Thread_local int x;" },
    { "again_body", "'f' is defined twice", "int f(int a) { return a; }\nint f(int a) { return a; }" },
    { "again_body_inline", "'f' is defined twice", "inline int f(int a) { return a; }\nint f(int a) { return a; }" },
    { "again_body_inline_declared", "'f' is defined twice", "inline int f(void) { return 1; }\nint f(void);\nint f() { return 1; }" },
    { "again_body_static_inline_declared", "'f' is defined twice", "static inline int f(void) { return 1; }\nint f(void);\nstatic int f(void) { return 1; }" },
    { "again_body_gnu_ok", NULL, "extern inline __attribute__((gnu_inline)) int f(int a) { return a; }\nint f(int a) { return a; }" },
    { "again_body_gnu_static_ok", NULL, "extern inline __attribute__((gnu_inline)) int f(void) { return 1; }\nstatic int f(void) { return 2; }\nint g(void) { return f(); }" },
    { "again_ellipsis_ok", NULL, "int f(int, ...);\nint f(a) int a; { return a; }" },
    { "again_promoted", "'f' is declared again with another type", "int f();\nint f(float);" },
    { "again_promoted_ok", NULL, "int f();\nint f(double);\nint f();" },
    { "again_empty_list", "'f' is declared again with another type", "int f(int);\nint f() { return 1; }" },
    { "again_no_parameters_ellipsis", "'f' is declared again with another type", "int f() { return 0; }\nint f(int, ...);" },
    { "again_empty_list_ok", NULL, "int f(void);\nint f() { return 1; }\nint g();\nint g() { return 1; }" },
    { "again_list_type", "'g' is declared again with another type", "typedef int F(int);\nF *p, g;\nlong g(int a) { return a; }" },
    { "again_block_fn_ok", NULL, "int f(void) { { int x(int); } return 1; }\ntypedef int x;\nx y;" },
    { "again_read_twice_ok", NULL, "int a[sizeof(enum { P = 3, Q })];\nint b = sizeof(struct S { int a; long c; }) + P + Q;\nstruct S s;\n__typeof__(struct T { int d; }) t;\nstruct T *u = &t;" },
    { "again_attributes_ok", NULL, "_Thread_local int t0 = 0;\nextern _Thread_local int t0;\n_Thread_local long t1;\n_Thread_local long t1 = 3;\n_Thread_local long t1;\nint z = 0;\nint z;\nint y;\nint y = 0;\nextern int a[3] __attribute__((aligned(64)));\nint a[] = { 1 };\nstatic char big[70000];\nstatic char big[70000];\nextern int w __attribute__((weak));\nint w = 5;\nextern int w;\nstatic int k __attribute__((used));\nstatic int k = 4;\nextern int h(void) __attribute__((weak, visibility(\"hidden\")));\nint h(void) { return 2; }\nint h(void);\nstatic int u(void) __attribute__((used));\nstatic int u(void) { return 1; }" },
    { "again_list_struct", "an object of incomplete type", "void f(struct S { int a; } *p);\nstruct S s;" },
    { "again_list_member", "a member of an incomplete struct or union", "void f(struct S { int a; } *p);\nint g(struct S *p) { return p->a; }" },
    { "again_list_type", "'f' is declared again with another type", "struct S { int a; };\nint f(struct S *p);\nint f(struct S { int a; } *p) { return p->a; }" },
    { "again_list_ok", NULL, "struct S { int a; };\nenum { A = 1 };\nvoid f(struct S { long b; } *, enum { A = 2 } x, char (*y)[A]);\nint g(union S { long b; } *p) { return sizeof(union S) + A; }\nint (*h(struct S { char c; } *p))(enum S { B } *) { return 0; }\nint (i)(struct S { short s; } *p) { return p->s; }\nint k(p, x) struct S { char c[9]; } *p; enum { A = 3 } x; { return p->c[8]; }\nstruct S s = { A };\nenum { B = 4 };" },
    { "again_earlier_tag_inline", "'S' is the tag of another kind of type", "struct S { int a; };\nstatic inline int f(void) { union S *p = 0; return p == 0; }\nint g(void) { return f(); }" },
    { "again_earlier_tag_inline_list", "'S' is the tag of another kind of type", "struct S { int a; };\nstatic inline int f(enum S *p) { return p == 0; }\nint g(void) { return f(0); }" },
    { "again_earlier_tag_expanded", "'S' is the tag of another kind of type", "union S { int a; };\nstatic inline __attribute__((always_inline)) int f(void) { int (*p)(struct S *) = 0; return p == 0; }\nint g(void) { return f(); }" },
    { "again_earlier_tag_prototype", "'S' is the tag of another kind of type", "enum S { A };\nint f(struct S *p);\nint g(void) { return f(0); }" },
    { "again_earlier_tag_queued", "'S' is the tag of another kind of type", "struct S;\nint f(void) { int g(union S *); return 1; }\nstruct S { int a; };" },
    // Three included sources make a unity unit, whose plain static functions wait until something names them: also behind 12,000 declarations,
    // more than one tile's.
    { "again_earlier_tag_unity", "'S' is the tag of another kind of type", "#if 0\n#include \"x.c\"\n#include \"x.c\"\n#include \"x.c\"\n#endif\nstruct S { int a; };\nstatic int f(void) { union S *p = 0; return p == 0; }\nint g(void) { return f(); }" },
    { "again_later_tag_unity_ok", NULL, "#if 0\n#include \"x.c\"\n#include \"x.c\"\n#include \"x.c\"\n#endif\n#define T(x) x x x x x x x x x x\n#define U T(T(T(_Static_assert(1, \"\");)))\nstatic int f(void) { struct S *p = 0; return p == 0; }\nunion S { int a; };\nstatic int g(struct R *p) { int (*q)(struct V *, enum Q *) = 0; return p == 0 && q == 0; }\nU\nU\nU\nU\nU\nU\nU\nU\nU\nU\nU\nU\nunion R { int b; };\nstruct Q { int c; };\nenum V { A };\nint h(void) { return f() + g(0); }" },
    { "again_later_tag_ok", NULL, "int f(struct S *);\nstatic inline int g(enum T *p) { struct U *q = 0; return p == 0 && q == 0; }\nint h(void) { int (*p)(struct U *) = 0; return p == 0; }\nint k(struct V *p) { return p == 0; }\nunion S { int a; };\nstruct T { int b; };\nenum U { A };\nunion V { int c; };\nint m(void) { return f(0) + g(0) + h() + k(0); }" },
    { "again_completed_ok", NULL, "enum E;\nenum E *p;\nenum E { A = 1, B };\nenum E e = B;\nenum E f(void);\nenum E f(void) { return e; }\nstruct S;\nextern struct S s;\nstruct S *g(void);\nstruct S { int a[4]; };\nstruct S s = { { A } };\nstruct S *g(void) { return &s; }\nstatic inline int q(int (*r)[]);\nstatic inline int q(int (*r)[3]) { return sizeof *r; }\nint c(void) { return q(0) + sizeof *p + sizeof *g(); }\nint v[1][2][B];\nextern int v[][2][2];\nint n[sizeof(enum { N = 3 }) + N];\nint n[4 + N];" },
};

// The errors suite has buster-opt say the same as buster-cc.
static void wf_fx_required(WfFx* fx)
{
    uint32_t refused = 0u;
    const uint32_t before = fx->bad;
    char clang_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, clang_o, "required-clang.o");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_fx_diagnostics); i += 1u)
    {
        const WfFxUnit* const unit = &wf_fx_diagnostics[i];
        char src[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH], text[4096];
        wf_fx_out(fx, src, "%s.c", unit->name);
        wf_fx_out(fx, obj, "%s.o", unit->name);
        const int n = snprintf(text, sizeof(text), "%s\n", unit->text);
        wf_fx_need(fx, n < (int)sizeof(text) && wf_write_text(src, text) ? 0 : 1, "writing a unit");
        const int clang_rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-w", "-c", src, "-o", clang_o);
        if (unit->message != NULL ? !wf_fx_exited_refusing(clang_rc) : clang_rc != 0)
        {
            wf_fx_fail(fx, "%s: clang %s the %s unit (exit %d):", unit->name, unit->message != NULL ? "doesn't refuse" : "refuses", unit->message != NULL ? "invalid" : "valid", clang_rc);
            wf_fx_print_file(fx->log);
        }
        const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-c", src, "-o", obj);
        if (unit->message == NULL)
        {
            wf_fx_need(fx, rc, unit->name);
        }
        else
        {
            refused += 1u;
            if (!wf_fx_exited_refusing(rc) || wf_path_exists(obj) || !wf_file_has(fx->log, unit->message))
            {
                wf_fx_fail(fx, "%s: not refused with \"%s\" and no object (exit %d):", unit->name, unit->message, rc);
                wf_fx_print_file(fx->log);
            }
        }
    }
    printf("diag: %u failures over %u required diagnostics, refused with their message, and %u valid controls, compiled\n", fx->bad - before, refused,
           BUSTER_WF_FX_COUNT(wf_fx_diagnostics) - refused);
}

// Tokens that a reader could step over (#5836): each unit of src/samples/compiler/diag/tokens-bad.txt, a line of NAME|UNIT
// with \n for a newline, must be refused with exit 1, a message and no object, and each of tokens-ok.txt, its valid
// neighbours, must compile. clang must judge each the same way.
typedef struct WfFxTokens WfFxTokens;
struct WfFxTokens
{
    // Each worker rewrites its units in place, in the copy that fork gives it.
    char* text;
    uint32_t units;
    bool valid;
};

static void wf_fx_tokens_worker(WfFx* fx, const void* data, uint32_t worker, uint32_t workers)
{
    const WfFxTokens* const tokens = (const WfFxTokens*)data;
    const bool valid = tokens->valid;
    uint32_t units = 0u;
    char src[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "tokens-%u.c", worker);
    wf_fx_out(fx, obj, "tokens-%u.o", worker);
    char* rest = NULL;
    for (char* line = strtok_r(tokens->text, "\n", &rest); line != NULL; line = strtok_r(NULL, "\n", &rest))
    {
        char* const unit = line[0] != '#' ? strchr(line, '|') : NULL;
        if (unit != NULL && units++ % workers == worker)
        {
            size_t n = 0u;
            for (const char* c = unit + 1; *c != '\0'; c += 1)
            {
                const bool newline = c[0] == '\\' && c[1] == 'n';
                unit[n++] = newline ? '\n' : *c;
                c += newline ? 1 : 0;
            }
            unit[n] = '\n';
            unit[n + 1u] = '\0'; // the bar's byte is the newline's room
            (void)unlink(obj);
            wf_fx_need(fx, wf_write_text(src, unit) ? 0 : 1, "writing a unit");
            const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", src, "-o", obj);
            if (valid ? rc != 0 : (rc != 1 || wf_path_exists(obj) || (!wf_fx_log_line(fx, src, ": error: ") && !wf_fx_log_line(fx, "failed (", "): "))))
            {
                wf_fx_fail(fx, "tokens: %s (exit %d): %s", valid ? "a valid unit does not compile" : "not refused with a message and no object", rc, unit);
                wf_fx_print_file(fx->log);
            }
            const int clang_rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=gnu17", "-w", "-fsyntax-only", src);
            if (valid ? clang_rc != 0 : !wf_fx_exited_refusing(clang_rc))
            {
                wf_fx_fail(fx, "tokens: clang %s the %s unit (exit %d): %s", valid ? "refuses" : "doesn't refuse", valid ? "valid" : "invalid", clang_rc, unit);
                wf_fx_print_file(fx->log);
            }
        }
    }
    if (units != tokens->units)
    {
        wf_fx_fail(fx, "tokens: %u units read, not %u", units, tokens->units);
    }
}

static uint32_t wf_fx_tokens_file(WfFx* fx, const char* name, bool valid)
{
    char path[BUSTER_WF_FX_PATH];
    uint32_t units = 0u;
    wf_fx_in(fx, path, name);
    FILE* const fp = fopen(path, "rb");
    static char text[1u << 20];
    const size_t n = fp != NULL ? fread(text, 1u, sizeof(text) - 1u, fp) : 0u;
    if (fp != NULL)
    {
        fclose(fp);
    }
    text[n] = '\0';
    if (n == 0u || n == sizeof(text) - 1u)
    {
        wf_fx_fail(fx, "%s: no units, or too many", path);
    }
    else
    {
        for (const char* line = text; line != NULL; line = strchr(line, '\n') != NULL ? strchr(line, '\n') + 1 : NULL)
        {
            units += line[0] != '#' && line[0] != '\0' ? 1u : 0u;
        }
        const WfFxTokens tokens = { .text = text, .units = units, .valid = valid };
        wf_fx_split(fx, name, wf_fx_tokens_worker, &tokens);
    }
    return units;
}

static void wf_fx_tokens(WfFx* fx)
{
    const uint32_t before = fx->bad;
    const uint32_t refused = wf_fx_tokens_file(fx, "diag/tokens-bad.txt", false);
    const uint32_t compiled = wf_fx_tokens_file(fx, "diag/tokens-ok.txt", true);
    printf("tokens: %u failures over %u invalid units, refused with a message, and %u valid ones, compiled\n", fx->bad - before, refused, compiled);
}

// The pairs of C17 constraints of src/samples/compiler/diag/clauses.txt (#5636), a line each. It lives as long as the process.
typedef struct WfFxClause WfFxClause;
struct WfFxClause
{
    const char* clause;
    const char* name;
    const char* message;
    const char* unit[2]; // the invalid one and its valid neighbour
};

#define BUSTER_WF_FX_CLAUSES 1024u
#define BUSTER_WF_FX_SHARD_PAIRS 6u  // c17-diag-01's, which check_pairs.c counts
#define BUSTER_WF_FX_PAIRS_MIN 200u // #5636's target
static WfFxClause wf_fx_clauses[BUSTER_WF_FX_CLAUSES];

// Reads the pairs, and returns how many there are. A line that isn't one, or repeats another's name or invalid unit, fails.
static uint32_t wf_fx_read_clauses(WfFx* fx)
{
    static char text[1u << 20];
    char path[BUSTER_WF_FX_PATH];
    uint32_t count = 0u;
    wf_fx_in(fx, path, "diag/clauses.txt");
    FILE* const fp = fopen(path, "rb");
    const size_t n = fp != NULL ? fread(text, 1u, sizeof(text) - 1u, fp) : 0u;
    if (fp != NULL)
    {
        fclose(fp);
    }
    text[n] = '\0';
    char* rest = NULL;
    for (char* line = strtok_r(text, "\n", &rest); line != NULL; line = strtok_r(NULL, "\n", &rest))
    {
        char* columns[5] = { line };
        uint32_t found = 1u;
        char* to = line;
        for (const char* from = line; *from != '\0'; from += 1)
        {
            const bool newline = from[0] == '\\' && from[1] == 'n';
            const bool bar = *from == '|' && found < 5u;
            *to++ = newline ? '\n' : bar ? '\0' : *from;
            if (bar)
            {
                columns[found++] = to;
            }
            from += newline ? 1 : 0;
        }
        *to = '\0';
        if (line[0] == '#')
        {
            // A comment.
        }
        else if (found != 5u || columns[2][0] == '\0' || count == BUSTER_WF_FX_CLAUSES)
        {
            wf_fx_fail(fx, "diag/clauses.txt: a line without 5 columns and a message, or no room for it: %s", line);
        }
        else
        {
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                if (strcmp(wf_fx_clauses[i].name, columns[1]) == 0 || strcmp(wf_fx_clauses[i].unit[0], columns[3]) == 0)
                {
                    wf_fx_fail(fx, "diag/clauses.txt: %s repeats %s", columns[1], wf_fx_clauses[i].name);
                }
            }
            wf_fx_clauses[count++] = (WfFxClause){ columns[0], columns[1], columns[2], { columns[3], columns[4] } };
        }
    }
    if (n == 0u || n == sizeof(text) - 1u || count == 0u)
    {
        wf_fx_fail(fx, "%s: no pairs, or too long", path);
    }
    return count;
}

static void wf_fx_clauses_worker(WfFx* fx, const void* data, uint32_t worker, uint32_t workers)
{
    const uint32_t count = *(const uint32_t*)data;
    char src[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH], text[4096];
    wf_fx_out(fx, src, "clause-%u.c", worker);
    wf_fx_out(fx, obj, "clause-%u.o", worker);
    for (uint32_t i = worker; i < 2u * count; i += workers)
    {
        const WfFxClause* const pair = &wf_fx_clauses[i / 2u];
        const bool valid = i % 2u != 0u;
        const char* const half = valid ? "valid" : "invalid";
        const int n = snprintf(text, sizeof(text), "%s\n", pair->unit[i % 2u]);
        wf_fx_need(fx, n < (int)sizeof(text) && wf_write_text(src, text) ? 0 : 1, "writing a unit");
        (void)unlink(obj);
        const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", "-c", src, "-o", obj);
        const bool right = valid ? rc == 0 && wf_path_exists(obj) : rc == 1 && !wf_path_exists(obj) && wf_file_has(fx->log, pair->message);
        if (!right)
        {
            wf_fx_fail(fx, "%s %s: the %s unit %s (exit %d): %s", pair->clause, pair->name, half, valid ? "does not compile" : "is not refused with its message and no object", rc, text);
            wf_fx_print_file(fx->log);
        }
        const int clang_rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-pedantic-errors", "-fsyntax-only", src);
        if (valid ? clang_rc != 0 : !wf_fx_exited_refusing(clang_rc))
        {
            wf_fx_fail(fx, "%s %s: clang %s the %s unit (exit %d): %s", pair->clause, pair->name, valid ? "refuses" : "doesn't refuse", half, clang_rc, text);
            wf_fx_print_file(fx->log);
        }
    }
}

// The errors suite has buster-opt say the same as buster-cc.
static uint32_t wf_fx_check_clauses(WfFx* fx)
{
    const uint32_t before = fx->bad;
    const uint32_t count = wf_fx_read_clauses(fx);
    wf_fx_split(fx, "clauses", wf_fx_clauses_worker, &count);
    printf("clauses: %u failures over %u pairs of C17 constraints, the invalid unit refused with its message and the valid one compiled\n", fx->bad - before, count);
    return count;
}

// Builds a checker of its own from the repository's SRC, as the file EXE.
static bool wf_fx_build_checker(WfFx* fx, const char* source, const char* exe)
{
    char src[BUSTER_WF_FX_PATH];
    snprintf(src, sizeof(src), "%s/%s", fx->repo, source);
    return wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", src, "-o", exe), source);
}

// Runs a checker, whose streams are this process's.
static void wf_fx_checker(WfFx* fx, const char* what, const char* const* argv)
{
    fflush(stdout);
    const int rc = wf_run_proc((char* const*)argv, NULL, NULL, NULL, NULL, NULL, 0u, 0u);
    if (rc != 0)
    {
        wf_fx_fail(fx, "%s exited %d", what, rc);
    }
}

// System headers (-isystem, built-in system dirs, and headers included from them) do not trigger strict ISO
// macro-redefinition errors (matching clang), while the same header through -I is refused (#6618).
static void wf_fx_diag_sys_redef(WfFx* fx)
{
    const uint32_t before = fx->bad;
    char root[BUSTER_WF_FX_PATH], inc_dir[BUSTER_WF_FX_PATH], hdr[BUSTER_WF_FX_PATH], sub[BUSTER_WF_FX_PATH];
    char unit[BUSTER_WF_FX_PATH], stdint_u[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, root, "sys_redef");
    wf_fx_out(fx, inc_dir, "sys_redef/inc");
    wf_mkdir_p(root);
    wf_mkdir_p(inc_dir);
    wf_fx_out(fx, hdr, "sys_redef/inc/redef_hdr.h");
    wf_fx_out(fx, sub, "sys_redef/inc/redef_sub.h");
    wf_fx_out(fx, unit, "sys_redef/use.c");
    wf_fx_out(fx, stdint_u, "sys_redef/use_stdint.c");
    wf_fx_out(fx, obj, "sys_redef/out.o");
    const bool ok =
        wf_write_text(sub, "#define SYS_SUB 2\n") &&
        wf_write_text(hdr,
                      "#define __INT64_C(c)  c ## L\n"
                      "#define SYS_M 2\n"
                      "#include \"redef_sub.h\"\n") &&
        wf_write_text(unit,
                      "#define SYS_M 1\n"
                      "#define SYS_SUB 1\n"
                      "#include <redef_hdr.h>\n"
                      "long use_sys(void) { return __INT64_C(42) + SYS_M + SYS_SUB; }\n") &&
        wf_write_text(stdint_u,
                      "#include <stdint.h>\n"
                      "int64_t use_i64(void) { return INT64_C(7); }\n");
    if (!ok)
    {
        wf_fx_fail(fx, "sys_redef: cannot write fixture files");
    }
    else
    {
        const int rc_sys = BUSTER_WF_FX_RUN(root, fx->log, fx->cc, "-std=c17", "-isystem", inc_dir, "-c", unit, "-o", obj);
        if (rc_sys != 0)
        {
            wf_fx_fail(fx, "sys_redef: -isystem header redefinition failed (exit %d)", rc_sys);
            wf_fx_print_file(fx->log);
        }
        const int rc_usr = BUSTER_WF_FX_RUN(root, fx->log, fx->cc, "-std=c17", "-I", inc_dir, "-c", unit, "-o", obj);
        if (rc_usr != 1 || !wf_file_has(fx->log, "macro redefined"))
        {
            wf_fx_fail(fx, "sys_redef: -I header redefinition not refused (exit %d)", rc_usr);
            wf_fx_print_file(fx->log);
        }
        static const char* const stds[] = { "-std=c99", "-std=c11", "-std=c17", "-std=c18" };
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(stds); i += 1u)
        {
            const int rc_si = BUSTER_WF_FX_RUN(root, fx->log, fx->cc, stds[i], "-c", stdint_u, "-o", obj);
            if (rc_si != 0)
            {
                wf_fx_fail(fx, "sys_redef: <stdint.h> failed under %s (exit %d)", stds[i], rc_si);
                wf_fx_print_file(fx->log);
            }
        }
    }
    if (!fx->quiet)
    {
        printf("sys_redef: %u failures (-isystem vs -I, <stdint.h> in c99/c11/c17/c18)\n", fx->bad - before);
    }
}

// C17 diagnostic pairs (#5636): each shard directory holds a manifest.tsv and units, one -bad unit with one constraint
// violation and one minimally changed -ok control per id; check_pairs.c compiles each unit alone, compile-only, with
// clang -std=c17 -pedantic-errors and with buster-cc -std=c17, and judges the diagnostic, the driver's refusal or compile
// and the location separately. The shard's digests, clang passing every pair at the manifest's lines and the checker's
// self-test are required, and buster-cc passing every pair at those lines (EXTRA is a TSV of every run). The required
// diagnostics, the pairs by clause and the tokens that no reader may step over follow.
static void wf_fx_diag(WfFx* fx)
{
    char exe[BUSTER_WF_FX_PATH], shard[BUSTER_WF_FX_PATH], work[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, exe, "check_pairs");
    wf_fx_out(fx, work, "c17-diag-01");
    wf_fx_in(fx, shard, "diag/c17-diag-01");
    if (wf_fx_build_checker(fx, "src/samples/compiler/diag/check_pairs.c", exe) && wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making the pairs' directory"))
    {
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "--version"), "clang --version");
        printf("reference: ");
        wf_fx_print_file(fx->log);
        wf_fx_checker(fx, "check_pairs", (const char* const[]){ exe, shard, work, fx->clang, fx->cc, fx->extra[0] != '\0' ? fx->extra : NULL, NULL });
    }
    wf_fx_required(fx);
    // Each pair is C17's, by its clause, and clang takes the valid unit with -pedantic-errors. The other two lists have GNU
    // units and several units for one rule, so they don't count.
    const uint32_t pairs = BUSTER_WF_FX_SHARD_PAIRS + wf_fx_check_clauses(fx);
    printf("diagnostics: %u C17 pairs, each a required diagnostic and its control (#5636)\n", pairs);
    if (pairs < BUSTER_WF_FX_PAIRS_MIN)
    {
        wf_fx_fail(fx, "diagnostics: %u C17 pairs, and there must be %u", pairs, BUSTER_WF_FX_PAIRS_MIN);
    }
    wf_fx_tokens(fx);
    wf_fx_diag_sys_redef(fx);
}

// ---------------------------------------------------------------------------
// 8. pptok: preprocessing tokens in every place a macro can put them (#5895)
// ---------------------------------------------------------------------------

// wf_pptok compiles each spelling in each place with buster-cc and compares the refusal or the value with expected.tsv,
// which clang and gcc wrote. known.tsv lists the cells known to be wrong, by issue, with their wrong answer; a new one
// fails, and so does a listed one that is right or wrong in another way. clang only builds the tool. To add a spelling or
// a place, edit the tool's tables and write the answers again:
//   wf_pptok --refresh clang gcc src/samples/compiler/pptok/expected.tsv
static void wf_fx_pptok(WfFx* fx)
{
    char exe[BUSTER_WF_FX_PATH], expected[BUSTER_WF_FX_PATH], known[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, exe, "wf_pptok");
    wf_fx_in(fx, expected, "pptok/expected.tsv");
    wf_fx_in(fx, known, "pptok/known.tsv");
    if (wf_fx_build_checker(fx, "src/tests/compiler/pptok.c", exe))
    {
        wf_fx_checker(fx, "wf_pptok --self-test", (const char* const[]){ exe, "--self-test", NULL });
        wf_fx_checker(fx, "wf_pptok --check", (const char* const[]){ exe, "--check", fx->cc, expected, known, NULL });
    }
}

// ---------------------------------------------------------------------------
// 9. sema: types and constant expressions, form by form and place by place (#4961)
// ---------------------------------------------------------------------------

// wf_sema compiles each form in each place with the driver, and compares the refusal, the value or what the program prints
// with expected.tsv, which clang and gcc wrote; picks.tsv says whose answer counts where they differ. known.tsv lists the
// cells known to be wrong, by issue, with their wrong answer; a new one fails, and so does a listed one that is right or
// wrong in another way. At LEVEL, buster-opt's, known-opt.tsv has where it differs from buster-cc. clang builds the
// tool and links the programs. To add a form or a place, edit the tables in tests/compiler/sema_cells.c and write the
// answers again:
//   wf_sema --refresh clang gcc src/samples/compiler/sema/expected.tsv src/samples/compiler/sema/picks.tsv
static void wf_fx_sema(WfFx* fx, const char* level)
{
    char exe[BUSTER_WF_FX_PATH], expected[BUSTER_WF_FX_PATH], picks[BUSTER_WF_FX_PATH], known[BUSTER_WF_FX_PATH], over[BUSTER_WF_FX_PATH];
    char both[2 * BUSTER_WF_FX_PATH];
    wf_fx_out(fx, exe, "wf_sema");
    wf_fx_in(fx, expected, "sema/expected.tsv");
    wf_fx_in(fx, picks, "sema/picks.tsv");
    wf_fx_in(fx, known, "sema/known.tsv");
    wf_fx_in(fx, over, "sema/known-opt.tsv");
    snprintf(both, sizeof(both), "%s,%s", known, over);
    if (wf_fx_build_checker(fx, "src/tests/compiler/sema.c", exe))
    {
        if (level[0] == '\0')
        {
            wf_fx_checker(fx, "wf_sema --self-test", (const char* const[]){ exe, "--self-test", fx->clang, NULL });
            wf_fx_checker(fx, "wf_sema --check", (const char* const[]){ exe, "--check", fx->cc, expected, picks, known, fx->clang, NULL });
        }
        else
        {
            wf_fx_checker(fx, "wf_sema --check", (const char* const[]){ exe, "--check", fx->cc, expected, picks, both, fx->clang, "--", level, NULL });
        }
    }
}

// ---------------------------------------------------------------------------
// 10. preamble: the preamble pool's fixtures (#5992)
// ---------------------------------------------------------------------------
// A unit's object is the same from any batch as compiled alone. BUSTER_WF_CC is the production driver, or the msan gate's
// build, and EXTRA buster-wf (that build again).

#define BUSTER_WF_FX_BATCH_MAX 72u

typedef struct WfFxBatch WfFxBatch;
struct WfFxBatch
{
    // The group's directory: in src/samples/compiler/preamble, or in the temporary directory for the units written at run
    // time. `root` is src/samples/compiler/preamble itself, whose headers are in inc/; every other group's are beside
    // its units.
    const char* name;
    bool root;
    bool written;
    // Also as a batch without the pool, and as one in reverse order; both, as one without the pool in reverse order as well.
    bool no_pool;
    bool reverse;
    // Again by buster-wf.
    bool both_drivers;
    // The pooled batch must restore a preamble at least once.
    bool restores;
    // -MD: the depfiles of the pooled batches must be the same as alone too.
    bool depfiles;
    // Texts that the pooled batch's --preamble-stats line must hold, and one that every one of its objects must.
    const char* stats[4];
    const char* object_text;
    // Every unit alone must hold the string that starts with this text as clang's object does.
    const char* clang_text;
    const char* flags[4];
    uint32_t unit_count;
    const char* units[BUSTER_WF_FX_BATCH_MAX];
};

// Whether the file at PATH, read up to 64 KiB, holds TEXT, past any zero bytes.
static bool wf_fx_holds(const char* path, const char* text)
{
    static char buf[65536];
    FILE* const fp = fopen(path, "rb");
    const size_t n = fp != NULL ? fread(buf, 1u, sizeof(buf), fp) : 0u;
    if (fp != NULL)
    {
        fclose(fp);
    }
    return memmem(buf, n, text, strlen(text)) != NULL;
}

// The string in the file at PATH, read up to 64 KiB, that starts with TEXT, into OUT; an empty one when there is none.
static void wf_fx_string_at(const char* path, const char* text, char* out, size_t size)
{
    static char buf[65536];
    FILE* const fp = fopen(path, "rb");
    const size_t n = fp != NULL ? fread(buf, 1u, sizeof(buf) - 1u, fp) : 0u;
    if (fp != NULL)
    {
        fclose(fp);
    }
    buf[n] = '\0';
    const char* const at = memmem(buf, n, text, strlen(text));
    snprintf(out, size, "%s", at != NULL ? at : "");
}

// UNIT's object alone must spell its string that starts with TEXT as clang's does; the batches' objects equal that one.
static void wf_fx_as_clang(WfFx* fx, const char* group, const char* unit, const char* text)
{
    char object[BUSTER_WF_FX_PATH], ours[4096], theirs[4096];
    wf_fx_out(fx, object, "%s/alone/%.*so", group, (int)strlen(unit) - 1, unit);
    wf_fx_string_at(object, text, ours, sizeof(ours));
    wf_fx_out(fx, object, "%s/clang/%.*so", group, (int)strlen(unit) - 1, unit);
    wf_fx_string_at(object, text, theirs, sizeof(theirs));
    if (theirs[0] == '\0' || strcmp(ours, theirs) != 0)
    {
        wf_fx_fail(fx, "preamble %s: %s alone has\n  %s\nand clang\n  %s", group, unit, ours, theirs);
    }
}

// The log must hold each text of a NULL-terminated list, or one of COUNT.
static void wf_fx_need_stats(WfFx* fx, const char* what, const char* const* texts, uint32_t count)
{
    for (uint32_t i = 0u; i < count && texts[i] != NULL; i += 1u)
    {
        if (!wf_file_has(fx->log, texts[i]))
        {
            wf_fx_fail(fx, "%s: no \"%s\" in:", what, texts[i]);
            wf_fx_print_file(fx->log);
        }
    }
}

// Compares NAME.c's file of the suffix in the two directories.
static void wf_fx_same_output(WfFx* fx, const char* group, const char* mode, const char* unit, char suffix)
{
    char alone[BUSTER_WF_FX_PATH], batch[BUSTER_WF_FX_PATH];
    const int stem = (int)strlen(unit) - 1;
    wf_fx_out(fx, alone, "%s/alone/%.*s%c", group, stem, unit, suffix);
    wf_fx_out(fx, batch, "%s/%s/%.*s%c", group, mode, stem, unit, suffix);
    if (!wf_files_equal(alone, batch))
    {
        wf_fx_fail(fx, "preamble %s: %s's .%c in the %s differs from alone", group, unit, suffix, mode);
    }
}

static void wf_fx_batch(WfFx* fx, const WfFxBatch* group)
{
    static const char* const modes[4] = { "batch", "batch_nopre", "batch_rev", "batch_nopre_rev" };
    static char src[BUSTER_WF_FX_BATCH_MAX][BUSTER_WF_FX_PATH];
    const uint32_t before = fx->bad;
    char dir[BUSTER_WF_FX_PATH], include[BUSTER_WF_FX_PATH + 8], work[BUSTER_WF_FX_PATH], what[128];
    const char* argv[BUSTER_WF_FX_BATCH_MAX + 16u];
    uint32_t fixed = 0u;
    if (group->written)
    {
        wf_fx_out(fx, dir, "%s", group->name);
    }
    else
    {
        snprintf(dir, sizeof(dir), "%s/src/samples/compiler/preamble%s%s", fx->repo, group->root ? "" : "/", group->root ? "" : group->name);
    }
    snprintf(include, sizeof(include), "-I%s%s", dir, group->root ? "/inc" : "");
    argv[fixed++] = fx->cc;
    argv[fixed++] = "-c";
    argv[fixed++] = "-w";
    argv[fixed++] = include;
    for (uint32_t i = 0u; i < 4u && group->flags[i] != NULL; i += 1u)
    {
        argv[fixed++] = group->flags[i];
    }
    if (group->depfiles)
    {
        argv[fixed++] = "-MD";
    }
    wf_fx_out(fx, work, "%s/alone", group->name);
    bool ok = wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making a group's directory");
    for (uint32_t u = 0u; u < group->unit_count && ok; u += 1u)
    {
        snprintf(src[u], sizeof(src[u]), "%s/%s", dir, group->units[u]);
        argv[fixed] = src[u];
        argv[fixed + 1u] = NULL;
        ok = wf_fx_need(fx, wf_run_proc((char* const*)argv, work, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), group->units[u]);
    }
    if (group->clang_text != NULL && ok)
    {
        wf_fx_out(fx, work, "%s/clang", group->name);
        ok = wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making a group's directory for clang");
        argv[0] = fx->clang;
        for (uint32_t u = 0u; u < group->unit_count && ok; u += 1u)
        {
            argv[fixed] = src[u];
            argv[fixed + 1u] = NULL;
            ok = wf_fx_need(fx, wf_run_proc((char* const*)argv, work, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "clang on a unit");
            if (ok)
            {
                wf_fx_as_clang(fx, group->name, group->units[u], group->clang_text);
            }
        }
        argv[0] = fx->cc;
    }
    for (uint32_t m = 0u; m < 4u && ok; m += 1u)
    {
        const bool no_pool = (m & 1u) != 0u;
        const bool reverse = m >= 2u;
        if ((no_pool && !group->no_pool) || (reverse && !group->reverse))
        {
            continue;
        }
        uint32_t n = fixed;
        argv[n++] = no_pool ? "--no-preamble-pool" : "--preamble-stats";
        for (uint32_t u = 0u; u < group->unit_count; u += 1u)
        {
            argv[n++] = src[reverse ? group->unit_count - 1u - u : u];
        }
        argv[n] = NULL;
        snprintf(what, sizeof(what), "preamble %s, the %s", group->name, modes[m]);
        wf_fx_out(fx, work, "%s/%s", group->name, modes[m]);
        if (wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making a batch's directory") &&
            wf_fx_need(fx, wf_run_proc((char* const*)argv, work, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), what))
        {
            if (m == 0u)
            {
                wf_fx_need_stats(fx, what, group->stats, 4u);
                if (group->restores && (!wf_file_has(fx->log, "restored=") || wf_file_has(fx->log, "restored=0 ")))
                {
                    wf_fx_fail(fx, "%s restored no preamble", what);
                }
            }
            for (uint32_t u = 0u; u < group->unit_count; u += 1u)
            {
                wf_fx_same_output(fx, group->name, modes[m], group->units[u], 'o');
                if (group->depfiles && !no_pool)
                {
                    wf_fx_same_output(fx, group->name, modes[m], group->units[u], 'd');
                }
                if (group->object_text != NULL && m == 0u)
                {
                    char object[BUSTER_WF_FX_PATH];
                    wf_fx_out(fx, object, "%s/%s/%.*so", group->name, modes[m], (int)strlen(group->units[u]) - 1, group->units[u]);
                    if (!wf_fx_holds(object, group->object_text))
                    {
                        wf_fx_fail(fx, "%s: %s's object lost \"%s\"", what, group->units[u], group->object_text);
                    }
                }
            }
        }
    }
    if (!fx->quiet)
    {
        printf("preamble %s: %u failures over %u units\n", group->name, fx->bad - before, group->unit_count);
    }
}

// The runner's control: a group whose directory can't be made, a file having its name, must fail rather than run nothing.
static void wf_fx_batch_control(WfFx* fx)
{
    static const WfFxBatch group = {
        .name = "blocked",
        .written = true,
        .unit_count = 1u,
        .units = { "none.c" },
    };
    WfFx control = *fx;
    char path[BUSTER_WF_FX_PATH];
    control.bad = 0u;
    control.quiet = true;
    wf_fx_out(fx, path, "blocked");
    const bool written = wf_write_text(path, "");
    wf_fx_batch(&control, &group);
    if (!written || control.bad != 1u)
    {
        wf_fx_fail(fx, "the batch runner's control: a group without its directory must fail once, not %u times", control.bad);
    }
}

// The groups whose units are files.
static const WfFxBatch wf_fx_batches[] = {
    // Pooled batches of the 33 units in src/samples/compiler/preamble itself; buster-wf's --bench-restore asserts their
    // counts.
    {
        .name = "pool",
        .root = true,
        .unit_count = 33u,
        .units = {
            "a_1.c", "a_2.c", "a_3.c", "a_4.c", "big_1.c", "b_1.c", "b_22.c", "b_333.c", "l_1.c", "l_2.c", "m_mid.c",
            "l_3.c", "s_1.c", "s_2.c", "s_3.c", "t_1.c", "t_2.c", "t_3.c", "r_1.c", "r_2.c", "r_3.c", "f_1.c",
            "f_22.c", "f_333.c", "e_1.c", "e_2.c", "e_3.c", "c_1.c", "c_2.c", "c_3.c", "d_1.c", "d_2.c", "d_3.c",
        },
    },
    // Warm multi-TU batch macro-marking isolation (#5233 Part C): CLI -D across T1S/T1M/T1L/>56B, unit-local
    // #define/#undef, keyword-as-macro (kw_mac), __LINE__ dyn-line macros, and header replay.
    {
        .name = "mac",
        .no_pool = true,
        .flags = {
            "-DC1S=11",
            "-DCLI_MED_MACRO_16=22",
            "-DCLI_LONG_MACRO_OVER_TWENTY_FOUR_BYTES=33",
            "-DCLI_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST=44",
        },
        .unit_count = 4u,
        .units = { "m1.c", "m2.c", "m3.c", "m4.c" },
    },
    // A restored preamble keeps the source spelling of a header macro's long-double literal (#5448, #5611): stringizing an
    // ordinary header macro written as 1.2500L must keep 1.2500L, not reformat the value.
    {
        .name = "ldstr",
        .restores = true,
        .object_text = "1.2500L",
        .unit_count = 4u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c" },
    },
    // `#` and `##` in a batch spell a preamble's constants as alone (#6326). Two preambles in turn: spell.h is replayed, and
    // packed.h's captured state holds bodies and plans. The units' own texts differ in length, so one that lands on text that
    // a kept plan names shows.
    {
        .name = "spell",
        .no_pool = true,
        .reverse = true,
        .both_drivers = true,
        .restores = true,
        .stats = { "captured=2 ", "sticky=2 " },
        .object_text = "|10000000000UL|30000000000",
        .clang_text = "spelled:",
        .flags = { "-DCLI=30000000000" },
        .unit_count = 9u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c", "u5.c", "u6.c", "u7.c", "u8.c", "u9.c" },
    },
    // Plans with a paste in a call's argument (#6207), which later units take from the batch's templates with the paste's marks and
    // its hidden names. u1.c has no macro like SPLIT, whose parentheses don't match, some units behind it do, and u4.c and u6.c
    // define the pasted names otherwise. Each unit asserts its values.
    {
        .name = "paste",
        .no_pool = true,
        .reverse = true,
        .both_drivers = true,
        .unit_count = 6u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c", "u5.c", "u6.c" },
    },
    // Baked header-segment replay and validation bitmask regression (#5272 Phase 1 + #5273 Ideas 1 & 2): exercises
    // contiguous full-run (>32 macros) and multi-run vector copy, bitmask-AND overlap fallback, has_pdep ident_mac_ver
    // bumping, k0/k1/k2 and multi-word must_not_be_macro pass/fail on both seg 0 (wf_hdr_try_match_cold) and seg >= 1
    // (wf_hdr_seg_ok_cold), trivially-valid 0xfffe segments, and -MD.
    {
        .name = "hdr",
        .no_pool = true,
        .reverse = true,
        .depfiles = true,
        .unit_count = 9u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c", "u5.c", "u6.c", "u7.c", "u8.c", "u9.c" },
    },
    // Sticky warm reset (#5216): exercises undo_structs, undo_fn_sigs, undo_binds, undo_protos, saved_syms, undo_undefs
    // (including #undef + re-#define), post_memb_slots, sticky_src_hwm, pre_inl_emitted_dirty, post-preamble
    // macro/array/struct rollback, and sticky -> fallback same_ent -> sticky transitions.
    {
        .name = "stk",
        .no_pool = true,
        .reverse = true,
        .stats = { "sticky=3 " },
        .unit_count = 6u,
        .units = { "s1.c", "s2.c", "s3.c", "s4.c", "s5.c", "s6.c" },
    },
    // Types with qualifiers behind more than three pointers (#6008): two headers in turn give the same names different ones,
    // and each unit adds its own, so the numbers a restored preamble and a remembered phrase keep must still be theirs.
    {
        .name = "quals",
        .no_pool = true,
        .reverse = true,
        .restores = true,
        .object_text = "quals right",
        .unit_count = 6u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c", "u5.c", "u6.c" },
    },
    // Types that have rows (#6202), as above: two headers in turn give the same names and row numbers other meanings, and
    // each unit completes the headers' last enum in its own way or not at all (#6225), the last four behind one header, so
    // that the preamble which stays in the engine has to lose the enum's body. The names' visibility and `weak` stand in a
    // table beside the rows. The headers declare `[0]` and `[]` in opposite orders, and some units complete the header's `[]`,
    // which has to be open again in the next one, and in the header's own functions.
    // Unions and transparent unions change places between the headers, too, since their flags stand beside those of such enums.
    {
        .name = "rows",
        .no_pool = true,
        .reverse = true,
        .restores = true,
        .object_text = "rows right",
        .unit_count = 10u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c", "u5.c", "u6.c", "u7.c", "u8.c", "u9.c", "u10.c" },
    },
    // What objects ask for with `aligned` (#6063) stands beside their visibility: a unit that raises the headers' leaves them as they were.
    {
        .name = "aligns",
        .no_pool = true,
        .reverse = true,
        .restores = true,
        .object_text = "aligns right",
        .unit_count = 4u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c" },
    },
    // Code that can't run (#6319): a symbol that it alone names is taken back, and that alone mustn't keep the next unit from
    // taking over the headers' state.
    {
        .name = "dead",
        .no_pool = true,
        .reverse = true,
        .stats = { "sticky=4 " },
        .unit_count = 6u,
        .units = { "d1.c", "d2.c", "d3.c", "d4.c", "d5.c", "d6.c" },
    },
};

// Trivial partial-prefix admission filter (#5216): a tiny Lua-like 1-header prefix (<=15 macros, 0 binds, 0 structs) followed by
// distinct second headers is skipped rather than captured and restored, with byte-identical objects.
static void wf_fx_preamble_trivial(WfFx* fx)
{
    static const WfFxBatch group = {
        .name = "triv",
        .written = true,
        .stats = { "captured=0 " },
        .unit_count = 4u,
        .units = { "t1.c", "t2.c", "t3.c", "t4.c" },
    };
    char path[BUSTER_WF_FX_PATH], text[512];
    wf_fx_out(fx, path, "triv");
    bool ok = wf_mkdir_p(path);
    wf_fx_out(fx, path, "triv/triv_p.h");
    ok = ok && wf_write_text(path, "#ifndef TRIV_P_H\n#define TRIV_P_H\n#define TP_A 1\n#define TP_B 2\n#define TP_C 3\n#define TP_D 4\n#endif\n");
    for (uint32_t k = 1u; k <= 4u && ok; k += 1u)
    {
        snprintf(text, sizeof(text), "#define T_%u %u\n", k, k);
        wf_fx_out(fx, path, "triv/triv_%u.h", k);
        ok = wf_write_text(path, text);
        snprintf(text, sizeof(text), "#include \"triv_p.h\"\n#include \"triv_%u.h\"\nint triv_fn_%u(void) { return TP_A + TP_D + T_%u; }\n", k, k, k);
        wf_fx_out(fx, path, "triv/t%u.c", k);
        ok = ok && wf_write_text(path, text);
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing triv/"))
    {
        wf_fx_batch(fx, &group);
    }
}

// Writes unit k of neighbours/ into TEXT: 9,000 enums, whose values in the second have another type.
static void wf_fx_write_neighbour(char* text, size_t cap, uint32_t k)
{
    size_t at = 0u;
    for (uint32_t i = 0u; i < 9000u; i += 1u)
    {
        at += (size_t)snprintf(text + at, cap - at, k == 2u ? "enum e%u { c%u = 1L << 40 };\n" : "enum e%u { c%u };\n", i, i);
    }
    snprintf(text + at, cap - at, "extern enum e8999* last;\nint n%u = _Generic(last, enum e8998*: 1, enum e8999*: 2, default: 3) * 100 + (int)sizeof(enum e%u);\n", k, k);
}

// Writes count types with seven pointers to base, which differ in where they are qualified, and returns the text's end.
static size_t wf_fx_write_deep_types(char* text, size_t cap, size_t at, const char* base, uint32_t count)
{
    static const char* const quals[] = { "* ", "* const ", "* volatile ", "* const volatile " };
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        at += (size_t)snprintf(text + at, cap - at, "_Static_assert(sizeof(%s ", base);
        for (uint32_t level = 0u; level < 7u; level += 1u)
        {
            at += (size_t)snprintf(text + at, cap - at, "%s", quals[(i >> (2u * level)) & 3u]);
        }
        at += (size_t)snprintf(text + at, cap - at, ") == 8, \"\");\n");
    }
    return at;
}

// The rows of a unit are its own (#6194): no two of either group's units could share one table. The siblings also have a
// preamble in common, whose rows stay while the units' go. Each asks for the preamble's types again, and there is no room for
// a second row of each: they have to be found, also behind s4.c, which has no preamble, so that s5.c restores it in full.
static void wf_fx_preamble_neighbours(WfFx* fx)
{
    static const WfFxBatch groups[] = {
        {
            .name = "neighbours",
            .written = true,
            .no_pool = true,
            .reverse = true,
            .unit_count = 3u,
            .units = { "k1.c", "k2.c", "k3.c" },
        },
        {
            .name = "siblings",
            .written = true,
            .no_pool = true,
            .reverse = true,
            .stats = { "restored=4 sticky=2 " },
            .unit_count = 6u,
            .units = { "s1.c", "s2.c", "s3.c", "s4.c", "s5.c", "s6.c" },
        },
    };
    static const char* const bases[] = { "char", "short", "int", NULL, "long", "float" };
    static char text[1u << 21];
    char path[BUSTER_WF_FX_PATH];
    bool ok = true;
    for (uint32_t g = 0u; g < BUSTER_WF_FX_COUNT(groups) && ok; g += 1u)
    {
        wf_fx_out(fx, path, "%s", groups[g].name);
        ok = wf_mkdir_p(path);
        wf_fx_out(fx, path, "%s/common.h", groups[g].name);
        (void)wf_fx_write_deep_types(text, sizeof(text), 0u, "double", 1000u);
        ok = ok && wf_write_text(path, text);
        for (uint32_t k = 1u; k <= groups[g].unit_count && ok; k += 1u)
        {
            if (g == 0u)
            {
                wf_fx_write_neighbour(text, sizeof(text), k);
            }
            else if (bases[k - 1u] == NULL)
            {
                snprintf(text, sizeof(text), "int alone;\n");
            }
            else
            {
                size_t at = (size_t)snprintf(text, sizeof(text), "#include \"common.h\"\n");
                at = wf_fx_write_deep_types(text, sizeof(text), at, "double", 1000u);
                (void)wf_fx_write_deep_types(text, sizeof(text), at, bases[k - 1u], 8000u);
            }
            wf_fx_out(fx, path, "%s/%s", groups[g].name, groups[g].units[k - 1u]);
            ok = wf_write_text(path, text);
        }
        if (wf_fx_need(fx, ok ? 0 : 1, "writing neighbours/ and siblings/"))
        {
            wf_fx_batch(fx, &groups[g]);
        }
    }
}

// An enum that the preamble only declares has no body in the next unit again (#6225), whose refusal must say so. b1.c and
// b2.c have the pool capture the preamble, and b3.c completes the enum without touching anything else.
static void wf_fx_preamble_bodies(WfFx* fx)
{
    static const WfFxBatch group = {
        .name = "bodies",
        .no_pool = true,
        .reverse = true,
        .restores = true,
        .unit_count = 7u,
        .units = { "b1.c", "b2.c", "b6.c", "b7.c", "b3.c", "b4.c", "b5.c" },
    };
    wf_fx_batch(fx, &group);
    char dir[BUSTER_WF_FX_PATH], unit[4][BUSTER_WF_FX_PATH];
    static const char* const names[4] = { "b1.c", "b2.c", "b3.c", "refused.c" };
    wf_fx_out(fx, dir, "bodies/batch");
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        snprintf(unit[i], sizeof(unit[i]), "%s/src/samples/compiler/preamble/bodies/%s", fx->repo, names[i]);
    }
    // The MSan gate passes buster-wf in both slots. Only the production driver reports the source line.
    const char* const expected = strcmp(fx->cc, fx->extra) == 0 ? "refused.c): sizeof or _Alignof of an incomplete" :
                                                               "refused.c:2: error: sizeof or _Alignof of an incomplete";
    if (BUSTER_WF_FX_RUN(dir, fx->log, fx->cc, "-c", "-w", unit[0], unit[1], unit[2], unit[3]) != 1 || !wf_file_has(fx->log, expected))
    {
        wf_fx_fail(fx, "preamble bodies: refused.c isn't refused behind b3.c, which completes the enum");
        wf_fx_print_file(fx->log);
    }
}

// What a batch's units log about their names doesn't add up: 72 units with 2,000 weak and hidden names each, of which 66 fill
// the log that all of them would share.
static void wf_fx_preamble_links(WfFx* fx)
{
    static char names[BUSTER_WF_FX_BATCH_MAX][8];
    static char text[1u << 16];
    WfFxBatch group = {
        .name = "links",
        .written = true,
        .no_pool = true,
        .stats = { "sticky=70 " },
        .unit_count = BUSTER_WF_FX_BATCH_MAX,
    };
    char path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "links");
    bool ok = wf_mkdir_p(path);
    wf_fx_out(fx, path, "links/common.h");
    ok = ok && wf_write_text(path, "extern int common;\n");
    for (uint32_t k = 0u; k < group.unit_count && ok; k += 1u)
    {
        snprintf(names[k], sizeof(names[k]), "l%u.c", k);
        group.units[k] = names[k];
        size_t at = (size_t)snprintf(text, sizeof(text), "#include \"common.h\"\nextern __attribute__((weak, visibility(\"hidden\"))) int n0");
        for (uint32_t i = 1u; i < 2000u; i += 1u)
        {
            at += (size_t)snprintf(text + at, sizeof(text) - at, ", n%u", i);
        }
        snprintf(text + at, sizeof(text) - at, ";\nint* unit%u(void)\n{\n    return &n%u;\n}\n", k, k);
        wf_fx_out(fx, path, "links/%s", names[k]);
        ok = wf_write_text(path, text);
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing links/"))
    {
        wf_fx_batch(fx, &group);
    }
}

// The marks of `used` in a header stay with the units that include it (#6580). Between those, units give the same names no mark, and
// each has marks of its own.
static void wf_fx_preamble_used(WfFx* fx)
{
    static const WfFxBatch group = {
        .name = "used",
        .written = true,
        .no_pool = true,
        .reverse = true,
        .restores = true,
        .unit_count = 6u,
        .units = { "m0.c", "p1.c", "m2.c", "m3.c", "p4.c", "m5.c" },
    };
    char path[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "used");
    bool ok = wf_mkdir_p(path);
    for (uint32_t marked = 0u; marked < 2u && ok; marked += 1u)
    {
        wf_fx_out(fx, path, "used/%s", marked != 0u ? "m.h" : "p.h");
        FILE* const fp = fopen(path, "wb");
        ok = fp != NULL;
        for (uint32_t i = 0u; i < 200u && ok; i += 1u)
        {
            fprintf(fp, "typedef struct us_%u { int a, b[%u]; } us_%u;\n", i, i + 1u, i);
        }
        for (uint32_t i = 0u; i < 80u && ok; i += 1u)
        {
            // Of the marked ones, half have the mark apart from the definition.
            const char* const mark = marked != 0u ? "__attribute__((used)) " : "";
            fprintf(fp, "static inline %sint header_%u(void);\nstatic inline %sint header_%u(void) { return %u; }\n", (i & 1u) != 0u ? mark : "", i, (i & 1u) != 0u ? "" : mark, i, i);
        }
        ok = ok && fclose(fp) == 0;
    }
    for (uint32_t u = 0u; u < group.unit_count && ok; u += 1u)
    {
        wf_fx_out(fx, path, "used/%s", group.units[u]);
        FILE* const fp = fopen(path, "wb");
        ok = fp != NULL;
        if (ok)
        {
            fprintf(fp, "#include \"%c.h\"\n", group.units[u][0]);
        }
        for (uint32_t i = 0u; i < 40u && ok; i += 1u)
        {
            fprintf(fp, "static inline %sint own_%u(void) { return %u; }\n", (i + u) % 3u == 0u ? "__attribute__((used)) " : "", i, i);
        }
        ok = ok && fprintf(fp, "int unit_%u(void) { return header_%u(); }\n", u, u) > 0;
        ok = fp != NULL && fclose(fp) == 0 && ok;
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing used/"))
    {
        wf_fx_batch(fx, &group);
        for (uint32_t u = 0u; u < 2u; u += 1u)
        {
            wf_fx_out(fx, object, "used/batch/%c%u.o", u == 0u ? 'm' : 'p', u);
            WfFxLines names = wf_fx_view(object, WF_FX_NAMES);
            uint32_t header = 0u;
            uint32_t own = 0u;
            for (uint32_t i = 0u; i < names.count; i += 1u)
            {
                header += strstr(names.line[i], " header_") != NULL ? 1u : 0u;
                own += strstr(names.line[i], " own_") != NULL ? 1u : 0u;
            }
            wf_fx_free(&names);
            if (header != (u == 0u ? 80u : 1u) || own != (u == 0u ? 14u : 13u))
            {
                wf_fx_fail(fx, "preamble used: %s has %u functions of the header and %u of its own", object, header, own);
            }
        }
    }
}

// Adaptive small-batch breaker (#5216 / #5537 review): a 20-unit mixed batch (16 distinct full preambles followed by a 4-unit
// repeated-header tail) trips the per-batch breaker after 16 unseen preambles with 0 restores, trading off the late
// repeated tail. In --bench-batch, clearing the pool at each batch boundary resets the breaker so it trips again during
// every timed repetition (while --no-preamble-pool remains an independent CLI opt-out).
static void wf_fx_preamble_breaker(WfFx* fx)
{
    WfFxBatch group = {
        .name = "brk",
        .written = true,
        .no_pool = true,
        .stats = { "restored=0 ", "captured=0 ", "first_sight=16 ", "breaker_trips=1 " },
        .unit_count = 20u,
    };
    static const char* const bench_stats[5] = { "preamble pool:", "restored=0 ", "captured=0 ", "first_sight=48 ", "breaker_trips=3 " };
    static const char* const off_stats[1] = { "preamble pool: off" };
    char name[20][16], src[20][BUSTER_WF_FX_PATH], path[BUSTER_WF_FX_PATH], include[BUSTER_WF_FX_PATH + 2], text[512];
    wf_fx_out(fx, path, "brk");
    snprintf(include, sizeof(include), "-I%s", path);
    bool ok = wf_mkdir_p(path);
    wf_fx_out(fx, path, "brk/brk_tail.h");
    ok = ok && wf_write_text(path, "#ifndef BRK_TAIL_H\n#define BRK_TAIL_H\nstruct BrkPair { int a; int b; };\nextern int brk_tail_ext(struct BrkPair p);\n"
                                   "#define BRK_T1 11\n#define BRK_T2 22\n#endif\n");
    for (uint32_t i = 1u; i <= 20u && ok; i += 1u)
    {
        if (i <= 16u)
        {
            snprintf(text, sizeof(text), "#ifndef BRK_U_%u_H\n#define BRK_U_%u_H\n#define BRK_U_%u %u\nextern int brk_u_%u_ext(int x);\n#endif\n", i, i, i, i, i);
            wf_fx_out(fx, path, "brk/brk_u_%u.h", i);
            ok = wf_write_text(path, text);
            snprintf(text, sizeof(text), "#include \"brk_u_%u.h\"\nint brk_fn_%u(int x) { return brk_u_%u_ext(x + BRK_U_%u); }\n", i, i, i, i);
        }
        else
        {
            snprintf(text, sizeof(text), "#include \"brk_tail.h\"\nint brk_fn_%u(int x) { struct BrkPair p = { x + BRK_T1, BRK_T2 + %u }; return brk_tail_ext(p); }\n", i, i);
        }
        snprintf(name[i - 1u], sizeof(name[i - 1u]), "b%u.c", i);
        group.units[i - 1u] = name[i - 1u];
        wf_fx_out(fx, src[i - 1u], "brk/%s", name[i - 1u]);
        ok = ok && wf_write_text(src[i - 1u], text);
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing brk/"))
    {
        for (uint32_t off = 0u; off < 2u; off += 1u)
        {
            const char* argv[32];
            uint32_t n = 0u;
            argv[n++] = fx->extra;
            argv[n++] = "--bench-batch";
            argv[n++] = off == 0u ? "2" : "1";
            if (off != 0u)
            {
                argv[n++] = "--no-preamble-pool";
            }
            argv[n++] = include;
            argv[n++] = "--";
            for (uint32_t i = 0u; i < 20u; i += 1u)
            {
                argv[n++] = src[i];
            }
            argv[n] = NULL;
            const char* const what = off == 0u ? "--bench-batch 2" : "--bench-batch 1 --no-preamble-pool";
            if (wf_fx_need(fx, wf_run_proc((char* const*)argv, NULL, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), what))
            {
                wf_fx_need_stats(fx, what, off == 0u ? bench_stats : off_stats, off == 0u ? 5u : 1u);
            }
        }
        wf_fx_batch(fx, &group);
    }
}

// Stray byte in a preamble macro body (#5450 review): the preamble pseudo-unit parses a macro body whose stray byte is
// discarded; a later TU redefines the discarding macro and expands the parsed body into active code. The preamble must not be
// cached with a replayable WF_TOK_STRAY while the per-unit scan flag resets, so the pooled batch and the standalone later
// TU both fail with the stray diagnostic. The header's #pragma pack keeps the header recorder from replaying the header, so
// the preamble pseudo-unit lexes it and materializes STRAY_BODY's body.
static void wf_fx_preamble_stray(WfFx* fx)
{
    // The first unit and one like it: valid, alone and in a batch, whose preamble isn't captured.
    static const WfFxBatch valid = {
        .name = "stray",
        .stats = { "captured=0 " },
        .unit_count = 2u,
        .units = { "stray_1.c", "stray_1b.c" },
    };
    static const char* const modes[3] = { "alone", "a pooled batch", "a batch without the pool" };
    char dir[BUSTER_WF_FX_PATH], include[BUSTER_WF_FX_PATH + 2], first[BUSTER_WF_FX_PATH], later[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH], work[BUSTER_WF_FX_PATH];
    wf_fx_batch(fx, &valid);
    wf_fx_in(fx, dir, "preamble/stray");
    snprintf(include, sizeof(include), "-I%s", dir);
    wf_fx_in(fx, first, "preamble/stray/stray_1.c");
    wf_fx_in(fx, later, "preamble/stray/stray_2.c");
    wf_fx_out(fx, work, "stray/refused");
    wf_fx_out(fx, object, "stray/refused/stray_2.o");
    wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making stray/refused");
    for (uint32_t m = 0u; m < 3u; m += 1u)
    {
        // A NULL ends the arguments: the first unit is only in the batches, and the option only in the last.
        const int rc = m == 0u ? BUSTER_WF_FX_RUN(work, fx->log, fx->cc, "-c", "-w", include, later)
                               : BUSTER_WF_FX_RUN(work, fx->log, fx->cc, "-c", "-w", include, first, later, m == 2u ? "--no-preamble-pool" : NULL);
        if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, "stray '@' in program") || wf_path_exists(object))
        {
            wf_fx_fail(fx, "preamble stray: the later unit in %s is not refused with the stray diagnostic and no object (exit %d):", modes[m], rc);
            wf_fx_print_file(fx->log);
        }
    }
}

// Parses `<key><unsigned>` from a log file; returns UINT32_MAX when absent.
static uint32_t wf_fx_parse_stat(const char* path, const char* key)
{
    static char buf[65536];
    uint32_t val = UINT32_MAX;
    FILE* const fp = fopen(path, "rb");
    const size_t n = fp != NULL ? fread(buf, 1u, sizeof(buf) - 1u, fp) : 0u;
    if (fp != NULL)
    {
        fclose(fp);
    }
    buf[n] = '\0';
    const char* const p = strstr(buf, key);
    if (p != NULL)
    {
        const char* q = p + strlen(key);
        if (*q >= '0' && *q <= '9')
        {
            uint32_t acc = 0u;
            while (*q >= '0' && *q <= '9')
            {
                acc = acc * 10u + (uint32_t)(*q - '0');
                q += 1;
            }
            val = acc;
        }
    }
    return val;
}

static bool wf_fx_write_padded_c(const char* path, const char* head, const char* tail, size_t pad_bytes)
{
    bool ok = false;
    FILE* const fp = fopen(path, "wb");
    if (fp != NULL)
    {
        static char spaces[4096];
        if (spaces[0] == '\0')
        {
            memset(spaces, ' ', sizeof(spaces));
        }
        const size_t hlen = strlen(head);
        const size_t tlen = strlen(tail);
        ok = (hlen == 0u || fwrite(head, 1u, hlen, fp) == hlen) && fwrite("/*", 1u, 2u, fp) == 2u;
        size_t rem = pad_bytes;
        while (ok && rem > 0u)
        {
            const size_t chunk = rem < sizeof(spaces) ? rem : sizeof(spaces);
            ok = fwrite(spaces, 1u, chunk, fp) == chunk;
            rem -= chunk;
        }
        ok = ok && fwrite("*/\n", 1u, 3u, fp) == 3u && (tlen == 0u || fwrite(tail, 1u, tlen, fp) == tlen);
        if (fclose(fp) != 0)
        {
            ok = false;
        }
    }
    return ok;
}

// First-seen preamble bucketing on unordered large CLI batches (>=256 units, #6333):
// 1. Interleaved 260-unit batch across two directories (distinct quoted headers with the same name,
//    #define-prefixed preambles, shared angled headers, and no-block units) boosts sticky hits from 0 to >=200
//    and produces byte-identical .o and -MD .d outputs vs --no-preamble-pool and standalone compiles.
// 2. Duplicate .o basenames fall back to CLI order so the later unit still wins.
// 3. A missing file falls back to CLI order, stopping at the missing file without compiling later units.
// 4. @manifest with 260 interleaved jobs preserves strict manifest order (sticky=0).
// 5. Two 4.5 MiB units exercise >64 KiB multi-read/fstat buffering and the 8 MiB source-cap fallback,
//    preserving CLI order (sticky=0) and byte-identical .o and -MD .d outputs for buffered and post-cap units.
static void wf_fx_preamble_bucket(WfFx* fx)
{
    enum
    {
        BKT_N = 260u,
    };
    static char src[BKT_N][BUSTER_WF_FX_PATH];
    static char mf_buf[BKT_N * (BUSTER_WF_FX_PATH + 128u)];
    const uint32_t before = fx->bad;
    char path[BUSTER_WF_FX_PATH], inc[BUSTER_WF_FX_PATH + 4], work[BUSTER_WF_FX_PATH], text[512];
    const char* argv[BKT_N + 16u];

    wf_fx_out(fx, path, "bkt/inc");
    snprintf(inc, sizeof(inc), "-I%s", path);
    bool ok = wf_mkdir_p(path);
    wf_fx_out(fx, path, "bkt/sub_a");
    ok = ok && wf_mkdir_p(path);
    wf_fx_out(fx, path, "bkt/sub_b");
    ok = ok && wf_mkdir_p(path);

    wf_fx_out(fx, path, "bkt/sub_a/h1.h");
    ok = ok && wf_write_text(path, "#ifndef BKT_H1_A\n#define BKT_H1_A\nstruct BktA { int a; int b; };\nextern int bkt_ext_a(struct BktA x);\n#define BKT_H1_V 101\n#endif\n");
    wf_fx_out(fx, path, "bkt/sub_b/h1.h");
    ok = ok && wf_write_text(path, "#ifndef BKT_H1_B\n#define BKT_H1_B\nstruct BktB { int a; int b; };\nextern int bkt_ext_b(struct BktB x);\n#define BKT_H1_V 202\n#endif\n");
    wf_fx_out(fx, path, "bkt/inc/h2.h");
    ok = ok && wf_write_text(path, "#ifndef BKT_H2\n#define BKT_H2\nstruct BktC { int a; int b; };\nextern int bkt_ext_c(struct BktC x);\n#define BKT_H2_V 303\n"
                                   "#define BKT_S1(x) #x\n#define BKT_S(x) BKT_S1(x)\n#define BKT_BIG 10000000000\n#define BKT_TEXT BKT_S(text BKT_BIG)\n#endif\n");
    wf_fx_out(fx, path, "bkt/inc/h3.h");
    ok = ok && wf_write_text(path, "#ifndef BKT_H3\n#define BKT_H3\nstruct BktD { int a; int b; };\nextern int bkt_ext_d(struct BktD x);\n#ifdef BKT_TEST_FEAT\n#define BKT_H3_V 404\n#else\n#define BKT_H3_V 4\n#endif\n#endif\n");

    for (uint32_t i = 0u; i < BKT_N && ok; i += 1u)
    {
        const uint32_t grp = i & 3u;
        if (grp == 0u)
        {
            wf_fx_out(fx, src[i], "bkt/sub_a/u%03u.c", i);
            snprintf(text, sizeof(text), "#include \"h1.h\"\nint bkt_fn_%u(int x) { struct BktA s = { x, BKT_H1_V + %u }; return bkt_ext_a(s); }\n", i, i);
        }
        else if (grp == 1u)
        {
            wf_fx_out(fx, src[i], "bkt/sub_b/u%03u.c", i);
            snprintf(text, sizeof(text), "#include \"h1.h\"\nint bkt_fn_%u(int x) { struct BktB s = { x, BKT_H1_V + %u }; return bkt_ext_b(s); }\n", i, i);
        }
        else if (grp == 2u)
        {
            wf_fx_out(fx, src[i], "bkt/sub_a/u%03u.c", i);
            snprintf(text, sizeof(text), "#define BKT_TEST_FEAT\n#include <h3.h>\nint bkt_fn_%u(int x) { struct BktD s = { x, BKT_H3_V + %u }; return bkt_ext_d(s); }\n", i, i);
        }
        else if (i >= 240u)
        {
            wf_fx_out(fx, src[i], "bkt/sub_b/u%03u.c", i);
            snprintf(text, sizeof(text), "int bkt_fn_%u(int x) { return x + %u; }\n", i, i);
        }
        else
        {
            wf_fx_out(fx, src[i], "bkt/%s/u%03u.c", ((i >> 2) & 1u) == 0u ? "sub_a" : "sub_b", i);
            snprintf(text, sizeof(text), "#include <h2.h>\nint bkt_fn_%u(int x) { struct BktC s = { x, BKT_H2_V + %u }; return bkt_ext_c(s); }\n"
                     "const char *const bkt_own_%u = BKT_S(unit %u);\nconst char bkt_text_%u[] = BKT_TEXT BKT_S(BKT_BIG);\n", i, i, i, i, i);
        }
        ok = wf_write_text(src[i], text);
    }

    if (wf_fx_need(fx, ok ? 0 : 1, "writing bkt/"))
    {
        // 1a. Interleaved 260-unit pooled batch: grouping must drive sticky hits from 0 to >=200.
        wf_fx_out(fx, work, "bkt/pooled");
        uint32_t n = 0u;
        argv[n++] = fx->cc;
        argv[n++] = "-c";
        argv[n++] = "-w";
        argv[n++] = inc;
        argv[n++] = "--preamble-stats";
        for (uint32_t i = 0u; i < BKT_N; i += 1u)
        {
            argv[n++] = src[i];
        }
        argv[n] = NULL;
        if (wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making bkt/pooled") &&
            wf_fx_need(fx, wf_run_proc((char* const*)argv, work, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "preamble bucket pooled"))
        {
            const uint32_t sticky = wf_fx_parse_stat(fx->log, "sticky=");
            if (sticky == UINT32_MAX || sticky < 200u)
            {
                wf_fx_fail(fx, "preamble bucket: expected sticky>=200 on interleaved 260-unit batch, got %u:", sticky);
                wf_fx_print_file(fx->log);
            }
        }

        // 1b. Pooled -MD and --no-preamble-pool -MD: all 260 .o and .d outputs must match byte-for-byte.
        char work_md[BUSTER_WF_FX_PATH], work_np[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, work_md, "bkt/pooled_md");
        wf_fx_out(fx, work_np, "bkt/nopool_md");
        n = 0u;
        argv[n++] = fx->cc;
        argv[n++] = "-c";
        argv[n++] = "-w";
        argv[n++] = inc;
        argv[n++] = "-MD";
        for (uint32_t i = 0u; i < BKT_N; i += 1u)
        {
            argv[n++] = src[i];
        }
        argv[n] = NULL;
        const bool md_ok = wf_fx_need(fx, wf_mkdir_p(work_md) ? 0 : 1, "making bkt/pooled_md") &&
                           wf_fx_need(fx, wf_run_proc((char* const*)argv, work_md, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "preamble bucket pooled -MD");
        n = 0u;
        argv[n++] = fx->cc;
        argv[n++] = "-c";
        argv[n++] = "-w";
        argv[n++] = inc;
        argv[n++] = "-MD";
        argv[n++] = "--no-preamble-pool";
        for (uint32_t i = 0u; i < BKT_N; i += 1u)
        {
            argv[n++] = src[i];
        }
        argv[n] = NULL;
        const bool np_ok = wf_fx_need(fx, wf_mkdir_p(work_np) ? 0 : 1, "making bkt/nopool_md") &&
                           wf_fx_need(fx, wf_run_proc((char* const*)argv, work_np, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "preamble bucket nopool -MD");
        if (md_ok && np_ok)
        {
            for (uint32_t i = 0u; i < BKT_N; i += 1u)
            {
                char a[BUSTER_WF_FX_PATH], b[BUSTER_WF_FX_PATH], c[BUSTER_WF_FX_PATH];
                wf_fx_out(fx, a, "bkt/pooled/u%03u.o", i);
                wf_fx_out(fx, b, "bkt/pooled_md/u%03u.o", i);
                wf_fx_out(fx, c, "bkt/nopool_md/u%03u.o", i);
                if (!wf_files_equal(a, c) || !wf_files_equal(b, c))
                {
                    wf_fx_fail(fx, "preamble bucket: u%03u.o differs from --no-preamble-pool", i);
                    break;
                }
                wf_fx_out(fx, b, "bkt/pooled_md/u%03u.d", i);
                wf_fx_out(fx, c, "bkt/nopool_md/u%03u.d", i);
                if (!wf_files_equal(b, c))
                {
                    wf_fx_fail(fx, "preamble bucket: u%03u.d differs from --no-preamble-pool", i);
                    break;
                }
            }
            // Spot standalone check across all 5 categories.
            static const uint32_t spots[5] = { 0u, 1u, 2u, 3u, 259u };
            wf_fx_out(fx, work, "bkt/alone");
            if (wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making bkt/alone"))
            {
                for (uint32_t s = 0u; s < 5u; s += 1u)
                {
                    const uint32_t idx = spots[s];
                    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(work, fx->log, fx->cc, "-c", "-w", inc, "-MD", src[idx]), "preamble bucket spot alone"))
                    {
                        char a[BUSTER_WF_FX_PATH], b[BUSTER_WF_FX_PATH];
                        wf_fx_out(fx, a, "bkt/alone/u%03u.o", idx);
                        wf_fx_out(fx, b, "bkt/pooled/u%03u.o", idx);
                        if (!wf_files_equal(a, b))
                        {
                            wf_fx_fail(fx, "preamble bucket: u%03u.o differs from standalone", idx);
                        }
                        wf_fx_out(fx, a, "bkt/alone/u%03u.d", idx);
                        wf_fx_out(fx, b, "bkt/pooled_md/u%03u.d", idx);
                        if (!wf_files_equal(a, b))
                        {
                            wf_fx_fail(fx, "preamble bucket: u%03u.d differs from standalone", idx);
                        }
                    }
                }
            }
        }

        // 2. Duplicate .o basename: sub_a/dup.c appears after sub_b/dup.c in CLI order, while sub_a's
        //    preamble bucket opens at index 0. Grouping would invert their order; fallback keeps sub_a/dup.c winning.
        char dup_a[BUSTER_WF_FX_PATH], dup_b[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, dup_a, "bkt/sub_a/dup.c");
        wf_fx_out(fx, dup_b, "bkt/sub_b/dup.c");
        if (wf_fx_need(fx, (wf_write_text(dup_a, "#include \"h1.h\"\nint bkt_dup(void) { return 11 + BKT_H1_V; }\n") &&
                            wf_write_text(dup_b, "#include \"h1.h\"\nint bkt_dup(void) { return 22 + BKT_H1_V; }\n"))
                               ? 0
                               : 1,
                       "writing bkt dup.c"))
        {
            char dup_alone[BUSTER_WF_FX_PATH], dup_batch[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, dup_alone, "bkt/dup_alone");
            wf_fx_out(fx, dup_batch, "bkt/dup_batch");
            n = 0u;
            argv[n++] = fx->cc;
            argv[n++] = "-c";
            argv[n++] = "-w";
            argv[n++] = inc;
            argv[n++] = src[0];
            argv[n++] = dup_b;
            argv[n++] = dup_a;
            for (uint32_t i = 1u; i < 256u; i += 1u)
            {
                argv[n++] = src[i];
            }
            argv[n] = NULL;
            if (wf_fx_need(fx, wf_mkdir_p(dup_alone) && wf_mkdir_p(dup_batch) ? 0 : 1, "making bkt/dup dirs") &&
                wf_fx_need(fx, BUSTER_WF_FX_RUN(dup_alone, fx->log, fx->cc, "-c", "-w", inc, dup_a), "preamble bucket dup alone") &&
                wf_fx_need(fx, wf_run_proc((char* const*)argv, dup_batch, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "preamble bucket dup batch"))
            {
                char a[BUSTER_WF_FX_PATH], b[BUSTER_WF_FX_PATH];
                wf_fx_out(fx, a, "bkt/dup_alone/dup.o");
                wf_fx_out(fx, b, "bkt/dup_batch/dup.o");
                if (!wf_files_equal(a, b))
                {
                    wf_fx_fail(fx, "preamble bucket: duplicate .o basename did not keep last CLI unit");
                }
            }
        }

        // 3. Missing file at index 10: must fall back to CLI order, emit u009.o, report missing_10.c, and not emit u012.o.
        char missing_path[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, missing_path, "bkt/missing_10.c");
        wf_fx_out(fx, work, "bkt/miss");
        if (wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making bkt/miss"))
        {
            n = 0u;
            argv[n++] = fx->cc;
            argv[n++] = "-c";
            argv[n++] = "-w";
            argv[n++] = inc;
            for (uint32_t i = 0u; i < BKT_N; i += 1u)
            {
                argv[n++] = i == 10u ? missing_path : src[i];
            }
            argv[n] = NULL;
            const int rc = wf_run_proc((char* const*)argv, work, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT);
            char o9[BUSTER_WF_FX_PATH], o12[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, o9, "bkt/miss/u009.o");
            wf_fx_out(fx, o12, "bkt/miss/u012.o");
            if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, "missing_10.c") || !wf_path_exists(o9) || wf_path_exists(o12))
            {
                wf_fx_fail(fx, "preamble bucket: missing file did not preserve CLI failure order (exit %d, u009=%d, u012=%d):",
                           rc, (int)wf_path_exists(o9), (int)wf_path_exists(o12));
                wf_fx_print_file(fx->log);
            }
        }

        // 4. @manifest with 260 interleaved jobs must keep strict manifest order (sticky=0).
        char mf_path[BUSTER_WF_FX_PATH], mf_arg[BUSTER_WF_FX_PATH + 2];
        wf_fx_out(fx, work, "bkt/mf");
        wf_fx_out(fx, mf_path, "bkt/mf.manifest");
        snprintf(mf_arg, sizeof(mf_arg), "@%s", mf_path);
        size_t pos = (size_t)snprintf(mf_buf, sizeof(mf_buf), "#buster-wf-manifest-v1\n");
        for (uint32_t i = 0u; i < BKT_N && pos + BUSTER_WF_FX_PATH + 64u < sizeof(mf_buf); i += 1u)
        {
            pos += (size_t)snprintf(mf_buf + pos, sizeof(mf_buf) - pos, "job m%u\nsrc %s\nobj u%03u.o\ndep \ntarget \n", i, src[i], i);
        }
        if (wf_fx_need(fx, wf_mkdir_p(work) && wf_write_text(mf_path, mf_buf) ? 0 : 1, "writing bkt/mf.manifest") &&
            wf_fx_need(fx, BUSTER_WF_FX_RUN(work, fx->log, fx->cc, "-w", inc, "--preamble-stats", mf_arg), "preamble bucket @manifest"))
        {
            if (!wf_file_has(fx->log, "sticky=0 "))
            {
                wf_fx_fail(fx, "preamble bucket: @manifest reordered jobs (expected sticky=0):");
                wf_fx_print_file(fx->log);
            }
        }

        // 5. Source-cap fallback (>8 MiB cumulative sources): unit 10 (4.5 MiB) exercises >64 KiB multi-read/fstat
        // buffering, unit 11 (4.5 MiB) trips the 8 MiB cap, and all 260 units compile in exact CLI order (sticky=0)
        // with byte-identical .o and -MD .d outputs across buffered (0..10) and post-cap (11..259) units.
        char cap_src_dir[BUSTER_WF_FX_PATH], big10[BUSTER_WF_FX_PATH], big11[BUSTER_WF_FX_PATH];
        char cap_pool[BUSTER_WF_FX_PATH], cap_np[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, cap_src_dir, "bkt/cap_src");
        wf_fx_out(fx, big10, "bkt/cap_src/u010.c");
        wf_fx_out(fx, big11, "bkt/cap_src/u011.c");
        wf_fx_out(fx, cap_pool, "bkt/cap_pooled");
        wf_fx_out(fx, cap_np, "bkt/cap_nopool");
        const size_t pad_4_5m = (size_t)4500u * 1024u;
        if (wf_fx_need(fx, (wf_mkdir_p(cap_src_dir) && wf_mkdir_p(cap_pool) && wf_mkdir_p(cap_np) &&
                            wf_fx_write_padded_c(big10, "#include <h2.h>\n", "int bkt_f010(void) { return 10 + BKT_H2_V; }\n", pad_4_5m) &&
                            wf_fx_write_padded_c(big11, "#define BKT_TEST_FEAT 1\n#include <h3.h>\n", "int bkt_f011(void) { return 11 + BKT_H3_V; }\n", pad_4_5m))
                               ? 0
                               : 1,
                       "writing bkt/cap_src big units"))
        {
            n = 0u;
            argv[n++] = fx->cc;
            argv[n++] = "-c";
            argv[n++] = "-w";
            argv[n++] = inc;
            argv[n++] = "-MD";
            argv[n++] = "--preamble-stats";
            for (uint32_t i = 0u; i < BKT_N; i += 1u)
            {
                argv[n++] = i == 10u ? big10 : (i == 11u ? big11 : src[i]);
            }
            argv[n] = NULL;
            const bool cap_ok = wf_fx_need(fx, wf_run_proc((char* const*)argv, cap_pool, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT),
                                           "preamble bucket cap-fallback -MD");
            if (cap_ok && !wf_file_has(fx->log, "sticky=0 "))
            {
                wf_fx_fail(fx, "preamble bucket: >8 MiB cap fallback did not preserve CLI order (expected sticky=0):");
                wf_fx_print_file(fx->log);
            }
            n = 0u;
            argv[n++] = fx->cc;
            argv[n++] = "-c";
            argv[n++] = "-w";
            argv[n++] = inc;
            argv[n++] = "-MD";
            argv[n++] = "--no-preamble-pool";
            for (uint32_t i = 0u; i < BKT_N; i += 1u)
            {
                argv[n++] = i == 10u ? big10 : (i == 11u ? big11 : src[i]);
            }
            argv[n] = NULL;
            const bool cap_np_ok = wf_fx_need(fx, wf_run_proc((char* const*)argv, cap_np, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT),
                                              "preamble bucket cap-fallback nopool -MD");
            if (cap_ok && cap_np_ok)
            {
                for (uint32_t i = 0u; i < BKT_N; i += 1u)
                {
                    char a[BUSTER_WF_FX_PATH], b[BUSTER_WF_FX_PATH];
                    wf_fx_out(fx, a, "bkt/cap_pooled/u%03u.o", i);
                    wf_fx_out(fx, b, "bkt/cap_nopool/u%03u.o", i);
                    if (!wf_files_equal(a, b))
                    {
                        wf_fx_fail(fx, "preamble bucket: cap-fallback u%03u.o differs from --no-preamble-pool", i);
                        break;
                    }
                    wf_fx_out(fx, a, "bkt/cap_pooled/u%03u.d", i);
                    wf_fx_out(fx, b, "bkt/cap_nopool/u%03u.d", i);
                    if (!wf_files_equal(a, b))
                    {
                        wf_fx_fail(fx, "preamble bucket: cap-fallback u%03u.d differs from --no-preamble-pool", i);
                        break;
                    }
                }
            }
        }
    }
    if (!fx->quiet)
    {
        printf("preamble bucket: %u failures over %u units\n", fx->bad - before, (unsigned)BKT_N);
    }
}

#define BUSTER_WF_FX_DENSE_HEADERS 44u
#define BUSTER_WF_FX_DENSE_COND_HEADERS 10u
#define BUSTER_WF_FX_DENSE_REGULAR (BUSTER_WF_FX_DENSE_HEADERS - BUSTER_WF_FX_DENSE_COND_HEADERS)
#define BUSTER_WF_FX_DENSE_UNITS 12u
#define BUSTER_WF_FX_DENSE_FUNCS 32u
#define BUSTER_WF_FX_DENSE_FEATURES 10u
#define BUSTER_WF_FX_DENSE_OBJS 9u

// Writes dense_pool/dp_hNN.h: regular headers carry guards or #pragma once, macros, function-like macros, types and
// prototypes; the last ten are conditional-dispatch headers with four top-level guards and no includes or pragmas.
static bool wf_fx_dense_pool_header(WfFx* fx, uint32_t idx)
{
    static char text[1u << 16];
    char path[BUSTER_WF_FX_PATH];
    size_t at = 0u;
    bool ok = idx < BUSTER_WF_FX_DENSE_HEADERS;
    if (ok)
    {
        wf_fx_out(fx, path, "dense_pool/dp_h%02u.h", (unsigned)idx);
        if (idx < BUSTER_WF_FX_DENSE_REGULAR)
        {
            if ((idx & 1u) == 0u)
            {
                at += (size_t)snprintf(text + at, sizeof(text) - at, "#pragma once\n");
            }
            else
            {
                at += (size_t)snprintf(text + at, sizeof(text) - at, "#ifndef DP_H%02u_H\n#define DP_H%02u_H\n", (unsigned)idx, (unsigned)idx);
            }
            at += (size_t)snprintf(text + at, sizeof(text) - at,
                                   "#if DP_MODE >= 2\n#define DP_H%02u_HI 1\n#else\n#define DP_H%02u_HI 0\n#endif\n"
                                   "#ifdef DP_EXTRA\n#define DP_H%02u_EXTRA 1\n#else\n#define DP_H%02u_EXTRA 0\n#endif\n",
                                   (unsigned)idx, (unsigned)idx, (unsigned)idx, (unsigned)idx);
            for (uint32_t back = 1u; back <= 3u; back += 1u)
            {
                if (idx >= back)
                {
                    at += (size_t)snprintf(text + at, sizeof(text) - at, "#include \"dp_h%02u.h\"\n", (unsigned)(idx - back));
                }
            }
            for (uint32_t k = 0u; k < BUSTER_WF_FX_DENSE_FEATURES; k += 1u)
            {
                at += (size_t)snprintf(text + at, sizeof(text) - at,
                                       "#ifdef DP_H%02u_FEAT_%u\n#define DP_H%02u_F%u 1\n#else\n#define DP_H%02u_F%u 0\n#endif\n",
                                       (unsigned)idx, (unsigned)k, (unsigned)idx, (unsigned)k, (unsigned)idx, (unsigned)k);
            }
            at += (size_t)snprintf(text + at, sizeof(text) - at, "#if __has_include(\"dp_h%02u.h\")", (unsigned)((idx + 1u) % BUSTER_WF_FX_DENSE_HEADERS));
            for (uint32_t p = 1u; p < 5u; p += 1u)
            {
                const uint32_t target = (idx + 1u + p * 7u) % BUSTER_WF_FX_DENSE_HEADERS;
                at += (size_t)snprintf(text + at, sizeof(text) - at, " && __has_include(\"dp_h%02u.h\")", (unsigned)target);
            }
            at += (size_t)snprintf(text + at, sizeof(text) - at, "\n#define DP_H%02u_PROBES 1\n#else\n#define DP_H%02u_PROBES 0\n#endif\n",
                                   (unsigned)idx, (unsigned)idx);
            for (uint32_t k = 0u; k < BUSTER_WF_FX_DENSE_OBJS; k += 1u)
            {
                at += (size_t)snprintf(text + at, sizeof(text) - at, "#define DP_H%02u_M%u %u\n", (unsigned)idx, (unsigned)k,
                                       (unsigned)(100u + idx * 10u + k));
            }
            for (uint32_t j = 0u; j < BUSTER_WF_FX_DENSE_FUNCS; j += 1u)
            {
                if ((j & 1u) == 0u)
                {
                    at += (size_t)snprintf(text + at, sizeof(text) - at, "#define DP_H%02u_FN%02u(a, b) (((a) + (b) * 3 + %u) & 65535)\n",
                                           (unsigned)idx, (unsigned)j, (unsigned)(100u + idx * 17u + j * 3u));
                }
                else
                {
                    at += (size_t)snprintf(text + at, sizeof(text) - at, "#define DP_H%02u_FN%02u(x) (((x) * 5 + %u) & 65535)\n",
                                           (unsigned)idx, (unsigned)j, (unsigned)(200u + idx * 17u + j * 3u));
                }
            }
            at += (size_t)snprintf(text + at, sizeof(text) - at,
                                   "typedef struct dp_h%02u_pair {\n    int dp_h%02u_a;\n    long dp_h%02u_b;\n} dp_h%02u_pair_t;\n"
                                   "typedef struct dp_h%02u_pair dp_h%02u_alias_t;\n",
                                   (unsigned)idx, (unsigned)idx, (unsigned)idx, (unsigned)idx, (unsigned)idx, (unsigned)idx);
            at += (size_t)snprintf(text + at, sizeof(text) - at, "enum dp_h%02u_e {\n", (unsigned)idx);
            for (uint32_t j = 0u; j < BUSTER_WF_FX_DENSE_FUNCS; j += 1u)
            {
                if ((j & 1u) == 0u)
                {
                    at += (size_t)snprintf(text + at, sizeof(text) - at, "    dp_h%02u_e%02u = DP_H%02u_FN%02u(%u, %u),\n",
                                           (unsigned)idx, (unsigned)j, (unsigned)idx, (unsigned)j, (unsigned)(j + 1u), (unsigned)(j + 2u));
                }
                else
                {
                    at += (size_t)snprintf(text + at, sizeof(text) - at, "    dp_h%02u_e%02u = DP_H%02u_FN%02u(%u),\n",
                                           (unsigned)idx, (unsigned)j, (unsigned)idx, (unsigned)j, (unsigned)(j + 1u));
                }
            }
            at += (size_t)snprintf(text + at, sizeof(text) - at, "    dp_h%02u_sum = ", (unsigned)idx);
            for (uint32_t k = 0u; k < BUSTER_WF_FX_DENSE_OBJS; k += 1u)
            {
                at += (size_t)snprintf(text + at, sizeof(text) - at, "%sDP_H%02u_M%u", k == 0u ? "" : " + ", (unsigned)idx, (unsigned)k);
            }
            at += (size_t)snprintf(text + at, sizeof(text) - at, "\n};\n");
            at += (size_t)snprintf(text + at, sizeof(text) - at, "int dp_h%02u_proto(int dp_h%02u_p0, int dp_h%02u_p1);\n",
                                   (unsigned)idx, (unsigned)idx, (unsigned)idx);
            at += (size_t)snprintf(text + at, sizeof(text) - at, "int dp_h%02u_proto2(long dp_h%02u_q0, long dp_h%02u_q1);\n",
                                   (unsigned)idx, (unsigned)idx, (unsigned)idx);
            at += (size_t)snprintf(text + at, sizeof(text) - at,
                                   "enum { dp_h%02u_const = DP_H%02u_FN00(3, 4) + DP_H%02u_FN31(5) };\n",
                                   (unsigned)idx, (unsigned)idx, (unsigned)idx);
            if ((idx & 1u) != 0u)
            {
                at += (size_t)snprintf(text + at, sizeof(text) - at, "#endif\n");
            }
        }
        else
        {
            for (uint32_t state = 0u; state < 4u; state += 1u)
            {
                if ((state & 1u) == 0u)
                {
                    at += (size_t)snprintf(text + at, sizeof(text) - at, "#ifdef DP_STATE_%u\n", (unsigned)state);
                }
                else
                {
                    at += (size_t)snprintf(text + at, sizeof(text) - at, "#if defined(DP_STATE_%u)\n", (unsigned)state);
                }
                at += (size_t)snprintf(text + at, sizeof(text) - at, "#define DP_H%02u_SEL %u\n", (unsigned)idx, (unsigned)state);
                at += (size_t)snprintf(text + at, sizeof(text) - at, "#define DP_H%02u_B %u\n", (unsigned)idx,
                                       (unsigned)(100u + idx * 10u + state));
                at += (size_t)snprintf(text + at, sizeof(text) - at,
                                       "typedef struct dp_h%02u_s { int dp_h%02u_a; int dp_h%02u_b; } dp_h%02u_t;\n",
                                       (unsigned)idx, (unsigned)idx, (unsigned)idx, (unsigned)idx);
                at += (size_t)snprintf(text + at, sizeof(text) - at,
                                       "enum dp_h%02u_e { dp_h%02u_k0 = %u, dp_h%02u_k1 = %u };\n",
                                       (unsigned)idx, (unsigned)idx, (unsigned)(100u + idx + state), (unsigned)idx,
                                       (unsigned)(200u + idx + state));
                at += (size_t)snprintf(text + at, sizeof(text) - at, "int dp_h%02u_proto(int dp_h%02u_p0, int dp_h%02u_p1);\n",
                                       (unsigned)idx, (unsigned)idx, (unsigned)idx);
                at += (size_t)snprintf(text + at, sizeof(text) - at,
                                       "enum { dp_h%02u_val = DP_H%02u_B * 10 + DP_H%02u_SEL };\n#endif\n",
                                       (unsigned)idx, (unsigned)idx, (unsigned)idx);
            }
        }
        ok = at < sizeof(text) && wf_write_text(path, text);
    }
    return ok;
}

// Writes dense_pool/dp_all.h, the umbrella over all 44 headers.
static bool wf_fx_dense_pool_umbrella(WfFx* fx)
{
    static char text[1u << 14];
    char path[BUSTER_WF_FX_PATH];
    size_t at = 0u;
    wf_fx_out(fx, path, "dense_pool/dp_all.h");
    at += (size_t)snprintf(text + at, sizeof(text) - at,
                           "#ifndef DP_ALL_H\n#define DP_ALL_H\n#if DP_MODE >= 2\n#define DP_ALL_HI 1\n#else\n#define DP_ALL_HI 0\n#endif\n"
                           "#ifdef DP_EXTRA\n#define DP_ALL_EXTRA 1\n#else\n#define DP_ALL_EXTRA 0\n#endif\n");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_HEADERS; i += 1u)
    {
        at += (size_t)snprintf(text + at, sizeof(text) - at, "#include \"dp_h%02u.h\"\n", (unsigned)i);
    }
    at += (size_t)snprintf(text + at, sizeof(text) - at, "#endif\n");
    return at < sizeof(text) && wf_write_text(path, text);
}

// Writes dense_pool/uNN.c: four preamble groups of three units, with u00's main calling every unit.
static bool wf_fx_dense_pool_unit(WfFx* fx, uint32_t idx)
{
    static char text[1u << 14];
    char path[BUSTER_WF_FX_PATH];
    const uint32_t mode = idx / 3u;
    size_t at = 0u;
    wf_fx_out(fx, path, "dense_pool/u%02u.c", (unsigned)idx);
    at += (size_t)snprintf(text + at, sizeof(text) - at, "#define DP_MODE %u\n#define DP_STATE_%u 1\n", (unsigned)mode, (unsigned)mode);
    if (mode == 3u)
    {
        at += (size_t)snprintf(text + at, sizeof(text) - at, "#define DP_EXTRA 1\n");
    }
    at += (size_t)snprintf(text + at, sizeof(text) - at, "#include \"dp_all.h\"\n");
    if (idx == 0u)
    {
        at += (size_t)snprintf(text + at, sizeof(text) - at, "extern int printf(const char *, ...);\n");
        for (uint32_t u = 0u; u < BUSTER_WF_FX_DENSE_UNITS; u += 1u)
        {
            at += (size_t)snprintf(text + at, sizeof(text) - at, "unsigned long long dp_unit_%02u(unsigned long long seed);\n", (unsigned)u);
        }
    }
    at += (size_t)snprintf(text + at, sizeof(text) - at, "unsigned long long dp_unit_%02u(unsigned long long seed)\n{\n", (unsigned)idx);
    at += (size_t)snprintf(text + at, sizeof(text) - at,
                           "    struct dp_h%02u_pair value = { (int)(seed & 7u), (long)(seed & 3u) };\n", (unsigned)idx);
    at += (size_t)snprintf(text + at, sizeof(text) - at,
                           "    unsigned long long result = seed + (unsigned long long)DP_H%02u_M0 + (unsigned long long)DP_H%02u_M8;\n",
                           (unsigned)idx, (unsigned)idx);
    at += (size_t)snprintf(text + at, sizeof(text) - at,
                           "    result ^= (unsigned long long)DP_H%02u_FN00((int)value.dp_h%02u_a + 1, (int)value.dp_h%02u_b + 2);\n",
                           (unsigned)idx, (unsigned)idx, (unsigned)idx);
    at += (size_t)snprintf(text + at, sizeof(text) - at, "    result += (unsigned long long)DP_H%02u_FN31(3);\n", (unsigned)idx);
    at += (size_t)snprintf(text + at, sizeof(text) - at, "    result += (unsigned long long)dp_h%02u_e25;\n", (unsigned)idx);
    at += (size_t)snprintf(text + at, sizeof(text) - at, "    result += (unsigned long long)dp_h%02u_sum;\n", (unsigned)idx);
    at += (size_t)snprintf(text + at, sizeof(text) - at, "    result += (unsigned long long)sizeof(dp_h%02u_pair_t);\n", (unsigned)idx);
    at += (size_t)snprintf(text + at, sizeof(text) - at,
                           "    result += (unsigned long long)DP_ALL_HI + (unsigned long long)DP_ALL_EXTRA;\n"
                           "    result += (unsigned long long)(DP_H34_SEL + DP_H43_SEL);\n"
                           "    result += (unsigned long long)(dp_h34_val + dp_h43_val);\n"
                           "    return (result * 1099511628211ULL) ^ 0x9e3779b97f4a7c15ULL;\n}\n");
    if (idx == 0u)
    {
        at += (size_t)snprintf(text + at, sizeof(text) - at,
                               "\nint main(void)\n{\n    unsigned long long sum = 1469598103934665603ULL;\n");
        for (uint32_t u = 0u; u < BUSTER_WF_FX_DENSE_UNITS; u += 1u)
        {
            at += (size_t)snprintf(text + at, sizeof(text) - at,
                                   "    sum = (sum ^ dp_unit_%02u(%uULL)) * 1099511628211ULL;\n", (unsigned)u, (unsigned)(u + 1u));
        }
        at += (size_t)snprintf(text + at, sizeof(text) - at, "    printf(\"%%llu\\n\", sum);\n    return 0;\n}\n");
    }
    return at < sizeof(text) && wf_write_text(path, text);
}

// Bounded dense batch (#5349): 44 headers plus an umbrella and 12 units whose growing macro/type/header tree is checked
// byte for byte across the pooled batch, the batch without the preamble pool and standalone compiles, with and without
// -MD, and whose linked program must print what clang's build prints.
static void wf_fx_preamble_dense_pool(WfFx* fx)
{
    static char src[BUSTER_WF_FX_DENSE_UNITS][BUSTER_WF_FX_PATH];
    static char obj_batch[BUSTER_WF_FX_DENSE_UNITS][BUSTER_WF_FX_PATH];
    static char obj_nopool[BUSTER_WF_FX_DENSE_UNITS][BUSTER_WF_FX_PATH];
    static char obj_alone[BUSTER_WF_FX_DENSE_UNITS][BUSTER_WF_FX_PATH];
    const uint32_t before = fx->bad;
    char dir[BUSTER_WF_FX_PATH];
    bool ok = true;
    for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS; i += 1u)
    {
        wf_fx_out(fx, src[i], "dense_pool/u%02u.c", (unsigned)i);
        wf_fx_out(fx, obj_batch[i], "dense_pool/batch/u%02u.o", (unsigned)i);
        wf_fx_out(fx, obj_nopool[i], "dense_pool/nopool/u%02u.o", (unsigned)i);
        wf_fx_out(fx, obj_alone[i], "dense_pool/alone/u%02u.o", (unsigned)i);
    }
    wf_fx_out(fx, dir, "dense_pool");
    ok = wf_mkdir_p(dir);
    for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_HEADERS && ok; i += 1u)
    {
        ok = wf_fx_dense_pool_header(fx, i);
    }
    ok = ok && wf_fx_dense_pool_umbrella(fx);
    for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS && ok; i += 1u)
    {
        ok = wf_fx_dense_pool_unit(fx, i);
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing dense_pool/"))
    {
        char batch[BUSTER_WF_FX_PATH], nopool[BUSTER_WF_FX_PATH], alone[BUSTER_WF_FX_PATH];
        const char* argv[BUSTER_WF_FX_DENSE_UNITS + 8u];
        wf_fx_out(fx, batch, "dense_pool/batch");
        wf_fx_out(fx, nopool, "dense_pool/nopool");
        wf_fx_out(fx, alone, "dense_pool/alone");
        const bool dirs_ok = wf_mkdir_p(batch) && wf_mkdir_p(nopool) && wf_mkdir_p(alone);
        uint32_t n = 0u;
        argv[n++] = fx->cc;
        argv[n++] = "-c";
        argv[n++] = "-w";
        argv[n++] = "--preamble-stats";
        for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS; i += 1u)
        {
            argv[n++] = src[i];
        }
        argv[n] = NULL;
        bool batch_ok = dirs_ok && wf_fx_need(fx, wf_run_proc((char* const*)argv, batch, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "dense_pool pooled batch");
        if (batch_ok)
        {
            const uint32_t restored = wf_fx_parse_stat(fx->log, "restored=");
            if (restored == UINT32_MAX || restored == 0u)
            {
                wf_fx_fail(fx, "dense_pool: pooled batch restored no preamble (restored=%u)", restored);
                wf_fx_print_file(fx->log);
            }
        }
        n = 0u;
        argv[n++] = fx->cc;
        argv[n++] = "-c";
        argv[n++] = "-w";
        argv[n++] = "--no-preamble-pool";
        for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS; i += 1u)
        {
            argv[n++] = src[i];
        }
        argv[n] = NULL;
        const bool nopool_ok = dirs_ok && wf_fx_need(fx, wf_run_proc((char* const*)argv, nopool, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "dense_pool nopool batch");
        bool alone_ok = dirs_ok;
        for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS && alone_ok; i += 1u)
        {
            const char* one[8];
            uint32_t k = 0u;
            one[k++] = fx->cc;
            one[k++] = "-c";
            one[k++] = "-w";
            one[k++] = src[i];
            one[k] = NULL;
            alone_ok = wf_fx_need(fx, wf_run_proc((char* const*)one, alone, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "dense_pool unit alone");
        }
        bool objs_ok = batch_ok && nopool_ok && alone_ok;
        if (objs_ok)
        {
            for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS; i += 1u)
            {
                if (!wf_files_equal(obj_batch[i], obj_nopool[i]) || !wf_files_equal(obj_batch[i], obj_alone[i]))
                {
                    wf_fx_fail(fx, "dense_pool: u%02u.o differs across pooled, nopool and standalone compiles", (unsigned)i);
                }
            }
        }
        if (objs_ok)
        {
            char exe[BUSTER_WF_FX_PATH], ref_exe[BUSTER_WF_FX_PATH], want[BUSTER_WF_FX_PATH], got[BUSTER_WF_FX_PATH];
            const char* link_args[BUSTER_WF_FX_DENSE_UNITS + 8u];
            const char* ref_args[BUSTER_WF_FX_DENSE_UNITS + 12u];
            wf_fx_out(fx, exe, "dense_pool/wf_exe");
            wf_fx_out(fx, ref_exe, "dense_pool/ref_exe");
            uint32_t k = 0u;
            link_args[k++] = fx->clang;
            link_args[k++] = "-no-pie";
            link_args[k++] = "-o";
            link_args[k++] = exe;
            for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS; i += 1u)
            {
                link_args[k++] = obj_batch[i];
            }
            link_args[k] = NULL;
            k = 0u;
            ref_args[k++] = fx->clang;
            ref_args[k++] = "-O0";
            ref_args[k++] = "-w";
            ref_args[k++] = "-no-pie";
            ref_args[k++] = "-o";
            ref_args[k++] = ref_exe;
            for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS; i += 1u)
            {
                ref_args[k++] = src[i];
            }
            ref_args[k] = NULL;
            const bool ref_ok = wf_fx_need(fx, wf_run_proc((char* const*)ref_args, dir, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "dense_pool clang reference build");
            const bool link_ok = wf_fx_need(fx, wf_run_proc((char* const*)link_args, dir, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "dense_pool clang link");
            if (ref_ok && link_ok)
            {
                int want_rc = 0;
                int got_rc = 0;
                wf_fx_out(fx, want, "dense_pool/ref_stdout.txt");
                wf_fx_out(fx, got, "dense_pool/wf_stdout.txt");
                if (!wf_fx_programs_agree(ref_exe, want, &want_rc, exe, got, &got_rc))
                {
                    wf_fx_fail(fx, "dense_pool: linked program exits %d and clang's %d, or its stdout differs", got_rc, want_rc);
                    wf_fx_print_file(want);
                    printf("---\n");
                    wf_fx_print_file(got);
                }
            }
        }
        char batch_md[BUSTER_WF_FX_PATH], nopool_md[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, batch_md, "dense_pool/batch_md");
        wf_fx_out(fx, nopool_md, "dense_pool/nopool_md");
        const bool md_dirs = wf_mkdir_p(batch_md) && wf_mkdir_p(nopool_md);
        n = 0u;
        argv[n++] = fx->cc;
        argv[n++] = "-c";
        argv[n++] = "-w";
        argv[n++] = "-MD";
        for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS; i += 1u)
        {
            argv[n++] = src[i];
        }
        argv[n] = NULL;
        const bool md_ok = md_dirs && wf_fx_need(fx, wf_run_proc((char* const*)argv, batch_md, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "dense_pool pooled -MD batch");
        n = 0u;
        argv[n++] = fx->cc;
        argv[n++] = "-c";
        argv[n++] = "-w";
        argv[n++] = "-MD";
        argv[n++] = "--no-preamble-pool";
        for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS; i += 1u)
        {
            argv[n++] = src[i];
        }
        argv[n] = NULL;
        const bool md_nopool_ok = md_dirs && wf_fx_need(fx, wf_run_proc((char* const*)argv, nopool_md, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "dense_pool nopool -MD batch");
        if (md_ok && md_nopool_ok)
        {
            for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS; i += 1u)
            {
                char a[BUSTER_WF_FX_PATH], b[BUSTER_WF_FX_PATH];
                wf_fx_out(fx, a, "dense_pool/batch_md/u%02u.o", (unsigned)i);
                wf_fx_out(fx, b, "dense_pool/nopool_md/u%02u.o", (unsigned)i);
                if (!wf_files_equal(a, b))
                {
                    wf_fx_fail(fx, "dense_pool: u%02u.o differs with -MD", (unsigned)i);
                }
                wf_fx_out(fx, a, "dense_pool/batch_md/u%02u.d", (unsigned)i);
                wf_fx_out(fx, b, "dense_pool/nopool_md/u%02u.d", (unsigned)i);
                if (!wf_files_equal(a, b))
                {
                    wf_fx_fail(fx, "dense_pool: u%02u.d differs with -MD", (unsigned)i);
                }
            }
        }
    }
    if (!fx->quiet)
    {
        printf("preamble dense_pool: %u failures over %u units\n", fx->bad - before, (unsigned)BUSTER_WF_FX_DENSE_UNITS);
    }
}

// Compositional header replay must clear local-definition tables (ldef_ht, ldef_kw_mask) at every #include point so
// dependencies, plain-identifier guards, and keyword guards in later segments are recorded fresh (#6840).
static void wf_fx_preamble_compose_ldef(WfFx* fx)
{
    const uint32_t before = fx->bad;
    char root[BUSTER_WF_FX_PATH], inc_u[BUSTER_WF_FX_PATH], inc_sub[BUSTER_WF_FX_PATH];
    char h0[BUSTER_WF_FX_PATH], h1[BUSTER_WF_FX_PATH], h_val[BUSTER_WF_FX_PATH], h_val_w[BUSTER_WF_FX_PATH];
    char h_sym[BUSTER_WF_FX_PATH], h_sym_w[BUSTER_WF_FX_PATH], h_kw[BUSTER_WF_FX_PATH], h_kw_w[BUSTER_WF_FX_PATH];
    char t0[BUSTER_WF_FX_PATH], t1[BUSTER_WF_FX_PATH], v0[BUSTER_WF_FX_PATH], v1[BUSTER_WF_FX_PATH];
    char s0[BUSTER_WF_FX_PATH], s1[BUSTER_WF_FX_PATH], k0[BUSTER_WF_FX_PATH], k1[BUSTER_WF_FX_PATH];
    char out_a[BUSTER_WF_FX_PATH], out_b[BUSTER_WF_FX_PATH], obj_a[BUSTER_WF_FX_PATH], obj_b[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, root, "compose_ldef");
    wf_fx_out(fx, inc_u, "compose_ldef/u");
    wf_fx_out(fx, inc_sub, "compose_ldef/u/sub");
    wf_fx_out(fx, out_a, "compose_ldef/alone");
    wf_fx_out(fx, out_b, "compose_ldef/batch");
    wf_mkdir_p(root);
    wf_mkdir_p(inc_u);
    wf_mkdir_p(inc_sub);
    wf_mkdir_p(out_a);
    wf_mkdir_p(out_b);
    wf_fx_out(fx, h0, "compose_ldef/u/h0.h");
    wf_fx_out(fx, h1, "compose_ldef/u/sub/h1.h");
    wf_fx_out(fx, h_val, "compose_ldef/u/h_val.h");
    wf_fx_out(fx, h_val_w, "compose_ldef/u/sub/h_val_w.h");
    wf_fx_out(fx, h_sym, "compose_ldef/u/h_sym.h");
    wf_fx_out(fx, h_sym_w, "compose_ldef/u/sub/h_sym_w.h");
    wf_fx_out(fx, h_kw, "compose_ldef/u/h_kw.h");
    wf_fx_out(fx, h_kw_w, "compose_ldef/u/sub/h_kw_w.h");
    wf_fx_out(fx, t0, "compose_ldef/t0.c");
    wf_fx_out(fx, t1, "compose_ldef/t1.c");
    wf_fx_out(fx, v0, "compose_ldef/v0.c");
    wf_fx_out(fx, v1, "compose_ldef/v1.c");
    wf_fx_out(fx, s0, "compose_ldef/s0.c");
    wf_fx_out(fx, s1, "compose_ldef/s1.c");
    wf_fx_out(fx, k0, "compose_ldef/k0.c");
    wf_fx_out(fx, k1, "compose_ldef/k1.c");
    const bool ok =
        // 1. Exact #6840 reproducer: #undef F -> #include <h0.h> -> #ifndef F -> #define F(a) 7
        wf_write_text(h0,
                      "#ifndef G0\n"
                      "#define G0\n"
                      "#define F(b) x+y\n"
                      "#endif\n") &&
        wf_write_text(h1,
                      "#undef F\n"
                      "#include <h0.h>\n"
                      "#ifndef F\n"
                      "#define F(a) 7\n"
                      "#endif\n"
                      "#include <h0.h>\n") &&
        wf_write_text(t0,
                      "#include <h0.h>\n"
                      "#include \"u/sub/h1.h\"\n"
                      "int cl_v0;\n") &&
        wf_write_text(t1,
                      "#include <sub/h1.h>\n"
                      "int x = 1, y = 2;\n"
                      "int cl_v1(void) { return F(1); }\n") &&
        // 2. Value dependency after #define M 1 -> #include <h_val.h> (redefines M to 2) -> #if M == 1
        wf_write_text(h_val,
                      "#ifndef GV\n"
                      "#define GV\n"
                      "#undef M\n"
                      "#define M 2\n"
                      "#endif\n") &&
        wf_write_text(h_val_w,
                      "#define M 1\n"
                      "#include <h_val.h>\n"
                      "#if M == 1\n"
                      "static int val_res(void) { return 11; }\n"
                      "#else\n"
                      "static int val_res(void) { return 22; }\n"
                      "#endif\n") &&
        wf_write_text(v0,
                      "#include <h_val.h>\n"
                      "#include \"u/sub/h_val_w.h\"\n"
                      "int cl_val0(void) { return val_res(); }\n") &&
        wf_write_text(v1,
                      "#include <sub/h_val_w.h>\n"
                      "int cl_val1(void) { return val_res(); }\n") &&
        // 3. Plain-identifier must_not_be_macro after #undef P -> #include <h_sym.h> (defines P) -> P
        wf_write_text(h_sym,
                      "#ifndef GS\n"
                      "#define GS\n"
                      "#define SYM_P 99\n"
                      "#endif\n") &&
        wf_write_text(h_sym_w,
                      "#undef SYM_P\n"
                      "#include <h_sym.h>\n"
                      "static int sym_res(int SYM_P_arg) { (void)SYM_P_arg; return SYM_P; }\n") &&
        wf_write_text(s0,
                      "int SYM_P = 5;\n"
                      "#include <h_sym.h>\n"
                      "#include \"u/sub/h_sym_w.h\"\n"
                      "int cl_sym0(void) { return sym_res(0); }\n") &&
        wf_write_text(s1,
                      "int SYM_P = 5;\n"
                      "#include <sub/h_sym_w.h>\n"
                      "int cl_sym1(void) { return sym_res(0); }\n") &&
        // 4. Keyword guard used_kw_mask after #undef short -> #include <h_kw.h> (defines short as long) -> sizeof(short)
        wf_write_text(h_kw,
                      "#ifndef GK\n"
                      "#define GK\n"
                      "#define short long\n"
                      "#endif\n") &&
        wf_write_text(h_kw_w,
                      "#undef short\n"
                      "#include <h_kw.h>\n"
                      "static int kw_res(void) { return (int)sizeof(short); }\n") &&
        wf_write_text(k0,
                      "#include <h_kw.h>\n"
                      "#include \"u/sub/h_kw_w.h\"\n"
                      "int cl_kw0(void) { return kw_res(); }\n") &&
        wf_write_text(k1,
                      "#include <sub/h_kw_w.h>\n"
                      "int cl_kw1(void) { return kw_res(); }\n");
    if (!ok)
    {
        wf_fx_fail(fx, "compose_ldef: cannot write fixture files");
    }
    else
    {
        const char* const pairs[4][3] = {
            { t0, t1, "t1.o" },
            { v0, v1, "v1.o" },
            { s0, s1, "s1.o" },
            { k0, k1, "k1.o" },
        };
        const char* const drivers[2] = { fx->cc, fx->extra };
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            for (uint32_t p = 0u; p < 4u; p += 1u)
            {
                snprintf(obj_a, sizeof(obj_a), "%s/%s", out_a, pairs[p][2]);
                snprintf(obj_b, sizeof(obj_b), "%s/%s", out_b, pairs[p][2]);
                const int rc_a = BUSTER_WF_FX_RUN(out_a, fx->log, drivers[d], "-I../u", "-c", pairs[p][1], "-o", obj_a);
                const int rc_b = BUSTER_WF_FX_RUN(out_b, fx->log, drivers[d], "-I../u", "-c", pairs[p][0], pairs[p][1]);
                if (rc_a != 0 || rc_b != 0)
                {
                    wf_fx_fail(fx, "compose_ldef (%u, case %u): compile failed (alone=%d batch=%d)", d, p, rc_a, rc_b);
                    wf_fx_print_file(fx->log);
                }
                else if (!wf_files_equal(obj_a, obj_b))
                {
                    wf_fx_fail(fx, "compose_ldef (%u, case %u): %s differs between alone and batch", d, p, pairs[p][2]);
                }
            }
        }
    }
    if (!fx->quiet)
    {
        printf("preamble compose_ldef: %u failures\n", fx->bad - before);
    }
}

// Strict ISO (-std=c17) preamble replay and header-segment replay must keep exact macro spelling, reject colliding
// non-system redefinitions, and exempt system headers (#6618).
static void wf_fx_preamble_strict_redef(WfFx* fx)
{
    const uint32_t before = fx->bad;
    char root[BUSTER_WF_FX_PATH], sys_dir[BUSTER_WF_FX_PATH], hdr[BUSTER_WF_FX_PATH], hr_hdr[BUSTER_WF_FX_PATH];
    char sys_hdr[BUSTER_WF_FX_PATH], wrap_hdr[BUSTER_WF_FX_PATH];
    char u1[BUSTER_WF_FX_PATH], u1b[BUSTER_WF_FX_PATH], u2[BUSTER_WF_FX_PATH];
    char bad_fn[BUSTER_WF_FX_PATH], bad_hex[BUSTER_WF_FX_PATH];
    char hr_u1[BUSTER_WF_FX_PATH], hr_ok[BUSTER_WF_FX_PATH], hr_bad_int[BUSTER_WF_FX_PATH];
    char hr_bad_hex[BUSTER_WF_FX_PATH], hr_bad_fn[BUSTER_WF_FX_PATH];
    char sys_u1[BUSTER_WF_FX_PATH], sys_u2[BUSTER_WF_FX_PATH];
    char wrap_u1[BUSTER_WF_FX_PATH], wrap_ok[BUSTER_WF_FX_PATH], wrap_bad[BUSTER_WF_FX_PATH];
    char comp_h0[BUSTER_WF_FX_PATH], comp_h1[BUSTER_WF_FX_PATH];
    char comp_usr[BUSTER_WF_FX_PATH], comp_sys_ok[BUSTER_WF_FX_PATH], comp_usr_bad[BUSTER_WF_FX_PATH];
    char sub_redef[BUSTER_WF_FX_PATH], sub_wrap[BUSTER_WF_FX_PATH];
    char single_sys_rep[BUSTER_WF_FX_PATH], rev_sys[BUSTER_WF_FX_PATH], rev_usr_bad[BUSTER_WF_FX_PATH];
    char out_ok[BUSTER_WF_FX_PATH], out_bad[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, root, "strict_redef");
    wf_fx_out(fx, sys_dir, "strict_redef/sys");
    wf_fx_out(fx, out_ok, "strict_redef/ok");
    wf_fx_out(fx, out_bad, "strict_redef/bad");
    wf_mkdir_p(root);
    wf_mkdir_p(sys_dir);
    wf_mkdir_p(out_ok);
    wf_mkdir_p(out_bad);
    wf_fx_out(fx, hdr, "strict_redef/p_strict.h");
    wf_fx_out(fx, hr_hdr, "strict_redef/hr_strict.h");
    wf_fx_out(fx, sys_hdr, "strict_redef/sys/sys_redef.h");
    wf_fx_out(fx, wrap_hdr, "strict_redef/wrap_sys.h");
    wf_fx_out(fx, u1, "strict_redef/u1.c");
    wf_fx_out(fx, u1b, "strict_redef/u1b.c");
    wf_fx_out(fx, u2, "strict_redef/u2.c");
    wf_fx_out(fx, bad_fn, "strict_redef/bad_fn.c");
    wf_fx_out(fx, bad_hex, "strict_redef/bad_hex.c");
    wf_fx_out(fx, hr_u1, "strict_redef/hr_u1.c");
    wf_fx_out(fx, hr_ok, "strict_redef/hr_ok.c");
    wf_fx_out(fx, hr_bad_int, "strict_redef/hr_bad_int.c");
    wf_fx_out(fx, hr_bad_hex, "strict_redef/hr_bad_hex.c");
    wf_fx_out(fx, hr_bad_fn, "strict_redef/hr_bad_fn.c");
    wf_fx_out(fx, sys_u1, "strict_redef/sys_u1.c");
    wf_fx_out(fx, sys_u2, "strict_redef/sys_u2.c");
    wf_fx_out(fx, wrap_u1, "strict_redef/wrap_u1.c");
    wf_fx_out(fx, wrap_ok, "strict_redef/wrap_ok.c");
    wf_fx_out(fx, wrap_bad, "strict_redef/wrap_bad.c");
    wf_fx_out(fx, comp_h0, "strict_redef/sys/comp_h0.h");
    wf_fx_out(fx, comp_h1, "strict_redef/sys/comp_h1.h");
    wf_fx_out(fx, comp_usr, "strict_redef/comp_usr.c");
    wf_fx_out(fx, comp_sys_ok, "strict_redef/comp_sys_ok.c");
    wf_fx_out(fx, comp_usr_bad, "strict_redef/comp_usr_bad.c");
    wf_fx_out(fx, sub_redef, "strict_redef/sys/sub_redef.h");
    wf_fx_out(fx, sub_wrap, "strict_redef/sys/sub_wrap.h");
    wf_fx_out(fx, single_sys_rep, "strict_redef/single_sys_rep.c");
    wf_fx_out(fx, rev_sys, "strict_redef/rev_sys.c");
    wf_fx_out(fx, rev_usr_bad, "strict_redef/rev_usr_bad.c");
    const bool ok =
        wf_write_text(hdr,
                      "#define P_FN(a, b) ((a) + (b))\n"
                      "#define P_HEX 0x10L\n"
                      "#define P_DEC 16L\n"
                      "enum { P_STRICT_E = P_FN(1, 2) + (int)P_HEX + (int)P_DEC };\n"
                      "static inline int p_strict_use(void) { return P_STRICT_E + P_FN(1, 2) + (int)P_HEX + (int)P_DEC; }\n") &&
        wf_write_text(hr_hdr,
                      "#define HR_INT 1\n"
                      "#define HR_HEX 0x10L\n"
                      "#define HR_FN(a, b) ((a) + (b))\n"
                      "static int hr_strict_use(void) { return HR_INT + (int)HR_HEX + HR_FN(1, 2); }\n") &&
        wf_write_text(sys_hdr,
                      "#define __INT64_C(c)  c ## L\n"
                      "#define SYS_M 2\n") &&
        wf_write_text(wrap_hdr,
                      "#include <sys_redef.h>\n"
                      "#define WRAP_U 1\n"
                      "static long wrap_use(void) { return __INT64_C(1) + SYS_M + WRAP_U; }\n") &&
        wf_write_text(u1,
                      "#include \"p_strict.h\"\n"
                      "int sr_u1(void) { return p_strict_use(); }\n") &&
        wf_write_text(u1b,
                      "#include \"p_strict.h\"\n"
                      "int sr_u1b(void) { return p_strict_use(); }\n") &&
        wf_write_text(u2,
                      "#include \"p_strict.h\"\n"
                      "int sr_sep_ok;\n"
                      "#define P_FN( a , b ) ((a) + (b)) /* same */\n"
                      "#define P_HEX   0x10L\n"
                      "#define P_DEC   16L\n"
                      "int sr_u2(void) { return p_strict_use() + P_FN(3, 4); }\n") &&
        wf_write_text(bad_fn,
                      "#include \"p_strict.h\"\n"
                      "int sr_sep_fn;\n"
                      "#define P_FN(x, y) ((x) + (y))\n"
                      "int sr_bad_fn(void) { return p_strict_use(); }\n") &&
        wf_write_text(bad_hex,
                      "#include \"p_strict.h\"\n"
                      "int sr_sep_hex;\n"
                      "#define P_HEX 0020L\n"
                      "int sr_bad_hex(void) { return p_strict_use(); }\n") &&
        wf_write_text(hr_u1,
                      "#include \"hr_strict.h\"\n"
                      "int hr_f1(void) { return hr_strict_use(); }\n") &&
        wf_write_text(hr_ok,
                      "#define HR_INT 1\n"
                      "#define HR_HEX 0x10L\n"
                      "#define HR_FN( a , b ) ((a) + (b))\n"
                      "#include \"hr_strict.h\"\n"
                      "int hr_f2(void) { return hr_strict_use(); }\n") &&
        wf_write_text(hr_bad_int,
                      "#define HR_INT 2\n"
                      "#include \"hr_strict.h\"\n"
                      "int hr_f3(void) { return hr_strict_use(); }\n") &&
        wf_write_text(hr_bad_hex,
                      "#define HR_HEX 0020L\n"
                      "#include \"hr_strict.h\"\n"
                      "int hr_f4(void) { return hr_strict_use(); }\n") &&
        wf_write_text(hr_bad_fn,
                      "#define HR_FN(x, y) ((x) + (y))\n"
                      "#include \"hr_strict.h\"\n"
                      "int hr_f5(void) { return hr_strict_use(); }\n") &&
        wf_write_text(sys_u1,
                      "#include <sys_redef.h>\n"
                      "long hs_f1(void) { return __INT64_C(1) + SYS_M; }\n") &&
        wf_write_text(sys_u2,
                      "#define SYS_M 1\n"
                      "#include <sys_redef.h>\n"
                      "long hs_f2(void) { return __INT64_C(1) + SYS_M; }\n") &&
        wf_write_text(wrap_u1,
                      "#include \"wrap_sys.h\"\n"
                      "long hw_f1(void) { return wrap_use(); }\n") &&
        wf_write_text(wrap_ok,
                      "#define WRAP_U 1\n"
                      "#include \"wrap_sys.h\"\n"
                      "long hw_f2(void) { return wrap_use(); }\n") &&
        wf_write_text(wrap_bad,
                      "#define WRAP_U 2\n"
                      "#include \"wrap_sys.h\"\n"
                      "long hw_f3(void) { return wrap_use(); }\n") &&
        wf_write_text(comp_h0,
                      "#ifndef G_COMP0\n"
                      "#define G_COMP0\n"
                      "#define F_COMP(b)\n"
                      "extern int e_comp0;\n"
                      "#endif\n") &&
        wf_write_text(comp_h1,
                      "#include \"comp_h0.h\"\n"
                      "extern int e_comp1;\n") &&
        wf_write_text(comp_usr,
                      "#include \"sys/comp_h1.h\"\n"
                      "int cu(void) { return 0; }\n") &&
        wf_write_text(comp_sys_ok,
                      "#define F_COMP(b) 1\n"
                      "#include <comp_h1.h>\n"
                      "int cs(void) { return 0; }\n") &&
        wf_write_text(comp_usr_bad,
                      "#define F_COMP(b) 1\n"
                      "#include \"sys/comp_h1.h\"\n"
                      "int cb(void) { return 0; }\n") &&
        wf_write_text(sub_redef,
                      "#define SR_M 1\n"
                      "#define SR_M 2\n"
                      "extern int e_sr;\n") &&
        wf_write_text(sub_wrap,
                      "#include \"./sub_redef.h\"\n") &&
        wf_write_text(single_sys_rep,
                      "#include <sub_wrap.h>\n"
                      "#include <sub_redef.h>\n"
                      "#include <sub_redef.h>\n"
                      "int ssr(void) { return SR_M; }\n") &&
        wf_write_text(rev_sys,
                      "#include <sub_redef.h>\n"
                      "int rs(void) { return SR_M; }\n") &&
        wf_write_text(rev_usr_bad,
                      "#include \"sys/sub_redef.h\"\n"
                      "int ru(void) { return SR_M; }\n");
    if (!ok)
    {
        wf_fx_fail(fx, "strict_redef: cannot write fixture files");
    }
    else
    {
        const char* const drivers[2] = { fx->cc, fx->extra };
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            // 1. Preamble replay: verify preamble restore actually fires (restored >= 1), then check redefs after restore.
            const int rc_ok = BUSTER_WF_FX_RUN(out_ok, fx->log, drivers[d], "-std=c17", "--preamble-stats", "-I..", "-c", u1, u1b, u2);
            if (rc_ok != 0 || !wf_file_has(fx->log, "restored=") || wf_file_has(fx->log, "restored=0 "))
            {
                wf_fx_fail(fx, "strict_redef (%u): identical redef after preamble replay failed or did not restore (exit %d)", d, rc_ok);
                wf_fx_print_file(fx->log);
            }
            const int rc_fn = BUSTER_WF_FX_RUN(out_bad, fx->log, drivers[d], "-std=c17", "-I..", "-c", u1, u1b, bad_fn);
            if (rc_fn != 1 || !wf_file_has(fx->log, "macro redefined"))
            {
                wf_fx_fail(fx, "strict_redef (%u): differing function-like param redef after preamble replay not refused (exit %d)", d, rc_fn);
                wf_fx_print_file(fx->log);
            }
            const int rc_hex = BUSTER_WF_FX_RUN(out_bad, fx->log, drivers[d], "-std=c17", "-I..", "-c", u1, u1b, bad_hex);
            if (rc_hex != 1 || !wf_file_has(fx->log, "macro redefined"))
            {
                wf_fx_fail(fx, "strict_redef (%u): 0020L redef of 0x10L after preamble replay not refused (exit %d)", d, rc_hex);
                wf_fx_print_file(fx->log);
            }

            // 2. Header-segment replay (--no-preamble-pool forces HdrPool replay on unit 2 with incoming #define before #include).
            const int rc_hr_ok = BUSTER_WF_FX_RUN(out_ok, fx->log, drivers[d], "-std=c17", "--no-preamble-pool", "-I..", "-c", hr_u1, hr_ok);
            if (rc_hr_ok != 0)
            {
                wf_fx_fail(fx, "strict_redef (%u): identical incoming #define before header replay failed (exit %d)", d, rc_hr_ok);
                wf_fx_print_file(fx->log);
            }
            const int rc_hr_int = BUSTER_WF_FX_RUN(out_bad, fx->log, drivers[d], "-std=c17", "--no-preamble-pool", "-I..", "-c", hr_u1, hr_bad_int);
            if (rc_hr_int != 1 || !wf_file_has(fx->log, "macro redefined"))
            {
                wf_fx_fail(fx, "strict_redef (%u): differing int incoming #define before header replay not refused (exit %d)", d, rc_hr_int);
                wf_fx_print_file(fx->log);
            }
            const int rc_hr_hex = BUSTER_WF_FX_RUN(out_bad, fx->log, drivers[d], "-std=c17", "--no-preamble-pool", "-I..", "-c", hr_u1, hr_bad_hex);
            if (rc_hr_hex != 1 || !wf_file_has(fx->log, "macro redefined"))
            {
                wf_fx_fail(fx, "strict_redef (%u): differing hex incoming #define before header replay not refused (exit %d)", d, rc_hr_hex);
                wf_fx_print_file(fx->log);
            }
            const int rc_hr_fn = BUSTER_WF_FX_RUN(out_bad, fx->log, drivers[d], "-std=c17", "--no-preamble-pool", "-I..", "-c", hr_u1, hr_bad_fn);
            if (rc_hr_fn != 1 || !wf_file_has(fx->log, "macro redefined"))
            {
                wf_fx_fail(fx, "strict_redef (%u): differing fn incoming #define before header replay not refused (exit %d)", d, rc_hr_fn);
                wf_fx_print_file(fx->log);
            }

            // 3. System header replay and user header wrapping a system header under header-segment replay.
            const int rc_sys_ok = BUSTER_WF_FX_RUN(out_ok, fx->log, drivers[d], "-std=c17", "--no-preamble-pool", "-isystem", sys_dir, "-c", sys_u1, sys_u2);
            if (rc_sys_ok != 0)
            {
                wf_fx_fail(fx, "strict_redef (%u): -isystem header replay with colliding macro failed (exit %d)", d, rc_sys_ok);
                wf_fx_print_file(fx->log);
            }
            const int rc_wrap_ok = BUSTER_WF_FX_RUN(out_ok, fx->log, drivers[d], "-std=c17", "--no-preamble-pool", "-I..", "-isystem", sys_dir, "-c", wrap_u1, wrap_ok);
            if (rc_wrap_ok != 0)
            {
                wf_fx_fail(fx, "strict_redef (%u): user header wrapping -isystem header failed on identical user macro (exit %d)", d, rc_wrap_ok);
                wf_fx_print_file(fx->log);
            }
            const int rc_wrap_bad = BUSTER_WF_FX_RUN(out_bad, fx->log, drivers[d], "-std=c17", "--no-preamble-pool", "-I..", "-isystem", sys_dir, "-c", wrap_u1, wrap_bad);
            if (rc_wrap_bad != 1 || !wf_file_has(fx->log, "macro redefined"))
            {
                wf_fx_fail(fx, "strict_redef (%u): user header wrapping -isystem header did not refuse differing user macro (exit %d)", d, rc_wrap_bad);
                wf_fx_print_file(fx->log);
            }

            // 4. Shared header reached as user then system (compositional continuation) and system then user (#6618).
            const int rc_comp_ok = BUSTER_WF_FX_RUN(out_ok, fx->log, drivers[d], "-std=c17", "-isystem", sys_dir, "-c", comp_usr, comp_sys_ok);
            if (rc_comp_ok != 0)
            {
                wf_fx_fail(fx, "strict_redef (%u): system header behind user recording of same compositional header failed (exit %d)", d, rc_comp_ok);
                wf_fx_print_file(fx->log);
            }
            const int rc_comp_bad = BUSTER_WF_FX_RUN(out_bad, fx->log, drivers[d], "-std=c17", "-isystem", sys_dir, "-c", comp_sys_ok, comp_usr_bad);
            if (rc_comp_bad != 1 || !wf_file_has(fx->log, "macro redefined"))
            {
                wf_fx_fail(fx, "strict_redef (%u): user header behind system recording of same compositional header not refused (exit %d)", d, rc_comp_bad);
                wf_fx_print_file(fx->log);
            }

            // 5. System header with internal redefinition included via "./sub.h" then <sub.h> twice in one unit, and reverse user replay.
            const int rc_srep = BUSTER_WF_FX_RUN(out_ok, fx->log, drivers[d], "-std=c17", "-isystem", sys_dir, "-c", single_sys_rep);
            if (rc_srep != 0)
            {
                wf_fx_fail(fx, "strict_redef (%u): repeated angled system include after relative include failed (exit %d)", d, rc_srep);
                wf_fx_print_file(fx->log);
            }
            const int rc_rev_bad = BUSTER_WF_FX_RUN(out_bad, fx->log, drivers[d], "-std=c17", "-isystem", sys_dir, "-c", rev_sys, rev_usr_bad);
            if (rc_rev_bad != 1 || !wf_file_has(fx->log, "macro redefined"))
            {
                wf_fx_fail(fx, "strict_redef (%u): user include behind system recording of internally redefining header not refused (exit %d)", d, rc_rev_bad);
                wf_fx_print_file(fx->log);
            }
        }
    }
    if (!fx->quiet)
    {
        printf("preamble strict_redef: %u failures\n", fx->bad - before);
    }
}

// Pooled batches in three orders against plain ones, with the pool's counts asserted after the first, by buster-wf; then
// each unit compiled alone against the production driver's batches.
static void wf_fx_preamble(WfFx* fx)
{
    char dir[BUSTER_WF_FX_PATH], wf[PATH_MAX];
    if (!wf_fx_program(fx->extra, wf) || wf[0] == '\0')
    {
        wf_fx_fail(fx, "preamble needs EXTRA, a buster-wf");
    }
    else
    {
        snprintf(fx->extra, sizeof(fx->extra), "%s", wf);
        wf_fx_in(fx, dir, "preamble");
        wf_fx_batch_control(fx);
        // Compositional header replay (#4961) records p_line_fresh.h: its second include of the #pragma once p_once.h is
        // an include point, where the flat recorder aborted. P_HERE then stays lazy until a unit uses it, so the r_
        // group's block is captured and restored rather than refused; the l_ group still covers the __LINE__ refusal.
        const char* argv[BUSTER_WF_FX_BATCH_MAX + 16u] = { fx->extra, "--bench-restore", "10", "--reps", "1", "--expect", "14,6,4", "-Iinc", "--" };
        memcpy(argv + 9, wf_fx_batches[0].units, wf_fx_batches[0].unit_count * sizeof(*argv));
        wf_fx_need(fx, wf_run_proc((char* const*)argv, dir, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), "--bench-restore of the pool's units");
        // Capture the one- and two-include blocks, then extend them. The last file has a different quoted header and can
        // reuse only the first line.
        wf_fx_need(fx, BUSTER_WF_FX_RUN(dir, fx->log, fx->extra, "--bench-restore", "3", "--reps", "1", "--expect", "5,2,0", "-Iinc", "--", "prefix.c", "prefix.c", "suffix.c", "suffix.c", "longest.c", "local/shadow.c"),
                   "--bench-restore of the prefixes");
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_fx_batches); i += 1u)
        {
            wf_fx_batch(fx, &wf_fx_batches[i]);
            if (wf_fx_batches[i].both_drivers)
            {
                WfFx other = *fx;
                snprintf(other.cc, sizeof(other.cc), "%s", fx->extra);
                wf_fx_batch(&other, &wf_fx_batches[i]);
                fx->bad = other.bad;
            }
        }
        wf_fx_preamble_trivial(fx);
    wf_fx_preamble_neighbours(fx);
    wf_fx_preamble_bodies(fx);
    wf_fx_preamble_links(fx);
        wf_fx_preamble_used(fx);
        wf_fx_preamble_breaker(fx);
        wf_fx_preamble_stray(fx);
        wf_fx_preamble_bucket(fx);
        wf_fx_preamble_compose_ldef(fx);
        wf_fx_preamble_dense_pool(fx);
        wf_fx_preamble_strict_redef(fx);
    }
    printf("preamble fixtures: %u failures\n", fx->bad);
}

// ---------------------------------------------------------------------------
// 11. target: the rules about types with another target's constants (#6202)
// ---------------------------------------------------------------------------
// compiler/type_target.h names what a target decides about C's types. Here buster-cc is built with Windows x64's: `long` has
// `int`'s size and `long double` is `double`'s format. clang checks the unit's static assertions for that target and the
// build has to agree; for x86-64 Linux both refuse the unit. Its host flags are CI's (build.sh), and it writes no program.
static void wf_fx_target(WfFx* fx)
{
    char unit[BUSTER_WF_FX_PATH], driver[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH];
    snprintf(unit, sizeof(unit), "%s/src/samples/compiler/diag/windows_types.c", fx->repo);
    wf_fx_out(fx, driver, "windows_cc");
    wf_fx_out(fx, object, "windows_types.o");
    const char* const env_tier = getenv("BUSTER_WF_HOST_TIER");
    const bool v3 = env_tier != NULL && strcmp(env_tier, "v3") == 0;
    const char* const build = v3 ? "set -o pipefail; BUSTER_HOST_ARCH=v3 ./build.sh print-host-flags | "
                                   "xargs -0 \"$1\" -DBUSTER_WF_TEST_WINDOWS_X64=1 -O0 -w -Isrc src/buster/app/cc.c -o \"$2\""
                                 : "set -o pipefail; BUSTER_HOST_ARCH=vector ./build.sh print-host-flags | "
                                   "xargs -0 \"$1\" -DBUSTER_WF_TEST_WINDOWS_X64=1 -O0 -w -Isrc src/buster/app/cc.c -o \"$2\"";
    wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->repo, fx->log, fx->clang, "--target=x86_64-pc-windows-msvc", "-std=gnu17", "-fsyntax-only", "-w", unit), "clang for Windows x64");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->repo, fx->log, "bash", "-c", (char*)build, "build", fx->clang, driver), "building buster-cc with Windows x64's constants"))
    {
        wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->repo, fx->log, driver, "-w", "-c", unit, "-o", object), "the build with Windows x64's constants");
    }
    const bool linux_clang = BUSTER_WF_FX_RUN(fx->repo, fx->log, fx->clang, "-std=gnu17", "-fsyntax-only", "-w", unit) == 1;
    const bool linux_cc = BUSTER_WF_FX_RUN(fx->repo, fx->log, fx->cc, "-w", "-c", unit, "-o", object) == 1 && wf_file_has(fx->log, "static assertion failed");
    if (!linux_clang || !linux_cc)
    {
        wf_fx_fail(fx, "target: %s doesn't refuse the unit for x86-64 Linux", linux_clang ? "buster-cc" : "clang");
    }
    printf("target: %u failures over Windows x64's types\n", fx->bad);
}

// The drivers' command line, options and driver; and values.
#include "gates_driver.c"
#include "gates_values.c"
#include "gates_errors.c"
#include "gates_tables.c"

// ---------------------------------------------------------------------------
// 12. The command
// ---------------------------------------------------------------------------

// wf_gates --fixture SUITE BUSTER_WF_CC [CLANG [EXTRA]], from the repository's root: 0 where every check passes, 2 for a wrong
// command line.
static int wf_fx_main(int argc, char** argv)
{
    static const char* const names[] = {
        "pragma", "cond", "attributes", "diag", "required", "pptok", "sema", "preamble", "options", "driver", "errors", "names", "references", "target", "outside", "tables", "values",
    };
    int result = 2;
    uint32_t suite = 0u;
    WfFx fx = { 0 };
    const char* const suite_name = argc >= 4 ? argv[2] : "";
    while (suite < BUSTER_WF_FX_COUNT(names) && strcmp(names[suite], suite_name) != 0)
    {
        suite += 1u;
    }
    const char* const tmp = getenv("TMPDIR") != NULL ? getenv("TMPDIR") : "/tmp";
    if (suite == BUSTER_WF_FX_COUNT(names) || argc > 6)
    {
        fprintf(stderr, "usage: wf_gates --fixture pragma|cond|attributes|diag|required|pptok|sema|preamble|options|driver|errors|names|references|target|outside|tables|values BUSTER_WF_CC [CLANG [EXTRA]]\n");
    }
    else if (getcwd(fx.repo, sizeof(fx.repo)) == NULL || !wf_fx_program(argv[3], fx.cc) || !wf_fx_program(argc > 4 ? argv[4] : "clang", fx.clang) ||
             !wf_fx_program(argc > 5 ? argv[5] : "", fx.extra) || snprintf(fx.out, sizeof(fx.out), "%s/wf_fixture_XXXXXX", tmp) >= (int)sizeof(fx.out) ||
             mkdtemp(fx.out) == NULL)
    {
        fprintf(stderr, "wf_gates --fixture: a path is wrong, or no temporary directory: %s\n", strerror(errno));
        result = 1;
    }
    else
    {
        // The checkers write to the same streams.
        setvbuf(stdout, NULL, _IOLBF, 0u);
        wf_fx_out(&fx, fx.log, "log.txt");
        switch (suite)
        {
            case 0u: wf_fx_pragma(&fx, fx.extra); break;
            case 1u: wf_fx_cond(&fx); break;
            case 2u:
                if (fx.extra[0] == '-')
                {
                    wf_fx_linkage(&fx, fx.extra);
                    printf("attribute fixtures: %u failures (linkage.c against clang)\n", fx.bad);
                }
                else
                {
                    wf_fx_attributes(&fx);
                }
                break;
            case 3u: wf_fx_diag(&fx); break;
            case 4u: wf_fx_required(&fx); break;
            case 5u: wf_fx_pptok(&fx); break;
            case 6u: wf_fx_sema(&fx, fx.extra); break;
            case 7u: wf_fx_preamble(&fx); break;
            case 8u: wf_dr_options(&fx); break;
            case 9u: wf_dr_driver(&fx); break;
            case 10u: wf_er_errors(&fx); break;
            case 11u: wf_er_names(&fx); break;
            case 12u: wf_er_references(&fx); break;
            case 13u: wf_fx_target(&fx); break;
            case 14u: wf_fx_outside(&fx, fx.extra); break;
            case 15u: wf_tb_tables(&fx); break;
            default: wf_vl_values(&fx); break;
        }
        (void)nftw(fx.out, wf_fx_remove_entry, 16, FTW_DEPTH | FTW_PHYS);
        result = fx.bad == 0u ? 0 : 1;
    }
    return result;
}

// Starts a suite in a process of its own, this executable's, with its output in LOG. EXTRA may be NULL.
static pid_t wf_fx_start(const WfGateCfg* cfg, const char* suite, const char* cc, const char* extra, const char* log, const char* const* env, uint32_t env_count, uint32_t timeout_sec)
{
    const char* const argv[] = { "/proc/self/exe", "--fixture", suite, cc, cfg->clang_bin, extra, NULL };
    return wf_spawn_proc((char* const*)argv, cfg->repo, NULL, log, log, env, env_count, timeout_sec);
}
