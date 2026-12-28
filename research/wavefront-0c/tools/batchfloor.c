// The least that one batch can cost: a fresh process that reads each input and each header once and writes objects of the same sizes, and compiles nothing.
//   batchfloor LIST   LIST: lines "R path" (read whole) and "W name bytes" (create or overwrite, write, close), in the order of the real compile.
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static char list[4 << 20];
static char buf[4 << 20];
int main(int argc, char** argv)
{
    const int l = argc > 1 ? open(argv[1], O_RDONLY) : -1;
    const ssize_t n = l >= 0 ? read(l, list, sizeof(list) - 1u) : -1;
    if (n <= 0)
    {
        return 1;
    }
    close(l);
    for (char* p = list; *p != '\0';)
    {
        char* const e = strchr(p, '\n');
        *e = '\0';
        if (*p == 'R')
        {
            const int f = open(p + 2, O_RDONLY | O_CLOEXEC);
            if (f < 0 || read(f, buf, sizeof(buf)) < 0)
            {
                return 2;
            }
            close(f);
        }
        else
        {
            char* const s = strrchr(p, ' ');
            *s = '\0';
            const int f = open(p + 2, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
            const size_t z = (size_t)atol(s + 1);
            if (f < 0 || write(f, buf, z) != (ssize_t)z)
            {
                return 3;
            }
            close(f);
        }
        p = e + 1;
    }
    _exit(0);
}
