// smaps PROGRAM ARGS...: runs it and prints, when it is about to exit, each mapping of it with resident memory: start, size, resident, private, in huge pages
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <unistd.h>
int main(int n, char** a)
{
    pid_t p = fork();
    if (!p) { ptrace(PTRACE_TRACEME, 0, 0, 0); raise(SIGSTOP); execv(a[1], a + 1); _exit(127); }
    int st; waitpid(p, &st, 0); ptrace(PTRACE_SETOPTIONS, p, 0, PTRACE_O_TRACEEXIT | PTRACE_O_EXITKILL); ptrace(PTRACE_CONT, p, 0, 0);
    while (waitpid(p, &st, 0) == p && !WIFEXITED(st))
    {
        if (st >> 8 == (SIGTRAP | (PTRACE_EVENT_EXIT << 8)))
        {
            char f[64], l[512], h[512] = ""; snprintf(f, sizeof f, "/proc/%d/smaps", p); FILE* s = fopen(f, "r"); long rss = 0, priv = 0, huge = 0, size = 0;
            while (fgets(l, sizeof l, s))
            {
                unsigned long x, y; long v;
                if (sscanf(l, "%lx-%lx", &x, &y) == 2 && strchr(l, '-') && strchr(l, '-') < strchr(l, ' ')) { strncpy(h, l, 500); h[strcspn(h, "\n")] = 0; size = (long)((y - x) >> 10); }
                else if (sscanf(l, "Rss: %ld", &v) == 1) rss = v;
                else if (sscanf(l, "Private_Dirty: %ld", &v) == 1) priv = v;
                else if (sscanf(l, "AnonHugePages: %ld", &v) == 1) huge = v;
                else if (!strncmp(l, "VmFlags:", 8)) { if (rss) printf("%8ld KB, resident %6ld, dirty %6ld, huge %6ld  %.110s\n", size, rss, priv, huge, h); rss = priv = huge = 0; }
            }
            fclose(s); ptrace(PTRACE_CONT, p, 0, 0);
        }
        else ptrace(PTRACE_CONT, p, 0, WIFSTOPPED(st) && WSTOPSIG(st) != SIGTRAP ? WSTOPSIG(st) : 0);
    }
    return 0;
}
