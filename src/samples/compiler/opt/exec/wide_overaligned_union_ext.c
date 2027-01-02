// GNU-extension ABI boundary diagnostic for wf_opt_wide_class_cold (#7234-#7237, #7240-#7241).
// Kept separate from the defined-C matrix in wide_overaligned_union.c because a struct containing only
// an unnamed bit-field (no named members) is undefined under C17 6.7.2.1p8 and relies on a GNU C
// extension. It still guards the si.first_field == 0u branch in wf_opt_wide_class_cold, where Clang 23,
// GCC 13 and the x86-64 psABI classify this >16-byte nested struct as MEMORY while Buster currently
// skips it and places the enclosing 32-byte union in %ymm1.

#include <stdint.h>

#ifndef SIDE
#define SIDE a
#endif
#ifndef OTHER
#define OTHER b
#endif

#define WF_EXT_CAT2(x, y) x##_##y
#define WF_EXT_CAT(x, y) WF_EXT_CAT2(x, y)
#define MINE(name) WF_EXT_CAT(name, SIDE)
#define THEIRS(name) WF_EXT_CAT(name, OTHER)

typedef signed char Char32 __attribute__((vector_size(32)));

typedef struct
{
    int : 1;
} __attribute__((aligned(32))) PadOnly32;

typedef union
{
    PadOnly32 s[1];
    Char32 v;
} UnionPadOnly32;

_Static_assert(sizeof(PadOnly32) == 32 && _Alignof(PadOnly32) == 32, "PadOnly32 layout");
_Static_assert(sizeof(UnionPadOnly32) == 32 && _Alignof(UnionPadOnly32) == 32, "UnionPadOnly32 layout");

#ifndef EXT_MAIN

static Char32 ext_make_char32(int base)
{
    Char32 v;
    for (int i = 0; i < 32; i += 1)
    {
        v[i] = (signed char)(base + i);
    }
    return v;
}

static int ext_check_char32(Char32 v, int base)
{
    int ok = 1;
    for (int i = 0; i < 32; i += 1)
    {
        if (v[i] != (signed char)(base + i))
        {
            ok = 0;
        }
    }
    return ok;
}

int THEIRS(callee_padonly32_m4)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionPadOnly32 a, double d1, long tail);
int MINE(callee_padonly32_m4)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionPadOnly32 a, double d1, long tail)
{
    return g1 == 11L && g2 == 22L && g3 == 33L && g4 == 44L && g5 == 55L && g6 == 66L && d0 == 9.5 &&
           ext_check_char32(a.v, 67) && d1 == 15.25 && tail == 0x9993L;
}
int MINE(call_padonly32_m4)(void)
{
    UnionPadOnly32 u = { .v = ext_make_char32(67) };
    return THEIRS(callee_padonly32_m4)(11L, 22L, 33L, 44L, 55L, 66L, 9.5, u, 15.25, 0x9993L);
}

#else

#include <errno.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

int call_padonly32_m4_a(void);
int call_padonly32_m4_b(void);

__attribute__((noinline))
static void wf_ext_poison_stack(void)
{
    volatile unsigned char buf[512];
    for (size_t i = 0; i < sizeof(buf); i += 1)
    {
        buf[i] = 0x5b;
    }
}

static int wf_ext_run_one(const char* dir, int (*fn)(void))
{
    int out = 2;
    fflush(stdout);
    fflush(stderr);
    const pid_t pid = fork();
    if (pid == 0)
    {
        wf_ext_poison_stack();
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
            printf("ERROR padonly32_m4 %s waitpid\n", dir);
        }
        else if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
        {
            printf("PASS padonly32_m4 %s\n", dir);
            out = 0;
        }
        else if (WIFEXITED(status) && WEXITSTATUS(status) == 1)
        {
            printf("MISMATCH padonly32_m4 %s\n", dir);
            out = 1;
        }
        else if (WIFSIGNALED(status))
        {
            printf("SIGNAL padonly32_m4 %s sig=%d\n", dir, WTERMSIG(status));
            out = 1;
        }
        else
        {
            printf("ERROR padonly32_m4 %s rc=%d\n", dir, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        }
    }
    else
    {
        printf("ERROR padonly32_m4 %s fork\n", dir);
    }
    return out;
}

int main(void)
{
    const int r0 = wf_ext_run_one("a->b", call_padonly32_m4_a);
    const int r1 = wf_ext_run_one("b->a", call_padonly32_m4_b);
    return (r0 == 2 || r1 == 2) ? 2 : ((r0 != 0 || r1 != 0) ? 1 : 0);
}

#endif
