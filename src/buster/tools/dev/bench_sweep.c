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
// BUSTER_SWEEP_CORPORA names the corpora (sqlite3,shell; tools/dev/bench_corpora.c has the others), BUSTER_SWEEP_DRIVER and
// BUSTER_SWEEP_BASE_DRIVER the head and base drivers (buster-cc, buster-opt, or buster-cxx, whose one corpus is a unit with
// libstdc++'s headers), BUSTER_SWEEP_FLAG and BUSTER_SWEEP_BASE_FLAG their optimization flags (buster-opt defaults to -O2),
// and BUSTER_SWEEP_BASE another base revision. BUSTER_SWEEP_HOST, BUSTER_SWEEP_LOCK and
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
#define BUSTER_WFS_MANIFEST_TAG "sweep-v2"
#define BUSTER_WFS_ORDER_ALT BUSTER_WFB_SWEEP_ORDER_ALT

typedef enum WfsOrder WfsOrder;
enum WfsOrder
{
    WFS_ORDER_NONE = 0,
    WFS_ORDER_FIXED,
    WFS_ORDER_ALTERNATING,
};

typedef enum WfsDriver WfsDriver;
enum WfsDriver
{
    WFS_DRIVER_CC,
    WFS_DRIVER_OPT,
    WFS_DRIVER_CXX,
    WFS_DRIVERS,
};

typedef enum WfsMode WfsMode;
enum WfsMode
{
    WFS_MODE_CC,
    WFS_MODE_OPT_O0,
    WFS_MODE_OPT_OPT,
    WFS_MODE_CXX,
    WFS_MODES,
};

typedef struct WfsSide WfsSide;
struct WfsSide
{
    WfsDriver driver;
    char* flag; // "" when none, or "-O0", "-O2", etc.
};

static const char* const wfs_driver_names[WFS_DRIVERS] = {
    "buster-cc",
    "buster-opt",
    "buster-cxx",
};
static const char* const wfs_driver_units[WFS_DRIVERS] = {
    "$rev_cc",
    "$rev_opt",
    "$rev_cxx",
}; // BUSTER_REVISION_PLACES knows where

static const char* const wfs_pads[BUSTER_WFS_PADS] = { "0", "528", "1056", "1584", "2112", "2640", "3168", "3696" };
static const char* const wfs_labels[BUSTER_WFS_ARMS] = { "main", "head", "head-again", "main-again" };

