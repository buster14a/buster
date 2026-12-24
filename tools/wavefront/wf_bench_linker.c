// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --linker, part of wf_bench.c: a change to buster-ld against its merge base on the 9700X, for the 1% gate
// (docs/commands/linker-comparison.md). From the repository, with the inputs `fetch-pinned wavefront INPUTS` lays out:
//
//   wf_bench --linker build DIR INPUTS [REV]      builds REV (HEAD) and its merge base with origin/main, each at four places
//   wf_bench --linker send DIR OWNER TITLE LINK   copies DIR to the 9700X, checks it and starts the timing there
//   wf_bench --linker report DIR                  fetches the samples and prints the tables: 0 every row within 1%, 1 a row
//                                                 that isn't, 3 unfinished
//
// It times whole links of ten inputs, on the default lanes and on one lane pinned to CPU 2, and relinks after an edit of one
// object through the daemon. `send` starts `--linker run DIR` there, which takes the lock for one `--linker hold DIR` after
// another. The first holds make the inputs that aren't there yet, and later comparisons use them again.
//
// Five things that earlier comparisons got wrong decide how a link is timed:
// - Each build is linked at four 16-byte places of its code and its constants, and a round's ratio is that of their geometric
//   means. One place alone read up to 3.8% (#5955).
// - The output files are dealt by the order of the round. A file of its own favours an arm by up to 6% for a whole hold (#5841).
// - Every ten rounds run from fresh copies of the executables, `main again` from copies of main's. Where a file's pages lie
//   in memory reads up to 1.5% (#5789), and the copies trade places. The control's ratio has to be 1.
// - The harness waits on another core than a link on one lane, whose helper would otherwise run before it (#5897).
// - A row has two holds at least, since the machine's state lasts for a hold.
//
// A row is within 1% if the upper end of its 95% interval is, and over it if the lower end isn't. Any other row is open and is
// timed again, up to eight holds in all. The interval is a trimmed mean's, over the rounds of all its holds: with two equal
// builds the holds of a row were no further apart than the rounds inside one explain. The head is compared with each of main's two
// runs in a round, so that two equal builds read exactly level.
//
// A cell of samples counts only if it is whole: its receipt names the comparison, what was linked (raw/inputs) and the rounds,
// and every one of them has to be there once. Otherwise it is timed again. What was linked is the objects, the link lines and
// the C library, hashed in every hold; when they change, the comparison ends and has to start over.
//
// BUSTER_LINKER_ONLY names some of the inputs, and `daemon`; BUSTER_LINKER_BASE another base; BUSTER_LINKER_INPUTS another
// place for the inputs. BUSTER_SWEEP_HOST, BUSTER_SWEEP_LOCK and BUSTER_SWEEP_PAUSE are the sweep's.
// Layout: the table of inputs, the settings; the generated programs; making the inputs (linker_ready); the timing of a cell
// (linker_link, linker_time); the edits of an object (linker_edit) and their timing (linker_relinks); linker_next and the steps;
// the report; the self-test.

#include <ctype.h>
#include <signal.h>

#define BUSTER_LINKER_PLACES 4u
#define BUSTER_LINKER_ARMS 3u
#define BUSTER_LINKER_RUNS (BUSTER_LINKER_ARMS * BUSTER_LINKER_PLACES)
#define BUSTER_LINKER_FILES 4u
#define BUSTER_LINKER_ROUNDS 2000u
#define BUSTER_LINKER_FEWEST 40u
#define BUSTER_LINKER_LEAST 10u
#define BUSTER_LINKER_FRESH 10
#define BUSTER_LINKER_HOLDS 2u
#define BUSTER_LINKER_TRIES 8u
#define BUSTER_LINKER_SAMPLES (BUSTER_LINKER_TRIES * BUSTER_LINKER_ROUNDS)
#define BUSTER_LINKER_CELL_NS UINT64_C(40000000000)
#define BUSTER_LINKER_HOLD_NS UINT64_C(100000000000)
#define BUSTER_LINKER_MAKE_NS UINT64_C(40000000000)
#define BUSTER_LINKER_LIMIT 1.01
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
    int pause_ms;          // before each link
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
    { "hello_pie", "hello, PIE", "hello", "printf '#include <stdio.h>\\nint main(void)\\n{\\n    puts(\"hello\");\\n    return 0;\\n}\\n' > hello.c && clang -O2 -c hello.c", "clang hello/hello.o", "", 4 },
    { "hello_static", "hello, static", "hello", NULL, "clang -static hello/hello.o", "", 4 },
    { "sqlite_o", "SQLite `-O2`", "sqlite_o", BUSTER_LINKER_MAKE_SQLITE("-O2"), "clang sqlite_o/shell.o sqlite_o/sqlite3.o -lm", "", 4 },
    { "sqlite_g", "SQLite `-O2 -g`", "sqlite_g", BUSTER_LINKER_MAKE_SQLITE("-O2 -g"), "clang sqlite_g/shell.o sqlite_g/sqlite3.o -lm", "", 4 },
    { "raddbg", "RAD Debugger `-O0 -g`", "raddbg", BUSTER_LINKER_MAKE_RAD,
      "clang raddbg/raddbg.o -lfreetype -lX11 -lXext -lXfixes -lXrandr -lGL -lEGL raddbg/blake3.a -latomic -lpthread -lm -lrt -ldl", NULL, 4 },
    { "synth_o", "512 C objects `-O2`", "synth_o", BUSTER_LINKER_MAKE_C("-O2"), "clang $(ls synth_o/*.o | sort -V)", "", 8 },
    { "synth_g", "512 C objects `-O2 -g`", "synth_g", BUSTER_LINKER_MAKE_C("-O2 -g"), "clang $(ls synth_g/*.o | sort -V)", "", 8 },
    { "buster_self", "buster's 45 objects, static `-g`", "self", BUSTER_LINKER_MAKE_SELF, "clang -static -no-pie $(cat self/objects) -lm -ldl", "--version", 8 },
    { "synthcpp_o", "128 C++ objects `-O2`", "synthcpp_o", BUSTER_LINKER_MAKE_CXX("-O2"), "clang++ $(ls synthcpp_o/*.o | sort -V)", "", 8 },
    { "synthcpp_g", "128 C++ objects `-O2 -g`", "synthcpp_g", BUSTER_LINKER_MAKE_CXX("-O2 -g"), "clang++ $(ls synthcpp_g/*.o | sort -V)", "", 8 },
};

#define BUSTER_LINKER_INPUTS (sizeof(linker_inputs) / sizeof(linker_inputs[0]))

static const char* const linker_arms[BUSTER_LINKER_ARMS] = { "base", "head", "base" };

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
#define BUSTER_LINKER_EDIT_ROUNDS 20u
#define BUSTER_LINKER_EDIT_SAMPLES (BUSTER_LINKER_PLACES * BUSTER_LINKER_EDIT_ROUNDS)

// The inputs whose objects are edited: C, buster's own with debug information, and C++ with it.
static const char* const linker_edited[BUSTER_LINKER_EDIT_INPUTS] = { "synth_o", "buster_self", "synthcpp_g" };

typedef struct LinkerSettings LinkerSettings;
struct LinkerSettings
{
    char* only;
    char* base;
    char* head;
    char* identity; // of the whole manifest: 16 digits of its hash
    char* linked;   // of what is linked, from raw/inputs: 16 digits too, or "-" before the first hold that times
};

// Takes the identity of what a comparison's samples in `directory` linked.
static void linker_take_inputs(LinkerSettings* settings, const char* directory)
{
    settings->linked = wfb_corpora_ask(wfb_text("cat '%s/raw/inputs' 2> /dev/null", directory));
    settings->linked = strlen(settings->linked) == 16u ? settings->linked : wfb_text("-");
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
    LinkerSettings settings = { .only = wfb_text("%s", only), .base = wfb_text("%s", base), .head = wfb_text("%s", head), .identity = identity };
    linker_take_inputs(&settings, directory);
    return settings;
}

