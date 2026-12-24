// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What asm_atomics.c and its harness share: the types, and the functions for each.
#pragma once

typedef char* Pointer;

#define NUMBERS(X)  \
    X(int, int, "l") \
    X(long, long, "q")
#define WORDS(X)        \
    X(int, int)          \
    X(unsigned, unsigned) \
    X(long, long)        \
    X(unsigned long, ulong) \
    X(Pointer, pointer)

#define DECLARE_WORDS(T, n) \
    struct Words_##n        \
    {                       \
        char before;        \
        volatile T first;   \
        volatile T second;  \
        T more[3];          \
        int index;          \
    };                      \
    T update_cas_##n(volatile T*, T, T); \
    T store_swap_##n(volatile T*, T);   \
    void store_put_##n(volatile T*, T);  \
    T update_member_##n(struct Words_##n*, T, T); \
    T store_element_##n(struct Words_##n*, int, T);
#define DECLARE_NUMBER(T, n, suffix)       \
    T update_fetch_add_##n(volatile T*, T); \
    void update_add_unread_##n(volatile T*, T); \
    void update_and_##n(volatile T*, T);    \
    T update_or_##n(volatile T*, T);        \
    void update_inc_##n(volatile T*);       \
    void update_dec_##n(volatile T*);       \
    T update_retry_##n(volatile T*, T);     \
    T update_local_##n(T, T);
WORDS(DECLARE_WORDS)
NUMBERS(DECLARE_NUMBER)

int update_lock_and_count(int);
extern volatile int waiting;
int store_leave(int*, int);
void plain_halt(void);
int plain_ctz(unsigned long);
int plain_ctz_volatile(unsigned long);
unsigned plain_ctz_int(unsigned);
int plain_clz(unsigned long);
long plain_log2(const char*);
double plain_fabs(double);
float plain_fabsf(float);
double plain_halved(double, double, float*);
double plain_sqrt(double, double*);
float plain_sqrtf(float);
long plain_lrint(double);
long long plain_llrintf(float);

struct Rounded
{
    long whole;
    long wholef;
    double root;
    float rootf;
    int flags; // of the first two, and then of the roots
};
void plain_modes(double, double, struct Rounded*);
void change_mode(int); // to the nearest number, down, up, or to 0
int take_flags(void);  // the exceptions since the last time
