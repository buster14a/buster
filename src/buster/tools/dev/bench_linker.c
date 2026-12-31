// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --linker, part of tools/dev/bench.c: a change to buster-ld against its merge base on the 9700X, for the 1%
// gate (docs/commands/linker-comparison.md). From the repository, with the inputs `fetch-pinned wavefront INPUTS` lays
// out:
//
//   wf_bench --linker build DIR INPUTS [REV]      builds REV (HEAD) and its merge base with origin/main, each at four places
//   wf_bench --linker send DIR OWNER TITLE LINK   copies DIR to the 9700X, checks it and starts the timing there
//   wf_bench --linker report DIR                  fetches the samples and prints the tables: 0 all within the limits, 1 not,
//                                                 3 unfinished
//
// It times whole links of ten inputs, on the default lanes and on one lane pinned to CPU 2, and relinks after an edit of one
// object through the daemon. `send` starts `--linker run DIR` there, which takes the lock for one `--linker hold DIR` after
// another. The first holds make the inputs that aren't there yet, and later comparisons use them again.
//
// Eleven things that earlier comparisons got wrong decide how a link is timed:
// - Each build is linked at four 16-byte places of its code and its constants, and a round's ratio is that of their geometric
//   means. One place alone read up to 3.8% (#5955).
// - Both builds run twice in a round. Main twice and the head once read a small link 1.4% slower than it was, since a build
//   that runs twice is faster (#6385). Two equal builds don't show that: then every run has a twin.
// - The output files are dealt by the order of the round. A file of its own favours an arm by up to 6% for a whole hold (#5841).
// - Every ten rounds of a quick link and each round of a slow one run from fresh copies of the executables. Where a file's pages lie in memory reads up to 1.5% (#5789), and
//   the copies trade places. A build's second run is its control: its ratio to the first has to be 1.
// - The harness waits on another core than a link on one lane, whose helper would otherwise run before it (#5897).
// - What a whole hold does to a build no number of rounds in it shows. So a row has five holds at least, and its interval is one over
//   holds too: one of two equal builds read 1.3% and 1.6% faster in two holds of `synth_o` on the default lanes (#6269).
// - A hold adds little of its own to what its rounds scatter, so many short cells say more in the same time than a few long ones, and a row
//   ends at the first look that decides it. With cells of 20 s and 60 s and looks after four and eight holds a comparison took 100 minutes.
// - Before a link the harness doesn't sleep. The 4 ms that it once slept took nine tenths of a quick row's time, and after them a link on
//   one lane scattered three times as much, since its core was as fast or slow as its sleep had left it.
// - A daemon keeps its own speed for as long as it lives. So each round of a relink starts four fresh ones, and a daemon is one
//   sample, however many relinks it does (#6385).
// - The four sets of files of a round's daemons are dealt anew each round. While a daemon had the same set for a whole hold, the
//   head of two equal builds read up to 4% faster in `synthcpp_g`, and the interval didn't show it (#6269).
// - Rounds that share their files, the copies or the sets of a relink's daemons, are a block, since they may depend on each other. A row
//   needs eight blocks.
// - Before a relink it doesn't sleep either but keeps asking the daemon whether it's there. Behind a sleep a relink of 0.3 ms ran
//   at whatever clock the idle cores had, and two daemons of one build differed by 20%; so they differ by 7%.
//
// A row is within 1% if the upper end of its 95% interval is, and over it if the lower end isn't. For the rows that scatter most it's 2%, and
// the mean of them all has to be within 1%, in the same way: to know each of them to 1% took more than half of the time (linker_noisy). It is looked at after five holds, and
// as long as it is open again after a few more (linker_looks). One that is open after the last look is undecided, which is no pass. The
// interval spans three: by rounds and by blocks of rounds, both of a trimmed mean, and by holds, with Student's t. Each is a fifth wider
// than its 95% for one look, since each look is another chance for a slower build to pass. How often a row passes with all of them only
// drawing whole comparisons answers (docs/commands/linker-comparison.md, "How exact it is").
//
// A cell of samples counts only if it is whole: its receipt names the comparison, what was linked (raw/inputs) and the rounds,
// and every one of them has to be there once. Otherwise it is timed again. What was linked is the objects, the link lines and
// the C library, hashed in every hold; when they change, the comparison ends and has to start over.
//
// BUSTER_LINKER_ONLY names some of the inputs, `daemon` for all relinks, or single rows (hello_pie-one, letter-synth_o);
// BUSTER_LINKER_BASE another base; BUSTER_LINKER_SPIN a delay of known size in the head, to see what the
// comparison makes of it: nanoseconds at the end of each link, or with `daemon:` in front before each answer of the daemon; BUSTER_LINKER_INPUTS another
// place for the inputs. BUSTER_SWEEP_HOST, BUSTER_SWEEP_LOCK and BUSTER_SWEEP_PAUSE are the sweep's.
// Layout: the table of inputs, the settings; the generated programs; making the inputs (linker_ready); the rows and their samples;
// the timing of links (linker_link, linker_time); the edits of an object (linker_edit) and their timing (linker_relinks);
// linker_next and the steps; the report; the self-test.

#include <ctype.h>
#include <signal.h>
#include <sys/prctl.h>

#define BUSTER_LINKER_PLACES 4u
#define BUSTER_LINKER_ARMS 4u // main, the head, and both again
#define BUSTER_LINKER_RUNS (BUSTER_LINKER_ARMS * BUSTER_LINKER_PLACES)
#define BUSTER_LINKER_FILES 4u
#define BUSTER_LINKER_ROUNDS 2000u
#define BUSTER_LINKER_FEWEST 40u
#define BUSTER_LINKER_LEAST 4u
#define BUSTER_LINKER_MOST 10u  // rounds of a block
#define BUSTER_LINKER_BLOCKS 8u // so many independent blocks of rounds a row needs at least
#define BUSTER_LINKER_WAYS 3u // how often a daemon relinks for the edit there, and for the one back, counting one before those
#define BUSTER_LINKER_PATCH_WAYS 8u // the same where it patches the output, which takes a hundredth of the time
#define BUSTER_LINKER_RELINKS (2u * BUSTER_LINKER_PATCH_WAYS - 1u) // that count, of one daemon, at most
#define BUSTER_LINKER_WARM_NS UINT64_C(2000000)
#define BUSTER_LINKER_HOLDS 5u // a row has so many at least
#define BUSTER_LINKER_TRIES 20u
#define BUSTER_LINKER_SAMPLES (BUSTER_LINKER_TRIES * BUSTER_LINKER_ROUNDS)
#define BUSTER_LINKER_CELL_NS UINT64_C(5000000000)
#define BUSTER_LINKER_HOLD_NS UINT64_C(100000000000)
#define BUSTER_LINKER_MAKE_NS UINT64_C(40000000000)
#define BUSTER_LINKER_SAMPLE "sample round=%u run=%u wall_ns=%llu"
#define BUSTER_LINKER_DAEMON "daemon round=%u run=%u files=%u there=%u back=%u wall_ns="
#define BUSTER_LINKER_LIMIT 1.01
#define BUSTER_LINKER_NOISY_LIMIT 1.02 // of a row in linker_noisy, and BUSTER_LINKER_LIMIT is what they have together
#define BUSTER_LINKER_TOGETHER 8u // of fewer noisy rows nothing is said together
#define BUSTER_LINKER_WIDER 1.2 // so much wider than one look needs is an interval, since a row can have six
#define BUSTER_LINKER_CONTROL 0.005
#define BUSTER_LINKER_NARROW 0.0025
#define BUSTER_LINKER_CPU 2

typedef struct LinkerInput LinkerInput;
struct LinkerInput
{
    const char* name;
    const char* title;
    const char* directory; // that `make` fills
    const char* make;      // run in it by the shell, with the sources in $S
    const char* link;      // the clang command whose -### gives the link line, from the inputs' directory
    const char* run;       // what the linked program is given to show that it runs, or NULL
    uint32_t block;        // the rounds that run from the same copies of the executables
};

#define BUSTER_LINKER_MAKE_C(FLAGS) "ls \"$S\"/c/*.c | xargs -P \"$(nproc)\" -n 8 clang " FLAGS " -c"
#define BUSTER_LINKER_MAKE_CXX(FLAGS) "ls \"$S\"/cxx/*.cpp | xargs -P \"$(nproc)\" -n 1 clang++ " FLAGS " -c"
#define BUSTER_LINKER_MAKE_SQLITE(FLAGS) "for u in shell sqlite3; do clang " FLAGS " -w -c \"$S\"/sqlite/$u.c & done; wait; test -s shell.o && test -s sqlite3.o"
#define BUSTER_LINKER_MAKE_RAD                                                                                                                                                         \
    "for k in sse2 sse41 avx2 avx512; do clang -g -c \"$S\"/raddebugger/src/third_party/blake3/blake3_${k}_x86-64_unix.S || exit 1; done; ar rcsD blake3.a blake3_*.o && rm blake3_*.o && " \
    "clang -w -O0 -g -msse2 -mcx16 -I\"$S\"/raddebugger/src -I\"$S\"/raddebugger/local -D_GNU_SOURCE -D_USE_MATH_DEFINES -Dstrdup=_strdup -Dgnu_printf=printf -DBUILD_DEBUG=1 "             \
    "-DLNX_WM_ICON=1 $(pkg-config --cflags freetype2 x11 xext xfixes xrandr gl egl) -c \"$S\"/raddebugger/src/raddbg/raddbg_main.c -o raddbg.o"
// The 45 objects of build/compiler at the revision below, which the records since 2026-12-06 link too.
#define BUSTER_LINKER_MAKE_SELF                                                                                                                                                        \
    "d=$PWD && mkdir tree && tar -xf \"$S\"/self.tar -C tree && cd tree && export BUSTER_TOOLCHAIN=path BUSTER_HOST_ARCH=znver5 && ./build.sh configure --config Release > ../build.log && " \
    "cd build/cmake/*/ && cmake --build . --config Release --target compiler_link >> \"$d\"/build.log && "                                                                                  \
    "ninja -f build-Release.ninja -t commands Release/compiler.link | tail -1 | tr ' ' '\\n' | grep '\\.o$' > \"$d\"/names && cp --parents $(cat \"$d\"/names) \"$d\" && cd \"$d\" && "      \
    "sed 's|^|self/|' names > objects && test -s objects && rm -rf tree names"
#define BUSTER_LINKER_SELF "fe606dc70c9dcefaac26b3fd87522a5acd6368c0"

static const LinkerInput linker_inputs[] = {
    { "hello_pie", "hello, PIE", "hello", "printf '#include <stdio.h>\\nint main(void)\\n{\\n    puts(\"hello\");\\n    return 0;\\n}\\n' > hello.c && clang -O2 -c hello.c", "clang hello/hello.o", "", 10u },
    { "hello_static", "hello, static", "hello", NULL, "clang -static hello/hello.o", "", 10u },
    { "sqlite_o", "SQLite `-O2`", "sqlite_o", BUSTER_LINKER_MAKE_SQLITE("-O2"), "clang sqlite_o/shell.o sqlite_o/sqlite3.o -lm", "", 10u },
    { "sqlite_g", "SQLite `-O2 -g`", "sqlite_g", BUSTER_LINKER_MAKE_SQLITE("-O2 -g"), "clang sqlite_g/shell.o sqlite_g/sqlite3.o -lm", "", 10u },
    { "raddbg", "RAD Debugger `-O0 -g`", "raddbg", BUSTER_LINKER_MAKE_RAD,
      "clang raddbg/raddbg.o -lfreetype -lX11 -lXext -lXfixes -lXrandr -lGL -lEGL raddbg/blake3.a -latomic -lpthread -lm -lrt -ldl", NULL, 10u },
    { "synth_o", "512 C objects `-O2`", "synth_o", BUSTER_LINKER_MAKE_C("-O2"), "clang $(ls synth_o/*.o | sort -V)", "", 1u },
    { "synth_g", "512 C objects `-O2 -g`", "synth_g", BUSTER_LINKER_MAKE_C("-O2 -g"), "clang $(ls synth_g/*.o | sort -V)", "", 1u },
    { "buster_self", "buster's 45 objects, static `-g`", "self", BUSTER_LINKER_MAKE_SELF, "clang -static -no-pie $(cat self/objects) -lm -ldl", "--version", 1u },
    { "synthcpp_o", "128 C++ objects `-O2`", "synthcpp_o", BUSTER_LINKER_MAKE_CXX("-O2"), "clang++ $(ls synthcpp_o/*.o | sort -V)", "", 1u },
    { "synthcpp_g", "128 C++ objects `-O2 -g`", "synthcpp_g", BUSTER_LINKER_MAKE_CXX("-O2 -g"), "clang++ $(ls synthcpp_g/*.o | sort -V)", "", 1u },
};

#define BUSTER_LINKER_INPUTS (sizeof(linker_inputs) / sizeof(linker_inputs[0]))

// After so many holds a row is looked at, until one look decides it.
static const uint32_t linker_looks[] = { BUSTER_LINKER_HOLDS, 8u, 11u, 14u, 17u, BUSTER_LINKER_TRIES };

#define BUSTER_LINKER_LOOKS (sizeof(linker_looks) / sizeof(linker_looks[0]))

static const char* const linker_arms[BUSTER_LINKER_ARMS] = { "base", "head", "base", "head" };

typedef struct LinkerEdit LinkerEdit;
struct LinkerEdit
{
    const char* name;
    const char* title;
    bool patched;     // main's daemon has to patch it, or the object doesn't stand for it
    uint32_t nowhere; // the inputs that have no object for it, a bit each
};

static const LinkerEdit linker_edits[] = {
    { "text", "a function's byte", true, 0u },
    { "fde", "an unwind record", true, 4u },
    { "letter", "a letter of a string of its own", true, 0u },
    { "shared", "a letter of a string that another object has", false, 0u },
    { "constant", "a byte of a constant", false, 5u },
    { "grown", "a string that grows, `--incremental`", false, 0u },
};

#define BUSTER_LINKER_EDITS (sizeof(linker_edits) / sizeof(linker_edits[0]))
#define BUSTER_LINKER_EDIT_INPUTS 3u

// The inputs whose objects are edited: C, buster's own with debug information, and C++ with it.
static const char* const linker_edited[BUSTER_LINKER_EDIT_INPUTS] = { "synth_o", "buster_self", "synthcpp_g" };

typedef struct LinkerSettings LinkerSettings;
struct LinkerSettings
{
    char* only;
    char* base;
    char* head;
    char* identity; // of the whole manifest: 16 digits of its hash
    bool equal;     // two equal builds, which show how exact the comparison is (linker_qualify)
    char* linked;   // of what is linked, from raw/inputs: 16 digits too, or "-" before the first hold that times
};

// Takes the identity of what a comparison's samples in `directory` linked.
static void linker_take_inputs(LinkerSettings* settings, const char* directory)
{
    settings->linked = wfb_corpora_ask(wfb_text("cat '%s/raw/inputs' 2> /dev/null", directory));
    settings->linked = strlen(settings->linked) == 16u ? settings->linked : wfb_text("-");
}

static bool linker_wanted(const LinkerSettings* settings, const char* name)
{
    return strcmp(settings->only, "all") == 0 || wfb_corpora_named(settings->only, name);
}

// A row of the report: an input on the default lanes (even) or on one (odd), and from BUSTER_LINKER_LINKS on an edit of an input
// that the daemon relinks.
#define BUSTER_LINKER_LINKS (2u * (uint32_t)BUSTER_LINKER_INPUTS)
#define BUSTER_LINKER_ROWS (BUSTER_LINKER_LINKS + (uint32_t)BUSTER_LINKER_EDITS * BUSTER_LINKER_EDIT_INPUTS)

static bool linker_is_relink(uint32_t row)
{
    return row >= BUSTER_LINKER_LINKS;
}

static const LinkerEdit* linker_row_edit(uint32_t row)
{
    return &linker_edits[(row - BUSTER_LINKER_LINKS) / BUSTER_LINKER_EDIT_INPUTS];
}

// The place of a relink's input in linker_edited.
static uint32_t linker_row_edited(uint32_t row)
{
    return (row - BUSTER_LINKER_LINKS) % BUSTER_LINKER_EDIT_INPUTS;
}

static const char* linker_row_input(uint32_t row)
{
    return linker_is_relink(row) ? linker_edited[linker_row_edited(row)] : linker_inputs[row / 2u].name;
}

// How many rounds of a row share their files: a link's the copies of the executables, and in four rounds of a relink each daemon has
// each set of files once.
static uint32_t linker_block(uint32_t which)
{
    return linker_is_relink(which) ? BUSTER_LINKER_ARMS : linker_inputs[which / 2u].block;
}

// How often a daemon of the row relinks for the edit there, and for the one back. Two relinks of one daemon that patches have hardly more in
// common than two of different daemons (5% to 10% of their variance), and starting a daemon costs most of a round. So it does more of them.
static uint32_t linker_ways(uint32_t which)
{
    return linker_is_relink(which) && linker_row_edit(which)->patched ? BUSTER_LINKER_PATCH_WAYS : BUSTER_LINKER_WAYS;
}

static const char* linker_row_name(uint32_t row)
{
    return linker_is_relink(row) ? wfb_text("%s-%s", linker_row_edit(row)->name, linker_row_input(row)) : wfb_text("%s-%s", linker_row_input(row), row % 2u == 0u ? "default" : "one");
}

// The rows that scatter most: six links on the default lanes and twelve relinks. To show that each of them is at most 1% slower took more than
// half of a comparison. So each one's limit is BUSTER_LINKER_NOISY_LIMIT, and together, by the mean of their ratios, they have the 1% of
// every other row.
static const char* const linker_noisy[] = {
    "sqlite_g-default",
    "synth_o-default",
    "synth_g-default",
    "buster_self-default",
    "synthcpp_o-default",
    "synthcpp_g-default",
    "text-synth_o",
    "text-buster_self",
    "text-synthcpp_g",
    "fde-synth_o",
    "fde-buster_self",
    "letter-synth_o",
    "letter-buster_self",
    "letter-synthcpp_g",
    "shared-synth_o",
    "shared-synthcpp_g",
    "grown-synth_o",
    "grown-synthcpp_g",
};

#define BUSTER_LINKER_NOISY (sizeof(linker_noisy) / sizeof(linker_noisy[0]))

static bool linker_is_noisy(uint32_t which)
{
    const char* const name = linker_row_name(which);
    bool noisy = false;
    for (size_t i = 0u; i < BUSTER_LINKER_NOISY; i += 1u)
    {
        noisy = noisy || strcmp(linker_noisy[i], name) == 0;
    }
    return noisy;
}

// BUSTER_LINKER_ONLY names an input for its two links, `daemon` for all relinks, or a row as linker_row_name does. An edit that
// some input has no object for is no row there.
static bool linker_row_wanted(const LinkerSettings* settings, uint32_t row)
{
    bool wanted;
    if (linker_is_relink(row))
    {
        wanted = (linker_row_edit(row)->nowhere & (1u << linker_row_edited(row))) == 0u && (linker_wanted(settings, "daemon") || linker_wanted(settings, linker_row_name(row)));
    }
    else
    {
        wanted = linker_wanted(settings, linker_row_input(row)) || linker_wanted(settings, linker_row_name(row));
    }
    return wanted;
}

// Ends unless the selection names inputs, `daemon` or rows that there are, each once.
static void linker_expect_only(const char* only)
{
    const LinkerSettings all = { .only = "all" };
    const char* names[BUSTER_LINKER_INPUTS + 1u + BUSTER_LINKER_ROWS];
    size_t count = 0u;
    for (; count < BUSTER_LINKER_INPUTS; count += 1u)
    {
        names[count] = linker_inputs[count].name;
    }
    names[count] = "daemon";
    count += 1u;
    for (uint32_t row = 0u; row < BUSTER_LINKER_ROWS; row += 1u)
    {
        if (linker_row_wanted(&all, row))
        {
            names[count] = linker_row_name(row);
            count += 1u;
        }
    }
    const char* const wrong = wfs_misnamed(only, names, count);
    if (wrong != NULL)
    {
        wfb_corpora_die("'%s' in '%s' is no input or row, or there twice (docs/commands/linker-comparison.md)", wrong, only);
    }
}

static LinkerSettings linker_settings(const char* directory)
{
    FILE* file = fopen(wfb_text("%s/manifest", directory), "r");
    char only[512] = "";
    char base[64] = "";
    char head[64] = "";
    char* identity = wfb_corpora_ask(wfb_text("sha256sum < '%s/manifest' | cut -c1-16", directory));
    if (file == NULL || fscanf(file, "%511s %63s %63s", only, base, head) != 3 || strlen(identity) != 16u)
    {
        wfb_corpora_die("%s has no manifest: run --linker build first", directory);
    }
    fclose(file);
    linker_expect_only(only);
    LinkerSettings settings = { .only = wfb_text("%s", only), .base = wfb_text("%s", base), .head = wfb_text("%s", head), .identity = identity, .equal = access(wfb_text("%s/equal", directory), F_OK) == 0 };
    linker_take_inputs(&settings, directory);
    return settings;
}

// Whether a wanted row links this input.
static bool linker_input_wanted(const LinkerSettings* settings, const char* input)
{
    bool wanted = false;
    for (uint32_t row = 0u; !wanted && row < BUSTER_LINKER_ROWS; row += 1u)
    {
        wanted = strcmp(linker_row_input(row), input) == 0 && linker_row_wanted(settings, row);
    }
    return wanted;
}

// ---------------------------------------------------------------------------
// The generated programs
// ---------------------------------------------------------------------------

