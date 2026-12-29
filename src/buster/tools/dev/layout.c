// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Makes src/buster/app/cc.layout, the counts by which clang orders buster-cc's blocks (docs/commands/wavefront.md, "Code layout").
//
//   wf_layout [--clang DIR] [--inputs DIR] [--output FILE] [--keep DIR]
//
// Run it from the root of the tree. It takes about a minute, any CPU that runs buster-cc, and only programs of the pinned toolchain:
//
//   1. clang compiles app/cc.c with drivers.flags' own flags to assembly, without the counts that the last run left.
//   2. Each basic block of the assembly gets a counter. The code that adds one to it changes no flag and no register, so it can stand
//      anywhere, and the blocks and their places in the source are those of the ordinary build.
//   3. The driver compiles the training inputs. It ends in a raw exit_group, so this process, which traces it, stops it there and
//      reads the counters out of its memory. Each run counts the same, however long it is.
//   4. llvm-dwarfdump says where the block's lines begin, and llvm-symbolizer which chain of inlined calls each came from.
//   5. The counts are written as a text sample profile: function, line below the function's first, discriminator, count.
//
// The functions are in the order of their names and the counts have two digits, so that a new file differs from the last one only
// where the code or its behaviour does.
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <sys/ptrace.h>

#include "corpora.h"
#include "driver_flags.h"
#include "scratch.h"

#define BUSTER_LAYOUT_COUNTERS "buster_layout_counters"
#define BUSTER_LAYOUT_BLOCKS "buster_layout_blocks"
#define BUSTER_LAYOUT_SCALE 1e8 // what a run's counts add up to
#define BUSTER_LAYOUT_ARGUMENTS 4096u

typedef struct LayoutText LayoutText;
struct LayoutText
{
    char* data;
    size_t size;
};

// A basic block's code, behind its counter, and how often it ran.
typedef struct LayoutBlock LayoutBlock;
struct LayoutBlock
{
    uint64_t start;
    uint64_t end;
    double count;
};

// A place in the source by its whole chain of inlined calls, outermost first, in a form that sorts as the profile is written.
typedef struct LayoutPlace LayoutPlace;
struct LayoutPlace
{
    char* path;
    double count;
};

typedef struct LayoutPlaces LayoutPlaces;
struct LayoutPlaces
{
    LayoutPlace* items;
    size_t count;
    size_t capacity;
};

// One training input: every STEP-th unit of a corpus from FIRST on, a process each, or with no step all of them in one process.
typedef struct LayoutRun LayoutRun;
struct LayoutRun
{
    WfCorpusId corpus;
    uint32_t first;
    uint32_t step;
};

// SQLite's own library and the RAD Debugger's programs aren't among them: they show what the layout is worth on code that it wasn't made from.
static const LayoutRun layout_runs[] = {
    { WF_CORPUS_CTEST220, 3u, 16u },
    { WF_CORPUS_MUSL1336, 3u, 90u },
    { WF_CORPUS_LUA33, 3u, 5u },
    { WF_CORPUS_CTEST220, 0u, 0u },
    { WF_CORPUS_LUA33, 0u, 0u },
    { WF_CORPUS_SHELL, 0u, 0u },
};

__attribute__((noreturn, format(printf, 1, 2))) static void layout_die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("wf_layout: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void* layout_grow(void* items, size_t* capacity, size_t count, size_t size)
{
    void* result = items;
    if (count == *capacity)
    {
        *capacity = count == 0u ? 1024u : 2u * count;
        result = realloc(items, *capacity * size);
        if (result == NULL)
        {
            layout_die("out of memory");
        }
    }
    return result;
}

static LayoutText layout_read(const char* path)
{
    LayoutText text = { 0 };
    struct stat st;
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0 || fstat(file, &st) != 0)
    {
        layout_die("can't read %s: %s", path, strerror(errno));
    }
    text.data = malloc((size_t)st.st_size + 1u);
    bool ended = text.data == NULL;
    while (!ended && text.size < (size_t)st.st_size)
    {
        const ssize_t got = read(file, text.data + text.size, (size_t)st.st_size - text.size);
        ended = got <= 0;
        text.size += ended ? 0u : (size_t)got;
    }
    if (ended)
    {
        layout_die("can't read all of %s", path);
    }
    text.data[text.size] = '\0';
    close(file);
    return text;
}

