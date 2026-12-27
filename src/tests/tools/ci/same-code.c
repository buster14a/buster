// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The program that `same-code --self-test` compiles (src/buster/tools/ci/same-code.c, #6269): as it is, and once with each
// macro that is asked for below, which plants one difference. LINKED=1 makes it a program or a shared library without a
// C library, whose code starts after PAD bytes.

#ifdef OTHER_LINES
#line 1000 "elsewhere.c"
#endif

// Every name that no other file sees, changed to another one.
#ifdef OTHER_INTERNAL_NAMES
#define constant other_constant
#define branch other_branch
#define reference other_reference
#define twin_one other_twin_one
#define twin_two other_twin_two
#define calls_a_twin ret
#define library other_library
#define dispatch other_dispatch
#define prints other_prints
#define checks other_checks
#define storage rax
#define table other_table
#define bytes other_bytes
#define handlers other_handlers
#define room other_room
#define counter other_counter
#define thread_room other_thread_room
#define thread_value other_thread_value
#define begin_one other_begin_one
#define begin_two other_begin_two
#define begins other_begins
#endif

#ifdef ANOTHER_ALIGNMENT
#define TABLE_ALIGNMENT 64
#else
#define TABLE_ALIGNMENT 16
#endif
#ifdef LARGER_BSS
#define ROOM 4160
#else
#define ROOM 4096
#endif
#ifdef LARGER_THREAD_STORAGE
#define THREAD_ROOM 128
#else
#define THREAD_ROOM 64
#endif
#ifdef ANOTHER_THREAD_VALUE
#define THREAD_VALUE 6
#else
#define THREAD_VALUE 5
#endif
#ifdef ANOTHER_DATA_BYTE
#define BYTE 99
#else
#define BYTE 98
#endif
#ifdef ANOTHER_BINDING
#define VISIBLE __attribute__((noinline, weak))
#elif defined(ANOTHER_VISIBILITY)
#define VISIBLE __attribute__((noinline, visibility("hidden")))
#else
#define VISIBLE __attribute__((noinline))
#endif
#ifdef ANOTHER_VISIBLE_NAME
#define visible visible_anew
#endif

#define KEPT static __attribute__((noinline, used))

int visible(int x);

#ifdef LARGER_VISIBLE_OBJECT
int visible_table[5] = { 2, 4, 6, 8 };
#else
int visible_table[4] = { 2, 4, 6, 8 };
#endif

// All are kept as they stand: clang folds what it sees written nowhere, and drops what nothing reads.
static const int table[4] __attribute__((aligned(TABLE_ALIGNMENT), used)) = { 3, 5, 7, 11 };
static const unsigned char bytes[8] __attribute__((used)) = { 1, 2, 3, BYTE, 5, 6, 7, 8 };
static char room[ROOM] __attribute__((used));
static int counter __attribute__((used));
static _Thread_local char thread_room[THREAD_ROOM] __attribute__((used));
static _Thread_local int thread_value __attribute__((used)) = THREAD_VALUE;

// An immediate, a constant in memory and a jump table: the last two stand beside the function in clang's text.
KEPT int constant(int x, double* value)
{
#ifdef ANOTHER_CONSTANT
    const int added = 42;
    *value = *value * 2.75;
#else
    const int added = 41;
    *value = *value * 2.5;
#endif
    switch (x)
    {
        case 0:
            counter += visible(1);
            break;
        case 1:
            room[x] = 7;
            break;
        case 2:
            counter -= visible(3);
            break;
        case 3:
            room[x + 1] = bytes[x];
            break;
#ifdef ANOTHER_CONSTANT
        case 4:
            counter *= visible(9);
            break;
#endif
        case 5:
            counter ^= visible(4);
            break;
        default:
            break;
    }
    return x * 37 + added;
}

// Two functions of one size and code, so that only their names tell when they change places.
#ifdef SWAPPED_TWINS
KEPT int twin_two(int x)
{
    return x * x + counter;
}

KEPT int twin_one(int x)
{
    return x * x + counter;
}
#else
KEPT int twin_one(int x)
{
    return x * x + counter;
}

KEPT int twin_two(int x)
{
    return x * x + counter;
}
#endif

KEPT int branch(int x)
{
#ifdef ANOTHER_BRANCH_TARGET
    const int taken = x <= 3;
#else
    const int taken = x > 3;
#endif
    if (taken)
    {
        counter = visible(x);
    }
    else
    {
        room[5] = (char)x;
    }
    return counter;
}

KEPT const int* reference(void)
{
#ifdef ANOTHER_REFERENCE
    return table + 3;
#else
    return table + 2;
#endif
}

