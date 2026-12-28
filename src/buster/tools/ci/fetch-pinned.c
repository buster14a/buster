// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The wavefront gates' corpora (src/tests/compiler/gates.c, #5466) and the pins they come by:
//
//   fetch-pinned c-testsuite|raddebugger|zlib|libpng|pcre2|corpus|wavefront|gcc-torture DESTINATION
//   fetch-pinned corpus|gcc-torture --verify DESTINATION
//
// `gcc-torture` extracts GCC 13.2.0's `gcc.c-torture/execute` slice and the three `gcc.dg` sources its tests include,
// with GCC's `COPYING3` and `COPYING.RUNTIME`, from the release archive pinned by both revision and SHA-256 in
// gcc_torture_pin.h. Nothing from the suite is committed; the destination holds the tests and licences, and the tree
// digest is verified before `PIN` is written.
//
// `c-testsuite`, `raddebugger`, `zlib`, `libpng` and `pcre2` are pinned Git checkouts, fetched through a verified shallow mirror when
// BUSTER_CI_CACHE names a persistent directory. The mirror holds refs/pinned/COMMIT under a per-tool lock and is
// repaired from the pinned URL when missing or corrupt. Git runs as argv with maintenance disabled; checkouts use no
// Git template, so no hooks are installed. BUSTER_C_TESTSUITE_URL/COMMIT and the others' like it exist for
// src/tests/tools/ci/caches-fixtures.c and src/tests/tools/ci/hosted-offline.c alone.
//
// `corpus` is the frozen archive of SQLite 3.53, musl 1.2.5, its generated headers and the system headers, downloaded
// by cached-download.c and verified file by file after it is extracted. --verify only checks an extracted one.
//
// `wavefront` is the layout `wf_gates --inputs` reads: corpus/ (or a link to BUSTER_WAVEFRONT_CORPUS_SOURCE, which the
// 9700X already has), c-testsuite/, raddebugger/, zlib/, libpng/, pcre2/ and lua/ (Lua 5.4.8's release archive). Each comes through its own
// pin: with BUSTER_CI_OFFLINE=1, from the prepared bundle in BUSTER_CI_CACHE alone
// (src/buster/tools/ci/hosted-offline.c), so that a hosted job never reaches the network.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_CACHED_DOWNLOAD_NO_MAIN
#include "cached-download.c"
#include "gcc_torture_pin.h"

#define BUSTER_FETCH_STREAM_INHERIT (-1)
#define BUSTER_FETCH_STREAM_NULL (-2)

typedef struct PinnedProfile PinnedProfile;
struct PinnedProfile
{
    const char* script_name;
    const char* url_env;
    const char* default_url;
    const char* commit_env;
    const char* default_commit;
    const char* mirror_name;
    const char* lock_name;
    const char* const* required_files;
};

static const char* const raddebugger_required_files[] = {
    "raddbg/raddbg_main.c",
    "radbin/radbin_main.c",
    "raddbg_server/raddbg_server_main.c",
    "linker/lnk.c",
    "metagen/metagen_main.c",
    "third_party/blake3/blake3_avx512_x86-64_unix.S",
    NULL
};

static const PinnedProfile c_testsuite_profile = {
    .script_name = "fetch-pinned c-testsuite",
    .url_env = "BUSTER_C_TESTSUITE_URL",
    .default_url = "https://github.com/c-testsuite/c-testsuite",
    .commit_env = "BUSTER_C_TESTSUITE_COMMIT",
    .default_commit = "5c7275656d751de0e68b2d340a95b5681858ed07",
    .mirror_name = "c-testsuite.git",
    .lock_name = "c-testsuite.lock",
    .required_files = NULL
};

static const PinnedProfile raddebugger_profile = {
    .script_name = "fetch-pinned raddebugger",
    .url_env = "BUSTER_RADDEBUGGER_URL",
    .default_url = "https://github.com/EpicGamesExt/raddebugger",
    .commit_env = "BUSTER_RADDEBUGGER_COMMIT",
    .default_commit = "5b0d5f67a46af5fffa52322e95a116dabf393103",
    .mirror_name = "raddebugger.git",
    .lock_name = "raddebugger.lock",
    .required_files = raddebugger_required_files
};

