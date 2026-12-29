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

// push_macro / pop_macro through _Pragma (#6810): direct, macro-expanded, variadic, pasted, nested,
// initially undefined, object/function transitions, in-body/same-line/prescan order, #if use, and quoted forms.
#define PO_XSTR(x) STR(x)
#define PO_DO_V(...) _Pragma(#__VA_ARGS__)
#define PO_CAT(a, b) a##b
#define PO_ID(a) (a)
#define PO_PAIR(a, b) ((a) * 10 + (b))
#define PO_TWO(a) ((a) + (a))
#define PO_DROP(a) 0
#define PO_LP (
#define PO_RP )

#define PO_ITEM 17
DO_PRAGMA(push_macro("PO_ITEM"))
#undef PO_ITEM
#define PO_ITEM 4
int po_ms_mid = PO_ITEM;
DO_PRAGMA(pop_macro("PO_ITEM"))
int po_ms_restored = PO_ITEM;

// Initially undefined name saved, defined, restored, and tested by #ifdef after non-call tokens.
_Pragma("push_macro(\"PO_ABSENT\")")
#define PO_ABSENT 6
_Pragma("pop_macro(\"PO_ABSENT\")")
int po_ms_sep = 1;
#ifdef PO_ABSENT
int po_ms_absent = 1;
#else
int po_ms_absent = 0;
#endif

// Variadic macro wrapper and function-like <-> object-like transitions.
#define PO_SCALE(x) ((x) * 2)
PO_DO_V(push_macro("PO_SCALE"))
#undef PO_SCALE
#define PO_SCALE 99
int po_ms_scale_obj = PO_SCALE;
PO_DO_V(pop_macro("PO_SCALE"))
int po_ms_scale_fn = PO_SCALE(9);

// Nested push/pop on same name and interleaved names A/B.
#define PO_A 3
#define PO_B 4
_Pragma("push_macro(\"PO_A\")")
_Pragma("push_macro(\"PO_B\")")
#undef PO_A
#define PO_A 30
#undef PO_B
#define PO_B 40
_Pragma("push_macro(\"PO_A\")")
#undef PO_A
#define PO_A 300
int po_ms_n1 = PO_A + PO_B;
_Pragma("pop_macro(\"PO_A\")")
int po_ms_n2 = PO_A + PO_B;
_Pragma("pop_macro(\"PO_A\")")
int po_ms_n3 = PO_A + PO_B;
_Pragma("pop_macro(\"PO_B\")")
int po_ms_n4 = PO_A + PO_B;

// Pasted _Pragma, wide/u8 string operands, comments/whitespace, macro-expanded parens/string, and directive gap.
#define PO_SPOP "pop_macro(\"PO_W\")"
#define PO_W 11
PO_CAT(_Pra, gma)("push_macro(\"PO_W\")")
#undef PO_W
#define PO_W 22
_Pragma(L"push_macro(\"PO_W\")")
#undef PO_W
#define PO_W 33
int po_ms_w1 = PO_W;
_Pragma(u8"  pop_macro /*a*/ ( /*b*/ \"PO_W\" /*c*/ ) /*d*/ ")
int po_ms_w2 = PO_W;
_Pragma PO_LP PO_SPOP PO_RP
int po_ms_w3 = PO_W;

// Expansion order inside a macro body, in prescanned arguments, in XSTR/DROP, and on a single line.
#define PO_ORD 1
DO_PRAGMA(push_macro("PO_ORD"))
#undef PO_ORD
#define PO_ORD 2
DO_PRAGMA(push_macro("PO_ORD"))
#undef PO_ORD
#define PO_ORD 3
#define PO_BODY_ORD (PO_ORD * 100 + DO_PRAGMA(pop_macro("PO_ORD")) PO_ORD * 10 + DO_PRAGMA(pop_macro("PO_ORD")) PO_ORD)
int po_ms_body_ord = PO_BODY_ORD;

