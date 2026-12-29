// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The runner the 9700X job runs its tests through, for the parallel command:
//
//   build/compiler parallel [--jobs N] [--timeout SECONDS] [--github] [--fail-fast] [--shard K/N [--costs FILE]] [--memory MIB] [LIST]
//
// LIST (standard input without one) is a list of commands. Each starts at a heading, a line `== TITLE`, and its script
// is the lines after it, up to the next heading; before the first heading there may be blank lines and comments (`#`).
// A title that ends with `[N CPUs]` (N from 2) says that its command keeps N CPUs busy, with lanes or processes of its
// own; any other runs on 1. The runner starts the commands in the list's order, each once the commands running leave it
// room: their CPUs come to at most --jobs (by default as many as the cores of the CPUs this process may run on), and a
// command of more runs alone, on all of them. A command that doesn't fit yet holds back the ones after it. Each script
// runs in a bash of its own as GitHub Actions runs a step's `run` with `shell: bash` (`bash --noprofile --norc -e -o
// pipefail`), in a process group of its own, with standard input from /dev/null and standard output and error into one
// capture (a memfd) of its own, no other descriptor, BUSTER_PARALLEL_CPUS set to its CPUs, which a test that starts
// processes of its own runs at most that many of at once (test_process_cpus), and BUSTER_COMPILER set to this
// executable, which the list's commands run (src/buster/tools/ci/correctness.tests). Its report gives each command's
// heading
// with its outcome, its time and its CPU time (which shows the CPUs it kept busy), then its output, in the list's order,
// each as soon as it and every command before it have ended; with --github between `::group::` and `::endgroup::`, so
// that GitHub's log folds each one under its heading, and with an `::error::` annotation for each that failed. Last
// comes a summary line, and a line naming each command that failed. A command that exits with status 77 (Automake's
// skip code) is reported as skipped, counted apart, and doesn't fail the run; a test that leaves a check to another
// stage says so in its output and exits 77. The exit status is 0 when every command passed or was skipped, and 1
// otherwise. With --fail-fast (#2703), the first command that fails stops the run: nothing more starts, and the running
// commands' groups are killed, each reported as `failed (stopped: another command failed)` and counted apart, without an
// annotation of its own.
//
// --shard K/N runs the K-th of N shards of the list, for N machines that each run one (a CI job's matrix): the runner
// deals the commands to the shards, the costliest first, each to the shard whose commands cost the least so far
// (parallel_shards), and runs its shard's in the list's order. FILE's lines (--costs) are `SECONDS TITLE`, a command's
// time times the CPUs it held, as a runner's report gives them; a command without a line costs its CPUs times 10 s. A
// FILE that names its runner's CPUs (`#: runner-cpus N`, as src/buster/tools/ci/costs.c's tables do) deals each command
// to the shard that, run on N CPUs, would end the earliest with it (test_deal_scheduled, #2031), shard 1 later by its
// row's once-only steps where FILE gives them (`#: first-shard SECONDS`), and the shard runs its commands in another
// order, which the deal simulates: the widest first (the most CPUs held), then the costliest of the same width
// (test_deal_run_order, #2658), so that no command of one CPU holds the others idle in front of one of every CPU, and
// the report follows that order. The deal depends on the list
// and the costs alone, never on the machine, so that the N shards run every command once. Where FILE gives commands'
// peak memory (`#: peak MIB TITLE`, #2031), a command also waits for memory: the running commands' peaks and its own
// fit in 90% of the machine's (--memory MIB, or MemTotal), or it runs alone, and the summary names one past that
// budget; the deal simulates the same with FILE's runner's memory (`#: runner-memory MIB`).
//
// The report never holds up the run. A command's output is read into memory when it ends and its capture closed, so
// that only running commands hold one, however many have ended before the report reaches them; and the report goes out
// only as fast as its reader takes it, at most PIPE_BUF bytes at a time into a pipe or a terminal once poll says it has
// room, which takes that many without waiting, while the runner keeps starting commands, enforcing their timeouts and
// taking signals, all from one poll on a signalfd.
//
// When a command's shell ends, whatever it left running in its process group is killed, so that nothing it started
// outlives it or writes into its output after it is read. A command still running --timeout seconds after it started is
// killed with its group, and fails, though its shell may end before the runner reaps it. SIGINT, SIGTERM and SIGHUP stop
// the run: the runner sends the signal to every running command's group (a second one sends SIGKILL), starts nothing
// more, and reports what every command wrote; once every command has ended, one drops the rest of the report rather
// than wait for its reader. A report that can't be written (EPIPE: nothing reads it, whether or not SIGPIPE is ignored)
// stops the run, and its commands are killed.
//
// The commands aren't pinned: tests that run lanes need the CPUs the job may use (test-lanes' syncs on 3 lanes don't
// end within its watchdog's 60 s on one CPU), so a command's CPUs are what it says it keeps busy, not a mask. The
// runner is test tooling outside the compile path and has no vector path: a list is a few dozen commands, and the time
// goes into them.
//
// main.c includes this file after the base, for its arenas, and tests/tools/dev/parallel.c after it. Layout, in this
// order: the list (ParallelList, parallel_title_cpus, parallel_list_parse), the shards (ParallelCosts,
// parallel_costs_parse, parallel_shards, parallel_list_shard), the run (ParallelOptions, ParallelResult,
// ParallelSummary, ParallelEnvironment, parallel_start, the report's parts: parallel_render, parallel_render_summary
// and parallel_part, ParallelOutput and parallel_output_write, parallel_reap, parallel_stop, parallel_run), and the
// command (run_parallel_command).

#include <tests/deal.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <time.h>

// OS-dependent includes
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <linux/memfd.h>

extern char** environ;

// The command's arena: the list, the scripts copied from it, and the report's parts. Its pages are committed only as they
// are touched.
#define BUSTER_PARALLEL_ARENA_CAPACITY (16ull << 30)
// sched_getaffinity's mask of 1,024 CPUs, as glibc's cpu_set_t.
#define BUSTER_PARALLEL_CPUS 1024
// Reads of the list take this many bytes at a time, and so do writes of the report into a regular file.
#define BUSTER_PARALLEL_CHUNK_BYTES (64ull << 10)
#define BUSTER_PARALLEL_NANOSECONDS 1000000000ull
// The longest --timeout, in seconds: a day.
#define BUSTER_PARALLEL_MAX_TIMEOUT_SECONDS 86400ull
// A command's outcome, as its heading and the summary print it.
#define BUSTER_PARALLEL_OUTCOME_BYTES 512
// The exit status a command gives when it leaves its check to another stage: Automake's skip code.
#define BUSTER_PARALLEL_SKIP_STATUS 77

// ---------------------------------------------------------------------------------------------------------------------
// The list

typedef struct ParallelCommand ParallelCommand;
struct ParallelCommand
{
    // The heading's title, in the list's text, with its `[N CPUs]` if it has one.
    String8 title;
    // The script's lines, copied with a NUL after them for bash's -c.
    char* script;
    // The heading's line in the list, from 1.
    uint64_t line;
    // The CPUs it keeps busy: its title's N, or 1.
    uint64_t cpus;
    // Its peak memory in MiB, as the costs give it (`#: peak`, #2031), or 0 when they don't: what it holds of the
    // memory the commands running at once may hold.
    uint64_t peak;
};

typedef struct ParallelList ParallelList;
struct ParallelList
{
    ParallelCommand* commands;
    uint64_t count;
    // The first problem: what it is, or null for a valid list, and its line (from 1, or 0 for the whole list).
    const char* error;
    uint64_t error_line;
};

static bool parallel_is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

// Whether the line holds nothing but blanks.
static bool parallel_blank_line(String8 line)
{
    uint64_t i = 0;
    while (i < line.length && parallel_is_blank(line.pointer[i]))
    {
        i += 1;
    }
    return i == line.length;
}

// Whether the line's first character that isn't a blank is a comment's '#'.
static bool parallel_comment_line(String8 line)
{
    uint64_t i = 0;
    while (i < line.length && parallel_is_blank(line.pointer[i]))
    {
        i += 1;
    }
    return i < line.length && line.pointer[i] == '#';
}

static bool parallel_equal(String8 a, String8 b)
{
    return a.length == b.length && memcmp(a.pointer, b.pointer, a.length) == 0;
}

// A heading's title: the line after its "==", without the blanks around it.
static String8 parallel_title(String8 line)
{
    uint64_t start = 2;
    uint64_t end = line.length;
    while (start < end && parallel_is_blank(line.pointer[start]))
    {
        start += 1;
    }
    while (end > start && parallel_is_blank(line.pointer[end - 1]))
    {
        end -= 1;
    }
    return (String8){ .pointer = line.pointer + start, .length = end - start };
}

// The CPUs a title declares, into *cpus: N for a title that ends with `[N CPUs]`, N from 2 to the largest --jobs, or 1
// for a title that doesn't end with "CPUs]". False for any other title that ends so, whose *cpus is 1.
static bool parallel_title_cpus(String8 title, uint64_t* cpus)
{
    static const char word[] = "CPUs]";
    const uint64_t word_length = sizeof(word) - 1;
    bool valid = true;
    uint64_t count = 1;
    if (title.length >= word_length && memcmp(title.pointer + title.length - word_length, word, word_length) == 0)
    {
        // The count's digits, between the '[' and the blank before "CPUs]".
        const uint64_t end = title.length > word_length && title.pointer[title.length - word_length - 1] == ' ' ? title.length - word_length - 1 : 0;
        uint64_t start = end;
        while (start > 0 && title.pointer[start - 1] >= '0' && title.pointer[start - 1] <= '9')
        {
            start -= 1;
        }
        valid = start != end && start != 0 && title.pointer[start - 1] == '[';
        count = 0;
        for (uint64_t i = start; valid && i < end; i += 1)
        {
            const uint64_t digit = (uint64_t)(title.pointer[i] - '0');
            valid = count <= (UINT32_MAX - digit) / 10;
            count = count * 10 + digit;
        }
        valid = valid && count >= 2;
    }
    *cpus = valid ? count : 1;
    return valid;
}

