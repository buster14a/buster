// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what every function of asm_atomics.c returns and leaves behind, and runs its locks and updates in four threads; the values suite
// builds this with clang.
#include <fenv.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "asm_atomics.h"

#define TRY_WORD(T, n)                                                                                                                      \
    {                                                                                                                                       \
        static const unsigned long values[5] = { 0u, 1u, 0x7FFFFFFFu, 0xFFFFFFFF80000001u, 0x123456789ABCDEFu };                             \
        for (int i = 0; i < 5; i += 1)                                                                                                      \
        {                                                                                                                                   \
            const T a = (T)values[i], b = (T)values[(i + 2) % 5];                                                                            \
            T x[3] = { a, a, b };                                                                                                           \
            const T hit = update_cas_##n(&x[1], a, b);                                                                                      \
            const T miss = update_cas_##n(&x[2], (T)(values[i] ^ 2u), a);                                                                    \
            printf(#n " cas %lx %lx %lx %lx %lx", (unsigned long)hit, (unsigned long)x[1], (unsigned long)miss, (unsigned long)x[2], (unsigned long)x[0]); \
            const T old = store_swap_##n(&x[1], a);                                                                                        \
            store_put_##n(&x[0], b);                                                                                                        \
            printf(" swap %lx %lx store %lx", (unsigned long)old, (unsigned long)x[1], (unsigned long)x[0]);                                 \
            struct Words_##n w = { 1, a, a, { a, b, a }, 7 };                                                                               \
            const T member = update_member_##n(&w, b, b);                                                                                   \
            const T element = store_element_##n(&w, 1, a);                                                                                 \
            printf(" member %lx %lx %lx element %lx %lx %d\n", (unsigned long)member, (unsigned long)w.first, (unsigned long)w.second,       \
                   (unsigned long)element, (unsigned long)w.more[1], w.index);                                                               \
        }                                                                                                                                   \
    }
#define TRY_NUMBER(T, n, suffix)                                                                                                            \
    for (int i = 0; i < 4; i += 1)                                                                                                          \
    {                                                                                                                                       \
        static const long values[4] = { 0, -1, 0x12345, 0x7FFFFFFF00000000 };                                                                \
        const T a = (T)values[i], b = (T)(values[3 - i] + 9);                                                                                \
        T x[5] = { a, a, a, a, a };                                                                                                         \
        const T old = update_fetch_add_##n(&x[0], b);                                                                                       \
        update_add_unread_##n(&x[1], b);                                                                                                    \
        update_and_##n(&x[2], b);                                                                                                           \
        const T with = update_or_##n(&x[3], b);                                                                                             \
        update_inc_##n(&x[4]);                                                                                                              \
        printf(#n " %lx %lx %lx %lx %lx %lx %lx", (long)old, (long)x[0], (long)x[1], (long)x[2], (long)with, (long)x[3], (long)x[4]);         \
        update_dec_##n(&x[4]);                                                                                                              \
        update_dec_##n(&x[4]);                                                                                                              \
        const T tried = update_retry_##n(&x[0], b);                                                                                         \
        printf(" %lx %lx %lx %lx\n", (long)x[4], (long)tried, (long)x[0], (long)update_local_##n(a, b));                                      \
    }

void change_mode(int mode)
{
    static const int modes[4] = { FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO };
    (void)fesetround(modes[mode]);
}

int take_flags(void)
{
    const int flags = fetestexcept(FE_ALL_EXCEPT);
    (void)feclearexcept(FE_ALL_EXCEPT);
    return flags;
}

#define THREADS 4
#define ROUNDS 20000
static pthread_barrier_t together;
static volatile long shared_long;
static volatile int shared_int;
static volatile long retried;

static void* add(void* arg)
{
    (void)pthread_barrier_wait(&together);
    for (int i = 0; i < ROUNDS; i += 1)
    {
        update_inc_int(&shared_int);
        (void)update_fetch_add_long(&shared_long, 3);
        update_add_unread_long(&shared_long, -1);
        (void)update_retry_long(&retried, 0);
    }
    (void)update_lock_and_count(ROUNDS);
    return arg;
}

int main(void)
{
    WORDS(TRY_WORD)
    NUMBERS(TRY_NUMBER)
    int data = 1;
    waiting = 9;
    const int left = store_leave(&data, 5);
    printf("leave %d %d %d\n", left, data, waiting);
    static const unsigned long bits[5] = { 1u, 2u, 0x8000000000000000u, 0xFFFFFFFF00u, 0x80000000u };
    for (int i = 0; i < 5; i += 1)
    {
        printf("bits %d %d %d %ld %u\n", plain_ctz(bits[i]), plain_ctz_volatile(bits[i]), plain_clz(bits[i]), plain_log2((const char*)bits[i]), plain_ctz_int((unsigned)bits[i] | 0x100u));
    }
    static const double reals[8] = { 0.0, -0.0, 2.25, -2.5, 1e300, 3.5, -INFINITY, 5e-324 };
    static const int modes[3] = { FE_TONEAREST, FE_DOWNWARD, FE_UPWARD };
    for (int i = 0; i < 8; i += 1)
    {
        const double x = reals[i];
        float f[2] = { (float)x, 1.75f };
        double also = 0.0;
        const double halved = plain_halved(x, 3.75, f);
        const double root = plain_sqrt(fabs(x), &also);
        printf("real %a %a %a %a %a %a %a %a", plain_fabs(x), (double)plain_fabsf((float)x), halved, (double)f[0], (double)f[1], root, also, (double)plain_sqrtf(fabsf((float)x)));
        for (int m = 0; m < 3; m += 1)
        {
            (void)fesetround(modes[m]);
            const long a = plain_lrint(x);
            const long long b = plain_llrintf((float)x);
            const double c = plain_sqrt(fabs(x), &also);
            (void)fesetround(FE_TONEAREST);
            printf(" %ld %lld %a", a, b, c);
        }
        printf("\n");
    }
    for (int i = 0; i < 8; i += 1)
    {
        struct Rounded r[7];
        plain_modes(reals[i], reals[i] * reals[i] + 2.0, r);
        printf("modes");
        for (int k = 0; k < 7; k += 1)
        {
            printf(" %ld %ld %a %a %x", r[k].whole, r[k].wholef, r[k].root, (double)r[k].rootf, r[k].flags);
        }
        printf("\n");
    }
    printf("nan %d %d\n", isnan(plain_fabs(NAN)) ? 1 : 0, isnan(plain_sqrt(-1.0, &(double){ 0.0 })) ? 1 : 0);
    pthread_t threads[THREADS];
    (void)pthread_barrier_init(&together, NULL, THREADS);
    for (int i = 0; i < THREADS; i += 1)
    {
        if (pthread_create(&threads[i], NULL, add, NULL) != 0)
        {
            return 3;
        }
    }
    for (int i = 0; i < THREADS; i += 1)
    {
        (void)pthread_join(threads[i], NULL);
    }
    printf("threads %d %ld %ld %d\n", shared_int, shared_long, retried, update_lock_and_count(0));
    (void)fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        plain_halt();
        _exit(0);
    }
    int status = 0;
    (void)waitpid(child, &status, 0);
    printf("halt %d\n", WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    return 0;
}