static uint64_t linker_random(uint64_t* state)
{
    *state += UINT64_C(0x9e3779b97f4a7c15);
    uint64_t z = *state;
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

static uint32_t linker_below(uint64_t* state, uint32_t count)
{
    return (uint32_t)(linker_random(state) % count);
}

static FILE* linker_create(const char* path)
{
    FILE* file = fopen(path, "w");
    if (file == NULL)
    {
        wfb_corpora_die("can't write %s", path);
    }
    return file;
}

static void linker_close(FILE* file, const char* path)
{
    const bool good = ferror(file) == 0;
    if (fclose(file) != 0 || !good)
    {
        wfb_corpora_die("can't write %s", path);
    }
}

#define BUSTER_LINKER_C_UNITS 512u
#define BUSTER_LINKER_C_FUNCTIONS 200u
#define BUSTER_LINKER_C_GLOBALS 8u

// 512 C units of 200 functions with calls into other units, extern data, tables of function pointers, string literals and
// libc. main calls f_0_0(argc - 1), which takes no branch for no arguments, so the program can be run
// (buster-performance, linker-comparison-2026-12-06, synth.py).
static void linker_generate_c(const char* directory)
{
    static const char* const words[4] = { "alpha", "beta", "gamma", "delta" };
    uint64_t random = 12345u;
    for (uint32_t f = 0u; f < BUSTER_LINKER_C_UNITS; f += 1u)
    {
        const char* path = wfb_text("%s/s%u.c", directory, f);
        FILE* file = linker_create(path);
        fputs("#include <stdio.h>\n#include <string.h>\n", file);
        for (uint32_t g = 0u; g < BUSTER_LINKER_C_GLOBALS; g += 1u)
        {
            fprintf(file, "long g_%u_%u;\n", f, g);
        }
        fprintf(file, "static int (*table_%u[4])(int);\n", f);
        for (uint32_t i = 0u; i < BUSTER_LINKER_C_FUNCTIONS; i += 1u)
        {
            uint32_t callee[3][2];
            uint32_t data[2][2];
            for (uint32_t c = 0u; c < 3u; c += 1u)
            {
                callee[c][0] = linker_below(&random, BUSTER_LINKER_C_UNITS);
                callee[c][1] = linker_below(&random, BUSTER_LINKER_C_FUNCTIONS);
                fprintf(file, "int f_%u_%u(int);\n", callee[c][0], callee[c][1]);
            }
            for (uint32_t d = 0u; d < 2u; d += 1u)
            {
                data[d][0] = linker_below(&random, BUSTER_LINKER_C_UNITS);
                data[d][1] = linker_below(&random, BUSTER_LINKER_C_GLOBALS);
                fprintf(file, "extern long g_%u_%u;\n", data[d][0], data[d][1]);
            }
            const uint32_t k = 1u + linker_below(&random, 999u);
            fprintf(file, "int f_%u_%u(int x)\n{\n    int acc = x;\n    for (int i = 0; i < (x & 7); i++) acc = acc * %u + i;\n", f, i, k);
            fprintf(file, "    if (acc & 1) acc += f_%u_%u(acc >> 1);\n    if (acc & 2) acc ^= f_%u_%u(acc + 3);\n", callee[0][0], callee[0][1], callee[1][0], callee[1][1]);
            fprintf(file, "    acc += (int)g_%u_%u;\n    g_%u_%u += acc;\n", data[0][0], data[0][1], data[1][0], data[1][1]);
            fprintf(file, "    if (acc == %u) printf(\"f_%u_%u %%d %%s\\n\", acc, \"%s\");\n", k * 7u + 12345u, f, i, words[linker_below(&random, 4u)]);
            fprintf(file, "    if (acc & 4) acc += table_%u[acc & 3](acc);\n", f);
            fprintf(file, "    if (acc & 8) { char buf[32]; memset(buf, acc, sizeof(buf)); acc += buf[x & 31]; }\n");
            fprintf(file, "    return acc + ((acc & 16) ? f_%u_%u(acc) : 0);\n}\n", callee[2][0], callee[2][1]);
        }
        fprintf(file, "static int (*table_%u[4])(int) = { f_%u_%u, f_%u_%u, f_%u_%u, f_%u_%u };\n", f, f, linker_below(&random, BUSTER_LINKER_C_FUNCTIONS), f,
                linker_below(&random, BUSTER_LINKER_C_FUNCTIONS), f, linker_below(&random, BUSTER_LINKER_C_FUNCTIONS), f, linker_below(&random, BUSTER_LINKER_C_FUNCTIONS));
        linker_close(file, path);
    }
    const char* path = wfb_text("%s/main.c", directory);
    FILE* file = linker_create(path);
    fputs("#include <stdio.h>\nint f_0_0(int);\nint main(int argc, char** argv)\n{\n    (void)argv;\n    printf(\"%d\\n\", f_0_0(argc - 1));\n    return 0;\n}\n", file);
    linker_close(file, path);
}

#define BUSTER_LINKER_CXX_UNITS 128u
#define BUSTER_LINKER_CXX_FUNCTIONS 40u
#define BUSTER_LINKER_CXX_TEMPLATES 64u

static const char linker_cxx_header[] =
    "#pragma once\n#include <algorithm>\n#include <cstdio>\n#include <functional>\n#include <map>\n#include <memory>\n#include <numeric>\n"
    "#include <stdexcept>\n#include <string>\n#include <unordered_map>\n#include <vector>\nnamespace synth {\n"
    "struct Shape { virtual ~Shape() = default; virtual long area(long x) const = 0; virtual std::string name() const = 0; };\n"
    "template <int K> struct Record { long a = K; long b = K * 3; std::string label = std::to_string(K);\n"
    "    bool operator<(const Record& other) const { return a < other.a || (a == other.a && b < other.b); } };\n"
    "template <int K> struct Box final : Shape {\n    long side = K + 1;\n    long area(long x) const override { return side * side + x * K; }\n"
    "    std::string name() const override { return \"box\" + std::to_string(K); } };\n"
    "template <int K> long fold(const std::vector<Record<K>>& records)\n"
    "{ return std::accumulate(records.begin(), records.end(), 0L, [](long acc, const Record<K>& r) { return acc + r.a * r.b; }); }\n"
    "template <int K> long sort_and_sum(std::vector<Record<K>> records)\n"
    "{ std::sort(records.begin(), records.end()); return fold<K>(records) + (long)records.size(); }\n"
    "template <int K> long count_words(const std::map<std::string, Record<K>>& table, const std::string& key)\n"
    "{ auto it = table.find(key); return it == table.end() ? -1 : it->second.a; }\n"
    "template <int K> long shapes(long x)\n"
    "{ std::vector<std::unique_ptr<Shape>> list; for (int i = 0; i < (int)(x & 3) + 1; ++i) list.push_back(std::make_unique<Box<K>>());\n"
    "  long total = 0; for (const auto& s : list) total += s->area(x) + (long)s->name().size(); return total; }\n"
    "template <int K> long hashed(long x)\n"
    "{ std::unordered_map<long, std::string> m; for (long i = 0; i < (x & 7) + 2; ++i) m.emplace(i * K, std::to_string(i));\n"
    "  return (long)m.size() + (long)m[K].size(); }\n"
    "struct SynthError : std::runtime_error { long code; SynthError(const std::string& what, long c) : std::runtime_error(what), code(c) {} };\n}\n";

// 128 C++ units of 40 functions over 64 templates, so that the same COMDAT groups recur in every object, with exceptions
// and virtual classes (the same record, synth_cpp.py).
static void linker_generate_cxx(const char* directory)
{
    uint64_t random = 4242u;
    const char* header = wfb_text("%s/synth.hpp", directory);
    FILE* file = linker_create(header);
    fputs(linker_cxx_header, file);
    linker_close(file, header);
    for (uint32_t f = 0u; f < BUSTER_LINKER_CXX_UNITS; f += 1u)
    {
        const char* path = wfb_text("%s/u%u.cpp", directory, f);
        file = linker_create(path);
        fputs("#include \"synth.hpp\"\n", file);
        for (uint32_t i = 0u; i < BUSTER_LINKER_CXX_FUNCTIONS; i += 1u)
        {
            uint32_t callee[3][2];
            uint32_t template_of[3];
            for (uint32_t c = 0u; c < 3u; c += 1u)
            {
                callee[c][0] = linker_below(&random, BUSTER_LINKER_CXX_UNITS);
                callee[c][1] = linker_below(&random, BUSTER_LINKER_CXX_FUNCTIONS);
                template_of[c] = linker_below(&random, BUSTER_LINKER_CXX_TEMPLATES);
                fprintf(file, "namespace u%u { long f%u(long x); }\n", callee[c][0], callee[c][1]);
            }
            const uint32_t k = 1u + linker_below(&random, 999u);
            fprintf(file, "namespace u%u {\nlong f%u(long x)\n{\n    if (x <= 0) return 0;\n    long acc = x;\n", f, i);
            fprintf(file, "    std::vector<synth::Record<%u>> records((size_t)(x & 3) + 1);\n    acc += synth::sort_and_sum<%u>(records);\n", template_of[0], template_of[0]);
            fprintf(file, "    if (acc & 1) acc += u%u::f%u(x - 1);\n    if (acc & 2) acc ^= synth::shapes<%u>(acc);\n", callee[0][0], callee[0][1], template_of[1]);
            fprintf(file, "    if (acc & 4) acc += synth::hashed<%u>(acc);\n    if (acc & 8)\n    {\n", template_of[2]);
            fprintf(file, "        std::map<std::string, synth::Record<%u>> table;\n        table[\"k%u\"] = synth::Record<%u>();\n", template_of[1], k, template_of[1]);
            fprintf(file, "        acc += synth::count_words<%u>(table, \"k%u\");\n    }\n    if (acc == %u)\n    {\n", template_of[1], k, k * 7u + 12345u);
            fprintf(file, "        try\n        {\n            throw synth::SynthError(\"f%u_%u\", acc);\n        }\n        catch (const synth::SynthError& error)\n", f, i);
            fprintf(file, "        {\n            std::printf(\"%%s %%ld\\n\", error.what(), error.code);\n        }\n    }\n");
            fprintf(file, "    std::function<long(long)> next = [](long v) { return u%u::f%u(v); };\n    if (acc & 16) acc += next(x - 1);\n", callee[1][0], callee[1][1]);
            fprintf(file, "    return acc + ((acc & 32) ? u%u::f%u(x - 1) : 0);\n}\n}\n", callee[2][0], callee[2][1]);
        }
        linker_close(file, path);
    }
    const char* path = wfb_text("%s/main.cpp", directory);
    file = linker_create(path);
    fputs("#include \"synth.hpp\"\nnamespace u0 { long f0(long x); }\nint main(int argc, char** argv)\n{\n    (void)argv;\n"
          "    long total = u0::f0(argc - 1) + synth::shapes<1>(2) + synth::hashed<2>(3) + synth::sort_and_sum<3>(std::vector<synth::Record<3>>(4));\n"
          "    try\n    {\n        throw synth::SynthError(\"main\", 7);\n    }\n    catch (const std::exception& error)\n    {\n"
          "        total += (long)std::string(error.what()).size();\n    }\n    std::printf(\"%ld\\n\", total);\n    return 0;\n}\n",
          file);
    linker_close(file, path);
}

// ---------------------------------------------------------------------------
// The inputs on the timing machine
// ---------------------------------------------------------------------------

// Everything is compiled there, by its clang and for its C library, so the directory is named by the sources, the commands
// and these.
static const char* linker_inputs_directory(const char* here)
{
    const char* made_of = wfb_corpora_ask(wfb_text("{ cat '%s/sources.sha256'; clang --version | head -1; ldd --version | head -1; } | sha256sum | cut -c1-16", here));
    const char* place = wfb_corpora_setting("BUSTER_LINKER_INPUTS", wfb_text("%s/buster-fast-bench/linker-inputs", getenv("HOME")));
    return wfb_text("%s/%s", place, made_of);
}

// Makes the wanted inputs that aren't there, as far as a hold's time goes. True when all of them were there before, since a
// hold that has made one times nothing. An input's directory has the hashes of its objects in `complete`, written last, and
// they are checked in every hold.
static bool linker_ready(const char* here, const char* inputs, const LinkerSettings* settings, uint64_t start)
{
    bool ready = true;
    for (size_t i = 0u; i < BUSTER_LINKER_INPUTS; i += 1u)
    {
        const LinkerInput* input = &linker_inputs[i];
        const char* directory = wfb_text("%s/%s", inputs, input->directory);
        const char* line = wfb_text("%s/%s.line", inputs, input->name);
        const char* make = input->make;
        for (size_t other = 0u; make == NULL && other < i; other += 1u)
        {
            make = strcmp(linker_inputs[other].directory, input->directory) == 0 ? linker_inputs[other].make : NULL;
        }
        if (linker_input_wanted(settings, input->name))
        {
            bool there = access(wfb_text("%s/complete", directory), R_OK) == 0;
            ready = ready && there;
            if (there)
            {
                wfs_expect(wfs_shell("cd '%s' && sha256sum -c --quiet complete", directory), wfb_text("checking the objects of %s", input->name));
            }
            else if (wfb_now_ns() - start < BUSTER_LINKER_MAKE_NS)
            {
                const uint64_t before = wfb_now_ns();
                wfs_expect(wfs_shell("cd '%s' && sha256sum -c --quiet sources.sha256", here), "checking the inputs' sources");
                wfs_expect(wfs_shell("export S='%s/sources' && rm -rf '%s' && mkdir -p '%s' && cd '%s' && (%s) && find . -name '*.[oa]' -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > hashes && "
                                     "test -s hashes && mv hashes complete",
                                     here, directory, directory, directory, make),
                           wfb_text("making %s", input->directory));
                printf("linker: made %s in %.1f s\n", input->directory, 1e-9 * (double)(wfb_now_ns() - before));
                there = true;
            }
            if (there && access(line, R_OK) != 0)
            {
                // The words of the last command that clang prints, each in quotes. Its first is clang's linker, which each
                // buster-ld takes the place of.
                wfs_expect(wfs_shell("cd '%s' && %s -### -o @OUT@ 2>&1 | grep '^ \"' | tail -1 | sed 's/^ \"//; s/\"$//; s/\" \"/\\n/g' | sed 1d > '%s.part' && grep -qx @OUT@ '%s.part' && mv '%s.part' '%s'",
                                     inputs, input->link, line, line, line, line),
                           wfb_text("reading the link of %s", input->name));
            }
        }
    }
    return ready;
}

// What the wanted inputs link: 16 digits of a hash over their objects' hashes, which linker_ready has just checked, their link
// lines, the objects of the system in those, and the system's libraries. Each has to be there: with one that is missing or
// can't be read this is an empty text. So no command's result is hidden in front of a pipe.
static char* linker_identity(const char* inputs, const LinkerSettings* settings)
{
    const char* files = "";
    for (size_t i = 0u; i < BUSTER_LINKER_INPUTS; i += 1u)
    {
        const LinkerInput* input = &linker_inputs[i];
        files = linker_input_wanted(settings, input->name) ? wfb_text("%s %s/complete %s.line", files, input->directory, input->name) : files;
    }
    return wfb_corpora_ask(wfb_text("cd '%s' && cat %s > identity.part && { grep -h '^/.*\\.o$' %s > identity.objects || [ $? = 1 ]; } && sort -u -o identity.objects identity.objects && "
                                    "xargs -r sha256sum < identity.objects >> identity.part && "
                                    "for l in libc.a libc_nonshared.a libc.so.6 libm.so.6 libdl.so.2 ld-linux-x86-64.so.2 libgcc.a libgcc_eh.a libgcc_s.so.1 libstdc++.so.6; "
                                    "do f=$(clang -print-file-name=$l) && sha256sum \"$f\" >> identity.part || exit 1; done && sha256sum identity.part > identity.sum && cut -c1-16 identity.sum",
                                    inputs, files, files));
}

static WfbWords linker_line(const char* inputs, const char* name)
{
    WfbWords words = { 0 };
    FILE* file = fopen(wfb_text("%s/%s.line", inputs, name), "r");
    char* line = NULL;
    size_t capacity = 0u;
    while (file != NULL && getline(&line, &capacity, file) > 0)
    {
        line[strcspn(line, "\n")] = '\0';
        wfb_word(&words, wfb_text("%s", line));
    }
    free(line);
    if (file == NULL || words.count == 0u)
    {
        wfb_corpora_die("no link line of %s", name);
    }
    fclose(file);
    return words;
}

// ---------------------------------------------------------------------------
// The rows and their samples
// ---------------------------------------------------------------------------

// A part of the work: the `attempt`th hold of a row.
typedef struct LinkerCell LinkerCell;
struct LinkerCell
{
    uint32_t row;
    uint32_t attempt;
    bool left;
};

static const char* linker_cell_name(LinkerCell cell)
{
    return wfb_text("%s-%u", linker_row_name(cell.row), cell.attempt);
}

// The last line of a cell's samples, written once its run has ended well.
static const char* linker_receipt(const LinkerSettings* settings, LinkerCell cell, uint32_t rounds)
{
    return wfb_text("complete linker=%s inputs=%s cell=%s rounds=%u", settings->identity, settings->linked, linker_cell_name(cell), rounds);
}

typedef struct LinkerInterval LinkerInterval;
struct LinkerInterval
{
    double middle;
    double lower;
    double upper;
    uint32_t blocks; // of linker_rounds, how many independent ones it had
};

// The middle of `values`, the logarithms of ratios or times, which it sorts: the mean without the lowest and the highest fifth, and
// its 95% interval from their winsorized variance (Tukey and McLaughlin). A disturbed round changes it as little as the median,
// and on the default lanes a quarter fewer rounds are as exact (#6322).
static LinkerInterval linker_interval(double* values, uint32_t count)
{
    LinkerInterval interval = { .middle = exp(values[0]), .lower = 0.0, .upper = INFINITY };
    if (count > 1u)
    {
        qsort(values, count, sizeof(double), wfb_cmp_double);
        const uint32_t cut = count / 5u;
        const uint32_t left = count - 2u * cut;
        const double lowest = values[cut];
        const double highest = values[count - 1u - cut];
        double sum = 0.0;
        for (uint32_t i = cut; i < cut + left; i += 1u)
        {
            sum += values[i];
        }
        // As if each value that was cut were the nearest one that is left.
        const double mean = (sum + (double)cut * (lowest + highest)) / (double)count;
        double squares = (double)cut * ((lowest - mean) * (lowest - mean) + (highest - mean) * (highest - mean));
        for (uint32_t i = cut; i < cut + left; i += 1u)
        {
            squares += (values[i] - mean) * (values[i] - mean);
        }
        // Student's t for left - 1 degrees of freedom, within 0.5% from five on.
        const double freedom = (double)(left - 1u);
        const double reach = (1.96 + 2.4 / freedom + 3.0 / (freedom * freedom)) * sqrt(squares / (double)(count - 1u)) * sqrt((double)count) / (double)left;
        interval.middle = exp(sum / (double)left);
        interval.lower = exp(sum / (double)left - reach);
        interval.upper = exp(sum / (double)left + reach);
    }
    return interval;
}

// What main and the head wrote, the harmless first: the same file, programs that do the same, some that nobody runs, or
// programs that don't do the same.
typedef enum LinkerOutputs
{
    LINKER_SAME_FILE,
    LINKER_SAME_BEHAVIOUR,
    LINKER_OTHER_BYTES,
    LINKER_STRING_ALONE, // a relink that patched a string which grew: other bytes than a fresh link's, and the string is right
    LINKER_UNCHECKED,    // a comparison that should have been made wasn't
    LINKER_WRONG,
    LINKER_OUTPUTS,
} LinkerOutputs;

static const char* const linker_output_texts[LINKER_OUTPUTS] = {
    "the same", "other bytes, runs the same", "other bytes", "only the string checked", "**not checked**", "other bytes, **runs differently**",
};

// The samples of a row, of all its holds one after another. A link's round has each build at four places of its code, twice. A
// relink's has four daemons of its own, two of each build, and a daemon's time is the middle one of its relinks'.
typedef struct LinkerRow LinkerRow;
struct LinkerRow
{
    double times[BUSTER_LINKER_RUNS][BUSTER_LINKER_SAMPLES]; // nanoseconds
    uint32_t places;                                         // of each arm: 4, or 1 for a relink
    uint32_t block;                                          // the rounds that share their files, so that they may depend on each other
    uint32_t ways;                                           // a relink's, linker_ways
    uint32_t rounds;
    uint32_t ends[BUSTER_LINKER_TRIES];    // the rounds up to and with each hold
    LinkerOutputs outputs;                 // the worst of its holds
    uint32_t patched[BUSTER_LINKER_ARMS][2]; // how often an arm's daemons patched the output for the edit there, and for the one back
    uint32_t nothing;                      // holds that found no object which main's daemon treats as the edit wants it
    bool complete;                         // it has the holds that every row needs
    bool noisy;                            // linker_is_noisy, as linker_read finds it
};

// A daemon's time: the middle of its relinks', without the shortest fifth and the longest.
static double linker_daemon_time(const unsigned long long wall_ns[BUSTER_LINKER_RELINKS], uint32_t relinks)
{
    double logs[BUSTER_LINKER_RELINKS];
    for (uint32_t i = 0u; i < relinks; i += 1u)
    {
        logs[i] = log((double)wall_ns[i]);
    }
    return linker_interval(logs, relinks).middle;
}

// One daemon's line: a round's relinks, `relinks` of them. The first relink isn't among them, but its path is.
static void linker_write_daemon(char line[512], const unsigned head[5], const unsigned long long wall_ns[BUSTER_LINKER_RELINKS], uint32_t relinks)
{
    int length = snprintf(line, 512u, BUSTER_LINKER_DAEMON, head[0], head[1], head[2], head[3], head[4]);
    for (uint32_t i = 0u; i < relinks; i += 1u)
    {
        length += snprintf(line + length, 512u - (size_t)length, "%s%llu", i != 0u ? "," : "", wall_ns[i]);
    }
}

// Reads such a line, and says whether it is one.
static bool linker_parse_daemon(const char* line, unsigned head[5], unsigned long long wall_ns[BUSTER_LINKER_RELINKS], uint32_t relinks)
{
    int start = 0;
    bool good = sscanf(line, BUSTER_LINKER_DAEMON "%n", &head[0], &head[1], &head[2], &head[3], &head[4], &start) == 5 && start > 0;
    const char* at = line + start;
    for (uint32_t i = 0u; good && i < relinks; i += 1u)
    {
        char* end = NULL;
        wall_ns[i] = strtoull(at, &end, 10);
        good = end != at && *end == (i + 1u < relinks ? ',' : '\0');
        at = end + 1;
    }
    return good;
}

_Static_assert(BUSTER_LINKER_ARMS == 4u, "linker_read_line's mask has room for four daemons and their sets of files");

// One line of a cell's samples and the round after it: false if it isn't one that may stand there. A relink's daemon has all its
// relinks in one line, and then its path.
static bool linker_read_line(LinkerRow* row, const char* line, uint32_t* seen, uint32_t* mask, uint32_t* outputs)
{
    const uint32_t runs = BUSTER_LINKER_ARMS * row->places;
    const bool relink = row->places == 1u;
    bool good = true;
    unsigned round = 0u;
    unsigned run = 0u;
    unsigned head[5] = { 0u };
    unsigned long long wall_ns[BUSTER_LINKER_RELINKS] = { 0 };
    const uint32_t relinks = 2u * row->ways - 1u;
    const bool link = !relink && sscanf(line, BUSTER_LINKER_SAMPLE, &round, &run, &wall_ns[0]) == 3;
    const bool daemon = relink && linker_parse_daemon(line, head, wall_ns, relinks);
    if (daemon)
    {
        round = head[0];
        run = head[1];
    }
    const unsigned files = head[2];
    const unsigned patched[2] = { head[3], head[4] };
    // As the harness writes it, so with nothing behind it and no number in another form.
    char again[512] = "";
    if (link)
    {
        snprintf(again, sizeof(again), BUSTER_LINKER_SAMPLE, round, run, wall_ns[0]);
    }
    else if (daemon)
    {
        linker_write_daemon(again, head, wall_ns, relinks);
    }
    if ((link || daemon) && strcmp(line, again) == 0)
    {
        // The low bits have the round's runs and sets of files. Those above have which daemon had which set in this block of rounds.
        const uint32_t dealt = relink && *seen % (runs * BUSTER_LINKER_ARMS) != 0u ? *mask >> 8 << 8 : 0u;
        *mask = *seen % runs == 0u ? dealt : *mask;
        good = *outputs == 0u && run < runs && (*mask & (1u << run)) == 0u && patched[0] <= row->ways && patched[1] <= row->ways && round == *seen / runs && row->rounds + round < BUSTER_LINKER_SAMPLES;
        // Each daemon of a round has a set of files of its own, and in a block of four rounds each has each set once. One that kept its
        // set would favour a build, which the interval doesn't show.
        const uint32_t set = relink && files < BUSTER_LINKER_ARMS && run < runs ? 1u << (runs + files) | 1u << (8u + BUSTER_LINKER_ARMS * run + files) : 0u;
        good = good && (!relink || (set != 0u && (*mask & set) == 0u));
        for (uint32_t i = 0u; good && i < (relink ? relinks : 1u); i += 1u)
        {
            good = wall_ns[i] != 0u;
        }
        if (good)
        {
            *mask |= 1u << run | set;
            *seen += 1u;
            row->times[run][row->rounds + round] = relink ? linker_daemon_time(wall_ns, relinks) : (double)wall_ns[0];
            row->patched[run / row->places][0] += patched[0];
            row->patched[run / row->places][1] += patched[1];
        }
    }
    else if (sscanf(line, "outputs kind=%u", &run) == 1 && strcmp(line, wfb_text("outputs kind=%u", run)) == 0)
    {
        good = run < LINKER_OUTPUTS;
        row->outputs = good && run > row->outputs ? (LinkerOutputs)run : row->outputs;
        *outputs += 1u;
    }
    else if (relink && strcmp(line, "nothing") == 0)
    {
        row->nothing += 1u;
    }
    else
    {
        good = false;
    }
    return good;
}

// Adds a cell's samples if they are whole: every run of every round once, round after round, what the builds wrote, and last
// the receipt with the count of the rounds. A relink's may instead say that it found no object, and has no round then.
static bool linker_read(LinkerRow* row, const char* directory, const LinkerSettings* settings, LinkerCell cell)
{
    FILE* file = fopen(wfb_text("%s/raw/%s.raw", directory, linker_cell_name(cell)), "r");
    const LinkerOutputs worst = row->outputs;
    const uint32_t nothing_before = row->nothing;
    uint32_t patched_before[BUSTER_LINKER_ARMS][2];
    memcpy(patched_before, row->patched, sizeof(patched_before));
    row->places = linker_is_relink(cell.row) ? 1u : BUSTER_LINKER_PLACES;
    row->block = linker_block(cell.row);
    row->ways = linker_ways(cell.row);
    row->noisy = linker_is_noisy(cell.row);
    const uint32_t runs = BUSTER_LINKER_ARMS * row->places;
    char line[512] = "";
    bool whole = file != NULL;
    uint32_t seen = 0u;
    uint32_t mask = 0u;
    uint32_t outputs = 0u;
    bool ended = false;
    while (whole && fgets(line, sizeof(line), file) != NULL)
    {
        const size_t length = strcspn(line, "\n");
        whole = line[length] == '\n' && !ended;
        line[length] = '\0';
        ended = whole && strncmp(line, "complete ", 9u) == 0 && strcmp(line, linker_receipt(settings, cell, seen / runs)) == 0;
        whole = whole && (ended || linker_read_line(row, line, &seen, &mask, &outputs));
    }
    whole = whole && ended && ferror(file) == 0;
    const uint32_t rounds = seen / runs;
    const bool nothing = row->nothing == nothing_before + 1u && seen == 0u && outputs == 0u;
    const bool dealt = !linker_is_relink(cell.row) || rounds % BUSTER_LINKER_ARMS == 0u;
    whole = whole && (nothing || (row->nothing == nothing_before && seen % runs == 0u && dealt && rounds >= BUSTER_LINKER_LEAST && outputs == 1u));
    if (whole)
    {
        row->rounds += rounds;
    }
    else
    {
        row->outputs = worst;
        row->nothing = nothing_before;
        memcpy(row->patched, patched_before, sizeof(patched_before));
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return whole;
}

// What a row can say: the head's ratio to main, each build's second run to its first, which has to be 1, and both times.
typedef enum LinkerAsk
{
    LINKER_HEAD,
    LINKER_MAIN_AGAIN,
    LINKER_HEAD_AGAIN,
    LINKER_MAIN_TIME, // in milliseconds
    LINKER_HEAD_TIME,
} LinkerAsk;

// The logarithm of the time of an arm's places in a round, their geometric mean.
static double linker_round_log(const LinkerRow* row, uint32_t arm, uint32_t round)
{
    double sum = 0.0;
    for (uint32_t place = 0u; place < row->places; place += 1u)
    {
        sum += log(row->times[arm * row->places + place][round]);
    }
    return sum / row->places;
}

// Where the block of rounds ends that starts at `first`. A hold's last one takes the rounds that are left over.
static uint32_t linker_block_end(const LinkerRow* row, uint32_t first, uint32_t end)
{
    uint32_t hold = end;
    for (uint32_t i = 0u; i < BUSTER_LINKER_TRIES; i += 1u)
    {
        hold = row->ends[i] > first && row->ends[i] < hold ? row->ends[i] : hold;
    }
    return hold - first >= 2u * row->block ? first + row->block : hold;
}

// An interval that holds the other one too. Each stands around a middle of its own, that of the rounds, of the blocks or of the holds.
// They differ, since holds have different numbers of rounds, and moving one to another's middle would make it say what it doesn't.
static LinkerInterval linker_span(LinkerInterval interval, LinkerInterval other)
{
    interval.lower = fmin(interval.lower, other.lower);
    interval.upper = fmax(interval.upper, other.upper);
    return interval;
}

// The answer in the rounds from `first` to before `end`. Its interval spans two: one takes each round for a sample, the
// other each block of rounds that share their files. Rounds that depend on each other look more exact than they are, and few
// blocks alone say little about how they scatter. Both builds run twice in a round, so of two equal ones either could be
// the head: their difference is spread evenly around none, and what the trimming takes away on one side it also takes on the
// other.
static LinkerInterval linker_rounds(const LinkerRow* row, LinkerAsk ask, uint32_t first, uint32_t end)
{
    static double values[BUSTER_LINKER_SAMPLES];
    static double blocks[BUSTER_LINKER_SAMPLES];
    for (uint32_t round = first; round < end; round += 1u)
    {
        const double main[2] = { linker_round_log(row, 0u, round), linker_round_log(row, 2u, round) };
        const double head[2] = { linker_round_log(row, 1u, round), linker_round_log(row, 3u, round) };
        double value = 0.0;
        switch (ask)
        {
            case LINKER_HEAD:
                value = 0.5 * (head[0] + head[1]) - 0.5 * (main[0] + main[1]);
                break;
            case LINKER_MAIN_AGAIN:
                value = main[1] - main[0];
                break;
            case LINKER_HEAD_AGAIN:
                value = head[1] - head[0];
                break;
            case LINKER_MAIN_TIME:
                value = 0.5 * (main[0] + main[1]) - log(1e6);
                break;
            case LINKER_HEAD_TIME:
                value = 0.5 * (head[0] + head[1]) - log(1e6);
                break;
        }
        values[round - first] = value;
    }
    uint32_t count = 0u;
    for (uint32_t start = first; start < end; count += 1u)
    {
        const uint32_t next = linker_block_end(row, start, end);
        double block[2u * BUSTER_LINKER_MOST];
        memcpy(block, values + (start - first), (next - start) * sizeof(double));
        blocks[count] = log(linker_interval(block, next - start).middle);
        start = next;
    }
    LinkerInterval answer = linker_span(linker_interval(values, end - first), linker_interval(blocks, count));
    answer.blocks = count;
    return answer;
}

// The mean of the holds' own answers, each of which counts the same however many rounds it had, and its 95% interval by Student's t.
static LinkerInterval linker_holds(const double* means, uint32_t holds)
{
    static const double student[] = { 12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228, 2.201, 2.179, 2.160, 2.145, 2.131, 2.120, 2.110, 2.101, 2.093 }; // for 2 to 20 holds
    _Static_assert(sizeof(student) / sizeof(student[0]) == BUSTER_LINKER_TRIES - 1u, "a t for each number of holds from two on");
    double sum = 0.0;
    for (uint32_t hold = 0u; hold < holds; hold += 1u)
    {
        sum += means[hold];
    }
    const double mean = holds != 0u ? sum / holds : 0.0;
    LinkerInterval interval = { .middle = exp(mean), .lower = 0.0, .upper = INFINITY };
    if (holds > 1u)
    {
        double squares = 0.0;
        for (uint32_t hold = 0u; hold < holds; hold += 1u)
        {
            squares += (means[hold] - mean) * (means[hold] - mean);
        }
        const double reach = student[holds - 2u] * sqrt(squares / (holds - 1u) / holds);
        interval.lower = exp(mean - reach);
        interval.upper = exp(mean + reach);
    }
    return interval;
}

// The interval for a row that is looked at more than once.
static LinkerInterval linker_wider(LinkerInterval interval)
{
    interval.lower = interval.middle * pow(interval.lower / interval.middle, BUSTER_LINKER_WIDER);
    interval.upper = interval.middle * pow(interval.upper / interval.middle, BUSTER_LINKER_WIDER);
    return interval;
}

static LinkerInterval linker_ask(const LinkerRow* row, LinkerAsk ask)
{
    double means[BUSTER_LINKER_TRIES];
    uint32_t holds = 0u;
    uint32_t first = 0u;
    for (uint32_t hold = 0u; hold < BUSTER_LINKER_TRIES; hold += 1u)
    {
        if (row->ends[hold] > first)
        {
            means[holds] = log(linker_rounds(row, ask, first, row->ends[hold]).middle);
            holds += 1u;
            first = row->ends[hold];
        }
    }
    return linker_wider(linker_span(linker_rounds(row, ask, 0u, row->rounds), linker_holds(means, holds)));
}

static LinkerRow* linker_row_until(const char* directory, const LinkerSettings* settings, uint32_t which, uint32_t holds)
{
    LinkerRow* row = calloc(1u, sizeof(LinkerRow));
    if (row == NULL)
    {
        wfb_corpora_die("out of memory");
    }
    row->complete = true;
    for (uint32_t attempt = 0u; attempt < BUSTER_LINKER_TRIES; attempt += 1u)
    {
        const bool read = attempt < holds && linker_read(row, directory, settings, (LinkerCell){ .row = which, .attempt = attempt });
        row->complete = row->complete && (read || attempt >= BUSTER_LINKER_HOLDS);
        row->ends[attempt] = row->rounds;
    }
    return row;
}

static LinkerRow* linker_row(const char* directory, const LinkerSettings* settings, uint32_t which)
{
    return linker_row_until(directory, settings, which, BUSTER_LINKER_TRIES);
}

typedef enum LinkerVerdict
{
    LINKER_WITHIN,
    LINKER_OPEN,
    LINKER_OVER,
    LINKER_FAULT, // a wrong program, another path, or nothing to edit: no more holds change that
} LinkerVerdict;

static bool linker_level(LinkerInterval interval)
{
    return interval.lower <= 1.0 + BUSTER_LINKER_CONTROL && interval.upper >= 1.0 - BUSTER_LINKER_CONTROL;
}

// What the daemons did for an edit in one direction: every one of them, at every relink.
typedef enum LinkerPath
{
    LINKER_FULL,
    LINKER_PATCHED,
    LINKER_MIXED, // some of one, some of the other: then the times are of different work
} LinkerPath;

static LinkerPath linker_path(const LinkerRow* row, uint32_t arm, uint32_t direction)
{
    const uint32_t patched = row->patched[arm][direction];
    return patched == 0u ? LINKER_FULL : patched == row->ways * row->rounds ? LINKER_PATCHED : LINKER_MIXED;
}

// Whether all daemons of both builds did the same for the edit there, and all did the same for the one back.
static bool linker_same_path(const LinkerRow* row)
{
    bool same = true;
    for (uint32_t direction = 0u; direction < 2u; direction += 1u)
    {
        const LinkerPath first = linker_path(row, 0u, direction);
        for (uint32_t arm = 0u; arm < BUSTER_LINKER_ARMS; arm += 1u)
        {
            same = same && first != LINKER_MIXED && linker_path(row, arm, direction) == first;
        }
    }
    return same;
}

// The first that applies counts: a fault, then a control that isn't level or too few blocks, whatever the head reads, and only then
// the head's interval.
static LinkerVerdict linker_judge(bool fault, bool level, LinkerInterval head, double limit)
{
    LinkerVerdict verdict = head.upper <= limit ? LINKER_WITHIN : head.lower > limit ? LINKER_OVER : LINKER_OPEN;
    verdict = level && head.blocks >= BUSTER_LINKER_BLOCKS ? verdict : LINKER_OPEN;
    return fault ? LINKER_FAULT : verdict;
}

static double linker_limit(const LinkerRow* row)
{
    return row->noisy ? BUSTER_LINKER_NOISY_LIMIT : BUSTER_LINKER_LIMIT;
}

static LinkerVerdict linker_verdict(const LinkerRow* row)
{
    const bool level = linker_level(linker_ask(row, LINKER_MAIN_AGAIN)) && linker_level(linker_ask(row, LINKER_HEAD_AGAIN));
    return linker_judge(row->outputs >= LINKER_UNCHECKED || row->nothing != 0u || !linker_same_path(row), level, linker_ask(row, LINKER_HEAD), linker_limit(row));
}

// The noisy rows together: the sum of their answers' logarithms, the squares of how far each interval reaches to both sides, and the sum of
// their logarithms in each pass over the rows that all of them have.
typedef struct LinkerTogether LinkerTogether;
struct LinkerTogether
{
    uint32_t rows;
    uint32_t whole; // the rows that have a finite answer, and one in each of the passes
    double middles;
    double below;
    double above;
    double passes[BUSTER_LINKER_HOLDS];
};

static void linker_join(LinkerTogether* all, const LinkerRow* row)
{
    if (row->noisy)
    {
        const LinkerInterval head = linker_ask(row, LINKER_HEAD);
        const double middle = log(head.middle);
        bool whole = isfinite(middle) && isfinite(log(head.lower)) && isfinite(log(head.upper));
        all->rows += 1u;
        all->middles += middle;
        all->below += (log(head.lower) - middle) * (log(head.lower) - middle);
        all->above += (log(head.upper) - middle) * (log(head.upper) - middle);
        for (uint32_t pass = 0u; pass < BUSTER_LINKER_HOLDS; pass += 1u)
        {
            const uint32_t first = pass != 0u ? row->ends[pass - 1u] : 0u;
            const double here = row->ends[pass] > first ? log(linker_rounds(row, LINKER_HEAD, first, row->ends[pass]).middle) : NAN;
            whole = whole && isfinite(here);
            all->passes[pass] += here;
        }
        all->whole += whole ? 1u : 0u;
    }
}

// The geometric mean of the noisy rows' ratios. Its interval spans two. One takes the rows for independent of each other. The other takes
// each of the first five passes over the rows for a sample, the mean of all rows in it. A pass has holds of the lock of its own, but for one that ends it and
// begins the next. So this one also has what a hold did to all rows that were timed in it. It's judged once, but as wide as a row's. Only
// for rows that are all whole: fmin and fmax take the other number for one that isn't any, and would hide it.
static LinkerInterval linker_mean(const LinkerTogether* all)
{
    double means[BUSTER_LINKER_HOLDS];
    for (uint32_t pass = 0u; pass < BUSTER_LINKER_HOLDS; pass += 1u)
    {
        means[pass] = all->passes[pass] / all->rows;
    }
    const double middle = all->middles / all->rows;
    LinkerInterval mean = { .middle = exp(middle), .lower = exp(middle - sqrt(all->below) / all->rows), .upper = exp(middle + sqrt(all->above) / all->rows) };
    mean = linker_span(mean, linker_wider(linker_holds(means, BUSTER_LINKER_HOLDS)));
    mean.blocks = BUSTER_LINKER_BLOCKS;
    return mean;
}

// What a row shows about the comparison itself, by two builds whose difference is known (--linker qualify): equal ones, or a head
// with a delay that is over the row's limit. A pull request's row is only asked whether it's at most so much slower. An equal one has to lie
// within the limit on both sides, since one that reads 4% faster is as wrong as one that reads 4% slower.
typedef enum LinkerShows
{
    LINKER_RIGHT,     // equal builds within the limit on both sides, or a delay that was found
    LINKER_UNDECIDED, // more holds may tell
    LINKER_FAILED,    // equal builds wholly outside the limit, a delay that was missed, or a fault
} LinkerShows;

static LinkerShows linker_shows(LinkerVerdict verdict, LinkerInterval head, bool equal, double limit)
{
    LinkerShows shows = verdict == LINKER_OVER ? LINKER_RIGHT : verdict == LINKER_OPEN ? LINKER_UNDECIDED : LINKER_FAILED;
    if (equal && verdict != LINKER_FAULT && verdict != LINKER_OPEN)
    {
        shows = verdict == LINKER_OVER || head.upper < 2.0 - limit ? LINKER_FAILED : head.lower >= 2.0 - limit ? LINKER_RIGHT : LINKER_UNDECIDED;
    }
    return shows;
}

// Whether a row that has the holds which every row needs gets another one.
static bool linker_goes_on(const LinkerSettings* settings, const LinkerRow* row)
{
    const LinkerVerdict verdict = linker_verdict(row);
    return verdict == LINKER_OPEN || (settings->equal && linker_shows(verdict, linker_ask(row, LINKER_HEAD), true, linker_limit(row)) == LINKER_UNDECIDED);
}

// ---------------------------------------------------------------------------
// Timing whole links
// ---------------------------------------------------------------------------

// Moves this process to a set of CPUs, and makes sure that it is there.
static bool linker_pin(const cpu_set_t* set)
{
    cpu_set_t now;
    CPU_ZERO(&now);
    const bool moved = sched_setaffinity(0, sizeof(*set), set) == 0 && sched_getaffinity(0, sizeof(now), &now) == 0 && CPU_EQUAL(set, &now);
    if (!moved)
    {
        fprintf(stderr, "linker: can't take the %d CPUs that this link needs\n", CPU_COUNT(set));
    }
    return moved;
}

// The CPUs of the machine, all of which the default lanes may use: false where this process was started with fewer.
static bool linker_cpus(cpu_set_t* all)
{
    CPU_ZERO(all);
    const long online = sysconf(_SC_NPROCESSORS_ONLN);
    const bool whole = sched_getaffinity(0, sizeof(*all), all) == 0 && CPU_COUNT(all) == (int)online;
    if (!whole)
    {
        fprintf(stderr, "linker: this process may use %d of %ld CPUs, and the default lanes need all\n", CPU_COUNT(all), online);
    }
    return whole;
}

// The environment of a linker, a client or a daemon: this process's without any setting of Buster's, and with the socket if there is one. With
// BUSTER_LD_SOCKET set even a plain buster-ld asks the daemon there, so a stranger's would link for both builds and nothing would differ.
static char** linker_environment(const char* socket)
{
    size_t variables = 0u;
    while (environ[variables] != NULL)
    {
        variables += 1u;
    }
    char** const environment = calloc(variables + 2u, sizeof(char*));
    if (environment == NULL)
    {
        wfb_corpora_die("out of memory");
    }
    size_t count = 0u;
    for (size_t i = 0u; i < variables; i += 1u)
    {
        if (strncmp(environ[i], "BUSTER_", 7u) != 0)
        {
            environment[count] = environ[i];
            count += 1u;
        }
    }
    environment[count] = socket != NULL ? wfb_text("BUSTER_LD_SOCKET=%s", socket) : NULL;
    return environment;
}

// Whether a command ends with a failure, without a word.
static bool linker_fails(char* const* command, char* const* environment)
{
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, 1, 2);
    pid_t child = -1;
    int status = 0;
    const bool ended = posix_spawn(&child, command[0], &actions, NULL, command, environment) == 0 && waitpid(child, &status, 0) == child;
    posix_spawn_file_actions_destroy(&actions);
    return ended && WIFEXITED(status) && WEXITSTATUS(status) != 0;
}

// Runs a link from the inputs' directory, with its messages in the file LOG or nowhere, and gives its wall time from just before
// the spawn to its end; 0 when it fails, and then its messages follow from a second run. A link on one lane has CPU 2 for itself: meanwhile this
// process waits on another core.
static uint64_t linker_link(char* const* command, char* const* environment, const cpu_set_t* all, bool pinned, const char* log)
{
    cpu_set_t here = *all;
    cpu_set_t others = *all;
    if (pinned)
    {
        CPU_ZERO(&here);
        CPU_SET(BUSTER_LINKER_CPU, &here);
        CPU_CLR(BUSTER_LINKER_CPU, &others);
        CPU_CLR(BUSTER_LINKER_CPU + 8, &others);
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 1, log != NULL ? log : "/dev/null", O_WRONLY | (log != NULL ? O_CREAT | O_TRUNC : 0), 0644);
    posix_spawn_file_actions_adddup2(&actions, 1, 2);
    bool placed = linker_pin(&here);
    pid_t child = -1;
    const uint64_t begin = wfb_now_ns();
    const bool started = placed && posix_spawn(&child, command[0], &actions, NULL, command, environment) == 0;
    if (started && pinned)
    {
        placed = linker_pin(&others);
    }
    int status = -1;
    pid_t ended = -1;
    do
    {
        ended = started ? waitpid(child, &status, 0) : -1;
    }
    while (started && ended < 0 && errno == EINTR);
    const uint64_t end = wfb_now_ns();
    posix_spawn_file_actions_destroy(&actions);
    const bool linked = started && ended == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (placed && !linked)
    {
        fprintf(stderr, "linker: %s ended with status 0x%x; once more, with its messages:\n", command[0], (unsigned)status);
        if (posix_spawn(&child, command[0], NULL, NULL, command, environment) == 0)
        {
            (void)waitpid(child, &status, 0);
        }
    }
    return placed && linked ? end - begin : 0u;
}

static void linker_pause(int milliseconds)
{
    struct timespec left = { .tv_sec = milliseconds / 1000, .tv_nsec = milliseconds % 1000 * 1000000L };
    while (nanosleep(&left, &left) != 0 && errno == EINTR)
    {
    }
}

// A new order of `count` things.
static void linker_shuffle(uint32_t* order, uint32_t count, uint64_t* random)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const uint32_t other = linker_below(random, i + 1u);
        order[i] = order[other];
        order[other] = i;
    }
}

