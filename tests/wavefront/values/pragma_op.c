// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The _Pragma operator (C17 6.10.9, #5303): written and macro-generated, its operand is destringized and taken as a
// #pragma at that point, and the operator leaves no tokens behind, in a declaration, a statement or an expression.
#define STR(x) #x
#define DO_PRAGMA(x) _Pragma(#x)
#define PACK1 _Pragma("pack(push, 1)")
#define PACKPOP _Pragma("pack(pop)")
#define IGNORE_BEGIN _Pragma("GCC diagnostic push") _Pragma("GCC diagnostic ignored \"-Wformat\"")
#define IGNORE_END _Pragma("GCC diagnostic pop")
PACK1
struct po_a { char c; int i; };
PACKPOP
struct po_b { char c; int i; };
_Pragma("pack(push, 2)") struct po_c { char c; int i; long l; }; _Pragma("pack(pop)")
DO_PRAGMA(pack(push, 4)) struct po_e { char c; double x; }; DO_PRAGMA(pack(pop))
_Pragma(L"pack(push, 1)") struct po_f { char c; short s; }; _Pragma(u8"pack(pop)")
_Pragma("pack(push, 1)") _Pragma("pack(push, 8)") struct po_g { char c; long l; }; _Pragma("pack(pop)")
struct po_h { char c; int i; }; _Pragma("pack(pop)")
IGNORE_BEGIN
int po_sizes[] = { sizeof(struct po_a), sizeof(struct po_b), sizeof(struct po_c), sizeof(struct po_e),
                   sizeof(struct po_f), sizeof(struct po_g), sizeof(struct po_h) };
IGNORE_END
const char* po_str = STR(_Pragma("x"));
#ifdef _Pragma
int po_defined = 1;
#else
int po_defined = 0;
#endif
int po_expr = 1 _Pragma("GCC diagnostic push") + 2;
int po_callee(int a, int b) { return a * 10 + b; }
int po_call(void) { return po_callee(1, _Pragma("GCC diagnostic push") 2); }
int po_mul(int v) { int y = v _Pragma("message(\"m\")") * 3; return y; }
int po_body(int x)
{
    IGNORE_BEGIN
    int r = 0;
    _Pragma("GCC diagnostic push")
    if (x)
        _Pragma("message(\"hi\")") r = 1;
    else
    {
        _Pragma("GCC diagnostic pop")
    }
    for (int i = 0; i < 3; i++) DO_PRAGMA(GCC diagnostic push) r += i;
    IGNORE_END
    return r;
}
