// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `__attribute__((cleanup(fn)))` (#5572, #6573): fn(&var) runs, innermost variable first, on every way out of the
// variable's scope: the block's closing brace, return (with the value kept across the calls for every SysV return
// class: int, __int128, float, double, __float128, long double, float/double/long double _Complex, structs in memory,
// INT_SSE, SSE_INT, SSE_SSE, PAD_INT, PAD_SSE, X87, VEC16, EMPTY, vectors 4..64 bytes, and void), break and continue,
// goto out of the scope (forward and backward, past a declaration), switch, do-while, if/else, variadic cleanup, and
// leading, middle and trailing attribute spellings over declarator lists. Each function leaves its trace in ac_trace
// for attr_cleanup_main.c to print.

#include <stdlib.h>
#include <string.h>

extern void ac_clobber_regs(int* p);

int ac_trace[256];
int ac_ntrace;

static void ac_note(int* p)
{
    ac_trace[ac_ntrace++] = *p;
}

static void ac_clobber(int* p)
{
    ac_trace[ac_ntrace++] = *p;
    ac_clobber_regs(p);
}

static void ac_clobber_var(int* p, ...)
{
    ac_trace[ac_ntrace++] = *p;
    ac_clobber_regs(p);
}

static inline void ac_freep(void* p)
{
    void** q = p;
    if (*q != NULL)
    {
        ac_trace[ac_ntrace++] = 1000 + (int)strlen(*q);
    }
    free(*q);
}

static void ac_later(int* p);

struct ac_big
{
    long a, b, c;
};

struct ac_dd
{
    double x, y;
};

static void ac_note_big(struct ac_big* p)
{
    ac_trace[ac_ntrace++] = (int)(p->a + p->b + p->c);
}

int ac_loop(int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
    {
        int v __attribute__((cleanup(ac_note))) = 10 + i;
        if (i == 1)
        {
            continue;
        }
        if (i == 3)
        {
            break;
        }
        s += v;
    }
    return s;
}

int ac_nested(int n)
{
    int a __attribute__((cleanup(ac_note))) = 1;
    {
        int b __attribute__((cleanup(ac_note))) = 2;
        {
            int c __attribute__((cleanup(ac_note))) = 3;
            if (n == 0)
            {
                return 100 + a + b + c;
            }
        }
        if (n == 1)
        {
            return 101;
        }
    }
    return 102;
}

int ac_gotos(int n)
{
    int r = 0;
    int a __attribute__((cleanup(ac_note))) = 20;
again:
    {
        int b __attribute__((cleanup(ac_note))) = 21 + r;
        r++;
        if (r < 3)
        {
            goto again;
        }
        if (n)
        {
            goto out;
        }
        int c __attribute__((cleanup(ac_note))) = 30;
        (void)c;
        (void)b;
    }
out:
    return r + a;
}

int ac_goto_back_past(int n)
{
    int i = 0;
top:
    if (i < n)
    {
        int x __attribute__((cleanup(ac_note))) = 300 + i;
        i++;
        (void)x;
        goto top;
    }
    return i;
}

int ac_goto_before_decl(int n)
{
    int i = 0;
    {
    again:
        i++;
        int x __attribute__((cleanup(ac_note))) = 400 + i;
        if (i < n)
        {
            goto again;
        }
        (void)x;
    }
    return i;
}

struct ac_big ac_ret_big(void)
{
    int x __attribute__((cleanup(ac_note))) = 40;
    struct ac_big b = { 1, 2, 3 };
    (void)x;
    return b;
}

struct ac_dd ac_ret_dd(void)
{
    int x __attribute__((cleanup(ac_note))) = 41;
    struct ac_dd d = { 1.5, 2.5 };
    (void)x;
    return d;
}

long double ac_ret_ld(void)
{
    int x __attribute__((cleanup(ac_note))) = 42;
    (void)x;
    return 3.25L;
}

double ac_ret_d(void)
{
    int x __attribute__((cleanup(ac_note))) = 43;
    (void)x;
    return 4.5;
}

__int128 ac_ret_i128(void)
{
    int x __attribute__((cleanup(ac_note))) = 44;
    (void)x;
    return ((__int128)5 << 64) | 6;
}

int ac_switch(int k)
{
    int r = 0;
    switch (k)
    {
        case 1:
        {
            int x __attribute__((cleanup(ac_note))) = 50;
            r = x;
            break;
        }
        default:
            r = -1;
    }
    return r;
}

