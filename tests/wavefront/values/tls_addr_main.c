// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for tls_addr.c (#5850): prints every value in the main thread, changes that thread's copies, and prints
// them in a second thread, whose copies come from the thread-local image again.
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>

typedef void (*TaEmit)(const char* name, long value);

void ta_check(TaEmit e);
void ta_change(void);

int ta_extern = 61;

static void ta_print(const char* name, long value)
{
    printf("%s %ld\n", name, value);
}

static void* ta_thread(void* arg)
{
    ta_check(ta_print);
    return arg;
}

int main(void)
{
    pthread_t thread;
    int result = 1;
    ta_check(ta_print);
    ta_change();
    puts("second thread");
    if (pthread_create(&thread, NULL, ta_thread, NULL) == 0 && pthread_join(thread, NULL) == 0)
    {
        puts("main thread");
        ta_check(ta_print);
        result = 0;
    }
    return result;
}
