// A block's static array can't be variable: `0 && g` folds with -Wgnu-folding-constant (#4671).
int g;
long run(long x)
{
    static int a[(0 && g) + 2];
    return x + (long)sizeof(a);
}
