// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Byte-for-byte equivalence check between the Zen 5 and v3 (AVX2+AES-NI) versions of
// buster-cc, buster-opt, and buster-cxx running on the same CPU (#6270, #5672).
// Compares:
//   - -O0 objects (buster-cc) across opt/exec, SQLite, Lua, and c-testsuite
//   - -O2 objects (buster-opt) across explicit -march=x86-64, x86-64-v3, x86-64-v4, and -march=native
//   - Diagnostics (exit status, stdout, stderr) on invalid C units from both C drivers
//   - buster-cxx --tokens and --declarations outputs across src/samples/compiler/cxx/
//   - --host-tier=v3 parity and --host-tier=zen5 refusal on v3-only drivers
//
// Fails closed if any required corpus input or fixture group is missing, empty, or short of
// its expected selected-case count; fixture-only comparison requires explicit --fixtures-only.
//
// Usage:
//   wf_host_diff --zen5-dir DIR --v3-dir DIR (--inputs DIR | --fixtures-only) [--repo DIR] [--tmp DIR] [--keep-tmp] [--quiet]
//   wf_host_diff --self-test [--tmp DIR]

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_HD_MAX_FILES 512u
#define BUSTER_HD_MAX_ARGS 48u
#define BUSTER_HD_CTEST_TARGET 40u
#define BUSTER_HD_OPT_EXEC_COUNT 7u
#define BUSTER_HD_OPT_EXEC_O2_UNITS 5u
#define BUSTER_HD_MARCH_COUNT 4u
#define BUSTER_HD_LUA_COUNT 6u
#define BUSTER_HD_LUA_O2_UNITS 3u
#define BUSTER_HD_DIAG_CASES 8u
#define BUSTER_HD_TIER_DRIVERS 3u

static const char* const wf_hd_opt_exec_units[BUSTER_HD_OPT_EXEC_COUNT] = {
    "verified.c",
    "vectors.c",
    "inline_blocks.c",
    "struct_copies.c",
    "abi.c",
    "inline_small.c",
    "wide_local.c",
};

static const char* const wf_hd_lua_units[BUSTER_HD_LUA_COUNT] = {
    "lapi.c",
    "lcode.c",
    "lgc.c",
    "lparser.c",
    "ltable.c",
    "lvm.c",
};

typedef struct WfHdCfg WfHdCfg;
struct WfHdCfg
{
    const char* zen5_arg;
    const char* v3_arg;
    const char* inputs_arg;
    const char* repo_arg;
    char zen5_dir[PATH_MAX];
    char v3_dir[PATH_MAX];
    char inputs_dir[PATH_MAX];
    char repo_dir[PATH_MAX];
    char tmp_dir[PATH_MAX];
    bool has_inputs;
    bool fixtures_only;
    bool own_tmp;
    bool keep_tmp;
    bool quiet;
    bool self_test;
    char zen5_cc[PATH_MAX];
    char zen5_opt[PATH_MAX];
    char zen5_cxx[PATH_MAX];
    char v3_cc[PATH_MAX];
    char v3_opt[PATH_MAX];
    char v3_cxx[PATH_MAX];
    uint32_t opt_exec_o0;
    uint32_t opt_exec_o2;
    uint32_t sqlite_o0;
    uint32_t sqlite_o2;
    uint32_t lua_o0;
    uint32_t lua_o2;
    uint32_t ct_o0;
    uint32_t o0_objs;
    uint32_t o2_objs;
    uint32_t diags;
    uint32_t cxx_found;
    uint32_t cxx_decls_found;
    uint32_t cxx_toks;
    uint32_t cxx_decls;
    uint32_t tier_checks;
};

static bool wf_hd_cpu_has_zen5(void)
{
    return __builtin_cpu_supports("x86-64-v4") != 0 && __builtin_cpu_supports("aes") != 0 &&
           __builtin_cpu_supports("gfni") != 0 && __builtin_cpu_supports("vaes") != 0 &&
           __builtin_cpu_supports("avx512vbmi") != 0 && __builtin_cpu_supports("avx512vbmi2") != 0 &&
           __builtin_cpu_supports("avx512vpopcntdq") != 0 && __builtin_cpu_supports("avx512bitalg") != 0 &&
           __builtin_cpu_supports("avx512vnni") != 0;
}

static bool wf_hd_file_exists(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool wf_hd_dir_exists(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool wf_hd_resolve_dir(const char* flag, const char* path, char out[PATH_MAX], bool quiet)
{
    bool ok = path != NULL && realpath(path, out) != NULL && wf_hd_dir_exists(out);
    if (!ok && !quiet)
    {
        fprintf(stderr, "wf_host_diff: FAIL cannot resolve %s directory '%s': %s\n",
                flag, path != NULL ? path : "(null)", strerror(errno));
    }
    return ok;
}

static bool wf_hd_validate_mode(bool has_inputs, bool fixtures_only, bool quiet)
{
    bool ok = has_inputs != fixtures_only;
    if (!ok && !quiet)
    {
        if (!has_inputs && !fixtures_only)
        {
            fprintf(stderr, "wf_host_diff: FAIL --inputs DIR is required (or pass explicit --fixtures-only)\n");
        }
        else
        {
            fprintf(stderr, "wf_host_diff: FAIL --inputs and --fixtures-only are mutually exclusive\n");
        }
    }
    return ok;
}

static uint8_t* wf_hd_read_file(const char* path, size_t* out_len)
{
    FILE* const fp = fopen(path, "rb");
    uint8_t* buf = NULL;
    *out_len = 0u;
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long sz = ftell(fp);
            if (sz >= 0 && fseek(fp, 0, SEEK_SET) == 0)
            {
                buf = (uint8_t*)malloc((size_t)sz + 1u);
                if (buf != NULL)
                {
                    const size_t got = sz > 0 ? fread(buf, 1u, (size_t)sz, fp) : 0u;
                    buf[got] = 0u;
                    *out_len = got;
                }
            }
        }
        (void)fclose(fp);
    }
    return buf;
}

static bool wf_hd_write_file(const char* path, const void* data, size_t len)
{
    FILE* const fp = fopen(path, "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        ok = (len == 0u || fwrite(data, 1u, len, fp) == len) && fclose(fp) == 0;
    }
    return ok;
}

static bool wf_hd_mkdir_p(const char* path)
{
    char buf[PATH_MAX];
    snprintf(buf, sizeof(buf), "%s", path);
    bool ok = true;
    for (size_t i = 1u; ok && buf[i] != '\0'; i += 1u)
    {
        if (buf[i] == '/')
        {
            buf[i] = '\0';
            ok = mkdir(buf, 0755) == 0 || errno == EEXIST;
            buf[i] = '/';
        }
    }
    ok = ok && (mkdir(buf, 0755) == 0 || errno == EEXIST);
    return ok;
}

static int wf_hd_run(char* const argv[], const char* cwd, const char* out_path, const char* err_path)
{
    int exit_code = -1;
    const pid_t pid = fork();
    if (pid == 0)
    {
        if (cwd != NULL && chdir(cwd) != 0)
        {
            _exit(126);
        }
        const int fd_out = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        const int fd_err = open(err_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd_out < 0 || fd_err < 0 || dup2(fd_out, STDOUT_FILENO) < 0 || dup2(fd_err, STDERR_FILENO) < 0)
        {
            _exit(126);
        }
        (void)close(fd_out);
        (void)close(fd_err);
        execv(argv[0], argv);
        _exit(127);
    }
    else if (pid > 0)
    {
        int status = 0;
        pid_t w = waitpid(pid, &status, 0);
        while (w < 0 && errno == EINTR)
        {
            w = waitpid(pid, &status, 0);
        }
        if (w == pid)
        {
            if (WIFEXITED(status))
            {
                exit_code = WEXITSTATUS(status);
            }
            else if (WIFSIGNALED(status))
            {
                exit_code = 128 + WTERMSIG(status);
            }
        }
    }
    return exit_code;
}

