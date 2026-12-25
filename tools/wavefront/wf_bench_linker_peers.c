// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --linker peers, part of wf_bench.c: buster-ld beside other linkers on the links of a suite like mold's (#6367,
// docs/commands/linker-peers.md). On the machine that times, in a directory with a file `peers.conf`:
//
//   wf_bench --linker peers validate DIR  takes the lock for one hold after another until every output has been checked
//   wf_bench --linker peers run DIR       the same until every turn is timed
//   wf_bench --linker peers report DIR    prints the tables: 0 every turn done, 3 not yet
//   wf_bench --linker peers check DIR, hold DIR   one hold of either
//
// peers.conf has a word and its values on each line:
//
//   suite FOLDER                          a folder for each link, with a response file `rsp`
//   room FOLDER TYPE                      where the output goes, and the type of its file system: tmpfs, ext4, ...
//   disk NAME GIGABYTES                   a disk of /sys/block, and the most that the holds may write to it
//   memory GIBIBYTES                      a link is stopped when the machine has less left than this (4)
//   checker COMMAND [ARGUMENT...]         checks an output: gets the link's folder, the output, and the linker with its options, and
//                                         ends with 0 if it is right (tools/ci/check-linked.c)
//   peer NAME PATH [OPTION...]            a linker. The first one is what the others are compared with
//   link NAME MODES ROUNDS both|fresh
//
// MODES are letters: d the default lanes, p one lane pinned to CPU 2, f one lane on any CPU. `both` times a link with no
// output there and then one over it, `fresh` the first alone.
//
// How a turn is timed, which is one link by one peer, or two with `both`:
// - Every peer gets the same command, `@rsp -o OUTPUT`, in the link's folder with the same small environment, and its own
//   options from peers.conf. All write the same path.
// - Two times are kept: until the process that was started ends, which is when its caller goes on and what ranks, and until
//   the last process is gone that it left behind. This process adopts those, and the next link starts only after them and
//   when the CPUs are quiet.
// - The inputs are in memory. They are read before the first turn of a hold that needs them, and a link whose processes read
//   from storage all the same (the kernel counts it for each) is timed again. After three such turns it is given up.
// - After its time an output is hashed. Only outputs that the checker has passed rank, each by its own hash and with the
//   same linker, options, inputs, lanes, state and file system (raw/receipts).
// - A round has each peer once, in an order of its own. Turns are written as they end, so a hold may stop after any of them,
//   and the next one goes on from there.
//
// A sample counts only with what it was made of (peers_identity): each executable and the shared libraries that it loads,
// the options, all of the link's inputs, the file system and this program. If one of them changes, the link starts over.
//
// A hold links and reads for BUSTER_PEERS_STOP_NS from its start. A link that runs then is stopped, with every process that
// came of it, and tools/wavefront/contain.sh ends what is left, whatever it is, before the lock goes.
//
// A row is the median over the rounds of the ratio to the first peer in the same round, with the smallest and the largest:
// for six independent rounds and one look, they hold the true median in 97 of 100 cases. A peer is the fastest only if each
// other one's ratio to it is above 1 in every round.

#include <dirent.h>
#include <ftw.h>
#include <inttypes.h>
#include <linux/magic.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/vfs.h>

#define BUSTER_PEERS 12u
#define BUSTER_PEERS_LINKS 64u
#define BUSTER_PEERS_ROUNDS 40u
#define BUSTER_PEERS_MODES 3u
#define BUSTER_PEERS_STATES 2u
#define BUSTER_PEERS_TRIES 3u
#define BUSTER_PEERS_HOLDS 512u
#define BUSTER_PEERS_STAGES 16u
#define BUSTER_PEERS_STAGE_ROUNDS 5u
// The fewest rounds whose smallest and largest hold the median in 95 of 100 cases.
#define BUSTER_PEERS_INTERVAL_ROUNDS 6u
// From a hold's start: until when it links and reads, and what contain.sh gives it. The lock's script may take 15 s before
// that to let the machine settle, and all of it has to stay within two minutes.
#define BUSTER_PEERS_STOP_NS UINT64_C(95000000000)
#define BUSTER_PEERS_CONTAIN_SECONDS "100"
// What a turn of unknown length is taken for.
#define BUSTER_PEERS_UNKNOWN_NS UINT64_C(20000000000)
#define BUSTER_PEERS_SPARE_BYTES UINT64_C(50000000000)

static const char peers_mode_letters[] = "dpf";
static const char* const peers_mode_names[BUSTER_PEERS_MODES] = { "default lanes", "one lane on CPU 2", "one lane on any CPU" };
static const char* const peers_state_names[BUSTER_PEERS_STATES] = { "no output there", "over its last output" };

typedef struct PeersRoomType PeersRoomType;
struct PeersRoomType
{
    const char* name;
    uint64_t magic;
    bool stored; // what is written there goes to a disk
};

static const PeersRoomType peers_room_types[] = {
    { "tmpfs", TMPFS_MAGIC, false }, { "ext4", EXT4_SUPER_MAGIC, true }, { "btrfs", BTRFS_SUPER_MAGIC, true }, { "xfs", XFS_SUPER_MAGIC, true }, { "overlay", OVERLAYFS_SUPER_MAGIC, true },
};
#define BUSTER_PEERS_ROOM_TYPES (sizeof(peers_room_types) / sizeof(peers_room_types[0]))

typedef struct PeersPeer PeersPeer;
struct PeersPeer
{
    const char* name;
    WfbWords command;
    // The executable and the libraries that it loads, with a blank between them, and a hash of them and the options.
    const char* files;
    const char* subject;
};

typedef struct PeersLink PeersLink;
struct PeersLink
{
    const char* name;
    const char* folder;
    bool modes[BUSTER_PEERS_MODES];
    uint32_t rounds;
    bool over;
    // A hash of all inputs, and one of all that a sample is made of; both empty until the inputs have been hashed.
    const char* content;
    const char* identity;
    uint64_t listing;
};

typedef struct PeersPlan PeersPlan;
struct PeersPlan
{
    const char* directory;
    const char* suite;
    const char* room;
    const PeersRoomType* type;
    const char* disk;
    uint64_t disk_limit;
    uint64_t memory_kb;
    WfbWords checker;
    PeersPeer peers[BUSTER_PEERS];
    uint32_t peer_count;
    PeersLink links[BUSTER_PEERS_LINKS];
    uint32_t link_count;
    uint64_t stop_ns; // a hold's, from its start
    uint64_t link_ns; // a link's
};

typedef enum PeersOutcome
{
    PEERS_NOT_DONE,
    PEERS_DONE,
    // The linker failed, took longer than a link may or needed more memory than there is, or read from storage in every try.
    PEERS_FAILED,
    PEERS_TOO_LONG,
    PEERS_NO_MEMORY,
    PEERS_COLD,
    // Stopped for the hold's end. Written only where the turn had the whole hold for itself; the second time is PEERS_TOO_LONG.
    PEERS_CUT,
    PEERS_OUTCOMES,
} PeersOutcome;

static const char* const peers_outcome_words[PEERS_OUTCOMES] = { "none", "done", "failed", "long", "memory", "cold", "cut" };
static const char* const peers_outcome_texts[PEERS_OUTCOMES] = { "", "", "can't link it", "not run: too long for a hold", "not run: needs more memory than there is", "not run: its inputs don't stay in memory", "" };

// One link's figures: the two times, the CPU time and the largest process of all of its processes, what they read from
// storage in blocks of 512 bytes, and the output's size and hash.
typedef struct PeersSample PeersSample;
struct PeersSample
{
    uint64_t caller_ns;
    uint64_t done_ns;
    uint64_t cpu_us;
    uint64_t peak_kb;
    uint64_t read_blocks;
    uint64_t output_bytes;
    char hash[17];
};

// One link by one peer in one mode and round, with no output there and over the one that this made.
typedef struct PeersTurn PeersTurn;
struct PeersTurn
{
    PeersOutcome outcomes[BUSTER_PEERS_STATES];
    PeersSample samples[BUSTER_PEERS_STATES];
    uint32_t tries[BUSTER_PEERS_STATES]; // that read from storage
    uint32_t cuts[BUSTER_PEERS_STATES];
    uint32_t hold;                       // which of the holds that timed something, from 0
    bool settled;
};

// All turns of a plan: [link][mode][round][peer].
typedef struct PeersTurns PeersTurns;
struct PeersTurns
{
    PeersTurn turns[BUSTER_PEERS_LINKS][BUSTER_PEERS_MODES][BUSTER_PEERS_ROUNDS][BUSTER_PEERS];
    uint64_t holds[BUSTER_PEERS_HOLDS];
    uint32_t hold_count;
};

// ---------------------------------------------------------------------------
// The plan, and what its samples are made of
// ---------------------------------------------------------------------------

static PeersPlan* peers_plan(const char* given)
{
    const char* directory = wfb_corpora_ask(wfb_text("cd '%s' && pwd -P", given));
    PeersPlan* plan = calloc(1u, sizeof(*plan));
    FILE* file = fopen(wfb_text("%s/peers.conf", directory), "r");
    char line[4096];
    if (plan == NULL || directory[0] == '\0' || file == NULL)
    {
        wfb_corpora_die("%s has no peers.conf", given);
    }
    plan->directory = wfs_plain(directory);
    plan->stop_ns = BUSTER_PEERS_STOP_NS;
    plan->link_ns = BUSTER_PEERS_STOP_NS;
    plan->memory_kb = 4u << 20;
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
            plan->suite = wfs_plain(words.items[1]);
        }
        else if (strcmp(first, "room") == 0 && words.count == 3u)
        {
            plan->room = wfs_plain(words.items[1]);
            for (uint32_t t = 0u; t < BUSTER_PEERS_ROOM_TYPES; t += 1u)
            {
                plan->type = strcmp(peers_room_types[t].name, words.items[2]) == 0 ? &peers_room_types[t] : plan->type;
            }
        }
        else if (strcmp(first, "disk") == 0 && words.count == 3u)
        {
            plan->disk = wfs_plain(words.items[1]);
            plan->disk_limit = strtoull(words.items[2], NULL, 10) * 1000000000u;
        }
        else if (strcmp(first, "memory") == 0 && words.count == 2u)
        {
            plan->memory_kb = strtoull(words.items[1], NULL, 10) << 20;
        }
        else if (strcmp(first, "limit") == 0 && words.count == 3u)
        {
            // The self-test's, in milliseconds: a hold's and a link's.
            plan->stop_ns = strtoull(words.items[1], NULL, 10) * 1000000u;
            plan->link_ns = strtoull(words.items[2], NULL, 10) * 1000000u;
        }
        else if (strcmp(first, "checker") == 0 && words.count >= 2u)
        {
            for (size_t i = 1u; i < words.count; i += 1u)
            {
                wfb_word(&plan->checker, words.items[i]);
            }
        }
        else if (strcmp(first, "peer") == 0 && words.count >= 3u && plan->peer_count < BUSTER_PEERS)
        {
            PeersPeer* peer = &plan->peers[plan->peer_count];
            peer->name = wfs_plain(words.items[1]);
            wfs_plain(words.items[2]);
            for (size_t i = 2u; i < words.count; i += 1u)
            {
                wfb_word(&peer->command, words.items[i]);
            }
            plan->peer_count += 1u;
        }
        else if (strcmp(first, "link") == 0 && words.count == 5u && plan->link_count < BUSTER_PEERS_LINKS)
        {
            PeersLink* link = &plan->links[plan->link_count];
            *link = (PeersLink){ .name = wfs_plain(words.items[1]), .content = "", .identity = "" };
            for (uint32_t m = 0u; m < BUSTER_PEERS_MODES; m += 1u)
            {
                link->modes[m] = strchr(words.items[2], peers_mode_letters[m]) != NULL;
            }
            link->rounds = (uint32_t)strtoul(words.items[3], NULL, 10);
            link->over = strcmp(words.items[4], "both") == 0;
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
    if (plan->suite == NULL || plan->room == NULL || plan->type == NULL || plan->peer_count < 2u || plan->link_count == 0u)
    {
        wfb_corpora_die("%s/peers.conf needs a suite, a room with its type, two peers and a link", directory);
    }
    for (uint32_t l = 0u; l < plan->link_count; l += 1u)
    {
        plan->links[l].folder = wfb_text("%s/%s", plan->suite, plan->links[l].name);
    }
    return plan;
}

