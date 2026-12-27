// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary integer GCC/clang vector division and remainder (#5573): signed and unsigned
// byte, short, int, long, long long lanes at 8, 16, 32 and 64 bytes; vector by vector,
// vector by scalar on both sides, compound assignment and nested expressions.
// Every input below is a defined-behavior division or remainder: divisors are nonzero
// and no signed minimum is paired with -1.
typedef signed char V8c __attribute__((vector_size(8)));
typedef signed char V16c __attribute__((vector_size(16)));
typedef signed char V32c __attribute__((vector_size(32)));
typedef signed char V64c __attribute__((vector_size(64)));
typedef unsigned char V8uc __attribute__((vector_size(8)));
typedef unsigned char V16uc __attribute__((vector_size(16)));
typedef unsigned char V32uc __attribute__((vector_size(32)));
typedef unsigned char V64uc __attribute__((vector_size(64)));
typedef short V4s __attribute__((vector_size(8)));
typedef short V8s __attribute__((vector_size(16)));
typedef short V16s __attribute__((vector_size(32)));
typedef short V32s __attribute__((vector_size(64)));
typedef unsigned short V4us __attribute__((vector_size(8)));
typedef unsigned short V8us __attribute__((vector_size(16)));
typedef unsigned short V16us __attribute__((vector_size(32)));
typedef unsigned short V32us __attribute__((vector_size(64)));
typedef int V2i __attribute__((vector_size(8)));
typedef int V4i __attribute__((vector_size(16)));
typedef int V8i __attribute__((vector_size(32)));
typedef int V16i __attribute__((vector_size(64)));
typedef unsigned V2u __attribute__((vector_size(8)));
typedef unsigned V4u __attribute__((vector_size(16)));
typedef unsigned V8u __attribute__((vector_size(32)));
typedef unsigned V16u __attribute__((vector_size(64)));
typedef long long V1l __attribute__((vector_size(8)));
typedef long long V2l __attribute__((vector_size(16)));
typedef long long V4l __attribute__((vector_size(32)));
typedef long long V8l __attribute__((vector_size(64)));
typedef unsigned long long V1ul __attribute__((vector_size(8)));
typedef unsigned long long V2ul __attribute__((vector_size(16)));
typedef unsigned long long V4ul __attribute__((vector_size(32)));
typedef unsigned long long V8ul __attribute__((vector_size(64)));
typedef long V2lg __attribute__((vector_size(16)));
typedef unsigned long V2ulg __attribute__((vector_size(16)));

typedef union { V8c v; signed char e[8]; } U8c;
typedef union { V16c v; signed char e[16]; } U16c;
typedef union { V32c v; signed char e[32]; } U32c;
typedef union { V64c v; signed char e[64]; } U64c;
typedef union { V8uc v; unsigned char e[8]; } U8uc;
typedef union { V16uc v; unsigned char e[16]; } U16uc;
typedef union { V32uc v; unsigned char e[32]; } U32uc;
typedef union { V64uc v; unsigned char e[64]; } U64uc;
typedef union { V4s v; short e[4]; } U4s;
typedef union { V8s v; short e[8]; } U8s;
typedef union { V16s v; short e[16]; } U16s;
typedef union { V32s v; short e[32]; } U32s;
typedef union { V4us v; unsigned short e[4]; } U4us;
typedef union { V8us v; unsigned short e[8]; } U8us;
typedef union { V16us v; unsigned short e[16]; } U16us;
typedef union { V32us v; unsigned short e[32]; } U32us;
typedef union { V2i v; int e[2]; } U2i;
typedef union { V4i v; int e[4]; } U4i;
typedef union { V8i v; int e[8]; } U8i;
typedef union { V16i v; int e[16]; } U16i;
typedef union { V2u v; unsigned e[2]; } U2u;
typedef union { V4u v; unsigned e[4]; } U4u;
typedef union { V8u v; unsigned e[8]; } U8u;
typedef union { V16u v; unsigned e[16]; } U16u;
typedef union { V1l v; long long e[1]; } U1l;
typedef union { V2l v; long long e[2]; } U2l;
typedef union { V4l v; long long e[4]; } U4l;
typedef union { V8l v; long long e[8]; } U8l;
typedef union { V1ul v; unsigned long long e[1]; } U1ul;
typedef union { V2ul v; unsigned long long e[2]; } U2ul;
typedef union { V4ul v; unsigned long long e[4]; } U4ul;
typedef union { V8ul v; unsigned long long e[8]; } U8ul;
typedef union { V2lg v; long e[2]; } U2lg;
typedef union { V2ulg v; unsigned long e[2]; } U2ulg;

