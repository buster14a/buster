// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of empty_asm.c (#5856); the values suite builds this with clang.
#include "empty_asm.h"
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

typedef struct EaBits EaBits;
struct EaBits
{
    unsigned a : 3;
    int b : 5;
    unsigned long long c : 40;
    _Bool d : 1;
    signed char e : 4;
};

extern int ea_calls;
extern void ea_matrix(void);
extern void ea_issue(int*);
extern void ea_crossed(int, int, double, double, int*, double*);
extern void ea_evaluation(int*);
extern void ea_bits(EaBits*, long*);
extern int ea_idioms(int, char*, int*);
extern int ea_register_variables(int);
extern int ea_plain_after_register(int);
extern int ea_atomic(int);
extern void ea_volatile(int);

static volatile sig_atomic_t faults;

// The first access to a closed page counts and opens every page.
static void on_fault(int sig)
{
    (void)sig;
    faults += 1;
    if (faults > 1 || mprotect(&ea_pages, sizeof(ea_pages), PROT_READ | PROT_WRITE) != 0)
    {
        _exit(3);
    }
}

void ea_log(const char* name, const void* value, size_t size)
{
    unsigned char bytes[32];
    memcpy(bytes, value, size);
    printf("%s ", name);
    for (size_t i = size; i > 0; i -= 1)
    {
        printf("%02x", bytes[i - 1]);
    }
    printf("\n");
}

static void print_ints(const char* name, const int* values, int count)
{
    printf("%s", name);
    for (int i = 0; i < count; i += 1)
    {
        printf(" %d", values[i]);
    }
    printf("\n");
}

int main(void)
{
    int out[9] = { 0 };
    long bits[7] = { 0 };
    double fout[2] = { 0 };
    char text[8] = "abcdefg";
    EaBits s = { 0 };
    ea_matrix();
    printf("calls %d\n", ea_calls);
    ea_issue(out);
    print_ints("issue", out, 4);
    ea_crossed(1, 2, 1.5, 2.5, out, fout);
    print_ints("crossed", out, 8);
    printf("crossed %g %g\n", fout[0], fout[1]);
    ea_evaluation(out);
    print_ints("evaluation", out, 9);
    ea_bits(&s, bits);
    printf("bits %ld %ld %lx %ld %ld %lx %ld\n", bits[0], bits[1], (unsigned long)bits[2], bits[3], bits[4], (unsigned long)bits[5], bits[6]);
    ea_idioms(9, text, out);
    print_ints("idioms", out, 8);
    printf("text %s\n", text);
    printf("volatile");
    signal(SIGSEGV, on_fault);
    for (int which = 0; which < 7; which += 1)
    {
        faults = 0;
        if (mprotect(&ea_pages, sizeof(ea_pages), PROT_NONE) != 0)
        {
            return 2;
        }
        ea_volatile(which);
        printf(" %d", (int)faults);
    }
    if (mprotect(&ea_pages, sizeof(ea_pages), PROT_READ | PROT_WRITE) != 0)
    {
        return 2;
    }
    printf(" %d\n", ea_pages.i);
    printf("register %d plain %d atomic %d\n", ea_register_variables(4), ea_plain_after_register(5), ea_atomic(6));
    return 0;
}
