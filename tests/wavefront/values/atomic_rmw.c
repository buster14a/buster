// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary C17 `_Atomic` integer read-modify-write (#5570): `++`, `--` and compound assignment lower to single
// atomic operations for file-scope, static-local, local, member, array element and pointer-dereference lvalues in
// every declaration form and typedef, with the result values of prefix, postfix and compound expressions.
// ar_floating covers `_Atomic float` and `double` objects and floating operands on integer objects, which lower to a
// `lock cmpxchg` loop computed in the usual arithmetic conversion type, and stores, which are seq_cst `xchg`s. Clang
// 23 converts a floating operand of an atomic integer `+=` or `-=` to the integer type before a `lock xadd`, and
// converts a negative atomic `long` as unsigned before a floating `*=`; gcc and C17 6.5.16.2p3 do neither, so those
// operands here are whole numbers and that `long` is positive, where the two agree.
// ar_threaded also runs the store-buffering litmus test: with seq_cst stores, two threads that each store their own
// flag and then load the other's can never both read 0.
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

struct ArPair
{
    _Atomic long m;
    _Atomic short s;
    _Atomic(int) *p;
};

typedef _Atomic int ArInt;
typedef _Atomic unsigned long ArULong;

static _Atomic int ar_g = 10;
static _Atomic long ar_gl = -5;
static _Atomic unsigned char ar_guc = 250;
static _Atomic short ar_gs = -32760;
static _Atomic bool ar_gb;
static _Atomic int ar_garr[4] = { 1, 2, 3, 4 };
static _Atomic(int) ar_spec = 7;
static long _Atomic ar_qual = 11;
static ArInt ar_alias = 13;
static ArULong ar_ualias = 17;
static _Atomic int ar_shared;
static _Atomic long ar_shared_total;
static _Atomic unsigned int ar_shared_xor;
static _Atomic double ar_shared_fsum;
static _Atomic float ar_shared_fcount;
static _Atomic int ar_shared_iscaled;
static _Atomic long ar_shared_wide;
static _Atomic double ar_shared_wide_fp;

struct ArFloats
{
    _Atomic float f;
    _Atomic(double) d;
};

typedef _Atomic double ArDouble;

static _Atomic double ar_gd = 0.5;
static _Atomic float ar_gf = 1.5f;
static double _Atomic ar_qd = -2.25;
static ArDouble ar_td = 10.0;

