// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The fixture suites of src/samples/compiler that compile units and judge the refusal, the object or the program's
// output
// (#5992), which tests/compiler/gates.c includes. Run from the repository's root:
//   wf_gates --fixture SUITE BUSTER_WF_CC [CLANG [EXTRA]]
// SUITE is pragma, cond (EXTRA: a buster-opt), attributes (EXTRA: a buster-ld, or a level for linkage.c alone), diag (EXTRA: the pairs' report), required, pptok, sema (EXTRA:
// the driver's level, -O2), errors, names, references or tables (EXTRA: a buster-opt), batch, options or driver (EXTRA: a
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
    WF_FX_FUNC_SECS,  // every defined non-local STT_FUNC symbol: binding, visibility, section name/type/flags, name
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
           strncmp(name, ".bss.as_", 8u) == 0 || strncmp(name, ".rodata.as_", 11u) == 0 || strncmp(name, ".text.as_", 9u) == 0 ||
           strncmp(name, ".rela.text.as_", 14u) == 0;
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
    else if (view == WF_FX_FUNCTIONS && type == STT_FUNC && (strncmp(name, "fa_", 3u) == 0 || strncmp(name, "fs_", 3u) == 0))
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
                    if (view == WF_FX_FUNC_SECS)
                    {
                        const uint32_t bind = ELF64_ST_BIND(sym.st_info);
                        const uint32_t type = ELF64_ST_TYPE(sym.st_info);
                        const uint32_t visibility = ELF64_ST_VISIBILITY(sym.st_other);
                        static const char* const binds[3] = { "LOCAL", "GLOBAL", "WEAK" };
                        static const char* const visibilities[4] = { "DEFAULT", "INTERNAL", "HIDDEN", "PROTECTED" };
                        if (bind != STB_LOCAL && type == STT_FUNC && sym.st_shndx != SHN_UNDEF && sym.st_shndx < header.e_shnum)
                        {
                            const Elf64_Shdr* const sec = &sections[sym.st_shndx];
                            const char* const sec_name = wf_fx_string(file, size, &sections[header.e_shstrndx], sec->sh_name);
                            if (sec_name == NULL)
                            {
                                lines->ok = false;
                            }
                            else
                            {
                                wf_fx_add(lines, "%s %s %s type %#x flags %#" PRIx64 " %s", bind < 3u ? binds[bind] : "OTHER", visibilities[visibility], sec_name, sec->sh_type, (uint64_t)sec->sh_flags, name);
                            }
                        }
                    }
                    else
                    {
                        wf_fx_view_symbol(lines, view, &sym, name, sections, header.e_shnum);
                    }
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
    static const char* const units[4] = { "body", "weak", "visibility_block", "body" };
    static const char* const targets[5] = { NULL, "16", "33", "64", "1024" };
    char src[4][64], path[BUSTER_WF_FX_PATH], batch[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, batch, "batch");
    bool ok = wf_mkdir_p(batch);
    for (uint32_t u = 0u; u < 4u && ok; u += 1u)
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
        for (uint32_t u = 0u; u < 4u; u += 1u)
        {
            wf_fx_out(fx, path, "batch/pb_%u.o", u);
            (void)unlink(path);
        }
        // The level is NULL for buster-cc and ends the list, so the target stands before it.
        const int rc = targets[t] == NULL ? BUSTER_WF_FX_RUN(batch, fx->log, fx->cc, "-c", src[0], src[1], src[2], src[3], level)
                                          : BUSTER_WF_FX_RUN(batch, fx->log, fx->cc, "-c", "--tile-target", targets[t], src[0], src[1], src[2], src[3], level);
        wf_fx_need(fx, rc, what);
        for (uint32_t u = 0u; u < 4u; u += 1u)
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

