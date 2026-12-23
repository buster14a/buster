// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --sweep, part of wf_bench.c: a change to the wavefront compiler against its merge base on the 9700X, at the eight
// code placements, for the 1% gate. From the repository, with the inputs `fetch-pinned wavefront INPUTS` lays out:
//
//   wf_bench --sweep build DIR INPUTS [REV]      builds REV (HEAD) and its merge base with origin/main at the eight pads
//   wf_bench --sweep send DIR OWNER TITLE LINK   copies DIR to the 9700X, checks it and starts the timing there
//   wf_bench --sweep report DIR                  fetches the samples and prints the table: 0 within 1%, 1 over it, 3 unfinished
//
// `send` starts `--sweep run DIR` there, detached. It takes the lock for one `--sweep hold DIR` after another, with a pause
// between them. A hold times whole pads until the next might pass 100 s, so that none is held for much over a minute and a
// hold that is cut short costs one pad. A pad runs `--corpora` in the order main, head, head, main with two fresh copies an arm, four
// a build: an arm's place in the round alone moved c-testsuite by 0.7% (#6214). A corpus over 1% at a pad is then timed
// again there with twice the copies, and that ratio decides.
//
// BUSTER_SWEEP_CORPORA names the corpora (sqlite3,shell; wf_bench_corpora.c has the others), BUSTER_SWEEP_DRIVER the driver
// (buster-wf-cc, or buster-wf-opt, at -O2) and BUSTER_SWEEP_BASE another base. BUSTER_SWEEP_HOST, BUSTER_SWEEP_LOCK and
// BUSTER_SWEEP_PAUSE stand for the 9700X, its lock script and the pause in a trial elsewhere.
// Layout: wfs_shell, wfs_plain, wfs_read (a corpus's ratio from its samples), wfs_next (what is left to time), then the steps.

#define BUSTER_WFS_PADS 8u
#define BUSTER_WFS_ARMS 4u
#define BUSTER_WFS_CORPORA 8u
#define BUSTER_WFS_LIMIT 1.01
#define BUSTER_WFS_HOLD_NS UINT64_C(100000000000)

static const char* const wfs_pads[BUSTER_WFS_PADS] = { "0", "528", "1056", "1584", "2112", "2640", "3168", "3696" };
static const char* const wfs_labels[BUSTER_WFS_ARMS] = { "main", "head", "head-again", "main-again" };

typedef struct WfsRatio WfsRatio;
struct WfsRatio
{
    double ratio;   // the head's copies' mean over the main's
    double control; // main-again's over main's
    double spread;  // the main copies' slowest over their fastest, less one
    bool read;
};

// What is left to time: a pad, or with `corpus` that corpus again.
typedef struct WfsCell WfsCell;
struct WfsCell
{
    const char* pad;
    const char* corpus;
    bool left;
};

