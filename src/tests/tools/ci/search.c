// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// End-to-end G1 proof fixture for src/buster/tools/ci/search.c (#5715):
//   1. GraphQL merge-queue planning over real HTTP (empty -> 8 slots, busy -> 2 slots, error -> fail-safe 2 slots).
//   2. Two independent same-mode byte errors (addition vs multiplication in expr-O0) stay distinct through discovery,
//      shrinking, and reporting, while repeated hits across seeds, slots, and consecutive hourly runs report each
//      EXACTLY ONCE; co-occurring known refusals never hide wrong results; reference crashes are isolated; #7187
//      multi-word `buster cc` commands and >512-byte wide tokens are preserved untruncated.
//   3. Real compiled `wf_gen`:
//      a) Two independent planted faults in the SAME `init-O0` mode (`static short` vs `static float` `'a' -> 'b'`)
//         behind a #7187 `buster cc` wrapper open EXACTLY 2 issues on run 1 and ZERO duplicates on run 2 (fresh seed).
//      b) Real `wf_gen fault batch` (`GEN_BESIDE`) opens 1 issue whose extracted `## Replay` command reproduces the
//         `beside` failure standalone directly from the published issue body.
//   4. Real compiled `wf_tokfuzz` in-context confirmation:
//      a) Quoted local header (`#include "pairs.h"`) with O0 accepting / O2 refusing a known gap is classified as
//         `known_gap` (ZERO false reportable `split`).
//      b) Crashing `--clang` (`SIGSEGV`) is isolated as `reference_crash` (ZERO candidates).
//      c) Missing `--clang` is isolated as `setup_errors` + `incomplete_batches` (ZERO candidates).
//      d) `bad-outcome` observation is reportable and opens an issue (never dropped as `new_refused`).
//   5. Completeness and protocol hardening:
//      a) Timed-out batch preserves already-written observations while marking `incomplete_batches=1`.
//      b) Missing slot against `--plan` reports `missing_slots=1`, `run_status=incomplete`, and picks highest rerun
//         attempt per slot when attempts 1 and 2 are both present.
//      c) Binary `wf_fuzz` crash artifact (containing NUL and invalid UTF-8 bytes) encodes as valid JSON and uploads
//         cleanly with ASan `SUMMARY:` frame extraction.
//      d) Multi-page REST pagination (100 filler issues with `\b`/`\f`/`\u0000` on page 1, real open issues on page 2)
//         deduplicates accurately, and a 422 failure on one `POST` does not abort subsequent candidates or drop
//         `report.tsv`/`summary.md`.

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct MockState MockState;
struct MockState
{
    char dir[PATH_MAX];
    char queue_mode_file[PATH_MAX];
    char rest_mode_file[PATH_MAX];
    char post_fail_file[PATH_MAX];
    char issues_dir[PATH_MAX];
    char count_file[PATH_MAX];
    pid_t pid;
    uint16_t port;
};

static bool write_all(const char* path, const char* data, size_t len)
{
    FILE* const f = fopen(path, "wb");
    bool ok = f != NULL;
    if (ok && len > 0)
    {
        ok = fwrite(data, 1, len, f) == len;
    }
    if (f != NULL)
    {
        ok = fclose(f) == 0 && ok;
    }
    return ok;
}

static bool write_str(const char* path, const char* text)
{
    return write_all(path, text, strlen(text));
}

static char* read_all(const char* path, size_t* out_len)
{
    FILE* const f = fopen(path, "rb");
    char* buf = NULL;
    size_t len = 0;
    size_t cap = 0;
    bool ok = f != NULL;
    char tmp[4096];
    while (ok)
    {
        const size_t got = fread(tmp, 1, sizeof(tmp), f);
        if (got > 0)
        {
            if (len + got + 1 > cap)
            {
                const size_t next = cap == 0 ? 4096 : cap * 2;
                const size_t need = next < len + got + 1 ? len + got + 1 : next;
                char* const grown = realloc(buf, need);
                ok = grown != NULL;
                if (ok)
                {
                    buf = grown;
                    cap = need;
                }
            }
            if (ok)
            {
                memcpy(buf + len, tmp, got);
                len += got;
                buf[len] = '\0';
            }
        }
        if (got < sizeof(tmp))
        {
            ok = ok && !ferror(f);
            break;
        }
    }
    if (f != NULL)
    {
        ok = fclose(f) == 0 && ok;
    }
    if (!ok)
    {
        free(buf);
        buf = NULL;
        len = 0;
    }
    else if (buf == NULL)
    {
        buf = strdup("");
    }
    if (out_len != NULL)
    {
        *out_len = len;
    }
    return buf;
}

static void rm_tree(const char* path)
{
    DIR* const d = opendir(path);
    if (d != NULL)
    {
        const struct dirent* ent = NULL;
        while ((ent = readdir(d)) != NULL)
        {
            if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0)
            {
                char sub[PATH_MAX + 256];
                snprintf(sub, sizeof(sub), "%s/%s", path, ent->d_name);
                struct stat st;
                if (lstat(sub, &st) == 0 && S_ISDIR(st.st_mode))
                {
                    rm_tree(sub);
                }
                else
                {
                    (void)unlink(sub);
                }
            }
        }
        (void)closedir(d);
        (void)rmdir(path);
    }
    else
    {
        (void)unlink(path);
    }
}