// The libraries gate's three (#5641, #5643, #5644): zlib 1.3.1, libpng 1.6.59, whose tree has PngSuite's basic images, and PCRE2 10.50 without the
// submodules that its JIT needs.
static const PinnedProfile zlib_profile = {
    .script_name = "fetch-pinned zlib",
    .url_env = "BUSTER_ZLIB_URL",
    .default_url = "https://github.com/madler/zlib",
    .commit_env = "BUSTER_ZLIB_COMMIT",
    .default_commit = "51b7f2abdade71cd9bb0e7a373ef2610ec6f9daf",
    .mirror_name = "zlib.git",
    .lock_name = "zlib.lock",
    .required_files = NULL
};

static const PinnedProfile libpng_profile = {
    .script_name = "fetch-pinned libpng",
    .url_env = "BUSTER_LIBPNG_URL",
    .default_url = "https://github.com/pnggroup/libpng",
    .commit_env = "BUSTER_LIBPNG_COMMIT",
    .default_commit = "cd952f49f95bb27154ae77dbb103032d95f6e580",
    .mirror_name = "libpng.git",
    .lock_name = "libpng.lock",
    .required_files = NULL
};

static const PinnedProfile pcre2_profile = {
    .script_name = "fetch-pinned pcre2",
    .url_env = "BUSTER_PCRE2_URL",
    .default_url = "https://github.com/PCRE2Project/pcre2",
    .commit_env = "BUSTER_PCRE2_COMMIT",
    .default_commit = "0553d50c83f3862d5100518110f83ff7f7fe3e49",
    .mirror_name = "pcre2.git",
    .lock_name = "pcre2.lock",
    .required_files = NULL
};

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    int result = remove(path) == 0 || errno == ENOENT ? 0 : -1;
    return result;
}

static bool remove_tree(const char* path)
{
    struct stat info;
    bool removed = lstat(path, &info) != 0 && errno == ENOENT;
    if (!removed)
    {
        removed = nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS) == 0;
    }
    return removed;
}

static int run_argv(char** arguments, int stdout_stream, int stderr_stream)
{
    int result = 1;
    pid_t child = fork();
    if (child == 0)
    {
        int out_fd = stdout_stream == BUSTER_FETCH_STREAM_NULL ? open("/dev/null", O_WRONLY) : stdout_stream;
        int err_fd = stderr_stream == BUSTER_FETCH_STREAM_NULL ? open("/dev/null", O_WRONLY) : stderr_stream;
        bool ok = (out_fd == BUSTER_FETCH_STREAM_INHERIT || out_fd >= 0) &&
                  (err_fd == BUSTER_FETCH_STREAM_INHERIT || err_fd >= 0);
        if (ok && out_fd >= 0 && out_fd != STDOUT_FILENO && dup2(out_fd, STDOUT_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && err_fd >= 0 && err_fd != STDERR_FILENO && dup2(err_fd, STDERR_FILENO) < 0)
        {
            ok = false;
        }
        if (ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (child > 0)
    {
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            result = status_code(raw);
        }
    }
    return result;
}

static char* capture_argv(char** arguments, int* status_out)
{
    char* data = NULL;
    int descriptors[2] = { -1, -1 };
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        bool closed = dup2(descriptors[1], STDOUT_FILENO) >= 0;
        close(descriptors[1]);
        if (closed)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (child > 0)
    {
        close(descriptors[1]);
        size_t capacity = 4096;
        size_t length = 0;
        data = malloc(capacity);
        ok = data != NULL;
        bool reading = ok;
        while (reading)
        {
            if (length + 1 >= capacity)
            {
                capacity *= 2;
                char* grown = realloc(data, capacity);
                ok = grown != NULL;
                data = grown != NULL ? grown : data;
                reading = ok;
            }
            if (reading)
            {
                ssize_t got = read(descriptors[0], data + length, capacity - length - 1);
                if (got > 0)
                {
                    length += (size_t)got;
                }
                else if (got == 0)
                {
                    reading = false;
                }
                else if (errno != EINTR)
                {
                    ok = false;
                    reading = false;
                }
            }
        }
        close(descriptors[0]);
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (!ok || waited != child)
        {
            free(data);
            data = NULL;
        }
        else
        {
            while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
            {
                length -= 1;
            }
            data[length] = 0;
        }
        if (status_out != NULL)
        {
            *status_out = waited == child ? status_code(raw) : 1;
        }
    }
    else
    {
        if (ok)
        {
            close(descriptors[0]);
            close(descriptors[1]);
        }
        if (status_out != NULL)
        {
            *status_out = 1;
        }
    }
    return data;
}

static char** git_arguments(char** arguments)
{
    size_t count = 0;
    while (arguments[count] != NULL)
    {
        count += 1;
    }
    char** result = calloc(count + 4, sizeof(char*));
    if (result != NULL)
    {
        result[0] = "git";
        result[1] = "-c";
        result[2] = "maintenance.auto=false";
        for (size_t i = 0; i < count; i += 1)
        {
            result[i + 3] = arguments[i];
        }
        result[count + 3] = NULL;
    }
    return result;
}

static int git_run(char** arguments, int stdout_stream, int stderr_stream)
{
    char** prepared = git_arguments(arguments);
    int status = prepared != NULL ? run_argv(prepared, stdout_stream, stderr_stream) : 1;
    free(prepared);
    return status;
}

static char* git_capture(char** arguments, int* status_out)
{
    char** prepared = git_arguments(arguments);
    char* result = prepared != NULL ? capture_argv(prepared, status_out) : NULL;
    if (prepared == NULL && status_out != NULL)
    {
        *status_out = 1;
    }
    free(prepared);
    return result;
}

static bool valid_commit(const char* commit)
{
    bool valid = strlen(commit) == 40;
    for (size_t i = 0; valid && i < 40; i += 1)
    {
        char c = commit[i];
        valid = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    return valid;
}

static const char* env_or_default(const char* name, const char* fallback)
{
    const char* value = getenv(name);
    const char* result = value != NULL && value[0] != 0 ? value : fallback;
    return result;
}

static const PinnedProfile* find_profile(const char* name)
{
    static const PinnedProfile* const profiles[] = {
        &c_testsuite_profile, &raddebugger_profile, &zlib_profile, &libpng_profile, &pcre2_profile
    };
    const PinnedProfile* result = NULL;
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]) && result == NULL; i += 1)
    {
        // The name is what follows "fetch-pinned ".
        result = strcmp(name, strchr(profiles[i]->script_name, ' ') + 1) == 0 ? profiles[i] : NULL;
    }
    return result;
}

