// typeof of an expression (and of a chain of type names) in a _Generic association's type (#4622): read ahead
// at its token, the association's type name read again (tape_cc_typeof_generic_type), in the scan that chooses
// and in the engine's read of each association again.
long gv = 9;
long run(long x)
{
    long *p = &x;
    long total = _Generic(x, typeof(gv): 11, default: 22);
    total += _Generic((int)x, typeof(gv): 33, default: 44) * 10;
    total += _Generic(p, typeof(gv) *: 5, default: 6) * 100;
    total += _Generic(x, typeof(typeof(long)): 7, default: 8) * 1000;
    total += _Generic(x + 1, typeof(gv * 2): 3, int: 4, default: 5) * 10000;
    total += _Generic(x, int: 1, typeof(gv): 2, typeof(char): 3, default: 4) * 100000;
    return total;
}
