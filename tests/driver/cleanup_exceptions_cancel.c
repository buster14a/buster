// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4701: cancelling a thread forced-unwinds its frame: clang runs the cleanup variable's function at the
// landing pad. Built with -fexceptions by the full pipeline and by clang; outputs compared.

int printf(const char* format, ...);
typedef unsigned long pthread_t;
int pthread_create(pthread_t* thread, const void* attributes, void* (*start)(void*), void* argument);
int pthread_join(pthread_t thread, void** result);
int pthread_cancel(pthread_t thread);
int sched_yield(void);
void pause(void);

static volatile int ready;
static void* pending;

static void cleanup(int* value)
{
    printf("cleanup %d\n", *value);
}

static void* thread(void* argument)
{
    (void)argument;
    int value __attribute__((cleanup(cleanup))) = 9;
    ready = 1;
    for (;;)
    {
        pause();
    }
    return 0;
}

int main(void)
{
    pthread_t started;
    pthread_create(&started, 0, thread, 0);
    while (ready == 0)
    {
        sched_yield();
    }
    pthread_cancel(started);
    pthread_join(started, &pending);
    printf("done\n");
    return 0;
}
