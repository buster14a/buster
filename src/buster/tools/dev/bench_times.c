// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --build-times, part of tools/dev/bench.c: whether a change makes the build slower than its merge base's, on
// the 9700X (docs/commands/build.md, "Comparing build times"). From the repository:
//
//   wf_bench --build-times build DIR [REV]              exports REV (HEAD) and its merge base with origin/main
//   wf_bench --build-times send DIR OWNER TITLE LINK    copies DIR to the 9700X and starts the timing there
//   wf_bench --build-times report DIR                   fetches the samples and prints the table: 0 every build passes, 1 one is
//                                                       slower or undecided, 3 unfinished
//   wf_bench --build-times edits [ROOT]                 whether each edit has its place in a tree, which CI asks of every change
//
// It builds everything that ships, with that machine's clang: clean in Develop and in Release, and in Develop after one of five
// edits. An edit is a text that a file has once, and what stands there instead (times_scenarios), so both sides of a change get
// the same one, in the first of its files that they have. From Mod 4b of docs/structure.md on the system's headers are precompiled, by system.h. After an
// edit of that the build has to make them anew, or its time isn't one of this edit.
//
// A round is four builds: base, head, head, base, and in every other round head, base, base, head, so that neither has the better
// places. For an edit the first two are the edit and the others take it back. A round's ratio is the head's two times over the
// base's two. Wall time and CPU time each have a verdict, from the 95% interval of the rounds' mean ratio (Student's t):
//
//   passes      the upper end is at most 1.01
//   slower      the lower end is above 1.01
//   undecided   anything else: five rounds more, up to 15, and what is undecided then doesn't pass
//
// Only the wall time of a clean build may stay undecided. It ends with one long compile, and scatters by 2% to 3% from round to round, so
// it would take 60 to 150 rounds. Then its CPU time decides, and the report says that its wall time is open. Slower still fails.
//
// A median ratio above the median noise, the rule before, called one of twelve times of two equal trees slower.
//
// A cell of samples counts only if each of its builds is there once and its receipt names the comparison and the toolchain. The
// toolchain is hashed in every hold, and when it changes the comparison ends and has to start over.
//
// The C compiler's programs aren't in CMake's build yet (Mod 5 of docs/structure.md). While a tree has drivers.flags, the
// harness builds them beside build.sh, with Ninja and the same flags, as fast as anybody could by hand.
//
// BUSTER_TIMES_ONLY names some of the builds, BUSTER_TIMES_BASE another base. BUSTER_SWEEP_HOST, BUSTER_SWEEP_LOCK and
// BUSTER_SWEEP_PAUSE are the sweep's.
// Layout: the builds; the settings, with the toolchain's identity; times_edit, times_command, times_build (one timed build); times_read and times_result; the
// steps; the report; the self-test.

#define BUSTER_TIMES_ROUNDS 5u
#define BUSTER_TIMES_ROUNDS_MOST 15u
#define BUSTER_TIMES_SLOTS 4u
#define BUSTER_TIMES_LIMIT 1.01
#define BUSTER_TIMES_HOLD_NS UINT64_C(100000000000)
#define BUSTER_TIMES_CELL_SECONDS 25.0 // about, for its place in the line
#define BUSTER_TIMES_LINE "build slot=%u head=%u wall=%.3f cpu=%.3f"

typedef struct TimesScenario TimesScenario;
struct TimesScenario
{
    const char* name;
    const char* title;
    const char* config;
    const char* files[3]; // of an edit: the first that a tree has
    const char* old_text;
    const char* new_text;
};

#define BUSTER_TIMES_SYSTEM "src/buster/system.h"

// The clean Develop builds come right before the edits, which start from one.
static const TimesScenario times_scenarios[] = {
    { "release", "Clean, Release", "Release", { NULL }, NULL, NULL },
    { "develop", "Clean, Develop", "Develop", { NULL }, NULL, NULL },
    { "base", "A declaration in the shared header", "Develop", { "src/buster/base.h" }, "#define BUSTER_UNUSED(value) ((void)(value))\n",
      "#define BUSTER_UNUSED(value) ((void)(value))\nint buster_build_edit(int value);\n" },
    { "system", "A declaration beside the system's headers", "Develop", { BUSTER_TIMES_SYSTEM, "src/buster/base.h" }, "#pragma once\n", "#pragma once\nint buster_system_edit(int value);\n" },
    { "arena", "A declaration beside the arena's", "Develop", { "src/buster/arena.h", "src/buster/lane.c", "src/buster/compiler/lane.c" }, "void arena_release(Arena* arena);\n",
      "void arena_release(Arena* arena);\nvoid arena_build_edit(Arena* arena);\n" },
    { "import", "A function of the linker", "Develop", { "src/buster/linker/import.c", "src/buster/compiler/import.c" }, " && header->sh_size % entry_size == 0;", " && header->sh_size % entry_size == 0 && header->sh_size != 1;" },
    { "lower", "A function of the C compiler", "Develop", { "src/buster/compiler/lower.c", "src/buster/compiler/c_wavefront_lower.c" }, "return stmt_semi < body_end ? stmt_semi + 1u : body_end;", "return stmt_semi <= body_end ? stmt_semi + 1u : body_end;" },
};

#define BUSTER_TIMES_SCENARIOS (sizeof(times_scenarios) / sizeof(times_scenarios[0]))

// Whether a build of a round is the head's: base, head, head, base, and the other way around in every other round.
static uint32_t times_side(uint32_t round, uint32_t slot)
{
    const uint32_t inner = slot == 1u || slot == 2u ? 1u : 0u;
    return round % 2u == 0u ? inner : 1u - inner;
}

typedef struct TimesSettings TimesSettings;
struct TimesSettings
{
    char* only;
    char* base;
    char* head;
    char* identity; // of the whole manifest: 16 digits of its hash
    char* tools;    // of the toolchain, from raw/tools: 16 digits too, or "-" before the first hold
};

// Takes the identity of the toolchain that made a comparison's samples in `directory`.
static void times_take_tools(TimesSettings* settings, const char* directory)
{
    settings->tools = wfb_corpora_ask(wfb_text("cat '%s/raw/tools' 2> /dev/null", directory));
    settings->tools = strlen(settings->tools) == 16u ? settings->tools : wfb_text("-");
}

// 16 digits of a hash over the tools that build, and the libraries that clang and lld load. An empty text where one is missing.
static char* times_toolchain(void)
{
    return wfb_corpora_ask("d=$(mktemp -d) && cd \"$d\" && for t in clang ld.lld cmake ninja; do f=$(command -v $t) && readlink -f \"$f\" >> tools || exit 1; done && "
                           "for t in clang ld.lld; do ldd \"$(command -v $t)\" > loaded && sed -n 's/.*=> \\(\\/[^ ]*\\).*/\\1/p' loaded >> tools || exit 1; done && "
                           "sort -u -o tools tools && xargs sha256sum < tools > hashes && sha256sum hashes > all && cut -c1-16 all; s=$?; rm -rf \"$d\"; exit $s");
}

// Ends unless the selection names some of the builds, each once.
static void times_expect_only(const char* only)
{
    const char* names[BUSTER_TIMES_SCENARIOS];
    for (size_t i = 0u; i < BUSTER_TIMES_SCENARIOS; i += 1u)
    {
        names[i] = times_scenarios[i].name;
    }
    const char* const wrong = wfs_misnamed(only, names, BUSTER_TIMES_SCENARIOS);
    if (wrong != NULL)
    {
        wfb_corpora_die("'%s' in '%s' is no build, or there twice: all, or some of release, develop, base, system, arena, import and lower", wrong, only);
    }
}

static TimesSettings times_settings(const char* directory)
{
    FILE* file = fopen(wfb_text("%s/manifest", directory), "r");
    char only[256] = "";
    char base[64] = "";
    char head[64] = "";
    char* identity = wfb_corpora_ask(wfb_text("sha256sum < '%s/manifest' | cut -c1-16", directory));
    if (file == NULL || fscanf(file, "%255s %63s %63s", only, base, head) != 3 || strlen(identity) != 16u)
    {
        wfb_corpora_die("%s has no manifest: run --build-times build first", directory);
    }
    fclose(file);
    times_expect_only(only);
    TimesSettings settings = { .only = wfb_text("%s", only), .base = wfb_text("%s", base), .head = wfb_text("%s", head), .identity = identity };
    times_take_tools(&settings, directory);
    return settings;
}

