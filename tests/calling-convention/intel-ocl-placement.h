// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#define OCL __attribute__((intel_ocl_bicc))
struct Big { long a, b, c; };
struct Low { int i; long l; };
struct High { long l; int i; };
struct Small { short a, b; };
struct Padded { int i; } __attribute__((aligned(8)));
OCL int packed(int,int,int,int,int,int,int,int);
int ordinary(int,int,int,int,int,int,int,int);
OCL long mixed(int,int,int,int,int,long,int,void *,int,long,int,long);
OCL long narrow(int,int,int,int,signed char,short,int,long,_Bool,int);
OCL struct Big sret(int,int,int,int,int,long,int,long);
OCL long low(int,int,int,int,struct Low,int);
OCL long high(int,int,int,struct High,int,int);
OCL long parts(_Atomic long,_Atomic long,_Atomic long,_Atomic long,_Atomic long,_Atomic long,int,struct Low,struct High,int);
OCL long structs(int,int,int,int,int,int,struct Small,struct Padded,int);
typedef _Bool Flags32 __attribute__((ext_vector_type(32)));
OCL long coerced(int,int,int,int,_BitInt(17),Flags32,int);
OCL long context(int,int,int,int,int,long *__attribute__((swift_async_context)),long,int);
OCL long variadic(int,int,int,int,...);
OCL long copy(int,int,int,int,struct Big,int);
OCL long span(int,int,int,int,int,int,int,int,int,int,int,int,int,int,int,int,int,int,int,int,int);