// The command of `binary` for a link line, with one more option or none. Its output's name is the word at `output`.
static WfbWords linker_command(const char* binary, const WfbWords* line, const char* option, size_t* output)
{
    WfbWords command = { 0 };
    wfb_word(&command, binary);
    if (option != NULL)
    {
        wfb_word(&command, option);
    }
    for (size_t i = 0u; i < line->count; i += 1u)
    {
        *output = strcmp(line->items[i], "@OUT@") == 0 ? command.count : *output;
        wfb_word(&command, line->items[i]);
    }
    return command;
}

// A new directory in memory for a cell's outputs, sockets and executables.
static const char* linker_room(const LinkerSettings* settings)
{
    const char* room = wfb_corpora_ask(wfb_text("d='/dev/shm/linker-%s' && rm -rf \"$d\" && mkdir -p \"$d\" && mktemp -d \"$d/XXXXXX\"", settings->identity));
    if (room[0] == '\0')
    {
        wfb_corpora_die("no room in /dev/shm");
    }
    return room;
}

// Makes the executables' copies anew, in a new order, so that each gets other pages than before.
static bool linker_copies(const char* here, char* const* copies, uint64_t* random)
{
    uint32_t order[BUSTER_LINKER_RUNS];
    linker_shuffle(order, BUSTER_LINKER_RUNS, random);
    for (uint32_t run = 0u; run < BUSTER_LINKER_RUNS; run += 1u)
    {
        (void)unlink(copies[run]);
    }
    bool good = true;
    for (uint32_t i = 0u; good && i < BUSTER_LINKER_RUNS; i += 1u)
    {
        const uint32_t run = order[i];
        good = wfb_copy_file(wfb_text("%s/%s/p%u/buster-ld", here, linker_arms[run / BUSTER_LINKER_PLACES], run % BUSTER_LINKER_PLACES), copies[run]);
    }
    return good;
}

static LinkerOutputs linker_outputs(const LinkerInput* input, const char* main_output, const char* head_output)
{
    LinkerOutputs outcome = LINKER_SAME_FILE;
    if (wfs_shell("cmp -s '%s' '%s'", main_output, head_output) != 0)
    {
        outcome = LINKER_OTHER_BYTES;
        if (input->run != NULL)
        {
            // The linker's helper may still have the output open for writing, which can't be executed then (#5055).
            linker_pause(200);
            const int status = wfs_shell("for f in '%s' '%s'; do { echo 'select 6*7, sqlite_version();' | timeout 20 \"$f\" %s; echo \"exit $?\"; } > \"$f.run\" 2>&1; done; cmp -s '%s.run' '%s.run'",
                                         main_output, head_output, input->run, main_output, head_output);
            outcome = status == 0 ? LINKER_SAME_BEHAVIOUR : LINKER_WRONG;
        }
    }
    return outcome;
}

// Whether a cell has timed enough: the head's interval is narrow, or its time LIMIT_NS is over.
static bool linker_enough(const LinkerRow* row, uint64_t start, uint64_t limit_ns)
{
    bool enough = row->rounds >= BUSTER_LINKER_LEAST && wfb_now_ns() - start > limit_ns;
    if (!enough && row->rounds >= BUSTER_LINKER_FEWEST && row->rounds % 20u == 0u)
    {
        const LinkerInterval head = linker_rounds(row, LINKER_HEAD, 0u, row->rounds);
        enough = 0.5 * (head.upper - head.lower) <= BUSTER_LINKER_NARROW;
    }
    return enough;
}