int ac_do_while(void)
{
    int i = 0;
    do
    {
        int x __attribute__((cleanup(ac_note))) = 60 + i;
        i++;
        (void)x;
    } while (i < 2);
    return i;
}

int ac_spellings(void)
{
    __attribute__((cleanup(ac_note))) int a = 70, b = 71;
    int c __attribute__((cleanup(ac_note))) = 72, d = 73;
    char* s __attribute__((cleanup(ac_freep))) = strdup("hello");
    int e __attribute__((cleanup(ac_later))) = 74;
    int __attribute__((cleanup(ac_note))) m = 75;
    struct ac_big __attribute__((cleanup(ac_note_big))) bb = { 7, 8, 9 };
    return a + b + c + d + (int)strlen(s) + e + m + (int)bb.a;
}

static void ac_later(int* p)
{
    ac_trace[ac_ntrace++] = -*p;
}

void ac_void(int n)
{
    int x __attribute__((cleanup(ac_note))) = 80;
    (void)x;
    if (n)
    {
        return;
    }
    ac_trace[ac_ntrace++] = 81;
}

int ac_if_else(int n)
{
    if (n)
    {
        int x __attribute__((cleanup(ac_note))) = 90;
        n += x;
    }
    else
    {
        int y __attribute__((cleanup(ac_note))) = 91;
        n -= y;
    }
    return n;
}

int ac_while(int n)
{
    while (n > 0)
    {
        int x __attribute__((cleanup(ac_note))) = 100 + n;
        n--;
        (void)x;
        if (n == 1)
        {
            int z __attribute__((cleanup(ac_note))) = 200;
            (void)z;
            continue;
        }
    }
    return n;
}

int ac_fall_off(int* out)
{
    int x __attribute__((cleanup(ac_note))) = 110;
    *out = x;
    {
        int y __attribute__((cleanup(ac_note))) = 111;
        *out += y;
    }
    return 0;
}

struct ac_ld
{
    long double x;
};

struct ac_f128
{
    __float128 x;
};

struct ac_is
{
    long a;
    double b;
};

struct ac_si
{
    double a;
    long b;
};

struct ac_pi
{
    int : 32;
    int : 32;
    long a;
};

struct ac_ps
{
    int : 32;
    int : 32;
    double d;
};

struct ac_big_ldc
{
    long double _Complex z;
};

struct ac_empty
{
};

typedef int AcV4 __attribute__((vector_size(4)));
typedef int AcV8i __attribute__((vector_size(8)));
typedef double AcV8d __attribute__((vector_size(8)));
typedef int AcV16 __attribute__((vector_size(16)));
typedef int AcV32 __attribute__((vector_size(32)));
typedef int AcV64 __attribute__((vector_size(64)));

long double _Complex ac_ret_ldc_rec(int n);
static void ac_ldc_rec_clean(int* p)
{
    ac_trace[ac_ntrace++] = *p;
    if (*p > 0)
    {
        (void)ac_ret_ldc_rec(*p - 1);
    }
    ac_clobber_regs(p);
}

long double _Complex ac_ret_ldc_rec(int n)
{
    int k __attribute__((cleanup(ac_ldc_rec_clean))) = n;
    (void)k;
    return (long double)(n + 5) + (long double)(n * 2 + 3) * 1.0Li;
}

long double _Complex ac_ret_ldc_br(int n)
{
    int a __attribute__((cleanup(ac_clobber))) = 301;
    int vla[(n & 3) + 2];
    vla[0] = n;
    (void)a;
    if (n > 0)
    {
        int b __attribute__((cleanup(ac_clobber))) = 302;
        (void)b;
        return (long double)(vla[0] + 2) + (long double)(vla[0] + 7) * 1.0Li;
    }
    return 1.5L + 2.25Li;
}

long double ac_ret_ld_rec(int n);
static void ac_ld_rec_clean(int* p)
{
    ac_trace[ac_ntrace++] = *p;
    if (*p > 0)
    {
        (void)ac_ret_ld_rec(*p - 1);
    }
    ac_clobber_regs(p);
}

long double ac_ret_ld_rec(int n)
{
    int k __attribute__((cleanup(ac_ld_rec_clean))) = n;
    (void)k;
    return (long double)n * 2.5L + 0.125L;
}