// The script of the command whose heading ends at `start`: the list's text from there to `end`, copied with a NUL after
// it. A script of blank lines alone is an error, as is a full arena.
static void parallel_list_script(Arena* arena, ParallelList* list, String8 text, uint64_t start, uint64_t end, bool has_content)
{
    ParallelCommand* command = &list->commands[list->count - 1];
    char* script = has_content ? arena_push(arena, end - start + 1, 1) : 0;
    if (!has_content)
    {
        list->error = "a command without a script";
        list->error_line = command->line;
    }
    else if (script == 0)
    {
        list->error = "out of memory for the list";
        list->error_line = 0;
    }
    else
    {
        memcpy(script, text.pointer + start, end - start);
        script[end - start] = 0;
        command->script = script;
    }
}

// Reads a list's headings and scripts, which stay in `text`'s bytes and the arena. On an error, the list says which and
// where, and its commands are incomplete.
static ParallelList parallel_list_parse(Arena* arena, String8 text)
{
    ParallelList result = { 0 };
    uint64_t headings = 0;
    for (uint64_t i = 0; i + 1 < text.length; i += 1)
    {
        headings += (i == 0 || text.pointer[i - 1] == '\n') && text.pointer[i] == '=' && text.pointer[i + 1] == '=';
    }
    result.commands = headings != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, ParallelCommand, headings) : 0;
    if (headings != 0 && result.commands == 0)
    {
        result.error = "out of memory for the list";
    }
    uint64_t position = 0;
    uint64_t line_number = 0;
    // Where the current command's script starts, and whether it has a line that isn't blank.
    uint64_t script_start = 0;
    bool has_content = false;
    while (result.error == 0 && position < text.length)
    {
        const uint64_t line_start = position;
        while (position < text.length && text.pointer[position] != '\n')
        {
            position += 1;
        }
        const String8 line = { .pointer = text.pointer + line_start, .length = position - line_start };
        position += position < text.length;
        line_number += 1;
        const bool heading = line.length >= 2 && line.pointer[0] == '=' && line.pointer[1] == '=';
        if (memchr(line.pointer, 0, line.length) != 0)
        {
            result.error = "a NUL byte";
            result.error_line = line_number;
        }
        else if (heading)
        {
            if (result.count != 0)
            {
                parallel_list_script(arena, &result, text, script_start, line_start, has_content);
            }
            const String8 title = parallel_title(line);
            uint64_t cpus = 1;
            const bool counted = parallel_title_cpus(title, &cpus);
            bool repeated = false;
            for (uint64_t i = 0; i < result.count; i += 1)
            {
                repeated = repeated || parallel_equal(result.commands[i].title, title);
            }
            if (result.error == 0 && title.length == 0)
            {
                result.error = "a heading without a title";
                result.error_line = line_number;
            }
            else if (result.error == 0 && repeated)
            {
                result.error = "a title that an earlier command has";
                result.error_line = line_number;
            }
            else if (result.error == 0 && !counted)
            {
                result.error = "a title whose CPUs aren't [N CPUs] with N from 2";
                result.error_line = line_number;
            }
            else if (result.error == 0)
            {
                result.commands[result.count] = (ParallelCommand){ .title = title, .line = line_number, .cpus = cpus };
                result.count += 1;
                script_start = position;
                has_content = false;
            }
        }
        else if (result.count == 0 && !parallel_blank_line(line) && !parallel_comment_line(line))
        {
            result.error = "a line before the first heading";
            result.error_line = line_number;
        }
        else
        {
            has_content = has_content || !parallel_blank_line(line);
        }
    }
    if (result.error == 0 && result.count == 0)
    {
        result.error = "no commands";
        result.error_line = 0;
    }
    else if (result.error == 0)
    {
        parallel_list_script(arena, &result, text, script_start, text.length, has_content);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Shards

// What a command costs, in milliseconds of the CPUs it holds, when the costs have no line for it: its CPUs times this.
#define BUSTER_PARALLEL_DEFAULT_COST_MILLISECONDS 10000ull
// The most milliseconds a cost may give: a day of 1,024 CPUs, far past any command, so that sums of costs can't overflow.
#define BUSTER_PARALLEL_MAX_COST_MILLISECONDS (86400000ull * 1024)
// The most MiB a peak or a runner's memory may give, 4 PiB, so that sums of peaks can't overflow.
#define BUSTER_PARALLEL_MAX_MEBIBYTES (1ull << 32)
// The share of a machine's memory, in percent, that the commands running at once may hold by their peaks (#2031): the
// rest is the runner's own, the system's and the page cache's.
#define BUSTER_PARALLEL_MEMORY_PERCENT 90

typedef struct ParallelCosts ParallelCosts;
struct ParallelCosts
{
    // Each command's cost in milliseconds, by its place in the list.
    uint64_t* milliseconds;
    // The CPUs of the runner the costs were measured on, from a `#: runner-cpus N` line, or 0 without one: with them, the
    // deal simulates each shard's schedule on that many (test_deal_scheduled, #2031), the same on every machine.
    uint64_t runner_cpus;
    // The time of the steps that the row's shard 1 alone runs besides its commands, in milliseconds, from a
    // `#: first-shard SECONDS` line, or 0 without one: the scheduled deal starts shard 1 that much later (#2031).
    uint64_t first_milliseconds;
    bool first_given;
    // Each command's peak memory in MiB, by its place in the list, from `#: peak MIB TITLE` lines, 0 without one; and
    // the runner's memory, from a `#: runner-memory MIB` line, or 0 without one: with both, the scheduled deal holds the
    // commands running at once to their share of it (#2031).
    uint64_t* peaks;
    uint64_t runner_memory;
    // The first problem: what it is, or null, and its line (from 1).
    const char* error;
    uint64_t error_line;
};

// A cost line's seconds, digits with at most three after a '.', into milliseconds: the length it read, or 0 for none.
static uint64_t parallel_cost_seconds(String8 line, uint64_t* milliseconds)
{
    uint64_t i = 0;
    uint64_t value = 0;
    bool valid = true;
    while (valid && i < line.length && line.pointer[i] >= '0' && line.pointer[i] <= '9')
    {
        value = value * 10 + (uint64_t)(line.pointer[i] - '0');
        valid = value <= BUSTER_PARALLEL_MAX_COST_MILLISECONDS / 1000;
        i += 1;
    }
    const uint64_t whole = i;
    value *= 1000;
    uint64_t fraction = 0;
    if (valid && whole != 0 && i < line.length && line.pointer[i] == '.')
    {
        i += 1;
        uint64_t scale = 100;
        const uint64_t digits = i;
        while (i < line.length && line.pointer[i] >= '0' && line.pointer[i] <= '9' && i - digits < 3)
        {
            fraction += (uint64_t)(line.pointer[i] - '0') * scale;
            scale /= 10;
            i += 1;
        }
        valid = i != digits && !(i < line.length && line.pointer[i] >= '0' && line.pointer[i] <= '9');
    }
    *milliseconds = valid ? value + fraction : 0;
    return valid && whole != 0 ? i : 0;
}

// A whole number of MiB, at most BUSTER_PARALLEL_MAX_MEBIBYTES: the length it read, or 0 for none.
static uint64_t parallel_mebibytes_read(String8 line, uint64_t* mebibytes)
{
    uint64_t i = 0;
    uint64_t value = 0;
    bool valid = true;
    while (valid && i < line.length && line.pointer[i] >= '0' && line.pointer[i] <= '9')
    {
        value = value * 10 + (uint64_t)(line.pointer[i] - '0');
        valid = value <= BUSTER_PARALLEL_MAX_MEBIBYTES;
        i += 1;
    }
    *mebibytes = valid ? value : 0;
    return valid ? i : 0;
}

typedef struct ParallelTitleIndex ParallelTitleIndex;
struct ParallelTitleIndex
{
    uint32_t* buckets;
    uint64_t scan_budget;
};

// A title's hash: each 64-byte chunk read by a masked load, which reads nothing past the title, its four 16-byte lanes
// through one AES round each, chained from a state that starts with the length. Only its spread over the buckets
// matters.
static uint64_t parallel_title_hash(const uint8_t* bytes, uint64_t length)
{
    __m128i state = _mm_set_epi64x((long long)UINT64_C(0x9e3779b97f4a7c15), (long long)length);
    const uint64_t chunks = length == 0 ? 1 : (length + 63) / 64;
    for (uint64_t chunk = 0; chunk < chunks; chunk += 1)
    {
        const uint64_t remaining = length - chunk * 64;
        const __mmask64 mask = remaining >= 64 ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), (uint32_t)remaining);
        const __m512i bytes_chunk = _mm512_maskz_loadu_epi8(mask, bytes + chunk * 64);
        state = _mm_aesenc_si128(state, _mm512_castsi512_si128(bytes_chunk));
        state = _mm_aesenc_si128(state, _mm512_extracti32x4_epi32(bytes_chunk, 1));
        state = _mm_aesenc_si128(state, _mm512_extracti32x4_epi32(bytes_chunk, 2));
        state = _mm_aesenc_si128(state, _mm512_extracti32x4_epi32(bytes_chunk, 3));
    }
    return (uint64_t)_mm_cvtsi128_si64(_mm_aesenc_si128(state, _mm_setzero_si128()));
}

// Scaling the hash's full range gives one bucket per command.
static uint32_t parallel_title_bucket(String8 title, uint64_t count)
{
    const uint64_t hash = parallel_title_hash((const uint8_t*)title.pointer, title.length);
    return (uint32_t)(((__uint128_t)hash * count) >> 64);
}

