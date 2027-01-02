// Runner for wide_overaligned_union.c (#7234-#7237, #7240-#7241).
// Runs every selected case in both directions (a->b and b->a) inside forked children with deterministic
// stack poisoning (0x5b). Emits distinct per-observation tags:
//   PASS <name> <dir>              child exited 0
//   MISMATCH <name> <dir>          child exited 1 (observed ABI value/stack mismatch)
//   SIGNAL <name> <dir> sig=<N>    child terminated by signal N
//   ERROR <name> <dir> <reason>    harness error (fork/waitpid failure or unexpected child exit code)
// Exit status: 0 = all PASS, 1 = no harness errors and >= 1 MISMATCH/SIGNAL, 2 = usage or harness error.

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef WIDE
#define WIDE 32
#endif

typedef int (*WfCaseFn)(void);

typedef struct
{
    const char* name;
    int is_defect;
    WfCaseFn call_a;
    WfCaseFn call_b;
} WfUnionCase;

enum
{
    WF_OUT_PASS,
    WF_OUT_MISMATCH,
    WF_OUT_SIGNAL,
    WF_OUT_ERROR,
};

enum
{
    WF_INJ_NONE,
    WF_INJ_FORK_FAIL,
    WF_INJ_SIGABRT,
    WF_INJ_SIGSEGV,
    WF_INJ_DUP,
};

#define WF_DECL_CASE(name) \
    int call_##name##_a(void); \
    int call_##name##_b(void)

WF_DECL_CASE(a_m4_min);
WF_DECL_CASE(a_m4_sep);
WF_DECL_CASE(a_m3_active);
WF_DECL_CASE(a_dir_m4);
WF_DECL_CASE(a_ret_m4);
WF_DECL_CASE(b_m7_min);
WF_DECL_CASE(b_m7_ctx);
WF_DECL_CASE(b_m6_active);
WF_DECL_CASE(b_dir_m7);
WF_DECL_CASE(b_ret_m7);
WF_DECL_CASE(inner_u32_m4);
WF_DECL_CASE(bf24_m4);
#if WIDE == 64
WF_DECL_CASE(v4_al64_v64);
WF_DECL_CASE(v4_al64_v64_ret);
#endif
WF_DECL_CASE(spill_a);
WF_DECL_CASE(spill_b);
WF_DECL_CASE(ctl_al16);
WF_DECL_CASE(ctl_plain_v16);
WF_DECL_CASE(ctl_v32_al32);
WF_DECL_CASE(ctl_fld_al32);
WF_DECL_CASE(ctl_s11_pad);
#if WIDE == 64
WF_DECL_CASE(ctl_v4_v32_plain);
WF_DECL_CASE(ctl_v4_d16);
#endif

static const WfUnionCase wf_cases[] = {
    { "a_m4_min", 1, call_a_m4_min_a, call_a_m4_min_b },
    { "a_m4_sep", 1, call_a_m4_sep_a, call_a_m4_sep_b },
    { "a_m3_active", 1, call_a_m3_active_a, call_a_m3_active_b },
    { "a_dir_m4", 1, call_a_dir_m4_a, call_a_dir_m4_b },
    { "a_ret_m4", 1, call_a_ret_m4_a, call_a_ret_m4_b },
    { "b_m7_min", 1, call_b_m7_min_a, call_b_m7_min_b },
    { "b_m7_ctx", 1, call_b_m7_ctx_a, call_b_m7_ctx_b },
    { "b_m6_active", 1, call_b_m6_active_a, call_b_m6_active_b },
    { "b_dir_m7", 1, call_b_dir_m7_a, call_b_dir_m7_b },
    { "b_ret_m7", 1, call_b_ret_m7_a, call_b_ret_m7_b },
    { "inner_u32_m4", 1, call_inner_u32_m4_a, call_inner_u32_m4_b },
    { "bf24_m4", 1, call_bf24_m4_a, call_bf24_m4_b },
#if WIDE == 64
    { "v4_al64_v64", 1, call_v4_al64_v64_a, call_v4_al64_v64_b },
    { "v4_al64_v64_ret", 1, call_v4_al64_v64_ret_a, call_v4_al64_v64_ret_b },
#endif
    { "spill_a", 0, call_spill_a_a, call_spill_a_b },
    { "spill_b", 0, call_spill_b_a, call_spill_b_b },
    { "ctl_al16", 0, call_ctl_al16_a, call_ctl_al16_b },
    { "ctl_plain_v16", 0, call_ctl_plain_v16_a, call_ctl_plain_v16_b },
    { "ctl_v32_al32", 0, call_ctl_v32_al32_a, call_ctl_v32_al32_b },
    { "ctl_fld_al32", 0, call_ctl_fld_al32_a, call_ctl_fld_al32_b },
    { "ctl_s11_pad", 0, call_ctl_s11_pad_a, call_ctl_s11_pad_b },
#if WIDE == 64
    { "ctl_v4_v32_plain", 0, call_ctl_v4_v32_plain_a, call_ctl_v4_v32_plain_b },
    { "ctl_v4_d16", 0, call_ctl_v4_d16_a, call_ctl_v4_d16_b },
#endif
};

