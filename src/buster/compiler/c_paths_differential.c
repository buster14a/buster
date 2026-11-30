// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The paths' differential (#3577, #3818): every C file under some directories compiled with -c by this executable, by
// the full pipeline alone (--no-direct) and by each fast path under test, in worker processes of the run's (#2658). A
// path's run differs from the full pipeline's where the two exit otherwise or print other bytes, standard output and
// errors together. Part of c_tape.c's unit, through c_tape_test.c: `test-tape --differential` and
// `test-direct --differential` are both this (c_paths_differential).
//
//   --direct-floor N        the default compile (the direct path, behind it the full pipeline): no file may differ, and
//                           the direct path must write N of them itself or more (a bail log naming none, exit status 0)
//   --tape-ceiling N        --tape -c (the tape path, behind it the paths it leaves to): at most N files may differ
//   --tape-floor N          and the tape path must write N of them itself with the full pipeline's silent output
//   --jobs N                worker processes (CORES, or the CPUs online, by default)
//   --list FILE             each file's verdict by each path, a line each: `differs`, `writes` (the path wrote it and
//                           printed what the full pipeline prints) or `leaves`, the path's name and the file's
//   -- OPTION...            options of every compile, before -c: a run's environment, such as the frozen corpus's
//                           predefines and headers, which make its counts the same on every host
//
// docs/commands/tape.md and docs/commands/driver.md say what the rows of the correctness inventory hold.

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>

#define BUSTER_PATHS_DIFFERENTIAL_CAPTURE_BYTES (UINT64_C(64) << 20)
#define BUSTER_PATHS_DIFFERENTIAL_REPORTS 20u
#define BUSTER_PATHS_DIFFERENTIAL_OPTIONS 32u
// The runs of a file: the full pipeline's first, then each path's.
#define BUSTER_PATHS_DIFFERENTIAL_RUNS 3u

int main_source_command_pooled(int argc, char** argv);

// A run of each file: the option that selects its path (none: the default compile), the variable that names its bail
// log (where it has one), and what its comparisons count.
typedef struct PathsDifferentialPath PathsDifferentialPath;
struct PathsDifferentialPath
{
    const char* name;
    const char* option;
    const char* bails;
    uint32_t differ;
    uint32_t written;
    uint32_t written_same;
    uint32_t reported;
};

typedef struct PathsDifferential PathsDifferential;
struct PathsDifferential
{
    const char* command;
    const char* work;
    const char* self;
    char* const* files;
    // The full pipeline's run, then the paths'.
    PathsDifferentialPath paths[BUSTER_PATHS_DIFFERENTIAL_RUNS];
    uint32_t path_count;
    char* options[BUSTER_PATHS_DIFFERENTIAL_OPTIONS];
    uint32_t option_count;
    FILE* list;
};

// Appends ITEM, which the list then owns, to a list of strings; frees it and returns false where memory runs out.
static bool paths_differential_push(char*** items, uint32_t* count, uint32_t* capacity, char* item)
{
    bool ok = item != NULL;
    if (ok && *count == *capacity)
    {
        const uint32_t grown = *capacity == 0 ? 256u : *capacity * 2u;
        char** bigger = realloc(*items, (size_t)grown * sizeof(char*));
        ok = bigger != NULL;
        if (ok)
        {
            *items = bigger;
            *capacity = grown;
        }
    }
    if (ok)
    {
        (*items)[*count] = item;
        *count += 1u;
    }
    else
    {
        free(item);
    }
    return ok;
}

static int paths_differential_order(const void* left, const void* right)
{
    return strcmp(*(const char* const*)left, *(const char* const*)right);
}