static uint64_t parallel_find_title(Arena* arena, ParallelTitleIndex* index, const ParallelCommand* commands, uint64_t count, String8 title)
{
    if (index->scan_budget == 0)
    {
        // The optional index is attempted once. The ordinary scan still works when only the result arrays fit.
        index->scan_budget = UINT64_MAX;
        const ArenaFailure previous_failure = arena_failure;
        index->buckets = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, 2 * count);
        if (index->buckets != 0)
        {
            uint32_t* const heads = index->buckets;
            uint32_t* const next = heads + count;
            memset(heads, 0, count * sizeof(*heads));
            // Prepending in reverse list order keeps the first match for equal titles.
            for (uint64_t end = count; end != 0; end -= 1)
            {
                const uint32_t bucket = parallel_title_bucket(commands[end - 1].title, count);
                next[end - 1] = heads[bucket];
                heads[bucket] = (uint32_t)end;
            }
        }
        else
        {
            arena_failure = previous_failure;
        }
    }
    uint64_t found = count;
    if (index->buckets != 0)
    {
        const uint32_t* const next = index->buckets + count;
        uint32_t entry = index->buckets[parallel_title_bucket(title, count)];
        while (entry != 0 && !parallel_equal(commands[entry - 1].title, title))
        {
            entry = next[entry - 1];
        }
        found = entry != 0 ? entry - 1 : count;
    }
    else
    {
        uint64_t i = 0;
        while (i < count && !parallel_equal(commands[i].title, title))
        {
            i += 1;
        }
        found = i;
        if (index->scan_budget != UINT64_MAX)
        {
            const uint64_t visited = i + (i < count);
            index->scan_budget -= visited < index->scan_budget ? visited : index->scan_budget;
        }
    }
    return found;
}

// Reads `text`'s costs for the list's commands: each line not blank nor a comment is `SECONDS TITLE`, a command's cost in
// seconds of the CPUs it holds (its time, times its CPUs), then blanks, then its title as its heading has it. A title the
// list doesn't have is left out (a command since removed); a command without a line costs its CPUs times 10 s. One
// comment may be `#: runner-cpus N`, N from 1 to 1,024: the CPUs of the runner whose times the costs are (the tables
// that src/buster/tools/ci/costs.c generates say so), which the deal then simulates. Another may be `#: first-shard
// SECONDS`: the time of the steps that shard 1 alone runs besides its commands, which the simulated deal adds to shard
// 1's. Lines
// `#: peak MIB TITLE` give commands' peak memory, in MiB, and one `#: runner-memory MIB` the runner's (#2031).
static ParallelCosts parallel_costs_parse(Arena* arena, const ParallelList* list, String8 text)
{
    // The list stays as it is while the costs are stored.
    const uint64_t count = list->count;
    const ParallelCommand* const commands = list->commands;
    ParallelCosts result = { .milliseconds = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count + 1), .peaks = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count + 1) };
    bool* given = BUSTER_ARENA_PUSH_ARRAY(arena, bool, count + 1);
    const uint64_t scratch_mark = arena->length;
    // Pay to hash the list only after lookups have compared the equivalent of four full scans.
    ParallelTitleIndex titles = { .scan_budget = count >= 32 && count <= UINT32_MAX ? 4 * count : UINT64_MAX };
    if (result.milliseconds == 0 || result.peaks == 0 || given == 0)
    {
        result.error = "out of memory for the costs";
    }
    for (uint64_t i = 0; result.error == 0 && i < count; i += 1)
    {
        result.milliseconds[i] = commands[i].cpus * BUSTER_PARALLEL_DEFAULT_COST_MILLISECONDS;
        result.peaks[i] = 0;
        given[i] = false;
    }
    uint64_t position = 0;
    uint64_t line_number = 0;
    while (result.error == 0 && position < text.length)
    {
        const uint64_t line_start = position;
        while (position < text.length && text.pointer[position] != '\n')
        {
            position += 1;
        }
        String8 line = { .pointer = text.pointer + line_start, .length = position - line_start };
        position += position < text.length;
        line_number += 1;
        // The seconds, after the blanks before them.
        while (line.length != 0 && parallel_is_blank(line.pointer[0]))
        {
            line.pointer += 1;
            line.length -= 1;
        }
        uint64_t milliseconds = 0;
        const uint64_t length = parallel_cost_seconds(line, &milliseconds);
        static const char runner[] = "#: runner-cpus ";
        const uint64_t runner_length = sizeof(runner) - 1;
        static const char first[] = "#: first-shard ";
        const uint64_t first_length = sizeof(first) - 1;
        static const char memory[] = "#: runner-memory ";
        const uint64_t memory_length = sizeof(memory) - 1;
        static const char peak[] = "#: peak ";
        const uint64_t peak_length = sizeof(peak) - 1;
        if (memchr(line.pointer, 0, line.length) != 0)
        {
            result.error = "a NUL byte";
            result.error_line = line_number;
        }
        else if (line.length >= runner_length && memcmp(line.pointer, runner, runner_length) == 0)
        {
            // The count's digits, then nothing but blanks.
            uint64_t i = runner_length;
            uint64_t cpus = 0;
            while (i < line.length && line.pointer[i] >= '0' && line.pointer[i] <= '9' && cpus <= BUSTER_PARALLEL_CPUS)
            {
                cpus = cpus * 10 + (uint64_t)(line.pointer[i] - '0');
                i += 1;
            }
            const bool counted = i != runner_length && cpus >= 1 && cpus <= BUSTER_PARALLEL_CPUS && parallel_blank_line((String8){ .pointer = line.pointer + i, .length = line.length - i });
            if (!counted || result.runner_cpus != 0)
            {
                result.error = counted ? "a runner's CPUs that an earlier line gives" : "a runner's CPUs that aren't a count from 1 to 1024";
                result.error_line = line_number;
            }
            result.runner_cpus = counted ? cpus : result.runner_cpus;
        }
        else if (line.length >= first_length && memcmp(line.pointer, first, first_length) == 0)
        {
            // The seconds, then nothing but blanks.
            const String8 rest = { .pointer = line.pointer + first_length, .length = line.length - first_length };
            uint64_t seconds = 0;
            const uint64_t read = parallel_cost_seconds(rest, &seconds);
            const bool timed = read != 0 && parallel_blank_line((String8){ .pointer = rest.pointer + read, .length = rest.length - read });
            if (!timed || result.first_given)
            {
                result.error = timed ? "a first shard's time that an earlier line gives" : "a first shard's time that isn't SECONDS";
                result.error_line = line_number;
            }
            result.first_milliseconds = timed ? seconds : result.first_milliseconds;
            result.first_given = true;
        }
        else if (line.length >= memory_length && memcmp(line.pointer, memory, memory_length) == 0)
        {
            // The MiB, then nothing but blanks.
            const String8 rest = { .pointer = line.pointer + memory_length, .length = line.length - memory_length };
            uint64_t mebibytes = 0;
            const uint64_t read = parallel_mebibytes_read(rest, &mebibytes);
            const bool sized = read != 0 && mebibytes != 0 && parallel_blank_line((String8){ .pointer = rest.pointer + read, .length = rest.length - read });
            if (!sized || result.runner_memory != 0)
            {
                result.error = sized ? "a runner's memory that an earlier line gives" : "a runner's memory that isn't MIB";
                result.error_line = line_number;
            }
            result.runner_memory = sized ? mebibytes : result.runner_memory;
        }
        else if (line.length >= peak_length && memcmp(line.pointer, peak, peak_length) == 0)
        {
            // The MiB, blanks, then a title the list may have (one it doesn't is a command since removed).
            const String8 rest = { .pointer = line.pointer + peak_length, .length = line.length - peak_length };
            uint64_t mebibytes = 0;
            const uint64_t read = parallel_mebibytes_read(rest, &mebibytes);
            uint64_t start = read;
            uint64_t end = rest.length;
            while (start < end && parallel_is_blank(rest.pointer[start]))
            {
                start += 1;
            }
            while (end > start && parallel_is_blank(rest.pointer[end - 1]))
            {
                end -= 1;
            }
            const String8 title = { .pointer = rest.pointer + start, .length = end - start };
            const uint64_t found = parallel_find_title(arena, &titles, commands, count, title);
            if (read == 0 || start == read || title.length == 0)
            {
                result.error = "a peak that isn't MIB TITLE";
                result.error_line = line_number;
            }
            else if (found != count && result.peaks[found] != 0)
            {
                result.error = "a title that an earlier peak has";
                result.error_line = line_number;
            }
            else if (found != count)
            {
                result.peaks[found] = mebibytes;
            }
        }
        else if (!parallel_blank_line(line) && !parallel_comment_line(line))
        {
            // The title: what follows the blanks after the seconds, without the blanks after it.
            uint64_t start = length;
            uint64_t end = line.length;
            while (start < end && parallel_is_blank(line.pointer[start]))
            {
                start += 1;
            }
            while (end > start && parallel_is_blank(line.pointer[end - 1]))
            {
                end -= 1;
            }
            const String8 title = { .pointer = line.pointer + start, .length = end - start };
            const uint64_t found = parallel_find_title(arena, &titles, commands, count, title);
            if (length == 0 || start == length || title.length == 0)
            {
                result.error = "a cost that isn't SECONDS TITLE";
                result.error_line = line_number;
            }
            else if (found != count && given[found])
            {
                result.error = "a title that an earlier cost has";
                result.error_line = line_number;
            }
            else if (found != count)
            {
                result.milliseconds[found] = milliseconds;
                given[found] = true;
            }
        }
    }
    arena_pop_to(arena, scratch_mark);
    return result;
}

// Deals the list's commands to `shards` shards by their costs (test_deal: the costliest first, each to the shard whose
// commands cost the least so far): a command's shard, from 0, goes in assigned[i]. Costs that name their runner's CPUs
// deal as test_deal_scheduled does instead: the costliest first, each to the shard that, run on that many CPUs as
// parallel_run runs it, would end the earliest with it (#2031), shard 1 ending the costs' first-shard time later than
// its commands alone: the time of its row's once-only steps. Where the costs give the runner's memory too, the simulated
// shards hold the commands running at once to their share of it by their peaks, as parallel_run does. run[k] is the
// k-th command a shard starts (of those the deal gives it): with costs that name their runner's CPUs, the widest first,
// then the costliest (test_deal_run_order, #2658), which the deal's simulation follows; else the list's order. The deal
// needs room for no more shards than commands, however many --shard asks for.
static bool parallel_shards(Arena* arena, const ParallelList* list, const ParallelCosts* costs, uint64_t shards, uint64_t* assigned, uint64_t* run)
{
    const uint64_t count = list->count;
    const uint64_t runner_cpus = costs->runner_cpus;
    uint64_t* order = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count + 1);
    uint64_t* loads = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (shards < count ? shards : count) + 1);
    uint64_t* held = runner_cpus != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count + 1) : 0;
    uint64_t* ends = runner_cpus != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, runner_cpus + 1) : 0;
    uint64_t* holds = runner_cpus != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, runner_cpus + 1) : 0;
    uint64_t* memories = runner_cpus != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, runner_cpus + 1) : 0;
    const bool valid = order != 0 && loads != 0 && (runner_cpus == 0 || (held != 0 && ends != 0 && holds != 0 && memories != 0));
    if (valid && runner_cpus != 0)
    {
        // A command of more CPUs than the runner's runs alone, holding them all.
        for (uint64_t i = 0; i < count; i += 1)
        {
            held[i] = list->commands[i].cpus < runner_cpus ? list->commands[i].cpus : runner_cpus;
        }
        const uint64_t budget = costs->runner_memory * BUSTER_PARALLEL_MEMORY_PERCENT / 100;
        test_deal_scheduled(costs->milliseconds, held, costs->peaks, count, shards, runner_cpus, budget, costs->first_milliseconds, order, run, loads, assigned, ends, holds, memories);
    }
    else if (valid)
    {
        test_deal(costs->milliseconds, count, shards, order, loads, assigned);
        for (uint64_t i = 0; i < count; i += 1)
        {
            run[i] = i;
        }
    }
    return valid;
}