// weak.c, visibility.c and visibility_block.c: #pragma weak, _Pragma("weak ..."), #pragma GCC visibility push/pop
// (hidden, protected, internal, default; nested) before declarations, definitions and block-scope externs (#6378) give
// clang's symbols (binding, visibility, defined or not), and the program linked with each wavefront object prints
// clang's value. visibility_negative.c checks that malformed or unknown visibility pragmas are ignored as clang ignores
// them, leaving the stack and symbols unchanged, in #pragma and _Pragma forms. body.c has its pragmas in function
// bodies (#6124, #6139). With a LEVEL for the optimizer visibility.c is left out: the optimizer gives an undefined
// function that is redeclared hidden after its use gcc's visibility, not clang's.
static void wf_fx_pragma(WfFx* fx, const char* level)
{
    const bool optimized = level[0] != '\0';
    const char* const units[5] = { "weak", "body", "visibility_negative", "visibility_block", "visibility" };
    const uint32_t unit_count = optimized ? 4u : 5u;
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
    printf("pragma fixtures: %u failures (weak.c, body.c, visibility_block.c%s and visibility_negative.c against clang, a batch at 5 tile targets, %u refused units)\n", fx->bad, optimized ? "" : ", visibility.c", refused);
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

static bool wf_fx_find_on_path(const char* name, char out[static PATH_MAX])
{
    bool ok = false;
    const char* const env = getenv("PATH");
    if (env != NULL && env[0] != '\0')
    {
        const char* p = env;
        bool more = true;
        while (more && !ok)
        {
            const char* const colon = strchr(p, ':');
            const size_t len = colon != NULL ? (size_t)(colon - p) : strlen(p);
            char cand[PATH_MAX];
            int n;
            if (len == 0)
            {
                n = snprintf(cand, sizeof(cand), "./%s", name);
            }
            else if (p[len - 1] == '/')
            {
                n = snprintf(cand, sizeof(cand), "%.*s%s", (int)len, p, name);
            }
            else
            {
                n = snprintf(cand, sizeof(cand), "%.*s/%s", (int)len, p, name);
            }
            struct stat st;
            if (n > 0 && n < (int)sizeof(cand) && access(cand, X_OK) == 0 && stat(cand, &st) == 0 && !S_ISDIR(st.st_mode))
            {
                ok = wf_fx_program(cand, out) && out[0] != '\0';
            }
            if (colon != NULL)
            {
                p = colon + 1;
            }
            else
            {
                more = false;
            }
        }
    }
    return ok;
}

static bool wf_fx_sibling_opt(const char* cc_path, char opt[static PATH_MAX])
{
    bool ok = false;
    const char* const slash = strrchr(cc_path, '/');
    if (slash != NULL)
    {
        const size_t dir = (size_t)(slash - cc_path + 1);
        char sibling[PATH_MAX];
        struct stat st;
        if (snprintf(sibling, sizeof(sibling), "%.*sbuster-opt", (int)dir, cc_path) < (int)sizeof(sibling) &&
            access(sibling, X_OK) == 0 && stat(sibling, &st) == 0 && !S_ISDIR(st.st_mode))
        {
            ok = wf_fx_program(sibling, opt) && opt[0] != '\0';
        }
    }
    return ok;
}

static bool wf_fx_cond_opt_driver(const WfFx* fx, char opt[static PATH_MAX])
{
    bool ok = false;
    if (fx->extra[0] != '\0')
    {
        ok = wf_fx_program(fx->extra, opt) && opt[0] != '\0';
    }
    else if (strrchr(fx->cc, '/') != NULL)
    {
        ok = wf_fx_sibling_opt(fx->cc, opt);
    }
    else
    {
        char resolved_cc[PATH_MAX];
        if (wf_fx_find_on_path(fx->cc, resolved_cc))
        {
            ok = wf_fx_sibling_opt(resolved_cc, opt);
        }
        if (!ok)
        {
            ok = wf_fx_find_on_path("buster-opt", opt);
        }
    }
    return ok;
}

static bool wf_fx_write_cond_depth_body(const char* path, const char* prolog, const char* open_line, uint32_t open_count, const char* body, uint32_t close_count)
{
    FILE* const fp = fopen(path, "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        fputs(prolog, fp);
        for (uint32_t i = 0; i < open_count; i += 1)
        {
            fputs(open_line, fp);
        }
        fputs(body, fp);
        for (uint32_t i = 0; i < close_count; i += 1)
        {
            fputs("#endif\n", fp);
        }
        ok = fclose(fp) == 0;
    }
    return ok;
}

// Header replay must preserve the 64-level active conditional nesting limit across ordinary variant replay,
// fast dm_edge replay, same-unit cached-header replay, compositional nested includes and conditional-dispatch
// headers, in any compilation order (#7278).
static void wf_fx_cond_replay_depth(WfFx* fx)
{
    char opt[PATH_MAX];
    char rdir[BUSTER_WF_FX_PATH];
    char odir[BUSTER_WF_FX_PATH];
    char inc[BUSTER_WF_FX_PATH + 2];
    wf_fx_out(fx, rdir, "rdepth");
    wf_fx_out(fx, odir, "rdepth/out");
    snprintf(inc, sizeof(inc), "-I%s", rdir);
    bool ok = wf_fx_cond_opt_driver(fx, opt) && wf_mkdir_p(rdir) && wf_mkdir_p(odir);
    char p_h[BUSTER_WF_FX_PATH];
    char p_in[BUSTER_WF_FX_PATH];
    char p_out[BUSTER_WF_FX_PATH];
    char p_ch[BUSTER_WF_FX_PATH];
    char p_ch_ff[BUSTER_WF_FX_PATH];
    char p_ch_vt[BUSTER_WF_FX_PATH];
    char p_wch[BUSTER_WF_FX_PATH];
    char p_a[BUSTER_WF_FX_PATH];
    char p_a2[BUSTER_WF_FX_PATH];
    char p_a3[BUSTER_WF_FX_PATH];
    char p_b63[BUSTER_WF_FX_PATH];
    char p_b64[BUSTER_WF_FX_PATH];
    char p_t64[BUSTER_WF_FX_PATH];
    char p_ca[BUSTER_WF_FX_PATH];
    char p_ca2[BUSTER_WF_FX_PATH];
    char p_ca3[BUSTER_WF_FX_PATH];
    char p_cb62[BUSTER_WF_FX_PATH];
    char p_cb63[BUSTER_WF_FX_PATH];
    char p_da[BUSTER_WF_FX_PATH];
    char p_da2[BUSTER_WF_FX_PATH];
    char p_da3[BUSTER_WF_FX_PATH];
    char p_db63[BUSTER_WF_FX_PATH];
    char p_db64[BUSTER_WF_FX_PATH];
    char p_db64off[BUSTER_WF_FX_PATH];
    char p_wa[BUSTER_WF_FX_PATH];
    char p_wa2[BUSTER_WF_FX_PATH];
    char p_wa3[BUSTER_WF_FX_PATH];
    char p_wb63[BUSTER_WF_FX_PATH];
    char p_wb64[BUSTER_WF_FX_PATH];
    char p_fa[BUSTER_WF_FX_PATH];
    char p_fa2[BUSTER_WF_FX_PATH];
    char p_fa3[BUSTER_WF_FX_PATH];
    char p_fb62[BUSTER_WF_FX_PATH];
    char p_fb63[BUSTER_WF_FX_PATH];
    char p_fb63off[BUSTER_WF_FX_PATH];
    char p_fb64off[BUSTER_WF_FX_PATH];
    char p_va[BUSTER_WF_FX_PATH];
    char p_va2[BUSTER_WF_FX_PATH];
    char p_va3[BUSTER_WF_FX_PATH];
    char p_vb62[BUSTER_WF_FX_PATH];
    char p_vb63[BUSTER_WF_FX_PATH];
    char p_vb63off[BUSTER_WF_FX_PATH];
    char p_vb64off[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, p_h, "rdepth/h.h");
    wf_fx_out(fx, p_in, "rdepth/inner.h");
    wf_fx_out(fx, p_out, "rdepth/outer.h");
    wf_fx_out(fx, p_ch, "rdepth/ch.h");
    wf_fx_out(fx, p_ch_ff, "rdepth/ch_ff.h");
    wf_fx_out(fx, p_ch_vt, "rdepth/ch_vt.h");
    wf_fx_out(fx, p_wch, "rdepth/wrap_ch.h");
    wf_fx_out(fx, p_a, "rdepth/a.c");
    wf_fx_out(fx, p_a2, "rdepth/a2.c");
    wf_fx_out(fx, p_a3, "rdepth/a3.c");
    wf_fx_out(fx, p_b63, "rdepth/b63.c");
    wf_fx_out(fx, p_b64, "rdepth/b64.c");
    wf_fx_out(fx, p_t64, "rdepth/twice64.c");
    wf_fx_out(fx, p_ca, "rdepth/ca.c");
    wf_fx_out(fx, p_ca2, "rdepth/ca2.c");
    wf_fx_out(fx, p_ca3, "rdepth/ca3.c");
    wf_fx_out(fx, p_cb62, "rdepth/cb62.c");
    wf_fx_out(fx, p_cb63, "rdepth/cb63.c");
    wf_fx_out(fx, p_da, "rdepth/da.c");
    wf_fx_out(fx, p_da2, "rdepth/da2.c");
    wf_fx_out(fx, p_da3, "rdepth/da3.c");
    wf_fx_out(fx, p_db63, "rdepth/db63.c");
    wf_fx_out(fx, p_db64, "rdepth/db64.c");
    wf_fx_out(fx, p_db64off, "rdepth/db64off.c");
    wf_fx_out(fx, p_wa, "rdepth/wa.c");
    wf_fx_out(fx, p_wa2, "rdepth/wa2.c");
    wf_fx_out(fx, p_wa3, "rdepth/wa3.c");
    wf_fx_out(fx, p_wb63, "rdepth/wb63.c");
    wf_fx_out(fx, p_wb64, "rdepth/wb64.c");
    wf_fx_out(fx, p_fa, "rdepth/fa.c");
    wf_fx_out(fx, p_fa2, "rdepth/fa2.c");
    wf_fx_out(fx, p_fa3, "rdepth/fa3.c");
    wf_fx_out(fx, p_fb62, "rdepth/fb62.c");
    wf_fx_out(fx, p_fb63, "rdepth/fb63.c");
    wf_fx_out(fx, p_fb63off, "rdepth/fb63off.c");
    wf_fx_out(fx, p_fb64off, "rdepth/fb64off.c");
    wf_fx_out(fx, p_va, "rdepth/va.c");
    wf_fx_out(fx, p_va2, "rdepth/va2.c");
    wf_fx_out(fx, p_va3, "rdepth/va3.c");
    wf_fx_out(fx, p_vb62, "rdepth/vb62.c");
    wf_fx_out(fx, p_vb63, "rdepth/vb63.c");
    wf_fx_out(fx, p_vb63off, "rdepth/vb63off.c");
    wf_fx_out(fx, p_vb64off, "rdepth/vb64off.c");
    static const char ch_text[] =
        "#ifdef CH_M0\nextern int ch_decl_0_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M1\nextern int ch_decl_1_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M2\nextern int ch_decl_2_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M3\nextern int ch_decl_3_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M4\nextern int ch_decl_4_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M5\nextern int ch_decl_5_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n";
    static const char ch_ff_text[] =
        "#ifdef CH_M0\n\f#if 1\nextern int ch_decl_0_0000000000000000000000000000000000000000000000000000000000000000000000;\n\f#endif\n#endif\n"
        "#ifdef CH_M1\nextern int ch_decl_1_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M2\nextern int ch_decl_2_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M3\nextern int ch_decl_3_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M4\nextern int ch_decl_4_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M5\nextern int ch_decl_5_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n";
    static const char ch_vt_text[] =
        "#ifdef CH_M0\n\v#if 1\nextern int ch_decl_0_0000000000000000000000000000000000000000000000000000000000000000000000;\n\v#endif\n#endif\n"
        "#ifdef CH_M1\nextern int ch_decl_1_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M2\nextern int ch_decl_2_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M3\nextern int ch_decl_3_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M4\nextern int ch_decl_4_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n"
        "#ifdef CH_M5\nextern int ch_decl_5_0000000000000000000000000000000000000000000000000000000000000000000000;\n#endif\n";
    ok = ok && wf_write_text(p_h, "#if 1\nextern int x;\n#endif\n") &&
         wf_write_text(p_in, "#if 1\nextern int inner_x;\n#endif\n") &&
         wf_write_text(p_out, "#if 1\n#include \"inner.h\"\n#endif\n") &&
         wf_write_text(p_ch, ch_text) &&
         wf_write_text(p_ch_ff, ch_ff_text) &&
         wf_write_text(p_ch_vt, ch_vt_text) &&
         wf_write_text(p_wch, "#include \"ch.h\"\n") &&
         wf_write_text(p_a, "#include \"h.h\"\nint a(void) { return 1; }\n") &&
         wf_write_text(p_a2, "#include \"h.h\"\nint a2(void) { return 2; }\n") &&
         wf_write_text(p_a3, "#include \"h.h\"\nint a3(void) { return 3; }\n") &&
         wf_fx_write_cond_depth_body(p_b63, "", "#if 1\n", 63, "#include \"h.h\"\nint b63(void) { return 3; }\n", 63) &&
         wf_fx_write_cond_depth_body(p_b64, "", "#if 1\n", 64, "#include \"h.h\"\nint b64(void) { return 4; }\n", 64) &&
         wf_fx_write_cond_depth_body(p_t64, "#include \"h.h\"\n", "#if 1\n", 64, "#include \"h.h\"\nint t64(void) { return 5; }\n", 64) &&
         wf_write_text(p_ca, "#include \"outer.h\"\nint ca(void) { return 1; }\n") &&
         wf_write_text(p_ca2, "#include \"outer.h\"\nint ca2(void) { return 2; }\n") &&
         wf_write_text(p_ca3, "#include \"outer.h\"\nint ca3(void) { return 3; }\n") &&
         wf_fx_write_cond_depth_body(p_cb62, "", "#if 1\n", 62, "#include \"outer.h\"\nint cb62(void) { return 3; }\n", 62) &&
         wf_fx_write_cond_depth_body(p_cb63, "", "#if 1\n", 63, "#include \"outer.h\"\nint cb63(void) { return 4; }\n", 63) &&
         wf_write_text(p_da, "#include \"ch.h\"\nint da(void) { return 1; }\n") &&
         wf_write_text(p_da2, "#define CH_M0 1\n#include \"ch.h\"\nint da2(void) { return 2; }\n") &&
         wf_write_text(p_da3, "#define CH_M0 1\n#include \"ch.h\"\nint da3(void) { return 3; }\n") &&
         wf_fx_write_cond_depth_body(p_db63, "#define CH_M0 1\n", "#if 1\n", 63, "#include \"ch.h\"\nint db63(void) { return 4; }\n", 63) &&
         wf_fx_write_cond_depth_body(p_db64, "#define CH_M0 1\n", "#if 1\n", 64, "#include \"ch.h\"\nint db64(void) { return 5; }\n", 64) &&
         wf_fx_write_cond_depth_body(p_db64off, "", "#if 1\n", 64, "#include \"ch.h\"\nint db64off(void) { return 6; }\n", 64) &&
         wf_write_text(p_wa, "#define CH_M0 1\n#include \"wrap_ch.h\"\nint wa(void) { return 1; }\n") &&
         wf_write_text(p_wa2, "#define CH_M0 1\n#include \"wrap_ch.h\"\nint wa2(void) { return 2; }\n") &&
         wf_write_text(p_wa3, "#define CH_M0 1\n#include \"wrap_ch.h\"\nint wa3(void) { return 3; }\n") &&
         wf_fx_write_cond_depth_body(p_wb63, "#define CH_M0 1\n", "#if 1\n", 63, "#include \"wrap_ch.h\"\nint wb63(void) { return 4; }\n", 63) &&
         wf_fx_write_cond_depth_body(p_wb64, "#define CH_M0 1\n", "#if 1\n", 64, "#include \"wrap_ch.h\"\nint wb64(void) { return 5; }\n", 64) &&
         wf_write_text(p_fa, "#include \"ch_ff.h\"\nint fa(void) { return 1; }\n") &&
         wf_write_text(p_fa2, "#define CH_M0 1\n#include \"ch_ff.h\"\nint fa2(void) { return 2; }\n") &&
         wf_write_text(p_fa3, "#define CH_M0 1\n#include \"ch_ff.h\"\nint fa3(void) { return 3; }\n") &&
         wf_fx_write_cond_depth_body(p_fb62, "#define CH_M0 1\n", "#if 1\n", 62, "#include \"ch_ff.h\"\nint fb62(void) { return 4; }\n", 62) &&
         wf_fx_write_cond_depth_body(p_fb63, "#define CH_M0 1\n", "#if 1\n", 63, "#include \"ch_ff.h\"\nint fb63(void) { return 5; }\n", 63) &&
         wf_fx_write_cond_depth_body(p_fb63off, "", "#if 1\n", 63, "#include \"ch_ff.h\"\nint fb63off(void) { return 6; }\n", 63) &&
         wf_fx_write_cond_depth_body(p_fb64off, "", "#if 1\n", 64, "#include \"ch_ff.h\"\nint fb64off(void) { return 7; }\n", 64) &&
         wf_write_text(p_va, "#include \"ch_vt.h\"\nint va(void) { return 1; }\n") &&
         wf_write_text(p_va2, "#define CH_M0 1\n#include \"ch_vt.h\"\nint va2(void) { return 2; }\n") &&
         wf_write_text(p_va3, "#define CH_M0 1\n#include \"ch_vt.h\"\nint va3(void) { return 3; }\n") &&
         wf_fx_write_cond_depth_body(p_vb62, "#define CH_M0 1\n", "#if 1\n", 62, "#include \"ch_vt.h\"\nint vb62(void) { return 4; }\n", 62) &&
         wf_fx_write_cond_depth_body(p_vb63, "#define CH_M0 1\n", "#if 1\n", 63, "#include \"ch_vt.h\"\nint vb63(void) { return 5; }\n", 63) &&
         wf_fx_write_cond_depth_body(p_vb63off, "", "#if 1\n", 63, "#include \"ch_vt.h\"\nint vb63off(void) { return 6; }\n", 63) &&
         wf_fx_write_cond_depth_body(p_vb64off, "", "#if 1\n", 64, "#include \"ch_vt.h\"\nint vb64off(void) { return 7; }\n", 64);
    if (wf_fx_need(fx, ok ? 0 : 1, "writing rdepth/"))
    {
        static const char depth_msg[] = "preprocessor #if nesting depth exceeded";
        char obj[BUSTER_WF_FX_PATH];
        char clang_o[BUSTER_WF_FX_PATH];
        // 1. Standalone refusal cases must fail in both drivers; depth-64 controls must match clang in both drivers.
        const char* const single_fail[4][2] = {
            { "rdepth b64.c alone", p_b64 },
            { "rdepth twice64.c alone", p_t64 },
            { "rdepth fb63.c alone (form feed)", p_fb63 },
            { "rdepth vb63.c alone (vertical tab)", p_vb63 },
        };
        for (uint32_t i = 0; i < 4; i += 1)
        {
            for (uint32_t d = 0; d < 2; d += 1)
            {
                wf_fx_out(fx, obj, "rdepth/out/single-%u-%u.o", i, d);
                (void)unlink(obj);
                const int rc = d == 0
                                   ? BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-std=c17", inc, "-c", single_fail[i][1], "-o", obj)
                                   : BUSTER_WF_FX_RUN(NULL, fx->log, opt, "-std=c17", "-O2", inc, "-c", single_fail[i][1], "-o", obj);
                if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, depth_msg) || wf_path_exists(obj))
                {
                    wf_fx_fail(fx, "%s (%s): not refused with \"%s\" and no object (exit %d):", single_fail[i][0], d == 0 ? "buster-cc" : "buster-opt -O2", depth_msg, rc);
                    wf_fx_print_file(fx->log);
                }
            }
        }
        // 2. Batch refusal cases covering ordinary variant replay, --no-demand, fast dm_edge replay,
        // compositional nested includes and conditional-dispatch headers (both orders for a.c / b64.c).
        const struct
        {
            const char* label;
            const char* opt_flag;
            const char* units[6];
            const char* forbidden_obj;
        } fail_batches[] = {
            { "rdepth batch a.c b64.c", NULL, { p_a, p_b64, NULL, NULL, NULL, NULL }, "rdepth/out/b64.o" },
            { "rdepth batch b64.c a.c", NULL, { p_b64, p_a, NULL, NULL, NULL, NULL }, "rdepth/out/b64.o" },
            { "rdepth batch a.c b64.c --no-demand", "--no-demand", { p_a, p_b64, NULL, NULL, NULL, NULL }, "rdepth/out/b64.o" },
            { "rdepth batch b64.c a.c --no-demand", "--no-demand", { p_b64, p_a, NULL, NULL, NULL, NULL }, "rdepth/out/b64.o" },
            { "rdepth batch a.c a2.c a3.c b64.c (fast edge)", NULL, { p_a, p_a2, p_a3, p_b64, NULL, NULL }, "rdepth/out/b64.o" },
            { "rdepth batch ca.c cb63.c", NULL, { p_ca, p_cb63, NULL, NULL, NULL, NULL }, "rdepth/out/cb63.o" },
            { "rdepth batch ca.c cb63.c --no-demand", "--no-demand", { p_ca, p_cb63, NULL, NULL, NULL, NULL }, "rdepth/out/cb63.o" },
            { "rdepth batch ca.c ca2.c ca3.c cb63.c (fast edge)", NULL, { p_ca, p_ca2, p_ca3, p_cb63, NULL, NULL }, "rdepth/out/cb63.o" },
            { "rdepth batch da.c da2.c da3.c db64.c (cond hdr)", NULL, { p_da, p_da2, p_da3, p_db64, NULL, NULL }, "rdepth/out/db64.o" },
            { "rdepth batch da.c da2.c wa.c wb64.c (dm cond)", NULL, { p_da, p_da2, p_wa, p_wb64, NULL, NULL }, "rdepth/out/wb64.o" },
            { "rdepth batch da.c da2.c wa.c wa2.c wa3.c wb64.c (dm cond edge)", NULL, { p_da, p_da2, p_wa, p_wa2, p_wa3, p_wb64 }, "rdepth/out/wb64.o" },
            { "rdepth batch fa.c fa2.c fa3.c fb63.c (form feed)", NULL, { p_fa, p_fa2, p_fa3, p_fb63, NULL, NULL }, "rdepth/out/fb63.o" },
            { "rdepth batch fa.c fa2.c fa3.c fb63.c --no-demand (form feed)", "--no-demand", { p_fa, p_fa2, p_fa3, p_fb63, NULL, NULL }, "rdepth/out/fb63.o" },
            { "rdepth batch va.c va2.c va3.c vb63.c (vertical tab)", NULL, { p_va, p_va2, p_va3, p_vb63, NULL, NULL }, "rdepth/out/vb63.o" },
            { "rdepth batch va.c va2.c va3.c vb63.c --no-demand (vertical tab)", "--no-demand", { p_va, p_va2, p_va3, p_vb63, NULL, NULL }, "rdepth/out/vb63.o" },
        };
        for (uint32_t i = 0; i < BUSTER_WF_FX_COUNT(fail_batches); i += 1)
        {
            wf_fx_out(fx, obj, "%s", fail_batches[i].forbidden_obj);
            (void)unlink(obj);
            const char* argv[12];
            uint32_t ac = 0;
            argv[ac++] = fx->cc;
            argv[ac++] = "-c";
            argv[ac++] = inc;
            if (fail_batches[i].opt_flag != NULL)
            {
                argv[ac++] = fail_batches[i].opt_flag;
            }
            for (uint32_t u = 0; u < 6 && fail_batches[i].units[u] != NULL; u += 1)
            {
                argv[ac++] = fail_batches[i].units[u];
            }
            argv[ac] = NULL;
            const int rc = wf_run_proc((char* const*)argv, odir, NULL, fx->log, fx->log, NULL, 0, BUSTER_WF_FX_TIMEOUT);
            if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, depth_msg) || wf_path_exists(obj))
            {
                wf_fx_fail(fx, "%s: not refused with \"%s\" and no object (exit %d):", fail_batches[i].label, depth_msg, rc);
                wf_fx_print_file(fx->log);
            }
        }
        // 3. Passing controls at exact depth 64 (and inactive depth-64 conditional header) must succeed and match clang.
        const struct
        {
            const char* label;
            const char* opt_flag;
            const char* units[6];
            const char* check_src;
            const char* check_obj;
            bool expect_edge_hit;
        } pass_batches[] = {
            { "rdepth b63.c alone", NULL, { p_b63, NULL, NULL, NULL, NULL, NULL }, p_b63, "rdepth/out/b63.o", false },
            { "rdepth batch a.c a2.c a3.c b63.c (fast edge)", "--demand-stats", { p_a, p_a2, p_a3, p_b63, NULL, NULL }, p_b63, "rdepth/out/b63.o", true },
            { "rdepth batch a.c a2.c b63.c --no-demand", "--no-demand", { p_a, p_a2, p_b63, NULL, NULL, NULL }, p_b63, "rdepth/out/b63.o", false },
            { "rdepth batch ca.c ca2.c ca3.c cb62.c (fast edge)", "--demand-stats", { p_ca, p_ca2, p_ca3, p_cb62, NULL, NULL }, p_cb62, "rdepth/out/cb62.o", true },
            { "rdepth batch ca.c ca2.c cb62.c --no-demand", "--no-demand", { p_ca, p_ca2, p_cb62, NULL, NULL, NULL }, p_cb62, "rdepth/out/cb62.o", false },
            { "rdepth batch da.c da2.c da3.c db63.c", NULL, { p_da, p_da2, p_da3, p_db63, NULL, NULL }, p_db63, "rdepth/out/db63.o", false },
            { "rdepth batch da.c da2.c da3.c db64off.c", NULL, { p_da, p_da2, p_da3, p_db64off, NULL, NULL }, p_db64off, "rdepth/out/db64off.o", false },
            { "rdepth batch da.c da2.c wa.c wa2.c wa3.c wb63.c (dm cond edge)", "--demand-stats", { p_da, p_da2, p_wa, p_wa2, p_wa3, p_wb63 }, p_wb63, "rdepth/out/wb63.o", true },
            { "rdepth fb62.c alone (form feed)", NULL, { p_fb62, NULL, NULL, NULL, NULL, NULL }, p_fb62, "rdepth/out/fb62.o", false },
            { "rdepth batch fa.c fa2.c fa3.c fb62.c (form feed)", NULL, { p_fa, p_fa2, p_fa3, p_fb62, NULL, NULL }, p_fb62, "rdepth/out/fb62.o", false },
            { "rdepth batch fa.c fa2.c fa3.c fb62.c --no-demand (form feed)", "--no-demand", { p_fa, p_fa2, p_fa3, p_fb62, NULL, NULL }, p_fb62, "rdepth/out/fb62.o", false },
            { "rdepth fb63off.c alone (form feed inactive)", NULL, { p_fb63off, NULL, NULL, NULL, NULL, NULL }, p_fb63off, "rdepth/out/fb63off.o", false },
            { "rdepth batch fa.c fa2.c fa3.c fb63off.c (form feed inactive)", NULL, { p_fa, p_fa2, p_fa3, p_fb63off, NULL, NULL }, p_fb63off, "rdepth/out/fb63off.o", false },
            { "rdepth batch fa.c fa2.c fa3.c fb63off.c --no-demand (form feed inactive)", "--no-demand", { p_fa, p_fa2, p_fa3, p_fb63off, NULL, NULL }, p_fb63off, "rdepth/out/fb63off.o", false },
            { "rdepth batch fa.c fa2.c fa3.c fb64off.c (form feed inactive 64)", NULL, { p_fa, p_fa2, p_fa3, p_fb64off, NULL, NULL }, p_fb64off, "rdepth/out/fb64off.o", false },
            { "rdepth batch fa.c fa2.c fa3.c fb64off.c --no-demand (form feed inactive 64)", "--no-demand", { p_fa, p_fa2, p_fa3, p_fb64off, NULL, NULL }, p_fb64off, "rdepth/out/fb64off.o", false },
            { "rdepth vb62.c alone (vertical tab)", NULL, { p_vb62, NULL, NULL, NULL, NULL, NULL }, p_vb62, "rdepth/out/vb62.o", false },
            { "rdepth batch va.c va2.c va3.c vb62.c (vertical tab)", NULL, { p_va, p_va2, p_va3, p_vb62, NULL, NULL }, p_vb62, "rdepth/out/vb62.o", false },
            { "rdepth batch va.c va2.c va3.c vb62.c --no-demand (vertical tab)", "--no-demand", { p_va, p_va2, p_va3, p_vb62, NULL, NULL }, p_vb62, "rdepth/out/vb62.o", false },
            { "rdepth vb63off.c alone (vertical tab inactive)", NULL, { p_vb63off, NULL, NULL, NULL, NULL, NULL }, p_vb63off, "rdepth/out/vb63off.o", false },
            { "rdepth batch va.c va2.c va3.c vb63off.c (vertical tab inactive)", NULL, { p_va, p_va2, p_va3, p_vb63off, NULL, NULL }, p_vb63off, "rdepth/out/vb63off.o", false },
            { "rdepth batch va.c va2.c va3.c vb63off.c --no-demand (vertical tab inactive)", "--no-demand", { p_va, p_va2, p_va3, p_vb63off, NULL, NULL }, p_vb63off, "rdepth/out/vb63off.o", false },
            { "rdepth batch va.c va2.c va3.c vb64off.c (vertical tab inactive 64)", NULL, { p_va, p_va2, p_va3, p_vb64off, NULL, NULL }, p_vb64off, "rdepth/out/vb64off.o", false },
            { "rdepth batch va.c va2.c va3.c vb64off.c --no-demand (vertical tab inactive 64)", "--no-demand", { p_va, p_va2, p_va3, p_vb64off, NULL, NULL }, p_vb64off, "rdepth/out/vb64off.o", false },
        };
        for (uint32_t i = 0; i < BUSTER_WF_FX_COUNT(pass_batches); i += 1)
        {
            wf_fx_out(fx, clang_o, "rdepth/out/clang-%u.o", i);
            wf_fx_out(fx, obj, "%s", pass_batches[i].check_obj);
            (void)unlink(clang_o);
            (void)unlink(obj);
            const char* argv[12];
            uint32_t ac = 0;
            argv[ac++] = fx->cc;
            argv[ac++] = "-c";
            argv[ac++] = inc;
            if (pass_batches[i].opt_flag != NULL)
            {
                argv[ac++] = pass_batches[i].opt_flag;
            }
            for (uint32_t u = 0; u < 6 && pass_batches[i].units[u] != NULL; u += 1)
            {
                argv[ac++] = pass_batches[i].units[u];
            }
            argv[ac] = NULL;
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", inc, "-c", pass_batches[i].check_src, "-o", clang_o), pass_batches[i].label) &&
                wf_fx_need(fx, wf_run_proc((char* const*)argv, odir, NULL, fx->log, fx->log, NULL, 0, BUSTER_WF_FX_TIMEOUT), pass_batches[i].label))
            {
                if (pass_batches[i].expect_edge_hit && !wf_file_has(fx->log, "includes_taken=1"))
                {
                    wf_fx_fail(fx, "%s: expected fast dm_edge replay (includes_taken=1):", pass_batches[i].label);
                    wf_fx_print_file(fx->log);
                }
                wf_fx_same_view(fx, pass_batches[i].label, clang_o, obj, WF_FX_NAMES, "symbols");
            }
        }
        const char* const single_opt_pass[5][2] = {
            { "rdepth b63.c (buster-opt -O2)", p_b63 },
            { "rdepth fb62.c (buster-opt -O2)", p_fb62 },
            { "rdepth fb63off.c (buster-opt -O2)", p_fb63off },
            { "rdepth vb62.c (buster-opt -O2)", p_vb62 },
            { "rdepth vb63off.c (buster-opt -O2)", p_vb63off },
        };
        for (uint32_t i = 0; i < 5; i += 1)
        {
            wf_fx_out(fx, clang_o, "rdepth/out/clang-opt-%u.o", i);
            wf_fx_out(fx, obj, "rdepth/out/wf-opt-%u.o", i);
            (void)unlink(obj);
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", inc, "-c", single_opt_pass[i][1], "-o", clang_o), single_opt_pass[i][0]) &&
                wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, opt, "-std=c17", "-O2", inc, "-c", single_opt_pass[i][1], "-o", obj), single_opt_pass[i][0]))
            {
                wf_fx_same_view(fx, single_opt_pass[i][0], clang_o, obj, WF_FX_NAMES, "symbols");
            }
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
    wf_fx_cond_replay_depth(fx);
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
        // in one unit and in a 1-lane batch: match clang -std=c17 -pedantic-errors and ensure suppressed
        // diagnostics in system headers or under -w do not leak through header replay (#6761).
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

static bool wf_fx_write_cond_depth(const char* path, const char* prolog, const char* open_line, uint32_t open_count, const char* tail_open, uint32_t close_count, bool has_body)
{
    FILE* const fp = fopen(path, "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        fputs(prolog, fp);
        for (uint32_t i = 0; i < open_count; i += 1)
        {
            fputs(open_line, fp);
        }
        fputs(tail_open, fp);
        if (has_body)
        {
            fputs("int f(void) { return 1; }\n", fp);
        }
        for (uint32_t i = 0; i < close_count; i += 1)
        {
            fputs("#endif\n", fp);
        }
        ok = fclose(fp) == 0;
    }
    return ok;
}

static void wf_fx_cond_depth_check(WfFx* fx, const char* opt, const char* label, const char* src, const char* expected_err, bool clang_checks)
{
    char clang_o[BUSTER_WF_FX_PATH];
    char wf_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, clang_o, "depth-clang.o");
    wf_fx_out(fx, wf_o, "depth-wf.o");
    bool have_clang = false;
    if (clang_checks)
    {
        (void)unlink(clang_o);
        const int crc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", src, "-o", clang_o);
        if (expected_err == NULL)
        {
            have_clang = wf_fx_need(fx, crc, label);
        }
        else if (!wf_fx_exited_refusing(crc))
        {
            wf_fx_fail(fx, "%s: clang did not refuse (exit %d)", label, crc);
        }
    }
    static const char* const driver_names[2] = {
        "buster-cc",
        "buster-opt -O2",
    };
    const char* const drivers[2] = {
        fx->cc,
        opt,
    };
    for (uint32_t d = 0; d < 2; d += 1)
    {
        (void)unlink(wf_o);
        const int rc = d == 0
                           ? BUSTER_WF_FX_RUN(NULL, fx->log, drivers[d], "-std=c17", "-c", src, "-o", wf_o)
                           : BUSTER_WF_FX_RUN(NULL, fx->log, drivers[d], "-std=c17", "-O2", "-c", src, "-o", wf_o);
        if (expected_err == NULL)
        {
            char what[160];
            snprintf(what, sizeof(what), "%s (%s)", label, driver_names[d]);
            if (wf_fx_need(fx, rc, what))
            {
                if (!wf_path_exists(wf_o))
                {
                    wf_fx_fail(fx, "%s: no object written", what);
                }
                else if (have_clang)
                {
                    wf_fx_same_view(fx, what, clang_o, wf_o, WF_FX_NAMES, "symbols");
                }
            }
        }
        else if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, expected_err) || wf_path_exists(wf_o))
        {
            wf_fx_fail(fx, "%s (%s): not refused with \"%s\" and no object (exit %d):", label, driver_names[d], expected_err, rc);
            wf_fx_print_file(fx->log);
        }
    }
}

