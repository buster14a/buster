// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --linker peers, part of wf_bench.c: buster-ld beside other linkers on the links of a suite like mold's (#6367,
// docs/commands/linker-peers.md). On the machine that times, in a directory with a file `peers.conf`:
//
//   wf_bench --linker peers run DIR      takes the lock for one hold after another until every turn is done
//   wf_bench --linker peers hold DIR     one hold
//   wf_bench --linker peers report DIR   prints the tables: 0 every turn done, 3 not yet
//
// peers.conf has a word and its values on each line:
//
//   suite FOLDER                          a folder for each link, with a response file `rsp`
//   room FOLDER                           where the output goes, on the file system to be timed
//   peer NAME PATH [OPTION...]            a linker. The first one is what the others are compared with
//   link NAME MODES ROUNDS both|fresh [PEER,...]
//
// MODES are letters: d the default lanes, p one lane pinned to CPU 2, f one lane on any CPU. `both` times a link with no
// output there and then one over it, `fresh` the first alone. The peers named last are those whose output of this link was
// checked (test-foreign-corpus --suite): only they are ranked, and the others are shown.
//
// How a turn is timed, which is one link by one peer, or two with `both`:
// - Every peer gets the same command, `@rsp -o OUTPUT`, in the link's folder with the same small environment, and its own
//   options from peers.conf. All write the same path.
// - Two times are kept: until the process that was started ends, which is when its caller goes on and what ranks, and until
//   the last process is gone that it left behind. This process adopts those, and the next link starts only after them and
//   when the CPUs are quiet.
// - The inputs are in memory. They are read before the first turn of a hold that needs them, and a link whose processes read
//   from storage all the same (the kernel counts it for each) is timed again. After three such turns it is given up.
// - A round has each peer once, in an order of its own. Turns are written as they end, so a hold may stop after any of them,
//   and the next one goes on from there.
//
// A row is the median over the rounds of the ratio to the first peer in the same round, with the smallest and the largest:
// for six independent rounds and one look, they hold the true median in 97 of 100 cases.

#include <ftw.h>
#include <inttypes.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>

#define BUSTER_PEERS 12u
#define BUSTER_PEERS_LINKS 64u
#define BUSTER_PEERS_ROUNDS 40u
#define BUSTER_PEERS_MODES 3u
#define BUSTER_PEERS_TRIES 3u
// The fewest rounds whose smallest and largest hold the median in 95 of 100 cases.
#define BUSTER_PEERS_INTERVAL_ROUNDS 6u
// A hold's length, a link's, after which it is stopped, and what a turn of unknown length is taken for.
#define BUSTER_PEERS_HOLD_NS UINT64_C(95000000000)
#define BUSTER_PEERS_LINK_NS UINT64_C(100000000000)
#define BUSTER_PEERS_UNKNOWN_NS UINT64_C(20000000000)

static const char peers_mode_letters[] = "dpf";
static const char* const peers_mode_names[BUSTER_PEERS_MODES] = { "default lanes", "one lane on CPU 2", "one lane on any CPU" };

typedef struct PeersPeer PeersPeer;
struct PeersPeer
{
    const char* name;
    WfbWords command;
};

typedef struct PeersLink PeersLink;
struct PeersLink
{
    const char* name;
    bool modes[BUSTER_PEERS_MODES];
    uint32_t rounds;
    bool over;
    bool checked[BUSTER_PEERS];
};

typedef struct PeersPlan PeersPlan;
struct PeersPlan
{
    const char* suite;
    const char* room;
    PeersPeer peers[BUSTER_PEERS];
    uint32_t peer_count;
    PeersLink links[BUSTER_PEERS_LINKS];
    uint32_t link_count;
    uint64_t hold_ns;
    uint64_t link_ns;
};

typedef enum PeersOutcome
{
    PEERS_NOT_DONE,
    PEERS_DONE,
    // The linker failed, took longer than a link may, or read from storage in every try.
    PEERS_FAILED,
    PEERS_TOO_LONG,
    PEERS_COLD,
    PEERS_OUTCOMES,
} PeersOutcome;

static const char* const peers_outcome_words[PEERS_OUTCOMES] = { "none", "done", "failed", "long", "cold" };
static const char* const peers_outcome_texts[PEERS_OUTCOMES] = { "", "", "can't link it", "takes too long for a hold", "its inputs don't stay in memory" };

// One link's figures: the two times, the CPU time and the largest process of all of its processes, what they read from
// storage in blocks of 512 bytes, and the output's size.
typedef struct PeersSample PeersSample;
struct PeersSample
{
    uint64_t caller_ns;
    uint64_t done_ns;
    uint64_t cpu_us;
    uint64_t peak_kb;
    uint64_t read_blocks;
    uint64_t output_bytes;
};

typedef struct PeersTurn PeersTurn;
struct PeersTurn
{
    PeersOutcome outcome;
    uint32_t tries;
    // With no output there, and over the one that this made.
    PeersSample samples[2];
};

// All turns of a plan: [link][mode][round][peer].
typedef struct PeersTurns PeersTurns;
struct PeersTurns
{
    PeersTurn turns[BUSTER_PEERS_LINKS][BUSTER_PEERS_MODES][BUSTER_PEERS_ROUNDS][BUSTER_PEERS];
};

