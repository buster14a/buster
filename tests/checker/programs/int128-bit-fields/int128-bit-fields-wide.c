// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Bit-fields of __int128 and unsigned __int128 wider than 64 bits (#4246): adjacent fields in one 16-byte
// container, a field crossing into a second, a full-width field and signed extension past 64 bits, by locals
// and a global, read, stored, updated and initialized as narrower fields are.
typedef __int128 i128;
typedef unsigned __int128 u128;
struct W { u128 a : 100; u128 b : 28; i128 s : 100; i128 t : 40; u128 f : 128; };
struct W gw = { 5, 9, -7, -11, (u128)13 };
int tested(int n)
{
    struct W w = { (u128)n, (u128)(n + 1), (i128)n * -1000, (i128)(n - 3), (u128)n << 64 };
    w.a += 7;
    w.b ^= (u128)(n + 40) << 20;
    w.s *= 3;
    w.t -= 2;
    w.f = (u128)(unsigned long)n * 2654435761u | (u128)1 << 127;
    u128 old = w.a++;
    i128 x = --w.t;
    gw.s -= n;
    gw.a ^= (u128)n << 70;
    gw.f += 5;
    return (int)(w.a + old) ^ (int)(x >> 3) ^ (int)w.b ^ (int)(w.f >> 64) ^ (int)gw.s ^ (int)(gw.a >> 40) ^ (int)gw.f;
}
