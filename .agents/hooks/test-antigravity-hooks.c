// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Fixtures for Antigravity's .agents/hooks.json and scripts (.agents/hooks/session-start.sh,
// .agents/hooks/pre-tool-guard.sh and .agents/hooks/session-stop.sh), with no network and no real daemon.
// Runs in isolated temporary directories and checks JSON contracts, PreToolUse deny/allow decisions
// (always exit 0 so Antigravity never fails open on a deny), non-disposable no-ops, and simulated
// Antigravity cloud VM bootstrap and memory sync. CI tooling, with no vector path.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_HOOK_OUT_CAP 8192

typedef struct HookResult HookResult;
struct HookResult
{
    int exit_code;
    char output[BUSTER_HOOK_OUT_CAP];
};

static char work_dir[PATH_MAX];
static char repo_root[PATH_MAX];
static int failure_count;
static int case_count;

static void die_fixture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("test-antigravity-hooks: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void record_failure(const char* name, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "FAIL: %s: ", name);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    failure_count += 1;
}

static void format_buf(char* out, size_t cap, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int written = vsnprintf(out, cap, format, arguments);
    va_end(arguments);
    if (written < 0 || (size_t)written >= cap)
    {
        die_fixture("formatted string exceeded capacity");
    }
}

static int unlink_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    int removed = remove(path);
    return (removed == 0 || errno == ENOENT) ? 0 : -1;
}

