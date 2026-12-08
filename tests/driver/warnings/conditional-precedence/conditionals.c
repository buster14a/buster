long a(long x, long y) { return x + !y ? x : y; }
long b(long x, long y) { return x | !y ? x : y; }
long c(long x, long y) { return x << (y == 1) ? x : y; }
long d(long x, _Bool y) { return x - y ? x : y; }
long e(char *p, char *q) { return p - q ? 1 : 2; }
long f(long x, long y) { return x % (y && x) ? x : y; }
long g(long x, long y) { return x & (y == 1) ? x : y; }
long h(long x, long y) { return x + !y ? x : y ? 1 : 2; }
long i(long x, long y) { return x + y + !y ? x : y; }
long j(long x, long y) { return x / (_Bool)y ? x : y; }
long k(long x, long y) { if (x * !y ? x : y) return 1; return x + !y ? x : (x - !y ? 1 : 2); }
long l(long x, char *p) { return x + p ? 1 : 2; }
long m(long x, long y) { long z = x >> !y ? x : y; return z; }
long n(long x, long y) { return x ^ !y ? x : y; }
long o(long x, long y) { return x * +(y == 1) ? x : y; }
long p(long x, long y) { return x * -(y == 1) ? x : y; }
long q(long x, long y) { return (x + !y) ? x : y; }
long r(long x, long y) { return x + (long)!y ? x : y; }
long s(long x, long y) { return x + !y ?: y; }
long t(long x, long y) { return x && y + !y ? x : y; }
long u(long x, long y) { return x + (y = !x) ? x : y; }
long v(long x) { char w[4]; return x + w ? 1 : 2; }
long w(long x, long y) { return x + (!y) ? x : y; }
long z(long x, long y) { return x + !y ? x : y + !x ? 1 : 2; }