static void layout_redirect(const char* path, int flags, int to)
{
    const int file = open(path, flags | O_CLOEXEC, 0644);
    if (file < 0 || dup2(file, to) < 0)
    {
        _exit(126);
    }
}

// Starts ARGV in DIRECTORY, or here, with its input and output from and to files, or none. A TRACED one stops at its execve.
static pid_t layout_start(char* const* argv, const char* directory, const char* input, const char* output, bool traced)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        layout_redirect(input != NULL ? input : "/dev/null", O_RDONLY, 0);
        layout_redirect(output != NULL ? output : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 1);
        if ((directory == NULL || chdir(directory) == 0) && (!traced || ptrace(PTRACE_TRACEME, 0, NULL, NULL) == 0))
        {
            execvp(argv[0], argv);
        }
        _exit(127);
    }
    if (child < 0)
    {
        layout_die("fork: %s", strerror(errno));
    }
    return child;
}

static void layout_run(char* const* argv, const char* input, const char* output)
{
    int status = 0;
    const pid_t child = layout_start(argv, NULL, input, output, false);
    if (waitpid(child, &status, 0) != child || status != 0)
    {
        layout_die("%s failed", argv[0]);
    }
}

static bool layout_begins(const char* text, const char* with)
{
    return strncmp(text, with, strlen(with)) == 0;
}

// Copies assembly with a counter in front of each block that the compiler marks: "# %bb.N:", or ".LBBF_N:" if something jumps there.
// Returns the number of blocks.
static uint32_t layout_count_blocks(const char* from, const char* to)
{
    LayoutText text = layout_read(from);
    FILE* const out = fopen(to, "w");
    if (out == NULL)
    {
        layout_die("can't write %s", to);
    }
    uint32_t blocks = 0u;
    bool open = false;
    for (char* line = text.data; *line != '\0';)
    {
        char* const end = strchrnul(line, '\n');
        const size_t length = (size_t)(end - line);
        const bool block = layout_begins(line, "# %bb.") || layout_begins(line, ".LBB");
        if (open && (block || layout_begins(line, ".Lfunc_end")))
        {
            fprintf(out, ".Lbuster_layout_end%u:\n", blocks - 1u);
            open = false;
        }
        fwrite(line, 1u, length, out);
        fputc('\n', out);
        if (block)
        {
            fprintf(out,
                "\tmovq\t%%rax, buster_layout_rax(%%rip)\n"
                "\tmovq\t" BUSTER_LAYOUT_COUNTERS "+%u(%%rip), %%rax\n"
                "\tleaq\t1(%%rax), %%rax\n"
                "\tmovq\t%%rax, " BUSTER_LAYOUT_COUNTERS "+%u(%%rip)\n"
                "\tmovq\tbuster_layout_rax(%%rip), %%rax\n"
                ".Lbuster_layout_start%u:\n",
                8u * blocks, 8u * blocks, blocks);
            blocks += 1u;
            open = true;
        }
        line = *end == '\0' ? end : end + 1;
    }
    fputs("\t.section\tbuster_layout_table,\"a\",@progbits\n\t.p2align\t3\n\t.globl\t" BUSTER_LAYOUT_BLOCKS "\n" BUSTER_LAYOUT_BLOCKS ":\n", out);
    for (uint32_t i = 0u; i < blocks; i += 1u)
    {
        fprintf(out, "\t.quad\t.Lbuster_layout_start%u, .Lbuster_layout_end%u\n", i, i);
    }
    fprintf(out, "\t.section\tbuster_layout_data,\"aw\",@nobits\n\t.p2align\t3\nbuster_layout_rax:\n\t.zero\t8\n\t.globl\t" BUSTER_LAYOUT_COUNTERS "\n" BUSTER_LAYOUT_COUNTERS ":\n\t.zero\t%u\n", 8u * blocks);
    if (ferror(out) != 0 || fclose(out) != 0 || open || blocks == 0u)
    {
        layout_die("can't add counters to %s", from);
    }
    free(text.data);
    return blocks;
}

