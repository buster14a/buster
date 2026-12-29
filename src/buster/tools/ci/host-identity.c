// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The coverage record's host identity, which 9700x.yml's 9700X jobs record: what the repository doesn't pin and the
// native inventory uses.
//
//   host-identity [--cpuinfo FILE]
//
// prints the identity and adds `host=IDENTITY` to $GITHUB_OUTPUT: the kernel, the microcode, glibc, and a digest of the
// software. The digest covers the package database's every package and version; each external tool the inventory calls
// (GCC and its cc1, cc1plus and collect2, binutils, gdb, perf, valgrind, mold, wild, make, file, the shell) and every
// shared library it loads; the runtime GCC links a static program with (test-static's cc -static); and every file of
// the packages that own any of those, or of the C toolchain's (gcc, gcc-libs, glibc, binutils, linux-api-headers).
// Those files are the headers, static libraries, startup objects, linker scripts and configuration, by content. A tool
// or runtime file absent is recorded as absent. A component that can't be read (no package database, a package query
// that fails or doesn't answer completely, a file that can't be hashed) leaves no identity at all, never a placeholder
// that another unread one would match: no reuse holds, and a warning says why. It exits with 0 either way.
//
// A nightly's reuse compares identities between runs, so the text that is hashed must not change without need.
// src/tests/tools/ci/nightly-fixtures.c runs it against stand-in tools. CI tooling outside the compile path, with no
// vector path.

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../string.c"
#include "../../sha256.c"
#include "../../file.c"
#include "../../os_calls.c"
#pragma GCC diagnostic pop

typedef struct Lines Lines;
struct Lines
{
    char** items;
    size_t count;
    size_t capacity;
};

static const char* const inventory_tools[] = {
    "cc", "gcc", "g++", "as", "ld", "ld.bfd", "readelf", "objdump", "objcopy", "nm", "ar", "gdb", "perf", "valgrind", "mold", "wild", "make", "file",
    "sh", "bash", "env"
};
static const char* const gcc_programs[] = { "cc1", "cc1plus", "collect2" };
static const char* const static_runtime[] = {
    "libc.a", "libm.a", "libpthread.a", "crt1.o", "crti.o", "crtn.o", "crtbeginT.o", "crtend.o", "libgcc.a", "libgcc_eh.a"
};
static const char* const toolchain_packages[] = { "gcc", "gcc-libs", "glibc", "binutils", "linux-api-headers" };

static const char unowned_prefix[] = "error: No package owns /";

__attribute__((noreturn)) static void die(const char* what)
{
    fprintf(stderr, "host-identity: %s: %s\n", what, strerror(errno));
    exit(1);
}

__attribute__((format(printf, 1, 2))) static char* text_of(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    if (vasprintf(&text, format, arguments) < 0)
    {
        die("out of memory");
    }
    va_end(arguments);
    return text;
}

static void lines_add(Lines* lines, char* text)
{
    if (lines->count + 1 >= lines->capacity)
    {
        lines->capacity = lines->capacity == 0 ? 64 : 2 * lines->capacity;
        lines->items = realloc(lines->items, lines->capacity * sizeof(lines->items[0]));
        if (lines->items == NULL)
        {
            die("out of memory");
        }
    }
    lines->items[lines->count] = text;
    lines->count += 1;
    lines->items[lines->count] = NULL;
}

// The lines of `text` that aren't empty.
static Lines lines_of(const char* text)
{
    Lines lines = { 0 };
    for (const char* at = text; *at != 0; )
    {
        const size_t length = strcspn(at, "\n");
        if (length != 0)
        {
            lines_add(&lines, text_of("%.*s", (int)length, at));
        }
        at += length + (at[length] != 0);
    }
    return lines;
}

static int text_order(const void* left, const void* right)
{
    return strcmp(*(char* const*)left, *(char* const*)right);
}

// The lines in the bytes' order, each once.
static Lines sorted(const Lines* lines)
{
    Lines result = { 0 };
    for (size_t i = 0; i < lines->count; i += 1)
    {
        lines_add(&result, lines->items[i]);
    }
    if (result.count != 0)
    {
        qsort(result.items, result.count, sizeof(result.items[0]), text_order);
    }
    size_t kept = 0;
    for (size_t i = 0; i < result.count; i += 1)
    {
        if (kept == 0 || strcmp(result.items[kept - 1], result.items[i]) != 0)
        {
            result.items[kept] = result.items[i];
            kept += 1;
        }
    }
    result.count = kept;
    return result;
}

