// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Self-host qualification (#1111). Run from the repository root with build.sh's NUL-delimited
// source/flag exports. One unit and one compiler lane at a time bound bootstrap memory (#1109).
// The stage 2 smoke commands, whose peaks are a few hundred MiB, run at once on the CPUs this
// process may use (#4618): on the 8573C a merge-queue draw drew, one at a time they took 603 s
// of the step's 922 s, test-lexer 277 s of it.
// All outputs live in a new directory: a failed command cannot reuse an earlier successful output.
// Each command runs in a process group with this program's own deadline, so wait4 reports the
// command's peak RSS rather than a timeout(1) wrapper's.
#define _GNU_SOURCE
#include <sched.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BUSTER_SELFHOST_LIST_BYTES (1024 * 1024)
#define BUSTER_SELFHOST_LIST_ARGS 4096
#define BUSTER_SELFHOST_LARGE_COUNT 8000
#define BUSTER_SELFHOST_PROBES 5
#define BUSTER_SELFHOST_KILL_GRACE_NS (10ull * 1000000000ull)
#define BUSTER_SELFHOST_POLL_NS (10000000ull)

typedef struct Arguments Arguments;
struct Arguments
{
    char *data;
    char **values;
    size_t count;
};

typedef struct Qualification Qualification;
struct Qualification
{
    const char *directory;
    long timeout_seconds;
    FILE *timings;
    unsigned sequence;
};

// The process groups of the commands running, 0 in a free slot: one at a time, but the smoke
// commands, which run at once. A cancelled CI job must not leave a large compile behind.
#define BUSTER_SELFHOST_ACTIVE 64
static volatile sig_atomic_t selfhost_active[BUSTER_SELFHOST_ACTIVE];

static void forward_signal(int number)
{
    for (unsigned i = 0; i < BUSTER_SELFHOST_ACTIVE; ++i)
    {
        if (selfhost_active[i] > 0)
        {
            kill(-selfhost_active[i], SIGKILL);
        }
    }
    _exit(128 + number);
}

// The longest first, so that the jobs end together (on the 8573C: test-lexer 277 s,
// test-refinement 101 s, test-baked-tables 73 s, test-branch-sizing 70 s, test-x86-encoder 66 s,
// the others 10 s or less).
static const char *const selfhost_smoke[] =
{
    "test-lexer",
    "test-refinement",
    "test-baked-tables",
    "test-branch-sizing",
    "test-x86-encoder",
    "test-x86-semantics",
    "test-dataflow",
    "test-diagnostics",
    "test-lanes",
    "test-types",
    "test-link",
    "test-calling-convention",
    "test-ir",
    "test-bindings",
};
#define BUSTER_SELFHOST_SMOKE (sizeof(selfhost_smoke) / sizeof(selfhost_smoke[0]))

