// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Vectors of more than 64 bytes (#5573), which are in memory: 128, 256 and 4,096 bytes, the most that there is. Their arithmetic, comparisons,
// casts, shuffles and lanes, how they are passed and returned, and their alignment, which is their size, as objects with static, thread and
// automatic storage and as members. Every operand is defined, as in vector_arith.c.

#define VL_STORE(value)                          \
    do                                           \
    {                                            \
        *(__typeof__(value)*)(void*)out = value; \
        out += sizeof(value);                    \
    } while (0)

// Reads two vectors and a vector of counts or divisors that are positive and less than the lanes' width, and writes the results one behind
// the other.
#define VL_COMMON(name, type, bytes)                                                       \
    typedef type name __attribute__((vector_size(bytes)));                                 \
    unsigned char* name##_common(const name* x, const name* y, type s, unsigned char* out) \
    {                                                                                      \
        name a = *x, b = *y;                                                               \
        name c = a + b * s;                                                                \
        VL_STORE(a + b);                                                                   \
        VL_STORE(a - b);                                                                   \
        VL_STORE(a * b);                                                                   \
        VL_STORE(-a);                                                                      \
        VL_STORE(s - a);                                                                   \
        VL_STORE(a == b);                                                                  \
        VL_STORE(a != b);                                                                  \
        VL_STORE(a < b);                                                                   \
        VL_STORE(a <= s);                                                                  \
        VL_STORE(a > b);                                                                   \
        VL_STORE(s >= b);                                                                  \
        c += a;                                                                            \
        c *= b;                                                                            \
        c -= s;                                                                            \
        c[sizeof(c) / sizeof(c[0]) - 1] = s;                                               \
        VL_STORE(c);                                                                       \
        return out;                                                                        \
    }

// The highest count of a shift, which is undefined from the lane's width on.
#define VL_TOP(type) ((type)(8 * sizeof(type) - 1))

#define VL_INTEGER(name, type, bytes)                                                                     \
    VL_COMMON(name, type, bytes)                                                                          \
    unsigned char* name##_integer(const name* x, const name* y, const name* z, int s, unsigned char* out) \
    {                                                                                                     \
        name a = *x, b = *y, n = *z;                                                                      \
        VL_STORE(a / n);                                                                                  \
        VL_STORE(a % n);                                                                                  \
        VL_STORE(a & b);                                                                                  \
        VL_STORE(a | b);                                                                                  \
        VL_STORE(a ^ b);                                                                                  \
        VL_STORE(~a);                                                                                     \
        VL_STORE((a & 15) << (n & VL_TOP(type)));                                                         \
        VL_STORE(a >> (n & VL_TOP(type)));                                                                \
        VL_STORE((a & 15) << (s & (int)VL_TOP(type)));                                                    \
        VL_STORE(a >> (s & (int)VL_TOP(type)));                                                           \
        VL_STORE(a >> 1);                                                                                 \
        a /= n;                                                                                           \
        a |= b;                                                                                           \
        a ^= n;                                                                                           \
        VL_STORE(a);                                                                                      \
        return out;                                                                                       \
    }

#define VL_FLOATING(name, type, bytes)                                               \
    VL_COMMON(name, type, bytes)                                                     \
    unsigned char* name##_floating(const name* x, const name* y, unsigned char* out) \
    {                                                                                \
        name a = *x, b = *y;                                                         \
        VL_STORE(a / b);                                                             \
        VL_STORE(2 / b);                                                             \
        a /= b;                                                                      \
        VL_STORE(a * 0.5 + (type)0.25);                                              \
        return out;                                                                  \
    }

VL_INTEGER(VlC128, signed char, 128)
VL_INTEGER(VlUc256, unsigned char, 256)
VL_INTEGER(VlS256, short, 256)
VL_INTEGER(VlUs128, unsigned short, 128)
VL_INTEGER(VlI128, int, 128)
VL_INTEGER(VlU256, unsigned, 256)
VL_INTEGER(VlL256, long, 256)
VL_INTEGER(VlUl128, unsigned long, 128)
VL_FLOATING(VlF128, float, 128)
VL_FLOATING(VlF256, float, 256)
VL_FLOATING(VlD128, double, 128)
VL_FLOATING(VlD256, double, 256)

