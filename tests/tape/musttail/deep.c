// A musttail return of each shape the path makes a jump (#4245): mutual recursion of static functions defined later,
// calls through a pointer in a local, through a pointer read from a table and from a record, a function whose homes
// are restored before the jump, a void one, and one in parentheses after __extension__; 200,000 deep, each checks
// that its stack stayed near the first frame. run(10) is 262398252933, clang 23.1's at -O0, at -O2 with -fwrapv and
// under its undefined-behaviour sanitizer.
static char* top;
static long near(void) { char here; long d = top - &here; return d < 8192 && d > -8192; }
static long odd(long n, long acc);
static long even(long n, long acc) { if (n == 0) return near() ? acc : -1; __attribute__((musttail)) return odd(n - 1, acc + 1); }
static long odd(long n, long acc) { if (n == 0) return near() ? acc * 2 : -1; __attribute__((musttail)) return even(n - 1, acc + 3); }
typedef long step_fn(long n, long acc);
static long step_a(long n, long acc);
static long step_b(long n, long acc);
static step_fn* const steps[2] = { step_a, step_b };
static long step_a(long n, long acc) { if (n == 0) return near() ? acc : -1; step_fn* next = steps[n & 1]; __attribute__((musttail)) return next(n - 1, acc + 1); }
static long step_b(long n, long acc) { if (n == 0) return near() ? acc : -1; step_fn* const* table = steps + (n & 1); __attribute__((musttail)) return (*table)(n - 1, acc + 3); }
static long helper(long x) { return x * 2 + 1; }
static long saved(long n, long acc) { long k = helper(n); long j = k ^ n; if (n == 0) return near() ? acc + k + j : -1; __attribute__((musttail)) return saved(n - 1, acc ^ k ^ j); }
struct cont { long (*next)(long, long, const struct cont*); long add; };
static long cont_a(long n, long acc, const struct cont* k) { if (n == 0) return near() ? acc : -1; __attribute__((musttail)) return k->next(n - 1, acc + k->add, k); }
static void counter(long n, long* out) { *out += n; if (n == 0) { *out = near() ? *out : -1; return; } __attribute__((musttail)) return counter(n - 1, out); }
static unsigned narrow(unsigned n, unsigned acc) { if (n == 0) return near() ? acc : 7u; __attribute__((musttail)) return __extension__ ((narrow(n - 1, acc * 3u + n))); }
long run(long x)
{
    char mark;
    top = &mark;
    long d = 200000 + (x & 15);
    struct cont k = { cont_a, 3 };
    long total = x;
    counter(d, &total);
    return even(d, x) + odd(d, x) * 3 + step_a(d, x) * 5 + saved(d, x) * 7 + cont_a(d, x, &k) * 11 + total * 13 + (long)narrow((unsigned)d, (unsigned)x) * 17;
}
