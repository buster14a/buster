// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin.
union U { struct { float x, y; } p; struct { int a, b; } q; };
union __attribute__((aligned(32))) A { struct { float x, y; } p; struct { int a, b; } q; };
int printer(union U context, const char* format, ...);
int own(union A context, const char* format, ...);
int seed(union U u, union A a) { return printer(u, "") + own(a, ""); }
typedef union U T __attribute__((transparent_union));
typedef union A AT __attribute__((transparent_union));
struct S { int value; };
void invalid(struct S* s, double value) { __builtin_dump_struct(s, printer, value); }
void invalid_own(struct S* s, double value) { __builtin_dump_struct(s, own, value); }
