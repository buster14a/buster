// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// End-to-end G1 proof fixture for src/buster/tools/ci/search.c (#5715):
//   1. Proves a planted wrong result is reported EXACTLY ONCE over real HTTP (loopback POSIX TCP mock of GitHub's
//      REST + GraphQL API) across multiple failing cases, multiple seeds, multiple slots, and consecutive hourly runs.
//   2. Proves a co-occurring known refusal and known fallback in the EXACT SAME case never hide a planted wrong result.
//   3. Proves a distinct second wrong result opens a second issue (deduplication does not over-collapse).
//   4. Proves #7187 multi-word subcommand invocation (`stub cc ...`) works end-to-end through modes.tsv.
//   5. Proves reference-compiler crashes (SIGSEGV) cost one case without stopping the run.
//   6. Proves GraphQL merge-queue planning over HTTP (empty -> 8 slots, busy -> 2 slots, error -> fail-safe 2 slots).
//   7. When given `--wf-gen BIN` (defaulting to build/wf_gen when present), runs the REAL wf_gen planted fault
//      (`wf_gen fault`) behind a #7187 multi-word `stub cc` wrapper across two seeded runs and proves shrinking +
//      exactly-once issue filing.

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
            const bool page1 = strstr(req, "page=1") != NULL || strstr(req, "page=") == NULL;
            if (!page1)
            {
                send_http(fd, 200, "OK", "[]");
            }
            else
            {
                char* const ctext = read_all(m->count_file, NULL);
                const uint32_t count = ctext != NULL ? (uint32_t)strtoul(ctext, NULL, 10) : 0;
                free(ctext);
                char* arr = calloc(1, 524288);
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
                            if (pos + ilen + 4 < 524288)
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
        }
        else if (strncmp(req, "POST /repos/", 12) == 0 && strstr(req, "/issues ") != NULL)
        {
            char* const ctext = read_all(m->count_file, NULL);
            const uint32_t next = (ctext != NULL ? (uint32_t)strtoul(ctext, NULL, 10) : 0) + 1;
            free(ctext);
            char nbuf[32];
            snprintf(nbuf, sizeof(nbuf), "%u\n", next);
            (void)write_str(m->count_file, nbuf);
            // Store created issue JSON by injecting "number" and "html_url" right after opening '{'.
            char* stored = calloc(1, strlen(body) + 256);
            if (stored != NULL && body[0] == '{')
            {
                snprintf(stored, strlen(body) + 256,
                         "{\"number\":%u,\"html_url\":\"http://127.0.0.1:%u/issues/%u\",%s",
                         next, (unsigned)m->port, next, body + 1);
                char ipath[PATH_MAX];
                snprintf(ipath, sizeof(ipath), "%s/%u.json", m->issues_dir, next);
                (void)write_str(ipath, stored);
                send_http(fd, 201, "Created", stored);
                free(stored);
            }
            else
            {
                free(stored);
                send_http(fd, 400, "Bad Request", "{\"message\":\"invalid json\"}");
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
    snprintf(m->count_file, sizeof(m->count_file), "%s/count", m->dir);
    bool ok = mkdir(m->dir, 0755) == 0 && mkdir(m->issues_dir, 0755) == 0 &&
              write_str(m->queue_mode_file, "empty\n") && write_str(m->count_file, "0\n");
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
        else if (argv[i][0] != '-')
        {
            search_bin = argv[i];
        }
    }
    if (real_wf_gen == NULL && access("build/wf_gen", X_OK) == 0)
    {
        real_wf_gen = "build/wf_gen";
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
        char mat_empty[PATH_MAX];
        char tsv_empty[PATH_MAX];
        char mat_busy[PATH_MAX];
        char tsv_busy[PATH_MAX];
        char mat_err[PATH_MAX];
        char tsv_err[PATH_MAX];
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
        ok = ok && expect_check(t_empty != NULL && strstr(t_empty, "queue_state\tempty\n") != NULL && strstr(t_empty, "total_slots\t8\n") != NULL, "empty queue gives 8 slots");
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
        // Test 2: Planted wrong result reported EXACTLY ONCE across:
        //   - #7187 multi-word `buster cc` modes table
        //   - co-occurring known refusal + known fallback in the EXACT SAME case
        //   - reference compiler crash in the same batch (does not stop run)
        //   - multiple hits per slot, multiple slots with different seeds, and a 2nd hourly run
        //   - targeted shrinking (`replay --shrink`)
        //   - distinct second defect opens issue #2 (no over-collapsing)
        // -------------------------------------------------------------------
        char stub_cc[PATH_MAX];
        char modes_file[PATH_MAX];
        char fake_gen[PATH_MAX];
        char fake_mode[PATH_MAX];
        snprintf(stub_cc, sizeof(stub_cc), "%s/buster-unified", root);
        snprintf(modes_file, sizeof(modes_file), "%s/modes.tsv", root);
        snprintf(fake_gen, sizeof(fake_gen), "%s/fake_wf_gen", root);
        snprintf(fake_mode, sizeof(fake_mode), "%s/fake_mode", root);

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

        // Fake wf_gen emitting deterministic events including co-occurring known refusal + planted wrong result
        // in the SAME case, reference crash, multiple different-byte hits of planted bug 1, and replay --shrink.
        char gen_script[4096];
        snprintf(gen_script, sizeof(gen_script),
                 "#!/bin/sh\n"
                 "set -e\n"
                 "sub=\"$1\"; shift\n"
                 "ev=\"\"; seed=\"1\"; lv=\"O0\"\n"
                 "while [ $# -gt 0 ]; do\n"
                 "  case \"$1\" in\n"
                 "    --events) ev=\"$2\"; shift 2 ;;\n"
                 "    --seed) seed=\"$2\"; shift 2 ;;\n"
                 "    --level) lv=\"$2\"; shift 2 ;;\n"
                 "    *) shift ;;\n"
                 "  esac\n"
                 "done\n"
                 "mode=\"$(cat \"%s\")\"\n"
                 "if [ \"$sub\" = \"replay\" ]; then\n"
                 "  if [ \"$mode\" = \"bug1\" ]; then\n"
                 "    printf 'expr:shrunk\\twrong\\texpr-O0\\tbytes from 0: 01 00, clang'\"'\"'s 02 00\\tint f(void){return 1;}\\n' > \"$ev\"\n"
                 "  else\n"
                 "    printf 'expr:shrunk2\\twrong\\texpr-O0\\tthe size is 4, clang'\"'\"'s 8\\tint bug2(void){return 2;}\\n' > \"$ev\"\n"
                 "  fi\n"
                 "  printf 'total\\t1\\t1\\n' >> \"$ev\"\n"
                 "  exit 1\n"
                 "fi\n"
                 "if [ \"$mode\" = \"bug1\" ]; then\n"
                 "  printf 'expr:tok-%%s-a\\trefused\\texpr-O0\\t-fPIC is incompatible with -O0 fallback emission\\tint big_case_a(void){int x=1;return x+2;}\\n' \"$seed\" > \"$ev\"\n"
                 "  printf 'expr:tok-%%s-a\\twrong\\texpr-O0\\tbytes from 0: 11 22 33 44, clang'\"'\"'s ff 22 33 44\\tint big_case_a(void){int x=1;return x+2;}\\n' \"$seed\" >> \"$ev\"\n"
                 "  printf 'expr:tok-%%s-b\\twrong\\texpr-O0\\tbytes from 12: aa bb cc dd, clang'\"'\"'s 00 bb cc dd\\tint big_case_b(void){int y=7;return y*3;}\\n' \"$seed\" >> \"$ev\"\n"
                 "  printf 'expr:tok-%%s-c\\treference\\tclang\\tclang crashed with signal 11\\tint crash_ref(void){return 0;}\\n' \"$seed\" >> \"$ev\"\n"
                 "  printf 'total\\t20\\t19\\n' >> \"$ev\"\n"
                 "  exit 1\n"
                 "else\n"
                 "  printf 'expr:tok-%%s-d\\twrong\\texpr-O0\\tthe size is 4, clang'\"'\"'s 8\\tint bug2(void){return 2;}\\n' \"$seed\" > \"$ev\"\n"
                 "  printf 'total\\t10\\t10\\n' >> \"$ev\"\n"
                 "  exit 1\n"
                 "fi\n",
                 fake_mode);
        ok = ok && write_str(fake_gen, gen_script) && chmod(fake_gen, 0755) == 0 && write_str(fake_mode, "bug1\n");

        char s0[PATH_MAX], s1[PATH_MAX], s2[PATH_MAX], s3[PATH_MAX];
        char r1[PATH_MAX], r2[PATH_MAX], r3[PATH_MAX];
        snprintf(s0, sizeof(s0), "%s/run1-slot0", root);
        snprintf(s1, sizeof(s1), "%s/run1-slot1", root);
        snprintf(s2, sizeof(s2), "%s/run2-slot0", root);
        snprintf(s3, sizeof(s3), "%s/run3-bug2", root);
        snprintf(r1, sizeof(r1), "%s/report1", root);
        snprintf(r2, sizeof(r2), "%s/report2", root);
        snprintf(r3, sizeof(r3), "%s/report3", root);

        char* run1_0[] = {
            (char*)search_bin, "run", "--slot", "0", "--seed", "111111", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", fake_gen, "--tools", "gen",
            "--max-batches", "2", "--out-dir", s0, "--revision", "rev111", NULL,
        };
        char* run1_1[] = {
            (char*)search_bin, "run", "--slot", "1", "--seed", "222222", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", fake_gen, "--tools", "gen",
            "--max-batches", "2", "--out-dir", s1, "--revision", "rev111", NULL,
        };
        ok = ok && expect_check(run_cmd(run1_0, NULL) == 0, "run1 slot0 succeeds");
        ok = ok && expect_check(run_cmd(run1_1, NULL) == 0, "run1 slot1 succeeds");

        char rtsv_path[PATH_MAX];
        snprintf(rtsv_path, sizeof(rtsv_path), "%s/run.tsv", s0);
        char* const r0_txt = read_all(rtsv_path, NULL);
        ok = ok && expect_check(r0_txt != NULL &&
                                strstr(r0_txt, "incomplete_batches\t0\n") != NULL &&
                                strstr(r0_txt, "known_gap\t2\n") != NULL &&
                                strstr(r0_txt, "reference_crash\t2\n") != NULL &&
                                strstr(r0_txt, "new_reportable_hits\t4\n") != NULL &&
                                strstr(r0_txt, "unique_candidates\t1\n") != NULL &&
                                strstr(r0_txt, "shrunk_candidates\t1\n") != NULL,
                                "co-occurring known refusal filtered, reference crash isolated, 4 wrong hits collapsed & shrunk to 1 candidate");
        free(r0_txt);

        // Report Run 1 (both slots together): MUST create EXACTLY 1 issue!
        char* rep1[] = {
            (char*)search_bin, "report", "--in-dir", s0, "--in-dir", s1,
            "--api-base", api_base, "--out-dir", r1, NULL,
        };
        ok = ok && expect_check(run_cmd(rep1, NULL) == 0, "report run1 succeeds");
        ok = ok && expect_check(mock_issue_count(&mock) == 1, "run1 opens EXACTLY 1 issue across 2 slots and 8 raw hits");
        char rep1_tsv_path[PATH_MAX];
        snprintf(rep1_tsv_path, sizeof(rep1_tsv_path), "%s/report.tsv", r1);
        char* const rep1_txt = read_all(rep1_tsv_path, NULL);
        ok = ok && expect_check(rep1_txt != NULL && strstr(rep1_txt, "\topened\t#1\t8\twf_gen\twrong\texpr-O0\t") != NULL,
                                "report1 records action=opened #1 with 8 total hits");
        free(rep1_txt);

        // Verify issue #1 body contains embedded key, shrunk reproducer, and #7187 mode command!
        char issue1_path[PATH_MAX];
        snprintf(issue1_path, sizeof(issue1_path), "%s/1.json", mock.issues_dir);
        char* const issue1 = read_all(issue1_path, NULL);
        ok = ok && expect_check(issue1 != NULL &&
                                strstr(issue1, "<!-- buster-search-key: ") != NULL &&
                                strstr(issue1, "int f(void){return 1;}") != NULL &&
                                strstr(issue1, "buster-unified cc --host-tier=v3") != NULL,
                                "issue #1 body holds search key, shrunk reproducer, and #7187 command");
        free(issue1);

        // Run 2 (next hourly run, fresh seed 333333, issue #1 still open): MUST create 0 new issues!
        char* run2_0[] = {
            (char*)search_bin, "run", "--slot", "0", "--seed", "333333", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", fake_gen, "--tools", "gen",
            "--max-batches", "1", "--out-dir", s2, "--revision", "rev222", NULL,
        };
        char* rep2[] = {
            (char*)search_bin, "report", "--in-dir", s2, "--api-base", api_base, "--out-dir", r2, NULL,
        };
        ok = ok && expect_check(run_cmd(run2_0, NULL) == 0, "run2 succeeds");
        ok = ok && expect_check(run_cmd(rep2, NULL) == 0, "report run2 succeeds");
        ok = ok && expect_check(mock_issue_count(&mock) == 1, "run2 creates ZERO duplicate issues while #1 is open");
        char rep2_tsv_path[PATH_MAX];
        snprintf(rep2_tsv_path, sizeof(rep2_tsv_path), "%s/report.tsv", r2);
        char* const rep2_txt = read_all(rep2_tsv_path, NULL);
        ok = ok && expect_check(rep2_txt != NULL && strstr(rep2_txt, "\talready_open\t#1\t") != NULL,
                                "report2 records already_open #1");
        free(rep2_txt);

        // Run 3 (distinct second bug): MUST open issue #2!
        ok = ok && write_str(fake_mode, "bug2\n");
        char* run3_0[] = {
            (char*)search_bin, "run", "--slot", "0", "--seed", "444444", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-gen", fake_gen, "--tools", "gen",
            "--max-batches", "1", "--out-dir", s3, "--revision", "rev333", NULL,
        };
        char* rep3[] = {
            (char*)search_bin, "report", "--in-dir", s3, "--api-base", api_base, "--out-dir", r3, NULL,
        };
        ok = ok && expect_check(run_cmd(run3_0, NULL) == 0, "run3 (distinct bug2) succeeds");
        ok = ok && expect_check(run_cmd(rep3, NULL) == 0, "report run3 succeeds");
        ok = ok && expect_check(mock_issue_count(&mock) == 2, "distinct second defect opens issue #2");

        // -------------------------------------------------------------------
        // Test 3: Real compiled wf_gen planted fault (`wf_gen fault`) behind
        // #7187 multi-word `buster cc` command across 2 fresh seeds -> reported ONCE!
        // -------------------------------------------------------------------
        if (ok && real_wf_gen != NULL && access(real_wf_gen, X_OK) == 0)
        {
            char* const abs_gen = realpath(real_wf_gen, NULL);
            char real_stub[PATH_MAX];
            char real_modes[PATH_MAX];
            snprintf(real_stub, sizeof(real_stub), "%s/buster-faulty", root);
            snprintf(real_modes, sizeof(real_modes), "%s/real-modes.tsv", root);
            // Plant a real miscompile in init mode via wf_gen's built-in `fault character` driver ('a' -> 'b').
            char rscript[4096];
            snprintf(rscript, sizeof(rscript),
                     "#!/bin/sh\n"
                     "set -e\n"
                     "sub=\"$1\"; shift\n"
                     "if [ \"$sub\" != \"cc\" ]; then exit 2; fi\n"
                     "shift\n"
                     "exec \"%s\" fault character clang \"$@\"\n",
                     abs_gen != NULL ? abs_gen : real_wf_gen);
            char rtable[4096];
            snprintf(rtable, sizeof(rtable),
                     "v3/base/plain\tO0\t%s\tcc\t-O0\n"
                     "v3/base/plain\tO1\t%s\tcc\t-O1\n"
                     "v3/base/plain\tO2\t%s\tcc\t-O2\n"
                     "v3/base/plain\tO3\t%s\tcc\t-O3\n",
                     real_stub, real_stub, real_stub, real_stub);
            ok = ok && write_str(real_stub, rscript) && chmod(real_stub, 0755) == 0 && write_str(real_modes, rtable);

            char rs1[PATH_MAX], rs2[PATH_MAX], rr1[PATH_MAX], rr2[PATH_MAX];
            snprintf(rs1, sizeof(rs1), "%s/real-run1", root);
            snprintf(rs2, sizeof(rs2), "%s/real-run2", root);
            snprintf(rr1, sizeof(rr1), "%s/real-rep1", root);
            snprintf(rr2, sizeof(rr2), "%s/real-rep2", root);
            const uint32_t before_real = mock_issue_count(&mock);
            char* rcmd1[] = {
                (char*)search_bin, "run", "--slot", "0", "--seed", "50501", "--budget", "25", "--jobs", "2",
                "--host", "v3", "--modes", real_modes, "--wf-gen", abs_gen != NULL ? abs_gen : (char*)real_wf_gen,
                "--tools", "gen", "--max-batches", "1", "--batch-cases", "30", "--out-dir", rs1, "--revision", "realrev1", NULL,
            };
            char* rcmd2[] = {
                (char*)search_bin, "run", "--slot", "0", "--seed", "60602", "--budget", "25", "--jobs", "2",
                "--host", "v3", "--modes", real_modes, "--wf-gen", abs_gen != NULL ? abs_gen : (char*)real_wf_gen,
                "--tools", "gen", "--max-batches", "1", "--batch-cases", "30", "--out-dir", rs2, "--revision", "realrev2", NULL,
            };
            char* rrep1[] = { (char*)search_bin, "report", "--in-dir", rs1, "--api-base", api_base, "--out-dir", rr1, NULL };
            char* rrep2[] = { (char*)search_bin, "report", "--in-dir", rs2, "--api-base", api_base, "--out-dir", rr2, NULL };
            ok = ok && expect_check(run_cmd(rcmd1, NULL) == 0, "real wf_gen planted-fault run1 succeeds");
            ok = ok && expect_check(run_cmd(rrep1, NULL) == 0, "real wf_gen planted-fault report1 succeeds");
            const uint32_t after_real1 = mock_issue_count(&mock);
            ok = ok && expect_check(after_real1 == before_real + 1, "real wf_gen planted fault opens EXACTLY 1 issue on run1");
            ok = ok && expect_check(run_cmd(rcmd2, NULL) == 0, "real wf_gen planted-fault run2 (new seed) succeeds");
            ok = ok && expect_check(run_cmd(rrep2, NULL) == 0, "real wf_gen planted-fault report2 succeeds");
            ok = ok && expect_check(mock_issue_count(&mock) == after_real1, "real wf_gen planted fault opens ZERO duplicates on run2");
            free(abs_gen);
        }

        // -------------------------------------------------------------------
        // Test 4: wf_tokfuzz reference-compiler SIGSEGV isolation
        // -------------------------------------------------------------------
        char crash_clang[PATH_MAX];
        char fake_tf[PATH_MAX];
        char tf_list[PATH_MAX];
        char tf_slot[PATH_MAX];
        snprintf(crash_clang, sizeof(crash_clang), "%s/crash-clang", root);
        snprintf(fake_tf, sizeof(fake_tf), "%s/fake_tokfuzz", root);
        snprintf(tf_list, sizeof(tf_list), "%s/tf.tsv", root);
        snprintf(tf_slot, sizeof(tf_slot), "%s/tf-slot", root);
        ok = ok && write_str(crash_clang, "#!/bin/sh\nkill -SEGV $$\n") && chmod(crash_clang, 0755) == 0;
        ok = ok && write_str(tf_list, "t/a\t/dev/null\n");
        ok = ok && write_str(fake_tf,
                             "#!/bin/sh\n"
                             "ev=\"\"\n"
                             "while [ $# -gt 0 ]; do\n"
                             "  if [ \"$1\" = \"--events\" ]; then ev=\"$2\"; shift 2; else shift; fi\n"
                             "done\n"
                             "printf '1:t/a:0\\tsplit\\tsplit\\tcc=accepts | opt=refuses\\tint x(void){return 0;}\\n' > \"$ev\"\n"
                             "printf 'total\\t1\\t1\\n' >> \"$ev\"\n"
                             "exit 1\n") && chmod(fake_tf, 0755) == 0;
        char* tf_cmd[] = {
            (char*)search_bin, "run", "--slot", "0", "--seed", "77777", "--budget", "6", "--jobs", "1",
            "--host", "v3", "--modes", modes_file, "--wf-tokfuzz", fake_tf, "--tokfuzz-list", tf_list,
            "--clang", crash_clang, "--tools", "tokfuzz", "--max-batches", "1", "--out-dir", tf_slot, NULL,
        };
        ok = ok && expect_check(run_cmd(tf_cmd, NULL) == 0, "tokfuzz reference crash does not stop run");
        char tf_run_path[PATH_MAX];
        snprintf(tf_run_path, sizeof(tf_run_path), "%s/run.tsv", tf_slot);
        char* const tf_txt = read_all(tf_run_path, NULL);
        ok = ok && expect_check(tf_txt != NULL &&
                                strstr(tf_txt, "reference_crash\t1\n") != NULL &&
                                strstr(tf_txt, "unique_candidates\t0\n") != NULL,
                                "crashing reference during tokfuzz split confirmation isolates 1 case as reference_crash");
        free(tf_txt);

        mock_stop(&mock);
    }
    if (root != NULL)
    {
        rm_tree(root);
    }
    printf("search e2e planted-fault proof: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