// Whether every one of `lines` is in `whole`, which is sorted.
static bool all_in(const Lines* lines, const Lines* whole)
{
    bool found = true;
    for (size_t i = 0; found && i < lines->count; i += 1)
    {
        found = whole->count != 0 && bsearch(&lines->items[i], whole->items, whole->count, sizeof(whole->items[0]), text_order) != NULL;
    }
    return found;
}

typedef struct Answer Answer;
struct Answer
{
    int status;
    // The standard output without its last line ends, as a shell's $(...) has it, and the standard error whole.
    char* text;
    char* errors;
};

static char* temporary_text(int descriptor)
{
    PerfBuffer buffer = { 0 };
    char block[65536];
    ssize_t got = lseek(descriptor, 0, SEEK_SET) == 0 ? 1 : -1;
    while (got > 0)
    {
        got = read(descriptor, block, sizeof(block));
        if (got > 0 && !perf_buffer_append(&buffer, (PerfBytes){ .data = (const unsigned char*)block, .size = (size_t)got }))
        {
            die("out of memory");
        }
    }
    if (got < 0 || !perf_buffer_byte(&buffer, 0))
    {
        die("can't read a program's output");
    }
    close(descriptor);
    return (char*)buffer.data;
}

static int temporary_file(void)
{
    char path[] = "/tmp/host-identity.XXXXXX";
    const int descriptor = mkostemp(path, O_CLOEXEC);
    if (descriptor < 0)
    {
        die("can't make a temporary file");
    }
    unlink(path);
    return descriptor;
}

// Runs `command` with `input`, or nothing, as its standard input.
static Answer ask(char** command, const PerfBuffer* input)
{
    const int in = temporary_file();
    const int out = temporary_file();
    const int err = temporary_file();
    if (input != NULL && (write(in, input->data, input->size) != (ssize_t)input->size || lseek(in, 0, SEEK_SET) != 0))
    {
        die("can't write a program's input");
    }
    const pid_t child = fork();
    if (child == 0)
    {
        if (dup2(in, STDIN_FILENO) >= 0 && dup2(out, STDOUT_FILENO) >= 0 && dup2(err, STDERR_FILENO) >= 0)
        {
            execvp(command[0], command);
        }
        _exit(127);
    }
    int raw = 0;
    pid_t waited = -1;
    do
    {
        waited = child > 0 ? waitpid(child, &raw, 0) : -1;
    }
    while (waited < 0 && child > 0 && errno == EINTR);
    if (waited != child || child < 0)
    {
        die("can't run a program");
    }
    close(in);
    Answer answer = { .status = WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw), .text = temporary_text(out), .errors = temporary_text(err) };
    size_t length = strlen(answer.text);
    while (length != 0 && answer.text[length - 1] == '\n')
    {
        length -= 1;
        answer.text[length] = 0;
    }
    return answer;
}

static char* real_path(const char* path)
{
    char* real = realpath(path, NULL);
    return real != NULL ? real : text_of("%s", path);
}

static bool is_file(const char* path)
{
    struct stat status;
    return path[0] != 0 && stat(path, &status) == 0 && S_ISREG(status.st_mode);
}

// The file that a shell runs for `name`, or an empty text.
static char* command_path(const char* name)
{
    char* found = NULL;
    if (strchr(name, '/') != NULL)
    {
        found = is_file(name) && access(name, X_OK) == 0 ? text_of("%s", name) : NULL;
    }
    else
    {
        const char* directories = getenv("PATH");
        for (const char* at = directories != NULL ? directories : ""; found == NULL && *at != 0; )
        {
            const size_t length = strcspn(at, ":");
            char* path = text_of("%.*s/%s", length != 0 ? (int)length : 1, length != 0 ? at : ".", name);
            if (is_file(path) && access(path, X_OK) == 0)
            {
                found = path;
            }
            else
            {
                free(path);
            }
            at += length + (at[length] != 0);
        }
    }
    return found != NULL ? found : text_of("%s", "");
}