unsigned ar_single(void)
{
    unsigned h = 2166136261u;
#define AR_MIX(v) (h = h * 16777619u ^ (unsigned)(v))
    int r1 = ar_g++;
    int r2 = ++ar_g;
    int r3 = ar_g--;
    int r4 = --ar_g;
    int r5 = (ar_g += 7);
    int r6 = (ar_g -= 2);
    int r7 = (ar_g *= 3);
    int r8 = (ar_g /= 2);
    int r9 = (ar_g %= 7);
    int r10 = (ar_g &= 5);
    int r11 = (ar_g |= 8);
    int r12 = (ar_g ^= 3);
    int r13 = (ar_g <<= 2);
    int r14 = (ar_g >>= 1);
    AR_MIX(r1);
    AR_MIX(r2);
    AR_MIX(r3);
    AR_MIX(r4);
    AR_MIX(r5);
    AR_MIX(r6);
    AR_MIX(r7);
    AR_MIX(r8);
    AR_MIX(r9);
    AR_MIX(r10);
    AR_MIX(r11);
    AR_MIX(r12);
    AR_MIX(r13);
    AR_MIX(r14);
    AR_MIX(ar_g);

    long l1 = ar_gl++;
    long l2 = ++ar_gl;
    long l3 = (ar_gl += 25);
    long l4 = (ar_gl -= 3);
    long l5 = (ar_gl *= 4);
    long l6 = (ar_gl /= 3);
    long l7 = (ar_gl %= 17);
    long l8 = (ar_gl <<= 5);
    long l9 = (ar_gl >>= 2);
    long l10 = (ar_gl |= 1);
    long l11 = (ar_gl &= 0x7f);
    long l12 = (ar_gl ^= 0x15);
    AR_MIX(l1);
    AR_MIX(l2);
    AR_MIX(l3);
    AR_MIX(l4);
    AR_MIX(l5);
    AR_MIX(l6);
    AR_MIX(l7);
    AR_MIX(l8);
    AR_MIX(l9);
    AR_MIX(l10);
    AR_MIX(l11);
    AR_MIX(l12);
    AR_MIX(ar_gl);

    int u1 = ar_guc++;
    int u2 = ++ar_guc;
    int u3 = (ar_guc += 10);
    int u4 = (ar_guc -= 3);
    int u5 = (ar_guc *= 3);
    int u6 = (ar_guc /= 5);
    int u7 = (ar_guc %= 17);
    int u8 = (ar_guc &= 0x3f);
    int u9 = (ar_guc |= 0x80);
    int u10 = (ar_guc ^= 0x11);
    int u11 = (ar_guc <<= 2);
    int u12 = (ar_guc >>= 1);
    AR_MIX(u1);
    AR_MIX(u2);
    AR_MIX(u3);
    AR_MIX(u4);
    AR_MIX(u5);
    AR_MIX(u6);
    AR_MIX(u7);
    AR_MIX(u8);
    AR_MIX(u9);
    AR_MIX(u10);
    AR_MIX(u11);
    AR_MIX(u12);
    AR_MIX(ar_guc);

    int s1 = ar_gs++;
    int s2 = ++ar_gs;
    int s3 = (ar_gs -= 25);
    int s4 = (ar_gs *= 3);
    int s5 = (ar_gs &= 0x7fff);
    int s6 = (ar_gs |= 0x4000);
    int s7 = (ar_gs ^= 0x55);
    int s8 = (ar_gs <<= 1);
    AR_MIX(s1);
    AR_MIX(s2);
    AR_MIX(s3);
    AR_MIX(s4);
    AR_MIX(s5);
    AR_MIX(s6);
    AR_MIX(s7);
    AR_MIX(s8);
    AR_MIX(ar_gs);

    int b1 = ar_gb++;
    int b2 = ++ar_gb;
    int b3 = (ar_gb ^= 1);
    int b4 = (ar_gb -= 1);
    int b5 = (ar_gb *= 0);
    int b6 = (ar_gb |= 5);
    AR_MIX(b1);
    AR_MIX(b2);
    AR_MIX(b3);
    AR_MIX(b4);
    AR_MIX(b5);
    AR_MIX(b6);
    AR_MIX(ar_gb);

    struct ArPair pair = { 9, -7, &ar_spec };
    int m1 = pair.m++;
    int m2 = ++pair.m;
    int m3 = (pair.m *= -2);
    int m4 = pair.s -= 3;
    int m5 = ++pair.s;
    int m6 = (*pair.p)++;
    int m7 = (*pair.p += 4);
    AR_MIX(m1);
    AR_MIX(m2);
    AR_MIX(m3);
    AR_MIX(m4);
    AR_MIX(m5);
    AR_MIX(m6);
    AR_MIX(m7);
    AR_MIX(pair.m);
    AR_MIX(pair.s);
    AR_MIX(*pair.p);

    int a1 = ar_garr[2]--;
    int a2 = (ar_garr[1] += 20);
    _Atomic int *ptr = pair.p;
    int a3 = (*ptr)++;
    int a4 = (ptr[0] *= 3);
    AR_MIX(a1);
    AR_MIX(a2);
    AR_MIX(a3);
    AR_MIX(a4);
    AR_MIX(ar_garr[1]);
    AR_MIX(ar_garr[2]);
    AR_MIX(ar_spec);

    static _Atomic int sl = 3;
    ArInt t = 7;
    int s9 = sl++;
    int s10 = t--;
    int s11 = (t ^= 5);
    AR_MIX(s9);
    AR_MIX(s10);
    AR_MIX(s11);
    AR_MIX(sl);
    AR_MIX(t);

    ar_qual += 3;
    ar_alias *= 2;
    ar_ualias -= 5;
    AR_MIX(ar_qual);
    AR_MIX(ar_alias);
    AR_MIX(ar_ualias);

    _Atomic _Bool wb = 0;
    int w1 = (wb |= 1ULL << 40);
    int w2 = (int)wb;
    wb = 0;
    int w3 = (wb += 1ULL << 40);
    int w4 = (int)wb;
    wb = 1;
    int w5 = (wb &= 1ULL << 40);
    int w6 = (int)wb;
    wb = 0;
    int w7 = (wb ^= 1ULL << 40);
    int w8 = (int)wb;
    wb = 1;
    int w9 = (wb *= 1ULL << 40);
    int w10 = (int)wb;
    _Atomic unsigned int wu = 0xffffffffu;
    unsigned w11 = (wu |= 1ULL << 40);
    unsigned w12 = wu;
    _Atomic unsigned short ws = 0xffffu;
    unsigned w13 = (ws &= 0x100000000ULL);
    unsigned w14 = ws;
    _Atomic int wi = 5;
    int w15 = (wi += 1ULL << 40);
    int w16 = wi;
    AR_MIX(w1);
    AR_MIX(w2);
    AR_MIX(w3);
    AR_MIX(w4);
    AR_MIX(w5);
    AR_MIX(w6);
    AR_MIX(w7);
    AR_MIX(w8);
    AR_MIX(w9);
    AR_MIX(w10);
    AR_MIX(w11);
    AR_MIX(w12);
    AR_MIX(w13);
    AR_MIX(w14);
    AR_MIX(w15);
    AR_MIX(w16);
#undef AR_MIX
    return h;
}