static bool wf_hd_same_file(const char* label, const char* what, const char* path_a, const char* path_b, bool quiet)
{
    size_t len_a = 0u;
    size_t len_b = 0u;
    uint8_t* const a = wf_hd_read_file(path_a, &len_a);
    uint8_t* const b = wf_hd_read_file(path_b, &len_b);
    bool ok = a != NULL && b != NULL;
    if (!ok)
    {
        if (!quiet)
        {
            fprintf(stderr, "wf_host_diff: FAIL %s (%s): missing output (%s=%s, %s=%s)\n",
                    label, what, path_a, a != NULL ? "ok" : "missing", path_b, b != NULL ? "ok" : "missing");
        }
    }
    else if (len_a != len_b || (len_a > 0u && memcmp(a, b, len_a) != 0))
    {
        size_t first = 0u;
        const size_t min_len = len_a < len_b ? len_a : len_b;
        while (first < min_len && a[first] == b[first])
        {
            first += 1u;
        }
        if (!quiet)
        {
            fprintf(stderr, "wf_host_diff: FAIL %s (%s): byte mismatch (zen5=%zu B, v3=%zu B, first diff at %zu",
                    label, what, len_a, len_b, first);
            if (first < min_len)
            {
                fprintf(stderr, ": 0x%02x vs 0x%02x", a[first], b[first]);
            }
            fprintf(stderr, ")\n");
        }
        ok = false;
    }
    free(a);
    free(b);
    return ok;
}

static bool wf_hd_compare_pair(const WfHdCfg* cfg, const char* label,
                               char* const argv_a[], char* const argv_b[],
                               const char* cwd, const char* obj_a, const char* obj_b,
                               int expect_exit, bool check_quiet)
{
    char out_a[PATH_MAX];
    char err_a[PATH_MAX];
    char out_b[PATH_MAX];
    char err_b[PATH_MAX];
    snprintf(out_a, sizeof(out_a), "%s/zen5.out", cfg->tmp_dir);
    snprintf(err_a, sizeof(err_a), "%s/zen5.err", cfg->tmp_dir);
    snprintf(out_b, sizeof(out_b), "%s/v3.out", cfg->tmp_dir);
    snprintf(err_b, sizeof(err_b), "%s/v3.err", cfg->tmp_dir);
    if (obj_a != NULL)
    {
        (void)unlink(obj_a);
    }
    if (obj_b != NULL)
    {
        (void)unlink(obj_b);
    }
    const int rc_a = wf_hd_run(argv_a, cwd, out_a, err_a);
    const int rc_b = wf_hd_run(argv_b, cwd, out_b, err_b);
    bool ok = true;
    if (rc_a != rc_b)
    {
        if (!check_quiet)
        {
            fprintf(stderr, "wf_host_diff: FAIL %s: exit status mismatch zen5=%d v3=%d\n", label, rc_a, rc_b);
        }
        ok = false;
    }
    else if (expect_exit == 0 && rc_a != 0)
    {
        if (!check_quiet)
        {
            size_t elen = 0u;
            uint8_t* const err = wf_hd_read_file(err_a, &elen);
            fprintf(stderr, "wf_host_diff: FAIL %s: expected exit 0, got %d\n%s\n", label, rc_a, err != NULL ? (const char*)err : "");
            free(err);
        }
        ok = false;
    }
    else if (expect_exit > 0 && rc_a == 0)
    {
        if (!check_quiet)
        {
            fprintf(stderr, "wf_host_diff: FAIL %s: expected non-zero diagnostic exit, got 0\n", label);
        }
        ok = false;
    }
    if (ok)
    {
        ok = wf_hd_same_file(label, "stdout", out_a, out_b, check_quiet) &&
             wf_hd_same_file(label, "stderr", err_a, err_b, check_quiet);
    }
    if (ok && obj_a != NULL && obj_b != NULL)
    {
        if (rc_a == 0)
        {
            size_t oa = 0u;
            uint8_t* const buf = wf_hd_read_file(obj_a, &oa);
            free(buf);
            if (oa == 0u)
            {
                if (!check_quiet)
                {
                    fprintf(stderr, "wf_host_diff: FAIL %s: empty or missing object %s\n", label, obj_a);
                }
                ok = false;
            }
            else
            {
                ok = wf_hd_same_file(label, "object", obj_a, obj_b, check_quiet);
            }
        }
        else if (wf_hd_file_exists(obj_a) || wf_hd_file_exists(obj_b))
        {
            if (!check_quiet)
            {
                fprintf(stderr, "wf_host_diff: FAIL %s: failed compile left an object behind\n", label);
            }
            ok = false;
        }
    }
    return ok;
}

static bool wf_hd_compare_cc_unit(WfHdCfg* cfg, const char* label, const char* src_path,
                                  const char* const extra[], uint32_t extra_count, bool with_v3_flag)
{
    char obj_a[PATH_MAX];
    char obj_b[PATH_MAX];
    snprintf(obj_a, sizeof(obj_a), "%s/zen5.o", cfg->tmp_dir);
    snprintf(obj_b, sizeof(obj_b), "%s/v3.o", cfg->tmp_dir);
    char* av_a[BUSTER_HD_MAX_ARGS];
    char* av_b[BUSTER_HD_MAX_ARGS];
    uint32_t na = 0u;
    uint32_t nb = 0u;
    av_a[na++] = cfg->zen5_cc;
    av_b[nb++] = cfg->v3_cc;
    if (with_v3_flag)
    {
        av_b[nb++] = "--host-tier=v3";
    }
    for (uint32_t i = 0u; i < extra_count; i += 1u)
    {
        av_a[na++] = (char*)extra[i];
        av_b[nb++] = (char*)extra[i];
    }
    av_a[na++] = "-c";
    av_a[na++] = (char*)src_path;
    av_a[na++] = "-o";
    av_a[na++] = obj_a;
    av_a[na] = NULL;
    av_b[nb++] = "-c";
    av_b[nb++] = (char*)src_path;
    av_b[nb++] = "-o";
    av_b[nb++] = obj_b;
    av_b[nb] = NULL;
    const bool ok = wf_hd_compare_pair(cfg, label, av_a, av_b, cfg->tmp_dir, obj_a, obj_b, 0, false);
    if (ok)
    {
        cfg->o0_objs += 1u;
    }
    return ok;
}

