// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for function_step.c (#6169).
#include <stdio.h>

typedef int (*FsFn)(int);
struct Member
{
    char c;
    FsFn f;
};

int fs_int(int);
int fs_other(int);
long fs_name(long);
long fs_name_of_double(long);
long fs_name_by_int(int);
long fs_name_second(long);
long fs_name_back(long);
long fs_pointer(FsFn, long);
long fs_pointer_by_char(FsFn, signed char);
long fs_pointer_by_constant(FsFn);
long fs_star(FsFn, long);
long fs_member(const struct Member*, long);
long fs_conditional(int, FsFn, FsFn, long);
long fs_conditional_null(int, FsFn, long);
long fs_conditional_names(int, long);
long fs_added(FsFn, long);
long fs_taken(FsFn, long);
long fs_counted(FsFn);
long fs_distance(FsFn, FsFn);
long fs_table(FsFn*, long);
long fs_sizes(FsFn);

int main(void)
{
    static const long steps[] = { 0, 1, 7, -5, 4097 };
    static FsFn table[8 + 4098]; // an ordinary array, where every step from element 8 stays inside
    const struct Member member = { 1, fs_other };
    for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i += 1)
    {
        const long k = steps[i];
        printf("step %ld: names %ld %ld %ld %ld %ld, pointers %ld %ld %ld %ld, conditionals %ld %ld %ld %ld, changed %ld %ld, table %ld\n", k, fs_name(k),
               fs_name_of_double(k), fs_name_by_int((int)k), fs_name_second(k), fs_name_back(k), fs_pointer(fs_int, k), fs_pointer_by_char(fs_int, (signed char)k),
               fs_star(fs_int, k), fs_member(&member, k), fs_conditional(0, fs_int, fs_other, k), fs_conditional(1, fs_int, fs_other, k),
               fs_conditional_null(1, fs_int, k), fs_conditional_names(0, k), fs_added(fs_int, k), fs_taken(fs_int, k), fs_table(table + 8, k));
        printf("distance %ld\n", fs_distance((FsFn)((char*)fs_int + k), fs_int));
    }
    printf("constant %ld, counted %ld, sizes %ld\n", fs_pointer_by_constant(fs_int), fs_counted(fs_int), fs_sizes(fs_int));
    return 0;
}