static bool linker_wanted(const LinkerSettings* settings, const char* name)
{
    return strcmp(settings->only, "all") == 0 || wfb_corpora_named(settings->only, name);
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

static bool linker_edits_input(const char* name)
{
    bool edited = false;
    for (uint32_t i = 0u; i < BUSTER_LINKER_EDIT_INPUTS; i += 1u)
    {
        edited = edited || strcmp(linker_edited[i], name) == 0;
    }
    return edited;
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
        if (linker_wanted(settings, input->name) || (linker_wanted(settings, "daemon") && linker_edits_input(input->name)))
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
        const bool used = linker_wanted(settings, input->name) || (linker_wanted(settings, "daemon") && linker_edits_input(input->name));
        files = used ? wfb_text("%s %s/complete %s.line", files, input->directory, input->name) : files;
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
// Timing whole links
// ---------------------------------------------------------------------------

// A part of the work: an input on the default lanes (mode 0) or on one, or with BUSTER_LINKER_INPUTS for it the edits through
// the daemon at the `attempt`th place.
typedef struct LinkerCell LinkerCell;
struct LinkerCell
{
    uint32_t input;
    uint32_t mode;
    uint32_t attempt;
    bool left;
};

static const char* linker_cell_name(LinkerCell cell)
{
    return cell.input == BUSTER_LINKER_INPUTS ? wfb_text("daemon-%u", cell.attempt) : wfb_text("%s-%s-%u", linker_inputs[cell.input].name, cell.mode == 0u ? "default" : "one", cell.attempt);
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
};

// The middle of `first`, the logarithms of ratios or times by round: the mean without the lowest and the highest fifth, and its
// 95% interval from their winsorized variance (Tukey and McLaughlin). A disturbed round changes it as little as the median, and on
// the default lanes a quarter fewer rounds are as exact (#6322).
//
// With `second` it is the mean of both sets' middles, and the interval that of a round's mean of what the trimming makes of its two
// values. That is how the head is compared with main's two runs. Its ratio to their mean would be unfair to equal builds:
// times have a long tail, of which one run has more than the mean of two, so trimming reads up to 0.3% that isn't there.
static LinkerInterval linker_interval(const double* first, const double* second, uint32_t count)
{
    static double sorted[BUSTER_LINKER_SAMPLES];
    static double kept[BUSTER_LINKER_SAMPLES]; // of each round, with every value that is cut as the nearest one that is left
    const double* const sets[2] = { first, second };
    const uint32_t set_count = second != NULL ? 2u : 1u;
    const uint32_t cut = count / 5u;
    const uint32_t left = count - 2u * cut;
    LinkerInterval interval = { 0 };
    if (count > 1u && count <= BUSTER_LINKER_SAMPLES)
    {
        double middle = 0.0;
        memset(kept, 0, count * sizeof(double));
        for (uint32_t set = 0u; set < set_count; set += 1u)
        {
            memcpy(sorted, sets[set], count * sizeof(double));
            qsort(sorted, count, sizeof(double), wfb_cmp_double);
            for (uint32_t i = cut; i < cut + left; i += 1u)
            {
                middle += sorted[i] / (double)(left * set_count);
            }
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                kept[i] += fmin(fmax(sets[set][i], sorted[cut]), sorted[count - 1u - cut]) / (double)set_count;
            }
        }
        double mean = 0.0;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            mean += kept[i] / (double)count;
        }
        double squares = 0.0;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            squares += (kept[i] - mean) * (kept[i] - mean);
        }
        // Student's t for left - 1 degrees of freedom, within 0.5% from five on.
        const double freedom = (double)(left - 1u);
        const double reach = (1.96 + 2.4 / freedom + 3.0 / (freedom * freedom)) * sqrt(squares / (double)(count - 1u)) * sqrt((double)count) / (double)left;
        interval.middle = exp(middle);
        interval.lower = exp(middle - reach);
        interval.upper = exp(middle + reach);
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
    LINKER_WRONG,
    LINKER_OUTPUTS,
} LinkerOutputs;

static const char* const linker_output_texts[LINKER_OUTPUTS] = { "the same", "other bytes, runs the same", "other bytes", "other bytes, **runs differently**" };

// The samples of an input in a mode, of all its holds one after another.
typedef struct LinkerRow LinkerRow;
struct LinkerRow
{
    double times[BUSTER_LINKER_RUNS][BUSTER_LINKER_SAMPLES]; // nanoseconds
    uint32_t rounds;
    uint32_t ends[BUSTER_LINKER_TRIES]; // the rounds up to and with each hold
    LinkerOutputs outputs;              // the worst of its holds
    bool complete;                      // it has the holds that every row needs
};

// Adds a cell's samples if they are whole: every run of every round once, round after round, what the builds wrote, and last
// the receipt with the count of the rounds.
static bool linker_read(LinkerRow* row, const char* directory, const LinkerSettings* settings, LinkerCell cell)
{
    FILE* file = fopen(wfb_text("%s/raw/%s.raw", directory, linker_cell_name(cell)), "r");
    char line[512] = "";
    bool whole = file != NULL;
    uint32_t seen = 0u;
    uint32_t mask = 0u;
    uint32_t outputs = 0u;
    LinkerOutputs worst = row->outputs;
    while (whole && fgets(line, sizeof(line), file) != NULL)
    {
        line[strcspn(line, "\n")] = '\0';
        unsigned round = 0u;
        unsigned run = 0u;
        unsigned long long wall_ns = 0u;
        if (sscanf(line, "sample round=%u run=%u wall_ns=%llu", &round, &run, &wall_ns) == 3)
        {
            mask = seen % BUSTER_LINKER_RUNS == 0u ? 0u : mask;
            whole = outputs == 0u && run < BUSTER_LINKER_RUNS && (mask & (1u << run)) == 0u && wall_ns != 0u && round == seen / BUSTER_LINKER_RUNS && row->rounds + round < BUSTER_LINKER_SAMPLES;
            if (whole)
            {
                mask |= 1u << run;
                row->times[run][row->rounds + round] = (double)wall_ns;
                seen += 1u;
            }
        }
        else if (sscanf(line, "outputs kind=%u", &run) == 1)
        {
            whole = run < LINKER_OUTPUTS;
            worst = whole && run > worst ? (LinkerOutputs)run : worst;
            outputs += 1u;
        }
    }
    const uint32_t rounds = seen / BUSTER_LINKER_RUNS;
    whole = whole && seen % BUSTER_LINKER_RUNS == 0u && rounds >= BUSTER_LINKER_LEAST && outputs == 1u && strcmp(line, linker_receipt(settings, cell, rounds)) == 0;
    row->rounds += whole ? rounds : 0u;
    row->outputs = whole ? worst : row->outputs;
    if (file != NULL)
    {
        fclose(file);
    }
    return whole;
}

// The logarithm of the time of an arm's four places in a round, their geometric mean.
static double linker_round_log(const LinkerRow* row, uint32_t arm, uint32_t round)
{
    double sum = 0.0;
    for (uint32_t place = 0u; place < BUSTER_LINKER_PLACES; place += 1u)
    {
        sum += log(row->times[arm * BUSTER_LINKER_PLACES + place][round]);
    }
    return sum / BUSTER_LINKER_PLACES;
}

// An arm's ratio to main in the rounds from `first` to before `end`, or its own time in milliseconds for `over` false. Main runs
// twice in each round: the head is compared with each of both, and main again with the first.
static LinkerInterval linker_rounds(const LinkerRow* row, uint32_t arm, bool over, uint32_t first, uint32_t end)
{
    static double values[2][BUSTER_LINKER_SAMPLES];
    for (uint32_t round = first; round < end; round += 1u)
    {
        const double own = linker_round_log(row, arm, round);
        values[0][round - first] = own - (over ? linker_round_log(row, 0u, round) : log(1e6));
        values[1][round - first] = own - linker_round_log(row, 2u, round);
    }
    return linker_interval(values[0], over && arm == 1u ? values[1] : NULL, end - first);
}

static LinkerInterval linker_ratio(const LinkerRow* row, uint32_t arm)
{
    return linker_rounds(row, arm, true, 0u, row->rounds);
}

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

// Runs a link from the inputs' directory without its messages, and gives its wall time from just before the spawn to its end;
// 0 when it fails, and then its messages follow from a second run. A link on one lane has CPU 2 for itself: meanwhile this
// process waits on another core.
static uint64_t linker_link(char* const* command, char* const* environment, const cpu_set_t* all, bool pinned)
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
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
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
    const char* room = wfb_corpora_ask(wfb_text("mkdir -p '/dev/shm/linker-%s' && mktemp -d '/dev/shm/linker-%s/XXXXXX'", settings->identity, settings->identity));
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