// A sum over a file's name, size, times and inode, which any order of the files gives alike.
static uint64_t peers_stamp(const char* path, const struct stat* status)
{
    uint64_t result = 0xcbf29ce484222325u;
    for (const char* c = path; *c != '\0'; c += 1)
    {
        result = (result ^ (uint8_t)*c) * 0x100000001b3u;
    }
    const uint64_t parts[] = { (uint64_t)status->st_size, (uint64_t)status->st_mtim.tv_sec, (uint64_t)status->st_mtim.tv_nsec, (uint64_t)status->st_ctim.tv_sec, (uint64_t)status->st_ctim.tv_nsec, (uint64_t)status->st_ino };
    for (uint32_t i = 0u; i < sizeof(parts) / sizeof(parts[0]); i += 1u)
    {
        result = (result ^ parts[i]) * 0x9e3779b97f4a7c15u;
        result ^= result >> 29;
    }
    return result;
}

static uint64_t peers_listing_sum;

static int peers_listing_file(const char* path, const struct stat* status, int kind, struct FTW* walk)
{
    (void)walk;
    // A folder's own times change when a linker writes a file beside the inputs and removes it.
    peers_listing_sum += kind == FTW_F || kind == FTW_SL ? peers_stamp(path, status) : 0u;
    return 0;
}

// The stamps of all files of a link, 0 where the folder doesn't read.
static uint64_t peers_listing(const char* folder)
{
    peers_listing_sum = 1u;
    return nftw(folder, peers_listing_file, 64, FTW_PHYS) == 0 ? peers_listing_sum : 0u;
}

// The stamps of the peers' executables and libraries.
static uint64_t peers_files(const PeersPlan* plan)
{
    uint64_t result = 1u;
    for (uint32_t p = 0u; p < plan->peer_count; p += 1u)
    {
        char* files = wfb_text("%s", plan->peers[p].files);
        char* rest = NULL;
        for (char* path = strtok_r(files, " ", &rest); path != NULL; path = strtok_r(NULL, " ", &rest))
        {
            struct stat status = { 0 };
            result += stat(path, &status) == 0 ? peers_stamp(path, &status) : 0u;
        }
    }
    return result;
}

static const char* peers_sixteen(const char* hash, const char* what)
{
    if (strlen(hash) != 16u)
    {
        wfb_corpora_die("can't hash %s", what);
    }
    return hash;
}

// What a link's samples are made of, once its inputs' hash is known.
static void peers_identify(const PeersPlan* plan, PeersLink* link, const char* content)
{
    char* text = wfb_text("%s %s %s", plan->type->name, link->over ? "both" : "fresh", content);
    for (uint32_t p = 0u; p < plan->peer_count; p += 1u)
    {
        text = wfb_text("%s %s %s", text, plan->peers[p].name, plan->peers[p].subject);
    }
    link->content = content;
    link->identity = peers_sixteen(wfb_corpora_ask(wfb_text("{ echo '%s'; sha256sum < /proc/%ld/exe; } | sha256sum | cut -c1-16", text, (long)getpid())), "a link's identity");
}

// Hashes the peers, and gives each link its identity where raw/content has its inputs' hash as they are now.
static void peers_prepare(PeersPlan* plan)
{
    for (uint32_t p = 0u; p < plan->peer_count; p += 1u)
    {
        PeersPeer* peer = &plan->peers[p];
        const char* path = peer->command.items[0];
        char* options = wfb_text("%s", "");
        for (size_t i = 1u; i < peer->command.count; i += 1u)
        {
            options = wfb_text("%s %s", options, peer->command.items[i]);
        }
        if (strchr(options, '\'') != NULL)
        {
            wfb_corpora_die("peers.conf: an option of %s has a quote", peer->name);
        }
        peer->files = wfb_corpora_ask(wfb_text("{ realpath -e '%s' && ldd '%s' 2> /dev/null | grep -o '/[^ ]*' | sort; } | tr '\\n' ' '", path, path));
        peer->subject = peers_sixteen(wfb_corpora_ask(wfb_text("{ sha256sum %s && echo '%s'; } | sha256sum | cut -c1-16", peer->files, options)), peer->name);
    }
    for (uint32_t l = 0u; l < plan->link_count; l += 1u)
    {
        PeersLink* link = &plan->links[l];
        char line[1024];
        link->listing = peers_listing(link->folder);
        FILE* file = fopen(wfb_text("%s/raw/content", plan->directory), "r");
        while (file != NULL && fgets(line, sizeof(line), file) != NULL)
        {
            char name[256] = "";
            char content[17] = "";
            char end[4] = "";
            uint64_t listing = 0u;
            if (sscanf(line, "%255s %" SCNx64 " %16s %3s", name, &listing, content, end) == 4 && strcmp(end, "end") == 0 && strcmp(name, link->name) == 0 && listing == link->listing && listing != 0u)
            {
                peers_identify(plan, link, wfb_text("%s", content));
            }
        }
        if (file != NULL)
        {
            fclose(file);
        }
    }
}

static void peers_append(const PeersPlan* plan, const char* name, const char* line)
{
    FILE* file = fopen(wfb_text("%s/raw/%s", plan->directory, name), "a");
    if (file == NULL || fprintf(file, "%s end\n", line) < 0)
    {
        wfb_corpora_die("can't write %s/raw/%s", plan->directory, name);
    }
    linker_close(file, name);
}

// Seconds from now to a moment, at least one, for `timeout`.
static uint64_t peers_seconds(uint64_t until_ns)
{
    const uint64_t now = wfb_now_ns();
    return until_ns > now + 2000000000u ? (until_ns - now) / 1000000000u : 1u;
}