// The list's commands that the deal gives shard `shard` (from 0), in the order the shard starts them (parallel_shards'
// run order: the list's, or with costs that name their runner's CPUs, the widest first, then the costliest), as a list
// of their own, each with its peak from the costs.
static ParallelList parallel_list_shard(Arena* arena, const ParallelList* list, const ParallelCosts* costs, uint64_t shard, uint64_t shards)
{
    // The list stays as it is while the shard's commands are copied.
    const uint64_t count = list->count;
    const ParallelCommand* const commands = list->commands;
    ParallelList result = { .commands = BUSTER_ARENA_PUSH_ARRAY(arena, ParallelCommand, count + 1) };
    uint64_t* assigned = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count + 1);
    uint64_t* run = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count + 1);
    if (result.commands == 0 || assigned == 0 || run == 0 || !parallel_shards(arena, list, costs, shards, assigned, run))
    {
        result.error = "out of memory for the shard";
    }
    ParallelCommand* const kept = result.commands;
    uint64_t kept_count = 0;
    for (uint64_t k = 0; result.error == 0 && k < count; k += 1)
    {
        const uint64_t i = run[k];
        if (assigned[i] == shard)
        {
            kept[kept_count] = commands[i];
            kept[kept_count].peak = costs->peaks[i];
            kept_count += 1;
        }
    }
    result.count = kept_count;
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The run

typedef struct ParallelOptions ParallelOptions;
struct ParallelOptions
{
    // The CPUs the commands running at once may keep busy: at least 1.
    uint64_t jobs;
    // A command still running this many nanoseconds after it started is killed, or never when 0.
    uint64_t timeout;
    // GitHub Actions' workflow commands: a group around each command's output, and an annotation for each failure.
    bool github;
    // The shell that runs each script, found on PATH as GitHub Actions finds bash.
    const char* shell;
    // Where the report goes.
    int output;
    // With --shard K/N, K (from 1) and N, and the commands of the whole list, which the opening line names; N is 0
    // without it.
    uint64_t shard;
    uint64_t shards;
    uint64_t listed;
    // The memory, in MiB, that the commands running at once may hold by their peaks (#2031): 90% of the machine's. 0 is
    // no limit.
    uint64_t memory;
    // --fail-fast (#2703): the first command that fails stops the run. Nothing more starts, and the running commands'
    // groups are killed.
    bool fail_fast;
};

typedef enum ParallelState
{
    PARALLEL_STATE_WAITING,
    PARALLEL_STATE_RUNNING,
    PARALLEL_STATE_ENDED,
} ParallelState;

typedef struct ParallelResult ParallelResult;
struct ParallelResult
{
    // When the command started and ended, in nanoseconds from the run's start: before its shell started, and after it
    // was reaped.
    uint64_t start;
    uint64_t end;
    // Its shell, the leader of its process group.
    pid_t pid;
    // The CPUs it holds while it runs, and its BUSTER_PARALLEL_CPUS: its command's, or all of --jobs when those are
    // fewer.
    uint64_t cpus;
    // The capture of its output and errors while it runs, or -1.
    int capture;
    // waitpid's status, once it has ended.
    int status;
    // The CPU time of its shell and of the processes under it that were waited for, in nanoseconds: wait4's user and
    // system times, once it has ended.
    uint64_t cpu;
    // The peak resident memory, in KiB, of the largest of its shell and the processes under it that were waited for:
    // wait4's ru_maxrss, once it has ended (#2031). It is one process's peak, not the sum of those that ran at once, and
    // a process the runner killed after the shell ended isn't counted. It is at least the runner's own peak: the shell
    // starts in the runner's memory (posix_spawn), whose peak its exec records.
    uint64_t memory;
    // Why it couldn't start (an errno), or 0.
    int start_error;
    ParallelState state;
    // The runner killed it at its timeout, or sent its group the signal that stopped the run.
    bool timed_out;
    bool interrupted;
    // --fail-fast killed it, after another command failed, and its shell died of that (#2703): it didn't fail itself.
    bool stopped;
    // It ended with exit status 0, before its timeout, or with the skip status, which leaves its check to another
    // stage.
    bool passed;
    bool skipped;
    // Its part of the report, its heading with its outcome and time and then its output, once it has ended (or the run
    // stopped before it started): null until then.
    String8 report;
};

typedef struct ParallelSummary ParallelSummary;
struct ParallelSummary
{
    uint64_t passed;
    uint64_t failed;
    uint64_t skipped;
    uint64_t not_started;
    // The commands --fail-fast killed after another failed (#2703), which `failed` doesn't count.
    uint64_t stopped;
    // --fail-fast stopped the run at its first failure.
    bool failed_fast;
    // The most commands that ran at once.
    uint64_t peak;
    // The run's time, and its commands' CPU time, in nanoseconds.
    uint64_t elapsed;
    uint64_t cpu;
    // The signal that stopped the run, or 0.
    int signal;
    // A write of the report failed (EPIPE, when nothing reads it), or a signal dropped the rest of it, or the arena
    // couldn't hold a part of it.
    bool report_lost;
    bool memory_full;
    // Every command passed, no signal stopped the run, and the report went out whole.
    bool succeeded;
};

// A command that ended and failed of its own: neither passed nor skipped, nor stopped by --fail-fast.
static bool parallel_failed(const ParallelResult* result)
{
    return result->state == PARALLEL_STATE_ENDED && !result->passed && !result->skipped && !result->stopped;
}

static uint64_t parallel_clock(void)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * BUSTER_PARALLEL_NANOSECONDS + (uint64_t)time.tv_nsec;
}

static double parallel_seconds(uint64_t nanoseconds)
{
    return (double)nanoseconds / (double)BUSTER_PARALLEL_NANOSECONDS;
}

static uint64_t parallel_timeval_nanoseconds(struct timeval time)
{
    return (uint64_t)time.tv_sec * BUSTER_PARALLEL_NANOSECONDS + (uint64_t)time.tv_usec * 1000;
}

// KiB as whole MiB, rounded up: a process that touched any memory reports at least 1.
static uint64_t parallel_mebibytes(uint64_t kibibytes)
{
    return kibibytes / 1024 + (kibibytes % 1024 != 0);
}

// Appends bytes at the arena's end, where the part of the report being built grows. False when the arena is full.
static bool parallel_append(Arena* arena, const char* bytes, uint64_t length)
{
    char* destination = arena_push(arena, length, 1);
    if (destination != 0)
    {
        memcpy(destination, bytes, length);
    }
    return destination != 0;
}

// Text inside a workflow command, which GitHub reads with '%', CR and LF escaped, and in a property also ':' and ','.
static bool parallel_append_escaped(Arena* arena, String8 text, bool property)
{
    bool appended = true;
    uint64_t start = 0;
    for (uint64_t i = 0; i < text.length; i += 1)
    {
        const char c = text.pointer[i];
        const char* escape = c == '%' ? "%25" : c == '\r' ? "%0D" : c == '\n' ? "%0A" : property && c == ':' ? "%3A" : property && c == ',' ? "%2C" : 0;
        if (escape != 0)
        {
            appended = appended && parallel_append(arena, text.pointer + start, i - start) && parallel_append(arena, escape, 3);
            start = i + 1;
        }
    }
    return appended && parallel_append(arena, text.pointer + start, text.length - start);
}

// What a part of the report says when the arena can't hold it, which fails the run.
static const char parallel_lost_part[] = "parallel: out of memory for this part of the report\n";

// What became of a command: "passed", "failed (exit status 1)" and the others, with its time when it ran.
static void parallel_outcome(const ParallelResult* result, const ParallelOptions* options, char* text, uint64_t size)
{
    char reason[BUSTER_PARALLEL_OUTCOME_BYTES];
    if (result->state == PARALLEL_STATE_WAITING)
    {
        snprintf(reason, sizeof(reason), "not started");
    }
    else if (result->start_error != 0)
    {
        snprintf(reason, sizeof(reason), "failed (can't start %s: %s)", options->shell, strerror(result->start_error));
    }
    else if (result->skipped)
    {
        snprintf(reason, sizeof(reason), "skipped");
    }
    else if (result->passed)
    {
        snprintf(reason, sizeof(reason), "passed");
    }
    else if (result->timed_out)
    {
        snprintf(reason, sizeof(reason), "failed (timed out)");
    }
    else if (result->stopped)
    {
        snprintf(reason, sizeof(reason), "failed (stopped: another command failed)");
    }
    else if (WIFSIGNALED(result->status))
    {
        snprintf(reason, sizeof(reason), "failed (killed by signal %d: %s)", WTERMSIG(result->status), strsignal(WTERMSIG(result->status)));
    }
    else
    {
        snprintf(reason, sizeof(reason), "failed (exit status %d)", WEXITSTATUS(result->status));
    }
    if (result->state == PARALLEL_STATE_WAITING)
    {
        snprintf(text, size, "%s", reason);
    }
    else if (result->start_error != 0)
    {
        snprintf(text, size, "%s in %.1f s", reason, parallel_seconds(result->end - result->start));
    }
    else
    {
        snprintf(text, size, "%s in %.1f s, %.1f s of CPU, %llu MiB peak", reason, parallel_seconds(result->end - result->start), parallel_seconds(result->cpu),
                 (unsigned long long)parallel_mebibytes(result->memory));
    }
}

