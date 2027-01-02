// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Fixture suite for buster-wfd / buster-wfc (#7276 Phase 1, #5249), included by tests/compiler/gates_fixtures.c:
//   wf_gates --fixture daemon BUSTER_WF_CC [CLANG [BUSTER_WFD]]
//
// Proves:
//   1. Strictly blocking epoll/accept4 (--spin-us rejected).
//   2. Abstract ('@name') and filesystem AF_UNIX sockets, --ready-fd, --ping, --stats, --stop, and persistent
//      keepalive connections with zero false watch flushes when .o/.d outputs land beside headers.
//   3. Byte-identical .o and .d vs cold buster-cc across every wf_fx_batches group in given, reverse, and
//      deterministic shuffled orders, plus @manifest batches.
//   4. Sound H12 invalidation under both default inotify and --statx-verify: in-place header edits, atomic
//      tmp+rename, symlink target edit, symlink retarget, intermediate dir symlink retarget, dangling symlink
//      resolution, flat -I shadowing, nested -I shadowing (#5249), missing intermediate dir creation, missing
//      -I dir creation, #include "..." current-dir shadowing after cur_dir_blooms, __has_include 0->1 flip,
//      untracked header creation after inc_dir_bloom (verifying lseek rewind), and -include header edits.
//   5. Exact H15 request keying and client isolation (-D/-U/-I/-iquote/-std/-ansi/-pedantic/-MD/cwd/
//      SOURCE_DATE_EPOCH/TZ/umask/error diagnostics).
//   6. LRU slot and RSS cap eviction (--slots 2 --rss-cap-mb 16).
//   7. buster-wfc fallback to sibling buster-cc (missing socket, declined -o -, >4 KiB payload).
//   8. Clean daemon/client teardown (zero leaks under ASan+UBSan+LSan).

#include <sys/un.h>
#include "../../buster/compiler/daemon_wire.h"

#define BUSTER_WF_DM_MAX_ARGS 256

typedef struct WfDmStats WfDmStats;
struct WfDmStats
{
    uint64_t requests;
    uint64_t hits;
    uint64_t misses;
    uint64_t watch_flushes;
    uint64_t bloom_clears;
    uint64_t rss_evictions;
    uint64_t declined;
    uint64_t active_slots;
    uint64_t rss_bytes;
    bool valid;
};

typedef struct WfDmProc WfDmProc;
struct WfDmProc
{
    pid_t pid;
    char sock[108];
    char log[BUSTER_WF_FX_PATH];
    bool running;
};

typedef struct WfDmBins WfDmBins;
struct WfDmBins
{
    char wfd[PATH_MAX];
    char wfc[BUSTER_WF_FX_PATH];
    char bin_dir[BUSTER_WF_FX_PATH];
};

