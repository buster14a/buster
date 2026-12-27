// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Types and functions of the fixture for vectors of one double as arguments and return values (#6048).

typedef double DvVec __attribute__((vector_size(8)));
typedef double DvAligned __attribute__((vector_size(8), aligned(16)));
typedef float DvFloats __attribute__((vector_size(8)));
typedef long DvLong __attribute__((vector_size(8)));

typedef struct { DvVec v; } DvOne;
typedef struct { DvVec v; long k; } DvThenLong;
typedef struct { double d; DvVec v; } DvAfterDouble;
typedef struct { DvVec v[2]; } DvArray;
typedef struct { DvOne s; int k; } DvNested;
typedef union { DvVec v; long k; } DvUnion;
typedef struct { DvVec none[0]; long k; } DvNone;
typedef struct { DvFloats f; DvLong l; } DvOthers;

double dv_args(DvVec a, double b, DvVec c, long d, DvFloats e, DvLong f);
double dv_after_registers(long a, long b, long c, long d, long e, long f, long g, DvVec v, long h);
double dv_aligned(long a, long b, long c, long d, long e, long f, long g, DvAligned v, long h);
double dv_aligned_variadic(int n, ...);
double dv_members(DvOne a, DvThenLong b, DvAfterDouble c, DvArray d, DvNested e, DvUnion f, DvNone g, DvOthers h, double i, long j);
double dv_variadic(int n, ...);
DvOne dv_one(DvVec v, double d);
DvThenLong dv_then_long(DvVec v, long k);
DvAfterDouble dv_after_double(double d, DvVec v);
DvArray dv_array(DvVec a, DvVec b);
DvNested dv_nested(DvOne s, int k);
DvUnion dv_union(DvVec v);
DvNone dv_none(long k, DvVec v);
DvOthers dv_others(DvFloats f, DvLong l, DvVec v);
#ifdef DV_BARE_RETURN
DvVec dv_add(DvVec a, DvVec b, long k);
#endif

void dv_report(void);
