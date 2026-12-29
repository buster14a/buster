// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

typedef struct
{
    uint64_t x;
    uint64_t y;
    uint64_t z;
} AfS24;

extern int af_glob_int;
extern double af_glob_dbl;
extern int af_enum_sum(void);
extern uint64_t af_bitrmw_u8(uint8_t* p, uint8_t m1, uint8_t m2, uint8_t m3, uint8_t m4, uint8_t m5);
extern int64_t af_bitrmw_s8(int8_t* p);
extern uint64_t af_bitrmw_u16(uint16_t* p);
extern int64_t af_bitrmw_s16(int16_t* p);
extern uint64_t af_bitrmw_u32(uint32_t* p);
extern uint64_t af_bitrmw_u64(uint64_t* p);
extern void af_bitrmw_u128(unsigned __int128* p, uint64_t out[12]);
extern uint64_t af_generic_1_to_8(void);
extern uint64_t af_generic_large(void);
extern int af_fences_and_flags(void);
extern int af_lock_free_queries(void);
extern void af_mt_spin_inc(unsigned char* lock, uint64_t* counter, int iters);
extern void af_mt_bits(uint64_t* or_word, uint64_t* xor_word, uint64_t bit, int iters);
extern void af_mt_s24_cas_inc(AfS24* target, int iters);
extern uint64_t af_underaligned_all(void);
extern uint64_t af_bool_and_const_reads(void);
extern uint64_t af_fnptr_and_arrptr(void);

typedef struct
{
    pthread_barrier_t* bar;
    unsigned char* lock;
    uint64_t* counter;
    uint64_t* or_word;
    uint64_t* xor_word;
    AfS24* s24;
    int tid;
} AfMtArg;

static void* af_mt_worker(void* raw)
{
    AfMtArg* a = (AfMtArg*)raw;
    pthread_barrier_wait(a->bar);
    af_mt_spin_inc(a->lock, a->counter, 2000);
    af_mt_bits(a->or_word, a->xor_word, UINT64_C(1) << (a->tid * 8), 1001);
    af_mt_s24_cas_inc(a->s24, 500);
    return NULL;
}

int main(void)
{
    printf("glob: %d %.1f %d\n", af_glob_int, af_glob_dbl, af_enum_sum());

    uint8_t u8 = 0xdau;
    int8_t s8 = -42;
    uint16_t u16 = 0xbeefu;
    int16_t s16 = 12345;
    uint32_t u32 = 0xdeadbeefu;
    uint64_t u64 = UINT64_C(0x0123456789abcdef);
    unsigned __int128 u128 = ((unsigned __int128)UINT64_C(0xfedcba9876543210) << 64) | UINT64_C(0x13579bdf2468ace0);
    uint64_t out128[12] = { 0 };
    printf("u8: %016llx\n", (unsigned long long)af_bitrmw_u8(&u8, 0x7fu, 0x80u, 0x3cu, 0xf0u, 0x55u));
    printf("s8: %lld\n", (long long)af_bitrmw_s8(&s8));
    printf("u16: %016llx\n", (unsigned long long)af_bitrmw_u16(&u16));
    printf("s16: %lld\n", (long long)af_bitrmw_s16(&s16));
    printf("u32: %016llx\n", (unsigned long long)af_bitrmw_u32(&u32));
    printf("u64: %016llx\n", (unsigned long long)af_bitrmw_u64(&u64));
    af_bitrmw_u128(&u128, out128);
    printf("u128: %016llx:%016llx %016llx:%016llx %016llx:%016llx %016llx:%016llx %016llx:%016llx %016llx:%016llx\n",
           (unsigned long long)out128[1], (unsigned long long)out128[0],
           (unsigned long long)out128[3], (unsigned long long)out128[2],
           (unsigned long long)out128[5], (unsigned long long)out128[4],
           (unsigned long long)out128[7], (unsigned long long)out128[6],
           (unsigned long long)out128[9], (unsigned long long)out128[8],
           (unsigned long long)out128[11], (unsigned long long)out128[10]);

    printf("gen18: %016llx\n", (unsigned long long)af_generic_1_to_8());
    printf("genlg: %016llx\n", (unsigned long long)af_generic_large());
    printf("ff: %d\n", af_fences_and_flags());
    printf("lf: %d\n", af_lock_free_queries());
    printf("ua: %016llx\n", (unsigned long long)af_underaligned_all());
    printf("bc: %016llx\n", (unsigned long long)af_bool_and_const_reads());
    printf("fa: %016llx\n", (unsigned long long)af_fnptr_and_arrptr());

    pthread_barrier_t bar;
    pthread_barrier_init(&bar, NULL, 4);
    unsigned char lock = 0u;
    uint64_t counter = 0u, or_word = 0u, xor_word = 0u;
    AfS24 s24 = { 0u, 0u, 0u };
    pthread_t th[4];
    AfMtArg args[4];
    for (int i = 0; i < 4; i += 1)
    {
        args[i] = (AfMtArg){ &bar, &lock, &counter, &or_word, &xor_word, &s24, i };
        pthread_create(&th[i], NULL, af_mt_worker, &args[i]);
    }
    for (int i = 0; i < 4; i += 1)
    {
        pthread_join(th[i], NULL);
    }
    pthread_barrier_destroy(&bar);
    printf("mt: %llu %016llx %016llx %llu %llu %llu\n",
           (unsigned long long)counter, (unsigned long long)or_word, (unsigned long long)xor_word,
           (unsigned long long)s24.x, (unsigned long long)s24.y, (unsigned long long)s24.z);
    return 0;
}