// Appends the regular files named *.c under ROOT, at every depth, to FILES: a stack of directories walks the tree (the
// call graph allows no recursion), and a link is followed to neither a file nor a directory. False where a directory
// can't be read or memory runs out.
static bool paths_differential_collect(const char* command, const char* root, char*** files, uint32_t* file_count, uint32_t* file_capacity)
{
    char** stack = NULL;
    uint32_t depth = 0;
    uint32_t stack_capacity = 0;
    bool ok = paths_differential_push(&stack, &depth, &stack_capacity, strdup(root));
    while (ok && depth > 0)
    {
        depth -= 1u;
        char* directory = stack[depth];
        DIR* handle = opendir(directory);
        ok = handle != NULL;
        if (!ok)
        {
            fprintf(stderr, "%s: %s: %s\n", command, directory, strerror(errno));
        }
        for (struct dirent* entry = ok ? readdir(handle) : NULL; ok && entry != NULL; entry = readdir(handle))
        {
            const char* name = entry->d_name;
            const size_t name_length = strlen(name);
            const size_t directory_length = strlen(directory);
            if (name[0] != '.')
            {
                char* path = malloc(directory_length + name_length + 2u);
                ok = path != NULL;
                struct stat stats = { 0 };
                if (ok)
                {
                    memcpy(path, directory, directory_length);
                    path[directory_length] = '/';
                    memcpy(path + directory_length + 1u, name, name_length + 1u);
                    ok = lstat(path, &stats) == 0;
                }
                if (ok && S_ISDIR(stats.st_mode))
                {
                    ok = paths_differential_push(&stack, &depth, &stack_capacity, path);
                }
                else if (ok && S_ISREG(stats.st_mode) && name_length > 2u && strcmp(name + name_length - 2u, ".c") == 0)
                {
                    ok = paths_differential_push(files, file_count, file_capacity, path);
                }
                else
                {
                    free(path);
                }
            }
        }
        if (handle != NULL)
        {
            closedir(handle);
        }
        free(directory);
    }
    while (depth > 0)
    {
        depth -= 1u;
        free(stack[depth]);
    }
    free(stack);
    return ok;
}

// The work directory's three files of run RUN: its standard output and errors, its object, its bail log.
static void paths_differential_names(const char* work, uint32_t run, char* capture, char* object, char* bails, size_t capacity)
{
    snprintf(capture, capacity, "%s/%u.txt", work, run);
    snprintf(object, capacity, "%s/%u.o", work, run);
    snprintf(bails, capacity, "%s/%u.bails", work, run);
}

// A worker of the differential (#2658): a child of this process, forked once, which runs the runs the parent gives it in
// its own process one after another (main_source_command_pooled, whose runs share their arenas), rather than a child that
// executes this compiler for each. Each compile had paid a process's start: on a 4-CPU Xeon VM a tiny file's -c took
// 2.2 ms in Release and 19.0 ms under TSan, of which 16.8 ms was the start alone (-dumpversion: the sanitizer's runtime,
// the PIE's 330,000 relocations, the arenas' shadow); ASan's LeakSanitizer scanned every process's globals at its exit.
typedef struct PathsDifferentialWorker PathsDifferentialWorker;
struct PathsDifferentialWorker
{
    pid_t pid;
    // The parent's ends of the worker's pipes: the runs it sends, a run's index each, and the results it reads, a run's
    // index and wait status each.
    int runs;
    int results;
    // The run it is running, or UINT32_MAX.
    uint32_t run;
};

