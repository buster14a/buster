// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: functions in sections of their own, as main.c puts the checker's code in .text.buster_checker (file-scope
// assembly that starts the section on a page, then #pragma clang section's text around the functions) and
// tier1_frame.c puts one function in .text.unlikely.tier1_frame_sort (a section attribute). Calls go both ways between
// .text and the sections, a switch's table moves with its function, and a static function only a named section's
// table names stays defined beside a dead one (#4802, whose graph runs then).

__asm__(".section .text.tape_checker,\"ax\",@progbits\n\t.p2align 12\n\t.skip 32, 0xcc\n\t.text");

static long section_state;

static __attribute__((noinline)) long plain_helper(long x)
{
    section_state = section_state * 7 + x;
    return x * 3 + 1;
}

#pragma clang section text = ".text.tape_checker"
static __attribute__((noinline)) long checker_square(long x)
{
    return plain_helper(x) * x;
}

long checker_switch(long x)
{
    const char* const names[] = { "zero", "one", "two", "three" };
    switch (x & 7)
    {
        case 0:
            return checker_square(x) + names[0][1];
        case 1:
            return 11 + names[1][2];
        case 2:
            return 22 - names[2][0];
        case 3:
            return 33 + names[3][4];
        case 4:
            return plain_helper(x + 4);
        case 5:
            return 55;
        default:
            return x * 9;
    }
}
#pragma clang section text = ""

static __attribute__((noinline, section(".text.tape_sort"))) long sorted_sum(long a, long b, long c)
{
    long t = 0;
    if (a > b)
    {
        t = a;
        a = b;
        b = t;
    }
    if (b > c)
    {
        t = b;
        b = c;
        c = t;
    }
    if (a > b)
    {
        t = a;
        a = b;
        b = t;
    }
    return a * 100 + b * 10 + c + checker_square(a);
}

// (#4802: `helper` is named only by a table in a section of its own; `dead`, which nothing names, makes a reference.)
static long table_helper(long x)
{
    return plain_helper(x) + 1;
}

static long table_dead(long x)
{
    return plain_helper(x) * 2;
}

__attribute__((section("tape_section_table"))) long (*const section_table[])(long) = { table_helper };

long run(long x)
{
    section_state = 0;
    long r = checker_switch(x) + checker_switch(x + 1) * 3 + checker_switch(x + 2) * 5 + checker_switch(x + 3) * 7 + checker_switch(x + 4) * 11;
    r += checker_switch(x + 5) * 13 + checker_switch(x + 6) * 17 + checker_switch(x + 7) * 19;
    r += sorted_sum(x, 3, -2) * 23 + section_table[0](x) * 29;
    return r + section_state;
}