static bool times_wanted(const TimesSettings* settings, uint32_t scenario)
{
    return strcmp(settings->only, "all") == 0 || wfb_corpora_named(settings->only, times_scenarios[scenario].name);
}

// The file of an edit in a tree, whose path it gives, or NULL.
static char* times_text(const char* tree, const TimesScenario* scenario, const char** path)
{
    char* text = NULL;
    for (uint32_t i = 0u; text == NULL && i < sizeof(scenario->files) / sizeof(scenario->files[0]) && scenario->files[i] != NULL; i += 1u)
    {
        *path = wfb_text("%s/%s", tree, scenario->files[i]);
        FILE* file = fopen(*path, "rb");
        struct stat status;
        if (file != NULL && fstat(fileno(file), &status) == 0)
        {
            text = calloc(1u, (size_t)status.st_size + 1u);
            if (text == NULL || fread(text, 1u, (size_t)status.st_size, file) != (size_t)status.st_size)
            {
                wfb_corpora_die("can't read %s", *path);
            }
        }
        if (file != NULL)
        {
            fclose(file);
        }
    }
    return text;
}

// Puts an edit into a tree's file, or takes it back: false where the text to replace isn't there once.
static bool times_edit(const char* tree, const TimesScenario* scenario, bool in)
{
    const char* path = scenario->files[0];
    const char* from = in ? scenario->old_text : scenario->new_text;
    const char* to = in ? scenario->new_text : scenario->old_text;
    char* text = times_text(tree, scenario, &path);
    char* at = text != NULL ? strstr(text, from) : NULL;
    const bool good = at != NULL && strstr(at + 1, from) == NULL && (!in || strstr(text, to) == NULL);
    if (good)
    {
        // Whole or not at all, also if this process ends here.
        const char* const part = wfb_text("%s.part", path);
        FILE* file = linker_create(part);
        fwrite(text, 1u, (size_t)(at - text), file);
        fputs(to, file);
        fputs(at + strlen(from), file);
        linker_close(file, part);
        wfs_expect(rename(part, path) == 0 ? 0 : 1, "putting an edited file in its place");
    }
    else
    {
        fprintf(stderr, "build times: '%.60s' doesn't stand once in %s\n", from, path);
    }
    free(text);
    return good;
}

// The command that builds everything that ships in a tree. drivers.ninja is written once, by the flags that a tree has: the
// link line of buster-cc is that of buster-opt too, which keeps its own flags (#5819), as tests/compiler/gates.c has
// them.
// A side's tree as its archive has it, whose hash is in the manifest. One that differs is exported anew, with its builds: a file that is
// cut short, changed or still has an edit would be timed as the side's.
static bool times_tree(const char* here, const char* side)
{
    // tar says what differs from an archive, the times and owners of files too.
    const char* const same = wfb_text("cd '%s' && [ -d src-%s ] && [ \"$({ tar -df %s.tar -C src-%s; echo end; } 2>&1 | grep -v ': \\(Mod time\\|Mode\\|Uid\\|Gid\\) differs$')\" = end ]", here, side, side, side);
    bool good = wfs_shell("export LC_ALL=C; %s", same) == 0;
    if (!good)
    {
        printf("build times: exporting the %s\n", side);
        good = wfs_shell("cd '%s' && rm -rf src-%s && mkdir src-%s && tar -xf %s.tar -C src-%s", here, side, side, side, side) == 0 && wfs_shell("export LC_ALL=C; %s", same) == 0;
    }
    return good;
}

// Each hold gives what it starts a name in the environment, which only its descendants inherit, and writes it into its mark.
#define BUSTER_TIMES_HOLD "WF_BENCH_HOLD"

// Whether a process has this name of a hold. One that has ended or whose environment may not be read, as another user's, isn't the harness's.
// If the look itself fails, as without a descriptor left, `known` says so.
static bool times_is_of_hold(long process, const char* hold, bool* known)
{
    const char* const name = wfb_text(BUSTER_TIMES_HOLD "=%s", hold);
    FILE* const file = fopen(wfb_text("/proc/%ld/environ", process), "r");
    char* entry = NULL;
    size_t size = 0u;
    bool found = false;
    *known = *known && (file != NULL || errno == ENOENT || errno == ESRCH || errno == EACCES || errno == EPERM);
    while (!found && file != NULL && getdelim(&entry, &size, '\0', file) > 0)
    {
        found = strcmp(entry, name) == 0;
    }
    free(entry);
    if (file != NULL)
    {
        fclose(file);
    }
    return found;
}

// Ends what a hold has started and says whether none of it is left, which it has to know of every process. Any other one stays, wherever it works.
static bool times_end_hold(const char* hold)
{
    bool left = hold[0] != '\0';
    bool known = left;
    for (uint32_t i = 0u; left && i < 500u; i += 1u)
    {
        left = false;
        DIR* const processes = opendir("/proc");
        known = processes != NULL;
        for (const struct dirent* entry = known ? readdir(processes) : NULL; entry != NULL; entry = readdir(processes))
        {
            const long process = strtol(entry->d_name, NULL, 10);
            // Taken before the look at its name: if another one has the number by then, the signal reaches nobody.
            const bool other = process > 1 && process != getpid();
            const int held = other ? (int)syscall(SYS_pidfd_open, (pid_t)process, 0u) : -1;
            known = known && (!other || held >= 0 || errno == ESRCH);
            if (held >= 0 && times_is_of_hold(process, hold, &known))
            {
                left = true;
                (void)syscall(SYS_pidfd_send_signal, held, SIGKILL, NULL, 0u);
            }
            if (held >= 0)
            {
                close(held);
            }
        }
        if (known)
        {
            closedir(processes);
        }
        if (left)
        {
            const struct timespec pause = { .tv_nsec = 10000000 };
            (void)nanosleep(&pause, NULL);
        }
    }
    return known && !left;
}

// Where a hold says that it's at work, and its name. It takes that away only if it ends well.
static const char* times_mark(const char* here)
{
    return wfb_text("%s/holding", here);
}

// Both trees for a hold. Nothing is taken over from one that was cut short. Its builds may still run, since those of build.sh have a process
// group of their own. What they make of an edit is newer than the file that has been put back, so the next build would keep it.
static bool times_trees(const char* here)
{
    bool good = true;
    if (access(times_mark(here), F_OK) == 0)
    {
        printf("build times: the last hold was cut short\n");
        good = times_end_hold(wfb_corpora_ask(wfb_text("cat '%s'", times_mark(here)))) && wfs_shell("cd '%s' && rm -rf src-base src-head", here) == 0;
    }
    if (good)
    {
        const char* const hold = wfb_text("%ld-%llu", (long)getpid(), (unsigned long long)wfb_now_ns());
        // There as a whole before anything is started, so a mark always has a name.
        const char* const part = wfb_text("%s.part", times_mark(here));
        FILE* const mark = linker_create(part);
        fprintf(mark, "%s\n", hold);
        linker_close(mark, part);
        good = rename(part, times_mark(here)) == 0 && setenv(BUSTER_TIMES_HOLD, hold, 1) == 0;
    }
    return good && times_tree(here, wfs_sides[0]) && times_tree(here, wfs_sides[1]);
}

static const char* times_command(const char* tree, const char* config, bool clean)
{
    static const char rules[] = "rule cc\\n  command = clang $flags -Isrc -MMD -MF $out.d -c $in -o $out\\n  depfile = $out.d\\n  deps = gcc\\nrule link\\n  command = clang $in -o $out $libs\\n";
    return wfb_text("cd '%s' && export BUSTER_TOOLCHAIN=path BUSTER_HOST_ARCH=znver5 && " BUSTER_REVISION_PLACES "&& %s"
                    "if [ -e $rev_flags ] && [ ! -e build/drivers.ninja ]; then mkdir -p build && h=$(./build.sh print-host-flags | tr '\\0' ' ') && { printf '%s'; "
                    "for d in \"cc $rev_cc\" \"opt $rev_opt\" \"cxx $rev_cxx\"; do set -- $d; c=" BUSTER_REVISION_FLAGS("$1", "compile") "; l=" BUSTER_REVISION_FLAGS("$1", "link") "; "
                    "[ -n \"$c\" ] || c='-O3 -fno-strict-aliasing -Wall -Wextra -Werror -mllvm -enable-ipra -fno-pie'; [ -n \"$l\" ] || l=" BUSTER_REVISION_FLAGS("cc", "link") "; "
                    "printf 'build build/drivers/%%s.o: cc %%s\\n  flags = %%s %%s\\nbuild build/drivers/buster-%%s: link build/drivers/%%s.o\\n  libs = %%s\\n' $1 $2 \"$h\" \"$c\" $1 $1 \"$l\"; "
                    "done; } > build/drivers.ninja || exit 1; fi; "
                    "p=; if [ -e build/drivers.ninja ]; then ninja -f build/drivers.ninja > build/drivers.log 2>&1 & p=$!; fi; ./build.sh --config %s > build/build.log 2>&1; s=$?; "
                    "[ -z \"$p\" ] || wait $p || s=1; [ $s = 0 ] || tail -n 30 build/build.log build/drivers.log >&2; exit $s",
                    tree, clean ? "rm -rf build && mkdir build && " : "mkdir -p build && ", rules, config);
}

