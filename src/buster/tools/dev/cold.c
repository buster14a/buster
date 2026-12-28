// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// For #4961 development experiments. Give even a build with many units a virgin compiler for each source.
// A timing includes posix_spawn through wait4. Count hardware events in separate runs, from exec onward.
// Example: taskset -c 2 ./wf_cold inputs time 11 lua33 ./main ./head "$(clang -print-resource-dir)/include"
#define _GNU_SOURCE
#include <elf.h>
#include <inttypes.h>
#include <linux/perf_event.h>
#include <sched.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include "corpora.h"

enum
{
    COLD_EVENTS = 4,
    COLD_ARGS = 64,
    COLD_ARMS = 10
};

typedef struct ColdRun ColdRun;
struct ColdRun
{
    const char* mode;
    unsigned arms;
    const char* exe[COLD_ARMS];
    const char* resources;
    const char* gui;
    const char* out[COLD_ARMS];
    const char* err[COLD_ARMS];
    bool verify;
    bool count;
};

typedef struct ColdTotal ColdTotal;
struct ColdTotal
{
    uint64_t ns;
    uint64_t user_us;
    uint64_t kernel_us;
    uint64_t minflt;
    uint64_t majflt;
    uint64_t involuntary;
    uint64_t size;
    uint64_t counters[COLD_EVENTS];
    double least;
};

static void cold_require(bool ok, const char* what)
{
    if (!ok)
    {
        fprintf(stderr, "wf_cold failed at %s\n", what);
        exit(1);
    }
}

static uint64_t cold_now(void)
{
    struct timespec time;
    cold_require(clock_gettime(CLOCK_MONOTONIC_RAW, &time) == 0, "clock_gettime");
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_nsec;
}

static uint64_t cold_us(struct timeval time)
{
    return (uint64_t)time.tv_sec * 1000000u + (uint64_t)time.tv_usec;
}

// Wait in read() until the parent has attached the group. No shell, intermediary launcher or counter
// setup enters this interval. A group that did not run for at least 99.5% of its enabled time fails.
static pid_t cold_count_start(char** av, int* events)
{
    int gate[2];
    cold_require(pipe2(gate, O_CLOEXEC) == 0, "pipe");
    const pid_t pid = fork();
    cold_require(pid >= 0, "fork");
    if (pid == 0)
    {
        char start;
        close(gate[1]);
        if (read(gate[0], &start, 1) == 1)
        {
            execv(av[0], av);
        }
        _exit(127);
    }
    close(gate[0]);
    static const uint64_t codes[COLD_EVENTS] = {
        PERF_COUNT_HW_INSTRUCTIONS,
        PERF_COUNT_HW_CPU_CYCLES,
        PERF_COUNT_HW_BRANCH_MISSES,
        PERF_COUNT_HW_CPU_CYCLES,
    };
    for (unsigned i = 0; i < COLD_EVENTS; i += 1)
    {
        struct perf_event_attr attr = {
            .type = PERF_TYPE_HARDWARE,
            .size = sizeof(attr),
            .config = codes[i],
            .disabled = i == 0,
            .enable_on_exec = i == 0,
            .exclude_kernel = i != 3,
            .exclude_user = i == 3,
            .exclude_hv = 1,
            .read_format = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING,
        };
        events[i] = (int)syscall(SYS_perf_event_open, &attr, pid, -1, i == 0 ? -1 : events[0], PERF_FLAG_FD_CLOEXEC);
        if (events[i] < 0)
        {
            perror("perf_event_open");
            close(gate[1]);
            waitpid(pid, NULL, 0);
            exit(1);
        }
    }
    cold_require(write(gate[1], "x", 1) == 1, "start");
    close(gate[1]);
    return pid;
}

