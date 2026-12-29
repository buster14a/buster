// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// vector_size in every place where a declaration or a type name can have it, and not only in a typedef at file scope (#5573): behind the
// declarator, between or in front of the specifiers, and in front of a later declarator of a list. One of the declarator's belongs
// to that declarator alone, one of the specifiers' to all. Each function returns what depends on the vector's size, its
// alignment and its lanes.
typedef int VpInt;
typedef int VpV __attribute__((vector_size(16)));
#define VP16 __attribute__((vector_size(16)))

// Objects at file scope.
int vp_suffix __attribute__((vector_size(16))) = { 1, 2, 3, 4 };
int VP16 vp_middle = { 5, 6, 7, 8 }, vp_second = { 9, 10, 11, 12 };
VP16 int vp_prefix = { 13, 14, 15, 16 };
static VP16 int vp_static = { 17, 18, 19, 20 };
static const int VP16 vp_const = { 21, 22, 23, 24 };
unsigned VP16 int vp_split = { 1, 2, 3, 4 };
int VP16 unsigned vp_split_again = { 1, 2, 3, 4 };
VpInt VP16 vp_named = { 25, 26, 27, 28 };
VpInt vp_named_suffix VP16 = { 29, 30, 31, 32 };
int vp_scalar = 33, vp_after VP16 = { 34, 35, 36, 37 }, VP16 vp_leading = { 38, 39, 40, 41 }, vp_scalar_again = 42;
int(vp_grouped) VP16 = { 43, 44, 45, 46 };
int(VP16 vp_grouped_inside) = { 47, 48, 49, 50 };
long long VP16 vp_long_long = { 51, 52 };
int VP16 vp_array[3] = { { 1, 2, 3, 4 }, { 5, 6, 7, 8 } };
int VP16 vp_counted[] = { { 1, 2, 3, 4 }, { 5, 6, 7, 8 } };
int VP16* vp_pointer = &vp_middle;
int VP16 (*vp_row)[3] = &vp_array;
int VP16 vp_tentative;
__thread int VP16 vp_thread = { 53, 54, 55, 56 };
extern int VP16 vp_later;
int vp_later VP16 = { 57, 58, 59, 60 };
int __attribute__((vector_size(sizeof(int) * 4), aligned(sizeof(int) * 8))) vp_aligned = { 61, 62, 63, 64 };
__typeof__(vp_scalar) VP16 vp_typeof = { 65, 66, 67, 68 };
__typeof__(vp_suffix[0]) __attribute__((vector_size(32))) vp_typeof_lane = { 69, 70, 71, 72, 73, 74, 75, 76 };
enum { VP_SIZE = 16 };
int vp_enumerated __attribute__((__vector_size__(VP_SIZE))) = { 77, 78, 79, 80 };

int vp_objects(int i)
{
    vp_tentative[i] = 81;
    return (int)(sizeof(vp_suffix) + sizeof(vp_middle) + sizeof(vp_second) + sizeof(vp_prefix) + sizeof(vp_static) + sizeof(vp_const) + sizeof(vp_named)) + vp_suffix[i] +
           vp_middle[i] + vp_second[i] + vp_prefix[i] + vp_static[i] + vp_const[i] + vp_named[i] + vp_named_suffix[i] + vp_tentative[i] + vp_tentative[(i + 1) & 3];
}

int vp_signs(int i)
{
    // The lanes are unsigned wherever `unsigned` stands.
    return ((vp_split - 5)[i] > 0u) + ((vp_split_again - 5)[i] > 0u) * 2 + (int)sizeof(vp_long_long[0]) * 4;
}

int vp_lists(int i)
{
    return (int)(sizeof(vp_scalar) + sizeof(vp_after) * 2 + sizeof(vp_leading) * 4 + sizeof(vp_scalar_again) * 8) + vp_scalar + vp_after[i] + vp_leading[i] + vp_scalar_again +
           vp_grouped[i] + vp_grouped_inside[i];
}

int vp_derived(int i)
{
    return (int)(sizeof(vp_array) + sizeof(vp_counted) * 2 + sizeof(vp_pointer) + sizeof(*vp_pointer) * 3 + sizeof(*vp_row)) + vp_array[1][i] + vp_counted[1][i] + (*vp_pointer)[i] +
           (*vp_row)[0][i] + vp_array[2][i];
}