// The commands' environment: this process's but for BUSTER_PARALLEL_CPUS, which each command gets of its own, its CPUs,
// in the slot after the others (`cpus`, which parallel_start writes), and BUSTER_COMPILER, which is this executable
// (/proc/self/exe): a list's commands run the compiler whose runner runs them, whichever configuration's build it is
// (src/buster/tools/ci/correctness.tests; CTest runs a configuration's own, build.sh's docs/commands/build.md). Where
// /proc doesn't say, the environment's BUSTER_COMPILER stays. Null variables when the arena can't hold them, and then
// no command starts.
typedef struct ParallelEnvironment ParallelEnvironment;
struct ParallelEnvironment
{
    char** variables;
    uint64_t slot;
    char cpus[48];
};

static void parallel_environment(Arena* arena, ParallelEnvironment* environment)
{
    static const char name[] = "BUSTER_PARALLEL_CPUS=";
    static const char compiler_name[] = "BUSTER_COMPILER=";
    char executable[PATH_MAX];
    const ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable));
    char* compiler = length > 0 && (uint64_t)length < sizeof(executable)
                         ? BUSTER_ARENA_PUSH_ARRAY(arena, char, sizeof(compiler_name) + (uint64_t)length)
                         : 0;
    if (compiler != 0)
    {
        memcpy(compiler, compiler_name, sizeof(compiler_name) - 1);
        memcpy(compiler + sizeof(compiler_name) - 1, executable, (uint64_t)length);
        compiler[sizeof(compiler_name) - 1 + (uint64_t)length] = 0;
    }
    uint64_t count = 0;
    while (environ != 0 && environ[count] != 0)
    {
        count += 1;
    }
    environment->variables = BUSTER_ARENA_PUSH_ARRAY(arena, char*, count + 3);
    environment->slot = 0;
    for (uint64_t i = 0; environment->variables != 0 && i < count; i += 1)
    {
        const bool cpus = strncmp(environ[i], name, sizeof(name) - 1) == 0;
        const bool replaced = compiler != 0 && strncmp(environ[i], compiler_name, sizeof(compiler_name) - 1) == 0;
        if (!cpus && !replaced)
        {
            environment->variables[environment->slot] = environ[i];
            environment->slot += 1;
        }
    }
    if (environment->variables != 0 && compiler != 0)
    {
        environment->variables[environment->slot] = compiler;
        environment->slot += 1;
    }
    if (environment->variables != 0)
    {
        environment->variables[environment->slot] = environment->cpus;
        environment->variables[environment->slot + 1] = 0;
    }
}

// Starts a command at `now`, holding result->cpus: its capture, then its shell in a process group of its own, with the
// signal mask the runner's caller had and BUSTER_PARALLEL_CPUS set to its CPUs. A command that can't start has ended,
// and start_error says why.
static void parallel_start(const ParallelCommand* command, const ParallelOptions* options, const sigset_t* mask, ParallelEnvironment* environment, ParallelResult* result,
                           uint64_t now)
{
    result->start = now;
    result->end = now;
    // A capture below 3 would be one of the descriptors the child's shell gets, and its dup2 would keep FD_CLOEXEC.
    int capture = environment->variables != 0 ? (int)syscall(SYS_memfd_create, "parallel", MFD_CLOEXEC) : -1;
    if (capture >= 0 && capture < 3)
    {
        const int low = capture;
        capture = fcntl(low, F_DUPFD_CLOEXEC, 3);
        close(low);
    }
    int error = environment->variables == 0 ? ENOMEM : capture < 0 ? errno : 0;
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    const bool actions_ready = error == 0 && posix_spawn_file_actions_init(&actions) == 0;
    const bool attributes_ready = actions_ready && posix_spawnattr_init(&attributes) == 0;
    if (error == 0 && !attributes_ready)
    {
        error = ENOMEM;
    }
    if (error == 0)
    {
        error = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    }
    if (error == 0)
    {
        error = posix_spawn_file_actions_adddup2(&actions, capture, STDOUT_FILENO);
    }
    if (error == 0)
    {
        error = posix_spawn_file_actions_adddup2(&actions, capture, STDERR_FILENO);
    }
    if (error == 0)
    {
        error = posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1);
    }
    if (error == 0)
    {
        error = posix_spawnattr_setpgroup(&attributes, 0);
    }
    if (error == 0)
    {
        error = posix_spawnattr_setsigmask(&attributes, mask);
    }
    if (error == 0)
    {
        error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK);
    }
    pid_t pid = -1;
    if (error == 0)
    {
        char* arguments[] = {
            (char*)options->shell,
            "--noprofile",
            "--norc",
            "-e",
            "-o",
            "pipefail",
            "-c",
            command->script,
            0,
        };
        snprintf(environment->cpus, sizeof(environment->cpus), "BUSTER_PARALLEL_CPUS=%llu", (unsigned long long)result->cpus);
        error = posix_spawnp(&pid, options->shell, &actions, &attributes, arguments, environment->variables);
    }
    if (attributes_ready)
    {
        posix_spawnattr_destroy(&attributes);
    }
    if (actions_ready)
    {
        posix_spawn_file_actions_destroy(&actions);
    }
    if (error == 0)
    {
        result->state = PARALLEL_STATE_RUNNING;
        result->pid = pid;
        result->capture = capture;
    }
    else
    {
        if (capture >= 0)
        {
            close(capture);
        }
        result->state = PARALLEL_STATE_ENDED;
        result->start_error = error;
    }
}

// Builds a command's part of the report at the arena's end: its heading, with its outcome and time, then what it wrote,
// read from its capture, which is then closed, so that only running commands hold one. Returns whether the arena held
// it; a part it can't hold is parallel_lost_part.
static bool parallel_render(Arena* arena, const ParallelCommand* command, const ParallelOptions* options, ParallelResult* result, const struct rusage* usage)
{
    char outcome[BUSTER_PARALLEL_OUTCOME_BYTES];
    parallel_outcome(result, options, outcome, sizeof(outcome));
    const String8 outcome_text = { .pointer = outcome, .length = strlen(outcome) };
    const uint64_t mark = arena->length;
    bool built = options->github ? parallel_append(arena, "::group::", 9) && parallel_append_escaped(arena, command->title, false) && parallel_append(arena, ": ", 2) &&
                                       parallel_append_escaped(arena, outcome_text, false)
                                 : parallel_append(arena, "== ", 3) && parallel_append(arena, command->title.pointer, command->title.length) && parallel_append(arena, ": ", 2) &&
                                       parallel_append(arena, outcome_text.pointer, outcome_text.length);
    built = built && parallel_append(arena, "\n", 1);
    // Keep the heading that costs collect reads. The runner can give these times even when a command times out
    // before it prints its own counters.
    if (usage != 0)
    {
        char split[96];
        const int length = snprintf(split, sizeof(split), "CPU time %.1f s user, %.1f s system\n",
                                    parallel_seconds(parallel_timeval_nanoseconds(usage->ru_utime)), parallel_seconds(parallel_timeval_nanoseconds(usage->ru_stime)));
        built = built && length > 0 && (size_t)length < sizeof(split) && parallel_append(arena, split, (uint64_t)length);
    }
    struct stat stats;
    const uint64_t size = built && result->capture >= 0 && fstat(result->capture, &stats) == 0 && stats.st_size > 0 ? (uint64_t)stats.st_size : 0;
    char* bytes = size != 0 ? arena_push(arena, size, 1) : 0;
    built = built && (size == 0 || bytes != 0);
    uint64_t read_bytes = 0;
    bool reading = bytes != 0;
    while (reading && read_bytes < size)
    {
        const ssize_t count = pread(result->capture, bytes + read_bytes, size - read_bytes, (off_t)read_bytes);
        if (count > 0)
        {
            read_bytes += (uint64_t)count;
        }
        else
        {
            reading = count < 0 && errno == EINTR;
        }
    }
    if (bytes != 0)
    {
        arena_pop_to(arena, (uint64_t)(bytes - (char*)arena->base) + read_bytes);
    }
    // The next heading, or the group's end, starts a line of its own.
    built = built && (read_bytes == 0 || bytes[read_bytes - 1] == '\n' || parallel_append(arena, "\n", 1));
    built = built && (!options->github || parallel_append(arena, "::endgroup::\n", 13));
    if (result->capture >= 0)
    {
        close(result->capture);
        result->capture = -1;
    }
    if (!built)
    {
        arena_pop_to(arena, mark);
    }
    result->report = built ? (String8){ .pointer = (char*)arena->base + mark, .length = arena->length - mark }
                           : (String8){ .pointer = (char*)parallel_lost_part, .length = sizeof(parallel_lost_part) - 1 };
    return built;
}

// Whether a command that ran kept clearly more CPUs busy than it holds (#2031): its CPU time over its time past 1.5 times
// its CPUs, and past them by a second of CPU or more. Its processes then took CPUs the runner gave other commands, and
// its heading needs a larger `[N CPUs]`, or the test fewer processes at once (test_process_cpus).
static bool parallel_overcommitted(const ParallelResult* result)
{
    const uint64_t wall = result->end > result->start ? result->end - result->start : 0;
    const uint64_t held = result->cpus * wall;
    return result->state == PARALLEL_STATE_ENDED && result->start_error == 0 && wall != 0 && result->cpu * 2 > held * 3 && result->cpu - held >= BUSTER_PARALLEL_NANOSECONDS;
}

