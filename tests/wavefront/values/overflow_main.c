// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#define _GNU_SOURCE
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <sys/mman.h>
#include <ucontext.h>

typedef unsigned long Function(long x, long y);
extern Function* const overflow_functions[];
extern const int overflow_count;
extern int overflow_types[3];
struct bits
{
    int a : 7;
    unsigned b : 20;
    _Bool c;
};
int overflow_once(struct bits* s, int* array);
int overflow_volatile(int a, volatile int* p);
int overflow_volatile_local(int a);

static int* page;
static volatile sig_atomic_t stores;

// Each access to the page faults: it is counted, and made with the page open for that one instruction.
static void on_signal(int number, siginfo_t* info, void* context)
{
    greg_t* const flags = &((ucontext_t*)context)->uc_mcontext.gregs[REG_EFL];
    (void)info;
    if (number == SIGSEGV)
    {
        stores += 1;
        mprotect(page, 4096, PROT_READ | PROT_WRITE);
        *flags |= 0x100;
    }
    else
    {
        mprotect(page, 4096, PROT_NONE);
        *flags &= ~(greg_t)0x100;
    }
}

static void count_volatile(void)
{
    struct sigaction action = { .sa_sigaction = on_signal, .sa_flags = SA_SIGINFO };
    page = mmap(0, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    sigaction(SIGSEGV, &action, 0);
    sigaction(SIGTRAP, &action, 0);
    const int small = overflow_volatile(7, page + 3);
    const int large = overflow_volatile(7000, page + 5);
    const int accesses = stores;
    mprotect(page, 4096, PROT_READ);
    printf("volatile %d %d %d %d %d, %d %d\n", small, large, accesses, page[3], page[5], overflow_volatile_local(5), overflow_volatile_local(20000));
}

int main(void)
{
    static const long edges[] = {
        0, 1, -1, 2, -2, 5, -5, 127, 128, -128, -129, 255, 256, 32767, 32768, -32768, 65535, 65536, 46341, 65537, INT_MAX, INT_MIN, UINT_MAX,
        4294967296, 3037000500, -3037000500, 6148914691236517205, LONG_MAX, LONG_MAX - 1, LONG_MIN, LONG_MIN + 1, 0x7fffffff80000000,
    };
    const int count = (int)(sizeof(edges) / sizeof(edges[0]));
    for (int f = 0; f < overflow_count; f += 1)
    {
        unsigned long h = 0;
        for (int i = 0; i < count; i += 1)
        {
            for (int k = 0; k < count; k += 1)
            {
                h = h * 1000003 + overflow_functions[f](edges[i], edges[k]);
            }
        }
        printf("%d %lx\n", f, h);
    }
    int array[4] = { 0, 0, INT_MAX, 9 };
    struct bits s = { -64, 1048575, 1 };
    for (int k = 0; k < 2; k += 1)
    {
        const int r = overflow_once(&s, array);
        printf("%d %d %d %d %d\n", r, array[0], array[1], array[2], array[3]);
        array[2] = 3;
    }
    count_volatile();
    printf("%d %d %d\n", overflow_types[0], overflow_types[1], overflow_types[2]);
    return 0;
}