// Active conditional nesting boundary at depths 63, 64 and 65 (#7278): balanced and missing #endif across all five
// #if/#ifdef/#ifndef push sites (fast and slow paths), plus #elif/#else at depth 64 -> 65 and inactive #if 0 at depth 64,
// in both buster-cc and buster-opt -O2.
static void wf_fx_cond_depth(WfFx* fx)
{
    static const struct
    {
        const char* name;
        const char* prolog;
        const char* open_line;
    } forms[] = {
        { "if1_fast", "", "#if 1\n" },
        { "ifexpr_fast", "", "#if 1 + 0\n" },
        { "ifdef_fast", "#define WF_CD_DEF 1\n", "#ifdef WF_CD_DEF\n" },
        { "ifndef_fast", "", "#ifndef WF_CD_UNDEF\n" },
        { "if_slow", "", "#/**/if 1\n" },
        { "ifdef_slow", "#define WF_CD_DEF 1\n", "#ifdef /*c*/ WF_CD_DEF\n" },
        { "ifndef_slow", "", "#ifndef /*c*/ WF_CD_UNDEF\n" },
    };
    static const struct
    {
        const char* name;
        const char* prolog;
        const char* tail_open;
        uint32_t close_count;
        bool has_body;
        const char* expected_err;
        bool clang_checks;
    } extras[] = {
        { "elif_65_bal", "", "#if 0\n#elif 1\n", 65, true, "preprocessor #if nesting depth exceeded", false },
        { "elif_65_unterm", "", "#if 0\n#elif 1\n", 64, true, "preprocessor #if nesting depth exceeded", true },
        { "else_65_bal", "", "#if 0\n#else\n", 65, true, "preprocessor #if nesting depth exceeded", false },
        { "else_65_unterm", "", "#if 0\n#else\n", 64, true, "preprocessor #if nesting depth exceeded", true },
        { "inactive_at_64", "", "#if 0\n#endif\n", 64, true, NULL, true },
        { "if_eof_65_unterm", "", "#if 1\n", 0, false, "preprocessor #if nesting depth exceeded", true },
        { "ifexpr_slow_65_bal", "", "#/**/if 1 + 0\n", 65, true, "preprocessor #if nesting depth exceeded", false },
        { "ifexpr_slow_65_unterm", "", "#/**/if 1 + 0\n", 64, true, "preprocessor #if nesting depth exceeded", true },
        { "ifdef_hashcmt_65_bal", "#define WF_CD_DEF 1\n", "#/**/ifdef WF_CD_DEF\n", 65, true, "preprocessor #if nesting depth exceeded", false },
        { "ifdef_hashcmt_65_unterm", "#define WF_CD_DEF 1\n", "#/**/ifdef WF_CD_DEF\n", 64, true, "preprocessor #if nesting depth exceeded", true },
        { "ifndef_hashcmt_65_bal", "", "#/**/ifndef WF_CD_UNDEF\n", 65, true, "preprocessor #if nesting depth exceeded", false },
        { "ifndef_hashcmt_65_unterm", "", "#/**/ifndef WF_CD_UNDEF\n", 64, true, "preprocessor #if nesting depth exceeded", true },
    };
    char opt[PATH_MAX];
    if (!wf_fx_cond_opt_driver(fx, opt))
    {
        wf_fx_fail(fx, "cond needs EXTRA, a buster-opt");
    }
    else
    {
        char src[BUSTER_WF_FX_PATH];
        for (uint32_t k = 0; k < BUSTER_WF_FX_COUNT(forms); k += 1)
        {
            for (uint32_t depth = 63; depth <= 65; depth += 1)
            {
                for (uint32_t missing = 0; missing < 2; missing += 1)
                {
                    char label[128];
                    snprintf(label, sizeof(label), "depth_%s_%u_%s", forms[k].name, depth, missing == 0 ? "bal" : "unterm");
                    wf_fx_out(fx, src, "gen/%s.c", label);
                    if (wf_fx_need(fx, wf_fx_write_cond_depth(src, forms[k].prolog, forms[k].open_line, depth, "", depth - missing, true) ? 0 : 1, label))
                    {
                        const char* const expected = depth == 65 ? "preprocessor #if nesting depth exceeded"
                                                                 : (missing == 0 ? NULL : "unterminated conditional directive");
                        const bool ask_clang = depth < 65 || missing != 0;
                        wf_fx_cond_depth_check(fx, opt, label, src, expected, ask_clang);
                    }
                }
            }
        }
        for (uint32_t i = 0; i < BUSTER_WF_FX_COUNT(extras); i += 1)
        {
            wf_fx_out(fx, src, "gen/depth_%s.c", extras[i].name);
            if (wf_fx_need(fx, wf_fx_write_cond_depth(src, extras[i].prolog, "#if 1\n", 64, extras[i].tail_open, extras[i].close_count, extras[i].has_body) ? 0 : 1, extras[i].name))
            {
                wf_fx_cond_depth_check(fx, opt, extras[i].name, src, extras[i].expected_err, extras[i].clang_checks);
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
        wf_fx_cond_depth(fx);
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
    "typedef int ar_uw_unknown __attribute__((mode(unwind_word2)));",
    "typedef int ar_uw_partial __attribute__((mode(__unwind_word)));",
    "typedef int ar_uw_case __attribute__((mode(UNWIND_WORD)));",
    "typedef float ar_uw_float __attribute__((mode(unwind_word)));",
    "typedef _Bool ar_uw_bool __attribute__((mode(unwind_word)));",
    "typedef int *ar_uw_ptr __attribute__((mode(unwind_word)));",
    "int ar_uw_var __attribute__((mode(unwind_word)));",
    "int ar_uw_se_suf(void) { return (int)sizeof(({ int x __attribute__((mode(unwind_word))); x; })); }",
    "int ar_uw_se_lead(void) { return (int)sizeof(({ int __attribute__((mode(unwind_word))) x; x; })); }",
    "__attribute__((section(\"ar_same\"))) int ar_fn(void) { return 1; }\n__attribute__((section(\"ar_same\"))) int ar_var = 2;",
    "__attribute__((section(\".data\"))) int ar_bad_sec(void) { return 1; }",
    "static int ar_ws __attribute__((weak));\nint *ar_p(void) { return &ar_ws; }",
    "int ar_if(void) __attribute__((ifunc(\"ar_missing\")));",
    "void ar_f(int *p);\nint ar_g(void) { static int s __attribute__((cleanup(ar_f))) = 1; return s; }",
    "void ar_f(int *p);\nint ar_g(int n) { void *t[] = { &&a, &&out }; { int x __attribute__((cleanup(ar_f))) = 1; goto *t[n]; a: return x; } out: return 2; }",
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
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double);\nint ar_ov(long);",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(int) { return 0; }",
    "int ar_ov(int);\nint ar_ov(int) __attribute__((overloadable)) { return 0; }",
    "int ar_ov() __attribute__((overloadable));",
    "int ar_ov_v __attribute__((overloadable));",
    "typedef int ar_ov_t __attribute__((overloadable));",
    "int ar_ov(int) __attribute__((overloadable));\ndouble ar_ov(int) __attribute__((overloadable));",
    "int ar_ov(int x) __attribute__((overloadable)) { return x; }\nint ar_ov(int x) __attribute__((overloadable)) { return x + 1; }",
    "struct ar_s { int x; };\nint ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nint ar_call(struct ar_s s) { return ar_ov(s); }",
    "int ar_ov(int, double) __attribute__((overloadable));\nint ar_ov(double, int) __attribute__((overloadable));\nint ar_call(void) { return ar_ov(1, 2); }",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nvoid *ar_p = (void *)ar_ov;",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nvoid ar_f(int k) { int (*p)(int) = k ? ar_ov : ar_ov; (void)p; }",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nvoid ar_f(void) { int (*p)(int) = (0, ar_ov); (void)p; }",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nvoid ar_f(void) { static int (*p)(int) = 1 ? ar_ov : ar_ov; (void)p; }",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nvoid ar_f(void) { static int (*p)(int) = (0, ar_ov); (void)p; }",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nint (*ar_gp)(int) = 1 ? ar_ov : ar_ov;",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nint (*ar_gp)(int) = (0, ar_ov);",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nint ar_f(void) { return (*ar_ov)(1); }",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nvoid ar_f(void) { int (*p)(int) = &(&ar_ov); (void)p; }",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nvoid ar_f(void) { int (*p)(int) = ({ ar_ov; }); (void)p; }",
    "int ar_ov(int) __attribute__((overloadable));\nint ar_ov(double) __attribute__((overloadable));\nint ar_f(void) { return (int)sizeof(ar_ov); }",
    "enum ar_e0 { AR_Z0 = 0 };\nstruct ar_q;\nint ar_ov(signed char) __attribute__((overloadable));\nint ar_ov(struct ar_q *) __attribute__((overloadable));\nint ar_ov(float _Complex) __attribute__((overloadable));\nint ar_call(void) { return ar_ov(AR_Z0); }",
    "#define AR_P10(p) int p##0,int p##1,int p##2,int p##3,int p##4,int p##5,int p##6,int p##7,int p##8,int p##9\n#define AR_A10 0,0,0,0,0,0,0,0,0,0\nint ar_ov(AR_P10(a),AR_P10(b),AR_P10(c),AR_P10(d),int *,int) __attribute__((overloadable));\nint ar_call(long *p) { return ar_ov(AR_A10,AR_A10,AR_A10,AR_A10,p,1); }",
    "#define AR_P10(p) int p##0,int p##1,int p##2,int p##3,int p##4,int p##5,int p##6,int p##7,int p##8,int p##9\n#define AR_A10 0,0,0,0,0,0,0,0,0,0\nint ar_ov(AR_P10(a),AR_P10(b),AR_P10(c),AR_P10(d),int,double) __attribute__((overloadable));\nint ar_ov(AR_P10(a),AR_P10(b),AR_P10(c),AR_P10(d),double,int) __attribute__((overloadable));\nint ar_call(void) { return ar_ov(AR_A10,AR_A10,AR_A10,AR_A10,1,2); }",
    "#define AR_M1(n) struct ar_m##n { int x; }; int ar_ov(struct ar_m##n *) __attribute__((overloadable));\n#define AR_M10(t) AR_M1(t##0) AR_M1(t##1) AR_M1(t##2) AR_M1(t##3) AR_M1(t##4) AR_M1(t##5) AR_M1(t##6) AR_M1(t##7) AR_M1(t##8) AR_M1(t##9)\nAR_M10(1) AR_M10(2) AR_M10(3) AR_M10(4) AR_M10(5) AR_M10(6) AR_M10(7)\nint ar_call(void) { return ar_ov(0); }",
    "int ar_ov(int) __attribute__((overloadable, unavailable));\nint ar_ov(double) __attribute__((overloadable));\nint ar_call(void) { return ar_ov(1); }",
    "int ar_ov(int) __attribute__((overloadable, unavailable));\nint ar_call(void) { return sizeof(ar_ov(1)); }",
    "#include <tgmath.h>\ndouble ar_tg(int *p) { return fabs(p); }",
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

// Aliases in a unit and in a shared header, then the same names without them: each object of the batch equals the unit's
// alone, with headers on demand and in full.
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
    for (uint32_t full = 0u; full < 2u && ok; full += 1u)
    {
        const char* const what = full == 0u ? "alias batch" : "alias batch (--no-demand)";
        for (uint32_t u = 0u; u < 6u; u += 1u)
        {
            wf_fx_out(fx, path, "batch/%s.o", units[u]);
            (void)unlink(path);
        }
        wf_fx_need(fx, BUSTER_WF_FX_RUN(batch, fx->log, fx->cc, "-c", "--demand-stats", src[0], src[1], src[2], src[3], src[4], src[5], full == 0u ? NULL : "--no-demand"), what);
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

// overloadable.c's mangled symbols and custom sections (#6927, #5792) equal clang's, and the program linked with
// overloadable_main.c prints clang's values. LEVEL is "" or the optimizer's.
static void wf_fx_overloadable(WfFx* fx, const char* level)
{
    char src[BUSTER_WF_FX_PATH], main_c[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], main_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, clang_o, "ov_clang.o");
    wf_fx_out(fx, main_o, "ov_main.o");
    wf_fx_out(fx, wf_o, "ov_wf.o");
    wf_fx_in(fx, src, "attributes/overloadable.c");
    wf_fx_in(fx, main_c, "attributes/overloadable_main.c");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=gnu17", "-w", "-c", src, "-o", clang_o), "clang's overloadable.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", src, "-o", wf_o, level[0] != '\0' ? level : NULL), "overloadable.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", main_c, "-o", main_o), "overloadable_main.c"))
    {
        const WfFxView view = level[0] != '\0' ? WF_FX_SYMBOLS : WF_FX_KINDS;
        wf_fx_same_view(fx, "overloadable.c", clang_o, wf_o, view, "overloadable symbols");
        wf_fx_same_view(fx, "overloadable.c", clang_o, wf_o, WF_FX_SECTIONS, "overloadable sections");
        wf_fx_same_program(fx, "overloadable.c", main_o, clang_o, wf_o);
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

// Public <unwind.h> and direct mode(unwind_word) / __mode__(__unwind_word__) compatibility (#6788): minimal header
// compile under -std=gnu17 (-fhosted and -ffreestanding) and -std=c17 -pedantic, plus typed ABI execution against
// clang.
static void wf_fx_unwind_mode(WfFx* fx)
{
    static const char* const mode_flags[3][2] = {
        { "-std=gnu17", "-fhosted" },
        { "-std=gnu17", "-ffreestanding" },
        { "-std=c17", "-pedantic" },
    };
    static const char* const mode_names[3] = {
        "gnu17 hosted",
        "gnu17 freestanding",
        "c17 pedantic",
    };
    char minimal_c[BUSTER_WF_FX_PATH], minimal_o[BUSTER_WF_FX_PATH], minimal_clang_o[BUSTER_WF_FX_PATH];
    char src[BUSTER_WF_FX_PATH], main_c[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], main_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, minimal_c, "unwind_minimal.c");
    wf_fx_out(fx, minimal_o, "unwind_minimal.o");
    wf_fx_out(fx, minimal_clang_o, "unwind_minimal.clang.o");
    wf_fx_in(fx, src, "attributes/unwind_mode.c");
    wf_fx_in(fx, main_c, "attributes/unwind_mode_main.c");
    wf_fx_out(fx, clang_o, "unwind_mode.clang.o");
    wf_fx_out(fx, main_o, "unwind_mode_main.o");
    wf_fx_out(fx, wf_o, "unwind_mode.wf.o");
    if (wf_fx_need(fx, wf_write_text(minimal_c, "#include <unwind.h>\nint marker(void) { return 7; }\n") ? 0 : 1, "unwind_minimal.c"))
    {
        for (uint32_t m = 0u; m < 3u; m += 1u)
        {
            char label[64];
            snprintf(label, sizeof(label), "unwind_minimal.c (%s)", mode_names[m]);
            (void)wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, mode_flags[m][0], mode_flags[m][1], "-c", minimal_c, "-o", minimal_clang_o), label);
            (void)wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, mode_flags[m][0], mode_flags[m][1], "-c", minimal_c, "-o", minimal_o), label);
        }
    }
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=gnu17", "-fhosted", "-c", src, "-o", clang_o), "clang's unwind_mode.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=gnu17", "-fhosted", "-c", main_c, "-o", main_o), "unwind_mode_main.c"))
    {
        for (uint32_t m = 0u; m < 3u; m += 1u)
        {
            char label[64];
            snprintf(label, sizeof(label), "unwind_mode.c (%s)", mode_names[m]);
            if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, mode_flags[m][0], mode_flags[m][1], "-c", src, "-o", wf_o), label))
            {
                wf_fx_same_program(fx, label, main_o, clang_o, wf_o);
            }
        }
    }
}

// fn_section.c's functions (#5792), linked with GNU ld and with buster-ld (both plain and --gc-sections), print clang's
// values, carry .eh_frame records for every kept function, and drop fs_dead_gc under --gc-sections.
static void wf_fx_fn_section(WfFx* fx)
{
    char src[BUSTER_WF_FX_PATH], main_c[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], main_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH];
    char exe[BUSTER_WF_FX_PATH], want[BUSTER_WF_FX_PATH], got[BUSTER_WF_FX_PATH];
    wf_fx_in(fx, src, "attributes/fn_section.c");
    wf_fx_in(fx, main_c, "attributes/fn_section_main.c");
    wf_fx_out(fx, clang_o, "fs_clang.o");
    wf_fx_out(fx, main_o, "fs_main.o");
    wf_fx_out(fx, wf_o, "fs.o");
    wf_fx_out(fx, exe, "fs");
    wf_fx_out(fx, want, "fs_want.txt");
    wf_fx_out(fx, got, "fs_got.txt");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=gnu17", "-w", "-c", src, "-o", clang_o), "clang's fn_section.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=c17", "-c", main_c, "-o", main_o), "fn_section_main.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-no-pie", main_o, clang_o, "-o", exe), "linking clang's fn_section.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", src, "-o", wf_o), "fn_section.c"))
    {
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, want, exe), "clang's fn_section program");
        for (uint32_t l = 0u; l < (fx->extra[0] != '\0' ? 2u : 1u); l += 1u)
        {
            const char* const linker = l == 0u ? "GNU ld" : "buster-ld";
            char use[BUSTER_WF_FX_PATH];
            snprintf(use, sizeof(use), "%s%s", l == 0u ? "-fuse-ld=bfd" : "--ld-path=", l == 0u ? "" : fx->extra);
            for (uint32_t gc = 0u; gc < 2u; gc += 1u)
            {
                const char* const gc_flag = gc != 0u ? "-Wl,--gc-sections" : NULL;
                if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, use, "-no-pie", main_o, wf_o, "-o", exe, gc_flag), linker))
                {
                    const int rc = BUSTER_WF_FX_RUN(NULL, got, exe);
                    if (rc != 0 || !wf_files_equal(want, got))
                    {
                        wf_fx_fail(fx, "fn_section.c linked with %s%s: exit %d, or other values than clang's", linker, gc != 0u ? " --gc-sections" : "", rc);
                    }
                    wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, got, exe, "aligned"), "fn_section.c's fs_far at a multiple of 4096");
                    wf_fx_check_frames(fx, exe, linker);
                    if (gc != 0u)
                    {
                        WfFxLines syms = wf_fx_view(exe, WF_FX_DEFINED);
                        for (uint32_t i = 0u; i < syms.count; i += 1u)
                        {
                            if (strcmp(syms.line[i], "fs_dead_gc") == 0)
                            {
                                wf_fx_fail(fx, "fn_section.c linked with %s --gc-sections kept fs_dead_gc", linker);
                            }
                        }
                        wf_fx_free(&syms);
                    }
                }
            }
        }
    }
}

