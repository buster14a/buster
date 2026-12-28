// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what vla_scope.c computes; the values suite builds this with clang.
int printf(const char* format, ...);

struct VsFive
{
    long x[5];
};

extern long vs_far;
long vs_fill(int n);
int vs_loops(int n);
int vs_gotos(int n);
int vs_pair(void);
int vs_computed(int n);
int vs_return(int n);
double vs_double(int n);
struct VsFive vs_struct(int n);
int vs_depth(int n, int k);
int vs_values(int n);
int vs_arguments(char* out, int n);
int vs_conditions(int n);
int vs_switch(int n);
int vs_clause(int n);
int vs_unbraced(int n);
int vs_inlined(int n);
int vs_cleanup(int n);
int vs_call_count(void);
int vs_siblings(int n);
int vs_many(int n);
int vs_live(int n, void* v);

int main(void)
{
    int z[60];
    char text[100];
    for (int i = 0; i < 60; i++)
    {
        z[i] = i * 3;
    }
    printf("fill %ld %ld\n", vs_fill(100), vs_fill(1));
    printf("loops %d\n", vs_loops(9));
    printf("gotos %d %d %d\n", vs_gotos(5), vs_pair(), vs_computed(4));
    printf("return %d %f %f %ld\n", vs_return(1), vs_double(9), vs_double(2), vs_struct(3).x[2]);
    printf("depth %d\n", vs_depth(100, 50));
    printf("values %d %d\n", vs_values(8), vs_conditions(3));
    printf("arguments %d %s\n", vs_arguments(text, 12), text);
    printf("switch %d %d %d\n", vs_switch(4), vs_clause(5), vs_unbraced(6000));
    printf("inlined %d\n", vs_inlined(6));
    const int left = vs_cleanup(6);
    printf("cleanup %d %d\n", left, vs_call_count());
    printf("siblings %d %d\n", vs_siblings(1), vs_siblings(6));
    printf("many %d\n", vs_many(40));
    printf("live %d\n", vs_live(4, z));
    printf("released %d\n", vs_far < 100000);
    return 0;
}
