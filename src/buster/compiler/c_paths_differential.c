// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The paths' differential (#3577, #3818): every C file under some directories compiled with -c by this executable, by
// the full pipeline alone (--no-tape), by default (the tape path, behind it the full pipeline: #3820) and by
// --tape-pipe (the tape path with its front on a thread of its own, #3743), in worker processes of the run's (#2658).
// The default run differs from the full pipeline's where the two exit otherwise or print other bytes, standard output
// and errors together. The piped run must be the default run's: the same exit, bytes printed and reason for leaving
// the path (its bail log), and, where the default run wrote the object itself, the same object, byte for byte; each
// piped compile says whether it piped (BUSTER_TEST_TAPE_PIPED), and the summary counts the written objects that did.
// BUSTER_TEST_PIPE_FAULT, for the inventory's negative case, names a macro the piped runs alone define (-D). Part of
// c_tape.c's unit, through c_tape_test.c: `test-tape --differential` (c_paths_differential).
//
//   --tape-ceiling N        at most N files may differ
//   --tape-floor N          and the tape path must write N of them itself printing what the full pipeline prints
//   --jobs N                worker processes (CORES, or the CPUs online, by default)
//   --list FILE             each file's verdict by each path, a line each: by default `differs`, `writes` (the path
//                           wrote it and printed what the full pipeline prints) or `leaves`; with --tape-pipe
//                           `differs` (not the default compile), `piped`, `unpiped` or `clocked`; the path's name and
//                           the file's
//   -- OPTION...            options of every compile, before -c: a run's environment, such as the frozen corpus's
//                           predefines and headers, which make its counts the same on every host
//
// `test-tape --assembly` (#3817's step 2, c_paths_assembly) runs the same files and options by -c and -S, both by
// default, and holds -S's text of each unit the tape path writes to its -c object: an assembler's object of the text
// (`--assembler PATH`, clang by default, run in the worker after -S) must be the -c object (tape_assembly_same,
// c_tape_assembly_test.c). There --tape-ceiling bounds the units whose text differs, --tape-floor the units whose text
// held, and --leave-ceiling N (0 by default) the units whose -c object is the path's but whose -S its writer leaves to
// the full pipeline (c_tape_assembly.c's refusals: a local symbol named as a global one it refers to, say).
//
// docs/commands/tape.md and docs/commands/driver.md say what the rows of the correctness inventory hold.

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/wait.h>

extern char** environ;

#define BUSTER_PATHS_DIFFERENTIAL_CAPTURE_BYTES (UINT64_C(64) << 20)
#define BUSTER_PATHS_DIFFERENTIAL_REPORTS 20u
#define BUSTER_PATHS_DIFFERENTIAL_OPTIONS 32u
// The runs of a file: the full pipeline's first, then the default compile's, then the piped one's.
#define BUSTER_PATHS_DIFFERENTIAL_RUNS 3u
#define BUSTER_PATHS_DIFFERENTIAL_PIPED 2u

int main_source_command_pooled(int argc, char** argv);

