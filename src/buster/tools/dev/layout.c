// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Makes src/buster/app/cc.layout, the counts by which clang orders buster-cc's blocks, and cc.order, the order in which lld puts its functions
// and constants into the image (docs/commands/wavefront-timing.md, "Code layout").
//
//   wf_layout [--clang DIR] [--inputs DIR] [--output FILE] [--order FILE] [--keep DIR]
//
// Run it from the root of the tree. It takes two and a half minutes on four cores, any CPU that runs buster-cc, and only programs of the pinned toolchain:
//
//   1. clang compiles app/cc.c with drivers.flags' own flags to assembly, without the counts that the last run left.
//   2. Each basic block of the assembly gets a counter. The code that adds one to it changes no flag and no register, so it can stand
//      anywhere, and the blocks and their places in the source are those of the ordinary build.
//   3. The driver compiles the training inputs. It ends in a raw exit_group, so this process, which traces it, stops it there and
//      reads the counters out of its memory. Each run counts the same, however long it is.
//   4. llvm-dwarfdump says where the block's lines begin, and llvm-symbolizer which chain of inlined calls each came from.
//   5. The counts are written as a text sample profile: function, line below the function's first, discriminator, count.
//   6. The functions that ran and the constants that their blocks name are ordered: first what most small processes use, so that a
//      small compile touches few parts of the file, and then the rest, hottest first.
//   7. clang compiles with the new counts, and the driver runs again, now with code before each block that writes down its number.
//      So the tool knows which code runs after which, and moves functions about while a model of the L1I and of the page faults
//      says that the training inputs take less time.
//
// The functions are in the order of their names and the counts have two digits, so that a new file differs from the last one only
// where the code or its behaviour does.
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <smmintrin.h>
#include <sys/personality.h>
#include <sys/ptrace.h>

#include "corpora.h"
#include "driver_flags.h"
#include "scratch.h"

#define BUSTER_LAYOUT_COUNTERS "buster_layout_counters"
#define BUSTER_LAYOUT_BLOCKS "buster_layout_blocks"
#define BUSTER_LAYOUT_SCALE 1e8 // what a run's counts add up to
#define BUSTER_LAYOUT_COVERED 0.99 // of all counts are in the functions that the file has
#define BUSTER_LAYOUT_ARGUMENTS 4096u
#define BUSTER_LAYOUT_TRACE "buster_layout_trace"
#define BUSTER_LAYOUT_TRACED (64u << 20) // blocks of a run that the driver has room for: SQLite's are 11 million
#define BUSTER_LAYOUT_NO_FUNCTION UINT32_MAX
#define BUSTER_LAYOUT_NEAR 256u // places that are taken to stay in the L1I, which has 512 lines

// What goes in front of each block.
typedef enum LayoutMark
{
    LAYOUT_COUNTER, // one is added to its counter
    LAYOUT_NUMBER,  // its number goes behind the last one's
    LAYOUT_LABEL,   // nothing that runs
} LayoutMark;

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
    uint32_t function; // its symbol
};

// A function or a named constant, and what decides its place in the image.
typedef struct LayoutSymbol LayoutSymbol;
struct LayoutSymbol
{
    char* name;
    double small;  // the share of the small processes that use it, for each corpus of them, added up
    double heat;   // the counts of the blocks that are in it or name it
    double entry;  // how often a function was entered
    uint32_t last; // the last process that used it
    bool placed;   // in the code or the constants of the file
    bool code;
    uint32_t home;  // the first symbol of its section, which the linker moves as a whole. An alias has none
    char* section;  // of the first symbol, its line in the assembly
    uint32_t align; // of that section, a power of two
    uint64_t address;
    uint64_t size;
};

// What the assembly says beside the blocks' places: the symbols, sorted by name, and for each block those that its code names.
typedef struct LayoutListing LayoutListing;
struct LayoutListing
{
    LayoutSymbol* symbols;
    size_t symbol_count;
    size_t symbol_capacity;
    uint32_t* names;  // of the blocks, one after the other
    size_t name_count;
    size_t name_capacity;
    size_t* first;    // where a block's begin, one more than there are blocks
    uint32_t* owners; // the function of a block
    bool* entries;    // whether it is its first
    size_t first_capacity;
    uint32_t blocks;
};

// A place in the source by its whole chain of inlined calls, outermost first, in a form that sorts as the profile is written.
typedef struct LayoutPlace LayoutPlace;
struct LayoutPlace
{
    char* path;
    double count;  // of the block that ran most, of those that have this place
    uint32_t block;
    bool same;     // all of them ran as often
    bool ran;      // some block of the function did
    bool kept;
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
    double weight; // of its processes in the order of the image
    double cycles; // of a process on the 9700X, in the kernel too: what the order costs is compared with that
};