static PeersPlan* peers_plan(const char* directory)
{
    PeersPlan* plan = calloc(1u, sizeof(*plan));
    FILE* file = fopen(wfb_text("%s/peers.conf", directory), "r");
    char line[4096];
    if (plan == NULL || file == NULL)
    {
        wfb_corpora_die("%s has no peers.conf", directory);
    }
    plan->hold_ns = BUSTER_PEERS_HOLD_NS;
    plan->link_ns = BUSTER_PEERS_LINK_NS;
    while (fgets(line, sizeof(line), file) != NULL)
    {
        WfbWords words = { 0 };
        char* rest = NULL;
        for (char* word = strtok_r(line, " \t\n", &rest); word != NULL && word[0] != '#'; word = strtok_r(NULL, " \t\n", &rest))
        {
            wfb_word(&words, wfb_text("%s", word));
        }
        const char* first = words.count != 0u ? words.items[0] : "";
        if (strcmp(first, "suite") == 0 && words.count == 2u)
        {
            plan->suite = words.items[1];
        }
        else if (strcmp(first, "room") == 0 && words.count == 2u)
        {
            plan->room = words.items[1];
        }
        else if (strcmp(first, "limit") == 0 && words.count == 3u)
        {
            // The self-test's, in milliseconds: a hold's and a link's.
            plan->hold_ns = strtoull(words.items[1], NULL, 10) * 1000000u;
            plan->link_ns = strtoull(words.items[2], NULL, 10) * 1000000u;
        }
        else if (strcmp(first, "peer") == 0 && words.count >= 3u && plan->peer_count < BUSTER_PEERS)
        {
            PeersPeer* peer = &plan->peers[plan->peer_count];
            peer->name = wfs_plain(words.items[1]);
            for (size_t i = 2u; i < words.count; i += 1u)
            {
                wfb_word(&peer->command, words.items[i]);
            }
            plan->peer_count += 1u;
        }
        else if (strcmp(first, "link") == 0 && (words.count == 5u || words.count == 6u) && plan->link_count < BUSTER_PEERS_LINKS)
        {
            PeersLink* link = &plan->links[plan->link_count];
            link->name = wfs_plain(words.items[1]);
            for (uint32_t m = 0u; m < BUSTER_PEERS_MODES; m += 1u)
            {
                link->modes[m] = strchr(words.items[2], peers_mode_letters[m]) != NULL;
            }
            link->rounds = (uint32_t)strtoul(words.items[3], NULL, 10);
            link->over = strcmp(words.items[4], "both") == 0;
            char* names = words.count == 6u ? words.items[5] : NULL;
            char* next = NULL;
            for (char* name = names != NULL ? strtok_r(names, ",", &next) : NULL; name != NULL; name = strtok_r(NULL, ",", &next))
            {
                bool known = false;
                for (uint32_t p = 0u; p < plan->peer_count; p += 1u)
                {
                    known = known || strcmp(plan->peers[p].name, name) == 0;
                    link->checked[p] = link->checked[p] || strcmp(plan->peers[p].name, name) == 0;
                }
                if (!known)
                {
                    wfb_corpora_die("peers.conf: %s's checked linker %s is no peer above it", link->name, name);
                }
            }
            if (link->rounds == 0u || link->rounds > BUSTER_PEERS_ROUNDS || (!link->over && strcmp(words.items[4], "fresh") != 0))
            {
                wfb_corpora_die("peers.conf: the link %s needs 1 to %u rounds, and both or fresh", link->name, BUSTER_PEERS_ROUNDS);
            }
            plan->link_count += 1u;
        }
        else if (words.count != 0u)
        {
            wfb_corpora_die("peers.conf: not understood: %s", first);
        }
    }
    fclose(file);
    if (plan->suite == NULL || plan->room == NULL || plan->peer_count < 2u || plan->link_count == 0u)
    {
        wfb_corpora_die("%s/peers.conf needs a suite, a room, two peers and a link", directory);
    }
    return plan;
}

// A plan's text without what was checked, so that a check made later doesn't start the timing over.
static const char* peers_identity(const char* directory)
{
    const char* identity = wfb_corpora_ask(wfb_text("sed 's/^\\(link [^ ]* [^ ]* [^ ]* [^ ]*\\).*/\\1/' '%s/peers.conf' | sha256sum | cut -c1-16", directory));
    if (strlen(identity) != 16u)
    {
        wfb_corpora_die("can't hash peers.conf");
    }
    return identity;
}

static uint32_t peers_find(const char* const* names, uint32_t count, const char* name)
{
    uint32_t result = count;
    for (uint32_t i = 0u; result == count && i < count; i += 1u)
    {
        result = strcmp(names[i], name) == 0 ? i : result;
    }
    return result;
}

