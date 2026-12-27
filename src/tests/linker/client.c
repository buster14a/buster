// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The clients of buster-ld's daemon (#6269): buster-ldc, which does nothing but ask it, and buster-ld itself, which asks it
// first when it has a socket. Both link by themselves when no daemon answers, so a daemon that never serves would go
// unnoticed. Hence three kinds of runs, each of whose outputs must be the bytes of a link without a daemon:
//
// - Served by the daemon. A relay stands between the client and a real daemon, and must have handed on one whole request
//   and its answer. buster-ldc also stands alone in its directory: it looks for buster-ld only beside itself, so there
//   the link can only be the daemon's. A link that fails must end with the same status and messages, and isn't tried
//   again. One line is longer than the client's buffer on the stack.
// - By itself: with no socket, with a dead one, and with a false daemon that breaks off or answers wrongly. buster-ldc
//   starts the buster-ld beside it with the same arguments, and that one asks the daemon again. So the false daemon
//   closes its listening socket with the first connection, and the link must be a local one. Once it stays for a second
//   connection, which it relays: then buster-ld's own request is the one that is served.
// - Not at all: buster-ldc with no daemon that serves and no buster-ld beside it says so and ends with 127.
//
// client BUSTER_LD BUSTER_LDC...   CLANG in the environment names another clang

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <buster/linker/wire.h>

extern char** environ;

#define BUSTER_CLIENT_TEST_TIMEOUT 120000    // milliseconds, for a link or a connection
#define BUSTER_CLIENT_TEST_AFTER 5000        // for what stands behind the socket, once the client has ended
#define BUSTER_CLIENT_TEST_ARGUMENTS 4096
#define BUSTER_CLIENT_TEST_LONG 1500 // arguments of 64 bytes or so: more than BUSTER_LD_STACK_WIRE
#define BUSTER_CLIENT_TEST_ENOUGH 20            // failures, after which the rest isn't run

// What stands behind the client's socket.
typedef enum ClientTestDaemon
{
    BUSTER_CLIENT_TEST_RELAY,       // the real daemon, through a relay
    BUSTER_CLIENT_TEST_NO_SOCKET,   // nothing
    BUSTER_CLIENT_TEST_DEAD_SOCKET, // a socket on which nobody listens any more
    // False daemons, each for one connection.
    BUSTER_CLIENT_TEST_HANGS_UP,      // before it reads the request
    BUSTER_CLIENT_TEST_SAYS_NOTHING,  // after it has read the request
    BUSTER_CLIENT_TEST_WRONG_MAGIC,   // the answer of a daemon of the version before, with status 0
    BUSTER_CLIENT_TEST_HALF_ANSWER,   // half of the answer's header
    BUSTER_CLIENT_TEST_SHORT_MESSAGE, // fewer bytes of messages than its header says, with status 0
    BUSTER_CLIENT_TEST_LONG_MESSAGE,  // more messages than a client takes, with status 0
    BUSTER_CLIENT_TEST_FALSE_DAEMONS_END,
    BUSTER_CLIENT_TEST_SECOND_TRY = BUSTER_CLIENT_TEST_FALSE_DAEMONS_END, // hangs up once and relays the second connection
} ClientTestDaemon;

static const char* const client_test_daemons[] = {
    "the daemon behind a relay", "no socket", "a dead socket", "a daemon that hangs up", "a daemon that says nothing", "the answer of an older daemon",
    "half an answer", "an answer with too few messages", "an answer with too many messages", "a daemon that serves the second request",
};

typedef struct ClientTest ClientTest;
struct ClientTest
{
    char directory[128];
    char socket[160]; // the clients'
    char real[160];   // the real daemon's own
    char ld[PATH_MAX];
    char* line[BUSTER_CLIENT_TEST_ARGUMENTS]; // the arguments of a link, from clang
    int line_count;
    int line_input; // where its object stands
    pid_t daemon;
    uint32_t checks;
    uint32_t failures;
};

// A client in two places: alone in a directory, and beside buster-ld.
typedef struct ClientTestClient ClientTestClient;
struct ClientTestClient
{
    const char* name;
    char alone[PATH_MAX];
    char beside[PATH_MAX];
    bool links; // it is buster-ld itself, which needs none beside it
};