static void cold_count_end(int* events, ColdTotal* total)
{
    uint64_t group[3 + COLD_EVENTS] = { 0 };
    cold_require(read(events[0], group, sizeof(group)) == sizeof(group) && group[0] == COLD_EVENTS, "counter group");
    cold_require(group[1] > 0 && group[2] <= group[1] && group[2] * 1000 >= group[1] * 995, "counter running time");
    const double share = (double)group[2] / (double)group[1];
    if (share < total->least)
    {
        total->least = share;
    }
    for (unsigned i = 0; i < COLD_EVENTS; i += 1)
    {
        total->counters[i] += group[3 + i];
        close(events[i]);
    }
    cold_require(group[3] != 0 && group[4] != 0, "no user instructions or cycles");
}

static bool cold_same(const char* a, const char* b)
{
    const int left = open(a, O_RDONLY);
    const int right = open(b, O_RDONLY);
    struct stat s;
    struct stat t;
    cold_require(left >= 0 && right >= 0 && fstat(left, &s) == 0 && fstat(right, &t) == 0, "compare");
    bool same = s.st_size == t.st_size;
    if (same && s.st_size > 0)
    {
        const size_t n = (size_t)s.st_size;
        void* const l = mmap(NULL, n, PROT_READ, MAP_PRIVATE, left, 0);
        void* const r = mmap(NULL, n, PROT_READ, MAP_PRIVATE, right, 0);
        cold_require(l != MAP_FAILED && r != MAP_FAILED, "map");
        same = memcmp(l, r, n) == 0;
        munmap(l, n);
        munmap(r, n);
    }
    close(left);
    close(right);
    return same;
}

static void cold_compile(const ColdRun* run, const WfCorpus* corpus, unsigned unit, unsigned side, ColdTotal* total)
{
    char* av[COLD_ARGS];
    unsigned n = 0;
    av[n++] = (char*)run->exe[side];
    cold_require(corpus->flags.count + 10 < COLD_ARGS, "argument limit");
    for (unsigned i = 0; i < corpus->flags.count; i += 1)
    {
        av[n++] = corpus->flags.items[i];
    }
    // A user-local Clang can lack /usr/lib/clang/N/include. Use the same resource directory for both sides.
    if (run->resources != NULL && corpus->directory == NULL && corpus->kind != &wf_corpus_kinds[WF_CORPUS_MUSL1336])
    {
        av[n++] = "-isystem";
        av[n++] = (char*)run->resources;
    }
    if (run->verify && corpus->directory != NULL)
    {
        av[n++] = "-D__TIME__=\"12:34:56\"";
        av[n++] = "-D__DATE__=\"Dec 24 2026\"";
    }
    av[n++] = corpus->units.items[unit];
    av[n++] = "-o";
    av[n++] = (char*)run->out[side];
    av[n] = NULL;

    posix_spawn_file_actions_t redirect;
    if (run->verify)
    {
        cold_require(posix_spawn_file_actions_init(&redirect) == 0, "spawn actions");
        cold_require(posix_spawn_file_actions_addopen(&redirect, STDERR_FILENO, run->err[side], O_WRONLY | O_CREAT | O_EXCL, 0600) == 0, "capture diagnostics");
    }
    int events[COLD_EVENTS];
    pid_t pid;
    struct rusage usage;
    int status;
    const uint64_t begin = cold_now();
    if (run->count)
    {
        pid = cold_count_start(av, events);
    }
    else
    {
        cold_require(posix_spawn(&pid, av[0], run->verify ? &redirect : NULL, NULL, av, environ) == 0, "spawn");
    }
    pid_t finished;
    do
    {
        finished = wait4(pid, &status, 0, &usage);
    }
    while (finished < 0 && errno == EINTR);
    const uint64_t elapsed = cold_now() - begin;
    if (finished != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        fprintf(stderr, "%s failed on %s (status %d), output path %s\n", av[0], corpus->units.items[unit], finished == pid ? status : -1, run->out[side]);
        exit(1);
    }
    if (run->verify)
    {
        posix_spawn_file_actions_destroy(&redirect);
    }
    if (run->count)
    {
        cold_count_end(events, total);
    }
    else if (!run->verify)
    {
        total->ns += elapsed;
        total->user_us += cold_us(usage.ru_utime);
        total->kernel_us += cold_us(usage.ru_stime);
        total->minflt += usage.ru_minflt;
        total->majflt += usage.ru_majflt;
        total->involuntary += usage.ru_nivcsw;
    }

    struct stat info;
    Elf64_Ehdr header;
    const int fd = open(run->out[side], O_RDONLY | O_NOFOLLOW);
    cold_require(fd >= 0 && fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && read(fd, &header, sizeof(header)) == sizeof(header), "read object");
    close(fd);
    cold_require(memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_ident[EI_CLASS] == ELFCLASS64 &&
                 header.e_machine == EM_X86_64 && header.e_type == ET_REL && header.e_shnum != 0, "x86-64 ELF object");
    total->size += info.st_size;
    if (!run->verify)
    {
        cold_require(unlink(run->out[side]) == 0, "remove object");
    }
}