// The RAD Debugger's three programs aren't among them: they show what the layout is worth on code that it wasn't made from.
static const LayoutRun layout_runs[] = {
    // Files without headers use the fewest functions, and faults are most of their time.
    { WF_CORPUS_CTEST220, 3u, 5u, 2.0, 0.51e6 },
    { WF_CORPUS_MUSL1336, 3u, 10u, 1.0, 0.9e6 },
    { WF_CORPUS_LUA33, 0u, 2u, 1.0, 3.4e6 },
    { WF_CORPUS_CTEST220, 0u, 0u, 0.0, 13.2e6 },
    { WF_CORPUS_LUA33, 0u, 0u, 0.0, 29.8e6 },
    { WF_CORPUS_SHELL, 0u, 0u, 0.0, 17e6 },
    { WF_CORPUS_SQLITE3, 0u, 0u, 0.0, 47e6 },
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

// Room for COUNT items, all of them zero.
static void* layout_new(size_t count, size_t size)
{
    void* const result = calloc(count + 1u, size);
    if (result == NULL)
    {
        layout_die("out of memory");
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

// Starts ARGV in DIRECTORY, or here, with its input and output from and to files, or none. A TRACED one stops at its execve. It has no
// environment and its stack where the last one had it: strings are read in aligned blocks, so where they lie changes counts.
static pid_t layout_start(char* const* argv, const char* directory, const char* input, const char* output, bool traced)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        layout_redirect(input != NULL ? input : "/dev/null", O_RDONLY, 0);
        layout_redirect(output != NULL ? output : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 1);
        if ((directory == NULL || chdir(directory) == 0) && (!traced || (clearenv() == 0 && personality(ADDR_NO_RANDOMIZE) != -1 && ptrace(PTRACE_TRACEME, 0, NULL, NULL) == 0)))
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

static int layout_by_name(const void* left, const void* right)
{
    return strcmp(((const LayoutSymbol*)left)->name, ((const LayoutSymbol*)right)->name);
}

static LayoutSymbol* layout_find(const LayoutListing* listing, const char* name, size_t length)
{
    char text[512];
    const LayoutSymbol key = { .name = text };
    snprintf(text, sizeof(text), "%.*s", (int)length, name);
    return length < sizeof(text) ? bsearch(&key, listing->symbols, listing->symbol_count, sizeof(key), layout_by_name) : NULL;
}

// The functions and constants that the assembly defines: ".type NAME,@function" and ".type NAME,@object".
static void layout_symbols(LayoutListing* listing, const LayoutText* text)
{
    static const char start[] = "\t.type\t";
    for (const char* at = text->data; at != NULL; at = memchr(at, '\n', (size_t)(text->data + text->size - at)))
    {
        at += *at == '\n' ? 1 : 0;
        if (layout_begins(at, start))
        {
            const char* const name = at + sizeof(start) - 1u;
            listing->symbols = layout_grow(listing->symbols, &listing->symbol_capacity, listing->symbol_count, sizeof(*listing->symbols));
            listing->symbols[listing->symbol_count] = (LayoutSymbol){ .name = strndup(name, strcspn(name, ",\n")), .home = BUSTER_LAYOUT_NO_FUNCTION };
            listing->symbol_count += 1u;
        }
    }
    qsort(listing->symbols, listing->symbol_count, sizeof(*listing->symbols), layout_by_name);
}

// Notes the symbols that a line of a block's code names.
static void layout_note(LayoutListing* listing, const char* line, size_t length)
{
    static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.";
    const size_t code = strcspn(line, "#\n") < length ? strcspn(line, "#\n") : length;
    for (size_t at = 0u; at < code;)
    {
        const size_t word = strspn(line + at, letters);
        const LayoutSymbol* const symbol = word > 2u ? layout_find(listing, line + at, word) : NULL;
        if (symbol != NULL)
        {
            listing->names = layout_grow(listing->names, &listing->name_capacity, listing->name_count, sizeof(*listing->names));
            listing->names[listing->name_count] = (uint32_t)(symbol - listing->symbols);
            listing->name_count += 1u;
        }
        at += word != 0u ? word : 1u;
    }
}

// The first symbol of the section that the line at SECTION begins or goes on with: SYMBOL, if it has none yet.
static uint32_t layout_section(LayoutListing* listing, const char* section, uint32_t symbol)
{
    const size_t length = strcspn(section, "\n");
    uint32_t home = symbol;
    for (uint32_t i = 0u; i < listing->symbol_count && home == symbol; i += 1u)
    {
        const char* const other = listing->symbols[i].section;
        home = other != NULL && strncmp(other, section, length) == 0 && other[length] == '\0' ? i : home;
    }
    if (home == symbol)
    {
        listing->symbols[symbol].section = strndup(section, length);
    }
    return home;
}

// Copies assembly with MARK in front of each block that the compiler marks: "# %bb.N:", or ".LBBF_N:" if something jumps there.
// Where only the order of the code counts, a call ends a block too: what is behind it runs after another function's code.
static LayoutListing layout_mark_blocks(const char* from, const char* to, LayoutMark mark)
{
    LayoutText text = layout_read(from);
    LayoutListing listing = { 0 };
    uint32_t function = 0u;
    layout_symbols(&listing, &text);
    FILE* const out = fopen(to, "w");
    if (out == NULL)
    {
        layout_die("can't write %s", to);
    }
    uint32_t blocks = 0u;
    uint32_t home = 0u;
    uint32_t align = 0u;
    const char* section = ""; // one that has begun and has no symbol yet
    bool open = false;
    // By its length: the assembly's comments can have zero bytes.
    const char* const last = text.data + text.size;
    for (const char* line = text.data; line < last;)
    {
        const char* const newline = memchr(line, '\n', (size_t)(last - line));
        const char* const end = newline != NULL ? newline : last;
        const size_t length = (size_t)(end - line);
        const bool block = layout_begins(line, "# %bb.") || layout_begins(line, ".LBB");
        if (open && (block || layout_begins(line, ".Lfunc_end")))
        {
            fprintf(out, ".Lbuster_layout_end%u:\n", blocks - 1u);
            open = false;
        }
        fwrite(line, 1u, length, out);
        fputc('\n', out);
        const LayoutSymbol* const label = line[0] != '\t' && line[0] != '.' && line[0] != '#' ? layout_find(&listing, line, strcspn(line, ":\n")) : NULL;
        if (label != NULL)
        {
            function = (uint32_t)(label - listing.symbols);
            home = section != NULL ? layout_section(&listing, section, function) : home;
            section = NULL;
            listing.symbols[function].home = home;
            listing.symbols[home].align = align > listing.symbols[home].align ? align : listing.symbols[home].align;
        }
        else if (layout_begins(line, "\t.section\t"))
        {
            section = line;
            align = 0u;
        }
        else if (layout_begins(line, "\t.p2align\t") || layout_begins(line, "\t.prefalign\t"))
        {
            const uint32_t least = (uint32_t)strtoul(line + 2 + strcspn(line + 1, "\t"), NULL, 10);
            align = least > align ? least : align;
            listing.symbols[home].align = section == NULL && align > listing.symbols[home].align ? align : listing.symbols[home].align;
        }
        if (open && line[0] == '\t' && line[1] != '.')
        {
            layout_note(&listing, line, length);
        }
        const bool call = open && mark != LAYOUT_COUNTER && layout_begins(line, "\tcall");
        if (call)
        {
            fprintf(out, ".Lbuster_layout_end%u:\n", blocks - 1u);
        }
        if (block || call)
        {
            size_t capacity = listing.first_capacity;
            listing.first = layout_grow(listing.first, &capacity, blocks, sizeof(*listing.first));
            capacity = listing.first_capacity;
            listing.owners = layout_grow(listing.owners, &capacity, blocks, sizeof(*listing.owners));
            listing.entries = layout_grow(listing.entries, &listing.first_capacity, blocks, sizeof(*listing.entries));
            listing.first[blocks] = listing.name_count;
            listing.owners[blocks] = function;
            listing.entries[blocks] = layout_begins(line, "# %bb.0:");
            // Neither changes a flag or a register, so they can stand anywhere.
            if (mark == LAYOUT_COUNTER)
            {
                fprintf(out,
                    "\tmovq\t%%rax, buster_layout_rax(%%rip)\n"
                    "\tmovq\t" BUSTER_LAYOUT_COUNTERS "+%u(%%rip), %%rax\n"
                    "\tleaq\t1(%%rax), %%rax\n"
                    "\tmovq\t%%rax, " BUSTER_LAYOUT_COUNTERS "+%u(%%rip)\n"
                    "\tmovq\tbuster_layout_rax(%%rip), %%rax\n",
                    8u * blocks, 8u * blocks);
            }
            else if (mark == LAYOUT_NUMBER)
            {
                fprintf(out,
                    "\tmovq\t%%rax, buster_layout_rax(%%rip)\n"
                    "\tmovq\t" BUSTER_LAYOUT_TRACE "(%%rip), %%rax\n"
                    "\tleaq\t4(%%rax), %%rax\n"
                    "\tmovq\t%%rax, " BUSTER_LAYOUT_TRACE "(%%rip)\n"
                    "\tmovl\t$%u, " BUSTER_LAYOUT_TRACE "+4(%%rax)\n"
                    "\tmovq\tbuster_layout_rax(%%rip), %%rax\n",
                    blocks);
            }
            fprintf(out, ".Lbuster_layout_start%u:\n", blocks);
            blocks += 1u;
            open = true;
        }
        line = end + 1;
    }
    fputs("\t.section\tbuster_layout_table,\"a\",@progbits\n\t.p2align\t3\n\t.globl\t" BUSTER_LAYOUT_BLOCKS "\n" BUSTER_LAYOUT_BLOCKS ":\n", out);
    for (uint32_t i = 0u; i < blocks; i += 1u)
    {
        fprintf(out, "\t.quad\t.Lbuster_layout_start%u, .Lbuster_layout_end%u\n", i, i);
    }
    fprintf(out, "\t.section\tbuster_layout_data,\"aw\",@nobits\n\t.p2align\t3\nbuster_layout_rax:\n\t.zero\t8\n");
    if (mark == LAYOUT_COUNTER)
    {
        fprintf(out, "\t.globl\t" BUSTER_LAYOUT_COUNTERS "\n" BUSTER_LAYOUT_COUNTERS ":\n\t.zero\t%u\n", 8u * blocks);
    }
    else if (mark == LAYOUT_NUMBER)
    {
        // The bytes that the numbers take, then the numbers.
        fprintf(out, "\t.globl\t" BUSTER_LAYOUT_TRACE "\n" BUSTER_LAYOUT_TRACE ":\n\t.zero\t%zu\n", 8u + 4u * (size_t)BUSTER_LAYOUT_TRACED);
    }
    if (ferror(out) != 0 || fclose(out) != 0 || open || blocks == 0u)
    {
        layout_die("can't add counters to %s", from);
    }
    free(text.data);
    listing.blocks = blocks;
    return listing;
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

// Finds the symbols that the driver has as code or as constants, in llvm-nm's list of it.
static void layout_placed(LayoutListing* listing, const char* names)
{
    for (const char* line = names; line != NULL; line = strchr(line, '\n'))
    {
        char kind = 0;
        char name[512];
        line += *line == '\n' ? 1 : 0;
        unsigned long address = 0u;
        unsigned long size = 0u;
        if ((sscanf(line, "%lx %lx %c %511s", &address, &size, &kind, name) == 4 || sscanf(line, "%lx %c %511s", &address, &kind, name) == 3) && strchr("TtRr", kind) != NULL)
        {
            LayoutSymbol* const symbol = layout_find(listing, name, strlen(name));
            if (symbol != NULL)
            {
                symbol->placed = true;
                symbol->address = address;
                symbol->size = size;
                symbol->code = strchr("Tt", kind) != NULL;
            }
        }
    }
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

// Runs the driver up to its exit, where its memory still is, and returns it.
static pid_t layout_leaving(char* const* argv, const char* directory)
{
    int status = 0;
    const pid_t child = layout_start(argv, directory, NULL, NULL, true);
    bool leaving = false;
    bool ended = waitpid(child, &status, 0) != child || !WIFSTOPPED(status) || ptrace(PTRACE_SETOPTIONS, child, NULL, PTRACE_O_TRACEEXIT | PTRACE_O_EXITKILL) != 0;
    while (!ended && !leaving)
    {
        const long signal = WSTOPSIG(status) != SIGTRAP ? WSTOPSIG(status) : 0;
        ended = ptrace(PTRACE_CONT, child, NULL, signal) != 0 || waitpid(child, &status, 0) != child || !WIFSTOPPED(status);
        leaving = !ended && status >> 8 == (SIGTRAP | (PTRACE_EVENT_EXIT << 8));
    }
    if (!leaving)
    {
        layout_die("the marked driver failed on %s", argv[1]);
    }
    return child;
}

static void layout_left(pid_t child, const char* argument)
{
    int status = 0;
    if (ptrace(PTRACE_CONT, child, NULL, 0) != 0 || waitpid(child, &status, 0) != child || status != 0)
    {
        layout_die("the marked driver failed on %s", argument);
    }
}

// Runs the driver and adds its counts, scaled to the same sum as every other run's, to the blocks'.
// SHARE is what a small process adds to the symbols that it uses.
static void layout_train(char* const* argv, const char* directory, uint64_t counters, LayoutListing* listing, LayoutBlock* blocks, uint64_t* counts, uint32_t process, double share)
{
    const uint32_t count = listing->blocks;
    const pid_t child = layout_leaving(argv, directory);
    layout_peek(child, counters, counts, count * sizeof(*counts));
    layout_left(child, argv[1]);
    double sum = 0.0;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        sum += (double)counts[i];
    }
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const double ran = (double)counts[i] * (BUSTER_LAYOUT_SCALE / sum);
        const size_t last = i + 1u < count ? listing->first[i + 1u] : listing->name_count;
        blocks[i].count += ran;
        listing->symbols[listing->owners[i]].entry += listing->entries[i] ? ran : 0.0;
        for (size_t at = listing->first[i]; ran > 0.0 && at <= last; at += 1u)
        {
            LayoutSymbol* const symbol = &listing->symbols[at < last ? listing->names[at] : listing->owners[i]];
            symbol->heat += ran;
            symbol->small += symbol->last != process ? share : 0.0;
            symbol->last = process;
        }
    }
}

// Trying an order on all that ran would take 50 ms, so what ran is dealt out in parts: a stretch of so many pieces to each in turn.
#define BUSTER_LAYOUT_PARTS 320u
#define BUSTER_LAYOUT_STRETCH 2048u

// The byte AT of a function's section, for the code around it that ran. One without a function ends a process.
typedef struct LayoutPiece LayoutPiece;
struct LayoutPiece
{
    uint32_t function;
    uint32_t at;
};

typedef struct LayoutPieces LayoutPieces;
struct LayoutPieces
{
    LayoutPiece* items;
    size_t count;
    size_t capacity;
};

// What the search knows of a training input.
typedef struct LayoutRow LayoutRow;
struct LayoutRow
{
    LayoutPieces ran[BUSTER_LAYOUT_PARTS];
    LayoutPieces uses; // the first and the last byte that each process runs of a function
    size_t all;        // how much ran
    uint32_t processes;
};

static void layout_piece(LayoutPieces* pieces, LayoutPiece piece)
{
    pieces->items = layout_grow(pieces->items, &pieces->capacity, pieces->count, sizeof(*pieces->items));
    pieces->items[pieces->count] = piece;
    pieces->count += 1u;
}

// Adds a process to ROW. What was among the last places hits in nearly any order and is left out. A place is 16 bytes, or one byte of a function that
// may begin anywhere, and not a line: what else is in a line hangs on where the function lies.
static void layout_trace(char* const* argv, const char* directory, uint64_t address, const LayoutListing* listing, const LayoutBlock* blocks, LayoutRow* row)
{
    static uint32_t numbers[BUSTER_LAYOUT_TRACED];
    uint64_t bytes = 0u;
    uint32_t places[BUSTER_LAYOUT_NEAR] = { 0 }; // the last ones, latest first
    uint32_t* const low = layout_new(listing->symbol_count, sizeof(*low)); // what runs of a function
    uint32_t* const high = layout_new(listing->symbol_count, sizeof(*high));
    const pid_t child = layout_leaving(argv, directory);
    layout_peek(child, address, &bytes, sizeof(bytes));
    if (bytes > sizeof(numbers))
    {
        layout_die("%s runs too many blocks", argv[1]);
    }
    layout_peek(child, address + sizeof(bytes), numbers, bytes);
    layout_left(child, argv[1]);
    memset(low, 0xff, listing->symbol_count * sizeof(*low));
    for (size_t i = 0u; i < bytes / sizeof(numbers[0]); i += 1u)
    {
        const LayoutBlock* const block = &blocks[numbers[i]];
        const uint32_t function = listing->symbols[listing->owners[numbers[i]]].home;
        const uint32_t home = (uint32_t)listing->symbols[function].address;
        const uint32_t start = (uint32_t)block->start;
        const uint32_t end = (uint32_t)block->end;
        // One byte in 64, and the last, are in all lines of the block, wherever it lies.
        for (uint32_t part = start; part < end; part = part + 64u < end || part + 1u == end ? part + 64u : end - 1u)
        {
            const uint32_t place = home + (listing->symbols[function].align >= 4u ? part & ~15u : part);
            uint32_t at = 0u;
            while (at < BUSTER_LAYOUT_NEAR && places[at] != place)
            {
                at += 1u;
            }
            if (at == BUSTER_LAYOUT_NEAR)
            {
                layout_piece(&row->ran[row->all / BUSTER_LAYOUT_STRETCH % BUSTER_LAYOUT_PARTS], (LayoutPiece){ .function = function, .at = part });
                row->all += 1u;
                at -= 1u;
            }
            memmove(places + 1, places, at * sizeof(places[0]));
            places[0] = place;
        }
        if (start != end)
        {
            low[function] = start < low[function] ? start : low[function];
            high[function] = end - 1u > high[function] ? end - 1u : high[function];
        }
    }
    for (uint32_t i = 0u; i < listing->symbol_count; i += 1u)
    {
        if (low[i] != UINT32_MAX)
        {
            layout_piece(&row->uses, (LayoutPiece){ .function = i, .at = low[i] });
            layout_piece(&row->uses, (LayoutPiece){ .function = i, .at = high[i] });
        }
    }
    free(low);
    free(high);
    layout_piece(&row->ran[row->all / BUSTER_LAYOUT_STRETCH % BUSTER_LAYOUT_PARTS], (LayoutPiece){ .function = BUSTER_LAYOUT_NO_FUNCTION });
    layout_piece(&row->uses, (LayoutPiece){ .function = BUSTER_LAYOUT_NO_FUNCTION });
    row->processes += 1u;
}

// Runs the driver on all inputs. It counts at ADDRESS, or if there are ROWS it writes its blocks' numbers there.
static uint32_t layout_train_all(const char* driver, const char* inputs, const char* scratch, uint64_t address, LayoutListing* listing, LayoutBlock* blocks, LayoutRow* rows)
{
    const WfCorporaRoots roots = {
        .corpus = wf_corpora_text("%s/corpus", inputs),
        .lua = wf_corpora_text("%s/lua/src", inputs),
        .ctest = wf_corpora_text("%s/c-testsuite/tests/single-exec", inputs),
        .rad = wf_corpora_text("%s/raddebugger", inputs),
    };
    uint64_t* const counts = malloc(listing->blocks * sizeof(*counts));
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
                // A small one runs twice, the second time over the object that the first one wrote.
                const uint32_t times = run->step != 0u && rows == NULL ? 2u : 1u;
                const double share = run->step != 0u ? 0.5 * run->weight / (double)((corpus.units.count - run->first + step - 1u) / step) : 0.0;
                for (uint32_t time = 0u; time < times; time += 1u)
                {
                    processes += 1u;
                    if (rows != NULL)
                    {
                        layout_trace(argv, scratch, address, listing, blocks, &rows[r]);
                    }
                    else
                    {
                        layout_train(argv, scratch, address, listing, blocks, counts, processes, share);
                    }
                }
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

static int layout_by_path(const void* left, const void* right, void* places)
{
    const LayoutPlace* const items = places;
    return strcmp(items[*(const size_t*)left].path, items[*(const size_t*)right].path);
}

// Writes the addresses at which a new place in the source begins, within the blocks, and returns the block of each.
static uint32_t* layout_addresses(const char* lines, const char* path, const LayoutBlock* blocks, uint32_t count, size_t* found)
{
    LayoutText text = layout_read(lines);
    const uint64_t low = blocks[0].start;
    const uint64_t high = blocks[count - 1u].end;
    // The line table is in the order of the functions and not of their addresses: one bit for a byte of the code sorts it.
    uint8_t* const begins = calloc((size_t)(high - low) / 8u + 1u, 1u);
    FILE* const out = fopen(path, "w");
    uint32_t* owners = NULL;
    size_t capacity = 0u;
    if (out == NULL || begins == NULL)
    {
        layout_die("can't write %s", path);
    }
    for (char* line = text.data; line != NULL; line = strchr(line, '\n'))
    {
        line += *line == '\n' ? 1 : 0;
        const uint64_t row = layout_begins(line, "0x") ? strtoull(line, NULL, 16) : 0u;
        if (row >= low && row < high)
        {
            begins[(row - low) / 8u] |= (uint8_t)(1u << ((row - low) & 7u));
        }
    }
    *found = 0u;
    for (uint32_t b = 0u; b < count; b += 1u)
    {
        for (uint64_t at = blocks[b].start; at < blocks[b].end; at += 1u)
        {
            if (at == blocks[b].start || (begins[(at - low) / 8u] >> ((at - low) & 7u) & 1u) != 0u)
            {
                owners = layout_grow(owners, &capacity, *found, sizeof(*owners));
                owners[*found] = b;
                *found += 1u;
                fprintf(out, "0x%lx\n", at);
            }
        }
    }
    if (*found == 0u || ferror(out) != 0 || fclose(out) != 0)
    {
        layout_die("no lines for the blocks");
    }
    free(begins);
    free(text.data);
    return owners;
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
static void layout_place(LayoutPlaces* places, const LayoutFrame* frames, uint32_t count, uint32_t block)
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
        places->items[places->count] = (LayoutPlace){ .path = strdup(path), .block = block };
        places->count += 1u;
    }
}

static LayoutPlaces layout_places(const char* symbolized, const uint32_t* owners, size_t count)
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
                layout_place(&places, frames, depth, owners[address]);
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
    if (address != count || places.count == 0u)
    {
        layout_die("llvm-symbolizer named %zu of %zu addresses", address, count);
    }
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
    return digits != 0u || count == 0.0 ? digits * unit : 1u;
}

// Keeps one place for each block of the functions that ran, sorted by its path, and drops the others. clang gives a block the largest count
// of its places, and a place has one count, that of the block that ran most. So a place whose blocks all ran as often serves them all, and is
// taken where there is one. Without one, a block that ran gets the place that says too much by the least, and one that didn't gets none: clang
// works it out from the blocks around it.
static void layout_choose(LayoutPlaces* places, const LayoutBlock* blocks)
{
    LayoutPlace* const items = places->items;
    const size_t count = places->count;
    size_t* const order = malloc((count + 1u) * sizeof(*order));
    uint32_t* const owners = malloc((count + 1u) * sizeof(*owners));
    size_t* const first = malloc((count + 1u) * sizeof(*first));
    if (order == NULL || owners == NULL || first == NULL)
    {
        layout_die("out of memory");
    }
    for (size_t i = 0u; i < count; i += 1u)
    {
        owners[i] = items[i].block;
        order[i] = i;
    }
    qsort_r(order, count, sizeof(*order), layout_by_path, items);
    size_t kept = 0u;
    for (size_t i = 0u; i < count;)
    {
        LayoutPlace* const head = &items[order[i]];
        head->count = blocks[owners[order[i]]].count;
        head->same = true;
        size_t end = i;
        while (end < count && strcmp(items[order[end]].path, head->path) == 0)
        {
            const double ran = blocks[owners[order[end]]].count;
            head->same = head->same && layout_round(ran) == layout_round(head->count);
            head->count = ran > head->count ? ran : head->count;
            first[order[end]] = order[i];
            end += 1u;
        }
        i = end;
    }
    // Whether the function around a place ran: the places of one are together in this order.
    for (size_t i = 0u; i < count;)
    {
        const char* const path = items[order[i]].path;
        const size_t name = strcspn(path, "\n") + 1u;
        size_t end = i;
        bool ran = false;
        for (; end < count && strncmp(items[order[end]].path, path, name) == 0; end += 1u)
        {
            ran = ran || blocks[owners[order[end]]].count > 0.0;
        }
        for (; i < end; i += 1u)
        {
            items[order[i]].ran = ran;
        }
    }
    for (uint32_t pass = 0u; pass < 2u; pass += 1u)
    {
        for (size_t i = 0u; i < count;)
        {
            size_t end = i;
            size_t best = count;
            bool served = false;
            for (; end < count && owners[end] == owners[i]; end += 1u)
            {
                const LayoutPlace* const place = &items[first[end]];
                const bool serves = place->same || pass == 1u;
                served = served || (place->kept && (place->same || layout_round(place->count) == layout_round(blocks[owners[i]].count)));
                best = serves && (best == count || place->count < items[best].count) ? first[end] : best;
            }
            if (items[i].ran && !served && best != count && (pass == 0u || blocks[owners[i]].count > 0.0))
            {
                items[best].kept = true;
            }
            i = end;
        }
    }
    LayoutPlace* const result = malloc((count + 1u) * sizeof(*result));
    if (result == NULL)
    {
        layout_die("out of memory");
    }
    for (size_t i = 0u; i < count; i += 1u)
    {
        if (items[order[i]].kept)
        {
            result[kept] = items[order[i]];
            kept += 1u;
        }
    }
    free(items);
    free(order);
    free(owners);
    free(first);
    *places = (LayoutPlaces){ .items = result, .count = kept, .capacity = count + 1u };
}

// Writes the places of [first, last), which are the same up to byte AT, where a function's name begins, or for a call the line, a space and
// the name; indented by DEPTH.
static void layout_write(FILE* out, const LayoutListing* listing, const LayoutPlaces* places, size_t first, size_t last, size_t at, int depth)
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
            const LayoutSymbol* const symbol = depth == 0 ? layout_find(listing, path, head) : NULL;
            fprintf(out, "%.*s:%lu", (int)head - number, path + at + number, total);
            fprintf(out, depth == 0 ? ":%lu\n" : "\n", symbol != NULL ? layout_round(symbol->entry) : 0u);
            layout_write(out, listing, places, i, end, at + head + 1u, depth + 1);
        }
        else
        {
            fprintf(out, "%lu\n", total);
        }
        i = end;
    }
}