static bool wf_hd_compare_opt_unit(WfHdCfg* cfg, const char* label, const char* src_path,
                                   const char* march_flag, const char* const extra[], uint32_t extra_count,
                                   bool with_v3_flag)
{
    char obj_a[PATH_MAX];
    char obj_b[PATH_MAX];
    snprintf(obj_a, sizeof(obj_a), "%s/zen5_opt.o", cfg->tmp_dir);
    snprintf(obj_b, sizeof(obj_b), "%s/v3_opt.o", cfg->tmp_dir);
    char* av_a[BUSTER_HD_MAX_ARGS];
    char* av_b[BUSTER_HD_MAX_ARGS];
    uint32_t na = 0u;
    uint32_t nb = 0u;
    av_a[na++] = cfg->zen5_opt;
    av_b[nb++] = cfg->v3_opt;
    if (with_v3_flag)
    {
        av_b[nb++] = "--host-tier=v3";
    }
    av_a[na++] = "-O2";
    av_b[nb++] = "-O2";
    if (march_flag != NULL)
    {
        av_a[na++] = (char*)march_flag;
        av_b[nb++] = (char*)march_flag;
    }
    for (uint32_t i = 0u; i < extra_count; i += 1u)
    {
        av_a[na++] = (char*)extra[i];
        av_b[nb++] = (char*)extra[i];
    }
    av_a[na++] = "-c";
    av_a[na++] = (char*)src_path;
    av_a[na++] = "-o";
    av_a[na++] = obj_a;
    av_a[na] = NULL;
    av_b[nb++] = "-c";
    av_b[nb++] = (char*)src_path;
    av_b[nb++] = "-o";
    av_b[nb++] = obj_b;
    av_b[nb] = NULL;
    const bool ok = wf_hd_compare_pair(cfg, label, av_a, av_b, cfg->tmp_dir, obj_a, obj_b, 0, false);
    if (ok)
    {
        cfg->o2_objs += 1u;
    }
    return ok;
}

static int wf_hd_cmp_str(const void* a, const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

static void wf_hd_free_names(char* names[], uint32_t count)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        free(names[i]);
        names[i] = NULL;
    }
}

static bool wf_hd_check_opt_exec_units(const char* repo_dir, bool quiet)
{
    bool ok = true;
    for (uint32_t i = 0u; ok && i < BUSTER_HD_OPT_EXEC_COUNT; i += 1u)
    {
        char src[PATH_MAX];
        snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/%s", repo_dir, wf_hd_opt_exec_units[i]);
        if (!wf_hd_file_exists(src))
        {
            if (!quiet)
            {
                fprintf(stderr, "wf_host_diff: FAIL missing required opt/exec fixture %s\n", src);
            }
            ok = false;
        }
    }
    return ok;
}

static bool wf_hd_collect_ctest(const char* inputs_dir, char* names[BUSTER_HD_MAX_FILES], uint32_t* out_count, bool quiet)
{
    char ct_dir[PATH_MAX];
    snprintf(ct_dir, sizeof(ct_dir), "%s/c-testsuite/tests/single-exec", inputs_dir);
    *out_count = 0u;
    DIR* const dir = opendir(ct_dir);
    bool ok = dir != NULL;
    if (!ok)
    {
        if (!quiet)
        {
            fprintf(stderr, "wf_host_diff: FAIL cannot open required c-testsuite directory %s: %s\n", ct_dir, strerror(errno));
        }
    }
    else
    {
        uint32_t n = 0u;
        for (const struct dirent* de = readdir(dir); de != NULL && n < BUSTER_HD_MAX_FILES; de = readdir(dir))
        {
            const size_t fl = strlen(de->d_name);
            if (fl > 2u && strcmp(de->d_name + fl - 2u, ".c") == 0)
            {
                names[n++] = strdup(de->d_name);
            }
        }
        (void)closedir(dir);
        if (n < BUSTER_HD_CTEST_TARGET)
        {
            if (!quiet)
            {
                fprintf(stderr, "wf_host_diff: FAIL c-testsuite has %u .c units in %s (expected at least %u)\n",
                        n, ct_dir, BUSTER_HD_CTEST_TARGET);
            }
            wf_hd_free_names(names, n);
            ok = false;
        }
        else
        {
            qsort(names, n, sizeof(names[0]), wf_hd_cmp_str);
            *out_count = n;
        }
    }
    return ok;
}

static bool wf_hd_check_inputs_tree(const char* inputs_dir, char* ct_names[BUSTER_HD_MAX_FILES], uint32_t* out_ct_count, bool quiet)
{
    char sqlite_src[PATH_MAX];
    snprintf(sqlite_src, sizeof(sqlite_src), "%s/corpus/sqlite/sqlite3.c", inputs_dir);
    *out_ct_count = 0u;
    bool ok = wf_hd_file_exists(sqlite_src);
    if (!ok && !quiet)
    {
        fprintf(stderr, "wf_host_diff: FAIL missing required SQLite corpus input %s\n", sqlite_src);
    }
    for (uint32_t i = 0u; ok && i < BUSTER_HD_LUA_COUNT; i += 1u)
    {
        char lua_src[PATH_MAX];
        snprintf(lua_src, sizeof(lua_src), "%s/lua/src/%s", inputs_dir, wf_hd_lua_units[i]);
        if (!wf_hd_file_exists(lua_src))
        {
            if (!quiet)
            {
                fprintf(stderr, "wf_host_diff: FAIL missing required Lua corpus input %s\n", lua_src);
            }
            ok = false;
        }
    }
    if (ok)
    {
        ok = wf_hd_collect_ctest(inputs_dir, ct_names, out_ct_count, quiet);
    }
    return ok;
}

static bool wf_hd_collect_cxx(const char* repo_dir, char* names[BUSTER_HD_MAX_FILES], uint32_t* out_count, uint32_t* out_decls, bool quiet)
{
    char cxx_dir[PATH_MAX];
    snprintf(cxx_dir, sizeof(cxx_dir), "%s/src/samples/compiler/cxx", repo_dir);
    *out_count = 0u;
    *out_decls = 0u;
    DIR* const dir = opendir(cxx_dir);
    bool ok = dir != NULL;
    if (!ok)
    {
        if (!quiet)
        {
            fprintf(stderr, "wf_host_diff: FAIL cannot open required C++ fixture directory %s: %s\n", cxx_dir, strerror(errno));
        }
    }
    else
    {
        uint32_t n = 0u;
        uint32_t decls = 0u;
        for (const struct dirent* de = readdir(dir); de != NULL && n < BUSTER_HD_MAX_FILES; de = readdir(dir))
        {
            const size_t fl = strlen(de->d_name);
            if (fl > 4u && strcmp(de->d_name + fl - 4u, ".cpp") == 0)
            {
                names[n++] = strdup(de->d_name);
                if (strncmp(de->d_name, "decls-", 6u) == 0)
                {
                    decls += 1u;
                }
            }
        }
        (void)closedir(dir);
        if (n == 0u || decls == 0u)
        {
            if (!quiet)
            {
                fprintf(stderr, "wf_host_diff: FAIL %s has %u .cpp fixtures and %u decls-*.cpp fixtures (both must be non-zero)\n",
                        cxx_dir, n, decls);
            }
            wf_hd_free_names(names, n);
            ok = false;
        }
        else
        {
            qsort(names, n, sizeof(names[0]), wf_hd_cmp_str);
            *out_count = n;
            *out_decls = decls;
        }
    }
    return ok;
}

