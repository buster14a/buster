// A musttail return through an indexed table (#4245): step_a and step_b jump through steps[picks++ & 1], the index
// side effect and the first argument's (ticks++) each made once, before the callee's body, at every one of 200,000
// jumps with the stack kept near the first frame (near). run(10) is 200210410028, clang 23.1's at -O0, at -O2 with
// -fwrapv and under its undefined-behaviour sanitizer.
static char* top;
static long near(void) { char here; long d = top - &here; return d < 8192 && d > -8192; }
typedef long step_fn(long n, long acc);
static long step_a(long n, long acc);
static long step_b(long n, long acc);
static step_fn* steps[2] = { step_a, step_b };
static long picks;
static long ticks;
static long step_a(long n, long acc) { if (n == 0) return near() ? acc + picks * 1000000 + ticks * 1000 : -1; __attribute__((musttail)) return steps[(picks++ & 1)]((ticks++, n - 1), acc + 1); }
static long step_b(long n, long acc) { if (n == 0) return near() ? acc + picks * 1000000 + ticks * 1000 : -1; __attribute__((musttail)) return steps[(picks++ & 1)]((ticks++, n - 1), acc + 3); }
long run(long x)
{
    char mark;
    top = &mark;
    picks = 0;
    ticks = 0;
    return step_a(200000 + (x & 15), x);
}
