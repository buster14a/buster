// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --sweep, part of tools/dev/bench.c: a change to the wavefront compiler against its merge base on the 9700X, at
// the eight code placements, for the 1% gate. From the repository, with the inputs `fetch-pinned wavefront INPUTS` lays
// out:
//
//   wf_bench --sweep build DIR INPUTS [REV]      builds REV (HEAD) and its merge base with origin/main at the eight pads
//   wf_bench --sweep send DIR OWNER TITLE LINK   copies DIR to the 9700X, checks it and starts the timing there
//   wf_bench --sweep report DIR                  fetches the samples and prints the table: 0 within 1%, 1 over it, 3 unfinished
//   --clocks before send or run also logs controller and holder times. Only the sample receipts count in a report.
//
// It times one cell after another, a corpus at a pad: `--corpora` in the order main, head, head, main with two fresh copies
// an arm, four a build, because an arm's place in the round alone moved c-testsuite by 0.7% (#6214). A corpus over 1% at a
// pad is then timed again there with twice the copies, and that ratio decides. A clear first pass can end early when
// no remaining sample can bring its 25-round ratio close to the limit (wfs_clear).
//
// `send` starts `--sweep run DIR` there, detached. It takes the lock for one `--sweep hold DIR` after another, each at its turn
// in the line that wf_bench's comparisons share (bench_line.c). A hold budgets 100 s, allowing a full run of the next corpus (wfs_budget_ns). A cut costs one cell.
// Its last line in run.log says what its time went on.
//
// DIR/manifest has the settings and the hashes of wf_bench, the drivers and the inputs. Its own hash is the sweep's
// identity: it names the directory on the 9700X, every hold checks the files there against the manifest, and a cell's
// samples end in a receipt with it. A cell counts only with its receipt and with every run of every round once, in the order
// that wf_bench makes them. Otherwise it is timed again there, and `report` calls the sweep unfinished.
//
// BUSTER_SWEEP_CORPORA names the corpora (sqlite3,shell; tools/dev/bench_corpora.c has the others), BUSTER_SWEEP_DRIVER the
// driver
// (buster-cc, buster-opt, at -O2, or buster-cxx, whose one corpus is a unit with libstdc++'s headers) and BUSTER_SWEEP_BASE another base. BUSTER_SWEEP_HOST, BUSTER_SWEEP_LOCK and
// BUSTER_SWEEP_PAUSE stand for the 9700X, its lock script and the pause after a failed hold in a trial elsewhere.
// Layout: wfs_shell and wfs_plain; what the linker's comparison shares (wfs_change to wfs_turn: the revisions, the owner,
// the way there and back, the lock); wfs_settings (the manifest), wfs_read (a cell's ratio from its samples), wfs_next (what is
// left to time); the parts of a build (wfs_tree to wfs_places), which --linker and --check-builds share; the steps and the
// self-test.

#include "driver_flags.h"

#define BUSTER_WFS_PADS 8u
#define BUSTER_WFS_ARMS 4u
#define BUSTER_WFS_CORPORA 8u
#define BUSTER_WFS_LIMIT 1.01
#define BUSTER_WFS_MARGIN 0.0025
#define BUSTER_WFS_MAX_SHIFT 0.005
#define BUSTER_WFS_COPIES 2
#define BUSTER_WFS_COPIES_AGAIN 4
#define BUSTER_WFS_ROUNDS 25
#define BUSTER_WFS_MEDIAN (BUSTER_WFS_ROUNDS / 2 + 1)
#define BUSTER_WFS_HOLD_NS UINT64_C(100000000000)

static const char* const wfs_pads[BUSTER_WFS_PADS] = { "0", "528", "1056", "1584", "2112", "2640", "3168", "3696" };
static const char* const wfs_labels[BUSTER_WFS_ARMS] = { "main", "head", "head-again", "main-again" };

typedef struct WfsRatio WfsRatio;
struct WfsRatio
{
    double ratio;   // the head's copies' mean over the main's
    double control; // main-again's over main's
    double spread;  // the main copies' slowest over their fastest, less one
    double round_ns; // mean time for a complete round, including the runs after another copy
    int rounds;
    bool read;
};

typedef struct WfsSamples WfsSamples;
struct WfsSamples
{
    uint64_t self[BUSTER_WFS_ARMS][BUSTER_WFS_COPIES_AGAIN][BUSTER_WFS_ROUNDS];
};

static bool wfs_checkpoint(int rounds)
{
    return rounds >= BUSTER_WFS_MEDIAN && rounds < BUSTER_WFS_ROUNDS && rounds % 2 == 1;
}

// Each copy's final median is the 13th smallest AND the 13th largest of 25. Whatever times come next, it
// lies between the 13th largest and the 13th smallest so far. Bound the ratio of sums in both directions.
// Stay a quarter point clear of 1%. Even well below that, keep sampling if the estimate can move by over half a point.
static bool wfs_clear(const WfsSamples* samples, int rounds)
{
    double low[2] = { 0 };
    double now[2] = { 0 };
    double high[2] = { 0 };
    for (uint32_t arm = 0u; arm < BUSTER_WFS_ARMS; arm += 1u)
    {
        const int head = arm == 1u || arm == 2u;
        for (int copy = 0; copy < BUSTER_WFS_COPIES; copy += 1)
        {
            uint64_t times[BUSTER_WFS_ROUNDS];
            memcpy(times, samples->self[arm][copy], (size_t)rounds * sizeof(*times));
            qsort(times, (size_t)rounds, sizeof(*times), wfb_cmp_u64);
            low[head] += (double)times[rounds - BUSTER_WFS_MEDIAN];
            now[head] += (double)times[rounds / 2];
            high[head] += (double)times[BUSTER_WFS_MEDIAN - 1];
        }
    }
    const double upper = high[1] / low[0];
    const double lower = low[1] / high[0];
    const double ratio = now[1] / now[0];
    return upper < BUSTER_WFS_LIMIT - BUSTER_WFS_MARGIN && upper - ratio <= BUSTER_WFS_MAX_SHIFT && ratio - lower <= BUSTER_WFS_MAX_SHIFT;
}

// The pair runner still has the same fresh files and the next round follows the last if the bound is inconclusive.
// Skip warm-up (round zero), then take only the second run of each copy. A retest always takes all 25 rounds.
static bool wfs_pair_clear(const WfbPairConfig* config, const char* const* labels, int arms, const WfbPairSample* samples, int rounds)
{
    bool eligible = wfs_checkpoint(rounds) && config->reps == BUSTER_WFS_ROUNDS && config->repeat == 2 && config->copies == BUSTER_WFS_COPIES && arms == (int)BUSTER_WFS_ARMS;
    WfsSamples seen;
    const uint32_t units = BUSTER_WFS_ARMS * BUSTER_WFS_COPIES;
    for (uint32_t unit = 0u; eligible && unit < units; unit += 1u)
    {
        const uint32_t arm = unit % BUSTER_WFS_ARMS;
        eligible = strcmp(labels[arm], wfs_labels[arm]) == 0;
        for (int r = 1; eligible && r <= rounds; r += 1)
        {
            const WfbPairSample* const sample = &samples[2u * ((uint32_t)r * units + unit) + 1u];
            eligible = sample->arm == unit && sample->prev == unit && sample->round == (uint32_t)r && sample->wall_ns != 0u;
            seen.self[arm][unit / BUSTER_WFS_ARMS][r - 1] = sample->wall_ns;
        }
    }
    return eligible && wfs_clear(&seen, rounds);
}

// A corpus at a pad, the first time or again; `left` where wfs_next has one to time, the `index`th in the order of work.
typedef struct WfsCell WfsCell;
struct WfsCell
{
    uint32_t index;
    uint32_t pad;
    uint32_t corpus;
    bool again;
    bool left;
};

