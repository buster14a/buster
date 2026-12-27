// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Fixtures for Antigravity's .agents/hooks.json, lifecycle hooks (.agents/hooks/session-start.sh,
// .agents/hooks/pre-tool-guard.sh, .agents/hooks/session-stop.sh) and helper scripts
// (.agents/skills/agy-github-ops/scripts/api-push.sh, api-post.sh, and
// .agents/skills/triage-decision/scripts/score-decisions.sh).
// Runs in isolated temporary directories with no network and stand-in curl/tailscale/llm-memory
// tools on PATH. CI tooling, with no vector path.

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

#define BUSTER_HOOK_OUT_CAP 16384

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

static HookResult run_shell(const char* cwd, const char* shell_cmd, const char* stdin_text, const char* const* extra_env)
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
        if (dup2(in_pipe[0], STDIN_FILENO) < 0 || dup2(out_pipe[1], STDOUT_FILENO) < 0 || dup2(out_pipe[1], STDERR_FILENO) < 0)
        {
            _exit(126);
        }
        close(in_pipe[0]);
        close(out_pipe[1]);
        if (cwd != NULL && chdir(cwd) != 0)
        {
            _exit(125);
        }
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
        execl("/bin/bash", "bash", "-c", shell_cmd, (char*)NULL);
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

static void trim_trailing_newline(char* text)
{
    size_t len = strlen(text);
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r'))
    {
        text[len - 1] = 0;
        len -= 1;
    }
}

