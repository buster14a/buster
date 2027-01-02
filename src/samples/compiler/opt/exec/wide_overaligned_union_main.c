// Runner for wide_overaligned_union.c (#7234-#7237, #7240-#7241).
// Runs every selected case in both directions (a->b and b->a) inside forked children with deterministic
// stack poisoning (0x5b), so SIGSEGV from stack misalignment or hidden-sret mismatch is reported per case.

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
WF_DECL_CASE(padonly32_m4);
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
    { "padonly32_m4", 1, call_padonly32_m4_a, call_padonly32_m4_b },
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

static int wf_run_one(const char* name, const char* dir, WfCaseFn fn)
{
    int passed = 0;
    fflush(stdout);
    fflush(stderr);
    const pid_t pid = fork();
    if (pid == 0)
    {
        wf_poison_stack();
        const int ok = fn();
        _exit(ok != 0 ? 0 : 1);
    }
    else if (pid > 0)
    {
        int status = 0;
        if (waitpid(pid, &status, 0) == pid)
        {
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
            {
                printf("PASS %s %s\n", name, dir);
                passed = 1;
            }
            else if (WIFSIGNALED(status))
            {
                printf("FAIL %s %s sig=%d\n", name, dir, WTERMSIG(status));
            }
            else
            {
                printf("FAIL %s %s rc=%d\n", name, dir, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
            }
        }
        else
        {
            printf("FAIL %s %s waitpid\n", name, dir);
        }
    }
    else
    {
        printf("FAIL %s %s fork\n", name, dir);
    }
    return passed;
}

int main(int argc, char** argv)
{
    int want_controls = 1;
    int want_defects = 1;
    int usage_err = 0;
    if (argc == 2 && strcmp(argv[1], "--controls") == 0)
    {
        want_defects = 0;
    }
    else if (argc == 2 && strcmp(argv[1], "--defects") == 0)
    {
        want_controls = 0;
    }
    else if (argc != 1)
    {
        usage_err = 1;
    }
    int rc = 2;
    if (usage_err)
    {
        fprintf(stderr, "usage: %s [--controls|--defects]\n", argv[0]);
    }
    else
    {
        int all_ok = 1;
        const size_t count = sizeof(wf_cases) / sizeof(wf_cases[0]);
        for (size_t i = 0; i < count; i += 1)
        {
            const int run_it = wf_cases[i].is_defect ? want_defects : want_controls;
            if (run_it)
            {
                all_ok = wf_run_one(wf_cases[i].name, "a->b", wf_cases[i].call_a) && all_ok;
                all_ok = wf_run_one(wf_cases[i].name, "b->a", wf_cases[i].call_b) && all_ok;
            }
        }
        rc = all_ok ? 0 : 1;
    }
    return rc;
}