// Attributes immediately before the first parameter declaration of an old-style function definition belong to the
// function, matching clang (#6624): weak, aligned(256), visibility("hidden") and section("sx"). LEVEL is "" or the optimizer's.
static void wf_fx_kr_attrs(WfFx* fx, const char* level)
{
    char src[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH];
    wf_fx_in(fx, src, "attributes/kr_attrs.c");
    wf_fx_out(fx, clang_o, "kr_attrs_clang.o");
    wf_fx_out(fx, wf_o, "kr_attrs.o");
    if (wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=gnu17", "-w", "-c", src, "-o", clang_o), "clang's kr_attrs.c") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->cc, "-c", "-w", src, "-o", wf_o, level[0] != '\0' ? level : NULL), "kr_attrs.c"))
    {
        wf_fx_same_view(fx, "kr_attrs.c", clang_o, wf_o, WF_FX_FUNC_SECS, "function symbols and sections");
        const uint64_t want_align = wf_fx_text_align(clang_o);
        const uint64_t got_align = wf_fx_text_align(wf_o);
        if (want_align < 256u || got_align != want_align)
        {
            wf_fx_fail(fx, "kr_attrs.c: .text is aligned to %" PRIu64 ", clang's to %" PRIu64, got_align, want_align);
        }
        for (uint32_t side = 0u; side < 2u; side += 1u)
        {
            WfFxLines addrs = wf_fx_view(side == 0u ? clang_o : wf_o, WF_FX_TEXT_ADDR);
            bool found = false;
            uint64_t addr = 0u;
            for (uint32_t i = 0u; i < addrs.count && !found; i += 1u)
            {
                char* end = NULL;
                const uint64_t v = strtoull(addrs.line[i], &end, 16);
                if (end != NULL && end[0] == ' ' && strcmp(end + 1, "a2") == 0)
                {
                    addr = v;
                    found = true;
                }
            }
            if (!addrs.ok || !found || (addr & 255u) != 0u)
            {
                wf_fx_fail(fx, "kr_attrs.c (%s): a2 is not at a multiple of 256 (found=%u, addr=%#" PRIx64 ")", side == 0u ? "clang" : "wavefront", (unsigned)found, addr);
            }
            wf_fx_free(&addrs);
        }
    }
}

// linkage.c, and sections.c adds clang's sections (name, type and flags of each .init_array/.fini_array[.N], named section
// and its .rela). EXTRA is buster-ld, or a level of the optimizer, for linkage.c, kr_attrs.c and overloadable.c alone.
static void wf_fx_attributes(WfFx* fx)
{
    char src[BUSTER_WF_FX_PATH], clang_o[BUSTER_WF_FX_PATH], wf_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, clang_o, "clang.o");
    wf_fx_out(fx, wf_o, "wf.o");
    wf_fx_linkage(fx, "");
    wf_fx_kr_attrs(fx, "");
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
    wf_fx_fn_section(fx);
    wf_fx_priority_batch(fx);
    wf_fx_unwind_mode(fx);
    wf_fx_overloadable(fx, "");
    static const char* const words[9] = { "attribute", "alias", "ifunc", "weak", "cleanup", "overloadable", "overloaded", "matching", "unavailable" };
    wf_fx_refused(fx, "", wf_fx_attribute_refused, BUSTER_WF_FX_COUNT(wf_fx_attribute_refused), words, 9u);
    printf("attribute fixtures: %u failures (linkage.c, sections.c, alias.c, fn_align.c , overloadable.c and unwind_mode.c against clang%s, %u refused units)\n", fx->bad,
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
    { "again_value_zero", "'x' is defined twice", "int x = 0;\nint x = 1;" },
    { "again_value_zeros", "'x' is defined twice", "int x[3] = { 0 };\nextern int x[];\nint x[3] = { 1 };" },
    { "again_value_zero_list", "'x' is defined twice", "static char x[] = { 0, 0 };\nstatic char x[2] = { 0, 1 };" },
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
    { "again_list_scopes_ok", NULL, "void g(void) { enum { A }; void f(enum { A } x); }\nint h(enum { A = 3 } x, int (*g)(enum { A = 4 }), char (*y)[A]) { _Static_assert(sizeof *y == 3, \"\"); return A; }\nint i(int A, enum { B = sizeof(A) } b, char (*c)[B]) { return sizeof *c; }\nint j(enum { a = 2 } b, int (*c)(int a)) { return a; }" },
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
    { "again_local_scopes_ok", NULL, "int f(int a) { for (int a = 0; a < 3; a++) { int a = 1; if (a) { int a = 2; return a; } } switch (a) { int b; case 1: { int b = 1; return b; } case 2: b = 2; return b; } do { int a = 3; a++; } while (0); return ({ int a = 4; ({ int a = 5; a; }) + a; }) + a; }" },
    { "again_local_else", "'b' is declared twice in one scope", "int f(int a) { if (a) { int b = 1; } else { int b = 2; int b = 3; } return a; }" },
    { "again_local_expr", "'b' is declared twice in one scope", "int f(int a) { return a + ({ int b = 1; int b = 2; b; }); }" },
    { "again_local_unevaluated", "'b' is declared twice in one scope", "int f(int a) { return sizeof(({ int b = 1; int b = 2; b; })); }" },
    { "again_local_late", "'b' is declared twice in one scope", "int f(void) { int b = 0; { int b = 1; { int b = 2; } } for (int b = 0; b < 1; b++) ; char b[3]; return 0; }" },
    { "again_local_vla", "'b' is declared twice in one scope", "int f(int n) { int b[n]; int b; return 0; }" },
    { "again_local_static_ok", NULL, "int f(void) { static const char *const o[] = { \"a\", \"b\" }, *q = 0; static struct { int a[3]; } s = { { sizeof s } }; return sizeof o + (q != 0) + s.a[0]; }" },
    { "again_local_enum_ok", NULL, "int f(void) { int a[sizeof(enum { P = 3, Q })] = { P, Q }; int b = sizeof(struct S { int a; }) + sizeof(struct S); struct S s = { 3 }; return a[1] + b + s.a; }" },
    { "again_read_twice_behind_a_body_ok", NULL, "void f(void) { struct L { int a; }; enum { A }; }\nint a[sizeof(struct S { int b; })];\nstruct S s;\nvoid g(void) { struct L { int a; }; }\nint b[sizeof(struct R { int b; }) + sizeof(enum { B })] = { B };\nstruct R r;" },
    { "again_local_enum_and_for_ok", NULL, "int f(int a) { enum { x = 3 }; for (int x = 0; x < 2; x++) { a += x; } for (enum { y = 2 } i = y; i < y + 1; i++) { int y = 4; a += y; } int y = x; enum { z }; { int z = 1; a += z; } return a + y; }" },
    { "again_local_enum_in_for", "'y' is declared twice in one scope", "int f(int a) { for (enum { y = 2 } y = 2; y < 3; y++) { a += 1; } return a; }" },
    { "again_local_statements_ok", NULL, "int f(int a) { if (sizeof(struct S { int x; }) == 4) a = 1; if (sizeof(struct S { char x; }) == 1) a = sizeof(enum { K = 1 }); else a = sizeof(enum { K = 2 }); while (sizeof(enum { K = 3 }) == a) a++; do a += sizeof(enum E { L }); while (a < sizeof(enum E { L = 2 })); switch (sizeof(union S { int x; })) { case 4: a++; } for (int i = 0; i < sizeof(struct S { int y; }); i++) a += sizeof(struct S { int z; }); if (a) if (sizeof(enum { K = 4 })) a = sizeof(enum { K = 5 }); return a; }" },
    { "statement_enumerator", "use of undeclared identifier 'K'", "int f(int a) { if (sizeof(enum { K = 1 }) == 4) a = K; return K; }" },
    { "statement_controlled", "use of undeclared identifier 'K'", "int f(int a) { if (a) a = sizeof(enum { K = 1 }) + K; else a = K; return a; }" },
    { "statement_condition", "use of undeclared identifier 'K'", "int f(int a) { do a++; while (sizeof(enum { K = 1 }) > a + K); return K; }" },
    { "statement_tag", "an object of incomplete type", "int f(int a) { while (sizeof(struct S { int x; }) > a) a++; struct S s; return a; }" },
    { "statement_label_ok", NULL, "int f(int a) { if (a) one: a = sizeof(enum { K = 1 }) + K; else goto two; switch (a) case 3: default: a += sizeof(enum { K = 2 }) + K; two: a = sizeof(enum { K = 3 }) + K; goto one; }" },
    { "again_local_statement", "'K' is declared twice in one scope", "int f(int a) { if (a) a = sizeof(enum { K = 1 }) + sizeof(enum { K = 2 }); return a; }" },
    { "again_local_header", "'K' is declared twice in one scope", "int f(int a) { while (sizeof(enum { K = 1 }) + sizeof(enum { K = 2 }) == a) a++; return a; }" },
    { "again_local_in_parentheses", "'S' is defined twice", "int f(int a) { struct S { int x; }; a = sizeof(struct S { int x; }); return a; }" },
    { "again_local_behind_parentheses", "'S' is defined twice", "int f(int a) { a = sizeof(struct S { int x; }); struct S { int x; } s = { a }; return s.x; }" },
    { "again_local_behind_literal", "'K' is declared twice in one scope", "int f(int a) { enum { K = 1 }; struct S { int x; }; a = (struct S) { 2 }.x + sizeof(enum { K = 2 }); return a; }" },
    { "again_local_behind_block_ok", NULL, "int f(int a) { enum { K = 1 }; if (a) { a = K; } else a = sizeof(enum { K = 2 }); do { a = 0; } while (sizeof(enum { K = 3 }) == a); return a; }" },
    { "again_local_functions_ok", NULL, "int g(int);\nint f(void) { int g(int); { int g(int); } typedef int F(int); F g, h; int h(int); return g(1) + h(2); }" },
    { "again_local_expanded_ok", NULL, "static inline __attribute__((always_inline)) int g(int a) { int b = a; { int a = 2; b += a; } return b; }\nint f(void) { int b = 1, a = 3; return g(a) + b; }" },
    { "again_param_names_ok", NULL, "typedef int T;\nint f(T, T, const T, T const, struct S *, int T, void (*)(int a, int b), int a, int b[sizeof(struct R { int a; })]);" },
    { "again_param_many", "'a' is the name of two parameters", "int f(int a, int b, int c, int d, int e, int g, int h, int i, int j, int k, int l, int m, int n, int o, int p, int q, int a);" },
    { "again_param_types", "'j' is the name of two parameters", "typedef int A, B, C, D, E, F, G, H, I, J;\nint f(A a, B b, C c, D d, E e, F g, G h, H i, I j, J j);" },
    { "again_param_types_ok", NULL, "typedef int A, B, C, D, E, F, G, H, I, J;\nint f(A a, B b, C c, D d, E e, F g, G h, H i, I j, J k);" },
    { "again_param_unused", "'a' is the name of two parameters", "static inline int f(int a, const int a) { return 0; }" },
    { "again_param_pointer", "'a' is the name of two parameters", "int f(int a, void (*a)(int b));" },
    { "again_param_behind", "'a' is the name of two parameters", "int f(int a, int b);\nint f(int a, int a);" },
    { "again_param_behind_types", "'a' is the name of two parameters", "int f(int, int);\nint f(int a, int a);" },
    { "again_param_behind_inline", "'a' is the name of two parameters", "static int f(int, int);\nstatic inline int f(int a, int a) { return 0; }" },
    { "again_param_before", "'a' is the name of two parameters", "int f(int a, int a);\nint f(int a, int b) { return a - b; }" },
    { "again_param_before_a_use", "'a' is the name of two parameters", "int f(int a, int a);\nint g(void) { return f(1, 2); }" },
    { "block_object_beside_o0_ok", NULL, "long s;\nstatic void f(int x) { { extern signed char x; s = x; } }\nvoid g(int y) { { enum { x = 25 }; for (int x = 0; x < 2; x++) { { extern signed char x; } } short y(_Bool a, float b); } }\nint main(void) { f(6); return 0; }" },
    { "again_param_unnamed_ok", NULL, "typedef int T;\nint f(T, T a, const T, T b, int (*c)(T a, T b), char (*d)[sizeof(a)]);\nint f(T b, T a, T, const T, int (*)(T, T), char (*a1)[4]);\nint f(T a, T b, T c, T d, int (*e)(T, T), char (*g)[4]) { return a + b + c + d + e(1, 2) + (int)sizeof *g; }" },
    { "again_param_list", "'a' is the name of two parameters", "int f(a, a) int a; { return 0; }" },
    { "linked_file_first", "'x' is declared again with another type", "int x;\nint f(void) { extern long x; return 0; }" },
    { "linked_file_last", "'x' is declared again with another type", "int f(void) { extern long x; return 0; }\nint x;" },
    { "linked_hidden", "'x' is declared again with another type", "int x;\nint f(long x) { { extern long x; } return 0; }" },
    { "linked_two_functions", "'x' is declared again with another type", "int f(void) { extern int x[2]; return 0; }\nint g(void) { extern int x[3]; return 0; }" },
    { "linked_open_between", "'x' is declared again with another type", "int f(void) { extern int x[2]; return 0; }\nint g(void) { extern int x[]; return 0; }\nint x[3];" },
    { "linked_enclosing", "'x' is declared again with another type", "int f(void) { extern int *x; { extern char *x; } return 0; }" },
    { "linked_static_last", "'x' is static here and was declared without static before", "int f(void) { extern int x; return x; }\nstatic int x;" },
    { "linked_function", "'g' is declared again with another type", "int g(int);\nint f(void) { int g(long); return 0; }" },
    { "linked_function_last", "'g' is declared again with another type", "int f(void) { int g(long); return 0; }\nint g(int a) { return a; }" },
    { "linked_function_result", "'g' is declared again with another type", "int f(void) { int g(void); return 0; }\nvoid h(void) { long g(void); }" },
    { "linked_function_open", "'g' is declared again with another type", "int f(void) { int g(int); return 0; }\nint h(void) { int g(); return 0; }\nint k(void) { int g(int *); return 0; }" },
    { "linked_function_old_style", "'g' is declared again with another type", "int g(a) int a; { return a; }\nint f(void) { int g(double); return 0; }" },
    { "linked_function_unread", "'g' is declared again with another type", "int f(void) { int g(int); return 0; }\nint g(char *);" },
    { "linked_function_and_object", "'g' is declared again as another kind of symbol", "int g;\nint f(void) { int g(void); return 0; }" },
    { "linked_tag", "'x' is declared again with another type", "struct S { int a; };\nextern struct S x;\nint f(void) { struct S { int a; }; extern struct S x; return 0; }" },
    { "linked_count", "'x' is declared again with another type", "int f(void) { extern int x[4]; return 1; }\nint x[3] = { 1, 2, 3 };" },
    { "linked_count_and_element", "'x' is declared again with another type", "int f(void) { extern int x[4]; return 1; }\nlong x[] = { 1, 2, 3 };" },
    { "linked_count_ok", NULL, "int f(void) { extern int x[4], y[4], z[4], w[5]; extern char s[4]; return sizeof x + sizeof s; }\nextern int y[];\nint x[] = { 1, 2, 3 };\nint y[] = { [6] = 1 };\ntypedef int T[];\nT z = { 1 }, w = { 1, 2, 3, 4, 5 };\nchar s[] = \"ab\";\n_Static_assert(sizeof x == 12 && sizeof y == 28 && sizeof z == 4 && sizeof w == 20 && sizeof s == 3, \"\");" },
    { "linked_in_expanded", "'v' is declared again with another type", "static inline __attribute__((always_inline)) int e(int x) { extern int v; return x + v; }\nstatic inline __attribute__((always_inline)) int f(int x) { int g(int); return e(x) + g(x); }\n_Complex double h(_Complex double z, int x) { return z * z + f(x); }\nint k(int x) { return f(x); }\nint g(int);\nlong v;" },
    { "linked_in_expanded_ok", NULL, "static inline __attribute__((always_inline)) int e(int x) { extern int v; return x + v; }\nstatic inline __attribute__((always_inline)) int f(int x) { int g(int); return e(x) + g(x); }\n_Complex double h(_Complex double z, int x) { return z * z + f(x); }\nint k(int x) { return f(x); }\nint g(int);\nint v;" },
    { "linked_apart_ok", NULL, "static int g(void) { return 1; }\nint f(int g) { { int g(); { int g(int (*)[]); } } return g; }\nint h(void) { return g(); }" },
    { "linked_apart_twice", "'g' is declared again with another type", "static int g(void) { return 1; }\nint f(int g) { { int g(int); } { int g(long); } return g; }\nint h(void) { return g(); }" },
    { "linked_empty_list_ok", NULL, "int f(int v) { { int a(); } return v; }\nint a() { return 1; }\nint a(int);\nint b() { return 1; }\nint g(void) { int b(); for (int b = 0; b < 1; b++) { int b(const int); } return 1; }\nint b(int);\nstatic inline int h(void) { int c(); return 1; }\nint c() { return 1; }\nint c(int);\nint i(void) { return h(); }\nint d() { return 1; }\nint j(void) { { { int d(); } } { int d(int); } return 1; }\nint e() { return 1; }\nstatic inline int k(void) { int e(); return 1; }\nint e(int);" },
    { "linked_ok", NULL, "int x[];\nstatic int y;\ntypedef int z;\nint g(), h(int (*)[]);\nint f(int y) { extern int x[3]; { extern int y; y = 1; } { extern long z; z = 2; } int g(int), g(), h(int (*)[4]); { int x = g(1); y += x; } return y + (int)sizeof x; }\nint k(void) { extern int x[]; int g(), h(int (*)[4]); return x[0] + g(2); }\nint x[3];\nint g(int a) { return a; }" },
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
// 10. batch: a unit's object is the same from any batch as compiled alone (#5992)
// ---------------------------------------------------------------------------
// In a batch a header's text is read once. Later units take its declarations and macros on demand (compiler/demand.c).
// BUSTER_WF_CC is the production driver, or the msan gate's build, and EXTRA buster-wf (that build again).

#define BUSTER_WF_FX_BATCH_MAX 72u

typedef struct WfFxBatch WfFxBatch;
struct WfFxBatch
{
    // The group's directory: in src/samples/compiler/batch, or in the temporary directory for the units written at run time.
    // `root` is src/samples/compiler/batch itself, whose headers are in inc/; every other group's are beside its units.
    const char* name;
    bool root;
    bool written;
    // Declarations of the group's headers must have waited for a unit that names them.
    bool waits;
    // At least so many segments of its headers are recorded.
    uint32_t segments;
    // -MD: the depfiles of the batch must be the same as alone too.
    bool depfiles;
    // A text that every object of the batch must hold.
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
        wf_fx_fail(fx, "batch %s: %s alone has\n  %s\nand clang\n  %s", group, unit, ours, theirs);
    }
}

// Compares NAME.c's file of the suffix alone and from the batch.
static void wf_fx_same_output(WfFx* fx, const char* group, const char* unit, char suffix)
{
    char alone[BUSTER_WF_FX_PATH], batch[BUSTER_WF_FX_PATH];
    const char* const slash = strrchr(unit, '/');
    const char* const name = slash != NULL ? slash + 1 : unit;
    const int stem = (int)strlen(name) - 1;
    wf_fx_out(fx, alone, "%s/alone/%.*s%c", group, stem, name, suffix);
    wf_fx_out(fx, batch, "%s/batch/%.*s%c", group, stem, name, suffix);
    if (!wf_files_equal(alone, batch))
    {
        wf_fx_fail(fx, "batch %s: %s's .%c differs from alone", group, unit, suffix);
    }
}

// Whether a declaration waited in the batch whose --demand-stats line is in the log.
static bool wf_fx_waited(const WfFx* fx)
{
    return wf_file_has(fx->log, " waited=") && !wf_file_has(fx->log, " waited=0 ");
}

// How many segments of headers were recorded in that batch.
static uint32_t wf_fx_segments(const WfFx* fx)
{
    static const char name[] = " segments=";
    char text[64];
    wf_fx_string_at(fx->log, name, text, sizeof(text));
    return text[0] != '\0' ? (uint32_t)strtoul(text + sizeof(name) - 1u, NULL, 10) : 0u;
}

// The group's units alone and as one batch give the same objects. Then buster-wf compiles them in one process with their headers in full
// and on demand, in this order, backwards and shuffled (--check-batch), again with one object a unit.
static void wf_fx_batch(WfFx* fx, const WfFxBatch* group)
{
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
        snprintf(dir, sizeof(dir), "%s/src/samples/compiler/batch%s%s", fx->repo, group->root ? "" : "/", group->root ? "" : group->name);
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
    if (ok)
    {
        argv[fixed] = "--demand-stats";
        for (uint32_t u = 0u; u < group->unit_count; u += 1u)
        {
            argv[fixed + 1u + u] = src[u];
        }
        argv[fixed + 1u + group->unit_count] = NULL;
        snprintf(what, sizeof(what), "batch %s", group->name);
        wf_fx_out(fx, work, "%s/batch", group->name);
        if (wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making a batch's directory") &&
            wf_fx_need(fx, wf_run_proc((char* const*)argv, work, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), what))
        {
            if ((group->waits && !wf_fx_waited(fx)) || wf_fx_segments(fx) < group->segments)
            {
                wf_fx_fail(fx, "%s: no declaration waited, or fewer than %u segments are recorded:", what, group->segments);
                wf_fx_print_file(fx->log);
            }
            for (uint32_t u = 0u; u < group->unit_count; u += 1u)
            {
                wf_fx_same_output(fx, group->name, group->units[u], 'o');
                if (group->depfiles)
                {
                    wf_fx_same_output(fx, group->name, group->units[u], 'd');
                }
                if (group->object_text != NULL)
                {
                    char object[BUSTER_WF_FX_PATH];
                    wf_fx_out(fx, object, "%s/batch/%.*so", group->name, (int)strlen(group->units[u]) - 1, group->units[u]);
                    if (!wf_fx_holds(object, group->object_text))
                    {
                        wf_fx_fail(fx, "%s: %s's object lost \"%s\"", what, group->units[u], group->object_text);
                    }
                }
            }
            snprintf(what, sizeof(what), "batch %s in every order", group->name);
            argv[0] = fx->extra;
            argv[1] = "--check-batch";
            argv[fixed] = "-c";
            wf_fx_need(fx, wf_run_proc((char* const*)argv, work, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), what);
        }
    }
    if (!fx->quiet)
    {
        printf("batch %s: %u failures over %u units\n", group->name, fx->bad - before, group->unit_count);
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
    // Headers with records and signatures, an asm rename, `#pragma pack`, `__COUNTER__`, `__LINE__`, assertions and definitions, in
    // groups of units and with one unit apart in the middle.
    {
        .name = "groups",
        .root = true,
        .waits = true,
        .unit_count = 33u,
        .units = {
            "a_1.c", "a_2.c", "a_3.c", "a_4.c", "big_1.c", "b_1.c", "b_22.c", "b_333.c", "l_1.c", "l_2.c", "m_mid.c",
            "l_3.c", "s_1.c", "s_2.c", "s_3.c", "t_1.c", "t_2.c", "t_3.c", "r_1.c", "r_2.c", "r_3.c", "f_1.c",
            "f_22.c", "f_333.c", "e_1.c", "e_2.c", "e_3.c", "c_1.c", "c_2.c", "c_3.c", "d_1.c", "d_2.c", "d_3.c",
        },
    },
    // Include blocks that begin alike, and a header that another directory has too.
    {
        .name = "prefixes",
        .root = true,
        .waits = true,
        .unit_count = 4u,
        .units = { "prefix.c", "suffix.c", "longest.c", "local/shadow.c" },
    },
    // Warm multi-TU batch macro-marking isolation (#5233 Part C): CLI -D across T1S/T1M/T1L/>56B, unit-local
    // #define/#undef, keyword-as-macro (kw_mac), __LINE__ dyn-line macros, and header replay.
    {
        .name = "mac",
        .flags = {
            "-DC1S=11",
            "-DCLI_MED_MACRO_16=22",
            "-DCLI_LONG_MACRO_OVER_TWENTY_FOUR_BYTES=33",
            "-DCLI_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST=44",
        },
        .unit_count = 4u,
        .units = { "m1.c", "m2.c", "m3.c", "m4.c" },
    },
    // A word that isn't a macro and has a kind of its own keeps it for the next unit where one before defined it as a macro.
    {
        .name = "words",
        .unit_count = 4u,
        .units = { "w1.c", "w2.c", "w3.c", "w4.c" },
    },
    // A header macro's long-double literal keeps its source spelling in a batch (#5448, #5611): stringizing an ordinary header
    // macro written as 1.2500L must keep 1.2500L, not reformat the value.
    {
        .name = "ldstr",
        .object_text = "1.2500L",
        .unit_count = 4u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c" },
    },
    // Strings to which a header's macro gives a prefix: the recording's copy of their text has it too.
    {
        .name = "wide",
        .object_text = "L\"abc\"",
        .unit_count = 4u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c" },
    },
    // `#` and `##` in a batch spell a header's constants as alone (#6326), by two headers in turn. The units' own texts differ in
    // length, so one that lands on text that a kept plan names shows.
    {
        .name = "spell",
        .waits = true,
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
        .waits = true,
        .unit_count = 6u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c", "u5.c", "u6.c" },
    },
    // Headers in several segments (#5272, #5273): more than 32 macros in a row and in several runs, macros with parameters, and names that
    // must not be macros, in one word of identifiers and in several. The first segment holds or doesn't, and so do later ones. And -MD.
    // The header's functions use objects that each unit defines itself, so no declaration waits.
    {
        .name = "hdr",
        .depfiles = true,
        .unit_count = 9u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c", "u5.c", "u6.c", "u7.c", "u8.c", "u9.c" },
    },
    // What a unit changes of its header is as before in the next one (#5216): struct completions, signatures, prototypes, symbols,
    // emitted inline functions, arrays, and macros that it undefines and defines again.
    {
        .name = "stk",
        .waits = true,
        .unit_count = 6u,
        .units = { "s1.c", "s2.c", "s3.c", "s4.c", "s5.c", "s6.c" },
    },
    // Types with qualifiers behind more than three pointers (#6008): two headers in turn give the same names different ones,
    // and each unit adds its own, so the numbers that a remembered phrase keeps must still be theirs.
    {
        .name = "quals",
        .waits = true,
        .object_text = "quals right",
        .unit_count = 6u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c", "u5.c", "u6.c" },
    },
    // Types that have rows (#6202), as above: two headers in turn give the same names and row numbers other meanings, and
    // each unit completes the headers' last enum in its own way or not at all (#6225), the last four behind one header, so
    // that the enum has to lose its body between them. The names' visibility and `weak` stand in a
    // table beside the rows. The headers declare `[0]` and `[]` in opposite orders, and some units complete the header's `[]`,
    // which has to be open again in the next one, and in the header's own functions.
    // Unions and transparent unions change places between the headers, too, since their flags stand beside those of such enums.
    {
        .name = "rows",
        .waits = true,
        .object_text = "rows right",
        .unit_count = 10u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c", "u5.c", "u6.c", "u7.c", "u8.c", "u9.c", "u10.c" },
    },
    // What objects ask for with `aligned` (#6063) stands beside their visibility: a unit that raises the headers' leaves them as they were.
    {
        .name = "aligns",
        .waits = true,
        .object_text = "aligns right",
        .unit_count = 4u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c" },
    },
    // Code that can't run (#6319): a symbol that it alone names is taken back.
    {
        .name = "dead",
        .waits = true,
        .unit_count = 6u,
        .units = { "d1.c", "d2.c", "d3.c", "d4.c", "d5.c", "d6.c" },
    },
    // An #include right behind a comment, whose header has only directives up to types.h, which each unit takes by its conditions: the
    // lexer comes back from the directive to an empty text, which says nothing of the comment.
    {
        .name = "behind",
        .unit_count = 3u,
        .units = { "b_1.c", "b_2.c", "b_3.c" },
    },
    // Batch header replay and compiled `BUSTER_WF_BC_VA_COMMA` template caching across units (#6980):
    // u1 warms the template, u2 replays and exercises macro-argument rollback, u3/u4 change dependency macros
    // and re-include an unguarded header.
    {
        .name = "va_comma",
        .waits = true,
        .unit_count = 4u,
        .units = { "u1.c", "u2.c", "u3.c", "u4.c" },
    },
};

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
// header in common and ask for its types again, for which there is no room a second time: they have to be found.
static void wf_fx_batch_neighbours(WfFx* fx)
{
    static const WfFxBatch groups[] = {
        {
            .name = "neighbours",
            .written = true,
            .unit_count = 3u,
            .units = { "k1.c", "k2.c", "k3.c" },
        },
        {
            .name = "siblings",
            .written = true,
            .waits = true,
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

// An enum that a header only declares has no body in the next unit again (#6225), whose refusal must say so. b3.c completes it.
static void wf_fx_batch_bodies(WfFx* fx)
{
    static const WfFxBatch group = {
        .name = "bodies",
        .waits = true,
        .unit_count = 7u,
        .units = { "b1.c", "b2.c", "b6.c", "b7.c", "b3.c", "b4.c", "b5.c" },
    };
    wf_fx_batch(fx, &group);
    char dir[BUSTER_WF_FX_PATH], unit[4][BUSTER_WF_FX_PATH];
    static const char* const names[4] = { "b1.c", "b2.c", "b3.c", "refused.c" };
    wf_fx_out(fx, dir, "bodies/batch");
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        snprintf(unit[i], sizeof(unit[i]), "%s/src/samples/compiler/batch/bodies/%s", fx->repo, names[i]);
    }
    // The MSan gate passes buster-wf in both slots. Only the production driver reports the source line.
    const char* const expected = strcmp(fx->cc, fx->extra) == 0 ? "refused.c): sizeof or _Alignof of an incomplete" :
                                                               "refused.c:2: error: sizeof or _Alignof of an incomplete";
    if (BUSTER_WF_FX_RUN(dir, fx->log, fx->cc, "-c", "-w", unit[0], unit[1], unit[2], unit[3]) != 1 || !wf_file_has(fx->log, expected))
    {
        wf_fx_fail(fx, "batch bodies: refused.c isn't refused behind b3.c, which completes the enum");
        wf_fx_print_file(fx->log);
    }
}

// What a batch's units log about their names doesn't add up: 72 units with 2,000 weak and hidden names each, of which 66 fill
// the log that all of them would share.
static void wf_fx_batch_links(WfFx* fx)
{
    static char names[BUSTER_WF_FX_BATCH_MAX][8];
    static char text[1u << 16];
    WfFxBatch group = {
        .name = "links",
        .written = true,
        .waits = true,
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
static void wf_fx_batch_used(WfFx* fx)
{
    static const WfFxBatch group = {
        .name = "used",
        .written = true,
        .waits = true,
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
                wf_fx_fail(fx, "batch used: %s has %u functions of the header and %u of its own", object, header, own);
            }
        }
    }
}

// A header's macro has a stray byte in its body, which another macro drops (#5450 review). The first unit uses it so. A later one
// defines the other macro otherwise and expands the body into active code: both alone and in a batch, whatever is kept of the
// first unit's reading of the body, that is an error.
static void wf_fx_batch_stray(WfFx* fx)
{
    static const WfFxBatch valid = {
        .name = "stray",
        .unit_count = 2u,
        .units = { "stray_1.c", "stray_1b.c" },
    };
    char dir[BUSTER_WF_FX_PATH], include[BUSTER_WF_FX_PATH + 2], first[2][BUSTER_WF_FX_PATH], later[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH], work[BUSTER_WF_FX_PATH];
    wf_fx_batch(fx, &valid);
    wf_fx_in(fx, dir, "batch/stray");
    snprintf(include, sizeof(include), "-I%s", dir);
    wf_fx_in(fx, first[0], "batch/stray/stray_1.c");
    wf_fx_in(fx, first[1], "batch/stray/stray_1b.c");
    wf_fx_in(fx, later, "batch/stray/stray_2.c");
    wf_fx_out(fx, work, "stray/refused");
    wf_fx_out(fx, object, "stray/refused/stray_2.o");
    wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making stray/refused");
    for (uint32_t before = 0u; before < 3u; before += 1u)
    {
        const int rc = BUSTER_WF_FX_RUN(work, fx->log, fx->cc, "-c", "-w", include, before > 1u ? first[1] : "-w", before > 0u ? first[0] : "-w", later);
        if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, "stray '@' in program") || wf_path_exists(object))
        {
            wf_fx_fail(fx, "batch stray: the unit behind %u valid ones is not refused with the stray diagnostic and no object (exit %d):", before, rc);
            wf_fx_print_file(fx->log);
        }
    }
}

// The units of a batch that all include one of these headers, and what each asks of it. The first unit of the batch reads them all; the
// second kind of text replaces the unit's own #include of its header.
static void wf_fx_batch_waiting(WfFx* fx)
{
    static const struct
    {
        const char* header;
        const char* unit;
    } rows[] = {
        // Names behind a macro, an enum constant in an array's size, a tag that is declared before its members, two types to compose.
        { "int wa_target(int);\n#define WA_CALL(x) wa_target(x)\n", "int wa(void) { return WA_CALL(1); }\n" },
        { "enum { WB_A = 3, WB_B = WB_A + 4 };\nstruct wb { int a[WB_B]; };\n", "int wb(void) { return sizeof(struct wb); }\n" },
        { "struct wc;\nint wc_use(struct wc*);\nstruct wc { int x; };\n", "int wc(struct wc* p) { return wc_use(p) + p->x; }\n" },
        { "extern int wd[];\nextern int wd[7];\n", "int wd_size(void) { return sizeof(wd); }\n" },
        // Definitions, which a unit has without naming them.
        { "extern int we(void);\ninline int we(void) { return 3; }\nstatic const int we_c = 4;\nint we_t;\n", "int we_own;\n" },
        // Macros that the unit only tests, that it changes, and that have a function's name.
        { "#define WF_M 5\n#define WF_F(x) (x + WF_M)\nint wf_f(int);\n#define wf_f(x) (wf_f)(x + 1)\n",
          "#ifdef WF_M\nint wf_have = 1;\n#else\nint wf_have = 2;\n#endif\n#if WF_F(1) > 5\n#undef WF_M\n#define WF_M 9\n#endif\nint wf(void) { return WF_M + wf_f(2); }\n" },
        { "#ifndef WG_H\n#define WG_H\n#define WG_ONLY\n#endif\n", "#ifndef WG_ONLY\n#error the macro is lost\n#endif\nint wg;\n" },
        // Names that no token of the unit has: a library function's, and those in an alias's string and behind `##`.
        { "void* memcpy(void*, const void*, unsigned long) __asm__(\"wh_copy\");\ntypedef struct wh { char b[200]; } wh;\n",
          "void wh_f(wh* a, wh* b) { __builtin_memcpy(a, b, sizeof *a); *b = *a; }\n" },
        { "static inline int wi_inline(int a) { return a + 1; }\nvoid wi_done(int*);\n",
          "int wi(int) __attribute__((alias(\"wi_inline\")));\nint wi_2(void) { __attribute__((cleanup(wi_done))) int x = 3; return x; }\n" },
        { "int wj_a(void);\nint wj_b(void);\n#define WJ_GET(n) wj_ ## n\n#define WJ_STR(n) #n\n", "int wj(void) { return WJ_GET(a)() + sizeof(WJ_STR(wj_b)); }\n" },
        // What a declaration can't wait with: a symbol's attributes, a pragma, an assertion, an old-style definition.
        { "extern int wk_hidden __attribute__((visibility(\"hidden\")));\nextern int wk_weak __attribute__((weak));\nextern int wk_other;\n", "int* wk(void) { return &wk_hidden; }\n" },
        { "#pragma pack(push, 1)\nstruct wl { char c; int i; };\n#pragma pack(pop)\nstruct wl_plain { char c; int i; };\n_Static_assert(sizeof(struct wl) == 5, \"packed\");\n",
          "int wl(void) { return sizeof(struct wl) * 100 + sizeof(struct wl_plain); }\n" },
        { "int wm_old();\nint wm_kr(a, b) int a; char* b; { return a + *b; }\n", "int wm(void) { return wm_old(1, 2); }\n" },
        { "extern void wn_f(void) __asm__(\"wn_real\");\nextern int wn_v __asm__(\"wn_var\");\nstatic inline int wn_asm(int a) { asm(\"\" : \"+r\"(a)); return a; }\n",
          "int wn(void) { wn_f(); return wn_asm(wn_v); }\n" },
        // Types: `_Atomic`, `typeof`, members without a name, arrays of structs, an enum's type and constants.
        { "extern long wo_v;\nextern __typeof__(wo_v) wo_w;\ntypedef int wo_i;\ntypedef _Atomic(wo_i) wo_a;\ntypedef struct wo { _Atomic int n; int* _Atomic p; _Atomic(long) q; } wo;\n",
          "int wo_f(wo* s) { __typeof__(wo_w) x = 1; return _Generic(x, long: 2, default: 3) + s->n + sizeof(wo_a); }\n" },
        { "typedef int wp_t;\ntypedef wp_t (*wp_f)(wp_t);\nstruct wp { wp_f f; struct { wp_t in; }; union { int u; } un; };\n", "int wp(struct wp* p) { return p->f(p->in) + p->un.u; }\n" },
        { "struct wq_a { int x; };\nstruct wq_b { struct wq_a a[3]; };\nextern struct wq_b wq_o[2];\nextern struct wq_a wq_p[4];\n", "int wq(void) { return sizeof(wq_o) + sizeof wq_p; }\n" },
        { "enum wr { WR_A, WR_B };\nint wr_f(enum wr);\nextern enum wr wr_v;\n", "int wr(void) { return wr_f(WR_B); }\n" },
        { "typedef unsigned char ws_t;\n", "typedef unsigned char ws_t;\nws_t ws = 200;\nint ws_f(void) { return sizeof(ws_t); }\n" },
        // Functions of the header: with an object of their own, one that expands in place, and lines and counts.
        { "static int wt_counter;\nstatic inline int wt_next(void) { static int n; wt_counter += 1; return ++n + wt_counter; }\n", "int wt(void) { return wt_next(); }\n" },
        { "void wu_fail(void) __attribute__((noreturn, cold));\nextern inline __attribute__((gnu_inline, always_inline)) int wu_abs(int a) { if (a == 99) wu_fail(); return a < 0 ? -a : a; }\n",
          "int wu(int a) { return wu_abs(a); }\n" },
        { "int wv_line(int);\n#define WV_HERE wv_line(__LINE__)\n#define WV_COUNT __COUNTER__\n", "int wv(void) { return WV_HERE + WV_COUNT * 10 + WV_COUNT; }\n" },
        // The header again under another macro, and inside a struct and a function.
        { "#ifdef WX_BIG\ntypedef long wx_t;\n#else\ntypedef char wx_t;\n#endif\nextern wx_t wx_v;\n", "#define WX_BIG\n#include \"w22.h\"\nint wx(void) { return sizeof(wx_v); }\n" },
        { "int wy_a;\nint wy_b;\n", "#define WY\nstruct wy {\n#include \"w23.h\"\n};\nint wy(struct wy* p)\n{\n#include \"w23.h\"\n    wy_a = p->wy_a;\n    wy_b = p->wy_b;\n    return wy_a + wy_b;\n}\n" },
        // Values of the text itself: lines, the header's path, the compiler's version, and a pragma that a macro makes.
        { "extern void w0_fail(const char*, const char*, int);\n#define W0_ASSERT(x) ((x) ? (void)0 : w0_fail(#x, __FILE__, __LINE__))\n"
          "static inline int w0_get(int* p) { W0_ASSERT(p); return *p; }\nstatic const char w0_version[] = __VERSION__;\n",
          "int w0(int* p) { W0_ASSERT(p != 0); return w0_get(p) + w0_version[0]; }\n" },
        { "extern void w1_fail(const char*, int);\n#define W1_DO(x) _Pragma(x)\nW1_DO(\"pack(push, 1)\")\nstruct w1 { char c; int i; };\nW1_DO(\"pack(pop)\")\n"
          "static inline int w1_get(int* p) { if (!p) w1_fail(__FILE__, __LINE__); return *p; }\n",
          "int w1(int* p) { return w1_get(p) + sizeof(struct w1); }\n" },
        // Objects that a kept `#pragma` is open for.
        { "#pragma GCC visibility push(hidden)\nextern int wz_v;\nint wz_f(void);\n#pragma GCC visibility pop\nint wz_g(void);\n", "int wz(void) { return wz_v + wz_f() + wz_g(); }\n" },
        // Strings of wider characters behind others: what the unit before left in the bytes between them isn't this one's.
        { "int w5_p(const char*, ...);\n", "int w5(void) { return w5_p(\"%d\", 5); }\n" },
        { "extern const int w4_v;\n", "const unsigned short* w4_a(void) { return u\"ab\"; }\nconst int* w4_b(void) { return L\"c\"; }\nconst unsigned short* w4_c = u\"de\";\n"
                                     "const int* w4_d = L\"f\";\nconst unsigned short* w4_e = u\"gh\";\nconst unsigned* w4_f = U\"i\" + 1;\n" },
        // A unit that has nothing but the header's definitions, and one whose header has none.
        { "int w2_table[3] = { 1, 2, 3 };\nint w2_get(int i) { return w2_table[i]; }\ntypedef int w2_t;\n", "" },
        { "typedef int w3_t;\nextern w3_t w3_v;\n", "" },
    };
    static char all[4096], names[BUSTER_WF_FX_COUNT(rows) + 1u][16];
    WfFxBatch group = {
        .name = "waiting",
        .written = true,
        .waits = true,
        .depfiles = true,
        .unit_count = 2u * BUSTER_WF_FX_COUNT(rows) + 1u,
    };
    _Static_assert(2u * BUSTER_WF_FX_COUNT(rows) + 1u <= BUSTER_WF_FX_BATCH_MAX, "the rows fit a group twice");
    char path[BUSTER_WF_FX_PATH], text[1024];
    wf_fx_out(fx, path, "waiting");
    bool ok = wf_mkdir_p(path);
    size_t at = 0u;
    for (uint32_t r = 0u; r < BUSTER_WF_FX_COUNT(rows) && ok; r += 1u)
    {
        wf_fx_out(fx, path, "waiting/w%02u.h", r);
        ok = wf_write_text(path, rows[r].header);
        at += (size_t)snprintf(all + at, sizeof(all) - at, "#include \"w%02u.h\"\n", r);
        if (strstr(rows[r].unit, "#include") != NULL)
        {
            snprintf(text, sizeof(text), "%s", rows[r].unit);
        }
        else
        {
            snprintf(text, sizeof(text), "#include \"w%02u.h\"\n%s", r, rows[r].unit);
        }
        snprintf(names[r], sizeof(names[r]), "w%02u.c", r);
        wf_fx_out(fx, path, "waiting/%s", names[r]);
        ok = ok && wf_write_text(path, text);
        group.units[1u + r] = names[r];
        group.units[1u + BUSTER_WF_FX_COUNT(rows) + r] = names[r];
    }
    snprintf(names[BUSTER_WF_FX_COUNT(rows)], sizeof(names[0]), "all.c");
    group.units[0] = names[BUSTER_WF_FX_COUNT(rows)];
    wf_fx_out(fx, path, "waiting/all.c");
    if (wf_fx_need(fx, ok && wf_write_text(path, all) ? 0 : 1, "writing waiting/"))
    {
        wf_fx_batch(fx, &group);
    }
}

// Forty headers, each of which includes the next one: all are recorded, however deep they are.
#define BUSTER_WF_FX_NESTED 40u

static void wf_fx_batch_nested(WfFx* fx)
{
    WfFxBatch group = {
        .name = "nested",
        .written = true,
        .waits = true,
        .segments = BUSTER_WF_FX_NESTED,
        .depfiles = true,
        .unit_count = 4u,
        .units = { "n0.c", "n1.c", "n2.c", "n3.c" },
    };
    char path[BUSTER_WF_FX_PATH], text[512], next[32];
    wf_fx_out(fx, path, "nested");
    bool ok = wf_mkdir_p(path);
    for (uint32_t h = 0u; h < BUSTER_WF_FX_NESTED && ok; h += 1u)
    {
        snprintf(next, sizeof(next), "#include \"n%u.h\"\n", h + 1u);
        snprintf(text, sizeof(text), "#ifndef N%u\n#define N%u %u\n%stypedef struct n%u { char c[N%u + 1]; } n%u;\nstatic inline int n%u_f(n%u* p) { return p->c[0] + N%u; }\n#endif\n",
                 h, h, h, h + 1u < BUSTER_WF_FX_NESTED ? next : "", h, h, h, h, h, h);
        wf_fx_out(fx, path, "nested/n%u.h", h);
        ok = wf_write_text(path, text);
    }
    for (uint32_t u = 0u; u < group.unit_count && ok; u += 1u)
    {
        const uint32_t h = 3u + 11u * u;
        snprintf(text, sizeof(text), "#include \"n0.h\"\nint use%u(n%u* p) { return n%u_f(p) + sizeof(*p); }\n", u, h, h);
        wf_fx_out(fx, path, "nested/%s", group.units[u]);
        ok = wf_write_text(path, text);
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing nested/"))
    {
        wf_fx_batch(fx, &group);
    }
}

// A unit whose own tokens fill a tile, so that what it names of its header has no room there: it is compiled again with the
// header in full, and the unit behind it, which names something else, is none the worse.
static void wf_fx_batch_full(WfFx* fx)
{
    static const char* const files[][2] = {
        { "f.h", "typedef unsigned f_t;\nstruct f { f_t n; };\nint f_use(struct f*);\ntypedef int f_other;\nextern f_other f_v;\n" },
        { "g.h", "extern int g_v;\n" },
        { "small.c", "#include \"f.h\"\n#include \"g.h\"\nint small(void) { return g_v; }\n" },
        { "full.c", "#include \"f.h\"\n#define A extern f_t a;\n#define B A A A A A A A A A A A A A A A A\n#define C B B B B B B B B B B B B B B B B\n#define D C C C C C C C C C C C C C C C C\n"
                    "D D D D D D D D D D D D D D D D D\nint full(struct f* p) { return f_use(p) + a; }\n" },
    };
    const WfFxBatch group = {
        .name = "full",
        .written = true,
        .waits = true,
        .depfiles = true,
        .unit_count = 4u,
        .units = { "small.c", "small.c", "full.c", "small.c" },
    };
    char path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "full");
    bool ok = wf_mkdir_p(path);
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(files) && ok; i += 1u)
    {
        wf_fx_out(fx, path, "full/%s", files[i][0]);
        ok = wf_write_text(path, files[i][1]);
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing full/"))
    {
        wf_fx_batch(fx, &group);
    }
}

// Units that must be refused behind others that read their header, with the words that they are refused with alone.
static void wf_fx_batch_refused(WfFx* fx)
{
    static const struct
    {
        const char* header;
        const char* valid;
        const char* refused;
    } rows[] = {
        { "extern xd_t xd_v;\n", "typedef int xd_t;\n#include \"x.h\"\n", "#include \"x.h\"\nint xd;\n" },
        { "int xe_f(void);\n", "#include \"x.h\"\n", "#include \"x.h\"\nint xe(void) { return xe_f(1); }\n" },
        { "struct xf;\nextern struct xf* xf_v;\n", "#include \"x.h\"\nstruct xf { int a; };\n", "#include \"x.h\"\nint xf(void) { return xf_v->a; }\n" },
        { "#define XG 1\n#if XG_LATE\n#error late\n#endif\n", "#include \"x.h\"\n", "#define XG_LATE 1\n#include \"x.h\"\n" },
        { "_Static_assert(sizeof(xh_t) == 4, \"xh\");\nint xh_f(void);\n", "typedef int xh_t;\n#include \"x.h\"\n", "typedef long xh_t;\n#include \"x.h\"\n" },
        { "int xi_f(void);\n", "#include \"x.h\"\n", "#include \"x.h\"\nint xi(void) { return xi_g(); }\n" },
    };
    char dir[BUSTER_WF_FX_PATH], path[BUSTER_WF_FX_PATH], alone[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, dir, "refused");
    wf_fx_out(fx, alone, "refused/alone.log");
    wf_fx_out(fx, object, "refused/refused.o");
    bool ok = wf_mkdir_p(dir);
    for (uint32_t r = 0u; r < BUSTER_WF_FX_COUNT(rows) && ok; r += 1u)
    {
        wf_fx_out(fx, path, "refused/x.h");
        ok = wf_write_text(path, rows[r].header);
        for (uint32_t u = 0u; u < 3u && ok; u += 1u)
        {
            wf_fx_out(fx, path, "refused/valid%u.c", u);
            ok = wf_write_text(path, rows[r].valid);
        }
        wf_fx_out(fx, path, "refused/refused.c");
        ok = ok && wf_write_text(path, rows[r].refused);
        const int rc_alone = BUSTER_WF_FX_RUN(dir, alone, fx->cc, "-c", "-w", "refused.c");
        const int rc = BUSTER_WF_FX_RUN(dir, fx->log, fx->cc, "-c", "-w", "valid0.c", "valid1.c", "valid2.c", "refused.c");
        if (ok && (!wf_fx_exited_refusing(rc_alone) || !wf_fx_exited_refusing(rc) || !wf_file_has(alone, "refused.c") || !wf_files_equal(alone, fx->log) || wf_path_exists(object)))
        {
            wf_fx_fail(fx, "batch refused: row %u is refused alone (exit %d) and in a batch (exit %d) with other words, or has an object:", r, rc_alone, rc);
            wf_fx_print_file(alone);
            wf_fx_print_file(fx->log);
        }
    }
    wf_fx_need(fx, ok ? 0 : 1, "writing refused/");
}

// Declarations that are right in the unit that reads them first and wrong in a later one, which doesn't name them: what they use is missing there,
// or means something else. The last unit has the words, or the object, that it has alone. Those that aren't refused yet stand here for the day when
// they are.
static void wf_fx_batch_contexts(WfFx* fx)
{
    static const struct
    {
        const char* headers[3]; // a.h, b.h and c.h
        const char* first;      // two units
        const char* other;      // two more, if there is any
        const char* last;
        bool refused;
    } rows[] = {
        { { "extern __typeof__(ctx) a_v;\n", "", "" }, "extern int ctx;\n#include \"a.h\"\n", "", "#include \"a.h\"\n", true },
        { { "extern int a_v[N];\n", "enum { N = 3 };\n", "" }, "#include \"b.h\"\n#include \"a.h\"\n", "", "#include \"a.h\"\n", true },
        { { "extern int a_v[sizeof(ctx)];\n", "extern int ctx;\n", "" }, "#include \"b.h\"\n#include \"a.h\"\n", "", "#include \"a.h\"\n", true },
        { { "extern int a_v[__builtin_offsetof(struct b, y)];\n", "struct b { int x, y; };\n", "" }, "#include \"b.h\"\n#include \"a.h\"\n", "", "#include \"a.h\"\n", true },
        { { "int a_f(int x, T t);\n", "typedef int T;\n", "" }, "#include \"b.h\"\n#include \"a.h\"\n", "", "#include \"a.h\"\n", true },
        { { "typedef struct s T;\n", "struct s { int x; };\n", "extern T c_v[2];\n" }, "#include \"a.h\"\n#include \"b.h\"\n#include \"c.h\"\n", "", "#include \"a.h\"\n#include \"c.h\"\n", true },
        { { "typedef struct s T;\n", "struct s { int x; };\n", "struct c { T t; };\n" }, "#include \"a.h\"\n#include \"b.h\"\n#include \"c.h\"\n", "", "#include \"a.h\"\n#include \"c.h\"\n", false },
        { { "typedef struct s T;\n", "", "extern T c_v[2];\n" }, "#include \"a.h\"\nstruct s { int x; };\n#include \"c.h\"\n", "", "#include \"a.h\"\n#include \"c.h\"\n", true },
        { { "typedef int T;\n", "typedef struct { int x; } T;\n", "extern int c_v[(int)(T)1];\n" }, "#include \"a.h\"\n#include \"c.h\"\n", "#include \"b.h\"\n", "#include \"b.h\"\n#include \"c.h\"\n", true },
        { { "", "", "extern int c_v[(int)(T)1];\n" }, "typedef int T;\n#include \"c.h\"\n", "", "typedef struct { int x; } T;\n#include \"c.h\"\n", true },
        { { "enum { E = 3 };\n", "", "enum { F = E + 1 };\n" }, "#include \"a.h\"\n#include \"c.h\"\n", "", "#include \"c.h\"\n", true },
        { { "enum { E = 8 };\n", "enum { E = 7 };\n", "extern _Alignas(E) int c_v;\n" }, "#include \"a.h\"\n#include \"c.h\"\n", "#include \"b.h\"\n", "#include \"b.h\"\n#include \"c.h\"\n", true },
        { { "enum { E = 3 };\n", "enum { E = 70 };\n", "struct c { int x : E; };\n" }, "#include \"a.h\"\n#include \"c.h\"\n", "#include \"b.h\"\n", "#include \"b.h\"\n#include \"c.h\"\n", false },
        { { "int a_f(T);\n", "typedef int T;\n", "" }, "#include \"b.h\"\n#include \"a.h\"\n", "", "#include \"a.h\"\n#include \"b.h\"\n", true },
        { { "typedef int T;\n", "extern int T;\n", "int c_f(int, T);\n" }, "#include \"a.h\"\n#include \"c.h\"\n", "#include \"b.h\"\n", "#include \"b.h\"\n#include \"c.h\"\n", true },
        { { "int f(void);\n", "long f(void);\n", "" }, "#include \"a.h\"\n", "#include \"b.h\"\n", "#include \"a.h\"\n#include \"b.h\"\n", true },
        { { "struct k { int a; };\n", "struct k { int b; };\n", "" }, "#include \"a.h\"\n", "#include \"b.h\"\n", "#include \"a.h\"\n#include \"b.h\"\n", true },
        { { "struct k;\nint a_f(struct k*);\n", "union k;\nint b_f(union k*);\n", "" }, "#include \"a.h\"\n", "#include \"b.h\"\n", "#include \"a.h\"\n#include \"b.h\"\n", true },
        { { "extern long v;\n", "extern int v;\n", "" }, "#include \"a.h\"\n", "#include \"b.h\"\n", "#include \"a.h\"\n#include \"b.h\"\n", true },
        { { "extern int v[3];\n", "extern int v[4];\n", "" }, "#include \"a.h\"\n", "#include \"b.h\"\n", "#include \"a.h\"\n#include \"b.h\"\n", true },
        { { "extern int v[];\n", "extern int v[4];\n", "" }, "#include \"a.h\"\n", "#include \"b.h\"\n", "#include \"a.h\"\n#include \"b.h\"\n", false },
        { { "extern int v;\n", "enum { v = 1 };\n", "" }, "#include \"a.h\"\n", "#include \"b.h\"\n", "#include \"a.h\"\n#include \"b.h\"\n", true },
        { { "static inline int f(void) { return 1; }\n", "static inline int f(void) { return 2; }\n", "" }, "#include \"a.h\"\n", "#include \"b.h\"\n", "#include \"a.h\"\n#include \"b.h\"\n", true },
        { { "static inline int f(void) { extern int v; return v; }\n", "extern long v;\n", "" }, "#include \"a.h\"\n", "#include \"b.h\"\n", "#include \"a.h\"\n#include \"b.h\"\nint g(void) { return f(); }\n", true },
        { { "static inline int f(void) { extern int v[]; return v[0]; }\n", "extern int v[4];\n", "" }, "#include \"a.h\"\n", "#include \"b.h\"\n", "#include \"a.h\"\n#include \"b.h\"\nint g(void) { return f(); }\n", false },
        { { "static inline __attribute__((always_inline)) int e(int x) { extern int v; return x + v; }\nstatic inline __attribute__((always_inline)) int f(int x) { int g(int); return e(x) + g(x); }\n", "", "" }, "#include \"a.h\"\n_Complex double h(_Complex double z, int x) { return z * z + f(x); }\nint v;\nint g(int);\n", "", "#include \"a.h\"\n_Complex double h(_Complex double z, int x) { return z * z + f(x); }\nlong v;\nint g(int);\n", true },
        { { "static inline __attribute__((always_inline)) int e(int x) { extern int v; return x + v; }\nstatic inline __attribute__((always_inline)) int f(int x) { int g(int); return e(x) + g(x); }\n", "", "" }, "#include \"a.h\"\n_Complex double h(_Complex double z, int x) { return z * z + f(x); }\nint v;\nint g(int);\n", "", "#include \"a.h\"\n_Complex double h(_Complex double z, int x) { return z * z + f(x); }\nint v;\nint g(long);\n", true },
        { { "static inline __attribute__((always_inline)) int e(int x) { extern int v; return x + v; }\nstatic inline __attribute__((always_inline)) int f(int x) { int g(int); return e(x) + g(x); }\n", "", "" }, "#include \"a.h\"\n_Complex double h(_Complex double z, int x) { return z * z + f(x); }\nint v;\n", "#include \"a.h\"\n_Complex double h(_Complex double z, int x) { return z * z + f(x); }\nint g(int);\n", "#include \"a.h\"\n_Complex double h(_Complex double z, int x) { return z * z + f(x); }\nint v;\nint g(int);\n", false },
        { { "int a_f(void);\n", "#include \"a.h\"\nextern __typeof__(ctx) b_v;\n", "" }, "extern int ctx;\n#include \"b.h\"\n", "", "#include \"b.h\"\n", true },
        { { "typedef struct s T;\n", "struct s { int x; };\n", "struct c { T t; };\nextern struct c c_v[2];\n" }, "#include \"a.h\"\n#include \"b.h\"\n#include \"c.h\"\n", "", "#include \"a.h\"\n#include \"c.h\"\n#include \"b.h\"\n", true },
        { { "typedef T0 T1;\n", "typedef struct s T0;\n", "struct s { int x; };\n#include \"d.h\"\n" }, "#include \"b.h\"\n#include \"a.h\"\n#include \"c.h\"\n", "", "#include \"b.h\"\n#include \"a.h\"\n#include \"d.h\"\n", true },
        { { "extern int a_v;\n", "typedef T U;\n", "typedef int T;\n#include \"a.h\"\n" }, "#include \"a.h\"\n", "#include \"c.h\"\n#include \"b.h\"\n", "#include \"b.h\"\n", true },
    };
    char dir[BUSTER_WF_FX_PATH], path[BUSTER_WF_FX_PATH], alone[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH], object_alone[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, dir, "contexts");
    wf_fx_out(fx, alone, "contexts/alone.log");
    wf_fx_out(fx, object, "contexts/last.o");
    wf_fx_out(fx, object_alone, "contexts/alone.o");
    bool ok = wf_mkdir_p(dir);
    wf_fx_out(fx, path, "contexts/d.h");
    ok = ok && wf_write_text(path, "extern T1 d_v[2];\n");
    for (uint32_t r = 0u; r < BUSTER_WF_FX_COUNT(rows) && ok; r += 1u)
    {
        for (uint32_t h = 0u; h < 3u && ok; h += 1u)
        {
            wf_fx_out(fx, path, "contexts/%c.h", (int)('a' + h));
            ok = wf_write_text(path, rows[r].headers[h]);
        }
        for (uint32_t u = 0u; u < 4u && ok; u += 1u)
        {
            wf_fx_out(fx, path, "contexts/unit%u.c", u);
            ok = wf_write_text(path, u < 2u ? rows[r].first : rows[r].other);
        }
        wf_fx_out(fx, path, "contexts/last.c");
        ok = ok && wf_write_text(path, rows[r].last);
        const int rc_alone = BUSTER_WF_FX_RUN(dir, alone, fx->cc, "-c", "-w", "last.c", "-o", "alone.o");
        // A header that a unit read as text is split into declarations by the next unit that comes back to it: another one like it, or the last.
        for (uint32_t others = 2u; others > 0u; others -= 1u)
        {
            const int rc = others == 2u ? BUSTER_WF_FX_RUN(dir, fx->log, fx->cc, "-c", "-w", "unit0.c", "unit1.c", "unit2.c", "unit3.c", "last.c")
                                        : BUSTER_WF_FX_RUN(dir, fx->log, fx->cc, "-c", "-w", "unit0.c", "unit1.c", "unit2.c", "last.c");
            const bool as_alone = rows[r].refused ? wf_fx_exited_refusing(rc_alone) && wf_fx_exited_refusing(rc) && wf_files_equal(alone, fx->log) && !wf_path_exists(object)
                                                  : rc_alone == 0 && rc == 0 && wf_files_equal(object_alone, object);
            if (ok && !as_alone)
            {
                wf_fx_fail(fx, "batch contexts: row %u, which must %s, is another alone (exit %d) than behind %u units (exit %d):", r, rows[r].refused ? "be refused" : "compile", rc_alone,
                           others + 2u, rc);
                wf_fx_print_file(alone);
                wf_fx_print_file(fx->log);
            }
            (void)unlink(object);
        }
        (void)unlink(object_alone);
    }
    wf_fx_need(fx, ok ? 0 : 1, "writing contexts/");
}

// Headers beyond the first size of each of a recording's tables, whose arrays grow: 600 macros that it only tests, 5,000 that it defines, 3,000
// functions, 600 constants of either kind and 300 includes. And one with 66,000 names.
static void wf_fx_batch_huge(WfFx* fx)
{
    static const WfFxBatch group = {
        .name = "huge",
        .written = true,
        .waits = true,
        .unit_count = 5u,
        .units = { "h1.c", "h2.c", "h3.c", "h4.c", "h5.c" },
    };
    static const char* const units[] = {
        "#include \"grown.h\"\nint h1(struct hg_s* p) { return hg_f7(p, HG_M9) + sizeof(hg_t5) + (int)hg_d3(); }\n",
        "#include \"grown.h\"\nint h2(struct hg_s* p) { return hg_f2999(p, HG_M4999) + sizeof(hg_t599) + (int)hg_d599() + hg_x; }\n",
        "#include \"names.h\"\nint h3(void) { return sizeof(ho_1) + sizeof(ho_65999); }\n",
        "#include \"grown.h\"\nint h4(void) { return HG_M4096 + HG_M4097; }\n",
        "#include \"grown.h\"\n#include \"names.h\"\nint h5(struct hg_s* p) { return hg_f2048(p, sizeof(ho_2)) + sizeof(hg_t512); }\n",
    };
    char path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "huge");
    bool ok = wf_mkdir_p(path);
    for (uint32_t u = 0u; u < group.unit_count && ok; u += 1u)
    {
        wf_fx_out(fx, path, "huge/%s", group.units[u]);
        ok = wf_write_text(path, units[u]);
    }
    wf_fx_out(fx, path, "huge/again.h");
    ok = ok && wf_write_text(path, "extern int hg_x;\n");
    wf_fx_out(fx, path, "huge/grown.h");
    FILE* const grown = ok ? fopen(path, "wb") : NULL;
    ok = grown != NULL;
    ok = ok && fputs("struct hg_s;\n", grown) >= 0; // one that a prototype names first is its own (C17 6.2.1p4)
    for (uint32_t i = 0u; i < 5000u && ok; i += 1u)
    {
        fprintf(grown, "#define HG_M%u %u\n", i, i);
        if (i < 600u)
        {
            fprintf(grown, "#ifdef HG_COND%u\n#define HG_ON%u\n#endif\ntypedef char hg_t%u[%uULL];\nstatic inline double hg_d%u(void) { return %u.5; }\n", i, i, i, i + 1u, i, i);
        }
        if (i < 300u)
        {
            fprintf(grown, "#include \"again.h\"\n");
        }
        if (i < 3000u)
        {
            fprintf(grown, "int hg_f%u(struct hg_s* s%u, int a%u);\n", i, i, i);
        }
    }
    ok = grown != NULL && fclose(grown) == 0 && ok;
    wf_fx_out(fx, path, "huge/names.h");
    FILE* const many = ok ? fopen(path, "wb") : NULL;
    ok = many != NULL;
    for (uint32_t i = 0u; i < 66000u && ok; i += 1u)
    {
        fprintf(many, "typedef char ho_%u[%u];\n", i, i % 100u + 1u);
    }
    ok = many != NULL && fclose(many) == 0 && ok;
    if (wf_fx_need(fx, ok ? 0 : 1, "writing huge/"))
    {
        wf_fx_batch(fx, &group);
    }
}

#define BUSTER_WF_FX_LITERALS 150u

// Headers that begin with a string literal, 3 MB of them, so that one is the first behind each hole of the arena that holds the text of the
// headers. The reader of a literal's prefix looks at the bytes in front of it, and there were none there: a valid unit crashed the driver.
static void wf_fx_batch_literals(WfFx* fx)
{
    static const WfFxBatch group = {
        .name = "literals",
        .written = true,
        .unit_count = 2u,
        .units = { "l1.c", "l2.c" },
    };
    static char unit[BUSTER_WF_FX_LITERALS * 128u];
    static char header[20000];
    char path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "literals");
    bool ok = wf_mkdir_p(path);
    size_t at = 0u;
    for (uint32_t i = 0u; i < BUSTER_WF_FX_LITERALS && ok; i += 1u)
    {
        const size_t text = (size_t)snprintf(header, sizeof(header), "\"%03u\"\n/*", i);
        memset(header + text, 'x', sizeof(header) - text - 4u);
        memcpy(header + sizeof(header) - 4u, "*/\n", 4u);
        wf_fx_out(fx, path, "literals/l%u.h", i);
        ok = wf_write_text(path, header);
        at += (size_t)snprintf(unit + at, sizeof(unit) - at, "const char ll_%u[] =\n#include \"l%u.h\"\n;\n_Static_assert(sizeof ll_%u == 4, \"\");\n", i, i, i);
    }
    for (uint32_t u = 0u; u < group.unit_count && ok; u += 1u)
    {
        wf_fx_out(fx, path, "literals/%s", group.units[u]);
        ok = wf_write_text(path, unit);
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing literals/"))
    {
        wf_fx_batch(fx, &group);
    }
}

#define BUSTER_WF_FX_LARGE 260u

// Runs the production driver on the units of SRC in the group's directory DIR; with -MD unless option OTHER replaces it.
static bool wf_fx_large_run(WfFx* fx, const char* dir, const char* include, const char* other, char src[BUSTER_WF_FX_LARGE][BUSTER_WF_FX_PATH])
{
    const char* argv[BUSTER_WF_FX_LARGE + 8u] = { fx->cc, "-c", "-w", include, "-MD", other };
    char work[BUSTER_WF_FX_PATH];
    uint32_t n = other != NULL ? 6u : 5u;
    for (uint32_t i = 0u; i < BUSTER_WF_FX_LARGE; i += 1u)
    {
        argv[n++] = src[i];
    }
    wf_fx_out(fx, work, "large/%s", dir);
    return wf_fx_need(fx, wf_mkdir_p(work) ? 0 : 1, "making a directory of large/") &&
           wf_fx_need(fx, wf_run_proc((char* const*)argv, work, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), dir);
}

// 260 units, for which a batch's tables start larger, from two directories whose headers have one name and different contents (#6333). The
// objects and depfiles are the same with headers on demand, in full and alone, and those of a manifest with as many jobs. The units compile
// in the order that they are given in: of two objects with one name the later unit's stays, and a unit that isn't there ends the batch.
static void wf_fx_batch_large(WfFx* fx)
{
    static char src[BUSTER_WF_FX_LARGE][BUSTER_WF_FX_PATH];
    static char jobs[BUSTER_WF_FX_LARGE * (BUSTER_WF_FX_PATH + 128u)];
    static const char* const dirs[] = { "large/inc", "large/sub_a", "large/sub_b" };
    static const char* const headers[][2] = {
        { "large/sub_a/h1.h", "#ifndef BKT_H1_A\n#define BKT_H1_A\nstruct BktA { int a; int b; };\nextern int bkt_ext_a(struct BktA x);\n#define BKT_H1_V 101\n#endif\n" },
        { "large/sub_b/h1.h", "#ifndef BKT_H1_B\n#define BKT_H1_B\nstruct BktB { int a; int b; };\nextern int bkt_ext_b(struct BktB x);\n#define BKT_H1_V 202\n#endif\n" },
        { "large/inc/h2.h", "#ifndef BKT_H2\n#define BKT_H2\nstruct BktC { int a; int b; };\nextern int bkt_ext_c(struct BktC x);\n#define BKT_H2_V 303\n"
                            "#define BKT_S1(x) #x\n#define BKT_S(x) BKT_S1(x)\n#define BKT_BIG 10000000000\n#define BKT_TEXT BKT_S(text BKT_BIG)\n#endif\n" },
        { "large/inc/h3.h", "#ifndef BKT_H3\n#define BKT_H3\nstruct BktD { int a; int b; };\nextern int bkt_ext_d(struct BktD x);\n#ifdef BKT_TEST_FEAT\n#define BKT_H3_V 404\n#else\n#define BKT_H3_V 4\n#endif\n#endif\n" },
        { "large/sub_a/dup.c", "#include \"h1.h\"\nint bkt_dup(void) { return 11 + BKT_H1_V; }\n" },
        { "large/sub_b/dup.c", "#include \"h1.h\"\nint bkt_dup(void) { return 22 + BKT_H1_V; }\n" },
    };
    const uint32_t before = fx->bad;
    char path[BUSTER_WF_FX_PATH], other[BUSTER_WF_FX_PATH], include[BUSTER_WF_FX_PATH + 4], text[512];
    bool ok = true;
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(dirs) && ok; i += 1u)
    {
        wf_fx_out(fx, path, "%s", dirs[i]);
        ok = wf_mkdir_p(path);
    }
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(headers) && ok; i += 1u)
    {
        wf_fx_out(fx, path, "%s", headers[i][0]);
        ok = wf_write_text(path, headers[i][1]);
    }
    wf_fx_out(fx, path, "large/inc");
    snprintf(include, sizeof(include), "-I%s", path);
    size_t at = (size_t)snprintf(jobs, sizeof(jobs), "#buster-wf-manifest-v1\n");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_LARGE && ok; i += 1u)
    {
        const uint32_t kind = i >= 240u && (i & 3u) == 3u ? 4u : i & 3u;
        wf_fx_out(fx, src[i], "large/%s/u%03u.c", kind == 1u || (kind == 3u && ((i >> 2) & 1u) != 0u) ? "sub_b" : "sub_a", i);
        switch (kind)
        {
            case 0u: snprintf(text, sizeof(text), "#include \"h1.h\"\nint bkt_fn_%u(int x) { struct BktA s = { x, BKT_H1_V + %u }; return bkt_ext_a(s); }\n", i, i); break;
            case 1u: snprintf(text, sizeof(text), "#include \"h1.h\"\nint bkt_fn_%u(int x) { struct BktB s = { x, BKT_H1_V + %u }; return bkt_ext_b(s); }\n", i, i); break;
            case 2u:
                snprintf(text, sizeof(text), "#define BKT_TEST_FEAT\n#include <h3.h>\nint bkt_fn_%u(int x) { struct BktD s = { x, BKT_H3_V + %u }; return bkt_ext_d(s); }\n", i, i);
                break;
            case 3u:
                snprintf(text, sizeof(text), "#include <h2.h>\nint bkt_fn_%u(int x) { struct BktC s = { x, BKT_H2_V + %u }; return bkt_ext_c(s); }\n"
                         "const char *const bkt_own_%u = BKT_S(unit %u);\nconst char bkt_text_%u[] = BKT_TEXT BKT_S(BKT_BIG);\n", i, i, i, i, i);
                break;
            default: snprintf(text, sizeof(text), "int bkt_fn_%u(int x) { return x + %u; }\n", i, i); break;
        }
        ok = wf_write_text(src[i], text);
        at += (size_t)snprintf(jobs + at, sizeof(jobs) - at, "job m%u\nsrc %s\nobj u%03u.o\ndep \ntarget \n", i, src[i], i);
    }
    wf_fx_out(fx, path, "large/jobs");
    ok = ok && wf_write_text(path, jobs);
    snprintf(other, sizeof(other), "@%s", path);
    wf_fx_out(fx, path, "large/manifest");
    if (wf_fx_need(fx, ok && wf_mkdir_p(path) ? 0 : 1, "writing large/") && wf_fx_large_run(fx, "demand", include, "--demand-stats", src) &&
        wf_fx_need(fx, wf_fx_waited(fx) ? 0 : 1, "no declaration waited in large/") && wf_fx_large_run(fx, "full", include, "--no-demand", src) &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(path, fx->log, fx->cc, "-w", include, other), "a manifest of 260 jobs"))
    {
        static const char* const files[3][2] = { { "full", "o" }, { "full", "d" }, { "manifest", "o" } };
        wf_fx_out(fx, path, "large/alone");
        wf_fx_need(fx, wf_mkdir_p(path) ? 0 : 1, "making large/alone");
        for (uint32_t i = 0u; i < BUSTER_WF_FX_LARGE; i += 1u)
        {
            for (uint32_t k = 0u; k < 3u; k += 1u)
            {
                wf_fx_out(fx, path, "large/demand/u%03u.%s", i, files[k][1]);
                wf_fx_out(fx, other, "large/%s/u%03u.%s", files[k][0], i, files[k][1]);
                if (!wf_files_equal(path, other))
                {
                    wf_fx_fail(fx, "batch large: %s and %s differ", path, other);
                }
            }
            // One unit of each kind alone.
            if (i < 4u || i + 1u == BUSTER_WF_FX_LARGE)
            {
                wf_fx_out(fx, path, "large/alone");
                wf_fx_need(fx, BUSTER_WF_FX_RUN(path, fx->log, fx->cc, "-c", "-w", include, "-MD", src[i]), "a unit of large/ alone");
                for (uint32_t k = 0u; k < 2u; k += 1u)
                {
                    wf_fx_out(fx, path, "large/demand/u%03u.%s", i, files[k][1]);
                    wf_fx_out(fx, other, "large/alone/u%03u.%s", i, files[k][1]);
                    if (!wf_files_equal(path, other))
                    {
                        wf_fx_fail(fx, "batch large: %s and %s differ", path, other);
                    }
                }
            }
        }
        // sub_a/dup.c is behind sub_b/dup.c.
        wf_fx_out(fx, src[100], "large/sub_b/dup.c");
        wf_fx_out(fx, src[200], "large/sub_a/dup.c");
        wf_fx_out(fx, path, "large/alone");
        if (wf_fx_large_run(fx, "twice", include, NULL, src) && wf_fx_need(fx, BUSTER_WF_FX_RUN(path, fx->log, fx->cc, "-c", "-w", include, src[200]), "sub_a/dup.c alone"))
        {
            wf_fx_out(fx, path, "large/twice/dup.o");
            wf_fx_out(fx, other, "large/alone/dup.o");
            if (!wf_files_equal(path, other))
            {
                wf_fx_fail(fx, "batch large: the object of the last unit with its name didn't stay");
            }
        }
        const char* argv[BUSTER_WF_FX_LARGE + 8u] = { fx->cc, "-c", "-w", include };
        for (uint32_t i = 0u; i < BUSTER_WF_FX_LARGE; i += 1u)
        {
            argv[4u + i] = i == 10u ? "missing.c" : src[i];
        }
        wf_fx_out(fx, path, "large/missing");
        wf_fx_need(fx, wf_mkdir_p(path) ? 0 : 1, "making large/missing");
        const int rc = wf_run_proc((char* const*)argv, path, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT);
        wf_fx_out(fx, path, "large/missing/u009.o");
        wf_fx_out(fx, other, "large/missing/u012.o");
        if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, "missing.c") || !wf_path_exists(path) || wf_path_exists(other))
        {
            wf_fx_fail(fx, "batch large: a unit that isn't there didn't end the batch at its place (exit %d):", rc);
            wf_fx_print_file(fx->log);
        }
    }
    if (!fx->quiet)
    {
        printf("batch large: %u failures over %u units\n", fx->bad - before, BUSTER_WF_FX_LARGE);
    }
}