typedef struct WfsRatio WfsRatio;
struct WfsRatio
{
    double ratio;    // the head's copies' mean over the main's
    double control;  // main-again's over main's
    double spread;   // the main copies' slowest over their fastest, less one
    double round_ns; // mean time for a complete round, including the runs after another copy
    int rounds;
    WfsOrder order;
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
// Verify warm-up (round zero) and rounds 1..rounds follow the alternating-sets schedule and predecessor chain, then
// take only the second run of each copy. A retest always takes all 25 rounds.
static bool wfs_pair_clear(const WfbPairConfig* config, const char* const* labels, int arms, const WfbPairSample* samples, int rounds)
{
    bool eligible = wfs_checkpoint(rounds) && config->reps == BUSTER_WFS_ROUNDS && config->repeat == 2 && config->copies == BUSTER_WFS_COPIES && arms == (int)BUSTER_WFS_ARMS;
    for (uint32_t arm = 0u; eligible && arm < BUSTER_WFS_ARMS; arm += 1u)
    {
        eligible = strcmp(labels[arm], wfs_labels[arm]) == 0;
    }
    WfsSamples seen;
    const uint32_t units = BUSTER_WFS_ARMS * BUSTER_WFS_COPIES;
    const uint32_t slots = 2u * units;
    uint32_t prev = units - 1u;
    for (int r = 0; eligible && r <= rounds; r += 1)
    {
        for (uint32_t slot = 0u; eligible && slot < slots; slot += 1u)
        {
            const uint32_t unit = wfb_pair_order_sweep(slot, 2u, true);
            const WfbPairSample* const sample = &samples[(uint32_t)r * slots + slot];
            eligible = sample->arm == unit && sample->prev == prev && sample->round == (uint32_t)r && sample->wall_ns != 0u;
            if (eligible && r > 0 && (slot & 1u) != 0u)
            {
                seen.self[unit % BUSTER_WFS_ARMS][unit / BUSTER_WFS_ARMS][r - 1] = sample->wall_ns;
            }
            prev = unit;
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

// The manifest's first line: the corpora, both sides' drivers and flags, and the two revisions.
typedef struct WfsSettings WfsSettings;
struct WfsSettings
{
    char* corpora[BUSTER_WFS_CORPORA];
    uint32_t corpus_count;
    char* only;
    WfsSide sides[2]; // 0 is base, 1 is head
    bool legacy;      // true for the legacy 4-word single-program manifest format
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
// When `allow_same` is true (different programs or optimization levels), one revision is allowed.
static void wfs_change_ex(const char* revision, const char* other, bool allow_same, char** base, char** head)
{
    *head = wfb_corpora_ask(wfb_text("git rev-parse --verify --quiet '%s^{commit}'", wfs_plain(revision)));
    *base = wfb_corpora_ask(wfb_text("git rev-parse --verify --quiet \"$(git merge-base '%s' '%s')^{commit}\"", wfs_plain(wfb_corpora_setting(other, "origin/main")), revision));
    if ((*head)[0] == '\0' || (*base)[0] == '\0' || (!allow_same && strcmp(*head, *base) == 0))
    {
        wfb_corpora_die("no change to time: %s is '%s', its base '%s'", revision, *head, *base);
    }
}

static void wfs_change(const char* revision, const char* other, char** base, char** head)
{
    wfs_change_ex(revision, other, false, base, head);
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

static bool wfs_parse_driver(const char* name, WfsDriver* out)
{
    bool found = false;
    for (uint32_t i = 0u; i < WFS_DRIVERS; i += 1u)
    {
        if (strcmp(name, wfs_driver_names[i]) == 0)
        {
            *out = (WfsDriver)i;
            found = true;
        }
    }
    return found;
}

static bool wfs_opt_flag_ok(const char* flag)
{
    static const char* const allowed[] = {
        "-O0",
        "-O",
        "-O1",
        "-O2",
        "-O3",
        "-Os",
        "-Oz",
        "-Og",
    };
    bool ok = false;
    for (size_t i = 0u; i < sizeof(allowed) / sizeof(allowed[0]); i += 1u)
    {
        ok = ok || strcmp(flag, allowed[i]) == 0;
    }
    return ok;
}

static bool wfs_side_flag_ok(WfsDriver driver, const char* flag)
{
    bool ok = false;
    if (driver == WFS_DRIVER_CC)
    {
        ok = flag[0] == '\0' || strcmp(flag, "-O0") == 0;
    }
    else if (driver == WFS_DRIVER_OPT)
    {
        ok = wfs_opt_flag_ok(flag);
    }
    else if (driver == WFS_DRIVER_CXX)
    {
        ok = flag[0] == '\0';
    }
    return ok;
}

static const char* wfs_side_level(const WfsSide* side)
{
    const char* level = "";
    if (side->driver == WFS_DRIVER_CC)
    {
        level = "-O0";
    }
    else if (side->driver == WFS_DRIVER_OPT)
    {
        level = strcmp(side->flag, "-O") == 0 ? "-O1" : side->flag;
    }
    return level;
}

static bool wfs_side_label_buf(char* out, size_t cap, const WfsSide* side)
{
    const char* const name = wfs_driver_names[side->driver];
    const char* const level = wfs_side_level(side);
    const int n = level[0] != '\0' ? snprintf(out, cap, "%s %s", name, level) : snprintf(out, cap, "%s", name);
    return n > 0 && (size_t)n < cap;
}

static const char* wfs_side_label(const WfsSide* side)
{
    char buf[128];
    if (!wfs_side_label_buf(buf, sizeof(buf), side))
    {
        wfb_corpora_die("side label too long");
    }
    return wfb_text("%s", buf);
}

static WfsMode wfs_side_mode(const WfsSide* side)
{
    WfsMode mode = WFS_MODE_CC;
    if (side->driver == WFS_DRIVER_OPT)
    {
        mode = strcmp(side->flag, "-O0") == 0 ? WFS_MODE_OPT_O0 : WFS_MODE_OPT_OPT;
    }
    else if (side->driver == WFS_DRIVER_CXX)
    {
        mode = WFS_MODE_CXX;
    }
    return mode;
}

static const WfbHotSet* wfs_side_hot(const WfsSide* side)
{
    return side->driver == WFS_DRIVER_OPT ? &wfb_hot_optimizer : side->driver == WFS_DRIVER_CXX ? &wfb_hot_cxx : &wfb_hot_driver;
}

static bool wfs_side_same(const WfsSide* a, const WfsSide* b)
{
    return a->driver == b->driver && strcmp(wfs_side_level(a), wfs_side_level(b)) == 0;
}

static bool wfs_is_legacy_sides(const WfsSide sides[2], const char* base, const char* head)
{
    return strcmp(base, head) != 0 && sides[0].driver == sides[1].driver && strcmp(sides[0].flag, sides[1].flag) == 0 &&
           ((sides[0].driver == WFS_DRIVER_CC && sides[0].flag[0] == '\0') ||
            (sides[0].driver == WFS_DRIVER_OPT && strcmp(sides[0].flag, "-O2") == 0) ||
            (sides[0].driver == WFS_DRIVER_CXX && sides[0].flag[0] == '\0'));
}

static bool wfs_is_pr_evidence(const WfsSettings* settings)
{
    return settings->legacy && strcmp(settings->base, settings->head) != 0 && wfs_side_same(&settings->sides[0], &settings->sides[1]);
}

// The driver of side SIDE (0 = base, 1 = head).
static WfsDriver wfs_driver_of(const WfsSettings* settings, uint32_t side)
{
    return settings->sides[side < 2u ? side : 1u].driver;
}

static const char* wfs_corpora(const char* names);

static WfsSettings wfs_settings(const char* directory)
{
    char* const manifest_path = wfb_text("%s/manifest", directory);
    FILE* file = fopen(manifest_path, "r");
    free(manifest_path);
    char line[1024] = "";
    char only[512] = "";
    char base[64] = "";
    char head[64] = "";
    char* const hash_cmd = wfb_text("sha256sum < '%s/manifest' | cut -c1-16", directory);
    char* identity = wfb_corpora_ask(hash_cmd);
    free(hash_cmd);
    const bool got_line = file != NULL && fgets(line, sizeof(line), file) != NULL && strlen(identity) == 16u;
    if (file != NULL)
    {
        fclose(file);
    }
    if (!got_line)
    {
        wfb_corpora_die("%s has no manifest: run --sweep build first", directory);
    }
    WfsSide sides[2] = { 0 };
    bool legacy = false;
    const size_t tag_len = strlen(BUSTER_WFS_MANIFEST_TAG);
    if (strncmp(line, BUSTER_WFS_MANIFEST_TAG, tag_len) == 0 && (line[tag_len] == ' ' || line[tag_len] == '\t' || line[tag_len] == '\n' || line[tag_len] == '\0'))
    {
        char d0[64] = "";
        char f0[64] = "";
        char d1[64] = "";
        char f1[64] = "";
        char extra[2] = "";
        if (sscanf(line + tag_len, "%511s %63s %63s %63s %63s %63s %63s %1s", only, d0, f0, d1, f1, base, head, extra) != 7 ||
            !wfs_parse_driver(d0, &sides[0].driver) || !wfs_parse_driver(d1, &sides[1].driver))
        {
            wfb_corpora_die("%s has a malformed %s manifest", directory, BUSTER_WFS_MANIFEST_TAG);
        }
        sides[0].flag = wfb_text("%s", strcmp(f0, "-") == 0 ? "" : f0);
        sides[1].flag = wfb_text("%s", strcmp(f1, "-") == 0 ? "" : f1);
        if (!wfs_side_flag_ok(sides[0].driver, sides[0].flag) || !wfs_side_flag_ok(sides[1].driver, sides[1].flag) ||
            (sides[0].driver == WFS_DRIVER_CXX) != (sides[1].driver == WFS_DRIVER_CXX) ||
            (sides[0].driver == WFS_DRIVER_CXX) != (strcmp(only, BUSTER_WFB_HEADERS) == 0) ||
            (strcmp(base, head) == 0 && wfs_side_same(&sides[0], &sides[1])))
        {
            wfb_corpora_die("%s has invalid %s manifest settings", directory, BUSTER_WFS_MANIFEST_TAG);
        }
        (void)wfs_corpora(only);
    }
    else
    {
        char flag[64] = "";
        char extra[2] = "";
        if (sscanf(line, "%511s %63s %63s %63s %1s", only, flag, base, head, extra) != 4)
        {
            wfb_corpora_die("%s has no manifest: run --sweep build first", directory);
        }
        const char* const clean = strcmp(flag, "-") == 0 ? "" : flag;
        const WfsDriver driver = strcmp(only, BUSTER_WFB_HEADERS) == 0 ? WFS_DRIVER_CXX : clean[0] != '\0' ? WFS_DRIVER_OPT : WFS_DRIVER_CC;
        sides[0] = (WfsSide){
            .driver = driver,
            .flag = wfb_text("%s", clean),
        };
        sides[1] = (WfsSide){
            .driver = driver,
            .flag = wfb_text("%s", clean),
        };
        legacy = true;
    }
    WfsSettings settings = {
        .only = wfb_text("%s", only),
        .sides = {
            sides[0],
            sides[1],
        },
        .legacy = legacy,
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

static void wfs_settings_free(WfsSettings* settings)
{
    if (settings != NULL)
    {
        free(settings->only);
        free(settings->sides[0].flag);
        free(settings->sides[1].flag);
        free(settings->base);
        free(settings->head);
        free(settings->identity);
        for (uint32_t i = 0u; i < settings->corpus_count; i += 1u)
        {
            free(settings->corpora[i]);
        }
        memset(settings, 0, sizeof(*settings));
    }
}

static int wfs_copies(WfsCell cell)
{
    return cell.again ? BUSTER_WFS_COPIES_AGAIN : BUSTER_WFS_COPIES;
}

static bool wfs_name_buf(char* out, size_t cap, const WfsSettings* settings, WfsCell cell)
{
    const int n = snprintf(out, cap, "p%s-%s%s", wfs_pads[cell.pad], settings->corpora[cell.corpus], cell.again ? "-again" : "");
    return n > 0 && (size_t)n < cap;
}

static const char* wfs_name(const WfsSettings* settings, WfsCell cell)
{
    char buf[256];
    if (!wfs_name_buf(buf, sizeof(buf), settings, cell))
    {
        wfb_corpora_die("cell name too long");
    }
    return wfb_text("%s", buf);
}

// The legacy receipt prefix without an order token (for reading both archived legacy receipts and new receipts).
static bool wfs_receipt_base_buf(char* out, size_t cap, const WfsSettings* settings, WfsCell cell)
{
    char name[256];
    const bool named = wfs_name_buf(name, sizeof(name), settings, cell);
    const int n = named ? snprintf(out, cap, "complete sweep=%s cell=%s copies=%d", settings->identity, name, wfs_copies(cell)) : -1;
    return named && n > 0 && (size_t)n < cap;
}

// The pair runner adds its actual round count and writes this last, only on success.
static bool wfs_receipt_buf(char* out, size_t cap, const WfsSettings* settings, WfsCell cell)
{
    char base[512];
    const bool has_base = wfs_receipt_base_buf(base, sizeof(base), settings, cell);
    const int n = has_base ? snprintf(out, cap, "%s order=%s", base, BUSTER_WFS_ORDER_ALT) : -1;
    return has_base && n > 0 && (size_t)n < cap;
}

static const char* wfs_receipt(const WfsSettings* settings, WfsCell cell)
{
    char buf[512];
    if (!wfs_receipt_buf(buf, sizeof(buf), settings, cell))
    {
        wfb_corpora_die("sweep receipt too long");
    }
    return wfb_text("%s", buf);
}

// Reads one newline-terminated line into a bounded buffer, stripping '\n'.
// Returns 1 on a valid line, 0 on clean EOF, -1 on I/O error, embedded NUL, missing '\n', or line >= cap.
static int wfs_read_line(FILE* file, char* buf, size_t cap, size_t* out_len)
{
    int status = -1;
    size_t len = 0u;
    if (file != NULL && buf != NULL && cap > 1u)
    {
        int ch = fgetc(file);
        if (ch == EOF)
        {
            status = ferror(file) == 0 ? 0 : -1;
        }
        else
        {
            bool saw_nl = false;
            bool bad = false;
            while (ch != EOF && !saw_nl && !bad)
            {
                if (ch == '\0')
                {
                    bad = true;
                }
                else if (ch == '\n')
                {
                    saw_nl = true;
                }
                else if (len + 1u < cap)
                {
                    buf[len] = (char)ch;
                    len += 1u;
                }
                else
                {
                    bad = true;
                }
                if (!saw_nl && !bad)
                {
                    ch = fgetc(file);
                }
            }
            if (!bad && saw_nl && ferror(file) == 0)
            {
                buf[len] = '\0';
                status = 1;
            }
        }
    }
    if (out_len != NULL)
    {
        *out_len = status == 1 ? len : 0u;
    }
    return status;
}

// The ratio of samples that are whole: each round's runs in the order declared by the closing receipt, validated
// strictly against the actual arm/copy sequence. Legacy receipts without an order token require fixed order (every
// set main, head, head-again, main-again); new receipts carry `order=alternating-sets` and require even sets in
// fixed order, odd sets as head-again, main-again, main, head, and exact first/warmup/sample predecessor chains.
// Unknown or malformed order tokens, embedded NULs, overlong lines, and out-of-range/signed numeric fields fail closed.
static WfsRatio wfs_read(FILE* file, const char* receipt, int copies)
{
    WfsSamples samples_fixed;
    WfsSamples samples_alt;
    const bool copies_ok = copies == BUSTER_WFS_COPIES || copies == BUSTER_WFS_COPIES_AGAIN;
    const int units = copies_ok ? (int)BUSTER_WFS_ARMS * copies : 0;
    const int slots = 2 * units;
    bool expected = copies_ok && file != NULL && receipt != NULL && receipt[0] != '\0';
    bool complete = false;
    bool match_fixed = true;
    bool match_alt = true;
    bool first_alt_ok = true;
    bool warmup_alt_ok = true;
    int first_count = 0;
    int warmup_count = 0;
    int count = 0;
    int rounds = 0;
    WfsOrder order = WFS_ORDER_NONE;
    double elapsed = 0.0;
    char line[1024];
    size_t line_len = 0u;
    int lr = 0;
    while (expected && (lr = wfs_read_line(file, line, sizeof(line), &line_len)) == 1)
    {
        if (complete || line_len == 0u)
        {
            expected = false;
        }
        else if (strncmp(line, "sample ", 7u) == 0)
        {
            char* toks[16];
            const int nt = wfb_split_spaces(line, toks, 16);
            uint32_t round = 0u;
            uint32_t slot = 0u;
            uint32_t copy = 0u;
            uint32_t prev_copy = 0u;
            uint64_t wall_ns = 0u;
            long faults = 0;
            long rss_kb = 0;
            const char* v_round = NULL;
            const char* v_slot = NULL;
            const char* v_label = NULL;
            const char* v_prev = NULL;
            const char* v_state = NULL;
            const char* v_wall = NULL;
            const char* v_faults = NULL;
            const char* v_rss = NULL;
            const char* v_copy = NULL;
            const char* v_prev_copy = NULL;
            const bool fields_ok = nt >= 10 && strcmp(toks[0], "sample") == 0 &&
                                   wfb_parse_kv(toks[1], "round", &v_round) && wfb_parse_u32_exact(v_round, &round) &&
                                   wfb_parse_kv(toks[2], "slot", &v_slot) && wfb_parse_u32_exact(v_slot, &slot) &&
                                   wfb_parse_kv(toks[3], "label", &v_label) && wfb_parse_kv(toks[4], "prev", &v_prev) &&
                                   wfb_parse_kv(toks[5], "state", &v_state) &&
                                   wfb_parse_kv(toks[6], "wall_ns", &v_wall) && wfb_parse_u64_exact(v_wall, &wall_ns) &&
                                   wfb_parse_kv(toks[7], "faults", &v_faults) && wfb_parse_nonneg_long_exact(v_faults, &faults) &&
                                   wfb_parse_kv(toks[8], "rss_kb", &v_rss) && wfb_parse_nonneg_long_exact(v_rss, &rss_kb) &&
                                   wfb_parse_kv(toks[9], "copy", &v_copy) && wfb_parse_u32_exact(v_copy, &copy);
            const bool prev_copy_ok = nt == 11 && fields_ok && wfb_parse_kv(toks[10], "prev_copy", &v_prev_copy) && wfb_parse_u32_exact(v_prev_copy, &prev_copy);
            const bool self = count % 2 != 0;
            const bool base_ok = fields_ok && (nt == 10 || prev_copy_ok) && count < BUSTER_WFS_ROUNDS * slots &&
                                 round == (uint32_t)(count / slots + 1) && slot == (uint32_t)(count % slots) &&
                                 copy == slot / 2u / BUSTER_WFS_ARMS && wall_ns != 0u &&
                                 strcmp(v_state, self ? "self" : "other") == 0;
            const uint32_t unit_fixed = base_ok ? wfb_pair_order_sweep(slot, 2u, false) : 0u;
            const uint32_t arm_fixed = unit_fixed % BUSTER_WFS_ARMS;
            const bool is_fixed = base_ok && strcmp(v_label, wfs_labels[arm_fixed]) == 0;
            const uint32_t unit_alt = base_ok ? wfb_pair_order_sweep(slot, 2u, true) : 0u;
            const uint32_t prev_slot_alt = base_ok ? (slot == 0u ? (uint32_t)(slots - 1) : slot - 1u) : 0u;
            const uint32_t prev_unit_alt = base_ok ? wfb_pair_order_sweep(prev_slot_alt, 2u, true) : 0u;
            const uint32_t arm_alt = unit_alt % BUSTER_WFS_ARMS;
            const bool is_alt = base_ok && prev_copy_ok && strcmp(v_label, wfs_labels[arm_alt]) == 0 &&
                                strcmp(v_prev, wfs_labels[prev_unit_alt % BUSTER_WFS_ARMS]) == 0 &&
                                prev_copy == prev_unit_alt / BUSTER_WFS_ARMS;
            match_fixed = match_fixed && is_fixed;
            match_alt = match_alt && is_alt;
            expected = match_fixed || match_alt;
            if (match_fixed && self)
            {
                samples_fixed.self[arm_fixed][copy][round - 1u] = wall_ns;
            }
            if (match_alt && self)
            {
                samples_alt.self[arm_alt][copy][round - 1u] = wall_ns;
            }
            elapsed += (double)wall_ns;
            count += 1;
        }
        else if (count == 0 && strncmp(line, "first ", 6u) == 0)
        {
            if (first_count < units)
            {
                char* toks[8];
                const int nt = wfb_split_spaces(line, toks, 8);
                uint64_t wall_ns = 0u;
                long faults = 0;
                uint32_t copy = 0u;
                const char* v_label = NULL;
                const char* v_wall = NULL;
                const char* v_faults = NULL;
                const char* v_copy = NULL;
                const bool ok_first = warmup_count == 0 && nt == 5 && strcmp(toks[0], "first") == 0 &&
                                      wfb_parse_kv(toks[1], "label", &v_label) &&
                                      wfb_parse_kv(toks[2], "wall_ns", &v_wall) && wfb_parse_u64_exact(v_wall, &wall_ns) && wall_ns != 0u &&
                                      wfb_parse_kv(toks[3], "faults", &v_faults) && wfb_parse_nonneg_long_exact(v_faults, &faults) &&
                                      wfb_parse_kv(toks[4], "copy", &v_copy) && wfb_parse_u32_exact(v_copy, &copy) &&
                                      copy == (uint32_t)first_count / BUSTER_WFS_ARMS &&
                                      strcmp(v_label, wfs_labels[(uint32_t)first_count % BUSTER_WFS_ARMS]) == 0;
                first_alt_ok = first_alt_ok && ok_first;
                first_count += 1;
            }
            else
            {
                first_alt_ok = false;
            }
        }
        else if (count == 0 && strncmp(line, "warmup ", 7u) == 0)
        {
            if (warmup_count < slots)
            {
                char* toks[16];
                const int nt = wfb_split_spaces(line, toks, 16);
                uint32_t round = 0u;
                uint32_t slot = 0u;
                uint32_t copy = 0u;
                uint32_t prev_copy = 0u;
                uint64_t wall_ns = 0u;
                long faults = 0;
                long rss_kb = 0;
                const char* v_round = NULL;
                const char* v_slot = NULL;
                const char* v_label = NULL;
                const char* v_prev = NULL;
                const char* v_state = NULL;
                const char* v_wall = NULL;
                const char* v_faults = NULL;
                const char* v_rss = NULL;
                const char* v_copy = NULL;
                const char* v_prev_copy = NULL;
                const uint32_t unit_alt = wfb_pair_order_sweep((uint32_t)warmup_count, 2u, true);
                const uint32_t prev_unit_alt = warmup_count == 0 ? (uint32_t)(units - 1) : wfb_pair_order_sweep((uint32_t)(warmup_count - 1), 2u, true);
                const bool self = (warmup_count % 2) != 0;
                const bool ok_warm = nt == 11 && strcmp(toks[0], "warmup") == 0 &&
                                     wfb_parse_kv(toks[1], "round", &v_round) && wfb_parse_u32_exact(v_round, &round) && round == 0u &&
                                     wfb_parse_kv(toks[2], "slot", &v_slot) && wfb_parse_u32_exact(v_slot, &slot) && slot == (uint32_t)warmup_count &&
                                     wfb_parse_kv(toks[3], "label", &v_label) && wfb_parse_kv(toks[4], "prev", &v_prev) &&
                                     wfb_parse_kv(toks[5], "state", &v_state) &&
                                     wfb_parse_kv(toks[6], "wall_ns", &v_wall) && wfb_parse_u64_exact(v_wall, &wall_ns) && wall_ns != 0u &&
                                     wfb_parse_kv(toks[7], "faults", &v_faults) && wfb_parse_nonneg_long_exact(v_faults, &faults) &&
                                     wfb_parse_kv(toks[8], "rss_kb", &v_rss) && wfb_parse_nonneg_long_exact(v_rss, &rss_kb) &&
                                     wfb_parse_kv(toks[9], "copy", &v_copy) && wfb_parse_u32_exact(v_copy, &copy) &&
                                     wfb_parse_kv(toks[10], "prev_copy", &v_prev_copy) && wfb_parse_u32_exact(v_prev_copy, &prev_copy) &&
                                     copy == unit_alt / BUSTER_WFS_ARMS && prev_copy == prev_unit_alt / BUSTER_WFS_ARMS &&
                                     strcmp(v_label, wfs_labels[unit_alt % BUSTER_WFS_ARMS]) == 0 &&
                                     strcmp(v_prev, wfs_labels[prev_unit_alt % BUSTER_WFS_ARMS]) == 0 &&
                                     strcmp(v_state, self ? "self" : "other") == 0;
                warmup_alt_ok = warmup_alt_ok && ok_warm;
                warmup_count += 1;
            }
            else
            {
                warmup_alt_ok = false;
            }
        }
        else
        {
            char last_old[512];
            char last_new[512];
            rounds = count / slots;
            const int size_old = snprintf(last_old, sizeof(last_old), "%s rounds=%d", receipt, rounds);
            const int size_new = snprintf(last_new, sizeof(last_new), "%s order=%s rounds=%d", receipt, BUSTER_WFS_ORDER_ALT, rounds);
            const bool whole_rounds = count > 0 && count == rounds * slots;
            if (whole_rounds && size_old > 0 && size_old < (int)sizeof(last_old) && strcmp(line, last_old) == 0 && match_fixed)
            {
                order = WFS_ORDER_FIXED;
                complete = true;
            }
            else if (whole_rounds && size_new > 0 && size_new < (int)sizeof(last_new) && strcmp(line, last_new) == 0 &&
                     match_alt && first_alt_ok && first_count == units && warmup_alt_ok && warmup_count == slots)
            {
                order = WFS_ORDER_ALTERNATING;
                complete = true;
            }
            expected = complete;
        }
    }
    const WfsSamples* const samples = order == WFS_ORDER_ALTERNATING ? &samples_alt : &samples_fixed;
    // Recompute the bound from the raw times. A short receipt alone never authorizes a pass.
    complete = complete && expected && lr == 0 && order != WFS_ORDER_NONE && ferror(file) == 0 &&
               (rounds == BUSTER_WFS_ROUNDS || (copies == BUSTER_WFS_COPIES && wfs_checkpoint(rounds) && wfs_clear(samples, rounds)));
    double sums[BUSTER_WFS_ARMS] = { 0 };
    double slowest = 0.0;
    double fastest = 0.0;
    for (uint32_t arm = 0u; complete && arm < BUSTER_WFS_ARMS; arm += 1u)
    {
        for (int copy = 0; copy < copies; copy += 1)
        {
            const double median = wfb_median_u64(samples->self[arm][copy], rounds);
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
        .order = complete ? order : WFS_ORDER_NONE,
        .read = complete,
    };
}

static WfsRatio wfs_ratio(const char* directory, const WfsSettings* settings, WfsCell cell)
{
    char name[256];
    char path[4096];
    char receipt[512];
    const bool ready = wfs_name_buf(name, sizeof(name), settings, cell) &&
                       wfs_receipt_base_buf(receipt, sizeof(receipt), settings, cell) &&
                       snprintf(path, sizeof(path), "%s/raw/%s.raw", directory, name) < (int)sizeof(path);
    FILE* const file = ready ? fopen(path, "r") : NULL;
    const WfsRatio ratio = file != NULL ? wfs_read(file, receipt, wfs_copies(cell)) : (WfsRatio){ 0 };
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
            char bad[128];
            snprintf(bad, sizeof(bad), "%s", name);
            free(list);
            wfb_corpora_die("no corpus '%s'", bad);
        }
        count += 1u;
    }
    free(list);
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

// One question to a driver, a unit of its own and what the answer has to be. The timed arguments come first for each mode.
typedef struct WfsAsk WfsAsk;
struct WfsAsk
{
    const char* arguments[10]; // UNIT stands for the unit, OBJECT for what it writes, and FLAG for the side's timed flag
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

static const WfsAsk wfs_asks[WFS_MODES][BUSTER_WFS_ASKS] = {
    // buster-opt writes the same at -O0, so the second question appends -O2: buster-cc makes -O0's code under -O2, too.
    [WFS_MODE_CC] = {
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT", "FLAG" }, .unit = BUSTER_WFS_UNIT, .named = "wf_bench_plain", .not_named = "wf_bench_optimized" },
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT", "FLAG", "-O2" }, .unit = BUSTER_WFS_UNIT, .named = "wf_bench_plain", .not_named = "wf_bench_optimized", .same = true },
    },
    // buster-opt at -O0: the first question uses the exact timed arguments and requires -O0's code. The second appends
    // -O2 and requires optimized code, distinguishing it from buster-cc; the third checks --opt-list on the same object.
    [WFS_MODE_OPT_O0] = {
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT", "FLAG" }, .unit = BUSTER_WFS_UNIT, .named = "wf_bench_plain", .not_named = "wf_bench_optimized" },
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT", "FLAG", "-O2" }, .unit = BUSTER_WFS_UNIT, .named = "wf_bench_optimized", .not_named = "wf_bench_plain" },
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT", "FLAG", "-O2", "--opt-list" }, .unit = BUSTER_WFS_UNIT, .said = "wf_opt_fn: 0 wf_bench_optimized optimized", .same = true },
    },
    // The macro alone could stand over -O0's code. The list says what became of the function, and that it says so of the timed code
    // is only known from the object.
    [WFS_MODE_OPT_OPT] = {
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT", "FLAG" }, .unit = BUSTER_WFS_UNIT, .named = "wf_bench_optimized", .not_named = "wf_bench_plain" },
        { .arguments = { "-w", "-c", "UNIT", "-o", "OBJECT", "FLAG", "--opt-list" }, .unit = BUSTER_WFS_UNIT, .said = "wf_opt_fn: 0 wf_bench_optimized optimized", .same = true },
    },
    // --index prints nothing about a good unit, so a broken one shows that it reads.
    [WFS_MODE_CXX] = {
        { .arguments = { "-std=c++17", "--index", "UNIT" }, .unit = "namespace wf_bench_space { struct mode; }\n" },
        { .arguments = { "-std=c++17", "--index", "UNIT" }, .unit = "namespace wf_bench_space { struct mode;\n", .refused = true },
        { .arguments = { "-std=c++17", "--declarations", "UNIT" }, .unit = "namespace wf_bench_space { struct mode; }\n", .said = "wf_bench_space" },
    },
};

// All bytes of a seekable stream, which end with a NUL that isn't counted. NULL if it can't be sized or reads less
// than the advertised length.
static char* wfs_bytes_stream(FILE* file, size_t* size)
{
    char* bytes = NULL;
    *size = 0u;
    if (file != NULL)
    {
        const bool sized = fseek(file, 0, SEEK_END) == 0;
        const long length = sized ? ftell(file) : -1;
        if (length >= 0 && fseek(file, 0, SEEK_SET) == 0)
        {
            bytes = (char*)malloc((size_t)length + 1u);
            if (bytes != NULL)
            {
                const size_t got = fread(bytes, 1u, (size_t)length, file);
                if (got == (size_t)length && ferror(file) == 0 && fgetc(file) == EOF && ferror(file) == 0)
                {
                    bytes[got] = '\0';
                    *size = got;
                }
                else
                {
                    free(bytes);
                    bytes = NULL;
                }
            }
        }
    }
    return bytes;
}

// All bytes of a file, which end with a NUL that isn't counted. NULL if it can't be read whole.
static char* wfs_bytes(const char* path, size_t* size)
{
    FILE* const file = fopen(path, "rb");
    char* const bytes = wfs_bytes_stream(file, size);
    if (file != NULL)
    {
        fclose(file);
    }
    return bytes;
}

static bool wfs_bytes_have(const char* bytes, size_t size, const char* text)
{
    return bytes != NULL && memmem(bytes, size, text, strlen(text)) != NULL;
}

// Whether the copy COPY of SOURCE on SIDE_NAME answers all questions for SIDE as that driver and level do. It is started
// as the pair runner starts the timed copies, with their argv[0], since a program may choose by its name. ROOM has the
// units and objects.
static bool wfs_copy_shows_mode(const char* room, const char* side_name, const char* source, char* copy, const WfsSide* side)
{
    const WfsMode mode = wfs_side_mode(side);
    const char* const unit = wfb_text("%s/mode.%s", room, side->driver == WFS_DRIVER_CXX ? "cpp" : "c");
    const char* const object = wfb_text("%s/mode.o", room);
    const char* const said = wfb_text("%s/said", room);
    char* last = NULL;
    size_t last_size = 0u;
    bool shown = true;
    for (uint32_t a = 0u; shown && a < BUSTER_WFS_ASKS && wfs_asks[mode][a].unit != NULL; a += 1u)
    {
        const WfsAsk* const ask = &wfs_asks[mode][a];
        WfbWords words = { 0 };
        wfb_word(&words, source);
        for (uint32_t i = 0u; i < sizeof(ask->arguments) / sizeof(ask->arguments[0]) && ask->arguments[i] != NULL; i += 1u)
        {
            if (strcmp(ask->arguments[i], "FLAG") == 0)
            {
                if (side->flag[0] != '\0')
                {
                    wfb_word(&words, side->flag);
                }
            }
            else
            {
                wfb_word(&words, strcmp(ask->arguments[i], "UNIT") == 0 ? unit : strcmp(ask->arguments[i], "OBJECT") == 0 ? object : ask->arguments[i]);
            }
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
        shown = ended && text != NULL && (WEXITSTATUS(status) != 0) == ask->refused && (ask->named == NULL || wfs_bytes_have(bytes, size, ask->named)) &&
                (ask->not_named == NULL || !wfs_bytes_have(bytes, size, ask->not_named)) && (ask->said == NULL || wfs_bytes_have(text, said_size, ask->said)) &&
                (!ask->same || (bytes != NULL && last != NULL && size == last_size && memcmp(bytes, last, size) == 0));
        if (!shown)
        {
            fprintf(stderr, "wf_bench: %s (%s), copied as it is for the timing, isn't %s in the mode that is timed. Its answer to '", side_name, source, wfs_side_label(side));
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

// Whether one side's builds, DIR/SIDE_NAME/pPAD/PROGRAM, answer as SIDE when timed (#7174, #7190).
static bool wfs_side_shows_mode(const char* directory, const char* side_name, const WfsSide* side, const char* program)
{
    char room[] = "/dev/shm/wavefront-bench.XXXXXX"; // as --corpora's, where the timed copies are
    const bool made = mkdtemp(room) != NULL;
    const WfScratch scratch = made ? wf_scratch_watch(room, false) : (WfScratch){ .fd = -1, .watcher = -1 };
    glob_t found = { 0 };
    bool shown = made && glob(wfb_text("%s/%s/p*/%s", directory, side_name, program), 0, NULL, &found) == 0 && found.gl_pathc > 0u;
    if (!shown)
    {
        fprintf(stderr, "wf_bench: %s has no %s for %s, or /dev/shm no room to ask it\n", directory, program, side_name);
    }
    for (size_t i = 0u; shown && i < found.gl_pathc; i += 1u)
    {
        char copy[1][4096];
        const char* const sources[1] = { found.gl_pathv[i] };
        shown = wfb_make_copies(room, sources, 1u, 1u, copy);
        if (shown)
        {
            shown = wfs_copy_shows_mode(room, side_name, sources[0], copy[0], side);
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

// Checks both sides independently so a failure names the offending side (and both sides when swapped).
static bool wfs_shows_modes(const char* directory, const WfsSide sides[2], const char* program)
{
    const bool base_ok = wfs_side_shows_mode(directory, wfs_sides[0], &sides[0], program);
    const bool head_ok = wfs_side_shows_mode(directory, wfs_sides[1], &sides[1], program);
    return base_ok && head_ok;
}

// Same-driver wrapper for bench_builds.c.
static bool wfs_shows_mode(const char* directory, WfsDriver which, const char* program)
{
    const WfsSide sides[2] = {
        {
            .driver = which,
            .flag = (char*)(which == WFS_DRIVER_OPT ? "-O2" : ""),
        },
        {
            .driver = which,
            .flag = (char*)(which == WFS_DRIVER_OPT ? "-O2" : ""),
        },
    };
    return wfs_shows_modes(directory, sides, program);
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

// Checks each side's placements independently with its own hot list. When both sides are the same program, also
// compares base and head at each pad; a function that the change moved is only named.
static void wfs_places_sides(const char* directory, WfsPlaces base_places, WfsPlaces head_places, bool same_program)
{
    wfs_side_places(directory, wfs_sides[0], base_places);
    wfs_side_places(directory, wfs_sides[1], head_places);
    if (same_program)
    {
        const char* paths[2u * BUSTER_WFS_PADS + 1u];
        for (uint32_t i = 0u; i < base_places.count; i += 1u)
        {
            paths[i] = wfb_text("%s/base/p%s/%s", directory, base_places.names[i], base_places.program);
            paths[base_places.count + 1u + i] = wfb_text("%s/head/p%s/%s", directory, head_places.names[i], head_places.program);
        }
        paths[base_places.count] = ":::";
        if (wfb_check_placements_cmd(paths, 2u * base_places.count + 1u, base_places.set, base_places.line_places) != 0)
        {
            printf("the change moved the functions above, so the sides differ in layout too: read all places together, not one\n");
        }
    }
}

// Same-program wrapper shared with --linker.
static void wfs_places(const char* directory, WfsPlaces places)
{
    wfs_places_sides(directory, places, places, true);
}

// Resolves base and head drivers and flags from environment variables, preserving legacy defaults when only
// BUSTER_SWEEP_DRIVER is set.
static void wfs_build_sides(WfsSide sides[2])
{
    const char* const head_driver_env = wfb_corpora_setting("BUSTER_SWEEP_DRIVER", wfs_driver_names[WFS_DRIVER_CC]);
    const char* const base_driver_raw = getenv("BUSTER_SWEEP_BASE_DRIVER");
    const bool base_driver_set = base_driver_raw != NULL && base_driver_raw[0] != '\0';
    const char* const base_driver_env = base_driver_set ? base_driver_raw : head_driver_env;
    if (!wfs_parse_driver(base_driver_env, &sides[0].driver))
    {
        wfb_corpora_die("no driver %s", base_driver_env);
    }
    if (!wfs_parse_driver(head_driver_env, &sides[1].driver))
    {
        wfb_corpora_die("no driver %s", head_driver_env);
    }
    if ((sides[0].driver == WFS_DRIVER_CXX) != (sides[1].driver == WFS_DRIVER_CXX))
    {
        wfb_corpora_die("buster-cxx can only be compared with buster-cxx");
    }
    const char* const head_flag_raw = getenv("BUSTER_SWEEP_FLAG");
    const char* const base_flag_raw = getenv("BUSTER_SWEEP_BASE_FLAG");
    const bool head_flag_set = head_flag_raw != NULL && head_flag_raw[0] != '\0';
    const bool base_flag_set = base_flag_raw != NULL && base_flag_raw[0] != '\0';
    const char* head_flag = head_flag_set ? (strcmp(head_flag_raw, "-") == 0 ? "" : head_flag_raw)
                                          : (sides[1].driver == WFS_DRIVER_OPT ? "-O2" : "");
    const char* base_flag = base_flag_set ? (strcmp(base_flag_raw, "-") == 0 ? "" : base_flag_raw)
                                          : (!base_driver_set && head_flag_set) ? head_flag
                                          : (sides[0].driver == WFS_DRIVER_OPT ? "-O2" : "");
    // buster-cc accepts -O0, so when paired with buster-opt -O0 without an explicit flag on buster-cc, both sides use
    // identical timed arguments (#7190).
    if (!base_flag_set && sides[0].driver == WFS_DRIVER_CC && sides[1].driver == WFS_DRIVER_OPT && strcmp(head_flag, "-O0") == 0)
    {
        base_flag = "-O0";
    }
    if (!head_flag_set && sides[1].driver == WFS_DRIVER_CC && sides[0].driver == WFS_DRIVER_OPT && strcmp(base_flag, "-O0") == 0)
    {
        head_flag = "-O0";
    }
    if (!wfs_side_flag_ok(sides[0].driver, base_flag))
    {
        wfb_corpora_die("unsupported flag '%s' for base driver %s", base_flag[0] != '\0' ? base_flag : "-", wfs_driver_names[sides[0].driver]);
    }
    if (!wfs_side_flag_ok(sides[1].driver, head_flag))
    {
        wfb_corpora_die("unsupported flag '%s' for head driver %s", head_flag[0] != '\0' ? head_flag : "-", wfs_driver_names[sides[1].driver]);
    }
    sides[0].flag = wfb_text("%s", base_flag);
    sides[1].flag = wfb_text("%s", head_flag);
}

static int wfs_build(const char* directory, const char* inputs, const char* revision)
{
    WfsSide sides[2];
    wfs_build_sides(sides);
    const bool cxx = sides[0].driver == WFS_DRIVER_CXX;
    const char* corpora = wfs_corpora(wfb_corpora_setting("BUSTER_SWEEP_CORPORA", cxx ? BUSTER_WFB_HEADERS : "sqlite3,shell"));
    if (cxx != (strcmp(corpora, BUSTER_WFB_HEADERS) == 0))
    {
        wfb_corpora_die("%s is the corpus of buster-cxx, and its only one", BUSTER_WFB_HEADERS);
    }
    char* head = NULL;
    char* base = NULL;
    wfs_change_ex(revision, "BUSTER_SWEEP_BASE", !wfs_side_same(&sides[0], &sides[1]), &base, &head);
    wfs_plain(directory);
    wfs_plain(inputs);
    // DIR is new, empty or an earlier sweep's: what an earlier one left is deleted.
    wfs_expect(wfs_shell("[ ! -e '%s' ] || [ -L '%s/wavefront-inputs' ] || [ -z \"$(ls -A '%s')\" ]", directory, directory, directory), "finding only a sweep in the directory");
    wfs_expect(wfs_shell("test -d '%s/raddebugger' && mkdir -p '%s' && ln -sfn \"$(realpath '%s')\" '%s/wavefront-inputs' && cd '%s' && rm -rf base head raw results results.tgz run.log owner manifest",
                         inputs, directory, inputs, directory, directory),
               "finding the inputs");
    wfs_tree(directory, wfs_sides[0], base);
    wfs_tree(directory, wfs_sides[1], head);
    const WfsFlags flags[2] = {
        wfs_flags(directory, wfs_sides[0], sides[0].driver),
        wfs_flags(directory, wfs_sides[1], sides[1].driver),
    };
    // Every driver has the name that --corpora looks for.
    char* commands[2u * BUSTER_WFS_PADS];
    for (uint32_t job = 0u; job < 2u * BUSTER_WFS_PADS; job += 1u)
    {
        const uint32_t side = job % 2u;
        commands[job] = wfs_driver(directory, wfs_sides[side], sides[side].driver, &flags[side], wfs_pads[job / 2u], "buster-cc");
    }
    wfs_expect(wfs_commands(commands, 2u * BUSTER_WFS_PADS) ? 0 : 1, "building the drivers");
    // A buster-opt without the function that stands for B1's code ends it too.
    // A hold asks them again. Here it saves the wait for one, if this CPU runs them at all.
    if (__builtin_cpu_supports("avx512vbmi2"))
    {
        wfs_expect(wfs_shows_modes(directory, sides, "buster-cc") ? 0 : 1, "asking the drivers what they are");
    }
    const WfsPlaces base_places = {
        .program = "buster-cc",
        .names = wfs_pads,
        .count = BUSTER_WFS_PADS,
        .set = wfs_side_hot(&sides[0]),
    };
    const WfsPlaces head_places = {
        .program = "buster-cc",
        .names = wfs_pads,
        .count = BUSTER_WFS_PADS,
        .set = wfs_side_hot(&sides[1]),
    };
    wfs_places_sides(directory, base_places, head_places, sides[0].driver == sides[1].driver);
    wfs_expect(wfs_shell("cp /proc/%ld/exe '%s/wf_bench'", (long)getpid(), directory), "copying wf_bench");
    const char* const header = wfs_is_legacy_sides(sides, base, head)
                                   ? wfb_text("%s %s %s %s", corpora, sides[1].flag[0] != '\0' ? sides[1].flag : "-", base, head)
                                   : wfb_text("%s %s %s %s %s %s %s %s", BUSTER_WFS_MANIFEST_TAG, corpora,
                                              wfs_driver_names[sides[0].driver], sides[0].flag[0] != '\0' ? sides[0].flag : "-",
                                              wfs_driver_names[sides[1].driver], sides[1].flag[0] != '\0' ? sides[1].flag : "-", base, head);
    wfs_expect(wfs_shell("cd '%s' && { echo '%s' && %s; } > manifest", directory, header, wfs_hashes(corpora)), "writing the manifest");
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
    if (strcmp(settings->sides[0].flag, settings->sides[1].flag) == 0)
    {
        unsetenv("BENCH_WAVEFRONT_BASE_FLAGS");
        setenv("BENCH_WAVEFRONT_FLAGS", settings->sides[1].flag, 1);
    }
    else
    {
        setenv("BENCH_WAVEFRONT_BASE_FLAGS", settings->sides[0].flag, 1);
        setenv("BENCH_WAVEFRONT_FLAGS", settings->sides[1].flag, 1);
    }
    setenv("BENCH_WAVEFRONT_RAW", part, 1);
    char receipt[512];
    int status = wfs_receipt_buf(receipt, sizeof(receipt), settings, cell) ? 0 : 1;
    printf("sweep: %s\n", name);
    if (status == 0)
    {
        status = wfs_shell("rm -rf '%s' && mkdir -p '%s' && '%s' --sweep time '%s'", part, part, self, receipt);
    }
    if (status == 0)
    {
        status = wfs_shell("mv '%s/%s.raw' '%s/raw/%s.raw' && rmdir '%s'", part, corpus, here, name, part);
    }
    if (status == 0 && wfs_ratio(directory, settings, cell).order != WFS_ORDER_ALTERNATING)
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

static bool wfs_has_fixed_order(const char* directory, const WfsSettings* settings)
{
    bool found = false;
    const uint32_t count = BUSTER_WFS_PADS * settings->corpus_count;
    for (uint32_t i = 0u; !found && i < 2u * count; i += 1u)
    {
        const WfsCell cell = {
            .index = i,
            .pad = i % count / settings->corpus_count,
            .corpus = i % settings->corpus_count,
            .again = i >= count,
        };
        found = wfs_ratio(directory, settings, cell).order == WFS_ORDER_FIXED;
    }
    return found;
}

static int wfs_hold(const char* directory, const char* self, const char* key)
{
    const uint64_t start = wfb_now_ns();
    WfsSettings settings = wfs_settings(wfs_plain(directory));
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
    else if (wfs_has_fixed_order(directory, &settings))
    {
        fputs("sweep: directory has legacy-order cells; refusing to mix orders\n", stderr);
        status = 1;
    }
    else if (!wfs_shows_modes(directory, settings.sides, "buster-cc"))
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
    wfs_settings_free(&settings);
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
    const bool opt0 = wfs_side_mode(&settings->sides[0]) == WFS_MODE_OPT_OPT;
    const bool opt1 = wfs_side_mode(&settings->sides[1]) == WFS_MODE_OPT_OPT;
    for (WfsCell cell = wfs_next(directory, settings, 0u); cell.left; cell = wfs_next(directory, settings, cell.index + 1u))
    {
        double seconds = 5.0;
        for (size_t i = 0u; i < sizeof(known) / sizeof(known[0]); i += 1u)
        {
            seconds = strcmp(known[i].corpus, settings->corpora[cell.corpus]) == 0 ? 0.5 * (known[i].seconds[opt0] + known[i].seconds[opt1]) : seconds;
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
        char name[256];
        char path[4096];
        const bool named = wfs_name_buf(name, sizeof(name), settings, next);
        const bool there = named && snprintf(path, sizeof(path), "%s/raw/%s.raw", results, name) < (int)sizeof(path) && access(path, F_OK) == 0;
        printf("sweep: not finished; next is %s%s\n", named ? name : "?", there ? ", whose samples aren't whole or are another sweep's" : "");
    }
    else
    {
        WfsRatio first[BUSTER_WFS_CORPORA][BUSTER_WFS_PADS] = { 0 };
        WfsRatio again[BUSTER_WFS_CORPORA][BUSTER_WFS_PADS] = { 0 };
        WfsOrder sweep_order = WFS_ORDER_NONE;
        bool mixed_order = false;
        for (uint32_t corpus = 0u; corpus < settings->corpus_count; corpus += 1u)
        {
            for (uint32_t pad = 0u; pad < BUSTER_WFS_PADS; pad += 1u)
            {
                first[corpus][pad] = wfs_ratio(results, settings, (WfsCell){ .pad = pad, .corpus = corpus });
                if (sweep_order == WFS_ORDER_NONE)
                {
                    sweep_order = first[corpus][pad].order;
                }
                else if (first[corpus][pad].order != sweep_order)
                {
                    mixed_order = true;
                }
                if (first[corpus][pad].ratio > BUSTER_WFS_LIMIT)
                {
                    again[corpus][pad] = wfs_ratio(results, settings, (WfsCell){ .pad = pad, .corpus = corpus, .again = true });
                    if (again[corpus][pad].order != sweep_order)
                    {
                        mixed_order = true;
                    }
                }
            }
        }
        if (mixed_order || sweep_order == WFS_ORDER_NONE)
        {
            printf("sweep: not finished; cells mix old and new orders\n");
        }
        else
        {
            bool over = false;
            double worst = 0.0;
            const bool pr_evidence = wfs_is_pr_evidence(settings);
            char machine_cmd[4096];
            char* const machine = snprintf(machine_cmd, sizeof(machine_cmd), "cat '%s/machine'", results) < (int)sizeof(machine_cmd) ? wfb_corpora_ask(machine_cmd) : NULL;
            const char* const machine_name = (machine != NULL && machine[0] != '\0') ? machine : "machine that gave no name";
            const char* const order_text = sweep_order == WFS_ORDER_ALTERNATING
                                               ? "main, head, head-again, main-again (even sets) and head-again, main-again, main, head (odd sets)"
                                               : "main, head, head, main";
            char base_side[128] = "";
            char head_side[128] = "";
            (void)wfs_side_label_buf(base_side, sizeof(base_side), &settings->sides[0]);
            (void)wfs_side_label_buf(head_side, sizeof(head_side), &settings->sides[1]);
            if (pr_evidence)
            {
                printf("`%s%s`, head `%.9s` over its base `%.9s` on the %s (`wf_bench --sweep`, `%s`): after-itself medians in the order %s, "
                       "%d fresh copies a build, %d rounds unless marked. Short runs bound the full ratio below %.4f and within %.2f percentage points of the estimate. "
                       "Controls and spreads use the observed rounds only.\n\n",
                       settings->sides[1].flag[0] != '\0' ? "buster-opt " : wfs_driver_names[wfs_driver_of(settings, 1u)], settings->sides[1].flag, settings->head, settings->base,
                       machine_name, settings->identity, order_text, 2 * BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS,
                       BUSTER_WFS_LIMIT - BUSTER_WFS_MARGIN, 100.0 * BUSTER_WFS_MAX_SHIFT);
            }
            else if (strcmp(settings->base, settings->head) == 0)
            {
                printf("`%s` over `%s` at revision `%.9s` on the %s (`wf_bench --sweep`, `%s`, diagnostic only): after-itself medians in the order %s, "
                       "%d fresh copies a build, %d rounds unless marked. Short runs bound the full ratio below %.4f and within %.2f percentage points of the estimate. "
                       "Controls and spreads use the observed rounds only.\n\n",
                       head_side, base_side, settings->head,
                       machine_name, settings->identity, order_text, 2 * BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS,
                       BUSTER_WFS_LIMIT - BUSTER_WFS_MARGIN, 100.0 * BUSTER_WFS_MAX_SHIFT);
            }
            else
            {
                printf("`%s` (head `%.9s`) over `%s` (base `%.9s`) on the %s (`wf_bench --sweep`, `%s`, diagnostic only): after-itself medians in the order %s, "
                       "%d fresh copies a build, %d rounds unless marked. Short runs bound the full ratio below %.4f and within %.2f percentage points of the estimate. "
                       "Controls and spreads use the observed rounds only.\n\n",
                       head_side, settings->head, base_side, settings->base,
                       machine_name, settings->identity, order_text, 2 * BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS,
                       BUSTER_WFS_LIMIT - BUSTER_WFS_MARGIN, 100.0 * BUSTER_WFS_MAX_SHIFT);
            }
            free(machine);
            printf("| corpus | p0 | p528 | p1056 | p1584 | p2112 | p2640 | p3168 | p3696 | mean | slowest | main again | main copies' spread |\n"
                   "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
            double slowest[BUSTER_WFS_CORPORA] = { 0.0 };
            for (uint32_t corpus = 0u; corpus < settings->corpus_count; corpus += 1u)
            {
                slowest[corpus] = wfs_print_row(settings->corpora[corpus], first[corpus], again[corpus], &over, &worst);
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
            if (pr_evidence)
            {
                // For src/buster/tools/ci/receipt.c, whose other lines wfs_print_evidence has. Each hold has checked the
                // corpora's hashes.
                for (uint32_t corpus = 0u; corpus < settings->corpus_count; corpus += 1u)
                {
                    printf("evidence result speed %s %s %s %.4f\n", wfs_driver_names[wfs_driver_of(settings, 1u)], settings->corpora[corpus], slowest[corpus] > BUSTER_WFS_LIMIT ? "over" : "within", slowest[corpus]);
                    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
                    {
                        if (strcmp(settings->corpora[corpus], wf_corpus_kinds[c].label) == 0)
                        {
                            printf("evidence input %s %s\n", wf_corpus_kinds[c].label, wf_corpus_kinds[c].hash);
                        }
                    }
                }
            }
            else
            {
                printf("Diagnostic comparison only: not pull-request speed evidence.\n");
            }
            result = over ? 1 : 0;
        }
    }
    return result;
}

static void wfs_print_diagnostic_revisions(const char* directory, const WfsSettings* settings)
{
    char commits[2][64] = { "", "" };
    char trees[2][64] = { "", "" };
    FILE* const file = fopen(wfb_text("%s/revisions", directory), "r");
    const bool read_both = file != NULL && fscanf(file, "%63s %63s %63s %63s", commits[0], trees[0], commits[1], trees[1]) == 4;
    if (file != NULL)
    {
        fclose(file);
    }
    if (!read_both)
    {
        wfb_corpora_die("cannot read both revisions from %s/revisions", directory);
    }
    printf("\nCompared: base `%s` (`%s`, tree `%s`), head `%s` (`%s`, tree `%s`). The manifest `%s` has the hashes of what was compared.\n",
           wfs_side_label(&settings->sides[0]), commits[0], trees[0],
           wfs_side_label(&settings->sides[1]), commits[1], trees[1], settings->identity);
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
    else if (wfs_is_pr_evidence(&settings))
    {
        wfs_print_revisions(directory, settings.identity);
        wfs_print_evidence(directory, wfs_driver_names[wfs_driver_of(&settings, 1u)]);
    }
    else
    {
        wfs_print_diagnostic_revisions(directory, &settings);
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

// Writes the samples of `copies` copies and `rounds` rounds whose every place in the quartet is 4 ns slower than the
// place before it: the arms' order alone, which the balanced order cancels. When `last` carries the alternating-sets
// order token, writes the #7192 alternating-sets schedule; otherwise writes the legacy fixed order. The heads are
// `head` ns slower than that. Then comes `last`.
static bool wfs_test_samples(const char* path, int copies, int rounds, unsigned head, WfsFault fault, const char* last)
{
    FILE* file = fopen(path, "w");
    const int units = (int)BUSTER_WFS_ARMS * copies;
    const int slots = 2 * units;
    const bool alt = strstr(last, " order=" BUSTER_WFS_ORDER_ALT) != NULL;
    for (int unit = 0; file != NULL && unit < units; unit += 1)
    {
        fprintf(file, "first label=%s wall_ns=1 faults=0 copy=%d\n", wfs_labels[unit % (int)BUSTER_WFS_ARMS], unit / (int)BUSTER_WFS_ARMS);
    }
    uint32_t prev_unit = (uint32_t)(units - 1);
    for (int slot = 0; file != NULL && slot < slots; slot += 1)
    {
        const uint32_t unit = wfb_pair_order_sweep((uint32_t)slot, 2u, alt);
        fprintf(file, "warmup round=0 slot=%d label=%s prev=%s state=%s wall_ns=1 faults=0 rss_kb=0 copy=%u prev_copy=%u\n",
                slot, wfs_labels[unit % BUSTER_WFS_ARMS], wfs_labels[prev_unit % BUSTER_WFS_ARMS],
                unit == prev_unit ? "self" : "other", unit / BUSTER_WFS_ARMS, prev_unit / BUSTER_WFS_ARMS);
        prev_unit = unit;
    }
    for (int i = 0; file != NULL && i < rounds * slots; i += 1)
    {
        const int round = i / slots + 1;
        const int slot = i % slots;
        const uint32_t unit = wfb_pair_order_sweep((uint32_t)slot, 2u, alt);
        const int arm = (int)(unit % BUSTER_WFS_ARMS);
        const int copy = (int)(unit / BUSTER_WFS_ARMS);
        const int place = (slot / 2) % (int)BUSTER_WFS_ARMS;
        const unsigned wall_ns = 1000u + 4u * (unsigned)(copy + place) + (arm == 1 || arm == 2 ? head : 0u) + (slot % 2 == 0 ? 500u : 0u);
        const bool faulty = round >= fault.rounds[0] && round <= fault.rounds[1] && slot >= fault.slots[0] && slot <= fault.slots[1];
        const char kind = faulty ? fault.kind : '\0';
        if (kind != 'd')
        {
            const int write_arm = (arm - (kind == 'a') + (int)BUSTER_WFS_ARMS) % (int)BUSTER_WFS_ARMS;
            fprintf(file, "sample round=%d slot=%d label=%s prev=%s state=%s wall_ns=", round - (kind == 'r'), slot - (kind == 's'), wfs_labels[write_arm],
                    wfs_labels[prev_unit % BUSTER_WFS_ARMS], (slot % 2 != 0) != (kind == 't') ? "self" : "other");
            if (kind != 'u')
            {
                fprintf(file, "%u faults=0 rss_kb=0 copy=%d prev_copy=%u", wall_ns, copy - (kind == 'c'), prev_unit / BUSTER_WFS_ARMS);
            }
            fputc('\n', file);
        }
        prev_unit = unit;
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

// Exercise the live runner's indexing as well as the file reader. Populates warmup round 0 and rounds 1..15 in the
// alternating-sets schedule, verifying exact boundary behavior and refusal of old-order buffers.
static bool wfs_test_limits(void)
{
    WfbPairConfig config = {
        .reps = 25,
        .repeat = 2,
        .copies = 2,
    };
    static const uint8_t literal_two[16] = {
        0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u,
        6u, 6u, 7u, 7u, 4u, 4u, 5u, 5u,
    };
    WfbPairSample samples[16 * 16] = { 0 };
    uint32_t prev = 7u;
    for (uint32_t r = 0u; r <= 15u; r += 1u)
    {
        for (uint32_t slot = 0u; slot < 16u; slot += 1u)
        {
            const uint8_t unit = literal_two[slot];
            const uint32_t arm = unit % 4u;
            const bool self = (slot & 1u) != 0u;
            samples[16u * r + slot] = (WfbPairSample){
                .wall_ns = self ? (arm == 1u || arm == 2u ? 4029u : 4000u) : 6000u,
                .round = r,
                .arm = unit,
                .prev = (uint8_t)prev,
            };
            prev = unit;
        }
    }
    bool ok = !wfs_pair_clear(&config, wfs_labels, 4, samples, 12) && wfs_pair_clear(&config, wfs_labels, 4, samples, 13);
    // Just one late head copy (round 1, slot 9 = H'1) puts the worst possible ratio exactly at 1.0075. Two more rounds rule that out.
    WfbPairSample* const head = &samples[16 + 9];
    head->wall_ns += 4u;
    ok = ok && !wfs_pair_clear(&config, wfs_labels, 4, samples, 13) && wfs_pair_clear(&config, wfs_labels, 4, samples, 15);
    // A very fast head can move the ratio too far the other way, even with a certain pass.
    head->wall_ns = 3800u;
    ok = ok && !wfs_pair_clear(&config, wfs_labels, 4, samples, 13) && wfs_pair_clear(&config, wfs_labels, 4, samples, 15);
    // Round 1, slot 11 = M'1.
    samples[16 + 11].wall_ns = 3900u;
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
    "case \"$next$a\" in -o) next=o ;; o*) out=$a; next= ;; -O0) want=0 ;; -O2) want=1 ;; --opt-list) list=1 ;; --index|--declarations) mode=$a ;; *.c|*.cpp) unit=$a ;; esac\n"
    "done\n"
    "case $kind$mode in\n"
    "cc) test $list = 0 || { echo unsupported; exit 1; }; echo wf_bench_plain > \"$out\" ;;\n"
    "opt) test \"$want\" = 1 -o \"$force_o2\" = 1 && name=wf_bench_optimized || name=wf_bench_plain; echo $name$other > \"$out\"; test \"$list$want\" = 11 -o \"$list$force_o2\" = 11 && echo \"wf_opt_fn: 0 $name $state\"; true ;;\n"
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
    bool passes[WFS_MODES];
};

#define BUSTER_WFS_COPY_IS "case $0 in */wf_bench-*) kind="
static const WfsTestKind wfs_test_kinds[] = {
    { "a buster-cc", "kind=cc", { true, false, false, false } },
    { "a buster-opt", "kind=opt state=optimized", { false, true, true, false } },
    { "a buster-cxx", "kind=cxx", { false, false, false, true } },
    { "a buster-opt forced to -O2", "kind=opt force_o2=1 state=optimized", { false, false, true, false } },
    { "a buster-opt whose copies are a buster-cc", BUSTER_WFS_COPY_IS "cc ;; *) kind=opt state=optimized ;; esac", { true, false, false, false } },
    { "a buster-cc whose copies are a buster-opt", BUSTER_WFS_COPY_IS "opt state=optimized ;; *) kind=cc ;; esac", { false, true, true, false } },
    { "a buster-cxx whose copies are a buster-cc", BUSTER_WFS_COPY_IS "cc ;; *) kind=cxx ;; esac", { true, false, false, false } },
    { "a buster-opt only where the list is asked for", "kind=cc; case \" $* \" in *' --opt-list '*) kind=opt state=optimized ;; esac", { true, false, false, false } },
    { "a buster-opt whose list is of another object", "kind=opt state=optimized; case \" $* \" in *' --opt-list '*) other=_other ;; esac", { false, false, false, false } },
    { "a buster-opt that keeps to -O0's code", "kind=opt state=O0", { false, false, false, false } },
    { "a buster-cxx only where declarations are asked for", "kind=nothing; case \" $* \" in *' --declarations '*) kind=cxx ;; esac", { false, false, false, false } },
    { "one that does nothing", "kind=nothing", { false, false, false, false } },
    { "one that fails behind its work", "kind=fails", { false, false, false, false } },
    { "one that can't start", NULL, { false, false, false, false } },
};
#define BUSTER_WFS_TEST_KINDS (sizeof(wfs_test_kinds) / sizeof(wfs_test_kinds[0]))
static const uint32_t wfs_test_right[WFS_MODES] = { 0u, 1u, 1u, 2u };
static const WfsSide wfs_test_mode_sides[WFS_MODES] = {
    [WFS_MODE_CC] = { .driver = WFS_DRIVER_CC, .flag = (char*)"" },
    [WFS_MODE_OPT_O0] = { .driver = WFS_DRIVER_OPT, .flag = (char*)"-O0" },
    [WFS_MODE_OPT_OPT] = { .driver = WFS_DRIVER_OPT, .flag = (char*)"-O2" },
    [WFS_MODE_CXX] = { .driver = WFS_DRIVER_CXX, .flag = (char*)"" },
};

static bool wfs_test_write_driver(const char* path, size_t kind)
{
    const char* const first = wfs_test_kinds[kind].first;
    FILE* const file = fopen(path, "w");
    const bool written = file != NULL && (first == NULL || fprintf(file, "#!/bin/sh\n%s\n%s", first, wfs_test_driver) > 0);
    return file != NULL && fclose(file) == 0 && written && chmod(path, first != NULL ? 0755 : 0644) == 0;
}

// Puts drivers into the places of a sweep's directory: KIND in the last one, and in the other three what belongs there or KIND as well.
static bool wfs_test_drivers_mode(const char* directory, WfsMode mode, size_t kind, bool alone)
{
    static const char* const places[4] = { "base/p0", "base/p528", "head/p0", "head/p528" };
    bool made = wfs_shell("rm -rf '%s' && mkdir -p '%s/raw' '%s/wavefront-inputs' '%s/base/p0' '%s/base/p528' '%s/head/p0' '%s/head/p528'", directory, directory, directory, directory, directory, directory, directory) == 0;
    for (uint32_t place = 0u; made && place < 4u; place += 1u)
    {
        const size_t use_kind = !alone && place != 3u ? wfs_test_right[mode] : kind;
        made = wfs_test_write_driver(wfb_text("%s/%s/buster-cc", directory, places[place]), use_kind);
    }
    return made;
}

// Puts per-side drivers into base/p{0,528} and head/p{0,528}.
static bool wfs_test_pair_drivers(const char* directory, size_t base_kind, size_t head_kind)
{
    static const char* const places[4] = { "base/p0", "base/p528", "head/p0", "head/p528" };
    bool made = wfs_shell("rm -rf '%s' && mkdir -p '%s/raw' '%s/wavefront-inputs' '%s/base/p0' '%s/base/p528' '%s/head/p0' '%s/head/p528'", directory, directory, directory, directory, directory, directory, directory) == 0;
    for (uint32_t place = 0u; made && place < 4u; place += 1u)
    {
        made = wfs_test_write_driver(wfb_text("%s/%s/buster-cc", directory, places[place]), place < 2u ? base_kind : head_kind);
    }
    return made;
}

// Whether each kind of driver passes as the modes that it is when it is timed, and as no other.
static bool wfs_test_modes(const char* work)
{
    const char* const directory = wfb_text("%s/modes", work);
    bool ok = true;
    for (size_t kind = 0u; kind < BUSTER_WFS_TEST_KINDS; kind += 1u)
    {
        for (uint32_t mode = 0u; mode < WFS_MODES; mode += 1u)
        {
            const WfsSide sides[2] = { wfs_test_mode_sides[mode], wfs_test_mode_sides[mode] };
            for (uint32_t alone = 0u; alone < 2u; alone += 1u)
            {
                const bool made = wfs_test_drivers_mode(directory, (WfsMode)mode, kind, alone != 0u);
                const int saved = wfb_silence_stderr();
                const bool passed = made && wfs_shows_modes(directory, sides, "buster-cc");
                wfb_restore_stderr(saved);
                if (!made || passed != wfs_test_kinds[kind].passes[mode])
                {
                    fprintf(stderr, "wf_bench --self-test FAIL: %s%s %s as %s\n", wfs_test_kinds[kind].what, alone != 0u ? "" : " behind three that are right", passed ? "passes" : "is refused", wfs_side_label(&sides[0]));
                    ok = false;
                }
            }
        }
    }
    // Mixed per-side mode checks (independent of CPU 2 affinity): verify side-naming on swapped programs, buster-opt
    // forced to -O2 where -O0 is timed, and buster-cc in place of buster-opt -O0.
    static const struct
    {
        const char* what;
        WfsSide sides[2];
        size_t base_kind;
        size_t head_kind;
        bool expect_ok;
        const char* expect_a;
        const char* expect_b;
        const char* forbid;
    } side_cases[] = {
        { "valid buster-cc -O0 vs buster-opt -O0", { { WFS_DRIVER_CC, (char*)"-O0" }, { WFS_DRIVER_OPT, (char*)"-O0" } }, 0u, 1u, true, NULL, NULL, NULL },
        { "swapped programs", { { WFS_DRIVER_CC, (char*)"-O0" }, { WFS_DRIVER_OPT, (char*)"-O0" } }, 1u, 0u, false, "wf_bench: base (", "wf_bench: head (", NULL },
        { "buster-opt -O2 for -O0 on head", { { WFS_DRIVER_CC, (char*)"-O0" }, { WFS_DRIVER_OPT, (char*)"-O0" } }, 0u, 3u, false, "wf_bench: head (", "isn't buster-opt -O0", "wf_bench: base (" },
        { "buster-cc for buster-opt -O0 on head", { { WFS_DRIVER_CC, (char*)"-O0" }, { WFS_DRIVER_OPT, (char*)"-O0" } }, 0u, 0u, false, "wf_bench: head (", "isn't buster-opt -O0", "wf_bench: base (" },
    };
    const char* const err_path = wfb_text("%s/modes.err", work);
    for (size_t c = 0u; ok && c < sizeof(side_cases) / sizeof(side_cases[0]); c += 1u)
    {
        const bool made = wfs_test_pair_drivers(directory, side_cases[c].base_kind, side_cases[c].head_kind);
        fflush(stderr);
        const int saved = dup(STDERR_FILENO);
        const int fd = open(err_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (saved >= 0 && fd >= 0)
        {
            (void)dup2(fd, STDERR_FILENO);
            close(fd);
        }
        const bool passed = made && wfs_shows_modes(directory, side_cases[c].sides, "buster-cc");
        wfb_restore_stderr(saved);
        size_t err_size = 0u;
        char* const diag = wfs_bytes(err_path, &err_size);
        const bool diag_ok = diag != NULL &&
                             (side_cases[c].expect_a == NULL || strstr(diag, side_cases[c].expect_a) != NULL) &&
                             (side_cases[c].expect_b == NULL || strstr(diag, side_cases[c].expect_b) != NULL) &&
                             (side_cases[c].forbid == NULL || strstr(diag, side_cases[c].forbid) == NULL);
        if (!made || passed != side_cases[c].expect_ok || !diag_ok)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: per-side mode check (%s): passed=%d diag=%s\n", side_cases[c].what, (int)passed, diag != NULL ? diag : "(null)");
            ok = false;
        }
        free(diag);
    }
    return ok;
}

// Runs a hold in a child process, pre-setting a poisoned BENCH_WAVEFRONT_BASE_FLAGS so legacy runs must prove it
// cannot leak, capturing stderr into `diag_path` and returning whether it failed and reached cell 1 (`timed`).
static bool wfs_test_run_hold(const char* directory, const char* self, const char* diag_path, bool* out_failed, bool* out_timed)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        setenv("BENCH_WAVEFRONT_BASE_FLAGS", "-O3", 1);
        const int err_fd = open(diag_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        const int null_fd = open("/dev/null", O_WRONLY);
        if (err_fd >= 0)
        {
            (void)dup2(err_fd, STDERR_FILENO);
            close(err_fd);
        }
        if (null_fd >= 0)
        {
            (void)dup2(null_fd, STDOUT_FILENO);
            close(null_fd);
        }
        _exit(wfs_hold(directory, self, NULL));
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status);
    *out_failed = waited && WEXITSTATUS(status) != 0;
    *out_timed = access(wfb_text("%s/timed", directory), F_OK) == 0;
    return waited;
}

// The same where it counts. With one wrong build among four a hold fails before its first cell, and with four right ones it comes to that cell.
// All files are the manifest's, so nothing else stops it. In place of wf_bench a script records the flag env vars it received for --sweep time.
static bool wfs_test_holds(const char* work)
{
    static const char* const stub_script =
        "#!/bin/sh\n"
        "printf 'base_set=%s\\nbase=%s\\nhead_set=%s\\nhead=%s\\n' \"${BENCH_WAVEFRONT_BASE_FLAGS+1}\" \"${BENCH_WAVEFRONT_BASE_FLAGS-}\" \"${BENCH_WAVEFRONT_FLAGS+1}\" \"${BENCH_WAVEFRONT_FLAGS-}\" > \"${0%/*}/timed\"\n"
        "exit 1\n";
    static const struct
    {
        WfsMode mode;
        const char* settings; // the corpus and the flag in the manifest
        uint32_t kind;        // of wfs_test_kinds
        bool timed;
        const char* expect_env;
    } cases[] = {
        { WFS_MODE_CC, "sqlite3 -", 0u, true, "base_set=\nbase=\nhead_set=1\nhead=\n" },
        { WFS_MODE_CC, "sqlite3 -", 1u, false, NULL },
        { WFS_MODE_CC, "sqlite3 -", 5u, false, NULL },
        { WFS_MODE_OPT_OPT, "sqlite3 -O2", 1u, true, "base_set=\nbase=\nhead_set=1\nhead=-O2\n" },
        { WFS_MODE_OPT_OPT, "sqlite3 -O2", 0u, false, NULL },
        { WFS_MODE_OPT_OPT, "sqlite3 -O2", 4u, false, NULL },
        { WFS_MODE_OPT_OPT, "sqlite3 -O2", 7u, false, NULL },
        { WFS_MODE_CXX, "headers -", 2u, true, "base_set=\nbase=\nhead_set=1\nhead=\n" },
        { WFS_MODE_CXX, "headers -", 6u, false, NULL },
        { WFS_MODE_CXX, "headers -", 10u, false, NULL },
    };
    const char* const directory = wfb_text("%s/hold", work);
    const char* const self = wfb_text("%s/wf_bench", directory);
    const char* const diag_path = wfb_text("%s/hold.err", work);
    const char* const timed_path = wfb_text("%s/timed", directory);
    bool ok = true;
    for (size_t c = 0u; c < sizeof(cases) / sizeof(cases[0]); c += 1u)
    {
        const char* const only = cases[c].mode == WFS_MODE_CXX ? BUSTER_WFB_HEADERS : "sqlite3";
        const bool made = wfs_test_drivers_mode(directory, cases[c].mode, cases[c].kind, false) &&
                          wfs_test_file(self, stub_script) && chmod(self, 0755) == 0 &&
                          wfs_shell("cd '%s' && echo x > wavefront-inputs/x && { echo '%s aaaa bbbb' && %s; } > manifest",
                                    directory, cases[c].settings, wfs_hashes(only)) == 0;
        bool failed = false;
        bool timed = false;
        const bool ran = made && wfs_test_run_hold(directory, self, diag_path, &failed, &timed);
        size_t env_size = 0u;
        char* const got_env = timed ? wfs_bytes(timed_path, &env_size) : NULL;
        const bool env_ok = !cases[c].timed || (got_env != NULL && strcmp(got_env, cases[c].expect_env) == 0);
        if (!ran || !failed || timed != cases[c].timed || !env_ok)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: a hold of %s with %s among its builds %s (env=%s)\n", wfs_side_label(&wfs_test_mode_sides[cases[c].mode]), wfs_test_kinds[cases[c].kind].what,
                    !failed ? "didn't run or ends well" : timed != cases[c].timed ? (timed ? "times it" : "never comes to a cell") : "got wrong flags", got_env != NULL ? got_env : "(none)");
            ok = false;
        }
        free(got_env);
    }
    // Mixed two-program / one-revision holds (#7190): right pair reaches cell 1 with exact per-side flag env; swapped
    // programs, buster-opt at -O2 where -O0 is timed (on either side), buster-cc in place of buster-opt -O0 (on either
    // side), and buster-opt in place of buster-cc -O0 all fail before cell 1 and name the offending side.
    static const struct
    {
        const char* what;
        const char* header;
        size_t base_kind;
        size_t head_kind;
        bool timed;
        const char* expect_env;
        const char* expect_side;
        const char* expect_other;
        const char* forbid_side;
        bool transcript;
    } mixed[] = {
        { "buster-cc -O0 vs buster-opt -O0 (valid, one revision)", "sweep-v2 sqlite3 buster-cc -O0 buster-opt -O0 aaaa aaaa", 0u, 1u, true, "base_set=\nbase=\nhead_set=1\nhead=-O0\n", NULL, NULL, NULL, false },
        { "buster-cc - vs buster-opt -O0 (valid, empty base flag)", "sweep-v2 sqlite3 buster-cc - buster-opt -O0 aaaa aaaa", 0u, 1u, true, "base_set=1\nbase=\nhead_set=1\nhead=-O0\n", NULL, NULL, NULL, false },
        { "swapped programs (buster-opt on base, buster-cc on head)", "sweep-v2 sqlite3 buster-cc -O0 buster-opt -O0 aaaa aaaa", 1u, 0u, false, NULL, "wf_bench: base (", "wf_bench: head (", NULL, true },
        { "buster-opt -O2 instead of timed -O0 on head", "sweep-v2 sqlite3 buster-cc -O0 buster-opt -O0 aaaa aaaa", 0u, 3u, false, NULL, "wf_bench: head (", "isn't buster-opt -O0", "wf_bench: base (", true },
        { "buster-opt -O2 instead of timed -O0 on base", "sweep-v2 sqlite3 buster-opt -O0 buster-cc -O0 aaaa aaaa", 3u, 0u, false, NULL, "wf_bench: base (", "isn't buster-opt -O0", "wf_bench: head (", false },
        { "buster-cc in place of buster-opt -O0 on head", "sweep-v2 sqlite3 buster-cc -O0 buster-opt -O0 aaaa aaaa", 0u, 0u, false, NULL, "wf_bench: head (", "isn't buster-opt -O0", "wf_bench: base (", true },
        { "buster-cc in place of buster-opt -O0 on base", "sweep-v2 sqlite3 buster-opt -O0 buster-cc -O0 aaaa aaaa", 0u, 0u, false, NULL, "wf_bench: base (", "isn't buster-opt -O0", "wf_bench: head (", false },
        { "buster-opt in place of buster-cc -O0 on base", "sweep-v2 sqlite3 buster-cc -O0 buster-opt -O0 aaaa aaaa", 1u, 1u, false, NULL, "wf_bench: base (", "isn't buster-cc -O0", "wf_bench: head (", false },
        { "buster-opt -O2 vs buster-opt -O0 (valid, one revision)", "sweep-v2 sqlite3 buster-opt -O2 buster-opt -O0 aaaa aaaa", 1u, 1u, true, "base_set=1\nbase=-O2\nhead_set=1\nhead=-O0\n", NULL, NULL, NULL, false },
    };
    for (size_t c = 0u; c < sizeof(mixed) / sizeof(mixed[0]); c += 1u)
    {
        const bool made = wfs_test_pair_drivers(directory, mixed[c].base_kind, mixed[c].head_kind) &&
                          wfs_test_file(self, stub_script) && chmod(self, 0755) == 0 &&
                          wfs_shell("cd '%s' && echo x > wavefront-inputs/x && { echo '%s' && %s; } > manifest",
                                    directory, mixed[c].header, wfs_hashes("sqlite3")) == 0;
        bool failed = false;
        bool timed = false;
        const bool ran = made && wfs_test_run_hold(directory, self, diag_path, &failed, &timed);
        size_t diag_size = 0u;
        size_t env_size = 0u;
        char* const diag = wfs_bytes(diag_path, &diag_size);
        char* const got_env = timed ? wfs_bytes(timed_path, &env_size) : NULL;
        const bool env_ok = !mixed[c].timed || (got_env != NULL && strcmp(got_env, mixed[c].expect_env) == 0);
        const bool diag_ok = diag != NULL && (mixed[c].expect_side == NULL || strstr(diag, mixed[c].expect_side) != NULL) &&
                             (mixed[c].expect_other == NULL || strstr(diag, mixed[c].expect_other) != NULL) &&
                             (mixed[c].forbid_side == NULL || strstr(diag, mixed[c].forbid_side) == NULL);
        if (!ran || !failed || timed != mixed[c].timed || !diag_ok || !env_ok)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: mixed hold (%s): failed=%d timed=%d (want %d) env=%s diag=%s\n",
                    mixed[c].what, (int)failed, (int)timed, (int)mixed[c].timed, got_env != NULL ? got_env : "(none)", diag != NULL ? diag : "(null)");
            ok = false;
        }
        else if (mixed[c].transcript)
        {
            printf("wf_bench --self-test: --sweep refusal [%s] (0 cells run):\n%s", mixed[c].what, diag);
        }
        free(got_env);
        free(diag);
    }
    // Refusing to mix legacy-order cells with new alternating-sets cells in one hold.
    if (ok)
    {
        const bool made = wfs_test_drivers_mode(directory, WFS_MODE_CC, 0u, false) &&
                          wfs_test_file(self, stub_script) && chmod(self, 0755) == 0 &&
                          wfs_shell("cd '%s' && echo x > wavefront-inputs/x && { echo 'sqlite3 - aaaa bbbb' && %s; } > manifest",
                                    directory, wfs_hashes("sqlite3")) == 0;
        WfsSettings hs = made ? wfs_settings(directory) : (WfsSettings){ 0 };
        const WfsCell first_cell = { .pad = 0u, .corpus = 0u };
        const WfsFault none = { 0 };
        char hname[256];
        char hraw[4096];
        char hrcpt[512];
        const bool seeded = made && wfs_name_buf(hname, sizeof(hname), &hs, first_cell) &&
                            wfs_receipt_base_buf(hrcpt, sizeof(hrcpt), &hs, first_cell) &&
                            snprintf(hraw, sizeof(hraw), "%s/raw/%s.raw", directory, hname) < (int)sizeof(hraw) &&
                            wfs_test_samples(hraw, BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS, 0u, none, hrcpt);
        bool failed = false;
        bool timed = false;
        const bool ran = seeded && wfs_test_run_hold(directory, self, diag_path, &failed, &timed);
        size_t diag_size = 0u;
        char* const diag = ran ? wfs_bytes(diag_path, &diag_size) : NULL;
        if (!ran || !failed || timed || diag == NULL || strstr(diag, "refusing to mix orders") == NULL)
        {
            fprintf(stderr, "wf_bench --self-test FAIL: hold with legacy-order cell was not refused before cell 1 (diag=%s)\n", diag != NULL ? diag : "(null)");
            ok = false;
        }
        free(diag);
        wfs_settings_free(&hs);
    }
    return ok;
}

// Custom seekable stream for exercising wfs_bytes_stream on short reads, chunked reads, read errors and concurrent growth.
typedef struct WfsTestCookie WfsTestCookie;
struct WfsTestCookie
{
    const char* data;
    size_t advertised;
    size_t readable;
    size_t chunk;
    size_t pos;
    bool fail_at_end;
};

static ssize_t wfs_test_cookie_read(void* cookie, char* buf, size_t size)
{
    WfsTestCookie* const c = (WfsTestCookie*)cookie;
    ssize_t got = 0;
    if (c->pos >= c->readable)
    {
        got = c->fail_at_end ? -1 : 0;
    }
    else
    {
        size_t avail = c->readable - c->pos;
        if (c->chunk > 0u && avail > c->chunk)
        {
            avail = c->chunk;
        }
        if (avail > size)
        {
            avail = size;
        }
        memcpy(buf, c->data + c->pos, avail);
        c->pos += avail;
        got = (ssize_t)avail;
    }
    return got;
}

static int wfs_test_cookie_seek(void* cookie, off64_t* offset, int whence)
{
    WfsTestCookie* const c = (WfsTestCookie*)cookie;
    int rc = 0;
    off64_t next = -1;
    if (whence == SEEK_SET)
    {
        next = *offset;
    }
    else if (whence == SEEK_CUR)
    {
        next = (off64_t)c->pos + *offset;
    }
    else if (whence == SEEK_END)
    {
        next = (off64_t)c->advertised + *offset;
    }
    if (next < 0)
    {
        rc = -1;
    }
    else
    {
        c->pos = (size_t)next;
        *offset = next;
    }
    return rc;
}

static bool wfs_test_bytes(const char* work)
{
    const cookie_io_functions_t io = {
        .read = wfs_test_cookie_read,
        .write = NULL,
        .seek = wfs_test_cookie_seek,
        .close = NULL,
    };
    // Two distinct 16-byte objects whose first 11 bytes match: short reads of 11 bytes must both fail (return NULL, size 0),
    // never comparing equal prefixes.
    WfsTestCookie short_a = { .data = "same-prefix-AAAA", .advertised = 16u, .readable = 11u };
    WfsTestCookie short_b = { .data = "same-prefix-BBBB", .advertised = 16u, .readable = 11u };
    WfsTestCookie chunked = { .data = "0123456789abcdef", .advertised = 16u, .readable = 16u, .chunk = 7u };
    WfsTestCookie err_end = { .data = "same-prefix-AAAA", .advertised = 16u, .readable = 11u, .fail_at_end = true };
    WfsTestCookie grew = { .data = "0123456789abcdef", .advertised = 10u, .readable = 16u };
    FILE* const fa = fopencookie(&short_a, "rb", io);
    FILE* const fb = fopencookie(&short_b, "rb", io);
    FILE* const fc = fopencookie(&chunked, "rb", io);
    FILE* const fd = fopencookie(&err_end, "rb", io);
    FILE* const fe = fopencookie(&grew, "rb", io);
    size_t sa = 99u;
    size_t sb = 99u;
    size_t sc = 0u;
    size_t sd = 99u;
    size_t se = 99u;
    char* const ba = fa != NULL ? wfs_bytes_stream(fa, &sa) : NULL;
    char* const bb = fb != NULL ? wfs_bytes_stream(fb, &sb) : NULL;
    char* const bc = fc != NULL ? wfs_bytes_stream(fc, &sc) : NULL;
    char* const bd = fd != NULL ? wfs_bytes_stream(fd, &sd) : NULL;
    char* const be = fe != NULL ? wfs_bytes_stream(fe, &se) : NULL;
    if (fa != NULL)
    {
        fclose(fa);
    }
    if (fb != NULL)
    {
        fclose(fb);
    }
    if (fc != NULL)
    {
        fclose(fc);
    }
    if (fd != NULL)
    {
        fclose(fd);
    }
    if (fe != NULL)
    {
        fclose(fe);
    }
    const char* const reg_path = wfb_text("%s/bytes-reg", work);
    const char* const empty_path = wfb_text("%s/bytes-empty", work);
    const bool staged = wfs_test_file(reg_path, "abcdef") && wfs_test_file(empty_path, "");
    size_t sreg = 0u;
    size_t sempty = 99u;
    size_t smiss = 99u;
    char* const breg = staged ? wfs_bytes(reg_path, &sreg) : NULL;
    char* const bempty = staged ? wfs_bytes(empty_path, &sempty) : NULL;
    char* const bmiss = wfs_bytes(wfb_text("%s/bytes-missing", work), &smiss);
    const bool ok = fa != NULL && fb != NULL && fc != NULL && fd != NULL && fe != NULL &&
                    ba == NULL && sa == 0u && bb == NULL && sb == 0u &&
                    bc != NULL && sc == 16u && strcmp(bc, "0123456789abcdef") == 0 &&
                    bd == NULL && sd == 0u && be == NULL && se == 0u &&
                    breg != NULL && sreg == 6u && strcmp(breg, "abcdef") == 0 &&
                    bempty != NULL && sempty == 0u && bempty[0] == '\0' &&
                    bmiss == NULL && smiss == 0u;
    free(ba);
    free(bb);
    free(bc);
    free(bd);
    free(be);
    free(breg);
    free(bempty);
    free(bmiss);
    return ok;
}

static void wfs_test_settings_expect(const char* directory)
{
    (void)wfs_settings(directory);
}

static bool wfs_test_build_sides_case(const char* base_drv, const char* head_drv, const char* base_flag, const char* head_flag,
                                      bool expect_ok, WfsDriver want_d0, const char* want_f0, WfsDriver want_d1, const char* want_f1, bool want_same)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        (void)wfb_silence_stderr();
        (void)dup2(2, 1);
        unsetenv("BUSTER_SWEEP_BASE_DRIVER");
        unsetenv("BUSTER_SWEEP_DRIVER");
        unsetenv("BUSTER_SWEEP_BASE_FLAG");
        unsetenv("BUSTER_SWEEP_FLAG");
        if (base_drv != NULL)
        {
            setenv("BUSTER_SWEEP_BASE_DRIVER", base_drv, 1);
        }
        if (head_drv != NULL)
        {
            setenv("BUSTER_SWEEP_DRIVER", head_drv, 1);
        }
        if (base_flag != NULL)
        {
            setenv("BUSTER_SWEEP_BASE_FLAG", base_flag, 1);
        }
        if (head_flag != NULL)
        {
            setenv("BUSTER_SWEEP_FLAG", head_flag, 1);
        }
        WfsSide sides[2];
        wfs_build_sides(sides);
        const bool match = sides[0].driver == want_d0 && strcmp(sides[0].flag, want_f0) == 0 &&
                           sides[1].driver == want_d1 && strcmp(sides[1].flag, want_f1) == 0 &&
                           wfs_side_same(&sides[0], &sides[1]) == want_same;
        _exit(match ? 0 : 3);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status);
    return waited && (expect_ok ? WEXITSTATUS(status) == 0 : WEXITSTATUS(status) == 1);
}

// Replaces the child environment with a minimal private git environment so disposable fixture commands cannot inherit
// GIT_DIR, GIT_WORK_TREE, GIT_INDEX_FILE, signing settings or hooks from the caller.
static void wfs_test_private_git_env(const char* home)
{
    const char* const inherited = getenv("PATH");
    char path_buf[4096];
    snprintf(path_buf, sizeof(path_buf), "%s", (inherited != NULL && inherited[0] != '\0') ? inherited : "/usr/bin:/bin");
    clearenv();
    setenv("PATH", path_buf, 1);
    setenv("HOME", home, 1);
    setenv("LC_ALL", "C", 1);
    setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
    setenv("GIT_CONFIG_SYSTEM", "/dev/null", 1);
    setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
}

static bool wfs_test_make_repo(const char* repo, const char* git_home)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        (void)wfb_silence_stderr();
        (void)dup2(2, 1);
        wfs_test_private_git_env(git_home);
        const int rc = wfs_shell("mkdir -p '%s' '%s' && cd '%s' && git init -q --template= && "
                                 "git config user.name test && git config user.email test@example.invalid && "
                                 "echo a > f && git add f && git commit -q -m first && "
                                 "echo b > f && git add f && git commit -q -m second",
                                 git_home, repo, repo);
        _exit(rc == 0 ? 0 : 1);
    }
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool wfs_test_change_case(const char* repo, const char* git_home, const char* rev, const char* base_env, bool allow_same, bool expect_ok)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        (void)wfb_silence_stderr();
        (void)dup2(2, 1);
        if (chdir(repo) != 0)
        {
            _exit(3);
        }
        wfs_test_private_git_env(git_home);
        setenv("BUSTER_SWEEP_BASE", base_env, 1);
        char* base = NULL;
        char* head = NULL;
        wfs_change_ex(rev, "BUSTER_SWEEP_BASE", allow_same, &base, &head);
        _exit(base[0] != '\0' && head[0] != '\0' ? 0 : 3);
    }
    int status = 0;
    const bool waited = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status);
    return waited && (expect_ok ? WEXITSTATUS(status) == 0 : WEXITSTATUS(status) == 1);
}

// Exercises manifest -> wfs_settings -> wfs_time -> env -> wfb_corpora_flags -> wfb_corpora_side_command ->
// wfb_corpora_run -> --pair argv in an isolated child process (independent of CPU 2 affinity).
static bool wfs_test_time_case(const char* work, const char* manifest_line, const char* expect_env, bool expect_eq_flag, const char* expect_arms)
{
    const char* const tdir = wfb_text("%s/time-dispatch", work);
    const char* const env_log = wfb_text("%s/time-env.txt", work);
    const char* const argv_log = wfb_text("%s/time-argv.txt", work);
    const char* const time_stub = wfb_text("%s/stub-time", work);
    const char* const pair_stub = wfb_text("%s/stub-pair", work);
    const bool staged = wfs_shell("rm -rf '%s' && mkdir -p '%s/raw'", tdir, tdir) == 0 &&
                        wfs_test_file(wfb_text("%s/manifest", tdir), manifest_line) &&
                        wfs_test_file(time_stub, wfb_text("#!/bin/sh\nprintf 'base_set=%%s\\nbase=%%s\\nhead_set=%%s\\nhead=%%s\\n' \"${BENCH_WAVEFRONT_BASE_FLAGS+1}\" \"${BENCH_WAVEFRONT_BASE_FLAGS-}\" \"${BENCH_WAVEFRONT_FLAGS+1}\" \"${BENCH_WAVEFRONT_FLAGS-}\" > '%s'\nexit 1\n", env_log)) &&
                        chmod(time_stub, 0755) == 0 &&
                        wfs_test_file(pair_stub, wfb_text("#!/bin/sh\nprintf '%%s\\n' \"$@\" > '%s'\n", argv_log)) &&
                        chmod(pair_stub, 0755) == 0;
    bool ok = staged;
    if (ok)
    {
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            const int null_fd = open("/dev/null", O_WRONLY);
            if (null_fd >= 0)
            {
                (void)dup2(null_fd, STDOUT_FILENO);
                (void)dup2(null_fd, STDERR_FILENO);
                close(null_fd);
            }
            // Poison ambient BENCH_WAVEFRONT_BASE_FLAGS to prove legacy runs unset it and cannot leak.
            setenv("BENCH_WAVEFRONT_BASE_FLAGS", "-O3", 1);
            const WfsSettings s = wfs_settings(tdir);
            const int t_rc = wfs_time(tdir, &s, (WfsCell){ 0 }, time_stub);
            const char* base_flag = "";
            const char* head_flag = "";
            wfb_corpora_flags(&base_flag, &head_flag);
            const WfbCorpora run = {
                .self = pair_stub,
                .cpu = "0",
                .reps = "1",
                .mode = "balanced",
                .head = "/tmp/head/buster-cc",
                .base = "/tmp/base/buster-cc",
                .work = work,
                .copies = "2",
                .raw = "",
                .sweep_receipt = NULL,
            };
            WfbWords common = { 0 };
            wfb_words(&common, "-c", "unit.c", "-o", "unit.o", NULL);
            WfbWords base_cmd = wfb_corpora_side_command(run.base, &common, base_flag);
            WfbWords head_cmd = wfb_corpora_side_command(run.head, &common, head_flag);
            const int c_rc = wfb_corpora_run(&run, s.corpora[0], "10", work, &base_cmd, &head_cmd);
            free(base_cmd.items);
            free(head_cmd.items);
            free(common.items);
            _exit(t_rc == 1 && c_rc == 0 ? 0 : 2);
        }
        int status = 0;
        const bool ran = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        size_t env_size = 0u;
        size_t argv_size = 0u;
        char* const got_env = ran ? wfs_bytes(env_log, &env_size) : NULL;
        char* const got_argv = ran ? wfs_bytes(argv_log, &argv_size) : NULL;
        const bool has_eq = got_argv != NULL && strstr(got_argv, "--equalize-stack\n") != NULL;
        ok = ran && got_env != NULL && strcmp(got_env, expect_env) == 0 && got_argv != NULL &&
             has_eq == expect_eq_flag && strstr(got_argv, expect_arms) != NULL;
        free(got_env);
        free(got_argv);
    }
    return ok;
}

// Tests per-side build configuration, single-revision acceptance/refusal, sweep-v2/legacy manifest parsing,
// wfs_time -> --corpora flag dispatch, one-argument BENCH_WAVEFRONT_FLAGS contract, and old headers behavior.
static bool wfs_test_mixed_config(const char* work)
{
    bool ok = true;
    ok = ok && wfs_test_build_sides_case(NULL, NULL, NULL, NULL, true, WFS_DRIVER_CC, "", WFS_DRIVER_CC, "", true);
    ok = ok && wfs_test_build_sides_case(NULL, "buster-opt", NULL, NULL, true, WFS_DRIVER_OPT, "-O2", WFS_DRIVER_OPT, "-O2", true);
    ok = ok && wfs_test_build_sides_case(NULL, "buster-cxx", NULL, NULL, true, WFS_DRIVER_CXX, "", WFS_DRIVER_CXX, "", true);
    ok = ok && wfs_test_build_sides_case("buster-cc", "buster-opt", NULL, "-O0", true, WFS_DRIVER_CC, "-O0", WFS_DRIVER_OPT, "-O0", false);
    ok = ok && wfs_test_build_sides_case("buster-opt", "buster-cc", "-O0", NULL, true, WFS_DRIVER_OPT, "-O0", WFS_DRIVER_CC, "-O0", false);
    ok = ok && wfs_test_build_sides_case("buster-cc", "buster-opt", "-", "-O0", true, WFS_DRIVER_CC, "", WFS_DRIVER_OPT, "-O0", false);
    ok = ok && wfs_test_build_sides_case("buster-opt", "buster-opt", "-O2", "-O0", true, WFS_DRIVER_OPT, "-O2", WFS_DRIVER_OPT, "-O0", false);
    ok = ok && wfs_test_build_sides_case(NULL, "buster-opt", NULL, "-O0", true, WFS_DRIVER_OPT, "-O0", WFS_DRIVER_OPT, "-O0", true);
    ok = ok && wfs_test_build_sides_case("buster-cc", "buster-cc", "-", "-O0", true, WFS_DRIVER_CC, "", WFS_DRIVER_CC, "-O0", true);
    ok = ok && wfs_test_build_sides_case(NULL, "buster-cc", NULL, "-O2", false, WFS_DRIVER_CC, "", WFS_DRIVER_CC, "", false);
    ok = ok && wfs_test_build_sides_case(NULL, "buster-opt", NULL, "-", false, WFS_DRIVER_OPT, "", WFS_DRIVER_OPT, "", false);
    ok = ok && wfs_test_build_sides_case("buster-cc", "buster-cxx", NULL, NULL, false, WFS_DRIVER_CC, "", WFS_DRIVER_CXX, "", false);
    ok = ok && wfs_test_build_sides_case("bogus", "buster-cc", NULL, NULL, false, WFS_DRIVER_CC, "", WFS_DRIVER_CC, "", false);

    // wfs_change_ex on a disposable two-commit git repository created and queried in a private controlled environment
    // (no inherited GIT_DIR/GIT_WORK_TREE/GIT_INDEX_FILE, signing config or hooks): same rev allowed iff allow_same.
    const char* const repo = wfb_text("%s/repo", work);
    const char* const git_home = wfb_text("%s/git-home", work);
    const bool repo_made = ok && wfs_test_make_repo(repo, git_home);
    ok = repo_made &&
         wfs_test_change_case(repo, git_home, "HEAD", "HEAD", true, true) &&
         wfs_test_change_case(repo, git_home, "HEAD", "HEAD", false, false) &&
         wfs_test_change_case(repo, git_home, "HEAD", "HEAD~1", false, true);

    // Manifest reading: tagged sweep-v2 (same-rev and different-rev) and unambiguous legacy formats, plus refusals.
    const char* const mdir = wfb_text("%s/manifest-check", work);
    const bool mdir_made = ok && wfs_shell("mkdir -p '%s'", mdir) == 0;
    if (mdir_made && wfs_test_file(wfb_text("%s/manifest", mdir), "sweep-v2 sqlite3,shell buster-cc -O0 buster-opt -O0 aaaa1111 aaaa1111\n"))
    {
        const WfsSettings s = wfs_settings(mdir);
        ok = !s.legacy && !wfs_is_pr_evidence(&s) && s.corpus_count == 2u &&
             wfs_driver_of(&s, 0u) == WFS_DRIVER_CC && strcmp(s.sides[0].flag, "-O0") == 0 &&
             wfs_driver_of(&s, 1u) == WFS_DRIVER_OPT && strcmp(s.sides[1].flag, "-O0") == 0 &&
             strcmp(s.base, "aaaa1111") == 0 && strcmp(s.head, "aaaa1111") == 0;
    }
    else
    {
        ok = false;
    }
    if (ok && wfs_test_file(wfb_text("%s/manifest", mdir), "sweep-v2 sqlite3,shell buster-cc -O0 buster-opt -O0 aaaa1111 bbbb2222\n"))
    {
        const WfsSettings s = wfs_settings(mdir);
        ok = !s.legacy && !wfs_is_pr_evidence(&s) &&
             wfs_driver_of(&s, 0u) == WFS_DRIVER_CC && wfs_driver_of(&s, 1u) == WFS_DRIVER_OPT;
    }
    else
    {
        ok = false;
    }
    if (ok && wfs_test_file(wfb_text("%s/manifest", mdir), "sqlite3,shell -O2 aaaa1111 bbbb2222\n"))
    {
        const WfsSettings s = wfs_settings(mdir);
        ok = s.legacy && wfs_is_pr_evidence(&s) &&
             wfs_driver_of(&s, 0u) == WFS_DRIVER_OPT && strcmp(s.sides[0].flag, "-O2") == 0 &&
             wfs_driver_of(&s, 1u) == WFS_DRIVER_OPT && strcmp(s.sides[1].flag, "-O2") == 0;
    }
    else
    {
        ok = false;
    }
    static const char* const bad_manifests[] = {
        "sweep-v2 sqlite3 buster-cc -O0 buster-cc -O0 aaaa aaaa\n",
        "sweep-v2 sqlite3 buster-cc - buster-cc -O0 aaaa aaaa\n",
        "sweep-v2 sqlite3 buster-opt -O0 buster-opt -O0 aaaa aaaa\n",
        "sweep-v2 sqlite3 buster-cc -O2 buster-opt -O0 aaaa aaaa\n",
        "sweep-v2 sqlite3 buster-cc - buster-opt - aaaa aaaa\n",
        "sweep-v2 sqlite3 buster-cc -O0 buster-cxx - aaaa aaaa\n",
        "sweep-v2 sqlite3 buster-cc -O0\n",
        "sweep-v2 sqlite3 buster-cc -O0 buster-opt -O0 aaaa bbbb extra\n",
    };
    for (size_t i = 0u; ok && i < sizeof(bad_manifests) / sizeof(bad_manifests[0]); i += 1u)
    {
        ok = wfs_test_file(wfb_text("%s/manifest", mdir), bad_manifests[i]) && wfs_test_refuses(wfs_test_settings_expect, mdir);
    }

    // End-to-end manifest -> wfs_time -> env -> --corpora -> --pair argv dispatch (legacy env shape preserved without
    // leak, opt -O2 vs opt -O0 passes -O2 to base and -O0 to head, cc "" vs opt -O0 requests --equalize-stack).
    ok = ok && wfs_test_time_case(work, "sqlite3 - aaaa1111 bbbb2222\n", "base_set=\nbase=\nhead_set=1\nhead=\n", false,
                                  "main\n/tmp/base/buster-cc\n-c\nunit.c\n-o\nunit.o\n:::\nhead\n/tmp/head/buster-cc\n-c\nunit.c\n-o\nunit.o\n:::\nhead-again\n/tmp/head/buster-cc\n-c\nunit.c\n-o\nunit.o\n:::\nmain-again\n/tmp/base/buster-cc\n-c\nunit.c\n-o\nunit.o\n");
    ok = ok && wfs_test_time_case(work, "sqlite3 -O2 aaaa1111 bbbb2222\n", "base_set=\nbase=\nhead_set=1\nhead=-O2\n", false,
                                  "main\n/tmp/base/buster-cc\n-c\nunit.c\n-o\nunit.o\n-O2\n:::\nhead\n/tmp/head/buster-cc\n-c\nunit.c\n-o\nunit.o\n-O2\n:::\nhead-again\n/tmp/head/buster-cc\n-c\nunit.c\n-o\nunit.o\n-O2\n:::\nmain-again\n/tmp/base/buster-cc\n-c\nunit.c\n-o\nunit.o\n-O2\n");
    ok = ok && wfs_test_time_case(work, "sweep-v2 sqlite3 buster-opt -O2 buster-opt -O0 aaaa1111 aaaa1111\n", "base_set=1\nbase=-O2\nhead_set=1\nhead=-O0\n", false,
                                  "main\n/tmp/base/buster-cc\n-c\nunit.c\n-o\nunit.o\n-O2\n:::\nhead\n/tmp/head/buster-cc\n-c\nunit.c\n-o\nunit.o\n-O0\n:::\nhead-again\n/tmp/head/buster-cc\n-c\nunit.c\n-o\nunit.o\n-O0\n:::\nmain-again\n/tmp/base/buster-cc\n-c\nunit.c\n-o\nunit.o\n-O2\n");
    ok = ok && wfs_test_time_case(work, "sweep-v2 sqlite3 buster-cc - buster-opt -O0 aaaa1111 aaaa1111\n", "base_set=1\nbase=\nhead_set=1\nhead=-O0\n", true,
                                  "main\n/tmp/base/buster-cc\n-c\nunit.c\n-o\nunit.o\n:::\nhead\n/tmp/head/buster-cc\n-c\nunit.c\n-o\nunit.o\n-O0\n:::\nhead-again\n/tmp/head/buster-cc\n-c\nunit.c\n-o\nunit.o\n-O0\n:::\nmain-again\n/tmp/base/buster-cc\n-c\nunit.c\n-o\nunit.o\n");

    // BENCH_WAVEFRONT_FLAGS one-argument contract (including spaces, without splitting) and old headers behavior
    // (wfb_corpora_main ignores BENCH_WAVEFRONT_FLAGS / BENCH_WAVEFRONT_BASE_FLAGS on headers).
    if (ok)
    {
        const char* const stub = wfb_text("%s/fake-wf-bench", work);
        const char* const sp_log = wfb_text("%s/corpora-space.txt", work);
        const char* const hdr_log = wfb_text("%s/corpora-headers.txt", work);
        const bool made = wfs_test_file(stub, wfb_text("#!/bin/sh\nprintf '%%s\\n' \"$@\" > \"$WF_TEST_LOG\"\n")) && chmod(stub, 0755) == 0;
        if (made)
        {
            fflush(NULL);
            const pid_t child = fork();
            if (child == 0)
            {
                const int null_fd = open("/dev/null", O_WRONLY);
                if (null_fd >= 0)
                {
                    (void)dup2(null_fd, STDOUT_FILENO);
                    (void)dup2(null_fd, STDERR_FILENO);
                    close(null_fd);
                }
                unsetenv("BENCH_WAVEFRONT_BASE_FLAGS");
                setenv("BENCH_WAVEFRONT_FLAGS", "-DFOO=a b", 1);
                setenv("WF_TEST_LOG", sp_log, 1);
                const char* bf = "";
                const char* hf = "";
                wfb_corpora_flags(&bf, &hf);
                const WfbCorpora run = {
                    .self = stub,
                    .cpu = "0",
                    .reps = "1",
                    .mode = "balanced",
                    .head = "/tmp/head/buster-cc",
                    .base = "/tmp/base/buster-cc",
                    .work = work,
                    .copies = "2",
                    .raw = "",
                    .sweep_receipt = NULL,
                };
                WfbWords common = { 0 };
                wfb_words(&common, "-c", "unit.c", "-o", "unit.o", NULL);
                WfbWords bcmd = wfb_corpora_side_command(run.base, &common, bf);
                WfbWords hcmd = wfb_corpora_side_command(run.head, &common, hf);
                const int rc1 = wfb_corpora_run(&run, "sqlite3", "10", work, &bcmd, &hcmd);
                free(bcmd.items);
                free(hcmd.items);
                free(common.items);

                // Exercise real wfb_corpora_main on headers with both flag env vars set: neither flag may be appended.
                setenv("WF_TEST_LOG", hdr_log, 1);
                setenv("BUSTER_CAMPAIGN_DIRECTORY", work, 1);
                setenv("BENCH_BASE_BINARY", "/tmp/base/x", 1);
                setenv("BENCH_HEAD_BINARY", "/tmp/head/x", 1);
                setenv("BENCH_WAVEFRONT_MODE", "balanced", 1);
                setenv("BENCH_WAVEFRONT_ONLY", BUSTER_WFB_HEADERS, 1);
                setenv("BENCH_WAVEFRONT_BASE_FLAGS", "-O2", 1);
                setenv("BENCH_WAVEFRONT_FLAGS", "-DFOO=a b", 1);
                const int rc2 = wfb_corpora_main(stub, false, NULL);
                _exit(rc1 == 0 && rc2 == 0 ? 0 : 2);
            }
            int status = 0;
            const bool ran = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
            size_t sp_size = 0u;
            size_t hdr_size = 0u;
            char* const sp = ran ? wfs_bytes(sp_log, &sp_size) : NULL;
            char* const hdr = ran ? wfs_bytes(hdr_log, &hdr_size) : NULL;
            ok = ran && sp != NULL && strstr(sp, "--equalize-stack\n") == NULL &&
                 strstr(sp, "main\n/tmp/base/buster-cc\n-c\nunit.c\n-o\nunit.o\n-DFOO=a b\n:::\nhead\n/tmp/head/buster-cc\n-c\nunit.c\n-o\nunit.o\n-DFOO=a b\n") != NULL &&
                 hdr != NULL && strstr(hdr, "--equalize-stack\n") == NULL &&
                 strstr(hdr, "-DFOO=a b") == NULL && strstr(hdr, "-O2") == NULL &&
                 strstr(hdr, "main\n/tmp/base/buster-cc\n-std=c++17\n--index\n") != NULL &&
                 strstr(hdr, ":::\nhead\n/tmp/head/buster-cc\n-std=c++17\n--index\n") != NULL;
            free(sp);
            free(hdr);
        }
        else
        {
            ok = false;
        }
    }
    return ok;
}

static bool wfs_test_write_elf(const char* path, const WfbHotSet* set, const uint64_t addrs[BUSTER_WFB_HOT_SYM_COUNT], uint32_t sym_count)
{
    uint8_t elf[4096];
    const size_t len = wfb_make_test_elf(elf, sizeof(elf), ET_EXEC, set, addrs, sym_count);
    FILE* const file = len > 0u ? fopen(path, "wb") : NULL;
    const bool written = file != NULL && fwrite(elf, 1u, len, file) == len;
    return file != NULL && fclose(file) == 0 && written;
}

static bool wfs_test_run_places_sides(const char* directory, bool same_program)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        (void)wfb_silence_stderr();
        (void)dup2(2, 1);
        const WfsPlaces base_p = {
            .program = "buster-cc",
            .names = wfs_pads,
            .count = BUSTER_WFS_PADS,
            .set = &wfb_hot_driver,
        };
        const WfsPlaces head_p = {
            .program = "buster-cc",
            .names = wfs_pads,
            .count = BUSTER_WFS_PADS,
            .set = same_program ? &wfb_hot_driver : &wfb_hot_optimizer,
        };
        wfs_places_sides(directory, base_p, head_p, same_program);
        _exit(0);
    }
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// Tests per-side 8-pad placement verification: collisions across differing programs are allowed, while within-side
// collisions or missing optimizer symbols fail.
static bool wfs_test_mixed_places(const char* work)
{
    const char* const pdir = wfb_text("%s/places", work);
    bool ok = wfs_shell("rm -rf '%s'", pdir) == 0;
    uint64_t base_a[BUSTER_WFS_PADS][BUSTER_WFB_HOT_SYM_COUNT];
    uint64_t head_a[BUSTER_WFS_PADS][BUSTER_WFB_HOT_SYM_COUNT];
    for (uint32_t p = 0u; ok && p < BUSTER_WFS_PADS; p += 1u)
    {
        ok = wfs_shell("mkdir -p '%s/base/p%s' '%s/head/p%s'", pdir, wfs_pads[p], pdir, wfs_pads[p]) == 0;
        const uint64_t step = (uint64_t)p * 528u;
        for (uint32_t k = 0u; k < BUSTER_WFB_HOT_SYM_COUNT; k += 1u)
        {
            // Deliberately give base and head identical low-12 offsets across shared symbols.
            base_a[p][k] = 0x401000u + (uint64_t)k * 0x80u + step;
            head_a[p][k] = 0x501000u + (uint64_t)k * 0x80u + step;
        }
        ok = ok && wfs_test_write_elf(wfb_text("%s/base/p%s/buster-cc", pdir, wfs_pads[p]), &wfb_hot_driver, base_a[p], BUSTER_WFB_HOT_ENGINE_REQUIRED) &&
             wfs_test_write_elf(wfb_text("%s/head/p%s/buster-cc", pdir, wfs_pads[p]), &wfb_hot_optimizer, head_a[p], BUSTER_WFB_HOT_SYM_COUNT);
    }
    // 1. Differing programs with 8 distinct pads each and cross-program low-12 collisions -> PASS.
    ok = ok && wfs_test_run_places_sides(pdir, false);
    // 2. Within-side collision on head (wf_sink_walk_expr at p1 matches p0 mod 4096) -> FAIL.
    uint64_t bad_head[BUSTER_WFB_HOT_SYM_COUNT];
    memcpy(bad_head, head_a[1], sizeof(bad_head));
    bad_head[7] = head_a[0][7] + 0x1000u;
    ok = ok && wfs_test_write_elf(wfb_text("%s/head/p%s/buster-cc", pdir, wfs_pads[1]), &wfb_hot_optimizer, bad_head, BUSTER_WFB_HOT_SYM_COUNT) &&
         !wfs_test_run_places_sides(pdir, false) &&
         wfs_test_write_elf(wfb_text("%s/head/p%s/buster-cc", pdir, wfs_pads[1]), &wfb_hot_optimizer, head_a[1], BUSTER_WFB_HOT_SYM_COUNT);
    // 3. Within-side collision on base (wf_eval_expr at p1 matches p0 mod 4096) -> FAIL.
    uint64_t bad_base[BUSTER_WFB_HOT_SYM_COUNT];
    memcpy(bad_base, base_a[1], sizeof(bad_base));
    bad_base[0] = base_a[0][0] + 0x2000u;
    ok = ok && wfs_test_write_elf(wfb_text("%s/base/p%s/buster-cc", pdir, wfs_pads[1]), &wfb_hot_driver, bad_base, BUSTER_WFB_HOT_ENGINE_REQUIRED) &&
         !wfs_test_run_places_sides(pdir, false) &&
         wfs_test_write_elf(wfb_text("%s/base/p%s/buster-cc", pdir, wfs_pads[1]), &wfb_hot_driver, base_a[1], BUSTER_WFB_HOT_ENGINE_REQUIRED);
    // 4. buster-cc ELF placed in head where buster-opt symbols are required -> FAIL.
    ok = ok && wfs_test_write_elf(wfb_text("%s/head/p%s/buster-cc", pdir, wfs_pads[0]), &wfb_hot_driver, base_a[0], BUSTER_WFB_HOT_ENGINE_REQUIRED) &&
         !wfs_test_run_places_sides(pdir, false);
    // 5. Same-program mode still checks both sides (succeeds when both are valid 8-pad buster-cc, fails on collision).
    for (uint32_t p = 0u; ok && p < BUSTER_WFS_PADS; p += 1u)
    {
        ok = wfs_test_write_elf(wfb_text("%s/head/p%s/buster-cc", pdir, wfs_pads[p]), &wfb_hot_driver, base_a[p], BUSTER_WFB_HOT_ENGINE_REQUIRED);
    }
    ok = ok && wfs_test_run_places_sides(pdir, true);
    ok = ok && wfs_test_write_elf(wfb_text("%s/head/p%s/buster-cc", pdir, wfs_pads[1]), &wfb_hot_driver, bad_base, BUSTER_WFB_HOT_ENGINE_REQUIRED) &&
         !wfs_test_run_places_sides(pdir, true);
    return ok;
}

static char* wfs_test_capture_print(const char* results, const WfsSettings* settings, const char* out_path, int* out_rc)
{
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        const int fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd >= 0)
        {
            (void)dup2(fd, STDOUT_FILENO);
            close(fd);
        }
        const int rc = wfs_print(results, settings);
        fflush(stdout);
        _exit(rc);
    }
    int status = 0;
    *out_rc = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    size_t size = 0u;
    return wfs_bytes(out_path, &size);
}

// Tests mixed reports in partial, finished-within, and finished-over-with-retest states: names both programs and
// levels, and emits zero "evidence result speed" lines. Also verifies legacy reports still emit evidence lines.
static bool wfs_test_mixed_reports(const char* work)
{
    const char* const rdir = wfb_text("%s/reports", work);
    bool ok = wfs_shell("rm -rf '%s' && mkdir -p '%s/raw'", rdir, rdir) == 0 &&
              wfs_test_file(wfb_text("%s/machine", rdir), "AMD Ryzen 7 9700X 8-Core Processor\n") &&
              wfs_test_file(wfb_text("%s/manifest", rdir), "sweep-v2 sqlite3,shell buster-cc -O0 buster-opt -O0 aaaa1111 aaaa1111\n");
    const WfsSettings mixed = ok ? wfs_settings(rdir) : (WfsSettings){ 0 };
    const WfsFault none = { 0 };
    // 1. Partial mixed sweep: exit 3, zero "evidence result speed".
    int rc_partial = -1;
    char* const partial = ok ? wfs_test_capture_print(rdir, &mixed, wfb_text("%s/partial.txt", work), &rc_partial) : NULL;
    ok = ok && rc_partial == 3 && partial != NULL && strstr(partial, "evidence result speed") == NULL;
    free(partial);

    // 2. Finished mixed sweep with a retest cell over 1%: exit 1, names both programs/levels, includes retest table,
    // zero "evidence result speed".
    for (uint32_t i = 0u; ok && i < 2u * BUSTER_WFS_PADS; i += 1u)
    {
        const WfsCell cell = { .pad = i / 2u, .corpus = i % 2u };
        const unsigned head = i == 3u ? 20u : 2u;
        ok = wfs_test_samples(wfb_text("%s/raw/%s.raw", rdir, wfs_name(&mixed, cell)), BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS, head, none, wfs_receipt(&mixed, cell));
    }
    const WfsCell over = { .pad = 1u, .corpus = 1u, .again = true };
    ok = ok && wfs_test_samples(wfb_text("%s/raw/%s.raw", rdir, wfs_name(&mixed, over)), BUSTER_WFS_COPIES_AGAIN, BUSTER_WFS_ROUNDS, 20u, none, wfs_receipt(&mixed, over));
    int rc_retest = -1;
    char* const retest = ok ? wfs_test_capture_print(rdir, &mixed, wfb_text("%s/retest.txt", work), &rc_retest) : NULL;
    ok = ok && rc_retest == 1 && retest != NULL &&
         strstr(retest, "`buster-opt -O0` over `buster-cc -O0` at revision `aaaa1111`") != NULL &&
         strstr(retest, "Timed again with twice the copies:") != NULL &&
         strstr(retest, "evidence result speed") == NULL && strstr(retest, "evidence ") == NULL;
    free(retest);

    // 3. Finished mixed sweep within 1%: exit 0, names both programs/levels, zero "evidence result speed".
    ok = ok && wfs_test_samples(wfb_text("%s/raw/%s.raw", rdir, wfs_name(&mixed, over)), BUSTER_WFS_COPIES_AGAIN, BUSTER_WFS_ROUNDS, 2u, none, wfs_receipt(&mixed, over));
    int rc_within = -1;
    char* const within = ok ? wfs_test_capture_print(rdir, &mixed, wfb_text("%s/within.txt", work), &rc_within) : NULL;
    ok = ok && rc_within == 0 && within != NULL &&
         strstr(within, "`buster-opt -O0` over `buster-cc -O0` at revision `aaaa1111`") != NULL &&
         strstr(within, "evidence result speed") == NULL && strstr(within, "evidence ") == NULL;
    free(within);

    // 3b. Mixed diagnostic revision footer names both sides and emits zero evidence lines.
    ok = ok && wfs_test_file(wfb_text("%s/revisions", rdir), "aaaa1111 tttt1111\naaaa1111 tttt1111\n");
    if (ok)
    {
        const char* const rev_out_path = wfb_text("%s/diag-rev.txt", work);
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            const int fd = open(rev_out_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd >= 0)
            {
                (void)dup2(fd, STDOUT_FILENO);
                close(fd);
            }
            wfs_print_diagnostic_revisions(rdir, &mixed);
            fflush(stdout);
            _exit(0);
        }
        int status = 0;
        const bool waited = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        size_t rev_size = 0u;
        char* const rev_out = waited ? wfs_bytes(rev_out_path, &rev_size) : NULL;
        ok = rev_out != NULL && strstr(rev_out, "base `buster-cc -O0`") != NULL && strstr(rev_out, "head `buster-opt -O0`") != NULL &&
             strstr(rev_out, "evidence result speed") == NULL && strstr(rev_out, "evidence ") == NULL;
        free(rev_out);
    }

    // 3c. Diagnostic tagged sweeps with DIFFERENT revisions (base != head) — different drivers, different levels, and
    // non-default tagged level — must still identify both sides and emit zero "evidence result speed" lines.
    static const struct
    {
        const char* manifest;
        const char* expect_hdr;
    } diff_rev_diag[] = {
        { "sweep-v2 sqlite3,shell buster-cc -O0 buster-opt -O0 aaaa1111 bbbb2222\n", "`buster-opt -O0` (head `bbbb2222`) over `buster-cc -O0` (base `aaaa1111`)" },
        { "sweep-v2 sqlite3,shell buster-opt -O2 buster-opt -O0 aaaa1111 bbbb2222\n", "`buster-opt -O0` (head `bbbb2222`) over `buster-opt -O2` (base `aaaa1111`)" },
        { "sweep-v2 sqlite3,shell buster-opt -O0 buster-opt -O0 aaaa1111 bbbb2222\n", "`buster-opt -O0` (head `bbbb2222`) over `buster-opt -O0` (base `aaaa1111`)" },
    };
    for (size_t d = 0u; ok && d < sizeof(diff_rev_diag) / sizeof(diff_rev_diag[0]); d += 1u)
    {
        ok = wfs_test_file(wfb_text("%s/manifest", rdir), diff_rev_diag[d].manifest);
        const WfsSettings ds = ok ? wfs_settings(rdir) : (WfsSettings){ 0 };
        ok = ok && !wfs_is_pr_evidence(&ds);
        for (uint32_t i = 0u; ok && i < 2u * BUSTER_WFS_PADS; i += 1u)
        {
            const WfsCell cell = { .pad = i / 2u, .corpus = i % 2u };
            ok = wfs_test_samples(wfb_text("%s/raw/%s.raw", rdir, wfs_name(&ds, cell)), BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS, 2u, none, wfs_receipt(&ds, cell));
        }
        int rc_diff = -1;
        char* const diff_out = ok ? wfs_test_capture_print(rdir, &ds, wfb_text("%s/diff-diag-%zu.txt", work, d), &rc_diff) : NULL;
        ok = ok && rc_diff == 0 && diff_out != NULL &&
             strstr(diff_out, diff_rev_diag[d].expect_hdr) != NULL &&
             strstr(diff_out, "Diagnostic comparison only") != NULL &&
             strstr(diff_out, "evidence result speed") == NULL && strstr(diff_out, "evidence ") == NULL;
        free(diff_out);
    }

    // 4. Legacy single-program sweep still emits evidence result speed lines.
    ok = ok && wfs_test_file(wfb_text("%s/manifest", rdir), "sqlite3,shell - aaaa1111 bbbb2222\n");
    const WfsSettings leg = ok ? wfs_settings(rdir) : (WfsSettings){ 0 };
    for (uint32_t i = 0u; ok && i < 2u * BUSTER_WFS_PADS; i += 1u)
    {
        const WfsCell cell = { .pad = i / 2u, .corpus = i % 2u };
        ok = wfs_test_samples(wfb_text("%s/raw/%s.raw", rdir, wfs_name(&leg, cell)), BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS, 2u, none, wfs_receipt(&leg, cell));
    }
    int rc_leg = -1;
    char* const leg_out = ok ? wfs_test_capture_print(rdir, &leg, wfb_text("%s/leg.txt", work), &rc_leg) : NULL;
    ok = ok && rc_leg == 0 && leg_out != NULL &&
         strstr(leg_out, "`buster-cc`, head `bbbb2222` over its base `aaaa1111`") != NULL &&
         strstr(leg_out, "evidence result speed buster-cc sqlite3 within ") != NULL &&
         strstr(leg_out, "evidence result speed buster-cc shell within ") != NULL;
    free(leg_out);
    return ok;
}

// Writes a synthetic raw file from an independent literal schedule array (length 8*copies) using exact scaled integer
// arithmetic: main = 10000 * f_bp[place] (100000000 ns at factor 1.0), head = q_bp * f_bp[place] (+ 2000000 ns on the
// first `elevated_rounds` rounds to trigger early stop at a later legal checkpoint). First repeats (state=other) carry
// strongly biased times so any accidental inclusion of first-repeat timings fails immediately.
static bool wfs_test_write_exact_raw(const char* path, int copies, int rounds, uint64_t q_bp, const uint64_t f_bp[4],
                                     const uint8_t* warmup_sched, const uint8_t* sample_sched, int wrong_round,
                                     const uint8_t* wrong_sched, int elevated_rounds, const char* receipt_bytes, size_t receipt_len)
{
    FILE* const file = fopen(path, "wb");
    const int units = (int)BUSTER_WFS_ARMS * copies;
    const int slots = 2 * units;
    bool ok = file != NULL;
    for (int unit = 0; ok && unit < units; unit += 1)
    {
        ok = fprintf(file, "first label=%s wall_ns=150000000 faults=0 copy=%d\n", wfs_labels[unit % (int)BUSTER_WFS_ARMS], unit / (int)BUSTER_WFS_ARMS) > 0;
    }
    uint32_t prev = (uint32_t)(units - 1);
    for (int slot = 0; ok && slot < slots; slot += 1)
    {
        const uint32_t unit = warmup_sched[slot];
        ok = fprintf(file, "warmup round=0 slot=%d label=%s prev=%s state=%s wall_ns=160000000 faults=0 rss_kb=0 copy=%u prev_copy=%u\n",
                     slot, wfs_labels[unit % BUSTER_WFS_ARMS], wfs_labels[prev % BUSTER_WFS_ARMS],
                     unit == prev ? "self" : "other", unit / BUSTER_WFS_ARMS, prev / BUSTER_WFS_ARMS) > 0;
        prev = unit;
    }
    for (int r = 1; ok && r <= rounds; r += 1)
    {
        const uint8_t* const sched = (wrong_round == r && wrong_sched != NULL) ? wrong_sched : sample_sched;
        for (int slot = 0; ok && slot < slots; slot += 1)
        {
            const uint32_t unit = sched[slot];
            const uint32_t arm = unit % BUSTER_WFS_ARMS;
            const uint32_t place = ((uint32_t)slot / 2u) % BUSTER_WFS_ARMS;
            const bool self = (slot & 1) != 0;
            const bool is_head = arm == 1u || arm == 2u;
            const uint64_t wall_ns = !self ? (is_head ? UINT64_C(110000000) : UINT64_C(190000000))
                                           : (is_head ? (q_bp * f_bp[place] + (r <= elevated_rounds ? UINT64_C(2000000) : UINT64_C(0)))
                                                      : (UINT64_C(10000) * f_bp[place]));
            ok = fprintf(file, "sample round=%d slot=%d label=%s prev=%s state=%s wall_ns=%llu faults=0 rss_kb=0 copy=%u prev_copy=%u\n",
                         r, slot, wfs_labels[arm], wfs_labels[prev % BUSTER_WFS_ARMS], self ? "self" : "other",
                         (unsigned long long)wall_ns, unit / BUSTER_WFS_ARMS, prev / BUSTER_WFS_ARMS) > 0;
            prev = unit;
        }
    }
    if (ok && receipt_bytes != NULL && receipt_len > 0u)
    {
        ok = fwrite(receipt_bytes, 1u, receipt_len, file) == receipt_len;
    }
    return file != NULL && fclose(file) == 0 && ok;
}

static void wfs_test_fill_pair_buf(WfbPairSample* out, int copies, int rounds, uint64_t q_bp, const uint64_t f_bp[4],
                                   const uint8_t* sched, int elevated_rounds)
{
    const uint32_t units = BUSTER_WFS_ARMS * (uint32_t)copies;
    const uint32_t slots = 2u * units;
    uint32_t prev = units - 1u;
    for (int r = 0; r <= rounds; r += 1)
    {
        for (uint32_t slot = 0u; slot < slots; slot += 1u)
        {
            const uint32_t unit = sched[slot];
            const uint32_t arm = unit % BUSTER_WFS_ARMS;
            const uint32_t place = (slot / 2u) % BUSTER_WFS_ARMS;
            const bool self = (slot & 1u) != 0u;
            const bool is_head = arm == 1u || arm == 2u;
            const uint64_t wall_ns = r == 0 ? UINT64_C(160000000)
                                   : !self  ? (is_head ? UINT64_C(110000000) : UINT64_C(190000000))
                                            : (is_head ? (q_bp * f_bp[place] + (r <= elevated_rounds ? UINT64_C(2000000) : UINT64_C(0)))
                                                       : (UINT64_C(10000) * f_bp[place]));
            out[(uint32_t)r * slots + slot] = (WfbPairSample){
                .wall_ns = wall_ns,
                .round = (uint32_t)r,
                .arm = (uint8_t)unit,
                .prev = (uint8_t)prev,
            };
            prev = unit;
        }
    }
}

static WfsRatio wfs_test_read_file(const char* path, const char* receipt_base, int copies)
{
    FILE* const file = fopen(path, "rb");
    const WfsRatio got = wfs_read(file, receipt_base, copies);
    if (file != NULL)
    {
        fclose(file);
    }
    return got;
}

// Done when 1 (#7192): checks all four exact issue-#7192 table rows on first pass (2 sets), retest (4 sets), and
// every early-stop checkpoint 13..23 (all four have q >= 1.008 and must refuse early stop and fake short receipts),
// plus all four slow-place patterns at q = 1.0060 for genuine early stopping at 13 and all other legal checkpoints
// 15..23 (first pass only, full retest only), single-slot odd-set checks and asymmetric slow-middle checks at
// q = 1.0060, exact boundary equality at 1.0075 (refuse early stop) and 1.0100 (within gate), and unrounded gate
// comparison (1.01004 prints 1.0100 yet fails the 1.01 gate).
static bool wfs_test_alt_table(const char* work)
{
    static const uint8_t literal_two[16] = {
        0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u,
        6u, 6u, 7u, 7u, 4u, 4u, 5u, 5u,
    };
    static const uint8_t literal_four[32] = {
        0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u,
        6u, 6u, 7u, 7u, 4u, 4u, 5u, 5u,
        8u, 8u, 9u, 9u, 10u, 10u, 11u, 11u,
        14u, 14u, 15u, 15u, 12u, 12u, 13u, 13u,
    };
    static const uint8_t literal_old_two[16] = {
        0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u,
        4u, 4u, 5u, 5u, 6u, 6u, 7u, 7u,
    };
    static const struct
    {
        const char* label;
        uint64_t q_bp;
        uint64_t f_bp[4];
        const char* old_4dp;
        const char* new_6dp;
        bool over;
    } rows[4] = {
        { "[1.0035,1,1,1.0035]", 10120u, { 10035u, 10000u, 10000u, 10035u }, "1.0085", "1.012000", true },
        { "[1.007,1,1,1]      ", 10120u, { 10070u, 10000u, 10000u, 10000u }, "1.0085", "1.012000", true },
        { "[1.0035,1,1,1.0035]", 10105u, { 10035u, 10000u, 10000u, 10035u }, "1.0070", "1.010500", true },
        { "[1,1.007,1,1]      ", 10080u, { 10000u, 10070u, 10000u, 10000u }, "1.0115", "1.008000", false },
    };
    static const int checkpoints[6] = { 13, 15, 17, 19, 21, 23 };
    char raw_path[4096];
    const bool path_ok = snprintf(raw_path, sizeof(raw_path), "%s/alt-table.raw", work) < (int)sizeof(raw_path);
    const char* const rcpt_base_2 = "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2";
    const char* const rcpt_base_4 = "complete sweep=0123456789abcdef cell=p0-sqlite3-again copies=4";
    WfbPairSample buf[26 * 32];
    const WfbPairConfig cfg2 = { .reps = BUSTER_WFS_ROUNDS, .repeat = 2, .copies = BUSTER_WFS_COPIES };
    const WfbPairConfig cfg4 = { .reps = BUSTER_WFS_ROUNDS, .repeat = 2, .copies = BUSTER_WFS_COPIES_AGAIN };
    bool ok_rows = path_ok;
    printf("wf_bench --self-test: #7192 four-row table (exact integer ns, base=100000000):\n");
    for (size_t i = 0u; ok_rows && i < 4u; i += 1u)
    {
        const uint64_t* const f = rows[i].f_bp;
        const double want_q = (double)rows[i].q_bp / 10000.0;
        const double want_ctrl = (double)(f[3] + f[1]) / (double)(f[0] + f[2]);
        // Independent recomputation from sums of per-copy medians for a balanced pair of sets.
        const double indep_main = (double)(UINT64_C(10000) * (f[0] + f[2] + f[3] + f[1]));
        const double indep_head = (double)(rows[i].q_bp * (f[1] + f[3] + f[2] + f[0]));
        const double indep_ratio = indep_head / indep_main;
        char rcpt_old[256];
        char rcpt_new2[256];
        char rcpt_new4[256];
        snprintf(rcpt_old, sizeof(rcpt_old), "%s rounds=25\n", rcpt_base_2);
        snprintf(rcpt_new2, sizeof(rcpt_new2), "%s order=%s rounds=25\n", rcpt_base_2, BUSTER_WFS_ORDER_ALT);
        snprintf(rcpt_new4, sizeof(rcpt_new4), "%s order=%s rounds=25\n", rcpt_base_4, BUSTER_WFS_ORDER_ALT);
        ok_rows = wfs_test_write_exact_raw(raw_path, 2, 25, rows[i].q_bp, f, literal_old_two, literal_old_two, 0, NULL, 0, rcpt_old, strlen(rcpt_old));
        const WfsRatio old_got = ok_rows ? wfs_test_read_file(raw_path, rcpt_base_2, 2) : (WfsRatio){ 0 };
        char old_fmt[32];
        snprintf(old_fmt, sizeof(old_fmt), "%.4f", old_got.ratio);
        ok_rows = ok_rows && old_got.read && old_got.order == WFS_ORDER_FIXED && old_got.rounds == 25 && strcmp(old_fmt, rows[i].old_4dp) == 0;
        ok_rows = ok_rows && wfs_test_write_exact_raw(raw_path, 2, 25, rows[i].q_bp, f, literal_two, literal_two, 0, NULL, 0, rcpt_new2, strlen(rcpt_new2));
        const WfsRatio new2 = ok_rows ? wfs_test_read_file(raw_path, rcpt_base_2, 2) : (WfsRatio){ 0 };
        char new2_fmt[32];
        snprintf(new2_fmt, sizeof(new2_fmt), "%.6f", new2.ratio);
        ok_rows = ok_rows && new2.read && new2.order == WFS_ORDER_ALTERNATING && new2.rounds == 25 &&
                  strcmp(new2_fmt, rows[i].new_6dp) == 0 && fabs(new2.ratio - want_q) < 1e-12 &&
                  fabs(new2.ratio - indep_ratio) < 1e-12 && fabs(new2.control - want_ctrl) < 1e-12 &&
                  (new2.ratio > BUSTER_WFS_LIMIT) == rows[i].over;
        ok_rows = ok_rows && wfs_test_write_exact_raw(raw_path, 4, 25, rows[i].q_bp, f, literal_four, literal_four, 0, NULL, 0, rcpt_new4, strlen(rcpt_new4));
        const WfsRatio new4 = ok_rows ? wfs_test_read_file(raw_path, rcpt_base_4, 4) : (WfsRatio){ 0 };
        char new4_fmt[32];
        snprintf(new4_fmt, sizeof(new4_fmt), "%.6f", new4.ratio);
        ok_rows = ok_rows && new4.read && new4.order == WFS_ORDER_ALTERNATING && new4.rounds == 25 &&
                  strcmp(new4_fmt, rows[i].new_6dp) == 0 && fabs(new4.ratio - want_q) < 1e-12 &&
                  fabs(new4.ratio - indep_ratio) < 1e-12 && fabs(new4.control - want_ctrl) < 1e-12 &&
                  (new4.ratio > BUSTER_WFS_LIMIT) == rows[i].over;
        wfs_test_fill_pair_buf(buf, 2, 25, rows[i].q_bp, f, literal_two, 0);
        for (size_t c = 0u; ok_rows && c < 6u; c += 1u)
        {
            const int cp = checkpoints[c];
            char fake_short[256];
            snprintf(fake_short, sizeof(fake_short), "%s order=%s rounds=%d\n", rcpt_base_2, BUSTER_WFS_ORDER_ALT, cp);
            const bool live_stop = wfs_pair_clear(&cfg2, wfs_labels, 4, buf, cp);
            const bool wrote = wfs_test_write_exact_raw(raw_path, 2, cp, rows[i].q_bp, f, literal_two, literal_two, 0, NULL, 0, fake_short, strlen(fake_short));
            const WfsRatio fake = wrote ? wfs_test_read_file(raw_path, rcpt_base_2, 2) : (WfsRatio){ 0 };
            ok_rows = wrote && !live_stop && !fake.read;
        }
        printf("  q=%.4f %s | old=%.4f new2=%.6f new4=%.6f ctrl=%.6f gate=%s early_stop=refused(13..23)\n",
               want_q, rows[i].label, old_got.ratio, new2.ratio, new4.ratio, new2.control, new2.ratio > BUSTER_WFS_LIMIT ? "over" : "within");
    }
    // David's 2026-12-31 clarification: same four slow-place patterns with q=1.0060 for genuine early stopping at
    // round 13 and every other legal checkpoint 15..23, and full 25-round retest only. Tracked independently of
    // ok_rows so genuine early-stop and single-slot failures always report on their own.
    bool ok_10060 = path_ok;
    printf("wf_bench --self-test: #7192 genuine early-stop rows (q=1.0060, same four slow-place patterns):\n");
    for (size_t i = 0u; ok_10060 && i < 4u; i += 1u)
    {
        const uint64_t* const f = rows[i].f_bp;
        const double want_ctrl = (double)(f[3] + f[1]) / (double)(f[0] + f[2]);
        for (size_t c = 0u; ok_10060 && c < 6u; c += 1u)
        {
            const int cp = checkpoints[c];
            const int elevated = cp - BUSTER_WFS_MEDIAN; // 13 baseline rounds appear only at exact checkpoint cp
            wfs_test_fill_pair_buf(buf, 2, cp, 10060u, f, literal_two, elevated);
            ok_10060 = !wfs_pair_clear(&cfg2, wfs_labels, 4, buf, 12);
            for (size_t prev_c = 0u; ok_10060 && prev_c < c; prev_c += 1u)
            {
                const int pcp = checkpoints[prev_c];
                char early_rcpt[256];
                snprintf(early_rcpt, sizeof(early_rcpt), "%s order=%s rounds=%d\n", rcpt_base_2, BUSTER_WFS_ORDER_ALT, pcp);
                ok_10060 = !wfs_pair_clear(&cfg2, wfs_labels, 4, buf, pcp) &&
                           wfs_test_write_exact_raw(raw_path, 2, pcp, 10060u, f, literal_two, literal_two, 0, NULL, elevated, early_rcpt, strlen(early_rcpt)) &&
                           !wfs_test_read_file(raw_path, rcpt_base_2, 2).read;
            }
            char good_rcpt[256];
            snprintf(good_rcpt, sizeof(good_rcpt), "%s order=%s rounds=%d\n", rcpt_base_2, BUSTER_WFS_ORDER_ALT, cp);
            ok_10060 = ok_10060 && wfs_pair_clear(&cfg2, wfs_labels, 4, buf, cp) &&
                       wfs_test_write_exact_raw(raw_path, 2, cp, 10060u, f, literal_two, literal_two, 0, NULL, elevated, good_rcpt, strlen(good_rcpt));
            const WfsRatio got = ok_10060 ? wfs_test_read_file(raw_path, rcpt_base_2, 2) : (WfsRatio){ 0 };
            ok_10060 = ok_10060 && got.read && got.order == WFS_ORDER_ALTERNATING && got.rounds == cp &&
                       fabs(got.ratio - 1.006) < 1e-12 && fabs(got.control - want_ctrl) < 1e-12 && got.ratio <= BUSTER_WFS_LIMIT;
            if (ok_10060 && c == 0u)
            {
                printf("  q=1.0060 %s | stop13=%.6f (rounds=%d) checkpoints(15..23)=1.006000 ctrl=%.6f gate=within retest=25-only\n",
                       rows[i].label, got.ratio, got.rounds, got.control);
            }
        }
        // Retest (4 sets) must never stop early even at q=1.0060; only full 25 rounds are accepted.
        wfs_test_fill_pair_buf(buf, 4, 25, 10060u, f, literal_four, 0);
        for (size_t c = 0u; ok_10060 && c < 6u; c += 1u)
        {
            const int cp = checkpoints[c];
            char short4[256];
            snprintf(short4, sizeof(short4), "%s order=%s rounds=%d\n", rcpt_base_4, BUSTER_WFS_ORDER_ALT, cp);
            ok_10060 = !wfs_pair_clear(&cfg4, wfs_labels, 4, buf, cp) &&
                       wfs_test_write_exact_raw(raw_path, 4, cp, 10060u, f, literal_four, literal_four, 0, NULL, 0, short4, strlen(short4)) &&
                       !wfs_test_read_file(raw_path, rcpt_base_4, 4).read;
        }
        char full4[256];
        snprintf(full4, sizeof(full4), "%s order=%s rounds=25\n", rcpt_base_4, BUSTER_WFS_ORDER_ALT);
        ok_10060 = ok_10060 && wfs_test_write_exact_raw(raw_path, 4, 25, 10060u, f, literal_four, literal_four, 0, NULL, 0, full4, strlen(full4));
        const WfsRatio ret4 = ok_10060 ? wfs_test_read_file(raw_path, rcpt_base_4, 4) : (WfsRatio){ 0 };
        ok_10060 = ok_10060 && ret4.read && ret4.order == WFS_ORDER_ALTERNATING && ret4.rounds == 25 && fabs(ret4.ratio - 1.006) < 1e-12;
    }
    // Single-slot odd-set checks and asymmetric slow-middle check at q=1.0060:
    // If wfs_pair_clear accumulates set 1 by physical quartet place instead of logical arm:
    // 1) [1,1.016,1,1] at q=1.0060 reads (1.016+1)/2 = 1.008000 >= 1.0075 (wrongly refuses a clear stop);
    // 2) on flat q=1.0060, placing all of set 1 in physical buckets puts one main pair and one head pair on each side
    //    (401.2M ns per side before the +0.7M bump):
    //    slots 9 (H'1) & 15 (H1) read true 403.1M/400.0M = 1.007750 (must refuse) vs mutant 401.2M/401.9M = 0.998258 (wrongly allows);
    //    slots 11 (M'1) & 13 (M1) read true 402.4M/400.7M = 1.004243 (must allow) vs mutant 401.9M/401.2M = 1.001745 (also allows;
    //    contrasts true verdicts between odd head slots and odd main slots).
    bool ok_slot_flip = path_ok;
    const uint64_t f_asym[4] = { 10000u, 10160u, 10000u, 10000u };
    char asym_rcpt[256];
    snprintf(asym_rcpt, sizeof(asym_rcpt), "%s order=%s rounds=13\n", rcpt_base_2, BUSTER_WFS_ORDER_ALT);
    wfs_test_fill_pair_buf(buf, 2, 13, 10060u, f_asym, literal_two, 0);
    const WfsRatio asym_got = (ok_slot_flip && wfs_test_write_exact_raw(raw_path, 2, 13, 10060u, f_asym, literal_two, literal_two, 0, NULL, 0, asym_rcpt, strlen(asym_rcpt)))
                                  ? wfs_test_read_file(raw_path, rcpt_base_2, 2)
                                  : (WfsRatio){ 0 };
    ok_slot_flip = ok_slot_flip && wfs_pair_clear(&cfg2, wfs_labels, 4, buf, 13) && asym_got.read &&
                   asym_got.order == WFS_ORDER_ALTERNATING && asym_got.rounds == 13 && fabs(asym_got.ratio - 1.006) < 1e-12;
    const uint64_t f_flat_one[4] = { 10000u, 10000u, 10000u, 10000u };
    static const struct
    {
        uint32_t slot;
        bool want_clear;
    } slot_flips[4] = {
        { 9u, false },  // H'1 at phys 0 (logical head): +0.7M -> true 403.1M/400.0M = 1.007750 (refuse), mutant 401.2M/401.9M = 0.998258 (wrongly allow)
        { 11u, true },  // M'1 at phys 1 (logical main): +0.7M -> true 402.4M/400.7M = 1.004243 (allow),  mutant 401.9M/401.2M = 1.001745 (also allow)
        { 13u, true },  // M1  at phys 2 (logical main): +0.7M -> true 402.4M/400.7M = 1.004243 (allow),  mutant 401.9M/401.2M = 1.001745 (also allow)
        { 15u, false }, // H1  at phys 3 (logical head): +0.7M -> true 403.1M/400.0M = 1.007750 (refuse), mutant 401.2M/401.9M = 0.998258 (wrongly allow)
    };
    for (size_t s = 0u; ok_slot_flip && s < 4u; s += 1u)
    {
        wfs_test_fill_pair_buf(buf, 2, 13, 10060u, f_flat_one, literal_two, 0);
        for (int r = 1; r <= 13; r += 1)
        {
            buf[(uint32_t)r * 16u + slot_flips[s].slot].wall_ns += UINT64_C(700000);
        }
        ok_slot_flip = wfs_pair_clear(&cfg2, wfs_labels, 4, buf, 13) == slot_flips[s].want_clear;
    }
    printf("wf_bench --self-test: #7192 genuine early-stop single-slot/asymmetric checks (q=1.0060): %s\n", ok_slot_flip ? "PASS" : "FAIL");
    // Exact boundary equality: 1.0075 refuses early stop at every checkpoint; 1.0100 is within the 1.01 gate.
    bool ok_bounds = path_ok;
    const uint64_t* const f_ends = rows[0].f_bp;
    static const struct
    {
        uint64_t q_bp;
        const char* fmt;
        bool expect_over;
    } boundaries[2] = {
        { 10075u, "1.007500", false },
        { 10100u, "1.010000", false },
    };
    for (size_t b = 0u; ok_bounds && b < 2u; b += 1u)
    {
        wfs_test_fill_pair_buf(buf, 2, 25, boundaries[b].q_bp, f_ends, literal_two, 0);
        for (size_t c = 0u; ok_bounds && c < 6u; c += 1u)
        {
            const int cp = checkpoints[c];
            char fake_short[256];
            snprintf(fake_short, sizeof(fake_short), "%s order=%s rounds=%d\n", rcpt_base_2, BUSTER_WFS_ORDER_ALT, cp);
            ok_bounds = !wfs_pair_clear(&cfg2, wfs_labels, 4, buf, cp) &&
                        wfs_test_write_exact_raw(raw_path, 2, cp, boundaries[b].q_bp, f_ends, literal_two, literal_two, 0, NULL, 0, fake_short, strlen(fake_short)) &&
                        !wfs_test_read_file(raw_path, rcpt_base_2, 2).read;
        }
        char full2[256];
        snprintf(full2, sizeof(full2), "%s order=%s rounds=25\n", rcpt_base_2, BUSTER_WFS_ORDER_ALT);
        ok_bounds = ok_bounds && wfs_test_write_exact_raw(raw_path, 2, 25, boundaries[b].q_bp, f_ends, literal_two, literal_two, 0, NULL, 0, full2, strlen(full2));
        const WfsRatio got = ok_bounds ? wfs_test_read_file(raw_path, rcpt_base_2, 2) : (WfsRatio){ 0 };
        char fmt[32];
        snprintf(fmt, sizeof(fmt), "%.6f", got.ratio);
        ok_bounds = ok_bounds && got.read && got.order == WFS_ORDER_ALTERNATING && got.rounds == 25 &&
                    strcmp(fmt, boundaries[b].fmt) == 0 && (got.ratio > BUSTER_WFS_LIMIT) == boundaries[b].expect_over;
    }
    printf("wf_bench --self-test: #7192 boundary equality: 1.007500 early_stop=refused(13..23) gate=within; 1.010000 early_stop=refused(13..23) gate=within (%s)\n", ok_bounds ? "PASS" : "FAIL");
    // End-to-end wfs_next/wfs_print gate check at exact 1.0100 (allowed, no retest, exit 0), unrounded 1.01004
    // (prints 1.0100 yet exceeds 1.01 -> requires retest and exits 1), and 1.0105 (over, exit 1).
    char gdir[4096];
    char sub[4096];
    char out_path[4096];
    bool ok_gate = snprintf(gdir, sizeof(gdir), "%s/alt-gate", work) < (int)sizeof(gdir) &&
                   wfs_shell("rm -rf '%s' && mkdir -p '%s/raw'", gdir, gdir) == 0 &&
                   snprintf(sub, sizeof(sub), "%s/machine", gdir) < (int)sizeof(sub) &&
                   wfs_test_file(sub, "AMD Ryzen 7 9700X 8-Core Processor\n") &&
                   snprintf(sub, sizeof(sub), "%s/manifest", gdir) < (int)sizeof(sub) &&
                   wfs_test_file(sub, "sqlite3 - aaaa1111 bbbb2222\n");
    WfsSettings gs = ok_gate ? wfs_settings(gdir) : (WfsSettings){ 0 };
    for (uint32_t pad = 0u; ok_gate && pad < BUSTER_WFS_PADS; pad += 1u)
    {
        const WfsCell cell = { .pad = pad, .corpus = 0u };
        char cname[256];
        char rbuf[512];
        char rline[544];
        ok_gate = wfs_name_buf(cname, sizeof(cname), &gs, cell) && wfs_receipt_buf(rbuf, sizeof(rbuf), &gs, cell) &&
                  snprintf(rline, sizeof(rline), "%s rounds=25\n", rbuf) < (int)sizeof(rline) &&
                  snprintf(sub, sizeof(sub), "%s/raw/%s.raw", gdir, cname) < (int)sizeof(sub) &&
                  wfs_test_write_exact_raw(sub, 2, 25, 10100u, f_ends, literal_two, literal_two, 0, NULL, 0, rline, strlen(rline));
    }
    int rc_eq = -1;
    char* const eq_out = (ok_gate && snprintf(out_path, sizeof(out_path), "%s/alt-gate-eq.txt", work) < (int)sizeof(out_path))
                             ? wfs_test_capture_print(gdir, &gs, out_path, &rc_eq)
                             : NULL;
    ok_gate = ok_gate && !wfs_next(gdir, &gs, 0u).left && rc_eq == 0 && eq_out != NULL &&
              strstr(eq_out, "Within the 1% gate: the slowest placement reads 1.0100.") != NULL &&
              strstr(eq_out, "evidence result speed buster-cc sqlite3 within 1.0100\n") != NULL;
    free(eq_out);
    // Unrounded 1.01004 (prints 1.0100 yet > 1.01) triggers retest and fails the gate.
    const WfsCell p0 = { .pad = 0u, .corpus = 0u };
    const WfsCell p0_again = { .pad = 0u, .corpus = 0u, .again = true };
    char p0_name[256];
    char p0a_name[256];
    char rbuf_p0[512];
    char rbuf_p0a[512];
    char r_p0[544];
    char r_p0a[544];
    char p0_path[4096];
    char p0a_path[4096];
    ok_gate = ok_gate && wfs_name_buf(p0_name, sizeof(p0_name), &gs, p0) && wfs_name_buf(p0a_name, sizeof(p0a_name), &gs, p0_again) &&
              wfs_receipt_buf(rbuf_p0, sizeof(rbuf_p0), &gs, p0) && wfs_receipt_buf(rbuf_p0a, sizeof(rbuf_p0a), &gs, p0_again) &&
              snprintf(r_p0, sizeof(r_p0), "%s rounds=25\n", rbuf_p0) < (int)sizeof(r_p0) &&
              snprintf(r_p0a, sizeof(r_p0a), "%s rounds=25\n", rbuf_p0a) < (int)sizeof(r_p0a) &&
              snprintf(p0_path, sizeof(p0_path), "%s/raw/%s.raw", gdir, p0_name) < (int)sizeof(p0_path) &&
              snprintf(p0a_path, sizeof(p0a_path), "%s/raw/%s.raw", gdir, p0a_name) < (int)sizeof(p0a_path);
    // Write p0 with head=101004000, main=100000000 (ratio 1.01004, prints 1.0100, unrounded > 1.01).
    const uint64_t f_unrounded[4] = { 10000u, 10000u, 10000u, 10000u };
    ok_gate = ok_gate && wfs_test_write_exact_raw(p0_path, 2, 25, 10100u, f_unrounded, literal_two, literal_two, 0, NULL, 0, r_p0, strlen(r_p0)) &&
              wfs_shell("sed -i 's/wall_ns=101000000 /wall_ns=101004000 /g' '%s'", p0_path) == 0 &&
              wfs_test_next(gdir, &gs, p0_again) &&
              wfs_test_write_exact_raw(p0a_path, 4, 25, 10100u, f_unrounded, literal_four, literal_four, 0, NULL, 0, r_p0a, strlen(r_p0a)) &&
              wfs_shell("sed -i 's/wall_ns=101000000 /wall_ns=101004000 /g' '%s'", p0a_path) == 0;
    int rc_unr = -1;
    char* const unr_out = (ok_gate && snprintf(out_path, sizeof(out_path), "%s/alt-gate-unr.txt", work) < (int)sizeof(out_path))
                              ? wfs_test_capture_print(gdir, &gs, out_path, &rc_unr)
                              : NULL;
    ok_gate = ok_gate && rc_unr == 1 && unr_out != NULL &&
              strstr(unr_out, "**Over the 1% gate**: the slowest placement reads 1.0100.") != NULL &&
              strstr(unr_out, "evidence result speed buster-cc sqlite3 over 1.0100\n") != NULL;
    free(unr_out);
    ok_gate = ok_gate && wfs_test_write_exact_raw(p0_path, 2, 25, 10105u, f_ends, literal_two, literal_two, 0, NULL, 0, r_p0, strlen(r_p0)) &&
              wfs_test_write_exact_raw(p0a_path, 4, 25, 10105u, f_ends, literal_four, literal_four, 0, NULL, 0, r_p0a, strlen(r_p0a));
    int rc_over = -1;
    char* const over_out = (ok_gate && snprintf(out_path, sizeof(out_path), "%s/alt-gate-over.txt", work) < (int)sizeof(out_path))
                               ? wfs_test_capture_print(gdir, &gs, out_path, &rc_over)
                               : NULL;
    ok_gate = ok_gate && rc_over == 1 && over_out != NULL &&
              strstr(over_out, "**Over the 1% gate**: the slowest placement reads 1.0105.") != NULL &&
              strstr(over_out, "evidence result speed buster-cc sqlite3 over 1.0105\n") != NULL;
    free(over_out);
    wfs_settings_free(&gs);
    return ok_rows && ok_10060 && ok_slot_flip && ok_bounds && ok_gate;
}

// Runs wfb_pair_main in an isolated child process with a tracer script that logs each executed copy's inode and path,
// then verifies independent file identity and the exact literal per-round execution schedule across first, warmup and
// counted rounds.
static bool wfs_test_live_schedule_case(const char* work, const char* tag, int copies, int reps, const char* sweep_receipt, const uint8_t* literal_sched)
{
    char tracer[4096];
    char trace_log[4096];
    char raw_log[4096];
    const bool staged = snprintf(tracer, sizeof(tracer), "%s/trace-%s.sh", work, tag) < (int)sizeof(tracer) &&
                        snprintf(trace_log, sizeof(trace_log), "%s/trace-%s.log", work, tag) < (int)sizeof(trace_log) &&
                        snprintf(raw_log, sizeof(raw_log), "%s/trace-%s.raw", work, tag) < (int)sizeof(raw_log) &&
                        wfs_test_file(tracer, "#!/bin/sh\nstat -c '%i %n' \"$0\" >> \"$WF_TRACE_LOG\"\n") && chmod(tracer, 0755) == 0;
    bool ok = staged;
    if (ok)
    {
        (void)unlink(trace_log);
        (void)unlink(raw_log);
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            const int null_fd = open("/dev/null", O_WRONLY);
            if (null_fd >= 0)
            {
                (void)dup2(null_fd, STDOUT_FILENO);
                (void)dup2(null_fd, STDERR_FILENO);
                close(null_fd);
            }
            setenv("WF_TRACE_LOG", trace_log, 1);
            char* groups[] = {
                (char*)"main", tracer, (char*)":::",
                (char*)"head", tracer, (char*)":::",
                (char*)"head-again", tracer, (char*)":::",
                (char*)"main-again", tracer, NULL,
            };
            const WfbPairConfig cfg = {
                .cpu = 0,
                .reps = reps,
                .repeat = 2,
                .copies = copies,
                .copy_dir = work,
                .raw_path = raw_log,
                .sweep_receipt = sweep_receipt,
                .sibling = -1,
                .sib_max = 100.0,
            };
            _exit(wfb_pair_main(groups, (int)(sizeof(groups) / sizeof(groups[0])) - 1, &cfg));
        }
        int status = 0;
        ok = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    if (ok)
    {
        const uint32_t units = BUSTER_WFS_ARMS * (uint32_t)copies;
        const uint32_t slots = 2u * units;
        const uint32_t want_lines = units + (uint32_t)(reps + 1) * slots;
        unsigned long long unit_inos[16] = { 0 };
        char unit_paths[16][512];
        FILE* const tf = fopen(trace_log, "r");
        ok = tf != NULL;
        uint32_t line_no = 0u;
        char buf[1024];
        while (ok && fgets(buf, sizeof(buf), tf) != NULL)
        {
            unsigned long long ino = 0u;
            char pbuf[512] = "";
            ok = sscanf(buf, "%llu %511s", &ino, pbuf) == 2 && ino != 0u && line_no < want_lines;
            if (ok && line_no < units)
            {
                unit_inos[line_no] = ino;
                snprintf(unit_paths[line_no], sizeof(unit_paths[line_no]), "%s", pbuf);
                for (uint32_t j = 0u; ok && j < line_no; j += 1u)
                {
                    ok = unit_inos[j] != ino && strcmp(unit_paths[j], pbuf) != 0 && strlen(unit_paths[j]) == strlen(pbuf);
                }
            }
            else if (ok)
            {
                const uint32_t slot = (line_no - units) % slots;
                const uint32_t want_unit = literal_sched[slot];
                ok = unit_inos[want_unit] == ino && strcmp(unit_paths[want_unit], pbuf) == 0;
            }
            line_no += 1u;
        }
        ok = ok && line_no == want_lines;
        if (tf != NULL)
        {
            fclose(tf);
        }
        // Independently verify every written raw line (first, warmup, sample, closing receipt) and predecessor chain.
        FILE* const rf = ok ? fopen(raw_log, "r") : NULL;
        ok = ok && rf != NULL;
        uint32_t prev = units - 1u;
        for (uint32_t u = 0u; ok && u < units; u += 1u)
        {
            char lbl[64] = "";
            unsigned long long w = 0u;
            long flt = 0;
            int cp = -1;
            ok = fgets(buf, sizeof(buf), rf) != NULL && sscanf(buf, "first label=%63s wall_ns=%llu faults=%ld copy=%d", lbl, &w, &flt, &cp) == 4 &&
                 w != 0u && cp == (int)(u / BUSTER_WFS_ARMS) && strcmp(lbl, wfs_labels[u % BUSTER_WFS_ARMS]) == 0;
        }
        for (int r = 0; ok && r <= reps; r += 1)
        {
            for (uint32_t slot = 0u; ok && slot < slots; slot += 1u)
            {
                const uint32_t u = literal_sched[slot];
                const bool self = (slot & 1u) != 0u;
                int rd = -1;
                int sl = -1;
                int cp = -1;
                int pcp = -1;
                char lbl[64] = "";
                char plbl[64] = "";
                char st[16] = "";
                unsigned long long w = 0u;
                long flt = 0;
                long rss = 0;
                const char* const fmt = r == 0 ? "warmup round=%d slot=%d label=%63s prev=%63s state=%15s wall_ns=%llu faults=%ld rss_kb=%ld copy=%d prev_copy=%d"
                                               : "sample round=%d slot=%d label=%63s prev=%63s state=%15s wall_ns=%llu faults=%ld rss_kb=%ld copy=%d prev_copy=%d";
                ok = fgets(buf, sizeof(buf), rf) != NULL && sscanf(buf, fmt, &rd, &sl, lbl, plbl, st, &w, &flt, &rss, &cp, &pcp) == 10 &&
                     rd == r && sl == (int)slot && w != 0u && cp == (int)(u / BUSTER_WFS_ARMS) && pcp == (int)(prev / BUSTER_WFS_ARMS) &&
                     strcmp(lbl, wfs_labels[u % BUSTER_WFS_ARMS]) == 0 && strcmp(plbl, wfs_labels[prev % BUSTER_WFS_ARMS]) == 0 &&
                     strcmp(st, self ? "self" : "other") == 0;
                prev = u;
            }
        }
        if (ok && sweep_receipt != NULL)
        {
            char want_last[544];
            ok = snprintf(want_last, sizeof(want_last), "%s rounds=%d\n", sweep_receipt, reps) < (int)sizeof(want_last) &&
                 fgets(buf, sizeof(buf), rf) != NULL && strcmp(buf, want_last) == 0 && fgets(buf, sizeof(buf), rf) == NULL;
        }
        else if (ok)
        {
            ok = fgets(buf, sizeof(buf), rf) == NULL;
        }
        if (rf != NULL)
        {
            fclose(rf);
        }
    }
    return ok;
}

// Verifies that wfb_pair_main refuses a bad or mismatched --sweep-receipt with exit 2, zero spawns and no raw file.
static bool wfs_test_live_receipt_refusal(const char* work, const char* tag, int copies, int repeat, int arms, const char* sweep_receipt)
{
    char tracer[4096];
    char trace_log[4096];
    char raw_log[4096];
    bool ok = snprintf(tracer, sizeof(tracer), "%s/refuse-%s.sh", work, tag) < (int)sizeof(tracer) &&
              snprintf(trace_log, sizeof(trace_log), "%s/refuse-%s.log", work, tag) < (int)sizeof(trace_log) &&
              snprintf(raw_log, sizeof(raw_log), "%s/refuse-%s.raw", work, tag) < (int)sizeof(raw_log) &&
              wfs_test_file(tracer, "#!/bin/sh\necho spawned >> \"$WF_TRACE_LOG\"\n") && chmod(tracer, 0755) == 0;
    if (ok)
    {
        (void)unlink(trace_log);
        (void)unlink(raw_log);
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            const int null_fd = open("/dev/null", O_WRONLY);
            if (null_fd >= 0)
            {
                (void)dup2(null_fd, STDOUT_FILENO);
                (void)dup2(null_fd, STDERR_FILENO);
                close(null_fd);
            }
            setenv("WF_TRACE_LOG", trace_log, 1);
            char* groups2[] = { (char*)"main", tracer, (char*)":::", (char*)"head", tracer, NULL };
            char* groups4[] = {
                (char*)"main", tracer, (char*)":::",
                (char*)"head", tracer, (char*)":::",
                (char*)"head-again", tracer, (char*)":::",
                (char*)"main-again", tracer, NULL,
            };
            const WfbPairConfig cfg = {
                .cpu = 0,
                .reps = 2,
                .repeat = repeat,
                .copies = copies,
                .copy_dir = work,
                .raw_path = raw_log,
                .sweep_receipt = sweep_receipt,
                .sibling = -1,
                .sib_max = 100.0,
            };
            _exit(arms == 2 ? wfb_pair_main(groups2, 5, &cfg) : wfb_pair_main(groups4, 11, &cfg));
        }
        int status = 0;
        ok = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 2 &&
             access(trace_log, F_OK) != 0 && access(raw_log, F_OK) != 0;
    }
    return ok;
}

static int wfs_main(const char* self, int count, char** arguments);

// Done when 2 (#7192): independent schedule/predecessor verification (literal tables + live 2-set, 4-set, legacy
// untagged --sweep-receipt, full 25-round production readback, and standalone --pair invariance), plus strict refusals
// (old-under-new, new-under-old, single wrong set in 2-set and 4-set retests, single wrong round, unknown/malformed
// order tokens, numeric overflow/wrap/whitespace/overlong inputs, warmup/predecessor faults, live wfs_pair_clear
// faults, live CLI/--sweep-receipt/--sweep time refusals, and mixed-regime sweeps).
static bool wfs_test_alt_refusals(const char* work)
{
    static const uint8_t literal_two[16] = {
        0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u,
        6u, 6u, 7u, 7u, 4u, 4u, 5u, 5u,
    };
    static const uint8_t literal_four[32] = {
        0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u,
        6u, 6u, 7u, 7u, 4u, 4u, 5u, 5u,
        8u, 8u, 9u, 9u, 10u, 10u, 11u, 11u,
        14u, 14u, 15u, 15u, 12u, 12u, 13u, 13u,
    };
    static const uint8_t literal_old_two[16] = {
        0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u,
        4u, 4u, 5u, 5u, 6u, 6u, 7u, 7u,
    };
    static const uint8_t literal_old_four[32] = {
        0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u,
        4u, 4u, 5u, 5u, 6u, 6u, 7u, 7u,
        8u, 8u, 9u, 9u, 10u, 10u, 11u, 11u,
        12u, 12u, 13u, 13u, 14u, 14u, 15u, 15u,
    };
    bool ok = true;
    // 1. Independent check of schedule mapping functions against literal arrays and receipt-order classification.
    for (uint32_t s = 0u; ok && s < 16u; s += 1u)
    {
        ok = wfb_pair_order_sweep(s, 2u, true) == literal_two[s] &&
             wfb_pair_order_sweep(s, 2u, false) == literal_old_two[s] &&
             wfb_pair_order(s, 2u) == literal_old_two[s];
    }
    for (uint32_t s = 0u; ok && s < 32u; s += 1u)
    {
        ok = wfb_pair_order_sweep(s, 2u, true) == literal_four[s] &&
             wfb_pair_order_sweep(s, 2u, false) == literal_old_four[s] &&
             wfb_pair_order(s, 2u) == literal_old_four[s];
    }
    int parsed_c = -9;
    ok = ok && wfb_sweep_receipt_order(NULL, &parsed_c) == WFB_SWEEP_RECEIPT_NONE && parsed_c == -1 &&
         wfb_sweep_receipt_order("sweep-done", &parsed_c) == WFB_SWEEP_RECEIPT_LEGACY && parsed_c == -1 &&
         wfb_sweep_receipt_order("complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2", &parsed_c) == WFB_SWEEP_RECEIPT_LEGACY && parsed_c == 2 &&
         wfb_sweep_receipt_order("complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2 order=" BUSTER_WFS_ORDER_ALT, &parsed_c) == WFB_SWEEP_RECEIPT_ALT && parsed_c == 2 &&
         wfb_sweep_receipt_order("", NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order(" done order=" BUSTER_WFS_ORDER_ALT, NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order("done  order=" BUSTER_WFS_ORDER_ALT, NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order("done order=fixed", NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order("done order=legacy", NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order("done order=", NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order("done order=" BUSTER_WFS_ORDER_ALT " extra=1", NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order("done order=" BUSTER_WFS_ORDER_ALT " order=" BUSTER_WFS_ORDER_ALT, NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order("done rounds=25", NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order("done copies=4294967298 order=" BUSTER_WFS_ORDER_ALT, NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order("done copies=2 copies=2 order=" BUSTER_WFS_ORDER_ALT, NULL) == WFB_SWEEP_RECEIPT_INVALID &&
         wfb_sweep_receipt_order("done order=" BUSTER_WFS_ORDER_ALT "\n", NULL) == WFB_SWEEP_RECEIPT_INVALID;
    // 2. Live execution verification with independent per-copy inodes: 2-set sweep, 4-set retest, untagged legacy
    // prefix (must keep fixed schedule!), standalone --pair, plus pre-spawn CLI refusals and --sweep time guard.
    ok = ok && wfs_test_live_schedule_case(work, "sweep2", 2, 2, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2 order=" BUSTER_WFS_ORDER_ALT, literal_two);
    ok = ok && wfs_test_live_schedule_case(work, "sweep4", 4, 2, "complete sweep=0123456789abcdef cell=p0-sqlite3-again copies=4 order=" BUSTER_WFS_ORDER_ALT, literal_four);
    ok = ok && wfs_test_live_schedule_case(work, "legacy2", 2, 2, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2", literal_old_two);
    ok = ok && wfs_test_live_schedule_case(work, "pair2", 2, 1, NULL, literal_old_two);
    ok = ok && wfs_test_live_receipt_refusal(work, "ord-fixed", 2, 2, 4, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2 order=fixed") &&
         wfs_test_live_receipt_refusal(work, "ord-bogus", 2, 2, 4, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2 order=bogus") &&
         wfs_test_live_receipt_refusal(work, "ord-extra", 2, 2, 4, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2 order=" BUSTER_WFS_ORDER_ALT " extra=1") &&
         wfs_test_live_receipt_refusal(work, "has-rounds", 2, 2, 4, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2 rounds=25") &&
         wfs_test_live_receipt_refusal(work, "bad-copies", 2, 2, 4, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=4 order=" BUSTER_WFS_ORDER_ALT) &&
         wfs_test_live_receipt_refusal(work, "legacy-copies", 2, 2, 4, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=4") &&
         wfs_test_live_receipt_refusal(work, "shape-c1", 1, 2, 4, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=1 order=" BUSTER_WFS_ORDER_ALT) &&
         wfs_test_live_receipt_refusal(work, "shape-r1", 2, 1, 4, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2 order=" BUSTER_WFS_ORDER_ALT) &&
         wfs_test_live_receipt_refusal(work, "shape-a2", 2, 2, 2, "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2 order=" BUSTER_WFS_ORDER_ALT);
    // Internal `--sweep time` must refuse untagged legacy or malformed receipts with exit 2 (no silent fallback).
    if (ok)
    {
        static const char* const bad_time_rcpts[2] = {
            "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2",
            "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2 order=fixed",
        };
        for (size_t t = 0u; ok && t < 2u; t += 1u)
        {
            fflush(NULL);
            const pid_t child = fork();
            if (child == 0)
            {
                const int null_fd = open("/dev/null", O_WRONLY);
                if (null_fd >= 0)
                {
                    (void)dup2(null_fd, STDOUT_FILENO);
                    (void)dup2(null_fd, STDERR_FILENO);
                    close(null_fd);
                }
                char* args[2] = { (char*)"time", (char*)bad_time_rcpts[t] };
                _exit(wfs_main("wf_bench", 2, args));
            }
            int status = 0;
            ok = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 2;
        }
    }
    // Live 25-round untagged legacy prefix writes fixed-order samples + legacy receipt and reads back as WFS_ORDER_FIXED.
    if (ok)
    {
        char leg25_raw[4096];
        const char* const leg25_base = "complete sweep=0123456789abcdef cell=p0-sqlite3 copies=2";
        ok = snprintf(leg25_raw, sizeof(leg25_raw), "%s/leg25.raw", work) < (int)sizeof(leg25_raw);
        if (ok)
        {
            fflush(NULL);
            const pid_t child = fork();
            if (child == 0)
            {
                const int null_fd = open("/dev/null", O_WRONLY);
                if (null_fd >= 0)
                {
                    (void)dup2(null_fd, STDOUT_FILENO);
                    (void)dup2(null_fd, STDERR_FILENO);
                    close(null_fd);
                }
                char* groups[] = {
                    (char*)"main", (char*)"/bin/true", (char*)":::",
                    (char*)"head", (char*)"/bin/true", (char*)":::",
                    (char*)"head-again", (char*)"/bin/true", (char*)":::",
                    (char*)"main-again", (char*)"/bin/true", NULL,
                };
                const WfbPairConfig cfg = {
                    .cpu = 0,
                    .reps = BUSTER_WFS_ROUNDS,
                    .repeat = 2,
                    .copies = BUSTER_WFS_COPIES,
                    .copy_dir = work,
                    .raw_path = leg25_raw,
                    .sweep_receipt = leg25_base,
                    .sibling = -1,
                    .sib_max = 100.0,
                };
                _exit(wfb_pair_main(groups, (int)(sizeof(groups) / sizeof(groups[0])) - 1, &cfg));
            }
            int status = 0;
            const bool ran = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
            const WfsRatio leg_got = ran ? wfs_test_read_file(leg25_raw, leg25_base, BUSTER_WFS_COPIES) : (WfsRatio){ 0 };
            ok = ran && leg_got.read && leg_got.order == WFS_ORDER_FIXED && leg_got.rounds == BUSTER_WFS_ROUNDS;
        }
    }
    // Live end-to-end 25-round (or legal early-stop) sweep cell using actual production wfs_receipt_buf and read back
    // through production wfs_ratio.
    if (ok)
    {
        char pdir[4096];
        char psub[4096];
        char praw[4096];
        char pname[256];
        char prcpt[512];
        ok = snprintf(pdir, sizeof(pdir), "%s/live-prod", work) < (int)sizeof(pdir) &&
             wfs_shell("rm -rf '%s' && mkdir -p '%s/raw'", pdir, pdir) == 0 &&
             snprintf(psub, sizeof(psub), "%s/manifest", pdir) < (int)sizeof(psub) &&
             wfs_test_file(psub, "sqlite3 - aaaa1111 bbbb2222\n");
        WfsSettings ps = ok ? wfs_settings(pdir) : (WfsSettings){ 0 };
        const WfsCell pcell = { .pad = 0u, .corpus = 0u };
        ok = ok && wfs_name_buf(pname, sizeof(pname), &ps, pcell) && wfs_receipt_buf(prcpt, sizeof(prcpt), &ps, pcell) &&
             snprintf(praw, sizeof(praw), "%s/raw/%s.raw", pdir, pname) < (int)sizeof(praw);
        if (ok)
        {
            fflush(NULL);
            const pid_t child = fork();
            if (child == 0)
            {
                const int null_fd = open("/dev/null", O_WRONLY);
                if (null_fd >= 0)
                {
                    (void)dup2(null_fd, STDOUT_FILENO);
                    (void)dup2(null_fd, STDERR_FILENO);
                    close(null_fd);
                }
                char* groups[] = {
                    (char*)"main", (char*)"/bin/true", (char*)":::",
                    (char*)"head", (char*)"/bin/true", (char*)":::",
                    (char*)"head-again", (char*)"/bin/true", (char*)":::",
                    (char*)"main-again", (char*)"/bin/true", NULL,
                };
                const WfbPairConfig cfg = {
                    .cpu = 0,
                    .reps = BUSTER_WFS_ROUNDS,
                    .repeat = 2,
                    .copies = BUSTER_WFS_COPIES,
                    .copy_dir = work,
                    .raw_path = praw,
                    .sweep_receipt = prcpt,
                    .sibling = -1,
                    .sib_max = 100.0,
                };
                _exit(wfb_pair_main(groups, (int)(sizeof(groups) / sizeof(groups[0])) - 1, &cfg));
            }
            int status = 0;
            const bool ran = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
            const WfsRatio live_got = ran ? wfs_ratio(pdir, &ps, pcell) : (WfsRatio){ 0 };
            ok = ran && live_got.read && live_got.order == WFS_ORDER_ALTERNATING &&
                 (live_got.rounds == BUSTER_WFS_ROUNDS || wfs_checkpoint(live_got.rounds));
            if (ok)
            {
                printf("wf_bench --self-test: #7192 live 2-set sweep readback PASS (rounds=%d, ratio=%.4f, order=alternating-sets)\n", live_got.rounds, live_got.ratio);
            }
        }
        wfs_settings_free(&ps);
    }
    char raw_path[4096];
    ok = ok && snprintf(raw_path, sizeof(raw_path), "%s/alt-refuse.raw", work) < (int)sizeof(raw_path);
    const uint64_t f_flat[4] = { 10000u, 10000u, 10000u, 10000u };
    // 3. Old order under new receipt & new order under old receipt (2-set 25 & 13 rounds, 4-set 25 rounds).
    const char* const r_old_25 = "done rounds=25\n";
    const char* const r_new_25 = "done order=" BUSTER_WFS_ORDER_ALT " rounds=25\n";
    const char* const r_old_13 = "done rounds=13\n";
    const char* const r_new_13 = "done order=" BUSTER_WFS_ORDER_ALT " rounds=13\n";
    ok = ok && wfs_test_write_exact_raw(raw_path, 2, 25, 10000u, f_flat, literal_old_two, literal_old_two, 0, NULL, 0, r_new_25, strlen(r_new_25)) && !wfs_test_read_file(raw_path, "done", 2).read;
    ok = ok && wfs_test_write_exact_raw(raw_path, 2, 13, 10000u, f_flat, literal_old_two, literal_old_two, 0, NULL, 0, r_new_13, strlen(r_new_13)) && !wfs_test_read_file(raw_path, "done", 2).read;
    ok = ok && wfs_test_write_exact_raw(raw_path, 4, 25, 10000u, f_flat, literal_old_four, literal_old_four, 0, NULL, 0, r_new_25, strlen(r_new_25)) && !wfs_test_read_file(raw_path, "done", 4).read;
    ok = ok && wfs_test_write_exact_raw(raw_path, 2, 25, 10000u, f_flat, literal_two, literal_two, 0, NULL, 0, r_old_25, strlen(r_old_25)) && !wfs_test_read_file(raw_path, "done", 2).read;
    ok = ok && wfs_test_write_exact_raw(raw_path, 2, 13, 10000u, f_flat, literal_two, literal_two, 0, NULL, 0, r_old_13, strlen(r_old_13)) && !wfs_test_read_file(raw_path, "done", 2).read;
    ok = ok && wfs_test_write_exact_raw(raw_path, 4, 25, 10000u, f_flat, literal_four, literal_four, 0, NULL, 0, r_old_25, strlen(r_old_25)) && !wfs_test_read_file(raw_path, "done", 4).read;

    // 4. Single wrong set amid valid sets (both 2-set and 4-set retest, under both new and old receipts).
    for (int copies = 2; ok && copies <= 4; copies += 2)
    {
        const uint8_t* const base_alt = copies == 2 ? literal_two : literal_four;
        const uint8_t* const base_old = copies == 2 ? literal_old_two : literal_old_four;
        for (int bad_set = 0; ok && bad_set < copies; bad_set += 1)
        {
            uint8_t flipped_alt[32];
            uint8_t flipped_old[32];
            memcpy(flipped_alt, base_alt, (size_t)(8 * copies));
            memcpy(flipped_old, base_old, (size_t)(8 * copies));
            for (int k = 0; k < 8; k += 1)
            {
                const int idx = 8 * bad_set + k;
                flipped_alt[idx] = (uint8_t)(flipped_alt[idx] ^ 2u);
                flipped_old[idx] = (uint8_t)(flipped_old[idx] ^ 2u);
            }
            ok = wfs_test_write_exact_raw(raw_path, copies, 25, 10000u, f_flat, flipped_alt, flipped_alt, 0, NULL, 0, r_new_25, strlen(r_new_25)) && !wfs_test_read_file(raw_path, "done", copies).read;
            ok = ok && wfs_test_write_exact_raw(raw_path, copies, 25, 10000u, f_flat, flipped_old, flipped_old, 0, NULL, 0, r_old_25, strlen(r_old_25)) && !wfs_test_read_file(raw_path, "done", copies).read;
        }
    }
    // Single wrong round amid 25 valid rounds (round 13 fixed amid alternating rounds).
    ok = ok && wfs_test_write_exact_raw(raw_path, 2, 25, 10000u, f_flat, literal_two, literal_two, 13, literal_old_two, 0, r_new_25, strlen(r_new_25)) && !wfs_test_read_file(raw_path, "done", 2).read;
    ok = ok && wfs_test_write_exact_raw(raw_path, 4, 25, 10000u, f_flat, literal_four, literal_four, 13, literal_old_four, 0, r_new_25, strlen(r_new_25)) && !wfs_test_read_file(raw_path, "done", 4).read;

    // 5. Unknown or malformed order tokens fail closed against BOTH alternating and fixed samples.
    static const char* const bad_receipts[] = {
        "done order=fixed rounds=25\n",
        "done order=legacy rounds=25\n",
        "done order=alt rounds=25\n",
        "done order=both rounds=25\n",
        "done order= rounds=25\n",
        "done order=alternating-sets-v2 rounds=25\n",
        "done order=alternating-sets extra=1 rounds=25\n",
        "done order=alternating-sets order=alternating-sets rounds=25\n",
        "done rounds=25 order=alternating-sets\n",
        "done order=alternating-sets\n",
        "done order=alternating-sets rounds=25",
        "done order=alternating-sets rounds=25 \n",
    };
    for (size_t i = 0u; ok && i < sizeof(bad_receipts) / sizeof(bad_receipts[0]); i += 1u)
    {
        const size_t len = strlen(bad_receipts[i]);
        ok = wfs_test_write_exact_raw(raw_path, 2, 25, 10000u, f_flat, literal_two, literal_two, 0, NULL, 0, bad_receipts[i], len) && !wfs_test_read_file(raw_path, "done", 2).read;
        ok = ok && wfs_test_write_exact_raw(raw_path, 2, 25, 10000u, f_flat, literal_old_two, literal_old_two, 0, NULL, 0, bad_receipts[i], len) && !wfs_test_read_file(raw_path, "done", 2).read;
    }
    // Embedded NUL byte in receipt line fails closed.
    static const char nul_receipt[] = "done order=alternating-sets\0 rounds=25\n";
    ok = ok && wfs_test_write_exact_raw(raw_path, 2, 25, 10000u, f_flat, literal_two, literal_two, 0, NULL, 0, nul_receipt, sizeof(nul_receipt) - 1u) && !wfs_test_read_file(raw_path, "done", 2).read;

    // 6. Warmup, predecessor boundary, and numeric overflow/wrap/whitespace/overlong faults (UBSan-clean).
    ok = ok && wfs_test_write_exact_raw(raw_path, 2, 25, 10000u, f_flat, literal_old_two, literal_two, 0, NULL, 0, r_new_25, strlen(r_new_25)) && !wfs_test_read_file(raw_path, "done", 2).read;
    static const char* const sed_faults[] = {
        "s/^warmup round=0 slot=0 label=main prev=main-again /warmup round=0 slot=0 label=main prev=head /",
        "s/^warmup round=0 slot=0 \\(.*\\) prev_copy=1$/warmup round=0 slot=0 \\1 prev_copy=0/",
        "/^warmup round=0 slot=15 /d",
        "/^first label=main-again wall_ns=150000000 faults=0 copy=1$/d",
        "s/^sample round=1 slot=0 label=main prev=head /sample round=1 slot=0 label=main prev=main-again /",
        "s/^sample round=2 slot=0 \\(.*\\) prev_copy=1$/sample round=2 slot=0 \\1 prev_copy=0/",
        "s/^sample round=1 slot=8 label=head-again prev=main-again /sample round=1 slot=8 label=head-again prev=head /",
        "s/^sample round=1 slot=9 label=head-again prev=head-again /sample round=1 slot=9 label=head-again prev=main /",
        "s/^sample round=1 slot=0 /sample round=1 slot=-2147483648 /",
        "s/^sample round=1 slot=0 /sample round=1 slot=4294967296 /",
        "s/^sample round=1 slot=0 /sample round=4294967297 slot=0 /",
        "s/^sample round=1 slot=8 \\(.*\\) copy=1 prev_copy=0$/sample round=1 slot=8 \\1 copy=4294967297 prev_copy=0/",
        "s/^sample round=1 slot=9 \\(.*\\) copy=1 prev_copy=1$/sample round=1 slot=9 \\1 copy=1 prev_copy=4294967297/",
        "s/^sample round=1 slot=0 \\(.*\\) wall_ns=190000000 /sample round=1 slot=0 \\1 wall_ns=18446744073709551616 /",
        "s/^sample round=1 slot=0 \\(.*\\) wall_ns=190000000 /sample round=1 slot=0 \\1 wall_ns=-1 /",
        "s/^sample round=1 slot=0 \\(.*\\) wall_ns=190000000 /sample round=1 slot=0 \\1 wall_ns= -1 /",
        "s/^sample round=1 slot=0 /sample round=1 slot= -1 /",
        "s/^sample round=1 slot=8 \\(.*\\) copy=1 /sample round=1 slot=8 \\1 copy= -1 /",
        "s/^sample round=1 slot=9 \\(.*\\) prev_copy=1$/sample round=1 slot=9 \\1 prev_copy= -1/",
        "s/^sample round=1 slot=0 \\(.*\\) copy=0 /sample round=1 slot=0 \\1 copy=+0 /",
        "s/^sample round=1 slot=0 \\(.*\\) copy=0 /sample round=1 slot=0 \\1 copy= 0 /",
        "s/^sample round=1 slot=0 \\(.*\\) wall_ns=190000000 /sample round=1 slot=0 \\1 wall_ns=+190000000 /",
        "s/^first label=main wall_ns=150000000 faults=0 copy=0$/first label=main wall_ns=18446744073709551616 faults=0 copy=0/",
        "s/^first label=main wall_ns=150000000 faults=0 copy=0$/first label=main wall_ns=150000000 faults=0 copy=4294967296/",
        "s/^first label=main wall_ns=150000000 faults=0 copy=0$/first label=main wall_ns= -1 faults=0 copy=0/",
        "s/^warmup round=0 slot=0 /warmup round=0 slot=-2147483648 /",
        "s/^warmup round=0 slot=8 \\(.*\\) copy=1 /warmup round=0 slot=8 \\1 copy=4294967297 /",
        "s/^warmup round=0 slot=9 \\(.*\\) prev_copy=1$/warmup round=0 slot=9 \\1 prev_copy=4294967297/",
        "s/^warmup round=0 slot=0 \\(.*\\) wall_ns=160000000 /warmup round=0 slot=0 \\1 wall_ns=18446744073709551616 /",
        "s/^first label=main-again wall_ns=150000000 faults=0 copy=1$/&\\n&/",
        "s/^warmup round=0 slot=15 .*/&\\n&/",
    };
    for (size_t i = 0u; ok && i < sizeof(sed_faults) / sizeof(sed_faults[0]); i += 1u)
    {
        ok = wfs_test_write_exact_raw(raw_path, 2, 25, 10000u, f_flat, literal_two, literal_two, 0, NULL, 0, r_new_25, strlen(r_new_25)) &&
             wfs_shell("sed -i '%s' '%s'", sed_faults[i], raw_path) == 0 && !wfs_test_read_file(raw_path, "done", 2).read;
    }
    // Surplus first/warmup lines are still tolerated under legacy receipts (bounded counters, no overflow); invalid
    // copies values (INT_MAX, -1) fail closed before computing units/slots (no signed overflow under UBSan).
    ok = ok && wfs_test_write_exact_raw(raw_path, 2, 25, 10000u, f_flat, literal_old_two, literal_old_two, 0, NULL, 0, r_old_25, strlen(r_old_25)) &&
         wfs_shell("sed -i 's/^first label=main-again wall_ns=150000000 faults=0 copy=1$/&\\n&/; s/^warmup round=0 slot=15 .*/&\\n&/' '%s'", raw_path) == 0 &&
         wfs_test_read_file(raw_path, "done", 2).order == WFS_ORDER_FIXED &&
         !wfs_test_read_file(raw_path, "done", INT_MAX).read &&
         !wfs_test_read_file(raw_path, "done", -1).read;
    // Numeric overflow/wrap faults under legacy receipt also fail closed cleanly (no UBSan).
    static const char* const legacy_num_faults[] = {
        "s/^sample round=1 slot=0 /sample round=1 slot=-2147483648 /",
        "s/^sample round=1 slot=8 \\(.*\\) copy=1 /sample round=1 slot=8 \\1 copy=4294967297 /",
        "s/^sample round=1 slot=0 \\(.*\\) wall_ns=190000000 /sample round=1 slot=0 \\1 wall_ns=18446744073709551616 /",
    };
    for (size_t i = 0u; ok && i < sizeof(legacy_num_faults) / sizeof(legacy_num_faults[0]); i += 1u)
    {
        ok = wfs_test_write_exact_raw(raw_path, 2, 25, 10000u, f_flat, literal_old_two, literal_old_two, 0, NULL, 0, r_old_25, strlen(r_old_25)) &&
             wfs_shell("sed -i '%s' '%s'", legacy_num_faults[i], raw_path) == 0 && !wfs_test_read_file(raw_path, "done", 2).read;
    }
    // Overlong line (> 1024 bytes) fails closed with bounded stack storage (no heap growth).
    if (ok)
    {
        FILE* const ovf = fopen(raw_path, "w");
        ok = ovf != NULL;
        if (ok)
        {
            fputs("sample ", ovf);
            for (int k = 0; k < 2048; k += 1)
            {
                fputc('x', ovf);
            }
            fputc('\n', ovf);
            ok = fclose(ovf) == 0 && !wfs_test_read_file(raw_path, "done", 2).read;
        }
    }

    // 7. Live wfs_pair_clear rejects old-order buffer and predecessor boundary faults.
    WfbPairSample pbuf[16 * 16];
    const WfbPairConfig cfg2 = { .reps = BUSTER_WFS_ROUNDS, .repeat = 2, .copies = BUSTER_WFS_COPIES };
    wfs_test_fill_pair_buf(pbuf, 2, 13, 10060u, f_flat, literal_old_two, 0);
    ok = ok && !wfs_pair_clear(&cfg2, wfs_labels, 4, pbuf, 13);
    wfs_test_fill_pair_buf(pbuf, 2, 13, 10060u, f_flat, literal_two, 0);
    ok = ok && wfs_pair_clear(&cfg2, wfs_labels, 4, pbuf, 13);
    pbuf[0].prev = 5u; // wrong first->warmup boundary predecessor (must be 7)
    ok = ok && !wfs_pair_clear(&cfg2, wfs_labels, 4, pbuf, 13);
    pbuf[0].prev = 7u;
    pbuf[16].prev = 7u; // wrong warmup->round1 boundary predecessor (must be 5)
    ok = ok && !wfs_pair_clear(&cfg2, wfs_labels, 4, pbuf, 13);
    pbuf[16].prev = 5u;
    pbuf[16 + 8].prev = 7u; // wrong set0->set1 boundary predecessor (must be 3)
    ok = ok && !wfs_pair_clear(&cfg2, wfs_labels, 4, pbuf, 13);

    // 8. Mixed regimes within one sweep directory refused; consistent old/new ordinary & sweep-v2 reports keep exact
    // order text and PR-vs-diagnostic evidence rules.
    char rdir[4096];
    char rsub[4096];
    char cap_path[4096];
    char cname[256];
    char rbuf[512];
    const WfsFault none = { 0 };
    ok = ok && snprintf(rdir, sizeof(rdir), "%s/regime-check", work) < (int)sizeof(rdir) &&
         wfs_shell("rm -rf '%s' && mkdir -p '%s/raw'", rdir, rdir) == 0 &&
         snprintf(rsub, sizeof(rsub), "%s/machine", rdir) < (int)sizeof(rsub) &&
         wfs_test_file(rsub, "AMD Ryzen 7 9700X 8-Core Processor\n") &&
         snprintf(rsub, sizeof(rsub), "%s/manifest", rdir) < (int)sizeof(rsub) &&
         wfs_test_file(rsub, "sqlite3,shell - aaaa1111 bbbb2222\n");
    WfsSettings ord = ok ? wfs_settings(rdir) : (WfsSettings){ 0 };
    for (uint32_t i = 0u; ok && i < 2u * BUSTER_WFS_PADS; i += 1u)
    {
        const WfsCell cell = { .pad = i / 2u, .corpus = i % 2u };
        ok = wfs_name_buf(cname, sizeof(cname), &ord, cell) && wfs_receipt_buf(rbuf, sizeof(rbuf), &ord, cell) &&
             snprintf(rsub, sizeof(rsub), "%s/raw/%s.raw", rdir, cname) < (int)sizeof(rsub) &&
             wfs_test_samples(rsub, BUSTER_WFS_COPIES, i == 0u ? 13 : BUSTER_WFS_ROUNDS, i == 3u ? 20u : 2u, none, rbuf);
    }
    const WfsCell retest_cell = { .pad = 1u, .corpus = 1u, .again = true };
    ok = ok && wfs_name_buf(cname, sizeof(cname), &ord, retest_cell) && wfs_receipt_buf(rbuf, sizeof(rbuf), &ord, retest_cell) &&
         snprintf(rsub, sizeof(rsub), "%s/raw/%s.raw", rdir, cname) < (int)sizeof(rsub) &&
         wfs_test_samples(rsub, BUSTER_WFS_COPIES_AGAIN, BUSTER_WFS_ROUNDS, 2u, none, rbuf);
    ok = ok && !wfs_has_fixed_order(rdir, &ord);
    int rc_out = -1;
    char* out_txt = (ok && snprintf(cap_path, sizeof(cap_path), "%s/ord-new.txt", work) < (int)sizeof(cap_path))
                        ? wfs_test_capture_print(rdir, &ord, cap_path, &rc_out)
                        : NULL;
    ok = ok && rc_out == 0 && out_txt != NULL &&
         strstr(out_txt, "in the order main, head, head-again, main-again (even sets) and head-again, main-again, main, head (odd sets), 4 fresh copies a build,") != NULL &&
         strstr(out_txt, "evidence result speed buster-cc sqlite3 within ") != NULL &&
         strstr(out_txt, "evidence result speed buster-cc shell within ") != NULL;
    free(out_txt);
    // Replace ONLY the retest cell with a legacy-order cell -> mixed regime -> exit 3, zero evidence.
    ok = ok && wfs_name_buf(cname, sizeof(cname), &ord, retest_cell) && wfs_receipt_base_buf(rbuf, sizeof(rbuf), &ord, retest_cell) &&
         snprintf(rsub, sizeof(rsub), "%s/raw/%s.raw", rdir, cname) < (int)sizeof(rsub) &&
         wfs_test_samples(rsub, BUSTER_WFS_COPIES_AGAIN, BUSTER_WFS_ROUNDS, 2u, none, rbuf) &&
         wfs_has_fixed_order(rdir, &ord);
    out_txt = (ok && snprintf(cap_path, sizeof(cap_path), "%s/ord-mix-ret.txt", work) < (int)sizeof(cap_path))
                  ? wfs_test_capture_print(rdir, &ord, cap_path, &rc_out)
                  : NULL;
    ok = ok && rc_out == 3 && out_txt != NULL && strstr(out_txt, "cells mix old and new orders") != NULL && strstr(out_txt, "evidence ") == NULL;
    free(out_txt);
    // Restore retest to new order, replace one first-pass cell with legacy order -> mixed regime -> exit 3, zero evidence.
    const WfsCell first_cell = { .pad = 0u, .corpus = 0u };
    ok = ok && wfs_name_buf(cname, sizeof(cname), &ord, retest_cell) && wfs_receipt_buf(rbuf, sizeof(rbuf), &ord, retest_cell) &&
         snprintf(rsub, sizeof(rsub), "%s/raw/%s.raw", rdir, cname) < (int)sizeof(rsub) &&
         wfs_test_samples(rsub, BUSTER_WFS_COPIES_AGAIN, BUSTER_WFS_ROUNDS, 2u, none, rbuf) &&
         wfs_name_buf(cname, sizeof(cname), &ord, first_cell) && wfs_receipt_base_buf(rbuf, sizeof(rbuf), &ord, first_cell) &&
         snprintf(rsub, sizeof(rsub), "%s/raw/%s.raw", rdir, cname) < (int)sizeof(rsub) &&
         wfs_test_samples(rsub, BUSTER_WFS_COPIES, 13, 2u, none, rbuf) &&
         wfs_has_fixed_order(rdir, &ord);
    out_txt = (ok && snprintf(cap_path, sizeof(cap_path), "%s/ord-mix-first.txt", work) < (int)sizeof(cap_path))
                  ? wfs_test_capture_print(rdir, &ord, cap_path, &rc_out)
                  : NULL;
    ok = ok && rc_out == 3 && out_txt != NULL && strstr(out_txt, "cells mix old and new orders") != NULL && strstr(out_txt, "evidence ") == NULL;
    free(out_txt);
    // All cells legacy order -> exact old report text + PR evidence; then flip one cell to new order -> exit 3.
    for (uint32_t i = 0u; ok && i < 2u * BUSTER_WFS_PADS; i += 1u)
    {
        const WfsCell cell = { .pad = i / 2u, .corpus = i % 2u };
        ok = wfs_name_buf(cname, sizeof(cname), &ord, cell) && wfs_receipt_base_buf(rbuf, sizeof(rbuf), &ord, cell) &&
             snprintf(rsub, sizeof(rsub), "%s/raw/%s.raw", rdir, cname) < (int)sizeof(rsub) &&
             wfs_test_samples(rsub, BUSTER_WFS_COPIES, i == 0u ? 13 : BUSTER_WFS_ROUNDS, i == 3u ? 20u : 2u, none, rbuf);
    }
    ok = ok && wfs_name_buf(cname, sizeof(cname), &ord, retest_cell) && wfs_receipt_base_buf(rbuf, sizeof(rbuf), &ord, retest_cell) &&
         snprintf(rsub, sizeof(rsub), "%s/raw/%s.raw", rdir, cname) < (int)sizeof(rsub) &&
         wfs_test_samples(rsub, BUSTER_WFS_COPIES_AGAIN, BUSTER_WFS_ROUNDS, 2u, none, rbuf);
    out_txt = (ok && snprintf(cap_path, sizeof(cap_path), "%s/ord-old.txt", work) < (int)sizeof(cap_path))
                  ? wfs_test_capture_print(rdir, &ord, cap_path, &rc_out)
                  : NULL;
    ok = ok && rc_out == 0 && out_txt != NULL &&
         strstr(out_txt, "in the order main, head, head, main, 4 fresh copies a build,") != NULL &&
         strstr(out_txt, "evidence result speed buster-cc sqlite3 within ") != NULL;
    free(out_txt);
    ok = ok && wfs_name_buf(cname, sizeof(cname), &ord, retest_cell) && wfs_receipt_buf(rbuf, sizeof(rbuf), &ord, retest_cell) &&
         snprintf(rsub, sizeof(rsub), "%s/raw/%s.raw", rdir, cname) < (int)sizeof(rsub) &&
         wfs_test_samples(rsub, BUSTER_WFS_COPIES_AGAIN, BUSTER_WFS_ROUNDS, 2u, none, rbuf);
    out_txt = (ok && snprintf(cap_path, sizeof(cap_path), "%s/ord-old-mix.txt", work) < (int)sizeof(cap_path))
                  ? wfs_test_capture_print(rdir, &ord, cap_path, &rc_out)
                  : NULL;
    ok = ok && rc_out == 3 && out_txt != NULL && strstr(out_txt, "cells mix old and new orders") != NULL && strstr(out_txt, "evidence ") == NULL;
    free(out_txt);
    wfs_settings_free(&ord);
    // sweep-v2 diagnostic manifest works with all-old receipts (old order text, zero evidence) and all-new receipts
    // (new order text, zero evidence).
    ok = ok && snprintf(rsub, sizeof(rsub), "%s/manifest", rdir) < (int)sizeof(rsub) &&
         wfs_test_file(rsub, "sweep-v2 sqlite3,shell buster-cc -O0 buster-opt -O0 aaaa1111 aaaa1111\n");
    WfsSettings diag = ok ? wfs_settings(rdir) : (WfsSettings){ 0 };
    for (uint32_t i = 0u; ok && i < 2u * BUSTER_WFS_PADS; i += 1u)
    {
        const WfsCell cell = { .pad = i / 2u, .corpus = i % 2u };
        ok = wfs_name_buf(cname, sizeof(cname), &diag, cell) && wfs_receipt_base_buf(rbuf, sizeof(rbuf), &diag, cell) &&
             snprintf(rsub, sizeof(rsub), "%s/raw/%s.raw", rdir, cname) < (int)sizeof(rsub) &&
             wfs_test_samples(rsub, BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS, 2u, none, rbuf);
    }
    out_txt = (ok && snprintf(cap_path, sizeof(cap_path), "%s/diag-old.txt", work) < (int)sizeof(cap_path))
                  ? wfs_test_capture_print(rdir, &diag, cap_path, &rc_out)
                  : NULL;
    ok = ok && rc_out == 0 && out_txt != NULL &&
         strstr(out_txt, "in the order main, head, head, main, 4 fresh copies a build,") != NULL &&
         strstr(out_txt, "Diagnostic comparison only") != NULL && strstr(out_txt, "evidence ") == NULL;
    free(out_txt);
    for (uint32_t i = 0u; ok && i < 2u * BUSTER_WFS_PADS; i += 1u)
    {
        const WfsCell cell = { .pad = i / 2u, .corpus = i % 2u };
        ok = wfs_name_buf(cname, sizeof(cname), &diag, cell) && wfs_receipt_buf(rbuf, sizeof(rbuf), &diag, cell) &&
             snprintf(rsub, sizeof(rsub), "%s/raw/%s.raw", rdir, cname) < (int)sizeof(rsub) &&
             wfs_test_samples(rsub, BUSTER_WFS_COPIES, BUSTER_WFS_ROUNDS, 2u, none, rbuf);
    }
    out_txt = (ok && snprintf(cap_path, sizeof(cap_path), "%s/diag-new.txt", work) < (int)sizeof(cap_path))
                  ? wfs_test_capture_print(rdir, &diag, cap_path, &rc_out)
                  : NULL;
    ok = ok && rc_out == 0 && out_txt != NULL &&
         strstr(out_txt, "in the order main, head, head-again, main-again (even sets) and head-again, main-again, main, head (odd sets), 4 fresh copies a build,") != NULL &&
         strstr(out_txt, "Diagnostic comparison only") != NULL && strstr(out_txt, "evidence ") == NULL;
    free(out_txt);
    wfs_settings_free(&diag);
    printf("wf_bench --self-test: #7192 schedule, refusals and regime isolation %s (literal 2-set/4-set + live inode traces + legacy prefix + standalone --pair invariance, 9 CLI/--sweep-receipt + 2 --sweep time refusals, old/new mismatch, 12 single-wrong-set + 2 single-wrong-round, %zu unknown/malformed/NUL order refusals, %zu warmup/predecessor/surplus/numeric-overflow/invalid-copies/overlong faults, 4 live wfs_pair_clear faults, mixed-regime sweep refusals)\n",
           ok ? "PASS" : "FAIL",
           2u * (sizeof(bad_receipts) / sizeof(bad_receipts[0])) + 1u,
           1u + (sizeof(sed_faults) / sizeof(sed_faults[0])) + 2u + (sizeof(legacy_num_faults) / sizeof(legacy_num_faults[0])) + 1u);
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
    if (ok && !wfs_test_bytes(work))
    {
        fputs("wf_bench --self-test FAIL: wfs_bytes short-read and file checks\n", stderr);
        ok = false;
    }
    if (ok && !wfs_test_mixed_config(work))
    {
        fputs("wf_bench --self-test FAIL: two-program/level config, single-revision and manifest checks\n", stderr);
        ok = false;
    }
    if (ok && !wfs_test_mixed_places(work))
    {
        fputs("wf_bench --self-test FAIL: per-side 8-pad placement checks\n", stderr);
        ok = false;
    }
    if (ok && !wfs_test_mixed_reports(work))
    {
        fputs("wf_bench --self-test FAIL: mixed and legacy report checks\n", stderr);
        ok = false;
    }
    if (ok && !wfs_test_alt_table(work))
    {
        fputs("wf_bench --self-test FAIL: #7192 four-row table and early-stop checks\n", stderr);
        ok = false;
    }
    if (ok && !wfs_test_alt_refusals(work))
    {
        fputs("wf_bench --self-test FAIL: #7192 schedule, order refusal and regime checks\n", stderr);
        ok = false;
    }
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
    for (int alt_pass = 0; ok && alt_pass < 2; alt_pass += 1)
    {
        for (size_t i = 0u; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1u)
        {
            char last_buf[128];
            const char* last = cases[i].last;
            if (alt_pass != 0 && last[0] != '\0')
            {
                if (strchr(last, '\n') != NULL)
                {
                    last = "done order=" BUSTER_WFS_ORDER_ALT "\nsweep";
                }
                else if (strcmp(last, "done") == 0)
                {
                    last = "done order=" BUSTER_WFS_ORDER_ALT;
                }
                else
                {
                    snprintf(last_buf, sizeof(last_buf), "%s order=%s", last, BUSTER_WFS_ORDER_ALT);
                    last = last_buf;
                }
            }
            ok = wfs_test_samples(path, cases[i].copies, cases[i].rounds, cases[i].head, cases[i].fault, last);
            FILE* file = ok ? fopen(path, "r") : NULL;
            if (file != NULL && cases[i].fault.kind == 'e')
            {
                fputc('x', file); // which fails, and the stream keeps the error
            }
            const WfsRatio got = wfs_read(file, "done", BUSTER_WFS_COPIES);
            const WfsOrder want_order = cases[i].ratio == 0.0 ? WFS_ORDER_NONE : (alt_pass != 0 ? WFS_ORDER_ALTERNATING : WFS_ORDER_FIXED);
            ok = file != NULL && got.read == (cases[i].ratio != 0.0) && got.order == want_order && fabs(got.ratio - cases[i].ratio) < 0.0001 && got.rounds == (got.read ? cases[i].rounds : 0);
            if (file != NULL)
            {
                fclose(file);
            }
            if (!ok)
            {
                fprintf(stderr, "wf_bench --self-test FAIL: --sweep (%s) with %s reads %.4f\n", alt_pass != 0 ? "alt" : "legacy", cases[i].what, got.ratio);
            }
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
    printf("wf_bench --self-test: --sweep %s (%zu legacy + %zu alternating-sets sample cases; #7192 four-row table, q=1.0060 early-stop checkpoints 13..23, 1.0075/1.0100 boundaries, live inode schedule and regime refusals; the order of work, "
           "with a retest cut short; 14 kinds of drivers across 4 modes including buster-opt -O0, and mixed holds refuse swapped programs, buster-opt -O2 for -O0, buster-cc for buster-opt -O0, and legacy-order mixing by side before cell 1; wfs_bytes rejects short reads; single-revision and sweep-v2/legacy manifests; per-side 8-pad placements; mixed reports emit zero speed evidence lines; two bases of one head stay apart; the line for the 9700X: the shortest first and the oldest every fourth turn, whoever's request is granted; controllers and servers that end or are stopped; %zu per-revision buster-opt flag cases)\n",
           ok ? "PASS" : "FAIL", sizeof(cases) / sizeof(cases[0]), sizeof(cases) / sizeof(cases[0]), sizeof(flag_cases) / sizeof(flag_cases[0]));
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
        if (wfb_sweep_receipt_order(arguments[1], NULL) != WFB_SWEEP_RECEIPT_ALT)
        {
            fputs("sweep: internal receipt lacks order=" BUSTER_WFS_ORDER_ALT "\n", stderr);
            result = 2;
        }
        else
        {
            result = wfb_corpora_main(self, false, arguments[1]);
        }
    }
    else
    {
        fputs("usage: wf_bench --sweep build DIR INPUTS [REV] | [--clocks] send DIR OWNER TITLE LINK | report DIR | superseded DIR MANIFEST RUN\n", stderr);
    }
    return result;
}
