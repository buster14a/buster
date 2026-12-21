// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for addr_const.c (#5577): prints every initializer's offset from its object, or its value, so check.sh
// compares them with clang's.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct AcIn
{
    short x;
    int y[3];
};

struct AcS
{
    int a;
    char b[6];
    double c;
    struct AcIn in;
    struct AcIn ins[2];
};

typedef int (*AcFn)(int);

struct AcOp
{
    const char* name;
    AcFn f;
    int* p;
    long off;
};

struct AcSelf
{
    int a;
    struct
    {
        const char* s;
        int n;
    } nf[3][2];
    const void* self;
};

extern int ac_arr[10];
extern int ac_mat[3][4];
extern struct AcS ac_gs;
extern struct AcS ac_gsa[3];
extern char* ac_p_cast;
extern char* ac_p_cast2;
extern unsigned char* ac_p_cast3;
extern uintptr_t ac_a_int;
extern long ac_a_long;
extern ptrdiff_t ac_diff;
extern long ac_diff2;
extern _Bool ac_b_float;
extern _Bool ac_b_ptr;
extern _Bool ac_b_ptr2;
extern int ac_i_cmp;
extern int ac_i_not;
extern struct AcOp ac_ops[3];
extern int* ac_pm;
extern int* ac_pm2;
extern int (*ac_prow)[4];
extern int (*ac_prow2)[4];
extern char* ac_pe;
extern struct AcIn* ac_pin;
extern short* ac_psx;
extern int* ac_py;
extern void* ac_vp;
extern char* ac_vp2;
extern long ac_neg;
extern int ac_cmp_lt;
extern int ac_cmp_ge;
extern int ac_land;
extern int ac_lor;
extern int ac_tern;
extern int* ac_ptern;
extern char* ac_pp;
extern int* ac_deref;
extern uintptr_t ac_up;
extern _Bool ac_bf;
extern int ac_i_ne;
extern long ac_off2;
extern long ac_null_off;
extern int* ac_lazy_t1;
extern int* ac_lazy_t2;
extern int ac_lazy_t3;
extern long ac_lazy_s1;
extern long ac_lazy_s2;
extern long ac_lazy_s3;
extern int* ac_lazy_t4;
int ac_call(int i, int x);
long ac_static(int i);
extern const struct AcSelf ac_self;
long ac_self_local(int i);

static long ac_bytes(const void* p, const void* base)
{
    return (long)((const char*)p - (const char*)base);
}

int main(void)
{
    printf("cast %ld %ld %ld\n", ac_bytes(ac_p_cast, &ac_gs), ac_bytes(ac_p_cast2, ac_arr), ac_bytes(ac_p_cast3, ac_arr));
    printf("int %ld %ld\n", (long)(ac_a_int - (uintptr_t)ac_arr), ac_a_long - (long)ac_arr);
    printf("diff %ld %ld %ld %ld %ld\n", (long)ac_diff, ac_diff2, ac_neg, ac_off2, ac_null_off);
    printf("bool %d %d %d %d %d %d\n", ac_b_float, ac_b_ptr, ac_b_ptr2, ac_bf, ac_i_cmp, ac_i_not);
    printf("cmp %d %d %d %d %d %d\n", ac_cmp_lt, ac_cmp_ge, ac_land, ac_lor, ac_tern, ac_i_ne);
    for (int i = 0; i < 3; i += 1)
    {
        printf("op %s %ld %ld\n", ac_ops[i].name, (long)(ac_ops[i].p - ac_arr), ac_ops[i].off);
    }
    printf("call %d %d\n", ac_call(0, 10), ac_call(1, 10));
    printf("mat %ld %ld %ld %ld\n", (long)(ac_pm - &ac_mat[0][0]), (long)(ac_pm2 - &ac_mat[0][0]), (long)((int*)ac_prow - &ac_mat[0][0]),
           (long)((int*)ac_prow2 - &ac_mat[0][0]));
    printf("member %ld %ld %ld %ld\n", ac_bytes(ac_pe, &ac_gs), ac_bytes(ac_pin, ac_gsa), ac_bytes(ac_psx, ac_gsa), ac_bytes(ac_py, ac_gsa));
    printf("void %ld %ld\n", ac_bytes(ac_vp, &ac_gs), ac_bytes(ac_vp2, ac_arr));
    printf("misc %ld %ld %ld %ld\n", (long)(ac_ptern - ac_arr), ac_bytes(ac_pp, ac_arr), (long)(ac_deref - ac_arr), (long)(ac_up - (uintptr_t)ac_arr));
    printf("static %ld %ld %ld %ld %ld\n", ac_static(0), ac_static(1), ac_static(2), ac_static(3), ac_static(4));
    printf("lazy %ld %ld %d %ld %ld %ld %ld\n", (long)(ac_lazy_t1 - ac_arr), (long)(ac_lazy_t2 - ac_arr), ac_lazy_t3, ac_lazy_s1, ac_lazy_s2,
           ac_lazy_s3, (long)(ac_lazy_t4 - ac_arr));
    printf("self %ld %ld %ld\n", ac_bytes(ac_self.self, &ac_self), ac_self_local(0), ac_self_local(1));
    return 0;
}
