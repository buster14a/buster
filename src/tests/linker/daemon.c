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
// edit after must still match a fresh link. Links keep a literal of two objects once through the daemon as well, also when it keeps an unchanged output, whatever refers to it (#5845). An edit of a unit's unwind
// records, some of which the link drops, must match a fresh link too (#5987). And one or two units of a program are edited
// before one relink, whose output must be a fresh link's, patched or not as the edit asks (#5873). An edit of what one
// place refers to is patched only if the output has the stub, the GOT slot or the pair that the new reference reads, in
// both dialects of thread-local access, and refused as by a fresh link where nothing can relocate it (#5885). Last, -v, -V and
// --version, on the line and in a response file, must print through a daemon's client what they print without a daemon,
// and link or not alike (#5844).
//
// What else decides a link (#6107): an option's file, a library that appears earlier in a search, a thin archive's
// member, a library off the line. Each is changed between two links of one line, and the daemon must then do as a fresh
// link does, while it keeps the output as long as nothing that the link read or missed has changed.
//
// What one client gives must not reach another's link, nor the daemon's own state stand in for a client's (#6312): an
// interpreter that a line named, and the client's LD_LIBRARY_PATH and LD_RUN_PATH.
// So must a client's working directory be the one that it is in, not the one that the daemon went to by the same path before,
// and an output have the mode of the client's umask. A request that the daemon can't serve, for another directory or by another
// version's client, gets no answer, and a client that gets none links by itself. Each is linked by both clients: buster-ld, and with --client the thin
// buster-ldc, which has a buster-ld beside it.
//
// The edits of a size of their own (#5843) are a C++ unit's, with exceptions, thread-local data and debug information,
// between a C unit's: it is relinked in place of an equal-size edit, one that grew, one that shrank and one that outgrew
// any slack, as a PIE, a position-dependent executable and a shared library, by default, with --incremental and
// --gc-sections, and without the merging. --incremental must reserve slack in .text, .rodata, .data and .bss, and the daemon must patch the
// edits that fit it: the C unit after stays where it was, while a fresh link of the grown unit moves it, since the
// slack grows with the section. So a patched output's bytes are its own, and its runs, its symbols, its line tables and
// llvm-dwarfdump --verify's verdict must be the fresh link's. Every other output must be the fresh link's bytes, with
// --incremental beside --gc-sections, one merge or neither, and -Map too, whose map must match as well. A link
// that reserves nothing, or a daemon that relinks for each growth, writes correct outputs and fails here.
//
// Files are also rewritten right after each link, in the test's directory and on a ramfs, whose times are the clock's
// ticks: the test mounts one for itself, or with --coarse takes DIRECTORY, which has to be on such a file system. It counts
// the rewrites that left a file's identity, size and times as they were, the only ones that show anything. Too few fail with
// --coarse, which hosted CI gives; without it the test says that nothing was shown, as where it can't mount one.
//
// daemon [--coarse DIRECTORY] [--client BUSTER_LDC] BUSTER_LD [CLANG]

#define _GNU_SOURCE
#include <elf.h>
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
#include <sched.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <buster/linker/wire.h>

extern char** environ;

#define BUSTER_DAEMON_TEST_PATH_BYTES 512
#define BUSTER_DAEMON_TEST_OUTPUT_BYTES 4096
#define BUSTER_DAEMON_TEST_ENVIRONMENT 256
// How long a process may take before the test kills it (a link, a run, the daemon after --stop), in milliseconds.
#define BUSTER_DAEMON_TEST_TIMEOUT 120000
// How long the daemon may take to answer a ping, in nanoseconds, including retries.
#define BUSTER_DAEMON_TEST_START_TIMEOUT 30000000000LL
// BUSTER_LD_MAGIC, the first word of a request and of its response, and an older version's.
#define BUSTER_DAEMON_TEST_OLD_MAGIC (BUSTER_LD_MAGIC - (1u << 24)) // the version is its last byte
// The turns that two files take (daemon_test_beside_turns): this many at least, and on coarse times on until as many were
// hidden, at most the second number.
#define BUSTER_DAEMON_TEST_TURNS 20
#define BUSTER_DAEMON_TEST_TURNS_MOST 4000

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

#define BUSTER_DAEMON_TEST_PROGRAMS (sizeof(daemon_test_programs) / sizeof(daemon_test_programs[0]))

typedef struct DaemonTestRun DaemonTestRun;
struct DaemonTestRun
{
    int status;
    uint64_t length;
    char output[BUSTER_DAEMON_TEST_OUTPUT_BYTES];
};