// The shared libraries ldd names for `path`, by their real paths: the path of `NAME => PATH (0xADDRESS)`, or of a line
// that has only one.
static void add_libraries(Lines* files, char* path)
{
    char* command[] = { "ldd", path, NULL };
    const Answer answer = ask(command, NULL);
    const Lines lines = lines_of(answer.text);
    for (size_t i = 0; i < lines.count; i += 1)
    {
        char* line = lines.items[i];
        char* library = line + strspn(line, " \t");
        for (char* arrow = strstr(line, "=> "); arrow != NULL; arrow = strstr(arrow + 1, "=> "))
        {
            library = arrow + 3;
        }
        char* space = strchr(library, ' ');
        if (library[0] == '/' && space != NULL && strncmp(space, " (0x", 4) == 0)
        {
            const size_t digits = strspn(space + 4, "0123456789abcdef");
            if (strcmp(space + 4 + digits, ")") == 0)
            {
                *space = 0;
                lines_add(files, real_path(library));
            }
        }
    }
}

// What the ownership query says of one file: `PATH is owned by PACKAGE VERSION`.
static bool ownership_of(const char* line, char** claim, char** version)
{
    static const char middle[] = " is owned by ";
    const char* owner = NULL;
    for (const char* at = strstr(line, middle); at != NULL; at = strstr(at + 1, middle))
    {
        owner = at;
    }
    const char* package = owner != NULL ? owner + sizeof(middle) - 1 : "";
    const char* space = strchr(package, ' ');
    const bool answered = line[0] == '/' && space != NULL && strchr(space + 1, ' ') == NULL;
    if (answered)
    {
        *claim = text_of("%.*s %.*s", (int)(space - package), package, (int)(owner - line), line);
        *version = text_of("%s", package);
    }
    return answered;
}

static char* first_field(const char* line)
{
    return text_of("%.*s", (int)strcspn(line, " "), line);
}

static void add_text(PerfBuffer* buffer, const char* text)
{
    if (!perf_buffer_append(buffer, perf_literal(text)))
    {
        die("out of memory");
    }
}

// A line of sha256sum's by its file's name.
static int hash_order(const void* left, const void* right)
{
    const char* a = *(char* const*)left;
    const char* b = *(char* const*)right;
    return strcmp(a + strcspn(a, " "), b + strcspn(b, " "));
}