// Times a cell of whole links: rounds of all sixteen, each in a new order.
static int linker_time(const char* here, const char* inputs, const LinkerSettings* settings, LinkerCell cell, FILE* samples)
{
    const LinkerInput* input = &linker_inputs[cell.row / 2u];
    const WfbWords line = linker_line(inputs, input->name);
    const char* room = linker_room(settings);
    const bool one_lane = cell.row % 2u == 1u;
    bool good = chdir(inputs) == 0;
    char* copies[BUSTER_LINKER_RUNS];
    WfbWords commands[BUSTER_LINKER_RUNS];
    size_t outputs[BUSTER_LINKER_RUNS];
    for (uint32_t run = 0u; run < BUSTER_LINKER_RUNS; run += 1u)
    {
        copies[run] = wfb_text("%s/buster-ld-%02u", room, run);
        commands[run] = linker_command(copies[run], &line, one_lane ? "--lanes=1" : NULL, &outputs[run]);
    }
    char* files[BUSTER_LINKER_FILES];
    for (uint32_t i = 0u; i < BUSTER_LINKER_FILES; i += 1u)
    {
        files[i] = wfb_text("%s/output-%u", room, i);
    }
    cpu_set_t all;
    good = linker_cpus(&all) && good;
    LinkerRow* row = calloc(1u, sizeof(LinkerRow));
    good = good && row != NULL;
    uint64_t random = wfb_now_ns();
    const uint64_t start = wfb_now_ns();
    const uint64_t limit_ns = BUSTER_LINKER_CELL_NS;
    char** const environment = linker_environment(NULL);
    bool done = false;
    // Two rounds first that don't count: then every output has its pages.
    for (int round = -2; good && !done && round < (int)BUSTER_LINKER_ROUNDS; round += 1)
    {
        good = (round != -2 && round % (int)input->block != 0) || linker_copies(here, copies, &random);
        uint32_t order[BUSTER_LINKER_RUNS];
        linker_shuffle(order, BUSTER_LINKER_RUNS, &random);
        for (uint32_t slot = 0u; good && slot < BUSTER_LINKER_RUNS; slot += 1u)
        {
            const uint32_t run = order[slot];
            commands[run].items[outputs[run]] = files[slot % BUSTER_LINKER_FILES];
            const uint64_t wall_ns = linker_link(commands[run].items, environment, &all, one_lane, NULL);
            good = wall_ns != 0u;
            if (!good)
            {
                fprintf(stderr, "linker: the %s's buster-ld failed on %s\n", linker_arms[run / BUSTER_LINKER_PLACES], input->name);
            }
            else if (round >= 0)
            {
                row->times[run][round] = (double)wall_ns;
                fprintf(samples, BUSTER_LINKER_SAMPLE "\n", (unsigned)round, run, (unsigned long long)wall_ns);
            }
        }
        row->places = BUSTER_LINKER_PLACES;
        row->block = input->block;
        row->rounds = round >= 0 ? (uint32_t)round + 1u : 0u;
        done = linker_enough(row, start, limit_ns);
    }
    for (uint32_t arm = 0u; good && arm < 2u; arm += 1u)
    {
        const uint32_t run = arm * BUSTER_LINKER_PLACES;
        commands[run].items[outputs[run]] = files[arm];
        good = linker_link(commands[run].items, environment, &all, one_lane, NULL) != 0u;
    }
    if (good)
    {
        fprintf(samples, "outputs kind=%u\n", linker_outputs(input, files[0], files[1]));
        fprintf(samples, "%s\n", linker_receipt(settings, cell, row->rounds));
    }
    good = linker_pin(&all) && good;
    (void)wfs_shell("rm -rf '%s'", room);
    free(row);
    return good && chdir(here) == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// Relinks after an edit
// ---------------------------------------------------------------------------

typedef struct LinkerObject LinkerObject;
struct LinkerObject
{
    uint8_t* bytes;
    size_t size;
    const Elf64_Shdr* sections;
    uint32_t section_count;
    const char* names;
};

static bool linker_object(const char* path, LinkerObject* object)
{
    FILE* file = fopen(path, "rb");
    struct stat status;
    bool good = file != NULL && fstat(fileno(file), &status) == 0 && status.st_size > (off_t)sizeof(Elf64_Ehdr);
    *object = (LinkerObject){ 0 };
    if (good)
    {
        object->size = (size_t)status.st_size;
        object->bytes = malloc(object->size);
        good = object->bytes != NULL && fread(object->bytes, 1u, object->size, file) == object->size;
    }
    if (good)
    {
        const Elf64_Ehdr* header = (const Elf64_Ehdr*)(const void*)object->bytes;
        good = memcmp(header->e_ident, ELFMAG, SELFMAG) == 0 && header->e_shoff + (uint64_t)header->e_shnum * sizeof(Elf64_Shdr) <= object->size && header->e_shstrndx < header->e_shnum;
        object->sections = good ? (const Elf64_Shdr*)(const void*)(object->bytes + header->e_shoff) : NULL;
        object->section_count = good ? header->e_shnum : 0u;
        object->names = good ? (const char*)object->bytes + object->sections[header->e_shstrndx].sh_offset : NULL;
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return good;
}

static const char* linker_section_name(const LinkerObject* object, uint32_t section)
{
    return object->names + object->sections[section].sh_name;
}

static bool linker_strings(const LinkerObject* object, uint32_t section)
{
    const Elf64_Shdr* s = &object->sections[section];
    return strcmp(linker_section_name(object, section), ".rodata.str1.1") == 0 && (s->sh_flags & (SHF_MERGE | SHF_STRINGS)) == (SHF_MERGE | SHF_STRINGS) && s->sh_size != 0u;
}

// In how many of a link's objects each string stands, by its hash.
typedef struct LinkerStrings LinkerStrings;
struct LinkerStrings
{
    uint64_t* hashes;
    uint32_t* objects; // the last one that has it
    uint32_t* counts;
    size_t capacity;
};

static uint64_t linker_hash(const uint8_t* bytes, size_t length)
{
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0u; i < length; i += 1u)
    {
        hash = (hash ^ bytes[i]) * UINT64_C(0x100000001b3);
    }
    hash ^= hash >> 29;
    return hash != 0u ? hash : 1u;
}

static size_t linker_string_slot(const LinkerStrings* strings, uint64_t hash)
{
    size_t slot = hash & (strings->capacity - 1u);
    while (strings->hashes[slot] != 0u && strings->hashes[slot] != hash)
    {
        slot = (slot + 1u) & (strings->capacity - 1u);
    }
    return slot;
}

static uint32_t linker_string_count(const LinkerStrings* strings, const uint8_t* text, size_t length)
{
    return strings->counts[linker_string_slot(strings, linker_hash(text, length))];
}

static LinkerStrings linker_all_strings(const char* inputs, const WfbWords* line)
{
    LinkerStrings strings = { .capacity = (size_t)1 << 21 };
    strings.hashes = calloc(strings.capacity, sizeof(uint64_t));
    strings.objects = calloc(strings.capacity, sizeof(uint32_t));
    strings.counts = calloc(strings.capacity, sizeof(uint32_t));
    if (strings.hashes == NULL || strings.objects == NULL || strings.counts == NULL)
    {
        wfb_corpora_die("out of memory");
    }
    for (uint32_t i = 0u; i < line->count; i += 1u)
    {
        LinkerObject object;
        const size_t length = strlen(line->items[i]);
        const bool read = length > 2u && strcmp(line->items[i] + length - 2u, ".o") == 0 && linker_object(wfb_text("%s%s", line->items[i][0] == '/' ? "" : wfb_text("%s/", inputs), line->items[i]), &object);
        for (uint32_t s = 0u; read && s < object.section_count; s += 1u)
        {
            const uint8_t* text = object.bytes + object.sections[s].sh_offset;
            for (size_t at = 0u; linker_strings(&object, s) && at < object.sections[s].sh_size;)
            {
                const size_t size = strnlen((const char*)text + at, object.sections[s].sh_size - at);
                const uint64_t hash = linker_hash(text + at, size);
                const size_t slot = linker_string_slot(&strings, hash);
                strings.counts[slot] += strings.objects[slot] != i + 1u ? 1u : 0u;
                strings.hashes[slot] = hash;
                strings.objects[slot] = i + 1u;
                at += size + 1u;
            }
        }
        if (read)
        {
            free(object.bytes);
        }
    }
    return strings;
}

static bool linker_relocated(const LinkerObject* object, uint32_t section, uint64_t at)
{
    bool covered = false;
    for (uint32_t s = 0u; s < object->section_count; s += 1u)
    {
        const Elf64_Shdr* table = &object->sections[s];
        const Elf64_Rela* rela = (const Elf64_Rela*)(const void*)(object->bytes + table->sh_offset);
        for (uint64_t i = 0u; table->sh_type == SHT_RELA && table->sh_info == section && !covered && i < table->sh_size / sizeof(Elf64_Rela); i += 1u)
        {
            covered = at >= rela[i].r_offset && at < rela[i].r_offset + 8u;
        }
    }
    return covered;
}

// The place in the object's file of the byte that an edit changes, and what it becomes; 0 where the object has none.
static size_t linker_edit_place(const LinkerObject* object, const LinkerStrings* strings, const char* edit, uint8_t* changed)
{
    size_t place = 0u;
    for (uint32_t s = 0u; place == 0u && s < object->section_count; s += 1u)
    {
        const Elf64_Shdr* section = &object->sections[s];
        const uint8_t* body = section->sh_type != SHT_NOBITS ? object->bytes + section->sh_offset : NULL;
        const char* name = linker_section_name(object, s);
        if (body != NULL && strcmp(edit, "text") == 0 && strncmp(name, ".text", 5u) == 0 && section->sh_size > 64u)
        {
            uint64_t at = section->sh_size / 2u;
            while (at < section->sh_size && linker_relocated(object, s, at))
            {
                at += 1u;
            }
            place = at < section->sh_size ? section->sh_offset + at : 0u;
            *changed = place != 0u ? body[at] ^ 1u : 0u;
        }
        else if (body != NULL && strcmp(edit, "fde") == 0 && strcmp(name, ".eh_frame") == 0)
        {
            for (uint64_t at = 0u; place == 0u && at + 20u < section->sh_size;)
            {
                uint32_t length = 0u;
                uint32_t id = 0u;
                memcpy(&length, body + at, 4u);
                memcpy(&id, body + at + 4u, 4u);
                const uint64_t first = at + 17u + body[at + 16u];
                const uint64_t end = at + 4u + length;
                for (uint64_t k = first; id != 0u && place == 0u && k < end && k < section->sh_size; k += 1u)
                {
                    // DW_CFA_advance_loc by 2 to 62 bytes.
                    const bool advance = k == first && (body[k] & 0xc0u) == 0x40u && (body[k] & 0x3fu) >= 2u && (body[k] & 0x3fu) < 63u;
                    place = advance ? section->sh_offset + k : 0u;
                    *changed = advance ? body[k] ^ 1u : 0u;
                }
                at = length != 0u ? end : section->sh_size;
            }
        }
        else if (body != NULL && strcmp(edit, "constant") == 0 && strncmp(name, ".rodata.cst", 11u) == 0 && section->sh_size > 1u)
        {
            place = section->sh_offset + 1u;
            *changed = body[1] ^ 0x10u;
        }
        else if (body != NULL && (strcmp(edit, "letter") == 0 || strcmp(edit, "shared") == 0) && linker_strings(object, s))
        {
            for (size_t at = 0u; place == 0u && at < section->sh_size;)
            {
                uint8_t text[256];
                const size_t size = strnlen((const char*)body + at, section->sh_size - at);
                const uint32_t count = size > 4u && size < sizeof(text) ? linker_string_count(strings, body + at, size) : 0u;
                const bool wanted = strcmp(edit, "letter") == 0 ? count == 1u : count > 1u;
                // The first letter whose neighbour in the alphabet makes a string that no object has.
                for (size_t k = 0u; wanted && place == 0u && k < size; k += 1u)
                {
                    memcpy(text, body + at, size);
                    text[k] ^= 1u;
                    const bool fresh = isalpha(body[at + k]) != 0 && isalpha(text[k]) != 0 && linker_string_count(strings, text, size) == 0u;
                    place = fresh ? section->sh_offset + at + k : 0u;
                    *changed = text[k];
                }
                at += size + 1u;
            }
        }
    }
    return place;
}

static bool linker_write_file(const char* path, const uint8_t* bytes, size_t size)
{
    FILE* file = fopen(path, "wb");
    const bool written = file != NULL && fwrite(bytes, 1u, size, file) == size;
    return file != NULL && fclose(file) == 0 && written;
}

// The section of an object that has its strings, or 0.
static uint32_t linker_string_section(const LinkerObject* object)
{
    uint32_t section = 0u;
    for (uint32_t s = 0u; section == 0u && s < object->section_count; s += 1u)
    {
        section = linker_strings(object, s) ? s : 0u;
    }
    return section;
}

// Where in the section of its strings a reference leads: what the symbol and the addend say, and 4 more for one that counts from
// its own end.
static uint64_t linker_leads(const Elf64_Sym* symbol, const Elf64_Rela* rela)
{
    return symbol->st_value + (uint64_t)rela->r_addend + (ELF64_R_TYPE(rela->r_info) == R_X86_64_PC32 ? 4u : 0u);
}

// DIRECTORY/b.o from a.o, in which the string at START is an x longer, as if its source had grown: the strings behind it stand one
// byte further, and so does what leads to them.
static bool linker_grow(const char* directory, uint64_t start)
{
    LinkerObject object = { 0 };
    const char* const longer = wfb_text("%s/longer", directory);
    const char* const path = wfb_text("%s/b.o", directory);
    bool good = linker_object(wfb_text("%s/a.o", directory), &object);
    const uint32_t from = good ? linker_string_section(&object) : 0u;
    good = good && from != 0u && start < object.sections[from].sh_size;
    if (good)
    {
        const uint64_t size = object.sections[from].sh_size;
        const uint8_t* const strings = object.bytes + object.sections[from].sh_offset;
        const uint64_t end = start + strnlen((const char*)strings + start, size - start);
        uint8_t* const grown = malloc(size + 1u);
        good = grown != NULL && end < size;
        if (good)
        {
            memcpy(grown, strings, end);
            grown[end] = 'x';
            memcpy(grown + end + 1u, strings + end, size - end);
            good = linker_write_file(longer, grown, size + 1u) && wfs_shell("objcopy --update-section .rodata.str1.1='%s' '%s/a.o' '%s'", longer, directory, path) == 0;
        }
        free(grown);
    }
    free(object.bytes);
    object = (LinkerObject){ 0 };
    good = good && linker_object(path, &object);
    const uint32_t section = good ? linker_string_section(&object) : 0u;
    for (uint32_t s = 0u; good && s < object.section_count; s += 1u)
    {
        // First the addends of references by the section's own symbol, then the values of the strings' symbols.
        const Elf64_Shdr* const table = &object.sections[s];
        const Elf64_Sym* const symbols = table->sh_type == SHT_RELA ? (const Elf64_Sym*)(const void*)(object.bytes + object.sections[table->sh_link].sh_offset) : NULL;
        Elf64_Rela* const relas = (Elf64_Rela*)(void*)(object.bytes + table->sh_offset);
        for (uint64_t i = 0u; symbols != NULL && i < table->sh_size / sizeof(Elf64_Rela); i += 1u)
        {
            const Elf64_Sym* const symbol = &symbols[ELF64_R_SYM(relas[i].r_info)];
            relas[i].r_addend += symbol->st_shndx == section && ELF64_ST_TYPE(symbol->st_info) == STT_SECTION && linker_leads(symbol, &relas[i]) > start ? 1 : 0;
        }
    }
    for (uint32_t s = 0u; good && s < object.section_count; s += 1u)
    {
        const Elf64_Shdr* const table = &object.sections[s];
        Elf64_Sym* const symbols = (Elf64_Sym*)(void*)(object.bytes + table->sh_offset);
        for (uint64_t i = 0u; table->sh_type == SHT_SYMTAB && i < table->sh_size / sizeof(Elf64_Sym); i += 1u)
        {
            symbols[i].st_value += symbols[i].st_shndx == section && ELF64_ST_TYPE(symbols[i].st_info) != STT_SECTION && symbols[i].st_value > start ? 1u : 0u;
        }
    }
    good = good && linker_write_file(path, object.bytes, object.size);
    free(object.bytes);
    return good && unlink(longer) == 0;
}

// Two versions of one object of a link, DIRECTORY/a.o and b.o, its place in the link line, and where the string starts whose letter
// changes or which grows; false where no object has what the edit changes. Both versions of a string that grows go through objcopy,
// so that only that differs.
static bool linker_edit(const char* inputs, const WfbWords* line, const LinkerStrings* strings, const char* edit, uint32_t skip, const char* directory, size_t* where, uint64_t* string)
{
    bool made = false;
    uint32_t skipped = 0u;
    for (size_t k = 0u; !made && k < line->count; k += 1u)
    {
        // From the middle on, away from the C runtime's own objects.
        const size_t i = (line->count / 2u + k) % line->count;
        const size_t length = strlen(line->items[i]);
        LinkerObject object;
        const bool own = length > 2u && strcmp(line->items[i] + length - 2u, ".o") == 0 && line->items[i][0] != '/';
        if (own && linker_object(wfb_text("%s/%s", inputs, line->items[i]), &object))
        {
            uint8_t changed = 0u;
            const bool grown = strcmp(edit, "grown") == 0;
            const size_t place = linker_edit_place(&object, strings, grown ? "letter" : edit, &changed);
            const bool take = place != 0u && skipped == skip;
            skipped += place != 0u ? 1u : 0u;
            if (take)
            {
                made = wfs_shell("mkdir -p '%s'", directory) == 0 && linker_write_file(wfb_text("%s/a.o", directory), object.bytes, object.size);
                object.bytes[place] = changed;
                if (!grown)
                {
                    made = made && linker_write_file(wfb_text("%s/b.o", directory), object.bytes, object.size);
                }
                else
                {
                    const uint32_t section = linker_string_section(&object);
                    *string = place - object.sections[section].sh_offset;
                    while (*string != 0u && object.bytes[object.sections[section].sh_offset + *string - 1u] != '\0')
                    {
                        *string -= 1u;
                    }
                    made = made && wfs_shell("cd '%s' && objcopy a.o c.o && mv c.o a.o", directory) == 0 && linker_grow(directory, *string);
                }
                *where = i;
            }
            free(object.bytes);
        }
    }
    return made;
}

// The LENGTH bytes that a program has at an address, or NULL.
static const uint8_t* linker_loaded(const LinkerObject* program, uint64_t address, uint64_t length)
{
    const uint8_t* bytes = NULL;
    for (uint32_t s = 0u; bytes == NULL && s < program->section_count; s += 1u)
    {
        const Elf64_Shdr* const section = &program->sections[s];
        const bool there = (section->sh_flags & SHF_ALLOC) != 0u && section->sh_type != SHT_NOBITS && address >= section->sh_addr && address - section->sh_addr <= section->sh_size;
        bytes = there && section->sh_size - (address - section->sh_addr) >= length ? program->bytes + section->sh_offset + (address - section->sh_addr) : NULL;
    }
    return bytes;
}

// The value of the one symbol of this name that a program defines. False if it has none, or another one of the name.
static bool linker_symbol(const LinkerObject* program, const char* name, uint64_t* value)
{
    uint32_t found = 0u;
    for (uint32_t s = 0u; s < program->section_count; s += 1u)
    {
        const Elf64_Shdr* const table = &program->sections[s];
        const Elf64_Sym* const symbols = (const Elf64_Sym*)(const void*)(program->bytes + table->sh_offset);
        for (uint64_t i = 0u; table->sh_type == SHT_SYMTAB && i < table->sh_size / sizeof(Elf64_Sym); i += 1u)
        {
            const char* const other = (const char*)program->bytes + program->sections[table->sh_link].sh_offset + symbols[i].st_name;
            if (symbols[i].st_shndx != SHN_UNDEF && strcmp(other, name) == 0)
            {
                *value = symbols[i].st_value;
                found += 1u;
            }
        }
    }
    return found == 1u;
}

// Follows each reference of an object's code to its string at START into a program that has the object linked, and counts those that
// it finds there. RIGHT becomes false if one leads to another text. A reference is found by the function that it stands in, which
// has to be the only one of its name. One in a section of a group may be another object's in the program, so it doesn't count.
static uint32_t linker_string_references(const LinkerObject* object, uint64_t start, const LinkerObject* program, bool* right)
{
    uint32_t found = 0u;
    const uint32_t strings = linker_string_section(object);
    const char* const wanted_text = (const char*)object->bytes + object->sections[strings].sh_offset + start;
    const size_t length = strlen(wanted_text) + 1u;
    for (uint32_t s = 0u; strings != 0u && s < object->section_count; s += 1u)
    {
        const Elf64_Shdr* const table = &object->sections[s];
        const Elf64_Shdr* const code = &object->sections[table->sh_type == SHT_RELA ? table->sh_info : 0u];
        const bool wanted = table->sh_type == SHT_RELA && (code->sh_flags & (SHF_ALLOC | SHF_EXECINSTR | SHF_GROUP)) == (SHF_ALLOC | SHF_EXECINSTR);
        const Elf64_Rela* const relas = (const Elf64_Rela*)(const void*)(object->bytes + table->sh_offset);
        const Elf64_Shdr* const names = wanted ? &object->sections[table->sh_link] : NULL;
        const Elf64_Sym* const symbols = wanted ? (const Elf64_Sym*)(const void*)(object->bytes + names->sh_offset) : NULL;
        for (uint64_t i = 0u; wanted && i < table->sh_size / sizeof(Elf64_Rela); i += 1u)
        {
            const uint64_t type = ELF64_R_TYPE(relas[i].r_info);
            const Elf64_Sym* const to = &symbols[ELF64_R_SYM(relas[i].r_info)];
            const bool relative = type == R_X86_64_PC32;
            const bool leads = (relative || type == R_X86_64_32 || type == R_X86_64_32S) && to->st_shndx == strings && linker_leads(to, &relas[i]) == start;
            uint64_t place = 0u;
            bool known = false;
            for (uint64_t k = 0u; leads && !known && k < names->sh_size / sizeof(Elf64_Sym); k += 1u)
            {
                const Elf64_Sym* const symbol = &symbols[k];
                const char* const name = (const char*)object->bytes + object->sections[names->sh_link].sh_offset + symbol->st_name;
                const bool around = ELF64_ST_TYPE(symbol->st_info) == STT_FUNC && symbol->st_shndx == table->sh_info && relas[i].r_offset >= symbol->st_value &&
                                    relas[i].r_offset - symbol->st_value < symbol->st_size;
                known = around && linker_symbol(program, name, &place);
                place += known ? relas[i].r_offset - symbol->st_value : 0u;
            }
            const uint8_t* const field = known ? linker_loaded(program, place, 4u) : NULL;
            if (known)
            {
                int32_t value = 0;
                memcpy(&value, field != NULL ? field : (const uint8_t*)&value, sizeof(value));
                const uint64_t address = relative ? place + 4u + (uint64_t)(int64_t)value : type == R_X86_64_32 ? (uint32_t)value : (uint64_t)(int64_t)value;
                const uint8_t* const text = field != NULL ? linker_loaded(program, address, length) : NULL;
                *right = *right && text != NULL && memcmp(text, wanted_text, length) == 0;
                found += 1u;
            }
        }
    }
    return found;
}

// What a relink links: the words of the line, the one that is edited, and the object's two versions.
typedef struct LinkerRelink LinkerRelink;
struct LinkerRelink
{
    const char* here; // the comparison's directory, with the builds
    const char* room;
    const WfbWords* line;
    size_t where;
    uint32_t ways;   // linker_ways
    bool grown;      // with --incremental, which leaves room for more
    uint64_t string; // where the string that grows starts in the object's .rodata.str1.1, in both versions
    LinkerObject versions[2];
};

typedef struct LinkerDaemon LinkerDaemon;
struct LinkerDaemon
{
    pid_t process;
    const char* binary;
    char* socket;
    char* object;
    char* output;
    char* log; // what the last relink said
    WfbWords command;
    char** environment;
};

// Starts a daemon of an arm's build at a place of its code, from a copy of its own and with one of the four sets of files.
static bool linker_daemon_start(LinkerDaemon* daemon, const LinkerRelink* relink, uint32_t arm, uint32_t place, uint32_t set)
{
    daemon->binary = wfb_text("%s/buster-ld-%u", relink->room, set);
    daemon->socket = wfb_text("%s/%u.socket", relink->room, set);
    daemon->object = wfb_text("%s/%u.o", relink->room, set);
    daemon->output = wfb_text("%s/%u.out", relink->room, set);
    daemon->log = wfb_text("%s/%u.log", relink->room, set);
    (void)unlink(daemon->binary);
    const bool copied = wfb_copy_file(wfb_text("%s/%s/p%u/buster-ld", relink->here, linker_arms[arm], place), daemon->binary);
    char* const arguments[] = { (char*)daemon->binary, "--daemon", "--socket", daemon->socket, NULL };
    char** const its = linker_environment(NULL);
    const pid_t self = getpid();
    daemon->process = copied ? fork() : -1;
    if (daemon->process == 0)
    {
        // It ends with this process, however that ends.
        const int nowhere = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) == 0 && getppid() == self && dup2(nowhere, 1) == 1 && dup2(nowhere, 2) == 2)
        {
            execve(arguments[0], arguments, its);
        }
        _exit(127);
    }
    const bool started = daemon->process > 0;
    // With --time a link in full says so. It is part of the line by which a daemon knows an earlier link again, so all of a daemon's
    // links have it. A patch says nothing, and costs the same with it.
    WfbWords edited = { 0 };
    wfb_word(&edited, "--time");
    for (size_t i = 0u; i < relink->line->count; i += 1u)
    {
        wfb_word(&edited, i == relink->where ? daemon->object : relink->line->items[i]);
    }
    size_t output = 0u;
    daemon->command = linker_command(daemon->binary, &edited, relink->grown ? "--incremental" : NULL, &output);
    daemon->command.items[output] = daemon->output;
    free(edited.items);
    daemon->environment = linker_environment(daemon->socket);
    int waits = 0;
    while (started && access(daemon->socket, F_OK) != 0 && waits < 5000)
    {
        linker_pause(1);
        waits += 1;
    }
    return started && waits < 5000;
}

// Ends the daemons of a round, all at once: giving their memory back takes 8 ms each.
static void linker_daemons_stop(LinkerDaemon daemons[BUSTER_LINKER_ARMS])
{
    for (uint32_t arm = 0u; arm < BUSTER_LINKER_ARMS; arm += 1u)
    {
        if (daemons[arm].process > 0)
        {
            (void)kill(daemons[arm].process, SIGKILL);
        }
    }
    for (uint32_t arm = 0u; arm < BUSTER_LINKER_ARMS; arm += 1u)
    {
        int status = 0;
        if (daemons[arm].process > 0)
        {
            (void)waitpid(daemons[arm].process, &status, 0);
            (void)unlink(daemons[arm].socket);
        }
        free(daemons[arm].command.items);
        free(daemons[arm].environment);
    }
}

// Asks the daemon whether it's there, again and again for BUSTER_LINKER_WARM_NS. Then it's done with what it does behind an answer,
// and neither its core nor this one has gone idle.
static bool linker_daemon_warm(const LinkerDaemon* daemon, const cpu_set_t* all)
{
    char* const ping[] = { (char*)daemon->binary, "--ping", "--socket", daemon->socket, NULL };
    const uint64_t until = wfb_now_ns() + BUSTER_LINKER_WARM_NS;
    bool good = true;
    while (good && wfb_now_ns() < until)
    {
        good = linker_link(ping, linker_environment(NULL), all, false, NULL) != 0u;
    }
    return good;
}

// Puts a version's bytes into the arm's own object, in place, as a compiler that writes over its output does.
static bool linker_daemon_edit(const LinkerDaemon* daemon, const LinkerObject* version)
{
    const int file = open(daemon->object, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    const bool written = file >= 0 && ftruncate(file, (off_t)version->size) == 0 && pwrite(file, version->bytes, version->size, 0) == (ssize_t)version->size;
    return file >= 0 && close(file) == 0 && written;
}

// Relinks through the daemon and tells by --time, whose "write" line only a full link has, whether it patched the output.
// Whether the last relink patched the output, by what it said. A link in full says how long each stage took, writing among them, and
// a patch says nothing. False for anything else.
static bool linker_daemon_patched(const LinkerDaemon* daemon, bool* patched)
{
    FILE* const file = fopen(daemon->log, "r");
    char line[512];
    bool written = false;
    bool said = false;
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        said = true;
        written = written || strstr(line, "write") != NULL;
    }
    const bool good = file != NULL && ferror(file) == 0 && said == written;
    if (file != NULL)
    {
        fclose(file);
    }
    *patched = !said;
    return good;
}

// Relinks after an edit, puts the time into WALL_NS and counts in PATCHED whether the daemon patched the output.
static bool linker_daemon_relink(const LinkerDaemon* daemon, const LinkerObject* version, const cpu_set_t* all, unsigned long long* wall_ns, uint32_t* patched)
{
    bool one = false;
    bool good = linker_daemon_edit(daemon, version) && linker_daemon_warm(daemon, all);
    *wall_ns = good ? linker_link(daemon->command.items, daemon->environment, all, false, daemon->log) : 0u;
    good = *wall_ns != 0u && linker_daemon_patched(daemon, &one);
    *patched += one ? 1u : 0u;
    return good;
}

// What has been checked of the daemons' last outputs, for the edit there and for the one back.
typedef struct LinkerCheck LinkerCheck;
struct LinkerCheck
{
    uint32_t files;   // compared with a fresh link's, byte for byte
    uint32_t room;    // not compared, because the daemon patched a string that grew: a fresh link reserves other room
    uint32_t strings; // of a string that grows, in how many of them a reference to it was followed
    bool right;       // everything that was looked at
};

// Checks the daemon's output, which has VERSION of the object linked, against a fresh link's. That one has the same name in another
// directory, since a file's name can be in its bytes. What the program prints wouldn't show a string that grows, since no run needs
// to read it. So its references are followed too.
static bool linker_daemon_check(const LinkerDaemon* daemon, const LinkerRelink* relink, const LinkerObject* version, bool patched, const cpu_set_t* all, LinkerCheck* check)
{
    const bool room = relink->grown && patched;
    const char* const other = wfb_text("%s/fresh/%s", relink->room, wf_corpora_name(daemon->output));
    WfbWords command = { 0 };
    for (size_t i = 0u; i < daemon->command.count; i += 1u)
    {
        wfb_word(&command, daemon->command.items[i] == daemon->output ? other : daemon->command.items[i]);
    }
    const bool good = room || (wfs_shell("mkdir -p '%s/fresh'", relink->room) == 0 && linker_link(command.items, linker_environment(NULL), all, false, NULL) != 0u);
    if (good && !room)
    {
        check->right = check->right && wfs_shell("cmp -s '%s' '%s'", daemon->output, other) == 0;
        check->files += 1u;
    }
    check->room += good && room ? 1u : 0u;
    LinkerObject program = { 0 };
    if (good && relink->grown && linker_object(daemon->output, &program))
    {
        check->strings += linker_string_references(version, relink->string, &program, &check->right) != 0u ? 1u : 0u;
    }
    free(program.bytes);
    free(command.items);
    return good;
}

// What a check says. Each of the daemons' last two outputs has to be compared, and each has to show a string that grows.
static LinkerOutputs linker_checked(const LinkerCheck* check, bool grown)
{
    const uint32_t wanted = 2u * BUSTER_LINKER_ARMS;
    const bool whole = check->files + check->room == wanted && (!grown || check->strings == wanted);
    return !check->right ? LINKER_WRONG : !whole ? LINKER_UNCHECKED : check->room != 0u ? LINKER_STRING_ALONE : LINKER_SAME_FILE;
}

// What a round of a relink gives for each arm.
typedef struct LinkerRound LinkerRound;
struct LinkerRound
{
    unsigned long long wall_ns[BUSTER_LINKER_ARMS][BUSTER_LINKER_RELINKS];
    uint32_t patched[BUSTER_LINKER_ARMS][2]; // of the row's ways, for the edit there and for the one back
};

// Deals the four sets of files to a round's daemons. In four rounds each arm has each set once.
static void linker_deal(uint32_t deal[BUSTER_LINKER_ARMS], uint32_t sets[BUSTER_LINKER_ARMS], uint32_t round, uint64_t* random)
{
    if (round % BUSTER_LINKER_ARMS == 0u)
    {
        linker_shuffle(deal, BUSTER_LINKER_ARMS, random);
    }
    for (uint32_t arm = 0u; arm < BUSTER_LINKER_ARMS; arm += 1u)
    {
        sets[arm] = deal[(arm + round) % BUSTER_LINKER_ARMS];
    }
}

// One round of a relink: a fresh daemon for each arm, started in a new order, and then the arms' relinks by turns, in a new order
// each time. The edit goes there and back in turn, first once without counting its time. With CHECK it also checks each daemon's
// output in both directions.
static bool linker_relink_round(const LinkerRelink* relink, uint32_t place, const uint32_t sets[BUSTER_LINKER_ARMS], uint64_t* random, LinkerRound* result, LinkerCheck* check)
{
    LinkerDaemon daemons[BUSTER_LINKER_ARMS] = { 0 };
    cpu_set_t all;
    uint32_t order[BUSTER_LINKER_ARMS];
    bool good = linker_cpus(&all);
    *result = (LinkerRound){ 0 };
    linker_shuffle(order, BUSTER_LINKER_ARMS, random);
    for (uint32_t slot = 0u; good && slot < BUSTER_LINKER_ARMS; slot += 1u)
    {
        const uint32_t arm = order[slot];
        good = linker_daemon_start(&daemons[arm], relink, arm, place, sets[arm]) && linker_daemon_edit(&daemons[arm], &relink->versions[0]) &&
               linker_link(daemons[arm].command.items, daemons[arm].environment, &all, false, NULL) != 0u;
    }
    for (uint32_t k = 0u; good && k < 2u * relink->ways; k += 1u)
    {
        linker_shuffle(order, BUSTER_LINKER_ARMS, random);
        for (uint32_t slot = 0u; good && slot < BUSTER_LINKER_ARMS; slot += 1u)
        {
            const uint32_t arm = order[slot];
            const uint32_t back = k % 2u;
            unsigned long long wall_ns = 0u;
            const uint32_t before = result->patched[arm][back];
            good = linker_daemon_relink(&daemons[arm], &relink->versions[1u - back], &all, &wall_ns, &result->patched[arm][back]);
            if (k != 0u)
            {
                result->wall_ns[arm][k - 1u] = wall_ns;
            }
            good = good && (check == NULL || k < 2u * relink->ways - 2u ||
                            linker_daemon_check(&daemons[arm], relink, &relink->versions[1u - back], result->patched[arm][back] != before, &all, check));
        }
    }
    linker_daemons_stop(daemons);
    return good;
}

