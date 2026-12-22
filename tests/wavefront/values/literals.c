// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Floating literals the wavefront lexer splits into pieces that intern joins (#4961). A signed exponent without
// a '.' lexes as `1e` `-` `3f`, and intern parses those pieces in length buckets (1, 2, 3, 4+ characters), so the
// exponent's digits may be parsed before or after the head; a fraction lexes as `1` `.` `5e` `-` `3f`. Each literal
// is used plainly, in either arm of a conditional, through a macro and twice in arithmetic. literals_main.c prints
// every function's value; the values suite compares the wavefront build's output with clang's.

#define M0 1e-3f
#define M1 1e+3f
#define M2 1E-3F
#define M3 0X1P+3F
#define M4 1e-10f
#define M5 1e-38f
#define M6 12e-3f
#define M7 123e-3f
#define M8 12345e-3f
#define M9 0x1p-120f
#define M10 0x1p-1f
#define M11 0x1p-10f
#define M12 0x1p-100f
#define M13 0xAp-3f
#define M14 0xABCp-3f
#define M15 1e-3L
#define M16 0x1p-120L
#define M17 2e-2l
#define M18 1e-3
#define M19 1e+3
#define M20 1e-300
#define M21 0x1p-1074
#define M22 0x100p-8
#define M23 3e-07f
#define M24 1e-0f
#define M25 1e+00f
#define M26 1e3f
#define M27 0x1p3f
#define M28 1.5e-3f
#define M29 0x1.8p-3f
#define M30 1.e-3
#define M31 .5e-2f
#define M32 0x.8p1
#define M33 3.e+2f
#define M34 0x1000p-12f

