// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Real disposable Git trees and real sealed C receipts; no network or hardware.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static char root[4096];
static char temporary[4096];
static char repo[4096];
static char worker_path[4096];
static char tool_path[4096];

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void cleanup_fixture(void)
{
    const char* keep = getenv("CAMPAIGN_FIXTURE_KEEP");
    if (keep != NULL && strcmp(keep, "1") == 0)
    {
        fprintf(stderr, "Retained campaign fixtures: %s\n", temporary);
    }
    else if (temporary[0] != 0)
    {
        (void)nftw(temporary, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static void fail_fixture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("campaign transport: ", stderr);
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
        fail_fixture("formatted path too long");
    }
}

static int status_value(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int sh(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    int status = 1;
    if (size >= 0 && command != NULL)
    {
        status = status_value(system(command));
    }
    free(command);
    return status;
}

static char* cap(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (size >= 0 && command != NULL)
    {
        FILE* pipe = popen(command, "r");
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
    }
    free(command);
    return result != NULL ? result : strdup("");
}

static void must_sh(const char* message, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    int status = 1;
    if (size >= 0 && command != NULL)
    {
        status = status_value(system(command));
    }
    if (status != 0)
    {
        fprintf(stderr, "command: %s\n", command != NULL ? command : "");
        free(command);
        fail_fixture("%s (status %d)", message, status);
    }
    free(command);
}

static bool write_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        size_t length = strlen(text);
        ok = fwrite(text, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static char* read_text(const char* path)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long size = ftell(file);
            if (size >= 0)
            {
                rewind(file);
                data = malloc((size_t)size + 1);
                if (data != NULL)
                {
                    size_t got = fread(data, 1, (size_t)size, file);
                    data[got] = 0;
                }
            }
        }
        fclose(file);
    }
    return data;
}

static void export_env(const char* name, const char* value)
{
    if (setenv(name, value, 1) != 0)
    {
        fail_fixture("cannot set %s", name);
    }
}