static int run_cmd(char* const argv[], const char* out_path)
{
    const pid_t pid = fork();
    if (pid == 0)
    {
        const int in_fd = open("/dev/null", O_RDONLY);
        const int out_fd = open(out_path != NULL ? out_path : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (in_fd >= 0 && out_fd >= 0 && dup2(in_fd, STDIN_FILENO) >= 0 && dup2(out_fd, STDOUT_FILENO) >= 0 && dup2(out_fd, STDERR_FILENO) >= 0)
        {
            (void)execvp(argv[0], argv);
        }
        _exit(127);
    }
    int status = -1;
    int rc = -1;
    if (pid > 0 && waitpid(pid, &status, 0) == pid)
    {
        rc = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
    }
    return rc;
}

static bool has_valid_json_utf8(const char* data, size_t len)
{
    bool ok = true;
    for (size_t i = 0; ok && i < len; i += 1)
    {
        const unsigned char c = (unsigned char)data[i];
        if (c == 0 || c >= 0x80)
        {
            ok = false;
        }
    }
    return ok;
}

static void send_http(int fd, int code, const char* reason, const char* body)
{
    char hdr[512];
    const size_t blen = strlen(body);
    const int hlen = snprintf(hdr, sizeof(hdr),
                              "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                              code, reason, blen);
    if (hlen > 0)
    {
        (void)write(fd, hdr, (size_t)hlen);
    }
    if (blen > 0)
    {
        (void)write(fd, body, blen);
    }
}

static void mock_send_issues_array(int fd, const MockState* m)
{
    char* const ctext = read_all(m->count_file, NULL);
    const uint32_t count = ctext != NULL ? (uint32_t)strtoul(ctext, NULL, 10) : 0;
    free(ctext);
    char* arr = calloc(1, 1048576);
    if (arr != NULL)
    {
        size_t pos = 0;
        arr[pos++] = '[';
        for (uint32_t idx = 1; idx <= count; idx += 1)
        {
            char ipath[PATH_MAX];
            snprintf(ipath, sizeof(ipath), "%s/%u.json", m->issues_dir, idx);
            char* const itext = read_all(ipath, NULL);
            if (itext != NULL)
            {
                const size_t ilen = strlen(itext);
                if (pos + ilen + 4 < 1048576)
                {
                    if (idx > 1)
                    {
                        arr[pos++] = ',';
                    }
                    memcpy(arr + pos, itext, ilen);
                    pos += ilen;
                }
                free(itext);
            }
        }
        arr[pos++] = ']';
        arr[pos] = '\0';
        send_http(fd, 200, "OK", arr);
        free(arr);
    }
}

static void mock_handle_client(int fd, const MockState* m)
{
    char* req = calloc(1, 262144);
    if (req != NULL)
    {
        size_t len = 0;
        size_t content_len = 0;
        char* header_end = NULL;
        while (len < 262143)
        {
            const ssize_t got = read(fd, req + len, 262143 - len);
            if (got <= 0)
            {
                break;
            }
            len += (size_t)got;
            req[len] = '\0';
            if (header_end == NULL)
            {
                header_end = strstr(req, "\r\n\r\n");
                if (header_end != NULL)
                {
                    const char* cl = strcasestr(req, "Content-Length:");
                    if (cl != NULL && cl < header_end)
                    {
                        content_len = (size_t)strtoull(cl + 15, NULL, 10);
                    }
                }
            }
            if (header_end != NULL && len >= (size_t)(header_end + 4 - req) + content_len)
            {
                break;
            }
        }
        const char* const body = header_end != NULL ? header_end + 4 : "";
        const size_t body_len = header_end != NULL ? len - (size_t)(header_end + 4 - req) : 0;
        if (strncmp(req, "POST /graphql ", 14) == 0)
        {
            char* const mode = read_all(m->queue_mode_file, NULL);
            if (mode != NULL && strncmp(mode, "empty", 5) == 0)
            {
                send_http(fd, 200, "OK", "{\"data\":{\"repository\":{\"mergeQueue\":{\"entries\":{\"totalCount\":0}}}}}");
            }
            else if (mode != NULL && strncmp(mode, "busy", 4) == 0)
            {
                send_http(fd, 200, "OK", "{\"data\":{\"repository\":{\"mergeQueue\":{\"entries\":{\"totalCount\":3}}}}}");
            }
            else
            {
                send_http(fd, 500, "Internal Server Error", "{\"errors\":[{\"message\":\"simulated outage\"}]}");
            }
            free(mode);
        }
        else if (strncmp(req, "GET /repos/", 11) == 0 && strstr(req, "/issues?") != NULL)
        {
            char* const rmode = read_all(m->rest_mode_file, NULL);
            const bool paged = rmode != NULL && strncmp(rmode, "paged", 5) == 0;
            free(rmode);
            const char* pg = strstr(req, "&page=");
            if (pg == NULL)
            {
                pg = strstr(req, "?page=");
            }
            const uint32_t page = pg != NULL ? (uint32_t)strtoul(pg + 6, NULL, 10) : 1;
            if (paged)
            {
                if (page == 1)
                {
                    char* arr = calloc(1, 131072);
                    if (arr != NULL)
                    {
                        size_t pos = 0;
                        arr[pos++] = '[';
                        for (uint32_t k = 1; k <= 100; k += 1)
                        {
                            char item[160];
                            const int n = snprintf(item, sizeof(item),
                                                   "%s{\"number\":%u,\"body\":\"filler %u \\b\\f\\u0000 text\"}",
                                                   k > 1 ? "," : "", 10000 + k, k);
                            if (n > 0 && pos + (size_t)n + 4 < 131072)
                            {
                                memcpy(arr + pos, item, (size_t)n);
                                pos += (size_t)n;
                            }
                        }
                        arr[pos++] = ']';
                        arr[pos] = '\0';
                        send_http(fd, 200, "OK", arr);
                        free(arr);
                    }
                }
                else if (page == 2)
                {
                    mock_send_issues_array(fd, m);
                }
                else
                {
                    send_http(fd, 200, "OK", "[]");
                }
            }
            else if (page == 1)
            {
                mock_send_issues_array(fd, m);
            }
            else
            {
                send_http(fd, 200, "OK", "[]");
            }
        }
        else if (strncmp(req, "POST /repos/", 12) == 0 && strstr(req, "/issues ") != NULL)
        {
            char* const pfail = read_all(m->post_fail_file, NULL);
            const bool fail_now = pfail != NULL && strncmp(pfail, "fail1", 5) == 0;
            free(pfail);
            if (fail_now)
            {
                (void)write_str(m->post_fail_file, "ok\n");
                send_http(fd, 422, "Unprocessable Entity", "{\"message\":\"simulated validation error\"}");
            }
            else if (body_len == 0 || body[0] != '{' || !has_valid_json_utf8(body, body_len))
            {
                send_http(fd, 422, "Unprocessable Entity", "{\"message\":\"invalid utf8 or json\"}");
            }
            else
            {
                char* const ctext = read_all(m->count_file, NULL);
                const uint32_t next = (ctext != NULL ? (uint32_t)strtoul(ctext, NULL, 10) : 0) + 1;
                free(ctext);
                char nbuf[32];
                snprintf(nbuf, sizeof(nbuf), "%u\n", next);
                (void)write_str(m->count_file, nbuf);
                char* stored = calloc(1, body_len + 256);
                if (stored != NULL)
                {
                    snprintf(stored, body_len + 256,
                             "{\"number\":%u,\"html_url\":\"http://127.0.0.1:%u/issues/%u\",%.*s",
                             next, (unsigned)m->port, next, (int)(body_len - 1), body + 1);
                    char ipath[PATH_MAX];
                    snprintf(ipath, sizeof(ipath), "%s/%u.json", m->issues_dir, next);
                    (void)write_str(ipath, stored);
                    send_http(fd, 201, "Created", stored);
                    free(stored);
                }
            }
        }
        else
        {
            send_http(fd, 404, "Not Found", "{\"message\":\"not found\"}");
        }
        free(req);
    }
}

static bool mock_start(MockState* m, const char* base_dir)
{
    memset(m, 0, sizeof(*m));
    snprintf(m->dir, sizeof(m->dir), "%s/mock", base_dir);
    snprintf(m->issues_dir, sizeof(m->issues_dir), "%s/issues", m->dir);
    snprintf(m->queue_mode_file, sizeof(m->queue_mode_file), "%s/queue_mode", m->dir);
    snprintf(m->rest_mode_file, sizeof(m->rest_mode_file), "%s/rest_mode", m->dir);
    snprintf(m->post_fail_file, sizeof(m->post_fail_file), "%s/post_fail", m->dir);
    snprintf(m->count_file, sizeof(m->count_file), "%s/count", m->dir);
    bool ok = mkdir(m->dir, 0755) == 0 && mkdir(m->issues_dir, 0755) == 0 &&
              write_str(m->queue_mode_file, "empty\n") && write_str(m->rest_mode_file, "single\n") &&
              write_str(m->post_fail_file, "ok\n") && write_str(m->count_file, "0\n");
    int srv = -1;
    if (ok)
    {
        srv = socket(AF_INET, SOCK_STREAM, 0);
        ok = srv >= 0;
    }
    struct sockaddr_in addr = { 0 };
    if (ok)
    {
        int one = 1;
        (void)setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        socklen_t alen = sizeof(addr);
        ok = bind(srv, (struct sockaddr*)&addr, sizeof(addr)) == 0 &&
             listen(srv, 16) == 0 &&
             getsockname(srv, (struct sockaddr*)&addr, &alen) == 0;
        if (ok)
        {
            m->port = ntohs(addr.sin_port);
        }
    }
    if (ok)
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            signal(SIGPIPE, SIG_IGN);
            for (;;)
            {
                const int client = accept(srv, NULL, NULL);
                if (client < 0)
                {
                    if (errno == EINTR)
                    {
                        continue;
                    }
                    break;
                }
                mock_handle_client(client, m);
                (void)close(client);
            }
            (void)close(srv);
            _exit(0);
        }
        m->pid = pid;
        ok = pid > 0;
    }
    if (srv >= 0)
    {
        (void)close(srv);
    }
    return ok;
}

static void mock_stop(MockState* m)
{
    if (m->pid > 0)
    {
        (void)kill(m->pid, SIGTERM);
        (void)waitpid(m->pid, NULL, 0);
        m->pid = 0;
    }
}

static uint32_t mock_issue_count(const MockState* m)
{
    char* const c = read_all(m->count_file, NULL);
    const uint32_t n = c != NULL ? (uint32_t)strtoul(c, NULL, 10) : 999999;
    free(c);
    return n;
}