static uint64_t layout_symbol(const char* names, const char* symbol)
{
    const char* const at = strstr(names, symbol);
    const char* line = at;
    while (line != NULL && line != names && line[-1] != '\n')
    {
        line -= 1;
    }
    if (line == NULL)
    {
        layout_die("no symbol %s", symbol);
    }
    return strtoull(line, NULL, 16);
}

static void layout_peek(pid_t child, uint64_t address, void* to, size_t size)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/mem", (int)child);
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    size_t done = 0u;
    bool ended = file < 0;
    while (!ended && done < size)
    {
        const ssize_t got = pread(file, (char*)to + done, size - done, (off_t)(address + done));
        ended = got <= 0;
        done += ended ? 0u : (size_t)got;
    }
    if (ended)
    {
        layout_die("can't read the driver's counters: %s", strerror(errno));
    }
    close(file);
}

// Runs the driver and adds its counts, scaled to the same sum as every other run's, to the blocks'.
static void layout_train(char* const* argv, const char* directory, uint64_t counters, LayoutBlock* blocks, uint64_t* counts, uint32_t count)
{
    int status = 0;
    const pid_t child = layout_start(argv, directory, NULL, NULL, true);
    bool seen = false;
    bool ended = waitpid(child, &status, 0) != child || !WIFSTOPPED(status) || ptrace(PTRACE_SETOPTIONS, child, NULL, PTRACE_O_TRACEEXIT | PTRACE_O_EXITKILL) != 0;
    while (!ended)
    {
        const int signal = WSTOPSIG(status);
        const bool leaving = status >> 8 == (SIGTRAP | (PTRACE_EVENT_EXIT << 8));
        if (leaving)
        {
            layout_peek(child, counters, counts, count * sizeof(*counts));
            seen = true;
        }
        const long pass = leaving || signal == SIGTRAP ? 0 : signal;
        ended = ptrace(PTRACE_CONT, child, NULL, pass) != 0 || waitpid(child, &status, 0) != child || !WIFSTOPPED(status);
    }
    if (!seen || status != 0)
    {
        layout_die("the driver with counters failed on %s", argv[1]);
    }
    double sum = 0.0;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        sum += (double)counts[i];
    }
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        blocks[i].count += (double)counts[i] * (BUSTER_LAYOUT_SCALE / sum);
    }
}

