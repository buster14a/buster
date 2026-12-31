// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wide _Atomic (_Atomic long double, _Atomic __float128, _Atomic __int128, _Atomic unsigned __int128)
// and ordinary lvalue/immediate regression coverage for C17 unordered-aware FP comparison builtins (#6742).
// Function prefixes match wf_opt_accesses (gates_opt.c) and wf_vl_math_rel_atomic (gates_values.c):
//   - large_load_*: wide _Atomic reads go through __atomic_load (exact count and sequence-point order checked)
//   - large_store_*: assignment operand (*p = v) calls __atomic_store alone with zero extra __atomic_load
//   - plain_*: ordinary non-atomic lvalues, immediates and <= 8B _Atomic loads emit no libatomic calls

typedef __float128 MraQ;
typedef __int128 MraS128;
typedef unsigned __int128 MraU128;

struct MraBox
{
    int tag;
    _Atomic long double ald;
    _Atomic MraQ af128;
    _Atomic MraS128 ai128;
    _Atomic MraU128 au128;
};

_Atomic long double mra_g_ald = 3.25L;
_Atomic MraQ mra_g_af128 = 2.5q;

double mra_after_lhs(double x);

static const _Atomic long double* mra_pick_ald(int* cnt, const _Atomic long double* p)
{
    *cnt += 1;
    return p;
}

static const _Atomic MraQ* mra_pick_af128(int* cnt, const _Atomic MraQ* p)
{
    *cnt += 1;
    return p;
}

int large_load_ald_lhs(const _Atomic long double* p, double d)
{
    return __builtin_isgreater(*p, d);
}

int large_load_ald_rhs(double d, const _Atomic long double* p)
{
    return __builtin_isless(d, *p);
}

int large_load_ald_both(const _Atomic long double* a, const _Atomic long double* b)
{
    return __builtin_islessgreater(*a, *b);
}

int large_load_ald_all(const _Atomic long double* a, const _Atomic long double* b)
{
    return __builtin_isgreater(*a, *b) | (__builtin_isgreaterequal(*a, *b) << 1) | (__builtin_isless(*a, *b) << 2) |
           (__builtin_islessequal(*a, *b) << 3) | (__builtin_islessgreater(*a, *b) << 4) | (__builtin_isunordered(*a, *b) << 5);
}

int large_load_ald_local(long double x, double d)
{
    _Atomic long double a = x;
    return __builtin_isgreaterequal(a, d);
}

int large_load_ald_global(double d)
{
    return __builtin_islessequal(mra_g_ald, d);
}

int large_load_ald_member(const struct MraBox* s, double d)
{
    return __builtin_isunordered(s->ald, d);
}

int large_load_ald_discard(const _Atomic long double* p, double d)
{
    (void)__builtin_isgreater(*p, d);
    return 1;
}

int large_load_ald_seq(const _Atomic long double* p, double x)
{
    return __builtin_isgreater(*p, mra_after_lhs(x));
}

int large_load_ald_once(const _Atomic long double* a, const _Atomic long double* b, int* ca, int* cb)
{
    return __builtin_islessgreater(*mra_pick_ald(ca, a), *mra_pick_ald(cb, b));
}

int large_load_af128_lhs(const _Atomic MraQ* p, double d)
{
    return __builtin_islessgreater(*p, d);
}

int large_load_af128_rhs(double d, const _Atomic MraQ* p)
{
    return __builtin_isunordered(d, *p);
}

int large_load_af128_both(const _Atomic MraQ* a, const _Atomic MraQ* b)
{
    return __builtin_isgreater(*a, *b);
}

int large_load_af128_global(double d)
{
    return __builtin_islessequal(mra_g_af128, d);
}

int large_load_af128_once(const _Atomic MraQ* a, const _Atomic MraQ* b, int* ca, int* cb)
{
    return __builtin_islessgreater(*mra_pick_af128(ca, a), *mra_pick_af128(cb, b));
}

int large_load_ai128_lhs(const _Atomic MraS128* p, double d)
{
    return __builtin_isgreaterequal(*p, d);
}

int large_load_au128_rhs(long double d, const _Atomic MraU128* p)
{
    return __builtin_islessequal(d, *p);
}

int large_store_ald_assign(_Atomic long double* p, long double v, double d)
{
    return __builtin_isgreater((*p = v), d);
}

int plain_ld_lval(const long double* p, double d)
{
    return __builtin_islessgreater(*p, d);
}

int plain_f128_lval(const MraQ* p, double d)
{
    return __builtin_islessgreater(*p, d);
}

int plain_i128_lval(const MraS128* p, long double d)
{
    return __builtin_isgreater(*p, d);
}

int plain_imm(double d)
{
    return __builtin_islessgreater(1.5, d) + 2 * __builtin_isgreater(d, 2.5L) + 4 * __builtin_isless(16777217, 16777216.0f);
}

int plain_narrow_atomic(const _Atomic float* pf, const _Atomic double* pd, const _Atomic int* pi)
{
    return __builtin_isgreater(*pf, *pd) + 2 * __builtin_islessgreater(*pi, *pf) + 4 * __builtin_isunordered(*pd, *pi);
}
