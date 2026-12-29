// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of redeclare.c (#6202, T4), and what its arrays hold up to the size that every other unit knows them by.

#include <pthread.h>
#include <stdio.h>

int redeclare_values(long *out);
extern int rd_four[4], rd_tentative[5], rd_named[4], rd_two[2], rd_counted[3], rd_long[20016];
extern char rd_text[8];
extern short rd_rows[3][2];
extern _Thread_local int rd_thread[4];
extern _Thread_local int rd_attr_thread, rd_attr_weak;
int* rd_attr_static_place(void);

int rd_name(int a)
{
    return a * 7;
}

static void* write_own(void* argument)
{
    rd_attr_thread = 40;
    rd_attr_weak = 60;
    *rd_attr_static_place() = 70;
    return argument;
}

int main(void)
{
    long values[128];
    const int n = redeclare_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("redeclare %d %ld\n", i, values[i]);
    }
    for (int i = 0; i < 4; i += 1)
    {
        printf("outside %d: %d %d %d %d %d %d\n", i, rd_four[i], rd_tentative[i + 1], rd_named[i], rd_thread[i], rd_text[i + 4], rd_rows[i / 2 + 1][i % 2]);
    }
    // What another thread writes to its own objects stays there.
    pthread_t thread;
    const int started = pthread_create(&thread, NULL, write_own, NULL);
    const int joined = started == 0 ? pthread_join(thread, NULL) : 1;
    printf("behind attributes %d %d: %d %d %d\n", started, joined, rd_attr_thread, rd_attr_weak, *rd_attr_static_place());
    long sum = 0;
    for (int i = 0; i < 20016; i += 1)
    {
        sum += rd_long[i];
    }
    printf("long %ld, two %d, counted %d\n", sum, rd_two[1], rd_counted[2]);
    return 0;
}
