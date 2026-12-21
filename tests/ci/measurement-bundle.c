// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// No network or target execution: exercise the closed bundle contract and its public
// pack/install handoff with tiny executable stand-ins and deliberately bad artifacts.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char root[4096];
static char work[4096];
static unsigned checks;

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void cleanup_fixture(void)
{
    if (work[0] != 0)
    {
        (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static void fail_fixture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("measurement-bundle fixture: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fail_fixture("formatted path or command too long");
    }
}

static int command_status(const char* command)
{
    int raw = system(command);
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static char* capture_command(const char* command)
{
    FILE* pipe = popen(command, "r");
    char* result = NULL;
    if (pipe != NULL)
    {
        size_t capacity = 4096;
        size_t length = 0;
        char* data = malloc(capacity);
        bool ok = data != NULL;
        char chunk[4096];
        while (ok)
        {
            size_t got = fread(chunk, 1, sizeof(chunk), pipe);
            if (got == 0)
            {
                break;
            }
            if (length + got + 1 > capacity)
            {
                while (capacity < length + got + 1)
                {
                    capacity *= 2;
                }
                char* grown = realloc(data, capacity);
                ok = grown != NULL;
                data = grown != NULL ? grown : data;
            }
            if (ok)
            {
                memcpy(data + length, chunk, got);
                length += got;
            }
        }
        (void)pclose(pipe);
        if (ok)
        {
            while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
            {
                length -= 1;
            }
            data[length] = 0;
            result = data;
        }
        else
        {
            free(data);
        }
    }
    return result != NULL ? result : strdup("");
}

static void export_env(const char* name, const char* value)
{
    if (setenv(name, value, 1) != 0)
    {
        fail_fixture("cannot set %s", name);
    }
}

static void write_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    if (file == NULL || fputs(text, file) < 0 || fclose(file) != 0)
    {
        fail_fixture("cannot write %s", path);
    }
}

static char* read_text(const char* path)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    if (file != NULL)
    {
        fseek(file, 0, SEEK_END);
        long size = ftell(file);
        rewind(file);
        if (size >= 0)
        {
            data = malloc((size_t)size + 1);
            if (data != NULL)
            {
                size_t got = fread(data, 1, (size_t)size, file);
                data[got] = 0;
            }
        }
        fclose(file);
    }
    return data;
}

static void show_file(const char* path)
{
    char* data = read_text(path);
    if (data != NULL)
    {
        fputs(data, stderr);
        free(data);
    }
}

static void pass(void)
{
    checks += 1;
}

static void must_cmd(const char* command, const char* message)
{
    int status = command_status(command);
    if (status != 0)
    {
        fprintf(stderr, "command: %s\n", command);
        fail_fixture("%s (status %d)", message, status);
    }
}

static void accept_command(const char* name, const char* command)
{
    char full[32768];
    format_text(full, sizeof(full), "(%s) > \"$work/log\" 2>&1", command);
    if (command_status(full) != 0)
    {
        show_file("/dev/null");
        char log_path[4096];
        format_text(log_path, sizeof(log_path), "%s/log", getenv("work"));
        show_file(log_path);
        fail_fixture("%s was refused", name);
    }
    pass();
}

static void reject_command(const char* name, const char* command)
{
    char full[32768];
    format_text(full, sizeof(full), "(%s) > \"$work/log\" 2>&1", command);
    if (command_status(full) == 0)
    {
        char log_path[4096];
        format_text(log_path, sizeof(log_path), "%s/log", getenv("work"));
        show_file(log_path);
        fail_fixture("%s was accepted", name);
    }
    char log_path[4096];
    format_text(log_path, sizeof(log_path), "%s/log", getenv("work"));
    char* log = read_text(log_path);
    bool has_prefix = log != NULL && (strstr(log, "measurement-bundle:") != NULL || strstr(log, "zen5-bundle:") != NULL);
    if (!has_prefix)
    {
        show_file(log_path);
        free(log);
        fail_fixture("%s failed without its diagnostic", name);
    }
    free(log);
    pass();
}

static void write_expected(void)
{
    char* comparison = capture_command("printf '%s' \"$comparison\"");
    const char* less = strcmp(comparison, "none") == 0 ? "none" : comparison;
    export_env("less", less);
    char command[16384];
    format_text(command, sizeof(command),
        "{ "
        "printf 'format\\tbuster-zen5-bundle-v3\\nrepository\\t1421805693\\nrun\\t42\\nattempt\\t1\\n'; "
        "printf 'head\\t%%s\\nhead_tree\\t%%s\\nbase\\t%%s\\nbase_tree\\t%%s\\n' \"$head\" \"$head\" \"$comparison\" \"$less\"; "
        "printf 'target\\tznver5\\nconfig\\tRelease\\n'; "
        "printf 'toolchain\\t%%s\\nsysroot\\t%%s\\nharness\\t%%s\\nrecipe\\t%%s\\n' \"$toolchain_digest\" \"$sysroot_digest\" \"$harness\" \"$digest\"; "
        "} > \"$work/expected.tsv\"");
    char setup[16384];
    format_text(setup, sizeof(setup),
        "toolchain_digest=$(\"$reader\" tree-digest \"$bundle/toolchain\") && "
        "sysroot_digest=$(\"$reader\" tree-digest \"$bundle/sysroot\") && %s",
        command);
    must_cmd(setup, "write expected identity");
    free(comparison);
}

static void fixture(const char* comparison)
{
    export_env("comparison", comparison);
    const char* command =
        "rm -rf -- \"$work/stage\" && mkdir -p \"$bundle\" && "
        "for path in head/src/buster/compiler/host_isa.h records/head-configuration records/head-flags records/head-target records/head-link-inputs "
        "toolchain/hosted-tools.lock \"$cmake_resource\" sysroot/usr/include/stdio.h; do "
        "mkdir -p -- \"$bundle/$(dirname -- \"$path\")\" && printf 'resource %s\\n' \"$path\" > \"$bundle/$path\"; done && "
        "mkdir -p \"$bundle/harness\" \"$bundle/head/build\" && printf '%s\\n' \"$harness\" > \"$bundle/harness/REVISION\" && "
        "if [ \"$comparison\" != none ]; then for path in base/src/buster/compiler/host_isa.h records/base-configuration records/base-flags records/base-target records/base-link-inputs; do "
        "mkdir -p -- \"$bundle/$(dirname -- \"$path\")\" && printf 'resource %s\\n' \"$path\" > \"$bundle/$path\"; done; mkdir -p \"$bundle/base/build\"; fi && "
        "printf '#!/bin/sh\\necho executed >> \"${FIXTURE_EXECUTION:?}\"\\nexit 97\\n' > \"$bundle/head/build/compiler\" && "
        "chmod 0755 \"$bundle/head/build/compiler\" && "
        "for name in buster-ld buster-wf buster-wf-cc wf_gates wf_bench; do cp -p \"$bundle/head/build/compiler\" \"$bundle/head/build/$name\"; done && "
        "if [ \"$comparison\" != none ]; then for name in compiler buster-ld buster-wf buster-wf-cc wf_gates wf_bench; do cp -p \"$bundle/head/build/$name\" \"$bundle/base/build/$name\"; done; fi && "
        "find \"$bundle\" -type d -exec chmod 0755 {} + && "
        "find \"$bundle\" -type f ! -perm /111 -exec chmod 0644 {} +";
    must_cmd(command, "create fixture bundle");
    write_expected();
}

static void fresh(void)
{
    must_cmd("rm -rf -- \"$work/stage\" && mkdir -p \"$work/stage\" && cp -a -- \"$work/plain\" \"$bundle\"", "fresh bundle");
}

static void setup_environment(void)
{
    if (setenv("LC_ALL", "C", 1) != 0)
    {
        fail_fixture("cannot set locale");
    }
    char path[4096];
    format_text(path, sizeof(path), "%s/reader", work);
    export_env("reader", path);
    format_text(path, sizeof(path), "%s/zen5-bundle", work);
    export_env("bundle_tool", path);
    export_env("ZEN5_BUNDLE_ROOT", root);
    format_text(path, sizeof(path), "%s/stage/bundle", work);
    export_env("bundle", path);
    format_text(path, sizeof(path), "%s/expected.tsv", work);
    export_env("expected", path);
    format_text(path, sizeof(path), "%s/plain.tsv", work);
    export_env("plain_identity", path);
    char head[64];
    char base[64];
    char harness[64];
    char digest[80];
    format_text(head, sizeof(head), "%040d", 1);
    format_text(base, sizeof(base), "%040d", 2);
    format_text(harness, sizeof(harness), "%040d", 3);
    format_text(digest, sizeof(digest), "%064d", 4);
    export_env("head", head);
    export_env("base", base);
    export_env("harness", harness);
    export_env("digest", digest);
    export_env("cmake_resource", "toolchain/build-tools/cmake-4.4.3-ninja-1.13.2/share/cmake-4.4/Help/generator/Visual Studio 12 2013.rst");
}

static void run_closure_tests(void)
{
    must_cmd(
        "mkdir \"$work/closure\" && printf resource > \"$work/closure/files.tsv\" && "
        "dd if=/dev/zero of=\"$work/closure/large\" bs=65536 count=3 status=none && printf tail >> \"$work/closure/large\" && "
        "chmod 0644 \"$work/closure/files.tsv\" \"$work/closure/large\" && "
        "\"$reader\" tree-digest \"$work/closure\" > \"$work/closure.digest\" && "
        "{ printf 'buster-zen5-files-v1\\n'; for p in files.tsv large; do "
        "printf '0644\\t%s\\t%s\\t%s\\n' \"$(stat -c %s \"$work/closure/$p\")\" \"$(sha256sum < \"$work/closure/$p\" | cut -c 1-64)\" \"$p\"; done; } > \"$work/closure.expected\"",
        "closure fixture");
    must_cmd("test \"$(sha256sum < \"$work/closure.expected\" | cut -c 1-64)\" = \"$(cat \"$work/closure.digest\")\"", "streaming closure hash");
    pass();
    must_cmd("cp -a \"$work/closure\" \"$work/closure-copy\" && test \"$(\"$reader\" tree-digest \"$work/closure-copy\")\" = \"$(cat \"$work/closure.digest\")\"", "closure root independence");
    must_cmd("printf changed >> \"$work/closure-copy/files.tsv\" && test \"$(\"$reader\" tree-digest \"$work/closure-copy\")\" != \"$(cat \"$work/closure.digest\")\"", "closure includes files.tsv");
    must_cmd("rm -rf \"$work/closure-copy\" && cp -a \"$work/closure\" \"$work/closure-copy\" && chmod 0755 \"$work/closure-copy/large\" && test \"$(\"$reader\" tree-digest \"$work/closure-copy\")\" != \"$(cat \"$work/closure.digest\")\"", "closure includes modes");
    must_cmd("printf changed >> \"$work/closure-copy/large\" && test \"$(\"$reader\" tree-digest \"$work/closure-copy\")\" != \"$(cat \"$work/closure.digest\")\"", "closure includes content");
    must_cmd("ln -s /etc/passwd \"$work/closure-copy/link\"", "symlink closure fixture");
    reject_command("symlink in arbitrary closure", "\"$reader\" tree-digest \"$work/closure-copy\"");
    pass();
}

static void run_identity_tests(void)
{
    const char* keys[] = { "run", "attempt", "head", "head_tree", "harness", "toolchain", "sysroot", "recipe" };
    const char* values[] = { "43", "2", NULL, NULL, NULL, NULL, NULL, NULL };
    char base_value[64];
    char fives[80];
    format_text(base_value, sizeof(base_value), "%s", getenv("base"));
    format_text(fives, sizeof(fives), "%064d", 5);
    values[2] = base_value;
    values[3] = base_value;
    values[4] = base_value;
    values[5] = fives;
    values[6] = fives;
    values[7] = fives;
    for (size_t i = 0; i < 8; i += 1)
    {
        export_env("KEY", keys[i]);
        export_env("VALUE", values[i]);
        must_cmd("awk -F '\\t' -v OFS='\\t' -v key=\"$KEY\" -v value=\"$VALUE\" '{ if ($1 == key) $2 = value; print }' \"$work/plain.tsv\" > \"$work/expected.tsv\"", "mutate identity");
        char name[64];
        format_text(name, sizeof(name), "changed expected %s", keys[i]);
        reject_command(name, "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    }
    const char* invalid_keys[] = { "format", "format", "repository", "target", "config", "run", "attempt", "base", "head" };
    const char* invalid_values[] = { "other", "buster-zen5-bundle-v2", "1", "native", "Debug", "0", "01", "invalid", "INVALID" };
    for (size_t i = 0; i < 9; i += 1)
    {
        export_env("KEY", invalid_keys[i]);
        export_env("VALUE", invalid_values[i]);
        must_cmd("awk -F '\\t' -v OFS='\\t' -v key=\"$KEY\" -v value=\"$VALUE\" '{ if ($1 == key) $2 = value; print }' \"$work/plain.tsv\" > \"$work/expected.tsv\"", "mutate invalid identity");
        char name[96];
        format_text(name, sizeof(name), "invalid identity %s=%s", invalid_keys[i], invalid_values[i]);
        reject_command(name, "\"$reader\" verify-identity \"$work/expected.tsv\"");
    }
    must_cmd("cp \"$work/plain.tsv\" \"$work/expected.tsv\" && printf 'head\\t%s\\n' \"$head\" >> \"$work/expected.tsv\"", "duplicate identity fixture");
    reject_command("duplicate identity key", "\"$reader\" verify-identity \"$work/expected.tsv\"");
    must_cmd("sed '/^recipe\\t/d' \"$work/plain.tsv\" > \"$work/expected.tsv\"", "missing identity fixture");
    reject_command("missing identity key", "\"$reader\" verify-identity \"$work/expected.tsv\"");
    must_cmd("sed 's/$/\\r/' \"$work/plain.tsv\" > \"$work/expected.tsv\"", "CRLF identity fixture");
    reject_command("CRLF identity", "\"$reader\" verify-identity \"$work/expected.tsv\"");
    must_cmd("cp \"$work/plain.tsv\" \"$work/expected.tsv\" && printf '\\0' >> \"$work/expected.tsv\"", "NUL identity fixture");
    reject_command("embedded NUL identity", "\"$reader\" verify-identity \"$work/expected.tsv\"");
    must_cmd("cp \"$work/plain.tsv\" \"$work/expected.tsv\"", "restore identity");
}

static void run_seal_tests(void)
{
    fixture("none");
    accept_command("standalone identity", "\"$reader\" verify-identity \"$work/expected.tsv\"");
    accept_command("complete tree seal", "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
    accept_command("complete tree verification", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    reject_command("overwriting an immutable seal", "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
    must_cmd("test \"$(awk -F '\\t' '$4 == \"head/build/compiler\" { print $3 }' \"$bundle/files.tsv\")\" = \"$(sha256sum < \"$bundle/head/build/compiler\" | cut -c 1-64)\"", "manifest sha");
    pass();
    must_cmd("cp -a \"$bundle\" \"$work/plain\" && cp \"$work/expected.tsv\" \"$work/plain.tsv\"", "plain tree");
    fresh();
    must_cmd("printf changed >> \"$bundle/head/build/compiler\"", "change executable");
    reject_command("changed executable bytes", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("printf extra > \"$bundle/extra\"", "extra file");
    reject_command("unlisted file", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("rm \"$bundle/head/src/buster/compiler/host_isa.h\"", "missing source");
    reject_command("missing source resource", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("chmod 0644 \"$bundle/head/build/compiler\"", "non-executable");
    reject_command("nonexecutable compiler", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("chmod 0600 \"$bundle/records/head-flags\"", "mode change");
    reject_command("changed resource permissions", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("ln -s /etc/passwd \"$bundle/link\"", "link fixture");
    reject_command("symlink in tree", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("rm \"$bundle/head/src/buster/compiler/host_isa.h\" && ln -s /etc/passwd \"$bundle/head/src/buster/compiler/host_isa.h\"", "resource link");
    reject_command("symlink in required resource", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("mkfifo \"$bundle/pipe\"", "fifo fixture");
    reject_command("special tree entry", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("rm \"$bundle/files.tsv\" \"$bundle/identity.tsv\" && printf extra > \"$bundle/tab\tname\"", "control name fixture");
    reject_command("control byte in tree name", "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("cp \"$bundle/files.tsv\" \"$work/files.tsv\" && rm \"$bundle/files.tsv\" && ln -s \"$work/files.tsv\" \"$bundle/files.tsv\"", "symlink manifest");
    reject_command("symlink manifest", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("printf 'broken\\n' > \"$bundle/files.tsv\"", "malformed manifest");
    reject_command("malformed manifest", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    fresh();
    must_cmd("mkdir -p \"$bundle/base/build\" && cp -p \"$bundle/head/build/compiler\" \"$bundle/base/build/compiler\" && rm \"$bundle/files.tsv\" \"$bundle/identity.tsv\"", "unrequested base");
    reject_command("unrequested base even when resealed", "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
    must_cmd("test ! -e \"$bundle/files.tsv\" && test ! -e \"$bundle/identity.tsv\"", "failed seal left publication");
    pass();
    const char* resources[] = {
        "head/build/compiler", "head/build/buster-ld", "head/build/buster-wf", "head/build/buster-wf-cc",
        "head/build/wf_gates", "head/build/wf_bench", "head/src/buster/compiler/host_isa.h", "records/head-configuration",
        "records/head-flags", "records/head-target", "records/head-link-inputs", "toolchain/hosted-tools.lock",
        "sysroot/usr/include/stdio.h", "harness/REVISION"
    };
    for (size_t i = 0; i < sizeof(resources) / sizeof(resources[0]); i += 1)
    {
        fixture("none");
        char command[4096];
        format_text(command, sizeof(command), "rm -- \"$bundle/%s\"", resources[i]);
        must_cmd(command, "remove required resource");
        format_text(command, sizeof(command), "resealed missing %s", resources[i]);
        reject_command(command, "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
        must_cmd("test ! -e \"$bundle/identity.tsv\" && test ! -e \"$bundle/files.tsv\"", "failed seal left identity or manifest");
    }
    fixture("none");
    must_cmd("printf '%s\\n' \"$base\" > \"$bundle/harness/REVISION\"", "harness revision");
    reject_command("harness revision differs from identity", "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
    fixture("none");
    must_cmd("printf changed >> \"$bundle/toolchain/hosted-tools.lock\"", "changed toolchain");
    reject_command("changed toolchain closure on reseal", "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
    fixture("none");
    must_cmd("printf changed >> \"$bundle/sysroot/usr/include/stdio.h\"", "changed sysroot");
    reject_command("changed sysroot closure on reseal", "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
    fixture(getenv("base"));
    accept_command("base seal", "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
    accept_command("verify base", "\"$reader\" verify \"$bundle\" \"$work/expected.tsv\"");
    must_cmd("rm \"$bundle/base/build/compiler\" \"$bundle/files.tsv\" \"$bundle/identity.tsv\"", "missing base compiler");
    reject_command("missing base compiler on reseal", "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
    fixture(getenv("base"));
    must_cmd("rm \"$bundle/records/base-flags\"", "missing base record");
    reject_command("missing base record on reseal", "\"$reader\" seal \"$bundle\" \"$work/expected.tsv\"");
}

static void run_archive_tests(void)
{
    fresh();
    must_cmd("tar --format=ustar --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 --blocking-factor=1 -C \"$work/stage\" -cf \"$work/plain.tar\" bundle", "plain tar");
    accept_command("regular-file ustar archive", "\"$reader\" archive \"$work/plain.tar\"");
    accept_command("regular-file ustar archive through a pipe", "cat -- \"$work/plain.tar\" | \"$reader\" archive - \"$(stat -c %s -- \"$work/plain.tar\")\"");
    reject_command("short stream", "cat -- \"$work/plain.tar\" | \"$reader\" archive - \"$(( $(stat -c %s -- \"$work/plain.tar\") + 512 ))\"");
    must_cmd("cp -- \"$work/plain.tar\" \"$work/long.tar\" && printf extra >> \"$work/long.tar\"", "long tar");
    reject_command("data beyond declared archive size", "cat -- \"$work/long.tar\" | \"$reader\" archive - \"$(stat -c %s -- \"$work/plain.tar\")\"");
    must_cmd("mkfifo \"$work/archive-fifo\"", "fifo archive");
    reject_command("FIFO instead of an archive", "timeout 5s \"$reader\" archive \"$work/archive-fifo\"");
    must_cmd("ln -s \"$work/plain.tar\" \"$work/archive-link\"", "symlink archive");
    reject_command("symlink instead of an archive", "\"$reader\" archive \"$work/archive-link\"");
    must_cmd("tar --format=gnu -C \"$work/stage\" -cf \"$work/gnu.tar\" bundle", "gnu tar");
    reject_command("GNU archive extensions", "\"$reader\" archive \"$work/gnu.tar\"");
    must_cmd("tar --format=ustar -C \"$work/stage\" -cf \"$work/duplicate.tar\" bundle bundle/head/build/compiler", "duplicate tar");
    reject_command("duplicate archive member", "\"$reader\" archive \"$work/duplicate.tar\"");
    must_cmd("printf outside > \"$work/stage/outside\" && tar --format=ustar -C \"$work/stage\" -cf \"$work/outside.tar\" bundle outside", "outside tar");
    reject_command("outside archive root", "\"$reader\" archive \"$work/outside.tar\"");
    must_cmd("tar --format=ustar --transform='s|^bundle/head|bundle/../head|' -C \"$work/stage\" -cf \"$work/traversal.tar\" bundle", "traversal tar");
    reject_command("archive parent traversal", "\"$reader\" archive \"$work/traversal.tar\"");
    reject_command("archive parent traversal through a pipe", "cat -- \"$work/traversal.tar\" | \"$reader\" archive - \"$(stat -c %s -- \"$work/traversal.tar\")\"");
    must_cmd("tar --format=ustar --transform='s|^bundle|/bundle|' -C \"$work/stage\" -cf \"$work/absolute.tar\" bundle", "absolute tar");
    reject_command("absolute archive path", "\"$reader\" archive \"$work/absolute.tar\"");
    must_cmd("ln -s head/build/compiler \"$bundle/link\" && tar --format=ustar -C \"$work/stage\" -cf \"$work/symlink.tar\" bundle", "symlink tar");
    reject_command("archive symlink", "\"$reader\" archive \"$work/symlink.tar\"");
    must_cmd("rm \"$bundle/link\" && ln \"$bundle/head/build/compiler\" \"$bundle/hardlink\" && tar --format=ustar -C \"$work/stage\" -cf \"$work/hardlink.tar\" bundle", "hardlink tar");
    reject_command("archive hardlink", "\"$reader\" archive \"$work/hardlink.tar\"");
    must_cmd("rm \"$bundle/hardlink\" && mkfifo \"$bundle/pipe\" && tar --format=ustar -C \"$work/stage\" -cf \"$work/fifo.tar\" bundle", "fifo tar");
    reject_command("archive FIFO", "\"$reader\" archive \"$work/fifo.tar\"");
    must_cmd("rm \"$bundle/pipe\" && chmod 4755 \"$bundle/head/build/compiler\" && tar --format=ustar -C \"$work/stage\" -cf \"$work/special-mode.tar\" bundle", "special mode tar");
    reject_command("archive special permission bits", "\"$reader\" archive \"$work/special-mode.tar\"");
    must_cmd("chmod 0755 \"$bundle/head/build/compiler\" && cp \"$work/plain.tar\" \"$work/checksum.tar\" && printf X | dd of=\"$work/checksum.tar\" bs=1 seek=148 conv=notrunc status=none", "checksum tar");
    reject_command("archive checksum mismatch", "\"$reader\" archive \"$work/checksum.tar\"");
    must_cmd("cp \"$work/plain.tar\" \"$work/trailing.tar\" && printf X | dd of=\"$work/trailing.tar\" bs=1 seek=\"$(($(stat -c %s \"$work/trailing.tar\") - 1))\" conv=notrunc status=none", "trailing tar");
    reject_command("nonzero trailing archive data", "\"$reader\" archive \"$work/trailing.tar\"");
    must_cmd("head -c \"$(($(stat -c %s \"$work/plain.tar\") - 512))\" \"$work/plain.tar\" > \"$work/short.tar\"", "short tar");
    reject_command("missing second archive end block", "\"$reader\" archive \"$work/short.tar\"");
    must_cmd("head -c 1025 \"$work/plain.tar\" > \"$work/unaligned.tar\"", "unaligned tar");
    reject_command("truncated archive block", "\"$reader\" archive \"$work/unaligned.tar\"");
    must_cmd("mkdir -p \"$work/tiny/bundle\" && printf a > \"$work/tiny/bundle/file\" && tar --format=ustar --blocking-factor=1 -C \"$work/tiny\" -cf \"$work/padding.tar\" bundle && printf X | dd of=\"$work/padding.tar\" bs=1 seek=1025 conv=notrunc status=none", "padding tar");
    reject_command("nonzero file padding", "\"$reader\" archive \"$work/padding.tar\"");
    reject_command("nonzero file padding through a pipe", "cat -- \"$work/padding.tar\" | \"$reader\" archive - \"$(stat -c %s -- \"$work/padding.tar\")\"");
}

static void run_public_contract_tests(void)
{
    must_cmd("command -v zstd > /dev/null", "zstd required");
    char runner[4096];
    char output[4096];
    char execution[4096];
    format_text(runner, sizeof(runner), "%s/temp", work);
    format_text(output, sizeof(output), "%s/output", work);
    format_text(execution, sizeof(execution), "%s/executed", work);
    export_env("RUNNER_TEMP", runner);
    export_env("GITHUB_OUTPUT", output);
    export_env("FIXTURE_EXECUTION", execution);
    export_env("GITHUB_REPOSITORY_ID", "1421805693");
    export_env("GITHUB_RUN_ID", "42");
    export_env("GITHUB_SHA", getenv("head"));
    export_env("BUSTER_BUNDLE_ATTEMPT", "1");
    export_env("BUSTER_BUNDLE_BASE", "none");
    must_cmd("mkdir -p \"$RUNNER_TEMP\"", "runner temp");
    fixture("none");
    must_cmd("ln \"$bundle/head/build/compiler\" \"$bundle/head/build/compiler-copy\" && : > \"$GITHUB_OUTPUT\"", "pack fixture");
    accept_command("public pack", "\"$bundle_tool\" pack \"$bundle\" \"$work/expected.tsv\" \"$work/product\"");
    char* archive_digest = capture_command("sed -n 's/^digest=//p' \"$GITHUB_OUTPUT\"");
    char* identity_digest = capture_command("sed -n 's/^identity_digest=//p' \"$GITHUB_OUTPUT\"");
    export_env("archive_digest", archive_digest);
    export_env("identity_digest", identity_digest);
    must_cmd("test \"$archive_digest\" = \"$(sha256sum < \"$work/product/bundle.tar.zst\" | cut -c 1-64)\" && test \"$identity_digest\" = \"$(sha256sum < \"$work/product/identity.tsv\" | cut -c 1-64)\" && grep -qx 'producer_attempt=1' \"$GITHUB_OUTPUT\" && test ! -e \"$FIXTURE_EXECUTION\"", "pack publication");
    pass();
    accept_command("public install", "\"$bundle_tool\" install \"$work/product\" \"$archive_digest\" \"$identity_digest\" \"$work/installed\"");
    must_cmd("test ! -e \"$FIXTURE_EXECUTION\" && test -s \"$work/installed.verification.tsv\"", "install execution");
    accept_command("installed tree verifies", "\"$reader\" verify \"$work/installed\" \"$work/expected.tsv\"");
    accept_command("spaced CMake resource survives installation", "cmp -- \"$bundle/$cmake_resource\" \"$work/installed/$cmake_resource\"");
    reject_command("existing install destination", "\"$bundle_tool\" install \"$work/product\" \"$archive_digest\" \"$identity_digest\" \"$work/installed\"");
    reject_command("wrong outer digest", "\"$bundle_tool\" install \"$work/product\" \"$digest\" \"$identity_digest\" \"$work/refused\"");
    reject_command("wrong identity digest", "\"$bundle_tool\" install \"$work/product\" \"$archive_digest\" \"$digest\" \"$work/refused\"");
    reject_command("another run", "env GITHUB_RUN_ID=43 \"$bundle_tool\" install \"$work/product\" \"$archive_digest\" \"$identity_digest\" \"$work/refused\"");
    reject_command("another attempt", "env BUSTER_BUNDLE_ATTEMPT=2 \"$bundle_tool\" install \"$work/product\" \"$archive_digest\" \"$identity_digest\" \"$work/refused\"");
    reject_command("another head", "env GITHUB_SHA=\"$base\" \"$bundle_tool\" install \"$work/product\" \"$archive_digest\" \"$identity_digest\" \"$work/refused\"");
    reject_command("another base", "env BUSTER_BUNDLE_BASE=\"$base\" \"$bundle_tool\" install \"$work/product\" \"$archive_digest\" \"$identity_digest\" \"$work/refused\"");
    must_cmd("mkdir -p \"$work/no-space-bin\"", "no-space bin");
    char df_path[4096];
    format_text(df_path, sizeof(df_path), "%s/no-space-bin/df", work);
    write_text(df_path, "#!/bin/sh\nprintf 'Avail\\n0\\n'\n");
    must_cmd("chmod +x \"$work/no-space-bin/df\"", "no-space chmod");
    reject_command("install needs available space before expanding the archive",
        "env PATH=\"$work/no-space-bin:$PATH\" \"$bundle_tool\" install \"$work/product\" \"$archive_digest\" \"$identity_digest\" \"$work/refused\"");
    must_cmd("grep -q 'staging needs .* bytes including runner headroom' \"$work/log\"", "installer space diagnostic");
    accept_command("requested source can differ from workflow source",
        "env GITHUB_SHA=\"$base\" BUSTER_BUNDLE_HEAD=\"$head\" \"$bundle_tool\" install \"$work/product\" \"$archive_digest\" \"$identity_digest\" \"$work/requested\"");
    must_cmd("test ! -e \"$work/refused\"", "failed consumer installed tree");
    pass();
    must_cmd("mkdir -p \"$work/runtime/provenance\" && printf 'verified compiler\\n' > \"$work/runtime/compiler\" && printf 'passed\\n' > \"$work/runtime/provenance/ownership\" && sha256sum \"$work/runtime/compiler\" \"$work/runtime/provenance/ownership\" > \"$work/runtime/runtime.sha256\" && sha256sum < \"$work/runtime/runtime.sha256\" | cut -c 1-64 > \"$work/runtime.digest\"", "runtime manifest");
    char* runtime_digest = capture_command("cat \"$work/runtime.digest\"");
    export_env("runtime_digest", runtime_digest);
    free(runtime_digest);
    accept_command("sealed installed runtime", "\"$bundle_tool\" verify-runtime \"$work/runtime\" \"$runtime_digest\"");
    must_cmd("printf 'changed compiler\\n' > \"$work/runtime/compiler\"", "change runtime compiler");
    reject_command("changed installed executable", "\"$bundle_tool\" verify-runtime \"$work/runtime\" \"$runtime_digest\"");
    must_cmd("sha256sum \"$work/runtime/compiler\" > \"$work/runtime/runtime.sha256\"", "replace runtime manifest");
    reject_command("replacement runtime manifest", "\"$bundle_tool\" verify-runtime \"$work/runtime\" \"$runtime_digest\"");
    must_cmd("mkdir -p \"$work/old-runtime/provenance\" && printf 'verified compiler\\n' > \"$work/old-runtime/compiler\" && printf 'passed\\n' > \"$work/old-runtime/provenance/head-ownership\" && sha256sum \"$work/old-runtime/compiler\" \"$work/old-runtime/provenance/head-ownership\" > \"$work/old-runtime/runtime.sha256\" && sha256sum < \"$work/old-runtime/runtime.sha256\" | cut -c 1-64 > \"$work/old-runtime.digest\"", "old runtime manifest");
    char* old_runtime_digest = capture_command("cat \"$work/old-runtime.digest\"");
    export_env("old_runtime_digest", old_runtime_digest);
    free(old_runtime_digest);
    reject_command("runtime without ownership provenance", "\"$bundle_tool\" verify-runtime \"$work/old-runtime\" \"$old_runtime_digest\"");
    must_cmd("grep -q 'no passed unity fixture ownership provenance' \"$work/log\"", "runtime ownership diagnostic");
    pass();
    free(archive_digest);
    free(identity_digest);
}

static void run_shallow_and_alternate_tests(void)
{
    char saved_work[4096];
    char saved_bundle[4096];
    char saved_head[64];
    char saved_base[64];
    char saved_output[4096];
    char saved_sha[64];
    char saved_bundle_base[64];
    format_text(saved_work, sizeof(saved_work), "%s", getenv("work"));
    format_text(saved_bundle, sizeof(saved_bundle), "%s", getenv("bundle"));
    format_text(saved_head, sizeof(saved_head), "%s", getenv("head"));
    format_text(saved_base, sizeof(saved_base), "%s", getenv("base"));
    format_text(saved_output, sizeof(saved_output), "%s", getenv("GITHUB_OUTPUT"));
    format_text(saved_sha, sizeof(saved_sha), "%s", getenv("GITHUB_SHA"));
    format_text(saved_bundle_base, sizeof(saved_bundle_base), "%s", getenv("BUSTER_BUNDLE_BASE"));
    char shallow_work[4096];
    char shallow_bundle[4096];
    format_text(shallow_work, sizeof(shallow_work), "%s/shallow-regression", saved_work);
    format_text(shallow_bundle, sizeof(shallow_bundle), "%s/stage/bundle", shallow_work);
    export_env("work", shallow_work);
    export_env("bundle", shallow_bundle);
    must_cmd("mkdir \"$work\"", "shallow work");
    fixture(saved_base);
    must_cmd("git init --quiet \"$work/upstream\" && cp -a -- \"$bundle/base/src\" \"$work/upstream/\" && git -C \"$work/upstream\" add src && git -C \"$work/upstream\" -c user.name=Fixture -c user.email=fixture@example.invalid commit --quiet -m base", "shallow upstream base");
    char* new_base = capture_command("git -C \"$work/upstream\" rev-parse HEAD");
    must_cmd("printf 'head resource\\n' >> \"$work/upstream/src/buster/compiler/host_isa.h\" && git -C \"$work/upstream\" -c user.name=Fixture -c user.email=fixture@example.invalid commit --quiet -am head", "shallow upstream head");
    char* new_head = capture_command("git -C \"$work/upstream\" rev-parse HEAD");
    export_env("base", new_base);
    export_env("head", new_head);
    must_cmd("git clone --quiet --depth=1 \"file://$work/upstream\" \"$work/shallow\"", "shallow clone");
    must_cmd("test \"$(git -C \"$work/shallow\" cat-file -e \"$base^{commit}\" 2>/dev/null && echo yes || echo no)\" = no", "base absent before shallow fixture");
    export_env("comparison", new_base);
    write_expected();
        char* new_head_tree = capture_command("git -C \"$work/upstream\" rev-parse \"$head^{tree}\"");
    char* new_base_tree = capture_command("git -C \"$work/upstream\" rev-parse \"$base^{tree}\"");
    export_env("new_head_tree", new_head_tree);
    export_env("new_base_tree", new_base_tree);
    free(new_head_tree);
    free(new_base_tree);
    must_cmd("awk -F '\\t' -v OFS='\\t' -v h=\"$new_head_tree\" -v b=\"$new_base_tree\" '{ if ($1 == \"head_tree\") $2 = h; else if ($1 == \"base_tree\") $2 = b; print }' \"$work/expected.tsv\" > \"$work/expected.tmp\" && mv \"$work/expected.tmp\" \"$work/expected.tsv\"", "shallow identities");
    must_cmd("printf 'hosted_preparation_seconds\\t1\\n' > \"$bundle/records/preparation.tsv\" && for side in head base; do printf 'passed\\n' > \"$bundle/records/$side-ownership\"; done", "shallow records");
    export_env("GITHUB_SHA", new_head);
    export_env("BUSTER_BUNDLE_BASE", new_base);
    char shallow_output[4096];
    format_text(shallow_output, sizeof(shallow_output), "%s/shallow-output", shallow_work);
    export_env("GITHUB_OUTPUT", shallow_output);
    must_cmd("\"$bundle_tool\" pack \"$bundle\" \"$work/expected.tsv\" \"$work/shallow-product\"", "shallow pack");
    char* archive = capture_command("sed -n 's/^digest=//p' \"$GITHUB_OUTPUT\"");
    char* identity_sha = capture_command("sed -n 's/^identity_digest=//p' \"$GITHUB_OUTPUT\"");
    export_env("shallow_archive", archive);
    export_env("shallow_identity", identity_sha);
    char* real_cc = capture_command("command -v cc");
    export_env("REAL_CC", real_cc);
    free(real_cc);
    must_cmd("mkdir \"$work/capability-stop\"", "capability dir");
    char cc_path[4096];
    format_text(cc_path, sizeof(cc_path), "%s/capability-stop/cc", shallow_work);
    write_text(cc_path,
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "for argument; do\n"
        "    if [[ \"$argument\" == */zen5-capabilities.c ]]; then\n"
        "        include_ok=false\n"
        "        for option; do\n"
        "            if [[ \"$option\" == -I* && -f \"${option#-I}/buster/base.h\" ]]; then include_ok=true; fi\n"
        "        done\n"
        "        if [[ \"$include_ok\" != true ]]; then\n"
        "            printf 'capability compile lacks buster/base.h include path\\n' >&2\n"
        "            exit 74\n"
        "        fi\n"
        "        printf '#!/bin/sh\\nexit 73\\n' > \"${@: -1}\"\n"
        "        chmod 755 \"${@: -1}\"\n"
        "        exit 0\n"
        "    fi\n"
        "done\n"
        "exec \"$REAL_CC\" \"$@\"\n");
    must_cmd("chmod 755 \"$work/capability-stop/cc\"", "capability cc");
    int status = command_status("PATH=\"$work/capability-stop:$PATH\" \"$bundle_tool\" install-runtime \"$work/shallow-product\" \"$shallow_archive\" \"$shallow_identity\" \"$work/shallow-installed\" \"$work/shallow\" \"$work/shallow-runtime\"");
    if (status != 73)
    {
        fail_fixture("shallow comparison did not reach admission (status %d)", status);
    }
    must_cmd("test \"$(git -C \"$work/shallow-runtime/base\" rev-parse HEAD)\" = \"$base\" && test ! -e \"$FIXTURE_EXECUTION\" && test ! -e \"$work/shallow-runtime/runtime.sha256\"", "shallow activation failure");
    must_cmd("mkdir \"$work/full-volume\" \"$work/mount-fixture\" && REAL_DF=$(command -v df) && REAL_AWK=$(command -v awk) && export REAL_DF REAL_AWK", "mount fixture dirs");
    char* real_df = capture_command("command -v df");
    char* real_awk = capture_command("command -v awk");
    export_env("REAL_DF", real_df);
    export_env("REAL_AWK", real_awk);
    free(real_df);
    free(real_awk);
    char df_script[4096];
    char awk_script[4096];
    char findmnt_script[4096];
    format_text(df_script, sizeof(df_script), "%s/mount-fixture/df", shallow_work);
    format_text(awk_script, sizeof(awk_script), "%s/mount-fixture/awk", shallow_work);
    format_text(findmnt_script, sizeof(findmnt_script), "%s/mount-fixture/findmnt", shallow_work);
    write_text(df_script,
        "#!/usr/bin/env bash\n"
        "case \"${@: -1}\" in\n"
        "    \"${FIXTURE_FULL_VOLUME:-}\"|\"${FIXTURE_FULL_SPOOL:-}\"/zen5-transport.*) printf 'Avail\\n0\\n' ;;\n"
        "    /tmp) printf 'Avail\\n20000000000\\n' ;;\n"
        "    *) exec \"$REAL_DF\" \"$@\" ;;\n"
        "esac\n");
    write_text(awk_script,
        "#!/usr/bin/env bash\n"
        "if [[ \"${@: -1}\" == /proc/meminfo ]]; then\n"
        "    printf '%s\\n' \"${FIXTURE_AVAILABLE_MEMORY:-16000000000}\"\n"
        "else\n"
        "    exec \"$REAL_AWK\" \"$@\"\n"
        "fi\n");
    write_text(findmnt_script,
        "#!/bin/sh\n"
        "printf 'tmpfs %s\\n' \"${FIXTURE_MOUNT_OPTIONS:-rw,nosuid,nodev}\"\n");
    must_cmd("chmod +x \"$work/mount-fixture/\"* && git clone --quiet --depth=1 \"file://$work/upstream\" \"$work/shallow-alternate\"", "mount fixture scripts");
    char full_volume[4096];
    format_text(full_volume, sizeof(full_volume), "%s/full-volume", shallow_work);
    export_env("FIXTURE_FULL_VOLUME", full_volume);
    char alternate_arguments[16384];
    format_text(alternate_arguments, sizeof(alternate_arguments),
        "\"$work/shallow-product\" \"$shallow_archive\" \"$shallow_identity\" \"$work/full-volume/installed\" \"$work/shallow-alternate\" \"$work/alternate-runtime\"");
    char reject_command_text[16384];
    format_text(reject_command_text, sizeof(reject_command_text),
        "env PATH=\"$work/mount-fixture:$PATH\" FIXTURE_MOUNT_OPTIONS=rw,noexec FIXTURE_FULL_VOLUME=\"$work/full-volume\" \"$bundle_tool\" install-runtime %s",
        alternate_arguments);
    reject_command("alternate runtime staging must allow executable mapping", reject_command_text);
    must_cmd("grep -q 'requires an executable tmpfs' \"$work/log\"", "mount requirement diagnostic");
    format_text(reject_command_text, sizeof(reject_command_text),
        "env PATH=\"$work/mount-fixture:$PATH\" FIXTURE_AVAILABLE_MEMORY=0 FIXTURE_FULL_VOLUME=\"$work/full-volume\" \"$bundle_tool\" install-runtime %s",
        alternate_arguments);
    reject_command("alternate runtime staging needs memory headroom", reject_command_text);
    must_cmd("grep -q 'insufficient available memory' \"$work/log\"", "memory requirement diagnostic");
    char success_command[16384];
    format_text(success_command, sizeof(success_command),
        "PATH=\"$work/mount-fixture:$work/capability-stop:$PATH\" FIXTURE_FULL_VOLUME=\"$work/full-volume\" \"$bundle_tool\" install-runtime %s > \"$work/log\" 2>&1",
        alternate_arguments);
    int alt_status = command_status(success_command);
    char alt_text[32];
    format_text(alt_text, sizeof(alt_text), "%d", alt_status);
    export_env("alt_status", alt_text);
    must_cmd("test \"$alt_status\" -eq 73 && test \"$(git -C \"$work/alternate-runtime/base\" rev-parse HEAD)\" = \"$base\"", "alternate staging admission");
    char* staging = capture_command("sed -n 's/^zen5-bundle: using job-owned runtime staging at //p' \"$work/log\"");
    char test_staging[8192];
    format_text(test_staging, sizeof(test_staging), "case \"%s\" in /tmp/buster-zen5-runtime.*) exit 0 ;; *) exit 1 ;; esac", staging);
    must_cmd(test_staging, "alternate staging path");
    char staging_absent[8192];
    format_text(staging_absent, sizeof(staging_absent), "test ! -e \"%s\" && test ! -e \"$work/full-volume/installed\"", staging);
    must_cmd(staging_absent, "failed alternate staging left install");
    free(staging);
    must_cmd("mkdir \"$work/success-cc\" && git clone --quiet --depth=1 \"file://$work/upstream\" \"$work/fresh-head\"", "fresh activation fixtures");
    char success_cc[4096];
    format_text(success_cc, sizeof(success_cc), "%s/success-cc/cc", shallow_work);
    write_text(success_cc,
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "for argument; do\n"
        "    if [[ \"$argument\" == */zen5-capabilities.c || \"$argument\" == */build-budget.c ]]; then\n"
        "        printf '#!/bin/sh\\nexit 0\\n' > \"${@: -1}\"\n"
        "        chmod 755 \"${@: -1}\"\n"
        "        exit 0\n"
        "    fi\n"
        "done\n"
        "exec \"$REAL_CC\" \"$@\"\n");
    must_cmd("chmod 755 \"$work/success-cc/cc\" && : > \"$GITHUB_OUTPUT\"", "success cc");
    char fresh_arguments[16384];
    format_text(fresh_arguments, sizeof(fresh_arguments),
        "\"$work/shallow-product\" \"$shallow_archive\" \"$shallow_identity\" \"$work/fresh-installed\" \"$work/fresh-head\" \"$work/fresh-runtime\"");
    char fresh_command[16384];
    format_text(fresh_command, sizeof(fresh_command),
        "env PATH=\"$work/success-cc:$PATH\" \"$bundle_tool\" install-runtime %s", fresh_arguments);
    must_cmd(fresh_command, "fresh runtime activation");
    must_cmd("test -f \"$work/fresh-runtime/provenance/ownership\" && test ! -e \"$work/fresh-runtime/provenance/head-ownership\" && test \"$(head -n 1 \"$work/fresh-runtime/provenance/ownership\")\" = passed", "fresh ownership provenance");
    must_cmd("grep -q 'provenance/ownership$' \"$work/fresh-runtime/runtime.sha256\"", "fresh ownership manifest");
    char verifying_command[16384];
    format_text(verifying_command, sizeof(verifying_command),
        "\"$bundle_tool\" verify-runtime \"$work/fresh-runtime\" \"$(sha256sum < \"$work/fresh-runtime/runtime.sha256\" | cut -c 1-64)\" > \"$work/log\" 2>&1");
    must_cmd(verifying_command, "fresh runtime verification");
    char correctness[4096];
    format_text(correctness, sizeof(correctness), "%s/tools/ci/correctness.tests", root);
    char extract[8192];
    format_text(extract, sizeof(extract),
        "awk '/^== / { selected = $0 == \"== Check unity fixture ownership without rebuilding\" } selected' \"%s\" | sed 1d > \"$work/ownership-heading.sh\"",
        correctness);
    must_cmd(extract, "extract ownership heading");
    int heading_status = command_status("BUSTER_PRODUCT=\"$work/fresh-runtime\" BUSTER_COMPILER=/bin/false bash -e \"$work/ownership-heading.sh\" > \"$work/log\" 2>&1");
    if (heading_status != 77)
    {
        char fresh_log[4096];
        format_text(fresh_log, sizeof(fresh_log), "%s/log", shallow_work);
        show_file(fresh_log);
        fail_fixture("fresh ownership heading status %d", heading_status);
    }
    pass();
    free(archive);
    free(identity_sha);
    export_env("work", saved_work);
    export_env("bundle", saved_bundle);
    export_env("head", saved_head);
    export_env("base", saved_base);
    export_env("GITHUB_OUTPUT", saved_output);
    export_env("GITHUB_SHA", saved_sha);
    export_env("BUSTER_BUNDLE_BASE", saved_bundle_base);
    export_env("comparison", "none");
    checks += 2;
}

static void run_transport_tests(void)
{
    must_cmd("mkdir \"$work/transport-bin\" \"$work/transport-source\"", "transport dirs");
    char gh_script[4096];
    format_text(gh_script, sizeof(gh_script), "%s/transport-bin/gh", work);
    write_text(gh_script,
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "endpoint=repos/buster14a/buster/actions\n"
        "if [[ \"$*\" == \"api $endpoint/runs/42/artifacts?name=zen5-bundle-42-1&per_page=2\" ]]; then\n"
        "    cat \"$FIXTURE_ARTIFACT_METADATA\"\n"
        "elif [[ $# -eq 4 && \"$1\" == api && \"$2\" == -H && \"$4\" == \"$endpoint/artifacts/142/zip\" ]]; then\n"
        "    [[ \"$3\" =~ ^Range:\\ bytes=([0-9]+)-([0-9]+)$ ]]\n"
        "    start=${BASH_REMATCH[1]} end=${BASH_REMATCH[2]}\n"
        "    count=$((end - start + 1 - ${FIXTURE_SHORT_RANGE:-0}))\n"
        "    dd if=\"$FIXTURE_ARTIFACT_ZIP\" iflag=skip_bytes,count_bytes bs=1M skip=\"$start\" count=\"$count\" status=none\n"
        "else\n"
        "    exit 2\n"
        "fi\n");
    must_cmd("chmod +x \"$work/transport-bin/gh\" && cp -- \"$work/product/\"* \"$work/transport-source/\" && truncate -s \"$((24 * 1024 * 1024 + 97))\" \"$work/transport-source/bundle.tar.zst\" && printf 'last range\\n' >> \"$work/transport-source/bundle.tar.zst\"", "transport source");
    char artifact_zip[4096];
    char artifact_metadata[4096];
    format_text(artifact_zip, sizeof(artifact_zip), "%s/artifact.zip", work);
    format_text(artifact_metadata, sizeof(artifact_metadata), "%s/artifacts.json", work);
    export_env("FIXTURE_ARTIFACT_ZIP", artifact_zip);
    export_env("FIXTURE_ARTIFACT_METADATA", artifact_metadata);
    export_env("GITHUB_REPOSITORY", "buster14a/buster");
    const char* metadata_command =
        "jq -n --arg sha \"$head\" --arg digest \"sha256:$(sha256sum < \"$FIXTURE_ARTIFACT_ZIP\" | cut -c 1-64)\" "
        "--argjson size \"$(stat -c %s \"$FIXTURE_ARTIFACT_ZIP\")\" "
        "'{artifacts:[{id:142, name:\"zen5-bundle-42-1\", expired:false, size_in_bytes:$size, digest:$digest, "
        "workflow_run:{id:42, repository_id:1421805693, head_repository_id:1421805693, head_sha:$sha}}]}' > \"$FIXTURE_ARTIFACT_METADATA\"";
    must_cmd("(cd \"$work/transport-source\" && zip -0q \"$FIXTURE_ARTIFACT_ZIP\" bundle.tar.zst identity.tsv)", "transport zip");
    must_cmd(metadata_command, "artifact metadata");
    reject_command("download needs available space before requesting ranges",
        "env PATH=\"$work/no-space-bin:$work/transport-bin:$PATH\" \"$bundle_tool\" download zen5-bundle-42-1 \"$work/refused\"");
    must_cmd("grep -q 'staging needs .* bytes including runner headroom' \"$work/log\"", "transport space diagnostic");
    accept_command("multi-range ZIP transport", "env PATH=\"$work/transport-bin:$PATH\" \"$bundle_tool\" download zen5-bundle-42-1 \"$work/downloaded\"");
    accept_command("ordered range assembly", "cmp -- \"$work/transport-source/bundle.tar.zst\" \"$work/downloaded/bundle.tar.zst\"");
    accept_command("transport preserves identity", "cmp -- \"$work/transport-source/identity.tsv\" \"$work/downloaded/identity.tsv\"");
    char* real_df = capture_command("command -v df");
    char* real_awk = capture_command("command -v awk");
    export_env("REAL_DF", real_df);
    export_env("REAL_AWK", real_awk);
    free(real_df);
    free(real_awk);
    const char* alternate_prefix =
        "env PATH=\"$work/shallow-regression/mount-fixture:$work/transport-bin:$PATH\" REAL_DF=\"$REAL_DF\" REAL_AWK=\"$REAL_AWK\" "
        "FIXTURE_FULL_SPOOL=\"$RUNNER_TEMP\" FIXTURE_MOUNT_OPTIONS=rw,noexec";
    char alternate_command[16384];
    format_text(alternate_command, sizeof(alternate_command), "%s \"$bundle_tool\" download zen5-bundle-42-1 \"$work/alternate-download\"", alternate_prefix);
    accept_command("ZIP transfer uses data-only tmpfs when runner staging is full", alternate_command);
    char* staging = capture_command("sed -n 's/^zen5-bundle: using job-owned transfer staging at //p' \"$work/log\"");
    char staging_check[8192];
    format_text(staging_check, sizeof(staging_check), "case \"%s\" in /tmp/buster-zen5-transfer.*) exit 0 ;; *) exit 1 ;; esac", staging);
    must_cmd(staging_check, "transfer staging path");
    must_cmd("test ! -e \"$staging\"", "transfer staging leftover");
    free(staging);
    accept_command("alternate ZIP assembly preserves the compressed archive", "cmp -- \"$work/transport-source/bundle.tar.zst\" \"$work/alternate-download/bundle.tar.zst\"");
    accept_command("alternate ZIP assembly preserves identity", "cmp -- \"$work/transport-source/identity.tsv\" \"$work/alternate-download/identity.tsv\"");
    format_text(alternate_command, sizeof(alternate_command), "%s FIXTURE_AVAILABLE_MEMORY=0 \"$bundle_tool\" download zen5-bundle-42-1 \"$work/refused\"", alternate_prefix);
    reject_command("alternate ZIP staging needs enough memory", alternate_command);
    must_cmd("grep -q 'insufficient available memory for transfer staging' \"$work/log\"", "transfer memory diagnostic");
    reject_command("short range", "env FIXTURE_SHORT_RANGE=1 PATH=\"$work/transport-bin:$PATH\" \"$bundle_tool\" download zen5-bundle-42-1 \"$work/refused\"");
    reject_command("ZIP from different source", "env GITHUB_SHA=\"$base\" PATH=\"$work/transport-bin:$PATH\" \"$bundle_tool\" download zen5-bundle-42-1 \"$work/refused\"");
    reject_command("ZIP from another run", "env PATH=\"$work/transport-bin:$PATH\" \"$bundle_tool\" download zen5-bundle-43-1 \"$work/refused\"");
    must_cmd("jq --arg digest \"sha256:$digest\" '.artifacts[0].digest = $digest' \"$FIXTURE_ARTIFACT_METADATA\" > \"$work/wrong.json\"", "wrong digest metadata");
    reject_command("ZIP digest mismatch", "env FIXTURE_ARTIFACT_METADATA=\"$work/wrong.json\" PATH=\"$work/transport-bin:$PATH\" \"$bundle_tool\" download zen5-bundle-42-1 \"$work/refused\"");
    must_cmd("printf unexpected > \"$work/transport-source/extra\" && (cd \"$work/transport-source\" && zip -0q \"$FIXTURE_ARTIFACT_ZIP\" extra)", "extra zip entry");
    must_cmd(metadata_command, "artifact metadata again");
    reject_command("unexpected ZIP entry", "env PATH=\"$work/transport-bin:$PATH\" \"$bundle_tool\" download zen5-bundle-42-1 \"$work/refused\"");
    must_cmd("test ! -e \"$work/refused\" && test -z \"$(find \"$RUNNER_TEMP\" -name 'zen5-transport.*' -print -quit)\"", "failed transport leftovers");
    pass();
    must_cmd("mkdir -p \"$work/edited\" \"$work/corrupt-product\" && zstd -q -d \"$work/product/bundle.tar.zst\" -o \"$work/product.tar\" && tar -xf \"$work/product.tar\" -C \"$work/edited\" && printf changed >> \"$work/edited/bundle/head/build/compiler\" && tar --format=ustar --hard-dereference -C \"$work/edited\" -cf \"$work/corrupt.tar\" bundle && zstd -q \"$work/corrupt.tar\" -o \"$work/corrupt-product/bundle.tar.zst\" && cp \"$work/product/identity.tsv\" \"$work/corrupt-product/identity.tsv\"", "corrupt payload fixture");
    char* corrupt_digest = capture_command("sha256sum < \"$work/corrupt-product/bundle.tar.zst\" | cut -c 1-64");
    export_env("corrupt_digest", corrupt_digest);
    free(corrupt_digest);
    reject_command("corrupt payload with valid outer digest",
        "\"$bundle_tool\" install \"$work/corrupt-product\" \"$corrupt_digest\" \"$identity_digest\" \"$work/refused\"");
    must_cmd("test ! -e \"$work/refused\" && test -z \"$(find \"$work\" -maxdepth 1 -name '.zen5-installation.*' -print -quit)\"", "corrupt install leftovers");
    must_cmd("ln -s /etc/passwd \"$work/edited/bundle/link\" && tar --format=ustar -C \"$work/edited\" -cf \"$work/linked.tar\" bundle && zstd -q -f \"$work/linked.tar\" -o \"$work/corrupt-product/bundle.tar.zst\" && sha256sum < \"$work/corrupt-product/bundle.tar.zst\" | cut -c 1-64 > \"$work/corrupt.digest\"", "linked payload fixture");
    char* linked_digest = capture_command("cat \"$work/corrupt.digest\"");
    export_env("corrupt_digest", linked_digest);
    free(linked_digest);
    reject_command("linked payload with valid outer digest",
        "\"$bundle_tool\" install \"$work/corrupt-product\" \"$corrupt_digest\" \"$identity_digest\" \"$work/refused\"");
    must_cmd("test ! -e \"$work/refused\" && test ! -e \"$FIXTURE_EXECUTION\"", "bad archive installed");
    pass();
    fixture("none");
    reject_command("existing product destination", "\"$bundle_tool\" pack \"$bundle\" \"$work/expected.tsv\" \"$work/product\"");
    fixture("none");
    must_cmd("rm \"$bundle/head/build/compiler\" && : > \"$GITHUB_OUTPUT\"", "partial tree fixture");
    reject_command("partial producer tree", "\"$bundle_tool\" pack \"$bundle\" \"$work/expected.tsv\" \"$work/partial\"");
    must_cmd("test ! -e \"$work/partial\" && test ! -s \"$GITHUB_OUTPUT\" && test -z \"$(find \"$work\" -maxdepth 1 -name '.zen5-publication.*' -print -quit)\"", "failed pack leftovers");
    pass();
    must_cmd("mkdir -p \"$work/block-bin\"", "block bin");
    char block_zstd[4096];
    format_text(block_zstd, sizeof(block_zstd), "%s/block-bin/zstd", work);
    write_text(block_zstd,
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "while [ \"$#\" -gt 0 ]; do\n"
        "    if [ \"$1\" = -o ]; then printf incomplete > \"$2\"; break; fi\n"
        "    shift\n"
        "done\n"
        "printf ready > \"${FIXTURE_READY:?}\"\n"
        "sleep 60\n");
    must_cmd("chmod +x \"$work/block-bin/zstd\"", "block zstd");
    fixture("none");
    must_cmd(": > \"$GITHUB_OUTPUT\"", "clear output");
    char ready_path[4096];
    char cancel_log[4096];
    format_text(ready_path, sizeof(ready_path), "%s/ready", work);
    format_text(cancel_log, sizeof(cancel_log), "%s/cancel.log", work);
    pid_t child = fork();
    if (child == 0)
    {
        char new_path[16384];
        format_text(new_path, sizeof(new_path), "%s/block-bin:%s", work, getenv("PATH") != NULL ? getenv("PATH") : "/usr/bin:/bin");
        setenv("PATH", new_path, 1);
        setenv("FIXTURE_READY", ready_path, 1);
        int log_fd = open(cancel_log, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (log_fd >= 0)
        {
            dup2(log_fd, STDOUT_FILENO);
            dup2(log_fd, STDERR_FILENO);
            close(log_fd);
        }
        char bundle_tool[4096];
        char bundle[4096];
        char expected[4096];
        char cancelled[4096];
        format_text(bundle_tool, sizeof(bundle_tool), "%s", getenv("bundle_tool"));
        format_text(bundle, sizeof(bundle), "%s", getenv("bundle"));
        format_text(expected, sizeof(expected), "%s/expected.tsv", work);
        format_text(cancelled, sizeof(cancelled), "%s/cancelled", work);
        char* arguments[] = { bundle_tool, "pack", bundle, expected, cancelled, NULL };
        execvp(arguments[0], arguments);
        _exit(127);
    }
    bool ready = false;
    for (int waits = 0; child > 0 && waits < 200; waits += 1)
    {
        struct stat info;
        if (stat(ready_path, &info) == 0)
        {
            ready = true;
            break;
        }
        if (kill(child, 0) != 0)
        {
            break;
        }
        struct timespec delay = { .tv_sec = 0, .tv_nsec = 50000000 };
        nanosleep(&delay, NULL);
    }
    if (!ready)
    {
        show_file(cancel_log);
        fail_fixture("compressor never reached cancellation rendezvous");
    }
    (void)kill(child, SIGTERM);
    int status = 0;
    pid_t waited = waitpid(child, &status, 0);
    bool failed = waited == child && (!WIFEXITED(status) || WEXITSTATUS(status) != 0);
    if (!failed)
    {
        fail_fixture("cancelled pack returned success");
    }
    must_cmd("test ! -e \"$work/cancelled\" && test ! -s \"$GITHUB_OUTPUT\" && test -z \"$(find \"$work\" -maxdepth 1 -name '.zen5-publication.*' -print -quit)\"", "cancelled pack leftovers");
    pass();
}

int main(int argc, char** argv)
{
    if (argc > 2 || (argc == 2 && argv[1][0] == 0))
    {
        fail_fixture("usage: measurement-bundle.c [PREBUILT_READER]");
    }
    if (getcwd(root, sizeof(root)) == NULL)
    {
        return 1;
    }
    char template[] = "/tmp/measurement-bundle.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        return 1;
    }
    format_text(work, sizeof(work), "%s", template);
    atexit(cleanup_fixture);
    export_env("work", work);
    char path[4096];
    format_text(path, sizeof(path), "%s/reader", work);
    if (argc == 2)
    {
        char resolved[4096];
        if (realpath(argv[1], resolved) == NULL || access(resolved, X_OK) != 0)
        {
            fail_fixture("reader is not executable");
        }
        format_text(path, sizeof(path), "%s", resolved);
    }
    else
    {
        char source[4096];
        format_text(source, sizeof(source), "%s/tools/ci/measurement-bundle.c", root);
        char command[8192];
        format_text(command, sizeof(command), "cc -std=c17 -O2 -Wall -Wextra -Werror \"%s\" -o \"%s\"", source, path);
        must_cmd(command, "compile reader");
    }
    setup_environment();
    format_text(path, sizeof(path), "%s/tools/ci/zen5-bundle.c", root);
    char worker_path[4096];
    format_text(worker_path, sizeof(worker_path), "%s/zen5-bundle", work);
    char command[8192];
    format_text(command, sizeof(command), "cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \"%s\" -o \"%s\"",
        path, worker_path);
    must_cmd(command, "compile bundle worker");
    run_seal_tests();
    run_closure_tests();
    run_identity_tests();
    run_archive_tests();
    run_public_contract_tests();
    run_shallow_and_alternate_tests();
    run_transport_tests();
    printf("measurement-bundle fixture: %u checks passed\n", checks);
    return 0;
}