#define BUSTER_WF_FX_DENSE_HEADERS 44u
#define BUSTER_WF_FX_DENSE_COND_HEADERS 10u
#define BUSTER_WF_FX_DENSE_REGULAR (BUSTER_WF_FX_DENSE_HEADERS - BUSTER_WF_FX_DENSE_COND_HEADERS)
#define BUSTER_WF_FX_DENSE_UNITS 12u
#define BUSTER_WF_FX_DENSE_FUNCS 32u
#define BUSTER_WF_FX_DENSE_FEATURES 10u
#define BUSTER_WF_FX_DENSE_OBJS 9u

// Writes dense/dp_hNN.h: regular headers carry guards or #pragma once, macros, function-like macros, types and
// prototypes; the last ten are conditional-dispatch headers with four top-level guards and no includes or pragmas.
static bool wf_fx_dense_header(WfFx* fx, uint32_t idx)
{
    static char text[1u << 16];
    char path[BUSTER_WF_FX_PATH];
    size_t at = 0u;
    bool ok = idx < BUSTER_WF_FX_DENSE_HEADERS;
    if (ok)
    {
        wf_fx_out(fx, path, "dense/dp_h%02u.h", (unsigned)idx);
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

// Writes dense/dp_all.h, the umbrella over all 44 headers.
static bool wf_fx_dense_umbrella(WfFx* fx)
{
    static char text[1u << 14];
    char path[BUSTER_WF_FX_PATH];
    size_t at = 0u;
    wf_fx_out(fx, path, "dense/dp_all.h");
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

// Writes dense/uNN.c: four groups of three units that include alike, with u00's main calling every unit.
static bool wf_fx_dense_unit(WfFx* fx, uint32_t idx)
{
    static char text[1u << 14];
    char path[BUSTER_WF_FX_PATH];
    const uint32_t mode = idx / 3u;
    size_t at = 0u;
    wf_fx_out(fx, path, "dense/u%02u.c", (unsigned)idx);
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

// Bounded dense batch (#5349): 44 headers plus an umbrella and 12 units whose growing macro/type/header tree gives the same
// objects and depfiles alone and in a batch, and whose linked program must print what clang's build prints. buster-wf's batch
// benchmark compiles them too.
static void wf_fx_batch_dense(WfFx* fx)
{
    static char names[BUSTER_WF_FX_DENSE_UNITS][16];
    WfFxBatch group = {
        .name = "dense",
        .written = true,
        .waits = true,
        .depfiles = true,
        .unit_count = BUSTER_WF_FX_DENSE_UNITS,
    };
    char dir[BUSTER_WF_FX_PATH], include[BUSTER_WF_FX_PATH + 2];
    wf_fx_out(fx, dir, "dense");
    snprintf(include, sizeof(include), "-I%s", dir);
    bool ok = wf_mkdir_p(dir);
    for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_HEADERS && ok; i += 1u)
    {
        ok = wf_fx_dense_header(fx, i);
    }
    ok = ok && wf_fx_dense_umbrella(fx);
    for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS && ok; i += 1u)
    {
        ok = wf_fx_dense_unit(fx, i);
        snprintf(names[i], sizeof(names[i]), "u%02u.c", (unsigned)i);
        group.units[i] = names[i];
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing dense/"))
    {
        wf_fx_batch(fx, &group);
        static char object[BUSTER_WF_FX_DENSE_UNITS][BUSTER_WF_FX_PATH];
        char exe[2][BUSTER_WF_FX_PATH], out[2][BUSTER_WF_FX_PATH];
        const char* argv[4][BUSTER_WF_FX_DENSE_UNITS + 8u] = {
            { fx->clang, "-no-pie", "-o", exe[0] },
            { fx->clang, "-O0", "-w", "-no-pie", "-o", exe[1] },
            { fx->extra, "--bench-batch", "2", include, "--" },
        };
        for (uint32_t i = 0u; i < BUSTER_WF_FX_DENSE_UNITS; i += 1u)
        {
            wf_fx_out(fx, object[i], "dense/batch/u%02u.o", (unsigned)i);
            argv[0][4u + i] = object[i];
            argv[1][6u + i] = names[i];
            argv[2][5u + i] = names[i];
        }
        static const char* const what[3] = { "dense: clang's link", "dense: clang's build", "dense: --bench-batch" };
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            wf_fx_out(fx, exe[k], "dense/%s", k == 0u ? "ours" : "clangs");
            wf_fx_out(fx, out[k], "dense/%s.txt", k == 0u ? "ours" : "clangs");
        }
        for (uint32_t k = 0u; k < 3u; k += 1u)
        {
            ok = wf_fx_need(fx, wf_run_proc((char* const*)argv[k], dir, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT), what[k]) && ok;
        }
        int want = 0;
        int got = 0;
        if (ok && !wf_fx_programs_agree(exe[1], out[1], &want, exe[0], out[0], &got))
        {
            wf_fx_fail(fx, "dense: the linked program exits %d and clang's %d, or its stdout differs", got, want);
            wf_fx_print_file(out[1]);
            printf("---\n");
            wf_fx_print_file(out[0]);
        }
    }
}

// Macros that a header and a unit define both, under -std=c17: a second definition with another text is an error there, except in a
// system header (C17 6.10.3p2, #6618). Behind units that read the headers, a unit has the words that it is refused with alone, or
// the object that it has alone.
static void wf_fx_batch_redefined(WfFx* fx)
{
    static const struct
    {
        const char* header;
        const char* unit;
        bool refused;
    } rows[] = {
        { "#define RA 1\n", "#define RA 2\n#include \"x.h\"\nint ra = RA;\n", true },
        { "#define RA 0x10L\n", "#define RA 0020L\n#include \"x.h\"\nint ra = RA;\n", true },
        { "#define RA 1\n", "#define RA  1 /* same */\n#include \"x.h\"\nint ra = RA;\n", false },
        { "#undef RB\n#define RB 2\n", "#define RB 1\n#include \"x.h\"\nint rb = RB;\n", false },
        { "#define RC 1\n#undef RC\n#define RC 3\n", "#define RC 2\n#include \"x.h\"\nint rc = RC;\n", true },
        { "#define RD 1\n#undef RD\n#define RD 2\n", "#define RD 2\n#include \"x.h\"\nint rd = RD;\n", true },
        { "#include \"y.h\"\n#define RE 1\n", "#define RE 2\n#include \"x.h\"\nint re = RE;\n", true },
        { "#include \"y.h\"\n#undef RE\n#define RE 1\n", "#define RE 2\n#include \"x.h\"\nint re = RE;\n", false },
        { "#define RF(a) a\n", "#include \"x.h\"\n#define RF(b) b\nint rf = RF(1);\n", true },
        { "#define RF(a) (a + 1)\n", "#include \"x.h\"\n#define RF( a ) (a + 1) /* same */\nint rf = RF(1);\n", false },
        { "#undef RG\n#define RG (1 + 2)\n", "#define RG (4 + 5)\nint rg0 = RG;\n#include \"x.h\"\n#define RG (1 + 2)\nint rg = RG;\n", false },
        { "#undef RG\n#define RG (1 + 2)\n", "#define RG (4 + 5)\nint rg0 = RG;\n#include \"x.h\"\n#define RG (4 + 5)\nint rg = RG;\n", true },
        { "#include <s.h>\n", "#define RS 1\n#define RT 1\n#include \"x.h\"\nint rs = RS + RT;\n", false },
        { "#include <s.h>\n#define RU 1\n", "#define RS 1\n#define RU 2\n#include \"x.h\"\nint ru = RU;\n", true },
    };
    char dir[BUSTER_WF_FX_PATH], path[BUSTER_WF_FX_PATH], alone[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH], object_alone[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, path, "redefined/sys");
    wf_fx_out(fx, dir, "redefined");
    wf_fx_out(fx, alone, "redefined/alone.log");
    wf_fx_out(fx, object, "redefined/last.o");
    wf_fx_out(fx, object_alone, "redefined/alone.o");
    bool ok = wf_mkdir_p(path);
    wf_fx_out(fx, path, "redefined/y.h");
    ok = ok && wf_write_text(path, "extern int y;\n");
    wf_fx_out(fx, path, "redefined/sys/s.h");
    ok = ok && wf_write_text(path, "#define RS 2\n#include \"t.h\"\n");
    wf_fx_out(fx, path, "redefined/sys/t.h");
    ok = ok && wf_write_text(path, "#define RT 2\n");
    for (uint32_t r = 0u; r < BUSTER_WF_FX_COUNT(rows) && ok; r += 1u)
    {
        wf_fx_out(fx, path, "redefined/x.h");
        ok = wf_write_text(path, rows[r].header);
        for (uint32_t u = 0u; u < 3u && ok; u += 1u)
        {
            wf_fx_out(fx, path, "redefined/first%u.c", u);
            ok = wf_write_text(path, "#include \"x.h\"\n");
        }
        wf_fx_out(fx, path, "redefined/last.c");
        ok = ok && wf_write_text(path, rows[r].unit);
        const int rc_alone = BUSTER_WF_FX_RUN(dir, alone, fx->cc, "-std=c17", "-isystem", "sys", "-c", "-w", "last.c", "-o", "alone.o");
        const int rc = BUSTER_WF_FX_RUN(dir, fx->log, fx->cc, "-std=c17", "-isystem", "sys", "-c", "-w", "first0.c", "first1.c", "first2.c", "last.c");
        const bool as_alone = rows[r].refused ? wf_fx_exited_refusing(rc_alone) && wf_fx_exited_refusing(rc) && wf_file_has(alone, "macro redefined") &&
                                                    wf_files_equal(alone, fx->log) && !wf_path_exists(object)
                                              : rc_alone == 0 && rc == 0 && wf_files_equal(object_alone, object);
        if (ok && !as_alone)
        {
            wf_fx_fail(fx, "batch redefined: row %u, which must %s, is another alone (exit %d) than in a batch (exit %d):", r, rows[r].refused ? "be refused" : "compile", rc_alone, rc);
            wf_fx_print_file(alone);
            wf_fx_print_file(fx->log);
        }
        (void)unlink(object);
        (void)unlink(object_alone);
    }
    wf_fx_need(fx, ok ? 0 : 1, "writing redefined/");
}

#define BUSTER_WF_FX_FILLS 36u

// Headers' texts lie behind the engine's tables, and where those end they go on in a reservation of their own, with nothing mapped in front of it. A
// header that starts with a string literal can be the first one there, and whoever asks for the literal's prefix reads the bytes before it. Each
// unit has one header more in front of that one, up to more than there is room for, so in one of them it is the first at any size of the tables.
static void wf_fx_batch_first_text(WfFx* fx)
{
    static char text[60000u];
    char dir[BUSTER_WF_FX_PATH], path[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, dir, "first_text");
    bool ok = wf_mkdir_p(dir);
    memset(text, 'x', sizeof(text));
    memcpy(text, "\"ab\" /*", 7u);
    memcpy(text + sizeof(text) - 9u, "*/ \"cd\"\n", 9u);
    text[sizeof(text) - 1u] = 0;
    wf_fx_out(fx, path, "first_text/literal.h");
    ok = ok && wf_write_text(path, text);
    memcpy(text, "/*xxxxx", 7u);
    memcpy(text + 50000u, "*/\n", 4u);
    for (uint32_t h = 0u; h < BUSTER_WF_FX_FILLS && ok; h += 1u)
    {
        wf_fx_out(fx, path, "first_text/fill%u.h", h);
        ok = wf_write_text(path, text);
    }
    for (uint32_t fills = 0u; fills <= BUSTER_WF_FX_FILLS && ok; fills += 1u)
    {
        wf_fx_out(fx, path, "first_text/unit.c");
        FILE* const unit = fopen(path, "wb");
        ok = unit != NULL;
        for (uint32_t h = 0u; h < fills && ok; h += 1u)
        {
            ok = fprintf(unit, "#include \"fill%u.h\"\n", h) > 0;
        }
        ok = ok && fputs("const char s[] = \"x\"\n#include \"literal.h\"\n;\n_Static_assert(sizeof(s) == 6, \"\");\n", unit) >= 0;
        ok = unit != NULL && fclose(unit) == 0 && ok;
        const int rc = ok ? BUSTER_WF_FX_RUN(dir, fx->log, fx->cc, "-c", "-w", "unit.c") : 0;
        if (rc != 0)
        {
            wf_fx_fail(fx, "batch first text: behind %u headers of 50,000 bytes, one that starts with a string literal: exit %d:", fills, rc);
            wf_fx_print_file(fx->log);
        }
    }
    wf_fx_need(fx, ok ? 0 : 1, "writing first_text/");
}

// What a header defines or undefines before an #include of its own says nothing about the text behind it: the included header may do
// something else in another unit. So names that are tested, that stand for themselves and that are keywords are noted anew (#6840).
static void wf_fx_batch_compose_ldef(WfFx* fx)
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
        printf("batch compose_ldef: %u failures\n", fx->bad - before);
    }
}

