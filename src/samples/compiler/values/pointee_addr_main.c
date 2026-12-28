// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

typedef struct PaInner PaInner;
struct PaInner
{
    int x;
    int y;
};

typedef struct PaNode PaNode;
struct PaNode
{
    int a;
    int b;
    PaInner inner;
    int arr[4];
};

int* pa_reg_arrow(PaNode* p);
int* pa_reg_index(int* p, int i);
int* pa_reg_paren_arrow(PaNode* p);
int* pa_reg_paren_index(int* p, int i);
int* pa_reg_dbl_paren_arrow(PaNode* p);
int* pa_reg_dbl_paren_index(int* p, int i);
int* pa_reg_deref(int* p);
int pa_stack_bare(int* p, int* alt);
int pa_stack_paren(int* p, int* alt);
int pa_stack_dbl_paren(int* p, int* alt);
int* pa_stack_outer_sub1(int* p);
int* pa_stack_outer_sub2(int* p);
int* pa_stack_inner_amp(int* p);
int pa_stack_later_amp(PaNode* p, PaNode* alt);
int pa_stack_typeof_cast(int* p, int* alt);
int pa_pointee_forms(PaNode* p, int q[4], int idx);
int pa_true_addr_forms(int* p, int* alt1, int* alt2, int* alt3);
int pa_struct_local(int seed);
int pa_shadowing(PaNode* p, int* alt_arr, int seed);
int pa_local_arrays(int i, int j);
int pa_ptr_to_array_param(int (*pa)[3], int i, int j);
int pa_ptr_to_array_local_and_slot5(int s0, int s1, int s2, int s3, int (*src)[3], int (*alt)[3], int i, int j);
int pa_overflow_exact64(PaNode* p);
int pa_overflow_63_plus_p(PaNode* p, PaNode* alt);
int pa_overflow_65_plus_q(PaNode* p, PaNode* q, PaNode* alt);
int pa_word_extension(int x);
int pa_word_generic(int x, int y);
double pa_word_real(double d);
int pa_word_pointer(int* p, int* alt);

void pa_add_int(int* p, int d)
{
    *p += d;
}

void pa_rebind_intp(int** pp, int* alt)
{
    *pp = alt;
}

void pa_rebind_voidp(void** pp, void* alt)
{
    *pp = alt;
}

int pa_peek_ptr(int** pp, int idx)
{
    return (**pp != 0) ? idx : 0;
}

void pa_rebind_rowp(int (**ppa)[3], int (*alt)[3])
{
    *ppa = alt;
}

void pa_rebind_nodep(PaNode** pp, PaNode* alt)
{
    *pp = alt;
}

int main(void)
{
    PaNode n1 = { 10, 20, { 30, 40 }, { 50, 60, 70, 80 } };
    PaNode n2 = { 101, 202, { 303, 404 }, { 505, 606, 707, 808 } };
    int arr[4] = { 11, 22, 33, 44 };
    int a1[2] = { 7, 8 };
    int a2[2] = { 17, 18 };
    int a3[2] = { 27, 28 };
    int a4[2] = { 37, 38 };

    printf("min: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
           *pa_reg_arrow(&n1),
           *pa_reg_index(arr, 2),
           *pa_reg_paren_arrow(&n1),
           *pa_reg_paren_index(arr, 3),
           *pa_reg_dbl_paren_arrow(&n1),
           *pa_reg_dbl_paren_index(arr, 1),
           *pa_reg_deref(arr),
           pa_stack_bare(a1, a2),
           pa_stack_paren(a1, a3),
           pa_stack_dbl_paren(a1, a4),
           *pa_stack_outer_sub1(a1),
           *pa_stack_outer_sub2(a2),
           *pa_stack_inner_amp(a1),
           pa_stack_later_amp(&n1, &n2),
           pa_stack_typeof_cast(a1, a3));

    printf("pointee: %d %d %d %d\n",
           pa_pointee_forms(&n1, arr, 2),
           n1.a,
           n1.inner.y,
           arr[2]);

    printf("true_addr: %d %d %d %d\n",
           pa_true_addr_forms(a1, a2, a3, a4),
           a1[0],
           a2[0],
           a3[0]);

    printf("struct: %d %d\n", pa_struct_local(5), pa_struct_local(-11));

    int sh_arr[4] = { 3, 6, 9, 12 };
    printf("shadow: %d %d %d\n", pa_shadowing(&n1, sh_arr, 13), n1.a, sh_arr[1]);

    printf("arrays: %d %d\n", pa_local_arrays(1, 2), pa_local_arrays(0, 1));

    int m1[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
    int m2[2][3] = { { 70, 80, 90 }, { 100, 110, 120 } };
    printf("pa_param: %d %d %d\n", pa_ptr_to_array_param(m1, 1, 2), m1[0][2], m1[1][2]);
    printf("pa_local: %d %d %d\n",
           pa_ptr_to_array_local_and_slot5(1, 2, 3, 4, m1, m2, 1, 1),
           m1[1][1],
           m2[1][1]);

    PaNode o1 = { 10, 20, { 30, 40 }, { 50, 60, 70, 80 } };
    PaNode o2 = { 91, 92, { 93, 94 }, { 95, 96, 97, 98 } };
    printf("ovf: %d %d %d %d %d\n",
           pa_overflow_exact64(&o1),
           pa_overflow_63_plus_p(&o1, &o2),
           pa_overflow_65_plus_q(&o1, &o1, &o2),
           o1.a,
           o1.b);
    printf("words: %d %d %g %d\n", pa_word_extension(1), pa_word_generic(5, 6), pa_word_real(0.5), pa_word_pointer(a1, a2));
    return 0;
}