// Times a cell: rounds of all twelve links, each in a new order, until the head's interval is narrow or the time is over.
static int linker_time(const char* here, const char* inputs, const LinkerSettings* settings, LinkerCell cell, FILE* samples)
{
    const LinkerInput* input = &linker_inputs[cell.input];
    const WfbWords line = linker_line(inputs, input->name);
    const char* room = linker_room(settings);
    const bool one_lane = cell.mode == 1u;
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
    uint64_t random = wfb_now_ns();
    const uint64_t start = wfb_now_ns();
    bool done = false;
    // Two rounds first that don't count: then every output has its pages.
    for (int round = -2; good && row != NULL && !done && round < (int)BUSTER_LINKER_ROUNDS; round += 1)
    {
        good = (round != -2 && round % BUSTER_LINKER_FRESH != 0) || linker_copies(here, copies, &random);
        uint32_t order[BUSTER_LINKER_RUNS];
        linker_shuffle(order, BUSTER_LINKER_RUNS, &random);
        for (uint32_t slot = 0u; good && slot < BUSTER_LINKER_RUNS; slot += 1u)
        {
            const uint32_t run = order[slot];
            commands[run].items[outputs[run]] = files[slot % BUSTER_LINKER_FILES];
            linker_pause(input->pause_ms);
            const uint64_t wall_ns = linker_link(commands[run].items, environ, &all, one_lane);
            good = wall_ns != 0u;
            if (!good)
            {
                fprintf(stderr, "linker: the %s's buster-ld failed on %s\n", linker_arms[run / BUSTER_LINKER_PLACES], input->name);
            }
            else if (round >= 0)
            {
                row->times[run][round] = (double)wall_ns;
                fprintf(samples, "sample round=%d run=%u wall_ns=%llu\n", round, run, (unsigned long long)wall_ns);
            }
        }
        row->rounds = round >= 0 ? (uint32_t)round + 1u : 0u;
        if (good && row->rounds >= BUSTER_LINKER_FEWEST && row->rounds % 20u == 0u)
        {
            const LinkerInterval head = linker_ratio(row, 1u);
            done = 0.5 * (head.upper - head.lower) <= BUSTER_LINKER_NARROW;
        }
        done = done || (row->rounds >= BUSTER_LINKER_LEAST && wfb_now_ns() - start > BUSTER_LINKER_CELL_NS);
    }
    for (uint32_t arm = 0u; good && arm < 2u; arm += 1u)
    {
        const uint32_t run = arm * BUSTER_LINKER_PLACES;
        commands[run].items[outputs[run]] = files[arm];
        good = linker_link(commands[run].items, environ, &all, one_lane) != 0u;
    }
    if (good)
    {
        fprintf(samples, "outputs kind=%u\n", linker_outputs(input, files[0], files[1]));
        fprintf(samples, "%s\n", linker_receipt(settings, cell, row->rounds));
    }
    good = good && linker_pin(&all);
    (void)wfs_shell("rm -rf '%s'", room);
    good = row != NULL && good;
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

// Two versions of one object of a link, DIRECTORY/a.o and b.o, and its place in the link line; false where no object has what
// the edit changes. Both versions of a string that grows go through objcopy, so that only the string differs.
static bool linker_edit(const char* inputs, const WfbWords* line, const LinkerStrings* strings, const char* edit, uint32_t skip, const char* directory, size_t* where)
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
                    made = made && wfs_shell("cd '%s' && objcopy -O binary --only-section=.rodata.str1.1 --set-section-flags .rodata.str1.1=alloc a.o strings && head -c -1 strings > longer && printf 'x\\0' >> longer && "
                                             "objcopy --update-section .rodata.str1.1=longer a.o b.o && objcopy a.o c.o && mv c.o a.o && rm strings longer",
                                             directory) == 0;
                }
                *where = i;
            }
            free(object.bytes);
        }
    }
    return made;
}

typedef struct LinkerDaemon LinkerDaemon;
struct LinkerDaemon
{
    pid_t process;
    char* socket;
    char* object;
    char* output;
    WfbWords command;
    char** environment;
};