static void fail(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("selfhost: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(EXIT_FAILURE);
}

static void *allocate(size_t count, size_t size)
{
    void *result = calloc(count, size);
    if (!result)
    {
        fail("allocation failed");
    }
    return result;
}

static char *format_path(const char *format, ...)
{
    char *result = NULL;
    va_list arguments;
    va_start(arguments, format);
    int length = vasprintf(&result, format, arguments);
    va_end(arguments);
    if (length < 0)
    {
        fail("path allocation failed");
    }
    return result;
}

static FILE *open_file(const char *path, const char *mode)
{
    FILE *result = fopen(path, mode);
    if (!result)
    {
        fail("%s: %s", path, strerror(errno));
    }
    return result;
}

static void close_file(FILE *file)
{
    int error = ferror(file);
    if (fclose(file) != 0 || error)
    {
        fail("file I/O failed");
    }
}

static Arguments read_arguments(const char *path)
{
    FILE *file = open_file(path, "rb");
    Arguments result = {0};
    result.data = allocate(BUSTER_SELFHOST_LIST_BYTES + 1, 1);
    result.values = allocate(BUSTER_SELFHOST_LIST_ARGS + 1, sizeof(char *));
    size_t size = fread(result.data, 1, BUSTER_SELFHOST_LIST_BYTES + 1, file);
    close_file(file);
    if (!size || size > BUSTER_SELFHOST_LIST_BYTES || result.data[size - 1])
    {
        fail("%s: expected a nonempty, bounded, NUL-terminated argument list", path);
    }
    for (size_t offset = 0; offset < size;)
    {
        char *value = result.data + offset;
        size_t length = strlen(value);
        if (!length || result.count == BUSTER_SELFHOST_LIST_ARGS || strpbrk(value, "\r\n\t"))
        {
            fail("%s: empty, excessive, or multiline argument", path);
        }
        result.values[result.count++] = value;
        offset += length + 1;
    }
    return result;
}

static void free_arguments(Arguments arguments)
{
    free(arguments.values);
    free(arguments.data);
}

static off_t require_file(const char *path, bool executable)
{
    struct stat information;
    if (lstat(path, &information) != 0 || !S_ISREG(information.st_mode) || information.st_size == 0 || (executable && access(path, X_OK) != 0))
    {
        fail("%s: missing, empty, non-regular, or non-executable output", path);
    }
    return information.st_size;
}

static void require_absent(const char *path)
{
    struct stat information;
    if (lstat(path, &information) == 0 || errno != ENOENT)
    {
        fail("%s: output must not exist", path);
    }
}

static bool files_equal(const char *left, const char *right)
{
    FILE *a = open_file(left, "rb");
    FILE *b = open_file(right, "rb");
    unsigned char a_bytes[16384];
    unsigned char b_bytes[16384];
    bool equal = true;
    size_t a_size;
    size_t b_size;
    do
    {
        a_size = fread(a_bytes, 1, sizeof(a_bytes), a);
        b_size = fread(b_bytes, 1, sizeof(b_bytes), b);
        equal = a_size == b_size && memcmp(a_bytes, b_bytes, a_size) == 0;
    } while (equal && a_size);
    close_file(a);
    close_file(b);
    return equal;
}

static uint64_t now_ns(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0)
    {
        fail("clock_gettime: %s", strerror(errno));
    }
    return (uint64_t)time.tv_sec * 1000000000 + (uint64_t)time.tv_nsec;
}

// A command the gate runs: its log and timing row are its sequence number's, in the order the
// gate lists its commands, however many run at once.
typedef struct Command Command;
struct Command
{
    const char *phase;
    const char *label;
    char **argv;
    char *log;
    unsigned sequence;
    unsigned slot;
    pid_t child;
    uint64_t start;
    uint64_t deadline;
    uint64_t kill_at;
    bool timed_out;
    bool finished;
    int code;
    uint64_t elapsed;
    long maxrss;
};

