// A conditional's skipped arm calls a function: a typedef at file scope folds it with -Wgnu-folding-constant (#4671).
int f(void);
typedef int array[0 ? f() : 2];
long run(long x)
{
    return x + (long)sizeof(array);
}
