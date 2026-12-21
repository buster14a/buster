// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary C17 `_Atomic` integer read-modify-write (#5570): `++`, `--` and compound assignment lower to single
// atomic operations for file-scope, static-local, local, member, array element and pointer-dereference lvalues in
// every declaration form and typedef, with the result values of prefix, postfix and compound expressions.
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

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
    }
    return arg;
}

int ar_threaded(void)
{
    pthread_t th[4];
    int ok = 1;
    for (int i = 0; i < 4; i++)
    {
        if (pthread_create(&th[i], NULL, ar_worker, NULL) != 0)
        {
            ok = 0;
        }
    }
    for (int i = 0; i < 4; i++)
    {
        if (pthread_join(th[i], NULL) != 0)
        {
            ok = 0;
        }
    }
    return ok && ar_shared == 400000 && ar_shared_total == 1200000 && ar_shared_xor == 0u;
}