typedef struct DaemonTest DaemonTest;
struct DaemonTest
{
    const char* ld;
    // What the clients of daemon_test_client run: `ld`, or --client's.
    const char* client;
    const char* clang;
    char directory[BUSTER_DAEMON_TEST_PATH_BYTES];
    char socket[BUSTER_DAEMON_TEST_PATH_BYTES];
    char socket_variable[BUSTER_DAEMON_TEST_PATH_BYTES + 32];
    char* client_environment[BUSTER_DAEMON_TEST_ENVIRONMENT];
    pid_t daemon;
    // --coarse's directory, or null.
    const char* coarse;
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

// Waits for `child`, at most BUSTER_DAEMON_TEST_TIMEOUT, then kills it: its exit status, 128 and the signal for a signal, or -1.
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
        ready = poll(&exit_event, 1, BUSTER_DAEMON_TEST_TIMEOUT);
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
    char program[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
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
    char source[BUSTER_DAEMON_TEST_OUTPUT_BYTES];
    char source_path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char object[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    const int length = snprintf(source, sizeof(source), program->source, variant);
    snprintf(source_path, sizeof(source_path), "%s/%s.c", test->directory, program->name);
    snprintf(object, sizeof(object), "%s.o", program->name);
    char* arguments[] = { (char*)test->clang, "-O1", "-c", source_path, "-o", object, NULL };
    return length > 0 && daemon_test_write(source_path, source, (uint64_t)length) && daemon_test_spawn(test, arguments, environ, NULL) == 0;
}

// Links NAME.o into `output`: through the daemon when `daemon`, as clang's driver runs buster-ld.
static bool daemon_test_link(DaemonTest* test, const DaemonTestProgram* program, bool pie, bool incremental, bool daemon, const char* output)
{
    char ld_path[BUSTER_DAEMON_TEST_PATH_BYTES + 16];
    char object[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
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

static int64_t daemon_test_now(void)
{
    struct timespec now = { 0 };
    return clock_gettime(CLOCK_MONOTONIC, &now) == 0 ? now.tv_sec * 1000000000LL + now.tv_nsec : -1;
}

// bind creates the socket before listen accepts clients. A link in that gap succeeds locally and leaves the
// cache empty. Wait for a successful ping, with one deadline even if a listener never answers.
static bool daemon_test_ready(DaemonTest* test, const posix_spawn_file_actions_t* actions, int64_t deadline)
{
    char* ping[] = { (char*)test->ld, "--ping", "--socket", test->socket, NULL };
    struct stat st = { 0 };
    pid_t child = 0;
    long pause = 100000;
    bool ready = false;
    for (int64_t now = daemon_test_now(); !ready && now >= 0 && now < deadline; now = daemon_test_now())
    {
        if (child == 0 && stat(test->socket, &st) == 0 && S_ISSOCK(st.st_mode))
        {
            if (posix_spawn(&child, test->ld, actions, NULL, ping, environ) != 0)
            {
                child = 0;
                break;
            }
        }
        if (child > 0)
        {
            int status = 0;
            const pid_t waited = waitpid(child, &status, WNOHANG);
            if (waited == child)
            {
                child = 0;
                ready = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            }
            else if (waited < 0 && errno != EINTR)
            {
                child = 0;
                break;
            }
        }
        if (!ready)
        {
            const int64_t left = deadline - now;
            const struct timespec interval = { .tv_nsec = left < pause ? left : pause };
            nanosleep(&interval, NULL);
            pause = pause < 5000000 ? pause * 2 : 10000000;
        }
    }
    if (child > 0)
    {
        kill(child, SIGKILL);
        daemon_test_wait(child);
    }
    return ready;
}

static bool daemon_test_start(DaemonTest* test, const char* entries)
{
    const int64_t start = daemon_test_now();
    unlink(test->socket);
    // By its name from the test's directory, which the daemon leaves for its clients' (#6312).
    char* arguments[] = { (char*)test->ld, "--daemon", "--socket", strrchr(test->socket, '/') + 1, entries != NULL ? "--entries" : NULL, (char*)entries, NULL };
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 16];
    snprintf(log, sizeof(log), "%s/daemon.log", test->directory);
    posix_spawn_file_actions_t actions;
    bool result = start >= 0 && posix_spawn_file_actions_init(&actions) == 0;
    if (result)
    {
        result = posix_spawn_file_actions_addopen(&actions, 1, log, O_WRONLY | O_CREAT | O_APPEND, 0644) == 0 &&
                 posix_spawn_file_actions_adddup2(&actions, 1, 2) == 0 && posix_spawn_file_actions_addchdir_np(&actions, test->directory) == 0 &&
                 posix_spawn(&test->daemon, test->ld, &actions, NULL, arguments, environ) == 0;
        if (result && !daemon_test_ready(test, &actions, start + BUSTER_DAEMON_TEST_START_TIMEOUT))
        {
            kill(test->daemon, SIGKILL);
            daemon_test_wait(test->daemon);
            test->daemon = 0;
            unlink(test->socket);
            result = false;
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    return result;
}

// Stops the daemon, or kills it when --stop fails: whether it exited with status 0 and removed its socket.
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
    return stopped && exited && access(test->socket, F_OK) != 0;
}

// The edited unit's edits (its EDIT). A step's edit takes the object the step before linked.
typedef enum DaemonTestEdit
{
    BUSTER_DAEMON_TEST_EDIT_BASE,
    BUSTER_DAEMON_TEST_EDIT_EQUAL,
    BUSTER_DAEMON_TEST_EDIT_GROWN,
    BUSTER_DAEMON_TEST_EDIT_SHRUNK,
    BUSTER_DAEMON_TEST_EDIT_OUTGROWN,
    BUSTER_DAEMON_TEST_EDITS,
} DaemonTestEdit;

// -O0 keeps an edit to the sizes it means to change: the unit's sections and symbols, its unwind records and its
// .debug_info stay, whatever the compiler, and its .debug_line grows, which the daemon appends anew. `first` changes its
// size, so `second` to `total` move within .text, `behind` within .data and `behind_room` within .bss; `second`'s
// catch and `third`'s throw read .eh_frame, .eh_frame_hdr and .gcc_except_table after the move. The arrays' alignment
// is their own, since clang's follows the size and the daemon relinks a section whose alignment changes, as it does one
// with -fPIC's general-dynamic thread-local accesses: hence initial-exec. The catch names no type, whose pointer in .data
// a PIE's loader relocates, since the daemon relinks a section with such a pointer.
static const char daemon_test_edited_source[] =
    "extern \"C\" int printf(const char*, ...);\n"
    "#define TWO(x) x x\n"
    "#define FOUR(x) TWO(x) TWO(x)\n"
    "#define SIXTEEN(x) FOUR(FOUR(x))\n"
    "#if EDIT == 0\n"
    "#define STEPS FOUR(r = r * 3 + 1;)\n"
    "#define VALUES 1, 2, 3, 4, 5, 6\n"
    "#define LABEL \"base label\"\n"
    "#define ROOM 48\n"
    "#elif EDIT == 1\n"
    "#define STEPS FOUR(r = r * 3 + 2;)\n"
    "#define VALUES 1, 2, 3, 4, 5, 7\n"
    "#define LABEL \"even label\"\n"
    "#define ROOM 48\n"
    "#elif EDIT == 2\n"
    "#define STEPS FOUR(TWO(r = r * 3 + 3;))\n"
    "#define VALUES 1, 2, 3, 4, 5, 6, 7, 8, 9, 10\n"
    "#define LABEL \"a label that has grown by some words\"\n"
    "#define ROOM 90\n"
    "#elif EDIT == 3\n"
    "#define STEPS r = r * 3 + 4;\n"
    "#define VALUES 9, 8, 7\n"
    "#define LABEL \"small\"\n"
    "#define ROOM 20\n"
    "#else\n"
    "#define STEPS SIXTEEN(FOUR(FOUR(r = r * 3 + 5;)))\n"
    "#define VALUES 5, 4, 3, 2\n"
    "#define LABEL \"a unit larger than its slot\"\n"
    "#define ROOM 48\n"
    "#endif\n"
    "extern \"C\" __thread int depth;\n"
    "static __thread int calls;\n"
    "#pragma GCC visibility push(hidden)\n"
    "extern \"C\" { extern const char label[]; extern int values[]; extern int behind; extern unsigned char room[]; extern int behind_room;\n"
    "int second(int x); int third(int x); int total(void); }\n"
    "#pragma GCC visibility pop\n"
    "__attribute__((aligned(16))) const char label[] = LABEL;\n"
    "__attribute__((aligned(16))) int values[] = { VALUES };\n"
    "int behind = 77;\n"
    "__attribute__((aligned(16))) unsigned char room[ROOM];\n"
    "int behind_room;\n"
    "extern \"C\" int first(int x) { int r = x; calls += 1; STEPS return r; }\n"
    "int third(int x) { if (x > 1) throw x + (int)sizeof(values); return first(x); }\n"
    "int second(int x) { int r = 0; try { r = third(x); } catch (...) { r = 1000 + x; depth += 1; } return r; }\n"
    "int total(void)\n"
    "{\n"
    "    int sum = behind + behind_room * 10000 + calls * 100;\n"
    "    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i += 1) sum += values[i];\n"
    "    for (unsigned i = 0; i < sizeof(room); i += 1) { sum += room[i] * 1000000; room[i] = 1; }\n"
    "    behind_room += 1;\n"
    "    printf(\"%s %d\\n\", label, depth);\n"
    "    return sum;\n"
    "}\n";

// The unit after the edited one, whose atoms' places tell a patch from a relink.
static const char daemon_test_after_source[] =
    "int printf(const char*, ...);\n"
    "__thread int depth = 3;\n"
    "__attribute__((visibility(\"hidden\"))) extern int behind;\n"
    "__attribute__((visibility(\"hidden\"))) int second(int x);\n"
    "__attribute__((visibility(\"hidden\"))) int total(void);\n"
    "int first(int x);\n"
    "__attribute__((visibility(\"hidden\"))) const char after_label[] = \"after\";\n"
    "__attribute__((visibility(\"hidden\"))) int after_values[] = { 40, 2 };\n"
    "__attribute__((visibility(\"hidden\"))) int after_room[4];\n"
    "int entry(void)\n"
    "{\n"
    "    after_room[1] += behind + after_values[0];\n"
    "    for (int i = 0; i < 4; i += 1) printf(\"%d %d \", first(i), second(i));\n"
    "    int sum = total();\n"
    "    sum += total();\n"
    "    printf(\"%s %d %d %d\\n\", after_label, sum, after_room[1], after_room[2]);\n"
    "    return 0;\n"
    "}\n"
    "int main(void) { return entry(); }\n";

// Runs a shared library's `entry`.
static const char daemon_test_host_source[] =
    "#include <dlfcn.h>\n"
    "int main(int argc, char** argv)\n"
    "{\n"
    "    void* library = argc > 1 ? dlopen(argv[1], RTLD_NOW) : 0;\n"
    "    int (*entry)(void) = library ? (int (*)(void))dlsym(library, \"entry\") : 0;\n"
    "    return entry ? entry() : 99;\n"
    "}\n";

// Compiles `source` (NAME.EXTENSION, already written) to `object` with `options`, up to a null one.
static bool daemon_test_build(const DaemonTest* test, const char* source, const char* object, const char* const* options)
{
    char* arguments[16] = { (char*)test->clang };
    uint32_t count = 1;
    for (uint32_t i = 0; options[i] != NULL && count + 4 < 16; i += 1)
    {
        arguments[count] = (char*)options[i];
        count += 1;
    }
    arguments[count] = (char*)source;
    arguments[count + 1] = "-o";
    arguments[count + 2] = (char*)object;
    return daemon_test_spawn(test, arguments, environ, NULL) == 0;
}

// The section `name`'s index in an ELF file's bytes, or 0.
static uint32_t daemon_test_section(const char* bytes, uint64_t length, const char* name)
{
    uint32_t result = 0;
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)(const void*)bytes;
    if (bytes != NULL && length >= sizeof(*header) && header->e_shoff + header->e_shnum * sizeof(Elf64_Shdr) <= length && header->e_shstrndx < header->e_shnum)
    {
        const Elf64_Shdr* sections = (const Elf64_Shdr*)(const void*)(bytes + header->e_shoff);
        for (uint32_t i = 1; result == 0 && i < header->e_shnum; i += 1)
        {
            result = strcmp(bytes + sections[header->e_shstrndx].sh_offset + sections[i].sh_name, name) == 0 ? i : 0;
        }
    }
    return result;
}

// The symbol `name` of the table `table` (.symtab or .dynsym) in an ELF file's bytes, or null.
static const Elf64_Sym* daemon_test_symbol(const char* bytes, uint64_t length, const char* table, const char* name)
{
    const Elf64_Sym* result = NULL;
    const uint32_t index = daemon_test_section(bytes, length, table);
    if (index != 0)
    {
        const Elf64_Shdr* sections = (const Elf64_Shdr*)(const void*)(bytes + ((const Elf64_Ehdr*)(const void*)bytes)->e_shoff);
        const Elf64_Sym* symbols = (const Elf64_Sym*)(const void*)(bytes + sections[index].sh_offset);
        const char* names = bytes + sections[sections[index].sh_link].sh_offset;
        for (uint64_t i = 1; result == NULL && i < sections[index].sh_size / sizeof(Elf64_Sym); i += 1)
        {
            result = symbols[i].st_shndx != SHN_UNDEF && strcmp(names + symbols[i].st_name, name) == 0 ? &symbols[i] : NULL;
        }
    }
    return result;
}

static uint64_t daemon_test_address(const char* bytes, uint64_t length, const char* name)
{
    const Elf64_Sym* symbol = daemon_test_symbol(bytes, length, ".symtab", name);
    return symbol != NULL ? symbol->st_value : 0;
}

// The edited unit's last atom of each class that has slack, the unit after's first, and the least slack between them.
typedef struct DaemonTestSlack DaemonTestSlack;
struct DaemonTestSlack
{
    const char* last;
    const char* next;
    uint64_t least;
};

static const DaemonTestSlack daemon_test_slacks[] = {
    { "total", "entry", 256 },
    { "label", "after_label", 64 },
    { "behind", "after_values", 64 },
    { "behind_room", "after_room", 64 },
};

#define BUSTER_DAEMON_TEST_SLACKS (sizeof(daemon_test_slacks) / sizeof(daemon_test_slacks[0]))

static const char* const daemon_test_symbols[] = {
    "first", "second", "third", "total", "label", "values", "behind", "room", "behind_room", "entry", "main", "after_label", "after_values", "after_room",
};

#define BUSTER_DAEMON_TEST_SYMBOLS (sizeof(daemon_test_symbols) / sizeof(daemon_test_symbols[0]))

// Whether both outputs give each of the program's symbols one size and one type, and .dynsym's too where they have one.
static bool daemon_test_same_symbols(const char* a, uint64_t a_length, const char* b, uint64_t b_length)
{
    static const char* const tables[] = { ".symtab", ".dynsym" };
    bool result = daemon_test_symbol(a, a_length, ".symtab", "first") != NULL;
    for (uint32_t t = 0; t < 2; t += 1)
    {
        for (uint32_t i = 0; i < BUSTER_DAEMON_TEST_SYMBOLS; i += 1)
        {
            const Elf64_Sym* one = daemon_test_symbol(a, a_length, tables[t], daemon_test_symbols[i]);
            const Elf64_Sym* other = daemon_test_symbol(b, b_length, tables[t], daemon_test_symbols[i]);
            result = result && (one == NULL) == (other == NULL) && (one == NULL || (one->st_size == other->st_size && one->st_info == other->st_info));
        }
    }
    return result;
}

// Runs llvm-dwarfdump with `option` on the output `name`, its text in `text` (which the caller frees) and its status.
static int daemon_test_dwarfdump(const DaemonTest* test, const char* option, const char* name, char** text, uint64_t* length)
{
    char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(output, sizeof(output), "%s/%s.dwarf", test->directory, name);
    char* arguments[] = { "llvm-dwarfdump", (char*)option, (char*)name, NULL };
    const int result = daemon_test_spawn(test, arguments, environ, output);
    *text = daemon_test_read(output, length);
    if (*text != NULL)
    {
        (*text)[*length] = 0;
    }
    return result;
}

// The rows of the line tables that the output's units name (DW_AT_stmt_list), as FUNCTION+OFFSET and the row's own line,
// column and flags, in a buffer the caller frees: the same text for two layouts of one program. A daemon's output may
// hold a table that no unit names any more, whose rows aren't the program's.
static char* daemon_test_lines(const DaemonTest* test, const char* name, uint32_t* rows)
{
    char elf_path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(elf_path, sizeof(elf_path), "%s/%s", test->directory, name);
    uint64_t elf_length = 0;
    uint64_t info_length = 0;
    uint64_t line_length = 0;
    char* elf = daemon_test_read(elf_path, &elf_length);
    char* info = NULL;
    char* lines = NULL;
    const bool dumped = daemon_test_dwarfdump(test, "--debug-info", name, &info, &info_length) == 0 && daemon_test_dwarfdump(test, "--debug-line", name, &lines, &line_length) == 0;
    char* result = NULL;
    size_t result_length = 0;
    FILE* out = dumped && elf != NULL && info != NULL && lines != NULL ? open_memstream(&result, &result_length) : NULL;
    *rows = 0;
    for (const char* unit = out != NULL ? strstr(info, "DW_AT_stmt_list") : NULL; unit != NULL; unit = strstr(unit + 1, "DW_AT_stmt_list"))
    {
        const char* offset = strstr(unit, "(0x");
        char header[64];
        snprintf(header, sizeof(header), "debug_line[0x%08llx]", offset != NULL ? strtoull(offset + 1, NULL, 16) : ~0ull);
        const char* table = strstr(lines, header);
        const char* end = table != NULL ? strstr(table + 1, "debug_line[0x") : NULL;
        end = end != NULL ? end : lines + line_length;
        fprintf(out, "unit\n");
        for (const char* row = table != NULL ? strstr(table, "\n0x") : NULL; row != NULL && row < end; row = strstr(row + 1, "\n0x"))
        {
            char* rest = NULL;
            const uint64_t address = strtoull(row + 1, &rest, 16);
            const char* function = "none";
            uint64_t start = 0;
            for (uint32_t i = 0; i < BUSTER_DAEMON_TEST_SYMBOLS; i += 1)
            {
                const Elf64_Sym* symbol = daemon_test_symbol(elf, elf_length, ".symtab", daemon_test_symbols[i]);
                const bool nearer = symbol != NULL && ELF64_ST_TYPE(symbol->st_info) == STT_FUNC && symbol->st_value <= address && symbol->st_value > start;
                function = nearer ? daemon_test_symbols[i] : function;
                start = nearer ? symbol->st_value : start;
            }
            fprintf(out, "%s+%llu%.*s\n", function, (unsigned long long)(address - start), (int)strcspn(rest, "\n"), rest);
            *rows += 1;
        }
    }
    if (out != NULL)
    {
        fclose(out);
    }
    free(elf);
    free(info);
    free(lines);
    return result;
}

// Whether two outputs have the same line tables, by function and offset, and the same verdict of llvm-dwarfdump --verify.
static bool daemon_test_same_debug(const DaemonTest* test, const char* a, const char* b)
{
    uint32_t a_rows = 0;
    uint32_t b_rows = 0;
    char* a_lines = daemon_test_lines(test, a, &a_rows);
    char* b_lines = daemon_test_lines(test, b, &b_rows);
    char* verdicts[2] = { NULL, NULL };
    uint64_t length = 0;
    const int a_status = daemon_test_dwarfdump(test, "--verify", a, &verdicts[0], &length);
    const int b_status = daemon_test_dwarfdump(test, "--verify", b, &verdicts[1], &length);
    const bool result = a_lines != NULL && b_lines != NULL && a_rows > 30 && a_rows == b_rows && strcmp(a_lines, b_lines) == 0 && a_status == 0 && b_status == 0;
    free(a_lines);
    free(b_lines);
    free(verdicts[0]);
    free(verdicts[1]);
    return result;
}

// Links edited.o and after.o into `output`: `kind` is clang's -pie, -no-pie or -shared, `option` the linker's or null.
static bool daemon_test_resize_link(DaemonTest* test, const char* kind, const char* option, bool daemon, const char* output)
{
    char ld_path[PATH_MAX + 16];
    char linker_option[128];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(ld_path, sizeof(ld_path), "--ld-path=%s", test->ld);
    snprintf(linker_option, sizeof(linker_option), "-Wl,%s", option != NULL ? option : "");
    snprintf(log, sizeof(log), "%s/%s.link", test->directory, output);
    char* arguments[] = { (char*)test->clang, (char*)kind, ld_path, "edited.o", "after.o", "-lstdc++", "-o", (char*)output, option != NULL ? linker_option : NULL, NULL };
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

// Runs an output, a shared one in the host.
static void daemon_test_resize_run(const DaemonTest* test, const char* name, bool shared, DaemonTestRun* run)
{
    if (shared)
    {
        char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        char library[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        snprintf(output, sizeof(output), "%s/%s.out", test->directory, name);
        snprintf(library, sizeof(library), "./%s", name);
        char* arguments[] = { "./host", library, NULL };
        run->status = daemon_test_spawn(test, arguments, environ, output);
        uint64_t length = 0;
        char* bytes = daemon_test_read(output, &length);
        run->length = length < sizeof(run->output) ? length : sizeof(run->output);
        if (bytes != NULL)
        {
            memcpy(run->output, bytes, run->length);
        }
        free(bytes);
    }
    else
    {
        daemon_test_execute(test, name, run);
    }
}

// The edits of a size of their own as one kind of output with one option: `flavor` names the edited unit's objects.
// --incremental with --gc-sections or -Map (after a comma) still reserves slack, but the daemon relinks a new size, and
// writes the map again where the link has one (resize.map).
static void daemon_test_resize_case(DaemonTest* test, const char* kind, const char* option, const char* flavor)
{
    // The first growth follows an edit of the seed that kept its size: a relink would hide that a slot has no room.
    static const DaemonTestEdit incremental_steps[] = {
        BUSTER_DAEMON_TEST_EDIT_BASE, BUSTER_DAEMON_TEST_EDIT_EQUAL, BUSTER_DAEMON_TEST_EDIT_GROWN, BUSTER_DAEMON_TEST_EDIT_SHRUNK,
        BUSTER_DAEMON_TEST_EDIT_GROWN, BUSTER_DAEMON_TEST_EDIT_OUTGROWN, BUSTER_DAEMON_TEST_EDIT_SHRUNK,
    };
    static const char* const names[BUSTER_DAEMON_TEST_EDITS] = { "base", "equal", "grown", "shrunk", "outgrown" };
    const bool incremental = option != NULL && strncmp(option, "--incremental", 13) == 0;
    const bool mapped = option != NULL && strstr(option, "-Map=") != NULL;
    const bool patches = incremental && !mapped && strstr(option, "--gc-sections") == NULL;
    const bool shared = strcmp(kind, "-shared") == 0;
    const uint32_t steps = patches ? sizeof(incremental_steps) / sizeof(incremental_steps[0]) : 4;
    char object[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char patched_path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh_path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char map_path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char patched[128];
    snprintf(map_path, sizeof(map_path), "%s/resize.map", test->directory);
    snprintf(object, sizeof(object), "%s/edited.o", test->directory);
    snprintf(patched, sizeof(patched), "resize%s%s", kind, option != NULL ? option : "");
    snprintf(patched_path, sizeof(patched_path), "%s/%s", test->directory, patched);
    snprintf(fresh_path, sizeof(fresh_path), "%s/resize-fresh", test->directory);
    // Where the last relink put the unit after's first atoms, which patches keep.
    uint64_t places[BUSTER_DAEMON_TEST_SLACKS] = { 0 };
    DaemonTestRun before = { 0 };
    bool linked = true;
    for (uint32_t step = 0; linked && step < steps; step += 1)
    {
        const DaemonTestEdit edit = incremental_steps[step];
        char what[256];
        char source[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        snprintf(what, sizeof(what), "%s %s, step %u, %s", kind, option != NULL ? option : "plain", step, names[edit]);
        snprintf(source, sizeof(source), "%s/edited-%s-%d.o", test->directory, flavor, (int)edit);
        uint64_t length = 0;
        char* bytes = daemon_test_read(source, &length);
        linked = bytes != NULL && daemon_test_write(object, bytes, length) && daemon_test_resize_link(test, kind, option, true, patched);
        uint64_t patched_map_length = 0;
        char* patched_map = linked && mapped ? daemon_test_read(map_path, &patched_map_length) : NULL;
        linked = linked && daemon_test_resize_link(test, kind, option, false, "resize-fresh");
        uint64_t fresh_map_length = 0;
        char* fresh_map = linked && mapped ? daemon_test_read(map_path, &fresh_map_length) : NULL;
        const bool same_map = !mapped || (patched_map != NULL && fresh_map != NULL && fresh_map_length != 0 && patched_map_length == fresh_map_length &&
                                          memcmp(patched_map, fresh_map, fresh_map_length) == 0);
        daemon_test_expect(test, same_map, "the daemon's map is the fresh link's", what);
        free(patched_map);
        free(fresh_map);
        free(bytes);
        daemon_test_expect(test, linked, "the edited unit links through the daemon and without it", what);
        if (linked)
        {
            uint64_t patched_length = 0;
            uint64_t fresh_length = 0;
            char* patched_bytes = daemon_test_read(patched_path, &patched_length);
            char* fresh_bytes = daemon_test_read(fresh_path, &fresh_length);
            // A seed and an edit past the slack are linked in full, and an edit of the same size keeps their bytes.
            const bool full = step == 0 || edit == BUSTER_DAEMON_TEST_EDIT_OUTGROWN;
            const bool resized = patches && step > 1 && !full;
            bool slack = true;
            bool kept = true;
            bool moved = true;
            for (uint32_t i = 0; i < BUSTER_DAEMON_TEST_SLACKS; i += 1)
            {
                const Elf64_Sym* last = daemon_test_symbol(fresh_bytes, fresh_length, ".symtab", daemon_test_slacks[i].last);
                const uint64_t next = daemon_test_address(fresh_bytes, fresh_length, daemon_test_slacks[i].next);
                const uint64_t place = daemon_test_address(patched_bytes, patched_length, daemon_test_slacks[i].next);
                slack = slack && last != NULL && next >= last->st_value + last->st_size + daemon_test_slacks[i].least;
                places[i] = full ? place : places[i];
                kept = kept && place != 0 && place == places[i];
                moved = moved && next != place;
            }
            daemon_test_expect(test, slack == incremental, incremental ? "--incremental reserves slack after the unit's sections" : "only --incremental reserves slack", what);
            if (resized)
            {
                daemon_test_expect(test, kept && moved, "the daemon patches the resized unit in its slots", what);
                daemon_test_expect(test, daemon_test_same_symbols(patched_bytes, patched_length, fresh_bytes, fresh_length), "the patched output's symbols are the fresh link's", what);
                daemon_test_expect(test, daemon_test_same_debug(test, patched, "resize-fresh"), "the patched output's line tables are the fresh link's", what);
            }
            else
            {
                const bool same = patched_bytes != NULL && fresh_bytes != NULL && patched_length == fresh_length && memcmp(patched_bytes, fresh_bytes, fresh_length) == 0;
                daemon_test_expect(test, same, "the daemon's output is the fresh link's bytes", what);
            }
            DaemonTestRun after = { 0 };
            DaemonTestRun reference = { 0 };
            daemon_test_resize_run(test, patched, shared, &after);
            daemon_test_resize_run(test, "resize-fresh", shared, &reference);
            daemon_test_expect(test, reference.status == 0 && reference.length != 0 && daemon_test_same_run(&after, &reference), "the daemon's output runs as the fresh link's", what);
            daemon_test_expect(test, step == 0 || !daemon_test_same_run(&before, &after), "the edit shows in the run", what);
            before = after;
            free(patched_bytes);
            free(fresh_bytes);
        }
    }
}

// Compiles the units of the edits of a size of their own once: whole sections, and a section a function and a variable.
static bool daemon_test_resize_prepare(DaemonTest* test)
{
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(path, sizeof(path), "%s/edited.cc", test->directory);
    bool result = daemon_test_write(path, daemon_test_edited_source, sizeof(daemon_test_edited_source) - 1);
    snprintf(path, sizeof(path), "%s/after.c", test->directory);
    result = result && daemon_test_write(path, daemon_test_after_source, sizeof(daemon_test_after_source) - 1);
    snprintf(path, sizeof(path), "%s/host.c", test->directory);
    result = result && daemon_test_write(path, daemon_test_host_source, sizeof(daemon_test_host_source) - 1);
    static const char* const after_options[] = { "-O0", "-g", "-fPIC", "-ftls-model=initial-exec", "-c", NULL };
    static const char* const host_options[] = { "-O1", "-ldl", NULL };
    result = result && daemon_test_build(test, "after.c", "after.o", after_options) && daemon_test_build(test, "host.c", "host", host_options);
    for (uint32_t i = 0; result && i < 2 * BUSTER_DAEMON_TEST_EDITS; i += 1)
    {
        const bool sections = i >= BUSTER_DAEMON_TEST_EDITS;
        char edit[32];
        char object[64];
        snprintf(edit, sizeof(edit), "-DEDIT=%u", i % BUSTER_DAEMON_TEST_EDITS);
        snprintf(object, sizeof(object), "edited-%s-%u.o", sections ? "sections" : "whole", i % BUSTER_DAEMON_TEST_EDITS);
        const char* options[] = { "-O0", "-g", "-fPIC", "-ftls-model=initial-exec", "-c", edit, sections ? "-ffunction-sections" : NULL, "-fdata-sections", NULL };
        result = daemon_test_build(test, "edited.cc", object, options);
    }
    return result;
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
            char patched_path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
            char fresh_path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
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

// Literals merged through the daemon, under --fatal-warnings: two objects that share a literal are linked by one command
// into one output, first compiled with PC-relative references to it (#5845), then with absolute ones, each twice, the
// second time unchanged. Every link must keep the literal once and say nothing, the first two by default. With
// --no-merge-strings it is there twice, and not a kept link's output.
static void daemon_test_strings(DaemonTest* test)
{
    static const char literal[] = "a literal both objects have";
    static const char first[] = "#include <stdio.h>\nvoid other(void);\nint main(void) { puts(\"a literal both objects have\"); other(); return 0; }\n";
    static const char second[] = "#include <stdio.h>\nvoid other(void) { puts(\"a literal both objects have\"); }\n";
    char ld_path[BUSTER_DAEMON_TEST_PATH_BYTES + 16];
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(ld_path, sizeof(ld_path), "--ld-path=%s", test->ld);
    snprintf(output, sizeof(output), "%s/strings", test->directory);
    snprintf(log, sizeof(log), "%s/strings.link", test->directory);
    snprintf(path, sizeof(path), "%s/strings-first.c", test->directory);
    bool written = daemon_test_write(path, first, sizeof(first) - 1);
    snprintf(path, sizeof(path), "%s/strings-second.c", test->directory);
    written = written && daemon_test_write(path, second, sizeof(second) - 1);
    daemon_test_expect(test, written, "the literal's sources are written", test->directory);
    char* link[] = { (char*)test->clang, "-no-pie", ld_path, "strings-first.o", "strings-second.o", "-o", "strings", "-Wl,--fatal-warnings", "-Wl,--merge-strings", NULL };
    for (uint32_t step = 0; written && step < 5; step += 1)
    {
        static const char* const whats[] = { "PC-relative", "PC-relative, unchanged", "absolute", "absolute, unchanged", "not to merge" };
        const bool merged = step < 4;
        if (step % 2 == 0 && merged)
        {
            char* compile[] = { (char*)test->clang, "-O1", step == 0 ? "-fPIE" : "-fno-pie", "-c", "strings-first.c", "strings-second.c", NULL };
            daemon_test_expect(test, daemon_test_spawn(test, compile, environ, NULL) == 0, "the literal's objects compile", whats[step]);
        }
        link[8] = step < 2 ? NULL : merged ? "-Wl,--merge-strings" : "-Wl,--no-merge-strings";
        daemon_test_expect(test, daemon_test_spawn(test, link, test->client_environment, log) == 0, "a link of literals succeeds", whats[step]);
        daemon_test_expect(test, daemon_test_count(log, "link-foreign") == 0 && daemon_test_count(log, "merge-strings") == 0, "a link says nothing of its literals", whats[step]);
        daemon_test_expect(test, daemon_test_count(output, literal) == (merged ? 1 : 2), "the output has the literal once merged and twice otherwise", whats[step]);
    }
}

// Edits of an equal size to a unit's unwind records alone, whose frame the linker writes without some of them (#5987):
// the unit has the losing copy of a COMDAT function, whose FDE drops, before the edited one; or the edit takes the
// function of an FDE away (R_X86_64_NONE, as ld.lld -r leaves it). The daemon's output must be a fresh link's bytes.
static void daemon_test_unwind(DaemonTest* test)
{
    static const char first[] =
        ".globl _start\n.section .text,\"ax\",@progbits\n_start: .cfi_startproc\n call edited\n mov $60, %eax\n xor %edi, %edi\n syscall\n.cfi_endproc\n"
        ".section .text.shared,\"axG\",@progbits,shared,comdat\n.weak shared\nshared: .cfi_startproc\n ret\n.cfi_endproc\n";
    static const char* const units[] = {
        ".section .text.shared,\"axG\",@progbits,shared,comdat\n.weak shared\nshared: .cfi_startproc\n ret\n.cfi_endproc\n"
        ".text\n.globl edited\nedited: .cfi_startproc\n .cfi_def_cfa_offset %s\n nop\n ret\n.cfi_endproc\n",
        ".text\n.globl edited\nedited: ret\nother: ret\n.quad other - .\n"
        ".section .eh_frame,\"a\",@unwind\n"
        ".long 20, 0\n.byte 1\n.asciz \"zR\"\n.byte 1, 0x78, 16, 1, 0x1b, 0x0c, 7, 8, 0x90, 1, 0, 0\n"
        ".long 16, 28, 0, 1, 0\n.reloc . - 12, R_X86_64_PC32, edited\n"
        ".long 16, 48, 0, 1, 0\n.reloc . - 12, %s\n",
    };
    static const char* const edits[][2] = {
        { "16", "24" },
        { "R_X86_64_PC32, other", "R_X86_64_NONE" },
    };
    static const char* const whats[] = { "a unit with a losing COMDAT function", "an edit that leaves an FDE without its function" };
    static const char* const options[] = { "-c", NULL };
    // Linked after the edited unit: a patch of the wrong size overwrites its records.
    static const char last[] = ".text\nlast: .cfi_startproc\n nop\n nop\n.cfi_endproc\n";
    char ld_path[PATH_MAX + 16];
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(ld_path, sizeof(ld_path), "--ld-path=%s", test->ld);
    snprintf(log, sizeof(log), "%s/unwind.link", test->directory);
    snprintf(path, sizeof(path), "%s/unwind-first.s", test->directory);
    bool ready = daemon_test_write(path, first, sizeof(first) - 1);
    snprintf(path, sizeof(path), "%s/unwind-last.s", test->directory);
    ready = ready && daemon_test_write(path, last, sizeof(last) - 1);
    ready = ready && daemon_test_build(test, "unwind-first.s", "unwind-first.o", options) && daemon_test_build(test, "unwind-last.s", "unwind-last.o", options);
    daemon_test_expect(test, ready, "the unwind edits' other units assemble", test->directory);
    for (uint32_t unit = 0; ready && unit < 2; unit += 1)
    {
        for (uint32_t edit = 0; edit < 2; edit += 1)
        {
            char source[1024];
            const int length = snprintf(source, sizeof(source), units[unit], edits[unit][edit]);
            snprintf(path, sizeof(path), "%s/unwind-edited.s", test->directory);
            const bool built = daemon_test_write(path, source, (uint64_t)length) && daemon_test_build(test, "unwind-edited.s", "unwind-edited.o", options);
            daemon_test_expect(test, built, "the edited unit assembles", whats[unit]);
            char* link[] = { (char*)test->clang, "-nostdlib", "-no-pie", ld_path, "unwind-first.o", "unwind-edited.o", "unwind-last.o", "-o", unit == 0 ? "unwind-0" : "unwind-1", NULL };
            daemon_test_expect(test, daemon_test_spawn(test, link, test->client_environment, log) == 0, "the unwind edit links through the daemon", whats[unit]);
            snprintf(path, sizeof(path), "%s/%s", test->directory, link[8]);
            link[8] = "unwind-fresh";
            daemon_test_expect(test, daemon_test_spawn(test, link, environ, log) == 0, "the unwind edit links without the daemon", whats[unit]);
            snprintf(fresh, sizeof(fresh), "%s/unwind-fresh", test->directory);
            daemon_test_expect(test, daemon_test_same_bytes(path, fresh), "the daemon's unwind records are the fresh link's bytes", whats[unit]);
        }
    }
}

// One byte can split a pair of folded functions. The report goes to the client even on a repeated request.
// A link with 64-bit far SHN_ABS symbols (#6921): editing a referencing .data atom in place must preserve checked
// patching (far_addresses) instead of truncating ABS64 to 32 bits, and changing an SHN_ABS symbol's value must
// invalidate and update both static and shared outputs to match a fresh link byte-for-byte.
static void daemon_test_absolutes(DaemonTest* test)
{
    static const char* const asm_opts[] = { "-fPIC", "-c", NULL };
    char abs_src[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char use_src[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char out_static[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh_static[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char out_shared[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh_shared[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(abs_src, sizeof(abs_src), "%s/abs6921_def.s", test->directory);
    snprintf(use_src, sizeof(use_src), "%s/abs6921_use.s", test->directory);
    snprintf(out_static, sizeof(out_static), "%s/abs6921-static", test->directory);
    snprintf(fresh_static, sizeof(fresh_static), "%s/abs6921-static-fresh", test->directory);
    snprintf(out_shared, sizeof(out_shared), "%s/abs6921-shared.so", test->directory);
    snprintf(fresh_shared, sizeof(fresh_shared), "%s/abs6921-shared-fresh.so", test->directory);
    snprintf(log, sizeof(log), "%s/abs6921.log", test->directory);
    const struct timespec tick = { .tv_nsec = 20000000 };
    static const char abs_v1[] = ".globl d_big6921, d_neg6921\n.set d_big6921, 0x123456789abc\n.set d_neg6921, 0xfedcba9876543210\n";
    static const char abs_v2[] = ".globl d_big6921, d_neg6921\n.set d_big6921, 0x112233445566\n.set d_neg6921, 0xfedcba9876543210\n";
    bool ok = daemon_test_write(abs_src, abs_v1, sizeof(abs_v1) - 1) &&
              daemon_test_build(test, "abs6921_def.s", "abs6921_def.o", asm_opts);
    for (uint32_t step = 0; ok && step < 2; step += 1)
    {
        if (step != 0)
        {
            nanosleep(&tick, NULL);
        }
        char text[512];
        const int len = snprintf(text, sizeof(text),
                                 ".data\n.Lq_tag: .quad %u\n.Lq_big: .quad d_big6921\n.Lq_neg: .quad d_neg6921\n"
                                 ".text\n.globl _start\n_start:\n"
                                 "  movq .Lq_big(%%rip), %%rax\n  movabsq $0x123456789abc, %%rcx\n  cmpq %%rcx, %%rax\n  jne 1f\n"
                                 "  movq .Lq_neg(%%rip), %%rax\n  movabsq $0xfedcba9876543210, %%rcx\n  cmpq %%rcx, %%rax\n  jne 1f\n"
                                 "  movq .Lq_tag(%%rip), %%rdi\n  jmp 2f\n1:\n  movl $99, %%edi\n2:\n  movl $60, %%eax\n  syscall\n",
                                 step == 0 ? 42u : 43u);
        ok = daemon_test_write(use_src, text, (uint64_t)len) &&
             daemon_test_build(test, "abs6921_use.s", "abs6921_use.o", asm_opts);
        char* link_daemon[] = { (char*)test->ld, "-static", "--incremental", "abs6921_def.o", "abs6921_use.o", "-o", "abs6921-static", NULL };
        char* link_fresh[] = { (char*)test->ld, "-static", "--incremental", "abs6921_def.o", "abs6921_use.o", "-o", "abs6921-static-fresh", NULL };
        char* run[] = { out_static, NULL };
        const bool linked = ok && daemon_test_spawn(test, link_daemon, test->client_environment, log) == 0 &&
                            daemon_test_spawn(test, link_fresh, environ, log) == 0;
        const int rc = linked ? daemon_test_spawn(test, run, environ, NULL) : -1;
        daemon_test_expect(test, linked && rc == (step == 0 ? 42 : 43) && daemon_test_same_bytes(out_static, fresh_static),
                           step == 0 ? "daemon seeds 64-bit SHN_ABS link (#6921)" : "daemon in-place .data edit keeps 64-bit ABS64 (#6921)", out_static);
    }
    if (ok)
    {
        char* sh_daemon[] = { (char*)test->ld, "-shared", "--incremental", "abs6921_def.o", "abs6921_use.o", "-o", "abs6921-shared.so", NULL };
        char* sh_fresh[] = { (char*)test->ld, "-shared", "--incremental", "abs6921_def.o", "abs6921_use.o", "-o", "abs6921-shared-fresh.so", NULL };
        const bool seeded_sh = daemon_test_spawn(test, sh_daemon, test->client_environment, log) == 0;
        nanosleep(&tick, NULL);
        const bool rebuilt = seeded_sh && daemon_test_write(abs_src, abs_v2, sizeof(abs_v2) - 1) &&
                             daemon_test_build(test, "abs6921_def.s", "abs6921_def.o", asm_opts);
        char* st_daemon[] = { (char*)test->ld, "-static", "--incremental", "abs6921_def.o", "abs6921_use.o", "-o", "abs6921-static", NULL };
        char* st_fresh[] = { (char*)test->ld, "-static", "--incremental", "abs6921_def.o", "abs6921_use.o", "-o", "abs6921-static-fresh", NULL };
        char* run[] = { out_static, NULL };
        const bool updated_st = rebuilt && daemon_test_spawn(test, st_daemon, test->client_environment, log) == 0 &&
                                daemon_test_spawn(test, st_fresh, environ, log) == 0 &&
                                daemon_test_spawn(test, run, environ, NULL) == 99 &&
                                daemon_test_same_bytes(out_static, fresh_static);
        daemon_test_expect(test, updated_st, "daemon SHN_ABS value edit invalidates static link (#6921)", out_static);
        const bool updated_sh = rebuilt && daemon_test_spawn(test, sh_daemon, test->client_environment, log) == 0 &&
                                daemon_test_spawn(test, sh_fresh, environ, log) == 0 &&
                                daemon_test_same_bytes(out_shared, fresh_shared);
        daemon_test_expect(test, updated_sh, "daemon SHN_ABS value edit invalidates shared link (#6921)", out_shared);
    }
}

// A -no-pie link with a canonical PLT function and GOT reads (#6626): relinking through the daemon after editing an
// object that keeps a GOT read, or that adds a GOT read to a direct-only canonical PLT, or that adds a direct address
// take to a GOT-only link, must match a fresh link byte-for-byte and agree on function pointer identity.
static void daemon_test_canonical_plt(DaemonTest* test)
{
    static const char* const pic_opts[] = { "-O1", "-fPIC", "-c", NULL };
    static const char* const nopie_opts[] = { "-O1", "-fno-pie", "-c", NULL };
    char lib_src[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char a_src[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char b_src[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char out_p[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char out_f[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char ld_path[BUSTER_DAEMON_TEST_PATH_BYTES + 16];
    char rpath_arg[BUSTER_DAEMON_TEST_PATH_BYTES + 16];
    char lib_dir[BUSTER_DAEMON_TEST_PATH_BYTES + 8];
    snprintf(lib_src, sizeof(lib_src), "%s/c6626_lib.c", test->directory);
    snprintf(a_src, sizeof(a_src), "%s/c6626_a.c", test->directory);
    snprintf(b_src, sizeof(b_src), "%s/c6626_b.c", test->directory);
    snprintf(out_p, sizeof(out_p), "%s/c6626-daemon", test->directory);
    snprintf(out_f, sizeof(out_f), "%s/c6626-fresh", test->directory);
    snprintf(log, sizeof(log), "%s/c6626.log", test->directory);
    snprintf(ld_path, sizeof(ld_path), "--ld-path=%s", test->ld);
    snprintf(rpath_arg, sizeof(rpath_arg), "-Wl,-rpath,%s", test->directory);
    snprintf(lib_dir, sizeof(lib_dir), "-L%s", test->directory);
    const struct timespec tick = { .tv_nsec = 20000000 };
    static const char lib_text[] =
        "int c6626_fn(int x) { return x + 10; }\n"
        "int (*c6626_lib_get(void))(int) { return c6626_fn; }\n";
    static const char a_canon[] =
        "extern int c6626_fn(int);\n"
        "extern int (*c6626_lib_get(void))(int);\n"
        "extern int (*c6626_other(void))(int);\n"
        "extern int c6626_tag(void);\n"
        "int main(void)\n"
        "{\n"
        "    int (*volatile v)(int) = c6626_fn;\n"
        "    int (*own)(int) = v;\n"
        "    int (*got)(int) = c6626_other();\n"
        "    if (own != c6626_lib_get()) return 1;\n"
        "    if (got != 0 && own != got) return 2;\n"
        "    if (own(5) != 15 || c6626_fn(5) != 15) return 3;\n"
        "    return c6626_tag();\n"
        "}\n";
    static const char a_nocanon[] =
        "extern int c6626_fn(int);\n"
        "extern int (*c6626_lib_get(void))(int);\n"
        "extern int (*c6626_other(void))(int);\n"
        "extern int c6626_tag(void);\n"
        "int main(void)\n"
        "{\n"
        "    if (c6626_other() != c6626_lib_get() || c6626_fn(5) != 15) return 4;\n"
        "    return c6626_tag();\n"
        "}\n";
    static const char* const b_variants[] = {
        "extern int c6626_fn(int);\nint (*c6626_other(void))(int) { return 0; }\nint c6626_tag(void) { return 41; }\n",
        "extern int c6626_fn(int);\nint (*c6626_other(void))(int) { return c6626_fn; }\nint c6626_tag(void) { return 42; }\n",
        "extern int c6626_fn(int);\nint (*c6626_other(void))(int) { return c6626_fn; }\nint c6626_tag(void) { return 43; }\n",
        "extern int c6626_fn(int);\nint (*c6626_other(void))(int) { return c6626_fn; }\nint c6626_tag(void) { return 44; }\n",
    };
    char* build_lib[] = { (char*)test->clang, "-O2", "-fPIC", "-shared", "-Wl,-soname,libc6626.so", "c6626_lib.c", "-o", "libc6626.so", NULL };
    bool ok = daemon_test_write(lib_src, lib_text, sizeof(lib_text) - 1) &&
              daemon_test_spawn(test, build_lib, environ, log) == 0;
    // Step 0: canonical-only (no GOT slot). Step 1: add GOT read (must invalidate and allocate GLOB_DAT).
    // Step 2: keep GOT read and edit tag (in-place patch). Step 3: switch a.c to non-canonical then back to canonical.
    for (uint32_t step = 0; ok && step < 4; step += 1)
    {
        if (step != 0)
        {
            nanosleep(&tick, NULL);
        }
        const char* const a_text = step == 3 ? a_nocanon : a_canon;
        const char* const b_text = b_variants[step];
        ok = daemon_test_write(a_src, a_text, strlen(a_text)) &&
             daemon_test_write(b_src, b_text, strlen(b_text)) &&
             daemon_test_build(test, "c6626_a.c", "c6626_a.o", nopie_opts) &&
             daemon_test_build(test, "c6626_b.c", "c6626_b.o", pic_opts);
        char* link_d[] = { (char*)test->clang, "-no-pie", ld_path, "c6626_a.o", "c6626_b.o", lib_dir, "-lc6626", rpath_arg, "-o", "c6626-daemon", NULL };
        char* link_f[] = { (char*)test->clang, "-no-pie", ld_path, "c6626_a.o", "c6626_b.o", lib_dir, "-lc6626", rpath_arg, "-o", "c6626-fresh", NULL };
        char* run[] = { out_p, NULL };
        const bool linked = ok && daemon_test_spawn(test, link_d, test->client_environment, log) == 0 &&
                            daemon_test_spawn(test, link_f, environ, log) == 0;
        const int rc = linked ? daemon_test_spawn(test, run, environ, NULL) : -1;
        daemon_test_expect(test, linked && rc == (int)(41 + step) && daemon_test_same_bytes(out_p, out_f),
                           "daemon relink matches fresh link for canonical PLT + GOT (#6626)", out_p);
    }
}

static void daemon_test_icf(DaemonTest* test)
{
    static const char* const options[] = { "-c", NULL };
    char source[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(source, sizeof(source), "%s/icf.s", test->directory);
    snprintf(output, sizeof(output), "%s/icf", test->directory);
    snprintf(fresh, sizeof(fresh), "%s/icf-fresh", test->directory);
    snprintf(log, sizeof(log), "%s/icf.log", test->directory);
    for (uint32_t edit = 0; edit < 2; edit += 1)
    {
        char text[256];
        const int length = snprintf(text, sizeof(text), ".section .text.first,\"ax\",@progbits\n.globl _start\n_start: ret\n"
                                    ".section .text.other,\"ax\",@progbits\nother: %s\n", edit == 0 ? "ret" : "nop");
        const bool built = daemon_test_write(source, text, (uint64_t)length) && daemon_test_build(test, "icf.s", "icf.o", options);
        daemon_test_expect(test, built, "assemble the ICF edit", source);
        char* link[] = { (char*)test->ld, "--icf=all", "icf.o", "-o", "icf", NULL, NULL };
        const bool linked = built && daemon_test_spawn(test, link, test->client_environment, log) == 0;
        link[4] = "icf-fresh";
        const bool exact = linked && daemon_test_spawn(test, link, environ, log) == 0 && daemon_test_same_bytes(output, fresh);
        daemon_test_expect(test, exact, "the ICF edit matches a fresh link", output);
        for (uint32_t pass = 0; exact && pass < 4; pass += 1)
        {
            link[5] = pass < 2 ? "--print-icf-sections" : "-print-icf-sections";
            const int status = daemon_test_spawn(test, link, test->client_environment, log);
            uint64_t size = 0;
            char* report = daemon_test_read(log, &size);
            const bool printed = report != NULL && memmem(report, size, "(.text.other)", 13) != NULL;
            free(report);
            daemon_test_expect(test, status == 0 && printed == (edit == 0), "the client prints the current folds", log);
        }
    }
}

// A unit of the edits of one or two units before a relink (daemon_test_pairs): what an edit gives it. A null string is the
// unit's own, the same in every edit.
typedef struct DaemonTestUnit DaemonTestUnit;
struct DaemonTestUnit
{
    // The no-ops in its two functions, the first of which an exception passes through.
    uint32_t nops[2];
    // What the second function's unwind records say: its frame's bytes, and a directive for its CIE.
    uint32_t cfa;
    const char* cie;
    // Its string literals, the one that a distance in .rodata is to, by the section's symbol, and the one that a pointer in
    // .data is to; and their section's alignment, 1 if 0.
    const char* texts[3];
    uint32_t picked;
    uint32_t pointed;
    uint32_t alignment;
    // More assembly, at the start: its symbols are the first in every edit.
    const char* more;
    // Compiled from C with debug information, whose literals and addresses these are, rather than assembled.
    bool compiled;
};

// An edit of `count` of two units of a program before one relink: `kind` is clang's -pie, -no-pie or -shared, `option` the
// linker's, and `patched` whether the daemon patches it, and the edit back, rather than link in full.
typedef struct DaemonTestPair DaemonTestPair;
struct DaemonTestPair
{
    const char* what;
    const char* kind;
    const char* option;
    uint32_t count;
    bool patched;
    DaemonTestUnit before[2];
    DaemonTestUnit after[2];
};

// One of what a link merges by default, both, and neither.
#define BUSTER_DAEMON_TEST_MERGE "--merge-strings,--no-dedup-unwind"
#define BUSTER_DAEMON_TEST_POOL "--dedup-unwind,--no-merge-strings"
#define BUSTER_DAEMON_TEST_BOTH "--merge-strings,--dedup-unwind"
#define BUSTER_DAEMON_TEST_PLAIN "--no-merge-strings,--no-dedup-unwind"
// References that no loaded section has, for the object to have the symbols whichever the edit uses.
#define BUSTER_DAEMON_TEST_PERSONS ".section .note.names,\"\",@progbits\n.quad person_one, person_two\n"
#define BUSTER_DAEMON_TEST_FRAME(target) ".section .note.names,\"\",@progbits\n.quad .eh_frame, person_one\n.section .rodata,\"a\"\n.long " target " - .\n"
// Two functions of a section, the later one's records first, which start together once the first has no bytes: .eh_frame_hdr
// has those of one address in the order of their records.
#define BUSTER_DAEMON_TEST_TIE(first, second) \
    ".section .text.tie,\"ax\",@progbits\n.subsection 1\n.cfi_startproc\n.fill " second ", 1, 0x90\n.cfi_endproc\n.subsection 0\n.cfi_startproc\n.fill " first ", 1, 0x90\n.cfi_endproc\n"
// Two constants of 8 bytes, a pointer to a place among them, and a string of 4-byte characters.
#define BUSTER_DAEMON_TEST_CONSTANTS(first, second, place, letter) \
    ".section .rodata.cst8,\"aM\",@progbits,8\n.balign 8\n.quad " first ", " second "\n.data\n.balign 8\n.quad .rodata.cst8+" place "\n" \
    ".section .rodata.str4.4,\"aMS\",@progbits,4\n.balign 4\n.long 'w', '" letter "', 0\n"
#define BUSTER_DAEMON_TEST_LONG "a string of more than sixty-four bytes, whose last letters are past a vector's: "

static const DaemonTestPair daemon_test_pairs[] = {
    // A function moves in its section, so its unit's entries in .eh_frame_hdr change: one unit's, or both units' (#5873).
    { "a moved function", "-pie", BUSTER_DAEMON_TEST_PLAIN ",--incremental", 1, true, { { .nops = { 16, 64 } } }, { { .nops = { 48, 32 } } } },
    { "a moved function in both units", "-pie", BUSTER_DAEMON_TEST_PLAIN ",--incremental", 2, true, { { .nops = { 16, 64 } }, { .nops = { 16, 64 } } }, { { .nops = { 48, 32 } }, { .nops = { 40, 40 } } } },
    { "a moved function in both units", "-no-pie", "--incremental", 2, true, { { .nops = { 16, 64 } }, { .nops = { 16, 64 } } }, { { .nops = { 48, 32 } }, { .nops = { 40, 40 } } } },
    { "a moved function in both units", "-shared", "--incremental", 2, true, { { .nops = { 16, 64 } }, { .nops = { 16, 64 } } }, { { .nops = { 48, 32 } }, { .nops = { 40, 40 } } } },
    { "functions that start together", "-pie", BUSTER_DAEMON_TEST_PLAIN, 1, false, { { .nops = { 1, 1 }, .more = BUSTER_DAEMON_TEST_TIE("4", "8") } }, { { .nops = { 1, 1 }, .cfa = 24, .more = BUSTER_DAEMON_TEST_TIE("0", "12") } } },
    { "functions that start together in both units", "-pie", BUSTER_DAEMON_TEST_POOL, 2, false, { { .more = BUSTER_DAEMON_TEST_TIE("4", "8") }, { .more = BUSTER_DAEMON_TEST_TIE("4", "8") } },
      { { .cfa = 24, .more = BUSTER_DAEMON_TEST_TIE("0", "12") }, { .cfa = 24, .more = BUSTER_DAEMON_TEST_TIE("0", "12") } } },
    { "functions that move toward each other", "-pie", BUSTER_DAEMON_TEST_POOL, 2, true, { { .more = BUSTER_DAEMON_TEST_TIE("4", "8") }, { .more = BUSTER_DAEMON_TEST_TIE("4", "8") } },
      { { .cfa = 24, .more = BUSTER_DAEMON_TEST_TIE("1", "11") }, { .cfa = 24, .more = BUSTER_DAEMON_TEST_TIE("1", "11") } } },
    // A pooled frame's records: the first unit keeps its CIEs, and the second has none in the output.
    { "both units' unwind records", "-pie", BUSTER_DAEMON_TEST_POOL, 2, true, { { .cfa = 16 }, { .cfa = 16 } }, { { .cfa = 24 }, { .cfa = 32 } } },
    { "both units' unwind records", "-no-pie", BUSTER_DAEMON_TEST_POOL, 2, true, { { .cfa = 16 }, { .cfa = 16 } }, { { .cfa = 24 }, { .cfa = 32 } } },
    { "both units' unwind records", "-shared", BUSTER_DAEMON_TEST_POOL, 2, true, { { .cfa = 16 }, { .cfa = 16 } }, { { .cfa = 24 }, { .cfa = 32 } } },
    { "unwind records without a header", "-pie", BUSTER_DAEMON_TEST_POOL ",--no-eh-frame-hdr", 2, true, { { .cfa = 16 }, { .cfa = 16 } }, { { .cfa = 24 }, { .cfa = 32 } } },
    { "the records of two CIEs", "-pie", BUSTER_DAEMON_TEST_POOL, 2, true, { { .cfa = 16, .cie = ".cfi_personality 0x1b, person_one" }, { .cfa = 16, .cie = ".cfi_personality 0x1b, person_one" } },
      { { .cfa = 24, .cie = ".cfi_personality 0x1b, person_one" }, { .cfa = 32, .cie = ".cfi_personality 0x1b, person_one" } } },
    { "the records of a frame that a symbol is in", "-pie", BUSTER_DAEMON_TEST_POOL, 2, true, { { .cfa = 16 }, { .cfa = 16, .more = ".section .eh_frame,\"a\",@unwind\nmark:\n" } },
      { { .cfa = 24 }, { .cfa = 32, .more = ".section .eh_frame,\"a\",@unwind\nmark:\n" } } },
    { "a moved function in pooled frames", "-pie", BUSTER_DAEMON_TEST_POOL ",--incremental", 2, true, { { .nops = { 16, 64 } }, { .nops = { 16, 64 } } }, { { .nops = { 48, 32 } }, { .nops = { 40, 40 } } } },
    { "a CIE's bytes", "-pie", BUSTER_DAEMON_TEST_POOL, 1, false, { { .cfa = 16, .cie = ".cfi_return_column 17" }, { .cfa = 16, .cie = ".cfi_return_column 17" } }, { { .cfa = 24, .cie = ".cfi_return_column 18" } } },
    { "a CIE's personality", "-pie", BUSTER_DAEMON_TEST_POOL, 1, false, { { .cfa = 16, .cie = ".cfi_personality 0x1b, person_one", .more = BUSTER_DAEMON_TEST_PERSONS }, { .cie = ".cfi_personality 0x1b, person_one" } },
      { { .cfa = 24, .cie = ".cfi_personality 0x1b, person_two", .more = BUSTER_DAEMON_TEST_PERSONS } } },
    // The second unit's frame keeps its CIEs when something refers to a place in it, and not otherwise.
    { "a new reference to a frame", "-pie", BUSTER_DAEMON_TEST_POOL, 2, false, { { .cfa = 16 }, { .more = BUSTER_DAEMON_TEST_FRAME("person_one") } }, { { .cfa = 24 }, { .more = BUSTER_DAEMON_TEST_FRAME(".eh_frame") } } },
    { "a moved personality", "-pie", BUSTER_DAEMON_TEST_POOL ",--incremental,--no-eh-frame-hdr", 1, false, { { .nops = { 16, 64 } }, { .cie = ".cfi_personality 0x1b, a_second" } }, { { .nops = { 48, 32 } } } },
    // A string that only one unit has keeps its place in the pool.
    { "a string's letter", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, true, { { .texts = { "one letter" } } }, { { .texts = { "one better" } } } },
    { "a string's letter", "-no-pie", BUSTER_DAEMON_TEST_MERGE, 1, true, { { .texts = { "one letter" } } }, { { .texts = { "one better" } } } },
    { "a string's letter", "-shared", BUSTER_DAEMON_TEST_MERGE, 1, true, { { .texts = { "one letter" } } }, { { .texts = { "one better" } } } },
    { "a string much like the other unit's", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, true, { { .texts = { "seat" } }, { .texts = { "sand", "send", "lent" } } }, { { .texts = { "sent" } } } },
    { "both units' strings", "-pie", BUSTER_DAEMON_TEST_MERGE, 2, true, { { .texts = { "x", "", BUSTER_DAEMON_TEST_LONG "z" } }, { .texts = { BUSTER_DAEMON_TEST_LONG "?-", "yy", "" } } },
      { { .texts = { "w", "", "A" BUSTER_DAEMON_TEST_LONG } }, { .texts = { BUSTER_DAEMON_TEST_LONG "!+", "vv", "" } } } },
    { "aligned strings", "-pie", BUSTER_DAEMON_TEST_MERGE, 2, true, { { .texts = { "aligned", "at", "eight" }, .alignment = 8 }, { .texts = { "the other", "too", "yes" }, .alignment = 8 } },
      { { .texts = { "alinged", "it", "fight" }, .alignment = 8 }, { .texts = { "the ether", "two", "yet" }, .alignment = 8 } } },
    { "a string that a pool of another alignment has", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, true, { { .texts = { "here" } }, { .texts = { "there", "too" }, .alignment = 8 } }, { { .texts = { "too?" } } } },
    { "a reference to another string", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, true, { { .texts = { "first", "second", "third" }, .picked = 0 } }, { { .texts = { "first", "second", "third" }, .picked = 2 } } },
    // The second unit's section isn't the pool's first, and one of its strings is before the others in the pool.
    { "references to other strings, and their letters", "-no-pie", BUSTER_DAEMON_TEST_MERGE, 2, true, { { .texts = { "first", "second", "third" }, .picked = 1 }, { .texts = { "4th", "first", "6th" }, .picked = 2, .pointed = 2 } },
      { { .texts = { "first", "second", "thorn" }, .picked = 2 }, { .texts = { "fth", "first", "6th" }, .picked = 1, .pointed = 1 } } },
    { "both units' strings to one in pools of two alignments", "-pie", BUSTER_DAEMON_TEST_MERGE, 2, true, { { .texts = { "red" } }, { .texts = { "rod", "at" }, .alignment = 8, .picked = 1 } },
      { { .texts = { "rid" } }, { .texts = { "rid", "it" }, .alignment = 8, .picked = 1 } } },
    { "a pointer that the loader relocates", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, false, { { .texts = { "first", "second", "third" }, .pointed = 0 } }, { { .texts = { "first", "second", "third" }, .pointed = 2 } } },
    { "code beside merged constants", "-pie", BUSTER_DAEMON_TEST_MERGE, 2, true, { { .more = BUSTER_DAEMON_TEST_CONSTANTS("5", "7", "8", "a") }, { .more = BUSTER_DAEMON_TEST_CONSTANTS("7", "9", "0", "a") } },
      { { .cfa = 24, .more = BUSTER_DAEMON_TEST_CONSTANTS("5", "7", "8", "a") }, { .cfa = 32, .more = BUSTER_DAEMON_TEST_CONSTANTS("7", "9", "0", "a") } } },
    { "references to other constants", "-no-pie", BUSTER_DAEMON_TEST_MERGE, 2, true, { { .more = BUSTER_DAEMON_TEST_CONSTANTS("5", "7", "8", "a") }, { .more = BUSTER_DAEMON_TEST_CONSTANTS("7", "9", "0", "a") } },
      { { .cfa = 24, .more = BUSTER_DAEMON_TEST_CONSTANTS("5", "7", "0", "a") }, { .cfa = 24, .more = BUSTER_DAEMON_TEST_CONSTANTS("7", "9", "12", "a") } } },
    // Edits after which a fresh link's pool has other places.
    { "a constant that no other unit has", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, false, { { .more = BUSTER_DAEMON_TEST_CONSTANTS("5", "7", "8", "a") }, { .more = BUSTER_DAEMON_TEST_CONSTANTS("7", "9", "0", "a") } },
      { { .cfa = 24, .more = BUSTER_DAEMON_TEST_CONSTANTS("6", "7", "8", "a") } } },
    { "a letter of 4 bytes", "-pie", BUSTER_DAEMON_TEST_MERGE, 2, false, { { .more = BUSTER_DAEMON_TEST_CONSTANTS("5", "7", "8", "a") }, { .more = BUSTER_DAEMON_TEST_CONSTANTS("7", "9", "0", "b") } },
      { { .cfa = 24, .more = BUSTER_DAEMON_TEST_CONSTANTS("5", "7", "8", "c") }, { .cfa = 24, .more = BUSTER_DAEMON_TEST_CONSTANTS("7", "9", "0", "d") } } },
    { "a string that the other unit has", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, false, { { .texts = { "shared" } }, { .texts = { "shared" } } }, { { .texts = { "shaded" } } } },
    { "a string to one that the other unit has", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, false, { { .texts = { "tea" } }, { .texts = { "ten" } } }, { { .texts = { "ten" } } } },
    { "both units' strings to one", "-pie", BUSTER_DAEMON_TEST_MERGE, 2, false, { { .texts = { "red" } }, { .texts = { "rod" } } }, { { .texts = { "rid" } }, { .texts = { "rid" } } } },
    { "two strings that change places", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, false, { { .texts = { "left", "wing" } } }, { { .texts = { "wing", "left" } } } },
    { "two strings of a unit to one", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, false, { { .texts = { "left", "wing" } } }, { { .texts = { "ring", "ring" } } } },
    { "a string's end that moves", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, false, { { .texts = { "ab", "cdef" } } }, { { .texts = { "abc", "def" } } } },
    { "a string's end that moves without a symbol", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, false, { { .texts = { "first", "second", "ab\\000cdef" } } }, { { .texts = { "first", "second", "abc\\000def" } } } },
    { "a string of a section kept whole", "-pie", BUSTER_DAEMON_TEST_MERGE, 1, false, { { .texts = { "one letter" }, .more = ".globl wide\n.type wide, @object\n.set wide, .La0\n.size wide, 20\n" } },
      { { .texts = { "one better" }, .more = ".globl wide\n.type wide, @object\n.set wide, .La0\n.size wide, 20\n" } } },
    { "a symbol that moves in a string", "-pie", BUSTER_DAEMON_TEST_MERGE, 2, false, { { .texts = { "one letter" } }, { .more = ".globl inside\n.type inside, @object\n.set inside, .Lb0 + 4\n" } },
      { { .texts = { "one better" } }, { .more = ".globl inside\n.type inside, @object\n.set inside, .Lb0 + 5\n" } } },
    // Both options, and what a compiler makes: the literals' addresses are in the debug information.
    { "strings and unwind records", "-pie", BUSTER_DAEMON_TEST_BOTH, 2, true, { { .cfa = 16, .texts = { "here" } }, { .cfa = 16, .texts = { "gone" } } }, { { .cfa = 24, .texts = { "hire" } }, { .cfa = 32, .texts = { "gene" } } } },
    { "strings and moved functions", "-pie", BUSTER_DAEMON_TEST_BOTH ",--incremental", 2, true, { { .nops = { 16, 64 }, .texts = { "here" } }, { .nops = { 16, 64 }, .texts = { "gone" } } },
      { { .nops = { 48, 32 }, .texts = { "hire" } }, { .nops = { 40, 40 }, .texts = { "gene" } } } },
    { "a compiled unit's strings", "-pie", BUSTER_DAEMON_TEST_BOTH, 2, true, { { .texts = { "here" }, .compiled = true }, { .texts = { "gone" }, .compiled = true } },
      { { .texts = { "hire" }, .compiled = true }, { .texts = { "gene" }, .compiled = true } } },
    { "a compiled unit's strings", "-no-pie", BUSTER_DAEMON_TEST_BOTH, 2, true, { { .texts = { "here" }, .compiled = true }, { .texts = { "gone" }, .compiled = true } },
      { { .texts = { "hire" }, .compiled = true }, { .texts = { "gene" }, .compiled = true } } },
};

#define BUSTER_DAEMON_TEST_PAIRS (sizeof(daemon_test_pairs) / sizeof(daemon_test_pairs[0]))

// The program that the units are in: whether an exception passes through each one's first function, and what its strings are.
static const char daemon_test_pair_source[] =
    "extern \"C\" int printf(const char*, ...);\n"
    "#pragma GCC visibility push(hidden)\n"
    "extern \"C\" { void a_first(void); void b_first(void); int a_second(void); int b_second(void); void thrower(void) { throw 1; }\n"
    "const char* a_text(int); const char* b_text(int); const char* a_picked(void); const char* b_picked(void); extern const char *a_pointer, *b_pointer;\n"
    "void person_one(void) {} void person_two(void) { thrower(); } }\n"
    "#pragma GCC visibility pop\n"
    "extern \"C\" int entry(void)\n"
    "{\n"
    "    int caught = 0;\n"
    "    try { a_first(); } catch (int) { caught += 1; }\n"
    "    try { b_first(); } catch (int) { caught += 2; }\n"
    "    printf(\"caught %d, %d %d\\n\", caught, a_second(), b_second());\n"
    "    for (int i = 0; i < 3; i += 1) printf(\"%s|%s\\n\", a_text(i), b_text(i));\n"
    "    printf(\"%s|%s|%s|%s\\n\", a_picked(), b_picked(), a_pointer, b_pointer);\n"
    "    return caught != 3;\n"
    "}\n"
    "int main(void) { return entry(); }\n";

// Writes unit `u` ("a" or "b") as an edit has it and makes pair-a.o or pair-b.o of it.
static bool daemon_test_pair_unit(const DaemonTest* test, uint32_t u, const DaemonTestUnit* unit)
{
    static const char* const assembled[] = { "-c", NULL };
    static const char* const compiled[] = { "-O1", "-g", "-fPIC", "-c", NULL };
    static const char* const own[2][3] = { { "a's first", "a's second", "a's third" }, { "b's first", "b's second", "b's third" } };
    const char name = u == 0 ? 'a' : 'b';
    const char* texts[3];
    char source[2 * BUSTER_DAEMON_TEST_OUTPUT_BYTES];
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char object[32];
    for (uint32_t i = 0; i < 3; i += 1)
    {
        texts[i] = unit->texts[i] != NULL ? unit->texts[i] : own[u][i];
    }
    const uint32_t alignment = unit->alignment != 0 ? unit->alignment : 1;
    // Where the string that the distance is to starts in its section, whose own symbol the distance names.
    uint32_t picked = 0;
    for (uint32_t i = 0; i < unit->picked; i += 1)
    {
        picked = (picked + (uint32_t)strlen(texts[i]) + 1 + alignment - 1) / alignment * alignment;
    }
    int length = 0;
    if (unit->compiled)
    {
        length = snprintf(source, sizeof(source),
                          "#pragma GCC visibility push(hidden)\nvoid thrower(void);\nvoid %c_first(void) { thrower(); __asm__ volatile(\"\"); }\nint %c_second(void) { return %u; }\n"
                          "const char* %c_text(int i) { const char* r = \"%s\"; if (i == 1) r = \"%s\"; if (i == 2) r = \"%s\"; return r; }\n"
                          "const char* %c_picked(void) { return \"%s\"; }\nconst char* %c_pointer = \"%s\";\n",
                          name, name, unit->nops[0], name, texts[0], texts[1], texts[2], name, texts[unit->picked], name, texts[unit->pointed]);
    }
    else
    {
        length = snprintf(source, sizeof(source),
                          "%s.text\n"
                          ".globl %c_first\n%c_first: .cfi_startproc\n push %%rbx\n .cfi_adjust_cfa_offset 8\n .fill %u, 1, 0x90\n call thrower@PLT\n"
                          " pop %%rbx\n .cfi_adjust_cfa_offset -8\n ret\n .cfi_endproc\n"
                          ".globl %c_second\n%c_second: .cfi_startproc\n %s\n nop\n .cfi_def_cfa_offset %u\n .fill %u, 1, 0x90\n mov $%u, %%eax\n ret\n .cfi_endproc\n"
                          ".globl %c_text\n%c_text: .cfi_startproc\n lea .L%c0(%%rip), %%rax\n sub $1, %%edi\n js 1f\n lea .L%c1(%%rip), %%rax\n sub $1, %%edi\n js 1f\n"
                          " lea .L%c2(%%rip), %%rax\n1: ret\n .cfi_endproc\n"
                          ".globl %c_picked\n%c_picked: .cfi_startproc\n lea distance(%%rip), %%rcx\n movslq (%%rcx), %%rax\n add %%rcx, %%rax\n ret\n .cfi_endproc\n"
                          ".section .rodata,\"a\"\n.balign 4\ndistance: .long .rodata.str1.%u + %u - .\n"
                          ".data\n.balign 8\n.globl %c_pointer\n%c_pointer: .quad .L%c%u\n"
                          ".section .rodata.str1.%u,\"aMS\",@progbits,1\n.balign %u\n.L%c0: .asciz \"%s\"\n.balign %u\n.L%c1: .asciz \"%s\"\n.balign %u\n.L%c2: .asciz \"%s\"\n"
                          ".section .note.GNU-stack,\"\",@progbits\n",
                          unit->more != NULL ? unit->more : "", name, name, unit->nops[0], name, name, unit->cie != NULL ? unit->cie : "", unit->cfa != 0 ? unit->cfa : 16, unit->nops[1], unit->nops[0] + unit->cfa,
                          name, name, name, name, name, name, name, alignment, picked, name, name, name, unit->pointed, alignment, alignment, name, texts[0], alignment, name,
                          texts[1], alignment, name, texts[2]);
    }
    snprintf(path, sizeof(path), "%s/pair-%c.%s", test->directory, name, unit->compiled ? "c" : "s");
    snprintf(object, sizeof(object), "pair-%c.o", name);
    return length > 0 && (size_t)length < sizeof(source) && daemon_test_write(path, source, (uint64_t)length) &&
           daemon_test_build(test, path, object, unit->compiled ? compiled : assembled);
}

// Links the program of the pairs into `output`, with --time, whose lines only a full link prints: `full` says whether it
// did. Prints the log of a link that fails.
static bool daemon_test_pair_link(DaemonTest* test, const DaemonTestPair* pair, bool daemon, const char* output, bool* full)
{
    char ld_path[PATH_MAX + 16];
    char option[128];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(ld_path, sizeof(ld_path), "--ld-path=%s", test->ld);
    snprintf(option, sizeof(option), "-Wl,--time%s%s", pair->option != NULL ? "," : "", pair->option != NULL ? pair->option : "");
    snprintf(log, sizeof(log), "%s/pair.link", test->directory);
    char* arguments[] = { (char*)test->clang, (char*)pair->kind, ld_path, option, "pair-a.o", "pair-b.o", "pair-main.o", "-lstdc++", "-o", (char*)output, NULL };
    const bool result = daemon_test_spawn(test, arguments, daemon ? test->client_environment : environ, log) == 0;
    uint64_t length = 0;
    char* text = daemon_test_read(log, &length);
    *full = text != NULL && memmem(text, length, "write", 5) != NULL;
    if (!result)
    {
        printf("  daemon: link of %s failed:\n%.*s\n", output, (int)(length < 2048 ? length : 2048), text != NULL ? text : "");
    }
    free(text);
    return result;
}

// Each edit of the pairs: the program linked by the daemon, edited, and linked by it again. The output must be a fresh
// link's bytes and run as it does, and the daemon must have patched it, or linked in full, as the edit asks. Then the edit
// back, by the state that the first left, which must give the first output's bytes the same way.
static void daemon_test_edits(DaemonTest* test)
{
    static const char* const options[] = { "-O1", "-fPIC", "-c", NULL };
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(path, sizeof(path), "%s/pair-main.cc", test->directory);
    const bool ready = daemon_test_write(path, daemon_test_pair_source, sizeof(daemon_test_pair_source) - 1) && daemon_test_build(test, "pair-main.cc", "pair-main.o", options);
    daemon_test_expect(test, ready, "the program of the edited pairs compiles", test->directory);
    for (uint32_t i = 0; ready && i < BUSTER_DAEMON_TEST_PAIRS; i += 1)
    {
        const DaemonTestPair* pair = &daemon_test_pairs[i];
        const bool shared = strcmp(pair->kind, "-shared") == 0;
        char what[256];
        char output[64];
        char patched[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        char fresh[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        snprintf(what, sizeof(what), "%s, %s %s", pair->what, pair->kind, pair->option != NULL ? pair->option : "plain");
        snprintf(output, sizeof(output), "pair-%u", i);
        snprintf(patched, sizeof(patched), "%s/%s", test->directory, output);
        snprintf(fresh, sizeof(fresh), "%s/pair-fresh", test->directory);
        bool full = false;
        bool linked = daemon_test_pair_unit(test, 0, &pair->before[0]) && daemon_test_pair_unit(test, 1, &pair->before[1]) && daemon_test_pair_link(test, pair, true, output, &full);
        daemon_test_expect(test, linked && full, "the pair links through the daemon in full", what);
        uint64_t seed_length = 0;
        char* seed = daemon_test_read(patched, &seed_length);
        DaemonTestRun before = { 0 };
        daemon_test_resize_run(test, output, shared, &before);
        for (uint32_t u = 0; linked && u < pair->count; u += 1)
        {
            linked = daemon_test_pair_unit(test, u, &pair->after[u]);
        }
        linked = linked && daemon_test_pair_link(test, pair, true, output, &full);
        daemon_test_expect(test, linked, "the edited pair links through the daemon", what);
        daemon_test_expect(test, full != pair->patched, pair->patched ? "the daemon patches the edited pair" : "the daemon links the edited pair in full", what);
        linked = linked && daemon_test_pair_link(test, pair, false, "pair-fresh", &full);
        daemon_test_expect(test, linked, "the edited pair links without the daemon", what);
        if (linked)
        {
            DaemonTestRun after = { 0 };
            DaemonTestRun reference = { 0 };
            daemon_test_resize_run(test, output, shared, &after);
            daemon_test_resize_run(test, "pair-fresh", shared, &reference);
            daemon_test_expect(test, daemon_test_same_bytes(patched, fresh), "the edited pair's output is the fresh link's bytes", what);
            // No exception is caught without a header, by any link's output.
            const bool runs = strstr(pair->option, "--no-eh-frame-hdr") == NULL;
            daemon_test_expect(test, (reference.status == 0) == runs && daemon_test_same_run(&after, &reference), "the edited pair's output runs as the fresh link's", what);
            daemon_test_expect(test, !runs || !daemon_test_same_run(&before, &after), "the pair's edit shows in the run", what);
            for (uint32_t u = 0; linked && u < pair->count; u += 1)
            {
                linked = daemon_test_pair_unit(test, u, &pair->before[u]);
            }
            linked = linked && daemon_test_pair_link(test, pair, true, output, &full);
            daemon_test_expect(test, linked && full != pair->patched, pair->patched ? "the daemon patches the edit back" : "the daemon links the edit back in full", what);
            uint64_t length = 0;
            char* bytes = daemon_test_read(patched, &length);
            daemon_test_expect(test, bytes != NULL && seed != NULL && length == seed_length && memcmp(bytes, seed, length) == 0, "the edit back gives the first link's bytes", what);
            free(bytes);
        }
        free(seed);
    }
}

// An edit of what one place refers to (#5885), in an object that names every symbol whichever it uses, so that its symbol
// table stays. The daemon may patch it only if the output has what the new reference reads, and must refuse it where a
// fresh link does.
typedef enum DaemonTestReferenceResult
{
    BUSTER_DAEMON_TEST_REFERENCE_PATCHED,
    BUSTER_DAEMON_TEST_REFERENCE_FULL,
    BUSTER_DAEMON_TEST_REFERENCE_REFUSED,
} DaemonTestReferenceResult;

typedef struct DaemonTestReference DaemonTestReference;
struct DaemonTestReference
{
    const char* what;
    const char* kind;
    const char* before;
    const char* after;
    DaemonTestReferenceResult result;
    // An option of the first link alone, or null.
    const char* option;
};

// What `pick` does with a symbol: calls it, loads it, loads it through the GOT (by a load that relaxes, and by one that
// doesn't), loads it by its absolute address, or loads a thread-local by a descriptor, the last two with a number to add.
// Each of a use's texts has one size.
#define BUSTER_DAEMON_TEST_CALL(name) "call " name "@PLT\n"
#define BUSTER_DAEMON_TEST_LOAD(name) "leaq " name "(%rip), %rax\nmovl (%rax), %eax\n"
#define BUSTER_DAEMON_TEST_GOT(name) "movq " name "@GOTPCREL(%rip), %rax\nmovl (%rax), %eax\n"
#define BUSTER_DAEMON_TEST_PUSH(name) "pushq " name "@GOTPCREL(%rip)\npopq %rax\nmovl (%rax), %eax\n"
#define BUSTER_DAEMON_TEST_ADDRESS(name, number) "movabsq $" name ", %rax\nmovl (%rax), %eax\naddl $" number ", %eax\n"
#define BUSTER_DAEMON_TEST_DESCRIPTOR(name, number) \
    "leaq " name "@tlsdesc(%rip), %rax\ncall *" name "@tlscall(%rax)\naddq %fs:0, %rax\nmovl (%rax), %eax\naddl $" number ", %eax\n"

static const DaemonTestReference daemon_test_references[] = {
    // A descriptor's pair is made by a full link, whatever other pair or slot the symbol has. `own_general` has the other
    // dialect's, which reference-uses.c gives it, and `own_both` has it beside the one that the edit keeps.
    { "a descriptor of another symbol", "-shared", BUSTER_DAEMON_TEST_DESCRIPTOR("own_one", "0"), BUSTER_DAEMON_TEST_DESCRIPTOR("own_two", "0"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "a descriptor of another hidden symbol", "-shared", BUSTER_DAEMON_TEST_DESCRIPTOR("hidden_one", "0"), BUSTER_DAEMON_TEST_DESCRIPTOR("hidden_two", "0"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "a descriptor of another import", "-shared", BUSTER_DAEMON_TEST_DESCRIPTOR("import_one", "0"), BUSTER_DAEMON_TEST_DESCRIPTOR("import_two", "0"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "a descriptor of another import", "-pie", BUSTER_DAEMON_TEST_DESCRIPTOR("import_one", "0"), BUSTER_DAEMON_TEST_DESCRIPTOR("import_two", "0"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "a descriptor of another import", "-no-pie", BUSTER_DAEMON_TEST_DESCRIPTOR("import_one", "0"), BUSTER_DAEMON_TEST_DESCRIPTOR("import_two", "0"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "a descriptor of a symbol with the other pair", "-shared", BUSTER_DAEMON_TEST_DESCRIPTOR("own_one", "0"), BUSTER_DAEMON_TEST_DESCRIPTOR("own_general", "0"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "a descriptor that relaxes", "-pie", BUSTER_DAEMON_TEST_DESCRIPTOR("own_one", "0"), BUSTER_DAEMON_TEST_DESCRIPTOR("own_two", "0"), BUSTER_DAEMON_TEST_REFERENCE_PATCHED, NULL },
    { "a number beside a descriptor", "-shared", BUSTER_DAEMON_TEST_DESCRIPTOR("own_one", "1"), BUSTER_DAEMON_TEST_DESCRIPTOR("own_one", "2"), BUSTER_DAEMON_TEST_REFERENCE_PATCHED, NULL },
    { "a number beside a descriptor of two pairs", "-shared", BUSTER_DAEMON_TEST_DESCRIPTOR("own_both", "1"), BUSTER_DAEMON_TEST_DESCRIPTOR("own_both", "2"), BUSTER_DAEMON_TEST_REFERENCE_PATCHED, NULL },
    { "a number beside an import's descriptor", "-pie", BUSTER_DAEMON_TEST_DESCRIPTOR("import_one", "1"), BUSTER_DAEMON_TEST_DESCRIPTOR("import_one", "2"), BUSTER_DAEMON_TEST_REFERENCE_PATCHED, NULL },
    // A call to a function that the loader binds needs its stub, which `import_used` has.
    { "a call of a preemptible function", "-shared", BUSTER_DAEMON_TEST_CALL("hidden_call"), BUSTER_DAEMON_TEST_CALL("own_call"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "a call of an import without a stub", "-pie", BUSTER_DAEMON_TEST_CALL("hidden_call"), BUSTER_DAEMON_TEST_CALL("import_unused"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "a call of an import with a stub", "-pie", BUSTER_DAEMON_TEST_CALL("hidden_call"), BUSTER_DAEMON_TEST_CALL("import_used"), BUSTER_DAEMON_TEST_REFERENCE_PATCHED, NULL },
    { "a call of a function of its own", "-pie", BUSTER_DAEMON_TEST_CALL("hidden_call"), BUSTER_DAEMON_TEST_CALL("own_call"), BUSTER_DAEMON_TEST_REFERENCE_PATCHED, NULL },
    // A load through the GOT needs its slot, unless it relaxes.
    { "a slot of another variable", "-pie", BUSTER_DAEMON_TEST_PUSH("data_one"), BUSTER_DAEMON_TEST_PUSH("data_two"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "a load that relaxes", "-pie", BUSTER_DAEMON_TEST_GOT("data_one"), BUSTER_DAEMON_TEST_GOT("data_two"), BUSTER_DAEMON_TEST_REFERENCE_PATCHED, NULL },
    // The address of a library's variable, in code that nothing writes, needs its copy, which a full link makes (#6147).
    { "the address of another library's variable", "-no-pie", BUSTER_DAEMON_TEST_ADDRESS("variable_one", "0"), BUSTER_DAEMON_TEST_ADDRESS("variable_two", "0"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "the address of a library's variable for its own", "-no-pie", BUSTER_DAEMON_TEST_ADDRESS("data_one", "0"), BUSTER_DAEMON_TEST_ADDRESS("variable_one", "0"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "a number beside a library's variable", "-no-pie", BUSTER_DAEMON_TEST_ADDRESS("variable_one", "1"), BUSTER_DAEMON_TEST_ADDRESS("variable_one", "2"), BUSTER_DAEMON_TEST_REFERENCE_PATCHED, NULL },
    { "the address of a library's variable", "-pie", BUSTER_DAEMON_TEST_GOT("data_one") "nop\nnop\nnop\nnop\n", BUSTER_DAEMON_TEST_ADDRESS("variable_one", "0"), BUSTER_DAEMON_TEST_REFERENCE_REFUSED, NULL },
    // What a fresh link refuses.
    { "a direct load of a preemptible variable", "-shared", BUSTER_DAEMON_TEST_GOT("data_one"), BUSTER_DAEMON_TEST_LOAD("data_one"), BUSTER_DAEMON_TEST_REFERENCE_REFUSED, NULL },
    { "a direct load of address 0", "-pie", BUSTER_DAEMON_TEST_LOAD("data_one"), BUSTER_DAEMON_TEST_LOAD("absent"), BUSTER_DAEMON_TEST_REFERENCE_REFUSED, NULL },
    { "a direct load of address 0", "-shared", BUSTER_DAEMON_TEST_LOAD("data_hidden"), BUSTER_DAEMON_TEST_LOAD("absent"), BUSTER_DAEMON_TEST_REFERENCE_REFUSED, NULL },
    // The atom had the very same reference, but what the first link decided for it doesn't stand: the symbol is preemptible
    // now, by the object or by the line. The daemon patches a reference that the atom had only for the same symbol and line.
    { "the same load of a variable that isn't hidden now", "-shared", ".hidden data_one\n" BUSTER_DAEMON_TEST_LOAD("data_one"), BUSTER_DAEMON_TEST_LOAD("data_one"), BUSTER_DAEMON_TEST_REFERENCE_REFUSED, NULL },
    { "the same descriptor of a variable that isn't hidden now", "-shared", ".hidden own_one\n" BUSTER_DAEMON_TEST_DESCRIPTOR("own_one", "1"), BUSTER_DAEMON_TEST_DESCRIPTOR("own_one", "2"), BUSTER_DAEMON_TEST_REFERENCE_FULL, NULL },
    { "the same load without -Bsymbolic", "-shared", BUSTER_DAEMON_TEST_LOAD("data_one"), BUSTER_DAEMON_TEST_LOAD("data_one"), BUSTER_DAEMON_TEST_REFERENCE_REFUSED, "-Bsymbolic" },
    { "the same descriptor without -Bsymbolic", "-shared", BUSTER_DAEMON_TEST_DESCRIPTOR("own_one", "1"), BUSTER_DAEMON_TEST_DESCRIPTOR("own_one", "2"), BUSTER_DAEMON_TEST_REFERENCE_FULL, "-Bsymbolic" },
};

#define BUSTER_DAEMON_TEST_REFERENCES (sizeof(daemon_test_references) / sizeof(daemon_test_references[0]))

static const char daemon_test_reference_uses[] =
    "#include <stdio.h>\n"
    "#define HIDDEN __attribute__((visibility(\"hidden\")))\n"
    "__thread int own_one = 11, own_two = 12, own_general = 13, own_both = 14;\n"
    "HIDDEN __thread int hidden_one = 15, hidden_two = 16;\n"
    "int data_one = 21, data_two = 22;\n"
    "HIDDEN int data_hidden = 23;\n"
    "int own_call(void) { return 31; }\n"
    "HIDDEN int hidden_call(void) { return 32; }\n"
    "HIDDEN int pick(void);\n"
    "int import_used(void);\n"
    "__attribute__((noinline)) int* general(void) { return &own_general; }\n"
    "__attribute__((noinline)) int* both(void) { return &own_both; }\n"
    "int entry(void) { printf(\"%d %d %d %d\\n\", import_used(), *general(), *both(), pick()); return 0; }\n"
    "int main(void) { return entry(); }\n";

static const char daemon_test_reference_library[] =
    "__thread int import_one = 41, import_two = 42;\n"
    "int variable_one = 45, variable_two = 46;\n"
    "int import_used(void) { return 43; }\n"
    "int import_unused(void) { return 44; }\n";

// Assembles the object whose `pick` is `use`.
static bool daemon_test_reference_unit(const DaemonTest* test, const char* use)
{
    static const char* const options[] = { "-c", NULL };
    char text[2048];
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(path, sizeof(path), "%s/reference.s", test->directory);
    const int length = snprintf(text, sizeof(text),
                                ".section .note.names,\"\",@progbits\n"
                                ".quad own_one@dtpoff, own_two@dtpoff, own_general@dtpoff, own_both@dtpoff, hidden_one@dtpoff, hidden_two@dtpoff, import_one@dtpoff, import_two@dtpoff\n"
                                ".quad data_one, data_two, data_hidden, own_call, hidden_call, import_used, import_unused, absent, variable_one, variable_two\n"
                                ".hidden hidden_one, hidden_two, data_hidden, hidden_call, absent\n.weak absent\n"
                                ".text\n.globl pick\n.hidden pick\n.type pick, @function\npick: subq $8, %%rsp\n%saddq $8, %%rsp\nret\n.size pick, . - pick\n"
                                ".section .note.GNU-stack,\"\",@progbits\n",
                                use);
    return length > 0 && (size_t)length < sizeof(text) && daemon_test_write(path, text, (uint64_t)length) && daemon_test_build(test, "reference.s", "reference.o", options);
}

// Links the program of the references into `output`, with --time, whose lines only a full link prints.
static bool daemon_test_reference_link(DaemonTest* test, const char* kind, const char* option, bool daemon, const char* output, bool* full)
{
    char ld_path[PATH_MAX + 16];
    char options[128];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(options, sizeof(options), "-Wl,--time,-rpath,$ORIGIN%s%s", option != NULL ? "," : "", option != NULL ? option : "");
    snprintf(ld_path, sizeof(ld_path), "--ld-path=%s", test->ld);
    snprintf(log, sizeof(log), "%s/reference.link", test->directory);
    char* arguments[] = { (char*)test->clang, (char*)kind, ld_path, options, "reference.o", "reference-uses.o", "libreference.so", "-o", (char*)output, NULL };
    const bool result = daemon_test_spawn(test, arguments, daemon ? test->client_environment : environ, log) == 0;
    uint64_t length = 0;
    char* text = daemon_test_read(log, &length);
    *full = text != NULL && memmem(text, length, "write", 5) != NULL;
    free(text);
    return result;
}

static void daemon_test_references_run(DaemonTest* test)
{
    static const char* const general[] = { "-O1", "-fPIC", "-mtls-dialect=gnu", "-c", NULL };
    static const char* const library[] = { "-O1", "-fPIC", "-shared", NULL };
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(path, sizeof(path), "%s/reference-uses.c", test->directory);
    bool ready = daemon_test_write(path, daemon_test_reference_uses, sizeof(daemon_test_reference_uses) - 1) && daemon_test_build(test, "reference-uses.c", "reference-uses.o", general);
    snprintf(path, sizeof(path), "%s/reference-library.c", test->directory);
    ready = ready && daemon_test_write(path, daemon_test_reference_library, sizeof(daemon_test_reference_library) - 1) && daemon_test_build(test, "reference-library.c", "libreference.so", library);
    daemon_test_expect(test, ready, "the program of the edited references compiles", test->directory);
    for (uint32_t i = 0; ready && i < BUSTER_DAEMON_TEST_REFERENCES; i += 1)
    {
        const DaemonTestReference* reference = &daemon_test_references[i];
        const bool shared = strcmp(reference->kind, "-shared") == 0;
        const bool refused = reference->result == BUSTER_DAEMON_TEST_REFERENCE_REFUSED;
        char what[256];
        char output[64];
        char kept[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        char fresh[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        snprintf(what, sizeof(what), "%s, %s", reference->what, reference->kind);
        snprintf(output, sizeof(output), "reference-%u", i);
        snprintf(kept, sizeof(kept), "%s/%s", test->directory, output);
        snprintf(fresh, sizeof(fresh), "%s/reference-fresh", test->directory);
        bool full = false;
        DaemonTestRun before = { 0 };
        const bool seeded = daemon_test_reference_unit(test, reference->before) && daemon_test_reference_link(test, reference->kind, reference->option, true, output, &full);
        daemon_test_expect(test, seeded && full, "the reference links through the daemon in full", what);
        daemon_test_resize_run(test, output, shared, &before);
        const bool linked = daemon_test_reference_unit(test, reference->after) && daemon_test_reference_link(test, reference->kind, NULL, true, output, &full);
        daemon_test_expect(test, linked != refused, refused ? "the daemon refuses the edited reference" : "the edited reference links through the daemon", what);
        daemon_test_expect(test, refused || full == (reference->result == BUSTER_DAEMON_TEST_REFERENCE_FULL),
                           full ? "the daemon patches the edited reference" : "the daemon links the edited reference in full", what);
        const bool relinked = daemon_test_reference_link(test, reference->kind, NULL, false, "reference-fresh", &full);
        daemon_test_expect(test, relinked != refused, refused ? "a fresh link refuses the edited reference" : "the edited reference links without the daemon", what);
        if (linked && relinked)
        {
            DaemonTestRun after = { 0 };
            DaemonTestRun expected = { 0 };
            daemon_test_resize_run(test, output, shared, &after);
            daemon_test_resize_run(test, "reference-fresh", shared, &expected);
            daemon_test_expect(test, daemon_test_same_bytes(kept, fresh), "the edited reference's output is the fresh link's bytes", what);
            daemon_test_expect(test, expected.status == 0 && daemon_test_same_run(&after, &expected), "the edited reference's output runs as the fresh link's", what);
            daemon_test_expect(test, before.status == 0 && !daemon_test_same_run(&before, &after), "the reference's edit shows in the run", what);
        }
    }
}

// A program of two units that have constants and strings of every kind of pool, some in both, whose edits follow one
// another, each in another pool.
#define BUSTER_DAEMON_TEST_POOL_ENTRIES 3
#define BUSTER_DAEMON_TEST_POOLS (sizeof(daemon_test_pools_kinds) / sizeof(daemon_test_pools_kinds[0]))

typedef struct DaemonTestPoolKind DaemonTestPoolKind;
struct DaemonTestPoolKind
{
    const char* section;
    uint32_t size;
    uint32_t alignment;
    bool strings;
};

static const DaemonTestPoolKind daemon_test_pools_kinds[] = {
    { ".rodata.cst4", 4, 4, false },
    { ".rodata.cst8", 8, 8, false },
    { ".rodata.cst16", 16, 16, false },
    { ".rodata.cst16", 16, 64, false },
    { ".rodata.str2.2", 2, 2, true },
    { ".rodata.str4.8", 4, 8, true },
    { ".rodata.str1.1", 1, 1, true },
    { ".rodata.str1.16", 1, 16, true },
};

// One edit: of the unit's entry `entry` of kind `kind` to the bytes of `seed`, of the entry that a pointer of that kind is
// to, or of a number in its code.
typedef enum DaemonTestPoolChange
{
    BUSTER_DAEMON_TEST_POOL_BYTES,
    BUSTER_DAEMON_TEST_POOL_POINTER,
    BUSTER_DAEMON_TEST_POOL_CODE,
} DaemonTestPoolChange;

typedef struct DaemonTestPoolEdit DaemonTestPoolEdit;
struct DaemonTestPoolEdit
{
    const char* what;
    uint32_t unit;
    DaemonTestPoolChange change;
    uint32_t kind;
    uint32_t entry;
    uint32_t value;
    bool patched;
};

static const DaemonTestPoolEdit daemon_test_pools_edits[] = {
    { "a string", 0, BUSTER_DAEMON_TEST_POOL_BYTES, 6, 1, 40, true },
    { "a constant of 4 bytes", 0, BUSTER_DAEMON_TEST_POOL_BYTES, 0, 1, 41, false },
    { "an aligned string", 1, BUSTER_DAEMON_TEST_POOL_BYTES, 7, 2, 42, true },
    { "a constant at 64 bytes", 1, BUSTER_DAEMON_TEST_POOL_BYTES, 3, 0, 43, false },
    { "a pointer to a constant of 8 bytes", 0, BUSTER_DAEMON_TEST_POOL_POINTER, 1, 2, 0, true },
    { "a string of 2-byte characters", 0, BUSTER_DAEMON_TEST_POOL_BYTES, 4, 1, 44, false },
    { "a number in code", 1, BUSTER_DAEMON_TEST_POOL_CODE, 0, 0, 45, true },
    { "a constant that both units have", 0, BUSTER_DAEMON_TEST_POOL_BYTES, 2, 0, 46, false },
    { "a pointer to a string of 4-byte characters", 1, BUSTER_DAEMON_TEST_POOL_POINTER, 5, 1, 0, true },
    { "a constant to one of the other unit's", 1, BUSTER_DAEMON_TEST_POOL_BYTES, 1, 1, 2, false },
};

typedef struct DaemonTestPoolUnit DaemonTestPoolUnit;
struct DaemonTestPoolUnit
{
    uint32_t seeds[sizeof(daemon_test_pools_kinds) / sizeof(daemon_test_pools_kinds[0])][BUSTER_DAEMON_TEST_POOL_ENTRIES];
    uint32_t pointers[sizeof(daemon_test_pools_kinds) / sizeof(daemon_test_pools_kinds[0])];
    uint32_t number;
};

static const char daemon_test_pools_source[] =
    "#include <stdio.h>\nstruct Row { const unsigned char* have; const unsigned char* wanted; unsigned length; unsigned alignment; };\n"
    "extern \"C\" { extern const Row a_table[], a_end[], b_table[], b_end[]; int a_number(void); int b_number(void); }\n"
    "static int wrong(const Row* row, const Row* end)\n{\n    int count = 0;\n    for (; row < end; row += 1)\n    {\n"
    "        int same = (unsigned long)row->have % row->alignment == 0;\n        for (unsigned i = 0; i < row->length; i += 1) { same = same && row->have[i] == row->wanted[i]; }\n"
    "        count += !same;\n    }\n    return count;\n}\n"
    "int main(void)\n{\n    printf(\"%d %d\\n\", a_number(), b_number());\n    return wrong(a_table, a_end) + wrong(b_table, b_end);\n}\n";

// Adds the bytes of `seed` of kind `kind`, a constant or three characters and a zero, to `text` as a directive.
static size_t daemon_test_pool_entry(char* text, size_t room, uint32_t kind, uint32_t seed)
{
    const DaemonTestPoolKind* row = &daemon_test_pools_kinds[kind];
    const uint32_t length = row->strings ? 4 * row->size : row->size;
    size_t at = (size_t)snprintf(text, room, ".byte ");
    for (uint32_t i = 0; i < length && at < room; i += 1)
    {
        const uint32_t character = i / row->size;
        const uint32_t mixed = seed * 37 + i * i * 11 + kind * 3;
        const uint32_t byte = !row->strings ? mixed & 0xff : character == 3 || i % row->size != 0 ? 0 : 1 + mixed % 255;
        at += (size_t)snprintf(text + at, room - at, "%s%u", i != 0 ? "," : "", byte);
    }
    at += at < room ? (size_t)snprintf(text + at, room - at, "\n") : 0;
    return at;
}

// Assembles unit `u` of the program into its object: its entries, a copy of each that nothing merges, and a table of both.
static bool daemon_test_pool_unit(const DaemonTest* test, uint32_t u, const DaemonTestPoolUnit* unit)
{
    static const char* const options[] = { "-c", NULL };
    static char text[65536];
    const char name = u == 0 ? 'a' : 'b';
    size_t at = (size_t)snprintf(text, sizeof(text),
                                 ".text\n.globl %c_number\n%c_number: mov $%u, %%eax\n ret\n.section .note.GNU-stack,\"\",@progbits\n.data\n.balign 8\n.globl %c_table, %c_end\n"
                                 "%c_end = .Lend\n%c_table:\n.subsection 1\n.Lend:\n.quad 0\n.subsection 2\n",
                                 name, name, unit->number, name, name, name, name);
    for (uint32_t kind = 0; kind < BUSTER_DAEMON_TEST_POOLS && at < sizeof(text); kind += 1)
    {
        const DaemonTestPoolKind* row = &daemon_test_pools_kinds[kind];
        const uint32_t length = row->strings ? 4 * row->size : row->size;
        for (uint32_t e = 0; e < BUSTER_DAEMON_TEST_POOL_ENTRIES && at < sizeof(text); e += 1)
        {
            at += (size_t)snprintf(text + at, sizeof(text) - at, ".section %s,\"%s\",@progbits,%u,unique,%u\n.balign %u\n.Lentry_%u_%u: ", row->section, row->strings ? "aMS" : "aM", row->size,
                                   kind + 1, row->alignment, kind, e);
            at += at < sizeof(text) ? daemon_test_pool_entry(text + at, sizeof(text) - at, kind, unit->seeds[kind][e]) : 0;
            at += at < sizeof(text) ? (size_t)snprintf(text + at, sizeof(text) - at, ".data 2\n.Lcopy_%u_%u: ", kind, e) : 0;
            at += at < sizeof(text) ? daemon_test_pool_entry(text + at, sizeof(text) - at, kind, unit->seeds[kind][e]) : 0;
            at += at < sizeof(text) ? (size_t)snprintf(text + at, sizeof(text) - at, ".data 0\n.quad .Lentry_%u_%u, .Lcopy_%u_%u\n.long %u, %u\n", kind, e, kind, e, length, row->alignment) : 0;
        }
        at += at < sizeof(text) ? (size_t)snprintf(text + at, sizeof(text) - at, ".data 0\n.quad .Lentry_%u_%u, .Lcopy_%u_%u\n.long %u, %u\n", kind, unit->pointers[kind], kind, unit->pointers[kind],
                                                   length, row->alignment) :
                                  0;
    }
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char source[16];
    char object[16];
    snprintf(source, sizeof(source), "pair-%c.s", name);
    snprintf(object, sizeof(object), "pair-%c.o", name);
    snprintf(path, sizeof(path), "%s/%s", test->directory, source);
    return at < sizeof(text) && daemon_test_write(path, text, at) && daemon_test_build(test, source, object, options);
}

// The edits one after another through the daemon, each output against a fresh link's bytes and run, and last all undone.
static void daemon_test_pools(DaemonTest* test)
{
    static const char* const options[] = { "-O1", "-c", NULL };
    static const DaemonTestPair pair = { .what = "pools", .kind = "-no-pie", .option = "--merge-strings", .count = 1 };
    const uint32_t edits = sizeof(daemon_test_pools_edits) / sizeof(daemon_test_pools_edits[0]);
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(path, sizeof(path), "%s/pair-main.cc", test->directory);
    snprintf(output, sizeof(output), "%s/pools", test->directory);
    snprintf(fresh, sizeof(fresh), "%s/pools-fresh", test->directory);
    DaemonTestPoolUnit units[2] = { { .number = 10 }, { .number = 20 } };
    for (uint32_t kind = 0; kind < BUSTER_DAEMON_TEST_POOLS; kind += 1)
    {
        for (uint32_t e = 0; e < BUSTER_DAEMON_TEST_POOL_ENTRIES; e += 1)
        {
            // Each unit's last is the other's first.
            units[0].seeds[kind][e] = 1 + e;
            units[1].seeds[kind][e] = BUSTER_DAEMON_TEST_POOL_ENTRIES + 2 - (e + 2) % BUSTER_DAEMON_TEST_POOL_ENTRIES;
        }
    }
    const DaemonTestPoolUnit first[2] = { units[0], units[1] };
    bool full = false;
    bool linked = daemon_test_write(path, daemon_test_pools_source, sizeof(daemon_test_pools_source) - 1) && daemon_test_build(test, "pair-main.cc", "pair-main.o", options) &&
                  daemon_test_pool_unit(test, 0, &units[0]) && daemon_test_pool_unit(test, 1, &units[1]) && daemon_test_pair_link(test, &pair, true, "pools", &full);
    daemon_test_expect(test, linked && full, "a program of every kind of pool links through the daemon in full", "pools");
    uint64_t seed_length = 0;
    char* seed = daemon_test_read(output, &seed_length);
    for (uint32_t i = 0; linked && i < edits; i += 1)
    {
        const DaemonTestPoolEdit* edit = &daemon_test_pools_edits[i];
        DaemonTestPoolUnit* unit = &units[edit->unit];
        uint32_t* place = edit->change == BUSTER_DAEMON_TEST_POOL_BYTES ? &unit->seeds[edit->kind][edit->entry] : edit->change == BUSTER_DAEMON_TEST_POOL_POINTER ? &unit->pointers[edit->kind] : &unit->number;
        *place = edit->change == BUSTER_DAEMON_TEST_POOL_POINTER ? edit->entry : edit->value;
        linked = daemon_test_pool_unit(test, edit->unit, unit) && daemon_test_pair_link(test, &pair, true, "pools", &full);
        daemon_test_expect(test, linked && full != edit->patched, edit->patched ? "the daemon patches one of several pools' edits" : "the daemon links one of several pools' edits in full", edit->what);
        linked = linked && daemon_test_pair_link(test, &pair, false, "pools-fresh", &full);
        daemon_test_expect(test, linked && daemon_test_same_bytes(output, fresh), "the edited pool's output is the fresh link's bytes", edit->what);
        DaemonTestRun run = { 0 };
        daemon_test_resize_run(test, "pools", false, &run);
        daemon_test_expect(test, run.status == 0, "every entry has its bytes at its alignment", edit->what);
    }
    linked = linked && daemon_test_pool_unit(test, 0, &first[0]) && daemon_test_pool_unit(test, 1, &first[1]) && daemon_test_pair_link(test, &pair, true, "pools", &full);
    uint64_t length = 0;
    char* bytes = daemon_test_read(output, &length);
    daemon_test_expect(test, linked && bytes != NULL && seed != NULL && length == seed_length && memcmp(bytes, seed, length) == 0, "the pools' edits undone give the first link's bytes", "pools");
    free(bytes);
    free(seed);
}

// What decides a link beside its inputs' bytes (#6107): an option's file, a place that a search tries before the one that
// has the file, a thin archive's member, a library off the line. A file of a case: its text, or a copy of another file,
// or a hard link to one.
typedef struct DaemonTestFile DaemonTestFile;
struct DaemonTestFile
{
    const char* path;
    const char* text;
    const char* copy;
    const char* link;
    // Written in place, its time of modification then set back.
    bool restored;
};

// What the daemon must do after the change: link again, keep the output, or refuse the link, as a fresh one does.
typedef enum DaemonTestAfter
{
    BUSTER_DAEMON_TEST_RELINKED,
    BUSTER_DAEMON_TEST_KEPT,
    BUSTER_DAEMON_TEST_REFUSED,
} DaemonTestAfter;

typedef struct DaemonTestBeside DaemonTestBeside;
struct DaemonTestBeside
{
    const char* what;
    DaemonTestAfter after;
    DaemonTestFile before[2];
    DaemonTestFile change;
    const char* line[8];
};

// The units, one clang run's: besides `value`, whose number is the program's exit status, `first` and `second` to export
// and to order, two notes and two sections to place, and a library's reference to another library.
static const DaemonTestFile daemon_test_beside_units[] = {
    { .path = "beside-main.c", .text = "int value(void);\n__attribute__((noreturn)) void _start(void)\n{\n    long status = value();\n"
                                       "    __asm__ volatile(\"syscall\" : : \"a\"(60L), \"D\"(status));\n    __builtin_unreachable();\n}\n" },
    { .path = "beside-one.c", .text = "int value(void) { return 1; }\n" },
    { .path = "beside-two.c", .text = "int value(void) { return 2; }\n" },
    { .path = "beside-names.c", .text = "int first(void) { return 1; }\nint second(void) { return 2; }\n" },
    { .path = "beside-notes.c", .text = "#define NOTE(name) __attribute__((section(name), used, aligned(4))) static const int\n"
                                        "NOTE(\".note.a\") a[] = { 4, 0, 1, 65 };\nNOTE(\".note.b\") b[] = { 4, 0, 1, 66 };\n" },
    { .path = "beside-parts.c", .text = "__attribute__((section(\"part_a\"), used)) static int a = 1;\n__attribute__((section(\"part_b\"), used)) static int b = 2;\n" },
    { .path = "beside-user.c", .text = "int deep(void);\nint value(void) { return deep(); }\n" },
    { .path = "beside-deep.c", .text = "int deep(void) { return 3; }\n" },
    { .path = "beside-flat.c", .text = "int flat(void) { return 3; }\n" },
};

#define BUSTER_DAEMON_TEST_BESIDE_UNITS (sizeof(daemon_test_beside_units) / sizeof(daemon_test_beside_units[0]))

// What the cases copy, made of the units: archives, and shared libraries by the linker itself. The thin archive names its
// member beside it, and its bytes stay when the member's do not.
static const char* const daemon_test_beside_archives[][4] = {
    { "rcs", "one.a", "beside-one.o" },
    { "rcs", "two.a", "beside-two.o" },
    { "rcsDT", "thin/libthin.a", "thin/member.o" },
};
static const char* const daemon_test_beside_libraries[][6] = {
    { "beside-two.o", "-soname", "libvalue.so", "-o", "value.so" },
    { "beside-deep.o", "-soname", "libdeep.so", "-o", "deep.so" },
    { "beside-flat.o", "-soname", "libdeep.so", "-o", "flat.so" },
    { "beside-user.o", "deep.so", "-o", "user.so" },
};

// ld.so.conf for these links (BUSTER_TEST_LD_SO_CONF), in the test's directory: its includes are read in this order, so
// that the cases of a later one come first. Then the directories that the cases' files name, the first one's library
// without the function that user.so needs.
static const DaemonTestFile daemon_test_beside_files[] = {
    { .path = "ld.so.conf", .text = "include conf.d/*.conf\ninclude new/*/ld.conf\ninclude old/*/ld.conf\n" },
    { .path = "conf-1/libdeep.so", .copy = "flat.so" },
    { .path = "conf-2/libdeep.so", .copy = "deep.so" },
};

static const DaemonTestBeside daemon_test_besides[] = {
    { "a library in an earlier -L directory", BUSTER_DAEMON_TEST_RELINKED, { { .path = "library-2/libvalue.a", .copy = "one.a" } },
      { .path = "library-1/libvalue.a", .copy = "two.a" }, { "beside-main.o", "-Llibrary-1", "-Llibrary-2", "-lvalue" } },
    { "another file in an earlier -L directory", BUSTER_DAEMON_TEST_KEPT, { { .path = "other-2/libvalue.a", .copy = "one.a" } },
      { .path = "other-1/libother.a", .copy = "two.a" }, { "beside-main.o", "-Lother-1", "-Lother-2", "-lvalue" } },
    { "a shared library beside the archive", BUSTER_DAEMON_TEST_RELINKED, { { .path = "shared/libvalue.a", .copy = "one.a" } },
      { .path = "shared/libvalue.so", .copy = "value.so" }, { "-pie", "beside-main.o", "-Lshared", "-lvalue" } },
    { "a shared library that decides the output's kind", BUSTER_DAEMON_TEST_RELINKED, { { .path = "kind/libvalue.a", .copy = "one.a" } },
      { .path = "kind/libvalue.so", .copy = "value.so" }, { "beside-main.o", "-Lkind", "-Bstatic", "-lvalue" } },
    { "a version script", BUSTER_DAEMON_TEST_RELINKED, { { .path = "versions", .text = "{ global: first; local: *; };\n" } },
      { .path = "versions", .text = "{ global: first; second; local: *; };\n" }, { "-shared", "beside-names.o", "--version-script=versions" } },
    { "a dynamic list", BUSTER_DAEMON_TEST_RELINKED, { { .path = "names", .text = "{ first; };\n" } },
      { .path = "names", .text = "{ first; second; };\n" }, { "-pie", "beside-main.o", "beside-one.o", "beside-names.o", "--dynamic-list=names" } },
    { "a symbol ordering file", BUSTER_DAEMON_TEST_RELINKED, { { .path = "order", .text = "second\nfirst\n" } },
      { .path = "order", .text = "first\nsecond\n" }, { "-shared", "beside-names.o", "--symbol-ordering-file=order" } },
    { "a default script", BUSTER_DAEMON_TEST_RELINKED, { { .path = "default", .text = "SECTIONS { .note.a : { *(.note.a) } } INSERT AFTER .note.gnu.build-id;\n" } },
      { .path = "default", .text = "SECTIONS { .note.b : { *(.note.b) } } INSERT AFTER .note.gnu.build-id;\n" },
      { "beside-main.o", "beside-one.o", "beside-notes.o", "--build-id", "-dT", "default" } },
    { "an INSERT script", BUSTER_DAEMON_TEST_RELINKED, { { .path = "insert", .text = "SECTIONS { .parts : { *(part_a) } } INSERT AFTER .data;\n" } },
      { .path = "insert", .text = "SECTIONS { .parts : { *(part_a) *(part_b) } } INSERT AFTER .data;\n" }, { "beside-main.o", "beside-one.o", "beside-parts.o", "-T", "insert" } },
    { "a thin archive's member", BUSTER_DAEMON_TEST_RELINKED, { { .path = "thin/member.o", .copy = "beside-one.o" } },
      { .path = "thin/member.o", .copy = "beside-two.o" }, { "beside-main.o", "thin/libthin.a" } },
    { "a thin archive's member in the working directory", BUSTER_DAEMON_TEST_RELINKED, { { .path = "thin/member.o", .copy = "beside-one.o" } },
      { .path = "member.o", .copy = "beside-two.o" }, { "beside-main.o", "thin/libthin.a" } },
    { "a script's input beside it", BUSTER_DAEMON_TEST_RELINKED, { { .path = "script-1/libinput.a", .text = "INPUT(input.o)\n" }, { .path = "script-2/input.o", .copy = "beside-one.o" } },
      { .path = "script-1/input.o", .copy = "beside-two.o" }, { "beside-main.o", "script-1/libinput.a", "-Lscript-2" } },
    { "a library off the line", BUSTER_DAEMON_TEST_REFUSED, { { .path = "off/libdeep.so", .copy = "deep.so" } },
      { .path = "off/libdeep.so", .copy = "flat.so" }, { "-pie", "beside-main.o", "user.so", "-rpath-link", "off" } },
    { "a library off the line in an earlier directory", BUSTER_DAEMON_TEST_REFUSED, { { .path = "off-2/libdeep.so", .copy = "deep.so" } },
      { .path = "off-1/libdeep.so", .copy = "flat.so" }, { "-pie", "beside-main.o", "user.so", "-rpath-link", "off-1:off-2" } },
    { "a file for ld.so.conf in a directory that a wildcard matches", BUSTER_DAEMON_TEST_REFUSED, { { .path = "old/2/ld.conf", .text = "conf-2\n" }, { .path = "old/1/other", .text = "\n" } },
      { .path = "old/1/ld.conf", .text = "conf-1\n" }, { "-pie", "beside-main.o", "user.so" } },
    { "a new directory that ld.so.conf's wildcard matches", BUSTER_DAEMON_TEST_REFUSED, { { .path = "new/2/ld.conf", .text = "conf-2\n" } },
      { .path = "new/1/ld.conf", .text = "conf-1\n" }, { "-pie", "beside-main.o", "user.so" } },
    { "a file in the directory of ld.so.conf's include", BUSTER_DAEMON_TEST_REFUSED, { { .path = "conf.d/2.conf", .text = "conf-2\n" } },
      { .path = "conf.d/1.conf", .text = "conf-1\n" }, { "-pie", "beside-main.o", "user.so" } },
    { "a file where -R named a directory", BUSTER_DAEMON_TEST_REFUSED, { { 0 } }, { .path = "runpath", .text = "symbols\n" }, { "-pie", "beside-main.o", "beside-one.o", "-R", "runpath" } },
    { "an input whose old time was restored", BUSTER_DAEMON_TEST_RELINKED, { { .path = "restored.o", .copy = "beside-one.o" } },
      { .path = "restored.o", .copy = "beside-two.o", .restored = true }, { "beside-main.o", "restored.o" } },
    { "a hard link to an input", BUSTER_DAEMON_TEST_KEPT, { { .path = "linked.o", .copy = "beside-one.o" } }, { .path = "linked-again.o", .link = "linked.o" }, { "beside-main.o", "linked.o" } },
};

#define BUSTER_DAEMON_TEST_BESIDES (sizeof(daemon_test_besides) / sizeof(daemon_test_besides[0]))

// Makes a case's file, and the directories it is in; no path is none.
static bool daemon_test_make(const DaemonTest* test, const DaemonTestFile* file)
{
    bool result = file->path == NULL;
    if (!result)
    {
        char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        char from[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        snprintf(path, sizeof(path), "%s/%s", test->directory, file->path);
        snprintf(from, sizeof(from), "%s/%s", test->directory, file->copy != NULL ? file->copy : file->link != NULL ? file->link : "");
        for (char* name = strchr(path + strlen(test->directory) + 1, '/'); name != NULL; name = strchr(name + 1, '/'))
        {
            *name = 0;
            mkdir(path, 0755);
            *name = '/';
        }
        struct stat status = { 0 };
        const bool there = stat(path, &status) == 0;
        if (file->link != NULL)
        {
            result = link(from, path) == 0;
        }
        else
        {
            uint64_t length = file->text != NULL ? strlen(file->text) : 0;
            char* bytes = file->copy != NULL ? daemon_test_read(from, &length) : NULL;
            result = (file->text != NULL || bytes != NULL) && daemon_test_write(path, file->text != NULL ? file->text : bytes, length);
            free(bytes);
        }
        const struct timespec times[2] = { status.st_atim, status.st_mtim };
        result = result && (!file->restored || (there && utimensat(AT_FDCWD, path, times, 0) == 0));
    }
    return result;
}

// Links a case's line into `output`, with --time, whose lines only a full link prints: `full` says whether it did.
static int daemon_test_beside_link(const DaemonTest* test, const DaemonTestBeside* beside, bool daemon, const char* output, bool* full)
{
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char* arguments[14] = { (char*)(daemon ? test->client : test->ld), "--time", "-o", (char*)output };
    for (uint32_t i = 0; i < 8; i += 1)
    {
        arguments[4 + i] = (char*)beside->line[i];
    }
    snprintf(log, sizeof(log), "%s/beside.link", test->directory);
    const int result = daemon_test_spawn(test, arguments, daemon ? test->client_environment : environ, log);
    uint64_t length = 0;
    char* text = daemon_test_read(log, &length);
    *full = text != NULL && memmem(text, length, "write", 5) != NULL;
    free(text);
    return result;
}

// The line's link into `output` by a request on the daemon's socket itself (buster_ld_client_request in
// linker/daemon.c): without a client's start, two links fit in one tick of the clock. It is from a client of version
// `magic` in the directory `directory`, by the path of the test's. The exit status, or -1 without an answer.
static int daemon_test_request(const DaemonTest* test, const DaemonTestBeside* beside, const char* output, uint32_t magic, const struct stat* directory)
{
    char wire[4096];
    // The strings of DaemonClientString, then the arguments.
    const char* words[13] = { test->directory, "", "", "-o", output };
    uint32_t count = 5;
    for (uint32_t i = 0; i < 8 && beside->line[i] != NULL; i += 1)
    {
        words[count] = beside->line[i];
        count += 1;
    }
    size_t length = sizeof(DaemonWireRequest);
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint32_t bytes = (uint32_t)strlen(words[i]);
        if (length + sizeof(bytes) + bytes + 1 <= sizeof(wire))
        {
            memcpy(wire + length, &bytes, sizeof(bytes));
            memcpy(wire + length + sizeof(bytes), words[i], bytes + 1);
        }
        length += sizeof(bytes) + bytes + 1;
    }
    const DaemonWireRequest header = {
        .magic = magic,
        .argc = count - DAEMON_CLIENT_STRINGS,
        .payload_bytes = (uint32_t)(length - sizeof(header)),
        .mask = 022,
        .device = (uint64_t)directory->st_dev,
        .inode = (uint64_t)directory->st_ino,
    };
    memcpy(wire, &header, sizeof(header));
    struct sockaddr_un address = { .sun_family = AF_UNIX };
    snprintf(address.sun_path, sizeof(address.sun_path), "%s", test->socket);
    DaemonWireResponse response = { 0 };
    const int descriptor = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const bool answered = descriptor >= 0 && length <= sizeof(wire) && connect(descriptor, (const struct sockaddr*)&address, sizeof(address)) == 0 &&
                          send(descriptor, wire, length, MSG_NOSIGNAL) == (ssize_t)length &&
                          recv(descriptor, &response, sizeof(response), MSG_WAITALL) == (ssize_t)sizeof(response) && response.magic == BUSTER_LD_MAGIC;
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    return answered ? response.exit_code : -1;
}

static int daemon_test_beside_request(const DaemonTest* test, const DaemonTestBeside* beside, const char* output)
{
    struct stat directory = { 0 };
    return stat(test->directory, &directory) == 0 ? daemon_test_request(test, beside, output, BUSTER_LD_MAGIC, &directory) : -1;
}

// Whether a file kept its identity, size and times: no look at them shows that it was written in between.
static bool daemon_test_hidden(const struct stat* a, const struct stat* b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size && a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

// Files written right after a link, and as long as before: where a file system's times are the clock's ticks, a write in the
// tick in which the link read or wrote the file is hidden. What takes turns is an ordering file; an input of one line; an
// input of two lines, whose links are both full ones, since their outputs are removed first; and the inputs of two lines that
// write one output, where the first line's next link must see the second's. Whether on `coarse` times each kind had
// BUSTER_DAEMON_TEST_TURNS hidden writes, each of which a daemon that trusts them gets wrong.
static bool daemon_test_beside_turns(DaemonTest* test, const char* where, bool coarse)
{
    typedef struct DaemonTestTurn DaemonTestTurn;
    struct DaemonTestTurn
    {
        const char* what;
        DaemonTestFile files[2];
        DaemonTestBeside lines[2];
        const char* outputs[2];
        bool removed;
    };
    static const DaemonTestTurn turns[] = {
        {
            .what = "an ordering file",
            .files = { { .path = "order", .text = "second\nfirst\n" }, { .path = "order", .text = "first\nsecond\n" } },
            .lines = { { .line = { "-shared", "beside-names.o", "--symbol-ordering-file=order" } }, { .line = { "-shared", "beside-names.o", "--symbol-ordering-file=order" } } },
            .outputs = { "turn", "turn" },
        },
        {
            .what = "an input",
            .files = { { .path = "turn.o", .copy = "beside-one.o" }, { .path = "turn.o", .copy = "beside-two.o" } },
            .lines = { { .line = { "beside-main.o", "turn.o" } }, { .line = { "beside-main.o", "turn.o" } } },
            .outputs = { "turn", "turn" },
        },
        {
            .what = "an input of two lines",
            .files = { { .path = "turn.o", .copy = "beside-one.o" }, { .path = "turn.o", .copy = "beside-two.o" } },
            .lines = { { .line = { "beside-main.o", "turn.o" } }, { .line = { "beside-main.o", "turn.o" } } },
            .outputs = { "turn-one", "turn-two" },
            .removed = true,
        },
        {
            .what = "another line's output",
            .lines = { { .line = { "beside-main.o", "beside-one.o" } }, { .line = { "beside-main.o", "beside-two.o" } } },
            .outputs = { "turn", "turn" },
        },
    };
    char fresh[2][BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    bool shown = true;
    snprintf(fresh[0], sizeof(fresh[0]), "%s/turn-0", test->directory);
    snprintf(fresh[1], sizeof(fresh[1]), "%s/turn-1", test->directory);
    for (uint32_t t = 0; t < sizeof(turns) / sizeof(turns[0]); t += 1)
    {
        const DaemonTestTurn* turn = &turns[t];
        // The file that is written twice: the one that takes turns, or the lines' output.
        const bool written = turn->files[0].path == NULL;
        char outputs[2][BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        char file[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        char what[128];
        bool full = false;
        bool ready = true;
        snprintf(what, sizeof(what), "%s, %s", turn->what, where);
        snprintf(file, sizeof(file), "%s/%s", test->directory, written ? turn->outputs[0] : turn->files[0].path);
        for (uint32_t i = 0; i < 2; i += 1)
        {
            snprintf(outputs[i], sizeof(outputs[i]), "%s/%s", test->directory, turn->outputs[i]);
            ready = ready && daemon_test_make(test, &turn->files[i]) && daemon_test_beside_link(test, &turn->lines[i], false, i == 0 ? "turn-0" : "turn-1", &full) == 0;
        }
        daemon_test_expect(test, ready && !daemon_test_same_bytes(fresh[0], fresh[1]), "the turns' two fresh links differ", what);
        uint32_t turned = 0;
        uint32_t hidden = 0;
        uint32_t wrong = 0;
        while (ready && (turned < BUSTER_DAEMON_TEST_TURNS || (coarse && hidden < BUSTER_DAEMON_TEST_TURNS && turned < BUSTER_DAEMON_TEST_TURNS_MOST)))
        {
            struct stat before = { 0 };
            struct stat after = { 0 };
            for (uint32_t i = 0; turn->removed && i < 2; i += 1)
            {
                unlink(outputs[i]);
            }
            bool linked = daemon_test_make(test, &turn->files[0]) && daemon_test_beside_request(test, &turn->lines[0], turn->outputs[0]) == 0 && stat(file, &before) == 0;
            linked = linked && daemon_test_make(test, &turn->files[1]) && (!written || daemon_test_beside_request(test, &turn->lines[1], turn->outputs[1]) == 0) && stat(file, &after) == 0;
            const uint32_t last = written ? 0 : 1;
            linked = linked && daemon_test_beside_request(test, &turn->lines[last], turn->outputs[last]) == 0;
            wrong += linked && daemon_test_same_bytes(outputs[last], fresh[last]) ? 0 : 1;
            hidden += linked && daemon_test_hidden(&before, &after) ? 1 : 0;
            turned += 1;
        }
        daemon_test_expect(test, wrong == 0, "the daemon sees a file written right after its last link", what);
        if (coarse)
        {
            printf("  daemon: %s: %u of %u rewrites kept the file's identity, size and times; %u wrong outputs\n", what, hidden, turned, wrong);
        }
        shown = shown && hidden >= BUSTER_DAEMON_TEST_TURNS;
    }
    return shown;
}

// The turns on a ramfs, whose times are the clock's ticks: Linux 6.13 and later give ext4, XFS, btrfs and tmpfs finer ones,
// which hide a daemon that trusts a tick. It is --coarse's directory, or one that this process, a child of the test's, mounts
// in a namespace of its own, for which it needs no privilege where the system lets it. 0 for turns that pass, 1 for ones
// that fail, 2 where there is no such directory, and 3 where the turns pass but too few writes were hidden.
static int daemon_test_beside_coarse(const DaemonTest* outer)
{
    static const char* const files[] = { "beside-main.o", "beside-one.o", "beside-two.o", "beside-names.o" };
    DaemonTest test = *outer;
    const bool given = outer->coarse != NULL;
    test.failures = 0;
    test.daemon = 0;
    snprintf(test.directory, sizeof(test.directory), "%.*s/%s", 80, given ? outer->coarse : outer->directory, given ? "daemon-XXXXXX" : "coarse");
    bool mounted = false;
    if (given)
    {
        mounted = mkdtemp(test.directory) != NULL;
    }
    else
    {
        char maps[2][64];
        snprintf(maps[0], sizeof(maps[0]), "%u %u 1", (unsigned)geteuid(), (unsigned)geteuid());
        snprintf(maps[1], sizeof(maps[1]), "%u %u 1", (unsigned)getegid(), (unsigned)getegid());
        const bool root = geteuid() == 0;
        mounted = unshare(CLONE_NEWNS | (root ? 0 : CLONE_NEWUSER)) == 0;
        mounted = mounted && (root || (daemon_test_write("/proc/self/setgroups", "deny", 4) && daemon_test_write("/proc/self/uid_map", maps[0], strlen(maps[0])) &&
                                       daemon_test_write("/proc/self/gid_map", maps[1], strlen(maps[1]))));
        mounted = mounted && mount("none", "/", NULL, MS_REC | MS_PRIVATE, NULL) == 0 && mkdir(test.directory, 0755) == 0 && mount("ramfs", test.directory, "ramfs", 0, NULL) == 0;
    }
    snprintf(test.socket, sizeof(test.socket), "%.*s/s", 100, test.directory);
    bool shown = false;
    if (mounted)
    {
        bool ready = true;
        for (uint32_t i = 0; i < sizeof(files) / sizeof(files[0]); i += 1)
        {
            char from[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
            char to[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
            uint64_t length = 0;
            snprintf(from, sizeof(from), "%s/%s", outer->directory, files[i]);
            snprintf(to, sizeof(to), "%s/%s", test.directory, files[i]);
            char* bytes = daemon_test_read(from, &length);
            ready = ready && bytes != NULL && daemon_test_write(to, bytes, length);
            free(bytes);
        }
        ready = ready && daemon_test_start(&test, NULL);
        daemon_test_expect(&test, ready, "the daemon on coarse times starts", test.socket);
        if (ready)
        {
            shown = daemon_test_beside_turns(&test, "on coarse times", true);
            daemon_test_expect(&test, daemon_test_stop(&test), "the daemon on coarse times stops with status 0", "after its links");
        }
        char* arguments[] = { "rm", "-rf", test.directory, NULL };
        if (given && test.failures == 0)
        {
            daemon_test_spawn(outer, arguments, environ, NULL);
        }
    }
    return !mounted ? 2 : test.failures != 0 ? 1 : shown ? 0 : 3;
}

// Each case: its line linked by the daemon twice, the second time by keeping the output, then, after the change of one
// file, once more, which must do as a fresh link does.
static void daemon_test_beside(DaemonTest* test)
{
    // Past the file system's timestamp granularity, at most a 100 Hz tick.
    const struct timespec tick = { .tv_nsec = 20000000 };
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char first[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(path, sizeof(path), "%s/beside", test->directory);
    snprintf(fresh, sizeof(fresh), "%s/beside-fresh", test->directory);
    snprintf(first, sizeof(first), "%s/beside-first", test->directory);
    char* compile[BUSTER_DAEMON_TEST_BESIDE_UNITS + 8] = { (char*)test->clang, "-O1", "-fPIC", "-ffreestanding", "-ffunction-sections", "-c" };
    bool ready = true;
    for (uint32_t i = 0; i < BUSTER_DAEMON_TEST_BESIDE_UNITS; i += 1)
    {
        compile[6 + i] = (char*)daemon_test_beside_units[i].path;
        ready = ready && daemon_test_make(test, &daemon_test_beside_units[i]);
    }
    const DaemonTestFile member = { .path = "thin/member.o", .copy = "beside-one.o" };
    ready = ready && daemon_test_spawn(test, compile, environ, NULL) == 0 && daemon_test_make(test, &member);
    for (uint32_t i = 0; ready && i < sizeof(daemon_test_beside_archives) / sizeof(daemon_test_beside_archives[0]); i += 1)
    {
        const char* const* archive = daemon_test_beside_archives[i];
        char* arguments[] = { "ar", (char*)archive[0], (char*)archive[1], (char*)archive[2], NULL };
        ready = daemon_test_spawn(test, arguments, environ, NULL) == 0;
    }
    for (uint32_t i = 0; ready && i < sizeof(daemon_test_beside_libraries) / sizeof(daemon_test_beside_libraries[0]); i += 1)
    {
        char* const* library = (char* const*)daemon_test_beside_libraries[i];
        char* arguments[] = { (char*)test->ld, "-shared", library[0], library[1], library[2], library[3], library[4], NULL };
        ready = daemon_test_spawn(test, arguments, environ, NULL) == 0;
    }
    for (uint32_t i = 0; i < sizeof(daemon_test_beside_files) / sizeof(daemon_test_beside_files[0]); i += 1)
    {
        ready = ready && daemon_test_make(test, &daemon_test_beside_files[i]);
    }
    daemon_test_expect(test, ready, "the files of the links' other cases are made", test->directory);
    for (uint32_t i = 0; ready && i < BUSTER_DAEMON_TEST_BESIDES; i += 1)
    {
        const DaemonTestBeside* beside = &daemon_test_besides[i];
        bool full = false;
        bool made = daemon_test_make(test, &beside->before[0]) && daemon_test_make(test, &beside->before[1]);
        nanosleep(&tick, NULL);
        made = made && daemon_test_beside_link(test, beside, true, "beside", &full) == 0;
        daemon_test_expect(test, made && full, "the line links through the daemon in full", beside->what);
        const bool kept = daemon_test_beside_link(test, beside, true, "beside", &full) == 0 && !full;
        daemon_test_expect(test, kept, "the daemon keeps the output while nothing changes", beside->what);
        daemon_test_expect(test, made && rename(path, first) == 0 && daemon_test_beside_link(test, beside, true, "beside", &full) == 0 && daemon_test_same_bytes(path, first),
                           "the daemon makes an output again that is gone", beside->what);
        daemon_test_expect(test, daemon_test_make(test, &beside->change), "the case's change is made", beside->what);
        const int fresh_status = daemon_test_beside_link(test, beside, false, "beside-fresh", &full);
        const int status = daemon_test_beside_link(test, beside, true, "beside", &full);
        const bool refused = beside->after == BUSTER_DAEMON_TEST_REFUSED;
        daemon_test_expect(test, refused == (fresh_status != 0) && refused == (status != 0), refused ? "the daemon refuses the line as a fresh link does" : "the changed line links", beside->what);
        if (!refused)
        {
            const bool same = beside->after == BUSTER_DAEMON_TEST_KEPT;
            daemon_test_expect(test, full != same, same ? "the daemon keeps the output after a change of nothing it read" : "the daemon links in full after the change", beside->what);
            daemon_test_expect(test, daemon_test_same_bytes(path, fresh), "the daemon's output after the change is the fresh link's bytes", beside->what);
            daemon_test_expect(test, daemon_test_same_bytes(first, fresh) == same, same ? "the change leaves a fresh link's bytes" : "the change shows in a fresh link", beside->what);
        }
    }
    if (ready)
    {
        daemon_test_beside_turns(test, "in the test's directory", false);
        fflush(stdout);
        const pid_t child = fork();
        if (child == 0)
        {
            exit(daemon_test_beside_coarse(test));
        }
        const int coarse = child > 0 ? daemon_test_wait(child) : -1;
        const char* const missing = coarse == 2 ? "there is no ramfs" : coarse == 3 ? "too few rewrites were hidden" : NULL;
        daemon_test_expect(test, coarse == 0 || (missing != NULL && test->coarse == NULL), "the turns pass on coarse times", missing != NULL ? missing : "see above");
        if (missing != NULL && test->coarse == NULL)
        {
            printf("  daemon: %s, so nothing shows whether the daemon trusts coarse times\n", missing);
        }
    }
}

// The test and its daemon's clients with the variable `set`, as NAME=VALUE, or null, and none of the two that a link reads:
// `environment`, which holds a client's variables, and the process's own for a link without the daemon.
static DaemonTest daemon_test_with(const DaemonTest* test, const char* set)
{
    DaemonTest result = *test;
    uint32_t count = 0;
    unsetenv("LD_RUN_PATH");
    unsetenv("LD_LIBRARY_PATH");
    if (set != NULL)
    {
        const char* const value = strchr(set, '=') + 1;
        char name[32];
        snprintf(name, sizeof(name), "%.*s", (int)(value - 1 - set), set);
        setenv(name, value, 1);
        result.client_environment[count] = (char*)set;
        count += 1;
    }
    for (uint32_t i = 0; test->client_environment[i] != NULL && count + 1 < BUSTER_DAEMON_TEST_ENVIRONMENT; i += 1)
    {
        char* const variable = test->client_environment[i];
        if (strncmp(variable, "LD_RUN_PATH=", 12) != 0 && strncmp(variable, "LD_LIBRARY_PATH=", 16) != 0)
        {
            result.client_environment[count] = variable;
            count += 1;
        }
    }
    result.client_environment[count] = NULL;
    return result;
}

// Links a line (its first words alone given) through the daemon into `client`, and without it into `client-fresh`: whether
// both succeed and write the same bytes, or, `refused`, whether neither succeeds.
static bool daemon_test_client_same(const DaemonTest* test, const DaemonTestBeside* line, bool refused)
{
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    bool full = false;
    snprintf(path, sizeof(path), "%s/client", test->directory);
    snprintf(fresh, sizeof(fresh), "%s/client-fresh", test->directory);
    const bool linked = daemon_test_beside_link(test, line, true, "client", &full) == 0;
    const bool fresh_linked = daemon_test_beside_link(test, line, false, "client-fresh", &full) == 0;
    return linked == !refused && fresh_linked == !refused && (refused || daemon_test_same_bytes(path, fresh));
}

// A daemon of another version, which answers each request with its own magic number, or not at all: the client must link by
// itself. It listens before the client starts, and serves until the test ends it.
static void daemon_test_client_versions(DaemonTest* test, const DaemonTestBeside* line)
{
    static const char* const whats[] = { "an older version's answer", "no answer" };
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char variable[BUSTER_DAEMON_TEST_PATH_BYTES + 96];
    snprintf(path, sizeof(path), "%s/o", test->directory);
    snprintf(variable, sizeof(variable), "BUSTER_LD_SOCKET=%s", path);
    DaemonTest client = *test;
    for (uint32_t i = 0; client.client_environment[i] != NULL; i += 1)
    {
        client.client_environment[i] = strncmp(client.client_environment[i], "BUSTER_LD_SOCKET=", 17) == 0 ? variable : client.client_environment[i];
    }
    for (uint32_t i = 0; i < 2; i += 1)
    {
        struct sockaddr_un address = { .sun_family = AF_UNIX };
        snprintf(address.sun_path, sizeof(address.sun_path), "%s", path);
        unlink(path);
        const int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        const bool listening = listener >= 0 && bind(listener, (const struct sockaddr*)&address, sizeof(address)) == 0 && listen(listener, 8) == 0;
        fflush(stdout);
        const pid_t child = listening ? fork() : -1;
        while (child == 0)
        {
            const DaemonWireResponse response = { .magic = BUSTER_DAEMON_TEST_OLD_MAGIC };
            char request[4096];
            const int descriptor = accept(listener, NULL, NULL);
            if (recv(descriptor, request, sizeof(request), 0) > 0 && i == 0)
            {
                send(descriptor, &response, sizeof(response), MSG_NOSIGNAL);
            }
            close(descriptor);
        }
        char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        snprintf(output, sizeof(output), "%s/client", test->directory);
        unlink(output);
        daemon_test_expect(test, child > 0 && daemon_test_client_same(&client, line, false), "a client links by itself where it gets", whats[i]);
        if (child > 0)
        {
            kill(child, SIGKILL);
            waitpid(child, NULL, 0);
        }
        close(listener);
    }
}

// A build directory that is moved away and made again with another object in it, then deleted and made again: each time the
// same line, by relative paths, must link what is there now into the directory that is there now. The objects have the same
// size and time of modification each time. Last, a client in a
// directory that is gone has no path to send, and must fail as a fresh link does, not link in the daemon's directory.
static void daemon_test_client_directory(DaemonTest* test)
{
    static const DaemonTestBeside line = { .line = { "main.o", "value.o" } };
    static const char* const objects[] = { "beside-one.o", "beside-two.o", "beside-one.o" };
    static const char* const whats[] = { "a directory", "one made again where the last was moved away", "one made again where the last was deleted" };
    char moved[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    off_t sizes[2] = { 0 };
    DaemonTest inner = *test;
    snprintf(inner.directory, sizeof(inner.directory), "%.*s/again", 80, test->directory);
    snprintf(moved, sizeof(moved), "%s/moved", test->directory);
    char* const delete[] = { "rm", "-rf", inner.directory, NULL };
    char* const clear[] = { "rm", "-rf", inner.directory, moved, NULL };
    for (uint32_t i = 0; i < 3; i += 1)
    {
        const DaemonTestFile files[] = { { .path = "again/main.o", .copy = "beside-main.o" }, { .path = "again/value.o", .copy = objects[i] } };
        const bool cleared = i == 1 ? rename(inner.directory, moved) == 0 : daemon_test_spawn(test, i == 0 ? clear : delete, environ, NULL) == 0;
        bool made = cleared && daemon_test_make(test, &files[0]) && daemon_test_make(test, &files[1]);
        for (uint32_t f = 0; f < 2; f += 1)
        {
            char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
            const struct timespec times[2] = { { .tv_sec = 1000000000 }, { .tv_sec = 1000000000 } };
            struct stat status = { 0 };
            snprintf(path, sizeof(path), "%s/%s", test->directory, files[f].path);
            made = made && utimensat(AT_FDCWD, path, times, 0) == 0 && stat(path, &status) == 0;
            made = made && (i == 0 || status.st_size == sizes[f]);
            sizes[f] = status.st_size;
        }
        daemon_test_expect(test, made && daemon_test_client_same(&inner, &line, false),
                           "the client's directory is the one that it is in", whats[i]);
    }
    char* gone[] = { "sh", "-c", "mkdir gone && cd gone && rmdir ../gone && exec \"$0\" \"$@\"", (char*)test->client, "beside-main.o", "beside-one.o", "-o", "gone-output", NULL };
    char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(output, sizeof(output), "%s/gone-output", inner.directory);
    // The daemon's directory, the last client's, has the inputs.
    const DaemonTestFile files[] = { { .path = "again/beside-main.o", .copy = "beside-main.o" }, { .path = "again/beside-one.o", .copy = "beside-one.o" } };
    daemon_test_expect(test, daemon_test_make(test, &files[0]) && daemon_test_make(test, &files[1]) && daemon_test_spawn(test, gone, test->client_environment, NULL) > 0 && access(output, F_OK) != 0,
                       "a client in a deleted directory doesn't link in the daemon's", "gone");
}

// What a client has of its own, with the units and libraries that daemon_test_beside made. The daemon is a new one, which
// hasn't looked up the host's interpreter.
static void daemon_test_client(DaemonTest* test)
{
    static const DaemonTestBeside given = { .line = { "-pie", "beside-main.o", "value.so", "-dynamic-linker", "/lib/given.so" } };
    static const DaemonTestBeside other = { .line = { "-pie", "beside-main.o", "value.so", "--dynamic-linker=/lib/other.so" } };
    static const DaemonTestBeside none = { .line = { "-pie", "beside-main.o", "value.so" } };
    char path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(path, sizeof(path), "%s/client", test->directory);
    snprintf(fresh, sizeof(fresh), "%s/client-fresh", test->directory);
    daemon_test_expect(test, daemon_test_client_same(test, &given, false), "a line's interpreter is its own", "the first line, which gives one");
    daemon_test_expect(test, daemon_test_client_same(test, &none, false), "a line's interpreter is its own", "a line without one after it");
    daemon_test_expect(test, daemon_test_client_same(test, &other, false), "a line's interpreter is its own", "a line that gives another");
    // user.so needs libdeep.so, which conf-1 has without the function and conf-2 has whole. The daemon's own variables name
    // conf-2, so that a line which uses them links where a fresh one doesn't.
    static const DaemonTestBeside user = { .line = { "-pie", "beside-main.o", "user.so" } };
    static const char* const names[] = { "LD_RUN_PATH", "LD_LIBRARY_PATH" };
    for (uint32_t i = 0; i < 2; i += 1)
    {
        char whole[64];
        char flat[64];
        bool full = false;
        snprintf(whole, sizeof(whole), "%s=conf-2", names[i]);
        snprintf(flat, sizeof(flat), "%s=conf-1", names[i]);
        DaemonTest client = daemon_test_with(test, NULL);
        daemon_test_expect(test, daemon_test_client_same(&client, &user, true), "without the client's variable the library isn't found", names[i]);
        client = daemon_test_with(test, whole);
        daemon_test_expect(test, daemon_test_client_same(&client, &user, false), "the client's variable finds the library", names[i]);
        daemon_test_expect(test, daemon_test_beside_link(&client, &user, true, "client", &full) == 0 && !full, "the daemon keeps the output for the same variable", names[i]);
        // One that is set but empty is as good as none, for a line that needs neither.
        char empty[64];
        snprintf(empty, sizeof(empty), "%s=", names[i]);
        client = daemon_test_with(test, NULL);
        const bool linked = daemon_test_client_same(&client, &none, false);
        client = daemon_test_with(test, empty);
        daemon_test_expect(test, linked && daemon_test_beside_link(&client, &none, true, "client", &full) == 0 && !full && daemon_test_client_same(&client, &none, false),
                           "the daemon keeps the output of a client without the variable for one that has it empty", names[i]);
        daemon_test_expect(test, daemon_test_client_same(&client, &user, true), "an empty variable finds no library", names[i]);
        client = daemon_test_with(test, flat);
        daemon_test_expect(test, daemon_test_client_same(&client, &user, true), "another value of the client's variable is another link", names[i]);
        client = daemon_test_with(test, NULL);
        daemon_test_expect(test, daemon_test_client_same(&client, &user, true), "a client without the variable is another link", names[i]);
    }
    // The clients' umasks in turn on one line, where the last output's mode is another; the daemon's own is the test's.
    static const mode_t masks[] = { 077, 022, 027 };
    const mode_t before = umask(0);
    for (uint32_t i = 0; i < 3; i += 1)
    {
        char what[16];
        struct stat outputs[2] = { 0 };
        snprintf(what, sizeof(what), "umask %03o", (unsigned)masks[i]);
        umask(masks[i]);
        const bool same = daemon_test_client_same(test, &none, false);
        umask(before);
        daemon_test_expect(test, same && stat(path, &outputs[0]) == 0 && stat(fresh, &outputs[1]) == 0 && outputs[0].st_mode == outputs[1].st_mode &&
                                     (outputs[0].st_mode & 07777) == (0777 & ~masks[i]),
                           "the output's mode is the client's", what);
    }
    umask(before);
    // The daemon answers a client in the directory that the path leads to, and none in another one, or of another version.
    struct stat here = { 0 };
    struct stat elsewhere = { 0 };
    const bool known = stat(test->directory, &here) == 0 && stat("/", &elsewhere) == 0;
    daemon_test_expect(test, known && daemon_test_request(test, &none, "client", BUSTER_LD_MAGIC, &here) == 0, "the daemon links for a client", "in the path's directory");
    unlink(path);
    daemon_test_expect(test, known && daemon_test_request(test, &none, "client", BUSTER_LD_MAGIC, &elsewhere) == -1 && access(path, F_OK) != 0, "the daemon doesn't link for a client",
                       "in another directory than the path's");
    daemon_test_expect(test, known && daemon_test_request(test, &none, "client", BUSTER_DAEMON_TEST_OLD_MAGIC, &here) == -1 && access(path, F_OK) != 0, "the daemon doesn't link for a client",
                       "of another version");
    daemon_test_client_versions(test, &none);
    // Last, so that the daemon stops in another directory than the one it started in, where its socket is.
    daemon_test_client_directory(test);
}

// One option that prints to standard output, with the object that names no external symbol or without, on the line or in a
// response file: through the daemon twice, as a kept link must not swallow what it prints, which has `needle` in it, and
// without it.
static void daemon_test_prints(DaemonTest* test, const char* option, const char* needle, bool input, bool response)
{
    char what[256];
    char object[64];
    char response_path[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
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
    char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh_output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh_log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(output, sizeof(output), "%s/version-output", test->directory);
    snprintf(fresh_output, sizeof(fresh_output), "%s/version-fresh", test->directory);
    snprintf(log, sizeof(log), "%s/version.log", test->directory);
    snprintf(fresh_log, sizeof(fresh_log), "%s/version-fresh.log", test->directory);
    const bool links = input && strcmp(option, "--version") != 0 && strcmp(option, "-version") != 0;
    unlink(output);
    unlink(fresh_output);
    const int fresh_status = daemon_test_spawn(test, arguments, environ, fresh_log);
    daemon_test_expect(test, fresh_status == 0 && (access(output, F_OK) == 0) == links, "the option links or not without the daemon", what);
    daemon_test_expect(test, !links || rename(output, fresh_output) == 0, "the fresh output is kept", what);
    for (uint32_t pass = 0; pass < 2; pass += 1)
    {
        unlink(output);
        const int status = daemon_test_spawn(test, arguments, test->client_environment, log);
        uint64_t length = 0;
        char* text = daemon_test_read(log, &length);
        const bool printed = text != NULL && memmem(text, length, needle, strlen(needle)) != NULL;
        free(text);
        daemon_test_expect(test, status == 0 && printed && daemon_test_same_bytes(log, fresh_log), "the client prints the same as without the daemon", what);
        daemon_test_expect(test, links ? daemon_test_same_bytes(output, fresh_output) : access(output, F_OK) != 0, "the client's output is the fresh link's", what);
    }
}

// A daemon of one entry, full: a version option alone or with an input must not evict its link (#5844). A kept link's
// repeat leaves its output alone, and a link made again writes it, which its time of change shows; another ordinary
// link, which does evict it, is the control.
static void daemon_test_version_keeps(DaemonTest* test, const char* option, const char* input, bool kept)
{
    char object[64];
    char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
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

// Two functions, one of which reaches the other by a relocation, without the C library.
static const char daemon_test_unread_source[] =
    "int daemon_unread_value(void) { return 42; }\n"
    "__attribute__((naked)) void _start(void) { __asm__(\"call daemon_unread_value\\nmov %eax,%edi\\nmov $60,%eax\\nsyscall\"); }\n";

// Compiles unread.c into unread.o, with relocations that the linker doesn't read (SHT_CREL, #6305) or with ordinary ones.
// Without unwind tables, whose own missing relocations failed the link when it still lost the code's without a word.
static bool daemon_test_unread_compile(const DaemonTest* test, bool compact)
{
    char* arguments[] = {
        (char*)test->clang, "-O1", "-ffunction-sections", "-fno-asynchronous-unwind-tables", "-c", "unread.c", "-o", "unread.o", compact ? "-Wa,--crel,--allow-experimental-crel" : NULL, NULL,
    };
    return daemon_test_spawn(test, arguments, environ, NULL) == 0;
}

// Links unread.o into `output`, through the daemon or fresh: the exit status, and in `log` what it printed.
static int daemon_test_unread_link(const DaemonTest* test, const char* option, bool daemon, const char* output, const char* log)
{
    char* arguments[] = { (char*)test->ld, "unread.o", "-o", (char*)output, (char*)option, NULL };
    return daemon_test_spawn(test, arguments, daemon ? test->client_environment : environ, log);
}

// An object that the daemon has linked is compiled again with relocations that the linker can't read. The daemon's client
// fails as a fresh link does, with its message and status, and writes nothing: the output of the link before stays as it
// is, as a fresh link leaves it. Compiled again with ordinary ones, the object links, to a fresh link's bytes.
static void daemon_test_unread(DaemonTest* test, const char* option)
{
    const char* what = option != NULL ? option : "plain";
    char source[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char output[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char kept[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    char fresh_log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(source, sizeof(source), "%s/unread.c", test->directory);
    snprintf(output, sizeof(output), "%s/unread-daemon", test->directory);
    snprintf(fresh, sizeof(fresh), "%s/unread-fresh", test->directory);
    snprintf(kept, sizeof(kept), "%s/unread-kept", test->directory);
    snprintf(log, sizeof(log), "%s/unread-daemon.log", test->directory);
    snprintf(fresh_log, sizeof(fresh_log), "%s/unread-fresh.log", test->directory);
    char version_log[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
    snprintf(version_log, sizeof(version_log), "%s/unread-version", test->directory);
    char* ask[] = { (char*)test->clang, "-dumpversion", NULL };
    uint64_t length = 0;
    char* version = daemon_test_spawn(test, ask, environ, version_log) == 0 ? daemon_test_read(version_log, &length) : NULL;
    const long number = version != NULL ? strtol(version, NULL, 10) : 0;
    free(version);
    daemon_test_expect(test, number != 0, "the compiler's version", test->clang);
    if (number != 0 && number < 19)
    {
        printf("  daemon: clang %ld writes no compact relocations; their refusal isn't tested\n", number);
    }
    else
    {
        bool ready = daemon_test_write(source, daemon_test_unread_source, sizeof(daemon_test_unread_source) - 1) && daemon_test_unread_compile(test, false);
        ready = ready && daemon_test_unread_link(test, option, true, "unread-daemon", log) == 0 && daemon_test_unread_link(test, option, false, "unread-fresh", fresh_log) == 0 &&
                daemon_test_unread_link(test, option, false, "unread-kept", NULL) == 0;
        daemon_test_expect(test, ready && daemon_test_same_bytes(output, kept), "the object links before the edit", what);
        daemon_test_expect(test, daemon_test_unread_compile(test, true), "clang 19 and later write compact relocations", what);
        const int status = daemon_test_unread_link(test, option, true, "unread-daemon", log);
        const int fresh_status = daemon_test_unread_link(test, option, false, "unread-fresh", fresh_log);
        char* text = daemon_test_read(log, &length);
        static const char refusal[] = "unread.o: section .crel.text._start has compact relocations";
        const bool named = text != NULL && memmem(text, length, refusal, sizeof(refusal) - 1) != NULL;
        free(text);
        daemon_test_expect(test, status > 0 && status == fresh_status && named && daemon_test_same_bytes(log, fresh_log), "unread relocations are refused as by a fresh link", what);
        daemon_test_expect(test, daemon_test_same_bytes(output, kept) && daemon_test_same_bytes(fresh, kept), "a refused link leaves the output before it", what);
        const bool mended = daemon_test_unread_compile(test, false) && daemon_test_unread_link(test, option, true, "unread-daemon", log) == 0;
        DaemonTestRun run = { 0 };
        daemon_test_execute(test, "unread-daemon", &run);
        daemon_test_expect(test, mended && run.status == 42 && daemon_test_same_bytes(output, kept), "the object links again after the refusal", what);
    }
}

int main(int argc, char** argv)
{
    int result = 2;
    // The linker by its absolute path: the links and runs start in the test's directory.
    char ld[PATH_MAX];
    char coarse_path[PATH_MAX];
    const bool coarse = argc > 2 && strcmp(argv[1], "--coarse") == 0;
    const char* const coarse_directory = !coarse ? NULL : realpath(argv[2], coarse_path) != NULL ? coarse_path : argv[2];
    argc -= coarse ? 2 : 0;
    argv += coarse ? 2 : 0;
    char thin_client[PATH_MAX];
    const bool thin = argc > 2 && strcmp(argv[1], "--client") == 0;
    const bool thin_there = !thin || (realpath(argv[2], thin_client) != NULL && access(thin_client, X_OK) == 0);
    argc -= thin ? 2 : 0;
    argv += thin ? 2 : 0;
    DaemonTest test = {
        .coarse = coarse_directory,
        .ld = argc > 1 && realpath(argv[1], ld) != NULL ? ld : NULL,
        .clang = argc > 2 ? argv[2] : "clang",
    };
    test.client = test.ld;
    const char* temporary = getenv("TMPDIR") != NULL && getenv("TMPDIR")[0] != 0 ? getenv("TMPDIR") : "/tmp";
    snprintf(test.directory, sizeof(test.directory), "%s/buster-daemon-XXXXXX", temporary);
    if (argc < 2 || argc > 3)
    {
        fprintf(stderr, "usage: daemon [--coarse DIRECTORY] [--client BUSTER_LDC] BUSTER_LD [CLANG]\n");
    }
    else if (test.ld == NULL || access(test.ld, X_OK) != 0 || !thin_there || mkdtemp(test.directory) == NULL || strlen(test.directory) > 80)
    {
        fprintf(stderr, "daemon: no executable %s or --client's, or no short temporary directory under %s\n", argv[1], temporary);
    }
    else
    {
        snprintf(test.socket, sizeof(test.socket), "%s/s", test.directory);
        snprintf(test.socket_variable, sizeof(test.socket_variable), "BUSTER_LD_SOCKET=%s", test.socket);
        uint32_t count = 0;
        for (char** variable = environ; *variable != NULL && count + 2 < BUSTER_DAEMON_TEST_ENVIRONMENT; variable += 1)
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
            for (uint32_t p = 0; started && p < BUSTER_DAEMON_TEST_PROGRAMS; p += 1)
            {
                daemon_test_case(&test, &daemon_test_programs[p], pie, incremental, true);
            }
            daemon_test_expect(&test, !started || daemon_test_stop(&test), "the daemon stops with status 0", "after its links");
        }
        // The edits of a size of their own, one daemon for them all: each kind and option is a link of its own.
        static const char* const resize_kinds[] = { "-pie", "-no-pie", "-shared" };
        static const char* const resize_options[] = { NULL, "--incremental", "--gc-sections", BUSTER_DAEMON_TEST_PLAIN };
        const bool resizable = daemon_test_resize_prepare(&test);
        daemon_test_expect(&test, resizable, "the units of the edits of a size of their own compile", test.clang);
        const bool resizing = resizable && daemon_test_start(&test, NULL);
        daemon_test_expect(&test, resizing || !resizable, "the daemon starts", test.socket);
        for (uint32_t i = 0; resizing && i < 12; i += 1)
        {
            daemon_test_resize_case(&test, resize_kinds[i % 3], resize_options[i / 3], i % 3 == 1 ? "sections" : "whole");
        }
        // --incremental beside a merge of one kind and of none, which the daemon patches as well, and beside the options
        // with which it doesn't patch a new size: each on one kind of output, then those on another.
        static const char* const resize_combined[] = {
            "--incremental," BUSTER_DAEMON_TEST_POOL, "--incremental," BUSTER_DAEMON_TEST_MERGE, "--incremental,-Map=resize.map",
            "--incremental,--gc-sections,-Map=resize.map", "--incremental," BUSTER_DAEMON_TEST_PLAIN,
        };
        for (uint32_t i = 0; resizing && i < 5; i += 1)
        {
            daemon_test_resize_case(&test, resize_kinds[i % 3], resize_combined[i], i % 3 == 1 ? "sections" : "whole");
        }
        if (resizing)
        {
            daemon_test_edits(&test);
            daemon_test_references_run(&test);
            daemon_test_pools(&test);
        }
        daemon_test_expect(&test, !resizing || daemon_test_stop(&test), "the daemon stops with status 0", "after the edits of a size of their own");
        char conf[BUSTER_DAEMON_TEST_PATH_BYTES + 64];
        snprintf(conf, sizeof(conf), "%s/ld.so.conf", test.directory);
        setenv("BUSTER_TEST_LD_SO_CONF", conf, 1);
        const bool beside_started = daemon_test_start(&test, NULL);
        daemon_test_expect(&test, beside_started, "the daemon for what else decides a link starts", test.socket);
        if (beside_started)
        {
            daemon_test_beside(&test);
        }
        daemon_test_expect(&test, !beside_started || daemon_test_stop(&test), "the daemon for what else decides a link stops with status 0", "after its links");
        unsetenv("BUSTER_TEST_LD_SO_CONF");
        // Two entries for three programs: each seed evicts the oldest, and each edit's link finds its entry gone or
        // reseeded; its output must still be the fresh link's.
        const bool started = daemon_test_start(&test, "2");
        daemon_test_expect(&test, started, "the daemon of two entries starts", test.socket);
        for (uint32_t p = 0; started && p < BUSTER_DAEMON_TEST_PROGRAMS; p += 1)
        {
            char patched[64];
            snprintf(patched, sizeof(patched), "%s-%d%d-daemon", daemon_test_programs[p].name, 1, 0);
            const bool linked = daemon_test_compile(&test, &daemon_test_programs[p], 0) && daemon_test_link(&test, &daemon_test_programs[p], true, false, true, patched);
            daemon_test_expect(&test, linked, "the seed links through the daemon of two entries", daemon_test_programs[p].name);
        }
        for (uint32_t p = 0; started && p < BUSTER_DAEMON_TEST_PROGRAMS; p += 1)
        {
            daemon_test_case(&test, &daemon_test_programs[p], true, false, false);
        }
        if (started)
        {
            daemon_test_strings(&test);
            daemon_test_unwind(&test);
            daemon_test_icf(&test);
            daemon_test_absolutes(&test);
            daemon_test_canonical_plt(&test);
        }
        daemon_test_expect(&test, !started || daemon_test_stop(&test), "the daemon of two entries stops with status 0", "after its links");
        const bool version_started = daemon_test_start(&test, NULL);
        daemon_test_expect(&test, version_started, "the daemon for the version options starts", test.socket);
        static const char* const version_options[] = { "-v", "-V", "--version", "-version" };
        for (uint32_t c = 0; version_started && c < 4 * sizeof(version_options) / sizeof(version_options[0]); c += 1)
        {
            daemon_test_prints(&test, version_options[c / 4], "GNU ld-compatible", (c & 1) != 0, (c & 2) != 0);
        }
        // The files of the link and its map, which name the object.
        static const char* const file_options[] = { "--trace", "-t", "--print-map", "-trace", "-print-map" };
        for (uint32_t c = 0; version_started && c < 2 * sizeof(file_options) / sizeof(file_options[0]); c += 1)
        {
            char object[64];
            snprintf(object, sizeof(object), "%s.o", daemon_test_programs[1].name);
            daemon_test_prints(&test, file_options[c / 2], object, true, (c & 1) != 0);
        }
        if (version_started)
        {
            daemon_test_unread(&test, NULL);
            daemon_test_unread(&test, "--incremental");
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
        // Last, since it leaves the test without the two variables.
        for (uint32_t c = 0; c < (thin ? 2 : 1); c += 1)
        {
            test.client = c == 0 ? test.ld : thin_client;
            setenv("LD_RUN_PATH", "conf-2", 1);
            setenv("LD_LIBRARY_PATH", "conf-2", 1);
            const bool client_started = beside_started && daemon_test_start(&test, NULL);
            unsetenv("LD_RUN_PATH");
            unsetenv("LD_LIBRARY_PATH");
            daemon_test_expect(&test, client_started, "the daemon for what a client has of its own starts", test.client);
            if (client_started)
            {
                daemon_test_client(&test);
            }
            daemon_test_expect(&test, !client_started || daemon_test_stop(&test), "the daemon for what a client has of its own stops with status 0", test.client);
        }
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