static bool reference_matches(const char* destination, const char* reference, const char* commit)
{
    char* arguments[] = { "-C", (char*)destination, "rev-parse", (char*)reference, NULL };
    int status = 1;
    char* actual = git_capture(arguments, &status);
    bool matches = status == 0 && actual != NULL && strcmp(actual, commit) == 0;
    free(actual);
    return matches;
}

static bool mirror_has_commit(const char* mirror, const char* reference)
{
    char* arguments[] = { "-C", (char*)mirror, "cat-file", "-e", (char*)reference, NULL };
    bool has = git_run(arguments, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_NULL) == 0;
    return has;
}

static bool initialize_mirror(const char* mirror)
{
    bool ok = remove_tree(mirror);
    if (ok)
    {
        char* arguments[] = { "init", "-q", "--bare", "--template=", (char*)mirror, NULL };
        ok = git_run(arguments, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_INHERIT) == 0;
    }
    return ok;
}

static bool refresh_mirror(const char* mirror, const char* url, const char* commit, const char* reference)
{
    char* fetch[] = {
        "-C", (char*)mirror, "fetch", "-q", "--depth", "1", (char*)url, (char*)commit, NULL
    };
    bool ok = git_run(fetch, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_INHERIT) == 0;
    if (ok)
    {
        char* update[] = { "-C", (char*)mirror, "update-ref", (char*)reference, (char*)commit, NULL };
        ok = git_run(update, BUSTER_FETCH_STREAM_NULL, BUSTER_FETCH_STREAM_INHERIT) == 0;
    }
    return ok;
}

static bool fetch_from_mirror(const char* mirror, const char* destination, const char* reference, const char* commit)
{
    char mirror_url[PATH_MAX];
    format_text(mirror_url, sizeof(mirror_url), "file://%s", mirror);
    char* fetch[] = {
        "-C", (char*)destination, "fetch", "-q", "--depth", "1", mirror_url, (char*)reference, NULL
    };
    bool ok = git_run(fetch, BUSTER_FETCH_STREAM_INHERIT, BUSTER_FETCH_STREAM_NULL) == 0;
    if (ok)
    {
        ok = reference_matches(destination, "FETCH_HEAD", commit);
    }
    return ok;
}