// A recorded header whose condition depends on a built-in query name must not be replayed for a unit that redefines or
// undefines that query (#6418): alone and behind units with the default state, each unit keeps the same object or refusal.
static void wf_fx_batch_query_redef(WfFx* fx)
{
    static const struct
    {
        const char* header;
        const char* first_unit;
        const char* unit;
        bool refused;
    } rows[] = {
        { "#if __has_feature(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", NULL, "#define __has_feature(x) 1\n#include \"q.h\"\n", false },
        { "#if __has_feature(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", "#define __has_feature(x) 1\n#include \"q.h\"\n", "#include \"q.h\"\n", false },
        { "#ifdef __has_feature\n#if __has_feature(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n#else\nint qv = 33;\n#endif\n", NULL, "#define __has_feature(x) 1\n#include \"q.h\"\n", false },
        { "#ifdef __has_feature\n#if __has_feature(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n#else\nint qv = 33;\n#endif\n", NULL, "#undef __has_feature\n#include \"q.h\"\n", false },
        { "#ifdef __has_feature\n#if __has_feature(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n#else\nint qv = 33;\n#endif\n", "#undef __has_feature\n#include \"q.h\"\n", "#include \"q.h\"\n", false },
        { "#if __has_attribute(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", NULL, "#define __has_attribute(x) 1\n#include \"q.h\"\n", false },
        { "#if __has_builtin(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", NULL, "#define __has_builtin(x) 1\n#include \"q.h\"\n", false },
        { "#if __has_extension(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", NULL, "#define __has_extension(x) 1\n#include \"q.h\"\n", false },
        { "#if __has_include(<no/such/hdr_6418.h>)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", NULL, "#define __has_include(x) 1\n#include \"q.h\"\n", false },
        { "#if 0 && __has_feature(c_static_assert)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", NULL, "#undef __has_feature\n#include \"q.h\"\n", true },
        { "#if 0 && __has_feature(c_static_assert)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", NULL, "#define __has_feature(x) 1 +\n#include \"q.h\"\n", true },
        { "#if __has_c_attribute(nodiscard)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", NULL, "#define __has_c_attribute(x) 1\n#include \"q.h\"\n", false },
        { "#define __has_feature(x) 1\n", "#include \"q.h\"\n#if __has_feature(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", "#include \"q.h\"\n#if __has_feature(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", false },
        { "#undef __has_feature\n", "#include \"q.h\"\n#ifdef __has_feature\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", "#include \"q.h\"\n#ifdef __has_feature\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", false },
        { "#ifdef FOO\nint qv = FOO;\n#endif\n", "#define FOO 1\n#pragma push_macro(\"FOO\")\n#define FOO 2\n#pragma pop_macro(\"FOO\")\n#include \"q.h\"\n", "#define FOO 2\n#include \"q.h\"\n", false },
        { "#if __has_feature(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", "#pragma push_macro(\"__has_feature\")\n#define __has_feature(x) 1\n#pragma pop_macro(\"__has_feature\")\n#include \"q.h\"\n", "#define __has_feature(x) 1\n#include \"q.h\"\n", false },
        { "#if HAVE && __has_feature(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", "#define X 1\n#define HAVE defined(X)\n#include \"q.h\"\n", "#define X 1\n#define HAVE defined(X)\n#define __has_feature(x) 1\n#include \"q.h\"\n", false },
        { "#if HAVE && __has_feature(zzz)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", "#define X 1\n#define HAVE defined(X)\n#define __has_feature(x) 1\n#include \"q.h\"\n", "#define X 1\n#define HAVE defined(X)\n#include \"q.h\"\n", false },
        { "#if HAVE && defined(__has_feature)\nint qv = 11;\n#else\nint qv = 22;\n#endif\n", "#define X Y\n#define HAVE defined(X)\n#include \"q.h\"\n", "#define X Y\n#define HAVE defined(X)\n#undef __has_feature\n#include \"q.h\"\n", false },
    };
    const uint32_t before = fx->bad;
    char dir[BUSTER_WF_FX_PATH], path[BUSTER_WF_FX_PATH], alone[BUSTER_WF_FX_PATH], object[BUSTER_WF_FX_PATH], object_alone[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, dir, "query_redef");
    wf_fx_out(fx, alone, "query_redef/alone.log");
    wf_fx_out(fx, object, "query_redef/last.o");
    wf_fx_out(fx, object_alone, "query_redef/alone.o");
    bool ok = wf_mkdir_p(dir);
    const char* const drivers[2] = { fx->cc, fx->extra };
    for (uint32_t d = 0u; d < 2u && ok; d += 1u)
    {
        for (uint32_t r = 0u; r < BUSTER_WF_FX_COUNT(rows) && ok; r += 1u)
        {
            const char* const first = rows[r].first_unit != NULL ? rows[r].first_unit : "#include \"q.h\"\n";
            wf_fx_out(fx, path, "query_redef/q.h");
            ok = wf_write_text(path, rows[r].header);
            for (uint32_t u = 0u; u < 3u && ok; u += 1u)
            {
                wf_fx_out(fx, path, "query_redef/first%u.c", u);
                ok = wf_write_text(path, first);
            }
            wf_fx_out(fx, path, "query_redef/last.c");
            ok = ok && wf_write_text(path, rows[r].unit);
            const int rc_alone = BUSTER_WF_FX_RUN(dir, alone, drivers[d], "-c", "last.c", "-o", "alone.o");
            const int rc = BUSTER_WF_FX_RUN(dir, fx->log, drivers[d], "-c", "first0.c", "first1.c", "first2.c", "last.c");
            const bool as_alone = rows[r].refused ? wf_fx_exited_refusing(rc_alone) && wf_fx_exited_refusing(rc) && !wf_path_exists(object)
                                                  : rc_alone == 0 && rc == 0 && wf_files_equal(object_alone, object);
            if (ok && !as_alone)
            {
                wf_fx_fail(fx, "batch query_redef (%u, row %u): alone (exit %d) differs from batch (exit %d)", d, r, rc_alone, rc);
                wf_fx_print_file(alone);
                wf_fx_print_file(fx->log);
            }
            (void)unlink(object);
            (void)unlink(object_alone);
        }
    }
    wf_fx_need(fx, ok ? 0 : 1, "writing query_redef/");
    if (!fx->quiet)
    {
        printf("batch query_redef: %u failures\n", fx->bad - before);
    }
}