// The software's digest, or an empty text, with `reason` saying why.
static char* software_digest(PerfBuffer* reason)
{
    // Each package query must succeed and print nothing on stderr. The ownership query must account for every file: an
    // owner at the version -Q lists, or pacman's "No package owns" and no other message. The owners' listing must then
    // contain every file the ownership query attributed to them. Otherwise the database didn't answer completely, which
    // is not the same as an unowned file: there is no identity.
    char* query[] = { "pacman", "-Q", NULL };
    const Answer packages = ask(query, NULL);
    char* digest = text_of("%s", "");
    if (packages.status != 0 || packages.errors[0] != 0 || packages.text[0] == 0)
    {
        add_text(reason, "no package database");
    }
    else
    {
        Lines files = { 0 };
        PerfBuffer listing = { 0 };
        const size_t inventory = sizeof(inventory_tools) / sizeof(inventory_tools[0]);
        for (size_t i = 0; i < inventory + sizeof(gcc_programs) / sizeof(gcc_programs[0]); i += 1)
        {
            const char* tool = i < inventory ? inventory_tools[i] : gcc_programs[i - inventory];
            if (i >= inventory)
            {
                char* where[] = { "gcc", text_of("-print-prog-name=%s", tool), NULL };
                const Answer program = ask(where, NULL);
                tool = program.status == 0 ? program.text : text_of("%s%s", program.text, tool);
            }
            char* path = command_path(tool);
            if (path[0] != 0)
            {
                char* real = real_path(path);
                add_text(&listing, text_of("tool %s %s\n", tool, real));
                lines_add(&files, real);
                add_libraries(&files, real);
            }
            else
            {
                add_text(&listing, text_of("tool %s absent\n", tool));
            }
        }
        for (size_t i = 0; i < sizeof(static_runtime) / sizeof(static_runtime[0]); i += 1)
        {
            char* where[] = { "gcc", text_of("-print-file-name=%s", static_runtime[i]), NULL };
            const Answer runtime = ask(where, NULL);
            if (is_file(runtime.text))
            {
                char* real = real_path(runtime.text);
                add_text(&listing, text_of("runtime %s %s\n", static_runtime[i], real));
                lines_add(&files, real);
            }
            else
            {
                add_text(&listing, text_of("runtime %s absent\n", static_runtime[i]));
            }
        }
        Lines ownership_query = { 0 };
        lines_add(&ownership_query, "pacman");
        lines_add(&ownership_query, "-Qo");
        lines_add(&ownership_query, "--color");
        lines_add(&ownership_query, "never");
        for (size_t i = 0; i < files.count; i += 1)
        {
            lines_add(&ownership_query, files.items[i]);
        }
        const Answer ownership = ask(ownership_query.items, NULL);
        const Lines answered = lines_of(ownership.text);
        const Lines messages = lines_of(ownership.errors);
        Lines all_claims = { 0 };
        Lines all_versions = { 0 };
        for (size_t i = 0; i < answered.count; i += 1)
        {
            char* claim = NULL;
            char* version = NULL;
            if (ownership_of(answered.items[i], &claim, &version))
            {
                lines_add(&all_claims, claim);
                lines_add(&all_versions, version);
            }
        }
        size_t unowned = 0;
        for (size_t i = 0; i < messages.count; i += 1)
        {
            unowned += strncmp(messages.items[i], unowned_prefix, sizeof(unowned_prefix) - 1) == 0;
        }
        if (unowned != messages.count || all_claims.count != answered.count || all_claims.count + unowned != files.count ||
            (ownership.status == 0) != (unowned == 0))
        {
            add_text(reason, "the ownership query did not account for every file; ");
        }
        const Lines claims = sorted(&all_claims);
        const Lines versions = sorted(&all_versions);
        const Lines package_lines = lines_of(packages.text);
        const Lines installed = sorted(&package_lines);
        if (!all_in(&versions, &installed))
        {
            add_text(reason, "an owner at another version than -Q lists; ");
        }
        Lines names = { 0 };
        for (size_t i = 0; i < package_lines.count; i += 1)
        {
            lines_add(&names, first_field(package_lines.items[i]));
        }
        const Lines known = sorted(&names);
        Lines all_owners = { 0 };
        for (size_t i = 0; i < sizeof(toolchain_packages) / sizeof(toolchain_packages[0]); i += 1)
        {
            char* package = text_of("%s", toolchain_packages[i]);
            const Lines one = { .items = &package, .count = 1 };
            if (all_in(&one, &known))
            {
                lines_add(&all_owners, package);
            }
        }
        for (size_t i = 0; i < claims.count; i += 1)
        {
            lines_add(&all_owners, first_field(claims.items[i]));
        }
        const Lines owners = sorted(&all_owners);
        Lines listing_query = { 0 };
        lines_add(&listing_query, "pacman");
        lines_add(&listing_query, "-Ql");
        lines_add(&listing_query, "--color");
        lines_add(&listing_query, "never");
        add_text(&listing, owners.count != 0 ? "packages" : "packages ");
        for (size_t i = 0; i < owners.count; i += 1)
        {
            add_text(&listing, text_of(" %s", owners.items[i]));
            lines_add(&listing_query, owners.items[i]);
        }
        add_text(&listing, " \n");
        Lines listed = { 0 };
        if (owners.count != 0)
        {
            const Answer owned = ask(listing_query.items, NULL);
            listed = lines_of(owned.text);
            if (owned.status != 0 || owned.errors[0] != 0)
            {
                add_text(reason, "the owners file listing failed; ");
            }
        }
        const Lines listed_sorted = sorted(&listed);
        if (!all_in(&claims, &listed_sorted))
        {
            add_text(reason, "the owners file listing omits files attributed to them; ");
        }
        for (size_t i = 0; i < listed.count; i += 1)
        {
            const char* space = strchr(listed.items[i], ' ');
            char* owned = text_of("%s", space != NULL ? space + 1 : "");
            char target[PATH_MAX + 1];
            const ssize_t length = readlink(owned, target, PATH_MAX);
            if (length >= 0)
            {
                add_text(&listing, text_of("link %s %.*s\n", owned, (int)length, target));
            }
            else if (is_file(owned))
            {
                lines_add(&files, owned);
            }
        }
        const Lines hashed = sorted(&files);
        PerfBuffer names_input = { 0 };
        for (size_t i = 0; i < hashed.count; i += 1)
        {
            add_text(&names_input, hashed.items[i]);
            perf_buffer_byte(&names_input, 0);
        }
        char* sums[] = { "xargs", "-0", "-r", "-n", "256", "-P", "8", "sha256sum", NULL };
        const Answer sha = ask(sums, &names_input);
        Lines hashes = lines_of(sha.text);
        if (sha.status != 0 || hashes.count != hashed.count)
        {
            add_text(reason, "a file that can't be hashed; ");
        }
        if (reason->size == 0)
        {
            qsort(hashes.items, hashes.count, sizeof(hashes.items[0]), hash_order);
            PerfBuffer whole = { 0 };
            add_text(&whole, packages.text);
            add_text(&whole, "\n");
            perf_buffer_append(&whole, perf_buffer_bytes(&listing));
            for (size_t i = 0; i < hashes.count; i += 1)
            {
                add_text(&whole, hashes.items[i]);
                add_text(&whole, "\n");
            }
            char hex[65];
            PerfSha256 hash = perf_sha256_start();
            if (!perf_sha256_add(&hash, perf_buffer_bytes(&whole)))
            {
                die("can't hash the software");
            }
            perf_sha256_finish(&hash, hex);
            digest = text_of("%.16s", hex);
        }
    }
    return digest;
}