static void cold_report(const ColdRun* run, const WfCorpus* corpus, unsigned round, unsigned side, const ColdTotal* t)
{
    printf("%s\t%s\t%u\t%u\t%u\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64,
           corpus->kind->label, run->mode, round, side, corpus->units.count, t->size, t->ns, t->user_us, t->kernel_us, t->minflt, t->majflt, t->involuntary);
    for (unsigned i = 0; i < COLD_EVENTS; i += 1)
    {
        printf("\t%" PRIu64, t->counters[i]);
    }
    printf("\t%.8f\n", t->least);
    fflush(stdout);
}

static void cold_run(const ColdRun* run, const WfCorpus* corpus, unsigned rounds)
{
    char hash[17];
    const char* const wrong = wf_corpora_check(corpus, hash);
    cold_require(wrong == NULL, wrong);
    fprintf(stderr, "%s %s\n", corpus->kind->label, hash);
    if (corpus->directory != NULL)
    {
        cold_require(chdir(corpus->directory) == 0, "RAD build directory");
    }
    if (run->verify)
    {
        ColdTotal totals[COLD_ARMS] = { 0 };
        for (unsigned i = 0; i < corpus->units.count; i += 1)
        {
            for (unsigned side = 0; side < run->arms; side += 1)
            {
                cold_compile(run, corpus, i, side, &totals[side]);
                if (side > 0 && (!cold_same(run->out[0], run->out[side]) || !cold_same(run->err[0], run->err[side])))
                {
                    fprintf(stderr, "mismatch on %s, retained %s and %s\n", corpus->units.items[i], run->out[0], run->out[side]);
                    exit(1);
                }
            }
            for (unsigned side = 0; side < run->arms; side += 1)
            {
                cold_require(unlink(run->out[side]) == 0 && unlink(run->err[side]) == 0, "remove comparison");
            }
        }
        cold_report(run, corpus, 0, 0, &totals[0]);
    }
    else
    {
        // Reverse the order in adjacent rounds. With more than two arms rotate the start
        // of each pair so every compiler sees each position over a complete cycle.
        // Round zero is a separate first observation.
        for (unsigned r = 0; r <= rounds; r += 1)
        {
            for (unsigned order = 0; order < run->arms; order += 1)
            {
                const unsigned offset = run->arms > 2 && r > 0 ? (r - 1) / 2 : 0;
                const unsigned column = r & 1u ? run->arms - order - 1 : order;
                const unsigned side = (column + offset) % run->arms;
                ColdTotal total = { .least = 1.0 };
                for (unsigned i = 0; i < corpus->units.count; i += 1)
                {
                    cold_compile(run, corpus, i, side, &total);
                }
                cold_report(run, corpus, r, side, &total);
            }
        }
    }
}