static void wf_vl_one_batch(WfFx* fx);

static void wf_fx_batches_run(WfFx* fx)
{
    char wf[PATH_MAX];
    if (!wf_fx_program(fx->extra, wf) || wf[0] == '\0')
    {
        wf_fx_fail(fx, "batch needs EXTRA, a buster-wf");
    }
    else
    {
        snprintf(fx->extra, sizeof(fx->extra), "%s", wf);
        wf_fx_batch_control(fx);
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_fx_batches); i += 1u)
        {
            wf_fx_batch(fx, &wf_fx_batches[i]);
        }
        wf_fx_batch_waiting(fx);
        wf_fx_batch_nested(fx);
        wf_fx_batch_full(fx);
        wf_fx_batch_refused(fx);
        wf_fx_batch_contexts(fx);
        wf_fx_batch_redefined(fx);
        wf_fx_batch_first_text(fx);
        wf_fx_batch_compose_ldef(fx);
        wf_fx_batch_query_redef(fx);
        wf_fx_batch_huge(fx);
        wf_fx_batch_literals(fx);
        wf_fx_batch_neighbours(fx);
        wf_fx_batch_bodies(fx);
        wf_fx_batch_links(fx);
        wf_fx_batch_used(fx);
        wf_fx_batch_stray(fx);
        wf_fx_batch_large(fx);
        wf_fx_batch_dense(fx);
        wf_vl_one_batch(fx);
    }
    printf("batch fixtures: %u failures\n", fx->bad);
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
        "pragma", "cond", "attributes", "diag", "required", "pptok", "sema", "batch", "options", "driver", "errors", "names", "references", "target", "outside", "tables", "values",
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
        fprintf(stderr, "usage: wf_gates --fixture pragma|cond|attributes|diag|required|pptok|sema|batch|options|driver|errors|names|references|target|outside|tables|values BUSTER_WF_CC [CLANG [EXTRA]]\n");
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
                    wf_fx_overloadable(&fx, fx.extra);
                    wf_fx_kr_attrs(&fx, fx.extra);
                    printf("attribute fixtures: %u failures (linkage.c, overloadable.c and kr_attrs.c against clang)\n", fx.bad);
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
            case 7u: wf_fx_batches_run(&fx); break;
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