static int layout_by_heat(const void* left, const void* right)
{
    const double a = *(const double*)left;
    const double b = *(const double*)right;
    return (a < b) - (a > b);
}

// Whether place I is the first of its function.
static bool layout_starts(const LayoutPlaces* places, size_t i)
{
    const char* const path = places->items[i].path;
    return i == 0u || strncmp(path, places->items[i - 1u].path, strcspn(path, "\n") + 1u) != 0;
}

// Drops the places of the functions that ran the least: they are most of the functions and hardly any of the time.
static void layout_drop(LayoutPlaces* places)
{
    double* const heats = calloc(places->count + 1u, sizeof(*heats));
    double* const sorted = calloc(places->count + 1u, sizeof(*sorted));
    uint32_t* const functions = calloc(places->count + 1u, sizeof(*functions));
    uint32_t count = 0u;
    double sum = 0.0;
    if (heats == NULL || sorted == NULL || functions == NULL)
    {
        layout_die("out of memory");
    }
    for (size_t i = 0u; i < places->count; i += 1u)
    {
        count += layout_starts(places, i) ? 1u : 0u;
        functions[i] = count - 1u;
        heats[count - 1u] += places->items[i].count;
        sum += places->items[i].count;
    }
    memcpy(sorted, heats, count * sizeof(*heats));
    qsort(sorted, count, sizeof(*sorted), layout_by_heat);
    double covered = 0.0;
    double least = 0.0;
    for (uint32_t i = 0u; i < count && covered < BUSTER_LAYOUT_COVERED * sum; i += 1u)
    {
        least = sorted[i];
        covered += least;
    }
    size_t kept = 0u;
    for (size_t i = 0u; i < places->count; i += 1u)
    {
        if (heats[functions[i]] >= least)
        {
            places->items[kept] = places->items[i];
            kept += 1u;
        }
    }
    places->count = kept;
    free(heats);
    free(sorted);
    free(functions);
}