typedef struct TimesSample TimesSample;
struct TimesSample
{
    double wall; // seconds
    double cpu;
};

// Runs a build and takes its time and that of all its processes; zeros when it fails.
static TimesSample times_build(const char* tree, const char* config, bool clean)
{
    TimesSample sample = { 0 };
    char* const arguments[] = { "sh", "-c", (char*)times_command(tree, config, clean), NULL };
    pid_t child = -1;
    int status = -1;
    struct rusage usage = { 0 };
    fflush(NULL);
    // What the builds before it still have to write would be this one's time.
    sync();
    const uint64_t begin = wfb_now_ns();
    if (posix_spawn(&child, "/bin/sh", NULL, NULL, arguments, environ) == 0 && wait4(child, &status, 0, &usage) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0)
    {
        sample.wall = 1e-9 * (double)(wfb_now_ns() - begin);
        sample.cpu = (double)(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + 1e-6 * (double)(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec);
    }
    return sample;
}

// A round of a scenario, or for a clean build half of one, the `part`th: so much is timed in one go.
typedef struct TimesCell TimesCell;
struct TimesCell
{
    uint32_t scenario;
    uint32_t round;
    uint32_t part;
    bool left;
};

static uint32_t times_parts(uint32_t scenario)
{
    return times_scenarios[scenario].old_text == NULL ? 2u : 1u;
}

static const char* times_cell_name(TimesCell cell)
{
    return wfb_text("%s-%u-%u", times_scenarios[cell.scenario].name, cell.round, cell.part);
}

static const char* times_receipt(const TimesSettings* settings, TimesCell cell)
{
    return wfb_text("complete times=%s tools=%s cell=%s", settings->identity, settings->tools, times_cell_name(cell));
}

// The builds of a cell, from its samples, if they are whole: each of its slots once, in order and by the right side, and the
// receipt last.
static bool times_read_cell(const char* directory, const TimesSettings* settings, TimesCell cell, TimesSample samples[BUSTER_TIMES_SLOTS])
{
    FILE* file = fopen(wfb_text("%s/raw/%s.raw", directory, times_cell_name(cell)), "r");
    const uint32_t count = BUSTER_TIMES_SLOTS / times_parts(cell.scenario);
    const uint32_t end = (cell.part + 1u) * count;
    uint32_t slot = cell.part * count;
    char line[256] = "";
    bool whole = file != NULL;
    bool ended = false;
    while (whole && fgets(line, sizeof(line), file) != NULL)
    {
        const size_t length = strcspn(line, "\n");
        whole = line[length] == '\n' && !ended;
        line[length] = '\0';
        if (slot < end)
        {
            unsigned at = 0u;
            unsigned head = 0u;
            TimesSample sample = { 0 };
            char again[256] = "";
            whole = whole && sscanf(line, "build slot=%u head=%u wall=%lf cpu=%lf", &at, &head, &sample.wall, &sample.cpu) == 4;
            // As the harness writes it, so with nothing behind it and no number in another form.
            whole = whole && isfinite(sample.wall) && isfinite(sample.cpu) && snprintf(again, sizeof(again), BUSTER_TIMES_LINE, at, head, sample.wall, sample.cpu) < (int)sizeof(again) && strcmp(line, again) == 0;
            whole = whole && at == slot && head == times_side(cell.round, slot) && sample.wall > 0.0 && sample.cpu > 0.0;
            samples[whole ? slot : 0u] = sample;
            slot += 1u;
        }
        else
        {
            ended = whole && strcmp(line, times_receipt(settings, cell)) == 0;
            whole = ended;
        }
    }
    whole = whole && ended && ferror(file) == 0;
    if (file != NULL)
    {
        fclose(file);
    }
    return whole;
}

static bool times_read(const char* directory, const TimesSettings* settings, uint32_t scenario, uint32_t round, TimesSample samples[BUSTER_TIMES_SLOTS])
{
    bool whole = true;
    for (uint32_t part = 0u; whole && part < times_parts(scenario); part += 1u)
    {
        whole = times_read_cell(directory, settings, (TimesCell){ .scenario = scenario, .round = round, .part = part }, samples);
    }
    return whole;
}

typedef enum TimesVerdict TimesVerdict;
enum TimesVerdict
{
    TIMES_PASSES,
    TIMES_UNDECIDED,
    TIMES_SLOWER,
};

typedef struct TimesResult TimesResult;
struct TimesResult
{
    uint32_t rounds;
    double times[2]; // the means of the base and the head, in seconds
    double ratio;
    double low; // the ratio's 95% interval
    double high;
};

// Student's t for the 95% interval of the mean of so many rounds.
static double times_student(uint32_t rounds)
{
    return rounds <= 5u ? 2.776 : rounds <= 10u ? 2.262 : 2.145;
}

// The first `rounds` rounds of a scenario, in wall time or in CPU time; the rounds before the first that isn't whole.
static TimesResult times_result(const char* directory, const TimesSettings* settings, uint32_t scenario, bool cpu, uint32_t rounds)
{
    double ratios[BUSTER_TIMES_ROUNDS_MOST];
    TimesResult result = { .high = INFINITY };
    TimesSample samples[BUSTER_TIMES_SLOTS] = { 0 };
    while (result.rounds < rounds && times_read(directory, settings, scenario, result.rounds, samples))
    {
        double sides[2] = { 0.0 };
        for (uint32_t slot = 0u; slot < BUSTER_TIMES_SLOTS; slot += 1u)
        {
            sides[times_side(result.rounds, slot)] += 0.5 * (cpu ? samples[slot].cpu : samples[slot].wall);
        }
        ratios[result.rounds] = sides[1] / sides[0];
        result.times[0] += sides[0];
        result.times[1] += sides[1];
        result.ratio += ratios[result.rounds];
        result.rounds += 1u;
    }
    if (result.rounds >= BUSTER_TIMES_ROUNDS)
    {
        const double count = (double)result.rounds;
        double squares = 0.0;
        result.times[0] /= count;
        result.times[1] /= count;
        result.ratio /= count;
        for (uint32_t round = 0u; round < result.rounds; round += 1u)
        {
            squares += (ratios[round] - result.ratio) * (ratios[round] - result.ratio);
        }
        const double reach = times_student(result.rounds) * sqrt(squares / (count - 1.0) / count);
        result.low = result.ratio - reach;
        result.high = result.ratio + reach;
    }
    return result;
}

static TimesVerdict times_verdict(TimesResult result)
{
    return result.high <= BUSTER_TIMES_LIMIT ? TIMES_PASSES : result.low > BUSTER_TIMES_LIMIT ? TIMES_SLOWER : TIMES_UNDECIDED;
}

// Whether a scenario's wall time stays open: it's a clean build's, and all the rounds that there can be don't decide it.
static bool times_open(const char* directory, const TimesSettings* settings, uint32_t scenario, uint32_t rounds)
{
    return times_scenarios[scenario].old_text == NULL && rounds == BUSTER_TIMES_ROUNDS_MOST && times_verdict(times_result(directory, settings, scenario, false, rounds)) == TIMES_UNDECIDED;
}

// The verdict of a scenario's first `rounds` rounds: the worse one of wall time and CPU time, or that of the CPU time alone if the wall
// time stays open.
static TimesVerdict times_judge(const char* directory, const TimesSettings* settings, uint32_t scenario, uint32_t rounds)
{
    const TimesVerdict wall = times_verdict(times_result(directory, settings, scenario, false, rounds));
    const TimesVerdict cpu = times_verdict(times_result(directory, settings, scenario, true, rounds));
    return wall > cpu && !times_open(directory, settings, scenario, rounds) ? wall : cpu;
}

// The rounds that a scenario needs: five more as long as those that are there don't decide it.
static uint32_t times_rounds(const char* directory, const TimesSettings* settings, uint32_t scenario)
{
    uint32_t rounds = BUSTER_TIMES_ROUNDS;
    while (rounds < BUSTER_TIMES_ROUNDS_MOST && times_result(directory, settings, scenario, false, rounds).rounds == rounds && times_judge(directory, settings, scenario, rounds) == TIMES_UNDECIDED)
    {
        rounds += BUSTER_TIMES_ROUNDS;
    }
    return rounds;
}

// The next cell: a round of every scenario after another, then those that need more.
static TimesCell times_next(const char* directory, const TimesSettings* settings)
{
    TimesCell next = { 0 };
    for (uint32_t round = 0u; !next.left && round < BUSTER_TIMES_ROUNDS_MOST; round += 1u)
    {
        for (uint32_t scenario = 0u; !next.left && scenario < BUSTER_TIMES_SCENARIOS; scenario += 1u)
        {
            const bool wanted = times_wanted(settings, scenario) && round < times_rounds(directory, settings, scenario);
            for (uint32_t part = 0u; !next.left && wanted && part < times_parts(scenario); part += 1u)
            {
                const TimesCell cell = { .scenario = scenario, .round = round, .part = part, .left = true };
                TimesSample samples[BUSTER_TIMES_SLOTS];
                next = times_read_cell(directory, settings, cell, samples) ? next : cell;
            }
        }
    }
    return next;
}

// The system's precompiled headers, which Mod 4b's build makes in a configuration's directory: one for the code and one for the tests (docs/structure.md, "Build").
static const char* const times_headers[] = { "system-code.pch", "system-test.pch" };

// Whether a build after an edit of the system's headers has made both of their precompiled forms anew. Another precompiled header says nothing of them. A tree without
// the file has nothing to make.
static bool times_headers_made(const char* tree, const TimesScenario* scenario)
{
    const char* const header = wfb_text("%s/" BUSTER_TIMES_SYSTEM, tree);
    const bool asked = strcmp(scenario->files[0] != NULL ? scenario->files[0] : "", BUSTER_TIMES_SYSTEM) == 0 && access(header, F_OK) == 0;
    bool made = true;
    for (uint32_t i = 0u; asked && i < sizeof(times_headers) / sizeof(times_headers[0]); i += 1u)
    {
        if (wfs_shell("[ -n \"$(find '%s/build/cmake' -path '*/%s/%s' -newer '%s' -print -quit)\" ]", tree, scenario->config, times_headers[i], header) != 0)
        {
            fprintf(stderr, "build times: %s has changed, and the build has not made %s/%s since\n", header, scenario->config, times_headers[i]);
            made = false;
        }
    }
    return made;
}

// Times a cell. Both trees have no edit before it and after it, and for an edit they are built first, which isn't timed.
static bool times_cell(const char* here, TimesCell cell, FILE* samples)
{
    const TimesScenario* scenario = &times_scenarios[cell.scenario];
    const uint32_t count = BUSTER_TIMES_SLOTS / times_parts(cell.scenario);
    const char* trees[2] = { wfb_text("%s/src-base", here), wfb_text("%s/src-head", here) };
    bool good = true;
    for (uint32_t side = 0u; good && scenario->old_text != NULL && side < 2u; side += 1u)
    {
        good = times_build(trees[side], scenario->config, false).wall > 0.0;
    }
    for (uint32_t i = 0u; good && i < count; i += 1u)
    {
        const uint32_t slot = cell.part * count + i;
        const uint32_t side = times_side(cell.round, slot);
        const char* tree = trees[side];
        good = scenario->old_text == NULL || times_edit(tree, scenario, slot < BUSTER_TIMES_SLOTS / 2u);
        const TimesSample sample = good ? times_build(tree, scenario->config, scenario->old_text == NULL) : (TimesSample){ 0 };
        good = sample.wall > 0.0 && times_headers_made(tree, scenario);
        fprintf(samples, BUSTER_TIMES_LINE "\n", slot, side, sample.wall, sample.cpu);
    }
    return good;
}

static const char times_hashes[] = "export LC_ALL=C && sha256sum wf_bench base.tar head.tar";

static int times_hold(const char* directory)
{
    const uint64_t start = wfb_now_ns();
    setvbuf(stdout, NULL, _IOLBF, 0u);
    TimesSettings settings = times_settings(wfs_plain(directory));
    const char* here = wfb_corpora_ask(wfb_text("cd '%s' && pwd -P", directory));
    cpu_set_t all;
    const char* tools = times_toolchain();
    if (!linker_cpus(&all) || strlen(tools) != 16u)
    {
        wfb_corpora_die("a build takes all CPUs, and clang, ld.lld, cmake and ninja");
    }
    if (strcmp(settings.tools, "-") == 0)
    {
        wfs_expect(wfs_shell("echo %s > '%s/raw/tools'", tools, here), "naming the toolchain");
        times_take_tools(&settings, here);
    }
    if (strcmp(settings.tools, tools) != 0)
    {
        wfb_corpora_die("the toolchain has changed since the first hold (%s, now %s): start this comparison over", settings.tools, tools);
    }
    int status = wfs_shell("cd '%s' && { head -n 1 manifest && %s; } | cmp -s - manifest", here, times_hashes) == 0 && times_trees(here) ? 0 : 1;
    uint64_t longest = 0u;
    TimesCell cell = times_next(here, &settings);
    while (status == 0 && cell.left && wfb_now_ns() - start + longest < BUSTER_TIMES_HOLD_NS)
    {
        const uint64_t before = wfb_now_ns();
        const char* name = times_cell_name(cell);
        const char* part = wfb_text("%s/raw/%s.part", here, name);
        FILE* samples = linker_create(part);
        status = times_cell(here, cell, samples) ? 0 : 1;
        fprintf(samples, "%s\n", status == 0 ? times_receipt(&settings, cell) : "failed");
        linker_close(samples, part);
        status = status == 0 && rename(part, wfb_text("%s/raw/%s.raw", here, name)) == 0 ? 0 : 1;
        const uint64_t took = wfb_now_ns() - before;
        longest = took > longest ? took : longest;
        printf("build times: %s %s in %.1f s\n", name, status == 0 ? "timed" : "failed", 1e-9 * (double)took);
        cell = times_next(here, &settings);
    }
    status = status == 0 && unlink(times_mark(here)) == 0 ? 0 : 1;
    printf("build times: held %.1f s\n", 1e-9 * (double)(wfb_now_ns() - start));
    return status;
}

// About how many seconds of the machine the comparison still takes, and 0 if nothing is left. A cell is two or four builds.
static double times_left(const char* directory, const TimesSettings* settings)
{
    double left = 0.0;
    for (uint32_t scenario = 0u; scenario < BUSTER_TIMES_SCENARIOS; scenario += 1u)
    {
        const uint32_t rounds = times_wanted(settings, scenario) ? times_rounds(directory, settings, scenario) : 0u;
        for (uint32_t round = 0u; round < rounds; round += 1u)
        {
            for (uint32_t part = 0u; part < times_parts(scenario); part += 1u)
            {
                TimesSample samples[BUSTER_TIMES_SLOTS];
                const TimesCell cell = { .scenario = scenario, .round = round, .part = part, .left = true };
                left += times_read_cell(directory, settings, cell, samples) ? 0.0 : BUSTER_TIMES_CELL_SECONDS;
            }
        }
    }
    return left;
}

static int times_run(const char* directory, const char* self)
{
    TimesSettings settings = times_settings(wfs_plain(directory));
    wfs_prepare_run(directory);
    const unsigned pause = (unsigned)atoi(wfb_corpora_setting("BUSTER_SWEEP_PAUSE", "30"));
    WflLine line = wfs_join_line(directory, self);
    int failures = 0;
    double left = times_left(directory, &settings);
    while (failures < 3 && left > 0.0)
    {
        const int status = wfs_turn(&line, "--build-times", left);
        failures = status == 0 ? 0 : failures + 1;
        times_take_tools(&settings, directory);
        left = times_left(directory, &settings);
        if (status != 0 && failures < 3 && left > 0.0)
        {
            sleep(pause);
        }
    }
    wfl_leave(&line);
    printf("build times: %s\n", failures < 3 ? "finished" : "stopped after three holds that failed");
    return failures < 3 ? 0 : 1;
}

// Whether each edit has its place in a tree: its text stands there once, and what it puts there nowhere. It only reads.
static bool times_edits(const char* tree)
{
    bool all = true;
    for (uint32_t i = 0u; i < BUSTER_TIMES_SCENARIOS; i += 1u)
    {
        const TimesScenario* const scenario = &times_scenarios[i];
        const char* path = scenario->files[0];
        char* const text = scenario->old_text != NULL ? times_text(tree, scenario, &path) : NULL;
        const char* const at = text != NULL ? strstr(text, scenario->old_text) : NULL;
        const bool good = scenario->old_text == NULL || (at != NULL && strstr(at + 1, scenario->old_text) == NULL && strstr(text, scenario->new_text) == NULL);
        if (!good)
        {
            fprintf(stderr, "build times: the edit '%s' has no place in %s. This has to stand there once (times_scenarios in src/buster/tools/dev/bench_times.c): %.*s\n", scenario->name, path, (int)strcspn(scenario->old_text, "\n"), scenario->old_text);
        }
        all = all && good;
        free(text);
    }
    return all;
}

static int times_prepare(const char* directory, const char* revision)
{
    char* head = NULL;
    char* base = NULL;
    wfs_change(revision, "BUSTER_TIMES_BASE", &base, &head);
    wfs_plain(directory);
    const char* only = wfs_plain(wfb_corpora_setting("BUSTER_TIMES_ONLY", "all"));
    times_expect_only(only);
    wfs_expect(wfs_shell("[ ! -e '%s' ] || [ -e '%s/base.tar' ] || [ -z \"$(ls -A '%s')\" ]", directory, directory, directory), "finding only a comparison in the directory");
    wfs_expect(wfs_shell("rm -rf '%s' && mkdir -p '%s' && git archive -o '%s/base.tar' %s && git archive -o '%s/head.tar' %s", directory, directory, directory, base, directory, head),
               "exporting both sides");
    wfs_expect(wfs_shell("cp /proc/%ld/exe '%s/wf_bench'", (long)getpid(), directory), "copying wf_bench");
    // An edit that a side doesn't have a place for would only show there.
    for (uint32_t side = 0u; side < 2u; side += 1u)
    {
        wfs_expect(wfs_shell("mkdir '%s/src-%s' && tar -xf '%s/%s.tar' -C '%s/src-%s'", directory, wfs_sides[side], directory, wfs_sides[side], directory, wfs_sides[side]), "exporting a side");
        wfs_expect(times_edits(wfb_text("%s/src-%s", directory, wfs_sides[side])) ? 0 : 1, wfb_text("finding a place for each edit in the %s", wfs_sides[side]));
    }
    wfs_expect(wfs_shell("cd '%s' && { echo '%s %s %s' && %s; } > manifest", directory, only, base, head, times_hashes), "writing the manifest");
    wfs_keep_revisions(directory, base, head);
    printf("build times: exported both sides to %s; next: wf_bench --build-times send %s OWNER TITLE LINK\n", directory, directory);
    return 0;
}

static int times_send(const char* directory, const char* owner, const char* title, const char* link)
{
    const TimesSettings settings = times_settings(wfs_plain(directory));
    wfs_write_owner(directory, owner, title, link);
    wfs_expect(wfs_shell("cd '%s' && tar -czf sweep.tgz wf_bench manifest owner base.tar head.tar", directory), "packing");
    wfs_upload(directory, wfs_remote(directory, "times", settings.identity), "--build-times");
    return 0;
}

static int times_print(const char* results, const TimesSettings* settings)
{
    const TimesCell next = times_next(results, settings);
    int status = 3;
    if (next.left)
    {
        printf("build times: not finished; next is %s\n", times_cell_name(next));
    }
    else
    {
        const char* machine = wfb_corpora_ask(wfb_text("cat '%s/machine'", results));
        static const char* const verdicts[] = { "passes", "**undecided**", "**slower**" };
        uint32_t counts[3] = { 0u };
        uint32_t open = 0u;
        printf("Builds of everything that ships, head `%.9s` against its base `%.9s` on the %s (`wf_bench --build-times`, `%s`). Means of rounds of two builds each, with the 95%% interval of head / "
               "base in brackets. A build passes if the upper end is at most +1%%. A clean build's wall time may stay open, unless it's shown to be slower.\n\n",
               settings->head, settings->base, machine[0] != '\0' ? machine : "machine that gave no name", settings->identity);
        printf("| Build | Wall time: base, s | head, s | head / base | CPU time: base, s | head, s | head / base | Rounds | |\n"
               "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |\n");
        for (uint32_t scenario = 0u; scenario < BUSTER_TIMES_SCENARIOS; scenario += 1u)
        {
            if (times_wanted(settings, scenario))
            {
                const uint32_t rounds = times_rounds(results, settings, scenario);
                const TimesResult wall = times_result(results, settings, scenario, false, rounds);
                const TimesResult cpu = times_result(results, settings, scenario, true, rounds);
                const TimesVerdict verdict = times_judge(results, settings, scenario, rounds);
                printf("| %s | %.2f | %.2f | %+.2f%% (%+.2f to %+.2f) | %.1f | %.1f | %+.2f%% (%+.2f to %+.2f) | %u | %s |\n", times_scenarios[scenario].title, wall.times[0], wall.times[1],
                       100.0 * (wall.ratio - 1.0), 100.0 * (wall.low - 1.0), 100.0 * (wall.high - 1.0), cpu.times[0], cpu.times[1], 100.0 * (cpu.ratio - 1.0), 100.0 * (cpu.low - 1.0),
                       100.0 * (cpu.high - 1.0), rounds, verdict == TIMES_PASSES && times_open(results, settings, scenario, rounds) ? "passes, wall time open" : verdicts[verdict]);
                counts[verdict] += 1u;
                open += verdict == TIMES_PASSES && times_open(results, settings, scenario, rounds) ? 1u : 0u;
            }
        }
        // For src/buster/tools/ci/receipt.c, whose other lines wfs_print_evidence has.
        static const char* const words[] = { "within", "undecided", "slower" };
        for (uint32_t scenario = 0u; scenario < BUSTER_TIMES_SCENARIOS; scenario += 1u)
        {
            if (times_wanted(settings, scenario))
            {
                const uint32_t rounds = times_rounds(results, settings, scenario);
                const TimesVerdict verdict = times_judge(results, settings, scenario, rounds);
                printf("evidence result times %s %s\n", times_scenarios[scenario].name, verdict == TIMES_PASSES && times_open(results, settings, scenario, rounds) ? "open" : words[verdict]);
            }
        }
        printf("evidence toolchain builds-on-the-9700X %s\n", settings->tools);
        status = counts[TIMES_PASSES] != 0u && counts[TIMES_UNDECIDED] == 0u && counts[TIMES_SLOWER] == 0u ? 0 : 1;
        printf("\n%s: %u pass (%u with an open wall time), %u undecided, %u slower.\n",
               status != 0 ? "**Not every build passes**" : open != 0u ? "No build is shown to be slower by more than 1%" : "No build is slower by more than 1%", counts[TIMES_PASSES], open, counts[TIMES_UNDECIDED],
               counts[TIMES_SLOWER]);
    }
    return status;
}

static int times_report(const char* directory)
{
    TimesSettings settings = times_settings(wfs_plain(directory));
    const char* results = wfs_fetch(directory, wfs_remote(directory, "times", settings.identity));
    times_take_tools(&settings, results);
    const int result = times_print(results, &settings);
    if (result == 3)
    {
        (void)wfs_shell("tail -n 3 '%s/run.log'", results);
    }
    else
    {
        wfs_print_revisions(directory, settings.identity);
        wfs_print_evidence(directory, "");
    }
    return result;
}

// A build of 10 s of wall time and 40 s of CPU time, by a head that is `head` percent slower, in rounds that scatter by up to
// `scatter` percent either way. The first build of a round is `place` percent faster, whose ever it is.
typedef struct TimesTest TimesTest;
struct TimesTest
{
    double head;
    double scatter;
    double place;
    bool cpu; // the head is slower in CPU time alone
    bool wall; // or in wall time alone
    bool steady; // the CPU time doesn't scatter
};

// Writes the cells of a scenario's rounds from `first` on.
static bool times_test_samples(const char* work, const TimesSettings* settings, uint32_t scenario, uint32_t first, uint32_t rounds, TimesTest test)
{
    static const double scatters[] = { -1.0, 0.5, 1.0, -0.5, 0.0 };
    bool good = true;
    for (uint32_t round = first; good && round < first + rounds; round += 1u)
    {
        const uint32_t parts = times_parts(scenario);
        for (uint32_t part = 0u; good && part < parts; part += 1u)
        {
            const TimesCell cell = { .scenario = scenario, .round = round, .part = part };
            FILE* file = fopen(wfb_text("%s/raw/%s.raw", work, times_cell_name(cell)), "w");
            for (uint32_t slot = part * BUSTER_TIMES_SLOTS / parts; file != NULL && slot < (part + 1u) * BUSTER_TIMES_SLOTS / parts; slot += 1u)
            {
                const uint32_t side = times_side(round, slot);
                const double place = slot == 0u ? 1.0 - 0.01 * test.place : 1.0;
                const double factor = (side == 1u ? 1.0 + 0.01 * test.scatter * scatters[round % 5u] : 1.0) * place;
                const double slower = side == 1u ? 1.0 + 0.01 * test.head : 1.0;
                fprintf(file, BUSTER_TIMES_LINE "\n", slot, side, 10.0 * factor * (test.cpu ? 1.0 : slower), 40.0 * (test.steady ? place : factor) * (test.wall ? 1.0 : slower));
            }
            good = file != NULL && fprintf(file, "%s\n", times_receipt(settings, cell)) > 0 && fclose(file) == 0;
        }
    }
    return good;
}

// Whether a scenario with such builds ends after so many rounds with this verdict, and no round earlier.
static bool times_test_verdict(const char* work, const TimesSettings* settings, uint32_t scenario, TimesTest test, uint32_t rounds, TimesVerdict verdict)
{
    bool good = wfs_shell("rm -f '%s'/raw/*.raw", work) == 0;
    for (uint32_t there = 0u; good && there < rounds; there += BUSTER_TIMES_ROUNDS)
    {
        const TimesCell next = times_next(work, settings);
        good = next.left && times_left(work, settings) > 0.0 && next.scenario == scenario && next.round == there && times_test_samples(work, settings, scenario, there, BUSTER_TIMES_ROUNDS, test);
    }
    good = good && !times_next(work, settings).left && times_left(work, settings) == 0.0 && times_judge(work, settings, scenario, rounds) == verdict;
    if (!good)
    {
        fprintf(stderr, "wf_bench --self-test: --build-times FAIL, a head that is %.1f%% slower, with rounds that scatter by %.1f%% and a first build that is %.1f%% faster\n", test.head, test.scatter,
                test.place);
    }
    return good;
}

// Another program that does nothing in a directory, in a session of its own as an orphan's, with a hold's name or without one.
static pid_t times_test_process(const char* directory, const char* hold)
{
    int ready[2] = { -1, -1 };
    fflush(NULL);
    const pid_t child = pipe2(ready, O_CLOEXEC) == 0 ? fork() : -1;
    if (child == 0)
    {
        if (setsid() > 0 && chdir(directory) == 0 && (hold != NULL ? setenv(BUSTER_TIMES_HOLD, hold, 1) : unsetenv(BUSTER_TIMES_HOLD)) == 0)
        {
            execlp("sleep", "sleep", "60", (char*)NULL);
        }
        (void)!write(ready[1], "x", 1u);
        _exit(127);
    }
    // The pipe closes without a byte once the other program runs.
    char byte = '\0';
    close(ready[1]);
    const bool good = child > 0 && read(ready[0], &byte, 1u) == 0;
    close(ready[0]);
    return good ? child : -1;
}

// With one descriptor left for /proc nobody can say what still runs, and with two whose it is.
static void times_test_blind(const char* spare)
{
    const int next = dup(2);
    const struct rlimit few = { .rlim_cur = (rlim_t)(next + atoi(spare)), .rlim_max = (rlim_t)(next + atoi(spare)) };
    exit(next >= 0 && close(next) == 0 && setrlimit(RLIMIT_NOFILE, &few) == 0 && !times_end_hold("nobody's") ? 1 : 0);
}

// A side's tree stays as its archive has it: after an edit that was killed while it wrote, one that was left in, changes by others, and a hold
// that was cut short.
static bool times_test_trees(const char* work)
{
    const char* const tree = wfb_text("%s/src-base", work);
    bool good = wfs_shell("mkdir -p '%s/made' && echo else > '%s/made/other'", work, work) == 0;
    const TimesScenario* edit = NULL;
    for (uint32_t scenario = 0u; good && scenario < BUSTER_TIMES_SCENARIOS; scenario += 1u)
    {
        const TimesScenario* const each = &times_scenarios[scenario];
        if (each->old_text != NULL)
        {
            const char* const path = wfb_text("%s/made/%s", work, each->files[0]);
            good = wfs_shell("mkdir -p \"$(dirname '%s')\"", path) == 0;
            FILE* const file = linker_create(path);
            fprintf(file, "before\n%safter\n", each->old_text);
            linker_close(file, path);
            edit = each;
        }
    }
    good = good && edit != NULL && wfs_shell("cd '%s/made' && tar -cf ../base.tar *", work) == 0;
    const char* const file = good ? wfb_text("src-base/%s", edit->files[0]) : "";
    // A build's files show whether the tree was exported anew.
    const char* const kept = wfb_text("%s/src-base/build", work);
    const int out = dup(1);
    const int nowhere = open("/dev/null", O_WRONLY);
    fflush(stdout);
    good = good && out >= 0 && nowhere >= 0 && dup2(nowhere, 1) == 1 && times_tree(work, "base") && mkdir(kept, 0700) == 0 && times_tree(work, "base") && access(kept, F_OK) == 0;
    if (good)
    {
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            // The kernel ends it with SIGXFSZ at the ninth byte that it writes to a file.
            const struct rlimit none = { 0 };
            const struct rlimit few = { .rlim_cur = 8u, .rlim_max = 8u };
            _exit(setrlimit(RLIMIT_CORE, &none) == 0 && setrlimit(RLIMIT_FSIZE, &few) == 0 && times_edit(tree, edit, true) ? 0 : 1);
        }
        int status = 0;
        good = child > 0 && waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGXFSZ && times_tree(work, "base") && access(kept, F_OK) == 0;
    }
    const char* const changes[] = { "sed -i '$d' '%s'", "truncate -s 9 '%s'", "echo more >> '%s'", "rm '%s'", "sed -i s/before/behind/ '%s'", "echo other > src-base/other # '%s'" };
    for (size_t i = 0u; good && i < sizeof(changes) / sizeof(changes[0]); i += 1u)
    {
        good = (access(kept, F_OK) == 0 || mkdir(kept, 0700) == 0) && wfs_shell("cd '%s' && %s", work, wfb_text(changes[i], file)) == 0 && times_tree(work, "base") && access(kept, F_OK) != 0;
        good = good && wfs_shell("cd '%s' && diff -r made src-base > /dev/null", work) == 0;
    }
    // A hold that ended well leaves its trees and their builds to the next. After any other both are new, and what still works there is ended.
    good = good && wfs_shell("cd '%s' && cp base.tar head.tar", work) == 0 && times_trees(work) && unlink(times_mark(work)) == 0 && (access(kept, F_OK) == 0 || mkdir(kept, 0700) == 0) && times_trees(work) && access(kept, F_OK) == 0;
    // One process has the hold's name and works elsewhere, one has another hold's in the tree, and one none at all there.
    pid_t children[3] = { -1, -1, -1 };
    const char* const names[3] = { getenv(BUSTER_TIMES_HOLD), wfb_text("%s1", getenv(BUSTER_TIMES_HOLD)), NULL };
    for (uint32_t i = 0u; good && i < 3u; i += 1u)
    {
        children[i] = times_test_process(i == 0u ? "/" : kept, names[i]);
        good = children[i] > 0;
    }
    good = good && access(times_mark(work), F_OK) == 0 && times_trees(work) && access(kept, F_OK) != 0;
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        int status = 0;
        const pid_t ended = children[i] > 0 ? waitpid(children[i], &status, WNOHANG) : -1;
        good = good && (i == 0u ? ended == children[i] && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL : ended == 0);
        if (children[i] > 0 && ended == 0)
        {
            (void)kill(children[i], SIGKILL);
            (void)waitpid(children[i], &status, 0);
        }
    }
    good = good && wfs_test_refuses(times_test_blind, "1") && wfs_test_refuses(times_test_blind, "2") && times_end_hold("nobody's");
    // A mark without a name says nothing about what may be ended.
    good = good && wfs_shell("cd '%s' && : > holding", work) == 0 && !times_trees(work) && unlink(times_mark(work)) == 0;
    (void)unsetenv(BUSTER_TIMES_HOLD);
    // Without its archive a tree isn't one.
    const int hidden = wfb_silence_stderr();
    good = good && wfs_shell("rm '%s/base.tar'", work) == 0 && !times_tree(work, "base");
    wfb_restore_stderr(hidden);
    fflush(stdout);
    (void)dup2(out, 1);
    close(out);
    close(nowhere);
    return good;
}