// The report's last part, built at the arena's end once every command has ended or won't start: the summary line, then a
// line (or with --github an annotation) for each command that failed, then a line (or a warning) for each that kept more
// CPUs busy than it holds, and for each whose peak the memory budget can't hold (#2031), which ran alone. Sets *full
// when the arena can't hold it.
static String8 parallel_render_summary(Arena* arena, const ParallelList* list, const ParallelOptions* options, const ParallelResult* results, const ParallelSummary* summary,
                                       uint64_t jobs, int signal_error, bool* full)
{
    const uint64_t mark = arena->length;
    char line[BUSTER_PARALLEL_OUTCOME_BYTES];
    int length = snprintf(line, sizeof(line), "parallel: %llu commands in %.1f s, %.1f s of CPU, at most %llu CPUs at once: %llu passed, %llu failed, %llu skipped, %llu not started",
                          (unsigned long long)list->count, parallel_seconds(summary->elapsed), parallel_seconds(summary->cpu), (unsigned long long)jobs,
                          (unsigned long long)summary->passed, (unsigned long long)summary->failed, (unsigned long long)summary->skipped, (unsigned long long)summary->not_started);
    bool built = length > 0 && parallel_append(arena, line, (uint64_t)length);
    if (summary->failed_fast)
    {
        length = snprintf(line, sizeof(line), ", stopped at the first failure (%llu running commands stopped)", (unsigned long long)summary->stopped);
        built = built && length > 0 && parallel_append(arena, line, (uint64_t)length);
    }
    if (summary->signal != 0)
    {
        length = snprintf(line, sizeof(line), ", stopped by signal %d: %s", summary->signal, strsignal(summary->signal));
        built = built && length > 0 && parallel_append(arena, line, (uint64_t)length);
    }
    if (signal_error != 0)
    {
        length = snprintf(line, sizeof(line), ", can't wait for the commands' signals: %s", strerror(signal_error));
        built = built && length > 0 && parallel_append(arena, line, (uint64_t)length);
    }
    built = built && parallel_append(arena, "\n", 1);
    for (uint64_t i = 0; i < list->count; i += 1)
    {
        if (parallel_failed(&results[i]))
        {
            char outcome[BUSTER_PARALLEL_OUTCOME_BYTES];
            parallel_outcome(&results[i], options, outcome, sizeof(outcome));
            const String8 outcome_text = { .pointer = outcome, .length = strlen(outcome) };
            const String8 title = list->commands[i].title;
            built = built && (options->github ? parallel_append(arena, "::error title=", 14) && parallel_append_escaped(arena, title, true) && parallel_append(arena, "::", 2) &&
                                                    parallel_append_escaped(arena, outcome_text, false)
                                              : parallel_append(arena, "parallel: ", 10) && parallel_append(arena, title.pointer, title.length) && parallel_append(arena, " ", 1) &&
                                                    parallel_append(arena, outcome_text.pointer, outcome_text.length));
            built = built && parallel_append(arena, "\n", 1);
        }
    }
    for (uint64_t i = 0; i < list->count; i += 1)
    {
        if (parallel_overcommitted(&results[i]))
        {
            char busy[BUSTER_PARALLEL_OUTCOME_BYTES];
            const int busy_length = snprintf(busy, sizeof(busy), "kept %.1f CPUs busy, more than the %llu it holds", (double)results[i].cpu / (double)(results[i].end - results[i].start),
                                             (unsigned long long)results[i].cpus);
            const String8 busy_text = { .pointer = busy, .length = busy_length > 0 ? (uint64_t)busy_length : 0 };
            const String8 title = list->commands[i].title;
            built = built && busy_length > 0 &&
                    (options->github ? parallel_append(arena, "::warning title=", 16) && parallel_append_escaped(arena, title, true) && parallel_append(arena, "::", 2) &&
                                           parallel_append_escaped(arena, busy_text, false)
                                     : parallel_append(arena, "parallel: ", 10) && parallel_append(arena, title.pointer, title.length) && parallel_append(arena, " ", 1) &&
                                           parallel_append(arena, busy_text.pointer, busy_text.length));
            built = built && parallel_append(arena, "\n", 1);
        }
    }
    for (uint64_t i = 0; i < list->count; i += 1)
    {
        if (options->memory != 0 && list->commands[i].peak > options->memory && results[i].state == PARALLEL_STATE_ENDED && results[i].start_error == 0)
        {
            char needs[BUSTER_PARALLEL_OUTCOME_BYTES];
            const int needs_length = snprintf(needs, sizeof(needs), "needs %llu MiB at its peak, past the %llu MiB the commands at once may hold, so it ran alone",
                                              (unsigned long long)list->commands[i].peak, (unsigned long long)options->memory);
            const String8 needs_text = { .pointer = needs, .length = needs_length > 0 ? (uint64_t)needs_length : 0 };
            const String8 title = list->commands[i].title;
            built = built && needs_length > 0 &&
                    (options->github ? parallel_append(arena, "::warning title=", 16) && parallel_append_escaped(arena, title, true) && parallel_append(arena, "::", 2) &&
                                           parallel_append_escaped(arena, needs_text, false)
                                     : parallel_append(arena, "parallel: ", 10) && parallel_append(arena, title.pointer, title.length) && parallel_append(arena, " ", 1) &&
                                           parallel_append(arena, needs_text.pointer, needs_text.length));
            built = built && parallel_append(arena, "\n", 1);
        }
    }
    if (!built)
    {
        arena_pop_to(arena, mark);
        *full = true;
    }
    return built ? (String8){ .pointer = (char*)arena->base + mark, .length = arena->length - mark }
                 : (String8){ .pointer = (char*)parallel_lost_part, .length = sizeof(parallel_lost_part) - 1 };
}

// The report's part at `index`: the opening line, then each command's, then the summary; null while it isn't built yet,
// which holds back every part after it.
static String8 parallel_part(const ParallelList* list, const ParallelResult* results, String8 opening, String8 closing, uint64_t index)
{
    String8 part = { 0 };
    if (index == 0)
    {
        part = opening;
    }
    else if (index <= list->count)
    {
        part = results[index - 1].report;
    }
    else if (index == list->count + 1)
    {
        part = closing;
    }
    return part;
}

typedef struct ParallelOutput ParallelOutput;
struct ParallelOutput
{
    int fd;
    // Anything but a regular file (a pipe, a terminal, a socket), whose writes may wait for its reader: each write into
    // it is at most PIPE_BUF bytes, once poll says it has room, which takes that many without waiting. A regular file
    // takes BUSTER_PARALLEL_CHUNK_BYTES at a time without waiting for anyone.
    bool pollable;
    // A write failed (EPIPE, when nothing reads it), or a signal dropped the rest of the report.
    bool lost;
};

// Writes what the reader takes now of `part`, from *offset, and moves *offset past it. A failed write loses the rest
// of the report.
static void parallel_output_write(ParallelOutput* output, String8 part, uint64_t* offset)
{
    const uint64_t limit = output->pollable ? PIPE_BUF : BUSTER_PARALLEL_CHUNK_BYTES;
    const uint64_t left = part.length - *offset;
    const ssize_t count = left != 0 ? write(output->fd, part.pointer + *offset, left < limit ? left : limit) : 0;
    if (count > 0)
    {
        *offset += (uint64_t)count;
    }
    else if (left != 0 && (count == 0 || (errno != EINTR && errno != EAGAIN)))
    {
        output->lost = true;
    }
}

