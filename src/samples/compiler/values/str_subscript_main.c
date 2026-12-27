// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of str_subscript.c; the values suite builds this with clang.

#include <stdio.h>

extern int ss_counter[];
extern int ss_seven[];
extern int ss_abc;
extern int ss_wide;
extern int ss_xstr;
extern int ss_xstr_long;
extern int ss_concat;
extern int ss_nul;
extern int ss_empty_nul;
extern int ss_signed;
extern int ss_octal;
extern int ss_escape;
extern int ss_const_index;
extern int ss_arith;
extern int ss_u16;
extern int ss_u16_hi;
extern int ss_u16_lo;
extern int ss_u32;
extern int ss_wide_utf8;
extern int ss_u8;
extern char ss_chars[];
extern long ss_long;
extern double ss_double;
extern unsigned char ss_uchar;
extern int ss_list[];
struct ss_pair { int k; char c; };
extern struct ss_pair ss_pairs[];
extern int ss_enum;
extern int ss_sized_count;
int ss_case(int c);
int ss_static_local(void);
int ss_runtime(int i);
extern int ss_form[];
extern long ss_form_long[5];
extern char ss_form_char;
extern _Bool ss_form_bool;
extern struct { int f : 5; unsigned char c[2]; } ss_form_bits;
extern double ss_form_double[17];
extern float ss_form_float[2];
extern long double ss_form_ldouble;
extern _Complex double ss_form_complex;
extern struct { float x; int n; double y; } ss_form_struct[2];
extern int ss_form_from_double;
extern double ss_form_addr[9];
extern double ss_form_typed[30];
extern long ss_form_typed_long[14];
extern int ss_form_enum[5];
extern int ss_form_index[];
extern unsigned long ss_form_sizes[5];
int ss_form_case(int c);
unsigned long ss_form_local(void);

int main(void)
{
    printf("counter %d\n", ss_counter[0]);
    printf("seven %d\n", ss_seven[0]);
    printf("abc %d\n", ss_abc);
    printf("wide %d\n", ss_wide);
    printf("xstr %d\n", ss_xstr);
    printf("xstr_long %d\n", ss_xstr_long);
    printf("concat %d\n", ss_concat);
    printf("nul %d\n", ss_nul);
    printf("empty_nul %d\n", ss_empty_nul);
    printf("signed %d\n", ss_signed);
    printf("octal %d\n", ss_octal);
    printf("escape %d\n", ss_escape);
    printf("const_index %d\n", ss_const_index);
    printf("arith %d\n", ss_arith);
    printf("u16 %d\n", ss_u16);
    printf("u16_hi %d\n", ss_u16_hi);
    printf("u16_lo %d\n", ss_u16_lo);
    printf("u32 %d\n", ss_u32);
    printf("wide_utf8 %d\n", ss_wide_utf8);
    printf("u8 %d\n", ss_u8);
    printf("chars %d %d %d\n", ss_chars[0], ss_chars[1], ss_chars[2]);
    printf("long %ld\n", ss_long);
    printf("double %g\n", ss_double);
    printf("uchar %d\n", ss_uchar);
    printf("list %d %d %d %d %d\n", ss_list[0], ss_list[1], ss_list[2], ss_list[3], ss_list[4]);
    printf("pairs %d %d %d %d\n", ss_pairs[0].k, ss_pairs[0].c, ss_pairs[1].k, ss_pairs[1].c);
    printf("enum %d\n", ss_enum);
    printf("sized %d\n", ss_sized_count);
    printf("case %d %d %d\n", ss_case('x'), ss_case('z'), ss_case('q'));
    printf("static_local %d\n", ss_static_local());
    printf("runtime %d %d\n", ss_runtime(0), ss_runtime(7));
    for (unsigned long i = 0; i < ss_form_sizes[0] / sizeof(int); i += 1)
    {
        printf("form %lu %d\n", i, ss_form[i]);
    }
    for (int i = 0; i < 5; i += 1)
    {
        printf("form_long %ld enum %d size %lu\n", ss_form_long[i], ss_form_enum[i], ss_form_sizes[i]);
    }
    for (int i = 0; i < 17; i += 1)
    {
        printf("form_double %d %g\n", i, ss_form_double[i]);
    }
    for (int i = 0; i < 9; i += 1)
    {
        printf("form_addr %d %g\n", i, ss_form_addr[i]);
    }
    for (int i = 0; i < 30; i += 1)
    {
        printf("form_typed %d %.17g\n", i, ss_form_typed[i]);
    }
    for (int i = 0; i < 14; i += 1)
    {
        printf("form_typed_long %d %ld\n", i, ss_form_typed_long[i]);
    }
    for (unsigned long i = 0; i < ss_form_sizes[1] / sizeof(int); i += 1)
    {
        printf("form_index %d\n", ss_form_index[i]);
    }
    printf("form scalars %d %d %d %d %d\n", ss_form_char, ss_form_bool, ss_form_bits.f, ss_form_bits.c[0], ss_form_bits.c[1]);
    printf("form floats %g %g %Lg %g %g\n", ss_form_float[0], ss_form_float[1], ss_form_ldouble, __real__ ss_form_complex,
           __imag__ ss_form_complex);
    printf("form struct %g %d %g %g %d %g\n", ss_form_struct[0].x, ss_form_struct[0].n, ss_form_struct[0].y, ss_form_struct[1].x,
           ss_form_struct[1].n, ss_form_struct[1].y);
    printf("form from double %d\n", ss_form_from_double);
    printf("form case %d %d %d %d\n", ss_form_case('c'), ss_form_case('b'), ss_form_case('a'), ss_form_case(0));
    printf("form local %lu\n", ss_form_local());
    return 0;
}