// The twins have the same code, so only the name says which one is called.
KEPT int calls_a_twin(int x)
{
#ifdef ANOTHER_CALLEE
    return 1 + twin_two(x);
#else
    return 1 + twin_one(x);
#endif
}

#ifdef SWAPPED_FUNCTIONS
KEPT int storage(void)
{
    return thread_value + thread_room[counter & 63];
}
#endif

typedef int Handler(int);

#ifdef ANOTHER_POINTER_IN_A_TABLE
static Handler* const handlers[3] = { twin_two, twin_one, branch };
#else
static Handler* const handlers[3] = { twin_one, twin_two, branch };
#endif

KEPT int dispatch(unsigned x)
{
    return handlers[x % 3](table[x & 3]);
}

// With -march=x86-64-v4 clang makes this loop of 64-byte vectors, whose encodings the text has to say too.
KEPT void vectors(int* restrict to, const int* restrict from, int count)
{
#pragma clang loop vectorize_width(16)
    for (int i = 0; i < count; i += 1)
    {
        to[i] = from[i] > 3 ? from[i] * 5 : to[i];
    }
}

#ifndef SWAPPED_FUNCTIONS
KEPT int storage(void)
{
    return thread_value + thread_room[counter & 63];
}
#endif

#ifdef ONE_MORE_FUNCTION
KEPT int one_more(int x)
{
    return x + 1;
}
#endif

VISIBLE int visible(int x)
{
    return (x ^ 0x55) + counter;
}

__attribute__((noinline)) int aliased(int x)
{
    return (x ^ 0x55) + counter;
}

// A second name of that function, or a function of its size and code right behind it.
#ifdef FUNCTION_FOR_ALIAS
__attribute__((noinline)) int second_name(int x)
{
    return (x ^ 0x55) + counter;
}
#else
int second_name(int x) __attribute__((alias("aliased")));
#endif

#ifdef ANOTHER_SECTION_FLAG
__attribute__((section("marked"), used)) static int mark = 1;
#else
__attribute__((section("marked"), used)) static const int mark = 1;
#endif

#ifdef VISIBLE_START_FUNCTIONS
#define BEGINS __attribute__((noinline))
#else
#define BEGINS KEPT
#endif

BEGINS void begin_one(void)
{
    counter += 3;
}

BEGINS void begin_two(void)
{
    counter *= 5;
}

#ifdef SWAPPED_START_FUNCTIONS
__attribute__((section(".init_array"), used)) static void (*begins[2])(void) = { begin_two, begin_one };
#else
__attribute__((section(".init_array"), used)) static void (*begins[2])(void) = { begin_one, begin_two };
#endif

#ifdef LINKED
#define TEXT_OF(X) #X
#define NUMBER_OF(X) TEXT_OF(X)
__asm__(".text\n.skip " NUMBER_OF(PAD) ", 0x90\n");

__attribute__((noreturn)) void start(void)
{
    __asm__ volatile("syscall" : : "a"(231), "D"(0));
    __builtin_unreachable();
}

__attribute__((noreturn)) void other_start(void)
{
    __asm__ volatile("syscall" : : "a"(231), "D"(1));
    __builtin_unreachable();
}
#else
int library_one(int x);
int library_two(int x);
int print(const char* text);
int write_text(const char* text, int length);
__attribute__((noreturn)) void failed(const char* file, int line);

KEPT int library(int x)
{
#ifdef ANOTHER_LIBRARY_FUNCTION
    return library_two(x) + 1;
#else
    return library_one(x) + 1;
#endif
}

KEPT int prints(void)
{
#ifdef ANOTHER_TEXT
    return print("buster-new-name: error");
#else
    return print("buster-old: error");
#endif
}

// A message with the program's name, and its length. With the new name the old one's length is wrong, which only a base
// that has the new name too shows for certain (--strict).
#if defined(NEW_NAME) || defined(NEW_NAME_WITH_THE_OLD_LENGTH)
#define MESSAGE "buster-new: error"
#else
#define MESSAGE "buster-older: error"
#endif
#if defined(THE_OLD_LENGTH) || defined(NEW_NAME_WITH_THE_OLD_LENGTH)
#define MESSAGE_LENGTH 19
#else
#define MESSAGE_LENGTH ((int)sizeof(MESSAGE) - 1)
#endif

KEPT int says(void)
{
    return write_text(MESSAGE, MESSAGE_LENGTH);
}

KEPT int checks(int x)
{
    if (x == 0)
    {
        failed(__FILE__, __LINE__);
    }
    return 100 / x;
}
#endif