static void times_test_settings(const char* directory)
{
    (void)times_settings(directory);
}

// A report of a comparison without a build.
static void times_test_nothing(const char* directory)
{
    const TimesSettings settings = { .only = "nothing", .base = "b", .head = "h", .identity = "0123456789abcdef", .tools = "fedcba9876543210" };
    exit(times_print(directory, &settings));
}

// Selections that name something else, and samples with a line, a word or a number that the harness doesn't write.
static bool times_test_strict(const char* work, const TimesSettings* settings, uint32_t edit)
{
    static const char* const right[] = { "all", "release", "develop,import", "lower,system,arena,base" };
    static const char* const wrong[] = { "", ",", "relese", "develop,imprt", "develop,", "develop,,import", "develop,develop", "dev", "all,develop" };
    bool good = true;
    for (size_t i = 0u; good && i < sizeof(right) / sizeof(right[0]); i += 1u)
    {
        good = !wfs_test_refuses(times_expect_only, right[i]);
    }
    for (size_t i = 0u; good && i < sizeof(wrong) / sizeof(wrong[0]); i += 1u)
    {
        good = wfs_test_refuses(times_expect_only, wrong[i]);
    }
    good = good && wfs_shell("echo 'develop b h' > '%s/manifest'", work) == 0 && !wfs_test_refuses(times_test_settings, work);
    good = good && wfs_shell("echo 'relese b h' > '%s/manifest'", work) == 0 && wfs_test_refuses(times_test_settings, work) && wfs_test_refuses(times_test_nothing, work);
    // The first leaves the samples as they are.
    static const char* const edits[] = {
        "s/x/x/", "2s/wall=[0-9.]*/wall=inf/", "2s/cpu=.*/cpu=inf/", "2s/cpu=.*/cpu=nan/", "2s/wall=/wall=-/", "2s/$/ more/", "2s/wall=/wall=0/", "2s/$/e3/", "2i something else", "1i complete", "$p", "$a build slot=0 head=0 wall=1.000 cpu=1.000", "$!b; s/$/ more/",
    };
    for (size_t i = 0u; good && i < sizeof(edits) / sizeof(edits[0]); i += 1u)
    {
        TimesSample samples[BUSTER_TIMES_SLOTS];
        const TimesCell cell = { .scenario = edit };
        good = times_test_samples(work, settings, edit, 0u, 1u, (TimesTest){ 0 }) && wfs_shell("sed -i '%s' '%s/raw/%s.raw'", edits[i], work, times_cell_name(cell)) == 0 && times_read_cell(work, settings, cell, samples) == (i == 0u);
        if (!good)
        {
            fprintf(stderr, "wf_bench --self-test: --build-times FAIL, samples after `%s`\n", edits[i]);
        }
    }
    // The receipt's own line has to be whole too.
    TimesSample samples[BUSTER_TIMES_SLOTS];
    const TimesCell cell = { .scenario = edit };
    good = good && times_test_samples(work, settings, edit, 0u, 1u, (TimesTest){ 0 }) && wfs_shell("truncate -s -1 '%s/raw/%s.raw'", work, times_cell_name(cell)) == 0 && !times_read_cell(work, settings, cell, samples);
    return wfs_shell("rm -f '%s'/raw/*.raw", work) == 0 && good;
}

