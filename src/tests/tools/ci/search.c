// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// End-to-end G1 proof fixture for src/buster/tools/ci/search.c (#5715):
//   1. GraphQL merge-queue planning over real HTTP (empty -> 8 slots, busy -> 2 slots, error -> fail-safe 2 slots).
//   2. Distinct same-mode wrong answers stay distinct while repeats report EXACTLY ONCE:
//      a) Addition vs multiplication in expr-O0 with co-occurring known refusal, reference crash, #7187 multi-word
//         `buster cc`, and >512-byte wide token preserved untruncated across slots, seeds, and consecutive runs.
//      b) Same-destination literal-type collision control (`static int o0[3] = {1};` vs `{2.9};`, with repeats
//         `{3}` and `{4.5}`) in init-O0 opens 2 issues on run 1 and 0 duplicates on run 2.
//   3. Real compiled `wf_gen`:
//      a) Two independent planted faults in the SAME `init-O0` mode (`short` vs `float` `'a' -> 'b'`) behind a
//         #7187 `buster cc` wrapper open EXACTLY 2 issues on run 1 and ZERO duplicates on run 2 (fresh seed).
//      b) Real `wf_gen fault batch` (`GEN_BESIDE`) opens 1 issue whose extracted `## Replay` command reproduces the
//         `beside` failure standalone directly from the published issue body.
//   4. Real compiled `wf_tokfuzz` in-context confirmation & standalone replay:
//      a) Quoted local header (`#include "pairs.h"`) with O0 accepting / O2 refusing a known gap -> `known_gap`
//         (ZERO false reportable `split`).
//      b) Crashing `--clang` (`SIGSEGV`) -> `reference_crash` (ZERO candidates).
//      c) Missing `--clang` -> `setup_errors` + `incomplete_batches` (ZERO candidates).
//      d) Genuine `split` opens 1 issue whose extracted `## Replay` command (`--unit-file`) reproduces the finding
//         even after the slot directory, work directory, and `tokfuzz-units.tsv` are completely deleted.
//      e) `bad-outcome` observation is reportable and opens an issue (never dropped as `new_refused`).
//   5. Completeness and protocol hardening:
//      a) Real `wf_search_event` writer (src/tests/compiler/search.h) flushes a complete row before a torn
//         unterminated tail and timeout kill: complete row is salvaged, torn tail is ignored, `incomplete_batches=1`.
//      b) Plan-matched partial rerun (same plan, attempt 2 replaces slot 1 -> `complete`, 2/2) vs changed-plan
//         full rerun (stale attempt-1 slots rejected -> `incomplete`, 1/2, `ignored_stale_slots=8`, zero stale leak).
//      c) Binary `wf_fuzz` crash artifact (NUL + invalid UTF-8) encodes as valid JSON with ASan `SUMMARY:` frame.
//      d) Multi-page REST pagination (100 `\b`/`\f`/`\u0000` filler issues on page 1, real issues on page 2) +
//         422 on one `POST` preserves remaining candidates and `report.tsv`/`summary.md`.
//      e) Lost HTTP response after issue creation reconciles by marker without creating a duplicate (1 creation
//         across initial report and rerun); lost response without creation records `unresolved` without retrying.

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

#include "../../compiler/search.h"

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

