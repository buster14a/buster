// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3), control flow: `!`, `&&`, `||` and `?:`, in the two forms the lowering gives them. A condition
// with a logical operator is branches to the statement's own targets (a `!` turns the branch around); a logical
// operator's value is its second operand's truth carried to a join, where the first operand's branches bring the
// constant; a negation alone is a value compared with zero, and tested again where it is a condition. A conditional's
// arms meet at the class they join in. A conversion of a logical value goes into its arms, and so does a
// conditional's where an arm is an integer constant.
int g;
extern int f(int);
extern void v(void);
int b1(int a) { if (!a) return 1; return 0; }
int b2(int a, int b) { if (a && b) return 1; return 0; }
int b3(int a, int b) { if (a || b) return 1; return 0; }
int b4(int a, int b, int c) { if (a && (b || c)) return 1; return 0; }
int b5(int a, int b) { if (!(a && b)) return 1; return 0; }
int b6(int a, int b) { if (!a && b) return 1; return 0; }
int b7(int a, int b) { if (a && !b) return 1; return 0; }
int b8(int a, int b, int c) { if (c || (!a && b)) return 1; return 0; }
int b9(int a) { if (!!a) return 1; return 0; }
int b10(int a, int b, int c) { if ((!a && b) || c) return 1; return 0; }
int b11(int a, int b) { if (a && 1) return 1; return 0; }
int b12(int a, int b) { if (a || 0) return 1; return 0; }
int b13(int a, int b, int c, int d) { if ((a || b) && (c || d)) return 1; return 0; }
int b14(int a, long b, char* c) { if (a < 3 && b && c) return 1; return 0; }
int b15(int a, int b) { while (a && g) a = a - 1; return a; }
int b16(int a, int b) { do a = a - 1; while (a || g); return a; }
int b17(int a, int b, int c) { while (!(a && b)) a = f(a); return a; }
int b18(int a, int b) { do a = f(a); while (!a); return a; }
int b19(int a, int b) { do a = f(a); while (!(a && b)); return a; }
int b20(int a, int b) { for (; a && !b; a = f(a)) v(); return a; }
int v1(int a, int b) { return a && b; }
int v2(int a, int b) { return a || b; }
int v3(int a, int b, int c) { return a && b && c; }
int v4(int a, int b, int c) { return a || b && c; }
int v5(int a, int b) { return !(a && b); }
int v6(int a) { return !!a; }
int v7(int a, int b) { return !a && b; }
int v8(int a, int b) { return a && !b; }
int v9(int a, int b, int c) { return (!a && b) || c; }
int v10(int a, int b, int c) { return c || (!a && b); }
int v11(int a, int b) { return !(a || b); }
int v12(int a, int b) { return (a < b) && (b < 10); }
int v13(int a, int b) { return (a && b) + 1; }
int v14(int a, int b) { return 1 + (a && b); }
int v15(int a, int b) { return f(a) + (a && b); }
int v16(char a, int b) { return a && b; }
int v17(char* a, long b) { return a && b; }
int v18(int a, int b) { return a && 1; }
// (A macro's operator: clang asks of `a && 5` written out whether `&` was meant, -Wconstant-logical-operand.)
#define AND &&
int v19(int a, int b) { return a AND 5; }
int v20(int a, int b) { int x = a && b; return x; }
char v21(int a, int b) { char x = a || b; return x; }
int v22(int a, int b) { g = a && b; return g; }
int v23(int a, int b) { return f(a && b); }
int v24(int a, int b) { return -(a && b); }
int v25(int a, int b, int c) { return (a && b) == c; }
int v26(int a, int b, int c) { return c == (a && b); }
int v27(int a, int b) { return !!a && b; }
int v28(int a, int b) { return !a || b; }
int v29(int a, int b) { return !(!a && b); }
long v30(int a, int b) { return !a && b; }
int v31(int* p, int* q) { return !p && q; }
int v32(int a, int b) { int x = !a || !b; return x; }
long v33(int a, int b) { return 2L + (a && b); }
long v34(int a, int b) { return (char)(a && b); }
int v35(int a) { return !a; }
int v36(long a) { return !a + 1; }
void d1(int a, int b) { a && f(b); }
void d2(int a, int b) { (void)(a || b); }
int t1(int a) { return a ? 1 : 2; }
int t2(int a, int b, int c) { return a ? b : c; }
long t3(int a, int b, long c) { return a ? b : c; }
unsigned char t4(int a, int b) { return a ? b : 3; }
unsigned char t5(int a, int b) { return a ? 3 : b; }
long t6(int a, int b) { return a ? b : 3; }
long t7(int a, int b, int c) { return a ? b : c; }
unsigned char t8(int a, char b) { return a ? b : 3; }
long t9(int a, int b) { return (a ? b : 3) + 1L; }
long t10(int a, int b) { return 1L + (a ? 3 : b); }
int t11(int a, int b, int c) { return a ? (b ? 1 : 2) : c; }
int t12(int a, int b, int c) { return a ? b : (c ? 1 : 2); }
long t13(int a, int b, int c) { return a ? b : (c ? 1 : 2); }
int t14(int a, char* p, char* q) { return (a ? p : q) != 0; }
long t15(int a, int b) { return (long)(a ? b : 3); }
char* t16(int a, char* p) { return a ? p : 0; }
char* t17(int a, char* p) { return a ? 0 : p; }
long t18(int a, int b) { return a ? (long)b : 3; }
unsigned char t19(int a, int b) { return a ? (long)b : 3; }
int t20(int a, int b) { return (a ? b : 3) ? 4 : 5; }
int t21(int a, int b) { return !a ? b : 3; }
int t22(int a, int b, int c) { return a && b ? c : 3; }
int t23(int a, int b, int c) { return a ? b && c : b || c; }
int t24(int a, int b, int c) { return (!a && b) ? c : 3; }
int t25(int a, int b) { return f(a ? b : 1); }
int t26(int a, int b) { int x = a ? b : 1; x = a ? x : b; return x; }
int t27(char a, short b, int c) { return c ? a : b; }
unsigned t28(int a, unsigned b, int c) { return a ? b : c; }
int t29(int a, int b) { return (a < b ? a : b) + (a > b ? a : b); }
void t30(int a, int b) { a ? f(b) : f(a); }
void t31(int a, int b) { a ? v() : v(); }
int t32(int a, int b) { if (a ? b : 0) return 1; return 0; }