// The value of cpuinfo's first `microcode` line, or an empty text.
static char* microcode_of(const char* path)
{
    char* value = NULL;
    FILE* file = fopen(path, "r");
    char line[4096];
    while (file != NULL && value == NULL && fgets(line, sizeof(line), file) != NULL)
    {
        const char* rest = strncmp(line, "microcode", 9) == 0 ? line + 9 + strspn(line + 9, " \t") : "";
        if (rest[0] == ':')
        {
            rest += 1 + strspn(rest + 1, " \t");
            value = text_of("%.*s", (int)strcspn(rest, "\n"), rest);
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return value != NULL ? value : text_of("%s", "");
}

static const char* shown(const char* text)
{
    return text[0] != 0 ? text : "?";
}

int main(int argc, char** argv)
{
    int result = 0;
    if (argc != 1 && !(argc == 3 && strcmp(argv[1], "--cpuinfo") == 0))
    {
        fputs("usage: host-identity [--cpuinfo FILE]\n", stderr);
        result = 2;
    }
    else
    {
        char* uname[] = { "uname", "-r", NULL };
        char* gcc[] = { "gcc", "-dumpfullversion", NULL };
        char* getconf[] = { "getconf", "GNU_LIBC_VERSION", NULL };
        const Answer kernel = ask(uname, NULL);
        const char* microcode = microcode_of(argc == 3 ? argv[2] : "/proc/cpuinfo");
        const Answer compiler = ask(gcc, NULL);
        const Answer glibc = ask(getconf, NULL);
        setenv("LC_ALL", "C", 1);
        PerfBuffer reason = { 0 };
        const char* software = software_digest(&reason);
        if (kernel.text[0] != 0 && microcode[0] != 0 && compiler.text[0] != 0 && glibc.text[0] != 0 && software[0] != 0)
        {
            char* host = text_of("9700X/%s/%s/gcc-%s/%s/sw-%s", kernel.text, microcode, compiler.text, glibc.text, software);
            for (char* at = host; *at != 0; at += 1)
            {
                const bool kept = (*at >= 'A' && *at <= 'Z') || (*at >= 'a' && *at <= 'z') || (*at >= '0' && *at <= '9') || strchr("._/+-", *at) != NULL;
                *at = kept ? *at : '_';
            }
            printf("Host identity: %.120s\n", host);
            const char* output = getenv("GITHUB_OUTPUT");
            FILE* file = output != NULL ? fopen(output, "ab") : NULL;
            const bool written = file != NULL && fprintf(file, "host=%.120s\n", host) > 0;
            if (file == NULL || fclose(file) != 0 || !written)
            {
                die("can't write $GITHUB_OUTPUT");
            }
        }
        else
        {
            char* why = text_of("%.*s", (int)reason.size, reason.data != NULL ? (const char*)reason.data : "");
            const size_t length = strlen(why);
            if (length >= 2 && strcmp(why + length - 2, "; ") == 0)
            {
                why[length - 2] = 0;
            }
            printf("::warning title=Host identity::kernel %s, microcode %s, GCC %s, glibc %s, software %s: incomplete, so none is recorded and no reuse can match it%s%s%s\n",
                   shown(kernel.text), shown(microcode), shown(compiler.text), shown(glibc.text), shown(software), why[0] != 0 ? " (software: " : "", why,
                   why[0] != 0 ? ")" : "");
        }
    }
    return result;
}