// Times a cell of relinks. Its first round doesn't count: it finds an object that main's daemon treats as the edit wants it, and
// checks what the daemons write.
static int linker_relinks(const char* here, const char* inputs, const LinkerSettings* settings, LinkerCell cell, FILE* samples)
{
    const LinkerEdit* edit = linker_row_edit(cell.row);
    const WfbWords line = linker_line(inputs, linker_row_input(cell.row));
    LinkerRelink relink = { .here = here, .room = linker_room(settings), .line = &line, .ways = linker_ways(cell.row), .grown = strcmp(edit->name, "grown") == 0 };
    LinkerRow* row = calloc(1u, sizeof(LinkerRow));
    bool good = chdir(inputs) == 0 && row != NULL;
    LinkerStrings strings = linker_all_strings(inputs, &line);
    uint64_t random = wfb_now_ns();
    uint32_t deal[BUSTER_LINKER_ARMS];
    uint32_t sets[BUSTER_LINKER_ARMS];
    linker_deal(deal, sets, 0u, &random);
    LinkerRound result = { 0 };
    LinkerCheck check = { 0 };
    bool settled = false;
    for (uint32_t skip = 0u; good && !settled && skip < 12u && linker_edit(inputs, &line, &strings, edit->name, skip, wfb_text("%s/versions", relink.room), &relink.where, &relink.string); skip += 1u)
    {
        free(relink.versions[0].bytes);
        free(relink.versions[1].bytes);
        check = (LinkerCheck){ .right = true };
        good = linker_object(wfb_text("%s/versions/a.o", relink.room), &relink.versions[0]) && linker_object(wfb_text("%s/versions/b.o", relink.room), &relink.versions[1]) &&
               linker_relink_round(&relink, 0u, sets, &random, &result, &check);
        // An object whose code names the string that grows in no way that can be followed doesn't stand for the edit either.
        settled = good && (!relink.grown || !check.right || check.strings != 0u) && (!edit->patched || (result.patched[0][0] == relink.ways && result.patched[0][1] == relink.ways));
    }
    const uint64_t start = wfb_now_ns();
    const uint64_t limit_ns = BUSTER_LINKER_CELL_NS;
    if (row != NULL)
    {
        row->places = 1u;
        row->block = linker_block(cell.row);
    }
    // It ends only when each arm has had each set of files equally often.
    for (uint32_t round = 0u; good && settled && (round % BUSTER_LINKER_ARMS != 0u || !linker_enough(row, start, limit_ns)) && round < BUSTER_LINKER_ROUNDS; round += 1u)
    {
        linker_deal(deal, sets, round, &random);
        good = linker_relink_round(&relink, round % BUSTER_LINKER_PLACES, sets, &random, &result, NULL);
        for (uint32_t arm = 0u; good && arm < BUSTER_LINKER_ARMS; arm += 1u)
        {
            const unsigned long long* const wall_ns = result.wall_ns[arm];
            char said[512];
            linker_write_daemon(said, (const unsigned[5]){ round, arm, sets[arm], result.patched[arm][0], result.patched[arm][1] }, wall_ns, 2u * relink.ways - 1u);
            fprintf(samples, "%s\n", said);
            row->times[arm][round] = linker_daemon_time(wall_ns, 2u * relink.ways - 1u);
        }
        row->rounds = round + 1u;
    }
    if (good && settled)
    {
        fprintf(samples, "outputs kind=%u\n", linker_checked(&check, relink.grown));
    }
    else if (good)
    {
        fputs("nothing\n", samples);
    }
    if (good)
    {
        fprintf(samples, "%s\n", linker_receipt(settings, cell, row->rounds));
        printf("linker: %s: %s\n", linker_row_name(cell.row), settled ? line.items[relink.where] : "no object for it");
    }
    free(strings.hashes);
    free(strings.objects);
    free(strings.counts);
    free(relink.versions[0].bytes);
    free(relink.versions[1].bytes);
    free(row);
    (void)wfs_shell("rm -rf '%s'", relink.room);
    return good && chdir(here) == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// What is left, and the steps
// ---------------------------------------------------------------------------

// Whether a cell's samples are whole.
static bool linker_complete(const char* directory, const LinkerSettings* settings, LinkerCell cell)
{
    LinkerRow* row = calloc(1u, sizeof(LinkerRow));
    const bool complete = row != NULL && linker_read(row, directory, settings, cell);
    free(row);
    return complete;
}

// Whether a row is looked at after so many holds.
static bool linker_is_look(uint32_t holds)
{
    bool look = false;
    for (size_t i = 0u; i < BUSTER_LINKER_LOOKS; i += 1u)
    {
        look = look || linker_looks[i] == holds;
    }
    return look;
}

// The first hold that a row still needs, or BUSTER_LINKER_TRIES if it needs none: up to the first look that decides it. One hold more or
// less is no look, so a row that goes on after one gets all the holds up to the next.
static uint32_t linker_needs(const char* directory, const LinkerSettings* settings, uint32_t which)
{
    LinkerRow* row = calloc(1u, sizeof(LinkerRow));
    if (row == NULL)
    {
        wfb_corpora_die("out of memory");
    }
    uint32_t holds = 0u;
    bool more = linker_row_wanted(settings, which);
    while (more && holds < BUSTER_LINKER_TRIES && linker_read(row, directory, settings, (LinkerCell){ .row = which, .attempt = holds }))
    {
        for (uint32_t i = holds; i < BUSTER_LINKER_TRIES; i += 1u)
        {
            row->ends[i] = row->rounds;
        }
        holds += 1u;
        more = !linker_is_look(holds) || linker_goes_on(settings, row);
    }
    free(row);
    return more ? holds : BUSTER_LINKER_TRIES;
}

// What each row needs. A hold asks for all of them once, and then only for the one that it has timed.
typedef struct LinkerNeeds LinkerNeeds;
struct LinkerNeeds
{
    uint32_t holds[BUSTER_LINKER_ROWS];
};

static LinkerNeeds linker_all_needs(const char* directory, const LinkerSettings* settings)
{
    LinkerNeeds needs;
    for (uint32_t which = 0u; which < BUSTER_LINKER_ROWS; which += 1u)
    {
        needs.holds[which] = linker_needs(directory, settings, which);
    }
    return needs;
}

// The next cell: every row once, then again, and so on, as long as they need holds.
static LinkerCell linker_first(const LinkerNeeds* needs)
{
    LinkerCell next = { .attempt = BUSTER_LINKER_TRIES };
    for (uint32_t which = 0u; which < BUSTER_LINKER_ROWS; which += 1u)
    {
        next = needs->holds[which] < next.attempt ? (LinkerCell){ .row = which, .attempt = needs->holds[which], .left = true } : next;
    }
    return next;
}

static LinkerCell linker_next(const char* directory, const LinkerSettings* settings)
{
    const LinkerNeeds needs = linker_all_needs(directory, settings);
    return linker_first(&needs);
}

static const char linker_hashes[] = "export LC_ALL=C && sha256sum wf_bench base/p?/buster-ld head/p?/buster-ld sources.sha256";

_Static_assert(BUSTER_LINKER_ROWS <= 64u, "a hold keeps its rows in 64 bits");

// Whether a hold that has timed ROWS, a bit each, and has lasted HELD_NS takes the row WHICH too.
static bool linker_fits(uint64_t rows, uint32_t which, uint64_t held_ns)
{
    return rows == 0u || (((rows >> which) & 1u) == 0u && held_ns + BUSTER_LINKER_CELL_NS + BUSTER_LINKER_CELL_NS / 4u < BUSTER_LINKER_HOLD_NS);
}

static int linker_hold(const char* directory)
{
    const uint64_t start = wfb_now_ns();
    setvbuf(stdout, NULL, _IOLBF, 0u);
    LinkerSettings settings = linker_settings(wfs_plain(directory));
    const char* here = wfb_corpora_ask(wfb_text("cd '%s' && pwd -P", directory));
    const char* inputs = linker_inputs_directory(here);
    int status = wfs_shell("cd '%s' && { head -n 1 manifest && %s; } | cmp -s - manifest", here, linker_hashes);
    if (status != 0)
    {
        fputs("linker: the files here aren't the manifest's\n", stderr);
    }
    else if (linker_ready(here, inputs, &settings, start))
    {
        const char* linked = linker_identity(inputs, &settings);
        if (strlen(linked) != 16u)
        {
            wfb_corpora_die("can't hash all that is linked");
        }
        if (strcmp(settings.linked, "-") == 0)
        {
            wfs_expect(wfs_shell("echo %s > '%s/raw/inputs'", linked, here), "naming what is linked");
            linker_take_inputs(&settings, here);
        }
        if (strcmp(settings.linked, linked) != 0)
        {
            wfb_corpora_die("what is linked has changed since the first hold (%s, now %s): start this comparison over", settings.linked, linked);
        }
        LinkerNeeds needs = linker_all_needs(here, &settings);
        LinkerCell cell = linker_first(&needs);
        // A row's cells come from different holds, since the machine's state lasts for one.
        uint64_t rows = 0u;
        while (status == 0 && cell.left && linker_fits(rows, cell.row, wfb_now_ns() - start))
        {
            rows |= UINT64_C(1) << cell.row;
            const uint64_t before = wfb_now_ns();
            const char* name = linker_cell_name(cell);
            const char* part = wfb_text("%s/raw/%s.part", here, name);
            FILE* samples = linker_create(part);
            status = linker_is_relink(cell.row) ? linker_relinks(here, inputs, &settings, cell, samples) : linker_time(here, inputs, &settings, cell, samples);
            linker_close(samples, part);
            status = status == 0 && rename(part, wfb_text("%s/raw/%s.raw", here, name)) == 0 && linker_complete(here, &settings, cell) ? 0 : 1;
            printf("linker: %s %s in %.1f s\n", name, status == 0 ? "timed" : "failed", 1e-9 * (double)(wfb_now_ns() - before));
            needs.holds[cell.row] = linker_needs(here, &settings, cell.row);
            cell = linker_first(&needs);
        }
        (void)wfs_shell("rm -rf '/dev/shm/linker-%s'", settings.identity);
    }
    printf("linker: held %.1f s\n", 1e-9 * (double)(wfb_now_ns() - start));
    return status;
}

// The end of the outputs' evidence for src/buster/tools/ci/receipt.c: whose programs they are, and that it's complete. The receipt reads
// neither an exit status nor what is said to people, so if the comparison's own control has failed, its evidence says that
// instead of its end.
static bool linker_tell_outputs(const char* built, const char* failed)
{
    fflush(stdout);
    const bool told = wfs_shell("cd '%s' && for a in base head; do echo \"evidence $a $(cat $a.out/revision)\"; for p in buster-ld buster-ldc; do echo \"evidence program $a $p $(sha256sum < $a.out/$p | cut -c1-16)\"; done; done", built) == 0;
    if (failed != NULL)
    {
        printf("evidence void %s\n", failed);
    }
    else if (told)
    {
        puts("evidence end");
    }
    fflush(stdout);
    return told && failed == NULL;
}

// What two revisions' linkers make of the ten inputs, in the directory where same-code has built them (its base.out and head.out):
// buster-ld by itself, buster-ldc that has only the daemon, and buster-ldc without one, which starts the buster-ld beside it. The
// files have to be the same, byte for byte. COMPARISON is what `build` has made, whose sources the inputs come from; those that
// aren't there are made first.
static int linker_compare_outputs(const char* built, const char* comparison)
{
    static const char* const ways[3] = { "linker", "daemon", "fallback" };
    const char* const from = wfb_corpora_ask(wfb_text("cd '%s' && pwd -P", wfs_plain(built)));
    const char* const here = wfb_corpora_ask(wfb_text("cd '%s' && pwd -P", wfs_plain(comparison)));
    const LinkerSettings settings = linker_settings(comparison);
    const char* const lines = linker_inputs_directory(here);
    while (!linker_ready(here, lines, &settings, wfb_now_ns()))
    {
        printf("linker: more inputs to make\n");
    }
    WfbWords links[BUSTER_LINKER_INPUTS];
    for (uint32_t i = 0u; i < BUSTER_LINKER_INPUTS; i += 1u)
    {
        links[i] = linker_line(lines, linker_inputs[i].name);
    }
    char room[] = "/tmp/linker-outputs.XXXXXX";
    cpu_set_t all;
    if (from[0] == '\0' || mkdtemp(room) == NULL || !linker_cpus(&all) || chdir(lines) != 0)
    {
        wfb_corpora_die("no programs, or no room for the outputs");
    }
    pid_t daemons[2] = { -1, -1 };
    char** environments[2][3];
    char* programs[2][3];
    for (uint32_t side = 0u; side < 2u; side += 1u)
    {
        // The client that has only the daemon stands alone, so nothing else can link for it.
        const char* const own = wfb_text("%s/%s", room, wfs_sides[side]);
        wfs_expect(wfs_shell("mkdir -p '%s/alone' '%s/both' && cp '%s/%s.out/buster-ld' '%s/%s.out/buster-ldc' '%s/both/' && cp '%s/both/buster-ldc' '%s/alone/'", own, own, from, wfs_sides[side], from,
                             wfs_sides[side], own, own, own),
                   "copying the programs");
        char* const socket = wfb_text("%s/socket", own);
        programs[side][0] = wfb_text("%s/both/buster-ld", own);
        programs[side][1] = wfb_text("%s/alone/buster-ldc", own);
        programs[side][2] = wfb_text("%s/both/buster-ldc", own);
        for (uint32_t way = 0u; way < 3u; way += 1u)
        {
            environments[side][way] = linker_environment(way == 0u ? NULL : way == 1u ? socket : wfb_text("%s.nobody", socket));
        }
        char** const its = linker_environment(NULL);
        const pid_t self = getpid();
        daemons[side] = fork();
        if (daemons[side] == 0)
        {
            const int nowhere = open("/dev/null", O_WRONLY | O_CLOEXEC);
            char* const arguments[] = { programs[side][0], "--daemon", "--socket", socket, NULL };
            if (prctl(PR_SET_PDEATHSIG, SIGKILL) == 0 && getppid() == self && dup2(nowhere, 1) == 1 && dup2(nowhere, 2) == 2)
            {
                execve(arguments[0], arguments, its);
            }
            _exit(127);
        }
        for (int waits = 0; access(socket, F_OK) != 0 && waits < 5000; waits += 1)
        {
            linker_pause(1);
        }
    }
    // The daemons' links first. Then they are ended, so the linker and the fallback have nobody to ask.
    static const uint32_t order[3] = { 1u, 0u, 2u };
    uint32_t different = 0u;
    const char* stranger = NULL;
    for (uint32_t w = 0u; w < 3u; w += 1u)
    {
        const uint32_t way = order[w];
        for (uint32_t i = 0u; i < BUSTER_LINKER_INPUTS; i += 1u)
        {
            bool linked = true;
            for (uint32_t side = 0u; side < 2u && linked; side += 1u)
            {
                // Both have one name: an output that defines versions has its own name in it.
                size_t output = 0u;
                WfbWords command = linker_command(programs[side][way], &links[i], NULL, &output);
                command.items[output] = wfb_text("%s/%s/output", room, wfs_sides[side]);
                (void)unlink(command.items[output]);
                linked = linker_link(command.items, environments[side][way], &all, false, NULL) != 0u;
            }
            const bool same = linked && wfs_shell("test -s '%s/base/output' && cmp -s '%s/base/output' '%s/head/output'", room, room, room) == 0;
            printf("evidence result linked %s %s %s\n", linker_inputs[i].name, ways[way], same ? "same" : linked ? "different" : "refused");
            different += same ? 0u : 1u;
        }
        for (uint32_t side = 0u; way == 1u && side < 2u; side += 1u)
        {
            if (daemons[side] > 0)
            {
                (void)kill(daemons[side], SIGKILL);
                (void)waitpid(daemons[side], NULL, 0);
            }
            // The client that stands alone could only link through this very daemon. If it still can, another one has linked for it.
            size_t output = 0u;
            WfbWords command = linker_command(programs[side][way], &links[0], NULL, &output);
            command.items[output] = wfb_text("%s/%s/output", room, wfs_sides[side]);
            if (!linker_fails(command.items, environments[side][way]))
            {
                stranger = wfs_sides[side];
            }
        }
    }
    (void)wfs_shell("rm -rf '%s'", room);
    printf("linker: %zu inputs linked in three ways by both revisions, %u outputs differ\n", BUSTER_LINKER_INPUTS, different);
    const bool told = linker_tell_outputs(from, stranger != NULL ? wfb_text("the %s's client links without its daemon", stranger) : NULL);
    return told && different == 0u && stranger == NULL ? 0 : 1;
}

// About how many seconds of the machine the comparison still takes, and 0 if nothing is left: each row's holds up to its next look.
static double linker_left(const char* directory, const LinkerSettings* settings)
{
    const LinkerNeeds needs = linker_all_needs(directory, settings);
    double left = 0.0;
    for (uint32_t which = 0u; which < BUSTER_LINKER_ROWS; which += 1u)
    {
        uint32_t look = needs.holds[which] + 1u;
        while (look < BUSTER_LINKER_TRIES && !linker_is_look(look))
        {
            look += 1u;
        }
        left += needs.holds[which] < BUSTER_LINKER_TRIES ? 1e-9 * (double)BUSTER_LINKER_CELL_NS * (look - needs.holds[which]) : 0.0;
    }
    return left;
}

static int linker_run(const char* directory, const char* self)
{
    LinkerSettings settings = linker_settings(wfs_plain(directory));
    wfs_prepare_run(directory);
    const unsigned pause = (unsigned)atoi(wfb_corpora_setting("BUSTER_SWEEP_PAUSE", "30"));
    WflLine line = wfs_join_line(directory, self);
    int failures = 0;
    double left = linker_left(directory, &settings);
    while (failures < 3 && left > 0.0)
    {
        const int status = wfs_turn(&line, "--linker", left);
        failures = status == 0 ? 0 : failures + 1;
        linker_take_inputs(&settings, directory);
        left = linker_left(directory, &settings);
        if (status != 0 && failures < 3 && left > 0.0)
        {
            sleep(pause);
        }
    }
    wfl_leave(&line);
    printf("linker: %s\n", failures < 3 ? "finished" : "stopped after three holds that failed");
    return failures < 3 ? 0 : 1;
}

// The command that builds buster-ld in a side's tree, whose directory of CMake's SIDE.tree then names.
static char* linker_builder(const char* directory, const char* side)
{
    return wfb_text("d=$(realpath '%s') && s=%s && mkdir -p \"$d/$s\" && cd \"$d/src-$s\" && { BUSTER_HOST_ARCH=znver5 BUSTER_DEBUG_INFO=0 ./build.sh configure --config Release && "
                    "cd build/cmake/*/ && pwd > \"$d/$s.tree\" && cmake --build . --config Release --target buster-ld; } > \"$d/$s.log\" 2>&1 || { tail -n 20 \"$d/$s.log\"; exit 1; }",
                    directory, side);
}

// Links a build's buster-ld at the four places: 0, 16, 32 and 48 bytes more in front of its code, and 65 times that in front
// of its constants, whose place counts too (#5923). The order of the start has the padding first, and more of it last: it
// ends with the C library's functions, whose alignment to 64 bytes would put the rest of the code back in its place. With `spin`
// other than 0 a build that WAITS does so for that many nanoseconds behind each link's main, or with `daemon:` in front of the number each
// time a daemon answers: in the first send() behind an accept(), which only the daemon calls. Right behind accept() a short wait
// wouldn't show, since the client is still sending its request then, and one at a link's start changes how the rest runs. A build that doesn't wait has the same code and waits 0 ns, so
// that nothing else in the two differs, not even a place.
static void linker_build_places(const char* directory, const char* arm, const char* spin, bool waits)
{
    const bool daemon = strncmp(spin, "daemon:", 7u) == 0;
    const char* const digits = spin + (daemon ? 7u : 0u);
    char* end = NULL;
    const unsigned long nanoseconds = strtoul(digits, &end, 10);
    if (!isdigit((unsigned char)digits[0]) || *end != '\0')
    {
        wfb_corpora_die("BUSTER_LINKER_SPIN is no number of nanoseconds: %s", spin);
    }
    const bool planted = nanoseconds != 0u;
    for (uint32_t place = 0u; place < BUSTER_LINKER_PLACES; place += 1u)
    {
        const char* path = wfb_text("%s/%s/pad%u.s", directory, arm, place);
        static const char* const names[3] = { "wf_text_pad", "wf_rest_pad", "wf_rodata_pad" };
        FILE* file = linker_create(path);
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            const bool code = i < 2u;
            fprintf(file, ".section .%s.%s,\"a%sR\",@progbits\n.p2align 4\n.globl %s\n.type %s,@%s\n%s:\n.fill %u,1,0xcc\n.size %s,.-%s\n", code ? "text" : "rodata", names[i], code ? "x" : "",
                    names[i], names[i], code ? "function" : "object", names[i], 64u + (code ? 16u : 65u * 16u) * place, names[i], names[i]);
        }
        if (planted)
        {
            // Asks for CLOCK_MONOTONIC (1) until that much time has gone. It keeps the registers that main's callers need.
            fprintf(file, ".section .text.wf_spin,\"ax\",@progbits\nwf_spin:\npush %%rbx\npush %%rbp\nsub $24,%%rsp\nmov $1,%%edi\nmov %%rsp,%%rsi\ncall clock_gettime\nimul $1000000000,(%%rsp),%%rbx\nadd 8(%%rsp),%%rbx\n"
                          "add $%lu,%%rbx\n1:\nmov $1,%%edi\nmov %%rsp,%%rsi\ncall clock_gettime\nimul $1000000000,(%%rsp),%%rbp\nadd 8(%%rsp),%%rbp\ncmp %%rbx,%%rbp\njl 1b\nadd $24,%%rsp\npop %%rbp\npop %%rbx\nret\n",
                    waits ? nanoseconds : 0ul);
            fputs(daemon ? ".globl __wrap_accept\n__wrap_accept:\nmovl $1,wf_asked(%rip)\njmp __real_accept\n"
                           ".globl __wrap_send\n__wrap_send:\ncmpl $0,wf_asked(%rip)\nje __real_send\nmovl $0,wf_asked(%rip)\npush %rdi\npush %rsi\npush %rdx\npush %rcx\nsub $8,%rsp\ncall wf_spin\nadd $8,%rsp\n"
                           "pop %rcx\npop %rdx\npop %rsi\npop %rdi\njmp __real_send\n.local wf_asked\n.comm wf_asked,4,4\n" : ".section .fini_array,\"aw\"\n.quad wf_spin\n", file);
        }
        fputs(".section .note.GNU-stack,\"\",@progbits\n", file);
        linker_close(file, path);
    }
    wfs_expect(wfs_shell("a=$(realpath '%s/%s') && cd \"$(cat \"$a.tree\")\" && l=$(ninja -f build-Release.ninja -t commands buster-ld | tail -1) && "
                         "words() { printf '%%s' \"$l\" | tr ' ' '\\n'; } && o=$(words | grep -E '(unity/buster-ld|app/ld|buster_ld)\\.c\\.o$') && f=$(words | sed -n 's/.*--symbol-ordering-file=//p') && c=$(words | grep '/clang$' | head -1) && "
                         "for p in 0 1 2 3; do mkdir -p \"$a/p$p\" && { printf 'wf_text_pad\\nwf_rodata_pad\\n'; cat \"$f\"; echo wf_rest_pad; } > \"$a/order$p\" && "
                         "\"$c\" -Wno-unused-command-line-argument -c \"$a/pad$p.s\" -o \"$a/pad$p.o\" && "
                         "eval \"$(printf '%%s' \"$l\" | sed \"s|$o|$a/pad$p.o &|; s|$f|$a/order$p|; s| -o [^ ]*| -Wno-unused-command-line-argument%s -o $a/p$p/buster-ld|\")\" || exit 1; done && rm \"$a\"/pad* \"$a\"/order*",
                         directory, arm, daemon && planted ? " -Wl,--wrap=accept -Wl,--wrap=send" : ""),
               wfb_text("linking the %s at four places", arm));
}

static const char* const linker_place_names[BUSTER_LINKER_PLACES] = { "0", "1", "2", "3" };
static const WfsPlaces linker_places = { "buster-ld", linker_place_names, BUSTER_LINKER_PLACES, &wfb_hot_linker, BUSTER_LINKER_PLACES };

static int linker_build(const char* directory, const char* inputs, const char* revision)
{
    char* head = NULL;
    char* base = NULL;
    wfs_change(revision, "BUSTER_LINKER_BASE", &base, &head);
    wfs_plain(directory);
    wfs_plain(inputs);
    const char* only = wfs_plain(wfb_corpora_setting("BUSTER_LINKER_ONLY", "all"));
    linker_expect_only(only);
    wfs_expect(wfs_shell("[ ! -e '%s' ] || [ -e '%s/sources.sha256' ] || [ -z \"$(ls -A '%s')\" ]", directory, directory, directory), "finding only a comparison in the directory");
    // The sources of the inputs, and the commands that make them.
    wfs_expect(wfs_shell("test -d '%s/raddebugger/src' && rm -rf '%s' && mkdir -p '%s/sources/sqlite' '%s/sources/raddebugger/local' '%s/sources/c' '%s/sources/cxx' && "
                         "find -L '%s/corpus' -path '*sqlite/*' \\( -name sqlite3.c -o -name sqlite3.h -o -name shell.c \\) -exec cp '{}' '%s/sources/sqlite/' ';' && test -s '%s/sources/sqlite/sqlite3.c' && "
                         "cp -rL '%s/raddebugger/src' '%s/sources/raddebugger/' && git archive -o '%s/sources/self.tar' %s build.sh CMakeLists.txt CMakePresets.json cmake src tools",
                         inputs, directory, directory, directory, directory, directory, inputs, directory, directory, inputs, directory, directory, BUSTER_LINKER_SELF),
               "collecting the inputs' sources");
    linker_generate_c(wfb_text("%s/sources/c", directory));
    linker_generate_cxx(wfb_text("%s/sources/cxx", directory));
    const char* commands = wfb_text("%s/sources/commands", directory);
    FILE* file = linker_create(commands);
    for (size_t i = 0u; i < BUSTER_LINKER_INPUTS; i += 1u)
    {
        fprintf(file, "%s\n%s\n%s\n", linker_inputs[i].name, linker_inputs[i].make != NULL ? linker_inputs[i].make : "", linker_inputs[i].link);
    }
    linker_close(file, commands);
    wfs_expect(wfs_shell("cd '%s' && find sources -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > sources.sha256", directory), "hashing the inputs' sources");
    wfs_tree(directory, wfs_sides[0], base);
    wfs_tree(directory, wfs_sides[1], head);
    char* const builds[2] = { linker_builder(directory, wfs_sides[0]), linker_builder(directory, wfs_sides[1]) };
    wfs_expect(wfs_commands(builds, 2u) ? 0 : 1, "building buster-ld");
    const char* const spin = wfb_corpora_setting("BUSTER_LINKER_SPIN", "0");
    linker_build_places(directory, wfs_sides[0], spin, false);
    linker_build_places(directory, wfs_sides[1], spin, true);
    wfs_places(directory, linker_places);
    wfs_expect(wfs_shell("cp /proc/%ld/exe '%s/wf_bench'", (long)getpid(), directory), "copying wf_bench");
    wfs_expect(wfs_shell("cd '%s' && { echo '%s %s %s' && %s; } > manifest", directory, only, base, head, linker_hashes), "writing the manifest");
    wfs_keep_revisions(directory, base, head);
    printf("linker: built both at four places in %s; next: wf_bench --linker send %s OWNER TITLE LINK\n", directory, directory);
    return 0;
}

static int linker_send(const char* directory, const char* owner, const char* title, const char* link)
{
    const LinkerSettings settings = linker_settings(wfs_plain(directory));
    wfs_write_owner(directory, owner, title, link);
    wfs_expect(wfs_shell("cd '%s' && tar -czf sweep.tgz wf_bench manifest owner sources.sha256 sources base head", directory), "packing");
    wfs_upload(directory, wfs_remote(directory, "linker", settings.identity), "--linker");
    return 0;
}