// In a worker: each run whose index INPUT gives, and its index and status written to OUTPUT; it ends at INPUT's end.
// Run R is file R / RUNS's, by the path R % RUNS of the differential's paths (the full pipeline's for 0): its standard
// input /dev/null, its standard output and errors into its capture, its object into its own file, without core files
// and with 120 s of CPU past what the worker took before it (a run's SIGXCPU ends the worker, whose status the parent
// then gives the run). The environment is the comparison's own: none of the variables that choose a path
// (BUSTER_NO_DIRECT, SOURCE_DATE_EPOCH, BUSTER_TAPE) or name a bail log but the run's own path's, naming the run's log.
// A run's status is a child's that exited with the command's: the compile's exit status, or, where it ends the process
// (exit, a signal, a sanitizer's report), the worker's.
static __attribute__((noreturn)) void paths_differential_work(int input, int output, const PathsDifferential* differential)
{
    const int null_input = open("/dev/null", O_RDONLY | O_CLOEXEC);
    const struct rlimit core = { 0 };
    const bool started = null_input >= 0 && dup2(null_input, 0) == 0 && setrlimit(RLIMIT_CORE, &core) == 0 && unsetenv("BUSTER_NO_DIRECT") == 0 &&
                         unsetenv("SOURCE_DATE_EPOCH") == 0 && unsetenv("BUSTER_TAPE") == 0 && unsetenv("BUSTER_TEST_DIRECT_BAILS") == 0 &&
                         unsetenv("BUSTER_TEST_TAPE_BAILS") == 0;
    const int saved_output = dup(1);
    const int saved_errors = dup(2);
    uint32_t run = 0;
    bool working = started && saved_output >= 0 && saved_errors >= 0;
    while (working && read(input, &run, sizeof(run)) == (ssize_t)sizeof(run))
    {
        char capture[512];
        char object[512];
        char bails[512];
        paths_differential_names(differential->work, run, capture, object, bails, sizeof(capture));
        const PathsDifferentialPath* path = &differential->paths[run % differential->path_count];
        const int captured = open(capture, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        struct rusage usage = { 0 };
        struct rlimit cpu = { 0 };
        const bool limited = getrusage(RUSAGE_SELF, &usage) == 0 && getrlimit(RLIMIT_CPU, &cpu) == 0;
        const rlim_t taken = (rlim_t)usage.ru_utime.tv_sec + (rlim_t)usage.ru_stime.tv_sec + 1u;
        cpu.rlim_cur = cpu.rlim_max == RLIM_INFINITY || taken + 120u < cpu.rlim_max ? taken + 120u : cpu.rlim_max;
        const bool named = path->bails == NULL || setenv(path->bails, bails, 1) == 0;
        // The arguments: this executable, the path's option, the differential's options, -c FILE -o OBJECT.
        char* arguments[BUSTER_PATHS_DIFFERENTIAL_OPTIONS + 8u];
        int count = 0;
        arguments[count++] = (char*)differential->self;
        if (path->option != NULL)
        {
            arguments[count++] = (char*)path->option;
        }
        for (uint32_t i = 0; i < differential->option_count; i += 1u)
        {
            arguments[count++] = differential->options[i];
        }
        arguments[count++] = (char*)"-c";
        arguments[count++] = differential->files[run / differential->path_count];
        arguments[count++] = (char*)"-o";
        arguments[count++] = object;
        arguments[count] = NULL;
        fflush(NULL);
        const bool ready = captured >= 0 && limited && named && setrlimit(RLIMIT_CPU, &cpu) == 0 && dup2(captured, 1) == 1 && dup2(captured, 2) == 2;
        int status = W_EXITCODE(127, 0);
        if (ready)
        {
            const int code = main_source_command_pooled(count, arguments);
            status = W_EXITCODE(code & 0xff, 0);
        }
        fflush(NULL);
        working = dup2(saved_output, 1) == 1 && dup2(saved_errors, 2) == 2 && (path->bails == NULL || unsetenv(path->bails) == 0);
        if (captured >= 0)
        {
            close(captured);
        }
        const uint32_t result[2] = { run, (uint32_t)status };
        working = working && write(output, result, sizeof(result)) == (ssize_t)sizeof(result);
    }
    _exit(working ? 0 : 127);
}

// Forks a worker into WORKER: its pipes, and the child's work. The child closes the parent's ends of every worker's
// pipes it inherited (the WORKERS before this one's, COUNT in all). False where it couldn't start.
static bool paths_differential_fork(PathsDifferentialWorker* worker, PathsDifferentialWorker* workers, uint32_t count, const PathsDifferential* differential)
{
    int runs[2] = { -1, -1 };
    int results[2] = { -1, -1 };
    bool ok = pipe2(runs, O_CLOEXEC) == 0 && pipe2(results, O_CLOEXEC) == 0;
    fflush(NULL);
    const pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        for (uint32_t i = 0; i < count; i += 1u)
        {
            if (workers[i].pid > 0 && workers + i != worker)
            {
                close(workers[i].runs);
                close(workers[i].results);
            }
        }
        close(runs[1]);
        close(results[0]);
        paths_differential_work(runs[0], results[1], differential);
    }
    ok = ok && child > 0;
    for (uint32_t side = 0; side < 2u; side += 1u)
    {
        if (runs[side] >= 0 && (side == 0 || !ok))
        {
            close(runs[side]);
        }
        if (results[side] >= 0 && (side == 1 || !ok))
        {
            close(results[side]);
        }
    }
    *worker = (PathsDifferentialWorker){
        .pid = ok ? child : 0,
        .runs = ok ? runs[1] : -1,
        .results = ok ? results[0] : -1,
        .run = UINT32_MAX,
    };
    return ok;
}

