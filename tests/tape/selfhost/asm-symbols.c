// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: an "i" operand's address of a function or an object, which the template names, as c_tape_debug_test.c's
// probe calls its function, in naked functions (the full pipeline's take them there alone): a call of an internal
// function (%P), of an external one the unit defines (%p), a jump to one (%c), an internal object's addresses and a
// load, at offsets (%c, %a), and a hidden one's load. (An external object's leaves: the path reaches one through the
// GOT.) run's value is clang -O0's.

static long counter;
static long table[4] = { 3, 5, 7, 11 };
long values[4] = { 13, 17, 19, 23 };
__attribute__((visibility("hidden"))) long hidden_values[2] = { 29, 31 };

static __attribute__((noinline)) long bump(long x)
{
    counter += x;
    return counter * 2 + 1;
}

__attribute__((noinline)) long twice(long x)
{
    return x * 2 + counter;
}

// pushq keeps the callee's stack aligned as a call's.
static __attribute__((naked, noinline)) long naked_bump(long x __attribute__((unused)))
{
    __asm__("pushq %%rbp\n\t"
            "movq %%rsp, %%rbp\n\t"
            "call %P0\n\t"
            "popq %%rbp\n\t"
            "ret\n\t"
            :
            : "i"(bump));
}

static __attribute__((naked, noinline)) long naked_twice(long x __attribute__((unused)))
{
    __asm__("pushq %%rbp\n\t"
            "call %p0\n\t"
            "popq %%rbp\n\t"
            "ret\n\t"
            :
            : "i"(twice));
}

static __attribute__((naked, noinline)) long naked_tail(long x __attribute__((unused)))
{
    __asm__("jmp %c0\n\t" : : "i"(bump));
}

static __attribute__((naked, noinline)) long* table_at(void)
{
    __asm__("leaq %c0(%%rip), %%rax\n\t"
            "ret\n\t"
            :
            : "i"(table + 2));
}

static __attribute__((naked, noinline)) long* values_at(void)
{
    __asm__("leaq %a0, %%rax\n\t"
            "ret\n\t"
            :
            : "i"(&table[3]));
}

static __attribute__((naked, noinline)) long load_hidden(void)
{
    __asm__("movq %c0(%%rip), %%rax\n\t"
            "ret\n\t"
            :
            : "i"(hidden_values + 1));
}

static __attribute__((naked, noinline)) long load_table(void)
{
    __asm__("movq %c0(%%rip), %%rax\n\t"
            "ret\n\t"
            :
            : "i"(table + 1));
}

long run(long x)
{
    long r = naked_bump(x);
    r = r * 3 + naked_twice(x + 1);
    r = r * 5 + naked_tail(2);
    r = r * 7 + *table_at() + (table_at() == &table[2]);
    r = r * 11 + *values_at() + (values_at() == &table[3]) * 100 + values[x & 3];
    return r * 13 + load_table() + counter + load_hidden() * 1000000;
}
