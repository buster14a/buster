// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// buster-ld's daemon against fresh links (#5397). Each program is compiled by clang, linked through a daemon
// (`clang --ld-path=BUSTER_LD` with BUSTER_LD_SOCKET set), edited in place by one equal-size change of its source,
// recompiled and linked through the daemon again, which patches the output it keeps; a fresh link of the edited
// object, without the daemon, must then be the same bytes, both must run alike, and the edit must show in the run. The
// programs are a thread-local one (TPOFF accesses, PT_TLS), one whose object names no external symbol, and one with a
// constructor, a destructor, an atexit handler and data pointers (.init_array, .fini_array, .data relocations): each as
// a PIE and as a position-dependent executable, plain and --incremental. The daemon used to patch other atoms than the
// edited ones once the writer had reordered the atoms, and --incremental to pad .init_array with null entries. Then a
// daemon of two entries (--entries 2) links the three programs in turn, so that each link evicts another, and every
// edit after must still match a fresh link. Links whose literals --merge-strings can't merge get the linker's note
// (#5845) from the daemon as well, also when it keeps an unchanged output, and none once they merge. Last, -v, -V and
// --version, on the line and in a response file, must print through a daemon's client what they print without a daemon,
// and link or not alike (#5844).
//
// daemon BUSTER_LD [CLANG]

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <poll.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

#define DAEMON_TEST_PATH_BYTES 512
#define DAEMON_TEST_OUTPUT_BYTES 4096
#define DAEMON_TEST_ENVIRONMENT 256
// How long a process may take before the test kills it (a link, a run, the daemon after --stop), in milliseconds.
#define DAEMON_TEST_TIMEOUT 120000
// How long the daemon may take to listen on its socket, in nanoseconds; the test checks after 0.1 ms, then after each
// pause twice as long as the last, up to 10 ms.
#define DAEMON_TEST_START_TIMEOUT 30000000000LL

typedef struct DaemonTestProgram DaemonTestProgram;
struct DaemonTestProgram
{
    const char* name;
    // A printf format of one %d, the variant (0 or 1): the two variants' sources have the same length.
    const char* source;
};

static const DaemonTestProgram daemon_test_programs[] = {
    {
        .name = "tls",
        .source = "#include <stdio.h>\n"
                  "__thread int t = 5;\n"
                  "static __thread int u;\n"
                  "static const char msg[] = \"v=%d\";\n"
                  "int main(void) { t++; u += 2; printf(\"%%s %%d %%d\\n\", msg, t, u); return 0; }\n",
    },
    {
        .name = "plain",
        .source = "int main(void) { volatile int x = 3%d; return x - 30; }\n",
    },
    {
        .name = "arrays",
        .source = "#include <stdio.h>\n"
                  "#include <stdlib.h>\n"
                  "static const char tag[] = \"tag%d\";\n"
                  "int counter = 7;\n"
                  "int* ptr = &counter;\n"
                  "static void bye(void) { printf(\"bye %%d\\n\", *ptr); }\n"
                  "__attribute__((destructor)) static void d1(void) { printf(\"d1 %%s\\n\", tag); }\n"
                  "__attribute__((constructor)) static void c1(void) { counter += 1; }\n"
                  "const char* names[] = { \"a\", \"b\", tag };\n"
                  "int main(void) { atexit(bye); printf(\"%%s %%s %%d\\n\", tag, names[2], counter); return 0; }\n",
    },
};

#define DAEMON_TEST_PROGRAMS (sizeof(daemon_test_programs) / sizeof(daemon_test_programs[0]))

typedef struct DaemonTestRun DaemonTestRun;
struct DaemonTestRun
{
    int status;
    uint64_t length;
    char output[DAEMON_TEST_OUTPUT_BYTES];
};

typedef struct DaemonTest DaemonTest;
struct DaemonTest
{
    const char* ld;
    const char* clang;
    char directory[DAEMON_TEST_PATH_BYTES];
    char socket[DAEMON_TEST_PATH_BYTES];
    char socket_variable[DAEMON_TEST_PATH_BYTES + 32];
    char* client_environment[DAEMON_TEST_ENVIRONMENT];
    pid_t daemon;
    uint32_t checks;
    uint32_t failures;
};

