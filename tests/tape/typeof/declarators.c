// __auto_type's declarators (#4622): pointers and a pointer to a function around it, several declarators that deduce
// one type, attributes and _Alignas before it, and names of its object's spelling that aren't its object (#4623).
static long counter = 3;
static long twice(long v) { return v * 2; }
static long* counter_address(void) { return &counter; }
static void reset(long* p) { counter += *p; }

_Alignas(16) __auto_type file_aligned = 7L;
__auto_type *file_pointer = &counter, *file_other = &file_aligned;

struct pair { long m; long r; };

long run(long x)
{
    long y = x + 1;
    const double d = 2.5;
    __auto_type *p = &y;                        // long*
    __auto_type **pp = &p;                      // long**
    __auto_type const *q = &d;                  // const double*
    __auto_type *restrict r1 = &y;
    __auto_type (*fp)(long) = twice;            // long (*)(long)
    __auto_type *(*getter)(void) = counter_address;
    long values[3] = { 1, 2, 3 };
    __auto_type (*row)[3] = &values;            // long (*)[3]
    __auto_type a = x, b = x * 2;               // long, long
    const __auto_type c = 3, e = 4;             // const int
    __auto_type arr = values, at = &values[1];  // long*, long*
    __auto_type *pa = &y, *pb = &x;             // long*, long*
    _Alignas(32) __auto_type aligned = x * 1.5;
    __attribute__((unused)) static __auto_type kept = 11;
    long total = 0;
    {
        __attribute__((cleanup(reset))) __auto_type cleaned = x;
        total += cleaned;
    }
    // (#4623: the inner r is its own object; m and r name members.)
    __auto_type r = ({ __auto_type r = x * 2; r + 1; });
    struct pair s = { x, x + 5 };
    __auto_type m = s.m + s.r;
    __auto_type inner = ({ __auto_type *ip = &y; __auto_type (*ifp)(long) = twice; *ip + ifp(1); });
    total += *p + **pp + (long)(*q * 2) + *r1 + fp(x) + *getter() + (*row)[2] + a + b + c + e + arr[0] + *at + *pa + *pb;
    total += (long)aligned + kept + r + m + inner + file_aligned + *file_pointer + *file_other;
    total += (long)sizeof(*q) * 1000 + (long)sizeof(c) * 10000 + (long)sizeof(*row) * 100000 + (long)(((unsigned long)&aligned & 31) == 0) * 10000000;
    return total * 100 + counter;
}