static bool wf_hd_run_o0_and_o2(WfHdCfg* cfg)
{
    static const char* const marches[BUSTER_HD_MARCH_COUNT] = {
        "-march=x86-64",
        "-march=x86-64-v3",
        "-march=x86-64-v4",
        "-march=native",
    };
    bool ok = wf_hd_check_opt_exec_units(cfg->repo_dir, false);
    for (uint32_t i = 0u; ok && i < BUSTER_HD_OPT_EXEC_COUNT; i += 1u)
    {
        char src[PATH_MAX];
        char label[256];
        snprintf(src, sizeof(src), "%s/src/samples/compiler/opt/exec/%s", cfg->repo_dir, wf_hd_opt_exec_units[i]);
        snprintf(label, sizeof(label), "-O0 opt/exec/%s", wf_hd_opt_exec_units[i]);
        // Its main calls AVX intrinsics, which clang and gcc refuse without AVX, too (#6252).
        static const char* const avx[1] = { "-march=x86-64-v3" };
        ok = wf_hd_compare_cc_unit(cfg, label, src, avx, strcmp(wf_hd_opt_exec_units[i], "wide_local.c") == 0 ? 1u : 0u, false);
        cfg->opt_exec_o0 += ok ? 1u : 0u;
        if (ok && i == 0u)
        {
            snprintf(label, sizeof(label), "-O0 opt/exec/%s (--host-tier=v3)", wf_hd_opt_exec_units[i]);
            ok = wf_hd_compare_cc_unit(cfg, label, src, NULL, 0u, true);
            cfg->opt_exec_o0 += ok ? 1u : 0u;
        }
        if (ok && i < BUSTER_HD_OPT_EXEC_O2_UNITS)
        {
            for (uint32_t m = 0u; ok && m < BUSTER_HD_MARCH_COUNT; m += 1u)
            {
                snprintf(label, sizeof(label), "-O2 %s opt/exec/%s", marches[m], wf_hd_opt_exec_units[i]);
                ok = wf_hd_compare_opt_unit(cfg, label, src, marches[m], NULL, 0u, false);
                cfg->opt_exec_o2 += ok ? 1u : 0u;
                if (ok && i == 0u && m == 1u)
                {
                    snprintf(label, sizeof(label), "-O2 %s opt/exec/%s (--host-tier=v3)", marches[m], wf_hd_opt_exec_units[i]);
                    ok = wf_hd_compare_opt_unit(cfg, label, src, marches[m], NULL, 0u, true);
                    cfg->opt_exec_o2 += ok ? 1u : 0u;
                }
            }
        }
    }

    if (ok && cfg->has_inputs)
    {
        char* ct_names[BUSTER_HD_MAX_FILES];
        uint32_t ct_found = 0u;
        ok = wf_hd_check_inputs_tree(cfg->inputs_dir, ct_names, &ct_found, false);
        if (ok)
        {
            // SQLite amalgamation (required)
            char sqlite_src[PATH_MAX];
            snprintf(sqlite_src, sizeof(sqlite_src), "%s/corpus/sqlite/sqlite3.c", cfg->inputs_dir);
            static const char* const sq_flags[] = { "-DSQLITE_THREADSAFE=0", "-DSQLITE_OMIT_LOAD_EXTENSION" };
            ok = wf_hd_compare_cc_unit(cfg, "-O0 sqlite3.c", sqlite_src, sq_flags, 2u, false);
            cfg->sqlite_o0 += ok ? 1u : 0u;
            ok = ok && wf_hd_compare_cc_unit(cfg, "-O0 sqlite3.c (--host-tier=v3)", sqlite_src, sq_flags, 2u, true);
            cfg->sqlite_o0 += ok ? 1u : 0u;
            ok = ok && wf_hd_compare_opt_unit(cfg, "-O2 -march=x86-64 sqlite3.c", sqlite_src, "-march=x86-64", sq_flags, 2u, false);
            cfg->sqlite_o2 += ok ? 1u : 0u;
            ok = ok && wf_hd_compare_opt_unit(cfg, "-O2 -march=x86-64-v3 sqlite3.c", sqlite_src, "-march=x86-64-v3", sq_flags, 2u, false);
            cfg->sqlite_o2 += ok ? 1u : 0u;

            // Lua units (all 6 required)
            char lua_inc[PATH_MAX];
            snprintf(lua_inc, sizeof(lua_inc), "-I%s/lua/src", cfg->inputs_dir);
            const char* const lua_extra[1] = { lua_inc };
            for (uint32_t i = 0u; ok && i < BUSTER_HD_LUA_COUNT; i += 1u)
            {
                char src[PATH_MAX];
                char label[256];
                snprintf(src, sizeof(src), "%s/lua/src/%s", cfg->inputs_dir, wf_hd_lua_units[i]);
                snprintf(label, sizeof(label), "-O0 lua/%s", wf_hd_lua_units[i]);
                ok = wf_hd_compare_cc_unit(cfg, label, src, lua_extra, 1u, false);
                cfg->lua_o0 += ok ? 1u : 0u;
                if (ok && i < BUSTER_HD_LUA_O2_UNITS)
                {
                    snprintf(label, sizeof(label), "-O2 -march=x86-64 lua/%s", wf_hd_lua_units[i]);
                    ok = wf_hd_compare_opt_unit(cfg, label, src, "-march=x86-64", lua_extra, 1u, false);
                    cfg->lua_o2 += ok ? 1u : 0u;
                    snprintf(label, sizeof(label), "-O2 -march=x86-64-v3 lua/%s", wf_hd_lua_units[i]);
                    ok = ok && wf_hd_compare_opt_unit(cfg, label, src, "-march=x86-64-v3", lua_extra, 1u, false);
                    cfg->lua_o2 += ok ? 1u : 0u;
                }
            }

            // c-testsuite single-exec units (exact 40 deterministic sorted units required)
            char ct_dir[PATH_MAX];
            snprintf(ct_dir, sizeof(ct_dir), "%s/c-testsuite/tests/single-exec", cfg->inputs_dir);
            for (uint32_t i = 0u; ok && i < BUSTER_HD_CTEST_TARGET; i += 1u)
            {
                char src[PATH_MAX];
                char label[256];
                snprintf(src, sizeof(src), "%s/%s", ct_dir, ct_names[i]);
                snprintf(label, sizeof(label), "-O0 c-testsuite/%s", ct_names[i]);
                ok = wf_hd_compare_cc_unit(cfg, label, src, NULL, 0u, false);
                cfg->ct_o0 += ok ? 1u : 0u;
            }
            wf_hd_free_names(ct_names, ct_found);
        }
    }
    return ok;
}

static bool wf_hd_run_diagnostics(WfHdCfg* cfg)
{
    static const struct
    {
        const char* file;
        const char* body;
    } cases[BUSTER_HD_DIAG_CASES] = {
        { "diag_error.c", "#error \"host diff diagnostic check\"\n" },
        { "diag_undecl.c", "int f(void) { return missing_sym_6270 + 1; }\n" },
        { "diag_static_assert.c", "_Static_assert(sizeof(int) == 99, \"bad int size\");\n" },
        { "diag_missing_inc.c", "#include \"definitely_missing_header_6270.h\"\n" },
        { "diag_syntax.c", "int f(int a { return a; }\n" },
        { "diag_directive.c", "#not_a_real_directive 123\n" },
        { "diag_break.c", "int f(void) { break; return 0; }\n" },
        { "diag_dup_case.c", "int f(int x) { switch (x) { case 1: return 1; case 1: return 2; } return 0; }\n" },
    };
    bool ok = true;
    for (uint32_t i = 0u; ok && i < BUSTER_HD_DIAG_CASES; i += 1u)
    {
        char fpath[PATH_MAX];
        char obj_a[PATH_MAX];
        char obj_b[PATH_MAX];
        char label[256];
        snprintf(fpath, sizeof(fpath), "%s/%s", cfg->tmp_dir, cases[i].file);
        snprintf(obj_a, sizeof(obj_a), "%s/diag_zen5.o", cfg->tmp_dir);
        snprintf(obj_b, sizeof(obj_b), "%s/diag_v3.o", cfg->tmp_dir);
        ok = wf_hd_write_file(fpath, cases[i].body, strlen(cases[i].body));
        if (ok)
        {
            char* av_cc_a[] = { cfg->zen5_cc, "-c", (char*)cases[i].file, "-o", obj_a, NULL };
            char* av_cc_b[] = { cfg->v3_cc, "-c", (char*)cases[i].file, "-o", obj_b, NULL };
            snprintf(label, sizeof(label), "diag buster-cc %s", cases[i].file);
            ok = wf_hd_compare_pair(cfg, label, av_cc_a, av_cc_b, cfg->tmp_dir, obj_a, obj_b, 1, false);
            if (ok)
            {
                cfg->diags += 1u;
            }
        }
        if (ok)
        {
            char* av_opt_a[] = { cfg->zen5_opt, "-O2", "-c", (char*)cases[i].file, "-o", obj_a, NULL };
            char* av_opt_b[] = { cfg->v3_opt, "-O2", "-c", (char*)cases[i].file, "-o", obj_b, NULL };
            snprintf(label, sizeof(label), "diag buster-opt %s", cases[i].file);
            ok = wf_hd_compare_pair(cfg, label, av_opt_a, av_opt_b, cfg->tmp_dir, obj_a, obj_b, 1, false);
            if (ok)
            {
                cfg->diags += 1u;
            }
        }
    }
    return ok;
}

