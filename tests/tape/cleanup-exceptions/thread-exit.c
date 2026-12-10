// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4701: with -fexceptions, clang runs a cleanup variable's function when its frame is unwound (pthread_exit here, a
// C++ throw or a cancellation), through a landing pad neither of Buster's paths makes: both refuse the unit rather
// than skip the cleanup. Without -fexceptions (or with -fno-exceptions after it) nothing runs it, by any compiler.

int printf(const char* format, ...);
typedef unsigned long pthread_t;
int pthread_create(pthread_t* thread, const void* attributes, void* (*start)(void*), void* argument);
int pthread_join(pthread_t thread, void** result);
void pthread_exit(void* result);

static void cleanup(int* value)
{
    printf("cleanup %d\n", *value);
}

static void* thread(void* argument)
{
    (void)argument;
    int value __attribute__((cleanup(cleanup))) = 8;
    pthread_exit(0);
    return 0;
}

int main(void)
{
    pthread_t started;
    pthread_create(&started, 0, thread, 0);
    pthread_join(started, 0);
    printf("done\n");
    return 0;
}