static uint32_t layout_train_all(const char* driver, const char* inputs, const char* scratch, uint64_t counters, LayoutBlock* blocks, uint32_t count)
{
    const WfCorporaRoots roots = {
        .corpus = wf_corpora_text("%s/corpus", inputs),
        .lua = wf_corpora_text("%s/lua/src", inputs),
        .ctest = wf_corpora_text("%s/c-testsuite/tests/single-exec", inputs),
        .rad = wf_corpora_text("%s/raddebugger", inputs),
    };
    uint64_t* const counts = malloc(count * sizeof(*counts));
    uint32_t processes = 0u;
    for (uint32_t r = 0u; r < sizeof(layout_runs) / sizeof(layout_runs[0]); r += 1u)
    {
        const LayoutRun* const run = &layout_runs[r];
        const WfCorpus corpus = wf_corpora_load(&roots, run->corpus);
        const uint32_t step = run->step != 0u ? run->step : 1u;
        char* argv[BUSTER_LAYOUT_ARGUMENTS] = { (char*)driver };
        uint32_t fixed = 1u;
        if (corpus.units.count != corpus.kind->units || corpus.flags.count + corpus.units.count + 2u > BUSTER_LAYOUT_ARGUMENTS || counts == NULL)
        {
            layout_die("%s isn't complete in %s: fetch-pinned wavefront makes it", corpus.kind->label, inputs);
        }
        for (uint32_t i = 0u; i < corpus.flags.count; i += 1u)
        {
            argv[fixed] = corpus.flags.items[i];
            fixed += 1u;
        }
        uint32_t used = fixed;
        for (uint32_t unit = run->first; unit < corpus.units.count; unit += step)
        {
            argv[used] = corpus.units.items[unit];
            used += 1u;
            if (run->step != 0u || unit + step >= corpus.units.count)
            {
                argv[used] = NULL;
                layout_train(argv, scratch, counters, blocks, counts, count);
                processes += 1u;
                used = fixed;
            }
        }
    }
    free(counts);
    return processes;
}

static int layout_by_address(const void* left, const void* right)
{
    const LayoutBlock* const a = left;
    const LayoutBlock* const b = right;
    return (a->start > b->start) - (a->start < b->start);
}

static int layout_by_path(const void* left, const void* right)
{
    const LayoutPlace* const a = left;
    const LayoutPlace* const b = right;
    return strcmp(a->path, b->path);
}

// Writes the addresses at which a new place in the source begins, within the blocks that ran, and returns their counts in that order.
static double* layout_addresses(const char* lines, const char* path, const LayoutBlock* blocks, uint32_t count, size_t* found)
{
    LayoutText text = layout_read(lines);
    uint64_t* rows = NULL;
    size_t row_count = 0u;
    size_t row_capacity = 0u;
    for (char* line = text.data; line != NULL; line = strchr(line, '\n'))
    {
        line += *line == '\n' ? 1 : 0;
        if (layout_begins(line, "0x") && line[18] == ' ')
        {
            rows = layout_grow(rows, &row_capacity, row_count, sizeof(*rows));
            rows[row_count] = strtoull(line, NULL, 16);
            row_count += 1u;
        }
    }
    free(text.data);
    // The rows of one function are in order, and so is all that a section holds: a table of one bit for a byte of the code sorts them.
    const uint64_t low = blocks[0].start;
    const uint64_t high = blocks[count - 1u].end;
    uint8_t* const begins = calloc((size_t)(high - low) / 8u + 1u, 1u);
    FILE* const out = fopen(path, "w");
    double* counts = NULL;
    size_t capacity = 0u;
    if (out == NULL || begins == NULL)
    {
        layout_die("can't write %s", path);
    }
    for (size_t i = 0u; i < row_count; i += 1u)
    {
        if (rows[i] >= low && rows[i] < high)
        {
            begins[(rows[i] - low) / 8u] |= (uint8_t)(1u << ((rows[i] - low) & 7u));
        }
    }
    *found = 0u;
    for (uint32_t b = 0u; b < count; b += 1u)
    {
        for (uint64_t at = blocks[b].start; blocks[b].count > 0.0 && at < blocks[b].end; at += 1u)
        {
            if (at == blocks[b].start || (begins[(at - low) / 8u] >> ((at - low) & 7u) & 1u) != 0u)
            {
                counts = layout_grow(counts, &capacity, *found, sizeof(*counts));
                counts[*found] = blocks[b].count;
                *found += 1u;
                fprintf(out, "0x%lx\n", at);
            }
        }
    }
    if (*found == 0u || ferror(out) != 0 || fclose(out) != 0)
    {
        layout_die("no lines for the blocks that ran");
    }
    free(begins);
    free(rows);
    return counts;
}

typedef struct LayoutFrame LayoutFrame;
struct LayoutFrame
{
    const char* name;
    uint32_t line;
    uint32_t first;
    uint32_t discriminator;
};