static bool wf_hd_run_cxx(WfHdCfg* cfg)
{
    char cxx_dir[PATH_MAX];
    char inc1[PATH_MAX];
    char inc2[PATH_MAX];
    snprintf(cxx_dir, sizeof(cxx_dir), "%s/src/samples/compiler/cxx", cfg->repo_dir);
    snprintf(inc1, sizeof(inc1), "-I%s/include-first", cxx_dir);
    snprintf(inc2, sizeof(inc2), "-I%s/include-second", cxx_dir);
    char* names[BUSTER_HD_MAX_FILES];
    uint32_t n = 0u;
    uint32_t decls = 0u;
    bool ok = wf_hd_collect_cxx(cfg->repo_dir, names, &n, &decls, false);
    if (ok)
    {
        cfg->cxx_found = n;
        cfg->cxx_decls_found = decls;
        for (uint32_t i = 0u; ok && i < n; i += 1u)
        {
            char fpath[PATH_MAX];
            char label[256];
            snprintf(fpath, sizeof(fpath), "%s/%s", cxx_dir, names[i]);
            const bool refused = strncmp(names[i], "refused-", 8u) == 0;
            const bool is_decl = strncmp(names[i], "decls-", 6u) == 0;
            const int expect = refused ? 1 : 0;

            char* av_tok_a[] = { cfg->zen5_cxx, "-std=c++23", inc1, inc2, "--tokens", fpath, NULL };
            char* av_tok_b[] = { cfg->v3_cxx, "-std=c++23", inc1, inc2, "--tokens", fpath, NULL };
            snprintf(label, sizeof(label), "cxx --tokens %s", names[i]);
            ok = wf_hd_compare_pair(cfg, label, av_tok_a, av_tok_b, cfg->tmp_dir, NULL, NULL, expect, false);
            if (ok)
            {
                cfg->cxx_toks += 1u;
            }
            if (ok && i == 0u)
            {
                char* av_tok_v3[] = { cfg->v3_cxx, "--host-tier=v3", "-std=c++23", inc1, inc2, "--tokens", fpath, NULL };
                snprintf(label, sizeof(label), "cxx --tokens %s (--host-tier=v3)", names[i]);
                ok = wf_hd_compare_pair(cfg, label, av_tok_a, av_tok_v3, cfg->tmp_dir, NULL, NULL, expect, false);
                if (ok)
                {
                    cfg->cxx_toks += 1u;
                }
            }
            if (ok && is_decl)
            {
                char* av_dec_a[] = { cfg->zen5_cxx, "-std=c++23", inc1, inc2, "--declarations", fpath, NULL };
                char* av_dec_b[] = { cfg->v3_cxx, "-std=c++23", inc1, inc2, "--declarations", fpath, NULL };
                snprintf(label, sizeof(label), "cxx --declarations %s", names[i]);
                ok = wf_hd_compare_pair(cfg, label, av_dec_a, av_dec_b, cfg->tmp_dir, NULL, NULL, 0, false);
                if (ok)
                {
                    cfg->cxx_decls += 1u;
                }
                if (ok && cfg->cxx_decls == 1u)
                {
                    char* av_dec_v3[] = { cfg->v3_cxx, "--host-tier=v3", "-std=c++23", inc1, inc2, "--declarations", fpath, NULL };
                    snprintf(label, sizeof(label), "cxx --declarations %s (--host-tier=v3)", names[i]);
                    ok = wf_hd_compare_pair(cfg, label, av_dec_a, av_dec_v3, cfg->tmp_dir, NULL, NULL, 0, false);
                    if (ok)
                    {
                        cfg->cxx_decls += 1u;
                    }
                }
            }
        }
        wf_hd_free_names(names, n);
    }
    return ok;
}

static bool wf_hd_run_tier_refusals(WfHdCfg* cfg)
{
    const char* const exes[BUSTER_HD_TIER_DRIVERS] = { cfg->v3_cc, cfg->v3_opt, cfg->v3_cxx };
    const char* const names[BUSTER_HD_TIER_DRIVERS] = { "buster-cc", "buster-opt", "buster-cxx" };
    const char* const want = wf_hd_cpu_has_zen5() ? "this build has no Zen 5 version" : "--host-tier=zen5 needs AVX-512";
    char out_path[PATH_MAX];
    char err_path[PATH_MAX];
    snprintf(out_path, sizeof(out_path), "%s/tier.out", cfg->tmp_dir);
    snprintf(err_path, sizeof(err_path), "%s/tier.err", cfg->tmp_dir);
    bool ok = true;
    for (uint32_t i = 0u; ok && i < BUSTER_HD_TIER_DRIVERS; i += 1u)
    {
        char* av[] = { (char*)exes[i], "--host-tier=zen5", NULL };
        const int rc = wf_hd_run(av, cfg->tmp_dir, out_path, err_path);
        size_t elen = 0u;
        uint8_t* const err = wf_hd_read_file(err_path, &elen);
        if (rc != 1 || err == NULL || strstr((const char*)err, want) == NULL)
        {
            fprintf(stderr, "wf_host_diff: FAIL %s --host-tier=zen5: exit=%d stderr='%s' (expected '%s')\n",
                    names[i], rc, err != NULL ? (const char*)err : "", want);
            ok = false;
        }
        else
        {
            cfg->tier_checks += 1u;
        }
        free(err);
    }
    return ok;
}

