// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every array of long_string.c, its size and an FNV-1a hash of its bytes; the values suite builds this with clang.
// ls_big's two 9 MiB arrays run on a 32 MiB thread stack.
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

void ls_globals(void);
void ls_locals(void);
void ls_big(void);

void ls_report(const char* name, const void* bytes, size_t size)
{
    const unsigned char* b = bytes;
    uint64_t h = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < size; i += 1)
    {
        h = (h ^ b[i]) * UINT64_C(1099511628211);
    }
    printf("%s %zu %016llx\n", name, size, (unsigned long long)h);
}

static void* ls_big_thread(void* arg)
{
    (void)arg;
    ls_big();
    return NULL;
}

int main(void)
{
    ls_globals();
    ls_locals();
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 32u * 1024u * 1024u);
    const int rc = pthread_create(&th, &attr, ls_big_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc == 0)
    {
        pthread_join(th, NULL);
    }
    printf("thread %d\n", rc);
    return 0;
}