int vp_others(int i)
{
    vp_thread[i] += 1;
    return vp_thread[i] + vp_later[i] + vp_aligned[i] + vp_typeof[i] + vp_typeof_lane[i + 4] + vp_enumerated[i] + (int)sizeof(vp_typeof_lane) + (((long)&vp_aligned & 31) == 0);
}

// Typedefs.
typedef VP16 int VpPrefix;
typedef int VP16 VpMiddle, *VpPointer, VpArray[2], VpFunction(int);
typedef int VpFirst VP16, VpPlain;
typedef __attribute__((vector_size(32), aligned(8))) short VpUnder;

int vp_typedefs(int i)
{
    typedef int VpLocal VP16;
    typedef long VP16 VpLocalMiddle, *VpLocalPointer;
    typedef int VpOne, VP16 VpLeading;
    typedef int VpAligned __attribute__((aligned(64))), VpNatural;
    VpLocal a = { 1, 2, 3, 4 };
    VpLocalMiddle b = { 5, 6 };
    VpLocalPointer p = &b;
    VpLeading c = { 7, 8, 9, 10 };
    return (int)(sizeof(VpPrefix) + sizeof(VpMiddle) + sizeof(VpPointer) + sizeof(VpArray) + sizeof(VpFirst) + sizeof(VpPlain) * 2 + sizeof(VpUnder) + _Alignof(VpUnder) + sizeof(VpOne)) +
           (int)(_Alignof(VpAligned) + _Alignof(VpNatural) * 16) + a[i] + (int)b[i & 1] + (int)(*p)[i & 1] + c[i];
}

// Members.
struct vp_members
{
    char lead;
    int suffix VP16;
    char between;
    VP16 int prefix, prefix_second;
    const VP16 int qualified;
    int number, mixed VP16, number_again;
    int VP16 array[2];
    int VP16* pointer;
    int VP16 (*function)(int);
    struct
    {
        short inner __attribute__((vector_size(8)));
    } nested;
    union
    {
        int lanes[4];
        int whole VP16;
    };
};
struct __attribute__((packed)) vp_packed
{
    char lead;
    int whole VP16;
};
struct vp_packed_member
{
    char lead;
    int whole __attribute__((vector_size(16), packed));
};

long vp_layout(void)
{
    return (long)(sizeof(struct vp_members) + __builtin_offsetof(struct vp_members, suffix) * 2 + __builtin_offsetof(struct vp_members, prefix_second) * 3 +
                  __builtin_offsetof(struct vp_members, mixed) * 5 + __builtin_offsetof(struct vp_members, number_again) * 7 + __builtin_offsetof(struct vp_members, array) * 11 +
                  __builtin_offsetof(struct vp_members, nested) * 13 + __builtin_offsetof(struct vp_members, whole) * 17 + sizeof(struct vp_packed) * 1009 +
                  sizeof(struct vp_packed_member) * 10007);
}

int vp_fields(int i)
{
    struct vp_members m = { 1, { 2, 3, 4, 5 }, 6, { 7, 8, 9, 10 }, { 11, 12, 13, 14 }, { 15, 16, 17, 18 }, 19, { 20, 21, 22, 23 }, 24, { { 25 }, { 26, 27, 28, 29 } } };
    struct vp_packed p = { 1, { 30, 31, 32, 33 } };
    m.nested.inner[i] = 34;
    m.whole[i] = 35;
    m.pointer = &m.prefix;
    return m.suffix[i] + m.prefix[i] + m.prefix_second[i] + m.qualified[i] + m.number + m.mixed[i] + m.number_again + m.array[1][i] + (*m.pointer)[i] + m.nested.inner[i] + m.lanes[i] +
           p.whole[i];
}

// Parameters and results.
int vp_named_parameter(int a VP16, int b, VP16 int c, int VP16 d, int VP16* e, int VP16 f[2], int i)
{
    return (int)(sizeof(a) + sizeof(b) + sizeof(c) + sizeof(d) + sizeof(*e) + sizeof(f[0])) + a[i] + b + c[i] + d[i] + (*e)[i] + f[1][i];
}

int vp_old_style(a, b, i) int a VP16, b;
VP16 int i;
{
    return (int)(sizeof(a) + sizeof(b) + sizeof(i)) + a[1] + b + i[2];
}

int vp_abstract(int VP16, int, int VP16*);
int VP16 vp_result(int);
VP16 int vp_result_prefix(int i)
{
    return (VpV){ i, i + 1, i + 2, i + 3 };
}
static inline __attribute__((always_inline, vector_size(16))) int vp_result_inline(int VP16 a, int i)
{
    int VP16 b = { i, i, i, i };
    return a * b;
}
VpFunction vp_result_typedef;
int VP16 (*vp_result_pointer(int i))(int)
{
    return i != 0 ? vp_result : vp_result_prefix;
}