#define DEFINE_VDM_DIVMOD(NAME, T, VT, UT, N) \
void NAME(const T* a, const T* b, T* q, T* r) \
{ \
    UT ua, ub, uq, ur; \
    for (int i = 0; i < (N); i++) \
    { \
        ua.e[i] = a[i]; \
        ub.e[i] = b[i]; \
    } \
    uq.v = ua.v / ub.v; \
    ur.v = ua.v % ub.v; \
    for (int i = 0; i < (N); i++) \
    { \
        q[i] = uq.e[i]; \
        r[i] = ur.e[i]; \
    } \
}

DEFINE_VDM_DIVMOD(vdm_c8, signed char, V8c, U8c, 8)
DEFINE_VDM_DIVMOD(vdm_c16, signed char, V16c, U16c, 16)
DEFINE_VDM_DIVMOD(vdm_c32, signed char, V32c, U32c, 32)
DEFINE_VDM_DIVMOD(vdm_c64, signed char, V64c, U64c, 64)
DEFINE_VDM_DIVMOD(vdm_uc8, unsigned char, V8uc, U8uc, 8)
DEFINE_VDM_DIVMOD(vdm_uc16, unsigned char, V16uc, U16uc, 16)
DEFINE_VDM_DIVMOD(vdm_uc32, unsigned char, V32uc, U32uc, 32)
DEFINE_VDM_DIVMOD(vdm_uc64, unsigned char, V64uc, U64uc, 64)
DEFINE_VDM_DIVMOD(vdm_s8, short, V4s, U4s, 4)
DEFINE_VDM_DIVMOD(vdm_s16, short, V8s, U8s, 8)
DEFINE_VDM_DIVMOD(vdm_s32, short, V16s, U16s, 16)
DEFINE_VDM_DIVMOD(vdm_s64, short, V32s, U32s, 32)
DEFINE_VDM_DIVMOD(vdm_us8, unsigned short, V4us, U4us, 4)
DEFINE_VDM_DIVMOD(vdm_us16, unsigned short, V8us, U8us, 8)
DEFINE_VDM_DIVMOD(vdm_us32, unsigned short, V16us, U16us, 16)
DEFINE_VDM_DIVMOD(vdm_us64, unsigned short, V32us, U32us, 32)
DEFINE_VDM_DIVMOD(vdm_i8, int, V2i, U2i, 2)
DEFINE_VDM_DIVMOD(vdm_i16, int, V4i, U4i, 4)
DEFINE_VDM_DIVMOD(vdm_i32, int, V8i, U8i, 8)
DEFINE_VDM_DIVMOD(vdm_i64, int, V16i, U16i, 16)
DEFINE_VDM_DIVMOD(vdm_u8, unsigned, V2u, U2u, 2)
DEFINE_VDM_DIVMOD(vdm_u16, unsigned, V4u, U4u, 4)
DEFINE_VDM_DIVMOD(vdm_u32, unsigned, V8u, U8u, 8)
DEFINE_VDM_DIVMOD(vdm_u64, unsigned, V16u, U16u, 16)
DEFINE_VDM_DIVMOD(vdm_l8, long long, V1l, U1l, 1)
DEFINE_VDM_DIVMOD(vdm_l16, long long, V2l, U2l, 2)
DEFINE_VDM_DIVMOD(vdm_l32, long long, V4l, U4l, 4)
DEFINE_VDM_DIVMOD(vdm_l64, long long, V8l, U8l, 8)
DEFINE_VDM_DIVMOD(vdm_ul8, unsigned long long, V1ul, U1ul, 1)
DEFINE_VDM_DIVMOD(vdm_ul16, unsigned long long, V2ul, U2ul, 2)
DEFINE_VDM_DIVMOD(vdm_ul32, unsigned long long, V4ul, U4ul, 4)
DEFINE_VDM_DIVMOD(vdm_ul64, unsigned long long, V8ul, U8ul, 8)
DEFINE_VDM_DIVMOD(vdm_lg16, long, V2lg, U2lg, 2)
DEFINE_VDM_DIVMOD(vdm_ulg16, unsigned long, V2ulg, U2ulg, 2)

#undef DEFINE_VDM_DIVMOD

#define STORE_VEC(OFFSET, N) \
    for (int i = 0; i < (N); i++) \
    { \
        out[(OFFSET) * (N) + i] = ur.e[i]; \
    }

