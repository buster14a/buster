// typeof of an expression in a parameter's type (#4622): read ahead at its token, the declarator read again
// (tape_cc_typeof_retry_declarator): in definitions and declarations, a pointer's, a qualified one's, several in
// one list, a nested function pointer's, a typedef's function type, a chain of typeofs of type names, an unnamed
// parameter and a variadic one's first parameter.
long gv = 9;
static long twice(typeof(gv) p) { return p * 2; }
static long plus_one(typeof(gv + 1) p) { return p + 1; }
static long deref(typeof(gv) *p) { return *p + 1; }
static long qualified(const typeof(gv) p) { return p + 100; }
static long apply(long (*cb)(typeof(gv)), long v) { return cb(v) + 1000; }
static long unnamed(typeof(gv));
static long chained(typeof(typeof(typeof(long))) p) { return p + 10000; }
typedef long F(typeof(gv));
static long via_typedef(F *fp, long v) { return fp(v) + 100000; }
static long sized(int a[sizeof(typeof(gv))]) { return (long)sizeof(int[sizeof(typeof(gv))]) + a[0]; }
static long multi(typeof(gv) a, typeof(gv) *b, const typeof(gv + 2) c) { return a + *b + c + 1000000; }
long run(long x)
{
    long v = x;
    int a[8];
    a[0] = (int)x;
    F *fp = twice;
    long total = twice(x) * 3 + plus_one(x) * 10 + deref(&v) * 100 + qualified(x) * 7;
    total += apply(twice, x) + chained(x) + via_typedef(fp, x) + sized(a) * 13 + multi(x, &v, x) / 1000;
    return total;
}