static char* mock_save_issue(const MockState* m, const char* body, size_t body_len)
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
    }
    return stored;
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
            const bool fail_422 = pfail != NULL && strncmp(pfail, "fail1", 5) == 0;
            const bool drop_saved = pfail != NULL && strncmp(pfail, "drop_saved1", 11) == 0;
            const bool drop_unsaved = pfail != NULL && strncmp(pfail, "drop_unsaved1", 13) == 0;
            free(pfail);
            if (fail_422)
            {
                (void)write_str(m->post_fail_file, "ok\n");
                send_http(fd, 422, "Unprocessable Entity", "{\"message\":\"simulated validation error\"}");
            }
            else if (drop_unsaved)
            {
                (void)write_str(m->post_fail_file, "ok\n");
                // Drop connection immediately without saving or sending a response.
            }
            else if (body_len == 0 || body[0] != '{' || !has_valid_json_utf8(body, body_len))
            {
                send_http(fd, 422, "Unprocessable Entity", "{\"message\":\"invalid utf8 or json\"}");
            }
            else if (drop_saved)
            {
                (void)write_str(m->post_fail_file, "ok\n");
                char* const stored = mock_save_issue(m, body, body_len);
                free(stored);
                // Issue committed on server, then TCP connection closes before sending HTTP response!
            }
            else
            {
                char* const stored = mock_save_issue(m, body, body_len);
                if (stored != NULL)
                {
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

static bool extract_plan_field(const char* plan_text, const char* key, char* out, size_t cap)
{
    bool found = false;
    const size_t klen = strlen(key);
    const char* p = plan_text;
    while (p != NULL && *p != '\0' && !found)
    {
        const char* const nl = strchr(p, '\n');
        const size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
        if (len > klen + 1 && memcmp(p, key, klen) == 0 && p[klen] == '\t')
        {
            const size_t vlen = len - klen - 1;
            if (vlen < cap)
            {
                memcpy(out, p + klen + 1, vlen);
                out[vlen] = '\0';
                found = true;
            }
        }
        p = nl != NULL ? nl + 1 : NULL;
    }
    return found;
}

static bool extract_plan_slot_seed(const char* plan_text, uint32_t slot_id, uint32_t* out_seed)
{
    bool found = false;
    char prefix[32];
    snprintf(prefix, sizeof(prefix), "slot\t%u\t", slot_id);
    const size_t plen = strlen(prefix);
    const char* p = plan_text;
    while (p != NULL && *p != '\0' && !found)
    {
        const char* const nl = strchr(p, '\n');
        if (strncmp(p, prefix, plen) == 0)
        {
            unsigned spare = 0;
            unsigned seed = 0;
            if (sscanf(p + plen, "%u\t%u", &spare, &seed) == 2)
            {
                *out_seed = (uint32_t)seed;
                found = true;
            }
        }
        p = nl != NULL ? nl + 1 : NULL;
    }
    return found;
}

static bool expect_check(bool cond, const char* what)
{
    if (!cond)
    {
        fprintf(stderr, "search-e2e: FAIL: %s\n", what);
    }
    return cond;
}

// Helper mode invoked by Test 5a: uses the real wf_search_event writer from src/tests/compiler/search.h
// to flush one complete event row to a regular file, appends an unterminated torn second row, and then
// sleeps without closing FILE* so search run kills it via wall timeout.
static int run_emit_torn_helper(const char* events_path)
{
    WfSearch s = { .events = events_path };
    int rc = 1;
    if (wf_search_open(&s, 0))
    {
        // Emit row 1 through the real search.h writer (which must flush itself), then append an
        // unterminated torn second row directly to the fd without flushing s.output so removing
        // fflush() from wf_search_event causes this test to lose row 1 and fail.
        wf_search_event(&s, "expr:flushed1", "wrong", "expr-O0",
                        "bytes from 0: 01 02, clang's 03 04",
                        "int flushed_obs(void){return 9;}");
        static const char torn[] = "expr:torn2\twrong\texpr-O0\tbytes from 0: 09, clang's 0a\tint torn_partial(";
        (void)write(fileno(s.output), torn, sizeof(torn) - 1);
        sleep(10);
        (void)wf_search_close(&s);
        rc = 0;
    }
    return rc;
}

static int run_e2e_tests(int argc, char** argv)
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
    char* const self_abs = realpath(argv[0], NULL);
    const char* const self_path = self_abs != NULL ? self_abs : argv[0];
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

        ok = ok && write_str(mock.queue_mode_file, "busy\n");
        char* p_busy[] = {
            (char*)search_bin, "plan", "--revision", "deadbeef", "--run-id", "77", "--attempt", "2",
            "--api-base", api_base, "--out-matrix", mat_busy, "--out-tsv", tsv_busy, NULL,
        };
        ok = ok && expect_check(run_cmd(p_busy, NULL) == 0, "plan busy queue via GraphQL HTTP");
        char* t_busy = read_all(tsv_busy, NULL);
        ok = ok && expect_check(t_busy != NULL && strstr(t_busy, "queue_state\tbusy\n") != NULL && strstr(t_busy, "total_slots\t2\n") != NULL, "busy queue gives 2 guaranteed slots");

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
        // Test 2a: Two independent same-mode byte errors (addition vs multiplication in expr-O0),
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
            (char*)search_bin, "report", "--in-dir", s0, "--in-dir", s1,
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
        // Test 2b: Same-destination literal-type separation (`{1}` vs `{2.9}` on `static int o0[3]`)
        // with repeated copies (`{3}`, `{4.5}`): opens 2 issues on run 1, 0 duplicates on run 2.
        // -------------------------------------------------------------------
        char lit_gen[PATH_MAX], ls1[PATH_MAX], ls2[PATH_MAX], lr1[PATH_MAX], lr2[PATH_MAX];
        snprintf(lit_gen, sizeof(lit_gen), "%s/fake_lit_gen", root);
        snprintf(ls1, sizeof(ls1), "%s/lit-run1", root);
        snprintf(ls2, sizeof(ls2), "%s/lit-run2", root);
        snprintf(lr1, sizeof(lr1), "%s/lit-rep1", root);
        snprintf(lr2, sizeof(lr2), "%s/lit-rep2", root);
        ok = ok && write_str(lit_gen,
                             "#!/bin/sh\n"
                             "set -e\n"
                             "sub=\"$1\"; shift\n"
                             "tok=\"\"\n"
                             "if [ \"$sub\" = \"replay\" ]; then tok=\"$1\"; shift; fi\n"
                             "ev=\"\"\n"
                             "while [ $# -gt 0 ]; do\n"
                             "  if [ \"$1\" = \"--events\" ]; then ev=\"$2\"; shift 2; else shift; fi\n"
                             "done\n"
                             "if [ \"$sub\" = \"replay\" ]; then\n"
                             "  case \"$tok\" in\n"
                             "    init:int*)\n"
                             "      printf 'init:shrunk_int\\twrong\\tinit-O0\\tbytes from 0: 01 00, clang'\"'\"'s 02 00\\tstatic int o0[3] = {1};\\n' > \"$ev\"\n"
                             "      ;;\n"
                             "    *)\n"
                             "      printf 'init:shrunk_dbl\\twrong\\tinit-O0\\tbytes from 0: 02 00, clang'\"'\"'s 03 00\\tstatic int o0[3] = {2.9};\\n' > \"$ev\"\n"
                             "      ;;\n"
                             "  esac\n"
                             "  printf 'total\\t1\\t1\\n' >> \"$ev\"\n"
                             "  exit 1\n"
                             "fi\n"
                             "printf 'init:int_a\\twrong\\tinit-O0\\tbytes from 0: 01 00, clang'\"'\"'s 02 00\\tstatic int o0[3] = {1};\\n' > \"$ev\"\n"
                             "printf 'init:int_b\\twrong\\tinit-O0\\tbytes from 4: 03 00, clang'\"'\"'s 04 00\\tstatic int o1[3] = {3};\\n' >> \"$ev\"\n"
                             "printf 'init:dbl_a\\twrong\\tinit-O0\\tbytes from 0: 02 00, clang'\"'\"'s 03 00\\tstatic int o0[3] = {2.9};\\n' >> \"$ev\"\n"
                             "printf 'init:dbl_b\\twrong\\tinit-O0\\tbytes from 8: 04 00, clang'\"'\"'s 05 00\\tstatic int o1[3] = {4.5};\\n' >> \"$ev\"\n"
                             "printf 'total\\t10\\t10\\n' >> \"$ev\"\n"
                             "exit 1\n") && chmod(lit_gen, 0755) == 0;
        const uint32_t before_lit = mock_issue_count(&mock);
        char* lit_r1[] = {
            (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "12121", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", lit_gen, "--tools", "gen",
            "--max-batches", "1", "--out-dir", ls1, "--revision", "litrev1", NULL,
        };
        char* lit_r2[] = {
            (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "23232", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", lit_gen, "--tools", "gen",
            "--max-batches", "1", "--out-dir", ls2, "--revision", "litrev2", NULL,
        };
        char* lit_rep1[] = { (char*)search_bin, "report", "--in-dir", ls1, "--api-base", api_base, "--out-dir", lr1, NULL };
        char* lit_rep2[] = { (char*)search_bin, "report", "--in-dir", ls2, "--api-base", api_base, "--out-dir", lr2, NULL };
        ok = ok && expect_check(run_cmd(lit_r1, NULL) == 0, "literal-type run1 succeeds");
        ok = ok && expect_check(run_cmd(lit_rep1, NULL) == 0, "literal-type report1 succeeds");
        const uint32_t after_lit1 = mock_issue_count(&mock);
        ok = ok && expect_check(after_lit1 == before_lit + 2, "same-destination {1} and {2.9} open EXACTLY 2 issues while repeats {3} and {4.5} collapse");
        ok = ok && expect_check(run_cmd(lit_r2, NULL) == 0, "literal-type run2 succeeds");
        ok = ok && expect_check(run_cmd(lit_rep2, NULL) == 0, "literal-type report2 succeeds");
        ok = ok && expect_check(mock_issue_count(&mock) == after_lit1, "literal-type run2 creates ZERO extra issues");

        // 2c: Full discovery bucket (16 distinct init-O0 structures): a 17th longer unseen structure AND an
        // 18th shorter unseen structure overflow separately without mutating candidate 0's hits, profile, or
        // program; repeating candidate 0 yields exact hit count 2.
        char ov_gen[PATH_MAX], ov_slot[PATH_MAX], ov_rep[PATH_MAX];
        snprintf(ov_gen, sizeof(ov_gen), "%s/fake_wf_gen_overflow", root);
        snprintf(ov_slot, sizeof(ov_slot), "%s/ov-slot", root);
        snprintf(ov_rep, sizeof(ov_rep), "%s/ov-rep", root);
        ok = ok && write_str(ov_gen,
                             "#!/bin/sh\n"
                             "set -e\n"
                             "sub=\"$1\"; shift\n"
                             "ev=\"\"\n"
                             "while [ $# -gt 0 ]; do\n"
                             "  if [ \"$1\" = \"--events\" ]; then ev=\"$2\"; shift 2; else shift; fi\n"
                             "done\n"
                             "if [ \"$sub\" = \"replay\" ]; then\n"
                             "  printf 'total\\t1\\t1\\n' > \"$ev\"\n"
                             "  exit 0\n"
                             "fi\n"
                             "{\n"
                             "  printf 'init:s0\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o0[3] = {1 + 2 + 3};\\n'\n"
                             "  printf 'init:s1\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o1[3] = {1 - 2};\\n'\n"
                             "  printf 'init:s2\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o2[3] = {1 * 2};\\n'\n"
                             "  printf 'init:s3\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o3[3] = {1 / 2};\\n'\n"
                             "  printf 'init:s4\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o4[3] = {1 %% 2};\\n'\n"
                             "  printf 'init:s5\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o5[3] = {1 ^ 2};\\n'\n"
                             "  printf 'init:s6\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o6[3] = {1 & 2};\\n'\n"
                             "  printf 'init:s7\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o7[3] = {1 | 2};\\n'\n"
                             "  printf 'init:s8\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o8[3] = {1 << 2};\\n'\n"
                             "  printf 'init:s9\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o9[3] = {1 >> 2};\\n'\n"
                             "  printf 'init:s10\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o10[3] = {~1};\\n'\n"
                             "  printf 'init:s11\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o11[3] = {-1};\\n'\n"
                             "  printf 'init:s12\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o12[3] = {'\"'\"'a'\"'\"'};\\n'\n"
                             "  printf 'init:s13\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o13[3] = {sizeof(int)};\\n'\n"
                             "  printf 'init:s14\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o14[3] = {1 ? 2 : 3};\\n'\n"
                             "  printf 'init:s15\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o15[3] = {(short)7};\\n'\n"
                             "  printf 'init:ov_long\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int ovl[3] = {1 + 2 + 3 + 4 + 5 + 6};\\n'\n"
                             "  printf 'init:ov_short\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int x={2.9};\\n'\n"
                             "  printf 'init:s0_repeat\\twrong\\tinit-O0\\tbytes from 0: 01, clang'\"'\"'s 02\\tstatic int o0[3] = {1 + 2 + 3};\\n'\n"
                             "  printf 'total\\t19\\t19\\n'\n"
                             "} > \"$ev\"\n"
                             "exit 1\n") && chmod(ov_gen, 0755) == 0;
        char* ov_run[] = {
            (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "34343", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", ov_gen, "--tools", "gen",
            "--max-batches", "1", "--out-dir", ov_slot, "--revision", "ovrev1", NULL,
        };
        char* ov_rcmd[] = {
            (char*)search_bin, "report", "--in-dir", ov_slot, "--api-base", api_base, "--dry-run", "--out-dir", ov_rep, NULL,
        };
        ok = ok && expect_check(run_cmd(ov_run, NULL) == 0, "bucket-overflow run succeeds");
        ok = ok && expect_check(run_cmd(ov_rcmd, NULL) == 0, "bucket-overflow dry-run report succeeds");
        char ov_rtsv[PATH_MAX], ov_ev[PATH_MAX], ov_cand[PATH_MAX], ov_reptsv[PATH_MAX];
        snprintf(ov_rtsv, sizeof(ov_rtsv), "%s/run.tsv", ov_slot);
        snprintf(ov_ev, sizeof(ov_ev), "%s/events.tsv", ov_slot);
        snprintf(ov_cand, sizeof(ov_cand), "%s/candidates.tsv", ov_slot);
        snprintf(ov_reptsv, sizeof(ov_reptsv), "%s/report.tsv", ov_rep);
        char* const ov_rt = read_all(ov_rtsv, NULL);
        char* const ov_et = read_all(ov_ev, NULL);
        char* const ov_ct = read_all(ov_cand, NULL);
        char* const ov_rpt = read_all(ov_reptsv, NULL);
        ok = ok && expect_check(ov_rt != NULL && ov_et != NULL && ov_ct != NULL && ov_rpt != NULL &&
                                strstr(ov_rt, "bucket_overflow\t2\n") != NULL &&
                                strstr(ov_rt, "unique_candidates\t16\n") != NULL &&
                                strstr(ov_et, "init:ov_long\twrong\tinit-O0\tbucket_overflow\t") != NULL &&
                                strstr(ov_et, "init:ov_short\twrong\tinit-O0\tbucket_overflow\t") != NULL &&
                                strstr(ov_ct, "\t2\twf_gen\twrong\tinit-O0\tv3/base/plain\tv3/base/plain\tO0\t") != NULL &&
                                strstr(ov_ct, "static int o0[3] = {1 + 2 + 3};") != NULL &&
                                strstr(ov_ct, "init:ov_long") == NULL &&
                                strstr(ov_ct, "init:ov_short") == NULL &&
                                strstr(ov_ct, "static int x={2.9};") == NULL &&
                                strstr(ov_rpt, "# bucket_overflow\t2\n") != NULL &&
                                strstr(ov_rpt, "\twould_open\t-\t2\twf_gen\twrong\tinit-O0\tv3/base/plain\tinit:s0\t") != NULL,
                                "full-bucket overflow logs 2 unseen structures separately without crediting or overwriting candidate 0");
        free(ov_rt);
        free(ov_et);
        free(ov_ct);
        free(ov_rpt);

        // -------------------------------------------------------------------
        // Test 3: Real compiled wf_gen:
        //   3a) Two distinct same-mode (`init-O0`) planted faults (`short` vs `float`)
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
        // Test 4: Real wf_tokfuzz in-context confirmation + standalone replay after
        // removing original slot/work/list directory + reportable `bad-outcome`.
        // -------------------------------------------------------------------
        char crash_clang[PATH_MAX];
        snprintf(crash_clang, sizeof(crash_clang), "%s/crash-clang", root);
        ok = ok && write_str(crash_clang, "#!/bin/sh\nkill -SEGV $$\n") && chmod(crash_clang, 0755) == 0;

        if (ok && real_wf_tokfuzz != NULL && access(real_wf_tokfuzz, X_OK) == 0)
        {
            char* const abs_tf = realpath(real_wf_tokfuzz, NULL);
            const char* const tf_path = abs_tf != NULL ? abs_tf : real_wf_tokfuzz;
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

            // 4a: Quoted-header control -> confirmed as refused -> known_gap (ZERO false splits)
            char tf_s_ok[PATH_MAX], tf_r_ok[PATH_MAX], tf_e_ok[PATH_MAX];
            snprintf(tf_s_ok, sizeof(tf_s_ok), "%s/tf-quoted-ok", root);
            snprintf(tf_r_ok, sizeof(tf_r_ok), "%s/run.tsv", tf_s_ok);
            snprintf(tf_e_ok, sizeof(tf_e_ok), "%s/events.tsv", tf_s_ok);
            char* tf_cmd_ok[] = {
                (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "77771", "--budget", "10", "--jobs", "1",
                "--host", "v3", "--modes", tf_modes, "--wf-tokfuzz", (char*)tf_path, "--tokfuzz-list", tf_units,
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
                "--host", "v3", "--modes", tf_modes, "--wf-tokfuzz", (char*)tf_path, "--tokfuzz-list", tf_units,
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
                "--host", "v3", "--modes", tf_modes, "--wf-tokfuzz", (char*)tf_path, "--tokfuzz-list", tf_units,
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

            // 4d: Genuine split (accepting stub writes requested -o object; refusing stub prints a diagnostic
            // without the word "split") opens 1 `split` issue whose extracted `## Replay` command (`--unit-file`)
            // still reproduces `DIFF [split] ` AFTER the slot dir, work dir, and unit list file are deleted.
            char tf_sp_cc[PATH_MAX], tf_sp_opt[PATH_MAX], tf_sp_modes[PATH_MAX], tf_sp_list[PATH_MAX];
            char tf_sp_slot[PATH_MAX], tf_sp_rep[PATH_MAX], tf_sp_log[PATH_MAX];
            snprintf(tf_sp_cc, sizeof(tf_sp_cc), "%s/tf-sp-cc", root);
            snprintf(tf_sp_opt, sizeof(tf_sp_opt), "%s/tf-sp-opt", root);
            snprintf(tf_sp_modes, sizeof(tf_sp_modes), "%s/tf-sp-modes.tsv", root);
            snprintf(tf_sp_list, sizeof(tf_sp_list), "%s/tf-ephemeral-list.tsv", root);
            snprintf(tf_sp_slot, sizeof(tf_sp_slot), "%s/tf-sp-slot", root);
            snprintf(tf_sp_rep, sizeof(tf_sp_rep), "%s/tf-sp-rep", root);
            snprintf(tf_sp_log, sizeof(tf_sp_log), "%s/tf-sp-replay.log", root);
            ok = ok && write_str(tf_sp_cc,
                                 "#!/bin/sh\n"
                                 "out=\"\"\n"
                                 "while [ $# -gt 0 ]; do\n"
                                 "  if [ \"$1\" = \"-o\" ]; then out=\"$2\"; shift 2; else shift; fi\n"
                                 "done\n"
                                 "if [ -n \"$out\" ]; then printf 'OBJ\\n' > \"$out\"; fi\n"
                                 "exit 0\n") && chmod(tf_sp_cc, 0755) == 0 &&
                 write_str(tf_sp_opt, "#!/bin/sh\nprintf 'error: synthetic refusal diagnostic\\n' >&2\nexit 1\n") && chmod(tf_sp_opt, 0755) == 0 &&
                 write_str(tf_sp_list, urow);
            char spmtable[4096];
            snprintf(spmtable, sizeof(spmtable),
                     "v3/base/plain\tO0\t%s\t-O0\n"
                     "v3/base/plain\tO1\t%s\t-O1\n"
                     "v3/base/plain\tO2\t%s\t-O2\n"
                     "v3/base/plain\tO3\t%s\t-O3\n",
                     tf_sp_cc, tf_sp_opt, tf_sp_opt, tf_sp_opt);
            ok = ok && write_str(tf_sp_modes, spmtable);
            const uint32_t before_sp = mock_issue_count(&mock);
            char* tf_sp_cmd[] = {
                (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "77775", "--budget", "10", "--jobs", "1",
                "--host", "v3", "--modes", tf_sp_modes, "--wf-tokfuzz", (char*)tf_path, "--tokfuzz-list", tf_sp_list,
                "--clang", "clang", "--gcc", "gcc", "--tools", "tokfuzz", "--max-batches", "1", "--out-dir", tf_sp_slot, NULL,
            };
            char* tf_sp_rcmd[] = { (char*)search_bin, "report", "--in-dir", tf_sp_slot, "--api-base", api_base, "--out-dir", tf_sp_rep, NULL };
            ok = ok && expect_check(run_cmd(tf_sp_cmd, NULL) == 0, "real wf_tokfuzz true-split run succeeds");
            ok = ok && expect_check(run_cmd(tf_sp_rcmd, NULL) == 0, "real wf_tokfuzz true-split report succeeds");
            const uint32_t after_sp = mock_issue_count(&mock);
            ok = ok && expect_check(after_sp == before_sp + 1, "real wf_tokfuzz true split opens 1 issue");
            if (ok)
            {
                // Delete the entire slot directory (and its work dir) AND the ephemeral list file!
                rm_tree(tf_sp_slot);
                (void)unlink(tf_sp_list);
                char sp_issue_path[PATH_MAX];
                snprintf(sp_issue_path, sizeof(sp_issue_path), "%s/%u.json", mock.issues_dir, after_sp);
                char* const sp_issue = read_all(sp_issue_path, NULL);
                char sp_replay[4096];
                const bool got_sp = extract_replay_cmd_from_issue_json(sp_issue, sp_replay, sizeof(sp_replay));
                ok = ok && expect_check(sp_issue != NULL &&
                                        strstr(sp_issue, "\"title\":\"Search: wf_tokfuzz split (") != NULL &&
                                        strstr(sp_issue, "bad-outcome") == NULL &&
                                        got_sp && strstr(sp_replay, " --unit-file ") != NULL &&
                                        strstr(sp_replay, "tokfuzz-units.tsv") == NULL &&
                                        strstr(sp_replay, "tf-ephemeral-list.tsv") == NULL,
                                        "tokfuzz true-split issue records exact kind=split and standalone --unit-file replay");
                if (ok)
                {
                    char* sh_argv[] = { "/bin/sh", "-c", sp_replay, NULL };
                    const int src_rc = run_cmd(sh_argv, tf_sp_log);
                    char* const slog = read_all(tf_sp_log, NULL);
                    ok = ok && expect_check(src_rc != 0 && slog != NULL &&
                                            strstr(slog, "DIFF [split] ") != NULL &&
                                            strstr(slog, "DIFF [bad-outcome]") == NULL,
                                            "tokfuzz replay command reproduces exact DIFF [split] verdict after slot/work/list cleanup");
                    free(slog);
                }
                free(sp_issue);
            }

            // 4d-neg: Missing-object negative control through real wf_tokfuzz (exit 0 without writing -o)
            // must classify as exact `bad-outcome` (not `split`) in both the opened issue and standalone replay.
            char tf_noobj_cc[PATH_MAX], tf_noobj_modes[PATH_MAX], tf_noobj_list[PATH_MAX];
            char tf_noobj_slot[PATH_MAX], tf_noobj_rep[PATH_MAX], tf_noobj_log[PATH_MAX];
            snprintf(tf_noobj_cc, sizeof(tf_noobj_cc), "%s/tf-noobj-cc", root);
            snprintf(tf_noobj_modes, sizeof(tf_noobj_modes), "%s/tf-noobj-modes.tsv", root);
            snprintf(tf_noobj_list, sizeof(tf_noobj_list), "%s/tf-noobj-list.tsv", root);
            snprintf(tf_noobj_slot, sizeof(tf_noobj_slot), "%s/tf-noobj-slot", root);
            snprintf(tf_noobj_rep, sizeof(tf_noobj_rep), "%s/tf-noobj-rep", root);
            snprintf(tf_noobj_log, sizeof(tf_noobj_log), "%s/tf-noobj-replay.log", root);
            ok = ok && write_str(tf_noobj_cc, "#!/bin/sh\nexit 0\n") && chmod(tf_noobj_cc, 0755) == 0 &&
                 write_str(tf_noobj_list, urow);
            char noobj_mtable[4096];
            snprintf(noobj_mtable, sizeof(noobj_mtable),
                     "v3/base/plain\tO0\t%s\t-O0\n"
                     "v3/base/plain\tO1\t%s\t-O1\n"
                     "v3/base/plain\tO2\t%s\t-O2\n"
                     "v3/base/plain\tO3\t%s\t-O3\n",
                     tf_noobj_cc, tf_sp_opt, tf_sp_opt, tf_sp_opt);
            ok = ok && write_str(tf_noobj_modes, noobj_mtable);
            const uint32_t before_noobj = mock_issue_count(&mock);
            char* tf_noobj_cmd[] = {
                (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "77776", "--budget", "10", "--jobs", "1",
                "--host", "v3", "--modes", tf_noobj_modes, "--wf-tokfuzz", (char*)tf_path, "--tokfuzz-list", tf_noobj_list,
                "--clang", "clang", "--gcc", "gcc", "--tools", "tokfuzz", "--max-batches", "1", "--out-dir", tf_noobj_slot, NULL,
            };
            char* tf_noobj_rcmd[] = { (char*)search_bin, "report", "--in-dir", tf_noobj_slot, "--api-base", api_base, "--out-dir", tf_noobj_rep, NULL };
            ok = ok && expect_check(run_cmd(tf_noobj_cmd, NULL) == 0, "real wf_tokfuzz missing-object negative control run succeeds");
            ok = ok && expect_check(run_cmd(tf_noobj_rcmd, NULL) == 0, "real wf_tokfuzz missing-object negative control report succeeds");
            const uint32_t after_noobj = mock_issue_count(&mock);
            ok = ok && expect_check(after_noobj == before_noobj + 1, "real wf_tokfuzz missing-object opens 1 bad-outcome issue");
            if (ok)
            {
                rm_tree(tf_noobj_slot);
                (void)unlink(tf_noobj_list);
                char no_issue_path[PATH_MAX];
                snprintf(no_issue_path, sizeof(no_issue_path), "%s/%u.json", mock.issues_dir, after_noobj);
                char* const no_issue = read_all(no_issue_path, NULL);
                char no_replay[4096];
                const bool got_no = extract_replay_cmd_from_issue_json(no_issue, no_replay, sizeof(no_replay));
                ok = ok && expect_check(no_issue != NULL &&
                                        strstr(no_issue, "\"title\":\"Search: wf_tokfuzz bad-outcome (") != NULL &&
                                        strstr(no_issue, "\"title\":\"Search: wf_tokfuzz split ") == NULL &&
                                        got_no && strstr(no_replay, " --unit-file ") != NULL,
                                        "missing-object negative control opens exact bad-outcome issue (not split)");
                if (ok)
                {
                    char* sh_argv[] = { "/bin/sh", "-c", no_replay, NULL };
                    const int nrc = run_cmd(sh_argv, tf_noobj_log);
                    char* const nlog = read_all(tf_noobj_log, NULL);
                    ok = ok && expect_check(nrc != 0 && nlog != NULL &&
                                            strstr(nlog, "DIFF [bad-outcome] ") != NULL &&
                                            strstr(nlog, "DIFF [split] ") == NULL,
                                            "missing-object negative control replay reproduces exact DIFF [bad-outcome] verdict");
                    free(nlog);
                }
                free(no_issue);
            }
            free(abs_tf);
        }

        // 4e: `bad-outcome` observation MUST be reportable and open an issue (not dropped as new_refused).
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
        // Test 5: Completeness, real writer flush + torn tail on timeout, plan-matched partial vs
        // changed-plan reruns, binary wf_fuzz JSON, multi-page REST + 422, and lost-response reconcile.
        // -------------------------------------------------------------------

        // 5a: Real wf_search_event writer flushes complete row before torn tail and timeout kill.
        char slow_gen[PATH_MAX], slow_slot[PATH_MAX];
        snprintf(slow_gen, sizeof(slow_gen), "%s/slow_real_writer", root);
        snprintf(slow_slot, sizeof(slow_slot), "%s/slow-slot", root);
        char slow_script[PATH_MAX + 256];
        snprintf(slow_script, sizeof(slow_script),
                 "#!/bin/sh\n"
                 "ev=\"\"\n"
                 "while [ $# -gt 0 ]; do\n"
                 "  if [ \"$1\" = \"--events\" ]; then ev=\"$2\"; shift 2; else shift; fi\n"
                 "done\n"
                 "exec \"%s\" --emit-torn-events \"$ev\"\n",
                 self_path);
        ok = ok && write_str(slow_gen, slow_script) && chmod(slow_gen, 0755) == 0;
        char* slow_cmd[] = {
            (char*)search_bin, "run", "--slot", "0", "--attempt", "1", "--seed", "88881", "--budget", "3", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", slow_gen, "--tools", "gen",
            "--max-batches", "1", "--out-dir", slow_slot, NULL,
        };
        ok = ok && expect_check(run_cmd(slow_cmd, NULL) == 0, "timed-out batch using real wf_search_event writer exits cleanly");
        char slow_run_path[PATH_MAX], slow_cand_path[PATH_MAX];
        snprintf(slow_run_path, sizeof(slow_run_path), "%s/run.tsv", slow_slot);
        snprintf(slow_cand_path, sizeof(slow_cand_path), "%s/candidates.tsv", slow_slot);
        char* const sl_txt = read_all(slow_run_path, NULL);
        char* const sl_cand = read_all(slow_cand_path, NULL);
        ok = ok && expect_check(sl_txt != NULL && sl_cand != NULL &&
                                strstr(sl_txt, "incomplete_batches\t1\n") != NULL &&
                                strstr(sl_txt, "new_reportable_hits\t1\n") != NULL &&
                                strstr(sl_txt, "unique_candidates\t1\n") != NULL &&
                                strstr(sl_cand, "expr:flushed1") != NULL &&
                                strstr(sl_cand, "expr:torn2") == NULL,
                                "real wf_search_event flushes complete row on timeout while reader ignores torn tail");
        free(sl_txt);
        free(sl_cand);

        // 5b: Plan-matched partial rerun vs changed-plan full rerun!
        //   tsv_empty = attempt 1 (8 slots, revision deadbeef, seeds S0..S7, budget 1800)
        //   tsv_busy  = attempt 2 (2 slots, revision deadbeef, seeds T0..T1, budget 1800)
        char plan_vh[80] = { 0 }, plan_mh[80] = { 0 };
        uint32_t s_seeds[8] = { 0 }, t_seeds[2] = { 0 };
        ok = ok && extract_plan_field(t_busy, "version_hash", plan_vh, sizeof(plan_vh)) &&
             extract_plan_field(t_busy, "modes_hash", plan_mh, sizeof(plan_mh)) &&
             extract_plan_slot_seed(t_busy, 0, &t_seeds[0]) &&
             extract_plan_slot_seed(t_busy, 1, &t_seeds[1]);
        for (uint32_t idx = 0; ok && idx < 8; idx += 1)
        {
            ok = extract_plan_slot_seed(t_empty, idx, &s_seeds[idx]);
        }

        // 5b-1: Partial rerun (same plan tsv_busy from attempt 2: slot 0 attempt 2 + slot 1 attempt 2 + slot 1 attempt 3).
        char part_root[PATH_MAX], part_rep[PATH_MAX];
        snprintf(part_root, sizeof(part_root), "%s/part-slots", root);
        snprintf(part_rep, sizeof(part_rep), "%s/part-report", root);
        ok = ok && mkdir(part_root, 0755) == 0;
        for (uint32_t k = 0; ok && k < 3; k += 1)
        {
            const uint32_t sl = k == 0 ? 0 : 1;
            const uint32_t att = k == 2 ? 3 : 2;
            char sdir[PATH_MAX], rbuf[512];
            snprintf(sdir, sizeof(sdir), "%s/search-slot-77-%u-%u", part_root, sl, att);
            snprintf(rbuf, sizeof(rbuf),
                     "revision\tdeadbeef\nversion_hash\t%s\nmodes_hash\t%s\nslot\t%u\nattempt\t%u\nseed\t%u\nbudget_sec\t1800\n"
                     "complete_batches\t2\nincomplete_batches\t0\nsetup_errors\t0\ncases_total\t20\ncases_compared\t20\ncpu_hours\t0.02\n",
                     plan_vh, plan_mh, sl, att, t_seeds[sl]);
            ok = mkdir(sdir, 0755) == 0 &&
                 write_str((snprintf(rtsv_path, sizeof(rtsv_path), "%s/run.tsv", sdir), rtsv_path), rbuf) &&
                 write_str((snprintf(ctsv_path, sizeof(ctsv_path), "%s/candidates.tsv", sdir), ctsv_path),
                           k == 2
                               ? "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n"
                                 "aaaa1111bbbb2222cccc3333dddd4444aaaa1111bbbb2222cccc3333dddd4444\t3\twf_gen\twrong\texpr-O0\tv3/base/plain\tv3/base/plain\tO0\tbuster cc -O0\texpr:att3\tatt3 msg\tatt3 msg\t1\t10\texpr\t1..10\twf_gen replay expr:att3\tint att3(void){return 3;}\n"
                               : "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n");
        }
        char* part_cmd[] = {
            (char*)search_bin, "report", "--plan", tsv_busy, "--in-root", part_root,
            "--api-base", api_base, "--dry-run", "--out-dir", part_rep, NULL,
        };
        ok = ok && expect_check(run_cmd(part_cmd, NULL) == 0, "partial rerun report succeeds");
        char part_rep_tsv[PATH_MAX];
        snprintf(part_rep_tsv, sizeof(part_rep_tsv), "%s/report.tsv", part_rep);
        char* const pt_txt = read_all(part_rep_tsv, NULL);
        ok = ok && expect_check(pt_txt != NULL &&
                                strstr(pt_txt, "# run_status\tcomplete\n") != NULL &&
                                strstr(pt_txt, "# expected_slots\t2\n") != NULL &&
                                strstr(pt_txt, "# received_slots\t2\n") != NULL &&
                                strstr(pt_txt, "# missing_slots\t0\n") != NULL &&
                                strstr(pt_txt, "# ignored_stale_slots\t0\n") != NULL &&
                                strstr(pt_txt, "aaaa1111bbbb2222cccc3333dddd4444aaaa1111bbbb2222cccc3333dddd4444\twould_open\t") != NULL,
                                "partial rerun reuses matching attempt-2 slot 0 and picks attempt-3 slot 1");
        free(pt_txt);

        // 5b-2: Changed-plan full rerun (attempt 1 had 8 slots S0..S7, plus slot 1 even with matching seed T1 to
        // prove pinned-seed reruns reject attempt < plan.attempt; attempt 2 planned 2 slots T0..T1, slot 0 uploaded
        // with T0 while slot 1 failed before upload -> all 8 stale attempt-1 slots ignored!).
        char chg_root[PATH_MAX], chg_rep[PATH_MAX];
        snprintf(chg_root, sizeof(chg_root), "%s/chg-slots", root);
        snprintf(chg_rep, sizeof(chg_rep), "%s/chg-report", root);
        ok = ok && mkdir(chg_root, 0755) == 0;
        for (uint32_t sl = 0; ok && sl < 8; sl += 1)
        {
            char sdir[PATH_MAX], rbuf[512];
            snprintf(sdir, sizeof(sdir), "%s/search-slot-77-%u-1", chg_root, sl);
            snprintf(rbuf, sizeof(rbuf),
                     "revision\tdeadbeef\nversion_hash\t%s\nmodes_hash\t%s\nslot\t%u\nattempt\t1\nseed\t%u\nbudget_sec\t1800\n"
                     "complete_batches\t2\nincomplete_batches\t0\nsetup_errors\t0\ncases_total\t20\ncases_compared\t20\ncpu_hours\t0.02\n",
                     plan_vh, plan_mh, sl, sl == 1 ? t_seeds[1] : s_seeds[sl]);
            ok = mkdir(sdir, 0755) == 0 &&
                 write_str((snprintf(rtsv_path, sizeof(rtsv_path), "%s/run.tsv", sdir), rtsv_path), rbuf) &&
                 write_str((snprintf(ctsv_path, sizeof(ctsv_path), "%s/candidates.tsv", sdir), ctsv_path),
                           sl == 1
                               ? "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n"
                                 "deadbeef000011112222333344445555deadbeef000011112222333344445555\t9\twf_gen\twrong\texpr-O0\tv3/base/plain\tv3/base/plain\tO0\tbuster cc -O0\texpr:stale\tstale msg\tstale msg\t1\t10\texpr\t1..10\twf_gen replay expr:stale\tint stale(void){return 0;}\n"
                               : "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n");
        }
        {
            char sdir[PATH_MAX], rbuf[512];
            snprintf(sdir, sizeof(sdir), "%s/search-slot-77-0-2", chg_root);
            snprintf(rbuf, sizeof(rbuf),
                     "revision\tdeadbeef\nversion_hash\t%s\nmodes_hash\t%s\nslot\t0\nattempt\t2\nseed\t%u\nbudget_sec\t1800\n"
                     "complete_batches\t2\nincomplete_batches\t0\nsetup_errors\t0\ncases_total\t20\ncases_compared\t20\ncpu_hours\t0.02\n",
                     plan_vh, plan_mh, t_seeds[0]);
            ok = ok && mkdir(sdir, 0755) == 0 &&
                 write_str((snprintf(rtsv_path, sizeof(rtsv_path), "%s/run.tsv", sdir), rtsv_path), rbuf) &&
                 write_str((snprintf(ctsv_path, sizeof(ctsv_path), "%s/candidates.tsv", sdir), ctsv_path),
                           "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n");
        }
        char* chg_cmd[] = {
            (char*)search_bin, "report", "--plan", tsv_busy, "--in-root", chg_root,
            "--api-base", api_base, "--dry-run", "--out-dir", chg_rep, NULL,
        };
        ok = ok && expect_check(run_cmd(chg_cmd, NULL) == 0, "changed-plan full rerun report succeeds");
        char chg_rep_tsv[PATH_MAX];
        snprintf(chg_rep_tsv, sizeof(chg_rep_tsv), "%s/report.tsv", chg_rep);
        char* const cg_txt = read_all(chg_rep_tsv, NULL);
        ok = ok && expect_check(cg_txt != NULL &&
                                strstr(cg_txt, "# run_status\tincomplete\n") != NULL &&
                                strstr(cg_txt, "# expected_slots\t2\n") != NULL &&
                                strstr(cg_txt, "# received_slots\t1\n") != NULL &&
                                strstr(cg_txt, "# missing_slots\t1\n") != NULL &&
                                strstr(cg_txt, "# ignored_stale_slots\t8\n") != NULL &&
                                strstr(cg_txt, "deadbeef000011112222333344445555deadbeef000011112222333344445555") == NULL,
                                "changed-plan full rerun rejects all 8 stale attempt-1 slots and reports missing slot 1");
        free(cg_txt);
        free(t_empty);
        free(t_busy);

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

        // 5e: Lost HTTP response after commit reconciles by marker with ZERO duplicate creations;
        // lost HTTP response without commit records `unresolved` without blind retry.
        char dr_slot[PATH_MAX], dr_rep1[PATH_MAX], dr_rep2[PATH_MAX];
        char un_slot[PATH_MAX], un_rep[PATH_MAX];
        snprintf(dr_slot, sizeof(dr_slot), "%s/drop-saved-slot", root);
        snprintf(dr_rep1, sizeof(dr_rep1), "%s/drop-saved-rep1", root);
        snprintf(dr_rep2, sizeof(dr_rep2), "%s/drop-saved-rep2", root);
        snprintf(un_slot, sizeof(un_slot), "%s/drop-unsaved-slot", root);
        snprintf(un_rep, sizeof(un_rep), "%s/drop-unsaved-rep", root);
        ok = ok && mkdir(dr_slot, 0755) == 0 && mkdir(un_slot, 0755) == 0 &&
             write_str(mock.rest_mode_file, "single\n") &&
             write_str(mock.post_fail_file, "drop_saved1\n") &&
             write_str((snprintf(rtsv_path, sizeof(rtsv_path), "%s/run.tsv", dr_slot), rtsv_path),
                       "slot\t0\nattempt\t1\ncomplete_batches\t1\nincomplete_batches\t0\nsetup_errors\t0\ncases_total\t1\ncases_compared\t1\ncpu_hours\t0.01\n") &&
             write_str((snprintf(ctsv_path, sizeof(ctsv_path), "%s/candidates.tsv", dr_slot), ctsv_path),
                       "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n"
                       "7777666655554444333322221111000077776666555544443333222211110000\t2\twf_gen\twrong\texpr-O0\tv3/base/plain\tv3/base/plain\tO0\tbuster cc -O0\texpr:drop1\tdrop msg\tdrop msg\t1\t1\texpr\t1..1\twf_gen replay expr:drop1\tint drop1(void){return 7;}\n");
        const uint32_t before_drop = mock_issue_count(&mock);
        char* dr_cmd1[] = { (char*)search_bin, "report", "--in-dir", dr_slot, "--api-base", api_base, "--out-dir", dr_rep1, NULL };
        char* dr_cmd2[] = { (char*)search_bin, "report", "--in-dir", dr_slot, "--api-base", api_base, "--out-dir", dr_rep2, NULL };
        ok = ok && expect_check(run_cmd(dr_cmd1, NULL) == 0, "lost-response report reconciles committed issue by marker");
        ok = ok && expect_check(mock_issue_count(&mock) == before_drop + 1, "lost response after commit creates EXACTLY 1 issue (no blind POST retry)");
        ok = ok && expect_check(run_cmd(dr_cmd2, NULL) == 0, "rerun after lost-response reconcile succeeds");
        ok = ok && expect_check(mock_issue_count(&mock) == before_drop + 1, "rerun after lost-response reconcile opens ZERO duplicates");
        char dr_r1_tsv[PATH_MAX], dr_r2_tsv[PATH_MAX];
        snprintf(dr_r1_tsv, sizeof(dr_r1_tsv), "%s/report.tsv", dr_rep1);
        snprintf(dr_r2_tsv, sizeof(dr_r2_tsv), "%s/report.tsv", dr_rep2);
        char* const dr1_txt = read_all(dr_r1_tsv, NULL);
        char* const dr2_txt = read_all(dr_r2_tsv, NULL);
        ok = ok && expect_check(dr1_txt != NULL && dr2_txt != NULL &&
                                strstr(dr1_txt, "7777666655554444333322221111000077776666555544443333222211110000\topened\t#") != NULL &&
                                strstr(dr2_txt, "7777666655554444333322221111000077776666555544443333222211110000\talready_open\t#") != NULL,
                                "lost-response initial report records opened and rerun records already_open");
        free(dr1_txt);
        free(dr2_txt);

        // Lost response WITHOUT server commit -> records `unresolved`, exits non-zero, 0 creations!
        ok = ok && write_str(mock.post_fail_file, "drop_unsaved1\n") &&
             write_str((snprintf(rtsv_path, sizeof(rtsv_path), "%s/run.tsv", un_slot), rtsv_path),
                       "slot\t0\nattempt\t1\ncomplete_batches\t1\nincomplete_batches\t0\nsetup_errors\t0\ncases_total\t1\ncases_compared\t1\ncpu_hours\t0.01\n") &&
             write_str((snprintf(ctsv_path, sizeof(ctsv_path), "%s/candidates.tsv", un_slot), ctsv_path),
                       "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n"
                       "8888777766665555444433332222111188887777666655554444333322221111\t2\twf_gen\twrong\texpr-O0\tv3/base/plain\tv3/base/plain\tO0\tbuster cc -O0\texpr:unres1\tunres msg\tunres msg\t1\t1\texpr\t1..1\twf_gen replay expr:unres1\tint unres1(void){return 8;}\n");
        const uint32_t before_un = mock_issue_count(&mock);
        char* un_cmd[] = { (char*)search_bin, "report", "--in-dir", un_slot, "--api-base", api_base, "--out-dir", un_rep, NULL };
        const int un_rc = run_cmd(un_cmd, NULL);
        char un_tsv[PATH_MAX];
        snprintf(un_tsv, sizeof(un_tsv), "%s/report.tsv", un_rep);
        char* const un_txt = read_all(un_tsv, NULL);
        ok = ok && expect_check(un_rc != 0 && mock_issue_count(&mock) == before_un && un_txt != NULL &&
                                strstr(un_txt, "8888777766665555444433332222111188887777666655554444333322221111\tunresolved\t-\t") != NULL,
                                "unconfirmed lost-response POST records unresolved without blind retry");
        free(un_txt);

        // Test 6: Real paired equal-budget alternating compare-run (v0 vs v1), strict workload binding,
        // checked multi-job snapshot aggregation, blinded checkpoint, and four-way compare report.
        if (ok && real_wf_gen != NULL && access(real_wf_gen, X_OK) == 0)
        {
            char* const abs_gen = realpath(real_wf_gen, NULL);
            const char* const gen_path = abs_gen != NULL ? abs_gen : real_wf_gen;
            char cmp_root[PATH_MAX];
            char cmp_stub[PATH_MAX];
            char cmp_modes_pp[PATH_MAX];
            char cmp_modes_ch[PATH_MAX];
            char stub_tool[PATH_MAX];
            char stub_fuzz[PATH_MAX];
            char stub_csmith[PATH_MAX];
            char stub_csmith_inc[PATH_MAX];
            char stub_tflist[PATH_MAX];
            char cmp_s1[PATH_MAX];
            char cmp_s2[PATH_MAX];
            char cmp_bad[PATH_MAX];
            char cmp_miss_calls[PATH_MAX];
            char cmp_plan1[PATH_MAX];
            char cmp_plan2[PATH_MAX];
            char cmp_agg1_root[PATH_MAX];
            char cmp_agg2_root[PATH_MAX];
            char cmp_j10[PATH_MAX];
            char cmp_j11[PATH_MAX];
            char cmp_j20[PATH_MAX];
            char cmp_j21[PATH_MAX];
            char cmp_row1[PATH_MAX];
            char cmp_row2[PATH_MAX];
            char cmp_man[PATH_MAX];
            char cmp_snaps[PATH_MAX];
            char cmp_defs[PATH_MAX];
            char cmp_ck[PATH_MAX];
            char cmp_tsv[PATH_MAX];
            char cmp_md[PATH_MAX];
            snprintf(cmp_root, sizeof(cmp_root), "%s/cmp-e2e", root);
            snprintf(cmp_stub, sizeof(cmp_stub), "%s/stub_cc.sh", cmp_root);
            snprintf(cmp_modes_pp, sizeof(cmp_modes_pp), "%s/modes-pp.tsv", cmp_root);
            snprintf(cmp_modes_ch, sizeof(cmp_modes_ch), "%s/modes-ch.tsv", cmp_root);
            snprintf(stub_tool, sizeof(stub_tool), "%s/stub_ok_tool.sh", cmp_root);
            snprintf(stub_fuzz, sizeof(stub_fuzz), "%s/stub_ok_fuzz.sh", cmp_root);
            snprintf(stub_csmith, sizeof(stub_csmith), "%s/stub_csmith.sh", cmp_root);
            snprintf(stub_csmith_inc, sizeof(stub_csmith_inc), "%s/csmith-inc", cmp_root);
            snprintf(stub_tflist, sizeof(stub_tflist), "%s/tf-list.tsv", cmp_root);
            snprintf(cmp_s1, sizeof(cmp_s1), "%s/smoke-snap1", cmp_root);
            snprintf(cmp_s2, sizeof(cmp_s2), "%s/smoke-snap2", cmp_root);
            snprintf(cmp_bad, sizeof(cmp_bad), "%s/bad", cmp_root);
            snprintf(cmp_miss_calls, sizeof(cmp_miss_calls), "%s/miss-calls", cmp_root);
            snprintf(cmp_plan1, sizeof(cmp_plan1), "%s/plan-snap1.tsv", cmp_root);
            snprintf(cmp_plan2, sizeof(cmp_plan2), "%s/plan-snap2.tsv", cmp_root);
            snprintf(cmp_agg1_root, sizeof(cmp_agg1_root), "%s/agg-snap1", cmp_root);
            snprintf(cmp_agg2_root, sizeof(cmp_agg2_root), "%s/agg-snap2", cmp_root);
            snprintf(cmp_j10, sizeof(cmp_j10), "%s/job-00", cmp_agg1_root);
            snprintf(cmp_j11, sizeof(cmp_j11), "%s/job-01", cmp_agg1_root);
            snprintf(cmp_j20, sizeof(cmp_j20), "%s/job-00", cmp_agg2_root);
            snprintf(cmp_j21, sizeof(cmp_j21), "%s/job-01", cmp_agg2_root);
            snprintf(cmp_row1, sizeof(cmp_row1), "%s/row1.tsv", cmp_root);
            snprintf(cmp_row2, sizeof(cmp_row2), "%s/row2.tsv", cmp_root);
            snprintf(cmp_man, sizeof(cmp_man), "%s/manifest.tsv", cmp_root);
            snprintf(cmp_snaps, sizeof(cmp_snaps), "%s/snapshots.tsv", cmp_root);
            snprintf(cmp_defs, sizeof(cmp_defs), "%s/defects.tsv", cmp_root);
            snprintf(cmp_ck, sizeof(cmp_ck), "%s/checkpoint.tsv", cmp_root);
            snprintf(cmp_tsv, sizeof(cmp_tsv), "%s/fourway.tsv", cmp_root);
            snprintf(cmp_md, sizeof(cmp_md), "%s/fourway.md", cmp_root);
            ok = ok && mkdir(cmp_root, 0755) == 0 && mkdir(stub_csmith_inc, 0755) == 0 &&
                 mkdir(cmp_agg1_root, 0755) == 0 && mkdir(cmp_agg2_root, 0755) == 0;

            char stub_body[2048];
            snprintf(stub_body, sizeof(stub_body),
                     "#!/bin/sh\n"
                     "if [ \"$1\" = \"cc\" ]; then shift; fi\n"
                     "fault=\"$1\"; shift\n"
                     "exec %s fault \"$fault\" clang \"$@\"\n",
                     gen_path);
            char modes_pp_body[2048];
            char modes_ch_body[2048];
            snprintf(modes_pp_body, sizeof(modes_pp_body),
                     "v3/base/plain\tO0\t%s\tcc\tpp-space\n"
                     "v3/base/plain\tO1\t%s\tcc\tpp-space\n"
                     "v3/base/plain\tO2\t%s\tcc\tpp-space\n"
                     "v3/base/plain\tO3\t%s\tcc\tpp-space\n",
                     cmp_stub, cmp_stub, cmp_stub, cmp_stub);
            snprintf(modes_ch_body, sizeof(modes_ch_body),
                     "v3/base/plain\tO0\t%s\tcc\tcharacter\n"
                     "v3/base/plain\tO1\t%s\tcc\tcharacter\n"
                     "v3/base/plain\tO2\t%s\tcc\tcharacter\n"
                     "v3/base/plain\tO3\t%s\tcc\tcharacter\n",
                     cmp_stub, cmp_stub, cmp_stub, cmp_stub);
            static const char ok_tool_script[] =
                "#!/bin/sh\n"
                "ev=\"\"\n"
                "while [ $# -gt 0 ]; do\n"
                "  if [ \"$1\" = \"--events\" ]; then ev=\"$2\"; shift 2; else shift; fi\n"
                "done\n"
                "if [ -n \"$ev\" ]; then printf 'total\\t2\\t2\\n' > \"$ev\"; fi\n"
                "exit 0\n";
            static const char ok_fuzz_script[] =
                "#!/bin/sh\n"
                "printf 'stat::number_of_executed_units: 4\\n' >&2\n"
                "exit 0\n";
            ok = ok && write_str(cmp_stub, stub_body) && chmod(cmp_stub, 0755) == 0 &&
                 write_str(stub_tool, ok_tool_script) && chmod(stub_tool, 0755) == 0 &&
                 write_str(stub_fuzz, ok_fuzz_script) && chmod(stub_fuzz, 0755) == 0 &&
                 write_str(stub_csmith, "#!/bin/sh\nexit 0\n") && chmod(stub_csmith, 0755) == 0 &&
                 write_str(stub_tflist, "u/a\t/dev/null\n") &&
                 write_str(cmp_modes_pp, modes_pp_body) && write_str(cmp_modes_ch, modes_ch_body);

            // Retrieve real frozen v0 and v1 version hashes and create frozen tool build records for the fixture's test tools.
            char vh0_file[PATH_MAX], vh1_file[PATH_MAX];
            char tr0_file[PATH_MAX], tr1_file[PATH_MAX];
            snprintf(vh0_file, sizeof(vh0_file), "%s/vh0.txt", cmp_root);
            snprintf(vh1_file, sizeof(vh1_file), "%s/vh1.txt", cmp_root);
            snprintf(tr0_file, sizeof(tr0_file), "%s/tools-v0.tsv", cmp_root);
            snprintf(tr1_file, sizeof(tr1_file), "%s/tools-v1.tsv", cmp_root);
            char* gv0[] = { (char*)search_bin, "version-hash", "--version", "v0", "--modes", cmp_modes_pp, NULL };
            char* gv1[] = { (char*)search_bin, "version-hash", "--version", "v1", "--modes", cmp_modes_pp, NULL };
            char* tr0_cmd[] = {
                (char*)search_bin, "tool-record", "--version", "v0", "--search", (char*)search_bin,
                "--wf-gen", stub_tool, "--wf-calls", stub_tool, "--wf-tokfuzz", stub_tool, "--wf-opt-diff", stub_tool,
                "--out", tr0_file, NULL,
            };
            char* tr1_cmd[] = {
                (char*)search_bin, "tool-record", "--version", "v1", "--search", (char*)search_bin,
                "--wf-gen", stub_tool, "--wf-calls", stub_tool, "--wf-tokfuzz", stub_tool, "--wf-opt-diff", stub_tool,
                "--out", tr1_file, NULL,
            };
            ok = ok && expect_check(run_cmd(gv0, vh0_file) == 0 && run_cmd(gv1, vh1_file) == 0 &&
                                    run_cmd(tr0_cmd, NULL) == 0 && run_cmd(tr1_cmd, NULL) == 0,
                                    "version-hash and tool-record v0 and v1 succeed for compare-run");
            char* const t_vh0 = read_all(vh0_file, NULL);
            char* const t_vh1 = read_all(vh1_file, NULL);
            char* const t_tr0 = read_all(tr0_file, NULL);
            char* const t_tr1 = read_all(tr1_file, NULL);
            char h0[65] = { 0 };
            char h1[65] = { 0 };
            char th0[65] = { 0 };
            char th1[65] = { 0 };
            const char* const p0 = t_vh0 != NULL ? strstr(t_vh0, "version_hash\t") : NULL;
            const char* const p1 = t_vh1 != NULL ? strstr(t_vh1, "version_hash\t") : NULL;
            const char* const tp0 = t_tr0 != NULL ? strstr(t_tr0, "tools_hash\t") : NULL;
            const char* const tp1 = t_tr1 != NULL ? strstr(t_tr1, "tools_hash\t") : NULL;
            if (p0 != NULL && p1 != NULL && tp0 != NULL && tp1 != NULL)
            {
                snprintf(h0, sizeof(h0), "%.64s", p0 + 13);
                snprintf(h1, sizeof(h1), "%.64s", p1 + 13);
                snprintf(th0, sizeof(th0), "%.64s", tp0 + 11);
                snprintf(th1, sizeof(th1), "%.64s", tp1 + 11);
            }
            ok = ok && expect_check(strlen(h0) == 64 && strlen(h1) == 64 && strcmp(h0, h1) != 0 &&
                                    strlen(th0) == 64 && strlen(th1) == 64 && strcmp(th0, th1) != 0,
                                    "real v0 and v1 version_hash and tools_hash are distinct 64-hex digests");
            free(t_vh0);
            free(t_vh1);
            free(t_tr0);
            free(t_tr1);

            // 6a. Negative controls:
            //  - Capped/filtered run WITHOUT --allow-smoke MUST fail.
            //  - Unbound scoring compare-run WITHOUT --old-tools-record/--new-tools-record MUST fail.
            //  - Substituted wf_tokfuzz or substituted search binary against frozen tools record MUST fail.
            //  - Missing wf_calls on ONLY the new arm MUST fail (old_complete=1, new_complete=0, status=partial).
            //  - Spoofed --version-hash on search run MUST fail.
            char* cr_no_smoke[] = {
                (char*)search_bin, "compare-run",
                "--cohort-id", "g2-e2e", "--snapshot-id", "bad-cap", "--revision", "rev-pp", "--timestamp-utc", "1800021600",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--modes", cmp_modes_pp, "--host", "v3", "--tools", "gen", "--wf-gen", (char*)gen_path,
                "--old-seed", "571501", "--new-seed", "571502", "--budget", "10", "--order", "old-first",
                "--max-batches", "1", "--out-dir", cmp_bad, NULL,
            };
            ok = ok && expect_check(run_cmd(cr_no_smoke, NULL) != 0, "compare-run rejects filtered/capped run without --allow-smoke");

            char* cr_no_rec[] = {
                (char*)search_bin, "compare-run",
                "--cohort-id", "g2-e2e", "--snapshot-id", "bad-norec", "--revision", "rev-pp", "--timestamp-utc", "1800021600",
                "--modes", cmp_modes_pp, "--host", "v3", "--wf-gen", stub_tool, "--wf-calls", stub_tool,
                "--wf-tokfuzz", stub_tool, "--tokfuzz-list", stub_tflist, "--wf-opt-diff", stub_tool,
                "--csmith", stub_csmith, "--csmith-include", stub_csmith_inc, "--wf-fuzz", stub_fuzz,
                "--old-seed", "571505", "--new-seed", "571506", "--budget", "4", "--order", "old-first", "--jobs", "1",
                "--out-dir", cmp_bad, NULL,
            };
            ok = ok && expect_check(run_cmd(cr_no_rec, NULL) != 0, "scoring compare-run without --old-tools-record/--new-tools-record is rejected");

            char stub_tokfuzz_sub[PATH_MAX];
            char search_sub[PATH_MAX];
            snprintf(stub_tokfuzz_sub, sizeof(stub_tokfuzz_sub), "%s/stub_tokfuzz_sub.sh", cmp_root);
            snprintf(search_sub, sizeof(search_sub), "%s/search_sub", cmp_root);
            char sub_body[1024];
            snprintf(sub_body, sizeof(sub_body), "%s# substituted G3 tokfuzz binary\n", ok_tool_script);
            size_t sbin_len = 0;
            char* const sbin_bytes = read_all(search_bin, &sbin_len);
            bool wrote_sub = write_str(stub_tokfuzz_sub, sub_body) && chmod(stub_tokfuzz_sub, 0755) == 0 && sbin_bytes != NULL && sbin_len > 0;
            if (wrote_sub)
            {
                FILE* const sf = fopen(search_sub, "wb");
                const char extra = '\0';
                wrote_sub = sf != NULL && fwrite(sbin_bytes, 1, sbin_len, sf) == sbin_len && fwrite(&extra, 1, 1, sf) == 1 && fclose(sf) == 0 && chmod(search_sub, 0755) == 0;
            }
            free(sbin_bytes);
            ok = ok && expect_check(wrote_sub, "created substituted wf_tokfuzz and search binaries");
            char* cr_sub_tf[] = {
                (char*)search_bin, "compare-run",
                "--cohort-id", "g2-e2e", "--snapshot-id", "bad-sub-tf", "--revision", "rev-pp", "--timestamp-utc", "1800021600",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--modes", cmp_modes_pp, "--host", "v3", "--wf-gen", stub_tool, "--wf-calls", stub_tool,
                "--old-wf-tokfuzz", stub_tool, "--new-wf-tokfuzz", stub_tokfuzz_sub, "--tokfuzz-list", stub_tflist,
                "--wf-opt-diff", stub_tool, "--csmith", stub_csmith, "--csmith-include", stub_csmith_inc, "--wf-fuzz", stub_fuzz,
                "--old-seed", "571507", "--new-seed", "571508", "--budget", "4", "--order", "old-first", "--jobs", "1",
                "--out-dir", cmp_bad, NULL,
            };
            char* cr_sub_s[] = {
                (char*)search_bin, "compare-run",
                "--cohort-id", "g2-e2e", "--snapshot-id", "bad-sub-s", "--revision", "rev-pp", "--timestamp-utc", "1800021600",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--old-search", (char*)search_bin, "--new-search", search_sub,
                "--modes", cmp_modes_pp, "--host", "v3", "--wf-gen", stub_tool, "--wf-calls", stub_tool,
                "--wf-tokfuzz", stub_tool, "--tokfuzz-list", stub_tflist, "--wf-opt-diff", stub_tool,
                "--csmith", stub_csmith, "--csmith-include", stub_csmith_inc, "--wf-fuzz", stub_fuzz,
                "--old-seed", "571509", "--new-seed", "571510", "--budget", "4", "--order", "old-first", "--jobs", "1",
                "--out-dir", cmp_bad, NULL,
            };
            char* run_sub_s[] = {
                search_sub, "run", "--strict-scoring", "--version", "v1", "--tools-record", tr1_file,
                "--slot", "0", "--attempt", "1", "--seed", "571518", "--budget", "4", "--jobs", "1",
                "--host", "v3", "--modes", cmp_modes_pp, "--wf-gen", stub_tool, "--wf-calls", stub_tool,
                "--wf-tokfuzz", stub_tool, "--tokfuzz-list", stub_tflist, "--wf-opt-diff", stub_tool,
                "--csmith", stub_csmith, "--csmith-include", stub_csmith_inc, "--wf-fuzz", stub_fuzz,
                "--out-dir", cmp_bad, NULL,
            };
            ok = ok && expect_check(run_cmd(cr_sub_tf, NULL) != 0, "compare-run rejects substituted wf_tokfuzz binary against frozen tools record");
            ok = ok && expect_check(run_cmd(cr_sub_s, NULL) != 0, "compare-run rejects substituted search binary against frozen tools record");
            ok = ok && expect_check(run_cmd(run_sub_s, NULL) != 0, "direct search run rejects substituted /proc/self/exe against frozen tools record");

            char* cr_miss_calls[] = {
                (char*)search_bin, "compare-run", "--allow-smoke",
                "--cohort-id", "g2-e2e", "--snapshot-id", "bad-calls", "--revision", "rev-pp", "--timestamp-utc", "1800021600",
                "--modes", cmp_modes_pp, "--host", "v3", "--tools", "gen,calls",
                "--wf-gen", stub_tool, "--old-wf-calls", stub_tool, "--new-wf-calls", "/nonexistent-wf-calls",
                "--old-seed", "571511", "--new-seed", "571512", "--budget", "6", "--order", "old-first",
                "--max-batches", "1", "--out-dir", cmp_miss_calls, NULL,
            };
            ok = ok && expect_check(run_cmd(cr_miss_calls, NULL) != 0, "compare-run fails when new arm wf_calls is unavailable");
            char mc_tsv[PATH_MAX];
            snprintf(mc_tsv, sizeof(mc_tsv), "%s/paired.tsv", cmp_miss_calls);
            char* const mc_txt = read_all(mc_tsv, NULL);
            ok = ok && expect_check(mc_txt != NULL &&
                                    strstr(mc_txt, "old_complete\t1\n") != NULL &&
                                    strstr(mc_txt, "new_complete\t0\n") != NULL &&
                                    strstr(mc_txt, "status\tpartial\n") != NULL &&
                                    strstr(mc_txt, "scoring_eligible\t0\n") != NULL,
                                    "missing new-arm wf_calls records old_complete=1, new_complete=0, status=partial (never complete)");
            free(mc_txt);

            char spoof_dir[PATH_MAX];
            snprintf(spoof_dir, sizeof(spoof_dir), "%s/spoof-run", cmp_root);
            char* spoof_cmd[] = {
                (char*)search_bin, "run", "--version", "v0", "--version-hash", h1,
                "--slot", "0", "--attempt", "1", "--seed", "571519", "--budget", "4", "--jobs", "1",
                "--host", "v3", "--modes", cmp_modes_pp, "--wf-gen", stub_tool, "--tools", "gen",
                "--max-batches", "1", "--out-dir", spoof_dir, NULL,
            };
            ok = ok && expect_check(run_cmd(spoof_cmd, NULL) != 0, "search run rejects spoofed --version-hash");

            // 6b. Smoke compare-run (--allow-smoke) on real wf_gen proves v1 catches G2 pp-space (only_new)
            // while both v0 and v1 catch character (both), AND keeps paired.tsv visibly non-scoring (status=smoke).
            char* cr1[] = {
                (char*)search_bin, "compare-run", "--allow-smoke",
                "--cohort-id", "g2-e2e", "--snapshot-id", "smoke-pp", "--revision", "rev-pp", "--timestamp-utc", "1800021600",
                "--old-version", "v0", "--new-version", "v1",
                "--expected-old-hash", h0, "--expected-new-hash", h1,
                "--modes", cmp_modes_pp, "--host", "v3", "--profiles", "v3/base/plain",
                "--tools", "gen", "--wf-gen", (char*)gen_path,
                "--old-seed", "571501", "--new-seed", "571502",
                "--budget", "30", "--order", "old-first",
                "--batch-cases", "12", "--max-batches", "3", "--jobs", "2",
                "--out-dir", cmp_s1, NULL,
            };
            ok = ok && expect_check(run_cmd(cr1, NULL) == 0, "compare-run --allow-smoke snap1 (old-first, pp-space) completes cleanly");
            char p1_tsv[PATH_MAX], s1_old_c[PATH_MAX], s1_new_c[PATH_MAX];
            snprintf(p1_tsv, sizeof(p1_tsv), "%s/paired.tsv", cmp_s1);
            snprintf(s1_old_c, sizeof(s1_old_c), "%s/old/candidates.tsv", cmp_s1);
            snprintf(s1_new_c, sizeof(s1_new_c), "%s/new/candidates.tsv", cmp_s1);
            char* const p1_txt = read_all(p1_tsv, NULL);
            char* const s1_oc = read_all(s1_old_c, NULL);
            char* const s1_nc = read_all(s1_new_c, NULL);
            const bool s1_v0_missed = s1_oc != NULL && strstr(s1_oc, "\twf_gen\t") == NULL;
            const bool s1_v1_found = s1_nc != NULL && strstr(s1_nc, "\twf_gen\twrong\tpp-v1-") != NULL;
            ok = ok && expect_check(p1_txt != NULL &&
                                    strstr(p1_txt, "status\tsmoke\n") != NULL &&
                                    strstr(p1_txt, "scoring_eligible\t0\n") != NULL &&
                                    strstr(p1_txt, "order\told-first\n") != NULL &&
                                    strstr(p1_txt, "budget_sec_each\t30\n") != NULL &&
                                    s1_v0_missed && s1_v1_found,
                                    "paired smoke snap1 catches G2 pp-space ONLY in v1 (only_new) and marks status=smoke, scoring_eligible=0");
            free(p1_txt);
            free(s1_oc);
            free(s1_nc);

            char* cr2[] = {
                (char*)search_bin, "compare-run", "--allow-smoke",
                "--cohort-id", "g2-e2e", "--snapshot-id", "smoke-ch", "--revision", "rev-ch", "--timestamp-utc", "1800043200",
                "--old-version", "v0", "--new-version", "v1",
                "--expected-old-hash", h0, "--expected-new-hash", h1,
                "--modes", cmp_modes_ch, "--host", "v3", "--profiles", "v3/base/plain",
                "--tools", "gen", "--wf-gen", (char*)gen_path,
                "--old-seed", "571503", "--new-seed", "571504",
                "--budget", "30", "--order", "new-first",
                "--batch-cases", "12", "--max-batches", "7", "--jobs", "2",
                "--out-dir", cmp_s2, NULL,
            };
            ok = ok && expect_check(run_cmd(cr2, NULL) == 0, "compare-run --allow-smoke snap2 (new-first, character) completes cleanly");
            char p2_tsv[PATH_MAX], s2_old_c[PATH_MAX], s2_new_c[PATH_MAX];
            snprintf(p2_tsv, sizeof(p2_tsv), "%s/paired.tsv", cmp_s2);
            snprintf(s2_old_c, sizeof(s2_old_c), "%s/old/candidates.tsv", cmp_s2);
            snprintf(s2_new_c, sizeof(s2_new_c), "%s/new/candidates.tsv", cmp_s2);
            char* const p2_txt = read_all(p2_tsv, NULL);
            char* const s2_oc = read_all(s2_old_c, NULL);
            char* const s2_nc = read_all(s2_new_c, NULL);
            const bool s2_v0_found = s2_oc != NULL && strstr(s2_oc, "\twf_gen\twrong\t") != NULL;
            const bool s2_v1_found = s2_nc != NULL && strstr(s2_nc, "\twf_gen\twrong\t") != NULL;
            ok = ok && expect_check(p2_txt != NULL &&
                                    strstr(p2_txt, "status\tsmoke\n") != NULL &&
                                    strstr(p2_txt, "scoring_eligible\t0\n") != NULL &&
                                    strstr(p2_txt, "order\tnew-first\n") != NULL &&
                                    s2_v0_found && s2_v1_found,
                                    "paired smoke snap2 catches shared character fault in BOTH v0 and v1 (both) and marks status=smoke");
            free(p2_txt);
            free(s2_oc);
            free(s2_nc);

            // 6c. Full scoring-eligible 2-job snapshots with frozen tool records, advancing snapshot compiler
            // (rev-ch uses a new compiler stub & modes file AND a moved checkout whose tokfuzz.c changed)
            // -> compare-aggregate -> blinded compare-checkpoint -> blocked compare -> 4-CPU rejection -> four-way report.
            char cmp_stub_v2[PATH_MAX];
            char cmp_modes_moved[PATH_MAX];
            char moving_root[PATH_MAX];
            char moving_sub[PATH_MAX];
            char moving_tf[PATH_MAX];
            char cmp_plan_cpus4[PATH_MAX];
            char cmp_man_cpus4[PATH_MAX];
            snprintf(cmp_stub_v2, sizeof(cmp_stub_v2), "%s/stub_cc_v2.sh", cmp_root);
            snprintf(cmp_modes_moved, sizeof(cmp_modes_moved), "%s/modes-moved.tsv", cmp_root);
            snprintf(moving_root, sizeof(moving_root), "%s/moving-checkout", cmp_root);
            snprintf(moving_sub, sizeof(moving_sub), "%s/src/tests/compiler", moving_root);
            snprintf(moving_tf, sizeof(moving_tf), "%s/tokfuzz.c", moving_sub);
            snprintf(cmp_plan_cpus4, sizeof(cmp_plan_cpus4), "%s/plan-cpus4.tsv", cmp_root);
            snprintf(cmp_man_cpus4, sizeof(cmp_man_cpus4), "%s/manifest-cpus4.tsv", cmp_root);
            char modes_moved_body[2048];
            snprintf(modes_moved_body, sizeof(modes_moved_body),
                     "v3/base/plain\tO0\t%s\tcc\tcharacter\n"
                     "v3/base/plain\tO1\t%s\tcc\tcharacter\n"
                     "v3/base/plain\tO2\t%s\tcc\tcharacter\n"
                     "v3/base/plain\tO3\t%s\tcc\tcharacter\n",
                     cmp_stub_v2, cmp_stub_v2, cmp_stub_v2, cmp_stub_v2);
            char stub_v2_body[2200];
            snprintf(stub_v2_body, sizeof(stub_v2_body), "%s# snapshot compiler moved to rev-ch\n", stub_body);
            char mk_src[PATH_MAX], mk_tests[PATH_MAX];
            snprintf(mk_src, sizeof(mk_src), "%s/src", moving_root);
            snprintf(mk_tests, sizeof(mk_tests), "%s/src/tests", moving_root);
            ok = ok && write_str(cmp_stub_v2, stub_v2_body) && chmod(cmp_stub_v2, 0755) == 0 &&
                 write_str(cmp_modes_moved, modes_moved_body) &&
                 mkdir(moving_root, 0755) == 0 && mkdir(mk_src, 0755) == 0 && mkdir(mk_tests, 0755) == 0 && mkdir(moving_sub, 0755) == 0 &&
                 write_str(moving_tf, "/* moved checkout tokfuzz.c */\n");

            // Explicit --old-version-root pointing at a moved checkout whose sources no longer match tools-v0.tsv MUST fail!
            char* cr_moved_root[] = {
                (char*)search_bin, "compare-run",
                "--cohort-id", "g2-e2e", "--snapshot-id", "bad-mv", "--job", "0", "--revision", "rev-ch", "--timestamp-utc", "1800021600",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file, "--old-version-root", moving_root,
                "--modes", cmp_modes_moved, "--host", "v3", "--wf-gen", stub_tool, "--wf-calls", stub_tool,
                "--wf-tokfuzz", stub_tool, "--tokfuzz-list", stub_tflist, "--wf-opt-diff", stub_tool,
                "--csmith", stub_csmith, "--csmith-include", stub_csmith_inc, "--wf-fuzz", stub_fuzz,
                "--old-seed", "571611", "--new-seed", "571612", "--budget", "3", "--order", "new-first", "--jobs", "1",
                "--out-dir", cmp_bad, NULL,
            };
            ok = ok && expect_check(run_cmd(cr_moved_root, NULL) != 0,
                                    "compare-run rejects explicit --old-version-root whose sources drifted from frozen tools record");

            char* pl1[] = {
                (char*)search_bin, "compare-plan", "--cohort-id", "g2-e2e", "--revision", "rev-pp",
                "--snapshot-index", "0", "--jobs-per-snapshot", "2", "--job-budget", "6", "--cpus", "1", "--seed", "571601",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--modes", cmp_modes_pp, "--out-tsv", cmp_plan1, NULL,
            };
            char* pl2[] = {
                (char*)search_bin, "compare-plan", "--cohort-id", "g2-e2e", "--revision", "rev-ch",
                "--snapshot-index", "1", "--jobs-per-snapshot", "2", "--job-budget", "6", "--cpus", "1", "--seed", "571611",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--modes", cmp_modes_moved, "--out-tsv", cmp_plan2, NULL,
            };
            char* pl_c4[] = {
                (char*)search_bin, "compare-plan", "--cohort-id", "g2-e2e", "--revision", "rev-pp",
                "--snapshot-index", "0", "--jobs-per-snapshot", "2", "--job-budget", "6", "--cpus", "4", "--seed", "571601",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--modes", cmp_modes_pp, "--out-tsv", cmp_plan_cpus4, NULL,
            };
            ok = ok && expect_check(run_cmd(pl1, NULL) == 0 && run_cmd(pl2, NULL) == 0 && run_cmd(pl_c4, NULL) == 0,
                                    "2-job scoring compare-plans with frozen tool records succeed (including advancing snapshot compiler)");
            char* j10[] = {
                (char*)search_bin, "compare-run",
                "--cohort-id", "g2-e2e", "--snapshot-id", "snap-pp", "--job", "0", "--revision", "rev-pp", "--timestamp-utc", "1800000000",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--expected-old-tools-hash", th0, "--expected-new-tools-hash", th1,
                "--modes", cmp_modes_pp, "--host", "v3", "--wf-gen", stub_tool, "--wf-calls", stub_tool,
                "--wf-tokfuzz", stub_tool, "--tokfuzz-list", stub_tflist, "--wf-opt-diff", stub_tool,
                "--csmith", stub_csmith, "--csmith-include", stub_csmith_inc, "--wf-fuzz", stub_fuzz,
                "--old-seed", "571601", "--new-seed", "571602", "--budget", "3", "--order", "old-first", "--jobs", "1",
                "--out-dir", cmp_j10, NULL,
            };
            char* j11[] = {
                (char*)search_bin, "compare-run",
                "--cohort-id", "g2-e2e", "--snapshot-id", "snap-pp", "--job", "1", "--revision", "rev-pp", "--timestamp-utc", "1800000000",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--expected-old-tools-hash", th0, "--expected-new-tools-hash", th1,
                "--modes", cmp_modes_pp, "--host", "v3", "--wf-gen", stub_tool, "--wf-calls", stub_tool,
                "--wf-tokfuzz", stub_tool, "--tokfuzz-list", stub_tflist, "--wf-opt-diff", stub_tool,
                "--csmith", stub_csmith, "--csmith-include", stub_csmith_inc, "--wf-fuzz", stub_fuzz,
                "--old-seed", "571603", "--new-seed", "571604", "--budget", "3", "--order", "new-first", "--jobs", "1",
                "--out-dir", cmp_j11, NULL,
            };
            // Run snap-ch (compare-plan + both compare-run jobs) from inside moving_root (a moving checkout whose
            // tokfuzz.c and compiler both moved, while frozen tool binaries, known.tsv and tool records stay unchanged!).
            char* const orig_cwd = getcwd(NULL, 0);
            char abs_search[PATH_MAX];
            char abs_known[PATH_MAX];
            ok = ok && orig_cwd != NULL &&
                 realpath(search_bin, abs_search) != NULL &&
                 realpath("src/samples/compiler/search/known.tsv", abs_known) != NULL &&
                 chdir(moving_root) == 0;
            char* pl2_mv[] = {
                abs_search, "compare-plan", "--cohort-id", "g2-e2e", "--revision", "rev-ch",
                "--snapshot-index", "1", "--jobs-per-snapshot", "2", "--job-budget", "6", "--cpus", "1", "--seed", "571611",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--old-known", abs_known, "--new-known", abs_known,
                "--modes", cmp_modes_moved, "--out-tsv", cmp_plan2, NULL,
            };
            char* j20[] = {
                abs_search, "compare-run",
                "--cohort-id", "g2-e2e", "--snapshot-id", "snap-ch", "--job", "0", "--revision", "rev-ch", "--timestamp-utc", "1800021600",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--old-known", abs_known, "--new-known", abs_known,
                "--modes", cmp_modes_moved, "--host", "v3", "--wf-gen", stub_tool, "--wf-calls", stub_tool,
                "--wf-tokfuzz", stub_tool, "--tokfuzz-list", stub_tflist, "--wf-opt-diff", stub_tool,
                "--csmith", stub_csmith, "--csmith-include", stub_csmith_inc, "--wf-fuzz", stub_fuzz,
                "--old-seed", "571611", "--new-seed", "571612", "--budget", "3", "--order", "new-first", "--jobs", "1",
                "--out-dir", cmp_j20, NULL,
            };
            char* j21[] = {
                abs_search, "compare-run",
                "--cohort-id", "g2-e2e", "--snapshot-id", "snap-ch", "--job", "1", "--revision", "rev-ch", "--timestamp-utc", "1800021600",
                "--old-tools-record", tr0_file, "--new-tools-record", tr1_file,
                "--old-known", abs_known, "--new-known", abs_known,
                "--modes", cmp_modes_moved, "--host", "v3", "--wf-gen", stub_tool, "--wf-calls", stub_tool,
                "--wf-tokfuzz", stub_tool, "--tokfuzz-list", stub_tflist, "--wf-opt-diff", stub_tool,
                "--csmith", stub_csmith, "--csmith-include", stub_csmith_inc, "--wf-fuzz", stub_fuzz,
                "--old-seed", "571613", "--new-seed", "571614", "--budget", "3", "--order", "old-first", "--jobs", "1",
                "--out-dir", cmp_j21, NULL,
            };
            const bool j2_ok = ok && run_cmd(pl2_mv, NULL) == 0 && run_cmd(j20, NULL) == 0 && run_cmd(j21, NULL) == 0;
            if (orig_cwd != NULL)
            {
                (void)chdir(orig_cwd);
                free(orig_cwd);
            }
            ok = ok && expect_check(run_cmd(j10, NULL) == 0 && run_cmd(j11, NULL) == 0 && j2_ok,
                                    "full scoring-eligible compare-plan + compare-run succeed with frozen tool records, including from a moving checkout with updated snapshot compiler");
            char* agg1[] = {
                (char*)search_bin, "compare-aggregate", "--plan", cmp_plan1, "--in-root", cmp_agg1_root,
                "--snapshot-id", "snap-pp", "--timestamp-utc", "1800000000", "--out-row", cmp_row1, NULL,
            };
            char* agg2[] = {
                (char*)search_bin, "compare-aggregate", "--plan", cmp_plan2, "--in-root", cmp_agg2_root,
                "--snapshot-id", "snap-ch", "--timestamp-utc", "1800021600", "--out-row", cmp_row2, NULL,
            };
            char* agg_bad_cpus[] = {
                (char*)search_bin, "compare-aggregate", "--plan", cmp_plan_cpus4, "--in-root", cmp_agg1_root,
                "--snapshot-id", "snap-pp", "--timestamp-utc", "1800000000", "--out-row", cmp_bad, NULL,
            };
            ok = ok && expect_check(run_cmd(agg1, NULL) == 0 && run_cmd(agg2, NULL) == 0,
                                    "compare-aggregate builds complete balanced scoring snapshot rows from live compare-run jobs");
            ok = ok && expect_check(run_cmd(agg_bad_cpus, NULL) != 0,
                                    "compare-aggregate rejects jobs=1 live runs against a cpus=4 plan");
            char* const s1_rtxt = read_all(cmp_row1, NULL);
            char* const s2_rtxt = read_all(cmp_row2, NULL);
            ok = ok && expect_check(s1_rtxt != NULL && s2_rtxt != NULL &&
                                    strncmp(s1_rtxt, "snap-pp\tg2-e2e\t0\t1800000000\trev-pp\t", 34) == 0 &&
                                    strncmp(s2_rtxt, "snap-ch\tg2-e2e\t1\t1800021600\trev-ch\t", 34) == 0 &&
                                    strstr(s1_rtxt, th0) != NULL && strstr(s1_rtxt, th1) != NULL &&
                                    strstr(s1_rtxt, "\t1\t6\t6\t") != NULL && strstr(s1_rtxt, "\tbalanced\t2\t2\tgen,calls,tokfuzz,csmith,fuzz\tv3/base/plain\t1\tcomplete\n") != NULL &&
                                    strstr(s2_rtxt, "\t1\t6\t6\t") != NULL && strstr(s2_rtxt, "\tbalanced\t2\t2\tgen,calls,tokfuzz,csmith,fuzz\tv3/base/plain\t1\tcomplete\n") != NULL,
                                    "aggregated live snapshot rows carry tools hashes, planned cpus=1, summed budget, balanced order and scoring_eligible=1");

            // Negative controls on compare-run: mismatched --job/--slot, shared corpus, equal seeds, wrong expected hash must fail.
            char shared_corp[PATH_MAX];
            snprintf(shared_corp, sizeof(shared_corp), "%s/shared-corpus", cmp_root);
            char* cr_bad_slot[] = {
                (char*)search_bin, "compare-run", "--allow-smoke",
                "--cohort-id", "g2-e2e", "--snapshot-id", "bad0", "--job", "1", "--slot", "0", "--modes", cmp_modes_pp,
                "--old-seed", "11", "--new-seed", "12", "--budget", "10", "--order", "old-first",
                "--out-dir", cmp_bad, NULL,
            };
            char* cr_bad_corp[] = {
                (char*)search_bin, "compare-run", "--allow-smoke",
                "--cohort-id", "g2-e2e", "--snapshot-id", "bad1", "--modes", cmp_modes_pp,
                "--old-seed", "11", "--new-seed", "12", "--budget", "10", "--order", "old-first",
                "--old-corpus", shared_corp, "--new-corpus", shared_corp, "--out-dir", cmp_bad, NULL,
            };
            char* cr_bad_seed[] = {
                (char*)search_bin, "compare-run", "--allow-smoke",
                "--cohort-id", "g2-e2e", "--snapshot-id", "bad2", "--modes", cmp_modes_pp,
                "--old-seed", "11", "--new-seed", "11", "--budget", "10", "--order", "old-first",
                "--out-dir", cmp_bad, NULL,
            };
            char* cr_bad_hash[] = {
                (char*)search_bin, "compare-run", "--allow-smoke",
                "--cohort-id", "g2-e2e", "--snapshot-id", "bad3", "--modes", cmp_modes_pp,
                "--expected-old-hash", h1, "--expected-new-hash", h1,
                "--old-seed", "11", "--new-seed", "12", "--budget", "10", "--order", "old-first",
                "--out-dir", cmp_bad, NULL,
            };
            ok = ok && expect_check(run_cmd(cr_bad_slot, NULL) != 0, "compare-run rejects --slot differing from --job");
            ok = ok && expect_check(run_cmd(cr_bad_corp, NULL) != 0, "compare-run rejects shared corpus directory");
            ok = ok && expect_check(run_cmd(cr_bad_seed, NULL) != 0, "compare-run rejects identical old and new seeds");
            ok = ok && expect_check(run_cmd(cr_bad_hash, NULL) != 0, "compare-run rejects expected version_hash mismatch");

            // Feed aggregated live snapshot rows into compare-checkpoint and compare (1-CPU cohort passes, 4-CPU cohort rejects!).
            char man_buf[2048];
            char man_c4_buf[2048];
            snprintf(man_buf, sizeof(man_buf),
                     "cohort_id\tg2-e2e\nfreeze_utc\t1800000000\nentry_start_utc\t1800000000\nentry_end_utc\t1800604800\n"
                     "detect_end_utc\t1801209600\nsnapshot_end_utc\t1800691200\nsnapshot_interval_sec\t21600\n"
                     "old_version\tv0\nold_revision\t886c9a1408\nold_version_hash\t%s\nold_tools_hash\t%s\n"
                     "new_version\tv1\nnew_revision\t9c96aa4712\nnew_version_hash\t%s\nnew_tools_hash\t%s\n"
                     "cpus_per_job\t1\nbudget_per_snapshot_sec\t6\ndiscover_pct\t90\nshrink_pct\t10\nmin_exposed\t50\n",
                     h0, th0, h1, th1);
            snprintf(man_c4_buf, sizeof(man_c4_buf),
                     "cohort_id\tg2-e2e\nfreeze_utc\t1800000000\nentry_start_utc\t1800000000\nentry_end_utc\t1800604800\n"
                     "detect_end_utc\t1801209600\nsnapshot_end_utc\t1800691200\nsnapshot_interval_sec\t21600\n"
                     "old_version\tv0\nold_revision\t886c9a1408\nold_version_hash\t%s\nold_tools_hash\t%s\n"
                     "new_version\tv1\nnew_revision\t9c96aa4712\nnew_version_hash\t%s\nnew_tools_hash\t%s\n"
                     "cpus_per_job\t4\nbudget_per_snapshot_sec\t6\ndiscover_pct\t90\nshrink_pct\t10\nmin_exposed\t50\n",
                     h0, th0, h1, th1);
            char snaps_buf[4096];
            snprintf(snaps_buf, sizeof(snaps_buf), "%s%s", s1_rtxt != NULL ? s1_rtxt : "", s2_rtxt != NULL ? s2_rtxt : "");
            static const char defs_buf[] =
                "D-PP-SPACE\t-\tcompiler\tolder\tconfirmed\t1800000000\t1\tsnap-pp\t1\t1\t0\t1\t-\tsnap-pp\tno_row\t-\tG2 pp-v1 caught comment separator bug\n"
                "D-CHAR-FLT\t-\tcompiler\tolder\tconfirmed\t1800021600\t2\tsnap-pp,snap-ch\t1\t1\t1\t1\tsnap-ch\tsnap-ch\t-\t-\tShared G1/G2 character bug\n";
            ok = ok && write_str(cmp_man, man_buf) && write_str(cmp_man_cpus4, man_c4_buf) &&
                 write_str(cmp_snaps, snaps_buf) && write_str(cmp_defs, defs_buf);
            char* ck_c4_cmd[] = {
                (char*)search_bin, "compare-checkpoint", "--manifest", cmp_man_cpus4, "--snapshots", cmp_snaps,
                "--defects", cmp_defs, "--out-tsv", cmp_ck, NULL,
            };
            char* cmp_c4_cmd[] = {
                (char*)search_bin, "compare", "--manifest", cmp_man_cpus4, "--snapshots", cmp_snaps,
                "--defects", cmp_defs, "--final-after-extension", "--out-tsv", cmp_tsv, NULL,
            };
            ok = ok && expect_check(run_cmd(ck_c4_cmd, NULL) != 0 && run_cmd(cmp_c4_cmd, NULL) != 0,
                                    "1-CPU live snapshot rows are rejected against a 4-CPU cohort manifest");
            char* ck_cmd[] = {
                (char*)search_bin, "compare-checkpoint", "--manifest", cmp_man, "--snapshots", cmp_snaps,
                "--defects", cmp_defs, "--out-tsv", cmp_ck, NULL,
            };
            char* cmp_blocked[] = {
                (char*)search_bin, "compare", "--manifest", cmp_man, "--snapshots", cmp_snaps,
                "--defects", cmp_defs, "--out-tsv", cmp_tsv, NULL,
            };
            char* cmp_final[] = {
                (char*)search_bin, "compare", "--manifest", cmp_man, "--snapshots", cmp_snaps,
                "--defects", cmp_defs, "--final-after-extension", "--out-tsv", cmp_tsv, "--out-md", cmp_md, NULL,
            };
            ok = ok && expect_check(run_cmd(ck_cmd, NULL) == 0, "compare-checkpoint succeeds on live aggregated cohort");
            char* const ck_txt = read_all(cmp_ck, NULL);
            ok = ok && expect_check(ck_txt != NULL &&
                                    strstr(ck_txt, "# primary_exposed_judged\t2\n") != NULL &&
                                    strstr(ck_txt, "# checkpoint_decision\textend_7d\n") != NULL &&
                                    strstr(ck_txt, "only_new") == NULL && strstr(ck_txt, "gain") == NULL,
                                    "live compare-checkpoint returns blinded extend_7d with zero result leakage");
            free(ck_txt);
            ok = ok && expect_check(run_cmd(cmp_blocked, NULL) != 0, "search compare blocks unblinding at n=2 without --final-after-extension");
            ok = ok && expect_check(run_cmd(cmp_final, NULL) == 0, "search compare --final-after-extension renders four-way report");
            char* const fw_tsv = read_all(cmp_tsv, NULL);
            char* const fw_md = read_all(cmp_md, NULL);
            ok = ok && expect_check(fw_tsv != NULL && fw_md != NULL &&
                                    strstr(fw_tsv, "# comparison_valid\t1\n") != NULL &&
                                    strstr(fw_tsv, "# complete_snapshots\t2\n") != NULL &&
                                    strstr(fw_tsv, "# order_balanced\t1\n") != NULL &&
                                    strstr(fw_tsv, "compiler\tfull\tall\tolder\t2\t1\t0\t1\t0\t0.5000\t") != NULL &&
                                    strstr(fw_tsv, "\tno_difference\tunderpowered_final\t0\t0\t0\n") != NULL &&
                                    strstr(fw_md, "# Comparative Four-Way Report (`g2-e2e`)") != NULL,
                                    "end-to-end compare-run + compare-aggregate + compare verifies both=1, only_new=1, order_balanced=1 and underpowered_final");
            free(fw_tsv);
            free(fw_md);
            free(s1_rtxt);
            free(s2_rtxt);
            free(abs_gen);
        }

        mock_stop(&mock);
    }
    if (root != NULL)
    {
        rm_tree(root);
    }
    free(self_abs);
    printf("search e2e planted-fault proof: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

int main(int argc, char** argv)
{
    int rc = 0;
    if (argc == 3 && strcmp(argv[1], "--emit-torn-events") == 0)
    {
        rc = run_emit_torn_helper(argv[2]);
    }
    else
    {
        rc = run_e2e_tests(argc, argv);
    }
    return rc;
}