__attribute__((format(printf, 1, 2))) static int wfs_shell(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    if (vasprintf(&command, format, arguments) < 0)
    {
        wfb_corpora_die("out of memory");
    }
    va_end(arguments);
    fflush(NULL);
    const int status = system(command);
    free(command);
    return status != -1 && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

// A text that goes into a shell command as it is: a path, a revision or a name.
static const char* wfs_plain(const char* text)
{
    if (text[0] == '\0' || text[0] == '-' || strspn(text, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._/,~^@-") != strlen(text))
    {
        wfb_corpora_die("not a plain name: '%s'", text);
    }
    return text;
}

static void wfs_expect(int status, const char* what)
{
    if (status != 0)
    {
        wfb_corpora_die("%s failed (exit %d)", what, status);
    }
}

static WfsRatio wfs_read(FILE* file)
{
    static uint64_t samples[BUSTER_WFS_ARMS][BUSTER_WFB_MAX_COPIES][BUSTER_WFB_MAX_STATE_SAMPLES];
    int counts[BUSTER_WFS_ARMS][BUSTER_WFB_MAX_COPIES] = { 0 };
    int copies = 0;
    char line[512];
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        char label[64];
        char state[16];
        unsigned long long wall_ns = 0u;
        int copy = -1;
        const int matched = sscanf(line, "sample round=%*u slot=%*u label=%63s prev=%*s state=%15s wall_ns=%llu faults=%*d rss_kb=%*d copy=%d", label, state, &wall_ns, &copy);
        for (uint32_t arm = 0u; matched == 4 && strcmp(state, "self") == 0 && copy >= 0 && copy < BUSTER_WFB_MAX_COPIES && arm < BUSTER_WFS_ARMS; arm += 1u)
        {
            if (strcmp(label, wfs_labels[arm]) == 0 && counts[arm][copy] < BUSTER_WFB_MAX_STATE_SAMPLES)
            {
                samples[arm][copy][counts[arm][copy]] = wall_ns;
                counts[arm][copy] += 1;
                copies = copy + 1 > copies ? copy + 1 : copies;
            }
        }
    }
    double sums[BUSTER_WFS_ARMS] = { 0 };
    double slowest = 0.0;
    double fastest = 0.0;
    bool complete = copies != 0;
    for (uint32_t arm = 0u; arm < BUSTER_WFS_ARMS; arm += 1u)
    {
        for (int copy = 0; complete && copy < copies; copy += 1)
        {
            complete = counts[arm][copy] != 0;
            if (complete)
            {
                const double median = wfb_median_u64(samples[arm][copy], counts[arm][copy]);
                const bool main_arm = arm == 0u || arm == 3u;
                sums[arm] += median;
                slowest = main_arm && median > slowest ? median : slowest;
                fastest = main_arm && (fastest == 0.0 || median < fastest) ? median : fastest;
            }
        }
    }
    return (WfsRatio){
        .ratio = complete ? (sums[1] + sums[2]) / (sums[0] + sums[3]) : 0.0,
        .control = complete ? sums[3] / sums[0] : 0.0,
        .spread = complete ? slowest / fastest - 1.0 : 0.0,
        .read = complete,
    };
}

static WfsRatio wfs_read_path(const char* path)
{
    FILE* file = fopen(path, "r");
    const WfsRatio ratio = wfs_read(file);
    if (file != NULL)
    {
        fclose(file);
    }
    return ratio;
}

static bool wfs_exists(const char* path)
{
    struct stat status;
    return stat(path, &status) == 0;
}

// The settings that `build` writes: a line each for the corpora, the driver's flag (or "-"), the two revisions.
typedef struct WfsSettings WfsSettings;
struct WfsSettings
{
    char* corpora[BUSTER_WFS_CORPORA];
    uint32_t corpus_count;
    char* only;
    char* flag;
    char* base;
    char* head;
};

static WfsSettings wfs_settings(const char* directory)
{
    FILE* file = fopen(wfb_text("%s/settings", directory), "r");
    char only[512] = "";
    char flag[64] = "";
    char base[64] = "";
    char head[64] = "";
    if (file == NULL || fscanf(file, "%511s %63s %63s %63s", only, flag, base, head) != 4)
    {
        wfb_corpora_die("%s has no settings: run --sweep build first", directory);
    }
    fclose(file);
    WfsSettings settings = { .only = wfb_text("%s", only), .flag = wfb_text("%s", strcmp(flag, "-") == 0 ? "" : flag), .base = wfb_text("%s", base), .head = wfb_text("%s", head) };
    char* rest = NULL;
    for (char* corpus = strtok_r(only, ",", &rest); corpus != NULL && settings.corpus_count < BUSTER_WFS_CORPORA; corpus = strtok_r(NULL, ",", &rest))
    {
        settings.corpora[settings.corpus_count] = wfb_text("%s", corpus);
        settings.corpus_count += 1u;
    }
    return settings;
}

// The next pad without samples; then the next corpus over the limit at a pad where it wasn't timed again.
static WfsCell wfs_next(const char* directory, const WfsSettings* settings)
{
    WfsCell cell = { 0 };
    for (uint32_t pad = 0u; !cell.left && pad < BUSTER_WFS_PADS; pad += 1u)
    {
        cell = (WfsCell){ .pad = wfs_pads[pad], .left = !wfs_exists(wfb_text("%s/raw/p%s", directory, wfs_pads[pad])) };
    }
    for (uint32_t pad = 0u; !cell.left && pad < BUSTER_WFS_PADS; pad += 1u)
    {
        for (uint32_t corpus = 0u; !cell.left && corpus < settings->corpus_count; corpus += 1u)
        {
            const char* name = settings->corpora[corpus];
            const WfsRatio first = wfs_read_path(wfb_text("%s/raw/p%s/%s.raw", directory, wfs_pads[pad], name));
            const bool over = first.read && first.ratio > BUSTER_WFS_LIMIT;
            cell = (WfsCell){ .pad = wfs_pads[pad], .corpus = name, .left = over && !wfs_exists(wfb_text("%s/raw/p%s-%s-again", directory, wfs_pads[pad], name)) };
        }
    }
    return cell;
}

// Ends the build on a name that --corpora doesn't know, before anything is built or timed.
static const char* wfs_corpora(const char* names)
{
    static const char* const known[] = { "sqlite3", "shell", "lua33", "musl1336", "ctest220", "raddbg", "radbin", "lnk" };
    char* list = wfb_text("%s", names);
    char* rest = NULL;
    uint32_t count = 0u;
    for (char* name = strtok_r(list, ",", &rest); name != NULL; name = strtok_r(NULL, ",", &rest))
    {
        bool found = false;
        for (size_t i = 0u; i < sizeof(known) / sizeof(known[0]); i += 1u)
        {
            found = found || strcmp(name, known[i]) == 0;
        }
        if (!found)
        {
            wfb_corpora_die("no corpus '%s'", name);
        }
        count += 1u;
    }
    if (count == 0u || count > BUSTER_WFS_CORPORA)
    {
        wfb_corpora_die("name 1 to %u corpora, not %u", BUSTER_WFS_CORPORA, count);
    }
    return names;
}

static int wfs_build(const char* directory, const char* inputs, const char* revision)
{
    const char* corpora = wfs_corpora(wfb_corpora_setting("BUSTER_SWEEP_CORPORA", "sqlite3,shell"));
    const char* driver = wfb_corpora_setting("BUSTER_SWEEP_DRIVER", "buster-wf-cc");
    const bool optimizing = strcmp(driver, "buster-wf-opt") == 0;
    if (!optimizing && strcmp(driver, "buster-wf-cc") != 0)
    {
        wfb_corpora_die("no driver %s", driver);
    }
    char* head = wfb_corpora_ask(wfb_text("git rev-parse --verify --quiet '%s^{commit}'", wfs_plain(revision)));
    char* base = wfb_corpora_ask(wfb_text("git rev-parse --verify --quiet \"$(git merge-base '%s' '%s')^{commit}\"", wfs_plain(wfb_corpora_setting("BUSTER_SWEEP_BASE", "origin/main")), revision));
    if (head[0] == '\0' || base[0] == '\0' || strcmp(head, base) == 0)
    {
        wfb_corpora_die("no change to time: %s is '%s', its base '%s'", revision, head, base);
    }
    wfs_plain(directory);
    wfs_plain(inputs);
    wfs_expect(wfs_shell("test -d '%s/raddebugger' && mkdir -p '%s' && ln -sfn \"$(realpath '%s')\" '%s/wavefront-inputs'", inputs, directory, inputs, directory), "finding the inputs");
    static const char* const arms[2] = { "base", "head" };
    for (uint32_t arm = 0u; arm < 2u; arm += 1u)
    {
        printf("sweep: %s is %s\n", arms[arm], wfb_corpora_ask(wfb_text("git log -1 --format='%%h %%s' %s", arm == 0u ? base : head)));
        // Each arm has its own flags: drivers.flags' and its build.sh's for the Zen 5 host. build.sh leaves CI's clang staged.
        wfs_expect(wfs_shell("rm -rf '%s/src-%s' && mkdir -p '%s/src-%s' && git archive %s | tar -x -C '%s/src-%s' && cd '%s/src-%s' && "
                             "BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags | tr '\\0' ' ' > ../%s.host && test -s ../%s.host && "
                             "BUSTER_SOURCE_ROOT=$PWD \"${XDG_CACHE_HOME:-$HOME/.cache}/buster/ci-tools/session-toolchain\" stage > ../%s.path",
                             directory, arms[arm], directory, arms[arm], arm == 0u ? base : head, directory, arms[arm], directory, arms[arm], arms[arm], arms[arm], arms[arm]),
                   "preparing an arm");
    }
    const long processors = sysconf(_SC_NPROCESSORS_ONLN);
    const uint32_t jobs = processors > 0 ? (uint32_t)processors : 1u;
    bool built = true;
    uint32_t running = 0u;
    for (uint32_t job = 0u; job < 2u * BUSTER_WFS_PADS || running != 0u;)
    {
        if (built && job < 2u * BUSTER_WFS_PADS && running < jobs)
        {
            const char* arm = arms[job % 2u];
            const char* pad = wfs_pads[job / 2u];
            // buster-wf-opt keeps its own flags (#5819). Either driver has the name that --corpora looks for.
            char* command = wfb_text("cd '%s/src-%s' && PATH=\"$(cat ../%s.path):$PATH\" && o=../%s/p%s && mkdir -p $o && "
                                     "clang $(cat ../%s.host) %s -DBUSTER_WF_HOT_PAD_BYTES=%s -Isrc -c tools/wavefront/%s -o $o/driver.o && "
                                     "clang -DWF_PAD_BYTES=%s -c tools/wavefront/wf_pad.c -o $o/pad.o && "
                                     "clang $o/pad.o $o/driver.o -o $o/buster-wf-cc $(sed -n 's/^buster-wf-cc link //p' tools/wavefront/drivers.flags) && rm $o/driver.o $o/pad.o",
                                     directory, arm, arm, arm, pad, arm,
                                     optimizing ? "-O3 -fno-strict-aliasing -Wall -Wextra -Werror -mllvm -enable-ipra -fno-pie"
                                                : "$(sed -n 's/^buster-wf-cc compile //p' tools/wavefront/drivers.flags)",
                                     pad, optimizing ? "wf_opt_cc.c" : "wf_cc.c", pad);
            char* const arguments[] = { "sh", "-c", command, NULL };
            pid_t child = -1;
            built = posix_spawn(&child, "/bin/sh", NULL, NULL, arguments, environ) == 0;
            running += built ? 1u : 0u;
            job += 1u;
        }
        else if (running != 0u)
        {
            int status = -1;
            built = wait(&status) > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && built;
            running -= 1u;
        }
        else
        {
            job = 2u * BUSTER_WFS_PADS;
        }
    }
    wfs_expect(built ? 0 : 1, "building the drivers");
    const char* paths[2u * BUSTER_WFS_PADS + 1u];
    for (uint32_t pad = 0u; pad < BUSTER_WFS_PADS; pad += 1u)
    {
        paths[pad] = wfb_text("%s/base/p%s/buster-wf-cc", directory, wfs_pads[pad]);
        paths[BUSTER_WFS_PADS + 1u + pad] = wfb_text("%s/head/p%s/buster-wf-cc", directory, wfs_pads[pad]);
    }
    paths[BUSTER_WFS_PADS] = ":::";
    // Two pads at one placement end it. A function that the change moved is only named: there the arms differ in layout too.
    wfs_expect(wfb_check_placements_cmd(paths, BUSTER_WFS_PADS), "the base's placements");
    wfs_expect(wfb_check_placements_cmd(paths + BUSTER_WFS_PADS + 1u, BUSTER_WFS_PADS), "the head's placements");
    if (wfb_check_placements_cmd(paths, 2u * BUSTER_WFS_PADS + 1u) != 0)
    {
        printf("sweep: the change moved the functions above, so the arms differ in layout at those pads; read the whole sweep, not one pad\n");
    }
    FILE* file = fopen(wfb_text("%s/settings", directory), "w");
    const bool written = file != NULL && fprintf(file, "%s %s %s %s\n", corpora, optimizing ? "-O2" : "-", base, head) > 0;
    wfs_expect(file != NULL && fclose(file) == 0 && written ? 0 : 1, "writing the settings");
    wfs_expect(wfs_shell("cp /proc/%ld/exe '%s/wf_bench'", (long)getpid(), directory), "copying wf_bench");
    printf("sweep: built 16 drivers in %s; next: wf_bench --sweep send %s OWNER TITLE LINK\n", directory, directory);
    return 0;
}

// The sweep's directory on the 9700X, below its owner's home.
static const char* wfs_remote(const char* directory, const WfsSettings* settings)
{
    char owner[128] = "";
    FILE* file = fopen(wfb_text("%s/owner", directory), "r");
    if (file == NULL || fscanf(file, "%127s", owner) != 1)
    {
        wfb_corpora_die("%s wasn't sent", directory);
    }
    fclose(file);
    return wfb_text("buster-fast-bench/%s-sweep-%.9s", wfs_plain(owner), settings->head);
}

static int wfs_send(const char* directory, const char* owner, const char* title, const char* link)
{
    const WfsSettings settings = wfs_settings(wfs_plain(directory));
    FILE* file = fopen(wfb_text("%s/owner", directory), "w");
    const bool written = file != NULL && fprintf(file, "%s\n%.*s\n%.*s\n", wfs_plain(owner), (int)strcspn(title, "\n"), title, (int)strcspn(link, "\n"), link) > 0;
    wfs_expect(file != NULL && fclose(file) == 0 && written ? 0 : 1, "writing the owner");
    const bool rad = strstr(settings.only, "rad") != NULL || strstr(settings.only, "lnk") != NULL;
    wfs_expect(wfs_shell("cd '%s' && tar -chzf sweep.tgz --exclude=.git %s wf_bench settings owner base head wavefront-inputs", directory, rad ? "" : "--exclude='raddebugger/*'"), "packing");
    const char* sum = wfb_corpora_ask(wfb_text("sha256sum < '%s/sweep.tgz' | cut -c1-64", directory));
    const char* remote = wfs_remote(directory, &settings);
    int status = 1;
    // An upload through ssh has arrived empty, so its hash is checked there before anything runs.
    for (int attempt = 0; attempt < 3 && status != 0 && status != 9; attempt += 1)
    {
        status = wfs_shell("tailscale ssh %s \"mkdir -p %s && cd %s && if [ -e run.log ]; then echo 'sweep: %s was sent before' >&2; exit 9; fi && cat > sweep.tgz && "
                           "echo '%s  sweep.tgz' | sha256sum -c --quiet && tar -xzf sweep.tgz && rm sweep.tgz && "
                           "{ setsid nohup ./wf_bench --sweep run . > run.log 2>&1 < /dev/null & } && echo 'sweep: started in %s'\" < '%s/sweep.tgz'",
                           wfs_plain(wfb_corpora_setting("BUSTER_SWEEP_HOST", "david@benchpress")), remote, remote, remote, sum, remote, directory);
    }
    wfs_expect(status, "sending");
    return 0;
}

// Times `cell` into raw/, whose entry appears once it is complete.
static int wfs_time(const char* directory, const WfsSettings* settings, const WfsCell* cell, const char* self)
{
    const char* here = wfb_corpora_ask(wfb_text("cd '%s' && pwd -P", directory));
    const char* name = cell->corpus == NULL ? wfb_text("p%s", cell->pad) : wfb_text("p%s-%s-again", cell->pad, cell->corpus);
    const char* part = wfb_text("%s/raw/%s.part", here, name);
    const bool wide = settings->corpus_count > 2u && cell->corpus == NULL;
    setenv("BUSTER_CAMPAIGN_DIRECTORY", here, 1);
    setenv("BENCH_BASE_BINARY", wfb_text("%s/base/p%s/x", here, cell->pad), 1);
    setenv("BENCH_HEAD_BINARY", wfb_text("%s/head/p%s/x", here, cell->pad), 1);
    setenv("BENCH_WAVEFRONT_MODE", "balanced", 1);
    setenv("BENCH_WAVEFRONT_COPIES", cell->corpus == NULL ? "2" : "4", 1);
    setenv("BENCH_WAVEFRONT_REPS", wide ? "11" : "25", 1);
    setenv("BENCH_WAVEFRONT_ONLY", cell->corpus == NULL ? settings->only : cell->corpus, 1);
    setenv("BENCH_WAVEFRONT_FLAGS", settings->flag, 1);
    setenv("BENCH_WAVEFRONT_RAW", part, 1);
    printf("sweep: %s\n", name);
    int status = wfs_shell("rm -rf '%s' && mkdir -p '%s'", part, part);
    if (status == 0)
    {
        status = wfs_shell("'%s' --corpora", self);
    }
    return status == 0 && rename(part, wfb_text("%s/raw/%s", here, name)) != 0 ? 1 : status;
}

static int wfs_hold(const char* directory, const char* self)
{
    const WfsSettings settings = wfs_settings(wfs_plain(directory));
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    CPU_SET(2, &cpus);
    (void)sched_setaffinity(0, sizeof(cpus), &cpus);
    const uint64_t start = wfb_now_ns();
    uint64_t longest = 0u;
    int status = 0;
    WfsCell cell = wfs_next(directory, &settings);
    while (status == 0 && cell.left && wfb_now_ns() - start + longest < BUSTER_WFS_HOLD_NS)
    {
        const uint64_t before = wfb_now_ns();
        status = wfs_time(directory, &settings, &cell, self);
        const uint64_t took = wfb_now_ns() - before;
        longest = took > longest ? took : longest;
        cell = wfs_next(directory, &settings);
    }
    return status;
}

static int wfs_run(const char* directory, const char* self)
{
    const WfsSettings settings = wfs_settings(wfs_plain(directory));
    char line[1024];
    FILE* file = fopen(wfb_text("%s/owner", directory), "r");
    static const char* const names[3] = { "EXCLUSIVE_OWNER", "EXCLUSIVE_TITLE", "EXCLUSIVE_LINK" };
    for (uint32_t i = 0u; i < 3u && file != NULL && fgets(line, sizeof(line), file) != NULL; i += 1u)
    {
        line[strcspn(line, "\n")] = '\0';
        setenv(names[i], line, 1);
    }
    if (file != NULL)
    {
        fclose(file);
    }
    const unsigned pause = (unsigned)atoi(wfb_corpora_setting("BUSTER_SWEEP_PAUSE", "30"));
    int failures = 0;
    while (failures < 3 && wfs_next(directory, &settings).left)
    {
        const int status = wfs_shell("\"%s\" '%s' --sweep hold '%s'", wfb_corpora_setting("BUSTER_SWEEP_LOCK", "$HOME/buster-fast-bench/exclusive.sh"), self, directory);
        failures = status == 0 ? 0 : failures + 1;
        if (wfs_next(directory, &settings).left)
        {
            // Others wait for the lock too.
            sleep(pause);
        }
    }
    printf("sweep: %s\n", failures < 3 ? "finished" : "stopped after three holds that failed");
    return failures < 3 ? 0 : 1;
}

static void wfs_print_row(const char* corpus, const WfsRatio* first, const WfsRatio* again, bool* over, double* worst)
{
    double sum = 0.0;
    double control = 0.0;
    double spread = 0.0;
    double slowest = 0.0;
    printf("| %s |", corpus);
    for (uint32_t pad = 0u; pad < BUSTER_WFS_PADS; pad += 1u)
    {
        const double ratio = again[pad].read ? again[pad].ratio : first[pad].ratio;
        printf(" %.4f", ratio);
        if (again[pad].read)
        {
            printf(" (first %.4f)", first[pad].ratio);
        }
        printf(" |");
        sum += ratio;
        control += first[pad].control;
        spread = first[pad].spread > spread ? first[pad].spread : spread;
        slowest = ratio > slowest ? ratio : slowest;
    }
    printf(" **%.4f** | %.4f | %.4f | %.2f%% |\n", sum / BUSTER_WFS_PADS, slowest, control / BUSTER_WFS_PADS, 100.0 * spread);
    *over = *over || slowest > BUSTER_WFS_LIMIT;
    *worst = slowest > *worst ? slowest : *worst;
}

static int wfs_print(const char* directory)
{
    const WfsSettings settings = wfs_settings(directory);
    const WfsCell cell = wfs_next(directory, &settings);
    int result = 3;
    if (cell.left)
    {
        printf("sweep: not finished; next is p%s%s%s\n", cell.pad, cell.corpus != NULL ? ", again for " : "", cell.corpus != NULL ? cell.corpus : "");
    }
    else
    {
        bool over = false;
        double worst = 0.0;
        printf("`%s%s%s`, head `%.9s` over its base `%.9s` on the Ryzen 7 9700X (`wf_bench --sweep`): after-itself medians in the order main, head, head, main, four fresh copies a build.\n\n",
               "buster-wf-", settings.flag[0] != '\0' ? "opt " : "cc", settings.flag, settings.head, settings.base);
        printf("| corpus | p0 | p528 | p1056 | p1584 | p2112 | p2640 | p3168 | p3696 | mean | slowest | main again | main copies' spread |\n"
               "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
        for (uint32_t corpus = 0u; corpus < settings.corpus_count; corpus += 1u)
        {
            WfsRatio first[BUSTER_WFS_PADS];
            WfsRatio again[BUSTER_WFS_PADS];
            for (uint32_t pad = 0u; pad < BUSTER_WFS_PADS; pad += 1u)
            {
                first[pad] = wfs_read_path(wfb_text("%s/raw/p%s/%s.raw", directory, wfs_pads[pad], settings.corpora[corpus]));
                again[pad] = wfs_read_path(wfb_text("%s/raw/p%s-%s-again/%s.raw", directory, wfs_pads[pad], settings.corpora[corpus], settings.corpora[corpus]));
                wfs_expect(first[pad].read ? 0 : 1, wfb_text("reading %s at p%s", settings.corpora[corpus], wfs_pads[pad]));
            }
            wfs_print_row(settings.corpora[corpus], first, again, &over, &worst);
        }
        printf("\n%s: the slowest placement reads %.4f.\n", over ? "**Over the 1% gate**" : "Within the 1% gate", worst);
        result = over ? 1 : 0;
    }
    return result;
}

static int wfs_report(const char* directory)
{
    const WfsSettings settings = wfs_settings(wfs_plain(directory));
    wfs_expect(wfs_shell("tailscale ssh %s 'cd %s && mkdir -p raw && tar -czf - raw run.log' > '%s/results.tgz' && tar -xzf '%s/results.tgz' -C '%s'",
                         wfs_plain(wfb_corpora_setting("BUSTER_SWEEP_HOST", "david@benchpress")), wfs_remote(directory, &settings), directory, directory, directory),
               "fetching the samples");
    const int result = wfs_print(directory);
    if (result == 3)
    {
        (void)wfs_shell("tail -n 3 '%s/run.log'", directory);
    }
    return result;
}

// Samples whose every run is 1 ns slower than the run before it in the round: the arm order alone, which the balanced order
// cancels and main, head doesn't; then a slower head, a copy without samples, and lines that don't count.
static int wfb_self_test_sweep(void)
{
    static const struct
    {
        double head;
        const char* missing;
        double ratio;
        bool read;
        bool over;
    } cases[] = {
        { 0.0, "", 1.0, true, false },
        { 9.0, "", 1017.0 / 1008.0, true, false },
        { 11.0, "", 1019.0 / 1008.0, true, true },
        { 0.0, "head-again", 0.0, false, false },
    };
    bool ok = true;
    for (size_t i = 0u; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        FILE* file = tmpfile();
        for (uint32_t copy = 0u; file != NULL && copy < 2u; copy += 1u)
        {
            for (uint32_t arm = 0u; arm < BUSTER_WFS_ARMS; arm += 1u)
            {
                const unsigned long long wall_ns = 1000u + 4u * copy + 4u * arm + (unsigned)(arm == 1u || arm == 2u ? cases[i].head : 0.0);
                const char* state = strcmp(wfs_labels[arm], cases[i].missing) == 0 ? "other" : "self";
                fprintf(file, "warmup round=0 slot=0 label=%s prev=- state=self wall_ns=1 faults=0 rss_kb=0 copy=%u prev_copy=-\n", wfs_labels[arm], copy);
                fprintf(file, "sample round=1 slot=0 label=%s prev=x state=other wall_ns=1 faults=0 rss_kb=0 copy=%u prev_copy=0\n", wfs_labels[arm], copy);
                fprintf(file, "sample round=1 slot=1 label=%s prev=x state=%s wall_ns=%llu faults=0 rss_kb=0 copy=%u prev_copy=0\n", wfs_labels[arm], state, wall_ns, copy);
            }
        }
        const bool rewound = file != NULL && fseek(file, 0, SEEK_SET) == 0;
        const WfsRatio got = wfs_read(rewound ? file : NULL);
        ok = rewound && got.read == cases[i].read && fabs(got.ratio - cases[i].ratio) < 0.0001 && (got.ratio > BUSTER_WFS_LIMIT) == cases[i].over;
        if (file != NULL)
        {
            fclose(file);
        }
        if (!ok)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: --sweep case %zu reads %.4f\n", i, got.ratio);
        }
    }
    printf("wf_bench --self-test: --sweep %s (the arms' order cancels, 0.9%% passes, 1.1%% doesn't, an arm without samples isn't read)\n", ok ? "4/4 PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int wfs_main(const char* self, int count, char** arguments)
{
    int result = 2;
    const char* step = count > 0 ? arguments[0] : "";
    if (strcmp(step, "build") == 0 && (count == 3 || count == 4))
    {
        result = wfs_build(arguments[1], arguments[2], count == 4 ? arguments[3] : "HEAD");
    }
    else if (strcmp(step, "send") == 0 && count == 5)
    {
        result = wfs_send(arguments[1], arguments[2], arguments[3], arguments[4]);
    }
    else if (strcmp(step, "report") == 0 && count == 2)
    {
        result = wfs_report(arguments[1]);
    }
    else if (strcmp(step, "run") == 0 && count == 2)
    {
        result = wfs_run(arguments[1], self);
    }
    else if (strcmp(step, "hold") == 0 && count == 2)
    {
        result = wfs_hold(arguments[1], self);
    }
    else
    {
        fputs("usage: wf_bench --sweep build DIR INPUTS [REV] | send DIR OWNER TITLE LINK | report DIR\n", stderr);
    }
    return result;
}