static bool fetch_direct(const PinnedProfile* profile, const char* url, const char* destination, const char* commit)
{
    char* fetch[] = {
        "-C", (char*)destination, "fetch", "-q", "--depth", "1", (char*)url, (char*)commit, NULL
    };
    bool ok = git_run(fetch, BUSTER_FETCH_STREAM_INHERIT, BUSTER_FETCH_STREAM_INHERIT) == 0;
    if (ok)
    {
        ok = reference_matches(destination, "FETCH_HEAD", commit);
        if (!ok)
        {
            fprintf(stderr, "%s: fetched commit does not match %s\n", profile->script_name, commit);
        }
    }
    return ok;
}

static bool fetch_from_cache(const PinnedProfile* profile, const char* cache, const char* url, const char* commit,
                             const char* destination, bool offline)
{
    char mirror[PATH_MAX];
    char lock_path[PATH_MAX];
    char reference[128];
    char lock_reference[128];
    format_text(mirror, sizeof(mirror), "%s/%s", cache, profile->mirror_name);
    format_text(lock_path, sizeof(lock_path), "%s/%s", cache, profile->lock_name);
    format_text(reference, sizeof(reference), "refs/pinned/%s", commit);
    format_text(lock_reference, sizeof(lock_reference), "%s^{commit}", reference);
    bool ok = make_directories(cache);
    if (!ok)
    {
        fprintf(stderr, "%s: cannot make cache directory %s\n", profile->script_name, cache);
    }
    int lock = ok ? open(lock_path, O_CREAT | O_WRONLY, 0666) : -1;
    if (ok && lock < 0)
    {
        fprintf(stderr, "%s: cannot open cache lock %s\n", profile->script_name, lock_path);
        ok = false;
    }
    if (ok)
    {
        int locked = 0;
        do
        {
            locked = flock(lock, LOCK_EX);
        }
        while (locked != 0 && errno == EINTR);
        if (locked != 0)
        {
            fprintf(stderr, "%s: cannot lock cache %s\n", profile->script_name, cache);
            ok = false;
        }
    }
    bool fetched = false;
    for (int attempt = 0; ok && attempt < 2 && !fetched; attempt += 1)
    {
        bool refresh = attempt == 1;
        if (refresh || !mirror_has_commit(mirror, lock_reference))
        {
            if (offline)
            {
                break;
            }
            if (!initialize_mirror(mirror) || !refresh_mirror(mirror, url, commit, reference))
            {
                fprintf(stderr, "%s: %s %s: no mirror\n", profile->script_name, url, commit);
                ok = false;
            }
        }
        if (ok && fetch_from_mirror(mirror, destination, reference, commit))
        {
            fetched = true;
        }
        else if (ok && offline)
        {
            fprintf(stderr, "%s: the prepared mirror failed\n", profile->script_name);
            break;
        }
        else if (ok)
        {
            fprintf(stderr, "%s: the cached mirror failed; fetching it again\n", profile->script_name);
        }
    }
    if (ok && !fetched)
    {
        if (offline)
        {
            fprintf(stderr,
                    "%s: the prepared bundle holds no usable mirror of %s, and BUSTER_CI_OFFLINE forbids fetching it\n",
                    profile->script_name, commit);
            ok = false;
        }
        else
        {
            ok = fetch_direct(profile, url, destination, commit);
        }
    }
    if (lock >= 0)
    {
        close(lock);
    }
    return ok;
}

static bool checkout_fetch_head(const PinnedProfile* profile, const char* destination, const char* commit)
{
    char* arguments[] = { "-C", (char*)destination, "checkout", "-q", "FETCH_HEAD", NULL };
    bool ok = git_run(arguments, BUSTER_FETCH_STREAM_INHERIT, BUSTER_FETCH_STREAM_INHERIT) == 0;
    if (ok)
    {
        ok = reference_matches(destination, "HEAD", commit);
        if (!ok)
        {
            fprintf(stderr, "%s: checked out commit does not match %s\n", profile->script_name, commit);
        }
    }
    return ok;
}

