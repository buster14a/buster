// __builtin_alloca on the tape path (#4253): the frame makes its room below the stack pointer, rounded to 16
// as clang -O0's dynamic alloca does, freed at the function's exit: allocations in a loop pile up, one in a
// block stays usable past it, one jumped over is never made, and a call's stack arguments (stored below the
// stack pointer) never overwrite one. Its size is evaluated once (sizeof's operand is unevaluated), and a
// dead branch makes none.
static unsigned long h;

static void mix(long v)
{
    h = (h ^ (unsigned long)v) * 1099511628211UL;
}

static long many(long a, long b, long c, long d, long e, long f, long g, long i)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + i * 8;
}

static void fill(char* p, long n, char ch)
{
    for (long i = 0; i < n; i += 1)
    {
        p[i] = ch;
    }
}

static long sum(const char* p, long n)
{
    long s = 0;
    for (long i = 0; i < n; i += 1)
    {
        s += p[i];
    }
    return s;
}

static long sized(long n)
{
    char* p = __builtin_alloca((unsigned long)n);
    fill(p, n, 'a');
    return sum(p, n) + (long)((unsigned long)p & 15UL);
}

static char* saved;

static long early(long n)
{
    char* p = __builtin_alloca((unsigned long)n);
    fill(p, n, 'r');
    if (n > 3)
    {
        return p[3];
    }
    return p[0];
}

long run(long n)
{
    mix(sized(1));
    mix(sized(7));
    mix(sized(40));
    mix(sized(n + 3));
    mix(early(2));
    mix(early(9));
    // A loop's allocations pile up: each stays made, in decreasing order, and readable.
    char* ptrs[4];
    for (long i = 0; i < 4; i += 1)
    {
        char* p = __builtin_alloca(24);
        fill(p, 24, (char)('0' + i));
        ptrs[i] = p;
    }
    for (long i = 0; i < 4; i += 1)
    {
        mix(ptrs[i] < ptrs[0]);
        mix(sum(ptrs[i], 24));
    }
    // One in a block is usable past it: freed at the function's exit, not the block's.
    {
        char* r = __builtin_alloca(16);
        fill(r, 16, 'x');
        saved = r;
    }
    mix(saved[0] + saved[15]);
    char* t = __builtin_alloca(16);
    fill(t, 16, 'y');
    mix(saved != t);
    mix(t[0]);
    // A call with stack arguments stores them below the stack pointer: no allocation is overwritten.
    char* p = __builtin_alloca(32);
    fill(p, 32, 'y');
    long v = many(1, 2, 3, 4, 5, 6, 7, 8);
    char* q = __builtin_alloca(48);
    fill(q, 48, 'z');
    long w = many(v, 1, 1, 1, 1, 1, 1, 1);
    mix(v + w);
    mix(sum(p, 32) + sum(q, 48));
    // A goto past the allocation doesn't make it; out of its block keeps what's made.
    char* g = 0;
    goto over;
    g = __builtin_alloca(16);
over:;
    char* e = __builtin_alloca(16);
    fill(e, 16, 'z');
    g = e;
    goto out;
    fill(g, 16, 'w');
out:
    mix(g[0]);
    // sizeof's operand is unevaluated: no room is made for it (and an increment there is
    // -Wunevaluated-expression's, where the path leaves as it does for any such operand).
    long m = n;
    mix((long)sizeof(__builtin_alloca((unsigned long)m)));
    mix(m == n);
    // A dead branch makes none.
    char* dead = 0;
    if (0)
    {
        dead = __builtin_alloca(16);
    }
    mix(dead == 0);
    // Odd sizes, zero included, stay 16-aligned.
    long mods = 0;
    for (long i = 0; i <= 33; i += 1)
    {
        char* z = __builtin_alloca((unsigned long)i);
        mods += (long)((unsigned long)z & 15UL);
    }
    mix(mods);
    // In a statement expression, and as a nested call's argument.
    char* a = ({ char* s = __builtin_alloca((unsigned long)(n + 9)); fill(s, n + 9, 's'); s; });
    mix(a[0] + (long)((unsigned long)a & 15UL));
    return (long)(h >> 1);
}