// Parse .agents/hooks.json with jq and execute each declared command from .agents/ as cwd,
// matching Antigravity's actual hook runtime contract.
static void check_hooks_manifest_and_cwd(const char* missing_marker)
{
    char agents_dir[PATH_MAX];
    char marker_env[PATH_MAX + 32];
    format_buf(agents_dir, sizeof(agents_dir), "%s/.agents", repo_root);
    format_buf(marker_env, sizeof(marker_env), "BUSTER_AGY_MARKER=%s", missing_marker);
    const char* env_out[] = {
        marker_env,
        "GH_TOKEN",
        NULL,
    };

    case_count += 1;
    HookResult start_cmd = run_shell(agents_dir, "jq -er '.[\"buster-session\"].SessionStart[0].command' hooks.json", "", NULL);
    trim_trailing_newline(start_cmd.output);
    HookResult start_run = start_cmd.exit_code == 0 ? run_shell(agents_dir, start_cmd.output, "{\"hookEventName\":\"SessionStart\"}", env_out) : start_cmd;
    if (start_cmd.exit_code != 0 || start_run.exit_code != 0 || strstr(start_run.output, "{}") == NULL)
    {
        record_failure("hooks-json-session-start-cwd", "cmd=%s exit=%d out=%s", start_cmd.output, start_run.exit_code, start_run.output);
    }

    case_count += 1;
    HookResult guard_cmd = run_shell(agents_dir, "jq -er '.[\"buster-safety-guards\"].PreToolUse[0].hooks[0].command' hooks.json", "", NULL);
    trim_trailing_newline(guard_cmd.output);
    HookResult guard_run = guard_cmd.exit_code == 0
                               ? run_shell(agents_dir, guard_cmd.output,
                                           "{\"hookEventName\":\"PreToolUse\",\"toolCall\":{\"name\":\"run_command\",\"args\":{\"CommandLine\":\"git commit --no-verify -m x\"}}}",
                                           env_out)
                               : guard_cmd;
    if (guard_cmd.exit_code != 0 || guard_run.exit_code != 0 || strstr(guard_run.output, "\"decision\":\"deny\"") == NULL)
    {
        record_failure("hooks-json-pre-tool-cwd", "cmd=%s exit=%d out=%s", guard_cmd.output, guard_run.exit_code, guard_run.output);
    }

    case_count += 1;
    HookResult stop_cmd = run_shell(agents_dir, "jq -er '.[\"buster-session\"].Stop[0].command' hooks.json", "", NULL);
    trim_trailing_newline(stop_cmd.output);
    HookResult stop_run = stop_cmd.exit_code == 0 ? run_shell(agents_dir, stop_cmd.output, "{\"hookEventName\":\"Stop\"}", env_out) : stop_cmd;
    if (stop_cmd.exit_code != 0 || stop_run.exit_code != 0 || strstr(stop_run.output, "\"decision\":\"allow\"") == NULL)
    {
        record_failure("hooks-json-stop-cwd", "cmd=%s exit=%d out=%s", stop_cmd.output, stop_run.exit_code, stop_run.output);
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
        { "deny-benchpress-quoted-cd-and-build", "tailscale ssh david@benchpress 'cd ~/buster-fast-bench/x && ./build.sh --config Release'", true, true, true },
        { "deny-benchpress-socket-quoted-semicolon-perf", "tailscale --socket=$HOME/ts/tailscaled.sock ssh david@benchpress \\\"cd dir; perf stat -r 5 ./prog\\\"", true, true, true },
        { "deny-benchpress-short-host-quoted-cd", "ssh benchpress 'cd ~/work && ./build.sh'", true, true, true },
        { "allow-benchpress-quoted-cd-exclusive", "tailscale ssh david@benchpress 'cd ~/work && EXCLUSIVE_OWNER=agy ~/buster-fast-bench/exclusive.sh ./build.sh --config Release'", true, true, false },
        { "allow-benchpress-sweep", "tailscale ssh david@benchpress 'build/wf_bench --sweep report /tmp/s'", true, true, false },
        { "allow-benchpress-owner-check", "ssh benchpress 'cat /var/lib/buster-9700x/owner'", true, true, false },
    };

    char agents_dir[PATH_MAX];
    char marker_env[PATH_MAX + 32];
    format_buf(agents_dir, sizeof(agents_dir), "%s/.agents", repo_root);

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
        HookResult res = run_shell(agents_dir, "./hooks/pre-tool-guard.sh", payload, env_list);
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
    char fake_agents[PATH_MAX];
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
    char src_start[PATH_MAX];
    char agents_dir[PATH_MAX];
    char start_bytes[BUSTER_HOOK_OUT_CAP];

    format_buf(fake_parent, sizeof(fake_parent), "%s/workspace", work_dir);
    format_buf(fake_repo, sizeof(fake_repo), "%s/buster", fake_parent);
    format_buf(fake_agents, sizeof(fake_agents), "%s/.agents", fake_repo);
    format_buf(fake_hooks_dir, sizeof(fake_hooks_dir), "%s/hooks", fake_agents);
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
    format_buf(src_start, sizeof(src_start), "%s/.agents/hooks/session-start.sh", repo_root);
    format_buf(agents_dir, sizeof(agents_dir), "%s/.agents", repo_root);

    make_dir(fake_parent);
    make_dir(fake_repo);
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
    HookResult res_out = run_shell(fake_agents, "./hooks/session-start.sh", "{}", env_outside);
    if (res_out.exit_code != 0 || strstr(res_out.output, "{}") == NULL || path_exists(mem_link) || path_exists(ts_calls))
    {
        record_failure("session-start-outside-agy", "exit=%d output=%s mem_link=%d ts_calls=%d",
                       res_out.exit_code, res_out.output, path_exists(mem_link), path_exists(ts_calls));
    }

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
    HookResult res_in = run_shell(fake_agents, "./hooks/session-start.sh", "{}", env_inside);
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

    case_count += 1;
    const char* env_stop[] = {
        env_marker,
        env_home,
        "GH_TOKEN=standin-token",
        "BUSTER_AGY_FOREGROUND=1",
        NULL,
    };
    HookResult res_stop1 = run_shell(agents_dir, "./hooks/session-stop.sh", "{}", env_stop);
    if (res_stop1.exit_code != 0 || strstr(res_stop1.output, "\"decision\":\"allow\"") == NULL || path_exists(fake_sync_log))
    {
        record_failure("session-stop-without-branch", "exit=%d output=%s synced=%d",
                       res_stop1.exit_code, res_stop1.output, path_exists(fake_sync_log));
    }

    case_count += 1;
    char set_branch_cmd[PATH_MAX + 128];
    format_buf(set_branch_cmd, sizeof(set_branch_cmd), "git -C '%s' config llm-memory.branch agy/test-branch", fake_memory);
    if (system(set_branch_cmd) != 0)
    {
        die_fixture("git config llm-memory.branch failed");
    }
    HookResult res_stop2 = run_shell(agents_dir, "./hooks/session-stop.sh", "{}", env_stop);
    char sync_text[BUSTER_HOOK_OUT_CAP];
    bool synced = read_file_text(fake_sync_log, sync_text, sizeof(sync_text)) &&
                  strstr(sync_text, "cmd=sync gh=unset") != NULL;
    if (res_stop2.exit_code != 0 || strstr(res_stop2.output, "\"decision\":\"allow\"") == NULL || !synced)
    {
        record_failure("session-stop-with-branch", "exit=%d output=%s sync_text=%s",
                       res_stop2.exit_code, res_stop2.output, sync_text);
    }
}