struct ac_ld ac_ret_sld(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 310 + n;
    (void)k;
    struct ac_ld s = { (long double)n + 0.75L };
    return s;
}

__float128 ac_ret_f128_rec(int n);
static void ac_f128_rec_clean(int* p)
{
    ac_trace[ac_ntrace++] = *p;
    if (*p > 0)
    {
        (void)ac_ret_f128_rec(*p - 1);
    }
    ac_clobber_regs(p);
}

__float128 ac_ret_f128_rec(int n)
{
    int k __attribute__((cleanup(ac_f128_rec_clean))) = n;
    (void)k;
    return (__float128)n * (__float128)3.5 + (__float128)0.25;
}

struct ac_f128 ac_ret_sf128(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 320 + n;
    (void)k;
    struct ac_f128 s = { (__float128)n + (__float128)4.5 };
    return s;
}

float _Complex ac_ret_fc(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 330 + n;
    (void)k;
    return (float)(n + 1) + (float)(n + 2.5f) * 1.0fi;
}

double _Complex ac_ret_dc(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 340 + n;
    (void)k;
    return (double)(n + 3.25) + (double)(n + 4.75) * 1.0i;
}

struct ac_is ac_ret_is(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 350 + n;
    (void)k;
    struct ac_is s = { (long)n * 11 + 2, (double)n + 0.5 };
    return s;
}

struct ac_si ac_ret_si(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 360 + n;
    (void)k;
    struct ac_si s = { (double)n + 1.25, (long)n * 13 - 1 };
    return s;
}

struct ac_pi ac_ret_pi(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 370 + n;
    (void)k;
    struct ac_pi s = { .a = (long)n * 17 + 4 };
    return s;
}

struct ac_ps ac_ret_ps(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 380 + n;
    (void)k;
    struct ac_ps s = { .d = (double)n * 2.5 + 0.75 };
    return s;
}

struct ac_big_ldc ac_ret_big_ldc(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 390 + n;
    (void)k;
    struct ac_big_ldc s = { (long double)(n + 9) + (long double)(n + 12) * 1.0Li };
    return s;
}

struct ac_empty ac_ret_empty(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 400 + n;
    (void)k;
    struct ac_empty s = {};
    return s;
}

AcV4 ac_ret_v4(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 410 + n;
    (void)k;
    return (AcV4){ n + 10 };
}

AcV8i ac_ret_v8i(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 420 + n;
    (void)k;
    return (AcV8i){ n + 1, n + 2 };
}

AcV8d ac_ret_v8d(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 430 + n;
    (void)k;
    return (AcV8d){ (double)n + 6.5 };
}

AcV16 ac_ret_v16(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 440 + n;
    (void)k;
    return (AcV16){ n + 1, n + 2, n + 3, n + 4 };
}

static AcV32 ac_ret_v32(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 450 + n;
    (void)k;
    return (AcV32){ n + 1, n + 2, n + 3, n + 4, n + 5, n + 6, n + 7, n + 8 };
}

int ac_check_v32(int n)
{
    const AcV32 v32 = ac_ret_v32(n);
    return v32[0] + v32[4] * 100 + v32[7] * 10000;
}

static AcV64 ac_ret_v64(int n)
{
    int k __attribute__((cleanup(ac_clobber))) = 460 + n;
    (void)k;
    return (AcV64){ n + 1, n + 2, n + 3, n + 4, n + 5, n + 6, n + 7, n + 8,
                    n + 9, n + 10, n + 11, n + 12, n + 13, n + 14, n + 15, n + 16 };
}

int ac_check_v64(int n)
{
    const AcV64 v64 = ac_ret_v64(n);
    return v64[0] + v64[8] * 100 + v64[15] * 10000;
}

int ac_ret_var_cleanup(int n)
{
    int k __attribute__((cleanup(ac_clobber_var))) = 470 + n;
    (void)k;
    return n * 19 + 5;
}

static int ac_step(int x)
{
    ac_trace[ac_ntrace++] = 500 + x;
    return x + 1;
}

static void ac_mut_int(int* p)
{
    ac_trace[ac_ntrace++] = *p;
    *p = -999;
    ac_clobber_regs(p);
}

static void ac_mut_big(struct ac_big* p)
{
    ac_trace[ac_ntrace++] = (int)(p->a + p->b + p->c);
    p->a = -1;
    p->b = -2;
    p->c = -3;
}

