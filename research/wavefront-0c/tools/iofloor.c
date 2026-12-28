// The kernel's share of one batch: open, read and close every input, create or overwrite, write and close every object.
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(int c, char** a)
{
    // iofloor UNITS OBJDIR OUTDIR ROUNDS
    int fd = open(a[1], O_RDONLY); struct stat st; fstat(fd, &st); char* b = malloc(st.st_size + 1); if (read(fd, b, st.st_size) != st.st_size) return 1; close(fd);
    char* u[4096]; int n = 0; for (off_t i = 0; i < st.st_size; i += strlen(b + i) + 1) u[n++] = b + i;
    static char* obj[4096]; static size_t len[4096]; static char name[4096][256];
    for (int i = 0; i < n; i++) { char* s = strrchr(u[i], '/'); s = s ? s + 1 : u[i]; char p[4096]; snprintf(name[i], 256, "%.*so", (int)strlen(s) - 1, s); snprintf(p, sizeof p, "%s/%s", a[2], name[i]); int f = open(p, O_RDONLY); if (f < 0) { perror(p); return 1; } fstat(f, &st); obj[i] = malloc(st.st_size); len[i] = st.st_size; if (read(f, obj[i], len[i]) != (ssize_t)len[i]) return 1; close(f); }
    if (chdir(a[3])) return 1;
    static char buf[4 << 20]; int R = atoi(a[4]); double best = 1e9, sum = 0;
    for (int r = 0; r < R; r++) { double t = now(); for (int i = 0; i < n; i++) { int f = open(u[i], O_RDONLY); (void)!read(f, buf, sizeof buf); close(f); f = open(name[i], O_WRONLY | O_CREAT, 0644); fstat(f, &st); (void)!write(f, obj[i], len[i]); close(f); } t = now() - t; if (r) { sum += t; if (t < best) best = t; } }
    printf("files %d: min %.2f ms mean %.2f ms\n", n, best, sum / (R - 1)); return 0;
}
