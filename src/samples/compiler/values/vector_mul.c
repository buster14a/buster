// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary integer GCC/clang vector multiplication (#5573): signed and unsigned byte, short, int,
// long and long long lanes at 8, 16, 32 and 64 bytes; vector by vector, vector by scalar on both
// sides, compound assignment and nested expressions.
typedef signed char V16c __attribute__((vector_size(16)));
typedef unsigned char V16uc __attribute__((vector_size(16)));
typedef short V8s __attribute__((vector_size(16)));
typedef unsigned short V8us __attribute__((vector_size(16)));
typedef int V4i __attribute__((vector_size(16)));
typedef unsigned V4u __attribute__((vector_size(16)));
typedef long long V2l __attribute__((vector_size(16)));
typedef unsigned long long V2ul __attribute__((vector_size(16)));
typedef long V2lg __attribute__((vector_size(16)));
typedef short V16s __attribute__((vector_size(32)));
typedef int V8i __attribute__((vector_size(32)));
typedef unsigned V8u __attribute__((vector_size(32)));
typedef long long V4l __attribute__((vector_size(32)));
typedef int V16i __attribute__((vector_size(64)));
typedef long long V8l __attribute__((vector_size(64)));
typedef signed char V32c __attribute__((vector_size(32)));
typedef int V2i8 __attribute__((vector_size(8)));

typedef union { V16c v; signed char e[16]; } U16c;
typedef union { V16uc v; unsigned char e[16]; } U16uc;
typedef union { V8s v; short e[8]; } U8s;
typedef union { V8us v; unsigned short e[8]; } U8us;
typedef union { V4i v; int e[4]; } U4i;
typedef union { V4u v; unsigned e[4]; } U4u;
typedef union { V2l v; long long e[2]; } U2l;
typedef union { V2ul v; unsigned long long e[2]; } U2ul;
typedef union { V2lg v; long e[2]; } U2lg;
typedef union { V16s v; short e[16]; } U16s;
typedef union { V8i v; int e[8]; } U8i;
typedef union { V8u v; unsigned e[8]; } U8u;
typedef union { V4l v; long long e[4]; } U4l;
typedef union { V16i v; int e[16]; } U16i;
typedef union { V8l v; long long e[8]; } U8l;
typedef union { V32c v; signed char e[32]; } U32c;
typedef union { V2i8 v; int e[2]; } U2i8;

void vm_c16_mul(const signed char* a, const signed char* b, signed char* out)
{
    U16c ua, ub, ur;
    for (int i = 0; i < 16; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 16; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_uc16_mul(const unsigned char* a, const unsigned char* b, unsigned char* out)
{
    U16uc ua, ub, ur;
    for (int i = 0; i < 16; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 16; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_s8_mul(const short* a, const short* b, short* out)
{
    U8s ua, ub, ur;
    for (int i = 0; i < 8; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 8; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_us8_mul(const unsigned short* a, const unsigned short* b, unsigned short* out)
{
    U8us ua, ub, ur;
    for (int i = 0; i < 8; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 8; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_i4_mul(const int* a, const int* b, int* out)
{
    U4i ua, ub, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_u4_mul(const unsigned* a, const unsigned* b, unsigned* out)
{
    U4u ua, ub, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_l2_mul(const long long* a, const long long* b, long long* out)
{
    U2l ua, ub, ur;
    for (int i = 0; i < 2; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 2; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_ul2_mul(const unsigned long long* a, const unsigned long long* b, unsigned long long* out)
{
    U2ul ua, ub, ur;
    for (int i = 0; i < 2; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 2; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_lg2_mul(const long* a, const long* b, long* out)
{
    U2lg ua, ub, ur;
    for (int i = 0; i < 2; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 2; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_s16_mul(const short* a, const short* b, short* out)
{
    U16s ua, ub, ur;
    for (int i = 0; i < 16; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 16; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_i8_mul(const int* a, const int* b, int* out)
{
    U8i ua, ub, ur;
    for (int i = 0; i < 8; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 8; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_u8_mul(const unsigned* a, const unsigned* b, unsigned* out)
{
    U8u ua, ub, ur;
    for (int i = 0; i < 8; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 8; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_l4_mul(const long long* a, const long long* b, long long* out)
{
    U4l ua, ub, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_i16_mul(const int* a, const int* b, int* out)
{
    U16i ua, ub, ur;
    for (int i = 0; i < 16; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 16; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_l8_mul(const long long* a, const long long* b, long long* out)
{
    U8l ua, ub, ur;
    for (int i = 0; i < 8; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 8; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_c32_mul(const signed char* a, const signed char* b, signed char* out)
{
    U32c ua, ub, ur;
    for (int i = 0; i < 32; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v * ub.v;
    for (int i = 0; i < 32; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_v2i8_mul(const int* a, const int* b, int* out)
{
    U2i8 ua, ub, ur;
    ua.e[0] = a[0];
    ua.e[1] = a[1];
    ub.e[0] = b[0];
    ub.e[1] = b[1];
    ur.v = ua.v * ub.v;
    out[0] = ur.e[0];
    out[1] = ur.e[1];
}

void vm_i4_scalar(const int* a, int s, int* out)
{
    U4i ua, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
    }
    ur.v = ua.v * s;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
    ur.v = s * ua.v;
    for (int i = 0; i < 4; i++)
    {
        out[4 + i] = ur.e[i];
    }
    ur.v = ua.v * 7;
    for (int i = 0; i < 4; i++)
    {
        out[8 + i] = ur.e[i];
    }
    ur.v = -2 * ua.v;
    for (int i = 0; i < 4; i++)
    {
        out[12 + i] = ur.e[i];
    }
    ur.v = ua.v;
    ur.v *= s;
    for (int i = 0; i < 4; i++)
    {
        out[16 + i] = ur.e[i];
    }
}

void vm_s8_scalar(const short* a, short s, short* out)
{
    U8s ua, ur;
    for (int i = 0; i < 8; i++)
    {
        ua.e[i] = a[i];
    }
    ur.v = ua.v * s;
    for (int i = 0; i < 8; i++)
    {
        out[i] = ur.e[i];
    }
    ur.v = s * ua.v;
    for (int i = 0; i < 8; i++)
    {
        out[8 + i] = ur.e[i];
    }
    ur.v = ua.v;
    ur.v *= s;
    for (int i = 0; i < 8; i++)
    {
        out[16 + i] = ur.e[i];
    }
}

void vm_l2_scalar(const long long* a, long long s, long long* out)
{
    U2l ua, ur;
    ua.e[0] = a[0];
    ua.e[1] = a[1];
    ur.v = ua.v * s;
    out[0] = ur.e[0];
    out[1] = ur.e[1];
    ur.v = s * ua.v;
    out[2] = ur.e[0];
    out[3] = ur.e[1];
    ur.v = ua.v;
    ur.v *= s;
    out[4] = ur.e[0];
    out[5] = ur.e[1];
}

void vm_i4_compound(const int* a, const int* b, int* out)
{
    U4i ua, ub, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v;
    ur.v *= ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
}

void vm_i4_expr(const int* a, const int* b, const int* c, int* out)
{
    U4i ua, ub, uc, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
        uc.e[i] = c[i];
    }
    ur.v = ua.v + ub.v * uc.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
    ur.v = (ua.v + ub.v) * uc.v;
    for (int i = 0; i < 4; i++)
    {
        out[4 + i] = ur.e[i];
    }
    ur.v = ua.v * ub.v + uc.v * ua.v;
    for (int i = 0; i < 4; i++)
    {
        out[8 + i] = ur.e[i];
    }
}