// Exercise api-push.sh against a real bare repository and a stand-in curl implementing GitHub's Git Data API:
// verifies non-ancestor rejection, merge rejection, blind --force rejection, --force-with-lease mismatch,
// dirty-worktree non-destruction, mismatched-origin skip, concurrent-push detection, and clean sync.
static void check_api_push_helper(void)
{
    char test_root[PATH_MAX];
    char mock_bin[PATH_MAX];
    char mock_curl[PATH_MAX];
    char bare_owner[PATH_MAX];
    char bare_repo[PATH_MAX];
    char clone_dir[PATH_MAX];
    char api_log[PATH_MAX];
    char push_script[PATH_MAX];
    char path_env[PATH_MAX * 2];

    format_buf(test_root, sizeof(test_root), "%s/api-push", work_dir);
    format_buf(mock_bin, sizeof(mock_bin), "%s/bin", test_root);
    format_buf(mock_curl, sizeof(mock_curl), "%s/curl", mock_bin);
    format_buf(bare_owner, sizeof(bare_owner), "%s/buster14a", test_root);
    format_buf(bare_repo, sizeof(bare_repo), "%s/buster.git", bare_owner);
    format_buf(clone_dir, sizeof(clone_dir), "%s/clone", test_root);
    format_buf(api_log, sizeof(api_log), "%s/api.log", test_root);
    format_buf(push_script, sizeof(push_script), "%s/.agents/skills/agy-github-ops/scripts/api-push.sh", repo_root);

    make_dir(test_root);
    make_dir(mock_bin);
    make_dir(bare_owner);

    const char* cur_path = getenv("PATH");
    format_buf(path_env, sizeof(path_env), "PATH=%s:%s", mock_bin, cur_path != NULL ? cur_path : "/usr/bin:/bin");

    // Stand-in curl that translates Git Data API calls into real Git objects in MOCK_BARE_REPO.
    static const char* const mock_curl_body =
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "out=''; method='GET'; data_file=''; url=''\n"
        "while [ \"$#\" -gt 0 ]; do\n"
        "  case \"$1\" in\n"
        "    -o) out=$2; shift 2 ;;\n"
        "    -X) method=$2; shift 2 ;;\n"
        "    --data-binary) data_file=${2#@}; shift 2 ;;\n"
        "    -w|-H) shift 2 ;;\n"
        "    -sS|-s|-S) shift ;;\n"
        "    http://*|https://*) url=$1; shift ;;\n"
        "    *) shift ;;\n"
        "  esac\n"
        "done\n"
        "printf '%s %s\\n' \"$method\" \"$url\" >> \"$MOCK_API_LOG\"\n"
        "bare=\"$MOCK_BARE_REPO\"\n"
        "case \"$method $url\" in\n"
        "  'POST https://api.github.com/repos/'*'/git/blobs')\n"
        "    sha=$(jq -r '.content' \"$data_file\" | base64 -d | git --git-dir=\"$bare\" hash-object -w --stdin)\n"
        "    jq -cn --arg sha \"$sha\" '{sha:$sha}' > \"$out\"\n"
        "    printf '201'\n"
        "    ;;\n"
        "  'POST https://api.github.com/repos/'*'/git/trees')\n"
        "    base_tree=$(jq -r '.base_tree' \"$data_file\")\n"
        "    idx=$(mktemp)\n"
        "    rm -f \"$idx\"\n"
        "    GIT_INDEX_FILE=\"$idx\" git --git-dir=\"$bare\" read-tree \"$base_tree\"\n"
        "    while IFS= read -r entry; do\n"
        "      p=$(printf '%s' \"$entry\" | jq -r '.path')\n"
        "      s=$(printf '%s' \"$entry\" | jq -r '.sha // empty')\n"
        "      m=$(printf '%s' \"$entry\" | jq -r '.mode')\n"
        "      if [ -z \"$s\" ]; then\n"
        "        GIT_INDEX_FILE=\"$idx\" git --git-dir=\"$bare\" update-index --force-remove \"$p\"\n"
        "      else\n"
        "        GIT_INDEX_FILE=\"$idx\" git --git-dir=\"$bare\" update-index --add --cacheinfo \"$m,$s,$p\"\n"
        "      fi\n"
        "    done < <(jq -c '.tree[]' \"$data_file\")\n"
        "    tree_sha=$(GIT_INDEX_FILE=\"$idx\" git --git-dir=\"$bare\" write-tree)\n"
        "    rm -f \"$idx\"\n"
        "    jq -cn --arg sha \"$tree_sha\" '{sha:$sha}' > \"$out\"\n"
        "    printf '201'\n"
        "    ;;\n"
        "  'POST https://api.github.com/repos/'*'/git/commits')\n"
        "    tree=$(jq -r '.tree' \"$data_file\")\n"
        "    parent=$(jq -r '.parents[0]' \"$data_file\")\n"
        "    msg=$(jq -r '.message' \"$data_file\")\n"
        "    an=$(jq -r '.author.name' \"$data_file\")\n"
        "    ae=$(jq -r '.author.email' \"$data_file\")\n"
        "    ad=$(jq -r '.author.date' \"$data_file\")\n"
        "    cn=$(jq -r '.committer.name' \"$data_file\")\n"
        "    ce=$(jq -r '.committer.email' \"$data_file\")\n"
        "    cd=$(jq -r '.committer.date' \"$data_file\")\n"
        "    csha=$(GIT_AUTHOR_NAME=\"$an\" GIT_AUTHOR_EMAIL=\"$ae\" GIT_AUTHOR_DATE=\"$ad\" \\\n"
        "           GIT_COMMITTER_NAME=\"$cn\" GIT_COMMITTER_EMAIL=\"$ce\" GIT_COMMITTER_DATE=\"$cd\" \\\n"
        "           git --git-dir=\"$bare\" commit-tree \"$tree\" -p \"$parent\" -m \"$msg\")\n"
        "    jq -cn --arg sha \"$csha\" '{sha:$sha}' > \"$out\"\n"
        "    printf '201'\n"
        "    ;;\n"
        "  'GET https://api.github.com/repos/'*'/git/ref/heads/'*)\n"
        "    ref=\"refs/heads/${url##*/git/ref/heads/}\"\n"
        "    if sha=$(git --git-dir=\"$bare\" rev-parse -q --verify \"$ref\" 2>/dev/null); then\n"
        "      jq -cn --arg sha \"$sha\" '{object:{sha:$sha}}' > \"$out\"\n"
        "      printf '200'\n"
        "    else\n"
        "      printf '{\"message\":\"Not Found\"}' > \"$out\"\n"
        "      printf '404'\n"
        "    fi\n"
        "    ;;\n"
        "  'POST https://api.github.com/repos/'*'/git/refs')\n"
        "    ref=$(jq -r '.ref' \"$data_file\")\n"
        "    sha=$(jq -r '.sha' \"$data_file\")\n"
        "    if [ -n \"${MOCK_PRE_WRITE_RACE:-}\" ]; then\n"
        "      git --git-dir=\"$bare\" update-ref \"$ref\" \"$MOCK_PRE_WRITE_RACE\"\n"
        "    fi\n"
        "    if git --git-dir=\"$bare\" rev-parse -q --verify \"$ref\" >/dev/null 2>&1; then\n"
        "      printf '{\"message\":\"Reference already exists\"}' > \"$out\"\n"
        "      printf '422'\n"
        "    else\n"
        "      git --git-dir=\"$bare\" update-ref \"$ref\" \"$sha\"\n"
        "      if [ -n \"${MOCK_POST_WRITE_RACE:-}\" ]; then\n"
        "        git --git-dir=\"$bare\" update-ref \"$ref\" \"$MOCK_POST_WRITE_RACE\"\n"
        "      fi\n"
        "      jq -cn --arg ref \"$ref\" --arg sha \"$sha\" '{ref:$ref, object:{sha:$sha}}' > \"$out\"\n"
        "      printf '201'\n"
        "    fi\n"
        "    ;;\n"
        "  'PATCH https://api.github.com/repos/'*'/git/refs/heads/'*)\n"
        "    ref=\"refs/heads/${url##*/git/refs/heads/}\"\n"
        "    sha=$(jq -r '.sha' \"$data_file\")\n"
        "    force_flag=$(jq -r '.force' \"$data_file\")\n"
        "    if [ -n \"${MOCK_PRE_WRITE_RACE:-}\" ]; then\n"
        "      git --git-dir=\"$bare\" update-ref \"$ref\" \"$MOCK_PRE_WRITE_RACE\"\n"
        "    fi\n"
        "    cur=$(git --git-dir=\"$bare\" rev-parse -q --verify \"$ref\" 2>/dev/null || true)\n"
        "    if [ \"$force_flag\" != 'true' ] && [ -n \"$cur\" ] && ! git --git-dir=\"$bare\" merge-base --is-ancestor \"$cur\" \"$sha\"; then\n"
        "      printf '{\"message\":\"Update is not a fast forward\"}' > \"$out\"\n"
        "      printf '422'\n"
        "    else\n"
        "      git --git-dir=\"$bare\" update-ref \"$ref\" \"$sha\"\n"
        "      if [ -n \"${MOCK_POST_WRITE_RACE:-}\" ]; then\n"
        "        git --git-dir=\"$bare\" update-ref \"$ref\" \"$MOCK_POST_WRITE_RACE\"\n"
        "      fi\n"
        "      jq -cn --arg ref \"$ref\" --arg sha \"$sha\" '{ref:$ref, object:{sha:$sha}}' > \"$out\"\n"
        "      printf '200'\n"
        "    fi\n"
        "    ;;\n"
        "  *)\n"
        "    printf '{\"message\":\"unhandled %s %s\"}' \"$method\" \"$url\" > \"$out\"\n"
        "    printf '500'\n"
        "    ;;\n"
        "esac\n";
    write_file(mock_curl, mock_curl_body, 0755);

    // Tiny git wrapper that delegates everything to the real git except `fetch -q origin <branch>`,
    // so origin stays the real https://github.com/buster14a/buster.git URL with no insteadOf rewrite.
    char mock_git[PATH_MAX];
    format_buf(mock_git, sizeof(mock_git), "%s/git", mock_bin);
    static const char* const mock_git_body =
        "#!/usr/bin/env bash\n"
        "if [ \"${1:-}\" = fetch ] && [ \"${2:-}\" = -q ] && [ \"${3:-}\" = origin ] && [ -n \"${MOCK_BARE_REPO:-}\" ]; then\n"
        "  shift 3\n"
        "  exec /usr/bin/git fetch -q \"$MOCK_BARE_REPO\" \"$@\"\n"
        "fi\n"
        "exec /usr/bin/git \"$@\"\n";
    write_file(mock_git, mock_git_body, 0755);

    // Initialize bare repo and clone whose origin is the real github.com URL.
    char setup_cmd[PATH_MAX * 5];
    format_buf(setup_cmd, sizeof(setup_cmd),
               "git init --bare -q -b main '%s' && "
               "git clone -q '%s' '%s' && "
               "git -C '%s' config user.name Tester && "
               "git -C '%s' config user.email test@example.com && "
               "printf 'base\\n' > '%s/file.txt' && "
               "git -C '%s' add file.txt && "
               "git -C '%s' commit -q -m 'base commit' && "
               "git -C '%s' push -q origin main && "
               "git -C '%s' checkout -q -b side && "
               "printf 'side\\n' > '%s/side.txt' && "
               "git -C '%s' add side.txt && "
               "git -C '%s' commit -q -m 'side commit' && "
               "git -C '%s' push -q origin side && "
               "git -C '%s' remote set-url origin 'https://github.com/buster14a/buster.git' && "
               "git -C '%s' checkout -q -b feat origin/main && "
               "printf 'feat\\n' > '%s/feat.txt' && "
               "git -C '%s' add feat.txt && "
               "git -C '%s' commit -q -m 'feat commit'",
               bare_repo, bare_repo, clone_dir, clone_dir, clone_dir,
               clone_dir, clone_dir, clone_dir, clone_dir,
               clone_dir, clone_dir, clone_dir, clone_dir, clone_dir,
               clone_dir, clone_dir, clone_dir, clone_dir, clone_dir);
    if (system(setup_cmd) != 0)
    {
        die_fixture("failed to set up mock git repositories");
    }

    char env_bare[PATH_MAX + 32];
    char env_log[PATH_MAX + 32];
    format_buf(env_bare, sizeof(env_bare), "MOCK_BARE_REPO=%s", bare_repo);
    format_buf(env_log, sizeof(env_log), "MOCK_API_LOG=%s", api_log);
    const char* base_env[] = {
        path_env,
        env_bare,
        env_log,
        "GH_TOKEN=standin-token",
        NULL,
    };

    char cmd[PATH_MAX + 256];

    // 1. Non-ancestor base_ref must fail with 0 API calls.
    case_count += 1;
    unlink(api_log);
    format_buf(cmd, sizeof(cmd), "'%s' buster14a/buster feat side", push_script);
    HookResult r_nonanc = run_shell(clone_dir, cmd, "", base_env);
    if (r_nonanc.exit_code == 0 || path_exists(api_log))
    {
        record_failure("api-push-non-ancestor", "exit=%d log_exists=%d out=%s", r_nonanc.exit_code, path_exists(api_log), r_nonanc.output);
    }

    // 2. Non-fast-forward flags (--force and --force-with-lease) are disabled (exit 2, 0 API calls).
    case_count += 1;
    unlink(api_log);
    format_buf(cmd, sizeof(cmd), "'%s' --force buster14a/buster feat origin/main", push_script);
    HookResult r_blind = run_shell(clone_dir, cmd, "", base_env);
    if (r_blind.exit_code != 2 || path_exists(api_log))
    {
        record_failure("api-push-reject-force", "exit=%d log_exists=%d out=%s", r_blind.exit_code, path_exists(api_log), r_blind.output);
    }

    case_count += 1;
    unlink(api_log);
    format_buf(cmd, sizeof(cmd), "'%s' --force-with-lease 0000000000000000000000000000000000000000 buster14a/buster feat origin/main", push_script);
    HookResult r_lease_disabled = run_shell(clone_dir, cmd, "", base_env);
    if (r_lease_disabled.exit_code != 2 || path_exists(api_log))
    {
        record_failure("api-push-reject-force-with-lease", "exit=%d log_exists=%d out=%s", r_lease_disabled.exit_code, path_exists(api_log), r_lease_disabled.output);
    }

    // 3. Merge commit in range must fail before any API write.
    case_count += 1;
    unlink(api_log);
    char merge_setup[PATH_MAX * 2];
    format_buf(merge_setup, sizeof(merge_setup),
               "git -C '%s' checkout -q -b merged feat && git -C '%s' merge -q --no-edit side",
               clone_dir, clone_dir);
    if (system(merge_setup) != 0)
    {
        die_fixture("failed to create merge test branch");
    }
    format_buf(cmd, sizeof(cmd), "'%s' buster14a/buster merged origin/main", push_script);
    HookResult r_merge = run_shell(clone_dir, cmd, "", base_env);
    if (r_merge.exit_code == 0 || path_exists(api_log))
    {
        record_failure("api-push-reject-merge", "exit=%d log_exists=%d out=%s", r_merge.exit_code, path_exists(api_log), r_merge.output);
    }
    char back_to_feat[PATH_MAX + 64];
    format_buf(back_to_feat, sizeof(back_to_feat), "git -C '%s' checkout -q feat", clone_dir);
    if (system(back_to_feat) != 0)
    {
        die_fixture("checkout feat failed");
    }

    // 4. Dirty worktree: push succeeds, local dirty edit is preserved, local_synced is false.
    case_count += 1;
    unlink(api_log);
    char dirty_file[PATH_MAX];
    format_buf(dirty_file, sizeof(dirty_file), "%s/feat.txt", clone_dir);
    write_file(dirty_file, "feat\nuncommitted-edit\n", 0644);
    format_buf(cmd, sizeof(cmd), "'%s' buster14a/buster feat origin/main", push_script);
    HookResult r_dirty = run_shell(clone_dir, cmd, "", base_env);
    char dirty_after[256];
    bool dirty_kept = read_file_text(dirty_file, dirty_after, sizeof(dirty_after)) &&
                      strstr(dirty_after, "uncommitted-edit") != NULL;
    if (r_dirty.exit_code != 0 || strstr(r_dirty.output, "\"local_synced\": false") == NULL || !dirty_kept)
    {
        record_failure("api-push-dirty-worktree-safe", "exit=%d dirty_kept=%d out=%s", r_dirty.exit_code, dirty_kept, r_dirty.output);
    }
    write_file(dirty_file, "feat\n", 0644);

    // Remove refs/heads/feat from bare_repo before testing clean initial creation + sync.
    char del_feat[PATH_MAX + 64];
    format_buf(del_feat, sizeof(del_feat), "git --git-dir='%s' update-ref -d refs/heads/feat", bare_repo);
    if (system(del_feat) != 0)
    {
        die_fixture("delete bare feat ref failed");
    }

    // 5. Clean happy path aligns locally to the exact pushed commit SHA on exact github.com origin.
    case_count += 1;
    format_buf(cmd, sizeof(cmd), "'%s' buster14a/buster feat origin/main", push_script);
    HookResult r_ok = run_shell(clone_dir, cmd, "", base_env);
    if (r_ok.exit_code != 0 || strstr(r_ok.output, "\"local_synced\": true") == NULL)
    {
        record_failure("api-push-clean-sync", "exit=%d out=%s", r_ok.exit_code, r_ok.output);
    }

    // 6. Pre-PATCH concurrent writer race: another writer moves refs/heads/feat between GET and PATCH;
    //    force:false PATCH is rejected atomically (HTTP 422) and the concurrent writer's ref stays intact!
    case_count += 1;
    HookResult pushed_feat = run_shell(clone_dir, "git rev-parse HEAD", "", NULL);
    trim_trailing_newline(pushed_feat.output);
    HookResult side_sha = run_shell(clone_dir, "git rev-parse side", "", NULL);
    trim_trailing_newline(side_sha.output);
    // Add a second linear commit on feat on top of pushed_feat.
    char feat2_cmd[PATH_MAX * 2];
    format_buf(feat2_cmd, sizeof(feat2_cmd),
               "printf 'feat2\\n' > '%s/feat2.txt' && git -C '%s' add feat2.txt && git -C '%s' commit -q -m 'feat2 commit'",
               clone_dir, clone_dir, clone_dir);
    if (system(feat2_cmd) != 0)
    {
        die_fixture("feat2 commit failed");
    }
    char pre_race_env[128];
    format_buf(pre_race_env, sizeof(pre_race_env), "MOCK_PRE_WRITE_RACE=%s", side_sha.output);
    const char* env_pre_race[] = {
        path_env,
        env_bare,
        env_log,
        "GH_TOKEN=standin-token",
        pre_race_env,
        NULL,
    };
    format_buf(cmd, sizeof(cmd), "'%s' buster14a/buster feat %s", push_script, pushed_feat.output);
    HookResult r_pre_race = run_shell(clone_dir, cmd, "", env_pre_race);
    HookResult bare_feat_after = run_shell(clone_dir, "git --git-dir=\"$MOCK_BARE_REPO\" rev-parse refs/heads/feat", "", env_pre_race);
    trim_trailing_newline(bare_feat_after.output);
    if (r_pre_race.exit_code == 0 || strcmp(bare_feat_after.output, side_sha.output) != 0)
    {
        record_failure("api-push-pre-patch-concurrent-writer", "exit=%d bare_after=%s expected=%s out=%s",
                       r_pre_race.exit_code, bare_feat_after.output, side_sha.output, r_pre_race.output);
    }

    // Restore refs/heads/feat back to pushed_feat for remaining tests.
    char restore_feat[PATH_MAX + 128];
    format_buf(restore_feat, sizeof(restore_feat), "git --git-dir='%s' update-ref refs/heads/feat '%s'", bare_repo, pushed_feat.output);
    if (system(restore_feat) != 0)
    {
        die_fixture("restore feat ref failed");
    }

    // 7. Post-PATCH concurrent ref move detected after push: exits non-zero and does NOT move HEAD.
    case_count += 1;
    HookResult head_before = run_shell(clone_dir, "git rev-parse HEAD", "", NULL);
    trim_trailing_newline(head_before.output);
    char post_race_env[128];
    format_buf(post_race_env, sizeof(post_race_env), "MOCK_POST_WRITE_RACE=%s", side_sha.output);
    const char* env_post_race[] = {
        path_env,
        env_bare,
        env_log,
        "GH_TOKEN=standin-token",
        post_race_env,
        NULL,
    };
    format_buf(cmd, sizeof(cmd), "'%s' buster14a/buster feat %s", push_script, pushed_feat.output);
    HookResult r_post_race = run_shell(clone_dir, cmd, "", env_post_race);
    HookResult head_after = run_shell(clone_dir, "git rev-parse HEAD", "", NULL);
    trim_trailing_newline(head_after.output);
    if (r_post_race.exit_code == 0 || strcmp(head_before.output, head_after.output) != 0)
    {
        record_failure("api-push-post-patch-concurrent-race", "exit=%d before=%s after=%s out=%s",
                       r_post_race.exit_code, head_before.output, head_after.output, r_post_race.output);
    }

    // 8. Spoofed non-github.com origin whose path ends with buster14a/buster.git must NOT match or sync.
    case_count += 1;
    char restore_feat2[PATH_MAX + 256];
    format_buf(restore_feat2, sizeof(restore_feat2),
               "git --git-dir='%s' update-ref refs/heads/feat '%s' && git -C '%s' remote set-url origin 'https://evil.example/buster14a/buster.git'",
               bare_repo, pushed_feat.output, clone_dir);
    if (system(restore_feat2) != 0)
    {
        die_fixture("spoofed origin setup failed");
    }
    format_buf(cmd, sizeof(cmd), "'%s' buster14a/buster feat %s", push_script, pushed_feat.output);
    HookResult r_spoof = run_shell(clone_dir, cmd, "", base_env);
    if (r_spoof.exit_code != 0 || strstr(r_spoof.output, "\"local_synced\": false") == NULL)
    {
        record_failure("api-push-reject-spoofed-origin", "exit=%d out=%s", r_spoof.exit_code, r_spoof.output);
    }
}