// The manifest's first line: the corpora, the driver's flag (or "-") and the two revisions.
typedef struct WfsSettings WfsSettings;
struct WfsSettings
{
    char* corpora[BUSTER_WFS_CORPORA];
    uint32_t corpus_count;
    char* only;
    char* flag;
    char* base;
    char* head;
    char* identity; // of the whole manifest: 16 digits of its hash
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

// The change that a comparison times: `revision`, and its merge base with what the variable `other` names, or origin/main.
static void wfs_change(const char* revision, const char* other, char** base, char** head)
{
    *head = wfb_corpora_ask(wfb_text("git rev-parse --verify --quiet '%s^{commit}'", wfs_plain(revision)));
    *base = wfb_corpora_ask(wfb_text("git rev-parse --verify --quiet \"$(git merge-base '%s' '%s')^{commit}\"", wfs_plain(wfb_corpora_setting(other, "origin/main")), revision));
    if ((*head)[0] == '\0' || (*base)[0] == '\0' || strcmp(*head, *base) == 0)
    {
        wfb_corpora_die("no change to time: %s is '%s', its base '%s'", revision, *head, *base);
    }
}

// Keeps both revisions with their trees beside a comparison, for its report.
static void wfs_keep_revisions(const char* directory, const char* base, const char* head)
{
    wfs_expect(wfs_shell("for r in %s %s; do echo \"$(git rev-parse \"$r^{commit}\") $(git rev-parse \"$r^{tree}\")\" || exit 1; done > '%s/revisions'", base, head, directory), "naming both revisions");
}

// Says which commits and trees a finished comparison is about. A record needs them: the change that merges has to have this tree
// and to start from this base (docs/structure.md). IDENTITY is the manifest's hash, and that has the executables' hashes.
static const char* wfs_revision_lines(const char* directory, const char* identity)
{
    char commits[2][64] = { "", "" };
    char trees[2][64] = { "", "" };
    FILE* const file = fopen(wfb_text("%s/revisions", directory), "r");
    const bool read_both = file != NULL && fscanf(file, "%63s %63s %63s %63s", commits[0], trees[0], commits[1], trees[1]) == 4;
    if (file != NULL)
    {
        fclose(file);
    }
    return read_both ? wfb_text("\nCompared: base `%s` with the tree `%s`, head `%s` with the tree `%s`. The manifest `%s` has the hashes of what was compared.\n"
                                "evidence base %s %s\nevidence head %s %s\n",
                                commits[0], trees[0], commits[1], trees[1], identity, commits[0], trees[0], commits[1], trees[1])
                     : NULL;
}

static void wfs_print_revisions(const char* directory, const char* identity)
{
    const char* lines = wfs_revision_lines(directory, identity);
    if (lines == NULL)
    {
        wfb_corpora_die("cannot read both revisions from %s/revisions", directory);
    }
    fputs(lines, stdout);
}

// What src/buster/tools/ci/receipt.c wants to know of a comparison besides its results: the revisions, and the hash of each
// program at each place from the manifest, whose files every hold has checked. PROGRAM is null where the comparison has
// none.
static void wfs_print_evidence(const char* directory, const char* program)
{
    const int status = wfs_shell("cd '%s' && "
                                 "sed -nE 's#^([0-9a-f]{16})[0-9a-f]{48}  (base|head)/p([0-9]+)/.*#evidence program \\2 %s+\\3 \\1#p' manifest && echo evidence end",
                                 directory, program);
    wfs_expect(status, "printing the evidence");
}

// DIR/owner: who holds the 9700X's lock, for what, and a link to it.
static void wfs_write_owner(const char* directory, const char* owner, const char* title, const char* link)
{
    FILE* file = fopen(wfb_text("%s/owner", directory), "w");
    const bool written = file != NULL && fprintf(file, "%s\n%.*s\n%.*s\n", wfs_plain(owner), (int)strcspn(title, "\n"), title, (int)strcspn(link, "\n"), link) > 0;
    wfs_expect(file != NULL && fclose(file) == 0 && written ? 0 : 1, "writing the owner");
}

// The directory of a comparison on the 9700X, below its owner's home.
static const char* wfs_remote(const char* directory, const char* kind, const char* identity)
{
    char owner[128] = "";
    FILE* file = fopen(wfb_text("%s/owner", directory), "r");
    if (file == NULL || fscanf(file, "%127s", owner) != 1)
    {
        wfb_corpora_die("%s wasn't sent", directory);
    }
    fclose(file);
    return wfb_text("buster-fast-bench/%s-%s-%s", wfs_plain(owner), kind, identity);
}

// Copies DIR/sweep.tgz there, unpacks it and starts `wf_bench OPTION run` detached.
static void wfs_upload(const char* directory, const char* remote, const char* option)
{
    const char* sum = wfb_corpora_ask(wfb_text("sha256sum < '%s/sweep.tgz' | cut -c1-64", directory));
    int status = 1;
    // An upload through ssh has arrived empty, so its hash is checked there before anything runs.
    for (int attempt = 0; attempt < 3 && status != 0 && status != 9; attempt += 1)
    {
        status = wfs_shell("tailscale ssh %s \"mkdir -p %s && cd %s && if [ -e run.log ] || [ -e raw ]; then echo '%s was sent before' >&2; exit 9; fi && "
                           "cat > sweep.tgz && echo '%s  sweep.tgz' | sha256sum -c --quiet && tar -xzf sweep.tgz && rm sweep.tgz && "
                           "{ setsid nohup ./wf_bench %s run . > run.log 2>&1 < /dev/null & } && echo 'started in %s'\" < '%s/sweep.tgz'",
                           wfs_plain(wfb_corpora_setting("BUSTER_SWEEP_HOST", "david@benchpress")), remote, remote, remote, sum, option, remote, directory);
    }
    wfs_expect(status, "sending");
}

// Fetches a comparison's samples into DIR/results. They are where they were made, so that machine names its CPU for the
// table. The cell being timed stays there, and tar's 1 is a file that grew while it was read.
static const char* wfs_fetch(const char* directory, const char* remote)
{
    const char* results = wfb_text("%s/results", directory);
    wfs_expect(wfs_shell("rm -rf '%s' && mkdir -p '%s' && tailscale ssh %s \"cd %s && sed -n 's/^model name[^:]*: //p;T;q' /proc/cpuinfo > machine && "
                         "{ tar -czf - --exclude='*.part' raw run.log machine || [ \\$? = 1 ]; }\" > '%s.tgz' && tar -xzf '%s.tgz' -C '%s'",
                         results, results, wfs_plain(wfb_corpora_setting("BUSTER_SWEEP_HOST", "david@benchpress")), remote, results, results, results),
               "fetching the samples");
    return results;
}

// Tells the lock who asks for it, and makes raw/, since `report` may come before the first cell is timed.
static void wfs_prepare_run(const char* directory)
{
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
    wfs_expect(wfs_shell("mkdir -p '%s/raw'", directory), "making raw/");
}

// The line that all comparisons on the 9700X share (bench_line.c). A trial with another lock has one beside its directory. Its first version
// was .wf-line, whose tickets this one can't read.
static WflLine wfs_join_line(const char* directory, const char* self)
{
    const bool trial = wfb_corpora_setting("BUSTER_SWEEP_LOCK", "")[0] != '\0';
    return wfl_join(trial ? wfb_text("%s/../.wf-turns", directory) : wfb_text("%s/buster-fast-bench/.wf-turns", wfb_corpora_setting("HOME", ".")), self, directory);
}

// Waits for one hold of the machine for `wf_bench OPTION hold`, and gives its status.
static int wfs_turn(WflLine* line, const char* option, double left)
{
    return wfl_turn(line, wfb_corpora_setting("BUSTER_SWEEP_LOCK", "$HOME/buster-fast-bench/exclusive.sh"), option, left);
}

static WfsSettings wfs_settings(const char* directory)
{
    FILE* file = fopen(wfb_text("%s/manifest", directory), "r");
    char only[512] = "";
    char flag[64] = "";
    char base[64] = "";
    char head[64] = "";
    char* identity = wfb_corpora_ask(wfb_text("sha256sum < '%s/manifest' | cut -c1-16", directory));
    if (file == NULL || fscanf(file, "%511s %63s %63s %63s", only, flag, base, head) != 4 || strlen(identity) != 16u)
    {
        wfb_corpora_die("%s has no manifest: run --sweep build first", directory);
    }
    fclose(file);
    WfsSettings settings = {
        .only = wfb_text("%s", only),
        .flag = wfb_text("%s", strcmp(flag, "-") == 0 ? "" : flag),
        .base = wfb_text("%s", base),
        .head = wfb_text("%s", head),
        .identity = identity,
    };
    char* rest = NULL;
    for (char* corpus = strtok_r(only, ",", &rest); corpus != NULL && settings.corpus_count < BUSTER_WFS_CORPORA; corpus = strtok_r(NULL, ",", &rest))
    {
        settings.corpora[settings.corpus_count] = wfb_text("%s", corpus);
        settings.corpus_count += 1u;
    }
    return settings;
}

static int wfs_copies(WfsCell cell)
{
    return cell.again ? BUSTER_WFS_COPIES_AGAIN : BUSTER_WFS_COPIES;
}

static const char* wfs_name(const WfsSettings* settings, WfsCell cell)
{
    return wfb_text("p%s-%s%s", wfs_pads[cell.pad], settings->corpora[cell.corpus], cell.again ? "-again" : "");
}

// The pair runner adds its actual round count and writes this last, only on success.
static const char* wfs_receipt(const WfsSettings* settings, WfsCell cell)
{
    return wfb_text("complete sweep=%s cell=%s copies=%d", settings->identity, wfs_name(settings, cell), wfs_copies(cell));
}

// The ratio of samples that are whole: each round's runs in the order that wf_bench makes them, every arm's copy 0 after
// another arm and then after itself, then their copies 1 and so on, for all the rounds; and the receipt last.
static WfsRatio wfs_read(FILE* file, const char* receipt, int copies)
{
    WfsSamples samples;
    const int slots = 2 * (int)BUSTER_WFS_ARMS * copies;
    bool expected = file != NULL && (copies == BUSTER_WFS_COPIES || copies == BUSTER_WFS_COPIES_AGAIN);
    bool complete = false;
    int count = 0;
    int rounds = 0;
    double elapsed = 0.0;
    char line[512];
    while (expected && fgets(line, sizeof(line), file) != NULL)
    {
        if (complete || strchr(line, '\n') == NULL)
        {
            expected = false;
        }
        else if (strncmp(line, "sample ", 7u) == 0)
        {
            int round = 0;
            int slot = -1;
            int copy = -1;
            char label[64] = "";
            char state[16] = "";
            unsigned long long wall_ns = 0u;
            const int matched = sscanf(line, "sample round=%d slot=%d label=%63s prev=%*s state=%15s wall_ns=%llu faults=%*d rss_kb=%*d copy=%d", &round, &slot, label, state, &wall_ns, &copy);
            const int arm = count % slots / 2 % (int)BUSTER_WFS_ARMS;
            const bool self = count % 2 != 0;
            expected = matched == 6 && count < BUSTER_WFS_ROUNDS * slots && round == count / slots + 1 && slot == count % slots && copy == slot / 2 / (int)BUSTER_WFS_ARMS && wall_ns != 0u &&
                       strcmp(label, wfs_labels[arm]) == 0 && strcmp(state, self ? "self" : "other") == 0;
            if (expected && self)
            {
                samples.self[arm][copy][round - 1] = wall_ns;
            }
            elapsed += (double)wall_ns;
            count += 1;
        }
        else if (count != 0 || (strncmp(line, "first ", 6u) != 0 && strncmp(line, "warmup ", 7u) != 0))
        {
            char last[512];
            rounds = count / slots;
            const int size = snprintf(last, sizeof(last), "%s rounds=%d\n", receipt, rounds);
            complete = count == rounds * slots && size > 0 && size < (int)sizeof(last) && strcmp(line, last) == 0;
            expected = complete;
        }
    }
    // Recompute the bound from the raw times. A short receipt alone never authorizes a pass.
    complete = complete && expected && ferror(file) == 0 && (rounds == BUSTER_WFS_ROUNDS || (copies == BUSTER_WFS_COPIES && wfs_checkpoint(rounds) && wfs_clear(&samples, rounds)));
    double sums[BUSTER_WFS_ARMS] = { 0 };
    double slowest = 0.0;
    double fastest = 0.0;
    for (uint32_t arm = 0u; complete && arm < BUSTER_WFS_ARMS; arm += 1u)
    {
        for (int copy = 0; copy < copies; copy += 1)
        {
            const double median = wfb_median_u64(samples.self[arm][copy], rounds);
            const bool main_arm = arm == 0u || arm == 3u;
            sums[arm] += median;
            slowest = main_arm && median > slowest ? median : slowest;
            fastest = main_arm && (fastest == 0.0 || median < fastest) ? median : fastest;
        }
    }
    return (WfsRatio){
        .ratio = complete ? (sums[1] + sums[2]) / (sums[0] + sums[3]) : 0.0,
        .control = complete ? sums[3] / sums[0] : 0.0,
        .spread = complete ? slowest / fastest - 1.0 : 0.0,
        .round_ns = complete ? elapsed / rounds : 0.0,
        .rounds = complete ? rounds : 0,
        .read = complete,
    };
}

static WfsRatio wfs_ratio(const char* directory, const WfsSettings* settings, WfsCell cell)
{
    FILE* file = fopen(wfb_text("%s/raw/%s.raw", directory, wfs_name(settings, cell)), "r");
    const WfsRatio ratio = wfs_read(file, wfs_receipt(settings, cell), wfs_copies(cell));
    if (file != NULL)
    {
        fclose(file);
    }
    return ratio;
}

// The first cell from the `index`th on without whole samples. The order of work is every corpus at every pad once, then
// those over the limit again.
static WfsCell wfs_next(const char* directory, const WfsSettings* settings, uint32_t index)
{
    const uint32_t count = BUSTER_WFS_PADS * settings->corpus_count;
    WfsCell next = { 0 };
    for (uint32_t i = index; !next.left && i < 2u * count; i += 1u)
    {
        WfsCell cell = { .index = i, .pad = i % count / settings->corpus_count, .corpus = i % settings->corpus_count };
        const bool wanted = i < count || wfs_ratio(directory, settings, cell).ratio > BUSTER_WFS_LIMIT;
        cell.again = i >= count;
        cell.left = wanted && !wfs_ratio(directory, settings, cell).read;
        next = cell.left ? cell : next;
    }
    return next;
}

// The first entry of a selection that is none of the names, or there twice, and NULL if there is no such entry. `all` selects everything.
// One that selects nothing would end as a comparison without a loss.
static const char* wfs_misnamed(const char* only, const char* const* names, size_t count)
{
    const char* wrong = NULL;
    const char* entry = strcmp(only, "all") == 0 ? NULL : only;
    while (entry != NULL && wrong == NULL)
    {
        const size_t length = strcspn(entry, ",");
        bool known = false;
        for (size_t i = 0u; i < count; i += 1u)
        {
            known = known || (strlen(names[i]) == length && strncmp(names[i], entry, length) == 0);
        }
        for (const char* before = only; before < entry; before += strcspn(before, ",") + 1u)
        {
            known = known && (strcspn(before, ",") != length || strncmp(before, entry, length) != 0);
        }
        wrong = known ? NULL : wfb_text("%.*s", (int)length, entry);
        entry = entry[length] == ',' ? entry + length + 1u : NULL;
    }
    return wrong;
}

// For the self-tests: whether a check of a selection, or of a directory, ends its process with a failure. It prints nothing here.
static bool wfs_test_refuses(void (*check)(const char*), const char* text)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        (void)wfb_silence_stderr();
        (void)dup2(2, 1);
        check(text);
        _exit(0);
    }
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) != 0;
}