int vp_calls(int i)
{
    int VP16 a = { 1, 2, 3, 4 };
    VpV b[2] = { { 5, 6, 7, 8 }, { 9, 10, 11, 12 } };
    extern int VP16 vp_result_block(int);
    int (*p)(int VP16, int, int VP16*) = vp_abstract;
    return vp_named_parameter(a, 1, a + 1, a * 2, &a, b, i) + vp_abstract(a, i, b) + p(a, i, b) + vp_result(i)[2] + vp_result_prefix(i)[1] + vp_result_inline(a, i)[i] + vp_result_typedef(i)[0] +
           vp_result_pointer(i)(3)[1] + vp_result_block(i)[3] + (int)(sizeof(vp_result(i)) + sizeof(vp_result_pointer(i)(1)) + sizeof(vp_result_block(1)));
}

int vp_abstract(VpV a, int i, VpV* b)
{
    return a[i] + (*b)[i];
}
VpV vp_result(int i)
{
    return (VpV){ i, i * 2, i * 3, i * 4 };
}
VpV vp_result_typedef(int i)
{
    return (VpV){ i * 5 };
}
VpV vp_result_block(int i)
{
    return (VpV){ 0, 0, 0, i * 7 };
}

// Objects in a block.
int vp_locals(int i)
{
    int a VP16 = { 1, 2, 3, 4 }, b = 5, *p = &b;
    int VP16 c = { 6, 7, 8, 9 }, d[2] = { { 10 }, { 11, 12, 13, 14 } }, *e = &c, (*f)[2] = &d;
    VP16 int g = a;
    static int VP16 h = { 15, 16, 17, 18 };
    static int j VP16 = { 19, 20, 21, 22 };
    extern int VP16 vp_later;
    register int k VP16 = { 23, 24, 25, 26 };
    int l, VP16 m = { 27, 28, 29, 30 };
    volatile int VP16 n = { 31, 32, 33, 34 };
    VpInt o VP16;
    const int VP16 q = a + c;
    l = 0;
    for (int VP16 z = { 0 }; z[0] < 3; z += 1)
    {
        l += z[3];
    }
    h[i] += 1;
    o = c - a + q;
    n[i] += 1;
    return (int)(sizeof(a) + sizeof(b) * 2 + sizeof(d) + sizeof(j) + sizeof(m)) + a[i] + b + *p + c[i] + d[1][i] + (*e)[i] + (*f)[0][i] + g[i] + h[i] + j[i] + vp_later[i] + k[i] +
           l + m[i] + n[i] + o[i];
}

int vp_variable(int i)
{
    int count = i + 2;
    int VP16 a[count];
    a[count - 1] = (int VP16){ 1, 2, 3, 4 };
    return (int)sizeof(a) + a[count - 1][i];
}

// Type names.
int vp_type_names(int i)
{
    int VP16 a = { -1, 2, -3, 4 };
    _Alignas(16) int numbers[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    return (int)(sizeof(int VP16) + sizeof(VP16 int) * 2 + sizeof(int VP16*) + sizeof(int VP16[3]) + _Alignof(int VP16) + sizeof(int VP16 (*)[2]) + sizeof((int VP16[]){ { 1 }, { 2 } })) +
           ((unsigned VP16)a > 5u)[i] + ((VP16 unsigned)a)[1] + (*(int VP16*)(numbers + 4))[i] + ((int VP16){ 9, 10, 11, 12 })[i] + _Generic(a, int: 100, int VP16: 200, default: 300) +
           (__typeof__(int VP16)){ 13, 14, 15, 16 }[i] + ({ int inside VP16 = { 17, 18, 19, 20 }; inside; })[i] + (int)sizeof(({ int first, inside VP16 = { 21 }; inside; }));
}

int vp_variadic(int count, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, count);
    int sum = 0;
    for (int k = 0; k < count; k += 1)
    {
        sum += __builtin_va_arg(ap, int VP16)[k & 3];
    }
    __builtin_va_end(ap);
    return sum;
}
int vp_pass_variadic(void)
{
    int VP16 a = { 1, 2, 3, 4 };
    return vp_variadic(3, a, a + 10, a * 7);
}

