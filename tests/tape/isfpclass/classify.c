// __builtin_isfpclass (#4253) of a float and a double of every class, with integer
// constant expression masks: each class's own bit, several bits, none and all, an
// enumerator's, a sizeof's and a conditional's. The mask bits are LLVM's FPClassTest:
// 1 signaling NaN, 2 quiet NaN, 4 -infinity, 8 -normal, 16 -subnormal, 32 -zero,
// 64 +zero, 128 +subnormal, 256 +normal, 512 +infinity (the NaN bits take either sign).
enum E
{
    M_NORMAL = 256,
    M_SUBNORM = 128 + 16
};
static unsigned long h;
static void mix(long v)
{
    h = (h ^ (unsigned long)v) * 1099511628211UL;
}
static int calls;
static double counted(double x)
{
    calls += 1;
    return x;
}
static float floats(long n, int i)
{
    static const unsigned int bits[] = { 0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u, 0x00400000u, 0x80800000u,
                                         0x3fc00000u, 0xbfc00000u, 0x7f800000u, 0xff800000u, 0x7f800001u, 0xff800001u,
                                         0x7fc00000u, 0xffc00000u };
    union { unsigned int u; float f; } v = { bits[(unsigned long)(n + i) % 14u] };
    return v.f;
}
static double doubles(long n, int i)
{
    static const unsigned long bits[] = { 0x0000000000000000UL, 0x8000000000000000UL, 0x0000000000000001UL, 0x8000000000000001UL,
                                          0x0008000000000000UL, 0x8010000000000000UL, 0x3ff8000000000000UL, 0xbff8000000000000UL,
                                          0x7ff0000000000000UL, 0xfff0000000000000UL, 0x7ff0000000000001UL, 0xfff0000000000001UL,
                                          0x7ff8000000000000UL, 0xfff8000000000000UL };
    union { unsigned long u; double d; } v = { bits[(unsigned long)(n + i) % 14u] };
    return v.d;
}
static void each(double x, float f)
{
    mix(__builtin_isfpclass(x, 0) + 2 * __builtin_isfpclass(x, 1) + 4 * __builtin_isfpclass(x, 2) + 8 * __builtin_isfpclass(x, 3) +
        16 * __builtin_isfpclass(x, 4) + 32 * __builtin_isfpclass(x, 8) + 64 * __builtin_isfpclass(x, 16) + 128 * __builtin_isfpclass(x, 32) +
        256 * __builtin_isfpclass(x, 64) + 512 * __builtin_isfpclass(x, 128) + 1024 * __builtin_isfpclass(x, 256) +
        2048 * __builtin_isfpclass(x, 512) + 4096 * __builtin_isfpclass(x, 1023) + 8192 * __builtin_isfpclass(x, 0x60) +
        16384 * __builtin_isfpclass(x, 0x90) + 32768 * __builtin_isfpclass(x, 0x108));
    mix(__builtin_isfpclass(f, 0) + 2 * __builtin_isfpclass(f, 1) + 4 * __builtin_isfpclass(f, 2) + 8 * __builtin_isfpclass(f, 3) +
        16 * __builtin_isfpclass(f, 4) + 32 * __builtin_isfpclass(f, 8) + 64 * __builtin_isfpclass(f, 16) + 128 * __builtin_isfpclass(f, 32) +
        256 * __builtin_isfpclass(f, 64) + 512 * __builtin_isfpclass(f, 128) + 1024 * __builtin_isfpclass(f, 256) +
        2048 * __builtin_isfpclass(f, 512) + 4096 * __builtin_isfpclass(f, 1023) + 8192 * __builtin_isfpclass(f, 0x60) +
        16384 * __builtin_isfpclass(f, 0x90) + 32768 * __builtin_isfpclass(f, 0x108));
    mix(__builtin_isfpclass(x, (1 + 2)) + 2 * __builtin_isfpclass(x, sizeof(int) - 1) + 4 * __builtin_isfpclass(x, M_NORMAL) +
        8 * __builtin_isfpclass(x, M_SUBNORM) + 16 * __builtin_isfpclass(x, (1 ? 512 : 4)) + 32 * __builtin_isfpclass(x, ((3))) +
        64 * __builtin_isfpclass(f, (unsigned char)127) + 128 * __builtin_isfpclass(f, (_Bool)0) +
        256 * __builtin_isfpclass(f, 'a') + 512 * __builtin_isfpclass(x, (long)8) + 1024 * __builtin_isfpclass(x, sizeof(double)));
    mix(__builtin_isfpclass(counted(x), 1023) + calls * 2 + (long)sizeof(__builtin_isfpclass(x, 3)) +
        _Generic(__builtin_isfpclass(f, 3), int: 100, default: 0));
    if (__builtin_isfpclass(x, 512 + 4))
    {
        mix(7);
    }
    mix(__builtin_isfpclass(1.5, 256) + 2 * __builtin_isfpclass(-0.0f, 32) + 4 * __builtin_isfpclass(0x1p-1074, 128) +
        8 * __builtin_isfpclass(-2.5f, 8));
}
long run(long n)
{
    h = 14695981039346656037UL;
    calls = 0;
    for (int i = 0; i < 14; i += 1)
    {
        each(doubles(n, i), floats(n, i));
    }
    mix(n);
    return (long)(h >> 1) + calls;
}