static void cleanup_work(void)
{
    if (work_dir[0] != 0)
    {
        (void)nftw(work_dir, unlink_entry, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static void write_file(const char* path, const char* content, mode_t mode)
{
    FILE* file = fopen(path, "wb");
    if (file == NULL)
    {
        die_fixture("cannot open %s: %s", path, strerror(errno));
    }
    size_t length = strlen(content);
    if (length != 0 && fwrite(content, 1, length, file) != length)
    {
        fclose(file);
        die_fixture("short write on %s", path);
    }
    if (fclose(file) != 0)
    {
        die_fixture("close failed on %s", path);
    }
    if (chmod(path, mode) != 0)
    {
        die_fixture("chmod failed on %s: %s", path, strerror(errno));
    }
}

static bool read_file_text(const char* path, char* out, size_t cap)
{
    FILE* file = fopen(path, "rb");
    bool ok = false;
    out[0] = 0;
    if (file != NULL)
    {
        size_t read_bytes = fread(out, 1, cap - 1, file);
        out[read_bytes] = 0;
        ok = !ferror(file);
        fclose(file);
    }
    return ok;
}

static void make_dir(const char* path)
{
    if (mkdir(path, 0755) != 0 && errno != EEXIST)
    {
        die_fixture("mkdir %s failed: %s", path, strerror(errno));
    }
}

static bool path_exists(const char* path)
{
    struct stat info;
    return lstat(path, &info) == 0;
}

static HookResult run_script(const char* script, const char* stdin_text, const char* const* extra_env)
{
    HookResult result = { .exit_code = -1 };
    int in_pipe[2] = { -1, -1 };
    int out_pipe[2] = { -1, -1 };
    if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0)
    {
        die_fixture("pipe failed: %s", strerror(errno));
    }
    pid_t pid = fork();
    if (pid < 0)
    {
        die_fixture("fork failed: %s", strerror(errno));
    }
    if (pid == 0)
    {
        close(in_pipe[1]);
        close(out_pipe[0]);
        if (dup2(in_pipe[0], STDIN_FILENO) < 0 || dup2(out_pipe[1], STDOUT_FILENO) < 0)
        {
            _exit(126);
        }
        close(in_pipe[0]);
        close(out_pipe[1]);
        for (size_t i = 0; extra_env != NULL && extra_env[i] != NULL; i += 1)
        {
            const char* entry = extra_env[i];
            const char* eq = strchr(entry, '=');
            if (eq != NULL)
            {
                char key[128];
                size_t key_len = (size_t)(eq - entry);
                if (key_len < sizeof(key))
                {
                    memcpy(key, entry, key_len);
                    key[key_len] = 0;
                    setenv(key, eq + 1, 1);
                }
            }
            else
            {
                unsetenv(entry);
            }
        }
        execl("/bin/bash", "bash", script, (char*)NULL);
        _exit(127);
    }
    close(in_pipe[0]);
    close(out_pipe[1]);
    size_t in_len = strlen(stdin_text);
    size_t sent = 0;
    while (sent < in_len)
    {
        ssize_t n = write(in_pipe[1], stdin_text + sent, in_len - sent);
        if (n <= 0)
        {
            break;
        }
        sent += (size_t)n;
    }
    close(in_pipe[1]);
    size_t total = 0;
    while (total + 1 < sizeof(result.output))
    {
        ssize_t n = read(out_pipe[0], result.output + total, sizeof(result.output) - 1 - total);
        if (n <= 0)
        {
            break;
        }
        total += (size_t)n;
    }
    result.output[total] = 0;
    close(out_pipe[0]);
    int status = 0;
    if (waitpid(pid, &status, 0) > 0 && WIFEXITED(status))
    {
        result.exit_code = WEXITSTATUS(status);
    }
    return result;
}

static void check_hooks_manifest(void)
{
    case_count += 1;
    char hooks_json[PATH_MAX];
    char start_script[PATH_MAX];
    char guard_script[PATH_MAX];
    char stop_script[PATH_MAX];
    char manifest[BUSTER_HOOK_OUT_CAP];
    format_buf(hooks_json, sizeof(hooks_json), "%s/.agents/hooks.json", repo_root);
    format_buf(start_script, sizeof(start_script), "%s/.agents/hooks/session-start.sh", repo_root);
    format_buf(guard_script, sizeof(guard_script), "%s/.agents/hooks/pre-tool-guard.sh", repo_root);
    format_buf(stop_script, sizeof(stop_script), "%s/.agents/hooks/session-stop.sh", repo_root);
    bool ok = read_file_text(hooks_json, manifest, sizeof(manifest));
    ok = ok && strstr(manifest, "\"SessionStart\"") != NULL;
    ok = ok && strstr(manifest, "\"PreToolUse\"") != NULL;
    ok = ok && strstr(manifest, "\"Stop\"") != NULL;
    ok = ok && strstr(manifest, "./hooks/session-start.sh") != NULL;
    ok = ok && strstr(manifest, "./hooks/pre-tool-guard.sh") != NULL;
    ok = ok && strstr(manifest, "./hooks/session-stop.sh") != NULL;
    ok = ok && access(start_script, X_OK) == 0;
    ok = ok && access(guard_script, X_OK) == 0;
    ok = ok && access(stop_script, X_OK) == 0;
    if (!ok)
    {
        record_failure("hooks-manifest", ".agents/hooks.json or executable hook scripts missing");
    }
}

static void check_pre_tool_guard(const char* agy_marker, const char* missing_marker)
{
    static const struct
    {
        const char* name;
        const char* command;
        bool in_agy;
        bool has_gh_token;
        bool expect_deny;
    } cases[] = {
        { "allow-git-status", "git status -sb", true, true, false },
        { "deny-no-verify", "git commit --no-verify -m test", false, false, true },
        { "deny-no-verify-chained", "git add a && git commit -m x --no-verify", false, false, true },
        { "allow-no-verify-in-echo", "git status && echo --no-verify", false, false, false },
        { "deny-force-push-main", "git push --force origin HEAD:main", false, false, true },
        { "deny-force-push-main-reversed", "git push origin main -f", false, false, true },
        { "deny-plus-push-main", "git push origin +HEAD:main", false, false, true },
        { "allow-force-push-feature", "git push --force origin agy/topic", false, false, false },
        { "deny-bare-gh-in-agy", "gh pr list -R buster14a/buster", true, true, true },
        { "allow-env-u-gh-in-agy", "env -u GH_TOKEN gh pr list -R buster14a/buster", true, true, false },
        { "allow-cleared-gh-token-in-agy", "GH_TOKEN= gh pr list", true, true, false },
        { "allow-echo-mentioning-gh", "echo gh pr list", true, true, false },
        { "allow-bare-gh-outside-agy", "gh pr list -R buster14a/buster", false, true, false },
        { "deny-benchpress-build-unlocked", "tailscale ssh david@benchpress './build.sh --config Release'", true, true, true },
        { "allow-benchpress-exclusive", "tailscale ssh david@benchpress 'EXCLUSIVE_OWNER=agy ~/buster-fast-bench/exclusive.sh ./build.sh --config Release'", true, true, false },
        { "allow-benchpress-sweep", "tailscale ssh david@benchpress 'build/wf_bench --sweep report /tmp/s'", true, true, false },
        { "allow-benchpress-owner-check", "tailscale ssh david@benchpress 'cat /var/lib/buster-9700x/owner'", true, true, false },
    };

    char guard_script[PATH_MAX];
    char marker_env[PATH_MAX + 32];
    format_buf(guard_script, sizeof(guard_script), "%s/.agents/hooks/pre-tool-guard.sh", repo_root);

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        case_count += 1;
        char payload[2048];
        format_buf(payload, sizeof(payload), "{\"toolCall\":{\"name\":\"run_command\",\"args\":{\"CommandLine\":\"%s\"}}}", cases[i].command);
        format_buf(marker_env, sizeof(marker_env), "BUSTER_AGY_MARKER=%s", cases[i].in_agy ? agy_marker : missing_marker);
        const char* env_list[] = {
            marker_env,
            cases[i].has_gh_token ? "GH_TOKEN=standin-token" : "GH_TOKEN",
            NULL,
        };
        HookResult res = run_script(guard_script, payload, env_list);
        const char* expected = cases[i].expect_deny ? "\"decision\":\"deny\"" : "\"decision\":\"allow\"";
        if (res.exit_code != 0 || strstr(res.output, expected) == NULL)
        {
            record_failure(cases[i].name, "exit=%d output=%s expected=%s", res.exit_code, res.output, expected);
        }
    }
}

static void check_session_start_and_stop(const char* agy_marker, const char* missing_marker)
{
    char fake_parent[PATH_MAX];
    char fake_repo[PATH_MAX];
    char fake_hooks_dir[PATH_MAX];
    char fake_start[PATH_MAX];
    char fake_memory[PATH_MAX];
    char fake_memory_bin[PATH_MAX];
    char fake_memory_exe[PATH_MAX];
    char fake_home[PATH_MAX];
    char fake_ts[PATH_MAX];
    char fake_ts_bin[PATH_MAX];
    char fake_tsd_bin[PATH_MAX];
    char fake_log_dir[PATH_MAX];
    char fake_sync_log[PATH_MAX];
    char ts_calls[PATH_MAX];
    char stop_script[PATH_MAX];
    char src_start[PATH_MAX];
    char start_bytes[BUSTER_HOOK_OUT_CAP];

    format_buf(fake_parent, sizeof(fake_parent), "%s/workspace", work_dir);
    format_buf(fake_repo, sizeof(fake_repo), "%s/buster", fake_parent);
    format_buf(fake_hooks_dir, sizeof(fake_hooks_dir), "%s/.agents/hooks", fake_repo);
    format_buf(fake_start, sizeof(fake_start), "%s/session-start.sh", fake_hooks_dir);
    format_buf(fake_memory, sizeof(fake_memory), "%s/llm-memory", fake_parent);
    format_buf(fake_memory_bin, sizeof(fake_memory_bin), "%s/bin", fake_memory);
    format_buf(fake_memory_exe, sizeof(fake_memory_exe), "%s/llm-memory", fake_memory_bin);
    format_buf(fake_home, sizeof(fake_home), "%s/home", work_dir);
    format_buf(fake_ts, sizeof(fake_ts), "%s/ts", fake_home);
    format_buf(fake_ts_bin, sizeof(fake_ts_bin), "%s/tailscale", fake_ts);
    format_buf(fake_tsd_bin, sizeof(fake_tsd_bin), "%s/tailscaled", fake_ts);
    format_buf(fake_log_dir, sizeof(fake_log_dir), "%s/logs", work_dir);
    format_buf(fake_sync_log, sizeof(fake_sync_log), "%s/sync-calls.txt", work_dir);
    format_buf(ts_calls, sizeof(ts_calls), "%s/ts-calls.txt", work_dir);
    format_buf(stop_script, sizeof(stop_script), "%s/.agents/hooks/session-stop.sh", repo_root);
    format_buf(src_start, sizeof(src_start), "%s/.agents/hooks/session-start.sh", repo_root);

    make_dir(fake_parent);
    make_dir(fake_repo);
    char fake_agents[PATH_MAX];
    format_buf(fake_agents, sizeof(fake_agents), "%s/.agents", fake_repo);
    make_dir(fake_agents);
    make_dir(fake_hooks_dir);
    make_dir(fake_memory);
    make_dir(fake_memory_bin);
    make_dir(fake_home);
    make_dir(fake_ts);
    make_dir(fake_log_dir);

    if (!read_file_text(src_start, start_bytes, sizeof(start_bytes)))
    {
        die_fixture("could not read %s", src_start);
    }
    write_file(fake_start, start_bytes, 0755);

    // Initialize sibling fake llm-memory as a real Git repository.
    char git_init_cmd[PATH_MAX * 2];
    format_buf(git_init_cmd, sizeof(git_init_cmd),
               "git -C '%s' init -q && git -C '%s' config user.name Test && git -C '%s' config user.email test@example.com && touch '%s/README' && git -C '%s' add README && git -C '%s' commit -q -m init",
               fake_memory, fake_memory, fake_memory, fake_memory, fake_memory, fake_memory);
    if (system(git_init_cmd) != 0)
    {
        die_fixture("git init fake llm-memory failed");
    }

    char sync_stub[PATH_MAX + 128];
    format_buf(sync_stub, sizeof(sync_stub),
               "#!/bin/sh\nprintf 'cmd=%%s gh=%%s\\n' \"$1\" \"${GH_TOKEN:-unset}\" >> '%s'\n",
               fake_sync_log);
    write_file(fake_memory_exe, sync_stub, 0755);

    char tsd_stub[PATH_MAX + 256];
    format_buf(tsd_stub, sizeof(tsd_stub),
               "#!/bin/sh\nprintf 'tailscaled %%s\\n' \"$*\" >> '%s'\nexit 0\n",
               ts_calls);
    write_file(fake_tsd_bin, tsd_stub, 0755);

    char ts_stub[PATH_MAX + 256];
    format_buf(ts_stub, sizeof(ts_stub),
               "#!/bin/sh\nprintf 'tailscale %%s\\n' \"$*\" >> '%s'\nfor a in \"$@\"; do [ \"$a\" = status ] && exit 1; done\nexit 0\n",
               ts_calls);
    write_file(fake_ts_bin, ts_stub, 0755);

    char env_marker[PATH_MAX + 32];
    char env_home[PATH_MAX + 32];
    char env_ts[PATH_MAX + 32];
    char env_logs[PATH_MAX + 32];
    char mem_link[PATH_MAX];
    format_buf(env_home, sizeof(env_home), "BUSTER_LLM_MEMORY_HOME=%s", fake_home);
    format_buf(env_ts, sizeof(env_ts), "BUSTER_AGY_TS_DIR=%s", fake_ts);
    format_buf(env_logs, sizeof(env_logs), "BUSTER_AGY_LOG_DIR=%s", fake_log_dir);
    format_buf(mem_link, sizeof(mem_link), "%s/llm-memory", fake_home);

    // Case 1: session-start outside AGY cloud VM does nothing and emits {}.
    case_count += 1;
    format_buf(env_marker, sizeof(env_marker), "BUSTER_AGY_MARKER=%s", missing_marker);
    const char* env_outside[] = {
        env_marker,
        env_home,
        env_ts,
        env_logs,
        "TS_AUTHKEY=fake-key",
        "BUSTER_AGY_FOREGROUND=1",
        NULL,
    };
    HookResult res_out = run_script(fake_start, "{}", env_outside);
    if (res_out.exit_code != 0 || strstr(res_out.output, "{}") == NULL || path_exists(mem_link) || path_exists(ts_calls))
    {
        record_failure("session-start-outside-agy", "exit=%d output=%s mem_link=%d ts_calls=%d",
                       res_out.exit_code, res_out.output, path_exists(mem_link), path_exists(ts_calls));
    }

    // Case 2: session-start inside AGY cloud VM links llm-memory, starts userspace tailscaled with --state=mem:, emits injectSteps.
    case_count += 1;
    format_buf(env_marker, sizeof(env_marker), "BUSTER_AGY_MARKER=%s", agy_marker);
    const char* env_inside[] = {
        env_marker,
        env_home,
        env_ts,
        env_logs,
        "TS_AUTHKEY=fake-key",
        "BUSTER_AGY_FOREGROUND=1",
        NULL,
    };
    HookResult res_in = run_script(fake_start, "{}", env_inside);
    char ts_log[BUSTER_HOOK_OUT_CAP];
    bool ts_ok = read_file_text(ts_calls, ts_log, sizeof(ts_log)) &&
                 strstr(ts_log, "--tun=userspace-networking") != NULL &&
                 strstr(ts_log, "--state=mem:") != NULL &&
                 strstr(ts_log, "up --authkey=fake-key --ssh=false") != NULL;
    if (res_in.exit_code != 0 || strstr(res_in.output, "\"injectSteps\"") == NULL || !path_exists(mem_link) || !ts_ok)
    {
        record_failure("session-start-inside-agy", "exit=%d output=%s mem_link=%d ts_log=%s",
                       res_in.exit_code, res_in.output, path_exists(mem_link), ts_log);
    }

    // Case 3: session-stop inside AGY VM without llm-memory.branch does NOT run sync.
    case_count += 1;
    const char* env_stop_no_branch[] = {
        env_marker,
        env_home,
        "GH_TOKEN=standin-token",
        "BUSTER_AGY_FOREGROUND=1",
        NULL,
    };
    HookResult res_stop1 = run_script(stop_script, "{}", env_stop_no_branch);
    if (res_stop1.exit_code != 0 || strstr(res_stop1.output, "\"decision\":\"allow\"") == NULL || path_exists(fake_sync_log))
    {
        record_failure("session-stop-without-branch", "exit=%d output=%s synced=%d",
                       res_stop1.exit_code, res_stop1.output, path_exists(fake_sync_log));
    }

    // Case 4: session-stop inside AGY VM with llm-memory.branch set runs sync with GH_TOKEN unset.
    case_count += 1;
    char set_branch_cmd[PATH_MAX + 128];
    format_buf(set_branch_cmd, sizeof(set_branch_cmd), "git -C '%s' config llm-memory.branch agy/test-branch", fake_memory);
    if (system(set_branch_cmd) != 0)
    {
        die_fixture("git config llm-memory.branch failed");
    }
    HookResult res_stop2 = run_script(stop_script, "{}", env_stop_no_branch);
    char sync_text[BUSTER_HOOK_OUT_CAP];
    bool synced = read_file_text(fake_sync_log, sync_text, sizeof(sync_text)) &&
                  strstr(sync_text, "cmd=sync gh=unset") != NULL;
    if (res_stop2.exit_code != 0 || strstr(res_stop2.output, "\"decision\":\"allow\"") == NULL || !synced)
    {
        record_failure("session-stop-with-branch", "exit=%d output=%s sync_text=%s",
                       res_stop2.exit_code, res_stop2.output, sync_text);
    }
}

int main(void)
{
    if (getcwd(repo_root, sizeof(repo_root)) == NULL)
    {
        die_fixture("getcwd failed: %s", strerror(errno));
    }
    format_buf(work_dir, sizeof(work_dir), "/tmp/test-agy-hooks.XXXXXX");
    if (mkdtemp(work_dir) == NULL)
    {
        die_fixture("mkdtemp failed: %s", strerror(errno));
    }
    atexit(cleanup_work);

    char agy_marker[PATH_MAX];
    char missing_marker[PATH_MAX];
    format_buf(agy_marker, sizeof(agy_marker), "%s/opt-antigravity", work_dir);
    format_buf(missing_marker, sizeof(missing_marker), "%s/no-antigravity", work_dir);
    make_dir(agy_marker);

    check_hooks_manifest();
    check_pre_tool_guard(agy_marker, missing_marker);
    check_session_start_and_stop(agy_marker, missing_marker);

    if (failure_count == 0)
    {
        printf("test-antigravity-hooks: %d checks passed\n", case_count);
    }
    return failure_count == 0 ? 0 : 1;
}