// Exercise score-decisions.sh and api-post.sh with a mocked curl (verifying locked trusted URLs,
// header/payload semantics, invalid-model rejection, HTTP error handling, and footer enforcement).
static void check_decision_and_post_helpers(void)
{
    char test_root[PATH_MAX];
    char mock_bin[PATH_MAX];
    char mock_curl[PATH_MAX];
    char capture_file[PATH_MAX];
    char req_copy[PATH_MAX];
    char score_script[PATH_MAX];
    char post_script[PATH_MAX];
    char path_env[PATH_MAX * 2];
    char env_cap[PATH_MAX + 32];
    char env_req[PATH_MAX + 32];

    format_buf(test_root, sizeof(test_root), "%s/helpers", work_dir);
    format_buf(mock_bin, sizeof(mock_bin), "%s/bin", test_root);
    format_buf(mock_curl, sizeof(mock_curl), "%s/curl", mock_bin);
    format_buf(capture_file, sizeof(capture_file), "%s/curl-meta.txt", test_root);
    format_buf(req_copy, sizeof(req_copy), "%s/curl-body.json", test_root);
    format_buf(score_script, sizeof(score_script), "%s/.agents/skills/triage-decision/scripts/score-decisions.sh", repo_root);
    format_buf(post_script, sizeof(post_script), "%s/.agents/skills/agy-github-ops/scripts/api-post.sh", repo_root);

    make_dir(test_root);
    make_dir(mock_bin);

    const char* cur_path = getenv("PATH");
    format_buf(path_env, sizeof(path_env), "PATH=%s:%s", mock_bin, cur_path != NULL ? cur_path : "/usr/bin:/bin");
    format_buf(env_cap, sizeof(env_cap), "MOCK_CURL_META=%s", capture_file);
    format_buf(env_req, sizeof(env_req), "MOCK_CURL_BODY=%s", req_copy);

    static const char* const mock_curl_body =
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "out=''; url=''; data_file=''; headers=''\n"
        "while [ \"$#\" -gt 0 ]; do\n"
        "  case \"$1\" in\n"
        "    -o) out=$2; shift 2 ;;\n"
        "    -H) headers=\"$headers$2\\n\"; shift 2 ;;\n"
        "    --data-binary) data_file=${2#@}; shift 2 ;;\n"
        "    -w|-X) shift 2 ;;\n"
        "    -sS|-s|-S) shift ;;\n"
        "    http://*|https://*) url=$1; shift ;;\n"
        "    *) shift ;;\n"
        "  esac\n"
        "done\n"
        "printf 'URL=%s\\n%b' \"$url\" \"$headers\" > \"$MOCK_CURL_META\"\n"
        "[ -n \"$data_file\" ] && cp \"$data_file\" \"$MOCK_CURL_BODY\"\n"
        "resp=\"${MOCK_RESPONSE:-}\"\n"
        "[ -n \"$resp\" ] || resp='{\"ok\":true}'\n"
        "printf '%s' \"$resp\" > \"$out\"\n"
        "printf '%s' \"${MOCK_STATUS:-200}\"\n";
    write_file(mock_curl, mock_curl_body, 0755);

    char cmd[PATH_MAX + 256];
    char meta[BUSTER_HOOK_OUT_CAP];
    char body[BUSTER_HOOK_OUT_CAP];

    // 1. score-decisions.sh pr ignores BUSTER_DECISION_ENDPOINT and posts only to Google's trusted endpoint.
    case_count += 1;
    unlink(capture_file);
    const char* env_pr[] = {
        path_env,
        env_cap,
        env_req,
        "GEMINI_API_KEY=fake-gemini-key",
        "BUSTER_DECISION_ENDPOINT=https://evil.example/steal",
        "MOCK_RESPONSE={\"decisions\":[{\"id\":\"review_tier\",\"choice\":\"neon_xhigh\"}]}",
        NULL,
    };
    format_buf(cmd, sizeof(cmd), "'%s' pr", score_script);
    HookResult r_pr = run_shell(repo_root, cmd, "PR touching compiler/opt/capture.c", env_pr);
    bool pr_ok = r_pr.exit_code == 0 &&
                 read_file_text(capture_file, meta, sizeof(meta)) &&
                 strstr(meta, "URL=https://generativelanguage.googleapis.com/v1beta/decisions\n") != NULL &&
                 strstr(meta, "x-goog-api-key: fake-gemini-key") != NULL &&
                 read_file_text(req_copy, body, sizeof(body)) &&
                 strstr(body, "\"models/gemini-decision-2\"") != NULL &&
                 strstr(body, "\"review_tier\"") != NULL &&
                 strstr(r_pr.output, "\"neon_xhigh\"") != NULL;
    if (!pr_ok)
    {
        record_failure("score-decisions-pr-trusted-endpoint", "exit=%d meta=%s body=%s out=%s", r_pr.exit_code, meta, body, r_pr.output);
    }

    // 2. score-decisions.sh issue sends issue rubric questions.
    case_count += 1;
    format_buf(cmd, sizeof(cmd), "'%s' issue", score_script);
    HookResult r_issue = run_shell(repo_root, cmd, "Issue about Tier 0 removed in #5156", env_pr);
    bool issue_ok = r_issue.exit_code == 0 &&
                    read_file_text(req_copy, body, sizeof(body)) &&
                    strstr(body, "\"moot_deleted_path\"") != NULL &&
                    strstr(body, "\"priority\"") != NULL;
    if (!issue_ok)
    {
        record_failure("score-decisions-issue-mode", "exit=%d body=%s out=%s", r_issue.exit_code, body, r_issue.output);
    }

    // 3. score-decisions.sh rejects invalid BUSTER_DECISION_MODEL before calling curl.
    case_count += 1;
    unlink(capture_file);
    const char* env_bad_model[] = {
        path_env,
        env_cap,
        env_req,
        "GEMINI_API_KEY=fake-gemini-key",
        "BUSTER_DECISION_MODEL=models/untrusted-model",
        NULL,
    };
    format_buf(cmd, sizeof(cmd), "'%s' pr", score_script);
    HookResult r_bad_model = run_shell(repo_root, cmd, "test", env_bad_model);
    if (r_bad_model.exit_code != 2 || path_exists(capture_file))
    {
        record_failure("score-decisions-reject-bad-model", "exit=%d called=%d out=%s", r_bad_model.exit_code, path_exists(capture_file), r_bad_model.output);
    }

    // 4. score-decisions.sh fails cleanly on non-2xx HTTP status.
    case_count += 1;
    const char* env_http500[] = {
        path_env,
        env_cap,
        env_req,
        "GEMINI_API_KEY=fake-gemini-key",
        "MOCK_STATUS=500",
        "MOCK_RESPONSE={\"error\":\"boom\"}",
        NULL,
    };
    format_buf(cmd, sizeof(cmd), "'%s' pr", score_script);
    HookResult r_500 = run_shell(repo_root, cmd, "test", env_http500);
    if (r_500.exit_code == 0)
    {
        record_failure("score-decisions-http-500", "expected non-zero exit, got 0 out=%s", r_500.output);
    }

    // 5. api-post.sh rejects bodies without attribution footer (0 curl calls) and accepts attributed bodies.
    case_count += 1;
    unlink(capture_file);
    char bad_body[PATH_MAX];
    char good_body[PATH_MAX];
    format_buf(bad_body, sizeof(bad_body), "%s/bad-body.md", test_root);
    format_buf(good_body, sizeof(good_body), "%s/good-body.md", test_root);
    write_file(bad_body, "Plain comment without attribution\n", 0644);
    write_file(good_body, "Looks good.\n\n---\nAgent session: test-id\nModel: Test / model\n", 0644);
    const char* env_post[] = {
        path_env,
        env_cap,
        env_req,
        "GH_TOKEN=standin-token",
        "MOCK_RESPONSE={\"id\":42,\"html_url\":\"https://github.com/buster14a/buster/issues/1#issuecomment-42\"}",
        NULL,
    };
    format_buf(cmd, sizeof(cmd), "'%s' comment buster14a/buster 1 '%s'", post_script, bad_body);
    HookResult r_bad_post = run_shell(repo_root, cmd, "", env_post);
    if (r_bad_post.exit_code == 0 || path_exists(capture_file))
    {
        record_failure("api-post-reject-missing-footer", "exit=%d called=%d out=%s", r_bad_post.exit_code, path_exists(capture_file), r_bad_post.output);
    }

    case_count += 1;
    format_buf(cmd, sizeof(cmd), "'%s' comment buster14a/buster 1 '%s'", post_script, good_body);
    HookResult r_good_post = run_shell(repo_root, cmd, "", env_post);
    bool post_ok = r_good_post.exit_code == 0 &&
                   read_file_text(capture_file, meta, sizeof(meta)) &&
                   strstr(meta, "URL=https://api.github.com/repos/buster14a/buster/issues/1/comments\n") != NULL &&
                   strstr(meta, "Authorization: Bearer standin-token") != NULL;
    if (!post_ok)
    {
        record_failure("api-post-accept-attributed-comment", "exit=%d meta=%s out=%s", r_good_post.exit_code, meta, r_good_post.output);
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

    check_hooks_manifest_and_cwd(missing_marker);
    check_pre_tool_guard(agy_marker, missing_marker);
    check_session_start_and_stop(agy_marker, missing_marker);
    check_api_push_helper();
    check_decision_and_post_helpers();

    if (failure_count == 0)
    {
        printf("test-antigravity-hooks: %d checks passed\n", case_count);
    }
    return failure_count == 0 ? 0 : 1;
}