static bool wf_dm_write_all(int fd, const void* buf, size_t len)
{
    const uint8_t* p = (const uint8_t*)buf;
    size_t off = 0;
    bool ok = true;
    while (ok && off < len)
    {
        const ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
        if (n > 0)
        {
            off += (size_t)n;
        }
        else if (n == 0 || errno != EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static bool wf_dm_read_all(int fd, void* buf, size_t len)
{
    uint8_t* p = (uint8_t*)buf;
    size_t off = 0;
    bool ok = true;
    while (ok && off < len)
    {
        const ssize_t n = read(fd, p + off, len - off);
        if (n > 0)
        {
            off += (size_t)n;
        }
        else if (n == 0 || errno != EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static int wf_dm_connect(const char* sock_path)
{
    int result = -1;
    const size_t len = strlen(sock_path);
    const bool is_abs = sock_path[0] == '@';
    struct sockaddr_un addr = { 0 };
    const bool fits = is_abs ? (len > 1 && len <= sizeof(addr.sun_path)) : (len < sizeof(addr.sun_path));
    if (fits)
    {
        const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd >= 0)
        {
            addr.sun_family = AF_UNIX;
            socklen_t alen = 0;
            if (is_abs)
            {
                addr.sun_path[0] = '\0';
                memcpy(addr.sun_path + 1, sock_path + 1, len - 1);
                alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len);
            }
            else
            {
                memcpy(addr.sun_path, sock_path, len + 1);
                alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len + 1);
            }
            int rc = -1;
            do
            {
                rc = connect(fd, (const struct sockaddr*)&addr, alen);
            }
            while (rc < 0 && errno == EINTR);
            if (rc == 0)
            {
                result = fd;
            }
            else
            {
                close(fd);
            }
        }
    }
    return result;
}

static size_t wf_dm_put_str(uint8_t* dst, size_t off, const char* s)
{
    const uint32_t len = (uint32_t)strlen(s);
    memcpy(dst + off, &len, sizeof(len));
    memcpy(dst + off + sizeof(len), s, (size_t)len + 1);
    return off + sizeof(len) + len + 1;
}

// Sends one framed request over an open keepalive connection (fd).
static bool wf_dm_rpc(
    int fd, uint32_t kind, bool close_after, const char* cwd, const char* sde, const char* tz, uint32_t mask,
    const char* const* args, uint32_t argc, int* out_exit, char* out_buf, size_t out_cap, char* err_buf, size_t err_cap)
{
    bool ok = false;
    if (out_buf != NULL && out_cap != 0)
    {
        out_buf[0] = '\0';
    }
    if (err_buf != NULL && err_cap != 0)
    {
        err_buf[0] = '\0';
    }
    struct stat st = { 0 };
    const char* const dir = cwd != NULL ? cwd : "/";
    if (stat(dir, &st) == 0)
    {
        const char* const strs[WF_DAEMON_CLIENT_STRINGS] = {
            [WF_DAEMON_CLIENT_DIRECTORY] = dir,
            [WF_DAEMON_CLIENT_SOURCE_DATE_EPOCH] = sde != NULL ? sde : "",
            [WF_DAEMON_CLIENT_TZ] = tz != NULL ? tz : "",
        };
        size_t payload = 0;
        for (uint32_t s = 0; s < WF_DAEMON_CLIENT_STRINGS; s += 1)
        {
            payload += 4 + strlen(strs[s]) + 1;
        }
        for (uint32_t i = 0; i < argc; i += 1)
        {
            payload += 4 + strlen(args[i]) + 1;
        }
        const size_t total = sizeof(WfDaemonWireRequest) + payload;
        uint8_t* const wire = (uint8_t*)malloc(total);
        if (wire != NULL)
        {
            const uint32_t flags = (close_after ? BUSTER_WF_DAEMON_FLAG_CLOSE : 0) |
                                   (sde != NULL ? BUSTER_WF_DAEMON_FLAG_HAS_SDE : 0) |
                                   (tz != NULL ? BUSTER_WF_DAEMON_FLAG_HAS_TZ : 0);
            const WfDaemonWireRequest req = {
                .magic = BUSTER_WF_DAEMON_MAGIC,
                .kind = kind,
                .flags = flags,
                .argc = argc,
                .payload_bytes = (uint32_t)payload,
                .mask = mask,
                .device = (uint64_t)st.st_dev,
                .inode = (uint64_t)st.st_ino,
            };
            memcpy(wire, &req, sizeof(req));
            size_t cursor = sizeof(req);
            for (uint32_t s = 0; s < WF_DAEMON_CLIENT_STRINGS; s += 1)
            {
                cursor = wf_dm_put_str(wire, cursor, strs[s]);
            }
            for (uint32_t i = 0; i < argc; i += 1)
            {
                cursor = wf_dm_put_str(wire, cursor, args[i]);
            }
            WfDaemonWireResponse resp = { 0 };
            if (wf_dm_write_all(fd, wire, total) &&
                wf_dm_read_all(fd, &resp, sizeof(resp)) &&
                resp.magic == BUSTER_WF_DAEMON_MAGIC)
            {
                uint8_t* const ob = resp.stdout_bytes != 0 ? (uint8_t*)malloc(resp.stdout_bytes) : NULL;
                uint8_t* const eb = resp.stderr_bytes != 0 ? (uint8_t*)malloc(resp.stderr_bytes) : NULL;
                const bool ro = resp.stdout_bytes == 0 || (ob != NULL && wf_dm_read_all(fd, ob, resp.stdout_bytes));
                const bool re = ro && (resp.stderr_bytes == 0 || (eb != NULL && wf_dm_read_all(fd, eb, resp.stderr_bytes)));
                if (re)
                {
                    if (out_buf != NULL && out_cap > 1 && resp.stdout_bytes != 0)
                    {
                        const size_t n = resp.stdout_bytes < out_cap - 1 ? resp.stdout_bytes : out_cap - 1;
                        memcpy(out_buf, ob, n);
                        out_buf[n] = '\0';
                    }
                    if (err_buf != NULL && err_cap > 1 && resp.stderr_bytes != 0)
                    {
                        const size_t n = resp.stderr_bytes < err_cap - 1 ? resp.stderr_bytes : err_cap - 1;
                        memcpy(err_buf, eb, n);
                        err_buf[n] = '\0';
                    }
                    if (out_exit != NULL)
                    {
                        *out_exit = resp.exit_code;
                    }
                    ok = true;
                }
                free(ob);
                free(eb);
            }
            free(wire);
        }
    }
    return ok;
}

static bool wf_dm_parse_stat_field(const char* text, const char* key, uint64_t* out)
{
    const char* const p = strstr(text, key);
    bool ok = p != NULL;
    if (ok)
    {
        char* end = NULL;
        *out = strtoull(p + strlen(key), &end, 10);
        ok = end != NULL && end != p + strlen(key);
    }
    return ok;
}

static WfDmStats wf_dm_get_stats(int fd)
{
    WfDmStats s = { 0 };
    char buf[512];
    int rc = -1;
    if (wf_dm_rpc(fd, WF_DAEMON_REQ_STATS, false, "/", NULL, NULL, 0022, NULL, 0, &rc, buf, sizeof(buf), NULL, 0) && rc == 0)
    {
        s.valid = wf_dm_parse_stat_field(buf, "requests=", &s.requests) &&
                  wf_dm_parse_stat_field(buf, "hits=", &s.hits) &&
                  wf_dm_parse_stat_field(buf, "misses=", &s.misses) &&
                  wf_dm_parse_stat_field(buf, "watch_flushes=", &s.watch_flushes) &&
                  wf_dm_parse_stat_field(buf, "bloom_clears=", &s.bloom_clears) &&
                  wf_dm_parse_stat_field(buf, "rss_evictions=", &s.rss_evictions) &&
                  wf_dm_parse_stat_field(buf, "declined=", &s.declined) &&
                  wf_dm_parse_stat_field(buf, "active_slots=", &s.active_slots) &&
                  wf_dm_parse_stat_field(buf, "rss_bytes=", &s.rss_bytes);
    }
    return s;
}

static WfDmStats wf_dm_query_stats(const char* sock_path)
{
    WfDmStats s = { 0 };
    const int fd = wf_dm_connect(sock_path);
    if (fd >= 0)
    {
        s = wf_dm_get_stats(fd);
        close(fd);
    }
    return s;
}

static bool wf_dm_start(
    WfFx* fx, const WfDmBins* bins, WfDmProc* proc, const char* sock_path, const char* log_name,
    const char* const* extra_args, uint32_t extra_count)
{
    memset(proc, 0, sizeof(*proc));
    proc->pid = -1;
    snprintf(proc->sock, sizeof(proc->sock), "%s", sock_path);
    wf_fx_out(fx, proc->log, "%s", log_name);

    int ready_pipe[2] = { -1, -1 };
    bool ok = pipe(ready_pipe) == 0;
    if (ok)
    {
        const pid_t pid = wf_fork_worker();
        if (pid == 0)
        {
            (void)setpgid(0, 0);
            if (!wf_guard_enter())
            {
                _exit(126);
            }
            close(ready_pipe[0]);
            const int lfd = open(proc->log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (lfd >= 0)
            {
                dup2(lfd, STDOUT_FILENO);
                dup2(lfd, STDERR_FILENO);
                close(lfd);
            }
            char fd_str[32];
            snprintf(fd_str, sizeof(fd_str), "%d", ready_pipe[1]);
            char* argv[32];
            uint32_t k = 0;
            argv[k++] = (char*)bins->wfd;
            argv[k++] = "--socket";
            argv[k++] = proc->sock;
            argv[k++] = "--ready-fd";
            argv[k++] = fd_str;
            for (uint32_t i = 0; i < extra_count && k + 1 < 32; i += 1)
            {
                argv[k++] = (char*)(uintptr_t)extra_args[i];
            }
            argv[k] = NULL;
            execvp(argv[0], argv);
            _exit(127);
        }
        close(ready_pipe[1]);
        if (pid > 0)
        {
            (void)setpgid(pid, pid);
            proc->pid = pid;
            proc->running = true;
            char ready_buf[16] = { 0 };
            size_t got = 0;
            while (got < 6)
            {
                const ssize_t n = read(ready_pipe[0], ready_buf + got, sizeof(ready_buf) - 1 - got);
                if (n > 0)
                {
                    got += (size_t)n;
                }
                else if (n == 0 || errno != EINTR)
                {
                    break;
                }
            }
            ok = got >= 5 && memcmp(ready_buf, "ready", 5) == 0;
        }
        else
        {
            ok = false;
        }
        close(ready_pipe[0]);
    }
    if (!ok)
    {
        wf_fx_fail(fx, "daemon start failed on %s:", sock_path);
        wf_fx_print_file(proc->log);
        if (proc->running)
        {
            (void)kill(proc->pid, SIGKILL);
            (void)wf_wait_proc(proc->pid);
            proc->running = false;
        }
    }
    return ok;
}

static void wf_dm_stop(WfFx* fx, const WfDmBins* bins, WfDmProc* proc)
{
    if (proc->running)
    {
        char stop_log[BUSTER_WF_FX_PATH];
        wf_fx_out(fx, stop_log, "stop.log");
        const int crc = BUSTER_WF_FX_RUN(fx->out, stop_log, bins->wfc, "--socket", proc->sock, "--stop");
        const int drc = wf_wait_proc(proc->pid);
        proc->running = false;
        if (crc != 0 || drc != 0)
        {
            wf_fx_fail(fx, "daemon clean stop on %s failed (client=%d daemon=%d):", proc->sock, crc, drc);
            wf_fx_print_file(stop_log);
            wf_fx_print_file(proc->log);
        }
    }
}

static bool wf_dm_prepare_bins(WfFx* fx, WfDmBins* bins)
{
    memset(bins, 0, sizeof(*bins));
    bool ok = fx->extra[0] != '\0' && access(fx->extra, X_OK) == 0;
    if (ok)
    {
        snprintf(bins->wfd, sizeof(bins->wfd), "%s", fx->extra);
        const char* const slash = strrchr(fx->extra, '/');
        const char* const base = slash != NULL ? slash + 1 : fx->extra;
        const bool is_san = strstr(base, "-san") != NULL;
        char src_wfc[BUSTER_WF_FX_PATH];
        if (slash != NULL)
        {
            snprintf(src_wfc, sizeof(src_wfc), "%.*s/%s", (int)(slash - fx->extra), fx->extra, is_san ? "buster-wfc-san" : "buster-wfc");
        }
        else
        {
            snprintf(src_wfc, sizeof(src_wfc), "%s", is_san ? "buster-wfc-san" : "buster-wfc");
        }
        wf_fx_out(fx, bins->bin_dir, "bin");
        char dst_cc[BUSTER_WF_FX_PATH];
        snprintf(bins->wfc, sizeof(bins->wfc), "%s/buster-wfc", bins->bin_dir);
        snprintf(dst_cc, sizeof(dst_cc), "%s/buster-cc", bins->bin_dir);
        ok = access(src_wfc, X_OK) == 0 && wf_mkdir_p(bins->bin_dir) && wf_copy_file(src_wfc, bins->wfc) &&
             chmod(bins->wfc, 0755) == 0 && symlink(fx->cc, dst_cc) == 0;
    }
    if (!ok)
    {
        wf_fx_fail(fx, "daemon binaries not found (pass buster-wfd as EXTRA with sibling buster-wfc)");
    }
    return ok;
}

static bool wf_dm_compare_pair(
    WfFx* fx, int keep_fd, const char* cwd, const char* const* base_args, uint32_t base_argc,
    const char* cold_o, const char* warm_o, const char* what)
{
    const char* cold_av[BUSTER_WF_DM_MAX_ARGS];
    const char* warm_av[BUSTER_WF_DM_MAX_ARGS];
    uint32_t ck = 0;
    uint32_t wk = 0;
    cold_av[ck++] = fx->cc;
    for (uint32_t i = 0; i < base_argc; i += 1)
    {
        cold_av[ck++] = base_args[i];
        warm_av[wk++] = base_args[i];
    }
    cold_av[ck++] = "-o";
    cold_av[ck++] = cold_o;
    cold_av[ck] = NULL;
    warm_av[wk++] = "-o";
    warm_av[wk++] = warm_o;

    (void)unlink(cold_o);
    (void)unlink(warm_o);
    const int crc = wf_run_proc((char* const*)cold_av, cwd, NULL, fx->log, fx->log, NULL, 0, BUSTER_WF_FX_TIMEOUT);
    int wrc = -1;
    char werr[2048];
    const bool rpc_ok = wf_dm_rpc(keep_fd, WF_DAEMON_REQ_COMPILE, false, cwd, NULL, NULL, 0022, warm_av, wk, &wrc, NULL, 0, werr, sizeof(werr));
    bool ok = rpc_ok && crc == 0 && wrc == 0 && wf_files_equal(cold_o, warm_o);
    if (!ok)
    {
        wf_fx_fail(fx, "daemon mismatch on %s (cold=%d warm=%d rpc=%d):", what, crc, wrc, rpc_ok ? 1 : 0);
        wf_fx_print_file(fx->log);
        if (werr[0] != '\0')
        {
            printf("  wfd stderr: %s\n", werr);
        }
    }
    return ok;
}

// Test 1: --spin-us and unknown options are rejected.
static void wf_dm_test_cli_reject(WfFx* fx, const WfDmBins* bins)
{
    char log[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, log, "reject.log");
    char sock[96];
    snprintf(sock, sizeof(sock), "@buster-wfd-rej-%d", (int)getpid());
    const int rc1 = BUSTER_WF_FX_RUN(fx->out, log, bins->wfd, "--socket", sock, "--spin-us", "50");
    if (rc1 == 0 || !wf_file_has(log, "--spin-us"))
    {
        wf_fx_fail(fx, "--spin-us must be rejected (rc=%d)", rc1);
    }
    const int rc2 = BUSTER_WF_FX_RUN(fx->out, log, bins->wfd, "--socket", sock, "--spin-us=10");
    if (rc2 == 0 || !wf_file_has(log, "--spin-us"))
    {
        wf_fx_fail(fx, "--spin-us=10 must be rejected (rc=%d)", rc2);
    }
    const int rc3 = BUSTER_WF_FX_RUN(fx->out, log, bins->wfd, "--socket", sock, "--bogus-flag");
    if (rc3 == 0)
    {
        wf_fx_fail(fx, "unknown option must be rejected");
    }
}

// Test 2: Abstract and filesystem Unix sockets, keepalive, --ping/--stats/--stop, and non-invalidation on .o/.d writes.
static void wf_dm_test_sockets_and_keepalive(WfFx* fx, const WfDmBins* bins)
{
    char dir[BUSTER_WF_FX_PATH];
    char h_path[BUSTER_WF_FX_PATH];
    char a_c[BUSTER_WF_FX_PATH];
    char b_c[BUSTER_WF_FX_PATH];
    char cold_a[BUSTER_WF_FX_PATH];
    char warm_a[BUSTER_WF_FX_PATH];
    char cold_b[BUSTER_WF_FX_PATH];
    char warm_b[BUSTER_WF_FX_PATH];
    char cold_d[BUSTER_WF_FX_PATH];
    char warm_d[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, dir, "keepalive");
    snprintf(h_path, sizeof(h_path), "%s/common.h", dir);
    snprintf(a_c, sizeof(a_c), "%s/a.c", dir);
    snprintf(b_c, sizeof(b_c), "%s/b.c", dir);
    snprintf(cold_a, sizeof(cold_a), "%s/cold_a.o", dir);
    snprintf(warm_a, sizeof(warm_a), "%s/warm_a.o", dir);
    snprintf(cold_b, sizeof(cold_b), "%s/cold_b.o", dir);
    snprintf(warm_b, sizeof(warm_b), "%s/warm_b.o", dir);
    snprintf(cold_d, sizeof(cold_d), "%s/cold_a.d", dir);
    snprintf(warm_d, sizeof(warm_d), "%s/warm_a.d", dir);

    if (wf_mkdir_p(dir) &&
        wf_write_text(h_path, "#ifndef COMMON_H\n#define COMMON_H\nstatic inline int add1(int x) { return x + 1; }\n#endif\n") &&
        wf_write_text(a_c, "#include \"common.h\"\nint fa(int x) { return add1(x) + 2; }\n") &&
        wf_write_text(b_c, "#include \"common.h\"\nint fb(int x) { return add1(x) + 3; }\n"))
    {
        char abs_sock[96];
        snprintf(abs_sock, sizeof(abs_sock), "@buster-wfd-abs-%d", (int)getpid());
        WfDmProc proc;
        if (wf_dm_start(fx, bins, &proc, abs_sock, "wfd_abs.log", NULL, 0))
        {
            char ping_log[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, ping_log, "ping.log");
            if (BUSTER_WF_FX_RUN(dir, ping_log, bins->wfc, "--socket", abs_sock, "--ping") != 0)
            {
                wf_fx_fail(fx, "buster-wfc --ping failed on abstract socket");
            }
            if (BUSTER_WF_FX_RUN(dir, ping_log, bins->wfc, "--socket", abs_sock, "--stats") != 0 || !wf_file_has(ping_log, "requests=0"))
            {
                wf_fx_fail(fx, "buster-wfc --stats failed on abstract socket");
            }

            // Single-shot buster-wfc compile vs cold buster-cc.
            if (BUSTER_WF_FX_RUN(dir, fx->log, fx->cc, "-c", "-MD", "-MF", cold_d, "-MT", "unit.o", a_c, "-o", cold_a) != 0 ||
                BUSTER_WF_FX_RUN(dir, fx->log, bins->wfc, "--socket", abs_sock, "-c", "-MD", "-MF", warm_d, "-MT", "unit.o", a_c, "-o", warm_a) != 0 ||
                !wf_files_equal(cold_a, warm_a) || !wf_files_equal(cold_d, warm_d))
            {
                wf_fx_fail(fx, "single-shot buster-wfc .o/.d mismatch on abstract socket");
            }

            // Persistent keepalive connection sending 4 sequential requests on ONE socket.
            const int kfd = wf_dm_connect(abs_sock);
            if (kfd < 0)
            {
                wf_fx_fail(fx, "cannot open keepalive connection on %s", abs_sock);
            }
            else
            {
                const char* args_a[] = { "-c", "-MD", "-MF", warm_d, "-MT", "unit.o", a_c };
                const char* args_b[] = { "-c", b_c };
                (void)wf_dm_compare_pair(fx, kfd, dir, args_b, 2, cold_b, warm_b, "keepalive b.c");
                (void)wf_dm_compare_pair(fx, kfd, dir, args_b, 2, cold_b, warm_b, "keepalive b.c repeat");
                (void)wf_dm_compare_pair(fx, kfd, dir, args_a, 7, cold_a, warm_a, "keepalive a.c with -MD");
                if (!wf_files_equal(cold_d, warm_d))
                {
                    wf_fx_fail(fx, "keepalive depfile mismatch");
                }
                int prc = -1;
                if (!wf_dm_rpc(kfd, WF_DAEMON_REQ_PING, false, dir, NULL, NULL, 0022, NULL, 0, &prc, NULL, 0, NULL, 0) || prc != 0)
                {
                    wf_fx_fail(fx, "keepalive PING failed");
                }
                const WfDmStats st = wf_dm_get_stats(kfd);
                if (!st.valid || st.requests < 4 || st.hits < 2 || st.watch_flushes != 0)
                {
                    wf_fx_fail(fx, "keepalive stats unexpected (valid=%d req=%llu hits=%llu flushes=%llu)",
                               st.valid ? 1 : 0, (unsigned long long)st.requests, (unsigned long long)st.hits, (unsigned long long)st.watch_flushes);
                }
                close(kfd);
            }
            wf_dm_stop(fx, bins, &proc);
        }

        // Filesystem Unix socket check + cleanup on --stop.
        char fs_sock[108];
        snprintf(fs_sock, sizeof(fs_sock), "%s/wfd.sock", dir);
        if (strlen(fs_sock) < sizeof(fs_sock) - 1 && wf_dm_start(fx, bins, &proc, fs_sock, "wfd_fs.log", NULL, 0))
        {
            if (BUSTER_WF_FX_RUN(dir, fx->log, bins->wfc, "--socket", fs_sock, "-c", b_c, "-o", warm_b) != 0 ||
                !wf_files_equal(cold_b, warm_b))
            {
                wf_fx_fail(fx, "filesystem socket compile mismatch");
            }
            wf_dm_stop(fx, bins, &proc);
            struct stat sst;
            if (lstat(fs_sock, &sst) == 0)
            {
                wf_fx_fail(fx, "filesystem socket %s was not unlinked on clean stop", fs_sock);
            }
        }
    }
}

// Test 3: Byte-identical .o and .d across all wf_fx_batches in given, reverse, and shuffled orders + @manifest.
static void wf_dm_test_batch_orders(WfFx* fx, const WfDmBins* bins)
{
    char sock[96];
    snprintf(sock, sizeof(sock), "@buster-wfd-ord-%d", (int)getpid());
    WfDmProc proc;
    if (wf_dm_start(fx, bins, &proc, sock, "wfd_orders.log", NULL, 0))
    {
        const int kfd = wf_dm_connect(sock);
        if (kfd < 0)
        {
            wf_fx_fail(fx, "cannot connect for batch order test");
        }
        else
        {
            static char src[BUSTER_WF_FX_BATCH_MAX][BUSTER_WF_FX_PATH];
            uint32_t checked_units = 0;
            for (uint32_t gi = 0; gi < BUSTER_WF_FX_COUNT(wf_fx_batches); gi += 1)
            {
                const WfFxBatch* const group = &wf_fx_batches[gi];
                if (group->written)
                {
                    continue;
                }
                char dir[BUSTER_WF_FX_PATH];
                char include[BUSTER_WF_FX_PATH + 8];
                char alone_dir[BUSTER_WF_FX_PATH];
                snprintf(dir, sizeof(dir), "%s/src/samples/compiler/batch%s%s", fx->repo, group->root ? "" : "/", group->root ? "" : group->name);
                snprintf(include, sizeof(include), "-I%s%s", dir, group->root ? "/inc" : "");
                wf_fx_out(fx, alone_dir, "dm_ord_%s/alone", group->name);
                if (!wf_mkdir_p(alone_dir))
                {
                    wf_fx_fail(fx, "mkdir %s failed", alone_dir);
                    continue;
                }
                const char* base_args[16];
                uint32_t base_k = 0;
                base_args[base_k++] = "-c";
                base_args[base_k++] = "-w";
                base_args[base_k++] = include;
                for (uint32_t f = 0; f < 4 && group->flags[f] != NULL; f += 1)
                {
                    base_args[base_k++] = group->flags[f];
                }
                if (group->depfiles)
                {
                    base_args[base_k++] = "-MD";
                }

                // Compile cold oracle objects once per unit.
                bool cold_ok = true;
                for (uint32_t u = 0; u < group->unit_count && cold_ok; u += 1)
                {
                    snprintf(src[u], sizeof(src[u]), "%s/%s", dir, group->units[u]);
                    const char* av[24];
                    uint32_t ak = 0;
                    av[ak++] = fx->cc;
                    for (uint32_t b = 0; b < base_k; b += 1)
                    {
                        av[ak++] = base_args[b];
                    }
                    av[ak++] = src[u];
                    av[ak] = NULL;
                    cold_ok = wf_run_proc((char* const*)av, alone_dir, NULL, fx->log, fx->log, NULL, 0, BUSTER_WF_FX_TIMEOUT) == 0;
                }
                if (!cold_ok)
                {
                    wf_fx_fail(fx, "cold oracle failed for batch group %s", group->name);
                    continue;
                }

                // Compile via warm daemon in given (0), reverse (1), and shuffled (2) orders.
                static const char* const order_names[3] = { "given", "reverse", "shuffled" };
                for (uint32_t ord = 0; ord < 3; ord += 1)
                {
                    uint32_t perm[BUSTER_WF_FX_BATCH_MAX];
                    for (uint32_t u = 0; u < group->unit_count; u += 1)
                    {
                        perm[u] = ord == 1 ? (group->unit_count - 1 - u) : u;
                    }
                    if (ord == 2 && group->unit_count > 1)
                    {
                        uint64_t rng = UINT64_C(0x9e3779b97f4a7c15) ^ ((uint64_t)gi * UINT64_C(0xbf58476d1ce4e5b9));
                        for (uint32_t u = group->unit_count - 1; u > 0; u -= 1)
                        {
                            rng ^= rng >> 12;
                            rng ^= rng << 25;
                            rng ^= rng >> 27;
                            const uint32_t j = (uint32_t)((rng * UINT64_C(2685821657736338717)) % (u + 1));
                            const uint32_t tmp = perm[u];
                            perm[u] = perm[j];
                            perm[j] = tmp;
                        }
                    }
                    char ord_dir[BUSTER_WF_FX_PATH];
                    wf_fx_out(fx, ord_dir, "dm_ord_%s/%s", group->name, order_names[ord]);
                    if (!wf_mkdir_p(ord_dir))
                    {
                        wf_fx_fail(fx, "mkdir %s failed", ord_dir);
                        continue;
                    }
                    for (uint32_t step = 0; step < group->unit_count; step += 1)
                    {
                        const uint32_t u = perm[step];
                        const char* av[24];
                        uint32_t ak = 0;
                        for (uint32_t b = 0; b < base_k; b += 1)
                        {
                            av[ak++] = base_args[b];
                        }
                        av[ak++] = src[u];
                        int wrc = -1;
                        char werr[1024];
                        if (!wf_dm_rpc(kfd, WF_DAEMON_REQ_COMPILE, false, ord_dir, NULL, NULL, 0022, av, ak, &wrc, NULL, 0, werr, sizeof(werr)) ||
                            wrc != 0)
                        {
                            wf_fx_fail(fx, "daemon order %s group %s unit %s failed (rc=%d): %s", order_names[ord], group->name, group->units[u], wrc, werr);
                        }
                        else
                        {
                            const char* const slash = strrchr(group->units[u], '/');
                            const char* const base = slash != NULL ? slash + 1 : group->units[u];
                            const int stem = (int)strlen(base) - 2;
                            char cold_o[BUSTER_WF_FX_PATH];
                            char warm_o[BUSTER_WF_FX_PATH];
                            snprintf(cold_o, sizeof(cold_o), "%s/%.*s.o", alone_dir, stem, base);
                            snprintf(warm_o, sizeof(warm_o), "%s/%.*s.o", ord_dir, stem, base);
                            if (!wf_files_equal(cold_o, warm_o))
                            {
                                wf_fx_fail(fx, "daemon .o mismatch: group %s order %s unit %s", group->name, order_names[ord], group->units[u]);
                            }
                            if (group->depfiles)
                            {
                                char cold_d[BUSTER_WF_FX_PATH];
                                char warm_d[BUSTER_WF_FX_PATH];
                                snprintf(cold_d, sizeof(cold_d), "%s/%.*s.d", alone_dir, stem, base);
                                snprintf(warm_d, sizeof(warm_d), "%s/%.*s.d", ord_dir, stem, base);
                                if (!wf_files_equal(cold_d, warm_d))
                                {
                                    wf_fx_fail(fx, "daemon .d mismatch: group %s order %s unit %s", group->name, order_names[ord], group->units[u]);
                                }
                            }
                            checked_units += 1;
                        }
                    }
                }
            }

            // Also verify @manifest compilation through buster-wfc against cold buster-cc.
            char man_dir[BUSTER_WF_FX_PATH];
            char man_file[BUSTER_WF_FX_PATH];
            char man_cold[BUSTER_WF_FX_PATH];
            char man_warm[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, man_dir, "dm_manifest");
            snprintf(man_cold, sizeof(man_cold), "%s/cold", man_dir);
            snprintf(man_warm, sizeof(man_warm), "%s/warm", man_dir);
            snprintf(man_file, sizeof(man_file), "%s/units.txt", man_dir);
            if (wf_mkdir_p(man_cold) && wf_mkdir_p(man_warm))
            {
                char sdir[BUSTER_WF_FX_PATH];
                char inc[BUSTER_WF_FX_PATH + 8];
                snprintf(sdir, sizeof(sdir), "%s/src/samples/compiler/batch", fx->repo);
                snprintf(inc, sizeof(inc), "-I%s/inc", sdir);
                char mtext[4096];
                snprintf(mtext, sizeof(mtext),
                         "#buster-wf-manifest-v1\n"
                         "job 1\nsrc %s/a_1.c\nobj %s/a_1.o\ndep %s/a_1.d\ntarget a_1.o\n\n"
                         "job 2\nsrc %s/a_2.c\nobj %s/a_2.o\ndep %s/a_2.d\ntarget a_2.o\n\n"
                         "job 3\nsrc %s/b_1.c\nobj %s/b_1.o\ndep %s/b_1.d\ntarget b_1.o\n",
                         sdir, man_cold, man_cold, sdir, man_cold, man_cold, sdir, man_cold, man_cold);
                char mtext_warm[4096];
                snprintf(mtext_warm, sizeof(mtext_warm),
                         "#buster-wf-manifest-v1\n"
                         "job 1\nsrc %s/a_1.c\nobj %s/a_1.o\ndep %s/a_1.d\ntarget a_1.o\n\n"
                         "job 2\nsrc %s/a_2.c\nobj %s/a_2.o\ndep %s/a_2.d\ntarget a_2.o\n\n"
                         "job 3\nsrc %s/b_1.c\nobj %s/b_1.o\ndep %s/b_1.d\ntarget b_1.o\n",
                         sdir, man_warm, man_warm, sdir, man_warm, man_warm, sdir, man_warm, man_warm);
                char man_file_w[BUSTER_WF_FX_PATH];
                char at_c[BUSTER_WF_FX_PATH + 2];
                char at_w[BUSTER_WF_FX_PATH + 2];
                snprintf(man_file_w, sizeof(man_file_w), "%s/units_w.txt", man_dir);
                snprintf(at_c, sizeof(at_c), "@%s", man_file);
                snprintf(at_w, sizeof(at_w), "@%s", man_file_w);
                if (wf_write_text(man_file, mtext) && wf_write_text(man_file_w, mtext_warm))
                {
                    if (BUSTER_WF_FX_RUN(man_dir, fx->log, fx->cc, "-c", "-w", "-MD", inc, at_c) != 0 ||
                        BUSTER_WF_FX_RUN(man_dir, fx->log, bins->wfc, "--socket", sock, "-c", "-w", "-MD", inc, at_w) != 0)
                    {
                        wf_fx_fail(fx, "daemon @manifest compile failed");
                    }
                    else
                    {
                        static const char* const objs[6] = { "a_1.o", "a_2.o", "b_1.o", "a_1.d", "a_2.d", "b_1.d" };
                        for (uint32_t i = 0; i < 6; i += 1)
                        {
                            char co[BUSTER_WF_FX_PATH];
                            char wo[BUSTER_WF_FX_PATH];
                            snprintf(co, sizeof(co), "%s/%s", man_cold, objs[i]);
                            snprintf(wo, sizeof(wo), "%s/%s", man_warm, objs[i]);
                            if (!wf_files_equal(co, wo))
                            {
                                wf_fx_fail(fx, "daemon @manifest output mismatch on %s", objs[i]);
                            }
                        }
                    }
                }
            }
            if (checked_units == 0)
            {
                wf_fx_fail(fx, "no batch order units were checked");
            }
            close(kfd);
        }
        wf_dm_stop(fx, bins, &proc);
    }
}

// Test 4: Complete H12 invalidation matrix (run twice: default inotify and --statx-verify).
static void wf_dm_test_h12_matrix(WfFx* fx, const WfDmBins* bins, bool statx_verify)
{
    const char* const mode = statx_verify ? "statx" : "inotify";
    char root[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, root, "h12_%s", mode);
    if (!wf_mkdir_p(root))
    {
        wf_fx_fail(fx, "mkdir %s failed", root);
    }
    else
    {
        char sock[96];
        snprintf(sock, sizeof(sock), "@buster-wfd-h12-%s-%d", mode, (int)getpid());
        const char* extra[] = { "--statx-verify" };
        WfDmProc proc;
        if (wf_dm_start(fx, bins, &proc, sock, statx_verify ? "wfd_h12_statx.log" : "wfd_h12.log", extra, statx_verify ? 1 : 0))
        {
            const int kfd = wf_dm_connect(sock);
            if (kfd < 0)
            {
                wf_fx_fail(fx, "cannot connect for H12 (%s)", mode);
            }
            else
            {
                char cold_o[BUSTER_WF_FX_PATH];
                char warm_o[BUSTER_WF_FX_PATH];
                snprintf(cold_o, sizeof(cold_o), "%s/cold.o", root);
                snprintf(warm_o, sizeof(warm_o), "%s/warm.o", root);

                // 4a + 4b: In-place edit (same-size and different-size) + atomic tmp+rename.
                {
                    char d[BUSTER_WF_FX_PATH];
                    char h[BUSTER_WF_FX_PATH];
                    char tmp[BUSTER_WF_FX_PATH];
                    char u[BUSTER_WF_FX_PATH];
                    snprintf(d, sizeof(d), "%s/edit", root);
                    snprintf(h, sizeof(h), "%s/val.h", d);
                    snprintf(tmp, sizeof(tmp), "%s/val.h.tmp", d);
                    snprintf(u, sizeof(u), "%s/u.c", d);
                    if (wf_mkdir_p(d) &&
                        wf_write_text(h, "int get_v(void) { return 11; }\n") &&
                        wf_write_text(u, "#include \"val.h\"\nint main_v(void) { return get_v(); }\n"))
                    {
                        const char* av[] = { "-c", u };
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 2, cold_o, warm_o, "h12 edit initial");
                        const uint64_t f0 = wf_dm_get_stats(kfd).watch_flushes;

                        // Same-length in-place overwrite.
                        (void)wf_write_text(h, "int get_v(void) { return 22; }\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 2, cold_o, warm_o, "h12 edit in-place same-len");
                        const uint64_t f1 = wf_dm_get_stats(kfd).watch_flushes;
                        if (f1 <= f0)
                        {
                            wf_fx_fail(fx, "h12 (%s) in-place edit did not flush watch cache", mode);
                        }

                        // Atomic tmp + rename.
                        (void)wf_write_text(tmp, "int get_v(void) { return 3333; }\n");
                        (void)rename(tmp, h);
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 2, cold_o, warm_o, "h12 atomic rename");
                        const uint64_t f2 = wf_dm_get_stats(kfd).watch_flushes;
                        if (f2 <= f1)
                        {
                            wf_fx_fail(fx, "h12 (%s) atomic rename did not flush watch cache", mode);
                        }
                    }
                }

                // 4c + 4d + 4e + 4f: Symlink target edit, symlink retarget, dir-symlink retarget, dangling symlink resolved.
                {
                    char d[BUSTER_WF_FX_PATH];
                    char tgt[BUSTER_WF_FX_PATH];
                    char a[BUSTER_WF_FX_PATH];
                    char b[BUSTER_WF_FX_PATH];
                    char v1[BUSTER_WF_FX_PATH];
                    char v2[BUSTER_WF_FX_PATH];
                    char t1[BUSTER_WF_FX_PATH];
                    char t2[BUSTER_WF_FX_PATH];
                    char miss[BUSTER_WF_FX_PATH];
                    char link_h[BUSTER_WF_FX_PATH];
                    char dang_h[BUSTER_WF_FX_PATH];
                    char b_dang[BUSTER_WF_FX_PATH];
                    char v1_s[BUSTER_WF_FX_PATH];
                    char v2_s[BUSTER_WF_FX_PATH];
                    char dir_lnk[BUSTER_WF_FX_PATH];
                    char u[BUSTER_WF_FX_PATH];
                    char ia[BUSTER_WF_FX_PATH + 4];
                    char ib[BUSTER_WF_FX_PATH + 4];
                    char il[BUSTER_WF_FX_PATH + 4];
                    snprintf(d, sizeof(d), "%s/sym", root);
                    snprintf(tgt, sizeof(tgt), "%s/targets", d);
                    snprintf(a, sizeof(a), "%s/a", d);
                    snprintf(b, sizeof(b), "%s/b", d);
                    snprintf(v1, sizeof(v1), "%s/v1/sub", d);
                    snprintf(v2, sizeof(v2), "%s/v2/sub", d);
                    snprintf(t1, sizeof(t1), "%s/t1.h", tgt);
                    snprintf(t2, sizeof(t2), "%s/t2.h", tgt);
                    snprintf(miss, sizeof(miss), "%s/late_target.h", tgt);
                    snprintf(link_h, sizeof(link_h), "%s/link.h", a);
                    snprintf(dang_h, sizeof(dang_h), "%s/dang.h", a);
                    snprintf(b_dang, sizeof(b_dang), "%s/dang.h", b);
                    snprintf(v1_s, sizeof(v1_s), "%s/x.h", v1);
                    snprintf(v2_s, sizeof(v2_s), "%s/x.h", v2);
                    snprintf(dir_lnk, sizeof(dir_lnk), "%s/inc_link", d);
                    snprintf(u, sizeof(u), "%s/u.c", d);
                    snprintf(ia, sizeof(ia), "-I%s", a);
                    snprintf(ib, sizeof(ib), "-I%s", b);
                    snprintf(il, sizeof(il), "-I%s", dir_lnk);
                    char v1_root[BUSTER_WF_FX_PATH];
                    char v2_root[BUSTER_WF_FX_PATH];
                    snprintf(v1_root, sizeof(v1_root), "%s/v1", d);
                    snprintf(v2_root, sizeof(v2_root), "%s/v2", d);

                    if (wf_mkdir_p(tgt) && wf_mkdir_p(a) && wf_mkdir_p(b) && wf_mkdir_p(v1) && wf_mkdir_p(v2) &&
                        wf_write_text(t1, "#define LVAL 100\n") &&
                        wf_write_text(t2, "#define LVAL 200\n") &&
                        wf_write_text(b_dang, "#define DVAL 1\n") &&
                        wf_write_text(v1_s, "#define XVAL 10\n") &&
                        wf_write_text(v2_s, "#define XVAL 20\n") &&
                        symlink(t1, link_h) == 0 &&
                        symlink(miss, dang_h) == 0 &&
                        symlink(v1_root, dir_lnk) == 0 &&
                        wf_write_text(u, "#include <link.h>\n#include <dang.h>\n#include <sub/x.h>\nint f(void) { return LVAL + DVAL + XVAL; }\n"))
                    {
                        const char* av[] = { "-c", ia, ib, il, u };
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 5, cold_o, warm_o, "h12 symlinks initial");

                        // 4c: Edit symlink target in-place.
                        (void)wf_write_text(t1, "#define LVAL 101\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 5, cold_o, warm_o, "h12 symlink target edited");

                        // 4d: Retarget header symlink.
                        (void)unlink(link_h);
                        (void)symlink(t2, link_h);
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 5, cold_o, warm_o, "h12 header symlink retargeted");

                        // 4e: Retarget intermediate directory symlink.
                        (void)unlink(dir_lnk);
                        (void)symlink(v2_root, dir_lnk);
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 5, cold_o, warm_o, "h12 dir symlink retargeted");

                        // 4f: Create target of previously dangling symlink in earlier -I dir.
                        (void)wf_write_text(miss, "#define DVAL 999\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 5, cold_o, warm_o, "h12 dangling symlink created");
                    }
                }

                // 4g + 4h + 4i + 4j: Flat -I shadowing, nested -I shadowing (#5249), missing intermediate dir, missing -I dir.
                {
                    char d[BUSTER_WF_FX_PATH];
                    char late_i[BUSTER_WF_FX_PATH];
                    char a[BUSTER_WF_FX_PATH];
                    char a_sub[BUSTER_WF_FX_PATH];
                    char a_deep[BUSTER_WF_FX_PATH];
                    char b[BUSTER_WF_FX_PATH];
                    char b_sub[BUSTER_WF_FX_PATH];
                    char b_deep[BUSTER_WF_FX_PATH];
                    char p[BUSTER_WF_FX_PATH];
                    char u[BUSTER_WF_FX_PATH];
                    char ilate[BUSTER_WF_FX_PATH + 4];
                    char ia[BUSTER_WF_FX_PATH + 4];
                    char ib[BUSTER_WF_FX_PATH + 4];
                    snprintf(d, sizeof(d), "%s/shadow", root);
                    snprintf(late_i, sizeof(late_i), "%s/late_inc", d);
                    snprintf(a, sizeof(a), "%s/a", d);
                    snprintf(a_sub, sizeof(a_sub), "%s/sub", a);
                    snprintf(a_deep, sizeof(a_deep), "%s/deep", a);
                    snprintf(b, sizeof(b), "%s/b", d);
                    snprintf(b_sub, sizeof(b_sub), "%s/sub", b);
                    snprintf(b_deep, sizeof(b_deep), "%s/deep", b);
                    snprintf(u, sizeof(u), "%s/u.c", d);
                    snprintf(ilate, sizeof(ilate), "-I%s", late_i);
                    snprintf(ia, sizeof(ia), "-I%s", a);
                    snprintf(ib, sizeof(ib), "-I%s", b);

                    if (wf_mkdir_p(a_sub) && wf_mkdir_p(b_sub) && wf_mkdir_p(b_deep))
                    {
                        snprintf(p, sizeof(p), "%s/flat.h", b);
                        (void)wf_write_text(p, "#define V_FLAT 1\n");
                        snprintf(p, sizeof(p), "%s/nest.h", b_sub);
                        (void)wf_write_text(p, "#define V_NEST 10\n");
                        snprintf(p, sizeof(p), "%s/mid.h", b_deep);
                        (void)wf_write_text(p, "#define V_MID 100\n");
                        snprintf(p, sizeof(p), "%s/late.h", b);
                        (void)wf_write_text(p, "#define V_LATE 1000\n");
                        (void)wf_write_text(
                            u,
                            "#include <flat.h>\n#include <sub/nest.h>\n#include <deep/mid.h>\n#include <late.h>\n"
                            "int f(void) { return V_FLAT + V_NEST + V_MID + V_LATE; }\n");

                        const char* av[] = { "-c", ilate, ia, ib, u };
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 5, cold_o, warm_o, "h12 shadow initial");

                        // 4g: Flat -I shadowing.
                        snprintf(p, sizeof(p), "%s/flat.h", a);
                        (void)wf_write_text(p, "#define V_FLAT 2\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 5, cold_o, warm_o, "h12 flat -I shadow");

                        // 4h: Nested -I shadowing (#5249: a/sub already existed; creating a/sub/nest.h does NOT touch a/'s mtime!).
                        snprintf(p, sizeof(p), "%s/nest.h", a_sub);
                        (void)wf_write_text(p, "#define V_NEST 20\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 5, cold_o, warm_o, "h12 nested -I shadow (#5249)");

                        // 4i: Missing intermediate dir a/deep created + populated.
                        (void)wf_mkdir_p(a_deep);
                        snprintf(p, sizeof(p), "%s/mid.h", a_deep);
                        (void)wf_write_text(p, "#define V_MID 200\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 5, cold_o, warm_o, "h12 missing intermediate dir shadow");

                        // 4j: Previously nonexistent -I dir late_inc created + populated.
                        (void)wf_mkdir_p(late_i);
                        snprintf(p, sizeof(p), "%s/late.h", late_i);
                        (void)wf_write_text(p, "#define V_LATE 2000\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av, 5, cold_o, warm_o, "h12 missing -I dir created");
                    }
                }

                // 4k + 4l + 4m + 4n: cur_dir_blooms shadowing, __has_include 0->1, inc_dir_bloom rewind, -include edit.
                {
                    char d[BUSTER_WF_FX_PATH];
                    char srcd[BUSTER_WF_FX_PATH];
                    char inc[BUSTER_WF_FX_PATH];
                    char inc2[BUSTER_WF_FX_PATH];
                    char optd[BUSTER_WF_FX_PATH];
                    char p[BUSTER_WF_FX_PATH];
                    char u1[BUSTER_WF_FX_PATH];
                    char u2[BUSTER_WF_FX_PATH];
                    char force_h[BUSTER_WF_FX_PATH];
                    char i1[BUSTER_WF_FX_PATH + 4];
                    char i2[BUSTER_WF_FX_PATH + 4];
                    snprintf(d, sizeof(d), "%s/bloom", root);
                    snprintf(srcd, sizeof(srcd), "%s/src", d);
                    snprintf(inc, sizeof(inc), "%s/inc1", d);
                    snprintf(inc2, sizeof(inc2), "%s/inc2", d);
                    snprintf(optd, sizeof(optd), "%s/opt", inc);
                    snprintf(u1, sizeof(u1), "%s/u1.c", srcd);
                    snprintf(u2, sizeof(u2), "%s/u2.c", srcd);
                    snprintf(force_h, sizeof(force_h), "%s/forced.h", d);
                    snprintf(i1, sizeof(i1), "-I%s", inc);
                    snprintf(i2, sizeof(i2), "-I%s", inc2);

                    if (wf_mkdir_p(srcd) && wf_mkdir_p(optd) && wf_mkdir_p(inc2))
                    {
                        snprintf(p, sizeof(p), "%s/m1.h", inc2);
                        (void)wf_write_text(p, "#define M1 1\n");
                        snprintf(p, sizeof(p), "%s/m2.h", inc2);
                        (void)wf_write_text(p, "#define M2 2\n");
                        snprintf(p, sizeof(p), "%s/m3.h", inc2);
                        (void)wf_write_text(p, "#define M3 3\n");
                        snprintf(p, sizeof(p), "%s/m4.h", inc2);
                        (void)wf_write_text(p, "#define M4 4\n");
                        snprintf(p, sizeof(p), "%s/local_sh.h", inc2);
                        (void)wf_write_text(p, "#define LSH 10\n");
                        (void)wf_write_text(force_h, "#define FVAL 7\n");
                        (void)wf_write_text(
                            u1,
                            "#include \"m1.h\"\n#include \"m2.h\"\n#include \"m3.h\"\n#include \"m4.h\"\n"
                            "#include \"local_sh.h\"\n"
                            "#if __has_include(<opt/feat.h>)\n#define FEAT 1\n#else\n#define FEAT 0\n#endif\n"
                            "int f1(void) { return M1 + M2 + M3 + M4 + LSH + FEAT + FVAL; }\n");
                        (void)wf_write_text(u2, "#include <brand_new.h>\nint f2(void) { return BN + FVAL; }\n");

                        const char* av1[] = { "-c", i1, i2, "-include", force_h, u1 };
                        const char* av2[] = { "-c", i1, i2, "-include", force_h, u2 };

                        // Warm u1 twice so both cur_dir_blooms(srcd) and inc_dir_bloom(inc1) are built!
                        (void)wf_dm_compare_pair(fx, kfd, d, av1, 6, cold_o, warm_o, "h12 bloom warm 1");
                        (void)wf_dm_compare_pair(fx, kfd, d, av1, 6, cold_o, warm_o, "h12 bloom warm 2");

                        // 4m: Create an UNTRACKED brand_new.h in inc1 (inotify triggers dir_bloom_dirty + lseek rewind without full flush;
                        // --statx-verify conservatively detects inc1 mtime change and flushes).
                        const WfDmStats sb0 = wf_dm_get_stats(kfd);
                        snprintf(p, sizeof(p), "%s/brand_new.h", inc);
                        (void)wf_write_text(p, "#define BN 42\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av2, 6, cold_o, warm_o, "h12 untracked header bloom rewind");
                        const WfDmStats sb1 = wf_dm_get_stats(kfd);
                        if (!statx_verify && (sb1.bloom_clears <= sb0.bloom_clears || sb1.watch_flushes != sb0.watch_flushes))
                        {
                            wf_fx_fail(fx, "h12 (inotify) untracked header expected bloom_clears without watch_flushes (bc=%llu->%llu wf=%llu->%llu)",
                                       (unsigned long long)sb0.bloom_clears, (unsigned long long)sb1.bloom_clears,
                                       (unsigned long long)sb0.watch_flushes, (unsigned long long)sb1.watch_flushes);
                        }
                        if (statx_verify && sb1.bloom_clears <= sb0.bloom_clears && sb1.watch_flushes <= sb0.watch_flushes)
                        {
                            wf_fx_fail(fx, "h12 (statx) untracked header triggered neither bloom_clears nor watch_flushes");
                        }

                        // 4k: Shadow #include "local_sh.h" inside srcd after cur_dir_blooms built.
                        snprintf(p, sizeof(p), "%s/local_sh.h", srcd);
                        (void)wf_write_text(p, "#define LSH 99\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av1, 6, cold_o, warm_o, "h12 cur_dir_blooms shadow");

                        // 4l: __has_include(<opt/feat.h>) flips from 0 to 1.
                        snprintf(p, sizeof(p), "%s/feat.h", optd);
                        (void)wf_write_text(p, "#define FEAT_HDR 1\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av1, 6, cold_o, warm_o, "h12 __has_include 0->1");

                        // 4n: -include forced.h edited.
                        (void)wf_write_text(force_h, "#define FVAL 77\n");
                        (void)wf_dm_compare_pair(fx, kfd, d, av1, 6, cold_o, warm_o, "h12 -include header edit");
                    }
                }
                close(kfd);
            }
            wf_dm_stop(fx, bins, &proc);
        }
    }
}

// Test 5: Exact H15 request keying and client environment isolation.
static void wf_dm_test_h15_isolation(WfFx* fx, const WfDmBins* bins)
{
    char root[BUSTER_WF_FX_PATH];
    char d1[BUSTER_WF_FX_PATH];
    char d2[BUSTER_WF_FX_PATH];
    char d1_inc[BUSTER_WF_FX_PATH];
    char d2_inc[BUSTER_WF_FX_PATH];
    char u[BUSTER_WF_FX_PATH];
    char bad_u[BUSTER_WF_FX_PATH];
    char p[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, root, "h15");
    snprintf(d1, sizeof(d1), "%s/dir1", root);
    snprintf(d2, sizeof(d2), "%s/dir2", root);
    snprintf(d1_inc, sizeof(d1_inc), "%s/inc", d1);
    snprintf(d2_inc, sizeof(d2_inc), "%s/inc", d2);
    snprintf(u, sizeof(u), "%s/u.c", root);
    snprintf(bad_u, sizeof(bad_u), "%s/bad.c", root);

    if (wf_mkdir_p(d1_inc) && wf_mkdir_p(d2_inc))
    {
        snprintf(p, sizeof(p), "%s/cfg.h", d1_inc);
        (void)wf_write_text(p, "#define CFG_VAL 101\n");
        snprintf(p, sizeof(p), "%s/cfg.h", d2_inc);
        (void)wf_write_text(p, "#define CFG_VAL 202\n");
        (void)wf_write_text(
            u,
            "#include <cfg.h>\n"
            "#ifndef FOO\n#define FOO 0\n#endif\n"
            "const char* d_str = __DATE__;\n"
            "const char* t_str = __TIME__;\n"
            "int val(void) { return CFG_VAL + FOO; }\n");
        (void)wf_write_text(bad_u, "int broken(void) { return 1 + ; }\n");

        char sock[96];
        snprintf(sock, sizeof(sock), "@buster-wfd-h15-%d", (int)getpid());
        WfDmProc proc;
        if (wf_dm_start(fx, bins, &proc, sock, "wfd_h15.log", NULL, 0))
        {
            const int kfd = wf_dm_connect(sock);
            if (kfd < 0)
            {
                wf_fx_fail(fx, "cannot connect for H15 test");
            }
            else
            {
                char cold_o[BUSTER_WF_FX_PATH];
                char warm_o[BUSTER_WF_FX_PATH];
                snprintf(cold_o, sizeof(cold_o), "%s/cold.o", root);
                snprintf(warm_o, sizeof(warm_o), "%s/warm.o", root);

                // Differing cwd with identical relative -I inc, differing SOURCE_DATE_EPOCH and TZ, differing -D/-U.
                static const struct
                {
                    const char* label;
                    bool use_d2;
                    const char* sde;
                    const char* tz;
                    const char* extra_flag;
                    const char* extra_flag2;
                    uint32_t mask;
                } cases[] = {
                    { "d1 UTC SDE1 FOO=1", false, "1700000000", "UTC0", "-DFOO=1", NULL, 0022 },
                    { "d2 UTC SDE1 FOO=1", true, "1700000000", "UTC0", "-DFOO=1", NULL, 0022 },
                    { "d1 EST SDE1 FOO=1", false, "1700000000", "EST5", "-DFOO=1", NULL, 0022 },
                    { "d1 UTC SDE2 FOO=1", false, "1700086400", "UTC0", "-DFOO=1", NULL, 0022 },
                    { "d1 UTC SDE1 FOO=2", false, "1700000000", "UTC0", "-DFOO=2", NULL, 0022 },
                    { "d1 UTC SDE1 FOO undef", false, "1700000000", "UTC0", "-DFOO=2", "-UFOO", 0022 },
                    { "d1 UTC SDE1 c99", false, "1700000000", "UTC0", "-std=c99", "-DFOO=3", 0022 },
                    { "d1 UTC SDE1 umask 0077", false, "1700000000", "UTC0", "-DFOO=1", NULL, 0077 },
                };
                for (uint32_t i = 0; i < BUSTER_WF_FX_COUNT(cases); i += 1)
                {
                    const char* const cwd = cases[i].use_d2 ? d2 : d1;
                    char env_sde[64];
                    char env_tz[64];
                    const char* env[2];
                    uint32_t env_n = 0;
                    if (cases[i].sde != NULL)
                    {
                        snprintf(env_sde, sizeof(env_sde), "SOURCE_DATE_EPOCH=%s", cases[i].sde);
                        env[env_n++] = env_sde;
                    }
                    if (cases[i].tz != NULL)
                    {
                        snprintf(env_tz, sizeof(env_tz), "TZ=%s", cases[i].tz);
                        env[env_n++] = env_tz;
                    }
                    const char* cold_av[12];
                    const char* warm_av[12];
                    uint32_t ck = 0;
                    uint32_t wk = 0;
                    cold_av[ck++] = fx->cc;
                    cold_av[ck++] = "-c";
                    warm_av[wk++] = "-c";
                    cold_av[ck++] = "-I";
                    cold_av[ck++] = "inc";
                    warm_av[wk++] = "-I";
                    warm_av[wk++] = "inc";
                    if (cases[i].extra_flag != NULL)
                    {
                        cold_av[ck++] = cases[i].extra_flag;
                        warm_av[wk++] = cases[i].extra_flag;
                    }
                    if (cases[i].extra_flag2 != NULL)
                    {
                        cold_av[ck++] = cases[i].extra_flag2;
                        warm_av[wk++] = cases[i].extra_flag2;
                    }
                    cold_av[ck++] = u;
                    cold_av[ck++] = "-o";
                    cold_av[ck++] = cold_o;
                    cold_av[ck] = NULL;
                    warm_av[wk++] = u;
                    warm_av[wk++] = "-o";
                    warm_av[wk++] = warm_o;

                    (void)unlink(cold_o);
                    (void)unlink(warm_o);
                    const mode_t prev_mask = umask((mode_t)cases[i].mask);
                    const int crc = wf_run_proc((char* const*)cold_av, cwd, NULL, fx->log, fx->log, env, env_n, BUSTER_WF_FX_TIMEOUT);
                    (void)umask(prev_mask);
                    int wrc = -1;
                    const bool ok = wf_dm_rpc(kfd, WF_DAEMON_REQ_COMPILE, false, cwd, cases[i].sde, cases[i].tz, cases[i].mask, warm_av, wk, &wrc, NULL, 0, NULL, 0);
                    struct stat cst = { 0 };
                    struct stat wst = { 0 };
                    const bool mode_ok = stat(cold_o, &cst) == 0 && stat(warm_o, &wst) == 0 && (cst.st_mode & 0777) == (wst.st_mode & 0777);
                    if (!ok || crc != 0 || wrc != 0 || !wf_files_equal(cold_o, warm_o) || !mode_ok)
                    {
                        wf_fx_fail(fx, "h15 case '%s' failed (crc=%d wrc=%d eq=%d mode=%o/%o)",
                                   cases[i].label, crc, wrc, wf_files_equal(cold_o, warm_o) ? 1 : 0,
                                   (unsigned)(cst.st_mode & 0777), (unsigned)(wst.st_mode & 0777));
                    }
                }

                // Error path: invalid C unit fails identically, removes stale .o, and leaves daemon healthy.
                (void)wf_write_text(warm_o, "stale");
                const char* bad_av[] = { "-c", bad_u, "-o", warm_o };
                int brc = 0;
                char berr[1024];
                if (!wf_dm_rpc(kfd, WF_DAEMON_REQ_COMPILE, false, d1, "1700000000", "UTC0", 0022, bad_av, 4, &brc, NULL, 0, berr, sizeof(berr)) ||
                    brc == 0 || berr[0] == '\0' || wf_path_exists(warm_o))
                {
                    wf_fx_fail(fx, "h15 invalid unit handling failed (rc=%d err_len=%zu stale=%d)",
                               brc, strlen(berr), wf_path_exists(warm_o) ? 1 : 0);
                }

                // Verify dep_track keying: warm without -MD, then compile with -MD and match cold .d byte-for-byte.
                char cold_d[BUSTER_WF_FX_PATH];
                char warm_d[BUSTER_WF_FX_PATH];
                snprintf(cold_d, sizeof(cold_d), "%s/cold.d", root);
                snprintf(warm_d, sizeof(warm_d), "%s/warm.d", root);
                const char* d_av[] = { "-c", "-I", "inc", "-MD", "-MF", warm_d, "-MT", "u.o", u };
                if (BUSTER_WF_FX_RUN(d1, fx->log, fx->cc, "-c", "-I", "inc", "-MD", "-MF", cold_d, "-MT", "u.o", u, "-o", cold_o) != 0)
                {
                    wf_fx_fail(fx, "h15 cold -MD failed");
                }
                else
                {
                    (void)wf_dm_compare_pair(fx, kfd, d1, d_av, 9, cold_o, warm_o, "h15 dep_track key");
                    if (!wf_files_equal(cold_d, warm_d))
                    {
                        wf_fx_fail(fx, "h15 dep_track .d mismatch after non-MD warm request");
                    }
                }
                close(kfd);
            }
            wf_dm_stop(fx, bins, &proc);
        }
    }
}

// Test 6: LRU slot cap (--slots 2) and RSS cap eviction (--rss-cap-mb 16).
static void wf_dm_test_lru_and_rss(WfFx* fx, const WfDmBins* bins)
{
    char d[BUSTER_WF_FX_PATH];
    char u[BUSTER_WF_FX_PATH];
    char cold_o[BUSTER_WF_FX_PATH];
    char warm_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, d, "lru");
    snprintf(u, sizeof(u), "%s/u.c", d);
    snprintf(cold_o, sizeof(cold_o), "%s/cold.o", d);
    snprintf(warm_o, sizeof(warm_o), "%s/warm.o", d);

    if (wf_mkdir_p(d) && wf_write_text(u, "int k(void) { return KVAL; }\n"))
    {
        char sock[96];
        snprintf(sock, sizeof(sock), "@buster-wfd-lru-%d", (int)getpid());
        const char* extra[] = { "--slots", "2", "--rss-cap-mb", "16" };
        WfDmProc proc;
        if (wf_dm_start(fx, bins, &proc, sock, "wfd_lru.log", extra, 4))
        {
            const int kfd = wf_dm_connect(sock);
            if (kfd < 0)
            {
                wf_fx_fail(fx, "cannot connect for LRU/RSS test");
            }
            else
            {
                static const char* const defs[6] = { "-DKVAL=1", "-DKVAL=2", "-DKVAL=3", "-DKVAL=4", "-DKVAL=4", "-DKVAL=1" };
                for (uint32_t i = 0; i < 6; i += 1)
                {
                    const char* av[] = { "-c", defs[i], u };
                    (void)wf_dm_compare_pair(fx, kfd, d, av, 3, cold_o, warm_o, defs[i]);
                }
                const WfDmStats st = wf_dm_get_stats(kfd);
                if (!st.valid || st.active_slots > 2 || st.rss_evictions == 0)
                {
                    wf_fx_fail(fx, "LRU/RSS stats unexpected (valid=%d active=%llu rss_evictions=%llu)",
                               st.valid ? 1 : 0, (unsigned long long)st.active_slots, (unsigned long long)st.rss_evictions);
                }
                close(kfd);
            }
            wf_dm_stop(fx, bins, &proc);
        }
    }
}

// Test 7: buster-wfc fallback to sibling buster-cc and >4 KiB wire payload.
static void wf_dm_test_client_fallback_and_large_wire(WfFx* fx, const WfDmBins* bins)
{
    char d[BUSTER_WF_FX_PATH];
    char u[BUSTER_WF_FX_PATH];
    char cold_o[BUSTER_WF_FX_PATH];
    char warm_o[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, d, "fallback");
    snprintf(u, sizeof(u), "%s/u.c", d);
    snprintf(cold_o, sizeof(cold_o), "%s/cold.o", d);
    snprintf(warm_o, sizeof(warm_o), "%s/warm.o", d);

    if (wf_mkdir_p(d) && wf_write_text(u, "int fb(void) { return 55; }\n"))
    {
        // 7a: Unreachable socket falls back transparently to sibling buster-cc (stripping --socket).
        char dead_sock[96];
        snprintf(dead_sock, sizeof(dead_sock), "@buster-wfd-dead-%d", (int)getpid());
        if (BUSTER_WF_FX_RUN(d, fx->log, fx->cc, "-c", u, "-o", cold_o) != 0 ||
            BUSTER_WF_FX_RUN(d, fx->log, bins->wfc, "--socket", dead_sock, "-c", u, "-o", warm_o) != 0 ||
            !wf_files_equal(cold_o, warm_o))
        {
            wf_fx_fail(fx, "buster-wfc fallback on dead socket failed");
        }

        // 7b: Running daemon declines -o -, client falls back to sibling buster-cc; >4 KiB payload goes through daemon.
        char sock[96];
        snprintf(sock, sizeof(sock), "@buster-wfd-fb-%d", (int)getpid());
        WfDmProc proc;
        if (wf_dm_start(fx, bins, &proc, sock, "wfd_fb.log", NULL, 0))
        {
            char stdout_cold[BUSTER_WF_FX_PATH];
            char stdout_warm[BUSTER_WF_FX_PATH];
            snprintf(stdout_cold, sizeof(stdout_cold), "%s/stdout_cold.o", d);
            snprintf(stdout_warm, sizeof(stdout_warm), "%s/stdout_warm.o", d);
            char* av_c[] = { (char*)fx->cc, "-c", u, "-o", "-", NULL };
            char* av_w[] = { (char*)bins->wfc, "--socket", sock, "-c", u, "-o", "-", NULL };
            if (wf_run_proc(av_c, d, NULL, stdout_cold, fx->log, NULL, 0, BUSTER_WF_FX_TIMEOUT) != 0 ||
                wf_run_proc(av_w, d, NULL, stdout_warm, fx->log, NULL, 0, BUSTER_WF_FX_TIMEOUT) != 0 ||
                !wf_files_equal(stdout_cold, stdout_warm))
            {
                wf_fx_fail(fx, "buster-wfc fallback on declined '-o -' failed");
            }
            const WfDmStats st0 = wf_dm_query_stats(sock);
            if (!st0.valid || st0.declined == 0)
            {
                wf_fx_fail(fx, "daemon did not record declined '-o -' request");
            }

            // >4 KiB wire buffer (>120 defines of ~45 bytes each = >5.4 KiB payload).
            char defs[128][64];
            char* av_big_c[140];
            char* av_big_w[142];
            uint32_t ck = 0;
            uint32_t wk = 0;
            av_big_c[ck++] = (char*)fx->cc;
            av_big_w[wk++] = (char*)bins->wfc;
            av_big_w[wk++] = "--socket";
            av_big_w[wk++] = sock;
            for (uint32_t i = 0; i < 120; i += 1)
            {
                snprintf(defs[i], sizeof(defs[i]), "-DBUSTER_WFD_LONG_WIRE_MACRO_PAD_%03u=%u", i, i);
                av_big_c[ck++] = defs[i];
                av_big_w[wk++] = defs[i];
            }
            av_big_c[ck++] = "-c";
            av_big_c[ck++] = u;
            av_big_c[ck++] = "-o";
            av_big_c[ck++] = cold_o;
            av_big_c[ck] = NULL;
            av_big_w[wk++] = "-c";
            av_big_w[wk++] = u;
            av_big_w[wk++] = "-o";
            av_big_w[wk++] = warm_o;
            av_big_w[wk] = NULL;
            (void)unlink(cold_o);
            (void)unlink(warm_o);
            if (wf_run_proc(av_big_c, d, NULL, fx->log, fx->log, NULL, 0, BUSTER_WF_FX_TIMEOUT) != 0 ||
                wf_run_proc(av_big_w, d, NULL, fx->log, fx->log, NULL, 0, BUSTER_WF_FX_TIMEOUT) != 0 ||
                !wf_files_equal(cold_o, warm_o))
            {
                wf_fx_fail(fx, "buster-wfc >4 KiB wire payload compile failed");
            }
            const WfDmStats st1 = wf_dm_query_stats(sock);
            if (!st1.valid || st1.requests <= st0.requests)
            {
                wf_fx_fail(fx, "daemon did not handle >4 KiB wire payload request");
            }
            wf_dm_stop(fx, bins, &proc);
        }
    }
}

static void wf_fx_daemon(WfFx* fx)
{
    const uint32_t before = fx->bad;
    WfDmBins bins;
    if (wf_dm_prepare_bins(fx, &bins))
    {
        wf_dm_test_cli_reject(fx, &bins);
        wf_dm_test_sockets_and_keepalive(fx, &bins);
        wf_dm_test_batch_orders(fx, &bins);
        wf_dm_test_h12_matrix(fx, &bins, false);
        wf_dm_test_h12_matrix(fx, &bins, true);
        wf_dm_test_h15_isolation(fx, &bins);
        wf_dm_test_lru_and_rss(fx, &bins);
        wf_dm_test_client_fallback_and_large_wire(fx, &bins);
    }
    printf("daemon fixtures: %u failures (blocking epoll/accept4, abstract+fs sockets, keepalive, batch given/reverse/shuffled, H12 inotify+statx-verify, H15 isolation, LRU+RSS cap, fallback)\n", fx->bad - before);
}