// Ends the build on a name that --corpora doesn't know, before anything is built or timed.
typedef enum WfsDriver
{
    WFS_DRIVER_CC,
    WFS_DRIVER_OPT,
    WFS_DRIVER_CXX,
    WFS_DRIVERS,
} WfsDriver;

static const char* const wfs_driver_names[WFS_DRIVERS] = { "buster-cc", "buster-opt", "buster-cxx" };
static const char* const wfs_driver_units[WFS_DRIVERS] = { "$rev_cc", "$rev_opt", "$rev_cxx" }; // BUSTER_REVISION_PLACES knows where

// The driver of a sweep: only C++'s has its own corpus.
static WfsDriver wfs_driver_of(const WfsSettings* settings)
{
    return strcmp(settings->only, BUSTER_WFB_HEADERS) == 0 ? WFS_DRIVER_CXX : settings->flag[0] != '\0' ? WFS_DRIVER_OPT : WFS_DRIVER_CC;
}

static const char* wfs_corpora(const char* names)
{
    static const char* const known[] = { "sqlite3", "shell", "lua33", "musl1336", "ctest220", "raddbg", "radbin", "lnk", BUSTER_WFB_HEADERS };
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

static bool wfs_needs_rad(const char* only)
{
    return strstr(only, "rad") != NULL || strstr(only, "lnk") != NULL;
}

// The command that prints the manifest's hashes in a sweep's directory: wf_bench, the drivers, and all the inputs as one.
static const char* wfs_hashes(const char* only)
{
    return wfb_text("export LC_ALL=C && sha256sum wf_bench base/*/buster-cc head/*/buster-cc && "
                    "find -L wavefront-inputs -name .git -prune -o %s -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | sed 's/-$/wavefront-inputs/'",
                    wfs_needs_rad(only) ? "" : "-path 'wavefront-inputs/raddebugger/*' -prune -o");
}

static const char* const wfs_sides[2] = { "base", "head" };

// Exports a revision's tree to DIR/src-SIDE. SIDE.host gets its build.sh's flags for the Zen 5 host, and SIDE.path the
// directory of the clang that builds it: CI's, which build.sh leaves staged, or with BUSTER_TOOLCHAIN=path PATH's.
static void wfs_tree(const char* directory, const char* side, const char* revision)
{
    printf("%s is %s\n", side, wfb_corpora_ask(wfb_text("git log -1 --format='%%h %%s' %s", revision)));
    wfs_expect(wfs_shell("rm -rf '%s/src-%s' && mkdir -p '%s/src-%s' && git archive %s | tar -x -C '%s/src-%s' && cd '%s/src-%s' && "
                         BUSTER_REVISION_PLACES "&& BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags | tr '\\0' ' ' > ../%s.host && test -s ../%s.host && "
                         "if [ \"${BUSTER_TOOLCHAIN:-}\" = path ]; then dirname \"$(command -v clang)\"; "
                         "else BUSTER_SOURCE_ROOT=$PWD \"${XDG_CACHE_HOME:-$HOME/.cache}/buster/$rev_cache/session-toolchain\" stage; fi > ../%s.path",
                         directory, side, directory, side, revision, directory, side, directory, side, side, side, side),
               wfb_text("preparing the %s", side));
}

// How a driver of a side's tree is compiled and linked.
typedef struct WfsFlags WfsFlags;
struct WfsFlags
{
    char compile[2048];
    char link[2048];
};

// Each side has the flags of its own drivers.flags. buster-opt's came into it with #5965, so wf_driver_flags_resolve
// knows those that it had before.
static WfsFlags wfs_flags(const char* directory, const char* side, WfsDriver which)
{
    const char* const driver = wfs_driver_names[which];
    const char* const path = wfb_text("%s/src-%s/%s", directory, side, wf_driver_flags_place(wfb_text("%s/src-%s", directory, side)));
    WfsFlags flags;
    bool legacy = false;
    if (!wf_driver_flags_resolve(path, driver, true, flags.compile, sizeof(flags.compile), flags.link, sizeof(flags.link), &legacy))
    {
        wfb_corpora_die("cannot resolve %s flags from %s", driver, path);
    }
    printf("%s: %s flags (%s): %s\n", side, driver, legacy ? "legacy #5964..#5965 fallback" : "drivers.flags", flags.compile);
    return flags;
}

// The command that builds a driver of a side's tree at a pad, as DIR/SIDE/pPAD/NAME. Two of the functions that C++'s driver spends its
// time in are marked cold, and stand in front of all that tools/dev/pad.c moves. So its padding goes in front of the
// cold code.
static char* wfs_driver(const char* directory, const char* side, WfsDriver which, const WfsFlags* flags, const char* pad, const char* name)
{
    const char* const padding = which == WFS_DRIVER_CXX ? wfb_text("printf '.section .text.unlikely,\"ax\",@progbits\\n.space %s, 0xcc\\n' | clang -x assembler -c -", pad)
                                                        : wfb_text("clang -DWF_PAD_BYTES=%s -c $rev_pad", pad);
    return wfb_text("cd '%s/src-%s' && " BUSTER_REVISION_PLACES "&& PATH=\"$(cat ../%s.path):$PATH\" && o=../%s/p%s && mkdir -p $o && "
                    "clang $(cat ../%s.host) %s -DBUSTER_WF_HOT_PAD_BYTES=%s -Isrc -c %s -o $o/%s.o && "
                    "%s -o $o/%s-pad.o && "
                    "clang $o/%s-pad.o $o/%s.o -o $o/%s %s && rm $o/%s.o $o/%s-pad.o",
                    directory, side, side, side, pad, side, flags->compile, pad, wfs_driver_units[which], name, padding, name, name, name, name, flags->link, name, name);
}

// Runs the shell's commands, as many at once as there are CPUs: whether all end well. After a failure no other one starts.
static bool wfs_commands(char* const* commands, uint32_t count)
{
    const long processors = sysconf(_SC_NPROCESSORS_ONLN);
    const uint32_t jobs = processors > 0 ? (uint32_t)processors : 1u;
    bool good = true;
    uint32_t running = 0u;
    for (uint32_t job = 0u; (good && job < count) || running != 0u;)
    {
        if (good && job < count && running < jobs)
        {
            char* const arguments[] = { "sh", "-c", commands[job], NULL };
            pid_t child = -1;
            good = posix_spawn(&child, "/bin/sh", NULL, NULL, arguments, environ) == 0;
            running += good ? 1u : 0u;
            job += 1u;
        }
        else
        {
            int status = -1;
            good = wait(&status) > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && good;
            running -= 1u;
        }
    }
    return good;
}

// One question to a driver, a unit of its own and what the answer has to be. The timed arguments come first for each driver.
typedef struct WfsAsk WfsAsk;
struct WfsAsk
{
    const char* arguments[8]; // UNIT stands for the unit and OBJECT for what it writes
    const char* unit;
    bool refused;          // it has to end with a failure, and otherwise without one
    const char* named;     // a name that its object has, or NULL
    const char* not_named; // one that it doesn't have, or NULL
    const char* said;      // a part of what it prints, or NULL
    bool same;             // the object is the last question's, byte for byte
};

#define BUSTER_WFS_ASKS 3u
#define BUSTER_WFS_UNIT                                                                                                                       \
    "#ifdef __OPTIMIZE__\nint wf_bench_optimized(int x) { return x + 1; }\n#else\nint wf_bench_plain(int x) { return x + 1; }\n#endif\n"

static const WfsAsk wfs_asks[WFS_DRIVERS][BUSTER_WFS_ASKS] = {
    // buster-opt writes the same without -O2, so the second question tells them apart: buster-cc makes -O0's code under -O2, too.
    [WFS_DRIVER_CC] = {
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT" }, .unit = BUSTER_WFS_UNIT, .named = "wf_bench_plain", .not_named = "wf_bench_optimized" },
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT", "-O2" }, .unit = BUSTER_WFS_UNIT, .named = "wf_bench_plain", .not_named = "wf_bench_optimized", .same = true },
    },
    // The macro alone could stand over -O0's code. The list says what became of the function, and that it says so of the timed code
    // is only known from the object.
    [WFS_DRIVER_OPT] = {
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT", "-O2" }, .unit = BUSTER_WFS_UNIT, .named = "wf_bench_optimized", .not_named = "wf_bench_plain" },
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT", "-O2", "--opt-list" }, .unit = BUSTER_WFS_UNIT, .said = "wf_opt_fn: 0 wf_bench_optimized optimized", .same = true },
    },
    // --index prints nothing about a good unit, so a broken one shows that it reads.
    [WFS_DRIVER_CXX] = {
        { .arguments = { "-std=c++17", "--index", "UNIT" }, .unit = "namespace wf_bench_space { struct mode; }\n" },
        { .arguments = { "-std=c++17", "--index", "UNIT" }, .unit = "namespace wf_bench_space { struct mode;\n", .refused = true },
        { .arguments = { "-std=c++17", "--declarations", "UNIT" }, .unit = "namespace wf_bench_space { struct mode; }\n", .said = "wf_bench_space" },
    },
};

// All bytes of a file, which end with a NUL that isn't counted. NULL if it can't be read.
static char* wfs_bytes(const char* path, size_t* size)
{
    FILE* const file = fopen(path, "rb");
    char* bytes = NULL;
    *size = 0u;
    if (file != NULL)
    {
        const bool sized = fseek(file, 0, SEEK_END) == 0;
        const long length = sized ? ftell(file) : -1;
        bytes = length >= 0 && fseek(file, 0, SEEK_SET) == 0 ? malloc((size_t)length + 1u) : NULL;
        if (bytes != NULL)
        {
            *size = fread(bytes, 1u, (size_t)length, file);
            bytes[*size] = '\0';
        }
        fclose(file);
    }
    return bytes;
}

static bool wfs_bytes_have(const char* bytes, size_t size, const char* text)
{
    return bytes != NULL && memmem(bytes, size, text, strlen(text)) != NULL;
}

// Whether the copy COPY of SOURCE answers all questions for the driver WHICH as that driver does. It is started as the pair runner starts the
// timed copies, with their argv[0], since a program may choose by its name. ROOM has the units and objects.
static bool wfs_copy_shows_mode(const char* room, const char* source, char* copy, WfsDriver which)
{
    const char* const unit = wfb_text("%s/mode.%s", room, which == WFS_DRIVER_CXX ? "cpp" : "c");
    const char* const object = wfb_text("%s/mode.o", room);
    const char* const said = wfb_text("%s/said", room);
    char* last = NULL;
    size_t last_size = 0u;
    bool shown = true;
    for (uint32_t a = 0u; shown && a < BUSTER_WFS_ASKS && wfs_asks[which][a].unit != NULL; a += 1u)
    {
        const WfsAsk* const ask = &wfs_asks[which][a];
        WfbWords words = { 0 };
        wfb_word(&words, source);
        for (uint32_t i = 0u; i < sizeof(ask->arguments) / sizeof(ask->arguments[0]) && ask->arguments[i] != NULL; i += 1u)
        {
            wfb_word(&words, strcmp(ask->arguments[i], "UNIT") == 0 ? unit : strcmp(ask->arguments[i], "OBJECT") == 0 ? object : ask->arguments[i]);
        }
        FILE* const file = fopen(unit, "w");
        const bool written = file != NULL && fputs(ask->unit, file) >= 0;
        const bool ready = file != NULL && fclose(file) == 0 && written && (unlink(object) == 0 || errno == ENOENT);
        char** const argv = wfb_copy_argv(words.items, copy);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, said, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
        pid_t child = -1;
        int status = -1;
        const bool ended = ready && argv != NULL && posix_spawnp(&child, argv[0], &actions, NULL, argv, environ) == 0 && waitpid(child, &status, 0) == child && WIFEXITED(status);
        posix_spawn_file_actions_destroy(&actions);
        size_t size = 0u;
        size_t said_size = 0u;
        char* const bytes = wfs_bytes(object, &size);
        char* const text = wfs_bytes(said, &said_size);
        shown = ended && (WEXITSTATUS(status) != 0) == ask->refused && (ask->named == NULL || wfs_bytes_have(bytes, size, ask->named)) &&
                (ask->not_named == NULL || !wfs_bytes_have(bytes, size, ask->not_named)) && (ask->said == NULL || wfs_bytes_have(text, said_size, ask->said)) &&
                (!ask->same || (bytes != NULL && last != NULL && size == last_size && memcmp(bytes, last, size) == 0));
        if (!shown)
        {
            fprintf(stderr, "wf_bench: %s, copied as it is for the timing, isn't %s in the mode that is timed. Its answer to '", source, wfs_driver_names[which]);
            for (size_t i = 1u; i < words.count; i += 1u)
            {
                fprintf(stderr, "%s%s", i == 1u ? "" : " ", words.items[i]);
            }
            fprintf(stderr, "', status %d: %.400s\n", ended ? WEXITSTATUS(status) : -1, text != NULL ? text : "");
        }
        free(last);
        last = bytes;
        last_size = size;
        free(text);
        free(argv);
        free(words.items);
    }
    free(last);
    return shown;
}

// Whether each side's builds of a driver, DIR/SIDE/pPAD/PROGRAM, are that driver when they are timed (#7174). A sweep has all drivers under one
// name, and the pair runner times copies with names of its own. So it is a copy with such a name that is asked, one of each build, first
// with the arguments of the timing. The copies are gone again before the first cell, whose own are new files. The first build that is
// something else is named.
static bool wfs_shows_mode(const char* directory, WfsDriver which, const char* program)
{
    char room[] = "/dev/shm/wavefront-bench.XXXXXX"; // as --corpora's, where the timed copies are
    const bool made = mkdtemp(room) != NULL;
    const WfScratch scratch = made ? wf_scratch_watch(room, false) : (WfScratch){ .fd = -1, .watcher = -1 };
    glob_t found = { 0 };
    bool shown = made && glob(wfb_text("%s/base/p*/%s", directory, program), 0, NULL, &found) == 0 && glob(wfb_text("%s/head/p*/%s", directory, program), GLOB_APPEND, NULL, &found) == 0;
    if (!shown)
    {
        fprintf(stderr, "wf_bench: %s has no %s of both sides, or /dev/shm no room to ask them\n", directory, program);
    }
    for (size_t i = 0u; shown && i < found.gl_pathc; i += 1u)
    {
        char copy[1][4096];
        const char* const sources[1] = { found.gl_pathv[i] };
        shown = wfb_make_copies(room, sources, 1u, 1u, copy);
        if (shown)
        {
            shown = wfs_copy_shows_mode(room, sources[0], copy[0], which);
            wfb_remove_copies(copy, 1u);
        }
    }
    globfree(&found);
    if (made)
    {
        (void)wf_scratch_end(scratch, room);
    }
    return shown;
}

// How a program's builds are placed: the names of the places, its hot functions, and in how many places of the 64-byte line
// each has to be, if that counts.
typedef struct WfsPlaces WfsPlaces;
struct WfsPlaces
{
    const char* program;
    const char* const* names;
    uint32_t count;
    const WfbHotSet* set;
    uint32_t line_places;
};

// Ends it when two of a side's builds have a hot function at one place.
static void wfs_side_places(const char* directory, const char* side, WfsPlaces places)
{
    const char* paths[BUSTER_WFS_PADS];
    for (uint32_t i = 0u; i < places.count; i += 1u)
    {
        paths[i] = wfb_text("%s/%s/p%s/%s", directory, side, places.names[i], places.program);
    }
    wfs_expect(wfb_check_placements_cmd(paths, places.count, places.set, places.line_places), wfb_text("the places of the %s's %s", side, places.program));
}

// The same for both sides. A function that the change moved is only named: there the sides differ in layout too.
static void wfs_places(const char* directory, WfsPlaces places)
{
    const char* paths[2u * BUSTER_WFS_PADS + 1u];
    for (uint32_t i = 0u; i < places.count; i += 1u)
    {
        paths[i] = wfb_text("%s/base/p%s/%s", directory, places.names[i], places.program);
        paths[places.count + 1u + i] = wfb_text("%s/head/p%s/%s", directory, places.names[i], places.program);
    }
    paths[places.count] = ":::";
    wfs_side_places(directory, wfs_sides[0], places);
    wfs_side_places(directory, wfs_sides[1], places);
    if (wfb_check_placements_cmd(paths, 2u * places.count + 1u, places.set, places.line_places) != 0)
    {
        printf("the change moved the functions above, so the sides differ in layout too: read all places together, not one\n");
    }
}

static int wfs_build(const char* directory, const char* inputs, const char* revision)
{
    const char* driver = wfb_corpora_setting("BUSTER_SWEEP_DRIVER", wfs_driver_names[WFS_DRIVER_CC]);
    WfsDriver which = WFS_DRIVERS;
    for (uint32_t i = 0u; i < WFS_DRIVERS; i += 1u)
    {
        which = strcmp(driver, wfs_driver_names[i]) == 0 ? (WfsDriver)i : which;
    }
    if (which == WFS_DRIVERS)
    {
        wfb_corpora_die("no driver %s", driver);
    }
    const char* corpora = wfs_corpora(wfb_corpora_setting("BUSTER_SWEEP_CORPORA", which == WFS_DRIVER_CXX ? BUSTER_WFB_HEADERS : "sqlite3,shell"));
    if ((which == WFS_DRIVER_CXX) != (strcmp(corpora, BUSTER_WFB_HEADERS) == 0))
    {
        wfb_corpora_die("%s is the corpus of buster-cxx, and its only one", BUSTER_WFB_HEADERS);
    }
    char* head = NULL;
    char* base = NULL;
    wfs_change(revision, "BUSTER_SWEEP_BASE", &base, &head);
    wfs_plain(directory);
    wfs_plain(inputs);
    // DIR is new, empty or an earlier sweep's: what an earlier one left is deleted.
    wfs_expect(wfs_shell("[ ! -e '%s' ] || [ -L '%s/wavefront-inputs' ] || [ -z \"$(ls -A '%s')\" ]", directory, directory, directory), "finding only a sweep in the directory");
    wfs_expect(wfs_shell("test -d '%s/raddebugger' && mkdir -p '%s' && ln -sfn \"$(realpath '%s')\" '%s/wavefront-inputs' && cd '%s' && rm -rf base head raw results results.tgz run.log owner manifest",
                         inputs, directory, inputs, directory, directory),
               "finding the inputs");
    wfs_tree(directory, wfs_sides[0], base);
    wfs_tree(directory, wfs_sides[1], head);
    const WfsFlags flags[2] = { wfs_flags(directory, wfs_sides[0], which), wfs_flags(directory, wfs_sides[1], which) };
    // Either driver has the name that --corpora looks for.
    char* commands[2u * BUSTER_WFS_PADS];
    for (uint32_t job = 0u; job < 2u * BUSTER_WFS_PADS; job += 1u)
    {
        commands[job] = wfs_driver(directory, wfs_sides[job % 2u], which, &flags[job % 2u], wfs_pads[job / 2u], "buster-cc");
    }
    wfs_expect(wfs_commands(commands, 2u * BUSTER_WFS_PADS) ? 0 : 1, "building the drivers");
    // A buster-opt without the function that stands for B1's code ends it too.
    // A hold asks them again. Here it saves the wait for one, if this CPU runs them at all.
    if (__builtin_cpu_supports("avx512vbmi2"))
    {
        wfs_expect(wfs_shows_mode(directory, which, "buster-cc") ? 0 : 1, "asking the drivers what they are");
    }
    wfs_places(directory, (WfsPlaces){ .program = "buster-cc", .names = wfs_pads, .count = BUSTER_WFS_PADS, .set = which == WFS_DRIVER_OPT ? &wfb_hot_optimizer : which == WFS_DRIVER_CXX ? &wfb_hot_cxx : &wfb_hot_driver });
    wfs_expect(wfs_shell("cp /proc/%ld/exe '%s/wf_bench'", (long)getpid(), directory), "copying wf_bench");
    wfs_expect(wfs_shell("cd '%s' && { echo '%s %s %s %s' && %s; } > manifest", directory, corpora, which == WFS_DRIVER_OPT ? "-O2" : "-", base, head, wfs_hashes(corpora)), "writing the manifest");
    wfs_keep_revisions(directory, base, head);
    printf("sweep: built 16 drivers in %s; next: wf_bench --sweep send %s OWNER TITLE LINK\n", directory, directory);
    return 0;
}

static int wfs_send(const char* directory, const char* owner, const char* title, const char* link, bool clocks)
{
    const WfsSettings settings = wfs_settings(wfs_plain(directory));
    wfs_write_owner(directory, owner, title, link);
    wfs_expect(wfs_shell("cd '%s' && tar -chzf sweep.tgz --exclude=.git %s wf_bench manifest owner base head wavefront-inputs", directory,
                         wfs_needs_rad(settings.only) ? "" : "--exclude='raddebugger/*'"),
               "packing");
    wfs_upload(directory, wfs_remote(directory, "sweep", settings.identity), clocks ? "--sweep --clocks" : "--sweep");
    return 0;
}

// Times `cell`. Its samples appear in raw/ once the run has ended well, with their receipt; samples that still aren't whole
// are a failure, or the sweep would time them for ever.
static int wfs_time(const char* directory, const WfsSettings* settings, WfsCell cell, const char* self)
{
    const char* here = wfb_corpora_ask(wfb_text("cd '%s' && pwd -P", directory));
    const char* corpus = settings->corpora[cell.corpus];
    const char* name = wfs_name(settings, cell);
    const char* part = wfb_text("%s/raw/%s.part", here, name);
    setenv("BUSTER_CAMPAIGN_DIRECTORY", here, 1);
    setenv("BENCH_BASE_BINARY", wfb_text("%s/base/p%s/x", here, wfs_pads[cell.pad]), 1);
    setenv("BENCH_HEAD_BINARY", wfb_text("%s/head/p%s/x", here, wfs_pads[cell.pad]), 1);
    setenv("BENCH_WAVEFRONT_MODE", "balanced", 1);
    setenv("BENCH_WAVEFRONT_COPIES", wfb_text("%d", wfs_copies(cell)), 1);
    setenv("BENCH_WAVEFRONT_REPS", wfb_text("%d", BUSTER_WFS_ROUNDS), 1);
    setenv("BENCH_WAVEFRONT_ONLY", corpus, 1);
    setenv("BENCH_WAVEFRONT_FLAGS", settings->flag, 1);
    setenv("BENCH_WAVEFRONT_RAW", part, 1);
    printf("sweep: %s\n", name);
    int status = wfs_shell("rm -rf '%s' && mkdir -p '%s' && '%s' --sweep time '%s'", part, part, self, wfs_receipt(settings, cell));
    if (status == 0)
    {
        status = wfs_shell("mv '%s/%s.raw' '%s/raw/%s.raw' && rmdir '%s'", part, corpus, here, name, part);
    }
    if (status == 0 && !wfs_ratio(directory, settings, cell).read)
    {
        fprintf(stderr, "sweep: the samples of %s aren't whole\n", name);
        status = 1;
    }
    return status;
}

// A short cell can be a poor guide to the next one. Use the same corpus at pad zero, or the first pass of a
// retest, allowing all 25 rounds, first runs, warm-up and the new copy count. Until then use this hold's longest.
static double wfs_budget_ns(const char* directory, const WfsSettings* settings, WfsCell cell, uint64_t longest)
{
    double budget = (double)longest;
    if (cell.again || cell.pad != 0u)
    {
        const WfsCell prior = { .pad = cell.again ? cell.pad : 0u, .corpus = cell.corpus };
        const WfsRatio first = wfs_ratio(directory, settings, prior);
        budget = first.round_ns * (BUSTER_WFS_ROUNDS + 2) * wfs_copies(cell) / BUSTER_WFS_COPIES;
    }
    return budget;
}

// A controller's local start tick and the number of its turn. A resume has a new start tick.
// The controller and holder each read the manifest ID themselves. A changed manifest can't join.
static bool wfs_clock_key(const char* key, bool controller)
{
    const char* hex = "0123456789abcdef";
    return strlen(key) == 25u && strspn(key, hex) == 16u && key[16] == '.' && strspn(key + 17, hex) == 8u && (strcmp(key + 17, "00000000") == 0) == controller;
}

// Only these lines are metrics. In particular, "entry" is after any settling, never a lock grant.
static void wfs_clock(const WfsSettings* settings, const char* key, const char* event, uint64_t begin, uint64_t end, uint32_t index, int status)
{
    if (key != NULL)
    {
        fprintf(stderr, "sweep-clock-v2\t%s\t%s\t%s\t%llu\t%llu\t%u\t%d\n", settings->identity, key, event, (unsigned long long)begin, (unsigned long long)end, index, status);
    }
}

static void wfs_stamp(const WfsSettings* settings, const char* key, const char* event, int status)
{
    if (key != NULL)
    {
        const uint64_t now = wfb_now_ns();
        wfs_clock(settings, key, event, now, now, 0u, status);
    }
}

typedef struct WfsCellClock WfsCellClock;
struct WfsCellClock
{
    uint64_t before;
    uint64_t after;
    uint32_t index;
    int status;
};

static int wfs_hold(const char* directory, const char* self, const char* key)
{
    const uint64_t start = wfb_now_ns();
    const WfsSettings settings = wfs_settings(wfs_plain(directory));
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    CPU_SET(2, &cpus);
    int status = 0;
    if (sched_setaffinity(0, sizeof(cpus), &cpus) != 0)
    {
        // --corpora times on the first CPU it may use, which would be another one.
        fputs("sweep: can't pin to CPU 2\n", stderr);
        status = 1;
    }
    else if (wfs_shell("cd '%s' && { head -n 1 manifest && %s; } | cmp -s - manifest", directory, wfs_hashes(settings.only)) != 0)
    {
        fputs("sweep: the files here aren't the manifest's\n", stderr);
        status = 1;
    }
    else if (!wfs_shows_mode(directory, wfs_driver_of(&settings), "buster-cc"))
    {
        status = 1;
    }
    const uint64_t checking = wfb_now_ns() - start;
    const int verify_status = status;
    WfsCellClock times[2u * BUSTER_WFS_PADS * BUSTER_WFS_CORPORA];
    uint64_t timing = 0u;
    uint64_t longest = 0u;
    uint32_t cells = 0u;
    WfsCell cell = status == 0 ? wfs_next(directory, &settings, 0u) : (WfsCell){ 0 };
    while (status == 0 && cell.left && (cells == 0u || (double)(wfb_now_ns() - start) + wfs_budget_ns(directory, &settings, cell, longest) < BUSTER_WFS_HOLD_NS))
    {
        const uint64_t before = wfb_now_ns();
        status = wfs_time(directory, &settings, cell, self);
        const uint64_t took = wfb_now_ns() - before;
        if (key != NULL)
        {
            times[cells] = (WfsCellClock){ .before = before, .after = before + took, .index = cell.index, .status = status };
        }
        timing += took;
        longest = took > longest ? took : longest;
        cells += 1u;
        cell = wfs_next(directory, &settings, cell.index + 1u);
    }
    const uint64_t held = wfb_now_ns() - start;
    // Reuse the holder's existing clocks. No diagnostic I/O during verification, packing or sampling.
    if (key != NULL)
    {
        wfs_clock(&settings, key, "entry", start, start, 0u, 0);
        wfs_clock(&settings, key, "verify", start, start + checking, 0u, verify_status);
        for (uint32_t i = 0u; i < cells; i += 1u)
        {
            const WfsCellClock* t = &times[i];
            wfs_clock(&settings, key, "cell", t->before, t->after, t->index, t->status);
            if (t->after - t->before > BUSTER_WFS_HOLD_NS)
            {
                wfs_clock(&settings, key, "oversize", t->before, t->after, t->index, t->status);
            }
        }
        wfs_clock(&settings, key, "held", start, start + held, cells, status);
    }
    printf("sweep: held %.2f s: %.2f s timing %u cells, %.2f s checking the files against the manifest, %.2f s reading samples\n", 1e-9 * (double)held, 1e-9 * (double)timing, cells,
           1e-9 * (double)checking, 1e-9 * (double)(held - timing - checking));
    return status;
}

// About how many seconds of the machine the sweep still takes, and 0 if nothing is left. It only decides who goes before whom in the
// line, so a first pass's time for each corpus on the 9700X will do (December 2026): buster-cc's, and buster-opt's at -O2.
static double wfs_left(const char* directory, const WfsSettings* settings)
{
    static const struct
    {
        const char* corpus;
        double seconds[2];
    } known[] = {
        { "sqlite3", { 2.7, 9.6 } }, { "shell", { 1.1, 2.8 } }, { "lua33", { 2.0, 4.9 } },   { "musl1336", { 7.5, 20.5 } },
        { "ctest220", { 0.9, 2.0 } }, { "raddbg", { 9.5, 28.0 } }, { "radbin", { 3.7, 7.7 } }, { "lnk", { 4.3, 13.0 } },
    };
    double left = 0.0;
    for (WfsCell cell = wfs_next(directory, settings, 0u); cell.left; cell = wfs_next(directory, settings, cell.index + 1u))
    {
        double seconds = 5.0;
        for (size_t i = 0u; i < sizeof(known) / sizeof(known[0]); i += 1u)
        {
            seconds = strcmp(known[i].corpus, settings->corpora[cell.corpus]) == 0 ? known[i].seconds[wfs_driver_of(settings) == WFS_DRIVER_OPT] : seconds;
        }
        left += cell.again ? 2.7 * seconds : seconds;
    }
    return left;
}

static int wfs_run(const char* directory, const char* self, bool clocks)
{
    const uint64_t start = clocks ? wfb_now_ns() : 0u;
    char id[sizeof("0000000000000000.00000000")];
    if (clocks)
    {
        snprintf(id, sizeof(id), "%016llx.00000000", (unsigned long long)start);
    }
    const char* run = clocks ? id : NULL;
    const WfsSettings settings = wfs_settings(wfs_plain(directory));
    wfs_clock(&settings, run, "start", start, start, 0u, 0);
    wfs_prepare_run(directory);
    const unsigned pause = (unsigned)atoi(wfb_corpora_setting("BUSTER_SWEEP_PAUSE", "30"));
    WflLine line = wfs_join_line(directory, self);
    int failures = 0;
    uint32_t turn = 0u;
    double left = wfs_left(directory, &settings);
    if (left > 0.0)
    {
        const uint64_t queued = wfb_now_ns();
        wfs_clock(&settings, run, "queue", queued, queued, 0u, 0);
        wfs_clock(&settings, run, "admit", queued, queued, 0u, 0);
    }
    while (failures < 3 && left > 0.0)
    {
        turn += 1u;
        char option[sizeof("--sweep ") + sizeof(id)] = "--sweep";
        const char* key = NULL;
        if (clocks)
        {
            snprintf(option, sizeof(option), "--sweep %016llx.%08x", (unsigned long long)start, turn);
            key = option + strlen("--sweep ");
        }
        wfs_stamp(&settings, key, "request", 0);
        const int status = wfs_turn(&line, option, left);
        wfs_stamp(&settings, key, "return", status);
        failures = status == 0 ? 0 : failures + 1;
        left = wfs_left(directory, &settings);
        if (failures < 3 && left > 0.0)
        {
            wfs_stamp(&settings, key, "pause", status);
            sleep(status == 0 ? 0u : pause);
            wfs_stamp(&settings, key, "resume", 0);
        }
    }
    wfl_leave(&line);
    wfs_stamp(&settings, run, "end", failures < 3 ? 0 : 1);
    printf("sweep: %s\n", failures < 3 ? "finished" : "stopped after three holds that failed");
    return failures < 3 ? 0 : 1;
}

// Prints a corpus's row, and gives its slowest placement.
static double wfs_print_row(const char* corpus, const WfsRatio* first, const WfsRatio* again, bool* over, double* worst)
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
        else if (first[pad].rounds < BUSTER_WFS_ROUNDS)
        {
            printf(" (%d rounds)", first[pad].rounds);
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
    return slowest;
}

// The table of `results`' samples, read as the sweep of `settings`.
static int wfs_print(const char* results, const WfsSettings* settings)
{
    const WfsCell next = wfs_next(results, settings, 0u);
    int result = 3;
    if (next.left)
    {
        const char* name = wfs_name(settings, next);
        const bool there = access(wfb_text("%s/raw/%s.raw", results, name), F_OK) == 0;
        printf("sweep: not finished; next is %s%s\n", name, there ? ", whose samples aren't whole or are another sweep's" : "");
    }
    else
    {
        bool over = false;
        double worst = 0.0;
        const char* machine = wfb_corpora_ask(wfb_text("cat '%s/machine'", results));
        printf("`%s%s`, head `%.9s` over its base `%.9s` on the %s (`wf_bench --sweep`, `%s`): after-itself medians in the order main, head, head, main, "
               "%d fresh copies a build, %d rounds unless marked. Short runs bound the full ratio below %.4f and within %.2f percentage points of the estimate. "
               "Controls and spreads use the observed rounds only.\n\n",
               settings->flag[0] != '\0' ? "buster-opt " : wfs_driver_names[wfs_driver_of(settings)], settings->flag, settings->head, settings->base, machine[0] != '\0' ? machine : "machine that gave no name",
               settings->identity, 2 * BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS, BUSTER_WFS_LIMIT - BUSTER_WFS_MARGIN, 100.0 * BUSTER_WFS_MAX_SHIFT);
        printf("| corpus | p0 | p528 | p1056 | p1584 | p2112 | p2640 | p3168 | p3696 | mean | slowest | main again | main copies' spread |\n"
               "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
        WfsRatio again[BUSTER_WFS_CORPORA][BUSTER_WFS_PADS] = { 0 };
        double slowest[BUSTER_WFS_CORPORA] = { 0.0 };
        for (uint32_t corpus = 0u; corpus < settings->corpus_count; corpus += 1u)
        {
            WfsRatio first[BUSTER_WFS_PADS];
            for (uint32_t pad = 0u; pad < BUSTER_WFS_PADS; pad += 1u)
            {
                first[pad] = wfs_ratio(results, settings, (WfsCell){ .pad = pad, .corpus = corpus });
                if (first[pad].ratio > BUSTER_WFS_LIMIT)
                {
                    again[corpus][pad] = wfs_ratio(results, settings, (WfsCell){ .pad = pad, .corpus = corpus, .again = true });
                }
            }
            slowest[corpus] = wfs_print_row(settings->corpora[corpus], first, again[corpus], &over, &worst);
        }
        const char* before = "\nTimed again with twice the copies:\n\n| cell | ratio | main again | main copies' spread |\n| --- | --- | --- | --- |\n";
        for (uint32_t i = 0u; i < BUSTER_WFS_PADS * settings->corpus_count; i += 1u)
        {
            const WfsRatio* cell = &again[i / BUSTER_WFS_PADS][i % BUSTER_WFS_PADS];
            if (cell->read)
            {
                printf("%s| %s at p%s | %.4f | %.4f | %.2f%% |\n", before, settings->corpora[i / BUSTER_WFS_PADS], wfs_pads[i % BUSTER_WFS_PADS], cell->ratio, cell->control, 100.0 * cell->spread);
                before = "";
            }
        }
        printf("\n%s: the slowest placement reads %.4f.\n", over ? "**Over the 1% gate**" : "Within the 1% gate", worst);
        // For src/buster/tools/ci/receipt.c, whose other lines wfs_print_evidence has. Each hold has checked the
        // corpora's hashes.
        for (uint32_t corpus = 0u; corpus < settings->corpus_count; corpus += 1u)
        {
            printf("evidence result speed %s %s %s %.4f\n", wfs_driver_names[wfs_driver_of(settings)], settings->corpora[corpus], slowest[corpus] > BUSTER_WFS_LIMIT ? "over" : "within", slowest[corpus]);
            for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
            {
                if (strcmp(settings->corpora[corpus], wf_corpus_kinds[c].label) == 0)
                {
                    printf("evidence input %s %s\n", wf_corpus_kinds[c].label, wf_corpus_kinds[c].hash);
                }
            }
        }
        result = over ? 1 : 0;
    }
    return result;
}

static int wfs_report(const char* directory)
{
    const WfsSettings settings = wfs_settings(wfs_plain(directory));
    const char* results = wfs_fetch(directory, wfs_remote(directory, "sweep", settings.identity));
    const int result = wfs_print(results, &settings);
    if (result == 3)
    {
        (void)wfs_shell("tail -n 3 '%s/run.log'", results);
    }
    else
    {
        wfs_print_revisions(directory, settings.identity);
        wfs_print_evidence(directory, wfs_driver_names[wfs_driver_of(&settings)]);
    }
    return result;
}

// What is wrong with a test's samples: the runs in these slots of these rounds have the round, slot, arm or copy before their
// own ('r', 's', 'a', 'c') or the other state ('t'), end before their time ('u') or are left out ('d'). 'e' is an error on the
// stream and 'n' a wrong round count in the receipt.
typedef struct WfsFault WfsFault;
struct WfsFault
{
    char kind;
    int rounds[2]; // the first and the last, from 1
    int slots[2];
};

// Writes the samples of `copies` copies and `rounds` rounds whose every arm is 4 ns slower than the arm before it in the
// round: the arms' order alone, which the balanced order cancels. The heads are `head` ns slower than that. Then comes
// `last`.
static bool wfs_test_samples(const char* path, int copies, int rounds, unsigned head, WfsFault fault, const char* last)
{
    FILE* file = fopen(path, "w");
    const int slots = 2 * (int)BUSTER_WFS_ARMS * copies;
    if (file != NULL)
    {
        fputs("first label=main wall_ns=1 faults=0 copy=0\nwarmup round=0 slot=0 label=main prev=- state=other wall_ns=1 faults=0 rss_kb=0 copy=0 prev_copy=-\n", file);
    }
    for (int i = 0; file != NULL && i < rounds * slots; i += 1)
    {
        const int round = i / slots + 1;
        const int slot = i % slots;
        const int arm = slot / 2 % (int)BUSTER_WFS_ARMS;
        const int copy = slot / 2 / (int)BUSTER_WFS_ARMS;
        const unsigned wall_ns = 1000u + 4u * (unsigned)(copy + arm) + (arm == 1 || arm == 2 ? head : 0u) + (slot % 2 == 0 ? 500u : 0u);
        const bool faulty = round >= fault.rounds[0] && round <= fault.rounds[1] && slot >= fault.slots[0] && slot <= fault.slots[1];
        const char kind = faulty ? fault.kind : '\0';
        if (kind != 'd')
        {
            fprintf(file, "sample round=%d slot=%d label=%s prev=x state=%s wall_ns=", round - (kind == 'r'), slot - (kind == 's'), wfs_labels[arm - (kind == 'a')],
                    (slot % 2 != 0) != (kind == 't') ? "self" : "other");
            if (kind != 'u')
            {
                fprintf(file, "%u faults=0 rss_kb=0 copy=%d prev_copy=0", wall_ns, copy - (kind == 'c'));
            }
            fputc('\n', file);
        }
    }
    const bool written = file != NULL && (*last == '\0' || fprintf(file, "%s rounds=%d\n", last, rounds + (fault.kind == 'n' ? 2 : 0)) > 0);
    return file != NULL && fclose(file) == 0 && written;
}

static bool wfs_test_file(const char* path, const char* text)
{
    FILE* file = fopen(path, "w");
    const bool written = file != NULL && fputs(text, file) >= 0;
    return file != NULL && fclose(file) == 0 && written;
}

// Whether the next cell to time in `work` is this one.
static bool wfs_test_next(const char* work, const WfsSettings* settings, WfsCell wanted)
{
    const WfsCell next = wfs_next(work, settings, 0u);
    return next.left && next.pad == wanted.pad && next.corpus == wanted.corpus && next.again == wanted.again && wfs_left(work, settings) > 0.0;
}

// Exercise the live runner's indexing as well as the file reader. Only after-itself times are nonzero.
static bool wfs_test_limits(void)
{
    WfbPairConfig config = {
        .reps = 25,
        .repeat = 2,
        .copies = 2,
    };
    WfbPairSample samples[16 * 16] = { 0 };
    for (uint32_t r = 1u; r <= 15u; r += 1u)
    {
        for (uint8_t unit = 0u; unit < 8u; unit += 1u)
        {
            const uint32_t arm = unit % 4u;
            samples[16u * r + 2u * unit + 1u] = (WfbPairSample){
                .wall_ns = arm == 1u || arm == 2u ? 4029u : 4000u,
                .round = r,
                .arm = unit,
                .prev = unit,
            };
        }
    }
    bool ok = !wfs_pair_clear(&config, wfs_labels, 4, samples, 12) && wfs_pair_clear(&config, wfs_labels, 4, samples, 13);
    // Just one late head copy puts the worst possible ratio exactly at 1.0075. Two more rounds rule that out.
    WfbPairSample* const head = &samples[16 + 13];
    head->wall_ns += 4u;
    ok = ok && !wfs_pair_clear(&config, wfs_labels, 4, samples, 13) && wfs_pair_clear(&config, wfs_labels, 4, samples, 15);
    // A very fast head can move the ratio too far the other way, even with a certain pass.
    head->wall_ns = 3800u;
    ok = ok && !wfs_pair_clear(&config, wfs_labels, 4, samples, 13) && wfs_pair_clear(&config, wfs_labels, 4, samples, 15);
    samples[16 + 15].wall_ns = 3900u;
    head->wall_ns = 4029u;
    ok = ok && !wfs_pair_clear(&config, wfs_labels, 4, samples, 13);
    config.copies = 4;
    return ok && !wfs_pair_clear(&config, wfs_labels, 4, samples, 15);
}

// Every tail length on both sides of a block boundary, including the empty file. Files and
// descriptor lists use all 64 digits before the corpus ID takes its prefix.
static bool wfs_test_corpus_hash(void)
{
    uint8_t data[257];
    bool ok = true;
    for (size_t i = 0u; i < sizeof(data); i += 1u)
    {
        data[i] = (uint8_t)(i * 37u);
    }
    for (size_t n = 0u; ok && n < sizeof(data); n += 1u)
    {
        char expected[65], actual[65];
        wf_sha256_hex(data + 1u, n, expected);
        wf_corpora_sha256(data + 1u, n, actual);
        ok = memcmp(actual, expected, sizeof(actual)) == 0;
    }
    return ok;
}

// Drivers of a few lines of shell for the self-test. `kind` says how one answers, and the first line of each sets it: by itself, by the name
// that it is started under, or by its arguments.
static const char wfs_test_driver[] =
    "out=; unit=; mode=; want=0; list=0; next=\n"
    "for a\n"
    "do\n"
    "case \"$next$a\" in -o) next=o ;; o*) out=$a; next= ;; -O2) want=1 ;; --opt-list) list=1 ;; --index|--declarations) mode=$a ;; *.c|*.cpp) unit=$a ;; esac\n"
    "done\n"
    "case $kind$mode in\n"
    "cc) test $list = 0 || { echo unsupported; exit 1; }; echo wf_bench_plain > \"$out\" ;;\n"
    "opt) test $want = 1 && name=wf_bench_optimized || name=wf_bench_plain; echo $name$other > \"$out\"; test $list$want = 11 && echo \"wf_opt_fn: 0 $name $state\"; true ;;\n"
    "cxx--index) grep -q '}' \"$unit\" || { echo unmatched; exit 1; } ;;\n"
    "cxx--declarations) echo 'namespace wf_bench_space' ;;\n"
    "nothing*) ;;\n"
    "fails*) echo wf_bench_plain > \"${out:-/dev/null}\"; echo wf_bench_space; exit 1 ;;\n"
    "*) echo unsupported; exit 1 ;;\n"
    "esac\n";

typedef struct WfsTestKind WfsTestKind;
struct WfsTestKind
{
    const char* what;
    const char* first; // its first line, or NULL for a file that can't start
    bool passes[WFS_DRIVERS];
};

#define BUSTER_WFS_COPY_IS "case $0 in */wf_bench-*) kind="
static const WfsTestKind wfs_test_kinds[] = {
    { "a buster-cc", "kind=cc", { true, false, false } },
    { "a buster-opt", "kind=opt state=optimized", { false, true, false } },
    { "a buster-cxx", "kind=cxx", { false, false, true } },
    { "a buster-opt whose copies are a buster-cc", BUSTER_WFS_COPY_IS "cc ;; *) kind=opt state=optimized ;; esac", { true, false, false } },
    { "a buster-cc whose copies are a buster-opt", BUSTER_WFS_COPY_IS "opt state=optimized ;; *) kind=cc ;; esac", { false, true, false } },
    { "a buster-cxx whose copies are a buster-cc", BUSTER_WFS_COPY_IS "cc ;; *) kind=cxx ;; esac", { true, false, false } },
    { "a buster-opt only where the list is asked for", "kind=cc; case \" $* \" in *' --opt-list '*) kind=opt state=optimized ;; esac", { true, false, false } },
    { "a buster-opt whose list is of another object", "kind=opt state=optimized; case \" $* \" in *' --opt-list '*) other=_other ;; esac", { false, false, false } },
    { "a buster-opt that keeps to -O0's code", "kind=opt state=O0", { false, false, false } },
    { "a buster-cxx only where declarations are asked for", "kind=nothing; case \" $* \" in *' --declarations '*) kind=cxx ;; esac", { false, false, false } },
    { "one that does nothing", "kind=nothing", { false, false, false } },
    { "one that fails behind its work", "kind=fails", { false, false, false } },
    { "one that can't start", NULL, { false, false, false } },
};
#define BUSTER_WFS_TEST_KINDS (sizeof(wfs_test_kinds) / sizeof(wfs_test_kinds[0]))
static const uint32_t wfs_test_right[WFS_DRIVERS] = { 0u, 1u, 2u };

// Puts drivers into the places of a sweep's directory: KIND in the last one, and in the other three what belongs there or KIND as well.
static bool wfs_test_drivers(const char* directory, WfsDriver which, size_t kind, bool alone)
{
    static const char* const places[4] = { "base/p0", "base/p528", "head/p0", "head/p528" };
    bool made = wfs_shell("rm -rf '%s' && mkdir -p '%s/raw' '%s/wavefront-inputs' '%s/base/p0' '%s/base/p528' '%s/head/p0' '%s/head/p528'", directory, directory, directory, directory, directory, directory, directory) == 0;
    for (uint32_t place = 0u; made && place < 4u; place += 1u)
    {
        const char* const first = wfs_test_kinds[!alone && place != 3u ? wfs_test_right[which] : kind].first;
        const char* const path = wfb_text("%s/%s/buster-cc", directory, places[place]);
        FILE* const file = fopen(path, "w");
        const bool written = file != NULL && (first == NULL || fprintf(file, "#!/bin/sh\n%s\n%s", first, wfs_test_driver) > 0);
        made = file != NULL && fclose(file) == 0 && written && chmod(path, first != NULL ? 0755 : 0644) == 0;
    }
    return made;
}

// Whether each kind of driver passes as the drivers that it is when it is timed, and as no other.
static bool wfs_test_modes(const char* work)
{
    const char* const directory = wfb_text("%s/modes", work);
    bool ok = true;
    for (size_t kind = 0u; kind < BUSTER_WFS_TEST_KINDS; kind += 1u)
    {
        for (uint32_t which = 0u; which < WFS_DRIVERS; which += 1u)
        {
            for (uint32_t alone = 0u; alone < 2u; alone += 1u)
            {
                const bool made = wfs_test_drivers(directory, (WfsDriver)which, kind, alone != 0u);
                const int saved = wfb_silence_stderr();
                const bool passed = made && wfs_shows_mode(directory, (WfsDriver)which, "buster-cc");
                wfb_restore_stderr(saved);
                if (!made || passed != wfs_test_kinds[kind].passes[which])
                {
                    fprintf(stderr, "wf_bench --self-test FAIL: %s%s %s as %s\n", wfs_test_kinds[kind].what, alone != 0u ? "" : " behind three that are right", passed ? "passes" : "is refused", wfs_driver_names[which]);
                    ok = false;
                }
            }
        }
    }
    return ok;
}

// The same where it counts. With one wrong build among four a hold fails before its first cell, and with four right ones it comes to that cell.
// All files are the manifest's, so nothing else stops it. In place of wf_bench a script notes that it was asked to time something.
static bool wfs_test_holds(const char* work)
{
    static const struct
    {
        WfsDriver which;
        const char* settings; // the corpus and the flag in the manifest
        uint32_t kind;        // of wfs_test_kinds
        bool timed;
    } cases[] = {
        { WFS_DRIVER_CC, "sqlite3 -", 0u, true },
        { WFS_DRIVER_CC, "sqlite3 -", 1u, false },
        { WFS_DRIVER_CC, "sqlite3 -", 4u, false },
        { WFS_DRIVER_OPT, "sqlite3 -O2", 1u, true },
        { WFS_DRIVER_OPT, "sqlite3 -O2", 0u, false },
        { WFS_DRIVER_OPT, "sqlite3 -O2", 3u, false },
        { WFS_DRIVER_OPT, "sqlite3 -O2", 6u, false },
        { WFS_DRIVER_CXX, "headers -", 2u, true },
        { WFS_DRIVER_CXX, "headers -", 5u, false },
        { WFS_DRIVER_CXX, "headers -", 9u, false },
    };
    const char* const directory = wfb_text("%s/hold", work);
    const char* const self = wfb_text("%s/wf_bench", directory);
    bool ok = true;
    for (size_t c = 0u; c < sizeof(cases) / sizeof(cases[0]); c += 1u)
    {
        const char* const only = cases[c].which == WFS_DRIVER_CXX ? BUSTER_WFB_HEADERS : "sqlite3";
        const bool made = wfs_test_drivers(directory, cases[c].which, cases[c].kind, false) &&
                          wfs_shell("cd '%s' && printf '#!/bin/sh\\n: > \"${0%%%%/*}/timed\"\\nexit 1\\n' > wf_bench && chmod +x wf_bench && echo x > wavefront-inputs/x && { echo '%s aaaa bbbb' && %s; } > manifest",
                                    directory, cases[c].settings, wfs_hashes(only)) == 0;
        fflush(NULL);
        const pid_t child = made ? fork() : -1;
        if (child == 0)
        {
            (void)wfb_silence_stderr();
            (void)dup2(2, 1);
            _exit(wfs_hold(directory, self, NULL));
        }
        int status = 0;
        const bool failed = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) != 0;
        const bool timed = access(wfb_text("%s/timed", directory), F_OK) == 0;
        if (!failed || timed != cases[c].timed)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: a hold of %s with %s among its builds %s\n", wfs_driver_names[cases[c].which], wfs_test_kinds[cases[c].kind].what,
                    !failed ? "didn't run or ends well" : timed ? "times it" : "never comes to a cell");
            ok = false;
        }
    }
    return ok;
}