static int layout_by_use(const void* left, const void* right)
{
    const LayoutSymbol* const a = left;
    const LayoutSymbol* const b = right;
    const int small = (a->small < b->small) - (a->small > b->small);
    const int heat = (a->heat < b->heat) - (a->heat > b->heat);
    return small != 0 ? small : heat != 0 ? heat : strcmp(a->name, b->name);
}

// The order of the functions
// --------------------------
// The first order has the functions that most small processes use, then what only larger inputs use, hottest first. It doesn't say which functions
// take each other's place in the L1I, whose misses are 15 to 19% of the user cycles of a large unit on the 9700X. So the search tries the order on
// what the training inputs ran, and moves functions about while that costs less.

#define BUSTER_LAYOUT_MISS 10.5 // cycles of an L1I miss on the 9700X
#define BUSTER_LAYOUT_WINDOW 2500.0 // cycles of the first use of 64 KiB of the image, which the kernel maps with one fault
#define BUSTER_LAYOUT_ROWS (sizeof(layout_runs) / sizeof(layout_runs[0]))
// The search is the same on every machine: its steps are counted and not timed, and no thread decides anything. After so many steps it goes on with
// other parts of what ran, so it doesn't stay with an order that is only the best one for some, and it tries more and more of them: pieces of each input.
#define BUSTER_LAYOUT_STEPS 20000u
#define BUSTER_LAYOUT_STEPS_A_PART 500u
#define BUSTER_LAYOUT_LEAST 20000u
#define BUSTER_LAYOUT_MOST 300000u
#define BUSTER_LAYOUT_TRIES 16u // orders that a step tries at once, of which it takes the best one if that is better than the last step's
#define BUSTER_LAYOUT_THREADS 16u
#define BUSTER_LAYOUT_NO_ORDER 1e6 // the cost of one that was given up
#define BUSTER_LAYOUT_SLACK 1.002 // how much more an order may have paid on the way

