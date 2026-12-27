// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary float and double GCC/clang vector division (#5573): 8, 16, 32 and 64-byte vectors,
// vector by vector, vector by scalar on both sides, compound assignment and nested expressions.
typedef float V2f __attribute__((vector_size(8)));
typedef float V4f __attribute__((vector_size(16)));
typedef float V8f __attribute__((vector_size(32)));
typedef float V16f __attribute__((vector_size(64)));
typedef double V1d __attribute__((vector_size(8)));
typedef double V2d __attribute__((vector_size(16)));
typedef double V4d __attribute__((vector_size(32)));
typedef double V8d __attribute__((vector_size(64)));

typedef union { V2f v; float e[2]; } U2f;
typedef union { V4f v; float e[4]; } U4f;
typedef union { V8f v; float e[8]; } U8f;
typedef union { V16f v; float e[16]; } U16f;
typedef union { V1d v; double e[1]; } U1d;
typedef union { V2d v; double e[2]; } U2d;
typedef union { V4d v; double e[4]; } U4d;
typedef union { V8d v; double e[8]; } U8d;

void vd_f2_div(const float* a, const float* b, float* out)
{
    U2f ua, ub, ur;
    for (int i = 0; i < 2; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v / ub.v;
    for (int i = 0; i < 2; i++)
    {
        out[i] = ur.e[i];
    }
}

void vd_f4_div(const float* a, const float* b, float* out)
{
    U4f ua, ub, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v / ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
}

void vd_f8_div(const float* a, const float* b, float* out)
{
    U8f ua, ub, ur;
    for (int i = 0; i < 8; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v / ub.v;
    for (int i = 0; i < 8; i++)
    {
        out[i] = ur.e[i];
    }
}

void vd_f16_div(const float* a, const float* b, float* out)
{
    U16f ua, ub, ur;
    for (int i = 0; i < 16; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v / ub.v;
    for (int i = 0; i < 16; i++)
    {
        out[i] = ur.e[i];
    }
}

void vd_d1_div(const double* a, const double* b, double* out)
{
    U1d ua, ub, ur;
    ua.e[0] = a[0];
    ub.e[0] = b[0];
    ur.v = ua.v / ub.v;
    out[0] = ur.e[0];
}

void vd_d2_div(const double* a, const double* b, double* out)
{
    U2d ua, ub, ur;
    for (int i = 0; i < 2; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v / ub.v;
    for (int i = 0; i < 2; i++)
    {
        out[i] = ur.e[i];
    }
}

void vd_d4_div(const double* a, const double* b, double* out)
{
    U4d ua, ub, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v / ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
}

void vd_d8_div(const double* a, const double* b, double* out)
{
    U8d ua, ub, ur;
    for (int i = 0; i < 8; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v / ub.v;
    for (int i = 0; i < 8; i++)
    {
        out[i] = ur.e[i];
    }
}

void vd_f4_scalar(const float* a, float s, float* out)
{
    U4f ua, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
    }
    ur.v = ua.v / s;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
    ur.v = s / ua.v;
    for (int i = 0; i < 4; i++)
    {
        out[4 + i] = ur.e[i];
    }
    ur.v = ua.v / 2.0f;
    for (int i = 0; i < 4; i++)
    {
        out[8 + i] = ur.e[i];
    }
    ur.v = 8.0f / ua.v;
    for (int i = 0; i < 4; i++)
    {
        out[12 + i] = ur.e[i];
    }
    ur.v = ua.v;
    ur.v /= s;
    for (int i = 0; i < 4; i++)
    {
        out[16 + i] = ur.e[i];
    }
    ur.v /= 0.5f;
    for (int i = 0; i < 4; i++)
    {
        out[20 + i] = ur.e[i];
    }
}

void vd_d4_scalar(const double* a, double s, double* out)
{
    U4d ua, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
    }
    ur.v = ua.v / s;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
    ur.v = s / ua.v;
    for (int i = 0; i < 4; i++)
    {
        out[4 + i] = ur.e[i];
    }
    ur.v = ua.v / 2.0;
    for (int i = 0; i < 4; i++)
    {
        out[8 + i] = ur.e[i];
    }
    ur.v = 8.0 / ua.v;
    for (int i = 0; i < 4; i++)
    {
        out[12 + i] = ur.e[i];
    }
    ur.v = ua.v;
    ur.v /= s;
    for (int i = 0; i < 4; i++)
    {
        out[16 + i] = ur.e[i];
    }
    ur.v /= 0.25;
    for (int i = 0; i < 4; i++)
    {
        out[20 + i] = ur.e[i];
    }
}

void vd_f4_compound(const float* a, const float* b, float* out)
{
    U4f ua, ub, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v;
    ur.v /= ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
}

void vd_d4_compound(const double* a, const double* b, double* out)
{
    U4d ua, ub, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
    }
    ur.v = ua.v;
    ur.v /= ub.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
}

void vd_f4_expr(const float* a, const float* b, const float* c, float* out)
{
    U4f ua, ub, uc, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
        uc.e[i] = c[i];
    }
    ur.v = ua.v + ub.v / uc.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
    ur.v = (ua.v + ub.v) / uc.v;
    for (int i = 0; i < 4; i++)
    {
        out[4 + i] = ur.e[i];
    }
    ur.v = ua.v / ub.v + uc.v / ua.v;
    for (int i = 0; i < 4; i++)
    {
        out[8 + i] = ur.e[i];
    }
    ur.v = (ua.v / ub.v) / (uc.v / ua.v);
    for (int i = 0; i < 4; i++)
    {
        out[12 + i] = ur.e[i];
    }
    ur.v = ua.v / (ub.v + uc.v);
    for (int i = 0; i < 4; i++)
    {
        out[16 + i] = ur.e[i];
    }
}

void vd_d4_expr(const double* a, const double* b, const double* c, double* out)
{
    U4d ua, ub, uc, ur;
    for (int i = 0; i < 4; i++)
    {
        ua.e[i] = a[i];
        ub.e[i] = b[i];
        uc.e[i] = c[i];
    }
    ur.v = ua.v + ub.v / uc.v;
    for (int i = 0; i < 4; i++)
    {
        out[i] = ur.e[i];
    }
    ur.v = (ua.v + ub.v) / uc.v;
    for (int i = 0; i < 4; i++)
    {
        out[4 + i] = ur.e[i];
    }
    ur.v = ua.v / ub.v + uc.v / ua.v;
    for (int i = 0; i < 4; i++)
    {
        out[8 + i] = ur.e[i];
    }
    ur.v = ua.v / (ub.v + uc.v);
    for (int i = 0; i < 4; i++)
    {
        out[12 + i] = ur.e[i];
    }
}
