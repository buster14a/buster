// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4701: several cleanup variables live at one unwind run innermost-first, and one whose scope already ended
// normally doesn't run again. Built with -fexceptions by the full pipeline and by clang; outputs compared.

int printf(const char* format, ...);
typedef unsigned long pthread_t;
int pthread_create(pthread_t* thread, const void* attributes, void* (*start)(void*), void* argument);
int pthread_join(pthread_t thread, void** result);
void pthread_exit(void* result);

static void cleanup(int* value)
{
    printf("cleanup %d\n", *value);
}

static void* nested(void* argument)
{
    (void)argument;
    int outer __attribute__((cleanup(cleanup))) = 1;
    {
        int middle __attribute__((cleanup(cleanup))) = 2;
        {
            int inner __attribute__((cleanup(cleanup))) = 3;
            pthread_exit(0);
        }
    }
    return 0;
}

static void* after_scope(void* argument)
{
    (void)argument;
    {
        int scoped __attribute__((cleanup(cleanup))) = 5;
    }
    int value __attribute__((cleanup(cleanup))) = 4;
    pthread_exit(0);
    return 0;
}

int main(void)
{
    pthread_t started;
    pthread_create(&started, 0, nested, 0);
    pthread_join(started, 0);
    pthread_create(&started, 0, after_scope, 0);
    pthread_join(started, 0);
    printf("done\n");
    return 0;
}
