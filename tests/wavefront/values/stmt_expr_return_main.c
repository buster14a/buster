// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls the functions of stmt_expr_return.c and prints what they return; the values suite builds this with clang.
#include <stdio.h>

typedef struct
{
    int a;
    int b;
} P;
typedef struct
{
    long a[4];
} B;

int sr_trace;

int sr_try(int x);
int sr_try_nested(int x);
int sr_statement(int x);
int sr_always(int x);
int sr_kinds(int x);
void sr_void(int x);
_Bool sr_bool(int x);
signed char sr_char(int x);
long sr_long(int x);
float sr_float(int x);
double sr_double(int x);
long double sr_long_double(int x);
const char* sr_pointer(int x);
P sr_pair(int x);
B sr_big(int x);

static const long canaries[5] = {0x1357, 0x2468, 0x369c, 0x48c0, 0x5af0};

// Calls FUNCTION with the canaries in the callee-saved registers but rbp, and says if one of them comes back changed.
__attribute__((noinline)) static int checked(int (*function)(int), int x)
{
    long after[5] = {0};
    long result = 0;
    register long rdi __asm__("rdi") = x;
    register const long* r9 __asm__("r9") = canaries;
    register int (*r10)(int) __asm__("r10") = function;
    register long* r11 __asm__("r11") = after;
    __asm__ volatile("pushq %%rbx\n\tpushq %%r12\n\tpushq %%r13\n\tpushq %%r14\n\tpushq %%r15\n\tpushq %%r11\n\t"
                     "movq 0(%%r9), %%rbx\n\tmovq 8(%%r9), %%r12\n\tmovq 16(%%r9), %%r13\n\tmovq 24(%%r9), %%r14\n\tmovq 32(%%r9), %%r15\n\t"
                     "callq *%%r10\n\t"
                     "popq %%r11\n\t"
                     "movq %%rbx, 0(%%r11)\n\tmovq %%r12, 8(%%r11)\n\tmovq %%r13, 16(%%r11)\n\tmovq %%r14, 24(%%r11)\n\tmovq %%r15, 32(%%r11)\n\t"
                     "popq %%r15\n\tpopq %%r14\n\tpopq %%r13\n\tpopq %%r12\n\tpopq %%rbx\n\t"
                     : "=a"(result), "+r"(rdi), "+r"(r9), "+r"(r10), "+r"(r11)
                     :
                     : "rdx", "rcx", "rsi", "r8", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "cc", "memory");
    for (int i = 0; i < 5; i += 1)
    {
        if (after[i] != canaries[i])
        {
            printf("callee-saved register %d changed for %d\n", i, x);
        }
    }
    return (int)result;
}

int main(void)
{
    static int (*const functions[])(int) = {sr_try, sr_try_nested, sr_statement, sr_always, sr_kinds};
    for (int f = 0; f < 5; f += 1)
    {
        for (int x = -2; x < 34; x += 1)
        {
            printf("%d%s", checked(functions[f], x), x == 33 ? "\n" : " ");
        }
    }
    for (int x = 0; x < 3; x += 1)
    {
        sr_void(x);
        const P p = sr_pair(x);
        const B b = sr_big(x);
        printf("%d %d %d %d %ld %g %g %Lg %s %d %d %ld %ld\n", x, sr_trace, sr_bool(x * 4), sr_char(x * 60), sr_long(-x), (double)sr_float(x),
               sr_double(x), sr_long_double(x), sr_pointer(x), p.a, p.b, b.a[0], b.a[1]);
    }
    return 0;
}
