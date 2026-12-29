// dirs.c DIR...: what the system calls of an include search cost here, in cycles at 5.5 GHz: medians of 400 calls
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <stdint.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e9 + (double)t.tv_nsec; }
static int cmp(const void* a, const void* b) { double x = *(const double*)a, y = *(const double*)b; return (x > y) - (x < y); }
#define N 400
static double T[N];
#define M(name, before, body, after) do { for (int i = 0; i < N; i++) { before; double t0 = now(); body; T[i] = now() - t0; after; } qsort(T, N, sizeof(double), cmp); printf(" %s %.0f", name, T[N / 2] * 5.5); } while (0)
struct ld { uint64_t ino; int64_t off; unsigned short len; unsigned char type; char name[]; };
int main(int argc, char** argv)
{
    static char buf[32768]; struct stat st;
    M("clock", , , ); printf("\n");
    for (int a = 1; a < argc; a++)
    {
        int d = open(argv[a], O_RDONLY | O_DIRECTORY | O_CLOEXEC); if (d < 0) { printf("%s: none", argv[a]); M("open fails", , (void)!open(argv[a], O_RDONLY | O_DIRECTORY), ); printf("\n"); continue; }
        fstat(d, &st); long n = 0, r; char file[300] = ""; 
        while ((r = syscall(SYS_getdents64, d, buf, sizeof(buf))) > 0) for (long p = 0; p < r;) { struct ld* e = (struct ld*)(buf + p); n++; if (e->type == DT_REG) strcpy(file, e->name); p += e->len; }
        printf("%s: %ld entries, st_size %ld:", argv[a], n, (long)st.st_size);
        int f = -1;
        M("open dir", , f = open(argv[a], O_RDONLY | O_CLOEXEC | O_DIRECTORY), close(f));
        M("close", f = open(argv[a], O_RDONLY | O_CLOEXEC | O_DIRECTORY), close(f), );
        M("fstat", , fstat(d, &st), );
        M("miss", , (void)!openat(d, "no-such-header.h", O_RDONLY), );
        M("miss sub", , (void)!openat(d, "bits/no-such-header.h", O_RDONLY), );
        M("list", lseek(d, 0, SEEK_SET), while (syscall(SYS_getdents64, d, buf, sizeof(buf)) > 0) {}, );
        M("list1", lseek(d, 0, SEEK_SET), (void)!syscall(SYS_getdents64, d, buf, sizeof(buf)), );
        if (file[0]) { M("hit", , f = openat(d, file, O_RDONLY), close(f)); f = openat(d, file, O_RDONLY); fstat(f, &st); M("fstat file", , fstat(f, &st), ); long z = st.st_size < 32768 ? st.st_size : 32768; M("read", lseek(f, 0, SEEK_SET), (void)!read(f, buf, (size_t)z), ); printf(" (%ld bytes)", z); close(f); }
        M("access", , (void)!access(argv[a], R_OK), );
        printf("\n"); close(d);
    }
    return 0;
}