static bool wf_hd_verify_matrix(const WfHdCfg* cfg, bool quiet)
{
    const uint32_t want_opt_o0 = BUSTER_HD_OPT_EXEC_COUNT + 1u;
    const uint32_t want_opt_o2 = BUSTER_HD_OPT_EXEC_O2_UNITS * BUSTER_HD_MARCH_COUNT + 1u;
    const uint32_t want_sq_o0 = cfg->has_inputs ? 2u : 0u;
    const uint32_t want_sq_o2 = cfg->has_inputs ? 2u : 0u;
    const uint32_t want_lua_o0 = cfg->has_inputs ? BUSTER_HD_LUA_COUNT : 0u;
    const uint32_t want_lua_o2 = cfg->has_inputs ? BUSTER_HD_LUA_O2_UNITS * 2u : 0u;
    const uint32_t want_ct_o0 = cfg->has_inputs ? BUSTER_HD_CTEST_TARGET : 0u;
    const uint32_t want_o0 = want_opt_o0 + want_sq_o0 + want_lua_o0 + want_ct_o0;
    const uint32_t want_o2 = want_opt_o2 + want_sq_o2 + want_lua_o2;
    const uint32_t want_diags = BUSTER_HD_DIAG_CASES * 2u;
    const uint32_t want_tier = BUSTER_HD_TIER_DRIVERS;
    const bool ok = (cfg->has_inputs != cfg->fixtures_only) &&
                    cfg->opt_exec_o0 == want_opt_o0 &&
                    cfg->opt_exec_o2 == want_opt_o2 &&
                    cfg->sqlite_o0 == want_sq_o0 &&
                    cfg->sqlite_o2 == want_sq_o2 &&
                    cfg->lua_o0 == want_lua_o0 &&
                    cfg->lua_o2 == want_lua_o2 &&
                    cfg->ct_o0 == want_ct_o0 &&
                    cfg->o0_objs == want_o0 &&
                    cfg->o2_objs == want_o2 &&
                    cfg->diags == want_diags &&
                    cfg->cxx_found > 0u &&
                    cfg->cxx_decls_found > 0u &&
                    cfg->cxx_toks == cfg->cxx_found + 1u &&
                    cfg->cxx_decls == cfg->cxx_decls_found + 1u &&
                    cfg->tier_checks == want_tier;
    if (!ok && !quiet)
    {
        fprintf(stderr,
                "wf_host_diff: FAIL incomplete comparison matrix: "
                "opt/exec=(%u/%u -O0, %u/%u -O2) sqlite=(%u/%u -O0, %u/%u -O2) lua=(%u/%u -O0, %u/%u -O2) "
                "c-testsuite=(%u/%u -O0) total=(%u/%u -O0, %u/%u -O2) diags=(%u/%u) "
                "cxx=(found=%u toks=%u decls_found=%u decls=%u) tier=(%u/%u)\n",
                cfg->opt_exec_o0, want_opt_o0, cfg->opt_exec_o2, want_opt_o2,
                cfg->sqlite_o0, want_sq_o0, cfg->sqlite_o2, want_sq_o2,
                cfg->lua_o0, want_lua_o0, cfg->lua_o2, want_lua_o2,
                cfg->ct_o0, want_ct_o0, cfg->o0_objs, want_o0, cfg->o2_objs, want_o2,
                cfg->diags, want_diags, cfg->cxx_found, cfg->cxx_toks, cfg->cxx_decls_found, cfg->cxx_decls,
                cfg->tier_checks, want_tier);
    }
    return ok;
}

static void wf_hd_cleanup_flat_dir(const char* dir_path)
{
    DIR* const dir = opendir(dir_path);
    if (dir != NULL)
    {
        for (const struct dirent* de = readdir(dir); de != NULL; de = readdir(dir))
        {
            if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0)
            {
                char p[PATH_MAX];
                snprintf(p, sizeof(p), "%s/%s", dir_path, de->d_name);
                (void)unlink(p);
            }
        }
        (void)closedir(dir);
        (void)rmdir(dir_path);
    }
}

static bool wf_hd_self_test_inputs(const WfHdCfg* cfg)
{
    char root[PATH_MAX];
    char sq_dir[PATH_MAX];
    char sq_file[PATH_MAX];
    char lua_dir[PATH_MAX];
    char ct_dir[PATH_MAX];
    char p[PATH_MAX];
    snprintf(root, sizeof(root), "%s/st_inputs", cfg->tmp_dir);
    snprintf(sq_dir, sizeof(sq_dir), "%s/corpus/sqlite", root);
    snprintf(sq_file, sizeof(sq_file), "%s/sqlite3.c", sq_dir);
    snprintf(lua_dir, sizeof(lua_dir), "%s/lua/src", root);
    snprintf(ct_dir, sizeof(ct_dir), "%s/c-testsuite/tests/single-exec", root);

    bool ok = wf_hd_mkdir_p(sq_dir) && wf_hd_mkdir_p(lua_dir) && wf_hd_mkdir_p(ct_dir);
    ok = ok && wf_hd_write_file(sq_file, "int sq;\n", 8u);
    for (uint32_t i = 0u; ok && i < BUSTER_HD_LUA_COUNT; i += 1u)
    {
        snprintf(p, sizeof(p), "%s/%s", lua_dir, wf_hd_lua_units[i]);
        ok = wf_hd_write_file(p, "int l;\n", 7u);
    }
    for (uint32_t i = 0u; ok && i < BUSTER_HD_CTEST_TARGET; i += 1u)
    {
        snprintf(p, sizeof(p), "%s/%05u.c", ct_dir, i);
        ok = wf_hd_write_file(p, "int main(void){return 0;}\n", 26u);
    }

    char* ct_names[BUSTER_HD_MAX_FILES];
    uint32_t ct_count = 0u;
    // Complete corpus passes with exact 40 units.
    ok = ok && wf_hd_check_inputs_tree(root, ct_names, &ct_count, true) && ct_count == BUSTER_HD_CTEST_TARGET;
    wf_hd_free_names(ct_names, ct_count);

    // Missing SQLite must fail closed.
    ok = ok && unlink(sq_file) == 0 && !wf_hd_check_inputs_tree(root, ct_names, &ct_count, true);
    ok = ok && wf_hd_write_file(sq_file, "int sq;\n", 8u);

    // Missing any Lua unit must fail closed.
    snprintf(p, sizeof(p), "%s/%s", lua_dir, wf_hd_lua_units[BUSTER_HD_LUA_COUNT - 1u]);
    ok = ok && unlink(p) == 0 && !wf_hd_check_inputs_tree(root, ct_names, &ct_count, true);
    ok = ok && wf_hd_write_file(p, "int l;\n", 7u);

    // Short c-testsuite (39 < 40) must fail closed.
    snprintf(p, sizeof(p), "%s/%05u.c", ct_dir, BUSTER_HD_CTEST_TARGET - 1u);
    ok = ok && unlink(p) == 0 && !wf_hd_check_inputs_tree(root, ct_names, &ct_count, true);

    // Empty c-testsuite directory (0 files) must fail closed.
    for (uint32_t i = 0u; i + 1u < BUSTER_HD_CTEST_TARGET; i += 1u)
    {
        snprintf(p, sizeof(p), "%s/%05u.c", ct_dir, i);
        (void)unlink(p);
    }
    ok = ok && !wf_hd_check_inputs_tree(root, ct_names, &ct_count, true);

    // Missing c-testsuite directory must fail closed.
    ok = ok && rmdir(ct_dir) == 0 && !wf_hd_check_inputs_tree(root, ct_names, &ct_count, true);

    // Clean up temporary inputs fixture tree.
    wf_hd_cleanup_flat_dir(sq_dir);
    snprintf(p, sizeof(p), "%s/corpus", root);
    (void)rmdir(p);
    wf_hd_cleanup_flat_dir(lua_dir);
    snprintf(p, sizeof(p), "%s/lua", root);
    (void)rmdir(p);
    snprintf(p, sizeof(p), "%s/c-testsuite/tests", root);
    (void)rmdir(p);
    snprintf(p, sizeof(p), "%s/c-testsuite", root);
    (void)rmdir(p);
    (void)rmdir(root);
    return ok;
}