// A run of each file: the option that selects its path (none: the default compile), the variables that name its bail
// log and its pipe's log (where it has them), the action (NULL: -c; --assembly's -S, whose text the assembler then
// assembles), and what its comparisons count. The default run's are against the full pipeline's run; the piped run's
// against the default run's: the files where it isn't that run (`unlike`), the objects the default run wrote itself
// that it wrote again (`written`), those whose compile piped (`written_piped`) and those not compared because their
// clocks differed (`clocked`).
typedef struct PathsDifferentialPath PathsDifferentialPath;
struct PathsDifferentialPath
{
    const char* name;
    const char* option;
    const char* bails;
    const char* piped;
    const char* action;
    bool assemble;
    uint32_t differ;
    uint32_t written;
    uint32_t written_same;
    uint32_t reported;
    uint32_t unlike;
    uint32_t written_piped;
    uint32_t clocked;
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
    // BUSTER_TEST_PIPE_FAULT's option, the piped runs' alone, or null.
    char* fault;
    FILE* list;
    // --assembly's: the assembler, the units the tape path wrote with -c, and those of them whose -S it left.
    const char* assembler;
    bool assembly;
    uint32_t tape_written;
    uint32_t assembly_left;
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

// The work directory's four files of run RUN: its standard output and errors, its object, its bail log, its pipe's log.
static void paths_differential_names(const char* work, uint32_t run, char* capture, char* object, char* bails, char* piped, size_t capacity)
{
    snprintf(capture, capacity, "%s/%u.txt", work, run);
    snprintf(object, capacity, "%s/%u.o", work, run);
    snprintf(bails, capacity, "%s/%u.bails", work, run);
    snprintf(piped, capacity, "%s/%u.piped", work, run);
}

// An -S run's two more (--assembly): its text, and the assembler's object of it.
static void paths_differential_text_names(const char* work, uint32_t run, char* text, char* assembled, size_t capacity)
{
    snprintf(text, capacity, "%s/%u.s", work, run);
    snprintf(assembled, capacity, "%s/%u.s.o", work, run);
}

// The assembler's object of TEXT, ASSEMBLED, by `ASSEMBLER -c TEXT -o ASSEMBLED` in a child whose standard output and
// errors are this process's: its wait status.
static int paths_differential_assemble(const char* assembler, const char* text, const char* assembled)
{
    char* const arguments[] = { (char*)assembler, (char*)"-c", (char*)text, (char*)"-o", (char*)assembled, NULL };
    pid_t child = 0;
    int status = W_EXITCODE(127, 0);
    fflush(NULL);
    if (posix_spawnp(&child, assembler, NULL, NULL, arguments, environ) == 0)
    {
        while (waitpid(child, &status, 0) < 0 && errno == EINTR)
        {
        }
    }
    return status;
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
// (BUSTER_NO_TAPE, SOURCE_DATE_EPOCH, BUSTER_TAPE_PIPE) or name a log but the run's own path's, naming the run's logs.
// A run's status is a child's that exited with the command's: the compile's exit status, or, where it ends the process
// (exit, a signal, a sanitizer's report), the worker's.
static __attribute__((noreturn)) void paths_differential_work(int input, int output, const PathsDifferential* differential)
{
    const int null_input = open("/dev/null", O_RDONLY | O_CLOEXEC);
    const struct rlimit core = { 0 };
    const bool started = null_input >= 0 && dup2(null_input, 0) == 0 && setrlimit(RLIMIT_CORE, &core) == 0 && unsetenv("BUSTER_NO_TAPE") == 0 &&
                         unsetenv("SOURCE_DATE_EPOCH") == 0 && unsetenv("BUSTER_TEST_TAPE_BAILS") == 0 && unsetenv("BUSTER_TAPE_PIPE") == 0 &&
                         unsetenv("BUSTER_TEST_TAPE_PIPED") == 0;
    const int saved_output = dup(1);
    const int saved_errors = dup(2);
    uint32_t run = 0;
    bool working = started && saved_output >= 0 && saved_errors >= 0;
    while (working && read(input, &run, sizeof(run)) == (ssize_t)sizeof(run))
    {
        char capture[512];
        char object[512];
        char bails[512];
        char piped[512];
        char text[512];
        char assembled[512];
        paths_differential_names(differential->work, run, capture, object, bails, piped, sizeof(capture));
        paths_differential_text_names(differential->work, run, text, assembled, sizeof(text));
        const PathsDifferentialPath* path = &differential->paths[run % differential->path_count];
        const int captured = open(capture, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        struct rusage usage = { 0 };
        struct rlimit cpu = { 0 };
        const bool limited = getrusage(RUSAGE_SELF, &usage) == 0 && getrlimit(RLIMIT_CPU, &cpu) == 0;
        const rlim_t taken = (rlim_t)usage.ru_utime.tv_sec + (rlim_t)usage.ru_stime.tv_sec + 1u;
        cpu.rlim_cur = cpu.rlim_max == RLIM_INFINITY || taken + 120u < cpu.rlim_max ? taken + 120u : cpu.rlim_max;
        const bool named = (path->bails == NULL || setenv(path->bails, bails, 1) == 0) && (path->piped == NULL || setenv(path->piped, piped, 1) == 0);
        // The arguments: this executable, the path's option, the differential's options, the piped run's fault (where
        // BUSTER_TEST_PIPE_FAULT names one), -c FILE -o OBJECT (or -S FILE -o TEXT).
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
        if (path->piped != NULL && differential->fault != NULL)
        {
            arguments[count++] = differential->fault;
        }
        arguments[count++] = (char*)(path->action != NULL ? path->action : "-c");
        arguments[count++] = differential->files[run / differential->path_count];
        arguments[count++] = (char*)"-o";
        arguments[count++] = path->assemble ? text : object;
        arguments[count] = NULL;
        fflush(NULL);
        const bool ready = captured >= 0 && limited && named && setrlimit(RLIMIT_CPU, &cpu) == 0 && dup2(captured, 1) == 1 && dup2(captured, 2) == 2;
        int status = W_EXITCODE(127, 0);
        if (ready)
        {
            const int code = main_source_command_pooled(count, arguments);
            status = W_EXITCODE(code & 0xff, 0);
            // -S's text assembled (--assembly), its output in the run's capture: a failure is the run's status.
            const int assembled_status = code == 0 && path->assemble ? paths_differential_assemble(differential->assembler, text, assembled) : 0;
            status = assembled_status != 0 ? assembled_status : status;
        }
        fflush(NULL);
        working = dup2(saved_output, 1) == 1 && dup2(saved_errors, 2) == 2 && (path->bails == NULL || unsetenv(path->bails) == 0) &&
                  (path->piped == NULL || unsetenv(path->piped) == 0);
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

// Prints, for a DIFF line, each of two runs' line where their outputs part (A's and B's, labelled), at most 200 bytes
// of each.
static void paths_differential_print_parting(char* const* outputs, const uint64_t* lengths, uint32_t a, uint32_t b, const char* label_a, const char* label_b)
{
    uint64_t common = 0;
    while (common < lengths[a] && common < lengths[b] && outputs[a][common] == outputs[b][common])
    {
        common += 1u;
    }
    while (common > 0 && outputs[a][common - 1u] != '\n')
    {
        common -= 1u;
    }
    const uint32_t sides[2] = { a, b };
    const char* const labels[2] = { label_a, label_b };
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
}

// The most distinct strings of a compile's clock paths_differential_stamps keeps.
#define BUSTER_PATHS_DIFFERENTIAL_STAMPS 8u

static inline bool paths_differential_digit(char c)
{
    return c >= '0' && c <= '9';
}

// The strings a compile's clock leaves in an object's LENGTH bytes, __TIME__'s ("hh:mm:ss") and __DATE__'s ("Mmm dd
// yyyy"), each distinct one once, into STAMPS. Returns how many: one more than BUSTER_PATHS_DIFFERENTIAL_STAMPS where
// there are more. (A byte at a time: it reads only the objects that differ.)
static uint32_t paths_differential_stamps(const char* bytes, uint64_t length, char stamps[BUSTER_PATHS_DIFFERENTIAL_STAMPS][12])
{
    uint32_t count = 0;
    for (uint64_t i = 0; i + 11u <= length && count <= BUSTER_PATHS_DIFFERENTIAL_STAMPS; i += 1u)
    {
        const char* const c = bytes + i;
        const bool time = paths_differential_digit(c[0]) && paths_differential_digit(c[1]) && c[2] == ':' && paths_differential_digit(c[3]) &&
                          paths_differential_digit(c[4]) && c[5] == ':' && paths_differential_digit(c[6]) && paths_differential_digit(c[7]);
        const bool date = c[0] >= 'A' && c[0] <= 'Z' && c[1] >= 'a' && c[1] <= 'z' && c[2] >= 'a' && c[2] <= 'z' && c[3] == ' ' &&
                          (c[4] == ' ' || paths_differential_digit(c[4])) && paths_differential_digit(c[5]) && c[6] == ' ' && paths_differential_digit(c[7]) &&
                          paths_differential_digit(c[8]) && paths_differential_digit(c[9]) && paths_differential_digit(c[10]);
        char stamp[12] = { 0 };
        memcpy(stamp, c, time ? 8u : date ? 11u : 0u);
        bool known = !time && !date;
        for (uint32_t k = 0; !known && k < count; k += 1u)
        {
            known = memcmp(stamps[k], stamp, sizeof(stamp)) == 0;
        }
        if (!known && count < BUSTER_PATHS_DIFFERENTIAL_STAMPS)
        {
            memcpy(stamps[count], stamp, sizeof(stamp));
        }
        count += (uint32_t)!known;
    }
    return count;
}

// Whether two objects' compiles read the same clock: the same strings of it in both.
static bool paths_differential_same_clock(const char* a, uint64_t a_length, const char* b, uint64_t b_length)
{
    char first[BUSTER_PATHS_DIFFERENTIAL_STAMPS][12];
    char second[BUSTER_PATHS_DIFFERENTIAL_STAMPS][12];
    const uint32_t count = paths_differential_stamps(a, a_length, first);
    bool same = count <= BUSTER_PATHS_DIFFERENTIAL_STAMPS && paths_differential_stamps(b, b_length, second) == count;
    for (uint32_t i = 0; same && i < count; i += 1u)
    {
        bool found = false;
        for (uint32_t k = 0; k < count; k += 1u)
        {
            found = found || memcmp(first[i], second[k], sizeof(first[i])) == 0;
        }
        same = found;
    }
    return same;
}

// The generator's windows a piped compile's log (BUSTER_TEST_TAPE_PIPED's lines, c_checker_driver.c) says it took
// through the pipe: in place, behind kept tokens and as copies, each line's. 0 where it ran on one thread.
static uint64_t paths_differential_windows(const char* log)
{
    uint64_t windows = 0;
    const char* line = log;
    while (line != NULL && *line != 0)
    {
        char* end = NULL;
        for (uint32_t i = 0; i < 3u; i += 1u)
        {
            windows += strtoull(line, &end, 10);
            line = end != NULL && *end == '\t' ? end + 1 : end;
        }
        line = strchr(line, '\n');
        line = line != NULL ? line + 1 : NULL;
    }
    return windows;
}

// Compares file FILE's runs (their wait statuses STATUSES, the full pipeline's first) and removes their files. The
// default compile against the full pipeline: whether it exited as the full pipeline did and printed the same bytes,
// and whether it wrote the object itself (a bail log that names nothing, exit status 0). The piped compile, where the
// differential has it, against the default compile: the same exit, bytes printed and bail log, and, where the default
// compile wrote the object itself, the same object, byte for byte (but for two objects whose clocks differ, __TIME__'s
// or __DATE__'s, which aren't compared); its log says whether it piped. A path's first
// BUSTER_PATHS_DIFFERENTIAL_REPORTS differences print each run's first line that differs. False where a run's files
// can't be read.
static bool paths_differential_compare(PathsDifferential* differential, uint32_t file, const int* statuses)
{
    const uint32_t runs = differential->path_count;
    const char* path = differential->files[file];
    char capture[BUSTER_PATHS_DIFFERENTIAL_RUNS][512];
    char object[BUSTER_PATHS_DIFFERENTIAL_RUNS][512];
    char bails[BUSTER_PATHS_DIFFERENTIAL_RUNS][512];
    char piped[BUSTER_PATHS_DIFFERENTIAL_RUNS][512];
    char* outputs[BUSTER_PATHS_DIFFERENTIAL_RUNS] = { 0 };
    char* logs[BUSTER_PATHS_DIFFERENTIAL_RUNS] = { 0 };
    uint64_t lengths[BUSTER_PATHS_DIFFERENTIAL_RUNS] = { 0 };
    uint64_t log_lengths[BUSTER_PATHS_DIFFERENTIAL_RUNS] = { 0 };
    bool read = true;
    for (uint32_t r = 0; r < runs; r += 1u)
    {
        paths_differential_names(differential->work, file * runs + r, capture[r], object[r], bails[r], piped[r], sizeof(capture[r]));
        outputs[r] = paths_differential_read(capture[r], &lengths[r]);
        logs[r] = paths_differential_read(bails[r], &log_lengths[r]);
        read = read && outputs[r] != NULL && logs[r] != NULL;
    }
    const uint32_t base = 1u;
    PathsDifferentialPath* const candidate = &differential->paths[base];
    const bool same = read && statuses[base] == statuses[0] && lengths[base] == lengths[0] && memcmp(outputs[base], outputs[0], lengths[0]) == 0;
    const bool written = read && WIFEXITED(statuses[base]) && WEXITSTATUS(statuses[base]) == 0 && log_lengths[base] == 0;
    if (read)
    {
        candidate->differ += (uint32_t)!same;
        candidate->written += (uint32_t)written;
        candidate->written_same += (uint32_t)(written && same);
        if (differential->list != NULL)
        {
            fprintf(differential->list, "%s\t%s\t%s\n", !same ? "differs" : (written ? "writes" : "leaves"), candidate->name, path);
        }
    }
    if (read && !same && candidate->reported < BUSTER_PATHS_DIFFERENTIAL_REPORTS)
    {
        fprintf(stderr, "%s: DIFF %s: ", differential->command, path);
        paths_differential_print_status(candidate->name, statuses[base]);
        paths_differential_print_status(", with --no-tape it", statuses[0]);
        fprintf(stderr, "\n");
        paths_differential_print_parting(outputs, lengths, base, 0, "  default", "--no-tape");
        candidate->reported += 1u;
    }
    if (read && runs > BUSTER_PATHS_DIFFERENTIAL_PIPED)
    {
        const uint32_t p = BUSTER_PATHS_DIFFERENTIAL_PIPED;
        PathsDifferentialPath* const pipe = &differential->paths[p];
        uint64_t piped_length = 0;
        char* const piped_log = paths_differential_read(piped[p], &piped_length);
        const uint64_t windows = paths_differential_windows(piped_log);
        free(piped_log);
        const bool exited = statuses[p] == statuses[base];
        const bool printed = lengths[p] == lengths[base] && memcmp(outputs[p], outputs[base], lengths[base]) == 0;
        const bool left = log_lengths[p] == log_lengths[base] && memcmp(logs[p], logs[base], log_lengths[base]) == 0;
        bool wrote = true;
        bool clocked = false;
        if (written)
        {
            uint64_t object_lengths[2] = { 0 };
            char* const objects[2] = { paths_differential_read(object[base], &object_lengths[0]), paths_differential_read(object[p], &object_lengths[1]) };
            wrote = objects[0] != NULL && objects[1] != NULL && object_lengths[0] != 0 && object_lengths[0] == object_lengths[1] &&
                    memcmp(objects[0], objects[1], object_lengths[0]) == 0;
            clocked = !wrote && objects[0] != NULL && objects[1] != NULL &&
                      !paths_differential_same_clock(objects[0], object_lengths[0], objects[1], object_lengths[1]);
            free(objects[0]);
            free(objects[1]);
        }
        const bool alike = exited && printed && left && (wrote || clocked);
        pipe->unlike += (uint32_t)!alike;
        pipe->written += (uint32_t)(written && alike && !clocked);
        pipe->written_piped += (uint32_t)(written && alike && !clocked && windows != 0);
        pipe->clocked += (uint32_t)clocked;
        if (differential->list != NULL)
        {
            fprintf(differential->list, "%s\t%s\t%s\n", !alike ? "differs" : (clocked ? "clocked" : (windows != 0 ? "piped" : "unpiped")), pipe->name, path);
        }
        if (!alike && pipe->reported < BUSTER_PATHS_DIFFERENTIAL_REPORTS)
        {
            // What of the piped run isn't the default run's.
            char unlike[96];
            snprintf(unlike, sizeof(unlike), "%s%s%s%s", exited ? "" : ", its exit", printed ? "" : ", its output", left ? "" : ", its bail log",
                     wrote ? "" : ", its object");
            fprintf(stderr, "%s: DIFF %s: --tape-pipe isn't the default compile: %s (%llu window%s piped)", differential->command, path, unlike + 2,
                    (unsigned long long)windows, windows == 1u ? "" : "s");
            paths_differential_print_status(", by default it", statuses[base]);
            paths_differential_print_status(", with --tape-pipe it", statuses[p]);
            fprintf(stderr, "\n");
            if (!printed)
            {
                paths_differential_print_parting(outputs, lengths, p, base, "--tape-pipe", "    default");
            }
            pipe->reported += 1u;
        }
        unlink(piped[p]);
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

// --assembly's comparison of file FILE's runs (their wait statuses STATUSES, -c's first, then -S's), and the removal of
// their files: where the tape path wrote -c's object (a bail log that names nothing, exit status 0; what it printed
// is its reporting variant's warnings, #4403), -S must have printed its text by the path too, saying what -c said and
// no more, and the assembler's object of the text must be that object
// (tape_assembly_same). Such units count in `tape_written`, those whose text held in the -S path's `written_same`, the
// others in its `differ`; the first BUSTER_PATHS_DIFFERENTIAL_REPORTS of those say why. False where a run's files can't
// be read.
static bool paths_assembly_compare(PathsDifferential* differential, uint32_t file, const int* statuses)
{
    const char* path = differential->files[file];
    char capture[2][512];
    char object[2][512];
    char bails[2][512];
    char piped[2][512];
    char text[2][512];
    char assembled[2][512];
    char* outputs[2] = { 0 };
    char* logs[2] = { 0 };
    uint64_t lengths[2] = { 0 };
    uint64_t log_lengths[2] = { 0 };
    bool read = true;
    for (uint32_t r = 0; r < 2u; r += 1u)
    {
        paths_differential_names(differential->work, file * 2u + r, capture[r], object[r], bails[r], piped[r], sizeof(capture[r]));
        paths_differential_text_names(differential->work, file * 2u + r, text[r], assembled[r], sizeof(text[r]));
        outputs[r] = paths_differential_read(capture[r], &lengths[r]);
        logs[r] = paths_differential_read(bails[r], &log_lengths[r]);
        read = read && outputs[r] != NULL && logs[r] != NULL;
    }
    PathsDifferentialPath* const printer = &differential->paths[1];
    const bool written = read && WIFEXITED(statuses[0]) && WEXITSTATUS(statuses[0]) == 0 && log_lengths[0] == 0;
    char why[1024] = "";
    bool held = false;
    bool left = false;
    if (written)
    {
        differential->tape_written += 1u;
        const bool printed = WIFEXITED(statuses[1]) && WEXITSTATUS(statuses[1]) == 0 && log_lengths[1] == 0 && lengths[1] == lengths[0] &&
                             memcmp(outputs[1], outputs[0], lengths[0]) == 0;
        left = !printed && log_lengths[1] != 0;
        if (left)
        {
            const char* line_end = memchr(logs[1], '\n', log_lengths[1]);
            const int line = (int)(line_end != NULL ? (uint64_t)(line_end - logs[1]) : log_lengths[1]);
            snprintf(why, sizeof(why), "-S left the unit to the full pipeline: %.*s", line, logs[1]);
        }
        else if (!printed)
        {
            const char* line_end = memchr(outputs[1], '\n', lengths[1]);
            const int line = (int)(line_end != NULL ? (uint64_t)(line_end - outputs[1]) : lengths[1]);
            snprintf(why, sizeof(why), "-S and its assembly ended with wait status %d%s%.*s", statuses[1], line != 0 ? ", printing: " : "", line, outputs[1]);
        }
        else
        {
            uint64_t object_length = 0;
            uint64_t assembled_length = 0;
            char* object_bytes = paths_differential_read(object[0], &object_length);
            char* assembled_bytes = paths_differential_read(assembled[1], &assembled_length);
            read = object_bytes != NULL && assembled_bytes != NULL;
            held = read && tape_assembly_same((const uint8_t*)object_bytes, object_length, (const uint8_t*)assembled_bytes, assembled_length, why, sizeof(why));
            free(object_bytes);
            free(assembled_bytes);
        }
    }
    printer->written_same += (uint32_t)held;
    printer->differ += (uint32_t)(written && !held && !left);
    differential->assembly_left += (uint32_t)left;
    if (differential->list != NULL && read)
    {
        fprintf(differential->list, "%s\t%s\n", !written ? "leaves" : held ? "holds" : left ? "-S leaves" : "differs", path);
    }
    if (written && !held && read && printer->reported < BUSTER_PATHS_DIFFERENTIAL_REPORTS)
    {
        fprintf(stderr, "%s: %s %s: %s\n", differential->command, left ? "LEFT" : "DIFF", path, why);
        printer->reported += 1u;
    }
    if (!read)
    {
        fprintf(stderr, "%s: %s: a run's output couldn't be read\n", differential->command, path);
    }
    for (uint32_t r = 0; r < 2u; r += 1u)
    {
        free(outputs[r]);
        free(logs[r]);
        unlink(capture[r]);
        unlink(object[r]);
        unlink(bails[r]);
        unlink(text[r]);
        unlink(assembled[r]);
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

// The differential's run, or (ASSEMBLY) --assembly's.
static int c_paths_run(const char* command, int argc, char** argv, bool assembly)
{
    uint32_t jobs = 0;
    uint32_t tape_ceiling = 0;
    uint32_t tape_floor = 0;
    uint32_t leave_ceiling = 0;
    bool tape_ceiled = false;
    bool tape_floored = false;
    const char* list_path = NULL;
    uint32_t roots = 0;
    char** files = NULL;
    uint32_t file_count = 0;
    uint32_t file_capacity = 0;
    PathsDifferential differential = { .command = command, .assembly = assembly, .assembler = "clang" };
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
        else if (assembly && valued && strcmp(argv[i], "--assembler") == 0)
        {
            differential.assembler = argv[i + 1];
            i += 1;
        }
        else if (assembly && valued && strcmp(argv[i], "--leave-ceiling") == 0)
        {
            ok = paths_differential_number(command, "--leave-ceiling", argv[i + 1], &leave_ceiling);
            i += 1;
        }
        else if (argv[i][0] == '-')
        {
            fprintf(stderr, "%s: %s takes --jobs N, --tape-ceiling N, --tape-floor N, --list FILE,%s directories and -- OPTION..., not %s\n", command,
                    assembly ? "--assembly" : "--differential", assembly ? " --assembler PATH, --leave-ceiling N," : "", argv[i]);
            ok = false;
        }
        else
        {
            ok = paths_differential_collect(command, argv[i], &files, &file_count, &file_capacity);
            roots += 1u;
        }
    }
    if (ok && (roots == 0 || file_count == 0))
    {
        fprintf(stderr, "%s: %s found no C file to compare\n", command, assembly ? "--assembly" : "--differential");
        ok = false;
    }
    if (ok && !(tape_ceiled && tape_floored))
    {
        fprintf(stderr, "%s: %s holds the tape path by both --tape-ceiling N and --tape-floor N\n", command, assembly ? "--assembly" : "--differential");
        ok = false;
    }
    differential.paths[0] = (PathsDifferentialPath){ .name = "with --no-tape it", .option = "--no-tape" };
    differential.paths[1] = (PathsDifferentialPath){ .name = "by default it", .bails = "BUSTER_TEST_TAPE_BAILS" };
    differential.paths[2] = (PathsDifferentialPath){
        .name = "with --tape-pipe it",
        .option = "--tape-pipe",
        .bails = "BUSTER_TEST_TAPE_BAILS",
        .piped = "BUSTER_TEST_TAPE_PIPED",
    };
    differential.path_count = BUSTER_PATHS_DIFFERENTIAL_RUNS;
    // --assembly's two runs of a file: -c's and -S's.
    if (assembly)
    {
        differential.paths[0] = (PathsDifferentialPath){ .name = "-c", .bails = "BUSTER_TEST_TAPE_BAILS" };
        differential.paths[1] = (PathsDifferentialPath){ .name = "-S", .bails = "BUSTER_TEST_TAPE_BAILS", .action = "-S", .assemble = true };
        differential.path_count = 2u;
    }
    // The inventory's negative case of the piped run: a macro it alone defines, which a file of the case's tests.
    const char* const fault = getenv("BUSTER_TEST_PIPE_FAULT");
    char fault_option[256];
    if (fault != NULL && fault[0] != 0)
    {
        snprintf(fault_option, sizeof(fault_option), "-D%s", fault);
        differential.fault = fault_option;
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
                    ok = (assembly ? paths_assembly_compare(&differential, file, statuses + per_file * file) :
                                     paths_differential_compare(&differential, file, statuses + per_file * file)) &&
                         ok;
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
    if (ok && assembly)
    {
        const PathsDifferentialPath* const path = &differential.paths[1];
        printf("%s: %u C files: the tape path wrote %u of them with -c; -S's text of %u of those assembled by %s into their -c object, %u didn't, and -S left %u to the "
               "full pipeline\n",
               command, file_count, differential.tape_written, path->written_same, differential.assembler, path->differ, differential.assembly_left);
        if (path->differ > tape_ceiling)
        {
            printf("%s: %u units' -S text isn't their -c object, more than --tape-ceiling %u (FAILED)\n", command, path->differ, tape_ceiling);
        }
        else if (path->differ < tape_ceiling)
        {
            printf("%s: --tape-ceiling %u can come down to %u\n", command, tape_ceiling, path->differ);
        }
        if (path->written_same < tape_floor)
        {
            printf("%s: %u units' -S text held, fewer than --tape-floor %u (FAILED)\n", command, path->written_same, tape_floor);
        }
        else if (path->written_same > tape_floor)
        {
            printf("%s: --tape-floor %u can go up to %u\n", command, tape_floor, path->written_same);
        }
        if (differential.assembly_left > leave_ceiling)
        {
            printf("%s: -S left %u units the tape path writes with -c, more than --leave-ceiling %u (FAILED)\n", command, differential.assembly_left, leave_ceiling);
        }
        else if (differential.assembly_left < leave_ceiling)
        {
            printf("%s: --leave-ceiling %u can come down to %u\n", command, leave_ceiling, differential.assembly_left);
        }
        held = path->differ <= tape_ceiling && path->written_same >= tape_floor && differential.assembly_left <= leave_ceiling;
    }
    else if (ok)
    {
        const PathsDifferentialPath* const path = &differential.paths[1];
        printf("%s: %u C files: the tape path wrote %u of them itself, %u of those printing what the full pipeline prints; %u differ by default from --no-tape\n",
               command, file_count, path->written, path->written_same, path->differ);
        if (path->differ > tape_ceiling)
        {
            printf("%s: %u files differ by default from --no-tape, more than --tape-ceiling %u (FAILED): a unit the tape path writes must print what the full pipeline prints, "
                   "and one it can't tell leaves to the full pipeline\n",
                   command, path->differ, tape_ceiling);
        }
        else if (path->differ < tape_ceiling)
        {
            printf("%s: --tape-ceiling %u can come down to %u\n", command, tape_ceiling, path->differ);
        }
        if (path->written_same < tape_floor)
        {
            printf("%s: the tape path wrote %u files printing what the full pipeline prints, fewer than --tape-floor %u (FAILED)\n", command, path->written_same, tape_floor);
        }
        else if (path->written_same > tape_floor)
        {
            printf("%s: --tape-floor %u can go up to %u\n", command, tape_floor, path->written_same);
        }
        held = held && path->differ <= tape_ceiling && path->written_same >= tape_floor;
        // The piped run: the default run's in every file, and in the objects the tape path wrote, piped where the
        // compile may run on two CPUs (tape_pipe_two_cpus).
        const PathsDifferentialPath* const pipe = &differential.paths[BUSTER_PATHS_DIFFERENTIAL_PIPED];
        char clocked[128] = { 0 };
        if (pipe->clocked != 0)
        {
            snprintf(clocked, sizeof(clocked), " (%u not compared: the clock __TIME__ or __DATE__ read differed)", pipe->clocked);
        }
        printf("%s: with --tape-pipe: %u file%s not the default compile; the same object for %u of the tape path's %u%s, %u of those piped%s\n", command,
               pipe->unlike, pipe->unlike == 1u ? "" : "s", pipe->written, path->written, clocked, pipe->written_piped,
               pipe->unlike != 0 ? " (FAILED)" : pipe->written_piped == 0 && pipe->written != 0 ? " (none piped: the compiles may run on one CPU alone)" : "");
        held = held && pipe->unlike == 0;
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

int c_paths_differential(const char* command, int argc, char** argv)
{
    return c_paths_run(command, argc, argv, false);
}

// `test-tape --assembly`: c_paths_run's runs by -c and -S, -S's text held to the -c object.
static int c_paths_assembly(const char* command, int argc, char** argv)
{
    return c_paths_run(command, argc, argv, true);
}