static void command_start(Qualification *qualification, Command *command, unsigned sequence, const char *phase, const char *label, char *const arguments[])
{
    size_t count = 0;
    while (arguments[count])
    {
        count++;
    }
    *command = (Command){.phase = phase, .label = label, .sequence = sequence, .slot = BUSTER_SELFHOST_ACTIVE};
    command->argv = allocate(count + 1, sizeof(char *));
    memcpy(command->argv, arguments, (count + 1) * sizeof(char *));
    command->log = format_path("%s/%03u.log", qualification->directory, sequence);
    int descriptor = open(command->log, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (descriptor < 0)
    {
        fail("%s: %s", command->log, strerror(errno));
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (dprintf(descriptor, "argv[%zu] = %s\n", i, arguments[i]) < 0)
        {
            fail("cannot write command log");
        }
    }
    for (unsigned i = 0; i < BUSTER_SELFHOST_ACTIVE && command->slot == BUSTER_SELFHOST_ACTIVE; ++i)
    {
        command->slot = selfhost_active[i] == 0 ? i : command->slot;
    }
    if (command->slot == BUSTER_SELFHOST_ACTIVE)
    {
        fail("more than %u commands at once", BUSTER_SELFHOST_ACTIVE);
    }
    fflush(stdout);
    command->start = now_ns();
    command->deadline = command->start + (uint64_t)qualification->timeout_seconds * 1000000000ull;
    pid_t child = fork();
    if (child < 0)
    {
        fail("fork: %s", strerror(errno));
    }
    if (child == 0)
    {
        // A process group of its own lets the deadline stop the command's own children too.
        if (setpgid(0, 0) != 0)
        {
            _exit(127);
        }
        int null = open("/dev/null", O_RDONLY);
        if (null >= 0)
        {
            dup2(null, STDIN_FILENO);
            close(null);
        }
        if (dup2(descriptor, STDOUT_FILENO) < 0 || dup2(descriptor, STDERR_FILENO) < 0)
        {
            _exit(127);
        }
        close(descriptor);
        execvp(command->argv[0], command->argv);
        dprintf(STDERR_FILENO, "exec %s: %s\n", command->argv[0], strerror(errno));
        _exit(127);
    }
    // The child sets its own group before exec; a racing parent call is harmless.
    if (setpgid(child, child) != 0 && errno != EACCES && errno != ESRCH)
    {
        fail("setpgid: %s", strerror(errno));
    }
    command->child = child;
    selfhost_active[command->slot] = child;
    close(descriptor);
}

// SIGKILL to the command's group, or to the command alone if the group is gone.
static void command_kill(const Command *command)
{
    if (kill(-command->child, SIGKILL) != 0)
    {
        kill(command->child, SIGKILL);
    }
}

// Releases the command's slot, then its leader's PID: no handler may signal this numeric group ID
// after wait4 releases it.
static void command_reap(Command *command)
{
    selfhost_active[command->slot] = 0;
    int status = 0;
    struct rusage usage = {0};
    pid_t waited;
    do
    {
        waited = wait4(command->child, &status, 0, &usage);
    } while (waited < 0 && errno == EINTR);
    if (waited != command->child)
    {
        fail("wait4: %s", strerror(errno));
    }
    command->elapsed = now_ns() - command->start;
    command->code = command->timed_out ? 124 : (WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
    command->maxrss = usage.ru_maxrss;
    command->finished = true;
}

// Whether the command has ended, reaping it if it has. Its leader stays waitable until the last
// group signal, so that its PID can't be reused. Past its deadline it gets SIGTERM, and SIGKILL
// once its leader exits or after the grace: the leader's exit does not imply that its descendants
// accepted SIGTERM.
static bool command_poll(Command *command)
{
    siginfo_t information = {0};
    int waited;
    do
    {
        information.si_pid = 0;
        waited = waitid(P_PID, command->child, &information, WEXITED | WNOHANG | WNOWAIT);
    } while (waited < 0 && errno == EINTR);
    if (waited < 0)
    {
        fail("waitid: %s", strerror(errno));
    }
    const bool exited = information.si_pid == command->child;
    const uint64_t now = now_ns();
    if (!exited && !command->timed_out && now >= command->deadline)
    {
        command->timed_out = true;
        command->kill_at = now + BUSTER_SELFHOST_KILL_GRACE_NS;
        if (kill(-command->child, SIGTERM) != 0)
        {
            kill(command->child, SIGTERM);
        }
    }
    const bool done = command->timed_out ? exited || now >= command->kill_at : exited;
    if (done && command->timed_out)
    {
        command_kill(command);
    }
    if (done)
    {
        command_reap(command);
    }
    return done;
}

// The command's timing row and line, in the gate's order.
static void command_record(Qualification *qualification, const Command *command)
{
    fprintf(qualification->timings, "%u\t%s\t%s\t%llu\t%ld\t%d\n", command->sequence, command->phase, command->label, (unsigned long long)command->elapsed, command->maxrss, command->code);
    if (fflush(qualification->timings) != 0)
    {
        fail("cannot flush timings");
    }
    printf("selfhost: %s %s: %.3f s, %ld KiB, status %d\n", command->phase, command->label, (double)command->elapsed / 1e9, command->maxrss, command->code);
}

static void command_free(Command *command)
{
    free(command->log);
    free(command->argv);
}

static uint64_t run_command(Qualification *qualification, const char *phase, const char *label, char *const arguments[])
{
    Command command;
    command_start(qualification, &command, qualification->sequence, phase, label, arguments);
    while (!command_poll(&command))
    {
        struct timespec pause = {0, (long)BUSTER_SELFHOST_POLL_NS};
        nanosleep(&pause, NULL);
    }
    command_record(qualification, &command);
    if (command.code != 0)
    {
        fail("%s failed; command and diagnostics: %s", label, command.log);
    }
    qualification->sequence++;
    command_free(&command);
    return command.elapsed;
}

// Runs `count` commands, at most `jobs` at once, each as run_command runs one: their sequence
// numbers, logs, timing rows and lines are the list's, whatever order they end in. The first that
// fails stops the others, SIGKILL to their groups, and starts no more; the gate fails once every
// started one is reaped and recorded. Returns the phase's wall time.
static uint64_t run_parallel(Qualification *qualification, const char *phase, const char *const labels[], char *const *const arguments[], size_t count, unsigned jobs)
{
    Command *commands = allocate(count, sizeof(Command));
    size_t started = 0;
    size_t running = 0;
    size_t failed = count;
    uint64_t start = now_ns();
    while ((failed == count && started < count) || running > 0)
    {
        while (failed == count && started < count && running < jobs)
        {
            command_start(qualification, &commands[started], qualification->sequence + (unsigned)started, phase, labels[started], arguments[started]);
            started++;
            running++;
        }
        bool ended = false;
        for (size_t i = 0; i < started; ++i)
        {
            if (!commands[i].finished && command_poll(&commands[i]))
            {
                running--;
                ended = true;
                failed = commands[i].code != 0 && failed == count ? i : failed;
            }
        }
        for (size_t i = 0; failed != count && i < started; ++i)
        {
            if (!commands[i].finished)
            {
                command_kill(&commands[i]);
                command_reap(&commands[i]);
                running--;
            }
        }
        if (!ended && running > 0)
        {
            struct timespec pause = {0, (long)BUSTER_SELFHOST_POLL_NS};
            nanosleep(&pause, NULL);
        }
    }
    uint64_t elapsed = now_ns() - start;
    for (size_t i = 0; i < started; ++i)
    {
        command_record(qualification, &commands[i]);
    }
    if (failed != count)
    {
        fail("%s failed; command and diagnostics: %s", labels[failed], commands[failed].log);
    }
    qualification->sequence += (unsigned)count;
    for (size_t i = 0; i < count; ++i)
    {
        command_free(&commands[i]);
    }
    free(commands);
    return elapsed;
}

// The CPUs this process may run on, at least 1.
static unsigned available_cpus(void)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    const int count = sched_getaffinity(0, sizeof(set), &set) == 0 ? CPU_COUNT(&set) : 1;
    return count > 0 ? (unsigned)count : 1u;
}

static void check_inventory(void)
{
    FILE *file = open_file("tools/ci/correctness.tests", "r");
    bool found[BUSTER_SELFHOST_SMOKE] = {0};
    char *line = NULL;
    size_t capacity = 0;
    while (getline(&line, &capacity, file) >= 0)
    {
        const char *text = line;
        while (*text == ' ' || *text == '\t')
        {
            text++;
        }
        if (*text == '#')
        {
            continue;
        }
        for (size_t i = 0; i < sizeof(found) / sizeof(found[0]); ++i)
        {
            const char *prefix = "\"$BUSTER_COMPILER\" ";
            size_t prefix_size = strlen(prefix);
            size_t name_size = strlen(selfhost_smoke[i]);
            if (strncmp(text, prefix, prefix_size) == 0 && strncmp(text + prefix_size, selfhost_smoke[i], name_size) == 0)
            {
                char end = text[prefix_size + name_size];
                found[i] |= end == '\0' || end == '\n' || end == ' ' || end == '\t';
            }
        }
    }
    close_file(file);
    free(line);
    for (size_t i = 0; i < sizeof(found) / sizeof(found[0]); ++i)
    {
        if (!found[i])
        {
            fail("smoke command no longer in correctness.tests: %s", selfhost_smoke[i]);
        }
    }
}

static void write_probe(const char *path, unsigned probe)
{
    FILE *file = open_file(path, "wx");
    if (probe == 0)
    {
        fputs("int main(void) { volatile unsigned x = 0xffffffffu; volatile int y = 2147483647; volatile char c = (char)255; return (x + 1u != 0u) || (y + 1 != (-2147483647 - 1)) || c != 255; }\n", file);
    }
    else if (probe == 1)
    {
        fputs("struct Pair { long x; double y; }; struct Pair adjust(struct Pair p) { p.x += 7; p.y *= 2.0; return p; } int main(void) { struct Pair p = { 5, 3.25 }; struct Pair (*f)(struct Pair) = adjust; p = f(p); return p.x != 12 || p.y != 6.5; }\n", file);
    }
    else if (probe == 2)
    {
        fputs("static int a[4] = { 3, 5, 8, 13 }; static int *p = a + 2; static const char text[] = \"buster\"; int plus(int x) { return x + 9; } static int (*f)(int) = plus; int main(void) { int total = 0; for (int i = 0; i < 4; ++i) total += a[i]; return total != 29 || *p != 8 || text[3] != 't' || f(4) != 13; }\n", file);
    }
    else if (probe == 3)
    {
        for (unsigned i = 0; i < BUSTER_SELFHOST_LARGE_COUNT; ++i)
        {
            fprintf(file, "unsigned function_%u(unsigned x) { return x + %uu; }\n", i, i);
        }
        fputs("int main(void) { unsigned sum = 0;\n", file);
        for (unsigned i = 0; i < BUSTER_SELFHOST_LARGE_COUNT; ++i)
        {
            fprintf(file, "sum += function_%u(3u);\n", i);
        }
        unsigned expected = BUSTER_SELFHOST_LARGE_COUNT * 3 + BUSTER_SELFHOST_LARGE_COUNT * (BUSTER_SELFHOST_LARGE_COUNT - 1) / 2;
        fprintf(file, "return sum != %uu; }\n", expected);
    }
    else
    {
        fputs("unsigned choose(unsigned x) { switch (x) {\n", file);
        unsigned expected = 0;
        for (unsigned i = 0; i < BUSTER_SELFHOST_LARGE_COUNT; ++i)
        {
            unsigned value = (i * 17u) ^ 91u;
            fprintf(file, "case %uu: return %uu;\n", i, value);
            expected += value;
        }
        fprintf(file, "default: return 123u; } } int main(void) { unsigned sum = 0; for (unsigned i = 0; i < %uu; ++i) sum += choose(i); return sum != %uu || choose(%uu) != 123u; }\n", BUSTER_SELFHOST_LARGE_COUNT, expected, BUSTER_SELFHOST_LARGE_COUNT);
    }
    close_file(file);
}

static uint64_t compile(Qualification *qualification, const char *compiler, Arguments flags, const char *source, const char *output, bool object, const char *phase)
{
    require_absent(output);
    char **arguments = allocate(flags.count + 9, sizeof(char *));
    size_t count = 0;
    arguments[count++] = (char *)compiler;
    arguments[count++] = "--lanes";
    arguments[count++] = "1";
    for (size_t i = 0; i < flags.count; ++i)
    {
        arguments[count++] = flags.values[i];
    }
    if (object)
    {
        arguments[count++] = "-c";
    }
    arguments[count++] = "-o";
    arguments[count++] = (char *)output;
    arguments[count++] = (char *)source;
    uint64_t elapsed = run_command(qualification, phase, source, arguments);
    require_file(output, !object);
    free(arguments);
    return elapsed;
}

static int qualify(int argc, char **argv)
{
    if (argc != 5 && argc != 6 && argc != 7)
    {
        fail("usage: selfhost STAGE1 SOURCES.argv FLAGS.argv NEW_DIRECTORY [COMMAND_TIMEOUT_SECONDS [SMOKE_JOBS]]");
    }
    const char *seconds = argc >= 6 ? argv[5] : "600";
    char *end = NULL;
    long timeout = strtol(seconds, &end, 10);
    if (!*seconds || *end || timeout < 1 || timeout > 3600)
    {
        fail("command timeout must be between 1 and 3600 seconds");
    }
    // The smoke commands at once: the CPUs this process may run on, unless given.
    const char *jobs_text = argc == 7 ? argv[6] : NULL;
    long jobs = (long)available_cpus();
    if (jobs_text)
    {
        end = NULL;
        jobs = strtol(jobs_text, &end, 10);
    }
    if ((jobs_text && (!*jobs_text || *end)) || jobs < 1 || jobs > BUSTER_SELFHOST_ACTIVE)
    {
        fail("smoke jobs must be between 1 and %u", BUSTER_SELFHOST_ACTIVE);
    }
    const unsigned smoke_jobs = (unsigned)jobs < BUSTER_SELFHOST_SMOKE ? (unsigned)jobs : (unsigned)BUSTER_SELFHOST_SMOKE;
    struct sigaction action = {0};
    action.sa_handler = forward_signal;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) != 0 || sigaction(SIGTERM, &action, NULL) != 0 || sigaction(SIGHUP, &action, NULL) != 0)
    {
        fail("cannot install signal handlers: %s", strerror(errno));
    }
    Arguments sources = read_arguments(argv[2]);
    Arguments flags = read_arguments(argv[3]);
    // Match #1111's default-tier bootstrap instead of inheriting Clang's -O3 and warning policy.
    // Preserve the explicit ABI, overflow, char, aliasing and recorded host-default options.
    size_t kept = 0;
    for (size_t i = 0; i < flags.count; ++i)
    {
        const char *flag = flags.values[i];
        if (strncmp(flag, "-fsanitize", 10) == 0 || strncmp(flag, "-DBUSTER_FUZZ", 13) == 0 || strncmp(flag, "-g", 2) == 0)
        {
            fail("use a plain, no-debug build.sh flag export, not %s", flag);
        }
        if (strcmp(flag, "-O3") != 0 && strcmp(flag, "-Wall") != 0 && strcmp(flag, "-Werror") != 0)
        {
            flags.values[kept++] = flags.values[i];
        }
    }
    flags.count = kept;
    flags.values[kept] = NULL;
    for (size_t i = 0; i < sources.count; ++i)
    {
        require_file(sources.values[i], false);
        for (size_t j = 0; j < i; ++j)
        {
            if (strcmp(sources.values[i], sources.values[j]) == 0)
            {
                fail("duplicate source: %s", sources.values[i]);
            }
        }
    }
    check_inventory();
    char *stage1 = realpath(argv[1], NULL);
    if (!stage1)
    {
        fail("cannot resolve stage 1: %s", strerror(errno));
    }
    off_t stage1_bytes = require_file(stage1, true);
    if (mkdir(argv[4], 0700) != 0)
    {
        fail("%s: a fresh output directory is required: %s", argv[4], strerror(errno));
    }
    char *directory = realpath(argv[4], NULL);
    if (!directory || setenv("LC_ALL", "C", 1) != 0 || setenv("TZ", "UTC", 1) != 0 || setenv("SOURCE_DATE_EPOCH", "1792454400", 1) != 0)
    {
        fail("cannot initialize qualification environment");
    }
    char *timings_path = format_path("%s/timings.tsv", directory);
    Qualification qualification =
    {
        .directory = directory,
        .timeout_seconds = timeout,
        .timings = open_file(timings_path, "wx"),
        .sequence = 0,
    };
    fputs("command\tphase\tinput\telapsed_ns\tmaxrss_kib\texit_status\n", qualification.timings);
    uint64_t start = now_ns();
    uint64_t bootstrap_ns = 0;
    char **objects = allocate(sources.count + 1, sizeof(char *));
    for (size_t i = 0; i < sources.count; ++i)
    {
        objects[i] = format_path("%s/unit-%04zu.o", directory, i);
        bootstrap_ns += compile(&qualification, stage1, flags, sources.values[i], objects[i], true, "bootstrap-unit");
    }
    char *stage2 = format_path("%s/compiler", directory);
    char **link = allocate(sources.count + 8, sizeof(char *));
    link[0] = "clang";
    link[1] = "-no-pie";
    for (size_t i = 0; i < sources.count; ++i)
    {
        link[2 + i] = objects[i];
    }
    size_t next = sources.count + 2;
    link[next++] = "-lm";
    link[next++] = "-ldl";
    link[next++] = "-lpthread";
    link[next++] = "-o";
    link[next++] = stage2;
    uint64_t link_ns = run_command(&qualification, "bootstrap-link", "compiler", link);
    off_t stage2_bytes = require_file(stage2, true);
    size_t smoke_count = BUSTER_SELFHOST_SMOKE;
    char *smoke_arguments[BUSTER_SELFHOST_SMOKE][4];
    char *const *smoke_lists[BUSTER_SELFHOST_SMOKE];
    for (size_t i = 0; i < smoke_count; ++i)
    {
        smoke_arguments[i][0] = stage2;
        smoke_arguments[i][1] = (char *)selfhost_smoke[i];
        smoke_arguments[i][2] = strcmp(selfhost_smoke[i], "test-refinement") == 0 ? "src" : NULL;
        smoke_arguments[i][3] = NULL;
        smoke_lists[i] = smoke_arguments[i];
    }
    uint64_t smoke_ns = run_parallel(&qualification, "smoke", selfhost_smoke, smoke_lists, smoke_count, smoke_jobs);
    uint64_t probe_start = now_ns();
    for (unsigned probe = 0; probe < BUSTER_SELFHOST_PROBES; ++probe)
    {
        char *source = format_path("%s/probe-%u.c", directory, probe);
        write_probe(source, probe);
        for (unsigned mode = 0; mode < 2; ++mode)
        {
            const char *extension = mode ? "exe" : "o";
            char *output = format_path("%s/probe-%u.%s", directory, probe, extension);
            char *saved[2];
            for (unsigned stage = 0; stage < 2; ++stage)
            {
                // Both compilers see exactly the same input and -o paths; move each fresh result out of the way.
                compile(&qualification, stage ? stage2 : stage1, flags, source, output, !mode, stage ? "probe-stage2" : "probe-stage1");
                saved[stage] = format_path("%s/probe-%u.stage%u.%s", directory, probe, stage + 1, extension);
                if (rename(output, saved[stage]) != 0)
                {
                    fail("cannot preserve probe output: %s", strerror(errno));
                }
            }
            if (!files_equal(saved[0], saved[1]))
            {
                fail("probe %u %s differs: %s and %s", probe, extension, saved[0], saved[1]);
            }
            if (mode)
            {
                for (unsigned stage = 0; stage < 2; ++stage)
                {
                    char *arguments[] = {saved[stage], NULL};
                    run_command(&qualification, "probe-execute", saved[stage], arguments);
                }
            }
            free(saved[0]);
            free(saved[1]);
            free(output);
        }
        free(source);
    }
    uint64_t probe_ns = now_ns() - probe_start;
    close_file(qualification.timings);
    char *summary_path = format_path("%s/summary.md", directory);
    FILE *summary = open_file(summary_path, "wx");
    fprintf(summary, "## Self-host qualification\n\nPASS: %zu units; %zu smoke commands; %u probes; %u byte comparisons; %u executable runs.\n\n", sources.count, smoke_count, BUSTER_SELFHOST_PROBES, BUSTER_SELFHOST_PROBES * 2, BUSTER_SELFHOST_PROBES * 2);
    fprintf(summary, "| Phase | Wall seconds |\n| --- | ---: |\n| Sequential unit compilation | %.3f |\n| Host link | %.3f |\n| Stage 2 smoke, %u at once | %.3f |\n| Probe compilation, comparison and execution | %.3f |\n| Total | %.3f |\n\n", (double)bootstrap_ns / 1e9, (double)link_ns / 1e9, smoke_jobs, (double)smoke_ns / 1e9, (double)probe_ns / 1e9, (double)(now_ns() - start) / 1e9);
    fprintf(summary, "Stage 1: %lld bytes. Stage 2: %lld bytes. Per-command time, peak RSS and exit status are in `timings.tsv`.\n\nThis is probe-output equivalence, not a full stage-2/stage-3 compiler-binary fixed point or Tier 1 qualification.\n", (long long)stage1_bytes, (long long)stage2_bytes);
    close_file(summary);
    char *pass_path = format_path("%s/PASS", directory);
    FILE *pass = open_file(pass_path, "wx");
    fprintf(pass, "units=%zu smoke=%zu probes=%u comparisons=%u executions=%u\n", sources.count, smoke_count, BUSTER_SELFHOST_PROBES, BUSTER_SELFHOST_PROBES * 2, BUSTER_SELFHOST_PROBES * 2);
    close_file(pass);
    for (size_t i = 0; i < sources.count; ++i)
    {
        free(objects[i]);
    }
    free(objects);
    free(link);
    free(stage1);
    free(stage2);
    free(directory);
    free(timings_path);
    free(summary_path);
    free(pass_path);
    free_arguments(flags);
    free_arguments(sources);
    return 0;
}

int main(int argc, char **argv)
{
    int result = 0;
    if (argc == 2 && strcmp(argv[1], "--check-inventory") == 0)
    {
        check_inventory();
    }
    else
    {
        result = qualify(argc, argv);
    }
    return result;
}