// Gives WORKER its next run, *NEXT of RUN_COUNT, or, where none is left, closes its runs, which ends it.
static bool paths_differential_give(PathsDifferentialWorker* worker, uint32_t* next, uint32_t run_count)
{
    bool ok = true;
    if (*next < run_count)
    {
        ok = write(worker->runs, next, sizeof(*next)) == (ssize_t)sizeof(*next);
        worker->run = ok ? *next : UINT32_MAX;
        *next += (uint32_t)ok;
    }
    else if (worker->runs >= 0)
    {
        close(worker->runs);
        worker->runs = -1;
    }
    return ok;
}

// The file at PATH in memory the caller frees (*length its bytes), an empty one where there is none; null where it
// can't be read whole.
static char* paths_differential_read(const char* path, uint64_t* length)
{
    *length = 0;
    char* bytes = NULL;
    const int descriptor = open(path, O_RDONLY | O_CLOEXEC);
    struct stat stats = { 0 };
    if (descriptor < 0)
    {
        bytes = errno == ENOENT ? calloc(1, 1) : NULL;
    }
    else if (fstat(descriptor, &stats) == 0 && S_ISREG(stats.st_mode) && (uint64_t)stats.st_size <= BUSTER_PATHS_DIFFERENTIAL_CAPTURE_BYTES)
    {
        bytes = calloc((uint64_t)stats.st_size + 1u, 1);
        bool reading = bytes != NULL;
        while (reading && *length < (uint64_t)stats.st_size)
        {
            const ssize_t got = read(descriptor, bytes + *length, (uint64_t)stats.st_size - *length);
            reading = got > 0 || (got < 0 && errno == EINTR);
            *length += got > 0 ? (uint64_t)got : 0u;
        }
        if (bytes != NULL && *length != (uint64_t)stats.st_size)
        {
            free(bytes);
            bytes = NULL;
        }
    }
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    return bytes;
}

static void paths_differential_print_status(const char* who, int status)
{
    if (WIFEXITED(status))
    {
        fprintf(stderr, "%s exited %d", who, WEXITSTATUS(status));
    }
    else if (WIFSIGNALED(status))
    {
        fprintf(stderr, "%s was killed by signal %d", who, WTERMSIG(status));
    }
    else
    {
        fprintf(stderr, "%s ended with wait status %d", who, status);
    }
}

