// A block's array whose size `1 || g` only folds, with an initializer, which clang folds to a constant array with
// -Wgnu-folding-constant, as the full pipeline does (#4743): it leaves (#4671).
int g;
long run(long x)
{
    long a[1 || g] = { 0 };
    return x + a[0];
}