static int wfb_self_test_times(void)
{
    char* work = wfb_corpora_ask("mktemp -d");
    const TimesSettings settings = { .only = "develop,import", .base = "b", .head = "h", .identity = "0123456789abcdef", .tools = "fedcba9876543210" };
    const uint32_t clean = 1u;
    const uint32_t edit = 5u;
    bool ok = work[0] != '\0' && wfs_shell("mkdir -p '%s/raw'", work) == 0 && strcmp(times_cell_name(times_next(work, &settings)), "develop-0-0") == 0;
    const TimesSettings alone = { .only = "import", .base = "b", .head = "h", .identity = settings.identity, .tools = settings.tools };
    ok = ok && times_test_verdict(work, &alone, edit, (TimesTest){ .head = 0.5, .scatter = 0.3 }, 5u, TIMES_PASSES);
    ok = ok && times_test_verdict(work, &alone, edit, (TimesTest){ .head = 1.5, .scatter = 0.3 }, 5u, TIMES_SLOWER);
    ok = ok && times_test_verdict(work, &alone, edit, (TimesTest){ .head = -3.0, .scatter = 2.0 }, 5u, TIMES_PASSES);
    ok = ok && times_test_verdict(work, &alone, edit, (TimesTest){ .scatter = 1.5 }, 10u, TIMES_PASSES);
    ok = ok && times_test_verdict(work, &alone, edit, (TimesTest){ .head = 1.5, .scatter = 0.8 }, 10u, TIMES_SLOWER);
    ok = ok && times_test_verdict(work, &alone, edit, (TimesTest){ .head = 1.0, .scatter = 1.0 }, 15u, TIMES_UNDECIDED);
    ok = ok && times_test_verdict(work, &alone, edit, (TimesTest){ .head = 1.5, .scatter = 0.3, .cpu = true }, 5u, TIMES_SLOWER);
    ok = ok && times_test_verdict(work, &alone, edit, (TimesTest){ .head = 1.5, .scatter = 0.3, .wall = true }, 5u, TIMES_SLOWER);
    // A clean build's wall time that scatters stays open after all the rounds, and not before. An edit's doesn't, nor does a clean build's
    // CPU time, and what is slower fails.
    const TimesSettings whole = { .only = "develop", .base = "b", .head = "h", .identity = settings.identity, .tools = settings.tools };
    ok = ok && times_test_verdict(work, &whole, clean, (TimesTest){ .scatter = 3.0, .steady = true }, 15u, TIMES_PASSES) && times_open(work, &whole, clean, 15u) && !times_open(work, &whole, clean, 10u);
    ok = ok && times_test_verdict(work, &alone, edit, (TimesTest){ .scatter = 3.0, .steady = true }, 15u, TIMES_UNDECIDED) && !times_open(work, &alone, edit, 15u);
    ok = ok && times_test_verdict(work, &whole, clean, (TimesTest){ .head = 1.0, .scatter = 1.0 }, 15u, TIMES_UNDECIDED);
    ok = ok && times_test_verdict(work, &whole, clean, (TimesTest){ .head = 5.0, .scatter = 3.0, .wall = true, .steady = true }, 5u, TIMES_SLOWER);
    // Also when only the last rounds show it.
    ok = ok && times_test_verdict(work, &whole, clean, (TimesTest){ .head = 2.4, .scatter = 3.0, .wall = true, .steady = true }, 15u, TIMES_SLOWER);
    ok = ok && times_test_verdict(work, &whole, clean, (TimesTest){ .head = 1.5, .scatter = 0.3, .cpu = true }, 5u, TIMES_SLOWER);
    // The place in a round is neither side's.
    ok = ok && times_test_verdict(work, &alone, edit, (TimesTest){ .place = 2.0 }, 10u, TIMES_PASSES);
    // Both kinds of builds, a clean one in two cells a round.
    ok = ok && times_test_samples(work, &settings, clean, 0u, 5u, (TimesTest){ .scatter = 0.3 }) && times_test_samples(work, &settings, edit, 0u, 5u, (TimesTest){ .scatter = 0.3 }) &&
         !times_next(work, &settings).left && times_judge(work, &settings, clean, 5u) == TIMES_PASSES;
    // Samples without a build, or of another comparison, are timed again.
    const TimesSettings other = { .only = settings.only, .identity = "another", .tools = settings.tools };
    const TimesSettings changed = { .only = settings.only, .identity = settings.identity, .tools = "another" };
    ok = ok && wfs_shell("sed -i '/slot=2/d' '%s/raw/import-1-0.raw'", work) == 0 && times_result(work, &settings, edit, false, 5u).rounds == 1u && strcmp(times_cell_name(times_next(work, &settings)), "import-1-0") == 0;
    ok = ok && times_test_samples(work, &settings, edit, 1u, 1u, (TimesTest){ .scatter = 0.3 }) && !times_next(work, &settings).left &&
         wfs_shell("sed -i 's/slot=0 head=1/slot=0 head=0/' '%s/raw/import-1-0.raw'", work) == 0 && strcmp(times_cell_name(times_next(work, &settings)), "import-1-0") == 0;
    ok = ok && strcmp(times_cell_name(times_next(work, &other)), "develop-0-0") == 0 && strcmp(times_cell_name(times_next(work, &changed)), "develop-0-0") == 0;
    ok = ok && times_test_strict(work, &settings, edit);
    const bool trees = wfs_shell("mkdir '%s/trees'", work) == 0 && times_test_trees(wfb_corpora_ask(wfb_text("cd '%s/trees' && pwd -P", work)));
    if (!trees)
    {
        fputs("wf_bench --self-test: --build-times FAIL, a side's tree after an edit that was cut short or a change\n", stderr);
    }
    ok = ok && trees;
    // The toolchain has a name, another ninja changes it, and without one there is none.
    const char* path = wfb_text("%s", getenv("PATH") != NULL ? getenv("PATH") : "/usr/bin:/bin");
    const char* tools = times_toolchain();
    const bool named = strlen(tools) == 16u;
    if (ok && named)
    {
        ok = wfs_shell("mkdir '%s/bin' && printf '#!/bin/sh\\n' > '%s/bin/ninja' && chmod +x '%s/bin/ninja'", work, work, work) == 0 && setenv("PATH", wfb_text("%s/bin:%s", work, path), 1) == 0;
        ok = ok && strlen(times_toolchain()) == 16u && strcmp(tools, times_toolchain()) != 0;
        ok = ok && setenv("PATH", path, 1) == 0;
        ok = ok && wfs_shell("mkdir '%s/some' && for t in sh bash mktemp readlink ldd sed sort xargs sha256sum cut rm clang ld.lld cmake; do ln -s \"$(command -v $t)\" '%s/some/' || exit 1; done", work, work) == 0;
        ok = ok && setenv("PATH", wfb_text("%s/some", work), 1) == 0 && times_toolchain()[0] == '\0' && setenv("PATH", path, 1) == 0;
    }
    // Each edit finds its place, changes it and takes it back. A tree where one is missing or there twice is refused.
    ok = ok && wfs_shell("rm -rf '%s/src'", work) == 0;
    for (uint32_t scenario = 0u; ok && scenario < BUSTER_TIMES_SCENARIOS; scenario += 1u)
    {
        const TimesScenario* s = &times_scenarios[scenario];
        if (s->old_text != NULL)
        {
            const char* path = wfb_text("%s/%s", work, s->files[0]);
            ok = wfs_shell("mkdir -p \"$(dirname '%s')\"", path) == 0;
            FILE* file = ok ? linker_create(path) : NULL;
            if (file != NULL)
            {
                fprintf(file, "before\n%safter\n", s->old_text);
                linker_close(file, path);
            }
            ok = ok && wfs_shell("cp '%s' '%s.old'", path, path) == 0 && times_edit(work, s, true) && wfs_shell("cmp -s '%s' '%s.old'", path, path) != 0;
            ok = ok && times_edit(work, s, false) && wfs_shell("cmp '%s' '%s.old'", path, path) == 0;
        }
    }
    ok = ok && times_edits(work);
    const int hidden = wfb_silence_stderr();
    for (uint32_t scenario = 0u; ok && scenario < BUSTER_TIMES_SCENARIOS; scenario += 1u)
    {
        const TimesScenario* const s = &times_scenarios[scenario];
        const char* const path = s->old_text != NULL ? wfb_text("%s/%s", work, s->files[0]) : NULL;
        ok = path == NULL || (wfs_shell("cat '%s.old' '%s.old' > '%s'", path, path, path) == 0 && !times_edits(work) && wfs_shell("echo else > '%s'", path) == 0 && !times_edits(work) &&
                              wfs_shell("cp '%s.old' '%s'", path, path) == 0 && times_edits(work));
    }
    // The precompiled headers: none yet, both from before the edit, and then newer ones that say nothing of the two: another header's, one with the right name in another
    // configuration and in no tree of the build, and one of the two alone. Then both, then the edit undone behind them, and a tree or an edit that has none.
    const TimesScenario* const system_headers = &times_scenarios[3];
    ok = ok && strcmp(system_headers->name, "system") == 0 && strcmp(system_headers->config, "Develop") == 0 && !times_headers_made(work, system_headers) &&
         wfs_shell("cd '%s' && mkdir -p build/cmake/a/Develop build/cmake/a/Release build/other/Develop && touch -d '1 hour ago' build/cmake/a/Develop/system-code.pch build/cmake/a/Develop/system-test.pch", work) == 0 &&
         !times_headers_made(work, system_headers) &&
         wfs_shell("cd '%s' && touch -d '1 hour' build/cmake/a/Develop/other.pch build/cmake/a/Develop/system.pch build/cmake/a/Release/system-code.pch build/cmake/a/Release/system-test.pch build/other/Develop/system-test.pch", work) == 0 &&
         !times_headers_made(work, system_headers) && wfs_shell("touch -d '1 hour' '%s/build/cmake/a/Develop/system-code.pch'", work) == 0 && !times_headers_made(work, system_headers) &&
         wfs_shell("touch -d '1 hour' '%s/build/cmake/a/Develop/system-test.pch'", work) == 0 && times_headers_made(work, system_headers) &&
         wfs_shell("touch -d '2 hours' '%s/" BUSTER_TIMES_SYSTEM "'", work) == 0 && !times_headers_made(work, system_headers);
    ok = ok && wfs_shell("rm -r '%s/build'", work) == 0 && times_headers_made(work, &times_scenarios[2]) && times_headers_made(work, &times_scenarios[0]) && wfs_shell("rm '%s/" BUSTER_TIMES_SYSTEM "'", work) == 0 &&
         times_headers_made(work, system_headers);
    wfb_restore_stderr(hidden);
    (void)wfs_shell("rm -rf '%s'", work);
    printf("wf_bench --self-test: --build-times %s (heads that pass, are slower or stay undecided, after five rounds, ten or fifteen; a clean build's wall time that stays open; a place that is faster; the order of work; samples without a "
           "build, by the wrong side, with another receipt or with a line or number that isn't the harness's; a selection that names nothing or something twice; an edit that is killed while it writes, a tree that was changed, and a hold that was cut short, of which nothing goes on while processes of others do; another toolchain%s; each edit put in and taken back)\n",
           ok ? "PASS" : "FAIL", named ? "" : ": NOT CHECKED, a tool is missing here");
    return ok ? 0 : 1;
}