// ---------------------------------------------------------------------------
// The report
// ---------------------------------------------------------------------------

static void linker_print_interval(LinkerInterval interval)
{
    printf(" %.3f [%.3f, %.3f] |", interval.middle, interval.lower, interval.upper);
}

// Which path a relink's daemons took, for the edit there and the one back.
static const char* linker_path_text(const LinkerRow* row)
{
    static const char* const names[3] = { "linked in full", "patched", "some patched" };
    const char* text = NULL;
    if (linker_same_path(row))
    {
        const LinkerPath paths[2] = { linker_path(row, 0u, 0u), linker_path(row, 0u, 1u) };
        text = paths[0] == paths[1] ? names[paths[0]] : wfb_text("%s, and back %s", names[paths[0]], names[paths[1]]);
    }
    else
    {
        text = wfb_text("**another path:** main %s, and back %s", names[linker_path(row, 0u, 0u)], names[linker_path(row, 0u, 1u)]);
        for (uint32_t arm = 1u; arm < BUSTER_LINKER_ARMS; arm += 1u)
        {
            text = wfb_text("%s; %s %s, and back %s", text, arm % 2u == 1u ? "head" : "main", names[linker_path(row, arm, 0u)], names[linker_path(row, arm, 1u)]);
        }
    }
    return text;
}

// What a table's rows say in the end.
typedef struct LinkerTable LinkerTable;
struct LinkerTable
{
    uint32_t rows;
    uint32_t over;
    uint32_t undecided;
    uint32_t faults;
    const char* names; // of the undecided ones
    LinkerTogether together;
};

static void linker_print_holds(const LinkerRow* row)
{
    for (uint32_t hold = 0u; hold < BUSTER_LINKER_TRIES; hold += 1u)
    {
        const uint32_t first = hold != 0u ? row->ends[hold - 1u] : 0u;
        if (row->ends[hold] > first)
        {
            printf(" %.3f", linker_rounds(row, LINKER_HEAD, first, row->ends[hold]).middle);
        }
    }
}

// The wanted rows from `first` on, `step` apart, before `end`.
static LinkerTable linker_print_rows(const char* results, const LinkerSettings* settings, const char* title, uint32_t first, uint32_t step, uint32_t end)
{
    static const char* const verdicts[2][4] = { { "", ", *undecided*", ", **over 1%**", "" }, { "", ", *undecided*", ", **over 2%**", "" } };
    const bool relinks = linker_is_relink(first);
    LinkerTable table = { .names = "" };
    double sums[3] = { 0.0, 0.0, 0.0 };
    for (uint32_t which = first; which < end; which += step)
    {
        if (linker_row_wanted(settings, which))
        {
            if (table.rows == 0u)
            {
                printf("%s\n\n| %s | main, ms | head, ms | head / main | main again / main | head again / head | head / main in each hold | %s |\n| %s | ---: | ---: | ---: | ---: | ---: | --- | ---: | ---: | --- |\n",
                       title, relinks ? "Edit | Input" : "Input", relinks ? "Rounds | Limit | Path" : "Rounds | Limit | Output", relinks ? "--- | ---" : "---");
            }
            LinkerRow* row = linker_row(results, settings, which);
            const LinkerVerdict verdict = linker_verdict(row);
            const LinkerInterval answers[3] = { linker_ask(row, LINKER_HEAD), linker_ask(row, LINKER_MAIN_AGAIN), linker_ask(row, LINKER_HEAD_AGAIN) };
            if (relinks)
            {
                printf("| %s ", linker_row_edit(which)->title);
            }
            printf("| %s | %.3f | %.3f |", relinks ? linker_row_input(which) : linker_inputs[which / 2u].title, linker_ask(row, LINKER_MAIN_TIME).middle, linker_ask(row, LINKER_HEAD_TIME).middle);
            for (uint32_t k = 0u; k < 3u; k += 1u)
            {
                linker_print_interval(answers[k]);
                sums[k] += log(answers[k].middle);
            }
            linker_print_holds(row);
            const char* path = row->nothing != 0u ? "**no object that main's daemon treats so**" : wfb_text("%s%s", linker_path_text(row), row->outputs == LINKER_WRONG ? ", **not a fresh link's bytes**" : row->outputs != LINKER_SAME_FILE ? wfb_text(", %s", linker_output_texts[row->outputs]) : "");
            // Other bytes are a change of what buster-ld writes. A program that then runs differently is a wrong one.
            printf(" | %u | %s | %s%s |\n", row->rounds, row->noisy ? "2%" : "1%", relinks ? path : linker_output_texts[row->outputs], verdicts[row->noisy ? 1 : 0][verdict]);
            linker_join(&table.together, row);
            table.rows += 1u;
            table.over += verdict == LINKER_OVER ? 1u : 0u;
            table.undecided += verdict == LINKER_OPEN ? 1u : 0u;
            table.faults += verdict == LINKER_FAULT ? 1u : 0u;
            table.names = verdict == LINKER_OPEN ? wfb_text("%s%s%s", table.names, table.names[0] != '\0' ? ", " : "", linker_row_name(which)) : table.names;
            free(row);
        }
    }
    if (table.rows != 0u && !relinks)
    {
        printf("| Geometric mean | | | %.3f | %.3f | %.3f | | | | |\n", exp(sums[0] / table.rows), exp(sums[1] / table.rows), exp(sums[2] / table.rows));
    }
    printf("%s", table.rows != 0u ? "\n" : "");
    return table;
}

// The last word on some tables' rows. False unless each of them is within its limit.
static bool linker_conclude(const char* what, const LinkerTable* tables, uint32_t count)
{
    LinkerTable all = { .names = "" };
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        all.rows += tables[i].rows;
        all.over += tables[i].over;
        all.undecided += tables[i].undecided;
        all.faults += tables[i].faults;
        all.together.rows += tables[i].together.rows;
        all.names = tables[i].names[0] != '\0' ? wfb_text("%s%s%s", all.names, all.names[0] != '\0' ? ", " : "", tables[i].names) : all.names;
    }
    const bool good = all.over + all.undecided + all.faults == 0u;
    if (all.rows == 0u)
    {
        printf("**%s:** not timed. The pull request has to say why the change can't touch them.\n", what);
    }
    else if (good)
    {
        printf("**%s:** all %u rows are within their limits, %u within 1%% and %u noisy ones within 2%%.\n", what, all.rows, all.rows - all.together.rows, all.together.rows);
    }
    else
    {
        printf("**%s: not within the limits.** Of %u rows %u are over theirs, %u undecided after %u holds and %u at fault.%s%s%s\n", what, all.rows, all.over, all.undecided, BUSTER_LINKER_TRIES, all.faults,
               all.names[0] != '\0' ? " Undecided: " : "", all.names, all.names[0] != '\0' ? "." : "");
    }
    return good;
}

// The last word on the noisy rows together. Within if their mean is within 1%, and undecided if one of them isn't whole. Of a few rows nothing
// is said, since they aren't the whole comparison, and a mean of three is no better than each of them: they don't fail. Only the mean of all
// noisy rows is evidence for the receipt of a change. Its line is left in `evidence`, or none.
static LinkerVerdict linker_conclude_together(const LinkerTable* tables, uint32_t count, const char** evidence)
{
    static const char* const verdicts[3] = { "within", "undecided", "over" };
    LinkerTogether all = { 0 };
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const LinkerTogether* const some = &tables[i].together;
        all.rows += some->rows;
        all.whole += some->whole;
        all.middles += some->middles;
        all.below += some->below;
        all.above += some->above;
        for (uint32_t pass = 0u; pass < BUSTER_LINKER_HOLDS; pass += 1u)
        {
            all.passes[pass] += some->passes[pass];
        }
    }
    LinkerVerdict verdict = LINKER_WITHIN;
    *evidence = "";
    if (all.rows >= BUSTER_LINKER_TOGETHER && all.whole != all.rows)
    {
        verdict = LINKER_OPEN;
        printf("**Noisy rows together: undecided.** %u of %u don't have a number in every pass.\n", all.rows - all.whole, all.rows);
    }
    else if (all.rows >= BUSTER_LINKER_TOGETHER)
    {
        const LinkerInterval mean = linker_mean(&all);
        verdict = linker_judge(false, true, mean, BUSTER_LINKER_LIMIT);
        printf("**Noisy rows together:%s The mean of %s%u ratios is %.4f [%.4f, %.4f].\n", verdict == LINKER_WITHIN ? "** within 1%." : verdict == LINKER_OVER ? " over 1%.**" : " undecided.**",
               all.rows == BUSTER_LINKER_NOISY ? "all " : "only ", all.rows, mean.middle, mean.lower, mean.upper);
        if (all.rows == BUSTER_LINKER_NOISY)
        {
            *evidence = wfb_text("evidence result speed buster-ld together %s %.4f %.4f %.4f\n", verdicts[verdict], mean.middle, mean.lower, mean.upper);
        }
    }
    else if (all.rows != 0u)
    {
        printf("**Noisy rows together:** %u of %zu are here, too few to say anything of their mean.\n", all.rows, BUSTER_LINKER_NOISY);
    }
    return verdict;
}

// How many rows a comparison has: the whole one, or what its selection names.
static uint32_t linker_count(const LinkerSettings* settings)
{
    uint32_t rows = 0u;
    for (uint32_t which = 0u; which < BUSTER_LINKER_ROWS; which += 1u)
    {
        rows += linker_row_wanted(settings, which) ? 1u : 0u;
    }
    return rows;
}

// For src/buster/tools/ci/receipt.c, whose other lines wfs_print_evidence has.
static void linker_print_evidence(const char* results, const LinkerSettings* settings)
{
    static const char* const verdicts[4] = { "within", "undecided", "over", "fault" };
    for (uint32_t which = 0u; which < BUSTER_LINKER_ROWS; which += 1u)
    {
        if (linker_row_wanted(settings, which))
        {
            LinkerRow* row = linker_row(results, settings, which);
            const LinkerInterval head = linker_ask(row, LINKER_HEAD);
            printf("evidence result speed buster-ld %s %s %.4f %.4f %.4f\n", linker_row_name(which), verdicts[linker_verdict(row)], head.middle, head.lower, head.upper);
            free(row);
        }
    }
    printf("evidence input links %s\n", settings->linked);
}

static int linker_print(const char* results, const LinkerSettings* settings)
{
    const LinkerCell next = linker_next(results, settings);
    int result = 3;
    if (next.left)
    {
        printf("linker: not finished; next is %s\n", linker_cell_name(next));
    }
    else
    {
        const char* machine = wfb_corpora_ask(wfb_text("cat '%s/machine'", results));
        printf("`buster-ld`, head `%.9s` over its base `%.9s` on the %s (`wf_bench --linker`, `%s`). A round has both builds twice, a link's at four places of their code, a relink's as four "
               "daemons that start with the round. Its ratio is that of the geometric means. Each cell is the mean of the rounds without their lowest and highest fifth, with the 95%% interval of a single look: the rounds', the blocks' and the holds' together. A row's limit is 1%%, and 2%% for each of the %zu noisy ones, whose mean has 1%%.\n\n",
               settings->head, settings->base, machine[0] != '\0' ? machine : "machine that gave no name", settings->identity, BUSTER_LINKER_NOISY);
        const LinkerTable tables[3] = {
            linker_print_rows(results, settings, "**Default lanes**", 0u, 2u, BUSTER_LINKER_LINKS),
            linker_print_rows(results, settings, "**One lane on CPU 2**", 1u, 2u, BUSTER_LINKER_LINKS),
            linker_print_rows(results, settings, "**Relinks through the daemon** after an edit of one object, on the default lanes", BUSTER_LINKER_LINKS, 1u, BUSTER_LINKER_ROWS),
        };
        const bool links = linker_conclude("Whole links", tables, 2u);
        const bool relinks = linker_conclude("Relinks", tables + 2, 1u);
        const char* evidence = "";
        const bool together = linker_conclude_together(tables, 3u, &evidence) == LINKER_WITHIN;
        const uint32_t rows = linker_count(settings);
        const uint32_t whole = linker_count(&(LinkerSettings){ .only = "all" });
        if (rows != whole)
        {
            printf("**Not a whole comparison:** it has %u of the %u rows, by `%s`. So it says nothing for a pull request.\n", rows, whole, settings->only);
        }
        result = links && relinks && together && rows != 0u ? 0 : 1;
        linker_print_evidence(results, settings);
        fputs(evidence, stdout);
    }
    return result;
}

static char* linker_file_hash(const char* path)
{
    return wfb_corpora_ask(wfb_text("sha256sum '%s' 2> /dev/null | cut -c1-64", path));
}

// Whether this very wf_bench timed the comparison. The manifest names it by its hash, and each cell's receipt names the manifest.
static bool linker_is_ours(const char* directory, char** timed)
{
    *timed = wfb_corpora_ask(wfb_text("sed -n 's/  wf_bench$//p' '%s/manifest'", wfs_plain(directory)));
    if (strlen(*timed) != 64u)
    {
        wfb_corpora_die("%s/manifest doesn't say which wf_bench timed the comparison", directory);
    }
    return strcmp(*timed, linker_file_hash(wfb_text("/proc/%ld/exe", (long)getpid()))) == 0;
}

// How a sample is written, when a row is looked at and how wide its interval is changes with this command. So a comparison is judged by the
// wf_bench that timed it and by no other one: this process becomes that one, which `build` has put into the directory, or it ends.
static void linker_become(const char* directory)
{
    char* timed = NULL;
    if (!linker_is_ours(directory, &timed))
    {
        char* const own = wfb_text("%s%s/wf_bench", directory[0] == '/' ? "" : "./", directory);
        if (strcmp(timed, linker_file_hash(own)) != 0)
        {
            wfb_corpora_die("another wf_bench timed %s, and %s isn't that one: its rules can't be replaced by this one's", directory, own);
        }
        fprintf(stderr, "linker: reporting with the wf_bench that timed this comparison, %s\n", own);
        fflush(NULL);
        execv(own, (char* const[]){ own, "--linker", "report", (char*)(uintptr_t)directory, NULL });
        wfb_corpora_die("%s doesn't start: %s", own, strerror(errno));
    }
}

static int linker_report(const char* directory)
{
    linker_become(wfs_plain(directory));
    LinkerSettings settings = linker_settings(directory);
    const char* results = wfs_fetch(directory, wfs_remote(directory, "linker", settings.identity));
    linker_take_inputs(&settings, results);
    const int result = linker_print(results, &settings);
    if (result == 3)
    {
        (void)wfs_shell("tail -n 3 '%s/run.log'", results);
    }
    else
    {
        wfs_print_revisions(directory, settings.identity);
        wfs_print_evidence(directory, "buster-ld");
    }
    return result;
}

// Whether a row that has so many holds isn't finished: it lacks some, stands between two looks, or can still be decided.
static bool linker_wants_more(const LinkerRow* row, uint32_t holds, LinkerShows shows)
{
    return !row->complete || !linker_is_look(holds) || (shows == LINKER_UNDECIDED && holds < BUSTER_LINKER_TRIES);
}

// Prints what each row of comparisons whose difference is known shows, a line each that a script can read, and ends well only if none
// failed, none is missing and none needs more holds. An equal row that is undecided after its last look fails too, unless it's a
// relink that the daemon patches: 0.3 ms scatter too much for some. A delay that stays undecided would never pass, so it doesn't
// fail, but it wasn't found either.
static int linker_qualify(bool equal, uint32_t count, char** directories)
{
    static const char* const words[2][3] = { { "found", "not found", "MISSED" }, { "level", "undecided", "FAILED" } };
    uint32_t failed = 0u;
    uint32_t unfinished = 0u;
    uint32_t rows = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        char* timed = NULL;
        if (!linker_is_ours(directories[i], &timed))
        {
            wfb_corpora_die("another wf_bench timed %s: only that one can say what it shows", directories[i]);
        }
        const LinkerSettings settings = linker_settings(directories[i]);
        for (uint32_t which = 0u; which < BUSTER_LINKER_ROWS; which += 1u)
        {
            if (linker_row_wanted(&settings, which))
            {
                LinkerRow* row = linker_row(directories[i], &settings, which);
                const LinkerInterval answers[3] = { linker_ask(row, LINKER_HEAD), linker_ask(row, LINKER_MAIN_AGAIN), linker_ask(row, LINKER_HEAD_AGAIN) };
                const LinkerShows shows = linker_shows(linker_verdict(row), answers[0], equal, linker_limit(row));
                uint32_t holds = 0u;
                for (uint32_t hold = 0u; hold < BUSTER_LINKER_TRIES; hold += 1u)
                {
                    holds += row->ends[hold] > (hold != 0u ? row->ends[hold - 1u] : 0u) ? 1u : 0u;
                }
                const bool more = linker_wants_more(row, holds, shows);
                const bool allowed = !equal || (linker_is_relink(which) && linker_row_edit(which)->patched);
                unfinished += more ? 1u : 0u;
                failed += !more && (shows == LINKER_FAILED || (shows == LINKER_UNDECIDED && !allowed)) ? 1u : 0u;
                rows += 1u;
                printf("%s %s holds=%u rounds=%u blocks=%u", wf_corpora_name(directories[i]), linker_row_name(which), holds, row->rounds, answers[0].blocks);
                static const char* const names[3] = { "head", "main_again", "head_again" };
                for (uint32_t k = 0u; k < 3u; k += 1u)
                {
                    printf(" %s=%.6f,%.6f,%.6f", names[k], answers[k].lower, answers[k].middle, answers[k].upper);
                }
                printf(" outputs=%u: %s\n", row->outputs, more ? "needs more holds" : words[equal ? 1 : 0][shows]);
                free(row);
            }
        }
    }
    printf("linker: %u rows of %s, %u failed, %u unfinished\n", rows, equal ? "equal builds" : "a head with a delay", failed, unfinished);
    return rows == 0u || failed != 0u ? 1 : unfinished != 0u ? 3 : 0;
}

// ---------------------------------------------------------------------------
// The self-test
// ---------------------------------------------------------------------------

// A cell of planted samples. A time is 1 ms and some noise. Of a round of links, the head and each build's second run take so many
// thousandths of a millisecond longer, the head by `swing` more or less in every other round, and a link of an executable that
// has run in this round is `twin` thousandths faster. Of a relink's round, each daemon is up to `spread` thousandths of its time
// faster or slower for all its relinks, and one with the first, second, third or fourth set of files is `files` times 0, 3, 10 or 5
// thousandths slower.
typedef struct LinkerTest LinkerTest;
struct LinkerTest
{
    uint32_t rounds;
    uint32_t head;
    uint32_t swing;
    uint32_t main_again;
    uint32_t head_again;
    uint32_t twin;
    uint32_t spread;
    uint32_t files;
    uint32_t outputs; // their kind
    // One thing that is wrong: a run stands twice in a round ('r'), the last round is missing ('m') or there is one more than the
    // receipt says ('x'), what the builds wrote is missing ('o') or told twice ('O'), or the receipt is another comparison's
    // ('c') or of other inputs ('i'). Of a relink a daemon has only four times ('4') or patched more often than it relinked ('3'), there
    // is no object ('n'), or there is none but samples all the same ('N'). Or the path is another one: one of the head's daemons
    // links in full once ('p'), all of them do for the edit back ('b'), main's daemons patch in one direction and the head's in
    // the other ('d'), or each daemon links the edit back in full once ('h'). Or two daemons of a round have the same set of files
    // ('s'), one has a fifth ('S'), or each keeps its set through the rounds of a block ('D'). All of both builds link the edit back in full ('f'): that is no fault.
    char fault;
};

static void linker_test_link_round(FILE* file, LinkerTest test, uint32_t round, uint64_t* random)
{
    uint32_t order[BUSTER_LINKER_RUNS];
    linker_shuffle(order, BUSTER_LINKER_RUNS, random);
    const uint32_t noise = linker_below(random, 40000u);
    const uint32_t head = round % 2u == 0u ? test.head + test.swing : test.head - test.swing;
    const uint32_t longer[BUSTER_LINKER_ARMS] = { 0u, head, test.main_again, head + test.head_again };
    uint32_t ran = 0u; // a bit for each executable
    for (uint32_t slot = 0u; slot < BUSTER_LINKER_RUNS; slot += 1u)
    {
        const uint32_t run = test.fault == 'r' && round == 7u && slot == 3u ? order[2] : order[slot];
        const uint32_t arm = run / BUSTER_LINKER_PLACES;
        const uint32_t executable = arm % 2u * BUSTER_LINKER_PLACES + run % BUSTER_LINKER_PLACES;
        const uint32_t faster = ((ran >> executable) & 1u) != 0u ? test.twin : 0u;
        const uint32_t time = 1000000u + noise + 30000u * (run % BUSTER_LINKER_PLACES) + 1000u * longer[arm] - 1000u * faster + linker_below(random, 8000u);
        ran |= 1u << executable;
        fprintf(file, "sample round=%u run=%u wall_ns=%u\n", round, run, time);
    }
}

static void linker_test_relink_round(FILE* file, LinkerTest test, uint32_t ways, uint32_t round, uint32_t deal[BUSTER_LINKER_ARMS], uint64_t* random)
{
    static const uint32_t slower[BUSTER_LINKER_ARMS] = { 0u, 3u, 10u, 5u };
    uint32_t sets[BUSTER_LINKER_ARMS];
    linker_deal(deal, sets, round, random);
    for (uint32_t slot = 0u; slot < BUSTER_LINKER_ARMS; slot += 1u)
    {
        const uint32_t arm = test.fault == 'r' && round == 7u && slot == 3u ? 2u : slot;
        const uint32_t own = 1000u - test.spread + linker_below(random, 2u * test.spread + 1u);
        // How often the arm's daemon patched the output for the edit there, and for the one back.
        uint32_t patched[2] = { ways, test.fault == 'f' || (test.fault == 'b' && arm % 2u == 1u) ? 0u : ways };
        patched[0] -= test.fault == 'p' && round == 7u && arm == 1u ? 1u : 0u;
        // Both builds patch as often as each other, main for the edit there and the head for the one back.
        patched[0] = test.fault == 'd' ? (arm % 2u == 0u ? ways : 0u) : patched[0];
        patched[1] = test.fault == 'd' ? (arm % 2u == 0u ? 0u : ways) : patched[1];
        // And here every daemon of both does once the one and once the other.
        patched[1] = test.fault == 'h' ? ways - 1u : patched[1];
        patched[0] = test.fault == '3' && round == 7u ? ways + 1u : patched[0];
        const uint32_t set = test.fault == 's' && round == 7u ? sets[0] : test.fault == 'S' && round == 7u ? BUSTER_LINKER_ARMS : test.fault == 'D' ? deal[arm] : sets[arm];
        fprintf(file, "daemon round=%u run=%u files=%u there=%u back=%u wall_ns=", round, arm, set, patched[0], patched[1]);
        for (uint32_t i = 0u; i < 2u * ways - 1u - (test.fault == '4' && round == 7u ? 1u : 0u); i += 1u)
        {
            const uint32_t time = own * (300u + (arm % 2u == 1u ? 3u * test.head / 10u : 0u) + 3u * test.files * slower[sets[arm]] / 10u) + linker_below(random, 3000u);
            fprintf(file, "%s%u", i != 0u ? "," : "", time);
        }
        fputs("\n", file);
    }
}

static bool linker_test_samples(const char* work, const LinkerSettings* settings, LinkerCell cell, LinkerTest test)
{
    uint32_t deal[BUSTER_LINKER_ARMS] = { 0 };
    FILE* file = fopen(wfb_text("%s/raw/%s.raw", work, linker_cell_name(cell)), "w");
    uint64_t random = 1u + cell.attempt;
    const uint32_t rounds = test.fault == 'n' ? 0u : test.rounds + (test.fault == 'x' ? 1u : 0u) - (test.fault == 'm' ? 1u : 0u);
    for (uint32_t round = 0u; file != NULL && round < rounds; round += 1u)
    {
        if (linker_is_relink(cell.row))
        {
            linker_test_relink_round(file, test, linker_ways(cell.row), round, deal, &random);
        }
        else
        {
            linker_test_link_round(file, test, round, &random);
        }
    }
    LinkerSettings told = *settings;
    told.identity = test.fault == 'c' ? "another" : told.identity;
    told.linked = test.fault == 'i' ? "another" : told.linked;
    if (file != NULL && (test.fault == 'n' || test.fault == 'N'))
    {
        fputs("nothing\n", file);
    }
    for (uint32_t i = 0u; file != NULL && i < (test.fault == 'o' || test.fault == 'n' ? 0u : test.fault == 'O' ? 2u : 1u); i += 1u)
    {
        fprintf(file, "outputs kind=%u\n", test.outputs);
    }
    const bool written = file != NULL && fprintf(file, "%s\n", linker_receipt(&told, cell, test.fault == 'n' ? 0u : test.rounds)) > 0;
    return file != NULL && fclose(file) == 0 && written;
}

// Whether the cell of this name comes next, or with "" none.
static bool linker_test_next(const char* work, const LinkerSettings* settings, const char* name)
{
    const LinkerCell next = linker_next(work, settings);
    const bool right = (next.left ? strcmp(linker_cell_name(next), name) == 0 : name[0] == '\0') && (linker_left(work, settings) > 0.0) == next.left;
    if (!right)
    {
        fprintf(stderr, "wf_bench --self-test FAIL: --linker times %s next, not '%s'\n", next.left ? linker_cell_name(next) : "nothing", name);
    }
    return right;
}

// The row of this name.
static uint32_t linker_test_row(const char* name)
{
    uint32_t row = 0u;
    while (row < BUSTER_LINKER_ROWS && strcmp(linker_row_name(row), name) != 0)
    {
        row += 1u;
    }
    return row;
}