int ac_for_init(int n)
{
    int outer __attribute__((cleanup(ac_note))) = 510;
    int sum = 0;
    const int lim = 10 + (n & 3);
    for (int i __attribute__((cleanup(ac_note))) = 10, j __attribute__((cleanup(ac_note))) = 20; i < lim; i++, j += 2)
    {
        int body __attribute__((cleanup(ac_note))) = 100 + i;
        if (i == 11)
        {
            continue;
        }
        if (i == 12)
        {
            break;
        }
        sum += body + j;
    }
    return sum + outer;
}

int ac_for_leading_attr(int n)
{
    int sum = 0;
    const int lim = n & 3;
    for (__attribute__((cleanup(ac_note))) int i = 0; i < lim; i = ac_step(i))
    {
        sum += i + 1;
    }
    return sum;
}

int ac_for_exit(int mode)
{
    int outer __attribute__((cleanup(ac_note))) = 520;
    int acc = 0;
    for (int z __attribute__((cleanup(ac_note))) = 521; 0; z++)
    {
        acc += z;
    }
    for (int u __attribute__((cleanup(ac_note))) = 0; u < 2; u++)
        acc += u + 1;
    for (int i __attribute__((cleanup(ac_note))) = 1; i < 4; i++)
    {
        int b __attribute__((cleanup(ac_note))) = 530 + i;
        if (mode == 1 && i == 2)
        {
            goto out;
        }
        if (mode == 2 && i == 2)
        {
            return acc + b + outer;
        }
        acc += b;
    }
out:
    return acc + outer;
}

int ac_for_nested_se(int mode)
{
    int acc = 0;
    for (int i __attribute__((cleanup(ac_note))) = 0; i < 4; i += ({
             int st __attribute__((cleanup(ac_note))) = 600 + i;
             st - 599 - i;
         }))
    {
        int b __attribute__((cleanup(ac_note))) = 610 + i;
        acc += ({
            int se __attribute__((cleanup(ac_note))) = 620 + i;
            if (mode == 1 && i == 1)
            {
                continue;
            }
            if (mode == 2 && i == 1)
            {
                break;
            }
            if (mode == 3 && i == 1)
            {
                return acc + b + se;
            }
            se + b;
        });
    }
    return acc;
}

int ac_se_values(int n)
{
    int a = ({
        int x __attribute__((cleanup(ac_mut_int))) = 700 + (n & 7);
        x;
    });
    double d = ({
        int k __attribute__((cleanup(ac_clobber))) = 710;
        (void)k;
        (double)(n & 7) + 2.5;
    });
    struct ac_big bg = ({
        struct ac_big s __attribute__((cleanup(ac_mut_big))) = { 10 + (n & 7), 20, 30 };
        s;
    });
    int nested = ({
        int o __attribute__((cleanup(ac_note))) = 720;
        int iv = ({
            int in __attribute__((cleanup(ac_note))) = 721;
            int vla[(n & 3) + 2];
            vla[0] = in + o;
            vla[0];
        });
        iv + 1;
    });
    return a + (int)(d * 10.0) + (int)(bg.a + bg.b + bg.c) + nested;
}

int ac_se_jumps(int mode)
{
    int outer __attribute__((cleanup(ac_note))) = 800;
    int sum = 0;
    for (int i = 0; i < 3; i++)
    {
        int lp __attribute__((cleanup(ac_note))) = 810 + i;
        sum += ({
            int se __attribute__((cleanup(ac_note))) = 820 + i;
            if (mode == 1 && i == 1)
            {
                goto inner;
            }
            if (mode == 2 && i == 1)
            {
                goto leave;
            }
            if (mode == 3 && i == 1)
            {
                return sum + lp + se + outer;
            }
            se += 5;
        inner:
            se + lp;
        });
    }
leave:
    return sum + outer;
}

int ac_computed_goto(int k)
{
    int outer __attribute__((cleanup(ac_note))) = 900;
    int r = 0;
    {
        int x __attribute__((cleanup(ac_note))) = 901;
        void* t[2] = { &&a, &&b };
        goto *t[k & 1];
    a:
        r = x + 10;
        goto done;
    b:
        r = x + 20;
    done:
        (void)x;
    }
    return r + outer;
}