#define DEFINE_VDM_SCALAR(NAME, T, VT, UT, N) \
void NAME(const T* a, const T* b, T s, T* out) \
{ \
    UT ua, ub, ur; \
    for (int i = 0; i < (N); i++) \
    { \
        ua.e[i] = a[i]; \
        ub.e[i] = b[i]; \
    } \
    ur.v = ua.v / s; \
    STORE_VEC(0, N) \
    ur.v = s / ua.v; \
    STORE_VEC(1, N) \
    ur.v = ua.v % s; \
    STORE_VEC(2, N) \
    ur.v = s % ua.v; \
    STORE_VEC(3, N) \
    ur.v = ua.v; \
    ur.v /= s; \
    STORE_VEC(4, N) \
    ur.v = ua.v; \
    ur.v %= s; \
    STORE_VEC(5, N) \
    ur.v = ua.v; \
    ur.v /= ub.v; \
    STORE_VEC(6, N) \
    ur.v = ua.v; \
    ur.v %= ub.v; \
    STORE_VEC(7, N) \
    ur.v = ua.v / (T)3; \
    STORE_VEC(8, N) \
    ur.v = (T)100 / ua.v; \
    STORE_VEC(9, N) \
    ur.v = ua.v % (T)3; \
    STORE_VEC(10, N) \
    ur.v = (T)100 % ua.v; \
    STORE_VEC(11, N) \
    ur.v = ua.v; \
    ur.v /= (T)3; \
    STORE_VEC(12, N) \
    ur.v = ua.v; \
    ur.v %= (T)3; \
    STORE_VEC(13, N) \
}

DEFINE_VDM_SCALAR(vdm_c16_scalar, signed char, V16c, U16c, 16)
DEFINE_VDM_SCALAR(vdm_uc16_scalar, unsigned char, V16uc, U16uc, 16)
DEFINE_VDM_SCALAR(vdm_s16_scalar, short, V8s, U8s, 8)
DEFINE_VDM_SCALAR(vdm_us16_scalar, unsigned short, V8us, U8us, 8)
DEFINE_VDM_SCALAR(vdm_i16_scalar, int, V4i, U4i, 4)
DEFINE_VDM_SCALAR(vdm_u16_scalar, unsigned, V4u, U4u, 4)
DEFINE_VDM_SCALAR(vdm_l16_scalar, long long, V2l, U2l, 2)
DEFINE_VDM_SCALAR(vdm_ul16_scalar, unsigned long long, V2ul, U2ul, 2)
DEFINE_VDM_SCALAR(vdm_lg16_scalar, long, V2lg, U2lg, 2)
DEFINE_VDM_SCALAR(vdm_ulg16_scalar, unsigned long, V2ulg, U2ulg, 2)

#undef STORE_VEC
#undef DEFINE_VDM_SCALAR

void vdm_u16_expr(const unsigned* a, const unsigned* b, const unsigned* c, unsigned* out)
{
    U4u ua, ub, uc, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
        uc.e[i] = c[i];
    }
    ur.v = (ua.v - ua.v) / ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
    ur.v = (ua.v - ua.v) % ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[4 + i] = ur.e[i];
    }
    ur.v = (ua.v + ub.v) / uc.v;
    for (int i = 0; i < 4; i++)
    {
        out[8 + i] = ur.e[i];
    }
    ur.v = (ua.v + ub.v) % uc.v;
    for (int i = 0; i < 4; i++)
    {
        out[12 + i] = ur.e[i];
    }
    ur.v = ua.v / (ub.v + uc.v);
    for (int i = 0; i < 4; i++)
    {
        out[16 + i] = ur.e[i];
    }
    ur.v = ua.v % (ub.v + uc.v);
    for (int i = 0; i < 4; i++)
    {
        out[20 + i] = ur.e[i];
    }
    ur.v = ua.v / ub.v + uc.v % ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[24 + i] = ur.e[i];
    }
    ur.v = (ua.v % uc.v) - (ub.v / uc.v);
    for (int i = 0; i < 4; i++)
    {
        out[28 + i] = ur.e[i];
    }
}

void vdm_l16_expr(const long long* a, const long long* b, const long long* c, long long* out)
{
    U2l ua, ub, uc, ur;
    for (int i = 0; i < 2; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
        uc.e[i] = c[i];
    }
    ur.v = (ua.v - ua.v) / ub.v;
    for (int i = 0; i < 2; i++)
    {
        out[i] = ur.e[i];
    }
    ur.v = (ua.v - ua.v) % ub.v;
    for (int i = 0; i < 2; i++)
    {
        out[2 + i] = ur.e[i];
    }
    ur.v = (ua.v + ub.v) / uc.v;
    for (int i = 0; i < 2; i++)
    {
        out[4 + i] = ur.e[i];
    }
    ur.v = (ua.v + ub.v) % uc.v;
    for (int i = 0; i < 2; i++)
    {
        out[6 + i] = ur.e[i];
    }
    ur.v = ua.v / (ub.v + uc.v);
    for (int i = 0; i < 2; i++)
    {
        out[8 + i] = ur.e[i];
    }
    ur.v = ua.v % (ub.v + uc.v);
    for (int i = 0; i < 2; i++)
    {
        out[10 + i] = ur.e[i];
    }
    ur.v = ua.v / ub.v + uc.v % ub.v;
    for (int i = 0; i < 2; i++)
    {
        out[12 + i] = ur.e[i];
    }
    ur.v = (ua.v % uc.v) - (ub.v / uc.v);
    for (int i = 0; i < 2; i++)
    {
        out[14 + i] = ur.e[i];
    }
}