static bool extract_replay_cmd_from_issue_json(const char* issue_json, char* out, size_t cap)
{
    static const char marker[] = "## Replay\\n\\n```sh\\n";
    const char* const p = issue_json != NULL ? strstr(issue_json, marker) : NULL;
    bool ok = p != NULL && cap > 0;
    if (ok)
    {
        const char* s = p + sizeof(marker) - 1;
        size_t pos = 0;
        while (*s != '\0' && !(s[0] == '\\' && s[1] == 'n'))
        {
            char c = *s++;
            if (c == '\\' && (*s == '"' || *s == '\\' || *s == '/'))
            {
                c = *s++;
            }
            if (pos + 1 < cap)
            {
                out[pos++] = c;
            }
            else
            {
                ok = false;
                break;
            }
        }
        out[pos] = '\0';
        ok = ok && pos > 0;
    }
    return ok;
}

static bool expect_check(bool cond, const char* what)
{
    if (!cond)
    {
        fprintf(stderr, "search-e2e: FAIL: %s\n", what);
    }
    return cond;
}

int main(int argc, char** argv)
{
    const char* search_bin = "build/search";
    const char* real_wf_gen = NULL;
    const char* real_wf_tokfuzz = NULL;
    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--search") == 0 && i + 1 < argc)
        {
            search_bin = argv[++i];
        }
        else if (strcmp(argv[i], "--wf-gen") == 0 && i + 1 < argc)
        {
            real_wf_gen = argv[++i];
        }
        else if (strcmp(argv[i], "--wf-tokfuzz") == 0 && i + 1 < argc)
        {
            real_wf_tokfuzz = argv[++i];
        }
        else if (argv[i][0] != '-')
        {
            search_bin = argv[i];
        }
    }
    if (real_wf_gen == NULL && access("build/wf_gen", X_OK) == 0)
    {
        real_wf_gen = "build/wf_gen";
    }
    if (real_wf_tokfuzz == NULL && access("build/wf_tokfuzz", X_OK) == 0)
    {
        real_wf_tokfuzz = "build/wf_tokfuzz";
    }
    char dir_tmpl[PATH_MAX];
    snprintf(dir_tmpl, sizeof(dir_tmpl), "%s/search-e2e.XXXXXX", getenv("TMPDIR") != NULL ? getenv("TMPDIR") : "/tmp");
    char* const root = mkdtemp(dir_tmpl);
    bool ok = expect_check(root != NULL, "create temp root");
    MockState mock = { 0 };
    ok = ok && expect_check(mock_start(&mock, root), "start loopback GitHub HTTP mock");
    if (ok)
    {
        char api_base[128];
        snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%u", (unsigned)mock.port);

        // -------------------------------------------------------------------
        // Test 1: GraphQL merge-queue planning over real HTTP (empty / busy / error)
        // -------------------------------------------------------------------
        char mat_empty[PATH_MAX], tsv_empty[PATH_MAX];
        char mat_busy[PATH_MAX], tsv_busy[PATH_MAX];
        char mat_err[PATH_MAX], tsv_err[PATH_MAX];
        snprintf(mat_empty, sizeof(mat_empty), "%s/mat-empty.json", root);
        snprintf(tsv_empty, sizeof(tsv_empty), "%s/plan-empty.tsv", root);
        snprintf(mat_busy, sizeof(mat_busy), "%s/mat-busy.json", root);
        snprintf(tsv_busy, sizeof(tsv_busy), "%s/plan-busy.tsv", root);
        snprintf(mat_err, sizeof(mat_err), "%s/mat-err.json", root);
        snprintf(tsv_err, sizeof(tsv_err), "%s/plan-err.tsv", root);

        ok = ok && write_str(mock.queue_mode_file, "empty\n");
        char* p_empty[] = {
            (char*)search_bin, "plan", "--revision", "deadbeef", "--run-id", "77", "--attempt", "1",
            "--api-base", api_base, "--out-matrix", mat_empty, "--out-tsv", tsv_empty, NULL,
        };
        ok = ok && expect_check(run_cmd(p_empty, NULL) == 0, "plan empty queue via GraphQL HTTP");
        char* t_empty = read_all(tsv_empty, NULL);
        ok = ok && expect_check(t_empty != NULL && strstr(t_empty, "queue_state\tempty\n") != NULL &&
                                strstr(t_empty, "total_slots\t8\n") != NULL &&
                                strstr(t_empty, "modes_hash\t") != NULL,
                                "empty queue gives 8 slots and modes_hash");
        free(t_empty);

        ok = ok && write_str(mock.queue_mode_file, "busy\n");
        char* p_busy[] = {
            (char*)search_bin, "plan", "--revision", "deadbeef", "--run-id", "77", "--attempt", "1",
            "--api-base", api_base, "--out-matrix", mat_busy, "--out-tsv", tsv_busy, NULL,
        };
        ok = ok && expect_check(run_cmd(p_busy, NULL) == 0, "plan busy queue via GraphQL HTTP");
        char* t_busy = read_all(tsv_busy, NULL);
        ok = ok && expect_check(t_busy != NULL && strstr(t_busy, "queue_state\tbusy\n") != NULL && strstr(t_busy, "total_slots\t2\n") != NULL, "busy queue gives 2 guaranteed slots");
        free(t_busy);

        ok = ok && write_str(mock.queue_mode_file, "error\n");
        char* p_err[] = {
            (char*)search_bin, "plan", "--revision", "deadbeef", "--run-id", "77", "--attempt", "1",
            "--api-base", api_base, "--out-matrix", mat_err, "--out-tsv", tsv_err, NULL,
        };
        ok = ok && expect_check(run_cmd(p_err, NULL) == 0, "plan outage fails safe to guaranteed slots");
        char* t_err = read_all(tsv_err, NULL);
        ok = ok && expect_check(t_err != NULL && strstr(t_err, "queue_state\tunknown\n") != NULL && strstr(t_err, "total_slots\t2\n") != NULL, "outage gives 2 guaranteed slots");
        free(t_err);

        // -------------------------------------------------------------------
        // Test 2: Two independent same-mode byte errors (addition vs multiplication in expr-O0),
        // co-occurring known refusal, reference crash, #7187 `buster cc`, >512-byte wide token,
        // and exactly-once reporting for BOTH across slots, seeds, and consecutive runs.
        // -------------------------------------------------------------------
        char stub_cc[PATH_MAX], modes_file[PATH_MAX], fake_gen[PATH_MAX], long_tok[820];
        snprintf(stub_cc, sizeof(stub_cc), "%s/buster-unified", root);
        snprintf(modes_file, sizeof(modes_file), "%s/modes.tsv", root);
        snprintf(fake_gen, sizeof(fake_gen), "%s/fake_wf_gen", root);
        memset(long_tok, 'a', 760);
        long_tok[760] = '\0';
        char wide_token[800];
        snprintf(wide_token, sizeof(wide_token), "wide:%s_tail", long_tok);

        ok = ok && write_str(stub_cc, "#!/bin/sh\nexit 0\n") && chmod(stub_cc, 0755) == 0;
        char mtable[4096];
        snprintf(mtable, sizeof(mtable),
                 "# #7187-style unified buster cc commands\n"
                 "v3/base/plain\tO0\t%s\tcc\t--host-tier=v3\t-O0\n"
                 "v3/base/plain\tO1\t%s\tcc\t--host-tier=v3\t-O1\n"
                 "v3/base/plain\tO2\t%s\tcc\t--host-tier=v3\t-O2\n"
                 "v3/base/plain\tO3\t%s\tcc\t--host-tier=v3\t-O3\n",
                 stub_cc, stub_cc, stub_cc, stub_cc);
        ok = ok && write_str(modes_file, mtable);

        char gen_script[8192];
        snprintf(gen_script, sizeof(gen_script),
                 "#!/bin/sh\n"
                 "set -e\n"
                 "sub=\"$1\"; shift\n"
                 "tok=\"\"\n"
                 "if [ \"$sub\" = \"replay\" ]; then tok=\"$1\"; shift; fi\n"
                 "ev=\"\"; seed=\"1\"\n"
                 "while [ $# -gt 0 ]; do\n"
                 "  case \"$1\" in\n"
                 "    --events) ev=\"$2\"; shift 2 ;;\n"
                 "    --seed) seed=\"$2\"; shift 2 ;;\n"
                 "    *) shift ;;\n"
                 "  esac\n"
                 "done\n"
                 "if [ \"$sub\" = \"replay\" ]; then\n"
                 "  case \"$tok\" in\n"
                 "    wide:*)\n"
                 "      printf '%s\\twrong\\texpr-O0\\tbytes from 0: 01 00, clang'\"'\"'s 02 00\\tint f_add(int x){return x+2;}\\n' > \"$ev\"\n"
                 "      ;;\n"
                 "    *)\n"
                 "      printf 'expr:shrunk_mul\\twrong\\texpr-O0\\tbytes from 0: 03 00, clang'\"'\"'s 04 00\\tint f_mul(int y){return y*3;}\\n' > \"$ev\"\n"
                 "      ;;\n"
                 "  esac\n"
                 "  printf 'total\\t1\\t1\\n' >> \"$ev\"\n"
                 "  exit 1\n"
                 "fi\n"
                 "printf '%s\\trefused\\texpr-O0\\t-fPIC is incompatible with -O0 fallback emission\\tint big_add(int x){return x+2;}\\n' > \"$ev\"\n"
                 "printf '%s\\twrong\\texpr-O0\\tbytes from 0: 11 22 33 44, clang'\"'\"'s ff 22 33 44\\tint big_add(int x){return x+2;}\\n' >> \"$ev\"\n"
                 "printf 'expr:tok-%%s-mul\\twrong\\texpr-O0\\tbytes from 12: aa bb cc dd, clang'\"'\"'s 00 bb cc dd\\tint big_mul(int y){return y*3;}\\n' \"$seed\" >> \"$ev\"\n"
                 "printf 'expr:tok-%%s-ref\\treference\\tclang\\tclang crashed with signal 11\\tint crash_ref(void){return 0;}\\n' \"$seed\" >> \"$ev\"\n"
                 "printf 'total\\t20\\t19\\n' >> \"$ev\"\n"
                 "exit 1\n",
                 wide_token, wide_token, wide_token);
        ok = ok && write_str(fake_gen, gen_script) && chmod(fake_gen, 0755) == 0;

        char s0[PATH_MAX], s1[PATH_MAX], s2[PATH_MAX];
        char r1[PATH_MAX], r2[PATH_MAX];
        snprintf(s0, sizeof(s0), "%s/run1-slot0", root);
        snprintf(s1, sizeof(s1), "%s/run1-slot1", root);
        snprintf(s2, sizeof(s2), "%s/run2-slot0", root);
        snprintf(r1, sizeof(r1), "%s/report1", root);
        snprintf(r2, sizeof(r2), "%s/report2", root);

        char* run1_0[] = {
            (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "111111", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", fake_gen, "--tools", "gen",
            "--max-batches", "2", "--out-dir", s0, "--revision", "rev111", NULL,
        };
        char* run1_1[] = {
            (char*)search_bin, "run", "--slot", "1", "--attempt", "1", "--seed", "222222", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", fake_gen, "--tools", "gen",
            "--max-batches", "2", "--out-dir", s1, "--revision", "rev111", NULL,
        };
        ok = ok && expect_check(run_cmd(run1_0, NULL) == 0, "run1 slot0 succeeds");
        ok = ok && expect_check(run_cmd(run1_1, NULL) == 0, "run1 slot1 succeeds");

        char rtsv_path[PATH_MAX], ctsv_path[PATH_MAX];
        snprintf(rtsv_path, sizeof(rtsv_path), "%s/run.tsv", s0);
        snprintf(ctsv_path, sizeof(ctsv_path), "%s/candidates.tsv", s0);
        char* const r0_txt = read_all(rtsv_path, NULL);
        char* const c0_txt = read_all(ctsv_path, NULL);
        ok = ok && expect_check(r0_txt != NULL &&
                                strstr(r0_txt, "incomplete_batches\t0\n") != NULL &&
                                strstr(r0_txt, "known_gap\t2\n") != NULL &&
                                strstr(r0_txt, "reference_crash\t2\n") != NULL &&
                                strstr(r0_txt, "new_reportable_hits\t4\n") != NULL &&
                                strstr(r0_txt, "unique_candidates\t2\n") != NULL &&
                                strstr(r0_txt, "shrunk_candidates\t2\n") != NULL,
                                "two same-mode byte errors both survive discovery & shrinking alongside co-occurring known refusal");
        ok = ok && expect_check(c0_txt != NULL && strstr(c0_txt, wide_token) != NULL,
                                ">512-byte wide token preserved untruncated in candidates.tsv");
        free(r0_txt);
        free(c0_txt);

        char* rep1[] = {
            (char*)search_bin, "report", "--plan", tsv_busy, "--in-dir", s0, "--in-dir", s1,
            "--api-base", api_base, "--out-dir", r1, NULL,
        };
        ok = ok && expect_check(run_cmd(rep1, NULL) == 0, "report run1 succeeds");
        ok = ok && expect_check(mock_issue_count(&mock) == 2, "run1 opens EXACTLY 2 issues for 2 distinct same-mode byte errors across 2 slots");
        char rep1_tsv_path[PATH_MAX];
        snprintf(rep1_tsv_path, sizeof(rep1_tsv_path), "%s/report.tsv", r1);
        char* const rep1_txt = read_all(rep1_tsv_path, NULL);
        ok = ok && expect_check(rep1_txt != NULL &&
                                strstr(rep1_txt, "# run_status\tcomplete\n") != NULL &&
                                strstr(rep1_txt, "\topened\t#1\t4\twf_gen\twrong\texpr-O0\t") != NULL &&
                                strstr(rep1_txt, "\topened\t#2\t4\twf_gen\twrong\texpr-O0\t") != NULL,
                                "report1 opens #1 and #2 in same expr-O0 mode with 4 hits each and run_status=complete");
        free(rep1_txt);

        char issue1_path[PATH_MAX], issue2_path[PATH_MAX];
        snprintf(issue1_path, sizeof(issue1_path), "%s/1.json", mock.issues_dir);
        snprintf(issue2_path, sizeof(issue2_path), "%s/2.json", mock.issues_dir);
        char* const issue1 = read_all(issue1_path, NULL);
        char* const issue2 = read_all(issue2_path, NULL);
        ok = ok && expect_check(issue1 != NULL && issue2 != NULL &&
                                strstr(issue1, "<!-- buster-search-key: ") != NULL &&
                                strstr(issue1, "int f_add(int x){return x+2;}") != NULL &&
                                strstr(issue1, wide_token) != NULL &&
                                strstr(issue1, "buster-unified cc --host-tier=v3") != NULL &&
                                strstr(issue2, "int f_mul(int y){return y*3;}") != NULL,
                                "issue #1 and #2 bodies hold distinct shrunk reproducers, wide token, and #7187 command");
        free(issue1);
        free(issue2);

        // Run 2 (next hourly run, fresh seed 333333, both open): ZERO duplicates!
        char* run2_0[] = {
            (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "333333", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", fake_gen, "--tools", "gen",
            "--max-batches", "1", "--out-dir", s2, "--revision", "rev222", NULL,
        };
        char* rep2[] = {
            (char*)search_bin, "report", "--in-dir", s2, "--api-base", api_base, "--out-dir", r2, NULL,
        };
        ok = ok && expect_check(run_cmd(run2_0, NULL) == 0, "run2 succeeds");
        ok = ok && expect_check(run_cmd(rep2, NULL) == 0, "report run2 succeeds");
        ok = ok && expect_check(mock_issue_count(&mock) == 2, "run2 creates ZERO duplicate issues while #1 and #2 are open");
        char rep2_tsv_path[PATH_MAX];
        snprintf(rep2_tsv_path, sizeof(rep2_tsv_path), "%s/report.tsv", r2);
        char* const rep2_txt = read_all(rep2_tsv_path, NULL);
        ok = ok && expect_check(rep2_txt != NULL &&
                                strstr(rep2_txt, "\talready_open\t#1\t") != NULL &&
                                strstr(rep2_txt, "\talready_open\t#2\t") != NULL,
                                "report2 records already_open for both #1 and #2");
        free(rep2_txt);

        // -------------------------------------------------------------------
        // Test 3: Real compiled wf_gen:
        //   3a) Two distinct same-mode (`init-O0`) planted faults (`static short` vs `static float`)
        //       behind `#7187` `buster cc` -> 2 issues on run 1, 0 duplicates on run 2 (fresh seed).
        //   3b) Real `wf_gen fault batch` (`GEN_BESIDE`) -> 1 issue whose extracted `## Replay` command
        //       reproduces `beside` standalone directly from the published issue JSON.
        // -------------------------------------------------------------------
        if (ok && real_wf_gen != NULL && access(real_wf_gen, X_OK) == 0)
        {
            char* const abs_gen = realpath(real_wf_gen, NULL);
            const char* const gen_path = abs_gen != NULL ? abs_gen : real_wf_gen;
            char two_stub[PATH_MAX], two_modes[PATH_MAX];
            snprintf(two_stub, sizeof(two_stub), "%s/buster-twofaults", root);
            snprintf(two_modes, sizeof(two_modes), "%s/two-modes.tsv", root);
            static const char two_script[] =
                "#!/bin/bash\n"
                "set -euo pipefail\n"
                "sub=\"$1\"; shift\n"
                "[ \"$sub\" = \"cc\" ] || exit 2\n"
                "shift\n"
                "args=()\n"
                "tmpc=\"\"\n"
                "trap '[ -n \"$tmpc\" ] && rm -f \"$tmpc\"' EXIT\n"
                "for a in \"$@\"; do\n"
                "  if [[ \"$a\" == *.c ]]; then\n"
                "    tmpc=\"$(mktemp /tmp/wf_two_XXXXXX.c)\"\n"
                "    sed -e \"/short o/s/'a'/'b'/g\" -e \"/float o/s/'a'/'b'/g\" \"$a\" > \"$tmpc\"\n"
                "    args+=(\"$tmpc\")\n"
                "  else\n"
                "    args+=(\"$a\")\n"
                "  fi\n"
                "done\n"
                "clang \"${args[@]}\"\n";
            char ttable[4096];
            snprintf(ttable, sizeof(ttable),
                     "v3/base/plain\tO0\t%s\tcc\t-O0\n"
                     "v3/base/plain\tO1\t%s\tcc\t-O1\n"
                     "v3/base/plain\tO2\t%s\tcc\t-O2\n"
                     "v3/base/plain\tO3\t%s\tcc\t-O3\n",
                     two_stub, two_stub, two_stub, two_stub);
            ok = ok && write_str(two_stub, two_script) && chmod(two_stub, 0755) == 0 && write_str(two_modes, ttable);

            char rs1[PATH_MAX], rs2[PATH_MAX], rr1[PATH_MAX], rr2[PATH_MAX];
            snprintf(rs1, sizeof(rs1), "%s/real-two-run1", root);
            snprintf(rs2, sizeof(rs2), "%s/real-two-run2", root);
            snprintf(rr1, sizeof(rr1), "%s/real-two-rep1", root);
            snprintf(rr2, sizeof(rr2), "%s/real-two-rep2", root);
            const uint32_t before_two = mock_issue_count(&mock);
            char* rcmd1[] = {
                (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "50501", "--budget", "30", "--jobs", "2",
                "--host", "v3", "--modes", two_modes, "--wf-gen", (char*)gen_path,
                "--tools", "gen", "--max-batches", "1", "--batch-cases", "60", "--out-dir", rs1, "--revision", "realrev1", NULL,
            };
            char* rcmd2[] = {
                (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "60602", "--budget", "30", "--jobs", "2",
                "--host", "v3", "--modes", two_modes, "--wf-gen", (char*)gen_path,
                "--tools", "gen", "--max-batches", "1", "--batch-cases", "60", "--out-dir", rs2, "--revision", "realrev2", NULL,
            };
            char* rrep1[] = { (char*)search_bin, "report", "--in-dir", rs1, "--api-base", api_base, "--out-dir", rr1, NULL };
            char* rrep2[] = { (char*)search_bin, "report", "--in-dir", rs2, "--api-base", api_base, "--out-dir", rr2, NULL };
            ok = ok && expect_check(run_cmd(rcmd1, NULL) == 0, "real wf_gen two-fault run1 succeeds");
            ok = ok && expect_check(run_cmd(rrep1, NULL) == 0, "real wf_gen two-fault report1 succeeds");
            const uint32_t after_two1 = mock_issue_count(&mock);
            ok = ok && expect_check(after_two1 == before_two + 2, "real wf_gen opens EXACTLY 2 issues for 2 distinct same-mode faults");
            ok = ok && expect_check(run_cmd(rcmd2, NULL) == 0, "real wf_gen two-fault run2 (new seed) succeeds");
            ok = ok && expect_check(run_cmd(rrep2, NULL) == 0, "real wf_gen two-fault report2 succeeds");
            ok = ok && expect_check(mock_issue_count(&mock) == after_two1, "real wf_gen two-fault opens ZERO duplicates on run2");

            // 3b: Real `wf_gen fault batch` (`GEN_BESIDE`) replayed from the published issue body alone!
            char batch_stub[PATH_MAX], batch_modes[PATH_MAX], bs1[PATH_MAX], br1[PATH_MAX], replay_log[PATH_MAX];
            snprintf(batch_stub, sizeof(batch_stub), "%s/buster-fault-batch", root);
            snprintf(batch_modes, sizeof(batch_modes), "%s/batch-modes.tsv", root);
            snprintf(bs1, sizeof(bs1), "%s/real-batch-run1", root);
            snprintf(br1, sizeof(br1), "%s/real-batch-rep1", root);
            snprintf(replay_log, sizeof(replay_log), "%s/real-batch-replay.log", root);
            char bscript[4096];
            snprintf(bscript, sizeof(bscript),
                     "#!/bin/sh\n"
                     "set -e\n"
                     "sub=\"$1\"; shift\n"
                     "if [ \"$sub\" != \"cc\" ]; then exit 2; fi\n"
                     "shift\n"
                     "exec \"%s\" fault batch clang \"$@\"\n",
                     gen_path);
            char btable[4096];
            snprintf(btable, sizeof(btable),
                     "v3/base/plain\tO0\t%s\tcc\t-O0\n"
                     "v3/base/plain\tO1\t%s\tcc\t-O1\n"
                     "v3/base/plain\tO2\t%s\tcc\t-O2\n"
                     "v3/base/plain\tO3\t%s\tcc\t-O3\n",
                     batch_stub, batch_stub, batch_stub, batch_stub);
            ok = ok && write_str(batch_stub, bscript) && chmod(batch_stub, 0755) == 0 && write_str(batch_modes, btable);

            const uint32_t before_batch = mock_issue_count(&mock);
            char* bcmd[] = {
                (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "50501", "--budget", "30", "--jobs", "2",
                "--host", "v3", "--modes", batch_modes, "--wf-gen", (char*)gen_path,
                "--tools", "gen", "--max-batches", "1", "--batch-cases", "30", "--out-dir", bs1, "--revision", "batchrev1", NULL,
            };
            char* brep[] = { (char*)search_bin, "report", "--in-dir", bs1, "--api-base", api_base, "--out-dir", br1, NULL };
            ok = ok && expect_check(run_cmd(bcmd, NULL) == 0, "real wf_gen fault batch run succeeds");
            ok = ok && expect_check(run_cmd(brep, NULL) == 0, "real wf_gen fault batch report succeeds");
            const uint32_t after_batch = mock_issue_count(&mock);
            ok = ok && expect_check(after_batch == before_batch + 1, "real wf_gen fault batch opens EXACTLY 1 beside issue");
            if (ok)
            {
                char bissue_path[PATH_MAX];
                snprintf(bissue_path, sizeof(bissue_path), "%s/%u.json", mock.issues_dir, after_batch);
                char* const bissue = read_all(bissue_path, NULL);
                char replay_cmd[4096];
                const bool got_replay = extract_replay_cmd_from_issue_json(bissue, replay_cmd, sizeof(replay_cmd));
                ok = ok && expect_check(got_replay && strstr(replay_cmd, " run --mode ") != NULL && strstr(replay_cmd, " --seed ") != NULL,
                                        "beside issue body contains executable batch replay command");
                if (ok)
                {
                    char* sh_argv[] = { "/bin/sh", "-c", replay_cmd, NULL };
                    const int rrc = run_cmd(sh_argv, replay_log);
                    char* const rlog = read_all(replay_log, NULL);
                    ok = ok && expect_check(rrc != 0 && rlog != NULL && strstr(rlog, "beside") != NULL,
                                            "replaying beside command extracted from issue body reproduces GEN_BESIDE");
                    free(rlog);
                }
                free(bissue);
            }
            free(abs_gen);
        }

        // -------------------------------------------------------------------
        // Test 4: Real wf_tokfuzz in-context confirmation (quoted header, crashing clang,
        // missing clang setup-error) + reportable `bad-outcome` observation.
        // -------------------------------------------------------------------
        char crash_clang[PATH_MAX];
        snprintf(crash_clang, sizeof(crash_clang), "%s/crash-clang", root);
        ok = ok && write_str(crash_clang, "#!/bin/sh\nkill -SEGV $$\n") && chmod(crash_clang, 0755) == 0;

        if (ok && real_wf_tokfuzz != NULL && access(real_wf_tokfuzz, X_OK) == 0)
        {
            char tf_dir[PATH_MAX], tf_hdr[PATH_MAX], tf_src[PATH_MAX], tf_units[PATH_MAX];
            char tf_ok_cc[PATH_MAX], tf_refuse_opt[PATH_MAX], tf_modes[PATH_MAX];
            snprintf(tf_dir, sizeof(tf_dir), "%s/tf_quoted", root);
            snprintf(tf_hdr, sizeof(tf_hdr), "%s/pairs.h", tf_dir);
            snprintf(tf_src, sizeof(tf_src), "%s/unit.c", tf_dir);
            snprintf(tf_units, sizeof(tf_units), "%s/tf-units.tsv", root);
            snprintf(tf_ok_cc, sizeof(tf_ok_cc), "%s/tf-cc-ok", root);
            snprintf(tf_refuse_opt, sizeof(tf_refuse_opt), "%s/tf-opt-refuse", root);
            snprintf(tf_modes, sizeof(tf_modes), "%s/tf-modes.tsv", root);
            ok = ok && mkdir(tf_dir, 0755) == 0 &&
                 write_str(tf_hdr, "#define PAIR_VAL 42\n") &&
                 write_str(tf_src, "#include \"pairs.h\"\nint a = PAIR_VAL;\nint b = 1 + 2;\nint c = 3 + 4;\nint f(void) { return a + b + c; }\n") &&
                 write_str(tf_ok_cc, "#!/bin/sh\nexec clang \"$@\"\n") && chmod(tf_ok_cc, 0755) == 0 &&
                 write_str(tf_refuse_opt,
                           "#!/bin/sh\n"
                           "printf 'error: -fPIE is incompatible with -O0 fallback emission\\n' >&2\n"
                           "exit 1\n") && chmod(tf_refuse_opt, 0755) == 0;
            char urow[PATH_MAX + 64];
            snprintf(urow, sizeof(urow), "quoted/unit\t%s\n", tf_src);
            char tfmtable[4096];
            snprintf(tfmtable, sizeof(tfmtable),
                     "v3/base/pie\tO0\t%s\t-O0\n"
                     "v3/base/pie\tO1\t%s\t-O1\n"
                     "v3/base/pie\tO2\t%s\t-O2\n"
                     "v3/base/pie\tO3\t%s\t-O3\n",
                     tf_ok_cc, tf_refuse_opt, tf_refuse_opt, tf_refuse_opt);
            ok = ok && write_str(tf_units, urow) && write_str(tf_modes, tfmtable);

            // 4a: Quoted-header control -> confirmed as refused -> known_gap (ZERO false reportable splits!)
            char tf_s_ok[PATH_MAX], tf_r_ok[PATH_MAX], tf_e_ok[PATH_MAX];
            snprintf(tf_s_ok, sizeof(tf_s_ok), "%s/tf-quoted-ok", root);
            snprintf(tf_r_ok, sizeof(tf_r_ok), "%s/run.tsv", tf_s_ok);
            snprintf(tf_e_ok, sizeof(tf_e_ok), "%s/events.tsv", tf_s_ok);
            char* tf_cmd_ok[] = {
                (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "77771", "--budget", "10", "--jobs", "1",
                "--host", "v3", "--modes", tf_modes, "--wf-tokfuzz", (char*)real_wf_tokfuzz, "--tokfuzz-list", tf_units,
                "--clang", "clang", "--gcc", "gcc", "--tools", "tokfuzz", "--max-batches", "1", "--out-dir", tf_s_ok, NULL,
            };
            ok = ok && expect_check(run_cmd(tf_cmd_ok, NULL) == 0, "real wf_tokfuzz quoted-header control runs");
            char* const t_ok = read_all(tf_r_ok, NULL);
            char* const e_ok = read_all(tf_e_ok, NULL);
            ok = ok && expect_check(t_ok != NULL && e_ok != NULL &&
                                    strstr(t_ok, "unique_candidates\t0\n") != NULL &&
                                    strstr(t_ok, "setup_errors\t0\n") != NULL &&
                                    strstr(t_ok, "known_gap\t0\n") == NULL &&
                                    strstr(e_ok, "\trefused\t") != NULL,
                                    "real wf_tokfuzz resolves quoted local header -> refused/known_gap with ZERO false splits");
            free(t_ok);
            free(e_ok);

            // 4b: Crashing reference -> reference_crash (ZERO candidates)
            char tf_s_crash[PATH_MAX], tf_r_crash[PATH_MAX];
            snprintf(tf_s_crash, sizeof(tf_s_crash), "%s/tf-quoted-crash", root);
            snprintf(tf_r_crash, sizeof(tf_r_crash), "%s/run.tsv", tf_s_crash);
            char* tf_cmd_crash[] = {
                (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "77771", "--budget", "10", "--jobs", "1",
                "--host", "v3", "--modes", tf_modes, "--wf-tokfuzz", (char*)real_wf_tokfuzz, "--tokfuzz-list", tf_units,
                "--clang", crash_clang, "--gcc", "gcc", "--tools", "tokfuzz", "--max-batches", "1", "--out-dir", tf_s_crash, NULL,
            };
            ok = ok && expect_check(run_cmd(tf_cmd_crash, NULL) == 0, "real wf_tokfuzz crashing-clang run succeeds");
            char* const t_cr = read_all(tf_r_crash, NULL);
            ok = ok && expect_check(t_cr != NULL &&
                                    strstr(t_cr, "unique_candidates\t0\n") != NULL &&
                                    strstr(t_cr, "reference_crash\t0\n") == NULL,
                                    "real wf_tokfuzz isolates SIGSEGV reference as reference_crash");
            free(t_cr);

            // 4c: Missing reference -> setup_errors + incomplete_batches (ZERO candidates)
            char tf_s_miss[PATH_MAX], tf_r_miss[PATH_MAX];
            snprintf(tf_s_miss, sizeof(tf_s_miss), "%s/tf-quoted-miss", root);
            snprintf(tf_r_miss, sizeof(tf_r_miss), "%s/run.tsv", tf_s_miss);
            char* tf_cmd_miss[] = {
                (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "77771", "--budget", "10", "--jobs", "1",
                "--host", "v3", "--modes", tf_modes, "--wf-tokfuzz", (char*)real_wf_tokfuzz, "--tokfuzz-list", tf_units,
                "--clang", "/nonexistent-search-clang", "--gcc", "gcc", "--tools", "tokfuzz", "--max-batches", "1", "--out-dir", tf_s_miss, NULL,
            };
            ok = ok && expect_check(run_cmd(tf_cmd_miss, NULL) == 0, "real wf_tokfuzz missing-clang run finishes");
            char* const t_ms = read_all(tf_r_miss, NULL);
            ok = ok && expect_check(t_ms != NULL &&
                                    strstr(t_ms, "unique_candidates\t0\n") != NULL &&
                                    strstr(t_ms, "setup_errors\t0\n") == NULL &&
                                    strstr(t_ms, "incomplete_batches\t0\n") == NULL,
                                    "real wf_tokfuzz missing reference flags setup_errors and incomplete_batches, not defect");
            free(t_ms);
        }

        // 4d: `bad-outcome` observation MUST be reportable and open an issue (not dropped as new_refused).
        char fake_bad[PATH_MAX], bad_list[PATH_MAX], bad_slot[PATH_MAX], bad_rep[PATH_MAX];
        snprintf(fake_bad, sizeof(fake_bad), "%s/fake_bad_outcome", root);
        snprintf(bad_list, sizeof(bad_list), "%s/bad-units.tsv", root);
        snprintf(bad_slot, sizeof(bad_slot), "%s/bad-slot", root);
        snprintf(bad_rep, sizeof(bad_rep), "%s/bad-rep", root);
        ok = ok && write_str(bad_list, "u/a\t/dev/null\n") &&
             write_str(fake_bad,
                       "#!/bin/sh\n"
                       "ev=\"\"\n"
                       "while [ $# -gt 0 ]; do\n"
                       "  if [ \"$1\" = \"--events\" ]; then ev=\"$2\"; shift 2; else shift; fi\n"
                       "done\n"
                       "printf '1:u/a:0\\tbad-outcome\\tbad-outcome\\tcc=rc=42 | opt=rc=0\\tint bad_out(void){return 0;}\\n' > \"$ev\"\n"
                       "printf 'total\\t1\\t1\\n' >> \"$ev\"\n"
                       "exit 1\n") && chmod(fake_bad, 0755) == 0;
        const uint32_t before_bad = mock_issue_count(&mock);
        char* bad_cmd[] = {
            (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "77774", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-tokfuzz", fake_bad, "--tokfuzz-list", bad_list,
            "--tools", "tokfuzz", "--max-batches", "1", "--out-dir", bad_slot, NULL,
        };
        char* bad_rcmd[] = { (char*)search_bin, "report", "--in-dir", bad_slot, "--api-base", api_base, "--out-dir", bad_rep, NULL };
        ok = ok && expect_check(run_cmd(bad_cmd, NULL) == 0, "bad-outcome run succeeds");
        ok = ok && expect_check(run_cmd(bad_rcmd, NULL) == 0, "bad-outcome report succeeds");
        ok = ok && expect_check(mock_issue_count(&mock) == before_bad + 1, "bad-outcome opens a reportable issue");

        // -------------------------------------------------------------------
        // Test 5: Completeness, timeout observation preservation, missing slots + highest-attempt
        // dedup, binary wf_fuzz artifact JSON upload, multi-page REST + \b/\f/\u0000 + failed POST.
        // -------------------------------------------------------------------

        // 5a: Timed-out batch preserves already-written observation AND marks incomplete_batches=1.
        char slow_gen[PATH_MAX], slow_slot[PATH_MAX];
        snprintf(slow_gen, sizeof(slow_gen), "%s/slow_wf_gen", root);
        snprintf(slow_slot, sizeof(slow_slot), "%s/slow-slot", root);
        ok = ok && write_str(slow_gen,
                             "#!/bin/sh\n"
                             "ev=\"\"\n"
                             "while [ $# -gt 0 ]; do\n"
                             "  if [ \"$1\" = \"--events\" ]; then ev=\"$2\"; shift 2; else shift; fi\n"
                             "done\n"
                             "printf 'expr:slow1\\twrong\\texpr-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tint slow_obs(void){return 9;}\\n' > \"$ev\"\n"
                             "sleep 10\n") && chmod(slow_gen, 0755) == 0;
        char* slow_cmd[] = {
            (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "88881", "--budget", "3", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", slow_gen, "--tools", "gen",
            "--max-batches", "1", "--out-dir", slow_slot, NULL,
        };
        ok = ok && expect_check(run_cmd(slow_cmd, NULL) == 0, "timed-out batch exits cleanly");
        char slow_run_path[PATH_MAX];
        snprintf(slow_run_path, sizeof(slow_run_path), "%s/run.tsv", slow_slot);
        char* const sl_txt = read_all(slow_run_path, NULL);
        ok = ok && expect_check(sl_txt != NULL &&
                                strstr(sl_txt, "incomplete_batches\t1\n") != NULL &&
                                strstr(sl_txt, "unique_candidates\t1\n") != NULL,
                                "timed-out batch preserves already-written observation and records incomplete_batches=1");
        free(sl_txt);

        // 5b: Missing slot against --plan (2 expected slots, only slot 0 present in attempts 1 and 2).
        char att_root[PATH_MAX], att1_dir[PATH_MAX], att2_dir[PATH_MAX], att_rep[PATH_MAX];
        snprintf(att_root, sizeof(att_root), "%s/att-slots", root);
        snprintf(att1_dir, sizeof(att1_dir), "%s/search-slot-77-0-1", att_root);
        snprintf(att2_dir, sizeof(att2_dir), "%s/search-slot-77-0-2", att_root);
        snprintf(att_rep, sizeof(att_rep), "%s/att-report", root);
        ok = ok && mkdir(att_root, 0755) == 0 && mkdir(att1_dir, 0755) == 0 && mkdir(att2_dir, 0755) == 0;
        ok = ok && write_str(att1_dir[0] != '\0' ? (snprintf(rtsv_path, sizeof(rtsv_path), "%s/run.tsv", att1_dir), rtsv_path) : "",
                             "slot\t0\nattempt\t1\ncomplete_batches\t1\nincomplete_batches\t0\nsetup_errors\t0\ncases_total\t10\ncases_compared\t10\ncpu_hours\t0.01\n") &&
             write_str((snprintf(ctsv_path, sizeof(ctsv_path), "%s/candidates.tsv", att1_dir), ctsv_path),
                       "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n");
        ok = ok && write_str((snprintf(rtsv_path, sizeof(rtsv_path), "%s/run.tsv", att2_dir), rtsv_path),
                             "slot\t0\nattempt\t2\ncomplete_batches\t2\nincomplete_batches\t0\nsetup_errors\t0\ncases_total\t20\ncases_compared\t20\ncpu_hours\t0.02\n") &&
             write_str((snprintf(ctsv_path, sizeof(ctsv_path), "%s/candidates.tsv", att2_dir), ctsv_path),
                       "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n"
                       "aaaa1111bbbb2222cccc3333dddd4444\t3\twf_gen\twrong\texpr-O0\tv3/base/plain\tv3/base/plain\tO0\tbuster cc -O0\texpr:att2\tatt2 msg\tatt2 msg\t1\t10\texpr\t1..10\twf_gen replay expr:att2\tint att2(void){return 2;}\n");
        char* att_cmd[] = {
            (char*)search_bin, "report", "--plan", tsv_busy, "--in-root", att_root,
            "--api-base", api_base, "--dry-run", "--out-dir", att_rep, NULL,
        };
        ok = ok && expect_check(run_cmd(att_cmd, NULL) == 0, "report with --plan and multi-attempt slot succeeds");
        char att_rep_tsv[PATH_MAX];
        snprintf(att_rep_tsv, sizeof(att_rep_tsv), "%s/report.tsv", att_rep);
        char* const att_txt = read_all(att_rep_tsv, NULL);
        ok = ok && expect_check(att_txt != NULL &&
                                strstr(att_txt, "# run_status\tincomplete\n") != NULL &&
                                strstr(att_txt, "# expected_slots\t2\n") != NULL &&
                                strstr(att_txt, "# received_slots\t1\n") != NULL &&
                                strstr(att_txt, "# missing_slots\t1\n") != NULL &&
                                strstr(att_txt, "aaaa1111bbbb2222cccc3333dddd4444\twould_open\t") != NULL,
                                "report detects missing slot against --plan and selects attempt 2 over attempt 1");
        free(att_txt);

        // 5c: Binary wf_fuzz crash artifact (0x00, 0xFF, 0x80) encodes safely to JSON with ASan SUMMARY frame.
        char fake_fuzz[PATH_MAX], fuzz_corpus[PATH_MAX], fuzz_slot[PATH_MAX], fuzz_rep[PATH_MAX];
        snprintf(fake_fuzz, sizeof(fake_fuzz), "%s/fake_wf_fuzz", root);
        snprintf(fuzz_corpus, sizeof(fuzz_corpus), "%s/fuzz-corpus", root);
        snprintf(fuzz_slot, sizeof(fuzz_slot), "%s/fuzz-slot", root);
        snprintf(fuzz_rep, sizeof(fuzz_rep), "%s/fuzz-rep", root);
        ok = ok && mkdir(fuzz_corpus, 0755) == 0 && write_str((snprintf(rtsv_path, sizeof(rtsv_path), "%s/s0", fuzz_corpus), rtsv_path), "int x;\n");
        ok = ok && write_str(fake_fuzz,
                             "#!/bin/sh\n"
                             "pref=\"\"\n"
                             "for a in \"$@\"; do\n"
                             "  case \"$a\" in\n"
                             "    -artifact_prefix=*) pref=\"${a#-artifact_prefix=}\" ;;\n"
                             "    -minimize_crash=1) exit 0 ;;\n"
                             "  esac\n"
                             "done\n"
                             "printf 'int\\000\\377\\200\\n' > \"${pref}crash-bin01\"\n"
                             "printf 'ERROR: AddressSanitizer: heap-buffer-overflow on address 0x1234\\n' >&2\n"
                             "printf 'SUMMARY: AddressSanitizer: heap-buffer-overflow src/buster/compiler/lex.c:42 in wf_lex_block\\n' >&2\n"
                             "exit 1\n") && chmod(fake_fuzz, 0755) == 0;
        const uint32_t before_fuzz = mock_issue_count(&mock);
        char* fuzz_cmd[] = {
            (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "88882", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-fuzz", fake_fuzz, "--corpus", fuzz_corpus,
            "--tools", "fuzz", "--max-batches", "1", "--out-dir", fuzz_slot, NULL,
        };
        char* fuzz_rcmd[] = { (char*)search_bin, "report", "--in-dir", fuzz_slot, "--api-base", api_base, "--out-dir", fuzz_rep, NULL };
        ok = ok && expect_check(run_cmd(fuzz_cmd, NULL) == 0, "binary wf_fuzz run succeeds");
        ok = ok && expect_check(run_cmd(fuzz_rcmd, NULL) == 0, "binary wf_fuzz report uploads valid UTF-8 JSON");
        const uint32_t after_fuzz = mock_issue_count(&mock);
        ok = ok && expect_check(after_fuzz == before_fuzz + 1, "binary wf_fuzz artifact opens issue via strict UTF-8 mock");
        if (ok)
        {
            char fissue_path[PATH_MAX];
            snprintf(fissue_path, sizeof(fissue_path), "%s/%u.json", mock.issues_dir, after_fuzz);
            char* const fissue = read_all(fissue_path, NULL);
            ok = ok && expect_check(fissue != NULL &&
                                    strstr(fissue, "base64:") != NULL &&
                                    strstr(fissue, "wf_lex_block") != NULL,
                                    "binary wf_fuzz issue preserves base64 dump and ASan SUMMARY function");
            free(fissue);
        }

        // 5d: Multi-page REST pagination (100 \b/\f/\u0000 issues on page 1, real issues on page 2) +
        // 422 on one POST does not abort subsequent candidates or drop report.tsv/summary.md.
        char pg_slot[PATH_MAX], pg_rep[PATH_MAX];
        snprintf(pg_slot, sizeof(pg_slot), "%s/paged-slot", root);
        snprintf(pg_rep, sizeof(pg_rep), "%s/paged-rep", root);
        ok = ok && mkdir(pg_slot, 0755) == 0;
        // Extract key of issue #1 from report1 so we verify page-2 deduplication against #1!
        char* const rep1_again = read_all(rep1_tsv_path, NULL);
        char open_key[80] = { 0 };
        if (rep1_again != NULL)
        {
            const char* p = strstr(rep1_again, "\topened\t#1\t");
            if (p != NULL)
            {
                const char* ls = p;
                while (ls > rep1_again && ls[-1] != '\n')
                {
                    ls -= 1;
                }
                const size_t klen = (size_t)(p - ls);
                if (klen > 0 && klen < sizeof(open_key))
                {
                    memcpy(open_key, ls, klen);
                    open_key[klen] = '\0';
                }
            }
            free(rep1_again);
        }
        char pg_cands[4096];
        snprintf(pg_cands, sizeof(pg_cands),
                 "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n"
                 "%s\t1\twf_gen\twrong\texpr-O0\tv3/base/plain\tv3/base/plain\tO0\tbuster cc -O0\texpr:open1\topen msg\topen msg\t1\t1\texpr\t1..1\twf_gen replay expr:open1\tint open1(void){return 1;}\n"
                 "11112222333344445555666677778888\t1\twf_gen\twrong\texpr-O0\tv3/base/plain\tv3/base/plain\tO0\tbuster cc -O0\texpr:fail422\tfail422 msg\tfail422 msg\t1\t1\texpr\t1..1\twf_gen replay expr:fail422\tint f422(void){return 422;}\n"
                 "99998888777766665555444433332222\t1\twf_gen\twrong\texpr-O0\tv3/base/plain\tv3/base/plain\tO0\tbuster cc -O0\texpr:after422\tafter422 msg\tafter422 msg\t1\t1\texpr\t1..1\twf_gen replay expr:after422\tint faft(void){return 201;}\n",
                 open_key);
        ok = ok && write_str((snprintf(rtsv_path, sizeof(rtsv_path), "%s/run.tsv", pg_slot), rtsv_path),
                             "slot\t0\nattempt\t1\ncomplete_batches\t1\nincomplete_batches\t0\nsetup_errors\t0\ncases_total\t3\ncases_compared\t3\ncpu_hours\t0.01\n") &&
             write_str((snprintf(ctsv_path, sizeof(ctsv_path), "%s/candidates.tsv", pg_slot), ctsv_path), pg_cands) &&
             write_str(mock.rest_mode_file, "paged\n") &&
             write_str(mock.post_fail_file, "fail1\n");
        const uint32_t before_pg = mock_issue_count(&mock);
        char* pg_cmd[] = { (char*)search_bin, "report", "--in-dir", pg_slot, "--api-base", api_base, "--out-dir", pg_rep, NULL };
        const int pg_rc = run_cmd(pg_cmd, NULL);
        ok = ok && expect_check(pg_rc != 0, "report exits non-zero when one POST returns 422");
        ok = ok && expect_check(mock_issue_count(&mock) == before_pg + 1, "candidate after failed 422 POST still opens cleanly");
        char pg_rep_tsv[PATH_MAX], pg_sum[PATH_MAX];
        snprintf(pg_rep_tsv, sizeof(pg_rep_tsv), "%s/report.tsv", pg_rep);
        snprintf(pg_sum, sizeof(pg_sum), "%s/summary.md", pg_rep);
        char* const pg_txt = read_all(pg_rep_tsv, NULL);
        char* const pg_stxt = read_all(pg_sum, NULL);
        ok = ok && expect_check(pg_txt != NULL && pg_stxt != NULL &&
                                strstr(pg_txt, "\talready_open\t#1\t") != NULL &&
                                strstr(pg_txt, "11112222333344445555666677778888\tpost_failed\t") != NULL &&
                                strstr(pg_txt, "99998888777766665555444433332222\topened\t") != NULL,
                                "multi-page REST with \\b/\\f/\\u0000 deduplicates page-2 #1 and writes report.tsv + summary.md on POST error");
        free(pg_txt);
        free(pg_stxt);

        mock_stop(&mock);
    }
    if (root != NULL)
    {
        rm_tree(root);
    }
    printf("search e2e planted-fault proof: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
