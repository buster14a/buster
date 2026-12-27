// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of wide.c; the values suite builds this with clang. Addresses are formed from a base that is never
// dereferenced. The loads and the store use one mapped page each, placed where the wide displacement lands.
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
typedef struct { int a, b, c; } S12;
typedef struct { long a, b; int c, d; } S24;
typedef struct { char bytes[1 << 20]; } Big;
int* wide_gp;
int wide_g[4];
#define D(f, T) long f(T*);
#define V(f) long f(void);
#define R(f) long f(int (*)[1024]);
D(i_max, int) D(i_2g, int) D(i_4g, int) D(i_last, int) D(i_neg_min, int) D(i_neg_past, int) D(i_char, char)
D(s12_fit, S12) D(s12_past, S12) D(s12_neg, S12) D(s24_fit, S24) D(s24_past, S24) D(s24_member_a, S24)
D(s24_member_d, S24) D(s24_member_neg, S24) D(s24_arrow, S24) D(big_fit, Big) D(big_2g, Big) D(big_neg, Big)
R(row_fit) R(row_2g) R(row_inner) R(row_inner_past) D(add_fit, int) D(add_2g, int) D(add_4g, int)
D(add_neg, int) D(add_commuted, int) D(sub_fit, int) D(sub_2g, int) D(sub_neg, int) D(sub_4g, int)
D(add_unsigned, int) D(add_unsigned_m1, char) D(add_s24, S24) D(add_big, Big) D(addeq_2g, int) D(addeq_4g, int)
D(subeq_2g, int) D(subeq_fit, int) D(local_slot, int) D(local_slot_member, S24) D(fast_index, int)
D(fast_member, S24) D(fast_add, int)
V(global_ptr) V(addeq_global) V(subeq_global) V(global_ptr_neg) V(global_arr) V(stack_arr) V(stack_arr_neg) V(stack_rows)
long i_ptrdiff(const int*);
int load_last(const int*);
int load_g(void);
int load_member(const S24*);
void store_last(int*, int);
#define P(f, arg) printf("%-18s %ld\n", #f, f(arg))
// A page mapped where `base + disp` lands; returns the base (or 0 when the page cannot be placed there).
static char* wide_page_base(uintptr_t at, long disp)
{
    char* result = 0;
    void* const pg = mmap((void*)(at & ~(uintptr_t)4095), 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (pg != MAP_FAILED) result = (char*)(at - (uintptr_t)disp);
    return result;
}
int main(void)
{
    char* const base = (char*)(uintptr_t)0x400000000000u;
    wide_gp = (int*)base;
    P(i_max, (int*)base); P(i_2g, (int*)base); P(i_4g, (int*)base); P(i_last, (int*)base); P(i_neg_min, (int*)base);
    P(i_neg_past, (int*)base); P(i_ptrdiff, (const int*)base); P(i_char, base); P(s12_fit, (S12*)base);
    P(s12_past, (S12*)base); P(s12_neg, (S12*)base); P(s24_fit, (S24*)base); P(s24_past, (S24*)base);
    P(s24_member_a, (S24*)base); P(s24_member_d, (S24*)base); P(s24_member_neg, (S24*)base); P(s24_arrow, (S24*)base);
    P(big_fit, (Big*)base); P(big_2g, (Big*)base); P(big_neg, (Big*)base); P(row_fit, (int (*)[1024])base); P(row_2g, (int (*)[1024])base);
    P(row_inner, (int (*)[1024])base); P(row_inner_past, (int (*)[1024])base); P(add_fit, (int*)base); P(add_2g, (int*)base);
    P(add_4g, (int*)base); P(add_neg, (int*)base); P(add_commuted, (int*)base); P(sub_fit, (int*)base);
    P(sub_2g, (int*)base); P(sub_neg, (int*)base); P(sub_4g, (int*)base); P(add_unsigned, (int*)base);
    P(add_unsigned_m1, base); P(add_s24, (S24*)base); P(add_big, (Big*)base); P(addeq_2g, (int*)base);
    P(addeq_4g, (int*)base); P(subeq_2g, (int*)base); P(subeq_fit, (int*)base); P(local_slot, (int*)base);
    P(local_slot_member, (S24*)base); P(fast_index, (int*)base); P(fast_member, (S24*)base); P(fast_add, (int*)base);
    P(global_ptr, ); P(addeq_global, ); P(subeq_global, ); P(global_ptr_neg, ); P(global_arr, ); P(stack_arr, ); P(stack_arr_neg, ); P(stack_rows, );
    const uintptr_t at = (uintptr_t)0x500000000800u;
    char* const lp = wide_page_base(at, 4L * 1073741823);
    if (lp != 0)
    {
        *(int*)at = 0x51f1;
        printf("load_last          %#x\n", load_last((const int*)lp));
        store_last((int*)lp, 0x7e57);
        printf("store_last         %#x\n", *(int*)at);
        char* const mp = (char*)(at - (uintptr_t)(24L * 89478485 + 20));
        *(int*)at = 0x3e3b;
        printf("load_member        %#x\n", load_member((const S24*)mp));
    }
    const uintptr_t gat = (uintptr_t)wide_g + ((uintptr_t)1 << 31);
    if (wide_page_base(gat, 0) != 0)
    {
        *(int*)gat = 0x9a9a;
        printf("load_g             %#x\n", load_g());
    }
    return 0;
}
