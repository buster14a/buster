// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs each function of volatile_unused.c with the objects on closed pages and prints every access to them, in order (#6230); the values suite
// builds this with clang. An access faults; the handler notes the object, opens the pages and has the CPU trap behind that instruction, and
// the trap closes them.
#define _GNU_SOURCE
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
#include "volatile_unused.h"

#define PAGE __attribute__((section("vu_pages"), aligned(16)))
__attribute__((section("vu_pages"), aligned(4096))) char vu_first[16] = { 1 };
PAGE volatile int v = 1;
PAGE volatile char c = 1;
PAGE volatile unsigned short h = 1;
PAGE volatile long l = 1;
PAGE volatile _Bool b = 1;
PAGE volatile enum Small e = SMALL_B;
PAGE volatile float f = 1;
PAGE volatile double d = 1;
PAGE volatile long double ld = 1;
PAGE volatile __int128 w128 = 1;
PAGE volatile Vec vec = { 1, 2, 3, 4 };
PAGE volatile _Complex double z = 1;
PAGE volatile In in = { 1, 2 };
PAGE volatile One one = { 1 };
PAGE volatile Odd odd = { { 1 } };
PAGE volatile Big big = { { 1 } };
PAGE int* volatile vp = &plain;
PAGE int (*volatile fp)(int) = one_more;
PAGE VInt td = 1;
PAGE VInt tds[2] = { 1, 2 };
PAGE _Atomic int at = 1;
PAGE int* _Atomic atp = &plain;
PAGE Link chain = { &plain };
PAGE S s = { 1 };
PAGE U u = { 1 };
PAGE volatile int numbers[4] = { 1, 2, 3, 4 };
PAGE int plain = 1;
PAGE int target[4] = { 1, 2, 3, 4 };
__attribute__((section("vu_pages"), aligned(4096))) char vu_last[4096] = { 1 };

int* volatile* vpp = &vp;
volatile int* p = numbers;
S* ps = &s;
volatile S* pvs = &s;
volatile In* pin = &in;
_Atomic int* pat = &at;
Link* atps = &chain;
int* pplain = &plain;
void* at4 = target;
In in2 = { 3, 4 };
In pin2 = { 5, 6 };
Big big2 = { { 7 } };
S* give(void)
{
    return &s;
}
S* (*pgive)(void) = give;
In give_in(void)
{
    return in2;
}
int one_more(int x)
{
    return x + 1;
}

typedef struct Object Object;
struct Object
{
    const char* name;
    const volatile void* at;
    size_t size;
};
#define OBJECT(NAME) { #NAME, &NAME, sizeof(NAME) }
#define MEMBER(NAME) { "s." #NAME, &s.NAME, sizeof(s.NAME) }
static const Object objects[] = {
    OBJECT(v), OBJECT(c), OBJECT(h), OBJECT(l), OBJECT(b), OBJECT(e), OBJECT(f), OBJECT(d), OBJECT(ld), OBJECT(w128), OBJECT(vec), OBJECT(z), OBJECT(in),
    OBJECT(one), OBJECT(odd), OBJECT(big), OBJECT(vp), OBJECT(fp), OBJECT(td), OBJECT(tds), OBJECT(at), OBJECT(atp), OBJECT(chain), OBJECT(u), OBJECT(numbers), OBJECT(plain), OBJECT(target),
    MEMBER(plain), MEMBER(m), MEMBER(list), MEMBER(in), MEMBER(own), MEMBER(owns), MEMBER(behind), MEMBER(a), OBJECT(s),
};
#define OBJECTS (sizeof(objects) / sizeof(objects[0]))

enum
{
    LOG_SIZE = 256,
};
static volatile uintptr_t noted[LOG_SIZE]; // the addresses, and below whether each was written
static volatile unsigned char written[LOG_SIZE];
static volatile unsigned count;
static char handler_stack[1 << 16];

static void pages(int protection)
{
    if (mprotect(vu_first, (size_t)(vu_last - vu_first), protection) != 0)
    {
        _exit(2);
    }
}

static void on_fault(int sig, siginfo_t* info, void* context)
{
    ucontext_t* const user = context;
    const uintptr_t address = (uintptr_t)info->si_addr;
    (void)sig;
    if (address < (uintptr_t)vu_first || address >= (uintptr_t)vu_last || count == LOG_SIZE)
    {
        _exit(3);
    }
    noted[count] = address;
    written[count] = (user->uc_mcontext.gregs[REG_ERR] & 2) != 0;
    count += 1;
    pages(PROT_READ | PROT_WRITE);
    user->uc_mcontext.gregs[REG_EFL] |= 0x100;
}

static void on_trap(int sig, siginfo_t* info, void* context)
{
    ucontext_t* const user = context;
    (void)sig;
    (void)info;
    pages(PROT_NONE);
    user->uc_mcontext.gregs[REG_EFL] &= ~0x100L;
}

static size_t object_at(uintptr_t address)
{
    size_t o = 0;
    while (o < OBJECTS && !(address >= (uintptr_t)objects[o].at && address < (uintptr_t)objects[o].at + objects[o].size))
    {
        o += 1;
    }
    return o;
}

// The accesses since the last call. An object of more than 8 bytes, a struct and a bit-field's unit take as many instructions, in any order, as
// the compiler likes, so its accesses count once while no other object's comes between them.
static void print_accesses(void)
{
    size_t last = OBJECTS;
    int last_written = 0;
    for (unsigned n = 0; n < count; n += 1)
    {
        const size_t o = object_at(noted[n]);
        const int whole = o < OBJECTS && (objects[o].size > 8 || strcmp(objects[o].name, "odd") == 0 || strcmp(objects[o].name, "in") == 0) &&
                          objects[o].at != (const volatile void*)numbers && objects[o].at != (const volatile void*)target;
        if (!whole || o != last || written[n] != last_written)
        {
            printf(" %s%s", written[n] ? "=" : "", o < OBJECTS ? objects[o].name : "?");
        }
        last = o;
        last_written = written[n];
    }
}

int main(void)
{
    const stack_t stack = { .ss_sp = handler_stack, .ss_size = sizeof(handler_stack) };
    struct sigaction action = { .sa_flags = SA_SIGINFO | SA_ONSTACK };
    if (sigaltstack(&stack, NULL) != 0)
    {
        return 2;
    }
    action.sa_sigaction = on_fault;
    sigaction(SIGSEGV, &action, NULL);
    action.sa_sigaction = on_trap;
    sigaction(SIGTRAP, &action, NULL);
    for (unsigned n = 0; n < vu_form_count; n += 1)
    {
        count = 0;
        pages(PROT_NONE);
        const long result = vu_forms[n].run(1);
        pages(PROT_READ | PROT_WRITE);
        printf("%s: %ld", vu_forms[n].name, result);
        print_accesses();
        printf("\n");
    }
    return 0;
}
