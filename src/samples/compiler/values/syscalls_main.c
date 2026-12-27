// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls every function of syscalls.c on a file of its own; the values suite builds this with clang.
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern long sy_getpid(void);
extern long sy_close_nothing(void);
extern long sy_pipe(char*);
extern long sy_rereads(int);
extern long sy_seek(int, long);
extern long sy_map(int, long, long);
extern unsigned sy_change(unsigned, unsigned, unsigned);
extern long sy_old_mask(unsigned long*, long);
extern void sy_exit(int);
extern long sy_crowded(long, long, double, double, int);
extern long sy_once(void);
extern long sy_chosen(int, int, long);
struct SyResults
{
    int first;
    short second;
    signed char third;
    unsigned char fourth;
    unsigned fifth;
    void* sixth;
};
extern void sy_results(struct SyResults*, volatile long*);
extern void sy_ignored(void);
extern long sy_bound(int, char*);
extern long sy_scopes(int);
extern unsigned long sy_thread(void);
extern int sy_thread_self(void);
extern long sy_thread_crowded(long, long, long, long, long, long);

static pthread_barrier_t together;

static void* in_thread(void* arg)
{
    // glibc's pthread_t is the thread pointer. Both threads are there while they look, so theirs differ.
    unsigned long* const at = (unsigned long*)arg;
    (void)pthread_barrier_wait(&together);
    at[0] = sy_thread();
    at[1] = sy_thread() == (unsigned long)pthread_self();
    at[2] = (unsigned long)sy_thread_self();
    at[3] = (unsigned long)sy_thread_crowded(1, 2, 3, 4, 5, 6);
    (void)pthread_barrier_wait(&together);
    return NULL;
}

int main(void)
{
    const long page = 4096;
    unsigned char* const bytes = (unsigned char*)malloc((size_t)(3 * page));
    FILE* const file = tmpfile();
    if (bytes == NULL || file == NULL)
    {
        return 3;
    }
    for (long i = 0; i < 3 * page; i += 1)
    {
        bytes[i] = (unsigned char)(i * 7 + i / 251 + 3);
    }
    if (fwrite(bytes, 1u, (size_t)(3 * page), file) != (size_t)(3 * page) || fflush(file) != 0)
    {
        return 3;
    }
    const int fd = fileno(file);
    printf("getpid %d\n", sy_getpid() == (long)getpid());
    printf("close %ld\n", sy_close_nothing());
    char text[17];
    memset(text, '.', sizeof(text));
    text[16] = '\0';
    printf("pipe %ld", sy_pipe(text));
    printf(" %s\n", text);
    printf("rereads %ld\n", sy_rereads(fd));
    printf("seek %ld %ld\n", sy_seek(fd, 100), sy_seek(fd, 12345));
    printf("map %ld %ld %ld\n", sy_map(fd, 0, page), sy_map(fd, page, page), sy_map(fd, 2 * page, page));
    for (unsigned op = 0u; op < 5u; op += 1u)
    {
        printf("change %u: %x %x\n", op, sy_change(0x12345678u, op, 0x2A5u), sy_change(0xFFFFFFFFu, op, 1u));
    }
    sigset_t set, before;
    unsigned long mask[2] = { 5u, 6u };
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    sigaddset(&set, SIGWINCH);
    (void)sigprocmask(SIG_SETMASK, &set, &before);
    const long read_mask = sy_old_mask(mask, 8);
    const long wrong_size = sy_old_mask(&mask[1], 7);
    (void)sigprocmask(SIG_SETMASK, &before, NULL);
    printf("mask %ld %ld %lx %lx\n", read_mask, wrong_size, mask[0], mask[1]);
    (void)fflush(stdout);
    const pid_t child = fork();
    if (child == 0)
    {
        sy_exit(42);
    }
    int status = 0;
    (void)waitpid(child, &status, 0);
    printf("exit %d %d\n", WIFEXITED(status) ? 1 : 0, WEXITSTATUS(status));
    printf("crowded %ld %ld %ld\n", sy_crowded(1, 2, 0.75, 1.5, 0), sy_crowded(-12345, 678901, 2.5, -1.25, 5), sy_crowded(1L << 40, -(1L << 33), 1e3, 3.25, 9));
    printf("once %ld\n", sy_once());
    printf("chosen %ld %ld %ld\n", sy_chosen(fd, 0, 10), sy_chosen(fd, 1, 20), sy_chosen(fd, 3, 30));
    struct SyResults r;
    memset(&r, 1, sizeof(r));
    volatile long watched = 3;
    sy_results(&r, &watched);
    sy_ignored();
    printf("results %d %d %d %u %u %ld %ld\n", r.first, r.second, r.third, r.fourth, r.fifth, (long)r.sixth, watched);
    printf("bound %ld", sy_bound(fd, text));
    printf(" %02x%02x%02x\n", (unsigned char)text[0], (unsigned char)text[1], (unsigned char)text[2]);
    printf("scopes %ld\n", sy_scopes(fd));
    unsigned long at[3][4] = { { 0u } };
    pthread_t threads[2];
    (void)pthread_barrier_init(&together, NULL, 2u);
    for (int i = 0; i < 2; i += 1)
    {
        if (pthread_create(&threads[i], NULL, in_thread, at[i]) != 0)
        {
            return 3;
        }
    }
    for (int i = 0; i < 2; i += 1)
    {
        (void)pthread_join(threads[i], NULL);
    }
    at[2][0] = sy_thread();
    printf("threads %d", at[0][0] != at[1][0] && at[0][0] != at[2][0] && at[1][0] != at[2][0] && at[2][0] == (unsigned long)pthread_self());
    for (int i = 0; i < 2; i += 1)
    {
        printf(" %lu %lu %ld", at[i][1], at[i][2], (long)at[i][3]);
    }
    printf(" %d %ld\n", sy_thread_self(), sy_thread_crowded(-1, 20, 300, -4000, 50000, 600000));
    free(bytes);
    (void)fclose(file);
    return 0;
}