// Adds the place that FRAMES, innermost first, stand for, unless the compiler gave one of them no line.
static void layout_place(LayoutPlaces* places, const LayoutFrame* frames, uint32_t count, double weight)
{
    char path[16384];
    int used = 0;
    bool known = count != 0u;
    for (uint32_t i = count; i != 0u && known; i -= 1u)
    {
        const LayoutFrame* const frame = &frames[i - 1u];
        known = frame->line != 0u && frame->first != 0u && (size_t)used + strlen(frame->name) + 32u < sizeof(path);
        if (known)
        {
            used += snprintf(path + used, sizeof(path) - (size_t)used, "%s%s\n%05u.%010u", i == count ? "" : " ", frame->name, (frame->line - frame->first) & 0xffffu, frame->discriminator);
        }
    }
    if (known)
    {
        places->items = layout_grow(places->items, &places->capacity, places->count, sizeof(*places->items));
        places->items[places->count] = (LayoutPlace){ .path = strdup(path), .count = weight };
        places->count += 1u;
    }
}

static LayoutPlaces layout_places(const char* symbolized, const double* counts, size_t count)
{
    LayoutText text = layout_read(symbolized);
    LayoutPlaces places = { 0 };
    LayoutFrame frames[256];
    uint32_t depth = 0u;
    size_t address = 0u;
    char* rest = text.data;
    for (char* line = strsep(&rest, "\n"); line != NULL; line = strsep(&rest, "\n"))
    {
        if (line[0] == '\0')
        {
            if (depth != 0u && address < count)
            {
                layout_place(&places, frames, depth, counts[address]);
                address += 1u;
            }
            depth = 0u;
        }
        else if (line[0] != ' ')
        {
            if (depth == sizeof(frames) / sizeof(frames[0]))
            {
                layout_die("calls are inlined too deep");
            }
            frames[depth] = (LayoutFrame){ .name = line };
            depth += 1u;
        }
        else if (depth != 0u)
        {
            LayoutFrame* const frame = &frames[depth - 1u];
            unsigned value = 0u;
            if (sscanf(line, "  Function start line: %u", &value) == 1)
            {
                frame->first = value;
            }
            else if (sscanf(line, "  Line: %u", &value) == 1)
            {
                frame->line = value;
            }
            else if (sscanf(line, "  Discriminator: %u", &value) == 1)
            {
                frame->discriminator = value;
            }
        }
    }
    if (address != count)
    {
        layout_die("llvm-symbolizer named %zu of %zu addresses", address, count);
    }
    // The blocks that one place got into count as the one that ran most: that is how clang reads a count of a line.
    qsort(places.items, places.count, sizeof(*places.items), layout_by_path);
    size_t kept = 0u;
    for (size_t i = 0u; i < places.count; i += 1u)
    {
        if (kept != 0u && strcmp(places.items[kept - 1u].path, places.items[i].path) == 0)
        {
            places.items[kept - 1u].count = places.items[i].count > places.items[kept - 1u].count ? places.items[i].count : places.items[kept - 1u].count;
        }
        else
        {
            places.items[kept] = places.items[i];
            kept += 1u;
        }
    }
    places.count = kept;
    free(text.data);
    return places;
}

// Two digits of a count, and one for the rarest: what ran at all isn't cold.
static uint64_t layout_round(double count)
{
    uint64_t unit = 1u;
    while (count / (double)unit >= 100.0)
    {
        unit *= 10u;
    }
    const uint64_t digits = (uint64_t)(count / (double)unit + 0.5);
    return digits != 0u ? digits * unit : 1u;
}