typedef struct LayoutFunction LayoutFunction;
struct LayoutFunction
{
    uint32_t size; // of its section, in bytes, as the alignment
    uint32_t align;
};

typedef struct LayoutSearch LayoutSearch;
struct LayoutSearch
{
    LayoutRow rows[BUSTER_LAYOUT_ROWS];
    double misses[BUSTER_LAYOUT_ROWS]; // the cost of a miss and of a window in each row, as shares of its time
    double windows[BUSTER_LAYOUT_ROWS];
    uint64_t most[BUSTER_LAYOUT_ROWS]; // windows that an order may use
    LayoutFunction* functions;         // by their first place
    uint32_t count;
    uint32_t part; // the first one that is tried now
    size_t pieces; // how many of each row are
};

// Moves the way AT of a set to its front.
static const uint8_t layout_front[9][16] __attribute__((aligned(16))) = {
    { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 2, 3, 0, 1, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 4, 5, 0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 6, 7, 0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 8, 9, 0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15 },
    { 10, 11, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 12, 13, 14, 15 },
    { 12, 13, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 14, 15 },
    { 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 },
    { 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 },
};

// The misses of the L1I, 64 sets of eight lines, for the functions at PLACES.
__attribute__((target("sse4.1"))) static uint64_t layout_misses(const LayoutPieces* ran, const uint32_t* places)
{
    __m128i sets[64];
    uint64_t misses = 0u;
    memset(sets, 0, sizeof(sets));
    for (size_t i = 0u; i < ran->count; i += 1u)
    {
        const LayoutPiece piece = ran->items[i];
        if (piece.function == BUSTER_LAYOUT_NO_FUNCTION)
        {
            memset(sets, 0, sizeof(sets));
        }
        else
        {
            const uint32_t line = (places[piece.function] + piece.at) >> 6;
            const __m128i tag = _mm_set1_epi16((short)(line + 1u));
            const __m128i set = _mm_load_si128(&sets[line & 63u]);
            const uint32_t at = (uint32_t)__builtin_ctz((uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi16(set, tag)) | 0x10000u) / 2u;
            misses += at / 8u;
            _mm_store_si128(&sets[line & 63u], _mm_blend_epi16(_mm_shuffle_epi8(set, _mm_load_si128((const __m128i*)(const void*)layout_front[at])), tag, 1));
        }
    }
    return misses;
}