// The sets of samples: which count, and what they say.
static bool linker_test_sets(const char* work, const LinkerSettings* settings, uint32_t relink, size_t* count)
{
    static const struct
    {
        const char* what;
        LinkerTest test;
        bool relink;
        bool whole;
        LinkerVerdict verdict;
    } cases[] = {
        { "equal builds", { .rounds = 200u }, false, true, LINKER_WITHIN },
        { "equal builds in one block of ten rounds a hold", { .rounds = 19u }, false, true, LINKER_OPEN },
        { "equal builds in two", { .rounds = 20u }, false, true, LINKER_WITHIN },
        { "a head 3% slower", { .rounds = 200u, .head = 32u }, false, true, LINKER_OVER },
        { "a head on both sides of 1%", { .rounds = 200u, .head = 11u, .swing = 11u }, false, true, LINKER_OPEN },
        { "equal builds, each faster in its second run of a round", { .rounds = 200u, .twin = 40u }, false, true, LINKER_WITHIN },
        { "a main that is slower again", { .rounds = 200u, .main_again = 32u }, false, true, LINKER_OPEN },
        { "a head that is slower again", { .rounds = 200u, .head_again = 32u }, false, true, LINKER_OPEN },
        { "a program that runs differently", { .rounds = 200u, .outputs = LINKER_WRONG }, false, true, LINKER_FAULT },
        { "a round with a run twice", { .rounds = 200u, .fault = 'r' }, false, false, LINKER_WITHIN },
        { "a missing round", { .rounds = 200u, .fault = 'm' }, false, false, LINKER_WITHIN },
        { "a round too many", { .rounds = 200u, .fault = 'x' }, false, false, LINKER_WITHIN },
        { "too few rounds", { .rounds = BUSTER_LINKER_LEAST - 1u }, false, false, LINKER_WITHIN },
        { "no word of the outputs", { .rounds = 200u, .fault = 'o' }, false, false, LINKER_WITHIN },
        { "two words of the outputs", { .rounds = 200u, .fault = 'O' }, false, false, LINKER_WITHIN },
        { "another comparison's samples", { .rounds = 200u, .fault = 'c' }, false, false, LINKER_WITHIN },
        { "samples of other inputs", { .rounds = 200u, .fault = 'i' }, false, false, LINKER_WITHIN },
        { "a link without an object", { .rounds = 200u, .fault = 'n' }, false, false, LINKER_WITHIN },
        { "relinks of equal daemons", { .rounds = 200u }, true, true, LINKER_WITHIN },
        { "relinks of equal daemons in three blocks of four rounds a hold", { .rounds = 12u }, true, true, LINKER_WITHIN },
        { "a relink that wasn't checked", { .rounds = 200u, .outputs = LINKER_UNCHECKED }, true, true, LINKER_FAULT },
        { "a relink of which only the string was checked", { .rounds = 200u, .outputs = LINKER_STRING_ALONE }, true, true, LINKER_WITHIN },
        { "relinks of a head 3% slower", { .rounds = 200u, .head = 30u }, true, true, LINKER_OVER },
        { "relinks of equal builds, whose daemons differ", { .rounds = 100u, .spread = 350u }, true, true, LINKER_OPEN },
        { "relinks of equal builds, whose sets of files differ by 10%", { .rounds = 200u, .files = 10u }, true, true, LINKER_WITHIN },
        { "a relink that isn't a fresh link's", { .rounds = 200u, .outputs = LINKER_WRONG }, true, true, LINKER_FAULT },
        { "a daemon of the head that links in full once", { .rounds = 200u, .fault = 'p' }, true, true, LINKER_FAULT },
        { "a head that links the edit back in full", { .rounds = 200u, .fault = 'b' }, true, true, LINKER_FAULT },
        { "a head that patches as often, but the other edit", { .rounds = 200u, .fault = 'd' }, true, true, LINKER_FAULT },
        { "daemons that do now the one and now the other", { .rounds = 200u, .fault = 'h' }, true, true, LINKER_FAULT },
        { "daemons of both that link the edit back in full", { .rounds = 200u, .fault = 'f' }, true, true, LINKER_WITHIN },
        { "a daemon that patched more often than it relinked", { .rounds = 200u, .fault = '3' }, true, false, LINKER_WITHIN },
        { "an edit without an object", { .rounds = 200u, .fault = 'n' }, true, true, LINKER_FAULT },
        { "an edit without an object and with samples", { .rounds = 200u, .fault = 'N' }, true, false, LINKER_WITHIN },
        { "a daemon twice", { .rounds = 200u, .fault = 'r' }, true, false, LINKER_WITHIN },
        { "two daemons with one set of files", { .rounds = 200u, .fault = 's' }, true, false, LINKER_WITHIN },
        { "daemons that keep their sets of files", { .rounds = 200u, .fault = 'D' }, true, false, LINKER_WITHIN },
        { "relinks that end within a block of rounds", { .rounds = 202u }, true, false, LINKER_WITHIN },
        { "a daemon with a set of files that isn't there", { .rounds = 200u, .fault = 'S' }, true, false, LINKER_WITHIN },
        { "a daemon with four relinks", { .rounds = 200u, .fault = '4' }, true, false, LINKER_WITHIN },
        { "a missing round of relinks", { .rounds = 200u, .fault = 'm' }, true, false, LINKER_WITHIN },
    };
    bool ok = true;
    for (size_t i = 0u; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        const LinkerTest* const test = &cases[i].test;
        const uint32_t which = cases[i].relink ? relink : 1u;
        for (uint32_t hold = 0u; ok && hold < BUSTER_LINKER_HOLDS; hold += 1u)
        {
            ok = linker_test_samples(work, settings, (LinkerCell){ .row = which, .attempt = hold }, *test);
        }
        LinkerRow* row = linker_row(work, settings, which);
        const LinkerInterval head = linker_ask(row, LINKER_HEAD);
        const LinkerInterval one = linker_rounds(row, LINKER_HEAD, 0u, row->ends[0]);
        const LinkerInterval again[2] = { linker_ask(row, LINKER_MAIN_AGAIN), linker_ask(row, LINKER_HEAD_AGAIN) };
        const double expected = cases[i].relink ? 0.001 * (double)test->head : ((double)test->head + 0.5 * (double)test->head_again - 0.5 * (double)test->main_again) / 1070.0;
        bool near = fabs(head.middle - 1.0 - expected) < (test->spread != 0u ? 0.1 : 0.004);
        near = near && (cases[i].relink || (fabs(again[0].middle - 1.0 - (double)test->main_again / 1070.0) < 0.004 && fabs(again[1].middle - 1.0 - (double)test->head_again / 1070.0) < 0.004));
        // A daemon is one sample. Its five relinks as five would halve the interval.
        near = near && (test->spread == 0u || (0.5 * (one.upper - one.lower) > 0.03 && 0.5 * (one.upper - one.lower) < 0.07));
        const uint32_t rounds = cases[i].whole && test->fault != 'n' ? BUSTER_LINKER_HOLDS * test->rounds : 0u;
        ok = ok && row->rounds == rounds && row->complete == cases[i].whole && (!cases[i].whole || ((rounds == 0u || near) && linker_verdict(row) == cases[i].verdict));
        if (!ok)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: --linker, %s: %u rounds, %.4f [%.4f, %.4f], again %.4f and %.4f, verdict %d\n", cases[i].what, row->rounds, head.middle, head.lower, head.upper,
                    again[0].middle, again[1].middle, (int)linker_verdict(row));
        }
        free(row);
    }
    *count = sizeof(cases) / sizeof(cases[0]);
    // A wrong program stays one, whatever a later hold wrote.
    ok = ok && linker_test_samples(work, settings, (LinkerCell){ 0 }, (LinkerTest){ .rounds = 200u, .outputs = LINKER_WRONG });
    for (uint32_t hold = 1u; ok && hold < BUSTER_LINKER_HOLDS; hold += 1u)
    {
        // Three holds don't complete a row.
        LinkerRow* const some = linker_row(work, settings, 0u);
        ok = !some->complete && linker_test_samples(work, settings, (LinkerCell){ .attempt = hold }, (LinkerTest){ .rounds = 200u });
        free(some);
    }
    LinkerRow* row = linker_row(work, settings, 0u);
    ok = ok && row->complete && row->rounds == 200u * BUSTER_LINKER_HOLDS && row->outputs == LINKER_WRONG && linker_verdict(row) == LINKER_FAULT;
    free(row);
    return ok && wfs_shell("rm '%s'/raw/*.raw", work) == 0;
}

// Equal builds whose holds read 0.8% apart, each of them all alike. By their rounds they are level at once, but the holds are what
// counts: three don't decide it, and twenty show how little that is.
static bool linker_test_holds(const char* work, const LinkerSettings* settings)
{
    static const uint32_t heads[3] = { 0u, 8u, 4u };
    bool good = true;
    for (uint32_t hold = 0u; good && hold < BUSTER_LINKER_TRIES; hold += 1u)
    {
        good = linker_test_samples(work, settings, (LinkerCell){ .attempt = hold }, (LinkerTest){ .rounds = 200u, .head = heads[hold % 3u] });
        LinkerRow* const row = linker_row(work, settings, 0u);
        // The interval of 0, 8 and 4 thousandths of 1.07, whose deviation is 4: 4.303 * 4 / sqrt(3). Of all twenty it is 3.434, and t 2.093.
        // Both are a fifth wider.
        const LinkerInterval head = linker_ask(row, LINKER_HEAD);
        const double reach = 1070.0 * 0.5 * log(head.upper / head.lower);
        const bool near = fabs(reach / (hold == 2u ? 11.93 : 1.928) - 1.0) < 0.03 && linker_rounds(row, LINKER_HEAD, 0u, row->rounds).upper < BUSTER_LINKER_LIMIT;
        good = good && ((hold != 2u && hold + 1u != BUSTER_LINKER_TRIES) || (near && linker_verdict(row) == (hold == 2u ? LINKER_OPEN : LINKER_WITHIN)));
        free(row);
    }
    if (!good)
    {
        fputs("wf_bench --self-test FAIL: --linker, holds that differ by more than their rounds explain\n", stderr);
    }
    // A long hold and four short ones that disagree with it. Most rounds are the long one's, so their middle is too, and the holds'
    // interval around it would be on one side of the limit. Around the holds' own middle it's on both.
    static const struct
    {
        uint32_t longest;
        uint32_t others;
        LinkerVerdict moved; // the verdict with the holds' interval around the rounds' middle
    } uneven[] = {
        { 0u, 13u, LINKER_WITHIN },
        { 24u, 11u, LINKER_OVER },
    };
    for (size_t i = 0u; good && i < sizeof(uneven) / sizeof(uneven[0]); i += 1u)
    {
        double means[BUSTER_LINKER_HOLDS];
        for (uint32_t hold = 0u; good && hold < BUSTER_LINKER_HOLDS; hold += 1u)
        {
            const LinkerTest test = { .rounds = hold == 0u ? 1900u : 40u, .head = hold == 0u ? uneven[i].longest : uneven[i].others };
            good = linker_test_samples(work, settings, (LinkerCell){ .attempt = hold }, test);
            means[hold] = log1p((double)test.head / 1070.0);
        }
        LinkerRow* const row = linker_row_until(work, settings, 0u, BUSTER_LINKER_HOLDS);
        const LinkerInterval head = linker_ask(row, LINKER_HEAD);
        const LinkerInterval rounds = linker_rounds(row, LINKER_HEAD, 0u, row->rounds);
        const LinkerInterval holds = linker_holds(means, BUSTER_LINKER_HOLDS);
        const double reach = sqrt(holds.upper / holds.lower);
        const LinkerInterval moved = linker_wider(linker_span(rounds, (LinkerInterval){ .lower = rounds.middle / reach, .upper = rounds.middle * reach }));
        const LinkerInterval all = linker_wider(linker_span(rounds, holds));
        good = good && linker_judge(false, true, moved, BUSTER_LINKER_LIMIT) == uneven[i].moved && linker_verdict(row) == LINKER_OPEN && fabs(head.middle - rounds.middle) < 1e-12;
        good = good && fabs(head.lower - all.lower) < 0.0005 && fabs(head.upper - all.upper) < 0.0005;
        if (!good)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: --linker, a long hold and four short ones: %.4f [%.4f, %.4f], the holds' [%.4f, %.4f], moved [%.4f, %.4f], verdict %d\n", head.middle, head.lower,
                    head.upper, holds.lower, holds.upper, moved.lower, moved.upper, (int)linker_verdict(row));
        }
        free(row);
    }
    return good && wfs_shell("rm '%s'/raw/*.raw", work) == 0;
}

// A row is timed as long as it's open by its own limit. With the same samples, on both sides of 1%, a noisy row is within its 2% after five
// holds and gets no more, and the other row of its input goes on.
static bool linker_test_limits(const char* work, const LinkerSettings* settings)
{
    const LinkerTest divided = { .rounds = 200u, .head = 11u, .swing = 11u };
    LinkerSettings own = *settings;
    own.only = "sqlite_g";
    const uint32_t noisy = linker_test_row("sqlite_g-default");
    const uint32_t other = linker_test_row("sqlite_g-one");
    bool good = linker_is_noisy(noisy) && !linker_is_noisy(other);
    for (uint32_t attempt = 0u; good && attempt < BUSTER_LINKER_HOLDS; attempt += 1u)
    {
        good = linker_test_next(work, &own, wfb_text("sqlite_g-default-%u", attempt)) && linker_test_samples(work, settings, (LinkerCell){ .row = noisy, .attempt = attempt }, divided);
        good = good && linker_test_next(work, &own, wfb_text("sqlite_g-one-%u", attempt)) && linker_test_samples(work, settings, (LinkerCell){ .row = other, .attempt = attempt }, divided);
    }
    good = good && linker_needs(work, &own, noisy) == BUSTER_LINKER_TRIES && linker_test_next(work, &own, wfb_text("sqlite_g-one-%u", BUSTER_LINKER_HOLDS));
    if (!good)
    {
        fputs("wf_bench --self-test FAIL: --linker, how long a noisy row is timed\n", stderr);
    }
    return good;
}

// The order of work: every row once, every row again, and then a row that is open until it's decided or has had twenty holds.
static bool linker_test_order(const char* work, const LinkerSettings* settings, uint32_t relink)
{
    const LinkerTest level = { .rounds = 200u };
    const LinkerTest divided = { .rounds = 200u, .head = 11u, .swing = 11u };
    const LinkerCell cells[3] = { { .row = 0u }, { .row = 1u }, { .row = relink } };
    // The estimate has each row's five holds, and later the three to the next look of the one that is open.
    const double cell_s = 1e-9 * (double)BUSTER_LINKER_CELL_NS;
    bool good = fabs(linker_left(work, settings) - BUSTER_LINKER_HOLDS * 3.0 * cell_s) < 1e-6;
    // Only a daemon that patches relinks more often.
    good = good && linker_ways(relink) == BUSTER_LINKER_PATCH_WAYS && linker_ways(linker_test_row("constant-buster_self")) == BUSTER_LINKER_WAYS;
    for (uint32_t attempt = 0u; good && attempt < BUSTER_LINKER_HOLDS; attempt += 1u)
    {
        for (uint32_t i = 0u; good && i < 3u; i += 1u)
        {
            LinkerCell cell = cells[i];
            cell.attempt = attempt;
            good = linker_test_next(work, settings, linker_cell_name(cell)) && linker_test_samples(work, settings, cell, i == 1u ? divided : level);
        }
    }
    good = good && fabs(linker_left(work, settings) - 3.0 * cell_s) < 1e-6;
    // Between two looks nothing looks at a row: these heads are open after five to eight holds and over 1% after nine, and get the next ones
    // all the same, up to the look after eleven.
    static const uint32_t between[] = { 10u, 4u, 20u, 40u, 16u, 40u, 20u, 40u, 40u };
    for (uint32_t attempt = 0u; good && attempt < sizeof(between) / sizeof(between[0]); attempt += 1u)
    {
        good = linker_test_samples(work, settings, (LinkerCell){ .row = 1u, .attempt = attempt }, (LinkerTest){ .rounds = 200u, .head = between[attempt] });
        LinkerRow* const row = linker_row_until(work, settings, 1u, attempt + 1u);
        good = good && (attempt + 1u < BUSTER_LINKER_HOLDS || (linker_verdict(row) == (attempt == 8u ? LINKER_OVER : LINKER_OPEN) && linker_test_next(work, settings, wfb_text("hello_pie-one-%u", attempt + 1u))));
        free(row);
    }
    // A row that nothing decides ends after the last hold, and that is no pass.
    for (uint32_t attempt = 0u; good && attempt < BUSTER_LINKER_TRIES; attempt += 1u)
    {
        good = linker_test_samples(work, settings, (LinkerCell){ .row = 1u, .attempt = attempt }, (LinkerTest){ .rounds = 200u, .head = attempt % 2u == 0u ? 0u : 28u });
    }
    good = good && linker_test_next(work, settings, "");
    fflush(stdout);
    const int out = dup(1);
    const int nowhere = open("/dev/null", O_WRONLY | O_CLOEXEC);
    dup2(nowhere, 1);
    const int undecided = linker_print(work, settings);
    for (uint32_t attempt = 0u; good && attempt < BUSTER_LINKER_HOLDS; attempt += 1u)
    {
        good = linker_test_samples(work, settings, (LinkerCell){ .row = 1u, .attempt = attempt }, level);
    }
    good = good && wfs_shell("cd '%s/raw' && rm hello_pie-one-[5-9].raw hello_pie-one-1[0-9].raw", work) == 0;
    const int within = linker_print(work, settings);
    fflush(stdout);
    dup2(out, 1);
    close(out);
    close(nowhere);
    if (good && (undecided != 1 || within != 0))
    {
        fprintf(stderr, "wf_bench --self-test FAIL: --linker, the report ends with %d for an undecided row and with %d for none\n", undecided, within);
    }
    return good && undecided == 1 && within == 0;
}

// The interval against numpy's numbers, of 0 to 99 thousandths and of small values of which every eighth is 0.5 too long. And two
// equal builds read level: five times four runs with a long tail, each in all 24 orders, so that every run was the head's as
// often as main's.
// A program whose first string grows, though no run of it reads the string: the output is right for the edit there and for the one
// back, and wrong once the old text stands there, or once the code leads to another string. Neither changes what the program does.
// The string behind it moves, and what leads there too.
static bool linker_test_string(const char* work)
{
    // Two more references that can't be followed: from a function whose name another one has too, and from a section of a group.
    static const char main_text[] = "const char* first(void);\nconst char* last(void);\n__attribute__((noinline)) static int twice(int count)\n{\n    return count * 3;\n}\n"
                                    "int main(int count, char** arguments)\n{\n    (void)arguments;\n    return count > 9 ? last()[0] + first()[0] + twice(count) : 0;\n}\n";
    static const char text[] = "__attribute__((noinline)) inline const char* grouped(void)\n{\n    return \"the own text\";\n}\n"
                               "extern \"C\" __attribute__((noinline)) const char* last(void)\n{\n    return \"the own text\";\n}\nextern \"C\"\n{\nstatic const char* twice(int count) __asm__(\"twice\");\n__attribute__((noinline, used)) static const char* twice(int count)\n{\n"
                               "    return &\"the own text\"[count & 0];\n}\n}\nextern \"C\" const char* first(void)\n{\n    return \"the other text\";\n}\nextern const char* (*const all[3])(void);\nconst char* (*const all[3])(void) = { first, grouped, last };\n";
    const char* const directory = wfb_text("%s/string", work);
    bool good = wfs_shell("mkdir -p '%s'", directory) == 0 && linker_write_file(wfb_text("%s/main.c", directory), (const uint8_t*)main_text, sizeof(main_text) - 1u) &&
                linker_write_file(wfb_text("%s/a.cc", directory), (const uint8_t*)text, sizeof(text) - 1u) &&
                wfs_shell("cd '%s' && clang -O2 -c main.c a.cc", directory) == 0;
    LinkerObject before = { 0 };
    good = good && linker_object(wfb_text("%s/a.o", directory), &before);
    const uint8_t* const strings = good ? before.bytes + before.sections[linker_string_section(&before)].sh_offset : NULL;
    const uint8_t* const own = good ? memmem(before.bytes, before.size, "the own text", 13u) : NULL;
    const uint8_t* const other = good ? memmem(before.bytes, before.size, "the other text", 15u) : NULL;
    good = own != NULL && other > own;
    const uint64_t start = good ? (uint64_t)(own - strings) : 0u;
    const uint64_t behind = good ? (uint64_t)(other - strings) : 0u;
    good = good && linker_grow(directory, start) && wfs_shell("cd '%s' && clang main.o a.o -o a && clang main.o b.o -o b && ./a && ./b", directory) == 0;
    free(before.bytes);
    LinkerObject objects[2] = { { 0 } };
    LinkerObject programs[2] = { { 0 } };
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        good = good && linker_object(wfb_text("%s/%c.o", directory, 'a' + (int)i), &objects[i]) && linker_object(wfb_text("%s/%c", directory, 'a' + (int)i), &programs[i]);
    }
    for (uint32_t i = 0u; good && i < 2u; i += 1u)
    {
        bool right = true;
        good = linker_string_references(&objects[i], start, &programs[i], &right) == 1u && right;
        good = good && linker_string_references(&objects[i], behind + i, &programs[i], &right) == 1u && right;
        // The other version's text, where this one's belongs.
        good = good && linker_string_references(&objects[i], start, &programs[1u - i], &right) == 1u && !right;
    }
    uint64_t place = 0u;
    good = good && linker_symbol(&programs[1], "last", &place);
    uint8_t* const grown = good ? memmem(programs[1].bytes, programs[1].size, "the own textx", 14u) : NULL;
    good = grown != NULL;
    if (good)
    {
        bool right = true;
        grown[12] = '\0';
        good = linker_string_references(&objects[1], start, &programs[1], &right) == 1u && !right;
        grown[12] = 'x';
        right = true;
        good = good && linker_string_references(&objects[1], start, &programs[1], &right) == 1u && right;
        // The code's reference, four of the seven bytes of its first instruction, leads somewhere else.
        uint32_t stale = 0u;
        const uint8_t* const first = linker_loaded(&programs[1], place, 7u);
        uint8_t* const code = first != NULL ? programs[1].bytes + (first - programs[1].bytes) : NULL;
        for (uint32_t i = 0u; code != NULL && i < 7u; i += 1u)
        {
            code[i] ^= 2u;
            right = true;
            stale += linker_string_references(&objects[1], start, &programs[1], &right) == 1u && !right ? 1u : 0u;
            code[i] ^= 2u;
        }
        good = good && stale == 4u;
    }
    // What a check says of eight outputs: all compared, one left out, one that no reference was followed in, one patched, one wrong.
    static const struct
    {
        LinkerCheck check;
        bool grown;
        LinkerOutputs says;
    } checks[] = {
        { { 8u, 0u, 0u, true }, false, LINKER_SAME_FILE },
        { { 7u, 0u, 0u, true }, false, LINKER_UNCHECKED },
        { { 0u, 0u, 0u, true }, false, LINKER_UNCHECKED },
        { { 8u, 0u, 8u, true }, true, LINKER_SAME_FILE },
        { { 8u, 0u, 7u, true }, true, LINKER_UNCHECKED },
        { { 8u, 0u, 0u, true }, true, LINKER_UNCHECKED },
        { { 7u, 1u, 8u, true }, true, LINKER_STRING_ALONE },
        { { 6u, 1u, 8u, true }, true, LINKER_UNCHECKED },
        { { 8u, 0u, 8u, false }, true, LINKER_WRONG },
        { { 1u, 0u, 1u, false }, false, LINKER_WRONG },
    };
    for (size_t i = 0u; i < sizeof(checks) / sizeof(checks[0]); i += 1u)
    {
        good = good && linker_checked(&checks[i].check, checks[i].grown) == checks[i].says;
    }
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        free(objects[i].bytes);
        free(programs[i].bytes);
    }
    return good;
}

// The order of the verdicts, and what a row shows of two builds whose difference is known. A row that is good enough for a pull
// request, but not on both sides of 1%, gets another hold only if the builds are said to be equal.
static bool linker_test_shows(void)
{
    static const struct
    {
        double lower;
        double upper;
        uint32_t blocks;
        bool fault;
        bool level;
        LinkerVerdict verdict;
        LinkerShows equal;
        LinkerShows delayed;
        bool noisy;
    } cases[] = {
        { 0.995, 1.005, 40u, false, true, LINKER_WITHIN, LINKER_RIGHT, LINKER_FAILED, false },
        { 0.949, 0.975, 40u, false, true, LINKER_WITHIN, LINKER_FAILED, LINKER_FAILED, false },
        { 0.985, 1.004, 40u, false, true, LINKER_WITHIN, LINKER_UNDECIDED, LINKER_FAILED, false },
        { 1.004, 1.016, 40u, false, true, LINKER_OPEN, LINKER_UNDECIDED, LINKER_UNDECIDED, false },
        { 1.014, 1.018, 40u, false, true, LINKER_OVER, LINKER_FAILED, LINKER_RIGHT, false },
        { 1.014, 1.018, 40u, false, false, LINKER_OPEN, LINKER_UNDECIDED, LINKER_UNDECIDED, false },
        { 1.014, 1.018, 7u, false, true, LINKER_OPEN, LINKER_UNDECIDED, LINKER_UNDECIDED, false },
        { 1.014, 1.018, 40u, true, true, LINKER_FAULT, LINKER_FAILED, LINKER_FAILED, false },
        { 0.995, 1.005, 7u, true, false, LINKER_FAULT, LINKER_FAILED, LINKER_FAILED, false },
        { 0.949, 0.975, 40u, false, false, LINKER_OPEN, LINKER_UNDECIDED, LINKER_UNDECIDED, false },
        { 1.004, 1.016, 40u, false, true, LINKER_WITHIN, LINKER_RIGHT, LINKER_FAILED, true },
        { 0.975, 1.016, 40u, false, true, LINKER_WITHIN, LINKER_UNDECIDED, LINKER_FAILED, true },
        { 1.014, 1.024, 40u, false, true, LINKER_OPEN, LINKER_UNDECIDED, LINKER_UNDECIDED, true },
        { 1.021, 1.025, 40u, false, true, LINKER_OVER, LINKER_FAILED, LINKER_RIGHT, true },
        { 0.995, 1.005, 7u, false, true, LINKER_OPEN, LINKER_UNDECIDED, LINKER_UNDECIDED, true },
    };
    bool good = true;
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        const LinkerInterval head = { .middle = 0.5 * (cases[i].lower + cases[i].upper), .lower = cases[i].lower, .upper = cases[i].upper, .blocks = cases[i].blocks };
        const double limit = cases[i].noisy ? BUSTER_LINKER_NOISY_LIMIT : BUSTER_LINKER_LIMIT;
        const LinkerVerdict verdict = linker_judge(cases[i].fault, cases[i].level, head, limit);
        good = good && verdict == cases[i].verdict && linker_shows(verdict, head, true, limit) == cases[i].equal && linker_shows(verdict, head, false, limit) == cases[i].delayed;
    }
    static const double ratios[8] = { 0.982, 1.006, 0.986, 1.003, 0.990, 1.000, 0.994, 0.996 };
    LinkerRow* row = calloc(1u, sizeof(LinkerRow));
    good = good && row != NULL;
    if (good)
    {
        *row = (LinkerRow){ .places = 1u, .block = 1u, .rounds = 8u };
        for (uint32_t i = 0u; i < BUSTER_LINKER_TRIES; i += 1u)
        {
            row->ends[i] = i < 4u ? 2u * (i + 1u) : 8u;
        }
        for (uint32_t i = 0u; i < 4u * 8u; i += 1u)
        {
            row->times[i % 4u][i / 4u] = 1e6 * (i % 2u == 1u ? ratios[i / 4u] : 1.0);
        }
        const LinkerSettings plain = { .equal = false };
        const LinkerSettings equal = { .equal = true };
        good = linker_verdict(row) == LINKER_WITHIN && !linker_goes_on(&plain, row) && linker_goes_on(&equal, row);
        good = good && linker_wants_more(row, 5u, LINKER_RIGHT);
        row->complete = true;
        good = good && !linker_wants_more(row, 5u, LINKER_RIGHT) && linker_wants_more(row, 9u, LINKER_RIGHT) && linker_wants_more(row, 5u, LINKER_UNDECIDED) &&
               !linker_wants_more(row, BUSTER_LINKER_TRIES, LINKER_UNDECIDED);
        // A cell whose rounds are all alike ends once it has enough of them.
        for (uint32_t i = 0u; i < BUSTER_LINKER_ARMS * BUSTER_LINKER_FEWEST; i += 1u)
        {
            row->times[i % BUSTER_LINKER_ARMS][i / BUSTER_LINKER_ARMS] = 1e6;
        }
        row->rounds = BUSTER_LINKER_FEWEST;
        memset(row->ends, 0, sizeof(row->ends));
        good = good && linker_enough(row, wfb_now_ns(), BUSTER_LINKER_CELL_NS);
    }
    free(row);
    return good;
}