// Reads the turns that are written, one a line and whole, each with the plan's identity.
static PeersTurns* peers_read(const char* directory, const PeersPlan* plan, const char* identity)
{
    PeersTurns* turns = calloc(1u, sizeof(*turns));
    if (turns == NULL)
    {
        wfb_corpora_die("out of memory");
    }
    const char* link_names[BUSTER_PEERS_LINKS] = { 0 };
    const char* peer_names[BUSTER_PEERS] = { 0 };
    for (uint32_t l = 0u; l < plan->link_count; l += 1u)
    {
        link_names[l] = plan->links[l].name;
    }
    for (uint32_t p = 0u; p < plan->peer_count; p += 1u)
    {
        peer_names[p] = plan->peers[p].name;
    }
    FILE* file = fopen(wfb_text("%s/raw/turns", directory), "r");
    char line[2048];
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        char written[17] = "";
        char link_name[256] = "";
        char mode[2] = "";
        char peer_name[256] = "";
        char outcome[16] = "";
        char end[4] = "";
        uint32_t round = 0u;
        PeersTurn turn = { 0 };
        PeersSample* s = turn.samples;
        const int fields = sscanf(line, "%16s %255s %1s %u %255s %15s %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %3s",
                                  written, link_name, mode, &round, peer_name, outcome, &s[0].caller_ns, &s[0].done_ns, &s[0].cpu_us, &s[0].peak_kb, &s[0].read_blocks, &s[0].output_bytes,
                                  &s[1].caller_ns, &s[1].done_ns, &s[1].cpu_us, &s[1].peak_kb, &s[1].read_blocks, &s[1].output_bytes, end);
        const uint32_t link = peers_find(link_names, plan->link_count, link_name);
        const uint32_t peer = peers_find(peer_names, plan->peer_count, peer_name);
        const char* letter = mode[0] != '\0' ? strchr(peers_mode_letters, mode[0]) : NULL;
        const uint32_t word = peers_find(peers_outcome_words, PEERS_OUTCOMES, outcome);
        if (fields == 19 && strcmp(end, "end") == 0 && strcmp(written, identity) == 0 && link < plan->link_count && peer < plan->peer_count && letter != NULL &&
            round < BUSTER_PEERS_ROUNDS && word < PEERS_OUTCOMES)
        {
            PeersTurn* place = &turns->turns[link][letter - peers_mode_letters][round][peer];
            const bool open = place->outcome == PEERS_NOT_DONE;
            const uint32_t tries = place->tries + 1u;
            if (open && (word == PEERS_DONE || word == PEERS_FAILED || word == PEERS_TOO_LONG || tries >= BUSTER_PEERS_TRIES))
            {
                *place = turn;
                place->outcome = (PeersOutcome)word;
            }
            place->tries = tries;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return turns;
}

// Which turn comes next: the links in the plan's order, their modes, their rounds, and the peers in the round's order, but
// for a peer that this link in this mode has given up.
typedef struct PeersNext PeersNext;
struct PeersNext
{
    uint32_t link;
    uint32_t mode;
    uint32_t round;
    uint32_t peer;
    bool left;
};

static bool peers_given_up(const PeersPlan* plan, const PeersTurns* turns, uint32_t link, uint32_t mode, uint32_t peer, PeersOutcome* outcome)
{
    *outcome = PEERS_DONE;
    for (uint32_t r = 0u; r < plan->links[link].rounds; r += 1u)
    {
        const PeersOutcome now = turns->turns[link][mode][r][peer].outcome;
        *outcome = now > PEERS_DONE ? now : *outcome;
    }
    return *outcome != PEERS_DONE;
}

static PeersNext peers_next(const PeersPlan* plan, const PeersTurns* turns)
{
    PeersNext result = { 0 };
    for (uint32_t l = 0u; !result.left && l < plan->link_count; l += 1u)
    {
        for (uint32_t m = 0u; !result.left && m < BUSTER_PEERS_MODES; m += 1u)
        {
            for (uint32_t r = 0u; !result.left && plan->links[l].modes[m] && r < plan->links[l].rounds; r += 1u)
            {
                uint32_t order[BUSTER_PEERS];
                uint64_t random = 0x9e3779b97f4a7c15u * (l * 1000u + m * 100u + r + 1u);
                linker_shuffle(order, plan->peer_count, &random);
                for (uint32_t i = 0u; !result.left && i < plan->peer_count; i += 1u)
                {
                    PeersOutcome outcome = PEERS_DONE;
                    if (turns->turns[l][m][r][order[i]].outcome == PEERS_NOT_DONE && !peers_given_up(plan, turns, l, m, order[i], &outcome))
                    {
                        result = (PeersNext){ .link = l, .mode = m, .round = r, .peer = order[i], .left = true };
                    }
                }
            }
        }
    }
    return result;
}

// How many CPUs' worth of work the machine did since the last call, in hundredths.
static uint64_t peers_busy(uint64_t* last_busy, uint64_t* last_time)
{
    FILE* file = fopen("/proc/stat", "r");
    uint64_t t[8] = { 0 };
    const int fields = file != NULL ? fscanf(file, "cpu %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64, &t[0], &t[1], &t[2], &t[3], &t[4], &t[5], &t[6], &t[7]) : 0;
    if (file != NULL)
    {
        fclose(file);
    }
    const uint64_t busy = fields == 8 ? t[0] + t[1] + t[2] + t[5] + t[6] + t[7] : 0u;
    const uint64_t now = wfb_now_ns();
    const uint64_t ticks = busy - *last_busy;
    const uint64_t spent = now - *last_time;
    *last_busy = busy;
    *last_time = now;
    // A tick is 10 ms.
    return spent != 0u ? ticks * 1000000000u / spent : 0u;
}

// Waits until the machine does next to nothing, two seconds at most: a large process's memory is given back after it has
// ended, by the kernel.
static void peers_quiet(void)
{
    uint64_t busy = 0u;
    uint64_t time = 0u;
    (void)peers_busy(&busy, &time);
    uint32_t quiet = 0u;
    for (uint32_t i = 0u; i < 50u && quiet < 2u; i += 1u)
    {
        linker_pause(40);
        quiet = peers_busy(&busy, &time) <= 30u ? quiet + 1u : 0u;
    }
}

// The links' files: how many bytes they have, and how many of them are in memory.
static uint64_t peers_file_bytes;
static uint64_t peers_cached_bytes;
static bool peers_reading;

static int peers_file(const char* path, const struct stat* status, int kind, struct FTW* walk)
{
    (void)walk;
    const int file = kind == FTW_F && status->st_size > 0 ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    if (file >= 0)
    {
        struct
        {
            uint64_t offset;
            uint64_t length;
        } range = { 0u, (uint64_t)status->st_size };
        struct
        {
            uint64_t cached;
            uint64_t dirty;
            uint64_t writeback;
            uint64_t evicted;
            uint64_t recently_evicted;
        } found = { 0 };
        const uint64_t size = (uint64_t)status->st_size;
        bool counted = syscall(451, file, &range, &found, 0) == 0;
        const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
        if (peers_reading && (!counted || found.cached * page < size))
        {
            static uint8_t buffer[1u << 20];
            while (read(file, buffer, sizeof(buffer)) > 0)
            {
            }
            counted = syscall(451, file, &range, &found, 0) == 0;
        }
        // A kernel without cachestat says nothing: then what the links read decides alone.
        peers_file_bytes += size;
        peers_cached_bytes += counted ? (found.cached * page < size ? found.cached * page : size) : size;
        close(file);
    }
    return 0;
}

// Reads a link's folder into memory where it isn't there, and returns whether it is then.
static bool peers_warm(const char* folder)
{
    bool result = false;
    for (uint32_t pass = 0u; !result && pass < 2u; pass += 1u)
    {
        peers_file_bytes = 0u;
        peers_cached_bytes = 0u;
        peers_reading = pass != 0u;
        result = nftw(folder, peers_file, 64, FTW_PHYS) == 0 && peers_file_bytes != 0u && peers_cached_bytes >= peers_file_bytes;
    }
    return result;
}

// Runs one link and waits for every process that comes of it. Their number is unknown: this process is their reaper.
static PeersOutcome peers_link(char* const* command, const char* folder, const char* output, const cpu_set_t* all, bool pinned, uint64_t limit_ns, const char* log, PeersSample* sample)
{
    static char* const environment[] = { "PATH=/usr/local/bin:/usr/bin:/bin", "HOME=/nonexistent", "LC_ALL=C", NULL };
    cpu_set_t here = *all;
    cpu_set_t others = *all;
    if (pinned)
    {
        CPU_ZERO(&here);
        CPU_SET(BUSTER_LINKER_CPU, &here);
        CPU_CLR(BUSTER_LINKER_CPU, &others);
        CPU_CLR(BUSTER_LINKER_CPU + 8, &others);
    }
    *sample = (PeersSample){ 0 };
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attributes);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_addchdir_np(&actions, folder);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    bool placed = linker_pin(&here);
    pid_t child = -1;
    const uint64_t begin = wfb_now_ns();
    const bool started = placed && posix_spawn(&child, command[0], &actions, &attributes, command, environment) == 0;
    if (started && pinned)
    {
        placed = linker_pin(&others);
    }
    bool linked = false;
    bool stopped = false;
    // While the linker runs, and then while anything that it started does.
    for (bool waiting = started; waiting;)
    {
        struct rusage used;
        int status = 0;
        const pid_t ended = wait4(-1, &status, WNOHANG, &used);
        const uint64_t now = wfb_now_ns();
        if (ended > 0)
        {
            sample->caller_ns = ended == child ? now - begin : sample->caller_ns;
            linked = ended == child ? WIFEXITED(status) && WEXITSTATUS(status) == 0 : linked;
            sample->done_ns = now - begin;
            sample->cpu_us += (uint64_t)used.ru_utime.tv_sec * 1000000u + (uint64_t)used.ru_utime.tv_usec + (uint64_t)used.ru_stime.tv_sec * 1000000u + (uint64_t)used.ru_stime.tv_usec;
            sample->peak_kb = (uint64_t)used.ru_maxrss > sample->peak_kb ? (uint64_t)used.ru_maxrss : sample->peak_kb;
            sample->read_blocks += (uint64_t)used.ru_inblock;
        }
        else if (ended < 0 && errno == ECHILD)
        {
            waiting = false;
        }
        else if (!stopped && now - begin > limit_ns)
        {
            kill(-child, SIGKILL);
            stopped = true;
        }
        else
        {
            // Sleeps until a child ends, and wakes now and then for the limit's sake.
            const struct timespec moment = { .tv_nsec = 50000000 };
            sigset_t child_ends;
            sigemptyset(&child_ends);
            sigaddset(&child_ends, SIGCHLD);
            (void)sigtimedwait(&child_ends, NULL, &moment);
        }
    }
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    struct stat status;
    const bool made = stat(output, &status) == 0 && status.st_size > 0;
    sample->output_bytes = made ? (uint64_t)status.st_size : 0u;
    return stopped ? PEERS_TOO_LONG : !placed || !linked || !made ? PEERS_FAILED : sample->read_blocks != 0u ? PEERS_COLD : PEERS_DONE;
}

// The command of a peer for a link: its path, `@rsp`, the output, one thread but in the default mode, and its own options.
static WfbWords peers_command(const PeersPeer* peer, uint32_t mode, const char* output)
{
    WfbWords result = { 0 };
    wfb_word(&result, peer->command.items[0]);
    wfb_word(&result, "@rsp");
    wfb_word(&result, "-o");
    wfb_word(&result, output);
    if (mode != 0u)
    {
        wfb_word(&result, "--threads=1");
    }
    for (size_t i = 1u; i < peer->command.count; i += 1u)
    {
        wfb_word(&result, peer->command.items[i]);
    }
    return result;
}

static int peers_hold(const char* directory)
{
    const uint64_t start = wfb_now_ns();
    setvbuf(stdout, NULL, _IOLBF, 0u);
    const char* here = wfb_corpora_ask(wfb_text("cd '%s' && pwd -P", directory));
    const PeersPlan* plan = peers_plan(here);
    const char* identity = peers_identity(here);
    cpu_set_t all;
    sigset_t child_ends;
    sigemptyset(&child_ends);
    sigaddset(&child_ends, SIGCHLD);
    const bool ready = linker_cpus(&all) && prctl(PR_SET_CHILD_SUBREAPER, 1) == 0 && sigprocmask(SIG_BLOCK, &child_ends, NULL) == 0;
    const char* room = ready ? wfb_corpora_ask(wfb_text("mkdir -p '%s/raw' && mktemp -d '%s/peers-XXXXXX'", here, plan->room)) : "";
    int result = room[0] != '\0' ? 0 : 1;
    const char* output = wfb_text("%s/output", room);
    uint32_t warmed = BUSTER_PEERS_LINKS;
    uint32_t done = 0u;
    for (bool more = result == 0; more;)
    {
        PeersTurns* turns = peers_read(here, plan, identity);
        const PeersNext next = peers_next(plan, turns);
        // As long as the peer took in this mode before, in any round, and a third more.
        uint64_t expected = 0u;
        for (uint32_t r = 0u; next.left && r < plan->links[next.link].rounds; r += 1u)
        {
            const PeersTurn* before = &turns->turns[next.link][next.mode][r][next.peer];
            const uint64_t took = before->samples[0].done_ns + before->samples[1].done_ns;
            expected = took > expected ? took : expected;
        }
        free(turns);
        expected = expected != 0u ? expected + expected / 3u + 500000000u : plan->hold_ns / 5u < BUSTER_PEERS_UNKNOWN_NS ? plan->hold_ns / 5u : BUSTER_PEERS_UNKNOWN_NS;
        more = next.left && (done == 0u || wfb_now_ns() - start + expected < plan->hold_ns);
        if (more)
        {
            const PeersLink* link = &plan->links[next.link];
            const PeersPeer* peer = &plan->peers[next.peer];
            const char* folder = wfb_text("%s/%s", plan->suite, link->name);
            const char* log = wfb_text("%s/raw/%s-%s.log", here, link->name, peer->name);
            const WfbWords command = peers_command(peer, next.mode, output);
            PeersTurn turn = { .outcome = PEERS_DONE };
            const bool warm = warmed == next.link || peers_warm(folder);
            warmed = warm ? next.link : BUSTER_PEERS_LINKS;
            unlink(output);
            for (uint32_t s = 0u; s < (link->over ? 2u : 1u) && turn.outcome == PEERS_DONE; s += 1u)
            {
                peers_quiet();
                turn.outcome = peers_link(command.items, folder, output, &all, next.mode == 1u, plan->link_ns, log, &turn.samples[s]);
            }
            if (turn.outcome == PEERS_COLD || !warm)
            {
                // Looked for again before the next turn.
                warmed = BUSTER_PEERS_LINKS;
                turn.outcome = turn.outcome == PEERS_DONE ? PEERS_DONE : turn.outcome;
            }
            unlink(output);
            FILE* file = fopen(wfb_text("%s/raw/turns", here), "a");
            if (file == NULL)
            {
                wfb_corpora_die("can't write %s/raw/turns", here);
            }
            fprintf(file, "%s %s %c %u %s %s", identity, link->name, peers_mode_letters[next.mode], next.round, peer->name, peers_outcome_words[turn.outcome]);
            for (uint32_t s = 0u; s < 2u; s += 1u)
            {
                const PeersSample* sample = &turn.samples[s];
                fprintf(file, " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64, sample->caller_ns, sample->done_ns, sample->cpu_us, sample->peak_kb, sample->read_blocks,
                        sample->output_bytes);
            }
            fprintf(file, " end\n");
            linker_close(file, "raw/turns");
            printf("peers: %s %c %u %s %s, %.0f ms\n", link->name, peers_mode_letters[next.mode], next.round, peer->name, peers_outcome_words[turn.outcome], 1e-6 * (double)turn.samples[0].caller_ns);
            done += 1u;
        }
    }
    if (room[0] != '\0')
    {
        (void)wfs_shell("rm -rf '%s'", room);
    }
    printf("peers: held %.1f s, %u turns\n", 1e-9 * (double)(wfb_now_ns() - start), done);
    return result;
}

static int peers_run(const char* directory, const char* self)
{
    const PeersPlan* plan = peers_plan(directory);
    const char* identity = peers_identity(directory);
    const unsigned pause = (unsigned)atoi(wfb_corpora_setting("BUSTER_SWEEP_PAUSE", "30"));
    wfs_prepare_run(directory);
    int failures = 0;
    for (bool left = true; left && failures < 3;)
    {
        failures = wfs_take_hold(directory, self, "--linker peers") == 0 ? 0 : failures + 1;
        PeersTurns* turns = peers_read(directory, plan, identity);
        left = peers_next(plan, turns).left;
        free(turns);
        if (left)
        {
            // Others wait for the lock too.
            sleep(pause);
        }
    }
    printf("peers: %s\n", failures < 3 ? "finished" : "stopped after three holds that failed");
    return failures < 3 ? 0 : 1;
}

static int peers_compare(const void* a, const void* b)
{
    const double left = *(const double*)a;
    const double right = *(const double*)b;
    return (left > right) - (left < right);
}

typedef struct PeersFigure PeersFigure;
struct PeersFigure
{
    double median;
    double least;
    double most;
    uint32_t count;
};

static PeersFigure peers_figure(double* values, uint32_t count)
{
    PeersFigure result = { .count = count };
    if (count != 0u)
    {
        qsort(values, count, sizeof(values[0]), peers_compare);
        result.median = count % 2u != 0u ? values[count / 2u] : 0.5 * (values[count / 2u - 1u] + values[count / 2u]);
        result.least = values[0];
        result.most = values[count - 1u];
    }
    return result;
}

typedef enum PeersMeasure
{
    PEERS_CALLER,
    PEERS_DONE_TIME,
    PEERS_CPU,
    PEERS_PEAK,
} PeersMeasure;

static double peers_value(const PeersSample* sample, PeersMeasure measure)
{
    return measure == PEERS_CALLER ? 1e-6 * (double)sample->caller_ns : measure == PEERS_DONE_TIME ? 1e-6 * (double)sample->done_ns : measure == PEERS_CPU ? 1e-6 * (double)sample->cpu_us : (double)sample->peak_kb / 1048576.0;
}

// The rounds' figures of a peer, or their ratios to the first peer's in the same round.
static PeersFigure peers_rounds(const PeersPlan* plan, const PeersTurns* turns, uint32_t link, uint32_t mode, uint32_t peer, uint32_t state, PeersMeasure measure, bool ratio)
{
    double values[BUSTER_PEERS_ROUNDS];
    uint32_t count = 0u;
    for (uint32_t r = 0u; r < plan->links[link].rounds; r += 1u)
    {
        const PeersTurn* turn = &turns->turns[link][mode][r][peer];
        const PeersTurn* first = &turns->turns[link][mode][r][0];
        if (turn->outcome == PEERS_DONE && (!ratio || first->outcome == PEERS_DONE))
        {
            values[count] = peers_value(&turn->samples[state], measure) / (ratio ? peers_value(&first->samples[state], measure) : 1.0);
            count += 1u;
        }
    }
    return peers_figure(values, count);
}

static void peers_print(FILE* out, const PeersPlan* plan, const PeersTurns* turns)
{
    static const char* const states[2] = { "no output there", "over its last output" };
    for (uint32_t l = 0u; l < plan->link_count; l += 1u)
    {
        const PeersLink* link = &plan->links[l];
        for (uint32_t m = 0u; m < BUSTER_PEERS_MODES; m += 1u)
        {
            for (uint32_t s = 0u; link->modes[m] && s < (link->over ? 2u : 1u); s += 1u)
            {
                fprintf(out, "\n**%s, %s, %s**\n\n| Linker | Until the caller goes on, ms | of %s's [least, most] | Until all is done, ms | CPU, s | Peak, GiB | |\n| --- | ---: | ---: | ---: | ---: | ---: | --- |\n",
                        link->name, peers_mode_names[m], states[s], plan->peers[0].name);
                uint32_t fastest = plan->peer_count;
                uint32_t fastest_done = plan->peer_count;
                double best = 0.0;
                double best_done = 0.0;
                for (uint32_t p = 0u; p < plan->peer_count; p += 1u)
                {
                    PeersOutcome outcome = PEERS_DONE;
                    const bool given_up = peers_given_up(plan, turns, l, m, p, &outcome);
                    const PeersFigure caller = peers_rounds(plan, turns, l, m, p, s, PEERS_CALLER, false);
                    const PeersFigure ratio = peers_rounds(plan, turns, l, m, p, s, PEERS_CALLER, true);
                    const PeersFigure all_done = peers_rounds(plan, turns, l, m, p, s, PEERS_DONE_TIME, false);
                    const bool ranks = link->checked[p] && !given_up && caller.count == link->rounds;
                    fastest = ranks && (fastest == plan->peer_count || caller.median < best) ? p : fastest;
                    best = fastest == p ? caller.median : best;
                    fastest_done = ranks && (fastest_done == plan->peer_count || all_done.median < best_done) ? p : fastest_done;
                    best_done = fastest_done == p ? all_done.median : best_done;
                    if (given_up || caller.count == 0u)
                    {
                        fprintf(out, "| %s | - | - | - | - | - | %s |\n", plan->peers[p].name, given_up ? peers_outcome_texts[outcome] : "not timed yet");
                    }
                    else
                    {
                        fprintf(out, "| %s | %.1f | %.3f [%.3f, %.3f] | %.1f | %.2f | %.2f | %s%s |\n", plan->peers[p].name, caller.median, ratio.median, ratio.least, ratio.most, all_done.median,
                                peers_rounds(plan, turns, l, m, p, s, PEERS_CPU, false).median, peers_rounds(plan, turns, l, m, p, s, PEERS_PEAK, false).median,
                                link->checked[p] ? "" : "output not checked, not ranked", caller.count == link->rounds ? "" : wfb_text(" %u of %u rounds", caller.count, link->rounds));
                    }
                }
                if (link->rounds < BUSTER_PEERS_INTERVAL_ROUNDS)
                {
                    fprintf(out, "\nWith %u rounds, least and most are a range and no interval.\n", link->rounds);
                }
                if (fastest < plan->peer_count)
                {
                    fprintf(out, "\nFastest: %s%s.\n", plan->peers[fastest].name, fastest_done == fastest ? "" : wfb_text("; %s until all is done", plan->peers[fastest_done].name));
                }
            }
        }
    }
}

static int peers_report(const char* directory)
{
    const PeersPlan* plan = peers_plan(directory);
    PeersTurns* turns = peers_read(directory, plan, peers_identity(directory));
    peers_print(stdout, plan, turns);
    const int result = peers_next(plan, turns).left ? 3 : 0;
    free(turns);
    return result;
}

// The self-test's linkers are shell scripts, which take `-o OUTPUT` as the third word.
static bool peers_script(const char* work, const char* name, const char* text)
{
    return wfs_shell("printf '#!/bin/sh\\n%s\\n' > '%s/%s' && chmod 755 '%s/%s'", text, work, name, work, name) == 0;
}

static int peers_self_test(void)
{
    const char* work = wfb_corpora_ask("mktemp -d \"${TMPDIR:-/tmp}/wf-peers-XXXXXX\"");
    bool ok = work[0] != '\0' && wfs_shell("mkdir -p '%s/suite/one' '%s/suite/two' '%s/raw' && echo x > '%s/suite/one/rsp' && head -c 9000 /dev/zero > '%s/suite/two/rsp'", work, work, work, work, work) == 0;
    ok = ok && peers_script(work, "plain", "sleep 0.03; echo out > \"$3\"") && peers_script(work, "again", "sleep 0.03; echo out > \"$3\"");
    ok = ok && peers_script(work, "slow", "sleep 0.06; echo out > \"$3\"") && peers_script(work, "fails", "exit 1") && peers_script(work, "hangs", "sleep 20");
    // One whose process ends at once and leaves another behind, which notes when it ends: the next link must start after it.
    ok = ok && peers_script(work, "leaves", wfb_text("echo out > \"$3\"; (sleep 0.2; date +%%%%s%%%%N >> %s/left) &", work));
    ok = ok && peers_script(work, "notes", wfb_text("date +%%%%s%%%%N >> %s/noted; sleep 0.03; echo out > \"$3\"", work));
    // One that makes an output only where the other times' options and folder are as they should be.
    ok = ok && peers_script(work, "asks", "test \"$1\" = @rsp && test -f rsp && test \"$4\" = --threads=1 && test \"$5\" = --mine && test -z \"$BUSTER_LD_SOCKET\" && sleep 0.03 && echo out > \"$3\"");
    ok = ok && wfs_shell("cat > '%s/peers.conf' <<'EOF'\nsuite %s/suite\nroom %s\nlimit 6000 1500\npeer plain %s/plain\npeer again %s/again\npeer slow %s/slow\npeer fails %s/fails\npeer hangs %s/hangs\npeer leaves %s/leaves\n"
                         "peer notes %s/notes\npeer asks %s/asks --mine\nlink one f 3 both plain,again,slow,leaves,notes,asks\nlink two f 1 fresh plain,slow\nEOF",
                         work, work, work, work, work, work, work, work, work, work, work) == 0;
    int holds = 0;
    PeersPlan* plan = ok ? peers_plan(work) : NULL;
    const char* identity = ok ? peers_identity(work) : "";
    setenv("BUSTER_LD_SOCKET", "/nonexistent", 1);
    for (bool left = ok; left && holds < 30;)
    {
        // Another process, as a hold changes what this one's children do.
        const pid_t child = fork();
        if (child == 0)
        {
            const int null = open("/dev/null", O_WRONLY);
            dup2(null, 1);
            _exit(peers_hold(work));
        }
        int status = 1;
        ok = ok && waitpid(child, &status, 0) == child && status == 0;
        PeersTurns* turns = peers_read(work, plan, identity);
        left = peers_next(plan, turns).left;
        free(turns);
        holds += 1;
    }
    unsetenv("BUSTER_LD_SOCKET");
    bool level = false;
    bool slower = false;
    bool given_up = false;
    bool waits = false;
    bool whole = false;
    bool shown = false;
    if (ok)
    {
        PeersTurns* turns = peers_read(work, plan, identity);
        PeersOutcome fails = PEERS_DONE;
        PeersOutcome hangs = PEERS_DONE;
        PeersOutcome others = PEERS_DONE;
        const PeersFigure again = peers_rounds(plan, turns, 0u, 2u, 1u, 0u, PEERS_CALLER, true);
        const PeersFigure slow = peers_rounds(plan, turns, 0u, 2u, 2u, 1u, PEERS_CALLER, true);
        const PeersFigure leaves = peers_rounds(plan, turns, 0u, 2u, 5u, 0u, PEERS_CALLER, false);
        const PeersFigure leaves_done = peers_rounds(plan, turns, 0u, 2u, 5u, 0u, PEERS_DONE_TIME, false);
        level = again.count == 3u && again.median > 0.85 && again.median < 1.15;
        slower = slow.count == 3u && slow.median > 1.4 && slow.least > 1.0;
        given_up = peers_given_up(plan, turns, 0u, 2u, 3u, &fails) && fails == PEERS_FAILED && peers_given_up(plan, turns, 0u, 2u, 4u, &hangs) && hangs == PEERS_TOO_LONG &&
                   !peers_given_up(plan, turns, 0u, 2u, 7u, &others);
        // No link starts between the end of one that leaves a process behind and that process's own end.
        waits = leaves.median < 100.0 && leaves_done.median > 180.0 &&
                wfs_shell("cd '%s' && test $(wc -l < left) -eq 7 && while read -r end; do while read -r at; do test $at -lt $((end - 190000000)) || test $at -gt $end || exit 1; done < noted; done < left", work) == 0;
        // A line that is cut short, another plan's, and later ones of a turn that is done.
        FILE* file = fopen(wfb_text("%s/raw/turns", work), "a");
        fprintf(file, "%s one f 0 plain done 1 1 1 1 0 1 1 1 1 1 0\n0123456789abcdef one f 0 plain done 1 1 1 1 0 1 1 1 1 1 0 1 end\n", identity);
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            fprintf(file, "%s two f 0 again cold 1 1 1 1 8 1 0 0 0 0 0 0 end\n", identity);
        }
        fclose(file);
        PeersTurns* later = peers_read(work, plan, identity);
        whole = later->turns[0][2][0][0].samples[0].caller_ns == turns->turns[0][2][0][0].samples[0].caller_ns && later->turns[1][2][0][1].outcome == PEERS_DONE;
        // A turn whose link read from storage is open until the third time.
        for (uint32_t tries = 2u; whole && tries < 4u; tries += 1u)
        {
            const char* other = wfb_text("%s/tries%u", work, tries);
            whole = wfs_shell("mkdir -p '%s/raw' && cp '%s/peers.conf' '%s/' && for i in $(seq %u); do echo '%s two f 0 again cold 1 1 1 1 8 1 0 0 0 0 0 0 end'; done > '%s/raw/turns'", other, work, other,
                              tries, identity, other) == 0;
            PeersTurns* tried = peers_read(other, plan, identity);
            whole = whole && tried->turns[1][2][0][1].outcome == (tries == 3u ? PEERS_COLD : PEERS_NOT_DONE);
            free(tried);
        }
        char* text = NULL;
        size_t size = 0u;
        FILE* out = open_memstream(&text, &size);
        peers_print(out, plan, later);
        fclose(out);
        const char* second = strstr(text, "**two,");
        shown = second != NULL && strstr(second, "| again |") != NULL && strstr(second, "output not checked, not ranked") != NULL && strstr(text, "| fails | - |") != NULL &&
                strstr(text, "takes too long for a hold") != NULL && strstr(second, "Fastest: plain") != NULL;
        free(text);
        free(later);
        free(turns);
    }
    const bool passed = ok && level && slower && given_up && waits && whole && shown;
    if (!passed)
    {
        fprintf(stderr, "wf_bench --self-test FAIL: --linker peers: ran %d in %d holds, level %d, slower %d, given up %d, waits %d, whole %d, shown %d (%s)\n", (int)ok, holds, (int)level, (int)slower,
                (int)given_up, (int)waits, (int)whole, (int)shown, work);
    }
    else
    {
        (void)wfs_shell("rm -rf '%s'", work);
    }
    printf("wf_bench --self-test: --linker peers %s (two equal linkers read level and a delay shows; one that fails or hangs is given up; a process that is left behind delays the next link; the same command, "
           "folder and environment for all; a line cut short and another plan's don't count; a link that reads from storage is timed again, and given up the third time; an output that wasn't checked isn't ranked)\n",
           passed ? "PASS" : "FAIL");
    return passed ? 0 : 1;
}

static int peers_main(const char* self, int count, char** arguments)
{
    int result = 2;
    const char* step = count == 2 ? arguments[0] : "";
    if (strcmp(step, "run") == 0)
    {
        result = peers_run(wfs_plain(arguments[1]), self);
    }
    else if (strcmp(step, "hold") == 0)
    {
        result = peers_hold(wfs_plain(arguments[1]));
    }
    else if (strcmp(step, "report") == 0)
    {
        result = peers_report(wfs_plain(arguments[1]));
    }
    else
    {
        fputs("usage: wf_bench --linker peers run DIR | hold DIR | report DIR\n", stderr);
    }
    return result;
}