// The parts of 64 KiB that the processes use, added up.
static uint64_t layout_windows(const LayoutPieces* uses, const uint32_t* places)
{
    uint64_t windows = 0u;
    uint64_t used = 0u;
    for (size_t i = 0u; i < uses->count; i += 1u)
    {
        const LayoutPiece use = uses->items[i];
        if (use.function == BUSTER_LAYOUT_NO_FUNCTION)
        {
            windows += (uint64_t)__builtin_popcountll(used);
            used = 0u;
        }
        else
        {
            used |= UINT64_C(1) << (((places[use.function] + use.at) >> 16) & 63u);
        }
    }
    return windows;
}

// What the training inputs pay for ORDER, in shares of their time, and in PAID up to each of them. PLACES is room for it. If there is a LEAST, what
// another order paid, one that has paid more than that when an input is through is given up, as most are, and so is one that uses too many windows.
static double layout_cost(const LayoutSearch* search, const uint16_t* order, uint32_t* places, const double* least, double* paid)
{
    double cost = 0.0;
    uint32_t at = 0u;
    for (uint32_t i = 0u; i < search->count; i += 1u)
    {
        const LayoutFunction* const function = &search->functions[order[i]];
        at = (at + function->align - 1u) & ~(function->align - 1u);
        places[order[i]] = at;
        at += function->size;
    }
    for (uint32_t r = 0u; r < BUSTER_LAYOUT_ROWS && cost != BUSTER_LAYOUT_NO_ORDER; r += 1u)
    {
        const uint64_t windows = layout_windows(&search->rows[r].uses, places);
        uint64_t misses = 0u;
        size_t tried = 0u;
        for (uint32_t i = 0u; i < BUSTER_LAYOUT_PARTS && tried < search->pieces; i += 1u)
        {
            const LayoutPieces* const ran = &search->rows[r].ran[(search->part + i) % BUSTER_LAYOUT_PARTS];
            misses += layout_misses(ran, places);
            tried += ran->count;
        }
        cost += search->windows[r] * (double)windows + search->misses[r] * (double)misses / (double)tried;
        paid[r] = cost;
        cost = least != NULL && (windows > search->most[r] || cost > least[r] * BUSTER_LAYOUT_SLACK) ? BUSTER_LAYOUT_NO_ORDER : cost;
    }
    return cost;
}

// The orders of a step, and what they cost.
typedef struct LayoutStep LayoutStep;
struct LayoutStep
{
    const LayoutSearch* search;
    uint16_t* orders[BUSTER_LAYOUT_TRIES];
    double costs[BUSTER_LAYOUT_TRIES];
    double paid[BUSTER_LAYOUT_TRIES][BUSTER_LAYOUT_ROWS];
    double least[BUSTER_LAYOUT_ROWS]; // what the last step's order costs
    _Atomic uint32_t next;
    pthread_barrier_t begin;
    pthread_barrier_t end;
    bool last;
};

static void layout_try(LayoutStep* step, uint32_t* places)
{
    for (uint32_t i = step->next++; i < BUSTER_LAYOUT_TRIES; i = step->next++)
    {
        step->costs[i] = layout_cost(step->search, step->orders[i], places, step->least, step->paid[i]);
    }
}

static void* layout_worker(void* argument)
{
    LayoutStep* const step = argument;
    uint32_t* const places = layout_new(step->search->count, sizeof(*places));
    pthread_barrier_wait(&step->begin);
    while (!step->last)
    {
        layout_try(step, places);
        pthread_barrier_wait(&step->end);
        pthread_barrier_wait(&step->begin);
    }
    free(places);
    return NULL;
}

static uint32_t layout_random(uint64_t* state, uint32_t below)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return (uint32_t)((*state >> 32) * below >> 32);
}

// Writes ORDER to TO with a change. Up to four functions move by at most six places, which leaves those beyond where they were, or anywhere. Or a
// function changes places with one of about its size, which moves nothing between them. Every other time it begins at one that ran, in RAN.
static void layout_move(const LayoutSearch* search, const uint16_t* order, uint16_t* to, const uint16_t* ran, uint32_t ran_count, uint64_t* random)
{
    const uint32_t kind = layout_random(random, 16u);
    const uint32_t run = kind < 4u ? 1u : 1u + layout_random(random, 4u);
    const uint32_t end = search->count - run;
    uint32_t from = layout_random(random, end);
    if (layout_random(random, 2u) == 0u)
    {
        const uint16_t function = ran[layout_random(random, ran_count)];
        from = 0u;
        while (from < end && order[from] != function)
        {
            from += 1u;
        }
    }
    memcpy(to, order, search->count * sizeof(*to));
    if (kind < 4u)
    {
        const int64_t size = search->functions[order[from]].size;
        uint32_t with = from;
        int64_t least = INT64_MAX;
        for (uint32_t i = 0u; i < 16u; i += 1u)
        {
            const uint32_t at = layout_random(random, search->count);
            const int64_t more = llabs((int64_t)search->functions[order[at]].size - size);
            with = at != from && more < least ? at : with;
            least = at != from && more < least ? more : least;
        }
        to[from] = order[with];
        to[with] = order[from];
    }
    else
    {
        const uint32_t reach = kind < 14u ? 6u : search->count;
        const uint32_t low = from > reach ? from - reach : 0u;
        const uint32_t high = from + reach < end ? from + reach : end;
        const uint32_t at = low + layout_random(random, high - low + 1u);
        if (at < from)
        {
            memmove(to + at + run, order + at, (from - at) * sizeof(*to));
        }
        else
        {
            memmove(to + from, order + from + run, (at - from) * sizeof(*to));
        }
        memcpy(to + at, order + from, run * sizeof(*to));
    }
}