static unsigned ar_mix_double(unsigned h, double v)
{
    uint64_t bits;
    memcpy(&bits, &v, sizeof bits);
    h = h * 16777619u ^ (unsigned)bits;
    h = h * 16777619u ^ (unsigned)(bits >> 32);
    return h;
}

unsigned ar_floating(void)
{
    unsigned h = 2166136261u;
#define AR_MIXD(v) (h = ar_mix_double(h, (double)(v)))
    double d1 = ar_gd++;
    double d2 = ++ar_gd;
    double d3 = ar_gd--;
    double d4 = --ar_gd;
    double d5 = (ar_gd += 1.25);
    double d6 = (ar_gd -= 0.125);
    double d7 = (ar_gd *= 3);
    double d8 = (ar_gd /= 7);
    double d9 = (ar_gd += 1ULL << 40);
    double d10 = (ar_gd -= -3);
    double d11 = (ar_gd *= 1.5f);
    AR_MIXD(d1);
    AR_MIXD(d2);
    AR_MIXD(d3);
    AR_MIXD(d4);
    AR_MIXD(d5);
    AR_MIXD(d6);
    AR_MIXD(d7);
    AR_MIXD(d8);
    AR_MIXD(d9);
    AR_MIXD(d10);
    AR_MIXD(d11);
    AR_MIXD(ar_gd);

    float f1 = ar_gf++;
    float f2 = --ar_gf;
    float f3 = (ar_gf += 0.1f);
    float f4 = (ar_gf *= 3);
    double f5 = (ar_gf += 0.1);
    float f6 = (ar_gf /= 1e-30);
    float f7 = (ar_gf -= 1e300);
    AR_MIXD(f1);
    AR_MIXD(f2);
    AR_MIXD(f3);
    AR_MIXD(f4);
    AR_MIXD(f5);
    AR_MIXD(f6);
    AR_MIXD(f7);
    AR_MIXD(ar_gf);

    struct ArFloats fl = { 2.0f, 4.5 };
    _Atomic double *dp = &fl.d;
    AR_MIXD(fl.f++);
    AR_MIXD(fl.f *= 0.5);
    AR_MIXD(++fl.d);
    AR_MIXD(*dp /= 3);
    AR_MIXD((*dp)--);
    AR_MIXD(ar_qd *= -4);
    AR_MIXD(ar_td -= 0.75);
    AR_MIXD(fl.f);
    AR_MIXD(fl.d);
    static _Atomic double sd = 1.0;
    ArDouble ld = 0.25;
    AR_MIXD(sd += ld);
    AR_MIXD(ld++);
    AR_MIXD(ld += sd);

    _Atomic int ai = 7;
    _Atomic long al = 9;
    _Atomic unsigned char auc = 250;
    _Atomic short as = 3;
    _Atomic _Bool ab = 0;
    _Atomic unsigned long aul = 3;
    AR_MIXD(ai += 0.5);
    AR_MIXD(ai *= 1.5);
    AR_MIXD(ai /= 0.25);
    AR_MIXD(ai -= 100.0);
    AR_MIXD(al += 2.0);
    AR_MIXD(al *= 1.75);
    AR_MIXD(auc += 10.0);
    AR_MIXD(auc -= 251.0f);
    AR_MIXD(as *= 2.9);
    AR_MIXD(ab += 0.25);
    AR_MIXD(ab -= 1.0);
    AR_MIXD(ab *= 0.0);
    AR_MIXD(aul *= 2.5);
    AR_MIXD(ai);
    AR_MIXD(al);
    AR_MIXD(auc);
    AR_MIXD(as);
    AR_MIXD(ab);
    AR_MIXD(aul);

    double s1 = (ar_gd = 3);
    float s2 = (ar_gf = 2.5);
    int s3 = (ai = 2.9);
    int s4 = (ab = 0.5);
    int s5 = (auc = 300);
    int s6 = (as = -70000);
    long s7 = (al = 1L << 40);
    AR_MIXD(s1);
    AR_MIXD(s2);
    AR_MIXD(s3);
    AR_MIXD(s4);
    AR_MIXD(s5);
    AR_MIXD(s6);
    AR_MIXD(s7);
    AR_MIXD(ar_gd);
    AR_MIXD(ar_gf);
    AR_MIXD(ai);
    AR_MIXD(ab);
    AR_MIXD(auc);
    AR_MIXD(as);
    AR_MIXD(al);
#undef AR_MIXD
    return h;
}

