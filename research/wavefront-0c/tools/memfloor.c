// memfloor.c: what a fresh static process costs that touches H huge pages and P small ones, without any other work.
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <string.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec * 1e-6; }
static int cmp(const void* a, const void* b) { const double x = *(const double*)a, y = *(const double*)b; return x < y ? -1 : x > y; }
int main(int argc, char** argv)
{
    const int h = argc > 1 ? atoi(argv[1]) : 0;
    const int p = argc > 2 ? atoi(argv[2]) : 0;
    if (argc > 3)
    {
        char* const m = mmap(NULL, (size_t)(h + 2) << 21, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        char* const a = (char*)(((uintptr_t)m + (1u << 21) - 1u) & ~(uintptr_t)((1u << 21) - 1u));
        if (h > 0) (void)madvise(a, (size_t)h << 21, MADV_HUGEPAGE);
        for (int i = 0; i < h; i += 1) a[(size_t)i << 21] = 1;
        char* const s = mmap(NULL, (size_t)(p + 1) << 12, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        (void)madvise(s, (size_t)(p + 1) << 12, MADV_NOHUGEPAGE);
        for (int i = 0; i < p; i += 1) s[(size_t)i << 12] = 1;
        _exit(0);
    }
    double t[201];
    for (int i = 0; i < 201; i += 1)
    {
        const double a = now();
        const pid_t c = vfork();
        if (c == 0) { execl("/proc/self/exe", argv[0], argc > 1 ? argv[1] : "0", argc > 2 ? argv[2] : "0", "x", (char*)NULL); _exit(9); }
        int st; waitpid(c, &st, 0);
        t[i] = now() - a;
    }
    qsort(t, 201, sizeof(t[0]), cmp);
    printf("huge %d small %d: min %.3f med %.3f ms\n", h, p, t[0], t[100]);
    return 0;
}