static int times_main(const char* self, int count, char** arguments)
{
    int result = 2;
    const char* step = count > 0 ? arguments[0] : "";
    if (strcmp(step, "build") == 0 && (count == 2 || count == 3))
    {
        result = times_prepare(arguments[1], count == 3 ? arguments[2] : "HEAD");
    }
    else if (strcmp(step, "send") == 0 && count == 5)
    {
        result = times_send(arguments[1], arguments[2], arguments[3], arguments[4]);
    }
    else if (strcmp(step, "report") == 0 && count == 2)
    {
        result = times_report(arguments[1]);
    }
    else if (strcmp(step, "edits") == 0 && count <= 2)
    {
        result = times_edits(count == 2 ? arguments[1] : ".") ? 0 : 1;
        printf("build times: %s\n", result == 0 ? "each edit has its place" : "an edit has no place, so no build could be timed");
    }
    else if (strcmp(step, "run") == 0 && count == 2)
    {
        result = times_run(arguments[1], self);
    }
    else if (strcmp(step, "hold") == 0 && count == 2)
    {
        result = times_hold(arguments[1]);
    }
    else
    {
        fputs("usage: wf_bench --build-times build DIR [REV] | send DIR OWNER TITLE LINK | report DIR | edits [ROOT]\n", stderr);
    }
    return result;
}
