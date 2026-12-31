// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Clang-compiled harness for math_rel_atomic.c (#6742): verifies wide _Atomic, <= 8B _Atomic,
// ordinary lvalue, immediate, single-evaluation and concurrent read semantics against clang -O0.

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>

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

int large_load_ald_lhs(const _Atomic long double* p, double d);
int large_load_ald_rhs(double d, const _Atomic long double* p);
int large_load_ald_both(const _Atomic long double* a, const _Atomic long double* b);
int large_load_ald_all(const _Atomic long double* a, const _Atomic long double* b);
int large_load_ald_local(long double x, double d);
int large_load_ald_global(double d);
int large_load_ald_member(const struct MraBox* s, double d);
int large_load_ald_discard(const _Atomic long double* p, double d);
int large_load_ald_seq(const _Atomic long double* p, double x);
int large_load_ald_once(const _Atomic long double* a, const _Atomic long double* b, int* ca, int* cb);
int large_load_af128_lhs(const _Atomic MraQ* p, double d);
int large_load_af128_rhs(double d, const _Atomic MraQ* p);
int large_load_af128_both(const _Atomic MraQ* a, const _Atomic MraQ* b);
int large_load_af128_global(double d);
int large_load_af128_once(const _Atomic MraQ* a, const _Atomic MraQ* b, int* ca, int* cb);
int large_load_ai128_lhs(const _Atomic MraS128* p, double d);
int large_load_au128_rhs(long double d, const _Atomic MraU128* p);
int large_store_ald_assign(_Atomic long double* p, long double v, double d);
int plain_ld_lval(const long double* p, double d);
int plain_f128_lval(const MraQ* p, double d);
int plain_i128_lval(const MraS128* p, long double d);
int plain_imm(double d);
int plain_narrow_atomic(const _Atomic float* pf, const _Atomic double* pd, const _Atomic int* pi);

static int mra_seq_calls;

double mra_after_lhs(double x)
{
    mra_seq_calls += 1;
    return x + 0.5;
}

struct MraRace
{
    _Atomic long double ald;
    _Atomic MraQ af128;
    _Atomic int stop;
};

static void* mra_writer(void* arg)
{
    struct MraRace* const r = (struct MraRace*)arg;
    for (int i = 0; i < 4000; i += 1)
    {
        r->ald = (i & 1) != 0 ? 1.5L : 1e200L;
        r->af128 = (i & 1) != 0 ? 1.5q : 1e200q;
    }
    atomic_store_explicit(&r->stop, 1, memory_order_release);
    return NULL;
}

int main(void)
{
    const _Atomic long double ald_a = 2.5L;
    const _Atomic long double ald_b = -0.5L;
    const _Atomic long double ald_nan = (long double)NAN;
    const _Atomic MraQ af_a = 2.5q;
    const _Atomic MraQ af_b = 1.25q;
    const _Atomic MraQ af_nan = 0.0q / 0.0q;
    const _Atomic MraS128 ai_hi = ((MraS128)1 << 80);
    const _Atomic MraU128 au_hi = ((MraU128)1 << 100);
    const struct MraBox box = { 7, (long double)NAN, 1.5q, -5, 9u };

    printf("ald %d %d %d %d %d %d %d %d\n",
           large_load_ald_lhs(&ald_a, 2.0),
           large_load_ald_lhs(&ald_nan, 2.0),
           large_load_ald_rhs(2.0, &ald_a),
           large_load_ald_both(&ald_a, &ald_b),
           large_load_ald_both(&ald_a, &ald_a),
           large_load_ald_both(&ald_nan, &ald_a),
           large_load_ald_all(&ald_a, &ald_b),
           large_load_ald_all(&ald_nan, &ald_b));

    printf("ald_loc %d %d %d %d\n",
           large_load_ald_local(4.0L, 4.0),
           large_load_ald_global(3.25),
           large_load_ald_member(&box, 1.0),
           large_load_ald_discard(&ald_a, 1.0));

    mra_seq_calls = 0;
    const int seq0 = large_load_ald_seq(&ald_a, 1.5);
    const int seq1 = large_load_ald_seq(&ald_a, 2.5);
    printf("seq %d %d %d\n", seq0, seq1, mra_seq_calls);

    int ca = 0;
    int cb = 0;
    const int o0 = large_load_ald_once(&ald_a, &ald_b, &ca, &cb);
    const int o1 = large_load_ald_once(&ald_nan, &ald_b, &ca, &cb);
    const int o2 = large_load_af128_once(&af_a, &af_b, &ca, &cb);
    const int o3 = large_load_af128_once(&af_nan, &af_b, &ca, &cb);
    printf("once %d %d %d %d %d %d\n", o0, o1, o2, o3, ca, cb);

    printf("af128 %d %d %d %d %d %d\n",
           large_load_af128_lhs(&af_a, 1.0),
           large_load_af128_lhs(&af_nan, 1.0),
           large_load_af128_rhs(1.0, &af_nan),
           large_load_af128_rhs(1.0, &af_a),
           large_load_af128_both(&af_a, &af_b),
           large_load_af128_global(2.5));

    printf("ai128 %d %d %d %d\n",
           large_load_ai128_lhs(&ai_hi, 1e20),
           large_load_ai128_lhs(&ai_hi, NAN),
           large_load_au128_rhs(1e25L, &au_hi),
           large_load_au128_rhs(1e35L, &au_hi));

    _Atomic long double dst = 0.0L;
    const int st = large_store_ald_assign(&dst, 4.5L, 3.0);
    const long double dst_val = dst;
    printf("store %d %.1Lf\n", st, dst_val);

    const long double ld_p = 3.5L;
    const MraQ q_p = 3.5q;
    const MraS128 s_p = ((MraS128)1 << 70);
    const _Atomic float nf = 16777216.0f;
    const _Atomic double nd = 16777215.0;
    const _Atomic int ni = 16777217;
    printf("plain %d %d %d %d %d\n",
           plain_ld_lval(&ld_p, 3.5),
           plain_f128_lval(&q_p, 1.0),
           plain_i128_lval(&s_p, 1e15L),
           plain_imm(3.0),
           plain_narrow_atomic(&nf, &nd, &ni));

    // Concurrent toggle between 1.5 and 1e200: every atomic read must see a positive finite value (> 0.0, != 0.0).
    struct MraRace race = { 1.5L, 1.5q, 0 };
    pthread_t th;
    int bad = 0;
    if (pthread_create(&th, NULL, mra_writer, &race) == 0)
    {
        while (atomic_load_explicit(&race.stop, memory_order_acquire) == 0)
        {
            bad += large_load_ald_lhs(&race.ald, 0.0) != 1;
            bad += large_load_af128_lhs(&race.af128, 0.0) != 1;
        }
        pthread_join(th, NULL);
    }
    else
    {
        bad = 1;
    }
    printf("race %d\n", bad);
    return 0;
}