static bool required_files_present(const char* destination, const char* const* files)
{
    bool ok = true;
    for (size_t i = 0; files != NULL && files[i] != NULL && ok; i += 1)
    {
        char path[PATH_MAX];
        struct stat info;
        format_text(path, sizeof(path), "%s/src/%s", destination, files[i]);
        ok = stat(path, &info) == 0 && S_ISREG(info.st_mode);
    }
    return ok;
}

static bool fetch_pinned(const PinnedProfile* profile, const char* url, const char* commit, const char* cache,
                         bool offline, const char* destination)
{
    char* init[] = { "init", "-q", "--template=", (char*)destination, NULL };
    bool ok = git_run(init, BUSTER_FETCH_STREAM_INHERIT, BUSTER_FETCH_STREAM_INHERIT) == 0;
    if (ok)
    {
        if (cache[0] != 0)
        {
            ok = fetch_from_cache(profile, cache, url, commit, destination, offline);
        }
        else
        {
            ok = fetch_direct(profile, url, destination, commit);
        }
    }
    if (ok)
    {
        ok = checkout_fetch_head(profile, destination, commit);
    }
    if (ok && !required_files_present(destination, profile->required_files))
    {
        fprintf(stderr, "%s: the checkout lacks a required file\n", profile->script_name);
        ok = false;
    }
    return ok;
}

static bool fetch_profile(const PinnedProfile* profile, const char* destination)
{
    const char* commit = env_or_default(profile->commit_env, profile->default_commit);
    const char* url = env_or_default(profile->url_env, profile->default_url);
    const char* cache = env_or_default("BUSTER_CI_CACHE", "");
    const char* offline_text = env_or_default("BUSTER_CI_OFFLINE", "0");
    bool offline = strcmp(offline_text, "1") == 0;
    bool offline_valid = strcmp(offline_text, "0") == 0 || offline;
    bool ok = false;
    if (!valid_commit(commit))
    {
        fprintf(stderr, "%s: %s is not a commit hash\n", profile->script_name, commit);
    }
    else if (!offline_valid)
    {
        fprintf(stderr, "%s: BUSTER_CI_OFFLINE must be 0 or 1, not %s\n", profile->script_name, offline_text);
    }
    else if (offline && cache[0] == 0)
    {
        fprintf(stderr, "%s: BUSTER_CI_OFFLINE needs the prepared bundle, BUSTER_CI_CACHE\n", profile->script_name);
    }
    else
    {
        ok = fetch_pinned(profile, url, commit, cache, offline, destination);
    }
    return ok;
}

// Downloads the archive `url`, verified by `digest`, and extracts it into `destination` without the first `strip`
// directories of its names. tar finds the compression from the archive.
static bool fetch_archive(const char* url, const char* digest, const char* strip, const char* destination)
{
    char archive[] = "/tmp/fetch-pinned.XXXXXX";
    int descriptor = mkstemp(archive);
    bool ok = descriptor >= 0;
    if (ok)
    {
        close(descriptor);
        // In a process of its own, which a failed download may end.
        fflush(NULL);
        pid_t child = fork();
        if (child == 0)
        {
            exit(cached_download(url, digest, archive));
        }
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = child > 0 ? waitpid(child, &raw, 0) : -1;
        }
        while (waited < 0 && child > 0 && errno == EINTR);
        ok = child > 0 && waited == child && status_code(raw) == 0;
    }
    if (ok)
    {
        char option[64];
        format_text(option, sizeof(option), "--strip-components=%s", strip);
        char* extract[] = {
            "tar", "--extract", "--file", archive, "--directory", (char*)destination, option, "--no-same-owner", NULL
        };
        ok = make_directories(destination) && run_argv(extract, BUSTER_FETCH_STREAM_INHERIT, BUSTER_FETCH_STREAM_INHERIT) == 0;
        if (!ok)
        {
            fprintf(stderr, "fetch-pinned: can't extract %s into %s\n", url, destination);
        }
    }
    if (descriptor >= 0)
    {
        unlink(archive);
    }
    return ok;
}