// A scalar beside a vector becomes each lane. One of a wider type has to be a constant that a lane holds, however it is written.
void vp_scalars(const float* in, float* out, int* bits, signed char* bytes)
{
    float VP16 f = { in[0], in[1], in[2], in[3] };
    int VP16 n = { 1, -2, 0x7fffffff, 4 };
    signed char __attribute__((vector_size(8))) c = { 1, 2, 3, 4, 5, 6, 7, 8 };
    double VP16 d = { in[0], in[1] };
    f = f * 2.0 - 0.5 + (1.0 / 4) * f + (double)3 / f;
    f = -0.25 * f + 16777216 - 3L;
    f *= -(2.0 * 0.25);
    f += (f < 0.5)[1] != 0 ? 1.0f : 2.0f;
    n = (n & 0xFFFFFFFFL) + 1L + sizeof(int) - 'a';
    n ^= 0x80000000;
    n = (short)5 - n + (n > 3L);
    c = c * -3 + 200 + (1 << 4) - 'b';
    d = 0.1 * d + 3 + 0.1f;
    for (int i = 0; i < 4; i += 1)
    {
        out[i] = f[i];
        bits[i] = n[i];
    }
    for (int i = 0; i < 8; i += 1)
    {
        bytes[i] = c[i];
    }
    out[4] = (float)d[0];
    out[5] = (float)d[1];
}

// A shift of a scalar by a vector has the vector's type, also where it is only typed.
int vp_scalar_shift(int i, int s)
{
    int VP16 n = { 1, 2, 3, 4 };
    __typeof__(s << n) r = s << n;
    return r[i] + (int)sizeof(1 << n) + (int)sizeof(s >> (n + 1));
}

int vp_deduced(int i)
{
    int VP16 n = { 1, 2, 3, 4 };
    __auto_type q = 1024 >> n;
    __auto_type c = n;
    return q[i] + c[i] + (int)sizeof(q);
}

// Objects in registers that the declaration names, and names that they hide.
int VP16 vp_hidden = { 9, 8, 7, 6 };

int vp_registers(int i)
{
    register int a __asm__("xmm5") VP16 = { 1, 2, 3, 4 };
    register int VP16 b __asm__("xmm6") = { 5, 6, 7, 8 }, c __asm__("xmm7") = { 1, 1, 1, 1 };
    __asm__("" : "+x"(a) : "x"(b));
    a += b;
    int r = a[i] + c[i] + (int)sizeof(a) + (int)sizeof(b) + (int)sizeof(c) + vp_hidden[i];
    {
        register long vp_hidden __asm__("rbx") = 40;
        register int y __asm__("r12") = 2;
        __asm__("" : "+r"(vp_hidden) : "r"(y));
        vp_hidden += y;
        {
            int vp_hidden VP16 = { 1, 2, 3, 4 };
            r += vp_hidden[i] + (int)sizeof(vp_hidden);
        }
        r += (int)vp_hidden;
    }
    extern int vp_hidden VP16;
    return r + vp_hidden[i];
}