// Writes the places of [first, last), which are the same up to byte AT, where a function's name begins, or for a call the line, a space and
// the name; indented by DEPTH.
static void layout_write(FILE* out, const LayoutPlaces* places, size_t first, size_t last, size_t at, int depth)
{
    for (size_t i = first; i < last;)
    {
        const char* const path = places->items[i].path;
        const size_t head = strcspn(path + at, "\n");
        size_t end = i;
        uint64_t total = 0u;
        while (end < last && strncmp(places->items[end].path + at, path + at, head) == 0 && (places->items[end].path[at + head] == path[at + head]))
        {
            total += layout_round(places->items[end].count);
            end += 1u;
        }
        unsigned line = 0u;
        unsigned discriminator = 0u;
        int number = 0;
        if (depth != 0)
        {
            sscanf(path + at, "%u.%u%n", &line, &discriminator, &number);
            fprintf(out, discriminator != 0u ? "%*s%u.%u: " : "%*s%u: ", depth, "", line, discriminator);
            number += path[at + (size_t)number] == ' ' ? 1 : 0;
        }
        if (path[at + head] == '\n')
        {
            fprintf(out, depth == 0 ? "%.*s:%lu:0\n" : "%.*s:%lu\n", (int)head - number, path + at + number, total);
            layout_write(out, places, i, end, at + head + 1u, depth + 1);
        }
        else
        {
            fprintf(out, "%lu\n", total);
        }
        i = end;
    }
}

// The program NAME of the toolchain in DIRECTORY, or with none PATH's.
static char* layout_tool(const char* directory, const char* name)
{
    return directory != NULL ? wf_corpora_text("%s/%s", directory, name) : wf_corpora_text("%s", name);
}