// Reaps every running command whose shell has ended, at `now`, after killing whatever it left in its process group (its
// shell, a zombie until it is reaped, still holds the group's id), and builds its part of the report. Returns how many it
// reaped, whose CPUs it takes from *used and whose peaks from *memory_used; sets *full when the arena can't hold a part.
static uint64_t parallel_reap(Arena* arena, const ParallelList* list, const ParallelOptions* options, ParallelResult* results, uint64_t count, uint64_t now, uint64_t* used,
                              uint64_t* memory_used, bool* full)
{
    uint64_t reaped = 0;
    for (uint64_t i = 0; i < count; i += 1)
    {
        ParallelResult* result = &results[i];
        siginfo_t info;
        memset(&info, 0, sizeof(info));
        const bool ended = result->state == PARALLEL_STATE_RUNNING && waitid(P_PID, (id_t)result->pid, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid == result->pid;
        if (ended)
        {
            kill(-result->pid, SIGKILL);
            int status = 0;
            struct rusage usage;
            memset(&usage, 0, sizeof(usage));
            pid_t waited = -1;
            do
            {
                waited = wait4(result->pid, &status, 0, &usage);
            } while (waited < 0 && errno == EINTR);
            result->status = status;
            result->cpu = waited == result->pid ? parallel_timeval_nanoseconds(usage.ru_utime) + parallel_timeval_nanoseconds(usage.ru_stime) : 0;
            result->memory = waited == result->pid && usage.ru_maxrss > 0 ? (uint64_t)usage.ru_maxrss : 0;
            result->skipped = waited == result->pid && WIFEXITED(status) && WEXITSTATUS(status) == BUSTER_PARALLEL_SKIP_STATUS && !result->timed_out;
            result->passed = waited == result->pid && WIFEXITED(status) && WEXITSTATUS(status) == 0 && !result->timed_out;
            // A command --fail-fast killed was stopped only when that killed its shell: one that had ended of its own
            // keeps its own outcome.
            result->stopped = result->stopped && waited == result->pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL && !result->timed_out;
            result->state = PARALLEL_STATE_ENDED;
            result->end = now;
            *used -= result->cpus;
            *memory_used -= list->commands[i].peak;
            *full = !parallel_render(arena, &list->commands[i], options, result, waited == result->pid ? &usage : 0) || *full;
            reaped += 1;
        }
    }
    return reaped;
}

// A stop signal. Before the run has finished, the first goes on to every running command's group, and stops the run
// (nothing more starts), and another kills them; once every command has ended and only the report's reader keeps the
// run, it drops the rest of the report.
static void parallel_stop(ParallelResult* results, uint64_t started, int signal, bool finished, uint64_t* stops, ParallelSummary* summary, ParallelOutput* output)
{
    summary->signal = summary->signal != 0 ? summary->signal : signal;
    *stops += 1;
    if (finished)
    {
        output->lost = true;
    }
    for (uint64_t i = 0; !finished && i < started; i += 1)
    {
        if (results[i].state == PARALLEL_STATE_RUNNING)
        {
            kill(-results[i].pid, *stops == 1 ? signal : SIGKILL);
            results[i].interrupted = true;
        }
    }
}

// Takes the signals the signalfd holds without waiting: each stop signal goes to parallel_stop, and SIGCHLD, which only
// says to reap, needs nothing more.
static void parallel_take_signals(int signal_fd, ParallelResult* results, uint64_t started, bool finished, uint64_t* stops, ParallelSummary* summary, ParallelOutput* output)
{
    struct signalfd_siginfo infos[8];
    bool reading = signal_fd >= 0;
    while (reading)
    {
        const ssize_t count = read(signal_fd, infos, sizeof(infos));
        reading = count > 0;
        for (uint64_t i = 0; reading && i < (uint64_t)count / sizeof(infos[0]); i += 1)
        {
            if ((int)infos[i].ssi_signo != SIGCHLD)
            {
                parallel_stop(results, started, (int)infos[i].ssi_signo, finished, stops, summary, output);
            }
        }
    }
}

// --fail-fast's stop (#2703): once a started command has failed, every running command's group is killed, and the run
// starts nothing more. A pull request's or a merge-queue candidate's shard can't pass after its first failure, and the
// rest of its commands would only hold its runner, and the failure's report, until they end. Whether one has failed.
static bool parallel_fail_fast(ParallelResult* results, uint64_t started)
{
    bool failed = false;
    for (uint64_t i = 0; i < started; i += 1)
    {
        failed = failed || parallel_failed(&results[i]);
    }
    for (uint64_t i = 0; failed && i < started; i += 1)
    {
        if (results[i].state == PARALLEL_STATE_RUNNING)
        {
            kill(-results[i].pid, SIGKILL);
            results[i].stopped = true;
        }
    }
    return failed;
}

// The CPUs a command holds while it runs: its own, or all of the `jobs` when it has more.
static uint64_t parallel_held(const ParallelCommand* command, uint64_t jobs)
{
    return command->cpus < jobs ? command->cpus : jobs;
}

// Runs the list's commands, writes the report into options->output, and returns what became of them, each command's in
// `results` (one per command); the report's parts are built in the arena.
static ParallelSummary parallel_run(Arena* arena, const ParallelList* list, const ParallelOptions* options, ParallelResult* results)
{
    ParallelSummary summary = { 0 };
    for (uint64_t i = 0; i < list->count; i += 1)
    {
        results[i] = (ParallelResult){ .pid = -1, .capture = -1 };
    }
    // The signals the run takes from its signalfd, blocked meanwhile: the commands' SIGCHLD, and the signals that stop
    // the run, unless they were ignored (as nohup does with SIGHUP). SIGCHLD must not be ignored either, or the kernel
    // would reap the commands itself. SIGPIPE, which a write into a pipe with no reader raises, is blocked too unless
    // it's ignored, so that the failed write stops the run rather than the signal ending the runner with its commands
    // left running.
    sigset_t handled;
    sigemptyset(&handled);
    sigaddset(&handled, SIGCHLD);
    const int stops_handled[] = {
        SIGINT,
        SIGTERM,
        SIGHUP,
    };
    for (uint64_t i = 0; i < sizeof(stops_handled) / sizeof(stops_handled[0]); i += 1)
    {
        struct sigaction current;
        if (sigaction(stops_handled[i], 0, &current) == 0 && current.sa_handler != SIG_IGN)
        {
            sigaddset(&handled, stops_handled[i]);
        }
    }
    sigset_t blocked = handled;
    struct sigaction pipe_action;
    const bool pipe_blocked = sigaction(SIGPIPE, 0, &pipe_action) == 0 && pipe_action.sa_handler != SIG_IGN;
    if (pipe_blocked)
    {
        sigaddset(&blocked, SIGPIPE);
    }
    sigset_t previous_mask;
    sigprocmask(SIG_BLOCK, &blocked, &previous_mask);
    struct sigaction child_default = { .sa_handler = SIG_DFL };
    struct sigaction previous_child;
    sigaction(SIGCHLD, &child_default, &previous_child);
    const int signal_fd = signalfd(-1, &handled, SFD_CLOEXEC | SFD_NONBLOCK);
    const int signal_error = signal_fd < 0 ? errno : 0;
    struct stat output_stats;
    ParallelOutput output = {
        .fd = options->output,
        .pollable = !(fstat(options->output, &output_stats) == 0 && S_ISREG(output_stats.st_mode)),
    };

    const uint64_t jobs = options->jobs != 0 ? options->jobs : 1;
    ParallelEnvironment environment;
    parallel_environment(arena, &environment);
    const uint64_t origin = parallel_clock();
    char line[BUSTER_PARALLEL_OUTCOME_BYTES];
    const int line_length = options->shards != 0
                                ? snprintf(line, sizeof(line), "parallel: shard %llu of %llu, %llu of %llu commands, at most %llu CPUs at once\n",
                                           (unsigned long long)options->shard, (unsigned long long)options->shards, (unsigned long long)list->count,
                                           (unsigned long long)options->listed, (unsigned long long)jobs)
                                : snprintf(line, sizeof(line), "parallel: %llu commands, at most %llu CPUs at once\n", (unsigned long long)list->count, (unsigned long long)jobs);
    const uint64_t opening_mark = arena->length;
    const bool opened = line_length > 0 && parallel_append(arena, line, (uint64_t)line_length);
    const String8 opening = opened ? (String8){ .pointer = (char*)arena->base + opening_mark, .length = (uint64_t)line_length }
                                   : (String8){ .pointer = (char*)parallel_lost_part, .length = sizeof(parallel_lost_part) - 1 };
    summary.memory_full = !opened;
    String8 closing = { 0 };
    uint64_t started = 0;
    uint64_t running = 0;
    // The CPUs the running commands hold, and the memory by their peaks, in MiB.
    uint64_t used = 0;
    uint64_t memory_used = 0;
    uint64_t stops = 0;
    // The part of the report being written, and how much of it is.
    uint64_t part = 0;
    uint64_t offset = 0;
    // Every command has ended or won't start, and the summary is built.
    bool finished = false;
    // The report was lost while commands ran, which were then killed.
    bool killed = false;
    // A command failed, and --fail-fast stopped the run (#2703).
    bool failing = false;
    bool done = false;
    while (!done)
    {
        // The next command in the list's order, once the running commands' CPUs leave room for its own (all of --jobs,
        // for one of more: it runs alone), and their peaks room for its peak in the memory they may hold (#2031: one
        // past it runs alone); until then, the commands after it wait too.
        while (stops == 0 && !killed && !failing && signal_fd >= 0 && started < list->count && used + parallel_held(&list->commands[started], jobs) <= jobs &&
               test_deal_memory_fits(list->commands[started].peak, memory_used, running, options->memory))
        {
            ParallelResult* result = &results[started];
            result->cpus = parallel_held(&list->commands[started], jobs);
            parallel_start(&list->commands[started], options, &previous_mask, &environment, result, parallel_clock() - origin);
            running += result->state == PARALLEL_STATE_RUNNING;
            used += result->state == PARALLEL_STATE_RUNNING ? result->cpus : 0;
            memory_used += result->state == PARALLEL_STATE_RUNNING ? list->commands[started].peak : 0;
            summary.peak = running > summary.peak ? running : summary.peak;
            // A command that couldn't start has ended.
            if (result->state == PARALLEL_STATE_ENDED)
            {
                summary.memory_full = !parallel_render(arena, &list->commands[started], options, result, 0) || summary.memory_full;
            }
            started += 1;
            // One that couldn't start has failed.
            failing = options->fail_fast && parallel_fail_fast(results, started);
        }
        if (!finished && running == 0 && (stops != 0 || killed || failing || signal_fd < 0 || started == list->count))
        {
            // The run's end: what didn't start, a stop signal that came as the last command ended, then the summary.
            for (uint64_t i = started; i < list->count; i += 1)
            {
                summary.memory_full = !parallel_render(arena, &list->commands[i], options, &results[i], 0) || summary.memory_full;
            }
            parallel_take_signals(signal_fd, results, started, false, &stops, &summary, &output);
            summary.elapsed = parallel_clock() - origin;
            for (uint64_t i = 0; i < list->count; i += 1)
            {
                summary.passed += results[i].passed;
                summary.skipped += results[i].skipped;
                summary.not_started += results[i].state == PARALLEL_STATE_WAITING;
                summary.stopped += results[i].stopped;
                summary.cpu += results[i].cpu;
            }
            summary.failed = list->count - summary.passed - summary.skipped - summary.not_started - summary.stopped;
            summary.failed_fast = failing;
            closing = parallel_render_summary(arena, list, options, results, &summary, jobs, signal_error, &summary.memory_full);
            finished = true;
        }
        const String8 next = parallel_part(list, results, opening, closing, part);
        const bool pending = !output.lost && next.pointer != 0;
        done = finished && !pending;
        if (!done)
        {
            // Wait for a signal, the reader's room for the next part, or the next timeout; a regular file takes the part
            // at once.
            const uint64_t now = parallel_clock() - origin;
            uint64_t wait = pending && !output.pollable ? 0 : UINT64_MAX;
            for (uint64_t i = 0; options->timeout != 0 && i < started; i += 1)
            {
                const uint64_t deadline = results[i].start + options->timeout;
                if (results[i].state == PARALLEL_STATE_RUNNING && !results[i].timed_out)
                {
                    const uint64_t left = deadline > now ? deadline - now : 0;
                    wait = left < wait ? left : wait;
                }
            }
            const uint64_t milliseconds = wait == UINT64_MAX ? 0 : (wait + 999999) / 1000000;
            const int timeout = wait == UINT64_MAX ? -1 : milliseconds < INT32_MAX ? (int)milliseconds : INT32_MAX;
            struct pollfd fds[2] = {
                {
                    .fd = signal_fd,
                    .events = POLLIN,
                },
                {
                    .fd = output.fd,
                    .events = POLLOUT,
                },
            };
            const bool polling_output = pending && output.pollable;
            poll(fds, polling_output ? 2 : 1, timeout);
            parallel_take_signals(signal_fd, results, started, finished, &stops, &summary, &output);
            // Timeouts before reaping: a command still running at its deadline ran past it, though its shell may have
            // ended since.
            const uint64_t after = parallel_clock() - origin;
            for (uint64_t i = 0; options->timeout != 0 && i < started; i += 1)
            {
                if (results[i].state == PARALLEL_STATE_RUNNING && !results[i].timed_out && after >= results[i].start + options->timeout)
                {
                    kill(-results[i].pid, SIGKILL);
                    results[i].timed_out = true;
                }
            }
            running -= parallel_reap(arena, list, options, results, started, after, &used, &memory_used, &summary.memory_full);
            failing = failing || (options->fail_fast && !finished && parallel_fail_fast(results, started));
            if (pending && !output.lost && (!polling_output || fds[1].revents != 0))
            {
                parallel_output_write(&output, next, &offset);
                if (!output.lost && offset == next.length)
                {
                    part += 1;
                    offset = 0;
                }
            }
            // A report that can't be written has no reader: the run stops, and its commands are killed.
            for (uint64_t i = 0; output.lost && !finished && !killed && i < started; i += 1)
            {
                if (results[i].state == PARALLEL_STATE_RUNNING)
                {
                    kill(-results[i].pid, SIGKILL);
                    results[i].interrupted = true;
                }
            }
            killed = killed || (output.lost && !finished);
        }
    }
    // A stop signal that came as the run ended fails it too. A write into a pipe with no reader left a SIGPIPE pending,
    // taken here before the mask is put back.
    summary.report_lost = output.lost;
    parallel_take_signals(signal_fd, results, started, true, &stops, &summary, &output);
    if (signal_fd >= 0)
    {
        close(signal_fd);
    }
    sigset_t pipe_signal;
    sigemptyset(&pipe_signal);
    sigaddset(&pipe_signal, SIGPIPE);
    const struct timespec zero = { 0 };
    while (pipe_blocked && sigtimedwait(&pipe_signal, 0, &zero) > 0)
    {
    }
    sigaction(SIGCHLD, &previous_child, 0);
    sigprocmask(SIG_SETMASK, &previous_mask, 0);
    summary.succeeded = summary.passed + summary.skipped == list->count && summary.signal == 0 && !summary.report_lost && !summary.memory_full;
    return summary;
}

// ---------------------------------------------------------------------------------------------------------------------
// The command

// A count option's value: decimal digits alone, from 1 to `limit`.
static bool parallel_count(const char* text, uint64_t limit, uint64_t* value)
{
    uint64_t number = 0;
    uint64_t i = 0;
    bool valid = text[0] != 0;
    while (valid && text[i] != 0)
    {
        valid = text[i] >= '0' && text[i] <= '9' && number <= (limit - (uint64_t)(text[i] - '0')) / 10;
        number = valid ? number * 10 + (uint64_t)(text[i] - '0') : number;
        i += 1;
    }
    valid = valid && number != 0;
    *value = valid ? number : 0;
    return valid;
}

// Reads all of `fd` into the arena. A null pointer if it can't.
static String8 parallel_read(Arena* arena, int fd)
{
    const uint64_t mark = arena->length;
    uint64_t length = 0;
    bool reading = true;
    bool failed = false;
    while (reading)
    {
        char* chunk = arena_push(arena, BUSTER_PARALLEL_CHUNK_BYTES, 1);
        const ssize_t count = chunk != 0 ? read(fd, chunk, BUSTER_PARALLEL_CHUNK_BYTES) : -1;
        const bool interrupted = chunk != 0 && count < 0 && errno == EINTR;
        length += count > 0 ? (uint64_t)count : 0;
        arena_pop_to(arena, mark + length);
        reading = count > 0 || interrupted;
        failed = !reading && count < 0;
    }
    return failed ? (String8){ 0 } : (String8){ .pointer = (char*)arena->base + mark, .length = length };
}

// A --shard option's value, K/N: decimal K from 1 to N, a '/', and decimal N from 1.
static bool parallel_shard_option(const char* text, uint64_t* shard, uint64_t* shards)
{
    const char* slash = strchr(text, '/');
    char first[24];
    const uint64_t length = slash != 0 ? (uint64_t)(slash - text) : 0;
    bool valid = slash != 0 && length < sizeof(first);
    if (valid)
    {
        memcpy(first, text, length);
        first[length] = 0;
    }
    valid = valid && parallel_count(first, UINT32_MAX, shard) && parallel_count(slash + 1, UINT32_MAX, shards) && *shard <= *shards;
    return valid;
}

// Reads the file at `path` into the arena, or a null pointer if it can't.
static String8 parallel_read_path(Arena* arena, const char* path)
{
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    const String8 text = fd >= 0 ? parallel_read(arena, fd) : (String8){ 0 };
    if (fd >= 0)
    {
        close(fd);
    }
    return text;
}

// The machine's memory in MiB, sysconf's pages times their size (the kernel's MemTotal), or 0 where it can't say.
static uint64_t parallel_machine_memory(void)
{
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long size = sysconf(_SC_PAGESIZE);
    return pages > 0 && size > 0 ? (uint64_t)pages * (uint64_t)size / (1024 * 1024) : 0;
}

// argv[0] is the command's name, parallel.
static int run_parallel_command(int argc, char** argv)
{
    int result = 1;
    ParallelOptions options = { .shell = "bash", .output = STDOUT_FILENO };
    const char* path = 0;
    const char* costs_path = 0;
    // The machine's memory in MiB (--memory), or 0 for its MemTotal.
    uint64_t memory = 0;
    bool valid = true;
    int i = 1;
    while (valid && i < argc)
    {
        uint64_t value = 0;
        if (strcmp(argv[i], "--jobs") == 0 && i + 1 < argc && parallel_count(argv[i + 1], UINT32_MAX, &value))
        {
            options.jobs = value;
            i += 2;
        }
        else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc && parallel_count(argv[i + 1], BUSTER_PARALLEL_MAX_TIMEOUT_SECONDS, &value))
        {
            options.timeout = value * BUSTER_PARALLEL_NANOSECONDS;
            i += 2;
        }
        else if (strcmp(argv[i], "--github") == 0)
        {
            options.github = true;
            i += 1;
        }
        else if (strcmp(argv[i], "--fail-fast") == 0)
        {
            options.fail_fast = true;
            i += 1;
        }
        else if (strcmp(argv[i], "--shard") == 0 && options.shards == 0 && i + 1 < argc && parallel_shard_option(argv[i + 1], &options.shard, &options.shards))
        {
            i += 2;
        }
        else if (strcmp(argv[i], "--costs") == 0 && costs_path == 0 && i + 1 < argc)
        {
            costs_path = argv[i + 1];
            i += 2;
        }
        else if (strcmp(argv[i], "--memory") == 0 && memory == 0 && i + 1 < argc && parallel_count(argv[i + 1], BUSTER_PARALLEL_MAX_MEBIBYTES, &value) && value != 0)
        {
            memory = value;
            i += 2;
        }
        else if (path == 0 && argv[i][0] != '-')
        {
            path = argv[i];
            i += 1;
        }
        else
        {
            valid = false;
        }
    }
    // Costs only deal commands to shards.
    valid = valid && (costs_path == 0 || options.shards != 0);
    if (!valid)
    {
        fprintf(stderr, "usage: parallel [--jobs N] [--timeout SECONDS] [--github] [--fail-fast] [--shard K/N [--costs FILE]] [--memory MIB] [LIST]\n");
    }
    else
    {
        Arena arena = arena_reserve(BUSTER_PARALLEL_ARENA_CAPACITY);
        const int fd = path != 0 ? open(path, O_RDONLY | O_CLOEXEC) : STDIN_FILENO;
        const String8 text = fd >= 0 ? parallel_read(&arena, fd) : (String8){ 0 };
        if (path != 0 && fd >= 0)
        {
            close(fd);
        }
        const char* name = path != 0 ? path : "standard input";
        // Without a file of costs, an empty one: each command costs its CPUs times 10 s.
        static char no_costs[1];
        const String8 costs_text = costs_path != 0 ? parallel_read_path(&arena, costs_path) : (String8){ .pointer = no_costs, .length = 0 };
        if (text.pointer == 0)
        {
            fprintf(stderr, "parallel: can't read %s\n", name);
        }
        else if (costs_text.pointer == 0)
        {
            fprintf(stderr, "parallel: can't read %s\n", costs_path);
        }
        else
        {
            ParallelList list = parallel_list_parse(&arena, text);
            ParallelCosts costs = { 0 };
            if (list.error != 0)
            {
                fprintf(stderr, "parallel: %s:%llu: %s\n", name, (unsigned long long)list.error_line, list.error);
            }
            else if (options.shards != 0)
            {
                // The shard's commands, dealt by the costs (each command's CPUs times 10 s without a file of them).
                costs = parallel_costs_parse(&arena, &list, costs_text);
                options.listed = list.count;
                list = costs.error == 0 ? parallel_list_shard(&arena, &list, &costs, options.shard - 1, options.shards) : list;
                if (costs.error != 0)
                {
                    fprintf(stderr, "parallel: %s:%llu: %s\n", costs_path, (unsigned long long)costs.error_line, costs.error);
                }
                else if (list.error != 0)
                {
                    fprintf(stderr, "parallel: %s\n", list.error);
                }
            }
            // A shard may have no commands; its results still take an element.
            const bool listed = list.error == 0 && costs.error == 0;
            ParallelResult* results = listed ? BUSTER_ARENA_PUSH_ARRAY(&arena, ParallelResult, list.count + 1) : 0;
            if (listed && results == 0)
            {
                fprintf(stderr, "parallel: out of memory for the results\n");
            }
            else if (listed)
            {
                // By default a command per core of the CPUs this process may use (lane_core_count). Two commands on a core's
                // two SMT siblings slow each other down, and so do the lanes' waits, which spin while their group's other
                // lanes don't run. On the 9700X (8 cores, 15 CPUs online) the job's tests took 21.3 to 22.4 s with 8 jobs,
                // and 22.9 to 23.3 s with 15, in which test-lanes took 2.3 to 2.9 s rather than 0.2.
                options.jobs = options.jobs != 0 ? options.jobs : lane_core_count();
                // The commands at once may hold 90% of the machine's memory by their peaks (#2031), which only the costs'
                // `#: peak` lines give.
                memory = memory != 0 ? memory : parallel_machine_memory();
                options.memory = memory * BUSTER_PARALLEL_MEMORY_PERCENT / 100;
                fflush(stdout);
                result = parallel_run(&arena, &list, &options, results).succeeded ? 0 : 1;
            }
        }
        arena_release(&arena);
    }
    return result;
}
