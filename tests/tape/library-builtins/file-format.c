// __builtin_fprintf's format is fprintf's: a double for %d is -Wformat (#4253).
typedef struct F FILE;
int f(FILE* p)
{
    return __builtin_fprintf(p, "%d\n", 1.5);
}