static int wfb_self_test_sweep(void)
{
    static const struct
    {
        const char* what;
        int copies;
        int rounds;
        unsigned head;
        WfsFault fault;
        const char* last;
        double ratio; // 0 where the samples aren't whole
    } cases[] = {
        { "the arms' order alone", 2, 25, 0u, { 0 }, "done", 1.0 },
        { "0.9%", 2, 25, 9u, { 0 }, "done", 1017.0 / 1008.0 },
        { "1.1%", 2, 25, 11u, { 0 }, "done", 1019.0 / 1008.0 },
        { "a clear pass", 2, 13, 7u, { 0 }, "done", 1015.0 / 1008.0 },
        { "too few to bound the median", 2, 12, 0u, { 0 }, "done", 0.0 },
        { "a short even count", 2, 14, 0u, { 0 }, "done", 0.0 },
        { "a short pass near the limit", 2, 23, 8u, { 0 }, "done", 0.0 },
        { "a short failure", 2, 15, 11u, { 0 }, "done", 0.0 },
        { "a short receipt with a different count", 2, 13, 0u, { .kind = 'n' }, "done", 0.0 },
        { "a hole in a short run", 2, 13, 0u, { 'd', { 8, 8 }, { 12, 13 } }, "done", 0.0 },
        { "a copy missing", 1, 25, 0u, { 0 }, "done", 0.0 },
        { "a copy missing in one arm", 2, 25, 0u, { 'd', { 1, 25 }, { 12, 13 } }, "done", 0.0 },
        { "copies nobody asked for", 4, 25, 0u, { 0 }, "done", 0.0 },
        { "a round too few", 2, 24, 0u, { 0 }, "done", 0.0 },
        { "a round too many", 2, 26, 0u, { 0 }, "done", 0.0 },
        { "a round twice and the next one missing", 2, 25, 0u, { 'r', { 8, 8 }, { 0, 15 } }, "done", 0.0 },
        { "a run of the round before", 2, 25, 0u, { 'r', { 8, 8 }, { 13, 13 } }, "done", 0.0 },
        { "a run in the slot before", 2, 25, 0u, { 's', { 8, 8 }, { 13, 13 } }, "done", 0.0 },
        { "a run of the arm before", 2, 25, 0u, { 'a', { 8, 8 }, { 13, 13 } }, "done", 0.0 },
        { "a run of the copy before", 2, 25, 0u, { 'c', { 8, 8 }, { 13, 13 } }, "done", 0.0 },
        { "a run in the other state", 2, 25, 0u, { 't', { 8, 8 }, { 13, 13 } }, "done", 0.0 },
        { "the last run missing", 2, 25, 0u, { 'd', { 25, 25 }, { 15, 15 } }, "done", 0.0 },
        { "a run without its time", 2, 25, 0u, { 'u', { 8, 8 }, { 13, 13 } }, "done", 0.0 },
        { "an error on the stream", 2, 25, 0u, { .kind = 'e' }, "done", 0.0 },
        { "no receipt", 2, 25, 0u, { 0 }, "", 0.0 },
        { "another cell's receipt", 2, 25, 0u, { 0 }, "done again", 0.0 },
        { "a line after the receipt", 2, 25, 0u, { 0 }, "done\nsweep", 0.0 },
    };
    char work[] = "/tmp/wf-bench-sweep.XXXXXX";
    bool ok = mkdtemp(work) != NULL && wfs_shell("mkdir '%s/raw'", work) == 0;
    ok = ok && wfs_test_modes(work);
    cpu_set_t cpus;
    const bool pinned = sched_getaffinity(0, sizeof(cpus), &cpus) == 0 && CPU_ISSET(2, &cpus);
    if (!pinned)
    {
        // A hold times on CPU 2 alone.
        fputs("wf_bench --self-test: CPU 2 isn't there, so no hold was tried\n", stderr);
    }
    ok = ok && (!pinned || wfs_test_holds(work));
    if (!wfs_test_limits())
    {
        fputs("wf_bench --self-test FAIL: --sweep's early stopping bounds\n", stderr);
        ok = false;
    }
    const char* path = wfb_text("%s/samples", work);
    for (size_t i = 0u; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        ok = wfs_test_samples(path, cases[i].copies, cases[i].rounds, cases[i].head, cases[i].fault, cases[i].last);
        FILE* file = ok ? fopen(path, "r") : NULL;
        if (file != NULL && cases[i].fault.kind == 'e')
        {
            fputc('x', file); // which fails, and the stream keeps the error
        }
        const WfsRatio got = wfs_read(file, "done", BUSTER_WFS_COPIES);
        ok = file != NULL && got.read == (cases[i].ratio != 0.0) && fabs(got.ratio - cases[i].ratio) < 0.0001 && got.rounds == (got.read ? cases[i].rounds : 0);
        if (file != NULL)
        {
            fclose(file);
        }
        if (!ok)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: --sweep with %s reads %.4f\n", cases[i].what, got.ratio);
        }
    }
    // wfs_keep_revisions writes one commit and tree per line.
    const char* revisions = wfb_text("%s/revisions", work);
    const char* lines = ok && wfs_test_file(revisions, "a b\nc d\n") ? wfs_revision_lines(work, "id") : NULL;
    if (lines == NULL || strstr(lines, "\nevidence base a b\nevidence head c d\n") == NULL ||
        !wfs_test_file(revisions, "a b\n") || wfs_revision_lines(work, "id") != NULL)
    {
        fputs("wf_bench --self-test FAIL: the evidence needs both revisions and their trees\n", stderr);
        ok = false;
    }
    // The order of work with two corpora: each cell stays the next one until its samples are whole, then lnk at p2640, which is
    // over 1%, comes again until twice the copies are.
    const bool written = ok && wfs_test_file(wfb_text("%s/manifest", work), "shell,lnk - base head\n") && wfs_test_file(wfb_text("%s/owner", work), "me\n");
    const WfsSettings settings = written ? wfs_settings(work) : (WfsSettings){ 0 };
    const WfsFault none = { 0 };
    const WfsFault cut = { 'd', { 25, 25 }, { 15, 15 } };
    // Cold pad zero uses this hold's longest cell. Later pads use their own corpus at pad zero.
    const WfsCell cold = { .pad = 0u, .corpus = 1u };
    bool ordered = written && wfs_budget_ns(work, &settings, cold, UINT64_C(987654321)) == 987654321.0;
    for (uint32_t i = 0u; ordered && i < 2u * BUSTER_WFS_PADS; i += 1u)
    {
        const WfsCell cell = { .pad = i / 2u, .corpus = i % 2u };
        const char* samples = wfb_text("%s/raw/%s.raw", work, wfs_name(&settings, cell));
        const char* receipt = wfs_receipt(&settings, cell);
        const unsigned head = i == 11u ? 11u : i == 1u ? 6u : 0u;
        ordered = wfs_test_next(work, &settings, cell) && wfs_test_samples(samples, BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS, head, cut, receipt) && wfs_test_next(work, &settings, cell) &&
                  wfs_test_samples(samples, BUSTER_WFS_COPIES, i == 0u ? 13 : BUSTER_WFS_ROUNDS, head, none, receipt);
    }
    const WfsCell over = { .pad = 5u, .corpus = 1u, .again = true };
    const char* retest = ordered ? wfb_text("%s/raw/%s.raw", work, wfs_name(&settings, over)) : "";
    const char* receipt = ordered ? wfs_receipt(&settings, over) : "";
    ordered = ordered && wfs_test_next(work, &settings, over);
    // Budget all rounds after a short first pad, and twice the copies for the retest.
    ordered = ordered && wfs_budget_ns(work, &settings, (WfsCell){ .pad = 1u }, 1u) == 27 * 16 * (1008 + 250);
    ordered = ordered && wfs_budget_ns(work, &settings, (WfsCell){ .pad = 3u, .corpus = 1u }, 1u) == 27 * 16 * (1008 + 250 + 3);
    ordered = ordered && wfs_budget_ns(work, &settings, over, 1u) == 27 * 32 * (1008 + 250 + 5.5);
    ordered = ordered && wfs_test_samples(retest, BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS, 0u, none, receipt) && wfs_test_next(work, &settings, over);
    ordered = ordered && wfs_test_samples(retest, BUSTER_WFS_COPIES_AGAIN, BUSTER_WFS_MEDIAN, 0u, none, receipt) && wfs_test_next(work, &settings, over);
    ordered = ordered && wfs_test_samples(retest, BUSTER_WFS_COPIES_AGAIN, BUSTER_WFS_ROUNDS, 0u, cut, receipt) && wfs_test_next(work, &settings, over);
    ordered = ordered && wfs_test_samples(retest, BUSTER_WFS_COPIES_AGAIN, BUSTER_WFS_ROUNDS, 0u, none, receipt) && !wfs_next(work, &settings, 0u).left && wfs_left(work, &settings) == 0.0;
    if (ok && !ordered)
    {
        fputs("wf_bench --self-test FAIL: --sweep's order of work\n", stderr);
    }
    // The same head and owner with another base: another directory on the 9700X, where none of these samples count.
    bool apart = ordered && wfs_test_file(wfb_text("%s/manifest", work), "shell,lnk - other head\n");
    const WfsSettings other = apart ? wfs_settings(work) : (WfsSettings){ 0 };
    apart = apart && strcmp(wfs_remote(work, "sweep", settings.identity), wfs_remote(work, "sweep", other.identity)) != 0 && wfs_test_next(work, &other, (WfsCell){ 0 });
    if (ordered && !apart)
    {
        fputs("wf_bench --self-test FAIL: --sweep takes another sweep's samples\n", stderr);
    }
    // Revision-specific buster-opt flags (#5965): a valid #5964..#5965 drivers.flags without buster-opt uses the
    // legacy -enable-ipra fallback; a #5965+ drivers.flags uses its own line; missing/unreadable, empty, partial,
    // duplicate or malformed files are rejected rather than silently falling back.
    static const struct
    {
        const char* name;
        const char* text; // NULL tests an absent drivers.flags file
        bool expect_ok;
        bool expect_legacy;
        const char* expect_compile;
        const char* expect_link;
    } flag_cases[] = {
        { "legacy #5964..#5965", "buster-cc compile -O3 -mllvm -enable-ipra -fno-pie\nbuster-cc link -static -Wl,-e,wf_cc_start\n", true, true, BUSTER_WF_OPT_LEGACY_COMPILE, "-static -Wl,-e,wf_cc_start" },
        { "new #5965+", "buster-cc compile -O3 -mllvm -enable-ipra -fno-pie\nbuster-cc link -static\nbuster-opt compile -O3 -fno-strict-aliasing -Wall -Wextra -Werror -fno-pie\nbuster-opt link -static -Wl,-e,wf_cc_start\n", true, false, "-O3 -fno-strict-aliasing -Wall -Wextra -Werror -fno-pie", "-static -Wl,-e,wf_cc_start" },
        { "missing file", NULL, false, false, "", "" },
        { "empty buster-opt compile", "buster-cc compile -O3\nbuster-cc link -static\nbuster-opt compile \nbuster-opt link -static\n", false, false, "", "" },
        { "partial buster-opt", "buster-cc compile -O3\nbuster-cc link -static\nbuster-opt compile -O3 -fno-pie\n", false, false, "", "" },
        { "duplicate buster-opt", "buster-cc compile -O3\nbuster-cc link -static\nbuster-opt compile -O3\nbuster-opt compile -O2\nbuster-opt link -static\n", false, false, "", "" },
        { "malformed kind", "buster-cc compile -O3\nbuster-cc link -static\nbuster-opt badkind -O3\n", false, false, "", "" },
    };
    bool flags_ok = apart;
    for (size_t i = 0u; flags_ok && i < sizeof(flag_cases) / sizeof(flag_cases[0]); i += 1u)
    {
        const char* const path = wfb_text("%s/flags-%zu.txt", work, i);
        const bool staged = flag_cases[i].text == NULL || wfs_test_file(path, flag_cases[i].text);
        char got_compile[2048];
        char got_link[2048];
        bool got_legacy = false;
        const bool resolved = staged && wf_driver_flags_resolve(path, "buster-opt", true, got_compile, sizeof(got_compile), got_link, sizeof(got_link), &got_legacy);
        flags_ok = staged && resolved == flag_cases[i].expect_ok && got_legacy == flag_cases[i].expect_legacy &&
                   (!flag_cases[i].expect_ok || (strcmp(got_compile, flag_cases[i].expect_compile) == 0 && strcmp(got_link, flag_cases[i].expect_link) == 0));
        if (!flags_ok)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: --sweep per-revision buster-opt flags (%s)\n", flag_cases[i].name);
        }
    }
    if (!wfs_test_corpus_hash())
    {
        fputs("wf_bench --self-test FAIL: corpus SHA-256 differs from the object record's\n", stderr);
        ok = false;
    }
    if (ok && !wfl_test(work))
    {
        fputs("wf_bench --self-test FAIL: the line for the 9700X\n", stderr);
        ok = false;
    }
    if (!wfs_clock_key("0123456789abcdef.0000000a", false) || !wfs_clock_key("0123456789abcdef.00000000", true) || wfs_clock_key("0123456789abcdef.00000000", false) ||
        wfs_clock_key("0123456789abcdef.00000001", true) || wfs_clock_key("0123456789abcdef.0000000", false) || wfs_clock_key("0123456789abcdef.00000001\n", false) ||
        wfs_clock_key("0123456789abcdef/00000001", false) || wfs_clock_key("0123456789abcdef.0000000g", false))
    {
        fputs("wf_bench --self-test FAIL: --sweep clock key\n", stderr);
        ok = false;
    }
    ok = ok && ordered && apart && flags_ok;
    (void)wfs_shell("rm -rf '%s'", work);
    printf("wf_bench --self-test: --sweep %s (%zu sets of samples: the arms' order cancels, and those that aren't whole or have another receipt don't count; the order of work, "
           "with a retest cut short; 13 kinds of drivers pass only as what their timed copies are, and a hold with a wrong one times nothing; two bases of one head stay apart; the line for the 9700X: the shortest first and the oldest every fourth turn, whoever's request is granted; controllers and servers that end or are stopped; %zu per-revision buster-opt flag cases)\n",
           ok ? "PASS" : "FAIL", sizeof(cases) / sizeof(cases[0]), sizeof(flag_cases) / sizeof(flag_cases[0]));
    return ok ? 0 : 1;
}