static void daemon_test_expect(DaemonTest* test, bool condition, const char* what, const char* detail)
{
    test->checks += 1;
    if (!condition)
    {
        test->failures += 1;
        printf("  daemon: FAIL: %s: %s\n", what, detail);
    }
}

// Waits for `child`, at most DAEMON_TEST_TIMEOUT, then kills it: its exit status, 128 and the signal for a signal, or -1.
// A pidfd wakes the test as the child exits; it used to poll waitpid every 10 ms, which kept the test idle for about a
// third of its time (#5465). Without a pidfd (a kernel before 5.3) it waits for the child without a bound.
static int daemon_test_wait(pid_t child)
{
    int result = -1;
    int status = 0;
    const int descriptor = (int)syscall(SYS_pidfd_open, child, 0);
    struct pollfd exit_event = { .fd = descriptor, .events = POLLIN, .revents = 0 };
    int ready = descriptor >= 0 ? -1 : 1;
    while (ready < 0)
    {
        ready = poll(&exit_event, 1, DAEMON_TEST_TIMEOUT);
        if (ready < 0 && errno != EINTR)
        {
            ready = 1;
        }
    }
    if (ready == 0)
    {
        printf("  daemon: process %d timed out; killed\n", (int)child);
        kill(child, SIGKILL);
    }
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    pid_t waited = waitpid(child, &status, 0);
    while (waited < 0 && errno == EINTR)
    {
        waited = waitpid(child, &status, 0);
    }
    if (ready != 0 && waited == child)
    {
        result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
    }
    return result;
}

