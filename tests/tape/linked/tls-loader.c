// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4702: tls-library.c's functions, from a library loaded by dlopen (its path the argument) or linked in (TLS_LINKED),
// called by four threads, each of its own thread-locals; the sums are clang's for the same source.

#include <pthread.h>
#include <stdio.h>
#ifndef TLS_LINKED
#include <dlfcn.h>
#endif

static int (*tls_bump_pointer)(int);
static long (*tls_nested_pointer)(long, long);

#ifdef TLS_LINKED
int tls_bump(int k);
long tls_nested(long a, long b);
#endif

static void* tls_work(void* argument)
{
    long sum = 0;
    for (int i = 0; i < 100; i += 1)
    {
        sum += tls_bump_pointer(i & 15) + tls_nested_pointer(i, (long)argument);
    }
    return (void*)sum;
}

int main(int count, char** arguments)
{
    int status = 0;
#ifdef TLS_LINKED
    (void)count;
    (void)arguments;
    tls_bump_pointer = tls_bump;
    tls_nested_pointer = tls_nested;
#else
    void* const library = count > 1 ? dlopen(arguments[1], RTLD_NOW) : NULL;
    if (library == NULL)
    {
        fprintf(stderr, "tls-loader: dlopen: %s\n", dlerror());
        status = 1;
    }
    else
    {
        tls_bump_pointer = (int (*)(int))dlsym(library, "tls_bump");
        tls_nested_pointer = (long (*)(long, long))dlsym(library, "tls_nested");
        status = tls_bump_pointer == NULL || tls_nested_pointer == NULL;
    }
#endif
    static const long expected[4] = { 27093733, 27438038, 27758549, 28056313 };
    pthread_t threads[4];
    void* results[4];
    for (long i = 0; i < 4 && status == 0; i += 1)
    {
        status = pthread_create(&threads[i], NULL, tls_work, (void*)i) != 0;
    }
    for (int i = 0; i < 4 && status == 0; i += 1)
    {
        status = pthread_join(threads[i], &results[i]) != 0 || (long)results[i] != expected[i];
        if (status != 0)
        {
            fprintf(stderr, "tls-loader: thread %d's sum is %ld, not %ld\n", i, (long)results[i], expected[i]);
        }
    }
    return status;
}
