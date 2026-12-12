// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: c_builtin_atomic_rmw_helpers_test.c's atomic builtins (main_unit_backend.c): loads, stores, exchanges,
// read-modify-writes and compare-exchanges whose memory orders are known only when the code runs; __atomic_fetch_nand,
// _nand_fetch, _fetch_uinc and _fetch_udec; min and max of 1- and 2-byte objects; the __sync family; and
// __atomic_test_and_set and _clear of bytes, a _Bool and a byte of another value. Objects of each width and signedness,
// at each width's edges. run's value is clang -O0's (clang warns of __sync's nand, -Wsync-fetch-and-nand-semantics-changed,
// which the full pipeline doesn't say, nor the path).

typedef unsigned long u64;

#define ONE_TYPE(T, name)                                                                                     \
    static u64 each_##name(T start, T v, int order)                                                           \
    {                                                                                                         \
        volatile T object = start;                                                                            \
        T expected = start;                                                                                   \
        u64 h = 0;                                                                                            \
        h = h * 31 + (u64)__atomic_load_n(&object, order);                                                    \
        __atomic_store_n(&object, v, order);                                                                  \
        h = h * 31 + (u64)object;                                                                             \
        object = start;                                                                                       \
        h = h * 31 + (u64)__atomic_exchange_n(&object, v, order) + (u64)object * 3;                           \
        object = start;                                                                                       \
        h = h * 31 + (u64)__atomic_fetch_add(&object, v, order) + (u64)__atomic_sub_fetch(&object, v, order); \
        h = h * 31 + (u64)__atomic_fetch_and(&object, v, order) + (u64)__atomic_or_fetch(&object, v, order);  \
        h = h * 31 + (u64)__atomic_fetch_xor(&object, v, order) + (u64)__atomic_xor_fetch(&object, v, order); \
        h = h * 31 + (u64)__atomic_fetch_nand(&object, v, order) + (u64)__atomic_nand_fetch(&object, v, order); \
        object = start;                                                                                       \
        h = h * 31 + (u64)__atomic_fetch_min(&object, v, order) + (u64)object;                                \
        object = start;                                                                                       \
        h = h * 31 + (u64)__atomic_fetch_max(&object, v, order) + (u64)object;                                \
        object = start;                                                                                       \
        h = h * 31 + (u64)__atomic_min_fetch(&object, v, order) + (u64)__atomic_max_fetch(&object, v, order); \
        object = start;                                                                                       \
        h = h * 31 + (u64)__atomic_fetch_uinc(&object, v, order) + (u64)object;                               \
        h = h * 31 + (u64)__atomic_fetch_udec(&object, v, order) + (u64)object;                               \
        object = 0;                                                                                           \
        h = h * 31 + (u64)__atomic_fetch_udec(&object, v, order) + (u64)object;                               \
        object = start;                                                                                       \
        h = h * 31 + (u64)__atomic_compare_exchange_n(&object, &expected, v, order & 1, order, 0) + (u64)object + (u64)expected; \
        h = h * 31 + (u64)__atomic_compare_exchange_n(&object, &expected, start, 0, 5, order == 3 ? 0 : 2) + (u64)object + (u64)expected; \
        object = start;                                                                                       \
        h = h * 31 + (u64)__sync_fetch_and_add(&object, v) + (u64)__sync_sub_and_fetch(&object, v);          \
        h = h * 31 + (u64)__sync_fetch_and_or(&object, v) + (u64)__sync_and_and_fetch(&object, v);           \
        h = h * 31 + (u64)__sync_fetch_and_xor(&object, v) + (u64)__sync_xor_and_fetch(&object, v);          \
        h = h * 31 + (u64)__sync_fetch_and_nand(&object, v) + (u64)__sync_nand_and_fetch(&object, v);        \
        h = h * 31 + (u64)__sync_fetch_and_sub(&object, v) + (u64)__sync_add_and_fetch(&object, v);          \
        h = h * 31 + (u64)__sync_fetch_and_and(&object, v) + (u64)__sync_or_and_fetch(&object, v);           \
        h = h * 31 + (u64)__sync_bool_compare_and_swap(&object, start, v) + (u64)object;                     \
        h = h * 31 + (u64)__sync_val_compare_and_swap(&object, object, start) + (u64)object;                 \
        h = h * 31 + (u64)__sync_val_compare_and_swap(&object, v, start) + (u64)object;                      \
        h = h * 31 + (u64)__sync_lock_test_and_set(&object, v) + (u64)__sync_swap(&object, start) + (u64)object; \
        __sync_lock_release(&object);                                                                         \
        h = h * 31 + (u64)object;                                                                             \
        return h;                                                                                             \
    }

ONE_TYPE(unsigned char, u8)
ONE_TYPE(signed char, s8)
ONE_TYPE(unsigned short, u16)
ONE_TYPE(short, s16)
ONE_TYPE(unsigned, u32)
ONE_TYPE(int, s32)
ONE_TYPE(unsigned long, u64)
ONE_TYPE(long, s64)

static u64 flags(int order)
{
    volatile unsigned char flag = 0;
    volatile _Bool b = 1;
    volatile unsigned char odd = 0x5a;
    u64 h = __atomic_test_and_set(&flag, order);
    h = h * 3 + __atomic_test_and_set(&flag, order) + flag;
    __atomic_clear(&flag, order == 2 ? 0 : order);
    h = h * 3 + flag + __atomic_test_and_set((void*)&odd, 5) + odd;
    __atomic_clear(&b, 5);
    h = h * 3 + b + __atomic_test_and_set(&b, 0) + b;
    return h;
}

long run(long x)
{
    static const long starts[] = { 0, 1, -1, 2, 100, -100, 127, -128, 255, 0x7fff, 0x8000, 0x12345678, -0x7fffffffL - 1, 0x7fffffffffffffffL, 5 };
    static const int orders[] = { 0, 2, 3, 4, 5 };
    u64 h = (u64)x;
    const int n = (int)(sizeof(starts) / sizeof(starts[0]));
    for (int i = 0; i < n; i += 1)
    {
        for (int j = 0; j < n; j += 1)
        {
            const int order = orders[(i + j + (int)x) % 5];
            const long a = starts[i] + (x & 1);
            const long b = starts[j];
            h = h * 1000003 + each_u8((unsigned char)a, (unsigned char)b, order) + each_s8((signed char)a, (signed char)b, order);
            h = h * 1000003 + each_u16((unsigned short)a, (unsigned short)b, order) + each_s16((short)a, (short)b, order);
            h = h * 1000003 + each_u32((unsigned)a, (unsigned)b, order) + each_s32((int)a, (int)b, order);
            h = h * 1000003 + each_u64((unsigned long)a, (unsigned long)b, order) + each_s64(a, b, order);
        }
        h = h * 31 + flags(orders[i % 5]);
    }
    return (long)h;
}