static bool wf_hd_self_test_groups(const WfHdCfg* cfg)
{
    char repo[PATH_MAX];
    char cxx_dir[PATH_MAX];
    char p1[PATH_MAX];
    char p2[PATH_MAX];
    char resolved[PATH_MAX];
    snprintf(repo, sizeof(repo), "%s/st_repo", cfg->tmp_dir);
    snprintf(cxx_dir, sizeof(cxx_dir), "%s/src/samples/compiler/cxx", repo);
    snprintf(p1, sizeof(p1), "%s/plain.cpp", cxx_dir);
    snprintf(p2, sizeof(p2), "%s/decls-basic.cpp", cxx_dir);

    // Relative directory resolution must yield an absolute path and reject missing dirs.
    bool ok = wf_hd_resolve_dir("--repo", ".", resolved, true) && resolved[0] == '/';
    snprintf(p1, sizeof(p1), "%s/does_not_exist_6270", cfg->tmp_dir);
    ok = ok && !wf_hd_resolve_dir("--inputs", p1, resolved, true);
    snprintf(p1, sizeof(p1), "%s/plain.cpp", cxx_dir);

    // Explicit mode check: neither or both must fail closed; exactly one passes.
    ok = ok && !wf_hd_validate_mode(false, false, true);
    ok = ok && !wf_hd_validate_mode(true, true, true);
    ok = ok && wf_hd_validate_mode(true, false, true);
    ok = ok && wf_hd_validate_mode(false, true, true);

    // Missing opt/exec fixtures must fail closed.
    ok = ok && wf_hd_mkdir_p(repo) && !wf_hd_check_opt_exec_units(repo, true);

    // Missing / empty / decls-less C++ fixture directory must fail closed.
    char* names[BUSTER_HD_MAX_FILES];
    uint32_t n = 0u;
    uint32_t decls = 0u;
    ok = ok && !wf_hd_collect_cxx(repo, names, &n, &decls, true);
    ok = ok && wf_hd_mkdir_p(cxx_dir) && !wf_hd_collect_cxx(repo, names, &n, &decls, true);
    ok = ok && wf_hd_write_file(p1, "int a;\n", 7u) && !wf_hd_collect_cxx(repo, names, &n, &decls, true);
    ok = ok && wf_hd_write_file(p2, "int b;\n", 7u) && wf_hd_collect_cxx(repo, names, &n, &decls, true) && n == 2u && decls == 1u;
    wf_hd_free_names(names, n);

    // Clean up temporary repo tree.
    wf_hd_cleanup_flat_dir(cxx_dir);
    snprintf(p1, sizeof(p1), "%s/src/samples/compiler", repo);
    (void)rmdir(p1);
    snprintf(p1, sizeof(p1), "%s/tests", repo);
    (void)rmdir(p1);
    (void)rmdir(repo);

    // Matrix count verification must reject missing/short groups and accept complete matrices.
    WfHdCfg full;
    memset(&full, 0, sizeof(full));
    full.has_inputs = true;
    full.opt_exec_o0 = BUSTER_HD_OPT_EXEC_COUNT + 1u;
    full.opt_exec_o2 = BUSTER_HD_OPT_EXEC_O2_UNITS * BUSTER_HD_MARCH_COUNT + 1u;
    full.sqlite_o0 = 2u;
    full.sqlite_o2 = 2u;
    full.lua_o0 = BUSTER_HD_LUA_COUNT;
    full.lua_o2 = BUSTER_HD_LUA_O2_UNITS * 2u;
    full.ct_o0 = BUSTER_HD_CTEST_TARGET;
    full.o0_objs = full.opt_exec_o0 + full.sqlite_o0 + full.lua_o0 + full.ct_o0;
    full.o2_objs = full.opt_exec_o2 + full.sqlite_o2 + full.lua_o2;
    full.diags = BUSTER_HD_DIAG_CASES * 2u;
    full.cxx_found = 16u;
    full.cxx_decls_found = 6u;
    full.cxx_toks = 17u;
    full.cxx_decls = 7u;
    full.tier_checks = BUSTER_HD_TIER_DRIVERS;
    ok = ok && wf_hd_verify_matrix(&full, true);

    WfHdCfg bad = full;
    bad.sqlite_o0 = 0u;
    bad.o0_objs -= 2u;
    ok = ok && !wf_hd_verify_matrix(&bad, true);

    bad = full;
    bad.lua_o0 = BUSTER_HD_LUA_COUNT - 1u;
    bad.o0_objs -= 1u;
    ok = ok && !wf_hd_verify_matrix(&bad, true);

    bad = full;
    bad.ct_o0 = BUSTER_HD_CTEST_TARGET - 1u;
    bad.o0_objs -= 1u;
    ok = ok && !wf_hd_verify_matrix(&bad, true);

    bad = full;
    bad.cxx_found = 0u;
    bad.cxx_toks = 1u;
    ok = ok && !wf_hd_verify_matrix(&bad, true);

    bad = full;
    bad.diags = 0u;
    ok = ok && !wf_hd_verify_matrix(&bad, true);

    WfHdCfg fx;
    memset(&fx, 0, sizeof(fx));
    fx.fixtures_only = true;
    fx.opt_exec_o0 = BUSTER_HD_OPT_EXEC_COUNT + 1u;
    fx.opt_exec_o2 = BUSTER_HD_OPT_EXEC_O2_UNITS * BUSTER_HD_MARCH_COUNT + 1u;
    fx.o0_objs = fx.opt_exec_o0;
    fx.o2_objs = fx.opt_exec_o2;
    fx.diags = BUSTER_HD_DIAG_CASES * 2u;
    fx.cxx_found = 2u;
    fx.cxx_decls_found = 1u;
    fx.cxx_toks = 3u;
    fx.cxx_decls = 2u;
    fx.tier_checks = BUSTER_HD_TIER_DRIVERS;
    ok = ok && wf_hd_verify_matrix(&fx, true);

    WfHdCfg zero;
    memset(&zero, 0, sizeof(zero));
    ok = ok && !wf_hd_verify_matrix(&zero, true);
    return ok;
}

static bool wf_hd_self_test(const WfHdCfg* cfg)
{
    char fa[PATH_MAX];
    char fb[PATH_MAX];
    snprintf(fa, sizeof(fa), "%s/st_a.bin", cfg->tmp_dir);
    snprintf(fb, sizeof(fb), "%s/st_b.bin", cfg->tmp_dir);
    bool ok = wf_hd_write_file(fa, "abcd", 4u) && wf_hd_write_file(fb, "abcd", 4u);
    ok = ok && wf_hd_same_file("self-test-eq", "bin", fa, fb, true);
    // Planted 1-byte difference must fail
    ok = ok && wf_hd_write_file(fb, "abce", 4u) && !wf_hd_same_file("self-test-diff", "bin", fa, fb, true);
    // Planted size difference must fail
    ok = ok && wf_hd_write_file(fb, "abcde", 5u) && !wf_hd_same_file("self-test-size", "bin", fa, fb, true);
    // Planted exit-status difference must fail
    char* av_true[] = { "/bin/true", NULL };
    char* av_false[] = { "/bin/false", NULL };
    ok = ok && wf_hd_compare_pair(cfg, "self-test-rc-eq", av_true, av_true, cfg->tmp_dir, NULL, NULL, 0, true);
    ok = ok && !wf_hd_compare_pair(cfg, "self-test-rc-diff", av_true, av_false, cfg->tmp_dir, NULL, NULL, 0, true);
    // Planted stdout difference must fail
    char* av_ea[] = { "/bin/echo", "alpha", NULL };
    char* av_eb[] = { "/bin/echo", "beta", NULL };
    ok = ok && !wf_hd_compare_pair(cfg, "self-test-out-diff", av_ea, av_eb, cfg->tmp_dir, NULL, NULL, 0, true);
    // Missing-input, empty-group, short-matrix and path-resolution negative controls
    ok = ok && wf_hd_self_test_inputs(cfg);
    ok = ok && wf_hd_self_test_groups(cfg);
    if (ok && !cfg->quiet)
    {
        printf("wf_host_diff: self-test PASS (byte/size/exit/stdout diffs, missing inputs, empty groups, and short matrices all caught)\n");
    }
    return ok;
}