// Hashes all of a link's inputs, names and links included, which gives it its identity. False if there isn't the time.
static bool peers_hash_inputs(const PeersPlan* plan, PeersLink* link, uint64_t until_ns)
{
    const uint64_t before = peers_listing(link->folder);
    const char* content = wfb_corpora_ask(wfb_text("cd '%s' && timeout -k 1 %" PRIu64 " sh -c '{ find . -type l -printf \"%%p %%l\\n\" | LC_ALL=C sort; find . -type f -print0 | xargs -0 -P 8 -n 32 sha256sum | LC_ALL=C sort; } > \"$0\"' "
                                                   "'%s/raw/inputs-%s' && sha256sum < '%s/raw/inputs-%s' | cut -c1-16",
                                                   link->folder, peers_seconds(until_ns), plan->directory, link->name, plan->directory, link->name));
    const bool result = strlen(content) == 16u && before != 0u && peers_listing(link->folder) == before;
    if (result)
    {
        link->listing = before;
        peers_append(plan, "content", wfb_text("%s %016" PRIx64 " %s", link->name, before, content));
        peers_identify(plan, link, content);
    }
    return result;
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

static uint32_t peers_link_index(const PeersPlan* plan, const char* name)
{
    const char* names[BUSTER_PEERS_LINKS] = { 0 };
    for (uint32_t l = 0u; l < plan->link_count; l += 1u)
    {
        names[l] = plan->links[l].name;
    }
    return peers_find(names, plan->link_count, name);
}

static uint32_t peers_peer_index(const PeersPlan* plan, const char* name)
{
    const char* names[BUSTER_PEERS] = { 0 };
    for (uint32_t p = 0u; p < plan->peer_count; p += 1u)
    {
        names[p] = plan->peers[p].name;
    }
    return peers_find(names, plan->peer_count, name);
}

static uint32_t peers_mode_index(char letter)
{
    const char* place = letter != '\0' ? strchr(peers_mode_letters, letter) : NULL;
    return place != NULL ? (uint32_t)(place - peers_mode_letters) : BUSTER_PEERS_MODES;
}

// ---------------------------------------------------------------------------
// The turns that are written
// ---------------------------------------------------------------------------

// Takes one line's turn into its place. A turn is settled by its first line whose states each have an outcome: done, a
// failure, the third one that read from storage, or the second one that a hold of its own had no time for.
static void peers_settle(PeersTurn* place, const PeersTurn* line, uint32_t hold)
{
    PeersTurn now = *line;
    bool settled = true;
    for (uint32_t s = 0u; s < BUSTER_PEERS_STATES; s += 1u)
    {
        place->tries[s] += line->outcomes[s] == PEERS_COLD ? 1u : 0u;
        place->cuts[s] += line->outcomes[s] == PEERS_CUT ? 1u : 0u;
        now.outcomes[s] = line->outcomes[s] == PEERS_CUT && place->cuts[s] >= 2u ? PEERS_TOO_LONG : line->outcomes[s];
        settled = settled && now.outcomes[s] != PEERS_CUT && !(now.outcomes[s] == PEERS_COLD && place->tries[s] < BUSTER_PEERS_TRIES);
    }
    if (settled && now.outcomes[0] != PEERS_NOT_DONE)
    {
        memcpy(now.tries, place->tries, sizeof(now.tries));
        memcpy(now.cuts, place->cuts, sizeof(now.cuts));
        now.hold = hold;
        now.settled = true;
        *place = now;
    }
}

static PeersTurns* peers_read(const PeersPlan* plan)
{
    PeersTurns* turns = calloc(1u, sizeof(*turns));
    if (turns == NULL)
    {
        wfb_corpora_die("out of memory");
    }
    FILE* file = fopen(wfb_text("%s/raw/turns", plan->directory), "r");
    char line[2048];
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        char identity[17] = "";
        char link_name[256] = "";
        char mode[2] = "";
        char peer_name[256] = "";
        char outcomes[BUSTER_PEERS_STATES][16] = { "", "" };
        char end[4] = "";
        uint64_t hold = 0u;
        uint32_t round = 0u;
        PeersTurn turn = { 0 };
        PeersSample* s = turn.samples;
        const int fields = sscanf(line,
                                  "%16s %" SCNu64 " %255s %1s %u %255s"
                                  " %15s %16s %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64
                                  " %15s %16s %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %3s",
                                  identity, &hold, link_name, mode, &round, peer_name,
                                  outcomes[0], s[0].hash, &s[0].caller_ns, &s[0].done_ns, &s[0].cpu_us, &s[0].peak_kb, &s[0].read_blocks, &s[0].output_bytes,
                                  outcomes[1], s[1].hash, &s[1].caller_ns, &s[1].done_ns, &s[1].cpu_us, &s[1].peak_kb, &s[1].read_blocks, &s[1].output_bytes, end);
        const uint32_t link = peers_link_index(plan, link_name);
        const uint32_t peer = peers_peer_index(plan, peer_name);
        const uint32_t m = peers_mode_index(mode[0]);
        const uint32_t words[BUSTER_PEERS_STATES] = { peers_find(peers_outcome_words, PEERS_OUTCOMES, outcomes[0]), peers_find(peers_outcome_words, PEERS_OUTCOMES, outcomes[1]) };
        if (fields == 23 && strcmp(end, "end") == 0 && link < plan->link_count && peer < plan->peer_count && m < BUSTER_PEERS_MODES && round < BUSTER_PEERS_ROUNDS && words[0] < PEERS_OUTCOMES &&
            words[1] < PEERS_OUTCOMES && strcmp(identity, plan->links[link].identity) == 0)
        {
            // Lines come in the holds' order.
            if (turns->hold_count == 0u || turns->holds[turns->hold_count - 1u] != hold)
            {
                turns->hold_count += turns->hold_count < BUSTER_PEERS_HOLDS ? 1u : 0u;
                turns->holds[turns->hold_count - 1u] = hold;
            }
            PeersTurn* place = &turns->turns[link][m][round][peer];
            turn.outcomes[0] = (PeersOutcome)words[0];
            turn.outcomes[1] = (PeersOutcome)words[1];
            if (!place->settled)
            {
                peers_settle(place, &turn, turns->hold_count - 1u);
            }
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return turns;
}

// Whether a peer has given up a link in this mode and state, and why.
static bool peers_given_up(const PeersPlan* plan, const PeersTurns* turns, uint32_t link, uint32_t mode, uint32_t peer, uint32_t state, PeersOutcome* outcome)
{
    *outcome = PEERS_DONE;
    for (uint32_t r = 0u; r < plan->links[link].rounds; r += 1u)
    {
        const PeersTurn* turn = &turns->turns[link][mode][r][peer];
        *outcome = turn->settled && turn->outcomes[state] > PEERS_DONE ? turn->outcomes[state] : *outcome;
    }
    return *outcome != PEERS_DONE;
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
    bool over;
    bool left;
};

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
                    if (!turns->turns[l][m][r][order[i]].settled && !peers_given_up(plan, turns, l, m, order[i], 0u, &outcome))
                    {
                        result = (PeersNext){ .link = l, .mode = m, .round = r, .peer = order[i], .left = true };
                        result.over = plan->links[l].over && !peers_given_up(plan, turns, l, m, order[i], 1u, &outcome);
                    }
                }
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// The outputs that were checked
// ---------------------------------------------------------------------------

// What the checker said of a peer's outputs of a link in one mode and state: the hashes that passed, and whether there is
// nothing more to try.
typedef struct PeersReceipt PeersReceipt;
struct PeersReceipt
{
    char passed[4][17];
    uint32_t passed_count;
    uint32_t cuts;
    bool refused;
    bool settled;
};

typedef struct PeersReceipts PeersReceipts;
struct PeersReceipts
{
    PeersReceipt items[BUSTER_PEERS_LINKS][BUSTER_PEERS_MODES][BUSTER_PEERS][BUSTER_PEERS_STATES];
};

// A receipt counts only with all that it was given for: the link's inputs, the linker with its libraries and options, the
// file system, the lanes and the state. Its last word is an outcome's, or what the checker said: passed or refused.
static PeersReceipts* peers_receipts(const PeersPlan* plan)
{
    PeersReceipts* receipts = calloc(1u, sizeof(*receipts));
    if (receipts == NULL)
    {
        wfb_corpora_die("out of memory");
    }
    FILE* file = fopen(wfb_text("%s/raw/receipts", plan->directory), "r");
    char line[1024];
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        char link_name[256] = "";
        char content[17] = "";
        char peer_name[256] = "";
        char subject[17] = "";
        char type[16] = "";
        char mode[2] = "";
        char hash[17] = "";
        char word[16] = "";
        char end[4] = "";
        uint32_t state = 0u;
        const int fields = sscanf(line, "%255s %16s %255s %16s %15s %1s %u %16s %15s %3s", link_name, content, peer_name, subject, type, mode, &state, hash, word, end);
        const uint32_t link = peers_link_index(plan, link_name);
        const uint32_t peer = peers_peer_index(plan, peer_name);
        const uint32_t m = peers_mode_index(mode[0]);
        if (fields == 10 && strcmp(end, "end") == 0 && link < plan->link_count && peer < plan->peer_count && m < BUSTER_PEERS_MODES && state < BUSTER_PEERS_STATES &&
            strcmp(content, plan->links[link].content) == 0 && strcmp(subject, plan->peers[peer].subject) == 0 && strcmp(type, plan->type->name) == 0)
        {
            PeersReceipt* receipt = &receipts->items[link][m][peer][state];
            const bool passed = strcmp(word, "passed") == 0;
            if (passed && receipt->passed_count < sizeof(receipt->passed) / sizeof(receipt->passed[0]))
            {
                memcpy(receipt->passed[receipt->passed_count], hash, sizeof(hash));
                receipt->passed_count += 1u;
            }
            receipt->cuts += strcmp(word, peers_outcome_words[PEERS_CUT]) == 0 ? 1u : 0u;
            receipt->refused = receipt->refused || strcmp(word, "refused") == 0;
            receipt->settled = receipt->settled || strcmp(word, peers_outcome_words[PEERS_CUT]) != 0 || receipt->cuts >= 2u;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return receipts;
}

static bool peers_passed(const PeersReceipt* receipt, const char* hash)
{
    bool result = false;
    for (uint32_t i = 0u; i < receipt->passed_count; i += 1u)
    {
        result = result || strcmp(receipt->passed[i], hash) == 0;
    }
    return result;
}

// Whether the checker has passed these bytes as an output of this link before, whoever wrote them.
static bool peers_passed_before(const PeersReceipts* receipts, uint32_t link, const char* hash)
{
    bool result = false;
    for (uint32_t i = 0u; i < BUSTER_PEERS_MODES * BUSTER_PEERS * BUSTER_PEERS_STATES; i += 1u)
    {
        result = result || peers_passed(&receipts->items[link][i / (BUSTER_PEERS * BUSTER_PEERS_STATES)][i / BUSTER_PEERS_STATES % BUSTER_PEERS][i % BUSTER_PEERS_STATES], hash);
    }
    return result;
}

// Which outputs are checked next: a peer's of a link in a mode, one or both states.
static PeersNext peers_next_check(const PeersPlan* plan, const PeersReceipts* receipts)
{
    PeersNext result = { 0 };
    for (uint32_t l = 0u; !result.left && l < plan->link_count; l += 1u)
    {
        for (uint32_t m = 0u; !result.left && m < BUSTER_PEERS_MODES; m += 1u)
        {
            for (uint32_t p = 0u; !result.left && plan->links[l].modes[m] && p < plan->peer_count; p += 1u)
            {
                const PeersReceipt* states = receipts->items[l][m][p];
                // Without a right output there is none to link over.
                const bool over = plan->links[l].over && !states[1].settled && (!states[0].settled || states[0].passed_count != 0u);
                result = !states[0].settled || over ? (PeersNext){ .link = l, .mode = m, .peer = p, .over = over, .left = true } : result;
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// A link and its times
// ---------------------------------------------------------------------------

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

// What the machine has left for a process, as the kernel estimates it, in KiB.
static uint64_t peers_memory_left(void)
{
    FILE* file = fopen("/proc/meminfo", "r");
    char line[256];
    uint64_t result = UINT64_MAX;
    while (file != NULL && result == UINT64_MAX && fgets(line, sizeof(line), file) != NULL)
    {
        uint64_t left = 0u;
        result = sscanf(line, "MemAvailable: %" SCNu64, &left) == 1 ? left : result;
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return result;
}

// The links' files: how many bytes they have, and how many of them are in memory. Reading stops at a moment.
static uint64_t peers_file_bytes;
static uint64_t peers_cached_bytes;
static uint64_t peers_reading_until;
static bool peers_reading;

static int peers_file(const char* path, const struct stat* status, int kind, struct FTW* walk)
{
    (void)walk;
    const int file = kind == FTW_F && status->st_size > 0 ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    bool late = false;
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
            while (!late && read(file, buffer, sizeof(buffer)) > 0)
            {
                late = wfb_now_ns() > peers_reading_until;
            }
            counted = syscall(451, file, &range, &found, 0) == 0;
        }
        // A kernel without cachestat says nothing: then what the links read decides alone.
        peers_file_bytes += size;
        peers_cached_bytes += counted ? (found.cached * page < size ? found.cached * page : size) : size;
        close(file);
    }
    return late ? 1 : 0;
}

// Reads a link's folder into memory where it isn't there, and returns whether it is then.
static bool peers_warm(const char* folder, uint64_t until_ns)
{
    bool result = false;
    peers_reading_until = until_ns;
    for (uint32_t pass = 0u; !result && pass < 2u; pass += 1u)
    {
        peers_file_bytes = 0u;
        peers_cached_bytes = 0u;
        peers_reading = pass != 0u;
        result = nftw(folder, peers_file, 64, FTW_PHYS) == 0 && peers_file_bytes != 0u && peers_cached_bytes >= peers_file_bytes;
    }
    return result;
}

// Ends every child of this process. As their reaper it gets the ones whose own parent has ended, so that a few calls reach
// all that came of a link, also what has left its session.
static void peers_end_children(void)
{
    DIR* processes = opendir("/proc");
    for (struct dirent* entry = processes != NULL ? readdir(processes) : NULL; entry != NULL; entry = readdir(processes))
    {
        const long pid = strtol(entry->d_name, NULL, 10);
        char path[64];
        char line[512] = "";
        snprintf(path, sizeof(path), "/proc/%ld/stat", pid);
        FILE* file = pid > 0 ? fopen(path, "r") : NULL;
        const char* name_end = file != NULL && fgets(line, sizeof(line), file) != NULL ? strrchr(line, ')') : NULL;
        long parent = 0;
        if (name_end != NULL && sscanf(name_end + 1, " %*c %ld", &parent) == 1 && parent == (long)getpid())
        {
            kill((pid_t)pid, SIGKILL);
        }
        if (file != NULL)
        {
            fclose(file);
        }
    }
    if (processes != NULL)
    {
        closedir(processes);
    }
}

// Where a hold's outputs go.
typedef struct PeersRoom PeersRoom;
struct PeersRoom
{
    const char* folder;
    const char* output;
    uint64_t device;
    int file;
};

// Runs one link and waits for every process that comes of it. Their number is unknown: this process is their reaper.
static PeersOutcome peers_link(const PeersPlan* plan, char* const* command, const char* folder, const PeersRoom* room, const cpu_set_t* all, bool pinned, uint64_t until_ns, const char* log, PeersSample* sample)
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
    *sample = (PeersSample){ .hash = "-" };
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
    PeersOutcome stopped = PEERS_NOT_DONE;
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
        else
        {
            // Sleeps until a child ends, and wakes now and then to see whether it has to stop.
            stopped = stopped != PEERS_NOT_DONE ? stopped : now - begin > plan->link_ns ? PEERS_TOO_LONG : now > until_ns ? PEERS_CUT : peers_memory_left() < plan->memory_kb ? PEERS_NO_MEMORY : PEERS_NOT_DONE;
            if (stopped != PEERS_NOT_DONE)
            {
                peers_end_children();
            }
            const struct timespec moment = { .tv_nsec = stopped != PEERS_NOT_DONE ? 5000000 : 50000000 };
            sigset_t child_ends;
            sigemptyset(&child_ends);
            sigaddset(&child_ends, SIGCHLD);
            (void)sigtimedwait(&child_ends, NULL, &moment);
        }
    }
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    struct stat status;
    const bool made = stat(room->output, &status) == 0 && status.st_size > 0;
    if (made && (uint64_t)status.st_dev != room->device)
    {
        wfb_corpora_die("%s went to another file system than the room's", room->output);
    }
    sample->output_bytes = made ? (uint64_t)status.st_size : 0u;
    return stopped != PEERS_NOT_DONE ? stopped : !placed || !linked || !made ? PEERS_FAILED : sample->read_blocks != 0u ? PEERS_COLD : PEERS_DONE;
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

// A file's hash, from those of its pieces, which eight processes make: SHA-256 of SHA-256s, 16 digits of it. Empty where the
// file doesn't read or a moment has come.
static const char* peers_hash(const char* path, uint64_t bytes, uint64_t until_ns)
{
    const uint64_t pieces = (bytes + (64u << 20) - 1u) / (64u << 20);
    return wfb_corpora_ask(wfb_text("timeout -k 1 %" PRIu64 " sh -c 'seq 0 %" PRIu64 " | xargs -P 8 -I{} sh -c \"echo {} \\$(dd if=\\\"\\$0\\\" bs=64M skip={} count=1 iflag=fullblock status=none | sha256sum)\" \"$0\" | LC_ALL=C sort -n' '%s'"
                                    " | { cat; echo %" PRIu64 "; } | sha256sum | cut -c1-16",
                                    peers_seconds(until_ns), pieces != 0u ? pieces - 1u : 0u, path, bytes));
}

// ---------------------------------------------------------------------------
// A hold
// ---------------------------------------------------------------------------

// What a disk has been written since the machine started, in bytes.
static uint64_t peers_disk_counter(const PeersPlan* plan)
{
    uint64_t t[7] = { 0 };
    FILE* file = fopen(wfb_text("/sys/block/%s/stat", plan->disk), "r");
    const int fields = file != NULL ? fscanf(file, "%" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64, &t[0], &t[1], &t[2], &t[3], &t[4], &t[5], &t[6]) : 0;
    if (fields != 7)
    {
        wfb_corpora_die("no counter of the disk %s", plan->disk);
    }
    fclose(file);
    return t[6] * 512u;
}

// What the disk was written during all holds so far, by anyone. A hold that never wrote its end counts until the next line.
static uint64_t peers_disk_used(const PeersPlan* plan)
{
    FILE* file = fopen(wfb_text("%s/raw/disk", plan->directory), "r");
    char line[256];
    uint64_t result = 0u;
    uint64_t begin = UINT64_MAX;
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        char word[16] = "";
        char end[4] = "";
        uint64_t counter = 0u;
        if (sscanf(line, "%15s %" SCNu64 " %3s", word, &counter, end) == 3 && strcmp(end, "end") == 0)
        {
            // The counter starts again with the machine.
            result += begin == UINT64_MAX ? 0u : counter >= begin ? counter - begin : counter;
            begin = strcmp(word, "from") == 0 ? counter : UINT64_MAX;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    const uint64_t now = peers_disk_counter(plan);
    return result + (begin == UINT64_MAX ? 0u : now >= begin ? now - begin : now);
}

// Runs the checker on an output that a peer has just written, and writes what it says. Bytes that have passed for this link
// before are right again.
static void peers_check(const PeersPlan* plan, const PeersReceipts* receipts, PeersNext next, uint32_t state, const PeersTurn* turn, const PeersRoom* room, uint64_t until_ns, bool whole)
{
    const PeersLink* link = &plan->links[next.link];
    const PeersPeer* peer = &plan->peers[next.peer];
    const PeersSample* sample = &turn->samples[state];
    const char* word = peers_outcome_words[turn->outcomes[state]];
    if (turn->outcomes[state] == PEERS_DONE)
    {
        char* command = wfb_text("timeout -k 1 %" PRIu64, peers_seconds(until_ns));
        for (size_t i = 0u; i < plan->checker.count; i += 1u)
        {
            command = wfb_text("%s '%s'", command, plan->checker.items[i]);
        }
        command = wfb_text("%s '%s' '%s'", command, link->folder, room->output);
        for (size_t i = 0u; i < peer->command.count; i += 1u)
        {
            command = wfb_text("%s '%s'", command, peer->command.items[i]);
        }
        command = next.mode != 0u ? wfb_text("%s --threads=1", command) : command;
        const bool before = peers_passed_before(receipts, next.link, sample->hash);
        const int status = before ? 0 : wfs_shell("%s > '%s/raw/check-%s-%s.log' 2>&1 < /dev/null", command, plan->directory, link->name, peer->name);
        // Whatever it left behind would count for the next link.
        for (pid_t ended = 0; ended >= 0;)
        {
            peers_end_children();
            ended = waitpid(-1, NULL, WNOHANG);
            linker_pause(ended == 0 ? 5 : 0);
        }
        const bool late = status == 124 || status == 137;
        const bool same = status != 0 || before || strcmp(peers_hash(room->output, sample->output_bytes, until_ns + 5000000000u), sample->hash) == 0;
        word = late ? peers_outcome_words[PEERS_CUT] : status == 0 && same ? "passed" : "refused";
    }
    // One that was cut counts only where it had a hold for itself.
    if (whole || strcmp(word, peers_outcome_words[PEERS_CUT]) != 0)
    {
        peers_append(plan, "receipts", wfb_text("%s %s %s %s %s %c %u %s %s", link->name, link->content, peer->name, peer->subject, plan->type->name, peers_mode_letters[next.mode], state, sample->hash, word));
    }
    printf("peers: %s %c %s, %s: %s\n", link->name, peers_mode_letters[next.mode], peer->name, peers_state_names[state], word);
}

// Links a turn's one or two outputs, hashes each after its time, and checks them if that is what the hold is for.
static PeersTurn peers_turn(const PeersPlan* plan, const PeersReceipts* receipts, PeersNext next, const PeersRoom* room, const cpu_set_t* all, uint64_t until_ns, bool whole)
{
    const PeersLink* link = &plan->links[next.link];
    const PeersPeer* peer = &plan->peers[next.peer];
    const char* log = wfb_text("%s/raw/%s-%s.log", plan->directory, link->name, peer->name);
    const WfbWords command = peers_command(peer, next.mode, room->output);
    PeersTurn turn = { .samples = { { .hash = "-" }, { .hash = "-" } } };
    bool going = true;
    unlink(room->output);
    for (uint32_t s = 0u; s < (next.over ? 2u : 1u) && going; s += 1u)
    {
        peers_quiet();
        PeersSample* sample = &turn.samples[s];
        turn.outcomes[s] = peers_link(plan, command.items, link->folder, room, all, next.mode == 1u, until_ns, log, sample);
        // What it read from storage doesn't matter for its bytes.
        turn.outcomes[s] = receipts != NULL && turn.outcomes[s] == PEERS_COLD ? PEERS_DONE : turn.outcomes[s];
        const char* hash = turn.outcomes[s] == PEERS_DONE ? peers_hash(room->output, sample->output_bytes, until_ns + 5000000000u) : "";
        turn.outcomes[s] = turn.outcomes[s] == PEERS_DONE && strlen(hash) != 16u ? PEERS_CUT : turn.outcomes[s];
        if (strlen(hash) == 16u)
        {
            memcpy(sample->hash, hash, sizeof(sample->hash));
        }
        if (receipts != NULL)
        {
            peers_check(plan, receipts, next, s, &turn, room, until_ns, whole);
        }
        going = turn.outcomes[s] == PEERS_DONE;
    }
    unlink(room->output);
    if (plan->type->stored)
    {
        // What wasn't written yet went with the file. The rest is waited for.
        (void)syncfs(room->file);
    }
    return turn;
}

// What a hold ends with, beside 1 for a failure or no progress.
#define BUSTER_PEERS_MORE 0
#define BUSTER_PEERS_ALL_DONE 10

static bool peers_room(const PeersPlan* plan, PeersRoom* room)
{
    struct statfs system = { 0 };
    struct stat status = { 0 };
    const bool there = statfs(plan->room, &system) == 0 && (uint64_t)system.f_type == plan->type->magic;
    *room = (PeersRoom){ .folder = "", .file = -1 };
    if (!there)
    {
        fprintf(stderr, "peers: %s isn't there, or no %s\n", plan->room, plan->type->name);
    }
    else
    {
        room->folder = wfb_corpora_ask(wfb_text("mktemp -d '%s/peers-XXXXXX'", plan->room));
        room->output = wfb_text("%s/output", room->folder);
        room->file = open(room->folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        room->device = room->file >= 0 && fstat(room->file, &status) == 0 ? (uint64_t)status.st_dev : 0u;
    }
    return room->file >= 0;
}

static int peers_hold(const char* directory, bool checking)
{
    const uint64_t start = wfb_now_ns();
    setvbuf(stdout, NULL, _IOLBF, 0u);
    PeersPlan* plan = peers_plan(directory);
    const uint64_t until = start + plan->stop_ns;
    cpu_set_t all;
    sigset_t child_ends;
    sigemptyset(&child_ends);
    sigaddset(&child_ends, SIGCHLD);
    PeersRoom room = { .folder = "", .file = -1 };
    // A linker that crashes would be timed with its core dump, and fill the machine's store of them. For a limit of 1 the
    // kernel makes none, also where it hands them to a program.
    (void)setrlimit(RLIMIT_CORE, &(struct rlimit){ 1u, 1u });
    wfs_expect(wfs_shell("mkdir -p '%s/raw'", plan->directory), "making raw/");
    bool ready = linker_cpus(&all) && prctl(PR_SET_CHILD_SUBREAPER, 1) == 0 && sigprocmask(SIG_BLOCK, &child_ends, NULL) == 0 && peers_room(plan, &room);
    if (ready && checking && plan->checker.count == 0u)
    {
        fprintf(stderr, "peers: peers.conf names no checker\n");
        ready = false;
    }
    if (ready && plan->disk != NULL)
    {
        peers_append(plan, "disk", wfb_text("from %" PRIu64, peers_disk_counter(plan)));
    }
    if (ready)
    {
        peers_prepare(plan);
    }
    const uint64_t files = ready ? peers_files(plan) : 0u;
    // One turn's number for all lines of this hold.
    const uint64_t hold = (uint64_t)time(NULL);
    uint32_t warmed = BUSTER_PEERS_LINKS;
    uint32_t done = 0u;
    int result = 1;
    for (bool more = ready; more;)
    {
        PeersReceipts* receipts = checking ? peers_receipts(plan) : NULL;
        PeersTurns* turns = checking ? NULL : peers_read(plan);
        const PeersNext next = checking ? peers_next_check(plan, receipts) : peers_next(plan, turns);
        PeersLink* link = &plan->links[next.link];
        // As long as the peer took in this mode before, in any round, and a third more.
        uint64_t expected = 0u;
        uint64_t largest = 0u;
        for (uint32_t i = 0u; next.left && turns != NULL && i < BUSTER_PEERS_ROUNDS * BUSTER_PEERS; i += 1u)
        {
            const PeersTurn* before = &turns->turns[next.link][next.mode][i / BUSTER_PEERS][i % BUSTER_PEERS];
            const uint64_t took = before->samples[0].done_ns + before->samples[1].done_ns;
            expected = i % BUSTER_PEERS == next.peer && took > expected ? took : expected;
            largest = before->samples[0].output_bytes > largest ? before->samples[0].output_bytes : largest;
        }
        free(turns);
        expected = expected != 0u ? expected + expected / 3u + 500000000u : plan->stop_ns / 5u < BUSTER_PEERS_UNKNOWN_NS ? plan->stop_ns / 5u : BUSTER_PEERS_UNKNOWN_NS;
        result = !next.left ? BUSTER_PEERS_ALL_DONE : done != 0u ? BUSTER_PEERS_MORE : 1;
        more = next.left && (done == 0u || wfb_now_ns() + expected < until);
        if (more && plan->disk != NULL)
        {
            // Both outputs, as large as the largest yet, or as the inputs.
            largest = largest != 0u ? largest : strtoull(wfb_corpora_ask(wfb_text("du -sbL '%s' | cut -f1", link->folder)), NULL, 10);
            if (peers_disk_used(plan) + 2u * largest + BUSTER_PEERS_SPARE_BYTES > plan->disk_limit)
            {
                fprintf(stderr, "peers: the next turn could write more to %s than its limit allows\n", plan->disk);
                more = false;
                result = 1;
            }
        }
        if (more && link->identity[0] == '\0')
        {
            // The first time, or since a file has changed.
            more = peers_hash_inputs(plan, link, until);
            if (!more)
            {
                fprintf(stderr, "peers: no time to hash the inputs of %s\n", link->name);
            }
        }
        else if (more && (peers_files(plan) != files || peers_listing(link->folder) != link->listing))
        {
            fprintf(stderr, "peers: a linker or an input of %s has changed\n", link->name);
            more = false;
            result = 1;
        }
        else if (more)
        {
            const bool warm = checking || warmed == next.link || peers_warm(link->folder, until);
            const uint64_t now = wfb_now_ns();
            // The turn has all of a hold for itself, but for what comes before any first turn.
            const bool whole = done == 0u && now - start < plan->stop_ns / 8u;
            warmed = warm ? next.link : BUSTER_PEERS_LINKS;
            if (now < until)
            {
                const PeersTurn turn = peers_turn(plan, receipts, next, &room, &all, until, whole);
                const bool cut = turn.outcomes[0] == PEERS_CUT || turn.outcomes[1] == PEERS_CUT;
                const bool cold = turn.outcomes[0] == PEERS_COLD || turn.outcomes[1] == PEERS_COLD;
                warmed = cold ? BUSTER_PEERS_LINKS : warmed;
                if (!checking && (!cut || whole))
                {
                    char* line = wfb_text("%s %" PRIu64 " %s %c %u %s", link->identity, hold, link->name, peers_mode_letters[next.mode], next.round, plan->peers[next.peer].name);
                    for (uint32_t s = 0u; s < BUSTER_PEERS_STATES; s += 1u)
                    {
                        const PeersSample* sample = &turn.samples[s];
                        line = wfb_text("%s %s %s %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64, line, peers_outcome_words[turn.outcomes[s]], sample->hash, sample->caller_ns, sample->done_ns,
                                        sample->cpu_us, sample->peak_kb, sample->read_blocks, sample->output_bytes);
                    }
                    peers_append(plan, "turns", line);
                    printf("peers: %s %c %u %s %s, %.0f ms\n", link->name, peers_mode_letters[next.mode], next.round, plan->peers[next.peer].name, peers_outcome_words[turn.outcomes[0]], 1e-6 * (double)turn.samples[0].caller_ns);
                }
                done += !cut || whole ? 1u : 0u;
                more = !cut;
                result = done != 0u ? BUSTER_PEERS_MORE : 1;
            }
            else
            {
                // Reading the inputs took the hold. The next one finds them in memory.
                more = false;
            }
        }
        free(receipts);
    }
    if (room.file >= 0)
    {
        (void)wfs_shell("rm -rf '%s'", room.folder);
        (void)syncfs(room.file);
        close(room.file);
    }
    if (ready && plan->disk != NULL)
    {
        peers_append(plan, "disk", wfb_text("to %" PRIu64, peers_disk_counter(plan)));
    }
    printf("peers: held %.1f s, %u turns\n", 1e-9 * (double)(wfb_now_ns() - start), done);
    return result;
}

// ---------------------------------------------------------------------------
// The stages of the first linker, by its --time
// ---------------------------------------------------------------------------

typedef struct PeersStage PeersStage;
struct PeersStage
{
    char name[24];
    double values[BUSTER_PEERS_STAGE_ROUNDS]; // ms
};

// The links of one link of the plan with --time: the stages in the order in which they are printed, the first of which is the
// whole, and the lanes and the memory.
typedef struct PeersStages PeersStages;
struct PeersStages
{
    PeersStage stages[BUSTER_PEERS_STAGES];
    uint32_t stage_count;
    uint32_t rounds;
    uint32_t lanes;
    uint64_t peak_kb;
};

// A line of raw/stages for a link that --time told of, from its log: "WHOLE LANES PEAK NAME=MS...", or "" if it has none. The report
// is a line `NAME: N ms on N lanes`, and then two blanks, a stage and its time in each line.
static const char* peers_stage_line(const char* log, uint64_t peak_kb)
{
    char* line = NULL;
    size_t room = 0u;
    char* result = NULL;
    FILE* in = fopen(log, "r");
    while (in != NULL && getline(&line, &room, in) > 0)
    {
        char name[24];
        double ms = 0.0;
        unsigned lanes = 0u;
        const char* colon = strstr(line, ": ");
        if (result == NULL && colon != NULL && sscanf(colon + 2, "%lf ms on %u lane", &ms, &lanes) == 2)
        {
            result = wfb_text("%.3f %u %" PRIu64, ms, lanes, peak_kb);
        }
        else if (result != NULL && strncmp(line, "  ", 2u) == 0 && sscanf(line, " %23s %lf ms", name, &ms) == 2)
        {
            result = wfb_text("%s %s=%.3f", result, name, ms);
        }
    }
    if (in != NULL)
    {
        fclose(in);
    }
    free(line);
    return result != NULL ? result : "";
}

typedef struct PeersFigure PeersFigure;
struct PeersFigure
{
    double median;
    double least;
    double most;
    uint32_t count;
};

static PeersFigure peers_figure(double* values, uint32_t count);

static PeersStages peers_stages(const PeersPlan* plan, const PeersLink* link)
{
    PeersStages result = { .stages = { { .name = "whole" } }, .stage_count = 1u };
    char* line = NULL;
    size_t room = 0u;
    FILE* in = link->identity[0] != '\0' ? fopen(wfb_text("%s/raw/stages", plan->directory), "r") : NULL;
    while (in != NULL && getline(&line, &room, in) > 0)
    {
        const char* words[4 + BUSTER_PEERS_STAGES] = { NULL };
        uint32_t count = 0u;
        const bool complete = strstr(line, " end\n") != NULL;
        for (char* word = strtok(line, " \n"); word != NULL && count < 4u + BUSTER_PEERS_STAGES; word = strtok(NULL, " \n"))
        {
            words[count] = word;
            count += 1u;
        }
        if (complete && count > 5u && strcmp(words[0], link->identity) == 0 && result.rounds < BUSTER_PEERS_STAGE_ROUNDS)
        {
            result.stages[0].values[result.rounds] = strtod(words[2], NULL);
            result.lanes = (uint32_t)strtoul(words[3], NULL, 10);
            const uint64_t peak = strtoull(words[4], NULL, 10);
            result.peak_kb = peak > result.peak_kb ? peak : result.peak_kb;
            for (uint32_t w = 5u; w + 1u < count; w += 1u)
            {
                const char* equals = strchr(words[w], '=');
                const size_t length = equals != NULL ? (size_t)(equals - words[w]) : 0u;
                uint32_t stage = 1u;
                while (stage < result.stage_count && (strlen(result.stages[stage].name) != length || memcmp(result.stages[stage].name, words[w], length) != 0))
                {
                    stage += 1u;
                }
                if (length != 0u && length < sizeof(result.stages[0].name) && stage < BUSTER_PEERS_STAGES)
                {
                    memcpy(result.stages[stage].name, words[w], length);
                    result.stages[stage].values[result.rounds] = strtod(equals + 1, NULL);
                    result.stage_count = stage + 1u > result.stage_count ? stage + 1u : result.stage_count;
                }
            }
            result.rounds += 1u;
        }
    }
    if (in != NULL)
    {
        fclose(in);
    }
    free(line);
    return result;
}

// One hold of `stages`: the first linker's links on its default lanes with --time, each one's rounds behind each other.
static int peers_stage_hold(const char* directory)
{
    const uint64_t start = wfb_now_ns();
    setvbuf(stdout, NULL, _IOLBF, 0u);
    PeersPlan* plan = peers_plan(directory);
    const uint64_t until = start + plan->stop_ns;
    cpu_set_t all;
    sigset_t child_ends;
    sigemptyset(&child_ends);
    sigaddset(&child_ends, SIGCHLD);
    PeersRoom room = { .folder = "", .file = -1 };
    (void)setrlimit(RLIMIT_CORE, &(struct rlimit){ 1u, 1u });
    wfs_expect(wfs_shell("mkdir -p '%s/raw'", plan->directory), "making raw/");
    const bool ready = linker_cpus(&all) && prctl(PR_SET_CHILD_SUBREAPER, 1) == 0 && sigprocmask(SIG_BLOCK, &child_ends, NULL) == 0 && peers_room(plan, &room);
    if (ready)
    {
        peers_prepare(plan);
    }
    uint32_t done = 0u;
    bool failed = false;
    bool left = false;
    for (uint32_t i = 0u; ready && !left && !failed && i < plan->link_count; i += 1u)
    {
        PeersLink* link = &plan->links[i];
        bool warm = !link->modes[0] || link->identity[0] != '\0' || peers_hash_inputs(plan, link, until);
        uint32_t rounds = !link->modes[0] ? BUSTER_PEERS_STAGE_ROUNDS : warm ? peers_stages(plan, link).rounds : 0u;
        warm = rounds == BUSTER_PEERS_STAGE_ROUNDS || (warm && peers_warm(link->folder, until));
        const char* log = wfb_text("%s/raw/stages-%s.log", plan->directory, link->name);
        WfbWords command = peers_command(&plan->peers[0], 0u, room.output);
        wfb_word(&command, "--time");
        uint64_t took = 0u;
        for (; warm && !failed && rounds < BUSTER_PEERS_STAGE_ROUNDS && wfb_now_ns() + took + took / 3u < until; rounds += 1u)
        {
            PeersSample sample;
            unlink(room.output);
            peers_quiet();
            const PeersOutcome outcome = peers_link(plan, command.items, link->folder, &room, &all, false, until, log, &sample);
            const char* line = outcome == PEERS_DONE ? peers_stage_line(log, sample.peak_kb) : "";
            took = sample.done_ns;
            failed = outcome == PEERS_FAILED || (outcome == PEERS_DONE && line[0] == '\0');
            warm = outcome == PEERS_DONE;
            if (warm && !failed)
            {
                peers_append(plan, "stages", wfb_text("%s %s %s", link->identity, link->name, line));
                printf("peers: %s, %.0f ms with --time\n", link->name, 1e-6 * (double)sample.caller_ns);
                done += 1u;
            }
        }
        left = !failed && (!warm || rounds < BUSTER_PEERS_STAGE_ROUNDS);
    }
    if (room.file >= 0)
    {
        (void)wfs_shell("rm -rf '%s'", room.folder);
        close(room.file);
    }
    printf("peers: held %.1f s, %u links with --time\n", 1e-9 * (double)(wfb_now_ns() - start), done);
    return !ready || failed ? 1 : !left ? BUSTER_PEERS_ALL_DONE : done != 0u ? BUSTER_PEERS_MORE : 1;
}

static void peers_print_stages(FILE* out, const PeersPlan* plan)
{
    bool headed = false;
    for (uint32_t i = 0u; i < plan->link_count; i += 1u)
    {
        const PeersLink* link = &plan->links[i];
        const PeersStages stages = peers_stages(plan, link);
        if (stages.rounds != 0u && !headed)
        {
            headed = true;
            fprintf(out, "\n**The stages of %s by its --time, with no output there:** medians in ms, and the most memory in GiB\n\n| Link | Lanes | Peak |", plan->peers[0].name);
            for (uint32_t s = 0u; s < stages.stage_count; s += 1u)
            {
                fprintf(out, " %s |", stages.stages[s].name);
            }
            fprintf(out, "\n| --- | ---: | ---: |");
            for (uint32_t s = 0u; s < stages.stage_count; s += 1u)
            {
                fprintf(out, " ---: |");
            }
            fprintf(out, "\n");
        }
        if (stages.rounds != 0u)
        {
            fprintf(out, "| %s | %u | %.2f |", link->name, stages.lanes, (double)stages.peak_kb / 1048576.0);
            for (uint32_t s = 0u; s < stages.stage_count; s += 1u)
            {
                double values[BUSTER_PEERS_STAGE_ROUNDS];
                memcpy(values, stages.stages[s].values, sizeof(values));
                fprintf(out, " %.1f |", peers_figure(values, stages.rounds).median);
            }
            fprintf(out, "%s\n", stages.rounds < BUSTER_PEERS_STAGE_ROUNDS ? " not finished" : "");
        }
    }
}

// Takes the lock for one hold after another until nothing is left. contain.sh, which lies beside peers.conf, ends every
// process of a hold before the lock goes, in a control group that the user's systemd gives it.
static int peers_run(const char* given, const char* self, const char* step)
{
    const PeersPlan* plan = peers_plan(given);
    const char* program = wfb_corpora_ask(wfb_text("realpath -e '%s'", self));
    const unsigned pause = (unsigned)atoi(wfb_corpora_setting("BUSTER_SWEEP_PAUSE", "30"));
    wfs_prepare_run(plan->directory);
    wfs_expect(wfs_shell("test -s '%s/contain.sh'", plan->directory), "finding contain.sh beside peers.conf");
    int failures = 0;
    int status = BUSTER_PEERS_MORE;
    while (status != BUSTER_PEERS_ALL_DONE && failures < 3)
    {
        status = wfs_shell("\"%s\" systemd-run --user --scope --quiet -p Delegate=yes bash '%s/contain.sh' " BUSTER_PEERS_CONTAIN_SECONDS " '%s' --linker peers %s '%s'",
                           wfb_corpora_setting("BUSTER_SWEEP_LOCK", "$HOME/buster-fast-bench/exclusive.sh"), plan->directory, wfs_plain(program), step, plan->directory);
        failures = status == BUSTER_PEERS_MORE || status == BUSTER_PEERS_ALL_DONE ? 0 : failures + 1;
        if (status != BUSTER_PEERS_ALL_DONE)
        {
            // Others wait for the lock too.
            sleep(pause);
        }
    }
    printf("peers: %s\n", failures < 3 ? "finished" : "stopped after three holds without a result");
    return failures < 3 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// The report
// ---------------------------------------------------------------------------

static int peers_compare(const void* a, const void* b)
{
    const double left = *(const double*)a;
    const double right = *(const double*)b;
    return (left > right) - (left < right);
}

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

// A row of the tables: a link in a mode and state.
typedef struct PeersRow PeersRow;
struct PeersRow
{
    const PeersPlan* plan;
    const PeersTurns* turns;
    uint32_t link;
    uint32_t mode;
    uint32_t state;
};

// The rounds' figures of a peer, or their ratios to another one's in the same round; of all holds, or one.
static PeersFigure peers_rounds(const PeersRow* row, uint32_t peer, PeersMeasure measure, uint32_t to, uint32_t hold)
{
    double values[BUSTER_PEERS_ROUNDS];
    uint32_t count = 0u;
    for (uint32_t r = 0u; r < row->plan->links[row->link].rounds; r += 1u)
    {
        const PeersTurn* turn = &row->turns->turns[row->link][row->mode][r][peer];
        const PeersTurn* other = &row->turns->turns[row->link][row->mode][r][to < BUSTER_PEERS ? to : peer];
        if (turn->settled && turn->outcomes[row->state] == PEERS_DONE && other->settled && other->outcomes[row->state] == PEERS_DONE && (hold == UINT32_MAX || turn->hold == hold))
        {
            values[count] = peers_value(&turn->samples[row->state], measure) / (to < BUSTER_PEERS ? peers_value(&other->samples[row->state], measure) : 1.0);
            count += 1u;
        }
    }
    return peers_figure(values, count);
}

// Who is the fastest of the peers that rank: the one with the lowest median, if each other one took longer than it in every
// round. Otherwise those that it can't be told from are named.
static const char* peers_fastest(const PeersRow* row, const bool* ranks, PeersMeasure measure)
{
    const PeersPlan* plan = row->plan;
    uint32_t best = plan->peer_count;
    uint32_t ranked = 0u;
    double least = 0.0;
    for (uint32_t p = 0u; p < plan->peer_count; p += 1u)
    {
        const double median = ranks[p] ? peers_rounds(row, p, measure, BUSTER_PEERS, UINT32_MAX).median : 0.0;
        const bool better = ranks[p] && (best == plan->peer_count || median < least);
        best = better ? p : best;
        least = better ? median : least;
        ranked += ranks[p] ? 1u : 0u;
    }
    char* near = wfb_text("%s", "");
    for (uint32_t p = 0u; ranked > 1u && p < plan->peer_count; p += 1u)
    {
        near = ranks[p] && p != best && peers_rounds(row, p, measure, best, UINT32_MAX).least <= 1.0 ? wfb_text("%s, %s", near, plan->peers[p].name) : near;
    }
    return ranked < 2u                                                     ? "" :
           plan->links[row->link].rounds < BUSTER_PEERS_INTERVAL_ROUNDS ? "too few rounds to say" :
           near[0] != '\0'                                              ? wfb_text("nobody: %s can't be told apart", wfb_text("%s%s", plan->peers[best].name, near)) :
                                                                          plan->peers[best].name;
}

static void peers_print_row(FILE* out, const PeersRow* row, const PeersReceipts* receipts)
{
    const PeersPlan* plan = row->plan;
    const PeersLink* link = &plan->links[row->link];
    fprintf(out, "\n**%s, %s, %s**\n\n| Linker | Until the caller goes on, ms | of %s's [least, most] | in each hold | Until all is done, ms | CPU, s | Peak, GiB | |\n| --- | ---: | ---: | --- | ---: | ---: | ---: | --- |\n",
            link->name, peers_mode_names[row->mode], peers_state_names[row->state], plan->peers[0].name);
    bool ranks[BUSTER_PEERS] = { false };
    for (uint32_t p = 0u; p < plan->peer_count; p += 1u)
    {
        PeersOutcome outcome = PEERS_DONE;
        const bool given_up = peers_given_up(plan, row->turns, row->link, row->mode, p, row->state, &outcome) || peers_given_up(plan, row->turns, row->link, row->mode, p, 0u, &outcome);
        const PeersFigure caller = peers_rounds(row, p, PEERS_CALLER, BUSTER_PEERS, UINT32_MAX);
        const PeersFigure ratio = peers_rounds(row, p, PEERS_CALLER, 0u, UINT32_MAX);
        const PeersReceipt* receipt = &receipts->items[row->link][row->mode][p][row->state];
        uint32_t checked = 0u;
        for (uint32_t r = 0u; r < link->rounds; r += 1u)
        {
            const PeersTurn* turn = &row->turns->turns[row->link][row->mode][r][p];
            checked += turn->settled && turn->outcomes[row->state] == PEERS_DONE && peers_passed(receipt, turn->samples[row->state].hash) ? 1u : 0u;
        }
        ranks[p] = !given_up && caller.count == link->rounds && checked == link->rounds;
        if (given_up || caller.count == 0u)
        {
            fprintf(out, "| %s | - | - | - | - | - | - | %s |\n", plan->peers[p].name, given_up ? peers_outcome_texts[outcome] : "not timed yet");
        }
        else
        {
            fprintf(out, "| %s | %.1f | %.3f [%.3f, %.3f] |", plan->peers[p].name, caller.median, ratio.median, ratio.least, ratio.most);
            for (uint32_t h = 0u; h < row->turns->hold_count; h += 1u)
            {
                const PeersFigure part = peers_rounds(row, p, PEERS_CALLER, 0u, h);
                if (part.count != 0u)
                {
                    fprintf(out, " %.3f", part.median);
                }
            }
            fprintf(out, " | %.1f | %.2f | %.2f | %s%s |\n", peers_rounds(row, p, PEERS_DONE_TIME, BUSTER_PEERS, UINT32_MAX).median, peers_rounds(row, p, PEERS_CPU, BUSTER_PEERS, UINT32_MAX).median,
                    peers_rounds(row, p, PEERS_PEAK, BUSTER_PEERS, UINT32_MAX).median,
                    ranks[p] ? "" : receipt->refused ? "wrong output, not ranked" : !receipt->settled ? "not validated, not ranked" : checked != caller.count ? "other bytes than the validated ones, not ranked" : "not ranked yet",
                    caller.count == link->rounds ? "" : wfb_text(", %u of %u rounds", caller.count, link->rounds));
        }
    }
    if (link->rounds < BUSTER_PEERS_INTERVAL_ROUNDS)
    {
        fprintf(out, "\nWith %u rounds, least and most are a range and no interval.\n", link->rounds);
    }
    const char* fastest = peers_fastest(row, ranks, PEERS_CALLER);
    const char* fastest_done = peers_fastest(row, ranks, PEERS_DONE_TIME);
    if (fastest[0] != '\0')
    {
        fprintf(out, "\nFastest: %s%s.\n", fastest, strcmp(fastest, fastest_done) == 0 ? "" : wfb_text("; until all is done, %s", fastest_done));
    }
}

static void peers_print(FILE* out, const PeersPlan* plan, const PeersTurns* turns, const PeersReceipts* receipts)
{
    fprintf(out, "Outputs on %s. The linkers, each with a hash of its executable, its libraries and its options:\n\n", plan->type->name);
    for (uint32_t p = 0u; p < plan->peer_count; p += 1u)
    {
        fprintf(out, "- %s `%s`:", plan->peers[p].name, plan->peers[p].subject);
        for (size_t i = 0u; i < plan->peers[p].command.count; i += 1u)
        {
            fprintf(out, " %s", plan->peers[p].command.items[i]);
        }
        fprintf(out, "\n");
    }
    for (uint32_t i = 0u; i < plan->link_count * BUSTER_PEERS_MODES * BUSTER_PEERS_STATES; i += 1u)
    {
        const PeersRow row = {
            .plan = plan,
            .turns = turns,
            .link = i / (BUSTER_PEERS_MODES * BUSTER_PEERS_STATES),
            .mode = i / BUSTER_PEERS_STATES % BUSTER_PEERS_MODES,
            .state = i % BUSTER_PEERS_STATES,
        };
        if (plan->links[row.link].modes[row.mode] && (row.state == 0u || plan->links[row.link].over))
        {
            peers_print_row(out, &row, receipts);
        }
    }
    peers_print_stages(out, plan);
}

static int peers_report(const char* directory)
{
    PeersPlan* plan = peers_plan(directory);
    peers_prepare(plan);
    PeersTurns* turns = peers_read(plan);
    PeersReceipts* receipts = peers_receipts(plan);
    peers_print(stdout, plan, turns, receipts);
    const int result = peers_next(plan, turns).left ? 3 : 0;
    free(turns);
    free(receipts);
    return result;
}

// ---------------------------------------------------------------------------
// The self-test
// ---------------------------------------------------------------------------

// The self-test's linkers are shell scripts, which take `-o OUTPUT` as the third word.
static bool peers_script(const char* work, const char* name, const char* text)
{
    return wfs_shell("printf '#!/bin/sh\\n%s\\n' > '%s/%s' && chmod 755 '%s/%s'", text, work, name, work, name) == 0;
}

// Holds, each in a process of its own as it changes what its children do, until nothing is left or `most` have run; the last
// one's status.
// Holds until all is done, but at most `most`: 'h' that time, 'c' that check, or 's' for the stages.
static int peers_test_holds(const char* directory, char step, int most)
{
    int result = 1;
    for (int i = 0; i < most && result != BUSTER_PEERS_ALL_DONE; i += 1)
    {
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            const int null = open("/dev/null", O_WRONLY);
            dup2(null, 1);
            dup2(null, 2);
            _exit(step == 's' ? peers_stage_hold(directory) : peers_hold(directory, step == 'c'));
        }
        int status = 1;
        result = waitpid(child, &status, 0) == child && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    return result;
}

static bool peers_test_conf(const char* directory, const char* type, const char* lines)
{
    return wfs_shell("mkdir -p '%s/raw' && printf 'suite %s/../suite\\nroom %s %s\\n%s' > '%s/peers.conf'", directory, directory, directory, type, lines, directory) == 0;
}

static char* peers_test_report(const char* directory)
{
    PeersPlan* plan = peers_plan(directory);
    peers_prepare(plan);
    PeersTurns* turns = peers_read(plan);
    PeersReceipts* receipts = peers_receipts(plan);
    char* text = NULL;
    size_t size = 0u;
    FILE* out = open_memstream(&text, &size);
    peers_print(out, plan, turns, receipts);
    fclose(out);
    free(turns);
    free(receipts);
    return text;
}

// Whether `line`, up to its end, has `text`.
static bool peers_test_line(const char* report, const char* line, const char* text)
{
    const char* begin = strstr(report, line);
    const char* found = begin != NULL ? strstr(begin, text) : NULL;
    const char* end = begin != NULL ? strchr(begin, '\n') : NULL;
    return found != NULL && end != NULL && found < end;
}

// The winner's rule on times that are given: three linkers, of which the third is `third` times as slow as the first and the
// second is slower in all rounds but, with `near`, one.
static bool peers_test_fastest(uint32_t rounds, bool near, const char* expected)
{
    PeersPlan* plan = calloc(1u, sizeof(*plan));
    PeersTurns* turns = calloc(1u, sizeof(*turns));
    static const char* const names[3] = { "a", "b", "c" };
    static const bool ranks[BUSTER_PEERS] = { true, true, true };
    bool result = plan != NULL && turns != NULL;
    for (uint32_t p = 0u; result && p < 3u; p += 1u)
    {
        plan->peers[p].name = names[p];
        for (uint32_t r = 0u; r < rounds; r += 1u)
        {
            const uint64_t drift = 1000000u + 100000u * r;
            const uint64_t slower = p == 0u ? 0u : p == 2u ? 900000u : near && r == 2u ? 0u : 5000u;
            turns->turns[0][0][r][p] = (PeersTurn){ .settled = true, .outcomes = { PEERS_DONE }, .samples = { { .caller_ns = drift + slower - (near && r == 2u && p == 1u ? 5000u : 0u) } } };
        }
    }
    if (result)
    {
        plan->peer_count = 3u;
        plan->link_count = 1u;
        plan->links[0].rounds = rounds;
        const PeersRow row = { .plan = plan, .turns = turns };
        result = strcmp(peers_fastest(&row, ranks, PEERS_CALLER), expected) == 0;
    }
    free(plan);
    free(turns);
    return result;
}

static int peers_self_test(void)
{
    const char* work = wfb_corpora_ask("cd \"$(mktemp -d \"${TMPDIR:-/tmp}/wf-peers-XXXXXX\")\" && pwd -P");
    struct statfs system = { 0 };
    const char* type = "";
    const char* other = "";
    bool ok = work[0] != '\0' && statfs(work, &system) == 0;
    for (uint32_t t = 0u; ok && t < BUSTER_PEERS_ROOM_TYPES; t += 1u)
    {
        const bool here = peers_room_types[t].magic == (uint64_t)system.f_type;
        type = here ? peers_room_types[t].name : type;
        other = here ? other : peers_room_types[t].name;
    }
    if (ok && type[0] == '\0')
    {
        printf("wf_bench --self-test: --linker peers SKIP (%s is on a file system that peers.conf has no name for)\n", work);
    }
    ok = ok && type[0] != '\0' && wfs_shell("mkdir -p '%s/suite/one' '%s/suite/two' && echo x > '%s/suite/one/rsp' && head -c 9000 /dev/zero > '%s/suite/two/rsp'", work, work, work, work) == 0;
    ok = ok && peers_script(work, "plain", "sleep 0.03; echo out > \"$3\"") && peers_script(work, "again", "sleep 0.03; echo out > \"$3\"") && peers_script(work, "slow", "sleep 0.06; echo out > \"$3\"");
    ok = ok && peers_script(work, "fails", "exit 1") && peers_script(work, "hangs", "sleep 20") && peers_script(work, "wrong", "echo no > \"$3\"");
    // One whose process ends at once and leaves another behind, which notes when it ends: the next link must start after it.
    ok = ok && peers_script(work, "leaves", wfb_text("echo out > \"$3\"; (sleep 0.2; date +%%%%s%%%%N >> %s/left) &", work));
    ok = ok && peers_script(work, "notes", wfb_text("date +%%%%s%%%%N >> %s/noted; sleep 0.03; echo out > \"$3\"", work));
    // One that makes an output only where the other times' options and folder are as they should be.
    ok = ok && peers_script(work, "asks", "test \"$1\" = @rsp && test -f rsp && test \"$4\" = --threads=1 && test \"$5\" = --mine && test -z \"$BUSTER_LD_SOCKET\" && sleep 0.03 && echo out > \"$3\"");
    // One that writes other bytes each time over an output, and one that hangs over an output, with a process that has left its
    // session and heeds no signal that can be ignored.
    ok = ok && peers_script(work, "varies", "if [ -e \"$3\" ]; then { echo out; date +%%N; } > \"$3\"; else echo out > \"$3\"; fi");
    ok = ok && peers_script(work, "stubborn", wfb_text("if [ -e \"$3\" ]; then trap \"\" TERM HUP INT; setsid sh -c \"trap : TERM HUP INT; sleep 31; : %s\" & sleep 31; else echo out > \"$3\"; fi", work));
    // The checker: an output's first line is `out`, and the link's folder has its response file.
    ok = ok && peers_script(work, "checker", "test -f \"$1/rsp\" && test \"$(head -n 1 \"$2\")\" = out && test -x \"$3\"");
    const char* checker = wfb_text("checker %s/checker\\n", work);
    char* peers = wfb_text("%s", "");
    static const char* const names[] = { "plain", "again", "slow", "fails", "hangs", "leaves", "notes", "asks", "varies", "wrong" };
    for (uint32_t i = 0u; i < sizeof(names) / sizeof(names[0]); i += 1u)
    {
        peers = wfb_text("%speer %s %s/%s%s\\n", peers, names[i], work, names[i], strcmp(names[i], "asks") == 0 ? " --mine" : "");
    }
    const char* first = wfb_text("%s/first", work);
    ok = ok && peers_test_conf(first, type, wfb_text("limit 6000 1500\\n%s%slink one f 3 both\\nlink two f 1 fresh\\n", checker, peers));
    setenv("BUSTER_LD_SOCKET", "/nonexistent", 1);
    bool level = false;
    bool slower = false;
    bool given_up = false;
    bool waits = false;
    bool whole = false;
    bool shown = false;
    bool anew = false;
    ok = ok && peers_test_holds(first, 'h', 30) == BUSTER_PEERS_ALL_DONE;
    if (ok)
    {
        PeersPlan* plan = peers_plan(first);
        peers_prepare(plan);
        PeersTurns* turns = peers_read(plan);
        PeersOutcome fails = PEERS_DONE;
        PeersOutcome hangs = PEERS_DONE;
        PeersOutcome others = PEERS_DONE;
        const PeersRow fresh = { .plan = plan, .turns = turns, .mode = 2u };
        const PeersRow over = { .plan = plan, .turns = turns, .mode = 2u, .state = 1u };
        const PeersFigure again = peers_rounds(&fresh, 1u, PEERS_CALLER, 0u, UINT32_MAX);
        const PeersFigure slow = peers_rounds(&over, 2u, PEERS_CALLER, 0u, UINT32_MAX);
        const PeersFigure leaves = peers_rounds(&fresh, 5u, PEERS_CALLER, BUSTER_PEERS, UINT32_MAX);
        const PeersFigure leaves_done = peers_rounds(&fresh, 5u, PEERS_DONE_TIME, BUSTER_PEERS, UINT32_MAX);
        level = again.count == 3u && again.median > 0.85 && again.median < 1.15;
        slower = slow.count == 3u && slow.median > 1.4 && slow.least > 1.0;
        given_up = peers_given_up(plan, turns, 0u, 2u, 3u, 0u, &fails) && fails == PEERS_FAILED && peers_given_up(plan, turns, 0u, 2u, 4u, 0u, &hangs) && hangs == PEERS_TOO_LONG &&
                   !peers_given_up(plan, turns, 0u, 2u, 7u, 0u, &others) && !peers_given_up(plan, turns, 0u, 2u, 7u, 1u, &others);
        // No link starts between the end of one that leaves a process behind and that process's own end.
        waits = leaves.median < 100.0 && leaves_done.median > 180.0 &&
                wfs_shell("cd '%s' && test $(wc -l < left) -eq 7 && while read -r end; do while read -r at; do test $at -lt $((end - 190000000)) || test $at -gt $end || exit 1; done < noted; done < left", work) == 0;
        // Before any output was checked nobody ranks.
        char* before = peers_test_report(first);
        shown = strstr(before, "Fastest") == NULL && peers_test_line(before, "| plain |", "not validated, not ranked") && peers_test_line(before, "| fails |", "can't link it") && peers_test_line(before, "| hangs |", "too long for a hold");
        free(before);
        shown = shown && peers_test_holds(first, 'c', 30) == BUSTER_PEERS_ALL_DONE;
        char* after = peers_test_report(first);
        const char* one_over = strstr(after, "**one, one lane on any CPU, over its last output**");
        const char* two = strstr(after, "**two,");
        shown = shown && one_over != NULL && two != NULL && peers_test_line(after, "| plain |", "|  |") && peers_test_line(after, "| wrong |", "wrong output, not ranked") && peers_test_line(after, "| varies |", "|  |") &&
                peers_test_line(one_over, "| varies |", "other bytes than the validated ones, not ranked") && peers_test_line(two, "Fastest: ", "too few rounds to say");
        free(after);
        // A line that is cut short, another identity's, and later ones of a turn that is settled.
        FILE* file = fopen(wfb_text("%s/raw/turns", first), "a");
        const char* identity = plan->links[0].identity;
        fprintf(file, "%s 9 one f 0 plain done 0123456789abcdef 1 1 1 1 0 1 done 0123456789abcdef 1 1 1 1 0\n", identity);
        fprintf(file, "0123456789abcdef 9 one f 0 plain done 0123456789abcdef 1 1 1 1 0 1 done 0123456789abcdef 1 1 1 1 0 1 end\n");
        fprintf(file, "%s 9 one f 0 plain done 0123456789abcdef 1 1 1 1 0 1 done 0123456789abcdef 1 1 1 1 0 1 end\n", identity);
        fclose(file);
        PeersTurns* later = peers_read(plan);
        whole = later->turns[0][2][0][0].samples[0].caller_ns == turns->turns[0][2][0][0].samples[0].caller_ns && later->turns[0][2][0][0].samples[1].caller_ns == turns->turns[0][2][0][0].samples[1].caller_ns;
        free(later);
        // A turn whose link read from storage is open until the third time, and one that a hold cut short until the second.
        for (uint32_t i = 0u; whole && i < 6u; i += 1u)
        {
            const bool cold = i < 3u;
            const uint32_t lines = i % 3u + 1u;
            PeersTurn place = { 0 };
            PeersTurn line = { .outcomes = { cold ? PEERS_COLD : PEERS_DONE, cold ? PEERS_NOT_DONE : PEERS_CUT }, .samples = { { .caller_ns = 7u } } };
            for (uint32_t n = 0u; n < lines && !place.settled; n += 1u)
            {
                peers_settle(&place, &line, 0u);
            }
            whole = place.settled == (lines >= (cold ? 3u : 2u)) && (!place.settled || (cold ? place.outcomes[0] == PEERS_COLD : place.outcomes[0] == PEERS_DONE && place.outcomes[1] == PEERS_TOO_LONG && place.samples[0].caller_ns == 7u));
        }
        free(turns);
        // Another executable at the same path starts all links over, and another input its own.
        anew = wfs_shell("echo '# another' >> '%s/again'", work) == 0;
        peers_prepare(plan);
        anew = anew && strcmp(plan->links[0].identity, identity) != 0;
        const char* second = plan->links[1].identity;
        anew = anew && wfs_shell("echo y >> '%s/suite/one/rsp'", work) == 0;
        PeersPlan* now = peers_plan(first);
        peers_prepare(now);
        anew = anew && now->links[0].identity[0] == '\0' && strcmp(now->links[1].identity, second) == 0;
        PeersTurns* none = peers_read(now);
        anew = anew && peers_next(now, none).left && !none->turns[1][2][0][0].settled;
        free(none);
    }
    // A link that has no time over its last output: stopped with all that came of it before the hold's end, twice, and then its
    // first times stand alone.
    const char* cut = wfb_text("%s/cut", work);
    bool ended = ok && peers_test_conf(cut, type, wfb_text("limit 2000 60000\\npeer plain %s/plain\\npeer stubborn %s/stubborn\\nlink two f 1 both\\n", work, work));
    const uint64_t begin = wfb_now_ns();
    ended = ended && peers_test_holds(cut, 'h', 6) == BUSTER_PEERS_ALL_DONE;
    const double took = 1e-9 * (double)(wfb_now_ns() - begin);
    if (ended)
    {
        char* text = peers_test_report(cut);
        const char* over = strstr(text, "over its last output");
        ended = took < 15.0 && peers_test_line(text, "| stubborn |", "not validated") && over != NULL && peers_test_line(over, "| stubborn |", "too long for a hold") && wfs_shell("! pgrep -f '[/]%s' > /dev/null", work + 1) == 0;
        free(text);
    }
    // The stages that a linker prints with --time, in the report of a plan whose other links are open.
    const char* staged = wfb_text("%s/staged", work);
    bool stages = ok && peers_script(work, "tells", "test \"$4\" = --time && { echo \"ld: 30.5 ms on 2 lanes\"; echo \"  open  1.25 ms objects 9 bytes\"; echo \"  write 20.0 ms layout 3.0 count 2.0\"; } >&2; echo out > \"$3\"") &&
                  peers_test_conf(staged, type, wfb_text("limit 6000 1500\\npeer tells %s/tells\\npeer plain %s/plain\\nlink one f 1 fresh\\nlink two d 1 fresh\\n", work, work)) &&
                  peers_test_holds(staged, 's', 3) == BUSTER_PEERS_ALL_DONE;
    if (stages)
    {
        char* text = peers_test_report(staged);
        stages = strstr(text, "| Link | Lanes | Peak | whole | open | write |") != NULL && peers_test_line(text, "| two | 2 |", "| 30.5 | 1.2 | 20.0 |") && strstr(text, "| one | 2 |") == NULL;
        free(text);
    }
    // Another file system than the one that is named, a machine without the memory, and a disk without the room.
    const char* place = wfb_text("%s/place", work);
    const char* rest = wfb_text("limit 4000 2000\\npeer plain %s/plain\\npeer slow %s/slow\\nlink two f 1 fresh\\n", work, work);
    bool refuses = ok && peers_test_conf(place, other, rest) && peers_test_holds(place, 'h', 1) == 1 && wfs_shell("test ! -e '%s/raw/turns'", place) == 0;
    refuses = refuses && peers_test_conf(place, type, wfb_text("memory 1000000\\n%s", rest)) && peers_test_holds(place, 'h', 6) == BUSTER_PEERS_ALL_DONE && wfs_shell("grep -q ' memory ' '%s/raw/turns'", place) == 0;
    const char* disk = wfb_corpora_ask("ls /sys/block | grep -v '^loop\\|^ram' | head -n 1");
    refuses = refuses && (disk[0] == '\0' || (wfs_shell("rm '%s/raw/turns'", place) == 0 && peers_test_conf(place, type, wfb_text("disk %s 40\\n%s", disk, rest)) && peers_test_holds(place, 'h', 1) == 1 &&
                                              wfs_shell("test ! -e '%s/raw/turns' && grep -q '^to ' '%s/raw/disk'", place, place) == 0));
    unsetenv("BUSTER_LD_SOCKET");
    const bool winner = peers_test_fastest(6u, false, "a") && peers_test_fastest(6u, true, "nobody: a, b can't be told apart") && peers_test_fastest(5u, false, "too few rounds to say");
    const bool skipped = type[0] == '\0' && work[0] != '\0';
    const bool passed = skipped || (ok && level && slower && given_up && waits && whole && shown && anew && ended && stages && refuses && winner);
    if (!passed)
    {
        fprintf(stderr, "wf_bench --self-test FAIL: --linker peers: ran %d, level %d, slower %d, given up %d, waits %d, whole %d, shown %d, anew %d, ended %d in %.1f s, stages %d, refuses %d, winner %d (%s)\n", (int)ok, (int)level, (int)slower,
                (int)given_up, (int)waits, (int)whole, (int)shown, (int)anew, (int)ended, took, (int)stages, (int)refuses, (int)winner, work);
    }
    else
    {
        (void)wfs_shell("rm -rf '%s'", work);
    }
    printf("wf_bench --self-test: --linker peers %s (two equal linkers read level and a delay shows; one that fails or hangs is given up; a process that is left behind delays the next link; the same command, "
           "folder and environment for all; a line cut short and another identity's don't count; a link that reads from storage is timed again, and given up the third time; only outputs with the bytes that the checker "
           "passed rank; another executable or input starts over; a hold ends in time with all that it started; the stages of --time are in the report; another file system, too little memory and a full disk are refused; a winner beats each other one in every "
           "round)\n",
           passed ? "PASS" : "FAIL");
    return passed ? 0 : 1;
}

static int peers_main(const char* self, int count, char** arguments)
{
    int result = 2;
    const char* step = count == 2 ? arguments[0] : "";
    if (strcmp(step, "run") == 0)
    {
        result = peers_run(wfs_plain(arguments[1]), self, "hold");
    }
    else if (strcmp(step, "validate") == 0)
    {
        result = peers_run(wfs_plain(arguments[1]), self, "check");
    }
    else if (strcmp(step, "stages") == 0)
    {
        result = peers_run(wfs_plain(arguments[1]), self, "stage");
    }
    else if (strcmp(step, "stage") == 0)
    {
        result = peers_stage_hold(wfs_plain(arguments[1]));
    }
    else if (strcmp(step, "hold") == 0 || strcmp(step, "check") == 0)
    {
        result = peers_hold(wfs_plain(arguments[1]), strcmp(step, "check") == 0);
    }
    else if (strcmp(step, "report") == 0)
    {
        result = peers_report(wfs_plain(arguments[1]));
    }
    else
    {
        fputs("usage: wf_bench --linker peers validate DIR | run DIR | stages DIR | report DIR | check DIR | hold DIR | stage DIR\n", stderr);
    }
    return result;
}
