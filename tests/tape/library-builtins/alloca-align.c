// __builtin_alloca_with_align and the uninitialized allocas on the tape path (#4253): room made as
// __builtin_alloca's is, the address rounded up to the alignment (in bits, as clang's and the full
// pipeline's: 512 bits is 64 bytes; past 16 bytes the room grown by it less 16). The uninitialized forms
// make the same room; nothing here reads what no write made.
static unsigned long h;

static void mix(long v)
{
    h = (h ^ (unsigned long)v) * 1099511628211UL;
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

long run(long n)
{
    char* p = __builtin_alloca_with_align((unsigned long)(n + 10), 512);
    fill(p, n + 10, 'a');
    mix((long)((unsigned long)p & 63UL));
    mix(sum(p, n + 10));
    char* q = __builtin_alloca_with_align((unsigned long)(n + 3), 256);
    fill(q, n + 3, 'b');
    mix((long)((unsigned long)q & 31UL));
    mix(sum(q, n + 3));
    char* r = __builtin_alloca_with_align(13, 128);
    fill(r, 13, 'c');
    mix((long)((unsigned long)r & 15UL));
    mix(sum(r, 13));
    char* u = __builtin_alloca_uninitialized((unsigned long)(n + 5));
    fill(u, n + 5, 'u');
    mix((long)((unsigned long)u & 15UL));
    mix(sum(u, n + 5));
    char* v = __builtin_alloca_with_align_uninitialized(21, 256);
    fill(v, 21, 'v');
    mix((long)((unsigned long)v & 31UL));
    mix(sum(v, 21));
    mix(p != q && q != r && r != u && u != v);
    return (long)(h >> 1);
}