static bool fetch_gcc_torture(const char* destination)
{
    struct stat info;
    const bool absent = lstat(destination, &info) != 0 && errno == ENOENT;
    char archive[] = "/tmp/fetch-pinned.XXXXXX";
    int descriptor = absent ? mkstemp(archive) : -1;
    bool ok = absent && descriptor >= 0;
    if (!ok && !absent)
    {
        fprintf(stderr, "fetch-pinned gcc-torture: %s already exists\n", destination);
    }
    if (descriptor >= 0)
    {
        close(descriptor);
        fflush(NULL);
        pid_t child = fork();
        if (child == 0)
        {
            exit(cached_download(BUSTER_GCC_TORTURE_URL, BUSTER_GCC_TORTURE_ARCHIVE_SHA256, archive));
        }
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = child > 0 ? waitpid(child, &raw, 0) : -1;
        }
        while (waited < 0 && child > 0 && errno == EINTR);
        ok = child > 0 && waited == child && status_code(raw) == 0;
    }
    if (ok)
    {
        ok = make_directories(destination);
    }
    if (ok)
    {
        char* extract_sources[] = {
            "tar", "--extract", "--xz", "--file", archive, "--directory", (char*)destination, "--strip-components=3",
            "--exclude=*/builtins", "--exclude=*/builtins/*", "--no-same-owner",
            "gcc-13.2.0/gcc/testsuite/gcc.c-torture/execute",
            "gcc-13.2.0/gcc/testsuite/gcc.dg/pr98304-1.c",
            "gcc-13.2.0/gcc/testsuite/gcc.dg/tree-ssa/pr30314.c",
            "gcc-13.2.0/gcc/testsuite/gcc.dg/tree-ssa/pr105777.c",
            NULL
        };
        ok = run_argv(extract_sources, BUSTER_FETCH_STREAM_INHERIT, BUSTER_FETCH_STREAM_INHERIT) == 0;
    }
    if (ok)
    {
        char licenses[PATH_MAX];
        format_text(licenses, sizeof(licenses), "%s/licenses", destination);
        ok = make_directories(licenses);
        if (ok)
        {
            char* extract_licenses[] = {
                "tar", "--extract", "--xz", "--file", archive, "--directory", licenses, "--strip-components=1",
                "--no-same-owner", "gcc-13.2.0/COPYING3", "gcc-13.2.0/COPYING.RUNTIME", NULL
            };
            ok = run_argv(extract_licenses, BUSTER_FETCH_STREAM_INHERIT, BUSTER_FETCH_STREAM_INHERIT) == 0;
        }
    }
    if (ok)
    {
        ok = gcc_torture_verify_tree(destination, false);
    }
    if (ok)
    {
        char pin[PATH_MAX];
        format_text(pin, sizeof(pin), "%s/PIN", destination);
        FILE* file = fopen(pin, "wb");
        if (file == NULL)
        {
            fprintf(stderr, "fetch-pinned gcc-torture: can't write %s\n", pin);
            ok = false;
        }
        else
        {
            const int written = fprintf(file,
                                        "source=%s\nversion=%s\nrevision=%s\narchive-sha256=%s\nexecute-sha256=%s\n"
                                        "programs=%u\nlicense=GPL-3.0-or-later (COPYING3, COPYING.RUNTIME)\n",
                                        BUSTER_GCC_TORTURE_URL, BUSTER_GCC_TORTURE_VERSION, BUSTER_GCC_TORTURE_REVISION,
                                        BUSTER_GCC_TORTURE_ARCHIVE_SHA256, BUSTER_GCC_TORTURE_EXECUTE_SHA256,
                                        BUSTER_GCC_TORTURE_PROGRAMS);
            ok = written > 0 && fclose(file) == 0;
        }
    }
    if (descriptor >= 0)
    {
        unlink(archive);
    }
    return ok;
}

typedef struct PinnedFile PinnedFile;
struct PinnedFile
{
    const char* path;
    const char* digest;
};

// A manifest names each file of a directory of the corpus, in sha256sum's format. With `complete`, the directory holds
// those files and nothing else but directories.
typedef struct PinnedManifest PinnedManifest;
struct PinnedManifest
{
    const char* path;
    const char* directory;
    bool complete;
};

static size_t walk_files;
static size_t walk_others;

static int count_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)path;
    (void)walk;
    if (S_ISREG(info->st_mode))
    {
        walk_files += 1;
    }
    else if (kind != FTW_D)
    {
        walk_others += 1;
    }
    return 0;
}