int main(int argc, char** argv)
{
    WfHdCfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.repo_arg = ".";
    bool ok = true;

    for (int i = 1; i < argc && ok; i += 1)
    {
        if (strcmp(argv[i], "--zen5-dir") == 0 && i + 1 < argc)
        {
            cfg.zen5_arg = argv[++i];
        }
        else if (strcmp(argv[i], "--v3-dir") == 0 && i + 1 < argc)
        {
            cfg.v3_arg = argv[++i];
        }
        else if (strcmp(argv[i], "--inputs") == 0 && i + 1 < argc)
        {
            cfg.inputs_arg = argv[++i];
            cfg.has_inputs = true;
        }
        else if (strcmp(argv[i], "--fixtures-only") == 0)
        {
            cfg.fixtures_only = true;
        }
        else if (strcmp(argv[i], "--repo") == 0 && i + 1 < argc)
        {
            cfg.repo_arg = argv[++i];
        }
        else if (strcmp(argv[i], "--tmp") == 0 && i + 1 < argc)
        {
            snprintf(cfg.tmp_dir, sizeof(cfg.tmp_dir), "%s", argv[++i]);
        }
        else if (strcmp(argv[i], "--keep-tmp") == 0)
        {
            cfg.keep_tmp = true;
        }
        else if (strcmp(argv[i], "--quiet") == 0)
        {
            cfg.quiet = true;
        }
        else if (strcmp(argv[i], "--self-test") == 0)
        {
            cfg.self_test = true;
        }
        else
        {
            fprintf(stderr, "usage: wf_host_diff --zen5-dir DIR --v3-dir DIR (--inputs DIR | --fixtures-only) [--repo DIR] [--tmp DIR] [--keep-tmp] [--quiet]\n"
                            "       wf_host_diff --self-test [--tmp DIR]\n");
            ok = false;
        }
    }

    if (ok)
    {
        if (cfg.tmp_dir[0] == '\0')
        {
            snprintf(cfg.tmp_dir, sizeof(cfg.tmp_dir), "/tmp/wf_host_diff_XXXXXX");
            ok = mkdtemp(cfg.tmp_dir) != NULL;
            cfg.own_tmp = ok;
        }
        else
        {
            char tmp_resolved[PATH_MAX];
            ok = (mkdir(cfg.tmp_dir, 0755) == 0 || errno == EEXIST) && wf_hd_resolve_dir("--tmp", cfg.tmp_dir, tmp_resolved, false);
            if (ok)
            {
                snprintf(cfg.tmp_dir, sizeof(cfg.tmp_dir), "%s", tmp_resolved);
            }
        }
    }

    if (ok && cfg.self_test)
    {
        ok = wf_hd_self_test(&cfg);
    }
    else if (ok)
    {
        if (cfg.zen5_arg == NULL || cfg.v3_arg == NULL)
        {
            fprintf(stderr, "wf_host_diff: FAIL --zen5-dir and --v3-dir are required\n");
            ok = false;
        }
        else if (!wf_hd_validate_mode(cfg.has_inputs, cfg.fixtures_only, false))
        {
            ok = false;
        }
        else if (!wf_hd_cpu_has_zen5())
        {
            fprintf(stderr, "wf_host_diff: FAIL Zen 5 vs v3 comparison requires an AVX-512 CPU matching isa.h\n");
            ok = false;
        }
        else if (!wf_hd_resolve_dir("--zen5-dir", cfg.zen5_arg, cfg.zen5_dir, false) ||
                 !wf_hd_resolve_dir("--v3-dir", cfg.v3_arg, cfg.v3_dir, false) ||
                 !wf_hd_resolve_dir("--repo", cfg.repo_arg, cfg.repo_dir, false) ||
                 (cfg.has_inputs && !wf_hd_resolve_dir("--inputs", cfg.inputs_arg, cfg.inputs_dir, false)))
        {
            ok = false;
        }
        else
        {
            snprintf(cfg.zen5_cc, sizeof(cfg.zen5_cc), "%s/buster-cc", cfg.zen5_dir);
            snprintf(cfg.zen5_opt, sizeof(cfg.zen5_opt), "%s/buster-opt", cfg.zen5_dir);
            snprintf(cfg.zen5_cxx, sizeof(cfg.zen5_cxx), "%s/buster-cxx", cfg.zen5_dir);
            snprintf(cfg.v3_cc, sizeof(cfg.v3_cc), "%s/buster-cc", cfg.v3_dir);
            snprintf(cfg.v3_opt, sizeof(cfg.v3_opt), "%s/buster-opt", cfg.v3_dir);
            snprintf(cfg.v3_cxx, sizeof(cfg.v3_cxx), "%s/buster-cxx", cfg.v3_dir);
            const char* const needed[6] = { cfg.zen5_cc, cfg.zen5_opt, cfg.zen5_cxx, cfg.v3_cc, cfg.v3_opt, cfg.v3_cxx };
            for (uint32_t i = 0u; ok && i < 6u; i += 1u)
            {
                if (!wf_hd_file_exists(needed[i]))
                {
                    fprintf(stderr, "wf_host_diff: FAIL missing driver %s\n", needed[i]);
                    ok = false;
                }
            }
            ok = ok && wf_hd_self_test(&cfg);
            ok = ok && wf_hd_run_o0_and_o2(&cfg);
            ok = ok && wf_hd_run_diagnostics(&cfg);
            ok = ok && wf_hd_run_cxx(&cfg);
            ok = ok && wf_hd_run_tier_refusals(&cfg);
            ok = ok && wf_hd_verify_matrix(&cfg, false);
            if (ok && !cfg.quiet)
            {
                printf("wf_host_diff: PASS (zen5 vs v3 byte-identical: %u -O0 objects [opt/exec=%u, sqlite=%u, lua=%u, c-testsuite=%u], "
                       "%u -O2 objects [opt/exec=%u, sqlite=%u, lua=%u], %u diagnostics, %u cxx --tokens, %u cxx --declarations, %u --host-tier=zen5 refusals)\n",
                       cfg.o0_objs, cfg.opt_exec_o0, cfg.sqlite_o0, cfg.lua_o0, cfg.ct_o0,
                       cfg.o2_objs, cfg.opt_exec_o2, cfg.sqlite_o2, cfg.lua_o2,
                       cfg.diags, cfg.cxx_toks, cfg.cxx_decls, cfg.tier_checks);
            }
        }
    }

    if (cfg.own_tmp && !cfg.keep_tmp)
    {
        wf_hd_cleanup_flat_dir(cfg.tmp_dir);
    }
    return ok ? 0 : 1;
}