int main(int argc, char** argv)
{
    cold_require(argc >= 7, "usage: wf_cold INPUTS verify|count|time ROUNDS LABEL|all|single [--arms N] BASE HEAD ... [CLANG_INCLUDE [GUI_INCLUDE]]");
    const bool many = strcmp(argv[5], "--arms") == 0;
    const unsigned long arms = many ? strtoul(argv[6], NULL, 10) : 2;
    cold_require(arms >= 2 && arms <= COLD_ARMS, "number of compilers");
    const int first = many ? 7 : 5;
    const int end = first + (int)arms;
    cold_require(argc >= end && argc <= end + 2, "argument count");
    const char* const root = realpath(argv[1], NULL);
    const unsigned long rounds = strtoul(argv[3], NULL, 10);
    cold_require(root != NULL && rounds > 0 && rounds <= 10000, "inputs or round count");
    char work[] = "/dev/shm/wf-cold.XXXXXXXX";
    cold_require(mkdtemp(work) != NULL, "make work directory");
    ColdRun run = {
        .mode = argv[2],
        .arms = (unsigned)arms,
        .resources = argc > end ? realpath(argv[end], NULL) : NULL,
        .gui = argc > end + 1 ? realpath(argv[end + 1], NULL) : "/usr/include",
        .verify = strcmp(argv[2], "verify") == 0,
        .count = strcmp(argv[2], "count") == 0,
    };
    cold_require((argc == end || run.resources != NULL) && run.gui != NULL, "header directory");
    cold_require(run.verify || run.count || strcmp(run.mode, "time") == 0, "mode");
    for (unsigned side = 0; side < run.arms; side += 1)
    {
        run.exe[side] = realpath(argv[first + side], NULL);
        run.out[side] = wf_corpora_text("%s/%u.o", work, side);
        run.err[side] = wf_corpora_text("%s/%u.err", work, side);
        cold_require(run.exe[side] != NULL && access(run.exe[side], X_OK) == 0, "executable");
    }
    char* headers[] = {
        wf_corpora_text("-I%s/freetype2", run.gui),
        wf_corpora_text("-I%s/libpng16", run.gui),
        "-isystem",
        (char*)(run.resources != NULL ? run.resources : "/usr/lib/clang/23/include"),
        "-isystem",
        "/usr/include/x86_64-linux-gnu",
        "-isystem",
        "/usr/include",
        "-isystem",
        (char*)run.gui,
    };
    const WfCorporaRoots roots = {
        .corpus = wf_corpora_text("%s/corpus", root),
        .lua = wf_corpora_text("%s/lua/src", root),
        .ctest = wf_corpora_text("%s/c-testsuite/tests/single-exec", root),
        .rad = wf_corpora_text("%s/raddebugger", root),
        .headers = headers,
        .header_count = argc == end + 2 ? 10u : 8u,
    };
    cpu_set_t allowed;
    cold_require(sched_getaffinity(0, sizeof(allowed), &allowed) == 0 && CPU_COUNT(&allowed) == 1, "pin to one CPU with taskset");
    puts("corpus\tmode\tround\tside\tunits\tobject_B\tns\tuser_us\tkernel_us\tminflt\tmajflt\tnivcsw\tinst_u\tcycles_u\tbmiss_u\tcycles_k\tmin_running");
    bool found = false;
    for (unsigned i = 0; i < WF_CORPORA; i += 1)
    {
        const bool single = i == WF_CORPUS_SQLITE3 || i == WF_CORPUS_RADDBG || i == WF_CORPUS_RADBIN || i == WF_CORPUS_LNK;
        if ((i != WF_CORPUS_SHELL && strcmp(argv[4], "all") == 0) || (single && strcmp(argv[4], "single") == 0) ||
            strcmp(argv[4], wf_corpus_kinds[i].label) == 0)
        {
            const WfCorpus corpus = wf_corpora_load(&roots, (WfCorpusId)i);
            cold_run(&run, &corpus, (unsigned)rounds);
            found = true;
        }
    }
    cold_require(found && rmdir(work) == 0, "unknown corpus or work directory not empty");
    return 0;
}
