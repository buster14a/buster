// Library builtins (#4253): __builtin_memset, memcpy, memmove, strlen, strcpy, abs and labs called as the library
// functions this unit defines before them, with each builtin's prototype converting its arguments. (Their bodies have
// no other effect: clang -O2 makes some of the calls inline.)
static unsigned long h;
static void mix(long v)
{
    h = (h ^ (unsigned long)v) * 1099511628211UL;
}
void* memset(void* d, int c, unsigned long n)
{
    volatile unsigned char* p = d;
    for (unsigned long i = 0; i < n; i += 1)
    {
        p[i] = (unsigned char)c;
    }
    return d;
}
void* memcpy(void* restrict d, const void* restrict s, unsigned long n)
{
    volatile unsigned char* p = d;
    const volatile unsigned char* q = s;
    for (unsigned long i = 0; i < n; i += 1)
    {
        p[i] = q[i];
    }
    return d;
}
void* memmove(void* d, const void* s, unsigned long n)
{
    unsigned char t[64];
    volatile unsigned char* p = d;
    const volatile unsigned char* q = s;
    for (unsigned long i = 0; i < n; i += 1)
    {
        t[i] = q[i];
    }
    for (unsigned long i = 0; i < n; i += 1)
    {
        p[i] = t[i];
    }
    return d;
}
unsigned long strlen(const char* s)
{
    const volatile char* p = s;
    unsigned long n = 0;
    while (p[n] != 0)
    {
        n += 1;
    }
    return n;
}
char* strcpy(char* restrict d, const char* restrict s)
{
    volatile char* p = d;
    const volatile char* q = s;
    unsigned long i = 0;
    do
    {
        p[i] = q[i];
        i += 1;
    }
    while (q[i - 1u] != 0);
    return d;
}
int abs(int x)
{
    return x < 0 ? -x : x;
}
long labs(long x)
{
    return x < 0 ? -x : x;
}
long run(long n)
{
    char a[40];
    char b[40];
    char* const end = __builtin_memset(a, 'a' + (int)(n % 5), 20);
    a[20] = 0;
    mix(end == a);
    mix((long)__builtin_strlen(a));
    // The prototype converts: a char's fill value to int, a short's length to unsigned long.
    short count = (short)(n + 3);
    __builtin_memcpy(b, a, count);
    b[count] = 0;
    mix((long)__builtin_strlen(b));
    __builtin_memmove(a + 2, a, 10);
    mix(a[11]);
    mix(__builtin_strcpy(b + 1, "tape") == b + 1);
    mix(b[0] + b[1] * 3 + b[4] * 5);
    mix(__builtin_abs((int)-n));
    mix(__builtin_labs(-n * 1000000007L));
    mix(__builtin_abs((char)(n - 9)));
    long r = 0;
    for (long i = 0; i < n; i += 1)
    {
        r += (long)__builtin_strlen(a + i) + __builtin_abs((int)(i - n));
    }
    mix(r);
    return (long)(h >> 1);
}
