// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the objects of specifiers.c, and asks a second thread for its own; the values suite builds this with clang.
#include <pthread.h>
#include <stdio.h>

extern _Thread_local int sp_thread;
extern _Thread_local long sp_thread_aligned;
extern _Thread_local int sp_thread_alignas;
extern _Thread_local int sp_thread_behind;
extern const unsigned long long sp_long_long;
extern unsigned short sp_short;
extern signed char sp_char;
extern long long sp_split;
extern _Complex long double sp_complex;
extern _Complex double sp_plain_complex;
extern unsigned sp_word;
extern const volatile _Atomic int sp_atomic;
extern const long sp_complex_size;
extern const unsigned long long sp_far;
extern const volatile unsigned short sp_far_attribute;
extern const unsigned sp_far_name;
extern const signed char sp_far_char;
long sp_far_locals(int x);
extern unsigned sp_enum;
extern const int sp_enum_member_size;
int* sp_thread_static_address(void);
long sp_locals(int x);
long sp_sizes(void);

static void* sp_second_thread(void* unused)
{
    (void)unused;
    printf("second: %d %ld %d %d %d\n", sp_thread, sp_thread_aligned, sp_thread_alignas, sp_thread_behind, *sp_thread_static_address());
    return NULL;
}

int main(void)
{
    sp_thread = 103;
    sp_thread_aligned = 104;
    sp_thread_alignas = 105;
    sp_thread_behind = 106;
    *sp_thread_static_address() = 107;
    pthread_t thread;
    if (pthread_create(&thread, NULL, sp_second_thread, NULL) == 0)
    {
        pthread_join(thread, NULL);
    }
    printf("first: %d %ld %d %d %d\n", sp_thread, sp_thread_aligned, sp_thread_alignas, sp_thread_behind, *sp_thread_static_address());
    printf("aligned: %d %d\n", (int)((unsigned long)&sp_thread_aligned % 64u), (int)((unsigned long)&sp_thread_alignas % 32u));
    printf("%llx %x %d %lld %x %d\n", sp_long_long, sp_short, sp_char, sp_split, sp_word, sp_atomic);
    printf("%Lg %Lg %g %g\n", __real__ sp_complex, __imag__ sp_complex, __real__ sp_plain_complex, __imag__ sp_plain_complex);
    printf("%ld %ld %ld %ld\n", sp_locals(-70000), sp_locals(300), sp_sizes(), sp_complex_size);
    printf("%u %d\n", sp_enum, sp_enum_member_size);
    printf("%llx %x %x %d %ld %ld\n", sp_far, sp_far_attribute, sp_far_name, sp_far_char, sp_far_locals(-70001), sp_far_locals(65535));
    return 0;
}