// Declarations whose initializers are longer than a tile of the lexer, so that each declarator is read on its own (#6458): the
// vector of the specifiers belongs to all of them, the one of a declarator to that one alone, also when its own list is the long one.
#define VP_ROW(x) { (x), (x) + 1, (x) - 2, -(x) }
#define VP_ROW8(x) VP_ROW(x), VP_ROW((x) + 1), VP_ROW((x) + 2), VP_ROW((x) + 3), VP_ROW((x) + 4), VP_ROW((x) + 5), VP_ROW((x) + 6), VP_ROW((x) + 7)
#define VP_ROW64(x) VP_ROW8(x), VP_ROW8((x) + 8), VP_ROW8((x) + 16), VP_ROW8((x) + 24), VP_ROW8((x) + 32), VP_ROW8((x) + 40), VP_ROW8((x) + 48), VP_ROW8((x) + 56)
#define VP_BYTE(x) (((x) * 7 & 127) - 60)
#define VP_BYTE8(x) VP_BYTE(x), VP_BYTE((x) + 1), VP_BYTE((x) + 2), VP_BYTE((x) + 3), VP_BYTE((x) + 4), VP_BYTE((x) + 5), VP_BYTE((x) + 6), VP_BYTE((x) + 7)
#define VP_BYTE64(x) VP_BYTE8(x), VP_BYTE8((x) + 8), VP_BYTE8((x) + 16), VP_BYTE8((x) + 24), VP_BYTE8((x) + 32), VP_BYTE8((x) + 40), VP_BYTE8((x) + 48), VP_BYTE8((x) + 56)
#define VP_BYTE256(x) VP_BYTE64(x), VP_BYTE64((x) + 64), VP_BYTE64((x) + 128), VP_BYTE64((x) + 192)
int VP16 vp_long_rows[] = {
    VP_ROW64(0), VP_ROW64(64), VP_ROW64(128), VP_ROW64(192),
    VP_ROW64(256), VP_ROW64(320), VP_ROW64(384), VP_ROW64(448),
    VP_ROW64(512), VP_ROW64(576), VP_ROW64(640), VP_ROW64(704),
    VP_ROW64(768), VP_ROW64(832), VP_ROW64(896), VP_ROW64(960),
    VP_ROW64(1024), VP_ROW64(1088), VP_ROW64(1152), VP_ROW64(1216),
    VP_ROW64(1280), VP_ROW64(1344), VP_ROW64(1408), VP_ROW64(1472),
    VP_ROW64(1536), VP_ROW64(1600), VP_ROW64(1664), VP_ROW64(1728),
    VP_ROW64(1792), VP_ROW64(1856), VP_ROW64(1920), VP_ROW64(1984),
}, vp_long_row = { 1, 2, 3, 4 }, *vp_long_at = &vp_long_rows[2047], vp_long_again[] = {
    VP_ROW64(7), VP_ROW64(71), VP_ROW64(135), VP_ROW64(199),
    VP_ROW64(263), VP_ROW64(327), VP_ROW64(391), VP_ROW64(455),
    VP_ROW64(519), VP_ROW64(583), VP_ROW64(647), VP_ROW64(711),
    VP_ROW64(775), VP_ROW64(839), VP_ROW64(903), VP_ROW64(967),
    VP_ROW64(1031), VP_ROW64(1095), VP_ROW64(1159), VP_ROW64(1223),
    VP_ROW64(1287), VP_ROW64(1351), VP_ROW64(1415), VP_ROW64(1479),
    VP_ROW64(1543), VP_ROW64(1607), VP_ROW64(1671), VP_ROW64(1735),
    VP_ROW64(1799), VP_ROW64(1863), VP_ROW64(1927), VP_ROW64(1991),
};
signed char vp_long_byte = 5, vp_long_bytes[] = {
    VP_BYTE256(0), VP_BYTE256(256), VP_BYTE256(512), VP_BYTE256(768),
    VP_BYTE256(1024), VP_BYTE256(1280), VP_BYTE256(1536), VP_BYTE256(1792),
    VP_BYTE256(2048), VP_BYTE256(2304), VP_BYTE256(2560), VP_BYTE256(2816),
    VP_BYTE256(3072), VP_BYTE256(3328), VP_BYTE256(3584), VP_BYTE256(3840),
}, vp_long_wide __attribute__((vector_size(4096))) = {
    VP_BYTE256(0), VP_BYTE256(256), VP_BYTE256(512), VP_BYTE256(768),
    VP_BYTE256(1024), VP_BYTE256(1280), VP_BYTE256(1536), VP_BYTE256(1792),
    VP_BYTE256(2048), VP_BYTE256(2304), VP_BYTE256(2560), VP_BYTE256(2816),
    VP_BYTE256(3072), VP_BYTE256(3328), VP_BYTE256(3584), VP_BYTE256(3840),
}, VP16 vp_long_front = { 1, -2, 3 }, vp_long_back VP16 = { 4, -5, 6 }, vp_long_last = 7;

long vp_streamed(int i)
{
    long r = (long)(sizeof(vp_long_rows) + sizeof(vp_long_row) * 3 + sizeof(vp_long_again) * 5 + sizeof(vp_long_wide) * 7 + sizeof(vp_long_bytes) * 11 + sizeof(vp_long_front) * 13);
    r += (long)(sizeof(vp_long_back) * 17 + sizeof(vp_long_last) * 19 + __alignof__(vp_long_rows) * 23 + __alignof__(vp_long_wide) * 29 + __alignof__(vp_long_bytes) * 31);
    for (int k = i; k < 4096; k += 1)
    {
        r = (r & 0xFFFFFFFFFF) * 31 + vp_long_rows[k & 2047][i] + vp_long_again[k & 2047][3 - i] * 3 + vp_long_wide[k] * 5 + vp_long_bytes[k] * 7;
    }
    return r + vp_long_row[i] + (*vp_long_at)[i] + vp_long_byte + vp_long_front[i] + vp_long_back[i] + vp_long_last;
}