static char* output_line(const char* path, const char* prefix)
{
    char* data = read_text(path);
    char* result = NULL;
    if (data != NULL)
    {
        const char* at = data;
        size_t wanted = strlen(prefix);
        while (*at != 0 && result == NULL)
        {
            const char* newline = strchr(at, '\n');
            size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
            if (length >= wanted && memcmp(at, prefix, wanted) == 0)
            {
                result = strndup(at + wanted, length - wanted);
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    free(data);
    return result != NULL ? result : strdup("");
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

static int run_worker_in(const char* directory_cwd, const char* log_path, const char* args)
{
    if (log_path != NULL)
    {
        char* quoted = NULL;
        if (asprintf(&quoted, "%s", log_path) < 0)
        {
            fail_fixture("out of memory");
        }
        int status = sh("cd \"%s\" && \"%s\" %s > \"%s\" 2>&1", directory_cwd, worker_path, args, quoted);
        free(quoted);
        return status;
    }
    return sh("cd \"%s\" && \"%s\" %s", directory_cwd, worker_path, args);
}

static void reject_prepared(const char* reason)
{
    int status = run_worker_in(repo, NULL, "prepare-tree > \"$temporary/prepared-rejection.log\" 2>&1");
    if (status == 0)
    {
        fail_fixture("campaign transport reused %s", reason);
    }
}

static int run_collect(const char* name)
{
    char runner[4096];
    format_text(runner, sizeof(runner), "%s/%s", temporary, name);
    if (mkdir(runner, 0777) != 0)
    {
        fail_fixture("cannot create collect runner");
    }
    export_env("RUNNER_TEMP", runner);
    if (!write_text(getenv("GITHUB_OUTPUT"), ""))
    {
        fail_fixture("cannot reset output");
    }
    char log_path[4096];
    format_text(log_path, sizeof(log_path), "%s/%s.log", temporary, name);
    return run_worker_in(root, log_path, "collect \"$temporary/artifacts\"");
}

// The files of a finished preparation of the fixture's tree in $directory, with these blocks as jq writes them.
static void fixture_preparation(const char* blocks)
{
    must_sh("source hashes",
        "(cd \"$tree\" && sha256sum fixture.c src/fixture.c src/buster/tools/ci/campaign-worker.c src/buster/tools/ci/build-benchmarks.c) > \"$directory/source.sha256\"");
    must_sh("source entries",
        "printf '%%s\\t%%s\\t\\0' d src f src/fixture.c d src/buster d src/buster/tools d src/buster/tools/ci f src/buster/tools/ci/campaign-worker.c f src/buster/tools/ci/build-benchmarks.c | LC_ALL=C sort -z > \"$directory/source.entries\"");
    must_sh("copy campaign tool", "cp \"$tool\" \"$directory/campaign\"");
    must_sh("fixture environment", "jq -S -n '{host:\"fixture\",native:\"passed\",environment:{BUSTER_CAMPAIGN_NATIVE_MODE:\"full\"}}' > \"$directory/environment.json\"");
    must_sh("truncate fixture inputs", ": > \"$directory/fixture-inputs.jsonl\"");
    must_sh("fixture input records",
        "for path in \"$directory/environment.json\" \"$directory/source.sha256\" \"$directory/source.entries\" "
        "\"$directory/specification.json\" \"$directory/campaign\"; do "
        "digest=$(sha256sum < \"$path\" | cut -d' ' -f1); "
        "jq -cn --arg path \"$path\" --arg digest \"$digest\" '{path:$path,sha256:$digest}' >> \"$directory/fixture-inputs.jsonl\"; "
        "done");
    must_sh("fixture inputs json", "jq -s . \"$directory/fixture-inputs.jsonl\" > \"$directory/fixture-inputs.json\"");
    must_sh("fixture contract",
        "jq -S --slurpfile inputs \"$directory/fixture-inputs.json\" "
        "'{version:1,request,source,harness:.recipe,config,campaign_seconds:60,"
        "inputs:$inputs[0],blocks:%s}' \"$directory/specification.json\" > \"$directory/contract.json\"", blocks);
    char* campaign = cap("sha256sum \"$directory/contract.json\" | cut -d' ' -f1");
    export_env("campaign", campaign);
    free(campaign);
    must_sh("fixture prepared",
        "jq -S --arg campaign \"$campaign\" --arg tree \"$tree\" "
        "'.+{version:1,campaign:$campaign,tree:$tree,preparation_seconds:0}' "
        "\"$directory/environment.json\" > \"$directory/prepared.json\"");
    must_sh("fixture prepared checksums",
        "(cd \"$directory\" && sha256sum contract.json prepared.json source.sha256 source.entries specification.json environment.json) > \"$directory/prepared.sha256\"");
    must_sh("fixture prepared complete", "sha256sum < \"$directory/prepared.sha256\" | cut -d' ' -f1 > \"$directory/prepared.complete\"");
}

static void prepare_tree_test(void)
{
    must_sh("check out fixture", "mkdir -p \"$repo/src/buster/tools/ci\" \"$repo/src\" \"$runner\" \"$artifacts/campaign-prepare-1\"");
    must_sh("copy fixture tools", "cp \"$root/src/buster/tools/ci/campaign-worker.c\" \"$root/src/buster/tools/ci/build-benchmarks.c\" \"$repo/src/buster/tools/ci/\"");
    must_sh("write fixture.c", "printf 'int fixture;\\n' > \"$repo/fixture.c\"");
    must_sh("write source fixture", "printf 'int source_fixture;\\n' > \"$repo/src/fixture.c\"");
    must_sh("init fixture repo", "git -C \"$repo\" -c init.templateDir= init -q");
    must_sh("add fixture files", "git -C \"$repo\" add .");
    must_sh("commit fixture files", "git -C \"$repo\" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm fixture");
    char* sha = cap("git -C \"%s\" rev-parse HEAD", repo);
    if (sha == NULL || strlen(sha) != 40)
    {
        fail_fixture("cannot resolve fixture HEAD");
    }
    export_env("GITHUB_SHA", sha);
    free(sha);
    export_env("GITHUB_REPOSITORY", "buster14a/buster");
    export_env("GITHUB_RUN_ID", "701");
    export_env("GITHUB_RUN_ATTEMPT", "1");
    char runner[4096];
    char environment_path[4096];
    char output_path[4096];
    char cache_path[4096];
    format_text(runner, sizeof(runner), "%s/runner", temporary);
    format_text(environment_path, sizeof(environment_path), "%s/environment", temporary);
    format_text(output_path, sizeof(output_path), "%s/output", temporary);
    format_text(cache_path, sizeof(cache_path), "%s/cache", temporary);
    export_env("RUNNER_TEMP", runner);
    export_env("GITHUB_ENV", environment_path);
    export_env("GITHUB_OUTPUT", output_path);
    export_env("BUSTER_CI_CACHE", cache_path);
    export_env("BUSTER_CAMPAIGN_REQUEST", "fixture-request");
    export_env("BUSTER_CAMPAIGN_PURPOSE", "full");
    export_env("BUSTER_CAMPAIGN_NATIVE_MODE", "full");
    export_env("BUSTER_CAMPAIGN_SELECTOR", "{\"baselines\":\"true\",\"measure\":\"all\"}");
    export_env("MEASURE", "all");
    if (!write_text(environment_path, "") || !write_text(output_path, ""))
    {
        fail_fixture("cannot initialize environment files");
    }
    must_sh("first prepare-tree", "cd \"$repo\" && \"$worker\" prepare-tree");
    char* directory = output_line(getenv("GITHUB_OUTPUT"), "directory=");
    export_env("directory", directory);
    must_sh("tree head matches", "test \"$(git -C \"$directory/tree\" rev-parse HEAD)\" = \"$GITHUB_SHA\"");
    must_sh("prepare true", "grep -qx 'prepare=true' \"$GITHUB_OUTPUT\"");
    must_sh("cloned tree", "test -f \"$directory/tree/fixture.c\"");
    must_sh("unfinished marker", "printf 'unfinished\\n' > \"$directory/tree/incomplete\"");
    must_sh("crash artifacts", "printf '{}\\n' > \"$directory/prepared.json\" && printf '{}\\n' > \"$directory/contract.json\" && mkdir \"$directory/state\"");
    if (!write_text(getenv("GITHUB_OUTPUT"), ""))
    {
        fail_fixture("cannot reset output");
    }
    must_sh("restart prepare-tree", "cd \"$repo\" && \"$worker\" prepare-tree");
    must_sh("incomplete tree replaced", "test ! -e \"$directory/tree/incomplete\"");
    must_sh("old tree retained", "test -n \"$(find \"$directory/preparations\" -name incomplete -type f -print -quit)\"");
    must_sh("prepared removed", "test ! -e \"$directory/prepared.json\"");
    must_sh("state removed", "test ! -e \"$directory/state\"");
    must_sh("old prepared retained", "test -n \"$(find \"$directory/preparations\" -name prepared.json -type f -print -quit)\"");
    int changed_measure = sh("cd \"$repo\" && MEASURE=,link, \"%s\" prepare-tree > /dev/null 2>&1", worker_path);
    if (changed_measure == 0)
    {
        fail_fixture("campaign transport accepted a changed selector");
    }
    int changed_mode = sh("cd \"$repo\" && BUSTER_CAMPAIGN_NATIVE_MODE=smoke \"%s\" prepare-tree > /dev/null 2>&1", worker_path);
    if (changed_mode == 0)
    {
        fail_fixture("campaign transport accepted a different native qualification mode");
    }
    must_sh("native mode full", "jq -e '.native_mode==\"full\"' \"$directory/specification.json\" > /dev/null");
    char tree[4096];
    format_text(tree, sizeof(tree), "%s/tree", directory);
    export_env("tree", tree);
    must_sh("compile campaign tool snapshot",
        "cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -I\"$root/src\" -pthread \"$root/src/buster/tools/ci/campaign.c\" -lm -o \"$tool\"");
    fixture_preparation("[{id:\"machine\",seconds:30,cases:[\"c001\"]}]");
    if (!write_text(getenv("GITHUB_OUTPUT"), ""))
    {
        fail_fixture("cannot reset output");
    }
    must_sh("reuse prepare-tree", "cd \"$repo\" && \"$worker\" prepare-tree");
    must_sh("prepare false", "grep -qx 'prepare=false' \"$GITHUB_OUTPUT\"");
    must_sh("environment mode", "grep -qx 'BUSTER_CAMPAIGN_NATIVE_MODE=full' \"$GITHUB_ENV\"");
    if (!write_text(getenv("GITHUB_OUTPUT"), ""))
    {
        fail_fixture("cannot reset output");
    }
    must_sh("save campaign",
        "cd \"$repo\" && BUSTER_CAMPAIGN_DIRECTORY=\"%s\" BUSTER_CAMPAIGN_HOST=fixture \"$worker\" save", directory);
    must_sh("matrix output",
        "sed -n 's/^matrix=//p' \"$GITHUB_OUTPUT\" | jq -e "
        "'.include == [{\"block\":\"machine\",\"name\":\"Native measurement block (machine)\",\"seconds\":30,\"minutes\":13}]' > /dev/null");
    must_sh("no idle block", "grep -qx 'idle=' \"$GITHUB_OUTPUT\"");
    must_sh("added source", "printf 'int added_source;\\n' > \"$tree/src/added.c\"");
    reject_prepared("an added source file");
    must_sh("remove added source", "rm \"$tree/src/added.c\"");
    must_sh("save original source", "cp \"$tree/src/fixture.c\" \"$temporary/original-source.c\"");
    must_sh("modify source", "printf 'int changed_source;\\n' >> \"$tree/src/fixture.c\"");
    reject_prepared("modified tracked source");
    must_sh("restore source", "cp \"$temporary/original-source.c\" \"$tree/src/fixture.c\"");
    must_sh("symlink source", "rm \"$tree/src/fixture.c\" && ln -s \"$temporary/original-source.c\" \"$tree/src/fixture.c\"");
    reject_prepared("a source file replaced with a symlink");
    must_sh("restore regular source", "rm \"$tree/src/fixture.c\" && cp \"$temporary/original-source.c\" \"$tree/src/fixture.c\"");
    if (!write_text(getenv("GITHUB_OUTPUT"), ""))
    {
        fail_fixture("cannot reset output");
    }
    must_sh("recovered prepare-tree", "cd \"$repo\" && \"$worker\" prepare-tree");
    must_sh("prepare false recovered", "grep -qx 'prepare=false' \"$GITHUB_OUTPUT\"");
    must_sh("accepted init", "\"%s\" init \"$directory/contract.json\" \"$directory/state\" > /dev/null", tool_path);
    must_sh("accepted begin", "\"%s\" begin \"$directory/contract.json\" \"$directory/state\" machine accepted-1 > /dev/null", tool_path);
    must_sh("accepted step", "\"%s\" step \"$directory/contract.json\" \"$directory/state\" machine accepted-1 c001 -- /bin/true", tool_path);
    must_sh("accepted outcomes", "printf '{\"c001\":{\"outcome\":\"success\",\"conclusion\":\"success\"}}\\n' > \"$temporary/prepared-outcomes.json\"");
    must_sh("accepted finish", "\"%s\" finish \"$directory/contract.json\" \"$directory/state\" machine accepted-1 \"$temporary/prepared-outcomes.json\" > /dev/null", tool_path);
    must_sh("save complete receipt", "cp \"$directory/state/blocks/machine/complete.json\" \"$temporary/accepted-complete.json\"");
    must_sh("remove prepared marker", "mv \"$directory/prepared.complete\" \"$temporary/prepared.complete\"");
    reject_prepared("missing preparation marker after accepted evidence");
    must_sh("accepted receipt retained", "cmp \"$temporary/accepted-complete.json\" \"$directory/state/blocks/machine/complete.json\"");
    must_sh("tree fixture retained", "test -f \"$tree/src/fixture.c\"");
    must_sh("restore prepared marker", "mv \"$temporary/prepared.complete\" \"$directory/prepared.complete\"");
    free(directory);
}

static void check_ownership_heading(const char* product)
{
    char command[8192];
    format_text(command, sizeof(command),
        "awk '/^== / { selected = $0 == \"== Check unity fixture ownership without rebuilding\" } selected' "
        "\"$root/src/buster/tools/ci/correctness.tests\" | sed 1d > \"$temporary/ownership-heading.sh\"");
    must_sh("extract ownership heading", "%s", command);
    format_text(command, sizeof(command),
        "BUSTER_PRODUCT=\"%s\" BUSTER_COMPILER=/bin/false bash -e \"$temporary/ownership-heading.sh\" > /dev/null 2>&1",
        product);
    int status = sh("%s", command);
    if (status != 77)
    {
        fail_fixture("ownership heading on %s returned %d", product, status);
    }
}

static void restored_bundle_case(const char* request, bool with_ownership, bool expect_success)
{
    if (!write_text(getenv("GITHUB_OUTPUT"), "") || !write_text(getenv("GITHUB_ENV"), ""))
    {
        fail_fixture("cannot reset campaign environment");
    }
    export_env("BUSTER_CAMPAIGN_REQUEST", request);
    char prepare_log[4096];
    format_text(prepare_log, sizeof(prepare_log), "%s/%s-prepare.log", temporary, request);
    int prepare_status = run_worker_in(repo, prepare_log, "prepare-tree");
    if (prepare_status != 0)
    {
        show_file(prepare_log);
        fail_fixture("bundle fixture prepare-tree failed");
    }
    char* directory = output_line(getenv("GITHUB_OUTPUT"), "directory=");
    if (directory == NULL || directory[0] == 0)
    {
        fail_fixture("bundle fixture has no campaign directory");
    }
    export_env("bundle_dir", directory);
    export_env("bundle_ownership", with_ownership ? "ownership" : "head-ownership");
    must_sh("restored source hashes",
        "(cd \"$bundle_dir/tree\" && sha256sum fixture.c src/fixture.c src/buster/tools/ci/campaign-worker.c src/buster/tools/ci/build-benchmarks.c) > \"$bundle_dir/source.sha256\"");
    must_sh("restored source entries",
        "printf '%%s\\t%%s\\t\\0' d src f src/fixture.c d src/buster d src/buster/tools d src/buster/tools/ci f src/buster/tools/ci/campaign-worker.c f src/buster/tools/ci/build-benchmarks.c | LC_ALL=C sort -z > \"$bundle_dir/source.entries\"");
    must_sh("restored runtime fixture",
        "mkdir -p \"$bundle_dir/bundle-runtime/provenance\" \"$bundle_dir/bundle-runtime/evidence\" && "
        "printf 'runtime fixture\\n' > \"$bundle_dir/bundle-runtime/compiler\" && "
        "printf 'passed\\n' > \"$bundle_dir/bundle-runtime/provenance/$bundle_ownership\" && "
        "printf 'evidence\\n' > \"$bundle_dir/bundle-runtime/evidence/record.tsv\" && "
        "sha256sum \"$bundle_dir/bundle-runtime/compiler\" \"$bundle_dir/bundle-runtime/provenance/$bundle_ownership\" "
        "\"$bundle_dir/bundle-runtime/evidence/record.tsv\" > \"$bundle_dir/bundle-runtime/runtime.sha256\" && "
        "sha256sum < \"$bundle_dir/bundle-runtime/runtime.sha256\" | cut -d' ' -f1 > \"$bundle_dir/runtime.digest\"");
    char* digest = cap("cat \"%s/runtime.digest\"", directory);
    export_env("bundle_digest", digest);
    free(digest);
    must_sh("restored environment",
        "jq -S -n --arg compiler \"$bundle_dir/tree/build/compiler\" --arg builds \"$bundle_dir/bundle-runtime\" --arg digest \"$bundle_digest\" "
        "'{host:\"fixture\",native:\"passed\",environment:{BUSTER_CAMPAIGN_NATIVE_MODE:\"full\",BUSTER_COMPILER:$compiler,BUSTER_BENCHMARK_BUILDS:$builds,BUSTER_BUNDLE_RUNTIME_DIGEST:$digest}}' > \"$bundle_dir/environment.json\"");
    must_sh("restored input records",
        ": > \"$bundle_dir/fixture-inputs.jsonl\" && "
        "for path in \"$bundle_dir/environment.json\" \"$bundle_dir/source.sha256\" \"$bundle_dir/source.entries\" "
        "\"$bundle_dir/specification.json\" \"$bundle_dir/bundle-runtime/runtime.sha256\"; do "
        "digest=$(sha256sum < \"$path\" | cut -d' ' -f1); "
        "jq -cn --arg path \"$path\" --arg digest \"$digest\" '{path:$path,sha256:$digest}' >> \"$bundle_dir/fixture-inputs.jsonl\"; "
        "done");
    must_sh("restored inputs json", "jq -s . \"$bundle_dir/fixture-inputs.jsonl\" > \"$bundle_dir/fixture-inputs.json\"");
    must_sh("restored contract",
        "jq -S --slurpfile inputs \"$bundle_dir/fixture-inputs.json\" "
        "'{version:1,request:.request,source:.source,harness:.recipe,config:.config,campaign_seconds:60,"
        "inputs:$inputs[0],blocks:[{id:\"machine\",seconds:30,cases:[\"c001\"]}]}' "
        "\"$bundle_dir/specification.json\" > \"$bundle_dir/contract.json\"");
    char* campaign = cap("sha256sum \"%s/contract.json\" | cut -d' ' -f1", directory);
    export_env("bundle_campaign", campaign);
    free(campaign);
    must_sh("restored prepared",
        "jq -S --arg campaign \"$bundle_campaign\" --arg tree \"$bundle_dir/tree\" "
        "'.+{version:1,campaign:$campaign,tree:$tree,preparation_seconds:0}' "
        "\"$bundle_dir/environment.json\" > \"$bundle_dir/prepared.json\"");
    must_sh("restored checksums",
        "(cd \"$bundle_dir\" && sha256sum contract.json prepared.json source.sha256 source.entries specification.json environment.json) > \"$bundle_dir/prepared.sha256\"");
    must_sh("restored complete", "sha256sum < \"$bundle_dir/prepared.sha256\" | cut -d' ' -f1 > \"$bundle_dir/prepared.complete\"");
    if (!write_text(getenv("GITHUB_OUTPUT"), "") || !write_text(getenv("GITHUB_ENV"), ""))
    {
        fail_fixture("cannot reset restored campaign outputs");
    }
    char log_path[4096];
    format_text(log_path, sizeof(log_path), "%s/%s-restore.log", temporary, request);
    int status = run_worker_in(repo, log_path, "prepare-tree");
    if (expect_success)
    {
        if (status != 0)
        {
            show_file(log_path);
            fail_fixture("restored bundle preparation was refused");
        }
        must_sh("restored prepare false", "grep -qx 'prepare=false' \"$GITHUB_OUTPUT\"");
        must_sh("restored digest export", "grep -qx \"BUSTER_BUNDLE_RUNTIME_DIGEST=$bundle_digest\" \"$GITHUB_ENV\"");
        must_sh("restored builds export", "grep -qx \"BUSTER_BENCHMARK_BUILDS=$bundle_dir/bundle-runtime\" \"$GITHUB_ENV\"");
        must_sh("restored ownership provenance",
            "test \"$(head -n 1 \"$bundle_dir/bundle-runtime/provenance/ownership\")\" = passed");
        char product[4096];
        format_text(product, sizeof(product), "%s/bundle-runtime", directory);
        check_ownership_heading(product);
        must_sh("restored save", "cd \"$repo\" && BUSTER_CAMPAIGN_DIRECTORY=\"$bundle_dir\" BUSTER_CAMPAIGN_HOST=fixture \"$worker\" save > \"$temporary/restored-save.log\"");
        must_sh("saved ownership evidence",
            "cmp \"$bundle_dir/bundle-runtime/provenance/ownership\" \"$RUNNER_TEMP/campaign-prepare/bundle/head-ownership\" && "
            "test -f \"$RUNNER_TEMP/campaign-prepare/bundle/record.tsv\"");
    }
    else
    {
        if (status == 0)
        {
            fail_fixture("restored bundle without ownership provenance was accepted");
        }
        char* log = read_text(log_path);
        if (log == NULL || strstr(log, "no passed unity fixture ownership provenance") == NULL)
        {
            show_file(log_path);
            free(log);
            fail_fixture("restored bundle refused without its ownership diagnostic");
        }
        free(log);
    }
    free(directory);
}

static void restored_bundle_test(void)
{
    restored_bundle_case("restored-bundle-valid", true, true);
    restored_bundle_case("restored-bundle-missing-ownership", false, false);
}

static void calendar_identity_test(void)
{
    export_env("BUSTER_CAMPAIGN_REQUEST", "");
    export_env("BUSTER_CAMPAIGN_PURPOSE", "backlog");
    char* sha = cap("printf '%%s' \"$GITHUB_SHA\"");
    export_env("BUSTER_CAMPAIGN_SNAPSHOT", sha);
    free(sha);
    export_env("BUSTER_NIGHTLY_REQUEST", "20261130.101.1.admit");
    if (!write_text(getenv("GITHUB_OUTPUT"), ""))
    {
        fail_fixture("cannot reset output");
    }
    must_sh("nightly prepare", "cd \"$repo\" && \"$worker\" prepare-tree");
    char* nightly = output_line(getenv("GITHUB_OUTPUT"), "directory=");
    export_env("nightly", nightly);
    export_env("BUSTER_NIGHTLY_REQUEST", "20261130.102.2.admit");
    export_env("GITHUB_RUN_ID", "702");
    if (!write_text(getenv("GITHUB_OUTPUT"), ""))
    {
        fail_fixture("cannot reset output");
    }
    must_sh("same cycle prepare", "cd \"$repo\" && \"$worker\" prepare-tree");
    char* repeated = output_line(getenv("GITHUB_OUTPUT"), "directory=");
    if (strcmp(nightly, repeated) != 0)
    {
        free(nightly);
        free(repeated);
        fail_fixture("nightly cycle did not reuse directory");
    }
    free(repeated);
    export_env("BUSTER_NIGHTLY_REQUEST", "20261201.103.1.admit");
    if (!write_text(getenv("GITHUB_OUTPUT"), ""))
    {
        fail_fixture("cannot reset output");
    }
    must_sh("new cycle prepare", "cd \"$repo\" && \"$worker\" prepare-tree");
    char* next_cycle = output_line(getenv("GITHUB_OUTPUT"), "directory=");
    if (strcmp(nightly, next_cycle) == 0)
    {
        free(nightly);
        free(next_cycle);
        fail_fixture("new cycle reused directory");
    }
    free(next_cycle);
    free(nightly);
    const char* purposes[] = { "backlog", "snapshot" };
    for (size_t i = 0; i < 2; i += 1)
    {
        const char* purpose = purposes[i];
        export_env("BUSTER_CAMPAIGN_PURPOSE", purpose);
        char* request = NULL;
        if (asprintf(&request, "explicit-nightly-%s", purpose) < 0 || request == NULL)
        {
            fail_fixture("out of memory");
        }
        export_env("BUSTER_CAMPAIGN_REQUEST", request);
        free(request);
        export_env("BUSTER_NIGHTLY_REQUEST", "20261130.201.1.admit");
        if (!write_text(getenv("GITHUB_OUTPUT"), ""))
        {
            fail_fixture("cannot reset output");
        }
        must_sh("explicit nightly prepare", "cd \"$repo\" && \"$worker\" prepare-tree");
        char* explicit = output_line(getenv("GITHUB_OUTPUT"), "directory=");
        export_env("explicit", explicit);
        must_sh("explicit cycle tag", "jq -e '.cycle==\"20261130\"' \"$explicit/specification.json\" > /dev/null");
        export_env("BUSTER_NIGHTLY_REQUEST", "20261130.202.2.admit");
        if (!write_text(getenv("GITHUB_OUTPUT"), ""))
        {
            fail_fixture("cannot reset output");
        }
        must_sh("explicit same cycle prepare", "cd \"$repo\" && \"$worker\" prepare-tree");
        char* explicit_repeated = output_line(getenv("GITHUB_OUTPUT"), "directory=");
        if (strcmp(explicit, explicit_repeated) != 0)
        {
            fail_fixture("explicit %s evidence did not reuse", purpose);
        }
        free(explicit_repeated);
        export_env("BUSTER_NIGHTLY_REQUEST", "20261201.203.1.admit");
        int status = run_worker_in(repo, NULL, "prepare-tree > /dev/null 2>&1");
        if (status == 0)
        {
            fail_fixture("campaign transport reused explicit %s evidence across calendar cycles", purpose);
        }
        must_sh("explicit cycle unchanged", "jq -e '.cycle==\"20261130\"' \"$explicit/specification.json\" > /dev/null");
        free(explicit);
    }
}

// Saves a prepared campaign with three blocks: machine has the case c001, object c002 and c003, and backend c004. SAYS has what the workflow says
// of each, whether it has something to measure, and BEFORE a command to run first.
static void save_idle(const char* name, const char* purpose, const char* const says[4], const char* before)
{
    char path[4096];
    format_text(path, sizeof(path), "%s/%s", temporary, name);
    export_env("directory", path);
    export_env("RUNNER_TEMP", path);
    format_text(path, sizeof(path), "%s/%s/tree", temporary, name);
    export_env("tree", path);
    must_sh("idle tree", "mkdir \"$directory\" && git clone -q \"$repo\" \"$tree\"");
    must_sh("idle specification", "jq -n --arg source \"$GITHUB_SHA\" --arg hash \"$(printf idle | sha256sum | cut -d' ' -f1)\" "
        "'{request:$hash,source:$source,recipe:$hash,config:$hash,native_mode:\"full\"}' > \"$directory/specification.json\"");
    fixture_preparation("[{id:\"machine\",seconds:20,cases:[\"c001\"]},{id:\"object\",seconds:20,cases:[\"c002\",\"c003\"]},{id:\"backend\",seconds:20,cases:[\"c004\"]}]");
    must_sh("idle state", "\"%s\" init \"$directory/contract.json\" \"$directory/state\" > /dev/null", tool_path);
    for (size_t i = 0; i < 4; i += 1)
    {
        char variable[64];
        format_text(variable, sizeof(variable), "BUSTER_CAMPAIGN_CASE_c%03zu", i + 1);
        export_env(variable, says[i]);
    }
    must_sh("before the idle save", "%s", before);
    export_env("BUSTER_CAMPAIGN_PURPOSE", purpose);
    if (!write_text(getenv("GITHUB_OUTPUT"), ""))
    {
        fail_fixture("cannot reset output");
    }
    must_sh("idle save", "cd \"$repo\" && BUSTER_CAMPAIGN_DIRECTORY=\"$directory\" BUSTER_CAMPAIGN_HOST=fixture \"$worker\" save > \"$directory/save.log\"");
}

static void expect_matrices(const char* name, const char* measured, const char* idle)
{
    const char* const matrices[2][3] = { { "matrix", measured, "name" }, { "idle", idle, "idle_name" } };
    for (size_t i = 0; i < 2; i += 1)
    {
        char* names = cap("value=$(sed -n 's/^%s=//p' \"$GITHUB_OUTPUT\"); test -z \"$value\" || jq -r '[.include[] | .block + \" \" + .%s] | join(\",\")' <<EOF\n$value\nEOF\n", matrices[i][0], matrices[i][2]);
        if (strcmp(names, matrices[i][1]) != 0)
        {
            fail_fixture("%s: the %s blocks are '%s'", name, matrices[i][0], names);
        }
        free(names);
    }
}

// Blocks that have nothing to measure are sealed by the preparation, and the collector takes that as their jobs' evidence.
static void idle_blocks_test(void)
{
    static const char all[] = "machine Native measurement block (machine),object Native measurement block (object),backend Native measurement block (backend)";
    static const char* const nothing[4] = { "false", "false", "false", "false" };
    save_idle("idle-some", "backlog", (const char* const[4]){ "false", "false", "true", "true" }, ":");
    expect_matrices("one of three", "object Native measurement block (object),backend Native measurement block (backend)", "machine Native measurement block (machine)");
    must_sh("only that one's evidence", "test \"$(ls \"$RUNNER_TEMP/campaign-idle\")\" = machine && test \"$(ls \"$directory/state/blocks\")\" = machine");
    // Nothing said of the case, or something else than false, and it's measured. So is a block whose first case alone has something to do.
    save_idle("idle-unsaid", "backlog", (const char* const[4]){ "", "true", "false", "False" }, ":");
    expect_matrices("unsaid", all, "");
    // One that can't be sealed, here since its attempt has begun already, has its job on the 9700X, which says why.
    char unsealed[4096];
    format_text(unsealed, sizeof(unsealed), "\"%s\" begin \"$directory/contract.json\" \"$directory/state\" object \"$GITHUB_RUN_ID-$GITHUB_RUN_ATTEMPT\" > /dev/null", tool_path);
    save_idle("idle-unsealed", "backlog", nothing, unsealed);
    expect_matrices("unsealed", "object Native measurement block (object)", "machine Native measurement block (machine),backend Native measurement block (backend)");
    save_idle("idle-snapshot", "snapshot", nothing, ":");
    expect_matrices("a snapshot", all, "");
    must_sh("no evidence for a snapshot", "test ! -e \"$RUNNER_TEMP/campaign-idle\" && test ! -e \"$directory/state/blocks/machine\"");

    save_idle("idle-all", "backlog", nothing, ":");
    expect_matrices("all", "", all);
    must_sh("idle artifacts", "mkdir -p \"$artifacts/campaign-prepare-1\" && cp \"$directory/contract.json\" \"$directory/prepared.json\" \"$directory/environment.json\" "
        "\"$artifacts/campaign-prepare-1/\" && for block in machine object backend; do cp -a \"$RUNNER_TEMP/campaign-idle/$block\" \"$artifacts/campaign-block-$block-1\"; done");
    // Saved again, as by a second attempt of the job: the blocks are complete already, and are sealed no second time.
    if (!write_text(getenv("GITHUB_OUTPUT"), ""))
    {
        fail_fixture("cannot reset output");
    }
    must_sh("a second save", "cd \"$repo\" && GITHUB_RUN_ATTEMPT=2 BUSTER_CAMPAIGN_DIRECTORY=\"$directory\" BUSTER_CAMPAIGN_HOST=fixture \"$worker\" save > \"$directory/save.log\"");
    expect_matrices("all, once more", "", all);
    must_sh("one attempt each", "test \"$(ls \"$directory\"/state/blocks/*/attempts | grep -c -- -1)\" = 3 && ! ls \"$directory\"/state/blocks/*/attempts | grep -q -- -2");
    export_env("BUSTER_CAMPAIGN_ID", getenv("campaign"));
    export_env("BUSTER_CAMPAIGN_IDLE_RESULT", "success");
    if (run_collect("idle-complete") != 0)
    {
        fail_fixture("idle blocks sealed by the preparation aren't complete");
    }
    must_sh("idle report", "jq -e '.complete and .completed_blocks==3 and .required_blocks==3' \"$RUNNER_TEMP/campaign-report/report.json\" > /dev/null");
    export_env("BUSTER_CAMPAIGN_IDLE_RESULT", "failure");
    if (run_collect("idle-failed") == 0)
    {
        fail_fixture("a failed job of an idle block passed");
    }
    export_env("BUSTER_CAMPAIGN_IDLE_RESULT", "success");
    must_sh("drop an idle block", "rm -r \"$artifacts/campaign-block-object-1\"");
    if (run_collect("idle-missing") == 0)
    {
        fail_fixture("an idle block without its evidence passed");
    }
    must_sh("clear the idle artifacts", "rm -r \"$artifacts\" && mkdir -p \"$artifacts/campaign-prepare-1\"");
}

static void collect_fixture_setup(void)
{
    must_sh("identity hash", "printf fixture | sha256sum | cut -d' ' -f1 > \"$temporary/identity.hash\"");
    char* identity = cap("cat \"$temporary/identity.hash\"");
    export_env("identity", identity);
    free(identity);
    must_sh("collect environment", "jq -S -n '{host:\"fixture\",native:\"passed\",environment:{BUSTER_CAMPAIGN_NATIVE_MODE:\"full\"}}' > \"$temporary/environment.json\"");
    must_sh("collect environment digest", "sha256sum < \"$temporary/environment.json\" | cut -d' ' -f1 > \"$temporary/environment.digest\"");
    char* digest = cap("cat \"$temporary/environment.digest\"");
    export_env("digest", digest);
    free(digest);
    must_sh("collect contract",
        "jq -S -n --arg hash \"$identity\" --arg source \"$GITHUB_SHA\" --arg path \"$temporary/environment.json\" --arg digest \"$digest\" "
        "'{version:1,request:$hash,source:$source,harness:$hash,config:$hash,campaign_seconds:60,"
        "inputs:[{path:$path,sha256:$digest}],blocks:[{id:\"machine\",seconds:20,cases:[\"c001\"]},{id:\"object\",seconds:20,cases:[\"c002\"]}]}' "
        "> \"$temporary/contract.json\"");
    char path[4096];
    format_text(path, sizeof(path), "%s/contract.json", temporary);
    char* campaign = cap("sha256sum \"%s\" | cut -d' ' -f1", path);
    export_env("campaign", campaign);
    free(campaign);
    must_sh("collect prepared",
        "jq -S --arg campaign \"$campaign\" --arg tree \"$repo\" "
        "'.+{version:1,campaign:$campaign,tree:$tree,preparation_seconds:0}' "
        "\"$temporary/environment.json\" > \"$temporary/prepared.json\"");
    must_sh("stage preparation artifact",
        "cp \"$temporary/contract.json\" \"$temporary/prepared.json\" \"$temporary/environment.json\" \"$artifacts/campaign-prepare-1/\"");
    must_sh("init collect state", "\"%s\" init \"$temporary/contract.json\" \"$temporary/state\"", tool_path);
}

static void collect_pair_setup(const char* block, const char* case_id)
{
    must_sh("begin pair", "\"%s\" begin \"$temporary/contract.json\" \"$temporary/state\" \"%s\" test-1", tool_path, block);
    if (strcmp(block, "machine") == 0)
    {
        export_env("BUSTER_CAMPAIGN_TREE", repo);
        export_env("BUSTER_CAMPAIGN_DIRECTORY", temporary);
        export_env("BUSTER_CAMPAIGN_TOOL", tool_path);
        export_env("BUSTER_CAMPAIGN_BLOCK", block);
        export_env("BUSTER_CAMPAIGN_ATTEMPT", "test-1");
        export_env("BUSTER_CAMPAIGN_CASE", case_id);
        char temp_path[4096];
        format_text(temp_path, sizeof(temp_path), "%s/step-temp", temporary);
        export_env("BUSTER_CAMPAIGN_TEMP", temp_path);
        must_sh("step temp", "mkdir \"%s\"", temp_path);
        char script_path[4096];
        format_text(script_path, sizeof(script_path), "%s/generated-script", temporary);
        if (!write_text(script_path,
                "test \"$PWD\" = \"$BUSTER_CAMPAIGN_TREE\"\n"
                "test \"$RUNNER_TEMP\" = \"$BUSTER_CAMPAIGN_TEMP\"\n"
                "test \"$BUSTER_EXIT_HELPER\" = 0\n"
                "printf 'complete script body\\n'\n"
                "printf 'BUSTER_MOVE c001 fixture +0.700%%\\n'\n"))
        {
            fail_fixture("cannot write generated script");
        }
        must_sh("run campaign-step fixture",
            "BUSTER_EXIT_HELPER=1 \"$campaign_step\" \"$temporary/generated-script\"");
        must_sh("retained step script", "cmp \"$temporary/generated-script\" \"$BUSTER_CAMPAIGN_TEMP/c001.command.sh\"");
        must_sh("step digest recorded", "grep -q '^BUSTER_CAMPAIGN_SCRIPT [0-9a-f]\\{64\\}$' \"$temporary/state/blocks/machine/attempts/test-1/c001.log\"");
        must_sh("step body", "grep -qx 'complete script body' \"$temporary/state/blocks/machine/attempts/test-1/c001.log\"");
    }
    else
    {
        must_sh("object step", "\"%s\" step \"$temporary/contract.json\" \"$temporary/state\" \"%s\" test-1 \"%s\" -- /bin/true",
            tool_path, block, case_id);
    }
    must_sh("pair outcomes", "jq -n --arg case \"%s\" '{($case):{outcome:\"success\",conclusion:\"success\"}}' > \"$temporary/outcomes.json\"", case_id);
    must_sh("pair finish", "\"%s\" finish \"$temporary/contract.json\" \"$temporary/state\" \"%s\" test-1 \"$temporary/outcomes.json\"",
        tool_path, block);
    char artifact[4096];
    format_text(artifact, sizeof(artifact), "%s/artifacts/campaign-block-%s-1", temporary, block);
    must_sh("artifact state directory", "mkdir -p \"%s/state/blocks\"", artifact);
    must_sh("artifact contract", "cp \"$temporary/contract.json\" \"$temporary/prepared.json\" \"%s/\"", artifact);
    must_sh("artifact block evidence", "cp -a \"$temporary/state/blocks/%s\" \"%s/state/blocks/\"", block, artifact);
    must_sh("artifact job window", "printf '{\"window\":\"open\"}\\n' > \"%s/job.json\"", artifact);
    export_env("artifact", artifact);
}

static void collect_tests(void)
{
    collect_fixture_setup();
    collect_pair_setup("machine", "c001");
    collect_pair_setup("object", "c002");
    export_env("BUSTER_CAMPAIGN_ID", getenv("campaign"));
    export_env("BUSTER_CAMPAIGN_PREPARE_RESULT", "success");
    export_env("BUSTER_CAMPAIGN_BLOCKS_RESULT", "success");
    int status = run_collect("complete");
    if (status != 0)
    {
        char log_path[4096];
        format_text(log_path, sizeof(log_path), "%s/complete.log", temporary);
        show_file(log_path);
        fail_fixture("complete collect failed with %d", status);
    }
    char report[4096];
    char runner[4096];
    format_text(runner, sizeof(runner), "%s/complete", temporary);
    format_text(report, sizeof(report), "%s/campaign-report/report.json", runner);
    must_sh("complete report", "jq -e '.complete and .completed_blocks==2 and .required_blocks==2' \"%s\" > /dev/null", report);
    must_sh("moves output", "grep -qx 'moves=c001:fixture:+0.700%%' \"$GITHUB_OUTPUT\"");

    must_sh("move preparation aside", "mv \"$temporary/artifacts/campaign-prepare-1\" \"$temporary/missing-preparation\"");
    export_env("BUSTER_CAMPAIGN_PREPARE_RESULT", "failure");
    status = run_collect("missing-preparation-result");
    if (status == 0)
    {
        fail_fixture("missing preparation passed");
    }
    format_text(runner, sizeof(runner), "%s/missing-preparation-result", temporary);
    format_text(report, sizeof(report), "%s/campaign-report/report.json", runner);
    must_sh("missing preparation report",
        "jq -e '.status==\"incomplete\" and (.complete|not) and .completed_blocks==0 and .preparation_result==\"failure\" and "
        ".reason==\"missing or ambiguous preparation artifact\"' \"%s\" > /dev/null", report);
    must_sh("restore preparation", "mv \"$temporary/missing-preparation\" \"$temporary/artifacts/campaign-prepare-1\"");
    export_env("BUSTER_CAMPAIGN_PREPARE_RESULT", "success");

    must_sh("remove contract for partial test", "mv \"$temporary/artifacts/campaign-prepare-1/contract.json\" \"$temporary/partial-preparation-contract\"");
    status = run_collect("partial-preparation");
    if (status == 0)
    {
        fail_fixture("partial preparation passed");
    }
    format_text(runner, sizeof(runner), "%s/partial-preparation", temporary);
    format_text(report, sizeof(report), "%s/campaign-report/report.json", runner);
    must_sh("partial preparation report",
        "jq -e '.status==\"incomplete\" and (.complete|not) and .completed_blocks==0 and "
        ".reason==\"unverifiable preparation artifact\"' \"%s\" > /dev/null", report);
    must_sh("restore contract", "mv \"$temporary/partial-preparation-contract\" \"$temporary/artifacts/campaign-prepare-1/contract.json\"");

    must_sh("copy retried object block", "cp -a \"$temporary/artifacts/campaign-block-object-1\" \"$temporary/artifacts/campaign-block-object-2\"");
    export_env("GITHUB_RUN_ATTEMPT", "2");
    status = run_collect("failed-job-rerun");
    if (status != 0)
    {
        char log_path[4096];
        format_text(log_path, sizeof(log_path), "%s/failed-job-rerun.log", temporary);
        show_file(log_path);
        fail_fixture("failed-job-rerun collect failed");
    }
    format_text(runner, sizeof(runner), "%s/failed-job-rerun", temporary);
    format_text(report, sizeof(report), "%s/campaign-report/report.json", runner);
    must_sh("rerun report", "jq -e '.complete and .completed_blocks==2' \"%s\" > /dev/null", report);
    must_sh("remove retried block", "rm -rf \"$temporary/artifacts/campaign-block-object-2\"");

    must_sh("move object block aside", "mv \"$temporary/artifacts/campaign-block-object-1\" \"$temporary/missing-block\"");
    status = run_collect("missing");
    if (status == 0)
    {
        fail_fixture("missing block passed");
    }
    format_text(runner, sizeof(runner), "%s/missing", temporary);
    format_text(report, sizeof(report), "%s/campaign-report/report.json", runner);
    must_sh("missing block report", "jq -e '(.complete|not) and .completed_blocks==1' \"%s\" > /dev/null", report);
    must_sh("restore object block", "mv \"$temporary/missing-block\" \"$temporary/artifacts/campaign-block-object-1\"");

    must_sh("duplicate object block", "cp -a \"$temporary/artifacts/campaign-block-object-1\" \"$temporary/artifacts/campaign-block-object-duplicate\"");
    status = run_collect("duplicate");
    if (status == 0)
    {
        fail_fixture("duplicate block passed");
    }
    must_sh("remove duplicate object block", "rm -rf \"$temporary/artifacts/campaign-block-object-duplicate\"");

    must_sh("tamper raw log", "printf 'tampered\\n' >> \"$temporary/artifacts/campaign-block-object-1/state/blocks/object/attempts/test-1/c002.log\"");
    status = run_collect("tampered");
    if (status == 0)
    {
        fail_fixture("tampered raw log passed");
    }
    must_sh("restore raw log",
        "cp \"$temporary/state/blocks/object/attempts/test-1/c002.log\" "
        "\"$temporary/artifacts/campaign-block-object-1/state/blocks/object/attempts/test-1/c002.log\"");

    export_env("BUSTER_CAMPAIGN_BLOCKS_RESULT", "failure");
    must_sh("close window", "printf '{\"window\":\"closed\"}\\n' > \"$temporary/artifacts/campaign-block-object-1/job.json\"");
    status = run_collect("closed");
    if (status == 0)
    {
        fail_fixture("closed window passed");
    }
    must_sh("window output", "grep -qx window=closed \"$GITHUB_OUTPUT\"");
    export_env("BUSTER_CAMPAIGN_BLOCKS_RESULT", "success");

    char* other = cap("printf other-contract | sha256sum | cut -d' ' -f1");
    export_env("BUSTER_CAMPAIGN_ID", other);
    free(other);
    status = run_collect("identity");
    if (status == 0)
    {
        fail_fixture("wrong requested campaign passed");
    }
    printf("Campaign transport: native mode, source closure, preparation restart/reuse, protected accepted evidence, restored bundle ownership, calendar identity, moves, complete/partial/tampered artifact and childless publication fixtures passed.\n");
}

int main(void)
{
    if (getcwd(root, sizeof(root)) == NULL)
    {
        return 1;
    }
    char template[] = "/tmp/campaign-transport.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        return 1;
    }
    format_text(temporary, sizeof(temporary), "%s", template);
    atexit(cleanup_fixture);
    format_text(repo, sizeof(repo), "%s/repo", temporary);
    format_text(worker_path, sizeof(worker_path), "%s/campaign-worker", temporary);
    format_text(tool_path, sizeof(tool_path), "%s/campaign", temporary);
    export_env("root", root);
    export_env("temporary", temporary);
    export_env("repo", repo);
    export_env("worker", worker_path);
    export_env("tool", tool_path);
    char campaign_step_path[4096];
    format_text(campaign_step_path, sizeof(campaign_step_path), "%s/campaign-step", temporary);
    export_env("campaign_step", campaign_step_path);
    char runner_env[4096];
    char artifacts_env[4096];
    format_text(runner_env, sizeof(runner_env), "%s/runner", temporary);
    format_text(artifacts_env, sizeof(artifacts_env), "%s/artifacts", temporary);
    export_env("runner", runner_env);
    export_env("artifacts", artifacts_env);
    export_env("GIT_CONFIG_GLOBAL", "/dev/null");
    export_env("GIT_CONFIG_NOSYSTEM", "1");
    must_sh("compile worker",
        "cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \"$root/src/buster/tools/ci/campaign-worker.c\" -o \"$worker\"");
    must_sh("compile campaign step",
        "cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \"$root/src/buster/tools/ci/campaign-step.c\" -o \"$campaign_step\"");
    must_sh("compile publication fixture",
        "cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \"$root/src/tests/tools/ci/campaign-publication.c\" -o \"$temporary/campaign-publication\"");
    must_sh("run publication fixture", "\"$temporary/campaign-publication\"");
    prepare_tree_test();
    restored_bundle_test();
    calendar_identity_test();
    idle_blocks_test();
    collect_tests();
    return 0;
}