// Finds a better order than ORDER and leaves it there.
static void layout_find_order(LayoutSearch* search, uint16_t* order)
{
    LayoutStep step = { .search = search };
    pthread_t threads[BUSTER_LAYOUT_THREADS];
    const long processors = sysconf(_SC_NPROCESSORS_ONLN);
    const uint32_t helpers = (processors < (long)BUSTER_LAYOUT_THREADS ? (uint32_t)processors : BUSTER_LAYOUT_THREADS) - 1u;
    uint32_t* const places = layout_new(search->count, sizeof(*places));
    uint64_t random = UINT64_C(0x9e3779b97f4a7c15);
    // How often a function stands here says how much of it is tried.
    size_t ran_count = 0u;
    for (uint32_t r = 0u; r < BUSTER_LAYOUT_ROWS; r += 1u)
    {
        ran_count += search->rows[r].all;
    }
    uint16_t* const ran = layout_new(ran_count, sizeof(*ran));
    ran_count = 0u;
    for (uint32_t r = 0u; r < BUSTER_LAYOUT_ROWS; r += 1u)
    {
        for (uint32_t part = 0u; part < BUSTER_LAYOUT_PARTS; part += 1u)
        {
            const LayoutPieces* const pieces = &search->rows[r].ran[part];
            for (size_t i = 0u; i < pieces->count; i += 1u)
            {
                ran[ran_count] = (uint16_t)pieces->items[i].function;
                ran_count += pieces->items[i].function != BUSTER_LAYOUT_NO_FUNCTION ? 1u : 0u;
            }
        }
    }
    for (uint32_t i = 0u; i < BUSTER_LAYOUT_TRIES; i += 1u)
    {
        step.orders[i] = layout_new(search->count, sizeof(*order));
    }
    search->pieces = SIZE_MAX;
    double cost = layout_cost(search, order, places, NULL, step.least);
    for (uint32_t r = 0u; r < BUSTER_LAYOUT_ROWS; r += 1u)
    {
        search->most[r] = layout_windows(&search->rows[r].uses, places);
    }
    const double first = cost;
    if (pthread_barrier_init(&step.begin, NULL, helpers + 1u) != 0 || pthread_barrier_init(&step.end, NULL, helpers + 1u) != 0)
    {
        layout_die("no barrier");
    }
    for (uint32_t i = 0u; i < helpers; i += 1u)
    {
        if (pthread_create(&threads[i], NULL, layout_worker, &step) != 0)
        {
            layout_die("no thread");
        }
    }
    for (uint32_t s = 0u; s < BUSTER_LAYOUT_STEPS; s += 1u)
    {
        if (s % BUSTER_LAYOUT_STEPS_A_PART == 0u)
        {
            search->part = layout_random(&random, BUSTER_LAYOUT_PARTS);
            search->pieces = BUSTER_LAYOUT_LEAST + (size_t)s * s * BUSTER_LAYOUT_MOST / ((size_t)BUSTER_LAYOUT_STEPS * BUSTER_LAYOUT_STEPS);
            cost = layout_cost(search, order, places, NULL, step.least);
        }
        for (uint32_t i = 0u; i < BUSTER_LAYOUT_TRIES; i += 1u)
        {
            layout_move(search, order, step.orders[i], ran, (uint32_t)ran_count, &random);
        }
        step.next = 0u;
        pthread_barrier_wait(&step.begin);
        layout_try(&step, places);
        pthread_barrier_wait(&step.end);
        uint32_t best = 0u;
        for (uint32_t i = 1u; i < BUSTER_LAYOUT_TRIES; i += 1u)
        {
            best = step.costs[i] < step.costs[best] ? i : best;
        }
        if (step.costs[best] < cost)
        {
            cost = step.costs[best];
            memcpy(order, step.orders[best], search->count * sizeof(*order));
            memcpy(step.least, step.paid[best], sizeof(step.least));
        }
    }
    step.last = true;
    pthread_barrier_wait(&step.begin);
    for (uint32_t i = 0u; i < helpers; i += 1u)
    {
        pthread_join(threads[i], NULL);
    }
    for (uint32_t i = 0u; i < BUSTER_LAYOUT_TRIES; i += 1u)
    {
        free(step.orders[i]);
    }
    search->pieces = SIZE_MAX;
    cost = layout_cost(search, order, places, NULL, step.least);
    free(ran);
    free(places);
    printf("the order of %u functions costs %.3f of the first one\n", search->count, cost / first);
}

// The symbols that were used, those that most small processes use first, then what only larger inputs use, hottest first.
static LayoutSymbol* layout_used(const LayoutListing* listing, size_t* count)
{
    LayoutSymbol* const used = layout_new(listing->symbol_count, sizeof(*used));
    *count = 0u;
    for (size_t i = 0u; i < listing->symbol_count; i += 1u)
    {
        if (listing->symbols[i].placed && listing->symbols[i].heat > 0.0)
        {
            used[*count] = listing->symbols[i];
            *count += 1u;
        }
    }
    qsort(used, *count, sizeof(*used), layout_by_use);
    return used;
}

// Searches for the order of the functions among the COUNT symbols that were USED. ROWS has what ran, by the symbols of LISTING.
// Then the functions stand first, those that only were named by others behind those that ran.
static void layout_functions(LayoutSymbol* used, size_t count, const LayoutListing* listing, const LayoutRow* rows)
{
    LayoutSearch search = { .functions = layout_new(count, sizeof(LayoutFunction)) };
    uint32_t* const numbers = layout_new(listing->symbol_count, sizeof(*numbers)); // by symbol
    uint32_t* const sizes = layout_new(listing->symbol_count, sizeof(*sizes));
    uint16_t* const order = layout_new(count, sizeof(*order));
    LayoutSymbol* const sorted = layout_new(count, sizeof(*sorted));
    memset(numbers, 0xff, listing->symbol_count * sizeof(*numbers));
    for (size_t i = 0u; i < listing->symbol_count; i += 1u)
    {
        const LayoutSymbol* const symbol = &listing->symbols[i];
        if (symbol->code && symbol->home != BUSTER_LAYOUT_NO_FUNCTION)
        {
            const uint32_t end = (uint32_t)(symbol->address + symbol->size - listing->symbols[symbol->home].address);
            sizes[symbol->home] = end > sizes[symbol->home] ? end : sizes[symbol->home];
        }
    }
    // A function whose section stands already isn't another one.
    for (size_t i = 0u; i < count && search.count < UINT16_MAX; i += 1u)
    {
        const LayoutSymbol* const symbol = used[i].code ? layout_find(listing, used[i].name, strlen(used[i].name)) : NULL;
        if (symbol != NULL && symbol->home != BUSTER_LAYOUT_NO_FUNCTION && numbers[symbol->home] == BUSTER_LAYOUT_NO_FUNCTION)
        {
            // One that is smaller than the 16 bytes that clang prefers begins at the least power of two that it fits in.
            uint32_t align = 1u << listing->symbols[symbol->home].align;
            while (align <= 16u && align / 2u >= sizes[symbol->home])
            {
                align /= 2u;
            }
            numbers[symbol->home] = search.count;
            search.functions[search.count] = (LayoutFunction){ .size = sizes[symbol->home], .align = align };
            sorted[search.count] = used[i];
            order[search.count] = (uint16_t)search.count;
            search.count += 1u;
            used[i].heat = -1.0;
        }
    }
    for (uint32_t r = 0u; r < BUSTER_LAYOUT_ROWS; r += 1u)
    {
        search.rows[r].all = rows[r].all;
        for (uint32_t part = 0u; part <= BUSTER_LAYOUT_PARTS; part += 1u)
        {
            const LayoutPieces* const from = part < BUSTER_LAYOUT_PARTS ? &rows[r].ran[part] : &rows[r].uses;
            LayoutPieces* const to = part < BUSTER_LAYOUT_PARTS ? &search.rows[r].ran[part] : &search.rows[r].uses;
            for (size_t i = 0u; i < from->count; i += 1u)
            {
                LayoutPiece piece = from->items[i];
                const bool ends = piece.function == BUSTER_LAYOUT_NO_FUNCTION;
                piece.function = ends ? piece.function : numbers[piece.function];
                if (ends || piece.function != BUSTER_LAYOUT_NO_FUNCTION)
                {
                    layout_piece(to, piece);
                }
            }
        }
        const double time = layout_runs[r].cycles * rows[r].processes;
        search.misses[r] = BUSTER_LAYOUT_MISS / time * (double)rows[r].all;
        // For a large input the windows are nothing.
        search.windows[r] = layout_runs[r].step != 0u ? BUSTER_LAYOUT_WINDOW / time : 0.0;
    }
    layout_find_order(&search, order);
    size_t at = search.count;
    for (uint32_t pass = 0u; pass < 2u; pass += 1u)
    {
        for (size_t i = 0u; i < count; i += 1u)
        {
            if (used[i].heat >= 0.0 && used[i].code == (pass == 0u))
            {
                sorted[at] = used[i];
                at += 1u;
            }
        }
    }
    for (uint32_t i = 0u; i < search.count; i += 1u)
    {
        used[i] = sorted[order[i]];
    }
    memcpy(used + search.count, sorted + search.count, (count - search.count) * sizeof(*used));
}

