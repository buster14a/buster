// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Network-free tests of the 9700X's verified caches (#1207): cached-download.c, fetch-performance.c and tree-manifest.c.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int remove_entry(const char *path, const struct stat *info, int kind, struct FTW *walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static int run(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *command = NULL;
    int size = vasprintf(&command, format, args);
    va_end(args);
    int result = 1;
    if (size >= 0 && command != NULL)
    {
        int raw = system(command);
        result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
    }
    free(command);
    return result;
}

static char *cap(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *command = NULL;
    int size = vasprintf(&command, format, args);
    va_end(args);
    if (size < 0 || command == NULL)
    {
        free(command);
        return NULL;
    }
    FILE *pipe = popen(command, "r");
    free(command);
    if (pipe == NULL)
    {
        return NULL;
    }
    char buffer[4096] = { 0 };
    if (fgets(buffer, sizeof(buffer), pipe) == NULL)
    {
        buffer[0] = 0;
    }
    (void)pclose(pipe);
    buffer[strcspn(buffer, "\r\n")] = 0;
    return strdup(buffer);
}

static bool write_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = fputs(text, file) >= 0 && fclose(file) == 0 && ok;
    }
    return ok;
}

int main(void)
{
    char work[] = "/tmp/caches-fixture.XXXXXX";
    if (mkdtemp(work) == NULL)
    {
        return 1;
    }
    char cache[4096];
    char source[4096];
    char first[4096];
    char second[4096];
    char third[4096];
    char fourth[4096];
    char fifth[4096];
    char hosted[4096];
    char log[4096];
    snprintf(cache, sizeof(cache), "%s/cache", work);
    snprintf(source, sizeof(source), "%s/source", work);
    snprintf(first, sizeof(first), "%s/first", work);
    snprintf(second, sizeof(second), "%s/second", work);
    snprintf(third, sizeof(third), "%s/third", work);
    snprintf(fourth, sizeof(fourth), "%s/fourth", work);
    snprintf(fifth, sizeof(fifth), "%s/fifth", work);
    snprintf(hosted, sizeof(hosted), "%s/hosted", work);
    snprintf(log, sizeof(log), "%s/log", work);
    char fetch_tool[4096];
    char cached_tool[4096];
    char tree_tool[4096];
    snprintf(fetch_tool, sizeof(fetch_tool), "%s/fetch-performance", work);
    snprintf(cached_tool, sizeof(cached_tool), "%s/cached-download", work);
    snprintf(tree_tool, sizeof(tree_tool), "%s/tree-manifest", work);
    setenv("BUSTER_CI_CACHE", cache, 1);
    setenv("BUSTER_CI_OFFLINE", "0", 1);
    bool ok = run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/fetch-performance.c -o '%s'", fetch_tool) == 0 &&
              run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/cached-download.c -o '%s'", cached_tool) == 0 &&
              run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/tree-manifest.c -o '%s'", tree_tool) == 0 &&
              write_file(source, "frozen input\n");
    char *digest = cap("sha256sum '%s' | cut -c 1-64", source);
    ok = ok && digest != NULL &&
         run("'%s' 'file://%s' '%s' '%s' > '%s'", cached_tool, source, digest, first, log) == 0 &&
         run("cmp '%s' '%s'", source, first) == 0 &&
         run("test -f '%s/downloads/%s'", cache, digest) == 0 &&
         run("mv '%s' '%s.moved'", source, source) == 0 &&
         run("'%s' 'file://%s' '%s' '%s' > '%s'", cached_tool, source, digest, second, log) == 0 &&
         run("grep -q 'reusing the verified copy' '%s'", log) == 0 &&
         run("cmp '%s.moved' '%s'", source, second) == 0 &&
         run("printf 'tampered\\n' > '%s/downloads/%s'", cache, digest) == 0;
    if (ok && run("'%s' 'file://%s' '%s' '%s' > '%s' 2>&1", cached_tool, source, digest, third, log) == 0)
    {
        fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: corrupted copy was used\n");
        ok = false;
    }
    ok = ok && run("test ! -f '%s/downloads/%s'", cache, digest) == 0 &&
         run("mv '%s.moved' '%s'", source, source) == 0 &&
         run("'%s' 'file://%s' '%s' '%s' > '%s'", cached_tool, source, digest, fourth, log) == 0 &&
         run("cmp '%s' '%s'", source, fourth) == 0;
    char offline_out[4096];
    char missing_digest[128];
    snprintf(offline_out, sizeof(offline_out), "%s/offline", work);
    snprintf(missing_digest, sizeof(missing_digest), "%064d", 0);
    ok = ok && run("BUSTER_CI_OFFLINE=1 '%s' 'file://%s' '%s' '%s' > '%s'", cached_tool, source, digest, offline_out, log) == 0 &&
         run("cmp '%s' '%s'", source, offline_out) == 0 &&
         run("grep -q 'using the prepared copy' '%s'", log) == 0;
    if (ok && run("BUSTER_CI_OFFLINE=2 '%s' 'file://%s' '%s' '%s' 2>/dev/null", cached_tool, source, digest, offline_out) == 0)
    {
        fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: an invalid BUSTER_CI_OFFLINE was accepted\n");
        ok = false;
    }
    if (ok && run("BUSTER_CI_CACHE='' BUSTER_CI_OFFLINE=1 '%s' 'file://%s' '%s' '%s' 2>/dev/null", cached_tool, source, digest, offline_out) == 0)
    {
        fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: offline without a cache was accepted\n");
        ok = false;
    }
    if (ok && run("BUSTER_CI_OFFLINE=1 '%s' 'file://%s' '%s' '%s/offline-missing' > '%s' 2>&1", cached_tool, source, missing_digest, work, log) == 0)
    {
        fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: offline read a missing digest\n");
        ok = false;
    }
    ok = ok && run("test ! -e '%s/offline-missing'", work) == 0 &&
         run("grep -q 'forbids downloading it' '%s'", log) == 0 &&
         run("printf 'changed\\n' > '%s'", source) == 0;
    if (ok && run("'%s' 'file://%s' '0000000000000000000000000000000000000000000000000000000000000000' '%s' 2>/dev/null", cached_tool, source, fifth) == 0)
    {
        fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: mismatched download accepted\n");
        ok = false;
    }
    char *hosted_digest = ok ? cap("sha256sum '%s' | cut -c 1-64", source) : NULL;
    ok = ok && hosted_digest != NULL &&
         run("test ! -e '%s/downloads/0000000000000000000000000000000000000000000000000000000000000000'", cache) == 0 &&
         run("BUSTER_CI_CACHE='' '%s' 'file://%s' '%s' '%s'", cached_tool, source, hosted_digest != NULL ? hosted_digest : "", hosted) == 0 &&
         run("cmp '%s' '%s'", source, hosted) == 0;
    free(hosted_digest);
    // fetch-pinned.c's raddebugger (#3880): the pinned tree, its mirror, corruption recovery and required units.
    char rad_upstream[4096];
    char rad_dest[4096];
    char rad_moved[4096];
    char rad_dest2[4096];
    char rad_dest3[4096];
    char rad_dest4[4096];
    snprintf(rad_upstream, sizeof(rad_upstream), "%s/raddebugger-upstream", work);
    snprintf(rad_dest, sizeof(rad_dest), "%s/raddebugger-1", work);
    snprintf(rad_moved, sizeof(rad_moved), "%s/raddebugger-moved", work);
    snprintf(rad_dest2, sizeof(rad_dest2), "%s/raddebugger-2", work);
    snprintf(rad_dest3, sizeof(rad_dest3), "%s/raddebugger-3", work);
    snprintf(rad_dest4, sizeof(rad_dest4), "%s/raddebugger-4", work);
    const char* rad_files[] = {
        "raddbg/raddbg_main.c", "radbin/radbin_main.c", "raddbg_server/raddbg_server_main.c",
        "linker/lnk.c", "metagen/metagen_main.c", "third_party/blake3/blake3_avx512_x86-64_unix.S"
    };
    if (ok)
    {
        ok = run("git init -q -b main '%s'", rad_upstream) == 0;
        for (size_t i = 0; ok && i < sizeof(rad_files) / sizeof(rad_files[0]); i += 1)
        {
            char dir_copy[256];
            snprintf(dir_copy, sizeof(dir_copy), "%s", rad_files[i]);
            char* slash = strrchr(dir_copy, '/');
            if (slash != NULL)
            {
                *slash = 0;
            }
            char path[4096];
            char dir_path[4096];
            snprintf(path, sizeof(path), "%s/src/%s", rad_upstream, rad_files[i]);
            snprintf(dir_path, sizeof(dir_path), "%s/src/%s", rad_upstream, dir_copy);
            ok = slash != NULL && run("mkdir -p '%s' && printf 'int unit;\\n' > '%s'", dir_path, path) == 0;
        }
        char* pinned = NULL;
        if (ok)
        {
            ok = run("git -C '%s' add -A && git -C '%s' -c user.name=t -c user.email=t@example.com commit -q -m tree && git -C '%s' config uploadpack.allowAnySHA1InWant true",
                     rad_upstream, rad_upstream, rad_upstream) == 0;
            pinned = ok ? cap("git -C '%s' rev-parse HEAD", rad_upstream) : NULL;
            ok = ok && pinned != NULL;
        }
        char fetch_tool[4096];
        snprintf(fetch_tool, sizeof(fetch_tool), "%s/fetch-pinned", work);
        ok = ok && run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/fetch-pinned.c -o '%s'", fetch_tool) == 0;
        if (ok)
        {
            char url[4096];
            snprintf(url, sizeof(url), "file://%s", rad_upstream);
            setenv("BUSTER_RADDEBUGGER_URL", url, 1);
            setenv("BUSTER_RADDEBUGGER_COMMIT", pinned, 1);
            ok = run("'%s' raddebugger '%s'", fetch_tool, rad_dest) == 0 &&
                 run("test \"$(git -C '%s' rev-parse HEAD)\" = '%s'", rad_dest, pinned) == 0 &&
                 run("git -C '%s/raddebugger.git' cat-file -e 'refs/pinned/%s^{commit}'", cache, pinned) == 0 &&
                 run("mv '%s' '%s'", rad_upstream, rad_moved) == 0 &&
                 run("'%s' raddebugger '%s'", fetch_tool, rad_dest2) == 0 &&
                 run("cmp '%s/src/linker/lnk.c' '%s/src/linker/lnk.c'", rad_dest2, rad_moved) == 0 &&
                 run("mv '%s' '%s'", rad_moved, rad_upstream) == 0 &&
                 run("find '%s/raddebugger.git/objects' -type f -name '*.pack' -exec sh -c 'chmod u+w \"$1\" && printf garbage > \"$1\"' _ {} \\;", cache) == 0 &&
                 run("find '%s/raddebugger.git/objects' -type f ! -name '*.pack' ! -name '*.idx' ! -path '*/info/*' -exec sh -c 'chmod u+w \"$1\" && printf garbage > \"$1\"' _ {} \\;", cache) == 0 &&
                 run("'%s' raddebugger '%s' 2> '%s'", fetch_tool, rad_dest3, log) == 0 &&
                 run("test \"$(git -C '%s' rev-parse HEAD)\" = '%s'", rad_dest3, pinned) == 0 &&
                 run("git -C '%s' fsck --no-progress > /dev/null 2>&1", rad_dest3) == 0 &&
                 run("git -C '%s' rm -q src/linker/lnk.c && git -C '%s' -c user.name=t -c user.email=t@example.com commit -q -m other", rad_upstream, rad_upstream) == 0;
            char* other = ok ? cap("git -C '%s' rev-parse HEAD", rad_upstream) : NULL;
            ok = ok && other != NULL;
            if (ok)
            {
                setenv("BUSTER_RADDEBUGGER_COMMIT", other, 1);
                if (run("'%s' raddebugger '%s' 2>/dev/null", fetch_tool, rad_dest4) == 0)
                {
                    fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: a RAD Debugger tree without one of its units was accepted\n");
                    ok = false;
                }
            }
            free(other);
            unsetenv("BUSTER_RADDEBUGGER_URL");
            unsetenv("BUSTER_RADDEBUGGER_COMMIT");
        }
        free(pinned);
    }
    char upstream[4096];
    char performance1[4096];
    char performance2[4096];
    char performance3[4096];
    char performance4[4096];
    char performance5[4096];
    char performance6[4096];
    char trace[4096];
    snprintf(upstream, sizeof(upstream), "%s/performance-upstream", work);
    snprintf(performance1, sizeof(performance1), "%s/performance-1", work);
    snprintf(performance2, sizeof(performance2), "%s/performance-2", work);
    snprintf(performance3, sizeof(performance3), "%s/performance-3", work);
    snprintf(performance4, sizeof(performance4), "%s/performance-4", work);
    snprintf(performance5, sizeof(performance5), "%s/performance-5", work);
    snprintf(performance6, sizeof(performance6), "%s/performance-6", work);
    snprintf(trace, sizeof(trace), "%s/performance.trace", work);
    char* first_commit = NULL;
    char* second_commit = NULL;
    if (ok)
    {
        ok = run("git init -q -b main '%s' && mkdir -p '%s/docs/measurements/wanted' '%s/docs/measurements/other' && printf 'print(1)\\n' > '%s/docs/measurements/wanted/one.lua' && printf 'large\\n' > '%s/docs/measurements/other/raw.log' && git -C '%s' add -A && git -C '%s' -c user.name=t -c user.email=t@example.com commit -q -m records && git -C '%s' config uploadpack.allowAnySHA1InWant true && git -C '%s' config uploadpack.allowFilter true", upstream, upstream, upstream, upstream, upstream, upstream, upstream, upstream, upstream, upstream) == 0;
        first_commit = cap("git -C '%s' rev-parse HEAD", upstream);
        ok = ok && first_commit != NULL &&
             run("printf 'print(2)\\n' > '%s/docs/measurements/wanted/two.lua' && git -C '%s' add -A && git -C '%s' -c user.name=t -c user.email=t@example.com commit -q -m more", upstream, upstream, upstream) == 0;
        second_commit = cap("git -C '%s' rev-parse HEAD", upstream);
        ok = ok && second_commit != NULL;
    }
    if (ok)
    {
        char url[4096];
        snprintf(url, sizeof(url), "file://%s", upstream);
        setenv("BUSTER_PERFORMANCE_URL", url, 1);
        ok = run("GIT_TRACE='%s' '%s' '%s' docs/measurements/wanted '%s'", trace, fetch_tool, first_commit, performance1) == 0 &&
             run("test -s '%s'", trace) == 0 && run("! grep -q 'git maintenance run --auto' '%s'", trace) == 0 &&
             run("cmp '%s/docs/measurements/wanted/one.lua' '%s/docs/measurements/wanted/one.lua'", performance1, upstream) == 0 &&
             run("test ! -e '%s/docs/measurements/other' && test ! -e '%s/docs/measurements/wanted/two.lua'", performance1, performance1) == 0 &&
             run("'%s' '%s' docs/measurements/wanted '%s'", fetch_tool, second_commit, performance2) == 0 &&
             run("test -f '%s/docs/measurements/wanted/two.lua'", performance2) == 0 &&
             run("git -C '%s/buster-performance.git' cat-file -e 'refs/pinned/%s^{commit}'", cache, first_commit) == 0 &&
             run("mv '%s' '%s.moved'", upstream, upstream) == 0 &&
             run("'%s' '%s' docs/measurements/wanted '%s'", fetch_tool, first_commit, performance3) == 0 &&
             run("cmp '%s/docs/measurements/wanted/one.lua' '%s.moved/docs/measurements/wanted/one.lua'", performance3, upstream) == 0 &&
             run("BUSTER_CI_OFFLINE=1 '%s' '%s' docs/measurements/wanted '%s'", fetch_tool, second_commit, performance4) == 0 &&
             run("mv '%s.moved' '%s'", upstream, upstream) == 0 &&
             run("find '%s/buster-performance.git/objects' -type f -name '*.pack' -exec sh -c 'chmod u+w \"$1\" && printf garbage > \"$1\"' _ {} \\;", cache) == 0 &&
             run("find '%s/buster-performance.git/objects' -type f ! -name '*.pack' ! -name '*.idx' ! -path '*/info/*' -exec sh -c 'chmod u+w \"$1\" && printf garbage > \"$1\"' _ {} \\;", cache) == 0;
        if (ok && run("BUSTER_CI_OFFLINE=1 '%s' '%s' docs/measurements/wanted '%s' 2>/dev/null", fetch_tool, first_commit, performance5) == 0)
        {
            fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: corrupted mirror used offline\n");
            ok = false;
        }
        ok = ok && run("'%s' '%s' docs/measurements/wanted '%s' 2> '%s'", fetch_tool, first_commit, performance6, log) == 0 &&
             run("grep -q 'the cached mirror failed' '%s'", log) == 0 &&
             run("cmp '%s/docs/measurements/wanted/one.lua' '%s/docs/measurements/wanted/one.lua'", performance6, upstream) == 0 &&
             run("git -C '%s' fsck --no-progress > /dev/null 2>&1", performance6) == 0;
        const char *bad[] = { "not-a-commit", first_commit };
        const char *dirs[] = { "docs/measurements/wanted", "../escape" };
        for (size_t i = 0; ok && i < 2; i += 1)
        {
            if (i == 1)
            {
                ok = run("'%s' '%s' '/absolute' '%s' 2>/dev/null", fetch_tool, first_commit, performance6) != 0 &&
                     run("'%s' '%s' 'docs/../escape' '%s' 2>/dev/null", fetch_tool, first_commit, performance6) != 0;
            }
            else
            {
                ok = run("'%s' '%s' '%s' '%s' 2>/dev/null", fetch_tool, bad[i], dirs[i], performance6) != 0 ||
                     run("'%s' '%s' '%s' '%s' 2>/dev/null", fetch_tool, first_commit, dirs[i], performance6) != 0;
            }
        }
        unsetenv("BUSTER_PERFORMANCE_URL");
    }
    char tree[4096];
    snprintf(tree, sizeof(tree), "%s/tree", work);
    if (ok)
    {
        ok = run("mkdir -p '%s/bin' '%s/lib' && printf 'compiler\\n' > '%s/bin/clang-23' && ln -s clang-23 '%s/bin/clang' && printf 'library\\n' > '%s/lib/libclang-cpp.so'", tree, tree, tree, tree, tree) == 0 &&
             run("'%s' write '%s'", tree_tool, tree) == 0 &&
             run("'%s' check '%s'", tree_tool, tree) == 0 &&
             run("printf 'marker\\n' > '%s/.correctness-complete'", tree) == 0 &&
             run("'%s' check '%s'", tree_tool, tree) == 0 &&
             run("printf 'COMPILER\\n' > '%s/bin/clang-23'", tree) == 0;
        if (ok && run("'%s' check '%s' 2>/dev/null", tree_tool, tree) == 0)
        {
            fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: modified file accepted\n");
            ok = false;
        }
        ok = ok && run("printf 'compiler\\n' > '%s/bin/clang-23'", tree) == 0 &&
             run("printf 'extra\\n' > '%s/lib/extra.so'", tree) == 0;
        if (ok && run("'%s' check '%s' 2>/dev/null", tree_tool, tree) == 0)
        {
            fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: added file accepted\n");
            ok = false;
        }
        ok = ok && run("rm '%s/lib/extra.so' && ln -sf libclang-cpp.so '%s/bin/clang'", tree, tree) == 0;
        if (ok && run("'%s' check '%s' 2>/dev/null", tree_tool, tree) == 0)
        {
            fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: retargeted link accepted\n");
            ok = false;
        }
        ok = ok && run("ln -sf clang-23 '%s/bin/clang' && rm '%s/lib/libclang-cpp.so'", tree, tree) == 0;
        if (ok && run("'%s' check '%s' 2>/dev/null", tree_tool, tree) == 0)
        {
            fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: removed file accepted\n");
            ok = false;
        }
        ok = ok && run("printf 'library\\n' > '%s/lib/libclang-cpp.so'", tree) == 0 &&
             run("'%s' check '%s'", tree_tool, tree) == 0;
    }
    if (ok)
    {
        char wide[4096];
        char order[4096];
        char fake_sha[4096];
        char changed[4096];
        char path_value[16384];
        snprintf(wide, sizeof(wide), "%s/wide", work);
        snprintf(order, sizeof(order), "%s/order", work);
        snprintf(fake_sha, sizeof(fake_sha), "%s/sha256sum", order);
        snprintf(changed, sizeof(changed), "%s/f10", wide);
        ok = run("mkdir -p '%s' '%s' && for index in $(seq 10 25); do printf 'file %%s\\n' \"$index\" > \"%s/f$index\"; done",
                 wide, order, wide) == 0;
        ok = ok && run("'%s' write '%s'", tree_tool, wide) == 0;
        char* real_sha = cap("command -v sha256sum");
        if (ok && real_sha != NULL)
        {
            char* script = NULL;
            int length = asprintf(&script,
                "#!/usr/bin/env bash\n"
                "if '%s' \"$@\"; then sleep 1; exit 0; fi\n"
                "touch '%s/failed'\n"
                "exit 1\n", real_sha, order);
            ok = length >= 0 && script != NULL && write_file(fake_sha, script) && run("chmod +x '%s'", fake_sha) == 0;
            free(script);
        }
        else
        {
            ok = false;
        }
        free(real_sha);
        ok = ok && write_file(changed, "FILE 10\n");
        if (ok)
        {
            const char* old_path = getenv("PATH");
            snprintf(path_value, sizeof(path_value), "%s:%s", order, old_path != NULL ? old_path : "/usr/bin:/bin");
            setenv("PATH", path_value, 1);
            int changed_status = run("'%s' check '%s' 2>/dev/null", tree_tool, wide);
            setenv("PATH", old_path != NULL ? old_path : "/usr/bin:/bin", 1);
            if (changed_status == 0)
            {
                fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: a file changed in place was accepted when its part finished first\n");
                ok = false;
            }
            else if (ok && run("test -e '%s/failed'", order) != 0)
            {
                fprintf(stderr, "src/tests/tools/ci/caches-fixtures.c: the changed file was not checked by the first part\n");
                ok = false;
            }
        }
    }
    free(digest);
    free(first_commit);
    free(second_commit);
    (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    if (ok)
    {
        printf("caches: downloads, buster-performance mirrors and tree manifests through hits, misses, corruption and changes checked\n");
    }
    return ok ? 0 : 1;
}