static int wfs_main(const char* self, int count, char** arguments)
{
    int result = 2;
    const bool clocks = count >= 2 && strcmp(arguments[0], "--clocks") == 0 && (strcmp(arguments[1], "send") == 0 || strcmp(arguments[1], "run") == 0);
    if (clocks)
    {
        arguments += 1;
        count -= 1;
    }
    const char* step = count > 0 ? arguments[0] : "";
    if (strcmp(step, "build") == 0 && (count == 3 || count == 4))
    {
        result = wfs_build(arguments[1], arguments[2], count == 4 ? arguments[3] : "HEAD");
    }
    else if (strcmp(step, "send") == 0 && count == 5)
    {
        result = wfs_send(arguments[1], arguments[2], arguments[3], arguments[4], clocks);
    }
    else if (strcmp(step, "report") == 0 && count == 2)
    {
        result = wfs_report(arguments[1]);
    }
    else if (strcmp(step, "run") == 0 && count == 2)
    {
        result = wfs_run(arguments[1], self, clocks);
    }
    else if (strcmp(step, "hold") == 0 && count == 2)
    {
        result = wfs_hold(arguments[1], self, NULL);
    }
    else if (count == 3 && wfs_clock_key(step, false) && strcmp(arguments[1], "hold") == 0)
    {
        result = wfs_hold(arguments[2], self, step);
    }
    else if (strcmp(step, "superseded") == 0 && count == 4 && wfs_clock_key(arguments[3], true))
    {
        // A dated observation by the submitter. No update to any file, controller, queue or verdict.
        const uint64_t now = wfb_now_ns();
        const WfsSettings settings = wfs_settings(wfs_plain(arguments[1]));
        if (strcmp(arguments[2], settings.identity) == 0)
        {
            wfs_clock(&settings, arguments[3], "superseded", now, now, 0u, 0);
            result = 0;
        }
        else
        {
            fputs("sweep: the supersession names a different manifest\n", stderr);
        }
    }
    else if (strcmp(step, "time") == 0 && count == 2)
    {
        // Internal to a hold. Only this invocation passes a completion receipt to the paired runner.
        result = wfb_corpora_main(self, false, arguments[1]);
    }
    else
    {
        fputs("usage: wf_bench --sweep build DIR INPUTS [REV] | [--clocks] send DIR OWNER TITLE LINK | report DIR | superseded DIR MANIFEST RUN\n", stderr);
    }
    return result;
}