static bool verify_manifest(const char* root, const PinnedManifest* manifest)
{
    char path[PATH_MAX];
    char directory[PATH_MAX];
    format_text(path, sizeof(path), "%s/%s", root, manifest->path);
    format_text(directory, sizeof(directory), "%s/%s", root, manifest->directory);
    FILE* file = fopen(path, "r");
    bool ok = file != NULL;
    char* line = NULL;
    size_t capacity = 0;
    size_t files = 0;
    ssize_t length = ok ? getline(&line, &capacity, file) : -1;
    while (ok && length > 0)
    {
        line[strcspn(line, "\n")] = 0;
        // 64 digits, a space, and a space or an asterisk before the name.
        ok = strlen(line) > 66 && line[64] == ' ' && (line[65] == ' ' || line[65] == '*');
        if (ok)
        {
            char name[PATH_MAX];
            line[64] = 0;
            format_text(name, sizeof(name), "%s/%s", directory, line + 66);
            ok = verify_digest(name, line);
            if (!ok)
            {
                fprintf(stderr, "fetch-pinned corpus: %s does not match %s\n", name, path);
            }
        }
        files += 1;
        length = ok ? getline(&line, &capacity, file) : -1;
    }
    ok = ok && files != 0;
    free(line);
    if (file != NULL)
    {
        fclose(file);
    }
    if (ok && manifest->complete)
    {
        walk_files = 0;
        walk_others = 0;
        ok = nftw(directory, count_entry, 32, FTW_PHYS) == 0 && walk_files == files && walk_others == 0;
        if (!ok)
        {
            fprintf(stderr, "fetch-pinned corpus: %s holds %zu files and %zu others, where its manifest has %zu files\n", directory, walk_files,
                    walk_others, files);
        }
    }
    return ok;
}

static bool verify_corpus(const char* root)
{
    // MANIFESTS.sha256 keeps historical absolute paths: its own bytes are pinned, and each manifest is verified at the
    // actual root, never at those paths.
    static const PinnedFile files[] = {
        { "MANIFESTS.sha256", "391e729af6587355050881752558e790299cfe638c7dc7803bd028a8535ebcbd" },
        { "manifests/headers.sha256", "8e6e646951cbd08c07bbc76ff46d6796a83a58e9b1c4959278b60193718cd10c" },
        { "manifests/headers-bundle.sha256", "e307b836448ef20e603a617a4b5023831c72ff5f307f614c50f4f8833088717c" },
        { "manifests/sqlite.sha256", "9179b7ad7db7366d12a214b562e478ac703e7ec0376f38f4516756bcf7ee0047" },
        { "manifests/libc.sha256", "bf593a94954f3ed9431dd12e60233ec0229f7226a1fc270a701614a20f86baeb" },
        { "manifests/musl-generated.sha256", "89dbe35f0324cf08d0cb9cf31ecf15092fc20783a9e470e80e5f41b1d48251d3" },
        { "provenance/gnu17-pinned-predefines.txt", "a39036d8215977b5a205f7fd3c4e7dfe6576b58eaa76a7bb0b0e214a164e8d33" },
    };
    static const PinnedManifest manifests[] = {
        { "manifests/headers.sha256", "headers/usr", false },
        { "manifests/headers-bundle.sha256", "headers", true },
        { "manifests/libc.sha256", "libc", true },
        { "manifests/sqlite.sha256", "sqlite", true },
        { "manifests/musl-generated.sha256", "musl-generated", true },
    };
    bool ok = true;
    for (size_t i = 0; ok && i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        char path[PATH_MAX];
        format_text(path, sizeof(path), "%s/%s", root, files[i].path);
        ok = verify_digest(path, files[i].digest);
        if (!ok)
        {
            fprintf(stderr, "fetch-pinned corpus: %s does not match its SHA-256 %s\n", path, files[i].digest);
        }
    }
    for (size_t i = 0; ok && i < sizeof(manifests) / sizeof(manifests[0]); i += 1)
    {
        ok = verify_manifest(root, &manifests[i]);
    }
    return ok;
}

static bool fetch_corpus(const char* destination)
{
    bool ok = fetch_archive("https://github.com/buster14a/buster-performance/releases/download/ci-corpora-preprocessor-391e729af658/"
                            "preprocessor-391e729af658-ci.tar.zst",
                            "ceb39bf938cd7a7469bbb53646c3318d0cbfdac4d37b6d05b183c4fd0b9898c2", "0", destination);
    return ok && verify_corpus(destination);
}