static void client_test_expect(ClientTest* test, bool condition, const char* client, const char* daemon, const char* what)
{
    test->checks += 1;
    if (!condition)
    {
        test->failures += 1;
        printf("  client: FAIL: %s with %s: %s\n", client, daemon, what);
    }
}

// A path in the test's directory; the last eight stay valid.
static const char* client_test_path(const ClientTest* test, const char* name)
{
    static char paths[8][PATH_MAX];
    static uint32_t next;
    char* const path = paths[next % 8];
    next += 1;
    snprintf(path, sizeof(paths[0]), "%s/%s", test->directory, name);
    return path;
}

// Waits for a child, at most so many milliseconds, then kills it: its exit status, or 128 and the signal, or -1.
static int client_test_wait(pid_t child, int timeout)
{
    const int descriptor = (int)syscall(SYS_pidfd_open, child, 0);
    struct pollfd ended = { .fd = descriptor, .events = POLLIN };
    int ready = -1;
    do
    {
        ready = descriptor >= 0 ? poll(&ended, 1, timeout) : 1;
    }
    while (ready < 0 && errno == EINTR);
    if (ready == 0)
    {
        kill(child, SIGKILL);
    }
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    int status = 0;
    pid_t waited = waitpid(child, &status, 0);
    while (waited < 0 && errno == EINTR)
    {
        waited = waitpid(child, &status, 0);
    }
    return ready == 0 || waited != child ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

// Starts a program with its output and messages in LOG. SOCKET is BUSTER_LD_SOCKET's value, or null for none.
static pid_t client_test_start(char* const* arguments, const char* socket_path, const char* log)
{
    pid_t child = -1;
    posix_spawn_file_actions_t actions;
    if (socket_path != NULL)
    {
        setenv("BUSTER_LD_SOCKET", socket_path, 1);
    }
    if (posix_spawn_file_actions_init(&actions) == 0)
    {
        const bool ready = posix_spawn_file_actions_addopen(&actions, 1, log, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 && posix_spawn_file_actions_adddup2(&actions, 1, 2) == 0;
        if (!ready || posix_spawnp(&child, arguments[0], &actions, NULL, arguments, environ) != 0)
        {
            child = -1;
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    unsetenv("BUSTER_LD_SOCKET");
    return child;
}

static int client_test_run(char* const* arguments, const char* socket_path, const char* log)
{
    const pid_t child = client_test_start(arguments, socket_path, log);
    return child > 0 ? client_test_wait(child, BUSTER_CLIENT_TEST_TIMEOUT) : -1;
}

// A file's bytes, which the caller frees, or null.
static char* client_test_read(const char* path, size_t* length)
{
    char* bytes = NULL;
    struct stat st = { 0 };
    FILE* const file = fopen(path, "rb");
    *length = 0;
    if (file != NULL && fstat(fileno(file), &st) == 0)
    {
        bytes = malloc((size_t)st.st_size + 1);
        if (bytes != NULL)
        {
            *length = fread(bytes, 1, (size_t)st.st_size, file);
            bytes[*length] = 0;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return bytes;
}

static bool client_test_same(const char* a, const char* b)
{
    size_t lengths[2];
    char* const x = client_test_read(a, &lengths[0]);
    char* const y = client_test_read(b, &lengths[1]);
    const bool same = x != NULL && y != NULL && lengths[0] == lengths[1] && memcmp(x, y, lengths[0]) == 0;
    free(x);
    free(y);
    return same;
}

static bool client_test_write(const char* path, const char* text, mode_t mode)
{
    FILE* const file = fopen(path, "wb");
    const bool written = file != NULL && fputs(text, file) >= 0;
    return file != NULL && fclose(file) == 0 && written && chmod(path, mode) == 0;
}

static bool client_test_copy(const char* from, const char* to)
{
    char* arguments[] = { "cp", (char*)from, (char*)to, NULL };
    return client_test_run(arguments, NULL, "/dev/null") == 0;
}

// ---------------------------------------------------------------------------
// What stands behind the socket
// ---------------------------------------------------------------------------

static bool client_test_move(int fd, void* bytes, size_t length, bool in)
{
    size_t done = 0;
    bool good = true;
    while (good && done < length)
    {
        const ssize_t moved = in ? read(fd, (char*)bytes + done, length - done) : send(fd, (char*)bytes + done, length - done, MSG_NOSIGNAL);
        good = moved > 0 || (moved < 0 && errno == EINTR);
        done += moved > 0 ? (size_t)moved : 0;
    }
    return good;
}

static int client_test_socket(const char* path, bool listens)
{
    struct sockaddr_un address = { .sun_family = AF_UNIX };
    snprintf(address.sun_path, sizeof(address.sun_path), "%s", path);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const struct sockaddr* const to = (const struct sockaddr*)&address;
    const bool good = fd >= 0 && (listens ? bind(fd, to, sizeof(address)) == 0 && listen(fd, 8) == 0 : connect(fd, to, sizeof(address)) == 0);
    if (fd >= 0 && !good)
    {
        close(fd);
    }
    return good ? fd : -1;
}

static int client_test_accept(int listener)
{
    struct pollfd coming = { .fd = listener, .events = POLLIN };
    return poll(&coming, 1, BUSTER_CLIENT_TEST_TIMEOUT) == 1 ? accept(listener, NULL, NULL) : -1;
}

// Reads a request with all its arguments: header and payload in one buffer, or null if it isn't one of `count` arguments.
static uint8_t* client_test_request(int client, uint32_t count, size_t* length)
{
    DaemonWireRequest request = { 0 };
    uint8_t* bytes = NULL;
    if (client_test_move(client, &request, sizeof(request), true) && request.magic == BUSTER_LD_MAGIC && request.kind == 0 && request.argc == count)
    {
        *length = sizeof(request) + request.payload_bytes;
        bytes = malloc(*length);
        memcpy(bytes, &request, sizeof(request));
        if (!client_test_move(client, bytes + sizeof(request), request.payload_bytes, true))
        {
            free(bytes);
            bytes = NULL;
        }
    }
    return bytes;
}

// Hands a client's request to the daemon at `path` and its answer back: whether both were whole.
static bool client_test_relay(int client, const char* path, uint32_t count)
{
    size_t length = 0;
    uint8_t* const request = client_test_request(client, count, &length);
    const int daemon = request != NULL ? client_test_socket(path, false) : -1;
    DaemonWireResponse response = { 0 };
    bool good = daemon >= 0 && client_test_move(daemon, request, length, false) && client_test_move(daemon, &response, sizeof(response), true);
    good = good && response.magic == BUSTER_LD_MAGIC;
    char* const messages = good ? malloc(response.stderr_bytes + 1u) : NULL;
    good = good && client_test_move(daemon, messages, response.stderr_bytes, true);
    good = good && client_test_move(client, &response, sizeof(response), false) && client_test_move(client, messages, response.stderr_bytes, false);
    free(messages);
    free(request);
    return good;
}

// A false daemon's way with its one connection: whether the client did its part.
static bool client_test_break(int client, ClientTestDaemon kind, uint32_t count)
{
    bool good = true;
    if (kind != BUSTER_CLIENT_TEST_HANGS_UP)
    {
        size_t length = 0;
        uint8_t* const request = client_test_request(client, count, &length);
        DaemonWireResponse response = { .magic = BUSTER_LD_MAGIC };
        response.magic -= kind == BUSTER_CLIENT_TEST_WRONG_MAGIC ? 1u << 24 : 0u; // the version is its last byte
        response.stderr_bytes = kind == BUSTER_CLIENT_TEST_SHORT_MESSAGE ? 100u : kind == BUSTER_CLIENT_TEST_LONG_MESSAGE ? BUSTER_LD_MAX_PAYLOAD + 1u : 0u;
        const size_t answer = kind == BUSTER_CLIENT_TEST_SAYS_NOTHING ? 0 : kind == BUSTER_CLIENT_TEST_HALF_ANSWER ? sizeof(response) / 2 : sizeof(response);
        good = request != NULL && client_test_move(client, &response, answer, false);
        // A client that has read enough may hang up meanwhile.
        const size_t messages = kind == BUSTER_CLIENT_TEST_SHORT_MESSAGE ? 11u : kind == BUSTER_CLIENT_TEST_LONG_MESSAGE ? BUSTER_LD_MAX_PAYLOAD + 1u : 0u;
        char* const text = messages != 0u ? malloc(messages) : NULL;
        if (good && text != NULL)
        {
            memset(text, '?', messages);
            (void)client_test_move(client, text, messages, false);
        }
        free(text);
        free(request);
    }
    return good;
}

// Puts `kind` behind the socket at `path`, in a process that ends with status 0 once it has done its part. It takes one
// connection and closes its listening socket with it, but for the second try. 0 where there is none, -1 on a failure.
static pid_t client_test_behind(const ClientTest* test, ClientTestDaemon kind, const char* path, uint32_t count)
{
    pid_t child = 0;
    unlink(path);
    if (kind != BUSTER_CLIENT_TEST_NO_SOCKET)
    {
        const int listener = client_test_socket(path, true);
        fflush(stdout);
        child = listener < 0 ? -1 : kind == BUSTER_CLIENT_TEST_DEAD_SOCKET ? 0 : fork();
        if (child == 0 && kind != BUSTER_CLIENT_TEST_DEAD_SOCKET)
        {
            int client = client_test_accept(listener);
            bool good = client >= 0;
            if (good && kind == BUSTER_CLIENT_TEST_SECOND_TRY)
            {
                close(client);
                client = client_test_accept(listener);
                good = client >= 0;
            }
            close(listener);
            good = good && (kind == BUSTER_CLIENT_TEST_RELAY || kind == BUSTER_CLIENT_TEST_SECOND_TRY ? client_test_relay(client, test->real, count) : client_test_break(client, kind, count));
            _exit(good ? 0 : 1);
        }
        if (listener >= 0)
        {
            close(listener);
        }
    }
    return child;
}

// ---------------------------------------------------------------------------
// The runs
// ---------------------------------------------------------------------------

typedef enum ClientTestLink
{
    BUSTER_CLIENT_TEST_GOOD,
    BUSTER_CLIENT_TEST_BAD,  // a symbol is missing
    BUSTER_CLIENT_TEST_LONG_LINE,
} ClientTestLink;

static const char* const client_test_links[] = { "good", "bad", "long" };

// The command line of a link by `program`: how many arguments follow it.
static uint32_t client_test_line(const ClientTest* test, const char* program, ClientTestLink link, char* arguments[BUSTER_CLIENT_TEST_ARGUMENTS])
{
    static char directories[BUSTER_CLIENT_TEST_LONG][80];
    uint32_t count = 0;
    arguments[count++] = (char*)program;
    for (uint32_t i = 0; link == BUSTER_CLIENT_TEST_LONG_LINE && i < BUSTER_CLIENT_TEST_LONG; i += 1)
    {
        snprintf(directories[i], sizeof(directories[i]), "-L/no/directory/of/this/name/is/there/so/it/only/takes/room/%04u", i);
        arguments[count++] = directories[i];
    }
    for (int i = 0; i < test->line_count; i += 1)
    {
        arguments[count++] = i == test->line_input && link == BUSTER_CLIENT_TEST_BAD ? (char*)client_test_path(test, "bad.o") : test->line[i];
    }
    arguments[count] = NULL;
    return count - 1;
}

// Runs one link with something behind the client's socket. `other` is buster-ldc without a buster-ld beside it, where no
// daemon serves: then status 127 and its message are right, and otherwise what a link without a daemon gives.
static void client_test_case(ClientTest* test, const ClientTestClient* client, const char* program, ClientTestDaemon kind, ClientTestLink link, bool other)
{
    static char* arguments[BUSTER_CLIENT_TEST_ARGUMENTS];
    char what[256], name[32];
    const char* const output = client_test_path(test, "output");
    const char* const log = client_test_path(test, "log");
    const uint32_t count = client_test_line(test, program, link, arguments);
    unlink(output);
    const pid_t behind = client_test_behind(test, kind, test->socket, count);
    const int status = client_test_run(arguments, test->socket, log);
    const int served = behind > 0 ? client_test_wait(behind, BUSTER_CLIENT_TEST_AFTER) : behind;
    snprintf(what, sizeof(what), "the %s link: the other side of the socket didn't get one whole request", client_test_links[link]);
    client_test_expect(test, served == 0, client->name, client_test_daemons[kind], what);
    if (other)
    {
        size_t length = 0;
        char* const messages = client_test_read(log, &length);
        snprintf(what, sizeof(what), "status %d and not 127, or no word of the missing buster-ld, or an output", status);
        client_test_expect(test, status == 127 && messages != NULL && strcmp(messages, "buster-ldc: cannot execute sibling buster-ld\n") == 0 && access(output, F_OK) != 0, client->name, client_test_daemons[kind],
                           what);
        free(messages);
    }
    else
    {
        snprintf(what, sizeof(what), "the %s link ends with status %d", client_test_links[link], status);
        client_test_expect(test, link == BUSTER_CLIENT_TEST_BAD ? status == 1 : status == 0, client->name, client_test_daemons[kind], what);
        snprintf(name, sizeof(name), "%s.log", client_test_links[link]);
        snprintf(what, sizeof(what), "the %s link's messages aren't those of a link without a daemon", client_test_links[link]);
        client_test_expect(test, client_test_same(log, client_test_path(test, name)), client->name, client_test_daemons[kind], what);
        snprintf(what, sizeof(what), "the %s link's output isn't that of a link without a daemon", client_test_links[link]);
        client_test_expect(test, link == BUSTER_CLIENT_TEST_BAD ? access(output, F_OK) != 0 : client_test_same(output, client_test_path(test, client_test_links[link])), client->name,
                           client_test_daemons[kind], what);
    }
}

// Whether `program --ping` or `--stop` of the socket, named as `form` says, ends with `status`.
static bool client_test_ask(const ClientTest* test, const char* program, const char* request, const char* form, const char* socket_path, int status)
{
    char joined[PATH_MAX + 16];
    snprintf(joined, sizeof(joined), "--socket=%s", socket_path);
    char* const spaced[] = { (char*)program, (char*)request, "--socket", (char*)socket_path, NULL };
    char* const equals[] = { (char*)program, joined, (char*)request, NULL };
    char* const variable[] = { (char*)program, (char*)request, NULL };
    char* const* arguments = strcmp(form, "spaced") == 0 ? spaced : strcmp(form, "equals") == 0 ? equals : variable;
    return client_test_run(arguments, strcmp(form, "variable") == 0 ? socket_path : NULL, client_test_path(test, "log")) == status;
}

static void client_test_client(ClientTest* test, const ClientTestClient* client)
{
    // Served: alone in its directory, where buster-ldc has nobody else to turn to.
    for (uint32_t link = 0; test->failures < BUSTER_CLIENT_TEST_ENOUGH && link <= BUSTER_CLIENT_TEST_LONG_LINE; link += 1)
    {
        client_test_case(test, client, client->alone, BUSTER_CLIENT_TEST_RELAY, (ClientTestLink)link, false);
        client_test_case(test, client, client->beside, BUSTER_CLIENT_TEST_RELAY, (ClientTestLink)link, false);
    }
    // By itself, or not at all.
    for (uint32_t kind = BUSTER_CLIENT_TEST_NO_SOCKET; test->failures < BUSTER_CLIENT_TEST_ENOUGH && kind < BUSTER_CLIENT_TEST_FALSE_DAEMONS_END; kind += 1)
    {
        for (uint32_t link = 0; link <= BUSTER_CLIENT_TEST_LONG_LINE; link += 1)
        {
            client_test_case(test, client, client->beside, (ClientTestDaemon)kind, (ClientTestLink)link, false);
        }
        client_test_case(test, client, client->alone, (ClientTestDaemon)kind, BUSTER_CLIENT_TEST_GOOD, !client->links);
    }
    if (!client->links && test->failures < BUSTER_CLIENT_TEST_ENOUGH)
    {
        client_test_case(test, client, client->beside, BUSTER_CLIENT_TEST_SECOND_TRY, BUSTER_CLIENT_TEST_GOOD, false);
    }
    static const char* const forms[] = { "spaced", "equals", "variable" };
    for (uint32_t i = 0; i < 3; i += 1)
    {
        client_test_expect(test, client_test_ask(test, client->alone, "--ping", forms[i], test->real, 0), client->name, "the daemon", "--ping finds no daemon where there is one");
        client_test_expect(test, client_test_ask(test, client->alone, "--ping", forms[i], "/nobody/listens/here", 1), client->name, "no socket", "--ping finds a daemon where there is none");
    }
}

// The arguments of a link of good.o, as clang hands them to a linker, and what buster-ld makes of the three links by itself.
static bool client_test_prepare(ClientTest* test)
{
    const char* const clang = getenv("CLANG") != NULL ? getenv("CLANG") : "clang";
    static char script[PATH_MAX + 64], ld_path[PATH_MAX + 16];
    snprintf(script, sizeof(script), "#!/bin/sh\nprintf '%%s\\n' \"$@\" > '%s/line'\n", test->directory);
    snprintf(ld_path, sizeof(ld_path), "--ld-path=%s/linker", test->directory);
    char* const objects[2] = { strdup(client_test_path(test, "good.o")), strdup(client_test_path(test, "bad.o")) };
    char* const output = strdup(client_test_path(test, "output"));
    char* good[] = { (char*)clang, "-O1", "-c", (char*)client_test_path(test, "good.c"), "-o", objects[0], NULL };
    char* bad[] = { (char*)clang, "-O1", "-c", (char*)client_test_path(test, "bad.c"), "-o", objects[1], NULL };
    char* line[] = { (char*)clang, ld_path, objects[0], "-o", output, NULL };
    bool ready = client_test_write(client_test_path(test, "linker"), script, 0755);
    ready = ready && client_test_write(client_test_path(test, "good.c"), "#include <stdio.h>\nint main(void) { return printf(\"linked\\n\") == 7 ? 0 : 1; }\n", 0644);
    ready = ready && client_test_write(client_test_path(test, "bad.c"), "int nobody_defines_this(void);\nint main(void) { return nobody_defines_this(); }\n", 0644);
    ready = ready && client_test_run(good, NULL, "/dev/null") == 0 && client_test_run(bad, NULL, "/dev/null") == 0 && client_test_run(line, NULL, "/dev/null") == 0;
    size_t length = 0;
    char* const text = ready ? client_test_read(client_test_path(test, "line"), &length) : NULL;
    test->line_input = -1;
    for (char* word = text != NULL ? strtok(text, "\n") : NULL; word != NULL && test->line_count < BUSTER_CLIENT_TEST_ARGUMENTS - BUSTER_CLIENT_TEST_LONG - 2; word = strtok(NULL, "\n"))
    {
        test->line_input = strcmp(word, objects[0]) == 0 ? test->line_count : test->line_input;
        test->line[test->line_count] = word;
        test->line_count += 1;
    }
    ready = ready && test->line_input >= 0;
    for (uint32_t link = 0; ready && link <= BUSTER_CLIENT_TEST_LONG_LINE; link += 1)
    {
        static char* arguments[BUSTER_CLIENT_TEST_ARGUMENTS];
        char log[32];
        snprintf(log, sizeof(log), "%s.log", client_test_links[link]);
        (void)client_test_line(test, test->ld, (ClientTestLink)link, arguments);
        const int status = client_test_run(arguments, NULL, client_test_path(test, log));
        ready = link == BUSTER_CLIENT_TEST_BAD ? status == 1 && access(output, F_OK) != 0 : status == 0 && rename(output, client_test_path(test, client_test_links[link])) == 0;
    }
    char* const program[] = { (char*)client_test_path(test, "good"), NULL };
    return ready && client_test_run(program, NULL, "/dev/null") == 0;
}

// Starts the real daemon and waits until it listens.
static bool client_test_daemon(ClientTest* test)
{
    char* const arguments[] = { test->ld, "--daemon", "--socket", test->real, NULL };
    test->daemon = client_test_start(arguments, NULL, client_test_path(test, "daemon.log"));
    int listening = -1;
    for (uint32_t i = 0; test->daemon > 0 && listening < 0 && i < 6000; i += 1)
    {
        listening = client_test_socket(test->real, false);
        if (listening < 0)
        {
            usleep(5000);
        }
    }
    if (listening >= 0)
    {
        close(listening);
    }
    return listening >= 0;
}

int main(int argc, char** argv)
{
    int result = 2;
    static ClientTest test;
    static ClientTestClient clients[8];
    const uint32_t count = argc > 2 && argc < 10 ? (uint32_t)argc - 1u : 0u;
    const char* const temporary = getenv("TMPDIR") != NULL && getenv("TMPDIR")[0] != 0 ? getenv("TMPDIR") : "/tmp";
    snprintf(test.directory, sizeof(test.directory), "%.80s/buster-client-XXXXXX", temporary);
    unsetenv("BUSTER_LD_SOCKET");
    if (count == 0u)
    {
        fprintf(stderr, "usage: client BUSTER_LD BUSTER_LDC...\n");
    }
    else if (realpath(argv[1], test.ld) == NULL || access(test.ld, X_OK) != 0 || mkdtemp(test.directory) == NULL)
    {
        fprintf(stderr, "client: no executable %s, or no directory under %s\n", argv[1], temporary);
    }
    else
    {
        snprintf(test.socket, sizeof(test.socket), "%s/socket", test.directory);
        snprintf(test.real, sizeof(test.real), "%s/daemon", test.directory);
        bool ready = client_test_prepare(&test);
        client_test_expect(&test, ready, "buster-ld", "no socket", "the links without a daemon that all others are compared with");
        for (uint32_t i = 0; ready && i < count; i += 1)
        {
            // Each client in two directories of its own: nothing beside it in the first, buster-ld in the second.
            ClientTestClient* const client = &clients[i];
            char name[48];
            client->links = i == 0u;
            client->name = client->links ? "buster-ld" : argv[i + 1u];
            const char* const file = client->links ? "buster-ld" : "buster-ldc";
            snprintf(name, sizeof(name), "alone%u", i);
            ready = mkdir(client_test_path(&test, name), 0755) == 0;
            snprintf(client->alone, sizeof(client->alone), "%.200s/alone%u/%s", test.directory, i, file);
            snprintf(name, sizeof(name), "beside%u", i);
            ready = ready && mkdir(client_test_path(&test, name), 0755) == 0;
            snprintf(client->beside, sizeof(client->beside), "%.200s/beside%u/%s", test.directory, i, file);
            snprintf(name, sizeof(name), "beside%u/buster-ld", i);
            ready = ready && client_test_copy(argv[i + 1u], client->alone) && client_test_copy(test.ld, client_test_path(&test, name));
            ready = ready && (client->links || client_test_copy(argv[i + 1u], client->beside));
            client_test_expect(&test, ready, client->name, "no socket", "its two places");
        }
        const bool started = ready && client_test_daemon(&test);
        client_test_expect(&test, started || !ready, "buster-ld", "the daemon", "it doesn't start");
        for (uint32_t i = 0; started && i < count; i += 1)
        {
            client_test_client(&test, &clients[i]);
        }
        if (test.daemon > 0)
        {
            // The last client stops the daemon, and then finds none.
            const ClientTestClient* const last = &clients[count - 1u];
            const bool stopped = started && client_test_ask(&test, last->alone, "--stop", "spaced", test.real, 0);
            client_test_expect(&test, stopped, last->name, "the daemon", "--stop doesn't end with status 0");
            if (!stopped)
            {
                kill(test.daemon, SIGKILL);
            }
            client_test_expect(&test, client_test_wait(test.daemon, BUSTER_CLIENT_TEST_TIMEOUT) == 0, last->name, "the daemon", "it doesn't end with status 0 after --stop");
            client_test_expect(&test, client_test_ask(&test, last->alone, "--stop", "spaced", test.real, 1), last->name, "a daemon that has stopped", "--stop finds one");
        }
        printf("buster-ld's clients: %u checks of %u clients, %u failures\n", test.checks, count, test.failures);
        if (test.failures == 0u)
        {
            char* const arguments[] = { "rm", "-rf", test.directory, NULL };
            client_test_run(arguments, NULL, "/dev/null");
        }
        else
        {
            printf("buster-ld's clients: the files are in %s\n", test.directory);
        }
        result = test.failures == 0u ? 0 : 1;
    }
    return result;
}