#undef PO_ORD
#define PO_ORD 1
DO_PRAGMA(push_macro("PO_ORD"))
#undef PO_ORD
#define PO_ORD 2
DO_PRAGMA(push_macro("PO_ORD"))
#undef PO_ORD
#define PO_ORD 3
int po_ms_two = PO_TWO(DO_PRAGMA(pop_macro("PO_ORD")) PO_ORD);
int po_ms_after_two = PO_ORD;

#undef PO_ORD
#define PO_ORD 1
DO_PRAGMA(push_macro("PO_ORD"))
#undef PO_ORD
#define PO_ORD 2
int po_ms_pair = PO_PAIR(DO_PRAGMA(pop_macro("PO_ORD")) 7, PO_ORD);
int po_ms_after_pair = PO_ORD;

#undef PO_ORD
#define PO_ORD 1
DO_PRAGMA(push_macro("PO_ORD"))
#undef PO_ORD
#define PO_ORD 2
const char* po_ms_xstr = PO_XSTR(DO_PRAGMA(pop_macro("PO_ORD")));
int po_ms_drop = PO_DROP(DO_PRAGMA(pop_macro("PO_ORD"))) + PO_ORD;
DO_PRAGMA(pop_macro("PO_ORD"))

// Same-line restore from undefined to defined and from defined to undefined, plus #if / #elif use.
#define PO_SAMELINE 77
DO_PRAGMA(push_macro("PO_SAMELINE"))
#undef PO_SAMELINE
int po_ms_same(void)
{
    int a = 0; DO_PRAGMA(pop_macro("PO_SAMELINE")) int b = PO_SAMELINE;
#if PO_SAMELINE == 77
    a = 1;
#endif
    DO_PRAGMA(push_macro("PO_LOC"))
#define PO_LOC 55
    int c = PO_LOC; DO_PRAGMA(pop_macro("PO_LOC")) int PO_LOC = 8;
#if 0
    return -1;
#elif !defined(PO_LOC)
    return a * 10000 + b * 100 + c + PO_LOC;
#else
    return -2;
#endif
}

// Mixing direct #pragma and _Pragma, no-op pop/empty/non-ident, and pop_macro before _Pragma("pack").
#define PO_MIX 12
#pragma push_macro("PO_MIX")
#undef PO_MIX
#define PO_MIX 24
int po_ms_mix1 = PO_MIX;
DO_PRAGMA(pop_macro("PO_MIX"))
int po_ms_mix2 = PO_MIX;
_Pragma("pop_macro(\"PO_UNPUSHED\")")
_Pragma("push_macro(\"\")")
_Pragma("pop_macro(\"\")")
_Pragma("push_macro(\"123\")")
_Pragma("pop_macro(\"123\")")
_Pragma("push_macro(\"defined\")")
_Pragma("pop_macro(\"defined\")")
DO_PRAGMA(push_macro("PO_MIX"))
#undef PO_MIX
#define PO_MIX 99
int po_ms_pad_anchor;
DO_PRAGMA(pop_macro("PO_MIX")) _Pragma("pack(push, 1)")
struct po_ms_packed { char c; int i; };
_Pragma("pack(pop)")
int po_ms_packed_check = (int)sizeof(struct po_ms_packed) * 100 + PO_MIX;

int po_macro_save(void)
{
    return po_ms_mid + po_ms_restored * 3 + po_ms_absent * 5 + po_ms_scale_obj + po_ms_scale_fn +
           po_ms_n1 + po_ms_n2 + po_ms_n3 + po_ms_n4 + po_ms_w1 + po_ms_w2 + po_ms_w3 +
           po_ms_body_ord + po_ms_two + po_ms_after_two + po_ms_pair + po_ms_after_pair +
           po_ms_drop + po_ms_same() + po_ms_mix1 + po_ms_mix2 + po_ms_packed_check +
           (po_ms_xstr[0] == '_' ? 1 : 0);
}