double p0(void) { return (double)(1e-3f); }
double t0(int c) { return c ? 1e-3f : 2.0f; }
double u0(int c) { return c ? 3.0f : 1e-3f; }
double m0(int c) { return c ? M0 : M0 * 2.0; }
double x0(double x) { return x * 1e-3f + 1e-3f; }
double p1(void) { return (double)(1e+3f); }
double t1(int c) { return c ? 1e+3f : 2.0f; }
double u1(int c) { return c ? 3.0f : 1e+3f; }
double m1(int c) { return c ? M1 : M1 * 2.0; }
double x1(double x) { return x * 1e+3f + 1e+3f; }
double p2(void) { return (double)(1E-3F); }
double t2(int c) { return c ? 1E-3F : 2.0f; }
double u2(int c) { return c ? 3.0f : 1E-3F; }
double m2(int c) { return c ? M2 : M2 * 2.0; }
double x2(double x) { return x * 1E-3F + 1E-3F; }
double p3(void) { return (double)(0X1P+3F); }
double t3(int c) { return c ? 0X1P+3F : 2.0f; }
double u3(int c) { return c ? 3.0f : 0X1P+3F; }
double m3(int c) { return c ? M3 : M3 * 2.0; }
double x3(double x) { return x * 0X1P+3F + 0X1P+3F; }
double p4(void) { return (double)(1e-10f); }
double t4(int c) { return c ? 1e-10f : 2.0f; }
double u4(int c) { return c ? 3.0f : 1e-10f; }
double m4(int c) { return c ? M4 : M4 * 2.0; }
double x4(double x) { return x * 1e-10f + 1e-10f; }
double p5(void) { return (double)(1e-38f); }
double t5(int c) { return c ? 1e-38f : 2.0f; }
double u5(int c) { return c ? 3.0f : 1e-38f; }
double m5(int c) { return c ? M5 : M5 * 2.0; }
double x5(double x) { return x * 1e-38f + 1e-38f; }
double p6(void) { return (double)(12e-3f); }
double t6(int c) { return c ? 12e-3f : 2.0f; }
double u6(int c) { return c ? 3.0f : 12e-3f; }
double m6(int c) { return c ? M6 : M6 * 2.0; }
double x6(double x) { return x * 12e-3f + 12e-3f; }
double p7(void) { return (double)(123e-3f); }
double t7(int c) { return c ? 123e-3f : 2.0f; }
double u7(int c) { return c ? 3.0f : 123e-3f; }
double m7(int c) { return c ? M7 : M7 * 2.0; }
double x7(double x) { return x * 123e-3f + 123e-3f; }
double p8(void) { return (double)(12345e-3f); }
double t8(int c) { return c ? 12345e-3f : 2.0f; }
double u8(int c) { return c ? 3.0f : 12345e-3f; }
double m8(int c) { return c ? M8 : M8 * 2.0; }
double x8(double x) { return x * 12345e-3f + 12345e-3f; }
double p9(void) { return (double)(0x1p-120f); }
double t9(int c) { return c ? 0x1p-120f : 2.0f; }
double u9(int c) { return c ? 3.0f : 0x1p-120f; }
double m9(int c) { return c ? M9 : M9 * 2.0; }
double x9(double x) { return x * 0x1p-120f + 0x1p-120f; }
double p10(void) { return (double)(0x1p-1f); }
double t10(int c) { return c ? 0x1p-1f : 2.0f; }
double u10(int c) { return c ? 3.0f : 0x1p-1f; }
double m10(int c) { return c ? M10 : M10 * 2.0; }
double x10(double x) { return x * 0x1p-1f + 0x1p-1f; }
double p11(void) { return (double)(0x1p-10f); }
double t11(int c) { return c ? 0x1p-10f : 2.0f; }
double u11(int c) { return c ? 3.0f : 0x1p-10f; }
double m11(int c) { return c ? M11 : M11 * 2.0; }
double x11(double x) { return x * 0x1p-10f + 0x1p-10f; }
double p12(void) { return (double)(0x1p-100f); }
double t12(int c) { return c ? 0x1p-100f : 2.0f; }
double u12(int c) { return c ? 3.0f : 0x1p-100f; }
double m12(int c) { return c ? M12 : M12 * 2.0; }
double x12(double x) { return x * 0x1p-100f + 0x1p-100f; }
double p13(void) { return (double)(0xAp-3f); }
double t13(int c) { return c ? 0xAp-3f : 2.0f; }
double u13(int c) { return c ? 3.0f : 0xAp-3f; }
double m13(int c) { return c ? M13 : M13 * 2.0; }
double x13(double x) { return x * 0xAp-3f + 0xAp-3f; }
double p14(void) { return (double)(0xABCp-3f); }
double t14(int c) { return c ? 0xABCp-3f : 2.0f; }
double u14(int c) { return c ? 3.0f : 0xABCp-3f; }
double m14(int c) { return c ? M14 : M14 * 2.0; }
double x14(double x) { return x * 0xABCp-3f + 0xABCp-3f; }
double p15(void) { return (double)(1e-3L); }
double t15(int c) { return c ? 1e-3L : 2.0f; }
double u15(int c) { return c ? 3.0f : 1e-3L; }
double m15(int c) { return c ? M15 : M15 * 2.0; }
double x15(double x) { return x * 1e-3L + 1e-3L; }
double p16(void) { return (double)(0x1p-120L); }
double t16(int c) { return c ? 0x1p-120L : 2.0f; }
double u16(int c) { return c ? 3.0f : 0x1p-120L; }
double m16(int c) { return c ? M16 : M16 * 2.0; }
double x16(double x) { return x * 0x1p-120L + 0x1p-120L; }
double p17(void) { return (double)(2e-2l); }
double t17(int c) { return c ? 2e-2l : 2.0f; }
double u17(int c) { return c ? 3.0f : 2e-2l; }
double m17(int c) { return c ? M17 : M17 * 2.0; }
double x17(double x) { return x * 2e-2l + 2e-2l; }
double p18(void) { return (double)(1e-3); }
double t18(int c) { return c ? 1e-3 : 2.0f; }
double u18(int c) { return c ? 3.0f : 1e-3; }
double m18(int c) { return c ? M18 : M18 * 2.0; }
double x18(double x) { return x * 1e-3 + 1e-3; }
double p19(void) { return (double)(1e+3); }
double t19(int c) { return c ? 1e+3 : 2.0f; }
double u19(int c) { return c ? 3.0f : 1e+3; }
double m19(int c) { return c ? M19 : M19 * 2.0; }
double x19(double x) { return x * 1e+3 + 1e+3; }
double p20(void) { return (double)(1e-300); }
double t20(int c) { return c ? 1e-300 : 2.0f; }
double u20(int c) { return c ? 3.0f : 1e-300; }
double m20(int c) { return c ? M20 : M20 * 2.0; }
double x20(double x) { return x * 1e-300 + 1e-300; }
double p21(void) { return (double)(0x1p-1074); }
double t21(int c) { return c ? 0x1p-1074 : 2.0f; }
double u21(int c) { return c ? 3.0f : 0x1p-1074; }
double m21(int c) { return c ? M21 : M21 * 2.0; }
double x21(double x) { return x * 0x1p-1074 + 0x1p-1074; }
double p22(void) { return (double)(0x100p-8); }
double t22(int c) { return c ? 0x100p-8 : 2.0f; }
double u22(int c) { return c ? 3.0f : 0x100p-8; }
double m22(int c) { return c ? M22 : M22 * 2.0; }
double x22(double x) { return x * 0x100p-8 + 0x100p-8; }
double p23(void) { return (double)(3e-07f); }
double t23(int c) { return c ? 3e-07f : 2.0f; }
double u23(int c) { return c ? 3.0f : 3e-07f; }
double m23(int c) { return c ? M23 : M23 * 2.0; }
double x23(double x) { return x * 3e-07f + 3e-07f; }
double p24(void) { return (double)(1e-0f); }
double t24(int c) { return c ? 1e-0f : 2.0f; }
double u24(int c) { return c ? 3.0f : 1e-0f; }
double m24(int c) { return c ? M24 : M24 * 2.0; }
double x24(double x) { return x * 1e-0f + 1e-0f; }
double p25(void) { return (double)(1e+00f); }
double t25(int c) { return c ? 1e+00f : 2.0f; }
double u25(int c) { return c ? 3.0f : 1e+00f; }
double m25(int c) { return c ? M25 : M25 * 2.0; }
double x25(double x) { return x * 1e+00f + 1e+00f; }
double p26(void) { return (double)(1e3f); }
double t26(int c) { return c ? 1e3f : 2.0f; }
double u26(int c) { return c ? 3.0f : 1e3f; }
double m26(int c) { return c ? M26 : M26 * 2.0; }
double x26(double x) { return x * 1e3f + 1e3f; }
double p27(void) { return (double)(0x1p3f); }
double t27(int c) { return c ? 0x1p3f : 2.0f; }
double u27(int c) { return c ? 3.0f : 0x1p3f; }
double m27(int c) { return c ? M27 : M27 * 2.0; }
double x27(double x) { return x * 0x1p3f + 0x1p3f; }
double p28(void) { return (double)(1.5e-3f); }
double t28(int c) { return c ? 1.5e-3f : 2.0f; }
double u28(int c) { return c ? 3.0f : 1.5e-3f; }
double m28(int c) { return c ? M28 : M28 * 2.0; }
double x28(double x) { return x * 1.5e-3f + 1.5e-3f; }
double p29(void) { return (double)(0x1.8p-3f); }
double t29(int c) { return c ? 0x1.8p-3f : 2.0f; }
double u29(int c) { return c ? 3.0f : 0x1.8p-3f; }
double m29(int c) { return c ? M29 : M29 * 2.0; }
double x29(double x) { return x * 0x1.8p-3f + 0x1.8p-3f; }
double p30(void) { return (double)(1.e-3); }
double t30(int c) { return c ? 1.e-3 : 2.0f; }
double u30(int c) { return c ? 3.0f : 1.e-3; }
double m30(int c) { return c ? M30 : M30 * 2.0; }
double x30(double x) { return x * 1.e-3 + 1.e-3; }
double p31(void) { return (double)(.5e-2f); }
double t31(int c) { return c ? .5e-2f : 2.0f; }
double u31(int c) { return c ? 3.0f : .5e-2f; }
double m31(int c) { return c ? M31 : M31 * 2.0; }
double x31(double x) { return x * .5e-2f + .5e-2f; }
double p32(void) { return (double)(0x.8p1); }
double t32(int c) { return c ? 0x.8p1 : 2.0f; }
double u32(int c) { return c ? 3.0f : 0x.8p1; }
double m32(int c) { return c ? M32 : M32 * 2.0; }
double x32(double x) { return x * 0x.8p1 + 0x.8p1; }
double p33(void) { return (double)(3.e+2f); }
double t33(int c) { return c ? 3.e+2f : 2.0f; }
double u33(int c) { return c ? 3.0f : 3.e+2f; }
double m33(int c) { return c ? M33 : M33 * 2.0; }
double x33(double x) { return x * 3.e+2f + 3.e+2f; }
double p34(void) { return (double)(0x1000p-12f); }
double t34(int c) { return c ? 0x1000p-12f : 2.0f; }
double u34(int c) { return c ? 3.0f : 0x1000p-12f; }
double m34(int c) { return c ? M34 : M34 * 2.0; }
double x34(double x) { return x * 0x1000p-12f + 0x1000p-12f; }
