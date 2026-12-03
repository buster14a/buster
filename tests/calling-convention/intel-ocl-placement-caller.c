// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include "intel-ocl-placement.h"
extern int printf(const char *, ...);
int main(void) {
    __typeof__(&packed) volatile fn = &packed;
    int sentinel = 8;
    long context_value = 6;
    struct Big r = sret(1,2,3,4,5,6,7,8);
    struct Big val = {5,6,7};
    printf("%d %d %d %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld\n",
           packed(1,2,3,4,5,6,7,8), fn(1,2,3,4,5,6,7,8), ordinary(1,2,3,4,5,6,7,8),
           mixed(1,2,3,4,5,6,7,&sentinel,9,10,11,12), narrow(1,2,3,4,-5,-6,7,8,1,10),
           r.a,r.b,r.c, low(1,2,3,4,(struct Low){5,6},7), high(1,2,3,(struct High){4,5},6,7),
           parts(1,2,3,4,5,6,7,(struct Low){8,9},(struct High){10,11},12),
           structs(1,2,3,4,5,6,(struct Small){7,8},(struct Padded){9},10), copy(1,2,3,4,val,8),
           span(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21), variadic(1,2,3,4,5L,6L,7L,8L),
           coerced(1,2,3,4,-5,(Flags32){1},7), context(1,2,3,4,5,&context_value,7,8));
    __int128 whole = ((__int128)16 << 64) | 8;
    printf("%ld %ld %ld %ld %ld\n", vector_coercion(1,2,3,4,(Vector1){6},8), bool_coercion(1,2,3,4,5,6,(Flags24){1},8),
           pair(1,2,3,4,5,whole,9,10), bit_pair(1,2,3,4,5,whole,9,10), struct_pair(1,2,3,4,5,(struct Wide){whole},9,10));
    return val.a != 5;
}