// Writes the names in the order of the image. tools/dev/pad.c's padding is in front of all.
static void layout_order(const LayoutSymbol* used, size_t count, const char* path)
{
    FILE* const out = fopen(path, "w");
    if (out == NULL)
    {
        layout_die("can't write %s", path);
    }
    fputs("wf_text_pad\n", out);
    for (size_t i = 0u; i < count; i += 1u)
    {
        fprintf(out, "%s\n", used[i].name);
    }
    if (ferror(out) != 0 || fclose(out) != 0)
    {
        layout_die("can't write %s", path);
    }
}

// The program NAME of the toolchain in DIRECTORY, or with none PATH's.
static char* layout_tool(const char* directory, const char* name)
{
    return directory != NULL ? wf_corpora_text("%s/%s", directory, name) : wf_corpora_text("%s", name);
}

// Links the marked assembly FROM as TO with the flags at LINK behind the first four, and notes in LISTING where its symbols are. Returns the names.
static char* layout_link(char** link, const char* from, const char* to, const char* tools, const char* names, LayoutListing* listing)
{
    link[1] = (char*)from;
    link[3] = (char*)to;
    layout_run(link, NULL, NULL);
    layout_run((char*[]){ layout_tool(tools, "llvm-nm"), "--print-size", (char*)to, NULL }, NULL, names);
    const LayoutText symbols = layout_read(names);
    layout_placed(listing, symbols.data);
    return symbols.data;
}

// Reads where DRIVER has its COUNT blocks. The table is in the file, but its place in memory is what the symbol tells: a process that stopped at its
// first instruction has it.
static LayoutBlock* layout_blocks(const char* driver, const char* names, uint32_t count)
{
    LayoutBlock* const blocks = calloc(count, sizeof(*blocks));
    uint64_t* const table = malloc(2u * count * sizeof(*table));
    int status = 0;
    const pid_t child = layout_start((char*[]){ (char*)driver, NULL }, NULL, NULL, NULL, true);
    if (blocks == NULL || table == NULL || waitpid(child, &status, 0) != child || !WIFSTOPPED(status))
    {
        layout_die("can't trace the driver");
    }
    layout_peek(child, layout_symbol(names, BUSTER_LAYOUT_BLOCKS), table, 2u * count * sizeof(*table));
    kill(child, SIGKILL);
    waitpid(child, &status, 0);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        blocks[i].start = table[2u * i];
        blocks[i].end = table[2u * i + 1u];
    }
    free(table);
    return blocks;
}

int main(int argc, char** argv)
{
    const char* tools = NULL;
    const char* inputs = "build/wavefront-inputs";
    const char* output = "src/buster/app/cc.layout";
    const char* order = "src/buster/app/cc.order";
    const char* keep = NULL;
    for (int i = 1; i < argc; i += 2)
    {
        const char** const option = strcmp(argv[i], "--clang") == 0 ? &tools
                                    : strcmp(argv[i], "--inputs") == 0 ? &inputs
                                    : strcmp(argv[i], "--output") == 0 ? &output
                                    : strcmp(argv[i], "--order") == 0 ? &order
                                    : strcmp(argv[i], "--keep") == 0 ? &keep
                                                                       : NULL;
        if (option == NULL || i + 1 == argc)
        {
            layout_die("usage: wf_layout [--clang DIR] [--inputs DIR] [--output FILE] [--order FILE] [--keep DIR]");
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
    used += (uint32_t)(sizeof(rest) / sizeof(rest[0])) - 1u;
    char** const more = compile + used;
    layout_run(compile, NULL, NULL);
    LayoutListing listing = layout_mark_blocks(plain, counted, LAYOUT_COUNTER);
    const uint32_t count = listing.blocks;
    char* link[64] = { clang, counted, "-o", driver };
    used = 4u;
    for (uint32_t i = 0u; i < flags.link.count; i += 1u)
    {
        if (strstr(flags.link.items[i], "strip-debug") == NULL && strstr(flags.link.items[i], "symbol-ordering-file") == NULL)
        {
            link[used] = flags.link.items[i];
            used += 1u;
        }
    }
    char* symbols = layout_link(link, counted, driver, tools, names, &listing);
    LayoutBlock* const blocks = layout_blocks(driver, symbols, count);
    const uint32_t processes = layout_train_all(driver, corpora, scratch, layout_symbol(symbols, BUSTER_LAYOUT_COUNTERS), &listing, blocks, NULL);
    qsort(blocks, count, sizeof(*blocks), layout_by_address);

    size_t found = 0u;
    layout_run((char*[]){ layout_tool(tools, "llvm-dwarfdump"), "--debug-line", driver, NULL }, NULL, lines);
    const uint32_t* const owners = layout_addresses(lines, addresses, blocks, count, &found);
    layout_run((char*[]){ layout_tool(tools, "llvm-symbolizer"), wf_corpora_text("--obj=%s", driver), "--verbose", NULL }, addresses, symbolized);
    LayoutPlaces places = layout_places(symbolized, owners, found);
    layout_choose(&places, blocks);
    layout_drop(&places);
    FILE* const out = fopen(output, "w");
    if (out == NULL)
    {
        layout_die("can't write %s", output);
    }
    layout_write(out, &listing, &places, 0u, places.count, 0u, 0);
    if (ferror(out) != 0 || fclose(out) != 0)
    {
        layout_die("can't write %s", output);
    }

    // The same code with these counts, once with labels to see where its blocks lie, and once to write down which of them run.
    size_t used_count = 0u;
    LayoutSymbol* const used_symbols = layout_used(&listing, &used_count);
    LayoutRow rows[BUSTER_LAYOUT_ROWS] = { 0 };
    more[0] = (char*)"-mllvm";
    more[1] = wf_corpora_text("-fs-profile-file=%s", output);
    layout_run(compile, NULL, NULL);
    LayoutListing labels = layout_mark_blocks(plain, counted, LAYOUT_LABEL);
    symbols = layout_link(link, counted, driver, tools, names, &labels);
    LayoutBlock* const placed = layout_blocks(driver, symbols, labels.blocks);
    for (uint32_t i = 0u; i < labels.blocks; i += 1u)
    {
        const uint64_t home = labels.symbols[labels.symbols[labels.owners[i]].home].address;
        placed[i].start -= home;
        placed[i].end -= home;
    }
    LayoutListing numbered = layout_mark_blocks(plain, counted, LAYOUT_NUMBER);
    symbols = layout_link(link, counted, driver, tools, names, &numbered);
    (void)layout_train_all(driver, corpora, scratch, layout_symbol(symbols, BUSTER_LAYOUT_TRACE), &labels, placed, rows);
    layout_functions(used_symbols, used_count, &labels, rows);
    layout_order(used_symbols, used_count, order);
    printf("%s: %zu counts of %u blocks in %u runs\n", output, places.count, count, processes);
    if (keep == NULL)
    {
        (void)wf_scratch_end(watch, scratch);
    }
    return 0;
}