// Compares file FILE's runs (their wait statuses STATUSES, the full pipeline's first) and removes their files: for each
// path, whether it exited as the full pipeline did and printed the same bytes, and whether it wrote the object itself (a
// bail log that names nothing, exit status 0). A path's first BUSTER_PATHS_DIFFERENTIAL_REPORTS differences print each
// run's first line that differs. False where a run's files can't be read.
static bool paths_differential_compare(PathsDifferential* differential, uint32_t file, const int* statuses)
{
    const uint32_t runs = differential->path_count;
    const char* path = differential->files[file];
    char capture[BUSTER_PATHS_DIFFERENTIAL_RUNS][512];
    char object[BUSTER_PATHS_DIFFERENTIAL_RUNS][512];
    char bails[BUSTER_PATHS_DIFFERENTIAL_RUNS][512];
    char* outputs[BUSTER_PATHS_DIFFERENTIAL_RUNS] = { 0 };
    char* logs[BUSTER_PATHS_DIFFERENTIAL_RUNS] = { 0 };
    uint64_t lengths[BUSTER_PATHS_DIFFERENTIAL_RUNS] = { 0 };
    uint64_t log_lengths[BUSTER_PATHS_DIFFERENTIAL_RUNS] = { 0 };
    bool read = true;
    for (uint32_t r = 0; r < runs; r += 1u)
    {
        paths_differential_names(differential->work, file * runs + r, capture[r], object[r], bails[r], sizeof(capture[r]));
        outputs[r] = paths_differential_read(capture[r], &lengths[r]);
        logs[r] = paths_differential_read(bails[r], &log_lengths[r]);
        read = read && outputs[r] != NULL && logs[r] != NULL;
    }
    for (uint32_t r = 1; read && r < runs; r += 1u)
    {
        PathsDifferentialPath* const candidate = &differential->paths[r];
        const bool same = statuses[r] == statuses[0] && lengths[r] == lengths[0] && memcmp(outputs[r], outputs[0], lengths[0]) == 0;
        const bool written = WIFEXITED(statuses[r]) && WEXITSTATUS(statuses[r]) == 0 && log_lengths[r] == 0;
        candidate->differ += (uint32_t)!same;
        candidate->written += (uint32_t)written;
        candidate->written_same += (uint32_t)(written && same);
        if (differential->list != NULL)
        {
            fprintf(differential->list, "%s\t%s\t%s\n", !same ? "differs" : (written ? "writes" : "leaves"), candidate->name, path);
        }
        if (!same && candidate->reported < BUSTER_PATHS_DIFFERENTIAL_REPORTS)
        {
            fprintf(stderr, "%s: DIFF %s: ", differential->command, path);
            paths_differential_print_status(candidate->name, statuses[r]);
            paths_differential_print_status(", with --no-direct it", statuses[0]);
            fprintf(stderr, "\n");
            // Each run's line where the outputs part.
            uint64_t common = 0;
            while (common < lengths[r] && common < lengths[0] && outputs[r][common] == outputs[0][common])
            {
                common += 1u;
            }
            while (common > 0 && outputs[r][common - 1u] != '\n')
            {
                common -= 1u;
            }
            const uint32_t sides[2] = { r, 0 };
            const char* const labels[2] = { candidate->option != NULL ? candidate->option : "    default", "--no-direct" };
            for (uint32_t side = 0; side < 2u; side += 1u)
            {
                const uint32_t s = sides[side];
                uint64_t end = common;
                while (end < lengths[s] && end - common < 200u && outputs[s][end] != '\n')
                {
                    end += 1u;
                }
                fprintf(stderr, "    %s| %.*s%s\n", labels[side], (int)(end - common), outputs[s] + common, end < lengths[s] ? "" : " <end of output>");
            }
            candidate->reported += 1u;
        }
    }
    if (!read)
    {
        fprintf(stderr, "%s: %s: a run's output couldn't be read\n", differential->command, path);
    }
    for (uint32_t r = 0; r < runs; r += 1u)
    {
        free(outputs[r]);
        free(logs[r]);
        unlink(capture[r]);
        unlink(object[r]);
        unlink(bails[r]);
    }
    return read;
}

// Reads OPTION's value: a decimal number alone. False, said on stderr, otherwise.
static bool paths_differential_number(const char* command, const char* option, const char* text, uint32_t* value)
{
    char* end = NULL;
    errno = 0;
    const unsigned long long number = text[0] >= '0' && text[0] <= '9' ? strtoull(text, &end, 10) : ULLONG_MAX;
    const bool ok = errno == 0 && end != NULL && *end == 0 && number <= UINT32_MAX;
    *value = ok ? (uint32_t)number : 0;
    if (!ok)
    {
        fprintf(stderr, "%s: --differential's %s takes a number, not %s\n", command, option, text);
    }
    return ok;
}

