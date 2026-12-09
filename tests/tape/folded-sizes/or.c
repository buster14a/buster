// `1 || g` names an object in the operand the short circuit skips: no integer constant expression, which a file-scope
// array folds with -Wgnu-folding-constant (#4671).
int g;
int a[1 || g];
long run(long x)
{
    return x + (long)sizeof(a);
}