static bool linker_daemon_start(LinkerDaemon* daemon, const char* binary, const char* room, uint32_t arm, const WfbWords* line, size_t where, bool grown)
{
    daemon->socket = wfb_text("%s/%u.socket", room, arm);
    daemon->object = wfb_text("%s/%u.o", room, arm);
    daemon->output = wfb_text("%s/%u.out", room, arm);
    char* const arguments[] = { (char*)binary, "--daemon", "--socket", daemon->socket, NULL };
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    const bool started = posix_spawn(&daemon->process, binary, &actions, NULL, arguments, environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    WfbWords edited = { 0 };
    for (size_t i = 0u; i < line->count; i += 1u)
    {
        wfb_word(&edited, i == where ? daemon->object : line->items[i]);
    }
    size_t output = 0u;
    daemon->command = linker_command(binary, &edited, grown ? "--incremental" : NULL, &output);
    daemon->command.items[output] = daemon->output;
    size_t variables = 0u;
    while (environ[variables] != NULL)
    {
        variables += 1u;
    }
    daemon->environment = calloc(variables + 2u, sizeof(char*));
    if (daemon->environment == NULL)
    {
        wfb_corpora_die("out of memory");
    }
    memcpy(daemon->environment, environ, variables * sizeof(char*));
    daemon->environment[variables] = wfb_text("BUSTER_LD_SOCKET=%s", daemon->socket);
    int waits = 0;
    while (started && access(daemon->socket, F_OK) != 0 && waits < 500)
    {
        linker_pause(10);
        waits += 1;
    }
    return started && waits < 500;
}

static void linker_daemon_stop(const LinkerDaemon* daemon, const char* binary)
{
    int status = 0;
    if (daemon->process > 0)
    {
        if (wfs_shell("timeout 10 '%s' --stop --socket '%s' > /dev/null 2>&1", binary, daemon->socket) != 0)
        {
            (void)kill(daemon->process, SIGKILL);
        }
        (void)waitpid(daemon->process, &status, 0);
    }
}

// Puts a version's bytes into the arm's own object, in place, as a compiler that writes over its output does.
static bool linker_daemon_edit(const LinkerDaemon* daemon, const LinkerObject* version)
{
    const int file = open(daemon->object, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    const bool written = file >= 0 && ftruncate(file, (off_t)version->size) == 0 && pwrite(file, version->bytes, version->size, 0) == (ssize_t)version->size;
    return file >= 0 && close(file) == 0 && written;
}

// Relinks through the daemon and tells by --time, whose "write" line only a full link has, whether it patched the output.
static bool linker_daemon_patches(const LinkerDaemon* daemon, const char* room, bool* patched)
{
    WfbWords timed = { 0 };
    wfb_words(&timed, daemon->command.items[0], "--time", NULL);
    for (size_t i = 1u; i < daemon->command.count; i += 1u)
    {
        wfb_word(&timed, daemon->command.items[i]);
    }
    const char* log = wfb_text("%s/time", room);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 1, log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&actions, 1, 2);
    pid_t child = -1;
    int status = -1;
    const bool ran = posix_spawn(&child, timed.items[0], &actions, NULL, timed.items, daemon->environment) == 0 && waitpid(child, &status, 0) == child && status == 0;
    posix_spawn_file_actions_destroy(&actions);
    *patched = ran && wfs_shell("grep -q write '%s'", log) != 0;
    return ran;
}

// One edit of an input: a fresh daemon for each arm, the `first` one's first, and rounds in a new order each. `settled` says
// that this object stands for the edit, since main's daemon patches it or needn't. Then the samples say what each arm did, and
// whether its last output is a fresh link's; one with --incremental has room to spare, so that it isn't.
static bool linker_relink(const char* const* binaries, const char* room, const WfbWords* line, size_t where, uint32_t input, uint32_t edit, uint32_t first, uint64_t* random, bool* settled,
                          FILE* samples)
{
    const bool grown = strcmp(linker_edits[edit].name, "grown") == 0;
    LinkerObject versions[2] = { 0 };
    LinkerDaemon daemons[BUSTER_LINKER_ARMS] = { 0 };
    bool patched[BUSTER_LINKER_ARMS] = { false };
    cpu_set_t all;
    bool good = linker_cpus(&all) && linker_object(wfb_text("%s/versions/a.o", room), &versions[0]) && linker_object(wfb_text("%s/versions/b.o", room), &versions[1]);
    for (uint32_t i = 0u; good && i < BUSTER_LINKER_ARMS; i += 1u)
    {
        const uint32_t arm = (first + i) % BUSTER_LINKER_ARMS;
        good = linker_daemon_start(&daemons[arm], binaries[arm], room, arm, line, where, grown);
        // The link, an edit, and the edit back, which stands for the ones that are timed.
        for (uint32_t version = 0u; good && version < 3u; version += 1u)
        {
            good = linker_daemon_edit(&daemons[arm], &versions[version % 2u]) && linker_daemon_patches(&daemons[arm], room, &patched[arm]);
        }
    }
    *settled = good && (patched[0] || !linker_edits[edit].patched);
    for (int round = -2; *settled && good && round < (int)BUSTER_LINKER_EDIT_ROUNDS; round += 1)
    {
        uint32_t order[BUSTER_LINKER_ARMS];
        linker_shuffle(order, BUSTER_LINKER_ARMS, random);
        for (uint32_t slot = 0u; good && slot < BUSTER_LINKER_ARMS; slot += 1u)
        {
            const uint32_t arm = order[slot];
            good = linker_daemon_edit(&daemons[arm], &versions[(uint32_t)(round + 3) % 2u]);
            linker_pause(2);
            const uint64_t wall_ns = good ? linker_link(daemons[arm].command.items, daemons[arm].environment, &all, false) : 0u;
            good = wall_ns != 0u;
            if (good && round >= 0)
            {
                fprintf(samples, "edit input=%u edit=%u round=%d arm=%u wall_ns=%llu\n", input, edit, round, arm, (unsigned long long)wall_ns);
            }
        }
    }
    for (uint32_t arm = 0u; *settled && good && arm < BUSTER_LINKER_ARMS; arm += 1u)
    {
        const char* relinked = wfb_text("%s/relinked", room);
        good = wfs_shell("cp '%s' '%s'", daemons[arm].output, relinked) == 0 && linker_link(daemons[arm].command.items, environ, &all, false) != 0u;
        const bool fresh = grown || wfs_shell("cmp -s '%s' '%s'", daemons[arm].output, relinked) == 0;
        fprintf(samples, "path input=%u edit=%u arm=%u patched=%d fresh=%d\n", input, edit, arm, patched[arm] ? 1 : 0, fresh ? 1 : 0);
    }
    for (uint32_t arm = 0u; arm < BUSTER_LINKER_ARMS; arm += 1u)
    {
        linker_daemon_stop(&daemons[arm], binaries[arm]);
    }
    free(versions[0].bytes);
    free(versions[1].bytes);
    return good;
}

// Times every edit of every input, with the builds at the place of this hold.
static int linker_relinks(const char* here, const char* inputs, const LinkerSettings* settings, LinkerCell cell, FILE* samples)
{
    const char* room = linker_room(settings);
    const char* binaries[BUSTER_LINKER_ARMS];
    uint64_t random = wfb_now_ns();
    bool good = chdir(inputs) == 0;
    for (uint32_t arm = 0u; arm < BUSTER_LINKER_ARMS; arm += 1u)
    {
        binaries[arm] = wfb_text("%s/buster-ld-%u", room, arm);
        good = good && wfb_copy_file(wfb_text("%s/%s/p%u/buster-ld", here, linker_arms[arm], cell.attempt), binaries[arm]);
    }
    for (uint32_t input = 0u; good && input < BUSTER_LINKER_EDIT_INPUTS; input += 1u)
    {
        const WfbWords line = linker_line(inputs, linker_edited[input]);
        LinkerStrings strings = linker_all_strings(inputs, &line);
        for (uint32_t edit = 0u; good && edit < BUSTER_LINKER_EDITS; edit += 1u)
        {
            size_t where = 0u;
            bool settled = false;
            for (uint32_t skip = 0u; good && !settled && skip < 12u && linker_edit(inputs, &line, &strings, linker_edits[edit].name, skip, wfb_text("%s/versions", room), &where); skip += 1u)
            {
                good = linker_relink(binaries, room, &line, where, input, edit, cell.attempt + edit, &random, &settled, samples);
            }
            if (good && !settled)
            {
                fprintf(samples, "none input=%u edit=%u\n", input, edit);
            }
            printf("linker: %s, %s: %s\n", linker_edited[input], linker_edits[edit].title, !good ? "failed" : settled ? line.items[where] : "no object for it");
        }
        free(strings.hashes);
        free(strings.objects);
        free(strings.counts);
    }
    if (good)
    {
        fprintf(samples, "%s\n", linker_receipt(settings, cell, BUSTER_LINKER_EDIT_ROUNDS));
    }
    (void)wfs_shell("rm -rf '%s'", room);
    return good && chdir(here) == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// What is left, and the steps
// ---------------------------------------------------------------------------

// The samples of one edit of one input, over the holds.
typedef struct LinkerRelinks LinkerRelinks;
struct LinkerRelinks
{
    double times[BUSTER_LINKER_ARMS][BUSTER_LINKER_EDIT_SAMPLES]; // milliseconds, or 0 in a hold that found no object for it
    uint32_t holds;                                               // that timed it
    uint32_t patched[BUSTER_LINKER_ARMS];
    uint32_t stale; // results that aren't a fresh link's
};

typedef struct LinkerEdits LinkerEdits;
struct LinkerEdits
{
    LinkerRelinks relinks[BUSTER_LINKER_EDITS][BUSTER_LINKER_EDIT_INPUTS];
};

// Adds the samples of a place's hold if they are whole: for each edit of each input either all rounds of all arms and what
// each arm did, all of them once, or that no object stands for it; and the receipt last.
static bool linker_read_edits(LinkerEdits* edits, const char* directory, const LinkerSettings* settings, uint32_t place)
{
    const LinkerCell cell = { .input = BUSTER_LINKER_INPUTS, .attempt = place };
    FILE* file = fopen(wfb_text("%s/raw/%s.raw", directory, linker_cell_name(cell)), "r");
    LinkerEdits* read = calloc(1u, sizeof(LinkerEdits));
    // Of each edit of each input: the samples, and a bit for each arm's path and for `none`.
    uint32_t counts[BUSTER_LINKER_EDITS][BUSTER_LINKER_EDIT_INPUTS] = { 0 };
    uint32_t told[BUSTER_LINKER_EDITS][BUSTER_LINKER_EDIT_INPUTS] = { 0 };
    char line[512] = "";
    bool whole = file != NULL && read != NULL;
    while (whole && fgets(line, sizeof(line), file) != NULL)
    {
        line[strcspn(line, "\n")] = '\0';
        unsigned input = 0u;
        unsigned edit = 0u;
        unsigned round = 0u;
        unsigned arm = 0u;
        unsigned patched = 0u;
        unsigned fresh = 0u;
        unsigned long long wall_ns = 0u;
        const bool timed = sscanf(line, "edit input=%u edit=%u round=%u arm=%u wall_ns=%llu", &input, &edit, &round, &arm, &wall_ns) == 5;
        const bool path = !timed && sscanf(line, "path input=%u edit=%u arm=%u patched=%u fresh=%u", &input, &edit, &arm, &patched, &fresh) == 5;
        const bool none = !timed && !path && sscanf(line, "none input=%u edit=%u", &input, &edit) == 2;
        whole = input < BUSTER_LINKER_EDIT_INPUTS && edit < BUSTER_LINKER_EDITS && round < BUSTER_LINKER_EDIT_ROUNDS && arm < BUSTER_LINKER_ARMS;
        if (whole && (timed || path || none))
        {
            LinkerRelinks* r = &read->relinks[edit][input];
            const uint32_t bit = path ? 1u << arm : none ? 1u << BUSTER_LINKER_ARMS : 0u;
            whole = timed ? r->times[arm][round] == 0.0 && wall_ns != 0u : (told[edit][input] & bit) == 0u;
            told[edit][input] |= bit;
            counts[edit][input] += timed ? 1u : 0u;
            r->times[arm][round] = timed ? 1e-6 * (double)wall_ns : r->times[arm][round];
            r->patched[arm] += patched != 0u ? 1u : 0u;
            r->stale += path && fresh == 0u ? 1u : 0u;
        }
    }
    for (uint32_t edit = 0u; whole && edit < BUSTER_LINKER_EDITS; edit += 1u)
    {
        for (uint32_t input = 0u; whole && input < BUSTER_LINKER_EDIT_INPUTS; input += 1u)
        {
            const bool there = told[edit][input] == (1u << BUSTER_LINKER_ARMS) - 1u && counts[edit][input] == BUSTER_LINKER_ARMS * BUSTER_LINKER_EDIT_ROUNDS;
            whole = there || (told[edit][input] == 1u << BUSTER_LINKER_ARMS && counts[edit][input] == 0u);
            read->relinks[edit][input].holds = there ? 1u : 0u;
        }
    }
    whole = whole && strcmp(line, linker_receipt(settings, cell, BUSTER_LINKER_EDIT_ROUNDS)) == 0;
    for (uint32_t k = 0u; whole && edits != NULL && k < BUSTER_LINKER_EDITS * BUSTER_LINKER_EDIT_INPUTS; k += 1u)
    {
        const LinkerRelinks* from = &read->relinks[k / BUSTER_LINKER_EDIT_INPUTS][k % BUSTER_LINKER_EDIT_INPUTS];
        LinkerRelinks* to = &edits->relinks[k / BUSTER_LINKER_EDIT_INPUTS][k % BUSTER_LINKER_EDIT_INPUTS];
        for (uint32_t arm = 0u; arm < BUSTER_LINKER_ARMS; arm += 1u)
        {
            memcpy(&to->times[arm][place * BUSTER_LINKER_EDIT_ROUNDS], from->times[arm], BUSTER_LINKER_EDIT_ROUNDS * sizeof(double));
            to->patched[arm] += from->patched[arm];
        }
        to->holds += from->holds;
        to->stale += from->stale;
    }
    free(read);
    if (file != NULL)
    {
        fclose(file);
    }
    return whole;
}

// Whether a cell's samples are whole.
static bool linker_complete(const char* directory, const LinkerSettings* settings, LinkerCell cell)
{
    bool complete;
    if (cell.input == BUSTER_LINKER_INPUTS)
    {
        complete = linker_read_edits(NULL, directory, settings, cell.attempt);
    }
    else
    {
        LinkerRow* row = calloc(1u, sizeof(LinkerRow));
        complete = row != NULL && linker_read(row, directory, settings, cell);
        free(row);
    }
    return complete;
}

static LinkerRow* linker_row(const char* directory, const LinkerSettings* settings, uint32_t input, uint32_t mode)
{
    LinkerRow* row = calloc(1u, sizeof(LinkerRow));
    if (row == NULL)
    {
        wfb_corpora_die("out of memory");
    }
    row->complete = true;
    for (uint32_t attempt = 0u; attempt < BUSTER_LINKER_TRIES; attempt += 1u)
    {
        const bool read = linker_read(row, directory, settings, (LinkerCell){ .input = input, .mode = mode, .attempt = attempt });
        row->complete = row->complete && (read || attempt >= BUSTER_LINKER_HOLDS);
        row->ends[attempt] = row->rounds;
    }
    return row;
}

typedef enum LinkerVerdict
{
    LINKER_WITHIN,
    LINKER_OPEN,
    LINKER_OVER,
} LinkerVerdict;

static LinkerVerdict linker_verdict(const LinkerRow* row)
{
    const LinkerInterval head = linker_ratio(row, 1u);
    const LinkerInterval again = linker_ratio(row, 2u);
    const bool controlled = again.lower <= 1.0 + BUSTER_LINKER_CONTROL && again.upper >= 1.0 - BUSTER_LINKER_CONTROL;
    return !controlled || (head.lower <= BUSTER_LINKER_LIMIT && head.upper > BUSTER_LINKER_LIMIT) ? LINKER_OPEN : head.upper <= BUSTER_LINKER_LIMIT ? LINKER_WITHIN : LINKER_OVER;
}

// The next cell: every row once, then the edits at each place, then every row again, then those that are open.
static LinkerCell linker_next(const char* directory, const LinkerSettings* settings)
{
    LinkerCell next = { 0 };
    for (uint32_t attempt = 0u; !next.left && attempt < BUSTER_LINKER_TRIES; attempt += 1u)
    {
        for (uint32_t i = 0u; !next.left && i < 2u * BUSTER_LINKER_INPUTS; i += 1u)
        {
            const LinkerCell cell = { .input = i / 2u, .mode = i % 2u, .attempt = attempt, .left = true };
            bool wanted = linker_wanted(settings, linker_inputs[cell.input].name) && !linker_complete(directory, settings, cell);
            if (wanted && attempt >= BUSTER_LINKER_HOLDS)
            {
                LinkerRow* row = linker_row(directory, settings, cell.input, cell.mode);
                wanted = linker_verdict(row) == LINKER_OPEN;
                free(row);
            }
            next = wanted ? cell : next;
        }
        for (uint32_t place = 0u; !next.left && attempt == 0u && linker_wanted(settings, "daemon") && place < BUSTER_LINKER_PLACES; place += 1u)
        {
            const LinkerCell cell = { .input = BUSTER_LINKER_INPUTS, .attempt = place, .left = true };
            next = linker_complete(directory, settings, cell) ? next : cell;
        }
    }
    return next;
}

static const char linker_hashes[] = "export LC_ALL=C && sha256sum wf_bench base/p?/buster-ld head/p?/buster-ld sources.sha256";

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
        LinkerCell cell = linker_next(here, &settings);
        // The edits of a place take a hold of their own.
        for (bool first = true; status == 0 && cell.left &&
                                (first || (cell.input != BUSTER_LINKER_INPUTS && wfb_now_ns() - start + BUSTER_LINKER_CELL_NS + BUSTER_LINKER_CELL_NS / 4u < BUSTER_LINKER_HOLD_NS));
             first = false)
        {
            const uint64_t before = wfb_now_ns();
            const char* name = linker_cell_name(cell);
            const char* part = wfb_text("%s/raw/%s.part", here, name);
            FILE* samples = linker_create(part);
            status = cell.input == BUSTER_LINKER_INPUTS ? linker_relinks(here, inputs, &settings, cell, samples) : linker_time(here, inputs, &settings, cell, samples);
            linker_close(samples, part);
            status = status == 0 && rename(part, wfb_text("%s/raw/%s.raw", here, name)) == 0 && linker_complete(here, &settings, cell) ? 0 : 1;
            printf("linker: %s %s in %.1f s\n", name, status == 0 ? "timed" : "failed", 1e-9 * (double)(wfb_now_ns() - before));
            cell = linker_next(here, &settings);
        }
        (void)wfs_shell("rm -rf '/dev/shm/linker-%s'", settings.identity);
    }
    printf("linker: held %.1f s\n", 1e-9 * (double)(wfb_now_ns() - start));
    return status;
}