// The two mixed-type forms where clang 23 deviates from C17 6.5.16.2p3, kept at their defining operands. The values suite
// links this with its own harness and asserts the values, so the clang differential (atomic_rmw_main.c never calls
// it) does not read them: 240 - 100.75 is 139.25 in double and truncates to 139 (clang: 140), and -6 converts to
// -6.0 as a signed long, so -6 * -1.75 is 10.5 and truncates to 10 (clang: LONG_MIN). Each pair is the expression's
// result, then the stored value read back.
void ar_mixed_exact(long out[4])
{
    _Atomic int ai = 240;
    out[0] = (ai -= 100.75);
    out[1] = ai;
    _Atomic long al = -6;
    out[2] = (al *= -1.75);
    out[3] = al;
}

// #6475: exact expected values, including the promoted left type of shifts and arithmetic before
// conversion to the atomic object's type. The reference compiler need not agree on the atomic operations.
int ar_wide_exact(void)
{
    typedef __int128 I;
    int fails = 0;
#define AR_WIDE_CHECK(x) (fails += !(x))
    _Atomic long a = 100;
    I t = (I)1 << 65;
    AR_WIDE_CHECK((a += t+7) == 107 && a == 107);
    AR_WIDE_CHECK((a /= t) == 0 && a == 0);
    AR_WIDE_CHECK((a -= (I)1) == -1 && a == -1);
    AR_WIDE_CHECK((a >>= (I)2) == -1 && a == -1);
    a = 100;
    AR_WIDE_CHECK((a *= (I)2) == 200 && a == 200);
    AR_WIDE_CHECK((a /= (long double)3.5L) == 57 && a == 57);
    AR_WIDE_CHECK((a *= (long double)1.5L) == 85 && a == 85);
    _Atomic _Bool b = 0;
    AR_WIDE_CHECK((b |= t) == 1 && b == 1);
    b = 0;
    AR_WIDE_CHECK((b += t) == 1 && b == 1);
    _Atomic double d = 2.0;
    AR_WIDE_CHECK((d *= (I)3) == 6.0 && d == 6.0);
    AR_WIDE_CHECK((d += 0.25L) == 6.25 && d == 6.25);
    _Atomic int arr[2] = { 10, 20 };
    I operands[2] = { 3, 5 };
    int i = 0;
    int j = 0;
    AR_WIDE_CHECK((arr[i++] += operands[j++]) == 13 && arr[0] == 13 && arr[1] == 20 && i == 1 && j == 1);
    _Atomic unsigned long u = 5;
    AR_WIDE_CHECK((u %= (unsigned __int128)1 << 64) == 5 && u == 5);
    AR_WIDE_CHECK((u ^= t + 3) == 6 && u == 6);
#undef AR_WIDE_CHECK
    return fails;
}