// The most bytes, and the greatest alignment.
typedef int VlI4096 __attribute__((vector_size(4096)));
int vl_most(int s, int i)
{
    VlI4096 a = { 1, 2, 3 };
    VlI4096 b = a * s + 5;
    b[i] -= 7;
    b ^= a << 1;
    return b[0] + b[1] * 3 + b[1023] * 5 + b[i] * 7 + (int)sizeof(b) + (((long)&b & 4095) == 0);
}

// Casts and shuffles.
unsigned char* vl_casts(const VlI128* x, unsigned char* out)
{
    VlI128 a = *x;
    VL_STORE((VlUs128)a);
    VL_STORE((VlF128)a == (VlF128)(a + 1));
    VL_STORE(__builtin_shufflevector(a, a + 1, 0, 33, 2, 35, 4, 37, 6, 39, 8, 41, 10, 43, 12, 45, 14, 47, 16, 49, 18, 51, 20, 53, 22, 55, 24, 57, 26, 59, 28, 61, 30, 63));
    return out;
}

// Calls, with other arguments around them.
VlI128 vl_pass(int a, VlI128 b, double c, VlD256 d, long e, VlI128 f)
{
    return b * a + f + (int)c + (int)d[31] + (int)e;
}
static __attribute__((noinline)) VlL256 vl_pass_static(VlL256 a, long b)
{
    a[3] += b;
    return a;
}
int vl_calls(int i)
{
    VlI128 a = { 1, 2, 3, 4 };
    VlD256 d = { 0 };
    d[31] = 9;
    a[31] = 5;
    VlI128 r = vl_pass(i + 2, a, 6.5, d, 8, a + 10);
    VlL256 l = { 1, 2, 3, 4 };
    l = vl_pass_static(vl_pass_static(l, 5), 6);
    return r[i] + r[31] * 100 + (int)l[3] * 10000 + (int)l[i];
}
int vl_variadic(int count, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, count);
    int sum = 0;
    for (int k = 0; k < count; k += 1)
    {
        sum += __builtin_va_arg(ap, int);
        sum += __builtin_va_arg(ap, VlI128)[31 - k * 30];
    }
    __builtin_va_end(ap);
    return sum;
}

// Objects, members and what lies between them.
char vl_first = 1;
VlI128 vl_object = { 1, 2, 3 };
char vl_second = 2;
static VlD256 vl_zero;
__thread char vl_thread_first = 3;
__thread VlI128 vl_thread = { 4, 5, 6 };
struct vl_record
{
    char lead;
    VlI128 whole;
    char behind;
    VlD256 pair[2];
};
struct vl_record vl_static_record = { 1, { 2, 3 }, 4, { { 5 }, { 6, 7 } } };

int vl_objects(int i)
{
    char lead = 1;
    struct vl_record r = vl_static_record;
    VlI128 a = vl_object, *p = &a;
    char behind = 2;
    r.whole = a + r.whole;
    r.pair[1][31] = i;
    vl_thread[i] += 1;
    vl_zero[i] = 3;
    int aligned = ((long)&vl_object % 128 == 0) + ((long)&vl_zero % 256 == 0) * 2 + ((long)&vl_thread % 128 == 0) * 4 + ((long)&r % 256 == 0) * 8 + ((long)&a % 128 == 0) * 16 +
                  ((long)&vl_static_record % 256 == 0) * 32;
    return aligned + (int)(sizeof(struct vl_record) + _Alignof(struct vl_record) * 3 + __builtin_offsetof(struct vl_record, behind) * 5 + __builtin_offsetof(struct vl_record, pair) * 7) +
           r.whole[i] + (int)r.pair[1][1] + (int)r.pair[1][31] + (*p)[i] + vl_thread[i] + (int)vl_zero[i] + (int)vl_zero[31] + lead + behind + vl_first + vl_second + vl_thread_first;
}