static int linker_run(const char* directory, const char* self)
{
    LinkerSettings settings = linker_settings(wfs_plain(directory));
    wfs_prepare_run(directory);
    const unsigned pause = (unsigned)atoi(wfb_corpora_setting("BUSTER_SWEEP_PAUSE", "30"));
    int failures = 0;
    while (failures < 3 && linker_next(directory, &settings).left)
    {
        const int status = wfs_take_hold(directory, self, "--linker");
        failures = status == 0 ? 0 : failures + 1;
        linker_take_inputs(&settings, directory);
        if (linker_next(directory, &settings).left)
        {
            // Others wait for the lock too.
            sleep(pause);
        }
    }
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
// ends with the C library's functions, whose alignment to 64 bytes would put the rest of the code back in its place.
static void linker_build_places(const char* directory, const char* arm)
{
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
        fputs(".section .note.GNU-stack,\"\",@progbits\n", file);
        linker_close(file, path);
    }
    wfs_expect(wfs_shell("a=$(realpath '%s/%s') && cd \"$(cat \"$a.tree\")\" && l=$(ninja -f build-Release.ninja -t commands buster-ld | tail -1) && "
                         "words() { printf '%%s' \"$l\" | tr ' ' '\\n'; } && o=$(words | grep 'buster_ld\\.c\\.o$') && f=$(words | sed -n 's/.*--symbol-ordering-file=//p') && c=$(words | grep '/clang$' | head -1) && "
                         "for p in 0 1 2 3; do mkdir -p \"$a/p$p\" && { printf 'wf_text_pad\\nwf_rodata_pad\\n'; cat \"$f\"; echo wf_rest_pad; } > \"$a/order$p\" && "
                         "\"$c\" -Wno-unused-command-line-argument -c \"$a/pad$p.s\" -o \"$a/pad$p.o\" && "
                         "eval \"$(printf '%%s' \"$l\" | sed \"s|$o|$a/pad$p.o &|; s|$f|$a/order$p|; s| -o [^ ]*| -Wno-unused-command-line-argument -o $a/p$p/buster-ld|\")\" || exit 1; done && rm \"$a\"/pad* \"$a\"/order*",
                         directory, arm),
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
    linker_build_places(directory, wfs_sides[0]);
    linker_build_places(directory, wfs_sides[1]);
    wfs_places(directory, linker_places);
    wfs_expect(wfs_shell("cp /proc/%ld/exe '%s/wf_bench'", (long)getpid(), directory), "copying wf_bench");
    wfs_expect(wfs_shell("cd '%s' && { echo '%s %s %s' && %s; } > manifest", directory, only, base, head, linker_hashes), "writing the manifest");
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

// The rows of a mode, and how many are over the limit or open.
static void linker_print_mode(const char* results, const LinkerSettings* settings, uint32_t mode, uint32_t* over, uint32_t* open)
{
    static const char* const titles[2] = { "Default lanes", "One lane on CPU 2" };
    static const char* const verdicts[3] = { "", ", *open*", ", **over 1%**" };
    double sums[2] = { 0.0, 0.0 };
    uint32_t count = 0u;
    printf("**%s**\n\n| Input | main, ms | head, ms | head / main | main again / main | head / main in each hold | Rounds | Output |\n| --- | ---: | ---: | ---: | ---: | --- | ---: | --- |\n", titles[mode]);
    for (uint32_t i = 0u; i < BUSTER_LINKER_INPUTS; i += 1u)
    {
        if (linker_wanted(settings, linker_inputs[i].name))
        {
            LinkerRow* row = linker_row(results, settings, i, mode);
            const LinkerInterval head = linker_ratio(row, 1u);
            const LinkerInterval again = linker_ratio(row, 2u);
            const LinkerVerdict verdict = linker_verdict(row);
            printf("| %s | %.3f | %.3f |", linker_inputs[i].title, linker_rounds(row, 0u, false, 0u, row->rounds).middle, linker_rounds(row, 1u, false, 0u, row->rounds).middle);
            linker_print_interval(head);
            linker_print_interval(again);
            for (uint32_t hold = 0u; hold < BUSTER_LINKER_TRIES; hold += 1u)
            {
                const uint32_t first = hold != 0u ? row->ends[hold - 1u] : 0u;
                if (row->ends[hold] > first)
                {
                    printf(" %.3f", linker_rounds(row, 1u, true, first, row->ends[hold]).middle);
                }
            }
            // Other bytes are a change of what buster-ld writes. A program that then runs differently is a wrong one.
            const bool wrong = row->outputs == LINKER_WRONG;
            printf(" | %u | %s%s |\n", row->rounds, linker_output_texts[row->outputs], verdicts[verdict]);
            *over += verdict == LINKER_OVER || wrong ? 1u : 0u;
            *open += verdict == LINKER_OPEN && !wrong ? 1u : 0u;
            sums[0] += log(head.middle);
            sums[1] += log(again.middle);
            count += 1u;
            free(row);
        }
    }
    printf("| Geometric mean | | | %.3f | %.3f | | | |\n\n", exp(sums[0] / count), exp(sums[1] / count));
}

static bool linker_print_edits(const char* results, const LinkerSettings* settings)
{
    LinkerEdits* edits = calloc(1u, sizeof(LinkerEdits));
    bool good = edits != NULL;
    for (uint32_t place = 0u; good && place < BUSTER_LINKER_PLACES; place += 1u)
    {
        good = linker_read_edits(edits, results, settings, place);
    }
    printf("**Relinks through the daemon** after an edit of one object, on the default lanes\n\n"
           "| Edit | Input | main, ms | head, ms | head / main | main again / main | Path |\n| --- | --- | ---: | ---: | ---: | ---: | --- |\n");
    for (uint32_t k = 0u; edits != NULL && k < BUSTER_LINKER_EDITS * BUSTER_LINKER_EDIT_INPUTS; k += 1u)
    {
        const LinkerEdit* edit = &linker_edits[k / BUSTER_LINKER_EDIT_INPUTS];
        const uint32_t input = k % BUSTER_LINKER_EDIT_INPUTS;
        const LinkerRelinks* r = &edits->relinks[k / BUSTER_LINKER_EDIT_INPUTS][input];
        const bool expected = (edit->nowhere & (1u << input)) == 0u;
        static double times[BUSTER_LINKER_ARMS][BUSTER_LINKER_EDIT_SAMPLES];
        static double head_ratios[2][BUSTER_LINKER_EDIT_SAMPLES]; // to each of main's runs
        static double again_ratios[BUSTER_LINKER_EDIT_SAMPLES];
        uint32_t count = 0u;
        for (uint32_t sample = 0u; sample < BUSTER_LINKER_EDIT_SAMPLES; sample += 1u)
        {
            const bool timed = r->times[0][sample] > 0.0;
            for (uint32_t arm = 0u; timed && arm < BUSTER_LINKER_ARMS; arm += 1u)
            {
                times[arm][count] = log(r->times[arm][sample]);
            }
            if (timed)
            {
                head_ratios[0][count] = times[1][count] - times[0][count];
                head_ratios[1][count] = times[1][count] - times[2][count];
                again_ratios[count] = times[2][count] - times[0][count];
                count += 1u;
            }
        }
        if (count != 0u)
        {
            const LinkerInterval head = linker_interval(head_ratios[0], head_ratios[1], count);
            const LinkerInterval again = linker_interval(again_ratios, NULL, count);
            const bool same_path = r->patched[0] == r->patched[1];
            // Few daemons stand for each arm, so a loss has to be more than what main has against itself.
            const bool slower = head.lower > BUSTER_LINKER_LIMIT && head.lower > again.upper;
            printf("| %s | %s | %.3f | %.3f |", edit->title, linker_edited[input], linker_interval(times[0], NULL, count).middle, linker_interval(times[1], NULL, count).middle);
            linker_print_interval(head);
            linker_print_interval(again);
            printf(" patched in %u and %u of %u holds%s%s%s |\n", r->patched[0], r->patched[1], r->holds, same_path ? "" : ", **another path**", slower ? ", **slower**" : "",
                   r->stale == 0u ? "" : ", **not a fresh link's bytes**");
            good = good && same_path && r->stale == 0u && !slower;
        }
        if (expected && r->holds != BUSTER_LINKER_PLACES)
        {
            printf("| %s | %s | | | | | **%u of %u holds found no object that main's daemon treats so** |\n", edit->title, linker_edited[input], BUSTER_LINKER_PLACES - r->holds, BUSTER_LINKER_PLACES);
            good = false;
        }
    }
    printf("\n");
    free(edits);
    return good;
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
        uint32_t over = 0u;
        uint32_t open = 0u;
        const char* machine = wfb_corpora_ask(wfb_text("cat '%s/machine'", results));
        printf("`buster-ld`, head `%.9s` over its base `%.9s` on the %s (`wf_bench --linker`, `%s`). A round has both builds at four places of their code, and main's a second time. Its ratio is that "
               "of the geometric means. Each cell is the mean of the rounds without their lowest and highest fifth, with its 95%% interval. The head's is taken against each of main's two runs, and is the mean of both.\n\n",
               settings->head, settings->base, machine[0] != '\0' ? machine : "machine that gave no name", settings->identity);
        linker_print_mode(results, settings, 0u, &over, &open);
        linker_print_mode(results, settings, 1u, &over, &open);
        const bool edits = !linker_wanted(settings, "daemon") || linker_print_edits(results, settings);
        printf("%s: %u rows over it, %u open%s.\n", over + open == 0u && edits ? "Within the 1% gate" : "**Not within the 1% gate**", over, open, edits ? "" : ", and an edit above is worse");
        result = over + open == 0u && edits ? 0 : 1;
    }
    return result;
}

static int linker_report(const char* directory)
{
    LinkerSettings settings = linker_settings(wfs_plain(directory));
    const char* results = wfs_fetch(directory, wfs_remote(directory, "linker", settings.identity));
    linker_take_inputs(&settings, results);
    const int result = linker_print(results, &settings);
    if (result == 3)
    {
        (void)wfs_shell("tail -n 3 '%s/run.log'", results);
    }
    return result;
}

// ---------------------------------------------------------------------------
// The self-test
// ---------------------------------------------------------------------------

// What a test's samples are: `rounds` rounds in which every place has a time of its own, about 1 ms, and the head and main
// again take so many thousandths of a millisecond longer, the head by `swing` more or less in every other round.
typedef struct LinkerTest LinkerTest;
struct LinkerTest
{
    uint32_t rounds;
    uint32_t head;
    uint32_t swing;
    uint32_t again;
    uint32_t outputs; // their kind
    // One thing that is wrong: a run stands twice in a round ('r'), the last round is missing ('m') or there is one more than the
    // receipt says ('x'), what the builds wrote is missing ('o') or told twice ('O'), or the receipt is another comparison's
    // ('c') or of other inputs ('i').
    char fault;
};

static bool linker_test_samples(const char* work, const LinkerSettings* settings, LinkerCell cell, LinkerTest test)
{
    FILE* file = fopen(wfb_text("%s/raw/%s.raw", work, linker_cell_name(cell)), "w");
    uint64_t random = 1u + cell.attempt;
    const uint32_t rounds = test.rounds + (test.fault == 'x' ? 1u : 0u) - (test.fault == 'm' ? 1u : 0u);
    for (uint32_t round = 0u; file != NULL && round < rounds; round += 1u)
    {
        uint32_t order[BUSTER_LINKER_RUNS];
        linker_shuffle(order, BUSTER_LINKER_RUNS, &random);
        const uint32_t noise = linker_below(&random, 40000u);
        const uint32_t longer[BUSTER_LINKER_ARMS] = { 0u, round % 2u == 0u ? test.head + test.swing : test.head - test.swing, test.again };
        for (uint32_t slot = 0u; slot < BUSTER_LINKER_RUNS; slot += 1u)
        {
            const uint32_t run = test.fault == 'r' && round == 7u && slot == 3u ? order[2] : order[slot];
            const uint32_t time = 1000000u + noise + 30000u * (run % BUSTER_LINKER_PLACES) + 1000u * longer[run / BUSTER_LINKER_PLACES] + linker_below(&random, 8000u);
            fprintf(file, "sample round=%u run=%u wall_ns=%u\n", round, run, time);
        }
    }
    LinkerSettings told = *settings;
    told.identity = test.fault == 'c' ? "another" : told.identity;
    told.linked = test.fault == 'i' ? "another" : told.linked;
    for (uint32_t i = 0u; file != NULL && i < (test.fault == 'o' ? 0u : test.fault == 'O' ? 2u : 1u); i += 1u)
    {
        fprintf(file, "outputs kind=%u\n", test.outputs);
    }
    const bool written = file != NULL && fprintf(file, "%s\n", linker_receipt(&told, cell, test.rounds)) > 0;
    return file != NULL && fclose(file) == 0 && written;
}

// Writes a place's edits, all of them but those that no object has. One thing can be wrong: the last sample of an edit is
// missing ('m') or stands twice ('d'), an edit is missing ('e') or told to have no object ('n'), or a path is told twice ('p').
static bool linker_test_edits(const char* work, const LinkerSettings* settings, uint32_t place, char fault)
{
    const LinkerCell cell = { .input = BUSTER_LINKER_INPUTS, .attempt = place };
    FILE* file = fopen(wfb_text("%s/raw/%s.raw", work, linker_cell_name(cell)), "w");
    for (uint32_t k = 0u; file != NULL && k < BUSTER_LINKER_EDITS * BUSTER_LINKER_EDIT_INPUTS; k += 1u)
    {
        const uint32_t edit = k / BUSTER_LINKER_EDIT_INPUTS;
        const uint32_t input = k % BUSTER_LINKER_EDIT_INPUTS;
        const bool at = edit == 2u && input == 1u; // where the fault is
        const bool none = (linker_edits[edit].nowhere & (1u << input)) != 0u || (at && fault == 'n');
        if (none)
        {
            fprintf(file, "none input=%u edit=%u\n", input, edit);
        }
        for (uint32_t sample = 0u; !none && !(at && fault == 'e') && sample < BUSTER_LINKER_ARMS * BUSTER_LINKER_EDIT_ROUNDS; sample += 1u)
        {
            const bool last = at && sample + 1u == BUSTER_LINKER_ARMS * BUSTER_LINKER_EDIT_ROUNDS;
            for (uint32_t times = last && fault == 'm' ? 0u : last && fault == 'd' ? 2u : 1u; times != 0u; times -= 1u)
            {
                fprintf(file, "edit input=%u edit=%u round=%u arm=%u wall_ns=%u\n", input, edit, sample / BUSTER_LINKER_ARMS, sample % BUSTER_LINKER_ARMS, 1000000u + sample);
            }
        }
        for (uint32_t arm = 0u; !none && !(at && fault == 'e') && arm < BUSTER_LINKER_ARMS + (at && fault == 'p' ? 1u : 0u); arm += 1u)
        {
            fprintf(file, "path input=%u edit=%u arm=%u patched=%u fresh=1\n", input, edit, arm % BUSTER_LINKER_ARMS, linker_edits[edit].patched ? 1u : 0u);
        }
    }
    const bool written = file != NULL && fprintf(file, "%s\n", linker_receipt(settings, cell, BUSTER_LINKER_EDIT_ROUNDS)) > 0;
    return file != NULL && fclose(file) == 0 && written;
}

// Whether the cell of this name comes next, or with "" none.
static bool linker_test_next(const char* work, const LinkerSettings* settings, const char* name)
{
    const LinkerCell next = linker_next(work, settings);
    const bool right = next.left ? strcmp(linker_cell_name(next), name) == 0 : name[0] == '\0';
    if (!right)
    {
        fprintf(stderr, "wf_bench --self-test FAIL: --linker times %s next, not '%s'\n", next.left ? linker_cell_name(next) : "nothing", name);
    }
    return right;
}

// The sets of samples: which count, and what they say.
static bool linker_test_sets(const char* work, const LinkerSettings* settings, size_t* count)
{
    static const struct
    {
        const char* what;
        LinkerTest test;
        bool whole;
        LinkerVerdict verdict;
    } cases[] = {
        { "equal builds", { .rounds = 200u }, true, LINKER_WITHIN },
        { "a head 3% slower", { .rounds = 200u, .head = 32u }, true, LINKER_OVER },
        { "a head on both sides of 1%", { .rounds = 200u, .head = 11u, .swing = 11u }, true, LINKER_OPEN },
        { "a main that is slower again", { .rounds = 200u, .again = 32u }, true, LINKER_OPEN },
        { "a round with a run twice", { .rounds = 200u, .fault = 'r' }, false, LINKER_WITHIN },
        { "a missing round", { .rounds = 200u, .fault = 'm' }, false, LINKER_WITHIN },
        { "a round too many", { .rounds = 200u, .fault = 'x' }, false, LINKER_WITHIN },
        { "too few rounds", { .rounds = BUSTER_LINKER_LEAST - 1u }, false, LINKER_WITHIN },
        { "no word of the outputs", { .rounds = 200u, .fault = 'o' }, false, LINKER_WITHIN },
        { "two words of the outputs", { .rounds = 200u, .fault = 'O' }, false, LINKER_WITHIN },
        { "another comparison's samples", { .rounds = 200u, .fault = 'c' }, false, LINKER_WITHIN },
        { "samples of other inputs", { .rounds = 200u, .fault = 'i' }, false, LINKER_WITHIN },
    };
    bool ok = true;
    for (size_t i = 0u; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        ok = linker_test_samples(work, settings, (LinkerCell){ 0 }, cases[i].test);
        LinkerRow* row = linker_row(work, settings, 0u, 0u);
        const LinkerInterval head = linker_ratio(row, 1u);
        const LinkerInterval again = linker_ratio(row, 2u);
        const double expected = ((double)cases[i].test.head - 0.5 * (double)cases[i].test.again) / 1070.0;
        const bool near = fabs(head.middle - 1.0 - expected) < 0.004 && fabs(again.middle - 1.0 - (double)cases[i].test.again / 1070.0) < 0.004;
        // One hold alone doesn't complete a row.
        ok = ok && row->rounds == (cases[i].whole ? cases[i].test.rounds : 0u) && !row->complete && (!cases[i].whole || (near && linker_verdict(row) == cases[i].verdict));
        if (!ok)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: --linker, %s: %u rounds, %.4f [%.4f, %.4f], main again %.4f\n", cases[i].what, row->rounds, head.middle, head.lower, head.upper, again.middle);
        }
        free(row);
    }
    *count = sizeof(cases) / sizeof(cases[0]);
    // A wrong program stays one, whatever a later hold wrote.
    ok = ok && linker_test_samples(work, settings, (LinkerCell){ 0 }, (LinkerTest){ .rounds = 200u, .outputs = LINKER_WRONG });
    ok = ok && linker_test_samples(work, settings, (LinkerCell){ .attempt = 1u }, (LinkerTest){ .rounds = 200u });
    LinkerRow* row = linker_row(work, settings, 0u, 0u);
    ok = ok && row->complete && row->rounds == 400u && row->outputs == LINKER_WRONG;
    free(row);
    ok = ok && unlink(wfb_text("%s/raw/hello_pie-default-1.raw", work)) == 0;
    // Edits: whole, with one that no object has although one should, and with a sample, an edit or a path missing or double.
    static const char faults[] = { ' ', 'n', 'm', 'd', 'e', 'p' };
    for (size_t i = 0u; ok && i < sizeof(faults); i += 1u)
    {
        LinkerEdits* edits = calloc(1u, sizeof(LinkerEdits));
        ok = edits != NULL && linker_test_edits(work, settings, 0u, faults[i]) && linker_read_edits(edits, work, settings, 0u) == (i < 2u);
        ok = ok && edits->relinks[2][1].holds == (i == 0u ? 1u : 0u) && edits->relinks[2][0].holds == (i < 2u ? 1u : 0u) && edits->relinks[4][0].holds == 0u;
        if (!ok)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: --linker, edits with the fault '%c'\n", faults[i]);
        }
        free(edits);
    }
    return ok && unlink(wfb_text("%s/raw/daemon-0.raw", work)) == 0;
}

