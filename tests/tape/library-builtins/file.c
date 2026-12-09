// __builtin_fprintf in a block reads the file scope's FILE, as clang's builtin does (#4253), and its format is
// fprintf's.
typedef struct F FILE;
int f(FILE* p, int x)
{
    return __builtin_fprintf(p, "%d\n", x);
}