static int count_program(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    size_t length = strlen(path + walk->base);
    walk_files += length >= 2 && strcmp(path + walk->base + length - 2, ".c") == 0;
    return 0;
}

static bool fetch_wavefront(const char* destination)
{
    static const char* const names[] = { "corpus", "c-testsuite", "raddebugger", "lua", "zlib", "libpng", "pcre2" };
    char paths[7][PATH_MAX];
    bool ok = make_directories(destination);
    for (size_t i = 0; ok && i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        struct stat info;
        format_text(paths[i], sizeof(paths[i]), "%s/%s", destination, names[i]);
        ok = lstat(paths[i], &info) != 0;
        if (!ok)
        {
            fprintf(stderr, "fetch-pinned wavefront: %s already exists\n", paths[i]);
        }
    }
    const char* source = env_or_default("BUSTER_WAVEFRONT_CORPUS_SOURCE", "");
    if (ok && source[0] != 0)
    {
        // The 9700X already has the pinned corpus: linked rather than extracted again into the campaign directory.
        struct stat info;
        ok = stat(source, &info) == 0 && S_ISDIR(info.st_mode) && symlink(source, paths[0]) == 0;
        if (!ok)
        {
            fprintf(stderr, "fetch-pinned wavefront: can't link the corpus source, a directory: %s\n", source);
        }
    }
    else if (ok)
    {
        ok = fetch_corpus(paths[0]);
    }
    ok = ok && fetch_profile(&c_testsuite_profile, paths[1]);
    ok = ok && fetch_profile(&raddebugger_profile, paths[2]);
    ok = ok && fetch_profile(&zlib_profile, paths[4]);
    ok = ok && fetch_profile(&libpng_profile, paths[5]);
    ok = ok && fetch_profile(&pcre2_profile, paths[6]);
    // Lua 5.4.8, the version wf_gates' lua, tile and san gates were checked against (#4961).
    ok = ok && fetch_archive("https://www.lua.org/ftp/lua-5.4.8.tar.gz", "4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae",
                             "1", paths[3]);
    if (ok)
    {
        char path[PATH_MAX];
        struct stat info;
        format_text(path, sizeof(path), "%s/src/lua.c", paths[3]);
        ok = stat(path, &info) == 0 && S_ISREG(info.st_mode);
        if (!ok)
        {
            fprintf(stderr, "fetch-pinned wavefront: no %s\n", path);
        }
    }
    if (ok)
    {
        char path[PATH_MAX];
        format_text(path, sizeof(path), "%s/tests/single-exec", paths[1]);
        walk_files = 0;
        ok = nftw(path, count_program, 32, FTW_PHYS) == 0 && walk_files == 220;
        if (!ok)
        {
            fprintf(stderr, "fetch-pinned wavefront: %s holds %zu programs, not 220\n", path, walk_files);
        }
    }
    return ok;
}

int main(int argc, char** argv)
{
    const bool verify = argc == 4 && (strcmp(argv[1], "corpus") == 0 || strcmp(argv[1], "gcc-torture") == 0) &&
                         strcmp(argv[2], "--verify") == 0;
    const char* name = argc > 1 ? argv[1] : "";
    const char* destination = argc > 2 ? argv[argc - 1] : "";
    const PinnedProfile* profile = find_profile(name);
    bool ok = false;
    if ((argc != 3 && !verify) || destination[0] == 0)
    {
        fputs("usage: fetch-pinned c-testsuite|raddebugger|zlib|libpng|pcre2|corpus|wavefront|gcc-torture DESTINATION\n"
              "       fetch-pinned corpus|gcc-torture --verify DESTINATION\n", stderr);
    }
    else if (verify)
    {
        ok = strcmp(name, "gcc-torture") == 0 ? gcc_torture_verify_tree(destination, false) : verify_corpus(destination);
    }
    else if (profile != NULL)
    {
        ok = fetch_profile(profile, destination);
    }
    else if (strcmp(name, "corpus") == 0)
    {
        ok = fetch_corpus(destination);
    }
    else if (strcmp(name, "wavefront") == 0)
    {
        ok = fetch_wavefront(destination);
    }
    else if (strcmp(name, "gcc-torture") == 0)
    {
        ok = fetch_gcc_torture(destination);
    }
    else
    {
        fprintf(stderr, "fetch-pinned: unknown pinned input %s\n", name);
    }
    return ok ? 0 : 1;
}