int main(int argc, char** argv)
{
    const char* tools = NULL;
    const char* inputs = "build/wavefront-inputs";
    const char* output = "src/buster/app/cc.layout";
    const char* keep = NULL;
    for (int i = 1; i < argc; i += 2)
    {
        const char** const option = strcmp(argv[i], "--clang") == 0 ? &tools
                                    : strcmp(argv[i], "--inputs") == 0 ? &inputs
                                    : strcmp(argv[i], "--output") == 0 ? &output
                                    : strcmp(argv[i], "--keep") == 0 ? &keep
                                                                       : NULL;
        if (option == NULL || i + 1 == argc)
        {
            layout_die("usage: wf_layout [--clang DIR] [--inputs DIR] [--output FILE] [--keep DIR]");
        }
        *option = argv[i + 1];
    }
    char scratch[PATH_MAX] = "/tmp/wf_layout.XXXXXX";
    char corpora[PATH_MAX];
    WfScratch watch = { .fd = -1, .watcher = -1 };
    if (realpath(inputs, corpora) == NULL)
    {
        layout_die("no %s: fetch-pinned wavefront makes it", inputs);
    }
    if (keep != NULL ? realpath(keep, scratch) == NULL : mkdtemp(scratch) == NULL)
    {
        layout_die("no directory for the work: %s", strerror(errno));
    }
    if (keep == NULL)
    {
        watch = wf_scratch_watch(scratch, false);
    }
    char flags_text[8192];
    WfDriverFlags flags;
    if (!wf_driver_flags_read(BUSTER_WF_DRIVER_FLAGS_PATH, flags_text, sizeof(flags_text)) || !wf_driver_flags_parse(flags_text, "buster-cc", &flags))
    {
        layout_die("run it from the root of the tree: " BUSTER_WF_DRIVER_FLAGS_PATH " has no buster-cc");
    }
    char* const host_path = wf_corpora_text("%s/host", scratch);
    char* const plain = wf_corpora_text("%s/cc.s", scratch);
    char* const counted = wf_corpora_text("%s/counted.s", scratch);
    char* const driver = wf_corpora_text("%s/buster-cc", scratch);
    char* const names = wf_corpora_text("%s/names", scratch);
    char* const lines = wf_corpora_text("%s/lines", scratch);
    char* const addresses = wf_corpora_text("%s/addresses", scratch);
    char* const symbolized = wf_corpora_text("%s/symbolized", scratch);
    char* const clang = layout_tool(tools, "clang");

    // The version of the engine that is shipped, whatever this machine is.
    setenv("BUSTER_HOST_ARCH", "znver5", 1);
    layout_run((char*[]){ "./build.sh", "print-host-flags", NULL }, NULL, host_path);
    const LayoutText host = layout_read(host_path);
    char* compile[256] = { clang };
    uint32_t used = 1u;
    for (char* flag = host.data; flag < host.data + host.size && used < 64u; flag += strlen(flag) + 1u)
    {
        compile[used] = flag;
        used += 1u;
    }
    for (uint32_t i = 0u; i < flags.compile.count; i += 1u)
    {
        if (i + 1u < flags.compile.count && layout_begins(flags.compile.items[i + 1u], "-fs-profile-file="))
        {
            i += 1u;
        }
        else
        {
            compile[used] = flags.compile.items[i];
            used += 1u;
        }
    }
    char* const rest[] = { "-fverbose-asm", "-Isrc", "-S", "src/buster/app/cc.c", "-o", plain, NULL };
    memcpy(compile + used, rest, sizeof(rest));
    layout_run(compile, NULL, NULL);
    const uint32_t count = layout_count_blocks(plain, counted);
    char* link[64] = { clang, counted, "-o", driver };
    used = 4u;
    for (uint32_t i = 0u; i < flags.link.count; i += 1u)
    {
        if (strstr(flags.link.items[i], "strip-debug") == NULL)
        {
            link[used] = flags.link.items[i];
            used += 1u;
        }
    }
    layout_run(link, NULL, NULL);

    layout_run((char*[]){ layout_tool(tools, "llvm-nm"), driver, NULL }, NULL, names);
    const LayoutText symbols = layout_read(names);
    LayoutBlock* const blocks = calloc(count, sizeof(*blocks));
    uint64_t* const table = malloc(2u * count * sizeof(*table));
    if (blocks == NULL || table == NULL)
    {
        layout_die("out of memory");
    }
    // The table is in the file, but its place in memory is what the symbol tells: a process that stopped at its first instruction has it.
    int status = 0;
    const pid_t first = layout_start((char*[]){ driver, NULL }, NULL, NULL, NULL, true);
    if (waitpid(first, &status, 0) != first || !WIFSTOPPED(status))
    {
        layout_die("can't trace the driver");
    }
    layout_peek(first, layout_symbol(symbols.data, BUSTER_LAYOUT_BLOCKS), table, 2u * count * sizeof(*table));
    kill(first, SIGKILL);
    waitpid(first, &status, 0);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        blocks[i].start = table[2u * i];
        blocks[i].end = table[2u * i + 1u];
    }
    const uint32_t processes = layout_train_all(driver, corpora, scratch, layout_symbol(symbols.data, BUSTER_LAYOUT_COUNTERS), blocks, count);
    qsort(blocks, count, sizeof(*blocks), layout_by_address);

    size_t found = 0u;
    layout_run((char*[]){ layout_tool(tools, "llvm-dwarfdump"), "--debug-line", driver, NULL }, NULL, lines);
    const double* const counts = layout_addresses(lines, addresses, blocks, count, &found);
    layout_run((char*[]){ layout_tool(tools, "llvm-symbolizer"), wf_corpora_text("--obj=%s", driver), "--verbose", NULL }, addresses, symbolized);
    const LayoutPlaces places = layout_places(symbolized, counts, found);
    FILE* const out = fopen(output, "w");
    if (out == NULL)
    {
        layout_die("can't write %s", output);
    }
    layout_write(out, &places, 0u, places.count, 0u, 0);
    if (ferror(out) != 0 || fclose(out) != 0)
    {
        layout_die("can't write %s", output);
    }
    printf("%s: %zu counts of %u blocks in %u runs\n", output, places.count, count, processes);
    if (keep == NULL)
    {
        (void)wf_scratch_end(watch, scratch);
    }
    return 0;
}