static int wfb_self_test_linker(void)
{
    char* work = wfb_corpora_ask("mktemp -d");
    LinkerSettings settings = { .only = "hello_pie,daemon", .base = "b", .head = "h", .identity = "0123456789abcdef", .linked = "fedcba9876543210" };
    size_t sets = 0u;
    bool ok = work[0] != '\0' && wfs_shell("mkdir -p '%s/raw'", work) == 0 && linker_test_next(work, &settings, "hello_pie-default-0") && linker_test_sets(work, &settings, &sets);
    // The order of work: every row once, the edits at each place, every row again, then a row that is open until it's decided.
    const LinkerTest level = { .rounds = 200u };
    const LinkerTest open = { .rounds = 200u, .head = 11u, .swing = 11u };
    bool ordered = ok && linker_test_samples(work, &settings, (LinkerCell){ 0 }, open);
    ordered = ordered && linker_test_next(work, &settings, "hello_pie-one-0") && linker_test_samples(work, &settings, (LinkerCell){ .mode = 1u }, level);
    for (uint32_t place = 0u; ordered && place < BUSTER_LINKER_PLACES; place += 1u)
    {
        ordered = linker_test_next(work, &settings, wfb_text("daemon-%u", place)) && linker_test_edits(work, &settings, place, ' ');
    }
    ordered = ordered && linker_test_next(work, &settings, "hello_pie-default-1") && linker_test_samples(work, &settings, (LinkerCell){ .attempt = 1u }, open);
    ordered = ordered && linker_test_next(work, &settings, "hello_pie-one-1") && linker_test_samples(work, &settings, (LinkerCell){ .mode = 1u, .attempt = 1u }, level);
    ordered = ordered && linker_test_next(work, &settings, "hello_pie-default-2") && linker_test_samples(work, &settings, (LinkerCell){ .attempt = 2u }, open);
    ordered = ordered && linker_test_next(work, &settings, "hello_pie-default-3") && linker_test_samples(work, &settings, (LinkerCell){ .attempt = 3u }, (LinkerTest){ .rounds = 1900u });
    ordered = ordered && linker_test_next(work, &settings, "");
    // A row that nothing decides ends after the last hold.
    for (uint32_t attempt = 3u; ordered && attempt < BUSTER_LINKER_TRIES; attempt += 1u)
    {
        ordered = linker_test_samples(work, &settings, (LinkerCell){ .attempt = attempt }, open) &&
                  linker_test_next(work, &settings, attempt + 1u < BUSTER_LINKER_TRIES ? wfb_text("hello_pie-default-%u", attempt + 1u) : "");
    }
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
    // The interval, against numpy's numbers: of 0 to 99 thousandths, of small values of which every eighth is 0.5 too long, and of
    // both sets.
    static const LinkerInterval known[3] = { { 1.050745592, 1.042681442, 1.058872111 }, { 1.001143320, 1.000969515, 1.001317155 }, { 1.025644641, 1.021659858, 1.029644966 } };
    double values[2][120];
    for (uint32_t i = 0u; i < 100u; i += 1u)
    {
        values[0][i] = 0.001 * (double)((i * 37u) % 100u);
        values[1][i] = 0.002 * (double)((i * 37u) % 50u) / 50.0 + (i % 8u == 0u ? 0.5 : 0.0);
    }
    bool exact = true;
    for (uint32_t set = 0u; set < 3u; set += 1u)
    {
        const LinkerInterval interval = linker_interval(values[set % 2u], set == 2u ? values[1] : NULL, 100u);
        exact = exact && fabs(interval.middle - known[set].middle) < 1e-8 && fabs(interval.lower - known[set].lower) < 1e-8 && fabs(interval.upper - known[set].upper) < 1e-8;
    }
    // Equal builds read 0: twenty times three runs with a long tail, each in all six orders, so that every run was the head's as
    // often as main's. Against the mean of main's runs they don't.
    double means[120];
    for (uint32_t i = 0u; i < 120u; i += 1u)
    {
        static const uint8_t orders[6][3] = { { 0u, 1u, 2u }, { 0u, 2u, 1u }, { 1u, 0u, 2u }, { 1u, 2u, 0u }, { 2u, 0u, 1u }, { 2u, 1u, 0u } };
        const double k = (double)(i / 6u);
        const double runs[3] = { 0.001 * k, 0.0005 * k * k, 0.002 * k + (i / 6u % 3u == 0u ? 0.1 : 0.0) };
        const uint8_t* const order = orders[i % 6u];
        values[0][i] = runs[order[1]] - runs[order[0]];
        values[1][i] = runs[order[1]] - runs[order[2]];
        means[i] = 0.5 * (values[0][i] + values[1][i]);
    }
    const bool fair = fabs(linker_interval(values[0], values[1], 120u).middle - 1.0) < 1e-12 && fabs(linker_interval(means, NULL, 120u).middle - 1.0) > 1e-3;
    if (!bound || !pinned || !exact || !fair)
    {
        fprintf(stderr, "wf_bench --self-test FAIL: --linker: what is linked %d, the CPUs %d, the interval %d, equal builds %d\n", (int)bound, (int)pinned, (int)exact, (int)fair);
    }
    ok = ok && ordered && bound && pinned && exact && fair;
    (void)wfs_shell("rm -rf '%s'", work);
    printf("wf_bench --self-test: --linker %s (%zu sets of samples: the places' own times cancel, a main that isn't level with itself decides nothing, and samples that aren't whole or have another "
           "receipt don't count; edits with something missing or double; a wrong program stays one; the order of work; other inputs, and a part of them that is missing; a missing CPU, and one CPU alone; the interval of 100 values, and of equal builds with a long tail)\n",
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
        fputs("usage: wf_bench --linker build DIR INPUTS [REV] | send DIR OWNER TITLE LINK | report DIR\n", stderr);
    }
    return result;
}