// Store-buffering litmus. The caller and one worker each store 1 to their own flag and load
// the other's. Plain stores allow two zero reads on x86. Sequentially consistent stores forbid them.
#define AR_SB_ROUNDS 20000
static _Atomic int ar_sb_x;
static _Atomic int ar_sb_y;
static _Atomic int ar_sb_round[2];
static int ar_sb_seen[2][AR_SB_ROUNDS];

// Both sides publish after resetting their flags and again after reading. Releasing the
// next round needs both reads. Spin briefly to keep the stores close. On a busy machine
// sleeping lets another runnable thread make progress without yielding once per poll.
static void ar_sb_wait(int me, int target)
{
    ar_sb_round[me] = target;
    unsigned polls = 0u;
    while (ar_sb_round[1 - me] < target)
    {
        if (++polls == 256u)
        {
            const struct timespec delay = { .tv_nsec = 1000 };
            nanosleep(&delay, NULL);
            polls = 0u;
        }
    }
}

static void *ar_sb_thread(void *arg)
{
    const int me = arg != NULL;
    for (int r = 0; r < AR_SB_ROUNDS; r++)
    {
        if (me != 0)
        {
            ar_sb_y = 0;
        }
        else
        {
            ar_sb_x = 0;
        }
        ar_sb_wait(me, 2 * r + 1);
        if (me != 0)
        {
            ar_sb_y = 1;
            ar_sb_seen[1][r] = ar_sb_x;
        }
        else
        {
            ar_sb_x = 1;
            ar_sb_seen[0][r] = ar_sb_y;
        }
        ar_sb_wait(me, 2 * r + 2);
    }
    return arg;
}

static int ar_store_buffering(void)
{
    pthread_t th;
    ar_sb_round[0] = 0;
    ar_sb_round[1] = 0;
    int ok = pthread_create(&th, NULL, ar_sb_thread, ar_sb_seen[1]) == 0;
    if (ok)
    {
        ar_sb_thread(NULL);
        ok = pthread_join(th, NULL) == 0;
    }
    for (int r = 0; r < AR_SB_ROUNDS && ok; r++)
    {
        ok = ar_sb_seen[0][r] != 0 || ar_sb_seen[1][r] != 0;
    }
    return ok;
}

static void *ar_worker(void *arg)
{
    for (int i = 0; i < 100000; i++)
    {
        ar_shared++;
        ar_shared_total += 3;
    }
    for (int i = 0; i < 20000; i++)
    {
        ar_shared_xor ^= 0x55u;
        ar_shared_fsum += 0.5;
        ar_shared_fcount++;
        ar_shared_iscaled += 1.5;
        ar_shared_wide += (__int128)1;
        ar_shared_wide_fp += 0.5L;
    }
    return arg;
}

int ar_threaded(void)
{
    pthread_t th[4];
    int created = 0;
    while (created < 4 && pthread_create(&th[created], NULL, ar_worker, NULL) == 0)
    {
        created++;
    }
    int ok = created == 4;
    for (int i = 0; i < created; i++)
    {
        if (pthread_join(th[i], NULL) != 0)
        {
            ok = 0;
        }
    }
    ok = ok && ar_shared == 400000 && ar_shared_total == 1200000 && ar_shared_xor == 0u;
    ok = ok && ar_shared_fsum == 40000.0 && ar_shared_fcount == 80000.0f;
    ok = ok && ar_shared_iscaled == 80000 && ar_shared_wide == 80000 && ar_shared_wide_fp == 40000.0;
    return ok && ar_store_buffering();
}