// The noisy rows together. Each of them has five holds of eight rounds, whose ratios are the row's, the hold's and a scatter that is none in
// the mean. A slowdown that each row alone may have is too much for all of them, and none in some of them. One that a hold did to all
// rows makes the mean uncertain, although no row's own interval shows that they had it in common.
static bool linker_test_together(void)
{
    static const struct
    {
        uint32_t rows;
        uint32_t slow; // so many of them, by `by`
        double by;
        double hold; // what the third pass did to all of them
        LinkerVerdict verdict;
        LinkerVerdict row; // of a slow one alone
        char fault;        // the last noisy row has no fifth pass ('p') or a time that is no number ('n')
    } cases[] = {
        { 18u, 0u, 0.0, 0.0, LINKER_WITHIN, LINKER_WITHIN, 0 },
        { 18u, 18u, 0.012, 0.0, LINKER_OVER, LINKER_WITHIN, 0 },
        { 18u, 18u, 0.010, 0.0, LINKER_OPEN, LINKER_WITHIN, 0 },
        { 18u, 6u, 0.015, 0.0, LINKER_WITHIN, LINKER_WITHIN, 0 },
        { 18u, 18u, 0.006, 0.012, LINKER_OPEN, LINKER_WITHIN, 0 },
        { 8u, 8u, 0.012, 0.0, LINKER_OVER, LINKER_WITHIN, 0 },
        { 7u, 7u, 0.012, 0.0, LINKER_WITHIN, LINKER_WITHIN, 0 },
        { 18u, 0u, 0.0, 0.0, LINKER_OPEN, LINKER_WITHIN, 'p' },
        { 18u, 0u, 0.0, 0.0, LINKER_OPEN, LINKER_WITHIN, 'n' },
    };
    LinkerRow* const row = calloc(1u, sizeof(LinkerRow));
    bool good = row != NULL;
    for (size_t i = 0u; good && i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        // As in a report, some are in one table and some in another, and a row that isn't noisy counts nowhere.
        LinkerTable tables[2] = { { 0 }, { 0 } };
        for (uint32_t which = 0u; which <= cases[i].rows; which += 1u)
        {
            *row = (LinkerRow){ .places = 1u, .block = 1u, .rounds = 8u * BUSTER_LINKER_HOLDS, .noisy = which < cases[i].rows };
            const double slower = which < cases[i].slow ? cases[i].by : row->noisy ? 0.0 : 0.5;
            for (uint32_t round = 0u; round < row->rounds; round += 1u)
            {
                const double scatter = 0.001 * ((double)(round % 8u) - 3.5) + (round / 8u == 2u ? cases[i].hold : 0.0);
                for (uint32_t arm = 0u; arm < BUSTER_LINKER_ARMS; arm += 1u)
                {
                    row->times[arm][round] = 1e6 * (arm % 2u == 1u ? exp(slower + scatter) : 1.0);
                }
            }
            for (uint32_t hold = 0u; hold < BUSTER_LINKER_TRIES; hold += 1u)
            {
                row->ends[hold] = hold < BUSTER_LINKER_HOLDS ? 8u * (hold + 1u) : row->rounds;
            }
            good = good && (which != 0u || linker_verdict(row) == cases[i].row);
            if (which + 1u == cases[i].rows && cases[i].fault != 0)
            {
                row->ends[BUSTER_LINKER_HOLDS - 1u] = cases[i].fault == 'p' ? row->ends[BUSTER_LINKER_HOLDS - 2u] : row->ends[BUSTER_LINKER_HOLDS - 1u];
                row->times[1][3] = cases[i].fault == 'n' ? NAN : row->times[1][3];
            }
            linker_join(&tables[which % 2u].together, row);
        }
        fflush(stdout);
        const int out = dup(1);
        const int nowhere = open("/dev/null", O_WRONLY | O_CLOEXEC);
        dup2(nowhere, 1);
        const char* evidence = "";
        const LinkerVerdict verdict = linker_conclude_together(tables, 2u, &evidence);
        fflush(stdout);
        dup2(out, 1);
        close(out);
        close(nowhere);
        // Only all of them, each with its numbers, are evidence, and it says the same.
        const char* const word = cases[i].verdict == LINKER_WITHIN ? " together within " : cases[i].verdict == LINKER_OVER ? " together over " : " together undecided ";
        good = good && verdict == cases[i].verdict && (cases[i].rows == BUSTER_LINKER_NOISY && cases[i].fault == 0 ? strstr(evidence, word) != NULL : evidence[0] == '\0');
        if (!good)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: --linker: the noisy rows together, case %zu: %d\n", i, (int)verdict);
        }
    }
    free(row);
    return good;
}

// Rounds that repeat each other say nothing new: blocks of ten rounds with one ratio each. Eight that say "within" if each round
// counts, and are open as the eight that they are. Four that a cell would end with, if each round counted.
static bool linker_test_blocks(void)
{
    static const double ratios[2][8] = { { 0.9985, 1.0005, 1.0030, 1.0055, 1.0070, 1.0090, 1.0120, 1.0130 }, { 0.996, 0.998, 1.002, 1.004 } };
    LinkerRow* row = calloc(1u, sizeof(LinkerRow));
    bool good = row != NULL;
    for (uint32_t set = 0u; good && set < 2u; set += 1u)
    {
        *row = (LinkerRow){ .places = 1u, .block = 10u, .rounds = set == 0u ? 80u : 40u };
        double rounds[80];
        double blocks[8];
        for (uint32_t round = 0u; round < row->rounds; round += 1u)
        {
            blocks[round / 10u] = log(ratios[set][round / 10u]);
            rounds[round] = blocks[round / 10u];
            for (uint32_t arm = 0u; arm < BUSTER_LINKER_ARMS; arm += 1u)
            {
                row->times[arm][round] = 1e6 * (arm % 2u == 1u ? ratios[set][round / 10u] : 1.0);
            }
        }
        const LinkerInterval each = linker_interval(rounds, row->rounds);
        const LinkerInterval alone = linker_interval(blocks, row->rounds / 10u);
        const LinkerInterval both = linker_rounds(row, LINKER_HEAD, 0u, row->rounds);
        const double reach = 0.5 * log(each.upper / each.lower);
        good = both.blocks == row->rounds / 10u && fabs(both.lower - alone.lower) < 1e-12 && fabs(both.upper - alone.upper) < 1e-12 && reach < 0.25 * log(alone.upper / alone.lower);
        good = good && !linker_enough(row, wfb_now_ns(), BUSTER_LINKER_CELL_NS);
        good = good && (set == 0u ? each.upper <= BUSTER_LINKER_LIMIT && linker_verdict(row) == LINKER_OPEN : reach <= BUSTER_LINKER_NARROW);
        // Each hold has its own blocks, and its last one takes what is left over: 47 rounds and 33 are four blocks and three.
        row->ends[0] = 47u;
        row->ends[1] = 80u;
        good = good && (set != 0u || linker_rounds(row, LINKER_HEAD, 0u, row->rounds).blocks == 7u);
        // Rounds with files of their own are samples themselves.
        *row->ends = 0u;
        row->ends[1] = 0u;
        row->block = 1u;
        good = good && fabs(linker_rounds(row, LINKER_HEAD, 0u, row->rounds).upper - each.upper) < 1e-12;
    }
    free(row);
    return good;
}

static bool linker_test_estimate(void)
{
    static const double known[2][3] = { { 1.050745592, 1.042681442, 1.058872111 }, { 1.001143320, 1.000969515, 1.001317155 } };
    bool good = true;
    for (uint32_t set = 0u; set < 2u; set += 1u)
    {
        double values[100];
        for (uint32_t i = 0u; i < 100u; i += 1u)
        {
            values[i] = set == 0u ? 0.001 * (double)((i * 37u) % 100u) : 0.002 * (double)((i * 37u) % 50u) / 50.0 + (i % 8u == 0u ? 0.5 : 0.0);
        }
        const LinkerInterval interval = linker_interval(values, 100u);
        good = good && fabs(interval.middle - known[set][0]) < 1e-8 && fabs(interval.lower - known[set][1]) < 1e-8 && fabs(interval.upper - known[set][2]) < 1e-8;
    }
    // Of 0, 12, 12 and 12 thousandths the mean is 9, the deviation 6, and the interval reaches 3.182 * 6 / sqrt(4). One hold says nothing.
    static const double means[4] = { 0.0, 0.012, 0.012, 0.012 };
    const LinkerInterval holds = linker_holds(means, 4u);
    good = good && fabs(log(holds.middle) - 0.009) < 1e-9 && fabs(log(holds.lower) + 0.000546) < 1e-9 && fabs(log(holds.upper) - 0.018546) < 1e-9;
    good = good && linker_holds(means, 1u).upper == INFINITY && linker_holds(means, 0u).upper == INFINITY;
    LinkerRow* row = calloc(1u, sizeof(LinkerRow));
    if (row != NULL)
    {
        row->places = 1u;
        row->block = 1u;
        for (uint32_t i = 0u; i < 256u; i += 1u)
        {
            const uint32_t order[4] = { i % 4u, i / 4u % 4u, i / 16u % 4u, i / 64u % 4u };
            const bool each_once = ((1u << order[0]) | (1u << order[1]) | (1u << order[2]) | (1u << order[3])) == 15u;
            for (uint32_t k = 0u; each_once && k < 5u; k += 1u)
            {
                const double runs[4] = { 1.0 + 0.001 * k, 1.0 + 0.0005 * k * k, 1.002 + 0.002 * k + (k % 3u == 0u ? 0.1 : 0.0), 1.004 };
                for (uint32_t arm = 0u; arm < 4u; arm += 1u)
                {
                    row->times[arm][row->rounds] = 1e6 * runs[order[arm]];
                }
                row->rounds += 1u;
            }
        }
        good = good && row->rounds == 120u && fabs(linker_ask(row, LINKER_HEAD).middle - 1.0) < 1e-12;
    }
    good = good && row != NULL;
    free(row);
    return good;
}

// A linker gets one socket, its own, and none of Buster's other settings, whatever this process has.
static bool linker_test_environment(void)
{
    bool good = setenv("BUSTER_LD_SOCKET", "/somebody/else", 1) == 0 && setenv("BUSTER_HUGE_PAGES", "never", 1) == 0 && setenv("WF_BENCH_KEPT", "yes", 1) == 0;
    static const char* const sockets[2] = { NULL, "/its/own" };
    for (uint32_t i = 0u; good && i < 2u; i += 1u)
    {
        char** const environment = linker_environment(sockets[i]);
        uint32_t settings = 0u;
        uint32_t own = 0u;
        uint32_t kept = 0u;
        for (size_t v = 0u; environment[v] != NULL; v += 1u)
        {
            settings += strncmp(environment[v], "BUSTER_", 7u) == 0 ? 1u : 0u;
            own += strcmp(environment[v], "BUSTER_LD_SOCKET=/its/own") == 0 ? 1u : 0u;
            kept += strcmp(environment[v], "WF_BENCH_KEPT=yes") == 0 ? 1u : 0u;
        }
        good = settings == i && own == i && kept == 1u;
        free(environment);
    }
    char* const works[] = { "/bin/sh", "-c", "exit 0", NULL };
    char* const fails[] = { "/bin/sh", "-c", "exit 3", NULL };
    good = good && !linker_fails(works, environ) && linker_fails(fails, environ);
    return unsetenv("BUSTER_LD_SOCKET") == 0 && unsetenv("BUSTER_HUGE_PAGES") == 0 && unsetenv("WF_BENCH_KEPT") == 0 && good;
}

// What the outputs' comparison leaves for the receipt: an end if its control has held, and else only its failure.
static bool linker_test_told(const char* work)
{
    bool good = wfs_shell("cd '%s' && mkdir -p told/base.out told/head.out && for a in base head; do echo c t > told/$a.out/revision && echo x > told/$a.out/buster-ld && echo y > told/$a.out/buster-ldc || exit 1; done", work) == 0;
    const int out = dup(1);
    for (uint32_t failed = 0u; failed < 2u; failed += 1u)
    {
        fflush(stdout);
        const int file = open(wfb_text("%s/told/said", work), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        good = good && out >= 0 && file >= 0 && dup2(file, 1) == 1 && linker_tell_outputs(wfb_text("%s/told", work), failed != 0u ? "somebody else links" : NULL) == (failed == 0u);
        (void)dup2(out, 1);
        close(file);
        good = good && wfs_shell("cd '%s/told' && [ $(grep -c '^evidence program ' said) = 4 ] && [ \"$(tail -n 1 said)\" = '%s' ] && [ $(grep -c '^evidence end' said) = %u ]", work, failed != 0u ? "evidence void somebody else links" : "evidence end",
                                 1u - failed) == 0;
    }
    close(out);
    return wfs_shell("rm -rf '%s/told'", work) == 0 && good;
}

static void linker_test_settings(const char* directory)
{
    (void)linker_settings(directory);
}

// A report of a comparison without a row.
static void linker_test_nothing(const char* directory)
{
    const LinkerSettings settings = { .only = "nothing", .base = "b", .head = "h", .identity = "0123456789abcdef", .linked = "fedcba9876543210" };
    exit(linker_print(directory, &settings));
}

// A selection that names something else is refused, and so are samples with a line, a word or a number that the harness doesn't write.
static bool linker_test_strict(const char* work, const LinkerSettings* settings, uint32_t relink)
{
    static const char* const right[] = { "all", "daemon", "hello_pie", "hello_pie,raddbg-one,letter-synth_o" };
    static const char* const wrong[] = { "", ",", "helo_pie", "hello_pie,letter-synht_o", "hello_pie,", "hello_pie,,raddbg", "hello_pie,hello_pie", "hello_pie-two", "hello", "all,hello_pie", "string-hello_pie" };
    bool good = true;
    for (size_t i = 0u; good && i < sizeof(right) / sizeof(right[0]); i += 1u)
    {
        good = !wfs_test_refuses(linker_expect_only, right[i]);
    }
    for (size_t i = 0u; good && i < sizeof(wrong) / sizeof(wrong[0]); i += 1u)
    {
        good = wfs_test_refuses(linker_expect_only, wrong[i]);
    }
    good = good && wfs_shell("echo 'hello_pie b h' > '%s/manifest'", work) == 0 && !wfs_test_refuses(linker_test_settings, work);
    good = good && wfs_shell("echo 'helo_pie b h' > '%s/manifest'", work) == 0 && wfs_test_refuses(linker_test_settings, work) && wfs_test_refuses(linker_test_nothing, work);
    // The first leaves the samples as they are.
    static const char* const edits[] = { "s/x/x/", "3i something else", "3s/$/ more/", "3s/=/=0/", "3s/wall_ns=/wall_ns=-/", "$a sample round=0 run=0 wall_ns=5", "$p", "$!b; s/$/ more/", "1i complete" };
    for (uint32_t kind = 0u; good && kind < 2u; kind += 1u)
    {
        const uint32_t row = kind == 0u ? 0u : relink;
        for (size_t i = 0u; good && i < sizeof(edits) / sizeof(edits[0]); i += 1u)
        {
            good = linker_test_samples(work, settings, (LinkerCell){ .row = row }, (LinkerTest){ .rounds = 200u }) && wfs_shell("sed -i '%s' '%s/raw/%s.raw'", edits[i], work, linker_cell_name((LinkerCell){ .row = row })) == 0;
            LinkerRow* const read = linker_row(work, settings, row);
            good = good && (read->rounds == 200u) == (i == 0u);
            free(read);
            if (!good)
            {
                fprintf(stderr, "wf_bench --self-test FAIL: --linker, samples after `%s`\n", edits[i]);
            }
        }
    }
    // The receipt's own line has to be whole too.
    good = good && linker_test_samples(work, settings, (LinkerCell){ 0 }, (LinkerTest){ .rounds = 200u }) && wfs_shell("truncate -s -1 '%s/raw/%s.raw'", work, linker_cell_name((LinkerCell){ 0 })) == 0;
    LinkerRow* const cut = linker_row(work, settings, 0u);
    good = good && cut->rounds == 0u;
    free(cut);
    return wfs_shell("rm -f '%s'/raw/*.raw", work) == 0 && good;
}

// A comparison is judged by the wf_bench that timed it: another one takes this process over, and this one goes on. If the directory has
// none, or neither is the one of the manifest, or the manifest names none, nothing is judged.
static bool linker_test_becomes(const char* work)
{
    static const char another[] = "#!/bin/sh\ntest \"$1 $2 ${3##*/}\" = '--linker report own' && exit 7\n";
    static const struct
    {
        bool present;     // another wf_bench is in the directory
        const char* says; // whose hash the manifest has
        int ends;
    } cases[] = {
        { true, "another", 7 },
        { false, "this", 0 },
        { true, "this", 0 },
        { false, "another", 1 },
        { true, "a third", 1 },
        { true, "none", 1 },
    };
    const char* const directory = wfb_text("%s/own", work);
    const char* const own = wfb_text("%s/wf_bench", directory);
    bool good = wfs_shell("mkdir -p '%s'", directory) == 0;
    for (size_t i = 0u; good && i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        good = linker_write_file(own, (const uint8_t*)another, sizeof(another) - 1u) && chmod(own, 0755) == 0;
        const char* const says = cases[i].says;
        const char* const hash = strcmp(says, "another") == 0 ? linker_file_hash(own) : linker_file_hash(strcmp(says, "this") == 0 ? wfb_text("/proc/%ld/exe", (long)getpid()) : "/dev/null");
        good = good && wfs_shell("printf 'all b h\\n%s  %s\\n' > '%s/manifest'", hash, strcmp(says, "none") == 0 ? "sources" : "wf_bench", directory) == 0 && (cases[i].present || unlink(own) == 0);
        fflush(NULL);
        const pid_t child = good ? fork() : -1;
        if (child == 0)
        {
            (void)wfb_silence_stderr();
            linker_become(directory);
            _exit(0);
        }
        int status = -1;
        good = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == cases[i].ends;
        if (!good)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: --linker, a comparison that %s wf_bench timed ends with status %d\n", says, status);
        }
    }
    return good;
}

static int wfb_self_test_linker(void)
{
    char* work = wfb_corpora_ask("mktemp -d");
    LinkerSettings settings = { .only = "hello_pie,letter-synth_o", .base = "b", .head = "h", .identity = "0123456789abcdef", .linked = "fedcba9876543210" };
    const uint32_t relink = linker_test_row("letter-synth_o");
    size_t sets = 0u;
    bool ok = work[0] != '\0' && relink < BUSTER_LINKER_ROWS && wfs_shell("mkdir -p '%s/raw'", work) == 0 && linker_test_next(work, &settings, "hello_pie-default-0");
    ok = ok && linker_test_sets(work, &settings, relink, &sets) && linker_test_holds(work, &settings);
    const bool alone = linker_test_environment() && linker_test_told(work);
    if (!alone)
    {
        fputs("wf_bench --self-test FAIL: --linker, the environment of a link, or what is told of the outputs\n", stderr);
    }
    ok = ok && alone && linker_test_strict(work, &settings, relink);
    const bool ordered = ok && linker_test_limits(work, &settings) && linker_test_order(work, &settings, relink);
    // What is linked: another object or another word of a link line is another identity.
    settings.only = "hello_pie";
    bool bound = ordered && wfs_shell("cd '%s' && mkdir hello && echo 'aa  ./hello.o' > hello/complete && printf -- '-o\\n@OUT@\\nhello/hello.o\\n' > hello_pie.line", work) == 0;
    const char* linked = linker_identity(work, &settings);
    bound = bound && strlen(linked) == 16u && strcmp(linked, linker_identity(work, &settings)) == 0;
    bound = bound && wfs_shell("cd '%s' && echo -lm >> hello_pie.line", work) == 0 && strcmp(linked, linker_identity(work, &settings)) != 0;
    linked = linker_identity(work, &settings);
    bound = bound && wfs_shell("cd '%s' && echo 'bb  ./hello.o' > hello/complete", work) == 0 && strcmp(linked, linker_identity(work, &settings)) != 0 && strlen(linker_identity(work, &settings)) == 16u;
    // One part that is missing leaves no identity: an object of the system, a library in the middle, and the objects' own list.
    const int hidden = wfb_silence_stderr();
    const char* path = wfb_text("%s", getenv("PATH") != NULL ? getenv("PATH") : "/usr/bin:/bin");
    bound = bound && wfs_shell("cd '%s' && cp hello_pie.line kept && echo /nowhere/crt1.o >> hello_pie.line", work) == 0 && linker_identity(work, &settings)[0] == '\0';
    bound = bound && wfs_shell("cd '%s' && mv kept hello_pie.line && mkdir bin && printf '#!/bin/sh\\ncase $1 in *libm.so.6) echo /nowhere/libm.so.6;; *) echo /bin/sh;; esac\\n' > bin/clang && chmod +x bin/clang", work) == 0;
    bound = bound && setenv("PATH", wfb_text("%s/bin:%s", work, path), 1) == 0 && linker_identity(work, &settings)[0] == '\0' && setenv("PATH", path, 1) == 0;
    bound = bound && strlen(linker_identity(work, &settings)) == 16u && unlink(wfb_text("%s/hello/complete", work)) == 0 && linker_identity(work, &settings)[0] == '\0';
    wfb_restore_stderr(hidden);
    // A CPU that isn't there ends a cell, and so does a process that may use one CPU alone. This one stays where it was.
    cpu_set_t before;
    cpu_set_t some;
    CPU_ZERO(&some);
    CPU_SET(CPU_SETSIZE - 1, &some);
    const int saved = wfb_silence_stderr();
    bool pinned = sched_getaffinity(0, sizeof(before), &before) == 0 && !linker_pin(&some);
    int first = 0;
    while (first + 1 < CPU_SETSIZE && !CPU_ISSET(first, &before))
    {
        first += 1;
    }
    CPU_ZERO(&some);
    CPU_SET(first, &some);
    pinned = pinned && linker_pin(&some) && (sysconf(_SC_NPROCESSORS_ONLN) == 1 || !linker_cpus(&some)) && linker_pin(&before);
    wfb_restore_stderr(saved);
    const bool exact = linker_test_estimate() && linker_test_blocks() && linker_test_shows() && linker_test_together();
    const bool followed = linker_test_string(work);
    const bool becomes = linker_test_becomes(work);
    // A hold takes its first row in any case, another one while there is time, and none twice.
    // Each noisy row is there once.
    const uint32_t noisy = linker_test_row("synth_g-default");
    const uint32_t quick = linker_test_row("hello_pie-one");
    bool fits = linker_fits(0u, noisy, BUSTER_LINKER_HOLD_NS) && linker_fits(1u, quick, 0u) && !linker_fits(1u, quick, BUSTER_LINKER_HOLD_NS) && !linker_fits(UINT64_C(1) << quick, quick, 0u);
    fits = fits && linker_fits(UINT64_C(1) << noisy, quick, BUSTER_LINKER_CELL_NS);
    uint32_t scattered = 0u;
    for (uint32_t row = 0u; row < BUSTER_LINKER_ROWS; row += 1u)
    {
        scattered += linker_is_noisy(row) && linker_row_wanted(&(LinkerSettings){ .only = "all" }, row) ? 1u : 0u;
    }
    fits = fits && scattered == BUSTER_LINKER_NOISY && linker_is_noisy(noisy) && !linker_is_noisy(quick);
    if (!bound || !pinned || !exact || !fits || !followed || !becomes)
    {
        fprintf(stderr, "wf_bench --self-test FAIL: --linker: what is linked %d, the CPUs %d, the estimate %d, a hold's rows %d, a string that grows %d, the wf_bench that reports %d\n", (int)bound, (int)pinned, (int)exact, (int)fits, (int)followed,
                (int)becomes);
    }
    ok = ok && ordered && bound && pinned && exact && fits && followed && becomes;
    (void)wfs_shell("rm -rf '%s'", work);
    printf("wf_bench --self-test: --linker %s (%zu sets of samples: the places' own times and a twin's cancel, a build that isn't level with itself decides nothing, a daemon is one sample, and samples that "
           "aren't whole, have another receipt or a line that isn't the harness's don't count; a selection that names nothing or something twice; a wrong program stays one; the order of work, and an undecided row that ends it; other inputs, and a part of them that is missing; a missing "
           "CPU, and one CPU alone; the interval of 100 values, of equal builds with a long tail, and of rounds that repeat each other; what rows of builds show whose difference is known; the noisy rows, each by its own limit and all by their mean; a "
           "string that grows, which is stale or which the code leads past; another wf_bench that has timed a comparison and reports it)\n",
           ok ? "PASS" : "FAIL", sets);
    return ok ? 0 : 1;
}

static int linker_main(const char* self, int count, char** arguments)
{
    int result = 2;
    const char* step = count > 0 ? arguments[0] : "";
    if (strcmp(step, "build") == 0 && (count == 3 || count == 4))
    {
        result = linker_build(arguments[1], arguments[2], count == 4 ? arguments[3] : "HEAD");
    }
    else if (strcmp(step, "send") == 0 && count == 5)
    {
        result = linker_send(arguments[1], arguments[2], arguments[3], arguments[4]);
    }
    else if (strcmp(step, "report") == 0 && count == 2)
    {
        result = linker_report(arguments[1]);
    }
    else if (strcmp(step, "qualify") == 0 && count > 2 && (strcmp(arguments[1], "equal") == 0 || strcmp(arguments[1], "delayed") == 0))
    {
        result = linker_qualify(strcmp(arguments[1], "equal") == 0, (uint32_t)count - 2u, arguments + 2);
    }
    else if (strcmp(step, "outputs") == 0 && count == 3)
    {
        result = linker_compare_outputs(arguments[1], arguments[2]);
    }
    else if (strcmp(step, "run") == 0 && count == 2)
    {
        result = linker_run(arguments[1], self);
    }
    else if (strcmp(step, "hold") == 0 && count == 2)
    {
        result = linker_hold(arguments[1]);
    }
    else
    {
        fputs("usage: wf_bench --linker build DIR INPUTS [REV] | send DIR OWNER TITLE LINK | report DIR | qualify equal|delayed DIR... | outputs BUILT DIR\n", stderr);
    }
    return result;
}
