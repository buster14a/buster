// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Objects at file scope whose type is complete only after their declaration (C17 6.9.2p2): each used to get one byte, and
// so lay on top of the next one. An array that never gets a size has one element (p5). And the composite type of an array
// that is declared with and without its size (6.2.7p4, #6154). late_type_main.c prints every result; the values suite
// compares it with clang.
//
// Extensions of GNU C and of the linker, which clang has too: a tentative definition with internal linkage and an incomplete
// type (6.9.2p3 has none), attributes, an alignment that only one of the declarations asks for, and the names of a section's ends.

typedef __SIZE_TYPE__ Size;

struct Late;
union Either;
typedef struct Late Named;

extern struct Late lt_extern;
struct Late lt_first;
struct Late lt_first;
static struct Late lt_static;
struct Late lt_second;
_Alignas(64) struct Late lt_aligned;
_Thread_local struct Late lt_thread;
static _Thread_local struct Late lt_static_thread;
union Either lt_either;
Named lt_named;
volatile struct Late lt_volatile;
struct Late lt_in_section __attribute__((section("lt_late")));
static struct Late lt_static_in_section __attribute__((section("lt_late")));
struct Late lt_target;
extern struct Late lt_alias __attribute__((alias("lt_target")));
__attribute__((weak)) struct Late lt_weak;
__attribute__((visibility("hidden"))) struct Late lt_hidden;
int lt_between;
struct Late lt_aligned_later;
struct Late lt_aligned_later __attribute__((aligned(64)));
static struct Late lt_aligned_twice __attribute__((aligned(256)));
static struct Late lt_aligned_twice __attribute__((aligned(32)));
extern char lt_aligned_before __attribute__((aligned(128)));
char lt_aligned_before;
extern char lt_aligned_value __attribute__((aligned(256)));
char lt_aligned_value = 1;
char lt_aligned_behind;
char lt_aligned_behind __attribute__((aligned(512)));
extern _Thread_local char lt_aligned_thread __attribute__((aligned(64)));
_Thread_local char lt_aligned_thread;
struct Late* lt_pointer = &lt_first;
void* lt_static_pointer = &lt_static;

int lt_same(void)
{
    return lt_pointer == &lt_first && lt_static_pointer == &lt_static;
}

struct Late
{
    int a[40];
    double d;
};

union Either
{
    int a[30];
    char c;
};

struct Late lt_extern = { { 1, 2, 3 }, 4.5 };
int lt_after;

struct Element
{
    int a[10];
};
struct Element lt_unsized[];
int lt_behind_unsized;

// Every object gets its own words, then all of them are read.
unsigned long lt_fill(void)
{
    struct Late* const all[] = { &lt_first, &lt_static, &lt_second, &lt_aligned, &lt_thread, &lt_static_thread, &lt_named, &lt_aligned_later,
                                 &lt_aligned_twice, &lt_in_section, &lt_static_in_section, &lt_target, &lt_weak, &lt_hidden };
    const int count = sizeof(all) / sizeof(all[0]);
    unsigned long sum = 0;
    for (int k = 0; k < count; k += 1)
    {
        for (int i = 0; i < 40; i += 1) all[k]->a[i] = 100 * k + i;
        all[k]->d = k;
    }
    for (int i = 0; i < 30; i += 1) lt_either.a[i] = 1000 + i;
    for (int i = 0; i < 10; i += 1) lt_unsized[0].a[i] = 2000 + i;
    for (int i = 0; i < 40; i += 1) lt_volatile.a[i] = 3000 + i;
    lt_aligned_before = 4;
    lt_aligned_behind = 5;
    lt_aligned_thread = 6;
    for (int k = 0; k < count; k += 1)
    {
        for (int i = 0; i < 40; i += 1) sum = sum * 3 + (all[k]->a[i] == 100 * k + i);
        sum += all[k]->d == k;
    }
    for (int i = 0; i < 30; i += 1) sum = sum * 3 + (lt_either.a[i] == 1000 + i);
    for (int i = 0; i < 10; i += 1) sum = sum * 3 + (lt_unsized[0].a[i] == 2000 + i);
    for (int i = 0; i < 40; i += 1) sum = sum * 3 + (lt_volatile.a[i] == 3000 + i);
    return sum * 1000 + lt_aligned_before * 100 + lt_aligned_behind * 10 + lt_aligned_thread;
}

extern struct Late __start_lt_late[], __stop_lt_late[];

int lt_places(void)
{
    return (int)(__stop_lt_late - __start_lt_late) * 10 + (&lt_alias == &lt_target);
}

int lt_neighbours(void)
{
    return lt_between + lt_after + lt_behind_unsized;
}

int lt_alignment(void)
{
    return (int)((Size)&lt_aligned % 64u + (Size)&lt_second % 8u + (Size)&lt_aligned_later % 64u + (Size)&lt_aligned_twice % 256u +
                 (Size)&lt_aligned_before % 128u + (Size)&lt_aligned_value % 256u + (Size)&lt_aligned_behind % 512u + (Size)&lt_aligned_thread % 64u);
}

extern int lt_x[];
extern int lt_x[3];
int lt_size_at_file = sizeof lt_x;
extern const char* const lt_names[];
extern const char* const lt_names[3];
int lt_count_at_file = sizeof lt_names / sizeof lt_names[0];
extern int lt_u[3];
extern short lt_t[4][5];

int lt_size_in_function(void)
{
    return sizeof lt_x;
}

int lt_size_in_block(void)
{
    extern int lt_u[];
    return sizeof lt_u;
}

int lt_size_of_rows(void)
{
    extern short lt_t[][5];
    return sizeof lt_t;
}

int lt_size_in_inner_block(void)
{
    extern int lt_later[4];
    {
        extern int lt_later[];
        return sizeof lt_later;
    }
}

int lt_sum_in_block(void)
{
    extern int lt_u[];
    int sum = 0;
    for (unsigned i = 0; i < sizeof lt_u / sizeof lt_u[0]; i += 1) sum += lt_u[i];
    return sum;
}

int lt_x[3] = { 1, 2, 3 };
int lt_u[3] = { 4, 5, 6 };
int lt_later[4] = { 7, 8, 9, 10 };
short lt_t[4][5];
const char* const lt_names[3];