int c_paths_differential(const char* command, int argc, char** argv)
{
    uint32_t jobs = 0;
    uint32_t direct_floor = 0;
    uint32_t tape_ceiling = 0;
    uint32_t tape_floor = 0;
    bool direct = false;
    bool tape_ceiled = false;
    bool tape_floored = false;
    const char* list_path = NULL;
    uint32_t roots = 0;
    char** files = NULL;
    uint32_t file_count = 0;
    uint32_t file_capacity = 0;
    PathsDifferential differential = { .command = command };
    bool ok = true;
    for (int i = 0; ok && i < argc; i += 1)
    {
        const bool valued = i + 1 < argc;
        if (strcmp(argv[i], "--") == 0)
        {
            for (int k = i + 1; ok && k < argc; k += 1)
            {
                ok = differential.option_count < BUSTER_PATHS_DIFFERENTIAL_OPTIONS;
                if (ok)
                {
                    differential.options[differential.option_count] = argv[k];
                    differential.option_count += 1u;
                }
                else
                {
                    fprintf(stderr, "%s: --differential takes at most %u options after --\n", command, BUSTER_PATHS_DIFFERENTIAL_OPTIONS);
                }
            }
            i = argc;
        }
        else if (valued && strcmp(argv[i], "--jobs") == 0)
        {
            ok = paths_differential_number(command, "--jobs", argv[i + 1], &jobs);
            i += 1;
        }
        else if (valued && strcmp(argv[i], "--direct-floor") == 0)
        {
            ok = paths_differential_number(command, "--direct-floor", argv[i + 1], &direct_floor);
            direct = true;
            i += 1;
        }
        else if (valued && strcmp(argv[i], "--tape-ceiling") == 0)
        {
            ok = paths_differential_number(command, "--tape-ceiling", argv[i + 1], &tape_ceiling);
            tape_ceiled = true;
            i += 1;
        }
        else if (valued && strcmp(argv[i], "--tape-floor") == 0)
        {
            ok = paths_differential_number(command, "--tape-floor", argv[i + 1], &tape_floor);
            tape_floored = true;
            i += 1;
        }
        else if (valued && strcmp(argv[i], "--list") == 0)
        {
            list_path = argv[i + 1];
            i += 1;
        }
        else if (argv[i][0] == '-')
        {
            fprintf(stderr, "%s: --differential takes --jobs N, --direct-floor N, --tape-ceiling N, --tape-floor N, --list FILE, directories and -- OPTION..., not %s\n",
                    command, argv[i]);
            ok = false;
        }
        else
        {
            ok = paths_differential_collect(command, argv[i], &files, &file_count, &file_capacity);
            roots += 1u;
        }
    }
    const bool tape = tape_ceiled || tape_floored;
    // test-direct's own: its differential with no option is the default compile's, with no floor (#3577).
    direct = direct || (!tape && strcmp(command, "test-direct") == 0);
    if (ok && (roots == 0 || file_count == 0))
    {
        fprintf(stderr, "%s: --differential found no C file to compare\n", command);
        ok = false;
    }
    if (ok && !direct && !tape)
    {
        fprintf(stderr, "%s: --differential needs a path to compare: --direct-floor N, or --tape-ceiling N and --tape-floor N\n", command);
        ok = false;
    }
    if (ok && tape && !(tape_ceiled && tape_floored))
    {
        fprintf(stderr, "%s: --differential holds the tape path by both --tape-ceiling N and --tape-floor N\n", command);
        ok = false;
    }
    differential.paths[0] = (PathsDifferentialPath){ .name = "with --no-direct it", .option = "--no-direct" };
    differential.path_count = 1u;
    uint32_t direct_index = UINT32_MAX;
    uint32_t tape_index = UINT32_MAX;
    if (direct)
    {
        direct_index = differential.path_count;
        differential.paths[differential.path_count] = (PathsDifferentialPath){ .name = "by default it", .bails = "BUSTER_TEST_DIRECT_BAILS" };
        differential.path_count += 1u;
    }
    if (tape)
    {
        tape_index = differential.path_count;
        differential.paths[differential.path_count] = (PathsDifferentialPath){ .name = "with --tape it", .option = "--tape", .bails = "BUSTER_TEST_TAPE_BAILS" };
        differential.path_count += 1u;
    }
    if (jobs == 0)
    {
        const char* cores = getenv("CORES");
        const long online = sysconf(_SC_NPROCESSORS_ONLN);
        jobs = cores != NULL && cores[0] != 0 ? (uint32_t)strtoul(cores, NULL, 10) : (uint32_t)(online > 0 ? online : 1);
        jobs = jobs == 0 ? 1u : jobs;
    }
    if (ok && list_path != NULL)
    {
        differential.list = fopen(list_path, "w");
        ok = differential.list != NULL;
        if (!ok)
        {
            fprintf(stderr, "%s: %s: %s\n", command, list_path, strerror(errno));
        }
    }
    char self[4096];
    const ssize_t self_length = readlink("/proc/self/exe", self, sizeof(self) - 1u);
    ok = ok && self_length > 0 && (size_t)self_length < sizeof(self) - 1u;
    self[self_length > 0 && (size_t)self_length < sizeof(self) ? self_length : 0] = 0;
    const char* temporary = getenv("TMPDIR");
    char work[512];
    snprintf(work, sizeof(work), "%s/buster-paths-differential.XXXXXX", temporary != NULL && temporary[0] != 0 ? temporary : "/tmp");
    const bool made = ok && mkdtemp(work) != NULL;
    ok = made;
    if (file_count > 1u)
    {
        qsort(files, file_count, sizeof(char*), paths_differential_order);
    }
    differential.work = work;
    differential.self = self;
    differential.files = files;

    // Each file's runs in JOBS workers (paths_differential_work), one run at a time each; run R is file R / RUNS's. A
    // file's comparison follows its last run's result. A worker that ends while it runs a run gives that run its wait
    // status, and another worker takes its place. A write to a worker that ended fails rather than stop this process
    // (SIGPIPE ignored while the runs last).
    const uint32_t per_file = differential.path_count;
    const uint32_t run_count = per_file * file_count;
    jobs = jobs < run_count ? jobs : run_count;
    PathsDifferentialWorker* workers = calloc(jobs + 1u, sizeof(PathsDifferentialWorker));
    struct pollfd* polls = calloc(jobs + 1u, sizeof(struct pollfd));
    int* statuses = calloc(run_count + 1u, sizeof(int));
    uint8_t* ended = calloc(file_count + 1u, 1);
    ok = ok && workers != NULL && polls != NULL && statuses != NULL && ended != NULL;
    struct sigaction ignore = { .sa_handler = SIG_IGN };
    struct sigaction pipe_action;
    const bool ignored = sigaction(SIGPIPE, &ignore, &pipe_action) == 0;
    ok = ok && ignored;
    uint32_t next = 0;
    uint32_t live = 0;
    for (uint32_t w = 0; ok && w < jobs; w += 1u)
    {
        ok = paths_differential_fork(workers + w, workers, jobs, &differential) && paths_differential_give(workers + w, &next, run_count);
        live += (uint32_t)(workers[w].pid > 0);
    }
    while (live > 0)
    {
        for (uint32_t w = 0; w < jobs; w += 1u)
        {
            polls[w] = (struct pollfd){ .fd = workers[w].pid > 0 ? workers[w].results : -1, .events = POLLIN };
        }
        const int ready = poll(polls, jobs, -1);
        if (ready < 0 && errno != EINTR)
        {
            // The workers can't be followed: each is stopped, and ends the run with its status.
            fprintf(stderr, "%s: poll: %s\n", command, strerror(errno));
            ok = false;
            for (uint32_t w = 0; w < jobs; w += 1u)
            {
                if (workers[w].pid > 0)
                {
                    kill(workers[w].pid, SIGKILL);
                    waitpid(workers[w].pid, NULL, 0);
                    workers[w].pid = 0;
                    live -= 1u;
                }
            }
        }
        for (uint32_t w = 0; ready > 0 && w < jobs; w += 1u)
        {
            PathsDifferentialWorker* worker = workers + w;
            uint32_t result[2] = { 0, 0 };
            const ssize_t got = worker->pid > 0 && (polls[w].revents & (POLLIN | POLLHUP | POLLERR)) != 0 ? read(worker->results, result, sizeof(result)) : -2;
            uint32_t run = UINT32_MAX;
            int status = 0;
            if (got == (ssize_t)sizeof(result))
            {
                ok = ok && result[0] == worker->run;
                run = worker->run;
                status = (int)result[1];
                worker->run = UINT32_MAX;
                ok = paths_differential_give(worker, &next, run_count) && ok;
            }
            else if (got != -2)
            {
                // A short or failed read is no worker's result: it is stopped.
                if (got != 0)
                {
                    kill(worker->pid, SIGKILL);
                    ok = false;
                }
                // The worker ended: its run, if it had one, ends with the worker's status, and another worker takes the
                // runs left.
                int worker_status = 0;
                const pid_t reaped = waitpid(worker->pid, &worker_status, 0);
                ok = ok && reaped == worker->pid && got == 0;
                run = worker->run;
                status = worker_status;
                close(worker->results);
                if (worker->runs >= 0)
                {
                    close(worker->runs);
                }
                *worker = (PathsDifferentialWorker){ .runs = -1, .results = -1, .run = UINT32_MAX };
                live -= 1u;
                if (ok && next < run_count)
                {
                    ok = paths_differential_fork(worker, workers, jobs, &differential) && paths_differential_give(worker, &next, run_count);
                    live += (uint32_t)(worker->pid > 0);
                }
            }
            if (run != UINT32_MAX)
            {
                const uint32_t file = run / per_file;
                statuses[run] = status;
                ended[file] += 1u;
                if (ended[file] == per_file)
                {
                    ok = paths_differential_compare(&differential, file, statuses + per_file * file) && ok;
                }
            }
        }
        // Past a failure, the runs given out end and no more are given: each live worker's runs close.
        for (uint32_t w = 0; !ok && w < jobs; w += 1u)
        {
            if (workers[w].runs >= 0)
            {
                close(workers[w].runs);
                workers[w].runs = -1;
            }
        }
        next = ok ? next : run_count;
    }
    if (ignored)
    {
        sigaction(SIGPIPE, &pipe_action, NULL);
    }
    ok = ok && next == run_count;
    free(workers);
    free(polls);
    if (made)
    {
        rmdir(work);
    }
    if (differential.list != NULL)
    {
        ok = fclose(differential.list) == 0 && ok;
    }
    bool held = ok;
    if (ok && direct)
    {
        const PathsDifferentialPath* const path = &differential.paths[direct_index];
        if (path->differ > 0)
        {
            printf("%s: %u of %u C files differ by default from --no-direct (FAILED)\n", command, path->differ, file_count);
        }
        else
        {
            printf("%s: %u C files: by default each exits and prints as with --no-direct; the direct path compiled %u of them itself\n", command, file_count,
                   path->written);
        }
        if (path->written < direct_floor)
        {
            printf("%s: the direct path compiled %u of the files, fewer than --direct-floor %u (FAILED)\n", command, path->written, direct_floor);
        }
        held = held && path->differ == 0 && path->written >= direct_floor;
    }
    if (ok && tape)
    {
        const PathsDifferentialPath* const path = &differential.paths[tape_index];
        printf("%s: %u C files: the tape path wrote %u of them itself, %u of those with the full pipeline's silent output; %u differ with --tape from --no-direct\n",
               command, file_count, path->written, path->written_same, path->differ);
        if (path->differ > tape_ceiling)
        {
            printf("%s: %u files differ with --tape from --no-direct, more than --tape-ceiling %u (FAILED): a unit the tape path writes must print what the full pipeline prints, "
                   "and one it can't tell leaves to the full pipeline\n",
                   command, path->differ, tape_ceiling);
        }
        else if (path->differ < tape_ceiling)
        {
            printf("%s: --tape-ceiling %u can come down to %u\n", command, tape_ceiling, path->differ);
        }
        if (path->written_same < tape_floor)
        {
            printf("%s: the tape path wrote %u files with the full pipeline's silent output, fewer than --tape-floor %u (FAILED)\n", command, path->written_same, tape_floor);
        }
        else if (path->written_same > tape_floor)
        {
            printf("%s: --tape-floor %u can go up to %u\n", command, tape_floor, path->written_same);
        }
        held = held && path->differ <= tape_ceiling && path->written_same >= tape_floor;
    }
    for (uint32_t i = 0; i < file_count; i += 1u)
    {
        free(files[i]);
    }
    free(files);
    free(statuses);
    free(ended);
    return held ? 0 : 1;
}