// Runs `arguments` in the test's directory and waits for it (daemon_test_wait): its exit status, its standard output
// and errors in `output` (or /dev/null).
static int daemon_test_spawn(const DaemonTest* test, char* const* arguments, char* const* environment, const char* output)
{
    int result = -1;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) == 0)
    {
        const char* sink = output != NULL ? output : "/dev/null";
        const bool ready = posix_spawn_file_actions_addopen(&actions, 1, sink, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
                           posix_spawn_file_actions_adddup2(&actions, 1, 2) == 0 &&
                           posix_spawn_file_actions_addchdir_np(&actions, test->directory) == 0;
        pid_t child = 0;
        if (ready && posix_spawnp(&child, arguments[0], &actions, NULL, arguments, environment) == 0)
        {
            result = daemon_test_wait(child);
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    return result;
}

static bool daemon_test_write(const char* path, const char* text, uint64_t length)
{
    bool result = false;
    FILE* file = fopen(path, "wb");
    if (file != NULL)
    {
        result = fwrite(text, 1, length, file) == length;
        result = fclose(file) == 0 && result;
    }
    return result;
}

// The file's bytes in a buffer the caller frees, or null.
static char* daemon_test_read(const char* path, uint64_t* length)
{
    char* result = NULL;
    *length = 0;
    FILE* file = fopen(path, "rb");
    if (file != NULL)
    {
        struct stat st = { 0 };
        if (fstat(fileno(file), &st) == 0)
        {
            result = malloc((size_t)st.st_size + 1);
            if (result != NULL && fread(result, 1, (size_t)st.st_size, file) == (size_t)st.st_size)
            {
                *length = (uint64_t)st.st_size;
            }
            else
            {
                free(result);
                result = NULL;
            }
        }
        fclose(file);
    }
    return result;
}

static bool daemon_test_same_bytes(const char* a, const char* b)
{
    uint64_t a_length = 0;
    uint64_t b_length = 0;
    char* a_bytes = daemon_test_read(a, &a_length);
    char* b_bytes = daemon_test_read(b, &b_length);
    const bool result = a_bytes != NULL && b_bytes != NULL && a_length == b_length && memcmp(a_bytes, b_bytes, a_length) == 0;
    free(a_bytes);
    free(b_bytes);
    return result;
}

// Runs the executable `name` of the test's directory, its output in `run`.
static void daemon_test_execute(const DaemonTest* test, const char* name, DaemonTestRun* run)
{
    char program[DAEMON_TEST_PATH_BYTES + 64];
    char output[DAEMON_TEST_PATH_BYTES + 64];
    snprintf(program, sizeof(program), "./%s", name);
    snprintf(output, sizeof(output), "%s/%s.out", test->directory, name);
    char* arguments[] = { program, NULL };
    char* environment[] = { "LANG=C", "LC_ALL=C", NULL };
    run->status = daemon_test_spawn(test, arguments, environment, output);
    uint64_t length = 0;
    char* bytes = daemon_test_read(output, &length);
    run->length = length < sizeof(run->output) ? length : sizeof(run->output);
    if (bytes != NULL)
    {
        memcpy(run->output, bytes, run->length);
    }
    free(bytes);
}

static bool daemon_test_same_run(const DaemonTestRun* a, const DaemonTestRun* b)
{
    return a->status == b->status && a->length == b->length && memcmp(a->output, b->output, a->length) == 0;
}

// Writes the program's variant and compiles it to NAME.o; clang writes a new file, whose time and size the daemon
// compares.
static bool daemon_test_compile(const DaemonTest* test, const DaemonTestProgram* program, int variant)
{
    char source[DAEMON_TEST_OUTPUT_BYTES];
    char source_path[DAEMON_TEST_PATH_BYTES + 64];
    char object[DAEMON_TEST_PATH_BYTES + 64];
    const int length = snprintf(source, sizeof(source), program->source, variant);
    snprintf(source_path, sizeof(source_path), "%s/%s.c", test->directory, program->name);
    snprintf(object, sizeof(object), "%s.o", program->name);
    char* arguments[] = { (char*)test->clang, "-O1", "-c", source_path, "-o", object, NULL };
    return length > 0 && daemon_test_write(source_path, source, (uint64_t)length) && daemon_test_spawn(test, arguments, environ, NULL) == 0;
}

// Links NAME.o into `output`: through the daemon when `daemon`, as clang's driver runs buster-ld.
static bool daemon_test_link(DaemonTest* test, const DaemonTestProgram* program, bool pie, bool incremental, bool daemon, const char* output)
{
    char ld_path[DAEMON_TEST_PATH_BYTES + 16];
    char object[DAEMON_TEST_PATH_BYTES + 64];
    char log[DAEMON_TEST_PATH_BYTES + 64];
    snprintf(ld_path, sizeof(ld_path), "--ld-path=%s", test->ld);
    snprintf(object, sizeof(object), "%s.o", program->name);
    snprintf(log, sizeof(log), "%s/%s.link", test->directory, output);
    char* arguments[] = { (char*)test->clang, pie ? "-pie" : "-no-pie", ld_path, object, "-o", (char*)output, incremental ? "-Wl,--incremental" : NULL, NULL };
    const bool result = daemon_test_spawn(test, arguments, daemon ? test->client_environment : environ, log) == 0;
    if (!result)
    {
        uint64_t length = 0;
        char* text = daemon_test_read(log, &length);
        printf("  daemon: link of %s failed:\n%.*s\n", output, (int)(length < 2048 ? length : 2048), text != NULL ? text : "");
        free(text);
    }
    return result;
}

static bool daemon_test_start(DaemonTest* test, const char* entries)
{
    unlink(test->socket);
    char* arguments[] = { (char*)test->ld, "--daemon", "--socket", test->socket, entries != NULL ? "--entries" : NULL, (char*)entries, NULL };
    char log[DAEMON_TEST_PATH_BYTES + 16];
    snprintf(log, sizeof(log), "%s/daemon.log", test->directory);
    posix_spawn_file_actions_t actions;
    bool result = posix_spawn_file_actions_init(&actions) == 0;
    if (result)
    {
        result = posix_spawn_file_actions_addopen(&actions, 1, log, O_WRONLY | O_CREAT | O_APPEND, 0644) == 0 &&
                 posix_spawn_file_actions_adddup2(&actions, 1, 2) == 0 && posix_spawn(&test->daemon, test->ld, &actions, NULL, arguments, environ) == 0;
        posix_spawn_file_actions_destroy(&actions);
    }
    struct stat st = { 0 };
    long long waited = 0;
    long pause = 100000;
    bool listening = false;
    while (result && !listening && waited < DAEMON_TEST_START_TIMEOUT)
    {
        listening = stat(test->socket, &st) == 0 && S_ISSOCK(st.st_mode);
        if (!listening)
        {
            const struct timespec interval = { .tv_sec = 0, .tv_nsec = pause };
            nanosleep(&interval, NULL);
            waited += pause;
            pause = pause < 5000000 ? pause * 2 : 10000000;
        }
    }
    return result && listening;
}

// Stops the daemon, or kills it when --stop fails: whether it exited with status 0.
static bool daemon_test_stop(DaemonTest* test)
{
    char* arguments[] = { (char*)test->ld, "--stop", "--socket", test->socket, NULL };
    const bool stopped = daemon_test_spawn(test, arguments, environ, NULL) == 0;
    if (!stopped && test->daemon > 0)
    {
        kill(test->daemon, SIGKILL);
    }
    const bool exited = test->daemon > 0 && daemon_test_wait(test->daemon) == 0;
    test->daemon = 0;
    return stopped && exited;
}

// One program as one kind of output: seed through the daemon, edit, link through the daemon again, then fresh.
static void daemon_test_case(DaemonTest* test, const DaemonTestProgram* program, bool pie, bool incremental, bool seed)
{
    char what[256];
    char patched[64];
    char fresh[64];
    snprintf(what, sizeof(what), "%s, %s%s", program->name, pie ? "PIE" : "position-dependent", incremental ? ", --incremental" : "");
    snprintf(patched, sizeof(patched), "%s-%d%d-daemon", program->name, pie, incremental);
    snprintf(fresh, sizeof(fresh), "%s-%d%d-fresh", program->name, pie, incremental);
    DaemonTestRun before = { 0 };
    bool linked = true;
    if (seed)
    {
        linked = daemon_test_compile(test, program, 0) && daemon_test_link(test, program, pie, incremental, true, patched);
        daemon_test_expect(test, linked, "the seed links through the daemon", what);
    }
    if (linked)
    {
        daemon_test_execute(test, patched, &before);
        daemon_test_expect(test, before.status == 0, "the seed runs", what);
        const bool edited = daemon_test_compile(test, program, 1) && daemon_test_link(test, program, pie, incremental, true, patched);
        daemon_test_expect(test, edited, "the edit links through the daemon", what);
        const bool relinked = edited && daemon_test_link(test, program, pie, incremental, false, fresh);
        daemon_test_expect(test, relinked, "the edit links without the daemon", what);
        if (relinked)
        {
            char patched_path[DAEMON_TEST_PATH_BYTES + 64];
            char fresh_path[DAEMON_TEST_PATH_BYTES + 64];
            snprintf(patched_path, sizeof(patched_path), "%s/%s", test->directory, patched);
            snprintf(fresh_path, sizeof(fresh_path), "%s/%s", test->directory, fresh);
            daemon_test_expect(test, daemon_test_same_bytes(patched_path, fresh_path), "the daemon's output is the fresh link's bytes", what);
            DaemonTestRun after = { 0 };
            DaemonTestRun reference = { 0 };
            daemon_test_execute(test, patched, &after);
            daemon_test_execute(test, fresh, &reference);
            daemon_test_expect(test, reference.status < 128 && daemon_test_same_run(&after, &reference), "the daemon's output runs as the fresh link's", what);
            daemon_test_expect(test, !daemon_test_same_run(&before, &after), "the edit shows in the run", what);
        }
    }
}

// How many times `needle` is in the file, which may hold any bytes.
static uint32_t daemon_test_count(const char* path, const char* needle)
{
    uint32_t count = 0;
    uint64_t length = 0;
    char* text = daemon_test_read(path, &length);
    const uint64_t size = strlen(needle);
    const char* at = text != NULL ? memmem(text, length, needle, size) : NULL;
    while (at != NULL)
    {
        count += 1;
        at += size;
        at = memmem(at, length - (uint64_t)(at - text), needle, size);
    }
    free(text);
    return count;
}

// --merge-strings' note (#5845) through the daemon, under --fatal-warnings: two objects that share a literal are linked
// by one command into one output, first compiled so that a RIP-relative reference refuses the pool, then so that it is
// applied, then refused again, each twice, the second time unchanged. Every link must report its own outcome, not a kept
// link's, and leave the literal as often as it says. Without the option the refused objects get no note.
static void daemon_test_strings_note(DaemonTest* test)
{
    static const char literal[] = "a literal both objects have";
    static const char note[] = "note: --merge-strings left the string literals unmerged";
    static const char first[] = "#include <stdio.h>\nvoid other(void);\nint main(void) { puts(\"a literal both objects have\"); other(); return 0; }\n";
    static const char second[] = "#include <stdio.h>\nvoid other(void) { puts(\"a literal both objects have\"); }\n";
    char ld_path[DAEMON_TEST_PATH_BYTES + 16];
    char path[DAEMON_TEST_PATH_BYTES + 64];
    char output[DAEMON_TEST_PATH_BYTES + 64];
    char log[DAEMON_TEST_PATH_BYTES + 64];
    snprintf(ld_path, sizeof(ld_path), "--ld-path=%s", test->ld);
    snprintf(output, sizeof(output), "%s/strings-note", test->directory);
    snprintf(log, sizeof(log), "%s/strings-note.link", test->directory);
    snprintf(path, sizeof(path), "%s/note-first.c", test->directory);
    bool written = daemon_test_write(path, first, sizeof(first) - 1);
    snprintf(path, sizeof(path), "%s/note-second.c", test->directory);
    written = written && daemon_test_write(path, second, sizeof(second) - 1);
    daemon_test_expect(test, written, "the note's sources are written", test->directory);
    char* link[] = { (char*)test->clang, "-no-pie", ld_path, "note-first.o", "note-second.o", "-o", "strings-note", "-Wl,--fatal-warnings", "-Wl,--merge-strings", NULL };
    for (uint32_t step = 0; written && step < 7; step += 1)
    {
        static const char* const whats[] = { "refused", "refused, unchanged", "merged", "merged, unchanged", "refused again", "refused again, unchanged", "without the option" };
        const bool merged = step / 2 == 1;
        const bool asked = step < 6;
        if (step % 2 == 0 && asked)
        {
            char* compile[] = { (char*)test->clang, "-O1", merged ? "-fno-pie" : "-fPIE", "-c", "note-first.c", "note-second.c", NULL };
            daemon_test_expect(test, daemon_test_spawn(test, compile, environ, NULL) == 0, "the note's objects compile", whats[step]);
        }
        link[8] = asked ? "-Wl,--merge-strings" : NULL;
        daemon_test_expect(test, daemon_test_spawn(test, link, test->client_environment, log) == 0, "a link succeeds whatever --merge-strings did", whats[step]);
        daemon_test_expect(test, daemon_test_count(log, note) == (asked && !merged ? 1 : 0), "the client gets this link's note, or none", whats[step]);
        daemon_test_expect(test, daemon_test_count(output, literal) == (merged ? 1 : 2), "the output has the literal once merged and twice otherwise", whats[step]);
    }
}

// One version option with the object that names no external symbol or without, on the line or in a response file: through the daemon
// twice, as a kept link must not swallow the version line, and without it.
static void daemon_test_version(DaemonTest* test, const char* option, bool input, bool response)
{
    char what[256];
    char object[64];
    char response_path[DAEMON_TEST_PATH_BYTES + 64];
    snprintf(what, sizeof(what), "%s, %s%s", option, input ? "with an input" : "alone", response ? ", in a response file" : "");
    snprintf(object, sizeof(object), "%s.o", daemon_test_programs[1].name);
    snprintf(response_path, sizeof(response_path), "%s/version.rsp", test->directory);
    daemon_test_expect(test, daemon_test_write(response_path, option, strlen(option)), "the response file is written", what);
    char* arguments[] = {
        (char*)test->ld,
        response ? "@version.rsp" : (char*)option,
        "-e",
        "main",
        "-o",
        "version-output",
        input ? object : NULL,
        NULL,
    };
    char output[DAEMON_TEST_PATH_BYTES + 64];
    char fresh_output[DAEMON_TEST_PATH_BYTES + 64];
    char log[DAEMON_TEST_PATH_BYTES + 64];
    char fresh_log[DAEMON_TEST_PATH_BYTES + 64];
    snprintf(output, sizeof(output), "%s/version-output", test->directory);
    snprintf(fresh_output, sizeof(fresh_output), "%s/version-fresh", test->directory);
    snprintf(log, sizeof(log), "%s/version.log", test->directory);
    snprintf(fresh_log, sizeof(fresh_log), "%s/version-fresh.log", test->directory);
    const bool links = input && strcmp(option, "--version") != 0;
    unlink(output);
    unlink(fresh_output);
    const int fresh_status = daemon_test_spawn(test, arguments, environ, fresh_log);
    daemon_test_expect(test, fresh_status == 0 && (access(output, F_OK) == 0) == links, "the version option links or not without the daemon", what);
    daemon_test_expect(test, !links || rename(output, fresh_output) == 0, "the fresh output is kept", what);
    for (uint32_t pass = 0; pass < 2; pass += 1)
    {
        unlink(output);
        const int status = daemon_test_spawn(test, arguments, test->client_environment, log);
        uint64_t length = 0;
        char* text = daemon_test_read(log, &length);
        const bool printed = text != NULL && memmem(text, length, "GNU ld-compatible", 17) != NULL;
        free(text);
        daemon_test_expect(test, status == 0 && printed && daemon_test_same_bytes(log, fresh_log), "the client prints the version as without the daemon", what);
        daemon_test_expect(test, links ? daemon_test_same_bytes(output, fresh_output) : access(output, F_OK) != 0, "the client's output is the fresh link's", what);
    }
}

// A daemon of one entry, full: a version option alone or with an input must not evict its link (#5844). A kept link's
// repeat leaves its output alone, and a link made again writes it, which its time of change shows; another ordinary
// link, which does evict it, is the control.
static void daemon_test_version_keeps(DaemonTest* test, const char* option, const char* input, bool kept)
{
    char object[64];
    char output[DAEMON_TEST_PATH_BYTES + 64];
    snprintf(object, sizeof(object), "%s.o", daemon_test_programs[1].name);
    snprintf(output, sizeof(output), "%s/version-kept", test->directory);
    char* link[] = { (char*)test->ld, "-e", "main", "-o", "version-kept", object, NULL };
    char* probe[] = { (char*)test->ld, (char*)option, "-e", "main", "-o", "version-probe", (char*)input, NULL };
    struct stat before = { 0 };
    struct stat repeated = { 0 };
    struct stat after = { 0 };
    const bool warmed = daemon_test_spawn(test, link, test->client_environment, NULL) == 0 && stat(output, &before) == 0 &&
                        daemon_test_spawn(test, link, test->client_environment, NULL) == 0 && stat(output, &repeated) == 0;
    daemon_test_expect(test, warmed && before.st_mtim.tv_sec == repeated.st_mtim.tv_sec && before.st_mtim.tv_nsec == repeated.st_mtim.tv_nsec, "the warmed link is a hit", option);
    // Past the file system's timestamp granularity, at most a 100 Hz tick.
    const struct timespec tick = { .tv_nsec = 20000000 };
    nanosleep(&tick, NULL);
    daemon_test_expect(test, daemon_test_spawn(test, probe, test->client_environment, NULL) == 0, "the probe succeeds", option);
    const bool again = daemon_test_spawn(test, link, test->client_environment, NULL) == 0 && stat(output, &after) == 0;
    const bool same = repeated.st_mtim.tv_sec == after.st_mtim.tv_sec && repeated.st_mtim.tv_nsec == after.st_mtim.tv_nsec;
    daemon_test_expect(test, again && same == kept, kept ? "the warmed link is still a hit after the probe" : "another link evicts the warmed one", option);
}

int main(int argc, char** argv)
{
    int result = 2;
    // The linker by its absolute path: the links and runs start in the test's directory.
    char ld[PATH_MAX];
    DaemonTest test = {
        .ld = argc > 1 && realpath(argv[1], ld) != NULL ? ld : NULL,
        .clang = argc > 2 ? argv[2] : "clang",
    };
    const char* temporary = getenv("TMPDIR") != NULL && getenv("TMPDIR")[0] != 0 ? getenv("TMPDIR") : "/tmp";
    snprintf(test.directory, sizeof(test.directory), "%s/buster-daemon-XXXXXX", temporary);
    if (argc < 2 || argc > 3)
    {
        fprintf(stderr, "usage: daemon BUSTER_LD [CLANG]\n");
    }
    else if (test.ld == NULL || access(test.ld, X_OK) != 0 || mkdtemp(test.directory) == NULL || strlen(test.directory) > 80)
    {
        fprintf(stderr, "daemon: no executable %s, or no short temporary directory under %s\n", argv[1], temporary);
    }
    else
    {
        snprintf(test.socket, sizeof(test.socket), "%s/s", test.directory);
        snprintf(test.socket_variable, sizeof(test.socket_variable), "BUSTER_LD_SOCKET=%s", test.socket);
        uint32_t count = 0;
        for (char** variable = environ; *variable != NULL && count + 2 < DAEMON_TEST_ENVIRONMENT; variable += 1)
        {
            if (strncmp(*variable, "BUSTER_LD_SOCKET=", 17) != 0)
            {
                test.client_environment[count] = *variable;
                count += 1;
            }
        }
        test.client_environment[count] = test.socket_variable;
        // One daemon a kind of output, so that each program's seed is its own entry's.
        for (uint32_t kind = 0; kind < 4; kind += 1)
        {
            const bool pie = (kind & 1) != 0;
            const bool incremental = (kind & 2) != 0;
            const bool started = daemon_test_start(&test, NULL);
            daemon_test_expect(&test, started, "the daemon starts", test.socket);
            for (uint32_t p = 0; started && p < DAEMON_TEST_PROGRAMS; p += 1)
            {
                daemon_test_case(&test, &daemon_test_programs[p], pie, incremental, true);
            }
            daemon_test_expect(&test, !started || daemon_test_stop(&test), "the daemon stops with status 0", "after its links");
        }
        // Two entries for three programs: each seed evicts the oldest, and each edit's link finds its entry gone or
        // reseeded; its output must still be the fresh link's.
        const bool started = daemon_test_start(&test, "2");
        daemon_test_expect(&test, started, "the daemon of two entries starts", test.socket);
        for (uint32_t p = 0; started && p < DAEMON_TEST_PROGRAMS; p += 1)
        {
            char patched[64];
            snprintf(patched, sizeof(patched), "%s-%d%d-daemon", daemon_test_programs[p].name, 1, 0);
            const bool linked = daemon_test_compile(&test, &daemon_test_programs[p], 0) && daemon_test_link(&test, &daemon_test_programs[p], true, false, true, patched);
            daemon_test_expect(&test, linked, "the seed links through the daemon of two entries", daemon_test_programs[p].name);
        }
        for (uint32_t p = 0; started && p < DAEMON_TEST_PROGRAMS; p += 1)
        {
            daemon_test_case(&test, &daemon_test_programs[p], true, false, false);
        }
        if (started)
        {
            daemon_test_strings_note(&test);
        }
        daemon_test_expect(&test, !started || daemon_test_stop(&test), "the daemon of two entries stops with status 0", "after its links");
        const bool version_started = daemon_test_start(&test, NULL);
        daemon_test_expect(&test, version_started, "the daemon for the version options starts", test.socket);
        static const char* const version_options[] = { "-v", "-V", "--version" };
        for (uint32_t c = 0; version_started && c < 12; c += 1)
        {
            daemon_test_version(&test, version_options[c / 4], (c & 1) != 0, (c & 2) != 0);
        }
        daemon_test_expect(&test, !version_started || daemon_test_stop(&test), "the daemon for the version options stops with status 0", "after its requests");
        const bool full_started = daemon_test_start(&test, "1");
        daemon_test_expect(&test, full_started, "the daemon of one entry starts", test.socket);
        for (uint32_t c = 0; full_started && c < 6; c += 1)
        {
            char object[64];
            snprintf(object, sizeof(object), "%s.o", daemon_test_programs[1].name);
            daemon_test_version_keeps(&test, version_options[c / 2], (c & 1) != 0 ? object : NULL, true);
        }
        if (full_started)
        {
            char object[64];
            snprintf(object, sizeof(object), "%s.o", daemon_test_programs[1].name);
            daemon_test_version_keeps(&test, "-static", object, false);
        }
        daemon_test_expect(&test, !full_started || daemon_test_stop(&test), "the daemon of one entry stops with status 0", "after its requests");
        printf("buster-ld daemon: %u checks, %u failures\n", test.checks, test.failures);
        if (test.failures == 0)
        {
            char* arguments[] = { "rm", "-rf", test.directory, NULL };
            daemon_test_spawn(&test, arguments, environ, NULL);
        }
        else
        {
            printf("buster-ld daemon: the files are in %s\n", test.directory);
        }
        result = test.failures == 0 ? 0 : 1;
    }
    return result;
}