__attribute__((noinline))
static void wf_poison_stack(void)
{
    volatile unsigned char buf[512];
    for (size_t i = 0; i < sizeof(buf); i += 1)
    {
        buf[i] = 0x5b;
    }
}

static int wf_run_one(const char* name, const char* dir, WfCaseFn fn, int inject_sig, int inject_fork_fail)
{
    int out = WF_OUT_ERROR;
    if (inject_fork_fail)
    {
        printf("ERROR %s %s fork\n", name, dir);
    }
    else
    {
        fflush(stdout);
        fflush(stderr);
        const pid_t pid = fork();
        if (pid == 0)
        {
            if (inject_sig != 0)
            {
                (void)raise(inject_sig);
                _exit(125);
            }
            wf_poison_stack();
            const int ok = fn();
            _exit(ok != 0 ? 0 : 1);
        }
        else if (pid > 0)
        {
            int status = 0;
            pid_t waited = -1;
            do
            {
                waited = waitpid(pid, &status, 0);
            } while (waited < 0 && errno == EINTR);
            if (waited != pid)
            {
                printf("ERROR %s %s waitpid\n", name, dir);
            }
            else if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
            {
                printf("PASS %s %s\n", name, dir);
                out = WF_OUT_PASS;
            }
            else if (WIFEXITED(status) && WEXITSTATUS(status) == 1)
            {
                printf("MISMATCH %s %s\n", name, dir);
                out = WF_OUT_MISMATCH;
            }
            else if (WIFSIGNALED(status))
            {
                printf("SIGNAL %s %s sig=%d\n", name, dir, WTERMSIG(status));
                out = WF_OUT_SIGNAL;
            }
            else
            {
                printf("ERROR %s %s rc=%d\n", name, dir, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
            }
        }
        else
        {
            printf("ERROR %s %s fork\n", name, dir);
        }
    }
    return out;
}

int main(int argc, char** argv)
{
    int want_controls = 1;
    int want_defects = 1;
    int inject = WF_INJ_NONE;
    int usage_err = 0;
    for (int i = 1; i < argc && !usage_err; i += 1)
    {
        if (strcmp(argv[i], "--controls") == 0 && want_defects && want_controls)
        {
            want_defects = 0;
        }
        else if (strcmp(argv[i], "--defects") == 0 && want_defects && want_controls)
        {
            want_controls = 0;
        }
        else if (strcmp(argv[i], "--inject-fork-fail") == 0 && inject == WF_INJ_NONE)
        {
            inject = WF_INJ_FORK_FAIL;
        }
        else if (strcmp(argv[i], "--inject-sigabrt") == 0 && inject == WF_INJ_NONE)
        {
            inject = WF_INJ_SIGABRT;
        }
        else if (strcmp(argv[i], "--inject-sigsegv") == 0 && inject == WF_INJ_NONE)
        {
            inject = WF_INJ_SIGSEGV;
        }
        else if (strcmp(argv[i], "--inject-dup") == 0 && inject == WF_INJ_NONE)
        {
            inject = WF_INJ_DUP;
        }
        else
        {
            usage_err = 1;
        }
    }
    int rc = 2;
    if (usage_err)
    {
        fprintf(stderr, "usage: %s [--controls|--defects] [--inject-fork-fail|--inject-sigabrt|--inject-sigsegv|--inject-dup]\n", argv[0]);
    }
    else
    {
        const size_t count = sizeof(wf_cases) / sizeof(wf_cases[0]);
        size_t first_idx = count;
        for (size_t i = 0; i < count && first_idx == count; i += 1)
        {
            if (wf_cases[i].is_defect ? want_defects : want_controls)
            {
                first_idx = i;
            }
        }
        int saw_mismatch_or_sig = 0;
        int saw_error = 0;
        size_t obs = 0;
        for (size_t i = 0; i < count; i += 1)
        {
            if (wf_cases[i].is_defect ? want_defects : want_controls)
            {
                for (int d = 0; d < 2; d += 1)
                {
                    const int is_first = obs == 0;
                    const int dup_now = inject == WF_INJ_DUP && obs == 2 && first_idx < count;
                    const char* const name = dup_now ? wf_cases[first_idx].name : wf_cases[i].name;
                    const char* const dir = dup_now ? "a->b" : (d == 0 ? "a->b" : "b->a");
                    WfCaseFn const fn = dup_now ? wf_cases[first_idx].call_a : (d == 0 ? wf_cases[i].call_a : wf_cases[i].call_b);
                    const int inj_fork = is_first && inject == WF_INJ_FORK_FAIL;
                    const int inj_sig = is_first && inject == WF_INJ_SIGABRT ? SIGABRT : (is_first && inject == WF_INJ_SIGSEGV ? SIGSEGV : 0);
                    const int out = wf_run_one(name, dir, fn, inj_sig, inj_fork);
                    if (out == WF_OUT_ERROR)
                    {
                        saw_error = 1;
                    }
                    else if (out != WF_OUT_PASS)
                    {
                        saw_mismatch_or_sig = 1;
                    }
                    obs += 1;
                }
            }
        }
        rc = saw_error ? 2 : (saw_mismatch_or_sig ? 1 : 0);
    }
    return rc;
}
