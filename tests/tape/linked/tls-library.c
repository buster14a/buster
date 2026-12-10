// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4702: a library's thread-locals, compiled with -fPIC by the path: more than the static TLS block's surplus (1 MB),
// so that only general-dynamic accesses let dlopen load it. External, static and block-scope objects, read and written
// in expressions whose other values are live across the accesses' calls.

_Thread_local unsigned char tls_big[1 << 20];
_Thread_local int tls_counter = 5;
static _Thread_local long tls_hidden = 3;
extern _Thread_local int tls_other;
_Thread_local int tls_other = 9;

int tls_bump(int k)
{
    static _Thread_local int calls;
    calls += 1;
    tls_big[k] += (unsigned char)k;
    tls_counter += tls_big[k];
    tls_hidden += tls_counter;
    return tls_counter + (int)(tls_hidden % 7) + (tls_other - 9) * calls;
}

long tls_nested(long a, long b)
{
    return a * 1000 + b + tls_bump((int)(a + b) & 1023) + tls_counter * a + (long)(tls_hidden & 15) * b + tls_other + (&tls_big[2] - &tls_big[0]);
}
